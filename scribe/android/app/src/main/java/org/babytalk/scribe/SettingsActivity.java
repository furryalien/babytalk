package org.babytalk.scribe;

import android.app.Activity;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.provider.OpenableColumns;
import android.view.View;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.TextView;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.List;

/** The speech model, keeping audio, the device name, and how speech is detected. */
public class SettingsActivity extends Activity {
    private static final int PICK_MODEL = 2;

    private LinearLayout col;
    private TextView note;

    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        col = Ui.column(this);
        Ui.page(this, col);
        build();
    }

    private void build() {
        col.removeAllViews();
        Ui.heading(this, col, "Speech model");
        Ui.text(this, col, "\"noisy\" models are tuned for rooms with background noise (TV, traffic, "
                + "a café); the others do better on clear, close speech. int8 is more accurate than "
                + "int4 and a little slower. Changes apply the next time listening starts.", 14);
        RadioGroup g = new RadioGroup(this);
        String cur = Prefs.model(this);
        List<String> models = Prefs.models(this);
        for (String m : models) {
            RadioButton r = new RadioButton(this);
            String label = m + (m.equals(BuildConfig.DEFAULT_MODEL) ? "  (default)" : "")
                    + (Prefs.bundled(this, m) ? "" : "  (imported)");
            r.setText(label);
            r.setTag(m);
            g.addView(r);
            if (m.equals(cur)) r.setChecked(true);
        }
        g.setOnCheckedChangeListener((grp, id) -> {
            RadioButton r = grp.findViewById(id);
            if (r != null) Prefs.sp(this).edit().putString("model", (String) r.getTag()).apply();
        });
        col.addView(g);
        Ui.button(this, col, "Import a model (.mmrt)…", v -> {
            Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*");
            startActivityForResult(i, PICK_MODEL);
        });
        note = Ui.text(this, col, "", 14);
        CheckBox lm = new CheckBox(this);
        lm.setText("Check words against an English dictionary (far fewer misspelt words)");
        lm.setChecked(Prefs.useLm(this));
        lm.setOnCheckedChangeListener((v, on) -> Prefs.sp(this).edit().putBoolean("use_lm", on).apply());
        col.addView(lm);

        Ui.heading(this, col, "Recording");
        CheckBox keep = new CheckBox(this);
        keep.setText("Also keep the audio of each line (a WAV beside the transcript)");
        keep.setChecked(Prefs.keepAudio(this));
        keep.setOnCheckedChangeListener((v, on) -> {
            Prefs.sp(this).edit().putBoolean("keep_audio", on).apply();
            ScribeService.setKeepAudio(on);
        });
        col.addView(keep);

        Ui.heading(this, col, "Name in transcript headers");
        EditText dev = new EditText(this);
        dev.setText(Prefs.device(this));
        dev.setSingleLine(true);
        dev.setOnFocusChangeListener((v, has) -> {
            if (!has) Prefs.sp(this).edit().putString("device", dev.getText().toString().trim()).apply();
        });
        col.addView(dev);

        Ui.heading(this, col, "Speech detection");
        Ui.text(this, col, "Pause that ends a line, in ms (600)", 14);
        EditText hang = number(String.valueOf(Prefs.hangMs(this)));
        hang.setOnFocusChangeListener((v, has) -> {
            if (!has) saveInt("hang_ms", hang, 100, 5000);
        });
        Ui.text(this, col, "How far above the room's noise counts as speech, in dB (10; lower hears quieter voices "
                + "but also more noise)", 14);
        EditText onset = number(String.valueOf((int) Prefs.onsetDb(this)));
        onset.setOnFocusChangeListener((v, has) -> {
            if (has) return;
            try {
                float f = Float.parseFloat(onset.getText().toString());
                if (f >= 3 && f <= 40) Prefs.sp(this).edit().putFloat("onset_db", f).apply();
            } catch (NumberFormatException ignored) {
            }
        });
        Ui.text(this, col, "\nBabyTalk Scribe " + BuildConfig.VERSION_NAME + ". Speech models derived from NVIDIA's "
                + "Citrinet-256 (CC-BY-4.0); BabyTalk is MIT licensed.", 12);
    }

    private EditText number(String v) {
        EditText e = new EditText(this);
        e.setText(v);
        e.setSingleLine(true);
        e.setInputType(android.text.InputType.TYPE_CLASS_NUMBER);
        col.addView(e);
        return e;
    }

    private void saveInt(String key, EditText e, int lo, int hi) {
        try {
            int v = Integer.parseInt(e.getText().toString());
            if (v >= lo && v <= hi) Prefs.sp(this).edit().putInt(key, v).apply();
        } catch (NumberFormatException ignored) {
        }
    }

    @Override
    protected void onPause() {
        super.onPause();
        View focus = getCurrentFocus();
        if (focus != null) focus.clearFocus();  // saves the field being edited
    }

    @Override
    protected void onActivityResult(int req, int res, Intent data) {
        if (req != PICK_MODEL || res != RESULT_OK || data == null || data.getData() == null) return;
        Uri u = data.getData();
        note.setText("Importing…");
        new Thread(() -> {
            String msg;
            try {
                String name = displayName(u);
                if (!name.endsWith(".mmrt")) name = name + ".mmrt";
                name = Prefs.safe(name);
                File dst = new File(Prefs.modelsDir(this), name), tmp = new File(dst.getPath() + ".part");
                try (InputStream in = getContentResolver().openInputStream(u); OutputStream out = new FileOutputStream(tmp)) {
                    Prefs.copy(in, out);
                }
                String info = Native.modelInfo(tmp.getPath());
                if (info == null) {
                    tmp.delete();
                    msg = "That file is not a BabyTalk speech model (.mmrt)";
                } else if (!tmp.renameTo(dst)) {
                    msg = "Couldn't save the model";
                } else {
                    Prefs.sp(this).edit().putString("model", name).apply();
                    msg = "Imported " + name + " (" + info + ") and selected it";
                }
            } catch (Exception e) {
                msg = "Import failed: " + e.getMessage();
            }
            String m = msg;
            runOnUiThread(() -> {
                build();
                note.setText(m);
            });
        }).start();
    }

    private String displayName(Uri u) {
        try (Cursor c = getContentResolver().query(u, new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst()) return c.getString(0);
        } catch (Exception ignored) {
        }
        return "imported.mmrt";
    }
}
