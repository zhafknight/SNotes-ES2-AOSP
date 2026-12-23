package snotes.sa;

import android.content.Context;
import android.content.SharedPreferences;
import android.net.Uri;
import android.security.keystore.KeyGenParameterSpec;
import android.security.keystore.KeyProperties;
import android.text.TextUtils;
import android.util.Base64;
import android.util.Log;

import java.nio.charset.StandardCharsets;
import java.security.KeyStore;

import javax.crypto.Cipher;
import javax.crypto.KeyGenerator;
import javax.crypto.SecretKey;
import javax.crypto.spec.GCMParameterSpec;

/**
 * The Samsung login kept by Notes' web sign-in.
 *
 * Tokens are encrypted with an AES key held in the Android Keystore and never
 * logged. Everything else (login ID, user ID, server addresses, expiry times)
 * is plain SharedPreferences in Notes' private data.
 */
final class Store {
    private static final String TAG = SaBridge.TAG;
    private static final String PREFS = "snotes_sa";
    private static final String KEY_ALIAS = "snotes_sa";

    private static Store sInstance;

    private final SharedPreferences mPrefs;

    private Store(Context c) {
        mPrefs = c.getApplicationContext().getSharedPreferences(PREFS, Context.MODE_PRIVATE);
    }

    static synchronized Store get(Context c) {
        if (sInstance == null) sInstance = new Store(c);
        return sInstance;
    }

    boolean signedIn() {
        return !TextUtils.isEmpty(mPrefs.getString("enc_refresh", null))
                || !TextUtils.isEmpty(mPrefs.getString("enc_access", null));
    }

    /** The name Notes shows for the account: the email typed on the sign-in page, else the user ID. */
    String loginId() {
        if (!signedIn()) return null;
        String id = mPrefs.getString("login_id", null);
        return TextUtils.isEmpty(id) ? mPrefs.getString("user_id", null) : id;
    }

    String userId() { return mPrefs.getString("user_id", null); }
    String apiServer() { return mPrefs.getString("api_server_url", null); }
    String authServer() { return mPrefs.getString("auth_server_url", null); }
    long issueTimeMs() { return mPrefs.getLong("issue_time", 0); }
    long expiresInS() { return mPrefs.getLong("expires_in", 0); }
    String accessToken() { return decrypt(mPrefs.getString("enc_access", null)); }
    String refreshToken() { return decrypt(mPrefs.getString("enc_refresh", null)); }

    boolean accessTokenFresh() {
        long exp = expiresInS();
        if (exp <= 0) exp = 3600;
        return System.currentTimeMillis() < issueTimeMs() + exp * 1000L - 120_000L;
    }

    /** Called with the URL Samsung's sign-in page finishes on. */
    void saveFromSignInUri(Uri u) {
        String access = u.getQueryParameter("access_token");
        if (TextUtils.isEmpty(access)) {
            Log.e(TAG, "sign-in finished without an access token");
            return;
        }
        SharedPreferences.Editor e = mPrefs.edit().clear();
        e.putString("enc_access", encrypt(access));
        e.putString("enc_refresh", encrypt(u.getQueryParameter("refresh_token")));
        e.putString("user_id", u.getQueryParameter("userId"));
        e.putString("login_id", u.getQueryParameter("inputEmailID"));
        e.putString("api_server_url", u.getQueryParameter("api_server_url"));
        e.putString("auth_server_url", u.getQueryParameter("auth_server_url"));
        e.putLong("issue_time", System.currentTimeMillis());
        e.putLong("expires_in", parseLong(u.getQueryParameter("access_token_expires_in")));
        e.putLong("refresh_expires_in", parseLong(u.getQueryParameter("refresh_token_expires_in")));
        e.apply();
        Log.i(TAG, "signed in: user ID present=" + !TextUtils.isEmpty(userId())
                + ", refresh token present=" + !TextUtils.isEmpty(refreshToken())
                + ", api server=" + apiServer() + ", auth server=" + authServer());
    }

    void saveRefreshed(String access, long expiresIn, String refresh, long refreshExpiresIn) {
        SharedPreferences.Editor e = mPrefs.edit();
        e.putString("enc_access", encrypt(access));
        if (!TextUtils.isEmpty(refresh)) e.putString("enc_refresh", encrypt(refresh));
        e.putLong("issue_time", System.currentTimeMillis());
        if (expiresIn > 0) e.putLong("expires_in", expiresIn);
        if (refreshExpiresIn > 0) e.putLong("refresh_expires_in", refreshExpiresIn);
        e.apply();
    }

    void clear() {
        mPrefs.edit().clear().apply();
        Log.i(TAG, "signed out");
    }

    static long parseLong(String s) {
        if (TextUtils.isEmpty(s)) return 0;
        try {
            return Long.decode(s.trim());
        } catch (NumberFormatException ex) {
            return 0;
        }
    }

    // ---- Keystore encryption ----

    private static SecretKey key() throws Exception {
        KeyStore ks = KeyStore.getInstance("AndroidKeyStore");
        ks.load(null);
        if (!ks.containsAlias(KEY_ALIAS)) {
            KeyGenerator kg = KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, "AndroidKeyStore");
            kg.init(new KeyGenParameterSpec.Builder(KEY_ALIAS,
                    KeyProperties.PURPOSE_ENCRYPT | KeyProperties.PURPOSE_DECRYPT)
                    .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
                    .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
                    .setKeySize(256)
                    .build());
            return kg.generateKey();
        }
        return (SecretKey) ks.getKey(KEY_ALIAS, null);
    }

    private static String encrypt(String plain) {
        if (TextUtils.isEmpty(plain)) return null;
        try {
            Cipher c = Cipher.getInstance("AES/GCM/NoPadding");
            c.init(Cipher.ENCRYPT_MODE, key());
            byte[] iv = c.getIV();
            byte[] ct = c.doFinal(plain.getBytes(StandardCharsets.UTF_8));
            byte[] out = new byte[1 + iv.length + ct.length];
            out[0] = (byte) iv.length;
            System.arraycopy(iv, 0, out, 1, iv.length);
            System.arraycopy(ct, 0, out, 1 + iv.length, ct.length);
            return Base64.encodeToString(out, Base64.NO_WRAP);
        } catch (Exception ex) {
            Log.e(TAG, "cannot encrypt a token: " + ex);
            return null;
        }
    }

    private static String decrypt(String stored) {
        if (TextUtils.isEmpty(stored)) return null;
        try {
            byte[] in = Base64.decode(stored, Base64.NO_WRAP);
            int ivLen = in[0];
            Cipher c = Cipher.getInstance("AES/GCM/NoPadding");
            c.init(Cipher.DECRYPT_MODE, key(), new GCMParameterSpec(128, in, 1, ivLen));
            byte[] pt = c.doFinal(in, 1 + ivLen, in.length - 1 - ivLen);
            return new String(pt, StandardCharsets.UTF_8);
        } catch (Exception ex) {
            Log.e(TAG, "cannot decrypt a token: " + ex);
            return null;
        }
    }
}
