package org.babytalk.scribe;

import android.content.Context;
import android.content.SharedPreferences;
import android.content.res.AssetFileDescriptor;
import android.os.Build;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/** Settings, where files live, and the speech models. */
final class Prefs {
    private Prefs() {}

    static SharedPreferences sp(Context c) {
        return c.getSharedPreferences("scribe", Context.MODE_PRIVATE);
    }

    static String model(Context c) { return sp(c).getString("model", BuildConfig.DEFAULT_MODEL); }
    static boolean keepAudio(Context c) { return sp(c).getBoolean("keep_audio", false); }
    static boolean useLm(Context c) { return sp(c).getBoolean("use_lm", true); }
    static String device(Context c) { return sp(c).getString("device", "phone " + Build.MODEL); }
    static int hangMs(Context c) { return sp(c).getInt("hang_ms", 600); }
    static float onsetDb(Context c) { return sp(c).getFloat("onset_db", 10f); }
    static String boardHost(Context c) { return sp(c).getString("board_host", ""); }
    static String boardToken(Context c) { return sp(c).getString("board_token", ""); }

    /** The phone's own day files: Android/data/org.babytalk.scribe/files/transcripts (visible over USB). */
    static File transcripts(Context c) {
        File d = c.getExternalFilesDir("transcripts");
        if (d == null) d = new File(c.getFilesDir(), "transcripts");
        d.mkdirs();
        return d;
    }

    /** Copies of a board's day files: .../files/board/<device>. */
    static File board(Context c, String device) {
        File d = c.getExternalFilesDir("board");
        if (d == null) d = new File(c.getFilesDir(), "board");
        d = new File(d, safe(device));
        d.mkdirs();
        return d;
    }

    static File boardRoot(Context c) {
        File d = c.getExternalFilesDir("board");
        if (d == null) d = new File(c.getFilesDir(), "board");
        d.mkdirs();
        return d;
    }

    static String safe(String s) {
        String t = s.replaceAll("[^A-Za-z0-9._-]", "_");
        return t.isEmpty() || t.startsWith(".") ? "board" : t;
    }

    static File modelsDir(Context c) {
        File d = new File(c.getFilesDir(), "models");
        d.mkdirs();
        return d;
    }

    /** Models in the APK, then any imported ones. */
    static List<String> models(Context c) {
        List<String> out = new ArrayList<>();
        try {
            String[] a = c.getAssets().list("models");
            if (a != null) {
                Arrays.sort(a);
                // the default first
                for (String n : a) if (n.equals(BuildConfig.DEFAULT_MODEL)) out.add(n);
                for (String n : a) if (!n.equals(BuildConfig.DEFAULT_MODEL) && n.endsWith(".mmrt")) out.add(n);
            }
        } catch (IOException ignored) {
        }
        File[] f = modelsDir(c).listFiles();
        if (f != null) {
            Arrays.sort(f);
            for (File x : f) if (x.getName().endsWith(".mmrt") && !out.contains(x.getName())) out.add(x.getName());
        }
        return out;
    }

    static boolean bundled(Context c, String name) {
        try (AssetFileDescriptor fd = c.getAssets().openFd("models/" + name)) {
            return fd.getLength() > 0;
        } catch (IOException e) {
            return false;
        }
    }

    /** The model as a file the engine can map: copied out of the APK on first use. */
    static File modelFile(Context c, String name) throws IOException {
        File f = new File(modelsDir(c), name);
        long want = -1;
        try (AssetFileDescriptor fd = c.getAssets().openFd("models/" + name)) {
            want = fd.getLength();
        } catch (IOException notBundled) {
            if (f.isFile()) return f;  // imported
            throw new IOException("no model " + name);
        }
        if (f.isFile() && f.length() == want) return f;
        File tmp = new File(f.getPath() + ".part");
        try (InputStream in = c.getAssets().open("models/" + name); OutputStream out = new FileOutputStream(tmp)) {
            copy(in, out);
        }
        if (!tmp.renameTo(f)) throw new IOException("rename " + tmp);
        return f;
    }

    /** The word language model (lm/english.slm in the APK) as a file, or null if the APK has none. */
    static File lmFile(Context c) throws IOException {
        File d = new File(c.getFilesDir(), "lm");
        d.mkdirs();
        File f = new File(d, "english.slm");
        long want;
        try (AssetFileDescriptor fd = c.getAssets().openFd("lm/english.slm")) {
            want = fd.getLength();
        } catch (IOException none) {
            return null;
        }
        if (f.isFile() && f.length() == want) return f;
        File tmp = new File(f.getPath() + ".part");
        try (InputStream in = c.getAssets().open("lm/english.slm"); OutputStream out = new FileOutputStream(tmp)) {
            copy(in, out);
        }
        if (!tmp.renameTo(f)) throw new IOException("rename " + tmp);
        return f;
    }

    static long copy(InputStream in, OutputStream out) throws IOException {
        byte[] b = new byte[1 << 16];
        long total = 0;
        int n;
        while ((n = in.read(b)) > 0) {
            out.write(b, 0, n);
            total += n;
        }
        return total;
    }
}
