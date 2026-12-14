/*
 * Register-write capture for KGSL Vulkan drivers (LD_PRELOAD).
 *
 * Wraps ioctl() and mmap() in the process, tracks the driver's mapped GPU
 * buffers, and at every IOCTL_KGSL_GPU_COMMAND / IOCTL_KGSL_SUBMIT_COMMANDS
 * walks the submitted PM4 command streams: type-4 register writes,
 * CP_CONTEXT_REG_BUNCH / CP_NON_CONTEXT_REG_BUNCH, CP_REG_WRITE, nested
 * CP_INDIRECT_BUFFER(_CHAIN) and CP_SET_DRAW_STATE groups. Unique
 * (register, value, context) triples with counts are written at exit.
 *
 * Works the same on Turnip and on the Qualcomm driver, so the two can be
 * compared register by register for the same workload.
 *
 * Env: CAP_OUT (default /data/local/tmp/cap.txt)
 * Usage: LD_PRELOAD=./liba22cap.so ./a22passes <HAL.so>
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <pthread.h>

#include "msm_kgsl.h"

#define MAX_REGIONS 8192
#define HASH_SIZE (1 << 16)

struct region { uint64_t gpu; uint8_t *cpu; uint64_t len; };
static struct region regions[MAX_REGIONS];
static int nregions;

struct entry { uint32_t reg, val; uint8_t ctx; uint32_t count; struct entry *next; };
static struct entry *table[HASH_SIZE];
static unsigned long submits, unknown_ioctls, untranslated;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static int (*real_ioctl)(int, int, ...);
static void *(*real_mmap)(void *, size_t, int, int, int, off_t);

enum { CTX_IB = 0, CTX_DS_ALL = 1, CTX_DS_SYSMEM = 2, CTX_DS_GMEM = 3, CTX_DS_BIN = 4 };
static const char *ctx_name[] = { "ib", "ds", "ds_sysmem", "ds_gmem", "ds_bin" };

static void init(void)
{
    if (!real_ioctl) {
        real_ioctl = dlsym(RTLD_NEXT, "ioctl");
        real_mmap = dlsym(RTLD_NEXT, "mmap");
    }
}

static void record(uint32_t reg, uint32_t val, int ctx)
{
    uint32_t h = (reg * 2654435761u ^ val * 40503u ^ ctx) & (HASH_SIZE - 1);
    for (struct entry *e = table[h]; e; e = e->next)
        if (e->reg == reg && e->val == val && e->ctx == ctx) { e->count++; return; }
    struct entry *e = calloc(1, sizeof(*e));
    e->reg = reg; e->val = val; e->ctx = ctx; e->count = 1; e->next = table[h];
    table[h] = e;
}

static uint32_t *translate(uint64_t gpu, uint64_t bytes)
{
    for (int i = nregions - 1; i >= 0; i--) {
        struct region *r = &regions[i];
        if (gpu >= r->gpu && gpu + bytes <= r->gpu + r->len)
            return (uint32_t *)(r->cpu + (gpu - r->gpu));
    }
    untranslated++;
    return NULL;
}

static void walk(uint64_t gpu, uint32_t ndw, int ctx, int depth)
{
    if (depth > 6 || !ndw)
        return;
    uint32_t *d = translate(gpu, (uint64_t)ndw * 4);
    if (!d)
        return;
    uint32_t i = 0;
    while (i < ndw) {
        uint32_t h = d[i];
        uint32_t type = h >> 28;
        if (type == 4) {
            uint32_t reg = (h >> 8) & 0x7ffff, cnt = h & 0x7f;
            for (uint32_t k = 0; k < cnt && i + 1 + k < ndw; k++)
                record(reg + k, d[i + 1 + k], ctx);
            i += 1 + cnt;
        } else if (type == 7) {
            uint32_t op = (h >> 16) & 0x7f, cnt = h & 0x3fff;
            uint32_t *p = &d[i + 1];
            if (i + 1 + cnt > ndw)
                break;
            switch (op) {
            case 0x3f: /* CP_INDIRECT_BUFFER */
            case 0x57: /* CP_INDIRECT_BUFFER_CHAIN */
                if (cnt >= 3)
                    walk(p[0] | (uint64_t)p[1] << 32, p[2] & 0xfffff, ctx, depth + 1);
                break;
            case 0x43: /* CP_SET_DRAW_STATE */
                for (uint32_t g = 0; g + 3 <= cnt; g += 3) {
                    uint32_t c = p[g] & 0xffff;
                    if (!c || (p[g] & (3u << 17)))
                        continue;
                    int gctx = (p[g] & (1u << 22)) ? CTX_DS_SYSMEM :
                               (p[g] & (1u << 21)) ? CTX_DS_GMEM :
                               (p[g] & (1u << 20)) ? CTX_DS_BIN : CTX_DS_ALL;
                    walk(p[g + 1] | (uint64_t)p[g + 2] << 32, c, gctx, depth + 1);
                }
                break;
            case 0x5c: /* CP_CONTEXT_REG_BUNCH */
            case 0x5d: /* CP_NON_CONTEXT_REG_BUNCH */
                for (uint32_t k = 0; k + 2 <= cnt; k += 2)
                    record(p[k], p[k + 1], ctx);
                break;
            case 0x6d: /* CP_REG_WRITE */
                if (cnt >= 3)
                    record(p[1], p[2], ctx);
                break;
            }
            if (op == 0x57)
                return;
            i += 1 + cnt;
        } else if (h == 0) {
            i++;
        } else {
            break;
        }
    }
}

static void add_region(int fd, void *cpu, size_t len, off_t off)
{
    struct kgsl_gpuobj_info info = { .id = (unsigned)(off >> 12) };
    uint64_t gpu = (uint64_t)(uintptr_t)cpu;
    if (real_ioctl(fd, IOCTL_KGSL_GPUOBJ_INFO, &info) == 0 && info.gpuaddr)
        gpu = info.gpuaddr;
    pthread_mutex_lock(&lock);
    if (nregions < MAX_REGIONS)
        regions[nregions++] = (struct region){ gpu, cpu, len };
    pthread_mutex_unlock(&lock);
}

void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off)
{
    init();
    void *r = real_mmap(addr, len, prot, flags, fd, off);
    if (r != MAP_FAILED && fd >= 0 && off) {
        char path[64], link[64] = { 0 };
        snprintf(path, sizeof(path), "/proc/self/fd/%d", fd);
        extern ssize_t readlink(const char *, char *, size_t);
        if (readlink(path, link, sizeof(link) - 1) > 0 && strstr(link, "kgsl"))
            add_region(fd, r, len, off);
    }
    return r;
}

void *mmap64(void *addr, size_t len, int prot, int flags, int fd, off_t off)
{
    return mmap(addr, len, prot, flags, fd, off);
}

int ioctl(int fd, int req, ...)
{
    init();
    va_list ap;
    va_start(ap, req);
    void *arg = va_arg(ap, void *);
    va_end(ap);

    unsigned ureq = (unsigned)req;
    if (_IOC_TYPE(ureq) == KGSL_IOC_TYPE) {
        pthread_mutex_lock(&lock);
        if (ureq == IOCTL_KGSL_GPU_COMMAND) {
            struct kgsl_gpu_command *c = arg;
            submits++;
            for (unsigned i = 0; i < c->numcmds; i++) {
                struct kgsl_command_object *o =
                    (void *)(uintptr_t)(c->cmdlist + (uint64_t)i * c->cmdsize);
                walk(o->gpuaddr + o->offset, (uint32_t)(o->size / 4), CTX_IB, 0);
            }
        } else if (ureq == IOCTL_KGSL_SUBMIT_COMMANDS) {
            struct kgsl_submit_commands *c = arg;
            submits++;
            for (unsigned i = 0; i < c->numcmds; i++)
                walk(c->cmdlist[i].gpuaddr, (uint32_t)c->cmdlist[i].sizedwords, CTX_IB, 0);
        } else if (ureq == IOCTL_KGSL_RINGBUFFER_ISSUEIBCMDS ||
                   ureq == IOCTL_KGSL_GPU_AUX_COMMAND ||
                   ureq == IOCTL_KGSL_RECURRING_COMMAND) {
            unknown_ioctls++;
        }
        pthread_mutex_unlock(&lock);
    }
    return real_ioctl(fd, req, arg);
}

static void dump(void)
{
    const char *out = getenv("CAP_OUT");
    FILE *f = fopen(out && *out ? out : "/data/local/tmp/cap.txt", "w");
    if (!f)
        return;
    fprintf(f, "# submits %lu unhandled_submit_ioctls %lu untranslated %lu regions %d\n",
            submits, unknown_ioctls, untranslated, nregions);
    for (int h = 0; h < HASH_SIZE; h++)
        for (struct entry *e = table[h]; e; e = e->next)
            fprintf(f, "%05x %08x %s %u\n", e->reg, e->val, ctx_name[e->ctx], e->count);
    fclose(f);
    fprintf(stderr, "a22cap: %lu submits captured\n", submits);
}

__attribute__((constructor)) static void setup(void)
{
    init();
    atexit(dump);
}
