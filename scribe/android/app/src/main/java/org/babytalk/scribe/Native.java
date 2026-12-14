package org.babytalk.scribe;

/** scribe/core and the speech engine, compiled for the phone (app/src/main/jni/scribe_jni.c). */
final class Native {
    static {
        System.loadLibrary("scribe");
    }

    private Native() {}

    /** "int4, 5.7 MB", or null if the file is not a speech model. */
    static native String modelInfo(String path);

    /** A pipeline writing day files into dir; 0 if the model can't be opened. lmPath: a word
     *  language model (.slm) for beam-search decoding, or null for greedy decoding. */
    static native long open(String modelPath, String lmPath, String dir, String device, boolean keepAudio, int hangMs, float onsetDb);

    static native void close(long h);

    /** Audio thread: 16 kHz mono PCM. */
    static native void feed(long h, short[] pcm, int n);

    /** Audio thread: end the current stretch (before stopping). */
    static native void flush(long h);

    /** Worker thread: null if nothing was queued, "" if a stretch had no words, else the line written. */
    static native String step(long h);

    static native void setKeepAudio(long h, boolean on);

    /** [stretches, lines, empty, skipped, writeErrors, queued, levelDb, floorDb, inSpeech, lastMs, lastAudioMs] */
    static native float[] stats(long h);

    /** Today's file name without ".txt", as the pipeline names it. */
    static native String today();
}
