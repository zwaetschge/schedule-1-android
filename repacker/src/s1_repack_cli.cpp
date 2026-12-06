#include "s1_repack.h"

#include <chrono>
#include <cstdio>
#include <filesystem>

static int g_last_phase = 0;

static void cli_progress(int phase, int done, int total, const char *detail, void *) {
    if (phase != g_last_phase) {
        if (g_last_phase != 0) std::printf("\n");
        g_last_phase = phase;
        const char *label = "Working";
        switch (phase) {
            case 1: label = "Phase 1/5 Scanning assets & extracting DXBC"; break;
            case 2: label = "Phase 2/5 Compiling DXBC -> Vulkan SPIR-V -> SMOL-V"; break;
            case 3: label = "Phase 3/5 Repacking shaders & Android patches"; break;
            case 4: label = "Phase 4/5 Packing UnityFS data.unity3d (LZ4HC)"; break;
            case 5: label = "Phase 5/5 Writing ZIP32 OBB & runtime files"; break;
        }
        std::printf("[%s]\n", label);
    }
    if (done == total || (phase == 2 && (done % 2048) == 0) || (phase == 4 && (done % 1024) == 0) ||
        phase == 1 || phase == 3 || phase == 5) {
        std::printf("\r  %d / %d  %s                    ", done, total, detail ? detail : "");
        std::fflush(stdout);
    }
}

int main(int argc, char **argv) {
    if (argc < 3) {
        std::fprintf(stderr, "Usage: %s <steam_schedule1_dir> <out_main.obb> [out_runtime_dir]\n", argv[0]);
        return 2;
    }
    const char *src = argv[1];
    const char *obb = argv[2];
    const char *rt  = (argc >= 4) ? argv[3] : "";

    auto t0 = std::chrono::steady_clock::now();
    char err[512] = {};
    int rc = s1_repack_convert_steam_dir(src, obb, rt, cli_progress, nullptr, err, sizeof(err));
    auto t1 = std::chrono::steady_clock::now();
    double sec = std::chrono::duration<double>(t1 - t0).count();
    std::printf("\n");
    if (rc != 0) {
        std::fprintf(stderr, "FAILED (rc=%d, %.2fs): %s\n", rc, sec, err);
        return 1;
    }
    std::error_code ec;
    auto sz = std::filesystem::file_size(obb, ec);
    std::printf("SUCCESS in %.2fs -> %s (%.2f MiB, ZIP32=%s)\n",
                sec, obb, sz / (1024.0 * 1024.0), (sz < 0xFFFFFFFFULL ? "OK" : "OVERFLOW"));
    return 0;
}
