package org.gt3enhanced.android;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.res.ColorStateList;
import android.database.Cursor;
import android.graphics.Color;
import android.graphics.Insets;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.WindowInsets;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.IOException;
import java.io.InputStream;
import java.util.concurrent.Executor;
import java.util.concurrent.Executors;

public final class LauncherActivity extends Activity {
    private static final int PICK_ISO = 1;
    private static final String ISO_URI = "iso_uri";
    // Native mounts are process-wide. Serialize probes across Activity recreation.
    private static final Executor DISC_IO = Executors.newSingleThreadExecutor();
    private static final int MUTED = 0xffc5cbd7;

    static {
        System.loadLibrary("gt3_android_launcher");
    }

    private static native int indexDisc(int fd) throws IOException;

    private SharedPreferences preferences;
    private Button choose;
    private TextView discName;
    private TextView status;
    private Uri pending;

    @Override
    public void onCreate(Bundle state) {
        super.onCreate(state);
        preferences = getSharedPreferences("launcher", MODE_PRIVATE);
        setContentView(createLauncher());
        String saved = state == null ? null : state.getString(ISO_URI);
        if (saved == null) {
            saved = preferences.getString(ISO_URI, null);
        }
        if (saved != null) {
            checkDisc(Uri.parse(saved));
        } else {
            status.setText(R.string.no_iso);
        }
    }

    @Override
    protected void onSaveInstanceState(Bundle outState) {
        if (pending != null) {
            outState.putString(ISO_URI, pending.toString());
        }
        super.onSaveInstanceState(outState);
    }

    private View createLauncher() {
        boolean compact = getResources().getConfiguration().screenHeightDp < 400;
        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(0xff131720);
        ImageView art = new ImageView(this);
        art.setScaleType(ImageView.ScaleType.CENTER_CROP);
        try (InputStream image = getAssets().open("launcher_bg.png")) {
            art.setImageDrawable(Drawable.createFromStream(image, null));
        } catch (IOException e) {
            throw new IllegalStateException("The packaged launcher artwork is missing", e);
        }
        root.addView(art, new FrameLayout.LayoutParams(-1, -1));
        View scrim = new View(this);
        scrim.setBackgroundColor(0xd5161922);
        root.addView(scrim, new FrameLayout.LayoutParams(-1, -1));

        ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        root.addView(scroll, new FrameLayout.LayoutParams(-1, -1));
        scroll.setOnApplyWindowInsetsListener((view, insets) -> {
            if (Build.VERSION.SDK_INT >= 30) {
                Insets safe = insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
                view.setPadding(safe.left, safe.top, safe.right, safe.bottom);
            } else {
                view.setPadding(insets.getSystemWindowInsetLeft(), insets.getSystemWindowInsetTop(),
                        insets.getSystemWindowInsetRight(), insets.getSystemWindowInsetBottom());
            }
            return insets;
        });
        LinearLayout body = new LinearLayout(this);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setGravity(Gravity.CENTER_VERTICAL | Gravity.CENTER_HORIZONTAL);
        int verticalPadding = dp(compact ? 6 : 24);
        body.setPadding(dp(24), verticalPadding, dp(24), verticalPadding);
        scroll.addView(body, new ScrollView.LayoutParams(-1, -2));

        LinearLayout content = new LinearLayout(this);
        content.setOrientation(LinearLayout.VERTICAL);
        body.addView(content, new LinearLayout.LayoutParams(-1, -2));
        body.addOnLayoutChangeListener((view, left, top, right, bottom, oldLeft, oldTop, oldRight, oldBottom) -> {
            int width = Math.min(dp(560), right - left - body.getPaddingLeft() - body.getPaddingRight());
            if (width > 0 && content.getLayoutParams().width != width) {
                content.getLayoutParams().width = width;
                content.requestLayout();
            }
        });
        content.addView(text(R.string.launcher_title, compact ? 30 : 38, Color.WHITE, true));
        content.addView(text(R.string.launcher_subtitle, 18, MUTED, false));

        LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        int cardPadding = dp(compact ? 8 : 16);
        card.setPadding(dp(20), cardPadding, dp(20), cardPadding);
        card.setBackgroundColor(0xf0262b37);
        LinearLayout.LayoutParams cardParams = new LinearLayout.LayoutParams(-1, -2);
        cardParams.topMargin = dp(compact ? 8 : 24);
        content.addView(card, cardParams);
        card.addView(text(R.string.disc_title, 21, Color.WHITE, true));
        discName = text(0, 17, Color.WHITE, false);
        discName.setVisibility(View.GONE);
        card.addView(discName);
        status = text(0, 16, MUTED, false);
        status.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        status.setPadding(0, dp(8), 0, dp(8));
        card.addView(status);
        choose = new Button(this);
        choose.setText(R.string.choose_iso);
        choose.setTextColor(Color.WHITE);
        choose.setMinHeight(dp(56));
        choose.setFocusable(true);
        choose.setBackgroundTintList(new ColorStateList(new int[][] {
                {-android.R.attr.state_enabled}, {android.R.attr.state_focused}, {}
        }, new int[] {0xff4b5262, 0xffb8263d, 0xff565f74}));
        choose.setOnClickListener(v -> pickIso());
        card.addView(choose, new LinearLayout.LayoutParams(-1, -2));

        TextView availability = text(R.string.runtime_unavailable, 15, MUTED, false);
        availability.setPadding(0, dp(compact ? 6 : 12), 0, 0);
        content.addView(availability);
        return root;
    }

    private TextView text(int label, int sp, int color, boolean bold) {
        TextView view = new TextView(this);
        if (label != 0) {
            view.setText(label);
        }
        view.setTextSize(sp);
        view.setTextColor(color);
        if (bold) {
            view.setTypeface(Typeface.DEFAULT, Typeface.BOLD);
        }
        return view;
    }

    private int dp(int value) {
        return Math.round(value * getResources().getDisplayMetrics().density);
    }

    private void pickIso() {
        Intent pick = new Intent(Intent.ACTION_OPEN_DOCUMENT)
                .setType("*/*")  // ISO MIME types differ between document providers.
                .addCategory(Intent.CATEGORY_OPENABLE)
                .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
        try {
            startActivityForResult(pick, PICK_ISO);
        } catch (ActivityNotFoundException e) {
            status.setText(R.string.picker_unavailable);
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode != PICK_ISO || resultCode != RESULT_OK || data == null || data.getData() == null) {
            return;
        }
        Uri uri = data.getData();
        try {
            getContentResolver().takePersistableUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION);
        } catch (SecurityException e) {
            status.setText(R.string.document_unavailable);
            return;
        }
        checkDisc(uri);
    }

    private void checkDisc(Uri uri) {
        pending = uri;
        choose.setEnabled(false);
        discName.setVisibility(View.GONE);
        status.setText(R.string.reading_iso);
        DISC_IO.execute(() -> {
            String name = null;
            String result;
            boolean indexed = false;
            try {
                name = displayName(uri);
                try (ParcelFileDescriptor descriptor = getContentResolver().openFileDescriptor(uri, "r")) {
                    if (descriptor == null) {
                        throw new IOException(getString(R.string.document_unavailable));
                    }
                    result = getString(R.string.disc_ready, indexDisc(descriptor.getFd()));
                }
                indexed = true;
            } catch (IOException e) {
                result = getString(R.string.disc_error, e.getMessage());
            } catch (SecurityException | IllegalArgumentException e) {
                result = getString(R.string.document_unavailable);
            }
            String label = name;
            String message = result;
            boolean success = indexed;
            runOnUiThread(() -> finishDiscCheck(uri, label, message, success));
        });
    }

    private String displayName(Uri uri) {
        try (Cursor cursor = getContentResolver().query(uri, new String[] {OpenableColumns.DISPLAY_NAME},
                null, null, null)) {
            return cursor != null && cursor.moveToFirst() ? cursor.getString(0) : null;
        }
    }

    private void finishDiscCheck(Uri uri, String name, String message, boolean success) {
        if (isDestroyed()) {
            return;
        }
        pending = null;
        if (name != null && !name.isEmpty()) {
            discName.setText(name);
            discName.setVisibility(View.VISIBLE);
        }
        status.setText(message);
        choose.setEnabled(true);
        if (!choose.isInTouchMode()) {
            choose.requestFocus();
        }
        String previous = preferences.getString(ISO_URI, null);
        if (success) {
            preferences.edit().putString(ISO_URI, uri.toString()).apply();
            if (previous != null && !previous.equals(uri.toString())) {
                releaseReadPermission(Uri.parse(previous));
            }
        } else if (!uri.toString().equals(previous)) {
            releaseReadPermission(uri);
        }
    }

    private void releaseReadPermission(Uri uri) {
        try {
            getContentResolver().releasePersistableUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION);
        } catch (SecurityException ignored) {
            // The provider may have revoked the grant while the document was selected.
        }
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (event.getKeyCode() == KeyEvent.KEYCODE_BUTTON_A && choose.isEnabled()) {
            if (event.getAction() == KeyEvent.ACTION_UP && !event.isCanceled()) {
                choose.performClick();
            }
            return true;
        }
        return super.dispatchKeyEvent(event);
    }
}
