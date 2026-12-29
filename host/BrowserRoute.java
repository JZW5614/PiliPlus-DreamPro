// SPDX-License-Identifier: AGPL-3.0-only
// Compile-time declarations only. The pinned DEX implementation is BrowserRoute.smali.
package com.example.piliplus.browserprobe;

import android.view.Surface;
import android.view.View;

final class BrowserRoute {
    static native Object renderer(View view);
    static native Surface current(Object renderer);
    static native Object engine(Object renderer);
    static native boolean displayed(Object renderer);
    static native boolean replace(Object renderer, Surface expected, Surface next, int width, int height);
    static native void refreshViewport(View owner);
    static native void sendCinemaWake(Object renderer);
    static native void sendCinemaSceneUnavailable(Object renderer);
    static native void redraw(Object renderer);
    static native void disconnect(Object renderer, Surface expected);
}
