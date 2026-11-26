package org.gt3enhanced.android;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.Fragment;
import android.app.FragmentManager;
import android.content.ActivityNotFoundException;
import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.database.Cursor;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.drawable.BitmapDrawable;
import android.graphics.drawable.Drawable;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.provider.DocumentsContract;
import android.text.Spannable;
import android.text.SpannableString;
import android.text.style.ImageSpan;
import android.widget.Toast;

import java.io.BufferedInputStream;
import java.io.BufferedOutputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.ByteBuffer;
import java.nio.charset.CharacterCodingException;
import java.nio.charset.Charset;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashSet;
import java.util.Locale;
import java.util.UUID;
import java.util.concurrent.Executor;
import java.util.concurrent.Executors;
import java.util.function.Supplier;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

public final class ModManager {
    private static final String SECTION = "Mods";
    private static final String FRAGMENT = "mod-manager-picker";
    private static final int MAX_MODS = 256;
    private static final int MAX_DEPTH = 64;
    private static final int BUFFER_SIZE = 64 * 1024;
    private static final Executor IO = Executors.newSingleThreadExecutor();
    private static final Handler MAIN = new Handler(Looper.getMainLooper());

    private ModManager() {}

    private static native String[] profile();
    private static native String[] templateDirectories(int discFd) throws IOException;

    static void addTo(LauncherSettings settings, Supplier<Uri> verifiedDisc) {
        settings.addCategory(R.string.mods_title, page -> listPage(page, verifiedDisc));
    }

    private static void listPage(LauncherSettings.Page page, Supplier<Uri> verifiedDisc) {
        Activity activity = (Activity) page.context();
        Picker picker = picker(activity, page);
        if (picker.busy()) {
            page.info(activity.getText(R.string.mods_working));
            return;
        }
        ArrayList<Mod> mods = read();
        int enabled = 0;
        for (Mod mod : mods) if (mod.enabled) ++enabled;
        page.info(activity.getString(R.string.mods_summary, mods.size(), enabled));
        page.info(activity.getText(R.string.mods_priority));
        if (mods.size() < MAX_MODS) page.action(R.string.mods_import, null, picker::pickFolder);
        if (verifiedDisc.get() != null) {
            page.action(R.string.mods_export, null, () -> picker.pickTemplate(verifiedDisc.get()));
        } else {
            page.info(activity.getText(R.string.mods_template_needs_disc));
        }
        for (Mod mod : mods) {
            Card card = new Card(activity, mod.id);
            int state = !card.installed ? R.string.mods_missing : mod.enabled ? R.string.settings_on : R.string.settings_off;
            CharSequence label = activity.getString(R.string.mods_list_entry, card.title, activity.getText(state));
            page.subgroup(label, detail -> detailPage(detail, mod.id));
        }
    }

    private static void detailPage(LauncherSettings.Page page, String id) {
        Activity activity = (Activity) page.context();
        Picker picker = picker(activity, page);
        if (picker.busy()) {
            page.info(activity.getText(R.string.mods_working));
            return;
        }
        ArrayList<Mod> mods = read();
        int i = indexOf(mods, id);
        if (i < 0) {
            page.info(activity.getText(R.string.mods_removed));
            return;
        }
        Mod mod = mods.get(i);
        Card card = new Card(activity, id);
        page.info(card.title);
        if (!card.authors.isEmpty()) page.info(activity.getString(R.string.mods_by, card.authors));
        if (!card.description.isEmpty()) page.info(card.description);
        if (card.installed) {
            page.info(activity.getResources().getQuantityString(R.plurals.mods_file_count, card.count, card.count));
            SpannableString art = artwork(activity, card.image);
            if (art != null) page.info(art);
            page.toggle(R.string.mods_enabled, mod.enabled, on -> picker.setEnabled(id, on));
        } else {
            page.info(activity.getText(R.string.mods_missing_detail));
        }
        if (i > 0) page.action(R.string.mods_move_up, null, () -> picker.move(id, -1));
        if (i + 1 < mods.size()) page.action(R.string.mods_move_down, null, () -> picker.move(id, 1));
        page.action(R.string.mods_remove, null, () -> new AlertDialog.Builder(activity)
                .setTitle(R.string.mods_remove)
                .setMessage(activity.getString(R.string.mods_remove_confirm, card.title))
                .setNegativeButton(android.R.string.cancel, null)
                .setPositiveButton(R.string.mods_remove, (dialog, which) -> picker.remove(id))
                .show());
    }

    private static Picker picker(Activity activity, LauncherSettings.Page page) {
        FragmentManager manager = activity.getFragmentManager();
        Picker picker = (Picker) manager.findFragmentByTag(FRAGMENT);
        if (picker == null) {
            picker = new Picker();
            manager.beginTransaction().add(picker, FRAGMENT).commitNow();
        }
        picker.refresh = page::refresh;
        return picker;
    }

    private static final class Mod {
        final String id;
        final boolean enabled;

        Mod(String id, boolean enabled) {
            this.id = id;
            this.enabled = enabled;
        }
    }

    private static ArrayList<Mod> read() {
        String[] values = profile();
        ArrayList<Mod> mods = new ArrayList<>(values.length);
        for (String value : values) mods.add(new Mod(value.substring(1), value.charAt(0) == '+'));
        return mods;
    }

    private static int indexOf(ArrayList<Mod> mods, String id) {
        for (int i = 0; i < mods.size(); ++i) if (mods.get(i).id.equals(id)) return i;
        return -1;
    }

    private static void save(Context context, ArrayList<Mod> mods, int oldCount) throws IOException {
        int count = Math.max(mods.size(), oldCount);
        String[] keys = new String[1 + 2 * count];
        String[] values = new String[keys.length];
        keys[0] = "Count";
        values[0] = Integer.toString(mods.size());
        for (int i = 0; i < count; ++i) {
            int at = 1 + 2 * i;
            keys[at] = "Mod" + (i + 1);
            keys[at + 1] = keys[at] + "On";
            if (i < mods.size()) {
                Mod mod = mods.get(i);
                values[at] = mod.id;
                values[at + 1] = mod.enabled ? "on" : "off";
            }
        }
        if (!LauncherProfile.writeBatch(SECTION, keys, values))
            throw new IOException(context.getString(R.string.mods_save_error));
    }

    private static File root(Context context) { return new File(context.getFilesDir(), "mods"); }

    private static final class Card {
        final boolean installed;
        final int count;
        final File image;
        String title;
        String authors = "";
        String description = "";

        Card(Context context, String id) {
            File folder = new File(root(context), id);
            File data = new File(folder, "data");
            installed = data.isDirectory();
            String name = optionalText(new File(folder, "name")).trim();
            title = name.isEmpty() ? id : name;
            int files = 0;
            try {
                files = Integer.parseInt(optionalText(new File(folder, "count")).trim());
            } catch (NumberFormatException ignored) {}
            count = files;
            image = new File(data, "mod.png");
            String[] info = optionalText(new File(data, "mod.txt")).split("\r?\n", -1);
            for (int i = 0; i < info.length; ++i) {
                int colon = info[i].indexOf(':');
                if (colon < 0) continue;
                String key = info[i].substring(0, colon).trim().toLowerCase(Locale.ROOT);
                String value = info[i].substring(colon + 1).trim();
                if (key.equals("title") && !value.isEmpty()) {
                    title = value;
                } else if ((key.equals("author") || key.equals("authors")) && !value.isEmpty()) {
                    authors += (authors.isEmpty() ? "" : ", ") + value;
                } else if (key.equals("description")) {
                    StringBuilder text = new StringBuilder(value);
                    while (++i < info.length) text.append('\n').append(info[i]);
                    description = text.toString().trim();
                    break;
                }
            }
        }
    }

    private static SpannableString artwork(Context context, File path) {
        int limit = Math.round(160 * context.getResources().getDisplayMetrics().density);
        BitmapFactory.Options options = new BitmapFactory.Options();
        options.inJustDecodeBounds = true;
        BitmapFactory.decodeFile(path.getPath(), options);
        options.inJustDecodeBounds = false;
        options.inSampleSize = 1;
        while (Math.max(options.outWidth, options.outHeight) / options.inSampleSize > 2 * limit)
            options.inSampleSize *= 2;
        Bitmap bitmap = BitmapFactory.decodeFile(path.getPath(), options);
        if (bitmap == null) {
            try (InputStream input = context.getAssets().open("mod.png")) {
                bitmap = BitmapFactory.decodeStream(input);
            } catch (IOException ignored) {}
        }
        if (bitmap == null) return null;
        Drawable art = new BitmapDrawable(context.getResources(), bitmap);
        float scale = limit / (float) Math.max(bitmap.getWidth(), bitmap.getHeight());
        art.setBounds(0, 0, Math.max(1, Math.round(bitmap.getWidth() * scale)),
                Math.max(1, Math.round(bitmap.getHeight() * scale)));
        SpannableString row = new SpannableString(context.getText(R.string.mods_artwork));
        row.setSpan(new ImageSpan(art), 0, row.length(), Spannable.SPAN_EXCLUSIVE_EXCLUSIVE);
        return row;
    }

    private static String optionalText(File file) {
        try (InputStream input = new FileInputStream(file)) {
            byte[] buffer = new byte[4096];
            ByteArrayOutputStream bytes = new ByteArrayOutputStream();
            int read;
            while (bytes.size() < BUFFER_SIZE &&
                    (read = input.read(buffer, 0, Math.min(buffer.length, BUFFER_SIZE - bytes.size()))) > 0)
                bytes.write(buffer, 0, read);
            byte[] data = bytes.toByteArray();
            if (data.length >= 2 && ((data[0] == (byte) 0xff && data[1] == (byte) 0xfe) ||
                    (data[0] == (byte) 0xfe && data[1] == (byte) 0xff)))
                return new String(data, StandardCharsets.UTF_16);
            int offset = data.length >= 3 && data[0] == (byte) 0xef && data[1] == (byte) 0xbb &&
                    data[2] == (byte) 0xbf ? 3 : 0;
            try {
                return StandardCharsets.UTF_8.newDecoder()
                        .decode(ByteBuffer.wrap(data, offset, data.length - offset)).toString();
            } catch (CharacterCodingException e) {
                return new String(data, offset, data.length - offset, Charset.forName("windows-1252"));
            }
        } catch (IOException ignored) {
            return "";
        }
    }

    private static boolean component(String name) {
        return name != null && !name.isEmpty() && !name.equals(".") && !name.equals("..") &&
                name.indexOf('/') < 0 && name.indexOf('\\') < 0 && name.indexOf('\0') < 0;
    }

    private static String fold(String name) {
        StringBuilder result = new StringBuilder(name.length());
        for (int i = 0; i < name.length(); ++i) {
            char c = name.charAt(i);
            result.append(c >= 'A' && c <= 'Z' ? (char) (c + 'a' - 'A') : c);
        }
        return result.toString();
    }

    private static void mkdir(File folder) throws IOException {
        if (!folder.isDirectory() && !folder.mkdir()) throw new IOException(folder.getName());
    }

    private static void writeText(File file, String text) throws IOException {
        try (OutputStream out = new FileOutputStream(file)) {
            out.write(text.getBytes(StandardCharsets.UTF_8));
        }
    }

    private static boolean deleteTree(File file) {
        boolean ok = true;
        File[] children = file.listFiles();
        if (children != null) for (File child : children) ok &= deleteTree(child);
        return (file.delete() || !file.exists()) && ok;
    }

    private static void copy(InputStream input, OutputStream out, byte[] buffer) throws IOException {
        for (int n; (n = input.read(buffer)) != -1;) out.write(buffer, 0, n);
    }

    private static void importFolder(Context context, Uri tree) throws IOException {
        ArrayList<Mod> mods = read();
        if (mods.size() >= MAX_MODS) throw new IOException(context.getString(R.string.mods_limit));
        ContentResolver resolver = context.getContentResolver();
        String doc = DocumentsContract.getTreeDocumentId(tree);
        Uri source = DocumentsContract.buildDocumentUriUsingTree(tree, doc);
        String name;
        try (Cursor cursor = resolver.query(source, new String[] {DocumentsContract.Document.COLUMN_DISPLAY_NAME},
                null, null, null)) {
            if (cursor == null || !cursor.moveToFirst()) throw new IOException(context.getString(R.string.document_unavailable));
            name = cursor.getString(0);
        }
        File base = root(context);
        mkdir(base);
        String id = UUID.randomUUID().toString().replace("-", "");
        File staging = new File(base, ".import-" + id);
        File installed = new File(base, id);
        if (!staging.mkdir()) throw new IOException(context.getString(R.string.mods_storage_error));
        boolean published = false;
        boolean committed = false;
        try {
            File data = new File(staging, "data");
            mkdir(data);
            int count = copyFolder(context, resolver, tree, doc, data, 0, new HashSet<>(), new byte[BUFFER_SIZE]);
            writeText(new File(staging, "name"), name == null ? "" : name);
            writeText(new File(staging, "count"), Integer.toString(count));
            if (installed.exists() || !staging.renameTo(installed))
                throw new IOException(context.getString(R.string.mods_storage_error));
            published = true;
            mods.add(0, new Mod(id, true));
            save(context, mods, mods.size() - 1);
            committed = true;
        } finally {
            if (!committed) deleteTree(published ? installed : staging);
        }
    }

    private static int copyFolder(Context context, ContentResolver resolver, Uri tree, String doc, File into,
                                  int depth, HashSet<String> ancestors, byte[] buffer) throws IOException {
        if (depth > MAX_DEPTH || !ancestors.add(doc))
            throw new IOException(context.getString(R.string.mods_invalid_tree));
        Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, doc);
        String[] columns = {DocumentsContract.Document.COLUMN_DOCUMENT_ID,
                DocumentsContract.Document.COLUMN_DISPLAY_NAME, DocumentsContract.Document.COLUMN_MIME_TYPE};
        HashSet<String> names = new HashSet<>();
        int count = 0;
        try {
            ArrayList<Child> entries = new ArrayList<>();
            try (Cursor cursor = resolver.query(children, columns, null, null, null)) {
                if (cursor == null || cursor.getExtras().getBoolean(DocumentsContract.EXTRA_LOADING))
                    throw new IOException(context.getString(R.string.document_unavailable));
                while (cursor.moveToNext()) {
                    String id = cursor.getString(0);
                    String name = cursor.getString(1);
                    if (id == null || !component(name))
                        throw new IOException(context.getString(R.string.mods_invalid_tree));
                    String key = fold(name);
                    if (key.equals("desktop.ini") || key.equals("thumbs.db") || name.equals(".DS_Store")) continue;
                    if (!names.add(key)) throw new IOException(context.getString(R.string.mods_duplicate_name, name));
                    boolean card = depth == 0 && (key.equals("mod.txt") || key.equals("mod.png"));
                    boolean folder = DocumentsContract.Document.MIME_TYPE_DIR.equals(cursor.getString(2));
                    if (card && folder) throw new IOException(context.getString(R.string.mods_invalid_tree));
                    entries.add(new Child(id, card ? key : name, folder, card));
                }
            }
            for (Child child : entries) {
                File file = new File(into, child.name);
                if (child.folder) {
                    mkdir(file);
                    count += copyFolder(context, resolver, tree, child.id, file, depth + 1, ancestors, buffer);
                } else {
                    Uri uri = DocumentsContract.buildDocumentUriUsingTree(tree, child.id);
                    try (InputStream input = resolver.openInputStream(uri)) {
                        if (input == null) throw new IOException(child.name);
                        try (OutputStream output = new FileOutputStream(file)) {
                            copy(input, output, buffer);
                        }
                    }
                    if (!child.card) ++count;
                }
            }
        } finally {
            ancestors.remove(doc);
        }
        return count;
    }

    private static final class Child {
        final String id;
        final String name;
        final boolean folder;
        final boolean card;

        Child(String id, String name, boolean folder, boolean card) {
            this.id = id;
            this.name = name;
            this.folder = folder;
            this.card = card;
        }
    }

    private static void exportTemplate(Context context, Uri disc, Uri output) throws IOException {
        ContentResolver resolver = context.getContentResolver();
        boolean complete = false;
        try {
            String[] directories;
            try (ParcelFileDescriptor fd = resolver.openFileDescriptor(disc, "r")) {
                if (fd == null) throw new IOException(context.getString(R.string.document_unavailable));
                directories = templateDirectories(fd.getFd());
            }
            try (OutputStream stream = resolver.openOutputStream(output, "w")) {
                if (stream == null) throw new IOException(context.getString(R.string.document_unavailable));
                try (ZipOutputStream zip = new ZipOutputStream(new BufferedOutputStream(stream))) {
                    for (String path : directories) {
                        for (String part : path.split("/", -1)) {
                            if (!component(part)) throw new IOException(context.getString(R.string.mods_invalid_tree));
                        }
                        zip.putNextEntry(new ZipEntry(path + '/'));
                        zip.closeEntry();
                    }
                    zip.putNextEntry(new ZipEntry("mod.txt"));
                    zip.write(context.getString(R.string.mods_template_metadata).getBytes(StandardCharsets.UTF_8));
                    zip.closeEntry();
                    zip.putNextEntry(new ZipEntry("mod.png"));
                    try (InputStream image = new BufferedInputStream(context.getAssets().open("mod.png"))) {
                        copy(image, zip, new byte[BUFFER_SIZE]);
                    }
                    zip.closeEntry();
                }
            }
            complete = true;
        } finally {
            if (!complete) {
                try {
                    DocumentsContract.deleteDocument(resolver, output);
                } catch (IOException | RuntimeException ignored) {}
            }
        }
    }

    private interface Work {
        void run(Context context) throws IOException;
    }

    private interface Edit {
        void apply(ArrayList<Mod> mods, int index);
    }

    /** Owns SAF results independently of the settings dialog and launcher activity instance. */
    public static final class Picker extends Fragment {
        private static final int PICK_FOLDER = 1;
        private static final int PICK_TEMPLATE = 2;
        private int pending;
        private boolean working;
        private Uri disc;
        private Runnable refresh;

        @Override public void onCreate(Bundle state) {
            super.onCreate(state);
            setRetainInstance(true);
            if (state != null) {
                pending = state.getInt("pending");
                disc = state.getParcelable("disc");
            }
        }

        @Override public void onSaveInstanceState(Bundle state) {
            super.onSaveInstanceState(state);
            state.putInt("pending", pending);
            state.putParcelable("disc", disc);
        }

        @Override public void onDetach() {
            refresh = null;
            super.onDetach();
        }

        private boolean busy() { return pending != 0 || working; }

        private void update() { if (refresh != null) refresh.run(); }

        private void pickFolder() {
            pick(PICK_FOLDER, new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE)
                    .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION));
        }

        private void pickTemplate(Uri source) {
            if (busy()) return;
            if (source == null) {
                Toast.makeText(getActivity(), R.string.mods_template_needs_disc, Toast.LENGTH_LONG).show();
                return;
            }
            disc = source;
            pick(PICK_TEMPLATE, new Intent(Intent.ACTION_CREATE_DOCUMENT)
                    .addCategory(Intent.CATEGORY_OPENABLE).setType("application/zip")
                    .putExtra(Intent.EXTRA_TITLE, "GT3-Mod-Template.zip")
                    .addFlags(Intent.FLAG_GRANT_WRITE_URI_PERMISSION));
        }

        private void pick(int request, Intent intent) {
            if (busy()) return;
            try {
                pending = request;
                startActivityForResult(intent, request);
                update();
            } catch (ActivityNotFoundException e) {
                pending = 0;
                disc = null;
                Toast.makeText(getActivity(), R.string.picker_unavailable, Toast.LENGTH_LONG).show();
            }
        }

        @Override public void onActivityResult(int request, int result, Intent data) {
            super.onActivityResult(request, result, data);
            if (request != pending) return;
            pending = 0;
            Uri source = disc;
            disc = null;
            Uri target = result == Activity.RESULT_OK && data != null ? data.getData() : null;
            if (target == null) {
                update();
            } else if (request == PICK_FOLDER) {
                work(R.string.mods_imported, context -> importFolder(context, target));
            } else if (request == PICK_TEMPLATE && source != null) {
                work(R.string.mods_exported, context -> exportTemplate(context, source, target));
            } else {
                update();
            }
        }

        private void setEnabled(String id, boolean enabled) {
            edit(id, (mods, at) -> mods.set(at, new Mod(id, enabled)));
        }

        private void move(String id, int offset) {
            edit(id, (mods, at) -> {
                int to = at + offset;
                if (0 <= to && to < mods.size()) Collections.swap(mods, at, to);
            });
        }

        private void edit(String id, Edit change) {
            work(0, context -> {
                ArrayList<Mod> mods = read();
                int at = indexOf(mods, id);
                if (at < 0) return;
                change.apply(mods, at);
                save(context, mods, mods.size());
            });
        }

        private void remove(String id) {
            work(R.string.mods_removed, context -> {
                ArrayList<Mod> mods = read();
                int at = indexOf(mods, id);
                if (at < 0) return;
                mods.remove(at);
                save(context, mods, mods.size() + 1);
                if (!deleteTree(new File(root(context), id)))
                    throw new IOException(context.getString(R.string.mods_delete_error));
            });
        }

        private void work(int done, Work operation) {
            if (busy() || getActivity() == null) return;
            Context app = getActivity().getApplicationContext();
            working = true;
            update();
            IO.execute(() -> {
                String error = null;
                try {
                    operation.run(app);
                } catch (IOException | SecurityException | IllegalArgumentException e) {
                    error = e.getMessage();
                    if (error == null || error.isEmpty()) error = app.getString(R.string.document_unavailable);
                }
                String failure = error;
                MAIN.post(() -> {
                    working = false;
                    update();
                    if (failure != null) Toast.makeText(app, app.getString(R.string.mods_error, failure), Toast.LENGTH_LONG).show();
                    else if (done != 0) Toast.makeText(app, done, Toast.LENGTH_SHORT).show();
                });
            });
        }
    }
}
