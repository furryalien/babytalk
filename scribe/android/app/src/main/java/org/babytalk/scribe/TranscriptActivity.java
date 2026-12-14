package org.babytalk.scribe;

import android.app.Activity;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.widget.LinearLayout;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;

/** One day's transcript, with Share (as a .txt file). */
public class TranscriptActivity extends Activity {
    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        File f = new File(getIntent().getStringExtra("path"));
        setTitle(f.getName());
        LinearLayout col = Ui.column(this);
        LinearLayout bar = Ui.row(this);
        Ui.button(this, bar, "Share", v -> share(f));
        col.addView(bar);
        String text;
        try {
            text = new String(Files.readAllBytes(f.toPath()), StandardCharsets.UTF_8);
        } catch (Exception e) {
            text = "Can't read " + f + ": " + e.getMessage();
        }
        Ui.mono(this, col, text);
        Ui.page(this, col);
    }

    private void share(File f) {
        Uri u = ShareProvider.uriFor(this, f);
        if (u == null) return;
        Intent send = new Intent(Intent.ACTION_SEND)
                .setType("text/plain")
                .putExtra(Intent.EXTRA_STREAM, u)
                .putExtra(Intent.EXTRA_SUBJECT, "Transcript " + f.getName())
                .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        startActivity(Intent.createChooser(send, "Share " + f.getName()));
    }
}
