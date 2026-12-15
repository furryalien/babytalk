package org.babytalk.scribe;

import android.app.Activity;
import android.graphics.Typeface;
import android.util.TypedValue;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;

/** Small helpers for the app's screens, which are built in code (no layout XML, no AndroidX). */
final class Ui {
    private Ui() {}

    /** A whole text file (UTF-8). java.nio.file needs Android 8. */
    static String readText(File f) throws IOException {
        try (FileInputStream in = new FileInputStream(f)) {
            return new String(Board.readAll(in), StandardCharsets.UTF_8);
        }
    }

    static int dp(Activity a, float v) {
        return (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, a.getResources().getDisplayMetrics());
    }

    static LinearLayout column(Activity a) {
        LinearLayout l = new LinearLayout(a);
        l.setOrientation(LinearLayout.VERTICAL);
        int p = dp(a, 16);
        l.setPadding(p, p, p, p);
        return l;
    }

    static LinearLayout row(Activity a) {
        LinearLayout l = new LinearLayout(a);
        l.setOrientation(LinearLayout.HORIZONTAL);
        return l;
    }

    /** The screen's content, scrolling, with insets for the status and navigation bars. */
    static ScrollView page(Activity a, View content) {
        ScrollView sv = new ScrollView(a);
        sv.setFillViewport(true);
        sv.addView(content);
        sv.setFitsSystemWindows(true);
        a.setContentView(sv);
        return sv;
    }

    static TextView text(Activity a, ViewGroup parent, String s, float sp) {
        TextView t = new TextView(a);
        t.setText(s);
        t.setTextSize(sp);
        t.setTextIsSelectable(true);
        t.setPadding(0, dp(a, 4), 0, dp(a, 4));
        parent.addView(t);
        return t;
    }

    static TextView heading(Activity a, ViewGroup parent, String s) {
        TextView t = text(a, parent, s, 18);
        t.setTypeface(Typeface.DEFAULT_BOLD);
        t.setPadding(0, dp(a, 14), 0, dp(a, 4));
        return t;
    }

    static TextView mono(Activity a, ViewGroup parent, String s) {
        TextView t = text(a, parent, s, 14);
        t.setTypeface(Typeface.MONOSPACE);
        return t;
    }

    static Button button(Activity a, ViewGroup parent, String label, View.OnClickListener on) {
        Button b = new Button(a);
        b.setText(label);
        b.setAllCaps(false);
        b.setOnClickListener(on);
        if (parent instanceof LinearLayout && ((LinearLayout) parent).getOrientation() == LinearLayout.HORIZONTAL) {
            parent.addView(b, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        } else {
            parent.addView(b);
        }
        return b;
    }
}
