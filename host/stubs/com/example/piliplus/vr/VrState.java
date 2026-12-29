package com.example.piliplus.vr;

import android.app.Activity;

// Compile-time declarations only; the implementation is pinned r15 DEX plus package_probe.py.
public final class VrState {
    public static volatile long mpvHandle;
    public static volatile boolean vrStarting;
    public static volatile boolean vrActive;
    public static boolean enterReleasedPlayer(Activity activity) { throw new AssertionError(); }
}
