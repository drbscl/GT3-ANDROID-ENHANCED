package org.gt3enhanced.android;

import android.app.Activity;
import android.app.AlertDialog;
import android.net.Uri;
import android.view.KeyEvent;
import android.widget.ArrayAdapter;
import android.widget.ListView;
import android.widget.Toast;

import java.util.ArrayList;
import java.util.Set;
import java.util.function.Consumer;

final class DiscLibraryDialog extends AlertDialog {
    // Country indices shared with native language.h, not a guess based on the filename.
    private static final int[] LANGUAGE_LABELS = {
            R.string.language_ja, R.string.language_us, R.string.language_uk, R.string.language_fr,
            R.string.language_de, R.string.language_it, R.string.language_es
    };

    private static final class Row {
        final CharSequence label;
        final Runnable action;

        Row(CharSequence label, Runnable action) {
            this.label = label;
            this.action = action;
        }
    }

    private final DiscLibrary library;
    private final Consumer<Uri> select;
    private final Consumer<Uri> pick;
    private final Consumer<Uri> removed;
    private final ListView list;
    private ArrayList<Row> rows;
    private Runnable back;
    private Uri current;
    private int initialPosition;

    DiscLibraryDialog(Activity activity, DiscLibrary library, Uri current, Consumer<Uri> select,
                      Consumer<Uri> pick, Consumer<Uri> removed) {
        super(activity);
        this.library = library;
        this.current = current;
        this.select = select;
        this.pick = pick;
        this.removed = removed;
        list = new ListView(getContext());
        setView(list);
        list.setOnItemClickListener((parent, view, position, id) -> rows.get(position).action.run());
        showLibrary(current);
    }

    @Override
    protected void onStart() {
        super.onStart();
        focusInitialRow();
    }

    private void showLibrary(Uri focus) {
        ArrayList<Row> items = new ArrayList<>();
        items.add(row(R.string.disc_library_add, () -> pick(null)));
        Set<Uri> grants = library.readGrants();
        int position = 0;
        for (DiscLibrary.Entry entry : library.entries()) {
            if (entry.uri.equals(focus)) position = items.size();
            items.add(new Row(entryLabel(entry, grants.contains(entry.uri)), () -> showEntry(entry)));
        }
        items.add(row(R.string.disc_library_close, this::dismiss));
        render(getContext().getText(R.string.disc_library_title), items, position, null);
    }

    private CharSequence entryLabel(DiscLibrary.Entry entry, boolean granted) {
        CharSequence label = entry.label(getContext());
        int status = !granted || entry.unavailable ? R.string.disc_library_unavailable
                : entry.uri.equals(current) ? R.string.disc_library_current : 0;
        if (status != 0) {
            label = getContext().getString(R.string.disc_library_row, label, getContext().getText(status));
        }
        if (entry.language >= 0 && entry.language < LANGUAGE_LABELS.length) {
            String language = getContext().getString(R.string.disc_library_language,
                    getContext().getText(LANGUAGE_LABELS[entry.language]));
            label = getContext().getString(R.string.disc_library_row, label, language);
        }
        return label;
    }

    private void showEntry(DiscLibrary.Entry entry) {
        ArrayList<Row> items = new ArrayList<>();
        if (library.readGrants().contains(entry.uri)) {
            int label = entry.unavailable ? R.string.disc_library_retry : R.string.disc_library_select;
            items.add(row(label, () -> {
                dismiss();
                select.accept(entry.uri);
            }));
        }
        items.add(row(R.string.disc_library_relink, () -> pick(entry.uri)));
        items.add(row(R.string.disc_library_remove, () -> confirmRemove(entry)));
        Runnable libraryBack = () -> showLibrary(entry.uri);
        items.add(row(R.string.disc_library_back, libraryBack));
        render(entry.label(getContext()), items, 0, libraryBack);
    }

    private void confirmRemove(DiscLibrary.Entry entry) {
        ArrayList<Row> items = new ArrayList<>();
        Runnable keep = () -> showEntry(entry);
        items.add(row(R.string.disc_library_keep, keep));
        items.add(row(R.string.disc_library_remove, () -> {
            if (!library.remove(entry.uri)) {
                Toast.makeText(getContext(), R.string.disc_library_save_error, Toast.LENGTH_LONG).show();
                return;
            }
            if (entry.uri.equals(current)) current = null;
            showLibrary(current);
            removed.accept(entry.uri);
        }));
        render(getContext().getString(R.string.disc_library_remove_prompt, entry.label(getContext())),
                items, 0, keep);
    }

    private void pick(Uri replaced) {
        dismiss();
        pick.accept(replaced);
    }

    private Row row(int label, Runnable action) {
        return new Row(getContext().getText(label), action);
    }

    private void render(CharSequence title, ArrayList<Row> items, int position, Runnable goBack) {
        rows = items;
        initialPosition = position;
        back = goBack;
        setTitle(title);
        ArrayList<CharSequence> labels = new ArrayList<>(items.size());
        for (Row item : items) labels.add(item.label);
        list.setAdapter(new ArrayAdapter<>(getContext(), android.R.layout.simple_list_item_1, labels));
        if (isShowing()) focusInitialRow();
    }

    private void focusInitialRow() {
        if (list.isInTouchMode()) return;
        list.requestFocus();
        list.setSelection(initialPosition);
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        switch (event.getKeyCode()) {
            case KeyEvent.KEYCODE_BUTTON_A:
                if (event.getAction() == KeyEvent.ACTION_UP && !event.isCanceled()) {
                    int position = list.getSelectedItemPosition();
                    if (position < 0) position = initialPosition;
                    rows.get(position).action.run();
                }
                return true;
            case KeyEvent.KEYCODE_BUTTON_B:
                if (event.getAction() == KeyEvent.ACTION_UP && !event.isCanceled()) onBackPressed();
                return true;
            default:
                return super.dispatchKeyEvent(event);
        }
    }

    @Override
    public void onBackPressed() {
        if (back != null) back.run();
        else super.onBackPressed();
    }
}
