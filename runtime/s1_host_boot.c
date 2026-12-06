/* Clean-room host verification harness for Schedule I Lazy JIT & AOT runtime.
 * Resolves DllMain and all il2cpp_* entry points dynamically from GameAssembly.dll.
 */
#include "s1_runtime.h"
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: %s <GameAssembly.dll> <Schedule I_Data dir>\n", argv[0]);
        return 2;
    }
    S1Runtime *rt = s1_runtime_create(argv[1], argv[2]);
    if (!rt) return 3;

    uint64_t va_dllmain  = s1_runtime_entry_point(rt);
    uint64_t img_base    = s1_runtime_image_base(rt);
    uint64_t va_set_data = s1_resolve_pe_export(rt, "il2cpp_set_data_dir");
    uint64_t va_init     = s1_resolve_pe_export(rt, "il2cpp_init");
    uint64_t va_dom_get  = s1_resolve_pe_export(rt, "il2cpp_domain_get");
    uint64_t va_dom_asms = s1_resolve_pe_export(rt, "il2cpp_domain_get_assemblies");
    uint64_t va_asm_img  = s1_resolve_pe_export(rt, "il2cpp_assembly_get_image");
    uint64_t va_img_name = s1_resolve_pe_export(rt, "il2cpp_image_get_name");

    uint64_t rax = 0, steps = 0;
    printf("=== Step 1: GameAssembly.dll DllMainCRTStartup(0x%llx, DLL_PROCESS_ATTACH) ===\n",
           (unsigned long long)va_dllmain);
    int rc = s1_call_win64(rt, va_dllmain, img_base, 1, 0, 0, &rax, &steps);
    printf("  DllMain rc=%d rax=0x%llx imports_called=%llu\n",
           rc, (unsigned long long)rax, (unsigned long long)s1_runtime_import_call_count(rt));
    if (rc != SE_OK) {
        printf("  STOPPED: untranslated_rip=0x%llx unimplemented_import='%s'\n",
               (unsigned long long)s1_runtime_last_untranslated_rip(rt),
               s1_runtime_last_unimplemented_import(rt));
        s1_runtime_destroy(rt);
        return 10 + rc;
    }

    printf("=== Step 2: il2cpp_set_data_dir('%s/il2cpp_data') ===\n", argv[2]);
    char il2cpp_data[1024];
    snprintf(il2cpp_data, sizeof(il2cpp_data), "%s/il2cpp_data", argv[2]);
    rc = s1_call_win64(rt, va_set_data, s1_guest_strdup(rt, il2cpp_data), 0, 0, 0, &rax, &steps);
    printf("  il2cpp_set_data_dir rc=%d\n", rc);
    if (rc != SE_OK) { s1_runtime_destroy(rt); return 20 + rc; }

    printf("=== Step 3: il2cpp_init('IL2CPP Root Domain') ===\n");
    rc = s1_call_win64(rt, va_init, s1_guest_strdup(rt, "IL2CPP Root Domain"), 0, 0, 0, &rax, &steps);
    printf("  il2cpp_init rc=%d rax=0x%llx imports_called=%llu\n",
           rc, (unsigned long long)rax, (unsigned long long)s1_runtime_import_call_count(rt));
    if (rc != SE_OK) {
        printf("  STOPPED: untranslated_rip=0x%llx unimplemented_import='%s'\n",
               (unsigned long long)s1_runtime_last_untranslated_rip(rt),
               s1_runtime_last_unimplemented_import(rt));
        s1_runtime_destroy(rt);
        return 30 + rc;
    }

    printf("=== Step 4: il2cpp_domain_get() ===\n");
    rc = s1_call_win64(rt, va_dom_get, 0, 0, 0, 0, &rax, &steps);
    uint64_t domain = rax;
    printf("  il2cpp_domain_get rc=%d domain_ptr=0x%llx\n", rc, (unsigned long long)domain);

    if (rc == SE_OK && domain) {
        printf("=== Step 5: il2cpp_domain_get_assemblies() ===\n");
        uint64_t sz_slot = s1_guest_alloc(rt, 16, 1);
        rc = s1_call_win64(rt, va_dom_asms, domain, sz_slot, 0, 0, &rax, &steps);
        size_t count = *(size_t *)(uintptr_t)sz_slot;
        printf("  il2cpp_domain_get_assemblies rc=%d count=%zu ptr=0x%llx\n",
               rc, count, (unsigned long long)rax);
        if (rc == SE_OK && rax && count > 0) {
            uint64_t *asms = (uint64_t *)(uintptr_t)rax;
            size_t show = count < 15 ? count : 15;
            for (size_t i = 0; i < show; ++i) {
                uint64_t img = 0, nm = 0;
                s1_call_win64(rt, va_asm_img, asms[i], 0, 0, 0, &img, NULL);
                if (img) {
                    s1_call_win64(rt, va_img_name, img, 0, 0, 0, &nm, NULL);
                    if (nm) printf("    assembly[%zu]: %s\n", i, (const char *)(uintptr_t)nm);
                }
            }
        }
    }

#ifdef S1_LAZY_JIT
    {
        uint64_t comp = 0, cached = 0;
        s1_jit_flush_cache();
        s1_jit_stats(&comp, &cached);
        printf("=== JIT Stats: cached=%llu compiled=%llu ===\n",
               (unsigned long long)cached, (unsigned long long)comp);
    }
#endif

    s1_runtime_destroy(rt);
    return (rc == SE_OK) ? 0 : 40 + rc;
}
