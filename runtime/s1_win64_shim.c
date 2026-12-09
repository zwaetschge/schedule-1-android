#define _GNU_SOURCE
#define S1_NO_FAST_MACROS
#include "s1_runtime.h"
#include "eh_glue64.h"

#ifdef S1_FAST_ANDROID_RUNTIME
__attribute__((visibility("default"))) uint8_t *g_s1_img_bytes = NULL;
__attribute__((visibility("default"))) uint64_t g_s1_img_base = 0;
__attribute__((visibility("default"))) uint64_t g_s1_img_size = 0;
static __thread S1DispSlot g_s1_disp_cache[S1_DISP_CACHE_SIZE];

__attribute__((visibility("default")))
uint8_t *s1_fast_ptr_slow(SeCpu *c, uint64_t a, size_t n, int w) {
    return se_ptr(c, a, n, w);
}

__attribute__((visibility("default")))
void s1_disp_cache_put(uint64_t addr, S1LiftedFn fn) {
    S1DispSlot *slot = &g_s1_disp_cache[(addr >> 4) & S1_DISP_CACHE_MASK];
    slot->addr = addr;
    slot->fn = fn;
}
#endif

#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
static uint32_t s1_get_tid32(void) { return (uint32_t)syscall(SYS_gettid); }
#ifdef __ANDROID__
#include <android/log.h>
#define S1_SHIM_LOG(fmt, ...) __android_log_print(ANDROID_LOG_INFO, "ScheduleI-Recomp", fmt, ##__VA_ARGS__)
#else
#define S1_SHIM_LOG(fmt, ...) fprintf(stderr, "[s1_shim] " fmt "\n", ##__VA_ARGS__)
#endif

#define S1_THUNK_BASE      UINT64_C(0x7ff000000000)
#define S1_RETURN_STOP     UINT64_C(0x7ff800000000)
#define S1_MAX_REGIONS     32768
#define S1_MAX_TLS         256
static __thread uint64_t g_tls_slots[S1_MAX_TLS];
static __thread uint64_t g_fls_slots[S1_MAX_TLS];
#define S1_MAX_HANDLES     256
#define S1_MAX_ICALLS      16384
#define S1_MAX_SEMS        256
#define S1_MAX_LOCKS       2048
#define S1_STACK_SLOTS     64
#define S1_STACK_SLOT_SIZE (128u * 1024u)

typedef struct {
    uint64_t addr;
    pthread_mutex_t mu;
    int inited;
} S1Lock;

static __thread pthread_mutex_t *g_held_locks[64];
static __thread int g_held_lock_n = 0;

typedef struct {
    int used;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    int count;
} S1Sem;

typedef struct {
    S1Runtime *rt;
    uint64_t start_fn;
    uint64_t arg;
} S1ThreadStart;

typedef struct {
    int used;
    int fd;
    int kind; /* 1=file, 2=mapping, 3=mutex/cs, 4=finddir */
    void *map_ptr;
    size_t map_size;
    DIR *dir;
    char find_pat[256];
    char path[1024];
} S1Handle;

struct S1Runtime {
    uint64_t image_base;
    uint8_t *image_bytes;
    size_t image_size;
    int image_mmapped;
    int identity_mem;
    uint64_t entry_point;

    S1ImportEntry *dyn_imports;
    char *dyn_import_strs;
    size_t dyn_import_count;

    SeRegion regions[S1_MAX_REGIONS];
    size_t region_count;

    uint8_t *teb_bytes;
    uint64_t teb_addr;
    uint8_t *stack_bytes;
    uint64_t stack_addr;
    size_t stack_size;
    uint64_t stack_slot_bitmap;

    uint8_t *heap_arena;
    uint64_t heap_addr;
    size_t heap_size;
    size_t heap_used;

    uint64_t tls_slots[S1_MAX_TLS];
    int tls_used[S1_MAX_TLS];
    uint64_t fls_slots[S1_MAX_TLS];
    int fls_used[S1_MAX_TLS];

    S1Handle handles[S1_MAX_HANDLES];
    S1Sem sems[S1_MAX_SEMS];
    S1Lock locks[S1_MAX_LOCKS];
    char data_dir[1024];

    uint64_t tls_src_va;
    size_t tls_data_sz;

    SeUnwindImage64 unwind_img;
    SeEhState64 eh;

    uint64_t last_untranslated_rip;
    char last_unimplemented_import[256];
    uint64_t import_calls;
    uint64_t step_limit;

    pthread_mutex_t lock;
};

static uint32_t rd32(const uint8_t *p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}
static uint16_t rd16(const uint8_t *p) {
    uint16_t v;
    memcpy(&v, p, 2);
    return v;
}
static uint64_t rd64(const uint8_t *p) {
    uint64_t v;
    memcpy(&v, p, 8);
    return v;
}
static void wr16(uint8_t *p, uint16_t v) { memcpy(p, &v, 2); }
static void wr32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static void wr64(uint8_t *p, uint64_t v) { memcpy(p, &v, 8); }

static uint8_t *guest_ptr_mut(S1Runtime *rt, uint64_t addr, size_t need) {
    for (size_t i = 0; i < rt->region_count; ++i) {
        SeRegion *r = &rt->regions[i];
        if (addr >= r->base && addr - r->base + need <= r->size) {
            return r->data + (addr - r->base);
        }
    }
    return NULL;
}

static const uint8_t *guest_ptr(S1Runtime *rt, uint64_t addr, size_t need) {
    return guest_ptr_mut(rt, addr, need);
}

static char g_s1_data_dir[1024] = "";

static void normalize_win_path(char *p) {
    if (!p) return;
    /* Strip Win32 extended-length prefix \\?\ or //?/ */
    if ((p[0] == '\\' || p[0] == '/') && (p[1] == '\\' || p[1] == '/') && p[2] == '?' && (p[3] == '\\' || p[3] == '/')) {
        memmove(p, p + 4, strlen(p + 4) + 1);
    }
    /* Strip synthetic Windows drive prefix C: / c: */
    if (((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')) && p[1] == ':') {
        memmove(p, p + 2, strlen(p + 2) + 1);
    }
    for (char *q = p; *q; ++q) {
        if (*q == '\\') *q = '/';
    }
    /* Collapse leading double slashes (e.g. //storage/...) */
    while (p[0] == '/' && p[1] == '/') {
        memmove(p, p + 1, strlen(p + 1) + 1);
    }
    /* Map Android jar:file:...!/assets/... StreamingAssets URIs to extracted StreamingAssets dir */
    const char *jar = strstr(p, "!/assets");
    if (jar && g_s1_data_dir[0]) {
        char rest[512];
        snprintf(rest, sizeof(rest), "%s", jar + 8);
        snprintf(p, 1024, "%s/StreamingAssets%s", g_s1_data_dir, rest);
    }
}

static void posix_to_win_path(const char *src, char *dst, size_t cap) {
    if (!dst || cap < 4) return;
    char tmp[1024];
    snprintf(tmp, sizeof(tmp), "%s", src ? src : "/");
    normalize_win_path(tmp);
    size_t pos = 0;
    if (tmp[0] == '/') {
        dst[pos++] = 'C';
        dst[pos++] = ':';
    }
    for (size_t i = 0; tmp[i] && pos + 1 < cap; ++i) {
        dst[pos++] = (tmp[i] == '/') ? '\\' : tmp[i];
    }
    dst[pos] = 0;
}

static uint64_t unix_to_filetime(time_t t) {
    if (t <= 0) return UINT64_C(116444736000000000);
    return ((uint64_t)t + UINT64_C(11644473600)) * UINT64_C(10000000);
}

/* Decode UTF-8 C string into UTF-16LE code units.
 * If dst != NULL, writes up to max_units UTF-16 units (not including NUL unless write_nul != 0).
 * Returns the total number of UTF-16 code units needed (excluding NUL). */
static size_t utf8_to_utf16_le(const char *s, uint8_t *dst, size_t max_units, int write_nul) {
    size_t out = 0;
    const unsigned char *p = (const unsigned char *)(s ? s : "");
    while (*p) {
        uint32_t cp = 0;
        unsigned char c = *p++;
        if (c < 0x80) {
            cp = c;
        } else if ((c & 0xE0) == 0xC0 && p[0]) {
            cp = ((uint32_t)(c & 0x1F) << 6) | (uint32_t)(*p++ & 0x3F);
        } else if ((c & 0xF0) == 0xE0 && p[0] && p[1]) {
            cp = ((uint32_t)(c & 0x0F) << 12) | ((uint32_t)(p[0] & 0x3F) << 6) | (uint32_t)(p[1] & 0x3F);
            p += 2;
        } else if ((c & 0xF8) == 0xF0 && p[0] && p[1] && p[2]) {
            cp = ((uint32_t)(c & 0x07) << 18) | ((uint32_t)(p[0] & 0x3F) << 12) |
                 ((uint32_t)(p[1] & 0x3F) << 6) | (uint32_t)(p[2] & 0x3F);
            p += 3;
        } else {
            cp = c;
        }
        if (cp <= 0xFFFF) {
            if (dst && out < max_units) wr16(dst + out * 2, (uint16_t)cp);
            out++;
        } else {
            cp -= 0x10000;
            uint16_t hi = (uint16_t)(0xD800 | (cp >> 10));
            uint16_t lo = (uint16_t)(0xDC00 | (cp & 0x3FF));
            if (dst && out + 1 < max_units) {
                wr16(dst + out * 2, hi);
                wr16(dst + (out + 1) * 2, lo);
            }
            out += 2;
        }
    }
    if (write_nul && dst && max_units > 0) {
        size_t pos = (out < max_units) ? out : (max_units - 1);
        wr16(dst + pos * 2, 0);
    }
    return out;
}

static void fill_win32_find_dataw(uint8_t *dst, const char *dir_path, const char *entry_name) {
    memset(dst, 0, 592);
    char full[1536];
    snprintf(full, sizeof(full), "%s/%s", dir_path, entry_name);
    struct stat st;
    uint32_t attr = 0x80u; /* FILE_ATTRIBUTE_NORMAL */
    uint64_t fsz = 0;
    uint64_t ft_c = 0, ft_a = 0, ft_w = 0;
    if (stat(full, &st) == 0) {
        if (S_ISDIR(st.st_mode)) attr = 0x10u; /* FILE_ATTRIBUTE_DIRECTORY */
        else fsz = (uint64_t)st.st_size;
        ft_c = unix_to_filetime(st.st_ctime);
        ft_a = unix_to_filetime(st.st_atime);
        ft_w = unix_to_filetime(st.st_mtime);
    }
    uint32_t hi = (uint32_t)(fsz >> 32);
    uint32_t lo = (uint32_t)(fsz & 0xffffffffu);
    memcpy(dst + 0, &attr, 4);
    memcpy(dst + 4, &ft_c, 8);
    memcpy(dst + 12, &ft_a, 8);
    memcpy(dst + 20, &ft_w, 8);
    memcpy(dst + 28, &hi, 4);
    memcpy(dst + 32, &lo, 4);
    /* cFileName[260] at offset 44 (proper UTF-8 -> UTF-16LE!) */
    utf8_to_utf16_le(entry_name, dst + 44, 260, 1);
}

static int read_guest_utf16_as_utf8(S1Runtime *rt, uint64_t addr, char *out, size_t cap) {
    if (!addr || cap == 0) return -1;
    size_t n = 0;
    for (size_t i = 0; i < 1024 && n + 4 < cap; ++i) {
        const uint8_t *p = guest_ptr(rt, addr + i * 2, 2);
        if (!p) break;
        uint16_t ch = rd16(p);
        if (ch == 0) break;
        if (ch == '\\') ch = '/';
        if (ch < 0x80) {
            out[n++] = (char)ch;
        } else if (ch < 0x800) {
            out[n++] = (char)(0xC0 | (ch >> 6));
            out[n++] = (char)(0x80 | (ch & 0x3F));
        } else {
            out[n++] = (char)(0xE0 | (ch >> 12));
            out[n++] = (char)(0x80 | ((ch >> 6) & 0x3F));
            out[n++] = (char)(0x80 | (ch & 0x3F));
        }
    }
    out[n] = '\0';
    return (int)n;
}

static int read_guest_cstr(S1Runtime *rt, uint64_t addr, char *out, size_t cap) {
    if (!addr || cap == 0) return -1;
    size_t n = 0;
    while (n + 1 < cap) {
        const uint8_t *p = guest_ptr(rt, addr + n, 1);
        if (!p || *p == 0) break;
        out[n++] = (char)*p;
    }
    out[n] = '\0';
    return (int)n;
}

static int add_region(S1Runtime *rt, uint64_t base, size_t size, uint8_t *data, int writable) {
    if (rt->region_count >= S1_MAX_REGIONS) return -1;
    rt->regions[rt->region_count++] = (SeRegion){base, (uint64_t)size, data, writable};
    return 0;
}

uint64_t s1_guest_register_host(S1Runtime *rt, void *ptr, size_t size, int writable) {
    if (!ptr || size == 0) return (uint64_t)(uintptr_t)ptr;
    uint64_t addr = (uint64_t)(uintptr_t)ptr;
#ifdef __aarch64__
    {
        uint64_t ua = addr & UINT64_C(0x00ffffffffffffff);
        if (__builtin_expect(ua >= UINT64_C(0x200000000) && ua < UINT64_C(0x7ef000000000), 1)) {
            return addr;
        }
    }
#endif
    pthread_mutex_lock(&rt->lock);
    for (size_t i = 0; i < rt->region_count; ++i) {
        SeRegion *r = &rt->regions[i];
        if (addr >= r->base && (addr - r->base) + size <= r->size) {
            if (writable && !r->writable) r->writable = 1;
            pthread_mutex_unlock(&rt->lock);
            return addr;
        }
    }
    /* Page-align host registrations to 4KB and coalesce overlapping/adjacent identity-mapped regions
     * so thousands of NativeArray / UnsafeUtility::Malloc buffers stay compact in rt->regions[]. */
    uint64_t reg_base = addr & ~UINT64_C(4095);
    uint64_t reg_end = (addr + size + 4095u) & ~UINT64_C(4095);
    for (size_t i = 0; i < rt->region_count; ++i) {
        SeRegion *r = &rt->regions[i];
        if ((uint64_t)(uintptr_t)r->data != r->base) continue; /* keep non-identity PE image separate */
        uint64_t r_end = r->base + r->size;
        if (reg_base <= r_end && reg_end >= r->base) {
            uint64_t nb = reg_base < r->base ? reg_base : r->base;
            uint64_t ne = reg_end > r_end ? reg_end : r_end;
            r->base = nb;
            r->data = (uint8_t *)(uintptr_t)nb;
            r->size = ne - nb;
            if (writable) r->writable = 1;
            pthread_mutex_unlock(&rt->lock);
            return addr;
        }
    }
    add_region(rt, reg_base, (size_t)(reg_end - reg_base), (uint8_t *)(uintptr_t)reg_base, writable);
    pthread_mutex_unlock(&rt->lock);
    return addr;
}

uint64_t s1_guest_alloc(S1Runtime *rt, size_t size, int writable) {
    if (size == 0) size = 16;
    if (writable && rt->heap_arena && size <= 16 * 1024 * 1024) {
        size_t aligned = (size + 15u) & ~15u;
        pthread_mutex_lock(&rt->lock);
        if (rt->heap_used + aligned > rt->heap_size) {
            /* Refill with a fresh 64 MB demand-zeroed slab (calloc -> Scudo secondary MAP_ANONYMOUS)
             * so pages fault in lazily on demand instead of eagerly burning 64 MB RSS + memset stall! */
            size_t slab_sz = 64u * 1024u * 1024u;
            if (aligned > slab_sz) slab_sz = (aligned + 65535u) & ~65535u;
            void *slab = calloc(1, slab_sz);
            if (slab) {
                rt->heap_arena = (uint8_t *)slab;
                rt->heap_addr = (uint64_t)(uintptr_t)slab;
                rt->heap_size = slab_sz;
                rt->heap_used = 0;
                add_region(rt, rt->heap_addr, rt->heap_size, rt->heap_arena, 1);
            }
        }
        if (rt->heap_used + aligned <= rt->heap_size) {
            uint64_t addr = rt->heap_addr + rt->heap_used;
            rt->heap_used += aligned;
            pthread_mutex_unlock(&rt->lock);
            return addr;
        }
        pthread_mutex_unlock(&rt->lock);
    }
    /* Large (>16 MB) or read-only fallback via Scudo secondary demand-zeroed mmap */
    size_t aligned = (size + 65535u) & ~65535u;
    void *p = calloc(1, aligned);
    if (!p) return 0;
    return s1_guest_register_host(rt, p, aligned, writable);
}

uint64_t s1_guest_strdup(S1Runtime *rt, const char *s) {
    size_t n = strlen(s) + 1;
    uint64_t a = s1_guest_alloc(rt, n, 1);
    if (a) memcpy((void *)(uintptr_t)a, s, n);
    return a;
}

void s1_runtime_sync_cpu(S1Runtime *rt, SeCpu *c) {
    c->regions = rt->regions;
    c->region_count = rt->region_count;
    c->region_count_shared = &rt->region_count;
}

static int host_cpuid(void *ctx, uint32_t leaf, uint32_t subleaf, uint32_t out[4]) {
    (void)ctx;
    (void)subleaf;
    out[0] = out[1] = out[2] = out[3] = 0;
    if (leaf == 0) {
        out[0] = 7; /* max leaf */
        memcpy(&out[1], "Genu", 4);
        memcpy(&out[3], "ineI", 4);
        memcpy(&out[2], "ntel", 4);
    } else if (leaf == 1) {
#ifdef S1_LAZY_JIT
        /* Report SSE/SSE2/SSE3/SSSE3/SSE4.1/POPCNT/CMPXCHG16B; omit SSE4.2 & AVX/OSXSAVE
         * so MSVC CRT / Unity never selects pcmpistri/crc32/AVX paths in Lazy JIT mode. */
        out[0] = 0x000206A7u;
        out[1] = 0x00100800u;
        out[2] = (1u << 0) | (1u << 9) | (1u << 13) | (1u << 19) | (1u << 23);
#else
        /* Report SSE/SSE2/SSE3/SSSE3/SSE4.1/SSE4.2/POPCNT/CMPXCHG16B, NO AVX/OSXSAVE */
        out[0] = 0x000206A7u;
        out[1] = 0x00100800u;
        out[2] = (1u << 0) | (1u << 9) | (1u << 13) | (1u << 19) | (1u << 20) | (1u << 23);
#endif
        out[3] = (1u << 0) | (1u << 8) | (1u << 15) | (1u << 23) | (1u << 24) | (1u << 25) | (1u << 26);
    } else if (leaf == 7) {
        out[0] = out[1] = out[2] = out[3] = 0;
    } else if (leaf == 0x80000000u) {
        out[0] = 0x80000001u;
    } else if (leaf == 0x80000001u) {
        out[3] = (1u << 29); /* LM */
    }
    return 1;
}

static int host_xgetbv(void *ctx, uint32_t index, uint64_t *out) {
    (void)ctx;
    (void)index;
    *out = 0x3u; /* x87 + SSE only (no AVX) */
    return 1;
}

static int s1_dispatch_fast(SeCpu *c, uint64_t target);
static void s1_lock_unwind_to(int base_n);

static void *s1_guest_thread_trampoline(void *vp) {
    S1ThreadStart ts = *(S1ThreadStart *)vp;
    free(vp);
    S1Runtime *rt = ts.rt;
    uint64_t stack_sz = 1024 * 1024;
    uint64_t stack_addr = s1_guest_alloc(rt, stack_sz, 1);
    uint64_t teb_addr = s1_guest_alloc(rt, 8192, 1);
    uint8_t *teb = (uint8_t *)(uintptr_t)teb_addr;
    wr64(teb + 0x08, stack_addr + stack_sz);
    wr64(teb + 0x10, stack_addr);
    wr64(teb + 0x30, teb_addr);
    wr64(teb + 0x60, teb_addr + 0x1000);
    wr64(teb + 0x1010, rt->image_base);
    uint64_t tls_block = s1_guest_alloc(rt, rt->tls_data_sz ? rt->tls_data_sz : 4096, 1);
    if (tls_block && rt->tls_src_va >= rt->image_base && rt->tls_src_va < rt->image_base + rt->image_size) {
        size_t copy_sz = rt->tls_data_sz > 256 ? rt->tls_data_sz - 256 : rt->tls_data_sz;
        if (rt->tls_src_va - rt->image_base + copy_sz > rt->image_size) copy_sz = rt->image_size - (rt->tls_src_va - rt->image_base);
        memcpy((void *)(uintptr_t)tls_block, rt->image_bytes + (rt->tls_src_va - rt->image_base), copy_sz);
    }
    uint64_t tls_array = s1_guest_alloc(rt, 4096, 1);
    wr64((uint8_t *)(uintptr_t)tls_array, tls_block);
    wr64(teb + 0x58, tls_array);

    SeCpu c;
    memset(&c, 0, sizeof(c));
    c.flags = 0x202;
    c.defined_flags = ARITH;
    c.mxcsr = 0x1f80;
    c.gs_base = teb_addr;
    c.platform_context = rt;
    c.cpuid = host_cpuid;
    c.xgetbv = host_xgetbv;
    c.dispatch = s1_dispatch_fast;
    c.call_limit = 512;
    c.step_limit = rt->step_limit;
    s1_runtime_sync_cpu(rt, &c);

    uint64_t rsp = (stack_addr + stack_sz - 0x1000) & ~UINT64_C(15);
    rsp -= 8;
    wr64((uint8_t *)(uintptr_t)rsp, S1_RETURN_STOP);
    c.r[4] = rsp;
    c.r[1] = ts.arg;
    c.rip = ts.start_fn;

    fprintf(stderr, "[s1_thread] starting guest thread fn=0x%llx arg=0x%llx\n",
            (unsigned long long)ts.start_fn, (unsigned long long)ts.arg);
    int base_locks = g_held_lock_n;
    int rc = se_eh_dispatch_enter64(&c, ts.start_fn, s1_dispatch_fast);
    while ((rc == SE_OK || rc == SE_TAIL_PENDING) && c.rip != S1_RETURN_STOP) {
        if (rc == SE_TAIL_PENDING) c.error = SE_OK;
        rc = se_eh_dispatch_enter64(&c, c.rip, s1_dispatch_fast);
    }
    if (rc != SE_OK) {
        s1_lock_unwind_to(base_locks);
        S1_SHIM_LOG("[s1_thread] guest thread fn=0x%llx exited rc=%d rip=0x%llx steps=%llu",
                    (unsigned long long)ts.start_fn, rc, (unsigned long long)c.rip, (unsigned long long)c.steps);
    }
    return NULL;
}

static pthread_mutex_t *s1_get_lock(S1Runtime *rt, uint64_t addr) {
    if (!addr) return NULL;
    uint32_t h = (uint32_t)((addr >> 3) * UINT64_C(2654435761)) & (S1_MAX_LOCKS - 1);
    pthread_mutex_lock(&rt->lock);
    for (uint32_t i = 0; i < S1_MAX_LOCKS; ++i) {
        S1Lock *slot = &rt->locks[(h + i) & (S1_MAX_LOCKS - 1)];
        if (slot->inited && slot->addr == addr) {
            pthread_mutex_unlock(&rt->lock);
            return &slot->mu;
        }
        if (!slot->inited) {
            pthread_mutexattr_t attr;
            pthread_mutexattr_init(&attr);
            pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
            pthread_mutex_init(&slot->mu, &attr);
            pthread_mutexattr_destroy(&attr);
            slot->addr = addr;
            slot->inited = 1;
            pthread_mutex_unlock(&rt->lock);
            return &slot->mu;
        }
    }
    pthread_mutex_unlock(&rt->lock);
    return NULL;
}

static int s1_lock_try_enter(S1Runtime *rt, uint64_t addr) {
    pthread_mutex_t *mu = s1_get_lock(rt, addr);
    if (!mu) return 1;
    if (pthread_mutex_trylock(mu) == 0) {
        if (g_held_lock_n < 64) g_held_locks[g_held_lock_n++] = mu;
        return 1;
    }
    return 0;
}

static void s1_lock_enter(S1Runtime *rt, uint64_t addr) {
    pthread_mutex_t *mu = s1_get_lock(rt, addr);
    if (!mu) return;
    pthread_mutex_lock(mu);
    if (g_held_lock_n < 64) g_held_locks[g_held_lock_n++] = mu;
}

static void s1_lock_leave(S1Runtime *rt, uint64_t addr) {
    pthread_mutex_t *mu = s1_get_lock(rt, addr);
    if (!mu) return;
    for (int i = g_held_lock_n - 1; i >= 0; --i) {
        if (g_held_locks[i] == mu) {
            for (int j = i; j + 1 < g_held_lock_n; ++j) g_held_locks[j] = g_held_locks[j + 1];
            g_held_lock_n--;
            break;
        }
    }
    pthread_mutex_unlock(mu);
}

static void s1_lock_unwind_to(int base_n) {
    while (g_held_lock_n > base_n) {
        pthread_mutex_t *mu = g_held_locks[--g_held_lock_n];
        pthread_mutex_unlock(mu);
    }
}

static int alloc_handle(S1Runtime *rt) {
    for (int i = 4; i < S1_MAX_HANDLES; ++i) {
        if (!rt->handles[i].used) {
            memset(&rt->handles[i], 0, sizeof(rt->handles[i]));
            rt->handles[i].used = 1;
            rt->handles[i].fd = -1;
            return i;
        }
    }
    return -1;
}

static const S1ImportEntry *g_active_imports = NULL;
static size_t g_active_import_count = 0;

static uint64_t s1_resolve_win32_proc(uint64_t mod, const char *sym) {
    if (!sym || !sym[0]) return 0;
    if (mod == UINT64_C(0x7ff100000001)) { /* ntdll.dll */
        if (!strcmp(sym, "NtQueryDirectoryFile")) return UINT64_C(0x7ff270000001);
        if (!strcmp(sym, "RtlNtStatusToDosError")) return UINT64_C(0x7ff270000002);
        if (!strcmp(sym, "NtCreateFile")) return UINT64_C(0x7ff270000003);
    }
    if (mod == UINT64_C(0x7ff100000000) || mod == UINT64_C(0x7ff100000001) || mod == UINT64_C(0x7ff100000002)) {
        for (size_t i = 0; i < g_active_import_count; ++i) {
            if (!strcmp(g_active_imports[i].name, sym)) {
                return S1_THUNK_BASE + (uint64_t)i * 16;
            }
        }
        /* Try W suffix fallback if ANSI/base name requested */
        char symw[260];
        snprintf(symw, sizeof(symw), "%sW", sym);
        for (size_t i = 0; i < g_active_import_count; ++i) {
            if (!strcmp(g_active_imports[i].name, symw)) {
                return S1_THUNK_BASE + (uint64_t)i * 16;
            }
        }
        S1_SHIM_LOG("s1_resolve_win32_proc(mod=0x%llx, '%s') -> NOT FOUND", (unsigned long long)mod, sym);
    }
    return 0;
}

static int handle_import(S1Runtime *rt, SeCpu *c, size_t idx) {
    const S1ImportEntry *imp = &g_active_imports[idx];
    const char *name = imp->name;
    rt->import_calls++;
    if (rt->import_calls <= 60) {
        fprintf(stderr, "[imp #%llu] %s!%s(0x%llx, 0x%llx, 0x%llx, 0x%llx)\n",
                (unsigned long long)rt->import_calls, imp->dll, name,
                (unsigned long long)c->r[1], (unsigned long long)c->r[2],
                (unsigned long long)c->r[8], (unsigned long long)c->r[9]);
    }

    uint64_t a1 = c->r[1]; /* RCX */
    uint64_t a2 = c->r[2]; /* RDX */
    uint64_t a3 = c->r[8]; /* R8  */
    uint64_t a4 = c->r[9]; /* R9  */
    uint64_t ret = 0;
    int handled = 1;

    /* ---- Process / Thread / Timing ---- */
    if (!strcmp(name, "GetCurrentProcess")) {
        ret = UINT64_C(0xffffffffffffffff);
    } else if (!strcmp(name, "GetCurrentProcessId")) {
        ret = (uint64_t)getpid();
    } else if (!strcmp(name, "GetCurrentThread")) {
        ret = UINT64_C(0xfffffffffffffffe);
    } else if (!strcmp(name, "GetCurrentThreadId") ||
               strstr(name, "Baselib_Thread_GetCurrentThreadId")) {
        ret = (uint64_t)s1_get_tid32();
    } else if (!strcmp(name, "QueryPerformanceCounter")) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        uint64_t ns = (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
        uint8_t *p = guest_ptr_mut(rt, a1, 8);
        if (p) wr64(p, ns);
        ret = 1;
    } else if (!strcmp(name, "QueryPerformanceFrequency")) {
        uint8_t *p = guest_ptr_mut(rt, a1, 8);
        if (p) wr64(p, UINT64_C(1000000000));
        ret = 1;
    } else if (!strcmp(name, "GetSystemTimeAsFileTime")) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        uint64_t ft = ((uint64_t)ts.tv_sec + UINT64_C(11644473600)) * UINT64_C(10000000)
                      + (uint64_t)(ts.tv_nsec / 100);
        uint8_t *p = guest_ptr_mut(rt, a1, 8);
        if (p) wr64(p, ft);
        ret = 0;
    } else if (!strcmp(name, "IsDebuggerPresent")) {
        ret = 0;
    } else if (!strcmp(name, "IsProcessorFeaturePresent")) {
        /* 10=PF_XMMI64 (SSE2), 23=PF_FASTFAIL */
        ret = (a1 == 6 || a1 == 10 || a1 == 12 || a1 == 14 || a1 == 17) ? 1 : 0;
    } else if (!strcmp(name, "EncodePointer") || !strcmp(name, "DecodePointer")) {
        ret = a1 ^ UINT64_C(0x5a5a5a5a5a5a5a5a);
    } else if (!strcmp(name, "GetLastError")) {
        ret = c->last_error;
    } else if (!strcmp(name, "SetLastError")) {
        c->last_error = (uint32_t)a1;
        ret = 0;
    } else if (!strcmp(name, "SetUnhandledExceptionFilter")) {
        return se_eh_set_unhandled_filter_import64(c, &rt->eh);
    } else if (!strcmp(name, "UnhandledExceptionFilter")) {
        return se_eh_unhandled_filter_import64(c, &rt->eh);
    } else if (!strcmp(name, "RaiseException")) {
        uint32_t code = (uint32_t)a1;
        if (code == 0x406d1388u) {
            /* MSVC SetThreadName debugger notification - ignore cleanly */
            ret = 0;
        } else if (code == 0xe06d7363u && a3 >= 3 && a4) {
            const uint8_t *args = guest_ptr(rt, a4, (a3 >= 4) ? 32 : 24);
            if (!args) { c->error = SE_MEMORY; return SE_MEMORY; }
            uint64_t obj = rd64(args + 8);
            uint64_t info = rd64(args + 16);
            uint64_t base = (a3 >= 4) ? rd64(args + 24) : 0;
            if (!base) base = rt->image_base;
            if (!obj && !info) {
                return se_eh_cxx_rethrow64(c, &rt->eh);
            }
            int erc = se_eh_throw_object64(c, &rt->eh, obj, info, base);
            if (erc != SE_OK) {
                static int g_raise_log_cnt = 0;
                if (g_raise_log_cnt < 64) {
                    g_raise_log_cnt++;
                    char ex_cls[64] = "?";
                    char ex_msg[128] = "";
                    const uint8_t *op = guest_ptr(rt, obj, 8);
                    if (op) {
                        uint64_t ex = rd64(op);
                        const uint8_t *ep = (ex >= 0x10000) ? guest_ptr(rt, ex, 0x30) : NULL;
                        if (ep) {
                            uint64_t kl = rd64(ep + 0x00);
                            const uint8_t *kp = (kl >= 0x10000) ? guest_ptr(rt, kl, 0x20) : NULL;
                            if (kp) {
                                uint64_t nm = rd64(kp + 0x10);
                                const uint8_t *np = (nm >= 0x10000) ? guest_ptr(rt, nm, 48) : NULL;
                                if (np && np[0] >= 32 && np[0] < 127) {
                                    strncpy(ex_cls, (const char *)np, 63);
                                    ex_cls[63] = 0;
                                }
                            }
                            uint64_t ms = rd64(ep + 0x20);
                            const uint8_t *mp = (ms >= 0x10000) ? guest_ptr(rt, ms, 20) : NULL;
                            if (mp) {
                                uint32_t mlen = rd32(mp + 0x10);
                                if (mlen > 0 && mlen <= 1024) {
                                    if (mlen > 120) mlen = 120;
                                    const uint8_t *ch = guest_ptr(rt, ms + 0x14, mlen * 2);
                                    if (ch) {
                                        for (uint32_t mi = 0; mi < mlen; ++mi) {
                                            uint16_t u16 = (uint16_t)(ch[mi * 2] | (ch[mi * 2 + 1] << 8));
                                            ex_msg[mi] = (u16 >= 32 && u16 < 127) ? (char)u16 : '?';
                                        }
                                        ex_msg[mlen] = 0;
                                    }
                                }
                            }
                        }
                    }
                    S1_SHIM_LOG("RaiseException(C++ obj=0x%llx info=0x%llx rip=0x%llx) failed erc=%d status=%u untrans=0x%llx ex='%s': '%s'",
                                (unsigned long long)obj, (unsigned long long)info, (unsigned long long)c->rip,
                                erc, se_eh_last_plan_status64, (unsigned long long)rt->last_untranslated_rip, ex_cls, ex_msg);
                    /* Dump top 16 unwound frames so we see exactly where NO_HANDLER stopped */
                    SeCpu tmp = *c; tmp.error = 0;
                    SeContext64 wctx;
                    if (!se_eh_throw_context64(&tmp, &wctx)) {
                        char bt[512]; int bp = 0;
                        for (int fi = 0; fi < 16 && wctx.rip && bp < 460; ++fi) {
                            uint64_t f_rip = wctx.rip;
                            SeUnwindResult64 wu;
                            memset(&wu, 0, sizeof(wu));
                            int wrc = se_rtl_virtual_unwind64(&tmp, &rt->eh.image, f_rip, &wctx, &wu);
                            bp += snprintf(bt + bp, sizeof(bt) - bp, " [%d]%llx(rc=%d,lh=%llx)",
                                           fi, (unsigned long long)f_rip,
                                           wrc, (unsigned long long)wu.language_handler);
                            if (wrc == SE_UNWIND_NOT_FOUND) {
                                uint64_t rret = se_u64(&tmp, wctx.rsp);
                                if (tmp.error) break;
                                wctx.rsp += 8; wctx.rip = rret;
                            } else if (wrc != 0) {
                                break;
                            }
                        }
                        S1_SHIM_LOG("RaiseException unwind:%s (end_rip=0x%llx)", bt, (unsigned long long)wctx.rip);
                    }
                }
                return erc;
            }
            return se_eh_transfer64(c);
        } else {
            return se_eh_raise_exception_import64(c, &rt->eh);
        }
    } else if (!strcmp(name, "RtlUnwindEx")) {
        return se_eh_rtl_unwind_ex_import64(c, &rt->eh);
    } else if (!strcmp(name, "Sleep")) {
        if (a1 > 0) usleep((useconds_t)(a1 * 1000));
        ret = 0;
    } else if (!strcmp(name, "SwitchToThread") ||
               strstr(name, "Baselib_Thread_YieldExecution")) {
        sched_yield();
        ret = 1;
    }
    /* ---- System Info ---- */
    else if (!strcmp(name, "GetSystemInfo") || !strcmp(name, "GetNativeSystemInfo")) {
        uint8_t *p = guest_ptr_mut(rt, a1, 48);
        if (p) {
            memset(p, 0, 48);
            uint16_t arch = 9; /* PROCESSOR_ARCHITECTURE_AMD64 */
            uint32_t page = 4096;
            uint64_t min_a = 0x10000, max_a = UINT64_C(0x7ffffffeffff);
            uint64_t mask = 0xf;
            uint32_t ncpu = 4, gran = 65536;
            memcpy(p + 0, &arch, 2);
            memcpy(p + 4, &page, 4);
            memcpy(p + 8, &min_a, 8);
            memcpy(p + 16, &max_a, 8);
            memcpy(p + 24, &mask, 8);
            memcpy(p + 32, &ncpu, 4);
            memcpy(p + 40, &gran, 4);
        }
        ret = 0;
    }
    /* ---- Memory / Heap ---- */
    else if (!strcmp(name, "GetProcessHeap")) {
        ret = UINT64_C(0x11110000);
    } else if (!strcmp(name, "HeapAlloc")) {
        size_t sz = (size_t)a3;
        size_t alloc_sz = (sz ? sz : 16) + 16;
        uint64_t raw = s1_guest_alloc(rt, alloc_sz, 1);
        if (raw) {
            uint8_t *hdr = (uint8_t *)(uintptr_t)raw;
            wr64(hdr + 0, UINT64_C(0x5331484541503136));
            wr64(hdr + 8, (uint64_t)sz);
            ret = raw + 16;
        } else {
            ret = 0;
        }
        s1_runtime_sync_cpu(rt, c);
    } else if (!strcmp(name, "HeapReAlloc")) {
        size_t sz = (size_t)a4;
        size_t alloc_sz = (sz ? sz : 16) + 16;
        uint64_t raw = s1_guest_alloc(rt, alloc_sz, 1);
        uint64_t np = 0;
        if (raw) {
            uint8_t *hdr = (uint8_t *)(uintptr_t)raw;
            wr64(hdr + 0, UINT64_C(0x5331484541503136));
            wr64(hdr + 8, (uint64_t)sz);
            np = raw + 16;
        }
        if (np && a3 >= UINT64_C(0x10000)) {
            size_t old_sz = 0;
            const uint8_t *ohdr = guest_ptr(rt, a3 - 16, 16);
            if (ohdr && rd64(ohdr + 0) == UINT64_C(0x5331484541503136)) {
                old_sz = (size_t)rd64(ohdr + 8);
            } else {
                for (size_t i = 0; i < rt->region_count; ++i) {
                    uint64_t rb = rt->regions[i].base;
                    uint64_t re = rb + rt->regions[i].size;
                    if (a3 >= rb && a3 < re) {
                        old_sz = (size_t)(re - a3);
                        break;
                    }
                }
            }
            size_t cp = old_sz < sz ? old_sz : sz;
            if (cp > 0) {
                const uint8_t *src = guest_ptr(rt, a3, cp);
                if (src) memcpy((void *)(uintptr_t)np, src, cp);
            }
        }
        s1_runtime_sync_cpu(rt, c);
        ret = np;
    } else if (!strcmp(name, "HeapFree")) {
        ret = 1;
    } else if (!strcmp(name, "HeapSize")) {
        ret = 0;
        if (a3 >= UINT64_C(0x10000)) {
            const uint8_t *ohdr = guest_ptr(rt, a3 - 16, 16);
            if (ohdr && rd64(ohdr + 0) == UINT64_C(0x5331484541503136)) {
                ret = rd64(ohdr + 8);
            } else {
                for (size_t i = 0; i < rt->region_count; ++i) {
                    if (rt->regions[i].base == a3) {
                        ret = rt->regions[i].size;
                        break;
                    }
                }
            }
        }
    } else if (!strcmp(name, "HeapQueryInformation")) {
        ret = 0;
    } else if (!strcmp(name, "VirtualAlloc")) {
        size_t sz = (size_t)a2;
        if (a1 != 0 && guest_ptr(rt, a1, 1)) {
            /* Commit inside already-reserved 64KB-aligned region */
            ret = a1;
        } else {
            /* Windows VirtualAlloc guarantees 64 KB (dwAllocationGranularity) alignment!
             * >= 64 KB posix_memalign uses Android Scudo's secondary mmap allocator in 0xb40000...
             * space, keeping BoehmGC heap pointers disjoint from 0x6b..0x6e native libraries. */
            size_t aligned = ((sz ? sz : 65536) + 65535u) & ~65535u;
            void *p = NULL;
            if (posix_memalign(&p, 65536, aligned) == 0 && p) {
                memset(p, 0, aligned);
                ret = s1_guest_register_host(rt, p, aligned, 1);
            } else {
                ret = 0;
            }
        }
        s1_runtime_sync_cpu(rt, c);
    } else if (!strcmp(name, "MessageBoxA")) {
        char txt[512], title[256];
        read_guest_cstr(rt, a2, txt, sizeof(txt));
        read_guest_cstr(rt, a3, title, sizeof(title));
        fprintf(stderr, "[MessageBoxA] %s: %s\n", title, txt);
        ret = 1;
    } else if (!strcmp(name, "VirtualFree")) {
        ret = 1;
    } else if (!strcmp(name, "VirtualProtect")) {
        uint8_t *oldp = guest_ptr_mut(rt, a4, 4);
        if (oldp) {
            uint32_t prev = 0x04; /* PAGE_READWRITE */
            memcpy(oldp, &prev, 4);
        }
        ret = 1;
    } else if (!strcmp(name, "VirtualQuery")) {
        uint8_t *p = guest_ptr_mut(rt, a2, 48);
        ret = 0;
        if (p) {
            memset(p, 0, 48);
            for (size_t i = 0; i < rt->region_count; ++i) {
                SeRegion *r = &rt->regions[i];
                if (a1 >= r->base && a1 < r->base + r->size) {
                    uint64_t ba = a1 & ~UINT64_C(4095);
                    uint64_t rs = (r->base + r->size) - ba;
                    uint32_t st = 0x1000; /* MEM_COMMIT */
                    uint32_t pr = r->writable ? 0x04 : 0x02;
                    uint32_t tp = 0x20000; /* MEM_PRIVATE */
                    memcpy(p + 0, &ba, 8);
                    memcpy(p + 8, &r->base, 8);
                    memcpy(p + 16, &pr, 4);
                    memcpy(p + 24, &rs, 8);
                    memcpy(p + 32, &st, 4);
                    memcpy(p + 36, &pr, 4);
                    memcpy(p + 40, &tp, 4);
                    ret = 48;
                    break;
                }
            }
        }
    } else if (!strcmp(name, "GlobalAlloc")) {
        ret = s1_guest_alloc(rt, (size_t)a2 ? (size_t)a2 : 16, 1);
        s1_runtime_sync_cpu(rt, c);
    } else if (!strcmp(name, "GlobalFree")) {
        ret = 0;
    }
    /* ---- TLS / FLS (true per-pthread storage via __thread!) ---- */
    else if (!strcmp(name, "TlsAlloc")) {
        ret = UINT64_C(0xffffffff);
        pthread_mutex_lock(&rt->lock);
        for (int i = 0; i < S1_MAX_TLS; ++i) {
            if (!rt->tls_used[i]) {
                rt->tls_used[i] = 1;
                g_tls_slots[i] = 0;
                ret = (uint64_t)i;
                break;
            }
        }
        pthread_mutex_unlock(&rt->lock);
    } else if (!strcmp(name, "TlsGetValue")) {
        c->last_error = 0;
        ret = (a1 < S1_MAX_TLS) ? g_tls_slots[a1] : 0;
    } else if (!strcmp(name, "TlsSetValue")) {
        if (a1 < S1_MAX_TLS) {
            g_tls_slots[a1] = a2;
            ret = 1;
        }
    } else if (!strcmp(name, "TlsFree")) {
        if (a1 < S1_MAX_TLS) {
            pthread_mutex_lock(&rt->lock);
            rt->tls_used[a1] = 0;
            pthread_mutex_unlock(&rt->lock);
            g_tls_slots[a1] = 0;
            ret = 1;
        }
    } else if (!strcmp(name, "FlsAlloc")) {
        ret = UINT64_C(0xffffffff);
        pthread_mutex_lock(&rt->lock);
        for (int i = 0; i < S1_MAX_TLS; ++i) {
            if (!rt->fls_used[i]) {
                rt->fls_used[i] = 1;
                g_fls_slots[i] = 0;
                ret = (uint64_t)i;
                break;
            }
        }
        pthread_mutex_unlock(&rt->lock);
    } else if (!strcmp(name, "FlsGetValue")) {
        c->last_error = 0;
        ret = (a1 < S1_MAX_TLS) ? g_fls_slots[a1] : 0;
    } else if (!strcmp(name, "FlsSetValue")) {
        if (a1 < S1_MAX_TLS) {
            g_fls_slots[a1] = a2;
            ret = 1;
        }
    } else if (!strcmp(name, "FlsFree")) {
        if (a1 < S1_MAX_TLS) {
            pthread_mutex_lock(&rt->lock);
            rt->fls_used[a1] = 0;
            pthread_mutex_unlock(&rt->lock);
            g_fls_slots[a1] = 0;
            ret = 1;
        }
    }
    /* ---- Real recursive pthread sync primitives (prevents BoehmGC / IL2CPP multithread heap races!) ---- */
    else if (!strcmp(name, "EnterCriticalSection") ||
             !strcmp(name, "AcquireSRWLockExclusive") ||
             !strcmp(name, "AcquireSRWLockShared")) {
        s1_lock_enter(rt, a1);
        ret = 1;
    } else if (!strcmp(name, "TryEnterCriticalSection") ||
               !strcmp(name, "TryAcquireSRWLockExclusive") ||
               !strcmp(name, "TryAcquireSRWLockShared")) {
        ret = (uint64_t)s1_lock_try_enter(rt, a1);
    } else if (!strcmp(name, "LeaveCriticalSection") ||
               !strcmp(name, "ReleaseSRWLockExclusive") ||
               !strcmp(name, "ReleaseSRWLockShared")) {
        s1_lock_leave(rt, a1);
        ret = 1;
    } else if (!strcmp(name, "InitializeCriticalSection") ||
               !strcmp(name, "InitializeCriticalSectionAndSpinCount") ||
               !strcmp(name, "InitializeCriticalSectionEx") ||
               !strcmp(name, "DeleteCriticalSection") ||
               !strcmp(name, "InitializeSRWLock") ||
               !strcmp(name, "InitializeConditionVariable") ||
               !strcmp(name, "WakeConditionVariable") ||
               !strcmp(name, "WakeAllConditionVariable") ||
               !strcmp(name, "InitializeSListHead") ||
               !strcmp(name, "InterlockedFlushSList")) {
        ret = 1;
    } else if (!strcmp(name, "SetCriticalSectionSpinCount") ||
               !strcmp(name, "SetThreadDescription")) {
        ret = 0;
    } else if (!strcmp(name, "WriteConsoleW")) {
        uint8_t *wout = guest_ptr_mut(rt, a4, 4);
        if (wout) { uint32_t nw = (uint32_t)a3; memcpy(wout, &nw, 4); }
        ret = 1;
    } else if (!strcmp(name, "ReadConsoleW") ||
               !strcmp(name, "OpenFileMappingW") ||
               !strcmp(name, "GetOverlappedResult") ||
               !strcmp(name, "CancelIoEx")) {
        c->last_error = 2;
        ret = 0;
    } else if (!strcmp(name, "GetExitCodeProcess")) {
        uint8_t *out = guest_ptr_mut(rt, a2, 4);
        if (out) { uint32_t code = 0; memcpy(out, &code, 4); }
        ret = 1;
    } else if (!strcmp(name, "K32GetModuleBaseNameW")) {
        const char *bn = "GameAssembly.dll";
        uint32_t cap = (uint32_t)a4;
        uint8_t *dst = cap ? guest_ptr_mut(rt, a3, (size_t)cap * 2) : NULL;
        uint32_t n = 0;
        if (dst && cap > 0) {
            while (bn[n] && n + 1 < cap) {
                uint16_t ch = (uint8_t)bn[n];
                memcpy(dst + (size_t)n * 2, &ch, 2);
                n++;
            }
            uint16_t z = 0;
            memcpy(dst + (size_t)n * 2, &z, 2);
        }
        ret = n;
    }
    /* ---- Codepage / Locale / String Conversion ---- */
    else if (!strcmp(name, "GetACP") || !strcmp(name, "GetOEMCP")) {
        ret = 65001; /* UTF-8 */
    } else if (!strcmp(name, "IsValidCodePage")) {
        ret = 1;
    } else if (!strcmp(name, "GetCPInfo")) {
        uint8_t *p = guest_ptr_mut(rt, a2, 20);
        if (p) {
            memset(p, 0, 20);
            uint32_t maxc = 4;
            memcpy(p, &maxc, 4);
            p[4] = '?';
        }
        ret = 1;
    } else if (!strcmp(name, "MultiByteToWideChar")) {
        /* a1=cp, a2=flags, a3=src, a4=cbMultiByte, [rsp+40]=dst, [rsp+48]=cchWide */
        int srclen = (int)(int32_t)a4;
        uint64_t dst = 0;
        int dstcap = 0;
        const uint8_t *sp5 = guest_ptr(rt, c->r[4] + 40, 16);
        if (sp5) {
            dst = rd64(sp5);
            dstcap = (int)(int32_t)rd64(sp5 + 8);
        }
        char tmp[2048];
        int n = 0;
        if (srclen < 0) {
            n = read_guest_cstr(rt, a3, tmp, sizeof(tmp)) + 1;
        } else {
            n = srclen < (int)sizeof(tmp) ? srclen : (int)sizeof(tmp);
            const uint8_t *sp = guest_ptr(rt, a3, (size_t)n);
            if (sp) memcpy(tmp, sp, (size_t)n);
        }
        if (dst == 0 || dstcap == 0) {
            ret = (uint64_t)n;
        } else {
            int out_n = n < dstcap ? n : dstcap;
            uint8_t *dp = guest_ptr_mut(rt, dst, (size_t)out_n * 2);
            if (dp) {
                for (int i = 0; i < out_n; ++i) {
                    uint16_t w = (uint8_t)tmp[i];
                    memcpy(dp + i * 2, &w, 2);
                }
            }
            ret = (uint64_t)out_n;
        }
    } else if (!strcmp(name, "WideCharToMultiByte")) {
        int srclen = (int)(int32_t)a4;
        uint64_t dst = 0;
        int dstcap = 0;
        const uint8_t *sp5 = guest_ptr(rt, c->r[4] + 40, 16);
        if (sp5) {
            dst = rd64(sp5);
            dstcap = (int)(int32_t)rd64(sp5 + 8);
        }
        char tmp[2048];
        int n = 0;
        if (srclen < 0) {
            n = read_guest_utf16_as_utf8(rt, a3, tmp, sizeof(tmp)) + 1;
        } else {
            for (int i = 0; i < srclen && n + 1 < (int)sizeof(tmp); ++i) {
                const uint8_t *p = guest_ptr(rt, a3 + (uint64_t)i * 2, 2);
                tmp[n++] = p ? (char)(rd16(p) & 0x7f) : 0;
            }
        }
        if (dst == 0 || dstcap == 0) {
            ret = (uint64_t)n;
        } else {
            int out_n = n < dstcap ? n : dstcap;
            uint8_t *dp = guest_ptr_mut(rt, dst, (size_t)out_n);
            if (dp) memcpy(dp, tmp, (size_t)out_n);
            ret = (uint64_t)out_n;
        }
    }
    /* ---- Modules / Startup / Environment ---- */
    else if (!strcmp(name, "GetModuleHandleW") || !strcmp(name, "GetModuleHandleExW")) {
        if (!strcmp(name, "GetModuleHandleExW")) {
            uint8_t *outp = guest_ptr_mut(rt, a3, 8);
            if (outp) wr64(outp, rt->image_base);
            ret = 1;
        } else {
            if (a1 == 0) {
                ret = rt->image_base;
            } else {
                char mod[256];
                read_guest_utf16_as_utf8(rt, a1, mod, sizeof(mod));
                if (strstr(mod, "kernel32") || strstr(mod, "KERNEL32") || strstr(mod, "api-ms-win-core")) ret = UINT64_C(0x7ff100000000);
                else if (strstr(mod, "ntdll") || strstr(mod, "NTDLL")) ret = UINT64_C(0x7ff100000001);
                else if (strstr(mod, "shell32") || strstr(mod, "SHELL32") || strstr(mod, "advapi32") || strstr(mod, "user32") || strstr(mod, "ws2_32")) ret = UINT64_C(0x7ff100000002);
                else if (strstr(mod, "bcrypt") || strstr(mod, "BCrypt")) ret = UINT64_C(0xbc270000);
                else if (strstr(mod, "steam_api")) ret = UINT64_C(0x57ea0000);
                else if (strstr(mod, "GameAssembly")) ret = rt->image_base;
                else ret = 0;
            }
        }
    } else if (!strcmp(name, "GetProcAddress")) {
        /* Dynamic lookups: resolve offline steam_api64, BCryptGenRandom, kernel32, ntdll shims */
        char sym[256];
        read_guest_cstr(rt, a2, sym, sizeof(sym));
        uint64_t steam_fn = (a1 == UINT64_C(0x57ea0000)) ? s1_steam_resolve_proc(sym) : 0;
        uint64_t w32_fn = s1_resolve_win32_proc(a1, sym);
        if (steam_fn) {
            ret = steam_fn;
        } else if (w32_fn) {
            ret = w32_fn;
        } else if (a1 == UINT64_C(0xbc270000) && !strcmp(sym, "BCryptGenRandom")) {
            ret = UINT64_C(0x7ff2bc270000);
        } else {
            ret = 0;
        }
    } else if (!strcmp(name, "LoadLibraryExW") || !strcmp(name, "LoadLibraryW")) {
        char mod[256];
        read_guest_utf16_as_utf8(rt, a1, mod, sizeof(mod));
        if (strstr(mod, "steam_api")) {
            ret = UINT64_C(0x57ea0000);
        } else if (strstr(mod, "BCrypt") || strstr(mod, "bcrypt")) {
            ret = UINT64_C(0xbc270000);
        } else if (strstr(mod, "kernel32") || strstr(mod, "KERNEL32") || strstr(mod, "api-ms-win-core")) {
            ret = UINT64_C(0x7ff100000000);
        } else if (strstr(mod, "ntdll") || strstr(mod, "NTDLL")) {
            ret = UINT64_C(0x7ff100000001);
        } else if (strstr(mod, "shell32") || strstr(mod, "SHELL32") || strstr(mod, "advapi32") || strstr(mod, "user32")) {
            ret = UINT64_C(0x7ff100000002);
        } else {
            c->last_error = 126; /* ERROR_MOD_NOT_FOUND (UCRT falls back cleanly!) */
            ret = 0;
        }
    } else if (!strcmp(name, "FreeLibrary")) {
        ret = 1;
    } else if (!strcmp(name, "GetConsoleOutputCP")) {
        ret = 65001;
    } else if (!strcmp(name, "GetConsoleMode")) {
        ret = 0;
    } else if (!strcmp(name, "SetStdHandle") || !strcmp(name, "SetThreadErrorMode") ||
               !strcmp(name, "FlushFileBuffers")) {
        ret = 1;
    } else if (!strcmp(name, "GetUserDefaultLCID") || !strcmp(name, "GetThreadLocale")) {
        ret = 0x0409; /* en-US */
    } else if (!strcmp(name, "IsValidLocale")) {
        ret = 1;
    } else if (!strcmp(name, "GetLocaleInfoW")) {
        /* a1=locale, a2=LCType, a3=lpLCData, a4=cchData */
        uint32_t lctype = (uint32_t)a2;
        if (lctype & 0x20000000u) { /* LOCALE_RETURN_NUMBER -> write uint32 */
            uint32_t val = 1252; /* default ANSI codepage */
            if ((lctype & 0xffffu) == 0x1004) val = 1252;
            uint8_t *dp = guest_ptr_mut(rt, a3, 4);
            if (dp && a4 >= 2) memcpy(dp, &val, 4);
            ret = 2;
        } else {
            const char *s = "en-US";
            if ((lctype & 0xffffu) == 0x1004) s = "1252";
            size_t n = strlen(s) + 1;
            if (a4 == 0 || a3 == 0) {
                ret = (uint64_t)n;
            } else {
                size_t cp = n < a4 ? n : (size_t)a4;
                uint8_t *dp = guest_ptr_mut(rt, a3, cp * 2);
                if (dp) {
                    for (size_t i = 0; i < cp; ++i) {
                        uint16_t w = (i < strlen(s)) ? (uint8_t)s[i] : 0;
                        memcpy(dp + i * 2, &w, 2);
                    }
                }
                ret = (uint64_t)cp;
            }
        }
    } else if (!strcmp(name, "CompareStringW")) {
        /* Simple ordinal comparison */
        char s1[512], s2[512];
        read_guest_utf16_as_utf8(rt, a3, s1, sizeof(s1));
        uint64_t p2 = 0;
        const uint8_t *sp5 = guest_ptr(rt, c->r[4] + 40, 8);
        if (sp5) p2 = rd64(sp5);
        read_guest_utf16_as_utf8(rt, p2, s2, sizeof(s2));
        int cmp = strcmp(s1, s2);
        ret = (cmp < 0) ? 1 : (cmp == 0) ? 2 : 3; /* CSTR_LESS_THAN / EQUAL / GREATER_THAN */
    } else if (!strcmp(name, "EnumSystemLocalesW")) {
        ret = 1;
    } else if (!strcmp(name, "DuplicateHandle")) {
        /* Copy source handle to *lpTargetHandle ([rsp+40] = arg5? Wait: a4 is arg4=lpTargetHandle!) */
        uint8_t *outp = guest_ptr_mut(rt, a4, 8);
        if (outp) wr64(outp, a2);
        ret = 1;
    } else if (!strcmp(name, "CreateThread")) {
        /* Spawn real POSIX pthread executing lifted guest start_fn(arg) */
        S1ThreadStart *ts = (S1ThreadStart *)malloc(sizeof(S1ThreadStart));
        ts->rt = rt;
        ts->start_fn = a3;
        ts->arg = a4;
        pthread_t th;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        pthread_create(&th, &attr, s1_guest_thread_trampoline, ts);
        pthread_attr_destroy(&attr);
        uint32_t tid = (uint32_t)((uintptr_t)th & 0x7fffffffu);
        if (tid == 0) tid = 42;
        if (c->r[4]) {
            const uint8_t *tidp = guest_ptr(rt, c->r[4] + 48, 8);
            if (tidp) {
                uint64_t tid_addr = rd64(tidp);
                uint8_t *tp = guest_ptr_mut(rt, tid_addr, 4);
                if (tp) memcpy(tp, &tid, 4);
            }
        }
        fprintf(stderr, "[s1_shim] CreateThread(start=0x%llx, arg=0x%llx) -> pthread tid=%u\n",
                (unsigned long long)a3, (unsigned long long)a4, tid);
        ret = UINT64_C(0x22220000) | tid;
    } else if (!strcmp(name, "SetThreadPriority") || !strcmp(name, "ResumeThread") ||
               !strcmp(name, "SuspendThread") || !strcmp(name, "RtlCaptureStackBackTrace")) {
        ret = (!strcmp(name, "SetThreadPriority")) ? 1 : 0;
    } else if (!strcmp(name, "GetThreadContext")) {
        if (a2) {
            uint8_t *p = guest_ptr_mut(rt, a2, 1232);
            if (p) memset(p, 0, 1232);
        }
        ret = 1;
    } else if (!strcmp(name, "GetSystemTimes")) {
        for (int k = 0; k < 3; ++k) {
            uint64_t ptr = (k == 0) ? a1 : (k == 1) ? a2 : a3;
            uint8_t *p = guest_ptr_mut(rt, ptr, 8);
            if (p) wr64(p, 10000);
        }
        ret = 1;
    } else if (!strcmp(name, "GetComputerNameW") || !strcmp(name, "GetUserNameW")) {
        const char *nm = "Android";
        size_t n = strlen(nm);
        uint8_t *dp = guest_ptr_mut(rt, a1, (n + 1) * 2);
        if (dp) {
            for (size_t i = 0; i <= n; ++i) {
                uint16_t w = (uint8_t)nm[i];
                memcpy(dp + i * 2, &w, 2);
            }
        }
        uint8_t *lp = guest_ptr_mut(rt, a2, 4);
        if (lp) { uint32_t v = (uint32_t)n; memcpy(lp, &v, 4); }
        ret = 1;
    } else if (!strcmp(name, "GetCurrentDirectoryW")) {
        const char *cwd = rt->data_dir[0] ? rt->data_dir : "/";
        char wdir[1024];
        posix_to_win_path(cwd, wdir, sizeof(wdir));
        size_t n = strlen(wdir);
        uint32_t cap = (uint32_t)a1;
        if (a2 == 0 || cap <= n) {
            ret = (uint64_t)(n + 1);
        } else {
            uint8_t *dp = guest_ptr_mut(rt, a2, (n + 1) * 2);
            if (dp) {
                for (size_t i = 0; i <= n; ++i) wr16(dp + i * 2, (uint8_t)wdir[i]);
            }
            ret = (uint64_t)n;
        }
    } else if (!strcmp(name, "GetTempPathW")) {
        const char *base = rt->data_dir[0] ? rt->data_dir : "/data/local/tmp";
        char wtmp[1024];
        posix_to_win_path(base, wtmp, sizeof(wtmp) - 2);
        size_t n = strlen(wtmp);
        if (n > 0 && wtmp[n - 1] != '\\') { wtmp[n++] = '\\'; wtmp[n] = 0; }
        uint32_t cap = (uint32_t)a1;
        if (a2 == 0 || cap <= n) {
            ret = (uint64_t)(n + 1);
        } else {
            uint8_t *dp = guest_ptr_mut(rt, a2, (n + 1) * 2);
            if (dp) {
                for (size_t i = 0; i <= n; ++i) wr16(dp + i * 2, (uint8_t)wtmp[i]);
            }
            ret = (uint64_t)n;
        }
    } else if (!strcmp(name, "GetFullPathNameW") || !strcmp(name, "GetLongPathNameW")) {
        char rawp[1024], joined[1024], wpath[1024];
        int rn = read_guest_utf16_as_utf8(rt, a1, rawp, sizeof(rawp));
        if (rn < 0) rawp[0] = 0;
        normalize_win_path(rawp);
        if (rawp[0] != '/') {
            snprintf(joined, sizeof(joined), "%s/%s", rt->data_dir[0] ? rt->data_dir : "", rawp);
        } else {
            snprintf(joined, sizeof(joined), "%s", rawp);
        }
        posix_to_win_path(joined, wpath, sizeof(wpath));
        size_t len = utf8_to_utf16_le(wpath, NULL, 0, 0);
        int is_full = !strcmp(name, "GetFullPathNameW");
        uint32_t cap = is_full ? (uint32_t)a2 : (uint32_t)a3;
        uint64_t dst = is_full ? a3 : a2;
        if (dst == 0 || cap <= len) {
            ret = (uint64_t)(len + 1);
        } else {
            uint8_t *dp = guest_ptr_mut(rt, dst, (len + 1) * 2);
            if (dp) {
                utf8_to_utf16_le(wpath, dp, len + 1, 1);
            }
            if (is_full && a4) {
                uint8_t *fp = guest_ptr_mut(rt, a4, 8);
                if (fp) {
                    const char *sl = strrchr(wpath, '\\');
                    size_t off = 0;
                    if (sl) {
                        char prefix[1024];
                        size_t plen = (size_t)(sl - wpath + 1);
                        if (plen >= sizeof(prefix)) plen = sizeof(prefix) - 1;
                        memcpy(prefix, wpath, plen);
                        prefix[plen] = 0;
                        off = utf8_to_utf16_le(prefix, NULL, 0, 0);
                    }
                    wr64(fp, dst + off * 2);
                }
            }
            ret = (uint64_t)len;
        }
    } else if (!strcmp(name, "SetFilePointerEx")) {
        ret = 0;
        if (a1 < S1_MAX_HANDLES && rt->handles[a1].used && rt->handles[a1].fd >= 0) {
            int whence = (a4 == 0) ? SEEK_SET : (a4 == 1) ? SEEK_CUR : SEEK_END;
            off_t pos = lseek(rt->handles[a1].fd, (off_t)(int64_t)a2, whence);
            if (pos >= 0) {
                if (a3) {
                    uint8_t *p = guest_ptr_mut(rt, a3, 8);
                    if (p) wr64(p, (uint64_t)pos);
                }
                ret = 1;
            }
        }
    } else if (!strcmp(name, "SetFilePointer")) {
        ret = UINT64_C(0xffffffff);
        if (a1 < S1_MAX_HANDLES && rt->handles[a1].used && rt->handles[a1].fd >= 0) {
            int whence = (a4 == 0) ? SEEK_SET : (a4 == 1) ? SEEK_CUR : SEEK_END;
            off_t pos = lseek(rt->handles[a1].fd, (off_t)(int32_t)a2, whence);
            if (pos >= 0) ret = (uint32_t)pos;
        }
    } else if (!strcmp(name, "GetVersionExW")) {
        uint8_t *p = guest_ptr_mut(rt, a1, 20);
        if (p) {
            uint32_t maj = 10, min = 0, bld = 19045, plat = 2;
            memcpy(p + 4, &maj, 4);
            memcpy(p + 8, &min, 4);
            memcpy(p + 12, &bld, 4);
            memcpy(p + 16, &plat, 4);
        }
        ret = 1;
    } else if (!strcmp(name, "GetTimeZoneInformation") || !strcmp(name, "GetDynamicTimeZoneInformation")) {
        if (a1) {
            uint8_t *p = guest_ptr_mut(rt, a1, 172);
            if (p) memset(p, 0, 172);
        }
        ret = 1; /* TIME_ZONE_ID_STANDARD */
    } else if (!strcmp(name, "GetStringTypeW")) {
        /* a1=dwInfoType, a2=lpSrcStr, a3=cchSrc, a4=lpCharType */
        int n = (int)(int32_t)a3;
        if (n < 0) {
            n = 0;
            while (n < 256) {
                const uint8_t *p = guest_ptr(rt, a2 + (uint64_t)n * 2, 2);
                if (!p || rd16(p) == 0) break;
                ++n;
            }
            ++n;
        }
        uint8_t *dp = guest_ptr_mut(rt, a4, (size_t)n * 2);
        if (dp) memset(dp, 0, (size_t)n * 2);
        ret = 1;
    } else if (!strcmp(name, "LCMapStringEx") || !strcmp(name, "LCMapStringW")) {
        ret = 0;
    } else if (!strcmp(name, "CryptAcquireContextW") || !strcmp(name, "CryptReleaseContext") ||
               !strcmp(name, "CoInitializeEx") || !strcmp(name, "CoUninitialize") ||
               !strcmp(name, "WSAStartup") || !strcmp(name, "WSACleanup")) {
        ret = (!strcmp(name, "WSAStartup") || !strcmp(name, "WSACleanup") || !strcmp(name, "CoInitializeEx")) ? 0 : 1;
    } else if (!strcmp(name, "CoGetContextToken")) {
        uint8_t *p = guest_ptr_mut(rt, a1, 8);
        if (p) wr64(p, 0);
        ret = UINT64_C(0x800401f0); /* CO_E_NOTINITIALIZED */
    } else if (!strcmp(name, "CoTaskMemAlloc")) {
        ret = s1_guest_alloc(rt, (size_t)a1 ? (size_t)a1 : 16, 1);
        s1_runtime_sync_cpu(rt, c);
    } else if (!strcmp(name, "CoTaskMemFree")) {
        ret = 0;
    } else if (!strcmp(name, "CoCreateInstance") || !strcmp(name, "CoCreateFreeThreadedMarshaler")) {
        ret = UINT64_C(0x80004001); /* E_NOTIMPL */
    } else if (!strcmp(name, "SHGetKnownFolderPath")) {
        /* a1=rfid, a2=dwFlags, a3=hToken, a4=PWSTR *ppszPath */
        const char *base = rt->data_dir[0] ? rt->data_dir : "/";
        char wdir[1024];
        posix_to_win_path(base, wdir, sizeof(wdir));
        size_t len = strlen(wdir);
        uint64_t buf = s1_guest_alloc(rt, (len + 1) * 2, 1);
        if (buf) {
            uint8_t *dp = (uint8_t *)(uintptr_t)buf;
            for (size_t i = 0; i <= len; ++i) wr16(dp + i * 2, (uint8_t)wdir[i]);
            s1_runtime_sync_cpu(rt, c);
            uint8_t *outp = guest_ptr_mut(rt, a4, 8);
            if (outp) wr64(outp, buf);
            ret = 0; /* S_OK */
        } else {
            ret = UINT64_C(0x8007000e); /* E_OUTOFMEMORY */
        }
    } else if (!strcmp(name, "SHGetFolderPathW")) {
        /* a1=hwnd, a2=csidl, a3=hToken, a4=dwFlags, [rsp+0x28]=pszPath */
        uint64_t dst = se_load(c, c->r[4] + 0x28, 8);
        const char *base = rt->data_dir[0] ? rt->data_dir : "/";
        char wdir[1024];
        posix_to_win_path(base, wdir, sizeof(wdir));
        size_t len = strlen(wdir);
        if (len > 259) len = 259;
        uint8_t *dp = dst ? guest_ptr_mut(rt, dst, (len + 1) * 2) : NULL;
        if (dp) {
            for (size_t i = 0; i < len; ++i) wr16(dp + i * 2, (uint8_t)wdir[i]);
            wr16(dp + len * 2, 0);
            ret = 0; /* S_OK */
        } else {
            ret = UINT64_C(0x80004005);
        }
    } else if (!strcmp(name, "FindFirstFileExW") || !strcmp(name, "FindFirstFileW")) {
        char path[1024];
        read_guest_utf16_as_utf8(rt, a1, path, sizeof(path));
        normalize_win_path(path);
        uint64_t fdata_addr = !strcmp(name, "FindFirstFileExW") ? a3 : a2;
        char dir_path[1024], pat[256];
        char *sl = strrchr(path, '/');
        if (sl) {
            size_t dlen = (size_t)(sl - path);
            if (dlen == 0) { strcpy(dir_path, "/"); }
            else {
                if (dlen >= sizeof(dir_path)) dlen = sizeof(dir_path) - 1;
                memcpy(dir_path, path, dlen);
                dir_path[dlen] = 0;
            }
            snprintf(pat, sizeof(pat), "%s", sl + 1);
        } else {
            snprintf(dir_path, sizeof(dir_path), "%s", rt->data_dir[0] ? rt->data_dir : ".");
            snprintf(pat, sizeof(pat), "%s", path);
        }
        if (!strcmp(pat, "*.*") || pat[0] == 0) strcpy(pat, "*");
        DIR *d = opendir(dir_path);
        ret = UINT64_C(0xffffffffffffffff);
        if (!d) {
            c->last_error = (errno == ENOENT) ? 3 : 2;
        } else {
            struct dirent *ent = NULL;
            int found = 0;
            while ((ent = readdir(d)) != NULL) {
                if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, "..")) continue;
                if (fnmatch(pat, ent->d_name, FNM_CASEFOLD) == 0) { found = 1; break; }
            }
            if (!found) {
                closedir(d);
                c->last_error = 2; /* ERROR_FILE_NOT_FOUND */
            } else {
                int h = alloc_handle(rt);
                if (h < 0) {
                    closedir(d);
                    c->last_error = 4;
                } else {
                    rt->handles[h].fd = -1;
                    rt->handles[h].kind = 4;
                    rt->handles[h].dir = d;
                    snprintf(rt->handles[h].find_pat, sizeof(rt->handles[h].find_pat), "%s", pat);
                    snprintf(rt->handles[h].path, sizeof(rt->handles[h].path), "%s", dir_path);
                    uint8_t *dp = guest_ptr_mut(rt, fdata_addr, 592);
                    if (dp) fill_win32_find_dataw(dp, dir_path, ent->d_name);
                    ret = (uint64_t)h;
                }
            }
        }
    } else if (!strcmp(name, "FindNextFileW")) {
        ret = 0;
        if (a1 >= 4 && a1 < S1_MAX_HANDLES && rt->handles[a1].used && rt->handles[a1].kind == 4 && rt->handles[a1].dir) {
            struct dirent *ent = NULL;
            while ((ent = readdir(rt->handles[a1].dir)) != NULL) {
                if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, "..")) continue;
                if (fnmatch(rt->handles[a1].find_pat, ent->d_name, FNM_CASEFOLD) == 0) {
                    uint8_t *dp = guest_ptr_mut(rt, a2, 592);
                    if (dp) fill_win32_find_dataw(dp, rt->handles[a1].path, ent->d_name);
                    ret = 1;
                    break;
                }
            }
            if (!ret) c->last_error = 18; /* ERROR_NO_MORE_FILES */
        } else {
            c->last_error = 18;
        }
    } else if (!strcmp(name, "FindClose")) {
        if (a1 >= 4 && a1 < S1_MAX_HANDLES && rt->handles[a1].used && rt->handles[a1].kind == 4) {
            if (rt->handles[a1].dir) { closedir(rt->handles[a1].dir); rt->handles[a1].dir = NULL; }
            rt->handles[a1].used = 0;
        }
        ret = 1;
    } else if (!strcmp(name, "SymInitialize") || !strcmp(name, "SymFromAddr")) {
        ret = 0;
    } else if (!strcmp(name, "GetLogicalDrives")) {
        ret = 4; /* C: */
    } else if (!strcmp(name, "FormatMessageW")) {
        ret = 0;
    } else if (!strcmp(name, "SleepConditionVariableCS") || !strcmp(name, "SleepConditionVariableSRW")) {
        ret = 1;
    } else if (strstr(name, "Baselib_DynamicLibrary_OpenUtf16")) {
        char mod[256];
        read_guest_utf16_as_utf8(rt, a1, mod, sizeof(mod));
        uint8_t *ep = a2 ? guest_ptr_mut(rt, a2, 16) : NULL;
        if (strstr(mod, "bcrypt") || strstr(mod, "BCrypt")) {
            if (ep) memset(ep, 0, 16);
            S1_SHIM_LOG("Baselib_DynamicLibrary_OpenUtf16('%s') -> 0xbc270000", mod);
            ret = UINT64_C(0xbc270000);
        } else if (strstr(mod, "steam_api")) {
            if (ep) memset(ep, 0, 16);
            S1_SHIM_LOG("Baselib_DynamicLibrary_OpenUtf16('%s') -> 0x57ea0000", mod);
            ret = UINT64_C(0x57ea0000);
        } else if (strstr(mod, "kernel32") || strstr(mod, "KERNEL32") || strstr(mod, "api-ms-win-core")) {
            if (ep) memset(ep, 0, 16);
            ret = UINT64_C(0x7ff100000000);
        } else if (strstr(mod, "ntdll") || strstr(mod, "NTDLL")) {
            if (ep) memset(ep, 0, 16);
            ret = UINT64_C(0x7ff100000001);
        } else if (strstr(mod, "shell32") || strstr(mod, "SHELL32") || strstr(mod, "advapi32") || strstr(mod, "user32")) {
            if (ep) memset(ep, 0, 16);
            ret = UINT64_C(0x7ff100000002);
        } else {
            if (ep) { uint32_t code = 0x01000000u; memcpy(ep, &code, 4); }
            ret = 0;
        }
    } else if (strstr(name, "Baselib_DynamicLibrary_GetFunction")) {
        char sym[256];
        read_guest_cstr(rt, a2, sym, sizeof(sym));
        uint8_t *ep = a3 ? guest_ptr_mut(rt, a3, 16) : NULL;
        uint64_t fn = 0;
        if (a1 == UINT64_C(0xbc270000) && strstr(sym, "BCryptGenRandom")) {
            fn = UINT64_C(0x7ff2bc270000);
        } else if (a1 == UINT64_C(0x57ea0000)) {
            fn = s1_steam_resolve_proc(sym);
        } else {
            fn = s1_resolve_win32_proc(a1, sym);
        }
        if (fn) {
            if (ep) memset(ep, 0, 16);
            ret = fn;
        } else {
            if (ep) { uint32_t code = 0x01000000u; memcpy(ep, &code, 4); }
            ret = 0;
        }
    } else if (strstr(name, "Baselib_DynamicLibrary_FromNativeHandle")) {
        uint8_t *ep = a2 ? guest_ptr_mut(rt, a2, 16) : NULL;
        if (ep) memset(ep, 0, 16);
        ret = a1;
    } else if (strstr(name, "Baselib_DynamicLibrary_Close") ||
               strstr(name, "Baselib_ErrorState_Explain")) {
        ret = 0;
    } else if (!strcmp(name, "CryptGenRandom")) {
        uint8_t *dp = guest_ptr_mut(rt, a3, (size_t)a2);
        if (dp) {
            int fd = open("/dev/urandom", O_RDONLY);
            if (fd >= 0) {
                (void)read(fd, dp, (size_t)a2);
                close(fd);
            }
        }
        ret = 1;
    } else if (!strcmp(name, "RtlCaptureContext")) {
        return se_seh_capture_context_import64(c);
    } else if (!strcmp(name, "RtlLookupFunctionEntry")) {
        return se_seh_lookup_function_entry_import64(c, &rt->unwind_img);
    } else if (!strcmp(name, "RtlVirtualUnwind")) {
        return se_seh_virtual_unwind_import64(c);
    } else if (!strcmp(name, "RtlPcToFileHeader")) {
        uint8_t *outp = guest_ptr_mut(rt, a2, 8);
        uint64_t base = (a1 >= rt->image_base && a1 < rt->image_base + rt->image_size) ? rt->image_base : 0;
        if (outp) wr64(outp, base);
        ret = base;
    } else if (!strcmp(name, "GetModuleFileNameW")) {
        char path[1024];
        snprintf(path, sizeof(path), "%s/../GameAssembly.dll", rt->data_dir);
        size_t len = strlen(path);
        uint32_t cap = (uint32_t)a3;
        size_t n = len + 1 < cap ? len : (cap ? cap - 1 : 0);
        uint8_t *dp = guest_ptr_mut(rt, a2, (n + 1) * 2);
        if (dp) {
            for (size_t i = 0; i < n; ++i) {
                uint16_t w = (uint8_t)path[i];
                memcpy(dp + i * 2, &w, 2);
            }
            uint16_t z = 0;
            memcpy(dp + n * 2, &z, 2);
        }
        ret = (uint64_t)n;
    } else if (!strcmp(name, "GetModuleFileNameA")) {
        char path[1024];
        snprintf(path, sizeof(path), "%s/../GameAssembly.dll", rt->data_dir);
        size_t n = strlen(path);
        if (n >= a3) n = a3 ? a3 - 1 : 0;
        uint8_t *dp = guest_ptr_mut(rt, a2, n + 1);
        if (dp) {
            memcpy(dp, path, n);
            dp[n] = 0;
        }
        ret = (uint64_t)n;
    } else if (!strcmp(name, "GetStartupInfoW")) {
        uint8_t *p = guest_ptr_mut(rt, a1, 104);
        if (p) {
            memset(p, 0, 104);
            uint32_t cb = 104;
            memcpy(p, &cb, 4);
        }
        ret = 0;
    } else if (!strcmp(name, "GetCommandLineA")) {
        ret = s1_guest_strdup(rt, "ScheduleI.exe");
        s1_runtime_sync_cpu(rt, c);
    } else if (!strcmp(name, "GetCommandLineW")) {
        uint64_t a = s1_guest_alloc(rt, 64, 1);
        const char *s = "ScheduleI.exe";
        uint8_t *dp = (uint8_t *)(uintptr_t)a;
        for (size_t i = 0; s[i]; ++i) {
            uint16_t w = (uint8_t)s[i];
            memcpy(dp + i * 2, &w, 2);
        }
        s1_runtime_sync_cpu(rt, c);
        ret = a;
    } else if (!strcmp(name, "GetEnvironmentStringsW")) {
        uint64_t a = s1_guest_alloc(rt, 16, 1);
        s1_runtime_sync_cpu(rt, c);
        ret = a;
    } else if (!strcmp(name, "FreeEnvironmentStringsW")) {
        ret = 1;
    } else if (!strcmp(name, "GetEnvironmentVariableW")) {
        char vname[128];
        read_guest_utf16_as_utf8(rt, a1, vname, sizeof(vname));
        if (!strcmp(vname, "USERPROFILE") || !strcmp(vname, "LOCALAPPDATA") ||
            !strcmp(vname, "APPDATA") || !strcmp(vname, "HOME") ||
            !strcmp(vname, "TEMP") || !strcmp(vname, "TMP")) {
            const char *base = rt->data_dir[0] ? rt->data_dir : "/";
            char wdir[1024];
            posix_to_win_path(base, wdir, sizeof(wdir));
            size_t len = strlen(wdir);
            uint32_t cap = (uint32_t)a3;
            if (a2 == 0 || cap <= len) {
                ret = (uint64_t)(len + 1);
            } else {
                uint8_t *dp = guest_ptr_mut(rt, a2, (len + 1) * 2);
                if (dp) {
                    for (size_t i = 0; i <= len; ++i) wr16(dp + i * 2, (uint8_t)wdir[i]);
                }
                ret = (uint64_t)len;
            }
        } else {
            c->last_error = 203; /* ERROR_ENVVAR_NOT_FOUND */
            ret = 0;
        }
    } else if (!strcmp(name, "SetEnvironmentVariableW")) {
        ret = 1;
    } else if (!strcmp(name, "GetStdHandle")) {
        ret = (a1 == UINT64_C(0xfffffff6)) ? 1 : (a1 == UINT64_C(0xfffffff5)) ? 2 : 3;
    } else if (!strcmp(name, "GetFileType")) {
        ret = (a1 >= 1 && a1 <= 3) ? 2 /* FILE_TYPE_CHAR */ : 1 /* FILE_TYPE_DISK */;
    } else if (!strcmp(name, "OutputDebugStringW")) {
        char msg[512];
        read_guest_utf16_as_utf8(rt, a1, msg, sizeof(msg));
        fprintf(stderr, "[OutputDebugStringW] %s\n", msg);
        ret = 0;
    }
    /* ---- Filesystem (needed for global-metadata.dat & SaveManager!) ---- */
    else if (!strcmp(name, "CreateFileW")) {
        char path[1024];
        read_guest_utf16_as_utf8(rt, a1, path, sizeof(path));
        normalize_win_path(path);
        uint32_t access = (uint32_t)a2;
        uint32_t disp = (uint32_t)se_load(c, c->r[4] + 0x28, 4);
        int flags = 0;
        int want_write = (access & 0x40000000u) || (access & 0x10000000u) || (access & 0x2u) || (access & 0x4u);
        int want_read = (access & 0x80000000u) || (access & 0x10000000u) || (access & 0x1u) || !want_write;
        if (want_read && want_write) flags = O_RDWR;
        else if (want_write) flags = O_WRONLY;
        else flags = O_RDONLY;
        if (disp == 1) flags |= O_CREAT | O_EXCL;        /* CREATE_NEW */
        else if (disp == 2) flags |= O_CREAT | O_TRUNC;  /* CREATE_ALWAYS */
        else if (disp == 4) flags |= O_CREAT;            /* OPEN_ALWAYS */
        else if (disp == 5) flags |= O_TRUNC;            /* TRUNCATE_EXISTING */
        int fd = open(path, flags, 0644);
        if (fd < 0 && errno == EISDIR) {
            fd = open(path, O_RDONLY | O_DIRECTORY);
        }
        if (fd < 0) {
            c->last_error = (errno == EEXIST) ? 80 : (errno == EACCES) ? 5 : (errno == ENOTDIR) ? 3 : 2;
            static int g_cf_fail = 0;
            if (++g_cf_fail <= 25) {
                S1_SHIM_LOG("CreateFileW FAIL '%s' (access=0x%x disp=%u errno=%d -> last_err=%u)", path, access, disp, errno, c->last_error);
            }
            ret = UINT64_C(0xffffffffffffffff);
        } else {
            int h = alloc_handle(rt);
            if (h < 0) {
                close(fd);
                ret = UINT64_C(0xffffffffffffffff);
            } else {
                rt->handles[h].fd = fd;
                rt->handles[h].kind = 1;
                snprintf(rt->handles[h].path, sizeof(rt->handles[h].path), "%s", path);
                ret = (uint64_t)h;
            }
        }
    } else if (!strcmp(name, "CreateDirectoryW")) {
        char path[1024];
        read_guest_utf16_as_utf8(rt, a1, path, sizeof(path));
        normalize_win_path(path);
        if (mkdir(path, 0755) == 0) {
            ret = 1;
        } else if (errno == EEXIST) {
            c->last_error = 183; /* ERROR_ALREADY_EXISTS */
            ret = 0;
        } else if (errno == ENOENT) {
            c->last_error = 3; /* ERROR_PATH_NOT_FOUND */
            ret = 0;
        } else {
            c->last_error = 5; /* ERROR_ACCESS_DENIED */
            ret = 0;
        }
    } else if (!strcmp(name, "RemoveDirectoryW")) {
        char path[1024];
        read_guest_utf16_as_utf8(rt, a1, path, sizeof(path));
        normalize_win_path(path);
        if (rmdir(path) == 0) ret = 1;
        else { c->last_error = (errno == ENOTEMPTY || errno == EEXIST) ? 145 : (errno == ENOENT) ? 2 : 5; ret = 0; }
    } else if (!strcmp(name, "DeleteFileW")) {
        char path[1024];
        read_guest_utf16_as_utf8(rt, a1, path, sizeof(path));
        normalize_win_path(path);
        if (unlink(path) == 0) ret = 1;
        else { c->last_error = (errno == ENOENT) ? 2 : (errno == EACCES) ? 5 : 2; ret = 0; }
    } else if (!strcmp(name, "MoveFileExW")) {
        char src[1024], dst[1024];
        read_guest_utf16_as_utf8(rt, a1, src, sizeof(src));
        read_guest_utf16_as_utf8(rt, a2, dst, sizeof(dst));
        normalize_win_path(src); normalize_win_path(dst);
        if (rename(src, dst) == 0) ret = 1;
        else { c->last_error = (errno == ENOENT) ? 2 : (errno == EEXIST) ? 183 : 5; ret = 0; }
    } else if (!strcmp(name, "ReplaceFileW")) {
        char dst[1024], src[1024], bak[1024];
        read_guest_utf16_as_utf8(rt, a1, dst, sizeof(dst));
        read_guest_utf16_as_utf8(rt, a2, src, sizeof(src));
        normalize_win_path(dst); normalize_win_path(src);
        if (a3) {
            read_guest_utf16_as_utf8(rt, a3, bak, sizeof(bak));
            normalize_win_path(bak);
            if (bak[0]) (void)rename(dst, bak);
        }
        if (rename(src, dst) == 0) ret = 1;
        else { c->last_error = (errno == ENOENT) ? 2 : 5; ret = 0; }
    } else if (!strcmp(name, "CopyFileExW")) {
        char src[1024], dst[1024];
        read_guest_utf16_as_utf8(rt, a1, src, sizeof(src));
        read_guest_utf16_as_utf8(rt, a2, dst, sizeof(dst));
        normalize_win_path(src); normalize_win_path(dst);
        int sfd = open(src, O_RDONLY);
        int dfd = (sfd >= 0) ? open(dst, O_WRONLY | O_CREAT | O_TRUNC, 0644) : -1;
        if (sfd >= 0 && dfd >= 0) {
            uint8_t tmpb[8192]; ssize_t n;
            while ((n = read(sfd, tmpb, sizeof(tmpb))) > 0) (void)write(dfd, tmpb, (size_t)n);
            close(dfd); close(sfd); ret = 1;
        } else {
            if (sfd >= 0) close(sfd);
            if (dfd >= 0) close(dfd);
            c->last_error = 2; ret = 0;
        }
    } else if (!strcmp(name, "FlushFileBuffers")) {
        if (a1 >= 4 && a1 < S1_MAX_HANDLES && rt->handles[a1].used && rt->handles[a1].fd >= 0) {
            (void)fsync(rt->handles[a1].fd);
        }
        ret = 1;
    } else if (!strcmp(name, "SetEndOfFile")) {
        ret = 0;
        if (a1 >= 4 && a1 < S1_MAX_HANDLES && rt->handles[a1].used && rt->handles[a1].fd >= 0) {
            off_t pos = lseek(rt->handles[a1].fd, 0, SEEK_CUR);
            if (pos >= 0 && ftruncate(rt->handles[a1].fd, pos) == 0) ret = 1;
        }
    } else if (!strcmp(name, "SetFileInformationByHandle")) {
        /* a1=hFile, a2=FileInformationClass (4=FileDispositionInfo), a3=lpFileInformation, a4=dwBufferSize */
        ret = 1;
        if (a2 == 4 && a1 >= 4 && a1 < S1_MAX_HANDLES && rt->handles[a1].used && a3) {
            const uint8_t *p = guest_ptr(rt, a3, 1);
            if (p && *p != 0 && rt->handles[a1].path[0]) {
                struct stat st;
                if (stat(rt->handles[a1].path, &st) == 0 && S_ISDIR(st.st_mode)) {
                    if (rmdir(rt->handles[a1].path) != 0) {
                        c->last_error = (errno == ENOTEMPTY) ? 145 : 5;
                        ret = 0;
                    }
                } else {
                    if (unlink(rt->handles[a1].path) != 0 && errno != ENOENT) {
                        c->last_error = 5;
                        ret = 0;
                    }
                }
            }
        }
    } else if (!strcmp(name, "SetFileAttributesW") || !strcmp(name, "DeleteVolumeMountPointW")) {
        ret = 1;
    } else if (!strcmp(name, "GetFileSizeEx")) {
        ret = 0;
        if (a1 < S1_MAX_HANDLES && rt->handles[a1].used && rt->handles[a1].fd >= 0) {
            struct stat st;
            if (fstat(rt->handles[a1].fd, &st) == 0) {
                uint8_t *p = guest_ptr_mut(rt, a2, 8);
                if (p) wr64(p, (uint64_t)st.st_size);
                ret = 1;
            }
        }
    } else if (!strcmp(name, "GetFileInformationByHandleEx")) {
        /* a1=hFile, a2=FileInformationClass (1=FileStandardInfo, 24 bytes), a3=lpBuf, a4=dwBufSize */
        ret = 0;
        if (a1 < S1_MAX_HANDLES && rt->handles[a1].used && rt->handles[a1].fd >= 0) {
            struct stat st;
            if (fstat(rt->handles[a1].fd, &st) == 0 && a2 == 1 && a4 >= 24) {
                uint8_t *p = guest_ptr_mut(rt, a3, 24);
                if (p) {
                    memset(p, 0, 24);
                    wr64(p + 0, (uint64_t)st.st_size); /* AllocationSize */
                    wr64(p + 8, (uint64_t)st.st_size); /* EndOfFile */
                    uint32_t links = 1;
                    memcpy(p + 16, &links, 4);
                    p[21] = S_ISDIR(st.st_mode) ? 1 : 0;
                    ret = 1;
                }
            }
        }
    } else if (!strcmp(name, "GetFileAttributesExW")) {
        char path[1024];
        read_guest_utf16_as_utf8(rt, a1, path, sizeof(path));
        normalize_win_path(path);
        struct stat st;
        if (stat(path, &st) == 0) {
            uint8_t *p = guest_ptr_mut(rt, a3, 36);
            if (p) {
                memset(p, 0, 36);
                uint32_t attr = S_ISDIR(st.st_mode) ? 0x10u : 0x80u;
                uint64_t ft_c = unix_to_filetime(st.st_ctime);
                uint64_t ft_a = unix_to_filetime(st.st_atime);
                uint64_t ft_w = unix_to_filetime(st.st_mtime);
                uint32_t hi = (uint32_t)((uint64_t)st.st_size >> 32);
                uint32_t lo = (uint32_t)(st.st_size & 0xffffffffu);
                memcpy(p + 0, &attr, 4);
                memcpy(p + 4, &ft_c, 8);
                memcpy(p + 12, &ft_a, 8);
                memcpy(p + 20, &ft_w, 8);
                memcpy(p + 28, &hi, 4);
                memcpy(p + 32, &lo, 4);
            }
            ret = 1;
        } else {
            c->last_error = 2;
            ret = 0;
        }
    } else if (!strcmp(name, "GetFileAttributesW")) {
        char path[1024];
        read_guest_utf16_as_utf8(rt, a1, path, sizeof(path));
        normalize_win_path(path);
        struct stat st;
        if (stat(path, &st) == 0) {
            ret = S_ISDIR(st.st_mode) ? 0x10u : 0x80u;
        } else {
            c->last_error = 2;
            ret = UINT64_C(0xffffffff);
        }
    } else if (!strcmp(name, "CreateFileMappingW")) {
        ret = 0;
        if (a1 < S1_MAX_HANDLES && rt->handles[a1].used && rt->handles[a1].fd >= 0) {
            struct stat st;
            if (fstat(rt->handles[a1].fd, &st) == 0) {
                int mh = alloc_handle(rt);
                if (mh >= 0) {
                    rt->handles[mh].fd = dup(rt->handles[a1].fd);
                    rt->handles[mh].kind = 2;
                    rt->handles[mh].map_size = (size_t)st.st_size;
                    snprintf(rt->handles[mh].path, sizeof(rt->handles[mh].path), "%s", rt->handles[a1].path);
                    ret = (uint64_t)mh;
                }
            }
        }
    } else if (!strcmp(name, "MapViewOfFile")) {
        ret = 0;
        if (a1 < S1_MAX_HANDLES && rt->handles[a1].used && rt->handles[a1].kind == 2) {
            size_t sz = rt->handles[a1].map_size;
            uint64_t buf = s1_guest_alloc(rt, sz, 0);
            if (buf) {
                lseek(rt->handles[a1].fd, 0, SEEK_SET);
                ssize_t got = 0;
                while ((size_t)got < sz) {
                    ssize_t r = read(rt->handles[a1].fd, (uint8_t *)(uintptr_t)buf + got, sz - (size_t)got);
                    if (r <= 0) break;
                    got += r;
                }
                rt->handles[a1].map_ptr = (void *)(uintptr_t)buf;
                s1_runtime_sync_cpu(rt, c);
                fprintf(stderr, "[s1_shim] MapViewOfFile('%s') -> 0x%llx (%zu bytes)\n",
                        rt->handles[a1].path, (unsigned long long)buf, sz);
                ret = buf;
            }
        }
    } else if (!strcmp(name, "UnmapViewOfFile")) {
        ret = 1;
    } else if (!strcmp(name, "ReadFile")) {
        ret = 0;
        if (a1 < S1_MAX_HANDLES && rt->handles[a1].used && rt->handles[a1].fd >= 0) {
            uint8_t *buf = guest_ptr_mut(rt, a2, (size_t)a3);
            if (buf) {
                ssize_t r = read(rt->handles[a1].fd, buf, (size_t)a3);
                if (r >= 0) {
                    uint8_t *gotp = guest_ptr_mut(rt, a4, 4);
                    if (gotp) {
                        uint32_t n = (uint32_t)r;
                        memcpy(gotp, &n, 4);
                    }
                    ret = 1;
                }
            }
        }
    } else if (!strcmp(name, "WriteFile")) {
        const uint8_t *buf = guest_ptr(rt, a2, (size_t)a3);
        uint32_t written = 0;
        if (buf && (a1 == 2 || a1 == 3)) {
            fwrite(buf, 1, (size_t)a3, stderr);
            written = (uint32_t)a3;
            ret = 1;
        } else if (buf && a1 >= 4 && a1 < S1_MAX_HANDLES && rt->handles[a1].used && rt->handles[a1].fd >= 0) {
            ssize_t w = write(rt->handles[a1].fd, buf, (size_t)a3);
            if (w >= 0) { written = (uint32_t)w; ret = 1; }
            else { c->last_error = 5; ret = 0; }
        } else {
            written = (uint32_t)a3;
            ret = 1;
        }
        uint8_t *gotp = guest_ptr_mut(rt, a4, 4);
        if (gotp) {
            memcpy(gotp, &written, 4);
        }
    } else if (!strcmp(name, "CloseHandle")) {
        if (a1 >= 4 && a1 < S1_MAX_HANDLES && rt->handles[a1].used) {
            if (rt->handles[a1].dir) {
                closedir(rt->handles[a1].dir);
                rt->handles[a1].dir = NULL;
            }
            if (rt->handles[a1].fd >= 0) close(rt->handles[a1].fd);
            rt->handles[a1].used = 0;
        }
        ret = 1;
    }
    /* ---- baselib.dll semaphores (real pthread condvar/mutex!) ---- */
    else if (strstr(name, "Baselib_SystemSemaphore_CreateInplace")) {
        pthread_mutex_lock(&rt->lock);
        uint64_t h = 0;
        for (int i = 1; i < S1_MAX_SEMS; ++i) {
            if (!rt->sems[i].used) {
                rt->sems[i].used = 1;
                rt->sems[i].count = 0;
                pthread_mutex_init(&rt->sems[i].mu, NULL);
                pthread_cond_init(&rt->sems[i].cv, NULL);
                h = (uint64_t)i;
                break;
            }
        }
        pthread_mutex_unlock(&rt->lock);
        ret = h;
    } else if (strstr(name, "Baselib_SystemSemaphore_Acquire")) {
        if (a1 >= 1 && a1 < S1_MAX_SEMS && rt->sems[a1].used) {
            S1Sem *s = &rt->sems[a1];
            pthread_mutex_lock(&s->mu);
            while (s->count <= 0) pthread_cond_wait(&s->cv, &s->mu);
            s->count--;
            pthread_mutex_unlock(&s->mu);
        }
        ret = 0;
    } else if (strstr(name, "Baselib_SystemSemaphore_Release")) {
        if (a1 >= 1 && a1 < S1_MAX_SEMS && rt->sems[a1].used) {
            S1Sem *s = &rt->sems[a1];
            int n = (int)(uint32_t)a2;
            if (n <= 0) n = 1;
            pthread_mutex_lock(&s->mu);
            s->count += n;
            pthread_cond_broadcast(&s->cv);
            pthread_mutex_unlock(&s->mu);
        }
        ret = 0;
    } else if (strstr(name, "Baselib_SystemSemaphore_TryAcquire")) {
        ret = 0;
        if (a1 >= 1 && a1 < S1_MAX_SEMS && rt->sems[a1].used) {
            S1Sem *s = &rt->sems[a1];
            pthread_mutex_lock(&s->mu);
            if (s->count > 0) { s->count--; ret = 1; }
            pthread_mutex_unlock(&s->mu);
        }
    } else if (strstr(name, "Baselib_SystemSemaphore_TryTimedAcquire")) {
        ret = 0;
        if (a1 >= 1 && a1 < S1_MAX_SEMS && rt->sems[a1].used) {
            S1Sem *s = &rt->sems[a1];
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            uint64_t ns = (uint64_t)ts.tv_nsec + (uint64_t)(uint32_t)a2 * 1000000ULL;
            ts.tv_sec += (time_t)(ns / 1000000000ULL);
            ts.tv_nsec = (long)(ns % 1000000000ULL);
            pthread_mutex_lock(&s->mu);
            while (s->count <= 0) {
                if (pthread_cond_timedwait(&s->cv, &s->mu, &ts) == ETIMEDOUT) break;
            }
            if (s->count > 0) { s->count--; ret = 1; }
            pthread_mutex_unlock(&s->mu);
        }
    } else if (strstr(name, "Baselib_SystemSemaphore_FreeInplace")) {
        if (a1 >= 1 && a1 < S1_MAX_SEMS && rt->sems[a1].used) {
            rt->sems[a1].used = 0;
        }
        ret = 0;
    }
    /* ---- Unimplemented import: fail loudly with exact symbol ---- */
    else {
        handled = 0;
    }

    if (!handled) {
        snprintf(rt->last_unimplemented_import, sizeof(rt->last_unimplemented_import),
                 "%s!%s", imp->dll, imp->name);
        S1_SHIM_LOG("UNIMPLEMENTED IMPORT: %s!%s (rcx=0x%llx rdx=0x%llx r8=0x%llx r9=0x%llx)",
                    imp->dll, imp->name,
                    (unsigned long long)a1, (unsigned long long)a2,
                    (unsigned long long)a3, (unsigned long long)a4);
        c->rip = S1_THUNK_BASE + (uint64_t)idx * 16;
        c->error = SE_TARGET;
        return SE_TARGET;
    }

    /* Win64 return: pop return address from guest stack */
    uint64_t ret_addr = se_load(c, c->r[4], 8);
    if (c->error) return c->error;
    c->r[4] += 8;
    c->r[0] = ret;
    c->rip = ret_addr;
    return SE_OK;
}

__attribute__((weak))
uint64_t s1_steam_resolve_proc(const char *name) {
    (void)name;
    return 0;
}

__attribute__((weak))
int s1_steam_dispatch(SeCpu *c, uint64_t target) {
    (void)c;
    (void)target;
    return -999;
}

__attribute__((weak))
int s1_invoke_native_icall(SeCpu *c, size_t idx) {
    (void)idx;
    c->error = SE_TARGET;
    return SE_TARGET;
}

__attribute__((weak))
int s1_dispatch_aot(SeCpu *c, uint64_t target) {
    (void)c;
    (void)target;
    return -999;
}

__attribute__((weak))
int s1_dispatch_extra(SeCpu *c, uint64_t target) {
    (void)c;
    (void)target;
    return -999;
}

__attribute__((weak))
int s1_dispatch_rt_extra(SeCpu *c, uint64_t target) {
    (void)c;
    (void)target;
    return -999;
}

__attribute__((weak))
int s1_dispatch_hot(SeCpu *c, uint64_t target) {
    (void)c;
    (void)target;
    return -999;
}

__attribute__((weak))
int s1_dispatch_gen(SeCpu *c, uint64_t target) {
    typedef int (*S1DispFn)(SeCpu *, uint64_t);
    static pthread_mutex_t shard_mu = PTHREAD_MUTEX_INITIALIZER;
    static int loaded = 0;
    static S1DispFn fns[4] = {0, 0, 0, 0};
    if (!loaded) {
        pthread_mutex_lock(&shard_mu);
        if (!loaded) {
            const char *libs[4] = {
                "libs1_aot_gen_0.so", "libs1_aot_gen_1.so",
                "libs1_aot_gen_2.so", "libs1_aot_gen_3.so"
            };
            const char *syms[4] = {
                "s1_dispatch_gen_0", "s1_dispatch_gen_1",
                "s1_dispatch_gen_2", "s1_dispatch_gen_3"
            };
            for (int i = 0; i < 4; ++i) {
                void *h = dlopen(libs[i], RTLD_NOW | RTLD_LOCAL);
                if (!h) {
                    char alt[256];
                    snprintf(alt, sizeof(alt), "./%s", libs[i]);
                    h = dlopen(alt, RTLD_NOW | RTLD_LOCAL);
                }
                if (h) {
                    fns[i] = (S1DispFn)dlsym(h, syms[i]);
                    S1_SHIM_LOG("Loaded AOT shard %s -> %p", libs[i], (void *)fns[i]);
                } else {
                    S1_SHIM_LOG("WARN: dlopen(%s) failed: %s", libs[i], dlerror() ? dlerror() : "?");
                }
            }
            loaded = 1;
        }
        pthread_mutex_unlock(&shard_mu);
    }
    for (int i = 0; i < 4; ++i) {
        if (fns[i]) {
            int rc = fns[i](c, target);
            if (rc != -999) return rc;
        }
    }
    return -999;
}

static int s1_dispatch_fast(SeCpu *c, uint64_t target);
int s1_dispatch_target(SeCpu *c, uint64_t target) { return s1_dispatch_fast(c, target); }
static void s1_lock_unwind_to(int base_n);

int s1_dispatch_untranslated(SeCpu *c, uint64_t target) {
    S1Runtime *rt = (S1Runtime *)c->platform_context;
    if (target == S1_RETURN_STOP) {
        c->rip = S1_RETURN_STOP;
        return SE_OK;
    }
#ifndef S1_LAZY_JIT
    /* Guard 0x18032cbb0 (pair_free(rcx, dl)) BEFORE shard dispatch: if rcx is NULL/low, return cleanly */
    if (target == UINT64_C(0x18032cbb0) && c->r[1] < UINT64_C(0x10000)) {
        static int g_guard_32cbb0 = 0;
        if (++g_guard_32cbb0 <= 3) {
            S1_SHIM_LOG("[guard] 0x18032cbb0 skipped NULL/low rcx=0x%llx dl=%u (#%d)",
                        (unsigned long long)c->r[1], (unsigned)(c->r[2] & 0xff), g_guard_32cbb0);
        }
        uint64_t ra = se_load(c, c->r[4], 8);
        if (c->error) return c->error;
        c->r[4] += 8; c->rip = ra;
        return SE_OK;
    }
    /* Secondary AOT managed gameplay table (O(log N) binary search, 41k+ funcs) */
    {
        int arc = s1_dispatch_aot(c, target);
        if (arc != -999) return arc;
    }
    /* Generic methods + .text custom-attribute/stub AOT table (O(log N) binary search, 52k+ funcs) */
    {
        int grc = s1_dispatch_gen(c, target);
        if (grc != -999) return grc;
    }
    /* Incremental lifted chunk table (boot invokers / switch cases / closures) */
    {
        int erc = s1_dispatch_extra(c, target);
        if (erc != -999) return erc;
    }
    /* Remaining libil2cpp runtime helpers (.text 0x180300000..end) */
    {
        int rrc = s1_dispatch_rt_extra(c, target);
        if (rrc != -999) return rrc;
    }
    /* Hot runtime leaf/closure targets */
    {
        int hrc = s1_dispatch_hot(c, target);
        if (hrc != -999) return hrc;
    }
    /* All lifted FH4 catch funclets (O(log N) binary search) */
    {
        extern int s1_dispatch_fh4_catch(SeCpu *c, uint64_t target);
        int frc = s1_dispatch_fh4_catch(c, target);
        if (frc != -999) return frc;
    }
    /* Fast incremental hot2 table */
    {
        extern int s1_dispatch_hot2(SeCpu *c, uint64_t target);
        int h2rc = s1_dispatch_hot2(c, target);
        if (h2rc != -999) return h2rc;
    }
    /* Fast incremental hot3 table (System.IO + Save/Load FH4 continuations) */
    {
        extern int s1_dispatch_hot3(SeCpu *c, uint64_t target);
        int h3rc = s1_dispatch_hot3(c, target);
        if (h3rc != -999) return h3rc;
    }
    /* Fast incremental hot4 table (switch targets + hot gameplay continuations) */
    {
        extern int s1_dispatch_hot4(SeCpu *c, uint64_t target);
        int h4rc = s1_dispatch_hot4(c, target);
        if (h4rc != -999) return h4rc;
    }
    /* Fast incremental hot5 table (post-EH return continuations) */
    {
        extern int s1_dispatch_hot5(SeCpu *c, uint64_t target);
        int h5rc = s1_dispatch_hot5(c, target);
        if (h5rc != -999) return h5rc;
    }
    /* Fast incremental hot6 table (Main.unity URP render loop + LoadManager/FishNet FH4 continuations) */
    {
        extern int s1_dispatch_hot6(SeCpu *c, uint64_t target);
        int h6rc = s1_dispatch_hot6(c, target);
        if (h6rc != -999) return h6rc;
    }
    /* Fast incremental hot7 table (SaveManager/ISaveable/Persistence/Loaders FH4 catch continuations) */
    {
        extern int s1_dispatch_hot7(SeCpu *c, uint64_t target);
        int h7rc = s1_dispatch_hot7(c, target);
        if (h7rc != -999) return h7rc;
    }
    /* Complete missing direct callees + all FH4 catch continuations (O(log N) binary search) */
    {
        extern int s1_dispatch_callees(SeCpu *c, uint64_t target);
        int crc = s1_dispatch_callees(c, target);
        if (crc != -999) return crc;
    }
#endif
    /* BCrypt.dll!BCryptGenRandom(hAlg, pbBuffer=rdx, cbBuffer=r8d, dwFlags=r9d) -> STATUS_SUCCESS */
    if (target == UINT64_C(0x7ff2bc270000)) {
        uint64_t buf = c->r[2];
        uint32_t len = (uint32_t)c->r[8];
        if (buf && len > 0) {
            uint8_t *p = guest_ptr_mut(rt, buf, len);
            if (!p) { c->error = SE_MEMORY; return SE_MEMORY; }
            int fd = open("/dev/urandom", O_RDONLY);
            if (fd >= 0) {
                size_t got = 0;
                while (got < len) {
                    ssize_t r = read(fd, p + got, len - got);
                    if (r <= 0) break;
                    got += (size_t)r;
                }
                close(fd);
            } else {
                for (uint32_t i = 0; i < len; ++i) p[i] = (uint8_t)((i * 131 + 17) & 0xff);
            }
        }
        uint64_t ra = se_load(c, c->r[4], 8);
        if (c->error) return c->error;
        c->r[4] += 8; c->r[0] = 0; c->rip = ra;
        return SE_OK;
    }
    /* ntdll.dll!NtQueryDirectoryFile(hFile=rcx, Event=rdx, Apc=r8, ApcCtx=r9,
     *   [rsp+0x28]=IoStatusBlock, [rsp+0x30]=FileInfo, [rsp+0x38]=Length,
     *   [rsp+0x40]=InfoClass, [rsp+0x48]=ReturnSingle, [rsp+0x50]=FileName, [rsp+0x58]=RestartScan) */
    if (target == UINT64_C(0x7ff270000001)) {
        uint64_t h = c->r[1];
        uint64_t iosb_addr = se_load(c, c->r[4] + 0x28, 8);
        uint64_t buf_addr  = se_load(c, c->r[4] + 0x30, 8);
        uint32_t buf_len   = (uint32_t)se_load(c, c->r[4] + 0x38, 4);
        uint32_t info_cls  = (uint32_t)se_load(c, c->r[4] + 0x40, 4);
        uint8_t  single    = (uint8_t)se_load(c, c->r[4] + 0x48, 1);
        uint64_t fname_va  = se_load(c, c->r[4] + 0x50, 8);
        uint8_t  restart   = (uint8_t)se_load(c, c->r[4] + 0x58, 1);
        uint32_t ntstatus  = 0xC0000008u; /* STATUS_INVALID_HANDLE */
        uint64_t written   = 0;
        if (h >= 4 && h < S1_MAX_HANDLES && rt->handles[h].used) {
            int first_scan = (!rt->handles[h].dir || restart);
            if (!rt->handles[h].dir) {
                rt->handles[h].dir = opendir(rt->handles[h].path);
                rt->handles[h].find_pat[0] = 0;
            } else if (restart) {
                rewinddir(rt->handles[h].dir);
            }
            if (first_scan && fname_va) {
                const uint8_t *un = guest_ptr(rt, fname_va, 16);
                if (un) {
                    uint16_t len_b = rd16(un + 0);
                    uint64_t bva   = rd64(un + 8);
                    size_t chars = len_b / 2, ppos = 0;
                    char pat[256] = {0};
                    for (size_t i = 0; i < chars && ppos + 4 < sizeof(pat); ++i) {
                        const uint8_t *cp = guest_ptr(rt, bva + i * 2, 2);
                        if (!cp) break;
                        uint16_t w = rd16(cp);
                        if (w == 0) break;
                        /* Map NT DOS wildcards: < -> *, > -> ?, " -> . */
                        if (w == '<') w = '*';
                        else if (w == '>') w = '?';
                        else if (w == '"') w = '.';
                        if (w < 0x80) pat[ppos++] = (char)w;
                        else if (w < 0x800) {
                            pat[ppos++] = (char)(0xC0 | (w >> 6));
                            pat[ppos++] = (char)(0x80 | (w & 0x3F));
                        } else {
                            pat[ppos++] = (char)(0xE0 | (w >> 12));
                            pat[ppos++] = (char)(0x80 | ((w >> 6) & 0x3F));
                            pat[ppos++] = (char)(0x80 | (w & 0x3F));
                        }
                    }
                    pat[ppos] = 0;
                    if (!strcmp(pat, "*") || !strcmp(pat, "*.*")) pat[0] = 0;
                    snprintf(rt->handles[h].find_pat, sizeof(rt->handles[h].find_pat), "%s", pat);
                }
            }
            if (!rt->handles[h].dir) {
                ntstatus = 0xC000000Fu; /* STATUS_NO_SUCH_FILE */
            } else {
                uint8_t *buf = guest_ptr_mut(rt, buf_addr, buf_len);
                uint32_t hdr_sz = (info_cls == 1) ? 64u :
                                  (info_cls == 2) ? 68u :
                                  (info_cls == 3) ? 94u :
                                  (info_cls == 37) ? 104u :
                                  (info_cls == 38) ? 80u : 68u;
                uint32_t pos = 0, prev_off = 0, count = 0;
                struct dirent *ent;
                while (buf) {
                    long before = telldir(rt->handles[h].dir);
                    ent = readdir(rt->handles[h].dir);
                    if (!ent) break;
                    if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, "..")) continue;
                    if (rt->handles[h].find_pat[0] &&
                        fnmatch(rt->handles[h].find_pat, ent->d_name, FNM_CASEFOLD) != 0) {
                        continue;
                    }
                    size_t wlen = utf8_to_utf16_le(ent->d_name, NULL, 0, 0);
                    uint32_t nbytes = (uint32_t)(wlen * 2);
                    uint32_t rec_sz = (hdr_sz + nbytes + 7u) & ~7u;
                    if (pos + rec_sz > buf_len) {
                        if (before >= 0) seekdir(rt->handles[h].dir, before);
                        if (count == 0) { ntstatus = 0xC0000023u; /* STATUS_BUFFER_TOO_SMALL */ }
                        break;
                    }
                    if (count > 0) {
                        uint32_t delta = pos - prev_off;
                        memcpy(buf + prev_off, &delta, 4);
                    }
                    memset(buf + pos, 0, rec_sz);
                    char full[1536];
                    snprintf(full, sizeof(full), "%s/%s", rt->handles[h].path, ent->d_name);
                    struct stat st;
                    uint32_t attr = 0x80u;
                    uint64_t fsz = 0;
                    uint64_t ft_c = 0, ft_a = 0, ft_w = 0;
                    if (stat(full, &st) == 0) {
                        if (S_ISDIR(st.st_mode)) attr = 0x10u;
                        else fsz = (uint64_t)st.st_size;
                        ft_c = unix_to_filetime(st.st_ctime);
                        ft_a = unix_to_filetime(st.st_atime);
                        ft_w = unix_to_filetime(st.st_mtime);
                    }
                    memcpy(buf + pos + 8,  &ft_c, 8);
                    memcpy(buf + pos + 16, &ft_a, 8);
                    memcpy(buf + pos + 24, &ft_w, 8);
                    memcpy(buf + pos + 32, &ft_w, 8);
                    memcpy(buf + pos + 40, &fsz, 8);
                    memcpy(buf + pos + 48, &fsz, 8);
                    memcpy(buf + pos + 56, &attr, 4);
                    memcpy(buf + pos + 60, &nbytes, 4);
                    utf8_to_utf16_le(ent->d_name, buf + pos + hdr_sz, wlen, 0);
                    prev_off = pos;
                    pos += rec_sz;
                    count++;
                    if (single) break;
                }
                if (count > 0) {
                    ntstatus = 0; /* STATUS_SUCCESS */
                    written = pos;
                } else if (ntstatus != 0xC0000023u) {
                    ntstatus = 0x80000006u; /* STATUS_NO_MORE_FILES */
                    written = 0;
                }
            }
        }
        if (iosb_addr) {
            uint8_t *ip = guest_ptr_mut(rt, iosb_addr, 16);
            if (ip) {
                uint64_t st64 = (uint64_t)ntstatus;
                memcpy(ip, &st64, 8);
                memcpy(ip + 8, &written, 8);
            }
        }
        uint64_t ra = se_load(c, c->r[4], 8);
        if (c->error) return c->error;
        c->r[4] += 8; c->r[0] = (uint64_t)ntstatus; c->rip = ra;
        return SE_OK;
    }
    /* ntdll.dll!RtlNtStatusToDosError(NTSTATUS status) */
    if (target == UINT64_C(0x7ff270000002)) {
        uint32_t st = (uint32_t)c->r[1];
        uint32_t dos = 0;
        if (st == 0) dos = 0;
        else if (st == 0x80000006u) dos = 18; /* ERROR_NO_MORE_FILES */
        else if (st == 0xC000000Fu) dos = 2;  /* ERROR_FILE_NOT_FOUND */
        else if (st == 0xC000003Au) dos = 3;  /* ERROR_PATH_NOT_FOUND */
        else if (st == 0xC0000022u) dos = 5;  /* ERROR_ACCESS_DENIED */
        else dos = 1;
        uint64_t ra = se_load(c, c->r[4], 8);
        if (c->error) return c->error;
        c->r[4] += 8; c->r[0] = dos; c->rip = ra;
        return SE_OK;
    }
    /* ntdll.dll!NtCreateFile(FileHandle=rcx, DesiredAccess=rdx, ObjectAttributes=r8, IoStatusBlock=r9, ...) */
    if (target == UINT64_C(0x7ff270000003)) {
        uint64_t out_h_addr = c->r[1];
        uint32_t access     = (uint32_t)c->r[2];
        uint64_t oa_addr    = c->r[8];
        uint64_t iosb_addr  = c->r[9];
        uint32_t disp       = (uint32_t)se_load(c, c->r[4] + 0x40, 4);
        uint32_t ntstatus   = 0xC000000Du; /* STATUS_INVALID_PARAMETER */
        uint64_t h_out      = 0;
        const uint8_t *oa = oa_addr ? guest_ptr(rt, oa_addr, 24) : NULL;
        if (oa) {
            uint64_t root_dir = rd64(oa + 8);
            uint64_t un_addr  = rd64(oa + 16);
            char sub[1024] = {0};
            if (un_addr) {
                const uint8_t *un = guest_ptr(rt, un_addr, 16);
                if (un) {
                    uint16_t len_b = rd16(un + 0);
                    uint64_t bva   = rd64(un + 8);
                    size_t chars = len_b / 2;
                    size_t pos = 0;
                    for (size_t i = 0; i < chars && pos + 4 < sizeof(sub); ++i) {
                        const uint8_t *cp = guest_ptr(rt, bva + i * 2, 2);
                        if (!cp) break;
                        uint16_t w = rd16(cp);
                        if (w == 0) break;
                        if (w == '\\') w = '/';
                        if (w < 0x80) {
                            sub[pos++] = (char)w;
                        } else if (w < 0x800) {
                            sub[pos++] = (char)(0xC0 | (w >> 6));
                            sub[pos++] = (char)(0x80 | (w & 0x3F));
                        } else {
                            sub[pos++] = (char)(0xE0 | (w >> 12));
                            sub[pos++] = (char)(0x80 | ((w >> 6) & 0x3F));
                            sub[pos++] = (char)(0x80 | (w & 0x3F));
                        }
                    }
                    sub[pos] = 0;
                }
            }
            char full[1536];
            if (root_dir >= 4 && root_dir < S1_MAX_HANDLES && rt->handles[root_dir].used) {
                if (sub[0]) snprintf(full, sizeof(full), "%s/%s", rt->handles[root_dir].path, sub);
                else snprintf(full, sizeof(full), "%s", rt->handles[root_dir].path);
            } else {
                const char *sp = sub;
                if (!strncmp(sp, "/\?\?/", 4)) sp += 4;
                snprintf(full, sizeof(full), "%s", sp);
            }
            normalize_win_path(full);
            int flags = O_RDONLY;
            int want_w = (access & 0x40000000u) || (access & 0x10000000u) || (access & 0x2u);
            if (disp == 2) flags = (want_w ? O_RDWR : O_RDONLY) | O_CREAT | O_EXCL;
            else if (disp == 3) flags = (want_w ? O_RDWR : O_RDONLY) | O_CREAT;
            else if (disp == 5) flags = (want_w ? O_RDWR : O_RDONLY) | O_CREAT | O_TRUNC;
            else if (want_w) flags = O_RDWR;
            int fd = open(full, flags, 0644);
            if (fd < 0 && errno == EISDIR) {
                fd = open(full, O_RDONLY | O_DIRECTORY);
            }
            if (fd < 0) {
                ntstatus = (errno == ENOENT) ? 0xC000000Fu : (errno == ENOTDIR) ? 0xC000003Au : 0xC0000022u;
            } else {
                int h = alloc_handle(rt);
                if (h < 0) {
                    close(fd);
                    ntstatus = 0xC0000017u;
                } else {
                    rt->handles[h].fd = fd;
                    rt->handles[h].kind = 1;
                    snprintf(rt->handles[h].path, sizeof(rt->handles[h].path), "%s", full);
                    h_out = (uint64_t)h;
                    ntstatus = 0; /* STATUS_SUCCESS */
                }
            }
        }
        if (out_h_addr) {
            uint8_t *hp = guest_ptr_mut(rt, out_h_addr, 8);
            if (hp) wr64(hp, h_out);
        }
        if (iosb_addr) {
            uint8_t *ip = guest_ptr_mut(rt, iosb_addr, 16);
            if (ip) {
                uint64_t st64 = (uint64_t)ntstatus;
                uint64_t info = (ntstatus == 0) ? 1 : 0;
                memcpy(ip, &st64, 8);
                memcpy(ip + 8, &info, 8);
            }
        }
        uint64_t ra = se_load(c, c->r[4], 8);
        if (c->error) return c->error;
        c->r[4] += 8; c->r[0] = (uint64_t)ntstatus; c->rip = ra;
        return SE_OK;
    }
#ifndef S1_LAZY_JIT
    /* MSVC CFG _guard_dispatch_icall_nop (0x180416480: jmp rax) */
    if (target == UINT64_C(0x180416480)) {
        return s1_dispatch_fast(c, c->r[0]);
    }
    /* SSE4.1 CRT math leaf helpers: floor/floorf/ceil/ceilf */
    if (target == UINT64_C(0x180405260) || target == UINT64_C(0x180405280)) {
        double v = 0.0;
        memcpy(&v, c->xmm[0], 8);
        v = (target == UINT64_C(0x180405260)) ? floor(v) : ceil(v);
        memcpy(c->xmm[0], &v, 8);
        uint64_t ra = se_load(c, c->r[4], 8);
        if (c->error) return c->error;
        c->r[4] += 8;
        c->rip = ra;
        return SE_OK;
    }
    if (target == UINT64_C(0x180405270) || target == UINT64_C(0x180405290)) {
        float v = 0.0f;
        memcpy(&v, c->xmm[0], 4);
        v = (target == UINT64_C(0x180405270)) ? floorf(v) : ceilf(v);
        memcpy(c->xmm[0], &v, 4);
        uint64_t ra = se_load(c, c->r[4], 8);
        if (c->error) return c->error;
        c->r[4] += 8;
        c->rip = ra;
        return SE_OK;
    }
    /* MSVC CRT powf(float x, float y) (0x1803ea7b0: SSE2/AVX math helper using cvtpd2dq) */
    if (target == UINT64_C(0x1803ea7b0)) {
        float x = 0.0f, y = 0.0f;
        memcpy(&x, c->xmm[0], 4);
        memcpy(&y, c->xmm[1], 4);
        float r = powf(x, y);
        memset(c->xmm[0], 0, 16);
        memcpy(c->xmm[0], &r, 4);
        uint64_t ra = se_load(c, c->r[4], 8);
        if (c->error) return c->error;
        c->r[4] += 8;
        c->rip = ra;
        return SE_OK;
    }
    /* MSVC CRT fmod(double x, double y) (0x1803edda0) */
    if (target == UINT64_C(0x1803edda0)) {
        double x = 0.0, y = 0.0;
        memcpy(&x, c->xmm[0], 8);
        memcpy(&y, c->xmm[1], 8);
        double r = fmod(x, y);
        memset(c->xmm[0], 0, 16);
        memcpy(c->xmm[0], &r, 8);
        uint64_t ra = se_load(c, c->r[4], 8);
        if (c->error) return c->error;
        c->r[4] += 8;
        c->rip = ra;
        return SE_OK;
    }
    /* MSVC CRT expf(float x) (0x1803edad0: SSE2 cvtpd2dq math helper used by WeatherEffectController::UpdateAudio) */
    if (target == UINT64_C(0x1803edad0)) {
        float x = 0.0f;
        memcpy(&x, c->xmm[0], 4);
        float r = expf(x);
        memset(c->xmm[0], 0, 16);
        memcpy(c->xmm[0], &r, 4);
        uint64_t ra = se_load(c, c->r[4], 8);
        if (c->error) return c->error;
        c->r[4] += 8;
        c->rip = ra;
        return SE_OK;
    }
    /* MSVC CRT exp(double x) (0x1803ee2b0: SSE2 cvttpd2dq math helper) */
    if (target == UINT64_C(0x1803ee2b0)) {
        double x = 0.0;
        memcpy(&x, c->xmm[0], 8);
        double r = exp(x);
        memset(c->xmm[0], 0, 16);
        memcpy(c->xmm[0], &r, 8);
        uint64_t ra = se_load(c, c->r[4], 8);
        if (c->error) return c->error;
        c->r[4] += 8;
        c->rip = ra;
        return SE_OK;
    }
    /* MSVC SSE2 strchr (0x1803e4220) */
    if (target == UINT64_C(0x1803e4220)) {
        uint64_t p = c->r[1];
        uint8_t ch = (uint8_t)(c->r[2] & 0xff);
        uint64_t found = 0;
        for (size_t k = 0; k < 65536; ++k) {
            const uint8_t *bp = guest_ptr(rt, p + k, 1);
            if (!bp) break;
            if (*bp == ch) { found = p + k; break; }
            if (*bp == 0) break;
        }
        uint64_t ra = se_load(c, c->r[4], 8);
        if (c->error) return c->error;
        c->r[0] = found;
        c->r[4] += 8;
        c->rip = ra;
        return SE_OK;
    }
    /* Tiny leaf constant return (0x1802453a0: mov eax, 9; ret) */
    if (target == UINT64_C(0x1802453a0)) {
        uint64_t ra = se_load(c, c->r[4], 8);
        if (c->error) return c->error;
        c->r[0] = 9;
        c->r[4] += 8;
        c->rip = ra;
        return SE_OK;
    }
    /* Exact 78-byte static bool getter (0x181ab5640..0x181ab568e):
     *   if (![0x183c03f21]) { il2cpp_codegen_initialize_runtime_metadata(0x18399a700); [0x183c03f21]=1; }
     *   Il2CppClass *k = *(Il2CppClass**)0x18399a700;
     *   if (*(uint32_t*)(k + 0xe0) == 0) { il2cpp_runtime_class_init(k); k = *(Il2CppClass**)0x18399a700; }
     *   return *(uint8_t*)(*(uint64_t*)(k + 0xb8));
     */
    if (target == UINT64_C(0x181ab5640)) {
        uint64_t ra = se_load(c, c->r[4], 8);
        if (c->error) return c->error;
        uint8_t flag = (uint8_t)se_load(c, UINT64_C(0x183c03f21), 1);
        if (c->error) return c->error;
        if (!flag) {
            uint64_t sub_rax = 0;
            int irc = s1_call_win64(rt, UINT64_C(0x1803178a0), UINT64_C(0x18399a700), 0, 0, 0, &sub_rax, NULL);
            if (irc != SE_OK) { c->error = irc; return irc; }
            se_store(c, UINT64_C(0x183c03f21), 1, 1);
            if (c->error) return c->error;
        }
        s1_runtime_sync_cpu(rt, c);
        uint64_t klass = se_load(c, UINT64_C(0x18399a700), 8);
        if (c->error) return c->error;
        uint32_t cctor_done = (uint32_t)se_load(c, klass + 0xe0, 4);
        if (c->error) return c->error;
        if (cctor_done == 0) {
            uint64_t sub_rax = 0;
            int irc = s1_call_win64(rt, UINT64_C(0x180317c30), klass, 0, 0, 0, &sub_rax, NULL);
            if (irc != SE_OK) { c->error = irc; return irc; }
            s1_runtime_sync_cpu(rt, c);
            klass = se_load(c, UINT64_C(0x18399a700), 8);
            if (c->error) return c->error;
        }
        uint64_t sf = se_load(c, klass + 0xb8, 8);
        if (c->error) return c->error;
        uint64_t val = sf ? (uint8_t)se_load(c, sf, 1) : 0;
        if (c->error) return c->error;
        c->r[0] = val;
        c->r[4] += 8;
        c->rip = ra;
        return SE_OK;
    }
    /* MSVC _setjmp / __intrinsic_setjmpex (0x1804164d0): save Win64 _JUMP_BUFFER + return 0 */
    if (target == UINT64_C(0x1804164d0)) {
        uint64_t jb = c->r[1];
        uint64_t ra = se_load(c, c->r[4], 8);
        if (c->error) return c->error;
        uint8_t *p = guest_ptr_mut(rt, jb, 0x100);
        if (!p) { c->error = SE_MEMORY; return SE_MEMORY; }
        wr64(p + 0x00, c->r[2]);          /* Frame */
        wr64(p + 0x08, c->r[3]);          /* Rbx */
        wr64(p + 0x10, c->r[4] + 8);      /* Rsp */
        wr64(p + 0x18, c->r[5]);          /* Rbp */
        wr64(p + 0x20, c->r[6]);          /* Rsi */
        wr64(p + 0x28, c->r[7]);          /* Rdi */
        wr64(p + 0x30, c->r[12]);         /* R12 */
        wr64(p + 0x38, c->r[13]);         /* R13 */
        wr64(p + 0x40, c->r[14]);         /* R14 */
        wr64(p + 0x48, c->r[15]);         /* R15 */
        wr64(p + 0x50, ra);               /* Rip */
        uint32_t mx = c->mxcsr; uint16_t cw = 0x027f;
        memcpy(p + 0x58, &mx, 4);
        memcpy(p + 0x5c, &cw, 2);
        for (int i = 0; i < 10; ++i) memcpy(p + 0x60 + i * 16, c->xmm[6 + i], 16);
        c->r[4] += 8; c->r[0] = 0; c->rip = ra;
        return SE_OK;
    }
    /* Guard 0x18032cbb0 (pair_free(rcx, dl)): if rcx is NULL/low or invalid, return cleanly instead of SE_MEMORY */
    if (target == UINT64_C(0x18032cbb0)) {
        if (c->r[1] < UINT64_C(0x10000)) {
            S1_SHIM_LOG("[guard] 0x18032cbb0 skipped NULL/low rcx=0x%llx dl=%u",
                        (unsigned long long)c->r[1], (unsigned)(c->r[2] & 0xff));
            uint64_t ra = se_load(c, c->r[4], 8);
            if (c->error) return c->error;
            c->r[4] += 8; c->rip = ra;
            return SE_OK;
        }
    }
    /* s_Il2CppCodegenRegistration (0x18014ddd0): lea r8/rdx/rcx + jmp 0x180317bd0 -> 0x180384950 */
    if (target == UINT64_C(0x18014ddd0)) {
        c->r[8] = UINT64_C(0x18014ddd7) + UINT64_C(0x2dc6471);
        c->r[2] = UINT64_C(0x18014ddde) + UINT64_C(0x32f5342);
        c->r[1] = UINT64_C(0x18014dde5) + UINT64_C(0x2dc63db);
        return s1_dispatch_lifted(c, UINT64_C(0x180384950));
    }
    /* Verified MSVC CRT AVX-gated memory/string intrinsics in GameAssembly.dll */
    if (target == UINT64_C(0x1804165b0)) { /* memset(rcx=dst, dl=val, r8=n) -> rcx */
        uint64_t dst = c->r[1], n = c->r[8];
        uint8_t val = (uint8_t)c->r[2];
        if (n > 0) {
            uint8_t *p = guest_ptr_mut(rt, dst, (size_t)n);
            if (!p) { c->error = SE_MEMORY; return SE_MEMORY; }
            memset(p, val, (size_t)n);
        }
        uint64_t ra = se_load(c, c->r[4], 8);
        if (c->error) return c->error;
        c->r[4] += 8; c->r[0] = dst; c->rip = ra;
        return SE_OK;
    }
    if (target == UINT64_C(0x1803d7df0)) { /* BoehmGC table init that tail-jumps into memset(0x183c1c400, flag?1:0, 0x1000) */
        uint32_t flag = (uint32_t)se_load(c, UINT64_C(0x1803d7dfb) + UINT64_C(0x3821709), 4);
        uint8_t *p = guest_ptr_mut(rt, UINT64_C(0x1803d7e02) + UINT64_C(0x38445fe), 0x1000);
        if (!p) { c->error = SE_MEMORY; return SE_MEMORY; }
        memset(p, flag ? 1 : 0, 0x1000);
        if (!flag) se_store(c, UINT64_C(0x1803d7e27) + UINT64_C(0x383f5a9), 0, 8);
        uint64_t ra = se_load(c, c->r[4], 8);
        if (c->error) return c->error;
        c->r[4] += 8; c->r[0] = UINT64_C(0x1803d7e02) + UINT64_C(0x38445fe); c->rip = ra;
        return SE_OK;
    }
    if (target == UINT64_C(0x180416970)) { /* memmove/memcpy(rcx=dst, rdx=src, r8=n) -> rcx */
        uint64_t dst = c->r[1], src = c->r[2], n = c->r[8];
        if (n > 0) {
            uint8_t *dp = guest_ptr_mut(rt, dst, (size_t)n);
            const uint8_t *sp = guest_ptr(rt, src, (size_t)n);
            if (!dp || !sp) { c->error = SE_MEMORY; return SE_MEMORY; }
            memmove(dp, sp, (size_t)n);
        }
        uint64_t ra = se_load(c, c->r[4], 8);
        if (c->error) return c->error;
        c->r[4] += 8; c->r[0] = dst; c->rip = ra;
        return SE_OK;
    }
    if (target == UINT64_C(0x1803f8e10)) { /* wcslen(rcx=s) -> len */
        uint64_t s = c->r[1], n = 0;
        while (n < 65536) {
            const uint8_t *p = guest_ptr(rt, s + n * 2, 2);
            if (!p || rd16(p) == 0) break;
            ++n;
        }
        uint64_t ra = se_load(c, c->r[4], 8);
        if (c->error) return c->error;
        c->r[4] += 8; c->r[0] = n; c->rip = ra;
        return SE_OK;
    }
    if (target == UINT64_C(0x1803f8c80)) { /* wcsnlen(rcx=s, rdx=max) -> len */
        uint64_t s = c->r[1], mx = c->r[2], n = 0;
        while (n < mx && n < 65536) {
            const uint8_t *p = guest_ptr(rt, s + n * 2, 2);
            if (!p || rd16(p) == 0) break;
            ++n;
        }
        uint64_t ra = se_load(c, c->r[4], 8);
        if (c->error) return c->error;
        c->r[4] += 8; c->r[0] = n; c->rip = ra;
        return SE_OK;
    }
    /* UnityEngine.Matrix4x4::set_Item(rcx=this, edx=idx 0..15, xmm2=float) */
    if (target == UINT64_C(0x182b64ec0)) {
        uint32_t idx = (uint32_t)c->r[2];
        if (idx <= 15u) {
            uint32_t bits = 0;
            memcpy(&bits, c->xmm[2], 4);
            se_store(c, c->r[1] + (uint64_t)idx * 4u, bits, 4);
            if (c->error) return c->error;
            uint64_t ra = se_load(c, c->r[4], 8);
            if (c->error) return c->error;
            c->r[4] += 8; c->rip = ra;
            return SE_OK;
        }
    }
    /* UnityEngine.Matrix4x4::SetColumn(rcx=this, edx=col 0..3, r8=Vector4*) */
    if (target == UINT64_C(0x182b638e0)) {
        uint32_t col = (uint32_t)c->r[2];
        if (col <= 3u) {
            for (uint32_t i = 0; i < 4u; ++i) {
                uint64_t v = se_load(c, c->r[8] + (uint64_t)i * 4u, 4);
                if (c->error) return c->error;
                se_store(c, c->r[1] + ((uint64_t)col * 4u + i) * 4u, v, 4);
                if (c->error) return c->error;
            }
            uint64_t ra = se_load(c, c->r[4], 8);
            if (c->error) return c->error;
            c->r[4] += 8; c->rip = ra;
            return SE_OK;
        }
    }
    /* UnityEngine.InputSystem.Utilities.PrimitiveValue conversion switch-table methods */
    if (target == UINT64_C(0x182691230) || target == UINT64_C(0x1826923f0) ||
        target == UINT64_C(0x1826925d0) || target == UINT64_C(0x182692710) ||
        target == UINT64_C(0x182692810) || target == UINT64_C(0x182693010)) {
        uint64_t self_va = (target == UINT64_C(0x182691230)) ? c->r[2] : c->r[1];
        const uint8_t *sp = guest_ptr(rt, self_va, 16);
        if (!sp) { c->error = SE_MEMORY; return SE_MEMORY; }
        int32_t ty = (int32_t)rd32(sp + 0);
        uint8_t u8 = sp[4];
        uint16_t u16 = rd16(sp + 4);
        uint32_t u32 = rd32(sp + 4);
        uint64_t u64 = rd64(sp + 4);
        float fv = 0.0f; double dv = 0.0;
        memcpy(&fv, sp + 4, 4);
        memcpy(&dv, sp + 4, 8);
        int64_t as_i64 = 0; uint64_t as_u64 = 0; double as_dbl = 0.0; int as_bool = 0;
        switch (ty) {
            case 3:  as_bool = (u8 != 0); as_i64 = as_bool; as_u64 = as_bool; as_dbl = as_bool ? 1.0 : 0.0; break;
            case 4:  as_bool = (u16 != 0); as_i64 = u16; as_u64 = u16; as_dbl = (double)u16; break;
            case 5:  as_bool = ((int8_t)u8 != 0); as_i64 = (int8_t)u8; as_u64 = (uint64_t)(int8_t)u8; as_dbl = (double)(int8_t)u8; break;
            case 6:  as_bool = (u8 != 0); as_i64 = u8; as_u64 = u8; as_dbl = (double)u8; break;
            case 7:  as_bool = ((int16_t)u16 != 0); as_i64 = (int16_t)u16; as_u64 = (uint64_t)(int16_t)u16; as_dbl = (double)(int16_t)u16; break;
            case 8:  as_bool = (u16 != 0); as_i64 = u16; as_u64 = u16; as_dbl = (double)u16; break;
            case 9:  as_bool = ((int32_t)u32 != 0); as_i64 = (int32_t)u32; as_u64 = (uint64_t)(int32_t)u32; as_dbl = (double)(int32_t)u32; break;
            case 10: as_bool = (u32 != 0); as_i64 = u32; as_u64 = u32; as_dbl = (double)u32; break;
            case 11: as_bool = ((int64_t)u64 != 0); as_i64 = (int64_t)u64; as_u64 = u64; as_dbl = (double)(int64_t)u64; break;
            case 12: as_bool = (u64 != 0); as_i64 = (int64_t)u64; as_u64 = u64; as_dbl = (double)u64; break;
            case 13: as_bool = (fv != 0.0f); as_i64 = (int64_t)fv; as_u64 = (uint64_t)fv; as_dbl = (double)fv; break;
            case 14: as_bool = (dv != 0.0); as_i64 = (int64_t)dv; as_u64 = (uint64_t)dv; as_dbl = dv; break;
            default: break;
        }
        if (target == UINT64_C(0x1826923f0)) {
            c->r[0] = (uint64_t)(as_bool ? 1 : 0);
        } else if (target == UINT64_C(0x1826925d0)) {
            c->r[0] = (ty == 4) ? u16 : (ty >= 7 && ty <= 12) ? (uint16_t)as_i64 : 0;
        } else if (target == UINT64_C(0x182692810)) {
            c->r[0] = (uint64_t)as_i64;
        } else if (target == UINT64_C(0x182693010)) {
            c->r[0] = as_u64;
        } else if (target == UINT64_C(0x182692710)) {
            memset(c->xmm[0], 0, 16);
            memcpy(c->xmm[0], &as_dbl, 8);
        } else { /* 0x182691230 ConvertTo(rcx=out16, rdx=self16, r8d=typeCode) -> rcx */
            uint8_t *op = guest_ptr_mut(rt, c->r[1], 16);
            if (!op) { c->error = SE_MEMORY; return SE_MEMORY; }
            memset(op, 0, 16);
            uint32_t tc = (uint32_t)c->r[8];
            if (tc == 3) { wr32(op, 3); op[4] = (uint8_t)(as_bool ? 1 : 0); }
            else if (tc == 4) { wr32(op, 4); uint16_t ch = (ty == 4) ? u16 : (uint16_t)as_i64; wr16(op + 4, ch); }
            else if (tc == 5) { wr32(op, 5); op[4] = (uint8_t)as_i64; }
            else if (tc == 6) { wr32(op, 6); op[4] = (uint8_t)as_i64; }
            else if (tc == 7 || tc == 8) { wr32(op, 7); wr16(op + 4, (uint16_t)as_i64); }
            else if (tc == 9 || tc == 10) { wr32(op, 9); wr32(op + 4, (uint32_t)as_i64); }
            else if (tc == 11) { wr32(op, 11); wr64(op + 4, (uint64_t)as_i64); }
            else if (tc == 12) { wr32(op, 12); wr64(op + 4, as_u64); }
            else if (tc == 13) { wr32(op, 13); float f2 = (float)as_dbl; memcpy(op + 4, &f2, 4); }
            else if (tc == 14) { wr32(op, 14); memcpy(op + 4, &as_dbl, 8); }
            c->r[0] = c->r[1];
        }
        uint64_t ra = se_load(c, c->r[4], 8);
        if (c->error) return c->error;
        c->r[4] += 8; c->rip = ra;
        return SE_OK;
    }
    /* FH4 catch continuation 0x181b47c14 (System.IO.Directory helper: return 0) */
    if (target == UINT64_C(0x181b47c14)) {
        uint64_t r11 = c->r[4] + UINT64_C(0x80);
        uint64_t nrbx = se_load(c, r11 + 0x10, 8);
        uint64_t nrsi = se_load(c, r11 + 0x20, 8);
        uint64_t nrdi = se_load(c, r11, 8);
        uint64_t ra = se_load(c, r11 + 8, 8);
        if (c->error) return c->error;
        c->r[0] = 0; c->r[3] = nrbx; c->r[6] = nrsi; c->r[7] = nrdi;
        c->r[4] = r11 + 16; c->rip = ra;
        return SE_OK;
    }
#endif /* !S1_LAZY_JIT */
    if (target >= S1_THUNK_BASE && target < S1_THUNK_BASE + (uint64_t)g_active_import_count * 16) {
        uint64_t off = target - S1_THUNK_BASE;
        if ((off & 15u) == 0) {
            return handle_import(rt, c, (size_t)(off / 16));
        }
    }
    if (target >= S1_ICALL_THUNK_BASE && target < S1_ICALL_THUNK_BASE + UINT64_C(16384) * 16) {
        uint64_t off = target - S1_ICALL_THUNK_BASE;
        if ((off & 15u) == 0) {
            return s1_invoke_native_icall(c, (size_t)(off / 16));
        }
    }
    {
        int src = s1_steam_dispatch(c, target);
        if (src != -999) return src;
    }
    if (rt) rt->last_untranslated_rip = target;
    {
        static uint64_t seen_ut[256];
        static int seen_ut_n = 0;
        int found = 0;
        for (int i = 0; i < seen_ut_n; ++i) {
            if (seen_ut[i] == target) { found = 1; break; }
        }
        if (!found && seen_ut_n < 256) {
            seen_ut[seen_ut_n++] = target;
            S1_SHIM_LOG("UNTRANSLATED TARGET: 0x%llx (steps=%llu, rsp=0x%llx, rcx=0x%llx rdx=0x%llx)",
                        (unsigned long long)target, (unsigned long long)c->steps, (unsigned long long)c->r[4],
                        (unsigned long long)c->r[1], (unsigned long long)c->r[2]);
            /* Unwind top 10 return addresses so any post-EH return chain can be lifted in one batch */
            SeCpu tmp = *c; tmp.error = 0; tmp.rip = target;
            SeContext64 wctx;
            memset(&wctx, 0, sizeof(wctx));
            wctx.rip = target; wctx.rsp = c->r[4];
            for (int j = 0; j < 16; ++j) wctx.r[j] = c->r[j];
            char bt[384]; int bp = 0;
            for (int fi = 0; fi < 10 && wctx.rip && bp < 340; ++fi) {
                uint64_t f_rip = wctx.rip;
                SeUnwindResult64 wu; memset(&wu, 0, sizeof(wu));
                int wrc = se_rtl_virtual_unwind64(&tmp, &rt->eh.image, f_rip, &wctx, &wu);
                if (fi > 0) bp += snprintf(bt + bp, sizeof(bt) - bp, " %llx", (unsigned long long)f_rip);
                if (wrc == SE_UNWIND_NOT_FOUND) {
                    uint64_t rret = se_u64(&tmp, wctx.rsp);
                    if (tmp.error) break;
                    wctx.rsp += 8; wctx.rip = rret;
                } else if (wrc != 0) break;
            }
            if (bp > 0) S1_SHIM_LOG("  UNTRANSLATED callers:%s", bt);
        }
    }
    c->rip = target;
    c->error = SE_TARGET;
    return SE_TARGET;
}

static const char *s1_ws2_ordinal_name(uint16_t ord) {
    switch (ord) {
    case 1: return "accept";
    case 2: return "bind";
    case 3: return "closesocket";
    case 4: return "connect";
    case 5: return "getpeername";
    case 6: return "getsockname";
    case 7: return "getsockopt";
    case 8: return "htonl";
    case 9: return "htons";
    case 10: return "ioctlsocket";
    case 11: return "inet_addr";
    case 12: return "inet_ntoa";
    case 13: return "listen";
    case 14: return "ntohl";
    case 15: return "ntohs";
    case 16: return "recv";
    case 17: return "recvfrom";
    case 18: return "select";
    case 19: return "send";
    case 20: return "sendto";
    case 21: return "setsockopt";
    case 22: return "shutdown";
    case 23: return "socket";
    case 51: return "gethostbyaddr";
    case 52: return "gethostbyname";
    case 53: return "getprotobyname";
    case 54: return "getprotobynumber";
    case 55: return "getservbyname";
    case 56: return "getservbyport";
    case 57: return "gethostname";
    case 111: return "WSAGetLastError";
    case 112: return "WSASetLastError";
    case 115: return "WSAStartup";
    case 116: return "WSACleanup";
    case 151: return "__WSAFDIsSet";
    default: return NULL;
    }
}

static void s1_bind_pe_imports_dynamic(S1Runtime *rt, uint32_t pe_off) {
    uint64_t img_base = rt->image_base;
    size_t img_sz = rt->image_size;
    uint32_t imp_rva = rd32(rt->image_bytes + pe_off + 24 + 112 + 1 * 8);
    if (!imp_rva || imp_rva + 20 > img_sz) return;

    /* Pass 1: count imports & total string bytes */
    size_t count = 0, str_bytes = 0;
    for (size_t off = imp_rva; off + 20 <= img_sz; off += 20) {
        uint32_t oft = rd32(rt->image_bytes + off + 0);
        uint32_t name_rva = rd32(rt->image_bytes + off + 12);
        uint32_t ft = rd32(rt->image_bytes + off + 16);
        if (!oft && !name_rva && !ft) break;
        if (!name_rva || name_rva >= img_sz || !ft || ft >= img_sz) continue;
        const char *dll = (const char *)(rt->image_bytes + name_rva);
        size_t dll_len = strnlen(dll, img_sz - name_rva) + 1;
        str_bytes += dll_len;
        uint32_t lookup = oft ? oft : ft;
        for (size_t k = 0; lookup + (k + 1) * 8 <= img_sz && ft + (k + 1) * 8 <= img_sz; ++k) {
            uint64_t ent = rd64(rt->image_bytes + lookup + k * 8);
            if (!ent) break;
            count++;
            if (ent & (UINT64_C(1) << 63)) {
                str_bytes += 32;
            } else {
                uint32_t hn_rva = (uint32_t)(ent & 0x7fffffffu);
                if (hn_rva + 2 < img_sz) {
                    const char *fn = (const char *)(rt->image_bytes + hn_rva + 2);
                    str_bytes += strnlen(fn, img_sz - (hn_rva + 2)) + 1;
                } else {
                    str_bytes += 8;
                }
            }
        }
    }
    if (!count) return;

    rt->dyn_imports = (S1ImportEntry *)calloc(count, sizeof(S1ImportEntry));
    rt->dyn_import_strs = (char *)calloc(str_bytes + 64, 1);
    rt->dyn_import_count = 0;
    char *sp = rt->dyn_import_strs;

    /* Pass 2: populate table and patch IAT slots with S1_THUNK_BASE + idx*16 */
    for (size_t off = imp_rva; off + 20 <= img_sz; off += 20) {
        uint32_t oft = rd32(rt->image_bytes + off + 0);
        uint32_t name_rva = rd32(rt->image_bytes + off + 12);
        uint32_t ft = rd32(rt->image_bytes + off + 16);
        if (!oft && !name_rva && !ft) break;
        if (!name_rva || name_rva >= img_sz || !ft || ft >= img_sz) continue;
        const char *dll_src = (const char *)(rt->image_bytes + name_rva);
        size_t dll_len = strnlen(dll_src, img_sz - name_rva);
        char *dll_dst = sp;
        memcpy(dll_dst, dll_src, dll_len);
        dll_dst[dll_len] = 0;
        sp += dll_len + 1;

        uint32_t lookup = oft ? oft : ft;
        for (size_t k = 0; lookup + (k + 1) * 8 <= img_sz && ft + (k + 1) * 8 <= img_sz; ++k) {
            uint64_t ent = rd64(rt->image_bytes + lookup + k * 8);
            if (!ent) break;
            size_t idx = rt->dyn_import_count++;
            char *fn_dst = sp;
            if (ent & (UINT64_C(1) << 63)) {
                uint16_t ord = (uint16_t)(ent & 0xffffu);
                const char *ws_name = (!strcasecmp(dll_dst, "WS2_32.dll")) ? s1_ws2_ordinal_name(ord) : NULL;
                int n = ws_name ? snprintf(fn_dst, 32, "%s", ws_name)
                                : snprintf(fn_dst, 32, "#%u", (unsigned)ord);
                sp += (n > 0 ? n : 0) + 1;
            } else {
                uint32_t hn_rva = (uint32_t)(ent & 0x7fffffffu);
                if (hn_rva + 2 < img_sz) {
                    const char *fn = (const char *)(rt->image_bytes + hn_rva + 2);
                    size_t flen = strnlen(fn, img_sz - (hn_rva + 2));
                    memcpy(fn_dst, fn, flen);
                    fn_dst[flen] = 0;
                    sp += flen + 1;
                } else {
                    fn_dst[0] = 0;
                    sp += 1;
                }
            }
            uint64_t iat_rva = (uint64_t)ft + (uint64_t)k * 8;
            rt->dyn_imports[idx].iat_addr = img_base + iat_rva;
            rt->dyn_imports[idx].dll = dll_dst;
            rt->dyn_imports[idx].name = fn_dst;
            wr64(rt->image_bytes + iat_rva, S1_THUNK_BASE + (uint64_t)idx * 16);
        }
    }
    g_active_imports = rt->dyn_imports;
    g_active_import_count = rt->dyn_import_count;
    S1_SHIM_LOG("[pe] dynamically bound %zu PE IAT imports", rt->dyn_import_count);
}

static void s1_detect_eh_handlers_dynamic(S1Runtime *rt) {
    uint64_t iat_fh4 = 0, iat_fh3 = 0, iat_cspec = 0;
    for (size_t i = 0; i < g_active_import_count; ++i) {
        if (!strcmp(g_active_imports[i].name, "__CxxFrameHandler4")) iat_fh4 = g_active_imports[i].iat_addr;
        else if (!strcmp(g_active_imports[i].name, "__CxxFrameHandler3")) iat_fh3 = g_active_imports[i].iat_addr;
        else if (!strcmp(g_active_imports[i].name, "__C_specific_handler")) iat_cspec = g_active_imports[i].iat_addr;
    }

    uint32_t exc_rva = rt->unwind_img.exception_rva;
    uint32_t exc_sz = rt->unwind_img.exception_size;
    if (!exc_rva || exc_rva + exc_sz > rt->image_size) return;

    uint64_t uniq[32];
    uint32_t counts[32];
    uint32_t sample_fn_b[32], sample_fn_e[32], sample_hd0[32], sample_hd1[32];
    size_t n_uniq = 0;
    for (uint32_t off = 0; off + 12 <= exc_sz; off += 12) {
        uint32_t fn_b = rd32(rt->image_bytes + exc_rva + off + 0);
        uint32_t fn_e = rd32(rt->image_bytes + exc_rva + off + 4);
        uint32_t u_rva = rd32(rt->image_bytes + exc_rva + off + 8);
        if (!u_rva || u_rva + 4 > rt->image_size) continue;
        uint8_t ver_flags = rt->image_bytes[u_rva];
        uint8_t flags = ver_flags >> 3;
        if ((flags & 3) == 0) continue; /* neither EHANDLER nor UHANDLER */
        uint8_t ncodes = rt->image_bytes[u_rva + 2];
        size_t h_off = (size_t)u_rva + 4 + ((size_t)((ncodes + 1) & ~1u)) * 2;
        if (h_off + 4 > rt->image_size) continue;
        uint32_t h_rva = rd32(rt->image_bytes + h_off);
        if (!h_rva || h_rva + 6 > rt->image_size) continue;
        uint64_t h_va = rt->image_base + h_rva;
        size_t idx = n_uniq;
        for (size_t j = 0; j < n_uniq; ++j) {
            if (uniq[j] == h_va) { idx = j; break; }
        }
        if (idx == n_uniq && n_uniq < 32) {
            uniq[n_uniq] = h_va;
            counts[n_uniq] = 0;
            sample_fn_b[n_uniq] = fn_b;
            sample_fn_e[n_uniq] = fn_e;
            sample_hd0[n_uniq] = (h_off + 8 <= rt->image_size) ? rd32(rt->image_bytes + h_off + 4) : 0;
            sample_hd1[n_uniq] = (h_off + 12 <= rt->image_size) ? rd32(rt->image_bytes + h_off + 8) : 0;
            n_uniq++;
        }
        if (idx < n_uniq) counts[idx]++;
    }

    /* Helper: check whether handler j branches directly (E8/E9) to another unique handler */
    int calls_other[32];
    memset(calls_other, 0, sizeof(calls_other));
    for (size_t j = 0; j < n_uniq; ++j) {
        uint64_t rva = uniq[j] - rt->image_base;
        size_t scan = (rva + 128 <= rt->image_size) ? 128 : (rt->image_size - rva);
        for (size_t k = 0; k + 5 <= scan; ++k) {
            uint8_t op = rt->image_bytes[rva + k];
            if (op == 0xE8 || op == 0xE9) {
                int32_t disp = (int32_t)rd32(rt->image_bytes + rva + k + 1);
                uint64_t tgt = uniq[j] + k + 5 + (int64_t)disp;
                for (size_t m = 0; m < n_uniq; ++m) {
                    if (m != j && uniq[m] == tgt) { calls_other[j] = 1; break; }
                }
                if (calls_other[j]) break;
            }
        }
    }

    /* Pass 1: identify direct IAT jmp stubs (FF 25 disp32) for /MD builds */
    for (size_t j = 0; j < n_uniq; ++j) {
        uint64_t rva = uniq[j] - rt->image_base;
        const uint8_t *p = rt->image_bytes + rva;
        if (p[0] == 0xFF && p[1] == 0x25) {
            int32_t disp = (int32_t)rd32(p + 2);
            uint64_t tgt = uniq[j] + 6 + (int64_t)disp;
            if (iat_fh4 && tgt == iat_fh4) rt->eh.handlers.frame_handler4 = uniq[j];
            else if (iat_fh3 && tgt == iat_fh3) rt->eh.handlers.frame_handler3 = uniq[j];
            else if (iat_cspec && tgt == iat_cspec) rt->eh.handlers.c_specific = uniq[j];
        }
    }

    /* Pass 1b: structural classification for statically-linked MSVC CRT (/MT) builds */
    for (size_t j = 0; j < n_uniq; ++j) {
        if (calls_other[j]) continue; /* wrapper (handled in Pass 2) */
        uint32_t hd0 = sample_hd0[j];
        uint32_t hd1 = sample_hd1[j];
        /* FH3: handler_data is an RVA to FuncInfo3 starting with magic 0x19930520..0x19930522 */
        if (!rt->eh.handlers.frame_handler3 && hd0 >= 0x1000 && (size_t)hd0 + 4 <= rt->image_size) {
            uint32_t magic = rd32(rt->image_bytes + hd0);
            if ((magic & 0xFFFFFFF0u) == 0x19930520u) {
                rt->eh.handlers.frame_handler3 = uniq[j];
                continue;
            }
        }
        /* __C_specific_handler: handler_data is ScopeTable{ Count (1..64), ScopeRecord[0].Begin in [fn_b, fn_e] } */
        if (!rt->eh.handlers.c_specific && hd0 >= 1 && hd0 <= 64 &&
            hd1 >= sample_fn_b[j] && hd1 < sample_fn_e[j]) {
            rt->eh.handlers.c_specific = uniq[j];
            continue;
        }
        /* FH4: handler_data is an RVA into .rdata (not FH3 magic); pick highest-frequency C++ handler */
        if (hd0 >= 0x1000 && (size_t)hd0 + 4 <= rt->image_size) {
            uint32_t magic = rd32(rt->image_bytes + hd0);
            if ((magic & 0xFFFFFFF0u) != 0x19930520u) {
                if (!rt->eh.handlers.frame_handler4) {
                    rt->eh.handlers.frame_handler4 = uniq[j];
                }
            }
        }
    }

    /* Pass 2: identify __GSHandlerCheck_EH4 / __GSHandlerCheck_SEH wrappers that branch to them */
    for (size_t j = 0; j < n_uniq; ++j) {
        uint64_t hva = uniq[j];
        if (hva == rt->eh.handlers.frame_handler4 || hva == rt->eh.handlers.frame_handler3 ||
            hva == rt->eh.handlers.c_specific) continue;
        uint64_t rva = hva - rt->image_base;
        size_t scan = (rva + 128 <= rt->image_size) ? 128 : (rt->image_size - rva);
        for (size_t k = 0; k + 5 <= scan; ++k) {
            uint8_t op = rt->image_bytes[rva + k];
            if (op == 0xE8 || op == 0xE9) {
                int32_t disp = (int32_t)rd32(rt->image_bytes + rva + k + 1);
                uint64_t tgt = hva + k + 5 + (int64_t)disp;
                if (tgt == rt->eh.handlers.frame_handler4 || tgt == rt->eh.handlers.frame_handler3) {
                    rt->eh.handlers.gs_handler_eh = hva;
                    break;
                } else if (tgt == rt->eh.handlers.c_specific) {
                    rt->eh.handlers.gs_handler = hva;
                    break;
                }
            }
        }
    }
    S1_SHIM_LOG("[eh] auto-detected handlers: fh4=0x%llx fh3=0x%llx cspec=0x%llx gs_eh=0x%llx gs=0x%llx",
                (unsigned long long)rt->eh.handlers.frame_handler4,
                (unsigned long long)rt->eh.handlers.frame_handler3,
                (unsigned long long)rt->eh.handlers.c_specific,
                (unsigned long long)rt->eh.handlers.gs_handler_eh,
                (unsigned long long)rt->eh.handlers.gs_handler);
}

uint64_t s1_runtime_image_base(const S1Runtime *rt) { return rt ? rt->image_base : 0; }
uint64_t s1_runtime_entry_point(const S1Runtime *rt) { return rt ? rt->entry_point : 0; }

uint64_t s1_resolve_pe_export(const S1Runtime *rt, const char *name) {
    if (!rt || !rt->image_bytes || !name || !name[0]) return 0;
    uint32_t pe = rd32(rt->image_bytes + 0x3c);
    uint32_t exp_rva = rd32(rt->image_bytes + pe + 24 + 112 + 0 * 8);
    if (!exp_rva || exp_rva + 40 > rt->image_size) return 0;
    uint32_t num_names = rd32(rt->image_bytes + exp_rva + 24);
    uint32_t addr_funcs = rd32(rt->image_bytes + exp_rva + 28);
    uint32_t addr_names = rd32(rt->image_bytes + exp_rva + 32);
    uint32_t addr_ords  = rd32(rt->image_bytes + exp_rva + 36);
    if (!num_names || addr_names + (size_t)num_names * 4 > rt->image_size ||
        addr_ords + (size_t)num_names * 2 > rt->image_size) return 0;

    uint32_t lo = 0, hi = num_names;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        uint32_t nrva = rd32(rt->image_bytes + addr_names + (size_t)mid * 4);
        if (nrva >= rt->image_size) break;
        const char *en = (const char *)(rt->image_bytes + nrva);
        int cmp = strcmp(en, name);
        if (cmp == 0) {
            uint16_t ord = rd16(rt->image_bytes + addr_ords + (size_t)mid * 2);
            if (addr_funcs + ((size_t)ord + 1) * 4 > rt->image_size) return 0;
            uint32_t frva = rd32(rt->image_bytes + addr_funcs + (size_t)ord * 4);
            return rt->image_base + frva;
        }
        if (cmp < 0) lo = mid + 1;
        else hi = mid;
    }
    return 0;
}

S1Runtime *s1_runtime_create(const char *gameassembly_path, const char *data_dir) {
    FILE *f = fopen(gameassembly_path, "rb");
    if (!f) {
        fprintf(stderr, "s1_runtime_create: cannot open %s: %s\n", gameassembly_path, strerror(errno));
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    long file_sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *raw = (uint8_t *)malloc((size_t)file_sz);
    if (!raw || fread(raw, 1, (size_t)file_sz, f) != (size_t)file_sz) {
        fclose(f);
        free(raw);
        return NULL;
    }
    fclose(f);

    uint32_t pe = rd32(raw + 0x3c);
    uint16_t num_sec = rd16(raw + pe + 6);
    uint16_t opt_sz = rd16(raw + pe + 20);
    uint32_t ep_rva = rd32(raw + pe + 24 + 16);
    uint64_t img_base = rd64(raw + pe + 24 + 24);
    uint32_t img_sz = rd32(raw + pe + 24 + 56);
    uint32_t hdr_sz = rd32(raw + pe + 24 + 60);

    S1Runtime *rt = (S1Runtime *)calloc(1, sizeof(S1Runtime));
    pthread_mutex_init(&rt->lock, NULL);
    rt->image_base = img_base;
    rt->image_size = img_sz;
    rt->entry_point = img_base + ep_rva;
    rt->step_limit = 2000000000ULL;
    if (data_dir) {
        snprintf(rt->data_dir, sizeof(rt->data_dir), "%s", data_dir);
        snprintf(g_s1_data_dir, sizeof(g_s1_data_dir), "%s", data_dir);
    }

    /* Single 128 MB writable heap arena so tens of thousands of HeapAlloc calls stay in 1 SeRegion */
    rt->heap_size = 128 * 1024 * 1024;
    if (posix_memalign((void **)&rt->heap_arena, 4096, rt->heap_size) == 0 && rt->heap_arena) {
        memset(rt->heap_arena, 0, rt->heap_size);
        rt->heap_addr = (uint64_t)(uintptr_t)rt->heap_arena;
        add_region(rt, rt->heap_addr, rt->heap_size, rt->heap_arena, 1);
    }

    /* Map GameAssembly.dll at its exact PE ImageBase (0x180000000) using MAP_FIXED_NOREPLACE
     * so Android ARM64 ASLR does not relocate it (identity_mem=1 is required for both the
     * persistent JIT disk cache and libunity.so direct pointer dereferences). */
    void *mapped = MAP_FAILED;
#ifdef MAP_FIXED_NOREPLACE
    mapped = mmap((void *)(uintptr_t)img_base, img_sz, PROT_READ | PROT_WRITE,
                  MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
#endif
    if (mapped == MAP_FAILED) {
        mapped = mmap((void *)(uintptr_t)img_base, img_sz, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    }
    if (mapped != MAP_FAILED && (uint64_t)(uintptr_t)mapped == img_base) {
        rt->image_bytes = (uint8_t *)mapped;
        rt->image_mmapped = 1;
        rt->identity_mem = 1;
        S1_SHIM_LOG("[pe] Mapped GameAssembly.dll at exact ImageBase 0x%llx (%u B, identity_mem=1)",
                    (unsigned long long)img_base, img_sz);
    } else {
        if (mapped != MAP_FAILED) munmap(mapped, img_sz);
        rt->image_bytes = (uint8_t *)calloc(1, img_sz);
        rt->image_mmapped = 0;
        rt->identity_mem = 0;
        S1_SHIM_LOG("[pe] WARNING: failed to reserve exact ImageBase 0x%llx (identity_mem=0)",
                    (unsigned long long)img_base);
    }
    memcpy(rt->image_bytes, raw, hdr_sz < (uint32_t)file_sz ? hdr_sz : (size_t)file_sz);
    uint32_t sec_off = pe + 24 + opt_sz;
    for (uint16_t i = 0; i < num_sec; ++i) {
        const uint8_t *sh = raw + sec_off + i * 40;
        uint32_t va = rd32(sh + 12);
        uint32_t rsz = rd32(sh + 16);
        uint32_t rptr = rd32(sh + 20);
        if (rsz && rptr + rsz <= (uint32_t)file_sz && va + rsz <= img_sz) {
            memcpy(rt->image_bytes + va, raw + rptr, rsz);
        }
    }
    free(raw);

    /* Initialize Lazy JIT / AOT cache BEFORE IAT patching so pe_sha16 is 100% deterministic
     * and matches offline AOT bundles compiled directly from GameAssembly.dll. */
#ifdef S1_LAZY_JIT
    {
        char cdir[1200];
        const char *env_cdir = getenv("S1_JIT_CACHE_DIR");
        if (env_cdir && env_cdir[0]) {
            snprintf(cdir, sizeof(cdir), "%s", env_cdir);
        } else if (data_dir && data_dir[0]) {
            snprintf(cdir, sizeof(cdir), "%s/../jit_cache", data_dir);
        } else {
            snprintf(cdir, sizeof(cdir), "/tmp/s1_jit_cache");
        }
        mkdir(cdir, 0777);
        if (s1_jit_init(img_base, rt->image_bytes, img_sz, cdir, rt->identity_mem) != 0) {
            S1_SHIM_LOG("[s1-jit] s1_jit_init FAILED");
        }
    }
#endif

    /* Bind PE IAT imports: dynamic PE Import Directory in Lazy JIT mode, else static table */
#ifdef S1_LAZY_JIT
    s1_bind_pe_imports_dynamic(rt, pe);
#else
    if (&s1_import_count && s1_import_count > 0) {
        g_active_imports = s1_imports;
        g_active_import_count = s1_import_count;
        for (size_t i = 0; i < s1_import_count; ++i) {
            uint64_t rva = s1_imports[i].iat_addr - img_base;
            if (rva + 8 <= img_sz) {
                wr64(rt->image_bytes + rva, S1_THUNK_BASE + (uint64_t)i * 16);
            }
        }
    } else {
        s1_bind_pe_imports_dynamic(rt, pe);
    }
#endif

    /* Record PE Exception Directory (.pdata) for RtlLookupFunctionEntry / RtlVirtualUnwind / C++ EH */
    rt->unwind_img.image_base = img_base;
    rt->unwind_img.exception_rva = rd32(rt->image_bytes + pe + 24 + 112 + 3 * 8);
    rt->unwind_img.exception_size = rd32(rt->image_bytes + pe + 24 + 112 + 3 * 8 + 4);
    rt->eh.image = rt->unwind_img;
    s1_detect_eh_handlers_dynamic(rt);

    /* Register PE image (writable so .data/.bss globals and CRT init work) */
    add_region(rt, img_base, img_sz, rt->image_bytes, 1);
#ifdef S1_FAST_ANDROID_RUNTIME
    g_s1_img_bytes = rt->image_bytes;
    g_s1_img_base = img_base;
    g_s1_img_size = img_sz;
#endif

    /* Allocate thread-safe / re-entrant pool of 64 x 128KB (8 MB) Win64 guest stacks */
    rt->stack_size = (size_t)S1_STACK_SLOTS * S1_STACK_SLOT_SIZE;
    rt->stack_addr = s1_guest_alloc(rt, rt->stack_size, 1);
    rt->stack_bytes = (uint8_t *)(uintptr_t)rt->stack_addr;
    rt->stack_slot_bitmap = 0;

    rt->teb_addr = s1_guest_alloc(rt, 8192, 1);
    rt->teb_bytes = (uint8_t *)(uintptr_t)rt->teb_addr;
    wr64(rt->teb_bytes + 0x08, rt->stack_addr + rt->stack_size); /* StackBase (top) */
    wr64(rt->teb_bytes + 0x10, rt->stack_addr);                  /* StackLimit (bottom) */
    wr64(rt->teb_bytes + 0x30, rt->teb_addr);                    /* NtTib.Self */
    /* Minimal PEB at teb + 0x1000 */
    uint64_t peb_addr = rt->teb_addr + 0x1000;
    wr64(rt->teb_bytes + 0x60, peb_addr);                        /* ProcessEnvironmentBlock */
    wr64(rt->teb_bytes + 0x1010, img_base);                      /* PEB.ImageBaseAddress */

    /* Win64 static TLS (GS:[0x58] = ThreadLocalStoragePointer -> [tls_block]) */
    uint32_t tls_rva = rd32(rt->image_bytes + pe + 24 + 112 + 9 * 8);
    uint32_t tls_sz = rd32(rt->image_bytes + pe + 24 + 112 + 9 * 8 + 4);
    size_t tls_data_sz = 4096;
    uint64_t tls_src_va = 0, tls_idx_va = 0;
    if (tls_rva && tls_sz >= 40 && tls_rva + 40 <= img_sz) {
        uint64_t start_va = rd64(rt->image_bytes + tls_rva + 0);
        uint64_t end_va = rd64(rt->image_bytes + tls_rva + 8);
        tls_idx_va = rd64(rt->image_bytes + tls_rva + 16);
        uint32_t zero_fill = rd32(rt->image_bytes + tls_rva + 32);
        if (end_va >= start_va) {
            tls_src_va = start_va;
            tls_data_sz = (size_t)(end_va - start_va) + zero_fill + 256;
        }
        /* Write _tls_index = 0 */
        if (tls_idx_va >= img_base && tls_idx_va + 4 <= img_base + img_sz) {
            uint32_t zero = 0;
            memcpy(rt->image_bytes + (tls_idx_va - img_base), &zero, 4);
        }
    }
    rt->tls_src_va = tls_src_va;
    rt->tls_data_sz = tls_data_sz;
    uint64_t tls_block = s1_guest_alloc(rt, tls_data_sz, 1);
    if (tls_block && tls_src_va >= img_base && tls_src_va < img_base + img_sz) {
        size_t copy_sz = tls_data_sz > 256 ? tls_data_sz - 256 : tls_data_sz;
        if (tls_src_va - img_base + copy_sz > img_sz) copy_sz = img_sz - (tls_src_va - img_base);
        memcpy((void *)(uintptr_t)tls_block, rt->image_bytes + (tls_src_va - img_base), copy_sz);
    }
    uint64_t tls_array = s1_guest_alloc(rt, 4096, 1);
    wr64((uint8_t *)(uintptr_t)tls_array, tls_block);
    wr64(rt->teb_bytes + 0x58, tls_array);                       /* TEB.ThreadLocalStoragePointer */

#ifdef __aarch64__
    /* Identity-mapped catch-all regions for native Android ARM64 libunity.so C++ heap / mmap /
     * Scudo TBI-tagged allocations (UnityEngine.Object::m_CachedPtr, NativeArray, CullingResults,
     * Mesh/Canvas/TMP buffers, etc.). Leaves [0 .. 0x2_0000_0000) untouched so NULL derefs return
     * SE_MEMORY and GameAssembly.dll (0x180000000..0x185000000) always hits its PE image region. */
    add_region(rt, UINT64_C(0x0000000200000000), UINT64_C(0x00007efe00000000),
               (uint8_t *)(uintptr_t)UINT64_C(0x0000000200000000), 1);
    add_region(rt, UINT64_C(0xb400000200000000), UINT64_C(0x00007efe00000000),
               (uint8_t *)(uintptr_t)UINT64_C(0xb400000200000000), 1);
#endif

    return rt;
}

void s1_runtime_destroy(S1Runtime *rt) {
    if (!rt) return;
#ifdef S1_LAZY_JIT
    s1_jit_flush_cache();
#endif
    if (rt->image_bytes) {
        if (rt->image_mmapped) munmap(rt->image_bytes, rt->image_size);
        else free(rt->image_bytes);
    }
    free(rt->dyn_imports);
    free(rt->dyn_import_strs);
    pthread_mutex_destroy(&rt->lock);
    free(rt);
}

static int s1_dispatch_fast(SeCpu *c, uint64_t target) {
#ifdef S1_LAZY_JIT
    if (target == S1_RETURN_STOP) {
        c->rip = S1_RETURN_STOP;
        return SE_OK;
    }
    S1Runtime *rt = (S1Runtime *)c->platform_context;
    if (rt && target >= rt->image_base && target < rt->image_base + rt->image_size) {
        int jrc = s1_jit_call(c, target);
        if (jrc != -999) return jrc;
    }
    return s1_dispatch_untranslated(c, target);
#else
#ifdef S1_FAST_ANDROID_RUNTIME
    S1DispSlot *slot = &g_s1_disp_cache[(target >> 4) & S1_DISP_CACHE_MASK];
    if (__builtin_expect(slot->addr == target, 1)) {
        return slot->fn(c);
    }
#endif
    /* Deduplicated diagnostic trace for RaiseNullReferenceException (0x180317b80) */
    if (target == UINT64_C(0x180317b80)) {
        static uint64_t s_nre_ras[64];
        static int s_nre_n = 0;
        uint64_t ra = se_load(c, c->r[4], 8);
        c->error = 0;
        int seen = 0;
        for (int i = 0; i < s_nre_n; ++i) {
            if (s_nre_ras[i] == ra) { seen = 1; break; }
        }
        if (!seen && s_nre_n < 64) {
            s_nre_ras[s_nre_n++] = ra;
            /* Collect up to 4 guest return-address candidates from stack */
            uint64_t bt[4] = {0, 0, 0, 0};
            int nbt = 0;
            for (int off = 8; off <= 0x180 && nbt < 4; off += 8) {
                uint64_t w = se_load(c, c->r[4] + (uint64_t)off, 8);
                c->error = 0;
                if (w >= UINT64_C(0x180001000) && w < UINT64_C(0x182e00000)) {
                    bt[nbt++] = w;
                }
            }
            S1_SHIM_LOG("[NRE #%d] ra=0x%llx bt=[0x%llx, 0x%llx, 0x%llx, 0x%llx]",
                        s_nre_n, (unsigned long long)ra,
                        (unsigned long long)bt[0], (unsigned long long)bt[1],
                        (unsigned long long)bt[2], (unsigned long long)bt[3]);
        }
    }
    /* Intercept MSVC CFG trampoline & AVX/jumptable/x87 CRT intrinsics + NULL-guarded pair_free before switch */
    if (target == UINT64_C(0x180416480) ||
        target == UINT64_C(0x1804164d0) ||
        target == UINT64_C(0x1804165b0) ||
        target == UINT64_C(0x180416970) ||
        target == UINT64_C(0x1803d7df0) ||
        (target == UINT64_C(0x18032cbb0) && c->r[1] < UINT64_C(0x10000))) {
        return s1_dispatch_untranslated(c, target);
    }
    return s1_dispatch_lifted(c, target);
#endif /* S1_LAZY_JIT */
}

static int alloc_stack_slot(S1Runtime *rt) {
    pthread_mutex_lock(&rt->lock);
    int slot = -1;
    for (int i = 0; i < S1_STACK_SLOTS; ++i) {
        if ((rt->stack_slot_bitmap & (UINT64_C(1) << i)) == 0) {
            rt->stack_slot_bitmap |= (UINT64_C(1) << i);
            slot = i;
            break;
        }
    }
    pthread_mutex_unlock(&rt->lock);
    return slot;
}

static void free_stack_slot(S1Runtime *rt, int slot) {
    if (slot < 0 || slot >= S1_STACK_SLOTS) return;
    pthread_mutex_lock(&rt->lock);
    rt->stack_slot_bitmap &= ~(UINT64_C(1) << slot);
    pthread_mutex_unlock(&rt->lock);
}

static __thread int g_tls_stack_slot = -1;
static __thread int g_tls_call_depth = 0;

int s1_call_win64_6(
    S1Runtime *rt,
    uint64_t guest_fn,
    uint64_t rcx,
    uint64_t rdx,
    uint64_t r8,
    uint64_t r9,
    uint64_t arg4,
    uint64_t arg5,
    uint64_t *out_rax,
    uint64_t *out_steps
) {
    int slot;
    int cached_slot = 0;
    if (g_tls_call_depth == 0) {
        if (g_tls_stack_slot < 0) g_tls_stack_slot = alloc_stack_slot(rt);
        slot = g_tls_stack_slot;
        cached_slot = 1;
    } else {
        slot = alloc_stack_slot(rt);
    }
    g_tls_call_depth++;
    uint64_t slot_top = (slot >= 0)
        ? (rt->stack_addr + (uint64_t)(slot + 1) * S1_STACK_SLOT_SIZE)
        : (rt->stack_addr + rt->stack_size);

    SeCpu c;
    memset(&c, 0, sizeof(c));
    c.flags = 0x202;
    c.defined_flags = ARITH;
    c.mxcsr = 0x1f80;
    c.gs_base = rt->teb_addr;
    c.platform_context = rt;
    c.cpuid = host_cpuid;
    c.xgetbv = host_xgetbv;
    c.dispatch = s1_dispatch_fast;
    c.call_limit = 512;
    c.step_limit = rt->step_limit;
    s1_runtime_sync_cpu(rt, &c);

    /* Win64 stack setup: 32-byte shadow space + arg4/arg5 + return sentinel, RSP % 16 == 8 at entry */
    uint64_t rsp = (slot_top - 0x400) & ~UINT64_C(15);
    rsp -= 8;
    wr64((uint8_t *)(uintptr_t)rsp, S1_RETURN_STOP);
    wr64((uint8_t *)(uintptr_t)(rsp + 0x28), arg4);
    wr64((uint8_t *)(uintptr_t)(rsp + 0x30), arg5);

    c.r[4] = rsp;
    c.r[1] = rcx;
    c.r[2] = rdx;
    c.r[8] = r8;
    c.r[9] = r9;
    c.rip = guest_fn;

    int base_locks = g_held_lock_n;
    int rc = se_eh_dispatch_enter64(&c, guest_fn, s1_dispatch_fast);
    while ((rc == SE_OK || rc == SE_TAIL_PENDING) && c.rip != S1_RETURN_STOP) {
        if (rc == SE_TAIL_PENDING) c.error = SE_OK;
        rc = se_eh_dispatch_enter64(&c, c.rip, s1_dispatch_fast);
    }
    if (rc != SE_OK) {
        s1_lock_unwind_to(base_locks);
        static uint64_t seen_erip[128];
        static int seen_erc[128];
        static int seen_en = 0;
        int found = 0;
        for (int i = 0; i < seen_en; ++i) {
            if (seen_erip[i] == c.rip && seen_erc[i] == rc) { found = 1; break; }
        }
        if (!found && seen_en < 128) {
            seen_erip[seen_en] = c.rip;
            seen_erc[seen_en] = rc;
            seen_en++;
            S1_SHIM_LOG("[s1_call_win64] fn=0x%llx rc=%d err=%d rip=0x%llx rsp=0x%llx rcx=0x%llx rdx=0x%llx rdi=0x%llx rax=0x%llx steps=%llu",
                        (unsigned long long)guest_fn, rc, c.error, (unsigned long long)c.rip,
                        (unsigned long long)c.r[4], (unsigned long long)c.r[1],
                        (unsigned long long)c.r[2], (unsigned long long)c.r[7],
                        (unsigned long long)c.r[0], (unsigned long long)c.steps);
        }
    }
    g_tls_call_depth--;
    if (!cached_slot) free_stack_slot(rt, slot);
    if (out_rax) *out_rax = c.r[0];
    if (out_steps) *out_steps = c.steps;
    return rc;
}

int s1_call_win64(
    S1Runtime *rt,
    uint64_t guest_fn,
    uint64_t rcx,
    uint64_t rdx,
    uint64_t r8,
    uint64_t r9,
    uint64_t *out_rax,
    uint64_t *out_steps
) {
    return s1_call_win64_6(rt, guest_fn, rcx, rdx, r8, r9, 0, 0, out_rax, out_steps);
}

uint64_t s1_runtime_last_untranslated_rip(const S1Runtime *rt) { return rt->last_untranslated_rip; }
const char *s1_runtime_last_unimplemented_import(const S1Runtime *rt) { return rt->last_unimplemented_import; }
uint64_t s1_runtime_import_call_count(const S1Runtime *rt) { return rt->import_calls; }
