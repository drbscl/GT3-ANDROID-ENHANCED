package org.gt3enhanced.android;

import android.os.Build;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import android.system.StructStat;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.channels.FileLock;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Comparator;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.locks.ReentrantLock;
import java.util.zip.CRC32;
import java.util.zip.CheckedInputStream;
import java.util.zip.ZipEntry;
import java.util.zip.ZipException;
import java.util.zip.ZipFile;
import java.util.zip.ZipOutputStream;

final class SaveCardStore {
    // Shared with android/native/memcard.cpp. Existing cards keep their original paths.
    static final int CAPACITY = 8000;
    private static final int MAX_CARD_NAME = 64;
    private static final int MAX_SAVE_NAME = 31;
    private static final int MAX_DEPTH = 32;
    private static final int MAX_ENTRIES = CAPACITY * 2;
    private static final long MAX_BYTES = CAPACITY * 1024L;
    private static final long MAX_ARCHIVE = 16 * 1024 * 1024L;
    private static final String[] LEGACY = {"memcard1", "memcard2"};
    private static final String[] ATTRIBUTES = {"user.gt3.mc_attr", "user.gt3.mc_create"};
    private static final int[] ATTRIBUTE_LENGTHS = {2, 8};
    private static final int ZIP_EXTRA_ID = 0x3347; // "G3", two fixed-size PS2 attributes with a presence mask.
    private static final ReentrantLock LOCAL_LOCK = new ReentrantLock();

    static final class Failure extends IOException {
        final int message;
        final Object[] args;

        Failure(int message, Object... args) {
            this.message = message;
            this.args = args;
        }
    }

    interface Operation<T> { T run(SaveCardStore store) throws IOException; }

    static <T> T access(File files, Operation<T> operation) throws IOException {
        if (!LOCAL_LOCK.tryLock()) throw new Failure(R.string.save_cards_busy);
        try {
            File lock = new File(files, "save-cards.lock");
            StructStat status = status(lock);
            if (status != null && !OsConstants.S_ISREG(status.st_mode)) throw inaccessible(lock);
            try (RandomAccessFile handle = new RandomAccessFile(lock, "rw");
                 FileLock guard = handle.getChannel().tryLock()) {
                if (guard == null) throw new Failure(R.string.save_cards_busy);
                return operation.run(new SaveCardStore(files));
            }
        } finally {
            LOCAL_LOCK.unlock();
        }
    }

    static final class Catalog {
        final List<SaveCardDetails> saves = new ArrayList<>();
        long clusters;
    }

    private static final class Space {
        long clusters;
        long modified;
    }

    private final File files;
    private final File cards;
    private final File config;
    private String[] slots;

    private SaveCardStore(File files) throws IOException {
        this.files = files;
        cards = new File(files, "save-cards");
        config = new File(files, "save-card-slots");
        mkdirIfAbsent(cards);
        StructStat configStatus = status(config);
        if (configStatus == null) {
            for (String name : LEGACY) mkdirIfAbsent(cardPath(name));
            writeSlots(LEGACY.clone());
        } else {
            if (!OsConstants.S_ISREG(configStatus.st_mode) || configStatus.st_size > 2 * (MAX_CARD_NAME + 1)) {
                throw inaccessible(config);
            }
            String text = StandardCharsets.UTF_8.newDecoder().decode(ByteBuffer.wrap(read(config, 131))).toString();
            String[] lines = text.split("\n", -1);
            if (lines.length != 3 || !lines[2].isEmpty()) throw inaccessible(config);
            slots = Arrays.copyOf(lines, 2);
            for (String name : slots) if (!name.isEmpty() && !validCardName(name)) throw inaccessible(config);
        }
    }

    List<String> cards() throws IOException {
        List<String> names = new ArrayList<>();
        for (String legacy : LEGACY) if (isDirectory(cardPath(legacy))) names.add(legacy);
        for (File card : children(cards)) {
            String name = card.getName();
            if (!isLegacy(name) && validCardName(name) && isDirectory(card)) names.add(name);
        }
        names.sort(String.CASE_INSENSITIVE_ORDER.thenComparing(Comparator.naturalOrder()));
        return names;
    }

    String slot(int index) throws IOException {
        String name = slots[index];
        return !name.isEmpty() && isDirectory(cardPath(name)) ? name : "";
    }

    void assign(int index, String name) throws IOException {
        if (!name.isEmpty()) requireCard(name);
        String[] updated = slots.clone();
        updated[index] = name;
        writeSlots(updated);
    }

    void create(String name) throws IOException {
        validateCardName(name);
        File target = cardPath(name);
        if (status(target) != null) throw new Failure(R.string.save_card_exists, name);
        mkdir(target);
    }

    void renameCard(String name, String newName) throws IOException {
        File source = requireCard(name);
        validateCardName(newName);
        if (name.equals(newName)) return;
        File target = cardPath(newName);
        if (status(target) != null) throw new Failure(R.string.save_card_exists, newName);
        move(source, target);
        try {
            updateAssignments(name, newName);
        } catch (IOException e) {
            restore(target, source, e);
            throw e;
        }
    }

    void clear(String name) throws IOException {
        // Keep the existing assignment. Move the whole card aside before creating a blank one.
        File card = requireCard(name);
        File work = workDirectory();
        File old = new File(work, "card");
        try {
            move(card, old);
        } catch (IOException e) {
            removeAfterFailure(work, e);
            throw e;
        }
        try {
            mkdir(card);
        } catch (IOException e) {
            if (restore(old, card, e)) removeAfterFailure(work, e);
            throw e;
        }
        removeTree(work, 0);
    }

    void deleteCard(String name) throws IOException {
        File card = requireCard(name);
        File work = workDirectory();
        File old = new File(work, "card");
        try {
            move(card, old);
        } catch (IOException e) {
            removeAfterFailure(work, e);
            throw e;
        }
        try {
            updateAssignments(name, "");
        } catch (IOException e) {
            if (restore(old, card, e)) removeAfterFailure(work, e);
            throw e;
        }
        removeTree(work, 0);
    }

    Catalog catalog(String name) throws IOException {
        File card = requireCard(name);
        Catalog result = new Catalog();
        File[] entries = children(card);
        result.clusters = (entries.length + 3L) / 2;
        for (File item : entries) {
            StructStat stat = status(item);
            if (stat == null) continue;
            if (OsConstants.S_ISDIR(stat.st_mode)) {
                Space info = space(item, 1);
                result.clusters += info.clusters;
                if (validSaveName(item.getName())) {
                    byte[] icon = readPrefix(new File(item, "icon.sys"), 0x3c4);
                    byte[] thumbnail = readPrefix(new File(item, "thumbnail"), 0x61);
                    result.saves.add(new SaveCardDetails(item.getName(), info.clusters, info.modified, icon, thumbnail));
                }
            } else if (OsConstants.S_ISREG(stat.st_mode)) {
                result.clusters += fileClusters(stat.st_size);
            }
        }
        result.saves.sort(Comparator.comparingInt((SaveCardDetails save) -> save.kind)
                .thenComparing(Comparator.comparingLong((SaveCardDetails save) -> save.modified).reversed())
                .thenComparing(save -> save.folder));
        return result;
    }

    byte[] icon(String card, SaveCardDetails save) throws IOException {
        String name = save.iconFile();
        if (!validSaveName(name)) return new byte[0];
        return readPrefix(new File(requireSave(card, save.folder), name), 512 * 1024);
    }

    void copySave(String source, String name, String destination) throws IOException {
        File from = requireSave(source, name);
        File card = requireCard(destination);
        requireUnusedSaveName(card, name);
        requireSpace(card, space(from, 1).clusters);
        File work = workDirectory();
        try {
            File save = new File(work, name);
            copyTree(from, save, new byte[8192], 1);
            move(save, new File(card, name));
        } catch (IOException e) {
            removeAfterFailure(work, e);
            throw e;
        }
        removeTree(work, 0);
    }

    void deleteSave(String card, String name) throws IOException {
        File work = workDirectory();
        try {
            move(requireSave(card, name), new File(work, "save"));
        } catch (IOException e) {
            removeAfterFailure(work, e);
            throw e;
        }
        removeTree(work, 0);
    }

    static void spool(InputStream input, File archive) throws IOException {
        try (OutputStream out = new FileOutputStream(archive)) {
            transfer(input, out, new byte[8192], MAX_ARCHIVE);
        }
    }

    void importSave(String cardName, File archive) throws IOException {
        File card = requireCard(cardName);
        File work = workDirectory();
        try {
            File unpacked = new File(work, "save");
            mkdir(unpacked);
            File save = unzip(unpacked, archive, new byte[8192]);
            requireUnusedSaveName(card, save.getName());
            requireSpace(card, space(save, 1).clusters);
            move(save, new File(card, save.getName()));
        } catch (IOException e) {
            removeAfterFailure(work, e);
            throw e;
        }
        removeTree(work, 0);
    }

    void exportSave(String card, String name, File archive) throws IOException {
        File save = requireSave(card, name);
        if (space(save, 1).clusters >= CAPACITY) throw new Failure(R.string.save_archive_limit);
        try (ZipOutputStream zip = new ZipOutputStream(new FileOutputStream(archive))) {
            zipTree(zip, save, name, new byte[8192], 1);
        }
        if (archive.length() > MAX_ARCHIVE) throw new Failure(R.string.save_archive_limit);
    }

    static boolean validCardName(String name) {
        return name != null && !name.isEmpty() && name.charAt(0) != '.' && !name.endsWith(".")
                && !name.endsWith(" ") && validComponent(name, "*?\"<>|", MAX_CARD_NAME);
    }

    private static boolean validSaveName(String name) {
        return name != null && !name.equals(".") && !name.equals("..") && validComponent(name, "", MAX_SAVE_NAME);
    }

    private static boolean validComponent(String name, String extraForbidden, int limit) {
        if (name.isEmpty() || name.length() > limit || !StandardCharsets.UTF_8.newEncoder().canEncode(name)
                || name.getBytes(StandardCharsets.UTF_8).length > limit) return false;
        for (int i = 0; i < name.length(); i++) {
            char c = name.charAt(i);
            if (c < 32 || c == 127 || c == '/' || c == '\\' || c == ':' || extraForbidden.indexOf(c) >= 0) return false;
        }
        return true;
    }

    private static void validateCardName(String name) throws IOException {
        if (!validCardName(name)) throw new Failure(R.string.save_card_invalid_name);
    }

    private static boolean isLegacy(String name) { return name.equals(LEGACY[0]) || name.equals(LEGACY[1]); }

    private File cardPath(String name) { return new File(isLegacy(name) ? files : cards, name); }

    private File requireCard(String name) throws IOException {
        validateCardName(name);
        File card = cardPath(name);
        if (!isDirectory(card)) throw new Failure(R.string.save_card_missing, name);
        return card;
    }

    private File requireSave(String card, String name) throws IOException {
        if (!validSaveName(name)) throw new Failure(R.string.save_missing, name);
        File save = new File(requireCard(card), name);
        if (!isDirectory(save)) throw new Failure(R.string.save_missing, name);
        return save;
    }

    private void updateAssignments(String name, String replacement) throws IOException {
        String[] updated = slots.clone();
        for (int i = 0; i < updated.length; i++) if (updated[i].equals(name)) updated[i] = replacement;
        if (!Arrays.equals(updated, slots)) writeSlots(updated);
    }

    private void writeSlots(String[] updated) throws IOException {
        File temporary = File.createTempFile(".save-card-slots-", ".tmp", files);
        try {
            try (FileOutputStream out = new FileOutputStream(temporary)) {
                out.write((updated[0] + "\n" + updated[1] + "\n").getBytes(StandardCharsets.UTF_8));
                out.getFD().sync();
            }
            move(temporary, config);
            slots = updated;
        } catch (IOException e) {
            removeAfterFailure(temporary, e);
            throw e;
        }
    }

    private File workDirectory() throws IOException {
        File marker = File.createTempFile(".work-", ".tmp", cards);
        remove(marker);
        mkdir(marker);
        return marker;
    }

    private static void requireSpace(File card, long added) throws IOException {
        // Root gains one entry; its directory cluster count rounds up in pairs.
        long rootGrowth = children(card).length % 2 == 0 ? 1 : 0;
        if (space(card, 0).clusters + added + rootGrowth > CAPACITY) {
            throw new Failure(R.string.save_card_full, card.getName());
        }
    }

    private static String fold(String name) {
        StringBuilder result = new StringBuilder(name.length());
        for (int i = 0; i < name.length(); i++) {
            char c = name.charAt(i);
            result.append(c >= 'A' && c <= 'Z' ? (char) (c + 'a' - 'A') : c);
        }
        return result.toString();
    }

    private static void requireUnusedSaveName(File card, String name) throws IOException {
        String key = fold(name);
        for (File existing : children(card)) {
            if (fold(existing.getName()).equals(key)) throw new Failure(R.string.save_exists, name, card.getName());
        }
    }

    private static StructStat status(File file) throws IOException {
        try {
            return Os.lstat(file.getPath());
        } catch (ErrnoException e) {
            if (e.errno == OsConstants.ENOENT) return null;
            throw new IOException(e);
        }
    }

    private static boolean isDirectory(File file) throws IOException {
        StructStat st = status(file);
        return st != null && OsConstants.S_ISDIR(st.st_mode);
    }

    private static File[] children(File dir) throws IOException {
        if (!isDirectory(dir)) throw inaccessible(dir);
        File[] files = dir.listFiles();
        if (files == null) throw inaccessible(dir);
        return files;
    }

    private static IOException inaccessible(File file) { return new IOException(file.getName()); }

    private static void mkdirIfAbsent(File dir) throws IOException {
        if (!isDirectory(dir)) mkdir(dir);
    }

    private static void mkdir(File dir) throws IOException {
        if (!dir.mkdir()) throw inaccessible(dir);
    }

    private static void remove(File file) throws IOException {
        if (!file.delete()) throw inaccessible(file);
    }

    private static void move(File from, File to) throws IOException {
        try {
            Os.rename(from.getPath(), to.getPath());
        } catch (ErrnoException e) {
            throw new IOException(e);
        }
    }

    private static boolean restore(File from, File to, IOException original) {
        try {
            move(from, to);
            return true;
        } catch (IOException failure) {
            original.addSuppressed(failure);
            return false;
        }
    }

    private static void removeAfterFailure(File file, IOException original) {
        try {
            removeTree(file, 0);
        } catch (IOException failure) {
            original.addSuppressed(failure);
        }
    }

    private static void removeTree(File file, int depth) throws IOException {
        if (depth > MAX_DEPTH + 3) throw new Failure(R.string.save_archive_limit);
        StructStat st = status(file);
        if (st == null) return;
        if (OsConstants.S_ISDIR(st.st_mode)) for (File child : children(file)) removeTree(child, depth + 1);
        remove(file);
    }

    private static long fileClusters(long bytes) { return bytes / 1024 + (bytes % 1024 == 0 ? 0 : 1); }

    private static Space space(File dir, int depth) throws IOException {
        if (depth > MAX_DEPTH) throw new Failure(R.string.save_archive_limit);
        StructStat root = status(dir);
        if (root == null || !OsConstants.S_ISDIR(root.st_mode)) throw inaccessible(dir);
        File[] entries = children(dir);
        Space result = new Space();
        result.clusters = (entries.length + 3L) / 2;
        result.modified = root.st_mtime * 1000L;
        for (File item : entries) {
            StructStat st = status(item);
            if (st == null) continue;
            if (OsConstants.S_ISDIR(st.st_mode)) {
                Space nested = space(item, depth + 1);
                result.clusters += nested.clusters;
                result.modified = Math.max(result.modified, nested.modified);
            } else if (OsConstants.S_ISREG(st.st_mode)) {
                result.clusters += fileClusters(st.st_size);
                result.modified = Math.max(result.modified, st.st_mtime * 1000L);
            }
        }
        return result;
    }

    private static byte[] read(File file, int limit) throws IOException {
        try (InputStream input = new FileInputStream(file)) {
            byte[] contents = new byte[limit];
            int count = 0;
            while (count < limit) {
                int n = input.read(contents, count, limit - count);
                if (n < 0) break;
                count += n;
            }
            return count == limit ? contents : Arrays.copyOf(contents, count);
        }
    }

    private static byte[] readPrefix(File file, int limit) throws IOException {
        StructStat st = status(file);
        if (st == null || !OsConstants.S_ISREG(st.st_mode) || st.st_size <= 0) return new byte[0];
        return read(file, (int) Math.min(limit, st.st_size));
    }

    private static long transfer(InputStream from, OutputStream to, byte[] buffer, long limit) throws IOException {
        long used = 0;
        for (int n; (n = from.read(buffer)) != -1; ) {
            used += n;
            if (used > limit) throw new Failure(R.string.save_archive_limit);
            to.write(buffer, 0, n);
        }
        return used;
    }

    private static void copyTree(File from, File to, byte[] buffer, int depth) throws IOException {
        if (depth > MAX_DEPTH) throw new Failure(R.string.save_archive_limit);
        StructStat st = status(from);
        if (st == null) throw inaccessible(from);
        if (OsConstants.S_ISDIR(st.st_mode)) {
            mkdir(to);
            for (File child : children(from)) {
                if (!validSaveName(child.getName())) throw inaccessible(child);
                copyTree(child, new File(to, child.getName()), buffer, depth + 1);
            }
        } else if (OsConstants.S_ISREG(st.st_mode)) {
            try (InputStream input = new FileInputStream(from); OutputStream out = new FileOutputStream(to)) {
                transfer(input, out, buffer, MAX_BYTES);
            }
        } else {
            throw inaccessible(from);
        }
        copyAttributes(to, metadata(from));
        if (!to.setLastModified(st.st_mtime * 1000L)) throw inaccessible(to);
    }

    private static byte[] metadata(File file) throws IOException {
        if (Build.VERSION.SDK_INT < 26) return null;
        byte[] extra = {(byte) ZIP_EXTRA_ID, (byte) (ZIP_EXTRA_ID >> 8), 11, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        int offset = 5;
        for (int i = 0; i < ATTRIBUTES.length; i++) {
            try {
                byte[] value = Os.getxattr(file.getPath(), ATTRIBUTES[i]);
                if (value.length == ATTRIBUTE_LENGTHS[i]) {
                    extra[4] |= 1 << i;
                    System.arraycopy(value, 0, extra, offset, value.length);
                }
            } catch (ErrnoException e) {
                if (e.errno != OsConstants.ENODATA && e.errno != OsConstants.EOPNOTSUPP) throw new IOException(e);
            }
            offset += ATTRIBUTE_LENGTHS[i];
        }
        return extra[4] == 0 ? null : extra;
    }

    private static void copyAttributes(File file, byte[] extra) throws IOException {
        if (extra == null || Build.VERSION.SDK_INT < 26) return;
        for (int pos = 0; pos + 4 <= extra.length; ) {
            int type = (extra[pos] & 255) | ((extra[pos + 1] & 255) << 8);
            int size = (extra[pos + 2] & 255) | ((extra[pos + 3] & 255) << 8);
            pos += 4;
            if (pos + size > extra.length) break;
            if (type == ZIP_EXTRA_ID && size == 11) {
                int offset = pos + 1;
                for (int i = 0; i < ATTRIBUTES.length; i++) {
                    int end = offset + ATTRIBUTE_LENGTHS[i];
                    if ((extra[pos] & (1 << i)) != 0) {
                        try {
                            Os.setxattr(file.getPath(), ATTRIBUTES[i], Arrays.copyOfRange(extra, offset, end), 0);
                        } catch (ErrnoException e) {
                            if (e.errno != OsConstants.EOPNOTSUPP) throw new IOException(e);
                        }
                    }
                    offset = end;
                }
                break;
            }
            pos += size;
        }
    }

    private static int archiveEntryCount(File file) throws IOException {
        // ZipFile indexes the central directory eagerly. Bound its record count before opening it,
        // and reject multi-disk, ZIP64 and Unix special-file records (none are needed on one card).
        try (RandomAccessFile archive = new RandomAccessFile(file, "r")) {
            long length = archive.length();
            int tailSize = (int) Math.min(length, 22 + 0xffff);
            ByteBuffer tail = ByteBuffer.allocate(tailSize).order(ByteOrder.LITTLE_ENDIAN);
            archive.seek(length - tailSize);
            archive.readFully(tail.array());
            for (int end = tailSize - 22; end >= 0; end--) {
                if (tail.getInt(end) != 0x06054b50 || end + 22 + u16(tail, end + 20) != tailSize) continue;
                int count = u16(tail, end + 10);
                long start = u32(tail, end + 16);
                long limit = length - tailSize + end;
                if (tail.getInt(end + 4) != 0 || count != u16(tail, end + 8) || count == 0
                        || start + u32(tail, end + 12) != limit) break;
                if (count > MAX_ENTRIES) throw new Failure(R.string.save_archive_limit);
                ByteBuffer header = ByteBuffer.allocate(46).order(ByteOrder.LITTLE_ENDIAN);
                long position = start;
                for (int i = 0; i < count; i++) {
                    if (position + header.capacity() > limit) throw new Failure(R.string.save_archive_invalid);
                    archive.seek(position);
                    archive.readFully(header.array());
                    if (header.getInt(0) != 0x02014b50 || u16(header, 34) != 0
                            || u32(header, 42) >= start) {
                        throw new Failure(R.string.save_archive_invalid);
                    }
                    int host = header.get(5) & 255;
                    int kind = (header.getInt(38) >>> 16) & 0170000;
                    if ((host == 3 || host == 19) && kind != 0 && kind != 0100000 && kind != 0040000) {
                        throw new Failure(R.string.save_archive_invalid);
                    }
                    position += header.capacity() + u16(header, 28) + u16(header, 30) + u16(header, 32);
                }
                if (position == limit) return count;
                break;
            }
        }
        throw new Failure(R.string.save_archive_invalid);
    }

    private static int u16(ByteBuffer buffer, int index) { return buffer.getShort(index) & 0xffff; }
    private static long u32(ByteBuffer buffer, int index) { return buffer.getInt(index) & 0xffffffffL; }

    private static File unzip(File base, File archive, byte[] buffer) throws IOException {
        // A ZIP must contain one save directory. Never extract host links, absolute paths, or dot components.
        // Validate before publishing, and bound both the expanded data and implicit directory creation.
        int expectedEntries = archiveEntryCount(archive);
        Map<String, String> paths = new HashMap<>();
        Set<String> explicit = new HashSet<>();
        Map<File, ZipEntry> directories = new HashMap<>();
        String root = null;
        long remaining = MAX_BYTES;
        try (ZipFile zip = new ZipFile(archive)) {
            if (zip.size() != expectedEntries) throw new Failure(R.string.save_archive_invalid);
            var entries = zip.entries();
            while (entries.hasMoreElements()) {
                ZipEntry item = entries.nextElement();
                String name = item.getName();
                boolean directory = item.isDirectory();
                if (directory) name = name.substring(0, name.length() - 1);
                if (name.length() > MAX_DEPTH * (MAX_SAVE_NAME + 1)) throw new Failure(R.string.save_archive_limit);
                String[] parts = name.split("/", -1);
                if (parts.length > MAX_DEPTH || (parts.length == 1 && !directory)
                        || (root != null && !root.equals(parts[0])) || !explicit.add(fold(name))) {
                    throw new Failure(R.string.save_archive_invalid);
                }
                root = parts[0];
                File target = base;
                StringBuilder path = new StringBuilder();
                for (int i = 0; i < parts.length; i++) {
                    String part = parts[i];
                    if (!validSaveName(part)) throw new Failure(R.string.save_archive_invalid);
                    path.append('/').append(part);
                    String exact = path.toString();
                    String prior = paths.putIfAbsent(fold(exact), exact);
                    if (prior != null && !prior.equals(exact)) throw new Failure(R.string.save_archive_invalid);
                    if (paths.size() > MAX_ENTRIES) throw new Failure(R.string.save_archive_limit);
                    target = new File(target, part);
                    if (i < parts.length - 1 || directory) {
                        if (!isDirectory(target)) {
                            if (status(target) != null) throw new Failure(R.string.save_archive_invalid);
                            mkdir(target);
                        }
                    }
                }
                if (directory) {
                    if (item.getSize() != 0) throw new Failure(R.string.save_archive_invalid);
                    directories.put(target, item);
                    continue;
                }
                if (status(target) != null || item.getSize() < 0) throw new Failure(R.string.save_archive_invalid);
                if (item.getSize() > remaining) throw new Failure(R.string.save_archive_limit);
                CRC32 checksum = new CRC32();
                InputStream member = zip.getInputStream(item);
                if (member == null) throw new Failure(R.string.save_archive_invalid);
                try (InputStream input = new CheckedInputStream(member, checksum);
                     OutputStream out = new FileOutputStream(target)) {
                    long written = transfer(input, out, buffer, item.getSize());
                    if (written != item.getSize() || checksum.getValue() != item.getCrc()) {
                        throw new Failure(R.string.save_archive_invalid);
                    }
                    remaining -= written;
                }
                restoreMetadata(target, item);
            }
            // Directory mtime changes when child entries are created; restore it last.
            for (Map.Entry<File, ZipEntry> dir : directories.entrySet()) restoreMetadata(dir.getKey(), dir.getValue());
        } catch (ZipException | IllegalArgumentException e) {
            throw new Failure(R.string.save_archive_invalid);
        }
        if (root == null) throw new Failure(R.string.save_archive_invalid);
        return new File(base, root);
    }

    private static void restoreMetadata(File target, ZipEntry item) throws IOException {
        copyAttributes(target, item.getExtra());
        if (item.getTime() >= 0 && !target.setLastModified(item.getTime())) throw inaccessible(target);
    }

    private static void zipTree(ZipOutputStream zip, File file, String name, byte[] buffer, int depth) throws IOException {
        if (depth > MAX_DEPTH) throw new Failure(R.string.save_archive_limit);
        StructStat st = status(file);
        if (st == null) throw inaccessible(file);
        boolean dir = OsConstants.S_ISDIR(st.st_mode);
        if (!dir && !OsConstants.S_ISREG(st.st_mode)) throw inaccessible(file);
        ZipEntry item = new ZipEntry(dir ? name + "/" : name);
        item.setTime(st.st_mtime * 1000L);
        item.setExtra(metadata(file));
        zip.putNextEntry(item);
        if (!dir) {
            try (InputStream input = new FileInputStream(file)) {
                transfer(input, zip, buffer, MAX_BYTES);
            }
        }
        zip.closeEntry();
        if (dir) for (File child : children(file)) {
            if (!validSaveName(child.getName())) throw inaccessible(child);
            zipTree(zip, child, name + "/" + child.getName(), buffer, depth + 1);
        }
    }
}
