// The headset's controllers, played as a PS2 pad.
//
// Both sticks, the four letter buttons, the directional pad, Start and Select sit
// where they do on a PS2 pad. The triggers are L1 and R1 (R1 fires the gun), the
// buttons above them L2 and R2.
#include "xr_input.hpp"
#include "xr.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace ggb::xr {
namespace {

enum Bit : std::uint16_t {
    kSelect = 1 << 0, kL3 = 1 << 1, kR3 = 1 << 2, kStart = 1 << 3, kUp = 1 << 4, kRight = 1 << 5, kDown = 1 << 6, kLeft = 1 << 7,
    kL2 = 1 << 8, kR2 = 1 << 9, kL1 = 1 << 10, kR1 = 1 << 11, kTriangle = 1 << 12, kCircle = 1 << 13, kCross = 1 << 14, kSquare = 1 << 15
};

struct Button {
    const char *name, *title;
    std::uint16_t bit;
    XrAction action = XR_NULL_HANDLE;
};
Button g_buttons[] = {
    {"select", "Select", kSelect}, {"start", "Start", kStart},
    {"up", "Up", kUp}, {"down", "Down", kDown}, {"left", "Left", kLeft}, {"right", "Right", kRight},
    {"cross", "Cross", kCross}, {"circle", "Circle", kCircle}, {"square", "Square", kSquare}, {"triangle", "Triangle", kTriangle},
    {"l3", "Left stick button", kL3}, {"r3", "Right stick button", kR3},
};
// Pulled part of the way they count as pressed; a little less keeps them so.
struct Trigger {
    const char *name, *title;
    std::uint16_t bit;
    float on, off;
    XrAction action = XR_NULL_HANDLE;
    bool down = false;
};
Trigger g_triggers[] = {
    {"l1", "L1", kL1, 0.35f, 0.25f}, {"r1", "R1 (fire)", kR1, 0.35f, 0.25f},
    {"l2", "L2", kL2, 0.6f, 0.4f}, {"r2", "R2", kR2, 0.6f, 0.4f},
};
XrAction g_sticks[2] = {}, g_rumble = XR_NULL_HANDLE;
XrPath g_hands[2] = {};
XrActionSet g_set = XR_NULL_HANDLE;
XrInstance g_instance = XR_NULL_HANDLE;
XrSession g_session = XR_NULL_HANDLE;
std::mutex g_mutex;
unsigned g_syncs = 0, g_failed_syncs = 0;
std::uint16_t g_pressed = 0;
Controllers g_shown;

bool failed(XrResult r, const char *what) {
    if (XR_SUCCEEDED(r)) return false;
    char text[XR_MAX_RESULT_STRING_SIZE] = "?";
    xrResultToString(g_instance, r, text);
    std::fprintf(stderr, "[xr] %s: %s (%d)\n", what, text, static_cast<int>(r));
    return true;
}

XrPath path(const std::string &text) {
    XrPath p = XR_NULL_PATH;
    failed(xrStringToPath(g_instance, text.c_str(), &p), text.c_str());
    return p;
}

bool make(XrAction &action, XrActionType type, const char *name, const char *title, bool both_hands = false) {
    XrActionCreateInfo info{XR_TYPE_ACTION_CREATE_INFO};
    info.actionType = type;
    std::strncpy(info.actionName, name, sizeof info.actionName - 1);
    std::strncpy(info.localizedActionName, title, sizeof info.localizedActionName - 1);
    if (both_hands) {
        info.countSubactionPaths = 2;
        info.subactionPaths = g_hands;
    }
    return !failed(xrCreateAction(g_set, &info, &action), name);
}

XrAction find(const std::string &name) {
    for (const Button &b : g_buttons)
        if (name == b.name) return b.action;
    for (const Trigger &t : g_triggers)
        if (name == t.name) return t.action;
    return name == "left stick" ? g_sticks[0] : name == "right stick" ? g_sticks[1] : g_rumble;
}

struct Place {
    const char *action;
    char hand;           // l or r
    const char *input;   // below /user/hand/left or right
};

bool suggest(const char *profile, std::initializer_list<Place> places) {
    std::vector<XrActionSuggestedBinding> list;
    for (const Place &p : places) list.push_back({find(p.action), path(std::string(p.hand == 'l' ? "/user/hand/left" : "/user/hand/right") + p.input)});
    XrInteractionProfileSuggestedBinding info{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
    info.interactionProfile = path(profile);
    info.countSuggestedBindings = static_cast<std::uint32_t>(list.size());
    info.suggestedBindings = list.data();
    return !failed(xrSuggestInteractionProfileBindings(g_instance, &info), profile);
}

bool boolean(XrAction action) {
    XrActionStateGetInfo info{XR_TYPE_ACTION_STATE_GET_INFO};
    info.action = action;
    XrActionStateBoolean state{XR_TYPE_ACTION_STATE_BOOLEAN};
    return XR_SUCCEEDED(xrGetActionStateBoolean(g_session, &info, &state)) && state.isActive && state.currentState;
}

float amount(XrAction action) {
    XrActionStateGetInfo info{XR_TYPE_ACTION_STATE_GET_INFO};
    info.action = action;
    XrActionStateFloat state{XR_TYPE_ACTION_STATE_FLOAT};
    return XR_SUCCEEDED(xrGetActionStateFloat(g_session, &info, &state)) && state.isActive ? state.currentState : 0.0f;
}

// Not every stick reports a full push as 1. The furthest push seen so far counts as
// full, so the game gets the whole range, like from the sticks it was made for.
struct Stick {
    float reach = 0.45f;            // the furthest push so far
    float x = 0, y = 0;             // the last answer
    std::chrono::steady_clock::time_point answered;
    float furthest = 0;             // since the log last told
    unsigned reads = 0, misses = 0, pushed = 0;
} g_told[2];
constexpr auto kPatience = std::chrono::milliseconds(100);  // a missed answer in between does not let the stick go

void stick(int which, int &x, int &y) {
    const XrAction action = g_sticks[which];
    Stick &told = g_told[which];
    XrActionStateGetInfo info{XR_TYPE_ACTION_STATE_GET_INFO};
    info.action = action;
    XrActionStateVector2f state{XR_TYPE_ACTION_STATE_VECTOR2F};
    x = y = 0;
    const auto now = std::chrono::steady_clock::now();
    ++told.reads;
    if (XR_SUCCEEDED(xrGetActionStateVector2f(g_session, &info, &state)) && state.isActive) {
        told.x = state.currentState.x, told.y = state.currentState.y, told.answered = now;
    } else {
        ++told.misses;
        if (now - told.answered > kPatience) told.x = told.y = 0;
    }
    const float push = std::hypot(told.x, told.y);
    told.reach = std::clamp(push, told.reach, 1.0f);
    told.furthest = std::max(told.furthest, push);
    if (push > 0.4f * told.reach) ++told.pushed;
    const float full = 1.0f / (0.95f * told.reach) * (push > 0.95f * told.reach ? 0.95f * told.reach / push : 1.0f);
    const auto whole = [](float v) { return static_cast<int>(std::lround(std::clamp(v, -1.0f, 1.0f) * 32767.0f)); };
    x = whole(told.x * full);
    y = -whole(told.y * full);  // OpenXR counts upwards
}

// Which controllers the player holds, for the log.
void tell_controllers() {
    static XrPath before[2] = {};
    for (int hand = 0; hand < 2; ++hand) {
        XrInteractionProfileState state{XR_TYPE_INTERACTION_PROFILE_STATE};
        if (XR_FAILED(xrGetCurrentInteractionProfile(g_session, g_hands[hand], &state)) || state.interactionProfile == before[hand]) continue;
        before[hand] = state.interactionProfile;
        char text[XR_MAX_PATH_LENGTH] = "none";
        std::uint32_t n = 0;
        if (state.interactionProfile) xrPathToString(g_instance, state.interactionProfile, sizeof text, &n, text);
        std::fprintf(stderr, "[xr] %s controller: %s\n", hand ? "right" : "left", text);
    }
}

}  // namespace

bool input_create(XrInstance instance, bool frame_controllers) {
    g_instance = instance;
    g_hands[0] = path("/user/hand/left");
    g_hands[1] = path("/user/hand/right");
    XrActionSetCreateInfo info{XR_TYPE_ACTION_SET_CREATE_INFO};
    std::strcpy(info.actionSetName, "game");
    std::strcpy(info.localizedActionSetName, "Gungriffon Blaze");
    if (failed(xrCreateActionSet(instance, &info, &g_set), "action set")) {
        g_set = XR_NULL_HANDLE;
        return false;
    }
    bool good = true;
    for (Button &b : g_buttons) good = make(b.action, XR_ACTION_TYPE_BOOLEAN_INPUT, b.name, b.title) && good;
    for (Trigger &t : g_triggers) good = make(t.action, XR_ACTION_TYPE_FLOAT_INPUT, t.name, t.title) && good;
    good = make(g_sticks[0], XR_ACTION_TYPE_VECTOR2F_INPUT, "left_stick", "Aim (left stick)") && good;
    good = make(g_sticks[1], XR_ACTION_TYPE_VECTOR2F_INPUT, "right_stick", "Move (right stick)") && good;
    good = make(g_rumble, XR_ACTION_TYPE_VIBRATION_OUTPUT, "rumble", "Vibration", true) && good;
    if (!good) return false;

    int known = 0;
    // The Steam Frame's controllers together are a whole pad. SteamVR takes these
    // before any of the others.
    if (frame_controllers)
        known += suggest("/interaction_profiles/valve/frame_controller_valve", {
            {"left stick", 'l', "/input/thumbstick"}, {"right stick", 'r', "/input/thumbstick"},
            {"l3", 'l', "/input/thumbstick/click"}, {"r3", 'r', "/input/thumbstick/click"},
            {"l1", 'l', "/input/trigger/value"}, {"r1", 'r', "/input/trigger/value"},
            {"l2", 'l', "/input/bumper/click"}, {"r2", 'r', "/input/bumper/click"},
            {"up", 'l', "/input/dpad_up/click"}, {"down", 'l', "/input/dpad_down/click"},
            {"left", 'l', "/input/dpad_left/click"}, {"right", 'l', "/input/dpad_right/click"},
            {"cross", 'r', "/input/a/click"}, {"circle", 'r', "/input/b/click"},
            {"square", 'r', "/input/x/click"}, {"triangle", 'r', "/input/y/click"},
            {"select", 'l', "/input/view/click"}, {"start", 'r', "/input/menu/click"},
            {"rumble", 'l', "/output/haptic"}, {"rumble", 'r', "/output/haptic"}});
    // Controllers without a directional pad: the game's menus also take the left stick.
    known += suggest("/interaction_profiles/oculus/touch_controller", {
        {"left stick", 'l', "/input/thumbstick"}, {"right stick", 'r', "/input/thumbstick"},
        {"l3", 'l', "/input/thumbstick/click"}, {"r3", 'r', "/input/thumbstick/click"},
        {"l1", 'l', "/input/trigger/value"}, {"r1", 'r', "/input/trigger/value"},
        {"l2", 'l', "/input/squeeze/value"}, {"r2", 'r', "/input/squeeze/value"},
        {"cross", 'r', "/input/a/click"}, {"circle", 'r', "/input/b/click"},
        {"square", 'l', "/input/x/click"}, {"triangle", 'l', "/input/y/click"},
        {"start", 'l', "/input/menu/click"},
        {"rumble", 'l', "/output/haptic"}, {"rumble", 'r', "/output/haptic"}});
    known += suggest("/interaction_profiles/valve/index_controller", {
        {"left stick", 'l', "/input/thumbstick"}, {"right stick", 'r', "/input/thumbstick"},
        {"start", 'l', "/input/thumbstick/click"}, {"r3", 'r', "/input/thumbstick/click"},
        {"l1", 'l', "/input/trigger/value"}, {"r1", 'r', "/input/trigger/value"},
        {"l2", 'l', "/input/squeeze/force"}, {"r2", 'r', "/input/squeeze/force"},
        {"cross", 'r', "/input/a/click"}, {"circle", 'r', "/input/b/click"},
        {"square", 'l', "/input/a/click"}, {"triangle", 'l', "/input/b/click"},
        {"rumble", 'l', "/output/haptic"}, {"rumble", 'r', "/output/haptic"}});
    std::fprintf(stderr, "[xr] %d kinds of controllers set up, the Steam Frame's %s\n", known, frame_controllers ? "included" : "not known here");
    return known > 0;
}

void input_start(XrSession session) {
    if (!g_set) return;
    const std::lock_guard lock(g_mutex);
    XrSessionActionSetsAttachInfo info{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    info.countActionSets = 1;
    info.actionSets = &g_set;
    if (!failed(xrAttachSessionActionSets(session, &info), "controllers")) g_session = session;
}

void input_stop() {
    const std::lock_guard lock(g_mutex);
    g_shown = {};
    g_session = XR_NULL_HANDLE;
    g_set = XR_NULL_HANDLE;  // goes with the instance
}

bool input_read(headset_pad::State &state, bool &recentre) {
    state = {};
    recentre = false;
    const std::lock_guard lock(g_mutex);
    if (!g_session) return false;
    const XrActiveActionSet active{g_set, XR_NULL_PATH};
    XrActionsSyncInfo info{XR_TYPE_ACTIONS_SYNC_INFO};
    info.countActiveActionSets = 1;
    info.activeActionSets = &active;
    static headset_pad::State before;
    static std::chrono::steady_clock::time_point answered;
    ++g_syncs;
    if (const XrResult r = xrSyncActions(g_session, &info); r != XR_SUCCESS) {  // also while a system menu has the controllers
        ++g_failed_syncs;
        if (r == XR_SESSION_NOT_FOCUSED) g_shown = {};
        if (r == XR_SESSION_NOT_FOCUSED || std::chrono::steady_clock::now() - answered > kPatience) return false;
        state = before;
        return true;
    }
    static unsigned calls = 0;
    if (calls++ % 256 == 0) tell_controllers();
    for (const Button &b : g_buttons)
        if (boolean(b.action)) state.pressed |= b.bit;
    for (Trigger &t : g_triggers) {
        const float pulled = amount(t.action);
        t.down = pulled >= (t.down ? t.off : t.on);
        if (t.bit == kL1) g_shown.trigger[0] = pulled;
        if (t.bit == kR1) g_shown.trigger[1] = pulled;
        if (t.down) state.pressed |= t.bit;
    }
    // GGB_MOVE=left: the left stick moves and the right one aims, in missions.
    static const bool swap = [] { const char *s = std::getenv("GGB_MOVE"); return s && !std::strcmp(s, "left"); }();
    const int left = swap && ps2::g_eye_pictures ? 1 : 0;
    stick(left, state.lx, state.ly);
    stick(1 - left, state.rx, state.ry);
    // as the controllers are held, whatever the game makes of it
    using C = Controllers;
    constexpr std::uint16_t bits[C::kButtons] = {kUp, kRight, kDown, kLeft, kSelect, kL3, kL2, kCross, kCircle, kSquare, kTriangle, kStart, kR3, kR2};
    for (std::size_t b = 0; b < C::kButtons; ++b) g_shown.pressed[b] = state.pressed & bits[b];
    for (std::size_t hand = 0; hand < 2; ++hand) g_shown.stick[hand] = {g_told[hand].x / g_told[hand].reach, g_told[hand].y / g_told[hand].reach};
    // Both sticks pushed in: straight ahead is where the player looks now. The game gets neither.
    static bool held = false;
    constexpr std::uint16_t both = kL3 | kR3;
    const bool now = (state.pressed & both) == both;
    recentre = now && !held;
    held = now;
    if (now) state.pressed = static_cast<std::uint16_t>(state.pressed & ~both);
    before = state;
    answered = std::chrono::steady_clock::now();
    g_pressed |= state.pressed;
    return true;
}

std::string input_told() {
    const std::lock_guard lock(g_mutex);
    char text[300];
    const auto share = [](unsigned part, unsigned of) { return of ? 100.0 * part / of : 0.0; };
    std::snprintf(text, sizeof text, "left stick up to %.2f, pushed %.0f%% (%.0f%% missed, full is %.2f), right stick up to %.2f, pushed %.0f%% (%.0f%% missed, full is %.2f), %u readings (%u failed), buttons %04X",
                  static_cast<double>(g_told[0].furthest), share(g_told[0].pushed, g_told[0].reads), share(g_told[0].misses, g_told[0].reads), static_cast<double>(g_told[0].reach),
                  static_cast<double>(g_told[1].furthest), share(g_told[1].pushed, g_told[1].reads), share(g_told[1].misses, g_told[1].reads), static_cast<double>(g_told[1].reach),
                  g_syncs, g_failed_syncs, static_cast<unsigned>(g_pressed));
    for (Stick &s : g_told) s.furthest = 0, s.reads = s.misses = s.pushed = 0;
    g_syncs = g_failed_syncs = 0, g_pressed = 0;
    return text;
}

Controllers input_shown() {
    const std::lock_guard lock(g_mutex);
    return g_session ? g_shown : Controllers{};
}

void input_rumble(double strong, bool weak) {
    const std::lock_guard lock(g_mutex);
    if (!g_session) return;
    // the pad's large slow motor sits in the left grip, the small quick one in the right
    const float strength[2] = {static_cast<float>(strong), weak ? 0.5f : static_cast<float>(strong) * 0.6f};
    for (int hand = 0; hand < 2; ++hand) {
        XrHapticActionInfo info{XR_TYPE_HAPTIC_ACTION_INFO};
        info.action = g_rumble;
        info.subactionPath = g_hands[hand];
        if (strength[hand] <= 0.0f) {
            xrStopHapticFeedback(g_session, &info);
            continue;
        }
        XrHapticVibration shake{XR_TYPE_HAPTIC_VIBRATION};
        shake.duration = 200'000'000;
        shake.frequency = XR_FREQUENCY_UNSPECIFIED;
        shake.amplitude = std::clamp(strength[hand], 0.0f, 1.0f);
        xrApplyHapticFeedback(g_session, &info, reinterpret_cast<const XrHapticBaseHeader *>(&shake));
    }
}

}  // namespace ggb::xr
