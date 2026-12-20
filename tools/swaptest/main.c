/*
 * Swapchain storage-image test for Turnip on Android.
 *
 * A NativeActivity that loads a Turnip HAL bundled in the APK
 * (libtu_test.so), drives an ANativeWindow by hand through
 * VK_ANDROID_native_buffer, and writes every frame with a compute shader
 * (swapchain usage STORAGE | TRANSFER_SRC), so the gralloc usage comes from
 * the driver's vkGetSwapchainGrallocUsage2ANDROID. Activity is landscape and
 * buffers are not pre-rotated: the display has to rotate them.
 *
 * At frame VERIFY_FRAME the image is also copied to a host buffer and
 * compared with the expected pattern. GPU time of the compute pass is logged
 * every 120 frames. Log tag: swaptest.
 */
#include <android/log.h>
#include <sys/system_properties.h>
#include <android/native_activity.h>
#include <android/native_window.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define VK_USE_PLATFORM_ANDROID_KHR
#include <vulkan/vulkan.h>
#include <vulkan/vk_android_native_buffer.h>
#include <system/window.h>

#include <hardware/hwvulkan.h>
#include "swap_comp_spv.h"

#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "swaptest", __VA_ARGS__)
#define CHECK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { LOG("%s failed: %d (line %d)", #x, r_, __LINE__); return; } } while (0)

#define MAX_BUFS 8
#define VERIFY_FRAME 120

typedef int (*PFN_dequeue)(ANativeWindow *, struct ANativeWindowBuffer **, int *);
typedef int (*PFN_queue)(ANativeWindow *, struct ANativeWindowBuffer *, int);
typedef int (*PFN_setusage)(ANativeWindow *, uint64_t);
typedef int (*PFN_setcount)(ANativeWindow *, size_t);
typedef int (*PFN_setinterval)(ANativeWindow *, int);

static pthread_t thread;
static atomic_bool stop;
static ANativeWindow *window;

struct slot {
    struct ANativeWindowBuffer *buf;
    VkImage image;
    VkImageView view;
    VkDescriptorSet set;
};

struct fmt_case {
    const char *name;
    VkFormat vk;
    int hal;
    int bpp;
};

static const struct fmt_case fmts[] = {
    { "RGBA8", VK_FORMAT_R8G8B8A8_UNORM, 1, 4 },
    { "BGRA8", VK_FORMAT_B8G8R8A8_UNORM, 5, 4 },
    { "A2B10G10R10", VK_FORMAT_A2B10G10R10_UNORM_PACK32, 43, 4 },
    { "RGBA16F", VK_FORMAT_R16G16B16A16_SFLOAT, 22, 8 },
    { "RGB565", VK_FORMAT_R5G6B5_UNORM_PACK16, 4, 2 },
};

static uint32_t expected(int x, int y, int w, uint32_t frame)
{
    uint32_t r = ((x >> 5) ^ (y >> 5)) & 1, g = (x >> 4) & 1, b = (y >> 4) & 1;
    if (x < 96 && y < 96) { r = 1; g = 0; b = 0; }
    int bar = (int)((frame * 8u) % (uint32_t)w);
    if (abs(x - bar) < 8) { r = g = b = 1; }
    return r | (g << 1) | (b << 2);
}

static int decode(const struct fmt_case *f, const uint8_t *px, uint32_t *out)
{
    uint32_t r, g, b, a, rm, gm, bm, am;
    switch (f->vk) {
    case VK_FORMAT_R8G8B8A8_UNORM:
        r = px[0]; g = px[1]; b = px[2]; a = px[3]; rm = gm = bm = am = 255; break;
    case VK_FORMAT_B8G8R8A8_UNORM:
        b = px[0]; g = px[1]; r = px[2]; a = px[3]; rm = gm = bm = am = 255; break;
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32: {
        uint32_t v; memcpy(&v, px, 4);
        r = v & 1023; g = (v >> 10) & 1023; b = (v >> 20) & 1023; a = v >> 30;
        rm = gm = bm = 1023; am = 3; break;
    }
    case VK_FORMAT_R16G16B16A16_SFLOAT: {
        uint16_t v[4]; memcpy(v, px, 8);
        r = v[0]; g = v[1]; b = v[2]; a = v[3]; rm = gm = bm = am = 0x3c00; break;
    }
    case VK_FORMAT_R5G6B5_UNORM_PACK16: {
        uint16_t v; memcpy(&v, px, 2);
        r = v >> 11; g = (v >> 5) & 63; b = v & 31; rm = 31; gm = 63; bm = 31; a = am = 1; break;
    }
    default:
        return 0;
    }
    if ((r && r != rm) || (g && g != gm) || (b && b != bm) || a != am)
        return 0;
    *out = (r ? 1 : 0) | (g ? 2 : 0) | (b ? 4 : 0);
    return 1;
}

static void run(ANativeWindow *win)
{
    void *nw = dlopen("libnativewindow.so", RTLD_NOW);
    PFN_dequeue dequeue = (PFN_dequeue)dlsym(nw, "ANativeWindow_dequeueBuffer");
    PFN_queue queue_buf = (PFN_queue)dlsym(nw, "ANativeWindow_queueBuffer");
    PFN_setusage set_usage = (PFN_setusage)dlsym(nw, "ANativeWindow_setUsage");
    PFN_setcount set_count = (PFN_setcount)dlsym(nw, "ANativeWindow_setBufferCount");
    PFN_setinterval set_interval = (PFN_setinterval)dlsym(nw, "ANativeWindow_setSwapInterval");
    if (!dequeue || !queue_buf || !set_usage || !set_count || !set_interval) {
        LOG("missing ANativeWindow symbols");
        return;
    }

    void *h = dlopen("libtu_test.so", RTLD_NOW | RTLD_LOCAL);
    if (!h) { LOG("dlopen driver: %s", dlerror()); return; }
    hwvulkan_module_t *mod = (hwvulkan_module_t *)dlsym(h, "HMI");
    struct hw_device_t *hwdev = NULL;
    if (!mod || mod->common.methods->open(&mod->common, HWVULKAN_DEVICE_0, &hwdev)) {
        LOG("HAL open failed");
        return;
    }
    hwvulkan_device_t *vdev = (hwvulkan_device_t *)hwdev;
    PFN_vkGetInstanceProcAddr gipa = vdev->GetInstanceProcAddr;

    VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
                              .pApplicationName = "swaptest", .apiVersion = VK_API_VERSION_1_1 };
    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
    VkInstance inst;
    CHECK(vdev->CreateInstance(&ici, NULL, &inst));
#define IFN(n) PFN_##n n = (PFN_##n)gipa(inst, #n)
    IFN(vkEnumeratePhysicalDevices); IFN(vkCreateDevice); IFN(vkGetDeviceProcAddr);
    IFN(vkGetPhysicalDeviceProperties); IFN(vkGetPhysicalDeviceMemoryProperties);
    IFN(vkGetPhysicalDeviceFormatProperties);
    uint32_t n = 1;
    VkPhysicalDevice pd;
    vkEnumeratePhysicalDevices(inst, &n, &pd);
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(pd, &props);
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    LOG("device %s", props.deviceName);

    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
                                    .queueFamilyIndex = 0, .queueCount = 1, .pQueuePriorities = &prio };
    const char *exts[] = { "VK_ANDROID_native_buffer" };
    VkPhysicalDeviceFeatures feats = { .shaderStorageImageWriteWithoutFormat = VK_TRUE };
    VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pEnabledFeatures = &feats,
                               .queueCreateInfoCount = 1,
                               .pQueueCreateInfos = &qci, .enabledExtensionCount = 1, .ppEnabledExtensionNames = exts };
    VkDevice dev;
    CHECK(vkCreateDevice(pd, &dci, NULL, &dev));
#define DFN(n) PFN_##n n = (PFN_##n)vkGetDeviceProcAddr(dev, #n)
    DFN(vkGetDeviceQueue); DFN(vkCreateImage); DFN(vkCreateImageView); DFN(vkCreateShaderModule);
    DFN(vkCreateDescriptorSetLayout); DFN(vkCreatePipelineLayout); DFN(vkCreateComputePipelines);
    DFN(vkCreateDescriptorPool); DFN(vkAllocateDescriptorSets); DFN(vkUpdateDescriptorSets);
    DFN(vkCreateCommandPool); DFN(vkAllocateCommandBuffers); DFN(vkBeginCommandBuffer);
    DFN(vkEndCommandBuffer); DFN(vkCmdPipelineBarrier); DFN(vkCmdBindPipeline);
    DFN(vkCmdBindDescriptorSets); DFN(vkCmdPushConstants); DFN(vkCmdDispatch);
    DFN(vkCmdCopyImageToBuffer); DFN(vkCmdClearColorImage); DFN(vkQueueSubmit); DFN(vkCreateFence); DFN(vkWaitForFences);
    DFN(vkResetFences); DFN(vkResetCommandBuffer); DFN(vkCreateQueryPool); DFN(vkCmdResetQueryPool);
    DFN(vkCmdWriteTimestamp); DFN(vkGetQueryPoolResults); DFN(vkCreateBuffer);
    DFN(vkGetBufferMemoryRequirements); DFN(vkAllocateMemory); DFN(vkBindBufferMemory); DFN(vkMapMemory);
    DFN(vkGetSwapchainGrallocUsage2ANDROID); DFN(vkAcquireImageANDROID); DFN(vkQueueSignalReleaseImageANDROID);
    if (!vkGetSwapchainGrallocUsage2ANDROID || !vkAcquireImageANDROID || !vkQueueSignalReleaseImageANDROID) {
        LOG("VK_ANDROID_native_buffer entrypoints missing");
        return;
    }
    VkQueue q;
    vkGetDeviceQueue(dev, 0, 0, &q);

    char prop[PROP_VALUE_MAX] = "";
    __system_property_get("debug.swaptest.format", prop);
    unsigned fi = (unsigned)atoi(prop);
    if (fi >= sizeof(fmts) / sizeof(fmts[0]))
        fi = 0;
    const struct fmt_case *fc = &fmts[fi];
    prop[0] = 0;
    __system_property_get("debug.swaptest.mode", prop);
    const bool clear_mode = atoi(prop) == 1;
    const VkFormat fmt = fc->vk;
    VkFormatProperties fprops;
    vkGetPhysicalDeviceFormatProperties(pd, fmt, &fprops);
    LOG("format %s: storage %s, mode %s", fc->name,
        (fprops.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) ? "yes" : "NO",
        clear_mode ? "clear" : "compute");
    if (!clear_mode && !(fprops.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT))
        return;
    const VkImageUsageFlags usage = clear_mode
        ? (VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT)
        : (VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    uint64_t cons = 0, prod = 0;
    CHECK(vkGetSwapchainGrallocUsage2ANDROID(dev, fmt, usage, 0, &cons, &prod));
    uint64_t gr_usage = cons | prod;
    int crc = native_window_api_connect(win, NATIVE_WINDOW_API_EGL);
    LOG("api_connect -> %d", crc);
    int w = ANativeWindow_getWidth(win), hgt = ANativeWindow_getHeight(win);
    int grc = ANativeWindow_setBuffersGeometry(win, w, hgt, fc->hal);
    LOG("setBuffersGeometry(hal %d) -> %d", fc->hal, grc);
    set_usage(win, gr_usage);
    set_count(win, 3);
    set_interval(win, 1);
    LOG("window %dx%d gralloc usage consumer=0x%llx producer=0x%llx ubwc_bit=%d", w, hgt,
        (unsigned long long)cons, (unsigned long long)prod, !!(gr_usage & 0x10000000));

    VkShaderModuleCreateInfo smci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                      .codeSize = sizeof(swap_comp_spv), .pCode = swap_comp_spv };
    VkShaderModule sm;
    CHECK(vkCreateShaderModule(dev, &smci, NULL, &sm));
    VkDescriptorSetLayoutBinding b = { 0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL };
    VkDescriptorSetLayoutCreateInfo dslci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                              .bindingCount = 1, .pBindings = &b };
    VkDescriptorSetLayout dsl;
    CHECK(vkCreateDescriptorSetLayout(dev, &dslci, NULL, &dsl));
    VkPushConstantRange pcr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, 4 };
    VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                        .setLayoutCount = 1, .pSetLayouts = &dsl,
                                        .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr };
    VkPipelineLayout pl;
    CHECK(vkCreatePipelineLayout(dev, &plci, NULL, &pl));
    VkComputePipelineCreateInfo cpci = { .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                   .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = sm, .pName = "main" },
        .layout = pl };
    VkPipeline pipe;
    CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cpci, NULL, &pipe));
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, MAX_BUFS };
    VkDescriptorPoolCreateInfo dpci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                                        .maxSets = MAX_BUFS, .poolSizeCount = 1, .pPoolSizes = &ps };
    VkDescriptorPool dp;
    CHECK(vkCreateDescriptorPool(dev, &dpci, NULL, &dp));
    VkCommandPoolCreateInfo cpi = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                    .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT };
    VkCommandPool cp;
    CHECK(vkCreateCommandPool(dev, &cpi, NULL, &cp));
    VkCommandBufferAllocateInfo cbai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                         .commandPool = cp, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                         .commandBufferCount = 1 };
    VkCommandBuffer cb;
    CHECK(vkAllocateCommandBuffers(dev, &cbai, &cb));
    VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    VkFence fence, acq_fence;
    CHECK(vkCreateFence(dev, &fci, NULL, &fence));
    CHECK(vkCreateFence(dev, &fci, NULL, &acq_fence));
    VkQueryPoolCreateInfo qpci = { .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
                                   .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = 2 };
    VkQueryPool qp;
    CHECK(vkCreateQueryPool(dev, &qpci, NULL, &qp));

    VkDeviceSize rb_size = (VkDeviceSize)w * hgt * fc->bpp;
    VkBufferCreateInfo bci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = rb_size,
                               .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT };
    VkBuffer rb;
    CHECK(vkCreateBuffer(dev, &bci, NULL, &rb));
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(dev, rb, &mr);
    uint32_t mt = 0;
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) {
        VkMemoryPropertyFlags f = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        if ((mr.memoryTypeBits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & f) == f) { mt = i; break; }
    }
    VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                                 .allocationSize = mr.size, .memoryTypeIndex = mt };
    VkDeviceMemory rbm;
    CHECK(vkAllocateMemory(dev, &mai, NULL, &rbm));
    CHECK(vkBindBufferMemory(dev, rb, rbm, 0));
    uint32_t *rbp;
    CHECK(vkMapMemory(dev, rbm, 0, rb_size, 0, (void **)&rbp));

    struct slot slots[MAX_BUFS];
    memset(slots, 0, sizeof(slots));
    int nslots = 0;
    double gpu_ms_sum = 0;
    uint32_t frame = 0;

    while (!atomic_load(&stop)) {
        struct ANativeWindowBuffer *buf;
        int in_fd = -1;
        int drc = dequeue(win, &buf, &in_fd);
        if (drc) { LOG("dequeue failed: %d", drc); break; }
        struct slot *s = NULL;
        for (int i = 0; i < nslots; i++)
            if (slots[i].buf == buf) s = &slots[i];
        if (!s) {
            if (nslots == MAX_BUFS) { LOG("too many buffers"); break; }
            s = &slots[nslots++];
            s->buf = buf;
            VkNativeBufferANDROID anb = { .sType = VK_STRUCTURE_TYPE_NATIVE_BUFFER_ANDROID,
                                          .handle = buf->handle, .stride = buf->stride,
                                          .format = buf->format, .usage = (int)gr_usage,
                                          .usage2 = { cons, prod }, .usage3 = gr_usage };
            VkImageCreateInfo imci = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .pNext = &anb,
                                       .imageType = VK_IMAGE_TYPE_2D, .format = fmt,
                                       .extent = { (uint32_t)w, (uint32_t)hgt, 1 }, .mipLevels = 1,
                                       .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
                                       .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage,
                                       .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
            CHECK(vkCreateImage(dev, &imci, NULL, &s->image));
            VkImageViewCreateInfo ivci = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                                           .image = s->image, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmt,
                                           .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
            CHECK(vkCreateImageView(dev, &ivci, NULL, &s->view));
            if (!clear_mode) {
            VkDescriptorSetAllocateInfo dsai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                                 .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dsl };
            CHECK(vkAllocateDescriptorSets(dev, &dsai, &s->set));
            VkDescriptorImageInfo dii = { VK_NULL_HANDLE, s->view, VK_IMAGE_LAYOUT_GENERAL };
            VkWriteDescriptorSet wds = { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = s->set,
                                         .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                                         .pImageInfo = &dii };
            vkUpdateDescriptorSets(dev, 1, &wds, 0, NULL);
            }
            LOG("buffer %d: %dx%d stride %d format %d", nslots - 1, buf->width, buf->height,
                buf->stride, buf->format);
        }

        CHECK(vkAcquireImageANDROID(dev, s->image, in_fd, VK_NULL_HANDLE, acq_fence));
        vkWaitForFences(dev, 1, &acq_fence, VK_TRUE, UINT64_MAX);
        vkResetFences(dev, 1, &acq_fence);

        bool verify = frame == VERIFY_FRAME && !clear_mode;
        VkCommandBufferBeginInfo cbbi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                          .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
        vkResetCommandBuffer(cb, 0);
        vkBeginCommandBuffer(cb, &cbbi);
        vkCmdResetQueryPool(cb, qp, 0, 2);
        VkImageMemoryBarrier imb = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                                     .dstAccessMask = clear_mode ? VK_ACCESS_TRANSFER_WRITE_BIT
                                                                 : VK_ACCESS_SHADER_WRITE_BIT,
                                     .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                                     .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                     .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = s->image,
                                     .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                             clear_mode ? VK_PIPELINE_STAGE_TRANSFER_BIT : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             0, 0, NULL, 0, NULL, 1, &imb);
        vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, qp, 0);
        if (clear_mode) {
            VkClearColorValue cc = { .float32 = { (frame & 64) ? 1.0f : 0.0f, (frame & 128) ? 1.0f : 0.0f,
                                                  (frame & 32) ? 1.0f : 0.0f, 1.0f } };
            VkImageSubresourceRange rng = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            vkCmdClearColorImage(cb, s->image, VK_IMAGE_LAYOUT_GENERAL, &cc, 1, &rng);
        } else {
            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &s->set, 0, NULL);
            vkCmdPushConstants(cb, pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &frame);
            vkCmdDispatch(cb, (w + 7) / 8, (hgt + 7) / 8, 1);
        }
        vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, qp, 1);
        imb.srcAccessMask = clear_mode ? VK_ACCESS_TRANSFER_WRITE_BIT : VK_ACCESS_SHADER_WRITE_BIT;
        imb.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
        if (verify) {
            imb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            imb.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                 0, 0, NULL, 0, NULL, 1, &imb);
            VkBufferImageCopy bic = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
                                      .imageExtent = { (uint32_t)w, (uint32_t)hgt, 1 } };
            vkCmdCopyImageToBuffer(cb, s->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb, 1, &bic);
            imb.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            imb.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        }
        imb.dstAccessMask = 0;
        imb.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                             0, 0, NULL, 0, NULL, 1, &imb);
        vkEndCommandBuffer(cb);
        VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
        CHECK(vkQueueSubmit(q, 1, &si, fence));
        int out_fd = -1;
        CHECK(vkQueueSignalReleaseImageANDROID(q, 0, NULL, s->image, &out_fd));
        if (queue_buf(win, buf, out_fd)) { LOG("queue failed"); break; }
        vkWaitForFences(dev, 1, &fence, VK_TRUE, UINT64_MAX);
        vkResetFences(dev, 1, &fence);

        uint64_t ts[2];
        if (vkGetQueryPoolResults(dev, qp, 0, 2, sizeof(ts), ts, 8, VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
            gpu_ms_sum += (double)(ts[1] - ts[0]) * props.limits.timestampPeriod / 1e6;
        if (verify) {
            uint64_t bad = 0;
            int fx = -1, fy = -1;
            const uint8_t *bytes = (const uint8_t *)rbp;
            for (int y = 0; y < hgt; y++)
                for (int x = 0; x < w; x++) {
                    uint32_t got;
                    if (!decode(fc, bytes + ((size_t)y * w + x) * fc->bpp, &got) ||
                        got != expected(x, y, w, frame)) {
                        if (!bad) { fx = x; fy = y; }
                        bad++;
                    }
                }
            LOG("verify %s frame %u: %llu bad pixels (first at %d,%d)", fc->name, frame,
                (unsigned long long)bad, fx, fy);
        }
        frame++;
        if (frame % 120 == 0) {
            LOG("frames %u, compute write %.3f ms avg", frame, gpu_ms_sum / 120);
            gpu_ms_sum = 0;
        }
    }
    native_window_api_disconnect(win, NATIVE_WINDOW_API_EGL);
    LOG("render loop end after %u frames", frame);
}

static void *thread_main(void *arg)
{
    run((ANativeWindow *)arg);
    return NULL;
}

static void on_window_created(ANativeActivity *a, ANativeWindow *win)
{
    (void)a;
    LOG("window created %p", (void *)win);
    window = win;
    atomic_store(&stop, false);
    pthread_create(&thread, NULL, thread_main, win);
}

static void on_window_destroyed(ANativeActivity *a, ANativeWindow *win)
{
    (void)a;
    LOG("window destroyed %p", (void *)win);
    atomic_store(&stop, true);
    pthread_join(thread, NULL);
    window = NULL;
}

__attribute__((visibility("default")))
void ANativeActivity_onCreate(ANativeActivity *a, void *saved, size_t size)
{
    (void)saved; (void)size;
    a->callbacks->onNativeWindowCreated = on_window_created;
    a->callbacks->onNativeWindowDestroyed = on_window_destroyed;
}
