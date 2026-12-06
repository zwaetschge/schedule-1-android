/* Clean offline SteamAPI shim for Schedule I static recompilation on Android.
 *
 * Schedule I's SteamManager calls SteamAPI_RestartAppIfNecessary / SteamAPI_Init
 * at startup (via RuntimeInitializeOnLoads.json). On Android there is no Steam
 * client; returning safe offline values (RestartAppIfNecessary=0, Init=0) lets
 * the game run cleanly in single-player offline mode without bypassing DRM or
 * touching Steam servers.
 */
#include "s1_runtime.h"
#include <stdio.h>
#include <string.h>

#define S1_STEAM_THUNK_BASE UINT64_C(0x7ff200000000)

typedef struct {
    const char *name;
    uint64_t ret_val;
} S1SteamEntry;

static const S1SteamEntry g_steam_entries[] = {
    {"SteamAPI_RestartAppIfNecessary", 0}, /* false: do not relaunch via Steam */
    {"SteamAPI_Init",                  0}, /* false: Steam client offline */
    {"SteamInternal_SteamAPI_Init",    1}, /* k_ESteamAPIInitResult_FailedGeneric (offline) */
    {"SteamAPI_IsSteamRunning",        0},
    {"SteamAPI_Shutdown",              0},
    {"SteamAPI_RunCallbacks",          0},
    {"SteamAPI_GetHSteamUser",         0},
    {"SteamAPI_GetHSteamPipe",         0},
    {"GetHSteamUser",                  0},
    {"GetHSteamPipe",                  0},
    {NULL, 0}
};

uint64_t s1_steam_resolve_proc(const char *name) {
    if (!name) return 0;
    for (size_t i = 0; g_steam_entries[i].name; ++i) {
        if (strcmp(g_steam_entries[i].name, name) == 0) {
            return S1_STEAM_THUNK_BASE + (uint64_t)i * 16;
        }
    }
    /* Generic safe 0-return slot for any other SteamAPI_* query when offline */
    if (strncmp(name, "SteamAPI_", 9) == 0 || strncmp(name, "SteamInternal_", 14) == 0) {
        return S1_STEAM_THUNK_BASE + UINT64_C(0x1000);
    }
    return 0;
}

int s1_steam_dispatch(SeCpu *c, uint64_t target) {
    if (target < S1_STEAM_THUNK_BASE || target >= S1_STEAM_THUNK_BASE + UINT64_C(0x2000)) {
        return -999;
    }
    uint64_t ret = 0;
    uint64_t off = target - S1_STEAM_THUNK_BASE;
    if (off < UINT64_C(0x1000) && (off & 15u) == 0) {
        size_t idx = (size_t)(off / 16);
        size_t n = (sizeof(g_steam_entries) / sizeof(g_steam_entries[0])) - 1;
        if (idx < n) ret = g_steam_entries[idx].ret_val;
    }
    uint64_t ra = se_load(c, c->r[4], 8);
    if (c->error) return c->error;
    c->r[4] += 8;
    c->r[0] = ret;
    c->rip = ra;
    return SE_OK;
}
