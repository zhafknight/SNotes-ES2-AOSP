package snotes.sa;

import android.app.Activity;
import android.content.ComponentName;
import android.content.Context;
import android.content.ServiceConnection;
import android.os.Handler;
import android.os.Looper;
import android.net.Uri;
import android.os.IBinder;
import android.util.Log;

import com.samsung.android.support.senl.nt.platform.framework.support.BaseUtils;

/**
 * Entry points the smali patches (patch 060) call.
 *
 *  - onWebSignIn: Notes' built-in sign-in page finished; keep the login.
 *  - accountName: the signed-in Samsung account Notes checks for (it normally
 *    asks Android's account list for a com.osp.app.signin account).
 *  - binder:      the ISAService Notes' account client talks to when the
 *    Samsung Account app is not installed.
 */
public final class SaBridge {
    static final String TAG = "snotes.SA";
    /** Notes' Samsung app ID (CommonUtils.getAppServiceId), used if a caller gives none. */
    static final String CLIENT_ID = "n9s985jz7n";

    private static SaService sService;

    private SaBridge() {}

    static Context context() {
        try {
            return BaseUtils.getApplicationContext();
        } catch (Throwable t) {
            Log.e(TAG, "no application context: " + t);
            return null;
        }
    }

    public static synchronized IBinder binder() {
        if (sService == null) sService = new SaService();
        return sService;
    }

    /**
     * Replaces Notes' bindService() to the Samsung Account app (patch 060): hands
     * Notes' ServiceConnection our in-process ISAService, on the main thread as a
     * real bind would. Only while signed in; otherwise Notes sees a failed bind.
     */
    public static boolean bind(Context c, ServiceConnection conn) {
        try {
            if (c == null || conn == null || !Store.get(c).signedIn()) return false;
            final IBinder b = binder();
            new Handler(Looper.getMainLooper()).post(() -> conn.onServiceConnected(
                    new ComponentName("com.osp.app.signin", "com.msc.sa.service.RequestService"), b));
            return true;
        } catch (Throwable t) {
            Log.e(TAG, "bind: " + t);
            return false;
        }
    }

    /** Replaces the matching unbindService(): there is no real binding to undo. */
    public static void unbind(Context c, ServiceConnection conn) {
    }

    public static String accountName(Context c) {
        try {
            Context ctx = c != null ? c : context();
            return ctx == null ? null : Store.get(ctx).loginId();
        } catch (Throwable t) {
            Log.e(TAG, "accountName: " + t);
            return null;
        }
    }

    public static void onWebSignIn(Activity a, Uri u) {
        try {
            Store.get(a).saveFromSignInUri(u);
        } catch (Throwable t) {
            Log.e(TAG, "cannot keep the sign-in: " + t);
        }
    }

    /** Called by Notes' own "Sign out" (patch 060), before it refreshes its login state. */
    public static void signOut() {
        signOut(null);
    }

    public static void signOut(Context c) {
        try {
            Context ctx = c != null ? c : context();
            if (ctx != null) Store.get(ctx).clear();
        } catch (Throwable t) {
            Log.e(TAG, "signOut: " + t);
        }
    }

    static String nonNull(String s) {
        return s == null ? "" : s;
    }
}
