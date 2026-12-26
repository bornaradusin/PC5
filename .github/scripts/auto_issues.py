#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""PC5's automatic issues: GitHub issues kept real and up to date from the game results consoles
send to PC5's results server (server/results). No issue is opened without a player's linked GitHub
account behind it: anonymous results count, but only a linked player's console opens an issue, as
that player.

Each hour (.github/workflows/auto-issues.yml), with the repository variable AUTO_ISSUES:
  off  nothing is done, and the results server opens no issue either;
  dry  everything is worked out and only the summary issue ("PC5 automatic reports") says what
       would be done; the results server goes on with its first way (index.js's follow());
  on   it is done, and the results server leaves GitHub to this script and to the consoles.

- A crash's signature, from the session's log: what went wrong (a page fault, an exception, a
  signal, an error code, a cause PC5 found) and the module it happened in, without addresses.
  A failure without a crash is "closed early" or "showed nothing".
- A failure is confirmed for one game, build (the program's first 4 MiB and size) and signature
  when FAIL_CONSOLES consoles or more fail with it now (their last session of that build did), on
  the newest PC5 among those failures, and no console played that build on that PC5 or newer; or
  one console failed with it IN_A_ROW sessions running (sessions that ended without a word, the PS
  button or the console turned off, neither count nor break the run). A session run again with
  more logging ("detailed") never counts.
- A confirmed failure goes to the results server (/v1/admin/confirmed) with the consoles it is
  confirmed on, and an issue's title and text: a linked console among them that asks
  (/v1/status) opens that issue as its player, or joins the game's open issue (one comment), and
  says so (/v1/opened). Nobody linked: nothing is opened, and the summary doesn't list it (only the
  Action's log says it waits). A game PC5 doesn't support (its guide in .github/game-guides closes
  its issues as not planned) is never confirmed.
- A player's Report (PC5, a linked account) is an issue of its own, made as the player, with
  the PC5_REPORT mark; it is the game's issue for what follows.
- One issue a game and signature (its key in a hidden mark); two for one key or game made at once
  by two consoles: the newer is closed as a duplicate of the older. Counts (consoles, sessions,
  builds, PC5 versions) are kept in the issue's text.
- A full log is asked for (the wanted list), only for a game that has an issue already, with the
  Wine logging its signature calls for (debug_channels): one console runs it once more and sends
  the whole log, which goes on the issue. It never opens an issue nor counts toward one.
- "fix ready" on the issue and a failure with its signature from a newer PC5 since (one that wasn't
  played first): its log goes on the issue as a comment and "fix ready" comes off (one a day, the
  same log once).
- An automatic issue closes as fixed once a console played a build it failed with on a PC5 newer
  than its failures; a failure on a newer PC5 than those opens it again. (A "fix ready" issue a
  console plays the game of after the label is closed by compatibility_list.py.)
- Only a console linked to its player's GitHub account (a report's "linked") closes, reopens or
  takes "fix ready" off an issue; any console's failures count toward confirming one.
- A new automatic issue whose game a linked console played, on the same build, on an earlier PC5
  than the one it fails on since: the REGRESSION label and one line ("Worked on 2.7.0, failing
  since 2.7.1.").
- "fix ready" on a player's issue: its reporter is asked once to test the newest published PC5,
  once one newer than the PC5 it was reported on is out (TEST_FIX); their own linked console (the results server's account hash for it) playing the game
  on that PC5 or newer afterwards closes it as fixed (compatibility_list.close_fixed).
- The summary lists where crashes happen most across games (a module in several games' crash
  signatures, from linked consoles, the last SUMMARY_DAYS): the top PLACES.
- Everything that goes on GitHub is cleaned first: public addresses, Steam ids, e-mail and MAC
  addresses and account names out; never a console's id.

Run with GITHUB_TOKEN, GITHUB_REPOSITORY, PC5_RESULTS_ADMIN (the server's ADMIN_TOKEN) and AUTO_ISSUES.
"""
import hashlib
import ipaddress
import json
import os
import re
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
from datetime import datetime, timezone
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import compatibility_list as listing   # noqa: E402  the same names and reading of an issue's game
import game_guides                      # noqa: E402  the games PC5 doesn't support (a guide closing as not planned)
import issue_triage as triage           # noqa: E402  a duplicate's details on the issue it duplicates

SERVER = os.environ.get("PC5_RESULTS_SERVER", "https://pc5-results.pc5-results.workers.dev")
FAIL_CONSOLES = 2          # consoles failing now with one build and signature: an issue
IN_A_ROW = 3               # or one console's sessions running, all failing with it
FIX_LOG_EVERY = 86400      # a "fix ready" issue gets a new log at most this often
LOG_LINES, LOG_CHARS = 300, 20000          # a log's end on an issue
FULL_HEAD, FULL_TAIL, FULL_CHARS = 150, 600, 60000   # a full log on an issue: its start and end
LABEL = "automatic"
LABEL_ABOUT = "From PC5 by a linked player, kept up to date by the consoles' automatic results"   # 100 at most
SUMMARY_TITLE = "PC5 automatic reports"
MARK = re.compile(r"<!-- pc5-auto: (\{.*?\}) -->")
JOINED = "<!-- pc5-auto-joined: {} -->"
FIX_LOG = re.compile(r"<!-- pc5-auto-fix-log: (\S+) (\d+) -->")
COUNTS_START, COUNTS_END = "<!-- pc5-auto-counts -->", "<!-- /pc5-auto-counts -->"
FULL_LOG_MARK = "<!-- pc5-auto-full-log: {} -->"
SUMMARY_MARK = "<!-- pc5-auto-summary -->"
BAD = ("crashed", "failed")
OLD_WORKER = re.compile(r"<!-- pc5-results: (\S+) -->")
# An issue PC5's Report made as the player (2.6.3-test13 on):
#   <!-- pc5-report: {"game":"<the server's game key, from /v1/issue-for>","kind":"crash|sound|picture|controls|performance|other",
#                     "build":"<exe head sha256>:<exe size>","pc5":"<version>"} -->
PC5_REPORT = re.compile(r"<!-- pc5-report: (\{.*?\}) -->")
REPORT_LABEL = "reported in PC5"
REPORT_ABOUT = "Reported from PC5 by a player with a linked GitHub account"   # 100 at most
REGRESSION = "regression"
REGRESSION_ABOUT = "Worked on an earlier PC5 version and fails on a newer one"   # 100 at most
TEST_FIX = re.compile(r"<!-- pc5-test-fix: (\S+) -->")   # the reporter asked to test the fix in that PC5
SUMMARY_DAYS = 14          # the summary's history, and the crashes its crash places count
PLACES = 5                 # crash places the summary lists at most
# The light Wine logging a wanted entry may ask for: server/results/src/index.js's DEBUG_CHANNELS
# (the server refuses anything else; PC5 checks it again).
DEBUG_BASE = "+seh,+tid,+timestamp,+loaddll,err+all,fixme-all"
DEBUG_MORE = {"graphics": "+d3d,+d3d9,+d3d11,+d3d12,+dxgi,+vulkan", "input": "+xinput,+dinput,+hid",
              "sound": "+dsound,+mmdevapi,+xaudio2,+xact3,+winmm", "modules": "+module,+process", "steam": "+steam"}


# ---- crash signatures --------------------------------------------------------------------------

NTSTATUS = {
    "c0000005": "an access violation", "c0000409": "a stack buffer overrun", "c0000374": "heap corruption",
    "c00000fd": "a stack overflow", "c0000094": "an integer divide by zero", "c000001d": "an illegal instruction",
    "80000003": "a breakpoint", "c0000135": "a missing DLL", "c0000142": "a DLL that failed to start",
    "c000007b": "a DLL of the wrong kind", "c0000096": "a privileged instruction", "c0000417": "an invalid parameter",
    "c0000017": "no memory", "e06d7363": "a C++ exception", "c0000420": "an assertion",
}
SIGNALS = {"0x4": "SIGILL", "0x6": "SIGABRT", "0x7": "SIGBUS", "0x8": "SIGFPE", "0xb": "SIGSEGV",
           "4": "SIGILL", "6": "SIGABRT", "7": "SIGBUS", "8": "SIGFPE", "11": "SIGSEGV"}
CAUSES = (   # PC5's cause (pc5_log_cause_text): its kind, and what it names
    (re.compile(r"^anti-cheat: it runs (\S+)", re.I), "anti-cheat"),
    (re.compile(r"^needs store app: it needs (.+?) running", re.I), "store-app"),
    (re.compile(r"it needs (\S+), which isn't there", re.I), "missing-dll"),
    (re.compile(r"^(\S+) beside it is of the other kind", re.I), "wrong-dll"),
    (re.compile(r"^out of memory", re.I), "out-of-memory"),
    (re.compile(r"^no SUD", re.I), "no-sud"),
    (re.compile(r"^Steam library crashed: (\S+)", re.I), "steam-library"),
    (re.compile(r"^direct system calls:", re.I), "direct-calls"),
    (re.compile(r"^Godot's OpenGL crashed", re.I), "godot-opengl"),
    (re.compile(r"^Godot's Direct3D 12 didn't start", re.I), "godot-d3d12"),
)
PAGE_FAULT = re.compile(r"Unhandled page fault on (read|write|execute) access to (?:0x)?([0-9A-Fa-f]+) at address (?:0x)?([0-9A-Fa-f]+)")
EXCEPTION = re.compile(r"Unhandled exception (0x[0-9A-Fa-f]{8}) in thread \S+ at address (?:0x)?([0-9A-Fa-f]+)")
WINEDBG = re.compile(r"Unhandled exception: (?:page fault on (read|write|execute) access to (?:0x)?([0-9A-Fa-f]+)|(.+?)) in \d\d-bit code \((?:0x)?([0-9A-Fa-f]+)\)")
FRAME = re.compile(r"=>\s*0\s+0x[0-9A-Fa-f]+\s+in\s+([A-Za-z0-9_.\-]+)\s+\(")
MODULE = re.compile(r"\b(?:PE|ELF)\s+([0-9A-Fa-f]+)-\s*([0-9A-Fa-f]+)\s+\S+\s+(\S+)\s*$", re.M)
LOADED = re.compile(r'Loaded L"([^"]*)" at ([0-9A-Fa-f]{6,})')   # Wine's +loaddll: a module and where it went
SIGNAL = re.compile(r"PW_WINE64 fault signal=(0x[0-9a-f]+|\d+)(?:\s+addr=(0x[0-9a-f]+))?", re.I)


def module_name(name: str) -> str:
    """A module as winedbg names it ("game", "kernelbase", "ntdll<elf>"), lowercase, without the kind."""
    return re.sub(r"<[^>]*>", "", name).strip().lower()


def fault_module(log: str, address: str) -> str:
    """The module a crash happened in: the backtrace's first frame, or the module whose range in
    winedbg's list holds the address. "" when the log doesn't say."""
    found = FRAME.findall(log)
    if found:
        return module_name(found[-1])
    try:
        at = int(address, 16)
    except (TypeError, ValueError):
        return ""
    for start, end, name in MODULE.findall(log):
        if int(start, 16) <= at < int(end, 16):
            return module_name(name)
    # Wine's loaddll lines (PC5's logs have them): the module loaded nearest below the address.
    best = None
    for path, base in LOADED.findall(log):
        base = int(base, 16)
        if base <= at and at - base < 1 << 28 and (best is None or base > best[0]):
            best = (base, re.split(r"[\\/]+", path)[-1])
    return module_name(best[1]) if best else ""


def signature(row: dict, log: str = "") -> str:
    """A failure's signature: "kind:detail@module" with no addresses ("page-fault:read-null@game.exe",
    "exception:c0000094@foo.dll", "signal:SIGSEGV", "exit:c0000005", "cause:missing-dll:d3dx9_43.dll",
    "failed:no-picture", "failed:early"). A player's own report of a session that didn't fail:
    "report:<kind>"."""
    if row.get("ending") not in BAD:
        return f"report:{row.get('report_kind') or 'other'}" if row.get("reported") else ""
    cause = row.get("cause") or ""
    for pattern, kind in CAUSES:
        found = pattern.search(cause)
        if found:
            what = found.group(1).strip().lower() if found.groups() else ""
            return f"cause:{kind}" + (f":{what}" if what else "")
    text = log or ""
    lines = [line for line in (text + "\n" + (row.get("detail") or "")).splitlines() if "Unhandled" in line]
    for line in reversed(lines):
        found = PAGE_FAULT.search(line)
        if found:
            access, target, address = found.groups()
            null = "-null" if int(target, 16) < 0x10000 else ""
            module = fault_module(text, address)
            return f"page-fault:{access.lower()}{null}" + (f"@{module}" if module else "")
        found = EXCEPTION.search(line)
        if found:
            code, address = found.groups()
            module = fault_module(text, address)
            return f"exception:{code[2:].lower()}" + (f"@{module}" if module else "")
        found = WINEDBG.search(line)
        if found:
            access, target, what, address = found.groups()
            module = fault_module(text, address)
            if access:
                null = "-null" if int(target, 16) < 0x10000 else ""
                return f"page-fault:{access.lower()}{null}" + (f"@{module}" if module else "")
            what = re.sub(r"0x[0-9A-Fa-f]+", "", what).strip().lower()
            what = re.sub(r"[^a-z0-9]+", "-", what).strip("-")[:40] or "unknown"
            return f"exception:{what}" + (f"@{module}" if module else "")
    found = None
    for found in SIGNAL.finditer(text + "\n" + (row.get("detail") or "")):
        pass
    if found:
        sig = SIGNALS.get(found.group(1).lower(), f"signal-{found.group(1).lower()}")
        null = "-null" if found.group(2) and int(found.group(2), 16) < 0x10000 else ""
        return f"signal:{sig}{null}"
    code = (row.get("exit_code") or "").lower().removeprefix("0x")
    if code and code != "00000000":
        return f"exit:{code}"
    if row.get("ending") == "failed":
        return "failed:no-picture" if row.get("level") == "none" else "failed:early"
    return "crashed:unknown"


def debug_channels(sig: str) -> str:
    """The Wine logging to run a game once more with for a signature: where it failed, and the part
    of Wine it failed in (graphics, input, sound, loading)."""
    more = []
    low = sig.lower()
    if re.search(r"d3d|dxgi|vulkan|opengl|wined3d|nvapi|amd_ags|dxvk|vkd3d", low) or low in ("failed:no-picture", "report:picture"):
        more.append("graphics")
    if re.search(r"xinput|dinput|hid|sdl", low) or low == "report:controls":
        more.append("input")
    if re.search(r"xaudio|dsound|mmdevapi|fmod|wwise|xact|winmm", low) or low == "report:sound":
        more.append("sound")
    if low.startswith(("cause:missing-dll", "cause:wrong-dll", "exit:c0000135", "exit:c0000142", "exit:c000007b", "failed:")):
        more.append("modules")
    if "steam" in low:
        more.append("steam")
    return ",".join([DEBUG_BASE] + [DEBUG_MORE[m] for m in more])


def signature_words(sig: str) -> str:
    """A signature as an issue's title says it."""
    kind, _, rest = sig.partition(":")
    detail, _, module = rest.partition("@")
    where = f" in {module}" if module else ""
    if kind == "page-fault":
        access, _, null = detail.partition("-")
        verb = {"read": "reading", "write": "writing", "execute": "running code at"}.get(access, access)
        return f"crashes {verb} {'a null pointer' if null else 'bad memory'}{where}"
    if kind == "exception":
        return f"crashes with {NTSTATUS.get(detail, 'exception ' + detail.replace('-', ' '))}{where}"
    if kind == "signal":
        sig_name, _, null = detail.partition("-")
        return f"stopped by the console ({sig_name}{', null pointer' if null else ''})"
    if kind == "exit":
        return f"ends with {NTSTATUS.get(detail, 'error 0x' + detail)}"
    if kind == "cause":
        cause, _, what = detail.partition(":")
        return {"anti-cheat": f"runs anti-cheat ({what})", "store-app": f"needs its store's app ({what})",
                "missing-dll": f"needs {what}, which isn't there", "wrong-dll": f"{what} is of the other kind",
                "out-of-memory": "runs out of memory", "no-sud": "needs kstuff with SUD",
                "steam-library": f"its Steam library ({what}) crashes",
                "direct-calls": "makes system calls directly (needs Direct system calls and kstuff with SUD)",
                "godot-opengl": "crashes in Godot's OpenGL (PC5 starts it with Direct3D 12 from then on)",
                "godot-d3d12": "crashes in Godot's OpenGL and doesn't start with Direct3D 12 either"}.get(cause, cause)
    if kind == "failed":
        return "closes before showing anything" if detail == "no-picture" else "closes within a minute"
    if kind == "report":
        return {"crash": "crashes (a player's report)", "sound": "sound problem (a player's report)",
                "picture": "picture problem (a player's report)", "controls": "controls problem (a player's report)",
                "performance": "runs slowly (a player's report)"}.get(detail, "a player's report")
    return "crashes"


# ---- what goes on GitHub -----------------------------------------------------------------------

IPV4 = re.compile(r"(?<![\d.])(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3})(?![\d.])")
IPV6 = re.compile(r"(?<![0-9A-Fa-f:.])[0-9A-Fa-f]{0,4}(?::[0-9A-Fa-f]{0,4}){2,7}(?:%\w+)?(?![0-9A-Fa-f:])")   # checked by ipaddress
STEAM_ID = re.compile(r"7656119\d{10}")
EMAIL = re.compile(r"[A-Za-z0-9._%+\-]+@[A-Za-z0-9.\-]+\.[A-Za-z]{2,}")
ACCOUNT = re.compile(r"(?i)((?:account_?name|persona_?name|user_?name|nick_?name|steam_?user|login_?name)\"?\s*[=:]\s*\"?)([^\s\"]+)")
MAC = re.compile(r"(?<![0-9A-Fa-f:-])(?:[0-9A-Fa-f]{2}[:-]){5}[0-9A-Fa-f]{2}(?![0-9A-Fa-f:-])")
WIN_USER = re.compile(r"(?i)(\\users\\)(?!(?:steamuser|public|default|all users)\\)[^\\\s\"']+")


def scrub(text: str, consoles=()) -> str:
    """A log's text as it may go on a public issue (the console took paths and local addresses out)."""
    def ipv4(m):
        try:
            address = ipaddress.ip_address(".".join(m.groups()))
        except ValueError:
            return m.group(0)
        if address.is_private or address.is_loopback or address.is_unspecified or address.is_link_local:
            return m.group(0)
        return "<address>"

    def ipv6(m):
        try:
            address = ipaddress.ip_address(m.group(0).split("%")[0])
        except ValueError:
            return m.group(0)
        if address.is_loopback or address.is_unspecified or address.is_link_local or address.is_private:
            return m.group(0)
        return "<address>"

    text = IPV4.sub(ipv4, text)
    text = MAC.sub("<mac>", text)
    text = IPV6.sub(ipv6, text)
    text = STEAM_ID.sub("<steam id>", text)
    text = EMAIL.sub("<e-mail>", text)
    text = ACCOUNT.sub(lambda m: m.group(1) + "<name>", text)
    text = WIN_USER.sub(lambda m: m.group(1) + "<user>", text)
    for console in consoles:
        if console:
            text = text.replace(console, "<console>")
    return text


def log_end(log: str, lines: int = LOG_LINES, chars: int = LOG_CHARS) -> str:
    end = "\n".join(log.splitlines()[-lines:])
    if len(end) > chars:
        end = end[-chars:]
        end = end[end.find("\n") + 1:]
    return end.replace("```", "'''")


def full_log_text(log: str) -> str:
    """A full log for a comment: whole when it fits, else its first and last lines."""
    log = log.replace("```", "'''")
    if len(log) <= FULL_CHARS:
        return log
    lines = log.splitlines()
    head, tail = lines[:FULL_HEAD], lines[-FULL_TAIL:]
    while tail and len("\n".join(head + tail)) > FULL_CHARS - 200:
        tail = tail[1:]
    skipped = len(lines) - len(head) - len(tail)
    return "\n".join(head + [f"[... {skipped} lines left out ...]"] + tail)


# ---- deciding ----------------------------------------------------------------------------------

def version_key(version: str):
    found = re.match(r"v?(\d+)\.(\d+)\.(\d+)(?:-test(\d+))?", version or "")
    if not found:
        return (-1, 0, 0, 0)
    a, b, c, t = found.groups()
    return (int(a), int(b), int(c), int(t) if t is not None else 10 ** 6)


def build_of(row: dict) -> str:
    return ":".join(str(row.get("build") or "").split(":")[:2])


def sessions(rows: list) -> dict:
    """Each console's sessions of a game and build, oldest first, without those that ended without a
    word ("unknown")."""
    found = {}
    for row in sorted(rows, key=lambda r: (int(r.get("started") or 0), int(r.get("id") or 0))):
        if row.get("ending") != "unknown":
            found.setdefault((row["console"], row["game"], build_of(row)), []).append(row)
    return found


def confirmed(rows: list) -> dict:
    """The confirmed failures, by (game, signature): {"why", "rows", "builds", "newest", "last",
    "consoles"} (consoles: the ones it is confirmed on, which may open its issue). rows: every
    report (with its signature), any game; detailed sessions are left out here."""
    rows = [r for r in rows if not r.get("detailed")]   # run again with more logging: never counted
    runs = sessions(rows)
    played = {}   # (game, build) -> the newest PC5 a console played it on
    for row in rows:
        if row.get("level") == "playable":
            key = (row["game"], build_of(row))
            if version_key(row.get("pc5")) > version_key(played.get(key, "")):
                played[key] = row.get("pc5") or ""
    groups = {}
    for row in rows:
        if row.get("signature") and row.get("ending") in BAD:
            groups.setdefault((row["game"], row["signature"]), []).append(row)
    out = {}
    for (game, sig), failures in groups.items():
        reasons, builds, involved = [], {}, set()
        for row in failures:
            builds.setdefault(build_of(row), []).append(row)
        for build, fails in builds.items():
            newest = max((r.get("pc5") or "" for r in fails), key=version_key)
            if (game, build) in played and version_key(played[(game, build)]) >= version_key(newest):
                continue   # a console played this build on that PC5 or newer: that console's setup, not the game
            now_failing = set()
            for (console, g, b), runs_ in runs.items():
                if g == game and b == build and runs_ and runs_[-1].get("signature") == sig \
                        and runs_[-1].get("ending") in BAD and version_key(runs_[-1].get("pc5")) >= version_key(newest):
                    now_failing.add(console)
            if len(now_failing) >= FAIL_CONSOLES:
                reasons.append(f"{len(now_failing)} consoles fail with it on PC5 {newest}")
                involved |= now_failing
            for (console, g, b), runs_ in runs.items():
                last = runs_[-IN_A_ROW:]
                if g == game and b == build and len(last) == IN_A_ROW and all(
                        r.get("ending") in BAD and r.get("signature") == sig for r in last):
                    reasons.append(f"a console failed with it {IN_A_ROW} sessions running")
                    involved.add(console)
        if reasons:
            out[(game, sig)] = {"why": sorted(set(reasons)), "rows": failures, "builds": sorted(builds),
                                "newest": max((r.get("pc5") or "" for r in failures), key=version_key),
                                "last": max(int(r.get("at") or 0) for r in failures), "consoles": sorted(involved)}
    return out


def fixed_now(state: dict, rows: list) -> bool:
    """An automatic issue's game played, on a build it failed with, on a PC5 newer than its failures."""
    builds, newest = set(state.get("builds") or []), state.get("newest") or ""
    if str(state.get("sig", "")).startswith(("report:", "cause:")):
        return False   # a player's report of a game that runs, or a cause no newer PC5 changes: by hand
    return any(r.get("linked") and r.get("level") == "playable" and r["game"] == state.get("game") and build_of(r) in builds
               and version_key(r.get("pc5")) > version_key(newest) for r in rows)


def fails_again(state: dict, rows: list, closed_at: int) -> list:
    """Failures with an automatic issue's signature since it was closed, on a PC5 newer than its failures."""
    return [r for r in rows if r.get("linked") and r["game"] == state.get("game") and r.get("signature") == state.get("sig")
            and r.get("ending") in BAD and int(r.get("at") or 0) > closed_at
            and version_key(r.get("pc5")) > version_key(state.get("newest") or "")]


def fix_failures(game: str, sigs: set, rows: list, labelled_at: int) -> list:
    """Failures of a game with one of sigs (the issue's own crashes: none known, none counted) since
    "fix ready" went on, from a PC5 newer than any console ran before the label (the fix comes in a PC5
    after it), not run again with more logging: the fix didn't fix them. Another crash of the game is
    another problem, not this fix failing."""
    if not sigs:
        return []
    newest = max((r.get("pc5") or "" for r in rows if int(r.get("at") or 0) <= labelled_at), key=version_key, default="")
    return [r for r in rows if r.get("linked") and r["game"] == game and r.get("ending") in BAD and int(r.get("at") or 0) > labelled_at
            and r.get("level") != "playable"   # it was played before it crashed: that session ran
            and r.get("signature") in sigs and not r.get("detailed")
            and (not newest or version_key(r.get("pc5")) > version_key(newest))]


def fix_log_due(comments: list, digest: str, now: int) -> bool:
    """A failure's log may go on a "fix ready" issue: not the same log again, nor a second one within a day."""
    for body in comments:
        for found_digest, at in FIX_LOG.findall(body or ""):
            if found_digest == digest or now - int(at) < FIX_LOG_EVERY:
                return False
    return True


def regression(game: str, sig: str, builds, rows: list):
    """(worked, since) when a linked console played the game, on one of builds, on an earlier PC5 than
    the one failing with sig since (the oldest failing PC5 after the newest one it played on), and
    nothing played it on that PC5 or newer; None otherwise."""
    builds = set(builds)
    fails = [r for r in rows if r["game"] == game and r.get("signature") == sig and r.get("ending") in BAD
             and build_of(r) in builds and version_key(r.get("pc5")) >= (0,)]
    if not fails:
        return None
    newest_fail = max((r.get("pc5") or "" for r in fails), key=version_key)
    played = [r.get("pc5") or "" for r in rows if r.get("linked") and r["game"] == game and r.get("level") == "playable"
              and build_of(r) in builds and (0,) <= version_key(r.get("pc5")) < version_key(newest_fail)]
    if not played:
        return None
    worked = max(played, key=version_key)
    since = min((r.get("pc5") or "" for r in fails if version_key(r.get("pc5")) > version_key(worked)), key=version_key)
    if any(r["game"] == game and r.get("level") == "playable" and build_of(r) in builds
           and version_key(r.get("pc5")) >= version_key(since) for r in rows):
        return None
    return worked, since


def crash_places(rows: list, now: int, days: int = SUMMARY_DAYS, top: int = PLACES) -> list:
    """Where crashes happen most across games: [(module, games)], a module in the crash signatures of
    two games or more, from linked consoles, the last days (not run again with more logging, not a
    game PC5 doesn't support, not a game's own program), most games first, top at most."""
    games, skip = {}, {}
    for row in rows:
        if not row.get("linked") or row.get("detailed") or row.get("ending") not in BAD or int(row.get("at") or 0) < now - days * 86400:
            continue
        module = (row.get("signature") or "").partition("@")[2]
        if not module or module == "game" or module.endswith(".exe"):
            continue
        if row["game"] not in skip:
            skip[row["game"]] = row_unsupported(row)
        if not skip[row["game"]]:
            games.setdefault(module, set()).add(row["game"])
    return sorted(((m, len(g)) for m, g in games.items() if len(g) >= 2), key=lambda item: (-item[1], item[0]))[:top]


def issue_server_games(issue: dict, rows: list, named: dict) -> set:
    """The results server's keys of the games an issue is about: its marks', or its games' names'."""
    keys = triage.issue_keys(issue, named)
    games = {key[1] for key in keys if isinstance(key, tuple)}
    names = {key for key in keys if not isinstance(key, tuple)}
    if names:
        games |= {r["game"] for r in rows if listing.game_key(game_name(r)) in names}
    return games


def test_fix_comment(version: str) -> str:
    return (f"A fix for this is in PC5 {version}. Please update, try the game again and let us know how it goes. "
            f"If your linked console shows the game running on {version} or newer, this closes automatically."
            f"\n\n<!-- pc5-test-fix: {version} -->")


def reported_on(issue: dict) -> str:
    """The PC5 an issue was reported on: its marks' (the newest failing PC5, or Report's), else its
    "PC5 version" field; "" when it doesn't say."""
    body = issue.get("body") or ""
    for mark, key in ((MARK, "newest"), (PC5_REPORT, "pc5")):
        found = mark.search(body)
        if found:
            try:
                version = json.loads(found.group(1)).get(key) or ""
            except ValueError:
                version = ""
            if version_key(version) >= (0,):
                return version
    found = re.match(r"\s*(?:PC5\s*)?v?(\d+\.\d+\.\d+(?:-test\d+)?)", listing.answers(body).get("PC5 version", ""), re.I)
    return found.group(1) if found else ""


def release_after(releases: list, labelled_at: str) -> str:
    """The newest PC5 published (test versions included) at or after the "fix ready" label went on.
    "" when none is out yet. releases: (published at, version). Only a candidate: fix_release checks
    that it really holds the fix's code."""
    out = [version for published, version in releases if labelled_at and published >= labelled_at]
    return max(out, key=version_key) if out else ""


def fix_release(releases: list, has_fix) -> str:
    """The newest published PC5 (test versions included) whose code holds the fix: has_fix(version) says
    whether that release's tag contains main as it was when "fix ready" went on. A release published
    later from older code (a normal release after test versions) doesn't count, and neither does one
    built before the fix. "" when none holds it yet."""
    for version in sorted({v for _, v in releases}, key=version_key, reverse=True):
        if has_fix(version):
            return version
    return ""


def main_at(repo: str, when: str) -> str:
    """main's commit at a time (ISO): the code a "fix ready" label vouches for. "" when unknown."""
    if not when:
        return ""
    commits = gh("GET", f"repos/{repo}/commits?sha=main&until={urllib.parse.quote(when)}&per_page=1")
    return commits[0]["sha"] if commits else ""


def tag_has(repo: str, base: str, version: str, cache: dict) -> bool:
    """Release v<version>'s tag contains commit base (the tag is base or newer on the same line)."""
    if not base or not version:
        return False
    key = (base, version)
    if key not in cache:
        try:
            status = gh("GET", f"repos/{repo}/compare/{base}...v{urllib.parse.quote(version)}").get("status")
        except urllib.error.HTTPError:
            status = ""
        cache[key] = status in ("ahead", "identical")
    return cache[key]


def fix_to_test(issue: dict, newest_release: str) -> bool:
    """The newest published PC5 may have the fix: one newer than the PC5 the issue was reported on
    (a PC5 it was reported on can't have it: the next release will)."""
    reported = reported_on(issue)
    return bool(newest_release) and (not reported or version_key(newest_release) > version_key(reported))


def reporter_played(issue: dict, games: set, version: str, since: int, rows: list) -> list:
    """The issue's reporter's own linked console (the server's hash of the account it's linked to)
    playing one of its games on PC5 version or newer, after since."""
    login = ((issue.get("user") or {}).get("login") or "").lower()
    if not login or not games:
        return []
    account = hashlib.sha256(login.encode()).hexdigest()
    return [r for r in rows if r.get("account") == account and r.get("linked") and r.get("level") == "playable"
            and r["game"] in games and int(r.get("at") or 0) > since and version_key(r.get("pc5")) >= version_key(version)]


# ---- the results server and GitHub ---------------------------------------------------------------

def server(method: str, path: str, body=None):
    request = urllib.request.Request(f"{SERVER}{path}", method=method,
                                     data=None if body is None else json.dumps(body).encode(), headers={
        "Authorization": f"Bearer {os.environ['PC5_RESULTS_ADMIN']}", "Content-Type": "application/json",
        "User-Agent": "pc5-auto-issues"})
    with urllib.request.urlopen(request, timeout=60) as response:
        return json.load(response)


def gh(method: str, path: str, body=None):
    request = urllib.request.Request(f"https://api.github.com/{path}", method=method,
                                     data=None if body is None else json.dumps(body).encode(), headers={
        "Authorization": f"Bearer {os.environ['GITHUB_TOKEN']}", "Accept": "application/vnd.github+json",
        "User-Agent": "pc5-auto-issues", "X-GitHub-Api-Version": "2022-11-28"})
    with urllib.request.urlopen(request, timeout=60) as response:
        text = response.read()
        return json.loads(text) if text else {}


def gh_pages(path: str):
    page = 1
    while True:
        items = gh("GET", f"{path}{'&' if '?' in path else '?'}per_page=100&page={page}")
        yield from items
        if len(items) < 100:
            return
        page += 1


def all_reports() -> list:
    rows, after = [], 0
    while True:
        answer = server("GET", f"/v1/admin/reports?after={after}&limit=2000")
        rows += answer["reports"]
        if not answer.get("next"):
            return rows
        after = answer["next"]


def report_log(row: dict) -> str:
    if not row.get("has_log"):
        return ""
    try:
        return server("GET", f"/v1/log/{int(row['id'])}").get("log") or ""
    except urllib.error.HTTPError:
        return ""


def game_name(row: dict) -> str:
    title = row.get("title") or row.get("product") or row.get("exe") or row["game"]
    return listing.tidy_title(title)[0]


_UNSUPPORTED = None


def unsupported(*names) -> bool:
    """A game PC5 doesn't support: one whose guide in .github/game-guides closes its issues as not
    planned. Such a game is never confirmed, opened, joined or listed in the summary."""
    global _UNSUPPORTED
    if _UNSUPPORTED is None:
        _UNSUPPORTED = [(names_, {listing.game_key(n) for n in names_})
                        for _, names_, _, close in game_guides.guides() if close]
    for name in names:
        name = re.sub(r"\.exe$", "", (name or "").strip(), flags=re.I)
        if not name:
            continue
        key = listing.game_key(name)
        if any(key in keys or game_guides.names_game(name, guide) for guide, keys in _UNSUPPORTED):
            return True
    return False


def row_unsupported(row: dict) -> bool:
    return unsupported(game_name(row), row.get("title"), row.get("product"), row.get("exe"))


# ---- issue text --------------------------------------------------------------------------------

def counts_text(state: dict, rows: list) -> str:
    failures = [r for r in rows if r["game"] == state["game"] and r.get("signature") == state["sig"]]
    consoles = {r["console"] for r in failures}
    versions = sorted({r.get("pc5") or "?" for r in failures}, key=version_key)
    firmware = sorted({r.get("firmware") or "?" for r in failures})
    played = {r["console"] for r in rows if r["game"] == state["game"] and r.get("level") == "playable"}
    return "\n".join([
        COUNTS_START,
        "| | |", "|---|---|",
        f"| Consoles that failed with it | {len(consoles)} |",
        f"| Sessions that failed with it | {len(failures)} |",
        f"| Consoles that played the game | {len(played)} |",
        f"| Builds (program's first 4 MiB and size) | {', '.join('`' + b.split(':')[0][:12] + '`' for b in state['builds'])} |",
        f"| PC5 versions | {', '.join(versions)} |",
        f"| Firmware | {', '.join(firmware)} |",
        f"| Newest failure | {datetime.fromtimestamp(state['last'], timezone.utc):%Y-%m-%d %H:%M} UTC |",
        COUNTS_END,
    ])


def settings_table(row: dict) -> str:
    try:
        settings = json.loads(row.get("settings") or "{}")
    except ValueError:
        settings = {}
    if not settings:
        return ""
    lines = [f"| {listing.cell(str(k), 40)} | {listing.cell(str(v), 60)} |" for k, v in list(settings.items())[:40]]
    return "<details><summary>PC5's settings for it</summary>\n\n| Setting | Value |\n|---|---|\n" + "\n".join(lines) + "\n\n</details>"


def log_block(log: str, consoles, summary: str = "The end of the log") -> str:
    if not log:
        return "No log was sent with this report."
    return f"<details><summary>{summary}</summary>\n\n```\n{log_end(scrub(log, consoles))}\n```\n\n</details>"


def issue_body(name: str, state: dict, found: dict, row: dict, log: str, rows: list, consoles) -> str:
    store = (f"Steam (app {row['steam_appid']})" if row.get("steam_appid") else
             f"GOG ({row['gog_id']})" if row.get("gog_id") else "Not known (automatic report)")
    said = ""
    reported = [r for r in found["rows"] if r.get("reported") and r.get("report_text")]
    if reported:
        said = "\n\nWhat players said:\n" + "\n".join(f"- {listing.cell(scrub(r['report_text'], consoles), 500)}"
                                                      for r in reported[-5:])
    return "\n\n".join(filter(None, [
        f"### Game\n\n{name}",
        f"### Program\n\n{listing.cell(row.get('exe') or '', 80) or '_No response_'}",
        f"### PC5 version\n\n{state['newest']}",
        f"### Firmware\n\n{row.get('firmware') or '_No response_'}",
        f"### Where is your copy from?\n\n{store}",
        f"### What goes wrong\n\n{signature_words(state['sig'])[:1].upper() + signature_words(state['sig'])[1:]}"
        + (f"\n\nWorked on {state['regression'][0]}, failing since {state['regression'][1]}." if state.get("regression") else ""),
        "### What happened\n\nPC5's automatic reports from consoles. Why this issue was opened: "
        + "; ".join(found["why"]) + "." + said,
        f"### What PC5 saw\n\nSignature: `{state['sig']}`\n" + (f"Its line: `{listing.cell(scrub(row.get('detail') or '', consoles), 300)}`\n" if row.get("detail") else "")
        + (f"Exit code: `{row['exit_code']}`\n" if row.get("exit_code") else ""),
        counts_text(state, rows),
        "### Log\n\n" + log_block(log, consoles),
        settings_table(row),
        "<sub>Opened from PC5 by a player whose console fails with this game, with its automatic results, which keep "
        "this up to date. A full log may be added here. Label it `fix ready` once a fix is out: it's closed once a "
        "console plays the game on a newer PC5, and a failure on that PC5 adds its log here.</sub>",
        f"<!-- pc5-auto: {json.dumps(state, separators=(',', ':'))} -->",
    ]))


# ---- the run -----------------------------------------------------------------------------------

class Run:
    def __init__(self, repo: str, live: bool):
        self.repo, self.live = repo, live
        self.done = []   # (what, issue or game, why): the summary's lines

    def note(self, what: str, where: str, why: str = "") -> None:
        self.done.append((what, where, why))
        print(f"auto issues: {'' if self.live else '(dry) '}{what} {where} {why}".rstrip())

    def act(self, method: str, path: str, body=None):
        return gh(method, path, body) if self.live else {}


def label_time(repo: str, number: int, label: str) -> int:
    at = 0
    for event in gh_pages(f"repos/{repo}/issues/{number}/events"):
        if event.get("event") == "labeled" and (event.get("label") or {}).get("name", "").casefold() == label:
            at = int(datetime.fromisoformat(event["created_at"].replace("Z", "+00:00")).timestamp())
    return at


def join_comment(name: str, state: dict, row: dict) -> str:
    """The comment a linked player's console posts, as the player, on the open issue its failure joins."""
    key = f"{state['game']}|{state['sig']}"
    return "\n\n".join([
        f"This happens on my console too: {name} {signature_words(state['sig'])} (signature `{state['sig']}`), "
        f"PC5 {state['newest']}, build `{build_of(row).split(':')[0][:12]}`. Sent by PC5 from my console's results.",
        f"<!-- pc5-joined: {key} -->",
    ])


def main() -> int:
    mode = (os.environ.get("AUTO_ISSUES") or "off").strip().lower()
    repo = os.environ["GITHUB_REPOSITORY"]
    if mode not in ("off", "dry", "on"):
        print(f"::warning::auto issues: AUTO_ISSUES={mode!r}: off, dry or on; taken as off")
        mode = "off"
    server("POST", "/v1/admin/mode", {"mode": {"off": "none", "dry": "worker", "on": "action"}[mode]})
    if mode != "on":
        server("POST", "/v1/admin/confirmed", {"items": []})   # no console is asked to open anything
    if mode == "off":
        print("auto issues: off")
        return 0
    run = Run(repo, mode == "on")
    now = int(time.time())
    every = all_reports()
    consoles = {r["console"] for r in every}
    rows = [r for r in every if not r.get("detailed")]   # a detailed session never counts, nor closes or reopens

    # Signatures for failures that have none yet: each log read once.
    new = []
    for row in every:
        if not row.get("signature") and (row.get("ending") in BAD or row.get("reported")):
            row["signature"] = signature(row, report_log(row) if row.get("ending") in BAD else "")
            new.append({"id": row["id"], "signature": row["signature"]})
    for at in range(0, len(new), 500):
        server("POST", "/v1/admin/signature", {"items": new[at:at + 500]})
    if new:
        print(f"auto issues: {len(new)} new signatures")

    issues = [i for i in gh_pages(f"repos/{repo}/issues?state=all&sort=created&direction=asc") if "pull_request" not in i]
    ours, by_game, made_by_pc5, keyed = {}, {}, {}, {}
    named = listing.games_by_issue()
    for issue in issues:
        body = issue.get("body") or ""
        found = MARK.search(body)
        state = None
        if found:
            try:
                state = json.loads(found.group(1))
            except ValueError:
                state = None
        if state and state.get("game") and state.get("sig"):
            keyed.setdefault((state["game"], state["sig"]), []).append((issue, state))
        if issue["state"] != "open" or issue["title"] == SUMMARY_TITLE:
            continue
        fields = listing.answers(body)
        for game in listing.issue_games(issue, fields, {}, named):
            by_game.setdefault(listing.game_key(listing.tidy_title(game)[0]), []).append(issue)
        old = OLD_WORKER.search(body)
        if old:
            by_game.setdefault(("server", old.group(1)), []).append(issue)
        if state and state.get("game"):
            by_game.setdefault(("server", state["game"]), []).append(issue)
        made = PC5_REPORT.search(body)
        if made:
            try:
                report = json.loads(made.group(1))
            except ValueError:
                report = {}
            if report.get("game"):
                by_game.setdefault(("server", report["game"]), []).append(issue)
                made_by_pc5.setdefault(report["game"], []).append((issue, report))

    if run.live:
        listing.make_label(*repo.split("/"), LABEL, "5319e7", LABEL_ABOUT)
        listing.make_label(*repo.split("/"), REPORT_LABEL, "0e8a16", REPORT_ABOUT)
        listing.make_label(*repo.split("/"), REGRESSION, "d93f0b", REGRESSION_ABOUT)

    def duplicate(issue: dict, first: dict) -> None:
        if triage.trusted(issue):
            return   # the repository's own people's issues are theirs to close
        run.note("duplicate", f"#{issue['number']}", f"same as #{first['number']}")
        if run.live and not any(triage.ALSO_SEEN.format(issue["number"]) in (c.get("body") or "")
                                for c in gh_pages(f"repos/{repo}/issues/{first['number']}/comments")):
            gh("POST", f"repos/{repo}/issues/{first['number']}/comments", {"body": triage.also_seen(issue)})
        run.act("POST", f"repos/{repo}/issues/{issue['number']}/comments", {"body": triage.duplicate_note(first["number"])})
        run.act("PATCH", f"repos/{repo}/issues/{issue['number']}", {"state": "closed", "state_reason": "duplicate"})
        issue["state"] = "closed"
        for homes in by_game.values():
            if issue in homes:
                homes.remove(issue)

    # One issue a key: the oldest open one stays (two consoles opened it at once), the others go.
    for key, pairs in keyed.items():
        open_ = sorted((p for p in pairs if p[0]["state"] == "open"), key=lambda p: p[0]["number"])
        for issue, _ in open_[1:]:
            duplicate(issue, open_[0][0])
        best = open_[0] if open_ else max(pairs, key=lambda p: p[0]["number"])
        ours[key] = best
        if best[0]["state"] == "open" and LABEL not in {l_["name"] for l_ in best[0].get("labels") or []}:
            run.note("label", f"#{best[0]['number']}", LABEL)
            run.act("POST", f"repos/{repo}/issues/{best[0]['number']}/labels", {"labels": [LABEL]})
        # Opened from a confirmed failure that worked on an earlier PC5: labelled so, once.
        if best[0]["state"] == "open" and best[1].get("regression") and not any(
                l_["name"].casefold() == REGRESSION for l_ in best[0].get("labels") or []):
            worked, since = best[1]["regression"]
            run.note("regression", f"#{best[0]['number']}", f"{best[0]['title'].partition(':')[0]}: worked on PC5 {worked}, fails since {since}")
            run.act("POST", f"repos/{repo}/issues/{best[0]['number']}/labels", {"labels": [REGRESSION]})
    # PC5's Report issues: labelled; two for one game at once: the newer goes. The oldest asks for a
    # full log with the logging its kind calls for (it has an issue: the rule for a full log).
    for game, made in made_by_pc5.items():
        made.sort(key=lambda pair: pair[0]["number"])
        first, report = made[0]
        for issue, _ in made[1:]:
            duplicate(issue, first)
        if REPORT_LABEL not in {l_["name"] for l_ in first.get("labels") or []}:
            run.note("label", f"#{first['number']}", REPORT_LABEL)
            run.act("POST", f"repos/{repo}/issues/{first['number']}/labels", {"labels": [REPORT_LABEL]})
        kind = f"report:{report.get('kind') or 'other'}"
        if run.live:
            server("POST", "/v1/admin/wanted", {"game": game, "build": report.get("build") or "", "issue": first["number"],
                                                "sig": kind, "debug": debug_channels(kind)})

    # Confirmed failures: an issue's counts kept up to date, or the consoles asked to open or join one.
    published = []
    for (game, sig), found in sorted(confirmed(rows).items(), key=lambda item: item[1]["last"]):
        row = max(found["rows"], key=lambda r: int(r.get("at") or 0))
        name = game_name(row)
        if row_unsupported(row):
            print(f"auto issues: {name}: not supported in PC5, left out")
            continue
        key = f"{game}|{sig}"
        state = {"game": game, "sig": sig, "builds": found["builds"], "newest": found["newest"], "last": found["last"]}
        item = {"key": key, "game": game, "sig": sig, "words": signature_words(sig), "debug": debug_channels(sig),
                "consoles": found["consoles"]}
        if (game, sig) in ours:
            issue, old = ours[(game, sig)]
            state["builds"] = sorted(set(old.get("builds") or []) | set(state["builds"]))
            if old.get("regression"):
                state["regression"] = old["regression"]   # said when it opened; not worked out again
            if issue["state"] == "closed":
                closed_at = int(datetime.fromisoformat(issue["closed_at"].replace("Z", "+00:00")).timestamp())
                again = fails_again(old, rows, closed_at)
                if again and issue.get("state_reason") == "completed":
                    newest = max((r.get("pc5") or "" for r in again), key=version_key)
                    run.note("reopen", f"#{issue['number']}", f"{name}: fails again on PC5 {newest}")
                    run.act("PATCH", f"repos/{repo}/issues/{issue['number']}", {"state": "open"})
                    run.act("POST", f"repos/{repo}/issues/{issue['number']}/comments", {"body":
                        f"Reopened: it still {signature_words(sig)} on PC5 {newest}.\n\n" + log_block(report_log(again[-1]), consoles)})
                    issue["state"] = "open"
            if issue["state"] == "open":
                body = issue.get("body") or ""
                counts = counts_text(state, rows)
                updated = re.sub(re.escape(COUNTS_START) + r".*?" + re.escape(COUNTS_END), lambda _: counts, body, flags=re.S)
                updated = MARK.sub(lambda _: f"<!-- pc5-auto: {json.dumps(state, separators=(',', ':'))} -->", updated)
                if updated != body:
                    run.note("update", f"#{issue['number']}", f"{name}: counts")
                    run.act("PATCH", f"repos/{repo}/issues/{issue['number']}", {"body": updated})
                published.append(dict(item, issue=issue["number"], comment=join_comment(name, state, row)))
                if run.live:
                    server("POST", "/v1/admin/wanted", {"game": game, "build": build_of(row), "issue": issue["number"],
                                                        "sig": sig, "debug": debug_channels(sig)})
                continue
        homes = [i for i in (by_game.get(("server", game)) or by_game.get(listing.game_key(name)) or []) if i["state"] == "open"]
        if homes:
            home = min(homes, key=lambda i: i["number"])
            run.note("join", f"#{home['number']}", f"{name}: {sig}, for the linked players among {len(found['consoles'])} console(s)")
            published.append(dict(item, issue=home["number"], comment=join_comment(name, state, row)))
            if run.live:
                server("POST", "/v1/admin/wanted", {"game": game, "build": build_of(row), "issue": home["number"],
                                                    "sig": sig, "debug": debug_channels(sig)})
            continue
        title = f"{name}: {signature_words(sig)}"[:240]
        worked = regression(game, sig, found["builds"], rows)
        if worked:
            state["regression"] = list(worked)
        # Nobody can act on it until a linked player's console asks: the Action's log only, not the summary.
        print(f"auto issues: waiting for a linked player: {title} ({'; '.join(found['why'])}; "
              f"on {len(found['consoles'])} console(s))")
        published.append(dict(item, issue=0, title=title,
                              body=issue_body(name, state, found, row, report_log(row), rows, consoles)))
    if run.live:
        server("POST", "/v1/admin/confirmed", {"items": published})

    # Automatic issues: closed once a console played a failing build on a newer PC5.
    for (game, sig), (issue, state) in ours.items():
        if issue["state"] == "open" and fixed_now(state, rows):
            played = [r for r in rows if r.get("linked") and r["game"] == game and r.get("level") == "playable"
                      and build_of(r) in set(state["builds"]) and version_key(r.get("pc5")) > version_key(state["newest"])]
            newest = max((r.get("pc5") or "" for r in played), key=version_key)
            run.note("close", f"#{issue['number']}", f"played on PC5 {newest}")
            run.act("POST", f"repos/{repo}/issues/{issue['number']}/comments", {"body":
                f"Fixed: this build now plays on PC5 {newest} (it failed on {state['newest']}). "
                f"If it fails again on a newer PC5, this issue reopens."})
            run.act("PATCH", f"repos/{repo}/issues/{issue['number']}", {"state": "closed", "state_reason": "completed"})
            issue["state"] = "closed"
            if run.live:
                for build in state["builds"]:
                    server("POST", "/v1/admin/wanted", {"game": game, "build": build, "remove": True})

    # "fix ready" issues: a failure on a newer PC5 since puts its log on the issue, and the label comes off.
    for issue in issues:
        labels = {label["name"].casefold() for label in issue.get("labels") or []}
        if issue["state"] != "open" or listing.FIX_LABEL not in labels:
            continue
        body = issue.get("body") or ""
        mark = MARK.search(body)
        made = PC5_REPORT.search(body)
        comments = [c.get("body") or "" for c in gh_pages(f"repos/{repo}/issues/{issue['number']}/comments")]
        joined = {found for c in comments for found in re.findall(r"<!-- pc5-joined: (\S+) -->", c)}
        if mark:
            state = json.loads(mark.group(1))
            game, sigs = state["game"], {state["sig"]}
        elif made:
            game = json.loads(made.group(1)).get("game") or ""
            sigs = {k.split("|", 1)[1] for k in joined if k.split("|", 1)[0] == game}
        else:
            names = listing.issue_games(issue, listing.answers(body), {}, named)
            keys = {listing.game_key(listing.tidy_title(n)[0]) for n in names}
            servers = {r["game"] for r in rows if listing.game_key(game_name(r)) in keys}
            old = OLD_WORKER.search(body)
            if old:
                servers.add(old.group(1))
            if len(servers) != 1:
                continue
            game = servers.pop()
            sigs = {k.split("|", 1)[1] for k in joined if k.split("|", 1)[0] == game}
        labelled = label_time(repo, issue["number"], listing.FIX_LABEL)
        failing = fix_failures(game, sigs, rows, labelled) if labelled and game else []
        if not failing:
            continue
        row = failing[-1]
        log = report_log(row)
        digest = hashlib.sha256(log_end(scrub(log, consoles)).encode()).hexdigest()[:16]
        if not fix_log_due(comments, digest, now):
            continue
        run.note("fix failed", f"#{issue['number']}", f"fails on PC5 {row.get('pc5')}")
        run.act("POST", f"repos/{repo}/issues/{issue['number']}/comments", {"body": "\n\n".join(filter(None, [
            f"The fix doesn't resolve this yet: on PC5 {row.get('pc5')} it still "
            f"{signature_words(row.get('signature') or '')} (`{row.get('signature')}`, firmware {row.get('firmware') or '?'}, "
            f"build `{build_of(row).split(':')[0][:12]}`). Removing `fix ready`.",
            log_block(log, consoles), settings_table(row), f"<!-- pc5-auto-fix-log: {digest} {now} -->"]))})
        run.act("DELETE", f"repos/{repo}/issues/{issue['number']}/labels/{urllib.parse.quote(listing.FIX_LABEL)}")

    # "fix ready" on a player's issue: its reporter asked once to test the newest PC5; their own linked
    # console playing the game on it (or newer) since then closes it as fixed.
    # every published PC5, test versions included: a fix usually comes out in a test version first, so
    # the newest normal release (2.7.2) can be older than the fix
    releases = sorted((r["published_at"], r["tag_name"].lstrip("vV")) for r in gh_pages(f"repos/{repo}/releases")
                      if not r.get("draft") and r.get("published_at"))
    compared = {}   # (main commit, version): its tag holds that commit
    for issue in issues:
        labels = {label["name"].casefold() for label in issue.get("labels") or []}
        if (issue["state"] != "open" or listing.FIX_LABEL not in labels or issue["title"] == SUMMARY_TITLE
                or triage.trusted(issue)):
            continue
        comments = list(gh_pages(f"repos/{repo}/issues/{issue['number']}/comments"))
        asked = [c for c in comments if TEST_FIX.search(c.get("body") or "")]
        game = listing.cell(issue["title"].partition(":")[0], 80)
        labelled = [e.get("created_at") or "" for e in gh_pages(f"repos/{repo}/issues/{issue['number']}/events")
                    if e.get("event") == "labeled" and ((e.get("label") or {}).get("name") or "").casefold() == listing.FIX_LABEL]
        base = main_at(repo, max(labelled) if labelled else "")
        has_fix = lambda version: tag_has(repo, base, version, compared)   # noqa: E731
        newest_release = fix_release(releases, has_fix)
        # an ask that named a PC5 without the fix's code (older bot runs went by dates): hidden, and asked again
        wrong = [c for c in asked if not has_fix(TEST_FIX.search(c["body"]).group(1))] if base else []
        if wrong:
            for c in wrong:
                run.note("wrong fix ask hidden", f"#{issue['number']}", f"{game}: PC5 {TEST_FIX.search(c['body']).group(1)}")
                if run.live:
                    listing.graphql("mutation($id: ID!) { minimizeComment(input: {subjectId: $id, classifier: OUTDATED}) "
                                    "{ minimizedComment { isMinimized } } }", fatal=False, id=c["node_id"])
            asked = [c for c in asked if c not in wrong]
        if not asked:
            if fix_to_test(issue, newest_release):
                run.note("test fix", f"#{issue['number']}", f"{game}: PC5 {newest_release}")
                run.act("POST", f"repos/{repo}/issues/{issue['number']}/comments", {"body": test_fix_comment(newest_release)})
            continue
        version = TEST_FIX.search(asked[-1]["body"]).group(1)
        # an earlier ask may name a PC5 older than the fix (it read only normal releases): playing on that
        # one proves nothing, so the first PC5 out since the label counts
        if newest_release and version_key(newest_release) > version_key(version):
            version = newest_release
        since = int(datetime.fromisoformat(asked[-1]["created_at"].replace("Z", "+00:00")).timestamp())
        played = reporter_played(issue, issue_server_games(issue, rows, named), version, since, rows)
        if not played:
            continue
        newest = max((r.get("pc5") or "" for r in played), key=version_key)
        run.note("close", f"#{issue['number']}", f"{game}: played on PC5 {newest}")
        if run.live and listing.close_fixed({"id": issue["node_id"], "number": issue["number"]}, {"playable_on": newest},
                                            *repo.split("/")):
            issue["state"] = "closed"

    # Full logs consoles sent for an issue (never an issue of their own).
    full = server("GET", "/v1/admin/full-logs?after=0")["full_logs"] if run.live else []
    for entry in full:
        number = int(entry["issue"])
        issue = next((i for i in issues if i["number"] == number), None)
        if issue and issue["state"] == "open":
            run.note("full log", f"#{number}", f"PC5 {entry['pc5']}")
            run.act("POST", f"repos/{repo}/issues/{number}/comments", {"body":
                f"The whole log of a console that failed with this game (PC5 {entry['pc5']}, build "
                f"`{entry['build'].split(':')[0][:12]}`), sent because this issue asked for one"
                + (", run once more with more logging" if entry.get("detailed") else "") + ".\n\n"
                f"<details><summary>The log</summary>\n\n```\n{full_log_text(scrub(entry['log'], consoles))}\n```\n\n</details>\n\n"
                + FULL_LOG_MARK.format(entry["id"])})
        server("POST", "/v1/admin/full-logs/taken", {"id": entry["id"]})

    # Each game's open issue, for PC5's Report (/v1/issue-for): it joins that issue instead of opening one.
    if run.live:
        mapping = {}
        for key, homes in by_game.items():
            open_ = [i["number"] for i in homes if i["state"] == "open"]
            if isinstance(key, tuple) and open_:
                mapping[key[1]] = min(open_)
        known = {r["game"] for r in every}
        for row in every:   # a game known by name only: its issue by the list's names
            open_ = [i["number"] for i in by_game.get(listing.game_key(game_name(row))) or [] if i["state"] == "open"]
            if row["game"] not in mapping and open_:
                mapping[row["game"]] = min(open_)
        items = [{"game": g, "issue": mapping.get(g, 0)} for g in sorted(known)]
        for at in range(0, len(items), 1000):
            server("POST", "/v1/admin/issues", {"items": items[at:at + 1000]})

    write_summary(run, issues, every, mode, now)
    if run.live and any(what in ("reopen", "close", "duplicate") for what, _, _ in run.done):
        try:   # the list made again: the Action's own changes start no other workflow
            gh("POST", f"repos/{repo}/actions/workflows/compatibility.yml/dispatches", {"ref": "main"})
        except urllib.error.HTTPError as error:
            print(f"::warning::auto issues: the compatibility list wasn't asked for ({error})")
    return 0

SUMMARY_INTRO = "Daily summary of crash reports from players with a linked GitHub account. Updated automatically."
WAITING = "waiting for a linked player"   # older history entries: never shown


def plain_line(what: str, where: str, why: str):
    """One of the summary's lines, short: "Baldur's Gate 3 — closed as fixed (#123)"; None: not shown."""
    game, _, detail = why.partition(": ")
    if not detail:
        game, detail = "", why
    found = re.search(r"PC5 (\S+)", detail)
    version = f" on PC5 {found.group(1)}" if found else ""
    words = {"update": "new crash reports", "join": "reported again", "reopen": "crashing again" + version,
             "close": "fixed" + version, "fix failed": "fix not working" + version, "full log": "full log added",
             "test fix": "asked to test the fix" + version.replace(" on ", " in "), "regression": "marked as a regression",
             "duplicate": f"closed as duplicate of {detail.replace('same as ', '')}"}.get(what)
    if not words:
        return None
    return (f"{listing.cell(game, 120)} — " if game else "") + f"{words[:1].upper() + words[1:] if not game else words} ({where})"


def entry_game(where: str, why: str) -> str:
    """The game a history entry is about: "<game>: ..." in where (waiting) or why (an issue's)."""
    return (why if where.startswith("#") else where).partition(": ")[0]


def clean_history(history: list) -> list:
    """One entry a day for each thing on each issue (the newest wins); none waiting for a linked
    player, and none for a game PC5 doesn't support."""
    kept = {}
    for entry in history:
        when, what, where, why = entry
        if what == WAITING or unsupported(entry_game(where, why)):
            continue
        kept.pop((when, what, where), None)
        kept[(when, what, where)] = entry
    return list(kept.values())


def summary_body(history: list, places=()) -> str:
    """The summary issue's text: what it is, the results server's four badges (online now, consoles,
    reports, games), where crashes happen most across games (crash_places: only when there are some),
    then what was done on GitHub, by day, newest first."""
    badges = " ".join(f"![{name}]({SERVER}/v1/badge/{name}.svg)" for name in ("online", "consoles", "reports", "games"))
    lines = [SUMMARY_MARK, "", SUMMARY_INTRO, "", badges]
    if places:
        lines += ["", "### Most common crash places", ""] + [f"- `{listing.cell(module, 80)}` — {count} games"
                                                             for module, count in places]
    by_day = {}
    for when, what, where, why in history:
        line = plain_line(what, listing.cell(where, 200), why)
        if line and line not in by_day.get(when, []):
            by_day.setdefault(when, []).append(line)
    for when in sorted(by_day, reverse=True):
        lines += ["", f"### {when}", ""] + [f"- {line}" for line in by_day[when]]
    if not by_day:
        lines += ["", "No new reports."]
    lines += ["", f"<!-- pc5-auto-history: {json.dumps(history, separators=(',', ':'))} -->"]
    return "\n".join(lines)


def write_summary(run: Run, issues: list, rows: list, mode: str, now: int) -> None:
    """The pinned summary issue: the counts' badges, then what was done on GitHub, by day, for 14 days.
    While on it's always open and pinned (made again when it's gone); not on, it's closed and unpinned."""
    found = [i for i in issues if i["title"] == SUMMARY_TITLE]
    summary = max(found, key=lambda i: i["number"], default=None)
    history = []
    if summary:
        kept = re.search(r"<!-- pc5-auto-history: (\[.*?\]) -->", summary.get("body") or "", re.S)
        history = json.loads(kept.group(1)) if kept else []
    today = datetime.fromtimestamp(now, timezone.utc).strftime("%Y-%m-%d")
    if run.live and mode == "on":
        history += [[today, what, where, why] for what, where, why in run.done]
    history = [h for h in history if h[0] >= datetime.fromtimestamp(now - SUMMARY_DAYS * 86400, timezone.utc).strftime("%Y-%m-%d")]
    history = clean_history(history)[-300:]
    repo = run.repo

    def pin(node_id: str, on: bool) -> None:
        verb = "pinIssue" if on else "unpinIssue"
        try:
            listing.graphql(f"mutation($id: ID!) {{ {verb}(input: {{issueId: $id}}) {{ issue {{ id }} }} }}",
                            fatal=False, id=node_id)
        except Exception as error:   # noqa: BLE001: pinned or unpinned by hand then
            print(f"::warning::auto issues: the summary issue wasn't {'pinned' if on else 'unpinned'} ({error})")

    if mode != "on" or not run.live:
        if mode != "on" and summary and summary["state"] == "open":
            pin(summary["node_id"], False)
            gh("PATCH", f"repos/{repo}/issues/{summary['number']}", {"state": "closed", "state_reason": "completed"})
            print("auto issues: not on: the summary issue is closed")
        return
    body = summary_body(history, crash_places(rows, now))
    if summary:
        if summary["state"] != "open":
            gh("PATCH", f"repos/{repo}/issues/{summary['number']}", {"state": "open"})
        pin(summary["node_id"], True)
        if (summary.get("body") or "").strip() != body.strip():
            gh("PATCH", f"repos/{repo}/issues/{summary['number']}", {"body": body})
    else:
        listing.make_label(*repo.split("/"), LABEL, "5319e7", LABEL_ABOUT)
        made = gh("POST", f"repos/{repo}/issues", {"title": SUMMARY_TITLE, "body": body, "labels": [LABEL]})
        pin(made["node_id"], True)
    print("auto issues: the summary issue is updated")

if __name__ == "__main__":
    sys.exit(main())
