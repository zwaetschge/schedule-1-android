#ifndef S1_RUNTIME_H
#define S1_RUNTIME_H

#include "runtime.h"

#ifdef S1_FAST_ANDROID_RUNTIME
#include "fp_fast_core64.h"

/* Fast per-thread direct-mapped dispatch cache (16384 slots = 256 KB, L2-resident, lock-free) */
typedef int (*S1LiftedFn)(SeCpu *);
typedef struct {
    uint64_t addr;
    S1LiftedFn fn;
} S1DispSlot;
#define S1_DISP_CACHE_SIZE 16384u
#define S1_DISP_CACHE_MASK (S1_DISP_CACHE_SIZE - 1u)

/* Exported from libil2cpp.so so all 4 dlopen AOT shards resolve them directly */
extern uint8_t *g_s1_img_bytes;
extern uint64_t g_s1_img_base;
extern uint64_t g_s1_img_size;
uint8_t *s1_fast_ptr_slow(SeCpu *c, uint64_t a, size_t n, int w);
void s1_disp_cache_put(uint64_t addr, S1LiftedFn fn);

static inline __attribute__((always_inline)) uint8_t *s1_fast_ptr(SeCpu *c, uint64_t a, size_t n, int w) {
    uint64_t ua = a & UINT64_C(0x00ffffffffffffff);
    if (__builtin_expect(ua >= UINT64_C(0x200000000) && ua < UINT64_C(0x7ef000000000), 1)) {
        return (uint8_t *)(uintptr_t)a;
    }
    uint64_t off = a - g_s1_img_base;
    if (__builtin_expect(off < g_s1_img_size && n <= g_s1_img_size - off, 1)) {
        return g_s1_img_bytes + off;
    }
    return s1_fast_ptr_slow(c, a, n, w);
}

static inline __attribute__((always_inline)) uint64_t s1_fast_load(SeCpu *c, uint64_t a, unsigned n) {
    uint8_t *p = s1_fast_ptr(c, a, n, 0);
    if (__builtin_expect(!p, 0)) return 0;
    if (n == 8) { uint64_t v; memcpy(&v, p, 8); return v; }
    if (n == 4) { uint32_t v; memcpy(&v, p, 4); return v; }
    if (n == 2) { uint16_t v; memcpy(&v, p, 2); return v; }
    if (n == 1) return *p;
    uint64_t v = 0; memcpy(&v, p, n); return v;
}

static inline __attribute__((always_inline)) void s1_fast_store(SeCpu *c, uint64_t a, uint64_t v, unsigned n) {
    uint8_t *p = s1_fast_ptr(c, a, n, 1);
    if (__builtin_expect(!p, 0)) return;
    if (n == 8) { memcpy(p, &v, 8); return; }
    if (n == 4) { uint32_t v32 = (uint32_t)v; memcpy(p, &v32, 4); return; }
    if (n == 2) { uint16_t v16 = (uint16_t)v; memcpy(p, &v16, 2); return; }
    if (n == 1) { *p = (uint8_t)v; return; }
    memcpy(p, &v, n);
}

static inline __attribute__((always_inline)) void s1_fast_vload(SeCpu *c, uint64_t a, uint8_t *v, unsigned n) {
    uint8_t *p = s1_fast_ptr(c, a, n, 0);
    if (__builtin_expect(!p, 0)) { memset(v, 0, 16); return; }
    if (n == 16) { memcpy(v, p, 16); }
    else if (n == 8) { memcpy(v, p, 8); memset(v + 8, 0, 8); }
    else if (n == 4) { memcpy(v, p, 4); memset(v + 4, 0, 12); }
    else { memset(v, 0, 16); memcpy(v, p, n); }
}

static inline __attribute__((always_inline)) void s1_fast_vstore(SeCpu *c, uint64_t a, const uint8_t *v, unsigned n) {
    uint8_t *p = s1_fast_ptr(c, a, n, 1);
    if (__builtin_expect(!p, 0)) return;
    if (n == 16) memcpy(p, v, 16);
    else if (n == 8) memcpy(p, v, 8);
    else if (n == 4) memcpy(p, v, 4);
    else memcpy(p, v, n);
}

static inline __attribute__((always_inline)) int s1_fast_ret(SeCpu *c) {
    uint64_t target = s1_fast_load(c, c->r[4], 8);
    if (__builtin_expect(c->error, 0)) return c->error;
    c->r[4] += 8;
    c->rip = target;
    return SE_OK;
}

static inline __attribute__((always_inline)) int s1_fast_call(SeCpu *c, uint64_t target, uint64_t resume) {
    s1_fast_store(c, c->r[4] - 8, resume, 8);
    if (__builtin_expect(c->error, 0)) return c->error;
    c->r[4] -= 8;
    int rc = c->dispatch(c, target);
    if (__builtin_expect(rc != 0, 0)) { c->error = rc; return rc; }
    if (__builtin_expect(c->rip != resume, 0)) return SE_TAIL_PENDING;
    return SE_OK;
}

static inline __attribute__((always_inline)) int s1_fast_tail(SeCpu *c, uint64_t target) {
    return c->dispatch(c, target);
}

static inline __attribute__((always_inline)) int s1_fast_fp_scalar(
    SeCpu *c, unsigned op, uint64_t a, uint64_t b, uint64_t *out
) {
    if (__builtin_expect(se_fpc_try(c, op, a, b, out), 1)) return SE_OK;
    return se_fp_scalar(c, op, a, b, out);
}

#ifndef S1_NO_FAST_MACROS
#define se_instruction_observe64(c, pc) ((void)0)
#define se_step(c) (__builtin_expect((c)->error, 0))
#define se_ptr(c, a, n, w) s1_fast_ptr((c), (a), (n), (w))
#define se_load(c, a, n) s1_fast_load((c), (a), (n))
#define se_store(c, a, v, n) s1_fast_store((c), (a), (v), (n))
#define se_vload(c, a, v, n) s1_fast_vload((c), (a), (v), (n))
#define se_vstore(c, a, v, n) s1_fast_vstore((c), (a), (v), (n))
#define se_ret(c) s1_fast_ret((c))
#define se_call(c, target, resume) s1_fast_call((c), (target), (resume))
#define se_call_static(c, target, resume) s1_fast_call((c), (target), (resume))
#define se_tail(c, target) s1_fast_tail((c), (target))
#define se_tail_static(c, target) s1_fast_tail((c), (target))
#define se_fp_scalar(c, op, a, b, out) s1_fast_fp_scalar((c), (op), (a), (b), (out))
#endif
#endif /* S1_FAST_ANDROID_RUNTIME */

typedef struct {
    uint64_t iat_addr;
    const char *dll;
    const char *name;
} S1ImportEntry;

extern const S1ImportEntry s1_imports[] __attribute__((weak));
extern const size_t s1_import_count __attribute__((weak));

/* Runtime lifecycle & PE inspection */
typedef struct S1Runtime S1Runtime;
uint64_t s1_runtime_image_base(const S1Runtime *rt);
uint64_t s1_runtime_entry_point(const S1Runtime *rt);
uint64_t s1_resolve_pe_export(const S1Runtime *rt, const char *name);

#ifdef S1_LAZY_JIT
int32_t s1_jit_init(uint64_t image_base, const uint8_t *image_bytes, size_t image_size,
                    const char *cache_dir, int32_t identity_mem);
int32_t s1_jit_call(SeCpu *c, uint64_t target);
void s1_jit_flush_cache(void);
void s1_jit_stats(uint64_t *compiled_out, uint64_t *cached_out);
#endif

/* Extra SSE2 double sqrt (f64_sqrt via SoftFloat) */
int s1_fp_sqrt64(SeCpu *c, uint64_t a, uint64_t *out);

/* InternalCall thunk address space (Win64 guest -> native ARM64/Linux libunity.so) */
#define S1_ICALL_THUNK_BASE UINT64_C(0x7ff100000000)
int s1_invoke_native_icall(SeCpu *c, size_t idx);

/* LAN & Dedicated Relay Server SteamAPI multiplayer shim (s1_steam_shim.c) */
#define S1_MP_MODE_OFFLINE 0
#define S1_MP_MODE_LAN     1
#define S1_MP_MODE_RELAY   2

void s1_steam_configure(
    int mode,
    const char *player_name,
    const char *relay_host,
    int relay_port,
    const char *auto_join_host,
    int auto_join_port,
    uint64_t auto_join_lobby_id
);
void s1_steam_shutdown_net(void);
void s1_steam_get_status(char *buf, size_t cap);
uint64_t s1_steam_resolve_proc(const char *name);
int s1_steam_dispatch(SeCpu *c, uint64_t target);

/* Lifted function dispatch and import/untranslated hook */
int s1_dispatch_lifted(SeCpu *c, uint64_t target);
int s1_dispatch_aot(SeCpu *c, uint64_t target);
int s1_dispatch_extra(SeCpu *c, uint64_t target);
int s1_dispatch_rt_extra(SeCpu *c, uint64_t target);
int s1_dispatch_gen(SeCpu *c, uint64_t target);
int s1_dispatch_untranslated(SeCpu *c, uint64_t target);

/* Runtime lifecycle */
S1Runtime *s1_runtime_create(const char *gameassembly_path, const char *data_dir);
void s1_runtime_destroy(S1Runtime *rt);

/* Guest memory management (identity-mapped host pointers inside SeRegion table) */
uint64_t s1_guest_alloc(S1Runtime *rt, size_t size, int writable);
uint64_t s1_guest_register_host(S1Runtime *rt, void *ptr, size_t size, int writable);
uint64_t s1_guest_strdup(S1Runtime *rt, const char *s);
void s1_runtime_sync_cpu(S1Runtime *rt, SeCpu *c);

/* Call a lifted Win64 x86-64 guest function from native C */
int s1_call_win64(
    S1Runtime *rt,
    uint64_t guest_fn,
    uint64_t rcx,
    uint64_t rdx,
    uint64_t r8,
    uint64_t r9,
    uint64_t *out_rax,
    uint64_t *out_steps
);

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
);

/* Diagnostics */
uint64_t s1_runtime_last_untranslated_rip(const S1Runtime *rt);
const char *s1_runtime_last_unimplemented_import(const S1Runtime *rt);
uint64_t s1_runtime_import_call_count(const S1Runtime *rt);

#endif /* S1_RUNTIME_H */
