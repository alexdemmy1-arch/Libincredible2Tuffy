// Incredible Menu - Quest standalone (IL2CPP, arm64) port using BNM-Android.
// Build as a shared library with C++20, BNM, and a hooking library (e.g. Dobby) enabled
// in BNM's UserSettings/GlobalSettings.hpp. Set UNITY_VER there to match the game.
// Y on the LEFT controller opens/closes the menu.
// Movement and rig mods only work offline or in private Photon rooms.
#include <jni.h>
#include <dlfcn.h>
#include <dirent.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <cstring>
#include <string_view>
#include <utility>
#include <vector>
#include <android/log.h>
#include <csignal>
#include <cstdio>
#include <fcntl.h>
#include <sys/stat.h>
#include <ucontext.h>
#include <unistd.h>

#include <BNM/Loading.hpp>
#include <BNM/UserSettings/GlobalSettings.hpp>
#include <BNM/Class.hpp>
#include <BNM/Method.hpp>
#include <BNM/Field.hpp>
#include <BNM/Utils.hpp>
#include <BNM/ClassesManagement.hpp>
#include <BNM/UnityStructures.hpp>
#include <BNM/ComplexMonoStructures.hpp>

using BNM::Class;
using BNM::Method;
using BNM::Field;
using V2 = BNM::Structures::Unity::Vector2;
using V3 = BNM::Structures::Unity::Vector3;
using Quat = BNM::Structures::Unity::Quaternion;
using Col = BNM::Structures::Unity::Color;
using Hit = BNM::Structures::Unity::RaycastHit;
using Obj = BNM::IL2CPP::Il2CppObject;
using Str = BNM::Structures::Mono::String;

#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "IncredibleMenu", __VA_ARGS__)
// ---------- log file: startup steps and crashes ----------
static int logFd = -1;
static void Step(const char* msg) {
    LOG("%s", msg);
    if (logFd >= 0) { write(logFd, msg, strlen(msg)); write(logFd, "\n", 1); fsync(logFd); }
}
static struct sigaction oldAct[32];
static void OnCrash(int sig, siginfo_t* info, void* context) {
    uintptr_t pc = 0;
#ifdef __aarch64__
    pc = ((ucontext_t*) context)->uc_mcontext.pc;
#endif
    Dl_info d{};
    bool found = dladdr((void*) pc, &d) && d.dli_fname;
    char line[512];
    snprintf(line, sizeof line, "CRASH signal %d at %p, in %s + 0x%lx (%s)", sig, info->si_addr,
             found ? d.dli_fname : "unknown", found ? (unsigned long) (pc - (uintptr_t) d.dli_fbase) : (unsigned long) pc,
             found && d.dli_sname ? d.dli_sname : "?");
    Step(line);
    sigaction(sig, &oldAct[sig], nullptr); // hand back to the normal handler
}
static void StartLog() {
    char pkg[256] = {};
    if (FILE* f = fopen("/proc/self/cmdline", "r")) { fread(pkg, 1, sizeof pkg - 1, f); fclose(f); }
    std::string name = "incrediblemenu_" + std::to_string(getpid()) + ".txt";
    std::string path = "/sdcard/Download/" + name;
    logFd = open(path.c_str(), O_CREAT | O_WRONLY | O_APPEND, 0666);
    if (logFd < 0) {
        std::string dir = std::string("/sdcard/Android/data/") + pkg;
        mkdir(dir.c_str(), 0771);
        mkdir((dir + "/files").c_str(), 0771);
        logFd = open((dir + "/files/" + name).c_str(), O_CREAT | O_WRONLY | O_APPEND, 0666);
    }
    struct sigaction act{};
    act.sa_sigaction = OnCrash;
    act.sa_flags = SA_SIGINFO | SA_ONSTACK;
    for (int sig : {SIGSEGV, SIGABRT, SIGBUS, SIGILL, SIGTRAP}) sigaction(sig, &act, &oldAct[sig]);
}

#define CORE "UnityEngine"
// Cached method lookup: by parameter count (FN) or by parameter names (FNP).
#define FN(R, ns, cls, name, n) ([]() -> Method<R>& { static Method<R> m = Class(ns, cls).GetMethod(name, n); return m; }())
#define FNP(R, ns, cls, name, ...) ([]() -> Method<R>& { static Method<R> m = Class(ns, cls).GetMethod(name, {__VA_ARGS__}); return m; }())

static Str* S(const std::string& s) { return BNM::CreateMonoString(s); }

// GC handle: stops il2cpp from collecting objects we only reference from native code.
struct Ref {
    uint32_t h = 0;
    static void* sym(const char* n) {
        static void* lib = dlopen("libil2cpp.so", RTLD_NOW);
        return dlsym(lib, n);
    }
    Obj* get() const {
        static auto f = (Obj* (*)(uint32_t)) sym("il2cpp_gchandle_get_target");
        return h ? f(h) : nullptr;
    }
    Ref& operator=(Obj* o) {
        static auto make = (uint32_t (*)(Obj*, bool)) sym("il2cpp_gchandle_new");
        static auto drop = (void (*)(uint32_t)) sym("il2cpp_gchandle_free");
        if (h) drop(h);
        h = o ? make(o, false) : 0;
        return *this;
    }
    // A destroyed Unity object keeps its wrapper but loses its native pointer.
    bool alive() const {
        Obj* o = get();
        return o && *(void**)((char*)o + sizeof(Obj)) != nullptr;
    }
    operator Obj*() const { return alive() ? get() : nullptr; }
};

// ---------- Unity wrappers ----------
static BNM::MonoType* TypeOf(const char* ns, const char* n) { return Class(ns, n).GetMonoType(); }
static Obj* NewGO(const std::string& n) { return Class(CORE, "GameObject").CreateNewObjectParameters(S(n)); }
static Obj* Primitive(int type) { return FN(Obj*, CORE, "GameObject", "CreatePrimitive", 1)(type); }
static Obj* TF(Obj* o) { return FN(Obj*, CORE, "GameObject", "get_transform", 0)[o](); }
static Obj* CompTF(Obj* c) { return FN(Obj*, CORE, "Component", "get_transform", 0)[c](); }
static Obj* GOof(Obj* c) { return FN(Obj*, CORE, "Component", "get_gameObject", 0)[c](); }
static void SetActive(Obj* go, bool v) { FN(void, CORE, "GameObject", "SetActive", 1)[go](v); }
static Obj* GetComp(Obj* go, const char* ns, const char* n) {
    static std::map<std::string, BNM::MonoType*> types; // type lookup is slow, so remember it
    BNM::MonoType*& type = types[std::string(ns) + "." + n];
    if (!type) type = TypeOf(ns, n);
    return FNP(Obj*, CORE, "GameObject", "GetComponent", "type")[go](type);
}
static Obj* AddComp(Obj* go, const char* n) {
    return FNP(Obj*, CORE, "GameObject", "AddComponent", "componentType")[go](TypeOf(CORE, n));
}
static void Destroy(Obj* o) { if (o) FN(void, CORE, "Object", "Destroy", 1)(o); }

static V3 Pos(Obj* t) { return FN(V3, CORE, "Transform", "get_position", 0)[t](); }
static V3 Fwd(Obj* t) { return FN(V3, CORE, "Transform", "get_forward", 0)[t](); }
static V3 Rgt(Obj* t) { return FN(V3, CORE, "Transform", "get_right", 0)[t](); }
static Quat Rot(Obj* t) { return FN(Quat, CORE, "Transform", "get_rotation", 0)[t](); }
static void SetPos(Obj* t, V3 v) { FN(void, CORE, "Transform", "set_position", 1)[t](v); }
static void SetRot(Obj* t, Quat q) { FN(void, CORE, "Transform", "set_rotation", 1)[t](q); }
static void SetLPos(Obj* t, V3 v) { FN(void, CORE, "Transform", "set_localPosition", 1)[t](v); }
static void SetLRot(Obj* t, Quat q) { FN(void, CORE, "Transform", "set_localRotation", 1)[t](q); }
static void SetScale(Obj* t, V3 v) { FN(void, CORE, "Transform", "set_localScale", 1)[t](v); }
static void SetParent(Obj* t, Obj* p) { FN(void, CORE, "Transform", "SetParent", 2)[t](p, false); }
static V3 ToLocal(Obj* t, V3 w) { return FN(V3, CORE, "Transform", "InverseTransformPoint", 1)[t](w); }
static Quat Look(V3 f, V3 up) { return FN(Quat, CORE, "Quaternion", "LookRotation", 2)(f, up); }

static Obj* Head() {
    Obj* cam = FN(Obj*, CORE, "Camera", "get_main", 0)();
    if (!cam) {
        auto* all = (BNM::Structures::Mono::Array<Obj*>*) FN(Obj*, CORE, "Camera", "get_allCameras", 0)();
        if (all && all->GetCapacity() > 0) cam = all->GetData()[0];
    }
    return cam ? CompTF(cam) : nullptr;
}
static float Now() { return FN(float, CORE, "Time", "get_time", 0)(); }
static float Delta() { return FN(float, CORE, "Time", "get_deltaTime", 0)(); }

static Obj* Rend(Obj* go) { return GetComp(go, CORE, "Renderer"); }
static Obj* MatOf(Obj* rend) { return FN(Obj*, CORE, "Renderer", "get_material", 0)[rend](); }
static void SetMat(Obj* rend, Obj* m) { FN(void, CORE, "Renderer", "set_material", 1)[rend](m); }
static void SetColor(Obj* m, Col c) { FN(void, CORE, "Material", "set_color", 1)[m](c); }
static void Tint(Obj* go, Col c) { SetColor(MatOf(Rend(go)), c); }

static Obj* Mat(Col c, Obj* tex = nullptr, int queue = 3000) {
    auto find = FN(Obj*, CORE, "Shader", "Find", 1);
    Obj* sh = find(S("Sprites/Default"));
    if (!sh) sh = find(S("UI/Default"));
    if (!sh) sh = find(S("Unlit/Color"));
    if (!sh) sh = find(S("Universal Render Pipeline/Unlit"));
    static auto ctor = Method<void>(Class(CORE, "Material").GetMethod(".ctor", {"shader"}));
    Obj* m = Class(CORE, "Material").CreateNewInstance();
    ctor[m](sh);
    SetColor(m, c);
    if (tex) FN(void, CORE, "Material", "set_mainTexture", 1)[m](tex);
    FN(void, CORE, "Material", "set_renderQueue", 1)[m](queue);
    return m;
}

static void RemoveCollider(Obj* go) { Destroy(GetComp(go, CORE, "Collider")); }

static Obj* Quad(Obj* parent, V3 pos, V2 size, Obj* mat) {
    Obj* go = Primitive(5); // PrimitiveType.Quad
    RemoveCollider(go);
    SetParent(TF(go), parent);
    SetLPos(TF(go), pos);
    SetScale(TF(go), {size.x, size.y, 1});
    SetMat(Rend(go), mat);
    return go;
}
static Obj* Ball(float scale, Col c) {
    Obj* go = Primitive(0); // Sphere
    RemoveCollider(go);
    SetScale(TF(go), {scale, scale, scale});
    SetMat(Rend(go), Mat(c, nullptr, 3200));
    return go;
}
static Obj* Line(float width, Col c) {
    Obj* go = NewGO("IM_Line");
    Obj* lr = AddComp(go, "LineRenderer");
    SetMat(lr, Mat(c, nullptr, 3200));
    FN(void, CORE, "LineRenderer", "set_startWidth", 1)[lr](width);
    FN(void, CORE, "LineRenderer", "set_endWidth", 1)[lr](width);
    FN(void, CORE, "LineRenderer", "set_positionCount", 1)[lr](2);
    return lr;
}
static void LinePoint(Obj* lr, int i, V3 p) { FN(void, CORE, "LineRenderer", "SetPosition", 2)[lr](i, p); }

// ---------- XR input ----------
struct InputDevice { uint64_t id; bool initialized; };
enum { LeftHand = 4, RightHand = 5 }; // XRNode

static uint64_t Dev(int node) {
    return FN(InputDevice, "UnityEngine.XR", "InputDevices", "GetDeviceAtXRNode", 1)(node).id;
}
template<class T>
static bool Feature(int node, const char* method, const char* usage, T* out) {
    static std::map<std::string, Method<bool>> methods;
    auto it = methods.find(method);
    if (it == methods.end()) it = methods.emplace(method, Method<bool>(Class("UnityEngine.XR", "InputDevices").GetMethod(method, 3))).first;
    Method<bool>& m = it->second;
    return m(Dev(node), S(usage), out);
}
static bool Btn(int n, const char* u) { bool v = false; Feature(n, "TryGetFeatureValue_bool", u, &v); return v; }
static float Trigger(int n) { float v = 0; Feature(n, "TryGetFeatureValue_float", "Trigger", &v); return v; }
static V2 Stick(int n) { V2 v{}; Feature(n, "TryGetFeatureValue_Vector2f", "Primary2DAxis", &v); return v; }
static void Haptic() {
    FN(bool, "UnityEngine.XR", "InputDevices", "SendHapticImpulse", 4)(Dev(RightHand), 0u, 0.5f, 0.05f);
}

// ---------- colour ----------
static Col RGBA(float r, float g, float b, float a = 1) { Col c; c.r = r; c.g = g; c.b = b; c.a = a; return c; }
static Col HSV(float h, float s, float v) {
    auto f = [&](float n) {
        float k = std::fmod(n + h * 6.f, 6.f);
        return v - v * s * std::max(0.f, std::min({k, 4.f - k, 1.f}));
    };
    return RGBA(f(5), f(3), f(1));
}

// ---------- settings ----------
constexpr float PanelScale = .8f;
static float sliderHalf = .13f;
constexpr int LaserPoints = 24;
constexpr float SpeedMin = 10, SpeedMax = 30;
static float SliderY = -.05f; // set in Build: higher up in menus whose Settings list is long
constexpr float BoostJump = 8.5f, BoostMult = 1.4f, ArmStretch = 1.18f;
constexpr float OrbitRadius = .8f, OrbitHeight = .5f, OrbitSpeed = 140, Pi = 3.14159265f;

// ---------- state ----------
// ---------- notifications: what each button does ----------
static bool notifications = false;
static std::string notice;
static float noticeUntil = 0;
static const char* Describe(const std::string& label) {
    static const std::pair<const char*, const char*> about[] = {
    {"Joystick Fly", "fly with the sticks"},
    {"Normal Fly", "right trigger flies where you point"},
    {"Platforms", "hold grip to stand on air"},
    {"Speed Boost", "run and jump faster"},
    {"Long Arms", "longer reach"},
    {"Longer Arms", "even longer reach"},
    {"Super Mega Fart", "swing both arms to rise"},
    {"Noclip", "right trigger passes through walls"},
    {"Up And Down", "left trigger up  right trigger down"},
    {"Car Monke", "hold B to drive where you look"},
    {"Launch Monke", "shoots you into the air"},
    {"Faster Speed", "an even faster boost"},
    {"Pull", "grip aims and trigger reels you in"},
    {"Rig Gun", "grip aims and trigger places your rig"},
    {"Orbit Rig", "your rig circles you"},
    {"Invis Monke", "hides your rig"},
    {"Ghost Monke", "press A to freeze your rig"},
    {"Rainbow Monke", "changes your colour every second"},
    {"Spaz Head", "spins your head"},
    {"Pet Gilla", "spawns a pet you can pet and carry"},
    {"Friend Grabber", "grip aims and trigger grabs a friend"},
    {"Player Can Grab Me", "lets menu users drag you"},
    {"Player Can Kick Me", "lets menu users kick you"},
    {"Player Can Troll Me", "lets menu users shake your screen"},
    {"Select Player", "picks someone who opted in"},
    {"Kick Player", "kicks the picked player"},
    {"Screen Shake", "shakes the picked player"},
    {"Check Mods", "shows what menu a player uses"},
    {"Checker Gun", "grip aims and trigger checks a player"},
    {"Leave Room", "leaves the room"},
    {"Join Random Room", "joins a public room"},
    {"Select Sound", "picks your next sound"},
    {"Play Sound", "plays it on your headset"},
    {"Stop Sound", "stops the sound"},
    {"Still Menu", "ImGui window stays in place"},
    {"ImGui Follow", "ImGui window copies your left hand"},
    {"ImGui Menu", "switches menu style"},
    {"Rainbow Menu", "menu fades through colours"},
    {"Rainbow Lines", "outlines fade through colours"},
    {"Reset Lines", "puts outline colour back"},
    };
    for (auto& a : about) if (label == a.first) return a.second;
    return nullptr;
}
struct Button {
    std::string label;
    V2 pos, size; int tab;
    std::function<bool()> on; std::function<void()> press;
    Ref go, quad, pill, knob;
    float angle = 0; // radians, for buttons placed around a circle
    int kind = 0; // ImGui: 0 tab, 1 toggle, 2 action. Holdable: 3 tab, 4 mod
};
static bool gripped = false;          // false = place the held menu again
static bool imguiFollow = false, followSet = false;
static int column = 0; // left column of the default menu: 0 main, 1 extras ("<"), 2 movement 2 (">")
static bool upDown, carMonke, fasterBoost, launchNow, pull;
static bool petOn = false;
static float petHue = .3f, petSat = .75f;
static Ref petWheel, shadeWheel;
static float lineShade = 0;
static float menuShade = 0; // -0.6 (blacker) to +0.6 (whiter), 0 = the plain colour
static Col Shaded(Col c) {
    if (menuShade >= 0) { c.r += (1 - c.r) * menuShade; c.g += (1 - c.g) * menuShade; c.b += (1 - c.b) * menuShade; }
    else { const float k = 1 + menuShade; c.r *= k; c.g *= k; c.b *= k; }
    return c;
}
static int background = 0; // 0 bus, 1 constellation, 2 none, 3 solar system
static int pointerStyle = 0; // 0 laser, 1 cursor
static float openedAt = -10;
static std::vector<Button> buttons;
static std::vector<Ref> themed;
struct Fill { Ref quad; float shade; };
static std::vector<Fill> fills; // backgrounds that follow the menu colour
static void Filled(Obj* quad, float shade) {
    Fill f;
    f.quad = quad;
    f.shade = shade;
    fills.push_back(f);
}
struct Outline { Ref quad; Col normal; };
static std::vector<Outline> outlines; // white or black box edges, so Line Colours can repaint them
static float lineHue = 0, menuSlide = 0, verityHue = .14f;
static Ref verityFace, verityRim, veritySide, veritySideDepth; // the parts that change colour
static int tab = -3; // -3 = side panel closed
static bool verityStyle, eicStyle, jokerFont, menuOpen, holdableStyle = false, stillMenu, rebuild, wideFont, built, prevY, prevTrig, pointerOnMenu, gunActive, searchedExtras;
static bool joystickFly, normalFly, platforms, speedBoost, longArms, rigGun, orbitRig, invisMonke, friendGrab, allowGrab, megaFart, allowKick, noclip, longerArms, rainbowMonke, rainbowMenu, lineMode, rainbowLines, spazHead, ghostMonke, allowTroll;
static float panelW = .5f, panelH = .44f, contentX = 0, holdHue = .61f, eicHue = .48f, jokerHue = .56f;
static float hue = .60f, flySpeed = 20, lastPress, nextSearch, nextRigSearch, orbitAngle;
static float origJump = -1, origMax = -1;
static Col theme;
static Ref panel, panelBg, finger, wheel, track, fill, handle, sliderText, soundText, photonText, laser, laserDot;
static int shownSpeed = -1, lastHover = -1;
static Ref sections[8];
static Ref kickText;
static std::string kickStatus = "no player selected", shownKick;
static int kickActor = -1, lastTrollCount = -1;
static float shakeUntil = 0;
static Ref jokerTitle;
static bool timStyle = false;
static bool CustomStyle() { return holdableStyle && !jokerFont && !eicStyle && !verityStyle && !timStyle; }
static Ref sideRoot, discRoot; // discRoot is the part of the Verity menu that turns
static float discSpin = 0, lastGrabAngle = 0;
static bool turningDisc = false;
// 0 default, 1 EIC, 2 Joker, 3 Verity
static int FontStyle() { return jokerFont ? 2 : eicStyle ? 1 : verityStyle ? 3 : timStyle ? 4 : 0; }
static void SetFont(int n) {
    eicStyle = n == 1;
    jokerFont = n == 2;
    verityStyle = n == 3;
    timStyle = n == 4;
    holdableStyle = n != 4; // Tim Font is an ImGui window, used with the pointer
    tab = n == 2 ? -2 : n == 1 || n == 4 ? 8 : -3;
    rebuild = true;
}
static int jokerPage = -1;
static Ref grabbed, grabLine, grabBall;
static V3 grabPos;
static float grabDist;
static bool grabTrig;
static Ref leftHand, rightHand, handParent, body, rig, boost;
static Ref leftPlat, rightPlat, gunLine, gunBall, scaled;
static V3 rigPos, origScale;
static Quat rigRot;
static bool moveRig, turnRig;

// ---------- safety gate ----------
static bool ModsAllowed() {
    static Class net("Photon.Pun", "PhotonNetwork");
    if (!net) return true; // game has no Photon PUN
    static Method<bool> inRoom = net.GetMethod("get_InRoom", 0);
    if (!inRoom()) return true;
    static Method<Obj*> current = net.GetMethod("get_CurrentRoom", 0);
    Obj* room = current();
    if (!room) return false;
    bool isVisible = true; // if it can't be read, treat the room as public
    static Method<bool> getter = Class("Photon.Realtime", "RoomInfo").GetMethod("get_IsVisible", 0);
    if (getter.IsValid()) isVisible = getter[room]();
    else {
        Field<bool> field = Class("Photon.Realtime", "RoomInfo").GetField("isVisible");
        if (field.GetInfo()) isVisible = field[room].Get();
        else { static bool told = false; if (!told) { told = true; Step("cannot read whether the room is private"); } }
    }
    static int last = -1;
    if (last != (int) isVisible) { last = isVisible; Step(isVisible ? "in a public room: mods off" : "in a private room: mods on"); }
    return !isVisible;
}

// ---------- soundboard (plays on your headset with Android's MediaPlayer) ----------
static JavaVM* javaVm;
static jclass unityPlayer;       // cached in JNI_OnLoad
static jobject player;           // the current MediaPlayer
static std::vector<std::string> sounds;
static int soundIndex = 0;
static std::string soundStatus = "no sound picked", shownStatus;

static JNIEnv* Env() {
    JNIEnv* env = nullptr;
    if (javaVm) javaVm->GetEnv((void**) &env, JNI_VERSION_1_6);
    return env; // Unity's main thread is already attached to Java
}
static bool Failed(JNIEnv* env) {
    if (!env->ExceptionCheck()) return false;
    env->ExceptionDescribe();
    env->ExceptionClear();
    return true;
}
static void CallPlayer(JNIEnv* env, jobject p, const char* method) {
    jclass c = env->GetObjectClass(p);
    env->CallVoidMethod(p, env->GetMethodID(c, method, "()V"));
    env->DeleteLocalRef(c);
    Failed(env);
}
static void StopSound() {
    JNIEnv* env = Env();
    if (!env || !player) return;
    CallPlayer(env, player, "release"); // also stops it
    env->DeleteGlobalRef(player);
    player = nullptr;
}
static bool Playing() {
    JNIEnv* env = Env();
    if (!env || !player) return false;
    jclass c = env->GetObjectClass(player);
    bool playing = env->CallBooleanMethod(player, env->GetMethodID(c, "isPlaying", "()Z"));
    env->DeleteLocalRef(c);
    return !Failed(env) && playing;
}
static void PlaySelected() {
    JNIEnv* env = Env();
    if (!env || sounds.empty()) { soundStatus = "select a sound first"; return; }
    StopSound();
    jclass c = env->FindClass("android/media/MediaPlayer");
    jobject p = env->NewObject(c, env->GetMethodID(c, "<init>", "()V"));
    jstring path = env->NewStringUTF(sounds[soundIndex].c_str());
    env->CallVoidMethod(p, env->GetMethodID(c, "setDataSource", "(Ljava/lang/String;)V"), path);
    bool bad = Failed(env);
    if (!bad) { env->CallVoidMethod(p, env->GetMethodID(c, "prepare", "()V")); bad = Failed(env); }
    if (!bad) { env->CallVoidMethod(p, env->GetMethodID(c, "start", "()V")); bad = Failed(env); }
    if (bad) { CallPlayer(env, p, "release"); soundStatus = "could not play file"; Step("sound failed to play"); }
    else player = env->NewGlobalRef(p);
    env->DeleteLocalRef(path);
    env->DeleteLocalRef(p);
    env->DeleteLocalRef(c);
}
static void AskPermission() {
    JNIEnv* env = Env();
    if (!env || !unityPlayer) return;
    jobject activity = env->GetStaticObjectField(unityPlayer, env->GetStaticFieldID(unityPlayer, "currentActivity", "Landroid/app/Activity;"));
    if (Failed(env) || !activity) return;
    jclass str = env->FindClass("java/lang/String");
    jobjectArray names = env->NewObjectArray(2, str, nullptr);
    env->SetObjectArrayElement(names, 0, env->NewStringUTF("android.permission.READ_EXTERNAL_STORAGE"));
    env->SetObjectArrayElement(names, 1, env->NewStringUTF("android.permission.READ_MEDIA_AUDIO"));
    jclass c = env->GetObjectClass(activity);
    env->CallVoidMethod(activity, env->GetMethodID(c, "requestPermissions", "([Ljava/lang/String;I)V"), names, 7);
    Failed(env);
}
static void ScanSounds() {
    sounds.clear();
    const std::string folder = "/sdcard/Download/Sounds";
    if (DIR* dir = opendir(folder.c_str())) {
        while (dirent* e = readdir(dir)) {
            std::string n = e->d_name, low = n;
            std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return std::tolower(c); });
            for (const char* ext : {".mp3", ".wav", ".ogg", ".m4a"})
                if (low.size() > 4 && low.compare(low.size() - 4, 4, ext) == 0) sounds.push_back(folder + "/" + n);
        }
        closedir(dir);
    }
    std::sort(sounds.begin(), sounds.end());
}
// File name without folder or extension, limited to what the menu font can draw.
static std::string SoundName() {
    std::string n = sounds[soundIndex];
    n = n.substr(n.rfind('/') + 1);
    n = n.substr(0, n.rfind('.'));
    for (char& c : n) {
        c = std::tolower((unsigned char) c);
        if (!std::isalnum((unsigned char) c) || (unsigned char) c > 127) c = ' ';
    }
    return n.substr(0, 22);
}
static void SelectSound() {
    std::string current = sounds.empty() ? "" : sounds[soundIndex];
    ScanSounds();
    if (sounds.empty()) { soundIndex = 0; soundStatus = "no sounds found"; Step("no sounds in Download/Sounds"); AskPermission(); return; }
    auto it = std::find(sounds.begin(), sounds.end(), current);
    soundIndex = it == sounds.end() ? 0 : (int) ((it - sounds.begin() + 1) % sounds.size());
    soundStatus = SoundName();
}

// ---------- photon ----------
static std::string photonStatus = "photon", shownPhoton;

static bool InRoom() {
    static Class net("Photon.Pun", "PhotonNetwork");
    if (!net) return false;
    static Method<bool> inRoom = net.GetMethod("get_InRoom", 0);
    return inRoom.IsValid() && inRoom();
}
static void LeaveRoom() {
    Class net("Photon.Pun", "PhotonNetwork");
    if (!net) { photonStatus = "game has no photon pun"; return; }
    if (!InRoom()) { photonStatus = "not in a room"; return; }
    Method<bool> leave = net.GetMethod("LeaveRoom", 1);
    photonStatus = leave.IsValid() && leave(true) ? "leaving room" : "could not leave";
    Step(photonStatus.c_str());
}
static void JoinRandom() {
    Class net("Photon.Pun", "PhotonNetwork");
    if (!net) { photonStatus = "game has no photon pun"; return; }
    if (InRoom()) { photonStatus = "leave the room first"; return; }
    Method<bool> join = net.GetMethod("JoinRandomRoom", 0);
    photonStatus = join.IsValid() && join() ? "joining a room" : "not ready try again";
    Step(photonStatus.c_str());
}

static void SelectPlayer();
static void KickPlayer();
static void TrollPlayer();
static void CheckMods();
static bool checkerGun = false;

// ---------- menu sounds: open (rising), close (falling), tap (chord) ----------
// Generated here as small WAV files, then played with Android's MediaPlayer.
static jobject uiPlayers[4];
static void WriteWav(const std::string& path, int kind) {
    const int rate = 22050;
    const float length = kind == 0 ? .36f : kind == 1 ? .27f : kind == 3 ? .14f : .26f;
    std::vector<int16_t> pcm((size_t) (rate * length));
    for (size_t i = 0; i < pcm.size(); i++) {
        const float t = i / (float) rate;
        float v = 0;
        if (kind == 3) { // two quick mechanical clicks
            for (float click : {0.f, .06f}) {
                const float since = t - click;
                if (since >= 0 && since < .012f) v += std::sin(2 * Pi * 2200 * since) * std::exp(-since * 420);
            }
        } else if (kind == 2) { // C5, G5 and D6 struck together
            v = (std::sin(2 * Pi * 523.25f * t) + .8f * std::sin(2 * Pi * 783.99f * t) + .7f * std::sin(2 * Pi * 1174.66f * t)) / 2.5f
                * std::exp(-t * 10);
        } else { // D4, A4, D5 one after another (reversed when closing)
            const float up[] = {293.66f, 440, 587.33f};
            for (int n = 0; n < 3; n++) {
                const float since = t - n * .065f;
                if (since > 0) v += .45f * std::sin(2 * Pi * up[kind == 0 ? n : 2 - n] * since) * std::exp(-since * 14);
            }
        }
        const float edge = std::min({1.f, t / .005f, (length - t) / .03f}); // no pops
        pcm[i] = (int16_t) (std::clamp(v * edge, -1.f, 1.f) * 20000);
    }
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return;
    const uint32_t bytes = pcm.size() * 2, riff = 36 + bytes, sixteen = 16, hz = rate, perSecond = rate * 2;
    const uint16_t one = 1, two = 2, bits = 16;
    std::fwrite("RIFF", 1, 4, f); std::fwrite(&riff, 4, 1, f); std::fwrite("WAVEfmt ", 1, 8, f);
    std::fwrite(&sixteen, 4, 1, f); std::fwrite(&one, 2, 1, f); std::fwrite(&one, 2, 1, f);
    std::fwrite(&hz, 4, 1, f); std::fwrite(&perSecond, 4, 1, f); std::fwrite(&two, 2, 1, f); std::fwrite(&bits, 2, 1, f);
    std::fwrite("data", 1, 4, f); std::fwrite(&bytes, 4, 1, f);
    std::fwrite(pcm.data(), 2, pcm.size(), f);
    std::fclose(f);
}
static void PlayUi(int kind) {
    JNIEnv* env = Env();
    if (!env) return;
    if (!uiPlayers[kind]) {
        char pkg[256] = {};
        if (FILE* f = std::fopen("/proc/self/cmdline", "r")) { std::fread(pkg, 1, sizeof pkg - 1, f); std::fclose(f); }
        const std::string file = std::string("/data/data/") + pkg + "/cache/im_ui" + std::to_string(kind) + ".wav";
        WriteWav(file, kind);
        jclass c = env->FindClass("android/media/MediaPlayer");
        jobject made = env->NewObject(c, env->GetMethodID(c, "<init>", "()V"));
        jstring path = env->NewStringUTF(file.c_str());
        env->CallVoidMethod(made, env->GetMethodID(c, "setDataSource", "(Ljava/lang/String;)V"), path);
        bool bad = Failed(env);
        if (!bad) { env->CallVoidMethod(made, env->GetMethodID(c, "prepare", "()V")); bad = Failed(env); }
        if (!bad) uiPlayers[kind] = env->NewGlobalRef(made);
        else Step("menu sound could not load");
        env->DeleteLocalRef(path);
        env->DeleteLocalRef(made);
        env->DeleteLocalRef(c);
        if (bad) return;
    }
    jclass c = env->GetObjectClass(uiPlayers[kind]);
    env->CallVoidMethod(uiPlayers[kind], env->GetMethodID(c, "seekTo", "(I)V"), 0);
    env->DeleteLocalRef(c);
    Failed(env);
    CallPlayer(env, uiPlayers[kind], "start");
}

// ---------- menu ----------
// The game's text renderer shows solid blocks, so labels are drawn from our own 5x7 font.
static const std::pair<char, const char*> Glyphs[] = {
    {'A', "011101000110001111111000110001100010000000000"},
    {'B', "111101000110001111101000110001111100000000000"},
    {'C', "011111000010000100001000010000011110000000000"},
    {'D', "111101000110001100011000110001111100000000000"},
    {'E', "111111000010000111101000010000111110000000000"},
    {'F', "111111000010000111101000010000100000000000000"},
    {'G', "011111000010000101111000110001011110000000000"},
    {'H', "100011000110001111111000110001100010000000000"},
    {'I', "111110010000100001000010000100111110000000000"},
    {'J', "001110001000010000100001010010011000000000000"},
    {'K', "100011001010100110001010010010100010000000000"},
    {'L', "100001000010000100001000010000111110000000000"},
    {'M', "100011101110101101011000110001100010000000000"},
    {'N', "100011100110101100111000110001100010000000000"},
    {'O', "011101000110001100011000110001011100000000000"},
    {'P', "111101000110001111101000010000100000000000000"},
    {'Q', "011101000110001100011010110010011010000000000"},
    {'R', "111101000110001111101010010010100010000000000"},
    {'S', "011111000010000011100000100001111100000000000"},
    {'T', "111110010000100001000010000100001000000000000"},
    {'U', "100011000110001100011000110001011100000000000"},
    {'V', "100011000110001100011000101010001000000000000"},
    {'W', "100011000110001101011010111011100010000000000"},
    {'X', "100011000101010001000101010001100010000000000"},
    {'Y', "100011000101010001000010000100001000000000000"},
    {'Z', "111110000100010001000100010000111110000000000"},
    {'0', "011101000110011101011100110001011100000000000"},
    {'1', "001000110000100001000010000100011100000000000"},
    {'2', "011101000100001000100010001000111110000000000"},
    {'3', "111100000100001011100000100001111100000000000"},
    {'4', "000100011001010100101111100010000100000000000"},
    {'5', "111111000011110000010000110001011100000000000"},
    {'6', "001100100010000111101000110001011100000000000"},
    {'7', "111110000100010001000100001000010000000000000"},
    {'8', "011101000110001011101000110001011100000000000"},
    {'9', "011101000110001011110000100010011000000000000"},
    {':', "000000010000100000000010000100000000000000000"},
    {'>', "010000010000010000010001000100010000000000000"},
    {'.', "000000000000000000000000001100011000000000000"},
    {'<', "000100010001000100000100000100000100000000000"},
    {'*', "000000010010101011101010100100000000000000000"},
    {'a', "000000000001110000010111110001011110000000000"},
    {'c', "000000000001110100001000010001011100000000000"},
    {'e', "000000000001110100011111110000011100000000000"},
    {'m', "000000000011010101011010110101101010000000000"},
    {'n', "000000000010110110011000110001100010000000000"},
    {'o', "000000000001110100011000110001011100000000000"},
    {'r', "000000000010110110011000010000100000000000000"},
    {'s', "000000000001111100000111000001111100000000000"},
    {'u', "000000000010001100011000110011011010000000000"},
    {'v', "000000000010001100011000101010001000000000000"},
    {'w', "000000000010001100011010110101010100000000000"},
    {'x', "000000000010001010100010001010100010000000000"},
    {'z', "000000000011111000100010001000111110000000000"},
    {'b', "100001000010110110011000110001111100000000000"},
    {'d', "000010000101101100111000110001011110000000000"},
    {'f', "001100100101000111000100001000010000000000000"},
    {'h', "100001000010110110011000110001100010000000000"},
    {'i', "001000000001100001000010000100011100000000000"},
    {'k', "100001000010010101001100010100100100000000000"},
    {'l', "011000010000100001000010000100011100000000000"},
    {'t', "010000100011100010000100001001001100000000000"},
    {'g', "000000000001111100011000110001011110000101110"},
    {'j', "000100000000110000100001000010000101001001100"},
    {'p', "000000000011110100011000110001111101000010000"},
    {'q', "000000000001111100011000110001011110000100001"},
    {'y', "000000000010001100011000110001011110000101110"},
};
static const char* Glyph(char c) {
    for (auto& g : Glyphs) if (g.first == c) return g.second;
    return nullptr;
}
// Joker font: Liberation Sans Bold Italic (SIL Open Font License), one hex digit of opacity per pixel.
constexpr int SmoothH = 23, SmoothCap = 15;
struct SmoothGlyph { int w; const char* a; };
static const SmoothGlyph Smooth[] = { // characters 32..126
    {7, "00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {8, "000000000004ffc00007ff90000aff50000cff20000ffd00002ff900005ff600007ff20000afe00000dfa00000000000000000000aff60000dff30001fff100000000000000000000000000000000000000000000000000000000000"},
    {11, "00000000000000efe06ff8002ffa08ff4004ff60afe0006ff20dfa0008fd00ff600000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "000000000000000006f3007f300000af000af000000dc000dc000001f9002f8000bffffffffff3079cf999df992000be000bd000000eb000ea000003f7003f70004ffffffffffa039df999df996000cd000dd000000fa001fa000003f7004f7000006f4007f400000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "0000000a8000000018cefeb600004efffffffa001eff87e5eff305ff907b07b8206ff70a80000004ffe7d50000000bffffd820000019ffffff60000001aeefff3000000991bff8001200c605ff90dfd00f308ff60cffa6f59ffe103efffffffe40003adffeb710000000b700000000000e4000000000000000000000000000000000000000000000000000000000000000000000000"},
    {21, "0000000000000000000000004cfe91000009f80000004ffbdfa00006fb0000000df703ff1003fd10000004ff102ff201df300000008fb004ff10bf600000000bf9007fd08f96dfd70000cf800bf94fc8feaef7000af904ff5ee4ff407fc0004ffcff8cf47fc006fe00006dfc59f80bf8007fd000000006fb00ef500afa00000003fd100ff400ef50000001df3000df608fd0000000bf600008fecff40000008f90000008deb30000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {17, "000000000000000000000004befd800000000006ffedff9000000001efa009fd000000003ff4009fc000000003ff418ff5000000001ffcefe60000000017fffe82000000006effff2001c710008ffd7ff7009fe1002ffc10cfe15ff50006ff5004ffbefa00007ff5000afffc100004ffd314bfffc642000bfffffffdffff400007ceeda318dfd10000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {6, "000000003ffa005ff6007ff200afd000cf90000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {8, "000003ef00002efe0001dff40009ff80003ffe1000aff70001ffe10006ffa0000aff60000dff20001fff00002ffd00003ffc00003ffc00002ffc00001ffd00000eff10000bff300007ff700003ffb00000cff2000000000000000000"},
    {8, "00bff200005ff900001ffe00000bff300009ff600006ff800005ff900005ffa00005ffa00006ff900008ff70000bff50000eff10004ffc00009ff70001eff10008ff90002ffe1000cff50000ff800000f90000000000000000000000"},
    {10, "00000000000000ef50000100df401009d7cf7be00dfffffff4003bffe510005ffcf90002ff72ff70004b00880000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {14, "000000000000000000000000000000000000000000000006ff100000000006ff100000000006ff100000000006ff1000000affffffffff600affffffffff60046669ff766620000006ff100000000006ff100000000006ff10000000000266000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {7, "00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000eff2003ffe0006ffa00005f60001cd0000af400000000000000000000000000000000"},
    {8, "0000000000000000000000000000000000000000000000000000000000000000000000000fffff903fffff60399999200000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {7, "00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000eff2003ffe0006ffb0000000000000000000000000000000000000000000000000000"},
    {7, "00000bf00002ff00008ff0000dfa0004ff4000afd0001ff80007ff2000dfb0004ff5000afe0001ff80007ff2000cfb0000ff60000fe100000000000000000000000000000000000000000000000000000"},
    {13, "0000000000000000018deeb3000003efffffe30001dff96cffa0008ff7002ffe001efe0000eff005ffa0000ffe009ff60002ffd00cff30005ffa00eff10008ff701ffe0000cff301ffd0002ffc000ffe100aff5000bffb6bffb00004ffffffc1000004befc7100000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "00000000000000000019ffe00000007efffb000001dffeff8000005fd4aff5000006600dff2000000001ffe0000000004ffc0000000007ff9000000000aff6000000000dff3000000001ffe0000000004ffc000002777affc777006fffffffffd008fffffffffa000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "000000000000000005bdfeb400001bfffffff50008ffe87cffd000dff3003fff0000140003ffd000000000bff8000000009ffd10000002cffd20000006eff91000001affe50000001cffb10000001cff9000000009ffe777777500ffffffffff800ffffffffff5000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "000000000000000006bdfda300001bfffffff40009ffe87cffc001eff2002ffe0000240003ffd000000014dff7000002ffffe70000005fffb30000000378eff50000000003ffd0001310001fff00bff70005ffe007fff979eff7000cfffffffa000006cefeb500000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "000000000000000000009fffa00000006ffff70000003efdff4000001dfbbff100000afe2ffd000007ff43ffb00003ff706ff80001dfa008ff5000bfd100bff2008ff3000efe000fffffffffffb0fffffffffff80444444aff7420000000bff2000000000efe00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "0000000000000000bffffffff6000effffffff3004ffc7777771008ff6000000000cff2000000001ffd8dfd700004ffffffff80008fff97cfff2004663000dff5000000000aff6000110000cff408ef80004ffe105fff979fff8000afffffff9000006cefda400000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "0000000000000000006ceed8100001cffffffd0000cffa77ba92007ff4000000001efb5cee910005ffcfffffb0009fff848fff400cff8000bff700dff20008ff800eff00008ff700eff1000bff400cff5003ffd0007ffe77dff50000cffffff70000018dfda400000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "000000000000001fffffffffff04ffffffffffc037777777cff7000000005ffa000000004ffc100000002efe200000001cff400000000aff7000000006ffc000000001eff3000000008ffa000000001eff3000000006ffc000000000bff8000000000fff300000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "000000000000000006befdb400001cfffffff70009ffd427fff100cff4000eff200cff2000fff0007ffa119ff80000afffffd700005afffff910009ff943affb005ffb0000eff20aff70000dff30aff80003fff106ffe625dffa000cfffffffc100007cefeb600000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "000000000000000004adfd91000008ffffffd10006ffe86cffa000eff4002ffe004ffc0000dff206ffa0000eff105ffc0005fff002fff947effd0009fffffdffa00008dfd78ff5000000000dfe1015750008ff7003fff86affc1000affffffc2000006ceec7100000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {8, "00000000000000000000000000000000000eff20003ffe00006ffb0000000000000000000000000000000000000000000000000008ff80000bff50000eff200000000000000000000000000000000000000000000000000000000000"},
    {8, "00000000000000000000000000000000000eff20003ffe00006ffb0000000000000000000000000000000000000000000000000008ff80000bff50000eff100000dc000006f500004fa0000000000000000000000000000000000000"},
    {14, "00000000000000000000000000000000000000000000000000004a50000000028dff50000005bffffc300039efffe9300009ffffc61000000afe93000000000afe930000000009ffffc61000000038efffe93000000005bffffc30000000028dff5000000000004a500000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {14, "00000000000000000000000000000000000000000000000000000000000000000000000affffffffff500affffffffff500466666666662000000000000000046666666666200affffffffff500affffffffff500000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {14, "000000000000000000000000000000000000000000098200000000000affc61000000006efffe93000000005bffffd71000000028dffff40000000005bff50000000004aff500000027dffff400005bffffc710006dfffe93000000affc610000000098200000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {14, "00000000000000000039deec92000007fffffffe40005fffa78dffc000bff40002ffe00000200004ffc0000000004dff5000000019ffe600000004effa200000002efe40000000008ff500000000000000000000000000000000000003ffd00000000006ffb00000000009ff8000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {22, "000000016bdeedb61000000000008efda88adfe6000000001cfb30000004df80000001cf60000000001bf5000009f60018dfc46f41ed00003fb002df98cfcf109f3000af300ce3000cfc004f6000ec005f800007f9002f8003f900af200007f6002f7005f600dd00000af2004f6006f600fc00001fe0008f2005f700ed00007fc000dc0003f900bf3003edb009f50000ee004fe9af89f9cf8000008f6006dfc603cec50000001de300000000001000000003ef710000015bd0000000002cffb999cffe7000000000005adffec9400000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {17, "0000000000000000000000004fffc000000000000cffff000000000006ffdff20000000001efd7ff50000000008ff65ff8000000002ffd03ffa00000000aff601ffd00000003ffd000eff0000000cff5000bff3000005ffffffffff500000dffffffffff800007ffc666669ffa0001eff3000004ffd0009ff90000001fff100ffe10000000eff30000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {17, "00000000000000000000cffffffed93000000effffffffff600002fff55567dffe00005ffc000003fff10008ff9000003ffd0000bff600013cff60000efffffffffc500002fffffffffe9200005ffd55557bffe10008ff9000000bff8000bff60000008ffa000eff3000001cff8002fff655568dfff3005ffffffffffff60008ffffffffec82000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {17, "000000000000000000000016bdffda300000004effffffff8000007fffea89dfff70004fff9100009ffe000dff90000000a73005ffe1000000000000aff90000000000000cff60000000000000eff50000000000000dff60000000000000bffa0000002d710006fff400003dff70001dfffb88cfffb000002cffffffff9000000006bdfec830000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {17, "00000000000000000000cffffedb610000000effffffffd3000002fff777aeffe200005ffc00002cffa00008ff9000002fff1000bff6000000cff3000eff3000000bff4002fff1000000cff3005ffc0000000eff1008ff90000005ffc000bff6000001dff5000eff400003dffb0002fff7778cfffc10005ffffffffff9100008ffffffec8300000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {16, "0000000000000000000cfffffffffff2000effffffffffe0003fff7777777750006ffc0000000000009ff9000000000000bff6000000000000effffffffff40002fffffffffff10005ffd7777777600008ff9000000000000bff6000000000000eff3000000000002fff7777777771005ffffffffffff0008fffffffffffc0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {14, "00000000000000000cfffffffffc000efffffffff9003fff77777773006ffb00000000009ff70000000000bff40000000000efffffffff3002ffffffffff0005ffc77777760008ff70000000000bff40000000000eff20000000002ffe00000000005ffc00000000008ff9000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {18, "0000000000000000000000016adffda5000000004effffffffb1000007ffffa89cfffb00004fff9100006fff4001eff900000008730006ffe10000000000000aff900000000000000dff600008ffffff100eff50000bfffffd000dff500003446ffb000bffa00000007ff80006fff5000001bff50000cfffc879bffff200001cfffffffffd400000005adffec9400000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {17, "00000000000000000000cff6000000dff2000eff3000001ffe0003fff0000004ffc0006ffc0000007ff90009ff9000000aff6000bff6000000dff3000effffffffffff0002ffffffffffffc0005ffe999999cff90008ffa000000aff6000bff7000000dff3000eff4000001fff0002fff1000004ffc0005ffd0000007ff90008ffa000000aff600000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {7, "0000000000cff6000eff3003fff0006ffc0009ff9000bff6000eff3002fff0005ffc0008ff9000bff6000eff3002fff1005ffd0008ffa0000000000000000000000000000000000000000000000000000"},
    {13, "0000000000000000000afffff8000000dfffff5000000778fff2000000003ffe0000000006ffb0000000009ff8000000000cff5000000001fff1000000004ffe0000000007ffb0048c4000aff7008ffa001eff3003fffb8dffc00008ffffffe3000005cefd9200000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {17, "00000000000000000000cff6000005fff9000eff300007fff60003fff00009ffe400006ffc001bffc2000009ff902dffa1000000bff63eff800000000eff8eff7000000002fffffffb000000005fffe6eff500000008ffb106ffd1000000bff6000cff8000000eff30004fff200002fff10000bffb00005ffc000002fff40008ff90000009ffd00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {14, "00000000000000000cff60000000000eff30000000003fff00000000006ffc00000000009ff90000000000bff60000000000eff30000000002fff00000000005ffc00000000008ff90000000000bff60000000000eff40000000002fff77777777105ffffffffffe008ffffffffffc0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {19, "0000000000000000000000cfff9000000cfff9000efffb000004ffff6002ffefd00000cfeff3005ffbff00005fecff1008ff7ff1000cf8efc000bff3ff3005fe4ffa000efd1ff500cf86ff7002ffa0ef605fe19ff4005ff70cf80df80cff1008ff40af95fe10efd000bff109fbcf703ffa000efd007fffe105ff7002ffa005fff7008ff4005ff7003ffe100bff1008ff5002ff7000efd0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {17, "00000000000000000000cfff400000aff2000efff900000dfe0002ffffe00001ffc0005ffbff40004ff90008ff4ef90007ff6000bff1afe000aff3000efd05ff400dff0002ffa01ef901ffc0005ff700afe04ff90008ff4005ff47ff6000bff1001ef99ff3000efd0000afecff0002ffa00005ffffc0005ff700001efff90008ff500000afff600000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {18, "0000000000000000000000016bdfeda4000000004effffffffa1000006fffea89dfffa00003fff9100008fff4000dff90000000dff9005ffe100000009ffb009ffa000000008ffb00cff600000000aff900eff500000000dff600dff600000003fff200bffa0000000cffa0006fff500002bffe10000cfffb98bfffe4000002cffffffffc2000000005adffda5000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {16, "0000000000000000000cffffffda4000000efffffffff800003fff7778cfff40006ffc00000cff90009ff9000008ffa000bff600000bff8000eff200028fff3002fffffffffff90005fffffffffe600008ffb777664000000bff6000000000000eff3000000000002fff0000000000005ffc0000000000008ffa0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {18, "0000000000000000000000016bdfeda4000000005effffffffa1000006fffea89dfffa00004fff9100008fff4000dff90000000dff8004ffe10000000affb009ffa000000008ffb00cff600000000aff900dff500000000dff600dff600000003fff200bff90000000bffb0007fff300001afff20001dfffa779efff5000002dffffffffd4000000017cffffb61000000000009ffa000000000000005fff744100000000000cfffff10000000000017ceea00000000000000000000000000000000000000000000000000000000000"},
    {17, "00000000000000000000cfffffffea5000000effffffffff900002fff77778cfff40005ffc000000cff90008ff90000008ffb000bff6000000bff9000eff4000028fff3002ffffffffffff60005fffffffffe9300008ffc777bffa000000bff70003fff300000eff40000bffa00002fff100004fff20005ffd000000cff90008ffa0000006fff20000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {16, "0000000000000000000039cefec820000007ffffffffe500005fff9547dffe2000aff900001eeb3000aff90000010000007fffa400000000000bffffea50000000007dfffffd300000000037cfffd1000000000004eff5000353000000bff7009ffc000001dff5004fffd7679effd10008fffffffffd3000004adefeda6000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {14, "0000000000000001ffffffffffff04ffffffffffff037777cffb7777000000bff60000000000eff30000000002fff00000000005ffc00000000008ff90000000000bff60000000000eff30000000002fff10000000005ffc00000000008ff90000000000bff70000000000eff400000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {17, "00000000000000000000fff3000000eff4003fff0000002fff1006ffc0000005ffd0009ff90000008ffa000cff6000000bff7000eff3000000eff4002fff1000002fff1005ffc0000005ffd0008ffa0000008ffa000aff8000000bff6000aff8000002fff20008ffd10001bffb00003fffe989effe3000006ffffffffe4000000039defeb710000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {16, "000000000000000001fff30000005ffd00eff4000000dff600bff6000006ffc0009ff800000dff40006ffa00006ffb00004ffc0001eff300002ffe0007ff9000000eff101efe2000000cff307ff800000009ff51efe100000007ff68ff6000000004ff9efd0000000002ffeff40000000000efffb00000000000cfff300000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {22, "000000000000000000000005ffa00000dffb00001eff04ffa00005fffc00006ffa04ffb0000bfffc0000cff303ffc0003ffdfd0004ffb002ffc0009fd9fd000aff4001ffd001ef79fe001ffc0000ffe007fe19fe007ff50000efe00df908ff00dfd00000dff05ff308ff05ff700000cff0bfb007ff1bfe100000bff3ff5007ff3ff8000000affafd0006ffaff20000009ffff70006ffff900000008fffe10005ffff300000007fff900004fffb0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {16, "0000000000000000006ffd000002eff5000dff60001cff600006ffd000bff8000000dff509ffa00000005ffd7ffb000000000dffffc10000000005fffd100000000005fff800000000003efffe1000000002efecff700000002dff43ffe1000001cff600bff700000bff80004ffe1000affa00000bff8000ffb0000004ffe1000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {16, "000000000000000000eff30000008ffd007ff9000005ffe2001eff10002eff400009ff7001dff6000002ffe00aff90000000aff57ffb000000003ffdffd1000000000cfffe200000000005fff4000000000005ffd0000000000007ffa000000000000aff7000000000000dff4000000000001fff1000000000004ffd000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {14, "00000000000000000dffffffffff001ffffffffffd001777777afff6000000003eff7000000002eff7000000002eff8000000002dff8000000002dff8000000002dff9000000001dff9000000001cffa000000001cffa000000000cffe8777777700fffffffffffe00fffffffffffb0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {8, "000bffff000dffff001ffc11004ff900007ff60000aff30000dff00001ffc00003ffa00006ff700009ff40000cff10000efd00002ffb00005ff800008ff50000bff20000efe00000ffc11000fffff800fffff5000000000000000000"},
    {7, "0bfc0000afe00008ff10006ff30004ff50002ff60001ff80000efa0000cfc0000afe00008ff10007ff20005ff40003ff60001ff80000efa00000000000000000000000000000000000000000000000000"},
    {8, "00fffffc03fffffa00116ff700009ff40000cff10000efd00002ffa00005ff700008ff50000bff20000efe00001ffb00004ff800007ff50000aff30000dff00001ffc00003ff900017ff6000ffff3000ffff10000000000000000000"},
    {14, "0000000000000000002fffc0000000008feff300000000ef7cf900000005fe15ff1000000cf900ef7000003ff3008fd000009fc0002ff50001ff60000bfb0007fe100004ff200df8000000df90000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000ddddddddddd500000000000000000000000000000000000000000000000000000"},
    {8, "000aff5000008fe3000004ed0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "00000000000000000000000000000000000000000000000000000004adefd8100007fffffffa0000bdd302eff1000000000cff2000000000eff10017bdeffffd002dffebacff9009ff90009ff600dff4001eff300cffa24ceff2006fffffa9ffe7007dfd703cfe600000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {14, "0008ff70000000000bff40000000000eff10000000002ffd00000000005ffa2aefc400008ffaefffff2000bfff733dff9000eff70007ffb002ffe00006ffb005ffa00007ffa007ff70000aff800aff60000eff400dff80005ffe001fffe525dff7004ffacfffffb0008ff62aeec7000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "000000000000000000000000000000000000000000000000000000016cefd9100002dffffffd1000cffa32cff8006ffd0004ffb00cff7000010002fff2000000003ffe0000000005ffd0000310003ffe1003ffc000eff924dff70005fffffffa000003aefdb500000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {14, "00000000004ffb00000000007ff80000000000aff50000000000dff20003aeec51ffe0003efffff8ffc001eff922afff9007ffc0001fff600cff50000fff301fff10001fff104ffd00003ffd005ffd00008ffa005ffe0001eff7002fff824cfff4000afffffaeff200019efc61fff00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "000000000000000000000000000000000000000000000000000000017ceec6000003dffffff90001dff701bff3008ffb0004ff800dff50002ff902ffffffffff904ffffffffff705ffc0000000003ffd0002b61000dff713cff60004fffffffa000003aefeb600000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {8, "00003adf0002efff0008ff91000dff300bffffff0effffff017ff911009ff60000cff30000fff00003ffd00005ffa00008ff70000bff40000eff10002ffd000000000000000000000000000000000000000000000000000000000000"},
    {14, "000000000000000000000000000000000000000000000000000000000003adec50efe0004ffffff7ffb001eff822bfff8007ffb0001fff500cff50000eff301fff20000fff003ffe00003ffc004ffd00008ff9003ffe0002eff6001fffa46dfff40008fffff8eff100008dfc62ffd00000000005ffa0001350000aff6000dff8117ffd00006fffffffe3000005bdfec82000000000000000000000000000000000"},
    {14, "000aff50000000000dff20000000001ffe00000000003ffb00000000006ff82aeec400009ff8efffff2000cfffb56eff6000fff90009ff7003ffe0000aff5006ffa0000cff3009ff70000fff000bff40003ffc000eff10006ff9002ffd00009ff6005ffa0000cff3008ff80000fff00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {7, "000aff6000cff300033300000000007ff8000aff6000dff3001fff0003ffc0006ff90009ff6000cff4000eff1002ffd0005ffa0008ff70000000000000000000000000000000000000000000000000000"},
    {7, "0009ff6000cff300033300000000007ff8000aff6000dff3000fff0003ffc0006ff90009ff7000bff4000eff1002ffd0005ffa0007ff8000aff5000eff2000ffd0000ff50000c50000000000000000000"},
    {13, "0009ff6000000000cff3000000000fff0000000003ffc0000000006ff9001cff9009ff601cff8000cff31cff70000ffe1cff600003ffdcff5000006ffffff6000008fffbffc00000bff50cff30000eff107ff90002ffd002ffe1005ffa000bff6008ff70005ffc000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {7, "0009ff6000cff3000fff0003ffc0006ff90009ff6000cff3000fff1003ffd0006ffa0008ff7000bff4000eff1002ffd0005ffa0008ff70000000000000000000000000000000000000000000000000000"},
    {21, "000000000000000000000000000000000000000000000000000000000000000000000000000000000000007ff74ced8005ced600000aff8fffff66fffff40000dffe84bffde75dff80001fff7004fff4007ff90003ffe0005ffb0008ff70006ffa0008ff7000bff50009ff7000bff4000eff2000cff4000eff1001ffe0000eff1002ffe0004ffb0002ffd0004ffb0007ff80005ffa0007ff8000aff50008ff8000aff5000dff2000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {14, "00000000000000000000000000000000000000000000000000000000008ff64beec40000aff9ffffff2000dfffb56eff6001fff90009ff7003ffe0000aff5006ffa0000cff3009ff70000fff000cff40003ffc000eff10006ff9002ffd00009ff6005ffa0000cff3008ff80000fff00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {14, "0000000000000000000000000000000000000000000000000000000000004adfeb6000001bfffffffa0000cffa326fff5007ffc00009ff900dff500007ffb02fff100008ff904ffd00000aff705ffd00000eff303fff10006ffc000dffb226efe20003effffffd30000029dfec71000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {14, "00000000000000000000000000000000000000000000000000000000008ff73befb30000aff9fffffe2000cfff724eff8000fff60009ffa003ffd00007ffa006ff900008ff9008ff60000bff600bff50000eff300eff70006ffd002fffe525eff6004ffadfffffa0007ff72aeec60000aff50000000000dff20000000000ffe00000000000ffc00000000000ff9000000000000000000000000000000000000000"},
    {14, "000000000000000000000000000000000000000000000000000000000003aefc50efe0003efffff7ffb001dffa32afff8006ffc0001fff500cff50000fff201fff10001ffe003ffe00003ffc005ffd00007ff9004ffe0001eff6002fff824cfff3000afffffaeff100019efd73ffd00000000006ffa00000000008ff70000000000bff50000000000eff20000000001ffe00000000000000000000000000000000"},
    {10, "0000000000000000000000000000000000000000008ff63ce600aff6eff400dffdd99101fffa100003fff1000006ffb0000009ff7000000cff4000000eff1000002ffd0000005ffa0000008ff70000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "00000000000000000000000000000000000000000000000000000005beffd8100009fffffffc0003ffc202bff4005ff80002531003fffa520000000afffffc40000006cfffff3000000015bff90025700002ffb007ff92029ff8001cfffffffd100017cefec710000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {8, "000000000000bf500003ff20000aff000cffffff0efffffc019ff71000bff30000eff10002ffd00005ffa00008ff70000aff50000bff821008ffff3001aefd1000000000000000000000000000000000000000000000000000000000"},
    {14, "00000000000000000000000000000000000000000000000000000000009ff60001ffe000cff30004ffb000fff00007ff8003ffc0000aff6006ff90000dff3009ff60001fff000bff30004ffc000eff10008ff9001fff0003fff6000fff958efff3000bfffff9dff10001aeec60ffe00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "00000000000000000000000000000000000000000000000000000bff500004ffe09ff70000bff606ff80004ffd004ffa000bff5002ffc004ffc0000efe00bff30000cff04ffa00000aff2bff2000007ff5ff90000005ffdfe10000002ffff800000000fffe1000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {18, "0000000000000000000000000000000000000000000000000000000000000000000000000efd0003fff4000cff0dfd000afff5003ff90cfd002ffdf6009ff30bfd009fbbf701efb00afe01ef5af806ff4009fe07fd0af90cfd0008fe0ef709fa3ff60007ff5fe108fa9fe10006ffbf8007fcef800005ffff2006ffff100004fffa0005fff9000003fff30004fff30000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "000000000000000000000000000000000000000000000000000004ffd0000bff800bff5009ffa0003ffc06ffb00000aff8ffc1000003ffffd10000000affe200000003efff20000002efeffa000001dfe3dff20000bff506ffa000aff8000eff300ffa00007ffa000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "0000000000000000000000000000000000000000000000000000079930000299909ff70000aff806ff90003ffd103ffc000aff5000efe003ffc0000cff10bff300009ff33ffa000006ff5afe2000002ff9ff70000000efffd00000000cfff5000000009ffb000000001eff300000000bff80000000adffc00000000fffb100000000884000000000000000000000000000000000000"},
    {12, "000000000000000000000000000000000000000000000000008fffffffb000bfffffff800023338ffe30000004fff40000002eff60000001dff80000000cffa0000000affc10000008ffd10000006fff63333200cffffffff600fffffffff300000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {10, "000003beff00002efffc00008ffa200000cff1000000ffc0000003ff90000006ff6000000cff3000029ffb00007ffe910000affe50000017fff1000000cff3000000cff1000000efd0000002ffa0000005ff70000007ff60000008ffa1000005ffff6000008eff400000000000000000000000"},
    {7, "00efd0000efd0000efd0000efd0000efd0000efd0000efd0000efd0000efd0000efd0000efd0000efd0000efd0000efd0000efd0000efd0000efd0000efd0000efd0000efd0000efd0000000000000000"},
    {10, "00cfeb300000efffc0000014fff0000000efd0000002ffa0000005ff70000008ff4000000aff3000000affa2000002cfff200003bffe00002efe6200009ff5000000dfe0000001ffb0000003ff80000006ff6000000aff3000005ffd000000fff6000000fd6000000000000000000000000000"},
    {14, "0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000005beeda62027600bffffffffff60098547aefffd3000000000232000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
};
// Verity font: Poppins-Bold (SIL Open Font License), same format as the Joker font.
constexpr int VerityH = 25, VerityCap = 16;
static const SmoothGlyph VerityGlyphs[] = {
    {6, "000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {10, "00cfff000000cfff000000cfff000000cfff000000cfff000000cfff000000cfff000000cfff000000cfff000000cfff000000cfff000000000000000000000000004dd4000000dffd000000effe0000005ee5000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {10, "0ffd0dff000ffd0dff000ffd0dff000ffd0dff00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {21, "0000000bff8000fff50000000000eff6003fff20000000002fff3005ffe00000006669fff666bffd6660000fffffffffffffffff0000fffffffffffffffff0000fffffffffffffffff0000001fff3005fff00000000004fff1008ffc00000000007ffd000bff9000000fffffffffffffffff0000fffffffffffffffff0000fffffffffffffffff00006669fff666bffd66600000007ffd000bff90000000000affa000dff60000000000dff7001fff4000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {15, "0000003f00000000004adfffc50000009ffffffff800007ffffffffff4000dfff63f8fff9000fffd03f19997000dfff94f000000008ffffff510000001bffffffe910000005bffffffd2000000016fffff9000000003f3fffd000bbbb03f0dffe000cfffa5f3fffc0005ffffffffff600007ffffffffa00000028cefec600000000003f00000000000003f0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {20, "00000000000000000000005ceeb30003fff8000006ffffff400affe100000dff46ffb03fff8000000ffd00ffc0affe1000000dff46ffb3fff800000006ffffff4afff1000000005ceeb33fff9000000000000000afff2000000000000003fff93beeb3000000000afff4effffe200000003fff99ff99ff90000000afff2cff11ffc0000002fff90cff01ffc000000afff209ff77ff9000002fffa003effffe300000afff20003beeb3000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {19, "0000000000000000000000018deeb4000000000002dffffff60000000000afffffffe1000000000efff89fff5000000000effd008884000000000bfff4000000000000003fffe300000000000018ffffe400000000001bfffffff40affe20007fff92dfff9fff70000dffe001bfffffc00000effe1000affff300000dfffd779effff9000007fffffffffffff700000affffffff9dfff6000004adfec9302efff4000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {6, "0ffd000ffd000ffd000ffd00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {11, "0003fffb000000afff5000001effe0000004fff90000008fff5000000bfff2000000dfff0000000effd0000000fffd0000000fffd0000000effd0000000dfff0000000bfff20000009fff50000005fff90000001fffe0000000bfff50000005fffc0000000dfff40000004fffd10000009fffa0000000bfff5000000000000000000000000000000000"},
    {11, "000dfff10000007fff70000001fffc0000000bfff20000008fff50000005fff80000003fffa0000001fffb0000000fffc0000000fffc0000001fffc0000002fffa0000004fff90000008fff6000000bfff3000001fffd0000007fff8000000dfff2000006fffa000001dfff200000afff6000005fff9000000000000000000000000000000000000000"},
    {13, "00004ff20000000562fe07200000cf7ec9fa00002cffffffb1000006effe4000002dffffffb10000cf9ecafa00000582fe09200000004ff2000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {15, "00000000000000000000000000000000000000000000000000fffc00000000000fffc00000000000fffc00000000000fffc00000006666fffd6660000fffffffffff0000fffffffffff0000fffffffffff00000000fffc00000000000fffc00000000000fffc00000000000fffc000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {7, "000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000004fff3006ffd0009ff8000cff3000efd0002ff70005ff200000000000000000000000000000000000000"},
    {14, "00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000066666666660000ffffffffff0000ffffffffff0000ffffffffff0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {7, "000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000004dd4000dffd000effe0005ee50000000000000000000000000000000000000000000000000000000000"},
    {11, "00002fff80000006fff40000009fff1000000cffc0000001fff90000004fff50000008fff2000000bffe0000000effa0000003fff70000006fff3000000afff0000000dffc0000001fff80000005fff50000008fff1000000cffd0000000fffa0000003fff60000007fff3000000affe000000000000000000000000000000000000000000000000000"},
    {15, "00006befea40000000bfffffff9000009fffffffff60002ffff97afffe0007fff7000afff400bfff20004fff800dffe00002fffb00effd00000fffc00fffd00000fffc00effd00000fffc00dffe00002fffa00bfff10004fff8007fff7000afff4002ffff97afffe00009fffffffff600001bfffffff900000006befea50000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {9, "0666665000fffffc000fffffc000fffffc00000fffc00000fffc00000fffc00000fffc00000fffc00000fffc00000fffc00000fffc00000fffc00000fffc00000fffc00000fffc00000fffc00000000000000000000000000000000000000000000000000000000000000000000000000"},
    {14, "0003adfeb50000006fffffff800003fffffffff40009fffc7cfff9000dfff102fffc000cddb001fffc0000000003fffa000000000afff5000000005fffd000000003efff400000003efff600000004efff800000006ffff700000008ffffb66666000fffffffffff000fffffffffff000fffffffffff000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {14, "002afffffc200001dfffffffe20008fffffffff9000dfff915fffe000cddd100dffe0000000001effc000000057cfff50000000cfffe600000000cfffa200000000cffffe20000000017fffa0006665000dffe000effe100effe000bfffc7bfffc0005fffffffff700008fffffffa0000004aefeb600000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {16, "000000000000000000000009ffff00000000004fffff0000000001dfffff000000000affffff000000005ffddfff00000001eff5cfff0000000bffb0cfff0000006fff20cfff000002eff800cfff00000bfff766dfff66000fffffffffffff000fffffffffffff000fffffffffffff0000000000cfff000000000000cfff000000000000cfff000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {15, "00ffffffffffd0000ffffffffffd0000ffffffffffd0000fffd66666650000fffc00000000000fffc03652000000fffdaffffa10000ffffffffffb0000fffffffffff4000ffff911afff900044440002fffc00000000001fffc000efff2004fffa000bfffd78efff70004fffffffffe100007fffffffe400000039defd92000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {15, "0005effffd30000005ffffffff300001effffffffb00005fffb12dfff20009fff3005bbb3000cfff00000000000effd19efc600000fffddfffff80000fffffffffff3000efffe87dfff9000dfff6003fffb000bfff3001fffc0008fff6003fffb0003fffe87dfff70000bffffffffe100002dffffffe400000018ceed920000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "0fffffffffff00fffffffffff00fffffffffff006666667fffc000000006fff600000000cffe100000004fff800000000afff200000002fffb000000008fff500000000effe000000005fff800000000cfff200000003fffb00000000afff400000001fffd000000007fff700000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {15, "0019effffe9100000cffffffffc00006ffffffffff6000bfffa11afffb000cfff1001fffc000afff1001fffa0003fffa11afff300006effffffe5000004dffffffd400003ffffeeffff3000bfff6006fffb000effd0000dffe000efff1001fffe000bfffd77dfffb0004ffffffffff400006ffffffff600000029deed920000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {15, "0008effffd4000000affffffff400005fffffffffd0000bfff912bfff3000effe0002fff7000fffd0001fffa000efff2004fffb000afffd78efffc0005ffffffffffc00009ffffffdffc000006ceeb3bffb00000000000dff90006eee5003fff60004fffe87dfff10000cffffffffa000002dffffffc100000018cefd810000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {7, "000000000000000000000000000004dd4000dffd000effe0005ee5000000000000000000000000000000000000004dd4000dffd000effe0005ee50000000000000000000000000000000000000000000000000000000000"},
    {9, "000000000000000000000000000000000000005de500000dffd00000effe000005ee5000000000000000000000000000000000000000000000000005ffc000007ff700000aff300000cfd000000ff8000003ff3000005fe00000000000000000000000000000000000000000000000000"},
    {13, "000000000000000000000000000000000000000000000000000000000bfffd20000009fffe30000008ffff40000006ffff50000005ffff600000005ffff6000000006ffff5000000008ffff4000000009fffe300000000bfffd20000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {16, "00000000000000000000000000000000000000000000000000000000000000000ffffffffffff0000ffffffffffff0000ffffffffffff0000666666666666000000000000000000000000000000000000ffffffffffff0000ffffffffffff0000ffffffffffff000066666666666600000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "000000000000000000000000000000000000000000000000000003efff8000000004ffff7000000006ffff5000000007ffff4000000009fffe300000009fffe30000007ffff40000006ffff50000004ffff70000003efff800000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "001afffffa10001dfffffffc0007fffffffff600cfff617fffb00cddb001fffc000000002fffb00000014cfff80000fffffffd10000ffffffc200000fffd520000000fffc000000000000000000000000000000000004dd4000000000dffd000000000effe0000000005ee500000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {25, "0000000000000000000000000000000000058bccb950000000000000017effffffffd4000000000003dffffffffffff70000000005ffffa520137dfff400000003fffc200000001affe1000001dffa00355126650cff6000008ffc03cfffd7ffc06ffa00001eff23effffffff902ffc00005ff90cfffffffff600ffd0000aff45fffd318fff401ffc0000cff09fff4001fff103ffa0000efd0bfff1003ffe007ff60000ffd0cfff402dffd00cfe10000efe09ffffdfffff9cff800000dff33ffffffbbfffffa0000009ff903beec601aefc600000003fff50000000000000000000009fff9300003600000000000001cffffedefff0000000000000019fffffffff300000000000000039cefec940000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {17, "00000000000000000000004ffff7000000000009ffffc00000000000efffff30000000004ffffff8000000000affedffd000000000effa7fff300000005fff52fff90000000afff10cffe0000001fffa007fff4000006fff5002fff900000bffffffffffe00001ffffffffffff50006ffffffffffffa000cfff766666effe102fffc0000009fff507fff70000004fffb00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {15, "0000000000000000ffffffffd810000ffffffffffe2000fffffffffffa000fffd666afffe000fffc0000dffe000fffc0004fffa000ffffffffffd2000fffffffffa10000ffffffffffa0000fffd667bfff7000fffc0000effd000fffc0000efff000fffd666bfffd000fffffffffff9000ffffffffffd1000ffffffffd81000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {18, "000000000000000000000005adfec82000000001bffffffff70000001dffffffffff800000bffff978dffff40004fffe30000afffb0009fff60000017777000dfff00000000000000effd00000000000000effd00000000000000dfff00000000000000afff600000177770004fffe30000afffb0000bffff978dffff400002effffffffff80000002cffffffff70000000005adfec8200000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {17, "000000000000000000ffffffed930000000ffffffffff9100000fffffffffffc00000fffd667cffff90000fffc00005ffff1000fffc000009fff7000fffc000003fffa000fffc000001fffc000fffc000001fffc000fffc000003fffa000fffc000008fff7000fffc00005ffff1000fffd667bffff90000fffffffffffc00000ffffffffff9100000ffffffec930000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "00000000000000fffffffff8000fffffffff8000fffffffff8000fffd666663000fffc000000000fffc000000000fffffffff0000fffffffff0000fffffffff0000fffd666660000fffc000000000fffc000000000fffd666663000fffffffff8000fffffffff8000fffffffff80000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "00000000000000ffffffffff000ffffffffff000ffffffffff000fffd666666000fffc000000000fffc000000000ffffffff80000ffffffff80000ffffffff80000fffd666630000fffc000000000fffc000000000fffc000000000fffc000000000fffc000000000fffc0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {18, "000000000000000000000005befec82000000002cffffffff70000002effffffffff800000bfffe977cffff30004fffe200009ddd80009fff50000000000000dfff00066666666000effd000ffffffff000effd000ffffffff000dfff100ffffffff000afff60000009fff0004fffe300004fffa0000bffffa77affff300002effffffffff60000002cfffffffe50000000005befec7100000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {17, "000000000000000000fffc000000fffc000fffc000000fffc000fffc000000fffc000fffc000000fffc000fffc000000fffc000fffc000000fffc000fffffffffffffc000fffffffffffffc000fffffffffffffc000fffd666666fffc000fffc000000fffc000fffc000000fffc000fffc000000fffc000fffc000000fffc000fffc000000fffc000fffc000000fffc000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {7, "00000000fffc000fffc000fffc000fffc000fffc000fffc000fffc000fffc000fffc000fffc000fffc000fffc000fffc000fffc000fffc000fffc0000000000000000000000000000000000000000000000000000000000"},
    {14, "0000000000000000000000fffc0000000000fffc0000000000fffc0000000000fffc0000000000fffc0000000000fffc0000000000fffc0000000000fffc0000000000fffc0000000000fffc0006665000fffc000effe102fffc000bfffb7cfff90005fffffffff300008fffffff80000004aefeb400000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {16, "00000000000000000fffc00006fffe200fffc0002efff4000fffc000cfff70000fffc009fffb00000fffc05fffd100000fffc2efff3000000fffdcfff70000000fffffffb00000000fffffffd10000000fffdbfffa0000000fffc2efff7000000fffc04ffff300000fffc008fffd10000fffc000cfffb0000fffc0002efff7000fffc00005ffff4000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {11, "000000000000fffc0000000fffc0000000fffc0000000fffc0000000fffc0000000fffc0000000fffc0000000fffc0000000fffc0000000fffc0000000fffc0000000fffc0000000fffd6666300ffffffff800ffffffff800ffffffff800000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {21, "0000000000000000000000ffffb00000000dfffc000fffff20000004ffffc000fffff8000000affffc000fffffe000001fffffc000ffffff500007fffffc000ffffffb0000dfffffc000fffefff2004ffefffc000fffcbff800aff9fffc000fffc6ffe01eff3fffc000fffc1eff56ffd0fffc000fffc0affbcff70fffc000fffc04ffffff20fffc000fffc00effffb00fffc000fffc008ffff600fffc000fffc003fffe100fffc000fffc000cffa000fffc00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {18, "0000000000000000000ffff200000fffc0000ffffb00000fffc0000fffff60000fffc0000fffffe1000fffc0000ffffff9000fffc0000fffffff400fffc0000fffddffd00fffc0000fffc5fff70fffc0000fffc0afff2fffc0000fffc02effbfffc0000fffc007ffffffc0000fffc000cfffffc0000fffc0003fffffc0000fffc00009ffffc0000fffc00001dfffc0000fffc000005fffc000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {18, "0000000000000000000000039dfed930000000019ffffffff80000001cffffffffffa00000affffa77bffff70004fffe300005ffff2009fff60000009fff700dfff10000003fffa00fffd00000001fffc00fffd00000001fffc00dfff10000003fffa009fff60000009fff7004fffe300005ffff2000affffa77bffff700001cffffffffffa0000001affffffff800000000049dffd9300000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {15, "0000000000000000ffffffed9300000ffffffffff50000fffffffffff2000fffd667dfff8000fffc0003fffb000fffc0001fffc000fffc0019fffa000fffffffffff5000ffffffffffa0000ffffffffe800000fffd66641000000fffc00000000000fffc00000000000fffc00000000000fffc00000000000fffc0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {18, "0000000000000000000000039dfed930000000019ffffffff80000001cffffffffffa00000affffa77bffff70004fffe300005ffff2009fff60000009fff700dfff10000003fffa00fffd00000001fffc00fffd00000001fffc00dfff10000003fffa009fff60000009fff6004fffe300005ffff1000affffa77bffff700001cffffffffffb0000001affffffffe1000000004adfeefffa00000000000001cfff800000000000002efff50000000000000488870000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {15, "0000000000000000fffffffda400000ffffffffff80000fffffffffff5000fffd667cfffb000fffc0001effe000fffc0000dffe000fffc0005fffb000ffffdddffff5000ffffffffff80000ffffffffd400000fffc1effe100000fffc07fff900000fffc01efff20000fffc007fffb0000fffc000dfff4000fffc0006fffc00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {15, "0000000000000000006befeb50000001bfffffff9000008fffffffff60000dfffa7bfffc0000fffd000deed0000dfff300000000007ffffa40000000009fffffe92000000039efffff700000000049ffff500011110004fffb000effe1001fffc000bfffd77dfffa0004ffffffffff300006ffffffff600000029deed930000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {14, "000000000000000ffffffffffff00ffffffffffff00ffffffffffff006666fffd6666000000fffc0000000000fffc0000000000fffc0000000000fffc0000000000fffc0000000000fffc0000000000fffc0000000000fffc0000000000fffc0000000000fffc0000000000fffc0000000000fffc000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {17, "000000000000000000fffc00000cfff0000fffc00000cfff0000fffc00000cfff0000fffc00000cfff0000fffc00000cfff0000fffc00000cfff0000fffc00000cfff0000fffc00000cfff0000fffc00000cfff0000fffd00000dfff0000dffe00000effd0000bfff50006fffb00006ffff979ffff500000cfffffffffb0000002cfffffffb1000000006befda50000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {17, "000000000000000009fff50000004fffa04fffa0000009fff500effe100000effe1009fff500004fffa0004fff900008fff50000effe0000dffe000009fff4003fffa000004fff9008fff4000000dffd00dffe00000008fff32fff900000003fff87fff400000000dffdcffe0000000008ffffff90000000003ffffff40000000000dffffd000000000008ffff80000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {24, "0000000000000000000000005fffa00009fffc00008fff701fffd0000cffff1000bfff300dfff1001fffff4000effe0009fff4004fffff7002fffb0005fff7008fffffb005fff70002fff900bffeffe007fff30000dffc00eff8fff20affe000009fff03fff1eff60dffb000006fff37ffd0bff91fff7000002fff6bff907ffd4fff3000000dff9eff504fff8ffe0000000affefff201fffeffb00000006fffffd000cfffff700000002fffff90008fffff300000000effff60005ffffe000000000affff20001ffffb00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {17, "000000000000000003ffff300008fffa0008fffd0002fffe20000dfff800afff7000003ffff34fffd00000009fffccfff400000001dffffffa0000000004fffffe10000000000affff700000000000cffff600000000006fffffe1000000001effffffa000000009fff8efff50000003fffd06fffd100000cfff500cfff900007fffb0002ffff4002efff300007fffd000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {16, "0000000000000000ffff200004fffd009fff90000bfff6002ffff1003fffd00009fff8009fff600002fffe11fffd0000009fff68fff60000002fffdeffd000000009ffffff6000000002fffffe00000000009ffff700000000002fffe000000000000fffc000000000000fffc000000000000fffc000000000000fffc000000000000fffc000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {14, "000000000000000fffffffffff000fffffffffff000fffffffffff000666666bfffb000000002effe200000000cfff5000000008fff9000000004fffd100000001dfff300000000afff7000000005fffc000000002effe200000000bfffb666666000fffffffffff000fffffffffff000fffffffffff000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {12, "000fffc00000000fffc00000000fffc00000000fffc00000000fffc00000000fffc00000000fffc00000000fffc00000000fffc00000000fffc00000000fffc00000000fffc00000000fffc00000000fffc00000000fffc00000000fffc00000000fffc00000000fffc00000000fffd66300000ffffff800000ffffff800000ffffff800000000000000000000000000000000000000"},
    {19, "00000bffe0000000000000008fff2000000000000004fff5000000000000001fff9000000000000000cffc0000000000000009fff1000000000000006fff4000000000000002fff7000000000000000effb000000000000000affe0000000000000007fff2000000000000004fff6000000000000000fff9000000000000000cffd0000000000000008fff1000000000000005fff4000000000000001fff8000000000000000dffb000000000000000affe0000000000000006fff3000000000000003fff6000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {12, "00000fffc00000000fffc00000000fffc00000000fffc00000000fffc00000000fffc00000000fffc00000000fffc00000000fffc00000000fffc00000000fffc00000000fffc00000000fffc00000000fffc00000000fffc00000000fffc00000000fffc00000000fffc00000666fffc00000ffffffc00000ffffffc00000ffffffc000000000000000000000000000000000000000"},
    {17, "00000188860000000000007ffff100000000000dffff700000000004fffffd0000000000bffffff5000000002fffaeffb000000009fff39fff30000001effc03fff90000006fff500bffe100000dffe0005fff700004fff80000dffd0000bfff100007fff5002fffa000001fffb00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {18, "00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000666666666666660000ffffffffffffff0000ffffffffffffff0000ffffffffffffff00000000000000000000000000000000000000000000000000000000"},
    {7, "0ffffa003afff000029f00000020000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {16, "000000000000000000000000000000000000000000000000000000000000000000029dfd80cfff00003efffffbdfff0001dfffffffffff0006ffffa7afffff000bfff70007ffff000effe00000ffff000fffd00000dfff000efff00000ffff000bfff70007ffff0006ffffa7afffff0001dfffffffffff00003efffffcdfff0000029dfd80cfff0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {16, "0fffc000000000000fffc000000000000fffc000000000000fffc000000000000fffc07dfd9200000fffdbfffffe30000fffffffffffd1000fffffa7affff6000ffff70007fffb000ffff00000fffe000fffd00000dfff000ffff00000fffd000ffff70007fffb000fffffa7affff6000fffffffffffd1000fffdcfffffe30000fffc18dfd92000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {14, "0000000000000000000000000000000000000000000000000000000000016cefd92000002cffffffe40000cffffffffe2006fffe87dfffa00bfff5002cccb00dffe0000000000fffd0000000000dffe0000000000bfff5002cccb006fffe87dfff9000cffffffffe20002cffffffe40000016cefd920000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {16, "0000000000cfff000000000000cfff000000000000cfff000000000000cfff0000029dfd70cfff00003efffffbdfff0001dfffffffffff0006ffffa7afffff000bfff70007ffff000effe00000ffff000fffd00000dfff000efff00000ffff000bfff70007ffff0006ffffa7afffff0001dfffffffffff00003efffffcdfff0000029dfd81cfff0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {15, "00000000000000000000000000000000000000000000000000000000000000039dfeb600000007fffffffc100005fffffffffb0000dfffa78efff4003fff80003fff9006fffffffffffb007fffffffffffc006fff722222222003fffa00069994000dfffb79ffff20004fffffffff8000006fffffffa000000039dfeb500000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {9, "000bffff0006fffff000bfffc7000cfff1000fffffff00fffffff00fffffff006dfff66000cfff00000cfff00000cfff00000cfff00000cfff00000cfff00000cfff00000cfff00000cfff000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {16, "000000000000000000000000000000000000000000000000000000000000000000029dfd81cfff00003efffffcdfff0001dfffffffffff0006ffffa7afffff000bfff70007ffff000effe00000ffff000fffd00000dfff000efff00000ffff000bfff70007ffff0006ffffa7afffff0001dfffffffffff00003efffffbdfff0000029dfd70dfff000000000000effe0006eee60004fffc0003ffff979efff70000afffffffffd100001bfffffffd300000005adfec71000000000000000000000000000000000000"},
    {16, "0fffc000000000000fffc000000000000fffc000000000000fffc000000000000fffc18dfd8000000fffdcfffffb00000fffffffffff60000ffffe88efffb0000ffff3003fffe0000fffe0000efff0000fffc0000cfff0000fffc0000cfff0000fffc0000cfff0000fffc0000cfff0000fffc0000cfff0000fffc0000cfff0000fffc0000cfff00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {7, "0effd000effd0005ee50000000000cfff000cfff000cfff000cfff000cfff000cfff000cfff000cfff000cfff000cfff000cfff000cfff000cfff0000000000000000000000000000000000000000000000000000000000"},
    {7, "0effe000effe0005ee50000000000cfff000cfff000cfff000cfff000cfff000cfff000cfff000cfff000cfff000cfff000cfff000cfff000cfff000cfff000dfff007fffe00ffffb00ffff400feb400000000000000000"},
    {15, "0fffc00000000000fffc00000000000fffc00000000000fffc00000000000fffc000cfffc000fffc008fffe2000fffc03ffff40000fffc1dfff700000fffc9fffa000000fffffffc1000000fffffff40000000fffefffc1000000fffc8fffa000000fffc0cfff700000fffc03ffff40000fffc007fffe2000fffc000cfffc00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {7, "0fffc000fffc000fffc000fffc000fffc000fffc000fffc000fffc000fffc000fffc000fffc000fffc000fffc000fffc000fffc000fffc000fffc0000000000000000000000000000000000000000000000000000000000"},
    {24, "0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000fffc29eec60019dfd8100000fffedfffffa2dfffffc10000fffffffffffefffffff80000ffffe88effffe87dfffe0000ffff3003ffff5001efff1000fffd0000dfff1000bfff2000fffc0000cfff0000afff3000fffc0000cfff0000afff3000fffc0000cfff0000afff3000fffc0000cfff0000afff3000fffc0000cfff0000afff3000fffc0000cfff0000afff3000fffc0000cfff0000afff300000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {16, "00000000000000000000000000000000000000000000000000000000000000000fffc18dfd7000000fffdcfffffb00000fffffffffff60000ffffe88efffb0000ffff3003fffe0000fffe0000efff0000fffc0000cfff0000fffc0000cfff0000fffc0000cfff0000fffc0000cfff0000fffc0000cfff0000fffc0000cfff0000fffc0000cfff00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {15, "00000000000000000000000000000000000000000000000000000000000000005bdfda40000001bfffffff900000bfffffffff80005ffff97bffff200bfff60009fff800dffe00002fffb00fffd00001fffc00dffe00002fffb00bfff60009fff8005ffff97bffff2000bfffffffff800001bfffffff900000005befda40000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {16, "00000000000000000000000000000000000000000000000000000000000000000fffc08dfd9200000fffdbfffffe30000fffffffffffd1000fffffa7affff6000ffff70007fffb000ffff00000fffe000fffd00000dfff000ffff00000fffd000ffff70007fffb000fffffa7affff6000fffffffffffd1000fffdbfffffe30000fffc07dfd9200000fffc000000000000fffc000000000000fffc000000000000fffc000000000000fffc000000000000fffc0000000000000000000000000000000000000000000"},
    {16, "000000000000000000000000000000000000000000000000000000000000000000017dfe92cfff00002dfffffeefff0000cfffffffffff0005ffffa7afffff000bfff70007ffff000dffe00000efff000fffd00000dfff000dffe00000efff000bfff70007ffff0006ffffa7afffff0000cfffffffffff00002dfffffddfff0000018dfd81cfff000000000000cfff000000000000cfff000000000000cfff000000000000cfff000000000000cfff000000000000cfff0000000000000000000000000000000000"},
    {10, "00000000000000000000000000000000000000000fffc06d700fffc9ff800fffffff800fffffff800ffffb30000ffff100000fffd000000fffc000000fffc000000fffc000000fffc000000fffc000000fffc0000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "00000000000000000000000000000000000000000000000000000029deec6000003effffff90000bffffffff5000efff89fffb000dffe0089980007fffd8300000006dffffd6000000037cfff6003aaa700effd002ffff88fffe000affffffffb0001cffffffe3000006cefd9200000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {10, "000000000000cfff000000cfff000000cfff00000ffffffff00ffffffff00ffffffff006dfff666000cfff000000cfff000000cfff000000cfff000000cfff000000bfff9660008ffffff0001dfffff000018dfff000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {16, "00000000000000000000000000000000000000000000000000000000000000000fffc0000cfff0000fffc0000cfff0000fffc0000cfff0000fffc0000cfff0000fffc0000cfff0000fffc0000cfff0000fffc0000cfff0000fffe0000efff0000efff3003ffff0000bfffe88effff00006fffffffffff00000bfffffcdfff0000007dfd81cfff00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {15, "000000000000000000000000000000000000000000000000000000000000afff500009fff604fffa0000dfff100effe0003fffb0009fff4007fff60004fff800bfff10000effc01fffb000009fff25fff6000004fff6afff1000000effbeffb00000009ffffff600000004ffffff100000000effffb0000000009ffff600000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {20, "00000000000000000000000000000000000000000000000000000000000000000000000000000000cffe0007fffb000affd08fff200afffe000dff904fff500effff301fff501fff802fffff603fff100bffa05ffeffa06ffc0007ffd08ff8ffd09ff90004fff1cff2fff2bff50000eff4ffd0bff5eff10000bffaff908ffaffc000007fffff605fffff8000003fffff201fffff4000000efffe000dffff1000000afffa0009fffc00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {14, "000000000000000000000000000000000000000000000000000000009fffa0009fff601dfff503fffc0004fffe1bfff300009fffcfff8000001dfffffd10000004fffff400000000dfffc000000006fffff40000001efffffd100000afffcfff800004fffa1efff3000dfff205fffd007fff9000bfff800000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {15, "000000000000000000000000000000000000000000000000000000000000cfff500005fffb06fffb0000afff401efff1001fffd0009fff6006fff70003fffb00bfff10000cfff21fffa000006fff77fff4000001effccffd00000009ffffff700000003ffffff100000000cffffa0000000006ffff40000000002fffd00000000007fff60000000000dffe10000000005fff90000000000cfff30000000003fffc00000000009fff600000000000000000000000000000000000000"},
    {12, "0000000000000000000000000000000000000000000000000ffffffffff00ffffffffff00ffffffffff0066666efffc0000009fffd1000006fffe2000004fffe3000003efff4000001dfff6000000cfffc6666600ffffffffff00ffffffffff00ffffffffff0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {12, "000fffd00000000fffd00000000effd00000000effe00000000dffe00000000dfff00000000effe0000003bfffb0000008fffd20000008ffe500000008ffff600000005fffd00000000dfff00000000dfff00000000dffe00000000effd00000000fffd00000000fffd00000000efff96000000bfffff0000003fffff00000003aeff000000000000000000000000000000000000000"},
    {7, "0fffc000fffc000fffc000fffc000fffc000fffc000fffc000fffc000fffc000fffc000fffc000fffc000fffc000fffc000fffc000fffc000fffc000fffc000fffc000fffc0000000000000000000000000000000000000"},
    {12, "0000dfff00000000dfff00000000dffe00000000effd00000000effd00000000fffd00000000effe00000000bfffb30000002dfff800000005eff80000006ffff8000000dfff50000000fffd00000000fffd00000000effd00000000dffe00000000dffe00000000dfff00000068fffe000000fffffb000000fffff3000000ffea300000000000000000000000000000000000000000"},
    {15, "000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000002aee92008ff4002efffff97eff100affffffffffa001ffe79fffffe2004ff80029eea2000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
};
static std::map<std::string, Ref> textures;
static void Keep(Obj* tex) { // HideAndDontSave: survives map changes
    auto flags = FN(void, CORE, "Object", "set_hideFlags", 1);
    if (flags.IsValid()) flags[tex](61);
}
// Tim Font: Liberation Sans Bold (SIL Open Font License), used with permission for Tim's GUI look.
constexpr int TimH = 23, TimCap = 15;
static const SmoothGlyph TimGlyphs[] = {
    {7, "00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {8, "0000000000eff30000dff30000dff20000cff20000cff10000bff10000bff00000aff000009fe000009fe000000000000000000000eff30000eff30000eff30000000000000000000000000000000000000000000000000000000000"},
    {11, "0000000000008ff50efe0007ff40dfd0006ff40cfc0005ff30bfb0004ff20bfb000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "00000000000000000be000ce000000ea000fa000003f7003f7000006f4007f4001ffffffffffd0199ee999fd980001f9001f9000004f6004f5000008f2008f20009ffffffffff5069fd999fd993002f8003f8000005f5006f5000008f2009f200000be000be000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "000006b000000003adffeb500006ffffffff8000eff67c5eff203ffa06b07db402ffb06b0000000effb9b00000005fffffc82000004cffffff700000029eefff50000006b07ffb05ad306b00efd07ff806b01ffd01eff99c5cff8005ffffffffc100039dffeb6000000006b000000000005a00000000000000000000000000000000000000000000000000000000000000000000000"},
    {21, "000000000000000000000019efd7000000bf8000000cfebff700006fc0000003ff307fe0002ef30000006fe004ff100bf800000007fd003ff206fd000000006fe004ff11ef3000000003ff307fd0af82aefc50000bfebff65fd1dfdbff400019efd61ef45fe10afb000000000af908fc006fe000000005fd109fb005ff00000001ef4008fc006fe0000000af90005fe10afa0000004fd10001dfdcff4000001df4000002aefc4000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {17, "00000000000000000000007ceeb40000000000affdeff4000000001ff701dfa000000003ff300bfa000000001ff508ff5000000000bfdeff60000000002bfffa20000000006ffffc0005c700004ffd7ff700afc0000cfe20aff32ff60000ffb001dfdbfd10000efd0003efff500000affa314dfffb661002efffffffdffff300018defd9206bdc2000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {6, "0000000cff100bff000afe000afd0009fc00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {8, "0001efe10009ff70002ffd00009ff70001eff10004ffb00007ff80000aff50000cff30000dff20000dff10000dff20000cff30000aff500007ff800004ffb00001eff100009ff700002ffd000009ff700001efe10000000000000000"},
    {8, "aff500002ffd100008ff700002ffd00000bff400006ff900003ffc00000fff00000dff20000cff30000cff30000cff30000dff20000fff00003ffc00006ff90000bff40002ffd00008ff70002ffd1000aff500000000000000000000"},
    {10, "0000000000000cf70000100bf601007d7bf7ae10cfffffff6003afff620003efbfb0001ef91ef80003c106910000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {14, "00000000000000000000000000000000056400000000000cfa00000000000cfa00000000000cfa00000000000cfa0000001ffffffffffe001ffffffffffe0006666dfc66660000000cfa00000000000cfa00000000000cfa000000000009c8000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {7, "000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000007ffa0007ffa0007ff900002f800008f40003fc0000000000000000000000000000000"},
    {8, "0000000000000000000000000000000000000000000000000000000000000000000000002fffff702fffff70199999400000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {7, "000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000008ff90008ff90008ff9000000000000000000000000000000000000000000000000000"},
    {7, "000bfc0000ef90002ff60005ff30008ff1000bfd0000efa0002ff70005ff40008ff1000bfd0000efa0001ff70004ff50007ff2000afe00000000000000000000000000000000000000000000000000000"},
    {13, "00000000000000005ceec70000008ffffffb00003ffe76dff60009ff6003ffc000dff1000eff100ffe0000cff301ffe0000bff402ffd0000bff501ffe0000bff400fff0000cff300dff2000eff1009ff6004ffb0003ffe77dff500007ffffffa0000005beec600000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "000000000000000007fff20000002bffff2000004efeeff2000008fa1dff2000006500dff2000000000dff2000000000dff2000000000dff2000000000dff2000000000dff2000000000dff2000000000dff2000002444dff6442009fffffffff9009fffffffff900000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "00000000000000018cefd9200002effffffe3000bffd77dffc000def2002fff1000000000fff1000000005ffd000000003eff500000005eff900000007fff900000008ffe600000008ffe300000005ffe200000001effb777777304ffffffffff504ffffffffff500000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "00000000000000028dffd9200003effffffe4000cffc77dffc002dee1003fff0000000001ffe000000002aff80000009fffd700000009fffa50000000478dff90000000001eff3000000000bff605dec0001dff502fffc88cffe1006ffffffff6000039cefda30000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "00000000000000000009fff100000004ffff10000000dffff10000008fdcff1000003ff5cff100000cfa0cff100007fe20cff10002ef600cff1000bfb000cff1005ff2000cff100afffffffffff2afffffffffff23444444dff5400000000cff1000000000cff1000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "000000000000006ffffffffb0007ffffffffb0008ff84444430009ff5000000000aff4000000000bff6beeb50000bffffffff7000cffe98dfff2005662001dff70000000008ff90000000009ff903ced1001dff600dffc77cffe1004effffffe4000028cefd920000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "00000000000000003aefd92000005ffffffd10001eff96cff90008ff7001ec9000cff1000000000ffd3aeec50002ffdefffff6003fffd54affe102fff3000dff401fff0000aff600eff1000aff600aff7001eff3003fff96cffd00007ffffffe3000004befd920000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "00000000000001ffffffffff401ffffffffff4007777777dff2000000004ff9000000001dfe1000000008ff5000000003ffc000000000bff4000000004ffc000000000bff5000000001fff1000000006ffb0000000009ff8000000000bff6000000000cff50000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "00000000000000029defda300002efffffff5000bffb329ffe000eff3000fff200dff3000fff1006ffa117ffa00007effffe9100007dffffe910009ffa337ffd001ffe0000bff504ffc00009ff803ffe1000bff700dffa337fff3004efffffff7000029dffda40000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "00000000000000018ceec7000002dffffffb0000affe77eff7001fff3004ffd003ffd0000dff203ffd0000cff501fff2001eff600bffd55cfff6003efffffcff50003beeb4aff4000000000cff1009ce2004ffb0008ffd68eff40001dffffff80000018deeb500000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {8, "0000000000000000000000000000000000dff30000dff30000dff30000000000000000000000000000000000000000000000000000dff30000dff30000dff30000000000000000000000000000000000000000000000000000000000"},
    {8, "0000000000000000000000000000000000dff40000dff40000dff40000000000000000000000000000000000000000000000000000dff40000dff40000dff3000008f200000dd000008f600000000000000000000000000000000000"},
    {14, "00000000000000000000000000000000000000000000000000017c0000000004affe00000028dfffe900005bffffc610001efffe930000001ffc61000000001ffc61000000001efffe93000000005bffffc61000000027dfffe90000000004affe0000000000017c000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {14, "00000000000000000000000000000000000000000000000000000000000000000000001ffffffffffe001ffffffffffe001666666666660000000000000000166666666665001ffffffffffe001ffffffffffe000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {14, "0000000000000000000000000000000000000000001c6100000000001ffe93000000001affffd71000000017dffffa4000000004affffd00000000017dfe00000000017dfe00000004affffd000017dffffa40001affffd71000001ffe93000000001c6100000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {14, "000000000000000003adfec81000006fffffffe30003fffc78dffd000affa0001fff200cef30000eff20000000007ffc000000001affd200000002dffa100000000bff70000000002ffc000000000000000000000000000000000000004ffc00000000004ffc00000000004ffc00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {22, "0000000000000000000000000000038cefeca5000000000003cffb989aefd4000000006fe710000005ef50000006fc20000000001de200002fd1004beea1cd03f90000bf3007fd88eafa00ce0002fb004fa0002ff6009f2007f500ce10000cf2007f2009f202fa00000ee0008f100bf004f700004fa000cd000bf104f70000bf7003f80009f302fc0006df601ce10006f700afc8be4fc8df500001ed1019eeb306eea30000007fa00000000000000000000afc300000015b70000000007ffda99acffd5000000000017bdfedb8300000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {17, "00000000000000000000002fffe1000000000007ffff500000000000dfeffb00000000003ff9bff20000000009ff46ff7000000000efe01ffc000000005ff900bff30000000aff4006ff80000001ffe0001ffe0000007ffffffffff400000cffffffffffa00002ffe666666fff10008ffa000000bff6000dff40000006ffb004ffd00000001eff2000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {17, "0000000000000000008fffffffec82000008ffffffffffe300008ffc55568effc00008ffa000005fff00008ffa000004ffe00008ffa00003bff800008fffffffffe8000008fffffffffd9100008ffb55556affe20008ffa0000009ffa0008ffa0000005ffd0008ffa0000009ffc0008ffc55557afff70008fffffffffffb00008ffffffffda5000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {17, "00000000000000000000039cefec7100000009ffffffffe5000009fffd98aefff30004fff800001bffc000affb0000001da6000eff50000000000000fff20000000000001fff20000000000000fff30000000000000dff600000000000009ffc0000000ba50003fff9000009ffe10008fffd989efff5000007ffffffffe6000000028cefdc71000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {17, "0000000000000000008fffffedb710000008fffffffffe5000008ffc778aefff600008ffa00001bffe10008ffa000001dff80008ffa0000007ffc0008ffa0000004ffd0008ffa0000004ffe0008ffa0000005ffd0008ffa0000008ffb0008ffa000001eff60008ffa00001bffe10008ffc7779efff400008fffffffffe4000008ffffffec710000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {16, "000000000000000008fffffffffff60008fffffffffff60008ffc7777777730008ffa0000000000008ffa0000000000008ffa0000000000008ffffffffffb00008ffffffffffb00008ffc7777777500008ffa0000000000008ffa0000000000008ffa0000000000008ffc7777777760008fffffffffffc0008fffffffffffc000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {14, "0000000000000008ffffffffffa008ffffffffffa008ffc77777774008ffa00000000008ffa00000000008ffa00000000008ffffffffff6008ffffffffff6008ffc77777773008ffa00000000008ffa00000000008ffa00000000008ffa00000000008ffa00000000008ffa00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {18, "000000000000000000000028cefed93000000008fffffffff90000009fffd989dfff800003fff9000009fff2000affc0000000ba61000eff500000000000000fff200000000000001fff20000dfffffb000fff30000dfffffb000dff600004557ffb0009ffc00000002ffb0003fff91000018ffb00008fffe988aefff8000008fffffffffd6000000028cefed9500000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {17, "0000000000000000008ffa000000cff60008ffa000000cff60008ffa000000cff60008ffa000000cff60008ffa000000cff60008ffa000000cff60008ffffffffffff60008ffffffffffff60008ffd999999eff60008ffa000000cff60008ffa000000cff60008ffa000000cff60008ffa000000cff60008ffa000000cff60008ffa000000cff60000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {7, "000000008ffa0008ffa0008ffa0008ffa0008ffa0008ffa0008ffa0008ffa0008ffa0008ffa0008ffa0008ffa0008ffa0008ffa0008ffa000000000000000000000000000000000000000000000000000"},
    {13, "000000000000000007fffffb0000007fffffb000000377bffb0000000006ffb0000000006ffb0000000006ffb0000000006ffb0000000006ffb0000000006ffb0000000006ffb005ad90007ffb006ffe100bff9001effd8bfff30006fffffff8000004aefeb500000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {17, "0000000000000000008ffa000002dffa0008ffa00002dff900008ffa0002dff9000008ffa002dff90000008ffa02eff800000008ffa2eff8000000008ffceffd0000000008fffffff9000000008fffd5fff600000008ffc106fff40000008ffa0009ffe2000008ffa0000cffc100008ffa00002effa00008ffa000004fff70008ffa0000007fff4000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {14, "0000000000000008ffa00000000008ffa00000000008ffa00000000008ffa00000000008ffa00000000008ffa00000000008ffa00000000008ffa00000000008ffa00000000008ffa00000000008ffa00000000008ffa00000000008ffc77777775008ffffffffffc008ffffffffffc000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {19, "000000000000000000008fffd0000008fffd0008ffff300000dfffd0008ffff800002ffffd0008ffcfd00007feefd0008ff8ff2000cfaefd0008ff5ff7002ff5efd0008ff4bfc006ff1efd0008ff46ff20bfb0efd0008ff41ff71ff60efd0008ff40cfb5ff10efd0008ff407feafb00efd0008ff402ffff700efd0008ff400cfff200efd0008ff4007ffc000efd0008ff4002ff7000efd000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {17, "0000000000000000008fff6000006ff60008fffe100006ff60008ffff800006ff60008ffeff20006ff60008ff7ffa0006ff60008ff4bff4006ff60008ff43ffc006ff60008ff409ff606ff60008ff401efe16ff60008ff4007ff86ff60008ff4000dff7ff60008ff40005ffeff60008ff40000bffff60008ff400003ffff60008ff4000009fff60000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {18, "000000000000000000000028cefec82000000007fffffffff80000008fffd989dfff900003fff9000008fff40009ffc0000000bffb000dff500000005ffe000fff200000002fff201fff200000001fff200fff300000002fff100dff600000005ffe0009ffc0000000bff90002fffa100008fff300007fffe989dfff70000007fffffffff60000000028cefec7200000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {16, "000000000000000008fffffffeb5000008ffffffffff900008ffc7778cfff60008ffa00000affb0008ffa000005ffd0008ffa000005ffd0008ffa00000bffa0008ffc7778cfff40008ffffffffff700008fffffffda4000008ffa0000000000008ffa0000000000008ffa0000000000008ffa0000000000008ffa000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {18, "000000000000000000000028cefec82000000007fffffffff70000008fffe989dfff800003fff9000009fff30009ffc0000000bffa000dff600000005ffe000fff200000002fff201fff200000001fff200fff200000002fff200dff600000005ffe0009ffc0000000bffb0003fff8000007fff400008fffc767cfffa0000008fffffffffa0000000039dffffb50000000000007ffd000000000000001effc765000000000005fffffb0000000000004befd8000000000000000000000000000000000000000000000000000000000"},
    {17, "0000000000000000008ffffffffda4000008fffffffffff900008ffc77778cfff40008ffa000000cff90008ffa0000008ffa0008ffa000000cff70008ffc77778dffe10008ffffffffffd300008fffffffff90000008ffa0005ffe1000008ffa0000bffa000008ffa00003fff400008ffa000009ffd00008ffa000001eff80008ffa0000006fff2000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {16, "00000000000000000004adefed930000009fffffffff600005fff8546cffe10009ff800000ddb30009ff90000000000006fff9410000000000bfffffc95000000007dffffffe500000000269dffff4000000000003dffa0029cd0000005ffc001fff7000008ffa0008fffb767bfff50000afffffffff80000004adefec9300000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {14, "00000000000000bffffffffffff3bffffffffffff357777eff97777100000dff40000000000dff40000000000dff40000000000dff40000000000dff40000000000dff40000000000dff40000000000dff40000000000dff40000000000dff40000000000dff40000000000dff40000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {17, "000000000000000000aff70000009ff8000aff70000009ff8000aff70000009ff8000aff70000009ff8000aff70000009ff8000aff70000009ff8000aff70000009ff8000aff70000009ff8000aff70000009ff8000aff8000000bff80008ffb000000eff60005fff500009fff20000cfffb89cfff9000002dffffffff9000000016befed940000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {16, "0000000000000000aff90000000eff504ffe0000004ffe000eff4000008ff90008ff900000dff30003ffe00003ffd00000cff40008ff7000006ff8000dff2000001ffd003ffb0000000aff308ff600000005ff80cfe100000000efd2ff90000000008ff8ff40000000003ffefd00000000000cfff8000000000007fff20000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {22, "0000000000000000000000dff500007fff500009ff909ff90000bfff80000cff505ffc0000efffc0001fff101fff1003ffdff1004ffd000cff4006ff7ff4007ff90008ff700afe2ff800aff50004ffb00dfa0efb00dff10001ffe02ff70aff02ffc00000cff25ff307ff35ff8000008ff68fe003ff69ff4000004ff9cfb000ef9cff0000000efcef8000bfcffb0000000bffff40008ffff700000007ffff10004ffff300000003fffc00001fffe000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {16, "00000000000000001eff4000009ffb0005ffd10004ffe20000aff9000dff6000001eff308ffc00000005ffc3fff200000000affeff70000000001efffc00000000000cfffa00000000007fffff5000000003ffe7ffe10000000cff60bff90000007ffc002eff400003fff20007ffd0000cff700000cff8007ffd0000003fff300000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {16, "00000000000000005ffe1000005ffe100bff900001dff60002fff30008ffc000008ffc002fff3000001dff60bff900000005ffe7ffe100000000bfffff60000000002ffffc000000000008fff3000000000004ffe0000000000004ffe0000000000004ffe0000000000004ffe0000000000004ffe0000000000004ffe00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {14, "0000000000000008ffffffffff5008ffffffffff5004777777affe2000000001dff5000000000bff80000000008ffb0000000005ffd1000000003efe3000000001dff5000000000bff80000000008ffb0000000005ffd1000000002effa7777777605fffffffffffc05fffffffffffc000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {8, "0cfffff10cfffff10cff21100cff10000cff10000cff10000cff10000cff10000cff10000cff10000cff10000cff10000cff10000cff10000cff10000cff10000cff10000cff10000cff21100cfffff10cfffff10000000000000000"},
    {7, "afd00007ff10005ff40002ff70000efa0000bfd00008ff10005ff40002ff70000efa0000bfc00009ff10006ff30003ff60000ff90000cfc00000000000000000000000000000000000000000000000000"},
    {8, "bfffff10bfffff10011bff10000bff10000bff10000bff10000bff10000bff10000bff10000bff10000bff10000bff10000bff10000bff10000bff10000bff10000bff10000bff10011bff10bfffff10bfffff100000000000000000"},
    {14, "0000000000000000008fff5000000000efefc000000005fe4ff30000000cf90cf90000003ff306fe1000009fc000ef700001ff50008fd00007fe00002ff5000df800000bfb005ff2000005ff20000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000dddddddddddd50000000000000000000000000000000000000000000000000000"},
    {8, "2dfd200001afd2000006ed100000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "00000000000000000000000000000000000000000000000000000017cefd8100001cffffffd10007ffb11bff70005893005ffa0000000004ffb00007cefffffb000affebabffb003fff2005ffb005ffd0009ffb003fff528fefe100cfffff7afff602adec502bdc40000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {14, "07ff800000000007ff800000000007ff800000000007ff800000000007ff82aefc500007ff9dfffff50007fffb33bffd0007ffe1001fff4007ffa0000bff6007ff90000aff8007ff80000aff8007ffa0000bff6007ffe1001fff3007fffa23bffd0007ff9efffff40008ff72aeeb400000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "00000000000000000000000000000000000000000000000000000004befea3000008fffffff40004ffe526ffe100bff7000aed400fff2000000002fff1000000002fff1000000000fff3000000000cff70009ee6005ffe526fff20009fffffff6000005befda30000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {14, "000000002ffe00000000002ffe00000000002ffe00000000002ffe000019dfd62ffe0000cfffff9ffe0007ffe515effe000cff70008ffe000fff20003ffe001fff10002ffe001fff10002ffe000fff30004ffe000cff70009ffe0007ffe526fffe0001dfffff8ffe00001aeec60ffe0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "00000000000000000000000000000000000000000000000000000005befd81000009fffeffd10005ffd206ff9000cff5000bfe100fff20008ff402ffffffffff602fffddddddd600fff2000000000cff50000000006ffd413dec1000afffffff6000006befda30000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {8, "0019dfe5009ffff600dff51000eff1009ffffff69ffffff601eff21000eff10000eff10000eff10000eff10000eff10000eff10000eff10000eff10000eff10000000000000000000000000000000000000000000000000000000000"},
    {14, "000000000000000000000000000000000000000000000000000000000019dfd70efe0000cfffff8ffe0007ffe626fffe000cff70009ffe000fff30004ffe001fff10002ffe001fff10002ffe000fff30004ffe000cff70009ffe0007ffe526fffe0001dfffff8ffe00001aeec61ffe00000000003ffd00014530006ffa0005ffd303dff50000bfffffff90000006cefeb500000000000000000000000000000000"},
    {14, "07ff800000000007ff800000000007ff800000000007ff800000000007ff819efc500007ff8cfffff50007ffdd66dffc0007fff2004fff0007ffb0000fff1007ff90000eff1007ff80000eff1007ff80000eff1007ff80000eff1007ff80000eff1007ff80000eff1007ff80000eff1000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {7, "07ff80007ff8000233200000000007ff80007ff80007ff80007ff80007ff80007ff80007ff80007ff80007ff80007ff80007ff80007ff8000000000000000000000000000000000000000000000000000"},
    {7, "07ff80007ff8000133200000000007ff80007ff80007ff80007ff80007ff80007ff80007ff80007ff80007ff80007ff80007ff80007ff80007ff80007ff8004cff700ffff200ffc500000000000000000"},
    {13, "07ff80000000007ff80000000007ff80000000007ff80000000007ff8000bff8007ff8008ffa0007ff806ffb00007ff84ffd100007ffaeff2000007ffffff5000007fffcffd100007ffb09ff800007ff801eff20007ff8007ffb0007ff8000dff5007ff80005ffd10000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {7, "07ff80007ff80007ff80007ff80007ff80007ff80007ff80007ff80007ff80007ff80007ff80007ff80007ff80007ff80007ff80007ff8000000000000000000000000000000000000000000000000000"},
    {21, "00000000000000000000000000000000000000000000000000000000000000000000000000000000000008ff52aee9104cee8000007ff7dffffa3fffff700007ffdc5afffda5bffe00007ffe100effc001fff20007ffa000aff8000dff30007ff90009ff6000cff30007ff80009ff6000cff30007ff80009ff6000cff30007ff80009ff6000cff30007ff80009ff6000cff30007ff80009ff6000cff30007ff80009ff6000cff300000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {14, "0000000000000000000000000000000000000000000000000000000008ff519efc500007ff7cfffff50007ffdd66dffc0007fff2004fff0007ffb0000fff1007ff90000eff1007ff80000eff1007ff80000eff1007ff80000eff1007ff80000eff1007ff80000eff1007ff80000eff1000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {14, "000000000000000000000000000000000000000000000000000000000003adfec71000007fffffffd20004fff723cffb000bff80001eff300fff30000bff702fff100009ff802fff10000aff800fff30000bff600bff80002fff2004fff624cffa00007fffffffc1000003adfec6000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {14, "0000000000000000000000000000000000000000000000000000000008ff72aefc500007ff9efffff50007fffb33bffd0007ffe1001fff4007ffa0000bff6007ff90000aff8007ff80000aff8007ffa0000bff6007ffe1001fff3007fffa23bffd0007ffaefffff40007ff82aeeb400007ff800000000007ff800000000007ff800000000007ff800000000007ff80000000000000000000000000000000000000"},
    {14, "000000000000000000000000000000000000000000000000000000000018dfd70ffe0000cfffff9ffe0006ffe525fffe000cff70008ffe000fff30003ffe001fff10002ffe001fff10002ffe000fff30004ffe000cff70009ffe0007ffe526fffe0001dfffff8ffe00001aeec61ffe00000000001ffe00000000001ffe00000000001ffe00000000001ffe00000000001ffe000000000000000000000000000000"},
    {10, "000000000000000000000000000000000000000008ff54ce3007ff7eff4007ffdea92007fff4000007ffc0000007ff90000007ff80000007ff80000007ff80000007ff80000007ff80000007ff8000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "00000000000000000000000000000000000000000000000000000029deed8200002effffffe20009ff6115ffb000bff20008970009ffe9620000002dfffffd70000017cfffffb0000000148eff301ad900008ff400cff5103cff2003efffffff8000029dffea40000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {8, "00000000005fb00000afb00000efb000bfffffe0bfffffe004ffb11004ffb00004ffb00004ffb00004ffb00004ffb00004ffb00003ffe32001effff1004cfec100000000000000000000000000000000000000000000000000000000"},
    {14, "000000000000000000000000000000000000000000000000000000000aff60002ffe000aff60002ffe000aff60002ffe000aff60002ffe000aff60002ffe000aff60002ffe000aff60002ffe000aff70004ffe0009ffb000affe0005fff859dffe0000dfffff4ffe00002aeec40efe0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "0000000000000000000000000000000000000000000000000000bff600003ffe06ffb00007ff901fff1000cff400aff5002ffd0005ff9006ff80001efe00bff30000aff31ffc000005ff85ff7000000efcaff20000009ffefb00000004ffff600000000efff100000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {18, "000000000000000000000000000000000000000000000000000000000000000000000000efd0003fff4000bff1aff1007fff8000efc07ff400bfdfc003ff803ff700ef7ff106ff400efa03ff1ef409ff100afe07fc0bf80cfb0007ff2bf807fc1ff80003ff5ef403ff4ff40000efaff100efaff00000afffc000bfffb000007fff80007fff7000003fff40003fff4000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "00000000000000000000000000000000000000000000000000004ffd1000bff7009ff8006ffc0001dff31efe200003ffcaff60000008ffffa00000000cffe100000002efff40000000bffefe1000007ff86ffa00002ffd10bff5000cff5002ffe208ffa00008ffb00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {13, "0000000000000000000000000000000000000000000000000000aff800003ffe04ffd00007ff900dff2000cff3007ff7001ffd0002ffc006ff70000bff20aff200005ff60efc000000efb3ff60000009ff8ff10000003ffefa00000000cfff5000000006ffe0000000006ff9000000000dff300000034affb0000000dfffe20000000cfeb2000000000000000000000000000000000"},
    {12, "0000000000000000000000000000000000000000000000000afffffffa000afffffffa00023333eff600000009ffb00000005ffe10000001eff40000000bff900000007ffd10000003fff30000000dff933333102fffffffff302fffffffff30000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
    {10, "0002aeff10000cffff10001fff5100003ffb0000003ff90000003ff90000003ff90000005ff9000004dff50000affe700000affd50000015eff30000006ff80000003ff90000003ff90000003ff90000003ffa0000003ffb0000001fff5100000affff1000019eff1000000000000000000000"},
    {7, "05ff70005ff70005ff70005ff70005ff70005ff70005ff70005ff70005ff70005ff70005ff70005ff70005ff70005ff70005ff70005ff70005ff70005ff70005ff70005ff70005ff70000000000000000"},
    {10, "8ffd6000008ffff5000002affa0000003ffb0000001ffb0000001ffb0000001ffb0000001ffe0000000cff92000002bfff400001afff40000affb300000ffe1000001ffc0000001ffb0000001ffb0000001ffb0000003ffb000002aff900008ffff400008ffd50000000000000000000000000"},
    {14, "00000000000000000000000000000000000000000000000000000000000000000000000000000000000006cfd9300004002ffffffb648f002e746cffffff001300003aefc50000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"},
};
static Col textColor;
static Obj* SmoothText(Obj* holder, const std::string& str, float px, bool leftAlign) {
    const bool v = verityStyle && !jokerFont, tim = timStyle;
    const SmoothGlyph* face = tim ? TimGlyphs : v ? VerityGlyphs : Smooth;
    const int faceH = tim ? TimH : v ? VerityH : SmoothH, faceCap = tim ? TimCap : v ? VerityCap : SmoothCap;
    auto glyph = [&](char c) -> const SmoothGlyph& { return face[(c >= 32 && c < 127 ? c : '?') - 32]; };
    int w = 2;
    for (char c : str) w += glyph(c).w;
    std::vector<float> alpha(w * faceH, 0);
    int at = 1;
    for (char c : str) {
        const SmoothGlyph& g = glyph(c);
        for (int y = 0; y < faceH; y++)
            for (int x = 0; x < g.w; x++) {
                char h = g.a[y * g.w + x];
                alpha[y * w + at + x] = (h <= '9' ? h - '0' : h - 'a' + 10) / 15.f;
            }
        at += g.w;
    }
    const float unit = 7 * px / faceCap; // same capital height as the pixel font
    const float shift = leftAlign ? w * unit / 2 : 0;
    const float drop = (faceH / 2.f - 1 - faceCap / 2.f) * unit;
    auto setPixel = FN(void, CORE, "Texture2D", "SetPixel", 3);
    if (setPixel.IsValid()) {
        Ref& cached = textures[(tim ? "t:" : v ? "v:" : "j:") + str];
        if (!cached.alive()) {
            Obj* made = Class(CORE, "Texture2D").CreateNewInstance();
            Method<void> ctor = Class(CORE, "Texture2D").GetMethod(".ctor", {"width", "height", "textureFormat", "mipChain"});
            ctor[made](w, faceH, 4, false);
            for (int y = 0; y < faceH; y++)
                for (int x = 0; x < w; x++) setPixel[made](x, faceH - 1 - y, RGBA(1, 1, 1, alpha[y * w + x]));
            FN(void, CORE, "Texture2D", "Apply", 0)[made]();
            Keep(made);
            cached = made;
        }
        Obj* tex = cached;
        Quad(TF(holder), {shift, -drop, 0}, {w * unit, faceH * unit}, Mat(textColor, tex, 3100));
    } else {
        Obj* mat = Mat(textColor, nullptr, 3100);
        for (int y = 0; y < faceH; y++)
            for (int x = 0; x < w; x++) {
                if (alpha[y * w + x] < .5f || (x && alpha[y * w + x - 1] >= .5f)) continue;
                int n = 1;
                while (x + n < w && alpha[y * w + x + n] >= .5f) n++;
                Quad(TF(holder), {shift + (x + n / 2.f - w / 2.f) * unit, (faceH / 2.f - y - .5f) * unit - drop, 0}, {n * unit, unit}, mat);
            }
    }
    return holder;
}

// px is the size of one font pixel. leftAlign puts pos at the left edge instead of the centre.
static Obj* Text(Obj* parent, const std::string& str, V3 pos, float px, bool leftAlign = false) {
    Obj* holder = NewGO("txt");
    SetParent(TF(holder), parent);
    SetLPos(TF(holder), pos);
    if (jokerFont || verityStyle || timStyle) return SmoothText(holder, str, px, leftAlign);
    const int adv = wideFont ? 7 : 6; // wide style: bold letters, stretched sideways
    const int w = (int) str.size() * adv + 1, h = 11, k = 4;
    const float sx = wideFont ? px * 1.3f : px; // 1px margin, 4 texels per pixel
    auto lit = [&](int x, int y) { // y counts down from the top
        if (x < 1 || y < 1 || y > 9 || (x - 1) / adv >= (int) str.size()) return false;
        const char* g = Glyph(str[(x - 1) / adv]);
        const int col = (x - 1) % adv;
        return g && ((col < 5 && g[(y - 1) * 5 + col] == '1') || (wideFont && col >= 1 && col <= 5 && g[(y - 1) * 5 + col - 1] == '1'));
    };
    const float shift = leftAlign ? w * sx / 2 : 0;
    auto setPixel = FN(void, CORE, "Texture2D", "SetPixel", 3);
    if (setPixel.IsValid()) {
        Ref& cached = textures[(wideFont ? "w:" : "p:") + str];
        if (!cached.alive()) {
        Obj* tex = Class(CORE, "Texture2D").CreateNewInstance();
        Method<void> ctor = Class(CORE, "Texture2D").GetMethod(".ctor", {"width", "height", "textureFormat", "mipChain"});
        ctor[tex](w * k, h * k, 4, false);
        for (int y = 0; y < h * k; y++)
            for (int x = 0; x < w * k; x++)
                setPixel[tex](x, y, lit(x / k, h - 1 - y / k) ? RGBA(1, 1, 1) : RGBA(1, 1, 1, 0));
        FN(void, CORE, "Texture2D", "Apply", 0)[tex]();
        Keep(tex);
        cached = tex;
        }
        Obj* tex = cached;
        Quad(TF(holder), {shift, -px, 0}, {w * sx, h * px}, Mat(RGBA(1, 1, 1), tex, 3100));
    } else { // no SetPixel in this game: build the letters from small quads
        static Ref white;
        if (!white.alive()) white = Mat(RGBA(1, 1, 1), nullptr, 3100);
        for (int y = 1; y <= 9; y++)
            for (int x = 1; x < w; x++) {
                if (!lit(x, y) || lit(x - 1, y)) continue;
                int n = 1;
                while (lit(x + n, y)) n++;
                Quad(TF(holder), {shift + (x + n / 2.f - w / 2.f) * sx, (4 - y) * px, 0}, {n * sx, px}, white);
            }
    }
    return holder;
}

static Obj* HueWheel(int size) {
    Obj* tex = Class(CORE, "Texture2D").CreateNewInstance();
    Method<void> ctor = Class(CORE, "Texture2D").GetMethod(".ctor", {"width", "height", "textureFormat", "mipChain"});
    ctor[tex](size, size, 4, false); // RGBA32
    float rad = size / 2.f;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            float dx = x - rad, dy = y - rad, d = std::sqrt(dx * dx + dy * dy);
            Col c = (d > rad || d < rad * .55f) ? RGBA(0, 0, 0, 0)
                  : HSV(std::fmod(std::atan2(dy, dx) / (2 * Pi) + 1, 1.f), .7f, .9f);
            FN(void, CORE, "Texture2D", "SetPixel", 3)[tex](x, y, c);
        }
    FN(void, CORE, "Texture2D", "Apply", 0)[tex]();
    return tex;
}

static Obj* Cached(const char* key, Obj* (*make)());
static Obj* RoundTexture(int w, int h);
static void Add(const std::string& label, V2 pos, V2 size, int tabIdx,
                std::function<bool()> on, std::function<void()> press, int kind) {
    Button b{{}, pos, size, tabIdx, std::move(on), std::move(press), {}, {}, {}, {}, 0, kind};
    b.label = label;
    b.go = NewGO("btn_" + label);
    SetParent(TF(b.go), TF(panel));
    SetLPos(TF(b.go), {pos.x, pos.y, -.002f});
    b.quad = Quad(TF(b.go), {0, 0, 0}, size, Mat(RGBA(0, 0, 0, 0), nullptr, 3002));
    const float left = -size.x / 2;
    if (kind == 0) Text(TF(b.go), label, {0, 0, -.003f}, .0011f);
    else if (kind == 5) { // black box with a white outline
        const float t = .0025f, hx = size.x / 2, hy = size.y / 2;
        const Col edge = verityStyle ? RGBA(0, 0, 0) : CustomStyle() ? HSV(.61f, .85f, .95f) : RGBA(1, 1, 1);
        auto side = [&](V2 at, V2 dim) {
            Outline o;
            o.quad = Quad(TF(b.go), {at.x, at.y, -.001f}, dim, Mat(edge, nullptr, 3003));
            o.normal = edge;
            outlines.push_back(o);
        };
        side({0, hy}, {size.x, t});
        side({0, -hy}, {size.x, t});
        side({-hx, 0}, {t, size.y});
        side({hx, 0}, {t, size.y});
        Text(TF(b.go), label, {0, 0, -.003f}, !CustomStyle() && !verityStyle ? (size.x > .2f ? .002f : .0017f) : size.x < .05f ? .003f : .0014f);
    }
    else if (kind == 6) { // rounded button
        const bool tiny = size.x < .05f, small = size.x < .2f;
        SetMat(Rend(b.quad), Mat(RGBA(.1f, .28f, .4f, .85f),
               tiny ? Cached("roundS", [] { return RoundTexture(32, 32); }) : small ? Cached("roundM", [] { return RoundTexture(96, 36); })
                    : Cached("roundL", [] { return RoundTexture(192, 32); }), 3002));
        Text(TF(b.go), label, {0, 0, -.003f}, small ? .0015f : .0018f);
    }
    else if (kind == 3) Text(TF(b.go), label, {0, 0, -.003f}, .0013f);
    else if (kind == 4) {
        Text(TF(b.go), label, {0, 0, -.003f}, .0018f);
        b.pill = Quad(TF(b.go), {left - .024f, 0, -.001f}, {.032f, size.y}, Mat(theme, nullptr, 3003));
    } else Text(TF(b.go), label, {left + .058f, 0, -.003f}, .0022f, true);
    if (kind == 1) { // toggle switch
        b.pill = Quad(TF(b.go), {left + .028f, 0, -.001f}, {.038f, .018f}, Mat(RGBA(.25f, .27f, .33f), nullptr, 3003));
        b.knob = Quad(TF(b.go), {left + .018f, 0, -.002f}, {.014f, .014f}, Mat(RGBA(.9f, .92f, .96f), nullptr, 3004));
    } else if (kind == 2) { // small square marking a one-press action
        b.pill = Quad(TF(b.go), {left + .028f, 0, -.001f}, {.016f, .016f}, Mat(theme, nullptr, 3003));
    }
    buttons.push_back(b);
}

static void ThemedLine(Obj* root, V2 pos, V2 size) {
    Ref r;
    r = Quad(root, {pos.x, pos.y, -.001f}, size, Mat(theme, nullptr, 3001));
    themed.push_back(r);
}

static Obj* Slab(Obj* parent, V2 c, V2 size, Col col) { // gives the menu some thickness
    Obj* cube = Primitive(3);
    RemoveCollider(cube);
    SetParent(TF(cube), parent);
    SetLPos(TF(cube), {c.x, c.y, .018f});
    SetScale(TF(cube), {size.x, size.y, .034f});
    SetMat(Rend(cube), Mat(col, nullptr, 2999));
    return cube;
}
static Quat Spin(float radians) { // rotation flat on the menu
    Quat q{};
    q.z = std::sin(radians / 2);
    q.w = std::cos(radians / 2);
    return q;
}
static Obj* Smiley(int size) {
    Obj* tex = Class(CORE, "Texture2D").CreateNewInstance();
    Method<void> ctor = Class(CORE, "Texture2D").GetMethod(".ctor", {"width", "height", "textureFormat", "mipChain"});
    ctor[tex](size, size, 4, false);
    auto oval = [](float x, float y, float cx, float cy, float rx, float ry) {
        float a = (x - cx) / rx, b = (y - cy) / ry;
        return a * a + b * b <= 1;
    };
    for (int j = 0; j < size; j++)
        for (int i = 0; i < size; i++) {
            float x = 2.f * (i + .5f) / size - 1, y = 2.f * (j + .5f) / size - 1;
            float u = x / .62f;
            bool black = oval(x, y, -.2f, .16f, .07f, .118f) || oval(x, y, .2f, .16f, .07f, .118f)
                || (std::fabs(u) <= 1 && y <= -.385f + .285f * u * u && y >= -.475f + .37f * u * u)
                || oval(x, y, -.64f, -.09f, .048f, .032f) || oval(x, y, .64f, -.09f, .048f, .032f);
            Col c = x * x + y * y > 1 ? RGBA(0, 0, 0, 0) : black ? RGBA(0, 0, 0) : RGBA(1, 1, 1);
            FN(void, CORE, "Texture2D", "SetPixel", 3)[tex](i, j, c);
        }
    FN(void, CORE, "Texture2D", "Apply", 0)[tex]();
    return tex;
}

// Rainbow menu: glides from red to purple and back again.
static float RainbowHue() {
    float t = std::fmod(Now() / 8.f, 2.f);
    return .8f * (t < 1 ? t : 2 - t);
}
static Obj* Cached(const char* key, Obj* (*make)()) {
    Ref& r = textures[key];
    if (!r.alive()) { Obj* t = make(); Keep(t); r = t; }
    return r;
}
static Col Theme() {
    if (verityStyle && holdableStyle) { // softer than pure colour so the black text stays readable
        const float h = rainbowMenu ? RainbowHue() : verityHue;
        return Shaded(HSV(h, h > .1f && h < .2f ? .98f : .6f, .97f));
    }
    if (rainbowMenu) return HSV(RainbowHue(), .9f, 1);
    return jokerFont ? HSV(jokerHue, .95f, 1) : HSV(!holdableStyle ? hue : eicStyle ? eicHue : holdHue, .85f, holdableStyle ? .85f : .95f); }

static float RainbowHue();
static Col DefaultLine() { return HSV(.61f, .85f, .95f); }
// Rainbow Lines uses the same hue clock as Rainbow Menu, so the two stay in step.
static Col LineShaded(Col c);
static Col LineColour() {
    if (rainbowLines) return HSV(RainbowHue(), .9f, 1);
    return lineMode ? HSV(lineHue, .9f, 1) : DefaultLine();
}

// ---------- a small round dot, for the constellation background ----------
static Obj* DotTexture() {
    const int size = 14;
    Obj* tex = Class(CORE, "Texture2D").CreateNewInstance();
    Method<void> ctor = Class(CORE, "Texture2D").GetMethod(".ctor", {"width", "height", "textureFormat", "mipChain"});
    ctor[tex](size, size, 4, false);
    const float r = size / 2.f - 1;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            const float d = std::sqrt((x - size / 2.f + .5f) * (x - size / 2.f + .5f) + (y - size / 2.f + .5f) * (y - size / 2.f + .5f));
            const float a = std::clamp(1 - (d - (r - 1.5f)) / 1.5f, 0.f, 1.f);
            FN(void, CORE, "Texture2D", "SetPixel", 3)[tex](x, y, RGBA(1, 1, 1, a));
        }
    FN(void, CORE, "Texture2D", "Apply", 0)[tex]();
    return tex;
}
// ---------- classic white arrow cursor, for the Cursor pointer style ----------
static Obj* CursorTexture() {
    const int w = 11, h = 17, k = 4;
    Obj* tex = Class(CORE, "Texture2D").CreateNewInstance();
    Method<void> ctor = Class(CORE, "Texture2D").GetMethod(".ctor", {"width", "height", "textureFormat", "mipChain"});
    ctor[tex](w * k, h * k, 4, false);
    auto inside = [&](int x, int y) { // y counts down from the tip at (0,0)
        if (x < 0 || x >= w || y < 0 || y >= h) return false;
        if (y <= 9 && x <= y) return true;                   // arrowhead, widening as it goes down
        if (y > 9 && y <= 13 && x <= 3) return true;         // shaft
        if (y > 13 && y <= 16 && x <= 16 - y) return true;   // tail, tapering back in
        return false;
    };
    for (int y = 0; y < h * k; y++)
        for (int x = 0; x < w * k; x++) FN(void, CORE, "Texture2D", "SetPixel", 3)[tex](x, h * k - 1 - y, inside(x / k, y / k) ? RGBA(1, 1, 1) : RGBA(0, 0, 0, 0));
    FN(void, CORE, "Texture2D", "Apply", 0)[tex]();
    return tex;
}

// ---------- pixel bus for the ImGui window ----------
static Ref busFrame[2];
// 30 x 16 pixels. Light parts take the line colour; windows and tyres stay dark. Two wheel frames.
static Obj* BusTexture(int frame) {
    const int w = 30, h = 16, k = 4;
    Obj* tex = Class(CORE, "Texture2D").CreateNewInstance();
    Method<void> ctor = Class(CORE, "Texture2D").GetMethod(".ctor", {"width", "height", "textureFormat", "mipChain"});
    ctor[tex](w * k, h * k, 4, false);
    auto pixel = [&](int x, int y) -> Col { // y counts up from the road
        for (int cx : {7, 22}) {
            int dx = x - cx, dy = y - 2, d = dx * dx + dy * dy;
            if (d <= 6) {
                if (d == 0) return RGBA(1, 1, 1);
                bool spoke = frame == 0 ? (dx == 0 || dy == 0) && d == 1 : std::abs(dx) == 1 && std::abs(dy) == 1;
                return spoke ? RGBA(.75f, .75f, .75f) : RGBA(.05f, .05f, .05f);
            }
        }
        const bool body = x >= 1 && x <= 28 && y >= 3 && y <= 14 && !((x == 1 || x == 28) && y == 14);
        if (!body) return RGBA(0, 0, 0, 0);
        if (y >= 9 && y <= 12 && x >= 3 && x <= 21 && (x - 3) % 5 < 4) return RGBA(.12f, .14f, .2f); // windows
        if (y >= 8 && y <= 12 && x >= 23 && x <= 27) return RGBA(.12f, .14f, .2f);                   // windscreen
        if (y == 6) return RGBA(.55f, .55f, .55f);                                                    // stripe
        if (x == 28 && (y == 4 || y == 5)) return RGBA(1, 1, 1);                                      // headlight
        return y == 3 ? RGBA(.6f, .6f, .6f) : RGBA(.95f, .95f, .95f);
    };
    for (int y = 0; y < h * k; y++)
        for (int x = 0; x < w * k; x++) FN(void, CORE, "Texture2D", "SetPixel", 3)[tex](x, y, pixel(x / k, y / k));
    FN(void, CORE, "Texture2D", "Apply", 0)[tex]();
    return tex;
}
// Drives left to right across the middle of the window, fading in and out at the edges.
static void DriveBus() {
    if (!busFrame[0].alive() || !busFrame[1].alive()) return;
    const float travel = panelW / 2 - .085f;
    const float t = std::fmod(Now() / 6.f, 1.f); // six seconds per trip
    const float x = -travel + 2 * travel * t;
    const float bounce = .0015f * std::sin(Now() * 14);
    const float fade = std::clamp(std::min(t, 1 - t) / .12f, 0.f, 1.f);
    const int frame = (int) (Now() * 10) % 2;
    Col c = LineColour();
    c.a = .9f * fade;
    for (int i = 0; i < 2; i++) {
        SetActive(busFrame[i], i == frame);
        SetLPos(TF(busFrame[i]), {x, -.035f + bounce, -.0015f});
    }
    Tint(busFrame[frame], c);
}

// ---------- constellation background ----------
// Separate little star shapes spread over the whole window. Each one drifts and slowly turns
// on its own, so they never bunch up into a single cluster.
struct Dot { V2 home{}, pos{}; float angle = 0, radius = 0, phase = 0, orbitAngle = 0; int group = 0; bool attached = false; Ref go; };
struct Edge { int a = 0, b = 0; Ref go; };
static std::vector<Dot> dots;
static std::vector<Edge> edges;
static V2 constellationHalf{}; // dots stay inside this box
static float Hash(int i, int salt) {
    const float x = std::sin(i * 127.1f + salt * 311.7f) * 43758.5453f;
    return x - std::floor(x);
}
// Where a dot wants to be right now: its shape's drifting centre plus its own corner of the shape.
static V2 DotSpot(const Dot& dot, float t) {
    const int g = dot.group;
    const float turn = t * (.06f + .08f * Hash(g, 11)) * (g % 2 ? 1 : -1);
    const float cx = dot.home.x + std::sin(t * (.30f + .25f * Hash(g, 12)) + Hash(g, 13) * 6.28f) * .035f;
    const float cy = dot.home.y + std::cos(t * (.25f + .25f * Hash(g, 14)) + Hash(g, 15) * 6.28f) * .028f;
    const float x = cx + std::cos(dot.angle + turn) * dot.radius + std::sin(t * .7f + dot.phase) * .009f;
    const float y = cy + std::sin(dot.angle + turn) * dot.radius + std::cos(t * .5f + dot.phase) * .009f;
    return {std::clamp(x, -constellationHalf.x, constellationHalf.x), std::clamp(y, -constellationHalf.y, constellationHalf.y)};
}
static void PlaceEdge(Edge& e) {
    const V2 pa = dots[e.a].pos, pb = dots[e.b].pos;
    const float dx = pb.x - pa.x, dy = pb.y - pa.y, len = std::sqrt(dx * dx + dy * dy);
    SetLPos(TF(e.go), {(pa.x + pb.x) / 2, (pa.y + pb.y) / 2, -.0008f});
    SetLRot(TF(e.go), Spin(std::atan2(dy, dx)));
    SetScale(TF(e.go), {len, .0012f, 1});
}
static void BuildConstellation(Obj* root) {
    dots.clear();
    edges.clear();
    constexpr int columns = 4, rows = 3, perShape = 4;
    constellationHalf = {panelW / 2 - .012f, panelH / 2 - .012f};
    const float spanX = panelW / 2 - .09f, spanY = panelH / 2 - .075f; // outermost shape centres
    const float now = Now();
    // Colours never change, so they are set once here instead of every frame.
    Obj* dotMat = Mat(RGBA(.78f, .8f, .86f, .6f), Cached("dot", [] { return DotTexture(); }), 3001);
    Obj* lineMat = Mat(RGBA(.72f, .75f, .82f, .32f), nullptr, 3001);
    auto link = [&](int a, int b) {
        Edge e;
        e.a = a;
        e.b = b;
        e.go = Quad(root, {0, 0, -.0008f}, {.001f, .0012f}, lineMat);
        edges.push_back(e);
        PlaceEdge(edges.back());
    };
    for (int g = 0; g < columns * rows; g++) {
        const V2 home{-spanX + 2 * spanX * (g % columns) / (columns - 1) + (Hash(g, 1) - .5f) * .05f,
                      -spanY + 2 * spanY * (g / columns) / (rows - 1) + (Hash(g, 2) - .5f) * .04f};
        const int first = (int) dots.size();
        for (int k = 0; k < perShape; k++) {
            const int i = first + k;
            Dot dot;
            dot.group = g;
            dot.home = home;
            dot.angle = k * 6.28f / perShape + (Hash(i, 3) - .5f) * 1.2f + Hash(g, 4) * 6.28f;
            dot.radius = .025f + .045f * Hash(i, 5);
            dot.phase = Hash(i, 6) * 6.28f;
            dot.orbitAngle = Hash(i, 7) * 6.28f;
            dot.pos = DotSpot(dot, now);
            dot.go = Quad(root, {dot.pos.x, dot.pos.y, -.001f}, {.008f, .008f}, dotMat);
            dots.push_back(dot);
        }
        link(first, first + 1);
        link(first + 1, first + 2);
        link(first + 2, first + 3);
        if (g % 3 != 2) link(first, first + 2); // most shapes get a triangle, the rest stay as open chains
    }
    // A few long strands between neighbouring shapes.
    link(1, 4);
    link(22, 25);
    link(10, 26);
    link(41, 44);
}
static void UpdateConstellation(V2 ptr, bool valid) {
    if (dots.empty()) return;
    const float t = Now(), ease = std::min(1.f, Delta() * 6);
    constexpr float attachR = .035f, detachR = .08f;
    for (auto& dot : dots) {
        V2 target = DotSpot(dot, t);
        const float dx = (valid ? ptr.x : 999) - target.x, dy = (valid ? ptr.y : 999) - target.y;
        const float fromSpot = std::sqrt(dx * dx + dy * dy);
        if (valid && !dot.attached && fromSpot < attachR) dot.attached = true;
        else if (dot.attached && fromSpot > detachR) dot.attached = false;
        if (dot.attached) {
            dot.orbitAngle += Delta() * 2.2f;
            target = {ptr.x + std::cos(dot.orbitAngle) * .018f, ptr.y + std::sin(dot.orbitAngle) * .018f};
        }
        dot.pos.x += (target.x - dot.pos.x) * ease;
        dot.pos.y += (target.y - dot.pos.y) * ease;
        if (dot.go.alive()) SetLPos(TF(dot.go), {dot.pos.x, dot.pos.y, -.001f});
    }
    for (auto& e : edges)
        if (e.go.alive() && e.a < (int) dots.size() && e.b < (int) dots.size()) PlaceEdge(e);
}

// ---------- pixel solar system background ----------
// Flat pixel sprites on tilted orbits. Far planets are drawn behind the sun and shrink,
// near ones pass in front, and each is lit from the side that faces the sun.
struct Planet { float radius, speed, size, start; int r, g, b; int shownLight = -1, shownSpin = -1, shownQueue = -1; Ref go; };
static std::vector<Planet> planets;
static Ref sunQuad;
static std::vector<Ref> stars;
static int shownSun = -1;
constexpr float SolarY = -.045f, SolarTilt = .36f, SolarRoll = .07f;

static Obj* PixelTex(const std::string& key, int w, int h, const std::function<Col(int, int)>& pixel) {
    Ref& cached = textures[key];
    if (cached.alive()) return cached;
    Obj* tex = Class(CORE, "Texture2D").CreateNewInstance();
    Method<void> ctor = Class(CORE, "Texture2D").GetMethod(".ctor", {"width", "height", "textureFormat", "mipChain"});
    ctor[tex](w, h, 4, false); // RGBA32
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) FN(void, CORE, "Texture2D", "SetPixel", 3)[tex](x, y, pixel(x, y));
    FN(void, CORE, "Texture2D", "Apply", 0)[tex]();
    auto filter = FN(void, CORE, "Texture", "set_filterMode", 1);
    if (filter.IsValid()) filter[tex](0); // Point: keeps hard pixel edges
    auto wrap = FN(void, CORE, "Texture", "set_wrapMode", 1);
    if (wrap.IsValid()) wrap[tex](1); // Clamp
    Keep(tex);
    cached = tex;
    return tex;
}

static Obj* PlanetTexture(int p, int light, int spin) {
    const int w = p == 5 ? 22 : 12, h = 12; // Saturn needs room for its ring
    const std::string key = "sol:" + std::to_string(p) + ":" + std::to_string(light) + ":" + std::to_string(spin);
    const Planet& pl = planets[p];
    return PixelTex(key, w, h, [&](int x, int y) {
        const float px = x + .5f - w / 2.f, py = y + .5f - h / 2.f;
        const float nx = px / 6, ny = py / 6, rr = nx * nx + ny * ny;
        if (p == 5) { // ring: the lower half passes in front of the planet
            const float e = std::sqrt((px / 11) * (px / 11) + (py / 3.2f) * (py / 3.2f));
            if (e > .68f && e <= 1 && (py < 0 || rr > 1)) return RGBA(.82f, .74f, .55f, .9f);
        }
        if (rr > 1) return RGBA(0, 0, 0, 0);
        const float nz = std::sqrt(1 - rr);
        const float lon = std::atan2(nx, nz) + spin * Pi / 8; // four frames loop seamlessly
        float r = pl.r / 255.f, g = pl.g / 255.f, b = pl.b / 255.f;
        if (p == 2) { // Earth: continents and ice caps
            if (std::sin(lon * 4 + ny * 5) + std::sin(ny * 9) > .7f) { r = .25f; g = .68f; b = .3f; }
            if (std::fabs(ny) > .78f) r = g = b = .95f;
        } else if (p == 4 || p == 5) { // gas giants: stripes
            const float band = std::sin(ny * 11 + .5f * std::sin(lon * 4)) > 0 ? 1.f : .74f;
            r *= band; g *= band; b *= band;
            if (p == 4 && std::fabs(ny + .35f) < .18f && std::cos(lon * 4) > .6f) { r = .75f; g = .32f; b = .22f; }
        } else if (std::sin(lon * 4 + ny * 7) * std::sin(ny * 6 + 1) > .35f) { r *= .72f; g *= .72f; b *= .72f; }
        const float a = light * 2 * Pi / 8;
        float shade = std::max(0.f, (-std::cos(a) * nx + .25f * ny + std::sin(a) * nz) / 1.03f);
        const float dither = (x + y) % 2 ? .1f : -.1f;
        shade = .28f + .72f * std::round(std::clamp(shade + dither, 0.f, 1.f) * 3) / 3;
        return RGBA(r * shade, g * shade, b * shade, .95f);
    });
}

static Obj* SunTexture(int frame) {
    return PixelTex("sol:sun" + std::to_string(frame), 20, 20, [frame](int x, int y) {
        const float px = x + .5f - 10, py = y + .5f - 10, d = std::sqrt(px * px + py * py);
        const float a = std::atan2(py, px);
        const float flare = 8.2f + 1.4f * std::sin(a * 7 + frame * Pi / 2);
        if (d > flare) return RGBA(0, 0, 0, 0);
        if (d > 7) return RGBA(1, .45f, .05f, .75f);
        const bool spot = (x * 7 + y * 13 + frame * 5) % 11 < 2;
        if (d > 4.5f) return spot ? RGBA(1, .8f, .15f) : RGBA(1, .66f, .08f);
        return spot ? RGBA(1, .98f, .7f) : RGBA(1, .86f, .25f);
    });
}

static V2 SolarPoint(float radius, float angle) {
    const float x = std::cos(angle) * radius, y = std::sin(angle) * radius * SolarTilt;
    const float cs = std::cos(SolarRoll), sn = std::sin(SolarRoll);
    return {x * cs - y * sn, SolarY + x * sn + y * cs};
}
static float Snap(float v) { return std::round(v / .0025f) * .0025f; } // moves in pixel steps

static void UpdateSolar() {
    if (planets.empty() || !sunQuad.alive()) return;
    const float t = Now();
    const int sun = (int) (t * 6) % 4;
    if (sun != shownSun) {
        shownSun = sun;
        FN(void, CORE, "Material", "set_mainTexture", 1)[MatOf(Rend(sunQuad))](SunTexture(sun));
    }
    for (int p = 0; p < (int) planets.size(); p++) {
        Planet& pl = planets[p];
        if (!pl.go.alive()) continue;
        const float a = std::fmod(pl.start + t * pl.speed, 2 * Pi);
        const float depth = std::sin(a); // 1 = farthest away
        const V2 at = SolarPoint(pl.radius, a);
        const float size = pl.size * (1 - .2f * depth);
        SetLPos(TF(pl.go), {Snap(at.x), Snap(at.y), -.001f});
        SetScale(TF(pl.go), {p == 5 ? size * 22 / 12 : size, size, 1});
        const int light = (int) std::lround(a / (2 * Pi) * 8) % 8, spin = (int) (t * 5 + p) % 4;
        const int queue = depth > 0 ? 2993 : 2995; // sun is 2994
        Obj* mat = MatOf(Rend(pl.go));
        if (light != pl.shownLight || spin != pl.shownSpin) {
            pl.shownLight = light;
            pl.shownSpin = spin;
            FN(void, CORE, "Material", "set_mainTexture", 1)[mat](PlanetTexture(p, light, spin));
        }
        if (queue != pl.shownQueue) {
            pl.shownQueue = queue;
            FN(void, CORE, "Material", "set_renderQueue", 1)[mat](queue);
        }
    }
    for (int i = 0; i < (int) stars.size(); i++) // a few twinkle at any moment
        if (stars[i].alive()) SetActive(stars[i], std::sin(t * (1 + 2 * Hash(i, 23)) + i) > -.8f);
}

static void BuildSolar(Obj* root) {
    FN(void, CORE, "Material", "set_renderQueue", 1)[MatOf(Rend(panelBg))](2990);
    Obj* starMat = Mat(RGBA(.85f, .9f, 1, .65f), nullptr, 2991);
    for (int i = 0; i < 45; i++) {
        const float s = i % 9 == 0 ? .005f : .0028f;
        Ref star;
        star = Quad(root, {Snap((Hash(i, 21) - .5f) * (panelW - .05f)), Snap(-.19f + Hash(i, 22) * .275f), -.001f}, {s, s}, starMat);
        stars.push_back(star);
    }
    //           orbit, speed, size, start, colour
    planets = {{.045f, 1.10f, .010f, 0.4f, 170, 160, 150},  // Mercury
               {.068f,  .80f, .014f, 2.6f, 232, 190, 110},  // Venus
               {.094f,  .62f, .016f, 4.4f,  50, 120, 225},  // Earth
               {.122f,  .50f, .013f, 1.3f, 215,  90,  50},  // Mars
               {.160f,  .32f, .030f, 5.5f, 220, 170, 125},  // Jupiter
               {.205f,  .23f, .025f, 3.3f, 225, 200, 130},  // Saturn
               {.250f,  .17f, .021f, 0.9f, 130, 215, 225},  // Uranus
               {.300f,  .12f, .020f, 3.9f,  75, 105, 235}}; // Neptune
    Obj* orbitMat = Mat(RGBA(.55f, .65f, .9f, .28f), nullptr, 2992);
    for (int p = 0; p < (int) planets.size(); p++) {
        const int count = (int) (planets[p].radius * 190) + 12;
        for (int i = 0; i < count; i++) {
            const V2 at = SolarPoint(planets[p].radius, i * 2 * Pi / count);
            Quad(root, {Snap(at.x), Snap(at.y), -.001f}, {.0025f, .0025f}, orbitMat);
        }
        planets[p].go = Quad(root, {0, SolarY, -.001f}, {.01f, .01f},
                             Mat(RGBA(1, 1, 1), PlanetTexture(p, 0, 0), 2993));
    }
    sunQuad = Quad(root, {0, SolarY, -.001f}, {.05f, .05f}, Mat(RGBA(1, 1, 1), SunTexture(0), 2994));
    shownSun = -1;
    UpdateSolar();
}

// Pet colour wheel: white in the middle, fading out to full colour at the rim.
static Col LineShaded(Col c) {
    const float keep = menuShade;
    menuShade = lineShade;
    c = Shaded(c);
    menuShade = keep;
    return c;
}
// Shade wheel: white at the top, black at the bottom, unchanged at the sides.
static Obj* ShadeWheelTexture() {
    const int size = 128;
    Obj* tex = Class(CORE, "Texture2D").CreateNewInstance();
    Method<void> ctor = Class(CORE, "Texture2D").GetMethod(".ctor", {"width", "height", "textureFormat", "mipChain"});
    ctor[tex](size, size, 4, false);
    const float rad = size / 2.f;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            const float dx = x + .5f - rad, dy = y + .5f - rad, d = std::sqrt(dx * dx + dy * dy) / rad;
            const float v = .5f + .5f * std::sin(std::atan2(dy, dx));
            const Col c = d > 1 || d < .55f ? RGBA(0, 0, 0, 0) : RGBA(v, v, v);
            FN(void, CORE, "Texture2D", "SetPixel", 3)[tex](x, y, c);
        }
    FN(void, CORE, "Texture2D", "Apply", 0)[tex]();
    return tex;
}
static Obj* PetWheelTexture() {
    const int size = 128;
    Obj* tex = Class(CORE, "Texture2D").CreateNewInstance();
    Method<void> ctor = Class(CORE, "Texture2D").GetMethod(".ctor", {"width", "height", "textureFormat", "mipChain"});
    ctor[tex](size, size, 4, false);
    const float rad = size / 2.f;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            const float dx = x + .5f - rad, dy = y + .5f - rad, d = std::sqrt(dx * dx + dy * dy) / rad;
            const Col c = d > 1 ? RGBA(0, 0, 0, 0) : HSV(std::fmod(std::atan2(dy, dx) / (2 * Pi) + 1, 1.f), d, .95f);
            FN(void, CORE, "Texture2D", "SetPixel", 3)[tex](x, y, c);
        }
    FN(void, CORE, "Texture2D", "Apply", 0)[tex]();
    return tex;
}

// Rounded button shape (white, so it can be tinted).
static Obj* RoundTexture(int w, int h) {
    Obj* tex = Class(CORE, "Texture2D").CreateNewInstance();
    Method<void> ctor = Class(CORE, "Texture2D").GetMethod(".ctor", {"width", "height", "textureFormat", "mipChain"});
    ctor[tex](w, h, 4, false);
    const float r = h * .36f;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const float dx = std::max({r - (x + .5f), 0.f, (x + .5f) - (w - r)}), dy = std::max({r - (y + .5f), 0.f, (y + .5f) - (h - r)});
            const float d = std::sqrt(dx * dx + dy * dy);
            const float a = std::clamp(r - d, 0.f, 1.f), edge = d > r - 2.f ? 1.f : .6f; // thin bright rim
            FN(void, CORE, "Texture2D", "SetPixel", 3)[tex](x, y, RGBA(edge, edge, edge, a));
        }
    FN(void, CORE, "Texture2D", "Apply", 0)[tex]();
    return tex;
}
// A starry sky, drawn by code.
static Obj* SkyTexture() {
    const int w = 180, h = 140;
    Obj* tex = Class(CORE, "Texture2D").CreateNewInstance();
    Method<void> ctor = Class(CORE, "Texture2D").GetMethod(".ctor", {"width", "height", "textureFormat", "mipChain"});
    ctor[tex](w, h, 4, false);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const float u = x / (float) w, v = y / (float) h;
            const float swirl = .5f + .25f * std::sin(u * 17 + std::sin(v * 11) * 2) + .25f * std::sin(v * 23 + u * 9);
            const float core = std::exp(-((u - .55f) * (u - .55f) * 18 + (v - .6f) * (v - .6f) * 30)) * swirl;
            const float side = std::exp(-((u - .2f) * (u - .2f) * 25 + (v - .3f) * (v - .3f) * 20)) * swirl;
            const float n = std::sin(x * 12.9898f + y * 78.233f) * 43758.5453f;
            const float star = n - std::floor(n) > .992f ? .8f : 0;
            FN(void, CORE, "Texture2D", "SetPixel", 3)[tex](x, y,
                RGBA(std::min(1.f, .03f + .55f * core + .3f * side + star), std::min(1.f, .09f + .7f * core + .12f * side + star),
                     std::min(1.f, .2f + .8f * core + .35f * side + star)));
        }
    FN(void, CORE, "Texture2D", "Apply", 0)[tex]();
    return tex;
}

static void Build() {
    const bool hold = holdableStyle;
    theme = Theme();
    wideFont = hold && eicStyle;
    const bool custom = CustomStyle();
    sliderHalf = custom ? .085f : .13f;
    const bool ring = verityStyle && hold;
    textColor = ring ? RGBA(0, 0, 0) : RGBA(1, 1, 1);
    SliderY = .0f;
    if (!jokerFont && !custom && !ring && tab < 0) tab = 0;
    if ((custom || ring) && tab < 0) tab = -3;
    sideRoot = nullptr;
    discRoot = nullptr;
    column = 0;
    if (tab == 11) tab = custom ? -3 : 0;
    turningDisc = false;
    themed.clear();
    outlines.clear();
    fills.clear();
    panelW = ring ? .53f : custom ? .50f : jokerFont ? .36f : hold ? .52f : .68f;
    panelH = .44f;
    contentX = ring ? 0 : custom ? -.029f : hold && !jokerFont ? -.055f : 0;
    panel = NewGO("IncredibleMenuPanel");
    const float scale = !hold ? PanelScale : verityStyle ? .62f : .76f; // size of the held menu
    SetScale(TF(panel), {scale, scale, scale});
    Obj* root = TF(panel);
    panelBg = Quad(root, {0, 0, 0}, {panelW, panelH}, Mat(custom || ring ? RGBA(0, 0, 0, 0) : jokerFont ? RGBA(0, 0, 0, 1) : hold ? RGBA(.02f, .14f, .16f, 1) : RGBA(.04f, .05f, .09f, .97f)));
    const float hw = panelW / 2, hh = panelH / 2;
    const char* names[] = {"Movement", "Fun", "Settings", "Sounds", "Photon", "Visuals", "Permissions", "OP Trolls"};

    const bool tim = timStyle;
    if (!custom && !ring && !tim) Filled(panelBg, jokerFont ? .14f : .25f);
    jokerTitle = nullptr;
    jokerPage = -100;
    if (hold && !custom && !ring) Slab(root, {0, 0}, {panelW, panelH}, RGBA(.03f, .08f, .1f));
    int used[24] = {0}; // Tim layout: how many buttons each page has so far
    if (tim) {
        panelBg = Quad(root, {0, 0, -.0005f}, {panelW, panelH}, Mat(RGBA(1, 1, 1), Cached("sky", [] { return SkyTexture(); }), 3001));
        Text(root, "incrediblystupid.client", {0, .191f, -.004f}, .0018f);
        auto pill = [&](const char* label, int to, V2 at) {
            Add(label, at, {.125f, .04f}, -1, [to] { return tab == to; }, [to] { tab = to; }, 6);
        };
        // top row as in the photo, the remaining pages in a second row
        const char* first[] = {"Movement", "More Mods", "Fun Mods", "Soundboard", "Settings"};
        const int firstPage[] = {0, 11, 1, 3, 2};
        for (int i = 0; i < 5; i++) pill(first[i], firstPage[i], {-.264f + .132f * i, .14f});
        const char* second[] = {"Photon", "Visuals", "Permissions", "OP Trolls"};
        for (int i = 0; i < 4; i++) pill(second[i], 4 + i, {-.198f + .132f * i, .092f});
        Add("X", {.307f, .191f}, {.038f, .038f}, -1, [] { return false; }, [] { menuOpen = false; SetActive(panel, false); }, 6);
        Add("Disconnect", {.412f, .14f}, {.115f, .04f}, -1, [] { return false; }, [] { LeaveRoom(); }, 6);
        for (auto& sec : sections) sec = nullptr;
    } else if (custom) { // tall body with category column, side panel for buttons, X underneath
        auto outline = [&](Obj* parent, V2 c, V2 size) {
            Filled(Slab(parent, c, size, RGBA(0, 0, 0)), .42f);
            Filled(Quad(parent, {c.x, c.y, 0}, size, Mat(RGBA(.02f, .03f, .06f, 1), nullptr, 3000)), .2f);
            const float t = .003f;
            ThemedLine(parent, {c.x, c.y + size.y / 2}, {size.x + t, t});
            ThemedLine(parent, {c.x, c.y - size.y / 2}, {size.x + t, t});
            ThemedLine(parent, {c.x - size.x / 2, c.y}, {t, size.y});
            ThemedLine(parent, {c.x + size.x / 2, c.y}, {t, size.y});
        };
        outline(root, {-.092f, 0}, {.319f, .486f});
        sideRoot = NewGO("side");
        SetParent(TF(sideRoot), root);
        SetLPos(TF(sideRoot), {0, 0, 0});
        outline(TF(sideRoot), {.161f, -.012f}, {.184f, .41f});
        for (int i = 0; i < 8; i++)
            Add(names[i], {-.19f, .214f - .0535f * (i < 7 ? i : 8)}, {.118f, .05f}, -4, [i] { return tab == i; }, [i] { tab = tab == i ? -3 : i; }, 5);
        // shown on the second page with Movement 2 (the ">" button)
        Add("Cool Things", {-.19f, .1605f}, {.118f, .05f}, -7, [] { return tab == 9; }, [] { tab = tab == 9 ? -3 : 9; }, 5);
        Add("Fonts", {-.19f, .107f}, {.118f, .05f}, -7, [] { return tab == 8; }, [] { tab = tab == 8 ? -3 : 8; }, 5);
        Add("Outlines", {-.19f, .0535f}, {.118f, .05f}, -7, [] { return tab == 10; }, [] { tab = tab == 10 ? -3 : 10; }, 5);
        Add(">", {-.19f, .214f - .0535f * 7}, {.118f, .05f}, -8, [] { return column == 2; }, [] { column = column == 2 ? 0 : 2; }, 5);
        Add("Movement 2", {-.19f, .214f}, {.118f, .05f}, -7, [] { return tab == 11; }, [] { tab = tab == 11 ? -3 : 11; }, 5);
        Add("X", {-.213f, -.279f}, {.043f, .043f}, -1, [] { return false; }, [] { menuOpen = false; SetActive(panel, false); }, 5);
        Text(root, "incrediblystupid.client", {contentX, .205f, -.004f}, .0013f);
        for (auto& sec : sections) sec = nullptr;
    } else if (ring) { // smiley with the categories around the rim
        discRoot = NewGO("disc");
        SetParent(TF(discRoot), root);
        SetLPos(TF(discRoot), {0, 0, 0});
        SetLRot(TF(discRoot), Spin(discSpin));
        Obj* body3d = Primitive(2); // cylinder, turned to face you
        RemoveCollider(body3d);
        SetParent(TF(body3d), TF(discRoot));
        SetLPos(TF(body3d), {0, 0, .019f});
        Quat flat{};
        flat.x = flat.w = .70710678f;
        SetLRot(TF(body3d), flat);
        SetScale(TF(body3d), {.53f, .017f, .53f});
        SetMat(Rend(body3d), Mat(RGBA(.6f, .48f, 0), nullptr, 2999));
        verityRim = body3d;
        verityFace = Quad(TF(discRoot), {0, 0, 0}, {.53f, .53f}, Mat(RGBA(1, 1, 1), Cached("smiley", [] { return Smiley(192); }), 3000));
        // clockwise from the top: Movement up, Settings at the bottom (upside down)
        const int order[] = {0, 1, 3, 4, 2, 5, 6, 7};
        for (int k = 0; k < 8; k++) {
            const int i = order[k];
            const float a = k * 2 * Pi / 9;
            Add(names[i], {std::sin(a) * .222f, std::cos(a) * .222f}, {.11f, .042f}, -4,
                [i] { return tab == i; }, [i] { tab = tab == i ? -3 : i; }, 5);
            buttons.back().angle = -a;
            SetParent(TF(buttons.back().go), TF(discRoot));
            SetLPos(TF(buttons.back().go), {std::sin(a) * .222f, std::cos(a) * .222f, -.002f});
            SetLRot(TF(buttons.back().go), Spin(-a));
        }
        auto onRing = [&](const char* label, int page, float a, std::function<bool()> on, std::function<void()> press) {
            const V3 at{std::sin(a) * .222f, std::cos(a) * .222f, -.002f};
            Add(label, {at.x, at.y}, {.11f, .042f}, page, std::move(on), std::move(press), 5);
            buttons.back().angle = -a;
            SetParent(TF(buttons.back().go), TF(discRoot));
            SetLPos(TF(buttons.back().go), at);
            SetLRot(TF(buttons.back().go), Spin(-a));
        };
        onRing("Movement 2", -7, 0, [] { return tab == 11; }, [] { tab = tab == 11 ? -3 : 11; });
        onRing(">", -8, 8 * 2 * Pi / 9, [] { return column == 2; }, [] { column = column == 2 ? 0 : 2; tab = -3; });
        sideRoot = NewGO("side");
        SetParent(TF(sideRoot), root);
        SetLPos(TF(sideRoot), {0, 0, 0});
        veritySideDepth = Slab(TF(sideRoot), {.375f, 0}, {.19f, .41f}, RGBA(.6f, .48f, 0));
        veritySide = Quad(TF(sideRoot), {.375f, 0, 0}, {.19f, .41f}, Mat(RGBA(.95f, .8f, .02f), nullptr, 3000));
        for (auto& sec : sections) sec = nullptr;
    } else if (jokerFont) { // home list, side arrows, leave and home on top
        const char* pages[] = {"Movement Mods", "Rig Mods", "Settings", "SoundBoard", "Photon", "Visuals", "Permissions", "OP Trolls", "Movement 2"};
        for (int i = 0; i < 9; i++) {
            const int page = i == 8 ? 11 : i;
            Add(pages[i], {0, .12f - .04f * i}, {.33f, .035f}, -2, [] { return false; }, [page] { tab = page; }, 5);
        }
        Add("Leave", {-.052f, .25f}, {.1f, .036f}, -1, [] { return false; }, [] { LeaveRoom(); }, 5);
        Add("Home", {.052f, .25f}, {.1f, .036f}, -1, [] { return tab == -2; }, [] { tab = -2; }, 5);
        Add("<", {-.222f, -.02f}, {.062f, .33f}, -1, [] { return false; }, [] { tab = tab < 0 || tab == 0 ? 11 : tab == 11 ? 7 : (tab + 7) % 8; }, 5);
        Add(">", {.222f, -.02f}, {.062f, .33f}, -1, [] { return false; }, [] { tab = tab < 0 || tab == 11 ? 0 : tab == 7 ? 11 : (tab + 1) % 8; }, 5);
        for (auto& sec : sections) sec = nullptr;
    } else if (hold) { // header bar, category column on the right
        ThemedLine(root, {0, .15f}, {panelW - .02f, .016f});
        Text(root, "incrediblystupid.client", {-hw + .02f, .187f, -.004f}, .0012f, true);
        for (int i = 0; i < 8; i++)
            Add(names[i], {.178f, .11f - .039f * i}, {.14f, .036f}, -4, [i] { return tab == i; }, [i] { tab = i; }, 3);
        Add("Movement 2", {.178f, .11f}, {.14f, .036f}, -7, [] { return tab == 11; }, [] { tab = 11; }, 3);
        Add(">", {.178f, .11f - .039f * 8}, {.14f, .036f}, -8, [] { return column == 2; }, [] {
            column = column == 2 ? 0 : 2;
            tab = column == 2 ? 11 : 0;
        }, 3);
        for (auto& sec : sections) sec = nullptr;
    } else { // window with tabs along the top
        const float t = .004f, thin = .002f, top = .134f, bottom = -.198f, side = hw - .012f;
        ThemedLine(root, {0, hh}, {panelW + t, t});
        ThemedLine(root, {0, -hh}, {panelW + t, t});
        ThemedLine(root, {-hw, 0}, {t, panelH});
        ThemedLine(root, {hw, 0}, {t, panelH});
        ThemedLine(root, {0, top}, {side * 2, thin});
        ThemedLine(root, {0, bottom}, {side * 2, thin});
        ThemedLine(root, {-side, (top + bottom) / 2}, {thin, top - bottom});
        ThemedLine(root, {side, (top + bottom) / 2}, {thin, top - bottom});
        Text(root, "incrediblystupid.client", {-hw + .018f, .196f, -.004f}, .0016f, true);
        Quad(root, {0, .112f, -.001f}, {side * 2 - .012f, .03f}, Mat(RGBA(.16f, .19f, .28f), nullptr, 3001));
        for (int i = 0; i < 8; i++)
            Add(names[i], {-.3f + .078f * i, .153f}, {.076f, .03f}, -4, [i] { return tab == i; }, [i] { tab = i; }, 0);
        Add("Movement 2", {-.285f, .153f}, {.1f, .03f}, -7, [] { return tab == 11; }, [] { tab = 11; }, 0);
        Add(">", {.313f, .153f}, {.044f, .03f}, -8, [] { return column == 2; }, [] {
            column = column == 2 ? 0 : 2;
            tab = column == 2 ? 11 : 0;
        }, 0);
        const char* titles[] = {"* Flight and platforms", "* Rig", "* Menu options", "* Soundboard", "* Rooms", "* Visuals", "* Permissions", "* OP Trolls"};
        for (int i = 0; i < 8; i++) sections[i] = Text(root, titles[i], {-side + .014f, .112f, -.004f}, .0019f, true);
    }

    // The same mods go in both menus; only their shape and position differ.
    auto item = [&](const char* label, int t, float y, std::function<bool()> on, std::function<void()> press, bool action) {
        const bool boxed = custom || ring;
        V2 size{jokerFont ? .33f : hold ? .30f : panelW - .044f, boxed ? .041f : hold ? .038f : jokerFont ? .038f : .031f};
        float x = contentX;
        if (t == 2) size.y = boxed ? .041f : jokerFont ? .035f : hold ? .036f : .029f;
        if (custom) { x = .161f; size.x = .168f; }
        if (ring) { x = .375f; size.x = .172f; }
        if (tim) {
            size = {.316f, .043f};
            if (t == 10 || t == 14 || t == 15 || t == 16) x = 0; // pages with a wheel keep one column
            else {
                const int i = used[t]++;
                x = i % 2 ? .165f : -.165f;
                y = .036f - .049f * (i / 2);
            }
        }
        Add(label, {x, y}, size, t, std::move(on), std::move(press), tim ? 6 : custom || ring || jokerFont ? 5 : hold ? 4 : action ? 2 : 1);
    };
    auto setRow = [&](int i) { return custom || ring ? .17f - .045f * i : jokerFont ? .12f - .04f * i : hold ? .11f - .039f * i : .08f - .032f * i; };
    auto row = [&](int i) { return custom || ring ? .165f - .047f * i : jokerFont ? .12f - .044f * i : hold ? .11f - .043f * i : .08f - .035f * i; };
    item("Joystick Fly", 0, row(0), [] { return joystickFly; }, [] { joystickFly = !joystickFly; if (joystickFly) normalFly = false; }, false);
    item("Normal Fly", 0, row(1), [] { return normalFly; }, [] { normalFly = !normalFly; if (normalFly) joystickFly = false; }, false);
    item("Platforms", 0, row(2), [] { return platforms; }, [] { platforms = !platforms; }, false);
    item("Speed Boost", 0, row(3), [] { return speedBoost; }, [] { speedBoost = !speedBoost; if (speedBoost) fasterBoost = false; }, false);
    item("Long Arms", 0, row(4), [] { return longArms; }, [] { longArms = !longArms; if (longArms) longerArms = false; }, false);
    item("Super Mega Fart", 0, row(5), [] { return megaFart; }, [] { megaFart = !megaFart; }, false);
    item("Longer Arms", 0, row(6), [] { return longerArms; }, [] { longerArms = !longerArms; if (longerArms) longArms = false; }, false);
    item("Noclip", 0, row(7), [] { return noclip; }, [] { noclip = !noclip; }, false);
    item("Rainbow Monke", 1, row(3), [] { return rainbowMonke; }, [] { rainbowMonke = !rainbowMonke; }, false);
    item("Spaz Head", 1, row(4), [] { return spazHead; }, [] { spazHead = !spazHead; }, false);
    item("Up And Down", 11, row(0), [] { return upDown; }, [] { upDown = !upDown; }, false);
    item("Car Monke", 11, row(1), [] { return carMonke; }, [] { carMonke = !carMonke; }, false);
    item("Launch Monke", 11, row(2), [] { return false; }, [] { launchNow = true; }, true);
    item("Faster Speed", 11, row(3), [] { return fasterBoost; }, [] { fasterBoost = !fasterBoost; if (fasterBoost) speedBoost = false; }, false);
    item("Pull", 11, row(4), [] { return pull; }, [] { pull = !pull; }, false);
    item("Rig Gun", 1, row(0), [] { return rigGun; }, [] { rigGun = !rigGun; if (rigGun) friendGrab = checkerGun = false; }, false);
    item("Orbit Rig", 1, row(1), [] { return orbitRig; }, [] { orbitRig = !orbitRig; }, false);
    item("Invis Monke", 1, row(2), [] { return invisMonke; }, [] { invisMonke = !invisMonke; }, false);
    item("Pet Gilla", 1, row(6), [] { return petOn; }, [] { petOn = !petOn; }, false);
    item("Pet Colours", 2, setRow(7), [] { return false; }, [] { tab = 14; }, true);
    item("Back", 14, custom || ring ? row(0) : -.12f, [] { return false; }, [] { tab = 2; }, true);
    item("Ghost Monke", 1, row(5), [] { return ghostMonke; }, [] { ghostMonke = !ghostMonke; }, false);
    item("Notifications", 2, setRow(8), [] { return notifications; }, [] {
        notifications = !notifications;
        notice = notifications ? "notifications on" : "notifications off";
        noticeUntil = Now() + 2;
    }, false);
    item("Fly Speed", 2, setRow(5), [] { return false; }, [] { tab = 15; }, true);
    item("Back", 15, custom || ring ? row(0) : -.08f, [] { return false; }, [] { tab = 2; }, true);
    auto sub = row;
    auto under = [&](int i) { return custom || ring ? row(i) : -.085f - .034f * i; }; // below a wheel
    item("ImGui Menu", 2, setRow(0), [] { return !holdableStyle; }, [] { holdableStyle = !holdableStyle; jokerFont = eicStyle = verityStyle = timStyle = false; rebuild = true; }, false);
    item("Still Menu", 2, setRow(1), [] { return stillMenu; }, [] { stillMenu = !stillMenu; if (stillMenu) imguiFollow = false; }, false);
    item("ImGui Follow", 2, setRow(2), [] { return imguiFollow; }, [] { imguiFollow = !imguiFollow; followSet = false; if (imguiFollow) stillMenu = false; }, false);
    item("Backgrounds", 2, setRow(3), [] { return false; }, [] { tab = 12; }, true);
    item("Constellation", 12, row(0), [] { return background == 1; }, [] { background = 1; rebuild = true; }, true);
    item("Bus", 12, row(1), [] { return background == 0; }, [] { background = 0; rebuild = true; }, true);
    item("No BG", 12, row(2), [] { return background == 2; }, [] { background = 2; rebuild = true; }, true);
    item("Solar System", 12, row(3), [] { return background == 3; }, [] { background = 3; rebuild = true; }, true);
    item("Back", 12, row(4), [] { return false; }, [] { tab = 2; }, true);
    item("Fonts", 2, setRow(4), [] { return false; }, [] { tab = 8; }, true);
    item("Cool Things", 2, setRow(6), [] { return false; }, [] { tab = 9; }, true);
    item("Rainbow Menu", 9, sub(0), [] { return rainbowMenu; }, [] { rainbowMenu = !rainbowMenu; }, false);
    item("Line Colours", 9, sub(1), [] { return false; }, [] { tab = 10; }, true);
    item("Pointer", 9, sub(2), [] { return false; }, [] { tab = 13; }, true);
    item("Laser", 13, sub(0), [] { return pointerStyle == 0; }, [] { pointerStyle = 0; rebuild = true; }, true);
    item("Cursor", 13, sub(1), [] { return pointerStyle == 1; }, [] { pointerStyle = 1; rebuild = true; }, true);
    item("Back", 13, sub(2), [] { return false; }, [] { tab = 9; }, true);
    item("Rainbow Lines", 10, under(0), [] { return rainbowLines; }, [] { rainbowLines = !rainbowLines; }, false);
    item("Reset Lines", 10, under(1), [] { return false; }, [] { lineMode = rainbowLines = false; lineShade = 0; }, true);
    item("Back", 10, under(2), [] { return false; }, [] { tab = 9; }, true);
    item("Wheels", 9, sub(3), [] { return false; }, [] { tab = 16; }, true);
    item("Reset Shade", 16, under(0), [] { return false; }, [] { menuShade = 0; }, true);
    item("Back", 16, under(1), [] { return false; }, [] { tab = 9; }, true);
    item("Back", 9, sub(4), [] { return false; }, [] { tab = 2; }, true);
    item("Default Font", 8, row(0), [] { return holdableStyle && FontStyle() == 0; }, [] { SetFont(0); }, true);
    item("EIC Font", 8, row(1), [] { return FontStyle() == 1; }, [] { SetFont(1); }, true);
    item("Joker Font", 8, row(2), [] { return FontStyle() == 2; }, [] { SetFont(2); }, true);
    item("Verity Font", 8, row(3), [] { return FontStyle() == 3; }, [] { SetFont(3); }, true);
    item("Tim Font", 8, row(4), [] { return FontStyle() == 4; }, [] { SetFont(4); }, true);
    item("Back", 8, row(5), [] { return false; }, [] { tab = 2; }, true);
    item("Select Sound", 3, row(0), [] { return false; }, [] { SelectSound(); }, true);
    item("Play Sound", 3, row(1), [] { return Playing(); }, [] { PlaySelected(); }, true);
    item("Stop Sound", 3, row(2), [] { return false; }, [] { StopSound(); }, true);
    item("Checker Gun", 4, row(3), [] { return checkerGun; }, [] { checkerGun = !checkerGun; if (checkerGun) rigGun = friendGrab = false; }, false);
    item("Check Mods", 4, row(2), [] { return false; }, [] { CheckMods(); }, true);
    item("Leave Room", 4, row(0), [] { return false; }, [] { LeaveRoom(); }, true);
    item("Join Random Room", 4, row(1), [] { return false; }, [] { JoinRandom(); }, true);
    item("Friend Grabber", 5, row(0), [] { return friendGrab; }, [] { friendGrab = !friendGrab; if (friendGrab) rigGun = checkerGun = false; }, false);
    item("Player Can Grab Me", 6, row(0), [] { return allowGrab; }, [] { allowGrab = !allowGrab; }, false);
    item("Player Can Kick Me", 6, row(1), [] { return allowKick; }, [] { allowKick = !allowKick; }, false);
    item("Player Can Troll Me", 6, row(2), [] { return allowTroll; }, [] { allowTroll = !allowTroll; }, false);
    item("Select Player", 7, row(0), [] { return false; }, [] { SelectPlayer(); }, true);
    item("Kick Player", 7, row(1), [] { return false; }, [] { KickPlayer(); }, true);
    item("Screen Shake", 7, row(2), [] { return false; }, [] { TrollPlayer(); }, true);
    kickText = nullptr;
    soundText = nullptr;
    photonText = nullptr;
    sliderText = nullptr;

    petWheel = Quad(root, {contentX, .035f, -.003f}, {.11f, .11f},
                    Mat(RGBA(1, 1, 1), Cached("petwheel", [] { return PetWheelTexture(); }), 3001));
    shadeWheel = Quad(root, {contentX + .05f, .035f, -.003f}, {.09f, .09f},
                      Mat(RGBA(1, 1, 1), Cached("shadewheel", [] { return ShadeWheelTexture(); }), 3001));
    wheel = Quad(root, {contentX, .035f, -.003f}, {.11f, .11f}, Mat(RGBA(1, 1, 1), Cached("wheel", [] { return HueWheel(128); }), 3001));
    track = Quad(root, {contentX, SliderY, -.003f}, {sliderHalf * 2, .012f}, Mat(RGBA(.25f, .27f, .33f), nullptr, 3001));
    fill = Quad(root, {contentX, SliderY, -.0035f}, {.1f, .012f}, Mat(theme, nullptr, 3002));
    handle = Quad(root, {contentX, SliderY, -.004f}, {.014f, .03f}, Mat(RGBA(1, 1, 1), nullptr, 3003));
    shownSpeed = -1;

    busFrame[0] = busFrame[1] = nullptr;
    dots.clear();
    edges.clear();
    planets.clear();
    stars.clear();
    sunQuad = nullptr;
    if (!hold && background == 3 && FN(void, CORE, "Texture2D", "SetPixel", 3).IsValid()) BuildSolar(root);
    if (!hold && !tim && background == 1 && FN(void, CORE, "Texture2D", "SetPixel", 3).IsValid()) BuildConstellation(root);
    if (!hold && !tim && background == 0 && FN(void, CORE, "Texture2D", "SetPixel", 3).IsValid()) {
        busFrame[0] = Quad(root, {0, -.035f, -.0015f}, {.12f, .064f},
                           Mat(RGBA(1, 1, 1), Cached("bus0", [] { return BusTexture(0); }), 3001));
        busFrame[1] = Quad(root, {0, -.035f, -.0015f}, {.12f, .064f},
                           Mat(RGBA(1, 1, 1), Cached("bus1", [] { return BusTexture(1); }), 3001));
    }

    finger = Ball(.022f, theme);
    laser = Line(.006f, theme);
    FN(void, CORE, "LineRenderer", "set_positionCount", 1)[laser.get()](LaserPoints);
    laserDot = pointerStyle == 1 && FN(void, CORE, "Texture2D", "SetPixel", 3).IsValid()
                   ? Quad(root, {0, 0, 0}, {.018f, .028f}, Mat(RGBA(1, 1, 1), Cached("cursor", [] { return CursorTexture(); }), 3200))
                   : Ball(.03f, theme);
    SetActive(panel, false);
    built = true;
}

static void Unbuild() {
    Destroy(panel);
    Destroy(finger);
    if (laser.alive()) Destroy(GOof(laser));
    Destroy(laserDot);
    buttons.clear();
    themed.clear();
    jokerTitle = nullptr;
    lastHover = -1;
    gripped = false;
    built = false;
}

// ---------- game link ----------
static void Track(int node, Obj* t) {
    V3 p{}; Quat q{};
    if (Feature(node, "TryGetFeatureValue_Vector3f", "DevicePosition", &p)) SetLPos(t, p);
    if (Feature(node, "TryGetFeatureValue_Quaternionf", "DeviceRotation", &q)) SetLRot(t, q);
}

using Objects = BNM::Structures::Mono::Array<Obj*>;
static Objects* FindAll(const char* ns, const char* cls) {
    Method<Obj*> findAll = Class(CORE, "Resources").GetMethod("FindObjectsOfTypeAll", {"type"});
    return (Objects*) findAll(TypeOf(ns, cls));
}
static bool Active(Obj* go) { // skips prefabs and disabled objects
    auto m = FN(bool, CORE, "GameObject", "get_activeInHierarchy", 0);
    return go && (!m.IsValid() || m[go]());
}

// The player script is the one with the jump settings. Its object holds the Rigidbody.
static void FindPlayer(Obj* head) {
    if (Now() < nextSearch) return;
    nextSearch = Now() + (boost.alive() ? 15 : 3); // back off if there is no body to find
    static int tries = 0;
    if (!boost.alive() && tries++ < 10) { // stop scanning if the game has no such script
        auto* all = FindAll(CORE, "MonoBehaviour");
        for (int i = 0; all && i < (int) all->GetCapacity(); i++) {
            Obj* mb = all->GetData()[i];
            if (!mb) continue;
            Class c(mb);
            if (c.GetField("jumpMultiplier").GetInfo() && c.GetField("maxJumpSpeed").GetInfo() && Active(GOof(mb))) {
                boost = mb;
                origJump = origMax = -1;
                Step("player script found");
                break;
            }
        }
    }
    if (body.alive()) return;
    if (boost.alive()) body = GetComp(GOof(boost), CORE, "Rigidbody");
    if (!body.alive()) { // otherwise take the moving Rigidbody closest to the head
        auto* all = FindAll(CORE, "Rigidbody");
        V3 h = Pos(head);
        float best = 9; // within 3 metres
        for (int i = 0; all && i < (int) all->GetCapacity(); i++) {
            Obj* rb = all->GetData()[i];
            if (!rb || !Active(GOof(rb))) continue;
            auto kinematic = FN(bool, CORE, "Rigidbody", "get_isKinematic", 0);
            if (kinematic.IsValid() && kinematic[rb]()) continue;
            V3 p = Pos(CompTF(rb));
            float d = (p.x - h.x) * (p.x - h.x) + (p.y - h.y) * (p.y - h.y) + (p.z - h.z) * (p.z - h.z);
            if (d < best) { best = d; body = rb; }
        }
    }
    Step(body.alive() ? "player body found" : "no player body: fly and long arms unavailable");
}

static bool Tick() {
    Obj* head = Head();
    static bool noCamera = false;
    if (!head) {
        if (!noCamera) { noCamera = true; Step("waiting: no camera found"); }
        return false;
    }
    if (!body.alive() || !boost.alive()) FindPlayer(head);
    // Controller proxies, parented to the camera's parent so they share tracking space.
    if (!leftHand.alive()) { leftHand = TF(NewGO("IM_Left")); handParent = nullptr; }
    if (!rightHand.alive()) { rightHand = TF(NewGO("IM_Right")); handParent = nullptr; }
    Obj* parent = FN(Obj*, CORE, "Transform", "get_parent", 0)[head]();
    if (parent != handParent.get()) {
        handParent = parent;
        SetParent(leftHand, parent);
        SetParent(rightHand, parent);
    }
    Track(LeftHand, leftHand);
    Track(RightHand, rightHand);
    return true;
}

static bool Active(Obj* go);
static bool MinePhoton(Obj* go) {
    Class view("Photon.Pun", "PhotonView");
    if (!view) return false;
    Obj* pv = GetComp(go, "Photon.Pun", "PhotonView");
    Method<bool> isMine = view.GetMethod("get_IsMine", 0);
    return pv && isMine.IsValid() && isMine[pv]();
}

// Your visible rig: your networked one in a room, otherwise the active offline one.
static Obj* GetRig(bool search) {
    Obj* current = rig;
    if (!search) return current;
    const bool stale = !current || !Active(GOof(current));
    if (!stale) return current; // only search again once it is gone or switched off
    if (Now() < nextRigSearch) return nullptr;
    nextRigSearch = Now() + 3;
    Method<Obj*> findAll = Class(CORE, "Resources").GetMethod("FindObjectsOfTypeAll", {"type"});
    auto* all = (BNM::Structures::Mono::Array<Obj*>*) findAll(TypeOf(CORE, "MonoBehaviour"));
    Obj* best = nullptr;
    int bestScore = 0, seen = 0;
    static int reports = 0;
    const bool report = reports < 2;
    for (int i = 0; all && i < (int) all->GetCapacity(); i++) {
        Obj* mb = all->GetData()[i];
        if (!mb || std::string_view(mb->klass->name) != "VRRig") continue;
        Obj* go = GOof(mb);
        Field<bool> field = Class(mb).GetField("isOfflineVRRig");
        const bool offline = field.GetInfo() && field[mb].Get();
        const bool active = Active(go), mine = active && MinePhoton(go);
        const int score = !active ? 0 : mine ? 3 : offline ? 2 : 0;
        if (report && seen++ < 12) {
            Str* name = FN(Str*, CORE, "Object", "get_name", 0)[go]();
            std::string line = "rig " + (name ? name->str() : std::string("?")) + ": active=" + (active ? "yes" : "no")
                + " offline=" + (offline ? "yes" : "no") + " mine=" + (mine ? "yes" : "no");
            Step(line.c_str());
        }
        if (score > bestScore) { bestScore = score; best = mb; }
    }
    if (report) { reports++; Step(best ? "using a visible rig" : "no visible rig of yours found"); }
    if (current && current != best) FN(void, CORE, "Behaviour", "set_enabled", 1)[current](true);
    rig = best;
    return best;
}
static void Enable(Obj* behaviour, bool v) { FN(void, CORE, "Behaviour", "set_enabled", 1)[behaviour](v); }

// ---------- menu update ----------
// The beam still starts at your hand and ends where you aim; only the middle sways, in 3D.
static void CurveLaser(V3 o, V3 end) {
    V3 d{end.x - o.x, end.y - o.y, end.z - o.z};
    auto unit = [](V3 v) {
        float n = std::max(.001f, std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z));
        return V3{v.x / n, v.y / n, v.z / n};
    };
    V3 side = unit({d.z, 0, -d.x});
    V3 up = unit({d.y * side.z - d.z * side.y, d.z * side.x - d.x * side.z, d.x * side.y - d.y * side.x});
    const float time = Now() * 3;
    for (int i = 0; i < LaserPoints; i++) {
        const float u = i / (LaserPoints - 1.f), size = std::sin(Pi * u); // zero at both ends
        const float a = .055f * size * std::sin(time + u * 4), b = .03f * size * std::cos(time + u * 4);
        LinePoint(laser, i, {o.x + d.x * u + side.x * a + up.x * b, o.y + d.y * u + side.y * a + up.y * b,
                             o.z + d.z * u + side.z * a + up.z * b});
    }
}
static V3 followAt, followFwd, followUp; // stored relative to the left hand
static void FaceHead();
static void ImGuiFollow() {
    V3 p = Pos(leftHand), f = Fwd(leftHand), r = Rgt(leftHand);
    V3 u{f.y * r.z - f.z * r.y, f.z * r.x - f.x * r.z, f.x * r.y - f.y * r.x};
    auto toHand = [&](V3 v) {
        return V3{v.x * r.x + v.y * r.y + v.z * r.z, v.x * u.x + v.y * u.y + v.z * u.z, v.x * f.x + v.y * f.y + v.z * f.z};
    };
    auto toWorld = [&](V3 v) {
        return V3{r.x * v.x + u.x * v.y + f.x * v.z, r.y * v.x + u.y * v.y + f.y * v.z, r.z * v.x + u.z * v.y + f.z * v.z};
    };
    if (!followSet) { // start above the hand, facing you
        followSet = true;
        V3 h = Pos(Head()), at{p.x, p.y + .26f, p.z};
        followAt = toHand({0, .26f, 0});
        followFwd = toHand({at.x - h.x, at.y - h.y, at.z - h.z});
        followUp = toHand({0, 1, 0});
    }
    V3 o = toWorld(followAt);
    SetPos(TF(panel), {p.x + o.x, p.y + o.y, p.z + o.z});
    SetRot(TF(panel), Look(toWorld(followFwd), toWorld(followUp)));
}
// The holdable menu is fixed to the left controller, so it turns and tilts with your wrist.
static V3 holdAt, holdFwd, holdUp;    // stored relative to the left hand
static void HoldInHand() {
    V3 p = Pos(leftHand), f = Fwd(leftHand), r = Rgt(leftHand);
    V3 u{f.y * r.z - f.z * r.y, f.z * r.x - f.x * r.z, f.x * r.y - f.y * r.x};
    auto dot = [](V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; };
    auto toHand = [&](V3 v) { return V3{dot(v, r), dot(v, u), dot(v, f)}; };
    auto toWorld = [&](V3 v) {
        return V3{r.x * v.x + u.x * v.y + f.x * v.z, r.y * v.x + u.y * v.y + f.y * v.z, r.z * v.x + u.z * v.y + f.z * v.z};
    };
    if (!gripped) { // face your eyes from the palm, then stay locked to the hand
        gripped = true;
        menuSlide = 0;
        V3 h = Pos(Head());
        const float reach = (p.x - h.x) * (p.x - h.x) + (p.y - h.y) * (p.y - h.y) + (p.z - h.z) * (p.z - h.z);
        if (reach < .01f || reach > 2.25f) gripped = false; // controller not tracked yet: try again next frame
        holdFwd = toHand({p.x - h.x, p.y + .15f - h.y, p.z - h.z});
        holdUp = toHand({0, 1, 0});
    }
    V3 fwd = toWorld(holdFwd), up = toWorld(holdUp);
    V3 side{up.y * fwd.z - up.z * fwd.y, up.z * fwd.x - up.x * fwd.z, up.x * fwd.y - up.y * fwd.x};
    auto unit = [](V3 v) {
        float n = std::max(.001f, std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z));
        return V3{v.x / n, v.y / n, v.z / n};
    };
    side = unit(side);
    V3 top = unit({fwd.y * side.z - fwd.z * side.y, fwd.z * side.x - fwd.x * side.z, fwd.x * side.y - fwd.y * side.x});
    const float scale = verityStyle ? .62f : .76f;
    // ox, oy: where the menu's centre sits compared with your palm, in menu units.
    float ox = 0;
    if (CustomStyle()) {
        menuSlide += ((tab >= 0 ? .08f : 0) - menuSlide) * std::min(1.f, Delta() * 10); // slide left when a list is open
        ox = .092f - menuSlide;
    }
    // Centre the menu on the palm, lifted a little towards your eyes so the hand sits behind it.
    if (eicStyle || timStyle) { // this one stands above your hand, so your fingers stay out of it
        const float above = panelH / 2 * scale + .06f;
        SetPos(TF(panel), {p.x + top.x * above, p.y + top.y * above, p.z + top.z * above});
        SetRot(TF(panel), Look(fwd, up));
        return;
    }
    const float lift = .045f;
    V3 n = unit(fwd);
    V3 palm{p.x - f.x * .02f - n.x * lift, p.y - f.y * .02f - n.y * lift, p.z - f.z * .02f - n.z * lift};
    SetPos(TF(panel), {palm.x + side.x * ox * scale, palm.y + side.y * ox * scale, palm.z + side.z * ox * scale});
    SetRot(TF(panel), Look(fwd, up));
}

static void FaceHead() {
    V3 p = Pos(TF(panel)), h = Pos(Head());
    SetRot(TF(panel), Look({p.x - h.x, p.y - h.y, p.z - h.z}, {0, 1, 0}));
}

static void UpdateSlider(V3 lp, bool drag) {
    if (drag && std::fabs(lp.x - contentX) < sliderHalf + .03f && std::fabs(lp.y - SliderY) < .03f) {
        float t = std::clamp((lp.x - contentX + sliderHalf) / (sliderHalf * 2), 0.f, 1.f);
        flySpeed = std::round(SpeedMin + (SpeedMax - SpeedMin) * t);
    }
    float v = (flySpeed - SpeedMin) / (SpeedMax - SpeedMin);
    float w = std::max(.001f, sliderHalf * 2 * v);
    SetScale(TF(fill), {w, .012f, 1});
    SetLPos(TF(fill), {contentX - sliderHalf + w / 2, SliderY, -.0035f});
    Tint(fill, theme);
    SetLPos(TF(handle), {contentX - sliderHalf + sliderHalf * 2 * v, SliderY, -.004f});
    if (shownSpeed != (int) flySpeed || !sliderText.alive()) {
        shownSpeed = (int) flySpeed;
        Destroy(sliderText);
        sliderText = Text(TF(panel), "Fly speed: " + std::to_string(shownSpeed), {contentX, SliderY + .028f, -.005f}, .0018f);
    }
}

static void UpdateMenu() {
    bool trigDown = Trigger(RightHand) > .5f, trigPressed = trigDown && !prevTrig;
    prevTrig = trigDown;
    pointerOnMenu = false;

    SetActive(finger, menuOpen && holdableStyle);
    SetActive(GOof(laser), menuOpen && !holdableStyle && pointerStyle == 0);
    SetActive(laserDot, menuOpen && !holdableStyle);
    if (!menuOpen) gripped = followSet = false;
    if (!menuOpen) return;

    if (holdableStyle) {
        if (!turningDisc) HoldInHand();
    } else if (imguiFollow) { // copies every move and turn of your left hand
        ImGuiFollow();
    } else if (!stillMenu) { // follow the left hand
        V3 l = Pos(leftHand);
        SetPos(TF(panel), {l.x, l.y + .26f, l.z});
        FaceHead();
    }

    theme = Theme();
    const bool ringMenu = verityStyle && holdableStyle;
    if (ringMenu) {
        const Col dark = RGBA(theme.r * .62f, theme.g * .62f, theme.b * .62f);
        Tint(verityFace, theme);
        Tint(verityRim, dark);
        Tint(veritySideDepth, dark);
        Tint(veritySide, theme);
    }
    // Verity's edges stay black under Rainbow Menu so they show up on the coloured face.
    const bool recolour = lineMode || rainbowLines;
    const Col lineCol = LineShaded(LineColour());
    for (auto& r : themed) Tint(r, recolour ? lineCol : LineShaded(HSV(.61f, .85f, .95f)));
    for (auto& o : outlines) Tint(o.quad, recolour ? lineCol : LineShaded(o.normal));
    for (auto& f : fills) Tint(f.quad, Shaded(RGBA(theme.r * f.shade, theme.g * f.shade, theme.b * f.shade, 1)));
    for (int i = 0; i < 8; i++) if (sections[i].alive()) SetActive(sections[i], tab == i);
    Tint(finger, theme);
    SetColor(MatOf(laser), theme);
    if (pointerStyle == 0) Tint(laserDot, theme);
    for (Obj* o : {(Obj*) track, (Obj*) fill, (Obj*) handle}) SetActive(o, tab == 15);
    SetActive(wheel, tab == 16 || tab == 10); // 16: menu colour, 10: outline colour
    SetActive(shadeWheel, tab == 16 || tab == 10);
    // on the Wheels page the two sit side by side
    const float wheelX = tab == 16 ? contentX - .05f : contentX;
    const float wheelSize = tab == 16 ? .09f : .11f;
    SetLPos(TF(wheel), {wheelX, .035f, -.003f});
    SetScale(TF(wheel), {wheelSize, wheelSize, 1});
    SetActive(petWheel, tab == 14);
    if (sliderText.alive()) SetActive(sliderText, tab == 15);

    V3 lp{999, 999, 0};
    bool nearPlane = false, clickNow, dragNow;
    V3 o = Pos(rightHand), d = Fwd(rightHand);
    if (holdableStyle) {
        V3 tip{o.x + d.x * .06f, o.y + d.y * .06f, o.z + d.z * .06f};
        SetPos(TF(finger), tip);
        lp = ToLocal(TF(panel), tip);
        nearPlane = lp.z > -.05f && lp.z < .025f;
        clickNow = true;
        dragNow = nearPlane;
    } else {
        V3 n = Fwd(TF(panel)), c = Pos(TF(panel));
        V3 end{o.x + d.x * 2, o.y + d.y * 2, o.z + d.z * 2};
        float denom = d.x * n.x + d.y * n.y + d.z * n.z;
        if (std::fabs(denom) > 1e-5f) {
            float t = ((c.x - o.x) * n.x + (c.y - o.y) * n.y + (c.z - o.z) * n.z) / denom;
            if (t > 0 && t < 5) {
                end = {o.x + d.x * t, o.y + d.y * t, o.z + d.z * t};
                lp = ToLocal(TF(panel), end);
                lp.z = 0;
                nearPlane = true;
            }
        }
        if (pointerStyle == 0) CurveLaser(o, end);
        SetPos(TF(laserDot), end);
        if (pointerStyle == 1 && laserDot.alive()) SetRot(TF(laserDot), Look(Fwd(TF(panel)), {0, 1, 0}));
        pointerOnMenu = nearPlane && std::fabs(lp.x) < panelW / 2 && std::fabs(lp.y) < panelH / 2;
        clickNow = trigPressed;
        dragNow = trigDown && nearPlane;
    }

    if (sideRoot.alive()) SetActive(sideRoot, tab >= 0);
    if (discRoot.alive()) {
        const float tL = Trigger(LeftHand), tR = Trigger(RightHand);
        const bool gL = Btn(LeftHand, "GripButton"), gR = Btn(RightHand, "GripButton");
        const bool squeezeL = tL > .2f || gL, squeezeR = tR > .2f || gR; // trigger or grip
        const V3 left = ToLocal(TF(panel), Pos(leftHand)), right = ToLocal(TF(panel), Pos(rightHand));
        const bool near = right.x * right.x + right.y * right.y + right.z * right.z < .36f;
        static float lastLeft = 0, lastLog = 0;
        const float aL = std::atan2(left.y, left.x), aR = std::atan2(right.y, right.x);
        if (!(squeezeL && squeezeR)) turningDisc = false;
        else if (!turningDisc && near) {
            turningDisc = true;
            lastGrabAngle = aR;
            lastLeft = aL;
            Haptic();
            Step("spin started");
        }
        if (turningDisc) {
            // Turn with whichever hand moved more, so one hand or a two-handed steer both work.
            auto wrap = [](float d) { return std::remainder(d, 2 * Pi); };
            const float dR = wrap(aR - lastGrabAngle), dL = wrap(aL - lastLeft);
            const bool leftCounts = left.x * left.x + left.y * left.y > .01f; // ignore jitter near the centre
            discSpin = wrap(discSpin + (leftCounts && std::fabs(dL) > std::fabs(dR) ? dL : dR));
            lastGrabAngle = aR;
            lastLeft = aL;
            nearPlane = dragNow = false; // no button presses while turning
            pointerOnMenu = true;        // and don't fly with that trigger
        } else if (near) { // spare way to turn it: right stick left or right
            const float x = Stick(RightHand).x;
            if (std::fabs(x) > .5f) discSpin = std::remainder(discSpin - x * 2.5f * Delta(), 2 * Pi);
        }
        SetLRot(TF(discRoot), Spin(discSpin));
        if ((squeezeL || squeezeR) && !turningDisc && Now() - lastLog > 2) {
            lastLog = Now();
            char line[160];
            std::snprintf(line, sizeof line, "spin waiting: L trigger %.1f grip %d, R trigger %.1f grip %d, near %d",
                          tL, gL, tR, gR, near);
            Step(line);
        }
    }
    if (!holdableStyle) {
        DriveBus();
        UpdateConstellation({lp.x, lp.y}, nearPlane);
        UpdateSolar();
    }
    // ImGui swirl: spins in and grows for a moment after opening.
    static bool swirling = false;
    const float sinceOpen = Now() - openedAt;
    if (!holdableStyle && (sinceOpen < .8f || swirling)) {
        swirling = sinceOpen < .8f;
        const float left = 1 - std::clamp(sinceOpen / .8f, 0.f, 1.f), eased = 1 - left * left * left;
        if (stillMenu && !imguiFollow) FaceHead(); // start from a clean facing each frame
        const Quat q = Rot(TF(panel));
        const float a = left * left * 4 * Pi, sn = std::sin(a / 2), cs = std::cos(a / 2); // two turns
        Quat turned{};
        turned.x = q.x * cs + q.y * sn;
        turned.y = q.y * cs - q.x * sn;
        turned.z = q.z * cs + q.w * sn;
        turned.w = q.w * cs - q.z * sn;
        SetRot(TF(panel), turned);
        const float grow = PanelScale * std::max(.04f, eased);
        SetScale(TF(panel), {grow, grow, grow});
    }
    {
        static Ref popup;
        static std::string shown;
        const bool show = Now() < noticeUntil;
        if (show && (shown != notice || !popup.alive())) {
            if (popup.alive()) Destroy(popup);
            shown = notice;
            popup = NewGO("notice");
            SetParent(TF(popup), TF(panel));
            SetLPos(TF(popup), {0, panelH / 2 + .075f, 0});
            Quad(TF(popup), {0, 0, -.001f}, {.46f, .045f}, Mat(RGBA(0, 0, 0, .9f), nullptr, 3050));
            const Col before = textColor;
            textColor = RGBA(1, 1, 1);
            Text(TF(popup), shown, {0, 0, -.004f}, .0016f);
            textColor = before;
        }
        if (popup.alive()) SetActive(popup, show);
    }
    int hovering = -1;
    for (auto& b : buttons) {
        const int index = (int) (&b - buttons.data());
        bool visible = b.tab == -1 || b.tab == tab || (b.tab == -4 && column == 0) || (b.tab == -5 && column == 1)
            || (b.tab == -7 && column == 2) || (b.tab == -8 && column != 1);
        SetActive(b.go, visible);
        if (!visible) continue;
        float px = lp.x, py = lp.y;
        if (discRoot.alive() && (b.tab == -1 || b.tab == -4 || b.tab == -7 || b.tab == -8)) { // undo the disc's turn first
            px = lp.x * std::cos(discSpin) + lp.y * std::sin(discSpin);
            py = lp.y * std::cos(discSpin) - lp.x * std::sin(discSpin);
        }
        const float cs = std::cos(b.angle), sn = std::sin(b.angle);
        const float ox = px - b.pos.x, oy = py - b.pos.y;
        bool hover = nearPlane && std::fabs(ox * cs + oy * sn) < b.size.x / 2 && std::fabs(oy * cs - ox * sn) < b.size.y / 2;
        const bool on = b.on();
        const Col hoverCol = RGBA(1, 1, 1, .12f), clear = RGBA(0, 0, 0, 0);
        if (b.kind == 0) Tint(b.quad, on ? theme : hover ? hoverCol : clear);
        else Tint(b.quad, hover ? hoverCol : clear);
        if (b.kind == 1) {
            Tint(b.pill, on ? theme : RGBA(.25f, .27f, .33f));
            SetLPos(TF(b.knob), {-b.size.x / 2 + (on ? .038f : .018f), 0, -.002f});
        } else if (b.kind == 2) Tint(b.pill, on ? RGBA(1, 1, 1) : theme);
        else if (b.kind == 6) Tint(b.quad, Shaded(on ? RGBA(.25f, .75f, 1, .95f) : hover ? RGBA(.35f, .65f, .85f, .95f) : RGBA(.18f, .48f, .68f, .9f)));
        else if (b.kind == 5 && verityStyle) Tint(b.quad, on ? RGBA(1, 1, 1) : hover ? RGBA(theme.r * .5f + .5f, theme.g * .5f + .5f, theme.b * .5f + .5f) : theme);
        else if (b.kind == 5) {
            const float k = on ? .85f : hover ? .45f : .12f;
            Tint(b.quad, Shaded(RGBA(theme.r * k, theme.g * k, theme.b * k)));
        }
        else if (b.kind >= 3) { // holdable menu: solid blocks, lighter when selected
            float k = on ? .9f : .55f;
            Col block = RGBA(theme.r * k, theme.g * k, theme.b * k);
            if (hover) block = RGBA(block.r + (1 - block.r) * .25f, block.g + (1 - block.g) * .25f, block.b + (1 - block.b) * .25f);
            Tint(b.quad, Shaded(block));
            if (b.kind == 4) Tint(b.pill, on ? RGBA(1, 1, 1) : RGBA(theme.r * .35f, theme.g * .35f, theme.b * .35f));
        }
        if (hover) hovering = index;
        // Finger: press once when it arrives. Pointer: press on each trigger pull.
        if (hover && clickNow && (!holdableStyle || index != lastHover) && Now() - lastPress > .3f) {
            lastPress = Now();
            b.press();
            if (notifications && Describe(b.label)) { notice = Describe(b.label); noticeUntil = Now() + 3; }
            Haptic();
            if (menuOpen) PlayUi(pointerStyle == 1 ? 3 : 2); // closing has its own sound
        }
    }

    lastHover = hovering;

    if (jokerFont && (jokerPage != tab || !jokerTitle.alive())) {
        jokerPage = tab;
        Destroy(jokerTitle);
        jokerTitle = NewGO("jokerTitle");
        SetParent(TF(jokerTitle), TF(panel));
        SetLPos(TF(jokerTitle), {0, 0, 0});
        Obj* backing = Quad(TF(jokerTitle), {0, .192f, -.001f}, {.33f, .05f}, Mat(RGBA(0, 0, 0), nullptr, 3001));
        (void) backing;
        Text(TF(jokerTitle), "incrediblystupid.client", {-.035f, .19f, -.004f}, .0015f);
        textColor = theme;
        Text(TF(jokerTitle), "[" + std::to_string(tab < 0 ? 1 : tab == 11 ? 10 : tab + 2) + "]", {.09f, .19f, -.004f}, .0031f);
        textColor = RGBA(1, 1, 1);
    }

    if (tab == 14 && dragNow) { // angle picks the colour, distance from the middle picks how strong
        const float dx = lp.x - contentX, dy = lp.y - .035f, r = std::sqrt(dx * dx + dy * dy);
        if (r < .065f) {
            petHue = std::fmod(std::atan2(dy, dx) / (2 * Pi) + 1, 1.f);
            petSat = std::clamp(r / .055f, 0.f, 1.f);
        }
    }

    if (tab == 10 && dragNow) {
        const float dx = lp.x - (contentX + .075f), dy = lp.y - .035f, r = std::sqrt(dx * dx + dy * dy);
        if (r > .018f && r < .05f) lineShade = .8f * dy / r;
    }
    SetLPos(TF(shadeWheel), {contentX + (tab == 10 ? .075f : .05f), .035f, -.003f});
    if (tab == 16 && dragNow) {
        const float dx = lp.x - (contentX + .05f), dy = lp.y - .035f, r = std::sqrt(dx * dx + dy * dy);
        if (r > .018f && r < .05f) menuShade = .6f * dy / r;
    }
    if ((tab == 16 || tab == 10) && dragNow) {
        float dx = lp.x - wheelX, dy = lp.y - .035f, r = std::sqrt(dx * dx + dy * dy), outer = wheelSize / 2;
        if (r < outer * 1.1f && r > outer * .4f) {
            float picked = std::fmod(std::atan2(dy, dx) / (2 * Pi) + 1, 1.f);
            if (tab == 10) { lineHue = picked; lineMode = true; rainbowLines = false; }
            else {
                rainbowMenu = false; // picking a colour stops the rainbow
                (!holdableStyle ? hue : jokerFont ? jokerHue : verityStyle ? verityHue : eicStyle ? eicHue : holdHue) = picked;
            }
        }
    }
    if (tab == 15) UpdateSlider(lp, dragNow);

    // Name of the picked sound, redrawn only when it changes.
    if (tab == 3 && (shownStatus != soundStatus || !soundText.alive())) {
        shownStatus = soundStatus;
        Destroy(soundText);
        soundText = Text(TF(panel), shownStatus, {contentX, -.085f, -.005f}, .0015f);
    }
    if (soundText.alive()) SetActive(soundText, tab == 3);
    if (tab == 4 && (shownPhoton != photonStatus || !photonText.alive())) {
        shownPhoton = photonStatus;
        Destroy(photonText);
        photonText = Text(TF(panel), shownPhoton, {contentX, -.085f, -.005f}, .0015f);
    }
    if (photonText.alive()) SetActive(photonText, tab == 4);
    if (tab == 7 && (shownKick != kickStatus || !kickText.alive())) {
        shownKick = kickStatus;
        Destroy(kickText);
        kickText = Text(TF(panel), shownKick, {contentX, -.085f, -.005f}, .0017f);
    }
    if (kickText.alive()) SetActive(kickText, tab == 7);
}

// ---------- mods ----------
static void Plat(Ref& plat, int node, Obj* hand) {
    bool grip = platforms && Btn(node, "GripButton");
    if (grip && !plat.alive()) {
        plat = Primitive(3); // Cube
        SetScale(TF(plat), {.03f, .3f, .4f});
        SetPos(TF(plat), Pos(hand));
        SetRot(TF(plat), Rot(hand));
        Tint(plat, theme);
    } else if (!grip && plat.alive()) { Destroy(plat); plat = nullptr; }
}

// Straight when you aim where you look; bends when you aim off to a side. The bend eases in.
static void GunBeam(Obj* line, V3 o, V3 end, V3& bend) {
    V3 look = Fwd(Head());
    V3 d{end.x - o.x, end.y - o.y, end.z - o.z};
    const float half = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) / 2;
    const V3 want{look.x * half - d.x / 2, look.y * half - d.y / 2, look.z * half - d.z / 2};
    const float ease = std::min(1.f, Delta() * 8);
    bend = {bend.x + (want.x - bend.x) * ease, bend.y + (want.y - bend.y) * ease, bend.z + (want.z - bend.z) * ease};
    const V3 mid{o.x + d.x / 2 + bend.x, o.y + d.y / 2 + bend.y, o.z + d.z / 2 + bend.z};
    for (int i = 0; i < LaserPoints; i++) {
        const float u = i / (LaserPoints - 1.f), a = (1 - u) * (1 - u), b = 2 * u * (1 - u), c = u * u;
        LinePoint(line, i, {a * o.x + b * mid.x + c * end.x, a * o.y + b * mid.y + c * end.y, a * o.z + b * mid.z + c * end.z});
    }
}

static void ClearGun() {
    if (gunLine.alive()) Destroy(GOof(gunLine));
    Destroy(gunBall);
    gunLine = nullptr;
    gunBall = nullptr;
}

// The rig mods only say WHERE the rig should be; ApplyRig() below does the holding and releasing.
static bool gunPlaced = false, ghostStill = false;
static V3 gunSpot, ghostSpot;
static Quat ghostTurn;

static void RigGun() {
    Obj* r = GetRig(rigGun);
    gunActive = false;
    if (!rigGun) gunPlaced = false; // turning Rig Gun off is what brings the rig back
    if (!r || !rigGun || !Btn(RightHand, "GripButton")) { ClearGun(); return; }

    V3 o = Pos(rightHand), d = Fwd(rightHand);
    Hit hit{};
    static Method<bool> raycast = Class(CORE, "Physics").GetMethod("Raycast", {"origin", "direction", "hitInfo", "maxDistance"});
    if (!raycast(o, d, &hit, 100.f)) return;
    if (!gunLine.alive()) {
        gunLine = Line(.015f, theme);
        FN(void, CORE, "LineRenderer", "set_positionCount", 1)[gunLine.get()](LaserPoints);
        gunBall = Ball(.12f, theme);
    }
    SetColor(MatOf(gunLine), theme);
    static V3 gunBend{};
    GunBeam(gunLine, o, hit.point, gunBend);
    SetPos(TF(gunBall), hit.point);
    Tint(gunBall, theme);
    gunActive = Trigger(RightHand) > .5f;
    if (gunActive) { gunSpot = {hit.point.x, hit.point.y + .5f, hit.point.z}; gunPlaced = true; }
}

// ---------- face and chest pieces that aren't part of the rig's own object ----------
struct Part { Ref t, parent; V3 pos; Quat rot; };
static std::vector<Part> parts;
static Ref heldRig;

static void ReleaseParts() {
    for (auto& part : parts) {
        if (part.t.alive()) {
            FN(void, CORE, "Transform", "SetParent", 2)[part.t.get()](part.parent.get(), false);
            SetLPos(part.t, part.pos);
            SetLRot(part.t, part.rot);
        }
        part.t = nullptr;
        part.parent = nullptr;
    }
    parts.clear();
}
// Attach the loose face/chest renderers to the rig so they travel with it.
// Some face/belly/cosmetic pieces load in late, well after the rig itself is found, so this
// is run again and again for as long as a mod holds the rig, not just once.
static void GrabParts(Obj* r) {
    Obj* rigT = CompTF(r);
    BNM::MonoType* rigType = Class(r).GetMonoType();
    auto parentOf = FN(Obj*, CORE, "Transform", "get_parent", 0);
    Method<Obj*> component = Class(CORE, "Component").GetMethod("GetComponent", {"type"});
    auto* all = FindAll(CORE, "Renderer");
    V3 at = Pos(rigT);
    const float reach2 = 4.f; // 2 metres: looser than before, since late-loading pieces can sit further out at first
    for (int i = 0; all && i < (int) all->GetCapacity() && parts.size() < 24; i++) {
        Obj* rend = all->GetData()[i];
        if (!rend || !Active(GOof(rend))) continue;
        Obj* t = CompTF(rend);
        bool already = false; // skip anything we are already holding
        for (auto& part : parts) already = already || part.t.get() == t;
        if (already) continue;
        Str* name = FN(Str*, CORE, "Object", "get_name", 0)[t]();
        std::string n = name ? name->str() : "";
        std::string low = n;
        std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return std::tolower(c); });
        bool wanted = false;
        for (const char* key : {"face", "chest", "belly", "mouth", "eye", "head", "cosmetic", "skin", "body", "shirt", "hat", "overlay"})
            wanted = wanted || low.find(key) != std::string::npos;
        if (!wanted) continue;
        V3 p = Pos(t);
        if ((p.x - at.x) * (p.x - at.x) + (p.y - at.y) * (p.y - at.y) + (p.z - at.z) * (p.z - at.z) > reach2) continue;
        bool skip = false; // already under this rig, or belongs to somebody else's rig
        for (Obj* up = t; up && !skip; up = parentOf[up]())
            skip = up == rigT || (component.IsValid() && component[up](rigType) != nullptr);
        if (skip) continue;
        parts.emplace_back();
        Part& part = parts.back();
        part.t = t;
        part.parent = parentOf[t]();
        part.pos = FN(V3, CORE, "Transform", "get_localPosition", 0)[t]();
        part.rot = FN(Quat, CORE, "Transform", "get_localRotation", 0)[t]();
        FN(void, CORE, "Transform", "SetParent", 2)[t](rigT, true);
        Step(("rig piece moved with the body: " + n).c_str());
    }
}

// Decides which rig mod is in charge. Priority: invis, ghost, aiming the gun, orbit, gun placement.
static void ApplyRig() {
    static bool prevA = false;
    const bool a = Btn(RightHand, "PrimaryButton");
    Obj* r = GetRig(invisMonke || ghostMonke || orbitRig || gunPlaced);
    if (!ghostMonke) ghostStill = false;
    else if (a && !prevA && r) { // A: freeze where it is now, A again: come back
        ghostStill = !ghostStill;
        if (ghostStill) {
            ghostSpot = Pos(CompTF(r));
            ghostTurn = Rot(CompTF(r));
        }
    }
    prevA = a;

    const bool shaking = Now() < shakeUntil;
    const bool hold = r && (invisMonke || ghostStill || orbitRig || gunPlaced || shaking);
    if (heldRig.get() && (!hold || heldRig.get() != r)) { // let go: the game takes the rig back
        ReleaseParts();
        if (heldRig.alive()) Enable(heldRig, true);
        heldRig = nullptr;
    }
    if (!hold) return;
    static float nextGrab = 0;
    if (!heldRig.get()) { heldRig = r; nextGrab = 0; }
    if (Now() > nextGrab) { nextGrab = Now() + .5f; GrabParts(r); } // catch anything that loaded in late
    Enable(r, false);
    moveRig = true;
    if (invisMonke) {
        V3 h = Pos(Head());
        rigPos = {h.x, h.y - 500, h.z};
    } else if (ghostStill) {
        rigPos = ghostSpot;
        rigRot = ghostTurn;
        turnRig = true;
    } else if (orbitRig && !gunActive) {
        orbitAngle = std::fmod(orbitAngle + OrbitSpeed * Delta(), 360.f);
        const float angle = orbitAngle * Pi / 180;
        V3 h = Pos(Head());
        rigPos = {h.x + std::cos(angle) * OrbitRadius, h.y + OrbitHeight, h.z + std::sin(angle) * OrbitRadius};
        rigRot = Look({-std::sin(angle), 0, std::cos(angle)}, {0, 1, 0});
        turnRig = true;
    } else if (gunPlaced) rigPos = gunSpot;
    else { // screen shake: a brief harmless wobble of the rig's own head
        V3 base = Pos(CompTF(r));
        const float t = (shakeUntil - Now()) * 24;
        rigPos = {base.x + .05f * std::sin(t), base.y + .03f * std::sin(t * 1.7f), base.z + .05f * std::cos(t * 1.3f)};
    }
}

static void Gravity(bool v);
static void Velocity(V3 v);

// ---------- opt-in grabbing ----------
// Each player only ever moves THEMSELVES. The grabber publishes where they are aiming;
// your own game follows it only while "Player Can Grab Me" is on.
static Obj* LocalPlayer() {
    Class net("Photon.Pun", "PhotonNetwork");
    if (!net) return nullptr;
    Method<Obj*> get = net.GetMethod("get_LocalPlayer", 0);
    return get.IsValid() ? get() : nullptr;
}
static int Actor(Obj* player) {
    Method<int> get = Class("Photon.Realtime", "Player").GetMethod("get_ActorNumber", 0);
    return player && get.IsValid() ? get[player]() : -1;
}
static void SetProp(const char* key, const std::string& value) {
    Obj* me = LocalPlayer();
    Class table("ExitGames.Client.Photon", "Hashtable");
    if (!me || !table || !InRoom()) return;
    Obj* hash = table.CreateNewInstance();
    Method<void> ctor = table.GetMethod(".ctor", 0);
    Method<void> put = table.GetMethod("set_Item", 2);
    Method<bool> send = Class("Photon.Realtime", "Player").GetMethod("SetCustomProperties", 3);
    if (!ctor.IsValid() || !put.IsValid() || !send.IsValid()) {
        static bool told = false;
        if (!told) { told = true; Step("ERROR: cannot set photon properties in this game"); }
        return;
    }
    ctor[hash]();
    put[hash]((Obj*) S(key), (Obj*) S(value));
    send[me](hash, (Obj*) nullptr, (Obj*) nullptr);
}
static std::string GetProp(Obj* player, const char* key) {
    Method<Obj*> props = Class("Photon.Realtime", "Player").GetMethod("get_CustomProperties", 0);
    Class table("ExitGames.Client.Photon", "Hashtable");
    if (!player || !props.IsValid() || !table) return "";
    Obj* hash = props[player]();
    Method<Obj*> get = table.GetMethod("get_Item", 1);
    if (!hash || !get.IsValid()) return "";
    Obj* value = get[hash]((Obj*) S(key));
    return value ? ((Str*) value)->str() : "";
}
static Obj* OwnerOf(Obj* rigScript) {
    Class view("Photon.Pun", "PhotonView");
    if (!view) return nullptr;
    Obj* pv = GetComp(GOof(rigScript), "Photon.Pun", "PhotonView");
    Method<Obj*> owner = view.GetMethod("get_Owner", 0);
    return pv && owner.IsValid() ? owner[pv]() : nullptr;
}

// Runs on the person being grabbed.
static void BeGrabbed() {
    static bool published = false, held = false;
    static float nextCheck = 0, lastChange = 0;
    static std::string lastOrder;
    static V3 goal;
    if (!InRoom()) { published = held = false; return; }
    if (allowGrab != published || Now() > nextCheck) {
        if (allowGrab != published) { published = allowGrab; SetProp("imAllow", allowGrab ? "yes" : "no"); }
    }
    if (!allowGrab) { held = false; return; } // switching it off frees you at once
    if (Now() > nextCheck) {
        nextCheck = Now() + .1f;
        Class net("Photon.Pun", "PhotonNetwork");
        Method<Obj*> others = net.GetMethod("get_PlayerListOthers", 0);
        if (!others.IsValid()) return;
        auto* list = (BNM::Structures::Mono::Array<Obj*>*) others();
        const int mine = Actor(LocalPlayer());
        held = false;
        for (int i = 0; list && i < (int) list->GetCapacity(); i++) {
            std::string order = GetProp(list->GetData()[i], "imGrab");
            int target = 0, count = 0;
            float x, y, z;
            if (std::sscanf(order.c_str(), "%d %d %f %f %f", &target, &count, &x, &y, &z) != 5 || target != mine) continue;
            if (order != lastOrder) { lastOrder = order; lastChange = Now(); }
            if (Now() - lastChange > 1.5f) continue; // grabber stopped sending
            goal = {x, y, z};
            held = true;
            break;
        }
    }
    if (held && body.alive()) {
        V3 h = Pos(Head());
        V3 v{(goal.x - h.x) * 5, (goal.y - h.y) * 5, (goal.z - h.z) * 5};
        float speed = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
        if (speed > 12) v = {v.x * 12 / speed, v.y * 12 / speed, v.z * 12 / speed};
        Gravity(false);
        Velocity(v);
    }
}

// ---------- opt-in kick ----------
// The kicked player's OWN game leaves the room, and only if they switched on "Player Can Kick Me".
static Objects* OtherPlayers() {
    Class net("Photon.Pun", "PhotonNetwork");
    if (!net || !InRoom()) return nullptr;
    Method<Obj*> get = net.GetMethod("get_PlayerListOthers", 0);
    return get.IsValid() ? (Objects*) get() : nullptr;
}
static std::string PlayerName(Obj* player) {
    Method<Obj*> get = Class("Photon.Realtime", "Player").GetMethod("get_NickName", 0);
    Obj* name = get.IsValid() ? get[player]() : nullptr;
    std::string n = name ? ((Str*) name)->str() : "";
    return n.empty() ? "player " + std::to_string(Actor(player)) : n.substr(0, 16);
}
static void SelectPlayer() { // steps through the players who allow kicking OR trolling
    auto* list = OtherPlayers();
    std::vector<Obj*> ok;
    for (int i = 0; list && i < (int) list->GetCapacity(); i++) {
        Obj* player = list->GetData()[i];
        if (GetProp(player, "imKickOk") == "yes" || GetProp(player, "imTrollOk") == "yes") ok.push_back(player);
    }
    if (ok.empty()) { kickActor = -1; kickStatus = "nobody allows kicks or trolls"; return; }
    size_t next = 0;
    for (size_t i = 0; i < ok.size(); i++)
        if (Actor(ok[i]) == kickActor) next = (i + 1) % ok.size();
    kickActor = Actor(ok[next]);
    kickStatus = PlayerName(ok[next]);
}
static float clearKickAt = 0;
static void KickPlayer() {
    auto* list = OtherPlayers();
    for (int i = 0; list && i < (int) list->GetCapacity(); i++) {
        Obj* player = list->GetData()[i];
        if (Actor(player) != kickActor || GetProp(player, "imKickOk") != "yes") continue;
        static int sent = 0;
        SetProp("imKick", std::to_string(kickActor) + " " + std::to_string(++sent));
        clearKickAt = Now() + 2;
        kickStatus = "kick sent";
        return;
    }
    kickStatus = "select a player first";
}
static float clearTrollAt = 0;
static void TrollPlayer() { // a harmless screen shake, only for a player who switched this on
    auto* list = OtherPlayers();
    for (int i = 0; list && i < (int) list->GetCapacity(); i++) {
        Obj* player = list->GetData()[i];
        if (Actor(player) != kickActor || GetProp(player, "imTrollOk") != "yes") continue;
        static int sent = 0;
        SetProp("imTroll", std::to_string(kickActor) + " " + std::to_string(++sent));
        clearTrollAt = Now() + 2;
        kickStatus = "screen shake sent";
        return;
    }
    kickStatus = "select a player who allows trolls";
}
static void KickUpdate() {
    static bool published = false, publishedTroll = false;
    static float nextCheck = 0;
    static bool tagged = false;
    if (!InRoom()) { published = publishedTroll = tagged = false; return; }
    if (!tagged) { tagged = true; SetProp("imMenu", "yes"); } // lets the mod checker recognise this menu
    if (clearKickAt > 0 && Now() > clearKickAt) { clearKickAt = 0; SetProp("imKick", ""); }
    if (clearTrollAt > 0 && Now() > clearTrollAt) { clearTrollAt = 0; SetProp("imTroll", ""); }
    if (allowKick != published) { published = allowKick; SetProp("imKickOk", allowKick ? "yes" : "no"); }
    if (allowTroll != publishedTroll) { publishedTroll = allowTroll; SetProp("imTrollOk", allowTroll ? "yes" : "no"); }
    if (Now() >= nextCheck && allowTroll) { // screen shake runs on its own schedule from allowKick's
        const int mine = Actor(LocalPlayer());
        auto* others = OtherPlayers();
        for (int i = 0; others && i < (int) others->GetCapacity(); i++) {
            int target = 0, count = 0;
            if (std::sscanf(GetProp(others->GetData()[i], "imTroll").c_str(), "%d %d", &target, &count) == 2 && target == mine
                && count != lastTrollCount) {
                lastTrollCount = count;
                shakeUntil = Now() + 1.2f;
            }
        }
    }
    if (!allowKick || Now() < nextCheck) return;
    nextCheck = Now() + .25f;
    auto* list = OtherPlayers();
    const int mine = Actor(LocalPlayer());
    for (int i = 0; list && i < (int) list->GetCapacity(); i++) {
        int target = 0, count = 0;
        if (std::sscanf(GetProp(list->GetData()[i], "imKick").c_str(), "%d %d", &target, &count) == 2 && target == mine) {
            Step("kicked by a player you allowed");
            LeaveRoom();
            return;
        }
    }
}

// ---------- mod checker (read only) ----------
// Reads the properties other players have published. A menu that publishes nothing can't be detected.
static void CheckPlayer(Obj* player);
static void CheckMods() {
    static int next = 0;
    auto* list = OtherPlayers();
    const int count = list ? (int) list->GetCapacity() : 0;
    if (!count) { photonStatus = "no other players"; return; }
    CheckPlayer(list->GetData()[next++ % count]);
}
static void CheckPlayer(Obj* player) {
    Method<Obj*> props = Class("Photon.Realtime", "Player").GetMethod("get_CustomProperties", 0);
    Method<Obj*> text = Class("ExitGames.Client.Photon", "Hashtable").GetMethod("ToString", 0);
    Obj* table = props.IsValid() ? props[player]() : nullptr;
    Obj* dump = table && text.IsValid() ? text[table]() : nullptr;
    if (!dump) { photonStatus = "cannot read this game"; return; }
    const std::string raw = ((Str*) dump)->str();
    std::string low = raw;
    std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return std::tolower(c); });
    const char* found = "no known menu";
    if (low.find("immenu") != std::string::npos) found = "this menu";
    else if (low.find("joker") != std::string::npos || low.find("j0ker") != std::string::npos) found = "joker";
    else if (low.find("void") != std::string::npos) found = "void";
    const std::string name = PlayerName(player).substr(0, 12);
    photonStatus = name + ": " + found;
    Step(("mod check " + name + " " + raw).c_str());
}

// Friend grabber: moves another player's rig on YOUR screen only. Their game is untouched.
static int grabActor = -1; // set while holding someone who allowed it
static void LetGo() {
    if (grabActor >= 0) { SetProp("imGrab", ""); grabActor = -1; }
    if (grabbed.alive()) Enable(grabbed, true); // it snaps back to where they really are
    grabbed = nullptr;
}
static void ClearGrabLaser() {
    if (grabLine.alive()) Destroy(GOof(grabLine));
    Destroy(grabBall);
    grabLine = nullptr;
    grabBall = nullptr;
}
// The other player's rig that the laser passes closest to.
static Obj* AimedRig(V3 o, V3 d) {
    Method<Obj*> findAll = Class(CORE, "Resources").GetMethod("FindObjectsOfTypeAll", {"type"});
    auto* all = (BNM::Structures::Mono::Array<Obj*>*) findAll(TypeOf(CORE, "MonoBehaviour"));
    Obj* best = nullptr;
    float nearest = 100;
    for (int i = 0; all && i < (int) all->GetCapacity(); i++) {
        Obj* mb = all->GetData()[i];
        if (!mb || std::string_view(mb->klass->name) != "VRRig") continue;
        Obj* go = GOof(mb);
        Field<bool> offline = Class(mb).GetField("isOfflineVRRig");
        if (!Active(go) || MinePhoton(go) || (offline.GetInfo() && offline[mb].Get()) || mb == rig.get()) continue;
        V3 p = Pos(CompTF(mb));
        V3 to{p.x - o.x, p.y - o.y, p.z - o.z};
        float t = to.x * d.x + to.y * d.y + to.z * d.z;
        if (t <= 0 || t >= nearest) continue;
        float miss = to.x * to.x + to.y * to.y + to.z * to.z - t * t;
        if (miss < .36f) { nearest = t; best = mb; } // within 60 cm of the beam
    }
    return best;
}
static void FriendGrab() {
    const bool aiming = friendGrab && Btn(RightHand, "GripButton");
    const bool trig = aiming && Trigger(RightHand) > .5f;
    const bool pressed = trig && !grabTrig;
    grabTrig = trig;
    if (!aiming) { LetGo(); ClearGrabLaser(); return; }
    V3 o = Pos(rightHand), d = Fwd(rightHand);
    if (!trig) LetGo();
    else if (pressed) {
        if (Obj* target = AimedRig(o, d)) {
            grabbed = target;
            V3 p = Pos(CompTF(target));
            grabDist = std::sqrt((p.x - o.x) * (p.x - o.x) + (p.y - o.y) * (p.y - o.y) + (p.z - o.z) * (p.z - o.z));
            Obj* owner = OwnerOf(target);
            if (owner && GetProp(owner, "imAllow") == "yes") {
                grabActor = Actor(owner); // their game does the moving
                Step("friend grabbed (they allow it)");
            } else {
                Enable(target, false);
                Step("friend grabbed (visual only)");
            }
        }
    }
    float length = 5;
    if (grabbed.alive()) { // right stick up/down pushes them away or pulls them in
        grabDist = std::clamp(grabDist + Stick(RightHand).y * 4 * Delta(), .5f, 30.f);
        grabPos = {o.x + d.x * grabDist, o.y + d.y * grabDist, o.z + d.z * grabDist};
        length = grabDist;
    }
    static float nextSend = 0;
    static int sent = 0;
    if (grabActor >= 0 && grabbed.alive() && Now() > nextSend) {
        nextSend = Now() + .1f;
        SetProp("imGrab", std::to_string(grabActor) + " " + std::to_string(++sent) + " " + std::to_string(grabPos.x)
                + " " + std::to_string(grabPos.y) + " " + std::to_string(grabPos.z));
    }
    if (!grabLine.alive()) {
        grabLine = Line(.015f, theme);
        FN(void, CORE, "LineRenderer", "set_positionCount", 1)[grabLine.get()](LaserPoints);
        grabBall = Ball(.1f, theme);
    }
    V3 end{o.x + d.x * length, o.y + d.y * length, o.z + d.z * length};
    static V3 grabBend{};
    GunBeam(grabLine, o, end, grabBend);
    SetPos(TF(grabBall), end);
}

static void Gravity(bool v) { if (body.alive()) FN(void, CORE, "Rigidbody", "set_useGravity", 1)[body.get()](v); }
static void Velocity(V3 v) { if (body.alive()) FN(void, CORE, "Rigidbody", "set_velocity", 1)[body.get()](v); }

// Pump your arms up and down to rise; stop and you drop.
static void Fart() {
    static float lastL = 0, lastR = 0, swingL = -1, swingR = -1, nextBuzz = 0;
    static bool started = false, rising = false;
    if (!megaFart || !body.alive()) { started = rising = false; return; }
    // Height of each hand compared with your head, so rising doesn't count as swinging.
    float head = Pos(Head()).y, l = Pos(leftHand).y - head, r = Pos(rightHand).y - head;
    float dt = std::max(Delta(), .001f);
    if (started) {
        if (std::fabs(l - lastL) / dt > 1.1f) swingL = Now();
        if (std::fabs(r - lastR) / dt > 1.1f) swingR = Now();
    }
    lastL = l;
    lastR = r;
    started = true;
    V3 v = FN(V3, CORE, "Rigidbody", "get_velocity", 0)[body.get()]();
    if (Now() - swingL < .3f && Now() - swingR < .3f) { // both arms swinging
        rising = true;
        Velocity({v.x, 3.5f, v.z});
        if (Now() > nextBuzz) { nextBuzz = Now() + .15f; Haptic(); }
    } else if (rising) {
        rising = false;
        Velocity({v.x, -4, v.z});
    }
}

// Noclip: hold the right trigger to pass through walls and floors; let go to be solid again.
static std::vector<Ref> solids;
static void Noclip() {
    const bool on = noclip && !pointerOnMenu && Trigger(RightHand) > .5f;
    static bool was = false;
    if (on == was) return;
    was = on;
    auto set = FN(void, CORE, "Collider", "set_enabled", 1);
    if (!set.IsValid()) { Step("noclip: cannot switch colliders in this game"); return; }
    if (on) {
        auto enabled = FN(bool, CORE, "Collider", "get_enabled", 0);
        auto trigger = FN(bool, CORE, "Collider", "get_isTrigger", 0);
        auto* all = FindAll(CORE, "Collider");
        for (int i = 0; all && i < (int) all->GetCapacity(); i++) {
            Obj* c = all->GetData()[i];
            if (!c || (enabled.IsValid() && !enabled[c]()) || (trigger.IsValid() && trigger[c]())) continue;
            solids.emplace_back();
            solids.back() = c;
            set[c](false);
        }
    } else {
        for (auto& c : solids) {
            if (c.alive()) set[c.get()](true);
            c = nullptr;
        }
        solids.clear();
    }
}

// Rainbow monke: your rig takes the next rainbow colour every second (on your screen).
// Gamemodes often swap your skin material or repaint it, so this is re-applied every frame.
struct Skin { Ref renderer, original, ours; };
static std::vector<Skin> skins;
static Col monkeColour;
static void RainbowMonke() {
    static float nextColour = 0, nextScan = 0;
    static int step = 0;
    Obj* r = rainbowMonke ? GetRig(true) : nullptr;
    auto shared = FN(Obj*, CORE, "Renderer", "get_sharedMaterial", 0);
    auto restore = FN(void, CORE, "Renderer", "set_sharedMaterial", 1);
    if (!rainbowMonke) {
        for (auto& k : skins) {
            if (k.renderer.alive() && k.original.alive() && restore.IsValid()) restore[k.renderer.get()](k.original.get());
            k.renderer = nullptr; k.original = nullptr; k.ours = nullptr;
        }
        skins.clear();
        nextScan = 0;
        return;
    }
    if (!r || !shared.IsValid()) return;
    if (Now() > nextColour) {
        nextColour = Now() + 1;
        const float hues[] = {0, .08f, .16f, .33f, .6f, .72f, .8f};
        monkeColour = HSV(hues[step++ % 7], 1, 1);
    }
    if (Now() > nextScan) { // look again now and then, in case the gamemode switched your model
        nextScan = Now() + 2;
        Method<Obj*> inChildren = Class(CORE, "Component").GetMethod("GetComponentsInChildren", {"t", "includeInactive"});
        auto* parts = (Objects*) inChildren[r](TypeOf(CORE, "SkinnedMeshRenderer"), true);
        for (int i = 0; parts && i < (int) parts->GetCapacity(); i++) {
            Obj* part = parts->GetData()[i];
            bool known = false;
            for (auto& k : skins) known = known || k.renderer.get() == part;
            if (part && !known) { skins.emplace_back(); skins.back().renderer = part; }
        }
    }
    static Method<void> named = Class(CORE, "Material").GetMethod("SetColor", {"name", "value"});
    for (auto& k : skins) {
        if (!k.renderer.alive()) continue;
        Obj* now = shared[k.renderer.get()]();
        if (!now) continue;
        if (now != k.ours.get()) { // first time, or the game put a different material on
            k.original = now;
            k.ours = MatOf(k.renderer);
        }
        Obj* m = k.ours;
        if (!m) continue;
        SetColor(m, monkeColour);
        if (named.IsValid()) named[m](S("_BaseColor"), monkeColour); // newer shaders
    }
}

// ---------- shared mods: private rooms only ----------
// Your platforms and rainbow colour are published as Photon player properties.
// Other players in the SAME PRIVATE ROOM who run this menu draw them. Nothing is sent in public rooms.
struct Remote {
    Ref rig, plats[2], renderer[8], original[8];
    float nextFind = 0;
    bool seen = false;
};
static std::map<int, Remote> remotes;

static void Unpaint(Remote& r) {
    auto restore = FN(void, CORE, "Renderer", "set_sharedMaterial", 1);
    for (int i = 0; i < 8; i++) {
        if (r.renderer[i].alive() && r.original[i].alive() && restore.IsValid()) restore[r.renderer[i].get()](r.original[i].get());
        r.renderer[i] = nullptr;
        r.original[i] = nullptr;
    }
}
static void Forget(Remote& r) {
    Unpaint(r);
    for (auto& plat : r.plats) { Destroy(plat); plat = nullptr; }
    r.rig = nullptr;
}
static void Paint(Remote& r, int actor, Col c) {
    if (!r.rig.alive()) {
        if (Now() < r.nextFind) return;
        r.nextFind = Now() + 3;
        auto* all = FindAll(CORE, "MonoBehaviour");
        for (int i = 0; all && i < (int) all->GetCapacity(); i++) {
            Obj* mb = all->GetData()[i];
            if (!mb || std::string_view(mb->klass->name) != "VRRig" || !Active(GOof(mb))) continue;
            Obj* owner = OwnerOf(mb);
            if (owner && Actor(owner) == actor) { r.rig = mb; break; }
        }
        if (!r.rig.alive()) return;
    }
    if (!r.renderer[0].alive()) {
        Method<Obj*> inChildren = Class(CORE, "Component").GetMethod("GetComponentsInChildren", {"t", "includeInactive"});
        auto* parts = (Objects*) inChildren[r.rig.get()](TypeOf(CORE, "SkinnedMeshRenderer"), true);
        for (int i = 0; parts && i < (int) parts->GetCapacity() && i < 8; i++) {
            r.renderer[i] = parts->GetData()[i];
            r.original[i] = FN(Obj*, CORE, "Renderer", "get_sharedMaterial", 0)[parts->GetData()[i]]();
        }
    }
    for (auto& part : r.renderer)
        if (part.alive()) SetColor(MatOf(part), c);
}
static std::string PlatText(Ref& plat) {
    if (!plat.alive()) return "-";
    V3 p = Pos(TF(plat));
    Quat q = Rot(TF(plat));
    char text[160];
    std::snprintf(text, sizeof text, "%.2f %.2f %.2f %.3f %.3f %.3f %.3f", p.x, p.y, p.z, q.x, q.y, q.z, q.w);
    return text;
}
static void ShareMods() {
    static float next = 0;
    static std::string sentColour, sentPlats[2];
    if (!InRoom() || !ModsAllowed()) { // public room or offline: remove everything shared
        for (auto& entry : remotes) Forget(entry.second);
        remotes.clear();
        sentColour.clear();
        sentPlats[0].clear();
        sentPlats[1].clear();
        return;
    }
    if (Now() < next) return;
    next = Now() + .2f;

    char colour[48] = "-";
    if (rainbowMonke) std::snprintf(colour, sizeof colour, "%.2f %.2f %.2f", monkeColour.r, monkeColour.g, monkeColour.b);
    if (sentColour != colour) { sentColour = colour; SetProp("imColour", sentColour); }
    const std::string mine[2] = {PlatText(leftPlat), PlatText(rightPlat)};
    const char* keys[2] = {"imPlatL", "imPlatR"};
    for (int i = 0; i < 2; i++)
        if (sentPlats[i] != mine[i]) { sentPlats[i] = mine[i]; SetProp(keys[i], mine[i]); }

    for (auto& entry : remotes) entry.second.seen = false;
    auto* list = OtherPlayers();
    for (int i = 0; list && i < (int) list->GetCapacity(); i++) {
        Obj* player = list->GetData()[i];
        const int actor = Actor(player);
        Remote& r = remotes[actor];
        r.seen = true;
        Col c = RGBA(0, 0, 0);
        if (std::sscanf(GetProp(player, "imColour").c_str(), "%f %f %f", &c.r, &c.g, &c.b) == 3) Paint(r, actor, c);
        else if (r.renderer[0].alive()) Unpaint(r);
        for (int k = 0; k < 2; k++) {
            V3 at{};
            Quat q{};
            if (std::sscanf(GetProp(player, keys[k]).c_str(), "%f %f %f %f %f %f %f",
                            &at.x, &at.y, &at.z, &q.x, &q.y, &q.z, &q.w) != 7) {
                Destroy(r.plats[k]);
                r.plats[k] = nullptr;
                continue;
            }
            if (!r.plats[k].alive()) {
                r.plats[k] = Primitive(3); // solid, so you can stand on your friend's platform
                SetScale(TF(r.plats[k]), {.03f, .3f, .4f});
                Tint(r.plats[k], theme);
            }
            SetPos(TF(r.plats[k]), at);
            SetRot(TF(r.plats[k]), q);
        }
    }
    for (auto it = remotes.begin(); it != remotes.end();) {
        if (it->second.seen) ++it;
        else { Forget(it->second); it = remotes.erase(it); }
    }
}

// Spaz head: spins the head tracking offset on your own rigs. The game's normal networking
// sends your head rotation, so players without the menu can see it (private rooms only).
struct Head_ { Ref map; V3 original; };
static std::vector<Head_> heads;
static void SpazHead() {
    static float nextScan = 0;
    if (!spazHead) {
        for (auto& h : heads) {
            if (h.map.get()) Field<V3>(Class(h.map.get()).GetField("trackingRotationOffset"))[h.map.get()].Set(h.original);
            h.map = nullptr;
        }
        heads.clear();
        nextScan = 0;
        return;
    }
    if (Now() > nextScan) {
        nextScan = Now() + 3;
        auto* all = FindAll(CORE, "MonoBehaviour");
        for (int i = 0; all && i < (int) all->GetCapacity(); i++) {
            Obj* mb = all->GetData()[i];
            if (!mb || std::string_view(mb->klass->name) != "VRRig") continue;
            Field<bool> offline = Class(mb).GetField("isOfflineVRRig");
            const bool own = (offline.GetInfo() && offline[mb].Get()) || (Active(GOof(mb)) && MinePhoton(GOof(mb)));
            Field<Obj*> headField = Class(mb).GetField("head");
            if (!own || !headField.GetInfo()) continue;
            Obj* map = headField[mb].Get();
            if (!map) continue;
            Field<V3> offset = Class(map).GetField("trackingRotationOffset");
            bool known = false;
            for (auto& h : heads) known = known || h.map.get() == map;
            if (!offset.GetInfo() || known) continue;
            heads.emplace_back();
            heads.back().map = map;
            heads.back().original = offset[map].Get();
        }
        static bool told = false;
        if (heads.empty() && !told) { told = true; Step("spaz head: this game has no head tracking offset to change"); }
    }
    const float t = Now();
    const V3 spin{std::fmod(t * 1300, 360.f), std::fmod(t * 1900 + 120 * std::sin(t * 7), 360.f),
                  std::fmod(t * 900 + 180 * std::cos(t * 11), 360.f)};
    for (auto& h : heads)
        if (h.map.get()) Field<V3>(Class(h.map.get()).GetField("trackingRotationOffset"))[h.map.get()].Set(spin);
}

static Ref pullLine, pullBall;
static void ClearPull() {
    if (pullLine.alive()) Destroy(GOof(pullLine));
    Destroy(pullBall);
    pullLine = nullptr;
    pullBall = nullptr;
}
// Hold right grip to aim, right trigger to reel yourself toward the point it hits.
static void PullMod() {
    if (!pull || !body.alive() || !Btn(RightHand, "GripButton")) { ClearPull(); return; }
    V3 o = Pos(rightHand), d = Fwd(rightHand);
    Hit hit{};
    static Method<bool> raycast = Class(CORE, "Physics").GetMethod("Raycast", {"origin", "direction", "hitInfo", "maxDistance"});
    if (!raycast(o, d, &hit, 100.f)) { ClearPull(); return; }
    if (!pullLine.alive()) {
        pullLine = Line(.012f, theme);
        FN(void, CORE, "LineRenderer", "set_positionCount", 1)[pullLine.get()](LaserPoints);
        pullBall = Ball(.1f, theme);
    }
    static V3 pullBend{};
    GunBeam(pullLine, o, hit.point, pullBend);
    SetColor(MatOf(pullLine), theme);
    SetPos(TF(pullBall), hit.point);
    Tint(pullBall, theme);
    if (Trigger(RightHand) > .5f) {
        V3 h = Pos(Head());
        V3 to{hit.point.x - h.x, hit.point.y - h.y, hit.point.z - h.z};
        const float dist = std::max(.3f, std::sqrt(to.x * to.x + to.y * to.y + to.z * to.z));
        const float speed = std::min(dist * 3, 20.f);
        Gravity(false);
        Velocity({to.x / dist * speed, to.y / dist * speed, to.z / dist * speed});
    }
}

static void MoreMovement() {
    const bool launch = launchNow;
    launchNow = false;
    if (!body.alive() || !(upDown || carMonke || launch)) return;
    const V3 v = FN(V3, CORE, "Rigidbody", "get_velocity", 0)[body.get()]();
    if (launch) { Velocity({v.x, 18, v.z}); return; }
    if (carMonke && Btn(RightHand, "SecondaryButton")) { // B: drive where you look, wheels on the ground
        V3 f = Fwd(Head());
        const float flat = std::max(.1f, std::sqrt(f.x * f.x + f.z * f.z));
        Velocity({f.x / flat * 12, std::min(v.y, 0.f) - .5f, f.z / flat * 12});
    }
    if (upDown && !pointerOnMenu) {
        const bool up = Trigger(LeftHand) > .5f, down = Trigger(RightHand) > .5f;
        const V3 now = FN(V3, CORE, "Rigidbody", "get_velocity", 0)[body.get()]();
        if (up != down) Velocity({now.x, up ? 8.f : -8.f, now.z});
    }
}

static void Boost(bool on) {
    Obj* b = boost;
    if (!b) return;
    Field<float> jump = Class(b).GetField("jumpMultiplier");
    Field<float> max = Class(b).GetField("maxJumpSpeed");
    if (origJump < 0) { origJump = jump[b].Get(); origMax = max[b].Get(); }
    jump[b].Set(fasterBoost ? 2.1f : on ? BoostMult : origJump);
    max[b].Set(fasterBoost ? 13.f : on ? BoostJump : origMax);
}

// Long arms: scale the whole player up a little, which lengthens the reach.
static void Arms() {
    static float applied = 1;
    const float want = longerArms ? 1.45f : longArms ? ArmStretch : 1;
    if (!scaled.alive()) {
        applied = 1;
        if (want == 1 || !body.alive()) return;
        scaled = CompTF(body);
        origScale = FN(V3, CORE, "Transform", "get_localScale", 0)[scaled.get()]();
    }
    if (want == applied) return;
    applied = want;
    SetScale(scaled, {origScale.x * want, origScale.y * want, origScale.z * want});
    if (want == 1) scaled = nullptr;
}

static void Report() {
    static int last = 0;
    int now = joystickFly | normalFly << 1 | platforms << 2 | speedBoost << 3 | longArms << 4 | rigGun << 5 | orbitRig << 6 | invisMonke << 7 | friendGrab << 8 | allowGrab << 9 | megaFart << 10 | allowKick << 11 | noclip << 12 | longerArms << 13 | rainbowMonke << 14 | spazHead << 15 | ghostMonke << 16 | allowTroll << 17;
    if (now == last) return;
    last = now;
    std::string msg = "mods " + std::to_string(now) + ": body=" + (body.alive() ? "yes" : "no")
        + " playerScript=" + (boost.alive() ? "yes" : "no") + " rig=" + (rig.alive() ? "yes" : "no");
    Step(msg.c_str());
}

// Checker gun: right grip aims, right trigger checks the player the beam is on.
static void CheckGun() {
    static Ref line, dot, label;
    static V3 bend{};
    static bool wasTrigger = false;
    static float labelUntil = 0;
    if (label.alive() && Now() > labelUntil) { Destroy(label); label = nullptr; }
    const bool trigger = Trigger(RightHand) > .5f, pressed = trigger && !wasTrigger;
    wasTrigger = trigger;
    if (!checkerGun || !Btn(RightHand, "GripButton")) {
        if (line.alive()) Destroy(GOof(line));
        Destroy(dot);
        line = nullptr;
        dot = nullptr;
        return;
    }
    V3 o = Pos(rightHand), d = Fwd(rightHand), end{o.x + d.x * 8, o.y + d.y * 8, o.z + d.z * 8};
    if (!line.alive()) {
        line = Line(.012f, theme);
        FN(void, CORE, "LineRenderer", "set_positionCount", 1)[line.get()](LaserPoints);
        dot = Ball(.08f, theme);
    }
    GunBeam(line, o, end, bend);
    SetPos(TF(dot), end);
    if (!pressed) return;
    Obj* target = AimedRig(o, d);
    Obj* owner = target ? OwnerOf(target) : nullptr;
    if (!owner) return;
    CheckPlayer(owner);
    Haptic();
    // show the answer over their head, facing you
    if (label.alive()) Destroy(label);
    label = NewGO("checkResult");
    V3 at = Pos(CompTF(target));
    at.y += .55f;
    SetPos(TF(label), at);
    const V3 h = Pos(Head());
    SetRot(TF(label), Look({at.x - h.x, at.y - h.y, at.z - h.z}, {0, 1, 0}));
    Quad(TF(label), {0, 0, .002f}, {.62f, .08f}, Mat(RGBA(0, 0, 0, .85f), nullptr, 3050));
    const Col before = textColor;
    textColor = RGBA(1, 1, 1);
    Text(TF(label), photonStatus, {0, 0, -.004f}, .0032f);
    textColor = before;
    labelUntil = Now() + 5;
}

static void UpdateMods() {
    CheckGun();
    moveRig = turnRig = false;
    Arms();
    Boost(speedBoost);
    if (joystickFly) {
        V2 l = Stick(LeftHand), r = Stick(RightHand);
        V3 f = Fwd(Head()), s = Rgt(Head());
        Gravity(false);
        Velocity({(f.x * l.y + s.x * l.x) * flySpeed, (f.y * l.y + s.y * l.x + r.y) * flySpeed,
                  (f.z * l.y + s.z * l.x) * flySpeed});
    } else if (normalFly && Trigger(RightHand) > .5f && !pointerOnMenu) {
        V3 d = Fwd(rightHand);
        Gravity(false);
        Velocity({d.x * flySpeed, d.y * flySpeed, d.z * flySpeed});
    } else Gravity(true);
    Plat(leftPlat, LeftHand, leftHand);
    Plat(rightPlat, RightHand, rightHand);
    RigGun();
    ApplyRig();
    FriendGrab();
    Fart();
    Noclip();
    RainbowMonke();
    SpazHead();
    MoreMovement();
    PullMod();
    ShareMods();
    BeGrabbed();
    KickUpdate();
    Report();
}

// ---------- pet gilla ----------
// A little ape made from simple shapes. Others running this menu in your room see it too.
struct Pet {
    Ref root, body, head, armL, armR, legL, legR, fur, hearts[6];
    float heartBorn[6] = {-9, -9, -9, -9, -9, -9};
    float nextHeart = 0, shownHue = -1, shownSat = -1;
    int nextSlot = 0;
};
enum PetMood { PetStand = 0, PetHappy = 1, PetHeld = 2 };

static Obj* PetMat(Col c) { // solid material, so the pet's parts hide each other properly
    auto find = FN(Obj*, CORE, "Shader", "Find", 1);
    Obj* shader = find(S("Universal Render Pipeline/Unlit"));
    if (!shader) shader = find(S("Unlit/Color"));
    if (!shader) return Mat(c, nullptr, 3000);
    static Method<void> ctor = Class(CORE, "Material").GetMethod(".ctor", {"shader"});
    static Method<void> named = Class(CORE, "Material").GetMethod("SetColor", {"name", "value"});
    Obj* m = Class(CORE, "Material").CreateNewInstance();
    ctor[m](shader);
    SetColor(m, c);
    if (named.IsValid()) named[m](S("_BaseColor"), c);
    Keep(m);
    return m;
}
static void Recolour(Obj* m, Col c) {
    static Method<void> named = Class(CORE, "Material").GetMethod("SetColor", {"name", "value"});
    SetColor(m, c);
    if (named.IsValid()) named[m](S("_BaseColor"), c);
}
static Obj* PetPart(Obj* parent, V3 pos, V3 size, Obj* mat) {
    Obj* go = Primitive(0); // sphere, stretched as needed
    RemoveCollider(go);
    SetParent(TF(go), parent);
    SetLPos(TF(go), pos);
    SetScale(TF(go), size);
    FN(void, CORE, "Renderer", "set_sharedMaterial", 1)[Rend(go)](mat);
    return go;
}
static Obj* Joint(Obj* parent, V3 pos) { // an empty pivot, for limbs that swing
    Obj* go = NewGO("pet_joint");
    SetParent(TF(go), parent);
    SetLPos(TF(go), pos);
    return TF(go);
}
static Obj* HeartTexture() {
    const int size = 32;
    Obj* tex = Class(CORE, "Texture2D").CreateNewInstance();
    Method<void> ctor = Class(CORE, "Texture2D").GetMethod(".ctor", {"width", "height", "textureFormat", "mipChain"});
    ctor[tex](size, size, 4, false);
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            const float u = (x + .5f) / size * 2.6f - 1.3f, v = (y + .5f) / size * 2.6f - 1.2f;
            const float a = u * u + v * v - 1;
            const bool in = a * a * a - u * u * v * v * v <= 0;
            FN(void, CORE, "Texture2D", "SetPixel", 3)[tex](x, y, in ? RGBA(1, .3f, .5f) : RGBA(0, 0, 0, 0));
        }
    FN(void, CORE, "Texture2D", "Apply", 0)[tex]();
    return tex;
}
static void RemovePet(Pet& pet) {
    for (auto& heart : pet.hearts) { Destroy(heart); heart = nullptr; }
    Destroy(pet.root);
    pet.root = nullptr;
}
static void MakePet(Pet& pet) {
    RemovePet(pet);
    Obj* root = NewGO("IM_Pet");
    pet.root = root;
    Obj* r = TF(root);
    Obj* fur = PetMat(HSV(petHue, petSat, .75f));
    pet.fur = fur;
    pet.shownHue = petHue;
    pet.shownSat = petSat;
    Obj* skin = PetMat(RGBA(.85f, .7f, .55f));
    Obj* dark = PetMat(RGBA(.05f, .04f, .04f));
    Obj* white = PetMat(RGBA(1, 1, 1));

    Obj* body = Joint(r, {0, .11f, 0});
    pet.body = body;
    PetPart(body, {0, 0, 0}, {.11f, .13f, .09f}, fur);
    PetPart(body, {0, -.008f, .034f}, {.07f, .085f, .035f}, skin);
    for (int i = 0; i < 6; i++) { // curly tail
        const float a = i * .8f;
        PetPart(body, {0, -.04f + .03f * (1 - std::cos(a)), -.05f - .03f * std::sin(a)}, {.022f, .022f, .022f}, fur);
    }
    Obj* head = Joint(body, {0, .1f, 0});
    pet.head = head;
    PetPart(head, {0, 0, 0}, {.12f, .11f, .1f}, fur);
    PetPart(head, {0, -.016f, .038f}, {.085f, .06f, .045f}, skin);
    for (float side : {-1.f, 1.f}) {
        PetPart(head, {side * .068f, .012f, 0}, {.055f, .055f, .022f}, fur);
        PetPart(head, {side * .07f, .012f, .01f}, {.032f, .032f, .01f}, skin);
        PetPart(head, {side * .025f, .012f, .048f}, {.028f, .032f, .012f}, white);
        PetPart(head, {side * .023f, .011f, .055f}, {.014f, .018f, .007f}, dark);
        Obj* arm = Joint(body, {side * .058f, .038f, 0});
        PetPart(arm, {side * .008f, -.036f, 0}, {.032f, .085f, .032f}, fur);
        PetPart(arm, {side * .012f, -.078f, .004f}, {.034f, .028f, .034f}, skin);
        Obj* leg = Joint(body, {side * .033f, -.052f, 0});
        PetPart(leg, {0, -.025f, 0}, {.036f, .06f, .036f}, fur);
        PetPart(leg, {0, -.048f, .016f}, {.038f, .022f, .058f}, skin);
        (side < 0 ? pet.armL : pet.armR) = arm;
        (side < 0 ? pet.legL : pet.legR) = leg;
    }
    PetPart(head, {0, -.027f, .061f}, {.026f, .008f, .006f}, dark); // smile
    Obj* heartMat = Mat(RGBA(1, 1, 1), Cached("heart", [] { return HeartTexture(); }), 3400);
    for (auto& heart : pet.hearts) {
        heart = Primitive(5); // quad
        RemoveCollider(heart);
        SetScale(TF(heart), {.035f, .035f, 1});
        SetMat(Rend(heart), heartMat);
        SetActive(heart, false);
    }
}
static Quat Swing(float x, float z) { // degrees forward/back (x) and sideways (z)
    const float a = x * Pi / 360, b = z * Pi / 360;
    Quat q{};
    q.x = std::sin(a) * std::cos(b);
    q.y = -std::sin(a) * std::sin(b);
    q.z = std::cos(a) * std::sin(b);
    q.w = std::cos(a) * std::cos(b);
    return q;
}
static Quat Yaw(float radians) {
    Quat q{};
    q.y = std::sin(radians / 2);
    q.w = std::cos(radians / 2);
    return q;
}
// at = the spot under its feet
static void AnimatePet(Pet& pet, V3 at, float yaw, int mood, float hue, float sat) {
    if (!pet.root.alive()) return;
    const float t = Now();
    Obj* r = TF(pet.root);
    const float hop = mood == PetHappy ? std::fabs(std::sin(t * 9)) * .05f : 0;
    SetPos(r, {at.x, at.y + hop, at.z});
    SetRot(r, Yaw(yaw));
    float armOut = 8, armFwd = 0, legL = 0, legR = 0, lean = 0, tilt = std::sin(t * 1.3f) * 6;
    float breathe = std::sin(t * 2.5f) * .003f; // standing: slow breathing, looking about
    if (mood == PetHappy) {
        armOut = 135 + std::sin(t * 14) * 25; // waving both arms
        tilt = std::sin(t * 9) * 16;
    } else if (mood == PetHeld) {
        armOut = 45 + std::sin(t * 7) * 20;   // dangling and kicking
        armFwd = std::sin(t * 6) * 25;
        legL = std::sin(t * 8) * 40;
        legR = -legL;
        lean = std::sin(t * 4) * 12;
    }
    SetLPos(pet.body, {0, .11f + breathe, 0});
    SetLRot(pet.body, Swing(0, lean));
    SetLRot(pet.head, Swing(0, tilt));
    SetLRot(pet.armL, Swing(armFwd, -armOut));
    SetLRot(pet.armR, Swing(-armFwd, armOut));
    SetLRot(pet.legL, Swing(legL, 0));
    SetLRot(pet.legR, Swing(legR, 0));
    if (hue != pet.shownHue || sat != pet.shownSat) {
        pet.shownHue = hue;
        pet.shownSat = sat;
        if (Obj* fur = pet.fur.get()) Recolour(fur, HSV(hue, sat, .75f));
    }
    if (mood == PetHappy && t > pet.nextHeart) {
        pet.nextHeart = t + .18f;
        pet.heartBorn[pet.nextSlot] = t;
        pet.nextSlot = (pet.nextSlot + 1) % 6;
    }
    Obj* camera = Head();
    for (int i = 0; i < 6; i++) {
        const float age = t - pet.heartBorn[i];
        Obj* heart = pet.hearts[i];
        if (!heart) continue;
        SetActive(heart, age < 1);
        if (age >= 1) continue;
        const float a = i * 1.05f + age * 2;
        const V3 p{at.x + std::cos(a) * .09f, at.y + .24f + age * .14f, at.z + std::sin(a) * .09f};
        SetPos(TF(heart), p);
        if (camera) {
            const V3 h = Pos(camera);
            SetRot(TF(heart), Look({p.x - h.x, p.y - h.y, p.z - h.z}, {0, 1, 0}));
        }
    }
}
static float FloorUnder(V3 from, float fallback) {
    static Method<bool> ray = Class(CORE, "Physics").GetMethod("Raycast", {"origin", "direction", "hitInfo", "maxDistance"});
    Hit hit{};
    V3 start{from.x, from.y + .05f, from.z}, down{0, -1, 0};
    if (ray.IsValid() && ray(start, down, &hit, 30.f)) return hit.point.y;
    return fallback;
}

static void UpdatePet() {
    static Pet mine;
    static V3 at{}, lastL{}, lastR{};
    static float yaw = 0, happyUntil = 0, fallSpeed = 0, nextSend = 0;
    static int heldBy = 0, mood = PetStand;
    static bool placed = false, published = false;
    Obj* camera = Head();
    if (!camera) return;
    const V3 head = Pos(camera), l = Pos(leftHand), r = Pos(rightHand);
    auto distance = [](V3 a, V3 b) {
        const float x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
        return std::sqrt(x * x + y * y + z * z);
    };
    if (!petOn) {
        if (mine.root.get()) RemovePet(mine);
        placed = false;
        heldBy = 0;
    } else {
        if (!mine.root.alive()) { MakePet(mine); placed = false; }
        if (!placed || (!heldBy && distance(at, head) > 8)) { // start, or catch up if left far behind
            const V3 f = Fwd(camera);
            const float flat = std::max(.2f, std::sqrt(f.x * f.x + f.z * f.z));
            at = {head.x + f.x / flat * .7f, head.y, head.z + f.z / flat * .7f};
            at.y = FloorUnder(at, head.y - 1);
            placed = true;
        }
        const V3 middle{at.x, at.y + .11f, at.z}, top{at.x, at.y + .23f, at.z};
        const bool gripL = Btn(LeftHand, "GripButton"), gripR = Btn(RightHand, "GripButton");
        static bool wasL = false, wasR = false;
        if (!heldBy && gripR && !wasR && distance(r, middle) < .2f) heldBy = 2;
        else if (!heldBy && gripL && !wasL && distance(l, middle) < .2f) heldBy = 1;
        wasL = gripL;
        wasR = gripR;
        if (heldBy && !(heldBy == 1 ? gripL : gripR)) { heldBy = 0; fallSpeed = 0; }

        const float dt = std::max(.001f, Delta());
        if (heldBy) {
            const V3 hand = heldBy == 1 ? l : r;
            at = {hand.x, hand.y - .2f, hand.z};
            mood = PetHeld;
        } else {
            const float floor = FloorUnder({at.x, at.y + .1f, at.z}, at.y);
            if (at.y > floor + .005f) { // let go in mid-air: drop to the ground
                fallSpeed += 9.8f * dt;
                at.y = std::max(floor, at.y - fallSpeed * dt);
            } else fallSpeed = 0;
            // petting: a hand moving on top of its head
            const bool petting = (distance(l, top) < .13f && distance(l, lastL) / dt > .12f)
                              || (distance(r, top) < .13f && distance(r, lastR) / dt > .12f);
            if (petting) happyUntil = Now() + 1.2f;
            mood = Now() < happyUntil ? PetHappy : PetStand;
        }
        yaw = std::atan2(head.x - at.x, head.z - at.z); // always looks at you
        AnimatePet(mine, at, yaw, mood, petHue, petSat);
    }
    lastL = l;
    lastR = r;

    // share it with other players running this menu
    static std::map<int, Pet> others;
    if (!InRoom()) {
        for (auto& entry : others) RemovePet(entry.second);
        others.clear();
        published = false;
        return;
    }
    if (Now() > nextSend) {
        nextSend = Now() + .1f;
        if (petOn) {
            char text[128];
            std::snprintf(text, sizeof text, "%.2f %.2f %.2f %.2f %d %.3f %.2f", at.x, at.y, at.z, yaw, mood, petHue, petSat);
            SetProp("imPet", text);
            published = true;
        } else if (published) {
            SetProp("imPet", "");
            published = false;
        }
    }
    static std::map<int, std::string> seenText;
    static float nextRead = 0;
    if (Now() > nextRead) {
        nextRead = Now() + .1f;
        seenText.clear();
        auto* list = OtherPlayers();
        for (int i = 0; list && i < (int) list->GetCapacity(); i++) {
            const std::string text = GetProp(list->GetData()[i], "imPet");
            if (!text.empty()) seenText[Actor(list->GetData()[i])] = text;
        }
        for (auto it = others.begin(); it != others.end();) {
            if (seenText.count(it->first)) ++it;
            else { RemovePet(it->second); it = others.erase(it); }
        }
    }
    for (auto& entry : seenText) {
        V3 p{};
        float turn = 0, hue = 0, sat = 0;
        int theirMood = 0;
        if (std::sscanf(entry.second.c_str(), "%f %f %f %f %d %f %f", &p.x, &p.y, &p.z, &turn, &theirMood, &hue, &sat) != 7) continue;
        Pet& pet = others[entry.first];
        if (!pet.root.alive()) MakePet(pet);
        AnimatePet(pet, p, turn, theirMood, hue, sat);
    }
}

// ---------- injected MonoBehaviour ----------
struct IncredibleMenuBehaviour : BNM::UnityEngine::MonoBehaviour {
    BNM_CustomClass(IncredibleMenuBehaviour,
        BNM::CompileTimeClassBuilder("IncredibleMenuVR", "IncredibleMenuBehaviour").Build(),
        BNM::CompileTimeClassBuilder("UnityEngine", "MonoBehaviour").Build(), {});

    void Update() {
        static bool first = true, ready = false;
        if (first) { first = false; Step("5 first Update"); }
        if (!Tick()) return;
        if (!ready) {
            ready = true;
            Step("6 camera ready");
            Class input("UnityEngine.XR", "InputDevices");
            if (!input.GetMethod("TryGetFeatureValue_bool", 3).IsValid()) Step("ERROR: XR button input is missing from this game");
        }
        if (built && !panel.alive()) { built = false; menuOpen = false; buttons.clear(); }
        if (!built) { Step("7 building menu"); Build(); Step("8 menu built, press Y"); }
        static bool spawned = false;
        if (!spawned) { spawned = true; menuOpen = true; SetActive(panel, true); }

        bool y = Btn(LeftHand, "SecondaryButton");
        if (y && !prevY) {
            Step(menuOpen ? "Y pressed: closing menu" : "Y pressed: opening menu");
            menuOpen = !menuOpen;
            SetActive(panel, menuOpen);
            if (menuOpen && !holdableStyle && stillMenu) {
                V3 h = Pos(Head()), f = Fwd(Head());
                SetPos(TF(panel), {h.x + f.x * .6f, h.y + f.y * .6f - .1f, h.z + f.z * .6f});
                FaceHead();
            }
        }
        prevY = y;
        static bool wasOpen = false;
        if (menuOpen != wasOpen) { // opened or closed by Y, the X button or spawning
            wasOpen = menuOpen;
            PlayUi(menuOpen ? 0 : 1);
            if (menuOpen) openedAt = Now();
        }
        UpdateMenu();
        UpdatePet();
        if (rebuild) { // switched menu style: done here, after the button loop
            rebuild = false;
            Unbuild();
            Build();
            SetActive(panel, menuOpen);
            if (menuOpen && !holdableStyle && stillMenu) {
                V3 h = Pos(Head()), f = Fwd(Head());
                SetPos(TF(panel), {h.x + f.x * .6f, h.y + f.y * .6f - .1f, h.z + f.z * .6f});
                FaceHead();
            }
        }

        bool allowed = ModsAllowed();
        if (!allowed && (joystickFly || normalFly || platforms || speedBoost || longArms || rigGun || orbitRig || invisMonke || friendGrab || allowGrab || megaFart || allowKick || noclip || longerArms || rainbowMonke || spazHead || ghostMonke || allowTroll || upDown || carMonke || fasterBoost || launchNow || pull))
            Step("mod button blocked: not offline or in a private room");
        if (!allowed) joystickFly = normalFly = platforms = speedBoost = longArms = rigGun = orbitRig = invisMonke = friendGrab = allowGrab = megaFart = allowKick = noclip = longerArms = rainbowMonke = spazHead = ghostMonke = allowTroll = upDown = carMonke = fasterBoost = launchNow = pull = false;
        // Runs even when blocked, so anything already active gets switched off and restored.
        UpdateMods();
    }

    void LateUpdate() {
        if (rainbowMonke) RainbowMonke(); // after the game has had its turn
        if (speedBoost || fasterBoost) Boost(true); // again, in case the game reset the values this frame
        Obj* g = grabbed;
        if (g && grabActor < 0) SetPos(CompTF(g), grabPos);
        Obj* r = rig;
        if (r && moveRig) {
            SetPos(CompTF(r), rigPos);
            if (turnRig) SetRot(CompTF(r), rigRot);
        }
    }

    BNM_CustomMethod(Update, false, BNM::CompileTimeClassBuilder("System", "Void").Build(), "Update");
    BNM_CustomMethod(LateUpdate, false, BNM::CompileTimeClassBuilder("System", "Void").Build(), "LateUpdate");
};

// GameObjects can't be created during il2cpp startup (libunity crashes), so wait
// until Unity reports that a scene has loaded. That runs on the main thread.
static void (*oldSceneLoaded)(int, int, void*);
static void OnSceneLoaded(int scene, int mode, void* method) {
    oldSceneLoaded(scene, mode, method);
    static Ref host;
    if (host.alive()) return;
    Step("4 scene loaded");
    host = NewGO("IncredibleMenuHost");
    FN(void, CORE, "Object", "DontDestroyOnLoad", 1)(host.get());
    FNP(Obj*, CORE, "GameObject", "AddComponent", "componentType")[host.get()](IncredibleMenuBehaviour::BNMCustomClass.type);
    Step("4b menu object created");
}

static void OnLoaded() {
    static bool hooked = false;
    if (hooked) return;
    hooked = true;
    Step("3 il2cpp ready");
    auto sceneLoaded = Class("UnityEngine.SceneManagement", "SceneManager").GetMethod("Internal_SceneLoaded", 2);
    if (!sceneLoaded.IsValid()) { Step("ERROR: Internal_SceneLoaded not found"); return; }
    BasicHook(sceneLoaded.GetInfo()->methodPointer, OnSceneLoaded, oldSceneLoaded);
    Step("3b waiting for a scene");
}

extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
    StartLog();
    javaVm = vm;
    Step("1 library loaded");
    JNIEnv* env = nullptr;
    vm->GetEnv((void**) &env, JNI_VERSION_1_6);
    if (jclass c = env->FindClass("com/unity3d/player/UnityPlayer")) unityPlayer = (jclass) env->NewGlobalRef(c);
    else env->ExceptionClear();
    BNM::Loading::AddOnLoadedEvent(OnLoaded);
    BNM::Loading::TryLoadByJNI(env);
    Step("2 hooks set up");
    return JNI_VERSION_1_6;
}
