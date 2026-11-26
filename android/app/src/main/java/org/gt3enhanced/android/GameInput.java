package org.gt3enhanced.android;

import android.content.Context;
import android.hardware.input.InputManager;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.widget.FrameLayout;

/** Converts activity input to the game's DualShock 2 packet layout. */
final class GameInput implements InputManager.InputDeviceListener {
    interface Sink {
        void submit(int buttons, int sticks, int leftTrigger, int rightTrigger, boolean active);
    }

    static final int SELECT = 1;
    static final int L3 = 1 << 1;
    static final int R3 = 1 << 2;
    static final int START = 1 << 3;
    static final int UP = 1 << 4;
    static final int RIGHT = 1 << 5;
    static final int DOWN = 1 << 6;
    static final int LEFT = 1 << 7;
    static final int L2 = 1 << 8;
    static final int R2 = 1 << 9;
    static final int L1 = 1 << 10;
    static final int R1 = 1 << 11;
    static final int TRIANGLE = 1 << 12;
    static final int CIRCLE = 1 << 13;
    static final int CROSS = 1 << 14;
    static final int SQUARE = 1 << 15;
    private static final int CENTERED = 0x80808080;

    private final TouchPadView overlay;
    private final InputManager manager;
    private final Sink sink;
    private final GameWheelInput wheel = new GameWheelInput();
    private int activeDevice = -1;
    private int keyButtons, axisButtons;
    private boolean physical;

    GameInput(FrameLayout root, View surface, Sink sink) {
        this.sink = sink;
        Context context = root.getContext();
        manager = context.getSystemService(InputManager.class);
        overlay = new TouchPadView(context, sink);
        root.addView(overlay, new FrameLayout.LayoutParams(-1, -1));

        surface.setOnTouchListener((v, e) -> {
            if (e.getActionMasked() == MotionEvent.ACTION_DOWN && physical) reset();
            return true;
        });
    }

    void listen() { manager.registerInputDeviceListener(this, null); }
    void unlisten() { manager.unregisterInputDeviceListener(this); reset(); }

    void reset() {
        wheel.reset();
        physical = false;
        activeDevice = -1;
        overlay.clear();
        keyButtons = axisButtons = 0;
        leftTrigger = rightTrigger = 0;
        sticks = CENTERED;
        overlay.setVisibility(View.VISIBLE);
        sink.submit(0, CENTERED, 0, 0, false);
    }

    private void activatePhysical(int id) {
        if (!physical || activeDevice != id) {
            sink.submit(0, CENTERED, 0, 0, false);
            overlay.clear();
            keyButtons = axisButtons = 0;
            leftTrigger = rightTrigger = 0;
            sticks = CENTERED;
            activeDevice = id;
            physical = true;
            overlay.setVisibility(View.GONE);
        }
    }

    boolean key(KeyEvent event) {
        if (wheel.key(event)) {
            if (wheel.active(event.getDeviceId())) activatePhysical(event.getDeviceId());
            return true;
        }
        int bit = switch (event.getKeyCode()) {
            case KeyEvent.KEYCODE_BUTTON_A, KeyEvent.KEYCODE_ENTER, KeyEvent.KEYCODE_DPAD_CENTER -> CROSS;
            case KeyEvent.KEYCODE_BUTTON_B -> CIRCLE;
            case KeyEvent.KEYCODE_BUTTON_X -> SQUARE;
            case KeyEvent.KEYCODE_BUTTON_Y -> TRIANGLE;
            case KeyEvent.KEYCODE_BUTTON_L1 -> L1;
            case KeyEvent.KEYCODE_BUTTON_R1 -> R1;
            case KeyEvent.KEYCODE_BUTTON_L2 -> L2;
            case KeyEvent.KEYCODE_BUTTON_R2 -> R2;
            case KeyEvent.KEYCODE_BUTTON_THUMBL -> 2;
            case KeyEvent.KEYCODE_BUTTON_THUMBR -> 4;
            case KeyEvent.KEYCODE_BUTTON_START -> START;
            case KeyEvent.KEYCODE_BUTTON_SELECT -> 1;
            case KeyEvent.KEYCODE_DPAD_UP -> UP;
            case KeyEvent.KEYCODE_DPAD_RIGHT -> RIGHT;
            case KeyEvent.KEYCODE_DPAD_DOWN -> DOWN;
            case KeyEvent.KEYCODE_DPAD_LEFT -> LEFT;
            default -> 0;
        };
        if (bit == 0) return false;
        if (event.getAction() == KeyEvent.ACTION_DOWN) {
            wheel.resetWheel();
            activatePhysical(event.getDeviceId());
            keyButtons |= bit;
        } else if (event.getAction() == KeyEvent.ACTION_UP && physical && activeDevice == event.getDeviceId()) {
            keyButtons &= ~bit;
        } else {
            return true;
        }
        publish();
        return true;
    }

    private int sticks = CENTERED, leftTrigger, rightTrigger;

    private static float axis(MotionEvent event, int axis, float deadZone) {
        InputDevice device = event.getDevice();
        if (device == null) return 0;
        InputDevice.MotionRange range = device.getMotionRange(axis, event.getSource());
        if (range == null) return 0;
        float value = event.getAxisValue(axis);
        return Math.abs(value) > Math.max(range.getFlat(), deadZone) ? value : 0;
    }

    static int stick(float value) {
        return Math.max(0, Math.min(255, Math.round(128f + value * (value < 0 ? 128 : 127))));
    }

    boolean motion(MotionEvent event) {
        if (wheel.motion(event)) {
            if (wheel.active(event.getDeviceId())) activatePhysical(event.getDeviceId());
            return true;
        }
        if (!event.isFromSource(InputDevice.SOURCE_JOYSTICK) || event.getAction() != MotionEvent.ACTION_MOVE)
            return false;
        int analog = stick(axis(event, MotionEvent.AXIS_Z, 0.18f))
                | stick(axis(event, MotionEvent.AXIS_RZ, 0.18f)) << 8
                | stick(axis(event, MotionEvent.AXIS_X, 0.18f)) << 16
                | stick(axis(event, MotionEvent.AXIS_Y, 0.18f)) << 24;
        float dx = axis(event, MotionEvent.AXIS_HAT_X, 0.5f), dy = axis(event, MotionEvent.AXIS_HAT_Y, 0.5f);
        int hat = (dx < 0 ? LEFT : dx > 0 ? RIGHT : 0) | (dy < 0 ? UP : dy > 0 ? DOWN : 0);
        float lt = Math.max(axis(event, MotionEvent.AXIS_LTRIGGER, 0.1f), axis(event, MotionEvent.AXIS_BRAKE, 0.1f));
        float rt = Math.max(axis(event, MotionEvent.AXIS_RTRIGGER, 0.1f), axis(event, MotionEvent.AXIS_GAS, 0.1f));
        boolean moved = analog != CENTERED || hat != 0 || lt > 0 || rt > 0;
        if (moved) {
            wheel.resetWheel();
            activatePhysical(event.getDeviceId());
        }
        if (physical && activeDevice == event.getDeviceId()) {
            sticks = analog;
            leftTrigger = Math.round(255 * Math.min(1, lt));
            rightTrigger = Math.round(255 * Math.min(1, rt));
            axisButtons = hat | (lt > 0 ? L2 : 0) | (rt > 0 ? R2 : 0);
            publish();
        }
        return true;
    }

    private void publish() {
        sink.submit(keyButtons | axisButtons, sticks,
                (keyButtons & L2) != 0 ? 255 : leftTrigger, (keyButtons & R2) != 0 ? 255 : rightTrigger, true);
    }

    @Override public void onInputDeviceAdded(int id) {}
    @Override public void onInputDeviceChanged(int id) {}
    @Override public void onInputDeviceRemoved(int id) {
        wheel.disconnect(id);
        if (physical && activeDevice == id) reset();
    }
}
