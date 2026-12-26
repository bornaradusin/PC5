/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5's screens for Epic Games (pc5_epic.h): Game maintenance › Epic Games. Signing in (a QR code
 * of PC5's web page, where the player pastes the authorizationCode from Epic's login), listing
 * owned Windows games, and downloading a game into PC5's INSTALL folder (from where PC5's own
 * install takes it). Included at the end of pc5_ui.c only. */

static void epic_setup(Pc5Ui *ui)
{
    if (ui->epic.ready) return;
    pthread_mutex_init(&ui->epic.lock, NULL);
    ui->epic.ready = 1;
}

/* ---- library loader thread ---- */

static void epic_progress(void *context, int done, int total)
{
    Pc5Ui *ui = context;
    atomic_store(&ui->epic.load_done, done);
    atomic_store(&ui->epic.load_total, total);
}

static void *epic_load_main(void *arg)
{
    Pc5Ui *ui = arg;
    Pc5EpicLibrary library;
    char error[PC5_ERROR] = "";
    int fresh = ui->epic.load_fresh;
    int r = pc5_epic_library_load(&library, fresh, epic_progress, ui, error, sizeof(error));
    if (!r) pc5_epic_mark_installed(&library, ui->root);
    pthread_mutex_lock(&ui->epic.lock);
    if (!r) {
        pc5_epic_library_free(&ui->epic.loaded_library);
        ui->epic.loaded_library = library;
        ui->epic.load_result = 1;
    } else {
        pc5_copy(ui->epic.load_error, sizeof(ui->epic.load_error), error);
        ui->epic.load_result = -1;
    }
    pthread_mutex_unlock(&ui->epic.lock);
    atomic_store(&ui->epic.loading, 0);
    return NULL;
}

static void epic_load(Pc5Ui *ui, int fresh)
{
    if (atomic_load(&ui->epic.loading)) return;
    if (ui->epic.load_thread_started) {
        pthread_join(ui->epic.load_thread, NULL);
        ui->epic.load_thread_started = 0;
    }
    ui->epic.load_fresh = fresh;
    ui->epic.load_result = 0;
    ui->epic.load_error[0] = 0;
    atomic_store(&ui->epic.load_done, 0);
    atomic_store(&ui->epic.load_total, 0);
    atomic_store(&ui->epic.loading, 1);
    if (!pc5_thread_start(&ui->epic.load_thread, epic_load_main, ui, 0)) ui->epic.load_thread_started = 1;
    else atomic_store(&ui->epic.loading, 0);
}

static void epic_take_loaded(Pc5Ui *ui)
{
    if (atomic_load(&ui->epic.loading)) return;
    pthread_mutex_lock(&ui->epic.lock);
    if (ui->epic.load_result == 1) {
        pc5_epic_library_free(&ui->epic.library);
        ui->epic.library = ui->epic.loaded_library;
        memset(&ui->epic.loaded_library, 0, sizeof(ui->epic.loaded_library));
        ui->epic.load_result = 0;
        if (ui->epic.menu >= ui->epic.library.count) ui->epic.menu = ui->epic.library.count ? ui->epic.library.count - 1 : 0;
        ui->dirty = 1;
    } else if (ui->epic.load_result == -1) {
        ui->epic.load_result = 0;
        ui->dirty = 1;
    }
    pthread_mutex_unlock(&ui->epic.lock);
}

/* ---- opening & sign-in ---- */

static void epic_open(Pc5Ui *ui)
{
    epic_setup(ui);
    ui->epic.menu = 0;
    ui->list_top = 0;
    if (!pc5_epic_signed_in(ui->epic.name, sizeof(ui->epic.name))) {
        go(ui, S_EPIC);
        return;
    }
    if (!ui->epic.library.count) {
        pc5_epic_library_cached(&ui->epic.library);
        pc5_epic_mark_installed(&ui->epic.library, ui->root);
    }
    epic_load(ui, 0);
    go(ui, S_EPIC);
}

static void epic_signin_end(Pc5Ui *ui)
{
    pc5_web_epic_end();
    if (ui->epic.web_temporary) {
        pc5_web_stop();
        pc5_web_phone_only(0);
        ui->epic.web_temporary = 0;
    }
}

static void epic_signin_open(Pc5Ui *ui)
{
    Pc5WebStatus status;
    pc5_web_status(&status);
    ui->epic.web_temporary = !status.running;
    if (ui->epic.web_temporary) {
        const Pc5WebConfig config = { ui->root, "" };
        pc5_web_phone_only(1);
        if (pc5_web_start(&config, PC5_WEB_PORT, ui->web_error, sizeof(ui->web_error))) {
            epic_signin_end(ui);
            message(ui, 0, T("Phone connection unavailable"), TX(ui->web_error), S_EPIC);
            return;
        }
    }
    if (pc5_web_epic_begin(ui->web_url, sizeof(ui->web_url)) || pc5_qr_make(ui->web_url, &ui->web_qr)) {
        epic_signin_end(ui);
        message(ui, 0, T("Phone connection unavailable"),
                T("Check the network, then try again. The phone and PS5 must share a network or phone hotspot."), S_EPIC);
        return;
    }
    ui->epic.signin_error[0] = 0;
    go(ui, S_EPIC_SIGNIN);
}

/* ---- download ---- */

static void epic_job_begin(Pc5Ui *ui)
{
    char error[PC5_ERROR] = "";
    const Pc5EpicGame *g = ui->epic.menu < ui->epic.library.count ? &ui->epic.library.games[ui->epic.menu] : NULL;
    if (!g) return;
    if (ui->epic.job) {
        Pc5EpicStatus st;
        pc5_epic_status(ui->epic.job, &st);
        if (st.phase < PC5_EPIC_DONE) {
            message(ui, 0, T("An Epic Games download is under way"),
                    T("Wait for it to finish, or stop it, before starting another."), S_EPIC);
            return;
        }
        pc5_epic_end(ui->epic.job);
        ui->epic.job = NULL;
    }
    if (!ui->install_dir[0]) {
        pc5_copy(error, sizeof(error), T(install_folder_problem(ui)));
    } else {
        ui->epic.job = pc5_epic_install_begin(g, ui->install_dir, error, sizeof(error));
    }
    if (!ui->epic.job) {
        message(ui, 0, T("The download can't start"), TX(error), S_EPIC);
        return;
    }
    pc5_copy(ui->epic.job_app, sizeof(ui->epic.job_app), g->app_name);
    ui->epic.job_handed = 0;
    ui->epic.job_failure_said = 0;
    store_speed_reset(&ui->epic.speed);
    say(ui, "PC5 Epic download app=%s", g->app_name);
    go(ui, S_EPIC_WORK);
}

static void epic_hand_to_install(Pc5Ui *ui, const char *folder)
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

/* A failed download's error in PC5's log, once. */
static void epic_job_watch(Pc5Ui *ui)
{
    Pc5EpicStatus st;
    if (!ui->epic.job || ui->epic.job_failure_said) return;
    pc5_epic_status(ui->epic.job, &st);
    if (st.phase != PC5_EPIC_FAILED) return;
    ui->epic.job_failure_said = 1;
    say(ui, "PC5 problem epic download %s: %s", ui->epic.job_app, st.error);
}

/* ---- per-frame update ---- */

static void epic_update(Pc5Ui *ui, uint32_t k, uint32_t accept, uint32_t back)
{
    epic_take_loaded(ui);
    if (atomic_load(&ui->epic.loading)) ui->dirty = 1;
    switch (ui->screen) {
    case S_EPIC:
        if (!pc5_epic_signed_in(NULL, 0)) {
            if (k & back) settings_open(ui, PAGE_MAINTENANCE, ROW_EPIC);
            else if (k & accept) epic_signin_open(ui);
            break;
        }
        if (list_move(&ui->epic.menu, ui->epic.library.count, k)) ui->dirty = 1;
        if (k & back) settings_open(ui, PAGE_MAINTENANCE, ROW_EPIC);
        else if (k & PC5_KEY_TRIANGLE) epic_load(ui, 1);
        else if (k & PC5_KEY_OPTIONS) {
            ui->button = 0;
            go(ui, S_EPIC_SIGNOUT);
        } else if ((k & accept) && ui->epic.library.count) {
            ui->button = 0;
            go(ui, S_EPIC_GAME);
        } else if ((k & PC5_KEY_SQUARE) && ui->epic.job) {
            go(ui, S_EPIC_WORK);
        }
        break;
    case S_EPIC_SIGNOUT:
        if (k & (PC5_KEY_LEFT | PC5_KEY_RIGHT)) { ui->button = !ui->button; ui->dirty = 1; }
        if (k & back) go(ui, S_EPIC);
        else if (k & accept) {
            if (ui->button) {
                pc5_epic_sign_out();
                pc5_epic_library_free(&ui->epic.library);
            }
            go(ui, S_EPIC);
        }
        break;
    case S_EPIC_SIGNIN: {
        char text[PC5_ERROR];
        int state = pc5_web_epic_state(text, sizeof(text));
        if (state > 0) {
            epic_signin_end(ui);
            pc5_copy(ui->epic.name, sizeof(ui->epic.name), text);
            say(ui, "PC5 Epic signed in from the phone");
            epic_load(ui, 0);
            go(ui, S_EPIC);
        } else if (state < 0 && !strstr(text, "expired")) {
            pc5_copy(ui->epic.signin_error, sizeof(ui->epic.signin_error), text);
            ui->dirty = 1;
        } else if (state < 0) {
            epic_signin_end(ui);
            message(ui, 0, T("The sign-in page has expired"), T("Open Epic Games again for a new QR code."), S_EPIC);
        }
        if (k & back) {
            epic_signin_end(ui);
            go(ui, S_EPIC);
        }
        if (ui->now - ui->entered > 500) ui->dirty = 1;
        break;
    }
    case S_EPIC_GAME: {
        const Pc5EpicGame *g = ui->epic.menu < ui->epic.library.count ? &ui->epic.library.games[ui->epic.menu] : NULL;
        if (!g) { go(ui, S_EPIC); break; }
        if (k & back) { go(ui, S_EPIC); break; }
        if (k & accept) epic_job_begin(ui);
        break;
    }
    case S_EPIC_WORK: {
        if (!ui->epic.job) { go(ui, S_EPIC); break; }
        Pc5EpicStatus st;
        pc5_epic_status(ui->epic.job, &st);
        store_speed_update(&ui->epic.speed, ui->now, st.done,
                           st.phase == PC5_EPIC_DOWNLOADING || st.phase == PC5_EPIC_CHECKING);
        ui->dirty = 1;
        if (st.phase == PC5_EPIC_DONE && !ui->epic.job_handed) {
            ui->epic.job_handed = 1;
            say(ui, "PC5 Epic download done app=%s", ui->epic.job_app);
            char folder[PC5_PATH];
            pc5_copy(folder, sizeof(folder), st.folder);
            pc5_epic_end(ui->epic.job);
            ui->epic.job = NULL;
            epic_hand_to_install(ui, folder);
            break;
        }
        if (st.phase == PC5_EPIC_FAILED || st.phase == PC5_EPIC_CANCELLED) {
            if (k & (back | accept)) {
                int signed_out = st.signed_out;
                pc5_epic_end(ui->epic.job);
                ui->epic.job = NULL;
                if (signed_out) pc5_epic_sign_out();
                go(ui, S_EPIC);
            }
            break;
        }
        if (k & back) go(ui, S_EPIC);
        else if (k & PC5_KEY_SQUARE) pc5_epic_cancel(ui->epic.job);
        break;
    }
    default:
        break;
    }
}

/* ---- drawing ---- */

static void epic_row(Pc5Ui *ui, Pc5Canvas *c, int i, float x, float y, float w, int chosen)
{
    const Pc5EpicGame *g = &ui->epic.library.games[i];
    char line[80] = "";
    (void)chosen;
    if (ui->epic.job && !strcmp(ui->epic.job_app, g->app_name)) {
        Pc5EpicStatus st;
        pc5_epic_status(ui->epic.job, &st);
        if (st.phase == PC5_EPIC_PLANNING) pc5_copy(line, sizeof(line), T("Getting ready"));
        else if (st.phase < PC5_EPIC_DONE && st.total) pc5_tf(line, sizeof(line), "Downloading %u%%", (unsigned)(st.done * 100 / st.total));
    }
    if (!line[0] && g->installed) pc5_copy(line, sizeof(line), T("Installed"));
    pc5_text(c, &ui->fonts, PC5_FACE_LABEL, (int)x + 20, (int)y + 44, C_TEXT, g->title, (int)w - 300, 0);
    if (line[0]) pc5_text(c, &ui->fonts, PC5_FACE_SMALL, (int)(x + w), (int)y + 44, C_DIM, line, 0, 2);
}

static void epic_draw_list(Pc5Ui *ui, Pc5Canvas *c)
{
    char title[PC5_NAME + 40];
    if (!pc5_epic_signed_in(NULL, 0)) {
        float w = 1180, h = 520, x = (W - w) / 2, y = (H - h) / 2;
        dim(c, 150);
        panel(c, x, y, w, h);
        pc5_text(c, &ui->fonts, PC5_FACE_HEAD, (int)x + 64, (int)y + 110, C_TEXT, T("Epic Games"), (int)w - 128, 0);
        pc5_text_wrap(c, &ui->fonts, PC5_FACE_BODY, (int)x + 64, (int)y + 190, (int)w - 128, 5, 42, C_DIM,
                      T("Sign in with your Epic Games account to see the Windows games you own and install them. You sign in "
                        "on your phone: Epic's sign-in needs a browser."),
                      0);
        Hint list[] = { { accept_glyph(ui), T("Sign in") }, { back_glyph(ui), T("Back") } };
        hints(ui, c, (int)x + 64, (int)(y + h - 50), list, 2);
        return;
    }
    Hint list[5];
    int n = 0;
    list[n++] = (Hint){ accept_glyph(ui), T("Choose") };
    list[n++] = (Hint){ G_TRIANGLE, T("Refresh") };
    if (ui->epic.job) list[n++] = (Hint){ G_SQUARE, T("Download") };
    list[n++] = (Hint){ G_OPTIONS, T("Sign out") };
    list[n++] = (Hint){ back_glyph(ui), T("Back") };
    pc5_tf(title, sizeof(title), "Epic Games of %s", ui->epic.name);
    int saved = ui->menu;
    ui->menu = ui->epic.menu;
    if (atomic_load(&ui->epic.loading) && !ui->epic.library.count) {
        char body[120];
        int done = atomic_load(&ui->epic.load_done), total = atomic_load(&ui->epic.load_total);
        if (total) pc5_tf(body, sizeof(body), "Asking Epic Games about your games: %d of %d", done, total);
        else pc5_copy(body, sizeof(body), T("Asking Epic Games for your games"));
        busy_dialog(ui, c, T("Epic Games"), body, 1);
    } else {
        list_panel(ui, c, title, ui->epic.library.count, epic_row,
                   ui->epic.load_error[0] ? T("Epic Games couldn't be loaded") : T("No Windows games yet"),
                   ui->epic.load_error[0] ? TX(ui->epic.load_error) : T("The Windows games this account owns on Epic Games show here."),
                   list, n, 96);
    }
    ui->epic.menu = ui->menu;
    ui->menu = saved;
}

static void epic_draw_signin(Pc5Ui *ui, Pc5Canvas *c)
{
    float w = 1600, h = 800, x = (W - w) / 2, y = (H - h) / 2;
    int tx = (int)x + 60, tw = 760;
    dim(c, 170);
    panel(c, x, y, w, h);
    pc5_text(c, &ui->fonts, PC5_FACE_HEAD, tx, (int)y + 100, C_TEXT, T("Sign in to Epic Games"), tw, 0);
    pc5_text_wrap(c, &ui->fonts, PC5_FACE_BODY, tx, (int)y + 170, tw, 6, 40, C_DIM,
                  T("1. Connect your phone to the same network as the PS5 and scan this code. 2. On the page that opens, "
                    "open Epic Games sign-in and sign in. 3. Copy the authorizationCode text Epic shows next and paste it "
                    "into PC5's page."),
                  0);
    pc5_text_wrap(c, &ui->fonts, PC5_FACE_SMALL, tx, (int)y + 440, tw, 3, 32, C_DIM, ui->web_url, 0);
    if (ui->epic.signin_error[0])
        pc5_text_wrap(c, &ui->fonts, PC5_FACE_SMALL, tx, (int)y + 540, tw, 3, 32, C_BAD, TX(ui->epic.signin_error), 0);
    else
        pc5_text(c, &ui->fonts, PC5_FACE_BODY, tx, (int)y + 600, C_TEXT, T("Waiting for the sign-in"), tw, 0);
    spinner(c, x + tw + 20, y + 590, 16, ui->now, C_TEXT);
    qr_draw(c, &ui->web_qr, (int)(x + w) - 650, (int)y + 90, 580);
    Hint list[] = { { back_glyph(ui), T("Cancel") } };
    hints(ui, c, tx, (int)(y + h - 40), list, 1);
}

static void epic_draw_game(Pc5Ui *ui, Pc5Canvas *c)
{
    const Pc5EpicGame *g = ui->epic.menu < ui->epic.library.count ? &ui->epic.library.games[ui->epic.menu] : NULL;
    float w = 1180, h = 560, x = (W - w) / 2, y = (H - h) / 2;
    if (!g) return;
    dim(c, 150);
    panel(c, x, y, w, h);
    pc5_text(c, &ui->fonts, PC5_FACE_HEAD, (int)x + 64, (int)y + 110, C_TEXT, g->title, (int)w - 128, 0);
    const char *body = g->installed
                           ? T("Already installed in PC5. Download again to re-verify or refresh its files in the INSTALL folder.")
                           : T("PC5 downloads it from Epic Games into its INSTALL folder, checks each file with SHA-1, then "
                               "installs it as any other game. A download that stops resumes where it was next time.");
    pc5_text_wrap(c, &ui->fonts, PC5_FACE_BODY, (int)x + 64, (int)y + 190, (int)w - 128, 6, 42, C_DIM, body, 0);
    Hint list[] = { { accept_glyph(ui), T("Download and install") }, { back_glyph(ui), T("Back") } };
    hints(ui, c, (int)x + 64, (int)(y + h - 50), list, 2);
}

static void epic_draw_work(Pc5Ui *ui, Pc5Canvas *c)
{
    Pc5EpicStatus st;
    float w = 1180, h = 560, x = (W - w) / 2, y = (H - h) / 2;
    char title[PC5_NAME + 48], line[300], total[32];
    pc5_epic_status(ui->epic.job, &st);
    dim(c, 150);
    panel(c, x, y, w, h);
    pc5_tf(title, sizeof(title), "Downloading %s from Epic Games", st.title);
    pc5_text(c, &ui->fonts, PC5_FACE_HEAD, (int)x + 64, (int)y + 110, C_TEXT, title, (int)w - 128, 0);
    if (st.phase == PC5_EPIC_FAILED || st.phase == PC5_EPIC_CANCELLED) {
        pc5_text_wrap(c, &ui->fonts, PC5_FACE_BODY, (int)x + 64, (int)y + 190, (int)w - 128, 6, 42,
                      st.phase == PC5_EPIC_FAILED ? C_BAD : C_DIM,
                      st.phase == PC5_EPIC_CANCELLED ? T("Stopped. What was downloaded is kept: it goes on from there next time.")
                                                     : TX(st.error),
                      0);
        Hint list[] = { { accept_glyph(ui), T("OK") } };
        hints(ui, c, (int)x + 64, (int)(y + h - 50), list, 1);
        return;
    }
    const char *step = st.phase == PC5_EPIC_PLANNING ? T("Asking Epic Games what the game is made of")
                       : st.phase == PC5_EPIC_CHECKING ? T("Checking downloaded file")
                       : st.phase == PC5_EPIC_DOWNLOADING ? T("Downloading and checking each part")
                                                          : T("Finishing");
    pc5_text(c, &ui->fonts, PC5_FACE_LABEL, (int)x + 64, (int)y + 186, C_TEXT, step, (int)w - 128, 0);
    if ((st.phase == PC5_EPIC_DOWNLOADING || st.phase == PC5_EPIC_CHECKING) && st.total) {
        store_draw_progress(ui, c, x, y, w, st.done, st.total, st.files_done, st.files, &ui->epic.speed);
    } else {
        spinner(c, x + w - 100, y + 176, 22, ui->now, C_TEXT);
    }
    if (st.game_size) {
        pc5_size_text(st.game_size, total, sizeof(total));
        pc5_tf(line, sizeof(line), "Installed it takes %s", total);
        pc5_text(c, &ui->fonts, PC5_FACE_SMALL, (int)x + 64, (int)y + 392, C_DIM, line, (int)w - 128, 0);
    }
    Hint list[] = { { G_SQUARE, T("Stop") }, { back_glyph(ui), T("Leave it running") } };
    hints(ui, c, (int)x + 64, (int)(y + h - 50), list, 2);
}

static void epic_draw(Pc5Ui *ui, Pc5Canvas *c)
{
    switch (ui->screen) {
    case S_EPIC: epic_draw_list(ui, c); break;
    case S_EPIC_SIGNIN: epic_draw_signin(ui, c); break;
    case S_EPIC_GAME: epic_draw_game(ui, c); break;
    case S_EPIC_WORK: epic_draw_work(ui, c); break;
    case S_EPIC_SIGNOUT: {
        float w = 1180, h = 460, x = (W - w) / 2, y = (H - h) / 2;
        dim(c, 150);
        panel(c, x, y, w, h);
        pc5_text(c, &ui->fonts, PC5_FACE_HEAD, (int)x + 64, (int)y + 110, C_TEXT, T("Sign out of Epic Games?"), (int)w - 128, 0);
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

static void epic_destroy(Pc5Ui *ui)
{
    if (!ui->epic.ready) return;
    if (ui->epic.job) pc5_epic_end(ui->epic.job);
    ui->epic.job = NULL;
    if (ui->epic.load_thread_started) pthread_join(ui->epic.load_thread, NULL);
    pc5_epic_library_free(&ui->epic.library);
    pc5_epic_library_free(&ui->epic.loaded_library);
    pthread_mutex_destroy(&ui->epic.lock);
}
