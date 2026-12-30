/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5: signing in to Steam (pc5_steam_store.h): IAuthenticationService over HTTPS (a QR code the
 * Steam app scans, or the account's name and its RSA-encrypted password with Steam Guard's code or
 * approval), the refresh token kept, the CM logon with it, and fresh access tokens through the CM
 * (never the Web API: that kills the sign-in). The device's identity comes from a random seed kept
 * on the console. After Playden's src/steam/backend/auth_client and cm_client
 * (https://github.com/leolobato/playden-ps5, GPL 3.0 or later, Copyright Playden contributors),
 * written again in C for PC5. */
#include "pc5_steam_base.h"
#include <errno.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static pthread_mutex_t session_lock = PTHREAD_MUTEX_INITIALIZER;

/* ---- the device ---- */

/* pc5/steam, made again when PC5 can't write in it. One another account made and closed to the
 * others (an older PC5 locked it to itself) is moved aside to pc5/steam-old-<time>, so the device
 * and the sign-in can be kept again (#1133). */
static void steam_folder_own(void)
{
    static pthread_mutex_t own_lock = PTHREAD_MUTEX_INITIALIZER;
    char dir[PC5_PATH], aside[PC5_PATH];
    pthread_mutex_lock(&own_lock);
    if (!pc5_format(dir, sizeof(dir), "%s/pc5/steam", steam_root) && pc5_is_dir(dir) && access(dir, W_OK | X_OK)) {
        int why = errno;
        if (pc5_format(aside, sizeof(aside), "%s/pc5/steam-old-%lld", steam_root, (long long)time(NULL)) ||
            rename(dir, aside)) {
            steam_say("PC5 Steam: %s can't be written (%s) or moved aside (%s)", dir, strerror(why), strerror(errno));
        } else {
            steam_say("PC5 Steam: %s couldn't be written (%s), moved aside to %s", dir, strerror(why), aside);
            pc5_mkdirs(dir);
        }
    }
    pthread_mutex_unlock(&own_lock);
}

/* The device's seed, saved in pc5/steam/device.txt. When it can't be saved, the one made is kept
 * for as long as PC5 runs, so a sign-in still starts (#1133). */
static int device_seed(char out[33])
{
    static pthread_mutex_t seed_lock = PTHREAD_MUTEX_INITIALIZER;
    static char unsaved[33];
    char path[PC5_PATH];
    Pc5Buf buf = { 0 };
    int result = 0;
    if (pc5_format(path, sizeof(path), "%s/pc5/steam/device.txt", steam_root)) return -1;
    steam_folder_own();
    pthread_mutex_lock(&seed_lock);
    if (!pc5_read_file(path, &buf, 256) && !pc5_buf_terminate(&buf) && buf.len >= 32) {
        memcpy(out, buf.data, 32);
        out[32] = 0;
    } else if (unsaved[0]) {
        memcpy(out, unsaved, 33);
    } else {
        uint8_t seed[16];
        if (steam_random(seed, sizeof(seed))) {
            steam_say("PC5 Steam device: no random numbers");
            result = -1;
        } else {
            steam_hex(seed, 16, out);
            out[32] = 0;
            errno = 0;
            if (steam_write_whole(path, out, 32)) {
                steam_say("PC5 Steam device: %s couldn't be saved (%s), kept until PC5 closes", path,
                          errno ? strerror(errno) : "unknown");
                memcpy(unsaved, out, 33);
            }
        }
    }
    pthread_mutex_unlock(&seed_lock);
    pc5_buf_free(&buf);
    return result;
}

uint32_t steam_login_id(void)
{
    char seed[33], text[64];
    Pc5Sha256 sha;
    uint8_t digest[32];
    if (device_seed(seed)) return 1;
    snprintf(text, sizeof(text), "login-id:%s", seed);
    pc5_sha256_init(&sha);
    pc5_sha256_update(&sha, text, strlen(text));
    pc5_sha256_final(&sha, digest);
    uint32_t id = (uint32_t)digest[0] << 24 | (uint32_t)digest[1] << 16 | (uint32_t)digest[2] << 8 | digest[3];
    return id ? id : 1;
}

int steam_machine_id(Pc5Buf *out)
{
    static const char *const keys[] = { "BB3", "FF2", "3B3" };
    char seed[33];
    out->len = 0;
    if (device_seed(seed)) return -1;
    if (pc5_buf_put(out, "\0MessageObject", 15)) return -1;
    for (int i = 0; i < 3; i++) {
        char text[64], hex[41];
        uint8_t digest[20];
        snprintf(text, sizeof(text), "%s:%s", keys[i], seed);
        steam_sha1(text, strlen(text), digest);
        steam_hex(digest, 20, hex);
        if (pc5_buf_put(out, "\x01", 1) || pc5_buf_put(out, keys[i], 4) || pc5_buf_put(out, hex, 41)) return -1;
    }
    return pc5_buf_put(out, "\x08\x08", 2);
}

static int device_details(Pc5Buf *out)
{
    Pc5Buf machine = { 0 };
    int failed = steam_machine_id(&machine) || pb_string(out, 1, "PC5 (PS5)") || pb_varint(out, 2, 1) ||
                 pb_int32(out, 3, 0) || pb_bytes(out, 6, machine.data, machine.len);
    pc5_buf_free(&machine);
    return failed ? -1 : 0;
}

/* ---- the saved sign-in ---- */

static int session_path(char *out, size_t size)
{
    return pc5_format(out, size, "%s/pc5/steam/session.txt", steam_root);
}

int steam_session(char *account, size_t account_size, char *refresh, size_t refresh_size, uint64_t *steamid)
{
    char path[PC5_PATH];
    Pc5Buf buf = { 0 };
    int result = -1;
    pthread_mutex_lock(&session_lock);
    if (!session_path(path, sizeof(path)) && !pc5_read_file(path, &buf, 16384) && !pc5_buf_terminate(&buf)) {
        char *lines[3] = { 0 }, *at = (char *)buf.data;
        for (int i = 0; i < 3 && at; i++) {
            char *end = strchr(at, '\n');
            if (end) *end++ = 0;
            lines[i] = at;
            at = end;
        }
        if (lines[0] && lines[1] && lines[2] && lines[0][0] && lines[2][0]) {
            pc5_copy(account, account_size, lines[0]);
            if (steamid) *steamid = strtoull(lines[1], NULL, 10);
            pc5_copy(refresh, refresh_size, lines[2]);
            result = 0;
        }
        memset(buf.data, 0, buf.len);
    }
    pthread_mutex_unlock(&session_lock);
    pc5_buf_free(&buf);
    return result;
}

static int session_save(const char *account, uint64_t steamid, const char *refresh)
{
    char path[PC5_PATH], dir[PC5_PATH];
    Pc5Buf buf = { 0 };
    int failed;
    steam_folder_own();
    pthread_mutex_lock(&session_lock);
    errno = 0;
    failed = session_path(path, sizeof(path)) || pc5_format(dir, sizeof(dir), "%s/pc5/steam", steam_root) || pc5_mkdirs(dir) ||
             pc5_buf_printf(&buf, "%s\n%llu\n%s\n", account, (unsigned long long)steamid, refresh) ||
             steam_write_whole(path, buf.data, buf.len);
    /* Only the file is closed to the others: the folder stays open as every folder PC5 makes, so
     * a PC5 under another account can still replace it (#1133). */
    if (!failed) chmod(path, 0600);
    else steam_say("PC5 Steam: the sign-in couldn't be saved in %s (%s)", path, errno ? strerror(errno) : "unknown");
    pthread_mutex_unlock(&session_lock);
    if (buf.data) memset(buf.data, 0, buf.len);
    pc5_buf_free(&buf);
    return failed ? -1 : 0;
}

int pc5_steam_signed_in(char *name, size_t size)
{
    char account[PC5_NAME], refresh[4200];
    int in = !steam_session(account, sizeof(account), refresh, sizeof(refresh), NULL);
    memset(refresh, 0, sizeof(refresh));
    if (name) pc5_copy(name, size, in ? account : "");
    return in;
}

void pc5_steam_sign_out(void)
{
    char path[PC5_PATH];
    pthread_mutex_lock(&session_lock);
    if (!session_path(path, sizeof(path))) unlink(path);
    if (!pc5_format(path, sizeof(path), "%s/pc5/steam/packages.txt", steam_root)) unlink(path);   /* the account's */
    pthread_mutex_unlock(&session_lock);
    steam_say("PC5 Steam signed out");
}

/* A JWT's claims: its SteamID (sub) and its end (exp). 0, or -1. */
static int token_claims(const char *token, uint64_t *steamid, int64_t *expires)
{
    const char *dot1 = strchr(token, '.'), *dot2 = dot1 ? strchr(dot1 + 1, '.') : NULL;
    uint8_t payload[2048];
    if (!dot2) return -1;
    long n = steam_unbase64url(dot1 + 1, (size_t)(dot2 - dot1 - 1), payload, sizeof(payload) - 1);
    if (n <= 0) return -1;
    payload[n] = 0;
    Pc5Json json = { 0 };
    char sub[32];
    if (pc5_json_parse(&json, (char *)payload, (size_t)n, 256)) return -1;
    uint32_t s = pc5_json_get(&json, 0, "sub");
    int bad = !s || pc5_json_text(&json, s, sub, sizeof(sub));
    double exp = pc5_json_number(&json, pc5_json_get(&json, 0, "exp"), 0);
    pc5_json_free(&json);
    if (bad || exp <= 0) return -1;
    *steamid = strtoull(sub, NULL, 10);
    *expires = (int64_t)exp;
    return *steamid ? 0 : -1;
}

/* ---- IAuthenticationService ---- */

/* 0 an answer (resp, *eresult Steam's), -1 no answer or one that can't be taken (why in error). */
static int auth_call(int get, const char *method, const Pc5Buf *request, Pc5Buf *resp, int *eresult, char *error,
                     size_t size)
{
    char *b64 = NULL, *form = NULL, url[1200], header[32];
    size_t b64_size = (request->len + 2) / 3 * 4 + 1;
    int status = 0, result = -1, r_done = -1;
    header[0] = 0;
    if (!steam_net.request || !(b64 = pc5_alloc(b64_size)) || !(form = pc5_alloc(b64_size * 3 + 64)) ||
        steam_base64(request->data ? request->data : (const uint8_t *)"", request->len, b64, b64_size))
        goto out;
    size_t at = (size_t)sprintf(form, "input_protobuf_encoded=");
    for (const char *p = b64; *p; p++)
        at += (size_t)(*p == '+' ? sprintf(form + at, "%%2B") : *p == '/' ? sprintf(form + at, "%%2F")
                                                         : *p == '=' ? sprintf(form + at, "%%3D") : sprintf(form + at, "%c", *p));
    resp->len = 0;
    int r;
    if (get) {
        char *full = pc5_alloc(strlen(form) + 200);
        if (!full) goto out;
        sprintf(full, "https://api.steampowered.com/IAuthenticationService/%s/v1/?%s", method, form);
        r = steam_net.request(steam_net.context, "GET", full, NULL, NULL, 0, resp, 64 * 1024, &status, "X-EResult", header,
                              sizeof(header));
        pc5_free(full);
        r_done = r;
    } else {
        snprintf(url, sizeof(url), "https://api.steampowered.com/IAuthenticationService/%s/v1/", method);
        r = steam_net.request(steam_net.context, "POST", url, "application/x-www-form-urlencoded", form, strlen(form), resp,
                              64 * 1024, &status, "X-EResult", header, sizeof(header));
        r_done = r;
    }
    if (r || status == 429 || status >= 500) {
        snprintf(error, size, "%s", "Steam didn't answer. Check the internet connection and try again.");
        goto out;
    }
    if (status == 401 || status == 403) {
        snprintf(error, size, "%s", "Steam refused the sign-in.");
        goto out;
    }
    if (status != 200 || header[0] == 1) {
        snprintf(error, size, "Steam's answer couldn't be read (%d).", status);
        goto out;
    }
    *eresult = header[0] ? atoi(header) : 1;
    result = 0;
out:
    if (result)
        steam_say("PC5 Steam sign-in %s failed: request=%d status=%d eresult=%s", method, r_done, status,
                  header[0] ? header : "-");
    else if (*eresult != 1)
        steam_say("PC5 Steam sign-in %s: eresult=%d", method, *eresult);
    if (form) memset(form, 0, strlen(form));
    pc5_free(form);
    if (b64) memset(b64, 0, b64_size);
    pc5_free(b64);
    return result;
}

/* ---- a sign-in, on its thread ---- */

struct Pc5SteamSignin {
    pthread_t thread;
    int started;
    pthread_mutex_t lock;
    volatile int cancel;
    int qr;
    char account[PC5_NAME];
    char password[512];
    Pc5SteamSigninStatus status;
    char code[32];
    int code_ready;
};

static void set_state(Pc5SteamSignin *s, Pc5SteamSigninState state, const char *error)
{
    pthread_mutex_lock(&s->lock);
    s->status.state = state;
    if (error) pc5_copy(s->status.error, sizeof(s->status.error), error);
    pthread_mutex_unlock(&s->lock);
}

/* The sign-in's last steps: Steam's tokens checked and kept. */
static int finish(Pc5SteamSignin *s, const char *refresh, const char *account, uint64_t expect_steamid)
{
    uint64_t steamid = 0;
    int64_t expires = 0;
    if (token_claims(refresh, &steamid, &expires) || expires <= (int64_t)time(NULL) ||
        (expect_steamid && steamid != expect_steamid) || !account[0]) {
        set_state(s, PC5_STEAM_SIGNIN_FAILED, "Steam's sign-in couldn't be read. Try again.");
        return -1;
    }
    if (session_save(account, steamid, refresh)) {
        set_state(s, PC5_STEAM_SIGNIN_FAILED, "The console couldn't keep the sign-in.");
        return -1;
    }
    pthread_mutex_lock(&s->lock);
    pc5_copy(s->status.name, sizeof(s->status.name), account);
    s->status.state = PC5_STEAM_SIGNIN_DONE;
    pthread_mutex_unlock(&s->lock);
    steam_say("PC5 Steam signed in");
    return 0;
}

/* Polls Steam until the sign-in is approved: 0 with refresh and account, -1. */
static int poll_until(Pc5SteamSignin *s, uint64_t *client_id, const uint8_t *request_id, size_t request_size, double interval,
                      int deadline_s, char *refresh, size_t refresh_size, char *account, size_t account_size, int qr)
{
    time_t until = time(NULL) + deadline_s;
    char error[PC5_ERROR];
    int wait_ms = (int)(interval > 1.0 ? interval * 1000 + 999 : 1000);
    while (time(NULL) < until) {
        if (steam_sleep_ms(wait_ms, &s->cancel)) return -1;
        pthread_mutex_lock(&s->lock);
        int typing = s->status.state == PC5_STEAM_SIGNIN_CODE;
        pthread_mutex_unlock(&s->lock);
        if (typing) continue;   /* waiting for a code: Steam isn't asked meanwhile */
        Pc5Buf req = { 0 }, resp = { 0 };
        int eresult = 0;
        int failed = pb_varint(&req, 1, *client_id) || pb_bytes(&req, 2, request_id, request_size) ||
                     auth_call(0, "PollAuthSessionStatus", &req, &resp, &eresult, error, sizeof(error));
        pc5_buf_free(&req);
        if (failed) { pc5_buf_free(&resp); continue; }   /* a missed poll is tried again */
        if (eresult != 1) {
            pc5_buf_free(&resp);
            set_state(s, PC5_STEAM_SIGNIN_FAILED, eresult == 9 || eresult == 27 ? "The sign-in timed out. Try again."
                                                                                 : "Steam refused the sign-in.");
            return -1;
        }
        PbReader r;
        PbField f;
        pb_reader(&r, resp.data, resp.len);
        refresh[0] = 0;
        while (pb_next(&r, &f) > 0) {
            if (f.field == 1 && f.wire == 0 && f.value) *client_id = f.value;
            else if (f.field == 2 && f.wire == 2 && qr && f.size < 512) {
                pthread_mutex_lock(&s->lock);
                memcpy(s->status.qr_url, f.data, f.size);
                s->status.qr_url[f.size] = 0;
                pthread_mutex_unlock(&s->lock);
            } else if (f.field == 3 && f.wire == 2 && f.size < refresh_size) {
                memcpy(refresh, f.data, f.size);
                refresh[f.size] = 0;
            } else if (f.field == 6 && f.wire == 2 && f.size < account_size) {
                memcpy(account, f.data, f.size);
                account[f.size] = 0;
            }
        }
        if (resp.data) memset(resp.data, 0, resp.len);
        pc5_buf_free(&resp);
        if (refresh[0]) return 0;
    }
    set_state(s, PC5_STEAM_SIGNIN_FAILED, "The sign-in timed out. Try again.");
    return -1;
}

static void *qr_main(void *arg)
{
    Pc5SteamSignin *s = arg;
    Pc5Buf req = { 0 }, details = { 0 }, resp = { 0 };
    char error[PC5_ERROR], refresh[4200] = "", account[PC5_NAME] = "";
    uint64_t client_id = 0;
    uint8_t request_id[1024];
    size_t request_size = 0;
    double interval = 5;
    int eresult = 0;
    if (device_details(&details) || pb_string(&req, 1, "PC5 (PS5)") || pb_varint(&req, 2, 1) ||
        pb_bytes(&req, 3, details.data, details.len) || pb_string(&req, 4, "Client") ||
        auth_call(0, "BeginAuthSessionViaQR", &req, &resp, &eresult, error, sizeof(error))) {
        if (!error[0]) steam_say("PC5 Steam sign-in (QR) couldn't start: the device's details or the request");
        set_state(s, PC5_STEAM_SIGNIN_FAILED, error[0] ? error : "Steam's sign-in couldn't start.");
        goto out;
    }
    if (eresult != 1) {
        snprintf(error, sizeof(error), "Steam refused to start a sign-in (%d).", eresult);
        set_state(s, PC5_STEAM_SIGNIN_FAILED, error);
        goto out;
    }
    PbReader r;
    PbField f;
    char url[512] = "";
    pb_reader(&r, resp.data, resp.len);
    while (pb_next(&r, &f) > 0) {
        if (f.field == 1 && f.wire == 0) client_id = f.value;
        else if (f.field == 2 && f.wire == 2 && f.size < sizeof(url)) { memcpy(url, f.data, f.size); url[f.size] = 0; }
        else if (f.field == 3 && f.wire == 2 && f.size <= sizeof(request_id)) { memcpy(request_id, f.data, f.size); request_size = f.size; }
        else if (f.field == 4 && f.wire == 5) { float v; uint32_t bits = (uint32_t)f.value; memcpy(&v, &bits, 4); interval = v; }
    }
    if (!client_id || !request_size || strncmp(url, "https://s.team/q/", 17) || !(interval > 0 && interval < 60)) {
        set_state(s, PC5_STEAM_SIGNIN_FAILED, "Steam's sign-in couldn't be read.");
        goto out;
    }
    pthread_mutex_lock(&s->lock);
    pc5_copy(s->status.qr_url, sizeof(s->status.qr_url), url);
    s->status.state = PC5_STEAM_SIGNIN_QR;
    pthread_mutex_unlock(&s->lock);
    if (!poll_until(s, &client_id, request_id, request_size, interval, 300, refresh, sizeof(refresh), account,
                    sizeof(account), 1)) {
        set_state(s, PC5_STEAM_SIGNIN_WORKING, NULL);
        finish(s, refresh, account, 0);
    }
out:
    memset(refresh, 0, sizeof(refresh));
    pc5_buf_free(&req);
    pc5_buf_free(&details);
    pc5_buf_free(&resp);
    return NULL;
}

static void *password_main(void *arg)
{
    Pc5SteamSignin *s = arg;
    Pc5Buf req = { 0 }, resp = { 0 }, details = { 0 };
    char error[PC5_ERROR] = "", modulus[1100] = "", exponent[32] = "", encrypted[1100], refresh[4200] = "",
         account[PC5_NAME] = "";
    uint64_t timestamp = 0, client_id = 0, steamid = 0;
    uint8_t request_id[1024];
    size_t request_size = 0;
    double interval = 5;
    int eresult = 0, kinds = 0;
    PbReader r;
    PbField f;
    /* the account's public key */
    if (pb_string(&req, 1, s->account) || auth_call(1, "GetPasswordRSAPublicKey", &req, &resp, &eresult, error, sizeof(error)) ||
        eresult != 1) {
        set_state(s, PC5_STEAM_SIGNIN_FAILED, eresult == 5 || eresult == 15 ? "Steam doesn't know that account." : error[0] ? error : "Steam refused the sign-in.");
        goto out;
    }
    pb_reader(&r, resp.data, resp.len);
    while (pb_next(&r, &f) > 0) {
        if (f.field == 1 && f.wire == 2 && f.size < sizeof(modulus)) { memcpy(modulus, f.data, f.size); modulus[f.size] = 0; }
        else if (f.field == 2 && f.wire == 2 && f.size < sizeof(exponent)) { memcpy(exponent, f.data, f.size); exponent[f.size] = 0; }
        else if (f.field == 3 && f.wire == 0) timestamp = f.value;
    }
    int bad = !timestamp || steam_rsa_encrypt(modulus, exponent, s->password, encrypted, sizeof(encrypted));
    memset(s->password, 0, sizeof(s->password));
    if (bad) {
        set_state(s, PC5_STEAM_SIGNIN_FAILED, "The password couldn't be sent safely. Try again.");
        goto out;
    }
    req.len = 0;
    if (device_details(&details) || pb_string(&req, 1, "PC5 (PS5)") || pb_string(&req, 2, s->account) ||
        pb_string(&req, 3, encrypted) || pb_varint(&req, 4, timestamp) || pb_varint(&req, 5, 1) || pb_varint(&req, 6, 1) ||
        pb_varint(&req, 7, 1) || pb_string(&req, 8, "Client") || pb_bytes(&req, 9, details.data, details.len) ||
        auth_call(0, "BeginAuthSessionViaCredentials", &req, &resp, &eresult, error, sizeof(error))) {
        memset(encrypted, 0, sizeof(encrypted));
        if (!error[0]) steam_say("PC5 Steam sign-in (password) couldn't start: the device's details or the request");
        set_state(s, PC5_STEAM_SIGNIN_FAILED, error[0] ? error : "Steam's sign-in couldn't start.");
        goto out;
    }
    memset(encrypted, 0, sizeof(encrypted));
    if (eresult != 1) {
        set_state(s, PC5_STEAM_SIGNIN_FAILED, eresult == 5 ? "The account name or password is wrong."
                                              : eresult == 84 ? "Steam says too many sign-ins were tried. Wait a while and try again."
                                                              : "Steam refused the sign-in.");
        goto out;
    }
    pb_reader(&r, resp.data, resp.len);
    while (pb_next(&r, &f) > 0) {
        if (f.field == 1 && f.wire == 0) client_id = f.value;
        else if (f.field == 2 && f.wire == 2 && f.size <= sizeof(request_id)) { memcpy(request_id, f.data, f.size); request_size = f.size; }
        else if (f.field == 3 && f.wire == 5) { float v; uint32_t bits = (uint32_t)f.value; memcpy(&v, &bits, 4); interval = v; }
        else if (f.field == 5 && f.wire == 0) steamid = f.value;
        else if (f.field == 4 && f.wire == 2) {
            PbReader c;
            PbField g;
            pb_reader(&c, f.data, f.size);
            int type = 0;
            char message[128] = "";
            while (pb_next(&c, &g) > 0) {
                if (g.field == 1 && g.wire == 0) type = (int)g.value;
                if (g.field == 2 && g.wire == 2 && g.size < sizeof(message)) { memcpy(message, g.data, g.size); message[g.size] = 0; }
            }
            if (type >= 1 && type <= 7) kinds |= 1 << type;
            if (type == 2 || type == 5) {
                pthread_mutex_lock(&s->lock);
                pc5_copy(s->status.email_domain, sizeof(s->status.email_domain), message);
                pthread_mutex_unlock(&s->lock);
            }
        }
    }
    if (!client_id || !request_size || !steamid) {
        set_state(s, PC5_STEAM_SIGNIN_FAILED, "Steam's sign-in couldn't be read.");
        goto out;
    }
    pthread_mutex_lock(&s->lock);
    s->status.code_allowed = (kinds & ((1 << 2) | (1 << 3))) != 0;
    s->status.guard_email = !(kinds & (1 << 3)) && (kinds & (1 << 2));
    if (!kinds || (kinds & (1 << 1))) s->status.state = PC5_STEAM_SIGNIN_WORKING;
    else if (kinds & ((1 << 4) | (1 << 5))) s->status.state = PC5_STEAM_SIGNIN_APPROVE;
    else if (s->status.code_allowed) s->status.state = PC5_STEAM_SIGNIN_CODE;
    else s->status.state = PC5_STEAM_SIGNIN_FAILED;
    int failed_guard = s->status.state == PC5_STEAM_SIGNIN_FAILED;
    pthread_mutex_unlock(&s->lock);
    if (failed_guard) {
        set_state(s, PC5_STEAM_SIGNIN_FAILED, "This account's Steam Guard asks for something PC5 can't do.");
        goto out;
    }
    /* codes the player types, while Steam is polled for an approval (when there is one) */
    time_t until = time(NULL) + 600;
    int wait_ms = (int)(interval > 1.0 ? interval * 1000 + 999 : 1000);
    while (time(NULL) < until && !s->cancel) {
        char code[32] = "";
        pthread_mutex_lock(&s->lock);
        if (s->code_ready) {
            pc5_copy(code, sizeof(code), s->code);
            s->code_ready = 0;
        }
        Pc5SteamSigninState state = s->status.state;
        pthread_mutex_unlock(&s->lock);
        if (code[0]) {
            Pc5Buf creq = { 0 }, cresp = { 0 };
            int er = 0;
            int type = (kinds & (1 << 3)) ? 3 : 2;
            if (!pb_varint(&creq, 1, client_id) && !pb_fixed64(&creq, 2, steamid) && !pb_string(&creq, 3, code) &&
                !pb_varint(&creq, 4, (uint64_t)type) &&
                !auth_call(0, "UpdateAuthSessionWithSteamGuardCode", &creq, &cresp, &er, error, sizeof(error))) {
                pthread_mutex_lock(&s->lock);
                if (er == 1 || er == 29) {
                    s->status.wrong_code = 0;
                    s->status.state = PC5_STEAM_SIGNIN_WORKING;
                } else {
                    s->status.wrong_code = 1;
                }
                pthread_mutex_unlock(&s->lock);
            }
            pc5_buf_free(&creq);
            pc5_buf_free(&cresp);
            continue;
        }
        if (state == PC5_STEAM_SIGNIN_CODE) {
            if (steam_sleep_ms(250, &s->cancel)) break;
            continue;
        }
        if (!poll_until(s, &client_id, request_id, request_size, interval, wait_ms / 1000 + 1, refresh, sizeof(refresh),
                        account, sizeof(account), 0)) {
            set_state(s, PC5_STEAM_SIGNIN_WORKING, NULL);
            finish(s, refresh, account[0] ? account : s->account, steamid);
            goto out;
        }
        pthread_mutex_lock(&s->lock);
        if (s->status.state == PC5_STEAM_SIGNIN_FAILED && !strstr(s->status.error, "refused")) {
            /* a poll's window ending isn't the end of the sign-in */
            s->status.state = state;
            s->status.error[0] = 0;
        }
        int ended = s->status.state == PC5_STEAM_SIGNIN_FAILED;
        pthread_mutex_unlock(&s->lock);
        if (ended) goto out;
    }
    if (!s->cancel) set_state(s, PC5_STEAM_SIGNIN_FAILED, "The sign-in timed out. Try again.");
out:
    memset(refresh, 0, sizeof(refresh));
    memset(s->password, 0, sizeof(s->password));
    pc5_buf_free(&req);
    pc5_buf_free(&resp);
    pc5_buf_free(&details);
    return NULL;
}

static Pc5SteamSignin *signin_new(char *error, size_t size)
{
    Pc5SteamSignin *s = pc5_alloc(sizeof(Pc5SteamSignin));
    if (!s) {
        snprintf(error, size, "%s", "Out of memory.");
        return NULL;
    }
    pthread_mutex_init(&s->lock, NULL);
    s->status.state = PC5_STEAM_SIGNIN_WORKING;
    return s;
}

Pc5SteamSignin *pc5_steam_signin_qr(char *error, size_t size)
{
    Pc5SteamSignin *s = signin_new(error, size);
    if (!s) return NULL;
    s->qr = 1;
    if (pc5_thread_start(&s->thread, qr_main, s, 0)) {
        snprintf(error, size, "%s", "PC5 couldn't start the sign-in.");
        pthread_mutex_destroy(&s->lock);
        pc5_free(s);
        return NULL;
    }
    s->started = 1;
    return s;
}

Pc5SteamSignin *pc5_steam_signin_password(const char *account, char *password, char *error, size_t size)
{
    Pc5SteamSignin *s = signin_new(error, size);
    if (!s) {
        memset(password, 0, strlen(password));
        return NULL;
    }
    pc5_copy(s->account, sizeof(s->account), account);
    pc5_copy(s->password, sizeof(s->password), password);
    memset(password, 0, strlen(password));
    if (pc5_thread_start(&s->thread, password_main, s, 0)) {
        snprintf(error, size, "%s", "PC5 couldn't start the sign-in.");
        memset(s->password, 0, sizeof(s->password));
        pthread_mutex_destroy(&s->lock);
        pc5_free(s);
        return NULL;
    }
    s->started = 1;
    return s;
}

void pc5_steam_signin_status(Pc5SteamSignin *s, Pc5SteamSigninStatus *status)
{
    memset(status, 0, sizeof(*status));
    if (!s) return;
    pthread_mutex_lock(&s->lock);
    *status = s->status;
    pthread_mutex_unlock(&s->lock);
}

void pc5_steam_signin_code(Pc5SteamSignin *s, const char *code)
{
    if (!s || !code || !code[0] || strlen(code) > 16) return;
    pthread_mutex_lock(&s->lock);
    pc5_copy(s->code, sizeof(s->code), code);
    s->code_ready = 1;
    s->status.wrong_code = 0;
    pthread_mutex_unlock(&s->lock);
}

void pc5_steam_signin_end(Pc5SteamSignin *s)
{
    if (!s) return;
    s->cancel = 1;
    if (s->started) pthread_join(s->thread, NULL);
    memset(s->password, 0, sizeof(s->password));
    pthread_mutex_destroy(&s->lock);
    pc5_free(s);
}

/* ---- the CM, logged on ---- */

Cm *steam_connect(volatile int *cancel, char *error, size_t size, int *signed_out)
{
    char account[PC5_NAME], refresh[4200];
    uint64_t steamid = 0;
    if (signed_out) *signed_out = 0;
    if (steam_session(account, sizeof(account), refresh, sizeof(refresh), &steamid)) {
        if (signed_out) *signed_out = 1;
        snprintf(error, size, "%s", "Sign in to Steam first.");
        return NULL;
    }
    int64_t expires = 0;
    uint64_t token_steamid = 0;
    if (token_claims(refresh, &token_steamid, &expires) || expires <= (int64_t)time(NULL)) {
        memset(refresh, 0, sizeof(refresh));
        pc5_steam_sign_out();
        if (signed_out) *signed_out = 1;
        snprintf(error, size, "%s", "The Steam sign-in has run out. Sign in to Steam again.");
        return NULL;
    }
    Cm *cm = cm_open(cancel, error, size);
    if (!cm) {
        memset(refresh, 0, sizeof(refresh));
        return NULL;
    }
    int r = cm_logon(cm, account, refresh, error, size);
    memset(refresh, 0, sizeof(refresh));
    if (r) {
        cm_close(cm);
        if (r > 0) {
            pc5_steam_sign_out();
            if (signed_out) *signed_out = 1;
        }
        return NULL;
    }
    return cm;
}

typedef struct TokenAnswer {
    char access[4200], refresh[4200];
} TokenAnswer;

static int token_answer(void *context, const uint8_t *body, size_t size)
{
    TokenAnswer *t = context;
    PbReader r;
    PbField f;
    pb_reader(&r, body, size);
    while (pb_next(&r, &f) > 0) {
        if (f.field == 1 && f.wire == 2 && f.size < sizeof(t->access)) { memcpy(t->access, f.data, f.size); t->access[f.size] = 0; }
        if (f.field == 2 && f.wire == 2 && f.size < sizeof(t->refresh)) { memcpy(t->refresh, f.data, f.size); t->refresh[f.size] = 0; }
    }
    return 1;
}

int steam_access_token(Cm *cm, char *out, size_t size, char *error, size_t error_size)
{
    char account[PC5_NAME], refresh[4200];
    uint64_t steamid = 0;
    TokenAnswer *t = pc5_alloc(sizeof(TokenAnswer));
    Pc5Buf body = { 0 };
    int eresult = 0, result = -1;
    if (!t || steam_session(account, sizeof(account), refresh, sizeof(refresh), &steamid)) {
        snprintf(error, error_size, "%s", "Sign in to Steam first.");
        goto out;
    }
    if (pb_string(&body, 1, refresh) || pb_fixed64(&body, 2, cm_steamid(cm)) || pb_varint(&body, 3, 0) ||
        cm_job(cm, EMSG_SERVICE_CALL, "Authentication.GenerateAccessTokenForApp#1", &body, token_answer, t, &eresult, 20000) ||
        eresult != 1 || !t->access[0]) {
        snprintf(error, error_size, "%s", "Steam didn't give PC5 access to the account. Try again later.");
        goto out;
    }
    if (t->refresh[0]) session_save(account, steamid, t->refresh);   /* Steam turned it over */
    result = pc5_format(out, size, "%s", t->access);
out:
    if (body.data) memset(body.data, 0, body.len);
    pc5_buf_free(&body);
    memset(refresh, 0, sizeof(refresh));
    if (t) memset(t, 0, sizeof(TokenAnswer));
    pc5_free(t);
    return result;
}
