package org.babytalk.scribe;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;
import android.widget.LinearLayout;

import java.io.File;
import java.util.Arrays;
import java.util.Locale;

/** Every day file: this phone's, then each board's copies. Tap one to read or share it. */
public class DaysActivity extends Activity {
    private LinearLayout col;

    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        col = Ui.column(this);
        Ui.page(this, col);
    }

    @Override
    protected void onResume() {
        super.onResume();
        col.removeAllViews();
        Ui.heading(this, col, "This phone");
        Ui.text(this, col, Prefs.transcripts(this).getPath(), 12);
        list(Prefs.transcripts(this));
        File[] boards = Prefs.boardRoot(this).listFiles(File::isDirectory);
        if (boards != null) {
            Arrays.sort(boards);
            for (File d : boards) {
                Ui.heading(this, col, "Board: " + d.getName());
                list(d);
            }
        }
    }

    private void list(File dir) {
        File[] f = dir.listFiles((d, n) -> n.endsWith(".txt"));
        if (f == null || f.length == 0) {
            Ui.text(this, col, "No transcripts yet.", 14);
            return;
        }
        Arrays.sort(f, (a, c) -> c.getName().compareTo(a.getName()));  // newest first
        for (File x : f) {
            String label = String.format(Locale.US, "%s   %s", x.getName().replace(".txt", ""), size(x.length()));
            Ui.button(this, col, label, v -> startActivity(
                    new Intent(this, TranscriptActivity.class).putExtra("path", x.getPath())));
        }
    }

    static String size(long n) {
        if (n < 1024) return n + " B";
        if (n < 1024 * 1024) return String.format(Locale.US, "%.1f KB", n / 1024.0);
        return String.format(Locale.US, "%.1f MB", n / 1048576.0);
    }
}
