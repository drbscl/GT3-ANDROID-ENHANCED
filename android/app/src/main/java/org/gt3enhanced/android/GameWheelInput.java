package org.gt3enhanced.android;

import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;

final class GameWheelInput {
    private static native int profile(int vendor, int product, boolean wheelAxis, boolean xAxis);
    private static native void submit(boolean connected, int steer, int gas, int brake,
                                      int buttons, int hat, int clutch, int gate, boolean gateHeld);
    private static native void controllerClutch(int value);
    private static native void keyboardGate(int gate, boolean down);

    private int id = -1;
    private int steering = 512, gas, brake, buttons, hat = 8, clutch = -1, gate = -1;
    private int wheelDirections, axisDirections;
    private boolean gateHeld;

    private static int profile(InputDevice device) {
        if (device == null || device.isVirtual() || !device.supportsSource(InputDevice.SOURCE_JOYSTICK)) return 0;
        return profile(device.getVendorId(), device.getProductId(),
                range(device, MotionEvent.AXIS_WHEEL) != null, range(device, MotionEvent.AXIS_X) != null);
    }

    private static InputDevice.MotionRange range(InputDevice device, int axis) {
        InputDevice.MotionRange m = device.getMotionRange(axis, InputDevice.SOURCE_JOYSTICK);
        return m != null && m.getRange() > 0 ? m : null;
    }

    private static float normalized(MotionEvent event, InputDevice device, int axis) {
        InputDevice.MotionRange m = range(device, axis);
        return m == null ? 0 : Math.max(0, Math.min(1, (event.getAxisValue(axis) - m.getMin()) / m.getRange()));
    }

    private void select(int device) {
        if (id != device) {
            resetWheel();
            id = device;
        }
    }

    private void publish() { submit(id != -1, steering, gas, brake, buttons, hat, clutch, gate, gateHeld); }

    void resetWheel() {
        id = -1;
        steering = 512;
        gas = brake = buttons = wheelDirections = axisDirections = 0;
        hat = 8;
        clutch = gate = -1;
        gateHeld = false;
        publish();
    }

    void reset() {
        resetWheel();
        controllerClutch(-1);
        keyboardGate(-1, false);
    }

    void disconnect(int device) { if (id == device) resetWheel(); }

    private void updateHat() {
        int d = wheelDirections | axisDirections;
        int x = ((d >> 1) & 1) - ((d >> 3) & 1);
        int y = ((d >> 2) & 1) - (d & 1);
        hat = y < 0 ? (x < 0 ? 7 : x > 0 ? 1 : 0) : y > 0 ? (x < 0 ? 5 : x > 0 ? 3 : 4)
                : x < 0 ? 6 : x > 0 ? 2 : 8;
    }

    boolean motion(MotionEvent event) {
        if (!event.isFromSource(InputDevice.SOURCE_JOYSTICK) || event.getAction() != MotionEvent.ACTION_MOVE) return false;
        InputDevice device = event.getDevice();
        int kind = profile(device);
        if (kind == 0) return false;
        int turn = range(device, MotionEvent.AXIS_WHEEL) != null ? MotionEvent.AXIS_WHEEL : MotionEvent.AXIS_X;
        int newSteering = Math.round(1023 * normalized(event, device, turn));
        boolean labeledGas = range(device, MotionEvent.AXIS_GAS) != null;
        boolean labeledBrake = range(device, MotionEvent.AXIS_BRAKE) != null;
        int gasAxis = kind == 3 ? MotionEvent.AXIS_Z : MotionEvent.AXIS_Y;
        int brakeAxis = kind == 4 ? MotionEvent.AXIS_Z : MotionEvent.AXIS_RZ;
        if (range(device, brakeAxis) == null && kind != 3)
            brakeAxis = brakeAxis == MotionEvent.AXIS_RZ ? MotionEvent.AXIS_Z : MotionEvent.AXIS_RZ;
        int newGas, newBrake;
        if ((kind == 2 || kind == 4) && !labeledGas && !labeledBrake && range(device, brakeAxis) == null
                && range(device, MotionEvent.AXIS_Y) != null) {
            float value = normalized(event, device, MotionEvent.AXIS_Y) * 2 - 1;
            newGas = Math.round(255 * Math.max(0, -value));
            newBrake = Math.round(255 * Math.max(0, value));
        } else {
            newGas = pedal(event, device, labeledGas, MotionEvent.AXIS_GAS, gasAxis, kind);
            newBrake = pedal(event, device, labeledBrake, MotionEvent.AXIS_BRAKE, brakeAxis, kind);
        }
        int newClutch = kind == 3 && range(device, MotionEvent.AXIS_Y) != null
                ? Math.round(255 * (1 - normalized(event, device, MotionEvent.AXIS_Y))) : -1;
        float dx = event.getAxisValue(MotionEvent.AXIS_HAT_X), dy = event.getAxisValue(MotionEvent.AXIS_HAT_Y);
        int newDirections = (dy < -.5f ? 1 : dy > .5f ? 4 : 0) | (dx < -.5f ? 8 : dx > .5f ? 2 : 0);
        if (!active(event.getDeviceId()) && Math.abs(newSteering - 512) < 40 && newGas < 24
                && newBrake < 24 && newClutch < 24 && newDirections == 0) return true;
        select(event.getDeviceId());
        steering = newSteering;
        gas = newGas;
        brake = newBrake;
        clutch = newClutch;
        axisDirections = newDirections;
        updateHat();
        publish();
        return true;
    }

    private static int pedal(MotionEvent event, InputDevice device, boolean labeled, int axis, int fallback, int kind) {
        if (labeled) return Math.round(255 * normalized(event, device, axis));
        return kind > 1 && range(device, fallback) != null
                ? Math.round(255 * (1 - normalized(event, device, fallback))) : 0;
    }

    boolean key(KeyEvent event) {
        int code = event.getKeyCode();
        boolean down = event.getAction() == KeyEvent.ACTION_DOWN;
        if (event.getAction() != KeyEvent.ACTION_UP && !down) return false;
        int keyboard = code == KeyEvent.KEYCODE_NUMPAD_SUBTRACT ? 10
                : code >= KeyEvent.KEYCODE_NUMPAD_0 && code <= KeyEvent.KEYCODE_NUMPAD_9
                  ? code - KeyEvent.KEYCODE_NUMPAD_0 : -1;
        if (event.isFromSource(InputDevice.SOURCE_KEYBOARD) && keyboard >= 0) {
            keyboardGate(keyboard, down);
            return true;
        }
        if ((code == KeyEvent.KEYCODE_BUTTON_C || code == KeyEvent.KEYCODE_SPACE) && profile(event.getDevice()) == 0) {
            controllerClutch(down ? 255 : 0);
            return true;
        }
        InputDevice device = event.getDevice();
        if (profile(device) == 0) return false;
        int scan = event.getScanCode();
        int shifterButton = scan >= 300 && scan <= 303 ? scan - 288 : scan >= 704 && scan <= 706 ? scan - 688 : -1;
        if (device.getProductId() == 0xc29b && shifterButton >= 12) {
            if (!down && !active(event.getDeviceId())) return true;
            select(event.getDeviceId());
            int gear = shifterButton == 18 ? 10 : shifterButton - 11;
            if (down || gear == gate) {
                gate = down ? gear : 0;
                gateHeld = down;
            }
            publish();
            return true;
        }
        int direction = switch (code) {
            case KeyEvent.KEYCODE_DPAD_UP -> 1;
            case KeyEvent.KEYCODE_DPAD_RIGHT -> 2;
            case KeyEvent.KEYCODE_DPAD_DOWN -> 4;
            case KeyEvent.KEYCODE_DPAD_LEFT -> 8;
            default -> 0;
        };
        int bit = switch (code) {
            case KeyEvent.KEYCODE_BUTTON_A, KeyEvent.KEYCODE_BUTTON_1 -> 1;
            case KeyEvent.KEYCODE_BUTTON_X, KeyEvent.KEYCODE_BUTTON_2 -> 2;
            case KeyEvent.KEYCODE_BUTTON_B, KeyEvent.KEYCODE_BUTTON_3 -> 4;
            case KeyEvent.KEYCODE_BUTTON_Y, KeyEvent.KEYCODE_BUTTON_4 -> 8;
            case KeyEvent.KEYCODE_BUTTON_R1, KeyEvent.KEYCODE_BUTTON_5 -> 16;
            case KeyEvent.KEYCODE_BUTTON_L1, KeyEvent.KEYCODE_BUTTON_6 -> 32;
            case KeyEvent.KEYCODE_BUTTON_R2, KeyEvent.KEYCODE_BUTTON_7 -> 64;
            case KeyEvent.KEYCODE_BUTTON_L2, KeyEvent.KEYCODE_BUTTON_8 -> 128;
            case KeyEvent.KEYCODE_BUTTON_SELECT, KeyEvent.KEYCODE_BUTTON_9 -> 256;
            case KeyEvent.KEYCODE_BUTTON_START, KeyEvent.KEYCODE_BUTTON_10 -> 512;
            case KeyEvent.KEYCODE_BUTTON_THUMBR, KeyEvent.KEYCODE_BUTTON_11 -> 1024;
            case KeyEvent.KEYCODE_BUTTON_THUMBL, KeyEvent.KEYCODE_BUTTON_12 -> 2048;
            default -> 0;
        };
        if (direction == 0 && bit == 0) return true;
        if (!down && !active(event.getDeviceId())) return true;
        select(event.getDeviceId());
        wheelDirections = down ? wheelDirections | direction : wheelDirections & ~direction;
        buttons = down ? buttons | bit : buttons & ~bit;
        updateHat();
        publish();
        return true;
    }

    boolean active(int device) { return id != -1 && id == device; }
}
