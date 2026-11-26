package org.gt3enhanced.android;

import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;

/** Android's event vocabulary, shared by gameplay and binding capture. */
final class ControllerDevice {
    static final int KEYBOARD = 0, CONTROLLER = 1, WHEEL = 2, AUXILIARY = 3;
    static final String[] PAD_BUTTONS = {"south", "east", "west", "north", "back", "guide", "start",
            "leftstick", "rightstick", "leftshoulder", "rightshoulder", "dpup", "dpdown", "dpleft", "dpright",
            "misc1", "paddle1", "paddle2", "paddle3", "paddle4", "touchpad", "misc2", "misc3", "misc4", "misc5", "misc6"};
    static final String[] PAD_AXES = {"leftx", "lefty", "rightx", "righty", "lefttrigger", "righttrigger"};

    private static final int[] PAD_KEYS = {KeyEvent.KEYCODE_BUTTON_A, KeyEvent.KEYCODE_BUTTON_B,
            KeyEvent.KEYCODE_BUTTON_X, KeyEvent.KEYCODE_BUTTON_Y, KeyEvent.KEYCODE_BUTTON_SELECT,
            KeyEvent.KEYCODE_BUTTON_MODE, KeyEvent.KEYCODE_BUTTON_START, KeyEvent.KEYCODE_BUTTON_THUMBL,
            KeyEvent.KEYCODE_BUTTON_THUMBR, KeyEvent.KEYCODE_BUTTON_L1, KeyEvent.KEYCODE_BUTTON_R1,
            KeyEvent.KEYCODE_DPAD_UP, KeyEvent.KEYCODE_DPAD_DOWN, KeyEvent.KEYCODE_DPAD_LEFT,
            KeyEvent.KEYCODE_DPAD_RIGHT, KeyEvent.KEYCODE_BUTTON_C, KeyEvent.KEYCODE_BUTTON_Z};

    // The app's deterministic extra raw joystick axes, after the canonical
    // controller/wheel axes. Never index getMotionRanges() by enumeration order.
    private static final int[] JOY_AXES = {MotionEvent.AXIS_X, MotionEvent.AXIS_Y, MotionEvent.AXIS_Z,
            MotionEvent.AXIS_RX, MotionEvent.AXIS_RY, MotionEvent.AXIS_RZ, MotionEvent.AXIS_THROTTLE,
            MotionEvent.AXIS_RUDDER, MotionEvent.AXIS_BRAKE, MotionEvent.AXIS_GAS, MotionEvent.AXIS_LTRIGGER,
            MotionEvent.AXIS_RTRIGGER, MotionEvent.AXIS_GENERIC_1, MotionEvent.AXIS_GENERIC_2,
            MotionEvent.AXIS_GENERIC_3, MotionEvent.AXIS_GENERIC_4};

    final InputDevice input;
    final int wheelProfile;
    final int[] axes = new int[16];
    private final InputDevice.MotionRange[] ranges = new InputDevice.MotionRange[MotionEvent.AXIS_GENERIC_16 + 1];
    private final int rightX, rightY;
    private int[] auxiliaryRest;
    int kind, axisMask, hat, wheelActivity;

    ControllerDevice(InputDevice input) {
        this.input = input;
        for (InputDevice.MotionRange range : input.getMotionRanges()) {
            int axis = range.getAxis();
            if ((range.getSource() & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK
                    && axis >= 0 && axis < ranges.length && range.getRange() > 0)
                ranges[axis] = range;
        }
        rightX = hasAxis(MotionEvent.AXIS_Z) && hasAxis(MotionEvent.AXIS_RZ) ? MotionEvent.AXIS_Z : MotionEvent.AXIS_RX;
        rightY = rightX == MotionEvent.AXIS_Z ? MotionEvent.AXIS_RZ : MotionEvent.AXIS_RY;
        wheelProfile = GameWheelInput.profile(this);
        if (input.isVirtual()) kind = KEYBOARD;
        else if (wheelProfile != 0) kind = WHEEL;
        else if (input.supportsSource(InputDevice.SOURCE_GAMEPAD)
                || (input.supportsSource(InputDevice.SOURCE_DPAD) && input.getKeyboardType() != InputDevice.KEYBOARD_TYPE_ALPHABETIC)
                || (hasAxis(MotionEvent.AXIS_X) && hasAxis(MotionEvent.AXIS_Y))) kind = CONTROLLER;
        else if (input.supportsSource(InputDevice.SOURCE_JOYSTICK)) kind = AUXILIARY;
        else kind = KEYBOARD;
    }

    boolean canSteer() { return !input.isVirtual() && (hasAxis(MotionEvent.AXIS_WHEEL) || hasAxis(MotionEvent.AXIS_X)); }
    boolean hasAxis(int axis) { return axis >= 0 && axis < ranges.length && ranges[axis] != null; }

    int knownPadButtons() {
        if (kind != CONTROLLER) return 0;
        boolean[] present = input.hasKeys(PAD_KEYS);
        int mask = 0;
        for (int i = 0; i < present.length; ++i)
            if (present[i]) mask |= 1 << padButton(PAD_KEYS[i]);
        return mask;
    }

    float unit(MotionEvent event, int axis) {
        if (!hasAxis(axis)) return 0;
        InputDevice.MotionRange r = ranges[axis];
        return Math.max(0, Math.min(1, (event.getAxisValue(axis) - r.getMin()) / r.getRange()));
    }

    private float centered(MotionEvent event, int axis) {
        if (!hasAxis(axis)) return 0;
        InputDevice.MotionRange r = ranges[axis];
        if (r.getMin() >= 0 || r.getMax() <= 0) return 2 * unit(event, axis) - 1;
        float v = event.getAxisValue(axis);
        return Math.max(-1, Math.min(1, v / (v < 0 ? -r.getMin() : r.getMax())));
    }

    boolean aboveFlat(MotionEvent event, int axis, boolean centered) {
        if (!hasAxis(axis)) return false;
        InputDevice.MotionRange r = ranges[axis];
        float rest = centered ? (r.getMin() < 0 && r.getMax() > 0 ? 0 : (r.getMax() + r.getMin()) * .5f)
                              : r.getMin();
        return Math.abs(event.getAxisValue(axis) - rest) > r.getFlat();
    }

    void put(int axis, float value) {
        axes[axis] = Math.round(value * (value < 0 ? 32768 : 32767));
        axisMask |= 1 << axis;
    }

    void putPedal(int axis, float value) { put(axis, value * 2 - 1); }

    private void putIfPresent(MotionEvent event, int target, int axis) {
        if (hasAxis(axis)) put(target, centered(event, axis));
    }

    private boolean stickActive(MotionEvent event, int x, int y, float vx, float vy) {
        return vx * vx + vy * vy >= .18f * .18f && (aboveFlat(event, x, true) || aboveFlat(event, y, true));
    }

    boolean motion(MotionEvent event) {
        axisMask = 0;
        float x = event.getAxisValue(MotionEvent.AXIS_HAT_X), y = event.getAxisValue(MotionEvent.AXIS_HAT_Y);
        hat = (y < -.5f ? 1 : y > .5f ? 4 : 0) | (x < -.5f ? 8 : x > .5f ? 2 : 0);
        if (kind == WHEEL) {
            wheelActivity = GameWheelInput.motion(this, event);
            for (int i = 4; i < axes.length; ++i) putIfPresent(event, i, JOY_AXES[i - 3]);
            return hat != 0 || wheelActivity != 0;
        }
        if (kind == CONTROLLER) {
            putIfPresent(event, 0, MotionEvent.AXIS_X);
            putIfPresent(event, 1, MotionEvent.AXIS_Y);
            putIfPresent(event, 2, rightX);
            putIfPresent(event, 3, rightY);
            float lt = Math.max(unit(event, MotionEvent.AXIS_LTRIGGER), unit(event, MotionEvent.AXIS_BRAKE));
            float rt = Math.max(unit(event, MotionEvent.AXIS_RTRIGGER), unit(event, MotionEvent.AXIS_GAS));
            if (hasAxis(MotionEvent.AXIS_LTRIGGER) || hasAxis(MotionEvent.AXIS_BRAKE)) put(4, lt);
            if (hasAxis(MotionEvent.AXIS_RTRIGGER) || hasAxis(MotionEvent.AXIS_GAS)) put(5, rt);
            for (int i = 6; i < axes.length; ++i) putIfPresent(event, i, JOY_AXES[i]);
            return hat != 0 || stickActive(event, MotionEvent.AXIS_X, MotionEvent.AXIS_Y,
                    centered(event, MotionEvent.AXIS_X), centered(event, MotionEvent.AXIS_Y))
                    || stickActive(event, rightX, rightY, centered(event, rightX), centered(event, rightY))
                    || (lt > .10f && (aboveFlat(event, MotionEvent.AXIS_LTRIGGER, false) || aboveFlat(event, MotionEvent.AXIS_BRAKE, false)))
                    || (rt > .10f && (aboveFlat(event, MotionEvent.AXIS_RTRIGGER, false) || aboveFlat(event, MotionEvent.AXIS_GAS, false)));
        }
        for (int i = 0; i < axes.length; ++i) putIfPresent(event, i, JOY_AXES[i]);
        if (auxiliaryRest == null) auxiliaryRest = axes.clone();
        for (int i = 0; i < axes.length; ++i)
            if ((axisMask & (1 << i)) != 0 && Math.abs(axes[i] - auxiliaryRest[i]) > 5900) return true;
        return hat != 0;
    }

    static int padButton(int code) {
        return switch (code) {
            case KeyEvent.KEYCODE_BUTTON_A, KeyEvent.KEYCODE_DPAD_CENTER -> 0;
            case KeyEvent.KEYCODE_BUTTON_B -> 1;
            case KeyEvent.KEYCODE_BUTTON_X -> 2;
            case KeyEvent.KEYCODE_BUTTON_Y -> 3;
            case KeyEvent.KEYCODE_BUTTON_SELECT -> 4;
            case KeyEvent.KEYCODE_BUTTON_MODE -> 5;
            case KeyEvent.KEYCODE_BUTTON_START -> 6;
            case KeyEvent.KEYCODE_BUTTON_THUMBL -> 7;
            case KeyEvent.KEYCODE_BUTTON_THUMBR -> 8;
            case KeyEvent.KEYCODE_BUTTON_L1 -> 9;
            case KeyEvent.KEYCODE_BUTTON_R1 -> 10;
            case KeyEvent.KEYCODE_DPAD_UP -> 11;
            case KeyEvent.KEYCODE_DPAD_DOWN -> 12;
            case KeyEvent.KEYCODE_DPAD_LEFT -> 13;
            case KeyEvent.KEYCODE_DPAD_RIGHT -> 14;
            case KeyEvent.KEYCODE_BUTTON_C -> 15;
            case KeyEvent.KEYCODE_BUTTON_Z -> 21;
            default -> -1;
        };
    }

    static int trigger(int code) {
        return code == KeyEvent.KEYCODE_BUTTON_L2 ? 0 : code == KeyEvent.KEYCODE_BUTTON_R2 ? 1 : -1;
    }

    static int direction(int code) {
        return switch (code) {
            case KeyEvent.KEYCODE_DPAD_UP -> 1;
            case KeyEvent.KEYCODE_DPAD_RIGHT -> 2;
            case KeyEvent.KEYCODE_DPAD_DOWN -> 4;
            case KeyEvent.KEYCODE_DPAD_LEFT -> 8;
            default -> 0;
        };
    }

    static int scanButton(int scan) {
        if (scan >= 288 && scan <= 303) return scan - 288;  // Linux BTN_JOYSTICK
        if (scan >= 704 && scan <= 735) return scan - 688;  // Linux BTN_TRIGGER_HAPPY
        return -1;
    }

    int joyButton(KeyEvent event) {
        if (kind == WHEEL) return GameWheelInput.button(this, event);
        int code = event.getKeyCode();
        if (code >= KeyEvent.KEYCODE_BUTTON_1 && code <= KeyEvent.KEYCODE_BUTTON_16) return code - KeyEvent.KEYCODE_BUTTON_1;
        int raw = scanButton(event.getScanCode());
        if (raw >= 0) return raw;
        int pad = padButton(code);
        if (pad >= 0) return pad;
        int trigger = trigger(code);
        return trigger >= 0 ? 26 + trigger : -1;
    }

    static int virtualKey(int code) {
        if (code >= KeyEvent.KEYCODE_A && code <= KeyEvent.KEYCODE_Z) return 'A' + code - KeyEvent.KEYCODE_A;
        if (code >= KeyEvent.KEYCODE_0 && code <= KeyEvent.KEYCODE_9) return '0' + code - KeyEvent.KEYCODE_0;
        if (code >= KeyEvent.KEYCODE_NUMPAD_0 && code <= KeyEvent.KEYCODE_NUMPAD_9) return 0x60 + code - KeyEvent.KEYCODE_NUMPAD_0;
        if (code >= KeyEvent.KEYCODE_F1 && code <= KeyEvent.KEYCODE_F12) return 0x70 + code - KeyEvent.KEYCODE_F1;
        return switch (code) {
            case KeyEvent.KEYCODE_DPAD_UP -> 0x26;
            case KeyEvent.KEYCODE_DPAD_DOWN -> 0x28;
            case KeyEvent.KEYCODE_DPAD_LEFT -> 0x25;
            case KeyEvent.KEYCODE_DPAD_RIGHT -> 0x27;
            case KeyEvent.KEYCODE_DPAD_CENTER, KeyEvent.KEYCODE_ENTER, KeyEvent.KEYCODE_NUMPAD_ENTER -> 0x0d;
            case KeyEvent.KEYCODE_DEL -> 0x08;
            case KeyEvent.KEYCODE_TAB -> 0x09;
            case KeyEvent.KEYCODE_ESCAPE -> 0x1b;
            case KeyEvent.KEYCODE_SPACE -> 0x20;
            case KeyEvent.KEYCODE_PAGE_UP -> 0x21;
            case KeyEvent.KEYCODE_PAGE_DOWN -> 0x22;
            case KeyEvent.KEYCODE_MOVE_END -> 0x23;
            case KeyEvent.KEYCODE_MOVE_HOME -> 0x24;
            case KeyEvent.KEYCODE_INSERT -> 0x2d;
            case KeyEvent.KEYCODE_FORWARD_DEL -> 0x2e;
            case KeyEvent.KEYCODE_SHIFT_LEFT, KeyEvent.KEYCODE_SHIFT_RIGHT -> 0x10;
            case KeyEvent.KEYCODE_CTRL_LEFT, KeyEvent.KEYCODE_CTRL_RIGHT -> 0x11;
            case KeyEvent.KEYCODE_ALT_LEFT, KeyEvent.KEYCODE_ALT_RIGHT -> 0x12;
            case KeyEvent.KEYCODE_NUMPAD_MULTIPLY -> 0x6a;
            case KeyEvent.KEYCODE_NUMPAD_ADD -> 0x6b;
            case KeyEvent.KEYCODE_NUMPAD_SUBTRACT -> 0x6d;
            case KeyEvent.KEYCODE_NUMPAD_DOT -> 0x6e;
            case KeyEvent.KEYCODE_NUMPAD_DIVIDE -> 0x6f;
            case KeyEvent.KEYCODE_SEMICOLON -> 0xba;
            case KeyEvent.KEYCODE_EQUALS -> 0xbb;
            case KeyEvent.KEYCODE_COMMA -> 0xbc;
            case KeyEvent.KEYCODE_MINUS -> 0xbd;
            case KeyEvent.KEYCODE_PERIOD -> 0xbe;
            case KeyEvent.KEYCODE_SLASH -> 0xbf;
            case KeyEvent.KEYCODE_GRAVE -> 0xc0;
            case KeyEvent.KEYCODE_LEFT_BRACKET -> 0xdb;
            case KeyEvent.KEYCODE_BACKSLASH -> 0xdc;
            case KeyEvent.KEYCODE_RIGHT_BRACKET -> 0xdd;
            case KeyEvent.KEYCODE_APOSTROPHE -> 0xde;
            default -> 0;
        };
    }
}
