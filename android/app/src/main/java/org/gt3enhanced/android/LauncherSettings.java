package org.gt3enhanced.android;

import android.app.Dialog;
import android.content.Context;
import android.graphics.Insets;
import android.graphics.Point;
import android.graphics.Rect;
import android.graphics.Typeface;
import android.os.Build;
import android.os.Bundle;
import android.view.Display;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.WindowInsets;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.RadioButton;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.TextView;
import android.widget.Toast;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.function.Consumer;
import java.util.function.IntConsumer;
import java.util.function.IntFunction;

final class LauncherSettings extends Dialog {
    private static final int[] FRAME_RATES = {30, 40, 45, 48, 50, 60, 72, 75, 90, 100, 120, 144,
            165, 170, 175, 180, 200, 240, 280, 300, 360, 480, 500};
    private static final int[] FRAME_TIME_STEPS = {100, 1000, 10000, 1, 10};
    private static final int MIN_FRAME_MICROS = 1_000, MAX_FRAME_MICROS = 100_000;
    // Match the Android render target's proportional area budget; its GLES limits are device-specific.
    private static final double MAX_RENDER_PIXELS = 16.0 * 1024 * 1024;

    private static native int renderScale();
    private static native void setRenderScale(int percent);
    private static native double frameCapMs();
    private static native void setFrameCapMs(double ms);
    private static native boolean vsync();
    private static native void setVsync(boolean enabled);
    private static native boolean gameClockVariable();
    private static native void setGameClockVariable(boolean variable);
    private static native int menuAspect();
    private static native void setMenuAspect(int aspect);
    private static native boolean movieStretch();
    private static native void setMovieStretch(boolean stretch);
    private static native int refreshRate();
    private static native boolean setRefreshRate(int hz);
    private static native int raceCars();
    private static native void setRaceCars(int cars);
    private static native boolean raceCarsOverride();
    private static native void setRaceCarsOverride(boolean enabled);

    private static final class Screen {
        final CharSequence title;
        final Consumer<Page> build;
        int focus = -1;
        int scrollY;

        Screen(CharSequence title, Consumer<Page> build) {
            this.title = title;
            this.build = build;
        }
    }

    private final LauncherActivity activity;
    private final ArrayList<Screen> categories = new ArrayList<>();
    private final ArrayList<Screen> stack = new ArrayList<>();
    private ScrollView scroll;
    private TextView heading;
    private Button back;
    private Page page;

    LauncherSettings(LauncherActivity activity) {
        super(activity, android.R.style.Theme_Material_NoActionBar);
        this.activity = activity;
        addCategory(R.string.settings_display, this::displayPage);
        addCategory(R.string.settings_race, this::racePage);
    }

    void addCategory(int title, Consumer<Page> build) {
        categories.add(new Screen(activity.getText(title), build));
    }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        LinearLayout root = vertical();
        root.setBackgroundColor(0xff131720);
        root.setOnApplyWindowInsetsListener((v, insets) -> {
            if (Build.VERSION.SDK_INT >= 30) {
                Insets safe = insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
                v.setPadding(safe.left, safe.top, safe.right, safe.bottom);
            } else {
                v.setPadding(insets.getSystemWindowInsetLeft(), insets.getSystemWindowInsetTop(),
                        insets.getSystemWindowInsetRight(), insets.getSystemWindowInsetBottom());
            }
            return insets;
        });
        LinearLayout bar = new LinearLayout(activity);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setPadding(dp(12), dp(4), dp(12), dp(4));
        root.addView(bar, new LinearLayout.LayoutParams(-1, -2));
        back = activity.launcherButton(R.string.settings_close);
        back.setAllCaps(false);
        back.setOnClickListener(v -> goBack());
        bar.addView(back, new LinearLayout.LayoutParams(-2, -2));
        heading = new TextView(activity);
        heading.setPadding(dp(16), 0, 0, 0);
        heading.setTextSize(24);
        heading.setTypeface(Typeface.DEFAULT, Typeface.BOLD);
        if (Build.VERSION.SDK_INT >= 28) heading.setAccessibilityHeading(true);
        bar.addView(heading, new LinearLayout.LayoutParams(0, -2, 1));

        scroll = new ScrollView(activity);
        scroll.setFocusable(false);
        root.addView(scroll, new LinearLayout.LayoutParams(-1, 0, 1));
        setContentView(root);
        open(activity.getText(R.string.launcher_settings), index -> {
            for (Screen category : categories) {
                index.subgroup(category.title, category.build);
            }
            index.info(activity.getText(R.string.settings_applies_on_launch));
        });
    }

    @Override
    public void onBackPressed() {
        goBack();
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        int key = event.getKeyCode();
        boolean activate = key == KeyEvent.KEYCODE_BUTTON_A;
        if (!activate && key != KeyEvent.KEYCODE_BUTTON_B) return super.dispatchKeyEvent(event);
        if (event.getAction() == KeyEvent.ACTION_UP && !event.isCanceled()) {
            if (activate) {
                View target = getCurrentFocus();
                if (target == null) target = page.preferredFocus();
                if (target.isEnabled() && target.isClickable()) target.performClick();
            } else {
                goBack();
            }
        }
        return true;
    }

    private int dp(int value) {
        return activity.dp(value);
    }

    private LinearLayout vertical() {
        LinearLayout layout = new LinearLayout(activity);
        layout.setOrientation(LinearLayout.VERTICAL);
        return layout;
    }

    private void open(CharSequence title, Consumer<Page> build) {
        if (page != null) page.screen.scrollY = scroll.getScrollY();
        stack.add(new Screen(title, build));
        render();
    }

    private void goBack() {
        goBack(1);
    }

    private void goBack(int count) {
        if (stack.size() <= count) {
            dismiss();
        } else {
            stack.subList(stack.size() - count, stack.size()).clear();
            render();
        }
    }

    private void render() {
        Screen screen = stack.get(stack.size() - 1);
        heading.setText(screen.title);
        back.setText(stack.size() > 1 ? R.string.settings_back : R.string.settings_close);
        Page next = new Page(screen);
        page = next;
        screen.build.accept(next);
        scroll.removeAllViews();
        scroll.addView(next.rows, new ScrollView.LayoutParams(-1, -2));
        next.rows.post(() -> {
            if (page != next) return;
            scroll.scrollTo(0, screen.scrollY);
            if (!next.rows.isInTouchMode()) next.preferredFocus().requestFocus();
        });
    }

    final class Page {
        private final Screen screen;
        private final LinearLayout rows = vertical();
        private final ArrayList<View> controls = new ArrayList<>();

        private Page(Screen screen) {
            this.screen = screen;
            rows.setPadding(dp(16), 0, dp(16), dp(16));
        }

        Context context() {
            return activity;
        }

        void refresh() {
            if (page == this) {
                screen.scrollY = scroll.getScrollY();
                render();
            }
        }

        void info(CharSequence text) {
            TextView note = new TextView(activity);
            note.setText(text);
            note.setTextSize(16);
            note.setTextColor(0xffc5cbd7);
            note.setPadding(dp(12), dp(8), dp(12), dp(8));
            rows.addView(note, new LinearLayout.LayoutParams(-1, -2));
        }

        void action(int title, CharSequence value, Runnable run) {
            action(activity.getText(title), value, run);
        }

        void action(CharSequence title, CharSequence value, Runnable run) {
            Button button = button(value == null ? title : activity.getString(R.string.settings_row, title, value));
            button.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
            click(button, run);
            rows.addView(button, new LinearLayout.LayoutParams(-1, -2));
        }

        void subgroup(int title, Consumer<Page> build) {
            subgroup(activity.getText(title), build);
        }

        void subgroup(CharSequence title, Consumer<Page> build) {
            action(title, null, () -> open(title, build));
        }

        void choice(int title, int current, CharSequence[] labels, IntConsumer save) {
            action(title, labels[current], () -> open(activity.getText(title), editor -> {
                for (int i = 0; i < labels.length; i++) {
                    int value = i;
                    editor.option(labels[i], i == current, () -> {
                        save.accept(value);
                        goBack();
                    });
                }
            }));
        }

        void toggle(int title, boolean current, Consumer<Boolean> save) {
            choice(title, current ? 1 : 0, texts(R.string.settings_off, R.string.settings_on),
                    value -> save.accept(value == 1));
        }

        void range(int title, int min, int max, int step, int current,
                   IntFunction<CharSequence> format, IntConsumer save) {
            range(activity.getText(title), min, max, step, current, format, save);
        }

        void range(CharSequence title, int min, int max, int step, int current,
                   IntFunction<CharSequence> format, IntConsumer save) {
            action(title, format.apply(current), () -> open(title, editor ->
                    editor.slider((max - min) / step, Math.round((float) (current - min) / step),
                            index -> format.apply(min + index * step), index -> {
                                save.accept(min + index * step);
                                goBack();
                            }, null)));
        }

        private View preferredFocus() {
            if (controls.isEmpty()) return back;
            return controls.get(Math.max(0, Math.min(controls.size() - 1, screen.focus)));
        }

        private Button button(CharSequence text) {
            Button button = activity.launcherButton(0);
            button.setAllCaps(false);
            button.setText(text);
            return button;
        }

        private void click(View view, Runnable run) {
            int index = controls.size();
            controls.add(view);
            view.setOnClickListener(v -> {
                screen.focus = index;
                run.run();
            });
        }

        private void option(CharSequence title, boolean checked, Runnable run) {
            RadioButton radio = new RadioButton(activity);
            radio.setText(title);
            radio.setMinHeight(dp(52));
            radio.setPadding(dp(12), 0, dp(12), 0);
            radio.setChecked(checked);
            radio.setFocusable(true);
            if (checked && screen.focus < 0) screen.focus = controls.size();
            click(radio, run);
            rows.addView(radio, new LinearLayout.LayoutParams(-1, -2));
        }

        private void slider(int max, int current, IntFunction<CharSequence> format,
                            IntConsumer save, int[] increments) {
            TextView value = new TextView(activity);
            value.setTextSize(22);
            value.setGravity(Gravity.CENTER);
            value.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
            rows.addView(value, new LinearLayout.LayoutParams(-1, -2));

            SeekBar slider = new SeekBar(activity);
            slider.setMax(max);
            slider.setProgress(current);
            slider.setMinHeight(dp(48));
            slider.setFocusable(true);
            slider.setContentDescription(screen.title);
            if (screen.focus < 0) screen.focus = controls.size();
            controls.add(slider);
            rows.addView(slider, new LinearLayout.LayoutParams(-1, -2));

            LinearLayout adjustments = new LinearLayout(activity);
            rows.addView(adjustments, new LinearLayout.LayoutParams(-1, -2));
            Button less = button(activity.getText(R.string.settings_decrease));
            click(less, () -> slider.setProgress(slider.getProgress() - slider.getKeyProgressIncrement()));
            adjustments.addView(less, new LinearLayout.LayoutParams(0, -2, 1));
            Button more = button(activity.getText(R.string.settings_increase));
            click(more, () -> slider.setProgress(slider.getProgress() + slider.getKeyProgressIncrement()));
            adjustments.addView(more, new LinearLayout.LayoutParams(0, -2, 1));
            slider.setKeyProgressIncrement(1);
            if (increments != null) {
                Button increment = button(null);
                int[] index = {0};
                Runnable updateIncrement = () -> {
                    slider.setKeyProgressIncrement(increments[index[0]]);
                    increment.setText(activity.getString(R.string.settings_adjust_step,
                            activity.getString(R.string.settings_ms, increments[index[0]] / 1000.0)));
                };
                click(increment, () -> {
                    index[0] = (index[0] + 1) % increments.length;
                    updateIncrement.run();
                });
                updateIncrement.run();
                rows.addView(increment, new LinearLayout.LayoutParams(-1, -2));
            }

            IntConsumer update = progress -> {
                CharSequence text = format.apply(progress);
                value.setText(text);
                if (Build.VERSION.SDK_INT >= 30) {
                    slider.setStateDescription(text);
                } else {
                    slider.setContentDescription(activity.getString(R.string.settings_row, screen.title, text));
                }
                less.setEnabled(progress > 0);
                more.setEnabled(progress < max);
            };
            slider.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
                @Override public void onProgressChanged(SeekBar ignored, int progress, boolean fromUser) {
                    update.accept(progress);
                }
                @Override public void onStartTrackingTouch(SeekBar ignored) {}
                @Override public void onStopTrackingTouch(SeekBar ignored) {}
            });
            update.accept(slider.getProgress());
            action(R.string.settings_apply, null, () -> save.accept(slider.getProgress()));
        }
    }

    private CharSequence[] texts(int... ids) {
        CharSequence[] labels = new CharSequence[ids.length];
        for (int i = 0; i < ids.length; i++) labels[i] = activity.getText(ids[i]);
        return labels;
    }

    private void displayPage(Page display) {
        Point picture = landscapeDisplaySize();
        display.range(R.string.settings_render_scale, 10, 400, 5, renderScale(),
                percent -> renderSizeLabel(picture, percent), LauncherSettings::setRenderScale);
        display.info(activity.getText(R.string.settings_render_estimate));
        int cap = (int) Math.round(frameCapMs() * 1000.0);
        display.action(R.string.settings_frame_cap, cap > 0 ? frameTimeLabel(cap) : activity.getText(R.string.settings_off),
                () -> open(activity.getText(R.string.settings_frame_cap), editor -> frameCapPage(editor, cap)));
        refreshRateRow(display);
        display.toggle(R.string.settings_vsync, vsync(), LauncherSettings::setVsync);
        display.info(activity.getText(R.string.settings_vsync_device));
        display.choice(R.string.settings_clock, gameClockVariable() ? 0 : 1,
                texts(R.string.settings_clock_variable, R.string.settings_clock_ntsc),
                index -> setGameClockVariable(index == 0));
        display.choice(R.string.settings_menu_aspect, menuAspect(),
                texts(R.string.settings_original_4_3, R.string.settings_aspect_wide, R.string.settings_stretch),
                LauncherSettings::setMenuAspect);
        display.choice(R.string.settings_movie_aspect, movieStretch() ? 1 : 0,
                texts(R.string.settings_original, R.string.settings_stretch), index -> setMovieStretch(index == 1));
    }

    private void racePage(Page race) {
        race.range(R.string.settings_race_cars, 6, 32, 1, raceCars(),
                count -> activity.getString(R.string.settings_car_count, count), LauncherSettings::setRaceCars);
        race.toggle(R.string.settings_race_override, raceCarsOverride(), LauncherSettings::setRaceCarsOverride);
        race.info(activity.getText(R.string.settings_race_override_explanation));
    }

    private void refreshRateRow(Page displayPage) {
        int[] rates = GameDisplayModes.refreshRates(display());
        int saved = refreshRate();
        int selected = Arrays.binarySearch(rates, saved);
        CharSequence automatic = activity.getText(R.string.settings_automatic);
        CharSequence summary = saved > 0 && selected < 0
                ? activity.getString(R.string.settings_refresh_unavailable, saved)
                : selected < 0 ? automatic : activity.getString(R.string.settings_hz, rates[selected]);
        displayPage.action(R.string.settings_refresh, summary, () -> open(activity.getText(R.string.settings_refresh),
                editor -> {
                    editor.option(automatic, selected < 0, () -> saveRefreshRate(0));
                    for (int i = 0; i < rates.length; i++) {
                        int hz = rates[i];
                        editor.option(activity.getString(R.string.settings_hz, hz), i == selected,
                                () -> saveRefreshRate(hz));
                    }
                }));
    }

    private void saveRefreshRate(int hz) {
        if (setRefreshRate(hz)) {
            goBack();
        } else {
            Toast.makeText(activity, R.string.settings_save_failed, Toast.LENGTH_LONG).show();
            page.refresh();
        }
    }

    private void frameCapPage(Page editor, int cap) {
        boolean preset = false;
        for (int fps : FRAME_RATES) preset |= cap == periodForFps(fps);
        editor.option(activity.getText(R.string.settings_off), cap == 0, () -> {
            setFrameCapMs(0);
            goBack();
        });
        editor.option(activity.getText(R.string.settings_custom_frame_time), cap > 0 && !preset,
                () -> open(activity.getText(R.string.settings_custom_frame_time), custom -> {
                    double hz = display().getRefreshRate();
                    int initial = cap > 0 ? cap : (int) (Math.floor(100_000.0 / (hz > 1.0 ? hz : 60.0)) * 10);
                    custom.slider(MAX_FRAME_MICROS - MIN_FRAME_MICROS, initial - MIN_FRAME_MICROS,
                            index -> frameTimeLabel(index + MIN_FRAME_MICROS), index -> {
                                setFrameCapMs((index + MIN_FRAME_MICROS) / 1000.0);
                                goBack(2);
                            }, FRAME_TIME_STEPS);
                }));
        for (int fps : FRAME_RATES) {
            int period = periodForFps(fps);
            editor.option(activity.getString(R.string.settings_fps, fps), cap == period, () -> {
                setFrameCapMs(period / 1000.0);
                goBack();
            });
        }
    }

    private static int periodForFps(double fps) {
        return (int) Math.round(1_000_000.0 / fps);
    }

    private CharSequence frameTimeLabel(int micros) {
        double fps = 1_000_000.0 / micros;
        int roundedFps = (int) Math.round(fps);
        CharSequence rate = periodForFps(roundedFps) == micros || Math.abs(fps - roundedFps) < 0.005
                ? activity.getString(R.string.settings_fps, roundedFps)
                : activity.getString(R.string.settings_fps_fractional, fps);
        return activity.getString(R.string.settings_frame_cap_value, rate,
                activity.getString(R.string.settings_ms, micros / 1000.0));
    }

    private CharSequence renderSizeLabel(Point picture, int percent) {
        double width = picture.x * percent / 100.0;
        double height = picture.y * percent / 100.0;
        double area = width * height;
        if (area > MAX_RENDER_PIXELS) {
            double limit = Math.sqrt(MAX_RENDER_PIXELS / area);
            width = Math.floor(width * limit);
            height = Math.floor(height * limit);
        }
        return activity.getString(R.string.settings_render_size, percent,
                Math.max(1, Math.round(width)), Math.max(1, Math.round(height)));
    }

    private Display display() {
        return Build.VERSION.SDK_INT >= 30 ? activity.getDisplay() : activity.getWindowManager().getDefaultDisplay();
    }

    private Point landscapeDisplaySize() {
        int width;
        int height;
        if (Build.VERSION.SDK_INT >= 30) {
            Rect bounds = activity.getWindowManager().getMaximumWindowMetrics().getBounds();
            width = bounds.width();
            height = bounds.height();
        } else {
            Point real = new Point();
            display().getRealSize(real);
            width = real.x;
            height = real.y;
        }
        int landscapeHeight = Math.min(width, height);
        // The shared race camera fits its picture to a maximum aspect of 8:1.
        return new Point(Math.min(Math.max(width, height), landscapeHeight * 8), landscapeHeight);
    }
}
