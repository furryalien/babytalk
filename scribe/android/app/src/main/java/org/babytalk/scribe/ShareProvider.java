package org.babytalk.scribe;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Context;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;

import java.io.File;
import java.io.FileNotFoundException;
import java.io.IOException;

/**
 * Read-only access to the transcript files for Share, without AndroidX's FileProvider.
 * content://org.babytalk.scribe.files/<path under the app's external files dir>
 */
public class ShareProvider extends ContentProvider {
    static final String AUTHORITY = "org.babytalk.scribe.files";

    private static File root(Context c) {
        File d = c.getExternalFilesDir(null);
        return d != null ? d : c.getFilesDir();
    }

    static Uri uriFor(Context c, File f) {
        try {
            String r = root(c).getCanonicalPath() + File.separator;
            String p = f.getCanonicalPath();
            if (!p.startsWith(r)) return null;
            return new Uri.Builder().scheme("content").authority(AUTHORITY).appendEncodedPath(
                    Uri.encode(p.substring(r.length()), "/")).build();
        } catch (IOException e) {
            return null;
        }
    }

    private File fileFor(Uri u) throws FileNotFoundException {
        try {
            File base = root(getContext());
            File f = new File(base, u.getPath()).getCanonicalFile();
            if (!f.getPath().startsWith(base.getCanonicalPath() + File.separator) || !f.isFile())
                throw new FileNotFoundException(u.toString());
            return f;
        } catch (IOException e) {
            throw new FileNotFoundException(u.toString());
        }
    }

    @Override
    public boolean onCreate() { return true; }

    @Override
    public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
        if (!"r".equals(mode)) throw new FileNotFoundException("read only");
        return ParcelFileDescriptor.open(fileFor(uri), ParcelFileDescriptor.MODE_READ_ONLY);
    }

    @Override
    public Cursor query(Uri uri, String[] projection, String sel, String[] args, String sort) {
        File f;
        try {
            f = fileFor(uri);
        } catch (FileNotFoundException e) {
            return null;
        }
        MatrixCursor c = new MatrixCursor(new String[] {OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE});
        c.addRow(new Object[] {f.getName(), f.length()});
        return c;
    }

    @Override
    public String getType(Uri uri) {
        String p = uri.getPath();
        return p != null && p.endsWith(".wav") ? "audio/wav" : "text/plain";
    }

    @Override
    public Uri insert(Uri uri, ContentValues v) { return null; }

    @Override
    public int delete(Uri uri, String s, String[] a) { return 0; }

    @Override
    public int update(Uri uri, ContentValues v, String s, String[] a) { return 0; }
}
