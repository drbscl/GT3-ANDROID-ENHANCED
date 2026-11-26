package org.gt3enhanced.android;

import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.ColorSpace;
import android.os.Build;

import java.nio.charset.StandardCharsets;

/** Straight-alpha PNG/JPEG pixels for the native texture-pack worker (API 24+). */
final class TextureImages {
    private TextureImages() {}

    // Called from JNI. Probe dimensions before allocating an Android bitmap.
    private static Bitmap decode(byte[] utf8Path) {
        String path = new String(utf8Path, StandardCharsets.UTF_8);
        BitmapFactory.Options options = new BitmapFactory.Options();
        options.inJustDecodeBounds = true;
        BitmapFactory.decodeFile(path, options);
        if (options.outWidth <= 0 || options.outHeight <= 0 || options.outWidth > 8192 || options.outHeight > 8192
                || (long) options.outWidth * options.outHeight > 16L * 1024 * 1024) return null;
        options.inJustDecodeBounds = false;
        options.inScaled = false;
        options.inPremultiplied = false;
        options.inPreferredConfig = Bitmap.Config.ARGB_8888;
        if (Build.VERSION.SDK_INT >= 26) options.inPreferredColorSpace = ColorSpace.get(ColorSpace.Named.SRGB);
        return BitmapFactory.decodeFile(path, options);
    }
}
