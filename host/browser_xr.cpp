// SPDX-License-Identifier: AGPL-3.0-only
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <jni.h>
#define XR_USE_PLATFORM_ANDROID
#define XR_USE_GRAPHICS_API_OPENGL_ES
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include "browser_input.h"
#include "cinema_ambient.h"
#include "cinema_danmaku.h"
#include "cinema_panorama.h"
#include "cinema_scene.h"
#include "sxr/cinema_sxr.h"
#include <android/log.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <dlfcn.h>
#include <link.h>
#include <string_view>
#include <thread>
#include <time.h>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
double ms(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }
constexpr char kTag[] = "DreamProBrowser";
constexpr float kQuadDistance = 3.25f;
constexpr float kBrowserPanelWidth = 5.6f;
constexpr jint kTeardownUnproven = -32; // BrowserProbe.java.

constexpr uint32_t eyeExtent(uint32_t recommended, uint32_t viewMax, uint32_t deviceMax, bool clear) {
    const auto requested = clear ? (uint64_t{recommended} * 5 + 2) / 4 : recommended;
    return uint32_t(std::min({requested, uint64_t{viewMax}, uint64_t{deviceMax}}));
}

static_assert(eyeExtent(1465, 3664, 8192, true) == 1831 && eyeExtent(1536, 3840, 8192, true) == 1920);
static_assert(eyeExtent(1465, 3664, 8192, false) == 1465 && eyeExtent(1536, 3840, 8192, false) == 1536);
static_assert(eyeExtent(1536, 1800, 8192, true) == 1800 && eyeExtent(1536, 3840, 1700, true) == 1700);
static_assert(eyeExtent(0, 3664, 8192, true) == 0);
#define INFO(...) __android_log_print(ANDROID_LOG_INFO, kTag, __VA_ARGS__)
#define ERR(...) __android_log_print(ANDROID_LOG_ERROR, kTag, __VA_ARGS__)

constexpr bool isDreamProMonado(std::string_view path) {
    constexpr std::string_view root = "/data/app/org.freedesktop.monado.openxr_runtime.in_process-";
    constexpr std::string_view leaf = "/lib/arm64/libopenxr_monado.so";
    if (path.substr(0, root.size()) != root) return false;
    const auto slash = path.find('/', root.size());
    return slash != std::string_view::npos && slash > root.size() && path.substr(slash) == leaf;
}

static_assert(isDreamProMonado("/data/app/org.freedesktop.monado.openxr_runtime.in_process-test==/lib/arm64/libopenxr_monado.so"));
static_assert(!isDreamProMonado("/data/app/org.freedesktop.monado.openxr_runtime.in_process-test==/lib/arm64/libsxrapi.so"));
static_assert(!isDreamProMonado("/data/app/com.example.other-test==/lib/arm64/libopenxr_monado.so"));

struct RuntimeMapping {
    uintptr_t base = 0;
    unsigned count = 0;
    char path[512] = {};
};

RuntimeMapping findDreamProMonado() {
    RuntimeMapping mapping;
    dl_iterate_phdr([](dl_phdr_info* entry, size_t, void* opaque) -> int {
        if (!entry->dlpi_name || !isDreamProMonado(entry->dlpi_name)) return 0;
        auto& result = *static_cast<RuntimeMapping*>(opaque);
        ++result.count;
        const auto length = std::strlen(entry->dlpi_name);
        if (result.count == 1 && length < sizeof(result.path)) {
            result.base = entry->dlpi_addr;
            std::memcpy(result.path, entry->dlpi_name, length + 1);
        }
        return 0;
    }, &mapping);
    return mapping;
}

uintptr_t pinDreamProMonado() {
    // r32 crashed in thread-local finalization after loader unload. Keep this exact
    // broker-loaded image mapped until process exit, not an XR instance or session.
    static const uintptr_t pinned = []() -> uintptr_t {
        const auto mapped = findDreamProMonado();
        if (mapped.count != 1 || !mapped.base) {
            ERR("r33 cannot identify broker-loaded Monado mapping count=%u", mapped.count);
            return 0;
        }
        void* handle = dlopen(mapped.path, RTLD_NOLOAD | RTLD_NOW | RTLD_LOCAL);
        if (!handle) {
            const char* detail = dlerror();
            ERR("r33 cannot retain existing Monado image: %s", detail ? detail : "unknown");
            return 0;
        }
        const void* negotiate = dlsym(handle, "xrNegotiateLoaderRuntimeInterface");
        Dl_info symbol{};
        if (!negotiate || !dladdr(negotiate, &symbol)
                || reinterpret_cast<uintptr_t>(symbol.dli_fbase) != mapped.base) {
            ERR("r33 retained image does not match broker-loaded Monado");
            dlclose(handle);
            return 0;
        }
        INFO("r33 pinned existing Monado image in this process");
        return mapped.base; // Deliberately never dlclose this verified reference.
    }();
    return pinned;
}

constexpr XrPosef quadPoseInLocal(const XrPosef& view) {
    const auto& q = view.orientation;
    // Rotate the view's -Z offset into LOCAL and keep the initial view orientation.
    const XrVector3f offset{
        -2.0f * kQuadDistance * (q.x * q.z + q.w * q.y),
        -2.0f * kQuadDistance * (q.y * q.z - q.w * q.x),
        -kQuadDistance * (1.0f - 2.0f * (q.x * q.x + q.y * q.y)),
    };
    return {q, {view.position.x + offset.x, view.position.y + offset.y, view.position.z + offset.z}};
}

static_assert(quadPoseInLocal({{0, 0, 0, 1}, {0, 1, 0}}).position.z == -kQuadDistance);
static_assert(quadPoseInLocal({{0, 1, 0, 0}, {0, 1, 0}}).position.z == kQuadDistance);

bool xrOk(XrResult result, const char* operation) {
    if (result == XR_SUCCESS) return true;
    ERR("%s=%d", operation, int(result));
    return false;
}
#define XR_OK(call) xrOk((call), #call)

bool jniOk(JNIEnv* env, const char* operation) {
    if (!env->ExceptionCheck()) return true;
    ERR("Java exception: %s", operation);
    env->ExceptionDescribe();
    env->ExceptionClear();
    return false;
}

GLuint compile(GLenum type, const char* source) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok) return shader;
    char log[1024] = {};
    glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
    ERR("Shader compile: %s", log);
    glDeleteShader(shader);
    return 0;
}

// One worker owns EGL, SurfaceTexture consumption, and every handle in this session.
struct Probe {
    JNIEnv* env;
    jobject host, activity, texture;
    int producerW, producerH, pageRows;
    jclass hostClass = nullptr;
    jfieldID pointerModeField = nullptr;
    jfieldID viewportField = nullptr;
    jfieldID sceneField = nullptr;
    jfieldID effectsField = nullptr, ambientField = nullptr;
    jmethodID prepareSxr = nullptr, cameraPermission = nullptr, cameraFailed = nullptr;
    jfieldID depthField = nullptr;
    jmethodID depthReady = nullptr, submitDepth = nullptr, takeDepth = nullptr;
    static constexpr int depthSide = 256;
    static constexpr int depthPixels = depthSide * depthSide;
    GLuint depthMap = 0, depthCapture = 0, depthFbo = 0, depthPbo = 0;
    GLsync depthFence = nullptr;
    GLint depthRectUniform = -1, depthWarpUniform = -1;
    jlong depthConfig = 0, captureConfig = 0;
    uint64_t depthFrame = 0, validDepthFrame = 0;
    Clock::time_point nextDepthCapture{}, depthCapturedAt{};
    Clock::time_point validDepthAt{};
    bool depthValid = false, depthFailed = false;
    Clock::time_point nextSxrAttempt{};
    Clock::time_point cameraStart{};
    unsigned sxrAttempts = 0;
    bool sxrReady = false, sxrUnavailable = false;
    bool cameraChecked = false, cameraUnavailable = false;
    browser_input::CinemaMode pointerMode = browser_input::CinemaMode::Browse;
    browser_input::CinemaVisibility visibility;
    jfieldID stop = nullptr, notificationCount = nullptr;
    jmethodID ready = nullptr, firstPresented = nullptr, touchCallback = nullptr, attach = nullptr, detach = nullptr;
    jmethodID backCallback = nullptr, wheelCallback = nullptr, seekCallback = nullptr, speedBoostCallback = nullptr;
    jmethodID update = nullptr, timestamp = nullptr, matrix = nullptr;
    jfloatArray jmatrix = nullptr;
    GLfloat uvTransform[16] = {};
    bool attached = false, begun = false, srgb = false, presentedOnce = false;
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLConfig config = nullptr;
    EGLContext context = EGL_NO_CONTEXT;
    EGLSurface pbuffer = EGL_NO_SURFACE;
    bool eglInitialized = false;
    GLuint oes = 0, program = 0, fbo = 0, vao = 0;
    GLuint source = 0, projectProgram = 0, rayProgram = 0;
    GLint uvUniform = -1, clipUniform = -1, cursorUniform = -1, sourceRectUniform = -1;
    GLint panelMaskUniform = -1, maskPaddingUniform = -1;
    GLint rayClipUniform = -1, rayColorUniform = -1;
    GLuint sceneProgram = 0;
    GLint sceneOrigin = -1, sceneBasis = -1, sceneFov = -1, sceneMode = -1;
    bool sceneShaderFailed = false;
    GLuint panoramaProgram = 0;
    GLint panoramaBasis = -1, panoramaFov = -1, panoramaRect = -1;
    GLint panoramaProjection = -1;
    bool panoramaShaderFailed = false;
    GLuint ambientSampleProgram = 0, ambientGlowProgram = 0, danmakuProgram = 0;
    std::array<GLuint, 7> ambientTargets{};
    bool ambientFailed = false, danmakuFailed = false;
    unsigned ambientHistory = 0;
    Clock::time_point lastAmbientSample{};
    struct {
        GLint videoRect, aspect, pass, offset, alpha, maxLumaDelta, reset;
    } ambientSampleUniforms{};
    struct {
        GLint origin, basis, fov, size, passthrough;
    } ambientGlowUniforms{};
    struct {
        GLint origin, basis, fov, rect, radius, height;
    } danmakuUniforms{};
    XrInstance instance = XR_NULL_HANDLE;
    uintptr_t runtimeBase = 0;
    XrSystemId system = XR_NULL_SYSTEM_ID;
    XrSession session = XR_NULL_HANDLE;
    XrSpace viewSpace = XR_NULL_HANDLE, localSpace = XR_NULL_HANDLE;
    XrPosef localQuad{}, homeQuad{};
    XrActionSet browserActions = XR_NULL_HANDLE;
    XrAction aimAction = XR_NULL_HANDLE, triggerAction = XR_NULL_HANDLE, squeezeAction = XR_NULL_HANDLE;
    XrAction backAction = XR_NULL_HANDLE, stickAction = XR_NULL_HANDLE;
    XrSpace aimSpace = XR_NULL_HANDLE;
    XrPath rightHand = XR_NULL_PATH, loggedProfile = XR_NULL_PATH;
    bool inputEnabled = false, inputWasUsable = false, profileLogged = false;
    bool aimLogged = false, aimWasActive = false, aimWasTracked = false, selectWasHigh = false;
    XrSpaceLocationFlags previousAimFlags = 0;
    browser_input::Gesture gesture;
    browser_input::TouchMotion touchMotion;
    browser_input::BackPress backPress;
    browser_input::GrabGate grab;
    browser_input::StickGate stickGate;
    browser_input::SeekFlick seekFlick;
    browser_input::SpeedBoost speedBoost;
    browser_input::TriggerWake triggerWake;
    bool seekWasUsable = false;
    struct InputSample {
        XrPosef aim{};
        bool aimTracked = false, triggerActive = false, squeezeActive = false, stickActive = false;
        float trigger = 0, squeeze = 0, stickX = 0, stickY = 0;
    } input;
    float panelScale = 1.0f, basePanelW = 0, basePanelH = 0, grabDepth = 0;
    XrVector3f grabStartRay{};
    browser_input::PanelOrbit grabOrbit;
    XrTime lastGrabTime = 0;
    bool wheelSending = false, stickLogged = false, stickWasActive = false;
    jlong lastWheelMs = 0;
    bool backSampleValid = false, backDown = false, backWasUsable = false;
    bool backLogged = false, backWasActive = false;
    browser_input::Hit cursor, lastMove;
    browser_input::PanelHit panelCursor;
    std::array<browser_geometry::Panel, 2> panels{};
    bool showDock = false;
    jlong firstFocusedDockAt = -1;
    jint gestureId = 0;
    int touchPanel = -1;
    bool gestureOpen = false;
    unsigned moveSamples = 0, movesSent = 0;
    jlong gestureStartMs = 0;
    bool anchored = false, waitingLogged = false;
    struct Eye {
        XrSwapchain chain = XR_NULL_HANDLE;
        std::vector<XrSwapchainImageOpenGLESKHR> images;
        XrExtent2Di extent{};
        uint32_t index = 0;
        bool acquired = false, waited = false;
    };
    std::array<Eye, 2> eyes;
    std::array<XrCompositionLayerProjectionView, 2> projectionViews{};
    XrSessionState state = XR_SESSION_STATE_UNKNOWN;
    int drained = 0;
    float panelW = 0, panelH = 0;
    jlong lastTs = 0;
    uint64_t newFrames = 0, blittedFrame = 0, submitted = 0, timeouts = 0, invalidViews = 0;
    XrViewStateFlags lastViewFlags = 0;

    bool initJni() {
        hostClass = env->GetObjectClass(host);
        auto texClass = env->GetObjectClass(texture);
        stop = env->GetFieldID(hostClass, "stopRequested", "Z");
        notificationCount = env->GetFieldID(hostClass, "notifications", "I");
        ready = env->GetMethodID(hostClass, "onConsumerReady", "()V");
        firstPresented = env->GetMethodID(hostClass, "onFirstPresented", "()V");
        touchCallback = env->GetMethodID(hostClass, "onXrTouch", "(IIFFJ)V");
        backCallback = env->GetMethodID(hostClass, "onXrBack", "(Z)V");
        wheelCallback = env->GetMethodID(hostClass, "onXrWheel", "(FFFJ)V");
        seekCallback = env->GetMethodID(hostClass, "onXrSeek", "(IJ)V");
        speedBoostCallback = env->GetMethodID(hostClass, "onXrSpeedBoost", "(Z)V");
        pointerModeField = env->GetStaticFieldID(hostClass, "cinemaPointerMode", "I");
        viewportField = env->GetStaticFieldID(hostClass, "cinemaViewport", "J");
        sceneField = env->GetStaticFieldID(hostClass, "cinemaScene", "I");
        effectsField = env->GetStaticFieldID(hostClass, "cinemaEffects", "I");
        ambientField = env->GetStaticFieldID(hostClass, "cinemaAmbient", "Z");
        prepareSxr = env->GetMethodID(hostClass, "prepareCinemaSxr", "()I");
        cameraPermission = env->GetMethodID(hostClass, "canUseCinemaCamera", "()Z");
        cameraFailed = env->GetMethodID(hostClass, "onCinemaCameraFailed", "()V");
        depthField = env->GetFieldID(hostClass, "cinemaDepthConfig", "J");
        depthReady = env->GetMethodID(hostClass, "canSubmitCinemaDepth", "()Z");
        submitDepth = env->GetMethodID(hostClass, "submitCinemaDepth", "(JLjava/nio/ByteBuffer;)V");
        takeDepth = env->GetMethodID(hostClass, "takeCinemaDepth", "(J)Ljava/nio/ByteBuffer;");
        attach = env->GetMethodID(texClass, "attachToGLContext", "(I)V");
        detach = env->GetMethodID(texClass, "detachFromGLContext", "()V");
        update = env->GetMethodID(texClass, "updateTexImage", "()V");
        timestamp = env->GetMethodID(texClass, "getTimestamp", "()J");
        matrix = env->GetMethodID(texClass, "getTransformMatrix", "([F)V");
        jmatrix = env->NewFloatArray(16);
        return jniOk(env, "resolve probe JNI") && stop && notificationCount && ready && firstPresented && touchCallback && backCallback && wheelCallback && seekCallback && pointerModeField && attach && detach
            && update && timestamp && matrix && jmatrix && sceneField && viewportField && speedBoostCallback
            && prepareSxr && cameraPermission && cameraFailed
            && depthField && depthReady && submitDepth && takeDepth && effectsField && ambientField;
    }

    bool initXr() {
        JavaVM* vm = nullptr;
        if (env->GetJavaVM(&vm) != JNI_OK) return false;
        PFN_xrVoidFunction fn = nullptr;
        if (!XR_OK(xrGetInstanceProcAddr(XR_NULL_HANDLE, "xrInitializeLoaderKHR", &fn)) || !fn) return false;
        XrLoaderInitInfoAndroidKHR loader{XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR};
        loader.applicationVM = vm;
        loader.applicationContext = activity;
        if (!XR_OK(reinterpret_cast<PFN_xrInitializeLoaderKHR>(fn)(
                reinterpret_cast<const XrLoaderInitInfoBaseHeaderKHR*>(&loader)))) return false;

        const char* extensions[] = {XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME,
                                    XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME};
        XrInstanceCreateInfoAndroidKHR androidInfo{XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR};
        androidInfo.applicationVM = vm;
        androidInfo.applicationActivity = activity;
        XrInstanceCreateInfo info{XR_TYPE_INSTANCE_CREATE_INFO};
        info.next = &androidInfo;
        std::strcpy(info.applicationInfo.applicationName, "PiliPlus Browser Probe");
        info.applicationInfo.applicationVersion = 22;
        std::strcpy(info.applicationInfo.engineName, "PiliPlus");
        info.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
        info.enabledExtensionCount = 2;
        info.enabledExtensionNames = extensions;
        if (!XR_OK(xrCreateInstance(&info, &instance))) return false;
        runtimeBase = pinDreamProMonado();
        if (!runtimeBase) return false; // Never create a session without the verified pin.
        XrInstanceProperties props{XR_TYPE_INSTANCE_PROPERTIES};
        if (XR_OK(xrGetInstanceProperties(instance, &props))) {
            INFO("Runtime: %s %u.%u.%u", props.runtimeName, unsigned(XR_VERSION_MAJOR(props.runtimeVersion)),
                 unsigned(XR_VERSION_MINOR(props.runtimeVersion)), unsigned(XR_VERSION_PATCH(props.runtimeVersion)));
        }
        XrSystemGetInfo sys{XR_TYPE_SYSTEM_GET_INFO};
        sys.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
        if (!XR_OK(xrGetSystem(instance, &sys, &system))) return false;
        fn = nullptr;
        if (!XR_OK(xrGetInstanceProcAddr(instance, "xrGetOpenGLESGraphicsRequirementsKHR", &fn)) || !fn) return false;
        XrGraphicsRequirementsOpenGLESKHR req{XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR};
        return XR_OK(reinterpret_cast<PFN_xrGetOpenGLESGraphicsRequirementsKHR>(fn)(instance, system, &req))
            && initGl(req);
    }

    bool initGl(const XrGraphicsRequirementsOpenGLESKHR& req) {
        display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        if (display == EGL_NO_DISPLAY || !eglInitialize(display, nullptr, nullptr)) return eglFail("eglInitialize");
        eglInitialized = true;
        if (!eglBindAPI(EGL_OPENGL_ES_API)) return eglFail("eglBindAPI");
        const EGLint attrs[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR,
                               EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
        EGLint count = 0;
        if (!eglChooseConfig(display, attrs, &config, 1, &count) || count < 1) return eglFail("eglChooseConfig");
        const EGLint ctx[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
        context = eglCreateContext(display, config, EGL_NO_CONTEXT, ctx);
        if (context == EGL_NO_CONTEXT) return eglFail("eglCreateContext");
        const EGLint pb[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
        pbuffer = eglCreatePbufferSurface(display, config, pb);
        if (pbuffer == EGL_NO_SURFACE || !eglMakeCurrent(display, pbuffer, pbuffer, context)) return eglFail("eglMakeCurrent");
        GLint major = 0, minor = 0;
        glGetIntegerv(GL_MAJOR_VERSION, &major);
        glGetIntegerv(GL_MINOR_VERSION, &minor);
        INFO("GLES %d.%d renderer=%s runtime range=%u.%u..%u.%u", major, minor, glGetString(GL_RENDERER),
             unsigned(XR_VERSION_MAJOR(req.minApiVersionSupported)), unsigned(XR_VERSION_MINOR(req.minApiVersionSupported)),
             unsigned(XR_VERSION_MAJOR(req.maxApiVersionSupported)), unsigned(XR_VERSION_MINOR(req.maxApiVersionSupported)));
        if (XR_MAKE_VERSION(major, minor, 0) < req.minApiVersionSupported) return false;

        glGenTextures(1, &oes); // attachToGLContext creates the external texture at this name.
        env->CallVoidMethod(texture, attach, jint(oes));
        attached = jniOk(env, "SurfaceTexture.attachToGLContext");
        if (!attached) return false;
        glBindTexture(GL_TEXTURE_EXTERNAL_OES, oes);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glGenFramebuffers(1, &fbo);
        glGenVertexArrays(1, &vao);
        return glOk("external texture and FBO init");
    }

    bool eglFail(const char* operation) {
        ERR("%s EGL=0x%x", operation, eglGetError());
        return false;
    }

    bool glOk(const char* operation) {
        const auto e = glGetError();
        if (e == GL_NO_ERROR) return true;
        ERR("%s GL=0x%x", operation, e);
        return false;
    }

    bool initInput() {
        if (!XR_OK(xrStringToPath(instance, "/user/hand/right", &rightHand))) return false;
        XrActionSetCreateInfo set{XR_TYPE_ACTION_SET_CREATE_INFO};
        std::strcpy(set.actionSetName, "browser_input");
        std::strcpy(set.localizedActionSetName, "Browser input");
        if (!XR_OK(xrCreateActionSet(instance, &set, &browserActions))) return false;
        const auto create = [&](const char* name, const char* label, XrActionType type, XrAction& action) {
            XrActionCreateInfo info{XR_TYPE_ACTION_CREATE_INFO};
            std::strcpy(info.actionName, name);
            std::strcpy(info.localizedActionName, label);
            info.actionType = type;
            info.countSubactionPaths = 1;
            info.subactionPaths = &rightHand;
            return XR_OK(xrCreateAction(browserActions, &info, &action));
        };
        if (!create("aim", "Right aim", XR_ACTION_TYPE_POSE_INPUT, aimAction) ||
            !create("trigger", "Right trigger", XR_ACTION_TYPE_FLOAT_INPUT, triggerAction) ||
            !create("squeeze", "Right squeeze", XR_ACTION_TYPE_FLOAT_INPUT, squeezeAction)) return false;
        // r15's installed libpica-touch.so uses these paths and its trace saw Oculus Touch.
        XrPath profile = XR_NULL_PATH;
        std::array<XrActionSuggestedBinding, 5> bindings{{{aimAction, XR_NULL_PATH},
            {triggerAction, XR_NULL_PATH}, {squeezeAction, XR_NULL_PATH}, {}, {}}};
        const std::array<const char*, 3> paths{{"/user/hand/right/input/aim/pose",
            "/user/hand/right/input/trigger/value", "/user/hand/right/input/squeeze/value"}};
        if (!XR_OK(xrStringToPath(instance, "/interaction_profiles/oculus/touch_controller", &profile))) return false;
        for (size_t i = 0; i < paths.size(); ++i) {
            if (!XR_OK(xrStringToPath(instance, paths[i], &bindings[i].binding))) return false;
        }
        XrInteractionProfileSuggestedBinding suggested{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
        suggested.interactionProfile = profile;
        suggested.suggestedBindings = bindings.data();
        uint32_t bindingCount = uint32_t(paths.size());
        const auto optionalBinding = [&](const char* name, const char* label, const char* path,
                                         XrActionType type, XrAction& action) {
            XrPath component = XR_NULL_PATH;
            if (create(name, label, type, action) && XR_OK(xrStringToPath(instance, path, &component))) {
                bindings[bindingCount++] = {action, component};
            } else action = XR_NULL_HANDLE;
        };
        optionalBinding("back", "Right B: Back", "/user/hand/right/input/b/click",
                        XR_ACTION_TYPE_BOOLEAN_INPUT, backAction);
        optionalBinding("stick", "Right stick", "/user/hand/right/input/thumbstick",
                        XR_ACTION_TYPE_VECTOR2F_INPUT, stickAction);
        const auto suggest = [&] {
            suggested.countSuggestedBindings = bindingCount;
            return XR_OK(xrSuggestInteractionProfileBindings(instance, &suggested));
        };
        if (!suggest()) {
            if (stickAction != XR_NULL_HANDLE) {
                stickAction = XR_NULL_HANDLE;
                --bindingCount;
            }
            if (!suggest()) {
                backAction = XR_NULL_HANDLE;
                bindingCount = uint32_t(paths.size());
                if (!suggest()) return false;
            }
        }
        XrActionSpaceCreateInfo space{XR_TYPE_ACTION_SPACE_CREATE_INFO};
        space.subactionPath = rightHand;
        space.action = aimAction;
        space.poseInActionSpace.orientation.w = 1;
        if (!XR_OK(xrCreateActionSpace(session, &space, &aimSpace))) return false;
        XrSessionActionSetsAttachInfo attachSets{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
        attachSets.countActionSets = 1;
        attachSets.actionSets = &browserActions;
        return XR_OK(xrAttachSessionActionSets(session, &attachSets));
    }

    void logInputProfile() {
        XrInteractionProfileState profile{XR_TYPE_INTERACTION_PROFILE_STATE};
        if (xrGetCurrentInteractionProfile(session, rightHand, &profile) != XR_SUCCESS ||
            (profileLogged && profile.interactionProfile == loggedProfile)) return;
        profileLogged = true;
        loggedProfile = profile.interactionProfile;
        char path[XR_MAX_PATH_LENGTH] = {};
        uint32_t size = 0;
        if (loggedProfile != XR_NULL_PATH &&
            xrPathToString(instance, loggedProfile, sizeof(path), &size, path) == XR_SUCCESS) {
            INFO("r31 right profile=%s", path);
        } else {
            INFO("r31 right profile unbound");
        }
    }

    void sampleInput(XrTime time) {
        input = {};
        backSampleValid = false;
        if (!inputEnabled || state != XR_SESSION_STATE_FOCUSED) return;
        XrActiveActionSet active{browserActions, rightHand};
        XrActionsSyncInfo sync{XR_TYPE_ACTIONS_SYNC_INFO};
        sync.countActiveActionSets = 1;
        sync.activeActionSets = &active;
        if (xrSyncActions(session, &sync) != XR_SUCCESS) return;
        XrActionStateGetInfo get{XR_TYPE_ACTION_STATE_GET_INFO};
        get.subactionPath = rightHand;
        if (backAction != XR_NULL_HANDLE) {
            get.action = backAction;
            XrActionStateBoolean result{XR_TYPE_ACTION_STATE_BOOLEAN};
            backSampleValid = xrGetActionStateBoolean(session, &get, &result) == XR_SUCCESS && result.isActive;
            backDown = backSampleValid && result.currentState;
            if (!backLogged || backWasActive != backSampleValid) {
                INFO("r31 right B active=%d", int(backSampleValid));
                backLogged = true;
                backWasActive = backSampleValid;
            }
        }
        const auto readAnalog = [&](XrAction action, float& value) {
            get.action = action;
            XrActionStateFloat result{XR_TYPE_ACTION_STATE_FLOAT};
            if (xrGetActionStateFloat(session, &get, &result) != XR_SUCCESS ||
                !result.isActive || !std::isfinite(result.currentState)) return false;
            value = result.currentState;
            return true;
        };
        input.triggerActive = readAnalog(triggerAction, input.trigger);
        input.squeezeActive = readAnalog(squeezeAction, input.squeeze);
        if (stickAction != XR_NULL_HANDLE) {
            get.action = stickAction;
            XrActionStateVector2f result{XR_TYPE_ACTION_STATE_VECTOR2F};
            input.stickActive = xrGetActionStateVector2f(session, &get, &result) == XR_SUCCESS &&
                result.isActive && std::isfinite(result.currentState.x) && std::isfinite(result.currentState.y);
            if (input.stickActive) {
                input.stickX = result.currentState.x;
                input.stickY = result.currentState.y;
            }
            if (!stickLogged || stickWasActive != input.stickActive) {
                INFO("r31 right stick active=%d", int(input.stickActive));
                stickLogged = true;
                stickWasActive = input.stickActive;
            }
        }
        get.action = aimAction;
        XrActionStatePose poseState{XR_TYPE_ACTION_STATE_POSE};
        if (xrGetActionStatePose(session, &get, &poseState) != XR_SUCCESS) return;
        XrSpaceLocation location{XR_TYPE_SPACE_LOCATION};
        constexpr XrSpaceLocationFlags required = XR_SPACE_LOCATION_POSITION_VALID_BIT |
            XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_TRACKED_BIT |
            XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT;
        const bool tracked = poseState.isActive && xrLocateSpace(aimSpace, localSpace, time, &location) == XR_SUCCESS &&
            (location.locationFlags & required) == required;
        if (!aimLogged || tracked != aimWasTracked || bool(poseState.isActive) != aimWasActive ||
            location.locationFlags != previousAimFlags) {
            INFO("r31 right aim active=%d tracked=%d flags=0x%llx", int(poseState.isActive), int(tracked),
                 (unsigned long long)location.locationFlags);
            aimLogged = true;
            aimWasActive = poseState.isActive;
            aimWasTracked = tracked;
            previousAimFlags = location.locationFlags;
        }
        input.aimTracked = tracked;
        if (tracked) input.aim = location.pose;
        const bool selectHigh = input.trigger >= 0.35f;
        if (selectHigh != selectWasHigh) {
            INFO("r31 right index high=%d trigger=%.2f grip=%.2f", int(selectHigh), input.trigger, input.squeeze);
            selectWasHigh = selectHigh;
        }
    }

    static jlong uptimeMs() {
        // Android MotionEvent uptime excludes suspend, like CLOCK_MONOTONIC.
        timespec t{};
        clock_gettime(CLOCK_MONOTONIC, &t);
        return jlong(t.tv_sec) * 1000 + t.tv_nsec / 1000000;
    }

    void touchEvent(browser_input::Touch event, browser_input::Hit hit, jlong when) {
        env->CallVoidMethod(host, touchCallback, jint(event), gestureId, hit.u, hit.v, when);
        jniOk(env, "deliver browser touch");
    }

    void sendTouch(bool usable, float strength, jlong when) {
        using browser_input::Touch;
        auto point = cursor;
        if (usable && gestureOpen) {
            const bool onPanel = panelCursor.panel == touchPanel;
            if (!onPanel && (touchPanel == 0 || showDock)) {
                const auto& panel = panels[touchPanel];
                const auto local = browser_input::panelHit(panel.pose, panel.width, panel.height, input.aim);
                point = browser_input::PanelHit{local, touchPanel}.atlas(panel, producerW, producerH);
            } else if (!onPanel) {
                point = {};
            }
            point = touchMotion.sample(point, onPanel, strength > 0.20f, producerW, producerH);
        }
        Touch event = gesture.step(usable, strength, point);
        // A pending UP may still be in the Android queue when XR focus disappears.
        if (inputWasUsable && !usable) event = Touch::Cancel;
        inputWasUsable = usable;
        if (event == Touch::None) return;
        if (event == Touch::Down) {
            ++gestureId;
            gestureOpen = true;
            touchPanel = panelCursor.panel;
            touchMotion = {point};
            lastMove = point;
            gestureStartMs = when;
            moveSamples = movesSent = 0;
        }
        if (event == Touch::Move) ++moveSamples;
        if ((event == Touch::Move || event == Touch::Up) &&
            browser_input::movedPixel(lastMove, point, producerW, producerH)) {
            lastMove = point;
            ++movesSent;
            touchEvent(Touch::Move, lastMove, when);
        }
        if (event != Touch::Move) touchEvent(event, event == Touch::Cancel ? lastMove : point, when);
        if ((event == Touch::Up || event == Touch::Cancel) && gestureOpen) {
            const auto end = event == Touch::Cancel ? lastMove : point;
            INFO("r31 XR drag id=%d end=%s samples=%u sent=%u xy=(%.0f,%.0f)->(%.0f,%.0f) ms=%lld",
                 int(gestureId), event == Touch::Up ? "up" : "cancel", moveSamples, movesSent,
                 touchMotion.origin.u * producerW, touchMotion.origin.v * producerH,
                 end.u * producerW, end.v * producerH,
                 static_cast<long long>(when - gestureStartMs));
            gestureOpen = false;
        }
    }

    void logGrabEnd(const char* reason) {
        const auto& q = localQuad.orientation;
        INFO("r49 panel orbit end=%s center=(%.3f,%.3f,%.3f) size=%.3fx%.3fm scale=%.3f facing=(%.4f,%.4f,%.4f,%.4f)", reason,
             localQuad.position.x, localQuad.position.y, localQuad.position.z, panelW, panelH, panelScale,
             q.x, q.y, q.z, q.w);
    }

    bool prepareInput(XrTime time, jlong when, float& wheelAmount) {
        using namespace browser_input;
        using namespace browser_geometry;
        const auto viewport = pointerMode == CinemaMode::Playback
            ? static_cast<uint64_t>(env->GetStaticLongField(hostClass, viewportField)) : 0;
        const auto videoPanel = [viewport](Panel full) {
            return fittedPanel(full, int((viewport >> 36) & 4095), int((viewport >> 24) & 4095),
                               int((viewport >> 12) & 4095), int(viewport & 4095));
        };
        const auto initial = videoPanel(mainPanel(localQuad, panelW, panelH, producerW, pageRows));
        const bool backHeld = backSampleValid && backDown;
        const bool picker = pointerMode == CinemaMode::Picker;
        bool gripUsable = input.squeezeActive && input.aimTracked && !backHeld && visibility.page;
        const Hit before = input.aimTracked
            ? panelHit(initial.pose, initial.width, initial.height, input.aim) : Hit{};
        const bool grabHit = before.inside() && (!picker || withinRoundedPanel(before, initial, 0, 0));
        if (gripUsable && grab.state == GrabGate::State::Ready && input.squeeze >= 0.35f && grabHit) {
            XrSpaceLocation head{XR_TYPE_SPACE_LOCATION};
            gripUsable = xrLocateSpace(viewSpace, localSpace, time, &head) == XR_SUCCESS &&
                (head.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) &&
                grabOrbit.begin(head.pose.position, localQuad.position);
        }
        const auto change = grab.step(gripUsable, input.squeeze, grabHit);
        if (change == GrabEvent::Start) {
            grabDepth = before.depth;
            grabStartRay = pointOnRay(input.aim, grabDepth);
            lastGrabTime = time;
            const auto& eye = grabOrbit.viewer;
            INFO("r49 panel orbit start uv=(%.3f,%.3f) radius=%.3f viewer=(%.3f,%.3f,%.3f)",
                 before.u, before.v, grabOrbit.radius, eye.x, eye.y, eye.z);
        } else if (change == GrabEvent::End) logGrabEnd(gripUsable ? "release" : "input-lost");

        StickMode mode = StickMode::Off;
        if (input.stickActive && !backHeld && visibility.page) {
            if (grab.held()) mode = StickMode::Resize;
            else if (input.trigger <= 0.20f && input.squeeze <= 0.20f) mode = StickMode::Wheel;
        }
        const float amount = stickGate.step(mode, input.stickY);
        if (change == GrabEvent::Move) {
            const V delta = sub(pointOnRay(input.aim, grabDepth), grabStartRay);
            grabOrbit.move(delta, localQuad);
            const float seconds = float(time - lastGrabTime) * 1.0e-9f;
            panelScale = resized(panelScale, amount, seconds);
            panelW = basePanelW * panelScale;
            panelH = basePanelH * panelScale;
            lastGrabTime = time;
        }
        if (mode == StickMode::Wheel && (pointerMode != CinemaMode::Playback || input.stickY <= 0) &&
            browser_input::SeekFlick::magnitude(input.stickX) <=
                std::max(0.57f, browser_input::SeekFlick::magnitude(input.stickY) * 1.2f)) wheelAmount = amount;
        const auto full = mainPanel(localQuad, panelW, panelH, producerW, pageRows);
        panels[0] = videoPanel(full);
        panels[1] = dockBelowVideo(full, panels[0]);
        const auto dockHit = input.aimTracked
            ? panelHit(panels[1].pose, panels[1].width, panels[1].height, input.aim) : Hit{};
        const bool overDock = withinRoundedPanel(dockHit, panels[1], dockPaddingX, dockPaddingY);
        visibility.update(pointerMode, input.aimTracked, overDock,
                          (input.triggerActive && input.trigger > 0.20f) || wheelAmount != 0,
                          when);
        const bool dock = visibility.dock && producerH == pageRows + cinemaAtlasRows;
        if (dock != showDock) INFO("Cinema dock visible=%d mode=%d", int(dock), int(pointerMode));
        showDock = dock;
        panelCursor = input.aimTracked && visibility.page
            ? cinemaHit(panels[0], panels[1], showDock, input.aim, picker)
            : PanelHit{};
        cursor = panelCursor.panel >= 0 ? panelCursor.atlas(panels[panelCursor.panel], producerW, producerH) : Hit{};
        return input.aimTracked && input.triggerActive && (!input.squeezeActive || !grab.blocksPage());
    }

    void sendWheel(float amount, jlong when) {
        if (amount == 0) {
            if (wheelSending) env->CallVoidMethod(host, wheelCallback, 0.0, 0.0, 0.0, when);
            wheelSending = false;
            return;
        }
        const jlong elapsed = wheelSending ? when - lastWheelMs : 40;
        if (elapsed < 36) return;
        const auto hit = cursor.inside() ? cursor : browser_input::Hit{0.50f, 0.56f};
        const float delta = amount * 0.018f * float(std::min<jlong>(elapsed, 50));
        if (!wheelSending) INFO("r31 XR wheel start axis=%.2f uv=(%.3f,%.3f)", amount, hit.u, hit.v);
        env->CallVoidMethod(host, wheelCallback, delta, hit.u, hit.v, when);
        lastWheelMs = when;
        wheelSending = true;
    }

    void finishInput(bool presented, bool pageUsable = false, float wheelAmount = 0, jlong when = uptimeMs()) {
        if (!presented) {
            if (grab.step(false, 0, false) == browser_input::GrabEvent::End) logGrabEnd("not-presented");
            stickGate.step(browser_input::StickMode::Off, 0);
        }
        using browser_input::CinemaMode;
        const bool backUsable = presented && backSampleValid && visibility.page;
        const bool pressed = backPress.step(backUsable, backDown);
        if (backWasUsable && !backUsable) env->CallVoidMethod(host, backCallback, JNI_FALSE);
        backWasUsable = backUsable;
        const bool triggerUsable = presented && state == XR_SESSION_STATE_FOCUSED && input.aimTracked &&
            input.triggerActive && input.squeeze <= 0.20f && !(backUsable && backDown);
        const bool togglePicker = pointerMode == CinemaMode::Picker &&
            (!visibility.page || panelCursor.panel < 0);
        const bool openPlayback = pointerMode == CinemaMode::Playback && !showDock &&
            panelCursor.panel < 0;
        if (triggerWake.step(triggerUsable, togglePicker || openPlayback, input.trigger)) {
            if (togglePicker) {
                visibility.togglePicker(when);
                INFO("Cinema picker visible=%d", int(visibility.page));
            } else visibility.showDock(when);
        }
        sendTouch(presented && pageUsable && visibility.page && !(backUsable && backDown) &&
            !triggerWake.consumesPress, input.trigger, when);
        sendWheel(presented && visibility.page ? wheelAmount : 0, when);
        const bool stickUsable = presented && visibility.page && state == XR_SESSION_STATE_FOCUSED && input.stickActive &&
            input.squeeze <= 0.20f &&
            !grab.held() && !(backUsable && backDown);
        const bool boostChanged = speedBoost.step(stickUsable && pointerMode == CinemaMode::Playback,
                                                 input.stickX, input.stickY);
        if (boostChanged) env->CallVoidMethod(host, speedBoostCallback, jboolean(speedBoost.held));
        const bool flickUsable = stickUsable && input.triggerActive && input.trigger <= 0.20f && !speedBoost.held;
        const int direction = seekFlick.step(flickUsable, input.stickX, input.stickY);
        if (direction || (seekWasUsable && !flickUsable)) {
            env->CallVoidMethod(host, seekCallback, jint(direction), when);
        }
        seekWasUsable = flickUsable;
        if (pressed) {
            INFO("r31 XR right B pressed");
            env->CallVoidMethod(host, backCallback, JNI_TRUE);
        }
        jniOk(env, "finish browser input");
    }

    bool initSession() {
        XrGraphicsBindingOpenGLESAndroidKHR binding{XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR};
        binding.display = display;
        binding.config = config;
        binding.context = context;
        XrSessionCreateInfo create{XR_TYPE_SESSION_CREATE_INFO};
        create.next = &binding;
        create.systemId = system;
        if (!XR_OK(xrCreateSession(instance, &create, &session))) return false;
        inputEnabled = initInput();
        INFO("r31 right input attached=%d B bound=%d stick bound=%d", int(inputEnabled),
             int(backAction != XR_NULL_HANDLE), int(stickAction != XR_NULL_HANDLE));
        XrReferenceSpaceCreateInfo ref{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
        ref.poseInReferenceSpace.orientation.w = 1.0f;
        ref.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
        if (!xrOk(xrCreateReferenceSpace(session, &ref, &viewSpace), "xrCreateReferenceSpace(VIEW)")) return false;
        ref.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
        if (!xrOk(xrCreateReferenceSpace(session, &ref, &localSpace), "xrCreateReferenceSpace(LOCAL)")) return false;

        uint32_t count = 0;
        if (!XR_OK(xrEnumerateEnvironmentBlendModes(instance, system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                                                   0, &count, nullptr)) || !count) return false;
        std::vector<XrEnvironmentBlendMode> modes(count);
        if (!XR_OK(xrEnumerateEnvironmentBlendModes(instance, system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                                                   count, &count, modes.data()))) return false;
        if (std::find(modes.begin(), modes.end(), XR_ENVIRONMENT_BLEND_MODE_OPAQUE) == modes.end()) {
            ERR("Runtime does not support opaque stereo");
            return false;
        }
        const float aspect = float(producerW) / pageRows;
        panelW = (kBrowserPanelWidth / 1.65f) * std::min(1.65f, 1.15f * aspect);
        panelH = panelW / aspect;
        basePanelW = panelW;
        basePanelH = panelH;
        return initSwapchains() && initShader() && initProjection();
    }

    bool initSwapchains() {
        XrSystemProperties properties{XR_TYPE_SYSTEM_PROPERTIES};
        if (!XR_OK(xrGetSystemProperties(instance, system, &properties))) return false;
        uint32_t count = 0;
        if (!XR_OK(xrEnumerateSwapchainFormats(session, 0, &count, nullptr)) || !count) return false;
        std::vector<int64_t> formats(count);
        if (!XR_OK(xrEnumerateSwapchainFormats(session, count, &count, formats.data()))) return false;

        GLint glMax = 0, viewportMax[2] = {};
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &glMax);
        glGetIntegerv(GL_MAX_VIEWPORT_DIMS, viewportMax);
        auto& caps = properties.graphicsProperties;
        const auto maxW = std::min({uint32_t(glMax), uint32_t(viewportMax[0]), caps.maxSwapchainImageWidth});
        const auto maxH = std::min({uint32_t(glMax), uint32_t(viewportMax[1]), caps.maxSwapchainImageHeight});
        if (maxW == 0 || maxH == 0 || caps.maxLayerCount < 1 ||
            producerW > std::min(glMax, viewportMax[0]) || producerH > std::min(glMax, viewportMax[1])) return false;
        std::array<XrViewConfigurationView, 2> settings{};
        for (auto& view : settings) view.type = XR_TYPE_VIEW_CONFIGURATION_VIEW;
        if (!XR_OK(xrEnumerateViewConfigurationViews(instance, system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                   uint32_t(settings.size()), &count, settings.data())) || count != settings.size()) return false;
        for (size_t i = 0; i < eyes.size(); ++i) {
            const auto& view = settings[i];
            eyes[i].extent = {int32_t(eyeExtent(view.recommendedImageRectWidth, view.maxImageRectWidth, maxW, true)),
                              int32_t(eyeExtent(view.recommendedImageRectHeight, view.maxImageRectHeight, maxH, true))};
            if (eyes[i].extent.width <= 0 || eyes[i].extent.height <= 0) return false;
            INFO("Projection eye=%zu recommended=%ux%u max=%ux%u actual=%dx%d samples=1 scale=5/4",
                 i, view.recommendedImageRectWidth, view.recommendedImageRectHeight, view.maxImageRectWidth,
                 view.maxImageRectHeight, eyes[i].extent.width, eyes[i].extent.height);
        }

        for (int64_t format : {GL_SRGB8_ALPHA8, GL_RGBA8}) {
            if (std::find(formats.begin(), formats.end(), format) == formats.end()) continue;
            XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
            info.format = format;
            info.sampleCount = info.faceCount = info.arraySize = info.mipCount = 1;
            info.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
            XrResult result = XR_SUCCESS;
            for (auto& eye : eyes) {
                info.width = eye.extent.width;
                info.height = eye.extent.height;
                result = xrCreateSwapchain(session, &info, &eye.chain);
                if (result != XR_SUCCESS) break;
            }
            if (result != XR_SUCCESS) {
                ERR("xrCreateSwapchain projection format=0x%llx %ux%u result=%d",
                    (long long)format, info.width, info.height, int(result));
                if (result == XR_SESSION_LOSS_PENDING) return false;
                for (auto& eye : eyes) if (eye.chain != XR_NULL_HANDLE) {
                    if (!XR_OK(xrDestroySwapchain(eye.chain))) return false;
                    eye.chain = XR_NULL_HANDLE;
                }
                continue;
            }
            srgb = format == GL_SRGB8_ALPHA8;
            INFO("Projection producer=%dx%d format=0x%llx maxLayers=%u", producerW, producerH,
                 (long long)format, caps.maxLayerCount);
            for (auto& eye : eyes) {
                if (!XR_OK(xrEnumerateSwapchainImages(eye.chain, 0, &count, nullptr)) || !count) return false;
                eye.images.resize(count, {XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR});
                if (!XR_OK(xrEnumerateSwapchainImages(eye.chain, count, &count,
                           reinterpret_cast<XrSwapchainImageBaseHeader*>(eye.images.data())))) return false;
            }
            return true;
        }
        ERR("No usable RGBA8/sRGB8-alpha8 swapchain");
        return false;
    }

    GLuint link(const char* vs, const char* fs) {
        const GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, fs);
        GLuint p = 0;
        if (v && f) {
            p = glCreateProgram();
            glAttachShader(p, v);
            glAttachShader(p, f);
            glLinkProgram(p);
        }
        if (v) glDeleteShader(v);
        if (f) glDeleteShader(f);
        if (!p) return 0;
        GLint status = GL_FALSE;
        glGetProgramiv(p, GL_LINK_STATUS, &status);
        if (status) return p;
        char log[1024] = {};
        glGetProgramInfoLog(p, sizeof(log), nullptr, log);
        ERR("Shader link: %s", log);
        glDeleteProgram(p);
        return 0;
    }

    bool initShader() {
        const char* vs = R"(#version 300 es
uniform mat4 uTransform;
out highp vec2 vUv;
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    vUv = (uTransform * vec4(p, 0.0, 1.0)).xy;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
})";
        const char* fs = R"(#version 300 es
#extension GL_OES_EGL_image_external_essl3 : require
precision highp float;
uniform samplerExternalOES uFlutter;
uniform bool uLinearize;
in highp vec2 vUv;
out vec4 color;
void main() {
    vec3 rgb = texture(uFlutter, vUv).rgb;
    if (uLinearize) rgb = mix(pow((rgb + 0.055) / 1.055, vec3(2.4)), rgb / 12.92,
                              lessThanEqual(rgb, vec3(0.04045)));
    color = vec4(rgb, 1.0);
})";
        program = link(vs, fs);
        if (!program) return false;
        glUseProgram(program);
        uvUniform = glGetUniformLocation(program, "uTransform");
        glUniform1i(glGetUniformLocation(program, "uFlutter"), 0);
        glUniform1i(glGetUniformLocation(program, "uLinearize"), srgb);
        return uvUniform >= 0 && glOk("shader uniforms");
    }

    bool initProjection() {
        const char* vs = R"(#version 300 es
uniform vec4 uClip[4];
out highp vec2 vUv;
void main() {
    int i = gl_VertexID;
    vUv = vec2(float(i & 1), float(i >> 1));
    gl_Position = uClip[i];
})";
        const char* fs = R"(#version 300 es
precision highp float;
uniform sampler2D uPage;
uniform sampler2D uDepth;
uniform vec4 uDepthRect;
uniform float uDepthWarp;
uniform vec4 uCursor;
uniform vec4 uSourceRect;
uniform vec3 uPanelMask;
uniform vec2 uMaskPadding;
in highp vec2 vUv;
out vec4 color;
void main() {
    float coverage = 1.0;
    if (uPanelMask.z > 0.0) {
        float radius = uPanelMask.z;
        vec2 q = (abs(vUv - 0.5) - 0.5) * uPanelMask.xy + uMaskPadding + radius;
        float edge = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - radius;
        coverage = 1.0 - smoothstep(-max(fwidth(edge), 1.0), 0.0, edge);
        if (coverage <= 0.0) discard;
    }
    vec2 uv = uSourceRect.xy + vUv * uSourceRect.zw;
    vec2 halfTexel = 0.5 / vec2(textureSize(uPage, 0));
    if (uDepthWarp != 0.0) {
        vec2 local = (uv - uDepthRect.xy) / uDepthRect.zw;
        if (all(greaterThan(local, vec2(0.0))) && all(lessThan(local, vec2(1.0)))) {
            float margin = min(local.x, 1.0 - local.x);
            float depth = texture(uDepth, local).r;
            float offset = (depth - 0.5) * uDepthWarp * smoothstep(0.0, 0.035, margin);
            uv.x = uDepthRect.x + clamp(local.x - offset, 0.0, 1.0) * uDepthRect.z;
        }
    }
    vec3 page = texture(uPage, clamp(uv, uSourceRect.xy + halfTexel,
        uSourceRect.xy + uSourceRect.zw - halfTexel)).rgb;
    if (uCursor.x >= 0.0) {
        float radius = length((vUv - uCursor.xy) * vec2(uCursor.z, 1.0));
        float outer = 1.0 - smoothstep(0.007, 0.010, radius);
        float core = 1.0 - smoothstep(0.004, 0.006, radius);
        page = mix(page, vec3(0.03), outer);
        vec3 pointer = uCursor.w > 1.5 ? vec3(1.0, 0.68, 0.22) : mix(vec3(1.0), vec3(0.18, 0.87, 0.41), uCursor.w);
        page = mix(page, pointer, core);
    }
    color = vec4(page * coverage, coverage);
}
)";
        projectProgram = link(vs, fs);
        if (!projectProgram) return false;
        glUseProgram(projectProgram);
        clipUniform = glGetUniformLocation(projectProgram, "uClip[0]");
        cursorUniform = glGetUniformLocation(projectProgram, "uCursor");
        sourceRectUniform = glGetUniformLocation(projectProgram, "uSourceRect");
        panelMaskUniform = glGetUniformLocation(projectProgram, "uPanelMask");
        maskPaddingUniform = glGetUniformLocation(projectProgram, "uMaskPadding");
        depthRectUniform = glGetUniformLocation(projectProgram, "uDepthRect");
        depthWarpUniform = glGetUniformLocation(projectProgram, "uDepthWarp");
        if (cursorUniform < 0 || sourceRectUniform < 0 || panelMaskUniform < 0 || maskPaddingUniform < 0 ||
            depthRectUniform < 0 || depthWarpUniform < 0) return false;
        glUniform1i(glGetUniformLocation(projectProgram, "uPage"), 0);
        glUniform1i(glGetUniformLocation(projectProgram, "uDepth"), 1);
        // Keep the full-resolution Flutter copy for the final UI sample. The r24
        // DPR experiment showed that the remaining softness is likely from the
        // projection mip chain, not the eye buffer.
        glGenTextures(1, &source);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, source);
        glTexStorage2D(GL_TEXTURE_2D, 1, srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8, producerW, producerH);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        INFO("Projection source=%dx%d mipLevels=1 min=linear mag=linear", producerW, producerH);
        return clipUniform >= 0 && initRay(vs) && glOk("projection init");
    }

    bool initRay(const char* vs) {
        const char* fs = R"(#version 300 es
precision highp float;
uniform vec3 uRayColor;
in highp vec2 vUv;
out vec4 color;
void main() {
    float edge = 1.0 - smoothstep(0.24, 0.5, abs(vUv.x - 0.5));
    float opacity = mix(0.45, 0.92, smoothstep(0.0, 0.25, vUv.y));
    color = vec4(uRayColor, edge * opacity);
})";
        rayProgram = link(vs, fs);
        if (!rayProgram) return false;
        rayClipUniform = glGetUniformLocation(rayProgram, "uClip[0]");
        rayColorUniform = glGetUniformLocation(rayProgram, "uRayColor");
        return rayClipUniform >= 0 && rayColorUniform >= 0;
    }

    bool drain() {
        const auto n = env->GetIntField(host, notificationCount);
        if (n == drained) return true;
        env->CallVoidMethod(texture, update);
        if (!jniOk(env, "SurfaceTexture.updateTexImage")) return false;
        const auto ts = env->CallLongMethod(texture, timestamp);
        if (!jniOk(env, "SurfaceTexture.getTimestamp")) return false;
        drained = n;
        if (!ts || ts == lastTs) return true;
        if (lastTs && ts < lastTs) ERR("Timestamp moved backwards %lld -> %lld", (long long)lastTs, (long long)ts);
        env->CallVoidMethod(texture, matrix, jmatrix);
        if (!jniOk(env, "SurfaceTexture.getTransformMatrix")) return false;
        env->GetFloatArrayRegion(jmatrix, 0, 16, uvTransform);
        if (!jniOk(env, "read SurfaceTexture transform")) return false;
        lastTs = ts;
        if (++newFrames == 1) {
            INFO("First Flutter buffer ts=%lld uv=[%.4f %.4f %.4f; %.4f %.4f %.4f]", (long long)ts,
                 uvTransform[0], uvTransform[4], uvTransform[12], uvTransform[1], uvTransform[5], uvTransform[13]);
        }
        return true;
    }

    void drawState() {
        glDisable(GL_BLEND);
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glBindVertexArray(vao);
        glActiveTexture(GL_TEXTURE0);
    }

    bool bindTarget(GLuint target, int w, int h) {
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
        const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        if (status != GL_FRAMEBUFFER_COMPLETE) {
            ERR("FBO incomplete: 0x%x", status);
            return false;
        }
        glViewport(0, 0, w, h);
        return true;
    }

    void unbindTarget() {
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }

    bool refreshSource() {
        if (newFrames == blittedFrame) return true;
        glBindTexture(GL_TEXTURE_2D, 0);
        const bool targetOk = bindTarget(source, producerW, producerH);
        if (targetOk) {
            drawState();
            glUseProgram(program);
            glBindTexture(GL_TEXTURE_EXTERNAL_OES, oes);
            glUniformMatrix4fv(uvUniform, 1, GL_FALSE, uvTransform);
            glDrawArrays(GL_TRIANGLES, 0, 3);
        }
        unbindTarget();
        if (!targetOk) return false;
        glBindTexture(GL_TEXTURE_2D, source);
        if (!glOk("Flutter copy")) return false;
        blittedFrame = newFrames;
        return true;
    }

    void disableDepth() {
        depthFailed = true;
        depthValid = false;
        ERR("Cinema AI depth readback unavailable; using flat playback");
    }

    std::array<int, 4> depthEdges(jlong config) const {
        const auto packed = static_cast<uint64_t>(config);
        return {int((packed >> 36) & 4095), producerH - int(packed & 4095),
                int((packed >> 12) & 4095), producerH - int((packed >> 24) & 4095)};
    }

    bool initDepthTargets() {
        glGenTextures(1, &depthCapture);
        glBindTexture(GL_TEXTURE_2D, depthCapture);
        glTexStorage2D(GL_TEXTURE_2D, 1, srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8, depthSide, depthSide);
        glGenFramebuffers(1, &depthFbo);
        glBindFramebuffer(GL_FRAMEBUFFER, depthFbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, depthCapture, 0);
        const bool complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glGenTextures(1, &depthMap);
        glBindTexture(GL_TEXTURE_2D, depthMap);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_R8, depthSide, depthSide);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glGenBuffers(1, &depthPbo);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, depthPbo);
        glBufferData(GL_PIXEL_PACK_BUFFER, depthPixels * 4, nullptr, GL_STREAM_READ);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        return glOk("AI depth targets") && complete;
    }

    void consumeDepthFrame() {
        const GLenum status = glClientWaitSync(depthFence, 0, 0);
        if (status == GL_TIMEOUT_EXPIRED) return;
        glDeleteSync(depthFence);
        depthFence = nullptr;
        if (status == GL_WAIT_FAILED) {
            glOk("AI fence");
            disableDepth();
        }
        if (depthFailed || !depthConfig || captureConfig != depthConfig) return;
        glBindBuffer(GL_PIXEL_PACK_BUFFER, depthPbo);
        void* pixels = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, depthPixels * 4, GL_MAP_READ_BIT);
        bool readable = false;
        if (pixels) {
            jobject frame = env->NewDirectByteBuffer(pixels, depthPixels * 4);
            if (jniOk(env, "AI frame buffer") && frame) {
                env->CallVoidMethod(host, submitDepth, captureConfig, frame);
                readable = jniOk(env, "submit AI frame");
                env->DeleteLocalRef(frame);
            }
            readable = glUnmapBuffer(GL_PIXEL_PACK_BUFFER) && readable;
        }
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        if (!glOk("AI depth readback") || !readable) disableDepth();
    }

    void captureDepthFrame(Clock::time_point now) {
        if (!depthMap && !initDepthTargets()) {
            disableDepth();
            return;
        }
        const auto edge = depthEdges(depthConfig);
        const bool bound = bindTarget(source, producerW, producerH);
        if (bound) {
            glDisable(GL_SCISSOR_TEST);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, depthFbo);
            glBlitFramebuffer(edge[0], edge[1], edge[2], edge[3], 0, 0, depthSide, depthSide,
                              GL_COLOR_BUFFER_BIT, GL_LINEAR);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, depthFbo);
            glBindBuffer(GL_PIXEL_PACK_BUFFER, depthPbo);
            glReadPixels(0, 0, depthSide, depthSide, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
            depthFence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
            glFlush();
        }
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        unbindTarget();
        if (!glOk("AI depth capture") || !bound || !depthFence) {
            disableDepth();
            return;
        }
        captureConfig = depthConfig;
        depthCapturedAt = now;
        nextDepthCapture = now + 125ms;
        depthFrame = blittedFrame;
    }

    void updateDepth() {
        const auto now = Clock::now();
        const jlong config = pointerMode == browser_input::CinemaMode::Playback && state == XR_SESSION_STATE_FOCUSED
                ? env->GetLongField(host, depthField) : 0;
        if (config != depthConfig) {
            depthConfig = config;
            depthValid = false;
            depthFrame = 0;
            nextDepthCapture = now + 150ms;
        }
        if (depthFailed) return;
        if (depthFence) consumeDepthFrame();
        if (!depthConfig || depthFailed) return;
        if (depthMap) {
            jobject output = env->CallObjectMethod(host, takeDepth, depthConfig);
            if (!jniOk(env, "take AI depth")) {
                disableDepth();
                return;
            }
            if (output) {
                const void* pixels = env->GetDirectBufferAddress(output);
                if (pixels && env->GetDirectBufferCapacity(output) == depthPixels
                        && (depthFrame == blittedFrame || now - depthCapturedAt < 2s)) {
                    glBindTexture(GL_TEXTURE_2D, depthMap);
                    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, depthSide, depthSide, GL_RED, GL_UNSIGNED_BYTE, pixels);
                    if (glOk("AI depth upload")) {
                        if (!depthValid) INFO("Cinema AI depth active (two eyes, 256x256)");
                        depthValid = true;
                        validDepthAt = depthCapturedAt;
                        validDepthFrame = depthFrame;
                    } else disableDepth();
                }
                env->DeleteLocalRef(output);
            }
        }
        if (depthValid && validDepthFrame != blittedFrame && now - validDepthAt >= 2s) depthValid = false;
        if (depthFailed || depthFence || now < nextDepthCapture || depthFrame == blittedFrame) return;
        const bool ready = env->CallBooleanMethod(host, depthReady);
        if (!jniOk(env, "AI queue status")) disableDepth();
        else if (ready) captureDepthFrame(now);
    }

    void reportCameraFailure() {
        if (cameraUnavailable) return;
        cameraUnavailable = true;
        ERR("Dream Pro grayscale passthrough unavailable");
        env->CallVoidMethod(host, cameraFailed);
        jniOk(env, "report camera unavailable");
    }

    void stopSxr() {
        cinema_sxr::stop();
        cameraChecked = false;
        cameraStart = {};
    }

    void fallBackToMonado() {
        if (sxrUnavailable) return;
        sxrUnavailable = true;
        stopSxr();
        ERR("Cinema SXR unavailable, submitting through Monado");
    }

    bool wantSxr() {
        if (state != XR_SESSION_STATE_FOCUSED || sxrUnavailable) return false;
        if (cinema_sxr::failed()) {
            fallBackToMonado();
            return false;
        }
        if (!sxrReady && Clock::now() >= nextSxrAttempt) {
            nextSxrAttempt = Clock::now() + 1s;
            const jint result = env->CallIntMethod(host, prepareSxr);
            if (!jniOk(env, "prepare Dream Pro SXR") || result < 0 || (result == 0 && ++sxrAttempts >= 12)) {
                fallBackToMonado();
            } else sxrReady = result == 1;
        }
        return sxrReady && !sxrUnavailable;
    }

    bool wantCamera(int mode) {
        if (mode != 3) {
            cameraUnavailable = cameraChecked = false;
            cameraStart = {};
            return false;
        }
        if (state != XR_SESSION_STATE_FOCUSED || cameraUnavailable) return false;
        if (!cameraChecked) {
            cameraChecked = true;
            const bool allowed = env->CallBooleanMethod(host, cameraPermission);
            if (!jniOk(env, "check Dream Pro camera permission") || !allowed) reportCameraFailure();
        }
        if (sxrUnavailable || cinema_sxr::cameraFailed() || (cameraStart != Clock::time_point{} &&
                !cinema_sxr::cameraShowing() && Clock::now() - cameraStart > 18s)) {
            reportCameraFailure();
        }
        return !cameraUnavailable;
    }

    static std::array<GLfloat, 9> eyeBasis(XrQuaternionf anchor, XrQuaternionf eye) {
        using namespace browser_geometry;
        const XrQuaternionf inverse{-anchor.x, -anchor.y, -anchor.z, anchor.w};
        const auto x = rotate(inverse, rotate(eye, {1, 0, 0}));
        const auto y = rotate(inverse, rotate(eye, {0, 1, 0}));
        const auto z = rotate(inverse, rotate(eye, {0, 0, 1}));
        return {x.x, x.y, x.z, y.x, y.y, y.z, z.x, z.y, z.z};
    }

    std::array<GLfloat, 4> sourceRect(const browser_geometry::Panel& panel) const {
        return {panel.atlasU(0, producerW), 1.0f - panel.atlasV(1, producerH),
                float(panel.columns) / producerW, float(panel.rows) / producerH};
    }

    static void setFov(GLint uniform, XrFovf fov) {
        glUniform4f(uniform, std::tan(fov.angleLeft), std::tan(fov.angleRight),
                    std::tan(fov.angleDown), std::tan(fov.angleUp));
    }

    bool initAmbient() {
        ambientSampleProgram = link(sceneVertex, ambientSampleFragment);
        ambientGlowProgram = link(sceneVertex, ambientGlowFragment);
        if (!ambientSampleProgram || !ambientGlowProgram) return false;
        glGenTextures(GLsizei(ambientTargets.size()), ambientTargets.data());
        for (GLuint texture : ambientTargets) {
            glBindTexture(GL_TEXTURE_2D, texture);
            glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 64, 4);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
        const auto sample = [this](const char* name) { return glGetUniformLocation(ambientSampleProgram, name); };
        ambientSampleUniforms = {sample("uVideoRect"), sample("uAspect"), sample("uPass"),
            sample("uOffset"), sample("uAlpha"), sample("uMaxLumaDelta"), sample("uReset")};
        glUseProgram(ambientSampleProgram);
        glUniform1i(sample("uInput"), 0);
        glUniform1i(sample("uPrevious"), 1);
        const auto glow = [this](const char* name) { return glGetUniformLocation(ambientGlowProgram, name); };
        ambientGlowUniforms = {glow("uOrigin"), glow("uEyeToScreen"), glow("uFov"),
            glow("uScreenSize"), glow("uPassthrough")};
        glUseProgram(ambientGlowProgram);
        glUniform1i(glow("uNear"), 0);
        glUniform1i(glow("uFar"), 1);
        return glOk("Lumi ambient targets");
    }

    bool sampleAmbient(const browser_geometry::Panel& screen, bool passthrough) {
        if (ambientFailed) return false;
        if (!ambientSampleProgram && !initAmbient()) {
            ambientFailed = true;
            return false;
        }
        const auto now = Clock::now();
        const bool reset = lastAmbientSample == Clock::time_point{};
        if (!reset && now - lastAmbientSample < 50ms) return true;
        const float dt = reset ? 0.045f : std::clamp(
            std::chrono::duration<float>(now - lastAmbientSample).count(), 0.004f, 0.25f);
        const auto& u = ambientSampleUniforms;
        drawState();
        glUseProgram(ambientSampleProgram);
        const auto rect = sourceRect(screen);
        glUniform4fv(u.videoRect, 1, rect.data());
        glUniform1f(u.aspect, screen.width / screen.height);
        glUniform1f(u.maxLumaDelta, reset || passthrough ? 0.0f : 0.60f * dt);
        glUniform1i(u.reset, reset);
        const auto pass = [&](GLuint input, unsigned output, int kind, float offset) {
            if (!bindTarget(ambientTargets[output], 64, 4)) return false;
            glBindTexture(GL_TEXTURE_2D, input);
            glUniform1i(u.pass, kind);
            glUniform1f(u.offset, offset);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            return true;
        };
        const auto temporal = [&](unsigned input, unsigned history, float speed, float initial) {
            glActiveTexture(GL_TEXTURE1);
            glBindTexture(GL_TEXTURE_2D, ambientTargets[history + ambientHistory]);
            glActiveTexture(GL_TEXTURE0);
            glUniform1f(u.alpha, reset ? initial : 1.0f - std::exp(-speed * dt));
            return pass(ambientTargets[input], history + (ambientHistory ^ 1), 2, 0.0f);
        };
        // Lumi extracts four edge bands, then blurs and smooths the near/far bands separately.
        const bool ok = pass(source, 0, 0, 0.0f)
            && pass(ambientTargets[0], 1, 1, 2.2f)
            && pass(ambientTargets[1], 2, 1, 4.2f)
            && temporal(2, 3, passthrough ? 16.0f : 4.0f, 0.55f)
            && pass(ambientTargets[2], 1, 1, 6.5f)
            && pass(ambientTargets[1], 2, 1, 11.5f)
            && temporal(2, 5, passthrough ? 12.0f : 2.0f, 0.45f);
        unbindTarget();
        ambientFailed = !glOk("Lumi ambient passes") || !ok;
        if (ambientFailed) return false;
        ambientHistory ^= 1;
        lastAmbientSample = now;
        return true;
    }

    void drawAmbient(const XrView& view, const browser_geometry::Panel& screen,
                     bool passthrough, bool warpVideo) {
        const auto origin = browser_geometry::inEye(screen.pose, view.pose.position);
        const auto basis = eyeBasis(screen.pose.orientation, view.pose.orientation);
        const auto& u = ambientGlowUniforms;
        glUseProgram(ambientGlowProgram);
        glUniform3f(u.origin, origin.x, origin.y, origin.z);
        glUniformMatrix3fv(u.basis, 1, GL_FALSE, basis.data());
        setFov(u.fov, view.fov);
        glUniform2f(u.size, screen.width, screen.height);
        glUniform1i(u.passthrough, passthrough);
        glBindTexture(GL_TEXTURE_2D, ambientTargets[3 + ambientHistory]);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, ambientTargets[5 + ambientHistory]);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glBindTexture(GL_TEXTURE_2D, warpVideo ? depthMap : 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, source);
    }

    void drawDanmaku(const XrView& view) {
        using namespace browser_geometry;
        if (danmakuFailed) return;
        if (!danmakuProgram) {
            danmakuProgram = link(sceneVertex, danmakuFragment);
            if (!danmakuProgram) {
                danmakuFailed = true;
                return;
            }
            const auto uniform = [this](const char* name) { return glGetUniformLocation(danmakuProgram, name); };
            danmakuUniforms = {uniform("uOrigin"), uniform("uEyeToRoom"), uniform("uFov"),
                uniform("uSourceRect"), uniform("uRadius"), uniform("uBandHeight")};
            glUseProgram(danmakuProgram);
            glUniform1i(uniform("uPage"), 0);
        }
        const auto room = XrPosef{homeQuad.orientation,
            add(homeQuad.position, rotate(homeQuad.orientation, {0, 0, kQuadDistance}))};
        const auto origin = inEye(room, view.pose.position);
        const auto basis = eyeBasis(room.orientation, view.pose.orientation);
        const auto rect = sourceRect(danmakuStrip(producerW, pageRows));
        const auto& u = danmakuUniforms;
        glUseProgram(danmakuProgram);
        glUniform3f(u.origin, origin.x, origin.y, origin.z);
        glUniformMatrix3fv(u.basis, 1, GL_FALSE, basis.data());
        setFov(u.fov, view.fov);
        glUniform4fv(u.rect, 1, rect.data());
        constexpr float radius = 4.0f;
        glUniform1f(u.radius, radius);
        glUniform1f(u.height, (radius * 6.2831853f) * cinemaDanmakuRows / producerW);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }

    bool ensurePanorama() {
        if (panoramaShaderFailed) return false;
        if (panoramaProgram) return true;
        panoramaProgram = link(sceneVertex, panoramaFragment);
        if (!panoramaProgram) {
            panoramaShaderFailed = true;
            return false;
        }
        panoramaBasis = glGetUniformLocation(panoramaProgram, "uEyeToScreen");
        panoramaFov = glGetUniformLocation(panoramaProgram, "uFov");
        panoramaRect = glGetUniformLocation(panoramaProgram, "uEyeRect");
        panoramaProjection = glGetUniformLocation(panoramaProgram, "uProjection");
        glUseProgram(panoramaProgram);
        glUniform1i(glGetUniformLocation(panoramaProgram, "uPage"), 0);
        return true;
    }

    void drawPanorama(const XrView& view, int projection, int stereo, int eye) {
        const auto basis = eyeBasis(localQuad.orientation, view.pose.orientation);
        const auto rect = sourceRect(browser_geometry::videoEyeRegion(panels[0], stereo, eye));
        glUseProgram(panoramaProgram);
        glUniformMatrix3fv(panoramaBasis, 1, GL_FALSE, basis.data());
        setFov(panoramaFov, view.fov);
        glUniform4fv(panoramaRect, 1, rect.data());
        glUniform1i(panoramaProjection, projection);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }

    void drawScene(const XrView& view, int mode) {
        if (mode < 1 || mode > 2 || sceneShaderFailed) return;
        if (!sceneProgram) {
            sceneProgram = link(sceneVertex, sceneFragment);
            if (!sceneProgram) {
                sceneShaderFailed = true;
                return;
            }
            sceneOrigin = glGetUniformLocation(sceneProgram, "uOrigin");
            sceneBasis = glGetUniformLocation(sceneProgram, "uEyeToRoom");
            sceneFov = glGetUniformLocation(sceneProgram, "uFov");
            sceneMode = glGetUniformLocation(sceneProgram, "uScene");
        }
        using namespace browser_geometry;
        // Anchor the independent set behind the screen at the original viewer pose.
        const XrPosef room{homeQuad.orientation,
            add(homeQuad.position, rotate(homeQuad.orientation, {0, 0, kQuadDistance}))};
        const auto origin = inEye(room, view.pose.position);
        const auto basis = eyeBasis(room.orientation, view.pose.orientation);
        glUseProgram(sceneProgram);
        glUniform3f(sceneOrigin, origin.x, origin.y, origin.z);
        glUniformMatrix3fv(sceneBasis, 1, GL_FALSE, basis.data());
        setFov(sceneFov, view.fov);
        glUniform1i(sceneMode, mode);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }

    bool renderProjection(XrTime time, bool& rendered) {
        std::array<XrView, 2> views{};
        for (auto& view : views) view.type = XR_TYPE_VIEW;
        XrViewLocateInfo locate{XR_TYPE_VIEW_LOCATE_INFO};
        locate.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        locate.displayTime = time;
        locate.space = localSpace;
        XrViewState found{XR_TYPE_VIEW_STATE};
        uint32_t count = 0;
        if (!XR_OK(xrLocateViews(session, &locate, &found, uint32_t(views.size()), &count, views.data()))) return false;
        lastViewFlags = found.viewStateFlags;
        constexpr XrViewStateFlags valid = XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT;
        if (count != views.size() || (found.viewStateFlags & valid) != valid) {
            ++invalidViews;
            return true;
        }
        using namespace browser_geometry;
        const int scene = env->GetStaticIntField(hostClass, sceneField);
        const int effects = visibility.page && pointerMode == browser_input::CinemaMode::Playback
            ? env->GetStaticIntField(hostClass, effectsField) : 0;
        const bool videoReady = effects & 1;
        const int projection = (effects >> 2) & 3;
        const int stereo = (effects >> 4) & 3;
        const bool panorama = videoReady && projection != 0 && ensurePanorama();
        const bool ambientEnabled = videoReady && !panorama &&
            env->GetStaticBooleanField(hostClass, ambientField);
        const bool spatial = videoReady && (effects & 2) &&
            producerH == pageRows + cinemaAtlasRows;
        const bool cameraRequested = wantCamera(panorama ? 0 : scene);
        const bool replaceEyes = wantSxr();
        if (cameraRequested && sxrUnavailable) reportCameraFailure();
        const bool room = replaceEyes && cameraRequested && !cameraUnavailable;
        if (!ambientEnabled) lastAmbientSample = {};
        const bool ambient = ambientEnabled && sampleAmbient(panels[0], room);
        if (!replaceEyes) cinema_sxr::stop();
        std::array<float, 8> cameraProjection{};
        enum { Page, Dock, DrawCount };
        const auto& drawPanels = panels;
        const std::array<bool, DrawCount> drawPanel{
            visibility.page && !panorama, visibility.page && showDock,
        };
        std::array<std::array<std::array<float, 16>, DrawCount>, 2> clips{};
        std::array<std::array<float, 16>, 2> rayClips{};
        const bool drawRay = visibility.page && input.aimTracked &&
            (pointerMode != browser_input::CinemaMode::Playback || showDock || panelCursor.panel == 0);
        const float rayLength = cursor.inside() ? cursor.depth : 1.6f;
        const V rayStart = browser_input::pointOnRay(input.aim, std::min(0.025f, rayLength / 4));
        const V rayEnd = browser_input::pointOnRay(input.aim, rayLength);
        for (size_t i = 0; i < views.size(); ++i) {
            const auto& view = views[i];
            const float l = std::tan(view.fov.angleLeft), r = std::tan(view.fov.angleRight);
            const float d = std::tan(view.fov.angleDown), u = std::tan(view.fov.angleUp);
            if (!std::isfinite(l) || !std::isfinite(r) || !std::isfinite(d) || !std::isfinite(u) || !(r > l && u > d)) {
                ERR("Invalid FOV for eye %zu", i);
                return false;
            }
            cameraProjection[4*i] = 2 / (r - l);
            cameraProjection[4*i + 1] = 2 / (u - d);
            cameraProjection[4*i + 2] = (r + l) / (r - l);
            cameraProjection[4*i + 3] = (u + d) / (u - d);
            for (int index = 0; index < DrawCount; ++index) {
                if (!drawPanel[index]) continue;
                for (int corner = 0; corner < 4; ++corner) {
                    const auto point = drawPanels[index].point(float(corner & 1), 1.0f - float(corner >> 1));
                    const auto clip = project(inEye(view.pose, point), l, r, d, u);
                    std::copy_n(std::array<float, 4>{clip.x, clip.y, clip.z, clip.w}.begin(), 4,
                                clips[i][index].begin() + 4*corner);
                }
            }
            if (drawRay) {
                // Give the same spatial ray a soft, thin camera-facing edge in each eye.
                V side = cross(sub(rayEnd, rayStart), sub(view.pose.position, rayStart));
                const float length = std::sqrt(side.x*side.x + side.y*side.y + side.z*side.z);
                side = length > 0.00001f ? mul(side, 1.0f / length) : rotate(input.aim.orientation, {1, 0, 0});
                for (int corner = 0; corner < 4; ++corner) {
                    const V end = corner & 2 ? rayEnd : rayStart;
                    const auto point = add(end, mul(side, (corner & 1 ? 1 : -1) * (corner & 2 ? 0.0024f : 0.0038f)));
                    const auto clip = project(inEye(view.pose, point), l, r, d, u);
                    std::copy_n(std::array<float, 4>{clip.x, clip.y, clip.z, clip.w}.begin(), 4, rayClips[i].begin() + 4*corner);
                }
            }
            auto& pv = projectionViews[i];
            pv.type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;
            pv.pose = view.pose;
            pv.fov = view.fov;
            pv.subImage.swapchain = eyes[i].chain;
            pv.subImage.imageRect.extent = eyes[i].extent;
        }
        if (!submitted) {
            INFO("Projection views flags=0x%llx fov L=(%.3f,%.3f,%.3f,%.3f) R=(%.3f,%.3f,%.3f,%.3f)",
                 (unsigned long long)lastViewFlags, views[0].fov.angleLeft, views[0].fov.angleRight,
                 views[0].fov.angleDown, views[0].fov.angleUp, views[1].fov.angleLeft, views[1].fov.angleRight,
                 views[1].fov.angleDown, views[1].fov.angleUp);
        }
        // Wait for both targets before drawing; never submit one new eye with one stale eye.
        for (auto& eye : eyes) {
            if (!eye.acquired) {
                XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
                if (!XR_OK(xrAcquireSwapchainImage(eye.chain, &acquire, &eye.index))) return false;
                eye.acquired = true;
            }
            if (eye.waited) continue;
            XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
            wait.timeout = 3000000;
            const auto result = xrWaitSwapchainImage(eye.chain, &wait);
            if (result == XR_TIMEOUT_EXPIRED) { ++timeouts; return true; }
            if (!xrOk(result, "xrWaitSwapchainImage(eye)")) return false;
            eye.waited = true;
        }
        drawState();
        glBindTexture(GL_TEXTURE_2D, source);
        const bool warpVideo = !panorama && depthValid && depthConfig
                && depthConfig == env->GetLongField(host, depthField);
        if (warpVideo) {
            glActiveTexture(GL_TEXTURE1);
            glBindTexture(GL_TEXTURE_2D, depthMap);
            glActiveTexture(GL_TEXTURE0);
        }
        glClearColor(0, 0, 0, room ? 0 : 1);
        bool ok = true;
        GLuint eyeTextures[2]{};
        for (size_t i = 0; i < eyes.size(); ++i) {
            auto& eye = eyes[i];
            if (eye.index < eye.images.size()) {
                if (bindTarget(eye.images[eye.index].image, eye.extent.width, eye.extent.height)) {
                    eyeTextures[i] = eye.images[eye.index].image;
                    glClear(GL_COLOR_BUFFER_BIT);
                    if (panorama) drawPanorama(views[i], projection, stereo, int(i));
                    else drawScene(views[i], scene);
                    glEnable(GL_BLEND);
                    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
                    if (ambient) drawAmbient(views[i], panels[0], room, warpVideo);
                    glUseProgram(projectProgram);
                    if (warpVideo) {
                        const auto edge = depthEdges(depthConfig);
                        glUniform4f(depthRectUniform, float(edge[0]) / producerW, float(edge[1]) / producerH,
                                    float(edge[2] - edge[0]) / producerW, float(edge[3] - edge[1]) / producerH);
                    }
                    for (int index = 0; index < DrawCount; ++index) {
                        if (!drawPanel[index]) continue;
                        const auto& panel = drawPanels[index];
                        const bool dock = index == Dock;
                        const bool page = index == Page;
                        const bool cursorOnPanel = (dock && panelCursor.panel == 1) ||
                            (page && panelCursor.panel == 0);
                        const float displayDot = drawRay && cursorOnPanel ? panelCursor.local.u : -1.0f;
                        glUniform4f(cursorUniform, displayDot, 1.0f - panelCursor.local.v, panel.width / panel.height,
                            grab.held() ? 2.0f : (gesture.state == browser_input::Gesture::State::Dragging ? 1.0f : 0.0f));
                        const auto rect = sourceRect(panel);
                        glUniform4fv(sourceRectUniform, 1, rect.data());
                        const bool mask = dock || (page && pointerMode == browser_input::CinemaMode::Picker);
                        glUniform3f(panelMaskUniform, float(panel.columns), float(panel.rows),
                                    mask ? browser_input::cinemaCornerRadius : 0.0f);
                        glUniform2f(maskPaddingUniform, dock ? browser_input::dockPaddingX : 0.0f,
                                    dock ? browser_input::dockPaddingY : 0.0f);
                        glUniform4fv(clipUniform, 4, clips[i][index].data());
                        // Near pixels move toward the center between the eyes (crossed disparity).
                        glUniform1f(depthWarpUniform, warpVideo && page ? (i == 0 ? 0.018f : -0.018f) : 0.0f);
                        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
                    }
                    if (spatial) drawDanmaku(views[i]);
                    glDisable(GL_BLEND);
                    if (drawRay) {
                        glUseProgram(rayProgram);
                        if (grab.held()) glUniform3f(rayColorUniform, 1, 0.68f, 0.22f);
                        else if (input.trigger >= 0.35f) glUniform3f(rayColorUniform, 0.18f, 0.87f, 0.41f);
                        else glUniform3f(rayColorUniform, 1, 1, 1);
                        glUniform4fv(rayClipUniform, 4, rayClips[i].data());
                        glEnable(GL_BLEND);
                        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA,
                                            room ? GL_ONE : GL_ZERO, room ? GL_ONE_MINUS_SRC_ALPHA : GL_ONE);
                        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
                        glDisable(GL_BLEND);
                    }
                } else ok = false;
                unbindTarget();
            } else {
                ERR("Bad eye=%zu swapchain index=%u", i, eye.index);
                ok = false;
            }
        }
        if (replaceEyes && ok) {
            XrSpaceLocation head{XR_TYPE_SPACE_LOCATION};
            const bool tracked = xrLocateSpace(viewSpace, localSpace, time, &head) == XR_SUCCESS &&
                (head.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT);
            if (tracked) {
                const auto& q = head.pose.orientation;
                const float rotation[] = {q.x, q.y, q.z, q.w};
                const bool copied = eyes[0].extent.width == eyes[1].extent.width &&
                    eyes[0].extent.height == eyes[1].extent.height &&
                    cinema_sxr::submit(eyeTextures, eyes[0].extent.width, eyes[0].extent.height,
                                       rotation, cameraProjection.data(), room, srgb);
                if (!copied) {
                    fallBackToMonado();
                    if (room) reportCameraFailure();
                } else if (room && cameraStart == Clock::time_point{}) {
                    cameraStart = Clock::now();
                }
            } else cinema_sxr::stop();
        } else if (!ok) cinema_sxr::stop();
        for (auto& eye : eyes) {
            XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
            if (XR_OK(xrReleaseSwapchainImage(eye.chain, &release))) eye.acquired = eye.waited = false;
            else ok = false;
        }
        rendered = glOk("projection draw") && ok;
        return rendered;
    }

    bool locateInitialQuad(XrTime predictedTime) {
        XrSpaceLocation view{XR_TYPE_SPACE_LOCATION};
        if (!XR_OK(xrLocateSpace(viewSpace, localSpace, predictedTime, &view))) return false;
        constexpr XrSpaceLocationFlags required = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT;
        if ((view.locationFlags & required) != required) {
            if (!waitingLogged) {
                INFO("Waiting for valid VIEW pose in LOCAL flags=0x%llx", (unsigned long long)view.locationFlags);
                waitingLogged = true;
            }
            return true;
        }
        homeQuad = localQuad = quadPoseInLocal(view.pose);
        anchored = true;
        INFO("Browser quad anchored in LOCAL flags=0x%llx center=(%.3f,%.3f,%.3f)",
             (unsigned long long)view.locationFlags, localQuad.position.x, localQuad.position.y, localQuad.position.z);
        return true;
    }

    bool poll(bool stopping, bool& quit) {
        for (;;) {
            XrEventDataBuffer event{XR_TYPE_EVENT_DATA_BUFFER};
            const auto res = xrPollEvent(instance, &event);
            if (res == XR_EVENT_UNAVAILABLE) return true;
            if (!xrOk(res, "xrPollEvent")) return false;
            if (event.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) { quit = true; return true; }
            if (event.type == XR_TYPE_EVENT_DATA_INTERACTION_PROFILE_CHANGED && inputEnabled) {
                const auto* changed = reinterpret_cast<const XrEventDataInteractionProfileChanged*>(&event);
                if (changed->session == session) logInputProfile();
            }
            if (event.type != XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) continue;
            const auto* e = reinterpret_cast<const XrEventDataSessionStateChanged*>(&event);
            if (e->session != session) continue;
            if (state == XR_SESSION_STATE_FOCUSED && e->state != XR_SESSION_STATE_FOCUSED) {
                finishInput(false);
                stopSxr();
            }
            state = e->state;
            if (state == XR_SESSION_STATE_FOCUSED && inputEnabled) logInputProfile();
            INFO("XR state=%d", int(state));
            if (state == XR_SESSION_STATE_READY && !begun && !stopping) {
                XrSessionBeginInfo begin{XR_TYPE_SESSION_BEGIN_INFO};
                begin.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                if (!XR_OK(xrBeginSession(session, &begin))) return false;
                begun = true;
            } else if (state == XR_SESSION_STATE_STOPPING && begun) {
                if (!XR_OK(xrEndSession(session))) return false;
                begun = false;
                INFO("xrEndSession=0");
            } else if (state == XR_SESSION_STATE_EXITING || state == XR_SESSION_STATE_LOSS_PENDING) {
                quit = true;
                return true;
            }
        }
    }

    int loop() {
        env->CallVoidMethod(host, ready);
        if (!jniOk(env, "notify consumer ready")) return 3;
        auto start = Clock::now(), stats = start, requested = start;
        bool quit = false, exitSent = false;
        uint64_t frames = 0, statsNew = 0, layers = 0;
        double waitMs = 0, updateMs = 0, blitMs = 0, eyeMs = 0, endMs = 0;
        while (!quit) {
            const bool stopping = env->GetBooleanField(host, stop);
            if (!poll(stopping, quit)) return 4;
            if (quit || (stopping && !begun)) break;
            if (stopping && !exitSent) {
                stopSxr();
                requested = Clock::now();
                const auto res = xrRequestExitSession(session);
                INFO("xrRequestExitSession=%d", int(res));
                exitSent = true;
            }
            if (exitSent && Clock::now() - requested > 2s) {
                ERR("No STOPPING transition within 2s; destroying only this probe session");
                return 5;
            }
            if (!stopping && !submitted && Clock::now() - start > 16s) {
                ERR("No first quad in 16s: state=%d notifications=%d new=%llu anchored=%d", int(state), drained,
                    (unsigned long long)newFrames, int(anchored));
                return 6;
            }
            if (begun) {
                auto t = Clock::now();
                XrFrameWaitInfo wait{XR_TYPE_FRAME_WAIT_INFO};
                XrFrameState frame{XR_TYPE_FRAME_STATE};
                if (!XR_OK(xrWaitFrame(session, &wait, &frame))) return 7;
                waitMs += ms(t);
                XrFrameBeginInfo begin{XR_TYPE_FRAME_BEGIN_INFO};
                const auto br = xrBeginFrame(session, &begin);
                if (br != XR_FRAME_DISCARDED && !xrOk(br, "xrBeginFrame")) return 7;
                t = Clock::now();
                bool ok = stopping || drain();
                updateMs += ms(t);
                t = Clock::now();
                const bool eligible = ok && !stopping && frame.shouldRender && newFrames;
                if (eligible) ok = refreshSource();
                blitMs += ms(t);
                t = Clock::now();
                bool submit = false;
                if (eligible && ok && !anchored) ok = locateInitialQuad(frame.predictedDisplayTime);
                const XrPosef previousPose = localQuad;
                const float previousScale = panelScale;
                float wheelAmount = 0;
                cursor = {};
                bool inputUsable = false;
                backSampleValid = false;
                const jlong inputAt = uptimeMs();
                if (eligible && ok && anchored) {
                    pointerMode = static_cast<browser_input::CinemaMode>(
                        env->GetStaticIntField(hostClass, pointerModeField));
                    updateDepth();
                    sampleInput(frame.predictedDisplayTime);
                    inputUsable = prepareInput(frame.predictedDisplayTime, inputAt, wheelAmount);
                    ok = renderProjection(frame.predictedDisplayTime, submit);
                }
                eyeMs += ms(t);
                XrCompositionLayerProjection projection{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
                projection.space = localSpace;
                projection.viewCount = uint32_t(projectionViews.size());
                projection.views = projectionViews.data();
                const auto* layer = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&projection);
                XrFrameEndInfo end{XR_TYPE_FRAME_END_INFO};
                end.displayTime = frame.predictedDisplayTime;
                end.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
                end.layerCount = submit ? 1u : 0u;
                end.layers = submit ? &layer : nullptr;
                t = Clock::now();
                const auto ended = xrEndFrame(session, &end);
                const bool presented = submit && br == XR_SUCCESS && ended == XR_SUCCESS;
                if (!presented) {
                    localQuad = previousPose;
                    panelScale = previousScale;
                    panelW = basePanelW * panelScale;
                    panelH = basePanelH * panelScale;
                }
                if (!XR_OK(ended) || !ok) return 8;
                endMs += ms(t);
                if (presented && showDock && visibility.awaitingIntro &&
                    state == XR_SESSION_STATE_FOCUSED) {
                    const jlong now = uptimeMs();
                    if (firstFocusedDockAt < 0) firstFocusedDockAt = now;
                    constexpr jlong startupGraceMs = 8000;
                    const bool outputReady = cinema_sxr::hasPresented() || sxrUnavailable ||
                        now - firstFocusedDockAt >= startupGraceMs;
                    if (visibility.onDockPresented(now, outputReady)) {
                        INFO("Cinema dock intro started mode=%d sxr=%d",
                             int(pointerMode), int(cinema_sxr::hasPresented()));
                    }
                }
                if (presented && !presentedOnce) {
                    presentedOnce = true;
                    env->CallVoidMethod(host, firstPresented);
                    if (!jniOk(env, "notify first presentation")) return 8;
                }
                finishInput(presented, inputUsable, wheelAmount, inputAt);
                ++frames;
                if (submit) {
                    ++layers;
                    if (++submitted == 1) INFO("First projection views=2 layers=1 panel=%.3fx%.3fm distance=%.3fm ts=%lld",
                                                panelW, panelH, kQuadDistance, (long long)lastTs);
                }
            } else {
                if (!stopping && !drain()) return 9;
                std::this_thread::sleep_for(8ms);
            }
            const double sampleMs = ms(stats);
            if (sampleMs >= 2000) {
                const auto denom = std::max<uint64_t>(1, frames);
                INFO("sample %.0fms state=%d appFrames=%llu projectionFrames=%llu newFlutter=%llu totalFlutter=%llu "
                     "ts=%lld signals=%d viewFlags=0x%llx timeouts=%llu invalidViews=%llu "
                     "wait/update/copy+mip/eyes/end CPU avg ms=%.2f/%.2f/%.2f/%.2f/%.2f",
                     sampleMs, int(state), (unsigned long long)frames, (unsigned long long)layers,
                     (unsigned long long)(newFrames - statsNew), (unsigned long long)newFrames,
                     (long long)lastTs, drained, (unsigned long long)lastViewFlags, (unsigned long long)timeouts,
                     (unsigned long long)invalidViews, waitMs/denom, updateMs/denom, blitMs/denom, eyeMs/denom, endMs/denom);
                stats = Clock::now();
                statsNew = newFrames;
                frames = layers = 0;
                waitMs = updateMs = blitMs = eyeMs = endMs = 0;
            }
        }
        INFO("Frame loop stopped state=%d result=%s", int(state), env->GetBooleanField(host, stop) ? "requested" : "runtime");
        return 0;
    }

    bool releaseXr() {
        stopSxr();
        if (touchCallback && backCallback && wheelCallback && seekCallback && speedBoostCallback) finishInput(false);
        const auto t = Clock::now();
        // EndSession is issued only on STOPPING. Keep the ownership gate until teardown completes.
        for (auto& eye : eyes) if (eye.chain != XR_NULL_HANDLE) XR_OK(xrDestroySwapchain(eye.chain));
        if (aimSpace != XR_NULL_HANDLE) XR_OK(xrDestroySpace(aimSpace));
        if (localSpace != XR_NULL_HANDLE) XR_OK(xrDestroySpace(localSpace));
        if (viewSpace != XR_NULL_HANDLE) XR_OK(xrDestroySpace(viewSpace));
        const auto sessionResult = session == XR_NULL_HANDLE ? XR_SUCCESS : xrDestroySession(session);
        XR_OK(sessionResult);
        if (sessionResult == XR_SUCCESS && eglGetCurrentContext() != EGL_NO_CONTEXT) cinema_sxr::release(env);
        if (browserActions != XR_NULL_HANDLE) XR_OK(xrDestroyActionSet(browserActions));
        const auto instanceResult = instance == XR_NULL_HANDLE ? XR_SUCCESS : xrDestroyInstance(instance);
        XR_OK(instanceResult);
        const auto remaining = runtimeBase ? findDreamProMonado() : RuntimeMapping{};
        const bool mappingRetained = runtimeBase && remaining.count == 1 && remaining.base == runtimeBase;
        INFO("r33 browser XR teardown session=%d instance=%d imageRetained=%d %.1fms",
             int(sessionResult), int(instanceResult), int(mappingRetained), ms(t));
        return sessionResult == XR_SUCCESS && instanceResult == XR_SUCCESS
            && (instance == XR_NULL_HANDLE || mappingRetained);
    }

    ~Probe() {
        if (eglGetCurrentContext() != EGL_NO_CONTEXT) {
            if (attached) {
                env->CallVoidMethod(texture, detach); // Deletes the attached external texture name.
                jniOk(env, "SurfaceTexture.detachFromGLContext");
            } else if (oes) glDeleteTextures(1, &oes);
            if (program) glDeleteProgram(program);
            if (projectProgram) glDeleteProgram(projectProgram);
            if (rayProgram) glDeleteProgram(rayProgram);
            if (sceneProgram) glDeleteProgram(sceneProgram);
            if (panoramaProgram) glDeleteProgram(panoramaProgram);
            if (ambientSampleProgram) glDeleteProgram(ambientSampleProgram);
            if (ambientGlowProgram) glDeleteProgram(ambientGlowProgram);
            if (danmakuProgram) glDeleteProgram(danmakuProgram);
            glDeleteTextures(GLsizei(ambientTargets.size()), ambientTargets.data());
            if (source) glDeleteTextures(1, &source);
            if (depthFence) glDeleteSync(depthFence);
            if (depthMap) glDeleteTextures(1, &depthMap);
            if (depthCapture) glDeleteTextures(1, &depthCapture);
            if (depthFbo) glDeleteFramebuffers(1, &depthFbo);
            if (depthPbo) glDeleteBuffers(1, &depthPbo);
            if (fbo) glDeleteFramebuffers(1, &fbo);
            if (vao) glDeleteVertexArrays(1, &vao);
        }
        if (eglInitialized) {
            eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            if (pbuffer != EGL_NO_SURFACE) eglDestroySurface(display, pbuffer);
            if (context != EGL_NO_CONTEXT) eglDestroyContext(display, context);
            // The Flutter engine also uses EGL_DEFAULT_DISPLAY; never terminate its display.
            eglReleaseThread();
        }
    }
};
} // namespace

extern "C" JNIEXPORT jint JNICALL
Java_com_example_piliplus_browserprobe_BrowserProbe_nativeRun(JNIEnv* env, jobject host, jobject activity,
                                                             jobject texture, jint width, jint height, jint pageRows) {
    if (width <= 0 || pageRows <= 0 || (height != pageRows && height - pageRows != browser_geometry::cinemaAtlasRows)) return 1;
    Probe probe{env, host, activity, texture, width, height, pageRows};
    const int result = probe.initJni() && probe.initXr() && probe.initSession() ? probe.loop() : 2;
    return probe.releaseXr() ? result : kTeardownUnproven;
}
