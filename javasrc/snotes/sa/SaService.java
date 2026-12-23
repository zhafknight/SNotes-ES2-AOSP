package snotes.sa;

import android.content.Context;
import android.os.Binder;
import android.os.Bundle;
import android.os.IBinder;
import android.os.Parcel;
import android.os.RemoteException;
import android.text.TextUtils;
import android.util.Log;

import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.net.URLEncoder;
import java.nio.charset.StandardCharsets;
import java.util.HashMap;
import java.util.Locale;
import java.util.Map;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * In-process stand-in for the Samsung Account app's com.msc.sa.aidl.ISAService.
 *
 * Notes' account client binds ISAService, registers an ISACallback and asks for
 * an access token; the reply comes back on the callback. Without the Samsung
 * Account app that service does not exist, so the client is handed this Binder
 * instead. It speaks the same parcel layout (mapped from Notes' own proxy and
 * stub classes) and answers from the login the web sign-in stored.
 *
 * ISAService codes: 1 registerCallback(clientId, clientSecret, package, cb) -> regCode
 *                   2 unregisterCallback(regCode) -> boolean
 *                   3 requestAccessToken(requestId, regCode, Bundle) -> boolean
 *                  11 second request type (requestId 1002), answered on callback code 9
 * ISACallback code 1: onReceiveAccessToken(requestId, isSuccess, Bundle)
 */
final class SaService extends Binder {
    private static final String TAG = SaBridge.TAG;
    static final String DESCRIPTOR = "com.msc.sa.aidl.ISAService";
    private static final String CB_DESCRIPTOR = "com.msc.sa.aidl.ISACallback";

    private static final class Client {
        final String clientId;
        final IBinder callback;
        Client(String clientId, IBinder callback) {
            this.clientId = clientId;
            this.callback = callback;
        }
    }

    private final Map<String, Client> mClients = new HashMap<>();
    private final ExecutorService mExec = Executors.newSingleThreadExecutor();
    private int mNextReg = 1;

    @Override
    protected boolean onTransact(int code, Parcel data, Parcel reply, int flags) throws RemoteException {
        if (code == INTERFACE_TRANSACTION) {
            reply.writeString(DESCRIPTOR);
            return true;
        }
        data.enforceInterface(DESCRIPTOR);
        switch (code) {
            case 1: {
                String clientId = data.readString();
                data.readString(); // client secret: always null from Notes
                String pkg = data.readString();
                IBinder cb = data.readStrongBinder();
                String reg = register(clientId, cb);
                Log.i(TAG, "registerCallback from " + pkg + " -> " + reg);
                reply.writeNoException();
                reply.writeString(reg);
                return true;
            }
            case 2: {
                String reg = data.readString();
                synchronized (mClients) {
                    mClients.remove(reg);
                }
                reply.writeNoException();
                reply.writeInt(1);
                return true;
            }
            case 3:
            case 11: {
                int requestId = data.readInt();
                String reg = data.readString();
                Bundle req = data.readInt() != 0 ? Bundle.CREATOR.createFromParcel(data) : new Bundle();
                Client c;
                synchronized (mClients) {
                    c = mClients.get(reg);
                }
                reply.writeNoException();
                if (c == null) {
                    Log.w(TAG, "request " + requestId + " with unknown registration " + reg);
                    reply.writeInt(0);
                    return true;
                }
                reply.writeInt(1);
                if (code == 3) {
                    mExec.execute(() -> answerAccessToken(c, requestId, req));
                } else {
                    Log.i(TAG, "request type 1002 (code 11): answered with success, no data");
                    mExec.execute(() -> deliver(c, 9, requestId, true, new Bundle()));
                }
                return true;
            }
            default:
                Log.w(TAG, "unhandled ISAService transaction " + code);
                return super.onTransact(code, data, reply, flags);
        }
    }

    private String register(String clientId, IBinder cb) {
        synchronized (mClients) {
            String reg = "snotes-" + (mNextReg++);
            mClients.put(reg, new Client(clientId, cb));
            return reg;
        }
    }

    private void answerAccessToken(Client c, int requestId, Bundle req) {
        Context ctx = SaBridge.context();
        Store s = ctx == null ? null : Store.get(ctx);
        if (s == null || !s.signedIn()) {
            Log.i(TAG, "token requested but not signed in");
            deliver(c, 1, requestId, false, error("SAC_0102", "Not signed in"));
            return;
        }
        String access = s.accessToken();
        String expired = req.getString("expired_access_token");
        boolean rejected = !TextUtils.isEmpty(expired) && expired.equals(access);
        if (TextUtils.isEmpty(access) || rejected || !s.accessTokenFresh()) {
            Log.i(TAG, "renewing access token (missing=" + TextUtils.isEmpty(access)
                    + ", rejected by Notes=" + rejected + ", expired=" + !s.accessTokenFresh() + ")");
            if (!refresh(s, c.clientId)) {
                deliver(c, 1, requestId, false, error("SAC_0402", "Sign in again"));
                return;
            }
            access = s.accessToken();
        }
        Bundle b = new Bundle();
        b.putString("access_token", access);
        b.putString("user_id", s.userId());
        b.putString("login_id", SaBridge.nonNull(s.loginId()));
        b.putString("api_server_url", s.apiServer());
        b.putString("auth_server_url", s.authServer());
        b.putString("server_url", s.apiServer());
        b.putString("cc", Locale.getDefault().getISO3Country().toUpperCase(Locale.ROOT));
        b.putLong("token_issue_time", s.issueTimeMs());
        b.putLong("token_expires_in", s.expiresInS());
        deliver(c, 1, requestId, true, b);
        Log.i(TAG, "access token delivered for request " + requestId);
    }

    private static Bundle error(String code, String message) {
        Bundle b = new Bundle();
        b.putString("error_code", code);
        b.putString("error_message", message);
        return b;
    }

    /** Renews the access token at Samsung's token server with the refresh token. */
    private static boolean refresh(Store s, String clientId) {
        String refresh = s.refreshToken();
        String host = s.authServer();
        if (TextUtils.isEmpty(refresh) || TextUtils.isEmpty(host)) {
            Log.w(TAG, "cannot renew: refresh token or auth server missing");
            return false;
        }
        if (TextUtils.isEmpty(clientId)) clientId = SaBridge.CLIENT_ID;
        String base = host.startsWith("http") ? host : "https://" + host;
        HttpURLConnection con = null;
        try {
            String form = "grant_type=refresh_token"
                    + "&refresh_token=" + URLEncoder.encode(refresh, "UTF-8")
                    + "&client_id=" + URLEncoder.encode(clientId, "UTF-8");
            con = (HttpURLConnection) new URL(base + "/auth/oauth2/token").openConnection();
            con.setRequestMethod("POST");
            con.setConnectTimeout(15000);
            con.setReadTimeout(15000);
            con.setDoOutput(true);
            con.setRequestProperty("Content-Type", "application/x-www-form-urlencoded");
            con.setRequestProperty("Accept", "application/json");
            try (OutputStream o = con.getOutputStream()) {
                o.write(form.getBytes(StandardCharsets.UTF_8));
            }
            int status = con.getResponseCode();
            String body = read(status < 400 ? con.getInputStream() : con.getErrorStream());
            if (status != 200) {
                Log.w(TAG, "token renewal refused: HTTP " + status + " " + errorSummary(body));
                return false;
            }
            JSONObject j = new JSONObject(body);
            String access = j.optString("access_token", null);
            if (TextUtils.isEmpty(access)) {
                Log.w(TAG, "token renewal reply had no access token");
                return false;
            }
            long exp = j.optLong("access_token_expires_in", j.optLong("expires_in", 0));
            s.saveRefreshed(access, exp, j.optString("refresh_token", null),
                    j.optLong("refresh_token_expires_in", 0));
            Log.i(TAG, "access token renewed, expires in " + exp + "s");
            return true;
        } catch (Exception ex) {
            Log.w(TAG, "token renewal failed: " + ex);
            return false;
        } finally {
            if (con != null) con.disconnect();
        }
    }

    /** Keeps only the error fields of a failed reply, never anything token-shaped. */
    private static String errorSummary(String body) {
        try {
            JSONObject j = new JSONObject(body);
            return "error=" + j.optString("error", j.optString("error_code", "?"))
                    + " description=" + j.optString("error_description", j.optString("error_message", ""));
        } catch (Exception ex) {
            return "(non-JSON reply, " + (body == null ? 0 : body.length()) + " chars)";
        }
    }

    private static String read(InputStream in) throws Exception {
        if (in == null) return "";
        try (InputStream i = in) {
            ByteArrayOutputStream bo = new ByteArrayOutputStream();
            byte[] buf = new byte[4096];
            int n;
            while ((n = i.read(buf)) > 0) bo.write(buf, 0, n);
            return bo.toString("UTF-8");
        }
    }

    private static void deliver(Client c, int callbackCode, int requestId, boolean ok, Bundle b) {
        Parcel d = Parcel.obtain();
        Parcel r = Parcel.obtain();
        try {
            d.writeInterfaceToken(CB_DESCRIPTOR);
            d.writeInt(requestId);
            d.writeInt(ok ? 1 : 0);
            d.writeInt(1);
            b.writeToParcel(d, 0);
            c.callback.transact(callbackCode, d, r, 0);
            r.readException();
        } catch (Exception ex) {
            Log.e(TAG, "callback " + callbackCode + " failed: " + ex);
        } finally {
            r.recycle();
            d.recycle();
        }
    }
}
