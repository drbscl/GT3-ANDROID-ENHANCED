package org.gt3enhanced.android;

import android.content.Context;
import android.hardware.input.InputManager;
import android.util.SparseArray;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.widget.FrameLayout;

/** Routes physical input through the shared profiles, and touch directly to the pad. */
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
    private static final int CENTERED = 0x80808080, HANDLED = 1, PRIMARY = 2;

    private static native int addDevice(int id, String name, String descriptor, int kind, boolean canSteer,
                                        boolean g27, boolean alphabeticKeyboard, int knownPadButtons);
    private static native int removeDevice(int id);
    private static native void resetDevices();
    private static native void releasePrimary();
    private static native int submitMotion(int id, int[] axes, int axisMask, int hat, int wheelActivity, boolean activity);
    private static native int submitButton(int id, int pad, int joy, int hat, int trigger, boolean down, boolean activity);
    private static native int submitKey(int id, int vk, boolean down);

    private final TouchPadView overlay;
    private final InputManager manager;
    private final Sink sink;
    private final SparseArray<ControllerDevice> devices = new SparseArray<>();
    private boolean physical;

    GameInput(FrameLayout root, View surface, Sink sink) {
        this.sink = sink;
        Context context = root.getContext();
        manager = context.getSystemService(InputManager.class);
        overlay = new TouchPadView(context, (buttons, sticks, left, right, active) -> {
            if (!physical) sink.submit(buttons, sticks, left, right, active);
        });
        root.addView(overlay, new FrameLayout.LayoutParams(-1, -1));

        surface.setOnTouchListener((v, e) -> {
            if (e.getActionMasked() == MotionEvent.ACTION_DOWN && physical) {
                releasePrimary();
                showPhysical(false);
            }
            return true;
        });
    }

    void listen() { manager.registerInputDeviceListener(this, null); }
    void unlisten() { manager.unregisterInputDeviceListener(this); reset(); }

    void reset() {
        resetDevices();
        devices.clear();
        if (!physical) overlay.clear();
        showPhysical(false);
        sink.submit(0, CENTERED, 0, 0, false);
    }

    private void showPhysical(boolean active) {
        if (physical == active) return;
        physical = active;
        overlay.clear();
        overlay.setVisibility(active ? View.GONE : View.VISIBLE);
    }

    private boolean result(int flags) {
        showPhysical((flags & PRIMARY) != 0);
        return (flags & HANDLED) != 0;
    }

    private ControllerDevice device(InputDevice input) {
        if (input == null) return null;
        int id = input.getId();
        ControllerDevice current = devices.get(id);
        if (current == null) {
            current = new ControllerDevice(input);
            int kind = addDevice(id, input.getName(), input.getDescriptor(), current.kind, current.canSteer(),
                    GameWheelInput.g27(current), input.getKeyboardType() == InputDevice.KEYBOARD_TYPE_ALPHABETIC,
                    current.knownPadButtons());
            if (kind < 0) return null;
            current.kind = kind;
            devices.put(id, current);
        }
        return current;
    }

    boolean key(KeyEvent event) {
        boolean down = event.getAction() == KeyEvent.ACTION_DOWN;
        if (!down && event.getAction() != KeyEvent.ACTION_UP) return false;
        ControllerDevice device = device(event.getDevice());
        if (device == null) return false;
        int code = event.getKeyCode(), id = event.getDeviceId();
        if (device.kind != ControllerDevice.KEYBOARD) {
            int pad = device.kind == ControllerDevice.CONTROLLER ? ControllerDevice.padButton(code) : -1;
            int joy = device.joyButton(event);
            int hat = ControllerDevice.direction(code);
            int trigger = device.kind == ControllerDevice.CONTROLLER ? ControllerDevice.trigger(code) : -1;
            if (pad >= 0 || joy >= 0 || hat != 0 || trigger >= 0)
                return result(submitButton(id, pad, joy, hat, trigger, down, true));
        }
        int vk = ControllerDevice.virtualKey(code);
        return vk != 0 && result(submitKey(id, vk, down));
    }

    static int stick(float value) {
        return Math.max(0, Math.min(255, Math.round(128f + value * (value < 0 ? 128 : 127))));
    }

    boolean motion(MotionEvent event) {
        if (!event.isFromSource(InputDevice.SOURCE_JOYSTICK) || event.getAction() != MotionEvent.ACTION_MOVE)
            return false;
        ControllerDevice device = device(event.getDevice());
        if (device == null || device.kind == ControllerDevice.KEYBOARD) return false;
        boolean active = device.motion(event);
        return result(submitMotion(event.getDeviceId(), device.axes, device.axisMask, device.hat, device.wheelActivity, active));
    }

    @Override public void onInputDeviceAdded(int id) {}
    @Override public void onInputDeviceChanged(int id) { onInputDeviceRemoved(id); }
    @Override public void onInputDeviceRemoved(int id) {
        devices.remove(id);
        result(removeDevice(id));
    }
}
