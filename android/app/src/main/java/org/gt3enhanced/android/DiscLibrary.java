package org.gt3enhanced.android;

import android.app.Activity;
import android.app.Dialog;
import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.UriPermission;
import android.database.Cursor;
import android.net.Uri;
import android.provider.OpenableColumns;
import android.util.Log;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.HashSet;
import java.util.Set;
import java.util.function.Consumer;

/** Owns the launcher's SAF disc entries and their persisted read grants. */
final class DiscLibrary {
    private static final String TAG = "DiscLibrary";
    private static final String ENTRIES = "disc_library_v1";
    private static final String LEGACY_URI = "iso_uri";
    private static final int READ = Intent.FLAG_GRANT_READ_URI_PERMISSION;
    private static final int UNKNOWN_LANGUAGE = -1;

    static final class Entry {
        final Uri uri;
        final String name;
        final int language;
        final boolean unavailable;
        final boolean ownsGrant;

        Entry(Uri uri, String name, int language, boolean unavailable, boolean ownsGrant) {
            this.uri = uri;
            this.name = name;
            this.language = language;
            this.unavailable = unavailable;
            this.ownsGrant = ownsGrant;
        }

        String label(Context context) {
            if (name != null && !name.isEmpty()) return name;
            String segment = uri.getLastPathSegment();
            if (segment != null) {
                int boundary = Math.max(segment.lastIndexOf('/'), segment.lastIndexOf(':'));
                if (boundary + 1 < segment.length()) return segment.substring(boundary + 1);
            }
            return context.getString(R.string.disc_library_unnamed);
        }
    }

    private final SharedPreferences preferences;
    private final ContentResolver resolver;

    DiscLibrary(Context context) {
        preferences = context.getSharedPreferences("launcher", Context.MODE_PRIVATE);
        resolver = context.getContentResolver();
        if (preferences.contains(LEGACY_URI)) save(entries());
    }

    Uri mostRecent() {
        ArrayList<Entry> saved = entries();
        return saved.isEmpty() ? null : saved.get(0).uri;
    }

    Dialog show(Activity activity, Uri current, Consumer<Uri> select, Consumer<Uri> pick,
                Consumer<Uri> removed) {
        DiscLibraryDialog dialog = new DiscLibraryDialog(activity, this, current, select, pick, removed);
        dialog.show();
        return dialog;
    }

    // Metadata is optional: a provider can supply a usable descriptor without a display name.
    String displayName(Uri uri) {
        try (Cursor cursor = resolver.query(uri, new String[] {OpenableColumns.DISPLAY_NAME},
                null, null, null)) {
            if (cursor != null && cursor.moveToFirst()) {
                int column = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME);
                if (column >= 0) return cursor.getString(column);
            }
        } catch (RuntimeException e) {
            Log.d(TAG, "Could not read the document display name", e);
        }
        return null;
    }

    boolean recordVerified(Uri uri, String name, int discLanguage) {
        ArrayList<Entry> saved = entries();
        Entry previous = find(saved, uri);
        if (previous == null || !readGrants().contains(uri)) return false;
        saved.remove(previous);
        saved.add(0, verified(uri, name, discLanguage, previous, previous.ownsGrant));
        return save(saved);
    }

    /** Call after the picker URI passed native indexing using its temporary read grant. */
    boolean recordPicked(Uri uri, String name, int discLanguage, Uri replaced) {
        if (!ContentResolver.SCHEME_CONTENT.equals(uri.getScheme())) return false;
        ArrayList<Entry> saved = entries();
        Entry previous = find(saved, uri);
        Entry old = uri.equals(replaced) ? null : find(saved, replaced);
        boolean acquired = !readGrants().contains(uri);
        if (acquired) {
            try {
                resolver.takePersistableUriPermission(uri, READ);
            } catch (SecurityException | IllegalArgumentException e) {
                Log.w(TAG, "Could not persist a disc read grant", e);
                return false;
            }
        }
        if (old != null) saved.remove(old);
        if (previous != null) saved.remove(previous);
        saved.add(0, verified(uri, name, discLanguage, previous,
                acquired || (previous != null && previous.ownsGrant)));
        if (!save(saved)) {
            if (acquired && (previous == null || !previous.ownsGrant)) releaseReadPermission(uri);
            return false;
        }
        if (old != null && old.ownsGrant) releaseReadPermission(old.uri);
        return true;
    }

    void markUnavailable(Uri uri) {
        ArrayList<Entry> saved = entries();
        Entry entry = find(saved, uri);
        if (entry != null && !entry.unavailable) {
            saved.set(saved.indexOf(entry), new Entry(uri, entry.name, entry.language, true, entry.ownsGrant));
            save(saved);
        }
    }

    boolean remove(Uri uri) {
        ArrayList<Entry> saved = entries();
        Entry entry = find(saved, uri);
        if (entry == null) return true;
        saved.remove(entry);
        if (!save(saved)) return false;
        if (entry.ownsGrant) releaseReadPermission(uri);
        return true;
    }

    Set<Uri> readGrants() {
        Set<Uri> granted = new HashSet<>();
        for (UriPermission permission : resolver.getPersistedUriPermissions()) {
            if (permission.isReadPermission()) granted.add(permission.getUri());
        }
        return granted;
    }

    ArrayList<Entry> entries() {
        ArrayList<Entry> saved = new ArrayList<>();
        String json = preferences.getString(ENTRIES, null);
        if (json != null) {
            try {
                JSONArray rows = new JSONArray(json);
                for (int i = 0; i < rows.length(); i++) {
                    JSONObject row = rows.optJSONObject(i);
                    if (row == null) continue;
                    Uri uri = documentUri(row.optString("uri", null));
                    if (uri == null || find(saved, uri) != null) continue;
                    String name = row.isNull("name") ? null : row.optString("name", null);
                    saved.add(new Entry(uri, name, row.optInt("language", UNKNOWN_LANGUAGE),
                            row.optBoolean("unavailable"), row.optBoolean("ownsGrant")));
                }
            } catch (JSONException e) {
                Log.w(TAG, "Could not read the disc library", e);
            }
        }
        Uri legacy = documentUri(preferences.getString(LEGACY_URI, null));
        if (legacy != null && find(saved, legacy) == null) {
            // The old launcher retained this read grant and wrote the key only after indexing.
            saved.add(new Entry(legacy, null, UNKNOWN_LANGUAGE, false, true));
        }
        return saved;
    }

    private boolean save(ArrayList<Entry> entries) {
        JSONArray rows = new JSONArray();
        try {
            for (Entry entry : entries) {
                rows.put(new JSONObject().put("uri", entry.uri.toString()).put("name", entry.name)
                        .put("language", entry.language).put("unavailable", entry.unavailable)
                        .put("ownsGrant", entry.ownsGrant));
            }
        } catch (JSONException e) {
            Log.e(TAG, "Could not serialize the disc library", e);
            return false;
        }
        String json = rows.toString();
        String previous = preferences.getString(ENTRIES, null);
        String legacy = preferences.getString(LEGACY_URI, null);
        if (json.equals(previous) && legacy == null) return true;
        // Commit before releasing any referenced grants so a process death cannot undo the removal.
        if (preferences.edit().putString(ENTRIES, json).remove(LEGACY_URI).commit()) return true;
        // A failed commit still changes SharedPreferences' in-memory values.
        preferences.edit().putString(ENTRIES, previous).putString(LEGACY_URI, legacy).apply();
        Log.e(TAG, "Could not save the disc library");
        return false;
    }

    private void releaseReadPermission(Uri uri) {
        try {
            resolver.releasePersistableUriPermission(uri, READ);
        } catch (SecurityException | IllegalArgumentException ignored) {
            // Access may already have expired or been revoked by the provider.
        }
    }

    private static Entry verified(Uri uri, String name, int language, Entry previous, boolean ownsGrant) {
        if ((name == null || name.isEmpty()) && previous != null) name = previous.name;
        return new Entry(uri, name, language, false, ownsGrant);
    }

    private static Entry find(ArrayList<Entry> entries, Uri uri) {
        for (Entry entry : entries) {
            if (entry.uri.equals(uri)) return entry;
        }
        return null;
    }

    private static Uri documentUri(String value) {
        if (value == null) return null;
        Uri uri = Uri.parse(value);
        return ContentResolver.SCHEME_CONTENT.equals(uri.getScheme()) ? uri : null;
    }
}
