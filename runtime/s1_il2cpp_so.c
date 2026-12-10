/* Android ARM64 / Linux shared library bridge: libil2cpp.so
 *
 * Loaded via dlopen("libil2cpp.so") by official Unity 2022.3.62f2 libunity.so.
 * Routes Unity's 162+ il2cpp_* C API calls directly into our statically lifted
 * Windows x86-64 GameAssembly.dll code, and marshals all 2,917 InternalCalls
 * between Win64 x86-64 guest ABI and native ARM64 AAPCS64 / SysV x86-64 ABI.
 */
#include "s1_runtime.h"
#include <pthread.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __ANDROID__
#include <android/log.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <jni.h>
#include <signal.h>
#include <sys/syscall.h>
#include <ucontext.h>
#include <unistd.h>
#include <unwind.h>
#define S1_LOG(fmt, ...) __android_log_print(ANDROID_LOG_INFO, "ScheduleI-Recomp", fmt, ##__VA_ARGS__)
#else
#define S1_LOG(fmt, ...) fprintf(stderr, "[ScheduleI-Recomp] " fmt "\n", ##__VA_ARGS__)
#endif

/* Dynamically resolved PE exports (ZERO hardcoded GameAssembly.dll RVAs!) */
static uint64_t g_va_object_get_class = 0;
static uint64_t g_va_array_length = 0;
static uint64_t g_va_string_length = 0;
static uint64_t g_va_string_chars = 0;
static uint64_t g_va_runtime_invoke = 0;
static uint64_t g_va_gc_disable = 0;
static uint64_t g_va_raise_exception = 0;

/* Auto-generated iCall ABI table (tools/gen_icall_bridge.py) */
typedef struct {
    const char *name;
    const char *sig; /* [0]=ret ('V','I','F','D'), [1..]=params ('I','P','F','D') */
} S1ICallSig;

__attribute__((weak)) const S1ICallSig s1_icall_sigs[] = { {NULL, NULL} };
__attribute__((weak)) const size_t s1_icall_sig_count = 0;

/* Registered native InternalCalls from libunity.so */
#define S1_MAX_NATIVE_ICALLS 16384
typedef struct {
    char name[192];
    void *native_fn;
    char sig[32];
} S1NativeICall;

static pthread_mutex_t g_init_lock = PTHREAD_MUTEX_INITIALIZER;
static S1Runtime *g_rt = NULL;
static char g_gameassembly_path[1024] = "";
static char g_data_dir[1024] = "";
static S1NativeICall g_icalls[S1_MAX_NATIVE_ICALLS];
static size_t g_icall_count = 0;

static __thread const char *t_last_il2cpp_sym = NULL;
static __thread const char *t_last_icall_name = NULL;

#ifdef __ANDROID__
/* Async-signal-safe native crash logger for :game process.
 * Captures signal, fault address, registers, dladdr() module+symbol, and
 * _Unwind_Backtrace frames into <gameRoot>/crash.log so Export Log (GitHub)
 * always preserves the exact native crash trace even on Android 15-16. */
static char g_crash_log_path[1088] = "";
static volatile int g_in_crash_handler = 0;
static const int k_crash_sigs[6] = { SIGSEGV, SIGABRT, SIGBUS, SIGILL, SIGFPE, SIGTRAP };
static struct sigaction g_prev_sa[6];
static int g_prev_sa_valid[6] = {0};
static uint8_t g_alt_stack_mem[32768];
static int g_alt_stack_installed = 0;

typedef struct {
    char *buf;
    size_t pos;
    size_t cap;
} S1CrashBuf;

static void cb_str(S1CrashBuf *b, const char *s) {
    if (!s) s = "(null)";
    while (*s && b->pos + 1 < b->cap) b->buf[b->pos++] = *s++;
    b->buf[b->pos] = '\0';
}

static void cb_hex(S1CrashBuf *b, uint64_t v) {
    static const char hx[] = "0123456789abcdef";
    cb_str(b, "0x");
    char tmp[20];
    int n = 0;
    do {
        tmp[n++] = hx[v & 0xFu];
        v >>= 4;
    } while (v && n < 16);
    while (n-- > 0 && b->pos + 1 < b->cap) b->buf[b->pos++] = tmp[n];
    b->buf[b->pos] = '\0';
}

static void cb_dec(S1CrashBuf *b, int64_t v) {
    if (v < 0) {
        cb_str(b, "-");
        v = -v;
    }
    char tmp[24];
    int n = 0;
    do {
        tmp[n++] = (char)('0' + (v % 10));
        v /= 10;
    } while (v && n < 22);
    while (n-- > 0 && b->pos + 1 < b->cap) b->buf[b->pos++] = tmp[n];
    b->buf[b->pos] = '\0';
}

static const char *s1_sig_name(int sig) {
    switch (sig) {
        case SIGSEGV: return "SIGSEGV";
        case SIGABRT: return "SIGABRT";
        case SIGBUS:  return "SIGBUS";
        case SIGILL:  return "SIGILL";
        case SIGFPE:  return "SIGFPE";
        case SIGTRAP: return "SIGTRAP";
        default:      return "SIG?";
    }
}

static void cb_addr_sym(S1CrashBuf *b, uint64_t addr) {
    cb_hex(b, addr);
    if (addr < 0x10000u) return;
    Dl_info dli;
    memset(&dli, 0, sizeof(dli));
    if (dladdr((void *)(uintptr_t)addr, &dli) && dli.dli_fname) {
        const char *fname = dli.dli_fname;
        const char *slash = strrchr(fname, '/');
        if (slash && slash[1]) fname = slash + 1;
        cb_str(b, " ");
        cb_str(b, fname);
        cb_str(b, "+");
        cb_hex(b, addr - (uint64_t)(uintptr_t)dli.dli_fbase);
        if (dli.dli_sname) {
            cb_str(b, " (");
            cb_str(b, dli.dli_sname);
            if (addr >= (uint64_t)(uintptr_t)dli.dli_saddr) {
                cb_str(b, "+");
                cb_hex(b, addr - (uint64_t)(uintptr_t)dli.dli_saddr);
            }
            cb_str(b, ")");
        }
    }
}

typedef struct {
    S1CrashBuf *cb;
    int depth;
} S1UnwindCtx;

static _Unwind_Reason_Code s1_unwind_cb(struct _Unwind_Context *ctx, void *arg) {
    S1UnwindCtx *u = (S1UnwindCtx *)arg;
    if (u->depth >= 28) return _URC_END_OF_STACK;
    uintptr_t ip = _Unwind_GetIP(ctx);
    if (!ip) return _URC_END_OF_STACK;
    cb_str(u->cb, "  #");
    if (u->depth < 10) cb_str(u->cb, "0");
    cb_dec(u->cb, u->depth);
    cb_str(u->cb, " ");
    cb_addr_sym(u->cb, (uint64_t)ip);
    cb_str(u->cb, "\n");
    u->depth++;
    return _URC_NO_REASON;
}

static void s1_crash_signal_handler(int sig, siginfo_t *info, void *uctx_raw) {
    int slot = -1;
    for (int i = 0; i < 6; ++i) {
        if (k_crash_sigs[i] == sig) { slot = i; break; }
    }

    if (__atomic_exchange_n(&g_in_crash_handler, 1, __ATOMIC_ACQ_REL) == 0) {
        static char crash_buf[8192];
        S1CrashBuf cb = { crash_buf, 0, sizeof(crash_buf) };
        cb_str(&cb, "=== Schedule I Native Crash Report ===\n");
        cb_str(&cb, "Signal: ");
        cb_dec(&cb, sig);
        cb_str(&cb, " (");
        cb_str(&cb, s1_sig_name(sig));
        cb_str(&cb, ") code=");
        cb_dec(&cb, info ? info->si_code : 0);
        cb_str(&cb, " fault_addr=");
        cb_hex(&cb, info ? (uint64_t)(uintptr_t)info->si_addr : 0);
        cb_str(&cb, "\nPID=");
        cb_dec(&cb, (int64_t)getpid());
        cb_str(&cb, " TID=");
        cb_dec(&cb, (int64_t)syscall(__NR_gettid));
        cb_str(&cb, "\n");
        if (t_last_il2cpp_sym) {
            cb_str(&cb, "Last IL2CPP call on thread: ");
            cb_str(&cb, t_last_il2cpp_sym);
            cb_str(&cb, "\n");
        }
        if (t_last_icall_name) {
            cb_str(&cb, "Last iCall on thread: ");
            cb_str(&cb, t_last_icall_name);
            cb_str(&cb, "\n");
        }
#if defined(__aarch64__)
        if (uctx_raw) {
            const ucontext_t *uc = (const ucontext_t *)uctx_raw;
            uint64_t pc = (uint64_t)uc->uc_mcontext.pc;
            uint64_t lr = (uint64_t)uc->uc_mcontext.regs[30];
            uint64_t sp = (uint64_t)uc->uc_mcontext.sp;
            uint64_t fp = (uint64_t)uc->uc_mcontext.regs[29];
            cb_str(&cb, "PC: "); cb_addr_sym(&cb, pc); cb_str(&cb, "\n");
            cb_str(&cb, "LR: "); cb_addr_sym(&cb, lr); cb_str(&cb, "\n");
            cb_str(&cb, "SP: "); cb_hex(&cb, sp);
            cb_str(&cb, " FP: "); cb_hex(&cb, fp);
            cb_str(&cb, "\nX0="); cb_hex(&cb, (uint64_t)uc->uc_mcontext.regs[0]);
            cb_str(&cb, " X1="); cb_hex(&cb, (uint64_t)uc->uc_mcontext.regs[1]);
            cb_str(&cb, " X2="); cb_hex(&cb, (uint64_t)uc->uc_mcontext.regs[2]);
            cb_str(&cb, " X3="); cb_hex(&cb, (uint64_t)uc->uc_mcontext.regs[3]);
            cb_str(&cb, "\n");
        }
#endif
        cb_str(&cb, "Backtrace:\n");
        S1UnwindCtx uw = { &cb, 0 };
        _Unwind_Backtrace(s1_unwind_cb, &uw);

        if (g_crash_log_path[0]) {
            int fd = open(g_crash_log_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (fd >= 0) {
                ssize_t _w = write(fd, cb.buf, cb.pos);
                (void)_w;
                fsync(fd);
                close(fd);
            }
        }
        __android_log_write(ANDROID_LOG_FATAL, "ScheduleI-Recomp", cb.buf);
    }

    if (slot >= 0 && g_prev_sa_valid[slot]) {
        sigaction(sig, &g_prev_sa[slot], NULL);
        if ((g_prev_sa[slot].sa_flags & SA_SIGINFO) && g_prev_sa[slot].sa_sigaction &&
            g_prev_sa[slot].sa_sigaction != s1_crash_signal_handler) {
            g_prev_sa[slot].sa_sigaction(sig, info, uctx_raw);
            return;
        }
        if (!(g_prev_sa[slot].sa_flags & SA_SIGINFO) &&
            g_prev_sa[slot].sa_handler != SIG_DFL &&
            g_prev_sa[slot].sa_handler != SIG_IGN &&
            g_prev_sa[slot].sa_handler != NULL) {
            g_prev_sa[slot].sa_handler(sig);
            return;
        }
    } else {
        struct sigaction dfl;
        memset(&dfl, 0, sizeof(dfl));
        dfl.sa_handler = SIG_DFL;
        sigaction(sig, &dfl, NULL);
    }
    if (sig == SIGABRT || sig == SIGTRAP) {
        raise(sig);
    }
}

static void s1_install_crash_handlers(const char *dll_path, int clear_old_log) {
    if (dll_path && dll_path[0]) {
        const char *slash = strrchr(dll_path, '/');
        if (slash && (size_t)(slash - dll_path) + 16 < sizeof(g_crash_log_path)) {
            size_t dir_len = (size_t)(slash - dll_path);
            memcpy(g_crash_log_path, dll_path, dir_len);
            memcpy(g_crash_log_path + dir_len, "/crash.log", 11);
            if (clear_old_log) {
                unlink(g_crash_log_path);
            }
        }
    }
    if (!g_alt_stack_installed) {
        stack_t ss;
        ss.ss_sp = g_alt_stack_mem;
        ss.ss_size = sizeof(g_alt_stack_mem);
        ss.ss_flags = 0;
        if (sigaltstack(&ss, NULL) == 0) {
            g_alt_stack_installed = 1;
        }
    }
    for (int i = 0; i < 6; ++i) {
        struct sigaction cur;
        memset(&cur, 0, sizeof(cur));
        if (sigaction(k_crash_sigs[i], NULL, &cur) == 0) {
            if ((cur.sa_flags & SA_SIGINFO) && cur.sa_sigaction == s1_crash_signal_handler) {
                continue;
            }
        }
        struct sigaction sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_sigaction = s1_crash_signal_handler;
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
        if (sigaction(k_crash_sigs[i], &sa, &g_prev_sa[i]) == 0) {
            g_prev_sa_valid[i] = 1;
        }
    }
}
#endif

/* Synthetic stubs for Android-only UnityEngine.AudioSettings/Mobile class & callbacks that
 * do not exist in the Windows GameAssembly.dll (prevents UnityPlayerLoop NULL-unbox SIGSEGV). */
static uint64_t g_audio_settings_class = 0;
static uint8_t g_synth_audio_mobile_class[128] = {0};
static uint8_t g_synth_mute_enabled_method[64] = {0};
static uint8_t g_synth_mute_changed_method[64] = {0};
static uint8_t g_boxed_false[32] = {0};
#define S1_SYNTH_AUDIO_MOBILE_CLASS ((uint64_t)(uintptr_t)g_synth_audio_mobile_class)
#define S1_SYNTH_MUTE_ENABLED       ((uint64_t)(uintptr_t)g_synth_mute_enabled_method)
#define S1_SYNTH_MUTE_CHANGED       ((uint64_t)(uintptr_t)g_synth_mute_changed_method)
#define S1_ITER_NESTED_DONE         UINT64_C(0x53314e4553544544)
#define S1_ITER_SYNTH_1             UINT64_C(0x53314d4f42494c01)
#define S1_ITER_SYNTH_2             UINT64_C(0x53314d4f42494c02)
#define S1_ITER_SYNTH_DONE          UINT64_C(0x53314d4f42494c03)

/* Android Gamepad -> Unity InputSystem XInputControllerWindows bridge.
 * Windows GameAssembly.dll only includes XInput/HID layouts (AndroidSupport is #if UNITY_ANDROID),
 * so we capture Android's physical gamepad (e.g. AYN Odin 3 Xbox Wireless Controller) in
 * Schedule1UnityActivity and inject a standard XInputControllerWindows device + 'XINP' StateEvents
 * directly into Unity's NativeInputSystem on the Unity main thread. */
typedef struct __attribute__((packed)) {
    uint16_t buttons;
    uint8_t  left_trigger;
    uint8_t  right_trigger;
    int16_t  left_stick_x;
    int16_t  left_stick_y;
    int16_t  right_stick_x;
    int16_t  right_stick_y;
} S1XInputState; /* 12 bytes */

typedef struct __attribute__((packed)) {
    uint32_t      type;          /* FourCC('S','T','A','T') = 0x53544154 */
    uint16_t      size_in_bytes; /* 36 (0x24) */
    uint16_t      device_id;
    double        time;
    int32_t       event_id;
    uint32_t      state_format;  /* FourCC('X','I','N','P') = 0x58494E50 */
    S1XInputState state;
} S1XInputStateEvent; /* 36 bytes */

#define S1_GP_QUEUE_CAP 32
static pthread_mutex_t g_gp_lock = PTHREAD_MUTEX_INITIALIZER;
static S1XInputState g_gp_state = {0};
static S1XInputState g_gp_queue[S1_GP_QUEUE_CAP];
static uint32_t g_gp_q_head = 0;
static uint32_t g_gp_q_tail = 0;
static volatile int g_gp_connected = 0;
static volatile int g_gp_dirty = 0;
static volatile int g_gp_input_sys_ready = 0;
static int g_gp_discovered = 0;
static int g_gp_device_id = 0;
static int g_gp_log_events = 0;
static double g_gp_last_btn_time = -1.0;
static uint16_t g_gp_last_sent_buttons = 0;
static pthread_t g_gp_main_thread;
static int g_gp_has_main_thread = 0;
static __thread int g_gp_in_pump = 0;
static uint64_t g_native_input_sys_class = 0;
static uint64_t g_method_notify_device_discovered = 0;
static uint64_t g_method_notify_before_update = 0;
static uint64_t g_method_notify_update = 0;
static int (*g_fn_alloc_device_id)(void) = NULL;
static void (*g_fn_queue_input_event)(void *) = NULL;
static double (*g_fn_get_current_time)(void) = NULL;
static uint64_t g_gp_invoke_buf = 0; /* guest buffer for NotifyDeviceDiscovered args */

static void s1_gamepad_resolve_methods(void) {
    if (!g_native_input_sys_class || g_method_notify_device_discovered) return;
    extern uint64_t il2cpp_class_get_method_from_name(uint64_t klass, const char *name, int args_count);
    g_method_notify_device_discovered = il2cpp_class_get_method_from_name(g_native_input_sys_class, "NotifyDeviceDiscovered", 2);
    g_method_notify_before_update = il2cpp_class_get_method_from_name(g_native_input_sys_class, "NotifyBeforeUpdate", 1);
    g_method_notify_update = il2cpp_class_get_method_from_name(g_native_input_sys_class, "NotifyUpdate", 2);
    S1_LOG("[gamepad] Resolved NativeInputSystem methods: discovered=0x%llx beforeUpdate=0x%llx update=0x%llx alloc=%p queue=%p time=%p",
           (unsigned long long)g_method_notify_device_discovered,
           (unsigned long long)g_method_notify_before_update,
           (unsigned long long)g_method_notify_update,
           (void *)(uintptr_t)g_fn_alloc_device_id,
           (void *)(uintptr_t)g_fn_queue_input_event,
           (void *)(uintptr_t)g_fn_get_current_time);
}

static void s1_gamepad_pump_main_thread(S1Runtime *rt, uint64_t invoke_guest_fn) {
    if (!g_gp_input_sys_ready || !g_gp_connected || g_gp_in_pump) return;
    if (g_gp_has_main_thread && !pthread_equal(pthread_self(), g_gp_main_thread)) return;
    g_gp_in_pump = 1;

    if (!g_gp_discovered) {
        if (!g_method_notify_device_discovered) s1_gamepad_resolve_methods();
        if (!g_method_notify_device_discovered || !g_fn_alloc_device_id || !g_fn_queue_input_event) {
            g_gp_in_pump = 0;
            return;
        }
        int dev_id = g_fn_alloc_device_id();
        if (dev_id <= 0) {
            g_gp_in_pump = 0;
            return;
        }
        g_gp_device_id = dev_id;
        g_gp_discovered = 1;

        static const char k_xinput_desc[] =
            "{\"interface\":\"XInput\","
            "\"type\":\"XInputControllerWindows\","
            "\"product\":\"Xbox Wireless Controller\","
            "\"manufacturer\":\"Microsoft\","
            "\"capabilities\":\"{\\\"type\\\":0,\\\"subType\\\":1,\\\"flags\\\":0}\"}";
        extern void *il2cpp_string_new(const char *str);
        uint64_t desc_str = (uint64_t)(uintptr_t)il2cpp_string_new(k_xinput_desc);
        if (!g_gp_invoke_buf) {
            g_gp_invoke_buf = s1_guest_alloc(rt, 64, 1);
        }
        if (desc_str && g_gp_invoke_buf) {
            int32_t *p_dev_id = (int32_t *)(uintptr_t)(g_gp_invoke_buf + 0);
            uint64_t *p_params = (uint64_t *)(uintptr_t)(g_gp_invoke_buf + 16);
            uint64_t *p_exc = (uint64_t *)(uintptr_t)(g_gp_invoke_buf + 40);
            *p_dev_id = dev_id;
            p_params[0] = (uint64_t)(uintptr_t)p_dev_id;
            p_params[1] = desc_str;
            *p_exc = 0;
            uint64_t drax = 0;
            int drc = s1_call_win64_6(rt, invoke_guest_fn,
                                      g_method_notify_device_discovered, 0,
                                      (uint64_t)(uintptr_t)p_params,
                                      (uint64_t)(uintptr_t)p_exc,
                                      0, 0, &drax, NULL);
            S1_LOG("[gamepad] Registered virtual XInputControllerWindows deviceId=%d rc=%d exc=0x%llx",
                   dev_id, drc, (unsigned long long)*p_exc);
        }
        g_gp_dirty = 1;
    }

    if (g_gp_discovered && g_gp_dirty && g_fn_queue_input_event && g_fn_get_current_time) {
        double now = g_fn_get_current_time();
        S1XInputState st;
        int have_ev = 0;
        pthread_mutex_lock(&g_gp_lock);
        if (g_gp_q_head != g_gp_q_tail) {
            S1XInputState peek = g_gp_queue[g_gp_q_head & (S1_GP_QUEUE_CAP - 1)];
            /* If this is an immediate button release right after a press (<40ms), hold the
             * pressed state for at least 1 full frame (~40ms) so 30fps menus & polled input see it! */
            if (peek.buttons != g_gp_last_sent_buttons &&
                g_gp_last_sent_buttons != 0 &&
                g_gp_last_btn_time >= 0.0 &&
                (now - g_gp_last_btn_time) < 0.045) {
                pthread_mutex_unlock(&g_gp_lock);
                g_gp_in_pump = 0;
                return;
            }
            st = peek;
            g_gp_q_head++;
            have_ev = 1;
            if (g_gp_q_head == g_gp_q_tail) {
                g_gp_dirty = 0;
            }
        } else if (g_gp_dirty) {
            st = g_gp_state;
            g_gp_dirty = 0;
            have_ev = 1;
        }
        pthread_mutex_unlock(&g_gp_lock);

        if (have_ev) {
            if (st.buttons != g_gp_last_sent_buttons) {
                g_gp_last_sent_buttons = st.buttons;
                g_gp_last_btn_time = now;
            }
            S1XInputStateEvent ev;
            memset(&ev, 0, sizeof(ev));
            ev.type = 0x53544154u;         /* 'STAT' */
            ev.size_in_bytes = (uint16_t)sizeof(ev); /* 36 */
            ev.device_id = (uint16_t)g_gp_device_id;
            ev.time = now;
            ev.event_id = 0;
            ev.state_format = 0x58494E50u; /* 'XINP' */
            ev.state = st;
            g_fn_queue_input_event(&ev);
            if (g_gp_log_events < 25) {
                g_gp_log_events++;
                S1_LOG("[gamepad] Queued XINP StateEvent #%d dev=%d t=%.3f btn=0x%04x lt=%u rt=%u lx=%d ly=%d rx=%d ry=%d",
                       g_gp_log_events, g_gp_device_id, ev.time,
                       st.buttons, st.left_trigger, st.right_trigger,
                       st.left_stick_x, st.left_stick_y, st.right_stick_x, st.right_stick_y);
            }
        }
    }
    g_gp_in_pump = 0;
}

static const char *lookup_icall_sig(const char *name) {
    if (!name) return "I";
    /* Exact match first */
    for (size_t i = 0; i < s1_icall_sig_count; ++i) {
        if (s1_icall_sigs[i].name && strcmp(s1_icall_sigs[i].name, name) == 0) {
            return s1_icall_sigs[i].sig;
        }
    }
    /* Match ignoring overload parameter list "(...)" if Unity passes full signature */
    const char *paren = strchr(name, '(');
    if (paren) {
        size_t base_len = (size_t)(paren - name);
        for (size_t i = 0; i < s1_icall_sig_count; ++i) {
            if (s1_icall_sigs[i].name &&
                strncmp(s1_icall_sigs[i].name, name, base_len) == 0 &&
                s1_icall_sigs[i].name[base_len] == '\0') {
                return s1_icall_sigs[i].sig;
            }
        }
    }
    return "IIIIIIIIIIIIIIIIII"; /* Fallback: up to 17 GPR/pointer args, int/ptr return */
}

static uint64_t s1_get_streaming_assets_path(void) {
    extern void *il2cpp_string_new(const char *str);
    char wpath[1024];
    size_t pos = 0;
    if (g_data_dir[0] == '/') {
        wpath[pos++] = 'C';
        wpath[pos++] = ':';
    }
    for (size_t i = 0; g_data_dir[i] && pos + 32 < sizeof(wpath); ++i) {
        wpath[pos++] = (g_data_dir[i] == '/') ? '\\' : g_data_dir[i];
    }
    snprintf(wpath + pos, sizeof(wpath) - pos, "\\StreamingAssets");
    return (uint64_t)(uintptr_t)il2cpp_string_new(wpath);
}

static uint64_t register_native_icall_sig(const char *name, void *native_fn, const char *override_sig) {
    if (name && !strcmp(name, "UnityEngine.Application::get_streamingAssetsPath")) {
        native_fn = (void *)(uintptr_t)s1_get_streaming_assets_path;
    }
    pthread_mutex_lock(&g_init_lock);
    for (size_t i = 0; i < g_icall_count; ++i) {
        if (strcmp(g_icalls[i].name, name) == 0) {
            g_icalls[i].native_fn = native_fn;
            if (override_sig) snprintf(g_icalls[i].sig, sizeof(g_icalls[i].sig), "%s", override_sig);
            pthread_mutex_unlock(&g_init_lock);
            return S1_ICALL_THUNK_BASE + (uint64_t)i * 16;
        }
    }
    if (g_icall_count >= S1_MAX_NATIVE_ICALLS) {
        pthread_mutex_unlock(&g_init_lock);
        return 0;
    }
    size_t idx = g_icall_count++;
    snprintf(g_icalls[idx].name, sizeof(g_icalls[idx].name), "%s", name);
    g_icalls[idx].native_fn = native_fn;
    snprintf(g_icalls[idx].sig, sizeof(g_icalls[idx].sig), "%s", override_sig ? override_sig : lookup_icall_sig(name));
    pthread_mutex_unlock(&g_init_lock);
    return S1_ICALL_THUNK_BASE + (uint64_t)idx * 16;
}

static uint64_t register_native_icall(const char *name, void *native_fn) {
    return register_native_icall_sig(name, native_fn, NULL);
}

/* Thread-local native iCall exception bridge so [[noreturn]] il2cpp_raise_exception()
 * called from libunity.so unwinds cleanly back into the active Win64 guest stack! */
static __thread sigjmp_buf g_icall_jmp[16];
static __thread int g_icall_depth = 0;
static __thread uint64_t g_icall_raised_ex = 0;

/* Universal Win64 x86-64 -> native ARM64 AAPCS64 / SysV x86-64 scalar iCall invoker.
 * Covers 100% of all 2,917 Schedule I InternalCalls (0 >8B value-type params!).
 */
int s1_invoke_native_icall(SeCpu *c, size_t idx) {
    if (idx >= g_icall_count || !g_icalls[idx].native_fn) {
        c->error = SE_TARGET;
        return SE_TARGET;
    }
    S1NativeICall *ic = &g_icalls[idx];
    const char *sig = ic->sig;
    char ret_kind = sig[0] ? sig[0] : 'V';
    const char *ps = sig[0] ? (sig + 1) : "";

    /* Extract Win64 arguments positionally (slot k: k<4 -> rcx/rdx/r8/r9 or xmm0..3; k>=4 -> [rsp+8+k*8]) */
    uint64_t gpr[24] = {0};
    double fpr[8] = {0};
    float f32[8] = {0};
    int ng = 0, nf = 0, nf32 = 0, nf64 = 0;
    static const int win64_reg[4] = {1, 2, 8, 9}; /* RCX, RDX, R8, R9 */

    for (size_t k = 0; ps[k] && k < 24; ++k) {
        char pk = ps[k];
        if (pk == 'F') {
            uint32_t bits = 0;
            if (k < 4) memcpy(&bits, c->xmm[k], 4);
            else bits = (uint32_t)se_load(c, c->r[4] + 8 + k * 8, 4);
            float fv = 0.0f;
            memcpy(&fv, &bits, 4);
            if (nf < 8) f32[nf++] = fv;
            nf32++;
        } else if (pk == 'D') {
            uint64_t bits = 0;
            if (k < 4) memcpy(&bits, c->xmm[k], 8);
            else bits = se_load(c, c->r[4] + 8 + k * 8, 8);
            double dv = 0.0;
            memcpy(&dv, &bits, 8);
            if (nf < 8) fpr[nf++] = dv;
            nf64++;
        } else {
            uint64_t v = (k < 4) ? c->r[win64_reg[k]] : se_load(c, c->r[4] + 8 + k * 8, 8);
            if (ng < 24) gpr[ng++] = v;
        }
        if (c->error) return c->error;
    }

    uint64_t ires = 0;
    float f32res = 0.0f;
    double f64res = 0.0;

    /* Windows DXBC ComputeShaders (e.g. WetMaskShader.compute) have 0 Vulkan kernels on Android.
     * Short-circuit kernel-indexed ComputeShader calls cleanly so Unity does not throw 5x/frame SEH exceptions! */
    if (ic->name[0] == 'U' && strncmp(ic->name, "UnityEngine.ComputeShader::", 27) == 0) {
        const char *m = ic->name + 27;
        if (!strcmp(m, "Dispatch") || !strcmp(m, "SetTexture") ||
            !strcmp(m, "Internal_SetBuffer") || !strcmp(m, "SetConstantComputeBuffer")) {
            c->r[0] = 0;
            uint64_t ra = se_load(c, c->r[4], 8);
            c->r[4] += 8;
            c->rip = ra;
            return SE_OK;
        }
    }

    /* Track when Unity.InputSystem registers its device-discovered callback & handle virtual XInput IOCTL */
    if (ic->name[0] == 'U' && strncmp(ic->name, "UnityEngineInternal.Input.NativeInputSystem::", 45) == 0) {
        const char *m = ic->name + 45;
        if (!strcmp(m, "set_hasDeviceDiscoveredCallback") && gpr[0] != 0) {
            g_gp_main_thread = pthread_self();
            g_gp_has_main_thread = 1;
            g_gp_input_sys_ready = 1;
            S1_LOG("[gamepad] NativeInputSystem ready (hasDeviceDiscoveredCallback=1)");
        } else if (!strcmp(m, "IOCTL") && g_gp_discovered && (int)gpr[0] == g_gp_device_id) {
            uint32_t code = (uint32_t)gpr[1];
            uint8_t *buf = (uint8_t *)(uintptr_t)gpr[2];
            int sz = (int)gpr[3];
            int64_t ires_ioctl = -1; /* InputDeviceCommand.GenericFailure by default */
            if (code == 0x51454E42u /* 'QENB' QueryEnabledStateCommand */ ||
                code == 0x5152554Eu /* 'QRUN' QueryCanRunInBackground */) {
                /* NativeInputSystem.IOCTL passes payloadPtr (after the 8-byte header), so sz==1 -> buf[0]! */
                if (buf && sz >= 1) buf[0] = 1;
                ires_ioctl = 0; /* GenericSuccess */
            } else if (code == 0x454E424Cu /* 'ENBL' */ ||
                       code == 0x4453424Cu /* 'DSBL' */ ||
                       code == 0x52534554u /* 'RSET' */) {
                ires_ioctl = 0;
            } else if (code == 0x53594E43u /* 'SYNC' RequestSyncCommand */) {
                g_gp_dirty = 1;
                ires_ioctl = 0;
            }
            static int gp_ioctl_logs = 0;
            if (gp_ioctl_logs < 16) {
                gp_ioctl_logs++;
                S1_LOG("[gamepad] IOCTL #%d dev=%d code='%c%c%c%c' (0x%08x) sz=%d -> %lld",
                       gp_ioctl_logs, (int)gpr[0],
                       (int)((code >> 24) & 0xFF), (int)((code >> 16) & 0xFF),
                       (int)((code >> 8) & 0xFF), (int)(code & 0xFF),
                       code, sz, (long long)ires_ioctl);
            }
            c->r[0] = (uint64_t)ires_ioctl;
            uint64_t ra = se_load(c, c->r[4], 8);
            if (c->error) return c->error;
            c->r[4] += 8;
            c->rip = ra;
            return SE_OK;
        }
    }

    t_last_icall_name = ic->name;

    volatile int jumped = 0;
    int has_jmp = (g_icall_depth < 16);
    if (has_jmp) {
        g_icall_depth++;
        if (sigsetjmp(g_icall_jmp[g_icall_depth - 1], 0) != 0) {
            jumped = 1;
        }
    }

    /* On ARM64 AAPCS64: x0..x7 hold gpr[0..7], v0..v7 hold f32[0..7]/fpr[0..7] (max 6 FP across all
     * 2,917 iCalls, 0 mixed F/D), and stack slots [sp+0], [sp+8], ... hold gpr[8..17] (max 17 GPR). */
    if (!jumped && nf == 0) {
        if (ret_kind == 'F') {
            typedef float (*fn_t)(
                uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t,
                uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t,
                uint64_t, uint64_t);
            f32res = ((fn_t)ic->native_fn)(
                gpr[0], gpr[1], gpr[2], gpr[3], gpr[4], gpr[5], gpr[6], gpr[7],
                gpr[8], gpr[9], gpr[10], gpr[11], gpr[12], gpr[13], gpr[14], gpr[15],
                gpr[16], gpr[17]);
        } else if (ret_kind == 'D') {
            typedef double (*fn_t)(
                uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t,
                uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t,
                uint64_t, uint64_t);
            f64res = ((fn_t)ic->native_fn)(
                gpr[0], gpr[1], gpr[2], gpr[3], gpr[4], gpr[5], gpr[6], gpr[7],
                gpr[8], gpr[9], gpr[10], gpr[11], gpr[12], gpr[13], gpr[14], gpr[15],
                gpr[16], gpr[17]);
        } else {
            typedef uint64_t (*fn_t)(
                uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t,
                uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t,
                uint64_t, uint64_t);
            ires = ((fn_t)ic->native_fn)(
                gpr[0], gpr[1], gpr[2], gpr[3], gpr[4], gpr[5], gpr[6], gpr[7],
                gpr[8], gpr[9], gpr[10], gpr[11], gpr[12], gpr[13], gpr[14], gpr[15],
                gpr[16], gpr[17]);
        }
    } else if (!jumped && nf64 == 0) {
        /* All FP args are float32 (<= 8 -> v0..v7; gpr[8..17] -> stack [sp+0..]) */
        if (ret_kind == 'F') {
            typedef float (*fn_t)(
                uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t,
                float, float, float, float, float, float, float, float,
                uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t,
                uint64_t, uint64_t);
            f32res = ((fn_t)ic->native_fn)(
                gpr[0], gpr[1], gpr[2], gpr[3], gpr[4], gpr[5], gpr[6], gpr[7],
                f32[0], f32[1], f32[2], f32[3], f32[4], f32[5], f32[6], f32[7],
                gpr[8], gpr[9], gpr[10], gpr[11], gpr[12], gpr[13], gpr[14], gpr[15],
                gpr[16], gpr[17]);
        } else {
            typedef uint64_t (*fn_t)(
                uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t,
                float, float, float, float, float, float, float, float,
                uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t,
                uint64_t, uint64_t);
            ires = ((fn_t)ic->native_fn)(
                gpr[0], gpr[1], gpr[2], gpr[3], gpr[4], gpr[5], gpr[6], gpr[7],
                f32[0], f32[1], f32[2], f32[3], f32[4], f32[5], f32[6], f32[7],
                gpr[8], gpr[9], gpr[10], gpr[11], gpr[12], gpr[13], gpr[14], gpr[15],
                gpr[16], gpr[17]);
        }
    } else if (!jumped) {
        /* Double FP args (<= 8 -> v0..v7; gpr[8..17] -> stack [sp+0..]) */
        if (ret_kind == 'D') {
            typedef double (*fn_t)(
                uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t,
                double, double, double, double, double, double, double, double,
                uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t,
                uint64_t, uint64_t);
            f64res = ((fn_t)ic->native_fn)(
                gpr[0], gpr[1], gpr[2], gpr[3], gpr[4], gpr[5], gpr[6], gpr[7],
                fpr[0], fpr[1], fpr[2], fpr[3], fpr[4], fpr[5], fpr[6], fpr[7],
                gpr[8], gpr[9], gpr[10], gpr[11], gpr[12], gpr[13], gpr[14], gpr[15],
                gpr[16], gpr[17]);
        } else {
            typedef uint64_t (*fn_t)(
                uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t,
                double, double, double, double, double, double, double, double,
                uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t,
                uint64_t, uint64_t);
            ires = ((fn_t)ic->native_fn)(
                gpr[0], gpr[1], gpr[2], gpr[3], gpr[4], gpr[5], gpr[6], gpr[7],
                fpr[0], fpr[1], fpr[2], fpr[3], fpr[4], fpr[5], fpr[6], fpr[7],
                gpr[8], gpr[9], gpr[10], gpr[11], gpr[12], gpr[13], gpr[14], gpr[15],
                gpr[16], gpr[17]);
        }
    }
    if (has_jmp) g_icall_depth--;
    if (jumped) {
        uint64_t ex = g_icall_raised_ex;
        g_icall_raised_ex = 0;
        uint64_t ra = se_load(c, c->r[4], 8);
        c->error = 0;
        static uint64_t g_icall_eh_keys[64];
        static int g_icall_eh_n = 0;
        uint64_t key = ra ^ ((uint64_t)idx << 48);
        int seen = 0;
        for (int i = 0; i < g_icall_eh_n; ++i) {
            if (g_icall_eh_keys[i] == key) { seen = 1; break; }
        }
        if (!seen && g_icall_eh_n < 64) {
            g_icall_eh_keys[g_icall_eh_n++] = key;
            S1_LOG("[icall_eh #%d] '%s' ra=0x%llx gpr0=0x%llx gpr1=0x%llx ex=0x%llx",
                   g_icall_eh_n, ic->name, (unsigned long long)ra,
                   (unsigned long long)gpr[0], (unsigned long long)gpr[1],
                   (unsigned long long)ex);
        }
        c->r[1] = ex;
        if (!g_va_raise_exception) {
            c->error = SE_TARGET;
            return SE_TARGET;
        }
        c->rip = g_va_raise_exception;
        extern int s1_dispatch_target(SeCpu *c, uint64_t target);
        return s1_dispatch_target(c, g_va_raise_exception);
    }

    if (ret_kind == 'F') {
        uint32_t bits = 0;
        memcpy(&bits, &f32res, 4);
        memset(c->xmm[0], 0, 16);
        memcpy(c->xmm[0], &bits, 4);
        c->r[0] = bits;
    } else if (ret_kind == 'D') {
        uint64_t bits = 0;
        memcpy(&bits, &f64res, 8);
        memset(c->xmm[0], 0, 16);
        memcpy(c->xmm[0], &bits, 8);
        c->r[0] = bits;
    } else {
        /* Register native ARM64 memory allocated by Unity (only needed if outside catch-all identity range) */
        if (ires >= UINT64_C(0x10000) && c->platform_context) {
            uint64_t ua = ires & UINT64_C(0x00ffffffffffffff);
            if (ua < UINT64_C(0x200000000) || ua >= UINT64_C(0x7ef000000000)) {
                S1Runtime *rt = (S1Runtime *)c->platform_context;
                if (!strcmp(ic->name, "__liveness_reallocate")) {
                    size_t sz = (size_t)gpr[1];
                    if (sz > 0) {
                        s1_guest_register_host(rt, (void *)(uintptr_t)ires, sz, 1);
                        s1_runtime_sync_cpu(rt, c);
                    }
                } else if (strstr(ic->name, "::Malloc") || strstr(ic->name, "::AllocateBuffer")) {
                    size_t sz = (size_t)gpr[0];
                    if (sz == 0) sz = 4096;
                    s1_guest_register_host(rt, (void *)(uintptr_t)ires, sz, 1);
                    s1_runtime_sync_cpu(rt, c);
                } else if (strstr(ic->name, "ImageData") || strstr(ic->name, "VertexData") ||
                           strstr(ic->name, "IndexData") || strstr(ic->name, "LockBuffer")) {
                    s1_guest_register_host(rt, (void *)(uintptr_t)ires, 65536, 1);
                    s1_runtime_sync_cpu(rt, c);
                }
            }
        }
        c->r[0] = ires;
    }

    uint64_t ra = se_load(c, c->r[4], 8);
    if (c->error) return c->error;
    c->r[4] += 8;
    c->rip = ra;
    return SE_OK;
}

__attribute__((visibility("default")))
void s1_set_paths(const char *gameassembly_dll_path, const char *data_dir) {
    pthread_mutex_lock(&g_init_lock);
    if (gameassembly_dll_path) snprintf(g_gameassembly_path, sizeof(g_gameassembly_path), "%s", gameassembly_dll_path);
    if (data_dir) snprintf(g_data_dir, sizeof(g_data_dir), "%s", data_dir);
#ifdef __ANDROID__
    s1_install_crash_handlers(g_gameassembly_path, 1);
#endif
    S1_LOG("Configured paths: dll='%s' data='%s'", g_gameassembly_path, g_data_dir);
    pthread_mutex_unlock(&g_init_lock);
}

static S1Runtime *ensure_runtime(void) {
    pthread_mutex_lock(&g_init_lock);
    if (!g_rt) {
        const char *dll = g_gameassembly_path[0] ? g_gameassembly_path : getenv("S1_GAMEASSEMBLY_DLL");
        const char *ddir = g_data_dir[0] ? g_data_dir : getenv("S1_DATA_DIR");
        if (!dll || !dll[0]) {
            S1_LOG("ERROR: GameAssembly.dll path not configured (call s1_set_paths or set S1_GAMEASSEMBLY_DLL)");
            pthread_mutex_unlock(&g_init_lock);
            return NULL;
        }
        g_rt = s1_runtime_create(dll, ddir ? ddir : "");
        if (g_rt) {
            g_va_object_get_class = s1_resolve_pe_export(g_rt, "il2cpp_object_get_class");
            g_va_array_length     = s1_resolve_pe_export(g_rt, "il2cpp_array_length");
            g_va_string_length    = s1_resolve_pe_export(g_rt, "il2cpp_string_length");
            g_va_string_chars     = s1_resolve_pe_export(g_rt, "il2cpp_string_chars");
            g_va_runtime_invoke   = s1_resolve_pe_export(g_rt, "il2cpp_runtime_invoke");
            g_va_gc_disable       = s1_resolve_pe_export(g_rt, "il2cpp_gc_disable");
            g_va_raise_exception  = s1_resolve_pe_export(g_rt, "il2cpp_raise_exception");
            uint64_t rax = 0, steps = 0;
            uint64_t ep = s1_runtime_entry_point(g_rt);
            uint64_t base = s1_runtime_image_base(g_rt);
            int rc = s1_call_win64(g_rt, ep, base, 1, 0, 0, &rax, &steps);
            S1_LOG("Bootstrapped GameAssembly.dll DllMain (0x%llx): rc=%d rax=0x%llx steps=%llu",
                   (unsigned long long)ep, rc, (unsigned long long)rax, (unsigned long long)steps);
#ifdef __ANDROID__
            /* Re-verify crash handlers after libunity.so init so our handler sits atop Unity's */
            s1_install_crash_handlers(g_gameassembly_path, 0);
#endif
        }
    }
    pthread_mutex_unlock(&g_init_lock);
    return g_rt;
}

uint64_t s1_il2cpp_trampoline(
    const char *sym,
    uint64_t guest_fn,
    uint64_t a0,
    uint64_t a1,
    uint64_t a2,
    uint64_t a3,
    uint64_t a4,
    uint64_t a5
) {
    (void)a4;
    (void)a5;
    S1Runtime *rt = g_rt;
    if (__builtin_expect(!rt, 0)) {
        rt = ensure_runtime();
        if (!rt) return 0;
    }
    t_last_il2cpp_sym = sym;

    /* Ultra-hot O(1) native fast paths using dynamically resolved PE export VAs:
     * Bypasses ~45 strcmp() calls + Win64 CPU context setup/teardown on the hottest per-frame
     * UnityEngine <-> IL2CPP calls with ZERO hardcoded game addresses. */
    if (guest_fn == g_va_object_get_class && guest_fn) {
        return a0 ? *(uint64_t *)(uintptr_t)a0 : 0;
    } else if (guest_fn == g_va_array_length && guest_fn) {
        return a0 ? (uint64_t)*(uint32_t *)(uintptr_t)(a0 + 0x18) : 0;
    } else if (guest_fn == g_va_string_length && guest_fn) {
        return a0 ? (uint64_t)*(uint32_t *)(uintptr_t)(a0 + 0x10) : 0;
    } else if (guest_fn == g_va_string_chars && guest_fn) {
        return a0 ? (a0 + 0x14) : 0;
    } else if (guest_fn == g_va_runtime_invoke && guest_fn) {
        if (__builtin_expect(a0 != S1_SYNTH_MUTE_ENABLED && a0 != S1_SYNTH_MUTE_CHANGED, 1)) {
            if (__builtin_expect(g_gp_input_sys_ready && g_gp_connected && (!g_gp_discovered || g_gp_dirty), 0)) {
                s1_gamepad_pump_main_thread(rt, guest_fn);
            }
            if (a1) s1_guest_register_host(rt, (void *)(uintptr_t)a1, 64, 1);
            if (a2) s1_guest_register_host(rt, (void *)(uintptr_t)a2, 128, 1);
            if (a3) s1_guest_register_host(rt, (void *)(uintptr_t)a3, 64, 1);
            uint64_t rax_fast = 0, steps_fast = 0;
            int rc_fast = s1_call_win64_6(rt, guest_fn, a0, a1, a2, a3, a4, a5, &rax_fast, &steps_fast);
            if (__builtin_expect(rc_fast == SE_OK, 1)) return rax_fast;
            {
                const char *mname = "";
                if (a0 >= UINT64_C(0x10000)) {
                    extern uint64_t il2cpp_method_get_name(uint64_t);
                    uint64_t nm_ptr = il2cpp_method_get_name(a0);
                    if (nm_ptr >= UINT64_C(0x10000)) mname = (const char *)(uintptr_t)nm_ptr;
                }
                S1_LOG("il2cpp call %s (0x%llx, m='%s') stopped rc=%d untranslated=0x%llx import='%s' steps=%llu",
                       sym, (unsigned long long)guest_fn, mname, rc_fast,
                       (unsigned long long)s1_runtime_last_untranslated_rip(rt),
                       s1_runtime_last_unimplemented_import(rt),
                       (unsigned long long)steps_fast);
            }
            return rax_fast;
        }
    } else if (sym[7] == 'g' && sym[8] == 'c' && sym[9] == '_' && sym[10] == 'w' &&
               !strcmp(sym, "il2cpp_gc_wbarrier_set_field")) {
        if (a1 >= UINT64_C(0x10000)) *(uint64_t *)(uintptr_t)a1 = a2;
        return 0;
    }

    static int trace_init = -1;
    if (trace_init < 0) trace_init = getenv("S1_TRACE_IL2CPP") ? 1 : 0;
    if (trace_init && strcmp(sym, "il2cpp_add_internal_call") != 0) {
        S1_LOG("CALL %s(a0=0x%llx, a1=0x%llx, a2=0x%llx, a3=0x%llx)",
               sym, (unsigned long long)a0, (unsigned long long)a1,
               (unsigned long long)a2, (unsigned long long)a3);
    }

    /* Synthetic Android-only UnityEngine.AudioSettings/Mobile class & methods */
    if (a0 == S1_SYNTH_AUDIO_MOBILE_CLASS) {
        if (!strcmp(sym, "il2cpp_class_get_name")) return (uint64_t)(uintptr_t)"Mobile";
        if (!strcmp(sym, "il2cpp_class_get_namespace")) return (uint64_t)(uintptr_t)"UnityEngine";
        if (!strcmp(sym, "il2cpp_class_get_declaring_type")) return g_audio_settings_class;
        if (!strcmp(sym, "il2cpp_class_get_parent") ||
            !strcmp(sym, "il2cpp_class_get_nested_types")) return 0;
        if (!strcmp(sym, "il2cpp_class_get_method_from_name") && a1) {
            const char *mname = (const char *)(uintptr_t)a1;
            if (!strcmp(mname, "InvokeIsStopAudioOutputOnMuteEnabled")) return S1_SYNTH_MUTE_ENABLED;
            if (!strcmp(mname, "InvokeOnMuteStateChanged")) return S1_SYNTH_MUTE_CHANGED;
            return 0;
        }
        if (!strcmp(sym, "il2cpp_class_get_methods") && a1) {
            uint64_t *iter = (uint64_t *)(uintptr_t)a1;
            if (*iter == 0) { *iter = S1_ITER_SYNTH_1; return S1_SYNTH_MUTE_ENABLED; }
            if (*iter == S1_ITER_SYNTH_1) { *iter = S1_ITER_SYNTH_2; return S1_SYNTH_MUTE_CHANGED; }
            *iter = S1_ITER_SYNTH_DONE;
            return 0;
        }
        if ((!strcmp(sym, "il2cpp_array_new") ||
             !strcmp(sym, "il2cpp_array_new_specific") ||
             !strcmp(sym, "il2cpp_array_new_full")) && g_audio_settings_class) {
            /* Substitute real AudioSettings class so guest il2cpp_array_new allocates a valid array */
            a0 = g_audio_settings_class;
        } else {
            return 0;
        }
    }
    if (a0 == S1_SYNTH_MUTE_ENABLED || a0 == S1_SYNTH_MUTE_CHANGED) {
        int is_enabled = (a0 == S1_SYNTH_MUTE_ENABLED);
        if (!strcmp(sym, "il2cpp_method_get_name")) {
            return (uint64_t)(uintptr_t)(is_enabled ? "InvokeIsStopAudioOutputOnMuteEnabled" : "InvokeOnMuteStateChanged");
        }
        if (!strcmp(sym, "il2cpp_method_get_param_count")) return is_enabled ? 0 : 1;
        if (!strcmp(sym, "il2cpp_method_get_flags")) {
            if (a1) *(uint32_t *)(uintptr_t)a1 = 0;
            return 0x0096; /* PUBLIC | STATIC | HIDEBYSIG */
        }
        if (!strcmp(sym, "il2cpp_method_is_instance") ||
            !strcmp(sym, "il2cpp_method_is_generic") ||
            !strcmp(sym, "il2cpp_method_is_inflated")) return 0;
        if (!strcmp(sym, "il2cpp_method_get_class") ||
            !strcmp(sym, "il2cpp_method_get_declaring_type")) return S1_SYNTH_AUDIO_MOBILE_CLASS;
        if (!strcmp(sym, "il2cpp_runtime_invoke") || !strcmp(sym, "il2cpp_runtime_invoke_convert_args")) {
            if (a3) *(uint64_t *)(uintptr_t)a3 = 0; /* *exc = NULL */
            return is_enabled ? (uint64_t)(uintptr_t)g_boxed_false : 0;
        }
        return 0;
    }
    if (!strcmp(sym, "il2cpp_class_get_nested_types") && g_audio_settings_class && a0 == g_audio_settings_class && a1) {
        uint64_t *iter = (uint64_t *)(uintptr_t)a1;
        if (*iter == S1_ITER_NESTED_DONE) return 0;
    }

    /* Fast NULL-pointer guards matching libil2cpp semantics (avoids guest SE_MEMORY noise) */
    if (!a0 && (!strcmp(sym, "il2cpp_object_get_class") ||
                !strcmp(sym, "il2cpp_class_has_parent") ||
                !strcmp(sym, "il2cpp_class_get_parent") ||
                !strcmp(sym, "il2cpp_class_is_subclass_of") ||
                !strcmp(sym, "il2cpp_class_is_assignable_from") ||
                !strcmp(sym, "il2cpp_array_length") ||
                !strcmp(sym, "il2cpp_string_length") ||
                !strcmp(sym, "il2cpp_string_chars"))) {
        return 0;
    }
    if (!a0 && !strcmp(sym, "il2cpp_method_get_name")) {
        return (uint64_t)(uintptr_t)"";
    }

    /* BoehmGC write barrier is a plain pointer store (obj a0 may be NULL for static/native slots;
     * guard a1 >= 0x10000 to prevent NULL+fieldOffset dereference). */
    if (!strcmp(sym, "il2cpp_gc_wbarrier_set_field")) {
        if (a1 >= UINT64_C(0x10000)) {
            *(uint64_t *)(uintptr_t)a1 = a2;
        }
        return 0;
    }

    /* Skip BoehmGC stop-the-world / incremental stack scans (x86-64 BoehmGC cannot scan native
     * ARM64 stacks/Unity heap pointers and hits SE_MEMORY; Odin 3 has 23 GB RAM). */
    if (!strcmp(sym, "il2cpp_gc_collect_a_little") ||
        !strcmp(sym, "il2cpp_gc_collect") ||
        !strcmp(sym, "il2cpp_gc_enable") ||
        !strcmp(sym, "il2cpp_gc_start_incremental_collection")) {
        return 0;
    }

    /* Bridge Unity's native ARM64 liveness callbacks into Win64->ARM64 thunks so
     * Resources.UnloadUnusedAssets() properly marks all managed-referenced prefabs/shaders/materials LIVE! */
    if (!strcmp(sym, "il2cpp_unity_liveness_allocate_struct")) {
        if (a2) a2 = register_native_icall_sig("__liveness_register_obj", (void *)(uintptr_t)a2, "VIII");
        if (a4) a4 = register_native_icall_sig("__liveness_reallocate", (void *)(uintptr_t)a4, "IIII");
    }

    /* Propagate [[noreturn]] il2cpp_raise_exception() from libunity.so back to the active
     * guest x86-64 stack inside s1_invoke_native_icall() so libunity.so never continues past it! */
    if (!strcmp(sym, "il2cpp_raise_exception") && g_icall_depth > 0) {
        g_icall_raised_ex = a0;
        siglongjmp(g_icall_jmp[g_icall_depth - 1], 1);
    }

    /* Native stack trace takes 5 output pointer args; return empty trace cleanly without SE_MEMORY. */
    if (!strcmp(sym, "il2cpp_native_stack_trace")) {
        if (a1 >= UINT64_C(0x10000)) *(uint64_t *)(uintptr_t)a1 = 0;
        if (a2 >= UINT64_C(0x10000)) *(int32_t *)(uintptr_t)a2 = 0;
        if (a3 >= UINT64_C(0x10000)) *(uint64_t *)(uintptr_t)a3 = 0;
        if (a4 >= UINT64_C(0x10000)) *(uint64_t *)(uintptr_t)a4 = 0;
        return 0;
    }

    /* Ignore native-callback registrations from UnityPlayer (would pass native host fn ptrs into guest) */
    if (!strcmp(sym, "il2cpp_set_memory_callbacks") ||
        !strcmp(sym, "il2cpp_set_find_plugin_callback") ||
        !strcmp(sym, "il2cpp_register_log_callback") ||
        !strcmp(sym, "il2cpp_override_stack_backtrace") ||
        !strcmp(sym, "il2cpp_unity_install_unitytls_interface") ||
        !strcmp(sym, "il2cpp_register_debugger_agent_transport") ||
        !strncmp(sym, "il2cpp_profiler_install", 23) ||
        !strcmp(sym, "il2cpp_set_commandline_arguments") ||
        !strcmp(sym, "il2cpp_set_commandline_arguments_utf16") ||
        !strcmp(sym, "il2cpp_debugger_set_agent_options")) {
        if (trace_init) S1_LOG("  [bridge] skipped native callback registration %s", sym);
        return 0;
    }

    const char *saved_a1_cstr = NULL;
    const char *saved_a2_cstr = NULL;
    const char *saved_method_cstr = NULL;
    /* Intercept il2cpp_add_internal_call so native ARM64 Unity function pointers are wrapped in Win64->ARM64 thunks */
    if (!strcmp(sym, "il2cpp_add_internal_call") && a0 && a1) {
        const char *ic_name = (const char *)(uintptr_t)a0;
        if (!strcmp(ic_name, "UnityEngineInternal.Input.NativeInputSystem::AllocateDeviceId")) {
            g_fn_alloc_device_id = (int (*)(void))(uintptr_t)a1;
        } else if (!strcmp(ic_name, "UnityEngineInternal.Input.NativeInputSystem::QueueInputEvent")) {
            g_fn_queue_input_event = (void (*)(void *))(uintptr_t)a1;
        } else if (!strcmp(ic_name, "UnityEngineInternal.Input.NativeInputSystem::get_currentTime")) {
            g_fn_get_current_time = (double (*)(void))(uintptr_t)a1;
        }
        uint64_t thunk_va = register_native_icall(ic_name, (void *)(uintptr_t)a1);
        if (trace_init && (g_icall_count <= 5 || (g_icall_count % 500) == 0)) {
            S1_LOG("  il2cpp_add_internal_call #%zu: %s -> thunk 0x%llx",
                   g_icall_count, ic_name, (unsigned long long)thunk_va);
        }
        a0 = s1_guest_strdup(rt, ic_name);
        a1 = thunk_va;
    } else if (!strcmp(sym, "il2cpp_set_data_dir") ||
               !strcmp(sym, "il2cpp_set_config_dir") ||
               !strcmp(sym, "il2cpp_set_config") ||
               !strcmp(sym, "il2cpp_set_temp_dir") ||
               !strcmp(sym, "il2cpp_init") ||
               !strcmp(sym, "il2cpp_resolve_icall") ||
               !strcmp(sym, "il2cpp_string_new") ||
               !strcmp(sym, "il2cpp_string_new_wrapper")) {
        if (a0) {
            const char *s = (const char *)(uintptr_t)a0;
            if (trace_init) S1_LOG("  %s('%s')", sym, s);
            a0 = s1_guest_strdup(rt, s);
        }
    } else if (!strcmp(sym, "il2cpp_string_new_len") ||
               !strcmp(sym, "il2cpp_string_new_utf16")) {
        if (a0 && a1) {
            size_t bytes = !strcmp(sym, "il2cpp_string_new_utf16") ? ((size_t)a1 * 2 + 2) : ((size_t)a1 + 1);
            s1_guest_register_host(rt, (void *)(uintptr_t)a0, bytes, 0);
        }
    } else if (!strcmp(sym, "il2cpp_domain_assembly_open") ||
               !strcmp(sym, "il2cpp_class_get_field_from_name") ||
               !strcmp(sym, "il2cpp_class_get_property_from_name") ||
               !strcmp(sym, "il2cpp_class_get_method_from_name")) {
        if (a1) {
            const char *s = (const char *)(uintptr_t)a1;
            if (!strcmp(sym, "il2cpp_class_get_method_from_name")) saved_method_cstr = s;
            if (trace_init) S1_LOG("  %s(..., '%s')", sym, s);
            a1 = s1_guest_strdup(rt, s);
        }
    } else if (!strcmp(sym, "il2cpp_class_from_name")) {
        saved_a1_cstr = (const char *)(uintptr_t)a1;
        saved_a2_cstr = (const char *)(uintptr_t)a2;
        if (a1) a1 = s1_guest_strdup(rt, saved_a1_cstr);
        if (a2) a2 = s1_guest_strdup(rt, saved_a2_cstr);
    } else if (!strcmp(sym, "il2cpp_domain_get_assemblies") ||
               !strcmp(sym, "il2cpp_class_get_methods") ||
               !strcmp(sym, "il2cpp_class_get_fields") ||
               !strcmp(sym, "il2cpp_class_get_properties") ||
               !strcmp(sym, "il2cpp_class_get_interfaces") ||
               !strcmp(sym, "il2cpp_class_get_nested_types")) {
        if (a1) s1_guest_register_host(rt, (void *)(uintptr_t)a1, 16, 1);
    } else if (!strcmp(sym, "il2cpp_field_get_value") ||
               !strcmp(sym, "il2cpp_field_set_value")) {
        if (a2) s1_guest_register_host(rt, (void *)(uintptr_t)a2, 64, 1);
    } else if (!strcmp(sym, "il2cpp_field_static_get_value") ||
               !strcmp(sym, "il2cpp_field_static_set_value") ||
               !strcmp(sym, "il2cpp_runtime_invoke") ||
               !strcmp(sym, "il2cpp_runtime_invoke_convert_args")) {
        if (a1) s1_guest_register_host(rt, (void *)(uintptr_t)a1, 64, 1);
        if (a2) s1_guest_register_host(rt, (void *)(uintptr_t)a2, 128, 1);
        if (a3) s1_guest_register_host(rt, (void *)(uintptr_t)a3, 64, 1);
    } else if (!strcmp(sym, "il2cpp_runtime_object_init_exception") ||
               !strcmp(sym, "il2cpp_value_box") ||
               !strcmp(sym, "il2cpp_raise_managed_exception")) {
        if (a1) s1_guest_register_host(rt, (void *)(uintptr_t)a1, 128, 1);
    } else if (!strcmp(sym, "il2cpp_format_exception") ||
               !strcmp(sym, "il2cpp_format_stack_trace")) {
        if (a1 && a2) s1_guest_register_host(rt, (void *)(uintptr_t)a1, (size_t)a2, 1);
    } else if (!strcmp(sym, "il2cpp_class_get_type") ||
               !strcmp(sym, "il2cpp_method_get_return_type")) {
        /* guest pointers only */
    }

    /* Pump Android Gamepad -> virtual XInputControllerWindows on the Unity main thread */
    if (__builtin_expect(g_gp_input_sys_ready && g_gp_connected && (!g_gp_discovered || g_gp_dirty), 0) &&
        !strcmp(sym, "il2cpp_runtime_invoke")) {
        s1_gamepad_pump_main_thread(rt, guest_fn);
    }

    uint64_t rax = 0, steps = 0;
    int rc = s1_call_win64_6(rt, guest_fn, a0, a1, a2, a3, a4, a5, &rax, &steps);
    if (rc != SE_OK) {
        static uint64_t seen_fn[128], seen_un[128];
        static int seen_rc[128];
        static uint32_t seen_cnt[128];
        static int seen_n = 0;
        uint64_t un_rip = s1_runtime_last_untranslated_rip(rt);
        int idx = -1;
        for (int i = 0; i < seen_n; ++i) {
            if (seen_fn[i] == guest_fn && seen_rc[i] == rc && seen_un[i] == un_rip) { idx = i; break; }
        }
        uint32_t cnt = 1;
        if (idx >= 0) {
            cnt = ++seen_cnt[idx];
        } else if (seen_n < 128) {
            idx = seen_n++;
            seen_fn[idx] = guest_fn;
            seen_rc[idx] = rc;
            seen_un[idx] = un_rip;
            seen_cnt[idx] = 1;
        }
        if (cnt <= 2 || cnt == 100 || cnt == 1000 || cnt == 10000) {
            const char *mname = "";
            if (!strcmp(sym, "il2cpp_runtime_invoke") && a0 >= UINT64_C(0x10000)) {
                extern uint64_t il2cpp_method_get_name(uint64_t);
                uint64_t nm_ptr = il2cpp_method_get_name(a0);
                if (nm_ptr >= UINT64_C(0x10000)) mname = (const char *)(uintptr_t)nm_ptr;
            }
            S1_LOG("il2cpp call %s (0x%llx, m='%s') stopped rc=%d untranslated=0x%llx import='%s' steps=%llu (hits=%u)",
                   sym, (unsigned long long)guest_fn, mname, rc,
                   (unsigned long long)un_rip,
                   s1_runtime_last_unimplemented_import(rt),
                   (unsigned long long)steps, cnt);
        }
        if (!strcmp(sym, "il2cpp_object_new") || !strncmp(sym, "il2cpp_array_new", 16) ||
            !strncmp(sym, "il2cpp_string_new", 17) || !strncmp(sym, "il2cpp_gchandle_", 16)) {
            rax = 0;
        }
    } else if (!strcmp(sym, "il2cpp_init")) {
        /* Immediately disable automatic BoehmGC stop-the-world collections so GC_mark_from() never
         * scans native ARM64 pointers and hits SE_MEMORY; BoehmGC simply expands via VirtualAlloc. */
        uint64_t dummy = 0;
        int drc = g_va_gc_disable ? s1_call_win64(rt, g_va_gc_disable, 0, 0, 0, 0, &dummy, NULL) : 0;
        S1_LOG("Called il2cpp_gc_disable() (0x%llx) after il2cpp_init: rc=%d", (unsigned long long)g_va_gc_disable, drc);
        /* Register Android-missing desktop Screen.GetDisplayLayoutImpl as a safe no-op iCall */
        extern void il2cpp_add_internal_call(const char *name, void *method);
        extern void s1_noop_icall_void1(uint64_t a);
        il2cpp_add_internal_call("UnityEngine.Screen::GetDisplayLayoutImpl", (void *)(uintptr_t)s1_noop_icall_void1);
        il2cpp_add_internal_call("UnityEngine.Screen::GetDisplayLayoutImpl(System.Collections.Generic.List`1<UnityEngine.DisplayInfo>)", (void *)(uintptr_t)s1_noop_icall_void1);
    }
    if (!rax && !strcmp(sym, "il2cpp_method_get_name")) {
        return (uint64_t)(uintptr_t)"";
    }
    if (!strcmp(sym, "il2cpp_class_from_name") && rax && saved_a2_cstr) {
        if (!strcmp(saved_a2_cstr, "AudioSettings") && (!saved_a1_cstr || !strcmp(saved_a1_cstr, "UnityEngine"))) {
            g_audio_settings_class = rax;
            S1_LOG("Captured UnityEngine.AudioSettings class = 0x%llx", (unsigned long long)rax);
        } else if (!strcmp(saved_a2_cstr, "NativeInputSystem")) {
            g_native_input_sys_class = rax;
            S1_LOG("[gamepad] Captured NativeInputSystem class = 0x%llx", (unsigned long long)rax);
        }
    }
    if (!strcmp(sym, "il2cpp_class_get_method_from_name") && rax &&
        g_native_input_sys_class && a0 == g_native_input_sys_class && saved_method_cstr) {
        if (!strcmp(saved_method_cstr, "NotifyDeviceDiscovered")) {
            g_method_notify_device_discovered = rax;
            S1_LOG("[gamepad] Captured NotifyDeviceDiscovered = 0x%llx", (unsigned long long)rax);
        } else if (!strcmp(saved_method_cstr, "NotifyBeforeUpdate")) {
            g_method_notify_before_update = rax;
            S1_LOG("[gamepad] Captured NotifyBeforeUpdate = 0x%llx", (unsigned long long)rax);
        } else if (!strcmp(saved_method_cstr, "NotifyUpdate")) {
            g_method_notify_update = rax;
            S1_LOG("[gamepad] Captured NotifyUpdate = 0x%llx", (unsigned long long)rax);
        }
    }
    if (!strcmp(sym, "il2cpp_class_get_nested_types") && !rax && g_audio_settings_class && a0 == g_audio_settings_class && a1) {
        uint64_t *iter = (uint64_t *)(uintptr_t)a1;
        if (*iter != S1_ITER_NESTED_DONE) {
            *iter = S1_ITER_NESTED_DONE;
            S1_LOG("Synthesized nested class UnityEngine.AudioSettings/Mobile = 0x%llx",
                   (unsigned long long)S1_SYNTH_AUDIO_MOBILE_CLASS);
            return S1_SYNTH_AUDIO_MOBILE_CLASS;
        }
    }
    return rax;
}

void s1_noop_icall_void1(uint64_t a) { (void)a; }

/* Dynamic PE export lookup cache for Clean-Room Lazy JIT mode (ZERO hardcoded RVAs). */
typedef struct { const char *sym; uint64_t va; } S1ExpCacheSlot;
#define S1_EXP_CACHE_SIZE 512u
static S1ExpCacheSlot g_exp_cache[S1_EXP_CACHE_SIZE];

uint64_t s1_il2cpp_trampoline_dyn(
    const char *sym,
    uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5
) {
    S1Runtime *rt = g_rt;
    if (__builtin_expect(!rt, 0)) {
        rt = ensure_runtime();
        if (!rt) return 0;
    }
    t_last_il2cpp_sym = sym;
    uintptr_t h = (((uintptr_t)sym >> 3) * UINT64_C(2654435761)) & (S1_EXP_CACHE_SIZE - 1u);
    uint64_t va = 0;
    for (uint32_t probe = 0; probe < 16; ++probe) {
        S1ExpCacheSlot *s = &g_exp_cache[(h + probe) & (S1_EXP_CACHE_SIZE - 1u)];
        if (s->sym == sym) { va = s->va; break; }
        if (!s->sym) {
            va = s1_resolve_pe_export(rt, sym);
            s->va = va;
            __atomic_store_n(&s->sym, sym, __ATOMIC_RELEASE);
            break;
        }
    }
    if (!va) va = s1_resolve_pe_export(rt, sym);
    if (!va) {
        S1_LOG("WARNING: PE export '%s' not found in GameAssembly.dll", sym);
        return 0;
    }
    return s1_il2cpp_trampoline(sym, va, a0, a1, a2, a3, a4, a5);
}

#ifdef __ANDROID__
JNIEXPORT void JNICALL
Java_com_schedule1_recomp_Schedule1Bridge_nativeConfigure(
    JNIEnv *env, jclass cls, jstring j_dll, jstring j_data) {
    (void)cls;
    const char *dll = j_dll ? (*env)->GetStringUTFChars(env, j_dll, NULL) : NULL;
    const char *data = j_data ? (*env)->GetStringUTFChars(env, j_data, NULL) : NULL;
    s1_set_paths(dll, data);
    if (dll) (*env)->ReleaseStringUTFChars(env, j_dll, dll);
    if (data) (*env)->ReleaseStringUTFChars(env, j_data, data);
}

JNIEXPORT void JNICALL
Java_com_schedule1_recomp_Schedule1Bridge_nativeUpdateGamepad(
    JNIEnv *env, jclass cls,
    jint buttons, jint left_trigger, jint right_trigger,
    jint left_stick_x, jint left_stick_y, jint right_stick_x, jint right_stick_y) {
    (void)env;
    (void)cls;
    S1XInputState next;
    next.buttons = (uint16_t)(buttons & 0xFFFF);
    next.left_trigger = (uint8_t)(left_trigger < 0 ? 0 : (left_trigger > 255 ? 255 : left_trigger));
    next.right_trigger = (uint8_t)(right_trigger < 0 ? 0 : (right_trigger > 255 ? 255 : right_trigger));
    next.left_stick_x = (int16_t)left_stick_x;
    next.left_stick_y = (int16_t)left_stick_y;
    next.right_stick_x = (int16_t)right_stick_x;
    next.right_stick_y = (int16_t)right_stick_y;

    pthread_mutex_lock(&g_gp_lock);
    uint32_t pending = g_gp_q_tail - g_gp_q_head;
    /* Coalesce pure analog motion into the tail slot when buttons did not change;
     * ALWAYS append distinct button/D-pad transitions so quick taps are never dropped! */
    if (pending > 0 &&
        g_gp_queue[(g_gp_q_tail - 1) & (S1_GP_QUEUE_CAP - 1)].buttons == next.buttons) {
        g_gp_queue[(g_gp_q_tail - 1) & (S1_GP_QUEUE_CAP - 1)] = next;
    } else {
        if (pending >= S1_GP_QUEUE_CAP) {
            g_gp_q_head++;
        }
        g_gp_queue[g_gp_q_tail & (S1_GP_QUEUE_CAP - 1)] = next;
        g_gp_q_tail++;
    }
    g_gp_state = next;
    g_gp_connected = 1;
    g_gp_dirty = 1;
    pthread_mutex_unlock(&g_gp_lock);
}

JNIEXPORT jstring JNICALL
Java_com_schedule1_recomp_Schedule1Bridge_nativeGetBuildInfo(JNIEnv *env, jclass cls) {
    (void)cls;
    char buf[256];
#ifdef S1_LAZY_JIT
    uint64_t comp = 0, cached = 0;
    s1_jit_stats(&comp, &cached);
    snprintf(buf, sizeof(buf),
             "ARM64 libil2cpp.so · Clean-Room Cranelift Lazy JIT (Unity 2022.3.62f2, 241 dynamic exports, %zu iCall sigs, JIT: %llu cached / %llu compiled)",
             s1_icall_sig_count, (unsigned long long)cached, (unsigned long long)comp);
#else
    snprintf(buf, sizeof(buf),
             "ARM64 libil2cpp.so · Static AOT (Unity 2022.3.62f2, 241 exports, %zu iCall sigs)",
             s1_icall_sig_count);
#endif
    return (*env)->NewStringUTF(env, buf);
}

JNIEXPORT jboolean JNICALL
Java_com_schedule1_recomp_Schedule1Bridge_nativeIsLazyJit(JNIEnv *env, jclass cls) {
    (void)env; (void)cls;
#ifdef S1_LAZY_JIT
    return JNI_TRUE;
#else
    return JNI_FALSE;
#endif
}

JNIEXPORT void JNICALL
Java_com_schedule1_recomp_Schedule1Bridge_nativeFlushJitCache(JNIEnv *env, jclass cls) {
    (void)env; (void)cls;
#ifdef S1_LAZY_JIT
    s1_jit_flush_cache();
#endif
}

JNIEXPORT void JNICALL
Java_com_schedule1_recomp_Schedule1Bridge_nativeConfigureMultiplayer(
    JNIEnv *env, jclass cls,
    jint mode, jstring j_name,
    jstring j_relay_host, jint relay_port,
    jstring j_join_host, jint join_port, jlong join_lobby_id) {
    (void)cls;
    const char *name = j_name ? (*env)->GetStringUTFChars(env, j_name, NULL) : "";
    const char *rhost = j_relay_host ? (*env)->GetStringUTFChars(env, j_relay_host, NULL) : "";
    const char *jhost = j_join_host ? (*env)->GetStringUTFChars(env, j_join_host, NULL) : "";
    s1_steam_configure((int)mode, name, rhost, (int)relay_port, jhost, (int)join_port, (uint64_t)join_lobby_id);
    if (j_name) (*env)->ReleaseStringUTFChars(env, j_name, name);
    if (j_relay_host) (*env)->ReleaseStringUTFChars(env, j_relay_host, rhost);
    if (j_join_host) (*env)->ReleaseStringUTFChars(env, j_join_host, jhost);
}

JNIEXPORT jstring JNICALL
Java_com_schedule1_recomp_Schedule1Bridge_nativeGetMultiplayerStatus(JNIEnv *env, jclass cls) {
    (void)cls;
    char buf[256] = {};
    s1_steam_get_status(buf, sizeof(buf));
    return (*env)->NewStringUTF(env, buf);
}

JNIEXPORT void JNICALL
Java_com_schedule1_recomp_Schedule1Bridge_nativeShutdownMultiplayer(JNIEnv *env, jclass cls) {
    (void)env; (void)cls;
    s1_steam_shutdown_net();
}

extern void s1_vk_configure_driver(const char *mode, const char *drv_dir, const char *drv_lib,
                                   const char *drv_name, const char *temp_dir);
extern const char *s1_vk_driver_summary(void);
extern const char *s1_vk_gpu_summary(void);

JNIEXPORT void JNICALL
Java_com_schedule1_recomp_Schedule1Bridge_nativeConfigureVulkanDriver(
    JNIEnv *env, jclass cls,
    jstring j_mode, jstring j_dir, jstring j_lib, jstring j_name, jstring j_temp) {
    (void)cls;
    const char *mode = j_mode ? (*env)->GetStringUTFChars(env, j_mode, NULL) : "";
    const char *dir  = j_dir  ? (*env)->GetStringUTFChars(env, j_dir, NULL)  : "";
    const char *lib  = j_lib  ? (*env)->GetStringUTFChars(env, j_lib, NULL)  : "";
    const char *name = j_name ? (*env)->GetStringUTFChars(env, j_name, NULL) : "";
    const char *tmp  = j_temp ? (*env)->GetStringUTFChars(env, j_temp, NULL) : "";
    s1_vk_configure_driver(mode, dir, lib, name, tmp);
    if (j_mode) (*env)->ReleaseStringUTFChars(env, j_mode, mode);
    if (j_dir)  (*env)->ReleaseStringUTFChars(env, j_dir, dir);
    if (j_lib)  (*env)->ReleaseStringUTFChars(env, j_lib, lib);
    if (j_name) (*env)->ReleaseStringUTFChars(env, j_name, name);
    if (j_temp) (*env)->ReleaseStringUTFChars(env, j_temp, tmp);
}

JNIEXPORT jstring JNICALL
Java_com_schedule1_recomp_Schedule1Bridge_nativeGetVulkanDriverSummary(JNIEnv *env, jclass cls) {
    (void)cls;
    return (*env)->NewStringUTF(env, s1_vk_driver_summary());
}

JNIEXPORT jstring JNICALL
Java_com_schedule1_recomp_Schedule1Bridge_nativeGetGpuSummary(JNIEnv *env, jclass cls) {
    (void)cls;
    return (*env)->NewStringUTF(env, s1_vk_gpu_summary());
}

JNIEXPORT jstring JNICALL
Java_com_schedule1_recomp_Schedule1Bridge_nativeRunBootSelfTest(
    JNIEnv *env, jclass cls, jstring j_dll, jstring j_data) {
    (void)cls;
    const char *dll = j_dll ? (*env)->GetStringUTFChars(env, j_dll, NULL) : "";
    const char *data = j_data ? (*env)->GetStringUTFChars(env, j_data, NULL) : "";

    char report[4096];
    size_t pos = 0;
    s1_set_paths(dll, data);
    S1Runtime *rt = ensure_runtime();
    if (!rt) {
        pos += (size_t)snprintf(report + pos, sizeof(report) - pos, "ERROR: s1_runtime_create failed\n");
    } else {
        uint64_t va_set_data = s1_resolve_pe_export(rt, "il2cpp_set_data_dir");
        uint64_t va_init     = s1_resolve_pe_export(rt, "il2cpp_init");
        uint64_t va_dom_get  = s1_resolve_pe_export(rt, "il2cpp_domain_get");
        uint64_t va_dom_asms = s1_resolve_pe_export(rt, "il2cpp_domain_get_assemblies");
        uint64_t va_asm_img  = s1_resolve_pe_export(rt, "il2cpp_assembly_get_image");
        uint64_t va_img_name = s1_resolve_pe_export(rt, "il2cpp_image_get_name");
        char il2cpp_data[1024];
        snprintf(il2cpp_data, sizeof(il2cpp_data), "%s/il2cpp_data", data);
        uint64_t rax = 0, steps = 0;
        int rc1 = s1_call_win64(rt, va_set_data, s1_guest_strdup(rt, il2cpp_data), 0, 0, 0, &rax, &steps);
        pos += (size_t)snprintf(report + pos, sizeof(report) - pos,
                                "il2cpp_set_data_dir: rc=%d\n", rc1);
        int rc2 = s1_call_win64(rt, va_init, s1_guest_strdup(rt, "IL2CPP Root Domain"), 0, 0, 0, &rax, &steps);
        pos += (size_t)snprintf(report + pos, sizeof(report) - pos,
                                "il2cpp_init: rc=%d rax=0x%llx\n",
                                rc2, (unsigned long long)rax);
        if (rc2 == SE_OK) {
            uint64_t dom = 0;
            s1_call_win64(rt, va_dom_get, 0, 0, 0, 0, &dom, NULL);
            uint64_t sz_slot = s1_guest_alloc(rt, 16, 1);
            uint64_t arr = 0;
            int rc3 = s1_call_win64(rt, va_dom_asms, dom, sz_slot, 0, 0, &arr, NULL);
            size_t cnt = *(size_t *)(uintptr_t)sz_slot;
            pos += (size_t)snprintf(report + pos, sizeof(report) - pos,
                                    "domain=0x%llx assemblies=%zu (rc=%d)\n",
                                    (unsigned long long)dom, cnt, rc3);
            if (rc3 == SE_OK && arr && cnt > 0) {
                uint64_t *asms = (uint64_t *)(uintptr_t)arr;
                size_t show = cnt < 8 ? cnt : 8;
                for (size_t i = 0; i < show && pos + 80 < sizeof(report); ++i) {
                    uint64_t img = 0, nm = 0;
                    s1_call_win64(rt, va_asm_img, asms[i], 0, 0, 0, &img, NULL);
                    if (img) s1_call_win64(rt, va_img_name, img, 0, 0, 0, &nm, NULL);
                    if (nm) pos += (size_t)snprintf(report + pos, sizeof(report) - pos,
                                                    "  [%zu] %s\n", i, (const char *)(uintptr_t)nm);
                }
            }
#ifdef S1_LAZY_JIT
            uint64_t comp = 0, cached = 0;
            s1_jit_flush_cache();
            s1_jit_stats(&comp, &cached);
            pos += (size_t)snprintf(report + pos, sizeof(report) - pos,
                                    "JIT stats: cached=%llu compiled=%llu\n",
                                    (unsigned long long)cached, (unsigned long long)comp);
#endif
        } else {
            pos += (size_t)snprintf(report + pos, sizeof(report) - pos,
                                    "untranslated=0x%llx import='%s'\n",
                                    (unsigned long long)s1_runtime_last_untranslated_rip(rt),
                                    s1_runtime_last_unimplemented_import(rt));
        }
    }

    if (j_dll) (*env)->ReleaseStringUTFChars(env, j_dll, dll);
    if (j_data) (*env)->ReleaseStringUTFChars(env, j_data, data);
    return (*env)->NewStringUTF(env, report);
}
#endif
