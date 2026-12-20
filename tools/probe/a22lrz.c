/*
 * Turnip A22 LRZ test for fragment shaders that write depth.
 *
 * Each scenario is one render pass (depth cleared to 1.0, colour to black)
 * whose first depth-writing draw uses a shader writing gl_FragDepth, so LRZ
 * must not trust that draw's interpolated depth. Later draws are normal and
 * use LRZ. The final colour is compared with the expected one per pixel.
 * Run with and without TU_LRZ_FS_FRESH=1, sysmem and TU_DEBUG=gmem.
 *
 * Env: LRZ_W / LRZ_H (default 1280x720), LRZ_REPS (default 20)
 * Usage: a22lrz <path-to-vulkan-HAL.so>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <dlfcn.h>

#include "android_hwvulkan.h"
#include "lrz_t_vert_spv.h"
#include "lrz_c_frag_spv.h"
#include "lrz_d_frag_spv.h"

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


struct pc { float color[4]; float z; float fz; };
enum { P_C_LESS, P_D_LESS, P_C_GREATER, P_COUNT };
struct draw { int pipe; float z, fz; float color[4]; };
struct scenario { const char *name; int n; struct draw d[5]; float expect[4]; };

#define RED { 1, 0, 0, 1 }
#define GREEN { 0, 1, 0, 1 }
#define BLUE { 0, 0, 1, 1 }
#define YELLOW { 1, 1, 0, 1 }
#define CYAN { 0, 1, 1, 1 }

static const struct scenario scenarios[] = {
    { "fs-depth farther, then nearer draws", 3,
      { { P_D_LESS, 0.2f, 0.8f, RED }, { P_C_LESS, 0.5f, 0, GREEN }, { P_C_LESS, 0.6f, 0, BLUE } }, GREEN },
    { "fs-depth nearer, then farther draw", 2,
      { { P_D_LESS, 0.9f, 0.3f, RED }, { P_C_LESS, 0.5f, 0, GREEN } }, RED },
    { "fs-depth, normal, fs-depth, normal", 4,
      { { P_D_LESS, 0.2f, 0.8f, RED }, { P_C_LESS, 0.5f, 0, GREEN },
        { P_D_LESS, 0.9f, 0.4f, YELLOW }, { P_C_LESS, 0.45f, 0, CYAN } }, YELLOW },
    { "fs-depth LESS, then GREATER, then LESS", 3,
      { { P_D_LESS, 0.2f, 0.8f, RED }, { P_C_GREATER, 0.9f, 0, GREEN }, { P_C_LESS, 0.85f, 0, BLUE } }, BLUE },
    { "normal, fs-depth farther, nearer draw", 3,
      { { P_C_LESS, 0.7f, 0, GREEN }, { P_D_LESS, 0.1f, 0.65f, RED }, { P_C_LESS, 0.66f, 0, BLUE } }, RED },
};

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 2) {
        fprintf(stderr, "usage: %s <path-to-vulkan-HAL.so>\n", argv[0]);
        return 1;
    }
    int w = env_int("LRZ_W", 1280), h = env_int("LRZ_H", 720), reps = env_int("LRZ_REPS", 20);
    init_vulkan(argv[1]);
    printf("lib: %s  %dx%d  TU_DEBUG=%s  TU_LRZ_FS_FRESH=%s\n", argv[1], w, h,
           getenv("TU_DEBUG") ? getenv("TU_DEBUG") : "",
           getenv("TU_LRZ_FS_FRESH") ? getenv("TU_LRZ_FS_FRESH") : "");

    VkFormat dfmt = VK_FORMAT_D24_UNORM_S8_UINT;
    VkFormatProperties fp;
    VK(vkGetPhysicalDeviceFormatProperties)(phys, dfmt, &fp);
    if (!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT))
        dfmt = VK_FORMAT_D32_SFLOAT;

    VkImage img[2];
    VkDeviceMemory mem[2];
    VkImageView view[2];
    VkFormat fmts[2] = { VK_FORMAT_R8G8B8A8_UNORM, dfmt };
    for (int i = 0; i < 2; i++) {
        VkImageCreateInfo ici = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
            .format = fmts[i], .extent = { (uint32_t)w, (uint32_t)h, 1 }, .mipLevels = 1,
            .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = i ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                       : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        };
        CHECK(VK(vkCreateImage)(device, &ici, NULL, &img[i]));
        VkMemoryRequirements req;
        VK(vkGetImageMemoryRequirements)(device, img[i], &req);
        VkMemoryAllocateInfo mai = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
            .memoryTypeIndex = find_memory(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT),
        };
        CHECK(VK(vkAllocateMemory)(device, &mai, NULL, &mem[i]));
        CHECK(VK(vkBindImageMemory)(device, img[i], mem[i], 0));
        VkImageViewCreateInfo ivci = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img[i],
            .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmts[i],
            .subresourceRange = { i ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
        };
        CHECK(VK(vkCreateImageView)(device, &ivci, NULL, &view[i]));
    }

    VkAttachmentDescription att[2] = {
        { .format = fmts[0], .samples = VK_SAMPLE_COUNT_1_BIT,
          .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
          .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
          .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL },
        { .format = fmts[1], .samples = VK_SAMPLE_COUNT_1_BIT,
          .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
          .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
          .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
          .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL },
    };
    VkAttachmentReference cref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkAttachmentReference dref = { 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sub = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1, .pColorAttachments = &cref, .pDepthStencilAttachment = &dref,
    };
    VkSubpassDependency dep = {
        .srcSubpass = VK_SUBPASS_EXTERNAL, .dstSubpass = 0,
        .srcStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
        .srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
    };
    VkRenderPassCreateInfo rpci = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 2, .pAttachments = att,
        .subpassCount = 1, .pSubpasses = &sub, .dependencyCount = 1, .pDependencies = &dep,
    };
    VkRenderPass rp;
    CHECK(VK(vkCreateRenderPass)(device, &rpci, NULL, &rp));
    VkFramebufferCreateInfo fbci = {
        .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp,
        .attachmentCount = 2, .pAttachments = view, .width = w, .height = h, .layers = 1,
    };
    VkFramebuffer fb;
    CHECK(VK(vkCreateFramebuffer)(device, &fbci, NULL, &fb));

    VkPushConstantRange pcr = { VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(struct pc) };
    VkPipelineLayoutCreateInfo plci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr,
    };
    VkPipelineLayout layout;
    CHECK(VK(vkCreatePipelineLayout)(device, &plci, NULL, &layout));
    VkShaderModule vs = shader(lrz_t_vert_spv, sizeof(lrz_t_vert_spv));
    VkShaderModule fsc = shader(lrz_c_frag_spv, sizeof(lrz_c_frag_spv));
    VkShaderModule fsd = shader(lrz_d_frag_spv, sizeof(lrz_d_frag_spv));
    VkPipeline pipes[P_COUNT];
    for (int p = 0; p < P_COUNT; p++) {
        VkPipelineShaderStageCreateInfo stages[2] = {
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
            { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
              .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = p == P_D_LESS ? fsd : fsc, .pName = "main" },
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
        VkPipelineDepthStencilStateCreateInfo ds = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
            .depthTestEnable = VK_TRUE, .depthWriteEnable = VK_TRUE,
            .depthCompareOp = p == P_C_GREATER ? VK_COMPARE_OP_GREATER : VK_COMPARE_OP_LESS,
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
            .pMultisampleState = &ms, .pDepthStencilState = &ds, .pColorBlendState = &cb,
            .layout = layout, .renderPass = rp,
        };
        CHECK(VK(vkCreateGraphicsPipelines)(device, VK_NULL_HANDLE, 1, &gpci, NULL, &pipes[p]));
    }

    VkCommandPoolCreateInfo cpci = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = qfamily,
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
    struct buffer out;
    make_buffer(&out, (VkDeviceSize)w * h * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);

    int total_bad = 0;
    for (size_t s = 0; s < sizeof(scenarios) / sizeof(scenarios[0]); s++) {
        const struct scenario *sc = &scenarios[s];
        long bad = 0;
        for (int r = 0; r < reps; r++) {
            VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
            CHECK(VK(vkResetCommandBuffer)(cmd, 0));
            CHECK(VK(vkBeginCommandBuffer)(cmd, &bi));
            VkClearValue cv[2] = { { .color = { .float32 = { 0, 0, 0, 1 } } },
                                   { .depthStencil = { 1.0f, 0 } } };
            VkRenderPassBeginInfo rpb = {
                .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fb,
                .renderArea = { { 0, 0 }, { (uint32_t)w, (uint32_t)h } }, .clearValueCount = 2, .pClearValues = cv,
            };
            VK(vkCmdBeginRenderPass)(cmd, &rpb, VK_SUBPASS_CONTENTS_INLINE);
            for (int d = 0; d < sc->n; d++) {
                struct pc pc = { { sc->d[d].color[0], sc->d[d].color[1], sc->d[d].color[2], sc->d[d].color[3] },
                                 sc->d[d].z, sc->d[d].fz };
                VK(vkCmdBindPipeline)(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipes[sc->d[d].pipe]);
                VK(vkCmdPushConstants)(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                                       0, sizeof(pc), &pc);
                for (int k = 0; k < 4; k++)
                    VK(vkCmdDraw)(cmd, 3, 1, 0, 0);
            }
            VK(vkCmdEndRenderPass)(cmd);
            VkBufferImageCopy region = {
                .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
                .imageExtent = { (uint32_t)w, (uint32_t)h, 1 },
            };
            VK(vkCmdCopyImageToBuffer)(cmd, img[0], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, out.buf, 1, &region);
            VkMemoryBarrier mb = {
                .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT,
            };
            VK(vkCmdPipelineBarrier)(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                                     0, 1, &mb, 0, NULL, 0, NULL);
            CHECK(VK(vkEndCommandBuffer)(cmd));
            VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd };
            CHECK(VK(vkQueueSubmit)(queue, 1, &si, fence));
            CHECK(VK(vkWaitForFences)(device, 1, &fence, VK_TRUE, UINT64_MAX));
            CHECK(VK(vkResetFences)(device, 1, &fence));
            const uint8_t *px = out.map;
            uint8_t e[4];
            for (int c = 0; c < 4; c++)
                e[c] = (uint8_t)(sc->expect[c] * 255.0f + 0.5f);
            for (long i = 0; i < (long)w * h; i++)
                if (memcmp(px + i * 4, e, 4)) {
                    if (!bad)
                        printf("    first bad pixel %ld: %u,%u,%u,%u\n", i, px[i * 4], px[i * 4 + 1],
                               px[i * 4 + 2], px[i * 4 + 3]);
                    bad++;
                }
        }
        printf("LRZ %-42s bad pixels %ld (%d reps)  %s\n", sc->name, bad, reps, bad ? "FAIL" : "ok");
        total_bad += bad != 0;
    }
    printf("LRZ done: %d scenario(s) failed\n", total_bad);
    return total_bad ? 2 : 0;
}
