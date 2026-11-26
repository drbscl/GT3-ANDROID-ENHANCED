package org.gt3enhanced.android;

import android.content.Context;
import android.widget.Toast;

/** Uses the same app-private gt3pc.ini that the game process loads on boot. */
final class LauncherProfile {
    private LauncherProfile() {}

    static native String read(String section, String key, String fallback);
    static native boolean write(String section, String key, String value);
    static native boolean writeBatch(String section, String[] keys, String[] values);

    static boolean save(Context context, String section, String key, String value) {
        return showResult(context, write(section, key, value));
    }

    static boolean saveBatch(Context context, String section, String[] keys, String[] values) {
        return showResult(context, writeBatch(section, keys, values));
    }

    private static boolean showResult(Context context, boolean saved) {
        if (!saved) Toast.makeText(context, R.string.settings_save_failed, Toast.LENGTH_LONG).show();
        return saved;
    }
}
