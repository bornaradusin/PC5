/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5's screens for a game's installer (pc5_inno.h), chosen in Install games (from USB or the
 * INSTALL folder): its setup data read, a question, then its files unpacked, on a thread of their
 * own, into a folder in PC5's INSTALL folder, from where PC5's own install takes them as it takes
 * a Steam download. A folder of installers (the game's, its DLC's) is unpacked into one game
 * folder, the game's first. The files go into .unpacking-<name> and the folder gets its name when
 * every file is in and checked; stopped or failed, what was unpacked is deleted.
 *
 * A game sent as one .zip (pc5_gamezip.h, #1015) goes the same way: unpacked into the INSTALL
 * folder it is in (the console's when it is elsewhere on a USB drive), its one top folder's
 * contents straight into the game's folder. The zip is deleted, wherever it is, once the game
 * unpacked from it is installed (unpack_zip_installed): never before, and never when the unpack
 * or the install failed or was stopped. Stopped, failed or the console turned off, the zip is as
 * it was and what was unpacked is deleted (now, or by the next unpack of the same name).
 * Included at the
 * end of pc5_ui.c only, after pc5_ui_steam.h (steam_hand_to_install) and pc5_ui_gog.h
 * (gog_language: the player's language as the installers are asked for it). */

static void unpack_say_error(Pc5Ui *ui, const char *what, const char *error)
{
    say(ui, "PC5 installer %s: %s", what, error);
}

/* The game's name as a folder's: no characters Windows doesn't allow, no spaces or dots at its ends. */
static void unpack_folder_name(const char *title, char *out, size_t size)
{
    size_t at = 0;
    for (const char *p = title; *p && at + 1 < size; p++) {
        unsigned char c = (unsigned char)*p;
        out[at++] = (c < 0x20 || strchr(":*?\"<>|/\\", c)) ? ' ' : (char)c;
    }
    out[at] = 0;
    while (at && (out[at - 1] == ' ' || out[at - 1] == '.')) out[--at] = 0;
    size_t start = 0;
    while (out[start] == ' ' || out[start] == '.') start++;
    memmove(out, out + start, strlen(out + start) + 1);
    if (!out[0]) pc5_copy(out, size, "Game");
}

/* ---- installers unpacked before ---- */

/* An installer's line in root/pc5/installers.txt: the time it was last changed, then its path. */
static int unpack_key(const Pc5Source *source, char *out, size_t size)
{
    struct stat st;
    if (stat(source->path, &st)) return -1;
    return pc5_format(out, size, "%lld %s\n", (long long)st.st_mtime, source->path);
}

/* Has PC5 unpacked this installer (as it is now) before? */
static int unpack_known(const Pc5Ui *ui, const Pc5Source *source)
{
    char file[PC5_PATH], key[PC5_PATH + 32];
    Pc5Buf list = { 0 };
    int known = 0;
    if (unpack_key(source, key, sizeof(key)) || pc5_format(file, sizeof(file), "%s/pc5/installers.txt", ui->root)) return 0;
    if (!pc5_read_file(file, &list, 1 << 20) && list.len) {
        /* a whole line: at the start, or after another */
        const char *text = (const char *)list.data;
        for (const char *at = strstr(text, key); at && !known; at = strstr(at + 1, key))
            known = at == text || at[-1] == '\n';   /* the key ends with its line's \n */
    }
    pc5_buf_free(&list);
    return known;
}

static void unpack_remember(Pc5Ui *ui, const Pc5Source *source)
{
    char file[PC5_PATH], key[PC5_PATH + 32];
    Pc5Buf list = { 0 };
    if (unpack_known(ui, source) || unpack_key(source, key, sizeof(key)) ||
        pc5_format(file, sizeof(file), "%s/pc5/installers.txt", ui->root))
        return;
    (void)pc5_read_file(file, &list, 1 << 20);
    /* the newest 200 kept */
    size_t lines = 0, from = 0;
    for (size_t i = 0; i < list.len; i++) lines += list.data[i] == '\n';
    for (size_t i = 0; i < list.len && lines >= 200; i++)
        if (list.data[i] == '\n') {
            from = i + 1;
            lines--;
        }
    Pc5Buf out = { 0 };
    if (!pc5_buf_put(&out, list.data ? list.data + from : (const uint8_t *)"", list.len - from) && !pc5_buf_puts(&out, key))
        (void)pc5_write_file(file, out.data, out.len);
    pc5_buf_free(&out);
    pc5_buf_free(&list);
}

/* ---- the unpack, on a thread ---- */

static void *unpack_main(void *arg)
{
    Pc5Ui *ui = arg;
    UnpackUi *u = &ui->unpack;
    char error[PC5_ERROR] = "";
    int r = 0;
    /* what an earlier unpack of the same name left, stopped by PC5 closing */
    Pc5Remove old;
    memset(&old, 0, sizeof(old));
    if (!pc5_tree_delete_begin(&old, u->staging))
        while (pc5_remove_step(&old, 200)) {}
    pc5_remove_end(&old);
    for (int i = 0; i < u->count && !r; i++) {
        atomic_store(&u->at, i);
        if (u->progress[i].cancel) r = 1;
        else if (u->zip) r = pc5_gamezip_unpack(u->setups[i], u->staging, &u->progress[i], error, sizeof(error));
        else r = pc5_inno_unpack(u->setups[i], u->language, u->staging, &u->progress[i], error, sizeof(error));
    }
    if (!r && u->zip) sync();   /* every file on the disk before the zip goes */
    if (!r && rename(u->staging, u->folder)) {
        pc5_tf(error, sizeof(error), "PC5 couldn't name the game's folder: %s.", strerror(errno));
        r = -1;
    }
    if (r) {
        /* nothing half done is left in the INSTALL folder */
        atomic_store(&u->tidying, 1);
        Pc5Remove remove;
        memset(&remove, 0, sizeof(remove));
        if (!pc5_tree_delete_begin(&remove, u->staging))
            while (pc5_remove_step(&remove, 200)) {}
        pc5_remove_end(&remove);
    }
    pc5_copy(u->error, sizeof(u->error), error);
    atomic_store(&u->state, r == 0 ? UNPACK_DONE : r > 0 ? UNPACK_CANCELLED : UNPACK_FAILED);
    return NULL;
}

static void unpack_stop(UnpackUi *u)
{
    for (int i = 0; i < u->count; i++) u->progress[i].cancel = 1;
}

static void unpack_join(Pc5Ui *ui)
{
    if (!ui->unpack.thread_started) return;
    pthread_join(ui->unpack.thread, NULL);
    ui->unpack.thread_started = 0;
}

static void unpack_destroy(Pc5Ui *ui)
{
    unpack_stop(&ui->unpack);
    unpack_join(ui);
}

/* ---- the screens ---- */

/* The installer(s) of the source chosen: read, then the question (S_UNPACK_ASK). */
static void unpack_read(Pc5Ui *ui)
{
    UnpackUi *u = &ui->unpack;
    const Pc5Source *source = &ui->sources[ui->menu];
    char error[PC5_ERROR] = "";
    unpack_join(ui);
    u->source = *source;
    memset(u->progress, 0, sizeof(u->progress));
    u->bytes = 0;
    u->files = 0;
    pc5_copy(u->language, sizeof(u->language), gog_language());
    u->zip = source->setup == PC5_SETUP_ZIP;
    if (u->zip) {
        pc5_copy(u->setups[0], sizeof(u->setups[0]), source->path);
        u->count = 1;
        if (pc5_gamezip_read(source->path, &u->zip_info, error, sizeof(error))) {
            unpack_say_error(ui, "zip read", error);
            message(ui, 0, T("PC5 can't unpack that zip"), TX(error), S_SOURCES);
            return;
        }
        say(ui, "PC5 zip %s: name=%s top=%d files=%u folders=%u programs=%u bytes=%llu", source->path, u->zip_info.name,
            u->zip_info.top, u->zip_info.files, u->zip_info.folders, u->zip_info.programs,
            (unsigned long long)u->zip_info.bytes);
        memset(&u->info[0], 0, sizeof(u->info[0]));
        pc5_copy(u->info[0].name, sizeof(u->info[0].name), u->zip_info.name);
        u->info[0].bytes = u->bytes = u->zip_info.bytes;
        u->info[0].files = u->files = u->zip_info.files;
        pc5_copy(u->title, sizeof(u->title), u->zip_info.name);
        ui->button = 1;   /* Unpack */
        go(ui, S_UNPACK_ASK);
        return;
    }
    u->count = pc5_source_setups(source, u->setups, UNPACK_SETUPS);
    if (!u->count) {
        message(ui, 0, T("PC5 can't read that installer"), T("Check that the USB drive is still plugged in."), S_SOURCES);
        return;
    }
    for (int i = 0; i < u->count; i++) {
        if (pc5_inno_read(u->setups[i], u->language, &u->info[i], error, sizeof(error))) {
            unpack_say_error(ui, "read", error);
            message(ui, 0, T("PC5 can't unpack that installer"), TX(error), S_SOURCES);
            return;
        }
        say(ui, "PC5 installer %s: name=%s inno=%s language=%s files=%u bytes=%llu gog=%d", u->setups[i], u->info[i].name,
            u->info[i].version, u->info[i].language, u->info[i].files, (unsigned long long)u->info[i].bytes, u->info[i].gog);
        u->bytes += u->info[i].bytes;
        u->files += u->info[i].files;
    }
    pc5_copy(u->title, sizeof(u->title), u->info[0].name[0] ? u->info[0].name : source->name);
    ui->button = 1;   /* Unpack */
    go(ui, S_UNPACK_ASK);
}

/* The folders it goes into, then the thread. */
static void unpack_begin(Pc5Ui *ui)
{
    UnpackUi *u = &ui->unpack;
    char name[PC5_NAME], size_text[32], free_text[32], body[400];
    uint64_t free_bytes = 0;
    if (!ui->install_dir[0]) {
        message(ui, 0, u->zip ? T("The zip can't be unpacked") : T("The installer can't be unpacked"),
                T("PC5's INSTALL folder isn't there."), S_SOURCES);
        return;
    }
    /* A zip in an INSTALL folder (the console's or a USB drive's) is unpacked beside it, on the
     * same drive; anything else in the console's. */
    pc5_copy(u->into, sizeof(u->into), ui->install_dir);
    u->zip_drop = 0;
    if (u->zip) {
        char dir[PC5_PATH];
        const char *folders[PC5_DRIVES + 2];
        pc5_copy(dir, sizeof(dir), u->setups[0]);
        char *slash = strrchr(dir, '/');
        if (slash) *slash = 0;
        for (int i = 0, count = install_folders(ui, folders); i < count; i++)
            if (!strcmp(folders[i], dir)) {
                pc5_copy(u->into, sizeof(u->into), dir);
                u->zip_drop = 1;
            }
    }
    /* its files, then room to spare */
    if (!pc5_free_bytes(u->into, &free_bytes) && free_bytes < u->bytes + (64u << 20)) {
        pc5_size_text(u->bytes, size_text, sizeof(size_text));
        pc5_size_text(free_bytes, free_text, sizeof(free_text));
        pc5_tf(body, sizeof(body), "The game's files take %s and the console has %s free.", size_text, free_text);
        message(ui, 0, T("Not enough space"), body, S_SOURCES);
        return;
    }
    unpack_folder_name(u->title, name, sizeof(name));
    int taken = 1;
    for (int n = 1; n < 100 && taken; n++) {
        char candidate[PC5_NAME + 8];
        if (n == 1) pc5_copy(candidate, sizeof(candidate), name);
        else pc5_format(candidate, sizeof(candidate), "%s (%d)", name, n);
        if (pc5_join(u->folder, sizeof(u->folder), u->into, candidate) ||
            pc5_format(u->staging, sizeof(u->staging), "%s/.unpacking-%s", u->into, candidate))
            break;
        taken = pc5_exists(u->folder);
    }
    if (taken) {
        message(ui, 0, u->zip ? T("The zip can't be unpacked") : T("The installer can't be unpacked"),
                T("A folder of that name is already in the INSTALL folder."), S_SOURCES);
        return;
    }
    memset(u->progress, 0, sizeof(u->progress));
    u->error[0] = 0;
    atomic_store(&u->at, 0);
    atomic_store(&u->tidying, 0);
    atomic_store(&u->state, UNPACK_RUNNING);
    if (pc5_thread_start(&u->thread, unpack_main, ui, 0)) {
        message(ui, 0, u->zip ? T("The zip can't be unpacked") : T("The installer can't be unpacked"),
                T("PC5 couldn't start unpacking it."), S_SOURCES);
        return;
    }
    u->thread_started = 1;
    say(ui, "PC5 %s unpack begin title=%s installers=%d into=%s", u->zip ? "zip" : "installer", u->title, u->count,
        u->folder);
    go(ui, S_UNPACK);
}

static void unpack_totals(const UnpackUi *u, uint64_t *done, uint64_t *total, uint32_t *files_done)
{
    *done = *total = 0;
    *files_done = 0;
    for (int i = 0; i < u->count; i++) {
        *done += u->progress[i].done;
        *total += u->progress[i].total ? u->progress[i].total : u->info[i].bytes;
        *files_done += u->progress[i].files_done;
    }
}

static void unpack_update(Pc5Ui *ui, uint32_t k, uint32_t accept, uint32_t back)
{
    UnpackUi *u = &ui->unpack;
    switch (ui->screen) {
    case S_UNPACK_READ:
        if (!ui->drawn) break;
        unpack_read(ui);
        break;
    case S_UNPACK_ASK:
        if (k & (PC5_KEY_LEFT | PC5_KEY_RIGHT)) { ui->button = !ui->button; ui->dirty = 1; }
        if (k & back) go(ui, S_SOURCES);
        else if (k & accept) {
            if (ui->button) unpack_begin(ui);
            else go(ui, S_SOURCES);
        }
        break;
    case S_UNPACK: {
        int state = atomic_load(&u->state);
        ui->dirty = 1;
        if (state == UNPACK_DONE) {
            unpack_join(ui);
            atomic_store(&u->state, UNPACK_IDLE);
            if (u->zip) {
                /* deleted once the game is installed from the folder */
                say(ui, "PC5 zip unpacked into %s, zip kept until the game is installed", u->folder);
                pc5_copy(u->zip_pending, sizeof(u->zip_pending), u->setups[0]);
                pc5_copy(u->zip_folder, sizeof(u->zip_folder), u->folder);
                unpack_remember(ui, &u->source);
            } else {
                say(ui, "PC5 installer unpacked into %s", u->folder);
                unpack_remember(ui, &u->source);
            }
            steam_hand_to_install(ui, u->folder);
        } else if (state == UNPACK_FAILED || state == UNPACK_CANCELLED) {
            if (k & (accept | back)) {
                unpack_join(ui);
                if (state == UNPACK_FAILED) unpack_say_error(ui, u->zip ? "zip unpack" : "unpack", u->error);
                else say(ui, "PC5 %s unpack stopped", u->zip ? "zip" : "installer");
                atomic_store(&u->state, UNPACK_IDLE);
                go(ui, S_SCAN);   /* the list, looked at again */
            }
        } else if (k & PC5_KEY_SQUARE) {
            unpack_stop(u);
        }
        break;
    }
    default:
        break;
    }
}

static void unpack_draw_work(Pc5Ui *ui, Pc5Canvas *c)
{
    UnpackUi *u = &ui->unpack;
    float w = 1180, h = 560, x = (W - w) / 2, y = (H - h) / 2;
    char title[PC5_NAME + 40], line[300], done_text[32], total_text[32];
    int state = atomic_load(&u->state);
    dim(c, 150);
    panel(c, x, y, w, h);
    pc5_tf(title, sizeof(title), "Unpacking %s", u->title);
    pc5_text(c, &ui->fonts, PC5_FACE_HEAD, (int)x + 64, (int)y + 110, C_TEXT, title, (int)w - 128, 0);
    if (state == UNPACK_FAILED || state == UNPACK_CANCELLED) {
        pc5_text_wrap(c, &ui->fonts, PC5_FACE_BODY, (int)x + 64, (int)y + 190, (int)w - 128, 6, 42,
                      state == UNPACK_FAILED ? C_BAD : C_DIM,
                      state == UNPACK_FAILED      ? TX(u->error)
                      : u->zip                    ? T("Stopped. What was unpacked was deleted; the zip is as it was.")
                                                  : T("Stopped. What was unpacked was deleted; the installer is as it was."),
                      0);
        Hint list[] = { { accept_glyph(ui), T("OK") } };
        hints(ui, c, (int)x + 64, (int)(y + h - 50), list, 1);
        return;
    }
    int stopping = u->count && u->progress[0].cancel;
    if (atomic_load(&u->tidying) || stopping) {
        pc5_text(c, &ui->fonts, PC5_FACE_LABEL, (int)x + 64, (int)y + 186, C_TEXT, T("Stopping: deleting what was unpacked"),
                 (int)w - 128, 0);
        spinner(c, x + w - 100, y + 176, 22, ui->now, C_TEXT);
        return;
    }
    uint64_t done, total;
    uint32_t files_done;
    unpack_totals(u, &done, &total, &files_done);
    int at = atomic_load(&u->at);
    if (u->count > 1) pc5_tf(line, sizeof(line), "Installer %d of %d \xc2\xb7 unpacking and checking each file", at + 1, u->count);
    else pc5_copy(line, sizeof(line), T("Unpacking and checking each file"));
    pc5_text(c, &ui->fonts, PC5_FACE_LABEL, (int)x + 64, (int)y + 186, C_TEXT, line, (int)w - 128, 0);
    progress_bar(c, x + 64, y + 236, w - 128, total ? (double)done / (double)total : 0, pc5_mix(C_ACCENT, C_TEXT, 60));
    pc5_size_text(done, done_text, sizeof(done_text));
    pc5_size_text(total, total_text, sizeof(total_text));
    pc5_tf(line, sizeof(line), "%s of %s \xc2\xb7 file %u of %u", done_text, total_text, files_done, u->files);
    pc5_text(c, &ui->fonts, PC5_FACE_BODY, (int)x + 64, (int)y + 320, C_DIM, line, (int)w - 128, 0);
    pc5_text_wrap(c, &ui->fonts, PC5_FACE_SMALL, (int)x + 64, (int)y + 380, (int)w - 128, 3, 34, C_DIM,
                  u->zip ? T("Then PC5 installs the game as any other, and deletes the zip once the game is installed. Stopped, "
                             "the zip stays as it is.")
                         : T("Then PC5 installs the game as any other. The installer stays where it is: delete it once the game runs."),
                  0);
    Hint list[] = { { G_SQUARE, T("Stop") } };
    hints(ui, c, (int)x + 64, (int)(y + h - 50), list, 1);
}

static void unpack_draw(Pc5Ui *ui, Pc5Canvas *c)
{
    UnpackUi *u = &ui->unpack;
    switch (ui->screen) {
    case S_UNPACK_READ:
        busy_dialog(ui, c, ui->sources[ui->menu].name,
                    ui->sources[ui->menu].setup == PC5_SETUP_ZIP ? T("Reading the zip") : T("Reading the installer"), 0);
        break;
    case S_UNPACK_ASK: {
        char title[PC5_NAME + 40], body[700], size_text[32];
        pc5_size_text(u->bytes, size_text, sizeof(size_text));
        pc5_tf(title, sizeof(title), "Unpack %s?", u->title);
        if (u->zip)
            pc5_tf(body, sizeof(body), "PC5 unpacks the zip (%u files, %s) into a folder in the INSTALL folder, checking "
                   "each file, then installs the game as any other. The zip is deleted once the game is installed.",
                   u->files, size_text);
        else if (u->count > 1)
            pc5_tf(body, sizeof(body), "PC5 unpacks its %d installers (the game's first, then its extras: %u files, %s) into "
                   "a folder in its INSTALL folder, then installs the game as any other. Setup itself isn't run, so what "
                   "it would do besides copying the game's files is left out.", u->count, u->files, size_text);
        else
            pc5_tf(body, sizeof(body), "PC5 unpacks the installer (%u files, %s) into a folder in its INSTALL folder, then "
                   "installs the game as any other. Setup itself isn't run, so what it would do besides copying the game's "
                   "files is left out.", u->files, size_text);
        confirm_dialog(ui, c, title, body, T("Cancel"), T("Unpack"), 0, NULL);
        break;
    }
    case S_UNPACK: unpack_draw_work(ui, c); break;
    default: break;
    }
}

/* An install finished (installed: it went well): when it was the game unpacked from a zip, the zip
 * is deleted now, wherever it is; a failed or stopped install leaves it as it was. */
static void unpack_zip_installed(Pc5Ui *ui, const char *source, int installed)
{
    UnpackUi *u = &ui->unpack;
    if (!u->zip_pending[0] || !source || strcmp(source, u->zip_folder)) return;
    if (!installed) {
        say(ui, "PC5 zip kept: the game from %s wasn't installed", u->zip_folder);
        return;
    }
    if (unlink(u->zip_pending)) say(ui, "PC5 zip %s couldn't be deleted: %s", u->zip_pending, strerror(errno));
    else {
        sync();
        say(ui, "PC5 zip deleted (its game is installed): %s", u->zip_pending);
    }
    u->zip_pending[0] = u->zip_folder[0] = 0;
}
