package app.pipe;

import android.app.Activity;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageInstaller;
import android.net.Uri;
import android.os.Build;
import android.provider.Settings;
import android.util.Log;
import java.io.FileInputStream;
import java.io.InputStream;
import java.io.OutputStream;

/**
 * Replaces the whole app, for the rare day the ABI or Python changes. A core calls Install.apk(activity, path)
 * through JNI, from any thread but the UI thread: it copies the file. Android only accepts the same signing key.
 */
public final class Install extends BroadcastReceiver {
    /** false: not possible now. If the user still has to allow it, the settings page for that is open. */
    public static boolean apk(Activity a, String path) {
        if (!a.getPackageManager().canRequestPackageInstalls()) {
            try { a.startActivity(new Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, Uri.parse("package:" + a.getPackageName()))); }
            catch (RuntimeException e) { Log.w("pipe", "no such settings page", e); }
            return false;
        }
        PackageInstaller installer = a.getPackageManager().getPackageInstaller();
        PackageInstaller.SessionParams p = new PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL);
        p.setAppPackageName(a.getPackageName());
        // Without a question, once Pipe has installed itself before.
        if (Build.VERSION.SDK_INT >= 31) p.setRequireUserAction(PackageInstaller.SessionParams.USER_ACTION_NOT_REQUIRED);
        int id = -1;
        try {
            id = installer.createSession(p);
            try (PackageInstaller.Session s = installer.openSession(id)) {
                try (InputStream in = new FileInputStream(path); OutputStream out = s.openWrite("pipe.apk", 0, -1)) {
                    byte[] buf = new byte[1 << 16];
                    for (int n; (n = in.read(buf)) > 0; ) out.write(buf, 0, n);
                    s.fsync(out);
                }
                // Mutable: the installer adds its answer.
                int flags = PendingIntent.FLAG_UPDATE_CURRENT | (Build.VERSION.SDK_INT >= 31 ? PendingIntent.FLAG_MUTABLE : 0);
                s.commit(PendingIntent.getBroadcast(a, id, new Intent(a, Install.class), flags).getIntentSender());
            }
            return true;
        } catch (Exception e) {
            Log.e("pipe", "install failed", e);
            if (id >= 0) try { installer.abandonSession(id); } catch (RuntimeException gone) { Log.d("pipe", "session is gone"); }
            return false;
        }
    }

    @Override public void onReceive(Context c, Intent in) {
        int status = in.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE);
        if (status == PackageInstaller.STATUS_PENDING_USER_ACTION) {
            Intent ask = in.getParcelableExtra(Intent.EXTRA_INTENT);
            if (ask != null && Main.me != null) Main.me.startActivity(ask);
        } else if (status != PackageInstaller.STATUS_SUCCESS)
            Log.e("pipe", "install: " + in.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE));
    }
}
