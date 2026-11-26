package org.gt3enhanced.android;

import android.view.KeyEvent;
import android.view.MotionEvent;

final class GameWheelInput {
    private static final int GENERIC = 1, LOGITECH_Y_RZ = 2, LOGITECH_THREE_PEDALS = 3, LOGITECH_Y_Z = 4;

    private GameWheelInput() {}

    static int profile(ControllerDevice device) {
        if (!device.canSteer()) return 0;
        if (device.input.getVendorId() == 0x046d) {
            int kind = switch (device.input.getProductId()) {
                case 0xc294, 0xc298 -> LOGITECH_Y_RZ;  // Driving Force / Pro
                case 0xc299, 0xc29b, 0xc24f -> LOGITECH_THREE_PEDALS; // G25, G27, G29
                case 0xc20e, 0xc293, 0xc295, 0xc29a, 0xca03 -> LOGITECH_Y_Z;
                default -> 0;
            };
            if (kind != 0) return kind;
        }
        return device.hasAxis(MotionEvent.AXIS_WHEEL) ? GENERIC : 0;
    }

    static boolean g27(ControllerDevice device) {
        return device.input.getVendorId() == 0x046d && device.input.getProductId() == 0xc29b;
    }

    static int motion(ControllerDevice device, MotionEvent event) {
        int kind = device.wheelProfile;
        int turn = device.hasAxis(MotionEvent.AXIS_WHEEL) ? MotionEvent.AXIS_WHEEL : MotionEvent.AXIS_X;
        float steer = device.unit(event, turn) * 2 - 1;
        device.put(0, steer);

        int gas = device.hasAxis(MotionEvent.AXIS_GAS) ? MotionEvent.AXIS_GAS
                : device.hasAxis(MotionEvent.AXIS_RTRIGGER) ? MotionEvent.AXIS_RTRIGGER : -1;
        int brake = device.hasAxis(MotionEvent.AXIS_BRAKE) ? MotionEvent.AXIS_BRAKE
                : device.hasAxis(MotionEvent.AXIS_LTRIGGER) ? MotionEvent.AXIS_LTRIGGER : -1;
        int gasFallback = kind == LOGITECH_THREE_PEDALS ? MotionEvent.AXIS_Z : MotionEvent.AXIS_Y;
        int brakeFallback = kind == LOGITECH_Y_Z ? MotionEvent.AXIS_Z : MotionEvent.AXIS_RZ;
        if (!device.hasAxis(brakeFallback) && kind != LOGITECH_THREE_PEDALS)
            brakeFallback = brakeFallback == MotionEvent.AXIS_RZ ? MotionEvent.AXIS_Z : MotionEvent.AXIS_RZ;
        float gasValue = 0, brakeValue = 0, clutch = 0;
        if ((kind == LOGITECH_Y_RZ || kind == LOGITECH_Y_Z) && gas < 0 && brake < 0
                && !device.hasAxis(brakeFallback) && device.hasAxis(MotionEvent.AXIS_Y)) {
            float combined = device.unit(event, MotionEvent.AXIS_Y) * 2 - 1;
            gasValue = Math.max(0, -combined);
            brakeValue = Math.max(0, combined);
            device.putPedal(1, gasValue);
            device.putPedal(2, brakeValue);
        } else {
            if (gas >= 0 || (kind > GENERIC && device.hasAxis(gasFallback))) {
                gasValue = gas >= 0 ? device.unit(event, gas) : 1 - device.unit(event, gasFallback);
                device.putPedal(1, gasValue);
            }
            if (brake >= 0 || (kind > GENERIC && device.hasAxis(brakeFallback))) {
                brakeValue = brake >= 0 ? device.unit(event, brake) : 1 - device.unit(event, brakeFallback);
                device.putPedal(2, brakeValue);
            }
        }
        if (kind == LOGITECH_THREE_PEDALS && device.hasAxis(MotionEvent.AXIS_Y)) {
            clutch = 1 - device.unit(event, MotionEvent.AXIS_Y);
            device.putPedal(3, clutch);
        }
        int activity = Math.abs(steer) >= .078f && device.aboveFlat(event, turn, true) ? 1 : 0;
        if (gasValue >= .094f) activity |= 2;
        if (brakeValue >= .094f) activity |= 4;
        if (clutch >= .094f) activity |= 8;
        return activity;
    }

    static int button(ControllerDevice device, KeyEvent event) {
        int code = event.getKeyCode(), scan = event.getScanCode();
        if (g27(device) && scan >= 300 && scan <= 303) return scan - 288;
        if (g27(device) && scan >= 704 && scan <= 706) return scan - 688;
        if (code >= KeyEvent.KEYCODE_BUTTON_1 && code <= KeyEvent.KEYCODE_BUTTON_16)
            return code - KeyEvent.KEYCODE_BUTTON_1;
        int index = switch (code) {
            case KeyEvent.KEYCODE_BUTTON_A -> 0;
            case KeyEvent.KEYCODE_BUTTON_X -> 1;
            case KeyEvent.KEYCODE_BUTTON_B -> 2;
            case KeyEvent.KEYCODE_BUTTON_Y -> 3;
            case KeyEvent.KEYCODE_BUTTON_R1 -> 4;
            case KeyEvent.KEYCODE_BUTTON_L1 -> 5;
            case KeyEvent.KEYCODE_BUTTON_R2 -> 6;
            case KeyEvent.KEYCODE_BUTTON_L2 -> 7;
            case KeyEvent.KEYCODE_BUTTON_SELECT -> 8;
            case KeyEvent.KEYCODE_BUTTON_START -> 9;
            case KeyEvent.KEYCODE_BUTTON_THUMBR -> 10;
            case KeyEvent.KEYCODE_BUTTON_THUMBL -> 11;
            default -> -1;
        };
        return index >= 0 ? index : ControllerDevice.scanButton(scan);
    }
}
