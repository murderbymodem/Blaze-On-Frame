// An OpenXR layer that plays the Steam Frame's controllers from a list, for tests
// on a computer that has none (scripts/test_controllers.sh).
//
// It accepts the game's button layout for them only if every input is one that
// Valve documents, and then answers from the list named in FAKE_CONTROLLERS:
//   <from second> <to second> <hand><input> <value>[,<value>]
// It can also be forgetful about the head (FAKE_MEMORY, FAKE_BLIND).
#include <vulkan/vulkan.h>
#define XR_USE_GRAPHICS_API_VULKAN
#include <openxr/openxr.h>
#include <openxr/openxr_loader_negotiation.h>
#include <openxr/openxr_platform.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

const char *const kExtension = "XR_VALVE_frame_controller_interaction";
const char *const kProfile = "/interaction_profiles/valve/frame_controller_valve";
PFN_xrGetInstanceProcAddr g_next = nullptr;
XrInstance g_instance = XR_NULL_HANDLE;
bool g_asked = false;
std::multimap<XrAction, std::string> g_bound;
struct Press { double from, to; std::string input; float x, y; };
std::vector<Press> g_presses;
std::chrono::steady_clock::time_point g_start;
bool g_started = false;

template <typename F> F next(const char *name) {
    PFN_xrVoidFunction f = nullptr;
    g_next(g_instance, name, &f);
    return reinterpret_cast<F>(f);
}

std::set<std::string> documented() {
    std::set<std::string> all;
    const auto add = [&](const std::string &hand, std::initializer_list<const char *> names) {
        for (const char *n : names)
            for (const char *kind : {"/click", "/touch"}) all.insert(hand + "/input/" + n + kind);
        for (const char *n : {"squeeze/value", "trigger/value", "thumbstick/x", "thumbstick/y", "thumbstick", "grip/pose", "aim/pose"}) all.insert(hand + "/input/" + n);
        all.insert(hand + "/output/haptic");
    };
    add("/user/hand/left", {"dpad_up", "dpad_down", "dpad_left", "dpad_right", "view", "system", "bumper", "squeeze", "trigger", "thumbstick"});
    add("/user/hand/right", {"a", "b", "x", "y", "menu", "system", "bumper", "squeeze", "trigger", "thumbstick"});
    return all;
}

XrResult XRAPI_CALL suggest(XrInstance instance, const XrInteractionProfileSuggestedBinding *info) {
    char text[XR_MAX_PATH_LENGTH];
    std::uint32_t n = 0;
    const auto to_string = next<PFN_xrPathToString>("xrPathToString");
    to_string(instance, info->interactionProfile, sizeof text, &n, text);
    if (std::strcmp(text, kProfile)) return next<PFN_xrSuggestInteractionProfileBindings>("xrSuggestInteractionProfileBindings")(instance, info);
    if (!g_asked) return XR_ERROR_PATH_UNSUPPORTED;
    const auto known = documented();
    for (std::uint32_t i = 0; i < info->countSuggestedBindings; ++i) {
        to_string(instance, info->suggestedBindings[i].binding, sizeof text, &n, text);
        if (!known.count(text)) return std::fprintf(stderr, "[test] not an input of these controllers: %s\n", text), XR_ERROR_PATH_UNSUPPORTED;
        g_bound.emplace(info->suggestedBindings[i].action, text);
    }
    std::fprintf(stderr, "[test] %u inputs of the Steam Frame's controllers in use\n", info->countSuggestedBindings);
    return XR_SUCCESS;
}

XrResult XRAPI_CALL sync(XrSession session, const XrActionsSyncInfo *info) {
    if (!g_started) g_started = true, g_start = std::chrono::steady_clock::now();
    const XrResult r = next<PFN_xrSyncActions>("xrSyncActions")(session, info);
    return r == XR_SESSION_NOT_FOCUSED ? XR_SUCCESS : r;
}

bool value(XrAction action, float &x, float &y) {
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now() - g_start).count();
    const auto range = g_bound.equal_range(action);
    x = y = 0;
    for (auto it = range.first; it != range.second; ++it)
        for (const Press &p : g_presses)
            if (p.input == it->second && now >= p.from && now < p.to) x = p.x, y = p.y;
    return range.first != range.second;
}

XrResult XRAPI_CALL get_boolean(XrSession, const XrActionStateGetInfo *info, XrActionStateBoolean *state) {
    float x, y;
    state->isActive = value(info->action, x, y);
    state->currentState = x > 0.5f;
    return XR_SUCCESS;
}
XrResult XRAPI_CALL get_float(XrSession, const XrActionStateGetInfo *info, XrActionStateFloat *state) {
    float y;
    state->isActive = value(info->action, state->currentState, y);
    return XR_SUCCESS;
}
XrResult XRAPI_CALL get_vector(XrSession, const XrActionStateGetInfo *info, XrActionStateVector2f *state) {
    state->isActive = value(info->action, state->currentState.x, state->currentState.y);
    return XR_SUCCESS;
}
XrResult XRAPI_CALL haptic(XrSession, const XrHapticActionInfo *, const XrHapticBaseHeader *shake) {
    std::fprintf(stderr, "[test] vibration %.2f\n", static_cast<double>(reinterpret_cast<const XrHapticVibration *>(shake)->amplitude));
    return XR_SUCCESS;
}

// FAKE_MEMORY=<ms>: nothing is known about the head at moments longer ago than that.
// FAKE_BLIND=<n>: the first n questions about the head fail altogether.
// FAKE_NO_VIEWS=1: nothing is known about the eyes, ever.
// FAKE_PLACE_AT=<n>: the head's place becomes known at the n-th question.
// FAKE_NO_PLACE=1: only the direction of the head is known, as in the dark.
std::atomic<double> g_ahead{0};  // the headset's clock less ours, in ms
double our_time() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
// FAKE_HZ=<n>: after the first frames nothing goes to the runtime any more, and the
// headset's beat is n a second: its real speed, even where nothing could be drawn so fast.
// FAKE_JITTER=<ms>: every other moment told is that much later.
std::atomic<bool> g_alone{false};
XrResult XRAPI_CALL begin_frame(XrSession session, const XrFrameBeginInfo *info) {
    return g_alone ? XR_SUCCESS : next<PFN_xrBeginFrame>("xrBeginFrame")(session, info);
}
XrResult XRAPI_CALL end_frame(XrSession session, const XrFrameEndInfo *info) {
    static const bool wanted = std::getenv("FAKE_HZ") != nullptr;
    static int frames = 0;
    if (g_alone) return XR_SUCCESS;
    const XrResult r = next<PFN_xrEndFrame>("xrEndFrame")(session, info);
    if (wanted && ++frames == 60) g_alone = true;
    return r;
}
XrResult XRAPI_CALL wait_alone(XrFrameState *state) {
    static const double period = 1000.0 / std::atof(std::getenv("FAKE_HZ"));
    static double beat = our_time();
    const double now = our_time();
    beat += period * std::max(1.0, std::ceil((now - beat) / period));
    std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(beat - now));
    state->shouldRender = XR_FALSE;  // nobody would see it
    state->predictedDisplayPeriod = static_cast<XrDuration>(period * 1e6);
    static const double jitter = std::getenv("FAKE_JITTER") ? std::atof(std::getenv("FAKE_JITTER")) : 0.0;
    static unsigned times = 0;
    state->predictedDisplayTime = static_cast<XrTime>((beat + g_ahead + (times++ % 2 ? jitter : 0.0)) * 1e6);
    return XR_SUCCESS;
}
XrResult XRAPI_CALL wait_frame(XrSession session, const XrFrameWaitInfo *info, XrFrameState *state) {
    if (g_alone) return wait_alone(state);
    const XrResult r = next<PFN_xrWaitFrame>("xrWaitFrame")(session, info, state);
    if (XR_SUCCEEDED(r)) g_ahead = static_cast<double>(state->predictedDisplayTime) * 1e-6 - our_time();  // a little more: shown soon
    return r;
}
bool answers(XrTime time) {
    static const double memory = std::getenv("FAKE_MEMORY") ? std::atof(std::getenv("FAKE_MEMORY")) : 0.0;
    static int blind = std::getenv("FAKE_BLIND") ? std::atoi(std::getenv("FAKE_BLIND")) : 0;
    if (blind > 0) return --blind, false;
    const double old = our_time() + g_ahead - static_cast<double>(time) * 1e-6;
    const bool known = memory <= 0.0 || old <= memory;
    static unsigned times = 0;
    if (!known && times++ % 50 == 0) std::fprintf(stderr, "[test] asked for the head %.0f ms ago (time %u)\n", old, times);
    return known;
}
XrResult XRAPI_CALL locate_space(XrSpace space, XrSpace base, XrTime time, XrSpaceLocation *location) {
    if (!answers(time)) return location->locationFlags = 0, XR_SUCCESS;
    const XrResult r = next<PFN_xrLocateSpace>("xrLocateSpace")(space, base, time, location);
    static const bool no_place = std::getenv("FAKE_NO_PLACE") != nullptr;
    static int place_at = std::getenv("FAKE_PLACE_AT") ? std::atoi(std::getenv("FAKE_PLACE_AT")) : 0;
    // FAKE_HEAD=<yaw>,<pitch>,<roll>,<x>,<y>,<z>: in degrees and metres, from ten seconds on.
    static const char *const head = std::getenv("FAKE_HEAD");
    static const double since = our_time();
    float v[6] = {};
    if (head && our_time() - since > 10000 && std::sscanf(head, "%f,%f,%f,%f,%f,%f", v, v + 1, v + 2, v + 3, v + 4, v + 5) == 6) {
        // FAKE_SWAY=<seconds>: it goes there and back in that time, for ever.
        static const double sway = std::getenv("FAKE_SWAY") ? std::atof(std::getenv("FAKE_SWAY")) : 0.0;
        if (sway > 0)
            for (float &one : v) one *= static_cast<float>(std::sin(static_cast<double>(time) * 1e-9 / sway * 6.2831853));
        const auto half = [&](int i) { return v[i] * 0.00872665f; };
        const float cy = std::cos(half(0)), sy = std::sin(half(0)), cp = std::cos(half(1)), sp = std::sin(half(1)), cr = std::cos(half(2)), sr = std::sin(half(2));
        location->pose.orientation = {cy * sp * cr + sy * cp * sr, sy * cp * cr - cy * sp * sr, cy * cp * sr - sy * sp * cr, cy * cp * cr + sy * sp * sr};
        location->pose.position.x += v[3], location->pose.position.y += v[4], location->pose.position.z += v[5];
    }
    if (no_place || (place_at > 0 && place_at-- > 0)) location->locationFlags &= ~(XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_POSITION_TRACKED_BIT), location->pose.position = {};
    return r;
}

XrResult XRAPI_CALL locate_views(XrSession session, const XrViewLocateInfo *info, XrViewState *state, std::uint32_t room, std::uint32_t *n, XrView *views) {
    if (std::getenv("FAKE_NO_VIEWS")) return XR_ERROR_TIME_INVALID;
    return next<PFN_xrLocateViews>("xrLocateViews")(session, info, state, room, n, views);
}

XrResult XRAPI_CALL get_proc(XrInstance instance, const char *name, PFN_xrVoidFunction *f) {
    const std::map<std::string, PFN_xrVoidFunction> ours{
        {"xrGetInstanceProcAddr", reinterpret_cast<PFN_xrVoidFunction>(get_proc)},
        {"xrSuggestInteractionProfileBindings", reinterpret_cast<PFN_xrVoidFunction>(suggest)},
        {"xrSyncActions", reinterpret_cast<PFN_xrVoidFunction>(sync)},
        {"xrGetActionStateBoolean", reinterpret_cast<PFN_xrVoidFunction>(get_boolean)},
        {"xrGetActionStateFloat", reinterpret_cast<PFN_xrVoidFunction>(get_float)},
        {"xrGetActionStateVector2f", reinterpret_cast<PFN_xrVoidFunction>(get_vector)},
        {"xrBeginFrame", reinterpret_cast<PFN_xrVoidFunction>(begin_frame)},
        {"xrEndFrame", reinterpret_cast<PFN_xrVoidFunction>(end_frame)},
        {"xrWaitFrame", reinterpret_cast<PFN_xrVoidFunction>(wait_frame)},
        {"xrLocateViews", reinterpret_cast<PFN_xrVoidFunction>(locate_views)},
        {"xrLocateSpace", reinterpret_cast<PFN_xrVoidFunction>(locate_space)},
        {"xrApplyHapticFeedback", reinterpret_cast<PFN_xrVoidFunction>(haptic)},
    };
    if (const auto it = ours.find(name); it != ours.end()) return *f = it->second, XR_SUCCESS;
    return g_next(instance, name, f);
}

XrResult XRAPI_CALL create(const XrInstanceCreateInfo *info, const XrApiLayerCreateInfo *layer, XrInstance *instance) {
    std::vector<const char *> rest;
    for (std::uint32_t i = 0; i < info->enabledExtensionCount; ++i) {
        if (std::strcmp(info->enabledExtensionNames[i], kExtension)) rest.push_back(info->enabledExtensionNames[i]);
        else g_asked = true;
    }
    XrInstanceCreateInfo without = *info;
    without.enabledExtensionCount = static_cast<std::uint32_t>(rest.size());
    without.enabledExtensionNames = rest.data();
    XrApiLayerCreateInfo below = *layer;
    below.nextInfo = layer->nextInfo->next;
    g_next = layer->nextInfo->nextGetInstanceProcAddr;
    const XrResult r = layer->nextInfo->nextCreateApiLayerInstance(&without, &below, instance);
    g_instance = *instance;
    if (const char *list = std::getenv("FAKE_CONTROLLERS")) {
        std::ifstream in(list);
        for (std::string line; std::getline(in, line);) {
            for (char &c : line) c = c == ',' ? ' ' : c;
            std::istringstream words(line);
            Press p{0, 0, "", 0, 0};
            if (words >> p.from >> p.to >> p.input >> p.x) words >> p.y, p.input = "/user/hand/" + p.input, g_presses.push_back(p);
        }
    }
    return r;
}

}  // namespace

extern "C" __attribute__((visibility("default"))) XrResult XRAPI_CALL xrNegotiateLoaderApiLayerInterface(const XrNegotiateLoaderInfo *, const char *, XrNegotiateApiLayerRequest *request) {
    request->layerInterfaceVersion = XR_CURRENT_LOADER_API_LAYER_VERSION;
    request->layerApiVersion = XR_MAKE_VERSION(1, 0, 0);
    request->getInstanceProcAddr = get_proc;
    request->createApiLayerInstance = create;
    return XR_SUCCESS;
}
