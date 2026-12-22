// Gives the graphics chip one kind of simple work again and again, with or without
// pauses in which it may go to sleep. No game code, no window. Shows whether the
// kernel's "gpu fault" lines need our game at all (docs/NOTES.md).
//     small_work <kind> <pause in ms> <seconds>
#include <vulkan/vulkan.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

#include "shaders.h"

#define OK(call) do { const VkResult r_ = (call); if (r_ != VK_SUCCESS) { std::printf("%s: %d\n", #call, r_); std::exit(2); } } while (0)

static VkPhysicalDevice gpu;
static VkDevice dev;

static VkDeviceMemory memory(VkMemoryRequirements need, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties have;
    vkGetPhysicalDeviceMemoryProperties(gpu, &have);
    for (uint32_t i = 0; i < have.memoryTypeCount; ++i)
        if ((need.memoryTypeBits >> i & 1) && (have.memoryTypes[i].propertyFlags & want) == want) {
            const VkMemoryAllocateInfo info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, need.size, i};
            VkDeviceMemory m;
            OK(vkAllocateMemory(dev, &info, nullptr, &m));
            return m;
        }
    std::exit(2);
}

static VkShaderModule shader(const uint32_t *code, size_t size) {
    const VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, size, code};
    VkShaderModule m;
    OK(vkCreateShaderModule(dev, &info, nullptr, &m));
    return m;
}

int main(int argc, char **argv) {
    if (argc < 4) return 1;
    const std::string kind = argv[1];
    const int pause = std::atoi(argv[2]);
    const double seconds = std::atof(argv[3]);

    const VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO, nullptr, "small work", 1, nullptr, 0, VK_API_VERSION_1_3};
    const VkInstanceCreateInfo inst{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, nullptr, 0, &app, 0, nullptr, 0, nullptr};
    VkInstance instance;
    OK(vkCreateInstance(&inst, nullptr, &instance));
    uint32_t one = 1;
    vkEnumeratePhysicalDevices(instance, &one, &gpu);
    if (!one) return 2;
    const float priority = 1;
    const VkDeviceQueueCreateInfo queues{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, 0, 1, &priority};
    VkPhysicalDeviceVulkan13Features features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features.dynamicRendering = VK_TRUE;
    const VkDeviceCreateInfo device{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &features, 0, 1, &queues, 0, nullptr, 0, nullptr, nullptr};
    OK(vkCreateDevice(gpu, &device, nullptr, &dev));
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    // one buffer, one picture to draw into, one to read from
    constexpr uint32_t kSize = 1024;
    VkBufferCreateInfo b{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, nullptr, 0, kSize * kSize * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT};
    VkBuffer buffer;
    OK(vkCreateBuffer(dev, &b, nullptr, &buffer));
    VkMemoryRequirements need;
    vkGetBufferMemoryRequirements(dev, buffer, &need);
    OK(vkBindBufferMemory(dev, buffer, memory(need, 0), 0));
    VkImage image[2];
    VkImageView view[2];
    for (int i = 0; i < 2; ++i) {
        VkImageCreateInfo p{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        p.imageType = VK_IMAGE_TYPE_2D, p.format = VK_FORMAT_R8G8B8A8_UNORM, p.extent = {kSize, kSize, 1}, p.mipLevels = p.arrayLayers = 1;
        p.samples = VK_SAMPLE_COUNT_1_BIT, p.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        OK(vkCreateImage(dev, &p, nullptr, &image[i]));
        vkGetImageMemoryRequirements(dev, image[i], &need);
        OK(vkBindImageMemory(dev, image[i], memory(need, 0), 0));
        const VkImageViewCreateInfo v{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, nullptr, 0, image[i], VK_IMAGE_VIEW_TYPE_2D, p.format, {}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        OK(vkCreateImageView(dev, &v, nullptr, &view[i]));
    }

    // the "depth" kinds also have a depth buffer: cleared, and tested by "depth"
    const bool deep = kind == "depth" || kind == "depth-clear";
    VkImage depth_image = VK_NULL_HANDLE;
    VkImageView depth_view = VK_NULL_HANDLE;
    if (deep) {
        VkImageCreateInfo p{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        p.imageType = VK_IMAGE_TYPE_2D, p.format = VK_FORMAT_D32_SFLOAT_S8_UINT, p.extent = {kSize, kSize, 1}, p.mipLevels = p.arrayLayers = 1;
        p.samples = VK_SAMPLE_COUNT_1_BIT, p.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        OK(vkCreateImage(dev, &p, nullptr, &depth_image));
        vkGetImageMemoryRequirements(dev, depth_image, &need);
        OK(vkBindImageMemory(dev, depth_image, memory(need, 0), 0));
        const VkImageViewCreateInfo v{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, nullptr, 0, depth_image, VK_IMAGE_VIEW_TYPE_2D, p.format, {}, {VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0, 1, 0, 1}};
        OK(vkCreateImageView(dev, &v, nullptr, &depth_view));
    }

    // a descriptor set with a texture, a uniform and a storage buffer
    VkSamplerCreateInfo s{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    VkSampler sampler;
    OK(vkCreateSampler(dev, &s, nullptr, &sampler));
    const VkDescriptorType types[3] = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER};
    VkDescriptorSetLayoutBinding binding[3];
    VkDescriptorPoolSize amount[3];
    for (uint32_t i = 0; i < 3; ++i) binding[i] = {i, types[i], 1, VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT, nullptr}, amount[i] = {types[i], 1};
    const VkDescriptorSetLayoutCreateInfo sl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 3, binding};
    VkDescriptorSetLayout set_layout;
    OK(vkCreateDescriptorSetLayout(dev, &sl, nullptr, &set_layout));
    const VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 1, 3, amount};
    VkDescriptorPool sets;
    OK(vkCreateDescriptorPool(dev, &dp, nullptr, &sets));
    const VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, sets, 1, &set_layout};
    VkDescriptorSet set;
    OK(vkAllocateDescriptorSets(dev, &da, &set));
    const VkDescriptorImageInfo di{sampler, view[1], VK_IMAGE_LAYOUT_GENERAL};
    const VkDescriptorBufferInfo db{buffer, 0, 4096};
    VkWriteDescriptorSet write[3];
    for (uint32_t i = 0; i < 3; ++i) write[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, i, 0, 1, types[i], &di, &db, nullptr};
    vkUpdateDescriptorSets(dev, 3, write, 0, nullptr);

    // "plain" kinds have a pipeline layout without sets
    const bool plain = kind == "draw" || deep || kind == "compute";
    const VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, plain ? 0u : 1u, &set_layout, 0, nullptr};
    VkPipelineLayout layout;
    OK(vkCreatePipelineLayout(dev, &pl, nullptr, &layout));
    VkPipeline pipeline = VK_NULL_HANDLE;
    const bool draws = kind == "draw" || kind == "depth" || kind == "uniform" || kind == "texture", computes = kind == "compute" || kind == "storage";
    if (draws) {
        const VkShaderModule fs = plain ? shader(plain_frag, sizeof plain_frag) : kind == "uniform" ? shader(uniform_frag, sizeof uniform_frag) : shader(texture_frag, sizeof texture_frag);
        const VkPipelineShaderStageCreateInfo stage[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, shader(all_vert, sizeof all_vert), "main", nullptr},
                                                          {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main", nullptr}};
        const VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, nullptr, 0, 0, nullptr, 0, nullptr};
        const VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, nullptr, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_FALSE};
        const VkViewport port{0, 0, kSize, kSize, 0, 1};
        const VkRect2D all{{0, 0}, {kSize, kSize}};
        const VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, nullptr, 0, 1, &port, 1, &all};
        VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rs.lineWidth = 1;
        VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineColorBlendAttachmentState mix{};
        mix.colorWriteMask = 15;
        VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        cb.attachmentCount = 1, cb.pAttachments = &mix;
        const VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;
        VkPipelineRenderingCreateInfo ri{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
        ri.colorAttachmentCount = 1, ri.pColorAttachmentFormats = &format;
        VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        if (deep) {
            ds.depthTestEnable = ds.depthWriteEnable = VK_TRUE, ds.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;
            ri.depthAttachmentFormat = ri.stencilAttachmentFormat = VK_FORMAT_D32_SFLOAT_S8_UINT;
        }
        VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &ri};
        gp.stageCount = 2, gp.pStages = stage, gp.pVertexInputState = &vi, gp.pInputAssemblyState = &ia, gp.pViewportState = &vp, gp.pRasterizationState = &rs, gp.pMultisampleState = &ms, gp.pColorBlendState = &cb, gp.pDepthStencilState = &ds, gp.layout = layout;
        OK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gp, nullptr, &pipeline));
    } else if (computes) {
        VkComputePipelineCreateInfo cp{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        cp.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, kind == "compute" ? shader(plain_comp, sizeof plain_comp) : shader(storage_comp, sizeof storage_comp), "main", nullptr};
        cp.layout = layout;
        OK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cp, nullptr, &pipeline));
    }

    const VkCommandPoolCreateInfo cpi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, 0};
    VkCommandPool pool;
    OK(vkCreateCommandPool(dev, &cpi, nullptr, &pool));
    const VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    VkCommandBuffer cmd;
    OK(vkAllocateCommandBuffers(dev, &ca, &cmd));
    const VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, 0};
    VkFence fence;
    OK(vkCreateFence(dev, &fi, nullptr, &fence));

    const auto began = std::chrono::steady_clock::now();
    unsigned times = 0;
    while (std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count() < seconds) {
        if (kind != "nothing") {
            const VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr};
            OK(vkBeginCommandBuffer(cmd, &bi));
            if (!times) {  // both pictures become usable
                VkImageMemoryBarrier ready[2];
                for (int i = 0; i < 2; ++i) ready[i] = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, 0, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0, 0, image[i], {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
                vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 2, ready);
                if (deep) {
                    VkImageMemoryBarrier d = ready[0];
                    d.image = depth_image, d.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
                    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &d);
                }
            }
            if (kind == "fill") vkCmdFillBuffer(cmd, buffer, 0, VK_WHOLE_SIZE, times);
            if (kind == "copy") {
                const VkBufferImageCopy part{0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {}, {kSize, kSize, 1}};
                vkCmdCopyBufferToImage(cmd, buffer, image[1], VK_IMAGE_LAYOUT_GENERAL, 1, &part);
            }
            if (draws || deep || kind == "clear") {
                VkRenderingAttachmentInfo to{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
                to.imageView = view[0], to.imageLayout = VK_IMAGE_LAYOUT_GENERAL, to.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, to.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                VkRenderingInfo r{VK_STRUCTURE_TYPE_RENDERING_INFO};
                r.renderArea = {{0, 0}, {kSize, kSize}}, r.layerCount = 1, r.colorAttachmentCount = 1, r.pColorAttachments = &to;
                VkRenderingAttachmentInfo z{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
                z.imageView = depth_view, z.imageLayout = VK_IMAGE_LAYOUT_GENERAL, z.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, z.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                if (deep) r.pDepthAttachment = r.pStencilAttachment = &z;
                vkCmdBeginRendering(cmd, &r);
                if (draws) {
                    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
                    if (!plain) vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0, nullptr);
                    vkCmdDraw(cmd, 3, 1, 0, 0);
                }
                vkCmdEndRendering(cmd);
            }
            if (computes) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
                if (!plain) vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
                vkCmdDispatch(cmd, 16, 16, 1);
            }
            OK(vkEndCommandBuffer(cmd));
            VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
            si.commandBufferCount = 1, si.pCommandBuffers = &cmd;
            OK(vkQueueSubmit(queue, 1, &si, fence));
            OK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 2'000'000'000));
            OK(vkResetFences(dev, 1, &fence));
            ++times;
        }
        if (pause) std::this_thread::sleep_for(std::chrono::milliseconds(pause));
    }
    VkPhysicalDeviceProperties told;
    vkGetPhysicalDeviceProperties(gpu, &told);
    std::printf("%u times on %s\n", times, told.deviceName);
    vkDeviceWaitIdle(dev);
    vkDestroyDevice(dev, nullptr);
    vkDestroyInstance(instance, nullptr);
}
