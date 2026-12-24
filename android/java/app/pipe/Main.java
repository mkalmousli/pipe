package app.pipe;

import android.app.Activity;
import android.app.PictureInPictureParams;
import android.app.UiModeManager;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.content.pm.PackageManager;
import android.content.res.AssetManager;
import android.content.res.Configuration;
import android.graphics.Insets;
import android.graphics.Rect;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.util.Rational;
import android.view.Display;
import android.view.HapticFeedbackConstants;
import android.view.KeyCharacterMap;
import android.view.KeyEvent;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.view.inputmethod.InputMethodManager;
import android.widget.Toast;
import android.window.BackEvent;
import android.window.OnBackAnimationCallback;
import android.window.OnBackInvokedDispatcher;

/** The window. It draws and decides nothing: it hands input to the native host and does what that asks for. */
public final class Main extends Activity implements SurfaceHolder.Callback {
    static { System.loadLibrary("pipe"); }

    // Functions of host_android_jni.c. All on the UI thread.
    static native void nStart(Activity a, String files, String cache, String libs, AssetManager assets);
    static native void nStop();
    static native void nSurface(Surface s, int w, int h);          // null: returns when it is no longer in use
    static native void nScreen(int form, float density, float hz, int l, int t, int r, int b);
    static native void nVisible(boolean on);
    static native void nFocus(boolean on);
    static native boolean nKey(boolean down, int code, int meta, int repeat, int base, int typed);
    static native void nTap(int key);
    static native void nSeek(float seconds);
    static native void nPointer(int type, int id, int button, boolean touch, float x, float y, float dx, float dy);
    static native void nBack(int type, float progress);
    static native void nType(String old, String now);
    static native void nOpen(String text);

    // PIPE_KEY_* of abi/pipe_abi.h.
    static final int KEY_BACK = 264, KEY_PLAY_PAUSE = 266, KEY_PLAY = 267, KEY_PAUSE = 268, KEY_STOP = 269,
        KEY_NEXT = 270, KEY_PREV = 271, KEY_REWIND = 272, KEY_FORWARD = 273,
        KEY_SHUFFLE = 276, KEY_CLOSE = 277;
    private static final int FORM_TOUCH = 1, FORM_TV = 2;

    // What the core asked for. Static: it outlives an activity that Android throws away.
    static Main me;
    static boolean playing, visible;
    private static boolean full, typing;

    private Screen view;
    private boolean tv, canPip, inPip;
    private int accent;                       // a dead key that waits for its letter
    private final int[] inset = new int[4];

    @Override protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        me = this;
        UiModeManager ui = (UiModeManager) getSystemService(UI_MODE_SERVICE);
        PackageManager pm = getPackageManager();
        tv = ui != null && ui.getCurrentModeType() == Configuration.UI_MODE_TYPE_TELEVISION
            || pm.hasSystemFeature(PackageManager.FEATURE_LEANBACK);
        canPip = !tv && pm.hasSystemFeature(PackageManager.FEATURE_PICTURE_IN_PICTURE);
        nStart(this, getFilesDir().getPath(), getCacheDir().getPath(), getApplicationInfo().nativeLibraryDir,
            getApplicationContext().getAssets());

        Window w = getWindow();
        w.setStatusBarColor(0);
        w.setNavigationBarColor(0);
        if (Build.VERSION.SDK_INT >= 29) w.setNavigationBarContrastEnforced(false);
        if (Build.VERSION.SDK_INT >= 28) {    // draw beside the camera too; the insets say where it is
            WindowManager.LayoutParams p = w.getAttributes();
            p.layoutInDisplayCutoutMode = Build.VERSION.SDK_INT >= 30
                ? WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS
                : WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            w.setAttributes(p);
        }
        view = new Screen(this);
        view.getHolder().addCallback(this);
        setContentView(view);
        view.requestFocus();
        w.getDecorView().setOnApplyWindowInsetsListener((v, i) -> { insets(i); return i; });
        if (!tv) fastest(w);
        if (Build.VERSION.SDK_INT >= 34) Back.register(this);
        else if (Build.VERSION.SDK_INT >= 33)
            getOnBackInvokedDispatcher().registerOnBackInvokedCallback(OnBackInvokedDispatcher.PRIORITY_DEFAULT,
                () -> nTap(KEY_BACK));
        applyFullscreen();
        applyAwake();
        // Not again when Android restores the activity or the user comes back through the list of recent apps.
        if (saved == null && (getIntent().getFlags() & Intent.FLAG_ACTIVITY_LAUNCHED_FROM_HISTORY) == 0) receive(getIntent());
    }

    /** The highest refresh rate at the resolution in use. The core draws only when something moves, so it costs nothing at rest. */
    private void fastest(Window w) {
        Display d = getWindowManager().getDefaultDisplay();
        Display.Mode now = d.getMode(), best = now;
        for (Display.Mode m : d.getSupportedModes())
            if (m.getPhysicalWidth() == now.getPhysicalWidth() && m.getPhysicalHeight() == now.getPhysicalHeight()
                && m.getRefreshRate() > best.getRefreshRate() + 1) best = m;
        if (best == now) return;
        WindowManager.LayoutParams p = w.getAttributes();
        p.preferredDisplayModeId = best.getModeId();
        w.setAttributes(p);
    }

    /** The back gesture moves the page along while the finger is still down. A class of its own: older Androids lack the interface. */
    private static final class Back implements OnBackAnimationCallback {
        private static final int MOVE = 14, CANCEL = 15;   // PIPE_EV_BACK_*
        static void register(Main m) {
            m.getOnBackInvokedDispatcher().registerOnBackInvokedCallback(OnBackInvokedDispatcher.PRIORITY_DEFAULT, new Back());
        }
        @Override public void onBackStarted(BackEvent e) { nBack(MOVE, 0); }
        @Override public void onBackProgressed(BackEvent e) { nBack(MOVE, e.getProgress()); }
        @Override public void onBackCancelled() { nBack(CANCEL, 0); }
        @Override public void onBackInvoked() { nTap(KEY_BACK); }
    }

    @Override protected void onNewIntent(Intent i) {
        super.onNewIntent(i);
        setIntent(i);
        receive(i);
    }

    private static void receive(Intent i) {
        String text = null;
        if (Intent.ACTION_VIEW.equals(i.getAction())) text = i.getDataString();
        else if (Intent.ACTION_SEND.equals(i.getAction())) {
            CharSequence s = i.getCharSequenceExtra(Intent.EXTRA_TEXT);
            if (s != null) text = s.toString();
        }
        if (text != null) nOpen(text);
    }

    @Override protected void onStart() {
        super.onStart();
        visible = true;
        nVisible(true);
        Play.refresh();
    }

    @Override protected void onStop() {
        super.onStop();
        visible = false;
        nVisible(false);
        // Closing the small window means "enough". And nobody expects sound from a TV after pressing Home.
        if (playing && (inPip || tv)) nTap(KEY_PAUSE);
        Play.refresh();
    }

    @Override protected void onDestroy() {
        if (me == this) {
            me = null;
            if (isFinishing()) {
                nStop();
                playing = full = typing = false;
                Play.refresh();
            }
        }
        super.onDestroy();
    }

    // ---- the surface ----
    @Override public void surfaceCreated(SurfaceHolder h) { }   // surfaceChanged always follows
    @Override public void surfaceChanged(SurfaceHolder h, int format, int w, int height) {
        screen();
        nSurface(h.getSurface(), w, height);
    }
    @Override public void surfaceDestroyed(SurfaceHolder h) { nSurface(null, 0, 0); }

    @Override public void onConfigurationChanged(Configuration c) {
        super.onConfigurationChanged(c);
        screen();
    }

    private void insets(WindowInsets i) {
        if (Build.VERSION.SDK_INT >= 30) {
            Insets s = i.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout() | WindowInsets.Type.ime());
            inset[0] = s.left; inset[1] = s.top; inset[2] = s.right; inset[3] = s.bottom;
        } else {
            inset[0] = i.getSystemWindowInsetLeft(); inset[1] = i.getSystemWindowInsetTop();
            inset[2] = i.getSystemWindowInsetRight(); inset[3] = i.getSystemWindowInsetBottom();
            if (Build.VERSION.SDK_INT >= 28 && i.getDisplayCutout() != null) {
                inset[0] = Math.max(inset[0], i.getDisplayCutout().getSafeInsetLeft());
                inset[1] = Math.max(inset[1], i.getDisplayCutout().getSafeInsetTop());
                inset[2] = Math.max(inset[2], i.getDisplayCutout().getSafeInsetRight());
                inset[3] = Math.max(inset[3], i.getDisplayCutout().getSafeInsetBottom());
            }
        }
        screen();
    }

    private void screen() {
        Display d = getWindowManager().getDefaultDisplay();
        boolean none = inPip;    // the small window has no bars; stale values would eat it up
        nScreen(tv ? FORM_TV : FORM_TOUCH, getResources().getDisplayMetrics().density, d.getRefreshRate(),
            none ? 0 : inset[0], none ? 0 : inset[1], none ? 0 : inset[2], none ? 0 : inset[3]);
    }

    // ---- input; touch and mouse are in Screen ----
    @Override public void onWindowFocusChanged(boolean on) {
        super.onWindowFocusChanged(on);
        nFocus(on);
        if (on) applyFullscreen();            // dialogs and the keyboard bring the bars back
        if (on && typing) applyKeyboard();
    }

    @Override public boolean dispatchKeyEvent(KeyEvent e) {
        int action = e.getAction(), typed = e.getUnicodeChar();
        if (action != KeyEvent.ACTION_DOWN && action != KeyEvent.ACTION_UP) return super.dispatchKeyEvent(e);
        if (action == KeyEvent.ACTION_DOWN && typed != 0) {
            if ((typed & KeyCharacterMap.COMBINING_ACCENT) != 0) {
                accent = typed & KeyCharacterMap.COMBINING_ACCENT_MASK;
                return true;
            }
            int both = accent == 0 ? 0 : KeyCharacterMap.getDeadChar(accent, typed);
            accent = 0;
            if (both != 0) typed = both;
        }
        // A real key changes the text or the caret behind the keyboard's back.
        if (action == KeyEvent.ACTION_DOWN && typing) view.forget();
        int base = e.getUnicodeChar(0) & KeyCharacterMap.COMBINING_ACCENT_MASK;
        return nKey(action == KeyEvent.ACTION_DOWN, e.getKeyCode(), e.getMetaState(), e.getRepeatCount(), base,
            action == KeyEvent.ACTION_DOWN ? typed & KeyCharacterMap.COMBINING_ACCENT_MASK : 0) || super.dispatchKeyEvent(e);
    }

    // ---- called from the render thread (java_flag, java_text, java_clipboard) ----
    private interface Act { void on(Main m); }
    private static void ui(Act a) {
        Main m = me;
        if (m != null) m.runOnUiThread(() -> { if (me != null) a.on(me); });
    }
    static void fullscreen(boolean on) { full = on; ui(m -> { m.applyFullscreen(); m.applyPip(); }); }
    static void keyboard(boolean on) { typing = on; ui(Main::applyKeyboard); }
    static void awake(boolean on) {
        playing = on;
        ui(m -> { m.applyAwake(); m.applyPip(); });
        Play.refreshSoon();
    }
    static void buzz(boolean firm) {
        ui(m -> m.view.performHapticFeedback(firm ? HapticFeedbackConstants.LONG_PRESS : HapticFeedbackConstants.CLOCK_TICK));
    }
    static void title(String s) {}            // of the window; what plays comes with now()
    static void now(boolean open, String title, String artist, String picture, long at, long length, float rate, int flags) {
        Play.now = open ? new Play.Now(title, artist, picture, at, length, rate, flags) : null;
        Play.refreshSoon();
    }
    static void copy(String s) {
        ui(m -> ((ClipboardManager) m.getSystemService(CLIPBOARD_SERVICE)).setPrimaryClip(ClipData.newPlainText("Pipe", s)));
    }
    static String paste() {
        Main m = me;
        if (m == null) return "";
        ClipData c = ((ClipboardManager) m.getSystemService(CLIPBOARD_SERVICE)).getPrimaryClip();
        CharSequence s = c == null || c.getItemCount() == 0 ? null : c.getItemAt(0).coerceToText(m);
        return s == null ? "" : s.toString();
    }
    static void open(String url) {
        ui(m -> {
            Intent i = new Intent(Intent.ACTION_VIEW, Uri.parse(url)).addCategory(Intent.CATEGORY_BROWSABLE);
            // A YouTube link would come straight back to us: let the user choose something else.
            ComponentName to = i.resolveActivity(m.getPackageManager());
            if (to != null && to.getPackageName().equals(m.getPackageName()))
                i = Intent.createChooser(i, null).putExtra(Intent.EXTRA_EXCLUDE_COMPONENTS,
                    new ComponentName[] {m.getComponentName()});
            try { m.startActivity(i); }
            catch (RuntimeException e) { Toast.makeText(m, "No app for this link", Toast.LENGTH_SHORT).show(); }
        });
    }
    static void failed(String why) { ui(m -> Toast.makeText(m, "Pipe cannot start: " + why, Toast.LENGTH_LONG).show()); }
    static void finish(boolean clean) { ui(m -> { if (clean) m.finishAndRemoveTask(); else m.finish(); }); }

    // ---- doing it ----
    private void applyAwake() {
        if (playing) getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        else getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
    }

    private void applyFullscreen() {
        if (Build.VERSION.SDK_INT >= 30) {
            getWindow().setDecorFitsSystemWindows(false);
            WindowInsetsController c = getWindow().getDecorView().getWindowInsetsController();
            if (c != null) {
                c.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                if (full || tv) c.hide(WindowInsets.Type.systemBars());
                else c.show(WindowInsets.Type.systemBars());
            }
        } else {
            int f = View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION;
            if (full || tv) f |= View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY;
            getWindow().getDecorView().setSystemUiVisibility(f);
        }
        if (!tv) setRequestedOrientation(full ? ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
            : ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED);
    }

    private void applyKeyboard() {
        InputMethodManager im = (InputMethodManager) getSystemService(INPUT_METHOD_SERVICE);
        view.typing = typing;
        view.forget();
        if (typing) {
            view.requestFocus();
            im.showSoftInput(view, 0);
        } else im.hideSoftInputFromWindow(view.getWindowToken(), 0);
    }

    // ---- picture in picture: only while the video fills the window, or the whole app would shrink ----
    private PictureInPictureParams pip() {
        Rect r = new Rect();
        view.getGlobalVisibleRect(r);
        PictureInPictureParams.Builder b = new PictureInPictureParams.Builder().setAspectRatio(new Rational(16, 9)).setSourceRectHint(r);
        if (Build.VERSION.SDK_INT >= 31) b.setAutoEnterEnabled(full && playing);
        return b.build();
    }
    private void applyPip() {
        if (!canPip) return;
        try { setPictureInPictureParams(pip()); } catch (RuntimeException e) { canPip = false; }   // switched off by the maker
    }
    @Override protected void onUserLeaveHint() {
        if (!canPip || !full || !playing || Build.VERSION.SDK_INT >= 31) return;
        try { enterPictureInPictureMode(pip()); } catch (RuntimeException e) { canPip = false; }
    }
    @Override public void onPictureInPictureModeChanged(boolean on, Configuration c) {
        super.onPictureInPictureModeChanged(on, c);
        // Closed by the user: stopped already. Grown again: still visible.
        if (!on && !visible && playing) nTap(KEY_PAUSE);
        inPip = on;
        screen();
    }
}
