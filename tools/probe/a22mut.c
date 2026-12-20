/*
 * Turnip A22 mutable-format UBWC test (32-bit colour formats).
 *
 * Unreal Engine creates full-screen images that are viewed as several
 * 32-bit formats (R11G11B10_FLOAT, B8G8R8A8/R8G8B8A8 UNORM/SRGB,
 * R16G16_UNORM). For each format list and each (write, read) pair:
 *   pass 1: clear + draw a pattern over the left 3/4 through view W
 *   pass 2: load + draw the top-left quarter through view R
 *   read  : vkCmdCopyImageToBuffer (raw bits), texelFetch through R and W
 * Every result is written to <outdir>/caseNN_{copy,fetchR,fetchW}.bin, so
 * runs with and without UBWC can be compared bit for bit (cmp).
 *
 * Env: UBWC_W / UBWC_H (default 1280x720)
 * Usage: a22mut <path-to-vulkan-HAL.so> <outdir>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <dlfcn.h>

#include "android_hwvulkan.h"
#include "bench_vert_spv.h"
#include "ubwc_pat_f_frag_spv.h"
#include "ubwc_raw_comp_spv.h"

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


struct list { VkFormat base; int n; VkFormat v[4]; const char *name; };
static const struct list lists[] = {
    { VK_FORMAT_B10G11R11_UFLOAT_PACK32, 3,
      { VK_FORMAT_B10G11R11_UFLOAT_PACK32, VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R16G16_UNORM }, "r11g11b10" },
    { VK_FORMAT_B8G8R8A8_UNORM, 4,
      { VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_B8G8R8A8_SRGB, VK_FORMAT_R16G16_UNORM,
        VK_FORMAT_B10G11R11_UFLOAT_PACK32 }, "bgra8" },
    { VK_FORMAT_R8G8B8A8_UNORM, 3,
      { VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_B10G11R11_UFLOAT_PACK32 }, "rgba8" },
};

static const char *fname(VkFormat f)
{
    switch (f) {
    case VK_FORMAT_B10G11R11_UFLOAT_PACK32: return "R11G11B10F";
    case VK_FORMAT_B8G8R8A8_UNORM: return "BGRA8";
    case VK_FORMAT_B8G8R8A8_SRGB: return "BGRA8_SRGB";
    case VK_FORMAT_R8G8B8A8_UNORM: return "RGBA8";
    case VK_FORMAT_R8G8B8A8_SRGB: return "RGBA8_SRGB";
    case VK_FORMAT_R16G16_UNORM: return "RG16";
    default: return "?";
    }
}

static VkShaderModule vs, fs, cs;
static VkPipelineLayout glayout, clayout;
static VkDescriptorSetLayout dsl;
static VkSampler sampler;

static VkRenderPass make_rp(VkFormat f, int clear)
{
    VkAttachmentDescription att = {
        .format = f, .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout = clear ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_GENERAL,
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
    return rp;
}

static VkPipeline make_pipe(VkRenderPass rp, int w, int h, int sw, int sh)
{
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
    VkRect2D sc = { { 0, 0 }, { (uint32_t)sw, (uint32_t)sh } };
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
    VkPipeline p;
    CHECK(VK(vkCreateGraphicsPipelines)(device, VK_NULL_HANDLE, 1, &gpci, NULL, &p));
    return p;
}

static void dump(const char *dir, int id, const char *what, const void *data, size_t size)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/case%02d_%s.bin", dir, id, what);
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(1); }
    fwrite(data, 1, size, f);
    fclose(f);
}

static uint32_t hash(const void *data, size_t size)
{
    const uint8_t *p = data;
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < size; i++)
        h = (h ^ p[i]) * 16777619u;
    return h;
}

static VkDeviceSize last_size;

static void run_case(int id, const struct list *l, VkFormat wf, VkFormat rf, int w, int h,
                     VkCommandBuffer cmd, VkFence fence, const char *dir)
{
    VkImageFormatListCreateInfo flci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO,
        .viewFormatCount = (uint32_t)l->n, .pViewFormats = l->v,
    };
    VkImageCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .pNext = &flci,
        .flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT,
        .imageType = VK_IMAGE_TYPE_2D, .format = l->base,
        .extent = { (uint32_t)w, (uint32_t)h, 1 }, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                 VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VkImage img;
    CHECK(VK(vkCreateImage)(device, &ici, NULL, &img));
    VkMemoryRequirements req;
    VK(vkGetImageMemoryRequirements)(device, img, &req);
    last_size = req.size;
    VkMemoryAllocateInfo mai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
        .memoryTypeIndex = find_memory(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT),
    };
    VkDeviceMemory mem;
    CHECK(VK(vkAllocateMemory)(device, &mai, NULL, &mem));
    CHECK(VK(vkBindImageMemory)(device, img, mem, 0));

    VkImageViewCreateInfo ivci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = wf,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    VkImageView wview, rview;
    CHECK(VK(vkCreateImageView)(device, &ivci, NULL, &wview));
    ivci.format = rf;
    CHECK(VK(vkCreateImageView)(device, &ivci, NULL, &rview));

    VkRenderPass rp1 = make_rp(wf, 1), rp2 = make_rp(rf, 0);
    VkFramebufferCreateInfo fbci = {
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp1,
        .attachmentCount = 1, .pAttachments = &wview, .width = w, .height = h, .layers = 1,
    };
    VkFramebuffer fb1, fb2;
    CHECK(VK(vkCreateFramebuffer)(device, &fbci, NULL, &fb1));
    fbci.renderPass = rp2;
    fbci.pAttachments = &rview;
    CHECK(VK(vkCreateFramebuffer)(device, &fbci, NULL, &fb2));
    VkPipeline p1 = make_pipe(rp1, w, h, w * 3 / 4, h);
    VkPipeline p2 = make_pipe(rp2, w, h, w / 2, h / 2);

    VkDeviceSize copy_size = (VkDeviceSize)w * h * 4, fetch_size = (VkDeviceSize)w * h * 16;
    struct buffer copy_buf, fb_r, fb_w;
    make_buffer(&copy_buf, copy_size, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    make_buffer(&fb_r, fetch_size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    make_buffer(&fb_w, fetch_size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);

    VkDescriptorPoolSize dps[2] = {
        { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 },
        { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 },
    };
    VkDescriptorPoolCreateInfo dpci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 2, .poolSizeCount = 2, .pPoolSizes = dps,
    };
    VkDescriptorPool dpool;
    CHECK(VK(vkCreateDescriptorPool)(device, &dpci, NULL, &dpool));
    VkDescriptorSetLayout dsls[2] = { dsl, dsl };
    VkDescriptorSetAllocateInfo dsai = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = dpool, .descriptorSetCount = 2, .pSetLayouts = dsls,
    };
    VkDescriptorSet sets[2];
    CHECK(VK(vkAllocateDescriptorSets)(device, &dsai, sets));
    VkImageView views[2] = { rview, wview };
    struct buffer *outs[2] = { &fb_r, &fb_w };
    for (int i = 0; i < 2; i++) {
        VkDescriptorImageInfo dii = { sampler, views[i], VK_IMAGE_LAYOUT_GENERAL };
        VkDescriptorBufferInfo dbi = { outs[i]->buf, 0, VK_WHOLE_SIZE };
        VkWriteDescriptorSet wds[2] = {
            { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[i], .dstBinding = 0,
              .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
              .pImageInfo = &dii },
            { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[i], .dstBinding = 1,
              .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
              .pBufferInfo = &dbi },
        };
        VK(vkUpdateDescriptorSets)(device, 2, wds, 0, NULL);
    }
    VkPipelineShaderStageCreateInfo css = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
        .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = cs, .pName = "main",
    };
    VkComputePipelineCreateInfo cpci = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .stage = css, .layout = clayout,
    };
    VkPipeline cpipe;
    CHECK(VK(vkCreateComputePipelines)(device, VK_NULL_HANDLE, 1, &cpci, NULL, &cpipe));

    VkClearValue clear = { .color = { .float32 = { 0.2f, 0.5f, 0.8f, 1.0f } } };
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    CHECK(VK(vkResetCommandBuffer)(cmd, 0));
    CHECK(VK(vkBeginCommandBuffer)(cmd, &bi));
    VkRenderPassBeginInfo rpb = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = rp1, .framebuffer = fb1,
        .renderArea = { { 0, 0 }, { (uint32_t)w, (uint32_t)h } },
        .clearValueCount = 1, .pClearValues = &clear,
    };
    VK(vkCmdBeginRenderPass)(cmd, &rpb, VK_SUBPASS_CONTENTS_INLINE);
    VK(vkCmdBindPipeline)(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p1);
    VK(vkCmdDraw)(cmd, 3, 1, 0, 0);
    VK(vkCmdEndRenderPass)(cmd);
    VkMemoryBarrier mb = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
    };
    VK(vkCmdPipelineBarrier)(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                             VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    rpb.renderPass = rp2;
    rpb.framebuffer = fb2;
    rpb.clearValueCount = 0;
    VK(vkCmdBeginRenderPass)(cmd, &rpb, VK_SUBPASS_CONTENTS_INLINE);
    VK(vkCmdBindPipeline)(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p2);
    VK(vkCmdDraw)(cmd, 3, 1, 0, 0);
    VK(vkCmdEndRenderPass)(cmd);
    mb.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
    VK(vkCmdPipelineBarrier)(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0, 1, &mb, 0, NULL, 0, NULL);
    VkBufferImageCopy region = {
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .imageExtent = { (uint32_t)w, (uint32_t)h, 1 },
    };
    VK(vkCmdCopyImageToBuffer)(cmd, img, VK_IMAGE_LAYOUT_GENERAL, copy_buf.buf, 1, &region);
    uint32_t pc[2] = { (uint32_t)w, (uint32_t)h };
    VK(vkCmdBindPipeline)(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, cpipe);
    for (int i = 0; i < 2; i++) {
        VK(vkCmdBindDescriptorSets)(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, clayout, 0, 1, &sets[i], 0, NULL);
        VK(vkCmdPushConstants)(cmd, clayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 8, pc);
        VK(vkCmdDispatch)(cmd, (w + 7) / 8, (h + 7) / 8, 1);
    }
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    VK(vkCmdPipelineBarrier)(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    CHECK(VK(vkEndCommandBuffer)(cmd));
    VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd };
    CHECK(VK(vkQueueSubmit)(queue, 1, &si, fence));
    CHECK(VK(vkWaitForFences)(device, 1, &fence, VK_TRUE, UINT64_MAX));
    CHECK(VK(vkResetFences)(device, 1, &fence));

    dump(dir, id, "copy", copy_buf.map, copy_size);
    dump(dir, id, "fetchR", fb_r.map, fetch_size);
    dump(dir, id, "fetchW", fb_w.map, fetch_size);
    printf("MUT case%02d %-10s size %8llu write %-10s read %-10s  copy %08x  fetchR %08x  fetchW %08x\n",
           id, l->name, (unsigned long long)last_size, fname(wf), fname(rf), hash(copy_buf.map, copy_size),
           hash(fb_r.map, fetch_size), hash(fb_w.map, fetch_size));

    free_buffer(&copy_buf);
    free_buffer(&fb_r);
    free_buffer(&fb_w);
    VK(vkDestroyPipeline)(device, cpipe, NULL);
    VK(vkDestroyDescriptorPool)(device, dpool, NULL);
    VK(vkDestroyPipeline)(device, p1, NULL);
    VK(vkDestroyPipeline)(device, p2, NULL);
    VK(vkDestroyFramebuffer)(device, fb1, NULL);
    VK(vkDestroyFramebuffer)(device, fb2, NULL);
    VK(vkDestroyRenderPass)(device, rp1, NULL);
    VK(vkDestroyRenderPass)(device, rp2, NULL);
    VK(vkDestroyImageView)(device, wview, NULL);
    VK(vkDestroyImageView)(device, rview, NULL);
    VK(vkDestroyImage)(device, img, NULL);
    VK(vkFreeMemory)(device, mem, NULL);
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 3) {
        fprintf(stderr, "usage: %s <path-to-vulkan-HAL.so> <outdir>\n", argv[0]);
        return 1;
    }
    int w = env_int("UBWC_W", 1280), h = env_int("UBWC_H", 720);
    init_vulkan(argv[1]);
    printf("lib: %s  %dx%d  TU_DEBUG=%s  TU_UBWC_MUTABLE=%s\n", argv[1], w, h,
           getenv("TU_DEBUG") ? getenv("TU_DEBUG") : "",
           getenv("TU_UBWC_MUTABLE") ? getenv("TU_UBWC_MUTABLE") : "");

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

    vs = shader(bench_vert_spv, sizeof(bench_vert_spv));
    fs = shader(ubwc_pat_f_frag_spv, sizeof(ubwc_pat_f_frag_spv));
    cs = shader(ubwc_raw_comp_spv, sizeof(ubwc_raw_comp_spv));
    VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    CHECK(VK(vkCreatePipelineLayout)(device, &plci, NULL, &glayout));
    VkDescriptorSetLayoutBinding b[2] = {
        { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
    };
    VkDescriptorSetLayoutCreateInfo dslci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = b,
    };
    CHECK(VK(vkCreateDescriptorSetLayout)(device, &dslci, NULL, &dsl));
    VkPushConstantRange pcr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, 8 };
    VkPipelineLayoutCreateInfo cplci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr,
    };
    CHECK(VK(vkCreatePipelineLayout)(device, &cplci, NULL, &clayout));
    VkSamplerCreateInfo sci = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
    };
    CHECK(VK(vkCreateSampler)(device, &sci, NULL, &sampler));

    int id = 0;
    for (size_t li = 0; li < sizeof(lists) / sizeof(lists[0]); li++)
        for (int wi = 0; wi < lists[li].n; wi++)
            for (int ri = 0; ri < lists[li].n; ri++)
                run_case(id++, &lists[li], lists[li].v[wi], lists[li].v[ri], w, h, cmd, fence, argv[2]);
    printf("MUT done: %d cases\n", id);
    return 0;
}
