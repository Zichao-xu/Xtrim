// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

package org.axisnetwork.xtrim;

import android.content.Context;
import android.security.keystore.KeyGenParameterSpec;
import android.security.keystore.KeyProperties;
import java.nio.charset.StandardCharsets;
import java.security.Key;
import java.security.KeyStore;
import java.util.Map;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import javax.crypto.KeyGenerator;
import javax.crypto.Mac;

/** One invitation at a time, from the engine's second copy. A later one withdraws the earlier. */
final class Invitation {
    static { System.loadLibrary("invite"); }
    private static final ExecutorService queue = Executors.newSingleThreadExecutor();
    private static volatile Invitation current;
    private volatile String state = "preparing", code = "";

    private native int run(String home, byte[] key, int seconds);

    // Called by the engine: the text once, then null to ask whether the offer still stands.
    private boolean offer(String text) {
        if (text != null) {
            code = text;
            state = "ready";
        }
        return current == this;
    }

    static void start(Context context, int seconds) {
        String home = context.getNoBackupFilesDir().getAbsolutePath();
        Invitation next = new Invitation();
        current = next;
        queue.execute(() -> {
            if (current != next) return;
            byte[] key = deviceKey();
            int rc = key == null ? -1 : next.run(home, key, seconds);
            next.state = rc == 0 ? "joined" : rc > 0 ? "expired" : "failed";
        });
    }

    static void withdraw() { current = null; }

    static Map<String, String> status() {
        Invitation now = current;
        if (now == null) return Map.of("state", "none");
        String state = now.state; // written after the code
        return Map.of("state", state, "code", state.equals("ready") ? now.code : "");
    }

    /** Unlocks the administrator key of a network this device started. Bound to its keystore. */
    static byte[] deviceKey() {
        try {
            String name = "administrator";
            KeyStore store = KeyStore.getInstance("AndroidKeyStore");
            store.load(null);
            Key key = store.getKey(name, null);
            if (key == null) {
                KeyGenerator generator = KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_HMAC_SHA256, "AndroidKeyStore");
                generator.init(new KeyGenParameterSpec.Builder(name, KeyProperties.PURPOSE_SIGN).build());
                key = generator.generateKey();
            }
            Mac mac = Mac.getInstance("HmacSHA256");
            mac.init(key);
            return mac.doFinal("Xtrim administrator".getBytes(StandardCharsets.UTF_8));
        } catch (Exception e) { return null; }
    }
}
