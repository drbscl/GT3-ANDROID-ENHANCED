package org.gt3enhanced.android;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.Fragment;
import android.content.ContentResolver;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.provider.DocumentsContract;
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
import java.lang.ref.WeakReference;
import java.nio.charset.Charset;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.Comparator;
import java.util.Locale;
import java.util.Properties;
import java.util.UUID;
import java.util.regex.Matcher;
import java.util.regex.Pattern;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

final class TexturePackSettings {
    private static final String TAG = "texture-pack-documents";
    private static final String SECTION = "Textures";
    private static final String ROOT = "tex_replacements";
    private static final String PACKS = ROOT + "/packs/";
    private static final int MAX_PACKS = 256;
    private static final int MAX_FILE_BYTES = 128 << 20;
    private static final Pattern TEXTURE = Pattern.compile("^([0-9a-f]{16}).*\\.(dds|png|jpe?g)$",
            Pattern.CASE_INSENSITIVE | Pattern.DOTALL);
    private static final Pattern DUMP = Pattern.compile("[0-9A-F]{16}\\.png");

    private TexturePackSettings() {}

    static void addTo(LauncherSettings settings, LauncherActivity activity) {
        Documents documents = (Documents) activity.getFragmentManager().findFragmentByTag(TAG);
        if (documents == null) {
            documents = new Documents();
            activity.getFragmentManager().beginTransaction().add(documents, TAG).commitNow();
        }
        Documents manager = documents;
        settings.addCategory(R.string.texture_packs_title, manager::page);
    }

    private static boolean enabled(String key) {
        String value = LauncherProfile.read(SECTION, key, "on");
        return "on".equalsIgnoreCase(value) || "1".equals(value);
    }

    private static int count() {
        try {
            return Math.max(0, Math.min(MAX_PACKS, Integer.parseInt(LauncherProfile.read(SECTION, "Count", "0"))));
        } catch (NumberFormatException ex) {
            return 0;
        }
    }

    private static ArrayList<Pack> packs() {
        int count = count();
        ArrayList<Pack> packs = new ArrayList<>(count);
        for (int i = 1; i <= count; ++i) {
            String key = "Pack" + i;
            String path = LauncherProfile.read(SECTION, key, "");
            if (path != null && !path.isEmpty()) packs.add(new Pack(path, enabled(key + "On")));
        }
        return packs;
    }

    private static boolean save(ArrayList<Pack> packs) {
        int size = Math.max(count(), packs.size());
        String[] keys = new String[1 + size * 2];
        String[] values = new String[keys.length];
        keys[0] = "Count";
        values[0] = Integer.toString(packs.size());
        for (int i = 0; i < size; ++i) {
            String key = "Pack" + (i + 1);
            keys[i * 2 + 1] = key;
            keys[i * 2 + 2] = key + "On";
            if (i < packs.size()) {
                Pack pack = packs.get(i);
                values[i * 2 + 1] = pack.path;
                values[i * 2 + 2] = pack.on ? "on" : "off";
            }
        }
        return LauncherProfile.writeBatch(SECTION, keys, values);
    }

    private static File packDirectory(File files, String path) {
        return path.startsWith("/") ? new File(path) : new File(files, path);
    }

    private static boolean ownedPack(String path) {
        return path.startsWith(PACKS)
                && path.substring(PACKS.length()).matches("[0-9a-f-]{36}");
    }

    private static final class Pack {
        final String path;
        boolean on;

        Pack(String path, boolean on) {
            this.path = path;
            this.on = on;
        }
    }

    private static final class Info {
        String title;
        String authors = "";
        String description = "";
        int textures;

        Info(File folder) {
            Properties local = new Properties();
            try (InputStream in = new FileInputStream(new File(folder, "android-pack.properties"))) {
                local.load(in);
            } catch (IOException | IllegalArgumentException ex) {
                // Upstream folders have no Android import metadata.
            }
            title = local.getProperty("folder", folder.getName());
            try {
                textures = Integer.parseInt(local.getProperty("textures", "0"));
            } catch (NumberFormatException ignored) {
                textures = 0;
            }
            String text = readInfo(new File(folder, "mod.txt"));
            String[] lines = text.split("\\r?\\n", -1);
            for (int i = 0; i < lines.length; ++i) {
                int colon = lines[i].indexOf(':');
                if (colon < 0) continue;
                String field = lines[i].substring(0, colon).trim().toLowerCase(Locale.ROOT);
                String value = lines[i].substring(colon + 1).trim();
                if (field.equals("title") && !value.isEmpty()) title = value;
                else if ((field.equals("author") || field.equals("authors")) && !value.isEmpty()) {
                    authors = authors.isEmpty() ? value : authors + ", " + value;
                } else if (field.equals("description")) {
                    StringBuilder rest = new StringBuilder(value);
                    for (int j = i + 1; j < lines.length; ++j) rest.append('\n').append(lines[j]);
                    description = rest.toString().trim();
                    break;
                }
            }
        }
    }

    private static String readInfo(File file) {
        try (InputStream in = new FileInputStream(file)) {
            ByteArrayOutputStream text = new ByteArrayOutputStream();
            byte[] buffer = new byte[4096];
            while (text.size() < 65536) {
                int n = in.read(buffer, 0, Math.min(buffer.length, 65536 - text.size()));
                if (n < 0) break;
                text.write(buffer, 0, n);
            }
            byte[] bytes = text.toByteArray();
            Charset charset = StandardCharsets.UTF_8;
            int start = 0;
            if (bytes.length >= 2 && ((bytes[0] == (byte) 0xff && bytes[1] == (byte) 0xfe)
                    || (bytes[0] == (byte) 0xfe && bytes[1] == (byte) 0xff))) {
                charset = StandardCharsets.UTF_16;
            } else if (bytes.length >= 3 && bytes[0] == (byte) 0xef && bytes[1] == (byte) 0xbb
                    && bytes[2] == (byte) 0xbf) {
                start = 3;
            }
            return new String(bytes, start, bytes.length - start, charset);
        } catch (IOException ex) {
            return "";
        }
    }

    private static final class Child {
        final String id, name;
        final boolean folder;

        Child(String id, String name, String mime) {
            this.id = id;
            this.name = name;
            folder = DocumentsContract.Document.MIME_TYPE_DIR.equals(mime);
        }
    }

    private static final class NoTextures extends IOException {}

    private static int copyChildren(ContentResolver resolver, Uri tree, String parent, File folder, int depth,
                                    int count, byte[] buffer) throws IOException {
        if (depth > 64) throw new IOException("Document tree is more than 64 folders deep");
        final String id = DocumentsContract.Document.COLUMN_DOCUMENT_ID;
        final String name = DocumentsContract.Document.COLUMN_DISPLAY_NAME;
        final String mime = DocumentsContract.Document.COLUMN_MIME_TYPE;
        Uri uri = DocumentsContract.buildChildDocumentsUriUsingTree(tree, parent);
        ArrayList<Child> children = new ArrayList<>();
        try (Cursor cursor = resolver.query(uri, new String[]{id, name, mime}, null, null, null)) {
            if (cursor == null) throw new IOException("Could not list documents");
            while (cursor.moveToNext()) {
                if (!cursor.isNull(0) && !cursor.isNull(1)) {
                    children.add(new Child(cursor.getString(0), cursor.getString(1), cursor.getString(2)));
                }
            }
        }
        children.sort(Comparator.comparing((Child child) -> child.name, String.CASE_INSENSITIVE_ORDER)
                .thenComparing(child -> child.name).thenComparing(child -> child.id));
        for (Child child : children) {
            if (child.folder) {
                count = copyChildren(resolver, tree, child.id, folder, depth + 1, count, buffer);
                continue;
            }
            String filename;
            int limit = MAX_FILE_BYTES;
            Matcher match = TEXTURE.matcher(child.name);
            if (match.matches()) {
                if (count == 100000) throw new IOException("Texture pack has more than 100,000 textures");
                filename = String.format(Locale.ROOT, "%s_%05d.%s", match.group(1).toLowerCase(Locale.ROOT),
                        count++, match.group(2).toLowerCase(Locale.ROOT));
            } else if (depth == 0 && child.name.equalsIgnoreCase("mod.txt")) {
                filename = "mod.txt";
                limit = 65536;
            } else {
                continue;
            }
            try (InputStream in = resolver.openInputStream(DocumentsContract.buildDocumentUriUsingTree(tree, child.id));
                 OutputStream out = new FileOutputStream(new File(folder, filename))) {
                if (in == null) throw new IOException("Could not read document " + child.name);
                copy(in, out, buffer, limit);
            }
        }
        return count;
    }

    private static void copy(InputStream in, OutputStream out, byte[] buffer, int limit) throws IOException {
        for (int n; (n = in.read(buffer)) != -1; ) {
            if (n > limit) throw new IOException("Texture file exceeds the size limit");
            out.write(buffer, 0, n);
            limit -= n;
        }
    }

    private static String importPack(ContentResolver resolver, File files, Uri tree) throws IOException {
        String treeId = DocumentsContract.getTreeDocumentId(tree);
        String display = treeId;
        try (Cursor cursor = resolver.query(DocumentsContract.buildDocumentUriUsingTree(tree, treeId),
                new String[]{DocumentsContract.Document.COLUMN_DISPLAY_NAME}, null, null, null)) {
            if (cursor != null && cursor.moveToFirst() && !cursor.isNull(0)) display = cursor.getString(0);
        }
        String path = PACKS + UUID.randomUUID();
        File target = new File(files, path);
        File staging = new File(target.getParentFile(), "." + target.getName());
        if (!staging.mkdirs()) throw new IOException("Could not create texture pack directory");
        boolean imported = false;
        try {
            int count = copyChildren(resolver, tree, treeId, staging, 0, 0, new byte[65536]);
            if (count == 0) throw new NoTextures();
            Properties info = new Properties();
            info.setProperty("folder", display);
            info.setProperty("textures", Integer.toString(count));
            try (OutputStream out = new FileOutputStream(new File(staging, "android-pack.properties"))) {
                info.store(out, null);
            }
            if (!staging.renameTo(target)) throw new IOException("Could not install texture pack");
            imported = true;
            return path;
        } finally {
            if (!imported) removeTree(staging);
        }
    }

    private static boolean removeTree(File file) {
        File[] children = file.listFiles();
        if (children != null) {
            for (File child : children) if (!removeTree(child)) return false;
        }
        return file.delete() || !file.exists();
    }

    private static File[] dumps(File files, String folder) {
        File[] found = new File(files, ROOT + "/" + folder).listFiles(
                (dir, name) -> DUMP.matcher(name).matches() && new File(dir, name).isFile());
        if (found == null) return new File[0];
        Arrays.sort(found);
        return found;
    }

    private static void exportDumps(ContentResolver resolver, File files, Uri target) throws IOException {
        OutputStream doc = resolver.openOutputStream(target, "wt");
        if (doc == null) throw new IOException("Could not open the export document");
        byte[] buffer = new byte[65536];
        try (ZipOutputStream zip = new ZipOutputStream(new BufferedOutputStream(doc))) {
            zip.setLevel(0); // The PNGs already contain compressed image data.
            for (String folder : new String[]{"dumps", "dumps_selected"}) {
                for (File image : dumps(files, folder)) {
                    zip.putNextEntry(new ZipEntry(folder + "/" + image.getName()));
                    try (InputStream in = new BufferedInputStream(new FileInputStream(image))) {
                        copy(in, zip, buffer, MAX_FILE_BYTES);
                    }
                    zip.closeEntry();
                }
            }
        }
    }

    @SuppressWarnings("deprecation")
    public static final class Documents extends Fragment {
        private static final int PICK_TREE = 1, EXPORT = 2;
        private final Handler handler = new Handler(Looper.getMainLooper());
        private WeakReference<LauncherSettings.Page> activePage;
        private boolean busy;

        @Override public void onCreate(android.os.Bundle state) {
            super.onCreate(state);
            setRetainInstance(true);
        }

        @Override public void onDetach() {
            activePage = null;
            super.onDetach();
        }

        private void notice(int message) {
            Activity activity = getActivity();
            if (activity != null) Toast.makeText(activity, message, Toast.LENGTH_LONG).show();
        }

        private void profile(String key, String value) {
            if (!LauncherProfile.write(SECTION, key, value)) notice(R.string.texture_packs_save_failed);
        }

        private void pick(Intent intent, int code) {
            try {
                startActivityForResult(intent, code);
            } catch (RuntimeException ex) {
                notice(R.string.texture_packs_picker_failed);
            }
        }

        private void refresh() {
            LauncherSettings.Page page = activePage == null ? null : activePage.get();
            if (page != null) page.refresh();
        }

        void page(LauncherSettings.Page page) {
            activePage = new WeakReference<>(page);
            Activity activity = getActivity();
            File files = activity.getFilesDir();
            page.toggle(R.string.texture_packs_replace, enabled("Replace"), on -> profile("Replace", on ? "on" : "off"));
            page.toggle(R.string.texture_packs_precache, enabled("PreCache"),
                    on -> profile("PreCache", on ? "on" : "off"));
            page.toggle(R.string.texture_packs_dump_all, "all".equalsIgnoreCase(
                    LauncherProfile.read(SECTION, "Dump", "off")), on -> profile("Dump", on ? "all" : "off"));
            page.info(activity.getText(R.string.texture_packs_priority_info));
            if (busy) {
                page.info(activity.getText(R.string.texture_packs_busy));
                return;
            }
            ArrayList<Pack> installed = packs();
            if (installed.size() < MAX_PACKS) {
                page.action(R.string.texture_packs_import, null, () -> pick(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), PICK_TREE));
            }
            int dumps = dumps(files, "dumps").length + dumps(files, "dumps_selected").length;
            if (dumps != 0) {
                page.action(R.string.texture_packs_export, activity.getResources().getQuantityString(
                        R.plurals.texture_packs_count, dumps, dumps), () -> pick(new Intent(Intent.ACTION_CREATE_DOCUMENT)
                        .addCategory(Intent.CATEGORY_OPENABLE).setType("application/zip")
                        .putExtra(Intent.EXTRA_TITLE, "GT3-texture-dumps.zip"), EXPORT));
            }
            if (installed.isEmpty()) page.info(activity.getText(R.string.texture_packs_empty));
            for (Pack pack : installed) {
                File folder = packDirectory(files, pack.path);
                String title = new Info(folder).title;
                String label = activity.getString(R.string.settings_row, title, activity.getText(!folder.isDirectory()
                        ? R.string.texture_packs_missing : pack.on ? R.string.settings_on : R.string.settings_off));
                page.subgroup(label, editor -> details(editor, pack.path));
            }
        }

        private void details(LauncherSettings.Page editor, String path) {
            Activity activity = getActivity();
            File files = activity.getFilesDir();
            ArrayList<Pack> installed = packs();
            int index = 0;
            while (index < installed.size() && !installed.get(index).path.equals(path)) ++index;
            if (index == installed.size()) {
                editor.info(activity.getText(R.string.texture_packs_missing));
                return;
            }
            Pack pack = installed.get(index);
            File folder = packDirectory(files, path);
            Info info = new Info(folder);
            if (!folder.isDirectory()) editor.info(activity.getText(R.string.texture_packs_missing));
            if (!info.authors.isEmpty()) editor.info(activity.getString(R.string.texture_packs_authors, info.authors));
            if (info.textures > 0) editor.info(activity.getResources().getQuantityString(
                    R.plurals.texture_packs_count, info.textures, info.textures));
            if (!info.description.isEmpty()) editor.info(info.description);
            editor.toggle(R.string.texture_packs_enable, pack.on, on -> {
                pack.on = on;
                if (!save(installed)) notice(R.string.texture_packs_save_failed);
            });
            int from = index;
            if (from > 0) editor.action(R.string.texture_packs_up, null, () -> move(editor, installed, from, from - 1));
            if (from + 1 < installed.size()) editor.action(R.string.texture_packs_down, null,
                    () -> move(editor, installed, from, from + 1));
            editor.action(R.string.texture_packs_remove, null, () -> new AlertDialog.Builder(activity)
                    .setTitle(R.string.texture_packs_remove).setMessage(info.title)
                    .setNegativeButton(android.R.string.cancel, null)
                    .setPositiveButton(R.string.texture_packs_remove, (d, which) -> {
                        installed.remove(from);
                        if (!save(installed)) {
                            notice(R.string.texture_packs_save_failed);
                            return;
                        }
                        editor.refresh();
                        if (ownedPack(path)) {
                            File cache = new File(files, "cache/textures/" + folder.getName());
                            new Thread(() -> {
                                if (!(removeTree(folder) & removeTree(cache))) {
                                    handler.post(() -> notice(R.string.texture_packs_cleanup_failed));
                                }
                            }, "GT3 texture cleanup").start();
                        }
                    }).show());
        }

        private void move(LauncherSettings.Page editor, ArrayList<Pack> installed, int from, int to) {
            Collections.swap(installed, from, to);
            if (save(installed)) editor.refresh();
            else notice(R.string.texture_packs_save_failed);
        }

        @Override public void onActivityResult(int code, int result, Intent data) {
            super.onActivityResult(code, result, data);
            if (result != Activity.RESULT_OK || data == null || data.getData() == null || busy
                    || (code != PICK_TREE && code != EXPORT)) return;
            Activity activity = getActivity();
            File files = activity.getFilesDir();
            ContentResolver resolver = activity.getApplicationContext().getContentResolver();
            Uri uri = data.getData();
            busy = true;
            refresh();
            new Thread(() -> {
                String added = null;
                int message;
                try {
                    if (code == PICK_TREE) added = importPack(resolver, files, uri);
                    else exportDumps(resolver, files, uri);
                    message = code == PICK_TREE ? R.string.texture_packs_imported : R.string.texture_packs_exported;
                } catch (NoTextures ex) {
                    message = R.string.texture_packs_no_textures;
                } catch (IOException | RuntimeException ex) {
                    android.util.Log.w("GT3", "Texture pack document operation failed", ex);
                    message = code == PICK_TREE ? R.string.texture_packs_import_failed : R.string.texture_packs_export_failed;
                }
                String installedPath = added;
                int resultMessage = message;
                handler.post(() -> {
                    int finishMessage = resultMessage;
                    if (installedPath != null) {
                        ArrayList<Pack> installed = packs();
                        installed.add(new Pack(installedPath, true));
                        if (!save(installed)) {
                            new Thread(() -> removeTree(new File(files, installedPath)), "GT3 texture cleanup").start();
                            finishMessage = R.string.texture_packs_save_failed;
                        }
                    }
                    busy = false;
                    refresh();
                    notice(finishMessage);
                });
            }, "GT3 texture documents").start();
        }
    }
}
