// Shows the game in an OpenXR headset.
//
// A mission is drawn as pairs of pictures, left eye then right eye. The game's
// thread asks for the head's place before each pair (next_pair). The pictures
// come out of the renderer a little later on the drawing thread, which does all
// the rest: it waits for the headset's frame, copies both pictures and hands
// them over with the pose they were drawn for, so the headset can correct for
// the last bit of motion. Everything else (menus, films) hangs on a flat screen
// in front of the player.
#include "xr.hpp"
#include "controller_panel.hpp"
#include "xr_input.hpp"

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#define XR_USE_GRAPHICS_API_VULKAN
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <mutex>
#include <thread>
#include <type_traits>
#include <vector>

#include "GS/Renderers/Vulkan/ggb_xr_link.hpp"

namespace ggb::xr {
namespace {

constexpr float kWantedRate = 72.0f;
constexpr float kScreenDistance = 2.5f, kScreenWidth = 2.6f;  // metres; the screen is 4:3
constexpr std::uint32_t kPairsAhead = 2;                      // that may be on their way to the headset
constexpr VkFormat kFormat = VK_FORMAT_R8G8B8A8_SRGB;         // the game's colours are already coded for a screen


PFN_vkGetInstanceProcAddr g_get_proc = nullptr;
XrInstance g_instance = XR_NULL_HANDLE;
XrSystemId g_system = XR_NULL_SYSTEM_ID;
XrSession g_session = XR_NULL_HANDLE;
XrSpace g_space = XR_NULL_HANDLE, g_head_space = XR_NULL_HANDLE;
bool g_has_rates = false;
std::atomic<bool> g_leaving{false};  // the headset's system asked the game to end
std::atomic<bool> g_running{false};
std::atomic<unsigned> g_rate{72};

// a pair of pictures on its way
struct Pair {
    std::uint32_t number = 0;
    View view{};          // as the game sees it, from straight ahead
    XrPosef head{{0, 0, 0, 1}, {0, 0, 0}};  // the same place as the headset sees it
    bool cockpit = false;  // the game draws its cockpit in it
};
std::mutex g_mutex;
std::condition_variable g_shown;
Pair g_pairs[16];                         // by number % 16
Pair g_screen_pair;                       // the head and the eyes as last seen from the menus; number stays 0
std::uint32_t g_last_pair = 0;            // the newest one handed over (or given up)
XrTime g_last_time = 0;                   // when the headset shows it
std::chrono::steady_clock::time_point g_last_time_told;  // when it was told, on our clock
XrDuration g_period = 13888889;
double g_interval = 13888889;             // from one pair to the next, lately

// Where the player sits and which way is straight ahead: a turn to the side and a
// place. Taken from the head when the game starts, when both sticks are pushed in
// and when the player recentres in the headset's own menu.
struct Seat {
    float yaw = 0;
    XrVector3f place{0, 0, 0};
};
bool g_seat_placed = false;                        // its place is known; under g_mutex
Seat g_seat;                                       // under g_mutex
std::atomic<XrTime> g_sit_down{1};                 // take a new one from this time on; 0: no

// A vector turned by a quaternion.
XrVector3f turned(const XrQuaternionf &q, XrVector3f v) {
    const XrVector3f t{2 * (q.y * v.z - q.z * v.y), 2 * (q.z * v.x - q.x * v.z), 2 * (q.x * v.y - q.y * v.x)};
    return {v.x + q.w * t.x + q.y * t.z - q.z * t.y, v.y + q.w * t.y + q.z * t.x - q.x * t.z, v.z + q.w * t.z + q.x * t.y - q.y * t.x};
}
XrQuaternionf about_y(float yaw) { return {0, std::sin(yaw / 2), 0, std::cos(yaw / 2)}; }
XrQuaternionf times(const XrQuaternionf &a, const XrQuaternionf &b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

// The player's seat; `head` is where the head is at `time`.
Seat seat(const XrPosef &head, bool placed, XrTime time) {
    const XrTime from = g_sit_down.load();
    const std::lock_guard lock(g_mutex);
    if (from && time >= from) {
        // which way the head looks, or its top when it looks almost straight up or down
        XrVector3f ahead = turned(head.orientation, {0, 0, -1});
        if (ahead.x * ahead.x + ahead.z * ahead.z < 0.04f) ahead = turned(head.orientation, {0, ahead.y < 0 ? 1.0f : -1.0f, 0});
        g_seat = {std::atan2(-ahead.x, -ahead.z), head.position};
        g_seat_placed = false;
        g_sit_down = 0;
        std::fprintf(stderr, "[xr] straight ahead is now %.0f degrees to the left\n", static_cast<double>(g_seat.yaw) * 57.29578);
    }
    if (placed && !g_seat_placed) g_seat.place = head.position, g_seat_placed = true;  // known only now
    return g_seat;
}

bool failed(XrResult r, const char *what) {
    if (XR_SUCCEEDED(r)) return false;
    char text[XR_MAX_RESULT_STRING_SIZE] = "?";
    if (g_instance) xrResultToString(g_instance, r, text);
    std::fprintf(stderr, "[xr] %s: %s (%d)\n", what, text, static_cast<int>(r));
    return true;
}

// For what may go wrong again with every picture: the first times, then every 500th.
void say_rarely(const char *what) {
    static std::atomic<unsigned> times{0};
    const unsigned n = times++;
    if (n < 10 || n % 500 == 0) std::fprintf(stderr, "[xr] %s (message %u)\n", what, n + 1);
}

template <typename F> F proc(const char *name) {
    PFN_xrVoidFunction f = nullptr;
    xrGetInstanceProcAddr(g_instance, name, &f);
    return reinterpret_cast<F>(f);
}

bool connect() {
    std::uint32_t n = 0;
    if (failed(xrEnumerateInstanceExtensionProperties(nullptr, 0, &n, nullptr), "no OpenXR runtime")) return false;
    std::vector<XrExtensionProperties> all(n, {XR_TYPE_EXTENSION_PROPERTIES});
    if (failed(xrEnumerateInstanceExtensionProperties(nullptr, n, &n, all.data()), "extensions")) return false;
    const auto has = [&](const char *name) {
        return std::any_of(all.begin(), all.end(), [&](const auto &e) { return !std::strcmp(e.extensionName, name); });
    };
    if (!has(XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME)) {
        std::fprintf(stderr, "[xr] this runtime has no XR_KHR_vulkan_enable2\n");
        return false;
    }
    std::vector<const char *> wanted{XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME};
    g_has_rates = has(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME);
    if (g_has_rates) wanted.push_back(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME);
    const bool frame_controllers = has(kFrameControllers);
    if (frame_controllers) wanted.push_back(kFrameControllers);
    XrInstanceCreateInfo info{XR_TYPE_INSTANCE_CREATE_INFO};
    std::strcpy(info.applicationInfo.applicationName, "Gungriffon Blaze VR");
    info.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
    info.enabledExtensionCount = static_cast<std::uint32_t>(wanted.size());
    info.enabledExtensionNames = wanted.data();
    if (failed(xrCreateInstance(&info, &g_instance), "xrCreateInstance")) return false;
    XrInstanceProperties about{XR_TYPE_INSTANCE_PROPERTIES};
    xrGetInstanceProperties(g_instance, &about);
    std::fprintf(stderr, "[xr] runtime %s %d.%d.%d\n", about.runtimeName, static_cast<int>(XR_VERSION_MAJOR(about.runtimeVersion)),
                 static_cast<int>(XR_VERSION_MINOR(about.runtimeVersion)), static_cast<int>(XR_VERSION_PATCH(about.runtimeVersion)));
    XrSystemGetInfo system{XR_TYPE_SYSTEM_GET_INFO};
    system.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    if (failed(xrGetSystem(g_instance, &system, &g_system), "no headset")) return false;
    input_create(g_instance, frame_controllers);
    XrGraphicsRequirementsVulkan2KHR needs{XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN2_KHR};
    return !failed(proc<PFN_xrGetVulkanGraphicsRequirements2KHR>("xrGetVulkanGraphicsRequirements2KHR")(g_instance, g_system, &needs), "graphics requirements");
}

void disconnect() {
    if (g_instance) xrDestroyInstance(g_instance);
    g_instance = XR_NULL_HANDLE;
}

VkResult create_instance(const VkInstanceCreateInfo *info, VkInstance *instance) {
    if (!g_get_proc) {
        void *library = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
        g_get_proc = library ? reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(library, "vkGetInstanceProcAddr")) : nullptr;
    }
    if (!g_get_proc) return VK_ERROR_INITIALIZATION_FAILED;
    if (!g_instance && !connect()) disconnect();
    if (!g_instance) return reinterpret_cast<PFN_vkCreateInstance>(g_get_proc(nullptr, "vkCreateInstance"))(info, nullptr, instance);
    XrVulkanInstanceCreateInfoKHR xr{XR_TYPE_VULKAN_INSTANCE_CREATE_INFO_KHR};
    xr.systemId = g_system;
    xr.pfnGetInstanceProcAddr = g_get_proc;
    xr.vulkanCreateInfo = info;
    VkResult result = VK_ERROR_INITIALIZATION_FAILED;
    if (failed(proc<PFN_xrCreateVulkanInstanceKHR>("xrCreateVulkanInstanceKHR")(g_instance, &xr, instance, &result), "xrCreateVulkanInstance"))
        return VK_ERROR_INITIALIZATION_FAILED;
    return result;
}

VkPhysicalDevice physical_device(VkInstance instance) {
    if (!g_instance) return VK_NULL_HANDLE;
    XrVulkanGraphicsDeviceGetInfoKHR info{XR_TYPE_VULKAN_GRAPHICS_DEVICE_GET_INFO_KHR};
    info.systemId = g_system;
    info.vulkanInstance = instance;
    VkPhysicalDevice device = VK_NULL_HANDLE;
    failed(proc<PFN_xrGetVulkanGraphicsDevice2KHR>("xrGetVulkanGraphicsDevice2KHR")(g_instance, &info, &device), "graphics device");
    return device;
}

VkResult create_device(VkPhysicalDevice physical, const VkDeviceCreateInfo *info, VkDevice *device) {
    if (!g_instance) return VK_ERROR_INITIALIZATION_FAILED;
    XrVulkanDeviceCreateInfoKHR xr{XR_TYPE_VULKAN_DEVICE_CREATE_INFO_KHR};
    xr.systemId = g_system;
    xr.pfnGetInstanceProcAddr = g_get_proc;
    xr.vulkanPhysicalDevice = physical;
    xr.vulkanCreateInfo = info;
    VkResult result = VK_ERROR_INITIALIZATION_FAILED;
    if (failed(proc<PFN_xrCreateVulkanDeviceKHR>("xrCreateVulkanDeviceKHR")(g_instance, &xr, device, &result), "xrCreateVulkanDevice"))
        return VK_ERROR_INITIALIZATION_FAILED;
    return result;
}

void start_panel(VkInstance instance, VkPhysicalDevice physical, VkDevice device, std::uint32_t queue_family);

void device_ready(VkInstance instance, VkPhysicalDevice physical, VkDevice device, std::uint32_t queue_family) {
    if (!g_instance) return;
    XrGraphicsBindingVulkan2KHR graphics{XR_TYPE_GRAPHICS_BINDING_VULKAN2_KHR};
    graphics.instance = instance;
    graphics.physicalDevice = physical;
    graphics.device = device;
    graphics.queueFamilyIndex = queue_family;
    XrSessionCreateInfo info{XR_TYPE_SESSION_CREATE_INFO};
    info.next = &graphics;
    info.systemId = g_system;
    if (failed(xrCreateSession(g_instance, &info, &g_session), "xrCreateSession")) {
        g_session = XR_NULL_HANDLE;
        return;
    }
    XrReferenceSpaceCreateInfo space{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    space.poseInReferenceSpace.orientation.w = 1.0f;
    space.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    failed(xrCreateReferenceSpace(g_session, &space, &g_space), "local space");
    space.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    failed(xrCreateReferenceSpace(g_session, &space, &g_head_space), "head space");
    input_start(g_session);
    start_panel(instance, physical, device, queue_family);
}

// Where the head is at `time`, and what the eyes see from there. False: not known; `pair` stays as it was.
// Both eyes share one straight-ahead direction and one symmetric picture that covers
// what either of them sees: the game cuts its scene off symmetrically.
bool locate(XrTime time, Pair &pair) {
    XrSpaceLocation head{XR_TYPE_SPACE_LOCATION};
    XrViewLocateInfo info{XR_TYPE_VIEW_LOCATE_INFO};
    info.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    info.displayTime = time;
    info.space = g_head_space;
    XrViewState state{XR_TYPE_VIEW_STATE};
    XrView eyes[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
    std::uint32_t n = 0;
    if (const XrResult r = xrLocateViews(g_session, &info, &state, 2, &n, eyes); XR_FAILED(r) || n != 2) {
        say_rarely(XR_FAILED(r) ? "the headset does not say what the eyes see" : "the headset does not have two eyes");
        return false;
    }
    float tan_x = 0, tan_y = 0;
    for (const XrView &eye : eyes) {
        const XrQuaternionf &o = eye.pose.orientation;
        const bool turned_eye = o.x * o.x + o.y * o.y + o.z * o.z + o.w * o.w > 0.5f;
        for (const float side : {std::tan(eye.fov.angleLeft), std::tan(eye.fov.angleRight)})
            for (const float up : {std::tan(eye.fov.angleUp), std::tan(eye.fov.angleDown)}) {
                const XrVector3f corner = turned_eye ? turned(o, {side, up, -1.0f}) : XrVector3f{side, up, -1.0f};  // lenses can point a little outward
                tan_x = std::max(tan_x, std::fabs(corner.x / corner.z));
                tan_y = std::max(tan_y, std::fabs(corner.y / corner.z));
            }
    }
    if (tan_x < 0.1f || tan_y < 0.1f) {
        say_rarely("the headset says that the eyes see nothing");
        return false;
    }
    pair.view.tan_x = std::min(tan_x, 3.0f);
    pair.view.tan_y = std::min(tan_y, 3.0f);
    pair.view.half_eye_distance = std::fabs(eyes[1].pose.position.x - eyes[0].pose.position.x) / 2;
    const XrResult r = xrLocateSpace(g_head_space, g_space, time, &head);
    if (XR_FAILED(r) || !(head.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT)) {
        say_rarely(XR_FAILED(r) ? "the headset does not answer where the head is" : "the headset does not know where the head is");
        const float *turn = pair.view.orientation;
        if (!turn[0] && !turn[1] && !turn[2] && !turn[3]) pair.view.orientation[3] = 1, pair.head.orientation = {0, 0, 0, 1};  // straight ahead
        return true;
    }
    const bool placed = head.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT;
    if (!placed) {  // only its direction, as in the dark: it stays where it was
        static std::atomic<bool> told{false};
        if (!told.exchange(true)) std::fprintf(stderr, "[xr] the headset knows the direction of the head only, not its place\n");
    }
    const auto &o = head.pose.orientation;
    const auto &p = head.pose.position;
    // the point between the eyes
    const XrVector3f between = turned(o, {(eyes[0].pose.position.x + eyes[1].pose.position.x) / 2, (eyes[0].pose.position.y + eyes[1].pose.position.y) / 2,
                                          (eyes[0].pose.position.z + eyes[1].pose.position.z) / 2});
    pair.head = {o, placed ? XrVector3f{p.x + between.x, p.y + between.y, p.z + between.z} : pair.head.position};
    const Seat chair = seat(pair.head, placed, time);
    const XrQuaternionf back = about_y(-chair.yaw), q = times(back, o);
    const XrVector3f at = turned(back, {pair.head.position.x - chair.place.x, pair.head.position.y - chair.place.y, pair.head.position.z - chair.place.z});
    const float orientation[4] = {q.x, q.y, q.z, q.w}, position[3] = {at.x, at.y, at.z};
    std::memcpy(pair.view.orientation, orientation, sizeof orientation);
    std::memcpy(pair.view.position, position, sizeof position);
    return true;
}

// One picture's images in the headset.
struct Target {
    XrSwapchain chain = XR_NULL_HANDLE;
    std::uint32_t width = 0, height = 0;
    std::vector<XrSwapchainImageVulkan2KHR> images;

    void close() {
        if (chain) xrDestroySwapchain(chain);
        *this = {};
    }
    bool open(std::uint32_t w, std::uint32_t h) {
        if (chain && w == width && h == height) return true;
        close();
        XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        info.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
        info.format = kFormat;
        info.sampleCount = info.faceCount = info.arraySize = info.mipCount = 1;
        info.width = w;
        info.height = h;
        if (failed(xrCreateSwapchain(g_session, &info, &chain), "xrCreateSwapchain")) {
            chain = XR_NULL_HANDLE;
            return false;
        }
        std::uint32_t n = 0;
        xrEnumerateSwapchainImages(chain, 0, &n, nullptr);
        images.assign(n, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR});
        width = w;
        height = h;
        return !failed(xrEnumerateSwapchainImages(chain, n, &n, reinterpret_cast<XrSwapchainImageBaseHeader *>(images.data())), "swapchain images");
    }
    bool fill(std::uint32_t w, std::uint32_t h, void (*copy)(VkImage)) {
        if (!open(w, h)) return false;
        std::uint32_t i = 0;
        if (failed(xrAcquireSwapchainImage(chain, nullptr, &i), "acquire")) return false;
        XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wait.timeout = 200'000'000;  // a fifth of a second
        const bool ready = xrWaitSwapchainImage(chain, &wait) == XR_SUCCESS;
        if (ready) copy(images[i].image);
        return !failed(xrReleaseSwapchainImage(chain, nullptr), "release") && ready;
    }
    XrSwapchainSubImage whole() const {
        return {chain, {{0, 0}, {static_cast<std::int32_t>(width), static_cast<std::int32_t>(height)}}, 0};
    }
};

Target g_eyes[2], g_screen;
bool g_frame_open = false, g_render = false, g_left_ok = false;
XrFrameState g_frame{XR_TYPE_FRAME_STATE};
std::chrono::steady_clock::time_point g_frame_told;
std::uint32_t g_last_tag = 0;

// The pictures of the two controllers, standing on the cockpit's middle instrument like levers
// (GGB_CONTROLLERS=1). A thread of its own draws it; here it only goes to the headset
// as two layers above the mission. Whatever goes wrong with it, the game goes on without.
class Panel {
public:
    void start(VkInstance instance, VkPhysicalDevice physical, VkDevice device, std::uint32_t family) {
        const char *on = std::getenv("GGB_CONTROLLERS");
        if (!on || !std::atoi(on)) return;
        const auto get_device = reinterpret_cast<PFN_vkGetDeviceProcAddr>(g_get_proc(instance, "vkGetDeviceProcAddr"));
        const auto memory_kinds = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(g_get_proc(instance, "vkGetPhysicalDeviceMemoryProperties"));
        if (!get_device || !memory_kinds) return;
        device_ = device;
        bool all = true;
        const auto find = [&](auto &f, const char *name) {
            f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(get_device(device, name));
            all = all && f;
        };
        find(vk_.GetDeviceQueue, "vkGetDeviceQueue"), find(vk_.CreateCommandPool, "vkCreateCommandPool"), find(vk_.DestroyCommandPool, "vkDestroyCommandPool");
        find(vk_.AllocateCommandBuffers, "vkAllocateCommandBuffers"), find(vk_.BeginCommandBuffer, "vkBeginCommandBuffer"), find(vk_.EndCommandBuffer, "vkEndCommandBuffer");
        find(vk_.CmdPipelineBarrier, "vkCmdPipelineBarrier"), find(vk_.CmdCopyBufferToImage, "vkCmdCopyBufferToImage"), find(vk_.QueueSubmit, "vkQueueSubmit");
        find(vk_.CreateFence, "vkCreateFence"), find(vk_.DestroyFence, "vkDestroyFence"), find(vk_.WaitForFences, "vkWaitForFences"), find(vk_.ResetFences, "vkResetFences");
        find(vk_.CreateBuffer, "vkCreateBuffer"), find(vk_.DestroyBuffer, "vkDestroyBuffer"), find(vk_.GetBufferMemoryRequirements, "vkGetBufferMemoryRequirements");
        find(vk_.AllocateMemory, "vkAllocateMemory"), find(vk_.FreeMemory, "vkFreeMemory"), find(vk_.BindBufferMemory, "vkBindBufferMemory"), find(vk_.MapMemory, "vkMapMemory");
        if (!all || !make(memory_kinds, physical, family)) {
            std::fprintf(stderr, "[xr] the picture of the controllers could not be set up; the game goes on without it\n");
            stop();
            return;
        }
        wanted_ = true;
        artist_ = std::thread([this] { draw(); });
        std::fprintf(stderr, "[xr] the controllers are shown in the cockpit\n");
    }

    // For the mission's next frame, on the drawing thread. Null: nothing to show.
    const XrCompositionLayerQuad *layers(const Seat &chair, const View &view) {
        scale_ = std::clamp(view.tan_y / kView, 0.4f, 1.0f);
        if (!wanted_) return nullptr;
        in_mission_ = true;
        if (!send()) {
            if (++troubles_ > 20) {
                std::fprintf(stderr, "[xr] the picture of the controllers is switched off: it did not reach the headset\n");
                wanted_ = false;
            }
            return in_headset_ && wanted_ ? place(chair) : nullptr;
        }
        troubles_ = 0;
        return in_headset_ ? place(chair) : nullptr;
    }
    void rest() { in_mission_ = false; }

    // Before the session and the device go.
    void stop() {
        wanted_ = false;
        if (artist_.joinable()) artist_.join();
        for (Slot &s : slots_)
            if (s.state == kSent) vk_.WaitForFences(device_, 1, &s.done, VK_TRUE, 1'000'000'000);
        target_.close();
        for (Slot &s : slots_) {
            if (s.done) vk_.DestroyFence(device_, s.done, nullptr);
            if (s.buffer) vk_.DestroyBuffer(device_, s.buffer, nullptr);
            if (s.memory) vk_.FreeMemory(device_, s.memory, nullptr);
            s.buffer = VK_NULL_HANDLE, s.memory = VK_NULL_HANDLE, s.commands = VK_NULL_HANDLE, s.done = VK_NULL_HANDLE, s.mapped = nullptr, s.state = kFree;
        }
        if (pool_) vk_.DestroyCommandPool(device_, pool_, nullptr);
        pool_ = VK_NULL_HANDLE;
        in_headset_ = false;
    }

private:
    // In the Steam Frame's view (59 degrees down) the middle instrument begins 41 degrees below
    // straight ahead. It moves with the size of the view, and so do the levers on it.
    // The ladders beside them are much further away: when the head moves aside, one slides over
    // the other. This far in, that takes about 30 cm.
    static constexpr float kView = 1.66f, kSide = 0.46f, kDown = 0.62f, kWide = 0.45f;  // tangents
    static constexpr float kAway = 1.3f, kLean = 20 / 57.29578f;  // metres: before the gun, which they can cover; how far the tops lean inwards
    static constexpr VkDeviceSize kBytes = VkDeviceSize{ControllerPanel::kWidth} * ControllerPanel::kHeight * 4;

    // The artist fills a free slot; the drawing thread sends it, and frees it when the copy is done.
    enum { kFree, kFull, kSent };
    struct Slot {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        void *mapped = nullptr;
        VkCommandBuffer commands = VK_NULL_HANDLE;
        VkFence done = VK_NULL_HANDLE;
        std::atomic<int> state{kFree};
    };


    bool make(PFN_vkGetPhysicalDeviceMemoryProperties memory_kinds, VkPhysicalDevice physical, std::uint32_t family) {
        vk_.GetDeviceQueue(device_, family, 0, &queue_);
        VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        pool.queueFamilyIndex = family;
        if (vk_.CreateCommandPool(device_, &pool, nullptr, &pool_) != VK_SUCCESS) return pool_ = VK_NULL_HANDLE, false;
        VkPhysicalDeviceMemoryProperties kinds;
        memory_kinds(physical, &kinds);
        for (Slot &s : slots_) {
            VkBufferCreateInfo buffer{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            buffer.size = kBytes;
            buffer.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
            if (vk_.CreateBuffer(device_, &buffer, nullptr, &s.buffer) != VK_SUCCESS) return s.buffer = VK_NULL_HANDLE, false;
            VkMemoryRequirements needs;
            vk_.GetBufferMemoryRequirements(device_, s.buffer, &needs);
            VkMemoryAllocateInfo memory{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            memory.allocationSize = needs.size;
            constexpr VkMemoryPropertyFlags kind = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
            while (memory.memoryTypeIndex < kinds.memoryTypeCount &&
                   (!(needs.memoryTypeBits >> memory.memoryTypeIndex & 1) || (kinds.memoryTypes[memory.memoryTypeIndex].propertyFlags & kind) != kind))
                ++memory.memoryTypeIndex;
            if (memory.memoryTypeIndex == kinds.memoryTypeCount || vk_.AllocateMemory(device_, &memory, nullptr, &s.memory) != VK_SUCCESS) return s.memory = VK_NULL_HANDLE, false;
            VkCommandBufferAllocateInfo commands{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
            commands.commandPool = pool_;
            commands.commandBufferCount = 1;
            const VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            if (vk_.BindBufferMemory(device_, s.buffer, s.memory, 0) != VK_SUCCESS || vk_.MapMemory(device_, s.memory, 0, VK_WHOLE_SIZE, 0, &s.mapped) != VK_SUCCESS ||
                vk_.AllocateCommandBuffers(device_, &commands, &s.commands) != VK_SUCCESS)
                return false;
            if (vk_.CreateFence(device_, &fence, nullptr, &s.done) != VK_SUCCESS) return s.done = VK_NULL_HANDLE, false;
        }
        return target_.open(ControllerPanel::kWidth, ControllerPanel::kHeight);
    }

    void draw() {
        ControllerPanel panel;
        bool changed = panel.update({});  // at once, so that it is there when the first mission begins
        while (wanted_) {
            if (in_mission_) changed = panel.update(input_shown()) || changed;
            const bool waiting = std::any_of(std::begin(slots_), std::end(slots_), [](const Slot &s) { return s.state == kFull; });
            const auto free = std::find_if(std::begin(slots_), std::end(slots_), [](const Slot &s) { return s.state == kFree; });
            if (changed && !waiting && free != std::end(slots_)) {
                std::memcpy(free->mapped, panel.pixels().data(), kBytes);
                free->state = kFull;
                changed = false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(in_mission_ ? 10 : 50));
        }
    }

    // Hands over the picture that is ready, if there is one. False: that failed.
    bool send() {
        Slot *full = nullptr;
        for (Slot &s : slots_) {
            if (s.state == kSent && vk_.WaitForFences(device_, 1, &s.done, VK_TRUE, 0) == VK_SUCCESS && vk_.ResetFences(device_, 1, &s.done) == VK_SUCCESS) s.state = kFree;
            if (s.state == kFull) full = &s;
        }
        if (!full) return true;
        std::uint32_t i = 0;
        if (XR_FAILED(xrAcquireSwapchainImage(target_.chain, nullptr, &i))) return false;
        XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wait.timeout = 20'000'000;
        const bool good = xrWaitSwapchainImage(target_.chain, &wait) == XR_SUCCESS && copy(*full, target_.images[i].image);
        return XR_SUCCEEDED(xrReleaseSwapchainImage(target_.chain, nullptr)) && good;
    }

    bool copy(Slot &s, VkImage image) {
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (vk_.BeginCommandBuffer(s.commands, &begin) != VK_SUCCESS) return false;
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vk_.CmdPipelineBarrier(s.commands, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        VkBufferImageCopy whole{};
        whole.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        whole.imageExtent = {ControllerPanel::kWidth, ControllerPanel::kHeight, 1};
        vk_.CmdCopyBufferToImage(s.commands, s.buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &whole);
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        vk_.CmdPipelineBarrier(s.commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        if (vk_.EndCommandBuffer(s.commands) != VK_SUCCESS) return false;
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &s.commands;
        if (vk_.QueueSubmit(queue_, 1, &submit, s.done) != VK_SUCCESS) return false;
        s.state = kSent;
        in_headset_ = true;
        return true;
    }

    // Fixed to the seat like the rest of the cockpit, each turned towards the player's eyes.
    const XrCompositionLayerQuad *place(const Seat &chair) {
        for (int hand = 0; hand < 2; ++hand) {
            const float side = hand ? kSide * scale_ : -kSide * scale_, forward = std::hypot(1.0f, side);
            const float aside = std::atan(side), down = std::atan(kDown * scale_ / forward), lean = hand ? kLean : -kLean;
            const float wide = kWide * scale_ * kAway * std::cos(aside) * std::cos(down);
            const XrQuaternionf towards = times(about_y(chair.yaw - aside), {std::sin(-down / 2), 0, 0, std::cos(down / 2)});
            const XrVector3f away = turned(towards, {0, 0, -kAway});
            XrCompositionLayerQuad &quad = quads_[hand];
            quad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
            quad.space = g_space;
            quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
            quad.subImage = target_.whole();
            quad.subImage.imageRect.extent.width /= 2;
            quad.subImage.imageRect.offset.x = hand * quad.subImage.imageRect.extent.width;
            quad.pose = {times(towards, {0, 0, std::sin(lean / 2), std::cos(lean / 2)}), {chair.place.x + away.x, chair.place.y + away.y, chair.place.z + away.z}};
            quad.size = {wide, wide * ControllerPanel::kHeight * 2 / ControllerPanel::kWidth};
        }
        return quads_;
    }

    struct {
        PFN_vkGetDeviceQueue GetDeviceQueue;
        PFN_vkCreateCommandPool CreateCommandPool;
        PFN_vkDestroyCommandPool DestroyCommandPool;
        PFN_vkAllocateCommandBuffers AllocateCommandBuffers;
        PFN_vkBeginCommandBuffer BeginCommandBuffer;
        PFN_vkEndCommandBuffer EndCommandBuffer;
        PFN_vkCmdPipelineBarrier CmdPipelineBarrier;
        PFN_vkCmdCopyBufferToImage CmdCopyBufferToImage;
        PFN_vkQueueSubmit QueueSubmit;
        PFN_vkCreateFence CreateFence;
        PFN_vkDestroyFence DestroyFence;
        PFN_vkWaitForFences WaitForFences;
        PFN_vkResetFences ResetFences;
        PFN_vkCreateBuffer CreateBuffer;
        PFN_vkDestroyBuffer DestroyBuffer;
        PFN_vkGetBufferMemoryRequirements GetBufferMemoryRequirements;
        PFN_vkAllocateMemory AllocateMemory;
        PFN_vkFreeMemory FreeMemory;
        PFN_vkBindBufferMemory BindBufferMemory;
        PFN_vkMapMemory MapMemory;
    } vk_{};
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    Slot slots_[3];
    unsigned troubles_ = 0;
    float scale_ = 1;
    Target target_;
    XrCompositionLayerQuad quads_[2] = {{XR_TYPE_COMPOSITION_LAYER_QUAD}, {XR_TYPE_COMPOSITION_LAYER_QUAD}};
    std::thread artist_;
    std::atomic<bool> wanted_{false}, in_mission_{false};
    bool in_headset_ = false;  // a picture has arrived there
} g_panel;

void start_panel(VkInstance instance, VkPhysicalDevice physical, VkDevice device, std::uint32_t queue_family) { g_panel.start(instance, physical, device, queue_family); }

void ask_for_rate() {
    if (!g_has_rates) return;
    failed(proc<PFN_xrRequestDisplayRefreshRateFB>("xrRequestDisplayRefreshRateFB")(g_session, kWantedRate), "refresh rate");
}

void events() {
    for (;;) {
        XrEventDataBuffer event{XR_TYPE_EVENT_DATA_BUFFER};
        if (xrPollEvent(g_instance, &event) != XR_SUCCESS) return;
        if (event.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING) {
            const auto &change = *reinterpret_cast<const XrEventDataReferenceSpaceChangePending *>(&event);
            if (change.referenceSpaceType == XR_REFERENCE_SPACE_TYPE_LOCAL) g_sit_down = std::max<XrTime>(change.changeTime, 1);
        }
        if (event.type != XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) continue;
        const XrSessionState state = reinterpret_cast<const XrEventDataSessionStateChanged *>(&event)->state;
        std::fprintf(stderr, "[xr] session state %d\n", static_cast<int>(state));
        if (state == XR_SESSION_STATE_READY) {
            XrSessionBeginInfo info{XR_TYPE_SESSION_BEGIN_INFO};
            info.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
            if (failed(xrBeginSession(g_session, &info), "xrBeginSession")) continue;
            ask_for_rate();
            g_running = true;
        } else if (state == XR_SESSION_STATE_STOPPING) {
            g_running = false;
            g_frame_open = false;
            failed(xrEndSession(g_session), "xrEndSession");
        } else if (state == XR_SESSION_STATE_EXITING || state == XR_SESSION_STATE_LOSS_PENDING) {
            g_running = false;
            g_leaving = true;
        }
        g_shown.notify_all();
    }
}

bool begin() {
    g_frame = {XR_TYPE_FRAME_STATE};
    if (failed(xrWaitFrame(g_session, nullptr, &g_frame), "xrWaitFrame")) return false;
    g_frame_told = std::chrono::steady_clock::now();
    if (failed(xrBeginFrame(g_session, nullptr), "xrBeginFrame")) return false;
    g_frame_open = true;
    g_render = g_frame.shouldRender;
    if (g_frame.predictedDisplayPeriod > 0) {
        const auto rate = static_cast<unsigned>(std::lround(1e9 / static_cast<double>(g_frame.predictedDisplayPeriod)));
        // a runtime that slows a program down for a while reports odd values
        if (rate > 60 && rate <= 120 && rate != g_rate.exchange(rate)) std::fprintf(stderr, "[xr] %u pictures per second\n", rate);
    }
    return true;
}

// `above` are two that are drawn over `layer` and not without it.
void end(const XrCompositionLayerBaseHeader *layer, const XrCompositionLayerQuad *above = nullptr) {
    if (!g_frame_open) return;
    g_frame_open = false;
    XrFrameEndInfo info{XR_TYPE_FRAME_END_INFO};
    info.displayTime = g_frame.predictedDisplayTime;
    info.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    const XrCompositionLayerBaseHeader *const layers[] = {layer, reinterpret_cast<const XrCompositionLayerBaseHeader *>(above), reinterpret_cast<const XrCompositionLayerBaseHeader *>(above ? above + 1 : nullptr)};
    info.layerCount = !layer ? 0 : above ? 3 : 1;
    info.layers = layers;
    failed(xrEndFrame(g_session, &info), "xrEndFrame");
}

// GGB_XR_LOG=1: every 300 pairs, how many the headset had to wait for.
void count(std::uint32_t number) {
    static const bool on = std::getenv("GGB_XR_LOG") != nullptr;
    static std::uint32_t pairs = 0, first = 0;
    static XrTime since = 0, before = 0;
    static long long late = 0;
    if (!on) return;
    if (before) late += std::max(0ll, std::llround(static_cast<double>(g_frame.predictedDisplayTime - before) / static_cast<double>(g_period)) - 1);
    before = g_frame.predictedDisplayTime;
    if (!pairs++) since = before, first = number, late = 0;
    if (pairs < 301) return;
    std::fprintf(stderr, "[xr] %.1f pairs per second, %lld headset frames without a new pair, %u pairs lost\n",
                 300e9 / static_cast<double>(before - since), late, number - first - 300);
    pairs = 0;
}

void tell_time() {  // under g_mutex
    g_last_time = g_frame.predictedDisplayTime;
    g_last_time_told = g_frame_told;
}

void show_pair(std::uint32_t tag, std::uint32_t width, std::uint32_t height, void (*copy)(VkImage)) {
    const std::uint32_t number = tag >> 2;
    if ((tag & 3) == 1) {
        if (g_frame_open) end(nullptr);  // the last pair's right eye never came
        if (!begin()) return;
        g_left_ok = g_render && g_eyes[0].fill(width, height, copy);
        return;
    }
    if (!g_frame_open) return;
    const bool ok = g_left_ok && g_eyes[1].fill(width, height, copy);
    Pair pair;
    Seat chair;
    {
        const std::lock_guard lock(g_mutex);
        pair = g_pairs[number % 16];
        chair = g_seat;
    }
    XrCompositionLayerProjectionView views[2] = {{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}, {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}};
    const float half = std::atan(pair.view.tan_x), high = std::atan(pair.view.tan_y);
    for (int eye = 0; eye < 2; ++eye) {
        const float side = eye ? pair.view.half_eye_distance : -pair.view.half_eye_distance;
        const XrVector3f &p = pair.head.position, aside = turned(pair.head.orientation, {side, 0, 0});
        views[eye].pose = {pair.head.orientation, {p.x + aside.x, p.y + aside.y, p.z + aside.z}};
        views[eye].fov = {-half, half, high, -high};
        views[eye].subImage = g_eyes[eye].whole();
    }
    XrCompositionLayerProjection layer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    layer.space = g_space;
    layer.viewCount = 2;
    layer.views = views;
    const bool good = ok && pair.number == number;
    end(good ? reinterpret_cast<const XrCompositionLayerBaseHeader *>(&layer) : nullptr, good && pair.cockpit ? g_panel.layers(chair, pair.view) : nullptr);
    count(number);
    {
        const std::lock_guard lock(g_mutex);
        const double since = static_cast<double>(g_frame.predictedDisplayTime - g_last_time);
        if (g_last_time && since > 0) g_interval += 0.2 * (std::min(since, 1e8) - g_interval);
        g_last_pair = number;
        tell_time();
        if (g_frame.predictedDisplayPeriod > 0) g_period = g_frame.predictedDisplayPeriod;
    }
    g_shown.notify_all();
}

void show_screen(std::uint32_t width, std::uint32_t height, void (*copy)(VkImage)) {
    g_panel.rest();
    if (g_frame_open) end(nullptr);
    if (!begin()) return;
    XrCompositionLayerQuad layer{XR_TYPE_COMPOSITION_LAYER_QUAD};
    layer.space = g_space;
    layer.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
    Pair now;
    const bool known = locate(g_frame.predictedDisplayTime, now);  // also takes the seat
    Seat chair;
    {
        const std::lock_guard lock(g_mutex);
        if (known) g_screen_pair = now;
        chair = g_seat;
    }
    const XrQuaternionf facing = about_y(chair.yaw);
    const XrVector3f away = turned(facing, {0, 0, -kScreenDistance});
    layer.pose = {facing, {chair.place.x + away.x, chair.place.y + away.y, chair.place.z + away.z}};
    layer.size = {kScreenWidth, kScreenWidth * 0.75f};
    const bool ok = g_render && g_screen.fill(width, height, copy);
    layer.subImage = g_screen.whole();
    end(ok ? reinterpret_cast<const XrCompositionLayerBaseHeader *>(&layer) : nullptr);
    const std::lock_guard lock(g_mutex);
    tell_time();
}

bool picture(std::uint32_t tag, std::uint32_t width, std::uint32_t height, void (*copy)(VkImage)) {
    if (!g_session) return false;
    events();
    if (!g_running) return false;
    if (tag && tag == g_last_tag) return true;  // the game showed this picture for another refresh
    g_last_tag = tag;
    if (!width || !height) return true;
    if (tag) show_pair(tag, width, height, copy);
    else show_screen(width, height, copy);
    return true;
}

void close() {
    g_running = false;
    g_shown.notify_all();
    input_stop();
    if (g_session) {
        if (g_frame_open) end(nullptr);
        g_panel.stop();
        for (Target *t : {&g_eyes[0], &g_eyes[1], &g_screen}) t->close();
        xrDestroySession(g_session);
        g_session = XR_NULL_HANDLE;
    }
    disconnect();
}

constexpr Link kLink{create_instance, physical_device, create_device, device_ready, picture, close};

[[maybe_unused]] const bool g_wanted = [] {
    const char *on = std::getenv("GGB_XR");
    if (on && std::atoi(on)) {
        g_link = &kLink;
        // Asked once, before the graphics start. A headset that was just put on may need a moment.
        headset_pad::g_present = [] {
            for (int tries = 0; tries < 20 && !g_instance; ++tries) {
                if (tries) std::this_thread::sleep_for(std::chrono::milliseconds(500));
                if (connect()) break;
                const bool again = g_instance != XR_NULL_HANDLE;  // the runtime is there, only the headset is not
                disconnect();
                if (!again && tries >= 3) break;
            }
            if (!g_instance) {
                std::fprintf(stderr, "[xr] no headset: the game runs in a window\n");
                g_link = nullptr;
            }
            return g_instance != XR_NULL_HANDLE;
        };
        headset_pad::g_read = [](headset_pad::State &state) {
            bool recentre = false;
            const bool known = input_read(state, recentre);
            if (recentre) g_sit_down = 1;
            return known;
        };
        headset_pad::g_rumble = input_rumble;
        headset_pad::g_leaving = [] { return g_leaving.load(); };
    }
    return true;
}();

}  // namespace

bool running() { return g_running; }
unsigned rate() { return g_rate; }

void cockpit_drawn(std::uint32_t number) {
    const std::lock_guard lock(g_mutex);
    if (Pair &pair = g_pairs[number % 16]; pair.number == number) pair.cockpit = true;
}

bool next_pair(std::uint32_t number, View &view) {
    if (!g_running) return false;
    static Pair last;
    XrTime time;
    {
        // The drawing thread keeps the headset's beat, and so the game keeps it too.
        std::unique_lock lock(g_mutex);
        const auto under_way = [&] { return last.number > g_last_pair ? last.number - g_last_pair : 0u; };
        if (!g_shown.wait_for(lock, std::chrono::milliseconds(100), [&] { return !g_running || under_way() < kPairsAhead; })) {
            say_rarely("a pair of pictures was not shown in time");
            g_last_pair = last.number;  // do not wait for it again
        }
        if (!g_running) return false;
        const double interval = std::max(g_interval, static_cast<double>(g_period));
        time = g_last_time + static_cast<XrDuration>((under_way() + 1) * interval);
        // After a pause (loading, a wait) that lies in the past, where a headset may no longer know the head's place.
        const auto since = std::chrono::steady_clock::now() - g_last_time_told;
        time = std::max(time, g_last_time + static_cast<XrTime>(std::chrono::duration_cast<std::chrono::nanoseconds>(since).count()));
        if (!g_last_time) time = 0;
    }
    Pair pair = last;
    if (time <= 0 || !locate(time, pair)) {
        // It goes on with the last place that is known: from a picture before, or from the screen in the menus.
        if (!pair.number) {
            const std::lock_guard lock(g_mutex);
            pair = g_screen_pair;
        }
        if (!pair.view.tan_x) {
            say_rarely("nothing is known about the head yet");
            return false;
        }
        if (time <= 0) return false;
    }
    pair.view.seconds = static_cast<double>(time) * 1e-9;
    if (!last.number)
        std::fprintf(stderr, "[xr] a mission begins: each eye sees %.1f x %.1f degrees, the eyes are %.1f mm apart\n", 2 * std::atan(pair.view.tan_x) * 57.29578f,
                     2 * std::atan(pair.view.tan_y) * 57.29578f, pair.view.half_eye_distance * 2000);
    pair.number = number;
    last = pair;
    view = pair.view;
    const std::lock_guard lock(g_mutex);
    g_pairs[number % 16] = pair;
    return true;
}

}  // namespace ggb::xr
