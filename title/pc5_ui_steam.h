/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5's screens for Steam (pc5_steam_store.h): Game maintenance › Steam games. Signing in (a QR code
 * the Steam app scans, or the account's name and password with Steam Guard's code), the account's
 * games, a game's download into PC5's INSTALL folder (from where PC5's own install takes it) and an
 * installed game's update. The library loads and the download runs on threads of their own; leaving
 * the screens doesn't stop a download. Included at the end of pc5_ui.c only, after pc5_ui_gog.h
 * (whose gog_language gives Steam's language names). */

/* ---- the library, on a thread ---- */

static void steam_setup(Pc5Ui *ui)
{
    if (ui->steam.ready) return;
    pthread_mutex_init(&ui->steam.lock, NULL);
    ui->steam.ready = 1;
}

static void *steam_load_main(void *arg)
{
    Pc5Ui *ui = arg;
    Pc5SteamLibrary library;
    char error[PC5_ERROR] = "";
    int signed_out = 0;
    int r = pc5_steam_library_load(&library, error, sizeof(error), &signed_out);
    if (!r) pc5_steam_mark_installed(&library, ui->root);
    pthread_mutex_lock(&ui->steam.lock);
    if (!r) {
        pc5_steam_library_free(&ui->steam.loaded_library);
        ui->steam.loaded_library = library;
        ui->steam.load_result = 1;
    } else {
        pc5_copy(ui->steam.load_error, sizeof(ui->steam.load_error), error);
        ui->steam.load_signed_out = signed_out;
        ui->steam.load_result = -1;
    }
    pthread_mutex_unlock(&ui->steam.lock);
    atomic_store(&ui->steam.loading, 0);
    return NULL;
}

static void steam_load(Pc5Ui *ui)
{
    if (atomic_load(&ui->steam.loading)) return;
    if (ui->steam.load_thread_started) {
        pthread_join(ui->steam.load_thread, NULL);
        ui->steam.load_thread_started = 0;
    }
    ui->steam.load_result = 0;
    ui->steam.load_error[0] = 0;
    ui->steam.load_signed_out = 0;
    atomic_store(&ui->steam.loading, 1);
    if (pc5_thread_start(&ui->steam.load_thread, steam_load_main, ui, 0)) {
        atomic_store(&ui->steam.loading, 0);
        pc5_copy(ui->steam.load_error, sizeof(ui->steam.load_error), T("PC5 couldn't start loading the games."));
        ui->steam.load_result = -1;
        return;
    }
    ui->steam.load_thread_started = 1;
}

/* What the loader brought, taken on the UI's thread. */
static void steam_take_loaded(Pc5Ui *ui)
{
    pthread_mutex_lock(&ui->steam.lock);
    if (ui->steam.load_result > 0) {
        pc5_steam_library_free(&ui->steam.library);
        ui->steam.library = ui->steam.loaded_library;
        memset(&ui->steam.loaded_library, 0, sizeof(ui->steam.loaded_library));
        ui->steam.load_result = 0;
        if (ui->steam.menu >= ui->steam.library.count) ui->steam.menu = 0;
        ui->dirty = 1;
    } else if (ui->steam.load_result < 0 && ui->steam.load_signed_out) {
        /* Steam refused the sign-in (changed password, revoked): signed out, to sign in again */
        ui->steam.load_signed_out = 0;
        pc5_steam_sign_out();
        pc5_steam_library_free(&ui->steam.library);
        ui->dirty = 1;
    }
    pthread_mutex_unlock(&ui->steam.lock);
}

/* ---- opening ---- */

static void steam_open(Pc5Ui *ui)
{
    steam_setup(ui);
    ui->steam.menu = 0;
    ui->list_top = 0;
    if (!pc5_steam_signed_in(ui->steam.name, sizeof(ui->steam.name))) {
        go(ui, S_STEAM);
        return;
    }
    if (!ui->steam.library.count) {
        pc5_steam_library_cached(&ui->steam.library);
        pc5_steam_mark_installed(&ui->steam.library, ui->root);
    }
    steam_load(ui);
    go(ui, S_STEAM);
}

/* ---- signing in ---- */

static void steam_signin_stop(Pc5Ui *ui)
{
    if (ui->steam.signin) pc5_steam_signin_end(ui->steam.signin);
    ui->steam.signin = NULL;
    ui->steam.qr_text[0] = 0;
    memset(ui->steam.password, 0, sizeof(ui->steam.password));
}

static void steam_keyboard(Pc5Ui *ui, int what)
{
    static const char *const titles[] = { "", N_("Steam account name"), N_("Steam password"), N_("Steam Guard code") };
    int rc = ui->platform.keyboard_open
                 ? ui->platform.keyboard_open(ui->platform.context, T(titles[what]), what == 1 ? ui->steam.account : "")
                 : -1;
    say(ui, "PC5 Steam keyboard open rc=%d", rc);
    if (rc < 0) {
        message(ui, 0, T("The keyboard didn't open"), T("The console's on-screen keyboard can't be used just now."), S_STEAM);
        return;
    }
    ui->steam.typing = what;
    go(ui, S_STEAM_TYPING);
}

static void steam_signin_qr(Pc5Ui *ui)
{
    char error[PC5_ERROR] = "";
    steam_signin_stop(ui);
    ui->steam.signin = pc5_steam_signin_qr(error, sizeof(error));
    if (!ui->steam.signin) {
        message(ui, 0, T("Steam's sign-in can't start"), TX(error), S_STEAM);
        return;
    }
    go(ui, S_STEAM_SIGNIN);
}

/* The keyboard closed: the account, then the password (the sign-in begins), or Steam Guard's code. */
static void steam_typed(Pc5Ui *ui)
{
    char typed[256] = "", error[PC5_ERROR] = "";
    int rc = ui->platform.keyboard_close ? ui->platform.keyboard_close(ui->platform.context, typed, sizeof(typed)) : -1;
    int what = ui->steam.typing;
    ui->steam.typing = 0;
    typed[strcspn(typed, "\r\n")] = 0;
    if (what != 2) {
        char *start = typed;
        while (*start == ' ') start++;
        memmove(typed, start, strlen(start) + 1);
        for (size_t n = strlen(typed); n && typed[n - 1] == ' '; n--) typed[n - 1] = 0;
    }
    if (rc != 1 || !typed[0]) {
        memset(typed, 0, sizeof(typed));
        if (what == 3 && ui->steam.signin) go(ui, S_STEAM_SIGNIN);
        else { steam_signin_stop(ui); go(ui, S_STEAM); }
        return;
    }
    if (what == 1) {
        pc5_copy(ui->steam.account, sizeof(ui->steam.account), typed);
        steam_keyboard(ui, 2);
    } else if (what == 2) {
        steam_signin_stop(ui);
        ui->steam.signin = pc5_steam_signin_password(ui->steam.account, typed, error, sizeof(error));
        if (!ui->steam.signin) message(ui, 0, T("Steam's sign-in can't start"), TX(error), S_STEAM);
        else go(ui, S_STEAM_SIGNIN);
    } else if (what == 3 && ui->steam.signin) {
        pc5_steam_signin_code(ui->steam.signin, typed);
        go(ui, S_STEAM_SIGNIN);
    }
    memset(typed, 0, sizeof(typed));
}

/* ---- a download ---- */

/* A finished job freed for another: 0; -1 (said so, then back) while one is still under way. */
static int steam_job_free(Pc5Ui *ui, Screen back)
{
    Pc5SteamStatus st;
    if (!ui->steam.job) return 0;
    pc5_steam_status(ui->steam.job, &st);
    if (st.phase < PC5_STEAM_DONE) {
        message(ui, 0, T("A Steam download is under way"), T("Wait for it to finish, or stop it, before starting another."),
                back);
        return -1;
    }
    pc5_steam_end(ui->steam.job);
    ui->steam.job = NULL;
    return 0;
}

/* The job just begun, on its screen. */
static void steam_job_started(Pc5Ui *ui, int update, uint32_t appid, int from_menu)
{
    ui->steam.job_update = update;
    ui->steam.job_app = appid;
    ui->steam.job_handed = 0;
    ui->steam.job_failure_said = 0;
    ui->steam.job_menu = from_menu;
    store_speed_reset(&ui->steam.speed);
    say(ui, "PC5 Steam %s app=%u", update ? "update" : "download", appid);
    go(ui, S_STEAM_WORK);
}

static void steam_job_begin(Pc5Ui *ui, int update)
{
    char error[PC5_ERROR] = "";
    const Pc5SteamGame *g = ui->steam.menu < ui->steam.library.count ? &ui->steam.library.games[ui->steam.menu] : NULL;
    if (!g || steam_job_free(ui, S_STEAM)) return;
    if (update) {
        char dir[PC5_PATH];
        if (!g->installed || pc5_game_folder(ui->root, g->installed_id, dir, sizeof(dir))) return;
        ui->steam.job = pc5_steam_update_begin(dir, error, sizeof(error));
    } else if (!ui->install_dir[0]) {
        pc5_copy(error, sizeof(error), T(install_folder_problem(ui)));
    } else {
        ui->steam.job = pc5_steam_install_begin(g->appid, g->name, ui->install_dir, gog_language(), error, sizeof(error));
    }
    if (!ui->steam.job) {
        message(ui, 0, update ? T("The update can't start") : T("The download can't start"), TX(error), S_STEAM);
        return;
    }
    steam_job_started(ui, update, g->appid, 0);
}

/* The game menu's Steam update (a game PC5 downloaded from Steam): its update under way or just
 * ended shown, or one begun. */
static void steam_menu_update(Pc5Ui *ui)
{
    char dir[PC5_PATH], error[PC5_ERROR] = "";
    uint32_t appid;
    steam_setup(ui);
    if (pc5_game_folder(ui->root, ui->launch_id, dir, sizeof(dir)) || !(appid = pc5_steam_installed_app(dir))) return;
    if (ui->steam.job && ui->steam.job_update) {
        Pc5SteamStatus st;
        pc5_steam_status(ui->steam.job, &st);
        if (!strcmp(st.folder, dir)) {
            ui->steam.job_menu = 1;
            go(ui, S_STEAM_WORK);
            return;
        }
    }
    if (steam_job_free(ui, S_GAME_MENU)) return;
    if (!pc5_steam_signed_in(NULL, 0)) {
        message(ui, 0, T("Sign in to Steam"),
                T("Sign in under Settings \xe2\x80\xba Game maintenance \xe2\x80\xba Steam games, then try again."), S_GAME_MENU);
        return;
    }
    ui->steam.job = pc5_steam_update_begin(dir, error, sizeof(error));
    if (!ui->steam.job) {
        message(ui, 0, T("The update can't start"), TX(error), S_GAME_MENU);
        return;
    }
    steam_job_started(ui, 1, appid, 1);
}

/* A failed download's or update's error in PC5's log, once. */
static void steam_job_watch(Pc5Ui *ui)
{
    Pc5SteamStatus st;
    if (!ui->steam.job || ui->steam.job_failure_said) return;
    pc5_steam_status(ui->steam.job, &st);
    if (st.phase != PC5_STEAM_FAILED) return;
    ui->steam.job_failure_said = 1;
    say(ui, "PC5 problem steam %s app=%u: %s", ui->steam.job_update ? "update" : "download", ui->steam.job_app, st.error);
}

/* 1 while an update is putting files in the folder of the game in launch_id: not played then. */
static int steam_updating(Pc5Ui *ui)
{
    Pc5SteamStatus st;
    char dir[PC5_PATH];
    if (!ui->steam.job || !ui->steam.job_update) return 0;
    pc5_steam_status(ui->steam.job, &st);
    return st.phase < PC5_STEAM_DONE && !pc5_game_folder(ui->root, ui->launch_id, dir, sizeof(dir)) && !strcmp(dir, st.folder);
}

/* A finished download: its folder read as one in the INSTALL folder, then PC5's install. */
static void steam_hand_to_install(Pc5Ui *ui, const char *folder)
{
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

static void steam_update(Pc5Ui *ui, uint32_t k, uint32_t accept, uint32_t back)
{
    steam_setup(ui);
    steam_take_loaded(ui);
    if (atomic_load(&ui->steam.loading)) ui->dirty = 1;
    switch (ui->screen) {
    case S_STEAM:
        if (!pc5_steam_signed_in(NULL, 0)) {
            if (k & (PC5_KEY_LEFT | PC5_KEY_RIGHT)) { ui->button = !ui->button; ui->dirty = 1; }
            if (k & back) settings_open(ui, PAGE_MAINTENANCE, ROW_STEAM);
            else if (k & accept) {
                if (ui->button) steam_keyboard(ui, 1);
                else steam_signin_qr(ui);
            }
            break;
        }
        if (list_move(&ui->steam.menu, ui->steam.library.count, k)) ui->dirty = 1;
        if (k & back) settings_open(ui, PAGE_MAINTENANCE, ROW_STEAM);
        else if (k & PC5_KEY_TRIANGLE) steam_load(ui);
        else if (k & PC5_KEY_OPTIONS) {
            ui->button = 0;
            go(ui, S_STEAM_SIGNOUT);
        } else if ((k & accept) && ui->steam.library.count) {
            ui->button = 0;
            ui->steam.update_state = 0;
            go(ui, S_STEAM_GAME);
        } else if ((k & PC5_KEY_SQUARE) && ui->steam.job) {
            go(ui, S_STEAM_WORK);
        }
        break;
    case S_STEAM_SIGNOUT:
        if (k & (PC5_KEY_LEFT | PC5_KEY_RIGHT)) { ui->button = !ui->button; ui->dirty = 1; }
        if (k & back) go(ui, S_STEAM);
        else if (k & accept) {
            if (ui->button) {
                pc5_steam_sign_out();
                pc5_steam_library_free(&ui->steam.library);
            }
            ui->button = 0;
            go(ui, S_STEAM);
        }
        break;
    case S_STEAM_TYPING: {
        int state = ui->platform.keyboard_state ? ui->platform.keyboard_state(ui->platform.context) : -1;
        if (state == 1) break;   /* still up */
        steam_typed(ui);
        break;
    }
    case S_STEAM_SIGNIN: {
        Pc5SteamSigninStatus st;
        if (!ui->steam.signin) { go(ui, S_STEAM); break; }
        pc5_steam_signin_status(ui->steam.signin, &st);
        ui->dirty = 1;
        if (st.state == PC5_STEAM_SIGNIN_QR && strcmp(st.qr_url, ui->steam.qr_text)) {
            pc5_copy(ui->steam.qr_text, sizeof(ui->steam.qr_text), st.qr_url);
            if (pc5_qr_make(ui->steam.qr_text, &ui->steam.qr)) ui->steam.qr.size = 0;
        }
        if (st.state == PC5_STEAM_SIGNIN_DONE) {
            steam_signin_stop(ui);
            pc5_copy(ui->steam.name, sizeof(ui->steam.name), st.name);
            say(ui, "PC5 Steam signed in");
            ui->button = 0;
            steam_load(ui);
            go(ui, S_STEAM);
        } else if (st.state == PC5_STEAM_SIGNIN_FAILED) {
            if (k & (accept | back)) {
                steam_signin_stop(ui);
                go(ui, S_STEAM);
            }
        } else if (k & back) {
            steam_signin_stop(ui);
            go(ui, S_STEAM);
        } else if ((k & accept) && (st.state == PC5_STEAM_SIGNIN_CODE || (st.state == PC5_STEAM_SIGNIN_APPROVE && st.code_allowed))) {
            steam_keyboard(ui, 3);
        }
        break;
    }
    case S_STEAM_GAME: {
        const Pc5SteamGame *g = ui->steam.menu < ui->steam.library.count ? &ui->steam.library.games[ui->steam.menu] : NULL;
        if (!g) { go(ui, S_STEAM); break; }
        if (k & back) { go(ui, S_STEAM); break; }
        if (g->installed && (k & PC5_KEY_TRIANGLE) && !ui->steam.update_state) {
            char dir[PC5_PATH], error[PC5_ERROR] = "";
            int r = pc5_game_folder(ui->root, g->installed_id, dir, sizeof(dir)) ? -1
                                                                                     : pc5_steam_update_available(dir, error, sizeof(error));
            ui->steam.update_state = r > 0 ? 2 : r == 0 ? 1 : -1;
            pc5_copy(ui->steam.update_error, sizeof(ui->steam.update_error), error);
            ui->dirty = 1;
        } else if (k & accept) {
            steam_job_begin(ui, g->installed);
        }
        break;
    }
    case S_STEAM_WORK: {
        Screen from = ui->steam.job_menu ? S_GAME_MENU : S_STEAM;
        Pc5SteamStatus st;
        pc5_steam_status(ui->steam.job, &st);
        store_speed_update(&ui->steam.speed, ui->now, st.done, st.phase == PC5_STEAM_DOWNLOADING);
        ui->dirty = 1;
        if (!ui->steam.job) { go(ui, from); break; }
        if (st.phase == PC5_STEAM_DONE && !ui->steam.job_handed) {
            ui->steam.job_handed = 1;
            say(ui, "PC5 Steam %s done app=%u", ui->steam.job_update ? "update" : "download", ui->steam.job_app);
            if (ui->steam.job_update) {
                char title[300];
                pc5_tf(title, sizeof(title), "%s is up to date", st.title);
                pc5_steam_end(ui->steam.job);
                ui->steam.job = NULL;
                message(ui, 1, title, st.files ? T("The new build's files are in place. Its saves and settings were kept.")
                                               : T("This is Steam's newest build."), from);
            } else {
                char folder[PC5_PATH];
                pc5_copy(folder, sizeof(folder), st.folder);
                pc5_steam_end(ui->steam.job);
                ui->steam.job = NULL;
                steam_hand_to_install(ui, folder);
            }
            break;
        }
        if (st.phase == PC5_STEAM_FAILED || st.phase == PC5_STEAM_CANCELLED) {
            if (k & (back | accept)) {
                int signed_out = st.signed_out;
                pc5_steam_end(ui->steam.job);
                ui->steam.job = NULL;
                if (signed_out) pc5_steam_sign_out();
                go(ui, from);
            }
            break;
        }
        if (k & back) go(ui, from);   /* it goes on */
        else if (k & PC5_KEY_SQUARE) pc5_steam_cancel(ui->steam.job);
        break;
    }
    default:
        break;
    }
}

/* ---- drawing ---- */

static void steam_row(Pc5Ui *ui, Pc5Canvas *c, int i, float x, float y, float w, int chosen)
{
    const Pc5SteamGame *g = &ui->steam.library.games[i];
    char line[80] = "";
    (void)chosen;
    if (ui->steam.job && ui->steam.job_app == g->appid) {
        Pc5SteamStatus st;
        pc5_steam_status(ui->steam.job, &st);
        if (st.phase == PC5_STEAM_PLANNING) pc5_copy(line, sizeof(line), T("Getting ready"));
        else if (st.phase < PC5_STEAM_DONE && st.total)
            pc5_tf(line, sizeof(line), "Downloading %u%%", (unsigned)(st.done * 100 / st.total));
    }
    if (!line[0] && g->installed) pc5_copy(line, sizeof(line), T("Installed"));
    pc5_text(c, &ui->fonts, PC5_FACE_LABEL, (int)x + 20, (int)y + 44, C_TEXT, g->name, (int)w - 300, 0);
    if (line[0]) pc5_text(c, &ui->fonts, PC5_FACE_SMALL, (int)(x + w), (int)y + 44, C_DIM, line, 0, 2);
}

static void steam_draw_list(Pc5Ui *ui, Pc5Canvas *c)
{
    char title[PC5_NAME + 40];
    if (!pc5_steam_signed_in(NULL, 0)) {
        float w = 1180, h = 560, x = (W - w) / 2, y = (H - h) / 2;
        dim(c, 150);
        panel(c, x, y, w, h);
        pc5_text(c, &ui->fonts, PC5_FACE_HEAD, (int)x + 64, (int)y + 110, C_TEXT, T("Steam games"), (int)w - 128, 0);
        pc5_text_wrap(c, &ui->fonts, PC5_FACE_BODY, (int)x + 64, (int)y + 190, (int)w - 128, 5, 42, C_DIM,
                      T("Sign in with your Steam account to see the games you own and install them: scan a QR code with "
                        "the Steam app on your phone, or type the account's name and password. Games with copy protection "
                        "that needs Steam running may not start."),
                      0);
        const char *labels[2] = { T("Steam app (QR code)"), T("Name and password") };
        for (int i = 0; i < 2; i++) {
            float bx = x + 64 + (float)i * 480;
            pc5_text(c, &ui->fonts, PC5_FACE_LABEL, (int)bx, (int)(y + h - 120), ui->button == i ? C_ACCENT : C_DIM,
                     labels[i], 460, 0);
        }
        Hint list[] = { { accept_glyph(ui), T("Sign in") }, { back_glyph(ui), T("Back") } };
        hints(ui, c, (int)x + 64, (int)(y + h - 50), list, 2);
        return;
    }
    Hint list[5];
    int n = 0;
    list[n++] = (Hint){ accept_glyph(ui), T("Choose") };
    list[n++] = (Hint){ G_TRIANGLE, T("Refresh") };
    if (ui->steam.job) list[n++] = (Hint){ G_SQUARE, T("Download") };
    list[n++] = (Hint){ G_OPTIONS, T("Sign out") };
    list[n++] = (Hint){ back_glyph(ui), T("Back") };
    pc5_tf(title, sizeof(title), "Steam games of %s", ui->steam.name);
    int saved = ui->menu;
    ui->menu = ui->steam.menu;
    if (atomic_load(&ui->steam.loading) && !ui->steam.library.count) {
        busy_dialog(ui, c, T("Steam games"), T("Asking Steam for your games"), 1);
    } else {
        list_panel(ui, c, title, ui->steam.library.count, steam_row,
                   ui->steam.load_error[0] ? T("Steam's games couldn't be loaded") : T("No games yet"),
                   ui->steam.load_error[0] ? TX(ui->steam.load_error) : T("The games this account owns on Steam show here."),
                   list, n, 96);
    }
    ui->steam.menu = ui->menu;
    ui->menu = saved;
}

static void steam_draw_signin(Pc5Ui *ui, Pc5Canvas *c)
{
    Pc5SteamSigninStatus st;
    float w = 1600, h = 800, x = (W - w) / 2, y = (H - h) / 2;
    int tx = (int)x + 60, tw = 760;
    char line[400];
    memset(&st, 0, sizeof(st));
    if (ui->steam.signin) pc5_steam_signin_status(ui->steam.signin, &st);
    dim(c, 170);
    panel(c, x, y, w, h);
    pc5_text(c, &ui->fonts, PC5_FACE_HEAD, tx, (int)y + 100, C_TEXT, T("Sign in to Steam"), (int)w - 120, 0);
    Hint list[2];
    int n = 0;
    if (st.state == PC5_STEAM_SIGNIN_FAILED) {
        pc5_text_wrap(c, &ui->fonts, PC5_FACE_BODY, tx, (int)y + 180, (int)w - 120, 6, 42, C_BAD, TX(st.error), 0);
        list[n++] = (Hint){ accept_glyph(ui), T("OK") };
    } else if (st.state == PC5_STEAM_SIGNIN_QR) {
        pc5_text_wrap(c, &ui->fonts, PC5_FACE_BODY, tx, (int)y + 170, tw, 8, 40, C_DIM,
                      T("1. Open the Steam app on your phone and sign in. 2. Tap the shield (Steam Guard), then Scan a QR "
                        "code. 3. Scan this code and approve the sign-in."),
                      0);
        pc5_text(c, &ui->fonts, PC5_FACE_BODY, tx, (int)y + 600, C_TEXT, T("Waiting for the sign-in"), tw, 0);
        spinner(c, x + tw + 20, y + 590, 16, ui->now, C_TEXT);
        if (ui->steam.qr.size) qr_draw(c, &ui->steam.qr, (int)(x + w) - 650, (int)y + 90, 580);
        list[n++] = (Hint){ back_glyph(ui), T("Cancel") };
    } else if (st.state == PC5_STEAM_SIGNIN_CODE || st.state == PC5_STEAM_SIGNIN_APPROVE) {
        if (st.state == PC5_STEAM_SIGNIN_APPROVE)
            pc5_copy(line, sizeof(line),
                     st.code_allowed ? T("Approve the sign-in in the Steam app on your phone, or type the code it shows.")
                                     : T("Approve the sign-in in the Steam app on your phone."));
        else if (st.guard_email)
            pc5_tf(line, sizeof(line), "Steam sent a code to your e-mail address at %s. Type it here.", st.email_domain);
        else
            pc5_copy(line, sizeof(line), T("Type the code the Steam app shows (Steam Guard)."));
        pc5_text_wrap(c, &ui->fonts, PC5_FACE_BODY, tx, (int)y + 180, (int)w - 120, 5, 42, C_DIM, line, 0);
        if (st.wrong_code)
            pc5_text(c, &ui->fonts, PC5_FACE_BODY, tx, (int)y + 420, C_BAD, T("That code wasn't right. Try again."), (int)w - 120, 0);
        spinner(c, x + w - 100, y + 90, 22, ui->now, C_TEXT);
        if (st.state == PC5_STEAM_SIGNIN_CODE || st.code_allowed) list[n++] = (Hint){ accept_glyph(ui), T("Type the code") };
        list[n++] = (Hint){ back_glyph(ui), T("Cancel") };
    } else {
        pc5_text(c, &ui->fonts, PC5_FACE_BODY, tx, (int)y + 200, C_DIM, T("Asking Steam"), (int)w - 120, 0);
        spinner(c, x + w - 100, y + 90, 22, ui->now, C_TEXT);
        list[n++] = (Hint){ back_glyph(ui), T("Cancel") };
    }
    hints(ui, c, tx, (int)(y + h - 40), list, n);
}

static void steam_draw_game(Pc5Ui *ui, Pc5Canvas *c)
{
    const Pc5SteamGame *g = ui->steam.menu < ui->steam.library.count ? &ui->steam.library.games[ui->steam.menu] : NULL;
    float w = 1180, h = 560, x = (W - w) / 2, y = (H - h) / 2;
    if (!g) return;
    dim(c, 150);
    panel(c, x, y, w, h);
    pc5_text(c, &ui->fonts, PC5_FACE_HEAD, (int)x + 64, (int)y + 110, C_TEXT, g->name, (int)w - 128, 0);
    const char *body;
    if (!g->installed)
        body = T("PC5 downloads it from Steam, with the DLC you own, into its INSTALL folder, then installs it as any other "
                 "game. A download that stops goes on where it was next time. A game whose copy protection needs Steam "
                 "running may not start.");
    else if (ui->steam.update_state == 2)
        body = T("Steam has a newer build. Update downloads the files that changed and puts them over the game's; its saves "
                 "and settings stay.");
    else if (ui->steam.update_state == 1)
        body = T("This is Steam's newest build.");
    else if (ui->steam.update_state < 0)
        body = TX(ui->steam.update_error);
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

static void steam_draw_work(Pc5Ui *ui, Pc5Canvas *c)
{
    Pc5SteamStatus st;
    float w = 1180, h = 560, x = (W - w) / 2, y = (H - h) / 2;
    char title[PC5_NAME + 40], line[300], total[32];
    pc5_steam_status(ui->steam.job, &st);
    dim(c, 150);
    panel(c, x, y, w, h);
    pc5_tf(title, sizeof(title), ui->steam.job_update ? "Updating %s from Steam" : "Downloading %s from Steam", st.title);
    pc5_text(c, &ui->fonts, PC5_FACE_HEAD, (int)x + 64, (int)y + 110, C_TEXT, title, (int)w - 128, 0);
    if (st.phase == PC5_STEAM_FAILED || st.phase == PC5_STEAM_CANCELLED) {
        pc5_text_wrap(c, &ui->fonts, PC5_FACE_BODY, (int)x + 64, (int)y + 190, (int)w - 128, 6, 42,
                      st.phase == PC5_STEAM_FAILED ? C_BAD : C_DIM,
                      st.phase == PC5_STEAM_CANCELLED ? T("Stopped. What was downloaded is kept: it goes on from there next time.")
                                                      : TX(st.error),
                      0);
        Hint list[] = { { accept_glyph(ui), T("OK") } };
        hints(ui, c, (int)x + 64, (int)(y + h - 50), list, 1);
        return;
    }
    const char *step = st.phase == PC5_STEAM_PLANNING      ? T("Asking Steam what the game is made of")
                       : st.phase == PC5_STEAM_DOWNLOADING ? T("Downloading and checking each part")
                       : st.phase == PC5_STEAM_APPLYING    ? T("Putting the new files in place")
                                                           : T("Finishing");
    pc5_text(c, &ui->fonts, PC5_FACE_LABEL, (int)x + 64, (int)y + 186, C_TEXT, step, (int)w - 128, 0);
    if (st.phase == PC5_STEAM_DOWNLOADING && st.total) {
        store_draw_progress(ui, c, x, y, w, st.done, st.total, st.files_done, st.files, &ui->steam.speed);
    } else {
        spinner(c, x + w - 100, y + 176, 22, ui->now, C_TEXT);
    }
    if (st.game_size && !ui->steam.job_update) {
        pc5_size_text(st.game_size, total, sizeof(total));
        pc5_tf(line, sizeof(line), "Installed it takes %s", total);
        pc5_text(c, &ui->fonts, PC5_FACE_SMALL, (int)x + 64, (int)y + 392, C_DIM, line, (int)w - 128, 0);
    }
    Hint list[] = { { G_SQUARE, T("Stop") }, { back_glyph(ui), T("Leave it running") } };
    hints(ui, c, (int)x + 64, (int)(y + h - 50), list, 2);
}

static void steam_draw(Pc5Ui *ui, Pc5Canvas *c)
{
    switch (ui->screen) {
    case S_STEAM: steam_draw_list(ui, c); break;
    case S_STEAM_SIGNIN: steam_draw_signin(ui, c); break;
    case S_STEAM_TYPING: busy_dialog(ui, c, T("Sign in to Steam"), T("Type on the console's keyboard"), 0); break;
    case S_STEAM_GAME: steam_draw_game(ui, c); break;
    case S_STEAM_WORK:
        if (ui->steam.job_menu) game_menu_screen(ui, c, ui->menu);
        steam_draw_work(ui, c);
        break;
    case S_STEAM_SIGNOUT: {
        float w = 1180, h = 460, x = (W - w) / 2, y = (H - h) / 2;
        dim(c, 150);
        panel(c, x, y, w, h);
        pc5_text(c, &ui->fonts, PC5_FACE_HEAD, (int)x + 64, (int)y + 110, C_TEXT, T("Sign out of Steam?"), (int)w - 128, 0);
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

/* PC5 closing: a download or sign-in is stopped (a download goes on next time), the threads waited for. */
static void steam_destroy(Pc5Ui *ui)
{
    if (!ui->steam.ready) return;
    steam_signin_stop(ui);
    if (ui->steam.job) pc5_steam_end(ui->steam.job);
    ui->steam.job = NULL;
    if (ui->steam.load_thread_started) pthread_join(ui->steam.load_thread, NULL);
    pc5_steam_library_free(&ui->steam.library);
    pc5_steam_library_free(&ui->steam.loaded_library);
    pthread_mutex_destroy(&ui->steam.lock);
}
