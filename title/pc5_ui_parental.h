/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5's screens for parental control (pc5_parental.h, Settings › Parental control): the PIN
 * window and the page of games to lock.
 *
 * The first time Parental control is opened it asks for a new 4-digit PIN, then the same again,
 * and opens its page: Change PIN, Turn off parental control, and every game, locked or not.
 * From then on the PIN is asked to open that page, to start a locked game (from Home, the
 * Library, its menu's Play, its home screen tile, Run once more with detailed logging), to open
 * a locked game's menu (its settings, files, update and uninstall are there), to uninstall it
 * from Game maintenance, and to open the file manager. After PC5_PIN_TRIES wrong PINs in a row
 * it waits PC5_PIN_WAIT_S seconds. Included at the end of pc5_ui.c only. */

/* The PIN pad's keys: 1 to 9, then Cancel, 0 and Delete. */
enum { PIN_KEYS = 12, PIN_COLUMNS = 3, PIN_KEY_CANCEL = 9, PIN_KEY_ZERO = 10, PIN_KEY_DELETE = 11 };
enum { PIN_PROBLEM_NONE, PIN_PROBLEM_WRONG, PIN_PROBLEM_DIFFERENT, PIN_PROBLEM_SAVE };

/* Random bytes for a PIN's salt: the network's generator, or else the clock through SHA-256 (a
 * salt need only differ, not be secret). */
static int parental_random(void *data, size_t size)
{
    static unsigned counter;
    uint8_t digest[32];
    if (!pc5_net_random(data, size)) return 0;
    for (size_t at = 0; at < size; at += sizeof(digest)) {
        Pc5Sha256 sha;
        time_t now = time(NULL);
        void *where = &sha;
        counter++;
        pc5_sha256_init(&sha);
        pc5_sha256_update(&sha, &now, sizeof(now));
        pc5_sha256_update(&sha, &counter, sizeof(counter));
        pc5_sha256_update(&sha, &where, sizeof(where));
        pc5_sha256_final(&sha, digest);
        memcpy((uint8_t *)data + at, digest, size - at < sizeof(digest) ? size - at : sizeof(digest));
    }
    return 0;
}

/* The games in the library that are locked. */
static int parental_count(const Pc5Ui *ui)
{
    int n = 0;
    for (int i = 0; i < ui->library.count; i++) n += pc5_parental_locked(&ui->parental, ui->library.games[i].id);
    return n;
}

/* The seconds to wait before the PIN is taken again (only when it is checked, not a new one). */
static int pin_wait_now(const Pc5Ui *ui)
{
    return ui->pin_for == PIN_NEW || ui->pin_for == PIN_CONFIRM ? 0 : pc5_pin_wait(&ui->pin_tries, ui->now);
}

static void pin_clear(Pc5Ui *ui)
{
    memset(ui->pin, 0, sizeof(ui->pin));
    ui->pin_count = 0;
}

static void pin_open(Pc5Ui *ui, int purpose, Screen back)
{
    pin_clear(ui);
    ui->pin_for = purpose;
    ui->pin_back = back;
    ui->pin_key = 0;
    ui->pin_problem = PIN_PROBLEM_NONE;
    ui->pin_wait_shown = -1;
    if (purpose == PIN_NEW) memset(ui->pin_first, 0, sizeof(ui->pin_first));
    say(ui, "PC5 parental pin asked for=%d", purpose);
    go(ui, S_PIN);
}

/* 1 when the game id is locked and the PIN is asked first (then what asked goes on), 0 when it
 * can go on now: not locked, or the PIN was just given for it. */
static int parental_ask(Pc5Ui *ui, const char *id, int purpose, Screen back)
{
    if (ui->pin_passed) {
        ui->pin_passed = 0;
        return 0;
    }
    if (!pc5_parental_locked(&ui->parental, id)) return 0;
    int index = pc5_library_find(&ui->library, id);
    pc5_copy(ui->pin_game, sizeof(ui->pin_game), index >= 0 ? ui->library.games[index].title : id);
    if (purpose == PIN_MENU && id != ui->launch_id) pc5_copy(ui->launch_id, sizeof(ui->launch_id), id);
    say(ui, "PC5 parental locked game=%s", id);
    pin_open(ui, purpose, back);
    return 1;
}

/* Parental control's page, on its first game (or Change PIN when there are none). */
static void parental_page(Pc5Ui *ui)
{
    ui->menu = ui->library.count ? 2 : 0;
    ui->list_top = 0;
    go(ui, S_PARENTAL);
}

/* Settings › Parental control: a new PIN the first time, else the PIN. */
static void parental_open(Pc5Ui *ui)
{
    ui->pin_change = 0;
    pin_open(ui, ui->parental.on ? PIN_SETTINGS : PIN_NEW, S_SETTINGS);
}

/* The PIN typed is complete: what it was asked for. */
static void pin_done(Pc5Ui *ui)
{
    int purpose = ui->pin_for;

    if (purpose == PIN_NEW) {
        memcpy(ui->pin_first, ui->pin, sizeof(ui->pin_first));
        pin_clear(ui);
        ui->pin_for = PIN_CONFIRM;
        ui->pin_problem = PIN_PROBLEM_NONE;
        ui->dirty = 1;
        return;
    }
    if (purpose == PIN_CONFIRM) {
        if (strcmp(ui->pin, ui->pin_first)) {
            say(ui, "PC5 parental new pin: the two didn't match");
            pin_clear(ui);
            memset(ui->pin_first, 0, sizeof(ui->pin_first));
            ui->pin_for = PIN_NEW;
            ui->pin_problem = PIN_PROBLEM_DIFFERENT;
            ui->dirty = 1;
            return;
        }
        Pc5Parental *was = pc5_alloc(sizeof(*was));
        if (was) *was = ui->parental;
        if (pc5_parental_set_pin(&ui->parental, ui->pin, parental_random) || pc5_parental_save(ui->root, &ui->parental)) {
            say(ui, "PC5 problem parental: can't keep the PIN");
            if (was) ui->parental = *was;
            pc5_free(was);
            pin_clear(ui);
            ui->pin_for = PIN_NEW;
            ui->pin_problem = PIN_PROBLEM_SAVE;
            ui->dirty = 1;
            return;
        }
        pc5_free(was);
        memset(ui->pin_first, 0, sizeof(ui->pin_first));
        pin_clear(ui);
        say(ui, "PC5 parental pin set change=%d", ui->pin_change);
        if (ui->pin_change) message(ui, 1, T("The PIN is changed"), T("Use the new PIN from now on."), S_PARENTAL);
        else parental_page(ui);
        return;
    }
    /* The PIN asked for something: right, or wrong (a wait after a few). */
    int right = pc5_parental_check(&ui->parental, ui->pin);
    int wait = pc5_pin_tried(&ui->pin_tries, right, ui->now);
    pin_clear(ui);
    say(ui, "PC5 parental pin right=%d for=%d wait=%d", right, purpose, wait);
    if (!right) {
        ui->pin_problem = PIN_PROBLEM_WRONG;
        ui->dirty = 1;
        return;
    }
    switch (purpose) {
    case PIN_SETTINGS: parental_page(ui); break;
    case PIN_OFF:
        pc5_parental_clear(&ui->parental);
        if (pc5_parental_save(ui->root, &ui->parental)) {
            say(ui, "PC5 problem parental: can't delete its file");
            pc5_parental_load(ui->root, &ui->parental);
            message(ui, 0, T("Parental control is still on"), T("PC5 couldn't delete its file, pc5/parental.txt."), S_PARENTAL);
            break;
        }
        say(ui, "PC5 parental off");
        ui->page = 0;
        ui->menu = ROW_PARENTAL;
        message(ui, 1, T("Parental control is off"), T("The PIN is cleared and no game is locked."), S_SETTINGS);
        break;
    case PIN_PLAY:
        ui->pin_passed = 1;
        play(ui, ui->pin_back);
        break;
    case PIN_TILE: go(ui, S_LAUNCH); break;
    case PIN_MENU:
        ui->pin_passed = 1;
        game_menu_open(ui, ui->launch_id);
        break;
    case PIN_UNINSTALL:
        ui->button = 0;   /* Cancel first */
        ui->uninstall_back = S_UNINSTALL_LIST;
        go(ui, S_UNINSTALL_CONFIRM);
        break;
    case PIN_FILES: files_open(ui, 0); break;
    default: go(ui, ui->pin_back); break;
    }
    ui->pin_passed = 0;
}

static void pin_update(Pc5Ui *ui, uint32_t k, uint32_t accept, uint32_t back)
{
    int wait = pin_wait_now(ui);
    if (wait != ui->pin_wait_shown) {
        ui->pin_wait_shown = wait;
        ui->dirty = 1;
    }
    if (k & back) {
        say(ui, "PC5 parental pin cancelled for=%d", ui->pin_for);
        pin_clear(ui);
        go(ui, ui->pin_back);
        return;
    }
    /* The pad is drawn left to right in every language. */
    if (right_to_left()) {
        uint32_t lr = k & (PC5_KEY_LEFT | PC5_KEY_RIGHT);
        k = (k & ~(uint32_t)(PC5_KEY_LEFT | PC5_KEY_RIGHT)) | (lr & PC5_KEY_LEFT ? PC5_KEY_RIGHT : 0) |
            (lr & PC5_KEY_RIGHT ? PC5_KEY_LEFT : 0);
    }
    int row = ui->pin_key / PIN_COLUMNS, column = ui->pin_key % PIN_COLUMNS;
    if ((k & PC5_KEY_UP) && row > 0) row--;
    if ((k & PC5_KEY_DOWN) && row < PIN_KEYS / PIN_COLUMNS - 1) row++;
    if ((k & PC5_KEY_LEFT) && column > 0) column--;
    if ((k & PC5_KEY_RIGHT) && column < PIN_COLUMNS - 1) column++;
    if (row * PIN_COLUMNS + column != ui->pin_key) {
        ui->pin_key = row * PIN_COLUMNS + column;
        ui->dirty = 1;
    }
    int key = -1;
    if (k & PC5_KEY_SQUARE) key = PIN_KEY_DELETE;
    else if (k & accept) key = ui->pin_key;
    if (key < 0) return;
    ui->dirty = 1;
    if (key == PIN_KEY_CANCEL) {
        pin_clear(ui);
        go(ui, ui->pin_back);
        return;
    }
    if (key == PIN_KEY_DELETE) {
        if (ui->pin_count) ui->pin[--ui->pin_count] = 0;
        return;
    }
    if (wait > 0 || ui->pin_count >= PC5_PIN_DIGITS) return;
    ui->pin[ui->pin_count++] = (char)(key == PIN_KEY_ZERO ? '0' : '1' + key);
    ui->pin[ui->pin_count] = 0;
    if (ui->pin_problem != PIN_PROBLEM_SAVE) ui->pin_problem = PIN_PROBLEM_NONE;
    if (ui->pin_count == PC5_PIN_DIGITS) pin_done(ui);
}

static void parental_update(Pc5Ui *ui, uint32_t k, uint32_t accept, uint32_t back)
{
    int count = 2 + ui->library.count;
    if (list_move(&ui->menu, count, k)) ui->dirty = 1;
    if (k & back) {
        settings_open(ui, 0, ROW_PARENTAL);
    } else if (k & accept) {
        if (ui->menu == 0) {
            ui->pin_change = 1;
            pin_open(ui, PIN_NEW, S_PARENTAL);
        } else if (ui->menu == 1) {
            pin_open(ui, PIN_OFF, S_PARENTAL);
        } else if (ui->menu - 2 < ui->library.count) {
            const Pc5Game *game = &ui->library.games[ui->menu - 2];
            int locked = !pc5_parental_locked(&ui->parental, game->id);
            if (pc5_parental_lock(&ui->parental, game->id, locked) || pc5_parental_save(ui->root, &ui->parental)) {
                say(ui, "PC5 problem parental: can't keep the lock of %s", game->id);
                pc5_parental_load(ui->root, &ui->parental);
                message(ui, 0, T("The game's lock wasn't changed"), T("PC5 couldn't write pc5/parental.txt."), S_PARENTAL);
                return;
            }
            say(ui, "PC5 parental game=%s locked=%d", game->id, locked);
            ui->dirty = 1;
        }
    }
}

/* ---- drawing ----------------------------------------------------------------------------- */

static void parental_row(Pc5Ui *ui, Pc5Canvas *c, int i, float x, float y, float w, int chosen)
{
    (void)chosen;
    if (i < 2) {
        pc5_text(c, &ui->fonts, PC5_FACE_LABEL, (int)x, (int)y + 44, C_TEXT,
                 i == 0 ? T("Change PIN") : T("Turn off parental control"), (int)w, 0);
        pc5_text(c, &ui->fonts, PC5_FACE_SMALL, (int)x, (int)y + 78, C_DIM,
                 i == 0 ? T("Choose a new 4-digit PIN") : T("Clears the PIN and unlocks every game"), (int)w, 0);
        return;
    }
    const Pc5Game *game = &ui->library.games[i - 2];
    const Cover *cover = &ui->covers[i - 2];
    int locked = pc5_parental_locked(&ui->parental, game->id);
    if (cover->state && cover->picture.levels)
        pc5_draw_cover(c, &cover->picture, x, y + 50, 56, 84, 84, 6, 256, 256, 0);
    else
        pc5_round_rect(c, x, y + 8, 56, 84, 6, 0xff2a2f38u);
    pc5_text(c, &ui->fonts, PC5_FACE_LABEL, (int)x + 84, (int)y + 44, C_TEXT, game->title, (int)w - 84 - 60, 0);
    pc5_text(c, &ui->fonts, PC5_FACE_SMALL, (int)x + 84, (int)y + 78, locked ? C_WARN : C_DIM,
             locked ? T("Locked: the PIN is asked to play it") : T("Not locked"), (int)w - 84 - 60, 0);
    tick_box(c, x + w - 30, y + 36, locked);
}

static void parental_draw(Pc5Ui *ui, Pc5Canvas *c)
{
    int game = ui->menu >= 2 && ui->menu - 2 < ui->library.count;
    const char *what = !game ? T("Choose")
                       : pc5_parental_locked(&ui->parental, ui->library.games[ui->menu - 2].id) ? T("Unlock") : T("Lock");
    Hint list[] = { { accept_glyph(ui), what }, { back_glyph(ui), T("Back") } };
    list_panel(ui, c, T("Parental control"), 2 + ui->library.count, parental_row, "", "", list, 2, 112);
}

/* The PIN window: what it is for, the digits typed as dots, and the pad. */
static void pin_draw(Pc5Ui *ui, Pc5Canvas *c)
{
    char title[200], body[400], problem[200] = "";
    float w = 900, h = 880, x = (W - w) / 2, y = (H - h) / 2;
    int wait = pin_wait_now(ui);

    if (ui->pin_back == S_SETTINGS) settings_screen(ui, c);
    else if (ui->pin_back == S_PARENTAL) parental_draw(ui, c);
    switch (ui->pin_for) {
    case PIN_NEW:
        pc5_copy(title, sizeof(title), ui->pin_change ? T("Choose a new PIN") : T("Set up a parental control PIN"));
        pc5_copy(body, sizeof(body), T("Choose 4 digits. The PIN is asked to play the games you lock, and to open Parental control."));
        break;
    case PIN_CONFIRM:
        pc5_copy(title, sizeof(title), T("Enter the PIN again"));
        pc5_copy(body, sizeof(body), T("The same 4 digits, to be sure."));
        break;
    case PIN_OFF:
        pc5_copy(title, sizeof(title), T("Turn off parental control?"));
        pc5_copy(body, sizeof(body), T("Enter the PIN: it is cleared, and every game is unlocked."));
        break;
    case PIN_PLAY:
    case PIN_TILE:
    case PIN_MENU:
    case PIN_UNINSTALL:
        pc5_tf(title, sizeof(title), "%s is locked", ui->pin_game);
        pc5_copy(body, sizeof(body), ui->pin_for == PIN_MENU ? T("Enter the parental control PIN to open its menu.")
                                     : ui->pin_for == PIN_UNINSTALL ? T("Enter the parental control PIN to uninstall it.")
                                                                    : T("Enter the parental control PIN to play it."));
        break;
    case PIN_FILES:
        pc5_copy(title, sizeof(title), T("The file manager is locked"));
        pc5_copy(body, sizeof(body), T("Parental control is on. Enter its PIN to change or delete files."));
        break;
    default:
        pc5_copy(title, sizeof(title), T("Enter the parental control PIN"));
        pc5_copy(body, sizeof(body), T("Parental control is locked with a PIN."));
        break;
    }
    if (wait > 0) pc5_tf(problem, sizeof(problem), "Too many wrong PINs. Try again in %d seconds.", wait);
    else if (ui->pin_problem == PIN_PROBLEM_WRONG) pc5_copy(problem, sizeof(problem), T("Wrong PIN. Try again."));
    else if (ui->pin_problem == PIN_PROBLEM_DIFFERENT) pc5_copy(problem, sizeof(problem), T("The PINs didn't match. Choose one again."));
    else if (ui->pin_problem == PIN_PROBLEM_SAVE) pc5_copy(problem, sizeof(problem), T("PC5 couldn't keep the PIN. Try again."));

    dim(c, 170);
    panel(c, x, y, w, h);
    pc5_text(c, &ui->fonts, PC5_FACE_HEAD, (int)x + 64, (int)y + 100, C_TEXT, title, (int)w - 128, 0);
    pc5_text_wrap(c, &ui->fonts, PC5_FACE_BODY, (int)x + 64, (int)y + 156, (int)w - 128, 2, 42, C_DIM, body, 0);
    if (problem[0]) pc5_text(c, &ui->fonts, PC5_FACE_BODY, (int)(x + w / 2), (int)y + 262, C_BAD, problem, (int)w - 128, 1);

    /* the digits: a dot for each typed, the next one's box lit */
    float box = 96, gap = 28, bx = x + (w - (PC5_PIN_DIGITS * box + (PC5_PIN_DIGITS - 1) * gap)) / 2, by = y + 296;
    for (int i = 0; i < PC5_PIN_DIGITS; i++) {
        float at = bx + i * (box + gap);
        pc5_round_rect(c, at, by, box, box, 18, C_ROW);
        pc5_round_frame(c, at, by, box, box, 18, i == ui->pin_count && !wait ? 3 : 1.5f,
                        i == ui->pin_count && !wait ? C_ACCENT : C_EDGE);
        if (i < ui->pin_count) pc5_circle(c, at + box / 2, by + box / 2, 13, C_TEXT);
    }

    /* the pad */
    static const char *const digits[] = { "1", "2", "3", "4", "5", "6", "7", "8", "9" };
    float kw = 200, kh = 76, kg = 16, kx = x + (w - (PIN_COLUMNS * kw + (PIN_COLUMNS - 1) * kg)) / 2, ky = by + box + 48;
    for (int i = 0; i < PIN_KEYS; i++) {
        float px = kx + (i % PIN_COLUMNS) * (kw + kg), py = ky + (i / PIN_COLUMNS) * (kh + kg);
        const char *label = i < 9 ? digits[i] : i == PIN_KEY_ZERO ? "0" : i == PIN_KEY_CANCEL ? T("Cancel") : T("Delete");
        int chosen = i == ui->pin_key, digit = i < 9 || i == PIN_KEY_ZERO;
        if (chosen) pc5_round_rect(c, px, py, kw, kh, 20, 0xffeef0f4u);
        else pc5_round_rect(c, px, py, kw, kh, 20, C_ROW);
        pc5_text(c, &ui->fonts, digit ? PC5_FACE_HEAD : PC5_FACE_LABEL, (int)(px + kw / 2), (int)py + (digit ? 52 : 48),
                 chosen ? 0xff111318u : digit && wait ? C_FAINT : C_TEXT, label, (int)kw - 24, 1);
    }
    Hint list[] = { { accept_glyph(ui), T("Enter") }, { G_SQUARE, T("Delete") }, { back_glyph(ui), T("Cancel") } };
    hints(ui, c, (int)x + 64, (int)(y + h - 44), list, 3);
}
