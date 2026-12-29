// SPDX-License-Identifier: AGPL-3.0-only
package com.example.piliplus.browserprobe;

import android.content.res.AssetFileDescriptor;
import android.content.res.AssetManager;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Process;
import android.os.SystemClock;
import android.util.Log;
import java.io.ByteArrayOutputStream;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.channels.FileChannel;
import java.util.Arrays;
import org.tensorflow.lite.Interpreter;

/** One CPU job at a time. EGL and interpreter resources have separate owners. */
final class CinemaDepth {
    private static final String TAG = "DreamProDepth";
    private static final String MODEL = "zipdepth_256_int8dr.tflite";
    private static final int SIDE = 256, PIXELS = SIDE * SIDE;
    private final AssetManager assets;
    private final HandlerThread thread = new HandlerThread("CinemaDepth", Process.THREAD_PRIORITY_BACKGROUND);
    private final Handler worker;
    private final ByteBuffer rgba = ByteBuffer.allocateDirect(PIXELS * 4);
    private final ByteBuffer rgb = buffer(PIXELS * 3 * Float.BYTES);
    private final ByteBuffer logits = buffer(PIXELS * Float.BYTES);
    private final ByteBuffer map = buffer(PIXELS);
    private final float[] smoothed = new float[PIXELS];
    private final float[] percentiles = new float[PIXELS / 16];
    private Interpreter interpreter; // Worker only.
    private long smoothingConfig, resultConfig;
    private float previousLuma = Float.NaN;
    private boolean busy, closed, failed;
    private int completed;

    CinemaDepth(AssetManager assets) {
        this.assets = assets;
        thread.start();
        worker = new Handler(thread.getLooper());
    }

    private static ByteBuffer buffer(int bytes) {
        return ByteBuffer.allocateDirect(bytes).order(ByteOrder.nativeOrder());
    }

    synchronized boolean ready() { return !busy && !closed && !failed; }

    synchronized void submit(long config, ByteBuffer frame) {
        if (!ready()) return;
        resultConfig = 0;
        rgba.clear();
        rgba.put(frame);
        busy = true;
        if (!worker.post(() -> infer(config))) {
            busy = false;
            failed = true;
        }
    }

    synchronized ByteBuffer take(long config) {
        if (busy || closed || resultConfig == 0) return null;
        long produced = resultConfig;
        resultConfig = 0;
        return produced == config ? map : null;
    }

    private ByteBuffer model() throws IOException {
        try (AssetFileDescriptor fd = assets.openFd(MODEL);
             FileInputStream file = fd.createInputStream()) {
            return file.getChannel().map(FileChannel.MapMode.READ_ONLY, fd.getStartOffset(), fd.getLength());
        } catch (IOException compressed) {
            try (InputStream stream = assets.open(MODEL);
                 ByteArrayOutputStream copy = new ByteArrayOutputStream()) {
                byte[] chunk = new byte[32768];
                for (int count; (count = stream.read(chunk)) != -1;) copy.write(chunk, 0, count);
                ByteBuffer data = buffer(copy.size());
                data.put(copy.toByteArray()).rewind();
                return data;
            }
        }
    }

    private void infer(long config) {
        long started = SystemClock.uptimeMillis();
        boolean valid = false;
        try {
            if (interpreter == null) {
                Interpreter.Options options = new Interpreter.Options().setNumThreads(2).setUseXNNPACK(true);
                interpreter = new Interpreter(model(), options);
                Log.i(TAG, "ZipDepth 256 CPU ready");
            }
            float luma = prepareRgb();
            logits.rewind();
            interpreter.run(rgb, logits);
            normalize(config, luma);
            valid = true;
            if (++completed == 1 || completed % 30 == 0) {
                Log.i(TAG, "depth maps=" + completed + " jobMs=" + (SystemClock.uptimeMillis() - started));
            }
        } catch (IOException | RuntimeException | LinkageError error) {
            Log.e(TAG, "AI depth unavailable; using flat playback", error);
        } finally {
            synchronized (this) {
                failed = !valid;
                if (valid && !closed) resultConfig = config;
                busy = false;
            }
        }
    }

    private float prepareRgb() {
        rgb.rewind();
        float luma = 0;
        // GLES rows start at the bottom. The model uses top-first RGB in [0,1].
        for (int y = SIDE - 1; y >= 0; --y) {
            for (int x = 0; x < SIDE; ++x) {
                int pixel = (y * SIDE + x) * 4;
                float r = (rgba.get(pixel) & 255) / 255f;
                float g = (rgba.get(pixel + 1) & 255) / 255f;
                float b = (rgba.get(pixel + 2) & 255) / 255f;
                rgb.putFloat(r).putFloat(g).putFloat(b);
                luma += 0.213f * r + 0.715f * g + 0.072f * b;
            }
        }
        rgb.rewind();
        return luma / PIXELS;
    }

    private void normalize(long config, float luma) {
        int samples = 0;
        for (int i = 0; i < PIXELS; i += 17) {
            float value = logits.getFloat(i * Float.BYTES);
            if (Float.isFinite(value)) percentiles[samples++] = value;
        }
        if (samples == 0) throw new IllegalStateException("Empty ZipDepth depth map");
        Arrays.sort(percentiles, 0, samples);
        float low = percentiles[samples / 50];
        float high = percentiles[samples - 1 - samples / 50];
        boolean blend = smoothingConfig == config && Math.abs(luma - previousLuma) < 0.10f;
        for (int y = 0; y < SIDE; ++y) {
            for (int x = 0; x < SIDE; ++x) {
                int i = y * SIDE + x;
                float raw = logits.getFloat(i * Float.BYTES);
                float depth = high - low > 1e-5f && Float.isFinite(raw)
                        ? Math.min(1, Math.max(0, (raw - low) / (high - low))) : 0.5f;
                if (blend) depth = 0.55f * depth + 0.45f * smoothed[i];
                smoothed[i] = depth;
                map.put((SIDE - 1 - y) * SIDE + x, (byte) Math.round(255 * depth));
            }
        }
        smoothingConfig = config;
        previousLuma = luma;
    }

    synchronized void close() {
        closed = true;
        resultConfig = 0;
        worker.post(() -> {
            if (interpreter != null) interpreter.close();
        });
        thread.quitSafely();
    }
}
