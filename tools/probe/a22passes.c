/*
 * Turnip A22 render-pass overhead benchmark.
 *
 * Measures the GPU time of many small render passes (one full-screen draw
 * each) with GPU timestamps, to separate the fixed per-pass cost from the
 * pixel work. Runs against any Android Vulkan HAL that exports HMI, so the
 * same binary measures a Turnip package and the system driver
 * (/vendor/lib64/hw/vulkan.adreno.so).
 *
 * Cases, per render-target size:
 *   one_pass  : 1 pass with N draws          (per-draw cost, no pass overhead)
 *   indep     : N passes, 1 draw each, no barriers between them
 *   chain     : N passes, 1 draw each, colour-write -> fragment-read barrier
 *               between passes (like a bloom / blur chain)
 *   s_indep   : N passes that sample a fixed texture, no barriers
 *   s_chain   : N passes that each sample the previous pass's output, with
 *               the barrier that dependency needs
 *
 * Env: PASS_N (default 200), PASS_REPS (default 30), PASS_SIZES
 *      (default "16x16,80x45,320x180,640x360,1280x720").
 *
 * Usage: a22passes <path-to-HAL.so>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <dlfcn.h>

#include "android_hwvulkan.h"
#include "bench_vert_spv.h"
#include "bench_frag_spv.h"
#include "sample_frag_spv.h"

#define CHECK(x) do { VkResult _r = (x); if (_r != VK_SUCCESS) { \
    fprintf(stderr, "FAILED %s -> %d (line %d)\n", #x, _r, __LINE__); exit(1); } } while (0)

static PFN_vkGetInstanceProcAddr gipa;
static VkInstance instance;
static VkPhysicalDevice phys;
static VkDevice device;
static VkQueue queue;
static uint32_t qfamily;
static double ts_period_ns;
static uint64_t ts_mask;

static void *G(const char *name)
{
    void *p = (void *)gipa(instance, name);
    if (!p) { fprintf(stderr, "missing entrypoint %s\n", name); exit(1); }
    return p;
}
#define VK(fn) ((PFN_##fn)G(#fn))

static double now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

static int env_int(const char *name, int def)
{
    const char *v = getenv(name);
    return v && *v ? atoi(v) : def;
}

static int gpu_clock_mhz(void)
{
    FILE *f = fopen("/sys/class/kgsl/kgsl-3d0/clock_mhz", "r");
    int mhz = -1;
    if (f) {
        if (fscanf(f, "%d", &mhz) != 1)
            mhz = -1;
        fclose(f);
    }
    return mhz;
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
        .pApplicationName = "a22passes",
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
    ts_period_ns = props.limits.timestampPeriod;
    printf("GPU: %s  driver 0x%x  api %u.%u.%u  timestampPeriod %.3f ns\n", props.deviceName,
           props.driverVersion, VK_VERSION_MAJOR(props.apiVersion),
           VK_VERSION_MINOR(props.apiVersion), VK_VERSION_PATCH(props.apiVersion), ts_period_ns);

    uint32_t qn = 0;
    VK(vkGetPhysicalDeviceQueueFamilyProperties)(phys, &qn, NULL);
    VkQueueFamilyProperties qp[16];
    if (qn > 16) qn = 16;
    VK(vkGetPhysicalDeviceQueueFamilyProperties)(phys, &qn, qp);
    qfamily = UINT32_MAX;
    for (uint32_t i = 0; i < qn; i++) {
        if (qp[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { qfamily = i; break; }
    }
    if (qfamily == UINT32_MAX) { fprintf(stderr, "no graphics queue\n"); exit(1); }
    uint32_t bits = qp[qfamily].timestampValidBits;
    if (!bits) { fprintf(stderr, "queue has no timestamps\n"); exit(1); }
    ts_mask = bits >= 64 ? ~0ull : ((1ull << bits) - 1);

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

struct target {
    VkImage img;
    VkDeviceMemory mem;
    VkImageView view;
    VkFramebuffer fb;
};

static void make_target(struct target *t, VkRenderPass rp, int w, int h)
{
    VkImageCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .extent = { (uint32_t)w, (uint32_t)h, 1 },
        .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    CHECK(VK(vkCreateImage)(device, &ici, NULL, &t->img));
    VkMemoryRequirements req;
    VK(vkGetImageMemoryRequirements)(device, t->img, &req);
    VkMemoryAllocateInfo mai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = req.size,
        .memoryTypeIndex = find_memory(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT),
    };
    CHECK(VK(vkAllocateMemory)(device, &mai, NULL, &t->mem));
    CHECK(VK(vkBindImageMemory)(device, t->img, t->mem, 0));
    VkImageViewCreateInfo ivci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = t->img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    CHECK(VK(vkCreateImageView)(device, &ivci, NULL, &t->view));
    VkFramebufferCreateInfo fbci = {
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
        .renderPass = rp, .attachmentCount = 1, .pAttachments = &t->view,
        .width = w, .height = h, .layers = 1,
    };
    CHECK(VK(vkCreateFramebuffer)(device, &fbci, NULL, &t->fb));
}

static void free_target(struct target *t)
{
    VK(vkDestroyFramebuffer)(device, t->fb, NULL);
    VK(vkDestroyImageView)(device, t->view, NULL);
    VK(vkDestroyImage)(device, t->img, NULL);
    VK(vkFreeMemory)(device, t->mem, NULL);
}

enum mode { ONE_PASS, INDEP, CHAIN, S_INDEP, S_CHAIN };
static const char *mode_name[] = { "one_pass", "indep", "chain", "s_indep", "s_chain" };

static int cmp_dbl(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

static void bench_size(int w, int h, int n, int reps)
{
    VkAttachmentDescription att = {
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout = VK_IMAGE_LAYOUT_GENERAL,
        .finalLayout = VK_IMAGE_LAYOUT_GENERAL,
    };
    VkAttachmentReference ref = { 0, VK_IMAGE_LAYOUT_GENERAL };
    VkSubpassDescription sub = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1, .pColorAttachments = &ref,
    };
    VkRenderPassCreateInfo rpci = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &att,
        .subpassCount = 1, .pSubpasses = &sub,
    };
    VkRenderPass rp;
    CHECK(VK(vkCreateRenderPass)(device, &rpci, NULL, &rp));

    struct target tg[3];
    for (int i = 0; i < 3; i++)
        make_target(&tg[i], rp, w, h);

    VkShaderModuleCreateInfo smci = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = sizeof(bench_vert_spv), .pCode = bench_vert_spv,
    };
    VkShaderModule vs, fs, sfs;
    CHECK(VK(vkCreateShaderModule)(device, &smci, NULL, &vs));
    smci.codeSize = sizeof(bench_frag_spv);
    smci.pCode = bench_frag_spv;
    CHECK(VK(vkCreateShaderModule)(device, &smci, NULL, &fs));
    smci.codeSize = sizeof(sample_frag_spv);
    smci.pCode = sample_frag_spv;
    CHECK(VK(vkCreateShaderModule)(device, &smci, NULL, &sfs));

    VkSamplerCreateInfo sci = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
    };
    VkSampler sampler;
    CHECK(VK(vkCreateSampler)(device, &sci, NULL, &sampler));
    VkDescriptorSetLayoutBinding dslb = {
        .binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
    };
    VkDescriptorSetLayoutCreateInfo dslci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 1, .pBindings = &dslb,
    };
    VkDescriptorSetLayout dsl;
    CHECK(VK(vkCreateDescriptorSetLayout)(device, &dslci, NULL, &dsl));
    VkDescriptorPoolSize dps = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3 };
    VkDescriptorPoolCreateInfo dpci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 3, .poolSizeCount = 1, .pPoolSizes = &dps,
    };
    VkDescriptorPool dpool;
    CHECK(VK(vkCreateDescriptorPool)(device, &dpci, NULL, &dpool));
    VkDescriptorSet sets[3];
    VkDescriptorSetLayout dsls[3] = { dsl, dsl, dsl };
    VkDescriptorSetAllocateInfo dsai = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = dpool, .descriptorSetCount = 3, .pSetLayouts = dsls,
    };
    CHECK(VK(vkAllocateDescriptorSets)(device, &dsai, sets));
    for (int i = 0; i < 3; i++) {
        VkDescriptorImageInfo dii = { sampler, tg[i].view, VK_IMAGE_LAYOUT_GENERAL };
        VkWriteDescriptorSet wds = {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = sets[i], .dstBinding = 0, .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &dii,
        };
        VK(vkUpdateDescriptorSets)(device, 1, &wds, 0, NULL);
    }

    VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    VkPipelineLayout layout, slayout;
    CHECK(VK(vkCreatePipelineLayout)(device, &plci, NULL, &layout));
    plci.setLayoutCount = 1;
    plci.pSetLayouts = &dsl;
    CHECK(VK(vkCreatePipelineLayout)(device, &plci, NULL, &slayout));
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
    VkRect2D sc = { { 0, 0 }, { (uint32_t)w, (uint32_t)h } };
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
        .layout = layout, .renderPass = rp,
    };
    VkPipeline pipe, spipe;
    CHECK(VK(vkCreateGraphicsPipelines)(device, VK_NULL_HANDLE, 1, &gpci, NULL, &pipe));
    stages[1].module = sfs;
    gpci.layout = slayout;
    CHECK(VK(vkCreateGraphicsPipelines)(device, VK_NULL_HANDLE, 1, &gpci, NULL, &spipe));

    VkQueryPoolCreateInfo qpci = {
        .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
        .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = 2,
    };
    VkQueryPool qpool;
    CHECK(VK(vkCreateQueryPool)(device, &qpci, NULL, &qpool));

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

    {
        VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        CHECK(VK(vkBeginCommandBuffer)(cmd, &bi));
        VkImageMemoryBarrier imb[3];
        for (int i = 0; i < 3; i++)
            imb[i] = (VkImageMemoryBarrier) {
                .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT,
                .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .image = tg[i].img, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
            };
        VK(vkCmdPipelineBarrier)(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                                 0, 0, NULL, 0, NULL, 3, imb);
        CHECK(VK(vkEndCommandBuffer)(cmd));
        VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd };
        CHECK(VK(vkQueueSubmit)(queue, 1, &si, fence));
        CHECK(VK(vkWaitForFences)(device, 1, &fence, VK_TRUE, UINT64_MAX));
        CHECK(VK(vkResetFences)(device, 1, &fence));
    }

    for (int m = ONE_PASS; m <= S_CHAIN; m++) {
        VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        CHECK(VK(vkResetCommandBuffer)(cmd, 0));
        CHECK(VK(vkBeginCommandBuffer)(cmd, &bi));
        VK(vkCmdResetQueryPool)(cmd, qpool, 0, 2);
        VK(vkCmdWriteTimestamp)(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, qpool, 0);

        int passes = m == ONE_PASS ? 1 : n;
        int draws = m == ONE_PASS ? n : 1;
        for (int p = 0; p < passes; p++) {
            if ((m == CHAIN || m == S_CHAIN) && p > 0) {
                VkMemoryBarrier mb = {
                    .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                    .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                    .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
                };
                VK(vkCmdPipelineBarrier)(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                                         1, &mb, 0, NULL, 0, NULL);
            }
            VkRenderPassBeginInfo rpb = {
                .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
                .renderPass = rp, .framebuffer = tg[p & 1].fb,
                .renderArea = { { 0, 0 }, { (uint32_t)w, (uint32_t)h } },
            };
            VK(vkCmdBeginRenderPass)(cmd, &rpb, VK_SUBPASS_CONTENTS_INLINE);
            if (m == S_INDEP || m == S_CHAIN) {
                VK(vkCmdBindPipeline)(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, spipe);
                VkDescriptorSet src = sets[m == S_INDEP ? 2 : ((p + 1) & 1)];
                VK(vkCmdBindDescriptorSets)(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, slayout, 0, 1, &src, 0, NULL);
            } else {
                VK(vkCmdBindPipeline)(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
            }
            for (int d = 0; d < draws; d++)
                VK(vkCmdDraw)(cmd, 3, 1, 0, 0);
            VK(vkCmdEndRenderPass)(cmd);
        }
        VK(vkCmdWriteTimestamp)(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, qpool, 1);
        CHECK(VK(vkEndCommandBuffer)(cmd));

        VkSubmitInfo si = {
            .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
            .commandBufferCount = 1, .pCommandBuffers = &cmd,
        };
        double *us = calloc(reps, sizeof(double));
        double warm = now_ms();
        int r = -1;
        while (r < reps) {
            CHECK(VK(vkQueueSubmit)(queue, 1, &si, fence));
            CHECK(VK(vkWaitForFences)(device, 1, &fence, VK_TRUE, UINT64_MAX));
            CHECK(VK(vkResetFences)(device, 1, &fence));
            if (r < 0) {
                if (now_ms() - warm >= 1500.0)
                    r = 0;
                continue;
            }
            uint64_t t[2];
            CHECK(VK(vkGetQueryPoolResults)(device, qpool, 0, 2, sizeof(t), t, sizeof(uint64_t),
                                            VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
            us[r++] = (double)((t[1] - t[0]) & ts_mask) * ts_period_ns / 1e3;
        }
        qsort(us, reps, sizeof(double), cmp_dbl);
        double med = us[reps / 2];
        int units = m == ONE_PASS ? draws : passes;
        printf("PASSES %-8s %5dx%-5d n=%-4d total_us=%9.1f  per_%s_us=%7.2f  (min %7.2f max %7.2f)  clock=%dMHz\n",
               mode_name[m], w, h, units, med, m == ONE_PASS ? "draw" : "pass",
               med / units, us[0] / units, us[reps - 1] / units, gpu_clock_mhz());
        free(us);
    }

    VK(vkDeviceWaitIdle)(device);
    VK(vkDestroyFence)(device, fence, NULL);
    VK(vkFreeCommandBuffers)(device, pool, 1, &cmd);
    VK(vkDestroyCommandPool)(device, pool, NULL);
    VK(vkDestroyQueryPool)(device, qpool, NULL);
    VK(vkDestroyPipeline)(device, pipe, NULL);
    VK(vkDestroyPipeline)(device, spipe, NULL);
    VK(vkDestroyPipelineLayout)(device, layout, NULL);
    VK(vkDestroyPipelineLayout)(device, slayout, NULL);
    VK(vkDestroyDescriptorPool)(device, dpool, NULL);
    VK(vkDestroyDescriptorSetLayout)(device, dsl, NULL);
    VK(vkDestroySampler)(device, sampler, NULL);
    VK(vkDestroyShaderModule)(device, sfs, NULL);
    VK(vkDestroyShaderModule)(device, fs, NULL);
    VK(vkDestroyShaderModule)(device, vs, NULL);
    for (int i = 0; i < 3; i++)
        free_target(&tg[i]);
    VK(vkDestroyRenderPass)(device, rp, NULL);
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 2) {
        fprintf(stderr, "usage: %s <path-to-vulkan-HAL.so>\n", argv[0]);
        return 1;
    }
    int n = env_int("PASS_N", 200);
    int reps = env_int("PASS_REPS", 30);
    const char *sizes = getenv("PASS_SIZES");
    if (!sizes || !*sizes)
        sizes = "16x16,80x45,320x180,640x360,1280x720";

    init_vulkan(argv[1]);
    printf("lib: %s  n=%d reps=%d  TU_DEBUG=%s\n", argv[1], n, reps,
           getenv("TU_DEBUG") ? getenv("TU_DEBUG") : "");

    char buf[256];
    snprintf(buf, sizeof(buf), "%s", sizes);
    for (char *tok = strtok(buf, ","); tok; tok = strtok(NULL, ",")) {
        int w = 0, h = 0;
        if (sscanf(tok, "%dx%d", &w, &h) != 2 || w <= 0 || h <= 0) {
            fprintf(stderr, "bad size '%s'\n", tok);
            return 1;
        }
        bench_size(w, h, n, reps);
    }
    printf("PASSES done\n");
    return 0;
}
