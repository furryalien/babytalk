package org.babytalk.scribe;

import android.Manifest;
import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/** Start and stop listening; today's transcript as it grows. */
public class MainActivity extends Activity implements ScribeService.Listener {
    private static final int MAX_SHOWN = 60;

    private final Handler h = new Handler(Looper.getMainLooper());
    private Button toggle;
    private TextView status, meter, today, todayTitle;
    private ScrollView scroll;
    private final List<String> lines = new ArrayList<>();
    private String shownDay = "";

    private final Runnable tick = new Runnable() {
        @Override
        public void run() {
            showMeter();
            String d = Native.today();
            if (!d.equals(shownDay)) loadToday();  // midnight: a new file
            h.postDelayed(this, 500);
        }
    };

    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        LinearLayout col = Ui.column(this);
        Ui.text(this, col, "Listens with this phone's microphone and writes what it hears to a "
                + "text file per day, on the phone, with no network.", 14);
        toggle = Ui.button(this, col, "Start listening", v -> toggle());
        status = Ui.text(this, col, "", 14);
        meter = Ui.mono(this, col, "");
        LinearLayout nav = Ui.row(this);
        Ui.button(this, nav, "Transcripts", v -> startActivity(new Intent(this, DaysActivity.class)));
        Ui.button(this, nav, "Board", v -> startActivity(new Intent(this, BoardActivity.class)));
        Ui.button(this, nav, "Settings", v -> startActivity(new Intent(this, SettingsActivity.class)));
        col.addView(nav);
        todayTitle = Ui.heading(this, col, "Today");
        today = Ui.mono(this, col, "");
        scroll = Ui.page(this, col);
        testInput(getIntent());
    }

    @Override
    protected void onNewIntent(Intent i) {
        super.onNewIntent(i);
        testInput(i);
    }

    // debug builds: adb shell am start -n org.babytalk.scribe/.MainActivity --es test_wav <16 kHz mono WAV>
    private void testInput(Intent i) {
        String wav = BuildConfig.DEBUG && i != null ? i.getStringExtra("test_wav") : null;
        if (wav != null && !ScribeService.running()) ScribeService.startTest(this, wav);
    }

    @Override
    protected void onResume() {
        super.onResume();
        ScribeService.setListener(this);
        onState(ScribeService.running(), ScribeService.message());
        loadToday();
        h.post(tick);
    }

    @Override
    protected void onPause() {
        super.onPause();
        ScribeService.setListener(null);
        h.removeCallbacks(tick);
    }

    private void toggle() {
        if (ScribeService.running()) {
            ScribeService.stop(this);
            toggle.setEnabled(false);
            return;
        }
        List<String> need = new ArrayList<>();
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED)
            need.add(Manifest.permission.RECORD_AUDIO);
        if (Build.VERSION.SDK_INT >= 33
                && checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED)
            need.add(Manifest.permission.POST_NOTIFICATIONS);
        if (!need.isEmpty()) {
            requestPermissions(need.toArray(new String[0]), 1);
            return;
        }
        ScribeService.start(this);
        toggle.setEnabled(false);
        status.setText("Starting… (the first start copies the speech model out of the app)");
    }

    @Override
    public void onRequestPermissionsResult(int code, String[] perms, int[] res) {
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED) {
            toggle();
        } else {
            status.setText("Scribe needs the microphone to listen. Allow it in Settings > Apps > BabyTalk Scribe.");
        }
    }

    @Override
    public void onLine(String line) {
        lines.add(line);
        while (lines.size() > MAX_SHOWN) lines.remove(0);
        showLines();
    }

    @Override
    public void onState(boolean running, String message) {
        toggle.setEnabled(true);
        toggle.setText(running ? "Stop listening" : "Start listening");
        status.setText(message == null ? "" : message);
        if (!running) meter.setText("");
    }

    private void showMeter() {
        float[] s = ScribeService.stats();
        if (s == null) return;
        meter.setText(String.format(Locale.US,
                "room %4.0f dB  now %4.0f dB  %s\n%d lines  %d without words  %d queued%s",
                s[7], s[6], s[8] > 0 ? "● speech" : "",
                (int) s[1], (int) s[2], (int) s[5],
                s[10] > 0 ? String.format(Locale.US, "\nlast: %.1f s of speech in %.2f s", s[10] / 1000f, s[9] / 1000f) : ""));
    }

    private void loadToday() {
        shownDay = Native.today();
        File f = new File(Prefs.transcripts(this), shownDay + ".txt");
        todayTitle.setText("Today: " + f.getName());
        lines.clear();
        if (f.isFile()) {
            try {
                for (String l : Files.readAllLines(f.toPath(), StandardCharsets.UTF_8)) {
                    if (l.startsWith("#") || l.isEmpty()) continue;
                    lines.add(l);
                }
            } catch (Exception ignored) {
            }
        }
        while (lines.size() > MAX_SHOWN) lines.remove(0);
        showLines();
    }

    private void showLines() {
        if (lines.isEmpty()) {
            today.setText("Nothing yet today.");
            return;
        }
        StringBuilder sb = new StringBuilder();
        for (String l : lines) sb.append(l).append('\n');
        today.setText(sb);
        scroll.post(() -> scroll.fullScroll(ScrollView.FOCUS_DOWN));
    }
}
