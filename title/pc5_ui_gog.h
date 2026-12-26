/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5's screens for GOG (pc5_gog.h): Game maintenance › GOG games. Signing in (a QR code of PC5's
 * web page, where the player pastes the address GOG shows after its login), the account's
 * games, a game's download into PC5's INSTALL folder (from where PC5's own install takes it) and
 * an installed game's update. The library loads and the download runs on threads of their own;
 * leaving the screens doesn't stop a download. Included at the end of pc5_ui.c only. */

/* The GOG language for PC5's (pc5_i18n.h's codes): Steam-style names, which the planner takes. */
static const char *gog_language(void)
{
    static const char *const map[][2] = { { "de", "german" }, { "fr", "french" }, { "it", "italian" }, { "es-419", "latam" },
                                          { "es", "spanish" }, { "pt-BR", "brazilian" }, { "pt", "portuguese" },
                                          { "ru", "russian" }, { "pl", "polish" }, { "ja", "japanese" }, { "ko", "koreana" },
                                          { "zh-Hans", "schinese" }, { "zh-Hant", "tchinese" }, { "cs", "czech" },
                                          { "nl", "dutch" }, { "tr", "turkish" }, { "hu", "hungarian" }, { "sv", "swedish" },
                                          { "da", "danish" }, { "fi", "finnish" }, { "no", "norwegian" }, { "uk", "ukrainian" },
                                          { "el", "greek" }, { "ro", "romanian" } };
    const char *code = pc5_i18n_code();
    for (size_t i = 0; code && i < sizeof(map) / sizeof(map[0]); i++)
        if (!strncmp(code, map[i][0], strlen(map[i][0]))) return map[i][1];
    return "english";
}

/* ---- the network, as the platform gives it ---- */

static Pc5Http gog_platform_http;

static int gog_http_get(void *context, const char *url, const char *authorization, Pc5Buf *out, size_t max, int *status)
{
    (void)context;
    if (authorization)
        return gog_platform_http.get_authorized
                   ? gog_platform_http.get_authorized(gog_platform_http.context, url, authorization, out, max, status)
                   : -1;
    return gog_platform_http.get ? gog_platform_http.get(gog_platform_http.context, url, out, max, status) : -1;
}

static int gog_http_download(void *context, const char *url, const char *headers, const Pc5Sink *sink, int *status)
{
    (void)context;
    if (gog_platform_http.download_with)
        return gog_platform_http.download_with(gog_platform_http.context, url, NULL, headers, sink, status);
    if (headers || !gog_platform_http.download) return -1;
    return gog_platform_http.download(gog_platform_http.context, url, sink, status);
}

static void gog_setup(Pc5Ui *ui)
{
    if (ui->gog.ready) return;
    gog_platform_http = ui->platform.http;
    Pc5GogHttp http = { NULL, gog_http_get, gog_http_download };
    pc5_gog_init(ui->root, &http);
    pthread_mutex_init(&ui->gog.lock, NULL);
    ui->gog.ready = 1;
}

/* ---- the library, on a thread ---- */

static void gog_progress(void *context, int done, int total)
{
    Pc5Ui *ui = context;
    atomic_store(&ui->gog.load_done, done);
    atomic_store(&ui->gog.load_total, total);
}

static void *gog_load_main(void *arg)
{
    Pc5Ui *ui = arg;
    Pc5GogLibrary library;
    char error[PC5_ERROR] = "";
    int fresh = ui->gog.load_fresh;
    int r = pc5_gog_library_load(&library, fresh, gog_progress, ui, error, sizeof(error));
    if (!r) pc5_gog_mark_installed(&library, ui->root);
    pthread_mutex_lock(&ui->gog.lock);
    if (!r) {
        pc5_gog_library_free(&ui->gog.loaded_library);
        ui->gog.loaded_library = library;
        ui->gog.load_result = 1;
    } else {
        pc5_copy(ui->gog.load_error, sizeof(ui->gog.load_error), error);
        ui->gog.load_result = -1;
    }
    pthread_mutex_unlock(&ui->gog.lock);
    atomic_store(&ui->gog.loading, 0);
    return NULL;
}

static void gog_load(Pc5Ui *ui, int fresh)
{
    if (atomic_load(&ui->gog.loading)) return;
    if (ui->gog.load_thread_started) {
        pthread_join(ui->gog.load_thread, NULL);
        ui->gog.load_thread_started = 0;
    }
    ui->gog.load_fresh = fresh;
    ui->gog.load_result = 0;
    ui->gog.load_error[0] = 0;
    atomic_store(&ui->gog.load_done, 0);
    atomic_store(&ui->gog.load_total, 0);
    atomic_store(&ui->gog.loading, 1);
    if (pc5_thread_start(&ui->gog.load_thread, gog_load_main, ui, 0)) {
        atomic_store(&ui->gog.loading, 0);
        pc5_copy(ui->gog.load_error, sizeof(ui->gog.load_error), T("PC5 couldn't start loading the games."));
        ui->gog.load_result = -1;
        return;
    }
    ui->gog.load_thread_started = 1;
}

/* What the loader brought, taken on the UI's thread. */
static void gog_take_loaded(Pc5Ui *ui)
{
    pthread_mutex_lock(&ui->gog.lock);
    if (ui->gog.load_result > 0) {
        pc5_gog_library_free(&ui->gog.library);
        ui->gog.library = ui->gog.loaded_library;
        memset(&ui->gog.loaded_library, 0, sizeof(ui->gog.loaded_library));
        ui->gog.load_result = 0;
        if (ui->gog.menu >= ui->gog.library.count) ui->gog.menu = 0;
        ui->dirty = 1;
    }
    pthread_mutex_unlock(&ui->gog.lock);
}

/* ---- opening ---- */

static void gog_open(Pc5Ui *ui)
{
    gog_setup(ui);
    ui->gog.menu = 0;
    ui->list_top = 0;
    if (!pc5_gog_signed_in(ui->gog.name, sizeof(ui->gog.name))) {
        go(ui, S_GOG);
        return;
    }
    if (!ui->gog.library.count) {
        pc5_gog_library_cached(&ui->gog.library);
        pc5_gog_mark_installed(&ui->gog.library, ui->root);
    }
    gog_load(ui, 0);
    go(ui, S_GOG);
}

static void gog_signin_end(Pc5Ui *ui)
{
    pc5_web_gog_end();
    if (ui->gog.web_temporary) {
        pc5_web_stop();
        pc5_web_phone_only(0);
        ui->gog.web_temporary = 0;
    }
}

static void gog_signin_open(Pc5Ui *ui)
{
    Pc5WebStatus status;
    pc5_web_status(&status);
    ui->gog.web_temporary = !status.running;
    if (ui->gog.web_temporary) {
        const Pc5WebConfig config = { ui->root, "" };
        pc5_web_phone_only(1);   /* only the sign-in page, for as long as it shows */
        if (pc5_web_start(&config, PC5_WEB_PORT, ui->web_error, sizeof(ui->web_error))) {
            gog_signin_end(ui);
            message(ui, 0, T("Phone connection unavailable"), TX(ui->web_error), S_GOG);
            return;
        }
    }
    if (pc5_web_gog_begin(ui->web_url, sizeof(ui->web_url)) || pc5_qr_make(ui->web_url, &ui->web_qr)) {
        gog_signin_end(ui);
        message(ui, 0, T("Phone connection unavailable"),
                T("Check the network, then try again. The phone and PS5 must share a network or phone hotspot."), S_GOG);
        return;
    }
    go(ui, S_GOG_SIGNIN);
}

/* ---- a download ---- */

/* The INSTALL folder the downloads go to: PC5's own. */
static const char *gog_install_dir(const Pc5Ui *ui)
{
    return ui->install_dir[0] ? ui->install_dir : NULL;
}

static void gog_job_begin(Pc5Ui *ui, int update)
{
    char error[PC5_ERROR] = "";
    const Pc5GogGame *g = ui->gog.menu < ui->gog.library.count ? &ui->gog.library.games[ui->gog.menu] : NULL;
    if (!g) return;
    if (ui->gog.job) {
        Pc5GogStatus st;
        pc5_gog_status(ui->gog.job, &st);
        if (st.phase < PC5_GOG_DONE) {
            message(ui, 0, T("A GOG download is under way"), T("Wait for it to finish, or stop it, before starting another."), S_GOG);
            return;
        }
        pc5_gog_end(ui->gog.job);
        ui->gog.job = NULL;
    }
    if (update) {
        char dir[PC5_PATH];
        if (!g->installed || pc5_game_folder(ui->root, g->installed_id, dir, sizeof(dir))) return;
        ui->gog.job = pc5_gog_update_begin(&ui->gog.library, dir, error, sizeof(error));
    } else if (!gog_install_dir(ui)) {
        pc5_copy(error, sizeof(error), T(install_folder_problem(ui)));
    } else {
        ui->gog.job = pc5_gog_install_begin(&ui->gog.library, g->id, g->title, gog_install_dir(ui), gog_language(), error,
                                            sizeof(error));
    }
    if (!ui->gog.job) {
        message(ui, 0, update ? T("The update can't start") : T("The download can't start"), TX(error), S_GOG);
        return;
    }
    ui->gog.job_update = update;
    ui->gog.job_product = g->id;
    pc5_copy(ui->gog.job_prefix, sizeof(ui->gog.job_prefix), update ? g->installed_id : "");
    ui->gog.job_handed = 0;
    ui->gog.job_failure_said = 0;
    store_speed_reset(&ui->gog.speed);
    say(ui, "PC5 GOG %s product=%llu", update ? "update" : "download", (unsigned long long)g->id);
    go(ui, S_GOG_WORK);
}

/* A failed download's or update's error in PC5's log, once. */
static void gog_job_watch(Pc5Ui *ui)
{
    Pc5GogStatus st;
    if (!ui->gog.job || ui->gog.job_failure_said) return;
    pc5_gog_status(ui->gog.job, &st);
    if (st.phase != PC5_GOG_FAILED) return;
    ui->gog.job_failure_said = 1;
    say(ui, "PC5 problem gog %s product=%llu: %s", ui->gog.job_update ? "update" : "download",
        (unsigned long long)ui->gog.job_product, st.error);
}

/* A finished download: its folder read as one in the INSTALL folder, then PC5's install. */
static void gog_hand_to_install(Pc5Ui *ui, const char *folder)
{
    char task[PC5_PATH], arguments[512], working[PC5_PATH];
    uint64_t product = ui->gog.job_product;
    /* The program's arguments GOG starts it with (DOSBox's -conf ...): its launch.txt, which the
     * install takes into the game's profile. */
    if (!pc5_gog_primary_task(folder, product, task, sizeof(task), arguments, sizeof(arguments), working, sizeof(working)) &&
        arguments[0]) {
        char launch[PC5_PATH * 2];
        char *slash = strrchr(task, '/');
        if (slash) *slash = 0;
        if (!pc5_format(launch, sizeof(launch), "%s/%s%slaunch.txt", folder, slash ? task : "", slash ? "/" : "") &&
            !pc5_exists(launch)) {
            char line[600];
            pc5_format(line, sizeof(line), "%s\n", arguments);
            pc5_write_file(launch, line, strlen(line));
        }
    }
    const char *folders[PC5_DRIVES + 2];
    int n = 0;
    usb_install_refresh(ui);
    for (int i = 0, count = install_folders(ui, folders); i < count && n < 15; i++) ui->scan_roots[n++] = folders[i];
    ui->scan_roots[n] = NULL;
    ui->source_count = pc5_source_scan(ui->scan_roots, ui->sources, PC5_SOURCES);
    ui->install_only = 1;
    ui->update_for = 0;
    memset(ui->ticked, 0, sizeof(ui->ticked));
    for (int i = 0; i < ui->source_count; i++)
        if (!strcmp(ui->sources[i].path, folder)) {
            ui->menu = i;
            ui->list_top = 0;
            go(ui, S_READING);
            return;
        }
    ui->menu = 0;
    go(ui, S_SOURCES);
}

/* ---- each frame ---- */

static void gog_update(Pc5Ui *ui, uint32_t k, uint32_t accept, uint32_t back)
{
    gog_take_loaded(ui);
    if (atomic_load(&ui->gog.loading)) ui->dirty = 1;
    switch (ui->screen) {
    case S_GOG:
        if (!pc5_gog_signed_in(NULL, 0)) {
            if (k & back) settings_open(ui, PAGE_MAINTENANCE, ROW_GOG);
            else if (k & accept) gog_signin_open(ui);
            break;
        }
        if (list_move(&ui->gog.menu, ui->gog.library.count, k)) ui->dirty = 1;
        if (k & back) settings_open(ui, PAGE_MAINTENANCE, ROW_GOG);
        else if (k & PC5_KEY_TRIANGLE) gog_load(ui, 1);
        else if (k & PC5_KEY_OPTIONS) {
            ui->button = 0;
            go(ui, S_GOG_SIGNOUT);
        } else if ((k & accept) && ui->gog.library.count) {
            ui->button = 0;
            ui->gog.update_state = 0;
            go(ui, S_GOG_GAME);
        } else if ((k & PC5_KEY_SQUARE) && ui->gog.job) {
            go(ui, S_GOG_WORK);
        }
        break;
    case S_GOG_SIGNOUT:
        if (k & (PC5_KEY_LEFT | PC5_KEY_RIGHT)) { ui->button = !ui->button; ui->dirty = 1; }
        if (k & back) go(ui, S_GOG);
        else if (k & accept) {
            if (ui->button) {
                pc5_gog_sign_out();
                pc5_gog_library_free(&ui->gog.library);
            }
            go(ui, S_GOG);
        }
        break;
    case S_GOG_SIGNIN: {
        char text[PC5_ERROR];
        int state = pc5_web_gog_state(text, sizeof(text));
        if (state > 0) {
            gog_signin_end(ui);
            pc5_copy(ui->gog.name, sizeof(ui->gog.name), text);
            say(ui, "PC5 GOG signed in from the phone");
            gog_load(ui, 0);
            go(ui, S_GOG);
        } else if (state < 0 && !strstr(text, "expired")) {
            /* a refused paste: the page says why and takes another; the TV says it too */
            pc5_copy(ui->gog.signin_error, sizeof(ui->gog.signin_error), text);
            ui->dirty = 1;
        } else if (state < 0) {
            gog_signin_end(ui);
            message(ui, 0, T("The sign-in page has expired"), T("Open GOG games again for a new QR code."), S_GOG);
        }
        if (k & back) {
            gog_signin_end(ui);
            go(ui, S_GOG);
        }
        if (ui->now - ui->entered > 500) ui->dirty = 1;
        break;
    }
    case S_GOG_GAME: {
        const Pc5GogGame *g = ui->gog.menu < ui->gog.library.count ? &ui->gog.library.games[ui->gog.menu] : NULL;
        if (!g) { go(ui, S_GOG); break; }
        if (k & back) { go(ui, S_GOG); break; }
        if (g->installed && (k & PC5_KEY_TRIANGLE) && !ui->gog.update_state) {
            char dir[PC5_PATH], error[PC5_ERROR] = "";
            int r = pc5_game_folder(ui->root, g->installed_id, dir, sizeof(dir)) ? -1
                                                                                   : pc5_gog_update_available(&ui->gog.library, dir, error, sizeof(error));
            ui->gog.update_state = r > 0 ? 2 : r == 0 ? 1 : -1;
            pc5_copy(ui->gog.update_error, sizeof(ui->gog.update_error), error);
            ui->dirty = 1;
        } else if (k & accept) {
            if (!g->installed) gog_job_begin(ui, 0);
            else gog_job_begin(ui, 1);
        }
        break;
    }
    case S_GOG_WORK: {
        Pc5GogStatus st;
        pc5_gog_status(ui->gog.job, &st);
        store_speed_update(&ui->gog.speed, ui->now, st.done, st.phase == PC5_GOG_DOWNLOADING);
        ui->dirty = 1;
        if (!ui->gog.job) { go(ui, S_GOG); break; }
        if (st.phase == PC5_GOG_DONE && !ui->gog.job_handed) {
            ui->gog.job_handed = 1;
            say(ui, "PC5 GOG %s done product=%llu", ui->gog.job_update ? "update" : "download",
                (unsigned long long)ui->gog.job_product);
            if (ui->gog.job_update) {
                char title[300];
                pc5_tf(title, sizeof(title), "%s is up to date", st.title);
                pc5_gog_end(ui->gog.job);
                ui->gog.job = NULL;
                message(ui, 1, title, T("The new build's files are in place. Its saves and settings were kept."), S_GOG);
            } else {
                char folder[PC5_PATH];
                pc5_copy(folder, sizeof(folder), st.folder);
                pc5_gog_end(ui->gog.job);
                ui->gog.job = NULL;
                gog_hand_to_install(ui, folder);
            }
            break;
        }
        if (st.phase == PC5_GOG_FAILED || st.phase == PC5_GOG_CANCELLED) {
            if (k & (back | accept)) {
                int signed_out = st.signed_out;
                pc5_gog_end(ui->gog.job);
                ui->gog.job = NULL;
                if (signed_out) pc5_gog_sign_out();
                go(ui, S_GOG);
            }
            break;
        }
        if (k & back) go(ui, S_GOG);   /* it goes on */
        else if (k & PC5_KEY_SQUARE) pc5_gog_cancel(ui->gog.job);
        break;
    }
    default:
        break;
    }
}

/* ---- drawing ---- */

static void gog_row(Pc5Ui *ui, Pc5Canvas *c, int i, float x, float y, float w, int chosen)
{
    const Pc5GogGame *g = &ui->gog.library.games[i];
    char line[80] = "";
    (void)chosen;
    if (ui->gog.job && ui->gog.job_product == g->id) {
        Pc5GogStatus st;
        pc5_gog_status(ui->gog.job, &st);
        if (st.phase == PC5_GOG_PLANNING) pc5_copy(line, sizeof(line), T("Getting ready"));
        else if (st.phase < PC5_GOG_DONE && st.total) pc5_tf(line, sizeof(line), "Downloading %u%%", (unsigned)(st.done * 100 / st.total));
    }
    if (!line[0] && g->installed) pc5_copy(line, sizeof(line), T("Installed"));
    pc5_text(c, &ui->fonts, PC5_FACE_LABEL, (int)x + 20, (int)y + 44, C_TEXT, g->title, (int)w - 300, 0);
    if (line[0]) pc5_text(c, &ui->fonts, PC5_FACE_SMALL, (int)(x + w), (int)y + 44, C_DIM, line, 0, 2);
}

static void gog_draw_list(Pc5Ui *ui, Pc5Canvas *c)
{
    char title[PC5_NAME + 40];
    if (!pc5_gog_signed_in(NULL, 0)) {
        float w = 1180, h = 520, x = (W - w) / 2, y = (H - h) / 2;
        dim(c, 150);
        panel(c, x, y, w, h);
        pc5_text(c, &ui->fonts, PC5_FACE_HEAD, (int)x + 64, (int)y + 110, C_TEXT, T("GOG games"), (int)w - 128, 0);
        pc5_text_wrap(c, &ui->fonts, PC5_FACE_BODY, (int)x + 64, (int)y + 190, (int)w - 128, 5, 42, C_DIM,
                      T("Sign in with your GOG account to see the games you own and install them. You sign in on your "
                        "phone: GOG's sign-in needs a browser."),
                      0);
        Hint list[] = { { accept_glyph(ui), T("Sign in") }, { back_glyph(ui), T("Back") } };
        hints(ui, c, (int)x + 64, (int)(y + h - 50), list, 2);
        return;
    }
    Hint list[5];
    int n = 0;
    list[n++] = (Hint){ accept_glyph(ui), T("Choose") };
    list[n++] = (Hint){ G_TRIANGLE, T("Refresh") };
    if (ui->gog.job) list[n++] = (Hint){ G_SQUARE, T("Download") };
    list[n++] = (Hint){ G_OPTIONS, T("Sign out") };
    list[n++] = (Hint){ back_glyph(ui), T("Back") };
    pc5_tf(title, sizeof(title), "GOG games of %s", ui->gog.name);
    int saved = ui->menu;
    ui->menu = ui->gog.menu;
    if (atomic_load(&ui->gog.loading) && !ui->gog.library.count) {
        char body[120];
        int done = atomic_load(&ui->gog.load_done), total = atomic_load(&ui->gog.load_total);
        if (total) pc5_tf(body, sizeof(body), "Asking GOG about your games: %d of %d", done, total);
        else pc5_copy(body, sizeof(body), T("Asking GOG for your games"));
        busy_dialog(ui, c, T("GOG games"), body, 1);
    } else {
        list_panel(ui, c, title, ui->gog.library.count, gog_row,
                   ui->gog.load_error[0] ? T("GOG's games couldn't be loaded") : T("No Windows games yet"),
                   ui->gog.load_error[0] ? TX(ui->gog.load_error) : T("The games this account owns on GOG show here."), list,
                   n, 96);
    }
    ui->gog.menu = ui->menu;
    ui->menu = saved;
}

static void gog_draw_signin(Pc5Ui *ui, Pc5Canvas *c)
{
    float w = 1600, h = 800, x = (W - w) / 2, y = (H - h) / 2;
    int tx = (int)x + 60, tw = 760;
    dim(c, 170);
    panel(c, x, y, w, h);
    pc5_text(c, &ui->fonts, PC5_FACE_HEAD, tx, (int)y + 100, C_TEXT, T("Sign in to GOG"), tw, 0);
    pc5_text_wrap(c, &ui->fonts, PC5_FACE_BODY, tx, (int)y + 170, tw, 6, 40, C_DIM,
                  T("1. Connect your phone to the same network as the PS5 and scan this code. 2. On the page that opens, "
                    "open GOG's sign-in and sign in. 3. Copy the address of the page GOG shows next and paste it into "
                    "PC5's page."),
                  0);
    pc5_text_wrap(c, &ui->fonts, PC5_FACE_SMALL, tx, (int)y + 440, tw, 3, 32, C_DIM, ui->web_url, 0);
    if (ui->gog.signin_error[0])
        pc5_text_wrap(c, &ui->fonts, PC5_FACE_SMALL, tx, (int)y + 540, tw, 3, 32, C_BAD, TX(ui->gog.signin_error), 0);
    else
        pc5_text(c, &ui->fonts, PC5_FACE_BODY, tx, (int)y + 600, C_TEXT, T("Waiting for the sign-in"), tw, 0);
    spinner(c, x + tw + 20, y + 590, 16, ui->now, C_TEXT);
    qr_draw(c, &ui->web_qr, (int)(x + w) - 650, (int)y + 90, 580);
    Hint list[] = { { back_glyph(ui), T("Cancel") } };
    hints(ui, c, tx, (int)(y + h - 40), list, 1);
}

static void gog_draw_game(Pc5Ui *ui, Pc5Canvas *c)
{
    const Pc5GogGame *g = ui->gog.menu < ui->gog.library.count ? &ui->gog.library.games[ui->gog.menu] : NULL;
    float w = 1180, h = 560, x = (W - w) / 2, y = (H - h) / 2;
    if (!g) return;
    dim(c, 150);
    panel(c, x, y, w, h);
    pc5_text(c, &ui->fonts, PC5_FACE_HEAD, (int)x + 64, (int)y + 110, C_TEXT, g->title, (int)w - 128, 0);
    const char *body;
    if (!g->installed)
        body = T("PC5 downloads it from GOG, with the DLC you own, into its INSTALL folder, then installs it as any other "
                 "game. A download that stops goes on where it was next time.");
    else if (ui->gog.update_state == 2)
        body = T("GOG has a newer build. Update downloads the files that changed and puts them over the game's; its saves "
                 "and settings stay.");
    else if (ui->gog.update_state == 1)
        body = T("This is GOG's newest build.");
    else if (ui->gog.update_state < 0)
        body = TX(ui->gog.update_error);
    else
        body = T("Installed. Check for a newer build with Triangle, or update it now.");
    pc5_text_wrap(c, &ui->fonts, PC5_FACE_BODY, (int)x + 64, (int)y + 190, (int)w - 128, 6, 42, C_DIM, body, 0);
    Hint list[3];
    int n = 0;
    list[n++] = (Hint){ accept_glyph(ui), g->installed ? T("Update") : T("Download and install") };
    if (g->installed) list[n++] = (Hint){ G_TRIANGLE, T("Check for an update") };
    list[n++] = (Hint){ back_glyph(ui), T("Back") };
    hints(ui, c, (int)x + 64, (int)(y + h - 50), list, n);
}

static void gog_draw_work(Pc5Ui *ui, Pc5Canvas *c)
{
    Pc5GogStatus st;
    float w = 1180, h = 560, x = (W - w) / 2, y = (H - h) / 2;
    char title[PC5_NAME + 40], line[300], total[32];
    pc5_gog_status(ui->gog.job, &st);
    dim(c, 150);
    panel(c, x, y, w, h);
    pc5_tf(title, sizeof(title), ui->gog.job_update ? "Updating %s from GOG" : "Downloading %s from GOG", st.title);
    pc5_text(c, &ui->fonts, PC5_FACE_HEAD, (int)x + 64, (int)y + 110, C_TEXT, title, (int)w - 128, 0);
    if (st.phase == PC5_GOG_FAILED || st.phase == PC5_GOG_CANCELLED) {
        pc5_text_wrap(c, &ui->fonts, PC5_FACE_BODY, (int)x + 64, (int)y + 190, (int)w - 128, 6, 42,
                      st.phase == PC5_GOG_FAILED ? C_BAD : C_DIM,
                      st.phase == PC5_GOG_CANCELLED ? T("Stopped. What was downloaded is kept: it goes on from there next time.")
                                                    : TX(st.error),
                      0);
        Hint list[] = { { accept_glyph(ui), T("OK") } };
        hints(ui, c, (int)x + 64, (int)(y + h - 50), list, 1);
        return;
    }
    const char *step = st.phase == PC5_GOG_PLANNING ? T("Asking GOG what the game is made of")
                       : st.phase == PC5_GOG_DOWNLOADING ? T("Downloading and checking each part")
                       : st.phase == PC5_GOG_APPLYING ? T("Putting the new files in place")
                                                      : T("Finishing");
    pc5_text(c, &ui->fonts, PC5_FACE_LABEL, (int)x + 64, (int)y + 186, C_TEXT, step, (int)w - 128, 0);
    if (st.phase == PC5_GOG_DOWNLOADING && st.total) {
        store_draw_progress(ui, c, x, y, w, st.done, st.total, st.files_done, st.files, &ui->gog.speed);
    } else {
        spinner(c, x + w - 100, y + 176, 22, ui->now, C_TEXT);
    }
    if (st.game_size && !ui->gog.job_update) {
        pc5_size_text(st.game_size, total, sizeof(total));
        pc5_tf(line, sizeof(line), "Installed it takes %s", total);
        pc5_text(c, &ui->fonts, PC5_FACE_SMALL, (int)x + 64, (int)y + 392, C_DIM, line, (int)w - 128, 0);
    }
    Hint list[] = { { G_SQUARE, T("Stop") }, { back_glyph(ui), T("Leave it running") } };
    hints(ui, c, (int)x + 64, (int)(y + h - 50), list, 2);
}

static void gog_draw(Pc5Ui *ui, Pc5Canvas *c)
{
    switch (ui->screen) {
    case S_GOG: gog_draw_list(ui, c); break;
    case S_GOG_SIGNIN: gog_draw_signin(ui, c); break;
    case S_GOG_GAME: gog_draw_game(ui, c); break;
    case S_GOG_WORK: gog_draw_work(ui, c); break;
    case S_GOG_SIGNOUT: {
        float w = 1180, h = 460, x = (W - w) / 2, y = (H - h) / 2;
        dim(c, 150);
        panel(c, x, y, w, h);
        pc5_text(c, &ui->fonts, PC5_FACE_HEAD, (int)x + 64, (int)y + 110, C_TEXT, T("Sign out of GOG?"), (int)w - 128, 0);
        pc5_text_wrap(c, &ui->fonts, PC5_FACE_BODY, (int)x + 64, (int)y + 190, (int)w - 128, 4, 42, C_DIM,
                      T("PC5 forgets the account. The games you installed stay."), 0);
        const char *labels[2] = { T("Cancel"), T("Sign out") };
        for (int i = 0; i < 2; i++) {
            float bx = x + 64 + (float)i * 300;
            pc5_text(c, &ui->fonts, PC5_FACE_LABEL, (int)bx, (int)(y + h - 120), ui->button == i ? C_ACCENT : C_DIM,
                     labels[i], 280, 0);
        }
        Hint list[] = { { accept_glyph(ui), T("Choose") }, { back_glyph(ui), T("Back") } };
        hints(ui, c, (int)x + 64, (int)(y + h - 50), list, 2);
        break;
    }
    default:
        break;
    }
}

/* PC5 closing: a download is stopped (it goes on next time), the threads waited for. */
static void gog_destroy(Pc5Ui *ui)
{
    if (!ui->gog.ready) return;
    if (ui->gog.job) pc5_gog_end(ui->gog.job);
    ui->gog.job = NULL;
    if (ui->gog.load_thread_started) pthread_join(ui->gog.load_thread, NULL);
    pc5_gog_library_free(&ui->gog.library);
    pc5_gog_library_free(&ui->gog.loaded_library);
    pthread_mutex_destroy(&ui->gog.lock);
}
