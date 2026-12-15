package org.babytalk.scribe;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.media.AudioFormat;
import android.media.AudioRecord;
import android.media.MediaRecorder;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.PowerManager;
import android.util.Log;

import java.io.File;

/**
 * Listening, as a foreground service with the microphone: an audio thread feeds the shared
 * pipeline, a worker thread transcribes and appends each line to today's file. Runs until
 * stopped from the app or the notification.
 */
public class ScribeService extends Service {
    static final String ACTION_STOP = "org.babytalk.scribe.STOP";
    private static final String TAG = "Scribe";
    private static final String CHANNEL = "listening";
    private static final int RATE = 16000;

    /** What the screen shows; called on the main thread. */
    interface Listener {
        void onLine(String line);
        void onState(boolean running, String message);
    }

    private static volatile ScribeService sRunning;
    private static Listener sListener;
    private static String sMessage = "";

    private final Handler main = new Handler(Looper.getMainLooper());
    private volatile boolean stop;
    private volatile long handle;
    private Thread audioThread, workerThread;
    private PowerManager.WakeLock wake;
    private String modelDesc = "";

    static boolean running() { return sRunning != null; }
    static String message() { return sMessage; }
    static float[] stats() {
        ScribeService s = sRunning;
        long h = s == null ? 0 : s.handle;
        return h == 0 ? null : Native.stats(h);
    }
    static void setListener(Listener l) { sListener = l; }

    static void setKeepAudio(boolean on) {
        ScribeService s = sRunning;
        if (s != null && s.handle != 0) Native.setKeepAudio(s.handle, on);
    }

    static void start(Context c) {
        Intent i = new Intent(c, ScribeService.class);
        startFg(c, i);
    }

    /** Debug builds: listen to a WAV file instead of the microphone (see MainActivity). */
    static void startTest(Context c, String wav) {
        startFg(c, new Intent(c, ScribeService.class).putExtra("test_wav", wav));
    }

    private static void startFg(Context c, Intent i) {
        if (Build.VERSION.SDK_INT >= 26) c.startForegroundService(i);
        else c.startService(i);  // Android 7: any started service may go foreground
    }

    static void stop(Context c) {
        c.startService(new Intent(c, ScribeService.class).setAction(ACTION_STOP));
    }

    @Override
    public IBinder onBind(Intent intent) { return null; }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        if (intent != null && ACTION_STOP.equals(intent.getAction())) {
            stopSelf();
            return START_NOT_STICKY;
        }
        if (sRunning != null) return START_NOT_STICKY;
        // debug builds only: a WAV (16 kHz mono s16) in place of the microphone, for testing on an
        // emulator: adb shell am start -n org.babytalk.scribe/.MainActivity --es test_wav <path>
        testWav = BuildConfig.DEBUG && intent != null ? intent.getStringExtra("test_wav") : null;
        startForegroundNow("Starting…");
        sRunning = this;
        stop = false;
        new Thread(this::run, "scribe-start").start();
        return START_NOT_STICKY;
    }

    private void startForegroundNow(String text) {
        NotificationManager nm = getSystemService(NotificationManager.class);
        if (Build.VERSION.SDK_INT >= 26 && nm.getNotificationChannel(CHANNEL) == null) {
            NotificationChannel ch = new NotificationChannel(CHANNEL, "Listening", NotificationManager.IMPORTANCE_LOW);
            ch.setDescription("Shown while BabyTalk Scribe is listening and transcribing");
            nm.createNotificationChannel(ch);
        }
        Notification n = notification(text);
        if (Build.VERSION.SDK_INT >= 30) {
            startForeground(1, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_MICROPHONE);
        } else {
            startForeground(1, n);
        }
    }

    private Notification notification(String text) {
        PendingIntent open = PendingIntent.getActivity(this, 0, new Intent(this, MainActivity.class),
                PendingIntent.FLAG_IMMUTABLE);
        PendingIntent stopPi = PendingIntent.getService(this, 1,
                new Intent(this, ScribeService.class).setAction(ACTION_STOP), PendingIntent.FLAG_IMMUTABLE);
        Notification.Builder b = Build.VERSION.SDK_INT >= 26 ? new Notification.Builder(this, CHANNEL)
                : new Notification.Builder(this).setPriority(Notification.PRIORITY_LOW);
        return b
                .setSmallIcon(R.drawable.ic_stat_scribe)
                .setContentTitle("Listening and transcribing")
                .setContentText(text)
                .setContentIntent(open)
                .setOngoing(true)
                .addAction(new Notification.Action.Builder(null, "Stop", stopPi).build())
                .build();
    }

    private void update(String text) {
        if (stop) return;  // the notification goes with the service
        getSystemService(NotificationManager.class).notify(1, notification(text));
    }

    private void state(boolean on, String msg) {
        sMessage = msg;
        main.post(() -> {
            Listener l = sListener;
            if (l != null) l.onState(on, msg);
        });
    }

    /** One pipeline at a time: a new start waits for the last one to finish writing. */
    private static final Object LIFE = new Object();

    private void run() {
        synchronized (LIFE) {
            long h = setUp();
            if (h == 0) return;
            try {
                while (!stop) {
                    try { Thread.sleep(250); } catch (InterruptedException ignored) { }
                }
                // the audio thread ends its stretch, the worker transcribes what is queued
                audioThread.join();
                workerThread.join();
            } catch (InterruptedException ignored) {
            } finally {
                handle = 0;
                Native.close(h);
                if (wake != null && wake.isHeld()) wake.release();
                if (!failed) state(false, "Stopped");
            }
        }
    }

    private volatile boolean failed;

    private long setUp() {
        String name = Prefs.model(this);
        File model;
        try {
            model = Prefs.modelFile(this, name);
        } catch (Exception e) {
            fail("Speech model " + name + " is missing: " + e.getMessage());
            return 0;
        }
        String info = Native.modelInfo(model.getPath());
        modelDesc = name + (info != null ? " (" + info + ")" : "");
        String lm = null;
        if (Prefs.useLm(this)) {
            try {
                File f = Prefs.lmFile(this);
                if (f != null) lm = f.getPath();
            } catch (Exception e) {
                Log.w(TAG, "language model: " + e);
            }
        }
        if (lm != null) modelDesc += " + dictionary";
        long h = Native.open(model.getPath(), lm, Prefs.transcripts(this).getPath(), Prefs.device(this),
                Prefs.keepAudio(this), Prefs.hangMs(this), Prefs.onsetDb(this));
        if (h == 0) {
            fail("Couldn't open the speech model " + name);
            return 0;
        }
        if (testWav != null) {
            handle = h;
            audioThread = new Thread(() -> feedTestWav(new File(testWav)), "scribe-audio");
            workerThread = new Thread(this::work, "scribe-worker");
            audioThread.start();
            workerThread.start();
            state(true, "Listening (test recording) · " + modelDesc);
            return h;
        }
        int minBuf = AudioRecord.getMinBufferSize(RATE, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT);
        AudioRecord rec;
        try {
            // VOICE_RECOGNITION: no automatic gain or noise suppression games, tuned for recognizers
            rec = new AudioRecord(MediaRecorder.AudioSource.VOICE_RECOGNITION, RATE, AudioFormat.CHANNEL_IN_MONO,
                    AudioFormat.ENCODING_PCM_16BIT, Math.max(minBuf, RATE * 2));
        } catch (SecurityException e) {
            Native.close(h);
            fail("No permission to use the microphone");
            return 0;
        }
        if (rec.getState() != AudioRecord.STATE_INITIALIZED) {
            rec.release();
            Native.close(h);
            fail("The microphone is busy or unavailable");
            return 0;
        }
        handle = h;
        PowerManager pm = getSystemService(PowerManager.class);
        wake = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "scribe:listening");
        wake.acquire();

        audioThread = new Thread(() -> listen(rec), "scribe-audio");
        audioThread.setPriority(Thread.MAX_PRIORITY);
        workerThread = new Thread(this::work, "scribe-worker");
        workerThread.setPriority(Thread.MIN_PRIORITY + 2);
        audioThread.start();
        workerThread.start();
        state(true, "Listening · " + modelDesc);
        update("Model " + modelDesc);
        return h;
    }

    private void listen(AudioRecord rec) {
        short[] buf = new short[RATE / 10];  // 100 ms
        rec.startRecording();
        final long h = handle;
        while (!stop) {
            int n = rec.read(buf, 0, buf.length);
            if (n > 0) {
                Native.feed(h, buf, n);
            } else if (n < 0) {
                Log.w(TAG, "AudioRecord.read " + n);
                try { Thread.sleep(50); } catch (InterruptedException ignored) { }
            }
        }
        rec.stop();
        rec.release();
        Native.flush(h);
    }

    private String testWav;

    /** Debug builds: play a WAV's samples into the pipeline at the pace a microphone would. */
    private void feedTestWav(File f) {
        final long h = handle;
        try (java.io.RandomAccessFile in = new java.io.RandomAccessFile(f, "r")) {
            in.seek(44);
            byte[] b = new byte[RATE / 10 * 2];
            short[] pcm = new short[RATE / 10];
            int n;
            long next = android.os.SystemClock.elapsedRealtime();
            while (!stop && (n = in.read(b)) > 0) {
                for (int i = 0; i < n / 2; i++) pcm[i] = (short) ((b[2 * i] & 0xff) | (b[2 * i + 1] << 8));
                Native.feed(h, pcm, n / 2);
                next += 100;
                long wait = next - android.os.SystemClock.elapsedRealtime();
                if (wait > 0) Thread.sleep(wait);
            }
        } catch (Exception e) {
            Log.w(TAG, "test wav: " + e);
        }
        Native.flush(h);
        Log.i(TAG, "test wav done");
    }

    private void work() {
        final long h = handle;
        while (true) {
            String line = Native.step(h);
            if (line == null) {
                // the audio thread ends first: once it has, drain what is queued and leave
                if (stop && !audioThread.isAlive()) {
                    if ((line = Native.step(h)) == null) break;
                }
            }
            if (line == null) {
                try { Thread.sleep(100); } catch (InterruptedException ignored) { }
                continue;
            }
            if (!line.isEmpty()) {
                final String l = line;
                main.post(() -> {
                    Listener li = sListener;
                    if (li != null) li.onLine(l);
                });
                update(l);
            }
        }
    }

    private void fail(String msg) {
        Log.e(TAG, msg);
        failed = true;
        state(false, msg);
        sRunning = null;
        main.post(this::stopSelf);
    }

    @Override
    public void onDestroy() {
        stop = true;  // run() winds down on its own thread: never block the main thread here
        if (sRunning == this) sRunning = null;
        super.onDestroy();
    }
}
