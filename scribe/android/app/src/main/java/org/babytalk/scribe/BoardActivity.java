package org.babytalk.scribe;

import android.app.Activity;
import android.content.Context;
import android.net.nsd.NsdManager;
import android.net.nsd.NsdServiceInfo;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.text.InputType;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.TextView;

import org.json.JSONArray;
import org.json.JSONObject;

import java.util.Locale;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * The ESP32 board: find it on the network, see what it is doing, set its clock, copy its
 * transcripts to the phone, watch its lines live.
 */
public class BoardActivity extends Activity {
    private static final String SERVICE = "_babytalk-scribe._tcp";

    private final Handler h = new Handler(Looper.getMainLooper());
    private final ExecutorService io = Executors.newSingleThreadExecutor();
    private EditText host, token, setting;
    private TextView status, result, live;
    private LinearLayout found;
    private CheckBox audio, liveOn;
    private NsdManager nsd;
    private NsdManager.DiscoveryListener discovery;
    private long liveSeq;
    private String boardName = "board";

    private final Runnable livePoll = new Runnable() {
        @Override
        public void run() {
            if (!liveOn.isChecked()) return;
            Board b = board();
            io.execute(() -> {
                try {
                    JSONObject j = b.live(liveSeq);
                    JSONArray a = j.getJSONArray("lines");
                    StringBuilder sb = new StringBuilder();
                    for (int i = 0; i < a.length(); i++) sb.append(a.getJSONObject(i).getString("line")).append('\n');
                    liveSeq = j.getLong("seq");
                    h.post(() -> live.append(sb));
                } catch (Exception e) {
                    h.post(() -> result.setText("Live: " + e.getMessage()));
                }
            });
            h.postDelayed(this, 3000);
        }
    };

    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        LinearLayout col = Ui.column(this);
        Ui.text(this, col, "The BabyTalk Scribe board answers on your Wi-Fi, or on its own network "
                + "\"<name>-scribe\" (password: its api_token) at 192.168.4.1. The api_token is in "
                + "scribe.cfg on the board's SD card, and on its serial console at boot.", 14);
        found = new LinearLayout(this);
        found.setOrientation(LinearLayout.VERTICAL);
        col.addView(found);
        host = field(col, "Address (e.g. 192.168.1.23 or scribe.local)", Prefs.boardHost(this), false);
        token = field(col, "api_token", Prefs.boardToken(this), true);

        LinearLayout r1 = Ui.row(this);
        Ui.button(this, r1, "Status", v -> run("status", this::showStatus));
        Ui.button(this, r1, "Set clock", v -> run("clock", () -> {
            board().setTime();
            return "Clock set to the phone's, time zone " + java.util.TimeZone.getDefault().getID() + " ("
                    + PosixTz.current(android.os.Build.VERSION.SDK_INT) + ")";
        }));
        col.addView(r1);
        LinearLayout r2 = Ui.row(this);
        Ui.button(this, r2, "Copy transcripts", v -> run("sync", () -> {
            Board bd = board();
            JSONObject s = bd.status();
            boardName = s.optString("device", "board");
            return bd.sync(Prefs.board(this, boardName), audio.isChecked()) + " → Transcripts, \"Board: "
                    + Prefs.safe(boardName) + "\"";
        }));
        col.addView(r2);
        audio = new CheckBox(this);
        audio.setText("Also copy recordings (if the board keeps audio)");
        col.addView(audio);
        result = Ui.text(this, col, "", 14);
        status = Ui.mono(this, col, "");

        Ui.heading(this, col, "Change a setting");
        setting = field(col, "key = value  (e.g. keep_audio = 1, tz = UTC0)", "", false);
        LinearLayout r3 = Ui.row(this);
        Ui.button(this, r3, "Send", v -> {
            String line = setting.getText().toString();
            run("config", () -> "Board: " + board().config(line));
        });
        Ui.button(this, r3, "Restart board", v -> run("restart", () -> {
            board().restart();
            return "Restarting";
        }));
        col.addView(r3);

        Ui.heading(this, col, "Live");
        liveOn = new CheckBox(this);
        liveOn.setText("Show the board's lines as it writes them");
        liveOn.setOnCheckedChangeListener((v, on) -> {
            h.removeCallbacks(livePoll);
            if (on) {
                live.setText("");
                liveSeq = 0;
                h.post(livePoll);
            }
        });
        col.addView(liveOn);
        live = Ui.mono(this, col, "");
        Ui.page(this, col);
    }

    private EditText field(LinearLayout col, String hint, String value, boolean secret) {
        EditText e = new EditText(this);
        e.setHint(hint);
        e.setText(value);
        e.setSingleLine(true);
        e.setInputType(InputType.TYPE_CLASS_TEXT | (secret ? InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD : 0)
                | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        col.addView(e);
        return e;
    }

    private Board board() {
        Prefs.sp(this).edit().putString("board_host", host.getText().toString().trim())
                .putString("board_token", token.getText().toString().trim()).apply();
        return new Board(host.getText().toString(), token.getText().toString());
    }

    interface Job {
        String call() throws Exception;
    }

    private void run(String what, Job job) {
        if (host.getText().toString().trim().isEmpty()) {
            result.setText("Enter the board's address (or pick it from the list above)");
            return;
        }
        board();
        result.setText("…");
        io.execute(() -> {
            String msg;
            try {
                msg = job.call();
            } catch (Exception e) {
                msg = what + " failed: " + e.getMessage();
            }
            String m = msg;
            h.post(() -> result.setText(m));
        });
    }

    private String showStatus() throws Exception {
        JSONObject s = board().status();
        boardName = s.optString("device", "board");
        JSONObject sd = s.optJSONObject("sd");
        String text = String.format(Locale.US,
                "%s (BabyTalk Scribe %s)\n%s, clock %s\nmodel %s\nSD card %s\n%d lines, %d without words, %d skipped, %d queued\nroom %.0f dB%s\nlast: %s",
                boardName, s.optString("version"),
                s.optBoolean("listening") ? "listening" : "NOT listening",
                s.optBoolean("clock_ok") ? "set (" + s.optString("tz") + ")" : "NOT set: press Set clock",
                s.optString("model"),
                sd != null && sd.optBoolean("ok") ? sd.optLong("free_mb") + " MB free of " + sd.optLong("total_mb") : "missing",
                s.optInt("lines"), s.optInt("empty"), s.optInt("skipped"), s.optInt("queued"),
                s.optDouble("floor_db"), s.optBoolean("in_speech") ? ", speech now" : "",
                s.optString("last_line"));
        h.post(() -> status.setText(text));
        return "Connected";
    }

    // ---------------------------------------------------------------- finding boards (mDNS)

    @Override
    protected void onResume() {
        super.onResume();
        nsd = (NsdManager) getSystemService(Context.NSD_SERVICE);
        discovery = new NsdManager.DiscoveryListener() {
            @Override public void onDiscoveryStarted(String t) { }
            @Override public void onDiscoveryStopped(String t) { }
            @Override public void onStartDiscoveryFailed(String t, int e) { }
            @Override public void onStopDiscoveryFailed(String t, int e) { }
            @Override public void onServiceLost(NsdServiceInfo i) { }

            @Override
            @SuppressWarnings("deprecation")
            public void onServiceFound(NsdServiceInfo info) {
                nsd.resolveService(info, new NsdManager.ResolveListener() {
                    @Override public void onResolveFailed(NsdServiceInfo i, int e) { }

                    @Override
                    public void onServiceResolved(NsdServiceInfo i) {
                        if (i.getHost() == null) return;
                        String addr = i.getHost().getHostAddress() + (i.getPort() != 80 ? ":" + i.getPort() : "");
                        h.post(() -> addFound(i.getServiceName(), addr));
                    }
                });
            }
        };
        try {
            nsd.discoverServices(SERVICE, NsdManager.PROTOCOL_DNS_SD, discovery);
        } catch (Exception ignored) {
            discovery = null;
        }
        if (liveOn.isChecked()) h.post(livePoll);
    }

    private void addFound(String name, String addr) {
        for (int i = 0; i < found.getChildCount(); i++) {
            if (addr.equals(found.getChildAt(i).getTag())) return;
        }
        Button b = Ui.button(this, found, "Found: " + name + " at " + addr, v -> host.setText(addr));
        b.setTag(addr);
    }

    @Override
    protected void onPause() {
        super.onPause();
        h.removeCallbacks(livePoll);
        if (discovery != null) {
            try {
                nsd.stopServiceDiscovery(discovery);
            } catch (Exception ignored) {
            }
            discovery = null;
        }
    }

    @Override
    protected void onDestroy() {
        io.shutdownNow();
        super.onDestroy();
    }
}
