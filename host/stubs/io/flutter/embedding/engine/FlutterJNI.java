// SPDX-License-Identifier: AGPL-3.0-only
// Compile-time declarations only. The implementation is in the pinned APK.
package io.flutter.embedding.engine;

public abstract class FlutterJNI {
    public abstract boolean isAttached();
    public abstract void dispatchEmptyPlatformMessage(String channel, int responseId);
}
