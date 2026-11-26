package org.gt3enhanced.android;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.Fragment;
import android.app.FragmentManager;
import android.content.ActivityNotFoundException;
import android.content.Context;
import android.content.Intent;
import android.graphics.Bitmap;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.text.InputType;
import android.util.Log;
import android.view.View;
import android.widget.EditText;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.Executor;
import java.util.concurrent.Executors;

public final class SaveCards {
    private static final String TAG = "SaveCards";
    private static final Executor IO = Executors.newSingleThreadExecutor();
    private static final Handler MAIN = new Handler(Looper.getMainLooper());
    private static final int[] SLOT_TITLES = {R.string.save_card_slot_one, R.string.save_card_slot_two};

    private String active;

    static void install(LauncherSettings settings) {
        SaveCards provider = new SaveCards();
        settings.addCategory(R.string.save_cards_title, provider::renderSlots);
    }

    private SaveCards() {}

    private void renderSlots(LauncherSettings.Page page) {
        Activity activity = activity(page);
        try {
            access(activity, store -> {
                List<String> cards = store.cards();
                CharSequence[] choices = new CharSequence[cards.size() + 1];
                choices[0] = activity.getText(R.string.save_card_absent);
                for (int i = 0; i < cards.size(); i++) choices[i + 1] = cards.get(i);
                for (int slot = 0; slot < SLOT_TITLES.length; slot++) {
                    int selectedSlot = slot;
                    int choice = cards.indexOf(store.slot(slot)) + 1;
                    page.choice(SLOT_TITLES[slot], choice, choices, value -> change(page, next -> {
                        next.assign(selectedSlot, value == 0 ? "" : cards.get(value - 1));
                        return null;
                    }));
                }
                page.info(activity.getText(R.string.save_cards_next_boot));
                page.action(R.string.save_card_create, null, () -> nameDialog(page, null));
                if (!cards.isEmpty()) page.subgroup(R.string.save_cards_manage, this::renderCard);
                return null;
            });
        } catch (IOException e) {
            unavailable(page, e);
        }
    }

    private void renderCard(LauncherSettings.Page page) {
        Activity activity = activity(page);
        try {
            access(activity, store -> {
                List<String> cards = store.cards();
                if (cards.isEmpty()) {
                    active = null;
                    page.info(activity.getText(R.string.save_cards_empty));
                    page.action(R.string.save_card_create, null, () -> nameDialog(page, null));
                    return null;
                }
                if (!cards.contains(active)) active = cards.get(0);
                String card = active;
                SaveCardStore.Catalog catalog = store.catalog(card);
                page.choice(R.string.save_card_selection, cards.indexOf(card), cards.toArray(new CharSequence[0]),
                        value -> active = cards.get(value));
                int free = (int) Math.max(0, SaveCardStore.CAPACITY - catalog.clusters);
                page.info(activity.getString(R.string.save_card_space, SaveCardDetails.number(free),
                        SaveCardDetails.number(SaveCardStore.CAPACITY)));
                page.action(R.string.save_card_create, null, () -> nameDialog(page, null));
                page.action(R.string.save_card_rename, null, () -> nameDialog(page, card));
                page.action(R.string.save_card_clear, null, () -> confirm(activity, R.string.save_card_clear,
                        R.string.save_card_clear_prompt, card, () -> run(page, next -> next.clear(card))));
                page.action(R.string.save_card_delete, null, () -> confirm(activity, R.string.save_card_delete,
                        R.string.save_card_delete_prompt, card, () -> run(page, next -> next.deleteCard(card))));
                page.action(R.string.save_import, null, () -> pick(page, card, null));
                if (catalog.saves.isEmpty()) {
                    page.info(activity.getText(R.string.save_card_empty));
                } else {
                    page.info(activity.getText(R.string.save_card_saves));
                    for (SaveCardDetails save : catalog.saves) {
                        page.action(save.title, save.summary(activity), () -> showSave(page, card, save));
                    }
                }
                return null;
            });
        } catch (IOException e) {
            unavailable(page, e);
        }
    }

    private void nameDialog(LauncherSettings.Page page, String original) {
        Activity activity = activity(page);
        EditText input = new EditText(activity);
        input.setSingleLine();
        input.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_SENTENCES
                | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        input.setHint(R.string.save_card_name);
        if (original != null) {
            input.setText(original);
            input.selectAll();
        }
        int margin = dp(activity, 24);
        LinearLayout body = new LinearLayout(activity);
        body.setPadding(margin, 0, margin, 0);
        body.addView(input, new LinearLayout.LayoutParams(-1, -2));
        AlertDialog dialog = new AlertDialog.Builder(activity)
                .setTitle(original == null ? R.string.save_card_create : R.string.save_card_rename)
                .setView(body)
                .setPositiveButton(original == null ? R.string.save_card_create_button : R.string.save_card_rename_button, null)
                .setNegativeButton(android.R.string.cancel, null)
                .create();
        dialog.setOnShowListener(ignored -> dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(view -> {
            String name = input.getText().toString();
            try {
                access(activity, store -> {
                    if (original == null) store.create(name);
                    else store.renameCard(original, name);
                    return null;
                });
                active = name;
                dialog.dismiss();
                page.refresh();
            } catch (IOException e) {
                input.setError(message(activity, e));
            }
        }));
        dialog.show();
    }

    private static void showSave(LauncherSettings.Page page, String card, SaveCardDetails save) {
        Activity activity = activity(page);
        LinearLayout body = new LinearLayout(activity);
        body.setOrientation(LinearLayout.VERTICAL);
        int pad = dp(activity, 24);
        body.setPadding(pad, dp(activity, 12), pad, dp(activity, 12));
        ImageView icon = new ImageView(activity);
        icon.setVisibility(View.GONE);
        icon.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
        body.addView(icon, new LinearLayout.LayoutParams(-1, dp(activity, 96)));
        TextView details = new TextView(activity);
        details.setTextAppearance(android.R.style.TextAppearance_Material_Body1);
        details.setText(save.description(activity));
        body.addView(details);
        ScrollView scroll = new ScrollView(activity);
        scroll.addView(body);
        AlertDialog dialog = new AlertDialog.Builder(activity)
                .setTitle(save.title)
                .setView(scroll)
                .setPositiveButton(R.string.save_copy_button, (d, button) -> copy(page, card, save.folder))
                .setNeutralButton(R.string.save_export_button, (d, button) -> pick(page, card, save.folder))
                .setNegativeButton(R.string.save_delete_button, (d, button) -> confirm(activity, R.string.save_delete,
                        R.string.save_delete_prompt, save.title, () -> run(page, store -> store.deleteSave(card, save.folder))))
                .show();
        if (!save.iconFile().isEmpty()) {
            Context context = activity.getApplicationContext();
            IO.execute(() -> {
                try {
                    byte[] model = access(context, store -> store.icon(card, save));
                    Bitmap bitmap = SaveCardIcon.render(model, save.iconSystem);
                    if (bitmap != null) MAIN.post(() -> {
                        if (!dialog.isShowing()) return;
                        icon.setImageBitmap(bitmap);
                        icon.setVisibility(View.VISIBLE);
                    });
                } catch (IOException e) {
                    Log.w(TAG, "Could not read save icon", e);
                }
            });
        }
    }

    private static void copy(LauncherSettings.Page page, String source, String save) {
        Activity activity = activity(page);
        try {
            List<String> choices = new ArrayList<>(access(activity, SaveCardStore::cards));
            choices.remove(source);
            if (choices.isEmpty()) {
                new AlertDialog.Builder(activity).setMessage(R.string.save_copy_no_target)
                        .setPositiveButton(android.R.string.ok, null).show();
                return;
            }
            new AlertDialog.Builder(activity).setTitle(R.string.save_copy_target)
                    .setItems(choices.toArray(new CharSequence[0]), (dialog, which) ->
                            run(page, store -> store.copySave(source, save, choices.get(which))))
                    .setNegativeButton(android.R.string.cancel, null).show();
        } catch (IOException e) {
            error(activity, e);
        }
    }

    private static void confirm(Activity activity, int title, int text, String name, Runnable accepted) {
        new AlertDialog.Builder(activity).setTitle(title).setMessage(activity.getString(text, name))
                .setNegativeButton(android.R.string.cancel, null)
                .setPositiveButton(title, (dialog, which) -> accepted.run()).show();
    }

    private static Activity activity(LauncherSettings.Page page) { return (Activity) page.context(); }

    private static <T> T access(Context context, SaveCardStore.Operation<T> operation) throws IOException {
        return SaveCardStore.access(context.getFilesDir(), operation);
    }

    private static void change(LauncherSettings.Page page, SaveCardStore.Operation<Void> operation) {
        Activity activity = activity(page);
        try {
            access(activity, operation);
        } catch (IOException e) {
            error(activity, e);
        }
    }

    private interface Mutation { void run(SaveCardStore store) throws IOException; }

    private static void run(LauncherSettings.Page page, Mutation change) {
        Context app = activity(page).getApplicationContext();
        IO.execute(() -> {
            try {
                access(app, store -> {
                    change.run(store);
                    return null;
                });
                MAIN.post(page::refresh);
            } catch (IOException e) {
                MAIN.post(() -> {
                    error(app, e);
                    page.refresh();
                });
            }
        });
    }

    private static void unavailable(LauncherSettings.Page page, IOException reason) {
        Activity activity = activity(page);
        page.info(message(activity, reason));
        page.action(R.string.save_cards_refresh, null, page::refresh);
    }

    private static String message(Context context, Exception reason) {
        if (reason instanceof SaveCardStore.Failure failure) return context.getString(failure.message, failure.args);
        Log.w(TAG, "Save card operation failed", reason);
        return context.getString(R.string.save_cards_error);
    }

    private static void error(Context context, Exception reason) {
        Toast.makeText(context, message(context, reason), Toast.LENGTH_LONG).show();
    }

    private static int dp(Context context, int value) {
        return Math.round(value * context.getResources().getDisplayMetrics().density);
    }

    private static void pick(LauncherSettings.Page page, String card, String save) {
        Activity activity = activity(page);
        FragmentManager manager = activity.getFragmentManager();
        TransferFragment fragment = (TransferFragment) manager.findFragmentByTag(TAG);
        if (fragment == null) {
            fragment = new TransferFragment();
            manager.beginTransaction().add(fragment, TAG).commitNow();
        }
        fragment.pick(card, save, page::refresh);
    }

    /** Owns SAF results across launcher recreation without a manifest component or activity result forwarding. */
    public static final class TransferFragment extends Fragment {
        private static final int IMPORT = 1, EXPORT = 2;
        private String targetCard, targetSave;
        private boolean transferring;
        private Runnable changed;

        @Override public void onCreate(Bundle state) {
            super.onCreate(state);
            setRetainInstance(true);
            if (state != null) {
                targetCard = state.getString("card");
                targetSave = state.getString("save");
            }
        }

        @Override public void onSaveInstanceState(Bundle state) {
            super.onSaveInstanceState(state);
            state.putString("card", targetCard);
            state.putString("save", targetSave);
        }

        @Override public void onDetach() {
            changed = null;
            super.onDetach();
        }

        void pick(String card, String save, Runnable change) {
            if (targetCard != null || transferring) {
                Toast.makeText(getActivity(), R.string.save_cards_busy, Toast.LENGTH_SHORT).show();
                return;
            }
            targetCard = card;
            targetSave = save;
            changed = change;
            Intent intent = new Intent(save == null ? Intent.ACTION_OPEN_DOCUMENT : Intent.ACTION_CREATE_DOCUMENT)
                    .addCategory(Intent.CATEGORY_OPENABLE)
                    .setType(save == null ? "*/*" : "application/zip");
            if (save != null) intent.putExtra(Intent.EXTRA_TITLE, save + ".zip");
            try {
                startActivityForResult(intent, save == null ? IMPORT : EXPORT);
            } catch (ActivityNotFoundException e) {
                Toast.makeText(getActivity(), R.string.picker_unavailable, Toast.LENGTH_LONG).show();
                reset();
            }
        }

        @Override public void onActivityResult(int request, int result, Intent data) {
            super.onActivityResult(request, result, data);
            if (request != IMPORT && request != EXPORT) return;
            String card = targetCard, save = targetSave;
            Uri uri = data == null ? null : data.getData();
            Activity activity = getActivity();
            if (result != Activity.RESULT_OK || uri == null || card == null || activity == null
                    || (request == EXPORT && save == null)) {
                reset();
                return;
            }
            targetCard = null;
            targetSave = null;
            transferring = true;
            Context context = activity.getApplicationContext();
            IO.execute(() -> {
                try {
                    transfer(context, uri, card, save);
                    MAIN.post(() -> finishTransfer(context, null));
                } catch (IOException | SecurityException e) {
                    MAIN.post(() -> finishTransfer(context, e));
                }
            });
        }

        private void finishTransfer(Context context, Exception error) {
            if (error == null) Toast.makeText(context, R.string.save_transfer_done, Toast.LENGTH_SHORT).show();
            else SaveCards.error(context, error);
            Runnable refresh = changed;
            reset();
            if (refresh != null) refresh.run();
        }

        private void reset() {
            targetCard = null;
            targetSave = null;
            transferring = false;
            changed = null;
        }
    }

    private static void transfer(Context context, Uri uri, String card, String save) throws IOException {
        File archive = File.createTempFile("save-card-", ".zip", context.getCacheDir());
        try {
            if (save == null) {
                try (InputStream in = context.getContentResolver().openInputStream(uri)) {
                    if (in == null) throw new IOException("ZIP document could not be opened");
                    SaveCardStore.spool(in, archive);
                }
                access(context, store -> {
                    store.importSave(card, archive);
                    return null;
                });
            } else {
                access(context, store -> {
                    store.exportSave(card, save, archive);
                    return null;
                });
                try (InputStream in = new FileInputStream(archive);
                     OutputStream out = context.getContentResolver().openOutputStream(uri, "wt")) {
                    if (out == null) throw new IOException("ZIP document could not be opened");
                    byte[] buffer = new byte[8192];
                    for (int n; (n = in.read(buffer)) != -1; ) out.write(buffer, 0, n);
                }
            }
        } finally {
            if (!archive.delete()) Log.w(TAG, "Could not remove temporary save archive");
        }
    }
}
