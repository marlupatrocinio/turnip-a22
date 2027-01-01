/*
 * a22cache - pipeline creation time over many distinct shaders.
 *
 * Creates N compute pipelines that differ only by a specialization constant,
 * so each one is a separate compile and a separate disk-cache entry. Run it in
 * two processes with the same cache directory to measure Mesa's disk cache.
 *
 *   ./a22cache <libvulkan.so>
 *
 * Env: PIPES (default 200), CPU_CORE (default 7), ABRUPT_EXIT (1 = exit without
 * destroying the instance, like a killed app).
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <time.h>
#include <sched.h>
#include <dlfcn.h>

#define VK_NO_PROTOTYPES
#include "android_hwvulkan.h"
#include <vulkan/vulkan.h>

#include "cache_comp_spv.h"

#define CHECK(x) do { VkResult _r = (x); if (_r != VK_SUCCESS) { \
    printf("FAILED %s -> %d (line %d)\n", #x, _r, __LINE__); exit(1); } } while (0)

static double now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

static int cmp_d(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

static int env_int(const char *name, int def)
{
    const char *s = getenv(name);
    return s && *s ? atoi(s) : def;
}

int main(int argc, char **argv)
{
    int n = env_int("PIPES", 200);
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(env_int("CPU_CORE", 7), &set);
    if (sched_setaffinity(0, sizeof(set), &set))
        printf("warning: not pinned\n");

    void *h = dlopen(argc > 1 ? argv[1] : "libvulkan_freedreno.so", RTLD_NOW | RTLD_LOCAL);
    if (!h) { printf("dlopen failed: %s\n", dlerror()); return 1; }
    hwvulkan_module_t *mod = (hwvulkan_module_t *)dlsym(h, "HMI");
    struct hw_device_t *hw = NULL;
    if (!mod || mod->common.methods->open(&mod->common, HWVULKAN_DEVICE_0, &hw) || !hw) {
        printf("HAL open failed\n");
        return 1;
    }
    hwvulkan_device_t *vdev = (hwvulkan_device_t *)hw;
    VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
                              .pApplicationName = "a22cache", .apiVersion = VK_API_VERSION_1_1 };
    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
                                 .pApplicationInfo = &app };
    VkInstance inst;
    CHECK(vdev->CreateInstance(&ici, NULL, &inst));
#define LOAD(f) PFN_##f f = (PFN_##f)vdev->GetInstanceProcAddr(inst, #f); \
    if (!f) { printf("missing %s\n", #f); return 1; }
    LOAD(vkEnumeratePhysicalDevices) LOAD(vkCreateDevice)
    LOAD(vkCreateShaderModule) LOAD(vkCreateDescriptorSetLayout)
    LOAD(vkCreatePipelineLayout) LOAD(vkCreateComputePipelines)
    LOAD(vkDestroyPipeline) LOAD(vkDestroyDevice) LOAD(vkDestroyInstance)

    VkPhysicalDevice phys;
    uint32_t one = 1;
    vkEnumeratePhysicalDevices(inst, &one, &phys);
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
                                    .queueCount = 1, .pQueuePriorities = &prio };
    VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
                               .queueCreateInfoCount = 1, .pQueueCreateInfos = &qci };
    VkDevice dev;
    CHECK(vkCreateDevice(phys, &dci, NULL, &dev));

    VkDescriptorSetLayoutBinding bind = { .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT };
    VkDescriptorSetLayoutCreateInfo dl = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 1, .pBindings = &bind };
    VkDescriptorSetLayout dsl;
    CHECK(vkCreateDescriptorSetLayout(dev, &dl, NULL, &dsl));
    VkPipelineLayoutCreateInfo pl = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                      .setLayoutCount = 1, .pSetLayouts = &dsl };
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(dev, &pl, NULL, &layout));
    VkShaderModuleCreateInfo sm = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                    .codeSize = sizeof(cache_comp_spv), .pCode = cache_comp_spv };
    VkShaderModule mod_vk;
    CHECK(vkCreateShaderModule(dev, &sm, NULL, &mod_vk));

    double *t = calloc(n, sizeof(double)), total = 0;
    for (int i = 0; i < n; i++) {
        int32_t seed = i + 1;
        VkSpecializationMapEntry e = { .size = sizeof(seed) };
        VkSpecializationInfo si = { .mapEntryCount = 1, .pMapEntries = &e,
                                    .dataSize = sizeof(seed), .pData = &seed };
        VkComputePipelineCreateInfo ci = {
            .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
            .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                       .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = mod_vk,
                       .pName = "main", .pSpecializationInfo = &si },
            .layout = layout };
        VkPipeline p;
        double t0 = now_ms();
        CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, &p));
        t[i] = now_ms() - t0;
        total += t[i];
        vkDestroyPipeline(dev, p, NULL);
    }
    qsort(t, n, sizeof(double), cmp_d);
    printf("pipelines %d  total %.1f ms  median %.3f  p95 %.3f  max %.3f ms\n",
           n, total, t[n / 2], t[n * 95 / 100], t[n - 1]);
    vkDestroyDevice(dev, NULL);
    if (!env_int("ABRUPT_EXIT", 0))
        vkDestroyInstance(inst, NULL);
    return 0;
}
