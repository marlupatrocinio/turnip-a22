/*
 * Turnip A22 UBWC readback test for integer and normalized colour formats.
 *
 * For each format: clear a colour attachment, draw a known pattern over the
 * left three quarters (so the right quarter keeps the fast-clear value),
 * then read the image back two ways and compare with the expected values:
 *   copy  : vkCmdCopyImageToBuffer (blit/copy path)
 *   fetch : texelFetch in a compute shader (texture unit path)
 * The pattern mixes flat 32x32 blocks (compressible) with noisy blocks.
 *
 * Run once normally and once with TU_DEBUG=noubwc as a control.
 *
 * Env: UBWC_W / UBWC_H (default 1280x720)
 * Usage: a22ubwc <path-to-vulkan-HAL.so>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <dlfcn.h>

#include "android_hwvulkan.h"
#include "bench_vert_spv.h"
#include "ubwc_pat_u_frag_spv.h"
#include "ubwc_pat_i_frag_spv.h"
#include "ubwc_pat_f_frag_spv.h"
#include "ubwc_read_u_comp_spv.h"
#include "ubwc_read_i_comp_spv.h"
#include "ubwc_read_f_comp_spv.h"

#define CHECK(x) do { VkResult _r = (x); if (_r != VK_SUCCESS) { \
    fprintf(stderr, "FAILED %s -> %d (line %d)\n", #x, _r, __LINE__); exit(1); } } while (0)

static PFN_vkGetInstanceProcAddr gipa;
static VkInstance instance;
static VkPhysicalDevice phys;
static VkDevice device;
static VkQueue queue;
static uint32_t qfamily;

static void *G(const char *name)
{
    void *p = (void *)gipa(instance, name);
    if (!p) { fprintf(stderr, "missing entrypoint %s\n", name); exit(1); }
    return p;
}
#define VK(fn) ((PFN_##fn)G(#fn))

static int env_int(const char *name, int def)
{
    const char *v = getenv(name);
    return v && *v ? atoi(v) : def;
}

static void init_vulkan(const char *lib)
{
    void *h = dlopen(lib, RTLD_NOW | RTLD_LOCAL);
    if (!h) { fprintf(stderr, "dlopen failed: %s\n", dlerror()); exit(1); }
    hwvulkan_module_t *mod = (hwvulkan_module_t *)dlsym(h, "HMI");
    if (!mod) { fprintf(stderr, "no HMI symbol\n"); exit(1); }
    struct hw_device_t *dev = NULL;
    int rc = mod->common.methods->open(&mod->common, HWVULKAN_DEVICE_0, &dev);
    if (rc != 0 || !dev) { fprintf(stderr, "HAL open failed: %d\n", rc); exit(1); }
    hwvulkan_device_t *vdev = (hwvulkan_device_t *)dev;
    gipa = vdev->GetInstanceProcAddr;

    VkApplicationInfo app = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "a22ubwc",
        .apiVersion = VK_API_VERSION_1_1,
    };
    VkInstanceCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &app,
    };
    CHECK(vdev->CreateInstance(&ici, NULL, &instance));
    uint32_t n = 1;
    VK(vkEnumeratePhysicalDevices)(instance, &n, &phys);
    if (!n) { fprintf(stderr, "no devices\n"); exit(1); }
    VkPhysicalDeviceProperties props;
    VK(vkGetPhysicalDeviceProperties)(phys, &props);
    printf("GPU: %s  driver 0x%x\n", props.deviceName, props.driverVersion);

    uint32_t qn = 0;
    VK(vkGetPhysicalDeviceQueueFamilyProperties)(phys, &qn, NULL);
    VkQueueFamilyProperties qp[16];
    if (qn > 16) qn = 16;
    VK(vkGetPhysicalDeviceQueueFamilyProperties)(phys, &qn, qp);
    qfamily = UINT32_MAX;
    for (uint32_t i = 0; i < qn; i++)
        if (qp[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { qfamily = i; break; }
    if (qfamily == UINT32_MAX) { fprintf(stderr, "no graphics queue\n"); exit(1); }

    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = qfamily, .queueCount = 1, .pQueuePriorities = &prio,
    };
    VkDeviceCreateInfo dci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &qci,
    };
    CHECK(VK(vkCreateDevice)(phys, &dci, NULL, &device));
    VK(vkGetDeviceQueue)(device, qfamily, 0, &queue);
}

static uint32_t find_memory(uint32_t bits, VkMemoryPropertyFlags flags)
{
    VkPhysicalDeviceMemoryProperties mp;
    VK(vkGetPhysicalDeviceMemoryProperties)(phys, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & flags) == flags)
            return i;
    fprintf(stderr, "no suitable memory type\n");
    exit(1);
}

static VkShaderModule shader(const uint32_t *code, size_t size)
{
    VkShaderModuleCreateInfo smci = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = size, .pCode = code,
    };
    VkShaderModule m;
    CHECK(VK(vkCreateShaderModule)(device, &smci, NULL, &m));
    return m;
}

struct buffer { VkBuffer buf; VkDeviceMemory mem; void *map; };

static void make_buffer(struct buffer *b, VkDeviceSize size, VkBufferUsageFlags usage)
{
    VkBufferCreateInfo bci = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage,
    };
    CHECK(VK(vkCreateBuffer)(device, &bci, NULL, &b->buf));
    VkMemoryRequirements req;
    VK(vkGetBufferMemoryRequirements)(device, b->buf, &req);
    VkMemoryAllocateInfo mai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = req.size,
        .memoryTypeIndex = find_memory(req.memoryTypeBits,
                                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                       VK_MEMORY_PROPERTY_HOST_COHERENT_BIT),
    };
    CHECK(VK(vkAllocateMemory)(device, &mai, NULL, &b->mem));
    CHECK(VK(vkBindBufferMemory)(device, b->buf, b->mem, 0));
    CHECK(VK(vkMapMemory)(device, b->mem, 0, VK_WHOLE_SIZE, 0, &b->map));
    memset(b->map, 0xcd, size);
}

static void free_buffer(struct buffer *b)
{
    VK(vkUnmapMemory)(device, b->mem);
    VK(vkDestroyBuffer)(device, b->buf, NULL);
    VK(vkFreeMemory)(device, b->mem, NULL);
}

enum kind { K_UINT, K_SINT, K_UNORM };

struct fmt {
    VkFormat vk;
    const char *name;
    enum kind kind;
    int channels;
    int bytes;
};

static const struct fmt formats[] = {
    { VK_FORMAT_R8G8B8A8_UINT,      "R8G8B8A8_UINT",      K_UINT,  4, 1 },
    { VK_FORMAT_R8G8B8A8_SINT,      "R8G8B8A8_SINT",      K_SINT,  4, 1 },
    { VK_FORMAT_R8G8B8A8_UNORM,     "R8G8B8A8_UNORM",     K_UNORM, 4, 1 },
    { VK_FORMAT_B8G8R8A8_UNORM,     "B8G8R8A8_UNORM",     K_UNORM, 4, 1 },
    { VK_FORMAT_R8G8_UINT,          "R8G8_UINT",          K_UINT,  2, 1 },
    { VK_FORMAT_R8G8_UNORM,         "R8G8_UNORM",         K_UNORM, 2, 1 },
    { VK_FORMAT_R8_UINT,            "R8_UINT",            K_UINT,  1, 1 },
    { VK_FORMAT_R16G16B16A16_UINT,  "R16G16B16A16_UINT",  K_UINT,  4, 2 },
    { VK_FORMAT_R16G16_UINT,        "R16G16_UINT",        K_UINT,  2, 2 },
    { VK_FORMAT_R32_UINT,           "R32_UINT",           K_UINT,  1, 4 },
};

static const uint32_t clear_logical[4] = { 200, 17, 255, 0 };

static uint32_t pat(uint32_t x, uint32_t y, uint32_t c)
{
    if (((x >> 5) ^ (y >> 5)) & 1)
        return (c * 61 + 17) & 255;
    return (x * 13 + y * 7 + c * 61) & 255;
}

static uint32_t expected(int x, int y, int c, int w)
{
    return x < w * 3 / 4 ? pat(x, y, c) : clear_logical[c];
}

static uint32_t read_copy(const struct fmt *f, const uint8_t *p, int c)
{
    int ch = c;
    if (f->vk == VK_FORMAT_B8G8R8A8_UNORM && c < 3)
        ch = 2 - c;
    const uint8_t *q = p + ch * f->bytes;
    uint32_t v = f->bytes == 1 ? q[0] : f->bytes == 2 ? (uint32_t)(q[0] | q[1] << 8)
               : (uint32_t)(q[0] | q[1] << 8 | q[2] << 16 | (uint32_t)q[3] << 24);
    if (f->kind == K_SINT)
        v = (uint32_t)((int8_t)v + 128);
    return v;
}

static int test_format(const struct fmt *f, int w, int h, VkCommandBuffer cmd, VkFence fence,
                       VkShaderModule vs)
{
    VkImageCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D, .format = f->vk,
        .extent = { (uint32_t)w, (uint32_t)h, 1 }, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                 VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VkImage img;
    CHECK(VK(vkCreateImage)(device, &ici, NULL, &img));
    VkMemoryRequirements req;
    VK(vkGetImageMemoryRequirements)(device, img, &req);
    VkMemoryAllocateInfo mai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
        .memoryTypeIndex = find_memory(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT),
    };
    VkDeviceMemory img_mem;
    CHECK(VK(vkAllocateMemory)(device, &mai, NULL, &img_mem));
    CHECK(VK(vkBindImageMemory)(device, img, img_mem, 0));
    VkImageViewCreateInfo ivci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = f->vk,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    VkImageView view;
    CHECK(VK(vkCreateImageView)(device, &ivci, NULL, &view));

    VkAttachmentDescription att = {
        .format = f->vk, .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .finalLayout = VK_IMAGE_LAYOUT_GENERAL,
    };
    VkAttachmentReference ref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sub = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1, .pColorAttachments = &ref,
    };
    VkRenderPassCreateInfo rpci = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &att, .subpassCount = 1, .pSubpasses = &sub,
    };
    VkRenderPass rp;
    CHECK(VK(vkCreateRenderPass)(device, &rpci, NULL, &rp));
    VkFramebufferCreateInfo fbci = {
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp,
        .attachmentCount = 1, .pAttachments = &view,
        .width = w, .height = h, .layers = 1,
    };
    VkFramebuffer fb;
    CHECK(VK(vkCreateFramebuffer)(device, &fbci, NULL, &fb));

    VkShaderModule fs = f->kind == K_UINT ? shader(ubwc_pat_u_frag_spv, sizeof(ubwc_pat_u_frag_spv))
                      : f->kind == K_SINT ? shader(ubwc_pat_i_frag_spv, sizeof(ubwc_pat_i_frag_spv))
                      : shader(ubwc_pat_f_frag_spv, sizeof(ubwc_pat_f_frag_spv));
    VkShaderModule cs = f->kind == K_UINT ? shader(ubwc_read_u_comp_spv, sizeof(ubwc_read_u_comp_spv))
                      : f->kind == K_SINT ? shader(ubwc_read_i_comp_spv, sizeof(ubwc_read_i_comp_spv))
                      : shader(ubwc_read_f_comp_spv, sizeof(ubwc_read_f_comp_spv));

    VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    VkPipelineLayout glayout;
    CHECK(VK(vkCreatePipelineLayout)(device, &plci, NULL, &glayout));
    VkPipelineShaderStageCreateInfo stages[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
          .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" },
    };
    VkPipelineVertexInputStateCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkViewport vp = { 0, 0, (float)w, (float)h, 0, 1 };
    VkRect2D sc = { { 0, 0 }, { (uint32_t)(w * 3 / 4), (uint32_t)h } };
    VkPipelineViewportStateCreateInfo vps = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc,
    };
    VkPipelineRasterizationStateCreateInfo rs = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.0f,
    };
    VkPipelineMultisampleStateCreateInfo ms = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
    };
    VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xf };
    VkPipelineColorBlendStateCreateInfo cb = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &cba,
    };
    VkGraphicsPipelineCreateInfo gpci = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2, .pStages = stages,
        .pVertexInputState = &vi, .pInputAssemblyState = &ia,
        .pViewportState = &vps, .pRasterizationState = &rs,
        .pMultisampleState = &ms, .pColorBlendState = &cb,
        .layout = glayout, .renderPass = rp,
    };
    VkPipeline gpipe;
    CHECK(VK(vkCreateGraphicsPipelines)(device, VK_NULL_HANDLE, 1, &gpci, NULL, &gpipe));

    VkSamplerCreateInfo sci = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
    };
    VkSampler sampler;
    CHECK(VK(vkCreateSampler)(device, &sci, NULL, &sampler));
    VkDescriptorSetLayoutBinding b[2] = {
        { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
    };
    VkDescriptorSetLayoutCreateInfo dslci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 2, .pBindings = b,
    };
    VkDescriptorSetLayout dsl;
    CHECK(VK(vkCreateDescriptorSetLayout)(device, &dslci, NULL, &dsl));
    VkPushConstantRange pcr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, 8 };
    VkPipelineLayoutCreateInfo cplci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &dsl,
        .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr,
    };
    VkPipelineLayout clayout;
    CHECK(VK(vkCreatePipelineLayout)(device, &cplci, NULL, &clayout));
    VkComputePipelineCreateInfo cpci = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                   .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = cs, .pName = "main" },
        .layout = clayout,
    };
    VkPipeline cpipe;
    CHECK(VK(vkCreateComputePipelines)(device, VK_NULL_HANDLE, 1, &cpci, NULL, &cpipe));

    VkDeviceSize copy_size = (VkDeviceSize)w * h * f->channels * f->bytes;
    VkDeviceSize fetch_size = (VkDeviceSize)w * h * 16;
    struct buffer copy_buf, fetch_buf;
    make_buffer(&copy_buf, copy_size, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    make_buffer(&fetch_buf, fetch_size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);

    VkDescriptorPoolSize dps[2] = {
        { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1 },
        { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1 },
    };
    VkDescriptorPoolCreateInfo dpci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1, .poolSizeCount = 2, .pPoolSizes = dps,
    };
    VkDescriptorPool dpool;
    CHECK(VK(vkCreateDescriptorPool)(device, &dpci, NULL, &dpool));
    VkDescriptorSetAllocateInfo dsai = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = dpool, .descriptorSetCount = 1, .pSetLayouts = &dsl,
    };
    VkDescriptorSet set;
    CHECK(VK(vkAllocateDescriptorSets)(device, &dsai, &set));
    VkDescriptorImageInfo dii = { sampler, view, VK_IMAGE_LAYOUT_GENERAL };
    VkDescriptorBufferInfo dbi = { fetch_buf.buf, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet wds[2] = {
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 0,
          .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
          .pImageInfo = &dii },
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 1,
          .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
          .pBufferInfo = &dbi },
    };
    VK(vkUpdateDescriptorSets)(device, 2, wds, 0, NULL);

    VkClearValue clear;
    for (int c = 0; c < 4; c++) {
        if (f->kind == K_UINT) clear.color.uint32[c] = clear_logical[c];
        else if (f->kind == K_SINT) clear.color.int32[c] = (int32_t)clear_logical[c] - 128;
        else clear.color.float32[c] = clear_logical[c] / 255.0f;
    }

    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    CHECK(VK(vkResetCommandBuffer)(cmd, 0));
    CHECK(VK(vkBeginCommandBuffer)(cmd, &bi));
    VkRenderPassBeginInfo rpb = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = rp, .framebuffer = fb,
        .renderArea = { { 0, 0 }, { (uint32_t)w, (uint32_t)h } },
        .clearValueCount = 1, .pClearValues = &clear,
    };
    VK(vkCmdBeginRenderPass)(cmd, &rpb, VK_SUBPASS_CONTENTS_INLINE);
    VK(vkCmdBindPipeline)(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, gpipe);
    VK(vkCmdDraw)(cmd, 3, 1, 0, 0);
    VK(vkCmdEndRenderPass)(cmd);

    VkMemoryBarrier mb = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT,
    };
    VK(vkCmdPipelineBarrier)(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0, 1, &mb, 0, NULL, 0, NULL);
    VkBufferImageCopy region = {
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .imageExtent = { (uint32_t)w, (uint32_t)h, 1 },
    };
    VK(vkCmdCopyImageToBuffer)(cmd, img, VK_IMAGE_LAYOUT_GENERAL, copy_buf.buf, 1, &region);
    VK(vkCmdBindPipeline)(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, cpipe);
    VK(vkCmdBindDescriptorSets)(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, clayout, 0, 1, &set, 0, NULL);
    uint32_t pc[2] = { (uint32_t)w, (uint32_t)h };
    VK(vkCmdPushConstants)(cmd, clayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 8, pc);
    VK(vkCmdDispatch)(cmd, (w + 7) / 8, (h + 7) / 8, 1);
    VkMemoryBarrier hb = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT,
    };
    VK(vkCmdPipelineBarrier)(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &hb, 0, NULL, 0, NULL);
    CHECK(VK(vkEndCommandBuffer)(cmd));
    VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd };
    CHECK(VK(vkQueueSubmit)(queue, 1, &si, fence));
    CHECK(VK(vkWaitForFences)(device, 1, &fence, VK_TRUE, UINT64_MAX));
    CHECK(VK(vkResetFences)(device, 1, &fence));

    long bad_copy[2] = { 0, 0 }, bad_fetch[2] = { 0, 0 };
    int first_copy = 0, first_fetch = 0;
    const uint8_t *cp = copy_buf.map;
    const uint32_t *fp = fetch_buf.map;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            int region_id = x < w * 3 / 4 ? 0 : 1;
            const uint8_t *px = cp + ((size_t)y * w + x) * f->channels * f->bytes;
            const uint32_t *fx = fp + ((size_t)y * w + x) * 4;
            int cbad = 0, fbad = 0;
            for (int c = 0; c < f->channels; c++) {
                uint32_t e = expected(x, y, c, w);
                uint32_t vc = read_copy(f, px, c);
                if (vc != e) cbad = 1;
                if (fx[c] != e) fbad = 1;
            }
            if (cbad) {
                if (!first_copy++)
                    printf("    copy  first bad (%d,%d):", x, y);
                if (first_copy == 1) {
                    for (int c = 0; c < f->channels; c++)
                        printf(" %u/%u", read_copy(f, px, c), expected(x, y, c, w));
                    printf("  (got/expected)\n");
                }
                bad_copy[region_id]++;
            }
            if (fbad) {
                if (!first_fetch++) {
                    printf("    fetch first bad (%d,%d):", x, y);
                    for (int c = 0; c < f->channels; c++)
                        printf(" %u/%u", fx[c], expected(x, y, c, w));
                    printf("  (got/expected)\n");
                }
                bad_fetch[region_id]++;
            }
        }
    }
    int fail = bad_copy[0] || bad_copy[1] || bad_fetch[0] || bad_fetch[1];
    printf("UBWC %-20s copy: drawn %7ld bad, cleared %7ld bad   fetch: drawn %7ld bad, cleared %7ld bad   %s\n",
           f->name, bad_copy[0], bad_copy[1], bad_fetch[0], bad_fetch[1], fail ? "FAIL" : "ok");

    free_buffer(&copy_buf);
    free_buffer(&fetch_buf);
    VK(vkDestroyDescriptorPool)(device, dpool, NULL);
    VK(vkDestroyPipeline)(device, cpipe, NULL);
    VK(vkDestroyPipeline)(device, gpipe, NULL);
    VK(vkDestroyPipelineLayout)(device, clayout, NULL);
    VK(vkDestroyPipelineLayout)(device, glayout, NULL);
    VK(vkDestroyDescriptorSetLayout)(device, dsl, NULL);
    VK(vkDestroySampler)(device, sampler, NULL);
    VK(vkDestroyShaderModule)(device, cs, NULL);
    VK(vkDestroyShaderModule)(device, fs, NULL);
    VK(vkDestroyFramebuffer)(device, fb, NULL);
    VK(vkDestroyRenderPass)(device, rp, NULL);
    VK(vkDestroyImageView)(device, view, NULL);
    VK(vkDestroyImage)(device, img, NULL);
    VK(vkFreeMemory)(device, img_mem, NULL);
    return fail;
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 2) {
        fprintf(stderr, "usage: %s <path-to-vulkan-HAL.so>\n", argv[0]);
        return 1;
    }
    int w = env_int("UBWC_W", 1280), h = env_int("UBWC_H", 720);
    init_vulkan(argv[1]);
    printf("lib: %s  %dx%d  TU_DEBUG=%s\n", argv[1], w, h,
           getenv("TU_DEBUG") ? getenv("TU_DEBUG") : "");

    VkCommandPoolCreateInfo cpci = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .queueFamilyIndex = qfamily,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
    };
    VkCommandPool pool;
    CHECK(VK(vkCreateCommandPool)(device, &cpci, NULL, &pool));
    VkCommandBufferAllocateInfo cbai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1,
    };
    VkCommandBuffer cmd;
    CHECK(VK(vkAllocateCommandBuffers)(device, &cbai, &cmd));
    VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    VkFence fence;
    CHECK(VK(vkCreateFence)(device, &fci, NULL, &fence));
    VkShaderModule vs = shader(bench_vert_spv, sizeof(bench_vert_spv));

    int fails = 0;
    for (size_t i = 0; i < sizeof(formats) / sizeof(formats[0]); i++)
        fails += test_format(&formats[i], w, h, cmd, fence, vs);

    VK(vkDestroyShaderModule)(device, vs, NULL);
    VK(vkDestroyFence)(device, fence, NULL);
    VK(vkFreeCommandBuffers)(device, pool, 1, &cmd);
    VK(vkDestroyCommandPool)(device, pool, NULL);
    printf("UBWC done: %d format(s) failed\n", fails);
    return fails ? 2 : 0;
}
