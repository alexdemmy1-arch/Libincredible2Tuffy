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
    return FNP(Obj*, CORE, "GameObject", "GetComponent", "type")[go](TypeOf(ns, n));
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
    Method<bool> m = Class("UnityEngine.XR", "InputDevices").GetMethod(method, 3);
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
constexpr float SpeedMin = 10, SpeedMax = 30, SliderHalfW = .13f, SliderY = -.072f;
constexpr float BoostJump = 8.5f, BoostMult = 1.4f, ArmStretch = 1.18f;
constexpr float OrbitRadius = .8f, OrbitHeight = .5f, OrbitSpeed = 140, Pi = 3.14159265f;

// ---------- state ----------
struct Button {
    V2 pos, size; int tab;
    std::function<bool()> on; std::function<void()> press;
    Ref go, quad, pill, knob;
    int kind = 0; // ImGui: 0 tab, 1 toggle, 2 action. Holdable: 3 tab, 4 mod
};
static bool gripped = false;          // false = place the held menu again
static std::vector<Button> buttons;
static std::vector<Ref> themed;
static int tab = 0;
static bool menuOpen, holdableStyle = true, stillMenu, rebuild, wideFont, built, prevY, prevTrig, pointerOnMenu, gunActive, searchedExtras;
static bool joystickFly, normalFly, platforms, speedBoost, longArms, rigGun, orbitRig, ghostMonke, friendGrab, allowGrab, megaFart;
static float panelW = .5f, panelH = .44f, contentX = 0, holdHue = .48f;
static float hue = .60f, flySpeed = 20, lastPress, nextSearch, nextRigSearch, orbitAngle;
static float origJump = -1, origMax = -1;
static Col theme;
static Ref panel, panelBg, finger, wheel, track, fill, handle, sliderText, soundText, photonText, laser, laserDot;
static int shownSpeed = -1, lastHover = -1;
static Ref sections[7];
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
    Class net("Photon.Pun", "PhotonNetwork");
    if (!net) return true; // game has no Photon PUN
    Method<bool> inRoom = net.GetMethod("get_InRoom", 0);
    if (!inRoom()) return true;
    Method<Obj*> current = net.GetMethod("get_CurrentRoom", 0);
    Obj* room = current();
    if (!room) return false;
    bool isVisible = true; // if it can't be read, treat the room as public
    Method<bool> getter = Class("Photon.Realtime", "RoomInfo").GetMethod("get_IsVisible", 0);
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
    Class net("Photon.Pun", "PhotonNetwork");
    if (!net) return false;
    Method<bool> inRoom = net.GetMethod("get_InRoom", 0);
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
// px is the size of one font pixel. leftAlign puts pos at the left edge instead of the centre.
static Obj* Text(Obj* parent, const std::string& str, V3 pos, float px, bool leftAlign = false) {
    Obj* holder = NewGO("txt");
    SetParent(TF(holder), parent);
    SetLPos(TF(holder), pos);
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
        Obj* tex = Class(CORE, "Texture2D").CreateNewInstance();
        Method<void> ctor = Class(CORE, "Texture2D").GetMethod(".ctor", {"width", "height", "textureFormat", "mipChain"});
        ctor[tex](w * k, h * k, 4, false);
        for (int y = 0; y < h * k; y++)
            for (int x = 0; x < w * k; x++)
                setPixel[tex](x, y, lit(x / k, h - 1 - y / k) ? RGBA(1, 1, 1) : RGBA(1, 1, 1, 0));
        FN(void, CORE, "Texture2D", "Apply", 0)[tex]();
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

static void Add(const std::string& label, V2 pos, V2 size, int tabIdx,
                std::function<bool()> on, std::function<void()> press, int kind) {
    Button b{pos, size, tabIdx, std::move(on), std::move(press), {}, {}, {}, {}, kind};
    b.go = NewGO("btn_" + label);
    SetParent(TF(b.go), TF(panel));
    SetLPos(TF(b.go), {pos.x, pos.y, -.002f});
    b.quad = Quad(TF(b.go), {0, 0, 0}, size, Mat(RGBA(0, 0, 0, 0), nullptr, 3002));
    const float left = -size.x / 2;
    if (kind == 0) Text(TF(b.go), label, {0, 0, -.003f}, .0012f);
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

static Col Theme() { return HSV(holdableStyle ? holdHue : hue, .85f, holdableStyle ? .85f : .95f); }

static void Build() {
    const bool hold = holdableStyle;
    theme = Theme();
    wideFont = hold;
    themed.clear();
    panelW = hold ? .52f : .62f;
    panelH = .44f;
    contentX = hold ? -.055f : 0;
    panel = NewGO("IncredibleMenuPanel");
    const float scale = hold ? .76f : PanelScale; // size of the held menu
    SetScale(TF(panel), {scale, scale, scale});
    Obj* root = TF(panel);
    panelBg = Quad(root, {0, 0, 0}, {panelW, panelH}, Mat(hold ? RGBA(.02f, .14f, .16f, 1) : RGBA(.04f, .05f, .09f, .97f)));
    const float hw = panelW / 2, hh = panelH / 2;
    const char* names[] = {"Movement", "Fun", "Settings", "Sounds", "Photon", "Visuals", "Permissions"};

    if (hold) { // header bar, category column on the right
        ThemedLine(root, {0, .15f}, {panelW - .02f, .016f});
        Text(root, "Incredible", {-hw + .02f, .187f, -.004f}, .0022f, true);
        Text(root, "Menu", {hw - .06f, .187f, -.004f}, .0022f);
        for (int i = 0; i < 7; i++)
            Add(names[i], {.178f, .11f - .046f * i}, {.14f, .042f}, -1, [i] { return tab == i; }, [i] { tab = i; }, 3);
        for (auto& sec : sections) sec = nullptr;
    } else { // window with tabs along the top
        const float t = .004f, thin = .002f, top = .134f, bottom = -.19f, side = hw - .012f;
        ThemedLine(root, {0, hh}, {panelW + t, t});
        ThemedLine(root, {0, -hh}, {panelW + t, t});
        ThemedLine(root, {-hw, 0}, {t, panelH});
        ThemedLine(root, {hw, 0}, {t, panelH});
        ThemedLine(root, {0, top}, {side * 2, thin});
        ThemedLine(root, {0, bottom}, {side * 2, thin});
        ThemedLine(root, {-side, (top + bottom) / 2}, {thin, top - bottom});
        ThemedLine(root, {side, (top + bottom) / 2}, {thin, top - bottom});
        Text(root, "Incredible", {-hw + .018f, .196f, -.004f}, .003f, true);
        Text(root, "Menu", {-hw + .02f, .173f, -.004f}, .0015f, true);
        Quad(root, {0, .112f, -.001f}, {side * 2 - .012f, .03f}, Mat(RGBA(.16f, .19f, .28f), nullptr, 3001));
        for (int i = 0; i < 7; i++)
            Add(names[i], {-.258f + .086f * i, .153f}, {.083f, .03f}, -1, [i] { return tab == i; }, [i] { tab = i; }, 0);
        const char* titles[] = {"* Flight and platforms", "* Rig", "* Menu options", "* Soundboard", "* Rooms", "* Visuals", "* Permissions"};
        for (int i = 0; i < 7; i++) sections[i] = Text(root, titles[i], {-side + .014f, .112f, -.004f}, .0019f, true);
    }

    // The same mods go in both menus; only their shape and position differ.
    auto item = [&](const char* label, int t, float y, std::function<bool()> on, std::function<void()> press, bool action) {
        V2 size{hold ? .30f : panelW - .044f, hold ? .04f : .036f};
        Add(label, {contentX, y}, size, t, std::move(on), std::move(press), hold ? 4 : action ? 2 : 1);
    };
    auto row = [&](int i) { return hold ? .11f - .046f * i : .074f - .04f * i; };
    item("Joystick Fly", 0, row(0), [] { return joystickFly; }, [] { joystickFly = !joystickFly; if (joystickFly) normalFly = false; }, false);
    item("Normal Fly", 0, row(1), [] { return normalFly; }, [] { normalFly = !normalFly; if (normalFly) joystickFly = false; }, false);
    item("Platforms", 0, row(2), [] { return platforms; }, [] { platforms = !platforms; }, false);
    item("Speed Boost", 0, row(3), [] { return speedBoost; }, [] { speedBoost = !speedBoost; }, false);
    item("Long Arms", 0, row(4), [] { return longArms; }, [] { longArms = !longArms; }, false);
    item("Super Mega Fart", 0, row(5), [] { return megaFart; }, [] { megaFart = !megaFart; }, false);
    item("Rig Gun", 1, row(0), [] { return rigGun; }, [] { rigGun = !rigGun; if (rigGun) friendGrab = false; }, false);
    item("Orbit Rig", 1, row(1), [] { return orbitRig; }, [] { orbitRig = !orbitRig; }, false);
    item("Ghost Monke", 1, row(2), [] { return ghostMonke; }, [] { ghostMonke = !ghostMonke; }, false);
    item("ImGui Menu", 2, -.118f, [] { return !holdableStyle; }, [] { holdableStyle = !holdableStyle; rebuild = true; }, false);
    item("Still Menu", 2, -.162f, [] { return stillMenu; }, [] { stillMenu = !stillMenu; }, false);
    item("Select Sound", 3, row(0), [] { return false; }, [] { SelectSound(); }, true);
    item("Play Sound", 3, row(1), [] { return Playing(); }, [] { PlaySelected(); }, true);
    item("Stop Sound", 3, row(2), [] { return false; }, [] { StopSound(); }, true);
    item("Leave Room", 4, row(0), [] { return false; }, [] { LeaveRoom(); }, true);
    item("Join Random Room", 4, row(1), [] { return false; }, [] { JoinRandom(); }, true);
    item("Friend Grabber", 5, row(0), [] { return friendGrab; }, [] { friendGrab = !friendGrab; if (friendGrab) rigGun = false; }, false);
    item("Player Can Grab Me", 6, row(0), [] { return allowGrab; }, [] { allowGrab = !allowGrab; }, false);
    soundText = nullptr;
    photonText = nullptr;
    sliderText = nullptr;

    wheel = Quad(root, {contentX, .035f, -.003f}, {.11f, .11f}, Mat(RGBA(1, 1, 1), HueWheel(128), 3001));
    track = Quad(root, {contentX, SliderY, -.003f}, {SliderHalfW * 2, .012f}, Mat(RGBA(.25f, .27f, .33f), nullptr, 3001));
    fill = Quad(root, {contentX, SliderY, -.0035f}, {.1f, .012f}, Mat(theme, nullptr, 3002));
    handle = Quad(root, {contentX, SliderY, -.004f}, {.014f, .03f}, Mat(RGBA(1, 1, 1), nullptr, 3003));
    shownSpeed = -1;

    finger = Ball(.022f, theme);
    laser = Line(.006f, theme);
    laserDot = Ball(.03f, theme);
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
    nextSearch = Now() + 3;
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
    if (Now() < nextRigSearch) return stale ? nullptr : current;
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
    if (!gripped) { // bottom edge at your pointing finger, front towards your eyes
        gripped = true;
        V3 at{p.x + f.x * .08f, p.y + f.y * .08f + .14f, p.z + f.z * .08f};
        V3 h = Pos(Head());
        holdAt = toHand({at.x - p.x, at.y - p.y, at.z - p.z});
        holdFwd = toHand({at.x - h.x, at.y - h.y, at.z - h.z});
        holdUp = toHand({0, 1, 0});
    }
    V3 o = toWorld(holdAt);
    SetPos(TF(panel), {p.x + o.x, p.y + o.y, p.z + o.z});
    SetRot(TF(panel), Look(toWorld(holdFwd), toWorld(holdUp)));
}

static void FaceHead() {
    V3 p = Pos(TF(panel)), h = Pos(Head());
    SetRot(TF(panel), Look({p.x - h.x, p.y - h.y, p.z - h.z}, {0, 1, 0}));
}

static void UpdateSlider(V3 lp, bool drag) {
    if (drag && std::fabs(lp.x - contentX) < SliderHalfW + .03f && std::fabs(lp.y - SliderY) < .03f) {
        float t = std::clamp((lp.x - contentX + SliderHalfW) / (SliderHalfW * 2), 0.f, 1.f);
        flySpeed = std::round(SpeedMin + (SpeedMax - SpeedMin) * t);
    }
    float v = (flySpeed - SpeedMin) / (SpeedMax - SpeedMin);
    float w = std::max(.001f, SliderHalfW * 2 * v);
    SetScale(TF(fill), {w, .012f, 1});
    SetLPos(TF(fill), {contentX - SliderHalfW + w / 2, SliderY, -.0035f});
    Tint(fill, theme);
    SetLPos(TF(handle), {contentX - SliderHalfW + SliderHalfW * 2 * v, SliderY, -.004f});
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
    SetActive(GOof(laser), menuOpen && !holdableStyle);
    SetActive(laserDot, menuOpen && !holdableStyle);
    if (!menuOpen) gripped = false;
    if (!menuOpen) return;

    if (holdableStyle) {
        HoldInHand();
    } else if (!stillMenu) { // follow the left hand
        V3 l = Pos(leftHand);
        SetPos(TF(panel), {l.x, l.y + .26f, l.z});
        FaceHead();
    }

    theme = Theme();
    for (auto& r : themed) Tint(r, theme);
    if (holdableStyle) Tint(panelBg, RGBA(theme.r * .25f, theme.g * .25f, theme.b * .25f, 1));
    for (int i = 0; i < 7; i++) if (sections[i].alive()) SetActive(sections[i], tab == i);
    Tint(finger, theme);
    SetColor(MatOf(laser), theme);
    Tint(laserDot, theme);
    for (Obj* o : {(Obj*) wheel, (Obj*) track, (Obj*) fill, (Obj*) handle}) SetActive(o, tab == 2);
    if (sliderText.alive()) SetActive(sliderText, tab == 2);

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
        LinePoint(laser, 0, o);
        LinePoint(laser, 1, end);
        SetPos(TF(laserDot), end);
        pointerOnMenu = nearPlane && std::fabs(lp.x) < panelW / 2 && std::fabs(lp.y) < panelH / 2;
        clickNow = trigPressed;
        dragNow = trigDown && nearPlane;
    }

    int hovering = -1;
    for (auto& b : buttons) {
        const int index = (int) (&b - buttons.data());
        bool visible = b.tab == -1 || b.tab == tab;
        SetActive(b.go, visible);
        if (!visible) continue;
        bool hover = nearPlane && std::fabs(lp.x - b.pos.x) < b.size.x / 2 && std::fabs(lp.y - b.pos.y) < b.size.y / 2;
        const bool on = b.on();
        const Col hoverCol = RGBA(1, 1, 1, .12f), clear = RGBA(0, 0, 0, 0);
        if (b.kind == 0) Tint(b.quad, on ? theme : hover ? hoverCol : clear);
        else Tint(b.quad, hover ? hoverCol : clear);
        if (b.kind == 1) {
            Tint(b.pill, on ? theme : RGBA(.25f, .27f, .33f));
            SetLPos(TF(b.knob), {-b.size.x / 2 + (on ? .038f : .018f), 0, -.002f});
        } else if (b.kind == 2) Tint(b.pill, on ? RGBA(1, 1, 1) : theme);
        else if (b.kind >= 3) { // holdable menu: solid blocks, lighter when selected
            float k = on ? .9f : .55f;
            Col block = RGBA(theme.r * k, theme.g * k, theme.b * k);
            if (hover) block = RGBA(block.r + (1 - block.r) * .25f, block.g + (1 - block.g) * .25f, block.b + (1 - block.b) * .25f);
            Tint(b.quad, block);
            if (b.kind == 4) Tint(b.pill, on ? RGBA(1, 1, 1) : RGBA(theme.r * .35f, theme.g * .35f, theme.b * .35f));
        }
        if (hover) hovering = index;
        // Finger: press once when it arrives. Pointer: press on each trigger pull.
        if (hover && clickNow && (!holdableStyle || index != lastHover) && Now() - lastPress > .3f) {
            lastPress = Now();
            b.press();
            Haptic();
        }
    }

    lastHover = hovering;

    if (tab == 2 && dragNow) {
        float dx = lp.x - contentX, dy = lp.y - .035f, r = std::sqrt(dx * dx + dy * dy), outer = .055f;
        if (r < outer * 1.5f && r > outer * .4f) (holdableStyle ? holdHue : hue) = std::fmod(std::atan2(dy, dx) / (2 * Pi) + 1, 1.f);
    }
    if (tab == 2) UpdateSlider(lp, dragNow);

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

static void ClearGun() {
    if (gunLine.alive()) Destroy(GOof(gunLine));
    Destroy(gunBall);
    gunLine = nullptr;
    gunBall = nullptr;
}

static void RigGun() {
    Obj* r = GetRig(rigGun);
    gunActive = false;
    if (!r) return;
    if (!(rigGun && Btn(RightHand, "GripButton"))) { ClearGun(); Enable(r, true); return; }

    V3 o = Pos(rightHand), d = Fwd(rightHand);
    Hit hit{};
    Method<bool> raycast = Class(CORE, "Physics").GetMethod("Raycast", {"origin", "direction", "hitInfo", "maxDistance"});
    if (!raycast(o, d, &hit, 100.f)) return;
    if (!gunLine.alive()) {
        gunLine = Line(.015f, theme);
        gunBall = Ball(.12f, theme);
    }
    SetColor(MatOf(gunLine), theme);
    LinePoint(gunLine, 0, o);
    LinePoint(gunLine, 1, hit.point);
    SetPos(TF(gunBall), hit.point);
    Tint(gunBall, theme);
    gunActive = Trigger(RightHand) > .5f;
    Enable(r, !gunActive);
    if (gunActive) { rigPos = {hit.point.x, hit.point.y + .5f, hit.point.z}; moveRig = true; }
}

static void Orbit() {
    Obj* r = GetRig(orbitRig);
    if (!r || gunActive) return;
    if (!orbitRig) { Enable(r, true); return; }
    orbitAngle = std::fmod(orbitAngle + OrbitSpeed * Delta(), 360.f);
    float a = orbitAngle * Pi / 180;
    V3 h = Pos(Head());
    Enable(r, false);
    rigPos = {h.x + std::cos(a) * OrbitRadius, h.y + OrbitHeight, h.z + std::sin(a) * OrbitRadius};
    rigRot = Look({-std::sin(a), 0, std::cos(a)}, {0, 1, 0});
    moveRig = turnRig = true;
}

// Ghost monke: stop your rig updating and park it far below the map.
static void Ghost() {
    static bool was = false;
    Obj* r = GetRig(ghostMonke);
    if (!r) return;
    if (ghostMonke) {
        Enable(r, false);
        V3 h = Pos(Head());
        rigPos = {h.x, h.y - 500, h.z};
        moveRig = true;
        turnRig = false;
    } else if (was) Enable(r, true);
    was = ghostMonke;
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
        grabBall = Ball(.1f, theme);
    }
    V3 end{o.x + d.x * length, o.y + d.y * length, o.z + d.z * length};
    LinePoint(grabLine, 0, o);
    LinePoint(grabLine, 1, end);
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

static void Boost(bool on) {
    Obj* b = boost;
    if (!b) return;
    Field<float> jump = Class(b).GetField("jumpMultiplier");
    Field<float> max = Class(b).GetField("maxJumpSpeed");
    if (origJump < 0) { origJump = jump[b].Get(); origMax = max[b].Get(); }
    jump[b].Set(on ? BoostMult : origJump);
    max[b].Set(on ? BoostJump : origMax);
}

// Long arms: scale the whole player up a little, which lengthens the reach.
static void Arms() {
    if (longArms && body.alive() && !scaled.alive()) {
        scaled = CompTF(body);
        origScale = FN(V3, CORE, "Transform", "get_localScale", 0)[scaled.get()]();
        SetScale(scaled, {origScale.x * ArmStretch, origScale.y * ArmStretch, origScale.z * ArmStretch});
    } else if (!longArms && scaled.alive()) {
        SetScale(scaled, origScale);
        scaled = nullptr;
    }
}

static void Report() {
    static int last = 0;
    int now = joystickFly | normalFly << 1 | platforms << 2 | speedBoost << 3 | longArms << 4 | rigGun << 5 | orbitRig << 6 | ghostMonke << 7 | friendGrab << 8 | allowGrab << 9 | megaFart << 10;
    if (now == last) return;
    last = now;
    std::string msg = "mods " + std::to_string(now) + ": body=" + (body.alive() ? "yes" : "no")
        + " playerScript=" + (boost.alive() ? "yes" : "no") + " rig=" + (rig.alive() ? "yes" : "no");
    Step(msg.c_str());
}

static void UpdateMods() {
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
    Orbit();
    Ghost();
    FriendGrab();
    Fart();
    BeGrabbed();
    Report();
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
        UpdateMenu();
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
        if (!allowed && (joystickFly || normalFly || platforms || speedBoost || longArms || rigGun || orbitRig || ghostMonke || friendGrab || allowGrab || megaFart))
            Step("mod button blocked: not offline or in a private room");
        if (!allowed) joystickFly = normalFly = platforms = speedBoost = longArms = rigGun = orbitRig = ghostMonke = friendGrab = allowGrab = megaFart = false;
        // Runs even when blocked, so anything already active gets switched off and restored.
        UpdateMods();
    }

    void LateUpdate() {
        if (speedBoost) Boost(true); // again, in case the game reset the values this frame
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
