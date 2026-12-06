/* Clean-room LAN & Dedicated Relay Server SteamAPI multiplayer shim for Schedule I.
 *
 * Implements Steamworks.NET 20+ Flat C API + ManualDispatch + ISteamMatchmaking +
 * ISteamNetworkingSockets (FishySteamworks) + ISteamFriends + ISteamUser + ISteamUtils
 * over TWO zero-DRM transport modes sharing one unified binary TCP wire protocol:
 *
 *   1) S1_MP_MODE_LAN (default):
 *        - Host starts an embedded local TCP hub (default port 27060) + UDP LAN
 *          discovery beacon (broadcast port 27061) when CreateLobby is called.
 *        - LAN clients connect directly to <host_ip>:27060 (auto-discovered in
 *          launcher or entered manually) and join via GameLobbyJoinRequested_t.
 *   2) S1_MP_MODE_RELAY:
 *        - Both Host and Clients make one outbound TCP connection to the user's
 *          own standalone relay server (server/s1_relay_server.py), working across
 *          any NAT / CGNAT / mobile network.
 *   3) S1_MP_MODE_OFFLINE:
 *        - Pure single-player offline mode (SteamAPI_Init = 0).
 */
#define _GNU_SOURCE
#include "s1_runtime.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#ifdef __ANDROID__
#include <android/log.h>
#define MP_LOG(fmt, ...) __android_log_print(ANDROID_LOG_INFO, "ScheduleI-MP", fmt, ##__VA_ARGS__)
#else
#define MP_LOG(fmt, ...) do { fprintf(stderr, "[s1-mp] " fmt "\n", ##__VA_ARGS__); } while (0)
#endif

#define S1_STEAM_THUNK_BASE   UINT64_C(0x7ff200000000)
#define S1_STEAM_DEFAULT_PORT 27060
#define S1_LAN_BEACON_PORT    27061
#define S1_APP_ID             3164500u

/* Wire message types (exact match with server/s1_relay_server.py) */
#define MSG_HELLO            0x01
#define MSG_HELLO_ACK        0x02
#define MSG_LOBBY_CREATE     0x10
#define MSG_LOBBY_CREATED    0x11
#define MSG_LOBBY_LIST_REQ   0x12
#define MSG_LOBBY_LIST_RESP  0x13
#define MSG_LOBBY_JOIN       0x14
#define MSG_LOBBY_ENTER      0x15
#define MSG_LOBBY_LEAVE      0x16
#define MSG_LOBBY_MEMBER_UPD 0x17
#define MSG_LOBBY_SET_DATA   0x18
#define MSG_LOBBY_DATA_UPD   0x19
#define MSG_LOBBY_CHAT_SEND  0x1A
#define MSG_LOBBY_CHAT_MSG   0x1B
#define MSG_P2P_OPEN         0x20
#define MSG_P2P_ACCEPT       0x21
#define MSG_P2P_CLOSE        0x22
#define MSG_P2P_DATA         0x23
#define MSG_PING             0x30
#define MSG_PONG             0x31

#define MAX_WIRE_FRAME (2u * 1024u * 1024u)

/* Steamworks callback IDs (Steamworks SDK 1.59) */
#define CB_GAME_LOBBY_JOIN_REQUESTED 333
#define CB_LOBBY_ENTER               504
#define CB_LOBBY_DATA_UPDATE         505
#define CB_LOBBY_CHAT_UPDATE         506
#define CB_LOBBY_CHAT_MSG            507
#define CB_LOBBY_MATCH_LIST          510
#define CB_LOBBY_CREATED             513
#define CB_STEAM_API_CALL_COMPLETED  703
#define CB_NET_CONN_STATUS_CHANGED   1221

/* Win64 Pack=8 Steamworks structs */
#pragma pack(push, 8)
typedef struct {
    int32_t  m_hSteamUser;
    int32_t  m_iCallback;
    uint64_t m_pubParam;
    int32_t  m_cubParam;
    int32_t  _pad;
} SwCallbackMsg_t;

typedef struct {
    uint64_t m_hAsyncCall;
    int32_t  m_iCallback;
    uint32_t m_cubParam;
} SwSteamAPICallCompleted_t;

typedef struct {
    int32_t  m_eResult;
    int32_t  _pad;
    uint64_t m_ulSteamIDLobby;
} SwLobbyCreated_t;

typedef struct {
    uint64_t m_ulSteamIDLobby;
    uint32_t m_rgfChatPermissions;
    uint8_t  m_bLocked;
    uint8_t  _pad1[3];
    uint32_t m_EChatRoomEnterResponse;
    uint32_t _pad2;
} SwLobbyEnter_t;

typedef struct {
    uint64_t m_ulSteamIDLobby;
    uint64_t m_ulSteamIDMember;
    uint8_t  m_bSuccess;
    uint8_t  _pad[7];
} SwLobbyDataUpdate_t;

typedef struct {
    uint64_t m_ulSteamIDLobby;
    uint64_t m_ulSteamIDUserChanged;
    uint64_t m_ulSteamIDMakingChange;
    uint32_t m_rgfChatMemberStateChange;
    uint32_t _pad;
} SwLobbyChatUpdate_t;

typedef struct {
    uint64_t m_ulSteamIDLobby;
    uint64_t m_ulSteamIDUser;
    uint8_t  m_eChatEntryType;
    uint8_t  _pad[3];
    uint32_t m_iChatID;
} SwLobbyChatMsg_t;

typedef struct {
    uint32_t m_nLobbiesMatching;
} SwLobbyMatchList_t;

typedef struct {
    uint64_t m_steamIDLobby;
    uint64_t m_steamIDFriend;
} SwGameLobbyJoinRequested_t;
#pragma pack(pop)

#pragma pack(push, 1)
typedef struct {
    int32_t m_eType;   /* 16 = SteamID */
    int32_t m_cbSize;  /* 8 */
    uint8_t m_raw[128];
} SwNetIdentity; /* 136 bytes */

typedef struct {
    uint8_t  m_ipv6[16];
    uint16_t m_port;
} SwNetIPAddr; /* 18 bytes */
#pragma pack(pop)

#pragma pack(push, 8)
typedef struct {
    SwNetIdentity m_identityRemote;       /* +0x000 (136) */
    int64_t       m_nUserData;            /* +0x088 (8) */
    uint32_t      m_hListenSocket;        /* +0x090 (4) */
    SwNetIPAddr   m_addrRemote;           /* +0x094 (18) */
    uint16_t      m__pad1;                /* +0x0A6 (2) */
    uint32_t      m_idPOPRemote;          /* +0x0A8 (4) */
    uint32_t      m_idPOPRelay;           /* +0x0AC (4) */
    int32_t       m_eState;               /* +0x0B0 (4) */
    int32_t       m_eEndReason;           /* +0x0B4 (4) */
    char          m_szEndDebug[128];      /* +0x0B8 (128) */
    char          m_szConnDesc[128];      /* +0x138 (128) */
    uint32_t      m_nFlags;               /* +0x1B8 (4) */
    uint32_t      reserved[63];           /* +0x1BC (252) -> total 0x2B8 (696) */
} SwNetConnectionInfo_t;

typedef struct {
    uint32_t              m_hConn;        /* +0x000 */
    uint32_t              _pad0;          /* +0x004 */
    SwNetConnectionInfo_t m_info;         /* +0x008 (696) */
    int32_t               m_eOldState;    /* +0x2C0 */
    int32_t               _pad1;          /* +0x2C4 -> total 0x2C8 (712) */
} SwNetConnectionStatusChanged_t;

typedef struct {
    uint64_t      m_pData;                /* +0x00 */
    int32_t       m_cbSize;               /* +0x08 */
    uint32_t      m_conn;                 /* +0x0C */
    SwNetIdentity m_identityPeer;         /* +0x10 (136) */
    int64_t       m_nConnUserData;        /* +0x98 */
    int64_t       m_usecTimeReceived;     /* +0xA0 */
    int64_t       m_nMessageNumber;       /* +0xA8 */
    uint64_t      m_pfnFreeData;          /* +0xB0 */
    uint64_t      m_pfnRelease;           /* +0xB8 */
    int32_t       m_nChannel;             /* +0xC0 */
    int32_t       m_nFlags;               /* +0xC4 */
    int64_t       m_nUserData;            /* +0xC8 */
    uint16_t      m_idxLane;              /* +0xD0 */
    uint16_t      _pad1;                  /* +0xD2 */
    uint32_t      _pad2;                  /* +0xD4 -> total 0xD8 (216) */
} SwNetworkingMessage_t;
#pragma pack(pop)

/* ---- Endian & framing helpers ---- */
static inline uint16_t r_u16(const uint8_t *p) { return (uint16_t)p[0] | ((uint16_t)p[1] << 8); }
static inline uint32_t r_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline uint64_t r_u64(const uint8_t *p) {
    return (uint64_t)r_u32(p) | ((uint64_t)r_u32(p + 4) << 32);
}
static inline void w_u16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v & 0xFF); p[1] = (uint8_t)(v >> 8); }
static inline void w_u32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFF); p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF); p[3] = (uint8_t)((v >> 24) & 0xFF);
}
static inline void w_u64(uint8_t *p, uint64_t v) {
    w_u32(p, (uint32_t)(v & 0xFFFFFFFFu)); w_u32(p + 4, (uint32_t)(v >> 32));
}

static uint64_t now_usec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)(ts.tv_nsec / 1000ULL);
}

static uint64_t make_steam_id(const char *name) {
    uint32_t h = 2166136261u;
    if (name) {
        for (const unsigned char *p = (const unsigned char *)name; *p; ++p) {
            h ^= *p;
            h *= 16777619u;
        }
    }
    if ((h & 0x0FFFFFFFu) == 0) h |= 1u;
    return UINT64_C(0x0110000100000000) | (uint64_t)(h & 0x7FFFFFFFu);
}

static int send_all_fd(int fd, const uint8_t *buf, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, buf + sent, len - sent, MSG_NOSIGNAL);
        if (n > 0) {
            sent += (size_t)n;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            struct pollfd pfd = {fd, POLLOUT, 0};
            if (poll(&pfd, 1, 2000) <= 0) return -1;
        } else {
            return -1;
        }
    }
    return 0;
}

static int send_frame_fd(int fd, uint8_t mtype, const uint8_t *payload, uint32_t plen) {
    if (fd < 0) return -1;
    uint8_t hdr[5];
    w_u32(hdr, plen);
    hdr[4] = mtype;
    if (send_all_fd(fd, hdr, 5) != 0) return -1;
    if (plen > 0 && payload) {
        if (send_all_fd(fd, payload, plen) != 0) return -1;
    }
    return 0;
}

static int recv_exact_fd(int fd, uint8_t *buf, size_t len, volatile int *stop_flag) {
    size_t got = 0;
    while (got < len) {
        if (stop_flag && *stop_flag) return -1;
        struct pollfd pfd = {fd, POLLIN, 0};
        int pr = poll(&pfd, 1, 200);
        if (pr == 0) continue;
        if (pr < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        ssize_t n = recv(fd, buf + got, len - got, 0);
        if (n > 0) got += (size_t)n;
        else if (n == 0) return -1;
        else if (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK) return -1;
    }
    return 0;
}

static int tcp_connect_host(const char *host, int port, int timeout_ms) {
    if (!host || !host[0] || port <= 0) return -1;
    char port_s[16];
    snprintf(port_s, sizeof(port_s), "%d", port);
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *res = NULL;
    if (getaddrinfo(host, port_s, &hints, &res) != 0 || !res) return -1;

    int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0) { freeaddrinfo(res); return -1; }

    int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    int rc = connect(fd, res->ai_addr, res->ai_addrlen);
    freeaddrinfo(res);
    if (rc < 0 && errno != EINPROGRESS) { close(fd); return -1; }
    if (rc != 0) {
        struct pollfd pfd = {fd, POLLOUT, 0};
        if (poll(&pfd, 1, timeout_ms) <= 0) { close(fd); return -1; }
        int so_err = 0; socklen_t slen = sizeof(so_err);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &slen) != 0 || so_err != 0) {
            close(fd);
            return -1;
        }
    }
    fcntl(fd, F_SETFL, flags);
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    return fd;
}

static void get_local_lan_ip(char *out, size_t cap) {
    snprintf(out, cap, "127.0.0.1");
    struct ifaddrs *ifap = NULL;
    if (getifaddrs(&ifap) != 0 || !ifap) return;
    for (struct ifaddrs *ifa = ifap; ifa; ifa = ifa->ifa_next) {
        if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
        if ((ifa->ifa_flags & IFF_LOOPBACK) || !(ifa->ifa_flags & IFF_UP)) continue;
        struct sockaddr_in *sa = (struct sockaddr_in *)ifa->ifa_addr;
        char ip[64];
        if (inet_ntop(AF_INET, &sa->sin_addr, ip, sizeof(ip))) {
            snprintf(out, cap, "%s", ip);
            if (strncmp(ip, "192.168.", 8) == 0 || strncmp(ip, "10.", 3) == 0) break;
        }
    }
    freeifaddrs(ifap);
}

/* ---- Global Multiplayer State ---- */
#define MAX_CALLBACKS     256
#define MAX_APICALLS      64
#define MAX_LOBBY_MEMBERS 16
#define MAX_LOBBY_KV      64
#define MAX_LOBBY_CHATS   64
#define MAX_LOBBY_LIST    32
#define MAX_PEERS         32
#define MAX_CONNS         32
#define MAX_LISTEN_SOCKS  8
#define MAX_POLL_GROUPS   8
#define MAX_RECV_QUEUE    512
#define MAX_HUB_CLIENTS   16

/* Guest slab layout (allocated once via s1_guest_alloc on SteamAPI_Init):
 *   0x000000 .. 0x01FFFF : 256 x 512 B ring string pool
 *   0x020000 .. 0x023FFF : 16 KiB callback param staging buffer
 *   0x024000 .. 0x025FFF : SteamAPI context & misc scratch
 *   0x026000 .. 0x425FFF : 256 x (256 B SwNetworkingMessage_t + 16128 B payload) = 4 MiB message pool
 */
#define SLAB_STR_RING_OFF   0x000000u
#define SLAB_STR_SLOTS      256u
#define SLAB_STR_STRIDE     512u
#define SLAB_CB_PARAM_OFF   0x020000u
#define SLAB_CB_PARAM_CAP   0x004000u
#define SLAB_MISC_OFF       0x024000u
#define SLAB_MSG_POOL_OFF   0x026000u
#define SLAB_MSG_SLOTS      256u
#define SLAB_MSG_SLOT_SZ    16384u
#define SLAB_MSG_DATA_OFF   256u
#define SLAB_MSG_MAX_DATA   (SLAB_MSG_SLOT_SZ - SLAB_MSG_DATA_OFF)
#define SLAB_TOTAL_SIZE     (SLAB_MSG_POOL_OFF + SLAB_MSG_SLOTS * SLAB_MSG_SLOT_SZ)

typedef struct {
    int32_t  cb_id;
    uint32_t param_len;
    uint8_t  param[768];
} QueuedCallback;

typedef struct {
    uint64_t call_id;
    int32_t  cb_id;
    uint32_t param_len;
    int      ready;
    uint8_t  param[64];
} AsyncCallSlot;

typedef struct {
    uint64_t steam_id;
    char     name[64];
} MemberInfo;

typedef struct {
    char key[128];
    char val[512];
} LobbyKV;

typedef struct {
    uint32_t chat_id;
    uint64_t sender_id;
    uint16_t len;
    uint8_t  data[1024];
} ChatEntry;

typedef struct {
    uint64_t lobby_id;
    uint64_t owner_id;
    uint16_t members;
    uint16_t max_members;
    char     owner_name[64];
} ListedLobby;

typedef struct {
    int      in_use;
    uint32_t handle;
    int32_t  virtual_port;
    uint64_t peer_steam_id;
    uint32_t listen_socket;
    uint32_t poll_group;
    int32_t  state; /* 0=None, 1=Connecting, 3=Connected, 4=ClosedByPeer */
    int64_t  user_data;
} NetConn;

typedef struct {
    uint32_t conn_handle;
    uint64_t peer_steam_id;
    int32_t  flags;
    uint64_t usec_recv;
    int64_t  msg_num;
    uint32_t len;
    uint8_t *data;
} QueuedNetMsg;

/* Embedded LAN Hub client slot */
typedef struct {
    int      fd;
    uint64_t steam_id;
    char     name[64];
    int      in_lobby;
} HubClient;

static struct {
    pthread_mutex_t mtx;
    int             mtx_inited;

    /* Configuration (set before SteamAPI_Init via s1_steam_configure) */
    int      mode;              /* S1_MP_MODE_* */
    char     player_name[64];
    char     relay_host[128];
    int      relay_port;
    char     auto_join_host[128];
    int      auto_join_port;
    uint64_t auto_join_lobby_id;

    /* Runtime identity */
    int      initialized;
    uint64_t local_steam_id;
    uint64_t init_usec;
    int      run_frame_count;
    int      auto_join_fired;

    /* Guest memory slab */
    uint64_t slab_va;
    uint8_t *slab_ptr;
    uint32_t str_ring_next;
    uint8_t  msg_slot_used[SLAB_MSG_SLOTS];

    /* Callback & APICall queues */
    QueuedCallback cb_q[MAX_CALLBACKS];
    int            cb_head, cb_tail, cb_count;
    AsyncCallSlot  calls[MAX_APICALLS];
    uint64_t       next_call_id;

    /* Active lobby state */
    uint64_t   lobby_id;
    uint64_t   lobby_owner;
    int        lobby_max_members;
    int        lobby_is_host;
    int        lobby_member_cnt;
    MemberInfo lobby_members[MAX_LOBBY_MEMBERS];
    int        lobby_kv_cnt;
    LobbyKV    lobby_kv[MAX_LOBBY_KV];
    ChatEntry  lobby_chats[MAX_LOBBY_CHATS];
    int        lobby_chat_head;
    uint32_t   next_local_chat_id;

    /* Lobby list & known peers */
    int         listed_cnt;
    ListedLobby listed[MAX_LOBBY_LIST];
    int         peer_cnt;
    MemberInfo  peers[MAX_PEERS];

    /* ISteamNetworkingSockets state */
    uint32_t     listen_socks[MAX_LISTEN_SOCKS]; /* virtual_port + 1 (0 = unused) */
    uint8_t      poll_groups[MAX_POLL_GROUPS];
    NetConn      conns[MAX_CONNS];
    uint32_t     next_conn_handle;
    int64_t      next_msg_num;
    QueuedNetMsg recv_q[MAX_RECV_QUEUE];
    int          recv_head, recv_tail, recv_count;

    /* Outbound TCP transport (Relay Server or Remote LAN Host) */
    int          net_fd;
    pthread_t    net_thread;
    int          net_thread_running;
    volatile int net_stop;
    uint64_t     pending_create_call;
    uint64_t     pending_join_call;
    uint64_t     pending_list_call;

    /* Embedded LAN Host Hub (active when mode==LAN and hosting a lobby) */
    int          hub_listen_fd;
    int          hub_port;
    pthread_t    hub_thread;
    int          hub_running;
    volatile int hub_stop;
    HubClient    hub_clients[MAX_HUB_CLIENTS];
    char         local_lan_ip[64];
} g_mp = {
    .mode = S1_MP_MODE_LAN,
    .player_name = "Player",
    .relay_port = S1_STEAM_DEFAULT_PORT,
    .auto_join_port = S1_STEAM_DEFAULT_PORT,
    .net_fd = -1,
    .hub_listen_fd = -1,
    .hub_port = S1_STEAM_DEFAULT_PORT,
    .next_call_id = 1,
    .next_conn_handle = 1,
    .next_msg_num = 1,
    .next_local_chat_id = 1,
};

static void mp_lock(void) {
    if (!g_mp.mtx_inited) {
        pthread_mutex_init(&g_mp.mtx, NULL);
        g_mp.mtx_inited = 1;
    }
    pthread_mutex_lock(&g_mp.mtx);
}
static void mp_unlock(void) { pthread_mutex_unlock(&g_mp.mtx); }

/* ---- Callback & APICall queue helpers (caller holds g_mp.mtx) ---- */
static void push_callback_locked(int32_t cb_id, const void *param, uint32_t len) {
    if (g_mp.cb_count >= MAX_CALLBACKS || len > sizeof(g_mp.cb_q[0].param)) return;
    QueuedCallback *q = &g_mp.cb_q[g_mp.cb_tail];
    q->cb_id = cb_id;
    q->param_len = len;
    if (len && param) memcpy(q->param, param, len);
    g_mp.cb_tail = (g_mp.cb_tail + 1) % MAX_CALLBACKS;
    g_mp.cb_count++;
}

static uint64_t alloc_apicall_locked(int32_t cb_id) {
    uint64_t id = g_mp.next_call_id++;
    AsyncCallSlot *slot = &g_mp.calls[id % MAX_APICALLS];
    memset(slot, 0, sizeof(*slot));
    slot->call_id = id;
    slot->cb_id = cb_id;
    return id;
}

static void complete_apicall_locked(uint64_t call_id, int32_t cb_id, const void *param, uint32_t len) {
    if (!call_id || len > sizeof(g_mp.calls[0].param)) return;
    AsyncCallSlot *slot = &g_mp.calls[call_id % MAX_APICALLS];
    slot->call_id = call_id;
    slot->cb_id = cb_id;
    slot->param_len = len;
    if (len && param) memcpy(slot->param, param, len);
    slot->ready = 1;

    SwSteamAPICallCompleted_t cc;
    memset(&cc, 0, sizeof(cc));
    cc.m_hAsyncCall = call_id;
    cc.m_iCallback = cb_id;
    cc.m_cubParam = len;
    push_callback_locked(CB_STEAM_API_CALL_COMPLETED, &cc, sizeof(cc));
}

static void record_peer_locked(uint64_t sid, const char *name) {
    if (!sid || !name || !name[0]) return;
    for (int i = 0; i < g_mp.peer_cnt; ++i) {
        if (g_mp.peers[i].steam_id == sid) {
            snprintf(g_mp.peers[i].name, sizeof(g_mp.peers[i].name), "%s", name);
            return;
        }
    }
    if (g_mp.peer_cnt < MAX_PEERS) {
        g_mp.peers[g_mp.peer_cnt].steam_id = sid;
        snprintf(g_mp.peers[g_mp.peer_cnt].name, sizeof(g_mp.peers[0].name), "%s", name);
        g_mp.peer_cnt++;
    }
}

static const char *lookup_peer_name_locked(uint64_t sid) {
    if (sid == g_mp.local_steam_id) return g_mp.player_name;
    for (int i = 0; i < g_mp.lobby_member_cnt; ++i) {
        if (g_mp.lobby_members[i].steam_id == sid) return g_mp.lobby_members[i].name;
    }
    for (int i = 0; i < g_mp.peer_cnt; ++i) {
        if (g_mp.peers[i].steam_id == sid) return g_mp.peers[i].name;
    }
    return "Player";
}

static void set_lobby_kv_locked(const char *k, const char *v) {
    if (!k || !k[0]) return;
    for (int i = 0; i < g_mp.lobby_kv_cnt; ++i) {
        if (strcmp(g_mp.lobby_kv[i].key, k) == 0) {
            if (!v) {
                g_mp.lobby_kv[i] = g_mp.lobby_kv[g_mp.lobby_kv_cnt - 1];
                g_mp.lobby_kv_cnt--;
            } else {
                snprintf(g_mp.lobby_kv[i].val, sizeof(g_mp.lobby_kv[i].val), "%s", v);
            }
            return;
        }
    }
    if (v && g_mp.lobby_kv_cnt < MAX_LOBBY_KV) {
        snprintf(g_mp.lobby_kv[g_mp.lobby_kv_cnt].key, sizeof(g_mp.lobby_kv[0].key), "%s", k);
        snprintf(g_mp.lobby_kv[g_mp.lobby_kv_cnt].val, sizeof(g_mp.lobby_kv[0].val), "%s", v);
        g_mp.lobby_kv_cnt++;
    }
}

static const char *get_lobby_kv_locked(const char *k) {
    if (!k) return "";
    for (int i = 0; i < g_mp.lobby_kv_cnt; ++i) {
        if (strcmp(g_mp.lobby_kv[i].key, k) == 0) return g_mp.lobby_kv[i].val;
    }
    return "";
}

static void add_lobby_member_locked(uint64_t sid, const char *name) {
    record_peer_locked(sid, name);
    for (int i = 0; i < g_mp.lobby_member_cnt; ++i) {
        if (g_mp.lobby_members[i].steam_id == sid) {
            if (name && name[0]) snprintf(g_mp.lobby_members[i].name, sizeof(g_mp.lobby_members[0].name), "%s", name);
            return;
        }
    }
    if (g_mp.lobby_member_cnt < MAX_LOBBY_MEMBERS) {
        g_mp.lobby_members[g_mp.lobby_member_cnt].steam_id = sid;
        snprintf(g_mp.lobby_members[g_mp.lobby_member_cnt].name, sizeof(g_mp.lobby_members[0].name),
                 "%s", (name && name[0]) ? name : "Player");
        g_mp.lobby_member_cnt++;
    }
}

static void remove_lobby_member_locked(uint64_t sid) {
    for (int i = 0; i < g_mp.lobby_member_cnt; ++i) {
        if (g_mp.lobby_members[i].steam_id == sid) {
            for (int j = i + 1; j < g_mp.lobby_member_cnt; ++j) {
                g_mp.lobby_members[j - 1] = g_mp.lobby_members[j];
            }
            g_mp.lobby_member_cnt--;
            return;
        }
    }
}

static uint32_t store_chat_locked(uint32_t chat_id, uint64_t sender, const uint8_t *msg, uint16_t len) {
    if (len > sizeof(g_mp.lobby_chats[0].data)) len = sizeof(g_mp.lobby_chats[0].data);
    ChatEntry *ce = &g_mp.lobby_chats[g_mp.lobby_chat_head % MAX_LOBBY_CHATS];
    g_mp.lobby_chat_head++;
    ce->chat_id = chat_id;
    ce->sender_id = sender;
    ce->len = len;
    if (len && msg) memcpy(ce->data, msg, len);
    return chat_id;
}

/* ---- NetworkingSockets helpers (caller holds g_mp.mtx) ---- */
static void fill_conn_info_locked(const NetConn *nc, SwNetConnectionInfo_t *info) {
    memset(info, 0, sizeof(*info));
    info->m_identityRemote.m_eType = 16; /* SteamID */
    info->m_identityRemote.m_cbSize = 8;
    w_u64(info->m_identityRemote.m_raw, nc->peer_steam_id);
    info->m_nUserData = nc->user_data;
    info->m_hListenSocket = nc->listen_socket;
    info->m_eState = nc->state;
    snprintf(info->m_szConnDesc, sizeof(info->m_szConnDesc), "s1-p2p:0x%llx:%d",
             (unsigned long long)nc->peer_steam_id, nc->virtual_port);
}

static void emit_conn_status_locked(const NetConn *nc, int32_t old_state) {
    SwNetConnectionStatusChanged_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.m_hConn = nc->handle;
    fill_conn_info_locked(nc, &ev.m_info);
    ev.m_eOldState = old_state;
    push_callback_locked(CB_NET_CONN_STATUS_CHANGED, &ev, sizeof(ev));
}

static NetConn *find_conn_by_handle_locked(uint32_t h) {
    if (!h) return NULL;
    for (int i = 0; i < MAX_CONNS; ++i) {
        if (g_mp.conns[i].in_use && g_mp.conns[i].handle == h) return &g_mp.conns[i];
    }
    return NULL;
}

static NetConn *find_conn_by_peer_locked(uint64_t peer_sid, int32_t vport) {
    for (int i = 0; i < MAX_CONNS; ++i) {
        if (g_mp.conns[i].in_use && g_mp.conns[i].peer_steam_id == peer_sid &&
            (vport < 0 || g_mp.conns[i].virtual_port == vport)) {
            return &g_mp.conns[i];
        }
    }
    return NULL;
}

static NetConn *alloc_conn_locked(uint64_t peer_sid, int32_t vport, uint32_t listen_sock, int32_t init_state) {
    for (int i = 0; i < MAX_CONNS; ++i) {
        if (!g_mp.conns[i].in_use) {
            NetConn *nc = &g_mp.conns[i];
            memset(nc, 0, sizeof(*nc));
            nc->in_use = 1;
            nc->handle = g_mp.next_conn_handle++;
            nc->peer_steam_id = peer_sid;
            nc->virtual_port = vport;
            nc->listen_socket = listen_sock;
            nc->state = init_state;
            return nc;
        }
    }
    return NULL;
}

static uint32_t find_listen_sock_locked(int32_t vport) {
    for (int i = 0; i < MAX_LISTEN_SOCKS; ++i) {
        if (g_mp.listen_socks[i] == (uint32_t)(vport + 1)) return (uint32_t)(i + 1);
    }
    for (int i = 0; i < MAX_LISTEN_SOCKS; ++i) {
        if (g_mp.listen_socks[i] != 0) return (uint32_t)(i + 1);
    }
    return 0;
}

static void enqueue_recv_msg_locked(uint32_t hconn, uint64_t peer_sid, int32_t flags, const uint8_t *data, uint32_t len) {
    if (g_mp.recv_count >= MAX_RECV_QUEUE || len == 0 || len > SLAB_MSG_MAX_DATA) return;
    uint8_t *copy = (uint8_t *)malloc(len);
    if (!copy) return;
    memcpy(copy, data, len);
    QueuedNetMsg *m = &g_mp.recv_q[g_mp.recv_tail];
    m->conn_handle = hconn;
    m->peer_steam_id = peer_sid;
    m->flags = flags;
    m->usec_recv = now_usec();
    m->msg_num = g_mp.next_msg_num++;
    m->len = len;
    m->data = copy;
    g_mp.recv_tail = (g_mp.recv_tail + 1) % MAX_RECV_QUEUE;
    g_mp.recv_count++;
}

/* ---- Handle incoming P2P message locally (caller holds g_mp.mtx) ---- */
static void handle_local_p2p_locked(uint8_t mtype, uint64_t src_sid, const uint8_t *rest, size_t rest_len) {
    if (rest_len < 8) return;
    int32_t vport = (int32_t)r_u32(rest + 0);

    if (mtype == MSG_P2P_OPEN) {
        uint32_t lsock = find_listen_sock_locked(vport);
        NetConn *nc = find_conn_by_peer_locked(src_sid, vport);
        if (!nc) nc = alloc_conn_locked(src_sid, vport, lsock, 1 /* Connecting */);
        if (nc) {
            int32_t old = nc->state;
            nc->listen_socket = lsock;
            nc->state = 1;
            emit_conn_status_locked(nc, old == 1 ? 0 : old);
            MP_LOG("P2P incoming OPEN from 0x%llx vport=%d -> hConn=%u (lsock=%u)",
                   (unsigned long long)src_sid, vport, nc->handle, lsock);
        }
    } else if (mtype == MSG_P2P_ACCEPT) {
        NetConn *nc = find_conn_by_peer_locked(src_sid, vport);
        if (nc && nc->state != 3) {
            int32_t old = nc->state;
            nc->state = 3; /* Connected */
            emit_conn_status_locked(nc, old);
            MP_LOG("P2P ACCEPTED by 0x%llx vport=%d -> hConn=%u CONNECTED",
                   (unsigned long long)src_sid, vport, nc->handle);
        }
    } else if (mtype == MSG_P2P_CLOSE) {
        NetConn *nc = find_conn_by_peer_locked(src_sid, vport);
        if (nc) {
            int32_t old = nc->state;
            nc->state = 4; /* ClosedByPeer */
            emit_conn_status_locked(nc, old);
        }
    } else if (mtype == MSG_P2P_DATA) {
        int32_t flags = (int32_t)r_u32(rest + 4);
        const uint8_t *payload = rest + 8;
        uint32_t plen = (uint32_t)(rest_len - 8);
        NetConn *nc = find_conn_by_peer_locked(src_sid, vport);
        if (!nc) nc = find_conn_by_peer_locked(src_sid, -1);
        if (nc) {
            enqueue_recv_msg_locked(nc->handle, src_sid, flags, payload, plen);
        }
    }
}

/* ---- Forward P2P packet to peer (either via embedded LAN Hub or outbound Relay/Host TCP) ---- */
static void send_p2p_wire_locked(uint8_t mtype, uint64_t dst_sid, int32_t vport, int32_t arg2,
                                 const uint8_t *payload, uint32_t plen) {
    /* Loopback to self? */
    if (dst_sid == g_mp.local_steam_id) {
        uint8_t *tmp = (uint8_t *)malloc(8 + plen);
        if (tmp) {
            w_u32(tmp, (uint32_t)vport);
            w_u32(tmp + 4, (uint32_t)arg2);
            if (plen && payload) memcpy(tmp + 8, payload, plen);
            handle_local_p2p_locked(mtype, g_mp.local_steam_id, tmp, 8 + plen);
            free(tmp);
        }
        return;
    }

    uint32_t total = 16u + plen;
    uint8_t *buf = (uint8_t *)malloc(total);
    if (!buf) return;

    /* If we are the embedded LAN Host Hub, route directly to target HubClient! */
    if (g_mp.hub_running && g_mp.mode == S1_MP_MODE_LAN && g_mp.net_fd < 0) {
        w_u64(buf + 0, g_mp.local_steam_id);
        w_u32(buf + 8, (uint32_t)vport);
        w_u32(buf + 12, (uint32_t)arg2);
        if (plen && payload) memcpy(buf + 16, payload, plen);
        for (int i = 0; i < MAX_HUB_CLIENTS; ++i) {
            if (g_mp.hub_clients[i].fd >= 0 && g_mp.hub_clients[i].steam_id == dst_sid) {
                send_frame_fd(g_mp.hub_clients[i].fd, mtype, buf, total);
                break;
            }
        }
        free(buf);
        return;
    }

    /* Otherwise send over outbound TCP socket (Relay Server or Remote LAN Host) */
    if (g_mp.net_fd >= 0) {
        w_u64(buf + 0, dst_sid);
        w_u32(buf + 8, (uint32_t)vport);
        w_u32(buf + 12, (uint32_t)arg2);
        if (plen && payload) memcpy(buf + 16, payload, plen);
        send_frame_fd(g_mp.net_fd, mtype, buf, total);
    }
    free(buf);
}

/* ---- Embedded LAN Host Hub (TCP + UDP Broadcast Beacon) ---- */
static size_t pack_str16_buf(uint8_t *dst, size_t cap, const char *s) {
    size_t n = s ? strlen(s) : 0;
    if (n > 512) n = 512;
    if (2 + n > cap) return 0;
    w_u16(dst, (uint16_t)n);
    if (n) memcpy(dst + 2, s, n);
    return 2 + n;
}

static size_t build_hub_lobby_enter_locked(uint8_t *out, size_t cap, uint32_t resp) {
    if (cap < 24) return 0;
    size_t p = 0;
    w_u64(out + p, g_mp.lobby_id); p += 8;
    w_u32(out + p, resp); p += 4;
    w_u64(out + p, g_mp.lobby_owner); p += 8;
    w_u16(out + p, (uint16_t)g_mp.lobby_max_members); p += 2;
    w_u16(out + p, (uint16_t)g_mp.lobby_member_cnt); p += 2;
    for (int i = 0; i < g_mp.lobby_member_cnt && p + 12 < cap; ++i) {
        w_u64(out + p, g_mp.lobby_members[i].steam_id); p += 8;
        p += pack_str16_buf(out + p, cap - p, g_mp.lobby_members[i].name);
    }
    if (p + 2 > cap) return p;
    w_u16(out + p, (uint16_t)g_mp.lobby_kv_cnt); p += 2;
    for (int i = 0; i < g_mp.lobby_kv_cnt && p + 16 < cap; ++i) {
        p += pack_str16_buf(out + p, cap - p, g_mp.lobby_kv[i].key);
        p += pack_str16_buf(out + p, cap - p, g_mp.lobby_kv[i].val);
    }
    return p;
}

static void hub_broadcast_locked(uint8_t mtype, const uint8_t *data, uint32_t len, uint64_t exclude_sid) {
    for (int i = 0; i < MAX_HUB_CLIENTS; ++i) {
        if (g_mp.hub_clients[i].fd >= 0 && g_mp.hub_clients[i].in_lobby &&
            g_mp.hub_clients[i].steam_id != exclude_sid) {
            send_frame_fd(g_mp.hub_clients[i].fd, mtype, data, len);
        }
    }
}

static void hub_send_udp_beacon_locked(int udp_fd) {
    if (udp_fd < 0 || !g_mp.lobby_id) return;
    /* Beacon format: "S1LN"(4) + lobby_id(8) + owner_id(8) + tcp_port(2) + mem(2) + max(2) + nlen(2) + host_name */
    uint8_t pkt[128];
    memcpy(pkt, "S1LN", 4);
    w_u64(pkt + 4, g_mp.lobby_id);
    w_u64(pkt + 12, g_mp.lobby_owner);
    w_u16(pkt + 20, (uint16_t)g_mp.hub_port);
    w_u16(pkt + 22, (uint16_t)g_mp.lobby_member_cnt);
    w_u16(pkt + 24, (uint16_t)g_mp.lobby_max_members);
    size_t n = pack_str16_buf(pkt + 26, sizeof(pkt) - 26, g_mp.player_name);

    struct sockaddr_in dst;
    memset(&dst, 0, sizeof(dst));
    dst.sin_family = AF_INET;
    dst.sin_port = htons(S1_LAN_BEACON_PORT);
    dst.sin_addr.s_addr = INADDR_BROADCAST;
    sendto(udp_fd, pkt, 26 + n, 0, (struct sockaddr *)&dst, sizeof(dst));
}

static void hub_handle_client_frame_locked(HubClient *hc, uint8_t mtype, const uint8_t *p, uint32_t plen) {
    if (mtype == MSG_PING) {
        send_frame_fd(hc->fd, MSG_PONG, p, plen);
        return;
    }
    if (mtype == MSG_HELLO && plen >= 10) {
        hc->steam_id = r_u64(p);
        uint16_t nl = r_u16(p + 8);
        if (nl >= sizeof(hc->name)) nl = sizeof(hc->name) - 1;
        if (10u + nl <= plen) {
            memcpy(hc->name, p + 10, nl);
            hc->name[nl] = 0;
        }
        record_peer_locked(hc->steam_id, hc->name);
        uint8_t ack[9];
        w_u64(ack, hc->steam_id); ack[8] = 1;
        send_frame_fd(hc->fd, MSG_HELLO_ACK, ack, 9);
        MP_LOG("[LAN-Hub] HELLO from '%s' (0x%llx)", hc->name, (unsigned long long)hc->steam_id);
        return;
    }
    if (mtype == MSG_LOBBY_LIST_REQ) {
        uint8_t out[4096];
        size_t pos = 0;
        if (g_mp.lobby_id) {
            w_u16(out + pos, 1); pos += 2;
            w_u64(out + pos, g_mp.lobby_id); pos += 8;
            w_u64(out + pos, g_mp.lobby_owner); pos += 8;
            w_u16(out + pos, (uint16_t)g_mp.lobby_member_cnt); pos += 2;
            w_u16(out + pos, (uint16_t)g_mp.lobby_max_members); pos += 2;
            pos += pack_str16_buf(out + pos, sizeof(out) - pos, g_mp.player_name);
            w_u16(out + pos, (uint16_t)g_mp.lobby_kv_cnt); pos += 2;
            for (int i = 0; i < g_mp.lobby_kv_cnt && pos + 32 < sizeof(out); ++i) {
                pos += pack_str16_buf(out + pos, sizeof(out) - pos, g_mp.lobby_kv[i].key);
                pos += pack_str16_buf(out + pos, sizeof(out) - pos, g_mp.lobby_kv[i].val);
            }
        } else {
            w_u16(out, 0); pos = 2;
        }
        send_frame_fd(hc->fd, MSG_LOBBY_LIST_RESP, out, (uint32_t)pos);
        return;
    }
    if (mtype == MSG_LOBBY_JOIN && plen >= 8) {
        uint64_t req_id = r_u64(p);
        uint8_t out[8192];
        if (!g_mp.lobby_id || (req_id != 0 && req_id != g_mp.lobby_id)) {
            memset(out, 0, 26);
            w_u64(out, req_id); w_u32(out + 8, 2); /* doesn't exist */
            send_frame_fd(hc->fd, MSG_LOBBY_ENTER, out, 26);
            return;
        }
        hc->in_lobby = 1;
        add_lobby_member_locked(hc->steam_id, hc->name);
        size_t n = build_hub_lobby_enter_locked(out, sizeof(out), 1);
        send_frame_fd(hc->fd, MSG_LOBBY_ENTER, out, (uint32_t)n);

        /* Notify host locally & other LAN clients */
        SwLobbyChatUpdate_t lcu;
        memset(&lcu, 0, sizeof(lcu));
        lcu.m_ulSteamIDLobby = g_mp.lobby_id;
        lcu.m_ulSteamIDUserChanged = hc->steam_id;
        lcu.m_ulSteamIDMakingChange = hc->steam_id;
        lcu.m_rgfChatMemberStateChange = 1; /* Entered */
        push_callback_locked(CB_LOBBY_CHAT_UPDATE, &lcu, sizeof(lcu));

        uint8_t upd[128];
        w_u64(upd + 0, g_mp.lobby_id);
        w_u64(upd + 8, hc->steam_id);
        w_u64(upd + 16, hc->steam_id);
        w_u32(upd + 24, 1);
        size_t un = 28 + pack_str16_buf(upd + 28, sizeof(upd) - 28, hc->name);
        hub_broadcast_locked(MSG_LOBBY_MEMBER_UPD, upd, (uint32_t)un, hc->steam_id);
        MP_LOG("[LAN-Hub] '%s' joined lobby 0x%llx (%d/%d)", hc->name,
               (unsigned long long)g_mp.lobby_id, g_mp.lobby_member_cnt, g_mp.lobby_max_members);
        return;
    }
    if (mtype == MSG_LOBBY_LEAVE) {
        if (hc->in_lobby) {
            hc->in_lobby = 0;
            remove_lobby_member_locked(hc->steam_id);
            SwLobbyChatUpdate_t lcu;
            memset(&lcu, 0, sizeof(lcu));
            lcu.m_ulSteamIDLobby = g_mp.lobby_id;
            lcu.m_ulSteamIDUserChanged = hc->steam_id;
            lcu.m_ulSteamIDMakingChange = hc->steam_id;
            lcu.m_rgfChatMemberStateChange = 2; /* Left */
            push_callback_locked(CB_LOBBY_CHAT_UPDATE, &lcu, sizeof(lcu));
        }
        return;
    }
    if (mtype == MSG_LOBBY_SET_DATA && plen >= 12) {
        uint16_t kl = r_u16(p + 8);
        if (10u + kl + 2u > plen) return;
        char key[128] = {}, val[512] = {};
        size_t kc = kl < sizeof(key) - 1 ? kl : sizeof(key) - 1;
        memcpy(key, p + 10, kc);
        uint16_t vl = r_u16(p + 10 + kl);
        if (vl == 0xFFFFu) {
            set_lobby_kv_locked(key, NULL);
        } else if (12u + kl + vl <= plen) {
            size_t vc = vl < sizeof(val) - 1 ? vl : sizeof(val) - 1;
            memcpy(val, p + 12 + kl, vc);
            set_lobby_kv_locked(key, val);
        }
        SwLobbyDataUpdate_t ldu = { g_mp.lobby_id, g_mp.lobby_id, 1, {0} };
        push_callback_locked(CB_LOBBY_DATA_UPDATE, &ldu, sizeof(ldu));
        uint8_t upd[768];
        w_u64(upd, g_mp.lobby_id); w_u64(upd + 8, g_mp.lobby_id);
        size_t up = 16 + pack_str16_buf(upd + 16, sizeof(upd) - 16, key);
        if (vl == 0xFFFFu) { w_u16(upd + up, 0xFFFFu); up += 2; }
        else up += pack_str16_buf(upd + up, sizeof(upd) - up, val);
        hub_broadcast_locked(MSG_LOBBY_DATA_UPD, upd, (uint32_t)up, 0);
        return;
    }
    if (mtype == MSG_LOBBY_CHAT_SEND && plen >= 10) {
        uint16_t mlen = r_u16(p + 8);
        if (10u + mlen > plen) return;
        uint32_t cid = g_mp.next_local_chat_id++;
        store_chat_locked(cid, hc->steam_id, p + 10, mlen);
        SwLobbyChatMsg_t lcm;
        memset(&lcm, 0, sizeof(lcm));
        lcm.m_ulSteamIDLobby = g_mp.lobby_id;
        lcm.m_ulSteamIDUser = hc->steam_id;
        lcm.m_eChatEntryType = 1;
        lcm.m_iChatID = cid;
        push_callback_locked(CB_LOBBY_CHAT_MSG, &lcm, sizeof(lcm));

        uint8_t out[1100];
        w_u64(out + 0, g_mp.lobby_id);
        w_u64(out + 8, hc->steam_id);
        w_u32(out + 16, cid);
        w_u16(out + 20, mlen);
        if (mlen && mlen <= 1024) memcpy(out + 22, p + 10, mlen);
        hub_broadcast_locked(MSG_LOBBY_CHAT_MSG, out, 22u + mlen, 0);
        return;
    }
    if ((mtype == MSG_P2P_OPEN || mtype == MSG_P2P_ACCEPT ||
         mtype == MSG_P2P_CLOSE || mtype == MSG_P2P_DATA) && plen >= 16) {
        uint64_t dst_sid = r_u64(p);
        if (dst_sid == g_mp.local_steam_id) {
            handle_local_p2p_locked(mtype, hc->steam_id, p + 8, plen - 8);
        } else {
            uint8_t *fwd = (uint8_t *)malloc(plen);
            if (fwd) {
                w_u64(fwd, hc->steam_id);
                memcpy(fwd + 8, p + 8, plen - 8);
                for (int i = 0; i < MAX_HUB_CLIENTS; ++i) {
                    if (g_mp.hub_clients[i].fd >= 0 && g_mp.hub_clients[i].steam_id == dst_sid) {
                        send_frame_fd(g_mp.hub_clients[i].fd, mtype, fwd, plen);
                        break;
                    }
                }
                free(fwd);
            }
        }
    }
}

static void *lan_hub_thread_fn(void *arg) {
    (void)arg;
    int udp_fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (udp_fd >= 0) {
        int one = 1;
        setsockopt(udp_fd, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one));
    }
    uint64_t last_beacon = 0;

    while (!g_mp.hub_stop) {
        struct pollfd pfds[1 + MAX_HUB_CLIENTS];
        int map_idx[1 + MAX_HUB_CLIENTS];
        int nfds = 0;

        mp_lock();
        if (g_mp.hub_listen_fd >= 0) {
            pfds[nfds].fd = g_mp.hub_listen_fd;
            pfds[nfds].events = POLLIN;
            map_idx[nfds] = -1;
            nfds++;
        }
        for (int i = 0; i < MAX_HUB_CLIENTS; ++i) {
            if (g_mp.hub_clients[i].fd >= 0) {
                pfds[nfds].fd = g_mp.hub_clients[i].fd;
                pfds[nfds].events = POLLIN;
                map_idx[nfds] = i;
                nfds++;
            }
        }
        uint64_t now = now_usec();
        if (now - last_beacon >= 1000000ULL) {
            hub_send_udp_beacon_locked(udp_fd);
            last_beacon = now;
        }
        mp_unlock();

        if (nfds == 0) { usleep(50000); continue; }
        int pr = poll(pfds, (nfds_t)nfds, 100);
        if (pr <= 0) continue;

        for (int k = 0; k < nfds; ++k) {
            if (!(pfds[k].revents & (POLLIN | POLLERR | POLLHUP))) continue;
            if (map_idx[k] == -1) {
                int cfd = accept(pfds[k].fd, NULL, NULL);
                if (cfd >= 0) {
                    int one = 1;
                    setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
                    mp_lock();
                    int slot = -1;
                    for (int i = 0; i < MAX_HUB_CLIENTS; ++i) {
                        if (g_mp.hub_clients[i].fd < 0) { slot = i; break; }
                    }
                    if (slot >= 0) {
                        memset(&g_mp.hub_clients[slot], 0, sizeof(HubClient));
                        g_mp.hub_clients[slot].fd = cfd;
                    } else {
                        close(cfd);
                    }
                    mp_unlock();
                }
            } else {
                int ci = map_idx[k];
                uint8_t hdr[5];
                int fd = pfds[k].fd;
                int dead = 0;
                if (recv_exact_fd(fd, hdr, 5, &g_mp.hub_stop) != 0) {
                    dead = 1;
                } else {
                    uint32_t plen = r_u32(hdr);
                    uint8_t mtype = hdr[4];
                    if (plen > MAX_WIRE_FRAME) {
                        dead = 1;
                    } else {
                        uint8_t *payload = plen ? (uint8_t *)malloc(plen) : NULL;
                        if (plen && (!payload || recv_exact_fd(fd, payload, plen, &g_mp.hub_stop) != 0)) {
                            free(payload);
                            dead = 1;
                        } else {
                            mp_lock();
                            if (g_mp.hub_clients[ci].fd == fd) {
                                hub_handle_client_frame_locked(&g_mp.hub_clients[ci], mtype, payload, plen);
                            }
                            mp_unlock();
                            free(payload);
                        }
                    }
                }
                if (dead) {
                    close(fd);
                    mp_lock();
                    if (g_mp.hub_clients[ci].fd == fd) {
                        if (g_mp.hub_clients[ci].in_lobby) {
                            uint64_t sid = g_mp.hub_clients[ci].steam_id;
                            remove_lobby_member_locked(sid);
                            SwLobbyChatUpdate_t lcu = { g_mp.lobby_id, sid, sid, 4, 0 };
                            push_callback_locked(CB_LOBBY_CHAT_UPDATE, &lcu, sizeof(lcu));
                        }
                        g_mp.hub_clients[ci].fd = -1;
                        g_mp.hub_clients[ci].in_lobby = 0;
                    }
                    mp_unlock();
                }
            }
        }
    }

    if (udp_fd >= 0) close(udp_fd);
    return NULL;
}

static void start_lan_hub_locked(void) {
    if (g_mp.hub_running) return;
    for (int i = 0; i < MAX_HUB_CLIENTS; ++i) g_mp.hub_clients[i].fd = -1;

    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    if (lfd < 0) return;
    int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = INADDR_ANY;
    int port = g_mp.relay_port > 0 ? g_mp.relay_port : S1_STEAM_DEFAULT_PORT;
    sa.sin_port = htons((uint16_t)port);
    if (bind(lfd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        /* Fallback to ephemeral port if 27060 is busy */
        sa.sin_port = 0;
        if (bind(lfd, (struct sockaddr *)&sa, sizeof(sa)) != 0) { close(lfd); return; }
        socklen_t slen = sizeof(sa);
        if (getsockname(lfd, (struct sockaddr *)&sa, &slen) == 0) port = ntohs(sa.sin_port);
    }
    if (listen(lfd, 16) != 0) { close(lfd); return; }

    g_mp.hub_listen_fd = lfd;
    g_mp.hub_port = port;
    g_mp.hub_stop = 0;
    get_local_lan_ip(g_mp.local_lan_ip, sizeof(g_mp.local_lan_ip));
    if (pthread_create(&g_mp.hub_thread, NULL, lan_hub_thread_fn, NULL) == 0) {
        g_mp.hub_running = 1;
        MP_LOG("[LAN-Hub] Listening on %s:%d (UDP beacon port %d)",
               g_mp.local_lan_ip, g_mp.hub_port, S1_LAN_BEACON_PORT);
    } else {
        close(lfd);
        g_mp.hub_listen_fd = -1;
    }
}

static void stop_lan_hub(void) {
    pthread_t th = 0;
    int was_running = 0;
    mp_lock();
    if (g_mp.hub_running) {
        g_mp.hub_stop = 1;
        was_running = 1;
        th = g_mp.hub_thread;
        g_mp.hub_running = 0;
    }
    if (g_mp.hub_listen_fd >= 0) { close(g_mp.hub_listen_fd); g_mp.hub_listen_fd = -1; }
    for (int i = 0; i < MAX_HUB_CLIENTS; ++i) {
        if (g_mp.hub_clients[i].fd >= 0) { close(g_mp.hub_clients[i].fd); g_mp.hub_clients[i].fd = -1; }
    }
    mp_unlock();
    if (was_running) pthread_join(th, NULL);
}

/* ---- Outbound TCP Reader Thread (Relay Server OR Remote LAN Host) ---- */
static void handle_server_frame_locked(uint8_t mtype, const uint8_t *p, uint32_t plen) {
    if (mtype == MSG_LOBBY_CREATED && plen >= 12) {
        uint64_t lid = r_u64(p);
        uint32_t eres = r_u32(p + 8);
        g_mp.lobby_id = lid;
        g_mp.lobby_owner = g_mp.local_steam_id;
        g_mp.lobby_is_host = 1;
        SwLobbyCreated_t lc = { (int32_t)eres, 0, lid };
        if (g_mp.pending_create_call) {
            complete_apicall_locked(g_mp.pending_create_call, CB_LOBBY_CREATED, &lc, sizeof(lc));
            g_mp.pending_create_call = 0;
        }
        push_callback_locked(CB_LOBBY_CREATED, &lc, sizeof(lc));
        return;
    }
    if (mtype == MSG_LOBBY_ENTER && plen >= 24) {
        size_t pos = 0;
        uint64_t lid = r_u64(p + pos); pos += 8;
        uint32_t resp = r_u32(p + pos); pos += 4;
        uint64_t owner = r_u64(p + pos); pos += 8;
        uint16_t max_m = r_u16(p + pos); pos += 2;
        uint16_t mcnt = r_u16(p + pos); pos += 2;
        if (resp == 1) {
            g_mp.lobby_id = lid;
            g_mp.lobby_owner = owner;
            g_mp.lobby_max_members = max_m ? max_m : 4;
            g_mp.lobby_member_cnt = 0;
            g_mp.lobby_kv_cnt = 0;
            for (uint16_t i = 0; i < mcnt && pos + 10 <= plen; ++i) {
                uint64_t msid = r_u64(p + pos); pos += 8;
                uint16_t nl = r_u16(p + pos); pos += 2;
                char nm[64] = {};
                if (pos + nl <= plen) {
                    size_t c = nl < sizeof(nm) - 1 ? nl : sizeof(nm) - 1;
                    memcpy(nm, p + pos, c);
                    pos += nl;
                }
                add_lobby_member_locked(msid, nm);
            }
            if (pos + 2 <= plen) {
                uint16_t kvc = r_u16(p + pos); pos += 2;
                for (uint16_t i = 0; i < kvc && pos + 4 <= plen; ++i) {
                    uint16_t kl = r_u16(p + pos); pos += 2;
                    if (pos + kl + 2 > plen) break;
                    char key[128] = {}, val[512] = {};
                    memcpy(key, p + pos, kl < sizeof(key) - 1 ? kl : sizeof(key) - 1);
                    pos += kl;
                    uint16_t vl = r_u16(p + pos); pos += 2;
                    if (pos + vl > plen) break;
                    memcpy(val, p + pos, vl < sizeof(val) - 1 ? vl : sizeof(val) - 1);
                    pos += vl;
                    set_lobby_kv_locked(key, val);
                }
            }
        }
        SwLobbyEnter_t le;
        memset(&le, 0, sizeof(le));
        le.m_ulSteamIDLobby = lid;
        le.m_EChatRoomEnterResponse = resp;
        if (g_mp.pending_join_call) {
            complete_apicall_locked(g_mp.pending_join_call, CB_LOBBY_ENTER, &le, sizeof(le));
            g_mp.pending_join_call = 0;
        }
        push_callback_locked(CB_LOBBY_ENTER, &le, sizeof(le));
        if (resp == 1) {
            SwLobbyDataUpdate_t ldu = { lid, lid, 1, {0} };
            push_callback_locked(CB_LOBBY_DATA_UPDATE, &ldu, sizeof(ldu));
        }
        MP_LOG("LOBBY_ENTER lid=0x%llx resp=%u owner=0x%llx members=%d kv=%d",
               (unsigned long long)lid, resp, (unsigned long long)owner,
               g_mp.lobby_member_cnt, g_mp.lobby_kv_cnt);
        return;
    }
    if (mtype == MSG_LOBBY_LIST_RESP && plen >= 2) {
        size_t pos = 0;
        uint16_t cnt = r_u16(p + pos); pos += 2;
        g_mp.listed_cnt = 0;
        for (uint16_t i = 0; i < cnt && pos + 22 <= plen; ++i) {
            uint64_t lid = r_u64(p + pos); pos += 8;
            uint64_t oid = r_u64(p + pos); pos += 8;
            uint16_t mc  = r_u16(p + pos); pos += 2;
            uint16_t mm  = r_u16(p + pos); pos += 2;
            uint16_t nl  = r_u16(p + pos); pos += 2;
            char onm[64] = {};
            if (pos + nl <= plen) {
                memcpy(onm, p + pos, nl < sizeof(onm) - 1 ? nl : sizeof(onm) - 1);
                pos += nl;
            }
            if (pos + 2 <= plen) {
                uint16_t kvc = r_u16(p + pos); pos += 2;
                for (uint16_t k = 0; k < kvc && pos + 4 <= plen; ++k) {
                    uint16_t kl = r_u16(p + pos); pos += 2 + kl;
                    if (pos + 2 > plen) break;
                    uint16_t vl = r_u16(p + pos); pos += 2 + vl;
                }
            }
            if (g_mp.listed_cnt < MAX_LOBBY_LIST) {
                ListedLobby *ll = &g_mp.listed[g_mp.listed_cnt++];
                ll->lobby_id = lid;
                ll->owner_id = oid;
                ll->members = mc;
                ll->max_members = mm;
                snprintf(ll->owner_name, sizeof(ll->owner_name), "%s", onm);
                record_peer_locked(oid, onm);
            }
        }
        /* If auto-join was requested with lobby_id==0, pick first open lobby! */
        if (g_mp.auto_join_lobby_id == 0 && g_mp.listed_cnt > 0 && g_mp.auto_join_host[0]) {
            g_mp.auto_join_lobby_id = g_mp.listed[0].lobby_id;
        }
        SwLobbyMatchList_t ml = { (uint32_t)g_mp.listed_cnt };
        if (g_mp.pending_list_call) {
            complete_apicall_locked(g_mp.pending_list_call, CB_LOBBY_MATCH_LIST, &ml, sizeof(ml));
            g_mp.pending_list_call = 0;
        }
        return;
    }
    if (mtype == MSG_LOBBY_MEMBER_UPD && plen >= 30) {
        uint64_t lid = r_u64(p + 0);
        uint64_t chg = r_u64(p + 8);
        uint64_t mkr = r_u64(p + 16);
        uint32_t st  = r_u32(p + 24);
        uint16_t nl  = r_u16(p + 28);
        char nm[64] = {};
        if (30u + nl <= plen) memcpy(nm, p + 30, nl < sizeof(nm) - 1 ? nl : sizeof(nm) - 1);
        if (st == 1) add_lobby_member_locked(chg, nm);
        else remove_lobby_member_locked(chg);
        SwLobbyChatUpdate_t lcu = { lid, chg, mkr, st, 0 };
        push_callback_locked(CB_LOBBY_CHAT_UPDATE, &lcu, sizeof(lcu));
        return;
    }
    if (mtype == MSG_LOBBY_DATA_UPD && plen >= 20) {
        uint64_t lid = r_u64(p + 0);
        uint64_t mid = r_u64(p + 8);
        uint16_t kl  = r_u16(p + 16);
        if (18u + kl + 2u > plen) return;
        char key[128] = {}, val[512] = {};
        memcpy(key, p + 18, kl < sizeof(key) - 1 ? kl : sizeof(key) - 1);
        uint16_t vl = r_u16(p + 18 + kl);
        if (vl == 0xFFFFu) {
            set_lobby_kv_locked(key, NULL);
        } else if (20u + kl + vl <= plen) {
            memcpy(val, p + 20 + kl, vl < sizeof(val) - 1 ? vl : sizeof(val) - 1);
            set_lobby_kv_locked(key, val);
        }
        SwLobbyDataUpdate_t ldu = { lid, mid, 1, {0} };
        push_callback_locked(CB_LOBBY_DATA_UPDATE, &ldu, sizeof(ldu));
        return;
    }
    if (mtype == MSG_LOBBY_CHAT_MSG && plen >= 22) {
        uint64_t lid = r_u64(p + 0);
        uint64_t snd = r_u64(p + 8);
        uint32_t cid = r_u32(p + 16);
        uint16_t ml  = r_u16(p + 20);
        if (22u + ml > plen) return;
        store_chat_locked(cid, snd, p + 22, ml);
        SwLobbyChatMsg_t lcm;
        memset(&lcm, 0, sizeof(lcm));
        lcm.m_ulSteamIDLobby = lid;
        lcm.m_ulSteamIDUser = snd;
        lcm.m_eChatEntryType = 1;
        lcm.m_iChatID = cid;
        push_callback_locked(CB_LOBBY_CHAT_MSG, &lcm, sizeof(lcm));
        return;
    }
    if ((mtype == MSG_P2P_OPEN || mtype == MSG_P2P_ACCEPT ||
         mtype == MSG_P2P_CLOSE || mtype == MSG_P2P_DATA) && plen >= 16) {
        uint64_t src_sid = r_u64(p + 0);
        handle_local_p2p_locked(mtype, src_sid, p + 8, plen - 8);
    }
}

static void *net_reader_thread_fn(void *arg) {
    (void)arg;
    while (!g_mp.net_stop) {
        int fd = g_mp.net_fd;
        if (fd < 0) break;
        uint8_t hdr[5];
        if (recv_exact_fd(fd, hdr, 5, &g_mp.net_stop) != 0) break;
        uint32_t plen = r_u32(hdr);
        uint8_t mtype = hdr[4];
        if (plen > MAX_WIRE_FRAME) break;
        uint8_t *payload = plen ? (uint8_t *)malloc(plen) : NULL;
        if (plen && (!payload || recv_exact_fd(fd, payload, plen, &g_mp.net_stop) != 0)) {
            free(payload);
            break;
        }
        mp_lock();
        handle_server_frame_locked(mtype, payload, plen);
        mp_unlock();
        free(payload);
    }
    mp_lock();
    if (g_mp.net_fd >= 0) { close(g_mp.net_fd); g_mp.net_fd = -1; }
    mp_unlock();
    return NULL;
}

static int connect_outbound_locked(const char *host, int port) {
    if (g_mp.net_fd >= 0) return 0;
    int fd = tcp_connect_host(host, port, 3000);
    if (fd < 0) {
        MP_LOG("Failed to connect to %s:%d", host, port);
        return -1;
    }
    uint8_t hello[96];
    w_u64(hello, g_mp.local_steam_id);
    size_t hlen = 8 + pack_str16_buf(hello + 8, sizeof(hello) - 8, g_mp.player_name);
    if (send_frame_fd(fd, MSG_HELLO, hello, (uint32_t)hlen) != 0) {
        close(fd);
        return -1;
    }
    g_mp.net_fd = fd;
    g_mp.net_stop = 0;
    if (pthread_create(&g_mp.net_thread, NULL, net_reader_thread_fn, NULL) == 0) {
        g_mp.net_thread_running = 1;
        MP_LOG("Connected to multiplayer hub %s:%d as '%s' (0x%llx)",
               host, port, g_mp.player_name, (unsigned long long)g_mp.local_steam_id);
        return 0;
    }
    close(fd);
    g_mp.net_fd = -1;
    return -1;
}

static void disconnect_outbound(void) {
    pthread_t th = 0;
    int was_running = 0;
    mp_lock();
    if (g_mp.net_thread_running) {
        g_mp.net_stop = 1;
        was_running = 1;
        th = g_mp.net_thread;
        g_mp.net_thread_running = 0;
    }
    if (g_mp.net_fd >= 0) { shutdown(g_mp.net_fd, SHUT_RDWR); close(g_mp.net_fd); g_mp.net_fd = -1; }
    mp_unlock();
    if (was_running) pthread_join(th, NULL);
}

/* ---- Public configuration API ---- */
void s1_steam_configure(
    int mode,
    const char *player_name,
    const char *relay_host,
    int relay_port,
    const char *auto_join_host,
    int auto_join_port,
    uint64_t auto_join_lobby_id) {
    mp_lock();
    g_mp.mode = mode;
    if (player_name && player_name[0]) {
        snprintf(g_mp.player_name, sizeof(g_mp.player_name), "%s", player_name);
    } else {
        snprintf(g_mp.player_name, sizeof(g_mp.player_name), "Player");
    }
    if (relay_host && relay_host[0]) {
        snprintf(g_mp.relay_host, sizeof(g_mp.relay_host), "%s", relay_host);
    } else {
        g_mp.relay_host[0] = 0;
    }
    g_mp.relay_port = (relay_port > 0) ? relay_port : S1_STEAM_DEFAULT_PORT;
    if (auto_join_host && auto_join_host[0]) {
        snprintf(g_mp.auto_join_host, sizeof(g_mp.auto_join_host), "%s", auto_join_host);
    } else {
        g_mp.auto_join_host[0] = 0;
    }
    g_mp.auto_join_port = (auto_join_port > 0) ? auto_join_port : S1_STEAM_DEFAULT_PORT;
    g_mp.auto_join_lobby_id = auto_join_lobby_id;
    g_mp.local_steam_id = make_steam_id(g_mp.player_name);
    g_mp.auto_join_fired = 0;
    g_mp.run_frame_count = 0;
    MP_LOG("Configured MP: mode=%d name='%s' sid=0x%llx relay=%s:%d autojoin=%s:%d/0x%llx",
           g_mp.mode, g_mp.player_name, (unsigned long long)g_mp.local_steam_id,
           g_mp.relay_host, g_mp.relay_port, g_mp.auto_join_host, g_mp.auto_join_port,
           (unsigned long long)g_mp.auto_join_lobby_id);
    mp_unlock();
}

void s1_steam_shutdown_net(void) {
    stop_lan_hub();
    disconnect_outbound();
    mp_lock();
    while (g_mp.recv_count > 0) {
        free(g_mp.recv_q[g_mp.recv_head].data);
        g_mp.recv_head = (g_mp.recv_head + 1) % MAX_RECV_QUEUE;
        g_mp.recv_count--;
    }
    g_mp.initialized = 0;
    g_mp.lobby_id = 0;
    g_mp.lobby_member_cnt = 0;
    g_mp.lobby_kv_cnt = 0;
    g_mp.cb_head = g_mp.cb_tail = g_mp.cb_count = 0;
    memset(g_mp.conns, 0, sizeof(g_mp.conns));
    memset(g_mp.listen_socks, 0, sizeof(g_mp.listen_socks));
    memset(g_mp.msg_slot_used, 0, sizeof(g_mp.msg_slot_used));
    mp_unlock();
}

void s1_steam_get_status(char *buf, size_t cap) {
    if (!buf || cap == 0) return;
    mp_lock();
    if (g_mp.mode == S1_MP_MODE_OFFLINE) {
        snprintf(buf, cap, "Offline");
    } else if (g_mp.hub_running && g_mp.lobby_id) {
        snprintf(buf, cap, "LAN Host %s:%d (%d/%d)", g_mp.local_lan_ip, g_mp.hub_port,
                 g_mp.lobby_member_cnt, g_mp.lobby_max_members);
    } else if (g_mp.mode == S1_MP_MODE_RELAY && g_mp.relay_host[0]) {
        snprintf(buf, cap, "Relay %s:%d (%s)", g_mp.relay_host, g_mp.relay_port,
                 g_mp.net_fd >= 0 ? "connected" : "idle");
    } else {
        get_local_lan_ip(g_mp.local_lan_ip, sizeof(g_mp.local_lan_ip));
        snprintf(buf, cap, "LAN Ready (%s)", g_mp.local_lan_ip);
    }
    mp_unlock();
}

/* ---- Guest memory helpers ---- */
static void ensure_slab_locked(SeCpu *c) {
    if (g_mp.slab_va) return;
    S1Runtime *rt = (S1Runtime *)se_platform_context64(c);
    if (!rt) return;
    g_mp.slab_va = s1_guest_alloc(rt, SLAB_TOTAL_SIZE, 1);
    g_mp.slab_ptr = (uint8_t *)(uintptr_t)g_mp.slab_va;
    if (g_mp.slab_ptr) memset(g_mp.slab_ptr, 0, SLAB_TOTAL_SIZE);
    s1_runtime_sync_cpu(rt, c);
}

static uint64_t alloc_guest_str_locked(SeCpu *c, const char *s) {
    ensure_slab_locked(c);
    if (!g_mp.slab_ptr) return 0;
    uint32_t slot = g_mp.str_ring_next++ % SLAB_STR_SLOTS;
    size_t off = SLAB_STR_RING_OFF + (size_t)slot * SLAB_STR_STRIDE;
    snprintf((char *)(g_mp.slab_ptr + off), SLAB_STR_STRIDE, "%s", s ? s : "");
    return g_mp.slab_va + off;
}

static void read_guest_cstr_mp(SeCpu *c, uint64_t addr, char *out, size_t cap) {
    out[0] = 0;
    if (!addr || cap == 0) return;
    for (size_t i = 0; i + 1 < cap; ++i) {
        uint8_t ch = (uint8_t)se_load(c, addr + i, 1);
        if (c->error) { c->error = 0; break; }
        out[i] = (char)ch;
        if (!ch) return;
    }
    out[cap - 1] = 0;
}

static void read_guest_bytes_mp(SeCpu *c, uint64_t addr, uint8_t *dst, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        dst[i] = (uint8_t)se_load(c, addr + i, 1);
        if (c->error) { c->error = 0; break; }
    }
}

static void write_guest_bytes_mp(SeCpu *c, uint64_t addr, const void *src, size_t n) {
    const uint8_t *p = (const uint8_t *)src;
    for (size_t i = 0; i < n; ++i) {
        se_store(c, addr + i, p[i], 1);
        if (c->error) { c->error = 0; break; }
    }
}

/* ---- SteamAPI Symbol Registry & Dispatcher ---- */
enum SteamFnId {
    SFN_ZERO = 0,
    SFN_ONE,
    SFN_RESTART_IF_NECESSARY,
    SFN_INIT,
    SFN_INTERNAL_INIT,
    SFN_IS_RUNNING,
    SFN_SHUTDOWN,
    SFN_RUN_CALLBACKS,
    SFN_GET_HSTEAM_USER,
    SFN_GET_HSTEAM_PIPE,
    SFN_FIND_OR_CREATE_IFACE,
    SFN_CREATE_IFACE,
    SFN_CONTEXT_INIT,
    SFN_MD_INIT,
    SFN_MD_RUN_FRAME,
    SFN_MD_GET_NEXT_CB,
    SFN_MD_FREE_LAST_CB,
    SFN_MD_GET_APICALL_RESULT,
    SFN_USER_GET_STEAM_ID,
    SFN_USER_BLOGGED_ON,
    SFN_FRIENDS_GET_PERSONA_NAME,
    SFN_FRIENDS_GET_FRIEND_NAME,
    SFN_FRIENDS_GET_FRIEND_COUNT,
    SFN_FRIENDS_GET_FRIEND_BY_IDX,
    SFN_FRIENDS_GET_FRIEND_STATE,
    SFN_FRIENDS_ACTIVATE_INVITE,
    SFN_UTILS_GET_APP_ID,
    SFN_UTILS_IS_APICALL_DONE,
    SFN_UTILS_GET_APICALL_RESULT,
    SFN_UTILS_GET_SECS_ACTIVE,
    SFN_UTILS_GET_SERVER_TIME,
    SFN_UTILS_GET_UI_LANG,
    SFN_APPS_GET_GAME_LANG,
    SFN_APPS_GET_LAUNCH_CMDLINE,
    SFN_MM_CREATE_LOBBY,
    SFN_MM_JOIN_LOBBY,
    SFN_MM_LEAVE_LOBBY,
    SFN_MM_REQ_LOBBY_LIST,
    SFN_MM_GET_LOBBY_BY_IDX,
    SFN_MM_SET_LOBBY_DATA,
    SFN_MM_GET_LOBBY_DATA,
    SFN_MM_DEL_LOBBY_DATA,
    SFN_MM_GET_LOBBY_DATA_CNT,
    SFN_MM_GET_LOBBY_DATA_BY_IDX,
    SFN_MM_REQ_LOBBY_DATA,
    SFN_MM_GET_LOBBY_OWNER,
    SFN_MM_SET_LOBBY_OWNER,
    SFN_MM_GET_NUM_MEMBERS,
    SFN_MM_GET_MEMBER_BY_IDX,
    SFN_MM_GET_MEMBER_LIMIT,
    SFN_MM_SET_MEMBER_LIMIT,
    SFN_MM_SET_LOBBY_JOINABLE,
    SFN_MM_SET_LOBBY_TYPE,
    SFN_MM_SEND_CHAT_MSG,
    SFN_MM_GET_CHAT_ENTRY,
    SFN_MM_INVITE_USER,
    SFN_NS_CREATE_LISTEN_P2P,
    SFN_NS_CLOSE_LISTEN,
    SFN_NS_CONNECT_P2P,
    SFN_NS_ACCEPT_CONN,
    SFN_NS_CLOSE_CONN,
    SFN_NS_CREATE_POLL_GROUP,
    SFN_NS_DESTROY_POLL_GROUP,
    SFN_NS_SET_CONN_POLL_GROUP,
    SFN_NS_SEND_MSG,
    SFN_NS_FLUSH_CONN,
    SFN_NS_RECV_ON_CONN,
    SFN_NS_RECV_ON_POLL_GROUP,
    SFN_NS_GET_CONN_INFO,
    SFN_NS_GET_CONN_RT_STATUS,
    SFN_NS_SET_CONN_USERDATA,
    SFN_NS_GET_CONN_USERDATA,
    SFN_NS_MSG_RELEASE,
    SFN_NU_INIT_RELAY,
    SFN_NU_GET_RELAY_STATUS,
    SFN_NU_GET_LOCAL_TS,
    SFN_NU_ALLOC_MSG,
    SFN_ID_CLEAR,
    SFN_ID_SET_STEAMID,
    SFN_ID_GET_STEAMID,
    SFN_ID_IS_INVALID,
    SFN_ID_IS_EQUAL,
    SFN_ID_TO_STRING,
    SFN_IP_CLEAR,
    SFN_IP_SET_IPV4,
    SFN_IP_GET_IPV4,
    SFN_MAX
};

typedef struct {
    const char *name;
    int         fn_id;
} SteamSymMap;

static const SteamSymMap g_sym_map[] = {
    {"SteamAPI_RestartAppIfNecessary", SFN_RESTART_IF_NECESSARY},
    {"SteamAPI_Init", SFN_INIT},
    {"SteamInternal_SteamAPI_Init", SFN_INTERNAL_INIT},
    {"SteamAPI_IsSteamRunning", SFN_IS_RUNNING},
    {"SteamAPI_Shutdown", SFN_SHUTDOWN},
    {"SteamAPI_RunCallbacks", SFN_RUN_CALLBACKS},
    {"SteamAPI_GetHSteamUser", SFN_GET_HSTEAM_USER},
    {"SteamAPI_GetHSteamPipe", SFN_GET_HSTEAM_PIPE},
    {"GetHSteamUser", SFN_GET_HSTEAM_USER},
    {"GetHSteamPipe", SFN_GET_HSTEAM_PIPE},
    {"SteamInternal_FindOrCreateUserInterface", SFN_FIND_OR_CREATE_IFACE},
    {"SteamInternal_CreateInterface", SFN_CREATE_IFACE},
    {"SteamInternal_ContextInit", SFN_CONTEXT_INIT},
    {"SteamAPI_ManualDispatch_Init", SFN_MD_INIT},
    {"SteamAPI_ManualDispatch_RunFrame", SFN_MD_RUN_FRAME},
    {"SteamAPI_ManualDispatch_GetNextCallback", SFN_MD_GET_NEXT_CB},
    {"SteamAPI_ManualDispatch_FreeLastCallback", SFN_MD_FREE_LAST_CB},
    {"SteamAPI_ManualDispatch_GetAPICallResult", SFN_MD_GET_APICALL_RESULT},
    /* ISteamUser */
    {"SteamAPI_ISteamUser_GetSteamID", SFN_USER_GET_STEAM_ID},
    {"SteamAPI_ISteamUser_BLoggedOn", SFN_USER_BLOGGED_ON},
    {"SteamAPI_ISteamUser_GetHSteamUser", SFN_GET_HSTEAM_USER},
    /* ISteamFriends */
    {"SteamAPI_ISteamFriends_GetPersonaName", SFN_FRIENDS_GET_PERSONA_NAME},
    {"SteamAPI_ISteamFriends_GetFriendPersonaName", SFN_FRIENDS_GET_FRIEND_NAME},
    {"SteamAPI_ISteamFriends_GetFriendCount", SFN_FRIENDS_GET_FRIEND_COUNT},
    {"SteamAPI_ISteamFriends_GetFriendByIndex", SFN_FRIENDS_GET_FRIEND_BY_IDX},
    {"SteamAPI_ISteamFriends_GetFriendPersonaState", SFN_FRIENDS_GET_FRIEND_STATE},
    {"SteamAPI_ISteamFriends_ActivateGameOverlayInviteDialog", SFN_FRIENDS_ACTIVATE_INVITE},
    {"SteamAPI_ISteamFriends_ActivateGameOverlayInviteDialogConnectString", SFN_FRIENDS_ACTIVATE_INVITE},
    {"SteamAPI_ISteamFriends_SetRichPresence", SFN_ONE},
    /* ISteamUtils */
    {"SteamAPI_ISteamUtils_GetAppID", SFN_UTILS_GET_APP_ID},
    {"SteamAPI_ISteamUtils_IsAPICallCompleted", SFN_UTILS_IS_APICALL_DONE},
    {"SteamAPI_ISteamUtils_GetAPICallResult", SFN_UTILS_GET_APICALL_RESULT},
    {"SteamAPI_ISteamUtils_GetSecondsSinceAppActive", SFN_UTILS_GET_SECS_ACTIVE},
    {"SteamAPI_ISteamUtils_GetServerRealTime", SFN_UTILS_GET_SERVER_TIME},
    {"SteamAPI_ISteamUtils_GetSteamUILanguage", SFN_UTILS_GET_UI_LANG},
    {"SteamAPI_ISteamUtils_IsOverlayEnabled", SFN_ZERO},
    /* ISteamApps */
    {"SteamAPI_ISteamApps_BIsSubscribed", SFN_ONE},
    {"SteamAPI_ISteamApps_BIsSubscribedApp", SFN_ONE},
    {"SteamAPI_ISteamApps_BIsAppInstalled", SFN_ONE},
    {"SteamAPI_ISteamApps_GetCurrentGameLanguage", SFN_APPS_GET_GAME_LANG},
    {"SteamAPI_ISteamApps_GetLaunchCommandLine", SFN_APPS_GET_LAUNCH_CMDLINE},
    /* ISteamMatchmaking */
    {"SteamAPI_ISteamMatchmaking_CreateLobby", SFN_MM_CREATE_LOBBY},
    {"SteamAPI_ISteamMatchmaking_JoinLobby", SFN_MM_JOIN_LOBBY},
    {"SteamAPI_ISteamMatchmaking_LeaveLobby", SFN_MM_LEAVE_LOBBY},
    {"SteamAPI_ISteamMatchmaking_RequestLobbyList", SFN_MM_REQ_LOBBY_LIST},
    {"SteamAPI_ISteamMatchmaking_GetLobbyByIndex", SFN_MM_GET_LOBBY_BY_IDX},
    {"SteamAPI_ISteamMatchmaking_SetLobbyData", SFN_MM_SET_LOBBY_DATA},
    {"SteamAPI_ISteamMatchmaking_GetLobbyData", SFN_MM_GET_LOBBY_DATA},
    {"SteamAPI_ISteamMatchmaking_DeleteLobbyData", SFN_MM_DEL_LOBBY_DATA},
    {"SteamAPI_ISteamMatchmaking_GetLobbyDataCount", SFN_MM_GET_LOBBY_DATA_CNT},
    {"SteamAPI_ISteamMatchmaking_GetLobbyDataByIndex", SFN_MM_GET_LOBBY_DATA_BY_IDX},
    {"SteamAPI_ISteamMatchmaking_RequestLobbyData", SFN_MM_REQ_LOBBY_DATA},
    {"SteamAPI_ISteamMatchmaking_GetLobbyOwner", SFN_MM_GET_LOBBY_OWNER},
    {"SteamAPI_ISteamMatchmaking_SetLobbyOwner", SFN_MM_SET_LOBBY_OWNER},
    {"SteamAPI_ISteamMatchmaking_GetNumLobbyMembers", SFN_MM_GET_NUM_MEMBERS},
    {"SteamAPI_ISteamMatchmaking_GetLobbyMemberByIndex", SFN_MM_GET_MEMBER_BY_IDX},
    {"SteamAPI_ISteamMatchmaking_GetLobbyMemberLimit", SFN_MM_GET_MEMBER_LIMIT},
    {"SteamAPI_ISteamMatchmaking_SetLobbyMemberLimit", SFN_MM_SET_MEMBER_LIMIT},
    {"SteamAPI_ISteamMatchmaking_SetLobbyJoinable", SFN_MM_SET_LOBBY_JOINABLE},
    {"SteamAPI_ISteamMatchmaking_SetLobbyType", SFN_MM_SET_LOBBY_TYPE},
    {"SteamAPI_ISteamMatchmaking_SendLobbyChatMsg", SFN_MM_SEND_CHAT_MSG},
    {"SteamAPI_ISteamMatchmaking_GetLobbyChatEntry", SFN_MM_GET_CHAT_ENTRY},
    {"SteamAPI_ISteamMatchmaking_InviteUserToLobby", SFN_MM_INVITE_USER},
    /* ISteamNetworkingSockets */
    {"SteamAPI_ISteamNetworkingSockets_CreateListenSocketP2P", SFN_NS_CREATE_LISTEN_P2P},
    {"SteamAPI_ISteamNetworkingSockets_CloseListenSocket", SFN_NS_CLOSE_LISTEN},
    {"SteamAPI_ISteamNetworkingSockets_ConnectP2P", SFN_NS_CONNECT_P2P},
    {"SteamAPI_ISteamNetworkingSockets_AcceptConnection", SFN_NS_ACCEPT_CONN},
    {"SteamAPI_ISteamNetworkingSockets_CloseConnection", SFN_NS_CLOSE_CONN},
    {"SteamAPI_ISteamNetworkingSockets_CreatePollGroup", SFN_NS_CREATE_POLL_GROUP},
    {"SteamAPI_ISteamNetworkingSockets_DestroyPollGroup", SFN_NS_DESTROY_POLL_GROUP},
    {"SteamAPI_ISteamNetworkingSockets_SetConnectionPollGroup", SFN_NS_SET_CONN_POLL_GROUP},
    {"SteamAPI_ISteamNetworkingSockets_SendMessageToConnection", SFN_NS_SEND_MSG},
    {"SteamAPI_ISteamNetworkingSockets_FlushMessagesOnConnection", SFN_NS_FLUSH_CONN},
    {"SteamAPI_ISteamNetworkingSockets_ReceiveMessagesOnConnection", SFN_NS_RECV_ON_CONN},
    {"SteamAPI_ISteamNetworkingSockets_ReceiveMessagesOnPollGroup", SFN_NS_RECV_ON_POLL_GROUP},
    {"SteamAPI_ISteamNetworkingSockets_GetConnectionInfo", SFN_NS_GET_CONN_INFO},
    {"SteamAPI_ISteamNetworkingSockets_GetConnectionRealTimeStatus", SFN_NS_GET_CONN_RT_STATUS},
    {"SteamAPI_ISteamNetworkingSockets_SetConnectionUserData", SFN_NS_SET_CONN_USERDATA},
    {"SteamAPI_ISteamNetworkingSockets_GetConnectionUserData", SFN_NS_GET_CONN_USERDATA},
    {"SteamAPI_SteamNetworkingMessage_t_Release", SFN_NS_MSG_RELEASE},
    /* ISteamNetworkingUtils */
    {"SteamAPI_ISteamNetworkingUtils_InitRelayNetworkAccess", SFN_NU_INIT_RELAY},
    {"SteamAPI_ISteamNetworkingUtils_GetRelayNetworkStatus", SFN_NU_GET_RELAY_STATUS},
    {"SteamAPI_ISteamNetworkingUtils_GetLocalTimestamp", SFN_NU_GET_LOCAL_TS},
    {"SteamAPI_ISteamNetworkingUtils_AllocateMessage", SFN_NU_ALLOC_MSG},
    {"SteamAPI_ISteamNetworkingUtils_SetConfigValue", SFN_ONE},
    /* SteamNetworkingIdentity & IPAddr */
    {"SteamAPI_SteamNetworkingIdentity_Clear", SFN_ID_CLEAR},
    {"SteamAPI_SteamNetworkingIdentity_SetSteamID", SFN_ID_SET_STEAMID},
    {"SteamAPI_SteamNetworkingIdentity_SetSteamID64", SFN_ID_SET_STEAMID},
    {"SteamAPI_SteamNetworkingIdentity_GetSteamID", SFN_ID_GET_STEAMID},
    {"SteamAPI_SteamNetworkingIdentity_GetSteamID64", SFN_ID_GET_STEAMID},
    {"SteamAPI_SteamNetworkingIdentity_IsInvalid", SFN_ID_IS_INVALID},
    {"SteamAPI_SteamNetworkingIdentity_IsEqualTo", SFN_ID_IS_EQUAL},
    {"SteamAPI_SteamNetworkingIdentity_ToString", SFN_ID_TO_STRING},
    {"SteamAPI_ISteamNetworkingUtils_SteamNetworkingIdentity_ToString", SFN_ID_TO_STRING},
    {"SteamAPI_SteamNetworkingIPAddr_Clear", SFN_IP_CLEAR},
    {"SteamAPI_SteamNetworkingIPAddr_SetIPv4", SFN_IP_SET_IPV4},
    {"SteamAPI_SteamNetworkingIPAddr_GetIPv4", SFN_IP_GET_IPV4},
    {NULL, 0}
};

uint64_t s1_steam_resolve_proc(const char *name) {
    if (!name) return 0;
    for (size_t i = 0; g_sym_map[i].name; ++i) {
        if (strcmp(g_sym_map[i].name, name) == 0) {
            return S1_STEAM_THUNK_BASE + (uint64_t)g_sym_map[i].fn_id * 16ULL;
        }
    }
    if (strncmp(name, "SteamAPI_", 9) == 0 || strncmp(name, "SteamInternal_", 14) == 0) {
        return S1_STEAM_THUNK_BASE + (uint64_t)SFN_ZERO * 16ULL;
    }
    return 0;
}

static uint64_t get_stack_arg(SeCpu *c, int index_from_0) {
    /* Win64: arg0..3 in rcx/rdx/r8/r9; arg4 at [rsp+40], arg5 at [rsp+48], ... */
    uint64_t v = se_load(c, c->r[4] + 8ULL + (uint64_t)index_from_0 * 8ULL, 8);
    if (c->error) { c->error = 0; return 0; }
    return v;
}

static uint64_t pop_recv_messages_locked(SeCpu *c, uint32_t filter_conn, uint32_t filter_pg,
                                         uint64_t pp_out, int32_t max_msgs) {
    if (max_msgs <= 0 || !pp_out || g_mp.recv_count == 0) return 0;
    ensure_slab_locked(c);
    if (!g_mp.slab_ptr) return 0;

    int32_t out_cnt = 0;
    int scanned = 0;
    int total = g_mp.recv_count;
    while (scanned < total && out_cnt < max_msgs) {
        QueuedNetMsg m = g_mp.recv_q[g_mp.recv_head];
        g_mp.recv_head = (g_mp.recv_head + 1) % MAX_RECV_QUEUE;
        g_mp.recv_count--;
        scanned++;

        int match = 0;
        if (filter_conn) {
            match = (m.conn_handle == filter_conn);
        } else if (filter_pg) {
            NetConn *nc = find_conn_by_handle_locked(m.conn_handle);
            match = (nc && nc->poll_group == filter_pg);
        }
        if (!match) {
            /* Put back at tail */
            g_mp.recv_q[g_mp.recv_tail] = m;
            g_mp.recv_tail = (g_mp.recv_tail + 1) % MAX_RECV_QUEUE;
            g_mp.recv_count++;
            continue;
        }

        /* Allocate a guest slab message slot */
        int slot = -1;
        for (uint32_t s = 0; s < SLAB_MSG_SLOTS; ++s) {
            if (!g_mp.msg_slot_used[s]) { slot = (int)s; break; }
        }
        if (slot < 0) {
            /* Slab full; re-queue */
            g_mp.recv_q[g_mp.recv_tail] = m;
            g_mp.recv_tail = (g_mp.recv_tail + 1) % MAX_RECV_QUEUE;
            g_mp.recv_count++;
            break;
        }

        g_mp.msg_slot_used[slot] = 1;
        size_t slot_off = SLAB_MSG_POOL_OFF + (size_t)slot * SLAB_MSG_SLOT_SZ;
        uint64_t msg_va = g_mp.slab_va + slot_off;
        uint64_t data_va = msg_va + SLAB_MSG_DATA_OFF;
        SwNetworkingMessage_t *swm = (SwNetworkingMessage_t *)(g_mp.slab_ptr + slot_off);
        memset(swm, 0, sizeof(*swm));
        swm->m_pData = data_va;
        swm->m_cbSize = (int32_t)m.len;
        swm->m_conn = m.conn_handle;
        swm->m_identityPeer.m_eType = 16;
        swm->m_identityPeer.m_cbSize = 8;
        w_u64(swm->m_identityPeer.m_raw, m.peer_steam_id);
        NetConn *nc = find_conn_by_handle_locked(m.conn_handle);
        swm->m_nConnUserData = nc ? nc->user_data : 0;
        swm->m_usecTimeReceived = (int64_t)m.usec_recv;
        swm->m_nMessageNumber = m.msg_num;
        swm->m_pfnRelease = S1_STEAM_THUNK_BASE + (uint64_t)SFN_NS_MSG_RELEASE * 16ULL;
        swm->m_nFlags = m.flags;
        memcpy(g_mp.slab_ptr + slot_off + SLAB_MSG_DATA_OFF, m.data, m.len);
        free(m.data);

        se_store(c, pp_out + (uint64_t)out_cnt * 8ULL, msg_va, 8);
        if (c->error) c->error = 0;
        out_cnt++;
    }
    return (uint64_t)out_cnt;
}

int s1_steam_dispatch(SeCpu *c, uint64_t target) {
    if (target < S1_STEAM_THUNK_BASE || target >= S1_STEAM_THUNK_BASE + (uint64_t)SFN_MAX * 16ULL + 0x2000ULL) {
        return -999;
    }

    uint64_t off = target - S1_STEAM_THUNK_BASE;
    int fn_id = ((off & 15ULL) == 0 && (off / 16ULL) < (uint64_t)SFN_MAX) ? (int)(off / 16ULL) : SFN_ZERO;

    uint64_t a0 = c->r[1]; /* RCX */
    uint64_t a1 = c->r[2]; /* RDX */
    uint64_t a2 = c->r[8]; /* R8  */
    uint64_t a3 = c->r[9]; /* R9  */
    uint64_t ret = 0;

    mp_lock();

    switch (fn_id) {
    case SFN_ZERO:
    case SFN_RESTART_IF_NECESSARY:
        ret = 0;
        break;
    case SFN_ONE:
        ret = 1;
        break;
    case SFN_INIT:
    case SFN_INTERNAL_INIT: {
        if (g_mp.mode == S1_MP_MODE_OFFLINE) {
            ret = (fn_id == SFN_INTERNAL_INIT) ? 1 : 0;
            break;
        }
        if (!g_mp.local_steam_id) g_mp.local_steam_id = make_steam_id(g_mp.player_name);
        g_mp.initialized = 1;
        g_mp.init_usec = now_usec();
        ensure_slab_locked(c);

        /* Connect outbound if Relay mode or Auto-Join target specified */
        if (g_mp.mode == S1_MP_MODE_RELAY && g_mp.relay_host[0]) {
            connect_outbound_locked(g_mp.relay_host, g_mp.relay_port);
            if (g_mp.net_fd >= 0 && g_mp.auto_join_lobby_id == 0 && g_mp.auto_join_host[0]) {
                send_frame_fd(g_mp.net_fd, MSG_LOBBY_LIST_REQ, NULL, 0);
            }
        } else if (g_mp.mode == S1_MP_MODE_LAN && g_mp.auto_join_host[0]) {
            if (connect_outbound_locked(g_mp.auto_join_host, g_mp.auto_join_port) == 0) {
                send_frame_fd(g_mp.net_fd, MSG_LOBBY_LIST_REQ, NULL, 0);
            }
        }
        MP_LOG("SteamAPI_Init OK (mode=%d, name='%s', steam_id=0x%llx)",
               g_mp.mode, g_mp.player_name, (unsigned long long)g_mp.local_steam_id);
        /* SteamInternal_SteamAPI_Init returns 0 (k_ESteamAPIInitResult_OK); SteamAPI_Init returns 1 (true) */
        ret = (fn_id == SFN_INTERNAL_INIT) ? 0 : 1;
        break;
    }
    case SFN_IS_RUNNING:
        ret = (g_mp.mode != S1_MP_MODE_OFFLINE) ? 1 : 0;
        break;
    case SFN_SHUTDOWN:
        mp_unlock();
        s1_steam_shutdown_net();
        mp_lock();
        ret = 0;
        break;
    case SFN_GET_HSTEAM_USER:
    case SFN_GET_HSTEAM_PIPE:
        ret = (g_mp.mode != S1_MP_MODE_OFFLINE) ? 1 : 0;
        break;
    case SFN_FIND_OR_CREATE_IFACE:
    case SFN_CREATE_IFACE: {
        char ver[128] = {};
        uint64_t str_ptr = (fn_id == SFN_FIND_OR_CREATE_IFACE) ? a1 : a0;
        read_guest_cstr_mp(c, str_ptr, ver, sizeof(ver));
        /* Distinct non-zero interface handle per Steam interface name */
        uint32_t h = (uint32_t)(make_steam_id(ver) & 0xFFFFu);
        ret = UINT64_C(0x57ea1000) + (uint64_t)(h & 0x7FF0u);
        break;
    }
    case SFN_CONTEXT_INIT: {
        /* SteamInternal_ContextInit(void *pContextInitData): struct { fn, counter, ctx } */
        ensure_slab_locked(c);
        ret = g_mp.slab_va ? (g_mp.slab_va + SLAB_MISC_OFF) : UINT64_C(0x57ea2000);
        break;
    }
    case SFN_MD_INIT:
    case SFN_MD_FREE_LAST_CB:
        ret = 0;
        break;
    case SFN_MD_RUN_FRAME:
    case SFN_RUN_CALLBACKS: {
        g_mp.run_frame_count++;
        /* Fire GameLobbyJoinRequested_t once Unity & Lobby.cs are ready (~40 frames) */
        if (!g_mp.auto_join_fired && g_mp.run_frame_count >= 40 && g_mp.auto_join_lobby_id != 0) {
            g_mp.auto_join_fired = 1;
            SwGameLobbyJoinRequested_t req;
            req.m_steamIDLobby = g_mp.auto_join_lobby_id;
            req.m_steamIDFriend = (g_mp.listed_cnt > 0) ? g_mp.listed[0].owner_id : g_mp.local_steam_id;
            push_callback_locked(CB_GAME_LOBBY_JOIN_REQUESTED, &req, sizeof(req));
            MP_LOG("Triggered auto-join GameLobbyJoinRequested_t for lobby 0x%llx",
                   (unsigned long long)g_mp.auto_join_lobby_id);
        }
        ret = 0;
        break;
    }
    case SFN_MD_GET_NEXT_CB: {
        /* bool SteamAPI_ManualDispatch_GetNextCallback(HSteamPipe, CallbackMsg_t *pOut) */
        if (g_mp.cb_count == 0 || !a1) {
            ret = 0;
            break;
        }
        ensure_slab_locked(c);
        if (!g_mp.slab_ptr) { ret = 0; break; }
        QueuedCallback q = g_mp.cb_q[g_mp.cb_head];
        g_mp.cb_head = (g_mp.cb_head + 1) % MAX_CALLBACKS;
        g_mp.cb_count--;

        uint32_t n = q.param_len < SLAB_CB_PARAM_CAP ? q.param_len : SLAB_CB_PARAM_CAP;
        if (n) memcpy(g_mp.slab_ptr + SLAB_CB_PARAM_OFF, q.param, n);

        SwCallbackMsg_t msg;
        memset(&msg, 0, sizeof(msg));
        msg.m_hSteamUser = 1;
        msg.m_iCallback = q.cb_id;
        msg.m_pubParam = g_mp.slab_va + SLAB_CB_PARAM_OFF;
        msg.m_cubParam = (int32_t)n;
        write_guest_bytes_mp(c, a1, &msg, sizeof(msg));
        ret = 1;
        break;
    }
    case SFN_MD_GET_APICALL_RESULT:
    case SFN_UTILS_GET_APICALL_RESULT: {
        /* (pipe/self, hCall, pCallback, cubCallback, iCallbackExpected, pbFailed) */
        uint64_t hcall = a1;
        uint64_t pbuf  = a2;
        int32_t  cub   = (int32_t)a3;
        /* arg4 = iCallbackExpected, arg5 = pbFailed */
        uint64_t pb_failed = get_stack_arg(c, 5);
        AsyncCallSlot *slot = &g_mp.calls[hcall % MAX_APICALLS];
        if (hcall && slot->call_id == hcall && slot->ready) {
            uint32_t n = slot->param_len;
            if (cub >= 0 && n > (uint32_t)cub) n = (uint32_t)cub;
            if (pbuf && n) write_guest_bytes_mp(c, pbuf, slot->param, n);
            if (pb_failed) { uint8_t z = 0; write_guest_bytes_mp(c, pb_failed, &z, 1); }
            ret = 1;
        } else {
            if (pb_failed) { uint8_t o = 1; write_guest_bytes_mp(c, pb_failed, &o, 1); }
            ret = 0;
        }
        break;
    }
    case SFN_UTILS_IS_APICALL_DONE: {
        uint64_t hcall = a1;
        uint64_t pb_failed = a2;
        AsyncCallSlot *slot = &g_mp.calls[hcall % MAX_APICALLS];
        if (hcall && slot->call_id == hcall && slot->ready) {
            if (pb_failed) { uint8_t z = 0; write_guest_bytes_mp(c, pb_failed, &z, 1); }
            ret = 1;
        } else {
            ret = 0;
        }
        break;
    }
    /* ---- ISteamUser / Friends / Utils / Apps ---- */
    case SFN_USER_GET_STEAM_ID:
        ret = g_mp.local_steam_id;
        break;
    case SFN_USER_BLOGGED_ON:
        ret = (g_mp.mode != S1_MP_MODE_OFFLINE) ? 1 : 0;
        break;
    case SFN_FRIENDS_GET_PERSONA_NAME:
        ret = alloc_guest_str_locked(c, g_mp.player_name);
        break;
    case SFN_FRIENDS_GET_FRIEND_NAME:
        ret = alloc_guest_str_locked(c, lookup_peer_name_locked(a1));
        break;
    case SFN_FRIENDS_GET_FRIEND_COUNT:
        ret = (uint64_t)g_mp.peer_cnt;
        break;
    case SFN_FRIENDS_GET_FRIEND_BY_IDX:
        ret = ((int)a1 >= 0 && (int)a1 < g_mp.peer_cnt) ? g_mp.peers[(int)a1].steam_id : 0;
        break;
    case SFN_FRIENDS_GET_FRIEND_STATE:
        ret = 1; /* k_EPersonaStateOnline */
        break;
    case SFN_FRIENDS_ACTIVATE_INVITE:
        MP_LOG("Invite overlay requested! Share LAN host %s:%d (lobby 0x%llx)",
               g_mp.local_lan_ip, g_mp.hub_port, (unsigned long long)g_mp.lobby_id);
        ret = 0;
        break;
    case SFN_UTILS_GET_APP_ID:
        ret = S1_APP_ID;
        break;
    case SFN_UTILS_GET_SECS_ACTIVE:
        ret = (now_usec() - g_mp.init_usec) / 1000000ULL;
        break;
    case SFN_UTILS_GET_SERVER_TIME:
        ret = (uint64_t)time(NULL);
        break;
    case SFN_UTILS_GET_UI_LANG:
    case SFN_APPS_GET_GAME_LANG:
        ret = alloc_guest_str_locked(c, "english");
        break;
    case SFN_APPS_GET_LAUNCH_CMDLINE: {
        char cmd[128] = "";
        if (g_mp.auto_join_lobby_id != 0) {
            snprintf(cmd, sizeof(cmd), "+connect_lobby %llu", (unsigned long long)g_mp.auto_join_lobby_id);
        }
        size_t len = strlen(cmd);
        int32_t cap = (int32_t)a2;
        if (a1 && cap > 0) {
            size_t n = (len + 1 < (size_t)cap) ? (len + 1) : (size_t)cap;
            write_guest_bytes_mp(c, a1, cmd, n);
            if (n == (size_t)cap) { uint8_t z = 0; write_guest_bytes_mp(c, a1 + cap - 1, &z, 1); }
        }
        ret = (uint64_t)len;
        break;
    }

    /* ---- ISteamMatchmaking ---- */
    case SFN_MM_CREATE_LOBBY: {
        int32_t ltype = (int32_t)a1;
        int32_t max_m = (int32_t)a2;
        if (max_m <= 0 || max_m > MAX_LOBBY_MEMBERS) max_m = 4;
        uint64_t call_id = alloc_apicall_locked(CB_LOBBY_CREATED);
        uint64_t lid = UINT64_C(0x0186000000000000) | (((uint64_t)time(NULL) ^ g_mp.local_steam_id) & 0xFFFFFFFFULL);

        g_mp.lobby_id = lid;
        g_mp.lobby_owner = g_mp.local_steam_id;
        g_mp.lobby_max_members = max_m;
        g_mp.lobby_is_host = 1;
        g_mp.lobby_member_cnt = 0;
        g_mp.lobby_kv_cnt = 0;
        add_lobby_member_locked(g_mp.local_steam_id, g_mp.player_name);

        if (g_mp.mode == S1_MP_MODE_RELAY && g_mp.relay_host[0]) {
            if (g_mp.net_fd < 0) connect_outbound_locked(g_mp.relay_host, g_mp.relay_port);
            if (g_mp.net_fd >= 0) {
                g_mp.pending_create_call = call_id;
                uint8_t p[16];
                w_u64(p + 0, lid); w_u32(p + 8, (uint32_t)max_m); w_u32(p + 12, (uint32_t)ltype);
                send_frame_fd(g_mp.net_fd, MSG_LOBBY_CREATE, p, 16);
                ret = call_id;
                break;
            }
        }

        /* LAN Host mode (or Relay fallback): start embedded LAN Hub & complete immediately! */
        start_lan_hub_locked();
        SwLobbyCreated_t lc = { 1, 0, lid };
        complete_apicall_locked(call_id, CB_LOBBY_CREATED, &lc, sizeof(lc));
        push_callback_locked(CB_LOBBY_CREATED, &lc, sizeof(lc));

        SwLobbyEnter_t le;
        memset(&le, 0, sizeof(le));
        le.m_ulSteamIDLobby = lid;
        le.m_EChatRoomEnterResponse = 1;
        push_callback_locked(CB_LOBBY_ENTER, &le, sizeof(le));
        MP_LOG("Created LAN Lobby 0x%llx (max=%d) on %s:%d",
               (unsigned long long)lid, max_m, g_mp.local_lan_ip, g_mp.hub_port);
        ret = call_id;
        break;
    }
    case SFN_MM_JOIN_LOBBY: {
        uint64_t lid = a1;
        uint64_t call_id = alloc_apicall_locked(CB_LOBBY_ENTER);
        if (g_mp.net_fd < 0) {
            if (g_mp.mode == S1_MP_MODE_RELAY && g_mp.relay_host[0]) {
                connect_outbound_locked(g_mp.relay_host, g_mp.relay_port);
            } else if (g_mp.auto_join_host[0]) {
                connect_outbound_locked(g_mp.auto_join_host, g_mp.auto_join_port);
            }
        }
        if (g_mp.net_fd >= 0) {
            g_mp.pending_join_call = call_id;
            uint8_t p[8]; w_u64(p, lid);
            send_frame_fd(g_mp.net_fd, MSG_LOBBY_JOIN, p, 8);
        } else {
            SwLobbyEnter_t le;
            memset(&le, 0, sizeof(le));
            le.m_ulSteamIDLobby = lid;
            le.m_EChatRoomEnterResponse = 2; /* Doesn't exist */
            complete_apicall_locked(call_id, CB_LOBBY_ENTER, &le, sizeof(le));
            push_callback_locked(CB_LOBBY_ENTER, &le, sizeof(le));
        }
        ret = call_id;
        break;
    }
    case SFN_MM_LEAVE_LOBBY: {
        if (g_mp.net_fd >= 0 && g_mp.lobby_id) {
            uint8_t p[8]; w_u64(p, g_mp.lobby_id);
            send_frame_fd(g_mp.net_fd, MSG_LOBBY_LEAVE, p, 8);
        }
        g_mp.lobby_id = 0;
        g_mp.lobby_member_cnt = 0;
        g_mp.lobby_kv_cnt = 0;
        if (g_mp.hub_running) {
            mp_unlock();
            stop_lan_hub();
            mp_lock();
        }
        ret = 0;
        break;
    }
    case SFN_MM_REQ_LOBBY_LIST: {
        uint64_t call_id = alloc_apicall_locked(CB_LOBBY_MATCH_LIST);
        if (g_mp.net_fd >= 0) {
            g_mp.pending_list_call = call_id;
            send_frame_fd(g_mp.net_fd, MSG_LOBBY_LIST_REQ, NULL, 0);
        } else {
            SwLobbyMatchList_t ml = { (uint32_t)g_mp.listed_cnt };
            complete_apicall_locked(call_id, CB_LOBBY_MATCH_LIST, &ml, sizeof(ml));
        }
        ret = call_id;
        break;
    }
    case SFN_MM_GET_LOBBY_BY_IDX:
        ret = ((int)a1 >= 0 && (int)a1 < g_mp.listed_cnt) ? g_mp.listed[(int)a1].lobby_id : 0;
        break;
    case SFN_MM_SET_LOBBY_DATA:
    case SFN_MM_DEL_LOBBY_DATA: {
        uint64_t lid = a1;
        char key[128] = {}, val[512] = {};
        read_guest_cstr_mp(c, a2, key, sizeof(key));
        int is_del = (fn_id == SFN_MM_DEL_LOBBY_DATA);
        if (!is_del) read_guest_cstr_mp(c, a3, val, sizeof(val));
        set_lobby_kv_locked(key, is_del ? NULL : val);

        uint8_t pkt[768];
        w_u64(pkt, lid);
        size_t pos = 8 + pack_str16_buf(pkt + 8, sizeof(pkt) - 8, key);
        if (is_del) { w_u16(pkt + pos, 0xFFFFu); pos += 2; }
        else pos += pack_str16_buf(pkt + pos, sizeof(pkt) - pos, val);

        if (g_mp.net_fd >= 0) {
            send_frame_fd(g_mp.net_fd, MSG_LOBBY_SET_DATA, pkt, (uint32_t)pos);
        } else if (g_mp.hub_running) {
            uint8_t upd[768];
            w_u64(upd, lid); w_u64(upd + 8, lid);
            memcpy(upd + 16, pkt + 8, pos - 8);
            hub_broadcast_locked(MSG_LOBBY_DATA_UPD, upd, (uint32_t)(pos + 8), 0);
            SwLobbyDataUpdate_t ldu = { lid, lid, 1, {0} };
            push_callback_locked(CB_LOBBY_DATA_UPDATE, &ldu, sizeof(ldu));
        }
        ret = 1;
        break;
    }
    case SFN_MM_GET_LOBBY_DATA: {
        char key[128] = {};
        read_guest_cstr_mp(c, a2, key, sizeof(key));
        ret = alloc_guest_str_locked(c, get_lobby_kv_locked(key));
        break;
    }
    case SFN_MM_GET_LOBBY_DATA_CNT:
        ret = (uint64_t)g_mp.lobby_kv_cnt;
        break;
    case SFN_MM_GET_LOBBY_DATA_BY_IDX: {
        int idx = (int)a2;
        uint64_t pk = a3;
        int32_t ck  = (int32_t)get_stack_arg(c, 4);
        uint64_t pv = get_stack_arg(c, 5);
        int32_t cv  = (int32_t)get_stack_arg(c, 6);
        if (idx >= 0 && idx < g_mp.lobby_kv_cnt) {
            if (pk && ck > 0) {
                size_t kl = strlen(g_mp.lobby_kv[idx].key) + 1;
                if (kl > (size_t)ck) kl = (size_t)ck;
                write_guest_bytes_mp(c, pk, g_mp.lobby_kv[idx].key, kl);
            }
            if (pv && cv > 0) {
                size_t vl = strlen(g_mp.lobby_kv[idx].val) + 1;
                if (vl > (size_t)cv) vl = (size_t)cv;
                write_guest_bytes_mp(c, pv, g_mp.lobby_kv[idx].val, vl);
            }
            ret = 1;
        } else {
            ret = 0;
        }
        break;
    }
    case SFN_MM_REQ_LOBBY_DATA: {
        SwLobbyDataUpdate_t ldu = { a1, a1, 1, {0} };
        push_callback_locked(CB_LOBBY_DATA_UPDATE, &ldu, sizeof(ldu));
        ret = 1;
        break;
    }
    case SFN_MM_GET_LOBBY_OWNER:
        ret = g_mp.lobby_owner ? g_mp.lobby_owner : g_mp.local_steam_id;
        break;
    case SFN_MM_SET_LOBBY_OWNER:
        g_mp.lobby_owner = a2;
        ret = 1;
        break;
    case SFN_MM_GET_NUM_MEMBERS:
        ret = (uint64_t)g_mp.lobby_member_cnt;
        break;
    case SFN_MM_GET_MEMBER_BY_IDX:
        ret = ((int)a2 >= 0 && (int)a2 < g_mp.lobby_member_cnt) ? g_mp.lobby_members[(int)a2].steam_id : 0;
        break;
    case SFN_MM_GET_MEMBER_LIMIT:
        ret = (uint64_t)(g_mp.lobby_max_members > 0 ? g_mp.lobby_max_members : 4);
        break;
    case SFN_MM_SET_MEMBER_LIMIT:
        g_mp.lobby_max_members = (int)a2;
        ret = 1;
        break;
    case SFN_MM_SET_LOBBY_JOINABLE:
    case SFN_MM_SET_LOBBY_TYPE:
    case SFN_MM_INVITE_USER:
        ret = 1;
        break;
    case SFN_MM_SEND_CHAT_MSG: {
        uint64_t lid = a1;
        uint64_t pbody = a2;
        uint32_t mlen = (uint32_t)a3;
        if (mlen > 1024) mlen = 1024;
        uint8_t msg[1024];
        if (pbody && mlen) read_guest_bytes_mp(c, pbody, msg, mlen);

        if (g_mp.net_fd >= 0) {
            uint8_t pkt[1040];
            w_u64(pkt + 0, lid); w_u16(pkt + 8, (uint16_t)mlen);
            if (mlen) memcpy(pkt + 10, msg, mlen);
            send_frame_fd(g_mp.net_fd, MSG_LOBBY_CHAT_SEND, pkt, 10u + mlen);
        } else {
            uint32_t cid = g_mp.next_local_chat_id++;
            store_chat_locked(cid, g_mp.local_steam_id, msg, (uint16_t)mlen);
            SwLobbyChatMsg_t lcm;
            memset(&lcm, 0, sizeof(lcm));
            lcm.m_ulSteamIDLobby = lid;
            lcm.m_ulSteamIDUser = g_mp.local_steam_id;
            lcm.m_eChatEntryType = 1;
            lcm.m_iChatID = cid;
            push_callback_locked(CB_LOBBY_CHAT_MSG, &lcm, sizeof(lcm));
            if (g_mp.hub_running) {
                uint8_t out[1100];
                w_u64(out + 0, lid); w_u64(out + 8, g_mp.local_steam_id);
                w_u32(out + 16, cid); w_u16(out + 20, (uint16_t)mlen);
                if (mlen) memcpy(out + 22, msg, mlen);
                hub_broadcast_locked(MSG_LOBBY_CHAT_MSG, out, 22u + mlen, 0);
            }
        }
        ret = 1;
        break;
    }
    case SFN_MM_GET_CHAT_ENTRY: {
        /* (self, lobbyId, iChatID, pSteamIDUser, pvData, cubData, peChatEntryType) */
        uint32_t cid   = (uint32_t)a2;
        uint64_t puser = a3;
        uint64_t pdata = get_stack_arg(c, 4);
        int32_t  cub   = (int32_t)get_stack_arg(c, 5);
        uint64_t ptype = get_stack_arg(c, 6);
        ret = 0;
        for (int i = 0; i < MAX_LOBBY_CHATS; ++i) {
            if (g_mp.lobby_chats[i].chat_id == cid && g_mp.lobby_chats[i].len > 0) {
                uint32_t n = g_mp.lobby_chats[i].len;
                if (cub >= 0 && n > (uint32_t)cub) n = (uint32_t)cub;
                if (puser) write_guest_bytes_mp(c, puser, &g_mp.lobby_chats[i].sender_id, 8);
                if (pdata && n) write_guest_bytes_mp(c, pdata, g_mp.lobby_chats[i].data, n);
                if (ptype) { int32_t t = 1; write_guest_bytes_mp(c, ptype, &t, 4); }
                ret = (uint64_t)n;
                break;
            }
        }
        break;
    }

    /* ---- ISteamNetworkingSockets (FishySteamworks) ---- */
    case SFN_NS_CREATE_LISTEN_P2P: {
        int32_t vport = (int32_t)a1;
        uint32_t h = 0;
        for (int i = 0; i < MAX_LISTEN_SOCKS; ++i) {
            if (g_mp.listen_socks[i] == 0) {
                g_mp.listen_socks[i] = (uint32_t)(vport + 1);
                h = (uint32_t)(i + 1);
                break;
            }
        }
        MP_LOG("CreateListenSocketP2P(vport=%d) -> hListen=%u", vport, h);
        ret = h;
        break;
    }
    case SFN_NS_CLOSE_LISTEN: {
        uint32_t h = (uint32_t)a1;
        if (h >= 1 && h <= MAX_LISTEN_SOCKS) g_mp.listen_socks[h - 1] = 0;
        ret = 1;
        break;
    }
    case SFN_NS_CONNECT_P2P: {
        /* (self, const SteamNetworkingIdentity *pIdentityRemote, int nRemoteVirtualPort, ...) */
        SwNetIdentity id;
        memset(&id, 0, sizeof(id));
        if (a1) read_guest_bytes_mp(c, a1, (uint8_t *)&id, sizeof(id));
        uint64_t peer_sid = r_u64(id.m_raw);
        int32_t vport = (int32_t)a2;
        NetConn *nc = alloc_conn_locked(peer_sid, vport, 0, 1 /* Connecting */);
        if (nc) {
            emit_conn_status_locked(nc, 0);
            send_p2p_wire_locked(MSG_P2P_OPEN, peer_sid, vport, (int32_t)nc->handle, NULL, 0);
            MP_LOG("ConnectP2P(peer=0x%llx, vport=%d) -> hConn=%u",
                   (unsigned long long)peer_sid, vport, nc->handle);
            ret = nc->handle;
        } else {
            ret = 0;
        }
        break;
    }
    case SFN_NS_ACCEPT_CONN: {
        NetConn *nc = find_conn_by_handle_locked((uint32_t)a1);
        if (nc) {
            int32_t old = nc->state;
            nc->state = 3; /* Connected */
            emit_conn_status_locked(nc, old);
            send_p2p_wire_locked(MSG_P2P_ACCEPT, nc->peer_steam_id, nc->virtual_port, (int32_t)nc->handle, NULL, 0);
            MP_LOG("AcceptConnection(hConn=%u, peer=0x%llx) -> CONNECTED",
                   nc->handle, (unsigned long long)nc->peer_steam_id);
            ret = 1; /* k_EResultOK */
        } else {
            ret = 8; /* k_EResultInvalidParam */
        }
        break;
    }
    case SFN_NS_CLOSE_CONN: {
        NetConn *nc = find_conn_by_handle_locked((uint32_t)a1);
        if (nc) {
            send_p2p_wire_locked(MSG_P2P_CLOSE, nc->peer_steam_id, nc->virtual_port, (int32_t)a2, NULL, 0);
            nc->in_use = 0;
            ret = 1;
        } else {
            ret = 0;
        }
        break;
    }
    case SFN_NS_CREATE_POLL_GROUP: {
        uint32_t h = 0;
        for (int i = 0; i < MAX_POLL_GROUPS; ++i) {
            if (!g_mp.poll_groups[i]) { g_mp.poll_groups[i] = 1; h = (uint32_t)(i + 1); break; }
        }
        ret = h;
        break;
    }
    case SFN_NS_DESTROY_POLL_GROUP: {
        uint32_t h = (uint32_t)a1;
        if (h >= 1 && h <= MAX_POLL_GROUPS) g_mp.poll_groups[h - 1] = 0;
        ret = 1;
        break;
    }
    case SFN_NS_SET_CONN_POLL_GROUP: {
        NetConn *nc = find_conn_by_handle_locked((uint32_t)a1);
        if (nc) { nc->poll_group = (uint32_t)a2; ret = 1; }
        else ret = 0;
        break;
    }
    case SFN_NS_SEND_MSG: {
        /* (self, hConn, pData, cbData, nSendFlags, pOutMessageNumber) */
        NetConn *nc = find_conn_by_handle_locked((uint32_t)a1);
        uint32_t cb = (uint32_t)a3;
        int32_t fl  = (int32_t)get_stack_arg(c, 4);
        uint64_t pnum = get_stack_arg(c, 5);
        if (!nc || cb == 0 || cb > SLAB_MSG_MAX_DATA) {
            ret = 8; /* k_EResultInvalidParam */
            break;
        }
        uint8_t *tmp = (uint8_t *)malloc(cb);
        if (!tmp) { ret = 2; break; }
        read_guest_bytes_mp(c, a2, tmp, cb);
        send_p2p_wire_locked(MSG_P2P_DATA, nc->peer_steam_id, nc->virtual_port, fl, tmp, cb);
        free(tmp);
        if (pnum) {
            int64_t mn = g_mp.next_msg_num++;
            write_guest_bytes_mp(c, pnum, &mn, 8);
        }
        ret = 1; /* k_EResultOK */
        break;
    }
    case SFN_NS_FLUSH_CONN:
        ret = 1; /* k_EResultOK */
        break;
    case SFN_NS_RECV_ON_CONN:
        ret = pop_recv_messages_locked(c, (uint32_t)a1, 0, a2, (int32_t)a3);
        break;
    case SFN_NS_RECV_ON_POLL_GROUP:
        ret = pop_recv_messages_locked(c, 0, (uint32_t)a1, a2, (int32_t)a3);
        break;
    case SFN_NS_GET_CONN_INFO: {
        NetConn *nc = find_conn_by_handle_locked((uint32_t)a1);
        if (nc && a2) {
            SwNetConnectionInfo_t info;
            fill_conn_info_locked(nc, &info);
            write_guest_bytes_mp(c, a2, &info, sizeof(info));
            ret = 1;
        } else {
            ret = 0;
        }
        break;
    }
    case SFN_NS_GET_CONN_RT_STATUS: {
        NetConn *nc = find_conn_by_handle_locked((uint32_t)a1);
        if (nc && a2) {
            uint8_t z[128] = {};
            w_u32(z, (uint32_t)nc->state);
            w_u32(z + 4, 2); /* 2ms ping */
            write_guest_bytes_mp(c, a2, z, 64);
            ret = 1;
        } else {
            ret = 8;
        }
        break;
    }
    case SFN_NS_SET_CONN_USERDATA: {
        NetConn *nc = find_conn_by_handle_locked((uint32_t)a1);
        if (nc) { nc->user_data = (int64_t)a2; ret = 1; }
        else ret = 0;
        break;
    }
    case SFN_NS_GET_CONN_USERDATA: {
        NetConn *nc = find_conn_by_handle_locked((uint32_t)a1);
        ret = nc ? (uint64_t)nc->user_data : (uint64_t)-1LL;
        break;
    }
    case SFN_NS_MSG_RELEASE: {
        if (g_mp.slab_va && a0 >= g_mp.slab_va + SLAB_MSG_POOL_OFF) {
            uint64_t rel = a0 - (g_mp.slab_va + SLAB_MSG_POOL_OFF);
            uint64_t slot = rel / SLAB_MSG_SLOT_SZ;
            if (slot < SLAB_MSG_SLOTS) g_mp.msg_slot_used[slot] = 0;
        }
        ret = 0;
        break;
    }

    /* ---- ISteamNetworkingUtils & Identity/IP helpers ---- */
    case SFN_NU_INIT_RELAY:
        ret = 0;
        break;
    case SFN_NU_GET_RELAY_STATUS: {
        if (a1) {
            /* SteamRelayNetworkStatus_t: m_eAvail(+0)=100 (Current), m_bPingMeasurementInProgress(+4)=0,
             * m_eAvailNetworkConfig(+8)=100, m_eAvailAnyRelay(+12)=100 */
            uint8_t st[280] = {};
            w_u32(st + 0, 100);
            w_u32(st + 8, 100);
            w_u32(st + 12, 100);
            write_guest_bytes_mp(c, a1, st, sizeof(st));
        }
        ret = 100; /* k_ESteamNetworkingAvailability_Current */
        break;
    }
    case SFN_NU_GET_LOCAL_TS:
        ret = now_usec();
        break;
    case SFN_NU_ALLOC_MSG: {
        ensure_slab_locked(c);
        ret = 0;
        if (g_mp.slab_ptr) {
            for (uint32_t s = 0; s < SLAB_MSG_SLOTS; ++s) {
                if (!g_mp.msg_slot_used[s]) {
                    g_mp.msg_slot_used[s] = 1;
                    size_t off2 = SLAB_MSG_POOL_OFF + (size_t)s * SLAB_MSG_SLOT_SZ;
                    SwNetworkingMessage_t *swm = (SwNetworkingMessage_t *)(g_mp.slab_ptr + off2);
                    memset(swm, 0, sizeof(*swm));
                    swm->m_pData = g_mp.slab_va + off2 + SLAB_MSG_DATA_OFF;
                    swm->m_cbSize = (int32_t)a1;
                    swm->m_pfnRelease = S1_STEAM_THUNK_BASE + (uint64_t)SFN_NS_MSG_RELEASE * 16ULL;
                    ret = g_mp.slab_va + off2;
                    break;
                }
            }
        }
        break;
    }
    case SFN_ID_CLEAR: {
        if (a0) { SwNetIdentity id; memset(&id, 0, sizeof(id)); write_guest_bytes_mp(c, a0, &id, sizeof(id)); }
        ret = 0;
        break;
    }
    case SFN_ID_SET_STEAMID: {
        if (a0) {
            SwNetIdentity id; memset(&id, 0, sizeof(id));
            id.m_eType = 16; id.m_cbSize = 8; w_u64(id.m_raw, a1);
            write_guest_bytes_mp(c, a0, &id, sizeof(id));
        }
        ret = 0;
        break;
    }
    case SFN_ID_GET_STEAMID: {
        if (a0) {
            SwNetIdentity id; memset(&id, 0, sizeof(id));
            read_guest_bytes_mp(c, a0, (uint8_t *)&id, sizeof(id));
            ret = (id.m_eType == 16) ? r_u64(id.m_raw) : 0;
        }
        break;
    }
    case SFN_ID_IS_INVALID: {
        if (a0) {
            SwNetIdentity id; memset(&id, 0, sizeof(id));
            read_guest_bytes_mp(c, a0, (uint8_t *)&id, sizeof(id));
            ret = (id.m_eType == 0) ? 1 : 0;
        } else ret = 1;
        break;
    }
    case SFN_ID_IS_EQUAL: {
        if (a0 && a1) {
            SwNetIdentity i1, i2;
            read_guest_bytes_mp(c, a0, (uint8_t *)&i1, sizeof(i1));
            read_guest_bytes_mp(c, a1, (uint8_t *)&i2, sizeof(i2));
            ret = (i1.m_eType == i2.m_eType && i1.m_cbSize == i2.m_cbSize &&
                   memcmp(i1.m_raw, i2.m_raw, 16) == 0) ? 1 : 0;
        }
        break;
    }
    case SFN_ID_TO_STRING: {
        /* Can be called as (pIdentity, buf, cbBuf) or (self, pIdentity, buf, cbBuf) */
        uint64_t pid = a0, pbuf = a1;
        uint32_t cbuf = (uint32_t)a2;
        if (a0 >= UINT64_C(0x57ea0000) && a0 < UINT64_C(0x57eb0000)) {
            pid = a1; pbuf = a2; cbuf = (uint32_t)a3;
        }
        SwNetIdentity id; memset(&id, 0, sizeof(id));
        if (pid) read_guest_bytes_mp(c, pid, (uint8_t *)&id, sizeof(id));
        char s[64];
        snprintf(s, sizeof(s), "steamid:%llu", (unsigned long long)r_u64(id.m_raw));
        if (pbuf && cbuf > 0) {
            size_t n = strlen(s) + 1;
            if (n > cbuf) n = cbuf;
            write_guest_bytes_mp(c, pbuf, s, n);
        }
        ret = 0;
        break;
    }
    case SFN_IP_CLEAR: {
        if (a0) { SwNetIPAddr ip; memset(&ip, 0, sizeof(ip)); write_guest_bytes_mp(c, a0, &ip, sizeof(ip)); }
        break;
    }
    case SFN_IP_SET_IPV4: {
        if (a0) {
            SwNetIPAddr ip; memset(&ip, 0, sizeof(ip));
            ip.m_ipv6[10] = 0xFF; ip.m_ipv6[11] = 0xFF;
            ip.m_ipv6[12] = (uint8_t)((a1 >> 24) & 0xFF);
            ip.m_ipv6[13] = (uint8_t)((a1 >> 16) & 0xFF);
            ip.m_ipv6[14] = (uint8_t)((a1 >> 8) & 0xFF);
            ip.m_ipv6[15] = (uint8_t)(a1 & 0xFF);
            ip.m_port = (uint16_t)a2;
            write_guest_bytes_mp(c, a0, &ip, sizeof(ip));
        }
        break;
    }
    case SFN_IP_GET_IPV4: {
        if (a0) {
            SwNetIPAddr ip; memset(&ip, 0, sizeof(ip));
            read_guest_bytes_mp(c, a0, (uint8_t *)&ip, sizeof(ip));
            ret = ((uint64_t)ip.m_ipv6[12] << 24) | ((uint64_t)ip.m_ipv6[13] << 16) |
                  ((uint64_t)ip.m_ipv6[14] << 8)  |  (uint64_t)ip.m_ipv6[15];
        }
        break;
    }
    default:
        ret = 0;
        break;
    }

    mp_unlock();

    uint64_t ra = se_load(c, c->r[4], 8);
    if (c->error) return c->error;
    c->r[4] += 8;
    c->r[0] = ret;
    c->rip = ra;
    return SE_OK;
}
