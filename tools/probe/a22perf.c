/*
 * Turnip A22 GPU micro-benchmark: clears, compute image writes, wave size and
 * descriptor prefetch. Times each case with GPU timestamps and prints a
 * checksum of the rendered output, so two builds can be compared for both
 * speed and correctness.
 *
 * Env: PERF_REPS (default 40), PERF_ONLY (substring of the case name).
 * Usage: a22perf <path-to-HAL.so>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <dlfcn.h>
#include "android_hwvulkan.h"
#include "bench_vert_spv.h"
#include "perf_fs_spv.h"
#include "perf_cs2d_spv.h"
#include "perf_wave_spv.h"

#define CHECK(x) do { VkResult _r = (x); if (_r != VK_SUCCESS) { \
    fprintf(stderr, "FAILED %s -> %d (line %d)\n", #x, _r, __LINE__); exit(1); } } while (0)
#define W 1280
#define H 720
#define NTEX 24

static PFN_vkGetInstanceProcAddr gipa;
static VkInstance inst;
static VkPhysicalDevice phys;
static VkDevice dev;
static VkQueue queue;
static double period;
static VkCommandPool pool;
static VkCommandBuffer cmd;
static VkFence fence;
static VkQueryPool qp;
static VkBuffer rb;
static uint8_t *rbmap;

static void *G(const char *n)
{
    void *p = (void *)gipa(inst, n);
    if (!p) { fprintf(stderr, "missing %s\n", n); exit(1); }
    return p;
}
#define VK(fn) ((PFN_##fn)G(#fn))

struct img { VkImage i; VkImageView v; VkFormat f; int w, h, d; };
static struct img tex[NTEX], color, depth, st8, st16, vol;
static VkBuffer ubo;

static int mhz(void)
{
    FILE *f = fopen("/sys/class/kgsl/kgsl-3d0/clock_mhz", "r");
    int m = -1;
    if (f) { if (fscanf(f, "%d", &m) != 1) m = -1; fclose(f); }
    return m;
}

static VkDeviceMemory alloc(VkMemoryRequirements r, VkMemoryPropertyFlags fl)
{
    VkPhysicalDeviceMemoryProperties mp;
    VK(vkGetPhysicalDeviceMemoryProperties)(phys, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
        if ((r.memoryTypeBits >> i & 1) && (mp.memoryTypes[i].propertyFlags & fl) == fl) {
            VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, r.size, i };
            VkDeviceMemory m;
            CHECK(VK(vkAllocateMemory)(dev, &ai, NULL, &m));
            return m;
        }
    exit(1);
}

static struct img mkimg(VkFormat f, int w, int h, int d, VkImageUsageFlags us)
{
    struct img o = { .f = f, .w = w, .h = h, .d = d };
    VkImageCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = d > 1 ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D, .format = f, .extent = { w, h, d },
        .mipLevels = 1, .arrayLayers = 1, .samples = 1, .usage = us };
    CHECK(VK(vkCreateImage)(dev, &ci, NULL, &o.i));
    VkMemoryRequirements r;
    VK(vkGetImageMemoryRequirements)(dev, o.i, &r);
    CHECK(VK(vkBindImageMemory)(dev, o.i, alloc(r, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT), 0));
    VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = o.i,
        .viewType = d > 1 ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D, .format = f,
        .subresourceRange = { f == VK_FORMAT_D32_SFLOAT ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    CHECK(VK(vkCreateImageView)(dev, &vi, NULL, &o.v));
    return o;
}

static VkBuffer mkbuf(VkDeviceSize sz, VkBufferUsageFlags us, void **map)
{
    VkBufferCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = sz, .usage = us };
    VkBuffer b;
    CHECK(VK(vkCreateBuffer)(dev, &ci, NULL, &b));
    VkMemoryRequirements r;
    VK(vkGetBufferMemoryRequirements)(dev, b, &r);
    VkDeviceMemory m = alloc(r, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CHECK(VK(vkBindBufferMemory)(dev, b, m, 0));
    CHECK(VK(vkMapMemory)(dev, m, 0, sz, 0, map));
    return b;
}

static void barrier(void)
{
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL,
        VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT };
    VK(vkCmdPipelineBarrier)(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                             0, 1, &mb, 0, NULL, 0, NULL);
}

static void begin(void)
{
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    CHECK(VK(vkResetCommandBuffer)(cmd, 0));
    CHECK(VK(vkBeginCommandBuffer)(cmd, &bi));
}

static void submit(void)
{
    VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd };
    CHECK(VK(vkQueueSubmit)(queue, 1, &si, fence));
    CHECK(VK(vkWaitForFences)(dev, 1, &fence, VK_TRUE, UINT64_MAX));
    CHECK(VK(vkResetFences)(dev, 1, &fence));
}

static VkClearValue cc(int i) { return (VkClearValue){ .color.float32 = { .1f + (i & 7) * .1f, .3f, .6f, 1 } }; }

static void rp_begin(int clear, int w, int h, int i)
{
    VkRenderingAttachmentInfo c = { .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = color.v,
        .imageLayout = VK_IMAGE_LAYOUT_GENERAL, .loadOp = clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .clearValue = cc(i) };
    VkRenderingAttachmentInfo z = c;
    z.imageView = depth.v;
    z.clearValue.depthStencil.depth = 1.0f;
    VkRenderingInfo ri = { .sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = { { 0, 0 }, { w, h } },
        .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &c, .pDepthAttachment = &z };
    VK(vkCmdBeginRendering)(cmd, &ri);
}

static VkPipelineLayout gl, cl;
static VkDescriptorSet gs, cs;
static const int wn[] = { 4, 8, 12, 16, 20, 26 };
#define NWN 6
#define NWAVE (3 * NWN)
static VkPipeline gp[5 + NWAVE], cp[4];

static VkShaderModule mod(const uint32_t *c, size_t n)
{
    VkShaderModuleCreateInfo ci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, n, c };
    VkShaderModule m;
    CHECK(VK(vkCreateShaderModule)(dev, &ci, NULL, &m));
    return m;
}

static VkDescriptorSet mkset(const VkDescriptorSetLayoutBinding *b, int n, VkPipelineLayout *pl)
{
    VkDescriptorSetLayoutCreateInfo li = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = n, .pBindings = b };
    VkDescriptorSetLayout l;
    CHECK(VK(vkCreateDescriptorSetLayout)(dev, &li, NULL, &l));
    VkDescriptorPoolSize ps[3] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 32 },
        { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 8 }, { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 2 } };
    VkDescriptorPoolCreateInfo pi = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1,
        .poolSizeCount = 3, .pPoolSizes = ps };
    VkDescriptorPool p;
    CHECK(VK(vkCreateDescriptorPool)(dev, &pi, NULL, &p));
    VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, p, 1, &l };
    VkDescriptorSet s;
    CHECK(VK(vkAllocateDescriptorSets)(dev, &ai, &s));
    VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &l };
    CHECK(VK(vkCreatePipelineLayout)(dev, &pli, NULL, pl));
    return s;
}

static void wr(VkDescriptorSet s, int b, int e, VkDescriptorType t, VkSampler sm, VkImageView v)
{
    VkDescriptorImageInfo ii = { sm, v, VK_IMAGE_LAYOUT_GENERAL };
    VkDescriptorBufferInfo bi = { ubo, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet w = { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = s, .dstBinding = b,
        .dstArrayElement = e, .descriptorCount = 1, .descriptorType = t, .pImageInfo = &ii, .pBufferInfo = &bi };
    VK(vkUpdateDescriptorSets)(dev, 1, &w, 0, NULL);
}

static void init(const char *lib)
{
    void *h = dlopen(lib, RTLD_NOW | RTLD_LOCAL);
    if (!h) { fprintf(stderr, "dlopen: %s\n", dlerror()); exit(1); }
    hwvulkan_module_t *m = (hwvulkan_module_t *)dlsym(h, "HMI");
    struct hw_device_t *d = NULL;
    if (!m || m->common.methods->open(&m->common, HWVULKAN_DEVICE_0, &d)) exit(1);
    hwvulkan_device_t *vd = (hwvulkan_device_t *)d;
    gipa = vd->GetInstanceProcAddr;
    VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_3 };
    VkInstanceCreateInfo ii = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
    CHECK(vd->CreateInstance(&ii, NULL, &inst));
    uint32_t n = 1;
    VK(vkEnumeratePhysicalDevices)(inst, &n, &phys);
    VkPhysicalDeviceProperties pr;
    VK(vkGetPhysicalDeviceProperties)(phys, &pr);
    period = pr.limits.timestampPeriod;
    float prio = 1;
    VkDeviceQueueCreateInfo qi = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &prio };
    VkPhysicalDeviceVulkan13Features f13 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, .dynamicRendering = VK_TRUE };
    VkDeviceCreateInfo di = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &f13, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi };
    CHECK(VK(vkCreateDevice)(phys, &di, NULL, &dev));
    VK(vkGetDeviceQueue)(dev, 0, 0, &queue);
    VkCommandPoolCreateInfo pi = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT };
    CHECK(VK(vkCreateCommandPool)(dev, &pi, NULL, &pool));
    VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, pool, 0, 1 };
    CHECK(VK(vkAllocateCommandBuffers)(dev, &ai, &cmd));
    VkFenceCreateInfo fi = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    CHECK(VK(vkCreateFence)(dev, &fi, NULL, &fence));
    VkQueryPoolCreateInfo qpi = { .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = 2 };
    CHECK(VK(vkCreateQueryPool)(dev, &qpi, NULL, &qp));
}

static void toimg(struct img *o, int up)
{
    VkBufferImageCopy c = { .imageSubresource = { o->f == VK_FORMAT_D32_SFLOAT ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .imageExtent = { o->w, o->h, o->d } };
    if (up) VK(vkCmdCopyBufferToImage)(cmd, rb, o->i, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
    else VK(vkCmdCopyImageToBuffer)(cmd, o->i, VK_IMAGE_LAYOUT_GENERAL, rb, 1, &c);
}

static void setup(void)
{
    VkImageUsageFlags xf = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VkImageUsageFlags sa = xf | VK_IMAGE_USAGE_SAMPLED_BIT;
    for (int i = 0; i < NTEX; i++) tex[i] = mkimg(VK_FORMAT_R8G8B8A8_UNORM, 512, 512, 1, sa);
    color = mkimg(VK_FORMAT_R8G8B8A8_UNORM, W, H, 1, sa | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    depth = mkimg(VK_FORMAT_D32_SFLOAT, W, H, 1, xf | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
    st8 = mkimg(VK_FORMAT_R8G8B8A8_UNORM, W, H, 1, sa | VK_IMAGE_USAGE_STORAGE_BIT);
    st16 = mkimg(VK_FORMAT_R16G16B16A16_SFLOAT, W, H, 1, sa | VK_IMAGE_USAGE_STORAGE_BIT);
    vol = mkimg(VK_FORMAT_R16G16B16A16_SFLOAT, 160, 96, 64, sa | VK_IMAGE_USAGE_STORAGE_BIT);
    rb = mkbuf(W * H * 16, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, (void **)&rbmap);
    float *u;
    ubo = mkbuf(512, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, (void **)&u);
    for (int i = 0; i < 32; i++) {
        u[i * 4] = (i % 7) * .4f; u[i * 4 + 1] = (i % 5) * .3f; u[i * 4 + 2] = .3f + (i % 3) * .2f; u[i * 4 + 3] = .4f;
    }
    struct img *all[NTEX + 5];
    for (int i = 0; i < NTEX; i++) all[i] = &tex[i];
    all[NTEX] = &color; all[NTEX + 1] = &depth; all[NTEX + 2] = &st8; all[NTEX + 3] = &st16; all[NTEX + 4] = &vol;
    begin();
    for (int i = 0; i < NTEX + 5; i++) {
        VkImageMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
            .newLayout = VK_IMAGE_LAYOUT_GENERAL, .image = all[i]->i,
            .subresourceRange = { all[i] == &depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
        VK(vkCmdPipelineBarrier)(cmd, 1, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    }
    CHECK(VK(vkEndCommandBuffer)(cmd));
    submit();
    for (int i = 0; i < NTEX; i++) {
        uint32_t s = 12345 + i * 777;
        for (int p = 0; p < 512 * 512; p++) {
            s = s * 1664525u + 1013904223u;
            int x = p & 511, y = p >> 9;
            rbmap[p * 4] = (x + i * 9) / 2 + (s >> 28);
            rbmap[p * 4 + 1] = (y + i * 5) / 2 + (s >> 27 & 15);
            rbmap[p * 4 + 2] = ((x ^ y) >> 1) & 255;
            rbmap[p * 4 + 3] = 255;
        }
        begin(); toimg(&tex[i], 1); barrier();
        CHECK(VK(vkEndCommandBuffer)(cmd));
        submit();
    }

    VkSamplerCreateInfo si = { .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = 1, .minFilter = 1 };
    VkSampler sm;
    CHECK(VK(vkCreateSampler)(dev, &si, NULL, &sm));
    VkDescriptorSetLayoutBinding gb[2] = {
        { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, NTEX, VK_SHADER_STAGE_FRAGMENT_BIT },
        { 25, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT } };
    gs = mkset(gb, 2, &gl);
    for (int i = 0; i < NTEX; i++) wr(gs, 0, i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, sm, tex[i].v);
    wr(gs, 25, 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 0, 0);
    VkDescriptorSetLayoutBinding cb[4] = {
        { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT },
        { 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT },
        { 2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT },
        { 3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT } };
    cs = mkset(cb, 4, &cl);
    wr(cs, 0, 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, sm, tex[0].v);
    wr(cs, 1, 0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 0, st8.v);
    wr(cs, 2, 0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 0, st16.v);
    wr(cs, 3, 0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 0, vol.v);

    VkShaderModule vs = mod(bench_vert_spv, sizeof bench_vert_spv), fs = mod(perf_fs_spv, sizeof perf_fs_spv);
    VkShaderModule csm = mod(perf_cs2d_spv, sizeof perf_cs2d_spv);
    VkShaderModule wfs = mod(perf_wave_spv, sizeof perf_wave_spv);
    const char *only = getenv("PERF_ONLY");
    for (int k = 0; k < 5 + NWAVE; k++) {
        if (k >= 5 && !(only && !strncmp(only, "w_", 2))) break;
        int spec[2] = { k < 5 ? k : wn[(k - 5) % NWN], (k - 5) / NWN };
        VkSpecializationMapEntry me[2] = { { 0, 0, 4 }, { 1, 4, 4 } };
        VkSpecializationInfo sp = { k < 5 ? 1 : 2, me, 8, spec };
        VkPipelineShaderStageCreateInfo st[2] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = k < 5 ? fs : wfs, .pName = "main", .pSpecializationInfo = &sp } };
        VkPipelineVertexInputStateCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
        VkPipelineInputAssemblyStateCreateInfo ia = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
        VkViewport vp = { 0, 0, W, H, 0, 1 };
        VkPipelineViewportStateCreateInfo vps = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .pViewports = &vp, .scissorCount = 1 };
        VkDynamicState dy = VK_DYNAMIC_STATE_SCISSOR;
        VkPipelineDynamicStateCreateInfo dyn = { .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 1, .pDynamicStates = &dy };
        VkPipelineRasterizationStateCreateInfo rs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1 };
        VkPipelineMultisampleStateCreateInfo ms = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = 1 };
        VkPipelineColorBlendAttachmentState ba = { .colorWriteMask = 15 };
        VkPipelineColorBlendStateCreateInfo bs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &ba };
        VkPipelineDepthStencilStateCreateInfo ds = { .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
        VkPipelineRenderingCreateInfo ri = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .colorAttachmentCount = 1, .pColorAttachmentFormats = &color.f, .depthAttachmentFormat = depth.f };
        VkGraphicsPipelineCreateInfo gi = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &ri, .stageCount = 2, .pStages = st,
            .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vps, .pRasterizationState = &rs, .pMultisampleState = &ms,
            .pDynamicState = &dyn, .pDepthStencilState = &ds, .pColorBlendState = &bs, .layout = gl };
        CHECK(VK(vkCreateGraphicsPipelines)(dev, 0, 1, &gi, NULL, &gp[k]));
    }
    static const uint32_t cspec[4][3] = { { 0, 8, 8 }, { 1, 8, 8 }, { 2, 8, 8 }, { 0, 16, 1 } };
    for (int k = 0; k < 4; k++) {
        VkSpecializationMapEntry me[3] = { { 0, 0, 4 }, { 1, 4, 4 }, { 2, 8, 4 } };
        VkSpecializationInfo sp = { 3, me, 12, cspec[k] };
        VkComputePipelineCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .layout = cl,
            .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = csm, .pName = "main", .pSpecializationInfo = &sp } };
        CHECK(VK(vkCreateComputePipelines)(dev, 0, 1, &ci, NULL, &cp[k]));
    }
}

enum { CLR_LOAD, CLR_LOAD_S, CLR_FULL, CLR_RECT, CLR_R16, CLR_R32, CLR_R96, CLR_R128, CLR_R192, CLR_R256, CLR_IMG, HUD, FS0, FS1, FS2, FS3, FS4, CS8, CS16, CS3D, CSROW, CS_READ, NCASE };
static const char *names[] = { "clr_loadop", "clr_loadop_256", "clr_att_full", "clr_att_rect64", "clr_att_r16", "clr_att_r32", "clr_att_r96", "clr_att_r128", "clr_att_r192", "clr_att_r256", "clr_image", "hud_load",
    "fs_simple", "fs_pbr6", "fs_regpress", "fs_24tex", "fs_loopbranch", "cs_rgba8", "cs_rgba16f", "cs_3d", "cs_row16x1", "cs_write_read" };

static void draw(int k, int n, int w, int h)
{
    VkRect2D sc = { { 0, 0 }, { w, h } };
    VK(vkCmdSetScissor)(cmd, 0, 1, &sc);
    VK(vkCmdBindPipeline)(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, gp[k]);
    VK(vkCmdBindDescriptorSets)(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, gl, 0, 1, &gs, 0, NULL);
    for (int i = 0; i < n; i++) VK(vkCmdDraw)(cmd, 3, 1, 0, 0);
}

static struct img *record(int c)
{
    struct img *out = &color;
    if (c >= NCASE) {
        rp_begin(1, W, H, 0);
        draw(c - NCASE + 5, 3, W, H);
        VK(vkCmdEndRendering)(cmd);
    } else if (c <= CLR_LOAD_S) {
        int w = c == CLR_LOAD ? W : 256, h = c == CLR_LOAD ? H : 256;
        for (int i = 0; i < 24; i++) { rp_begin(1, w, h, i); VK(vkCmdEndRendering)(cmd); barrier(); }
    } else if (c >= CLR_FULL && c < CLR_IMG) {
        rp_begin(1, W, H, 0);
        for (int i = 0; i < (c == CLR_FULL ? 24 : 200); i++) {
            VkClearAttachment a[2] = { { VK_IMAGE_ASPECT_COLOR_BIT, 0, cc(i) }, { VK_IMAGE_ASPECT_DEPTH_BIT, 0, { .depthStencil = { .5f, 0 } } } };
            VkClearRect r = { { { 0, 0 }, { W, H } }, 0, 1 };
            static const int sz[] = { 16, 32, 96, 128, 192, 256 };
            if (c > CLR_RECT) {
                int q = sz[c - CLR_R16], nx = W / q, ny = H / q;
                r.rect = (VkRect2D){ { i % nx * q, i / nx % ny * q }, { q, q } };
            }
            if (c == CLR_RECT) r.rect = (VkRect2D){ { (i % 19) * 65, (i / 19) * 61 }, { 64, 60 } };
            VK(vkCmdClearAttachments)(cmd, 2, a, 1, &r);
        }
        VK(vkCmdEndRendering)(cmd);
    } else if (c == CLR_IMG) {
        VkImageSubresourceRange r = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        for (int i = 0; i < 24; i++) {
            VkClearValue v = cc(i);
            VK(vkCmdClearColorImage)(cmd, color.i, VK_IMAGE_LAYOUT_GENERAL, &v.color, 1, &r);
            barrier();
        }
    } else if (c == HUD) {
        /* Full-size LOAD passes that touch one corner: empty tiles should cost nothing. */
        for (int i = 0; i < 12; i++) {
            rp_begin(0, W, H, 0);
            draw(0, 8, 160, 90);
            VK(vkCmdEndRendering)(cmd);
            barrier();
        }
    } else if (c <= FS4) {
        rp_begin(1, W, H, 0);
        draw(c - FS0, c == FS0 ? 12 : 4, W, H);
        VK(vkCmdEndRendering)(cmd);
    } else {
        int k = c == CS_READ ? 0 : c - CS8;
        out = k == 1 ? &st16 : k == 2 ? &vol : &st8;
        for (int i = 0; i < (k == 2 ? 8 : 4); i++) {
            VK(vkCmdBindPipeline)(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, cp[k]);
            VK(vkCmdBindDescriptorSets)(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, cl, 0, 1, &cs, 0, NULL);
            if (k == 2) VK(vkCmdDispatch)(cmd, 20, 12, 64);
            else if (k == 3) VK(vkCmdDispatch)(cmd, W / 16, H, 1);
            else VK(vkCmdDispatch)(cmd, W / 8, H / 8, 1);
            barrier();
            if (c == CS_READ) {
                VkImageBlit b = { { 1, 0, 0, 1 }, { { 0, 0, 0 }, { W, H, 1 } }, { 1, 0, 0, 1 }, { { 0, 0, 0 }, { W, H, 1 } } };
                VK(vkCmdBlitImage)(cmd, st8.i, VK_IMAGE_LAYOUT_GENERAL, color.i, VK_IMAGE_LAYOUT_GENERAL, 1, &b, 0);
                barrier();
                out = &color;
            }
        }
    }
    return out;
}

static int cmpd(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

int main(int argc, char **argv)
{
    if (argc < 2) return 1;
    int reps = getenv("PERF_REPS") ? atoi(getenv("PERF_REPS")) : 40;
    const char *only = getenv("PERF_ONLY");
    init(argv[1]);
    setup();
    static const char *wm[] = { "w_tex", "w_alu", "w_branch" };
    for (int c = 0; c < NCASE + NWAVE; c++) {
        char nm[32];
        if (c < NCASE) snprintf(nm, sizeof nm, "%s", names[c]);
        else snprintf(nm, sizeof nm, "%s_%d", wm[(c - NCASE) / NWN], wn[(c - NCASE) % NWN]);
        if (only ? !strstr(nm, only) : c >= NCASE) continue;
        /* Longer branch chains run past the GPU hang timeout. */
        if (c >= NCASE + 2 * NWN && wn[(c - NCASE) % NWN] > 16) continue;
        begin();
        VK(vkCmdResetQueryPool)(cmd, qp, 0, 2);
        VK(vkCmdWriteTimestamp)(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, qp, 0);
        struct img *out = record(c);
        VK(vkCmdWriteTimestamp)(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, qp, 1);
        CHECK(VK(vkEndCommandBuffer)(cmd));
        double us[400];
        struct timespec a, b;
        clock_gettime(CLOCK_MONOTONIC, &a);
        do { submit(); clock_gettime(CLOCK_MONOTONIC, &b); }
        while ((b.tv_sec - a.tv_sec) * 1e3 + (b.tv_nsec - a.tv_nsec) / 1e6 < 250);
        /* Keep only samples whose clock did not change around them. */
        if (reps > 400) reps = 400;
        int clk = mhz();
        for (int r = 0, tries = 0; r < reps && tries < reps * 20; tries++) {
            submit();
            int now = mhz();
            if (now != clk) { clk = now; r = 0; continue; }
            uint64_t t[2];
            CHECK(VK(vkGetQueryPoolResults)(dev, qp, 0, 2, sizeof t, t, 8, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
            us[r++] = (t[1] - t[0]) * period / 1e3;
        }
        qsort(us, reps, sizeof(double), cmpd);
        begin(); toimg(out, 0); barrier();
        CHECK(VK(vkEndCommandBuffer)(cmd));
        submit();
        size_t sz = (size_t)out->w * out->h * out->d * (out->f == VK_FORMAT_R16G16B16A16_SFLOAT ? 8 : 4);
        uint64_t hsh = 1469598103934665603ull;
        for (size_t i = 0; i < sz; i++) hsh = (hsh ^ rbmap[i]) * 1099511628211ull;
        printf("PERF %-15s med %9.1f us  min %9.1f  %4d MHz  sum %016llx\n", nm, us[reps / 2], us[0], clk, (unsigned long long)hsh);
        fflush(stdout);
    }
    return 0;
}
