// SPDX-License-Identifier: AGPL-3.0-only
package com.example.piliplus.browserprobe;

import io.flutter.embedding.engine.FlutterJNI;

import android.Manifest;
import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.SurfaceTexture;
import android.graphics.drawable.ColorDrawable;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Looper;
import android.os.SystemClock;
import android.util.Log;
import android.view.InputDevice;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.View;
import android.view.ViewGroup;
import com.example.piliplus.vr.VrState;
import java.io.File;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.file.Files;
import java.security.MessageDigest;

public final class BrowserProbe {
    private static final String TAG = "DreamProBrowser";
    private static final float XR_DPR_MULTIPLIER = 1.25f;
    // Shared atlas layout: projection_geometry.h and dreampro_cinema.dart.
    private static final int CINEMA_WIDTH = 3664, CINEMA_PAGE_HEIGHT = 1920, CINEMA_EXTRA_ROWS = 1032;
    private static final Handler MAIN = new Handler(Looper.getMainLooper());
    private static final BrowserHandoff HANDOFF = new BrowserHandoff();
    private static final String POINTER_CHANNEL = "dreampro/cinema_pointer/";
    // Read by the XR worker. 0 = browse, 1 = playback, 3 = picker.
    private static volatile int cinemaPointerMode;
    private static final String SCENE_CHANNEL = "dreampro/cinema_scene/";
    private static final String DEPTH_CHANNEL = "dreampro/cinema_depth/";
    private static final String VIEWPORT_CHANNEL = "dreampro/cinema_viewport/";
    private static final String EFFECTS_CHANNEL = "dreampro/cinema_effects/";
    private static volatile long cinemaViewport;
    private static volatile int cinemaEffects;
    private static volatile boolean cinemaAmbient;
    private static final String MONADO = "org.freedesktop.monado.openxr_runtime.in_process";
    private static final String SXR_SHA = "c6ca6b141eefbad4f69c3d6d00368ebf3982fc0717d154032609e68c7eaa2bfe";
    private static volatile int cinemaScene;
    private static final String PLAYER_TICKET = "dreampro_r32_player_ticket";
    private static final int TEARDOWN_UNPROVEN = -32; // Also returned by nativeRun.
    private static Activity resumed;
    private static long generation, locateUntil;
    private static BrowserProbe active;
    private static Handler xrWorker; // Created and posted to only on MAIN.
    private static final Runnable TICK = BrowserProbe::tick;

    private final Activity activity;
    private final long ownerGeneration;
    private final View view;
    private final View flutterView;
    private final Object renderer;
    private final Surface original, target;
    private final SurfaceTexture texture;
    private final int width, height, pageHeight;

    // Volatile fields read by JNI on the XR worker. Routing and release are on MAIN.
    private volatile boolean stopRequested;
    private volatile int notifications;
    private volatile boolean xrPresented;
    // The XR worker invalidates queued events when it detects a cancel.
    private volatile int touchEpoch;
    private volatile int backEpoch;
    private volatile int wheelEpoch;
    private volatile int seekEpoch;
    private boolean wheelBurst; // Only the XR worker changes the burst state.
    private final Object moveLock = new Object();
    private BrowserProbeMove pendingMove;
    private long touchDownAt = -1, touchEventAt;
    private int touchId, movesDispatched, movesConsumed;
    private long maxDispatchDelay;
    private float touchX, touchY, downX, downY;
    private boolean switched, restart;
    private boolean densityLogged, viewportHeightLogged;
    private boolean speedBoostActive;
    private File sxrLibrary;
    // Four physical atlas edges (12 bits each), with a revision in the high bits.
    private volatile long cinemaDepthConfig;
    private int cinemaDepthRevision;
    private CinemaDepth cinemaDepth; // XR worker only.

    private static final class BrowserProbeMove {
        float u, v;
        long sampledAt;
    }

    private BrowserProbe(Activity activity, View view, Object renderer, Surface original) {
        this.activity = activity;
        ownerGeneration = generation;
        this.view = view;
        flutterView = (View) view.getParent();
        this.renderer = renderer;
        this.original = original;
        width = view.getWidth();
        pageHeight = view.getHeight();
        height = pageHeight + (width == CINEMA_WIDTH && pageHeight == CINEMA_PAGE_HEIGHT ? CINEMA_EXTRA_ROWS : 0);
        texture = new SurfaceTexture(false); // Detached, multi-buffer mode.
        try {
            texture.setDefaultBufferSize(width, height);
            texture.setOnFrameAvailableListener(s -> ++notifications, MAIN);
            target = new Surface(texture);
        } catch (RuntimeException e) {
            texture.release();
            throw e;
        }
    }

    public static void coverFlatContent(Activity activity) {
        if (activity.getIntent() != null && activity.getIntent().hasExtra("background_mode")) {
            Log.w(TAG, "r17 skipped cover for explicit Flutter background mode");
            return;
        }
        View content = activity.findViewById(android.R.id.content);
        ViewGroup container = content instanceof ViewGroup ? (ViewGroup) content : null;
        View flutter = container != null && container.getChildCount() == 1 ? container.getChildAt(0) : null;
        if (flutter == null || !flutter.getClass().getName().equals("yq") || flutter.getForeground() != null) {
            Log.w(TAG, "r17 skipped cover: unexpected Flutter content root");
            return;
        }
        // Cover only the flat Flutter subtree; leave its View and producer active and the runtime's view untouched.
        flutter.setForeground(new ColorDrawable(Color.BLACK));
            Log.i(TAG, "r17 covered flat Flutter content before first Activity draw");
    }

    public static void resume(Activity activity) {
        if (resumed == activity) return;
        resumed = activity;
        ++generation;
        scheduleLocate();
    }

    public static void pause(Activity activity) {
        if (resumed != activity) return;
        resumed = null;
        HANDOFF.cancel(activity);
        MAIN.removeCallbacks(TICK);
        if (active != null && active.activity == activity) active.stop("activity pause");
    }

    public static void postFlutterForegroundFallback(Activity owner, Runnable fallback) {
        // This and the lifecycle hooks run on MAIN. A normal return wins even
        // if the user leaves Flutter again before the delayed check fires.
        if (resumed != null || owner.isFinishing() || owner.isDestroyed()) return;
        final long scheduledGeneration = generation;
        MAIN.postDelayed(() -> {
            if (generation != scheduledGeneration || resumed != null
                    || owner.isFinishing() || owner.isDestroyed()) {
                Log.i(TAG, "Skipping stale Flutter foreground fallback");
                return;
            }
            fallback.run();
        }, 300);
    }

    public static boolean requestPlayer(Activity activity) {
        if (Looper.myLooper() != Looper.getMainLooper() || active == null || active.activity != activity
                || !active.acceptsXrInput() || !active.xrPresented || VrState.vrActive || VrState.vrStarting) return false;
        if (!HANDOFF.request(activity, VrState.mpvHandle)) return false;
        Log.i(TAG, "r32 handoff browser -> player requested");
        active.restart = true; // If the pending launch is cancelled, reacquire only after this worker ends.
        MAIN.removeCallbacks(TICK);
        active.stop("player handoff");
        return true;
    }

    private static boolean launchReleasedPlayer(Activity activity) {
        if (!HANDOFF.pendingFor(activity)) return false;
        if (resumed != activity || activity.isFinishing() || activity.isDestroyed() || active != null
                || VrState.vrActive || VrState.vrStarting) {
            HANDOFF.cancel(activity);
            return false;
        }
        final long ticket = HANDOFF.reserve(activity, VrState.mpvHandle);
        if (ticket == 0) {
            Log.w(TAG, "r32 handoff cancelled: mpv changed or XR teardown unproven");
            return false;
        }
        Log.i(TAG, "r32 browser released; starting player ticket=" + ticket);
        if (!VrState.enterReleasedPlayer(activity)) {
            HANDOFF.revokeUnclaimed(ticket);
            return false;
        }
        MAIN.postDelayed(() -> {
            if (!HANDOFF.revokeUnclaimed(ticket)) return;
            VrState.vrStarting = false;
            Log.w(TAG, "r32 unclaimed player ticket expired=" + ticket);
            if (resumed != null) scheduleLocate();
        }, 6000);
        return true;
    }

    public static void stampPlayerIntent(Intent intent) {
        intent.putExtra(PLAYER_TICKET, HANDOFF.ticket());
    }

    public static boolean claimPlayer(Activity activity) {
        Intent intent = activity.getIntent();
        boolean claimed = active == null && intent != null && HANDOFF.claim(activity,
                intent.getLongExtra(PLAYER_TICKET, 0), VrState.mpvHandle);
        Log.i(TAG, "r32 player ticket claimed=" + claimed);
        return claimed;
    }

    public static boolean beginPlayerXr(Activity activity) {
        boolean allowed = active == null && HANDOFF.beginPlayerXr(activity);
        Log.i(TAG, "r32 player XR create allowed=" + allowed);
        return allowed;
    }

    public static void endPlayerXr(Activity activity) {
        HANDOFF.endPlayerXr(activity);
        Log.i(TAG, "r32 player XR destroy returned");
    }

    public static void playerDestroyed(Activity activity) {
        if (!HANDOFF.playerDestroyed(activity)) return;
        Log.i(TAG, "r32 player Activity destroyed; browser allowed=" + !HANDOFF.blocksBrowser());
        if (resumed != null && !HANDOFF.blocksBrowser()) scheduleLocate();
    }

    private static void scheduleLocate() {
        if (HANDOFF.blocksBrowser()) return;
        locateUntil = SystemClock.uptimeMillis() + 12000;
        MAIN.removeCallbacks(TICK);
        MAIN.post(TICK);
    }

    private static View find(View view) {
        if (BrowserRoute.renderer(view) != null) return view;
        if (view instanceof ViewGroup) {
            ViewGroup group = (ViewGroup) view;
            for (int i = 0; i < group.getChildCount(); i++) {
                View found = find(group.getChildAt(i));
                if (found != null) return found;
            }
        }
        return null;
    }

    private static void tick() {
        Activity activity = resumed;
        if (activity == null || activity.isFinishing() || HANDOFF.blocksBrowser()) return;
        if (active != null) {
            if (!active.stopRequested && active.ownerGeneration != generation) {
                active.stop("activity replaced");
            } else if (!active.stopRequested && (!active.stillSized()
                    || (active.switched && BrowserRoute.current(active.renderer) != active.target))) {
                active.restart = true;
                active.stop("layout or Flutter target changed");
            }
            MAIN.postDelayed(TICK, 250);
            return;
        }
        if (android.os.Build.VERSION.SDK_INT < 29) {
            Log.e(TAG, "Probe requires API 29+");
            return;
        }
        View view = find(activity.getWindow().getDecorView());
        Object renderer = view == null ? null : BrowserRoute.renderer(view);
        Surface original = renderer == null ? null : BrowserRoute.current(renderer);
        if (!hasFullViewport(view)
                || original == null || !original.isValid() || !BrowserRoute.displayed(renderer)) {
            if (SystemClock.uptimeMillis() < locateUntil) MAIN.postDelayed(TICK, 100);
            else Log.e(TAG, "No live, displayed Flutter render surface within 12s");
            return;
        }
        try {
            System.loadLibrary("dreampro-browser");
            BrowserProbe probe = new BrowserProbe(activity, view, renderer, original);
            try { enqueueOnXrWorker(probe); }
            catch (RuntimeException e) { probe.release(); throw e; }
            active = probe;
            Log.i(TAG, "Located Flutter " + view.getClass().getName() + " "
                    + probe.width + "x" + probe.height + " display=" + view.getDisplay().getDisplayId());
            MAIN.postDelayed(TICK, 250);
        } catch (RuntimeException | LinkageError e) {
            Log.e(TAG, "Could not start browser probe", e);
        }
    }

    private boolean stillSized() {
        return view.isAttachedToWindow() && hasFullViewport(view)
                && view.getWidth() == width && view.getHeight() == pageHeight;
    }

    private static boolean hasFullViewport(View view) {
        if (view == null || !(view.getParent() instanceof View)) return false;
        View flutterView = (View) view.getParent();
        return view.getWidth() > 0 && view.getHeight() > 0 && view.getLeft() == 0 && view.getTop() == 0
                && flutterView.getWidth() == view.getWidth() && flutterView.getHeight() == view.getHeight();
    }

    private static BrowserProbe viewportOwner(View owner, int width, int height) {
        BrowserProbe probe = active;
        if (probe == null || owner != probe.flutterView || resumed != probe.activity
                || !probe.switched || probe.stopRequested || BrowserRoute.current(probe.renderer) != probe.target) {
            return null;
        }
        return width == probe.width && height == probe.pageHeight ? probe : null;
    }

    public static int browserHeight(View owner, int width, int height) {
        BrowserProbe probe = viewportOwner(owner, width, height);
        if (probe != null && !probe.viewportHeightLogged) {
            probe.viewportHeightLogged = true;
            Log.i(TAG, "r44 FlutterJNI viewport " + width + "x" + height + " -> " + width + "x" + probe.height);
        }
        return probe != null ? probe.height : height;
    }

    // The original SurfaceView can still report its normal size while Flutter is routed to XR.
    public static int browserSurfaceHeight(Object engine, int width, int height) {
        BrowserProbe probe = active;
        if (probe == null || resumed != probe.activity || !probe.switched || probe.stopRequested
                || probe.height == probe.pageHeight || width != probe.width || height != probe.pageHeight
                || BrowserRoute.engine(probe.renderer) != engine || BrowserRoute.current(probe.renderer) != probe.target) {
            return height;
        }
        Log.i(TAG, "r43 preserving XR surface size " + width + "x" + probe.height + " over flat resize");
        return probe.height;
    }

    public static void updatePointerMode(String channel) {
        if (channel != null && channel.startsWith(EFFECTS_CHANNEL)) {
            try {
                int effects = Integer.parseInt(channel.substring(EFFECTS_CHANNEL.length()));
                if (effects < 0 || effects > 63) return;
                cinemaEffects = effects;
                Log.i(TAG, "Cinema effects=" + effects);
            } catch (NumberFormatException ignored) {}
            return;
        }
        if (channel != null && channel.startsWith(VIEWPORT_CHANNEL)) {
            cinemaViewport = parseCinemaViewport(channel.substring(VIEWPORT_CHANNEL.length()));
            Log.i(TAG, "Cinema viewport=" + channel.substring(VIEWPORT_CHANNEL.length()));
            return;
        }
        if (channel != null && channel.startsWith(DEPTH_CHANNEL)) {
            BrowserProbe probe = active;
            if (probe != null && !probe.stopRequested && probe.height != probe.pageHeight) {
                probe.updateCinemaDepth(channel.substring(DEPTH_CHANNEL.length()));
            }
            return;
        }
        if (channel != null && channel.startsWith(SCENE_CHANNEL)) {
            switch (channel.substring(SCENE_CHANNEL.length())) {
                case "ambient/on":
                case "ambient/off":
                    cinemaAmbient = channel.endsWith("/on");
                    Log.i(TAG, "Cinema ambient=" + cinemaAmbient);
                    return;
                case "dark": cinemaScene = 0; break;
                case "theater": cinemaScene = 1; break;
                case "stars": cinemaScene = 2; break;
                case "room": cinemaScene = 3; break;
                default: return;
            }
            Log.i(TAG, "Cinema scene=" + cinemaScene);
            return;
        }
        if (channel == null || !channel.startsWith(POINTER_CHANNEL)) return;
        if (channel.equals(POINTER_CHANNEL + "playback")) cinemaPointerMode = 1;
        else if (channel.equals(POINTER_CHANNEL + "browse") || channel.equals(POINTER_CHANNEL + "picker")) {
            cinemaPointerMode = channel.equals(POINTER_CHANNEL + "picker") ? 3 : 0;
            cinemaViewport = 0;
            cinemaEffects = 0;
            if (active != null) active.cinemaDepthConfig = 0;
        }
        else return;
        Log.i(TAG, "Cinema pointer mode=" + cinemaPointerMode);
    }

    private static long parseCinemaViewport(String bounds) {
        if (bounds.equals("full")) return 0;
        String[] fields = bounds.split("/", -1);
        if (fields.length != 4) return 0;
        try {
            int left = Integer.parseInt(fields[0]);
            int top = Integer.parseInt(fields[1]);
            int right = Integer.parseInt(fields[2]);
            int bottom = Integer.parseInt(fields[3]);
            if (left < 0 || top < 0 || right > CINEMA_WIDTH || bottom > CINEMA_PAGE_HEIGHT
                    || right <= left || bottom <= top) return 0;
            return ((long) left << 36) | ((long) top << 24) | ((long) right << 12) | bottom;
        } catch (NumberFormatException ignored) {
            return 0;
        }
    }

    private void updateCinemaDepth(String request) {
        cinemaDepthConfig = 0;
        String[] fields = request.split("/", -1);
        if (fields.length != 5) return;
        try {
            int left = Integer.parseInt(fields[1]);
            int top = Integer.parseInt(fields[2]);
            int right = Integer.parseInt(fields[3]);
            int bottom = Integer.parseInt(fields[4]);
            if (left < 0 || top < 0 || right > width || bottom > pageHeight
                    || right - left < 64 || bottom - top < 64) return;
            long revision = (++cinemaDepthRevision & 0xffffL) << 48;
            cinemaDepthConfig = revision | ((long) left << 36) | ((long) top << 24)
                    | ((long) right << 12) | bottom;
            Log.i(TAG, "Cinema AI depth region=" + left + "," + top + "-" + right + "," + bottom);
        } catch (NumberFormatException ignored) {
            // Keep flat playback if Flutter's video geometry is unavailable.
        }
    }

    @SuppressWarnings("unused") // JNI XR worker.
    private boolean canSubmitCinemaDepth() {
        return cinemaDepth == null || cinemaDepth.ready();
    }

    @SuppressWarnings("unused") // JNI XR worker. The mapped buffer is valid only during this call.
    private void submitCinemaDepth(long config, ByteBuffer rgba) {
        if (config != cinemaDepthConfig || stopRequested) return;
        if (cinemaDepth == null) cinemaDepth = new CinemaDepth(activity.getAssets());
        cinemaDepth.submit(config, rgba);
    }

    @SuppressWarnings("unused") // JNI XR worker.
    private ByteBuffer takeCinemaDepth(long config) {
        return config == cinemaDepthConfig && cinemaDepth != null ? cinemaDepth.take(config) : null;
    }

    @SuppressWarnings("unused") // XR worker, when the room is selected.
    private boolean canUseCinemaCamera() {
        return activity.checkSelfPermission(Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED;
    }

    @SuppressWarnings("unused") // XR worker, once per second while SXR setup is pending.
    private int prepareCinemaSxr() {
        if (stopRequested) return -1;
        try {
            // Monado sets its active bridge loader on this XR worker during install.
            ClassLoader loader = Thread.currentThread().getContextClassLoader();
            if (loader == null || loader == activity.getClassLoader()) return 0;
            Class<?> sdk = Class.forName("com.qualcomm.sxrapi.SxrApi", false, loader);
            if (sdk.getClassLoader() != loader) return 0;
            if (sxrLibrary == null) {
                String nativeDir = activity.getPackageManager().getApplicationInfo(MONADO, 0).nativeLibraryDir;
                File library = new File(nativeDir, "libsxrapi.so");
                if (!SXR_SHA.equals(sxrLoadHash(library))) {
                    Log.w(TAG, "Cinema SXR: unrecognized runtime image");
                    return -1;
                }
                sxrLibrary = library;
            }
            if (!Boolean.TRUE.equals(sdk.getMethod("isNativeLoaded").invoke(null))) return 0;
            Log.i(TAG, "Cinema SXR: active Monado SXR is ready");
            return nativeInstallCinemaSxr(sdk, sxrLibrary.getPath()) ? 1 : -1;
        } catch (ReflectiveOperationException | IOException | PackageManager.NameNotFoundException | RuntimeException e) {
            Log.w(TAG, "Cinema SXR setup unavailable", e);
            return -1;
        }
    }

    // Check the loaded ELF segments, since the two supported SXR files have identical segments but different symbols.
    private static String sxrLoadHash(File library) throws IOException {
        byte[] bytes = Files.readAllBytes(library.toPath());
        ByteBuffer elf = ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN);
        if (elf.getInt(0) != 0x464c457f || elf.get(4) != 2 || elf.get(5) != 1) return "";
        int table = Math.toIntExact(elf.getLong(32));
        int stride = Short.toUnsignedInt(elf.getShort(54));
        int end = Math.addExact(table, stride * Short.toUnsignedInt(elf.getShort(56)));
        if (stride < 56 || table < 64 || end > bytes.length) return "";
        MessageDigest digest;
        try {
            digest = MessageDigest.getInstance("SHA-256");
        } catch (java.security.NoSuchAlgorithmException e) {
            throw new IllegalStateException(e);
        }
        ByteBuffer metadata = ByteBuffer.allocate(16).order(ByteOrder.LITTLE_ENDIAN);
        for (int index = table; index < end; index += stride) {
            if (elf.getInt(index) != 1) continue;
            int offset = Math.toIntExact(elf.getLong(index + 8));
            int skip = offset == 0 ? end : 0;
            int length = Math.toIntExact(elf.getLong(index + 32)) - skip;
            metadata.putLong(0, elf.getLong(index + 16) + skip);
            metadata.putLong(8, length);
            digest.update(metadata.array());
            digest.update(bytes, Math.addExact(offset, skip), length);
        }
        StringBuilder hex = new StringBuilder(64);
        for (byte value : digest.digest()) {
            hex.append(Character.forDigit((value >>> 4) & 15, 16));
            hex.append(Character.forDigit(value & 15, 16));
        }
        return hex.toString();
    }

    @SuppressWarnings("unused") // JNI worker callback.
    private void onCinemaCameraFailed() {
        MAIN.post(() -> {
            if (!acceptsXrInput() || cinemaScene != 3) return;
            cinemaScene = 0;
            BrowserRoute.sendCinemaSceneUnavailable(renderer);
        });
    }

    private static native boolean nativeInstallCinemaSxr(Class<?> sdk, String library);

    public static float browserDensity(View owner, float density, int physicalWidth, int physicalHeight) {
        BrowserProbe probe = viewportOwner(owner, physicalWidth, physicalHeight);
        if (probe == null) return density;
        float scaled = density * XR_DPR_MULTIPLIER;
        if (!probe.densityLogged) {
            probe.densityLogged = true;
            Log.i(TAG, "r28 browser viewport DPR " + density + " -> " + scaled
                    + " physical=" + physicalWidth + "x" + physicalHeight + " producer=" + probe.width + "x" + probe.height);
        }
        return scaled;
    }

    private static void enqueueOnXrWorker(BrowserProbe probe) {
        if (xrWorker == null) {
            // r32/r33 crashed in pthread TLS finalizers after XR cleanup. Keep one
            // process-lifetime looper; no session or Activity lives in the idle queue.
            HandlerThread thread = new HandlerThread("DreamProBrowserXR");
            thread.start();
            Looper looper = thread.getLooper();
            if (looper == null) throw new IllegalStateException("XR worker failed to start");
            xrWorker = new Handler(looper);
        }
        if (!xrWorker.post(probe::run)) throw new IllegalStateException("XR worker stopped");
    }

    private void run() {
        Log.i(TAG, "r34 reusable XR worker begin tid=" + android.os.Process.myTid());
        int code = TEARDOWN_UNPROVEN;
        try { code = nativeRun(activity, texture, width, height, pageHeight); }
        catch (RuntimeException | LinkageError e) { Log.e(TAG, "XR worker failed", e); }
        finally {
            if (cinemaDepth != null) {
                cinemaDepth.close();
                cinemaDepth = null;
            }
            final int result = code;
            Log.i(TAG, "r34 reusable XR worker released task tid=" + android.os.Process.myTid() + " code=" + result);
            MAIN.post(() -> done(result));
        }
    }

    @SuppressWarnings("unused") // First successful, nonempty XR submission.
    private void onFirstPresented() { xrPresented = true; }

    @SuppressWarnings("unused") // JNI worker callback, before Flutter starts producing.
    private void onConsumerReady() {
        MAIN.post(() -> {
            if (stopRequested || resumed != activity || !stillSized()
                    || BrowserRoute.current(renderer) != original || !original.isValid()) {
                stop("stale original target");
                return;
            }
            try {
                switched = BrowserRoute.replace(renderer, original, target, width, height);
                if (!switched) stop("renderer detached before switch");
                else {
                    BrowserRoute.refreshViewport(flutterView);
                    Log.i(TAG, "Flutter target switched to independent SurfaceTexture " + width + "x" + height);
                    MAIN.postDelayed(this::sampleRedraw, 3000);
                    MAIN.postDelayed(this::sampleRedraw, 6000);
                }
            } catch (RuntimeException e) {
                Log.e(TAG, "Flutter target switch failed", e);
                stop("switch exception");
            }
        });
    }

    @SuppressWarnings("unused") // XR worker callback; Flutter touch dispatch runs on MAIN.
    private void onXrTouch(int action, int id, float u, float v, long sampledAt) {
        if (action == MotionEvent.ACTION_CANCEL) ++touchEpoch;
        final int epoch = touchEpoch;
        synchronized (moveLock) {
            if (action == MotionEvent.ACTION_MOVE) {
                final boolean post = pendingMove == null;
                final BrowserProbeMove move = post ? new BrowserProbeMove() : pendingMove;
                move.u = u;
                move.v = v;
                move.sampledAt = sampledAt;
                if (!post) return;
                pendingMove = move;
                MAIN.post(() -> {
                    synchronized (moveLock) {
                        if (pendingMove == move) pendingMove = null;
                    }
                    deliverTouch(epoch, MotionEvent.ACTION_MOVE, id, move.u, move.v, move.sampledAt);
                });
                return;
            }
            // A later drag must not update a MOVE queued ahead of this boundary.
            pendingMove = null;
        }
        MAIN.post(() -> deliverTouch(epoch, action, id, u, v, sampledAt));
    }

    private boolean acceptsXrInput() {
        return active == this && resumed == activity && !activity.isFinishing() && !activity.isDestroyed()
                && switched && !stopRequested && stillSized() && BrowserRoute.current(renderer) == target;
    }

    @SuppressWarnings({"unused", "deprecation"}) // XR worker callback.
    private void onXrBack(boolean pressed) {
        if (!pressed) {
            ++backEpoch;
            return;
        }
        final int epoch = backEpoch;
        MAIN.post(() -> {
            if (epoch != backEpoch || !acceptsXrInput()) return;
            cancelTouch();
            Log.i(TAG, "r31 Flutter right B -> onBackPressed");
            activity.onBackPressed();
        });
    }

    @SuppressWarnings("unused") // XR worker callback; pointer signals run on MAIN.
    private void onXrWheel(float delta, float u, float v, long sampledAt) {
        if (delta == 0) {
            ++wheelEpoch;
            wheelBurst = false;
            return;
        }
        final boolean first = !wheelBurst;
        wheelBurst = true;
        final int epoch = wheelEpoch;
        MAIN.post(() -> {
            final long now = SystemClock.uptimeMillis();
            if (epoch != wheelEpoch || touchDownAt >= 0 || now - sampledAt > 130 || !acceptsXrInput()) return;
            try {
                boolean consumed = dispatchScroll(MotionEvent.AXIS_VSCROLL, delta, u, v, now, sampledAt);
                if (first) Log.i(TAG, "r31 Flutter wheel delta=" + delta + " consumed=" + consumed);
            } catch (RuntimeException e) {
                if (first) Log.e(TAG, "Flutter wheel dispatch failed", e);
            }
        });
    }

    @SuppressWarnings("unused") // XR worker sends one flick, or invalidates pending input on focus loss.
    private void onXrSeek(int direction, long sampledAt) {
        if (direction == 0) {
            ++seekEpoch;
            return;
        }
        final int epoch = seekEpoch;
        MAIN.post(() -> {
            final long now = SystemClock.uptimeMillis();
            if (epoch != seekEpoch || touchDownAt >= 0 || now - sampledAt > 130 || !acceptsXrInput()) return;
            try {
                // Android's scroll sign is opposite Flutter's scrollDelta. Target the video,
                // not the ray hit, so this also works while aiming away or at the controls.
                boolean consumed = dispatchScroll(MotionEvent.AXIS_HSCROLL, -direction, 0.5f, 0.42f, now, sampledAt);
                Log.i(TAG, "r40 Flutter horizontal flick direction=" + direction + " consumed=" + consumed);
            } catch (RuntimeException e) {
                Log.e(TAG, "Flutter horizontal flick dispatch failed", e);
            }
        });
    }

    @SuppressWarnings("unused") // JNI worker callback.
    private void onXrSpeedBoost(boolean held) {
        MAIN.post(() -> {
            if (held && (cinemaPointerMode != 1 || !acceptsXrInput())) return;
            setSpeedBoost(held);
        });
    }

    private void setSpeedBoost(boolean held) {
        if (speedBoostActive == held) return;
        speedBoostActive = held;
        FlutterJNI flutter = (FlutterJNI) BrowserRoute.engine(renderer);
        if (flutter.isAttached()) {
            flutter.dispatchEmptyPlatformMessage(
                    held ? "dreampro/cinema_speed/start" : "dreampro/cinema_speed/stop", 0);
            Log.i(TAG, "Cinema stick speed held=" + held);
        }
    }

    private boolean dispatchScroll(int axis, float delta, float u, float v, long now, long sampledAt) {
        final long when = Math.max(0, Math.min(now, sampledAt));
        MotionEvent.PointerProperties mouse = new MotionEvent.PointerProperties();
        mouse.id = 1;
        mouse.toolType = MotionEvent.TOOL_TYPE_MOUSE;
        MotionEvent.PointerCoords point = new MotionEvent.PointerCoords();
        point.x = Math.min(width - 1f, u * width);
        point.y = Math.min(height - 1f, v * height);
        point.setAxisValue(axis, delta);
        MotionEvent event = MotionEvent.obtain(when, when, MotionEvent.ACTION_SCROLL, 1,
                new MotionEvent.PointerProperties[]{mouse}, new MotionEvent.PointerCoords[]{point},
                0, 0, 1f, 1f, 0, 0, InputDevice.SOURCE_MOUSE, 0);
        try {
            return flutterView.onGenericMotionEvent(event);
        } finally {
            event.recycle();
        }
    }

    private void deliverTouch(int epoch, int action, int id, float u, float v, long sampledAt) {
        if (epoch != touchEpoch) return;
        if (action == MotionEvent.ACTION_CANCEL || !acceptsXrInput()) {
            cancelTouch();
            return;
        }
        final long now = SystemClock.uptimeMillis();
        if (action == MotionEvent.ACTION_DOWN) {
            cancelTouch();
            touchId = id;
            touchDownAt = touchEventAt = Math.max(0, Math.min(now, sampledAt));
            movesDispatched = movesConsumed = 0;
            maxDispatchDelay = 0;
        } else if (touchDownAt < 0 || touchId != id) {
            return;
        }
        touchEventAt = Math.max(touchEventAt, Math.min(now, sampledAt));
        maxDispatchDelay = Math.max(maxDispatchDelay, now - touchEventAt);
        touchX = Math.max(0f, Math.min(width - 1f, u * width));
        touchY = Math.max(0f, Math.min(height - 1f, v * height));
        if (action == MotionEvent.ACTION_DOWN) {
            downX = touchX;
            downY = touchY;
        }
        dispatchTouch(action);
    }

    private void cancelTouch() {
        if (touchDownAt >= 0) {
            touchEventAt = SystemClock.uptimeMillis();
            dispatchTouch(MotionEvent.ACTION_CANCEL);
        }
    }

    private void dispatchTouch(int action) {
        final long downAt = touchDownAt;
        if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) touchDownAt = -1;
        MotionEvent.PointerProperties finger = new MotionEvent.PointerProperties();
        finger.id = 0;
        finger.toolType = MotionEvent.TOOL_TYPE_FINGER;
        MotionEvent.PointerCoords point = new MotionEvent.PointerCoords();
        point.x = touchX;
        point.y = touchY;
        point.pressure = action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL ? 0 : 1;
        point.size = 1;
        MotionEvent event = MotionEvent.obtain(downAt, touchEventAt, action, 1,
                new MotionEvent.PointerProperties[]{finger}, new MotionEvent.PointerCoords[]{point},
                0, 0, 1f, 1f, 0, 0, InputDevice.SOURCE_TOUCHSCREEN, 0);
        try {
            if (action == MotionEvent.ACTION_MOVE) ++movesDispatched;
            final boolean consumed = flutterView.onTouchEvent(event);
            if (action == MotionEvent.ACTION_MOVE) {
                if (consumed) ++movesConsumed;
            } else {
                Log.i(TAG, "r31 Flutter touch id=" + touchId + " " + MotionEvent.actionToString(action)
                        + " xy=" + Math.round(downX) + "," + Math.round(downY)
                        + "->" + Math.round(touchX) + "," + Math.round(touchY)
                        + " dispatched=" + movesDispatched + " movesConsumed=" + movesConsumed
                        + " consumed=" + consumed + " ms=" + (touchEventAt - downAt)
                        + " maxDispatchDelayMs=" + maxDispatchDelay);
            }
            if (action == MotionEvent.ACTION_DOWN && !consumed) touchDownAt = -1;
        } catch (RuntimeException e) {
            touchDownAt = -1;
            Log.e(TAG, "Flutter touch dispatch failed", e);
        } finally {
            event.recycle();
        }
    }

    private void sampleRedraw() {
        if (stopRequested || resumed != activity || BrowserRoute.current(renderer) != target) return;
        Log.i(TAG, "Requesting diagnostic Flutter redraw; prior notifications=" + notifications);
        BrowserRoute.redraw(renderer);
    }

    private void restore() {
        if (BrowserRoute.current(renderer) != target) return;
        try {
            int w = Math.max(1, view.getWidth()), h = Math.max(1, view.getHeight());
            if (view.isAttachedToWindow() && original.isValid()
                    && BrowserRoute.replace(renderer, target, original, w, h)) {
                Log.i(TAG, "Restored original Flutter target");
            } else {
                BrowserRoute.disconnect(renderer, target);
            }
        } catch (RuntimeException e) {
            Log.e(TAG, "Flutter target restore failed", e);
            try { BrowserRoute.disconnect(renderer, target); }
            catch (RuntimeException detach) { Log.e(TAG, "Flutter target disconnect failed", detach); }
        }
    }

    private void stop(String reason) {
        if (stopRequested) return;
        cancelTouch();
        setSpeedBoost(false);
        switched = false;
        restore();
        if (densityLogged && flutterView.isAttachedToWindow()) {
            try {
                BrowserRoute.refreshViewport(flutterView);
                Log.i(TAG, "Requested original Flutter viewport DPR");
            } catch (RuntimeException e) {
                Log.e(TAG, "Flutter viewport restore failed", e);
            }
        }
        stopRequested = true;
        Log.i(TAG, "Stop requested: " + reason);
    }

    private void release() {
        texture.setOnFrameAvailableListener(null);
        target.release();
        texture.release();
    }

    private void done(int code) {
        stop("worker returned");
        release();
        if (active == this) active = null;
        Log.i(TAG, "Browser task ended code=" + code + " notifications=" + notifications);
        MAIN.removeCallbacks(TICK);
        if (code == TEARDOWN_UNPROVEN) {
            HANDOFF.cancel(activity);
            HANDOFF.markUncertain();
            Log.e(TAG, "r32 XR teardown unproven; blocking new XR sessions for this process");
            return;
        }
        if (HANDOFF.pendingFor(activity) && BrowserRoute.current(renderer) == target) {
            HANDOFF.cancel(activity);
            Log.e(TAG, "r32 handoff cancelled: Flutter target not restored");
        }
        if (launchReleasedPlayer(activity)) return;
        if (resumed != null && (restart || ownerGeneration != generation)) scheduleLocate();
    }

    private native int nativeRun(Activity activity, SurfaceTexture texture, int width, int height, int pageHeight);
}
