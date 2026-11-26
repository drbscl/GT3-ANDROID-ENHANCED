package org.gt3enhanced.android;

import android.app.AlertDialog;
import android.content.Context;
import android.content.DialogInterface;
import android.hardware.input.InputManager;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.BitSet;

/** A live view of the same normalized wheel samples the game receives. */
final class WheelCalibrationDialog extends AlertDialog implements InputManager.InputDeviceListener {
    private static final int AXES = 4, VALUES = 9;
    private static final int MIN_TRAVEL = 2048; // android/native/wheel_calibration.h
    private static final int[] AXIS_NAMES = {R.string.controller_monitor_steer, R.string.controller_monitor_gas,
            R.string.controller_monitor_brake, R.string.controller_monitor_clutch};

    private final LauncherSettings.Page page;
    private final ControllerSettings settings;
    private final int profile;
    private final ControllerDevice wheel;
    private final InputManager manager;
    private final String descriptor;
    private final int[] previous;
    private final int[] observed = new int[VALUES];
    private final TextView instructions, buttons;
    private final AxisView[] axisViews = new AxisView[AXES];
    private final BitSet rawButtons = new BitSet();
    private boolean connected = true, recording;
    private int recordedAxes, keyHat;
    private int instruction;

    static void addRows(LauncherSettings.Page page, ControllerSettings settings, int profile) {
        Context context = page.context();
        boolean hasSaved = !settings.wheelCalibrationId(profile).isEmpty();
        page.action(R.string.controller_calibration,
                context.getText(hasSaved ? R.string.controller_calibration_saved : R.string.controller_calibration_default),
                () -> pickWheel(page, settings, profile));
        if (hasSaved) {
            page.action(R.string.controller_calibration_reset, null, () -> new AlertDialog.Builder(context)
                    .setTitle(R.string.controller_calibration_reset)
                    .setMessage(R.string.controller_calibration_reset_prompt)
                    .setNegativeButton(android.R.string.cancel, null)
                    .setPositiveButton(android.R.string.ok, (d, w) -> {
                        if (settings.resetWheelCalibration(profile)) page.refresh();
                        else saveFailed(context);
                    }).show());
        }
    }

    private static void pickWheel(LauncherSettings.Page page, ControllerSettings settings, int profile) {
        Context context = page.context();
        String required = settings.wheelMatch(profile);
        String other = settings.wheelMatch(profile == ControllerSettings.WHEEL_1
                ? ControllerSettings.WHEEL_2 : ControllerSettings.WHEEL_1);
        boolean named = !required.isEmpty();
        ArrayList<ControllerDevice> wheels = new ArrayList<>();
        for (int id : InputDevice.getDeviceIds()) {
            InputDevice input = InputDevice.getDevice(id);
            if (input == null) continue;
            ControllerDevice candidate = new ControllerDevice(input);
            String name = input.getName();
            if (named ? !candidate.canSteer() || !required.equalsIgnoreCase(name)
                      : candidate.kind != ControllerDevice.WHEEL || (!other.isEmpty() && other.equalsIgnoreCase(name))) continue;
            candidate.kind = ControllerDevice.WHEEL;
            wheels.add(candidate);
        }
        if (wheels.isEmpty()) {
            new AlertDialog.Builder(context).setTitle(R.string.controller_calibration)
                    .setMessage(R.string.controller_calibration_no_device)
                    .setPositiveButton(android.R.string.ok, null).show();
        } else if (wheels.size() == 1) {
            new WheelCalibrationDialog(page, settings, profile, wheels.get(0)).show();
        } else {
            CharSequence[] names = new CharSequence[wheels.size()];
            for (int i = 0; i < names.length; ++i) names[i] = wheels.get(i).input.getName();
            new AlertDialog.Builder(context).setTitle(R.string.controller_calibration_pick_device)
                    .setItems(names, (d, index) -> new WheelCalibrationDialog(page, settings, profile, wheels.get(index)).show())
                    .setNegativeButton(android.R.string.cancel, null).show();
        }
    }

    private WheelCalibrationDialog(LauncherSettings.Page page, ControllerSettings settings, int profile,
                                   ControllerDevice wheel) {
        super(page.context());
        this.page = page;
        this.settings = settings;
        this.profile = profile;
        this.wheel = wheel;
        Context context = getContext();
        manager = context.getSystemService(InputManager.class);
        descriptor = wheel.input.getDescriptor();
        previous = settings.wheelCalibration(profile, descriptor);

        ScrollView scroll = new ScrollView(context);
        LinearLayout content = new LinearLayout(context);
        content.setOrientation(LinearLayout.VERTICAL);
        int pad = Math.round(16 * context.getResources().getDisplayMetrics().density);
        content.setPadding(pad, pad, pad, pad);
        scroll.addView(content);
        instructions = new TextView(context);
        content.addView(instructions);
        for (int i = 0; i < axisViews.length; ++i) axisViews[i] = new AxisView(context, content, i);
        buttons = new TextView(context);
        content.addView(buttons);
        updateButtons();
        setTitle(wheel.input.getName());
        setView(scroll);
        setButton(BUTTON_POSITIVE, context.getText(R.string.controller_calibration_save), (DialogInterface.OnClickListener) null);
        setButton(BUTTON_NEUTRAL, context.getText(R.string.controller_calibration_record), (DialogInterface.OnClickListener) null);
        setButton(BUTTON_NEGATIVE, context.getText(android.R.string.cancel), (d, which) -> dismiss());
        setOnShowListener(d -> {
            getButton(BUTTON_NEUTRAL).setOnClickListener(v -> record());
            getButton(BUTTON_POSITIVE).setOnClickListener(v -> save());
            updateDisplay();
        });
    }

    @Override protected void onStart() {
        super.onStart();
        manager.registerInputDeviceListener(this, null);
        InputDevice current = InputDevice.getDevice(wheel.input.getId());
        if (current == null || !descriptor.equals(current.getDescriptor())) disconnected();
    }

    @Override protected void onStop() {
        manager.unregisterInputDeviceListener(this);
        super.onStop();
    }

    @Override public void onInputDeviceAdded(int id) {}
    @Override public void onInputDeviceChanged(int id) { onInputDeviceRemoved(id); }
    @Override public void onInputDeviceRemoved(int id) {
        if (id == wheel.input.getId()) disconnected();
    }

    private void disconnected() {
        connected = false;
        wheel.axisMask = wheel.hat = keyHat = 0;
        rawButtons.clear();
        updateDisplay();
        updateButtons();
    }

    private static int offset(int axis) { return 3 + (axis - 1) * 2; }

    private void record() {
        if (!connected || (wheel.axisMask & 1) == 0) return;
        recording = true;
        recordedAxes = wheel.axisMask & 15;
        Arrays.fill(observed, 0);
        observed[0] = observed[1] = observed[2] = wheel.axes[0];
        for (int axis = 1; axis < AXES; ++axis) {
            if ((recordedAxes & (1 << axis)) == 0) continue;
            int i = offset(axis);
            observed[i] = observed[i + 1] = wheel.axes[axis];
        }
        updateDisplay();
    }

    private void sample() {
        int present = recordedAxes & wheel.axisMask;
        if ((present & 1) != 0) {
            observed[0] = Math.min(wheel.axes[0], observed[0]);
            observed[2] = Math.max(wheel.axes[0], observed[2]);
        }
        for (int axis = 1; axis < AXES; ++axis) {
            if ((present & (1 << axis)) == 0) continue;
            int i = offset(axis) + 1;
            observed[i] = Math.max(wheel.axes[axis], observed[i]);
        }
    }

    private boolean enoughTravel(int axis) {
        if ((recordedAxes & (1 << axis)) == 0) return false;
        if (axis == 0) return observed[1] - observed[0] >= MIN_TRAVEL && observed[2] - observed[1] >= MIN_TRAVEL;
        int i = offset(axis);
        return observed[i + 1] - observed[i] >= MIN_TRAVEL;
    }

    private void save() {
        if (!connected || !recording) return;
        int[] result = previous == null ? new int[VALUES] : previous.clone();
        boolean changed = false;
        for (int axis = 0; axis < AXES; ++axis) {
            if (!enoughTravel(axis)) continue;
            int i = axis == 0 ? 0 : offset(axis);
            System.arraycopy(observed, i, result, i, axis == 0 ? 3 : 2);
            changed = true;
        }
        if (!changed) return;
        if (settings.setWheelCalibration(profile, descriptor, result)) {
            dismiss();
            page.refresh();
        } else saveFailed(getContext());
    }

    private static void saveFailed(Context context) {
        Toast.makeText(context, R.string.controller_save_failed, Toast.LENGTH_LONG).show();
    }

    private void updateDisplay() {
        int state = !connected ? R.string.controller_calibration_device_lost
                : recording ? R.string.controller_calibration_sweep
                : (wheel.axisMask & 1) != 0 ? R.string.controller_calibration_center : R.string.controller_calibration_wait;
        if (state != instruction) {
            instructions.setText(state);
            instruction = state;
        }
        boolean ready = false;
        for (int axis = 0; axis < AXES; ++axis) {
            axisViews[axis].update(wheel.axes[axis], (wheel.axisMask & (1 << axis)) != 0,
                    (recordedAxes & (1 << axis)) != 0 ? observed : null);
            ready |= enoughTravel(axis);
        }
        Button record = getButton(BUTTON_NEUTRAL), save = getButton(BUTTON_POSITIVE);
        if (record != null) record.setEnabled(connected && (wheel.axisMask & 1) != 0);
        if (save != null) save.setEnabled(connected && ready);
    }

    private void updateButtons() {
        buttons.setText(getContext().getString(R.string.controller_monitor_buttons, rawButtons.toString(), wheel.hat | keyHat));
    }

    @Override public boolean dispatchGenericMotionEvent(MotionEvent event) {
        if (event.getDeviceId() != wheel.input.getId() || !event.isFromSource(InputDevice.SOURCE_JOYSTICK)
                || event.getActionMasked() != MotionEvent.ACTION_MOVE) return super.dispatchGenericMotionEvent(event);
        if (!connected) return true;
        int oldHat = wheel.hat;
        wheel.motion(event);
        if (recording) sample();
        updateDisplay();
        if (oldHat != wheel.hat) {
            updateButtons();
            navigateHat(wheel.hat & ~oldHat & ~keyHat);
        }
        // In this dialog a wheel steering X motion must not move UI focus.
        return true;
    }

    private void navigateHat(int directions) {
        if (directions == 0) return;
        View focused = getCurrentFocus();
        if (focused == null) {
            getButton(BUTTON_NEGATIVE).requestFocus();
            return;
        }
        int direction = (directions & 1) != 0 ? View.FOCUS_UP : (directions & 2) != 0 ? View.FOCUS_RIGHT
                : (directions & 4) != 0 ? View.FOCUS_DOWN : View.FOCUS_LEFT;
        View next = focused.focusSearch(direction);
        if (next != null) next.requestFocus();
    }

    @Override public boolean dispatchKeyEvent(KeyEvent event) {
        boolean down = event.getAction() == KeyEvent.ACTION_DOWN;
        int code = event.getKeyCode();
        if ((down || event.getAction() == KeyEvent.ACTION_UP) && connected && event.getDeviceId() == wheel.input.getId()) {
            int raw = GameWheelInput.button(wheel, event);
            int direction = ControllerDevice.direction(code);
            if (raw >= 0) rawButtons.set(raw, down);
            if (direction != 0) keyHat = down ? keyHat | direction : keyHat & ~direction;
            if (raw >= 0 || direction != 0) updateButtons();
        }
        // D-pad Center and Enter are handled by the dialog itself. Also
        // accept the usual gamepad confirm/cancel keys with a focused button.
        if (code == KeyEvent.KEYCODE_BUTTON_A || code == KeyEvent.KEYCODE_BUTTON_B) {
            if (event.getAction() == KeyEvent.ACTION_UP && !event.isCanceled()) {
                if (code == KeyEvent.KEYCODE_BUTTON_B) dismiss();
                else if (getCurrentFocus() instanceof Button) getCurrentFocus().performClick();
            }
            return true;
        }
        return super.dispatchKeyEvent(event);
    }

    private static final class AxisView {
        private final String name;
        private final int axis;
        private final TextView label;
        private final ProgressBar level;
        private int current = Integer.MIN_VALUE, min, center, max;

        AxisView(Context context, LinearLayout content, int axis) {
            this.axis = axis;
            name = context.getString(AXIS_NAMES[axis]);
            label = new TextView(context);
            level = new ProgressBar(context, null, android.R.attr.progressBarStyleHorizontal);
            level.setMax(axis == 0 ? 200 : 100);
            content.addView(label);
            content.addView(level);
            update(0, false, null);
        }

        private int percent(int sample) {
            return axis == 0 ? Math.round((sample + 32768) * 200f / 65535f) - 100
                             : Math.round((sample + 32768) * 100f / 65535f);
        }

        void update(int raw, boolean present, int[] observed) {
            int value = present ? percent(raw) : -101;
            int a = -101, b = -101, c = -101;
            if (observed != null && present) {
                int i = axis == 0 ? 0 : offset(axis);
                a = percent(observed[i]);
                b = percent(observed[i + 1]);
                if (axis == 0) c = percent(observed[2]);
            }
            if (current == value && min == a && center == b && max == c) return;
            current = value;
            min = a;
            center = b;
            max = c;
            Context context = label.getContext();
            if (!present) label.setText(context.getString(R.string.controller_monitor_unavailable, name));
            else if (observed == null) label.setText(context.getString(R.string.controller_monitor_percent, name, value));
            else if (axis == 0) label.setText(context.getString(R.string.controller_monitor_steer_range, name, value, a, b, c));
            else label.setText(context.getString(R.string.controller_monitor_pedal_range, name, value, a, b));
            level.setVisibility(present ? View.VISIBLE : View.GONE);
            if (present) level.setProgress(value + (axis == 0 ? 100 : 0));
        }
    }
}
