// The results server's pure parts (node --test test/): no database, no GitHub.
import test from "node:test";
import assert from "node:assert/strict";
import { reportOf, buildKey, gameKey, versionCompare } from "../src/index.js";

test("a player's report: a known kind, short words, no control characters", () => {
  assert.deepEqual(reportOf({ report: { kind: "sound", text: "  no music\u0007 " } }), { kind: "sound", text: "no music" });
  assert.deepEqual(reportOf({ report: { kind: "nonsense" } }), { kind: "other", text: "" });
  assert.deepEqual(reportOf({}), { kind: "other", text: "" });
  assert.equal(reportOf({ report: { kind: "crash", text: "x".repeat(900) } }).text.length, 500);
});

test("a build is the program's hash and size, not the folder's", () => {
  assert.equal(buildKey("abc:123:999:7"), "abc:123");
  assert.equal(buildKey("abc:123"), "abc:123");
  assert.equal(buildKey(""), "");
});

test("game keys and versions", () => {
  assert.equal(gameKey({ steam_appid: 44340 }), "steam-44340");
  assert.equal(gameKey({ exe: "dirt3_game.exe", product: "DiRT 3" }), "exe-dirt3-game-dirt-3");
  assert.equal(versionCompare("2.6.3-test12", "2.6.3-test13"), -1);
  assert.equal(versionCompare("2.6.3", "2.6.3-test13"), 1);
});

test("a wanted entry's logging: light WINEDEBUG channels only", async () => {
  const { debugValid } = await import("../src/index.js");
  assert.ok(debugValid(""));
  assert.ok(debugValid("+seh,+tid,+timestamp,+loaddll"));
  assert.ok(debugValid("err+all,fixme-all,+d3d11,+dxgi"));
  for (const bad of ["+relay", "+all", "trace+all", "+snoop", "+heap", "+file", "+reg", "+server", "-all,+relay",
                     "+seh;rm -rf", "+SEH", "+seh,,+tid", "warn-all", "x".repeat(300)])
    assert.ok(!debugValid(bad), bad);
});

test("this server never opens, comments on or changes an issue, and keeps no GitHub account", async () => {
  const { readFile } = await import("node:fs/promises");
  const source = await readFile(new URL("../src/index.js", import.meta.url), "utf8");
  assert.doesNotMatch(source, /github\(env, "(POST|PATCH|PUT|DELETE)"/);
  assert.doesNotMatch(source, /INSERT[^"`]*INTO accounts/);
  assert.doesNotMatch(source, /oauth\/access_token|login\/device/);
});

test("the counts' badges: thousands separated, text escaped", async () => {
  const { badge, formatNumber } = await import("../src/index.js");
  assert.equal(formatNumber(0), "0");
  assert.equal(formatNumber(999), "999");
  assert.equal(formatNumber(1234), "1,234");
  assert.equal(formatNumber(12345678), "12,345,678");
  assert.equal(formatNumber("x"), "0");
  const svg = badge("online now", "1,234");
  assert.match(svg, /^<svg [^>]*width="\d+" height="20"/);
  assert.match(svg, />online now</);
  assert.match(svg, />1,234</);
  assert.doesNotMatch(badge("a<b", "1"), /a<b/);
});

test("a linked account is its name's SHA-256 in hex, nothing else", async () => {
  const { isAccountHash } = await import("../src/index.js");
  assert.ok(isAccountHash("3f933810bd3fee96fc529897306d9007545645440f183e33730d8bf18b92e1f7"));
  assert.ok(!isAccountHash("octo-cat"));
  assert.ok(!isAccountHash("3F933810BD3FEE96FC529897306D9007545645440F183E33730D8BF18B92E1F7"));
  assert.ok(!isAccountHash("3f933810bd3fee96fc529897306d9007545645440f183e33730d8bf18b92e1f"));
  assert.ok(!isAccountHash(undefined));
});

// A fake D1: what was bound to each statement is kept, so a test can see what would be stored.
function fakeDb() {
  const bound = [];
  const statement = (sql) => ({
    bind: (...args) => {
      bound.push({ sql, args });
      return {
        first: async () => (/FROM bans/.test(sql) ? null : { n: 0 }),
        run: async () => ({ meta: { changes: 1 } }),
      };
    },
  });
  return { bound, prepare: statement };
}

const CONSOLE = "0123456789abcdef0123456789abcdef";
const TOKEN = "ghu_" + "a1B2".repeat(9);
const request = () => new Request("https://x/v1/linked", { method: "POST", headers: { "cf-connecting-ip": "1.2.3.4" } });

test("POST /v1/linked: a bare hash isn't taken", async () => {
  const { linkedSet } = await import("../src/index.js");
  const DB = fakeDb();
  const env = { DB, GITHUB_CLIENT_ID: "Iv23li", GITHUB_CLIENT_SECRET: "s" };
  const never = async () => { throw new Error("GitHub asked for a bare hash"); };
  const hash = "3f933810bd3fee96fc529897306d9007545645440f183e33730d8bf18b92e1f7";
  for (const body of [{ console: CONSOLE, account: hash }, { console: CONSOLE }, { console: CONSOLE, token: "x" }, { token: TOKEN }])
    assert.equal((await linkedSet(request(), env, body, never)).status, 400, JSON.stringify(body));
  assert.ok(!DB.bound.some((b) => /INSERT INTO linked_accounts/.test(b.sql)));
});

test("POST /v1/linked: the token is checked with GitHub, and only the account's name's hash is kept", async () => {
  const { linkedSet } = await import("../src/index.js");
  const DB = fakeDb();
  const env = { DB, GITHUB_CLIENT_ID: "Iv23li", GITHUB_CLIENT_SECRET: "secret" };
  const asked = [];
  const github = async (url, init) => {
    asked.push({ url, init });
    return new Response(JSON.stringify({ user: { login: "Octo-Cat" }, app: { client_id: "Iv23li" } }), { status: 200 });
  };
  const response = await linkedSet(request(), env, { console: CONSOLE, token: TOKEN }, github);
  assert.equal(response.status, 200);
  assert.equal(asked.length, 1);
  assert.equal(asked[0].url, "https://api.github.com/applications/Iv23li/token");
  assert.equal(asked[0].init.method, "POST");
  assert.equal(asked[0].init.headers.authorization, `Basic ${btoa("Iv23li:secret")}`);
  assert.deepEqual(JSON.parse(asked[0].init.body), { access_token: TOKEN });
  const insert = DB.bound.find((b) => /INSERT INTO linked_accounts/.test(b.sql));
  assert.deepEqual(insert.args.slice(0, 2), [CONSOLE, "3f933810bd3fee96fc529897306d9007545645440f183e33730d8bf18b92e1f7"]);
  assert.ok(!JSON.stringify(DB.bound).includes(TOKEN), "the token is never stored");
  assert.ok(!JSON.stringify(DB.bound).toLowerCase().includes("octo-cat"), "nor the name");
});

test("POST /v1/linked: a token GitHub doesn't know, another App's, or GitHub down: nothing kept", async () => {
  const { linkedSet } = await import("../src/index.js");
  const cases = [
    [async () => new Response("{}", { status: 404 }), 401],
    [async () => new Response("{}", { status: 422 }), 401],
    [async () => new Response(JSON.stringify({ user: { login: "x" }, app: { client_id: "other" } }), { status: 200 }), 401],
    [async () => new Response("{}", { status: 500 }), 503],
    [async () => { throw new TypeError("network"); }, 503],
  ];
  for (const [github, status] of cases) {
    const DB = fakeDb();
    const response = await linkedSet(request(), { DB, GITHUB_CLIENT_ID: "Iv23li", GITHUB_CLIENT_SECRET: "s" },
      { console: CONSOLE, token: TOKEN }, github);
    assert.equal(response.status, status);
    assert.ok(!DB.bound.some((b) => /INSERT INTO linked_accounts/.test(b.sql)));
  }
  const DB = fakeDb();   // no secret set: nothing is checked, nothing kept
  assert.equal((await linkedSet(request(), { DB, GITHUB_CLIENT_ID: "Iv23li" }, { console: CONSOLE, token: TOKEN },
    async () => { throw new Error("asked"); })).status, 503);
});
