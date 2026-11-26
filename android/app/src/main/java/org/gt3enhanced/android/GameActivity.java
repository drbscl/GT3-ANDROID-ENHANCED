package org.gt3enhanced.android;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.res.AssetManager;
import android.graphics.Color;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.os.Process;
import android.os.SystemClock;
import android.view.Choreographer;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.Display;
import android.view.Gravity;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.TextView;

import java.io.IOException;
import java.util.Objects;
import java.util.concurrent.Executor;
import java.util.concurrent.Executors;

/** The original game runs in the private :game process, not in the launcher. */
public final class GameActivity extends Activity implements SurfaceHolder.Callback {
    private static final Executor BOOT = Executors.newSingleThreadExecutor();

    static {
        System.loadLibrary("gt3_android_game_session");
    }

    private static native String startGame(int fd, String filesDir, AssetManager assets, String localeTag);
    private static native void setGameSurface(Surface surface, float refreshHz);
    private static native void setDisplayClock(float refreshHz, long frameTimeNanos);
    private static native int preferredRefreshRate();
    private static native boolean addPlayTime(long seconds);
    private static native void setPad(int buttons, int sticks, int leftTrigger, int rightTrigger, boolean active);
    private static native boolean stopWhenSaveIdle();
    private static native String[] overlayText();
    private static native boolean debugKey(int code, boolean down);

    private GameInput input;
    private boolean bootRequested;
    private boolean resumed;
    private boolean booted;
    private long playTimeAt;
    private long unrecordedPlayTime;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final TextView[] panels = new TextView[5];
    private final String[] shown = new String[panels.length];
    private final Choreographer.FrameCallback displayClock = this::sampleDisplayClock;

    private void sampleDisplayClock(long frameTimeNanos) {
        Display display = getWindow().getDecorView().getDisplay();
        if (display != null) setDisplayClock(display.getRefreshRate(), frameTimeNanos);
        Choreographer.getInstance().postFrameCallbackDelayed(displayClock, 1000);
        if (playTimeAt != 0 && SystemClock.uptimeMillis() - playTimeAt >= 60_000)
            recordPlayTime(false);
    }

    private void recordPlayTime(boolean stop) {
        if (playTimeAt == 0) return;
        long now = SystemClock.uptimeMillis();
        unrecordedPlayTime += now - playTimeAt;
        playTimeAt = stop ? 0 : now;
        long seconds = unrecordedPlayTime / 1000;
        if (seconds > 0 && addPlayTime(seconds))
            unrecordedPlayTime -= seconds * 1000;
    }

    private final Runnable updatePanels = new Runnable() {
        @Override public void run() {
            String[] next = overlayText();
            for (int i = 0; next != null && i < panels.length; ++i) {
                if (!Objects.equals(next[i], shown[i])) {
                    shown[i] = next[i];
                    panels[i].setText(next[i]);
                    panels[i].setVisibility(next[i] == null ? View.GONE : View.VISIBLE);
                }
            }
            ui.postDelayed(this, 150);
        }
    };

    @Override
    public void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        getWindow().setBackgroundDrawableResource(android.R.color.black);
        FrameLayout root = new FrameLayout(this);
        SurfaceView view = new SurfaceView(this);
        root.addView(view, new FrameLayout.LayoutParams(-1, -1));
        addPanels(root);
        input = new GameInput(root, view, GameActivity::setPad);
        setContentView(root);
        view.getHolder().addCallback(this);
        hideBars();
    }

    private void addPanels(FrameLayout root) {
        int[] gravity = {Gravity.TOP | Gravity.CENTER_HORIZONTAL, Gravity.BOTTOM | Gravity.LEFT,
                Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL, Gravity.TOP | Gravity.RIGHT, Gravity.TOP | Gravity.LEFT};
        int padding = Math.round(8 * getResources().getDisplayMetrics().density);
        for (int i = 0; i < panels.length; ++i) {
            TextView panel = new TextView(this);
            panel.setTextColor(Color.WHITE);
            panel.setBackgroundColor(0xc01a1e26);
            panel.setPadding(padding, padding, padding, padding);
            panel.setVisibility(View.GONE);
            FrameLayout.LayoutParams params = new FrameLayout.LayoutParams(-2, -2, gravity[i]);
            params.setMargins(padding, padding, padding, padding);
            root.addView(panel, params);
            panels[i] = panel;
        }
    }

    private void hideBars() {
        if (android.os.Build.VERSION.SDK_INT >= 30) {
            WindowInsetsController controller = getWindow().getInsetsController();
            if (controller != null) {
                controller.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                controller.hide(WindowInsets.Type.systemBars());
            }
        } else {
            getWindow().getDecorView().setSystemUiVisibility(
                    android.view.View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                    | android.view.View.SYSTEM_UI_FLAG_FULLSCREEN
                    | android.view.View.SYSTEM_UI_FLAG_HIDE_NAVIGATION);
        }
    }

    @Override
    public void onWindowFocusChanged(boolean focused) {
        super.onWindowFocusChanged(focused);
        if (focused) hideBars();
        else if (input != null) input.reset();
    }

    @Override
    protected void onResume() {
        super.onResume();
        resumed = true;
        if (booted) playTimeAt = SystemClock.uptimeMillis();
        input.listen();
        ui.post(updatePanels);
        Choreographer.getInstance().postFrameCallback(displayClock);
    }

    @Override
    protected void onPause() {
        resumed = false;
        recordPlayTime(true);
        input.unlisten();
        ui.removeCallbacks(updatePanels);
        Choreographer.getInstance().removeFrameCallback(displayClock);
        setDisplayClock(0f, 0L);
        super.onPause();
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (event.getAction() != KeyEvent.ACTION_MULTIPLE
                && debugKey(event.getKeyCode(), event.getAction() == KeyEvent.ACTION_DOWN)) return true;
        return (input != null && input.key(event)) || super.dispatchKeyEvent(event);
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent event) {
        return (input != null && input.motion(event)) || super.dispatchGenericMotionEvent(event);
    }

    @Override
    public void surfaceCreated(SurfaceHolder holder) {}

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int w, int h) {
        Display display = getWindow().getDecorView().getDisplay();
        setGameSurface(holder.getSurface(), display != null ? display.getRefreshRate() : 60f);
        if (bootRequested || w <= 0 || h <= 0) return;
        bootRequested = true;
        Uri iso = getIntent().getData();
        if (iso == null) {
            bootError(getString(R.string.no_iso));
            return;
        }
        String files = getFilesDir().getAbsolutePath();
        BOOT.execute(() -> {
            String error;
            try (ParcelFileDescriptor fd = getContentResolver().openFileDescriptor(iso, "r")) {
                error = fd == null ? getString(R.string.document_unavailable)
                        : startGame(fd.getFd(), files, getApplication().getAssets(),
                                    LauncherInterfaceLocale.systemLanguageTag());
            } catch (IOException | SecurityException e) {
                error = getString(R.string.document_unavailable);
            }
            if (error != null) {
                String message = error;
                runOnUiThread(() -> bootError(message));
            } else {
                int hz = preferredRefreshRate();
                runOnUiThread(() -> {
                    if (isFinishing() || isDestroyed()) return;
                    booted = true;
                    if (resumed) playTimeAt = SystemClock.uptimeMillis();
                    if (hz > 0) requestDisplayRate(hz);
                });
            }
        });
    }

    private void requestDisplayRate(int hz) {
        if (isFinishing() || isDestroyed()) return;
        int modeId = GameDisplayModes.modeAtRate(getWindow().getDecorView().getDisplay(), hz);
        if (modeId != 0) {
            WindowManager.LayoutParams attrs = getWindow().getAttributes();
            attrs.preferredDisplayModeId = modeId;
            getWindow().setAttributes(attrs);
        }
    }

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        input.reset();
        setGameSurface(null, 0f);
    }

    private void bootError(String error) {
        if (isFinishing() || isDestroyed()) return;
        new AlertDialog.Builder(this)
                .setTitle(R.string.game_start_error)
                .setMessage(error)
                .setPositiveButton(android.R.string.ok, (dialog, which) -> finish())
                .setOnCancelListener(dialog -> finish())
                .show();
    }

    @Override
    public void onBackPressed() {
        if (!stopWhenSaveIdle()) {
            android.widget.Toast.makeText(this, R.string.game_save_busy, android.widget.Toast.LENGTH_SHORT).show();
            return;
        }
        recordPlayTime(true);
        finish();
        // The original scheduler runs for the lifetime of the game process.
        Process.killProcess(Process.myPid());
    }
}
