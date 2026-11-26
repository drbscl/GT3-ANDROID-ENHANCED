package org.gt3enhanced.android;

import android.app.AlertDialog;
import android.content.Context;
import android.graphics.Color;
import android.text.Editable;
import android.text.InputType;
import android.text.TextWatcher;
import android.text.method.DigitsKeyListener;
import android.view.View;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.math.BigDecimal;
import java.math.RoundingMode;
import java.text.DecimalFormatSymbols;
import java.text.NumberFormat;
import java.util.Locale;
import java.util.function.BooleanSupplier;
import java.util.function.Function;
import java.util.function.IntFunction;
import java.util.function.Predicate;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

import org.gt3enhanced.android.LauncherSettings.Page;

/** Launcher options with consumers in the shared game or the Android backend. */
final class LauncherGameOptions {
    private static final String GRAPHICS = "Graphics";
    private static final String AUDIO = "Audio";
    private static final String GAME = "Game";
    private static final String DEBUG = "Debug";
    private static final String HUD = "Hud";
    private static final String CHALLENGES = "Challenges";
    private static final int CREDITS_DEFAULT = 18000;
    private static final int CREDITS_MAX = 999999999;
    private static final Pattern DECIMAL_INTEGER = Pattern.compile("^[+-]?[0-9]+");
    private static final Pattern PROFILE_INTEGER = Pattern.compile("^[+-]?(?:0[xX][0-9a-fA-F]+|[0-9]+)");
    private static final Pattern PROFILE_DECIMAL = Pattern.compile("^[+-]?(?:[0-9]+(?:\\.[0-9]*)?|\\.[0-9]+)(?:[eE][+-]?[0-9]+)?");
    private static final Pattern HEX_COLOR = Pattern.compile("[0-9a-fA-F]{6}");

    // src/platform/hud_colors.h: missing keys preserve the game's per-draw color and alpha.
    private record HudColor(int title, String key, String rgb) {}
    private static final HudColor[] COLORS = {
            new HudColor(R.string.opt_color_text, "ColorText", "D08018"),
            new HudColor(R.string.opt_color_messages, "ColorMessages", "C0C0C0"),
            new HudColor(R.string.opt_color_warnings, "ColorWarnings", "F00000"),
            new HudColor(R.string.opt_color_events, "ColorEvents", "49CC2B"),
            new HudColor(R.string.opt_color_gap_ahead, "ColorGapAhead", "8080FF"),
            new HudColor(R.string.opt_color_gap_behind, "ColorGapBehind", "F00000"),
            new HudColor(R.string.opt_color_odometer, "ColorOdometer", "62C0C0"),
            new HudColor(R.string.opt_color_meter_dial, "ColorMeterDial", "88A0A0"),
            new HudColor(R.string.opt_color_meter_marks, "ColorMeterMarks", "688080"),
            new HudColor(R.string.opt_color_meter_red, "ColorMeterRed", "F00000"),
            new HudColor(R.string.opt_color_needle, "ColorNeedle", "C00000"),
            new HudColor(R.string.opt_color_rev_bar, "ColorRevBar", "FFFFFF"),
            new HudColor(R.string.opt_color_shift_lamp, "ColorShiftLamp", "FF0000"),
            new HudColor(R.string.opt_color_vsc_lamp, "ColorVscLamp", "49CC2B"),
            new HudColor(R.string.opt_color_tcs_lamp, "ColorTcsLamp", "FFB814"),
            new HudColor(R.string.opt_color_brake_lamps, "ColorBrakeLamps", "F00000"),
            new HudColor(R.string.opt_color_throttle_bar, "ColorThrottleBar", "49CC2B"),
            new HudColor(R.string.opt_color_brake_bar, "ColorBrakeBar", "F00000"),
            new HudColor(R.string.opt_color_map_shown, "ColorMapShown", "90FF00"),
            new HudColor(R.string.opt_color_map_others, "ColorMapOthers", "FFF800"),
            new HudColor(R.string.opt_color_panels, "ColorPanels", "000000"),
    };

    // src/platform/settings.cpp: values are displayed as hundredths; Default removes the INI override.
    private record Surface(String code, int gripTitle, int resistanceTitle, int grip, int resistance) {}
    private static final Surface[] SURFACES = {
            new Surface("TA", R.string.opt_tarmac_grip, R.string.opt_tarmac_resistance, 100, 10),
            new Surface("GU", R.string.opt_kerbs_grip, R.string.opt_kerbs_resistance, 90, 10),
            new Surface("GR", R.string.opt_grass_grip, R.string.opt_grass_resistance, 60, 20),
            new Surface("SA", R.string.opt_sand_grip, R.string.opt_sand_resistance, 60, 2550),
            new Surface("GV", R.string.opt_gravel_grip, R.string.opt_gravel_resistance, 60, 30),
            new Surface("DT", R.string.opt_dirt_grip, R.string.opt_dirt_resistance, 80, 20),
            new Surface("SF", R.string.opt_sf_grip, R.string.opt_sf_resistance, 100, 10),
            new Surface("WD", R.string.opt_wd_grip, R.string.opt_wd_resistance, 100, 10),
            new Surface("HT", R.string.opt_ht_grip, R.string.opt_ht_resistance, 110, 10),
            new Surface("WR", R.string.opt_wet_tarmac_grip, R.string.opt_wet_tarmac_resistance, 80, 10),
            new Surface("WH", R.string.opt_wet_kerbs_grip, R.string.opt_wet_kerbs_resistance, 80, 10),
            new Surface("WG", R.string.opt_wet_ht_grip, R.string.opt_wet_ht_resistance, 80, 10),
    };

    private LauncherGameOptions() {}

    static void addTo(LauncherSettings settings) {
        settings.addCategory(R.string.opt_graphics, LauncherGameOptions::graphics);
        settings.addCategory(R.string.opt_audio, LauncherGameOptions::audio);
        settings.addCategory(R.string.opt_game, LauncherGameOptions::game);
        settings.addCategory(R.string.opt_debug, LauncherGameOptions::debug);
    }

    private static void graphics(Page page) {
        choice(page, R.string.opt_antialiasing, GRAPHICS, "AntiAliasing", 0,
                new String[]{"off", "fxaa"}, R.string.opt_off, R.string.opt_fxaa);
        choice(page, R.string.opt_anisotropic_filtering, GRAPHICS, "AnisotropicFiltering", 0,
                new String[]{"off", "2", "4", "8", "16"}, R.string.opt_off,
                R.string.opt_2x, R.string.opt_4x, R.string.opt_8x, R.string.opt_16x);
        choice(page, R.string.opt_lod, GRAPHICS, "Lod", isOn(GRAPHICS, "Lod", true) ? 0 : 1,
                new String[]{"on", "off"}, R.string.opt_normal, R.string.opt_always_best);
        choice(page, R.string.opt_road_reflection, GRAPHICS, "ReflectionDetail", 0,
                new String[]{"original", "full"}, R.string.opt_normal, R.string.opt_high);
        choice(page, R.string.opt_reflection_resolution, GRAPHICS, "ReflectionResolution", 0,
                new String[]{"normal", "half", "full"}, R.string.opt_normal, R.string.opt_half, R.string.opt_full);
        choice(page, R.string.opt_car_reflections, GRAPHICS, "CarReflections", 0,
                new String[]{"all", "large", "none"}, R.string.opt_normal, R.string.opt_low, R.string.opt_off);
        choice(page, R.string.opt_env_map_detail, GRAPHICS, "EnvMapDetail", 0,
                new String[]{"scaled", "original"}, R.string.opt_high, R.string.opt_normal);
        choice(page, R.string.opt_replay_depth_of_field, GRAPHICS, "ReplayDepthOfField", 0,
                new String[]{"original", "reduced", "off"}, R.string.opt_normal, R.string.opt_reduced, R.string.opt_off);
        percent(page, R.string.opt_render_distance, GRAPHICS, "RenderDistance", 100, 400, 5, 100);
        choice(page, R.string.opt_smoke_opacity, GRAPHICS, "SmokeOpacity", 0,
                new String[]{"normal", "reduced", "half"}, R.string.opt_normal, R.string.opt_smoke_reduced, R.string.opt_half);
        toggle(page, R.string.opt_menu_wheels, GRAPHICS, "MenuWheels", false);
        Context context = page.context();
        page.range(R.string.opt_race_wheels_from, 0, 400, 1,
                clamp(integer(LauncherProfile.read(GRAPHICS, "MenuWheelsSpeed", "20"), 0, false), 0, 400),
                n -> n == 0 ? context.getText(R.string.opt_always_menu_wheels) : context.getString(R.string.opt_kmh_format, n),
                n -> LauncherProfile.save(context, GRAPHICS, "MenuWheelsSpeed", Integer.toString(n)));
        toggle(page, R.string.opt_menu_tires, GRAPHICS, "MenuTires", false);
        toggle(page, R.string.opt_rear_view_bumper, GRAPHICS, "RearViewBumper", true);
        toggle(page, R.string.opt_rear_view_chase, GRAPHICS, "RearViewChase", false);
    }

    private static void audio(Page page) {
        volume(page, R.string.opt_menu_music, "MenuBgm", 100);
        volume(page, R.string.opt_race_music, "RaceBgm", 50);
        volume(page, R.string.opt_replay_music, "ReplayBgm", 50);
        volume(page, R.string.opt_menu_se, "MenuSe", 100);
        volume(page, R.string.opt_race_se, "RaceSe", 100);
        volume(page, R.string.opt_replay_se, "ReplaySe", 100);
        Context context = page.context();
        page.info(context.getText(R.string.opt_opensl_output));
        String buffer = LauncherProfile.read(AUDIO, "Buffer", "");
        int period = buffer.isEmpty() ? 53 : (int) Math.round(10 * Math.max(4, Math.min(20, decimal(buffer, 0))));
        page.range(R.string.opt_audio_buffer, 40, 200, 1, period,
                n -> context.getString(R.string.opt_ms_format, decimalText(context, n, 1)),
                n -> LauncherProfile.save(context, AUDIO, "Buffer", iniDecimal(n, 1)));
    }

    private static void game(Page page) {
        page.subgroup(R.string.opt_general, LauncherGameOptions::general);
        page.subgroup(R.string.opt_hud, LauncherGameOptions::hud);
        page.subgroup(R.string.opt_cameras, LauncherGameOptions::cameras);
        page.subgroup(R.string.opt_extras, LauncherGameOptions::extras);
        page.subgroup(R.string.opt_surfaces, LauncherGameOptions::surfaces);
        page.subgroup(R.string.opt_challenges, LauncherGameOptions::challenges);
    }

    private static void general(Page page) {
        LauncherInterfaceLocale.addOption(page);
        choice(page, R.string.opt_speed_unit, GAME, "SpeedUnit", 0,
                new String[]{"auto", "kmh", "mph"}, R.string.opt_auto, R.string.opt_speed_kmh, R.string.opt_speed_mph);
        choice(page, R.string.opt_power_unit, GAME, "PowerUnit", 0,
                new String[]{"auto", "ps", "hp", "bhp", "cv", "kw"},
                R.string.opt_auto, R.string.opt_power_ps, R.string.opt_power_hp, R.string.opt_power_bhp,
                R.string.opt_power_cv, R.string.opt_power_kw);
        choice(page, R.string.opt_torque_unit, GAME, "TorqueUnit", 0,
                new String[]{"auto", "kgfm", "ftlb", "nm"},
                R.string.opt_auto, R.string.opt_torque_kgfm, R.string.opt_torque_ftlb, R.string.opt_torque_nm);
        credits(page);
        choice(page, R.string.opt_split_screen, GRAPHICS, "SplitScreen", 0,
                new String[]{"horizontal", "vertical"}, R.string.opt_horizontal, R.string.opt_vertical);
    }

    private static void credits(Page page) {
        Context context = page.context();
        String value = LauncherProfile.read(GAME, "StartingCredits", "auto");
        int number = wholeNumber(value, -1);
        boolean legacyCustom = number >= 0 && number != 15000 && number != 18000;
        int mode = number == 15000 ? 1 : number == 18000 ? 2 : legacyCustom || value.equalsIgnoreCase("custom") ? 3 : 0;
        String[] values = {"auto", "15000", "18000", "custom"};
        NumberFormat format = NumberFormat.getIntegerInstance(locale(context));
        CharSequence[] labels = {context.getText(R.string.opt_default), format.format(15000), format.format(18000),
                context.getText(R.string.opt_custom)};
        page.choice(R.string.opt_starting_credits, mode, labels, n -> {
            if (n != mode) {
                LauncherProfile.save(context, GAME, "StartingCredits", values[n]);
            }
        });
        if (mode == 3) {
            int current = legacyCustom ? number : wholeNumber(
                    LauncherProfile.read(GAME, "StartingCreditsCustom", ""), CREDITS_DEFAULT);
            page.action(R.string.opt_custom_credits, format.format(current), () ->
                    numberEditor(page, R.string.opt_custom_credits, current, 0, CREDITS_MAX, 0, false, updated ->
                            legacyCustom ? LauncherProfile.saveBatch(context, GAME,
                                    new String[]{"StartingCredits", "StartingCreditsCustom"},
                                    new String[]{"custom", updated})
                                    : LauncherProfile.save(context, GAME, "StartingCreditsCustom", updated)));
        }
    }

    private static void hud(Page page) {
        choice(page, R.string.opt_split_hud, GRAPHICS, "SplitHud", 0,
                new String[]{"digital", "analog"}, R.string.opt_digital, R.string.opt_analog);
        choice(page, R.string.opt_single_hud, GRAPHICS, "SingleHud", 0,
                new String[]{"analog", "digital"}, R.string.opt_analog, R.string.opt_digital);
        String[] aspects = {"4:3", "16:10", "16:9", "21:9", "32:9"};
        String value = LauncherProfile.read("Display", "HudMaxAspect", "21:9");
        String[] dimensions = value.split(":", 2);
        double aspect = decimal(dimensions[0], 0);
        if (dimensions.length == 2 && decimal(dimensions[1], 0) > 0) {
            aspect /= decimal(dimensions[1], 1);
        }
        double[] ratios = {4.0 / 3, 16.0 / 10, 16.0 / 9, 21.0 / 9, 32.0 / 9};
        int closest = 3;
        if (aspect > 0) {
            for (int i = 0; i < ratios.length; i++) {
                if (Math.abs(aspect - ratios[i]) < Math.abs(aspect - ratios[closest])) {
                    closest = i;
                }
            }
        }
        page.choice(R.string.opt_hud_max_width, closest, aspects,
                n -> LauncherProfile.save(page.context(), "Display", "HudMaxAspect", aspects[n]));
        percent(page, R.string.opt_hud_safe_zone, GRAPHICS, "HudSafeZone", 75, 100, 1, 100);
        toggle(page, R.string.opt_replay_logo, GRAPHICS, "ReplayLogo", true);
        for (HudColor color : COLORS) {
            hudColor(page, color);
        }
    }

    private static void hudColor(Page page, HudColor color) {
        Context context = page.context();
        String stored = LauncherProfile.read(HUD, color.key, "");
        boolean overridden = HEX_COLOR.matcher(stored).matches();
        String value = overridden ? stored.toUpperCase(Locale.ROOT) : color.rgb;
        String display = '#' + value;
        page.action(color.title, overridden ? display : context.getString(R.string.opt_default_value, display), () -> {
            EditText input = input(context, InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS, value);
            input.setHint(R.string.opt_rgb_hint);
            View swatch = new View(context);
            swatch.setBackgroundColor(Color.parseColor(display));
            input.addTextChangedListener(new TextWatcher() {
                @Override public void beforeTextChanged(CharSequence s, int start, int count, int after) {}
                @Override public void onTextChanged(CharSequence s, int start, int before, int count) {
                    String current = rgb(s.toString());
                    swatch.setBackgroundColor(current == null ? Color.TRANSPARENT : Color.parseColor('#' + current));
                }
                @Override public void afterTextChanged(Editable s) {}
            });
            LinearLayout body = editorBody(context);
            body.addView(swatch, -1, dp(context, 32));
            body.addView(input);
            showEditor(page, color.title, body, input, R.string.opt_rgb_error, LauncherGameOptions::rgb,
                    updated -> LauncherProfile.save(context, HUD, color.key, updated),
                    () -> LauncherProfile.save(context, HUD, color.key, null));
        });
    }

    private static void cameras(Page page) {
        percent(page, R.string.opt_fov, GRAPHICS, "Fov", 50, 200, 1, 100);
        percent(page, R.string.opt_replay_fov, GRAPHICS, "ReplayFov", 50, 200, 1, 100);
        toggle(page, R.string.opt_replay_cameras, GRAPHICS, "ExtraCameras", false);
        angle(page, R.string.opt_chase_angle, "ChaseAngle", -45, 45, 0);
        toggle(page, R.string.opt_cockpit_camera, GRAPHICS, "CockpitCamera", false);
        angle(page, R.string.opt_cockpit_fov, "CockpitFov", 30, 120, 90);
    }

    private static void extras(Page page) {
        horizontalScale(page, R.string.opt_course_scale_x, "CourseScaleX");
        range(page, R.string.opt_course_scale_y, GAME, "CourseScaleY", 5, 1000, 5, 100, false,
                n -> page.context().getString(R.string.opt_percent_format, n));
        horizontalScale(page, R.string.opt_course_scale_z, "CourseScaleZ");
        toggle(page, R.string.opt_prize_car_randomizer, GAME, "PrizeCarRandomizer", false);
        choice(page, R.string.opt_course_randomizer, GAME, "CourseRandomizer",
                isOn(GAME, "CourseRandomizer", false) ? 1 : 0,
                new String[]{"off", "on", "extended"}, R.string.opt_off, R.string.opt_on, R.string.opt_extended);
        toggle(page, R.string.opt_unrestricted_wheels, GAME, "UnrestrictedWheels", false);
        toggle(page, R.string.opt_buy_not_for_sale, GAME, "BuyNotForSale", false);
        toggle(page, R.string.opt_new_car_no_assists, GAME, "NewCarAssistsOff", false);
        choice(page, R.string.opt_rev_cut, GAME, "RevCut", 0,
                new String[]{"original", "realistic"}, R.string.opt_original, R.string.opt_realistic);
        choice(page, R.string.opt_shift, GAME, "ShiftBehavior", 0,
                new String[]{"original", "realistic", "clutch"},
                R.string.opt_original, R.string.opt_realistic, R.string.opt_clutch);
        if (LauncherProfile.read(GAME, "ShiftBehavior", "original").equalsIgnoreCase("clutch")) {
            toggle(page, R.string.opt_h_shifter, GAME, "HShifter", false);
        }
        percent(page, R.string.opt_tire_wear_player, GAME, "TireWearPlayer", 0, 1000, 5, 100);
        percent(page, R.string.opt_tire_wear_enemies, GAME, "TireWearEnemies", 0, 1000, 5, 100);
        percent(page, R.string.opt_power_player, GAME, "PowerPlayer", 10, 1000, 5, 100);
        percent(page, R.string.opt_power_enemies, GAME, "PowerEnemies", 10, 1000, 5, 100);
        percent(page, R.string.opt_grip_player, GAME, "GripPlayer", 10, 1000, 5, 100);
        percent(page, R.string.opt_grip_enemies, GAME, "GripEnemies", 10, 1000, 5, 100);
    }

    private static void surfaces(Page page) {
        for (Surface surface : SURFACES) {
            surface(page, surface.gripTitle, "SurfaceGrip" + surface.code, 1, 1000, surface.grip);
        }
        for (Surface surface : SURFACES) {
            surface(page, surface.resistanceTitle, "SurfaceResistance" + surface.code, 0, 32767, surface.resistance);
        }
    }

    private static void surface(Page page, int title, String key, int min, int max, int defaultValue) {
        Context context = page.context();
        long saved = Math.round(decimal(LauncherProfile.read(GAME, key, ""), -1) * 100);
        int current = saved < 0 ? defaultValue : clamp(saved, min, max);
        String display = decimalText(context, current, 2);
        page.action(title, saved < 0 ? context.getString(R.string.opt_default_value, display) : display,
                () -> numberEditor(page, title, current, min, max, 2, true,
                        updated -> LauncherProfile.save(context, GAME, key, updated)));
    }

    private static void challenges(Page page) {
        toggle(page, R.string.opt_money_decay, CHALLENGES, "MoneyDecay", false);
        toggle(page, R.string.opt_car_decay, CHALLENGES, "CarDecay", false);
        toggle(page, R.string.opt_course_shrinkage, CHALLENGES, "CourseShrinkage", false);
    }

    private static void debug(Page page) {
        toggle(page, R.string.opt_file_log, DEBUG, "FileLog", false);
        Context context = page.context();
        String threads = LauncherProfile.read(DEBUG, "PhysicsThreads", "auto");
        int selection = threads.equalsIgnoreCase("auto") ? 0 : clamp(integer(threads, 0, false), 0, 16) + 1;
        CharSequence[] labels = new CharSequence[18];
        labels[0] = context.getText(R.string.opt_threads_auto);
        labels[1] = context.getText(R.string.opt_off);
        NumberFormat format = NumberFormat.getIntegerInstance(locale(context));
        for (int i = 2; i < labels.length; i++) {
            labels[i] = format.format(i - 1);
        }
        page.choice(R.string.opt_physics_threads, selection, labels,
                n -> LauncherProfile.save(context, DEBUG, "PhysicsThreads", n == 0 ? "auto" : Integer.toString(n - 1)));
        toggle(page, R.string.opt_fill_garage, DEBUG, "FillGarage", false);
        toggle(page, R.string.opt_fill_money, DEBUG, "FillMoney", false);
        toggle(page, R.string.opt_unlock_arcade, DEBUG, "UnlockArcade", false);
        toggle(page, R.string.opt_unlock_licenses, DEBUG, "UnlockLicenses", false);
        toggle(page, R.string.opt_menu_race_model, DEBUG, "MenuRaceModel", false);
        String lod = LauncherProfile.read(DEBUG, "MenuRaceModelLod", "auto");
        int modelLod = !lod.isEmpty() && lod.charAt(0) >= '0' && lod.charAt(0) <= '9'
                ? clamp(integer(lod, 0, false), 0, 2) + 1 : 0;
        CharSequence[] levels = {context.getText(R.string.opt_auto), context.getText(R.string.opt_lod_finest),
                format.format(1), context.getText(R.string.opt_lod_coarsest)};
        page.choice(R.string.opt_model_lod, modelLod, levels,
                n -> LauncherProfile.save(context, DEBUG, "MenuRaceModelLod", n == 0 ? "auto" : Integer.toString(n - 1)));
    }

    private static void choice(Page page, int title, String section, String key, int fallback, String[] values,
                               int... labelIds) {
        String current = LauncherProfile.read(section, key, "");
        int selection = fallback;
        CharSequence[] labels = new CharSequence[labelIds.length];
        for (int i = 0; i < values.length; i++) {
            labels[i] = page.context().getText(labelIds[i]);
            if (values[i].equalsIgnoreCase(current)) {
                selection = i;
            }
        }
        page.choice(title, selection, labels, n -> LauncherProfile.save(page.context(), section, key, values[n]));
    }

    private static boolean isOn(String section, String key, boolean defaultOn) {
        String value = LauncherProfile.read(section, key, defaultOn ? "on" : "off");
        // Lod and ReplayLogo use opt-out parsing; every other switch uses opt-in parsing.
        if (key.equals("Lod") || key.equals("ReplayLogo")) {
            return !value.equalsIgnoreCase("off") && !value.equals("0");
        }
        return value.equalsIgnoreCase("on") || value.equals("1");
    }

    private static void toggle(Page page, int title, String section, String key, boolean defaultOn) {
        page.toggle(title, isOn(section, key, defaultOn),
                on -> LauncherProfile.save(page.context(), section, key, on ? "on" : "off"));
    }

    private static void volume(Page page, int title, String key, int fallback) {
        String value = LauncherProfile.read(AUDIO, key, "");
        int current = value.isEmpty() ? fallback : clamp(integer(value, 0, false), 0, 100);
        page.range(title, 0, 100, 1, current, n -> page.context().getString(R.string.opt_percent_format, n),
                n -> LauncherProfile.save(page.context(), AUDIO, key, Integer.toString(n)));
    }

    private static void range(Page page, int title, String section, String key, int min, int max, int step,
                              int fallback, boolean profileInt, IntFunction<CharSequence> formatter) {
        int current = clamp(integer(LauncherProfile.read(section, key, Integer.toString(fallback)),
                profileInt ? fallback : 0, profileInt), min, max);
        page.range(title, min, max, step, current, formatter,
                n -> LauncherProfile.save(page.context(), section, key, Integer.toString(n)));
    }

    private static void percent(Page page, int title, String section, String key, int min, int max, int step, int fallback) {
        range(page, title, section, key, min, max, step, fallback, true,
                n -> page.context().getString(R.string.opt_percent_format, n));
    }

    private static void angle(Page page, int title, String key, int min, int max, int fallback) {
        range(page, title, GRAPHICS, key, min, max, 1, fallback, false,
                n -> page.context().getString(R.string.opt_angle_format, n));
    }

    private static void horizontalScale(Page page, int title, String key) {
        // 400 ticks: -1000 through -5, then 5 through 1000. Zero is not a valid scale.
        int n = clamp(integer(LauncherProfile.read(GAME, key, "100"), 0, false), -1000, 1000);
        int current = n < 0 ? Math.min(-1, Math.round(n / 5f)) : Math.max(1, Math.round(n / 5f)) - 1;
        page.range(title, -200, 199, 1, current, tick -> page.context().getString(
                        tick < 0 ? R.string.opt_mirrored_percent_format : R.string.opt_percent_format, scale(tick)),
                tick -> LauncherProfile.save(page.context(), GAME, key, Integer.toString(scale(tick))));
    }

    private static int scale(int tick) {
        return (tick < 0 ? tick : tick + 1) * 5;
    }

    private static void numberEditor(Page page, int title, int current, int min, int max, int digits, boolean reset,
                                     Predicate<String> write) {
        Context context = page.context();
        int type = InputType.TYPE_CLASS_NUMBER | (digits > 0 ? InputType.TYPE_NUMBER_FLAG_DECIMAL : 0);
        char separator = DecimalFormatSymbols.getInstance(locale(context)).getDecimalSeparator();
        EditText input = input(context, type, "");
        input.setKeyListener(DigitsKeyListener.getInstance(digits == 0 ? "0123456789" : "0123456789.," + separator));
        input.setRawInputType(type);
        input.setText(iniDecimal(current, digits).replace('.', separator));
        TextView limit = new TextView(context);
        limit.setText(context.getString(R.string.opt_number_range, decimalText(context, min, digits),
                decimalText(context, max, digits)));
        LinearLayout body = editorBody(context);
        body.addView(limit);
        body.addView(input);
        showEditor(page, title, body, input, R.string.opt_number_error, value -> {
            try {
                BigDecimal number = new BigDecimal(value.trim().replace(separator, '.').replace(',', '.'));
                if (number.compareTo(BigDecimal.valueOf(min, digits)) < 0
                        || number.compareTo(BigDecimal.valueOf(max, digits)) > 0) {
                    return null;
                }
                return number.setScale(digits, RoundingMode.UNNECESSARY).toPlainString();
            } catch (NumberFormatException | ArithmeticException e) {
                return null;
            }
        }, write, reset ? () -> write.test(null) : null);
    }

    private static void showEditor(Page page, int title, LinearLayout body, EditText input, int error,
                                   Function<String, String> parse, Predicate<String> write, BooleanSupplier reset) {
        AlertDialog.Builder builder = new AlertDialog.Builder(page.context())
                .setTitle(title).setView(body)
                .setNegativeButton(android.R.string.cancel, null)
                .setPositiveButton(android.R.string.ok, null);
        if (reset != null) {
            builder.setNeutralButton(R.string.opt_restore_default, null);
        }
        AlertDialog dialog = builder.create();
        dialog.setOnShowListener(ignored -> {
            dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(view -> {
                String updated = parse.apply(input.getText().toString());
                if (updated == null) {
                    input.setError(page.context().getText(error));
                    input.requestFocus();
                } else if (write.test(updated)) {
                    dialog.dismiss();
                    page.refresh();
                }
            });
            if (reset != null) {
                dialog.getButton(AlertDialog.BUTTON_NEUTRAL).setOnClickListener(view -> {
                    if (reset.getAsBoolean()) {
                        dialog.dismiss();
                        page.refresh();
                    }
                });
            }
        });
        dialog.show();
    }

    private static LinearLayout editorBody(Context context) {
        LinearLayout body = new LinearLayout(context);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding(dp(context, 24), dp(context, 12), dp(context, 24), 0);
        return body;
    }

    private static EditText input(Context context, int type, String value) {
        EditText input = new EditText(context);
        input.setInputType(type);
        input.setSingleLine();
        input.setText(value);
        input.setSelectAllOnFocus(true);
        return input;
    }

    private static int dp(Context context, int units) {
        return Math.round(units * context.getResources().getDisplayMetrics().density);
    }

    private static String rgb(String value) {
        value = value.trim();
        if (value.startsWith("#")) {
            value = value.substring(1);
        }
        return HEX_COLOR.matcher(value).matches() ? value.toUpperCase(Locale.ROOT) : null;
    }

    private static int wholeNumber(String value, int fallback) {
        return DECIMAL_INTEGER.matcher(value).matches() ? clamp(integer(value, fallback, false), 0, CREDITS_MAX) : fallback;
    }

    private static int integer(String value, int fallback, boolean profileInt) {
        Matcher match = (profileInt ? PROFILE_INTEGER : DECIMAL_INTEGER).matcher(value.trim());
        if (!match.find()) {
            return fallback;
        }
        String digits = match.group();
        int signLength = digits.charAt(0) == '-' || digits.charAt(0) == '+' ? 1 : 0;
        boolean hex = digits.length() > signLength + 2 && (digits.charAt(signLength + 1) | 32) == 'x';
        if (hex) {
            digits = digits.substring(0, signLength) + digits.substring(signLength + 2);
        }
        try {
            return clamp(Long.parseLong(digits, hex ? 16 : 10), Integer.MIN_VALUE, Integer.MAX_VALUE);
        } catch (NumberFormatException e) {
            return digits.charAt(0) == '-' ? Integer.MIN_VALUE : Integer.MAX_VALUE;
        }
    }

    private static double decimal(String value, double fallback) {
        Matcher match = PROFILE_DECIMAL.matcher(value.trim());
        return match.find() ? Double.parseDouble(match.group()) : fallback;
    }

    private static int clamp(long value, int min, int max) {
        return (int) Math.max(min, Math.min(max, value));
    }

    private static String iniDecimal(int n, int digits) {
        return BigDecimal.valueOf(n, digits).toPlainString();
    }

    private static Locale locale(Context context) {
        return context.getResources().getConfiguration().getLocales().get(0);
    }

    private static String decimalText(Context context, int n, int digits) {
        NumberFormat format = NumberFormat.getNumberInstance(locale(context));
        format.setGroupingUsed(false);
        format.setMinimumFractionDigits(digits);
        format.setMaximumFractionDigits(digits);
        return format.format(BigDecimal.valueOf(n, digits));
    }
}
