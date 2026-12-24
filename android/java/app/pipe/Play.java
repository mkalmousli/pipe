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
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.PowerManager;
import android.os.SystemClock;

/**
 * Runs while a video plays: keeps Android from ending the process, shows the controls on the lock screen and
 * makes room for calls and other apps' sound. It plays nothing itself; every button becomes a key for the core.
 */
public final class Play extends Service {
    private static final String CHANNEL = "play";
    private static final long PAUSED_MS = 10 * 60 * 1000;
    private static final Handler UI = new Handler(Looper.getMainLooper());
    private static Play me;

    /** What the core said about the open video, PipeNow in abi/pipe_abi.h. */
    static final class Now {
        final String title, artist, picture;
        final long at, length, since = SystemClock.elapsedRealtime();
        final float rate;
        final int flags;
        Now(String title, String artist, String picture, long at, long length, float rate, int flags) {
            this.title = title; this.artist = artist; this.picture = picture;
            this.at = at; this.length = length; this.rate = rate; this.flags = flags;
        }
        boolean is(int flag) { return (flags & flag) != 0; }
    }
    private static final int PLAYING = 1, WAITING = 2, LIVE = 4, NEXT = 8, SHUFFLE = 16;
    static volatile Now now;                  // null: nothing is open
    private Bitmap art;
    private volatile String artOf = "";                // the picture that is shown or being read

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
            @Override public void onSeekTo(long ms) { Main.nSeek(ms / 1000f); }
            @Override public void onCustomAction(String name, android.os.Bundle b) { Main.nTap(Integer.parseInt(name)); }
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
            // The controls stay for a while: a stopped service could not be started again from the background.
            if (Main.me == null || now == null) { stopSelf(); return; }
            UI.postDelayed(end, PAUSED_MS);
        }
        show();
    }

    private Notification.Action action(int icon, String name, int key) {
        Intent i = new Intent(this, Play.class).setAction(Integer.toString(key));
        return new Notification.Action.Builder(android.graphics.drawable.Icon.createWithResource(this, icon), name,
            PendingIntent.getService(this, key, i, PendingIntent.FLAG_IMMUTABLE)).build();
    }

    private int icon(String name) { return getResources().getIdentifier(name, "drawable", getPackageName()); }

    /** The core writes the picture into its cache about now, so look a few times. */
    private void readArt(String path) {
        if (path.equals(artOf)) return;
        artOf = path;
        art = null;
        if (path.isEmpty()) return;
        new Thread(() -> {
            Bitmap b = null;
            for (int i = 0; i < 12 && b == null && path.equals(artOf); i++) {
                BitmapFactory.Options o = new BitmapFactory.Options();
                o.inJustDecodeBounds = true;
                BitmapFactory.decodeFile(path, o);
                o.inSampleSize = Math.max(1, Integer.highestOneBit(Math.max(1, o.outWidth / 640)));
                o.inJustDecodeBounds = false;
                if (o.outWidth > 0) b = BitmapFactory.decodeFile(path, o);
                if (b == null) SystemClock.sleep(800);
            }
            Bitmap done = b;
            UI.post(() -> { if (me == this && done != null && path.equals(artOf)) { art = done; show(); } });
        }, "pipe-art").start();
    }

    private void show() {
        Now n = now != null ? now : new Now("Pipe", "", "", 0, 0, 1, 0);
        readArt(n.picture);
        boolean on = n.is(PLAYING), knows = n.length > 0 && !n.is(LIVE);
        MediaMetadata.Builder data = new MediaMetadata.Builder().putString(MediaMetadata.METADATA_KEY_TITLE, n.title)
            .putString(MediaMetadata.METADATA_KEY_ARTIST, n.artist);
        if (knows) data.putLong(MediaMetadata.METADATA_KEY_DURATION, n.length);
        if (art != null) data.putBitmap(MediaMetadata.METADATA_KEY_ALBUM_ART, art);
        session.setMetadata(data.build());
        PlaybackState.Builder state = new PlaybackState.Builder()
            .setActions(PlaybackState.ACTION_PLAY | PlaybackState.ACTION_PAUSE | PlaybackState.ACTION_PLAY_PAUSE
                | PlaybackState.ACTION_STOP | PlaybackState.ACTION_SKIP_TO_PREVIOUS | (n.is(NEXT) ? PlaybackState.ACTION_SKIP_TO_NEXT : 0)
                | PlaybackState.ACTION_FAST_FORWARD | PlaybackState.ACTION_REWIND | (knows ? PlaybackState.ACTION_SEEK_TO : 0))
            .setState(!on ? PlaybackState.STATE_PAUSED : n.is(WAITING) ? PlaybackState.STATE_BUFFERING : PlaybackState.STATE_PLAYING,
                n.is(LIVE) ? PlaybackState.PLAYBACK_POSITION_UNKNOWN : n.at, on && !n.is(WAITING) ? n.rate : 0, n.since);
        if (n.is(SHUFFLE)) state.addCustomAction(Integer.toString(Main.KEY_SHUFFLE), "Shuffle", icon("ic_shuffle"));
        state.addCustomAction(Integer.toString(Main.KEY_CLOSE), "Close", icon("ic_close"));
        session.setPlaybackState(state.build());
        PendingIntent open = PendingIntent.getActivity(this, 0, new Intent(this, Main.class), PendingIntent.FLAG_IMMUTABLE);
        PendingIntent close = PendingIntent.getService(this, Main.KEY_CLOSE,
            new Intent(this, Play.class).setAction(Integer.toString(Main.KEY_CLOSE)), PendingIntent.FLAG_IMMUTABLE);
        session.setSessionActivity(open);
        Notification.Builder b = new Notification.Builder(this, CHANNEL)
            .setSmallIcon(icon("ic_stat")).setLargeIcon(art).setContentTitle(n.title).setContentText(n.artist)
            .setContentIntent(open).setDeleteIntent(close).setShowWhen(false).setOngoing(on)
            .setVisibility(Notification.VISIBILITY_PUBLIC)
            .addAction(action(android.R.drawable.ic_media_previous, "Previous", Main.KEY_PREV))
            .addAction(on ? action(android.R.drawable.ic_media_pause, "Pause", Main.KEY_PAUSE)
                : action(android.R.drawable.ic_media_play, "Play", Main.KEY_PLAY))
            .addAction(action(android.R.drawable.ic_media_next, "Next", Main.KEY_NEXT));
        if (n.is(SHUFFLE)) b.addAction(action(icon("ic_shuffle"), "Shuffle", Main.KEY_SHUFFLE));
        Notification all = b.addAction(action(icon("ic_close"), "Close", Main.KEY_CLOSE))
            .setStyle(new Notification.MediaStyle().setMediaSession(session.getSessionToken()).setShowActionsInCompactView(0, 1, 2))
            .build();
        if (Build.VERSION.SDK_INT >= 29) startForeground(1, all, ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK);
        else startForeground(1, all);
    }
}
