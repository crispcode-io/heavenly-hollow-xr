// PICO and Android XR (Samsung Galaxy XR) entry point: NativeActivity + OpenXR + EGL/GLES 3. No Java, no engine.
// One APK for both: every vendor feature is picked at run time from the runtime's extension list.
//
// Frame pipeline (one frame of latency on the sand, none on tools/hands):
//   xrWaitFrame -> locate views + hands at predicted display time -> wait for the sim thread
//   -> game.update (tools edit the sand) -> upload changed bands -> kick the sim step (workers)
//   -> render both eyes in one multiview pass while the sim runs -> xrEndFrame.
//
// Debug properties (adb shell setprop <name> <value>, then restart the app):
//   debug.sandbox.passthrough  0 = virtual room, 1 = auto (alpha blend first), 2 = XR_FB_passthrough layer
//   debug.sandbox.hz           requested refresh rate (default 90)
//   debug.sandbox.msaa         MSAA samples (default 4)
//   debug.sandbox.multiview    0 = render each eye separately
//   debug.sandbox.foveation    0..3 Qualcomm foveated rendering level (default 2)
//   debug.sandbox.srgb         0 = linear RGBA8 swapchain with sRGB encoding in the shader
//   debug.sandbox.scale        render resolution scale in percent (default 100)
//   debug.sandbox.replace      1 = ignore the saved table placement
//   debug.sandbox.autoplace    1 = put the sandbox in front of you without touching the table
//   debug.sandbox.demo         1 = scripted hand digs, pours and sprays on a loop (perf soak / emulator)
//   debug.sandbox.mode         0 = sandbox, 1 = Tide (survive the waves)
//   debug.sandbox.pottle       1 = Pottle (the skinned snail) arrives as soon as the garden is built, and stays
//   debug.sandbox.weather      hold the weather: 0 clear, 1 overcast, 2 drizzle, 3 rain (default: it drifts)
//   debug.sandbox.crowd        N = keep N Pottles on the plot, wandering and reacting (the crowd benchmark)
//   debug.sandbox.crowdmix     1 = the crowd is a mix of every kind with a model (one of each, then round again)
//   The crowd savings (2026-11-16), each on by default; set one to 0 to time the frame without it:
//   debug.sandbox.cull         0 = draw every creature whether in view or not, and pose every one (default 1)
//   debug.sandbox.blobs        0 = far creatures cast their body into the shadow map; N = blob shadows from N/100
//                              metres over size out (default 85, where LOD 2 starts)
//   debug.sandbox.animrate     0 = pose every creature from its clips every frame (default 1: every 2nd frame at
//                              LOD 1, every 3rd at LOD 2, blended in between)
//   debug.sandbox.tribudget    thousand triangles for the creatures in view, past which the furthest go down a LOD
//                              (default 200; 0 = no budget)
//   debug.sandbox.weights2     0 = LOD 2 skinned with up to four bone weights (default 1: two)
//   debug.sandbox.lod          0..2 = draw every skinned creature at this LOD (default -1: by distance)
//   debug.sandbox.skinfast     0 = shade creatures entirely per pixel, as before 2026-11-12 (default 1: the fast path)
//   debug.sandbox.toon         1 = look C (2026-11-24, docs/ux/2026-11-24_toon): the creatures lit in two soft bands with
//                              a dusky-violet shade and a thin ink line; 2 = three crisp bands (default 0: as shipped)
//   debug.sandbox.toonink      the ink line's width in 1/10000 of the distance to the eye (default 6 with toon, else 0)
//   debug.sandbox.benchview    1 = draw from a fixed seat over the plot whatever the head does (repeatable timing)
//   debug.sandbox.sun          1 = a TIME row on the settings panel that skips to the next part of the day (the old SUN button)
//   debug.sandbox.places       1 = the PLACES board opens before Ring I is done (five lanterns)
//   debug.sandbox.firstten     1 = the First Lantern (the guided first ten minutes) starts whatever is saved, in a new
//                              garden kept apart from yours (garden.bin.review): the same ten minutes every time
//   debug.sandbox.record       1 = record both hands' joints at 30 Hz to <app data>/hands.hand (adb pull it; a recording
//                              copied to assets/lesson/<beat>.hand becomes that beat's ghost hand)
//   debug.sandbox.lang         en or zh-Hans: the language of the game's text (default: the one chosen on the
//                              settings panel, else the system language: Chinese gives zh-Hans, anything else English)
//   debug.sandbox.skip         leave things out, to see what each costs: 1 decorations and tufts, 2 water, 4 sand,
//                              8 props and rocks, 32 skinned creatures, 64 the shadow map (drawn once, then kept),
//                              128 mist and glow
// Steady bare hands (game/hand_filter.h; each on by default, 0 to compare with bare hands as they were before 2026-11-16):
//   debug.sandbox.handfilter   0 = every hand filter below off at once
//   debug.sandbox.handgrace    ms a hand the tracker has lost is held (still holding what it held) before it lets go
//                              (default 400; 0 = the old 0.25 s freeze, and a hand whose joints drop out while its grip
//                              pose stays valid turns into a "controller" hand at once, as before)
//   debug.sandbox.handsmooth   0 = the joints as the runtime gives them, 1 = One Euro smoothing
//   debug.sandbox.handsteady   0 = gestures (grab, pinch, the fist, a free hand, a still hand, palm up, a cupped
//                              hand's handful) read raw each frame, 1 = with hysteresis and a short debounce
//   debug.sandbox.handradii    0 = the old radii check (a sizes test: Galaxy XR's uniform 10 mm passes it),
//                              1 = runtime radii that are all equal are never trusted (PICO 15 mm, Galaxy XR 10 mm)
// The log says "Hands: ... back after N ms" for each loss ridden out and "lost for over N ms" for each one that let go.
// The three hand fixes of 2026-11-17 (Game::acts; each on by default, set to 0 to compare with how it was):
//   debug.sandbox.scoophold    0 = a bare hand holds the scoop pointing wherever it pointed when it was taken (from the
//                              rack: straight ahead along the index finger), 1 = like a trowel, the blade out between
//                              thumb and index finger
//   debug.sandbox.scoopangle   degrees the blade is turned from the fingers toward the thumb (default 40)
//   debug.sandbox.scooppour    degrees of tilt at which the scoop starts to pour (default 30; it runs freely 50 further
//                              on). 0 = as before: it starts at 66 and runs freely at 110
//   debug.sandbox.toolhold     0 = a tool taken by a pinch is dropped when finger and thumb part, 1 = it stays held while
//                              the middle and ring fingers are curled, the index finger free, until the whole hand opens
//   debug.sandbox.buttonsink   0 = a button is pressed while a fingertip is in a 21 mm slab at its face, 1 = it sinks with
//                              the fingertip, fires once at half travel and needs the finger back out 15 mm (game/press.h)
//   debug.sandbox.fitgrip      (2026-11-27) 1 = a bare hand's tool eases into a working hold read from the hand (out ahead,
//                              leaning into the bed, levelled for the wrist), 0 = as it was taken (and scoophold applies)
#include "game/garden_walk.h"
#include <android/asset_manager.h>
#include <android/configuration.h>
#include <android/log.h>
#include <android_native_app_glue.h>
#include "core/assets.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl32.h>
#include <jni.h>
#include <sys/system_properties.h>
#include <unistd.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include "core/jobs.h"
#include "core/log.h"
#include "core/sound_mixer.h"
#include "game/demo.h"
#include "game/game.h"
#include "game/text.h"
#include "render/renderer.h"
#include "sim/terrain.h"

// GL extension entry points (declared locally so we don't depend on gl2ext.h versions).
typedef void(GL_APIENTRYP PFN_FBTexMultiviewOVR)(GLenum, GLenum, GLuint, GLint, GLint, GLsizei);
typedef void(GL_APIENTRYP PFN_FBTexMSMultiviewOVR)(GLenum, GLenum, GLuint, GLint, GLsizei, GLint, GLsizei);
typedef void(GL_APIENTRYP PFN_TexFoveationQCOM)(GLuint, GLuint, GLuint, GLfloat, GLfloat, GLfloat, GLfloat, GLfloat);
#ifndef GL_TEXTURE_FOVEATED_FEATURE_BITS_QCOM
#define GL_TEXTURE_FOVEATED_FEATURE_BITS_QCOM 0x8BFB
#define GL_FOVEATION_ENABLE_BIT_QCOM 0x00000001
#define GL_FOVEATION_SCALED_BIN_METHOD_BIT_QCOM 0x00000002
#endif

namespace {

int prop(const char* name, int def) {
    char v[PROP_VALUE_MAX] = {};
    if (__system_property_get(name, v) > 0) return atoi(v);
    return def;
}

#define XR_CHECK(call)                                                          \
    do {                                                                        \
        XrResult r_ = (call);                                                   \
        if (XR_FAILED(r_)) LOGE("%s failed: %d (%s:%d)", #call, r_, __FILE__, __LINE__); \
    } while (0)

Pose toPose(const XrPosef& p) {
    return {vec3(p.position.x, p.position.y, p.position.z), quat(p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w)};
}

struct App {
    android_app* app = nullptr;
    bool resumed = false;
    // The table goes back where it sits from the player (Game::anchorTableToHead) at launch, on each resume, when the
    // headset comes back on (focus back after a while away) and when the runtime recentres: from wherever they are now.
    bool anchorPending = true;
    double unfocusedAt = -1;
    Phase anchorPhase = Phase::Menu;
    float musicBase = 1, fxBase = 1;   // debug.sandbox.musicvolume / fxvolume; the journal's levels scale them
    int musicSeen = -1, soundSeen = -1;

    // OpenXR
    XrInstance instance = XR_NULL_HANDLE;
    XrSystemId system = XR_NULL_SYSTEM_ID;
    XrSession session = XR_NULL_HANDLE;
    XrSessionState sessionState = XR_SESSION_STATE_UNKNOWN;
    bool sessionRunning = false, exitRequested = false;
    XrSpace appSpace = XR_NULL_HANDLE, viewSpace = XR_NULL_HANDLE;
    XrReferenceSpaceType appSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    bool localFloorEnabled = false;
    std::vector<XrEventDataReferenceSpaceChangePending> spaceChanges;
    bool floorRelative() const { return appSpaceType != XR_REFERENCE_SPACE_TYPE_LOCAL; }
    std::vector<std::string> exts;
    bool hasExt(const char* e) const { for (auto& s : exts) if (s == e) return true; return false; }
    std::vector<const char*> enabled;
    bool extHand = false, extBD = false, extPassthrough = false, extRefresh = false, extPerf = false;
    bool extThreads = false, eyeSupported = false;
    XrAction eyeAction = XR_NULL_HANDLE;
    XrSpace eyeSpace = XR_NULL_HANDLE;
    // Hand tracking: one tracker per hand, giving the 26 joints the game's bare hands are made of.
    bool extHandJoints = false;
    XrHandTrackerEXT handTracker[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE};
    PFN_xrLocateHandJointsEXT locateHandJoints = nullptr;
    // Android XR gates the joints behind the runtime permission android.permission.HAND_TRACKING (PICO doesn't):
    // asked for at start, then checked once a second until granted, when the trackers are made again.
    bool handPermPending = false;
    double handPermCheckT = 0;
    bool controllerInHand[2] = {false, false};   // the hand's input comes from a controller, not the hand itself
    int jointSig[2] = {-1, -1};
    int handLogTick = 0;
    int soundLogTick = 0;
    Audio audio;
    float volume = 0.7f;
    int mainTid = 0;

    // Swapchain
    XrSwapchain swapchain = XR_NULL_HANDLE;
    int width = 0, height = 0;
    std::vector<XrSwapchainImageOpenGLESKHR> images;
    std::vector<GLuint> fbos;  // multiview: one per image; else two per image (one per eye)
    GLuint depthTex = 0;
    XrViewConfigurationView viewCfg[2] = {{XR_TYPE_VIEW_CONFIGURATION_VIEW}, {XR_TYPE_VIEW_CONFIGURATION_VIEW}};
    XrEnvironmentBlendMode blendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    bool passthrough = false;       // the headset can show the real room
    bool ptNow = false;             // and shows it this frame (not while the cozy room is up)
    bool opaqueOk = false;          // OPAQUE is among the blend modes (the cozy room)
    XrPassthroughFB ptHandle = XR_NULL_HANDLE;
    XrPassthroughLayerFB ptLayer = XR_NULL_HANDLE;

    // EGL / GL
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLConfig config = nullptr;
    EGLContext context = EGL_NO_CONTEXT;
    EGLSurface surface = EGL_NO_SURFACE;
    bool multiview = false, manualGamma = false;
    int msaa = 4;
    PFN_FBTexMultiviewOVR fbTexMultiview = nullptr;
    PFN_FBTexMSMultiviewOVR fbTexMSMultiview = nullptr;
    PFN_TexFoveationQCOM texFoveation = nullptr;
    // Foveated rendering (QCOM): the base level from debug.sandbox.foveation, and per swapchain image the mode it was
    // last set to (0 off, 1 wide, 2 base; -1 not set). Eased while the player reads (Game::uiReading).
    int fovLevel = 0;
    std::vector<int> fovMode;

    // Input
    XrActionSet actionSet = XR_NULL_HANDLE;
    XrAction aGrip = XR_NULL_HANDLE, aAim = XR_NULL_HANDLE, aGrab = XR_NULL_HANDLE, aUse = XR_NULL_HANDLE;
    XrAction aPrimary = XR_NULL_HANDLE, aSecondary = XR_NULL_HANDLE, aMenu = XR_NULL_HANDLE, aHaptic = XR_NULL_HANDLE;
    XrAction aStick = XR_NULL_HANDLE;   // thumbstick: turns the garden a notch at a time
    XrPath handPath[2] = {XR_NULL_PATH, XR_NULL_PATH};
    XrSpace gripSpace[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE}, aimSpace[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE};
    bool focused = false;
    int inputSig[2] = {-1, -1};  // last logged input state per hand

    // Game
    JobPool pool;
    AsyncTask simTask;
    float simDt = 1.f / 72;
    Game game;
    Renderer renderer;
    XrTime lastTime = 0;
    std::string placementFile;
    GardenWalk walk;
    bool gardenVisits = true;
    bool walkHandTracked[2] = {};
    bool autoplace = false, demo = false, pottleNow = false, benchView = false;
    int autoplaceFrames = 0, demoFrame = 0;
    HandDriver driver;
    std::vector<Seg> segs;

    // Stats
    double statT = 0, frameMsAcc = 0, frameMsMax = 0, simAcc = 0, simMax = 0, waitAcc = 0;
    double stage[8] = {0, 0, 0, 0, 0, 0, 0, 0};  // + begin, acquire/wait, end  // sim wait, game update + upload, prepare (+shadows), draw, release + end
    int statFrames = 0;
};

XrPath path(App& a, const char* s) {
    XrPath p = XR_NULL_PATH;
    xrStringToPath(a.instance, s, &p);
    return p;
}

template <typename T>
T getProc(XrInstance inst, const char* name) {
    PFN_xrVoidFunction f = nullptr;
    xrGetInstanceProcAddr(inst, name, &f);
    return reinterpret_cast<T>(f);
}

void handleCmd(android_app* app, int32_t cmd) {
    App& a = *static_cast<App*>(app->userData);
    switch (cmd) {
        case APP_CMD_RESUME: a.resumed = true; a.anchorPending = true; break;
        case APP_CMD_PAUSE:
            a.resumed = false;
            a.simTask.wait();      // the sim must be idle while the garden is written out
            a.game.saveGarden();
            break;
        case APP_CMD_DESTROY: a.exitRequested = true; break;
        default: break;
    }
}

// ---------------------------------------------------------------------------------------------
bool initEGL(App& a) {
    a.display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    eglInitialize(a.display, nullptr, nullptr);
    const EGLint cfgAttr[] = {EGL_RENDERABLE_TYPE, 0x40 /*EGL_OPENGL_ES3_BIT*/, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
                              EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
                              EGL_DEPTH_SIZE, 0, EGL_STENCIL_SIZE, 0, EGL_SAMPLES, 0, EGL_NONE};
    EGLint n = 0;
    if (!eglChooseConfig(a.display, cfgAttr, &a.config, 1, &n) || n == 0) { LOGE("eglChooseConfig failed"); return false; }
    for (int minor = 2; minor >= 0 && a.context == EGL_NO_CONTEXT; --minor) {
        const EGLint ctxAttr[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, minor, EGL_NONE};
        a.context = eglCreateContext(a.display, a.config, EGL_NO_CONTEXT, ctxAttr);
    }
    if (a.context == EGL_NO_CONTEXT) { LOGE("eglCreateContext failed"); return false; }
    const EGLint pbAttr[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
    a.surface = eglCreatePbufferSurface(a.display, a.config, pbAttr);
    if (!eglMakeCurrent(a.display, a.surface, a.surface, a.context)) { LOGE("eglMakeCurrent failed"); return false; }
    LOGI("GL: %s | %s | %s", glGetString(GL_VENDOR), glGetString(GL_RENDERER), glGetString(GL_VERSION));
    return true;
}

bool glHasExt(const char* name) {
    GLint n = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &n);
    for (GLint i = 0; i < n; ++i)
        if (!strcmp((const char*)glGetStringi(GL_EXTENSIONS, i), name)) return true;
    return false;
}

// ---------------------------------------------------------------------------------------------
// Android runtime permissions from native code (the app has no Java). The glue's thread is attached to the VM once and
// stays attached until exit.
JNIEnv* jniEnv(android_app* app) {
    JNIEnv* env = nullptr;
    if (app->activity->vm->GetEnv((void**)&env, JNI_VERSION_1_6) != JNI_OK) app->activity->vm->AttachCurrentThread(&env, nullptr);
    return env;
}

bool permissionGranted(android_app* app, const char* perm) {
    JNIEnv* env = jniEnv(app);
    if (!env) return false;
    jobject act = app->activity->clazz;
    jclass cls = env->GetObjectClass(act);
    jmethodID check = env->GetMethodID(cls, "checkSelfPermission", "(Ljava/lang/String;)I");
    jstring js = env->NewStringUTF(perm);
    jint r = check ? env->CallIntMethod(act, check, js) : -1;
    if (env->ExceptionCheck()) { env->ExceptionClear(); r = -1; }
    env->DeleteLocalRef(js);
    env->DeleteLocalRef(cls);
    return r == 0;   // PackageManager.PERMISSION_GRANTED
}

void requestPermission(android_app* app, const char* perm) {
    JNIEnv* env = jniEnv(app);
    if (!env) return;
    jobject act = app->activity->clazz;
    jclass cls = env->GetObjectClass(act);
    jmethodID req = env->GetMethodID(cls, "requestPermissions", "([Ljava/lang/String;I)V");
    jclass strCls = env->FindClass("java/lang/String");
    jstring js = env->NewStringUTF(perm);
    jobjectArray arr = env->NewObjectArray(1, strCls, js);
    if (req) env->CallVoidMethod(act, req, arr, jint(1));
    if (env->ExceptionCheck()) { env->ExceptionClear(); LOGE("requestPermissions(%s) threw", perm); }
    env->DeleteLocalRef(arr);
    env->DeleteLocalRef(js);
    env->DeleteLocalRef(strCls);
    env->DeleteLocalRef(cls);
}

// Is the permission defined on this system at all? (PICO has no android.permission.HAND_TRACKING.)
bool permissionKnown(android_app* app, const char* perm) {
    JNIEnv* env = jniEnv(app);
    if (!env) return false;
    jobject act = app->activity->clazz;
    jclass actCls = env->GetObjectClass(act);
    jmethodID getPm = env->GetMethodID(actCls, "getPackageManager", "()Landroid/content/pm/PackageManager;");
    jobject pm = getPm ? env->CallObjectMethod(act, getPm) : nullptr;
    bool known = false;
    if (pm && !env->ExceptionCheck()) {
        jclass pmCls = env->GetObjectClass(pm);
        jmethodID info = env->GetMethodID(pmCls, "getPermissionInfo", "(Ljava/lang/String;I)Landroid/content/pm/PermissionInfo;");
        jstring js = env->NewStringUTF(perm);
        jobject pi = info ? env->CallObjectMethod(pm, info, js, jint(0)) : nullptr;
        known = pi && !env->ExceptionCheck();   // NameNotFoundException when the system doesn't define it
        if (pi) env->DeleteLocalRef(pi);
        env->DeleteLocalRef(js);
        env->DeleteLocalRef(pmCls);
    }
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (pm) env->DeleteLocalRef(pm);
    env->DeleteLocalRef(actCls);
    return known;
}

bool initInstance(App& a) {
    PFN_xrInitializeLoaderKHR initLoader = nullptr;
    xrGetInstanceProcAddr(XR_NULL_HANDLE, "xrInitializeLoaderKHR", (PFN_xrVoidFunction*)&initLoader);
    if (initLoader) {
        XrLoaderInitInfoAndroidKHR li = {XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR};
        li.applicationVM = a.app->activity->vm;
        li.applicationContext = a.app->activity->clazz;
        XR_CHECK(initLoader((XrLoaderInitInfoBaseHeaderKHR*)&li));
    }
    uint32_t n = 0;
    xrEnumerateInstanceExtensionProperties(nullptr, 0, &n, nullptr);
    std::vector<XrExtensionProperties> props(n, {XR_TYPE_EXTENSION_PROPERTIES});
    xrEnumerateInstanceExtensionProperties(nullptr, n, &n, props.data());
    std::string all;
    for (auto& p : props) { a.exts.push_back(p.extensionName); all += p.extensionName; all += ' '; }
    LOGI("OpenXR extensions (%u): %s", n, all.c_str());

    a.enabled = {XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME, XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME};
    auto opt = [&](const char* e) { if (a.hasExt(e)) { a.enabled.push_back(e); return true; } return false; };
    a.localFloorEnabled = opt(XR_EXT_LOCAL_FLOOR_EXTENSION_NAME);
    a.extHand = opt("XR_EXT_hand_interaction");
    a.extBD = opt("XR_BD_controller_interaction");
    a.extPassthrough = opt("XR_FB_passthrough");
    a.extRefresh = opt("XR_FB_display_refresh_rate");
    a.extPerf = opt("XR_EXT_performance_settings");
    const bool eyeExtension = opt(XR_EXT_EYE_GAZE_INTERACTION_EXTENSION_NAME);
    a.extThreads = opt(XR_KHR_ANDROID_THREAD_SETTINGS_EXTENSION_NAME);
    a.extHandJoints = prop("debug.sandbox.handjoints", 1) && opt(XR_EXT_HAND_TRACKING_EXTENSION_NAME);

    XrInstanceCreateInfoAndroidKHR ai = {XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR};
    ai.applicationVM = a.app->activity->vm;
    ai.applicationActivity = a.app->activity->clazz;
    XrInstanceCreateInfo ci = {XR_TYPE_INSTANCE_CREATE_INFO};
    ci.next = &ai;
    strcpy(ci.applicationInfo.applicationName, "Sandbox");
    ci.applicationInfo.applicationVersion = 1;
    strcpy(ci.applicationInfo.engineName, "warlok-sandbox");
    ci.applicationInfo.engineVersion = 1;
    ci.applicationInfo.apiVersion = XR_API_VERSION_1_0;
    ci.enabledExtensionCount = uint32_t(a.enabled.size());
    ci.enabledExtensionNames = a.enabled.data();
    XrResult r = xrCreateInstance(&ci, &a.instance);
    if (XR_FAILED(r)) { LOGE("xrCreateInstance failed: %d", r); return false; }
    XrInstanceProperties ip = {XR_TYPE_INSTANCE_PROPERTIES};
    xrGetInstanceProperties(a.instance, &ip);
    LOGI("Runtime: %s %u.%u.%u", ip.runtimeName, XR_VERSION_MAJOR(ip.runtimeVersion), XR_VERSION_MINOR(ip.runtimeVersion),
         XR_VERSION_PATCH(ip.runtimeVersion));

    XrSystemGetInfo si = {XR_TYPE_SYSTEM_GET_INFO};
    si.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    r = xrGetSystem(a.instance, &si, &a.system);
    if (XR_FAILED(r)) { LOGE("xrGetSystem failed: %d", r); return false; }
    XrSystemProperties sp = {XR_TYPE_SYSTEM_PROPERTIES};
    XrSystemEyeGazeInteractionPropertiesEXT eye = {XR_TYPE_SYSTEM_EYE_GAZE_INTERACTION_PROPERTIES_EXT};
    if (eyeExtension) sp.next = &eye;
    a.eyeSupported = XR_SUCCEEDED(xrGetSystemProperties(a.instance, a.system, &sp)) && eye.supportsEyeGazeInteraction;
    LOGI("System: %s (vendor %u), max swapchain %ux%u", sp.systemName, sp.vendorId, sp.graphicsProperties.maxSwapchainImageWidth,
         sp.graphicsProperties.maxSwapchainImageHeight);
    return true;
}

void initActions(App& a) {
    XrActionSetCreateInfo asci = {XR_TYPE_ACTION_SET_CREATE_INFO};
    strcpy(asci.actionSetName, "gameplay");
    strcpy(asci.localizedActionSetName, "Gameplay");
    XR_CHECK(xrCreateActionSet(a.instance, &asci, &a.actionSet));
    a.handPath[0] = path(a, "/user/hand/left");
    a.handPath[1] = path(a, "/user/hand/right");
    auto make = [&](XrAction& out, const char* name, XrActionType type) {
        XrActionCreateInfo ci = {XR_TYPE_ACTION_CREATE_INFO};
        ci.actionType = type;
        strcpy(ci.actionName, name);
        strcpy(ci.localizedActionName, name);
        ci.countSubactionPaths = 2;
        ci.subactionPaths = a.handPath;
        XR_CHECK(xrCreateAction(a.actionSet, &ci, &out));
    };
    make(a.aGrip, "grip_pose", XR_ACTION_TYPE_POSE_INPUT);
    make(a.aAim, "aim_pose", XR_ACTION_TYPE_POSE_INPUT);
    make(a.aGrab, "grab", XR_ACTION_TYPE_FLOAT_INPUT);
    make(a.aUse, "use", XR_ACTION_TYPE_FLOAT_INPUT);
    make(a.aPrimary, "primary", XR_ACTION_TYPE_BOOLEAN_INPUT);
    make(a.aSecondary, "secondary", XR_ACTION_TYPE_BOOLEAN_INPUT);
    make(a.aMenu, "menu", XR_ACTION_TYPE_BOOLEAN_INPUT);
    make(a.aStick, "stick", XR_ACTION_TYPE_VECTOR2F_INPUT);
    make(a.aHaptic, "haptic", XR_ACTION_TYPE_VIBRATION_OUTPUT);

    struct B { XrAction act; const char* p; };
    auto suggest = [&](const char* profile, const std::vector<B>& full, const std::vector<B>& minimal) {
        for (int attempt = 0; attempt < 2; ++attempt) {
            const auto& list = attempt == 0 ? full : minimal;
            std::vector<XrActionSuggestedBinding> sb;
            for (auto& b : list) sb.push_back({b.act, path(a, b.p)});
            XrInteractionProfileSuggestedBinding s = {XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
            s.interactionProfile = path(a, profile);
            s.suggestedBindings = sb.data();
            s.countSuggestedBindings = uint32_t(sb.size());
            XrResult r = xrSuggestInteractionProfileBindings(a.instance, &s);
            if (XR_SUCCEEDED(r)) { LOGI("Bindings: %s%s", profile, attempt ? " (minimal)" : ""); return; }
            LOGW("Bindings for %s %s rejected (%d)", profile, attempt ? "minimal" : "full", r);
        }
    };
    if (a.eyeSupported) {
        XrActionCreateInfo eye = {XR_TYPE_ACTION_CREATE_INFO};
        eye.actionType = XR_ACTION_TYPE_POSE_INPUT;
        strcpy(eye.actionName, "selection_gaze");
        strcpy(eye.localizedActionName, "Look to select");
        if (XR_SUCCEEDED(xrCreateAction(a.actionSet, &eye, &a.eyeAction))) {
            XrActionSuggestedBinding binding{a.eyeAction, path(a, "/user/eyes_ext/input/gaze_ext/pose")};
            XrInteractionProfileSuggestedBinding profile = {XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
            profile.interactionProfile = path(a, "/interaction_profiles/ext/eye_gaze_interaction");
            profile.countSuggestedBindings = 1;
            profile.suggestedBindings = &binding;
            a.eyeSupported = XR_SUCCEEDED(xrSuggestInteractionProfileBindings(a.instance, &profile));
        } else a.eyeSupported = false;
    }
    auto poses = [&](std::vector<B>& v) {
        v.insert(v.end(), {{a.aGrip, "/user/hand/left/input/grip/pose"}, {a.aGrip, "/user/hand/right/input/grip/pose"},
                           {a.aAim, "/user/hand/left/input/aim/pose"}, {a.aAim, "/user/hand/right/input/aim/pose"}});
    };
    auto haptics = [&](std::vector<B>& v) {
        v.insert(v.end(), {{a.aHaptic, "/user/hand/left/output/haptic"}, {a.aHaptic, "/user/hand/right/output/haptic"}});
    };
    // Controllers with analog trigger + grip and A/B/X/Y.
    auto controller = [&](const char* profile, bool menuOnLeftOnly) {
        std::vector<B> min, full;
        poses(min);
        haptics(min);
        min.insert(min.end(), {{a.aUse, "/user/hand/left/input/trigger/value"}, {a.aUse, "/user/hand/right/input/trigger/value"},
                               {a.aGrab, "/user/hand/left/input/squeeze/value"}, {a.aGrab, "/user/hand/right/input/squeeze/value"}});
        full = min;
        full.insert(full.end(), {{a.aPrimary, "/user/hand/left/input/x/click"}, {a.aPrimary, "/user/hand/right/input/a/click"},
                                 {a.aSecondary, "/user/hand/left/input/y/click"}, {a.aSecondary, "/user/hand/right/input/b/click"},
                                 {a.aMenu, "/user/hand/left/input/menu/click"},
                                 {a.aStick, "/user/hand/left/input/thumbstick"}, {a.aStick, "/user/hand/right/input/thumbstick"}});
        if (!menuOnLeftOnly) full.push_back({a.aMenu, "/user/hand/right/input/menu/click"});
        suggest(profile, full, min);
    };
    {
        std::vector<B> v;
        poses(v);
        haptics(v);
        v.insert(v.end(), {{a.aUse, "/user/hand/left/input/select/click"}, {a.aUse, "/user/hand/right/input/select/click"},
                           {a.aGrab, "/user/hand/left/input/select/click"}, {a.aGrab, "/user/hand/right/input/select/click"},
                           {a.aMenu, "/user/hand/left/input/menu/click"}, {a.aMenu, "/user/hand/right/input/menu/click"}});
        suggest("/interaction_profiles/khr/simple_controller", v, v);
    }
    controller("/interaction_profiles/oculus/touch_controller", true);
    if (a.extBD) {
        controller("/interaction_profiles/bytedance/pico4_controller", true);
        controller("/interaction_profiles/bytedance/pico4s_controller", true);
        controller("/interaction_profiles/bytedance/pico_neo3_controller", false);
    }
    if (a.extHand) {
        std::vector<B> v;
        poses(v);
        v.insert(v.end(), {{a.aUse, "/user/hand/left/input/pinch_ext/value"}, {a.aUse, "/user/hand/right/input/pinch_ext/value"},
                           {a.aGrab, "/user/hand/left/input/grasp_ext/value"}, {a.aGrab, "/user/hand/right/input/grasp_ext/value"}});
        suggest("/interaction_profiles/ext/hand_interaction_ext", v, v);
    }
}

// One XR_EXT_hand_tracking tracker per hand. Called again (old trackers destroyed first) when Android XR grants
// android.permission.HAND_TRACKING after the session started, so the joints arrive without a restart.
void createHandTrackers(App& a) {
    if (!a.extHandJoints) {
        LOGI("Hand tracking: joints not in use (XR_EXT_hand_tracking missing or switched off)");
        return;
    }
    auto destroy = getProc<PFN_xrDestroyHandTrackerEXT>(a.instance, "xrDestroyHandTrackerEXT");
    for (auto& t : a.handTracker)
        if (t != XR_NULL_HANDLE) { if (destroy) destroy(t); t = XR_NULL_HANDLE; }
    XrSystemHandTrackingPropertiesEXT hp = {XR_TYPE_SYSTEM_HAND_TRACKING_PROPERTIES_EXT};
    XrSystemProperties sp = {XR_TYPE_SYSTEM_PROPERTIES};
    sp.next = &hp;
    xrGetSystemProperties(a.instance, a.system, &sp);
    auto create = getProc<PFN_xrCreateHandTrackerEXT>(a.instance, "xrCreateHandTrackerEXT");
    a.locateHandJoints = getProc<PFN_xrLocateHandJointsEXT>(a.instance, "xrLocateHandJointsEXT");
    int made = 0;
    if (hp.supportsHandTracking && create && a.locateHandJoints)
        for (int h = 0; h < 2; ++h) {
            XrHandTrackerCreateInfoEXT ci = {XR_TYPE_HAND_TRACKER_CREATE_INFO_EXT};
            ci.hand = h ? XR_HAND_RIGHT_EXT : XR_HAND_LEFT_EXT;
            ci.handJointSet = XR_HAND_JOINT_SET_DEFAULT_EXT;
            if (XR_SUCCEEDED(create(a.session, &ci, &a.handTracker[h]))) ++made;
            else a.handTracker[h] = XR_NULL_HANDLE;
        }
    LOGI("Hand tracking: system %s it, %d of 2 hand trackers created", hp.supportsHandTracking ? "supports" : "does not support", made);
}

bool initSession(App& a) {
    auto getReq = getProc<PFN_xrGetOpenGLESGraphicsRequirementsKHR>(a.instance, "xrGetOpenGLESGraphicsRequirementsKHR");
    XrGraphicsRequirementsOpenGLESKHR req = {XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR};
    if (getReq) XR_CHECK(getReq(a.instance, a.system, &req));
    if (!initEGL(a)) return false;

    XrGraphicsBindingOpenGLESAndroidKHR gb = {XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR};
    gb.display = a.display;
    gb.config = a.config;
    gb.context = a.context;
    XrSessionCreateInfo sci = {XR_TYPE_SESSION_CREATE_INFO};
    sci.next = &gb;
    sci.systemId = a.system;
    XrResult r = xrCreateSession(a.instance, &sci, &a.session);
    if (XR_FAILED(r)) { LOGE("xrCreateSession failed: %d", r); return false; }

    // STAGE survives sessions (so a saved table placement stays valid); fall back to LOCAL.
    uint32_t n = 0;
    xrEnumerateReferenceSpaces(a.session, 0, &n, nullptr);
    std::vector<XrReferenceSpaceType> spaces(n);
    xrEnumerateReferenceSpaces(a.session, n, &n, spaces.data());
    a.appSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    if (a.localFloorEnabled && std::find(spaces.begin(), spaces.end(), XR_REFERENCE_SPACE_TYPE_LOCAL_FLOOR_EXT) != spaces.end())
        a.appSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL_FLOOR_EXT;
    if (std::find(spaces.begin(), spaces.end(), XR_REFERENCE_SPACE_TYPE_STAGE) != spaces.end())
        a.appSpaceType = XR_REFERENCE_SPACE_TYPE_STAGE;
    XrReferenceSpaceCreateInfo rs = {XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    rs.poseInReferenceSpace.orientation.w = 1;
    rs.referenceSpaceType = a.appSpaceType;
    XR_CHECK(xrCreateReferenceSpace(a.session, &rs, &a.appSpace));
    rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    XR_CHECK(xrCreateReferenceSpace(a.session, &rs, &a.viewSpace));
    LOGI("App space: %s", a.appSpaceType == XR_REFERENCE_SPACE_TYPE_STAGE ? "STAGE" : a.floorRelative() ? "LOCAL_FLOOR" : "LOCAL (floor unavailable)");

    for (int h = 0; h < 2; ++h) {
        XrActionSpaceCreateInfo as = {XR_TYPE_ACTION_SPACE_CREATE_INFO};
        as.poseInActionSpace.orientation.w = 1;
        as.subactionPath = a.handPath[h];
        as.action = a.aGrip;
        XR_CHECK(xrCreateActionSpace(a.session, &as, &a.gripSpace[h]));
        as.action = a.aAim;
        XR_CHECK(xrCreateActionSpace(a.session, &as, &a.aimSpace[h]));
    }
    if (a.eyeSupported) {
        XrActionSpaceCreateInfo eye = {XR_TYPE_ACTION_SPACE_CREATE_INFO};
        eye.action = a.eyeAction;
        eye.poseInActionSpace.orientation.w = 1;
        a.eyeSupported = XR_SUCCEEDED(xrCreateActionSpace(a.session, &eye, &a.eyeSpace));
    }
    XrSessionActionSetsAttachInfo att = {XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    att.countActionSets = 1;
    att.actionSets = &a.actionSet;
    XR_CHECK(xrAttachSessionActionSets(a.session, &att));

    createHandTrackers(a);
    return true;
}

// The foveation of swapchain image k: 2 the base level (debug.sandbox.foveation: 1, 2 or 3 = gain 2, 4 or 8, full
// detail only within about a quarter of the view's half-width at level 2), 1 wide (gain 1: full detail out to the
// view's edges, less only in its corners), 0 off. (2026-11-23, Justin: menus "far away they look sharp and easy to
// read, up close they get blurry": up close a panel reaches out of the sharp middle into the coarse ring round it,
// and the eyes, not the head, move to read its edges.)
void setFoveation(App& a, size_t k, int mode) {
    if (a.fovLevel <= 0 || !a.texFoveation || k >= a.images.size() || a.fovMode[k] == mode) return;
    const float base = a.fovLevel == 1 ? 2.f : (a.fovLevel == 2 ? 4.f : 8.f);
    const float gain = mode == 2 ? base : mode == 1 ? 1.f : 0.f;
    for (int e = 0; e < 2; ++e) a.texFoveation(a.images[k].image, e, 0, 0.f, 0.f, gain, gain, 0.f);
    if (k == 0 && a.fovMode[k] >= 0) LOGI("Foveation: %s (gain %.0f)", mode == 2 ? "the base level" : mode == 1 ? "wide, for reading" : "off, for reading", gain);
    a.fovMode[k] = mode;
}

bool initSwapchain(App& a) {
    uint32_t n = 0;
    xrEnumerateViewConfigurationViews(a.instance, a.system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &n, nullptr);
    if (n != 2) { LOGE("Expected 2 views, got %u", n); return false; }
    xrEnumerateViewConfigurationViews(a.instance, a.system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &n, a.viewCfg);
    float scale = prop("debug.sandbox.scale", 100) / 100.f;
    a.width = int(a.viewCfg[0].recommendedImageRectWidth * scale) & ~3;
    a.height = int(a.viewCfg[0].recommendedImageRectHeight * scale) & ~3;
    LOGI("Recommended %ux%u (max %ux%u, %u samples); rendering %dx%d per eye", a.viewCfg[0].recommendedImageRectWidth,
         a.viewCfg[0].recommendedImageRectHeight, a.viewCfg[0].maxImageRectWidth, a.viewCfg[0].maxImageRectHeight,
         a.viewCfg[0].recommendedSwapchainSampleCount, a.width, a.height);

    xrEnumerateSwapchainFormats(a.session, 0, &n, nullptr);
    std::vector<int64_t> formats(n);
    xrEnumerateSwapchainFormats(a.session, n, &n, formats.data());
    int64_t fmt = formats.empty() ? GL_RGBA8 : formats[0];
    bool wantSrgb = prop("debug.sandbox.srgb", 1) != 0;
    for (int64_t f : formats)
        if (f == (wantSrgb ? GL_SRGB8_ALPHA8 : GL_RGBA8)) fmt = f;
    a.manualGamma = fmt != GL_SRGB8_ALPHA8;
    LOGI("Swapchain format 0x%llx (%s)", (long long)fmt, fmt == GL_SRGB8_ALPHA8 ? "sRGB" : "linear");

    XrSwapchainCreateInfo sc = {XR_TYPE_SWAPCHAIN_CREATE_INFO};
    sc.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
    sc.format = fmt;
    sc.sampleCount = 1;
    sc.width = a.width;
    sc.height = a.height;
    sc.faceCount = 1;
    sc.arraySize = 2;
    sc.mipCount = 1;
    XrResult r = xrCreateSwapchain(a.session, &sc, &a.swapchain);
    if (XR_FAILED(r)) { LOGE("xrCreateSwapchain (array of 2) failed: %d", r); return false; }
    xrEnumerateSwapchainImages(a.swapchain, 0, &n, nullptr);
    a.images.assign(n, {XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR});
    xrEnumerateSwapchainImages(a.swapchain, n, &n, (XrSwapchainImageBaseHeader*)a.images.data());

    // GL capabilities.
    bool mv2 = glHasExt("GL_OVR_multiview2");
    bool mvms = glHasExt("GL_OVR_multiview_multisampled_render_to_texture");
    bool foveated = glHasExt("GL_QCOM_texture_foveated");
    a.fbTexMultiview = (PFN_FBTexMultiviewOVR)eglGetProcAddress("glFramebufferTextureMultiviewOVR");
    a.fbTexMSMultiview = (PFN_FBTexMSMultiviewOVR)eglGetProcAddress("glFramebufferTextureMultisampleMultiviewOVR");
    a.texFoveation = (PFN_TexFoveationQCOM)eglGetProcAddress("glTextureFoveationParametersQCOM");
    a.multiview = mv2 && a.fbTexMultiview && prop("debug.sandbox.multiview", 1) != 0;
    a.msaa = (a.multiview && mvms && a.fbTexMSMultiview) ? prop("debug.sandbox.msaa", 4) : 1;
    if (a.msaa <= 1) a.msaa = 1;
    LOGI("GL: multiview2 %d, multiview MSAA %d, QCOM foveation %d -> multiview %s, MSAA x%d", mv2, mvms, foveated,
         a.multiview ? "on" : "off", a.msaa);

    glGenTextures(1, &a.depthTex);
    glBindTexture(GL_TEXTURE_2D_ARRAY, a.depthTex);
    glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_DEPTH_COMPONENT24, a.width, a.height, 2);

    int fov = prop("debug.sandbox.foveation", 2);  // level 2 saves GPU time
    a.fovLevel = foveated && a.texFoveation ? fov : 0;
    a.fovMode.assign(a.images.size(), -1);
    for (size_t k = 0; k < a.images.size(); ++k) {
        auto& img = a.images[k];
        if (a.fovLevel > 0) {
            glBindTexture(GL_TEXTURE_2D_ARRAY, img.image);
            glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_FOVEATED_FEATURE_BITS_QCOM,
                            GL_FOVEATION_ENABLE_BIT_QCOM | GL_FOVEATION_SCALED_BIN_METHOD_BIT_QCOM);
            setFoveation(a, k, 2);
        }
        if (a.multiview) {
            GLuint fbo;
            glGenFramebuffers(1, &fbo);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
            if (a.msaa > 1) {
                a.fbTexMSMultiview(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, a.depthTex, 0, a.msaa, 0, 2);
                a.fbTexMSMultiview(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, img.image, 0, a.msaa, 0, 2);
            } else {
                a.fbTexMultiview(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, a.depthTex, 0, 0, 2);
                a.fbTexMultiview(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, img.image, 0, 0, 2);
            }
            GLenum st = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER);
            if (st != GL_FRAMEBUFFER_COMPLETE) LOGE("Multiview FBO incomplete: 0x%x", st);
            a.fbos.push_back(fbo);
        } else {
            for (int e = 0; e < 2; ++e) {
                GLuint fbo;
                glGenFramebuffers(1, &fbo);
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
                glFramebufferTextureLayer(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, a.depthTex, 0, e);
                glFramebufferTextureLayer(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, img.image, 0, e);
                GLenum st = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER);
                if (st != GL_FRAMEBUFFER_COMPLETE) LOGE("Layer FBO incomplete: 0x%x", st);
                a.fbos.push_back(fbo);
            }
        }
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    return true;
}

void initPassthroughAndDisplay(App& a) {
    uint32_t n = 0;
    xrEnumerateEnvironmentBlendModes(a.instance, a.system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &n, nullptr);
    std::vector<XrEnvironmentBlendMode> modes(n);
    xrEnumerateEnvironmentBlendModes(a.instance, a.system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, n, &n, modes.data());
    bool alphaBlend = false;
    std::string ml;
    for (auto m : modes) {
        ml += std::to_string(int(m)) + " ";
        if (m == XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND) alphaBlend = true;
        if (m == XR_ENVIRONMENT_BLEND_MODE_OPAQUE) a.opaqueOk = true;
    }
    LOGI("Blend modes: %s", ml.c_str());
    // Passthrough, most standard route first:
    //   1. core ALPHA_BLEND environment blend mode (the compositor shows the cameras behind our alpha),
    //   2. XR_FB_passthrough layer (PICO implements it only partly: no layer styles),
    //   3. opaque, with a virtual room.
    // debug.sandbox.passthrough: 0 = virtual room, 1 = auto, 2 = force XR_FB_passthrough.
    int want = prop("debug.sandbox.passthrough", 1);
    a.blendMode = modes.empty() ? XR_ENVIRONMENT_BLEND_MODE_OPAQUE : modes[0];
    if (want == 1 && alphaBlend) {
        a.blendMode = XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND;
        a.passthrough = true;
        LOGI("Passthrough via ALPHA_BLEND environment blend mode");
    }
    if (want != 0 && !a.passthrough && a.extPassthrough) {
        auto create = getProc<PFN_xrCreatePassthroughFB>(a.instance, "xrCreatePassthroughFB");
        auto createLayer = getProc<PFN_xrCreatePassthroughLayerFB>(a.instance, "xrCreatePassthroughLayerFB");
        XrPassthroughCreateInfoFB pci = {XR_TYPE_PASSTHROUGH_CREATE_INFO_FB};
        pci.flags = XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB;
        if (create && XR_SUCCEEDED(create(a.session, &pci, &a.ptHandle))) {
            XrPassthroughLayerCreateInfoFB lci = {XR_TYPE_PASSTHROUGH_LAYER_CREATE_INFO_FB};
            lci.passthrough = a.ptHandle;
            lci.flags = XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB;
            lci.purpose = XR_PASSTHROUGH_LAYER_PURPOSE_RECONSTRUCTION_FB;
            if (createLayer && XR_SUCCEEDED(createLayer(a.session, &lci, &a.ptLayer))) a.passthrough = true;
        }
        LOGI("XR_FB_passthrough: %s", a.passthrough ? "running" : "failed");
    }
    if (!a.passthrough) LOGI("No passthrough: rendering the virtual room");

    if (a.extRefresh) {
        auto enumRates = getProc<PFN_xrEnumerateDisplayRefreshRatesFB>(a.instance, "xrEnumerateDisplayRefreshRatesFB");
        auto request = getProc<PFN_xrRequestDisplayRefreshRateFB>(a.instance, "xrRequestDisplayRefreshRateFB");
        if (enumRates && request) {
            uint32_t rn = 0;
            enumRates(a.session, 0, &rn, nullptr);
            std::vector<float> rates(rn);
            enumRates(a.session, rn, &rn, rates.data());
            float want = float(prop("debug.sandbox.hz", 90)), best = 0;
            std::string rl;
            for (float r : rates) {
                rl += std::to_string(int(r)) + " ";
                if (r <= want + 0.5f && r > best) best = r;
            }
            if (best > 0) XR_CHECK(request(a.session, best));
            LOGI("Refresh rates: %s-> requested %.0f Hz", rl.c_str(), best);
        }
    }
    if (a.extPerf) {
        auto setLevel = getProc<PFN_xrPerfSettingsSetPerformanceLevelEXT>(a.instance, "xrPerfSettingsSetPerformanceLevelEXT");
        if (setLevel) {
            XR_CHECK(setLevel(a.session, XR_PERF_SETTINGS_DOMAIN_CPU_EXT, XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT));
            XR_CHECK(setLevel(a.session, XR_PERF_SETTINGS_DOMAIN_GPU_EXT, XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT));
        }
    }
}

// ---------------------------------------------------------------------------------------------
bool loadPlacement(App& a, Pose& out) {
    // (Any space: the table goes back where it sits from the player once the head is tracked; this only says it was placed.)
    if (prop("debug.sandbox.replace", 0)) return false;
    FILE* f = fopen(a.placementFile.c_str(), "rb");
    if (!f) return false;
    float v[8] = {};
    bool ok = fread(v, sizeof(v), 1, f) == 1 && v[0] == 1234.5f;
    fclose(f);
    if (ok) out = {vec3(v[1], v[2], v[3]), quat(v[4], v[5], v[6], v[7])};
    return ok;
}

void savePlacement(App& a, const Pose& p) {
    FILE* f = fopen(a.placementFile.c_str(), "wb");
    if (!f) return;
    float v[8] = {1234.5f, p.p.x, p.p.y, p.p.z, p.q.x, p.q.y, p.q.z, p.q.w};
    fwrite(v, sizeof(v), 1, f);
    fclose(f);
}

// Tell the runtime which threads are ours and what they do, so it can schedule them as the render
// thread and its workers rather than as background work (XR_KHR_android_thread_settings).
void applyThreadSettings(App& a) {
    if (!a.extThreads || !prop("debug.sandbox.threads", 1)) return;   // prop 0: leave scheduling alone, to compare
    auto setThread = getProc<PFN_xrSetAndroidApplicationThreadKHR>(a.instance, "xrSetAndroidApplicationThreadKHR");
    if (!setThread) return;
    int ok = 0, n = 0;
    auto set = [&](XrAndroidThreadTypeKHR type, int tid) {
        if (tid <= 0) return;
        ++n;
        if (XR_SUCCEEDED(setThread(a.session, type, uint32_t(tid)))) ++ok;
    };
    set(XR_ANDROID_THREAD_TYPE_RENDERER_MAIN_KHR, a.mainTid);
    set(XR_ANDROID_THREAD_TYPE_APPLICATION_WORKER_KHR, a.simTask.threadId());
    for (int t : a.pool.threadIds()) set(XR_ANDROID_THREAD_TYPE_APPLICATION_WORKER_KHR, t);
    LOGI("Thread settings: %d of %d threads registered with the runtime", ok, n);
}

void pollEvents(App& a) {
    XrEventDataBuffer ev = {XR_TYPE_EVENT_DATA_BUFFER};
    while (xrPollEvent(a.instance, &ev) == XR_SUCCESS) {
        switch (ev.type) {
            case XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED: {
                auto* e = reinterpret_cast<XrEventDataSessionStateChanged*>(&ev);
                a.sessionState = e->state;
                LOGI("Session state -> %d", int(e->state));
                if (e->state == XR_SESSION_STATE_READY) {
                    XrSessionBeginInfo bi = {XR_TYPE_SESSION_BEGIN_INFO};
                    bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                    XR_CHECK(xrBeginSession(a.session, &bi));
                    applyThreadSettings(a);
                    a.sessionRunning = true;
                } else if (e->state == XR_SESSION_STATE_STOPPING) {
                    a.simTask.wait();
                    XR_CHECK(xrEndSession(a.session));
                    a.sessionRunning = false;
                } else if (e->state == XR_SESSION_STATE_EXITING || e->state == XR_SESSION_STATE_LOSS_PENDING) {
                    a.exitRequested = true;
                }
                if (a.focused && e->state != XR_SESSION_STATE_FOCUSED) { a.walk.loseFocus(); a.unfocusedAt = nowSeconds(); }
                if (!a.focused && e->state == XR_SESSION_STATE_FOCUSED && a.unfocusedAt >= 0 && nowSeconds() - a.unfocusedAt > 1.5)
                    a.anchorPending = true;   // back after a while away (the headset was off, or the system menu was up)
                a.focused = e->state == XR_SESSION_STATE_FOCUSED;
                break;
            }
            case XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING: a.exitRequested = true; break;
            case XR_TYPE_EVENT_DATA_INTERACTION_PROFILE_CHANGED: {
                for (int h = 0; h < 2; ++h) {
                    XrInteractionProfileState ps = {XR_TYPE_INTERACTION_PROFILE_STATE};
                    xrGetCurrentInteractionProfile(a.session, a.handPath[h], &ps);
                    char buf[XR_MAX_PATH_LENGTH] = "none";
                    uint32_t len = 0;
                    if (ps.interactionProfile != XR_NULL_PATH)
                        xrPathToString(a.instance, ps.interactionProfile, sizeof(buf), &len, buf);
                    LOGI("Input: %s hand -> %s", h ? "right" : "left", buf);
                    a.controllerInHand[h] = std::strstr(buf, "controller") != nullptr;
                }
                break;
            }
            case XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING: {
                auto* e = reinterpret_cast<XrEventDataReferenceSpaceChangePending*>(&ev);
                if (e->referenceSpaceType == a.appSpaceType)
                    a.spaceChanges.push_back(*e);
                break;
            }
            default: break;
        }
        ev = {XR_TYPE_EVENT_DATA_BUFFER};
    }
}

void readInput(App& a, XrTime t, FrameInput& in) {
    XrActiveActionSet aas = {a.actionSet, XR_NULL_PATH};
    XrActionsSyncInfo si = {XR_TYPE_ACTIONS_SYNC_INFO};
    si.countActiveActionSets = 1;
    si.activeActionSets = &aas;
    const bool synced = XR_SUCCEEDED(xrSyncActions(a.session, &si));
    if (synced && a.eyeSpace != XR_NULL_HANDLE) {
        XrActionStateGetInfo info = {XR_TYPE_ACTION_STATE_GET_INFO};
        info.action = a.eyeAction;
        XrActionStatePose eye = {XR_TYPE_ACTION_STATE_POSE};
        XrSpaceLocation loc = {XR_TYPE_SPACE_LOCATION};
        constexpr auto observed = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT |
                                  XR_SPACE_LOCATION_POSITION_TRACKED_BIT | XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT;
        if (XR_SUCCEEDED(xrGetActionStatePose(a.session, &info, &eye)) && eye.isActive &&
            XR_SUCCEEDED(xrLocateSpace(a.eyeSpace, a.appSpace, t, &loc)) && (loc.locationFlags & observed) == observed) {
            in.eyeAimValid = true;
            in.eyeAim = toPose(loc.pose);
        }
    }
    for (int h = 0; h < 2; ++h) {
        HandInput& hi = in.hands[h];
        hi.controllerSource = a.controllerInHand[h];
        XrActionStateGetInfo gi = {XR_TYPE_ACTION_STATE_GET_INFO};
        gi.subactionPath = a.handPath[h];
        XrSpaceLocation loc = {XR_TYPE_SPACE_LOCATION};
        const XrSpaceLocationFlags need = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
        gi.action = a.aGrip;
        XrActionStatePose ps = {XR_TYPE_ACTION_STATE_POSE};
        xrGetActionStatePose(a.session, &gi, &ps);
        if (ps.isActive && XR_SUCCEEDED(xrLocateSpace(a.gripSpace[h], a.appSpace, t, &loc)) && (loc.locationFlags & need) == need) {
            hi.valid = true;
            hi.grip = toPose(loc.pose);
        }
        gi.action = a.aAim;
        xrGetActionStatePose(a.session, &gi, &ps);
        loc = {XR_TYPE_SPACE_LOCATION};
        if (ps.isActive && XR_SUCCEEDED(xrLocateSpace(a.aimSpace[h], a.appSpace, t, &loc)) && (loc.locationFlags & need) == need) {
            hi.aimValid = true;
            hi.aim = toPose(loc.pose);
        }
        auto f = [&](XrAction act) {
            XrActionStateFloat s = {XR_TYPE_ACTION_STATE_FLOAT};
            gi.action = act;
            xrGetActionStateFloat(a.session, &gi, &s);
            return s.isActive ? s.currentState : 0.f;
        };
        auto b = [&](XrAction act) {
            XrActionStateBoolean s = {XR_TYPE_ACTION_STATE_BOOLEAN};
            gi.action = act;
            xrGetActionStateBoolean(a.session, &gi, &s);
            return s.isActive && s.currentState;
        };
        hi.grab = f(a.aGrab);
        hi.use = f(a.aUse);
        hi.primary = b(a.aPrimary);
        hi.secondary = b(a.aSecondary);
        hi.menu = b(a.aMenu);
        {
            XrActionStateVector2f s = {XR_TYPE_ACTION_STATE_VECTOR2F};
            gi.action = a.aStick;
            xrGetActionStateVector2f(a.session, &gi, &s);
            if (s.isActive) hi.stick = {s.currentState.x, s.currentState.y};
        }
        a.walkHandTracked[h] = false;
        // The joints of a bare hand.
        if (a.handTracker[h] != XR_NULL_HANDLE) {
            XrHandJointLocationEXT jl[XR_HAND_JOINT_COUNT_EXT];
            XrHandJointLocationsEXT locs = {XR_TYPE_HAND_JOINT_LOCATIONS_EXT};
            locs.jointCount = XR_HAND_JOINT_COUNT_EXT;
            locs.jointLocations = jl;
            XrHandJointsLocateInfoEXT li = {XR_TYPE_HAND_JOINTS_LOCATE_INFO_EXT};
            li.baseSpace = a.appSpace;
            li.time = t;
            bool ok = XR_SUCCEEDED(a.locateHandJoints(a.handTracker[h], &li, &locs)) && locs.isActive;
            for (int k = 0; ok && k < kHandJoints; ++k) {
                if (!(jl[k].locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT)) { ok = false; break; }
                hi.skel.p[k] = {jl[k].pose.position.x, jl[k].pose.position.y, jl[k].pose.position.z};
                hi.skel.r[k] = jl[k].radius;
            }
            a.walkHandTracked[h] = ok;
            for (int joint : {HJ_Palm, HJ_Wrist, HJ_IndexProx, HJ_IndexInter, HJ_IndexDist, HJ_IndexTip, HJ_ThumbTip})
                if (ok && !(jl[joint].locationFlags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT)) a.walkHandTracked[h] = false;
            hi.skel.valid = ok;
            hi.bare = ok && !a.controllerInHand[h];
            int js = (ok ? 1 : 0) | (hi.bare ? 2 : 0);
            if (js != a.jointSig[h]) {
                a.jointSig[h] = js;
                if (ok)
                    LOGI("Hand joints: %s tracked, bare %d, palm (%.2f %.2f %.2f) radius %.1f mm, index tip radius %.1f mm, wrist to middle tip %.0f mm",
                         h ? "right" : "left", hi.bare, hi.skel.p[HJ_Palm].x, hi.skel.p[HJ_Palm].y, hi.skel.p[HJ_Palm].z, hi.skel.r[HJ_Palm] * 1000.f,
                         hi.skel.r[HJ_IndexTip] * 1000.f, length(hi.skel.p[HJ_MiddleTip] - hi.skel.p[HJ_Wrist]) * 1000.f);
                else
                    LOGI("Hand joints: %s lost", h ? "right" : "left");
            }
        }
        // Log input changes (tracking, grab, trigger, buttons) so emulator/headset input can be checked.
        int sig = (hi.valid ? 1 : 0) | (hi.aimValid ? 2 : 0) | (hi.grab > 0.5f ? 4 : 0) | (hi.use > 0.5f ? 8 : 0) |
                  (hi.primary ? 16 : 0) | (hi.secondary ? 32 : 0);
        if (sig != a.inputSig[h]) {
            a.inputSig[h] = sig;
            LOGI("Input: %s tracked %d aim %d grab %.2f use %.2f A/X %d B/Y %d at (%.2f %.2f %.2f)", h ? "right" : "left",
                 hi.valid, hi.aimValid, hi.grab, hi.use, hi.primary, hi.secondary, hi.grip.p.x, hi.grip.p.y, hi.grip.p.z);
        }
    }
}

void applyHaptics(App& a, const Haptics& hp) {
    for (int h = 0; h < 2; ++h) {
        if (hp.amplitude[h] < 0.02f) continue;
        XrHapticVibration v = {XR_TYPE_HAPTIC_VIBRATION};
        v.amplitude = clampf(hp.amplitude[h], 0.f, 1.f);
        v.duration = XrDuration(std::max(hp.seconds[h], 0.02f) * 1e9);
        v.frequency = XR_FREQUENCY_UNSPECIFIED;
        XrHapticActionInfo hai = {XR_TYPE_HAPTIC_ACTION_INFO};
        hai.action = a.aHaptic;
        hai.subactionPath = a.handPath[h];
        xrApplyHapticFeedback(a.session, &hai, (XrHapticBaseHeader*)&v);
    }
}

void renderFrame(App& a) {
    XrFrameWaitInfo wi = {XR_TYPE_FRAME_WAIT_INFO};
    XrFrameState fs = {XR_TYPE_FRAME_STATE};
    double tw = nowSeconds();
    if (XR_FAILED(xrWaitFrame(a.session, &wi, &fs))) return;
    double t0 = nowSeconds();
    a.waitAcc += (t0 - tw) * 1000.0;
    XrFrameBeginInfo bi = {XR_TYPE_FRAME_BEGIN_INFO};
    double tb0 = nowSeconds();
    xrBeginFrame(a.session, &bi);
    a.stage[5] += (nowSeconds() - tb0) * 1000.0;

    std::vector<XrCompositionLayerBaseHeader*> layers;
    XrCompositionLayerProjection proj = {XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    XrCompositionLayerProjectionView pv[2] = {{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}, {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}};
    XrCompositionLayerPassthroughFB ptl = {XR_TYPE_COMPOSITION_LAYER_PASSTHROUGH_FB};

    XrView views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
    XrSpaceLocation head = {XR_TYPE_SPACE_LOCATION};
    bool posesValid = false;
    if (fs.shouldRender) {
        XrViewLocateInfo vli = {XR_TYPE_VIEW_LOCATE_INFO};
        vli.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        vli.displayTime = fs.predictedDisplayTime;
        vli.space = a.appSpace;
        XrViewState vs = {XR_TYPE_VIEW_STATE};
        uint32_t vc = 0;
        const auto eyesValid = XR_VIEW_STATE_POSITION_VALID_BIT | XR_VIEW_STATE_ORIENTATION_VALID_BIT;
        const auto headValid = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
        posesValid = XR_SUCCEEDED(xrLocateViews(a.session, &vli, &vs, 2, &vc, views)) && vc == 2 &&
                     (vs.viewStateFlags & eyesValid) == eyesValid &&
                     XR_SUCCEEDED(xrLocateSpace(a.viewSpace, a.appSpace, fs.predictedDisplayTime, &head)) &&
                     (head.locationFlags & headValid) == headValid;
        if (!posesValid) a.walk.loseFocus();
    }
    if (posesValid) {
        FrameInput in;
        float dt = a.lastTime ? float(double(fs.predictedDisplayTime - a.lastTime) * 1e-9) : 1.f / 72;
        a.lastTime = fs.predictedDisplayTime;
        in.dt = clampf(dt, 1.f / 200, 1.f / 20);
        in.head = toPose(head.pose);
        const auto tracked = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT |
                             XR_SPACE_LOCATION_POSITION_TRACKED_BIT | XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT;
        const bool headTracked = (head.locationFlags & tracked) == tracked;
        in.hasTrackedFloor = a.floorRelative() && headTracked;  // identity app space: y=0 is the runtime floor
        if (a.focused) readInput(a, fs.predictedDisplayTime, in);

        // Sim is idle between here and kick().
        double ts0 = nowSeconds();
        a.simTask.wait();
        double ts1 = nowSeconds();
        a.stage[0] += (ts1 - ts0) * 1000.0;
        // Events may arrive before the runtime switches origins. Apply them to poses
        // sampled on or after changeTime, never to the last frame in the old space.
        while (!a.spaceChanges.empty() && a.spaceChanges.front().changeTime <= fs.predictedDisplayTime) {
            const auto change = a.spaceChanges.front();
            a.spaceChanges.erase(a.spaceChanges.begin());
            if (change.poseValid) {
                const Pose newFromOld = toPose(change.poseInPreviousSpace).inverse();
                a.game.applySpaceChange(newFromOld);
                a.walk.recenter(newFromOld);
                a.anchorPending = true;   // a recentre: the table comes in front again
            } else {
                a.walk = GardenWalk{};
                a.anchorPending = true;   // the table comes back in front once the head is tracked again
                LOGI("Tracking origin reset; the table goes back in front of the player");
            }
        }
        if (a.autoplace && a.game.phase == Phase::Placing) {
            vec3 f = in.head.q.rotate({0, 0, -1});
            f.y = 0;
            f = normalize(f);
            HandInput& h = in.hands[1];
            h.valid = h.aimValid = true;
            h.aim = {in.head.p + f * 0.28f + vec3(0, -0.45f, 0), in.head.q};
            h.grip = h.aim;
            h.use = a.autoplaceFrames++ > 3 ? 1.f : 0.f;
        }
        if (a.demo && a.game.phase == Phase::Playing) {
            if (!demoStep(a.game, a.driver, a.segs, a.demoFrame++, 0.f)) {
                a.demoFrame = 0;
                a.driver.hand.primary = true;  // smooth the sand and go again
                LOGI("demo: loop");
            } else {
                a.driver.hand.primary = false;
            }
            in.hands[1] = a.driver.hand;
        }
        double simMs = a.game.sim.statStepMs;
        a.simAcc += simMs;
        a.simMax = std::max(a.simMax, simMs);
        Haptics hp;
        // Back where it sits from the player: once the head is tracked, out of the journal and not while it is being
        // placed or anything is in a hand (a garden chosen in the journal counts as a launch).
        if (a.anchorPhase == Phase::Menu && a.game.phase != Phase::Menu) a.anchorPending = true;
        a.anchorPhase = a.game.phase;
        if (a.anchorPending && headTracked && a.focused) {
            if (a.game.phase == Phase::Placing) a.anchorPending = false;
            else if (a.game.phase != Phase::Menu && (!a.gardenVisits || a.walk.stop == GardenWalk::Table) && !a.game.holding(0) &&
                     !a.game.holding(1) && a.game.rimGrip < 0) {
                if (a.game.anchorTableToHead(in.head)) a.walk.loseFocus();   // (its board re-docks from the new spot)
                a.anchorPending = false;
            }
        }
        if (a.gardenVisits) {
            const auto previousStop = a.walk.stop;
            const float headHeight = in.head.p.y - in.trackingFloorY;
            in = a.walk.update(a.game, in, a.focused && dt > 0 && dt <= .08f && headTracked, a.walkHandTracked);
            if (previousStop != a.walk.stop && a.walk.stop != GardenWalk::Table)
                LOGI("Garden visit %d: tracked eye height above floor %.3f m", int(a.walk.stop), headHeight);
            if (a.walk.placingProp >= 0 && a.walk.aimedSoil)
                a.renderer.setPropPreview(a.game.world.previewProp(a.game.sim, Prop::Kind(a.walk.placingProp),
                                                                  a.walk.aimedAt.x, a.walk.aimedAt.z));
            else a.renderer.setPropPreview(std::nullopt);

        }
        if (!a.walk.resting) a.game.update(in, hp);
        if (a.pottleNow && a.game.phase == Phase::Playing && a.game.visitors.count(speciesByKey("snail")) == 0) {
            a.game.visitors.noLeaving = true;
            a.game.visitors.spawnNow(speciesByKey("snail"), a.game.sim);
            LOGI("debug: Pottle summoned (skinned model %s)", a.game.creatureAsset(speciesByKey("snail")) ? "loaded" : "missing");
        }
        a.audio.setMaster(a.focused && !a.walk.resting ? a.volume : 0.f);
        a.audio.setCues(a.game.sound);
        if (a.game.musicLevel != a.musicSeen || a.game.soundLevel != a.soundSeen) {   // the journal's MUSIC and SOUNDS
            a.musicSeen = a.game.musicLevel;
            a.soundSeen = a.game.soundLevel;
            a.audio.setVolume(SoundBus::Music, a.musicBase * Game::levelGain(a.game.musicLevel));
            a.audio.setVolume(SoundBus::Effects, a.fxBase * Game::levelGain(a.game.soundLevel));
        }
        // With sound files loaded, every 30 s: how the mixer is coping (an underrun is a crackle; steals mean the cap
        // was reached). Read from the audio thread's counters, so roughly.
        if (const SampleMixer* m = a.audio.samples(); m && ++a.soundLogTick % 2700 == 0)
            LOGI("sound: one-shots in play now %d (most %d of %d), started %d, stolen %d, stream underruns %d, limiter down %.1f dB at most",
                 m->stats.playing, m->stats.maxPlaying, m->voiceCap(), m->stats.started, m->stats.steals, m->stats.underruns,
                 -20.f * std::log10(a.audio.limiterMin()));
        // Every two seconds, what the bare hands are doing (for checking hand tracking from a log).
        if ((a.game.handBare[0] || a.game.handBare[1]) && ++a.handLogTick % 180 == 0) {
            const Game& g = a.game;
            LOGI("hands: L %s pinch %.2f grasp %.2f cup %.2f palm-up %.2f load %.0f ml hold %d | R %s pinch %.2f grasp %.2f cup %.2f palm-up %.2f load %.0f ml hold %d | press %.2f %.2f",
                 g.handBare[0] ? "bare" : "-", g.handPose[0].pinch, g.handPose[0].grasp, g.handPose[0].cup, g.handPose[0].palmOut.y, g.handLoad[0] * 1e6f, g.holding(0) ? 1 : 0,
                 g.handBare[1] ? "bare" : "-", g.handPose[1].pinch, g.handPose[1].grasp, g.handPose[1].cup, g.handPose[1].palmOut.y, g.handLoad[1] * 1e6f, g.holding(1) ? 1 : 0,
                 g.handPress[0], g.handPress[1]);
            LOGI("hands: runtime grip pose is %.0f deg (L) and %.0f deg (R) away from the fist's own frame", g.handGripOff[0], g.handGripOff[1]);
            LOGI("hands: losses held through L %d R %d (longest %.0f / %.0f ms), let go L %d R %d; dropped L %d R %d tools, gesture flips L %d R %d",
                 g.handStats[0].rodeOut, g.handStats[1].rodeOut, g.handStats[0].longestRideOut * 1000.f, g.handStats[1].longestRideOut * 1000.f,
                 g.handStats[0].lost, g.handStats[1].lost, g.handStats[0].toolDrops, g.handStats[1].toolDrops,
                 g.handLatch[0].grab.flips + g.handLatch[0].closed.flips, g.handLatch[1].grab.flips + g.handLatch[1].closed.flips);
        }
        a.renderer.uploadSim(a.game.sim);
        if (a.game.placementSaved) { a.game.placementSaved = false; savePlacement(a, a.game.tablePose); }   // the table; the garden's turn on it is kept by the game
        a.simDt = in.dt;
        if (!a.walk.resting) a.simTask.kick();
        double ts2 = nowSeconds();
        a.stage[1] += (ts2 - ts1) * 1000.0;
        if (a.focused) applyHaptics(a, hp);

        // The benchmark seat: both eyes are put at a fixed place looking down at the plot, so every run draws the
        // same picture whatever the wearer looks at. The compositor is told where it was drawn from, so it stays a
        // still picture hanging in the room rather than something stuck to the face.
        if (a.benchView && a.game.phase != Phase::Placing) {
            const Pose& box = a.game.boxPose;
            const float pitch = 0.62f, dist = 0.50f + 0.42f * Game::kW;
            const quat q = box.q * quat::axisAngle({1, 0, 0}, -pitch);
            const vec3 c = box.transform(vec3(0, std::sin(pitch) * dist, std::cos(pitch) * dist));
            for (int e = 0; e < 2; ++e) {
                vec3 p = c + q.rotate(vec3(e ? 0.0315f : -0.0315f, 0, 0));
                views[e].pose.position = {p.x, p.y, p.z};
                views[e].pose.orientation = {q.x, q.y, q.z, q.w};
            }
        }
        FrameViews fv;
        for (int e = 0; e < 2; ++e) {
            const XrFovf& f = views[e].fov;
            mat4 P = mat4::projectionFov(std::tan(f.angleLeft), std::tan(f.angleRight), std::tan(f.angleUp),
                                         std::tan(f.angleDown), 0.03f / (a.gardenVisits ? a.walk.scale() : 1.f), 20.f);
            Pose vp = toPose(views[e].pose);
            if (a.gardenVisits) vp = a.walk.view(vp);
            fv.view[e] = mat4::viewFromPose(vp);
            fv.viewProj[e] = P * fv.view[e];
            fv.camPos[e] = vp.p;
        }
        float floorY = a.floorRelative() ? 0.f : a.game.boxPose.p.y - 0.75f;

        uint32_t idx = 0;
        XrSwapchainImageAcquireInfo ai = {XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        double ta0 = nowSeconds();
        xrAcquireSwapchainImage(a.swapchain, &ai, &idx);
        XrSwapchainImageWaitInfo swi = {XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        swi.timeout = XR_INFINITE_DURATION;
        xrWaitSwapchainImage(a.swapchain, &swi);
        a.stage[6] += (nowSeconds() - ta0) * 1000.0;

        // While something is being read, its words are drawn at full detail: foveation off in the journal (it is all
        // there is to draw), wide over a panel, a page or the level card in the garden; the base level otherwise.
        setFoveation(a, idx, a.game.phase == Phase::Menu ? 0 : a.game.uiReading() ? 1 : 2);
        // Passthrough this frame: not while the cozy room is up (WHERE YOU GARDEN, docs/ux/2026-11-22_vr_room).
        a.ptNow = a.passthrough && !a.game.roomShown() && (!a.gardenVisits || (a.walk.stop == GardenWalk::Table && !a.walk.blink()));
        a.renderer.setPassthrough(a.ptNow);
        double ts3 = nowSeconds();
        a.renderer.prepare(a.game, fv, floorY);
        double ts4 = nowSeconds();
        a.stage[2] += (ts4 - ts3) * 1000.0;
        const GLenum discard[] = {GL_DEPTH_ATTACHMENT};
        if (a.multiview) {
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, a.fbos[idx]);
            glViewport(0, 0, a.width, a.height);
            a.renderer.drawScene(a.game, 0);
            glInvalidateFramebuffer(GL_DRAW_FRAMEBUFFER, 1, discard);
        } else {
            for (int e = 0; e < 2; ++e) {
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER, a.fbos[idx * 2 + e]);
                glViewport(0, 0, a.width, a.height);
                a.renderer.drawScene(a.game, e);
                glInvalidateFramebuffer(GL_DRAW_FRAMEBUFFER, 1, discard);
            }
        }
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        a.stage[3] += (nowSeconds() - ts4) * 1000.0;
        XrSwapchainImageReleaseInfo ri = {XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        xrReleaseSwapchainImage(a.swapchain, &ri);

        for (int e = 0; e < 2; ++e) {
            pv[e].pose = views[e].pose;
            pv[e].fov = views[e].fov;
            pv[e].subImage.swapchain = a.swapchain;
            pv[e].subImage.imageRect = {{0, 0}, {a.width, a.height}};
            pv[e].subImage.imageArrayIndex = uint32_t(e);
        }
        proj.space = a.appSpace;
        proj.viewCount = 2;
        proj.views = pv;
        if (a.ptNow) proj.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
        if (a.ptLayer && a.ptNow) {
            ptl.layerHandle = a.ptLayer;
            layers.push_back((XrCompositionLayerBaseHeader*)&ptl);
        }
        layers.push_back((XrCompositionLayerBaseHeader*)&proj);
    }

    XrFrameEndInfo ei = {XR_TYPE_FRAME_END_INFO};
    ei.displayTime = fs.predictedDisplayTime;
    ei.environmentBlendMode = a.ptNow || !a.opaqueOk ? a.blendMode : XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    ei.layerCount = uint32_t(layers.size());
    ei.layers = layers.data();
    double te0 = nowSeconds();
    XR_CHECK(xrEndFrame(a.session, &ei));
    a.stage[7] += (nowSeconds() - te0) * 1000.0;

    double ms = (nowSeconds() - t0) * 1000.0;
    a.frameMsAcc += ms;
    a.frameMsMax = std::max(a.frameMsMax, ms);
    ++a.statFrames;
    double now = nowSeconds();
    if (now - a.statT > 5.0) {
        int n = std::max(1, a.statFrames);
        const SandSim& s = a.game.sim;
        LOGI("perf: %.1f fps | cpu frame %.2f ms (max %.2f) | wait %.2f ms | sim %.2f ms (max %.2f; talus %.2f x%d, water %.2f x%d, "
             "shade %.2f) | tiles %d water %d | particles %zu | upload %.2f ms",
             a.statFrames / (now - a.statT), a.frameMsAcc / n, a.frameMsMax, a.waitAcc / n, a.simAcc / n, a.simMax,
             s.statTalusMs, s.statTalusIters, s.statWaterMs, s.statSubsteps, s.statShadeMs, s.statActiveTiles,
             s.statWaterTiles, a.game.particles.list.size(), a.renderer.lastUploadMs);
        LOGI("stages: simwait %.2f | update+upload %.2f | prepare %.2f | draw %.2f | begin %.2f | acquire %.2f | end %.2f ms (per frame)",
             a.stage[0] / n, a.stage[1] / n, a.stage[2] / n, a.stage[3] / n, a.stage[5] / n, a.stage[6] / n, a.stage[7] / n);
        if (!a.game.visitors.list.empty())
            LOGI("creatures: %zu visitors | behaviour %.3f ms | posing + submitting %.3f ms (posing %.3f) | %d draws, %d k skinned triangles (eyes %d k, "
                 "shadow %d k; last frame) | poses %d, rows %d, culled %d, blobs %d, demoted %d | LOD 0/1/2: %d/%d/%d",
                 a.game.visitors.list.size(), a.game.visitors.statMs, a.renderer.statSkinMsLast, a.renderer.statSkinPoseMs,
                 a.renderer.statSkinDrawsLast, a.renderer.statSkinTrisLast / 1000, a.renderer.statSkinEyeTrisLast / 1000, a.renderer.statSkinShadowTrisLast / 1000,
                 a.renderer.statSkinPoses, a.renderer.statSkinRows, a.renderer.statSkinCulled, a.renderer.statSkinBlobs, a.renderer.statSkinDemoted,
                 a.renderer.statSkinLod[0], a.renderer.statSkinLod[1], a.renderer.statSkinLod[2]);
        for (double& v : a.stage) v = 0;
        a.statT = now;
        a.frameMsAcc = a.frameMsMax = a.simAcc = a.simMax = a.waitAcc = 0;
        a.statFrames = 0;
    }
}

}  // namespace

static AAssetManager* gAssets = nullptr;
// Files under assets/ in the APK (core/assets.h).
static bool readApkAsset(const char* path, std::vector<uint8_t>& out) {
    if (!gAssets) return false;
    AAsset* f = AAssetManager_open(gAssets, path, AASSET_MODE_BUFFER);
    if (!f) return false;
    out.resize(size_t(AAsset_getLength(f)));
    int n = AAsset_read(f, out.data(), out.size());
    AAsset_close(f);
    return n == int(out.size());
}

void android_main(android_app* app) {
    gAssets = app->activity->assetManager;
    setAssetReader(readApkAsset);
    static App a;  // large; keep it off the stack

    a.app = app;
    a.mainTid = currentThreadId();
    app->userData = &a;
    app->onAppCmd = handleCmd;
    a.placementFile = std::string(app->activity->internalDataPath ? app->activity->internalDataPath : ".") + "/table.bin";
    LOGI("Sandbox starting");

    if (!initInstance(a)) { ANativeActivity_finish(app->activity); return; }
    // Android XR: hand joints need the runtime permission. Ask now, before the session runs; the answer is checked in
    // the main loop and the hand trackers are remade once it is granted. Systems without the permission (PICO) skip it.
    {
        const char* perm = "android.permission.HAND_TRACKING";
        if (a.extHandJoints && permissionKnown(app, perm) && !permissionGranted(app, perm)) {
            requestPermission(app, perm);
            a.handPermPending = true;
            LOGI("Hand tracking: asked for %s", perm);
        }
    }
    initActions(a);
    if (!initSession(a) || !initSwapchain(a)) { ANativeActivity_finish(app->activity); return; }
    initPassthroughAndDisplay(a);
    const char* eyePermission = "com.picovr.permission.EYE_TRACKING";
    if (a.eyeSupported && permissionKnown(app, eyePermission) && !permissionGranted(app, eyePermission))
        requestPermission(app, eyePermission);

    int cores = int(sysconf(_SC_NPROCESSORS_ONLN));
    int workers = std::max(1, std::min(3, cores - 3));  // leave room for main/render, compositor and the sim thread
    a.pool.start(workers);
    LOGI("CPU cores %d -> %d sim workers + 1 sim thread", cores, workers);
    a.demo = prop("debug.sandbox.demo", 0) != 0;
    a.pottleNow = prop("debug.sandbox.pottle", 0) != 0;
    a.game.visitors.crowd = prop("debug.sandbox.crowd", 0);
    a.game.visitors.crowdMix = prop("debug.sandbox.crowdmix", 0);
    a.renderer.skinCull = prop("debug.sandbox.cull", a.renderer.skinCull);
    if (int blobs = prop("debug.sandbox.blobs", -1); blobs >= 0) a.renderer.skinBlobFrom = blobs / 100.f;
    a.renderer.skinAnimRate = prop("debug.sandbox.animrate", a.renderer.skinAnimRate);
    a.renderer.skinTriBudget = prop("debug.sandbox.tribudget", a.renderer.skinTriBudget);
    a.renderer.skinTwoWeights = prop("debug.sandbox.weights2", a.renderer.skinTwoWeights);
    a.renderer.skinLod = prop("debug.sandbox.lod", -1);
    a.renderer.skinFast = prop("debug.sandbox.skinfast", 1);
    a.renderer.toonLight = prop("debug.sandbox.toon", 0);
    a.renderer.toonOutline = prop("debug.sandbox.toonink", a.renderer.toonLight ? 6 : 0) / 10000.f;
    a.benchView = prop("debug.sandbox.benchview", 0) != 0;
    {
        // Steady bare hands (game/hand_filter.h): each part can be switched off to compare.
        HandTuning& ht = a.game.handTuning;
        if (prop("debug.sandbox.handfilter", 1) == 0) ht.allOff();
        ht.graceSec = prop("debug.sandbox.handgrace", int(ht.graceSec * 1000.f + 0.5f)) / 1000.f;
        ht.smooth = prop("debug.sandbox.handsmooth", ht.smooth ? 1 : 0) != 0;
        ht.steady = prop("debug.sandbox.handsteady", ht.steady ? 1 : 0) != 0;
        ht.radii = prop("debug.sandbox.handradii", ht.radii ? 1 : 0) != 0;
        LOGI("Hands: grace %.0f ms, smoothing %s, steady gestures %s, model radii %s", ht.graceSec * 1000.f, ht.smooth ? "on" : "off",
             ht.steady ? "on" : "off", ht.radii ? "when the runtime's are placeholders" : "by the old sizes test");
    }
    {
        // The scoop's trowel hold and early pour, a tool held with the index finger free, sinking buttons (Game::acts).
        ActTuning& at = a.game.acts;
        at.trowel = prop("debug.sandbox.scoophold", at.trowel ? 1 : 0) != 0;
        at.trowelDeg = float(prop("debug.sandbox.scoopangle", int(at.trowelDeg + 0.5f)));
        at.pourDeg = float(prop("debug.sandbox.scooppour", int(at.pourDeg + 0.5f)));
        at.freeIndex = prop("debug.sandbox.toolhold", at.freeIndex ? 1 : 0) != 0;
        at.sinkButtons = prop("debug.sandbox.buttonsink", at.sinkButtons ? 1 : 0) != 0;
        at.fitGrip = prop("debug.sandbox.fitgrip", at.fitGrip ? 1 : 0) != 0;
        LOGI("Acts: scoop %s (%.0f deg toward the thumb), pours from %.0f deg%s, tools held %s, buttons %s, fit grip %s",
             at.trowel ? "held like a trowel" : "held as it was taken", at.trowelDeg, at.pourDeg > 0 ? at.pourDeg : 66.f, at.pourDeg > 0 ? "" : " (as before)",
             at.freeIndex ? "by the curled fingers, index free" : "as before (a pinch drops when it opens)", at.sinkButtons ? "sink and fire once" : "as before",
             at.fitGrip ? "on" : "off");
    }
    a.game.weatherForce = prop("debug.sandbox.weather", -1);   // 0 clear, 1 overcast, 2 drizzle, 3 rain; -1 = it drifts
    a.autoplace = a.demo || prop("debug.sandbox.autoplace", 0) != 0;
    GameMode gm = prop("debug.sandbox.mode", 0) == 1 ? GameMode::Tide : GameMode::Sandbox;
    if (a.demo) a.segs = gm == GameMode::Tide ? tideSegments(true) : demoSegments();
    Pose saved;
    bool have = !a.autoplace && loadPlacement(a, saved);
    int layout = prop("debug.sandbox.layout", gm == GameMode::Tide ? 1 : (a.demo ? 0 : 4));
    // Your gardens are kept in the app's private storage: three of them (garden1.bin.* .. garden3.bin.*), chosen in
    // the garden journal (game/main_menu.h); the one garden from before the journal (garden.bin.*) becomes Garden 1.
    std::string gardenBase;
    if (app->activity->internalDataPath) {
        gardenBase = std::string(app->activity->internalDataPath) + "/garden";
        const int pathSlot = Game::migrateLegacySave(gardenBase);
        if (pathSlot && prop("debug.sandbox.newgarden", 0) != 0)   // the path garden was the one being played: it is the one to continue
            if (FILE* f = std::fopen((gardenBase + ".last").c_str(), "wb")) { std::fprintf(f, "%d\n", pathSlot); std::fclose(f); }
        a.game.slotBase = gardenBase;
        a.game.slot = Game::lastSlotOf(gardenBase);
        a.game.savePath = Game::slotPath(gardenBase, a.game.slot);
    }
    // The journal first, unless a debug run goes straight in (debug.sandbox.skipmenu 1, the demo, autoplace, and the
    // First Lantern review garden below, which keeps its own files). debug.sandbox.newgarden is from before the journal:
    // the path garden it chose is one of the journal's gardens now, and NEW GARDEN starts one over.
    a.game.menuFirst = !a.demo && !a.autoplace && prop("debug.sandbox.skipmenu", 0) == 0 && prop("debug.sandbox.firstten", 0) == 0;
    const bool pathProp = gardenBase.empty() && prop("debug.sandbox.newgarden", 0) != 0;   // only where there are no gardens kept
    // debug.sandbox.newgarden: 1 plays the gardener's path in a garden of its own (garden.bin.path, kept between launches),
    // 2 starts that garden over; your own garden is kept as it is either way (set below, before init).
    a.game.freshGarden = pathProp && prop("debug.sandbox.newgarden", 0) == 2;
    Game::kMaxSeaPlot = prop("debug.sandbox.seacap", Game::kMaxSeaPlot);   // lift the sea-slab size cap, for timing
    a.game.debugSun = prop("debug.sandbox.sun", 0) != 0;        // the free time skip, as a row on the settings panel
    a.game.debugPlaces = prop("debug.sandbox.places", 0) != 0;  // the PLACES board open before Ring I is done
    a.game.levelsOn = prop("debug.sandbox.firstten", 0) == 0;   // the gardener's path (docs/LEVELS.md); the First Lantern review keeps the lesson
    if (pathProp && !a.game.savePath.empty()) a.game.savePath += ".path";   // (before the size is read: its own)
    int sizeWanted = prop("debug.sandbox.size", -1);   // 0 small .. 3 huge; default: the size last used
    if (sizeWanted < 0 && pathProp) {
        // The gardener's path garden starts small (docs/LEVELS.md section 7) until a size is chosen for it.
        FILE* f = a.game.savePath.empty() ? nullptr : std::fopen((a.game.savePath + ".size").c_str(), "rb");
        if (f) std::fclose(f); else sizeWanted = 0;
    }
    a.game.setPlot(sizeWanted);
    {
        // The game's language: the one chosen on the settings panel (kept beside the garden, garden.bin.lang), else the
        // system's (Chinese gives zh-Hans, anything else English); debug.sandbox.lang beats both, for testing.
        char sys[3] = {};
        if (app->config) AConfiguration_getLanguage(app->config, sys);
        std::string lang = languageForSystem(sys);
        const std::string saved = Game::savedLanguage(a.game.langBase());
        if (!saved.empty()) lang = saved;
        char pv[PROP_VALUE_MAX] = {};
        const bool forced = __system_property_get("debug.sandbox.lang", pv) > 0;
        if (forced) lang = pv;
        LOGI("Text: system language \"%s\", saved \"%s\"%s -> %s", sys, saved.c_str(), forced ? ", debug.sandbox.lang" : "", lang.c_str());
        setLanguage(lang);
    }
    if (prop("debug.sandbox.firstten", 0) != 0) {
        a.game.firstTen = true;
        a.game.freshGarden = true;
        layout = int(Layout::Garden);
        if (!a.game.savePath.empty()) a.game.savePath += ".review";   // your own garden is kept as it is
        LOGI("Lesson: debug.sandbox.firstten: the First Lantern starts in a new garden (saved apart, as %s)", a.game.savePath.c_str());
    }
    if (pathProp && !a.game.firstTen) {
        // The gardener's path from the start, in a garden of its own (garden.bin.path, kept between launches); yours is
        // kept as it is. Set the property back to 0 to return to your garden.
        layout = int(Layout::Garden);
        if (std::string pl = Game::savedLanguage(gardenBase.empty() ? a.game.savePath.substr(0, a.game.savePath.size() - 5) : gardenBase + ".bin");
            !pl.empty() && Game::savedLanguage(a.game.savePath).empty())
            setLanguage(pl);   // your language, though
        LOGI("Levels: debug.sandbox.newgarden: the gardener's path garden (%s)", a.game.savePath.c_str());
    }
    a.game.init(&a.pool, have, saved, gm, Layout(std::max(0, std::min(kLayoutCount - 1, layout))));
    a.game.xrRestedInput = !a.demo && !a.benchView;
    a.game.passthroughAvail = a.passthrough;   // without it the cozy room is always up
    if (prop("debug.sandbox.record", 0) != 0 && app->activity->internalDataPath)
        a.game.lesson.recorder.start(std::string(app->activity->internalDataPath) + "/hands.hand");
    int hour = prop("debug.sandbox.time", -1);
    if (hour >= 0) a.game.timeOfDay = float(hour);
    int ds = prop("debug.sandbox.dayspeed", -1);  // hundredths of an hour per second; default: a 12-minute day
    if (ds >= 0) a.game.daySpeed = ds / 100.f;
    a.simTask.start([&] { a.game.stepSim(a.simDt); });
    a.volume = prop("debug.sandbox.volume", 70) / 100.f;   // 0 = no sound
    // Sound files: the cue list (assets/sound/cues.txt), or the placeholder test sounds with debug.sandbox.soundtest 1
    // (only in an APK built with tools/build_android.py --soundtest). No files: the procedural sounds alone.
    if (a.volume > 0) a.audio.loadSounds(loadAsset, prop("debug.sandbox.soundtest", 0) ? "sound/test/cues.txt" : "sound/cues.txt");
    a.fxBase = prop("debug.sandbox.fxvolume", 100) / 100.f;
    a.musicBase = prop("debug.sandbox.musicvolume", 100) / 100.f;
    a.audio.setVolume(SoundBus::Effects, a.fxBase * Game::levelGain(a.game.soundLevel));
    a.audio.setVolume(SoundBus::Music, a.musicBase * Game::levelGain(a.game.musicLevel));
    if (a.volume > 0) a.audio.start();
    // For comparing on the headset: the one-cell reference passes, and tiles per thread hand-out.
    if (prop("debug.sandbox.scalar", 0)) a.game.sim.simd = false;
    a.game.sim.tileChunk = prop("debug.sandbox.chunk", 1);

    RenderOptions ro;
    ro.gles = true;
    ro.multiview = a.multiview;
    ro.passthrough = a.passthrough;
    ro.manualGamma = a.manualGamma;
    ro.shadowSize = prop("debug.sandbox.shadows", 1024);
    ro.debugSkip = prop("debug.sandbox.skip", 0);
    ro.handCutout = prop("debug.sandbox.handcutout", 0) != 0;
    a.gardenVisits = !a.demo && !a.benchView;
    a.game.visitsOn = a.gardenVisits;   // VISIT on the lantern-post menu; MOVE opens Move Garden from the chair
    if (a.gardenVisits) a.renderer.gardenWalk = &a.walk;
    if (!a.renderer.init(ro)) LOGE("Renderer init reported shader errors");
    a.statT = nowSeconds();

    while (!app->destroyRequested && !a.exitRequested) {
        for (;;) {
            int events = 0;
            android_poll_source* source = nullptr;
            int timeout = (!a.resumed && !a.sessionRunning && !app->destroyRequested) ? 250 : 0;
            if (ALooper_pollOnce(timeout, nullptr, &events, (void**)&source) < 0) break;
            if (source) source->process(app, source);
            if (app->destroyRequested) break;
        }
        pollEvents(a);
        if (a.handPermPending && nowSeconds() > a.handPermCheckT) {
            a.handPermCheckT = nowSeconds() + 1.0;
            if (permissionGranted(app, "android.permission.HAND_TRACKING")) {
                a.handPermPending = false;
                LOGI("Hand tracking: permission granted, remaking the hand trackers");
                if (a.session) createHandTrackers(a);
            }
        }
        if (!a.sessionRunning) continue;
        renderFrame(a);
    }
    a.simTask.wait();
    a.simTask.stop();
    a.pool.stop();
    if (a.session) xrDestroySession(a.session);
    if (a.instance) xrDestroyInstance(a.instance);
    app->activity->vm->DetachCurrentThread();   // attached by jniEnv() for the permission calls (harmless if not)
    LOGI("Sandbox exiting");
}
