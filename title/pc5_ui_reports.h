/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC5's GitHub side, included at the end of pc5_ui.c:
 *   - Settings › Network › GitHub account: linked with GitHub's device flow, straight with GitHub.
 *     The token is kept on the console (pc5_play.h); PC5's results server is shown it only to check
 *     with GitHub whose it is, and keeps only the account's name's hash (github_linked_sync).
 *   - Report: a problem with the game just played, opened on GitHub as the player (or added to
 *     the issue open about it), after checks that may make it needless.
 *   - The confirmed failures the results server names for this console (/v1/status), opened or
 *     joined as the player, so they hear about them.
 *   - Settings › Network › My reports, and notices when PC5 opens: what changed on them.
 *   - A game run once more with detailed logging when its issue wants the log (/v1/wanted).
 * Issues need a linked account: an unlinked console only sends its anonymous results. */

enum { LINK_IDLE, LINK_ASKING, LINK_SHOWING, LINK_DONE, LINK_FAILED, LINK_UNLINKED, LINK_UNLINK_ASK };

/* Report's steps (ui->rep.step, on S_REPORTING). */
enum { REP_LINK_ASK, REP_CHECKING, REP_JOIN_ASK, REP_WORKS_ASK, REP_KIND, REP_TYPING, REP_SENDING };
/* What sending did (ui->rep.result). */
enum { REP_SENT, REP_QUEUED, REP_REFUSED, REP_RELINK };

#define GITHUB_DEVICE_CODE "https://github.com/login/device/code"
#define GITHUB_ACCESS_TOKEN "https://github.com/login/oauth/access_token"
#define GITHUB_ISSUES "https://github.com/" PC5_GITHUB_REPO "/issues/"

static void settings_screen(Pc5Ui *ui, Pc5Canvas *c);
static void library_screen(Pc5Ui *ui, Pc5Canvas *c);
static void list_panel(Pc5Ui *ui, Pc5Canvas *c, const char *title, int count, RowFn row, const char *empty_title,
                       const char *empty_body, const Hint *hint_list, int hint_count, float row_h);
static void confirm_dialog(Pc5Ui *ui, Pc5Canvas *c, const char *title, const char *body, const char *one,
                           const char *two, int danger, const Pc5Picture *thumb);
static void busy_dialog(Pc5Ui *ui, Pc5Canvas *c, const char *title, const char *line, int can_back);
static int qr_draw(Pc5Canvas *c, const Pc5Qr *qr, int x, int y, int box);
static void game_menu_screen(Pc5Ui *ui, Pc5Canvas *c, int row);

/* ---- GitHub, as the player ---------------------------------------------------------------------- */

static int github_form(const char *url, const char *form, Pc5Buf *out, int *status)
{
    *status = 0;
    memset(out, 0, sizeof(*out));
    return pc5_net_request(NULL, "POST", url, "application/x-www-form-urlencoded", form, strlen(form), out, 16384, status,
                           NULL, NULL, 0);
}

static int64_t form_number(const Pc5Buf *form, const char *key)
{
    char value[32];
    if (!form->data || pc5_form_value((const char *)form->data, form->len, key, value, sizeof(value))) return 0;
    return atoll(value);
}

/* A token GitHub gave (device flow or refresh) into token: 0, or -1 when the answer has none. */
static int github_token_take(const Pc5Buf *answer, Pc5GithubToken *token)
{
    int64_t now = (int64_t)time(NULL), expires, refresh_expires;
    if (!answer->data || pc5_form_value((const char *)answer->data, answer->len, "access_token", token->access,
                                        sizeof(token->access)) || !token->access[0])
        return -1;
    if (pc5_form_value((const char *)answer->data, answer->len, "refresh_token", token->refresh, sizeof(token->refresh)))
        token->refresh[0] = 0;
    expires = form_number(answer, "expires_in");
    refresh_expires = form_number(answer, "refresh_token_expires_in");
    token->expires = expires > 0 ? now + expires : 0;
    token->refresh_expires = refresh_expires > 0 ? now + refresh_expires : 0;
    return 0;
}

/* "Bearer <token>" into auth, the token renewed first when it ran out (or renew): 0, or -1 when the
 * console isn't linked, or its token can't be renewed (link again). */
static int github_auth(const char *root, char *auth, size_t size, int renew)
{
    Pc5GithubToken token;
    int64_t now = (int64_t)time(NULL);
    if (pc5_github_token_load(root, &token) || !token.access[0]) return -1;
    if (renew || (token.expires && now > token.expires - 60)) {
        char form[600];
        Pc5Buf answer;
        int status, rc;
        if (!token.refresh[0] || (token.refresh_expires && now > token.refresh_expires)) return -1;
        if (pc5_format(form, sizeof(form), "client_id=%s&grant_type=refresh_token&refresh_token=%s", PC5_GITHUB_CLIENT_ID,
                       token.refresh))
            return -1;
        rc = github_form(GITHUB_ACCESS_TOKEN, form, &answer, &status);
        rc = rc || status != 200 || github_token_take(&answer, &token) || pc5_github_token_save(root, &token);
        pc5_buf_free(&answer);
        if (rc) return -1;
    }
    return pc5_format(auth, size, "Bearer %s", token.access);
}

/* GitHub's API as the player: GET (body NULL) or POST body (JSON) to path. 0 with its answer in out
 * and its status, -1 when no answer came, -2 when the console isn't linked or GitHub refused its
 * token (link again). */
static int github_api(const char *root, const char *path, const char *body, Pc5Buf *out, size_t max, int *status)
{
    char url[600], auth[300];
    memset(out, 0, sizeof(*out));
    *status = 0;
    if (pc5_format(url, sizeof(url), "%s%s", PC5_GITHUB_API, path)) return -1;
    for (int renew = 0; renew < 2; renew++) {
        int rc;
        if (github_auth(root, auth, sizeof(auth), renew)) return -2;
        pc5_buf_free(out);
        rc = body ? pc5_net_post_authorized(NULL, url, auth, "application/json", body, strlen(body), out, max, status)
                  : pc5_net_get_authorized(NULL, url, auth, out, max, status);
        if (rc) return -1;
        if (*status != 401) return 0;
    }
    return -2;
}

/* A comment as the player on issue: 0 posted, -1 no answer (try later), -2 link again, -3 refused. */
static int github_comment(const char *root, int issue, const char *text, size_t length)
{
    Pc5Buf body = { 0 }, answer;
    char path[128];
    int status = 0, rc;
    if (pc5_format(path, sizeof(path), "/repos/%s/issues/%d/comments", PC5_GITHUB_REPO, issue) ||
        pc5_buf_puts(&body, "{\"body\":") || pc5_play_json_string(&body, text, length) || pc5_buf_puts(&body, "}") ||
        pc5_buf_terminate(&body)) {
        pc5_buf_free(&body);
        return -3;
    }
    rc = github_api(root, path, (const char *)body.data, &answer, 65536, &status);
    pc5_buf_free(&body);
    pc5_buf_free(&answer);
    if (rc) return rc;
    return status == 201 ? 0 : -3;
}

/* A new issue as the player: its number, or -1 no answer, -2 link again, -3 refused. */
static int github_issue(const char *root, const char *title, const char *text, size_t length)
{
    Pc5Buf body = { 0 }, answer;
    Pc5Json json;
    char path[128], number[24] = "";
    int status = 0, rc;
    if (pc5_format(path, sizeof(path), "/repos/%s/issues", PC5_GITHUB_REPO) || pc5_buf_puts(&body, "{\"title\":") ||
        pc5_play_json_string(&body, title, strlen(title)) || pc5_buf_puts(&body, ",\"body\":") ||
        pc5_play_json_string(&body, text, length) || pc5_buf_puts(&body, "}") || pc5_buf_terminate(&body)) {
        pc5_buf_free(&body);
        return -3;
    }
    rc = github_api(root, path, (const char *)body.data, &answer, 262144, &status);
    pc5_buf_free(&body);
    if (!rc && status == 201 && answer.data && !pc5_json_parse(&json, (const char *)answer.data, answer.len, 8192)) {
        uint32_t token = pc5_json_get(&json, 0, "number");
        if (token) pc5_json_text(&json, token, number, sizeof(number));
        pc5_json_free(&json);
    }
    pc5_buf_free(&answer);
    if (rc) return rc;
    return atoi(number) > 0 ? atoi(number) : -3;
}

/* ---- issues waiting to be sent (Report offline) ---------------------------------------------------- */

/* <root>/pc5/github-outbox/<time>.txt: "<issue>\t<key>\n<title>\n<body>", issue 0 a new one. */
static int outbox_put(const char *root, int issue, const char *key, const char *title, const char *body, size_t length)
{
    char dir[PC5_PATH], path[PC5_PATH];
    Pc5Buf text = { 0 };
    int rc;
    if (pc5_format(dir, sizeof(dir), "%s/pc5/github-outbox", root) || pc5_mkdirs(dir) ||
        pc5_format(path, sizeof(path), "%s/%lld-%d.txt", dir, (long long)time(NULL), issue))
        return -1;
    rc = pc5_buf_printf(&text, "%d\t%s\n", issue, key) || pc5_buf_puts(&text, title) || pc5_buf_puts(&text, "\n") ||
         pc5_buf_put(&text, body, length) || pc5_write_file(path, text.data, text.len);
    pc5_buf_free(&text);
    return rc ? -1 : 0;
}

static void outbox_send(const char *root)
{
    char dir[PC5_PATH], path[PC5_PATH];
    DIR *d;
    struct dirent *entry;
    int sent = 0;
    if (pc5_format(dir, sizeof(dir), "%s/pc5/github-outbox", root) || !(d = opendir(dir))) return;
    while ((entry = readdir(d)) && sent < 5) {
        Pc5Buf text = { 0 };
        char *line, *title, *body, key[160] = "";
        int issue = 0, rc;
        if (entry->d_name[0] == '.' || pc5_format(path, sizeof(path), "%s/%s", dir, entry->d_name) ||
            pc5_read_file(path, &text, 1 << 20) || pc5_buf_terminate(&text)) {
            pc5_buf_free(&text);
            continue;
        }
        line = (char *)text.data;
        title = strchr(line, '\n');
        body = title ? strchr(title + 1, '\n') : NULL;
        if (!body || sscanf(line, "%d\t%159[^\n]", &issue, key) < 1) {
            pc5_buf_free(&text);
            unlink(path);
            continue;
        }
        *title++ = 0;
        *body++ = 0;
        rc = issue > 0 ? github_comment(root, issue, body, strlen(body)) : github_issue(root, title, body, strlen(body));
        if (rc == -1 || rc == -2) {   /* still offline, or not linked now: kept */
            pc5_buf_free(&text);
            break;
        }
        if (rc >= 0 && key[0]) {   /* an answer on My reports has no key: its issue is there already */
            Pc5MyIssue mine = { 0 };
            mine.number = issue > 0 ? issue : rc;
            mine.opened = issue <= 0;
            mine.open = 1;
            pc5_copy(mine.key, sizeof(mine.key), key);
            pc5_copy(mine.title, sizeof(mine.title), issue > 0 ? key : title);
            pc5_my_issues_add(root, &mine);
        }
        unlink(path);   /* sent, or refused (it would be again) */
        sent++;
        pc5_buf_free(&text);
    }
    closedir(d);
}

/* ---- the automatic issues: /v1/status, as the player ----------------------------------------------- */

static void json_text_of(const Pc5Json *json, uint32_t object, const char *key, char *out, size_t size)
{
    uint32_t token = pc5_json_get(json, object, key);
    if (!token || pc5_json_text(json, token, out, size)) out[0] = 0;
}

/* The confirmed failures this console is one of: each opened as the player when nobody has an issue
 * for it, or joined (once). The server learns only the issue's number (/v1/opened). */
static void github_auto(const char *root)
{
    char id[33], request[128];
    Pc5Json json;
    int status = 0, done = 0;
    if (!pc5_github_linked(root) || pc5_play_console_id(root, pc5_net_random, id) ||
        pc5_format(request, sizeof(request), "{\"console\":\"%s\"}", id))
        return;
    if (results_call("/v1/status", request, &json, &status)) return;
    uint32_t items = status == 200 ? pc5_json_get(&json, 0, "items") : 0;
    for (uint32_t i = 0; items && done < 3; i++) {
        uint32_t item = pc5_json_item(&json, items, i);
        char key[160], game[96], number[24], title[300], ask[200];
        size_t size = 65536;
        char *body = malloc(size);
        int issue, rc;
        if (!item || !body) {
            free(body);
            break;
        }
        json_text_of(&json, item, "key", key, sizeof(key));
        json_text_of(&json, item, "game", game, sizeof(game));
        json_text_of(&json, item, "issue", number, sizeof(number));
        issue = atoi(number);
        if (!key[0] || pc5_my_issues_has_key(root, key)) {
            free(body);
            continue;
        }
        Pc5MyIssue mine = { 0 };
        mine.open = 1;
        pc5_copy(mine.key, sizeof(mine.key), key);
        pc5_copy(mine.title, sizeof(mine.title), game);
        if (!issue) {
            /* An issue may be open about the game (another failure): joined, not one more. */
            Pc5Json found;
            Pc5Buf ask_body = { 0 };
            if (!pc5_buf_puts(&ask_body, "{\"key\":") && !pc5_play_json_string(&ask_body, game, strlen(game)) &&
                !pc5_buf_puts(&ask_body, "}") && !pc5_buf_terminate(&ask_body) &&
                !results_call("/v1/issue-for", (const char *)ask_body.data, &found, &status)) {
                json_text_of(&found, 0, "issue", number, sizeof(number));
                if (status == 200) issue = atoi(number);
                pc5_json_free(&found);
            }
            pc5_buf_free(&ask_body);
        }
        json_text_of(&json, item, "title", title, sizeof(title));
        json_text_of(&json, item, "body", body, size);
        if (!issue) {
            rc = title[0] && body[0] ? github_issue(root, title, body, strlen(body)) : -3;
            if (rc > 0) {
                mine.number = rc;
                mine.opened = 1;
                pc5_copy(mine.title, sizeof(mine.title), title);
                if (!pc5_format(ask, sizeof(ask), "{\"key\":\"%.150s\",\"issue\":%d}", key, rc))
                    (void)results_call("/v1/opened", ask, NULL, &status);
            }
        } else {
            /* The server's comment for it, or (an issue about the game found here) the failure's own
             * text with the mark of a join in place of the issue's. */
            char *comment = malloc(size);
            if (!comment) rc = -3;
            else {
                json_text_of(&json, item, "comment", comment, size);
                if (!comment[0] && body[0]) {
                    char *mark = strstr(body, "<!-- pc5-auto:");
                    if (mark) *mark = 0;
                    snprintf(comment, size, "The same failure on my console too.\n\n%s\n<!-- pc5-joined: %s -->", body, key);
                }
                rc = comment[0] ? github_comment(root, issue, comment, strlen(comment)) : -3;
                free(comment);
            }
            if (!rc) mine.number = issue;
        }
        free(body);
        if (rc == -1 || rc == -2) break;   /* offline, or the token was refused: next time */
        if (mine.number > 0) pc5_my_issues_add(root, &mine);
        done++;
    }
    pc5_json_free(&json);
}

/* ---- My reports' news ----------------------------------------------------------------------------- */

static int has_label(const Pc5Json *json, uint32_t labels, const char *name)
{
    char text[64];
    for (uint32_t i = 0;; i++) {
        uint32_t label = pc5_json_item(json, labels, i);
        if (!label) return 0;
        json_text_of(json, label, "name", text, sizeof(text));
        if (!strcasecmp(text, name)) return 1;
    }
}

static int text_has(const char *text, const char *word)
{
    size_t n = strlen(word);
    for (; *text; text++)
        if (!strncasecmp(text, word, n)) return 1;
    return 0;
}

/* The issues the linked account opened through PC5 (PC5 Reports, the GitHub App), newest first, as
 * GitHub lists them: into found (their state and labels as they are now, so nothing reads as new).
 * How many, or -1 when GitHub didn't answer. */
static int github_mine(const char *root, Pc5MyIssue *found, int max)
{
    char login[64], path[200];
    Pc5Buf answer;
    Pc5Json json;
    int status = 0, count = 0;
    pc5_play_account(root, login, sizeof(login));
    if (!login[0] || strspn(login, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-") != strlen(login) ||
        pc5_format(path, sizeof(path), "/repos/%s/issues?creator=%s&state=all&sort=created&direction=desc&per_page=%d",
                   PC5_GITHUB_REPO, login, max))
        return -1;
    if (github_api(root, path, NULL, &answer, 1 << 22, &status) || status != 200 || !answer.data ||
        pc5_json_parse(&json, (const char *)answer.data, answer.len, 32768)) {
        pc5_buf_free(&answer);
        return -1;
    }
    for (uint32_t i = 0; count < max; i++) {
        uint32_t issue = pc5_json_item(&json, 0, i), app, labels;
        char slug[64] = "", text[64];
        if (!issue) break;
        app = pc5_json_get(&json, issue, "performed_via_github_app");
        if (app) json_text_of(&json, app, "slug", slug, sizeof(slug));
        if (strcmp(slug, "pc5-reports") || pc5_json_get(&json, issue, "pull_request")) continue;
        Pc5MyIssue *mine = &found[count];
        memset(mine, 0, sizeof(*mine));
        json_text_of(&json, issue, "number", text, sizeof(text));
        mine->number = atoi(text);
        mine->opened = 1;
        json_text_of(&json, issue, "state", text, sizeof(text));
        mine->open = strcmp(text, "closed") != 0;
        labels = pc5_json_get(&json, issue, "labels");
        mine->fix_ready = labels && has_label(&json, labels, "fix ready");
        mine->fixed = labels && has_label(&json, labels, "fixed (automatic)");
        json_text_of(&json, issue, "comments", text, sizeof(text));
        mine->comments = atoll(text);
        json_text_of(&json, issue, "title", mine->title, sizeof(mine->title));
        if (mine->number > 0) count++;
    }
    pc5_json_free(&json);
    pc5_buf_free(&answer);
    return count;
}

/* Each issue of the player's asked about again (and the ones they opened through PC5 that the list
 * hasn't got, from GitHub); what changed in words into notices (a line each), and the first issue
 * with a reply to read (the owner's, a log asked for, a fix to test) into *reply (0 none). */
static void github_poll(const char *root, char *notices, size_t size, int *reply)
{
    Pc5MyIssue *list = calloc(PC5_MY_ISSUES, sizeof(*list)), *found = calloc(PC5_MY_ISSUES, sizeof(*found));
    int count, changed = 0, mine;
    notices[0] = 0;
    *reply = 0;
    if (!list || !found) {
        free(list);
        free(found);
        return;
    }
    count = pc5_my_issues_load(root, list, PC5_MY_ISSUES);
    mine = github_mine(root, found, PC5_MY_ISSUES);
    for (int i = 0; i < mine && !changed; i++) {   /* one the list hasn't got: added, and the list saved */
        int there = 0;
        for (int k = 0; k < count && !there; k++) there = list[k].number == found[i].number;
        changed = !there;
    }
    if (changed) count = pc5_my_issues_merge(list, count, PC5_MY_ISSUES, found, mine);
    free(found);
    for (int i = 0; i < count; i++) {
        Pc5MyIssue now = list[i];
        Pc5Buf answer;
        Pc5Json json;
        char path[160], text[64];
        int status, owner_said = 0, log_asked = 0, not_enough = 0;
        if (!list[i].open && !list[i].news) continue;   /* closed and seen: nothing more comes */
        if (pc5_format(path, sizeof(path), "/repos/%s/issues/%d", PC5_GITHUB_REPO, list[i].number)) continue;
        int rc = github_api(root, path, NULL, &answer, 262144, &status);
        if (rc == -1 || rc == -2) {
            pc5_buf_free(&answer);
            break;
        }
        if (status != 200 || !answer.data || pc5_json_parse(&json, (const char *)answer.data, answer.len, 8192)) {
            pc5_buf_free(&answer);
            continue;
        }
        json_text_of(&json, 0, "state", text, sizeof(text));
        now.open = strcmp(text, "closed") != 0;
        uint32_t labels = pc5_json_get(&json, 0, "labels");
        now.fix_ready = labels && has_label(&json, labels, "fix ready");
        now.fixed = labels && has_label(&json, labels, "fixed (automatic)");
        json_text_of(&json, 0, "comments", text, sizeof(text));
        now.comments = atoll(text);
        json_text_of(&json, 0, "title", now.title, sizeof(now.title));
        if (!now.title[0]) pc5_copy(now.title, sizeof(now.title), list[i].title);
        pc5_json_free(&json);
        pc5_buf_free(&answer);
        if (now.comments > list[i].comments) {
            /* the comments since: the page they start on (oldest first, 100 a page) */
            int64_t from = list[i].comments;
            if (!pc5_format(path, sizeof(path), "/repos/%s/issues/%d/comments?per_page=100&page=%lld", PC5_GITHUB_REPO,
                            list[i].number, (long long)(from / 100 + 1)) &&
                !github_api(root, path, NULL, &answer, 1 << 20, &status) && status == 200 && answer.data &&
                !pc5_json_parse(&json, (const char *)answer.data, answer.len, 65536)) {
                for (uint32_t k = (uint32_t)(from % 100);; k++) {
                    uint32_t comment = pc5_json_item(&json, 0, k), user;
                    char login[64] = "", *body = malloc(8192);
                    if (!comment || !body) {
                        free(body);
                        break;
                    }
                    user = pc5_json_get(&json, comment, "user");
                    if (user) json_text_of(&json, user, "login", login, sizeof(login));
                    json_text_of(&json, comment, "body", body, 8192);
                    if (!strcasecmp(login, PC5_GITHUB_OWNER)) owner_said = 1;
                    /* the owner's words, or the needs-log bot's mark */
                    if (pc5_comment_asks_log(body, !strcasecmp(login, PC5_GITHUB_OWNER))) log_asked = 1;
                    if (text_has(body, "fix doesn't seem to be enough") || text_has(body, "fix doesn\xe2\x80\x99t seem to be enough"))
                        not_enough = 1;
                    {   /* the player asked to test the fix in a PC5 (.github/scripts/auto_issues.py) */
                        char version[sizeof(now.fix_version)];
                        pc5_test_fix_version(body, version, sizeof(version));
                        if (version[0]) pc5_copy(now.fix_version, sizeof(now.fix_version), version);
                    }
                    free(body);
                }
                pc5_json_free(&json);
            }
            pc5_buf_free(&answer);
        }
        char news[300];
        pc5_issue_news(&list[i], &now, owner_said, log_asked, not_enough, news, sizeof(news));
        if (news[0]) {
            size_t n = strlen(notices);
            now.news = 1;
            if (!*reply && now.open && (owner_said || log_asked || strcmp(now.fix_version, list[i].fix_version)))
                *reply = now.number;
            if (n + strlen(news) + 2 < size) snprintf(notices + n, size - n, "%s%s", n ? "\n" : "", news);
        }
        if (memcmp(&now, &list[i], sizeof(now))) list[i] = now, changed = 1;
    }
    if (changed) pc5_my_issues_save(root, list, count);
    free(list);
}

/* ---- the linked account on PC5's results server ------------------------------------------------------ */

/* Issues opened on GitHub's site are kept only from accounts linked to PC5 on a console
 * (.github/scripts/linked_check.py asks the server). Linked: the console's token goes to the server
 * over HTTPS when it's linked (force) and once a day after; the server asks GitHub whose it is and
 * keeps only that account's name's hash (pc5_github_linked_body), so no console can claim another
 * account. The name is asked of GitHub again here too (a renamed account: told again at once). Not
 * linked any more, or GitHub refused the token: what was told is taken back. login: the account's
 * name when it was just linked. */
static void github_linked_sync(const char *root, const char *login, int force)
{
    char id[33], body[400], hash[65], name[64] = "", auth[300];
    int status = 0, rc = 0;
    int64_t now = (int64_t)time(NULL);
    if (pc5_github_linked(root)) {
        if (login && login[0]) pc5_copy(name, sizeof(name), login);
        else pc5_play_account(root, name, sizeof(name));
        if (pc5_github_login_hash(name, hash) || (!force && !pc5_github_linked_due(root, now, hash))) return;
        if (!login || !login[0]) {   /* the account as GitHub has it now */
            Pc5Buf user;
            Pc5Json json;
            rc = github_api(root, "/user", NULL, &user, 65536, &status);
            if (!rc && status == 200 && user.data && !pc5_json_parse(&json, (const char *)user.data, user.len, 2048)) {
                json_text_of(&json, 0, "login", name, sizeof(name));
                pc5_json_free(&json);
            } else if (!rc) {
                name[0] = 0;
            }
            pc5_buf_free(&user);
            if (rc == -1 || (!rc && !name[0])) return;   /* offline, or no answer worth keeping: next time */
            if (!rc && pc5_github_login_hash(name, hash)) return;
        }
        if (!rc) {
            /* the token as it is now (renewed above when it had run out), without "Bearer " */
            rc = github_auth(root, auth, sizeof(auth), 0) || strncmp(auth, "Bearer ", 7) ||
                 pc5_github_linked_body(root, pc5_net_random, auth + 7, body, sizeof(body));
            memset(auth, 0, sizeof(auth));
            if (rc || results_call("/v1/linked", body, NULL, &status) || status != 200) {
                memset(body, 0, sizeof(body));
                return;
            }
            memset(body, 0, sizeof(body));
            (void)pc5_github_linked_mark(root, now, hash);
            return;
        }
        /* rc -2: GitHub refused the token: not linked as far as anyone can tell */
    }
    if (!pc5_github_linked_told(root) || pc5_play_console_id(root, pc5_net_random, id) ||
        pc5_format(body, sizeof(body), "{\"console\":\"%s\"}", id))
        return;
    if (!results_call("/v1/link/forget", body, NULL, &status) && status == 200) pc5_github_linked_clear(root);
}

/* ---- the sender's thread: after the results, the player's issues --------------------------------- */

/* Called on the results' thread once they are sent: the detailed logs waiting, the linked account
 * on the results server, and when the console is linked, Report's issues waiting and the confirmed
 * failures. */
static void github_after_send(const char *root)
{
    (void)pc5_play_send_dir(root, "full-logs", PC5_FULL_LOG_URL, share_post, NULL);
    github_linked_sync(root, NULL, 0);
    if (!pc5_github_linked(root)) return;
    outbox_send(root);
    github_auto(root);
}

/* ---- Settings › Network › GitHub account ---------------------------------------------------------- */

typedef struct LinkJob {
    Pc5Ui *ui;
    char root[PC5_PATH];
    int forget;
} LinkJob;

static void *link_worker(void *arg)
{
    LinkJob *job = arg;
    Pc5Ui *ui = job->ui;
    char form[400], device[128], code[16], error[64], login[64] = "";
    Pc5Buf answer = { 0 };
    int status = 0, result = LINK_FAILED;

    if (job->forget) {
        char id[33], body[96];
        pc5_github_forget(job->root);
        result = LINK_UNLINKED;
        /* forgotten on PC5's results server too (and what an older PC5 linked through it): offline,
         * github_linked_sync takes it back later */
        if (!pc5_play_console_id(job->root, pc5_net_random, id) && !pc5_format(body, sizeof(body), "{\"console\":\"%s\"}", id) &&
            !results_call("/v1/link/forget", body, NULL, &status) && status == 200)
            pc5_github_linked_clear(job->root);
        goto done;
    }
    if (pc5_format(form, sizeof(form), "client_id=%s", PC5_GITHUB_CLIENT_ID) ||
        github_form(GITHUB_DEVICE_CODE, form, &answer, &status) || status != 200 || !answer.data ||
        pc5_form_value((const char *)answer.data, answer.len, "device_code", device, sizeof(device)) ||
        pc5_form_value((const char *)answer.data, answer.len, "user_code", code, sizeof(code))) {
        say(ui, "PC5 github link failed status=%d", status);
        goto done;
    }
    {
        int wait = (int)form_number(&answer, "interval"), left = (int)form_number(&answer, "expires_in");
        if (wait < 5) wait = 5;
        if (left <= 0) left = 900;
        pc5_buf_free(&answer);
        pc5_copy(ui->link.code, sizeof(ui->link.code), code);
        atomic_store(&ui->link.state, LINK_SHOWING);
        if (pc5_format(form, sizeof(form),
                       "client_id=%s&device_code=%s&grant_type=urn%%3Aietf%%3Aparams%%3Aoauth%%3Agrant-type%%3Adevice_code",
                       PC5_GITHUB_CLIENT_ID, device))
            goto done;
        /* Asked every interval seconds until the player entered the code, it ran out or they left. */
        while (left > 0 && !atomic_load(&ui->link.stop)) {
            Pc5GithubToken token = { 0 };
            for (int i = 0; i < wait * 4 && !atomic_load(&ui->link.stop); i++) usleep(250000);
            left -= wait;
            if (atomic_load(&ui->link.stop) || github_form(GITHUB_ACCESS_TOKEN, form, &answer, &status)) {
                pc5_buf_free(&answer);
                continue;
            }
            if (!github_token_take(&answer, &token)) {
                Pc5Buf user;
                Pc5Json json;
                pc5_buf_free(&answer);
                if (pc5_github_token_save(job->root, &token)) break;
                if (!github_api(job->root, "/user", NULL, &user, 65536, &status) && status == 200 && user.data &&
                    !pc5_json_parse(&json, (const char *)user.data, user.len, 2048)) {
                    json_text_of(&json, 0, "login", login, sizeof(login));
                    pc5_json_free(&json);
                }
                pc5_buf_free(&user);
                if (login[0] && !pc5_play_account_set(job->root, login)) {
                    pc5_copy(ui->link.login, sizeof(ui->link.login), login);
                    result = LINK_DONE;
                    github_linked_sync(job->root, login, 1);   /* offline: once PC5 has sent its results */
                } else {
                    pc5_github_forget(job->root);
                }
                break;
            }
            if (!answer.data || pc5_form_value((const char *)answer.data, answer.len, "error", error, sizeof(error)))
                error[0] = 0;
            pc5_buf_free(&answer);
            if (!strcmp(error, "slow_down")) wait += 5;
            else if (strcmp(error, "authorization_pending") && error[0]) break;   /* ran out, or refused */
        }
    }
done:
    pc5_buf_free(&answer);
    say(ui, "PC5 github link result=%d", result);
    if (!atomic_load(&ui->link.stop)) atomic_store(&ui->link.state, result);
    atomic_store(&ui->link.busy, 0);
    free(job);
    return NULL;
}

/* Linked, the account is unlinked; not, GitHub's code to enter is asked for and shown with a QR
 * code of GitHub's page for it. */
static void github_link_start(Pc5Ui *ui)
{
    LinkJob *job;
    pthread_t thread;

    if (atomic_load(&ui->link.busy) || !(job = calloc(1, sizeof(*job)))) return;
    job->ui = ui;
    job->forget = pc5_github_linked(ui->root);
    pc5_copy(job->root, sizeof(job->root), ui->root);
    ui->link.code[0] = ui->link.login[0] = 0;
    if (!ui->link.qr.size) pc5_qr_make("https://github.com/login/device", &ui->link.qr);
    atomic_store(&ui->link.stop, 0);
    atomic_store(&ui->link.state, LINK_ASKING);
    atomic_store(&ui->link.busy, 1);
    say(ui, "PC5 github link %s", job->forget ? "forget" : "start");
    if (pc5_thread_start(&thread, link_worker, job, 1)) {
        atomic_store(&ui->link.busy, 0);
        atomic_store(&ui->link.state, LINK_FAILED);
        free(job);
    }
    go(ui, S_GITHUB_LINK);
}

/* Settings › Network › GitHub account: linked, unlinking it is asked about first (Cancel chosen);
 * not, linking starts. */
static void github_link_open(Pc5Ui *ui)
{
    if (atomic_load(&ui->link.busy)) return;
    if (!pc5_github_linked(ui->root)) {
        github_link_start(ui);
        return;
    }
    pc5_play_account(ui->root, ui->link.login, sizeof(ui->link.login));
    atomic_store(&ui->link.state, LINK_UNLINK_ASK);
    ui->button = 0;
    say(ui, "PC5 github unlink ask");
    go(ui, S_GITHUB_LINK);
}

static void github_link_update(Pc5Ui *ui, uint32_t k, uint32_t accept, uint32_t back)
{
    int state = atomic_load(&ui->link.state);
    if (state == LINK_UNLINK_ASK) {
        if (k & (PC5_KEY_LEFT | PC5_KEY_RIGHT)) { ui->button = !ui->button; ui->dirty = 1; }
        if ((k & accept) && ui->button) {
            github_link_start(ui);
            return;
        }
    }
    if (k & (back | accept)) {
        SettingRow rows[PAGE_ROWS];
        int count = page_rows(&ui->settings, PAGE_NETWORK, 0, rows), at = 0;
        if ((k & accept) && state != LINK_DONE && state != LINK_FAILED && state != LINK_UNLINKED &&
            state != LINK_UNLINK_ASK)
            return;
        atomic_store(&ui->link.stop, 1);
        for (int i = 0; i < count; i++)
            if (rows[i] == SR_GITHUB) at = i;
        say(ui, "PC5 github link closed state=%d", state);
        settings_open(ui, PAGE_NETWORK, at);
    } else if (state != ui->link.drawn) {
        /* the thread's progress: drawn again when it moved on */
        ui->link.drawn = state;
        ui->dirty = 1;
    }
}

static void github_link_screen(Pc5Ui *ui, Pc5Canvas *c)
{
    float w = 1500, h = 700, x = (W - w) / 2, y = (H - h) / 2;
    int state = atomic_load(&ui->link.state), tx = (int)x + 80, at = (int)y + 190;
    char line[300];
    settings_screen(ui, c);
    if (state == LINK_UNLINK_ASK) {
        pc5_tf(line, sizeof(line), "Unlink @%s from PC5?", ui->link.login);
        confirm_dialog(ui, c, line, T("You can't report a problem, and updates about your reports stop, until you link an "
                                      "account again. Reports you already made stay on GitHub."),
                       T("Cancel"), T("Unlink"), 1, NULL);
        return;
    }
    dim(c, 170);
    panel(c, x, y, w, h);
    pc5_text(c, &ui->fonts, PC5_FACE_HEAD, tx, (int)y + 100, C_TEXT, T("GitHub account"), 0, 0);
    if (state == LINK_SHOWING) {
        int box = 500, qx = (int)(x + w) - box - 70, qy = (int)y + 90, tw = qx - tx - 60;
        qr_draw(c, &ui->link.qr, qx, qy, box);
        at += 42 * pc5_text_wrap(c, &ui->fonts, PC5_FACE_BODY, tx, at, tw, 4, 42, C_DIM,
                                 T("Scan the code with your phone, or open github.com/login/device on a PC, sign in and enter:"), 0) + 40;
        pc5_text(c, &ui->fonts, PC5_FACE_TITLE, tx, at + 50, C_ACCENT, ui->link.code, 0, 0);
        pc5_text_wrap(c, &ui->fonts, PC5_FACE_BODY, tx, at + 140, tw, 4, 42, C_DIM,
                      T("The account's key stays on this console. PC5's server is told it's linked, never its name. Keep "
                        "this window open until it says linked."), 0);
    } else {
        const char *text = state == LINK_ASKING ? T("Asking GitHub...")
                         : state == LINK_UNLINKED ? T("Unlinked. Reporting a problem needs a linked account again.")
                         : state == LINK_FAILED ? T("That didn't work: check the console's network and try again.") : "";
        if (state == LINK_DONE) {
            pc5_tf(line, sizeof(line), "Linked as @%s. You can report a problem after playing a game, and you get "
                     "updates about your reports right here in PC5.", ui->link.login);
            text = line;
        }
        pc5_text_wrap(c, &ui->fonts, PC5_FACE_BODY, tx, at, (int)w - 160, 4, 42, C_DIM, text, 0);
    }
    int finished = state == LINK_DONE || state == LINK_FAILED || state == LINK_UNLINKED;
    Hint list[] = { { finished ? accept_glyph(ui) : back_glyph(ui), finished ? T("Done") : T("Cancel") } };
    hints(ui, c, tx, (int)(y + h - 60), list, 1);
}

/* ---- the game just played, for Report --------------------------------------------------------------- */

/* Each session as last time's logs are tidied (share_session): the newest is what Report sends. */
static void reports_session(Pc5Ui *ui, const char *text, size_t length, const Pc5LogIssue *issue)
{
    Pc5PlayGame game;
    Pc5PlayResult result;
    Pc5Buf log;
    (void)pc5_play_game_info(ui->root, issue, pc5_net_random, &game);   /* without the console's id, it's not scrubbed */
    if (pc5_play_public_log(ui->root, text, length, issue, game.console[0] ? game.console : NULL, PC5_ISSUE_LOG_CHARS, &log))
        return;
    if (ui->session.set && ui->session.issue.time > issue->time) {
        pc5_buf_free(&log);
        return;
    }
    pc5_buf_free(&ui->session.log);
    memset(&ui->session, 0, sizeof(ui->session));
    ui->session.set = 1;
    ui->session.issue = *issue;
    ui->session.log = log;
    if (!pc5_play_read(text, length, issue, &result)) {
        pc5_copy(ui->session.firmware, sizeof(ui->session.firmware), result.firmware[0] ? result.firmware : issue->firmware);
        ui->session.detailed = result.detailed;
    }
    pc5_game_key(game.steam_appid, game.gog_id, pc5_play_program_name(issue->exe), game.product, issue->profile,
                 ui->session.key, sizeof(ui->session.key));
    snprintf(ui->session.build, sizeof(ui->session.build), "%s:%llu", game.exe_head[0] ? game.exe_head : "unknown",
             (unsigned long long)game.exe_size);
    pc5_copy(ui->session.exe_head, sizeof(ui->session.exe_head), game.exe_head);
    ui->session.exe_size = game.exe_size;
    ui->session.steam_appid = game.steam_appid;
    ui->session.gog_id = game.gog_id;
    pc5_copy(ui->session.product, sizeof(ui->session.product), game.product);
    pc5_copy(ui->session.title, sizeof(ui->session.title), game.title);
    /* A detailed session's logging is in its profile until refreshed: taken out now it's over. */
    if (ui->session.detailed) {
        char error[PC5_ERROR];
        if (pc5_profile_refresh(ui->root, issue->profile, error, sizeof(error))) say(ui, "PC5 problem detailed: %s", error);
    }
}

/* ---- Report --------------------------------------------------------------------------------------- */

static void *report_check_worker(void *arg)
{
    Pc5Ui *ui = arg;
    Pc5Buf body = { 0 };
    Pc5Json json;
    int status = 0;
    char id[33] = "", text[64];
    (void)pc5_play_console_id(ui->root, pc5_net_random, id);
    ui->rep.issue = ui->rep.playing = ui->rep.fix_ready = 0;
    ui->rep.playable_on[0] = 0;
    if (!pc5_buf_puts(&body, "{\"game\":{\"id\":") &&
        !pc5_play_json_string(&body, ui->session.issue.profile, strlen(ui->session.issue.profile)) &&
        !pc5_buf_printf(&body, ",\"steam_appid\":%u,\"gog_id\":%llu,\"exe\":", (unsigned)ui->session.steam_appid,
                        (unsigned long long)ui->session.gog_id) &&
        !pc5_play_json_string(&body, pc5_play_program_name(ui->session.issue.exe), strlen(pc5_play_program_name(ui->session.issue.exe))) &&
        !pc5_buf_puts(&body, ",\"product\":") &&
        !pc5_play_json_string(&body, ui->session.product, strlen(ui->session.product)) &&
        !pc5_buf_printf(&body, "},\"build\":{\"exe_head_sha256\":\"%s\",\"exe_size\":%llu},\"console\":\"%s\"}",
                        ui->session.exe_head, (unsigned long long)ui->session.exe_size, id) &&
        !pc5_buf_terminate(&body) && !results_call("/v1/issue-for", (const char *)body.data, &json, &status)) {
        if (status == 200) {
            json_text_of(&json, 0, "issue", text, sizeof(text));
            ui->rep.issue = atoi(text);
            json_text_of(&json, 0, "playing", text, sizeof(text));
            ui->rep.playing = atoi(text);
            json_text_of(&json, 0, "playable_on", ui->rep.playable_on, sizeof(ui->rep.playable_on));
        }
        pc5_json_free(&json);
    }
    pc5_buf_free(&body);
    /* None the server knows: one of the player's own still open about the game is added to, not
     * opened again (My reports keeps the game's key with each). */
    if (ui->rep.issue <= 0 && ui->session.key[0]) {
        Pc5MyIssue *list = calloc(PC5_MY_ISSUES, sizeof(*list));
        int count = list ? pc5_my_issues_load(ui->root, list, PC5_MY_ISSUES) : 0;
        size_t key = strlen(ui->session.key);
        for (int i = count - 1; i >= 0 && ui->rep.issue <= 0; i--)
            if (list[i].open && !strncmp(list[i].key, ui->session.key, key) && (!list[i].key[key] || list[i].key[key] == '|'))
                ui->rep.issue = list[i].number;
        free(list);
    }
    /* Its issue says a fix is ready: in a newer PC5, when one is out. */
    if (ui->rep.issue > 0) {
        char path[128];
        Pc5Buf answer;
        if (!pc5_format(path, sizeof(path), "/repos/%s/issues/%d", PC5_GITHUB_REPO, ui->rep.issue) &&
            !github_api(ui->root, path, NULL, &answer, 262144, &status) && status == 200 && answer.data &&
            !pc5_json_parse(&json, (const char *)answer.data, answer.len, 8192)) {
            uint32_t labels = pc5_json_get(&json, 0, "labels");
            ui->rep.fix_ready = labels && has_label(&json, labels, "fix ready");
            pc5_json_free(&json);
        }
        pc5_buf_free(&answer);
    }
    atomic_store(&ui->rep.busy, 0);
    return NULL;
}

/* The report's issue or comment, made from the session and what the player chose and said. */
static int report_text(Pc5Ui *ui, int join, Pc5Buf *title, Pc5Buf *body)
{
    const Pc5LogIssue *issue = &ui->session.issue;
    const char *store = ui->session.steam_appid ? "Steam" : ui->session.gog_id ? "GOG" : "Other";
    Pc5ReportText t = { ui->session.title[0] ? ui->session.title : issue->profile, pc5_play_program_name(issue->exe),
                        PC5_VERSION, ui->session.firmware, store, ui->rep.settings, ui->rep.said, ui->session.key,
                        ui->session.build, (const char *)ui->session.log.data, ui->rep.kind, ui->session.log.len };
    memset(title, 0, sizeof(*title));
    return join ? pc5_report_comment(&t, body) : pc5_report_issue(&t, title, body);
}

static void *report_send_worker(void *arg)
{
    Pc5Ui *ui = arg;
    Pc5Buf title, body;
    int join = ui->rep.issue > 0 && ui->rep.join, rc;
    int64_t day = (int64_t)time(NULL) / 86400;
    ui->rep.result = REP_REFUSED;
    if (report_text(ui, join, &title, &body)) goto done;
    rc = join ? github_comment(ui->root, ui->rep.issue, (const char *)body.data, body.len)
              : github_issue(ui->root, (const char *)title.data, (const char *)body.data, body.len);
    if (rc == -1) {
        /* offline: sent with the results next time */
        if (!outbox_put(ui->root, join ? ui->rep.issue : 0, ui->session.key, join ? "" : (const char *)title.data,
                        (const char *)body.data, body.len)) {
            ui->rep.result = REP_QUEUED;
            pc5_report_day_mark(ui->root, ui->session.issue.profile, day);
        }
    } else if (rc == -2) {
        ui->rep.result = REP_RELINK;
    } else if (rc >= 0) {
        Pc5MyIssue mine = { 0 };
        mine.number = join ? ui->rep.issue : rc;
        mine.opened = !join;
        mine.open = 1;
        pc5_copy(mine.key, sizeof(mine.key), ui->session.key);
        pc5_copy(mine.title, sizeof(mine.title), join ? ui->session.title : (const char *)title.data);
        pc5_copy(mine.profile, sizeof(mine.profile), ui->session.issue.profile);
        pc5_my_issues_add(ui->root, &mine);
        pc5_report_day_mark(ui->root, ui->session.issue.profile, day);
        ui->rep.number = mine.number;
        ui->rep.result = REP_SENT;
    }
done:
    pc5_buf_free(&title);
    pc5_buf_free(&body);
    atomic_store(&ui->rep.busy, 0);
    return NULL;
}

static void report_thread(Pc5Ui *ui, void *(*worker)(void *), int step)
{
    pthread_t thread;
    ui->rep.step = step;
    atomic_store(&ui->rep.busy, 1);
    if (pc5_thread_start(&thread, worker, ui, 1)) atomic_store(&ui->rep.busy, 0);
    go(ui, S_REPORTING);
}

/* Report (a kept log's message, Triangle, or a game's Report a problem) for the game profile, back
 * to back. Only the game played last: its log is what's sent. */
static void report_begin(Pc5Ui *ui, const char *profile, Screen back)
{
    char title[200];
    int index = pc5_library_find(&ui->library, profile);
    int64_t day = (int64_t)time(NULL) / 86400;
    ui->rep.back = back;
    if (index < 0 || !ui->session.set || strcmp(ui->session.issue.profile, profile)) {
        message(ui, 0, T("Play it first"),
                T("Report sends the log of the game you just played. Play it until the problem happens, then come back to "
                  "PC5 and report it."), back);
        return;
    }
    if (!pc5_github_linked(ui->root)) {
        ui->button = 0;
        ui->rep.step = REP_LINK_ASK;
        go(ui, S_REPORTING);
        return;
    }
    const Pc5Game *game = &ui->library.games[index];
    if (ui->session.issue.cause == PC5_CAUSE_ANTI_CHEAT) {
        pc5_tf(title, sizeof(title), "%s has anti-cheat", game->title);
        message(ui, 0, title, T("Its anti-cheat doesn't run under Wine, on the console or on Linux, so no copy of it can run "
                                "in PC5. Nothing was sent."), back);
        return;
    }
    if (ui->session.issue.cause == PC5_CAUSE_STORE_APP) {
        pc5_tf(title, sizeof(title), "PC5 can't run %s without its store's app", game->title);
        message(ui, 0, title, T("This copy needs its store's app running beside it, which can't run on the console. A copy "
                                "from a store that doesn't need its app may run. Nothing was sent."), back);
        return;
    }
    if (!pc5_report_day_ok(ui->root, profile, day)) {
        pc5_tf(title, sizeof(title), "%s was reported today", game->title);
        message(ui, 0, title, T("One report a game a day: you'll hear about it in My reports. Try again tomorrow if it's "
                                "something else."), back);
        return;
    }
    report_settings(ui, game, ui->rep.settings, sizeof(ui->rep.settings), NULL);
    ui->rep.said[0] = 0;
    ui->rep.kind = ui->session.issue.problem != PC5_LOG_FINE ? 0 : PC5_REPORT_KINDS - 1;
    ui->rep.join = 0;
    say(ui, "PC5 report begin game=%s key=%s", profile, ui->session.key);
    report_thread(ui, report_check_worker, REP_CHECKING);
}

static void report_kind_open(Pc5Ui *ui)
{
    ui->rep.step = REP_KIND;
    ui->menu = ui->rep.kind;
    ui->list_top = 0;
    ui->dirty = 1;
}

static void report_send(Pc5Ui *ui)
{
    say(ui, "PC5 report send kind=%s join=%d said=%zu", pc5_report_kind_key(ui->rep.kind), ui->rep.join,
        strlen(ui->rep.said));
    report_thread(ui, report_send_worker, REP_SENDING);
}

static void report_checked(Pc5Ui *ui)
{
    char title[200], body[600];
    int newer_fixed = (ui->rep.playable_on[0] && pc5_version_compare(ui->rep.playable_on, PC5_VERSION) > 0) ||
                      (ui->rep.fix_ready && newer_known(ui));
    Pc5ReportWay way = pc5_report_way(&ui->session.issue, ui->rep.issue, newer_fixed, ui->rep.playing);
    const char *game = ui->session.title[0] ? ui->session.title : T("The game");
    say(ui, "PC5 report way=%d issue=%d playing=%d playable_on=%s fix_ready=%d", (int)way, ui->rep.issue, ui->rep.playing,
        ui->rep.playable_on, ui->rep.fix_ready);
    switch (way) {
    case PC5_REPORT_UPDATE:
        pc5_tf(title, sizeof(title), "%s is fixed in a newer PC5", game);
        if (ui->rep.playable_on[0] && pc5_version_compare(ui->rep.playable_on, PC5_VERSION) > 0)
            pc5_tf(body, sizeof(body), "The same copy plays on PC5 %s. Update PC5 in Settings \xe2\x80\xba System, then play it "
                     "again. Nothing was sent.", ui->rep.playable_on);
        else
            pc5_tf(body, sizeof(body), "A fix for it is in PC5 %s. Update PC5 in Settings \xe2\x80\xba System, then play it "
                     "again. Nothing was sent.", ui->update.last.version);
        message(ui, 1, title, body, (Screen)ui->rep.back);
        break;
    case PC5_REPORT_JOIN:
        ui->button = 0;
        ui->rep.step = REP_JOIN_ASK;
        ui->dirty = 1;
        break;
    case PC5_REPORT_WORKS:
        ui->button = 1;
        ui->rep.step = REP_WORKS_ASK;
        ui->dirty = 1;
        break;
    case PC5_REPORT_STORE:
    case PC5_REPORT_ANTI_CHEAT:   /* told before asking: not here */
        go(ui, (Screen)ui->rep.back);
        break;
    default:
        report_kind_open(ui);
        break;
    }
}

static void report_sent(Pc5Ui *ui)
{
    char title[200], body[600];
    say(ui, "PC5 report result=%d issue=%d", ui->rep.result, ui->rep.number);
    switch (ui->rep.result) {
    case REP_SENT:
        pc5_tf(title, sizeof(title), ui->rep.join ? "Added to issue #%d" : "Reported as issue #%d", ui->rep.number);
        pc5_tf(body, sizeof(body), "It's at github.com/%s/issues/%d. PC5 tells you here when someone answers or it's fixed; "
                 "Settings \xe2\x80\xba Network \xe2\x80\xba My reports has them all.", PC5_GITHUB_REPO, ui->rep.number);
        message(ui, 1, title, body, (Screen)ui->rep.back);
        break;
    case REP_QUEUED:
        message(ui, 1, T("Kept until the console is online"),
                T("GitHub couldn't be reached. PC5 sends it the next time it can, after you play a game."), (Screen)ui->rep.back);
        break;
    case REP_RELINK:
        pc5_github_forget(ui->root);
        message(ui, 0, T("Link your GitHub account again"),
                T("GitHub didn't take the account's key any more. Link it again in Settings \xe2\x80\xba Network \xe2\x80\xba GitHub "
                  "account, then report it."), (Screen)ui->rep.back);
        break;
    default:
        message(ui, 0, T("GitHub didn't take the report"), T("Try again later."), (Screen)ui->rep.back);
        break;
    }
}

static void report_kind_row(Pc5Ui *ui, Pc5Canvas *c, int i, float x, float y, float w, int chosen)
{
    static const char *const names[PC5_REPORT_KINDS] = { N_("It crashes or closes"), N_("Sound"), N_("Picture"),
                                                         N_("Controls"), N_("It runs too slowly"), N_("Something else") };
    static const char *const lines[PC5_REPORT_KINDS] = {
        N_("It stops, closes, or the console ends it"), N_("No sound, crackling, or sound that cuts out"),
        N_("Black screen, wrong colours, flicker, or missing pictures"), N_("Buttons that don't work or do the wrong thing"),
        N_("Low frame rate, stutter, or long loading"), N_("Anything else that goes wrong"),
    };
    (void)chosen;
    pc5_text(c, &ui->fonts, PC5_FACE_LABEL, (int)x, (int)y + 40, C_TEXT, T(names[i]), (int)w, 0);
    pc5_text(c, &ui->fonts, PC5_FACE_SMALL, (int)x, (int)y + 74, C_DIM, T(lines[i]), (int)w, 0);
}

static void reports_update(Pc5Ui *ui, uint32_t k, uint32_t accept, uint32_t back)
{
    switch (ui->rep.step) {
    case REP_LINK_ASK:
        if (k & (PC5_KEY_LEFT | PC5_KEY_RIGHT)) { ui->button = !ui->button; ui->dirty = 1; }
        if (k & back) go(ui, (Screen)ui->rep.back);
        else if (k & accept) {
            if (ui->button) go(ui, (Screen)ui->rep.back);
            else github_link_open(ui);
        }
        break;
    case REP_CHECKING:
    case REP_SENDING:
        if (atomic_load(&ui->rep.busy)) break;
        if (ui->rep.step == REP_CHECKING) report_checked(ui);
        else report_sent(ui);
        break;
    case REP_JOIN_ASK:
    case REP_WORKS_ASK:
        if (k & (PC5_KEY_LEFT | PC5_KEY_RIGHT)) { ui->button = !ui->button; ui->dirty = 1; }
        if (k & back) go(ui, (Screen)ui->rep.back);
        else if (k & accept) {
            int yes = ui->rep.step == REP_JOIN_ASK ? !ui->button : ui->button;
            if (!yes) { go(ui, (Screen)ui->rep.back); break; }
            ui->rep.join = ui->rep.step == REP_JOIN_ASK;
            report_kind_open(ui);
        }
        break;
    case REP_KIND:
        if (list_move(&ui->menu, PC5_REPORT_KINDS, k)) ui->dirty = 1;
        if (k & back) go(ui, (Screen)ui->rep.back);
        else if (k & accept) {
            ui->rep.kind = ui->menu;
            if (ui->platform.keyboard_open &&
                ui->platform.keyboard_open(ui->platform.context, T("What happened? (500 letters at most)"), ui->rep.said) > 0) {
                ui->rep.step = REP_TYPING;
                ui->dirty = 1;
            } else {
                report_send(ui);
            }
        }
        break;
    case REP_TYPING: {
        int state = ui->platform.keyboard_state ? ui->platform.keyboard_state(ui->platform.context) : -1;
        char typed[1024] = "";
        if (state == 1) break;   /* still up */
        int rc = ui->platform.keyboard_close ? ui->platform.keyboard_close(ui->platform.context, typed, sizeof(typed)) : -1;
        if (rc != 1) { report_kind_open(ui); break; }   /* cancelled: the kinds again */
        /* 500 letters at most, cut where a letter starts */
        size_t n = strlen(typed), letters = 0, at = 0;
        for (; at < n; at++)
            if (((unsigned char)typed[at] & 0xc0) != 0x80 && letters++ == 500) break;
        typed[at] = 0;
        pc5_copy(ui->rep.said, sizeof(ui->rep.said), typed);
        report_send(ui);
        break;
    }
    }
}

static void reports_draw(Pc5Ui *ui, Pc5Canvas *c)
{
    char title[200], body[600];
    const char *game = ui->session.title[0] ? ui->session.title : T("The game");
    library_screen(ui, c);
    switch (ui->rep.step) {
    case REP_LINK_ASK:
        confirm_dialog(ui, c, T("Reporting a problem needs a GitHub account"),
                       T("Link yours in Settings \xe2\x80\xba Network \xe2\x80\xba GitHub account: the report is opened as you, "
                         "and you get updates about it right here in PC5. Without one, PC5 still shares its anonymous "
                         "results for the compatibility list, but can't report a problem."),
                       T("Link now"), T("Back"), 0, NULL);
        break;
    case REP_CHECKING:
        busy_dialog(ui, c, T("Checking"), T("Whether it's known, fixed, or plays elsewhere"), 0);
        break;
    case REP_SENDING:
        busy_dialog(ui, c, T("Sending to GitHub"), T("As your account"), 0);
        break;
    case REP_JOIN_ASK:
        pc5_tf(title, sizeof(title), "%s has an open issue", game);
        pc5_tf(body, sizeof(body), "Issue #%d is about it already. Your log and what you say are added to it, so you get its "
                 "updates too.", ui->rep.issue);
        confirm_dialog(ui, c, title, body, T("Add mine"), T("Cancel"), 0, NULL);
        break;
    case REP_WORKS_ASK:
        pc5_tf(title, sizeof(title), "%s plays on other consoles", game);
        pc5_tf(body, sizeof(body), "The same copy played on %d other consoles with PC5. Check the game's settings against "
                 "theirs (Settings that worked, in its menu) first. You can still report it.", ui->rep.playing);
        confirm_dialog(ui, c, title, body, T("Cancel"), T("Report anyway"), 0, NULL);
        break;
    case REP_KIND:
    case REP_TYPING: {
        Hint list[] = { { accept_glyph(ui), T("Choose") }, { back_glyph(ui), T("Back") } };
        pc5_tf(title, sizeof(title), "What goes wrong in %s?", game);
        list_panel(ui, c, title, PC5_REPORT_KINDS, report_kind_row, "", "", list, 2, 104);
        break;
    }
    }
}

/* ---- Settings › Network › My reports ---------------------------------------------------------------- */

/* What's over My reports' list: nothing, How is it now?, the replies being read, the suggested
 * settings asked about, Send log asked about, or (from the library) a reply to read. */
enum { MINE_LIST, MINE_ASKING, MINE_READING, MINE_TRY, MINE_LOG_ASK, MINE_NEWS_ASK };
enum { MINE_ROWS = 12 };   /* the reply's lines shown at once */

static void my_reports_open(Pc5Ui *ui)
{
    ui->mine_count = pc5_my_issues_load(ui->root, ui->mine, PC5_MY_ISSUES);
    ui->menu = 0;
    ui->list_top = 0;
    ui->mine_asking = MINE_LIST;
    ui->mine_back = S_SETTINGS;
    go(ui, S_MY_REPORTS);
}

static void my_report_row(Pc5Ui *ui, Pc5Canvas *c, int i, float x, float y, float w, int chosen)
{
    const Pc5MyIssue *mine = &ui->mine[ui->mine_count - 1 - i];   /* newest first */
    char line[300], state[120];
    pc5_my_issue_state(mine, state, sizeof(state));
    (void)chosen;
    pc5_tf(line, sizeof(line), "#%d \xc2\xb7 %s \xc2\xb7 %s%s", mine->number, mine->opened ? T("opened by you") : T("joined"),
             state, mine->news ? T(" \xc2\xb7 new") : "");
    pc5_text(c, &ui->fonts, PC5_FACE_LABEL, (int)x, (int)y + 40, mine->news ? C_ACCENT : C_TEXT, mine->title, (int)w, 0);
    pc5_text(c, &ui->fonts, PC5_FACE_SMALL, (int)x, (int)y + 74, C_DIM, line, (int)w, 0);
}

static Pc5MyIssue *mine_chosen(Pc5Ui *ui)
{
    return ui->mine_count ? &ui->mine[ui->mine_count - 1 - ui->menu] : NULL;
}

/* The game an issue is about, in the library: the one PC5 kept with it (a Report), the game just
 * played when its key is the issue's, or the game whose name the issue's title starts with (the
 * longest). Its id into out ("" none): its index, or -1. */
static int mine_game(Pc5Ui *ui, const Pc5MyIssue *mine, char *out, size_t size)
{
    int at = mine->profile[0] ? pc5_library_find(&ui->library, mine->profile) : -1;
    size_t key = strcspn(mine->key, "|"), best = 0;
    if (at < 0 && ui->session.set && ui->session.key[0] && strlen(ui->session.key) == key &&
        !strncmp(mine->key, ui->session.key, key))
        at = pc5_library_find(&ui->library, ui->session.issue.profile);
    for (int i = 0; at < 0 && i < ui->library.count; i++) {
        const char *title = ui->library.games[i].title;
        size_t n = strlen(title);
        if (n > best && n && !strncasecmp(mine->title, title, n) &&
            (!mine->title[n] || mine->title[n] == ':' || mine->title[n] == ' ')) {
            best = n;
            at = i;
        }
    }
    if (size) out[0] = 0;
    if (at >= 0) pc5_copy(out, size, ui->library.games[at].id);
    return at;
}

/* The newest session's log, when it's this game's and newer than since (0: any): what Still fails
 * and Send log put on the issue. */
static int mine_log_ready(const Pc5Ui *ui, const char *profile, int64_t since)
{
    int64_t ended = ui->session.issue.ended ? ui->session.issue.ended : ui->session.issue.time;
    return profile[0] && ui->session.set && ui->session.log.len && !strcmp(ui->session.issue.profile, profile) &&
           (!since || ended > since);
}

/* ---- the replies, asked of GitHub on a thread ---- */

typedef struct ReplyFetch {
    Pc5Ui *ui;
    char root[PC5_PATH], login[64];
    int number;
} ReplyFetch;

static void *reply_fetch_worker(void *arg)
{
    ReplyFetch *job = arg;
    Pc5Ui *ui = job->ui;
    Pc5Buf answer = { 0 }, text = { 0 };
    Pc5Json json;
    Pc5Replies replies;
    char path[200], count[32] = "";
    int status = 0, needs_log = 0, ok = 0;
    int64_t comments = 0;
    /* the issue first: how many comments (the page the newest are on) and its needs-log label */
    if (!pc5_format(path, sizeof(path), "/repos/%s/issues/%d", PC5_GITHUB_REPO, job->number) &&
        !github_api(job->root, path, NULL, &answer, 262144, &status) && status == 200 && answer.data &&
        !pc5_json_parse(&json, (const char *)answer.data, answer.len, 8192)) {
        uint32_t labels = pc5_json_get(&json, 0, "labels");
        json_text_of(&json, 0, "comments", count, sizeof(count));
        comments = atoll(count);
        needs_log = labels && has_label(&json, labels, "needs log");
        pc5_json_free(&json);
        ok = 1;
    }
    pc5_buf_free(&answer);
    memset(&replies, 0, sizeof(replies));
    if (ok && comments > 0) {
        ok = !pc5_format(path, sizeof(path), "/repos/%s/issues/%d/comments?per_page=100&page=%lld", PC5_GITHUB_REPO,
                         job->number, (long long)((comments - 1) / 100 + 1)) &&
             !github_api(job->root, path, NULL, &answer, 1 << 21, &status) && status == 200 && answer.data &&
             !pc5_github_replies((const char *)answer.data, answer.len, job->login, &replies, &text);
        pc5_buf_free(&answer);
    } else if (ok && pc5_buf_terminate(&text)) {
        ok = 0;
    }
    /* handed to the screen (reply_take): it doesn't read these while the thread runs */
    if (ok) {
        replies.log_asked |= needs_log;
        (void)pc5_replies_save(job->root, job->number, comments, &replies, (const char *)text.data);
        ui->reply.got = replies;
        ui->reply.got_text = text;
        memset(&text, 0, sizeof(text));
    }
    ui->reply.got_ok = ok;
    ui->reply.got_number = job->number;
    pc5_buf_free(&text);
    atomic_store(&ui->reply.busy, 0);
    free(job);
    return NULL;
}

/* The suggested settings of the replies kept, for the issue's game (none when PC5 can't tell it). */
static void reply_try_take(Pc5Ui *ui)
{
    ui->reply.try_count = 0;
    ui->reply.try_lines[0] = 0;
    if (ui->reply.profile[0] && ui->reply.replies.try_text[0]) {
        int n = pc5_controls_try(ui->reply.replies.try_text, ui->reply.try_lines, sizeof(ui->reply.try_lines));
        ui->reply.try_count = n > 0 ? n : 0;
        if (n < 0) say(ui, "PC5 my report try mark refused issue=%d", ui->reply.number);
    }
}

/* The replies on the chosen issue: those kept at once, and asked of GitHub when it has more comments
 * than when they were kept (or none were). */
static void reply_open(Pc5Ui *ui)
{
    Pc5MyIssue *mine = mine_chosen(ui);
    int64_t kept = -1;
    if (!mine || atomic_load(&ui->reply.busy)) return;
    pc5_buf_free(&ui->reply.got_text);   /* an answer for an issue left before it came */
    ui->reply.number = mine->number;
    ui->reply.failed = 0;
    ui->mine_scroll = 0;
    pc5_buf_free(&ui->reply.text);
    if (pc5_replies_load(ui->root, mine->number, &kept, &ui->reply.replies, &ui->reply.text))
        memset(&ui->reply.replies, 0, sizeof(ui->reply.replies));
    mine_game(ui, mine, ui->reply.profile, sizeof(ui->reply.profile));
    reply_try_take(ui);
    ui->reply.asked = 0;
    if ((kept < 0 || kept < mine->comments) && pc5_github_linked(ui->root)) {
        ReplyFetch *job = calloc(1, sizeof(*job));
        pthread_t thread;
        if (job) {
            job->ui = ui;
            job->number = mine->number;
            pc5_copy(job->root, sizeof(job->root), ui->root);
            pc5_play_account(ui->root, job->login, sizeof(job->login));
            atomic_store(&ui->reply.busy, 1);
            ui->reply.asked = 1;
            if (pc5_thread_start(&thread, reply_fetch_worker, job, 1)) {
                atomic_store(&ui->reply.busy, 0);
                ui->reply.asked = 0;
                free(job);
            }
        }
    }
    say(ui, "PC5 my report read issue=%d kept=%lld comments=%lld asked=%d game=%s", mine->number, (long long)kept,
        (long long)mine->comments, ui->reply.asked, ui->reply.profile[0] ? ui->reply.profile : "-");
    ui->mine_asking = MINE_READING;
    ui->dirty = 1;
}

/* ---- what the player says, as them, on the issue ---- */

typedef struct ReplyJob {
    char root[PC5_PATH];
    int issue;
    Pc5Buf text;
} ReplyJob;

static void *reply_worker(void *arg)
{
    ReplyJob *job = arg;
    const char *text = (const char *)job->text.data;
    if (github_comment(job->root, job->issue, text, job->text.len) == -1)
        outbox_put(job->root, job->issue, "", "", text, job->text.len);
    pc5_buf_free(&job->text);
    free(job);
    return NULL;
}

/* Works now, Still fails or the log asked for, on the chosen issue: with PC5's version, the
 * firmware and the game's settings, and the newest log of the game since the reply when there is
 * one (Still fails, Send log). 1 when its log went with it. */
static int mine_answer(Pc5Ui *ui, Pc5AnswerKind kind)
{
    Pc5MyIssue *mine = mine_chosen(ui);
    char settings[600] = "", profile[PC5_ID];
    const char *game_title = NULL;
    ReplyJob *job;
    pthread_t thread;
    int with_log = 0, at;
    if (!mine) return 0;
    if (ui->reply.number == mine->number && ui->reply.profile[0]) pc5_copy(profile, sizeof(profile), ui->reply.profile);
    else mine_game(ui, mine, profile, sizeof(profile));
    at = profile[0] ? pc5_library_find(&ui->library, profile) : -1;
    if (at >= 0) {
        report_settings(ui, &ui->library.games[at], settings, sizeof(settings), NULL);
        game_title = ui->library.games[at].title;
    }
    int64_t since = ui->reply.number == mine->number ? ui->reply.replies.newest : 0;
    with_log = kind != PC5_ANSWER_WORKS && mine_log_ready(ui, profile, since);
    Pc5Answer answer = { kind, game_title ? game_title : mine->title, PC5_VERSION,
                         ui->session.firmware[0] ? ui->session.firmware : NULL, settings,
                         with_log ? (const char *)ui->session.log.data : NULL, with_log ? ui->session.log.len : 0 };
    if (!(job = calloc(1, sizeof(*job)))) return 0;
    if (pc5_report_answer(&answer, &job->text)) {
        free(job);
        return 0;
    }
    pc5_copy(job->root, sizeof(job->root), ui->root);
    job->issue = mine->number;
    say(ui, "PC5 my report reply issue=%d kind=%d log=%d settings=%d", job->issue, (int)kind, with_log, settings[0] != 0);
    if (pc5_thread_start(&thread, reply_worker, job, 1)) {
        pc5_buf_free(&job->text);
        free(job);
        return 0;
    }
    /* answered from PC5: the reminder to test a fix isn't due for it (pc5_my_issue_state) */
    mine->tested = (int64_t)time(NULL);
    if (!mine->profile[0] && profile[0]) pc5_copy(mine->profile, sizeof(mine->profile), profile);
    pc5_my_issues_save(ui->root, ui->mine, ui->mine_count);
    return with_log;
}

/* ---- the suggested settings ---- */

/* What the suggested settings change of the game's own ("Graphics mode: Compatibility; CPU cores: 6"),
 * into out ("" when they're its own already); after: its settings with them. */
static void try_lines_text(Pc5Ui *ui, const Pc5Game *game, Pc5Controls *after, char *out, size_t size)
{
    Pc5Controls now;
    size_t n = 0;
    int api = game ? game->api : 0;
    pc5_controls_load(ui->root, game ? game->id : ui->reply.profile, &now);
    *after = now;
    pc5_controls_apply_text(ui->reply.try_lines, after);
    out[0] = 0;
#define TRY_LINE(label, value) \
    do { int w = snprintf(out + n, size - n, "%s%s: %s", n ? "; " : "", label, value); \
         if (w > 0 && (size_t)w < size - n) n += (size_t)w; } while (0)
#define ON_OFF(v) ((v) ? T("On") : T("Off"))
    const Pc5Controls *k = after;
    if (k->graphics != now.graphics) TRY_LINE(T("Graphics mode"), T(pc5_graphics_name(k->graphics, api)));
    if (k->mode != now.mode) TRY_LINE(T("Controller"), T(pc5_pad_mode_name(k->mode)));
    if (k->direct_syscalls != now.direct_syscalls) TRY_LINE(T("Direct system calls"), ON_OFF(k->direct_syscalls));
    if (k->read_files != now.read_files) TRY_LINE(T("Read data files"), ON_OFF(k->read_files));
    if (k->cpu_cores != now.cpu_cores) {
        char cores[8];
        snprintf(cores, sizeof(cores), "%d", k->cpu_cores);
        TRY_LINE(T("CPU cores"), k->cpu_cores ? cores : T("All"));
    }
    if (k->cpu_sharing != now.cpu_sharing) TRY_LINE(T("Stutter fix"), ON_OFF(k->cpu_sharing));
    if (k->memory_4gb != now.memory_4gb) TRY_LINE(T("Game memory"), k->memory_4gb ? T("4 GB") : T("Auto"));
    if (k->video_memory_full != now.video_memory_full || k->video_memory_mb != now.video_memory_mb) {
        char mb[16];
        snprintf(mb, sizeof(mb), "%d MB", k->video_memory_mb);
        TRY_LINE(T("Graphics memory"), k->video_memory_full ? T("Maximum") : k->video_memory_mb ? mb : T("Auto"));
    }
    if (k->frame_generation != now.frame_generation)
        TRY_LINE(T("Frame generation"), k->frame_generation == 2 ? T("40 \xe2\x86\x92 120 fps") : ON_OFF(k->frame_generation));
    if (k->fps_cap != now.fps_cap) {
        char cap[8];
        snprintf(cap, sizeof(cap), "%d", k->fps_cap);
        TRY_LINE(T("Frame rate cap"), k->fps_cap ? cap : T("Off"));
    }
    if (k->resolution != now.resolution)
        TRY_LINE(T("Resolution"), k->resolution == 2 ? "3840 \xc3\x97 2160" : k->resolution == 1 ? "2560 \xc3\x97 1440" : "1920 \xc3\x97 1080");
    if (k->stretch != now.stretch) TRY_LINE(T("Aspect ratio"), k->stretch ? T("Stretch") : T("Keep"));
    if (k->steam_off != now.steam_off || k->steam_replace != now.steam_replace)
        TRY_LINE(T("Steam emulator"), k->steam_off ? T("Off") : k->steam_replace ? T("PC5's") : T("Auto"));
    if (k->surround != now.surround) TRY_LINE(T("Sound output"), k->surround == 2 ? "7.1" : k->surround == 1 ? "5.1" : T("Stereo"));
#undef ON_OFF
#undef TRY_LINE
}

/* Try them: the suggested settings saved as the game's own (they reach it at its next start). */
static void try_apply(Pc5Ui *ui)
{
    int at = pc5_library_find(&ui->library, ui->reply.profile);
    char lines[600];
    Pc5Controls after;
    if (at < 0) return;
    try_lines_text(ui, &ui->library.games[at], &after, lines, sizeof(lines));
    if (pc5_controls_save(ui->root, ui->reply.profile, &after)) {
        say(ui, "PC5 my report try not saved game=%s", ui->reply.profile);
        notify(ui, T("The settings couldn't be saved."));
        return;
    }
    if (!strcmp(ui->launch_id, ui->reply.profile)) pc5_controls_load(ui->root, ui->launch_id, &ui->controls);
    say(ui, "PC5 my report try saved issue=%d game=%s settings=%s", ui->reply.number, ui->reply.profile, lines);
    char said[300];
    pc5_tf(said, sizeof(said), "The suggested settings are now %s's. Play it, then answer here.", ui->library.games[at].title);
    notify(ui, said);
}

/* ---- My reports' keys ---- */

static void mine_back_out(Pc5Ui *ui)
{
    if (ui->mine_back == S_LIBRARY) {
        go(ui, S_LIBRARY);
        return;
    }
    SettingRow rows[PAGE_ROWS];
    int count = page_rows(&ui->settings, PAGE_NETWORK, 0, rows), at = 0;
    for (int i = 0; i < count; i++)
        if (rows[i] == SR_MY_REPORTS) at = i;
    settings_open(ui, PAGE_NETWORK, at);
}

/* The reply's lines (wrapped at width), drawn from skip on when c isn't NULL: how many there are. */
static int reply_body(Pc5Ui *ui, Pc5Canvas *c, const char *text, int x, int y, int width, int skip, int rows)
{
    char line[1024];
    size_t length = 0;
    int row = 0;
#define REPLY_PUT() \
    do { line[length] = 0; \
         if (c && row >= skip && row < skip + rows) \
             pc5_text(c, &ui->fonts, PC5_FACE_BODY, x, y + (row - skip) * 42, C_TEXT, line, width, 0); \
         row++; length = 0; } while (0)
    while (*text) {
        if (*text == '\n') {
            REPLY_PUT();
            text++;
            continue;
        }
        /* a line's own indent kept (code, a list in a list); spaces between words as one */
        if (*text == ' ' && length) {
            text++;
            continue;
        }
        size_t word = 0, lead = 0;
        while (text[lead] == ' ' && lead < 64) lead++;
        while (text[lead + word] && text[lead + word] != ' ' && text[lead + word] != '\n') word++;
        if (lead + word > sizeof(line) / 2) word = sizeof(line) / 2 - lead;
        size_t old = length;
        if (length) line[length++] = ' ';
        memcpy(line + length, text, lead + word);
        length += lead + word;
        line[length] = 0;
        if (pc5_text_width(&ui->fonts, PC5_FACE_BODY, line) > width) {
            if (old) {   /* the word starts the next line */
                length = old;
                REPLY_PUT();
                continue;
            }
            /* one word wider than the line (an address): cut where it fits, on a letter's start */
            size_t fit = length;
            while (fit > 1) {
                line[fit] = 0;
                if (pc5_text_width(&ui->fonts, PC5_FACE_BODY, line) <= width && ((unsigned char)text[fit] & 0xc0) != 0x80) break;
                fit--;
            }
            length = fit;
            text += fit;
            REPLY_PUT();
            continue;
        }
        text += lead + word;
    }
    if (length) REPLY_PUT();
#undef REPLY_PUT
    return row;
}

static void my_reports_update(Pc5Ui *ui, uint32_t k, uint32_t accept, uint32_t back)
{
    Pc5MyIssue *mine = mine_chosen(ui);
    int linked = pc5_github_linked(ui->root);
    switch (ui->mine_asking) {
    case MINE_NEWS_ASK:   /* from the library: Read it, or Later */
        if (k & (PC5_KEY_LEFT | PC5_KEY_RIGHT)) { ui->button = !ui->button; ui->dirty = 1; }
        if ((k & back) || ((k & accept) && ui->button)) go(ui, S_LIBRARY);
        else if (k & accept) {
            if (mine && mine->news) {
                mine->news = 0;
                pc5_my_issues_save(ui->root, ui->mine, ui->mine_count);
            }
            reply_open(ui);
        }
        return;
    case MINE_READING: {
        if (atomic_load(&ui->reply.busy)) {
            if (k & back) mine_back_out(ui);   /* the thread finishes on its own */
            return;
        }
        if (ui->reply.asked) {   /* the thread's answer, for this issue: shown, and the settings it suggests */
            ui->reply.asked = 0;
            ui->reply.failed = !ui->reply.got_ok;
            if (ui->reply.got_ok && ui->reply.got_number == ui->reply.number) {
                pc5_buf_free(&ui->reply.text);
                ui->reply.text = ui->reply.got_text;
                ui->reply.replies = ui->reply.got;
                memset(&ui->reply.got_text, 0, sizeof(ui->reply.got_text));
                reply_try_take(ui);
            }
            pc5_buf_free(&ui->reply.got_text);
            ui->dirty = 1;
        }
        if ((k & PC5_KEY_DOWN) && ui->mine_scroll < 2000) { ui->mine_scroll++; ui->dirty = 1; }
        if ((k & PC5_KEY_UP) && ui->mine_scroll > 0) { ui->mine_scroll--; ui->dirty = 1; }
        if (k & back) {
            if (ui->mine_back == S_LIBRARY) go(ui, S_LIBRARY);
            else { ui->mine_asking = MINE_LIST; ui->dirty = 1; }
        } else if ((k & accept) && mine && mine->open && linked) {
            ui->mine_asking = MINE_ASKING;
            ui->button = 0;
            ui->dirty = 1;
        } else if ((k & PC5_KEY_TRIANGLE) && ui->reply.try_count) {
            ui->mine_asking = MINE_TRY;
            ui->button = 0;
            ui->dirty = 1;
        } else if ((k & PC5_KEY_SQUARE) && mine && linked && mine_log_ready(ui, ui->reply.profile, ui->reply.replies.newest)) {
            ui->mine_asking = MINE_LOG_ASK;
            ui->button = 0;
            ui->dirty = 1;
        }
        return;
    }
    case MINE_ASKING:   /* Still fails / Works now, as the player, on the issue */
    case MINE_TRY:      /* Try them / Cancel */
    case MINE_LOG_ASK:  /* Send it / Cancel */
        if (k & (PC5_KEY_LEFT | PC5_KEY_RIGHT)) { ui->button = !ui->button; ui->dirty = 1; }
        if (k & back) { ui->mine_asking = MINE_READING; ui->dirty = 1; }
        else if (k & accept) {
            int was = ui->mine_asking;
            ui->mine_asking = MINE_READING;
            ui->dirty = 1;
            if (was == MINE_ASKING) {
                int works = ui->button, with_log = mine_answer(ui, works ? PC5_ANSWER_WORKS : PC5_ANSWER_FAILS);
                notify(ui, works ? T("Said it works now") : with_log ? T("Said it still fails, with its newest log")
                                                                     : T("Said it still fails"));
            } else if (ui->button) {
                /* Cancel */
            } else if (was == MINE_TRY) {
                try_apply(ui);
            } else if (mine_answer(ui, PC5_ANSWER_LOG)) {
                notify(ui, T("Log sent to the issue"));
            }
        }
        return;
    default:
        break;
    }
    if (list_move(&ui->menu, ui->mine_count, k)) ui->dirty = 1;
    if (k & back) {
        mine_back_out(ui);
    } else if ((k & accept) && mine) {
        if (mine->news) {
            mine->news = 0;
            pc5_my_issues_save(ui->root, ui->mine, ui->mine_count);
        }
        reply_open(ui);
    }
}

static void my_reports_draw(Pc5Ui *ui, Pc5Canvas *c)
{
    Pc5MyIssue *mine = mine_chosen(ui);
    char title[300], body[900];
    int linked = pc5_github_linked(ui->root);
    if (ui->mine_back == S_LIBRARY) {
        library_screen(ui, c);
    } else {
        Hint list[] = { { accept_glyph(ui), T("Read") }, { back_glyph(ui), T("Back") } };
        settings_screen(ui, c);
        list_panel(ui, c, T("My reports"), ui->mine_count, my_report_row, T("No reports yet"),
                   T("The problems you report, and those PC5 opens or joins for you, show here with what happened to them."),
                   list, 2, 104);
    }
    if (!mine || ui->mine_asking == MINE_LIST) return;
    const char *game = mine->title[0] && strcmp(mine->title, "-") ? mine->title : T("your game");
    if (ui->mine_asking == MINE_NEWS_ASK) {
        pc5_tf(title, sizeof(title), "There's a reply on your report (#%d)", mine->number);
        pc5_tf(body, sizeof(body), "On %s. Read it now? It's in Settings \xe2\x80\xba Network \xe2\x80\xba My reports too.", game);
        confirm_dialog(ui, c, title, body, T("Read it"), T("Later"), 0, NULL);
        return;
    }
    /* the replies */
    int busy = atomic_load(&ui->reply.busy), at = ui->reply.profile[0] ? pc5_library_find(&ui->library, ui->reply.profile) : -1;
    int log_ready = linked && mine_log_ready(ui, ui->reply.profile, ui->reply.replies.newest);
    float px = 160, py = 120, pw = 1600, ph = 840;
    char state[120], line[400];
    dim(c, 225);
    panel(c, px, py, pw, ph);
    pc5_tf(title, sizeof(title), "#%d \xc2\xb7 %s", mine->number, game);
    pc5_text(c, &ui->fonts, PC5_FACE_HEAD, (int)px + 60, (int)py + 90, C_TEXT, title, (int)pw - 120, 0);
    pc5_my_issue_state(mine, state, sizeof(state));
    if (ui->reply.replies.earlier) pc5_tf(line, sizeof(line), "%s \xc2\xb7 %s", state, T("No new reply since your answer: the newest one"));
    else pc5_copy(line, sizeof(line), state);
    pc5_text(c, &ui->fonts, PC5_FACE_SMALL, (int)px + 60, (int)py + 134, C_DIM, line, (int)pw - 120, 0);
    const char *text = ui->reply.text.data && ui->reply.replies.count ? (const char *)ui->reply.text.data : "";
    int bx = (int)px + 60, by = (int)py + 200, bw = (int)pw - 120;
    if (!text[0]) {
        const char *none = busy ? T("Asking GitHub...")
                         : ui->reply.failed ? T("GitHub couldn't be reached. Try again later.")
                         : !linked ? T("Link your GitHub account in Settings \xe2\x80\xba Network to read the replies here.")
                         : T("No reply yet. PC5 tells you when there is one.");
        pc5_text_wrap(c, &ui->fonts, PC5_FACE_BODY, bx, by, bw, 3, 42, C_DIM, none, 0);
    } else {
        int lines = reply_body(ui, NULL, text, bx, by, bw, 0, MINE_ROWS);
        if (ui->mine_scroll > lines - MINE_ROWS) ui->mine_scroll = lines > MINE_ROWS ? lines - MINE_ROWS : 0;
        reply_body(ui, c, text, bx, by, bw, ui->mine_scroll, MINE_ROWS);
        if (lines > MINE_ROWS) {
            char position[40];
            snprintf(position, sizeof(position), "%d / %d", ui->mine_scroll + 1, lines - MINE_ROWS + 1);
            pc5_text(c, &ui->fonts, PC5_FACE_SMALL, (int)(px + pw) - 60, (int)py + 134, C_DIM, position, 300, 2);
        }
    }
    /* what the player can do about it */
    const char *note = NULL;
    if (ui->reply.replies.log_asked && mine->open)
        note = log_ready ? T("A log was asked for: Square sends your newest session's log of it.")
                         : T("A log was asked for: play the game until the problem happens, then come back here to send it.");
    if (note) pc5_text(c, &ui->fonts, PC5_FACE_SMALL, bx, (int)(py + ph) - 108, C_ACCENT, note, bw, 0);
    Hint hint_list[4];
    int hint_count = 0;
    if (mine->open && linked) hint_list[hint_count++] = (Hint){ accept_glyph(ui), T("Answer") };
    if (ui->reply.try_count) hint_list[hint_count++] = (Hint){ G_TRIANGLE, T("Try the suggested settings") };
    if (log_ready && mine->open) hint_list[hint_count++] = (Hint){ G_SQUARE, T("Send log") };
    hint_list[hint_count++] = (Hint){ back_glyph(ui), T("Back") };
    hints(ui, c, bx, (int)(py + ph) - 50, hint_list, hint_count);

    switch (ui->mine_asking) {
    case MINE_ASKING: {
        int ready = mine_log_ready(ui, ui->reply.profile, ui->reply.replies.newest);
        pc5_tf(title, sizeof(title), "How is it now? (#%d)", mine->number);
        confirm_dialog(ui, c, title,
                       ready ? T("Your answer goes on the issue as you, with PC5's version, the firmware and the game's settings. "
                                 "Still fails sends your newest session's log of it too.")
                             : T("Play it again first. Your answer goes on the issue as you, with PC5's version, the firmware "
                                 "and the game's settings."),
                       T("Still fails"), T("Works now"), 0, NULL);
        break;
    }
    case MINE_TRY: {
        Pc5Controls after;
        char lines[600];
        try_lines_text(ui, at >= 0 ? &ui->library.games[at] : NULL, &after, lines, sizeof(lines));
        pc5_tf(title, sizeof(title), "Try the suggested settings on %s?", at >= 0 ? ui->library.games[at].title : game);
        if (lines[0])
            pc5_tf(body, sizeof(body), "%s. They become the game's own; you can change them in its menu.", lines);
        else
            pc5_tf(body, sizeof(body), "The game has these settings already.");
        confirm_dialog(ui, c, title, body, T("Try them"), T("Cancel"), 0, NULL);
        break;
    }
    case MINE_LOG_ASK:
        pc5_tf(title, sizeof(title), "Send the log of %s?", at >= 0 ? ui->library.games[at].title : game);
        pc5_tf(body, sizeof(body), "The end of your newest session's log goes on issue #%d as you, with paths, addresses and "
                 "account names taken out.", mine->number);
        confirm_dialog(ui, c, title, body, T("Send it"), T("Cancel"), 0, NULL);
        break;
    default:
        break;
    }
}

/* ---- when PC5 opens: the notice, the news, a log wanted --------------------------------------------- */

typedef struct StartJob {
    Pc5Ui *ui;
    char root[PC5_PATH];
    int poll, wanted;
    char key[96], build[96];
} StartJob;

static void *reports_start_worker(void *arg)
{
    StartJob *job = arg;
    Pc5Ui *ui = job->ui;
    if (job->poll) github_poll(job->root, ui->notices, sizeof(ui->notices), &ui->news_issue);
    if (job->wanted) {
        Pc5Buf answer = { 0 };
        Pc5Json json;
        int status = 0;
        if (!pc5_net_get(NULL, PC5_PLAY_SERVER "/v1/wanted", &answer, 1 << 20, &status) && status == 200 && answer.data &&
            !pc5_json_parse(&json, (const char *)answer.data, answer.len, 16384)) {
            uint32_t list = pc5_json_get(&json, 0, "wanted");
            for (uint32_t i = 0; list; i++) {
                uint32_t item = pc5_json_item(&json, list, i);
                char game[96], build[96], issue[24], debug[256];
                if (!item) break;
                json_text_of(&json, item, "game", game, sizeof(game));
                json_text_of(&json, item, "build", build, sizeof(build));
                json_text_of(&json, item, "issue", issue, sizeof(issue));
                json_text_of(&json, item, "debug", debug, sizeof(debug));
                if (!strcmp(game, job->key) && !strcmp(build, job->build) && atoi(issue) > 0 && pc5_debug_valid(debug)) {
                    ui->wanted.issue = atoi(issue);
                    pc5_copy(ui->wanted.debug, sizeof(ui->wanted.debug), debug);
                    break;
                }
            }
            pc5_json_free(&json);
        }
        pc5_buf_free(&answer);
    }
    atomic_store(&ui->start_busy, 0);
    free(job);
    return NULL;
}

/* Once a PC5 version: the open issues whose fix is in this PC5 or an older one told about, two at
 * most, so the player tests them (<root>/pc5/github-reminded.txt keeps the version they were told in). */
static void reports_remind(Pc5Ui *ui)
{
    char path[PC5_PATH], line[300];
    Pc5Buf kept = { 0 };
    int told = 0;
    if (pc5_format(path, sizeof(path), "%s/pc5/github-reminded.txt", ui->root)) return;
    if (!pc5_read_file(path, &kept, 64) && !pc5_buf_terminate(&kept) && !strncmp((const char *)kept.data, PC5_VERSION, strlen(PC5_VERSION)) &&
        (kept.data[strlen(PC5_VERSION)] == '\n' || !kept.data[strlen(PC5_VERSION)])) {
        pc5_buf_free(&kept);
        return;
    }
    pc5_buf_free(&kept);
    ui->mine_count = pc5_my_issues_load(ui->root, ui->mine, PC5_MY_ISSUES);
    for (int i = ui->mine_count - 1; i >= 0 && told < 2; i--) {
        const Pc5MyIssue *mine = &ui->mine[i];
        if (!mine->open || !mine->fix_ready || !mine->fix_version[0] || pc5_version_compare(PC5_VERSION, mine->fix_version) < 0)
            continue;
        pc5_tf(line, sizeof(line), "This PC5 has the fix for %s (#%d): play it, then answer in Settings \xe2\x80\xba Network \xe2\x80\xba My reports.",
               mine->title[0] && strcmp(mine->title, "-") ? mine->title : T("your game"), mine->number);
        notify(ui, line);
        told++;
    }
    say(ui, "PC5 my report reminders=%d", told);
    (void)pc5_write_file(path, PC5_VERSION "\n", strlen(PC5_VERSION) + 1);
}

/* Once the library shows (to_library): the notice that issues need an account (the first three
 * times PC5 opens, until it's linked), and on a thread the news of the player's issues and whether
 * the failing game's issue wants its log. */
static void reports_start(Pc5Ui *ui)
{
    StartJob *job;
    pthread_t thread;
    int linked = pc5_github_linked(ui->root);
    if (ui->start_done) return;
    ui->start_done = 1;
    if (!linked && ui->settings.github_notices < PC5_GITHUB_NOTICES) {
        ui->settings.github_notices++;
        if (pc5_settings_save(ui->root, &ui->settings)) say(ui, "PC5 problem settings: can't write them");
        notify(ui, T("Reporting a problem now needs a GitHub account. Link yours in Settings \xe2\x80\xba Network \xe2\x80\xba "
                     "GitHub account. You'll get updates about your reports right here in PC5."));
        say(ui, "PC5 github notice=%d", ui->settings.github_notices);
    }
    if (linked) reports_remind(ui);
    int index = ui->session.set ? pc5_library_find(&ui->library, ui->session.issue.profile) : -1;
    int wanted = index >= 0 && ui->library.games[index].pc5 && !ui->session.detailed &&
                 ui->session.issue.problem != PC5_LOG_FINE && strncmp(ui->session.build, "unknown", 7) &&
                 !pc5_detailed_waiting(ui->root, ui->session.issue.profile);
    if ((!linked && !wanted) || !(job = calloc(1, sizeof(*job)))) return;
    job->ui = ui;
    job->poll = linked;
    job->wanted = wanted;
    pc5_copy(job->root, sizeof(job->root), ui->root);
    pc5_copy(job->key, sizeof(job->key), ui->session.key);
    /* /v1/wanted's build: the program's head and size */
    pc5_copy(job->build, sizeof(job->build), ui->session.build);
    ui->notices[0] = 0;
    ui->wanted.issue = 0;
    ui->news_issue = 0;
    atomic_store(&ui->start_busy, 1);
    if (pc5_thread_start(&thread, reports_start_worker, job, 1)) {
        atomic_store(&ui->start_busy, 0);
        free(job);
    }
}

/* Every frame: once the thread is done, its notices, and a log wanted asked about on the library. */
static void reports_tick(Pc5Ui *ui)
{
    if (!ui->start_done || atomic_load(&ui->start_busy)) return;
    if (ui->notices[0]) {
        for (char *line = ui->notices, *next; line && *line; line = next) {
            next = strchr(line, '\n');
            if (next) *next++ = 0;
            notify(ui, line);
        }
        ui->notices[0] = 0;
    }
    if (ui->wanted.issue && !ui->wanted.asked && ui->screen == S_LIBRARY) {
        ui->wanted.asked = 1;
        ui->button = 0;
        say(ui, "PC5 detailed wanted issue=%d game=%s", ui->wanted.issue, ui->session.issue.profile);
        go(ui, S_DETAILED_ASK);
        return;
    }
    /* a reply to read: asked about on the library, once, Read it opening it in My reports */
    if (ui->news_issue && !ui->news_asked && ui->screen == S_LIBRARY) {
        ui->news_asked = 1;
        ui->mine_count = pc5_my_issues_load(ui->root, ui->mine, PC5_MY_ISSUES);
        for (int i = 0; i < ui->mine_count; i++)
            if (ui->mine[ui->mine_count - 1 - i].number == ui->news_issue) {
                ui->menu = i;
                ui->list_top = 0;
                ui->button = 0;
                ui->mine_back = S_LIBRARY;
                ui->mine_asking = MINE_NEWS_ASK;
                say(ui, "PC5 my report news ask issue=%d", ui->news_issue);
                go(ui, S_MY_REPORTS);
                break;
            }
    }
}


/* Run once more with detailed logging: Run now starts it; Not now leaves it for its next start (once).
 * Either way the logging is set for that one start (pc5_detailed_set). */
static void detailed_update(Pc5Ui *ui, uint32_t k, uint32_t accept, uint32_t back)
{
    if (k & (PC5_KEY_LEFT | PC5_KEY_RIGHT)) { ui->button = !ui->button; ui->dirty = 1; }
    if (!(k & (accept | back))) return;
    const char *profile = ui->session.issue.profile;
    int now = (k & accept) && !ui->button;
    char error[PC5_ERROR] = "";
    if (pc5_detailed_set(ui->root, profile, ui->wanted.issue, ui->wanted.debug) ||
        pc5_profile_refresh(ui->root, profile, error, sizeof(error))) {
        say(ui, "PC5 problem detailed: can't set it for %s %s", profile, error);
        go(ui, S_LIBRARY);
        return;
    }
    say(ui, "PC5 detailed set game=%s issue=%d now=%d", profile, ui->wanted.issue, now);
    int index = pc5_library_find(&ui->library, profile);
    if (now && index >= 0) {
        ui->selected = index;
        pc5_copy(ui->launch_id, sizeof(ui->launch_id), profile);
        play(ui, S_LIBRARY);
    } else {
        go(ui, S_LIBRARY);
    }
}

static void detailed_draw(Pc5Ui *ui, Pc5Canvas *c)
{
    char title[200], body[700];
    library_screen(ui, c);
    pc5_tf(title, sizeof(title), "Run %s once more with detailed logging?",
             ui->session.title[0] ? ui->session.title : T("the game"));
    pc5_tf(body, sizeof(body), "Its issue (#%d) needs a fuller log to find the cause. Play it until it goes wrong again: "
             "that one run logs more, and its log goes to the issue, without anything about you. Not now: it's done the "
             "next time you start it, once.", ui->wanted.issue);
    confirm_dialog(ui, c, title, body, T("Run now"), T("Not now"), 0, NULL);
}
