package org.gt3enhanced.android;

import android.content.Context;
import java.io.File;

/** Launcher access to the same gt3pc.ini control profiles as the game. */
final class ControllerSettings {
    static {
        System.loadLibrary("gt3_android_launcher");
    }

    static final int CONTROLLER_1 = 0, CONTROLLER_2 = 1, WHEEL_1 = 2, WHEEL_2 = 3;
    static final int H_SHIFTER_1 = 5, H_SHIFTER_2 = 6;

    private static final int DEADZONE = 0, INPUT = 1, STEERING_FILTER = 2, STEERING_CURVE = 3;
    private final String ini;

    ControllerSettings(Context context) {
        ini = new File(context.getFilesDir(), "gt3pc.ini").getAbsolutePath();
    }

    private static native String[] names(int profile, boolean deadzones);
    private static native String readBinding(String ini, int profile, int row, int slot);
    private static native String[] readBindings(String ini, int profile);
    private static native int automaticShifterRows(String ini, int profile);
    private static native boolean writeBinding(String ini, int profile, int row, int slot, String text);
    private static native int readValue(String ini, int profile, int field, int index);
    private static native boolean writeValue(String ini, int profile, int field, int index, int value);
    private static native String readWheelDevice(String ini, int profile, boolean resolveSteering);
    private static native boolean writeWheelDevice(String ini, int profile, String name);
    private static native String readWheelCalibrationId(String ini, int profile);
    private static native int[] readWheelCalibration(String ini, int profile, String descriptor);
    private static native boolean writeWheelCalibration(String ini, int profile, String descriptor, int[] values);

    String[] controlNames(int profile) { return names(profile, false); }
    String[] deadzoneNames(int profile) { return names(profile, true); }
    String binding(int profile, int row, int slot) { return readBinding(ini, profile, row, slot); }
    String[] bindings(int profile) { return readBindings(ini, profile); }
    int automaticShifterRows(int profile) { return automaticShifterRows(ini, profile); }
    boolean setBinding(int profile, int row, int slot, String text) { return writeBinding(ini, profile, row, slot, text); }
    int deadzone(int profile, int index) { return readValue(ini, profile, DEADZONE, index); }
    boolean setDeadzone(int profile, int index, int percent) { return writeValue(ini, profile, DEADZONE, index, percent); }
    boolean prefersController(int profile) { return readValue(ini, profile, INPUT, 0) != 0; }
    boolean setPrefersController(int profile, boolean controller) { return writeValue(ini, profile, INPUT, 0, controller ? 1 : 0); }
    boolean steeringFilter(int profile) { return readValue(ini, profile, STEERING_FILTER, 0) != 0; }
    boolean setSteeringFilter(int profile, boolean enabled) { return writeValue(ini, profile, STEERING_FILTER, 0, enabled ? 1 : 0); }
    int steeringCurve(int profile) { return readValue(ini, profile, STEERING_CURVE, 0); }
    boolean setSteeringCurve(int profile, int curve) { return writeValue(ini, profile, STEERING_CURVE, 0, curve); }
    String wheelDevice(int profile) { return readWheelDevice(ini, profile, false); }
    String wheelMatch(int profile) { return readWheelDevice(ini, profile, true); }
    boolean setWheelDevice(int profile, String name) { return writeWheelDevice(ini, profile, name); }
    String wheelCalibrationId(int profile) { return readWheelCalibrationId(ini, profile); }
    int[] wheelCalibration(int profile, String descriptor) { return readWheelCalibration(ini, profile, descriptor); }
    boolean setWheelCalibration(int profile, String descriptor, int[] values) {
        return writeWheelCalibration(ini, profile, descriptor, values);
    }
    boolean resetWheelCalibration(int profile) { return writeWheelCalibration(ini, profile, null, null); }

    // Android's public InputDevice API provides axes/ranges and vibration only.
    // This backend has no directional torque or hardware calibration protocol.
    static boolean supportsWheelForceFeedback() { return false; }
    static boolean supportsHardwareWheelCalibration() { return false; }
}
