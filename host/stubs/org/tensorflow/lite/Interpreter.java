package org.tensorflow.lite;

import java.nio.ByteBuffer;

// Compile-time API from the TensorFlow Lite classes already in the baseline APK.
public final class Interpreter {
    public static class Options {
        public native Options setNumThreads(int threads);
        public native Options setUseXNNPACK(boolean use);
    }
    public Interpreter(ByteBuffer model, Options options) {}
    public native void run(Object input, Object output);
    public native void close();
}
