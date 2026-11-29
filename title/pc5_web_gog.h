/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5's web page: signing in to GOG from a phone (pc5_gog.h). GOG's login needs a browser, so PC5
 * shows a QR code of http://<console>:8125/gog/<token>: that page opens GOG's login, and the
 * player pastes the address GOG lands on (https://embed.gog.com/on_login_success?...&code=...)
 * back into it. The token is good for ten minutes and one sign-in, like the phone's uploads'.
 * Included by pc5_web.c only. */
#include "pc5_gog.h"

static struct {
    int active, state;                /* state: 0 waiting, 1 signed in, -1 failed (error) */
    char token[33];
    uint64_t expires;
    int busy;
    char name[PC5_NAME], error[PC5_ERROR];
} gog_web;

int pc5_web_gog_begin(char *url, size_t size)
{
    uint8_t bytes[16];
    if (!web.running || !phone.random || phone.random(bytes, sizeof(bytes)) || web.address[0] == ':') return -1;
    pthread_mutex_lock(&web.lock);
    for (int i = 0; i < 16; ++i) snprintf(gog_web.token + i * 2, 3, "%02x", bytes[i]);
    gog_web.expires = now_ms() + 10 * 60 * 1000;
    gog_web.active = 1;
    gog_web.state = 0;
    gog_web.busy = 0;
    gog_web.name[0] = gog_web.error[0] = 0;
    int failed = pc5_format(url, size, "http://%s/gog/%s", web.address, gog_web.token);
    if (failed) gog_web.active = 0;
    pthread_mutex_unlock(&web.lock);
    return failed ? -1 : 0;
}

int pc5_web_gog_state(char *text, size_t size)
{
    pthread_mutex_lock(&web.lock);
    int state = gog_web.state;
    if (text) pc5_copy(text, size, state > 0 ? gog_web.name : gog_web.error);
    if (state <= 0 && gog_web.active && now_ms() >= gog_web.expires) {
        state = -1;
        if (text) pc5_copy(text, size, "The sign-in page has expired. Open a new QR code.");
    }
    pthread_mutex_unlock(&web.lock);
    return state;
}

void pc5_web_gog_end(void)
{
    pthread_mutex_lock(&web.lock);
    gog_web.active = 0;
    memset(gog_web.token, 0, sizeof(gog_web.token));
    pthread_mutex_unlock(&web.lock);
}

static int gog_alive(const char *token)
{
    pthread_mutex_lock(&web.lock);
    int ok = gog_web.active && now_ms() < gog_web.expires && strlen(token) == 32 && !strcmp(token, gog_web.token);
    pthread_mutex_unlock(&web.lock);
    return ok;
}

static void gog_answer(Conn *c, const char *rest)
{
    char token[33];
    if (strlen(rest) != 32) { respond_text(c, 404, "Expired link. Open a new QR code on PC5."); return; }
    memcpy(token, rest, 33);
    if (!gog_alive(token)) { respond_text(c, 404, "Expired link. Open a new QR code on PC5."); return; }
    if (!strcmp(c->method, "GET")) {
        static const char page[] =
            "<!doctype html><html><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
            "<meta name=referrer content=no-referrer><title>PC5: sign in to GOG</title><style>:root{color-scheme:dark}"
            "body{font:18px system-ui;background:#101b30;color:#edf4ff;max-width:640px;margin:32px auto;padding:20px}"
            "a.button,button{display:inline-block;font:inherit;margin:12px 0;padding:12px 18px;border-radius:10px;border:0;"
            "background:#185f91;color:#fff;text-decoration:none}textarea{width:100%;height:110px;font:15px monospace;"
            "background:#102139;color:inherit;border:1px solid #48698c;border-radius:10px;padding:10px;box-sizing:border-box}"
            "ol{padding-left:22px}li{margin:10px 0}</style><h1>PC5</h1><h2>Sign in to GOG</h2><ol>"
            "<li><a class=button target=_blank rel='noopener noreferrer' href='" PC5_GOG_LOGIN_URL "'>Open GOG sign-in</a></li>"
            "<li>Sign in to GOG there. GOG then shows a page whose address starts with "
            "<b>https://embed.gog.com/on_login_success</b>.</li>"
            "<li>Copy that page's whole address, paste it here and send it.</li></ol>"
            "<textarea id=address placeholder='https://embed.gog.com/on_login_success?origin=client&amp;code=...'></textarea>"
            "<br><button id=send>Send to PC5</button><p id=status></p><script>"
            "const s=document.getElementById('status'),b=document.getElementById('send');"
            "b.onclick=()=>{b.disabled=true;s.textContent='Signing in…';fetch(location.pathname,{method:'POST',"
            "headers:{'Content-Type':'text/plain'},body:document.getElementById('address').value}).then(r=>r.text()"
            ".then(t=>{s.textContent=t;b.disabled=r.status===200})).catch(()=>{s.textContent='Connection failed.';"
            "b.disabled=false})};</script></html>";
        if (send_head(c, 200, "text/html; charset=utf-8", sizeof(page) - 1, "Cache-Control: no-store\r\nReferrer-Policy: no-referrer\r\n"))
            return;
        send_all(c->sock, page, sizeof(page) - 1);
        return;
    }
    if (strcmp(c->method, "POST")) { respond_text(c, 405, "Not here"); return; }
    Pc5Buf body = { 0 };
    char code[1100], error[PC5_ERROR], name[PC5_NAME];
    if (read_small_body(c, 4096, &body)) { pc5_buf_free(&body); return; }
    int bad = pc5_gog_code_from_paste((char *)body.data, code, sizeof(code));
    memset(body.data, 0, body.len);
    pc5_buf_free(&body);
    if (bad) {
        respond_text(c, 422, "That isn't the address GOG shows after signing in (it starts with https://embed.gog.com/on_login_success). Copy it again.");
        return;
    }
    pthread_mutex_lock(&web.lock);
    int busy = gog_web.busy;
    gog_web.busy = 1;
    pthread_mutex_unlock(&web.lock);
    if (busy) { respond_text(c, 409, "PC5 is signing in already. Wait a moment."); return; }
    int failed = pc5_gog_sign_in(code, error, sizeof(error));
    memset(code, 0, sizeof(code));
    pthread_mutex_lock(&web.lock);
    gog_web.busy = 0;
    if (!failed) {
        pc5_gog_signed_in(name, sizeof(name));
        gog_web.state = 1;
        pc5_copy(gog_web.name, sizeof(gog_web.name), name);
        gog_web.active = 0;    /* one sign-in */
    } else {
        gog_web.state = -1;
        pc5_copy(gog_web.error, sizeof(gog_web.error), error);
    }
    pthread_mutex_unlock(&web.lock);
    if (!failed) respond_text(c, 200, "Signed in. You can close this page: PC5 shows your GOG games now.");
    else respond_text(c, 422, error);
}
