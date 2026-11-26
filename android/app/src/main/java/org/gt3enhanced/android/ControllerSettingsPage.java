package org.gt3enhanced.android;

import static org.gt3enhanced.android.ControllerSettings.*;

import android.app.AlertDialog;
import android.content.Context;
import android.text.InputType;
import android.util.SparseArray;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.Toast;

import java.util.ArrayList;
import java.util.Locale;
import java.util.TreeSet;
import java.util.function.Predicate;

/** Independent launcher page; capture and gameplay share ControllerDevice's event decoder. */
final class ControllerSettingsPage {
    private ControllerSettingsPage() {}

    static void build(LauncherSettings.Page page) {
        Context context = page.context();
        ControllerSettings settings = new ControllerSettings(context);
        for (int player = 0; player < 2; ++player) {
            int pad = CONTROLLER_1 + player, wheel = WHEEL_1 + player, shifter = H_SHIFTER_1 + player;
            page.subgroup(context.getString(R.string.controller_profile_pad, player + 1), p -> profile(p, settings, pad));
            page.subgroup(context.getString(R.string.controller_profile_wheel, player + 1), p -> profile(p, settings, wheel));
            page.subgroup(context.getString(R.string.controller_profile_shifter, player + 1), p -> profile(p, settings, shifter));
        }
    }

    private static boolean wheel(int profile) { return profile == WHEEL_1 || profile == WHEEL_2; }
    private static boolean shifter(int profile) { return profile == H_SHIFTER_1 || profile == H_SHIFTER_2; }

    private static void profile(LauncherSettings.Page page, ControllerSettings settings, int profile) {
        Context context = page.context();
        if (wheel(profile)) {
            wheelDevices(page, settings, profile);
            page.choice(R.string.controller_preference, settings.prefersController(profile) ? 1 : 0,
                    new CharSequence[]{context.getText(R.string.controller_prefer_wheel), context.getText(R.string.controller_prefer_pad)},
                    v -> saved(context, settings.setPrefersController(profile, v == 1)));
            page.toggle(R.string.controller_filter, settings.steeringFilter(profile),
                    v -> saved(context, settings.setSteeringFilter(profile, v)));
            page.range(R.string.controller_curve, -100, 100, 1, settings.steeringCurve(profile), v -> Integer.toString(v),
                    v -> saved(context, settings.setSteeringCurve(profile, v)));
            WheelCalibrationDialog.addRows(page, settings, profile);
        }
        if (!shifter(profile))
            page.subgroup(R.string.controller_deadzones, p -> deadzones(p, settings, profile));
        page.subgroup(R.string.controller_bindings, p -> bindings(p, settings, profile));
        if (wheel(profile) && !supportsWheelForceFeedback() && !supportsHardwareWheelCalibration())
            page.info(context.getText(R.string.controller_hardware_note));
        if (shifter(profile))
            page.info(context.getText(R.string.controller_shifter_note));
    }

    private static void wheelDevices(LauncherSettings.Page page, ControllerSettings settings, int profile) {
        Context context = page.context();
        String current = settings.wheelDevice(profile);
        TreeSet<String> detected = new TreeSet<>(String.CASE_INSENSITIVE_ORDER);
        for (int id : InputDevice.getDeviceIds()) {
            InputDevice input = InputDevice.getDevice(id);
            if (input != null && new ControllerDevice(input).canSteer()) detected.add(input.getName());
        }
        if (!current.isEmpty()) detected.add(current);
        ArrayList<String> options = new ArrayList<>(detected.size() + 1);
        options.add("");
        options.addAll(detected);
        CharSequence[] labels = options.toArray(new CharSequence[0]);
        labels[0] = context.getText(R.string.controller_auto);
        int selected = 0;
        for (int i = 1; i < options.size(); ++i)
            if (options.get(i).equalsIgnoreCase(current)) selected = i;
        page.choice(R.string.controller_device, selected, labels,
                index -> saved(context, settings.setWheelDevice(profile, options.get(index))));
    }

    private static void deadzones(LauncherSettings.Page page, ControllerSettings settings, int profile) {
        Context context = page.context();
        String[] names = settings.deadzoneNames(profile);
        for (int i = 0; i < names.length; ++i) {
            int index = i;
            page.range(names[i], 0, 50, 1, settings.deadzone(profile, i),
                    v -> context.getString(R.string.controller_percent, v),
                    v -> saved(context, settings.setDeadzone(profile, index, v)));
        }
    }

    private static void bindings(LauncherSettings.Page page, ControllerSettings settings, int profile) {
        String[] names = settings.controlNames(profile);
        if (shifter(profile)) {
            String[] current = settings.bindings(profile);
            int automatic = settings.automaticShifterRows(profile);
            for (int i = 0; i < names.length; ++i)
                binding(page, settings, profile, i, 0, names[i], current[i], (automatic & (1 << i)) != 0);
        } else {
            for (int i = 0; i < names.length; ++i) {
                int row = i;
                page.subgroup(names[i], p -> {
                    Context c = p.context();
                    String[] current = settings.bindings(profile);
                    binding(p, settings, profile, row, 0, c.getText(R.string.controller_device_slot), current[2 * row], false);
                    binding(p, settings, profile, row, 1, c.getText(R.string.controller_keyboard_slot), current[2 * row + 1], false);
                });
            }
        }
    }

    private static void binding(LauncherSettings.Page page, ControllerSettings settings, int profile, int row,
                                int slot, CharSequence title, String current, boolean automatic) {
        Context context = page.context();
        Predicate<String> save = text -> {
            if (!settings.setBinding(profile, row, slot, text)) {
                Toast.makeText(context, R.string.controller_binding_failed, Toast.LENGTH_LONG).show();
                return false;
            }
            page.refresh();
            return true;
        };
        CharSequence label = automatic ? current.isEmpty() ? context.getText(R.string.controller_g27_automatic)
                : context.getString(R.string.controller_g27_with_key, current)
                : current.isEmpty() ? context.getText(R.string.controller_unbound) : current;
        page.action(title, label,
                () -> new CaptureDialog(context, title, current, settings, profile, row, slot, save).show());
    }

    private static void saved(Context context, boolean ok) {
        if (!ok) Toast.makeText(context, R.string.controller_save_failed, Toast.LENGTH_LONG).show();
    }

    private static void manual(Context context, CharSequence title, String current, Predicate<String> save) {
        EditText input = new EditText(context);
        input.setSingleLine(true);
        input.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        input.setText(current);
        input.setHint(R.string.controller_binding_hint);
        AlertDialog editor = new AlertDialog.Builder(context).setTitle(title).setView(input)
                .setPositiveButton(android.R.string.ok, null).setNegativeButton(android.R.string.cancel, null).create();
        editor.setOnShowListener(d -> editor.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(v -> {
            if (save.test(input.getText().toString())) editor.dismiss();
        }));
        editor.show();
    }

    private static final class CaptureDialog extends AlertDialog {
        private final Predicate<String> save;
        private final boolean allowKeyboard, allowDevice, targetWheel, targetShifter, steering;
        private final String[] wheelNames;
        private final String activeWheelName;
        private final CheckBox named;
        private final SparseArray<ControllerDevice> devices = new SparseArray<>();
        private final SparseArray<int[]> rests = new SparseArray<>();

        CaptureDialog(Context context, CharSequence title, String current, ControllerSettings settings,
                      int profile, int row, int slot, Predicate<String> save) {
            super(context);
            this.save = save;
            targetWheel = wheel(profile);
            targetShifter = shifter(profile);
            steering = targetWheel && (row == 4 || row == 5); // After the four chase camera directions.
            allowKeyboard = targetShifter || slot == 1;
            allowDevice = targetShifter || slot == 0;
            wheelNames = new String[]{settings.wheelDevice(WHEEL_1), settings.wheelDevice(WHEEL_2)};
            activeWheelName = targetWheel ? wheelNames[profile - WHEEL_1] : "";
            setTitle(title);
            setMessage(context.getText(targetShifter ? R.string.controller_capture_shifter
                    : allowDevice ? R.string.controller_capture_device : R.string.controller_capture_keyboard));
            named = new CheckBox(context);
            if (allowDevice && !targetShifter) {
                named.setText(R.string.controller_capture_named);
                setView(named);
            }
            setButton(BUTTON_POSITIVE, context.getText(R.string.controller_manual),
                    (dialog, button) -> manual(context, title, current, save));
            setButton(BUTTON_NEUTRAL, context.getText(R.string.controller_clear), (dialog, button) -> save.test(""));
            setButton(BUTTON_NEGATIVE, context.getText(android.R.string.cancel), (dialog, button) -> dismiss());
        }

        private ControllerDevice device(InputDevice input) {
            if (input == null) return null;
            int id = input.getId();
            ControllerDevice decoded = devices.get(id);
            if (decoded == null) {
                decoded = new ControllerDevice(input);
                if (decoded.canSteer() && (input.getName().equalsIgnoreCase(wheelNames[0]) || input.getName().equalsIgnoreCase(wheelNames[1])))
                    decoded.kind = ControllerDevice.WHEEL;
                devices.put(id, decoded);
            }
            return decoded;
        }

        private boolean accepts(ControllerDevice device) {
            return allowDevice && device != null && device.kind != ControllerDevice.KEYBOARD;
        }

        private void take(String binding) {
            if (save.test(binding)) dismiss();
        }

        private void takeDevice(ControllerDevice device, String binding) {
            boolean own = targetWheel ? device.kind == ControllerDevice.WHEEL &&
                    (activeWheelName.isEmpty() || activeWheelName.equalsIgnoreCase(device.input.getName()))
                    : device.kind == ControllerDevice.CONTROLLER;
            boolean byName = targetShifter || !own || named.isChecked();
            take(byName ? binding + "@" + device.input.getName() : binding);
        }

        @Override public boolean dispatchKeyEvent(KeyEvent event) {
            int code = event.getKeyCode();
            if (code == KeyEvent.KEYCODE_BACK || code == KeyEvent.KEYCODE_ESCAPE)
                return super.dispatchKeyEvent(event);
            if (event.getAction() != KeyEvent.ACTION_DOWN || event.getRepeatCount() != 0) return true;
            ControllerDevice device = device(event.getDevice());
            if (accepts(device)) {
                int pad = device.kind == ControllerDevice.CONTROLLER ? ControllerDevice.padButton(code) : -1;
                int trigger = device.kind == ControllerDevice.CONTROLLER ? ControllerDevice.trigger(code) : -1;
                int hat = ControllerDevice.direction(code), joy = device.joyButton(event);
                if (trigger >= 0) takeDevice(device, "axis:" + ControllerDevice.PAD_AXES[4 + trigger] + "+");
                else if (pad >= 0) takeDevice(device, "button:" + ControllerDevice.PAD_BUTTONS[pad]);
                else if (hat != 0) takeDevice(device, hatBinding(hat));
                else if (joy >= 0) takeDevice(device, "joy:button" + joy);
                else return super.dispatchKeyEvent(event);
                return true;
            }
            if (allowKeyboard && (device == null || device.kind == ControllerDevice.KEYBOARD)) {
                int vk = ControllerDevice.virtualKey(code);
                if (vk != 0) take(String.format(Locale.ROOT, "key:0x%02x", vk));
            }
            return true;
        }

        private static String hatBinding(int hat) {
            return "joy:hat0" + ((hat & 1) != 0 ? "up" : (hat & 2) != 0 ? "right" : (hat & 4) != 0 ? "down" : "left");
        }

        @Override public boolean dispatchGenericMotionEvent(MotionEvent event) {
            if (event.getAction() != MotionEvent.ACTION_MOVE || !event.isFromSource(InputDevice.SOURCE_JOYSTICK))
                return super.dispatchGenericMotionEvent(event);
            ControllerDevice device = device(event.getDevice());
            if (!accepts(device)) return true;
            device.motion(event);
            if (device.hat != 0) {
                if (device.kind == ControllerDevice.CONTROLLER) {
                    int pad = (device.hat & 1) != 0 ? 11 : (device.hat & 4) != 0 ? 12 : (device.hat & 8) != 0 ? 13 : 14;
                    takeDevice(device, "button:" + ControllerDevice.PAD_BUTTONS[pad]);
                } else takeDevice(device, hatBinding(device.hat));
                return true;
            }
            int[] rest = rests.get(event.getDeviceId());
            if (rest == null) {
                rest = device.axes.clone();
                if (device.kind == ControllerDevice.CONTROLLER) {
                    for (int a = 0; a < 6; ++a) rest[a] = 0;
                } else if (device.kind == ControllerDevice.WHEEL) {
                    for (int a = 1; a <= 3; ++a) rest[a] = -32768;
                }
                rests.put(event.getDeviceId(), rest);
            }
            int axis = -1, delta = 0;
            for (int a = 0; a < device.axes.length; ++a) {
                if ((device.axisMask & (1 << a)) == 0) continue;
                int move = device.axes[a] - rest[a];
                int threshold = steering ? 6554 : 18022;
                if (Math.abs(move) >= threshold && Math.abs(move) > Math.abs(delta)) {
                    delta = move;
                    axis = a;
                }
            }
            if (axis < 0) return true;
            String direction = delta > 0 ? "+" : "-";
            if (device.kind == ControllerDevice.CONTROLLER && axis < ControllerDevice.PAD_AXES.length)
                takeDevice(device, "axis:" + ControllerDevice.PAD_AXES[axis] + direction);
            else {
                boolean full = !steering && Math.abs(rest[axis]) > 16384 && (long) rest[axis] * delta < 0;
                takeDevice(device, "joy:axis" + axis + direction + (full ? "full" : ""));
            }
            return true;
        }
    }
}
