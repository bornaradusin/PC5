#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Makes the wiki's "Game compatibility" page: one table of how games run in PC5, from two
places.

- A game that runs: a report in the "Game compatibility" discussions category, made with
  .github/DISCUSSION_TEMPLATE/game-compatibility.yml (GitHub writes its body as "### <label>"
  headings, each followed by its answer). It lists as posted: works perfectly, or playable with
  issues. Each one gets one comment once the page with it is published.
- A game that doesn't run: an issue in this repository, with the game's log. It lists by its
  state: being looked at while it is open (a fix out, needing testing, while it is labelled "fix
  ready", closed as fixed by itself once a console plays the game after that label was put on, unless
  the reporter has said something since: labelled "fixed (automatic)", and no_reply.py opens it
  again on the reporter's reply); working perfectly once it is closed as completed
  (unless a player's report lists the game already); needs testing once it is closed for no
  reply (labelled "needs testing" by no_reply.py: it didn't run for its reporter, but another
  copy or version may); unresolved (it doesn't run) once it is closed labelled "doesn't run"
  (or the old "wontfix"); an issue closed as not planned without such a label isn't listed (a
  request, a question, a mistake: not about a game PC5 can't run); playable with issues once it is closed labelled "playable with issues" (it runs, with
  a setting or with something still wrong, which the issue says). An issue labelled "needs store app" (its copy of the game needs Steam, the Xbox app or another
  store's client running, which PC5 can't do) shows as such, not as a game that doesn't run:
  another copy may. Labelled while open, it gets one comment saying so and is closed as not
  planned. An issue labelled "anti-cheat" (the game runs anti-cheat, which needs Windows' own
  kernel and can't run on the PS5, whatever the copy) shows as such, and is closed the same way
  when labelled while open. An issue closed as a duplicate
  isn't listed. The game is the issue's "Game" field (.github/ISSUE_TEMPLATE/1-game.yml, which
  PC5's Report on GitHub opens filled in), or the "**Game:**" line older PC5s wrote. For an
  issue written by hand, before the form, games-by-issue.txt beside this script names it, or
  a report names it.

A game has one row (game_key: the same name but for case, punctuation, a leading "The" and
Roman numerals; editions stay apart): the best of everything said about it, reports and issues
alike, in SHOWN's order (works perfectly first), the newest of equals. A game that runs for
someone can run, given the right copy or version, so a report that it works stands over an
issue that it doesn't, and the row names the game's other reports and issues beside it. A game
that an earlier issue was closed about as unable to run ("doesn't run", or anti-cheat: CANT_RUN)
keeps that row while a new issue about it is open, with the new one named beside it: reporting
it again doesn't make it being looked at, until the new issue is closed or labelled "fix ready".
That new issue is labelled "known not to run" (KNOWN_LABEL), with no comment. A game closed as
not running (not anti-cheat) that consoles have reached the menu of since it was closed shows as
needs testing instead, so the row doesn't say "doesn't run" beside results that it does. Issues
about one program ("Program" field) whose names overlap ("The Adventures-v1.1.0") share a row. An open
issue whose game an earlier report lists as running gets one comment with what that report says
(its settings may help).

The repository owner can add to an issue's row: a comment of theirs on the issue with a line
"List notes: ..." gives its Notes, "List settings: ..." its Settings that helped, "List version:
..." its PC5 version (the one that fixed it, say), the newest such line winning. "List status:
doesn't run" shows the game as unresolved whatever players' reports and consoles say (consoles
that only reached its menu, say): that row is the game's, and nothing moves it on to working. That works on a
closed issue too. Without one, an issue closed as fixed or playable shows the newest PC5 published
when it was closed.

A report that a game doesn't run, made before issues were the way (the form no longer offers
it), names its game's issue: without one it gets one comment saying so and is closed. The
category's "Game compatibility list" discussion (made the first time, for pinning) points to
the page and to the report form: an Action can make a discussion but not edit one afterwards.

PC5's own results (title/pc5_play.h: consoles whose players share them, through PC5's results
server, server/results) go beside that: a game's row says how many consoles got it to start, to its
menu and played it ("Auto: ..."), and a game nobody reported by hand but consoles played gets a
row of its own from them alone, as working, reaching its menu or starting (AUTO_*), after what
players say. Only consoles linked to their player's GitHub account (the server's linked_* counts)
change an issue's or a report's status (played: works; a fix-ready issue closed as fixed); any
console makes those automatic rows (started: needs testing; about 10 minutes played: working) and
moves a game that needs testing on to working. With the server unreachable the page is made without them. An issue
labelled "verified" or "verified in <version>" (only the repository's own people can label) marks
its game as tested by them (VERIFIED).

Run by .github/workflows/compatibility.yml with GITHUB_TOKEN and GITHUB_REPOSITORY.
"""
import calendar
import json
import os
import re
import subprocess
import sys
import tempfile
import urllib.error
import time
import urllib.parse
import urllib.request
from datetime import datetime
from pathlib import Path

CATEGORY = "Game compatibility"
LIST_TITLE = "Game compatibility list"
RESULTS = {  # the form's answers, best first, with the mark the table shows
    "Works perfectly": "✅ Works perfectly",
    "Playable with issues": "🟡 Playable with issues",
    "Starts but not playable": "🟠 Starts but not playable",
    "Doesn't start": "❌ Doesn't start",
}
NOT_RUNNING = ("Starts but not playable", "Doesn't start")   # older reports: their issue lists the game
LOOKED_AT = "🔍 Being looked at"     # an issue still open
FIX_READY = "🔧 Fix out, needs testing"   # an open issue labelled FIX_LABEL: a PC5 out now should fix it
FIX_LABEL = "fix ready"
FIX_ABOUT = "A PC5 that's out now should fix this: waiting for the reporter to test it"
FIXED = "Works perfectly"           # an issue closed as completed
UNRESOLVED = "❌ Unresolved: doesn't run"   # a closed issue labelled UNRESOLVED_LABEL (or the old "wontfix")
UNRESOLVED_LABEL = "doesn't run"
UNRESOLVED_ABOUT = "PC5 can't run this game: shown as Unresolved in the compatibility list"   # 100 at most
AUTO_FIXED = "fixed (automatic)"   # a fix-ready issue this Action closed: consoles played the game since the fix
AUTO_FIXED_ABOUT = "Closed as fixed by PC5's automatic results: a reporter's reply opens it again"   # 100 at most
AUTO_FIXED_MARK = "<!-- pc5-compatibility: fixed by automatic results -->"
NEEDS_TESTING = "🧪 Needs testing"    # an issue closed for no reply (no_reply.py's label)
NO_REPLY = "needs testing"
PLAYABLE = "playable with issues"   # an issue closed with this label: it runs, with a setting or a problem
NEEDS_STORE = "🏪 Copy needs its store's app"   # an issue labelled STORE: the copy, not the game
STORE = "needs store app"   # "needs steam" before 2.0.3: the label was renamed, so its issues kept it
STORE_ABOUT = "This copy needs its store's app (Steam, Xbox app, EA app...) running: another copy may run"
ANTI_CHEAT = "🛡️ Anti-cheat: can't run"   # an issue labelled CHEAT_LABEL: the game itself, any copy
CHEAT_LABEL = "anti-cheat"
CHEAT_ABOUT = "Runs anti-cheat (Easy Anti-Cheat, BattlEye...), which needs Windows' kernel: no copy runs"   # 100 at most
CHEATED = "<!-- pc5-compatibility: anti-cheat -->"   # its comment when it closes such an issue
STORED = "<!-- pc5-compatibility: needs steam -->"   # its comment when it closes such an issue (unchanged: it marks the old ones too)
AUTO = "🤖"   # PC5's results alone, no player's report: played (Works perfectly) or only started (Needs testing)
VERIFIED = "🏅 Verified"                   # the "verified" label on the game's issue: tested by hand
VERIFIED_LABEL = re.compile(r"^verified(?: (?:in|on) v?(\S+))?$", re.I)
RESULTS_URL = os.environ.get("PC5_RESULTS_URL", "https://pc5-results.pc5-results.workers.dev/v1/games")
SHOWN = ["Works perfectly", "Playable with issues", FIX_READY, LOOKED_AT, NEEDS_TESTING, NEEDS_STORE, ANTI_CHEAT,
         UNRESOLVED]
PLAYED_OVER = (FIX_READY, LOOKED_AT, NEEDS_TESTING, NEEDS_STORE, ANTI_CHEAT, UNRESOLVED)   # what a played result replaces
GROUPS = (("Runs", ("Works perfectly", "Playable with issues")),   # the summary's lines; a count of 0 isn't shown
          ("Being worked on", (FIX_READY, LOOKED_AT, NEEDS_TESTING)),
          ("Doesn't run", (NEEDS_STORE, ANTI_CHEAT, UNRESOLVED)))
CANT_RUN = (UNRESOLVED, ANTI_CHEAT)   # an issue closed so about the game itself: a new issue doesn't undo it
KNOWN_LABEL = "known not to run"   # an open issue about a game CANT_RUN lists: labelled, no comment
KNOWN_ABOUT = "An earlier issue about this game was closed as one PC5 can't run: that issue says why"   # 100 at most
MARK = "<!-- pc5-compatibility: needs an issue -->"   # the Action's comment, so it is made once
UNKNOWN = {}   # an issue that couldn't be looked up: the report waits for the next run
LISTED = "<!-- pc5-compatibility: listed -->"   # the Action's comment once a report is in the list
LISTED_ALREADY = "<!-- pc5-compatibility: listed already -->"   # its comment on an issue whose game a report lists
OWNER_LINE = re.compile(r"^\s*(?:\*\*)?List (notes|settings|version|status):(?:\*\*)?\s*(.+?)\s*$", re.I | re.M)
NUMERALS = {"ii": "2", "iii": "3", "iv": "4", "v": "5", "vi": "6", "vii": "7", "viii": "8", "ix": "9"}
ISSUE_STATE = {FIXED: "fixed", "Playable with issues": "playable with issues", "🔍 Being looked at": "open", FIX_READY: "fix out, needs testing", "🧪 Needs testing": "needs testing", "❌ Unresolved: doesn't run": "doesn't run",
               NEEDS_STORE: "this copy needs its store's app", ANTI_CHEAT: "anti-cheat: can't run"}


def game_key(name: str) -> str:
    """What two names of one game have the same: "Baldur's Gate 2" and "baldurs gate II", "The
    Binding of Isaac: Rebirth" and "Binding of Isaac Rebirth". Case, punctuation, a leading
    "The", Roman numerals (II to IX as words) and a version number after the name ("v1.06")
    aside; an edition named stays (the Enhanced Edition isn't the original)."""
    text = name.casefold().replace("&", " and ")
    for apostrophe in ("'", "\u2019"):
        text = text.replace(apostrophe, "")
    text = re.sub(r"\s+v?\d+(?:\.\d+)+[a-z]?\s*$", "", text)   # a version after the name: "Mina the Hollower v1.06"
    words = [w for w in re.split(r"[\W_]+", text) if w]
    if len(words) > 1 and words[0] == "the":
        words = words[1:]
    return "".join(NUMERALS.get(w, w) for w in words) or name.casefold()


def name_and_version(name: str, edition: str = "") -> tuple:
    """A game's name without a version number after it ("ScummVM 2026.4.0", "Mina the Hollower
    v1.06"), and its "Store and version" with that version added: the list shows the name alone,
    the version in its own column."""
    found = re.search(r"(?:\s+|\s*[\u2013-]\s*|[._])((?:ver\.?\s*|v)?\d+(?:\.\d+)+[a-z]?|v\d{3,}(?:\s\d{1,2}){0,2})\s*$",
                      name, re.I)
    if not found or not name[:found.start()].strip():
        return name, edition
    version = found.group(1)
    if version.casefold() in edition.casefold():
        return name[:found.start()].strip(), edition
    return name[:found.start()].strip(), ", ".join(part for part in (edition.strip(), version) if part)


def graphql(query: str, fatal: bool = True, **variables):
    """The answer's data. An error stops the run, or, with fatal False, is a warning and None."""
    request = urllib.request.Request(
        "https://api.github.com/graphql",
        data=json.dumps({"query": query, "variables": variables}).encode(),
        headers={"Authorization": f"bearer {os.environ['GITHUB_TOKEN']}", "Content-Type": "application/json"})
    with urllib.request.urlopen(request, timeout=60) as response:
        answer = json.load(response)
    if answer.get("errors") and not fatal:
        print(f"::warning::compatibility list: {json.dumps(answer['errors'])[:900]}")
        return None
    if answer.get("errors"):
        # As an annotation too, which the run's page shows without opening its log.
        print(f"::error::compatibility list: {json.dumps(answer['errors'])[:900]}")
        sys.exit(f"compatibility list: {answer['errors']}")
    return answer["data"]


LABELS = ("Game", "Store and version", "How it runs", "Issue", "PC5 version", "Controller mode",
          "Settings that helped", "Notes")


def answers(body: str) -> dict:
    """The form's answers by label; "" for one left empty. A heading with its answer on the same
    line, as a report edited by hand may have it ("### Issue #43"), counts too."""
    fields, label, lines = {}, None, []
    for line in body.replace("\r\n", "\n").split("\n"):
        heading = re.match(r"^ {0,3}###\s+(.+?)\s*$", line)   # Markdown allows 3 spaces before it
        if heading:
            if label is not None:
                keep(fields, label, lines)
            label, lines = heading.group(1), []
            for known in LABELS:
                rest = label[len(known):]
                if label.casefold().startswith(known.casefold()) and rest[:1] in (" ", ":", "\t"):
                    label, lines = known, [rest.lstrip(" :\t")]
                    break
        elif label is not None:
            lines.append(line)
    if label is not None:
        keep(fields, label, lines)
    return {key: "" if value == "_No response_" else value for key, value in fields.items()}


def keep(fields: dict, label: str, lines: list) -> None:
    """An answer, unless the label already has one: a heading further down that starts with a
    label's word ("### Game & System Info", "### Game build", in a report's own text) isn't it."""
    if fields.get(label, "_No response_") in ("", "_No response_"):
        fields[label] = "\n".join(lines).strip()


def pc5_version(text: str) -> str:
    """A report's PC5 version, as "2.0.3": "" for one that can't be PC5's (a firmware version such
    as 10.00 or 13.60, which the form's field sometimes gets)."""
    found = re.match(r"\s*(?:PC5\s*)?v?(\d+)\.(\d+)(?:\.(\d+))?", text, re.I)
    if not found or int(found.group(1)) > 2:
        return ""
    return ".".join(part for part in found.groups() if part is not None)


def cell(text: str, limit: int = 120) -> str:
    """One table cell: one line, no pipes, cut at limit characters."""
    text = " ".join(text.split()).replace("|", "/")
    return text if len(text) <= limit else text[:limit - 1].rstrip() + "…"


def main() -> int:
    owner, name = os.environ["GITHUB_REPOSITORY"].split("/")
    repo = graphql("""query($owner: String!, $name: String!) {
        repository(owner: $owner, name: $name) {
          id
          discussionCategories(first: 50) { nodes { id name } }
        } }""", owner=owner, name=name)["repository"]
    category = next((c for c in repo["discussionCategories"]["nodes"] if c["name"] == CATEGORY), None)
    if not category:
        print(f"compatibility list: no '{CATEGORY}' category yet: nothing to do")
        return 0

    reports, named, listing, after = [], {}, None, None
    while True:
        page = graphql("""query($owner: String!, $name: String!, $category: ID!, $after: String) {
            repository(owner: $owner, name: $name) {
              discussions(first: 100, after: $after, categoryId: $category, states: [OPEN, CLOSED],
                          orderBy: {field: CREATED_AT, direction: ASC}) {
                pageInfo { hasNextPage endCursor }
                nodes { id number title url body createdAt author { login } upvoteCount locked closed
                        comments(first: 50) { nodes { body author { login } } } }
              } } }""", owner=owner, name=name, category=category["id"], after=after)
        discussions = page["repository"]["discussions"]
        for discussion in discussions["nodes"]:
            if discussion["title"].strip() == LIST_TITLE:
                listing = listing or discussion
                continue
            fields = answers(discussion["body"] or "")
            game = fields.get("Game") or re.sub(r"^\[|\]$", "", discussion["title"]).strip()
            result = fields.get("How it runs", "")
            if not game or result not in RESULTS:
                continue   # not made with the form
            if result in NOT_RUNNING:
                # Listed by its issue, under this report's name for the game when the issue has none.
                issue = linked_issue(owner, name, fields.get("Issue", ""))
                asked = any(MARK in (c["body"] or "") for c in discussion["comments"]["nodes"])
                if issue is None and (discussion["author"] or {}).get("login", "").casefold() != owner.casefold():
                    needs_issue(discussion, owner, name, asked)
                elif issue and issue is not UNKNOWN:
                    named.setdefault(issue["number"], game)
                    if asked and discussion["closed"] and graphql(
                            """mutation($id: ID!) { reopenDiscussion(input: {discussionId: $id}) { discussion { id } } }""",
                            fatal=False, id=discussion["id"]) is not None:
                        print(f"compatibility list: #{discussion['number']} names issue #{issue['number']}: opened again")
                continue
            shown, issue = result, None
            told = any(LISTED in (c["body"] or "") for c in discussion["comments"]["nodes"])
            game, edition = tidy_title(game, fields.get("Store and version", ""))
            reports.append({
                "id": discussion["id"], "told": told, "locked": discussion["locked"],
                "game": game, "result": result, "shown": shown, "issue": issue, "pc5": pc5_version(fields.get("PC5 version", "")),
                "edition": edition, "controller": fields.get("Controller mode", ""),
                "settings": fields.get("Settings that helped", ""), "notes": fields.get("Notes", ""),
                "url": discussion["url"], "number": discussion["number"],
                "author": (discussion["author"] or {}).get("login", "someone"),
                "date": discussion["createdAt"][:10], "created": discussion["createdAt"], "votes": discussion["upvoteCount"],
                "closed": discussion["closed"],
            })
        if not discussions["pageInfo"]["hasNextPage"]:
            break
        after = discussions["pageInfo"]["endCursor"]
    # A game with an issue is listed by what was said last: while one of its issues is open, by
    # that issue alone (a report posted meanwhile is turned away, one posted before waits); once
    # they are closed, by the newest one's state, or by the reports posted after it closed, which
    # name it beside them (a fixed one not at all). An open issue that earlier reports list as
    # running is told once what they say. One about a game an earlier issue was closed about as
    # unable to run is labelled KNOWN_LABEL, and doesn't change the game's row (best_row).
    store_label(owner, name)
    make_label(owner, name, UNRESOLVED_LABEL, "b60205", UNRESOLVED_ABOUT)
    issues = issue_reports(owner, name, named)
    results = auto_results()
    for row in issues:   # a fix-ready issue whose game a console played since: closed as fixed
        found = results.get(game_key(row["game"]))
        if (row["open"] and row["shown"] == FIX_READY and found and
                fixed_by_results(row["fix_labelled"], int(found.get("linked_playable_last") or 0), row["comments"], owner)
                and close_fixed(row, found, owner, name)):
            row["shown"], row["open"] = FIXED, False
            row["pc5"] = found.get("playable_on") or row["pc5"]
    same_program(issues)
    for row in issues:   # closed as not running, but consoles have reached its menu since: needs testing
        if menu_since(row, results.get(game_key(row["game"]))):
            row["shown"] = NEEDS_TESTING
            row["notes"] = ("Closed as not running, but consoles have reached its menu since, on newer PC5s: "
                            "it needs testing again.")
    listed = {}
    for r in reports:
        listed.setdefault(game_key(r["game"]), []).append(r)
    told_issues = 0
    for row in issues:
        same = listed.get(game_key(row["game"]), [])
        if row["open"] and same and not row["told_listed"]:
            told_issues += tell_issue(row, [r for r in same if r["created"] < row["created"]], owner, name)
    for row in to_label(issues):
        label_known(row, owner, name)
    # One row a game: the best said of it, reports and issues alike (the newest of equals), with
    # the others named beside it. A game that runs for someone can run, given the right copy.
    games = {}
    for r in reports + issues:
        games.setdefault(game_key(r["game"]), []).append(r)
    reports = []
    for group in games.values():
        best = best_row(group)
        best["verified"] = next((r["verified"] for r in group if r.get("verified")), "")
        for other in by_shown(group):
            if other is not best:
                best.setdefault("earlier" if "votes" in other else "issues", []).append(other)
        reports.append(best)
    if told_issues:
        print(f"::notice::compatibility list: told {told_issues} issue{'s' * (told_issues != 1)} what reports say")

    reports += auto_rows(reports, results)
    reports.sort(key=lambda r: (game_key(r["game"]), SHOWN.index(r["shown"]), r["date"]))
    counts = {shown: sum(1 for r in reports if r["shown"] == shown) for shown in SHOWN}
    autos = {shown: sum(1 for r in reports if r["shown"] == shown and (r.get("auto_only") or r.get("was")))
             for shown in SHOWN}

    def summary(shown: str) -> str:
        return f"{label(shown)} {counts[shown]}" + (f" ({autos[shown]} automatic)" if autos[shown] else "")
    add = f"https://github.com/{owner}/{name}/discussions/new?category=game-compatibility"
    lines = [
        f"**[➕ Add a game]({add})**: the report form, which asks what this list needs.",
        "",
    ] + ["  \n".join(f"**{group}:** " + " · ".join(summary(shown) for shown in shown_ if counts[shown])
                     for group, shown_ in GROUPS if any(counts[shown] for shown in shown_))] + [
        "",
        "| Game | How it runs | PC5 | Store and version | Controller | Settings that helped | Notes | Report or issue |",
        "| --- | --- | --- | --- | --- | --- | --- | --- |",
    ]
    for r in reports:
        how = label(r["shown"])
        if r.get("verified"):
            how += f"<br>{VERIFIED}" + (f" {cell(r['verified'], 20)}" if r["verified"] != "yes" else "")
        if r.get("auto"):
            how += f"<br><sub>{AUTO} {auto_text(r['auto'])}" + (f"; was {label(r['was'])}" if r.get("was") else "") + "</sub>"
        source = (f"{AUTO} PC5's automatic results, newest {r['date']}" if r.get("number") is None else
                  f"[#{r['number']}]({r['url']}) by {cell(r['author'], 40)}, {r['date']}")
        lines.append(f"| {cell(r['game'], 60)} | {how} | {cell(r['pc5'], 12)} | {cell(r['edition'], 40)} | "
                     f"{cell(r['controller'], 20)} | {cell(r['settings'], 1500)} | {cell(r['notes'], 1500)} | "
                     f"{source}"
                     + "".join(f"; also [#{e['number']}]({e['url']}) {label(e['shown'])}"
                               for e in sorted(r.get("earlier", []), key=lambda e: e["date"]))
                     + "".join(f"; issue [#{i['number']}]({i['url']}) {ISSUE_STATE.get(i['shown'], '')}"
                               for i in r.get("issues", [])) + " |")
    if not reports:
        lines.append("| *No reports yet* | | | | | | | |")
    lines += ["", "A game that crashes, doesn't start or isn't playable: open an "
              f"[issue](https://github.com/{owner}/{name}/issues/new/choose) with its log (PC5's **Report on GitHub** "
              "writes one for you). The game shows as being looked at while the issue is open (or as a fix out, needing testing, "
              "once a PC5 that should fix it is out: once a console plays the game on it, the issue is closed as "
              "fixed by itself), then as working "
              "perfectly once the issue is closed as completed, or as unresolved (it doesn't run) once it is closed "
              "labelled *doesn't run*. A copy of a game that needs its store's app running (Steam, the Xbox app or another), which PC5 can't "
              "do, shows as such: another copy of it may run. A game that runs anti-cheat (Easy Anti-Cheat, BattlEye or its "
              "own) shows as **anti-cheat: can't run**: anti-cheat needs Windows' own kernel, which the PS5 doesn't have, "
              "so no copy of it runs. An issue whose reporter doesn't answer for two days is closed, and the game shows as "
              "needing testing: it didn't run for them, but another copy or version of it may. Tested it? Reply on "
              "the issue, or open a new one with your log. A game has one row: the best result anyone has had with it "
              "(a game that runs for one player can run, given the right copy or version), with its other reports and "
              "issues named beside it.",
              "",
              "**Automatic results.** PC5 can share how each game ran on a console (Settings › Network › Share game "
              "results: no names, accounts or serials). A row's *Auto* line counts the consoles that got the game to start, "
              "to its menu, and played it (about 10 minutes of play). A game no player has reported yet is listed from "
              "those results alone, marked 🤖: as working once a console played it, as needing testing while it has only "
              "started or reached its menu. A player's report takes its place. A game a console played "
              "shows as working even when its issue or report said otherwise (needing testing, its store's app, "
              "unresolved): the row says what it was. A game that fails on several consoles gets an issue opened by itself. "
              f"{VERIFIED} means PC5's developers tested the game themselves."]

    page = "\n".join([
        "Which games run in PC5: the games players report running, from the [Game compatibility]"
        f"(https://github.com/{owner}/{name}/discussions/categories/game-compatibility) discussions, and the games "
        f"with an [issue](https://github.com/{owner}/{name}/issues?q=is%3Aissue), by how it stands. A GitHub Action "
        "makes it again each time either changes.",
        "",
    ] + lines) + "\n"
    publish(owner, name, page)
    told = sum(tell_listed(r, owner, name) for r in reports
               if not r["told"] and not r["locked"] and r["author"].casefold() != owner.casefold())
    if told:
        print(f"::notice::compatibility list: told {told} report{'s' * (told != 1)} they are in the list")

    pointer = "\n".join([
        f"## ➕ [Add a game: tell how it runs]({add})",
        "",
        "That link opens the report form: the game's name, how it runs, your PC5 version and controller mode. "
        "Post it, and within a minute or two the game is in the list:",
        "",
        f"## 📋 [The game compatibility list](https://github.com/{owner}/{name}/wiki/Game-compatibility)",
        "",
        "Please don't reply here: each report is its own discussion.",
    ]) + "\n"
    if listing is None:
        made = graphql("""mutation($repo: ID!, $category: ID!, $title: String!, $body: String!) {
            createDiscussion(input: {repositoryId: $repo, categoryId: $category, title: $title, body: $body}) {
              discussion { url } } }""", repo=repo["id"], category=category["id"], title=LIST_TITLE, body=pointer)
        print(f"compatibility list: made {made['createDiscussion']['discussion']['url']} (pin it)")
    return 0


GAME_LINE = re.compile(r"^\s*(?:\*\*)?Game:(?:\*\*)?\s*(.+?)\s*$", re.I | re.M)
PC5_LINE = re.compile(r"^\s*(?:\*\*)?PC5:(?:\*\*)?\s*v?([0-9][0-9.]*)", re.I | re.M)
SAW_LINE = re.compile(r"^\s*(?:\*\*)?PC5 saw:(?:\*\*)?\s*(.+?)\s*$", re.I | re.M)
GAMES_BY_ISSUE = Path(__file__).with_name("games-by-issue.txt")


def games_by_issue() -> dict:
    """games-by-issue.txt: the games of issues written by hand, by the issue's number."""
    games = {}
    for line in GAMES_BY_ISSUE.read_text(encoding="utf-8").splitlines() if GAMES_BY_ISSUE.exists() else []:
        found = re.match(r"\s*(\d+)\s+(\S.*?)\s*$", line)   # "# …" lines don't match: they say what it is
        if found:
            games.setdefault(int(found.group(1)), []).append(found.group(2))
    return games


def issue_games(issue: dict, fields: dict, named: dict, by_number: dict) -> list:
    """The games an issue is about: games-by-issue.txt's for it, its form's "Game" field, the
    "**Game:**" line of an older PC5's Report on GitHub (without the program in brackets), or
    the game a report names it for. An empty list for an issue about no one game."""
    if issue["number"] in by_number:
        return by_number[issue["number"]]
    if fields.get("Game"):
        return [fields["Game"]]
    found = GAME_LINE.search(issue["body"] or "")
    if found:
        return [re.sub(r"\s*\((?:`[^`]*`|[^()]*\.exe)\)\s*$", "", found.group(1), flags=re.I).strip()]
    if issue["number"] in named:
        return [named[issue["number"]]]
    return []


def first_line(text: str) -> str:
    """A field's first line with something on it, without code marks."""
    return next((line.strip(" `") for line in text.splitlines() if line.strip(" `")), "")


def published_releases(owner: str, name: str) -> list:
    """The published releases (not drafts or pre-releases), as (published at, version), oldest first."""
    url = f"https://api.github.com/repos/{owner}/{name}/releases?per_page=100"
    headers = {"Authorization": f"Bearer {os.environ['GITHUB_TOKEN']}", "Accept": "application/vnd.github+json"}
    try:
        with urllib.request.urlopen(urllib.request.Request(url, headers=headers), timeout=60) as response:
            releases = json.load(response)
    except (urllib.error.URLError, ValueError) as error:
        print(f"::warning::compatibility list: the releases couldn't be read ({error})")
        return []
    return sorted((r["published_at"], r["tag_name"].lstrip("vV")) for r in releases
                  if not r.get("draft") and not r.get("prerelease") and r.get("published_at"))


def issue_shown(state: str, reason: str, labels: list):
    """How an issue's game shows: by its labels first, then its state; None for one not listed
    (a duplicate, or one closed as not planned without a label saying why: not about a game PC5 can't run)."""
    if reason == "DUPLICATE":
        return None
    if CHEAT_LABEL in labels:
        return ANTI_CHEAT
    if STORE in labels:
        return NEEDS_STORE
    if state == "OPEN":
        return FIX_READY if FIX_LABEL in labels else LOOKED_AT
    if NO_REPLY in labels:
        return NEEDS_TESTING
    if PLAYABLE in labels:
        return "Playable with issues"
    if UNRESOLVED_LABEL in labels or "wontfix" in labels:
        return UNRESOLVED
    if reason == "NOT_PLANNED":
        return None
    return FIXED


def fixed_by_results(labelled_at: str, played_at: int, comments: list, owner: str) -> bool:
    """A fix-ready issue to close as fixed: a console played its game after the label was put on
    (played_at: the newest playable result, seconds since 1970; 0 when unknown), and nobody but the
    maintainer (or a bot) said anything since, who might be saying it still fails. comments: [{body,
    createdAt, author}]; one with AUTO_FIXED_MARK means it was closed so once: not again."""
    if not labelled_at or not played_at:
        return False
    since = datetime.fromisoformat(labelled_at.replace("Z", "+00:00")).timestamp()
    if played_at <= since:
        return False
    for comment in comments:
        if AUTO_FIXED_MARK in (comment.get("body") or ""):
            return False
        login = ((comment.get("author") or {}).get("login") or "").casefold()
        if comment.get("createdAt", "") > labelled_at and login != owner.casefold() and not login.endswith("[bot]") \
                and login != "github-actions":
            return False
    return True


def close_fixed(row: dict, found: dict, owner: str, name: str) -> bool:
    """A fix-ready issue closed as fixed, with one comment and AUTO_FIXED_LABEL: True when it was."""
    version = found.get("playable_on") or "the newest"
    body = "\n".join([
        AUTO_FIXED_MARK,
        f"PC5's automatic results show consoles playing this game since the fix was released (PC5 {version}), "
        "so this is closed as fixed. If it still fails for you, reply here with a new log and it will be reopened.",
    ])
    if graphql("""mutation($id: ID!, $body: String!) { addComment(input: {subjectId: $id, body: $body}) {
            commentEdge { node { id } } } }""", fatal=False, id=row["id"], body=body) is None:
        return False
    make_label(owner, name, AUTO_FIXED, "0e8a16", AUTO_FIXED_ABOUT)
    gh_rest("POST", f"repos/{owner}/{name}/issues/{row['number']}/labels", {"labels": [AUTO_FIXED]})
    if graphql("""mutation($id: ID!) { closeIssue(input: {issueId: $id, stateReason: COMPLETED}) { issue { id } } }""",
               fatal=False, id=row["id"]) is None:
        return False
    print(f"compatibility list: #{row['number']} played on a console since its fix: closed as fixed")
    return True


def gh_rest(method: str, path: str, body=None):
    """GitHub's REST API with the Action's token: the answer's JSON, None on an error (a warning)."""
    request = urllib.request.Request(f"https://api.github.com/{path}", method=method,
                                     data=None if body is None else json.dumps(body).encode(), headers={
        "Authorization": f"Bearer {os.environ['GITHUB_TOKEN']}", "Accept": "application/vnd.github+json",
        "User-Agent": "pc5-compatibility-list"})
    try:
        with urllib.request.urlopen(request, timeout=30) as response:
            text = response.read()
            return json.loads(text) if text else {}
    except Exception as error:   # noqa: BLE001
        print(f"::warning::compatibility list: {method} {path}: {error}")
        return None


def make_label(owner: str, name: str, label_: str, color: str, about: str) -> None:
    """The label made in the repository when it isn't there yet."""
    if gh_rest("GET", f"repos/{owner}/{name}/labels/{urllib.parse.quote(label_)}") is None:
        gh_rest("POST", f"repos/{owner}/{name}/labels", {"name": label_, "color": color, "description": about})


def issue_reports(owner: str, name: str, named: dict) -> list:
    """A row for each issue and game it is about, by the issue's state (main() keeps a game's best
    row). A fixed one shows the PC5 that was out when it was closed."""
    rows, after, by_number = [], None, games_by_issue()
    releases = published_releases(owner, name)
    while True:
        page = graphql("""query($owner: String!, $name: String!, $after: String) {
            repository(owner: $owner, name: $name) {
              issues(first: 100, after: $after, states: [OPEN, CLOSED], orderBy: {field: CREATED_AT, direction: ASC}) {
                pageInfo { hasNextPage endCursor }
                nodes { id number title url body state stateReason createdAt closedAt author { login }
                        labels(first: 20) { nodes { name } } comments(last: 100) { nodes { body createdAt author { login } } }
                        timelineItems(itemTypes: [LABELED_EVENT], last: 30) { nodes { ... on LabeledEvent { createdAt label { name } } } } }
              } } }""", owner=owner, name=name, after=after)["repository"]["issues"]
        for node in page["nodes"]:
            body = node["body"] or ""
            issue = {"number": node["number"], "title": node["title"], "body": body,
                     "labels": [label["name"].casefold() for label in node["labels"]["nodes"]]}
            fields = answers(body)
            shown = issue_shown(node["state"], node["stateReason"], issue["labels"])
            if shown is None:
                continue
            labelled = [e["createdAt"] for e in (node.get("timelineItems") or {}).get("nodes", [])
                        if e and (e.get("label") or {}).get("name", "").casefold() == FIX_LABEL]
            pc5 = re.match(r"\s*v?([0-9][0-9.]*)", fields.get("PC5 version", "")) or PC5_LINE.search(body)
            saw = first_line(fields.get("What PC5 saw", "")) or first_line(fields.get("What goes wrong", ""))
            if not saw and SAW_LINE.search(body):
                saw = SAW_LINE.search(body).group(1)
            # The owner's own words for the list, from their newest comment that has them.
            extra = {}
            for comment in node["comments"]["nodes"]:
                if (comment["author"] or {}).get("login", "").casefold() != owner.casefold():
                    continue
                for kind, text in OWNER_LINE.findall(comment["body"] or ""):
                    extra[kind.casefold()] = text
            for game in issue_games(issue, fields, named, by_number):
                game, edition = tidy_title(game)
                row = {
                    "told": True, "locked": True, "game": game, "shown": shown,
                    "pc5": pc5.group(1).rstrip(".") if pc5 else "", "edition": edition, "controller": "",
                    "settings": extra.get("settings", ""),
                    "notes": ("No reply: another copy or version may run. " + saw).strip() if shown == NEEDS_TESTING
                             else "This copy needs its store's app running (Steam, the Xbox app or another), which PC5 "
                                  "can't do: another copy of the game may run." if shown == NEEDS_STORE
                             else "It runs anti-cheat, which needs Windows' own kernel and can't run on the PS5, "
                                  "whichever copy." if shown == ANTI_CHEAT
                             else "It runs: the issue says what to set, or what is still wrong."
                             if shown == "Playable with issues"
                             else saw if shown != FIXED else "",
                    "created": node["createdAt"], "closed_at": node["closedAt"] or "",
                    "url": node["url"], "number": node["number"],
                    "author": (node["author"] or {}).get("login", "someone"), "date": node["createdAt"][:10],
                    "id": node["id"], "open": node["state"] == "OPEN",
                    "told_listed": any(LISTED_ALREADY in (c["body"] or "") for c in node["comments"]["nodes"]),
                    "labels": issue["labels"], "program": program_key(fields.get("Program", "")),
                    "fix_labelled": max(labelled) if labelled else "", "comments": node["comments"]["nodes"],
                }
                rows.append(row)
                if extra.get("notes"):
                    row["notes"] = extra["notes"]
                if re.fullmatch(r"(?:doesn'?t|does not) run|not working|unresolved", extra.get("status", "").strip(" .").casefold()):
                    row["shown"], row["owner_status"] = UNRESOLVED, True
                for name_ in issue["labels"]:
                    found = VERIFIED_LABEL.match(name_)
                    if found:
                        row["verified"] = found.group(1) or "yes"
                if extra.get("version"):
                    row["pc5"] = extra["version"].lstrip("vV")
                elif shown in (FIXED, "Playable with issues") and node["closedAt"]:
                    out = [version for published, version in releases if published <= node["closedAt"]]
                    if out:
                        row["pc5"] = out[-1]
            if shown == NEEDS_STORE and node["state"] == "OPEN":
                close_store_copy(node, owner, name)
            if shown == ANTI_CHEAT and node["state"] == "OPEN":
                close_anti_cheat(node, owner, name)
        if not page["pageInfo"]["hasNextPage"]:
            return rows
        after = page["pageInfo"]["endCursor"]


def close_store_copy(node: dict, owner: str, name: str) -> None:
    """An open issue labelled STORE: one comment saying why, and closed as not planned."""
    if not any(STORED in (c["body"] or "") for c in node["comments"]["nodes"]):
        body = "\n".join([
            STORED,
            "This copy of the game needs its store's app running (Steam, the Xbox app or another), and the PS5 can't run "
            "a store's app next to the game. PC5's Steam emulator stands in for Steam for most Steam copies, but this "
            "copy needs more than that. So I'm closing this. The "
            f"[game compatibility list](https://github.com/{owner}/{name}/wiki/Game-compatibility) shows the game as "
            "**copy needs its store's app**, not as a game that doesn't run.",
            "",
            "Another copy of the game may run. If you try one, please open a new issue with its log.",
        ])
        if graphql("""mutation($id: ID!, $body: String!) { addComment(input: {subjectId: $id, body: $body}) { clientMutationId } }""",
                   fatal=False, id=node["id"], body=body) is None:
            return
    if graphql("""mutation($id: ID!) { closeIssue(input: {issueId: $id, stateReason: NOT_PLANNED}) { issue { id } } }""",
               fatal=False, id=node["id"]) is not None:
        print(f"compatibility list: #{node['number']} needs its store's app: closed")


def close_anti_cheat(node: dict, owner: str, name: str) -> None:
    """An open issue labelled CHEAT_LABEL: one comment saying why, and closed as not planned."""
    if not any(CHEATED in (c["body"] or "") for c in node["comments"]["nodes"]):
        body = "\n".join([
            CHEATED,
            "This game runs anti-cheat (Easy Anti-Cheat, BattlEye or its own), which works as a driver inside Windows' own "
            "kernel. There's no Windows kernel on the PS5, so the game can't run in PC5, whichever copy it is. So I'm "
            f"closing this. The [game compatibility list](https://github.com/{owner}/{name}/wiki/Game-compatibility) shows "
            "the game as **anti-cheat: can't run**.",
        ])
        if graphql("""mutation($id: ID!, $body: String!) { addComment(input: {subjectId: $id, body: $body}) { clientMutationId } }""",
                   fatal=False, id=node["id"], body=body) is None:
            return
    if graphql("""mutation($id: ID!) { closeIssue(input: {issueId: $id, stateReason: NOT_PLANNED}) { issue { id } } }""",
               fatal=False, id=node["id"]) is not None:
        print(f"compatibility list: #{node['number']} runs anti-cheat: closed")


def store_label(owner: str, name: str) -> None:
    """The STORE, CHEAT_LABEL, FIX_LABEL and KNOWN_LABEL labels, made the first time, so they are there."""
    url = f"https://api.github.com/repos/{owner}/{name}/labels"
    headers = {"Authorization": f"Bearer {os.environ['GITHUB_TOKEN']}", "Accept": "application/vnd.github+json"}
    for label_name, color, about in ((STORE, "fbca04", STORE_ABOUT), (CHEAT_LABEL, "5319e7", CHEAT_ABOUT),
                                     (FIX_LABEL, "0e8a16", FIX_ABOUT), (KNOWN_LABEL, "b60205", KNOWN_ABOUT)):
        try:
            urllib.request.urlopen(urllib.request.Request(f"{url}/{urllib.parse.quote(label_name)}", headers=headers),
                                   timeout=60)
            continue
        except urllib.error.HTTPError as error:
            if error.code != 404:
                print(f"::warning::compatibility list: the '{label_name}' label couldn't be looked up ({error.code})")
                continue
        try:
            urllib.request.urlopen(urllib.request.Request(url, method="POST", headers=headers, data=json.dumps(
                {"name": label_name, "color": color, "description": about}).encode()), timeout=60)
            print(f"compatibility list: the '{label_name}' label made")
        except urllib.error.HTTPError as error:
            print(f"::warning::compatibility list: the '{label_name}' label couldn't be made ({error.code})")


def tidy_title(title: str, edition: str = "") -> tuple:
    """An automatic result's title as a game's name, and the build or version it names: PC5 sends the
    game folder's name when the program has no product name, and a folder named with dots or
    underscores for spaces reads "Aliens.Fireteam.Elite.2" or "BioGun.Build.16983839". Those become
    "Aliens Fireteam Elite 2" and ("BioGun", "Build 16983839"); a name with spaces stays as it is, and
    so does one dot before a lowercase word ("BeamNG.drive"). ".exe" and a tag after the name go."""
    name = re.sub(r"\.exe$", "", title.strip(), flags=re.I)
    name = untagged(re.sub(r"^xPC\d*[ _]+", "", name))   # a pack's "xPC4_Game_v1.2"
    seps = re.findall(r"[._](.)", name)
    dotted = " " not in name and re.search(r"[A-Za-z0-9][._][A-Za-z0-9]", name) and not (len(seps) == 1 and seps[0].islower())
    if dotted:   # a release's tag after the name ("Game.v1.2-GROUP"): not the game's
        name = re.sub(r"(?<=[A-Za-z0-9])-[A-Za-z0-9]+$", "", name)
    if dotted:
        name = re.sub(r"(?<=[A-Za-z])\.(?=\d+\.\d)", " ", name)   # "Game.1.2.3": the version keeps its dots
        name = re.sub(r"[._](?!\d+(?:\.\d+)*$)|(?<=[A-Za-z])[._](?=\d+$)", " ", name)
        name = untagged(re.sub(r"\s+", " ", name).strip())   # "over.the.hill.v2026.11.24.ALL.DLC"
    found = (re.search(r"\s*\((build[\s._-]*\d+)[^()]*\)\s*$", name, re.I)   # "(Build 3670, Release)"
             or re.search(r"\s+(build[\s._-]*\d+|\d{6,})\s*$", name, re.I))
    if found and name[:found.start()].strip():
        build = "Build " + re.sub(r"\D", "", found.group(1))
        name = name[:found.start()].strip()
        if build.casefold() not in edition.casefold():
            edition = ", ".join(part for part in (edition.strip(), build) if part)
    name, edition = name_and_version(name, edition)
    name = re.sub(r"\s+", " ", name).strip() or title.strip()
    name = " ".join(capitalised(word, first=not i) for i, word in enumerate(name.split(" ")))
    return game_names().get(game_key(name)) or game_names().get(game_key(title)) or name, edition


def untagged(name: str) -> str:
    """A name without a copy's tags after it: "[FitGirl Repack]", "on Steam", "ALL DLC", "-win-x64"."""
    before = None
    while before != name:
        before = name
        name = re.sub(r"\s*\[[^\]]*\]$|\s+on Steam$|\s+ALL DLCs?$|\s+(?:\w+\s+)?Repack$|-win(?:32|64)?(?:-x(?:64|86))?$",
                      "", name, flags=re.I).strip()
    return name


SMALL_WORDS = {"a", "an", "and", "as", "at", "by", "for", "from", "in", "into", "of", "on", "or", "the", "to",
               "vs", "with", "x"}


def capitalised(word: str, first: bool = False) -> str:
    """A word written all in lowercase with a capital: "clone hero" reads "Clone Hero", "Mina the
    hollower" "Mina the Hollower"; a small word ("of", "the") stays as it is unless first, and a
    word with a capital already ("BeamNG.drive", "DiRT") is the name's own way of writing it."""
    letters = re.sub(r"[^A-Za-z]", "", word)
    if not letters or not letters.islower() or (not first and word in SMALL_WORDS) or "." in word:
        return word
    at = next(i for i, c in enumerate(word) if c.isalnum())
    if not word[at].isalpha():
        return word   # "4am", "90s", "3d": the way it is written
    if letters in NUMERALS:
        return word.upper()   # "iv" is IV
    return word[:at] + word[at].upper() + word[at + 1:]


GAME_NAMES = Path(__file__).with_name("game-names.txt")
_game_names = None


def game_names() -> dict:
    """game-names.txt: the name to show for a game named otherwise, by game_key of that name."""
    global _game_names
    if _game_names is None:
        _game_names = {}
        for line in GAME_NAMES.read_text(encoding="utf-8").splitlines() if GAME_NAMES.exists() else []:
            if line.lstrip().startswith("#") or " = " not in line:
                continue
            wrong, right = (part.strip() for part in line.split(" = ", 1))
            if wrong and right:
                _game_names[game_key(wrong)] = right
    return _game_names


def auto_results() -> dict:
    """PC5's results server's counts, by game_key of the game's title: {} when it can't be reached."""
    try:
        request = urllib.request.Request(RESULTS_URL, headers={"User-Agent": "pc5-compatibility-list"})
        with urllib.request.urlopen(request, timeout=30) as response:
            games = json.load(response).get("games", [])
    except Exception as error:   # noqa: BLE001: the list is made without them
        print(f"::warning::compatibility list: no automatic results ({error})")
        return {}
    found = {}
    for game in games:
        title, version = tidy_title(game.get("title") or "")
        if not title or not int(game.get("boots") or 0):
            continue
        known = found.get(game_key(title))
        if known:   # the same game under two of PC5's ids: counted together
            for key in ("playable", "menu", "boots", "failing", "builds", "linked_playable"):
                known[key] = int(known.get(key) or 0) + int(game.get(key) or 0)
            for key in ("last", "playable_last", "linked_playable_last"):
                known[key] = max(int(known.get(key) or 0), int(game.get(key) or 0))
        else:
            found[game_key(title)] = dict(game, title=title, version=version)
    return found


def auto_text(game: dict) -> str:
    """ "Auto: played on 5 consoles, menu on 7, starts on 9" (each count includes the ones before)."""
    parts = []
    for key, words in (("playable", "played on"), ("menu", "menu on"), ("boots", "starts on")):
        n = int(game.get(key) or 0)
        if n and not (parts and n == int(game.get("playable" if key == "menu" else "menu") or 0)):
            parts.append(f"{words} {n} console{'s' * (n != 1)}")
    builds = int(game.get("builds") or 0)
    if parts and builds > 1:   # copies or versions of it, by the program's first 4 MiB and the folder's size
        parts.append(f"{builds} builds")
    return "Auto: " + ", ".join(parts) if parts else "Auto"


def auto_rows(rows: list, results: dict) -> list:
    """The automatic results put on the rows of the games they name (row["auto"]), and a row for each
    game only they name."""
    for row in rows:
        found = results.pop(game_key(row["game"]), None)
        if found:
            row["auto"] = found
            if row.get("owner_status"):
                continue
            # played on a console (about 10 minutes of play): it runs. Only a console linked to its
            # player's GitHub account changes an issue's or a report's status so; any console moves a
            # game that needs testing on to working (the automatic steps: started, then 10 minutes).
            if int(found.get("linked_playable") or 0) and row["shown"] in PLAYED_OVER:
                row["was"], row["shown"] = row["shown"], "Works perfectly"
                row["pc5"] = found.get("linked_playable_on") or found.get("playable_on") or row["pc5"]
            elif int(found.get("playable") or 0) and row["shown"] == NEEDS_TESTING:
                row["was"], row["shown"] = row["shown"], "Works perfectly"
                row["pc5"] = found.get("playable_on") or row["pc5"]
    made = []
    for game in results.values():
        # played on a console: it works; only started or reached its menu: nobody has played it yet
        shown = "Works perfectly" if int(game.get("playable") or 0) else NEEDS_TESTING
        made.append({
            "told": True, "locked": True, "auto_only": True, "game": game["title"], "shown": shown, "pc5": game.get("playable_on") or "",
            "edition": game.get("version") or "", "controller": "", "settings": "", "notes": "", "url": "",
            "number": None, "author": "", "date": time.strftime("%Y-%m-%d", time.gmtime(int(game.get("last") or 0))), "auto": game,
        })
    return made


def label(shown: str) -> str:
    """The table's mark for a result, or for one being looked at."""
    return RESULTS.get(shown, shown)


def linked_issue(owner: str, name: str, text: str):
    """The issue (not a pull request) of this repository that text names, as #61, 61 or its
    link: its number, url, state, stateReason and label names; None when there is none."""
    found = re.search(rf"(?:github\.com/{re.escape(owner)}/{re.escape(name)}/issues/|#|^\s*)(\d+)\b", text, re.I)
    if not found:
        return None
    data = graphql("""query($owner: String!, $name: String!, $number: Int!) {
        repository(owner: $owner, name: $name) {
          issueOrPullRequest(number: $number) {
            __typename
            ... on Issue { number url state stateReason labels(first: 20) { nodes { name } } }
          } } }""", fatal=False, owner=owner, name=name, number=int(found.group(1)))
    if data is None:
        return UNKNOWN
    node = data["repository"]["issueOrPullRequest"]
    if not node or node["__typename"] != "Issue":
        return None
    return {"number": node["number"], "url": node["url"], "state": node["state"], "stateReason": node["stateReason"],
            "labels": [label["name"].casefold() for label in node["labels"]["nodes"]]}


GENERIC_PROGRAMS = re.compile(r"^(?:game|launcher|start|play|setup|main|app|client|run|bin|engine|unityplayer|"
                              r"default|program|eboot|steam|gog|epic|python|pythonw|java|javaw|node|win-shipping|shipping|"
                              r"emulator|retroarch|dosbox|scummvm)(?:[-_ ]?(?:win)?(?:32|64|x64|x86))?$")


def program_key(text: str) -> str:
    """An issue's "Program" field as a key: the program's own name, lower case, no folder or
    ".exe" ("Elliot-Win64-Shipping.exe" is "elliot-win64-shipping"); "" for a name many games
    share (Game.exe, Launcher.exe), which says nothing about which game it is."""
    name = (text.strip().splitlines() or [""])[0].strip().strip("`").replace("\\", "/").rsplit("/", 1)[-1].casefold()
    name = re.sub(r"\.exe$", "", name)
    return "" if len(name) < 4 or GENERIC_PROGRAMS.match(name) else name


def same_program(issues: list) -> None:
    """Issues about one program under different names ("The Adventures-v1.1.0" and "The Adventures
    of Elliot The Millennium Tales", both Elliot-Win64-Shipping.exe) are one game: a later one
    whose name is the start of the oldest one's (or the other way round) takes the oldest issue's
    name, so they share its row. Names that don't overlap stay apart: an emulator or engine runs
    many games under one program name."""
    by_program = {}
    for row in issues:
        if row.get("program"):
            by_program.setdefault(row["program"], []).append(row)
    for group in by_program.values():
        if len({game_key(r["game"]) for r in group}) < 2:
            continue
        first = min(group, key=lambda r: r["created"])
        key = game_key(first["game"])
        for row in group:
            own = game_key(row["game"])
            if own != key and (key.startswith(own) or own.startswith(key)):
                row["game"], row["edition"] = first["game"], row["edition"] or first["edition"]


def menu_since(row: dict, found) -> bool:
    """An issue closed as not running (not anti-cheat: that is the game itself) whose game consoles
    have reached the menu of since it was closed: a newer PC5 gets further, so it needs testing."""
    if (row["shown"] != UNRESOLVED or row.get("owner_status") or not found or not row.get("closed_at")
            or not int(found.get("menu") or 0)):
        return False
    closed = calendar.timegm(time.strptime(row["closed_at"][:19], "%Y-%m-%dT%H:%M:%S"))
    return int(found.get("last") or 0) > closed


def by_shown(group: list) -> list:
    """A game's reports and issues, best first (SHOWN's order), the newest of equals first."""
    return sorted(sorted(group, key=lambda r: r["created"], reverse=True), key=lambda r: SHOWN.index(r["shown"]))


def closed_before(row: dict, rows: list) -> list:
    """The other issues about row's game closed as unable to run (CANT_RUN) before row was opened."""
    key = game_key(row["game"])
    return [r for r in rows if r.get("number") != row.get("number") and r["shown"] in CANT_RUN
            and r.get("closed_at") and r["closed_at"] <= row["created"] and game_key(r["game"]) == key]


def best_row(group: list) -> dict:
    """A game's row: the best said of it. An issue still open about a game an earlier issue was
    closed about as unable to run doesn't make it being looked at: the newest such earlier issue
    keeps the row, and main() names the open one beside it."""
    owned = [r for r in group if r.get("owner_status")]   # the owner's "List status:" line
    if owned:
        return owned[0]
    best = by_shown(group)[0]
    if best["shown"] == LOOKED_AT:
        earlier = closed_before(best, group)
        if earlier:
            return max(earlier, key=lambda r: r["closed_at"])
    return best


def to_label(issues: list) -> list:
    """The open issues to label KNOWN_LABEL: being looked at, about a game an earlier issue was
    closed about as unable to run, and not labelled so yet (an issue naming two games once)."""
    rows, seen = [], set()
    for row in issues:
        if (row["shown"] == LOOKED_AT and KNOWN_LABEL not in row.get("labels", ()) and row["number"] not in seen
                and closed_before(row, issues)):
            seen.add(row["number"])
            rows.append(row)
    return rows


def label_known(issue: dict, owner: str, name: str) -> bool:
    """KNOWN_LABEL on an issue (store_label made it): True when it is on."""
    url = f"https://api.github.com/repos/{owner}/{name}/issues/{issue['number']}/labels"
    headers = {"Authorization": f"Bearer {os.environ['GITHUB_TOKEN']}", "Accept": "application/vnd.github+json"}
    try:
        urllib.request.urlopen(urllib.request.Request(url, method="POST", headers=headers, data=json.dumps(
            {"labels": [KNOWN_LABEL]}).encode()), timeout=60)
    except (urllib.error.URLError, OSError) as error:
        print(f"::warning::compatibility list: #{issue['number']} couldn't be labelled '{KNOWN_LABEL}' "
              f"({getattr(error, 'code', error)})")
        return False
    print(f"compatibility list: #{issue['number']} labelled '{KNOWN_LABEL}': an earlier issue closed its game")
    return True


def tell_issue(issue: dict, reports: list, owner: str, name: str) -> int:
    """One comment on an open issue whose game reports list: what each says. 1 when made."""
    shown = [r for r in sorted(reports, key=lambda r: (SHOWN.index(r["shown"]), r["date"])) if r["shown"] in RESULTS]
    if not shown:
        return 0
    whose = "a player's report" if len(shown) == 1 else "players' reports"
    lines = [
        LISTED_ALREADY,
        f"**{issue['game']}** is in the [game compatibility list](https://github.com/{owner}/{name}/wiki/"
        f"Game-compatibility) already, from {whose}:",
        "",
    ]
    for r in shown[:5]:
        about = [f"PC5 {r['pc5']}" if r["pc5"] else "", r["edition"], r["controller"]]
        lines.append(f"- {label(r['shown'])}: " + " · ".join(cell(a, 60) for a in about if a)
                     + (f". Settings that helped: {cell(r['settings'], 400)}" if r["settings"] else "")
                     + (f". Notes: {cell(r['notes'], 300)}" if r["notes"] else "")
                     + f" ([#{r['number']}]({r['url']}) by {r['author']})")
    lines += ["", "What helped there may help here too. Please say here if it does; if not, this issue goes on with your log."]
    if graphql("""mutation($id: ID!, $body: String!) { addComment(input: {subjectId: $id, body: $body}) {
            commentEdge { node { id } } } }""", fatal=False, id=issue["id"], body="\n".join(lines)) is None:
        return 0
    print(f"compatibility list: issue #{issue['number']} told what {len(shown)} report(s) say")
    return 1


def tell_listed(report: dict, owner: str, name: str) -> int:
    """One comment on a report now in the list, with how it shows there: 1 when made."""
    how = label(report["shown"])
    body = "\n".join([
        LISTED,
        f"Thanks for the report! **{report['game']}** is now in the [game compatibility list]"
        f"(https://github.com/{owner}/{name}/wiki/Game-compatibility) as **{how}**.",
        "",
        "If it runs differently with a newer PC5 or other settings, post a new report, so the list stays up to date.",
    ])
    if graphql("""mutation($id: ID!, $body: String!) { addDiscussionComment(input: {discussionId: $id, body: $body}) {
            comment { id } } }""", fatal=False, id=report["id"], body=body) is None:
        return 0
    print(f"compatibility list: #{report['number']} told it is in the list")
    return 1


def needs_issue(discussion: dict, owner: str, name: str, asked: bool) -> None:
    """A report that a game doesn't run, without an issue: said once, and closed. A failure here
    is a warning: the list is still made."""
    if not asked and not discussion["locked"]:
        body = "\n".join([
            MARK,
            "Thanks for the report! A game that doesn't start or isn't playable is listed by its issue, with its "
            "log, so the cause can be found: it could be the game, its copy, a setting or PC5. This report is "
            "closed.",
            "",
            f"Open an [issue](https://github.com/{owner}/{name}/issues/new/choose) and attach the game's zip "
            "from `/data/prospero-win/logs/` (PC5's **Report on GitHub** writes it for you). The game is then "
            "listed as being looked at, then as working perfectly or unresolved, as the issue is closed.",
        ])
        if graphql("""mutation($id: ID!, $body: String!) { addDiscussionComment(input: {discussionId: $id, body: $body}) {
                comment { id } } }""", fatal=False, id=discussion["id"], body=body) is not None:
            print(f"compatibility list: #{discussion['number']} has no issue: asked for one")
    if not discussion["closed"] and graphql(
            """mutation($id: ID!) { closeDiscussion(input: {discussionId: $id, reason: OUTDATED}) { discussion { id } } }""",
            fatal=False, id=discussion["id"]) is not None:
        print(f"compatibility list: #{discussion['number']} has no issue: closed")


def publish(owner: str, name: str, page: str) -> None:
    """The page as the wiki's Game-compatibility.md, pushed when it changed."""
    token = os.environ["GITHUB_TOKEN"]
    with tempfile.TemporaryDirectory() as work:
        wiki = Path(work) / "wiki"
        subprocess.run(["git", "clone", "-q", "--depth", "1",
                        f"https://x-access-token:{token}@github.com/{owner}/{name}.wiki.git", str(wiki)], check=True)
        target = wiki / "Game-compatibility.md"
        if target.is_file() and target.read_text() == page:
            print("compatibility list: the wiki page is up to date")
            return
        target.write_text(page)
        git = ["git", "-C", str(wiki), "-c", "user.name=github-actions[bot]",
               "-c", "user.email=41898282+github-actions[bot]@users.noreply.github.com"]
        subprocess.run(git + ["add", "Game-compatibility.md"], check=True)
        subprocess.run(git + ["commit", "-q", "-m", "Game compatibility list from the reports"], check=True)
        subprocess.run(git + ["push", "-q", "origin", "HEAD"], check=True)
        print("compatibility list: the wiki page is updated")

if __name__ == "__main__":
    try:
        sys.exit(main())
    except Exception as error:   # shown on the run's page as an annotation
        import traceback
        print("::error::compatibility list: " + " | ".join(traceback.format_exception(error))[-900:].replace("\n", " "))
        raise
