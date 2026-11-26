package org.gt3enhanced.android;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.Fragment;
import android.content.ClipData;
import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.provider.DocumentsContract;
import android.provider.OpenableColumns;
import android.text.InputType;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.Toast;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.lang.ref.WeakReference;
import java.nio.charset.StandardCharsets;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Comparator;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Properties;
import java.util.Set;
import java.util.UUID;
import java.util.function.Supplier;

import static android.provider.DocumentsContract.Document;

final class SoundtrackManager {
    private static final String TAG = "soundtrack_documents";
    private static final String IMPORT = "host:soundtrack/";
    private static final int RACE = 2, GROUPS = 17;
    private static final int ORIGINAL = 0, SILENCE = 1, TAGS = 2, MOVE = 3, REMOVE = 4, ADD = 5, ASSIGN = 6;
    private static final int MAX_PLAYLIST_BYTES = 64 << 20;
    private static final long MAX_TRACK_BYTES = 0xfffff800L;

    private static native Object[] captureMountedDisc();
    private static native String[][] playlistRows(byte[] image);
    private static native String[] slotNames();
    private static native String[] probeImport(int fd);
    private static native byte[] editPlaylist(byte[] image, byte[] baseline, int group, int command,
                                              int index, int destination, String[][] tracks);

    private SoundtrackManager() {}

    static final class Disc {
        private final String scope;
        private final byte[] original;
        private final State stock;
        private final List<Song> files = new ArrayList<>();

        private Disc(Object[] raw, State stock) {
            scope = (String) raw[0];
            original = (byte[]) raw[1];
            this.stock = stock;
            for (String[] file : (String[][]) raw[2]) files.add(new Song(file[0], file, true));
        }
    }

    // Call on the launcher disc I/O queue while the verified disc is mounted.
    // The snapshot never reads from that mount again.
    static Disc snapshotMountedDisc() {
        Object[] raw = captureMountedDisc();
        if (raw == null) return null;
        String[][] rows = playlistRows((byte[]) raw[1]);
        return rows == null ? null : new Disc(raw, new State(rows));
    }

    static void addTo(LauncherSettings settings, Supplier<Disc> selection) {
        settings.addCategory(R.string.soundtrack_manager, page -> {
            Disc disc = selection.get();
            if (disc == null) {
                page.info(page.context().getText(R.string.soundtrack_no_disc));
                return;
            }
            Activity activity = (Activity) page.context();
            Documents documents = (Documents) activity.getFragmentManager().findFragmentByTag(TAG);
            if (documents == null) {
                documents = new Documents();
                activity.getFragmentManager().beginTransaction().add(documents, TAG).commitNow();
            }
            Documents manager = documents;
            Store store = new Store(activity.getFilesDir(), disc);
            page.info(activity.getText(R.string.soundtrack_startup));
            page.subgroup(R.string.soundtrack_race, p -> manager.race(p, store));
            page.subgroup(R.string.soundtrack_events, p -> manager.events(p, store));
        });
    }

    private record Track(String file, String title, String artist) {}

    private static final class State {
        final List<List<Track>> groups = new ArrayList<>(GROUPS);

        State(String[][] rows) {
            for (int i = 0; i < GROUPS; i++) groups.add(new ArrayList<>());
            for (String[] row : rows) groups.get(Integer.parseInt(row[0])).add(new Track(row[1], row[2], row[3]));
        }

        List<Track> group(int group) { return groups.get(group); }
    }

    private record Song(String name, String[] fields, boolean disc) {
        String file() { return fields[0]; }
        String format() { return fields[3]; }
    }

    private static final class Store {
        final Disc disc;
        final File root, tracks, playlist;

        Store(File files, Disc disc) {
            this.disc = disc;
            root = new File(new File(files, "soundtracks"), disc.scope);
            tracks = new File(root, "tracks");
            playlist = new File(root, "playlist.inf");
        }

        private byte[] image() throws IOException {
            if (!playlist.exists()) return disc.original;
            try (FileInputStream file = new FileInputStream(playlist)) {
                long size = file.getChannel().size();
                if (size <= 0 || size > MAX_PLAYLIST_BYTES) throw new IOException("Invalid soundtrack size");
                byte[] bytes = new byte[(int) size];
                for (int offset = 0; offset < bytes.length;) {
                    int got = file.read(bytes, offset, bytes.length - offset);
                    if (got < 0) throw new IOException("Truncated soundtrack");
                    offset += got;
                }
                return bytes;
            }
        }

        State state() throws IOException {
            byte[] snapshot = image();
            if (snapshot == disc.original) return disc.stock;
            String[][] rows = playlistRows(snapshot);
            if (rows == null) throw new IOException("Invalid soundtrack playlist");
            return new State(rows);
        }

        void change(int group, int command, int index, int destination, String[][] data) throws IOException {
            byte[] result = editPlaylist(image(), disc.original, group, command, index, destination, data);
            if (result == null) throw new IOException("Invalid playlist edit");
            writeAtomic(playlist, out -> out.write(result));
        }

        private Song imported(File audio) {
            File properties = new File(tracks, audio.getName() + ".properties");
            try (FileInputStream input = new FileInputStream(properties)) {
                if (!audio.isFile()) return null;
                Properties info = new Properties();
                info.load(input);
                String name = info.getProperty("filename");
                if (name == null) return null;
                String[] fields = {IMPORT + audio.getName(), info.getProperty("title", stem(name)),
                        info.getProperty("artist", ""), info.getProperty("format", ""),
                        info.getProperty("rate", "0"), info.getProperty("frames", "0")};
                return new Song(name, fields, false);
            } catch (IOException | IllegalArgumentException e) {
                return null;
            }
        }

        Map<String, Song> available() {
            Map<String, Song> result = new LinkedHashMap<>();
            for (Song song : disc.files) result.put(fileKey(song.file()), song);
            File[] copies = tracks.listFiles((dir, name) -> musicName(name));
            if (copies != null) {
                List<Song> imported = new ArrayList<>();
                for (File file : copies) {
                    Song song = imported(file);
                    if (song != null) imported.add(song);
                }
                imported.sort(Comparator.comparing(Song::name, String.CASE_INSENSITIVE_ORDER).thenComparing(Song::file));
                for (Song song : imported) result.put(song.file(), song);
            }
            return result;
        }

        Song importOne(ContentResolver resolver, DocumentFile source) throws IOException {
            if (!tracks.isDirectory() && !tracks.mkdirs()) throw new IOException("No import directory");
            String id = UUID.nameUUIDFromBytes(source.key().getBytes(StandardCharsets.UTF_8)).toString();
            for (String extension : new String[]{".wav", ".mp3"}) {
                Song existing = imported(new File(tracks, id + extension));
                if (existing != null) return existing;
            }

            File stage = File.createTempFile("import-", ".tmp", tracks);
            try {
                try (InputStream input = resolver.openInputStream(source.uri()); FileOutputStream output = new FileOutputStream(stage)) {
                    if (input == null) throw new IOException("Audio document unavailable");
                    byte[] block = new byte[64 << 10];
                    long size = 0;
                    for (int got; (got = input.read(block)) != -1;) {
                        size += got;
                        if (size > MAX_TRACK_BYTES) throw new IOException("Audio document is too large");
                        output.write(block, 0, got);
                    }
                    output.getFD().sync();
                }
                String[] fields;
                try (ParcelFileDescriptor fd = ParcelFileDescriptor.open(stage, ParcelFileDescriptor.MODE_READ_ONLY)) {
                    fields = probeImport(fd.getFd());
                }
                if (fields == null) throw new IOException("Unsupported audio document");
                File audio = new File(tracks, id + "." + fields[0]);
                fields[0] = IMPORT + audio.getName();
                if (fields[1].isEmpty()) fields[1] = stem(source.name());
                Properties info = new Properties();
                info.setProperty("filename", source.name());
                info.setProperty("title", fields[1]);
                info.setProperty("artist", fields[2]);
                info.setProperty("format", fields[3]);
                info.setProperty("rate", fields[4]);
                info.setProperty("frames", fields[5]);
                File properties = new File(tracks, audio.getName() + ".properties");
                writeAtomic(properties, out -> info.store(out, null));
                if (!stage.renameTo(audio)) {
                    properties.delete();
                    throw new IOException("Could not save the song");
                }
                return new Song(source.name(), fields, false);
            } finally {
                stage.delete();
            }
        }
    }

    private interface Writer { void write(FileOutputStream out) throws IOException; }

    // The game process sees either complete version of the playlist, never a partial write.
    private static void writeAtomic(File target, Writer writer) throws IOException {
        File directory = target.getParentFile();
        if (!directory.isDirectory() && !directory.mkdirs()) throw new IOException("No soundtrack directory");
        File stage = File.createTempFile("write-", ".tmp", directory);
        try {
            try (FileOutputStream out = new FileOutputStream(stage)) {
                writer.write(out);
                out.getFD().sync();
            }
            if (!stage.renameTo(target)) throw new IOException("Could not replace soundtrack data");
        } finally {
            stage.delete();
        }
    }

    private static String stem(String filename) {
        int dot = filename.lastIndexOf('.');
        return dot > 0 ? filename.substring(0, dot) : filename;
    }

    private static boolean musicName(String name) {
        String lower = name.toLowerCase(Locale.ROOT);
        return lower.endsWith(".wav") || lower.endsWith(".mp3");
    }

    private static String fileKey(String name) { return name.toLowerCase(Locale.ROOT); }

    private record DocumentFile(Uri uri, String name, String path, String key) {}
    private record Folder(String id, String path) {}

    private static String documentKey(Context context, Uri uri) {
        if (DocumentsContract.isDocumentUri(context, uri))
            return uri.getAuthority() + "/" + DocumentsContract.getDocumentId(uri);
        return uri.toString();
    }

    private static DocumentFile document(Context context, Uri uri) {
        final String[] projection = {OpenableColumns.DISPLAY_NAME};
        String name = null;
        try (Cursor row = context.getContentResolver().query(uri, projection, null, null, null)) {
            if (row != null && row.moveToFirst()) name = row.getString(0);
        }
        if (name == null || name.isEmpty()) name = uri.getLastPathSegment();
        if (name == null || name.isEmpty()) name = context.getString(R.string.soundtrack_untitled);
        return new DocumentFile(uri, name, name, documentKey(context, uri));
    }

    private static List<DocumentFile> folderSongs(Context context, Uri root) throws IOException {
        ArrayList<DocumentFile> files = new ArrayList<>();
        ArrayDeque<Folder> folders = new ArrayDeque<>();
        Set<String> visited = new HashSet<>();
        folders.add(new Folder(DocumentsContract.getTreeDocumentId(root), ""));
        final String[] projection = {Document.COLUMN_DOCUMENT_ID, Document.COLUMN_DISPLAY_NAME, Document.COLUMN_MIME_TYPE};
        ContentResolver resolver = context.getContentResolver();
        while (!folders.isEmpty()) {
            Folder folder = folders.removeLast();
            if (!visited.add(folder.id())) continue;
            Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(root, folder.id());
            try (Cursor rows = resolver.query(children, projection, null, null, null)) {
                if (rows == null) throw new IOException("Music folder unavailable");
                while (rows.moveToNext()) {
                    String id = rows.getString(0), name = rows.getString(1), type = rows.getString(2);
                    if (id == null || name == null) continue;
                    String path = folder.path() + name;
                    if (Document.MIME_TYPE_DIR.equals(type)) {
                        folders.add(new Folder(id, path + "/"));
                    } else if (musicName(name)) {
                        Uri uri = DocumentsContract.buildDocumentUriUsingTree(root, id);
                        files.add(new DocumentFile(uri, name, path, root.getAuthority() + "/" + id));
                    }
                }
            }
        }
        files.sort(Comparator.comparing(DocumentFile::path, String.CASE_INSENSITIVE_ORDER).thenComparing(DocumentFile::path));
        return files;
    }

    @SuppressWarnings("deprecation")
    public static final class Documents extends Fragment {
        private static final int PICK = 1, FOLDER = 2;
        private final Handler main = new Handler(Looper.getMainLooper());
        private WeakReference<LauncherSettings.Page> visible = new WeakReference<>(null);
        private Store pending;
        private int pendingGroup;
        private boolean busy;

        @Override public void onCreate(Bundle state) {
            super.onCreate(state);
            setRetainInstance(true);
        }

        private void toast(int message) {
            Activity activity = getActivity();
            if (activity != null) Toast.makeText(activity, message, Toast.LENGTH_LONG).show();
        }

        private void refresh() {
            LauncherSettings.Page page = visible.get();
            if (page != null) page.refresh();
        }

        private State open(LauncherSettings.Page page, Store store) {
            visible = new WeakReference<>(page);
            if (busy) {
                page.info(page.context().getText(R.string.soundtrack_importing));
                return null;
            }
            try {
                return store.state();
            } catch (IOException e) {
                page.info(page.context().getText(R.string.soundtrack_read_failed));
                return null;
            }
        }

        private boolean save(Store store, int group, int command, int first, int last, String[][] values) {
            if (busy) return false;
            try {
                store.change(group, command, first, last, values);
                refresh();
                return true;
            } catch (IOException e) {
                toast(R.string.soundtrack_save_failed);
                return false;
            }
        }

        private void confirm(Store store, int group, int command, int index, int title) {
            Activity activity = getActivity();
            if (activity == null) return;
            new AlertDialog.Builder(activity).setTitle(title).setNegativeButton(android.R.string.cancel, null)
                    .setPositiveButton(android.R.string.ok, (dialog, which) -> save(store, group, command, index, 0, null)).show();
        }

        private CharSequence label(Context context, Track track, Song source) {
            if (!track.title().isEmpty()) return track.title();
            return source != null ? source.name() : context.getText(R.string.soundtrack_untitled);
        }

        private void race(LauncherSettings.Page page, Store store) {
            State state = open(page, store);
            if (state == null) return;
            Context context = page.context();
            page.action(R.string.soundtrack_add_files, null, () -> pick(store, RACE, false));
            page.action(R.string.soundtrack_add_folder, null, () -> pick(store, RACE, true));
            page.subgroup(R.string.soundtrack_choose_existing, p -> chooseExisting(p, store, RACE));
            page.info(context.getText(R.string.soundtrack_import_note));
            page.info(context.getText(R.string.soundtrack_order_note));
            List<Track> songs = state.group(RACE);
            if (store.playlist.isFile())
                page.action(R.string.soundtrack_restore_race, null,
                        () -> confirm(store, RACE, ORIGINAL, 0, R.string.soundtrack_restore_race));
            if (songs.isEmpty()) {
                page.info(context.getText(R.string.soundtrack_no_tracks));
                return;
            }
            page.action(R.string.soundtrack_clear_race, null,
                    () -> confirm(store, RACE, SILENCE, 0, R.string.soundtrack_clear_race));
            Map<String, Song> files = store.available();
            for (Track track : songs) {
                CharSequence title = label(context, track, files.get(fileKey(track.file())));
                String row = track.artist().isEmpty() ? title.toString()
                        : context.getString(R.string.settings_row, title, track.artist());
                page.subgroup(row, p -> raceSong(p, store, track.file()));
            }
        }

        private void describe(LauncherSettings.Page page, Track track, Song source) {
            Context context = page.context();
            String filename;
            if (source == null) {
                filename = context.getString(R.string.soundtrack_missing_file,
                        track.file().startsWith(IMPORT) ? label(context, track, null) : track.file());
            } else {
                filename = source.disc() ? context.getString(R.string.soundtrack_disc_file, source.name()) : source.name();
            }
            page.info(source == null ? filename : filename + "\n" + source.format());
        }

        private void raceSong(LauncherSettings.Page page, Store store, String file) {
            State state = open(page, store);
            if (state == null) return;
            List<Track> songs = state.group(RACE);
            int index = -1;
            for (int i = 0; i < songs.size(); i++) {
                if (songs.get(i).file().equals(file)) { index = i; break; }
            }
            if (index < 0) {
                page.info(page.context().getText(R.string.soundtrack_removed));
                return;
            }
            int selected = index;
            Track track = songs.get(selected);
            describe(page, track, store.available().get(fileKey(file)));
            page.info(page.context().getString(R.string.settings_row, page.context().getText(R.string.soundtrack_title), track.title()));
            page.info(page.context().getString(R.string.settings_row, page.context().getText(R.string.soundtrack_artist), track.artist()));
            page.action(R.string.soundtrack_edit_tags, null, () -> editTags(store, selected, track));
            if (selected > 0) page.action(R.string.soundtrack_up, null, () -> save(store, RACE, MOVE, selected, selected - 1, null));
            if (selected + 1 < songs.size()) page.action(R.string.soundtrack_down, null,
                    () -> save(store, RACE, MOVE, selected, selected + 1, null));
            page.action(R.string.soundtrack_remove, null, () -> confirm(store, RACE, REMOVE, selected, R.string.soundtrack_remove));
        }

        private void editTags(Store store, int index, Track track) {
            Activity activity = getActivity();
            if (activity == null) return;
            LinearLayout fields = new LinearLayout(activity);
            fields.setOrientation(LinearLayout.VERTICAL);
            EditText title = textEditor(activity, R.string.soundtrack_title, track.title());
            EditText artist = textEditor(activity, R.string.soundtrack_artist, track.artist());
            fields.addView(title);
            fields.addView(artist);
            new AlertDialog.Builder(activity).setTitle(R.string.soundtrack_edit_tags).setView(fields)
                    .setNegativeButton(android.R.string.cancel, null)
                    .setPositiveButton(android.R.string.ok, (d, which) -> save(store, RACE, TAGS, index, 0,
                            new String[][]{{title.getText().toString(), artist.getText().toString()}})).show();
        }

        private static EditText textEditor(Context context, int hint, String initial) {
            EditText field = new EditText(context);
            field.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_SENTENCES);
            field.setSingleLine(true);
            field.setHint(hint);
            field.setText(initial);
            return field;
        }

        private void events(LauncherSettings.Page page, Store store) {
            State state = open(page, store);
            if (state == null) return;
            Context context = page.context();
            String[] names = slotNames();
            Map<String, Song> files = store.available();
            for (int group = 0; group < GROUPS; group++) {
                if (group == RACE) continue;
                List<Track> tracks = state.group(group);
                CharSequence value;
                if (tracks.equals(store.disc.stock.group(group))) value = context.getText(R.string.soundtrack_original);
                else if (tracks.isEmpty()) value = context.getText(R.string.soundtrack_silence);
                else {
                    Track first = tracks.get(0);
                    value = label(context, first, files.get(fileKey(first.file())));
                    if (tracks.size() > 1) value = context.getString(R.string.soundtrack_slot_extra, value, tracks.size() - 1);
                }
                int slot = group;
                page.subgroup(context.getString(R.string.settings_row, names[group], value), p -> event(p, store, slot));
            }
        }

        private void event(LauncherSettings.Page page, Store store, int group) {
            State state = open(page, store);
            if (state == null) return;
            Map<String, Song> files = store.available();
            List<Track> tracks = state.group(group);
            if (tracks.isEmpty()) page.info(page.context().getText(R.string.soundtrack_silence));
            else for (Track track : tracks) describe(page, track, files.get(fileKey(track.file())));
            page.action(R.string.soundtrack_original, null, () -> save(store, group, ORIGINAL, 0, 0, null));
            page.action(R.string.soundtrack_silence, null, () -> save(store, group, SILENCE, 0, 0, null));
            page.subgroup(R.string.soundtrack_choose_existing, p -> chooseExisting(p, store, group));
            page.action(R.string.soundtrack_assign_file, null, () -> pick(store, group, false));
        }

        private void chooseExisting(LauncherSettings.Page page, Store store, int group) {
            State state = open(page, store);
            if (state == null) return;
            Context context = page.context();
            List<Track> groupTracks = state.group(group);
            Set<String> inRace = new HashSet<>();
            if (group == RACE) for (Track t : groupTracks) inRace.add(fileKey(t.file()));
            boolean any = false;
            for (Song song : store.available().values()) {
                if (inRace.contains(fileKey(song.file()))) continue;
                any = true;
                String label = song.disc() ? context.getString(R.string.soundtrack_disc_file, song.name()) : song.name();
                page.action(label, song.format(), () -> {
                    if (save(store, group, group == RACE ? ADD : ASSIGN, 0, 0, new String[][]{song.fields()}) && group != RACE)
                        toast(R.string.soundtrack_event_saved);
                });
            }
            if (!any) page.info(context.getText(R.string.soundtrack_no_existing));
        }

        private void pick(Store store, int group, boolean folder) {
            if (busy || pending != null) return;
            pending = store;
            pendingGroup = group;
            Intent picker = folder ? new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE) : new Intent(Intent.ACTION_OPEN_DOCUMENT)
                    .addCategory(Intent.CATEGORY_OPENABLE).setType("*/*").putExtra(Intent.EXTRA_ALLOW_MULTIPLE, group == RACE);
            try {
                startActivityForResult(picker, folder ? FOLDER : PICK);
            } catch (RuntimeException e) {
                pending = null;
                toast(R.string.picker_unavailable);
            }
        }

        @Override public void onActivityResult(int request, int result, Intent data) {
            super.onActivityResult(request, result, data);
            if (request != PICK && request != FOLDER) return;
            Store store = pending;
            pending = null;
            Activity activity = getActivity();
            if (result != Activity.RESULT_OK || data == null || store == null || activity == null) return;
            Context context = activity.getApplicationContext();
            int group = pendingGroup;
            busy = true;
            refresh();
            new Thread(() -> runImport(context, store, group, request, data), "gt3-soundtrack-import").start();
        }

        private void runImport(Context context, Store store, int group, int request, Intent data) {
            int added = 0, rejected = 0;
            boolean writeFailed = false;
            try {
                List<DocumentFile> documents;
                if (request == FOLDER && data.getData() != null) {
                    documents = folderSongs(context, data.getData());
                } else {
                    documents = new ArrayList<>();
                    ClipData clip = data.getClipData();
                    if (clip != null) {
                        for (int i = 0; i < clip.getItemCount(); i++) {
                            Uri uri = clip.getItemAt(i).getUri();
                            if (uri != null) documents.add(document(context, uri));
                        }
                    } else if (data.getData() != null) documents.add(document(context, data.getData()));
                }

                Set<String> chosen = new HashSet<>();
                Set<String> already = new HashSet<>();
                if (group == RACE) for (Track track : store.state().group(RACE)) already.add(track.file());
                List<String[]> songs = new ArrayList<>();
                for (DocumentFile doc : documents) {
                    if (!chosen.add(doc.key())) continue;
                    try {
                        Song song = store.importOne(context.getContentResolver(), doc);
                        if (already.add(song.file())) songs.add(song.fields());
                        if (group != RACE) break;
                    } catch (IOException | RuntimeException e) {
                        rejected++;
                    }
                }
                if (!songs.isEmpty()) {
                    try {
                        store.change(group, group == RACE ? ADD : ASSIGN, 0, 0, songs.toArray(new String[0][]));
                        added = songs.size();
                    } catch (IOException e) {
                        writeFailed = true;
                    }
                }
            } catch (IOException | RuntimeException e) {
                rejected++;
            }
            final int imported = added, failures = rejected;
            final boolean failedSave = writeFailed;
            main.post(() -> {
                busy = false;
                refresh();
                Activity activity = getActivity();
                if (activity == null) return;
                String message;
                if (failedSave) message = activity.getString(R.string.soundtrack_save_failed);
                else if (imported == 0) message = activity.getString(failures == 0 && group == RACE
                        ? R.string.soundtrack_no_new_songs : R.string.soundtrack_import_failed);
                else if (group != RACE) message = activity.getString(R.string.soundtrack_event_saved);
                else if (failures != 0) message = activity.getString(R.string.soundtrack_import_partial, imported, failures);
                else message = activity.getResources().getQuantityString(R.plurals.soundtrack_imported, imported, imported);
                Toast.makeText(activity, message, Toast.LENGTH_LONG).show();
            });
        }
    }
}
