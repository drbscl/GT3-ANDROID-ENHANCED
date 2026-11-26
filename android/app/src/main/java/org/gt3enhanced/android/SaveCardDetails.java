package org.gt3enhanced.android;

import android.content.Context;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.Charset;
import java.text.DateFormat;
import java.text.NumberFormat;
import java.util.Date;
import java.util.Locale;

final class SaveCardDetails {
    private static final int GAME = 0, REPLAY = 1, BEST_LAP = 2, LICENSE = 3, SETTING = 4, OTHER = 5;
    private static final int[] KINDS = {R.string.save_kind_game, R.string.save_kind_replay,
            R.string.save_kind_best_lap, R.string.save_kind_license, R.string.save_kind_setting,
            R.string.save_kind_other};
    private static final String[] LICENSES = {"B", "A", "IB", "IA", "S", "D"};
    private static final Charset SHIFT_JIS = Charset.forName("Shift_JIS");

    final String folder;
    final String title;
    final long clusters;
    final long modified;
    final int kind;
    final byte[] iconSystem;
    private final ByteBuffer thumbnail;
    private final String iconFile;

    SaveCardDetails(String folder, long clusters, long modified, byte[] icon, byte[] thumbnail) {
        this.folder = folder;
        this.clusters = clusters;
        this.modified = modified;
        this.iconSystem = icon;
        String decodedTitle = "";
        if (icon.length >= 0x104 && icon[0] == 'P' && icon[1] == 'S' && icon[2] == '2' && icon[3] == 'D') {
            int split = Math.min(68, (icon[6] & 255) | ((icon[7] & 255) << 8));
            String first = readTitle(icon, 0xc0, split);
            String second = readTitle(icon, 0xc0 + split, 68 - split);
            decodedTitle = (first + " " + second).trim();
            iconFile = icon.length >= 0x144 ? sjisField(icon, 0x104, 64) : "";
        } else {
            iconFile = "";
        }
        title = decodedTitle.isEmpty() ? folder : decodedTitle;
        this.thumbnail = thumbnail.length == 0x60 ? ByteBuffer.wrap(thumbnail).order(ByteOrder.LITTLE_ENDIAN) : null;
        if (this.thumbnail == null) {
            kind = OTHER;
        } else {
            int category = this.thumbnail.getInt(0x54);
            kind = switch (this.thumbnail.getInt(0)) {
                case 0 -> GAME;
                case 1 -> SETTING;
                case 2 -> REPLAY;
                case 3 -> category >= 9 && category < 15 ? LICENSE : BEST_LAP;
                default -> OTHER;
            };
        }
    }

    String iconFile() { return iconFile; }

    String summary(Context context) {
        int region = 0;
        if (folder.length() >= 2 && folder.charAt(0) == 'B') {
            region = switch (folder.charAt(1)) {
                case 'A' -> R.string.save_region_usa;
                case 'E' -> R.string.save_region_europe;
                case 'I' -> R.string.save_region_japan;
                default -> 0;
            };
        }
        String kindText = context.getString(KINDS[kind]);
        if (region != 0) kindText = context.getString(R.string.save_kind_region, kindText, context.getString(region));
        return context.getString(R.string.save_summary, kindText, number(clusters),
                DateFormat.getDateTimeInstance(DateFormat.SHORT, DateFormat.SHORT).format(new Date(modified)));
    }

    String description(Context context) {
        StringBuilder body = new StringBuilder(summary(context));
        if (thumbnail != null && kind != OTHER) {
            switch (kind) {
                case GAME -> {
                    int license = thumbnail.getInt(0x14);
                    line(body, context.getString(R.string.save_game_progress, number(thumbnail.getInt(0x18)),
                            number(thumbnail.getLong(0x08)), number(thumbnail.getInt(0x10))));
                    if (license >= 0 && license < LICENSES.length) {
                        line(body, context.getString(R.string.save_game_license, LICENSES[license]));
                    }
                    float completion = thumbnail.getFloat(0x1c);
                    if (Float.isFinite(completion) && completion >= 0) {
                        line(body, context.getString(R.string.save_game_complete, decimal(completion)));
                    }
                }
                case SETTING -> addMeasure(body, context, R.string.save_power, thumbnail.getFloat(0x18));
                case REPLAY -> {
                    addRaceTime(body, context);
                    int laps = thumbnail.getInt(0x20);
                    if (laps > 0) line(body, context.getResources().getQuantityString(R.plurals.save_laps, laps, number(laps)));
                    addMeasure(body, context, R.string.save_power, thumbnail.getFloat(0x24));
                }
                case BEST_LAP, LICENSE -> {
                    if (thumbnail.getInt(0x54) == 0x11) {
                        float speed = thumbnail.getFloat(0x08) * 3.6f;
                        if (Float.isFinite(speed) && speed > 0) {
                            line(body, context.getString(R.string.save_top_speed, decimal(speed)));
                        }
                    } else {
                        addRaceTime(body, context);
                    }
                    addMeasure(body, context, R.string.save_power, thumbnail.getFloat(0x20));
                    addMeasure(body, context, R.string.save_weight, thumbnail.getFloat(0x24));
                }
            }
            String mode = asciiField(thumbnail.array(), 0x39, 0x18);
            if (!mode.isEmpty()) line(body, context.getString(R.string.save_mode, mode));
            String comment = asciiField(thumbnail.array(), 0x28, 0x10);
            if (!comment.isEmpty()) line(body, context.getString(R.string.save_comment, comment));
        }
        line(body, context.getString(R.string.save_folder, folder));
        return body.toString();
    }

    private void addRaceTime(StringBuilder body, Context context) {
        int ms = thumbnail.getInt(0x08);
        if (ms > 0) {
            int hours = ms / 3_600_000, minutes = ms / 60_000 % 60, seconds = ms / 1000 % 60, fraction = ms % 1000;
            String text = hours == 0 ? String.format(Locale.ROOT, "%d′%02d.%03d", minutes, seconds, fraction)
                    : String.format(Locale.ROOT, "%d:%02d′%02d.%03d", hours, minutes, seconds, fraction);
            line(body, context.getString(R.string.save_time, text));
        }
    }

    private static void addMeasure(StringBuilder body, Context context, int res, float value) {
        if (Float.isFinite(value) && value > 0) line(body, context.getString(res, number((long) value)));
    }

    static String number(long n) { return NumberFormat.getIntegerInstance().format(n); }

    private static String decimal(float n) {
        NumberFormat format = NumberFormat.getNumberInstance();
        format.setMinimumFractionDigits(1);
        format.setMaximumFractionDigits(1);
        return format.format(n);
    }

    private static void line(StringBuilder body, String text) { body.append('\n').append(text); }

    private static String asciiField(byte[] bytes, int at, int n) {
        StringBuilder text = new StringBuilder();
        for (int i = at; i < at + n && bytes[i] != 0; i++) {
            if (bytes[i] >= 0x20 && bytes[i] < 0x7f) text.append((char) bytes[i]);
        }
        return text.toString().trim();
    }

    private static String sjisField(byte[] bytes, int at, int n) {
        int count = 0;
        while (count < n && bytes[at + count] != 0) count++;
        return new String(bytes, at, count, SHIFT_JIS);
    }

    private static String readTitle(byte[] bytes, int at, int n) {
        String text = sjisField(bytes, at, n);
        StringBuilder normalized = new StringBuilder(text.length());
        for (int i = 0; i < text.length(); i++) {
            char c = text.charAt(i);
            if (c >= '\uff01' && c <= '\uff5e') c -= 0xfee0;
            else if (c == '\u3000') c = ' ';
            else if (c == '\u2212') c = '-';
            if (!Character.isISOControl(c)) normalized.append(c);
        }
        return normalized.toString().trim();
    }
}
