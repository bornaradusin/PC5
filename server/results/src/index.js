// SPDX-License-Identifier: GPL-3.0-or-later
// PC5's results server (wrangler.toml): game results from consoles that share them
// (title/pc5_play.h), counted per game for the compatibility list, and GitHub issues about the
// games that fail, through the "PC5 Reports" GitHub App.
//
//   POST /v1/report        a console's result (JSON, pc5_play_report's)
//   POST /v1/flag          {console, game}: Report on the console: its newest result there looked at
//   GET  /v1/games         every game's counts: consoles that got it to boot, its menu, played it
//                          (playable_last: when one last played it, seconds since 1970; 0 if none;
//                          linked_playable, linked_playable_last, linked_playable_on: the same from
//                          consoles linked to GitHub, the only ones that may change a game's status
//                          beyond "needs testing" (compatibility_list.py))
//   GET  /v1/link/client   {client_id}: the GitHub App's client id (public), for PC5's own device flow
//   POST /v1/link/start, /v1/link/poll: gone (410): PC5 links with GitHub itself from 2.6.3-test13 on
//   POST /v1/link/forget   {console}: the console's linked account forgotten (an older PC5's too)
//   POST /v1/linked        {console, token}: the console is linked to a GitHub account in PC5. token:
//                          the account's GitHub user token (PC5 Reports'), over HTTPS, checked with
//                          GitHub (POST /applications/<client id>/token, the App's client id and
//                          secret): only a token of PC5 Reports' counts, and GitHub says whose it is.
//                          Kept: the SHA-256 of that account's name in lower case (hex), never the
//                          token or the name (neither is logged). A bare hash isn't taken. Sent when
//                          it's linked and once a day while it is (a renamed account follows);
//                          20 consoles an address an hour
//   GET  /v1/linked/<sha256>  {linked: true | false}: whether a console is linked to that account, for
//                          the check on issues opened on GitHub's site (linked_check.py) (public)
//   GET  /v1/log/<id>      a report with its log (Authorization: Bearer ADMIN_TOKEN)
//   GET  /v1/log/<id>/<key>.log  the log alone, for anyone with its link: the link goes on the game's
//                          issue, so others can help. Paths were taken out on the console.
//   POST /v1/ban           {console} (ADMIN_TOKEN)
//   GET  /v1/check         the GitHub App's access to the repository, tried (ADMIN_TOKEN)
//   GET  /v1/wanted        the games whose full log is wanted, and the logging to run them with once
//                          more: {wanted: [{game, build, issue, debug}]} (public). debug: WINEDEBUG
//                          channels from DEBUG_CHANNELS only, comma-separated ("+seh,+tid,+loaddll")
//   POST /v1/issue-for     {game | key, build?, console?} (as a report has it, or /v1/status's game): {game: its key, issue: the open
//                          issue PC5's Report joins, 0 when none (set by the Action), playing: other
//                          consoles the same build played on, playable_on: the newest PC5 it did} (public)
//   POST /v1/ping          {console, pc5}: PC5 is open (every 5 minutes); only the random id, its version and
//                          when it was last seen are kept (90 days), one write a minute a console at most
//   GET  /v1/stats         {online: consoles seen in the last 10 minutes, consoles: that ever sent a report,
//                          reports, games, updated} (public, not cached)
//   GET  /v1/badge/{online,consoles,reports,games}.svg   the same as badges (not cached, for GitHub's proxy)
//   POST /v1/status        {console}: the confirmed failures this console is one of (auto_issues.py):
//                          {items: [{key, game, sig, words, debug, issue, title, body, comment}]}.
//                          issue 0: none yet: a console linked to GitHub opens it with title and body,
//                          as its player; else it joins issue (once) by posting comment as its player.
//                          A console not linked does nothing. Nothing about a player is sent or kept.
//   POST /v1/opened        {key, issue}: the issue a console just opened for key; checked on GitHub
//                          (open, its body's mark names key) before the others are told to join it
//   POST /v1/full-log      {console, game, build, pc5, started, detailed, log}: a console's whole log
//                          (paths taken out, at most 1 MiB), taken only for an entry in /v1/wanted, and
//                          one for each: the entry is then done, and no other console is asked
//
// For PC5's automatic issues (.github/scripts/auto_issues.py, a GitHub Action), with ADMIN_TOKEN:
//   GET  /v1/admin/reports?after=<id>&limit=<n>   reports in id order, without their logs; account: the
//                          hash of the GitHub account the console is linked to now ("" none), so the
//                          Action can tell an issue's reporter's own console (POST /v1/linked)
//   POST /v1/admin/signature  {items: [{id, signature}]}: a report's crash signature, worked out
//                          from its log by the Action, kept so each log is read once
//   GET  /v1/admin/mode, POST /v1/admin/mode {mode}: "action" (auto_issues.py works on GitHub) or
//                          "none"/"worker" (it only writes its summary): this server itself never does
//   POST /v1/admin/wanted  {game, build, issue, sig, debug} wanted (only for a game and signature with
//                          an issue already: the Action's rule), or {game, build, remove: true}. An
//                          entry a full log came for is done: wanted again for that issue, it's ignored.
//   POST /v1/admin/issues  {items: [{game, issue}]}: each game's open issue (issue 0: none), for /v1/issue-for
//   POST /v1/admin/confirmed  {items: [{key, game, sig, words, debug, issue, title, body, comment, consoles}]}:
//                          the confirmed failures, all of them (the ones not named go)
//   GET  /v1/admin/full-logs?after=<id>  full logs sent, with them; POST /v1/admin/full-logs/taken {id}
//
// A report may carry "report": {"kind": "crash" | "sound" | "picture" | "controls" | "performance" |
// "other", "text": "500 characters at most"} with "reported": true (/v1/flag takes the same beside
// console and game). Kept as data: from PC5 2.6.3-test13 on, a player's Report goes to GitHub as
// the player (a linked account), not through here, and an anonymous report never opens an issue.
// "detailed": true marks a session run again with more logging for a wanted entry: kept, never
// counted toward an issue (auto_issues.py). A failed report's answer has "full_log_wanted": true and
// "debug" when its game and build are wanted: the console may run the game once more with that
// logging and send the whole log to /v1/full-log.
//
// This server never opens, comments on or closes an issue: every issue has a player's linked GitHub
// account behind it, opened from their console as them (/v1/status, /v1/issue-for, /v1/opened),
// and the Action (auto_issues.py) keeps them. Reports from consoles not linked are anonymous data:
// they count on the compatibility list and on issues that exist, and never open one.

const DAY = 86400;
const LOG_DAYS = 90;          // logs (private) and full logs kept; a report's other fields stay, for the counts
const FULL_LOG_MAX = 1 << 20;
// The WINEDEBUG channels a wanted entry may ask for: light ones that say where and why a game fails.
// Never relay, snoop, heap, file, reg, server or "all" (heavy: a game crawls, logs grow huge),
// except err+all, warn+all and fixme-all (messages, not traces). PC5 checks the same list.
export const DEBUG_CHANNELS = ["seh", "tid", "pid", "timestamp", "loaddll", "module", "process", "threadname",
  "d3d", "d3d9", "d3d11", "d3d12", "dxgi", "vulkan", "opengl", "wgl", "xinput", "dinput", "hid", "winmm", "dsound",
  "mmdevapi", "xaudio2", "xact3", "virtual", "steam"];
export function debugValid(debug) {
  if (typeof debug !== "string" || debug.length > 200) return false;
  if (debug === "") return true;
  return debug.split(",").every((item) => {
    const m = /^(err|warn|fixme|trace)?([+-])([a-z0-9_]+)$/.exec(item);
    if (!m) return false;
    if (m[3] === "all") return ((m[1] === "err" || m[1] === "warn") && m[2] === "+") || (m[1] === "fixme" && m[2] === "-");
    return DEBUG_CHANNELS.includes(m[3]);
  });
}
const PER_CONSOLE_DAY = 200;
const KINDS = ["crash", "sound", "picture", "controls", "performance", "other"];
const MAX_BODY = 1 << 20;
const PER_CONSOLE_HOUR = 30;
const PER_IP_HOUR = 120;
const LINKED_PER_IP_HOUR = 20;
const LEVELS = ["none", "boots", "menu", "playable"];
const ENDINGS = ["closed", "crashed", "failed", "unknown"];

export default {
  async fetch(request, env, ctx) {
    try {
      return await route(request, env, ctx);
    } catch (error) {
      console.log("error", error && error.stack ? error.stack : String(error));
      return json({ error: "server" }, 500);
    }
  },
  async scheduled(event, env) {
    const now = nowS();
    // A log on an issue still open is kept while it is open.
    await env.DB.prepare(
      `UPDATE reports SET log = NULL WHERE log IS NOT NULL AND at < ?
       AND NOT (posted = 1 AND game IN (SELECT id FROM games WHERE issue_open = 1))`
    ).bind(now - LOG_DAYS * DAY).run();
    await env.DB.prepare("DELETE FROM links WHERE expires < ?").bind(now).run();
    await env.DB.prepare("DELETE FROM full_logs WHERE at < ?").bind(now - LOG_DAYS * DAY).run();
    await env.DB.prepare("DELETE FROM pings WHERE last_seen < ?").bind(now - LOG_DAYS * DAY).run();
    // The sender's hashed address is only for the hourly limit: forgotten after the logs' time.
    await env.DB.prepare("UPDATE reports SET ip = '' WHERE ip != '' AND at < ?").bind(now - LOG_DAYS * DAY).run();
    await env.DB.prepare("UPDATE linked_accounts SET ip = '' WHERE ip != '' AND at < ?").bind(now - DAY).run();
  },
};

// ---- PC5 open now, and the counts (badges for the summary issue) --------------------------------

const ONLINE_S = 600;        // a console seen this recently has PC5 open (it pings every 5 minutes)
const PING_EVERY_S = 60;     // pings closer together than this aren't written
const NO_CACHE = { "cache-control": "no-cache, max-age=0", "access-control-allow-origin": "*" };
const BADGE_LABELS = { online: "online now", consoles: "consoles", reports: "reports", games: "games" };

// The heartbeat: {console, pc5} only. Kept: the console's random id, its PC5 version, when it was seen.
async function ping(env, body) {
  if (!body || !isConsole(body.console)) return json({ error: "bad request" }, 400);
  const now = nowS();
  await env.DB.prepare(
    `INSERT INTO pings (console, pc5, first_seen, last_seen) VALUES (?, ?, ?, ?)
     ON CONFLICT(console) DO UPDATE SET last_seen = excluded.last_seen, pc5 = excluded.pc5
     WHERE pings.last_seen <= excluded.last_seen - ?`
  ).bind(body.console, text(body.pc5, 32), now, now, PING_EVERY_S).run();
  return new Response(null, { status: 204 });
}

let statsCache = { at: 0, value: null };

async function stats(env) {
  const now = nowS();
  if (statsCache.value && now - statsCache.at < 30) return statsCache.value;
  const [online, counts] = await env.DB.batch([
    env.DB.prepare("SELECT COUNT(*) AS n FROM pings WHERE last_seen >= ? AND console NOT IN (SELECT console FROM bans)")
      .bind(now - ONLINE_S),
    env.DB.prepare(
      `SELECT COUNT(DISTINCT console) AS consoles, COUNT(*) AS reports, COUNT(DISTINCT game) AS games FROM reports
       WHERE console NOT IN (SELECT console FROM bans)`
    ),
  ]);
  const c = (counts.results && counts.results[0]) || {};
  const value = {
    online: int((online.results && online.results[0] && online.results[0].n) || 0),
    consoles: int(c.consoles || 0),
    reports: int(c.reports || 0),
    games: int(c.games || 0),
    updated: now,
  };
  statsCache = { at: now, value };
  return value;
}

export function formatNumber(n) {
  return String(Math.max(0, Math.floor(Number(n) || 0))).replace(/\B(?=(\d{3})+(?!\d))/g, ",");
}

const escapeXml = (s) => String(s).replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[c]);

// A shields-like badge: the label on grey, the value on green.
export function badge(label, value) {
  const width = (s) => Math.round(String(s).length * 6.5 + 12);
  const a = width(label), b = width(value), w = a + b;
  const l = escapeXml(label), v = escapeXml(value);
  return `<svg xmlns="http://www.w3.org/2000/svg" width="${w}" height="20" role="img" aria-label="${l}: ${v}">` +
    `<title>${l}: ${v}</title><linearGradient id="s" x2="0" y2="100%"><stop offset="0" stop-color="#bbb" stop-opacity=".1"/>` +
    `<stop offset="1" stop-opacity=".1"/></linearGradient><clipPath id="r"><rect width="${w}" height="20" rx="3" fill="#fff"/></clipPath>` +
    `<g clip-path="url(#r)"><rect width="${a}" height="20" fill="#555"/><rect x="${a}" width="${b}" height="20" fill="#4c1"/>` +
    `<rect width="${w}" height="20" fill="url(#s)"/></g><g fill="#fff" text-anchor="middle" ` +
    `font-family="Verdana,Geneva,DejaVu Sans,sans-serif" font-size="11"><text x="${a / 2}" y="14">${l}</text>` +
    `<text x="${a + b / 2}" y="14">${v}</text></g></svg>`;
}

async function route(request, env, ctx) {
  const url = new URL(request.url);
  const path = url.pathname;
  if (request.method === "GET" && path === "/v1/games") return games(env);
  const shared = /^\/v1\/log\/(\d+)\/([0-9a-f]{32})\.log$/.exec(path);
  if (request.method === "GET" && shared) return sharedLog(env, shared[1], shared[2]);
  if (request.method === "GET" && path.startsWith("/v1/log/")) return readLog(request, env, path.slice(8));
  if (request.method === "GET" && path === "/v1/check") return check(request, env);
  if (request.method === "GET" && path === "/v1/wanted") return wantedList(env);
  if (request.method === "GET" && path === "/v1/link/client") return json({ client_id: env.GITHUB_CLIENT_ID || "" });
  const account = /^\/v1\/linked\/([0-9a-f]{64})$/.exec(path);
  if (request.method === "GET" && account) return linkedRead(env, account[1]);
  if (request.method === "GET" && path === "/v1/stats") return json(await stats(env), 200, NO_CACHE);
  const badgeName = /^\/v1\/badge\/(online|consoles|reports|games)\.svg$/.exec(path);
  if (request.method === "GET" && badgeName) {
    const all = await stats(env);
    return new Response(badge(BADGE_LABELS[badgeName[1]], formatNumber(all[badgeName[1]])), {
      headers: { "content-type": "image/svg+xml; charset=utf-8", ...NO_CACHE },
    });
  }
  if (request.method === "POST" && path === "/v1/ping") return ping(env, await readJson(request));
  if (request.method === "POST" && path === "/v1/status") return status(env, await readJson(request));
  if (request.method === "POST" && path === "/v1/opened") return opened(env, await readJson(request));
  if (request.method === "POST" && path === "/v1/issue-for") {
    const body = await readJson(request);
    // The game as a report has it, or its key as /v1/status gave it.
    const given = body && typeof body.key === "string" && /^(steam|gog|exe|pc5)-[a-z0-9._-]{1,62}$/.test(body.key);
    if (!body || (!given && (!body.game || !isGame(body.game.id)))) return json({ error: "bad request" }, 400);
    const key = given ? body.key : gameKey(body.game);
    const row = await env.DB.prepare("SELECT issue FROM games WHERE id = ? AND issue_open = 1").bind(key).first();
    // The same build played on other consoles (Report says so), and the newest PC5 it played on.
    let playing = 0, playable_on = "";
    const build = body.build || {};
    const sha = text(build.exe_head_sha256, 64);
    if (/^[0-9a-f]{64}$/.test(sha)) {
      const { results } = await env.DB.prepare(
        `SELECT console, pc5 FROM reports WHERE game = ? AND level = 'playable' AND build LIKE ? AND console != ?
           AND console NOT IN (SELECT console FROM bans) GROUP BY console, pc5`
      ).bind(key, `${sha}:${int(build.exe_size)}:%`, isConsole(body.console) ? body.console : "").all();
      playing = new Set(results.map((r) => r.console)).size;
      for (const r of results) if (!playable_on || versionCompare(r.pc5, playable_on) > 0) playable_on = r.pc5;
    }
    return json({ game: key, issue: row && row.issue ? row.issue : 0, playing, playable_on });
  }
  if (path.startsWith("/v1/admin/")) {
    if (!admin(request, env)) return json({ error: "not allowed" }, 403);
    if (request.method === "GET" && path === "/v1/admin/reports") return adminReports(env, url);
    if (request.method === "GET" && path === "/v1/admin/mode") return json({ mode: await mode(env) });
    if (request.method === "GET" && path === "/v1/admin/full-logs") return adminFullLogs(env, url);
  }
  if (request.method !== "POST") return json({ error: "not found" }, 404);
  const body = await readJson(request);
  if (!body) return json({ error: "bad request" }, 400);
  if (path === "/v1/report") return report(request, env, ctx, body);
  if (path === "/v1/flag") return flag(env, ctx, body);
  // Older PC5s linked an account through here: a PC5 from 2.6.3-test13 on links with GitHub itself,
  // and only says that it's linked, with the account's name's hash (/v1/linked).
  if (path === "/v1/link/start" || path === "/v1/link/poll") return json({ error: "update PC5" }, 410);
  if (path === "/v1/link/forget") return linkForget(env, body);
  if (path === "/v1/linked") return linkedSet(request, env, body);
  if (path === "/v1/ban") return ban(request, env, body);
  if (path === "/v1/full-log") return fullLog(env, body);
  if (path.startsWith("/v1/admin/")) {
    if (!admin(request, env)) return json({ error: "not allowed" }, 403);
    if (path === "/v1/admin/signature") return adminSignature(env, body);
    if (path === "/v1/admin/mode") return setMode(env, body);
    if (path === "/v1/admin/wanted") return adminWanted(env, body);
    if (path === "/v1/admin/full-logs/taken") return adminTaken(env, body);
    if (path === "/v1/admin/issues") return adminIssues(env, body);
    if (path === "/v1/admin/confirmed") return adminConfirmed(env, body);
  }
  return json({ error: "not found" }, 404);
}

// ---- helpers ---------------------------------------------------------------------------------

function nowS() {
  return Math.floor(Date.now() / 1000);
}

function json(value, status = 200, headers = {}) {
  return new Response(JSON.stringify(value), {
    status,
    headers: { "content-type": "application/json; charset=utf-8", ...headers },
  });
}

async function readJson(request) {
  const length = Number(request.headers.get("content-length") || 0);
  if (length > MAX_BODY) return null;
  const text = await request.text();
  if (text.length > MAX_BODY) return null;
  try {
    const value = JSON.parse(text);
    return value && typeof value === "object" && !Array.isArray(value) ? value : null;
  } catch {
    return null;
  }
}

function text(value, max) {
  return typeof value === "string" ? value.slice(0, max) : "";
}

function int(value) {
  const n = Number(value);
  return Number.isFinite(n) && n >= 0 ? Math.floor(n) : 0;
}

const isConsole = (id) => typeof id === "string" && /^[0-9a-f]{32}$/.test(id);
export const isAccountHash = (hash) => typeof hash === "string" && /^[0-9a-f]{64}$/.test(hash);
const isGame = (id) => typeof id === "string" && /^[a-z0-9][a-z0-9._-]{0,63}$/.test(id);

async function sha256Hex(data) {
  const digest = await crypto.subtle.digest("SHA-256", new TextEncoder().encode(data));
  return [...new Uint8Array(digest)].map((b) => b.toString(16).padStart(2, "0")).join("");
}

function admin(request, env) {
  const auth = request.headers.get("authorization") || "";
  return env.ADMIN_TOKEN && auth === `Bearer ${env.ADMIN_TOKEN}`;
}

// "2.6.3-test10" < "2.6.3" < "2.6.4-test1": numbers compared as numbers, a test before its release.
export function versionCompare(a, b) {
  const parse = (v) => {
    const m = /^v?(\d+)\.(\d+)\.(\d+)(?:-test(\d+))?/.exec(v || "");
    return m ? [+m[1], +m[2], +m[3], m[4] === undefined ? Infinity : +m[4]] : null;
  };
  const x = parse(a), y = parse(b);
  if (!x || !y) return x ? 1 : y ? -1 : 0;
  for (let i = 0; i < 4; i++) if (x[i] !== y[i]) return x[i] < y[i] ? -1 : 1;
  return 0;
}

// What may go on a public issue: no paths, nothing long.
// ---- reports ---------------------------------------------------------------------------------

// Which game a report is about, the same on every console: its Steam app id, else its GOG id, else
// its program's name with the product name inside it ("exe-dirt3-game-dirt-3"). PC5's own id for it
// (from the folder's name) can differ between consoles.
export function gameKey(game) {
  const steam = int(game.steam_appid), gog = int(game.gog_id);
  if (steam) return `steam-${steam}`;
  if (gog) return `gog-${gog}`;
  const slug = (s) => text(s, 200).toLowerCase().replace(/\.exe$/, "").replace(/[^a-z0-9]+/g, "-").replace(/^-+|-+$/g, "");
  const key = [slug(game.exe), slug(game.product)].filter(Boolean).join("-").slice(0, 58).replace(/-+$/, "");
  return key ? `exe-${key}` : `pc5-${game.id}`;
}

async function report(request, env, ctx, body) {
  const now = nowS();
  const consoleId = body.console;
  const game = body.game || {};
  const build = body.build || {};
  const result = body.result || {};
  if (!isConsole(consoleId) || !isGame(game.id) || !LEVELS.includes(result.level) || !ENDINGS.includes(result.end))
    return json({ error: "bad report" }, 400);
  if (await env.DB.prepare("SELECT 1 FROM bans WHERE console = ?").bind(consoleId).first())
    return json({ ok: true }, 202);   // taken, and ignored
  const ip = await sha256Hex(`${env.IP_SALT || ""}:${request.headers.get("cf-connecting-ip") || ""}`);
  const hour = now - 3600;
  const counts = await env.DB.batch([
    env.DB.prepare("SELECT COUNT(*) AS n FROM reports WHERE console = ? AND at > ?").bind(consoleId, hour),
    env.DB.prepare("SELECT COUNT(*) AS n FROM reports WHERE ip = ? AND at > ?").bind(ip, hour),
    env.DB.prepare("SELECT COUNT(*) AS n FROM reports WHERE console = ? AND at > ?").bind(consoleId, now - DAY),
  ]);
  if (counts[0].results[0].n >= PER_CONSOLE_HOUR || counts[1].results[0].n >= PER_IP_HOUR || counts[2].results[0].n >= PER_CONSOLE_DAY)
    return json({ error: "too many" }, 429, { "retry-after": "3600" });

  const bad = result.end === "crashed" || result.end === "failed";
  const reported = body.reported === true;
  const said = reportOf(body);
  const row = {
    console: consoleId,
    game: gameKey(game),
    pc5_id: game.id,
    // The build: the program's first 4 MiB's hash and size, and the game folder's size and files.
    build: `${text(build.exe_head_sha256, 64) || "unknown"}:${int(build.exe_size)}:${int(build.folder_bytes)}:${int(build.folder_files)}`,
    exe: text(game.exe, 120),
    pc5: text(body.pc5, 32),
    firmware: text(body.firmware, 32),
    started: int(body.started),
    seconds: int(result.seconds),
    level: result.level,
    ending: result.end,
    problem: text(result.problem, 120),
    cause: text(result.cause, 200),
    exit_code: /^0x[0-9a-f]{8}$/.test(result.exit_code || "") ? result.exit_code : "",
    detail: text(result.detail, 400),
    mode: text(body.mode, 32),
    settings: JSON.stringify(typeof body.settings === "object" && body.settings ? body.settings : {}).slice(0, 4000),
    log: bad || reported ? text(body.log, 400000) : null,
    log_key: "",
    report_kind: reported ? said.kind : "",
    report_text: reported ? said.text : "",
    detailed: body.detailed === true ? 1 : 0,
    linked: body.linked === true ? 1 : 0,   // the console is linked to its player's GitHub account (PC5 says so)
  };
  if (row.log) row.log_key = [...crypto.getRandomValues(new Uint8Array(16))].map((b) => b.toString(16).padStart(2, "0")).join("");
  const inserted = await env.DB.prepare(
    `INSERT OR IGNORE INTO reports (at, console, ip, game, build, exe, pc5, firmware, started, seconds, level, ending,
       reported, problem, detail, mode, settings, log, exit_code, pc5_id, cause, log_key, report_kind, report_text, detailed, linked)
     VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)`
  ).bind(now, row.console, ip, row.game, row.build, row.exe, row.pc5, row.firmware, row.started, row.seconds, row.level,
         row.ending, reported ? 1 : 0, row.problem, row.detail, row.mode, row.settings, row.log, row.exit_code, row.pc5_id, row.cause, row.log_key,
         row.report_kind, row.report_text, row.detailed, row.linked).run();
  if (!inserted.meta.changes) return json({ ok: true, duplicate: true }, 200);
  const reportId = inserted.meta.last_row_id;
  await env.DB.prepare(
    `INSERT INTO games (id, title, steam_appid, gog_id, product, updated) VALUES (?, ?, ?, ?, ?, ?)
     ON CONFLICT (id) DO UPDATE SET title = CASE WHEN excluded.title != '' THEN excluded.title ELSE games.title END,
       product = CASE WHEN excluded.product != '' THEN excluded.product ELSE games.product END,
       steam_appid = CASE WHEN excluded.steam_appid THEN excluded.steam_appid ELSE games.steam_appid END,
       gog_id = CASE WHEN excluded.gog_id THEN excluded.gog_id ELSE games.gog_id END, updated = excluded.updated`
  ).bind(row.game, text(game.title, 120) || text(game.product, 120), int(game.steam_appid), int(game.gog_id),
         text(game.product, 120), now).run();
  // No issue is ever opened or commented on from here: an issue needs a player's linked GitHub
  // account, and only their console (as them) or the Action does anything on GitHub.
  const wanted = bad && !row.detailed ? await env.DB.prepare(
    "SELECT issue, debug FROM wanted WHERE game = ? AND (build = ? OR build = '')").bind(row.game, buildKey(row.build)).first() : null;
  return json(wanted ? { ok: true, full_log_wanted: true, debug: wanted.debug } : { ok: true }, 201);
}

// Report (PC5's, for a game's problem) after its result was sent: the console's newest result for
// the game marked, once, and its issue opened or commented on.
async function flag(env, ctx, body) {
  if (!isConsole(body.console) || !isGame(body.game)) return json({ error: "bad request" }, 400);
  if (await env.DB.prepare("SELECT 1 FROM bans WHERE console = ?").bind(body.console).first()) return json({ ok: true }, 202);
  const row = await env.DB.prepare("SELECT * FROM reports WHERE console = ? AND pc5_id = ? ORDER BY at DESC LIMIT 1")
    .bind(body.console, body.game).first();
  if (!row) return json({ error: "no result" }, 404);
  if (row.reported) return json({ ok: true, already: true });
  const said = reportOf(body);
  await env.DB.prepare("UPDATE reports SET reported = 1, report_kind = ?, report_text = ? WHERE id = ?")
    .bind(said.kind, said.text, row.id).run();
  return json({ ok: true });
}

// ---- PC5's automatic issues (auto_issues.py) ---------------------------------------------------

// A player's own report: its kind and words ("other" and "" when it didn't say).
export function reportOf(body) {
  const said = body && typeof body.report === "object" && body.report ? body.report : {};
  return {
    kind: KINDS.includes(said.kind) ? said.kind : "other",
    text: text(said.text, 500).replace(/[\u0000-\u0008\u000b-\u001f\u007f]/g, " ").trim(),
  };
}

// A build as one copy of a game: the program's first 4 MiB's hash and its size (row.build's first
// two parts; the folder's size changes with what the game writes into it).
export function buildKey(build) {
  return String(build || "").split(":").slice(0, 2).join(":");
}

async function mode(env) {
  try {
    const row = await env.DB.prepare("SELECT value FROM settings WHERE key = 'github'").first();
    return row && ["worker", "action", "none"].includes(row.value) ? row.value : "worker";
  } catch {
    return "worker";   // before the settings table is made
  }
}

async function setMode(env, body) {
  if (!["worker", "action", "none"].includes(body.mode)) return json({ error: "bad request" }, 400);
  await env.DB.prepare("INSERT OR REPLACE INTO settings (key, value) VALUES ('github', ?)").bind(body.mode).run();
  return json({ ok: true, mode: body.mode });
}

async function adminReports(env, url) {
  const after = int(url.searchParams.get("after"));
  const limit = Math.min(Math.max(int(url.searchParams.get("limit")) || 500, 1), 2000);
  const { results } = await env.DB.prepare(
    `SELECT r.id, r.at, r.console, r.game, r.pc5_id, r.build, r.exe, r.pc5, r.firmware, r.started, r.seconds, r.level,
       r.ending, r.reported, r.problem, r.cause, r.detail, r.mode, r.settings, r.exit_code, r.report_kind, r.report_text,
       r.signature, r.detailed, r.linked, r.log IS NOT NULL AS has_log, g.title, g.steam_appid, g.gog_id, g.product,
       COALESCE(la.account, '') AS account
     FROM reports r JOIN games g ON g.id = r.game LEFT JOIN linked_accounts la ON la.console = r.console
     WHERE r.id > ? AND r.console NOT IN (SELECT console FROM bans) ORDER BY r.id LIMIT ?`
  ).bind(after, limit).all();
  return json({ reports: results, next: results.length === limit ? results[results.length - 1].id : 0 });
}

async function adminSignature(env, body) {
  const items = Array.isArray(body.items) ? body.items.slice(0, 500) : [];
  const statements = items.filter((i) => int(i.id) && typeof i.signature === "string")
    .map((i) => env.DB.prepare("UPDATE reports SET signature = ? WHERE id = ?").bind(text(i.signature, 200), int(i.id)));
  if (statements.length) await env.DB.batch(statements);
  return json({ ok: true, updated: statements.length });
}

async function adminWanted(env, body) {
  if (!isGame(body.game)) return json({ error: "bad request" }, 400);
  const build = buildKey(text(body.build, 120));
  if (body.remove === true) {
    await env.DB.prepare("DELETE FROM wanted WHERE game = ? AND build = ?").bind(body.game, build).run();
    return json({ ok: true });
  }
  const debug = body.debug === undefined ? "" : body.debug;
  if (!int(body.issue) || !debugValid(debug)) return json({ error: "bad request" }, 400);
  const done = await env.DB.prepare("SELECT 1 FROM wanted_done WHERE game = ? AND build = ? AND issue = ?")
    .bind(body.game, build, int(body.issue)).first();
  if (done) return json({ ok: true, done: true });
  await env.DB.prepare("INSERT OR REPLACE INTO wanted (game, build, issue, at, sig, debug) VALUES (?, ?, ?, ?, ?, ?)")
    .bind(body.game, build, int(body.issue), nowS(), text(body.sig, 200), debug).run();
  return json({ ok: true });
}

async function adminIssues(env, body) {
  const items = Array.isArray(body.items) ? body.items.slice(0, 2000) : [];
  const statements = items.filter((i) => isGame(i.game)).map((i) => env.DB.prepare(
    "UPDATE games SET issue = CASE WHEN ? THEN ? ELSE issue END, issue_open = ? WHERE id = ?"
  ).bind(int(i.issue) ? 1 : 0, int(i.issue), int(i.issue) ? 1 : 0, i.game));
  for (let at = 0; at < statements.length; at += 100) await env.DB.batch(statements.slice(at, at + 100));
  return json({ ok: true, updated: statements.length });
}

async function adminConfirmed(env, body) {
  const items = (Array.isArray(body.items) ? body.items : []).filter((i) => typeof i.key === "string" && isGame(i.game)).slice(0, 2000);
  const statements = [env.DB.prepare("DELETE FROM confirmed"), env.DB.prepare("DELETE FROM confirmed_consoles")];
  for (const i of items) {
    // An issue a console said it opened, that this list doesn't know yet, is kept.
    statements.push(env.DB.prepare(
      `INSERT INTO confirmed (key, game, sig, words, debug, issue, title, body, comment, at) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)`
    ).bind(text(i.key, 300), i.game, text(i.sig, 200), text(i.words, 200), debugValid(i.debug || "") ? i.debug || "" : "",
           int(i.issue), text(i.title, 240), text(i.body, 60000), text(i.comment, 4000), nowS()));
    for (const c of (Array.isArray(i.consoles) ? i.consoles : []).filter(isConsole).slice(0, 500))
      statements.push(env.DB.prepare("INSERT OR IGNORE INTO confirmed_consoles (key, console) VALUES (?, ?)").bind(text(i.key, 300), c));
  }
  const opened = await env.DB.prepare("SELECT key, issue FROM opened_issues WHERE at > ?").bind(nowS() - 2 * 3600).all();
  for (const o of opened.results)
    statements.push(env.DB.prepare("UPDATE confirmed SET issue = ? WHERE key = ? AND issue = 0").bind(o.issue, o.key));
  for (let at = 0; at < statements.length; at += 100) await env.DB.batch(statements.slice(at, at + 100));
  return json({ ok: true, items: items.length });
}

async function status(env, body) {
  if (!body || !isConsole(body.console)) return json({ error: "bad request" }, 400);
  if (await env.DB.prepare("SELECT 1 FROM bans WHERE console = ?").bind(body.console).first()) return json({ items: [] });
  const { results } = await env.DB.prepare(
    `SELECT c.key, c.game, c.sig, c.words, c.debug, c.issue, c.title, c.body, c.comment FROM confirmed c
     JOIN confirmed_consoles k ON k.key = c.key WHERE k.console = ? ORDER BY c.at`
  ).bind(body.console).all();
  return json({ items: results.map((r) => (r.issue ? { ...r, title: "", body: "" } : { ...r, comment: "" })) });
}

// A console opened an issue for a confirmed failure (as its player): checked on GitHub, then the
// other consoles are told to join it, until the Action's next run sees it.
async function opened(env, body) {
  if (!body || typeof body.key !== "string" || !int(body.issue)) return json({ error: "bad request" }, 400);
  const row = await env.DB.prepare("SELECT game, sig, issue FROM confirmed WHERE key = ?").bind(body.key).first();
  if (!row) return json({ error: "not confirmed" }, 404);
  if (row.issue) return json({ ok: true, issue: row.issue });
  if (!env.GITHUB_APP_ID || !env.GITHUB_APP_KEY) return json({ error: "github" }, 503);
  const issue = await github(env, "GET", `/repos/${env.REPO}/issues/${int(body.issue)}`).catch(() => null);
  const mark = /<!-- pc5-auto: (\{.*?\}) -->/.exec((issue && issue.body) || "");
  let state = null;
  try {
    state = mark ? JSON.parse(mark[1]) : null;
  } catch {}
  if (!issue || issue.state !== "open" || issue.pull_request || !state || state.game !== row.game || state.sig !== row.sig)
    return json({ error: "not that issue" }, 409);
  await env.DB.batch([
    env.DB.prepare("UPDATE confirmed SET issue = ? WHERE key = ? AND issue = 0").bind(int(body.issue), body.key),
    env.DB.prepare("INSERT OR REPLACE INTO opened_issues (key, issue, at) VALUES (?, ?, ?)").bind(body.key, int(body.issue), nowS()),
    env.DB.prepare("UPDATE games SET issue = ?, issue_open = 1 WHERE id = ? AND issue_open = 0").bind(int(body.issue), row.game),
  ]);
  return json({ ok: true, issue: int(body.issue) });
}

async function wantedList(env) {
  const { results } = await env.DB.prepare("SELECT game, build, issue, debug FROM wanted ORDER BY at").all();
  return json({ wanted: results }, 200, { "cache-control": "public, max-age=300", "access-control-allow-origin": "*" });
}

async function fullLog(env, body) {
  const consoleId = body.console;
  const game = body.game || {};
  const build = body.build || {};
  if (!isConsole(consoleId) || !isGame(game.id) || typeof body.log !== "string" || !body.log.length)
    return json({ error: "bad request" }, 400);
  if (body.log.length > FULL_LOG_MAX) return json({ error: "too big" }, 413);
  if (await env.DB.prepare("SELECT 1 FROM bans WHERE console = ?").bind(consoleId).first()) return json({ ok: true }, 202);
  const key = gameKey(game);
  const copy = `${text(build.exe_head_sha256, 64) || "unknown"}:${int(build.exe_size)}`;
  const wanted = await env.DB.prepare("SELECT issue, build FROM wanted WHERE game = ? AND (build = ? OR build = '')")
    .bind(key, copy).first();
  if (!wanted) return json({ error: "not wanted" }, 409);
  const mine = await env.DB.prepare("SELECT COUNT(*) AS n FROM full_logs WHERE console = ? AND at > ?")
    .bind(consoleId, nowS() - DAY).first();
  if (mine.n >= 3) return json({ error: "too many" }, 429, { "retry-after": "86400" });
  // One full log an entry: the entry is done once one is taken. A full log never opens an issue:
  // the Action only puts it on the entry's issue, which was there before it was wanted.
  const taken = await env.DB.prepare("DELETE FROM wanted WHERE game = ? AND build = ? AND issue = ?")
    .bind(key, wanted.build, wanted.issue).run();
  if (!taken.meta.changes) return json({ ok: true, enough: true }, 200);
  await env.DB.batch([
    env.DB.prepare("INSERT OR IGNORE INTO wanted_done (game, build, issue, at) VALUES (?, ?, ?, ?)").bind(key, wanted.build, wanted.issue, nowS()),
    env.DB.prepare("INSERT INTO full_logs (at, console, game, build, pc5, issue, log, detailed) VALUES (?, ?, ?, ?, ?, ?, ?, ?)")
      .bind(nowS(), consoleId, key, wanted.build, text(body.pc5, 32), wanted.issue, body.log, body.detailed === true ? 1 : 0),
  ]);
  return json({ ok: true }, 201);
}

async function adminFullLogs(env, url) {
  const { results } = await env.DB.prepare(
    "SELECT id, at, game, build, pc5, issue, detailed, log FROM full_logs WHERE id > ? AND taken = 0 ORDER BY id LIMIT 10"
  ).bind(int(url.searchParams.get("after"))).all();
  return json({ full_logs: results });
}

async function adminTaken(env, body) {
  await env.DB.prepare("UPDATE full_logs SET taken = 1 WHERE id = ?").bind(int(body.id)).run();
  return json({ ok: true });
}

// ---- the compatibility list ------------------------------------------------------------------

async function games(env) {
  const { results } = await env.DB.prepare(
    `SELECT g.id, g.title, g.product, g.steam_appid, g.gog_id, g.issue, g.issue_open,
       COUNT(DISTINCT CASE WHEN r.level = 'playable' THEN r.console END) AS playable,
       COUNT(DISTINCT CASE WHEN r.level IN ('menu', 'playable') THEN r.console END) AS menu,
       COUNT(DISTINCT CASE WHEN r.level != 'none' THEN r.console END) AS boots,
       COUNT(DISTINCT CASE WHEN r.ending IN ('crashed', 'failed') THEN r.console END) AS failing,
       COUNT(DISTINCT r.build) AS builds, MAX(r.at) AS last,
       COALESCE(MAX(CASE WHEN r.level = 'playable' THEN r.at END), 0) AS playable_last,
       COUNT(DISTINCT CASE WHEN r.level = 'playable' AND r.linked = 1 THEN r.console END) AS linked_playable,
       COALESCE(MAX(CASE WHEN r.level = 'playable' AND r.linked = 1 THEN r.at END), 0) AS linked_playable_last
     FROM games g JOIN reports r ON r.game = g.id
     WHERE r.console NOT IN (SELECT console FROM bans)
     GROUP BY g.id ORDER BY g.title`
  ).all();
  const newest = await env.DB.prepare(
    `SELECT game, pc5, MAX(linked) AS linked FROM reports WHERE level = 'playable' AND console NOT IN (SELECT console FROM bans) GROUP BY game, pc5`
  ).all();
  const best = {}, bestLinked = {};
  for (const r of newest.results) {
    if (!best[r.game] || versionCompare(r.pc5, best[r.game]) > 0) best[r.game] = r.pc5;
    if (r.linked && (!bestLinked[r.game] || versionCompare(r.pc5, bestLinked[r.game]) > 0)) bestLinked[r.game] = r.pc5;
  }
  return json(
    { games: results.map((g) => ({ ...g, issue_open: !!g.issue_open, playable_on: best[g.id] || "", linked_playable_on: bestLinked[g.id] || "" })), at: nowS() },
    200,
    { "cache-control": "public, max-age=300", "access-control-allow-origin": "*" }
  );
}

// ---- admin -----------------------------------------------------------------------------------

async function sharedLog(env, id, key) {
  const row = await env.DB.prepare("SELECT log FROM reports WHERE id = ? AND log_key = ? AND log IS NOT NULL")
    .bind(int(id), key).first();
  if (!row) return new Response("This log isn't kept any more.\n", { status: 404, headers: { "content-type": "text/plain; charset=utf-8" } });
  return new Response(row.log, {
    headers: { "content-type": "text/plain; charset=utf-8", "content-disposition": `inline; filename="pc5-report-${int(id)}.log"`,
               "x-robots-tag": "noindex" },
  });
}

async function readLog(request, env, id) {
  if (!admin(request, env)) return json({ error: "not allowed" }, 403);
  const row = await env.DB.prepare("SELECT * FROM reports WHERE id = ?").bind(int(id)).first();
  return row ? json(row) : json({ error: "not found" }, 404);
}

// The GitHub App's installation on the repository, tried (ADMIN_TOKEN).
async function check(request, env) {
  if (!admin(request, env)) return json({ error: "not allowed" }, 403);
  try {
    const repo = await github(env, "GET", `/repos/${env.REPO}`);
    return json({ ok: true, repo: repo.full_name });
  } catch (error) {
    return json({ ok: false, error: String(error.message || error).slice(0, 300) }, 502);
  }
}

async function ban(request, env, body) {
  if (!admin(request, env)) return json({ error: "not allowed" }, 403);
  if (!isConsole(body.console)) return json({ error: "bad request" }, 400);
  await env.DB.prepare("INSERT OR REPLACE INTO bans (console, at) VALUES (?, ?)").bind(body.console, nowS()).run();
  return json({ ok: true });
}

// ---- GitHub account linking (the device flow) ------------------------------------------------

async function linkForget(env, body) {
  if (!isConsole(body.console)) return json({ error: "bad request" }, 400);
  await env.DB.batch([
    env.DB.prepare("DELETE FROM accounts WHERE console = ?").bind(body.console),
    env.DB.prepare("DELETE FROM links WHERE console = ?").bind(body.console),
    env.DB.prepare("DELETE FROM linked_accounts WHERE console = ?").bind(body.console),
  ]);
  return json({ ok: true });
}

// The account a PC5 Reports user token belongs to, as GitHub says (POST /applications/<client id>/token,
// basic auth with the App's client id and secret): its name, or "" when GitHub says the token isn't
// one of the App's (or it ran out). Throws when GitHub can't be asked or the secret isn't set. The
// token goes to GitHub only: never kept, never logged.
export async function githubTokenLogin(env, token, fetcher = fetch) {
  // Without the App's client secret, GitHub's /user names the token's account: only someone holding a
  // valid sign-in of that account can send it, which is what makes the link trustworthy.
  if (!env.GITHUB_CLIENT_ID || !env.GITHUB_CLIENT_SECRET) {
    const response = await fetcher("https://api.github.com/user", {
      headers: {
        authorization: `Bearer ${token}`,
        accept: "application/vnd.github+json",
        "user-agent": "pc5-results",
        "x-github-api-version": "2022-11-28",
      },
    });
    if (response.status === 401 || response.status === 403) return "";
    if (!response.ok) throw new Error(`GitHub: ${response.status}`);
    const user = await response.json();
    return user && typeof user.login === "string" ? user.login : "";
  }
  const response = await fetcher(`https://api.github.com/applications/${encodeURIComponent(env.GITHUB_CLIENT_ID)}/token`, {
    method: "POST",
    headers: {
      authorization: `Basic ${btoa(`${env.GITHUB_CLIENT_ID}:${env.GITHUB_CLIENT_SECRET}`)}`,
      accept: "application/vnd.github+json",
      "content-type": "application/json",
      "user-agent": "pc5-results",
      "x-github-api-version": "2022-11-28",
    },
    body: JSON.stringify({ access_token: token }),
  });
  if (response.status === 404 || response.status === 422) return "";   // not the App's token, or not one any more
  if (!response.ok) throw new Error(`GitHub: ${response.status}`);
  const answer = await response.json();
  const login = answer && answer.user && typeof answer.user.login === "string" ? answer.user.login : "";
  const app = answer && answer.app && answer.app.client_id;
  return login && (!app || app === env.GITHUB_CLIENT_ID) ? login : "";
}

export const isUserToken = (token) => typeof token === "string" && /^[A-Za-z0-9_]{20,255}$/.test(token);

// A console linked to a GitHub account in PC5: {console, token}. The token is checked with GitHub
// (githubTokenLogin), and only its account's name's SHA-256 (in lower case) is kept, for
// GET /v1/linked/<sha256>. A bare hash ({console, account}) is refused: anyone could send one.
export async function linkedSet(request, env, body, fetcher = fetch) {
  if (!body || !isConsole(body.console) || !isUserToken(body.token)) return json({ error: "bad request" }, 400);
  if (await env.DB.prepare("SELECT 1 FROM bans WHERE console = ?").bind(body.console).first()) return json({ ok: true }, 202);
  const now = nowS();
  const ip = await sha256Hex(`${env.IP_SALT || ""}:${request.headers.get("cf-connecting-ip") || ""}`);
  const others = await env.DB.prepare("SELECT COUNT(*) AS n FROM linked_accounts WHERE ip = ? AND at > ? AND console != ?")
    .bind(ip, now - 3600, body.console).first();
  if (others.n >= LINKED_PER_IP_HOUR) return json({ error: "too many" }, 429, { "retry-after": "3600" });
  let login;
  try {
    login = await githubTokenLogin(env, body.token, fetcher);
  } catch (error) {
    console.log("linked: GitHub couldn't check a token:", String((error && error.message) || error).slice(0, 100));
    return json({ error: "github" }, 503, { "retry-after": "3600" });
  }
  if (!login) return json({ error: "not linked" }, 401);
  await env.DB.prepare(
    `INSERT INTO linked_accounts (console, account, ip, at) VALUES (?, ?, ?, ?)
     ON CONFLICT(console) DO UPDATE SET account = excluded.account, ip = excluded.ip, at = excluded.at`
  ).bind(body.console, await sha256Hex(login.toLowerCase()), ip, now).run();
  return json({ ok: true });
}

async function linkedRead(env, account) {
  const row = await env.DB.prepare(
    "SELECT 1 FROM linked_accounts WHERE account = ? AND console NOT IN (SELECT console FROM bans) LIMIT 1"
  ).bind(account).first();
  return json({ linked: !!row }, 200, NO_CACHE);
}

// ---- the GitHub App --------------------------------------------------------------------------

let installation = { token: "", expires: 0 };

function base64url(bytes) {
  let s = "";
  for (const b of bytes) s += String.fromCharCode(b);
  return btoa(s).replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "");
}

function der(pem) {
  const b64 = pem.replace(/-----[^-]+-----/g, "").replace(/\s+/g, "");
  return Uint8Array.from(atob(b64), (c) => c.charCodeAt(0));
}

// GitHub gives the key as PKCS#1 ("BEGIN RSA PRIVATE KEY"); WebCrypto takes PKCS#8: wrapped here.
function pkcs8(pem) {
  const key = der(pem);
  if (!pem.includes("BEGIN RSA PRIVATE KEY")) return key;
  const length = (n) => (n < 128 ? [n] : n < 256 ? [0x81, n] : n < 65536 ? [0x82, n >> 8, n & 255] : [0x83, n >> 16, (n >> 8) & 255, n & 255]);
  const octet = [0x04, ...length(key.length), ...key];
  const algorithm = [0x30, 0x0d, 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x01, 0x05, 0x00];
  const inner = [0x02, 0x01, 0x00, ...algorithm, ...octet];
  return new Uint8Array([0x30, ...length(inner.length), ...inner]);
}

async function appJwt(env) {
  const now = nowS();
  const encode = (o) => base64url(new TextEncoder().encode(JSON.stringify(o)));
  const unsigned = `${encode({ alg: "RS256", typ: "JWT" })}.${encode({ iat: now - 60, exp: now + 540, iss: String(env.GITHUB_APP_ID) })}`;
  const key = await crypto.subtle.importKey("pkcs8", pkcs8(env.GITHUB_APP_KEY), { name: "RSASSA-PKCS1-v1_5", hash: "SHA-256" }, false, ["sign"]);
  const signature = new Uint8Array(await crypto.subtle.sign("RSASSA-PKCS1-v1_5", key, new TextEncoder().encode(unsigned)));
  return `${unsigned}.${base64url(signature)}`;
}

async function installationToken(env) {
  if (installation.token && installation.expires > Date.now() + 60000) return installation.token;
  const jwt = await appJwt(env);
  const headers = { authorization: `Bearer ${jwt}`, accept: "application/vnd.github+json", "user-agent": "pc5-results" };
  const found = await fetch(`https://api.github.com/repos/${env.REPO}/installation`, { headers }).then((r) => r.json());
  if (!found.id) throw new Error(`the App isn't installed on ${env.REPO}`);
  const made = await fetch(`https://api.github.com/app/installations/${found.id}/access_tokens`, { method: "POST", headers }).then((r) => r.json());
  if (!made.token) throw new Error("no installation token");
  installation = { token: made.token, expires: Date.parse(made.expires_at) };
  return made.token;
}

async function github(env, method, path, body) {
  const token = await installationToken(env);
  const response = await fetch(`https://api.github.com${path}`, {
    method,
    headers: {
      authorization: `Bearer ${token}`,
      accept: "application/vnd.github+json",
      "user-agent": "pc5-results",
      ...(body ? { "content-type": "application/json" } : {}),
    },
    body: body ? JSON.stringify(body) : undefined,
  });
  if (!response.ok) throw new Error(`GitHub ${method} ${path}: ${response.status} ${(await response.text()).slice(0, 200)}`);
  return response.status === 204 ? {} : response.json();
}
