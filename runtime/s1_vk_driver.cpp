// Custom Vulkan driver loader via libadrenotools (BSD-2-Clause) for Schedule I (Unity 2022.3).
// Redirects libunity.so's dynamic dlopen("libvulkan.so") to a user-selected custom Vulkan driver
// (or bundled Turnip on Adreno 6xx) with automatic System Vulkan fallback on any failure.
#include <android/log.h>
#include <dlfcn.h>
#include <elf.h>
#include <link.h>
#include <sys/mman.h>
#include <unistd.h>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vulkan/vulkan.h>

#ifdef S1_ADRENOTOOLS
#include <adrenotools/driver.h>
#endif

static char g_vk_summary[384] = "Vulkan driver: System (default)";
static char g_gpu_summary[192] = "unknown";
static void *g_custom_vk_handle = nullptr;

static void set_summary(const std::string &s) {
    std::snprintf(g_vk_summary, sizeof(g_vk_summary), "%s", s.c_str());
    __android_log_print(ANDROID_LOG_INFO, "ScheduleI-Recomp", "%s", g_vk_summary);
}

static bool probe_driver_adapter(void *gipa_raw, std::string *out_name, uint32_t *out_vendor) {
    auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(gipa_raw);
    if (!gipa) return false;
    auto create_inst = reinterpret_cast<PFN_vkCreateInstance>(gipa(VK_NULL_HANDLE, "vkCreateInstance"));
    if (!create_inst) return false;
    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ici.pApplicationInfo = &app;
    VkInstance inst = VK_NULL_HANDLE;
    if (create_inst(&ici, nullptr, &inst) != VK_SUCCESS || !inst) return false;
    auto enum_devs = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(gipa(inst, "vkEnumeratePhysicalDevices"));
    auto get_props = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(gipa(inst, "vkGetPhysicalDeviceProperties"));
    auto destroy_inst = reinterpret_cast<PFN_vkDestroyInstance>(gipa(inst, "vkDestroyInstance"));
    uint32_t count = 0;
    bool ok = enum_devs && enum_devs(inst, &count, nullptr) == VK_SUCCESS && count > 0;
    if (ok && get_props) {
        VkPhysicalDevice dev = VK_NULL_HANDLE;
        uint32_t one = 1;
        if (enum_devs(inst, &one, &dev) == VK_SUCCESS && dev != VK_NULL_HANDLE) {
            VkPhysicalDeviceProperties props{};
            get_props(dev, &props);
            if (out_name) *out_name = props.deviceName;
            if (out_vendor) *out_vendor = props.vendorID;
        }
    }
    if (destroy_inst) destroy_inst(inst, nullptr);
    return ok;
}

static std::string read_kgsl_model() {
    FILE *fp = std::fopen("/sys/class/kgsl/kgsl-3d0/gpu_model", "r");
    if (!fp) return {};
    char buf[128]{};
    size_t n = std::fread(buf, 1, sizeof(buf) - 1, fp);
    std::fclose(fp);
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' || buf[n - 1] == ' ')) --n;
    return std::string(buf, n);
}

static std::string query_system_gpu(uint32_t *out_vendor) {
    if (out_vendor) *out_vendor = 0;
    void *sys = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    if (!sys) return {};
    void *gipa = dlsym(sys, "vkGetInstanceProcAddr");
    std::string name;
    probe_driver_adapter(gipa, &name, out_vendor);
    dlclose(sys);
    return name;
}

static bool is_adreno_6xx(const std::string &raw, uint32_t vendor_id) {
    if (vendor_id != 0 && vendor_id != 0x5143) return false;
    std::string lower;
    lower.reserve(raw.size());
    for (char c : raw) lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    size_t pos = lower.find("adreno");
    if (pos == std::string::npos) return false;
    pos += 6;
    while (pos < lower.size() && !std::isdigit(static_cast<unsigned char>(lower[pos]))) ++pos;
    return pos < lower.size() && lower[pos] == '6';
}

static void *s1_unity_dlopen_hook(const char *path, int flags) {
    if (path && std::strstr(path, "libvulkan.so") != nullptr && g_custom_vk_handle != nullptr) {
        __android_log_print(ANDROID_LOG_INFO, "ScheduleI-Recomp",
            "[VK] Redirected Unity dlopen('%s') -> custom Vulkan handle %p", path, g_custom_vk_handle);
        return g_custom_vk_handle;
    }
    return dlopen(path, flags);
}

static int hook_unity_dlopen_cb(struct dl_phdr_info *info, size_t /*size*/, void *data) {
    int *patched_out = static_cast<int *>(data);
    if (!info->dlpi_name || std::strstr(info->dlpi_name, "libunity.so") == nullptr) return 0;

    uintptr_t base = static_cast<uintptr_t>(info->dlpi_addr);
    const Elf64_Dyn *dyn = nullptr;
    for (int i = 0; i < info->dlpi_phnum; ++i) {
        if (info->dlpi_phdr[i].p_type == PT_DYNAMIC) {
            dyn = reinterpret_cast<const Elf64_Dyn *>(base + info->dlpi_phdr[i].p_vaddr);
            break;
        }
    }
    if (!dyn) return 0;

    uintptr_t strtab = 0, symtab = 0, jmprel = 0, rela = 0;
    size_t pltrelsz = 0, relasz = 0;
    for (const Elf64_Dyn *d = dyn; d->d_tag != DT_NULL; ++d) {
        switch (d->d_tag) {
            case DT_STRTAB:   strtab = static_cast<uintptr_t>(d->d_un.d_ptr); break;
            case DT_SYMTAB:   symtab = static_cast<uintptr_t>(d->d_un.d_ptr); break;
            case DT_JMPREL:   jmprel = static_cast<uintptr_t>(d->d_un.d_ptr); break;
            case DT_PLTRELSZ: pltrelsz = static_cast<size_t>(d->d_un.d_val); break;
            case DT_RELA:     rela = static_cast<uintptr_t>(d->d_un.d_ptr); break;
            case DT_RELASZ:   relasz = static_cast<size_t>(d->d_un.d_val); break;
            default: break;
        }
    }
    if (!strtab || !symtab) return 0;
    auto fix = [base](uintptr_t v) -> uintptr_t { return (v && v < base) ? (base + v) : v; };
    const char *strs = reinterpret_cast<const char *>(fix(strtab));
    const Elf64_Sym *syms = reinterpret_cast<const Elf64_Sym *>(fix(symtab));
    size_t page_sz = static_cast<size_t>(sysconf(_SC_PAGESIZE));
    if (page_sz == 0) page_sz = 4096;

    auto scan_rela = [&](uintptr_t tbl, size_t sz) {
        if (!tbl || !sz) return;
        const Elf64_Rela *arr = reinterpret_cast<const Elf64_Rela *>(fix(tbl));
        size_t n = sz / sizeof(Elf64_Rela);
        for (size_t i = 0; i < n; ++i) {
            uint32_t rtype = ELF64_R_TYPE(arr[i].r_info);
            if (rtype != R_AARCH64_JUMP_SLOT && rtype != R_AARCH64_GLOB_DAT) continue;
            uint32_t sidx = ELF64_R_SYM(arr[i].r_info);
            const char *sname = strs + syms[sidx].st_name;
            if (std::strcmp(sname, "dlopen") != 0) continue;
            uintptr_t slot_addr = base + static_cast<uintptr_t>(arr[i].r_offset);
            uintptr_t page = slot_addr & ~(page_sz - 1);
            if (mprotect(reinterpret_cast<void *>(page), page_sz, PROT_READ | PROT_WRITE) == 0) {
                *reinterpret_cast<uintptr_t *>(slot_addr) = reinterpret_cast<uintptr_t>(&s1_unity_dlopen_hook);
                mprotect(reinterpret_cast<void *>(page), page_sz, PROT_READ);
                *patched_out += 1;
            }
        }
    };
    scan_rela(jmprel, pltrelsz);
    scan_rela(rela, relasz);
    return 1;
}

extern "C" const char *s1_vk_driver_summary(void) { return g_vk_summary; }
extern "C" const char *s1_vk_gpu_summary(void) {
    static bool s_lazy_probed = false;
    if (!s_lazy_probed && std::strcmp(g_gpu_summary, "unknown") == 0) {
        s_lazy_probed = true;
        std::string g = read_kgsl_model();
        if (g.empty()) {
            uint32_t vid = 0;
            g = query_system_gpu(&vid);
        }
        if (!g.empty()) {
            std::snprintf(g_gpu_summary, sizeof(g_gpu_summary), "%s", g.c_str());
        }
    }
    return g_gpu_summary;
}

extern "C" void s1_vk_configure_driver(
    const char *mode_in, const char *drv_dir_in, const char *drv_lib_in,
    const char *drv_name_in, const char *temp_dir_in) {
    uint32_t vendor_id = 0;
    std::string detected_gpu = read_kgsl_model();
    if (detected_gpu.empty()) {
        detected_gpu = query_system_gpu(&vendor_id);
    } else {
        query_system_gpu(&vendor_id);
    }
    if (!detected_gpu.empty()) {
        std::snprintf(g_gpu_summary, sizeof(g_gpu_summary), "%s", detected_gpu.c_str());
    }

    std::string mode = (mode_in && *mode_in) ? mode_in : "auto";
    std::string hooks;
    Dl_info dli{};
    if (dladdr(reinterpret_cast<const void *>(&s1_vk_configure_driver), &dli) && dli.dli_fname) {
        hooks = dli.dli_fname;
        auto slash = hooks.rfind('/');
        if (slash != std::string::npos) hooks.resize(slash + 1);
        else hooks.clear();
    }

    std::string drv_dir, drv_lib, label;
    if (mode == "system") {
        set_summary("Vulkan driver: System (manual, gpu='" + detected_gpu + "')");
        return;
    } else if (mode == "custom" && drv_dir_in && *drv_dir_in && drv_lib_in && *drv_lib_in) {
        drv_dir = drv_dir_in;
        drv_lib = drv_lib_in;
        label = (drv_name_in && *drv_name_in) ? drv_name_in : drv_lib;
    } else {
        std::string bundled = hooks + "libvulkan_turnip.so";
        bool has_turnip = !hooks.empty() && access(bundled.c_str(), R_OK) == 0;
        if (mode == "turnip") {
            if (has_turnip) {
                drv_dir = hooks;
                drv_lib = "libvulkan_turnip.so";
                label = "Bundled Turnip";
            } else {
                set_summary("Vulkan driver: System (no bundled Turnip, gpu='" + detected_gpu + "')");
                return;
            }
        } else {
            if (has_turnip && is_adreno_6xx(detected_gpu, vendor_id)) {
                drv_dir = hooks;
                drv_lib = "libvulkan_turnip.so";
                label = "Bundled Turnip (auto)";
            } else {
                set_summary("Vulkan driver: System (auto, gpu='" + detected_gpu + "')");
                return;
            }
        }
    }

    if (!drv_dir.empty() && drv_dir.back() != '/') drv_dir += '/';
    std::string full_path = drv_dir + drv_lib;

    void *h = nullptr;
#ifdef S1_ADRENOTOOLS
    if (!hooks.empty()) {
        h = adrenotools_open_libvulkan(
            RTLD_NOW, ADRENOTOOLS_DRIVER_CUSTOM,
            (temp_dir_in && *temp_dir_in) ? temp_dir_in : nullptr,
            hooks.c_str(), drv_dir.c_str(), drv_lib.c_str(), nullptr, nullptr);
    }
#endif
    if (!h) {
        h = dlopen(full_path.c_str(), RTLD_NOW | RTLD_LOCAL);
    }
    if (h) {
        void *gipa = dlsym(h, "vkGetInstanceProcAddr");
        std::string adapter_name;
        if (gipa && probe_driver_adapter(gipa, &adapter_name, nullptr)) {
            g_custom_vk_handle = h;
            int patched = 0;
            dl_iterate_phdr(hook_unity_dlopen_cb, &patched);
            if (patched > 0) {
                if (!adapter_name.empty()) {
                    std::snprintf(g_gpu_summary, sizeof(g_gpu_summary), "%s", adapter_name.c_str());
                }
                set_summary("Vulkan driver: Custom '" + label + "' (" + full_path +
                            ", adapter='" + (adapter_name.empty() ? detected_gpu : adapter_name) +
                            "', unity_hook=" + std::to_string(patched) + ")");
                return;
            }
            g_custom_vk_handle = nullptr;
            dlclose(h);
            set_summary("Vulkan driver: System fallback (libunity.so dlopen hook unavailable for '" + label + "')");
            return;
        }
        dlclose(h);
        set_summary("Vulkan driver: System fallback (0 adapters for '" + label + "' at " + full_path + ")");
        return;
    }
    set_summary("Vulkan driver: System fallback (load failed for '" + label + "' at " + full_path + ")");
}
