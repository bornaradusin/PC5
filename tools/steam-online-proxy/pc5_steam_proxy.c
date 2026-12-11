/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5 Steam Online Proxy (steam_api64.dll over steam_api64_gbe.dll).
 * Forwards all Steamworks APIs to gbe_fork (steam_api64_gbe.dll) via PE export forwarding,
 * while intercepting ISteamUser::GetAuthSessionTicket and CancelAuthTicket to fetch real
 * Valve-signed Auth Session Tickets from PC5's native Steam Online CM bridge, and
 * Request/GetEncryptedAppTicket for the games that sign in with an encrypted app ticket. */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint32_t HAuthTicket;
typedef int32_t HSteamUser;
typedef int32_t HSteamPipe;

typedef uint8_t (*FnBLoggedOn)(void *self);
typedef HAuthTicket (*FnGetAuthSessionTicket4)(void *self, void *pTicket, int cbMaxTicket, uint32_t *pcbTicket, const void *pIdentity);
typedef HAuthTicket (*FnGetAuthSessionTicket3)(void *self, void *pTicket, int cbMaxTicket, uint32_t *pcbTicket);
typedef void (*FnCancelAuthTicket)(void *self, HAuthTicket hAuthTicket);
typedef uint64_t (*FnRequestEncryptedAppTicket)(void *self, void *pData, int cbData); /* a SteamAPICall_t */
typedef uint8_t (*FnGetEncryptedAppTicket)(void *self, void *pTicket, int cbMaxTicket, uint32_t *pcbTicket);

typedef void *(*FnSteamUser)(void);
typedef void *(*FnFindOrCreateUserInterface)(HSteamUser hUser, const char *pszVersion);
typedef void *(*FnGetISteamUser)(void *self, HSteamUser hUser, HSteamPipe hPipe, const char *pszVersion);

enum { MAX_MAPPED_TICKETS = 32, MAX_APP_DATA = 512, MAX_APP_TICKET = 2048 };

typedef struct TicketMap {
    HAuthTicket gbe_handle;
    uint32_t pc5_handle;
} TicketMap;

static HMODULE g_self = NULL;
static HMODULE g_gbe = NULL;
static CRITICAL_SECTION g_lock;
static int g_init_done = 0;

static char g_host[64] = "127.0.0.1";
static uint16_t g_port = 0;
static char g_token[64] = { 0 };
static uint32_t g_appid = 0;
static char g_dir[MAX_PATH] = { 0 };
static char g_log_path[MAX_PATH] = { 0 };

/* Original vtable pointers for hooked ISteamUser instances */
static void *g_hooked_vtables[8];
static FnBLoggedOn g_orig_logged_on[8];
static FnGetAuthSessionTicket4 g_orig_get4[8];
static FnCancelAuthTicket g_orig_cancel[8];
static int g_vtable_is_v23[8];
static FnRequestEncryptedAppTicket g_orig_request_app[8];
static FnGetEncryptedAppTicket g_orig_get_app[8];
static int g_hooked_count = 0;

static TicketMap g_tickets[MAX_MAPPED_TICKETS];
static int g_ticket_count = 0;
/* The real encrypted app ticket the game asked for last (0: none, the emulator's answers). */
static uint8_t g_app_ticket[MAX_APP_TICKET];
static size_t g_app_ticket_len = 0;

static void proxy_log(const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf) - 2, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    buf[n] = '\n';
    buf[n + 1] = 0;
    OutputDebugStringA(buf);
    if (g_log_path[0]) {
        FILE *f = fopen(g_log_path, "a");
        if (f) {
            fwrite(buf, 1, (size_t)(n + 1), f);
            fclose(f);
        }
    }
}

static void trim_crlf(char *s)
{
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '\r' || s[n - 1] == '\n' || s[n - 1] == ' ' || s[n - 1] == '\t'))
        s[--n] = 0;
}

static void load_config_once(void)
{
    if (g_init_done) return;
    g_init_done = 1;

    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);

    if (g_self && GetModuleFileNameA(g_self, g_dir, sizeof(g_dir)) > 0) {
        char *slash = strrchr(g_dir, '\\');
        if (!slash) slash = strrchr(g_dir, '/');
        if (slash) *(slash + 1) = 0;
    }

    if (g_dir[0]) {
        snprintf(g_log_path, sizeof(g_log_path), "%ssteam_settings\\pc5_online.log", g_dir);
        FILE *f = fopen(g_log_path, "w");
        if (f) fclose(f);
    }

    /* 1. Try config file steam_settings\pc5_online.ini first (env vars override). */
    if (g_dir[0]) {
        char ini[MAX_PATH];
        snprintf(ini, sizeof(ini), "%ssteam_settings\\pc5_online.ini", g_dir);
        FILE *f = fopen(ini, "r");
        if (f) {
            char line[256];
            while (fgets(line, sizeof(line), f)) {
                trim_crlf(line);
                if (strncmp(line, "host=", 5) == 0 && line[5])
                    snprintf(g_host, sizeof(g_host), "%s", line + 5);
                else if (strncmp(line, "port=", 5) == 0)
                    g_port = (uint16_t)atoi(line + 5);
                else if (strncmp(line, "token=", 6) == 0)
                    snprintf(g_token, sizeof(g_token), "%s", line + 6);
                else if (strncmp(line, "appid=", 6) == 0)
                    g_appid = (uint32_t)strtoul(line + 6, NULL, 10);
            }
            fclose(f);
        }
    }

    /* 2. Environment variables override INI. */
    char env[128];
    if (GetEnvironmentVariableA("PC5_STEAM_ONLINE_HOST", env, sizeof(env)) > 0)
        snprintf(g_host, sizeof(g_host), "%s", env);
    if (GetEnvironmentVariableA("PC5_STEAM_ONLINE_PORT", env, sizeof(env)) > 0)
        g_port = (uint16_t)atoi(env);
    if (GetEnvironmentVariableA("PC5_STEAM_ONLINE_TOKEN", env, sizeof(env)) > 0)
        snprintf(g_token, sizeof(g_token), "%s", env);
    if (GetEnvironmentVariableA("PC5_STEAM_ONLINE_APPID", env, sizeof(env)) > 0)
        g_appid = (uint32_t)strtoul(env, NULL, 10);

    /* 3. Fallback AppID from steam_appid.txt or steam_settings\steam_appid.txt */
    if (g_appid == 0) {
        const char *candidates[2] = { "steam_appid.txt", NULL };
        char alt[MAX_PATH] = { 0 };
        if (g_dir[0]) {
            snprintf(alt, sizeof(alt), "%ssteam_settings\\steam_appid.txt", g_dir);
            candidates[1] = alt;
        }
        for (int i = 0; i < 2 && g_appid == 0; i++) {
            if (!candidates[i]) continue;
            FILE *f = fopen(candidates[i], "r");
            if (f) {
                char line[64];
                if (fgets(line, sizeof(line), f))
                    g_appid = (uint32_t)strtoul(line, NULL, 10);
                fclose(f);
            }
        }
    }

    /* Load gbe_fork backing DLL from same directory. */
    if (!g_gbe) {
        if (g_dir[0]) {
            char gbe_path[MAX_PATH];
            snprintf(gbe_path, sizeof(gbe_path), "%ssteam_api64_gbe.dll", g_dir);
            g_gbe = LoadLibraryA(gbe_path);
        }
        if (!g_gbe) g_gbe = LoadLibraryA("steam_api64_gbe.dll");
    }

    proxy_log("PC5 Steam Proxy init: host=%s port=%u appid=%u gbe=%p",
              g_host, (unsigned)g_port, g_appid, (void *)g_gbe);
}

static HMODULE get_gbe(void)
{
    EnterCriticalSection(&g_lock);
    load_config_once();
    HMODULE m = g_gbe;
    LeaveCriticalSection(&g_lock);
    return m;
}

/* ---- HTTP client to PC5 Steam Online bridge ---- */

static int bridge_http(const char *method, const char *path,
                       uint8_t *out, size_t max_out, size_t *out_len, uint32_t *out_handle)
{
    if (g_port == 0) return -1;

    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return -1;

    DWORD timeout = 8000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof(timeout));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&timeout, sizeof(timeout));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(g_port);
    addr.sin_addr.s_addr = inet_addr(g_host);
    if (addr.sin_addr.s_addr == INADDR_NONE) {
        closesocket(s);
        return -1;
    }

    if (connect(s, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        closesocket(s);
        return -1;
    }

    char req[2 * MAX_APP_DATA + 512];
    int req_len;
    if (g_token[0]) {
        req_len = snprintf(req, sizeof(req),
                           "%s %s HTTP/1.1\r\nHost: %s\r\nX-PC5-Token: %s\r\nConnection: close\r\n\r\n",
                           method, path, g_host, g_token);
    } else {
        req_len = snprintf(req, sizeof(req),
                           "%s %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n",
                           method, path, g_host);
    }
    if (req_len <= 0 || req_len >= (int)sizeof(req) || send(s, req, req_len, 0) != req_len) {
        closesocket(s);
        return -1;
    }

    uint8_t buf[8192];
    size_t got = 0;
    for (;;) {
        int r = recv(s, (char *)buf + got, (int)(sizeof(buf) - got), 0);
        if (r <= 0) break;
        got += (size_t)r;
        if (got >= sizeof(buf)) break;
    }
    closesocket(s);

    uint8_t *sep = NULL;
    for (size_t i = 0; i + 4 <= got; i++) {
        if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n') {
            sep = buf + i;
            break;
        }
    }
    if (!sep) return -1;
    *sep = 0;

    int status = 0;
    sscanf((const char *)buf, "HTTP/1.1 %d", &status);
    if (out_handle) {
        *out_handle = 0;
        const char *h = strstr((const char *)buf, "X-PC5-Handle: ");
        if (h) *out_handle = (uint32_t)strtoul(h + 14, NULL, 10);
    }

    size_t blen = got - (size_t)(sep + 4 - buf);
    if (out && blen <= max_out) memcpy(out, sep + 4, blen);
    if (out_len) *out_len = blen;
    return status;
}

static void record_ticket(HAuthTicket gbe_handle, uint32_t pc5_handle)
{
    EnterCriticalSection(&g_lock);
    if (g_ticket_count >= MAX_MAPPED_TICKETS) {
        memmove(&g_tickets[0], &g_tickets[1], (MAX_MAPPED_TICKETS - 1) * sizeof(TicketMap));
        g_ticket_count = MAX_MAPPED_TICKETS - 1;
    }
    g_tickets[g_ticket_count].gbe_handle = gbe_handle;
    g_tickets[g_ticket_count].pc5_handle = pc5_handle;
    g_ticket_count++;
    LeaveCriticalSection(&g_lock);
}

static uint32_t pop_ticket(HAuthTicket gbe_handle)
{
    uint32_t pc5_handle = 0;
    EnterCriticalSection(&g_lock);
    for (int i = 0; i < g_ticket_count; i++) {
        if (g_tickets[i].gbe_handle == gbe_handle) {
            pc5_handle = g_tickets[i].pc5_handle;
            if (i + 1 < g_ticket_count)
                memmove(&g_tickets[i], &g_tickets[i + 1], (size_t)(g_ticket_count - i - 1) * sizeof(TicketMap));
            g_ticket_count--;
            break;
        }
    }
    LeaveCriticalSection(&g_lock);
    return pc5_handle;
}

/* ---- Hooked ISteamUser methods ---- */

static int find_vtable_slot(void *self)
{
    if (!self) return -1;
    void *vt = *(void **)self;
    for (int i = 0; i < g_hooked_count; i++)
        if (g_hooked_vtables[i] == vt) return i;
    return -1;
}

static HAuthTicket common_get_ticket(void *self, FnGetAuthSessionTicket4 orig4,
                                     void *pTicket, int cbMaxTicket, uint32_t *pcbTicket,
                                     const void *pIdentity)
{
    /* Always call gbe_fork first so gbe_fork queues GetAuthSessionTicketResponse_t! */
    HAuthTicket h = orig4 ? orig4(self, pTicket, cbMaxTicket, pcbTicket, pIdentity) : 0;
    if (!pTicket || cbMaxTicket <= 0 || !pcbTicket || h == 0) return h;

    EnterCriticalSection(&g_lock);
    load_config_once();
    uint16_t port = g_port;
    uint32_t appid = g_appid;
    LeaveCriticalSection(&g_lock);

    if (port == 0) {
        proxy_log("GetAuthSessionTicket: bridge disabled (port=0), keeping gbe ticket (%u bytes)", *pcbTicket);
        return h;
    }

    uint8_t real_ticket[4200];
    size_t real_len = 0;
    uint32_t pc5_handle = 0;
    char path[64];
    if (appid) snprintf(path, sizeof(path), "/ticket?appid=%u", appid);
    else snprintf(path, sizeof(path), "/ticket");

    int status = bridge_http("POST", path, real_ticket, sizeof(real_ticket), &real_len, &pc5_handle);
    if (status == 200 && real_len > 0 && (int)real_len <= cbMaxTicket) {
        memcpy(pTicket, real_ticket, real_len);
        *pcbTicket = (uint32_t)real_len;
        record_ticket(h, pc5_handle);
        proxy_log("GetAuthSessionTicket: SUCCESS real Valve ticket len=%zu gbe_h=%u pc5_h=%u",
                  real_len, h, pc5_handle);
    } else {
        proxy_log("GetAuthSessionTicket: bridge HTTP status=%d len=%zu max=%d (falling back to gbe)",
                  status, real_len, cbMaxTicket);
    }
    return h;
}

static void common_cancel_ticket(void *self, FnCancelAuthTicket orig, HAuthTicket hAuthTicket)
{
    uint32_t pc5_handle = pop_ticket(hAuthTicket);
    if (pc5_handle != 0) {
        char path[64];
        snprintf(path, sizeof(path), "/cancel?handle=%u", pc5_handle);
        int st = bridge_http("POST", path, NULL, 0, NULL, NULL);
        proxy_log("CancelAuthTicket: gbe_h=%u pc5_h=%u status=%d", hAuthTicket, pc5_handle, st);
    }
    if (orig) orig(self, hAuthTicket);
}

static uint8_t hook_BLoggedOn(void *self)
{
    EnterCriticalSection(&g_lock);
    load_config_once();
    uint16_t port = g_port;
    LeaveCriticalSection(&g_lock);
    if (port != 0) return 1;
    int idx = find_vtable_slot(self);
    FnBLoggedOn orig = (idx >= 0) ? g_orig_logged_on[idx] : NULL;
    return orig ? orig(self) : 0;
}

static HAuthTicket hook_GetAuthSessionTicket(void *self, void *pTicket, int cbMaxTicket,
                                             uint32_t *pcbTicket, const void *pIdentity)
{
    int idx = find_vtable_slot(self);
    FnGetAuthSessionTicket4 orig = (idx >= 0) ? g_orig_get4[idx] : NULL;
    return common_get_ticket(self, orig, pTicket, cbMaxTicket, pcbTicket, pIdentity);
}

static void hook_CancelAuthTicket(void *self, HAuthTicket hAuthTicket)
{
    int idx = find_vtable_slot(self);
    FnCancelAuthTicket orig = (idx >= 0) ? g_orig_cancel[idx] : NULL;
    common_cancel_ticket(self, orig, hAuthTicket);
}

/* ---- encrypted app tickets ---- */

/* The real ticket, with what the game puts inside it. The emulator is asked too, afterwards: its
 * answer is what tells the game that a ticket is ready (EncryptedAppTicketResponse_t). */
static void fetch_app_ticket(const void *pData, int cbData)
{
    EnterCriticalSection(&g_lock);
    load_config_once();
    uint16_t port = g_port;
    uint32_t appid = g_appid;
    g_app_ticket_len = 0;
    LeaveCriticalSection(&g_lock);

    if (port == 0) {
        proxy_log("RequestEncryptedAppTicket: bridge disabled (port=0), keeping the emulator's ticket");
        return;
    }
    if (cbData < 0 || cbData > MAX_APP_DATA || (cbData > 0 && !pData)) {
        proxy_log("RequestEncryptedAppTicket: can't pass %d bytes of data, keeping the emulator's ticket", cbData);
        return;
    }

    char path[2 * MAX_APP_DATA + 64];
    int n = appid ? snprintf(path, sizeof(path), "/appticket?appid=%u&data=", appid)
                  : snprintf(path, sizeof(path), "/appticket?data=");
    for (int i = 0; i < cbData; i++)
        n += snprintf(path + n, sizeof(path) - (size_t)n, "%02x", ((const uint8_t *)pData)[i]);

    uint8_t ticket[MAX_APP_TICKET];
    size_t len = 0;
    int status = bridge_http("POST", path, ticket, sizeof(ticket), &len, NULL);
    if (status == 200 && len > 0 && len <= sizeof(ticket)) {
        EnterCriticalSection(&g_lock);
        memcpy(g_app_ticket, ticket, len);
        g_app_ticket_len = len;
        LeaveCriticalSection(&g_lock);
        proxy_log("RequestEncryptedAppTicket: SUCCESS real Valve ticket len=%zu (data=%d)", len, cbData);
    } else {
        /* the bridge's own words say why, when it answered */
        proxy_log("RequestEncryptedAppTicket: bridge HTTP status=%d %.*s (falling back to gbe)", status,
                  status > 0 && len <= sizeof(ticket) ? (int)len : 0, (const char *)ticket);
    }
}

/* 1: the real ticket answers GetEncryptedAppTicket, with *result as what it returns. */
static int copy_app_ticket(void *pTicket, int cbMaxTicket, uint32_t *pcbTicket, uint8_t *result)
{
    EnterCriticalSection(&g_lock);
    size_t len = g_app_ticket_len;
    if (len) {
        *result = pTicket && cbMaxTicket > 0 && (size_t)cbMaxTicket >= len;
        if (*result) memcpy(pTicket, g_app_ticket, len);
        if (pcbTicket) *pcbTicket = (uint32_t)len;
    }
    LeaveCriticalSection(&g_lock);
    if (len) proxy_log("GetEncryptedAppTicket: real ticket len=%zu max=%d", len, cbMaxTicket);
    return len != 0;
}

static uint64_t hook_RequestEncryptedAppTicket(void *self, void *pData, int cbData)
{
    int idx = find_vtable_slot(self);
    FnRequestEncryptedAppTicket orig = (idx >= 0) ? g_orig_request_app[idx] : NULL;
    fetch_app_ticket(pData, cbData);
    return orig ? orig(self, pData, cbData) : 0;
}

static uint8_t hook_GetEncryptedAppTicket(void *self, void *pTicket, int cbMaxTicket, uint32_t *pcbTicket)
{
    uint8_t result = 0;
    if (copy_app_ticket(pTicket, cbMaxTicket, pcbTicket, &result)) return result;
    int idx = find_vtable_slot(self);
    FnGetEncryptedAppTicket orig = (idx >= 0) ? g_orig_get_app[idx] : NULL;
    return orig ? orig(self, pTicket, cbMaxTicket, pcbTicket) : 0;
}

/* version: the number in "SteamUser0NN" */
static void patch_isteamuser_vtable(void *iface, int version)
{
    if (!iface) return;
    EnterCriticalSection(&g_lock);
    void **vt = *(void ***)iface;
    if (!vt) { LeaveCriticalSection(&g_lock); return; }

    for (int i = 0; i < g_hooked_count; i++) {
        if (g_hooked_vtables[i] == vt) {
            LeaveCriticalSection(&g_lock);
            return;
        }
    }
    if (g_hooked_count >= 8) {
        LeaveCriticalSection(&g_lock);
        return;
    }

    int is_v23 = version >= 23;
    int logged_slot = 1;
    int get_slot = 13;
    int cancel_slot = is_v23 ? 17 : 16;
    /* RequestEncryptedAppTicket, with GetEncryptedAppTicket after it; older interfaces differ. */
    int app_slot = version >= 16 ? (is_v23 ? 21 : 20) : 0;
    int last_slot = app_slot ? app_slot + 1 : cancel_slot;

    DWORD old_prot = 0;
    if (VirtualProtect(&vt[logged_slot], (size_t)(last_slot - logged_slot + 1) * sizeof(void *),
                       PAGE_EXECUTE_READWRITE, &old_prot)) {
        int idx = g_hooked_count++;
        g_hooked_vtables[idx] = vt;
        g_orig_logged_on[idx] = (FnBLoggedOn)vt[logged_slot];
        g_orig_get4[idx] = (FnGetAuthSessionTicket4)vt[get_slot];
        g_orig_cancel[idx] = (FnCancelAuthTicket)vt[cancel_slot];
        g_vtable_is_v23[idx] = is_v23;
        vt[logged_slot] = (void *)hook_BLoggedOn;
        vt[get_slot] = (void *)hook_GetAuthSessionTicket;
        vt[cancel_slot] = (void *)hook_CancelAuthTicket;
        if (app_slot) {
            g_orig_request_app[idx] = (FnRequestEncryptedAppTicket)vt[app_slot];
            g_orig_get_app[idx] = (FnGetEncryptedAppTicket)vt[app_slot + 1];
            vt[app_slot] = (void *)hook_RequestEncryptedAppTicket;
            vt[app_slot + 1] = (void *)hook_GetEncryptedAppTicket;
        }
        VirtualProtect(&vt[logged_slot], (size_t)(last_slot - logged_slot + 1) * sizeof(void *),
                       old_prot, &old_prot);
        proxy_log("Patched ISteamUser vtable=%p (v=%d, logged=%d, get=%d, cancel=%d, appticket=%d)",
                  (void *)vt, version, logged_slot, get_slot, cancel_slot, app_slot);
    } else {
        proxy_log("VirtualProtect failed on ISteamUser vtable=%p (err=%lu)",
                  (void *)vt, (unsigned long)GetLastError());
    }
    LeaveCriticalSection(&g_lock);
}

static void *gbe_proc(const char *name)
{
    HMODULE m = get_gbe();
    if (!m) return NULL;
    union { FARPROC fp; void *vp; } u;
    u.fp = GetProcAddress(m, name);
    return u.vp;
}

/* ---- Intercepted Steamworks exports ---- */

__declspec(dllexport) void *SteamUser(void)
{
    FnSteamUser fn = (FnSteamUser)gbe_proc("SteamUser");
    void *u = fn ? fn() : NULL;
    patch_isteamuser_vtable(u, 23);
    return u;
}

__declspec(dllexport) void *SteamAPI_SteamUser_v023(void)
{
    FnSteamUser fn = (FnSteamUser)gbe_proc("SteamAPI_SteamUser_v023");
    void *u = fn ? fn() : NULL;
    patch_isteamuser_vtable(u, 23);
    return u;
}

__declspec(dllexport) void *SteamAPI_SteamUser_v022(void)
{
    FnSteamUser fn = (FnSteamUser)gbe_proc("SteamAPI_SteamUser_v022");
    void *u = fn ? fn() : NULL;
    patch_isteamuser_vtable(u, 22);
    return u;
}

__declspec(dllexport) void *SteamAPI_SteamUser_v021(void)
{
    FnSteamUser fn = (FnSteamUser)gbe_proc("SteamAPI_SteamUser_v021");
    void *u = fn ? fn() : NULL;
    patch_isteamuser_vtable(u, 21);
    return u;
}

__declspec(dllexport) void *SteamAPI_SteamUser_v020(void)
{
    FnSteamUser fn = (FnSteamUser)gbe_proc("SteamAPI_SteamUser_v020");
    void *u = fn ? fn() : NULL;
    patch_isteamuser_vtable(u, 20);
    return u;
}

__declspec(dllexport) void *SteamInternal_FindOrCreateUserInterface(HSteamUser hUser, const char *pszVersion)
{
    FnFindOrCreateUserInterface fn = (FnFindOrCreateUserInterface)gbe_proc("SteamInternal_FindOrCreateUserInterface");
    void *iface = fn ? fn(hUser, pszVersion) : NULL;
    if (iface && pszVersion && strncmp(pszVersion, "SteamUser0", 10) == 0) {
        int ver = atoi(pszVersion + 9);
        patch_isteamuser_vtable(iface, ver);
    }
    return iface;
}

__declspec(dllexport) void *SteamAPI_ISteamClient_GetISteamUser(void *self, HSteamUser hUser, HSteamPipe hPipe, const char *pszVersion)
{
    FnGetISteamUser fn = (FnGetISteamUser)gbe_proc("SteamAPI_ISteamClient_GetISteamUser");
    void *iface = fn ? fn(self, hUser, hPipe, pszVersion) : NULL;
    if (iface && pszVersion && strncmp(pszVersion, "SteamUser0", 10) == 0) {
        int ver = atoi(pszVersion + 9);
        patch_isteamuser_vtable(iface, ver);
    }
    return iface;
}

__declspec(dllexport) uint8_t SteamAPI_ISteamUser_BLoggedOn(void *self)
{
    EnterCriticalSection(&g_lock);
    load_config_once();
    uint16_t port = g_port;
    LeaveCriticalSection(&g_lock);
    if (port != 0) return 1;
    FnBLoggedOn fn = (FnBLoggedOn)gbe_proc("SteamAPI_ISteamUser_BLoggedOn");
    return fn ? fn(self) : 0;
}

__declspec(dllexport) HAuthTicket SteamAPI_ISteamUser_GetAuthSessionTicket(void *self, void *pTicket, int cbMaxTicket,
                                                                           uint32_t *pcbTicket, const void *pIdentity)
{
    FnGetAuthSessionTicket4 fn = (FnGetAuthSessionTicket4)gbe_proc("SteamAPI_ISteamUser_GetAuthSessionTicket");
    return common_get_ticket(self, fn, pTicket, cbMaxTicket, pcbTicket, pIdentity);
}

__declspec(dllexport) void SteamAPI_ISteamUser_CancelAuthTicket(void *self, HAuthTicket hAuthTicket)
{
    FnCancelAuthTicket fn = (FnCancelAuthTicket)gbe_proc("SteamAPI_ISteamUser_CancelAuthTicket");
    common_cancel_ticket(self, fn, hAuthTicket);
}

__declspec(dllexport) uint64_t SteamAPI_ISteamUser_RequestEncryptedAppTicket(void *self, void *pData, int cbData)
{
    FnRequestEncryptedAppTicket fn =
        (FnRequestEncryptedAppTicket)gbe_proc("SteamAPI_ISteamUser_RequestEncryptedAppTicket");
    fetch_app_ticket(pData, cbData);
    return fn ? fn(self, pData, cbData) : 0;
}

__declspec(dllexport) uint8_t SteamAPI_ISteamUser_GetEncryptedAppTicket(void *self, void *pTicket, int cbMaxTicket,
                                                                        uint32_t *pcbTicket)
{
    uint8_t result = 0;
    if (copy_app_ticket(pTicket, cbMaxTicket, pcbTicket, &result)) return result;
    FnGetEncryptedAppTicket fn = (FnGetEncryptedAppTicket)gbe_proc("SteamAPI_ISteamUser_GetEncryptedAppTicket");
    return fn ? fn(self, pTicket, cbMaxTicket, pcbTicket) : 0;
}

BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpReserved)
{
    (void)lpReserved;
    if (fdwReason == DLL_PROCESS_ATTACH) {
        g_self = hinstDLL;
        InitializeCriticalSection(&g_lock);
        DisableThreadLibraryCalls(hinstDLL);
    } else if (fdwReason == DLL_PROCESS_DETACH) {
        DeleteCriticalSection(&g_lock);
    }
    return TRUE;
}
