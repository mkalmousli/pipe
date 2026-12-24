package app.pipe;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.ServiceInfo;
import android.media.AudioAttributes;
import android.media.AudioFocusRequest;
import android.media.AudioManager;
import android.media.MediaMetadata;
import android.media.session.MediaSession;
import android.media.session.PlaybackState;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.PowerManager;

/**
 * Runs while a video plays: keeps Android from ending the process, shows the controls on the lock screen and
 * makes room for calls and other apps' sound. It plays nothing itself; every button becomes a key for the core.
 */
public final class Play extends Service {
    private static final String CHANNEL = "play";
    private static final long PAUSED_MS = 10 * 60 * 1000;
    private static final Handler UI = new Handler(Looper.getMainLooper());
    private static Play me;

    private MediaSession session;
    private AudioManager audio;
    private AudioFocusRequest focus;
    private PowerManager.WakeLock wake;
    private boolean active, interrupted;      // interrupted: by a call or the like, goes on by itself afterwards
    private final Runnable end = this::stopSelf;
    private final BroadcastReceiver unplugged = new BroadcastReceiver() {
        @Override public void onReceive(Context c, Intent i) { Main.nTap(Main.KEY_PAUSE); }
    };

    /** Main.playing, visible or title changed. */
    static void refresh() {
        if (me != null) me.update();
        else if (Main.playing && Main.me != null)
            // Refused when nothing of us is visible. Then the sound just is not protected.
            try { Main.me.startForegroundService(new Intent(Main.me, Play.class)); }
            catch (RuntimeException e) { android.util.Log.w("pipe", "no playback service", e); }
    }
    static void refreshSoon() { UI.post(Play::refresh); }

    @Override public IBinder onBind(Intent i) { return null; }

    @Override public void onCreate() {
        me = this;
        audio = (AudioManager) getSystemService(AUDIO_SERVICE);
        wake = ((PowerManager) getSystemService(POWER_SERVICE)).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "pipe:play");
        wake.setReferenceCounted(false);
        NotificationChannel c = new NotificationChannel(CHANNEL, "Playback", NotificationManager.IMPORTANCE_LOW);
        ((NotificationManager) getSystemService(NOTIFICATION_SERVICE)).createNotificationChannel(c);
        focus = new AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
            .setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA)
                .setContentType(AudioAttributes.CONTENT_TYPE_MOVIE).build())
            .setOnAudioFocusChangeListener(this::focusChanged, UI).build();
        session = new MediaSession(this, "pipe");
        session.setCallback(new MediaSession.Callback() {
            @Override public void onPlay() { Main.nTap(Main.KEY_PLAY); }
            @Override public void onPause() { interrupted = false; Main.nTap(Main.KEY_PAUSE); }
            @Override public void onStop() { interrupted = false; Main.nTap(Main.KEY_PAUSE); }
            @Override public void onSkipToNext() { Main.nTap(Main.KEY_NEXT); }
            @Override public void onSkipToPrevious() { Main.nTap(Main.KEY_PREV); }
            @Override public void onFastForward() { Main.nTap(Main.KEY_FORWARD); }
            @Override public void onRewind() { Main.nTap(Main.KEY_REWIND); }
        }, UI);
        session.setActive(true);
    }

    @Override public int onStartCommand(Intent in, int flags, int id) {
        String key = in == null ? null : in.getAction();
        show();                               // Android insists on it after every start, even if playback has ended
        if (key != null) Main.nTap(Integer.parseInt(key));
        update();
        return START_NOT_STICKY;
    }

    @Override public void onTaskRemoved(Intent i) {      // swiped away: the user wants it to end
        Main.playing = false;
        Main.nStop();
        stopSelf();
    }

    @Override public void onDestroy() {
        me = null;
        UI.removeCallbacks(end);
        silent();
        audio.abandonAudioFocusRequest(focus);
        session.release();
        stopForeground(STOP_FOREGROUND_REMOVE);
        if (Main.playing) refreshSoon();      // it went on after we had decided to stop
    }

    private void focusChanged(int change) {
        if (change == AudioManager.AUDIOFOCUS_GAIN) {
            if (interrupted) Main.nTap(Main.KEY_PLAY);
            interrupted = false;
        } else if (change == AudioManager.AUDIOFOCUS_LOSS || change == AudioManager.AUDIOFOCUS_LOSS_TRANSIENT) {
            interrupted = change == AudioManager.AUDIOFOCUS_LOSS_TRANSIENT && Main.playing;
            if (Main.playing) Main.nTap(Main.KEY_PAUSE);
        }                                     // the short, quieter kind Android does by itself
    }

    private void silent() {
        if (!active) return;
        active = false;
        unregisterReceiver(unplugged);
        wake.release();
    }

    private void update() {
        UI.removeCallbacks(end);
        if (Main.playing && !active) {
            active = true;
            interrupted = false;
            audio.requestAudioFocus(focus);
            registerReceiver(unplugged, new IntentFilter(AudioManager.ACTION_AUDIO_BECOMING_NOISY));
            wake.acquire();
        } else if (!Main.playing) {
            silent();
            if (!interrupted) audio.abandonAudioFocusRequest(focus);
            // In front of the user the app itself is the control. In the background the lock screen's
            // button must still work for a while, and a stopped service could not be started again from there.
            if (Main.me == null || Main.visible && !interrupted) { stopSelf(); return; }
            UI.postDelayed(end, PAUSED_MS);
        }
        show();
    }

    private Notification.Action action(int icon, String name, int key) {
        Intent i = new Intent(this, Play.class).setAction(Integer.toString(key));
        return new Notification.Action.Builder(android.graphics.drawable.Icon.createWithResource(this, icon), name,
            PendingIntent.getService(this, key, i, PendingIntent.FLAG_IMMUTABLE)).build();
    }

    private void show() {
        String title = Main.title.isEmpty() ? "Pipe" : Main.title;
        session.setMetadata(new MediaMetadata.Builder().putString(MediaMetadata.METADATA_KEY_TITLE, title).build());
        // The host does not know where the video is. "Unknown" shows no time bar, which beats a wrong one.
        session.setPlaybackState(new PlaybackState.Builder()
            .setActions(PlaybackState.ACTION_PLAY | PlaybackState.ACTION_PAUSE | PlaybackState.ACTION_PLAY_PAUSE
                | PlaybackState.ACTION_STOP | PlaybackState.ACTION_SKIP_TO_NEXT | PlaybackState.ACTION_SKIP_TO_PREVIOUS
                | PlaybackState.ACTION_FAST_FORWARD | PlaybackState.ACTION_REWIND)
            .setState(Main.playing ? PlaybackState.STATE_PLAYING : PlaybackState.STATE_PAUSED,
                PlaybackState.PLAYBACK_POSITION_UNKNOWN, 1).build());
        PendingIntent open = PendingIntent.getActivity(this, 0, new Intent(this, Main.class), PendingIntent.FLAG_IMMUTABLE);
        Notification n = new Notification.Builder(this, CHANNEL)
            .setSmallIcon(getResources().getIdentifier("ic_stat", "drawable", getPackageName()))
            .setContentTitle(title).setContentIntent(open).setShowWhen(false).setOngoing(Main.playing)
            .setVisibility(Notification.VISIBILITY_PUBLIC)
            .addAction(action(android.R.drawable.ic_media_previous, "Previous", Main.KEY_PREV))
            .addAction(Main.playing ? action(android.R.drawable.ic_media_pause, "Pause", Main.KEY_PAUSE)
                : action(android.R.drawable.ic_media_play, "Play", Main.KEY_PLAY))
            .addAction(action(android.R.drawable.ic_media_next, "Next", Main.KEY_NEXT))
            .setStyle(new Notification.MediaStyle().setMediaSession(session.getSessionToken()).setShowActionsInCompactView(0, 1, 2))
            .build();
        if (Build.VERSION.SDK_INT >= 29) startForeground(1, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK);
        else startForeground(1, n);
    }
}
