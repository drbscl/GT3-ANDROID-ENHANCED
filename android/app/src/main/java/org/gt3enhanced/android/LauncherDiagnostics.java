package org.gt3enhanced.android;

import android.app.Activity;
import android.app.Fragment;
import android.content.ActivityNotFoundException;
import android.content.ContentResolver;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.widget.Toast;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.util.concurrent.Executor;
import java.util.concurrent.Executors;

final class LauncherDiagnostics {
    private static final String EXPORTER = "game_log_export";
    private static final String GAME_LOG = "game.log";
    private static final Executor IO = Executors.newSingleThreadExecutor();

    private LauncherDiagnostics() {}

    static void addTo(LauncherSettings settings, Activity activity) {
        settings.addCategory(R.string.diagnostics_title, page -> {
            File log = new File(activity.getFilesDir(), GAME_LOG);
            if (log.isFile()) {
                page.action(R.string.diagnostics_export, null, () -> beginExport(activity));
            } else {
                page.info(activity.getText(R.string.diagnostics_no_log));
            }
            page.info(activity.getText(R.string.diagnostics_frame_monitor));
        });
    }

    private static void beginExport(Activity activity) {
        var fragments = activity.getFragmentManager();
        Exporter exporter = (Exporter) fragments.findFragmentByTag(EXPORTER);
        if (exporter == null) {
            exporter = new Exporter();
            fragments.beginTransaction().add(exporter, EXPORTER).commitNow();
        }
        exporter.pickDestination();
    }

    public static final class Exporter extends Fragment {
        private static final int PICK_LOG_FILE = 1;

        @Override public void onCreate(Bundle state) {
            super.onCreate(state);
            setRetainInstance(true);
        }

        void pickDestination() {
            Intent intent = new Intent(Intent.ACTION_CREATE_DOCUMENT)
                    .setType("text/plain").addCategory(Intent.CATEGORY_OPENABLE)
                    .putExtra(Intent.EXTRA_TITLE, "GT3-game.log");
            try {
                startActivityForResult(intent, PICK_LOG_FILE);
            } catch (ActivityNotFoundException e) {
                Toast.makeText(getActivity(), R.string.picker_unavailable, Toast.LENGTH_SHORT).show();
            }
        }

        @Override public void onActivityResult(int request, int result, Intent data) {
            super.onActivityResult(request, result, data);
            if (request != PICK_LOG_FILE || result != Activity.RESULT_OK || data == null) return;
            Uri uri = data.getData();
            Activity activity = getActivity();
            if (uri == null || activity == null) return;
            var context = activity.getApplicationContext();
            ContentResolver resolver = context.getContentResolver();
            File source = new File(context.getFilesDir(), GAME_LOG);
            IO.execute(() -> {
                int message;
                try (var in = new FileInputStream(source); OutputStream out = resolver.openOutputStream(uri, "wt")) {
                    if (out == null) throw new IOException("Document provider did not open the destination");
                    byte[] buffer = new byte[16 * 1024];
                    for (int n; (n = in.read(buffer)) >= 0;) out.write(buffer, 0, n);
                    message = R.string.diagnostics_exported;
                } catch (IOException | SecurityException e) {
                    message = R.string.diagnostics_export_failed;
                }
                int text = message;
                new Handler(Looper.getMainLooper()).post(() -> Toast.makeText(context, text, Toast.LENGTH_SHORT).show());
            });
        }
    }
}
