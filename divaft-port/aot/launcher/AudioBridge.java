package com.divaft.launcher;

import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioTrack;
import android.os.Process;
import android.system.Os;
import java.io.File;
import java.io.FileInputStream;

/** Low-latency FIFO -> AudioTrack bridge (s16le stereo 48 kHz, 512-frame grains). */
public final class AudioBridge {
    private static volatile boolean running;
    private static Thread thread;
    private static AudioTrack track;

    private static AudioTrack createLowLatencyTrack(AudioAttributes attrs, AudioFormat fmt, int minBytes) {
        // 512 stereo s16 frames = 2048 bytes (10.67 ms). 4096 bytes = 2 grains (21.3 ms).
        int[] candidates = new int[] { 4096, Math.max(minBytes, 4096), Math.max(minBytes, 8192) };
        for (int bufBytes : candidates) {
            try {
                AudioTrack t = new AudioTrack.Builder()
                    .setAudioAttributes(attrs)
                    .setAudioFormat(fmt)
                    .setTransferMode(AudioTrack.MODE_STREAM)
                    .setPerformanceMode(AudioTrack.PERFORMANCE_MODE_LOW_LATENCY)
                    .setBufferSizeInBytes(bufBytes)
                    .build();
                if (t.getState() == AudioTrack.STATE_INITIALIZED) {
                    return t;
                }
                t.release();
            } catch (Throwable ignored) {}
        }
        return new AudioTrack(attrs, fmt, Math.max(minBytes, 6144), AudioTrack.MODE_STREAM, 0);
    }

    public static synchronized String start(File fifo) {
        stop();
        try {
            if (!fifo.exists()) Os.mkfifo(fifo.getPath(), 0600);
        } catch (Exception e) { return "mkfifo failed: " + e; }

        int min = AudioTrack.getMinBufferSize(48000, AudioFormat.CHANNEL_OUT_STEREO, AudioFormat.ENCODING_PCM_16BIT);
        AudioAttributes attrs = new AudioAttributes.Builder()
            .setUsage(AudioAttributes.USAGE_GAME)
            .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION)
            .build();
        AudioFormat fmt = new AudioFormat.Builder()
            .setSampleRate(48000)
            .setChannelMask(AudioFormat.CHANNEL_OUT_STEREO)
            .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
            .build();

        AudioTrack t = createLowLatencyTrack(attrs, fmt, min);
        t.setVolume(1.0f);
        t.play();
        track = t;
        running = true;

        thread = new Thread(() -> {
            try { Process.setThreadPriority(Process.THREAD_PRIORITY_URGENT_AUDIO); } catch (Throwable ignored) {}
            byte[] buf = new byte[2048];
            try (FileInputStream in = new FileInputStream(fifo)) {
                while (running) {
                    int n = in.read(buf);
                    if (n <= 0) {
                        if (n < 0) break;
                        continue;
                    }
                    // Keep s16 stereo 4-byte frame alignment
                    int aligned = n & ~3;
                    int rem = n - aligned;
                    int off = 0;
                    while (off < aligned && running) {
                        AudioTrack cur = track;
                        if (cur == null) break;
                        int w = cur.write(buf, off, aligned - off);
                        if (w <= 0) break;
                        off += w;
                    }
                    if (rem > 0 && running) {
                        System.arraycopy(buf, aligned, buf, 0, rem);
                        int got = rem;
                        while (got < 4 && running) {
                            int r = in.read(buf, got, 4 - got);
                            if (r <= 0) break;
                            got += r;
                        }
                        if (got == 4) {
                            AudioTrack cur = track;
                            if (cur != null) cur.write(buf, 0, 4);
                        }
                    }
                }
            } catch (Exception ignored) {}
        }, "diva-audio");
        thread.setDaemon(true);
        thread.start();
        return "audio fifo low-latency (" + (t.getBufferSizeInFrames() * 1000 / 48000) + "ms) " + fifo.getPath();
    }

    public static synchronized void stop() {
        running = false;
        Thread th = thread;
        thread = null;
        if (th != null) { try { th.interrupt(); } catch (Exception ignored) {} }
        AudioTrack t = track;
        track = null;
        if (t != null) {
            try { t.pause(); t.flush(); t.stop(); } catch (Exception ignored) {}
            try { t.release(); } catch (Exception ignored) {}
        }
    }
}
