package org.gt3enhanced.android;

import android.view.Display;

import java.util.Arrays;

/** Refresh requests are limited to the device's current output resolution. */
final class GameDisplayModes {
    private GameDisplayModes() {}

    static int[] refreshRates(Display display) {
        if (display == null) return new int[0];
        Display.Mode current = display.getMode();
        return Arrays.stream(display.getSupportedModes())
                .filter(mode -> sameResolution(current, mode))
                .mapToInt(mode -> Math.round(mode.getRefreshRate()))
                .filter(hz -> hz > 0)
                .sorted().distinct().toArray();
    }

    static int modeAtRate(Display display, int hz) {
        if (display == null || hz <= 0) return 0;
        Display.Mode current = display.getMode();
        if (Math.round(current.getRefreshRate()) == hz) return current.getModeId();
        int match = 0;
        float closest = Float.POSITIVE_INFINITY;
        for (Display.Mode mode : display.getSupportedModes()) {
            if (!sameResolution(current, mode) || Math.round(mode.getRefreshRate()) != hz) continue;
            float error = Math.abs(mode.getRefreshRate() - hz);
            if (error < closest) {
                closest = error;
                match = mode.getModeId();
            }
        }
        return match;
    }

    private static boolean sameResolution(Display.Mode a, Display.Mode b) {
        return a.getPhysicalWidth() == b.getPhysicalWidth() && a.getPhysicalHeight() == b.getPhysicalHeight();
    }
}
