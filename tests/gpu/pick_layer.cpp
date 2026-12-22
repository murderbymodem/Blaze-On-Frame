// A Vulkan layer that leaves out parts of a program's drawing while it runs, so that a
// script can find the part that makes the kernel report "gpu fault"
// (installer/find-fault.sh, docs/NOTES.md). No game code.
//
// The file $GGB_PICK holds the wish, read again before every command buffer:
//     <number> [without <kind>...] [only <pipeline>...] [wait] [pause <ms>]
// kinds: draws copies clears dispatches queries. A pipeline is named by its content,
// so its name stays the same in every run. "wait" waits after every submission until
// the chip is done, "pause" sleeps before it.
// $GGB_PICK.log gets: "ack <number>" once the wish holds, "used <pipeline> <draws>"
// for the time since the last wish, and a description of every pipeline when it is made.
#include <vulkan/vk_layer.h>
#include <vulkan/vulkan.h>

#include <sys/stat.h>
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

std::mutex g_lock;
PFN_vkGetInstanceProcAddr g_next_instance;
PFN_vkGetDeviceProcAddr g_next_device;
VkInstance g_instance;
VkDevice g_device;

struct Wish {
    std::string number = "0";
    bool draws = true, copies = true, clears = true, dispatches = true, queries = true, all_pipelines = true, wait = false;
    int pause = 0;
    std::set<std::string> only;
} g_wish;
struct Stage { std::vector<std::uint32_t> code; };
std::unordered_map<std::uint64_t, Stage> g_shaders;
std::unordered_map<std::uint64_t, std::string> g_names;        // pipeline -> name
std::unordered_map<std::string, unsigned long> g_used;
std::unordered_map<VkCommandBuffer, std::string> g_bound[2];   // draws, dispatches
FILE *g_log;
timespec g_seen{};

const char *path() { static const char *p = std::getenv("GGB_PICK"); return p ? p : "/dev/null"; }

FILE *log() {
    if (!g_log) g_log = std::fopen((std::string(path()) + ".log").c_str(), "a");
    return g_log ? g_log : stderr;
}

struct Hash {
    std::uint64_t value = 14695981039346656037ull;
    void bytes(const void *data, std::size_t size) { for (std::size_t i = 0; i < size; ++i) value = (value ^ static_cast<const unsigned char *>(data)[i]) * 1099511628211ull; }
    template <class T> void add(const T &v) { bytes(&v, sizeof v); }
    std::string name() const { char s[20]; std::snprintf(s, sizeof s, "%012llx", static_cast<unsigned long long>(value & 0xffffffffffffull)); return s; }
};

void read_wish() {  // with g_lock held
    struct stat st{};
    if (stat(path(), &st) != 0 || (st.st_mtim.tv_sec == g_seen.tv_sec && st.st_mtim.tv_nsec == g_seen.tv_nsec)) return;
    std::ifstream in(path());
    std::string line, word, list;
    if (!std::getline(in, line)) return;
    g_seen = st.st_mtim;
    std::istringstream words(line);
    Wish w;
    words >> w.number;
    while (words >> word) {
        if (word == "without" || word == "only") { list = word; if (word == "only") w.all_pipelines = false; }
        else if (word == "wait") w.wait = true;
        else if (word == "pause") words >> w.pause;
        else if (list == "only") w.only.insert(word);
        else if (word == "draws") w.draws = false;
        else if (word == "copies") w.copies = false;
        else if (word == "clears") w.clears = false;
        else if (word == "dispatches") w.dispatches = false;
        else if (word == "queries") w.queries = false;
    }
    for (const auto &[name, n] : g_used) std::fprintf(log(), "used %s %lu\n", name.c_str(), n);
    g_used.clear();
    g_wish = w;
    std::fprintf(log(), "ack %s\n", w.number.c_str());
    std::fflush(log());
}

__attribute__((destructor)) void tell_used() {  // what was drawn since the last wish, when the game ends
    if (!g_log) return;
    for (const auto &[name, n] : g_used) std::fprintf(g_log, "used %s %lu\n", name.c_str(), n);
    std::fflush(g_log);
}

#define NEXT(name) static const auto next = reinterpret_cast<PFN_##name>(g_next_device(g_device, #name))

VKAPI_ATTR VkResult VKAPI_CALL CreateShaderModule(VkDevice d, const VkShaderModuleCreateInfo *info, const VkAllocationCallbacks *a, VkShaderModule *out) {
    NEXT(vkCreateShaderModule);
    const VkResult r = next(d, info, a, out);
    std::lock_guard hold(g_lock);
    if (r == VK_SUCCESS) g_shaders[(std::uint64_t)*out] = {{info->pCode, info->pCode + info->codeSize / 4}};
    return r;
}

void add_stage(Hash &h, std::string &text, const VkPipelineShaderStageCreateInfo &s) {
    const auto &code = g_shaders[(std::uint64_t)s.module].code;
    Hash own;
    own.bytes(code.data(), code.size() * 4);
    h.add(s.stage), h.add(own.value);
    text += " stage" + std::to_string(s.stage) + "=" + own.name();
    static std::set<std::uint64_t> written;
    if (written.insert(own.value).second) {
        const std::string file = std::string(path()) + "." + own.name() + ".spv";
        if (FILE *f = std::fopen(file.c_str(), "wb")) std::fwrite(code.data(), 4, code.size(), f), std::fclose(f);
    }
    if (s.pSpecializationInfo) {
        const auto &c = *s.pSpecializationInfo;
        h.bytes(c.pData, c.dataSize);
        for (std::uint32_t i = 0; i < c.mapEntryCount; ++i) {
            std::uint32_t v = 0;
            std::memcpy(&v, static_cast<const char *>(c.pData) + c.pMapEntries[i].offset, c.pMapEntries[i].size < 4 ? c.pMapEntries[i].size : 4);
            h.add(c.pMapEntries[i].constantID);
            text += "," + std::to_string(c.pMapEntries[i].constantID) + ":" + std::to_string(v);
        }
    }
}

VKAPI_ATTR VkResult VKAPI_CALL CreateGraphicsPipelines(VkDevice d, VkPipelineCache cache, std::uint32_t n, const VkGraphicsPipelineCreateInfo *info, const VkAllocationCallbacks *a, VkPipeline *out) {
    NEXT(vkCreateGraphicsPipelines);
    const VkResult r = next(d, cache, n, info, a, out);
    std::lock_guard hold(g_lock);
    for (std::uint32_t i = 0; r == VK_SUCCESS && i < n; ++i) {
        const auto &p = info[i];
        Hash h;
        std::string text;
        for (std::uint32_t s = 0; s < p.stageCount; ++s) add_stage(h, text, p.pStages[s]);
        char line[300];
        std::uint32_t topology = p.pInputAssemblyState ? p.pInputAssemblyState->topology : 0, attributes = p.pVertexInputState ? p.pVertexInputState->vertexAttributeDescriptionCount : 0;
        const auto *z = p.pDepthStencilState;
        const auto *b = p.pColorBlendState;
        VkPipelineColorBlendAttachmentState mix{};
        if (b && b->attachmentCount) mix = b->pAttachments[0];
        const std::uint32_t depth[4] = {z ? z->depthTestEnable : 0, z ? z->depthWriteEnable : 0, z ? (std::uint32_t)z->depthCompareOp : 0, z ? z->stencilTestEnable : 0};
        h.add(topology), h.add(attributes), h.add(depth), h.add(mix), h.add(p.subpass), h.add(p.flags);
        std::snprintf(line, sizeof line, " topology %u attributes %u depth %u,%u,%u stencil %u targets %u blend %u,%u,%u,%u,%u,%u,%u mask %u flags %x", topology, attributes, depth[0], depth[1], depth[2], depth[3],
                      b ? b->attachmentCount : 0, mix.blendEnable, mix.srcColorBlendFactor, mix.dstColorBlendFactor, mix.colorBlendOp, mix.srcAlphaBlendFactor, mix.dstAlphaBlendFactor, mix.alphaBlendOp, mix.colorWriteMask, p.flags);
        const std::string name = h.name();
        g_names[(std::uint64_t)out[i]] = name;
        std::fprintf(log(), "made %s%s%s\n", name.c_str(), text.c_str(), line);
    }
    std::fflush(log());
    return r;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateComputePipelines(VkDevice d, VkPipelineCache cache, std::uint32_t n, const VkComputePipelineCreateInfo *info, const VkAllocationCallbacks *a, VkPipeline *out) {
    NEXT(vkCreateComputePipelines);
    const VkResult r = next(d, cache, n, info, a, out);
    std::lock_guard hold(g_lock);
    for (std::uint32_t i = 0; r == VK_SUCCESS && i < n; ++i) {
        Hash h;
        std::string text;
        add_stage(h, text, info[i].stage);
        g_names[(std::uint64_t)out[i]] = h.name();
        std::fprintf(log(), "made %s%s\n", h.name().c_str(), text.c_str());
    }
    std::fflush(log());
    return r;
}

VKAPI_ATTR VkResult VKAPI_CALL BeginCommandBuffer(VkCommandBuffer c, const VkCommandBufferBeginInfo *info) {
    NEXT(vkBeginCommandBuffer);
    { std::lock_guard hold(g_lock); read_wish(); }
    return next(c, info);
}

VKAPI_ATTR void VKAPI_CALL CmdBindPipeline(VkCommandBuffer c, VkPipelineBindPoint point, VkPipeline p) {
    NEXT(vkCmdBindPipeline);
    { std::lock_guard hold(g_lock); g_bound[point == VK_PIPELINE_BIND_POINT_COMPUTE][c] = g_names[(std::uint64_t)p]; }
    next(c, point, p);
}

bool wanted(VkCommandBuffer c, int which) {
    std::lock_guard hold(g_lock);
    const std::string &name = g_bound[which][c];
    if (!(which ? g_wish.dispatches : g_wish.draws) || (!g_wish.all_pipelines && !g_wish.only.count(name))) return false;
    ++g_used[name];
    return true;
}
bool kind(bool Wish::*which) { std::lock_guard hold(g_lock); return g_wish.*which; }

#define PASS(name, when, params, args) \
    VKAPI_ATTR void VKAPI_CALL name params { NEXT(vk##name); if (when) next args; }
PASS(CmdDraw, wanted(c, 0), (VkCommandBuffer c, std::uint32_t v, std::uint32_t i, std::uint32_t fv, std::uint32_t fi), (c, v, i, fv, fi))
PASS(CmdDrawIndexed, wanted(c, 0), (VkCommandBuffer c, std::uint32_t n, std::uint32_t i, std::uint32_t f, std::int32_t o, std::uint32_t fi), (c, n, i, f, o, fi))
PASS(CmdDispatch, wanted(c, 1), (VkCommandBuffer c, std::uint32_t x, std::uint32_t y, std::uint32_t z), (c, x, y, z))
PASS(CmdCopyBuffer, kind(&Wish::copies), (VkCommandBuffer c, VkBuffer s, VkBuffer d, std::uint32_t n, const VkBufferCopy *r), (c, s, d, n, r))
PASS(CmdCopyImage, kind(&Wish::copies), (VkCommandBuffer c, VkImage s, VkImageLayout sl, VkImage d, VkImageLayout dl, std::uint32_t n, const VkImageCopy *r), (c, s, sl, d, dl, n, r))
PASS(CmdBlitImage, kind(&Wish::copies), (VkCommandBuffer c, VkImage s, VkImageLayout sl, VkImage d, VkImageLayout dl, std::uint32_t n, const VkImageBlit *r, VkFilter f), (c, s, sl, d, dl, n, r, f))
PASS(CmdCopyBufferToImage, kind(&Wish::copies), (VkCommandBuffer c, VkBuffer s, VkImage d, VkImageLayout l, std::uint32_t n, const VkBufferImageCopy *r), (c, s, d, l, n, r))
PASS(CmdCopyImageToBuffer, kind(&Wish::copies), (VkCommandBuffer c, VkImage s, VkImageLayout l, VkBuffer d, std::uint32_t n, const VkBufferImageCopy *r), (c, s, l, d, n, r))
PASS(CmdUpdateBuffer, kind(&Wish::copies), (VkCommandBuffer c, VkBuffer b, VkDeviceSize o, VkDeviceSize n, const void *p), (c, b, o, n, p))
PASS(CmdFillBuffer, kind(&Wish::copies), (VkCommandBuffer c, VkBuffer b, VkDeviceSize o, VkDeviceSize n, std::uint32_t v), (c, b, o, n, v))
PASS(CmdClearAttachments, kind(&Wish::clears), (VkCommandBuffer c, std::uint32_t n, const VkClearAttachment *a, std::uint32_t m, const VkClearRect *r), (c, n, a, m, r))
PASS(CmdClearColorImage, kind(&Wish::clears), (VkCommandBuffer c, VkImage i, VkImageLayout l, const VkClearColorValue *v, std::uint32_t n, const VkImageSubresourceRange *r), (c, i, l, v, n, r))
PASS(CmdClearDepthStencilImage, kind(&Wish::clears), (VkCommandBuffer c, VkImage i, VkImageLayout l, const VkClearDepthStencilValue *v, std::uint32_t n, const VkImageSubresourceRange *r), (c, i, l, v, n, r))

VKAPI_ATTR VkResult VKAPI_CALL QueueSubmit(VkQueue q, std::uint32_t n, const VkSubmitInfo *info, VkFence fence) {
    NEXT(vkQueueSubmit);
    static const auto idle = reinterpret_cast<PFN_vkQueueWaitIdle>(g_next_device(g_device, "vkQueueWaitIdle"));
    bool wait;
    int pause;
    { std::lock_guard hold(g_lock); wait = g_wish.wait, pause = g_wish.pause; }
    if (pause) usleep(pause * 1000);
    const VkResult r = next(q, n, info, fence);
    if (wait && r == VK_SUCCESS) idle(q);
    return r;
}

template <class Info, class Link> Link *chain(const Info *info, VkStructureType type) {
    auto *link = reinterpret_cast<Link *>(const_cast<void *>(info->pNext));
    while (link && !(link->sType == type && link->function == VK_LAYER_LINK_INFO)) link = reinterpret_cast<Link *>(const_cast<void *>(link->pNext));
    return link;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo *info, const VkAllocationCallbacks *a, VkInstance *out) {
    auto *link = chain<VkInstanceCreateInfo, VkLayerInstanceCreateInfo>(info, VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO);
    if (!link) return VK_ERROR_INITIALIZATION_FAILED;
    g_next_instance = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    link->u.pLayerInfo = link->u.pLayerInfo->pNext;
    const VkResult r = reinterpret_cast<PFN_vkCreateInstance>(g_next_instance(nullptr, "vkCreateInstance"))(info, a, out);
    if (r == VK_SUCCESS) g_instance = *out;
    return r;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice p, const VkDeviceCreateInfo *info, const VkAllocationCallbacks *a, VkDevice *out) {
    auto *link = chain<VkDeviceCreateInfo, VkLayerDeviceCreateInfo>(info, VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO);
    if (!link) return VK_ERROR_INITIALIZATION_FAILED;
    const auto next_instance = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    const auto next_device = link->u.pLayerInfo->pfnNextGetDeviceProcAddr;
    link->u.pLayerInfo = link->u.pLayerInfo->pNext;
    const VkResult r = reinterpret_cast<PFN_vkCreateDevice>(next_instance(g_instance, "vkCreateDevice"))(p, info, a, out);
    if (r == VK_SUCCESS) g_device = *out, g_next_device = next_device;
    return r;
}

PFN_vkVoidFunction own(const char *name) {
#define OWN(f) if (!std::strcmp(name, "vk" #f)) return reinterpret_cast<PFN_vkVoidFunction>(f)
    OWN(CreateShaderModule); OWN(CreateGraphicsPipelines); OWN(CreateComputePipelines); OWN(BeginCommandBuffer); OWN(CmdBindPipeline);
    OWN(CmdDraw); OWN(CmdDrawIndexed); OWN(CmdDispatch); OWN(CmdCopyBuffer); OWN(CmdCopyImage); OWN(CmdBlitImage); OWN(CmdCopyBufferToImage);
    OWN(CmdCopyImageToBuffer); OWN(CmdUpdateBuffer); OWN(CmdFillBuffer); OWN(CmdClearAttachments); OWN(CmdClearColorImage); OWN(CmdClearDepthStencilImage);
    OWN(QueueSubmit); OWN(CreateDevice);
    return nullptr;
}

}  // namespace

extern "C" {
__attribute__((visibility("default"))) VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL ggb_GetDeviceProcAddr(VkDevice d, const char *name) {
    if (!std::strcmp(name, "vkGetDeviceProcAddr")) return reinterpret_cast<PFN_vkVoidFunction>(ggb_GetDeviceProcAddr);
    if (const auto f = own(name)) return f;
    return g_next_device(d, name);
}
__attribute__((visibility("default"))) VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL ggb_GetInstanceProcAddr(VkInstance i, const char *name) {
    if (!std::strcmp(name, "vkGetInstanceProcAddr")) return reinterpret_cast<PFN_vkVoidFunction>(ggb_GetInstanceProcAddr);
    if (!std::strcmp(name, "vkGetDeviceProcAddr")) return reinterpret_cast<PFN_vkVoidFunction>(ggb_GetDeviceProcAddr);
    if (!std::strcmp(name, "vkCreateInstance")) return reinterpret_cast<PFN_vkVoidFunction>(CreateInstance);
    if (const auto f = own(name)) return f;
    return g_next_instance ? g_next_instance(i, name) : nullptr;
}
__attribute__((visibility("default"))) VKAPI_ATTR VkResult VKAPI_CALL vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface *v) {
    if (v->loaderLayerInterfaceVersion > 2) v->loaderLayerInterfaceVersion = 2;
    v->pfnGetInstanceProcAddr = ggb_GetInstanceProcAddr;
    v->pfnGetDeviceProcAddr = ggb_GetDeviceProcAddr;
    v->pfnGetPhysicalDeviceProcAddr = nullptr;
    return VK_SUCCESS;
}
}
