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

    static byte[] readAll(InputStream in) throws IOException {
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
        String tz = PosixTz.current(android.os.Build.VERSION.SDK_INT);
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
}
