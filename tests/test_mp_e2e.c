/* End-to-end two-process verification of Schedule I LAN & Relay Steamworks multiplayer.
 * Exercises exact Win64 ABI Steamworks.NET ManualDispatch + ISteamMatchmaking +
 * ISteamNetworkingSockets (FishySteamworks) calls across two OS processes.
 */
#define _GNU_SOURCE
#include "s1_runtime.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

/* Minimal mock guest memory region for standalone unit test (identity-mapped) */
static uint8_t g_test_stack[65536];
static uint8_t g_test_heap[8 * 1024 * 1024];
static size_t  g_heap_off = 0;

uint64_t s1_guest_alloc(S1Runtime *rt, size_t size, int writable) {
    (void)rt; (void)writable;
    size = (size + 15u) & ~(size_t)15;
    assert(g_heap_off + size <= sizeof(g_test_heap));
    uint8_t *p = g_test_heap + g_heap_off;
    g_heap_off += size;
    memset(p, 0, size);
    return (uint64_t)(uintptr_t)p;
}
void s1_runtime_sync_cpu(S1Runtime *rt, SeCpu *c) { (void)rt; (void)c; }

static uint64_t g_mock_rt[4] = {0};

static void init_cpu(SeCpu *c, SeRegion *regs) {
    memset(c, 0, sizeof(*c));
    regs[0].base = (uint64_t)(uintptr_t)g_test_stack;
    regs[0].size = sizeof(g_test_stack);
    regs[0].data = g_test_stack;
    regs[0].writable = 1;
    regs[1].base = (uint64_t)(uintptr_t)g_test_heap;
    regs[1].size = sizeof(g_test_heap);
    regs[1].data = g_test_heap;
    regs[1].writable = 1;
    c->regions = regs;
    c->region_count = 2;
    c->platform_context = g_mock_rt;
}

static uint64_t call_steam(SeCpu *c, const char *sym,
                           uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3,
                           uint64_t a4, uint64_t a5) {
    uint64_t tgt = s1_steam_resolve_proc(sym);
    assert(tgt != 0);
    uint64_t sp = (uint64_t)(uintptr_t)(g_test_stack + sizeof(g_test_stack) - 256);
    *(uint64_t *)(uintptr_t)(sp + 0)  = 0xDEADBEEFULL; /* return address */
    *(uint64_t *)(uintptr_t)(sp + 40) = a4;
    *(uint64_t *)(uintptr_t)(sp + 48) = a5;
    c->r[4] = sp;
    c->r[1] = a0; c->r[2] = a1; c->r[8] = a2; c->r[9] = a3;
    c->error = 0;
    int rc = s1_steam_dispatch(c, tgt);
    assert(rc == SE_OK);
    assert(c->rip == 0xDEADBEEFULL);
    return c->r[0];
}

typedef struct {
    int32_t  m_hSteamUser;
    int32_t  m_iCallback;
    uint64_t m_pubParam;
    int32_t  m_cubParam;
    int32_t  _pad;
} TestCbMsg;

static int wait_cb(SeCpu *c, int want_cb, uint8_t *out_param, size_t max_len, int timeout_ms) {
    TestCbMsg *cm = (TestCbMsg *)(uintptr_t)s1_guest_alloc(NULL, 64, 1);
    for (int t = 0; t < timeout_ms; t += 10) {
        call_steam(c, "SteamAPI_ManualDispatch_RunFrame", 1, 0, 0, 0, 0, 0);
        while (call_steam(c, "SteamAPI_ManualDispatch_GetNextCallback", 1, (uint64_t)(uintptr_t)cm, 0, 0, 0, 0)) {
            int got = cm->m_iCallback;
            if (got == want_cb) {
                if (out_param && cm->m_pubParam && cm->m_cubParam > 0) {
                    size_t n = (size_t)cm->m_cubParam < max_len ? (size_t)cm->m_cubParam : max_len;
                    memcpy(out_param, (const void *)(uintptr_t)cm->m_pubParam, n);
                }
                call_steam(c, "SteamAPI_ManualDispatch_FreeLastCallback", 1, 0, 0, 0, 0, 0);
                return 1;
            }
            call_steam(c, "SteamAPI_ManualDispatch_FreeLastCallback", 1, 0, 0, 0, 0, 0);
        }
        usleep(10000);
    }
    return 0;
}

static int run_host(int mode, int port) {
    SeCpu c; SeRegion regs[2];
    init_cpu(&c, regs);
    s1_steam_configure(mode, "HostAlice", mode == S1_MP_MODE_RELAY ? "127.0.0.1" : "", port, "", 0, 0);
    assert(call_steam(&c, "SteamAPI_Init", 0, 0, 0, 0, 0, 0) == 1);
    uint64_t h_mm = call_steam(&c, "SteamInternal_FindOrCreateUserInterface", 1, (uint64_t)(uintptr_t)"SteamMatchMaking009", 0, 0, 0, 0);
    uint64_t h_ns = call_steam(&c, "SteamInternal_FindOrCreateUserInterface", 1, (uint64_t)(uintptr_t)"SteamNetworkingSockets012", 0, 0, 0, 0);
    uint64_t my_sid = call_steam(&c, "SteamAPI_ISteamUser_GetSteamID", h_mm, 0, 0, 0, 0, 0);
    assert(my_sid != 0);

    uint64_t lcall = call_steam(&c, "SteamAPI_ISteamMatchmaking_CreateLobby", h_mm, 2, 4, 0, 0, 0);
    assert(lcall != 0);
    uint8_t lc_buf[32] = {};
    assert(wait_cb(&c, 513, lc_buf, sizeof(lc_buf), 3000));
    uint64_t lid = *(uint64_t *)(lc_buf + 8);
    assert(lid != 0);

    char *k = (char *)(uintptr_t)s1_guest_alloc(NULL, 32, 1);
    char *v = (char *)(uintptr_t)s1_guest_alloc(NULL, 32, 1);
    strcpy(k, "save_name"); strcpy(v, "HylandPointMP");
    call_steam(&c, "SteamAPI_ISteamMatchmaking_SetLobbyData", h_mm, lid, (uint64_t)(uintptr_t)k, (uint64_t)(uintptr_t)v, 0, 0);

    uint32_t lsock = (uint32_t)call_steam(&c, "SteamAPI_ISteamNetworkingSockets_CreateListenSocketP2P", h_ns, 0, 0, 0, 0, 0);
    uint32_t pg    = (uint32_t)call_steam(&c, "SteamAPI_ISteamNetworkingSockets_CreatePollGroup", h_ns, 0, 0, 0, 0, 0);
    assert(lsock != 0 && pg != 0);

    /* Wait for client to join lobby (CB_LOBBY_CHAT_UPDATE = 506) */
    uint8_t upd[64] = {};
    assert(wait_cb(&c, 506, upd, sizeof(upd), 5000));
    assert(call_steam(&c, "SteamAPI_ISteamMatchmaking_GetNumLobbyMembers", h_mm, lid, 0, 0, 0, 0) == 2);

    /* Wait for client lobby chat message (CB_LOBBY_CHAT_MSG = 507) */
    uint8_t cm[32] = {};
    assert(wait_cb(&c, 507, cm, sizeof(cm), 5000));
    uint32_t chat_id = *(uint32_t *)(cm + 20);
    uint64_t *psnd = (uint64_t *)(uintptr_t)s1_guest_alloc(NULL, 16, 1);
    char *cbuf = (char *)(uintptr_t)s1_guest_alloc(NULL, 128, 1);
    int32_t *ptype = (int32_t *)(uintptr_t)s1_guest_alloc(NULL, 16, 1);
    uint64_t clen = call_steam(&c, "SteamAPI_ISteamMatchmaking_GetLobbyChatEntry",
                               h_mm, lid, chat_id, (uint64_t)(uintptr_t)psnd,
                               (uint64_t)(uintptr_t)cbuf, 128);
    (void)ptype;
    assert(clen == 7 && memcmp(cbuf, "READY:1", 7) == 0);

    /* Wait for incoming P2P connection (CB_NET_CONN_STATUS_CHANGED = 1221) */
    uint8_t ev[768] = {};
    assert(wait_cb(&c, 1221, ev, sizeof(ev), 5000));
    uint32_t hconn = *(uint32_t *)(ev + 0);
    assert(hconn != 0);
    assert(call_steam(&c, "SteamAPI_ISteamNetworkingSockets_SetConnectionPollGroup", h_ns, hconn, pg, 0, 0, 0) == 1);
    assert(call_steam(&c, "SteamAPI_ISteamNetworkingSockets_AcceptConnection", h_ns, hconn, 0, 0, 0, 0) == 1);

    /* Receive FishNet ping packet from client via PollGroup */
    uint64_t *pp = (uint64_t *)(uintptr_t)s1_guest_alloc(NULL, 64, 1);
    int got = 0;
    for (int t = 0; t < 3000 && !got; t += 10) {
        got = (int)call_steam(&c, "SteamAPI_ISteamNetworkingSockets_ReceiveMessagesOnPollGroup",
                              h_ns, pg, (uint64_t)(uintptr_t)pp, 8, 0, 0);
        if (!got) usleep(10000);
    }
    assert(got == 1);
    uint64_t msg_va = pp[0];
    uint64_t data_va = *(uint64_t *)(uintptr_t)(msg_va + 0);
    int32_t  data_sz = *(int32_t *)(uintptr_t)(msg_va + 8);
    assert(data_sz == 15 && memcmp((const void *)(uintptr_t)data_va, "FISHNET_PING_42", 15) == 0);
    call_steam(&c, "SteamAPI_SteamNetworkingMessage_t_Release", msg_va, 0, 0, 0, 0, 0);

    /* Reply FishNet pong packet back to client */
    char *pong = (char *)(uintptr_t)s1_guest_alloc(NULL, 32, 1);
    strcpy(pong, "FISHNET_PONG_99");
    assert(call_steam(&c, "SteamAPI_ISteamNetworkingSockets_SendMessageToConnection",
                      h_ns, hconn, (uint64_t)(uintptr_t)pong, 15, 8, 0) == 1);

    usleep(300000);
    call_steam(&c, "SteamAPI_Shutdown", 0, 0, 0, 0, 0, 0);
    return 0;
}

static int run_client(int mode, int port) {
    usleep(350000); /* wait for host lobby */
    SeCpu c; SeRegion regs[2];
    init_cpu(&c, regs);
    s1_steam_configure(mode, "ClientBob",
                       mode == S1_MP_MODE_RELAY ? "127.0.0.1" : "", port,
                       mode == S1_MP_MODE_LAN ? "127.0.0.1" : "", port, 0);
    assert(call_steam(&c, "SteamAPI_Init", 0, 0, 0, 0, 0, 0) == 1);
    uint64_t h_mm = call_steam(&c, "SteamInternal_FindOrCreateUserInterface", 1, (uint64_t)(uintptr_t)"SteamMatchMaking009", 0, 0, 0, 0);
    uint64_t h_ns = call_steam(&c, "SteamInternal_FindOrCreateUserInterface", 1, (uint64_t)(uintptr_t)"SteamNetworkingSockets012", 0, 0, 0, 0);

    /* Request lobby list & join */
    call_steam(&c, "SteamAPI_ISteamMatchmaking_RequestLobbyList", h_mm, 0, 0, 0, 0, 0);
    uint8_t cc[32] = {};
    assert(wait_cb(&c, 703, cc, sizeof(cc), 4000));
    uint64_t lid = call_steam(&c, "SteamAPI_ISteamMatchmaking_GetLobbyByIndex", h_mm, 0, 0, 0, 0, 0);
    assert(lid != 0);

    call_steam(&c, "SteamAPI_ISteamMatchmaking_JoinLobby", h_mm, lid, 0, 0, 0, 0);
    uint8_t le[32] = {};
    assert(wait_cb(&c, 504, le, sizeof(le), 4000));
    assert(*(uint32_t *)(le + 16) == 1); /* k_EChatRoomEnterResponseSuccess */

    char *k = (char *)(uintptr_t)s1_guest_alloc(NULL, 32, 1);
    strcpy(k, "save_name");
    uint64_t vptr = call_steam(&c, "SteamAPI_ISteamMatchmaking_GetLobbyData", h_mm, lid, (uint64_t)(uintptr_t)k, 0, 0, 0);
    assert(strcmp((const char *)(uintptr_t)vptr, "HylandPointMP") == 0);
    assert(call_steam(&c, "SteamAPI_ISteamMatchmaking_GetNumLobbyMembers", h_mm, lid, 0, 0, 0, 0) == 2);

    /* Send lobby chat message */
    char *msg = (char *)(uintptr_t)s1_guest_alloc(NULL, 32, 1);
    strcpy(msg, "READY:1");
    assert(call_steam(&c, "SteamAPI_ISteamMatchmaking_SendLobbyChatMsg", h_mm, lid, (uint64_t)(uintptr_t)msg, 7, 0, 0) == 1);

    /* ConnectP2P to host owner */
    uint64_t owner = call_steam(&c, "SteamAPI_ISteamMatchmaking_GetLobbyOwner", h_mm, lid, 0, 0, 0, 0);
    assert(owner != 0);
    uint64_t id_va = s1_guest_alloc(NULL, 144, 1);
    call_steam(&c, "SteamAPI_SteamNetworkingIdentity_SetSteamID64", id_va, owner, 0, 0, 0, 0);
    uint32_t hconn = (uint32_t)call_steam(&c, "SteamAPI_ISteamNetworkingSockets_ConnectP2P", h_ns, id_va, 0, 0, 0, 0);
    assert(hconn != 0);

    /* Wait for Connected state (m_eState == 3 at +0x008 + 0x0B0 = +0x0B8) */
    int connected = 0;
    for (int tries = 0; tries < 5 && !connected; ++tries) {
        uint8_t ev[768] = {};
        if (wait_cb(&c, 1221, ev, sizeof(ev), 3000)) {
            int32_t st = *(int32_t *)(ev + 8 + 0xB0);
            if (st == 3) connected = 1;
        }
    }
    assert(connected);

    /* Send ping & await pong */
    char *ping = (char *)(uintptr_t)s1_guest_alloc(NULL, 32, 1);
    strcpy(ping, "FISHNET_PING_42");
    assert(call_steam(&c, "SteamAPI_ISteamNetworkingSockets_SendMessageToConnection",
                      h_ns, hconn, (uint64_t)(uintptr_t)ping, 15, 8, 0) == 1);

    uint64_t *pp = (uint64_t *)(uintptr_t)s1_guest_alloc(NULL, 64, 1);
    int got = 0;
    for (int t = 0; t < 3000 && !got; t += 10) {
        got = (int)call_steam(&c, "SteamAPI_ISteamNetworkingSockets_ReceiveMessagesOnConnection",
                              h_ns, hconn, (uint64_t)(uintptr_t)pp, 8, 0, 0);
        if (!got) usleep(10000);
    }
    assert(got == 1);
    uint64_t msg_va = pp[0];
    uint64_t data_va = *(uint64_t *)(uintptr_t)(msg_va + 0);
    int32_t  data_sz = *(int32_t *)(uintptr_t)(msg_va + 8);
    assert(data_sz == 15 && memcmp((const void *)(uintptr_t)data_va, "FISHNET_PONG_99", 15) == 0);
    call_steam(&c, "SteamAPI_SteamNetworkingMessage_t_Release", msg_va, 0, 0, 0, 0, 0);

    call_steam(&c, "SteamAPI_Shutdown", 0, 0, 0, 0, 0, 0);
    return 0;
}

int main(int argc, char **argv) {
    int mode = (argc >= 2 && strcmp(argv[1], "--relay") == 0) ? S1_MP_MODE_RELAY : S1_MP_MODE_LAN;
    int port = (argc >= 3) ? atoi(argv[2]) : (mode == S1_MP_MODE_RELAY ? 27075 : 27074);
    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        _exit(run_client(mode, port));
    }
    int hrc = run_host(mode, port);
    int st = 0;
    waitpid(pid, &st, 0);
    assert(hrc == 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0);
    printf("PASS: Schedule I Multiplayer E2E (%s mode, port %d) — Lobby + Data + Chat + Bidirectional FishySteamworks P2P!\n",
           mode == S1_MP_MODE_RELAY ? "RELAY SERVER" : "LAN DIRECT", port);
    return 0;
}
