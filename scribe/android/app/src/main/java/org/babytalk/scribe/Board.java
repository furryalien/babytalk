package org.babytalk.scribe;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.net.URLEncoder;
import java.nio.charset.StandardCharsets;
import java.time.Instant;
import java.time.LocalDate;
import java.time.ZoneId;
import java.time.ZoneOffset;
import java.time.zone.ZoneOffsetTransitionRule;
import java.time.zone.ZoneRules;
import java.util.List;
import java.util.Locale;

/** The board's HTTP API (scribe/firmware/main/web.c). Blocking: call off the main thread. */
final class Board {
    final String base, token;

    Board(String host, String token) {
        String h = host.trim();
        if (h.startsWith("http://")) h = h.substring(7);
        while (h.endsWith("/")) h = h.substring(0, h.length() - 1);
        this.base = "http://" + h;
        this.token = token.trim();
    }

    private HttpURLConnection conn(String path) throws IOException {
        HttpURLConnection c = (HttpURLConnection) new URL(base + path).openConnection();
        c.setConnectTimeout(5000);
        c.setReadTimeout(20000);
        c.setRequestProperty("Authorization", "Bearer " + token);
        return c;
    }

    private static byte[] readAll(InputStream in) throws IOException {
        ByteArrayOutputStream b = new ByteArrayOutputStream();
        Prefs.copy(in, b);
        return b.toByteArray();
    }

    private String get(String path) throws IOException {
        HttpURLConnection c = conn(path);
        try {
            check(c);
            try (InputStream in = c.getInputStream()) {
                return new String(readAll(in), StandardCharsets.UTF_8);
            }
        } finally {
            c.disconnect();
        }
    }

    private String post(String path, String body, String type) throws IOException {
        HttpURLConnection c = conn(path);
        try {
            c.setDoOutput(true);
            c.setRequestMethod("POST");
            c.setRequestProperty("Content-Type", type);
            byte[] b = body.getBytes(StandardCharsets.UTF_8);
            c.setFixedLengthStreamingMode(b.length);
            try (OutputStream o = c.getOutputStream()) {
                o.write(b);
            }
            check(c);
            try (InputStream in = c.getInputStream()) {
                return new String(readAll(in), StandardCharsets.UTF_8);
            }
        } finally {
            c.disconnect();
        }
    }

    private static void check(HttpURLConnection c) throws IOException {
        int code = c.getResponseCode();
        if (code == 401) throw new IOException("the board refused the api_token (see scribe.cfg on its SD card)");
        if (code != 200) throw new IOException("HTTP " + code);
    }

    JSONObject status() throws Exception {
        return new JSONObject(get("/api/status"));
    }

    JSONObject live(long after) throws Exception {
        return new JSONObject(get("/api/live?after=" + after));
    }

    /** The phone's clock and time zone onto the board (it has no battery-backed clock). */
    void setTime() throws IOException {
        String tz = posixTz(ZoneId.systemDefault());
        post("/api/time", "epoch_ms=" + System.currentTimeMillis() + "&tz=" + URLEncoder.encode(tz, "UTF-8"),
                "application/x-www-form-urlencoded");
    }

    String config(String lines) throws IOException {
        return post("/api/config", lines, "text/plain");
    }

    void restart() throws IOException {
        post("/api/restart", "", "text/plain");
    }

    /**
     * Copy the board's day files into dir: only what's new (each file grows by appending, so
     * the rest is fetched from the size we have). WAVs too when audio is true.
     * Returns a summary for the screen.
     */
    String sync(File dir, boolean audio) throws Exception {
        JSONArray files = new JSONArray(get("/api/files"));
        int changed = 0, wavs = 0;
        long bytes = 0;
        for (int i = 0; i < files.length(); i++) {
            JSONObject f = files.getJSONObject(i);
            String name = f.getString("name");
            if (f.optBoolean("dir")) {
                if (audio) {
                    JSONArray w = new JSONArray(get("/api/files?dir=" + URLEncoder.encode(name, "UTF-8")));
                    File sub = new File(dir, Prefs.safe(name));
                    for (int k = 0; k < w.length(); k++) {
                        JSONObject x = w.getJSONObject(k);
                        File local = new File(sub, Prefs.safe(x.getString("name")));
                        if (local.isFile() && local.length() == x.getLong("size")) continue;
                        sub.mkdirs();
                        bytes += fetch(name + "/" + x.getString("name"), local, 0);
                        wavs++;
                    }
                }
                continue;
            }
            long size = f.getLong("size");
            File local = new File(dir, Prefs.safe(name));
            long have = local.isFile() ? local.length() : 0;
            if (have == size) continue;
            if (have > size) have = 0;  // the board's copy was replaced: start over
            bytes += fetch(name, local, have);
            changed++;
        }
        return String.format(Locale.US, "%d day file%s updated%s, %s new", changed, changed == 1 ? "" : "s",
                audio ? String.format(Locale.US, ", %d recording%s", wavs, wavs == 1 ? "" : "s") : "",
                DaysActivity.size(bytes));
    }

    private long fetch(String name, File local, long offset) throws IOException {
        HttpURLConnection c = conn("/api/file?name=" + URLEncoder.encode(name, "UTF-8").replace("%2F", "/")
                + "&offset=" + offset);
        try {
            check(c);
            File tmp = offset == 0 ? new File(local.getPath() + ".part") : local;
            try (InputStream in = c.getInputStream(); OutputStream out = new FileOutputStream(tmp, offset > 0)) {
                long n = Prefs.copy(in, out);
                if (offset == 0 && !tmp.renameTo(local)) throw new IOException("rename " + tmp);
                return n;
            }
        } finally {
            c.disconnect();
        }
    }

    // ------------------------------------------------------------------ time zones

    /**
     * A POSIX TZ string for the board's C library, from the phone's zone rules:
     * America/Los_Angeles -> "STD8DST,M3.2.0/2,M11.1.0/2". The names are placeholders; the
     * transcript header shows the numeric offset.
     */
    static String posixTz(ZoneId zone) {
        ZoneRules r = zone.getRules();
        Instant now = Instant.now();
        ZoneOffset std = r.getStandardOffset(now);
        List<ZoneOffsetTransitionRule> rules = r.getTransitionRules();
        if (rules.size() != 2) return "STD" + posixOffset(r.getOffset(now));
        ZoneOffsetTransitionRule on = rules.get(0), off = rules.get(1);
        if (on.getOffsetAfter().getTotalSeconds() < off.getOffsetAfter().getTotalSeconds()) {
            ZoneOffsetTransitionRule t = on;
            on = off;
            off = t;
        }
        // `on` starts daylight time (offsetAfter is the bigger offset)
        ZoneOffset dst = on.getOffsetAfter();
        std = on.getOffsetBefore();
        StringBuilder sb = new StringBuilder("STD").append(posixOffset(std)).append("DST");
        if (dst.getTotalSeconds() - std.getTotalSeconds() != 3600) sb.append(posixOffset(dst));
        sb.append(',').append(posixRule(on, std)).append(',').append(posixRule(off, std));
        return sb.toString();
    }

    // POSIX counts hours west of Greenwich: UTC-8 is "8", UTC+5:30 is "-5:30"
    private static String posixOffset(ZoneOffset o) {
        int s = -o.getTotalSeconds();
        String sign = s < 0 ? "-" : "";
        s = Math.abs(s);
        String t = sign + (s / 3600);
        if (s % 3600 != 0) t += String.format(Locale.US, ":%02d", (s / 60) % 60);
        return t;
    }

    private static String posixRule(ZoneOffsetTransitionRule t, ZoneOffset std) {
        String date;
        int m = t.getMonth().getValue();
        int d = t.getDayOfMonthIndicator();
        if (t.getDayOfWeek() == null) {  // a fixed date: Jn, n = day of a non-leap year
            date = "J" + LocalDate.of(2023, m, Math.max(1, d)).getDayOfYear();
        } else {
            // Java says "Sunday on or after the 25th"; POSIX says "the last Sunday" (week 5)
            // when that window reaches the month's end, else the n-th
            int len = t.getMonth().length(false);
            int week = d < 0 || d + 6 >= len ? 5 : Math.min(4, (d - 1) / 7 + 1);
            date = "M" + m + "." + week + "." + (t.getDayOfWeek().getValue() % 7);
        }
        // the change happens at a local wall-clock time as reckoned just before it
        int secs = t.getLocalTime().toSecondOfDay() + (t.isMidnightEndOfDay() ? 86400 : 0);
        switch (t.getTimeDefinition()) {
            case UTC:
                secs += t.getOffsetBefore().getTotalSeconds();
                break;
            case STANDARD:
                secs += t.getOffsetBefore().getTotalSeconds() - std.getTotalSeconds();
                break;
            default:
                break;
        }
        String time = String.valueOf(secs / 3600);
        if (secs % 3600 != 0) time += String.format(Locale.US, ":%02d", Math.abs(secs / 60) % 60);
        return date + "/" + time;
    }
}
