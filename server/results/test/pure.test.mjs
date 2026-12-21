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
