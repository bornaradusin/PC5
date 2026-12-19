#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The issue Actions' scripts without GitHub (.github/scripts): they load."""
import os
import sys
from pathlib import Path

os.environ.setdefault("GITHUB_TOKEN", "test")
sys.dont_write_bytecode = True   # no __pycache__ beside the scripts
sys.path.insert(0, str(Path(__file__).resolve().parent.parent / ".github" / "scripts"))
import compatibility_list   # noqa: E402
import no_reply     # noqa: E402

def issue(number, shown, created, closed="", game="BeamNG.drive", notes=""):
    return {"number": number, "game": game, "shown": shown, "created": created, "closed_at": closed,
            "url": f"https://github.com/o/r/issues/{number}", "notes": notes, "id": f"I{number}",
            "open": not closed, "labels": []}


def closed_before_keeps_the_row() -> None:
    c = compatibility_list
    old = issue(132, c.UNRESOLVED, "2026-10-20T00:00:00Z", "2026-10-28T00:00:00Z", notes="Chromium starts programs")
    new = issue(714, c.LOOKED_AT, "2026-11-17T00:00:00Z")
    # The earlier verdict keeps the row while the new issue is open; the new one is named beside it.
    assert c.best_row([new, old]) is old and c.closed_before(new, [new, old]) == [old]
    # Not for another game, nor for an issue closed only after the open one was opened.
    other = issue(9, c.UNRESOLVED, "2026-10-01T00:00:00Z", "2026-10-02T00:00:00Z", game="GoreBox")
    later = issue(800, c.UNRESOLVED, "2026-11-17T00:00:00Z", "2026-11-18T00:00:00Z")
    assert c.closed_before(new, [new, other, later]) == [] and c.best_row([new, other]) is new
    # Copy-specific or open-ended verdicts don't hold it back: another copy may run.
    store = issue(50, c.NEEDS_STORE, "2026-10-01T00:00:00Z", "2026-10-02T00:00:00Z")
    nobody = issue(51, c.NEEDS_TESTING, "2026-10-01T00:00:00Z", "2026-10-02T00:00:00Z")
    assert c.best_row([new, store, nobody]) is new
    # A fix that's out, or a player's report that it runs, still wins.
    ready = issue(715, c.FIX_READY, "2026-11-17T00:00:00Z")
    works = {"number": 3, "game": "BeamNG.drive", "shown": "Works perfectly", "created": "2026-11-01T00:00:00Z", "votes": 0}
    assert c.best_row([ready, old]) is ready and c.best_row([new, old, works]) is works
    # Anti-cheat holds it back too; of two earlier ones, the newest closed keeps the row.
    cheat = issue(140, c.ANTI_CHEAT, "2026-10-21T00:00:00Z", "2026-11-01T00:00:00Z")
    assert c.best_row([new, old, cheat]) is cheat
    # The row keeps the earlier issue's notes, and names the open one beside it as main() does.
    rest = [r for r in c.by_shown([new, old]) if r is not c.best_row([new, old])]
    assert c.best_row([new, old])["notes"] == "Chromium starts programs" and rest == [new]

    # The new issue is labelled, once, with no comment; not one with a fix out, nor one labelled already.
    second_game = dict(new, game="BeamNG.drive")   # the same issue's row for another game it names
    assert c.to_label([new, old, second_game, ready]) == [new]
    assert c.to_label([dict(new, labels=[c.KNOWN_LABEL]), old]) == [] and c.to_label([new, store]) == []
    sent, real = [], c.urllib.request.urlopen
    c.urllib.request.urlopen = lambda request, timeout=0: sent.append(request)
    assert c.label_known(new, "o", "r") and len(sent) == 1
    assert sent[0].full_url == "https://api.github.com/repos/o/r/issues/714/labels" and sent[0].get_method() == "POST"
    assert c.json.loads(sent[0].data) == {"labels": [c.KNOWN_LABEL]} and len(c.KNOWN_ABOUT) <= 100

    def refused(request, timeout=0):
        raise c.urllib.error.HTTPError(request.full_url, 403, "no", {}, None)
    c.urllib.request.urlopen = refused
    assert not c.label_known(new, "o", "r")   # a warning, and labelled on the next run
    c.urllib.request.urlopen = real


def name_splits_from_its_version() -> None:
    split = compatibility_list.name_and_version
    # A version after the name goes to "Store and version" (#973), beside what the report says there.
    assert split("ScummVM 2026.4.0") == ("ScummVM", "2026.4.0")
    assert split("Mina the Hollower v1.06", "Steam") == ("Mina the Hollower", "Steam, v1.06")
    assert split("Mina the Hollower v1.06", "GOG v1.06") == ("Mina the Hollower", "GOG v1.06")
    # A number that is part of the name stays: no dot in it, or nothing before it.
    assert split("Gears of War 4") == ("Gears of War 4", "") and split("1.5") == ("1.5", "")
    assert split("Castle in the Darkness v527685") == ("Castle in the Darkness", "v527685")
    assert split("Fear & Hunger Ver.1.4.1") == ("Fear & Hunger", "Ver.1.4.1")
    assert split("CLAW-1.4.5.4") == ("CLAW", "1.4.5.4") and split("MMW-64") == ("MMW-64", "")
    # An automatic result's folder name reads as a game's name, its build or version beside it.
    tidy = compatibility_list.tidy_title
    assert tidy("Aliens.Fireteam.Elite.2") == ("Aliens Fireteam Elite 2", "")
    assert tidy("BioGun.Build.16983839") == ("BioGun", "Build 16983839")
    assert tidy("Mina.the.Hollower.1.06") == ("Mina the Hollower", "1.06")
    assert tidy("BioGun.v1.7.0.0") == ("BioGun", "v1.7.0.0") and tidy("Half-Life.2", "Steam") == ("Half-Life 2", "Steam")
    assert tidy("BeamNG.drive") == ("BeamNG.drive", "") and tidy("CONSTANCE.exe") == ("CONSTANCE", "")
    assert tidy("Sumerian.Six.v1.0.3-P2P") == ("Sumerian Six", "v1.0.3") and tidy("Half-Life.2") == ("Half-Life 2", "")
    assert tidy("DiRT 3 - Complete Edition") == ("DiRT 3 - Complete Edition", "") and tidy("Zenonia") == ("Zenonia", "")


def names_are_cleaned() -> None:
    tidy = compatibility_list.tidy_title
    # A copy's tags and a pack's prefix go, a version or build to its own column.
    assert tidy("The Berlin Apartment [FitGirl Repack]") == ("The Berlin Apartment", "")
    assert tidy("Well Dweller on Steam") == ("Well Dweller", "")
    assert tidy("over.the.hill.v2026.11.24.ALL.DLC") == ("Over the Hill", "v2026 11 24")
    assert tidy("Riverfront Rumble-win32-x64") == ("Riverfront Rumble", "")
    assert tidy("BaWang HD-2D-0.3.5-win-x64") == ("BaWang HD-2D", "0.3.5")
    assert tidy("xPC4_Minecraft Dungeons_v1.17") == ("Minecraft Dungeons", "v1.17")
    assert tidy("No Rest for the Wicked.v28175") == ("No Rest for the Wicked", "v28175")
    assert tidy("Big Ambitions \u2013 v1.0 (Build 3670, Release)") == ("Big Ambitions", "Build 3670, v1.0")
    assert tidy("Bodycam.25505592[by etiska]") == ("Bodycam", "Build 25505592")
    # A word written all in lowercase gets its capital; small words, numbers and the name's own
    # way of writing it stay.
    assert tidy("Mina the hollower")[0] == "Mina the Hollower" and tidy("clone hero")[0] == "Clone Hero"
    assert tidy("Super street fighter iv arcade edition")[0] == "Super Street Fighter IV Arcade Edition"
    assert tidy("4am")[0] == "4am" and tidy("BeamNG.drive")[0] == "BeamNG.drive" and tidy("DOOMBLADE")[0] == "DOOMBLADE"
    # game-names.txt: a short, joined-up or misspelt name reads as the game's, and its reports are one row.
    assert tidy("GTAV")[0] == tidy("gta v")[0] == "Grand Theft Auto V"
    assert tidy("StateOfDecay2")[0] == "State of Decay 2" and tidy("forza horzion 6")[0] == "Forza Horizon 6"
    assert tidy("xPC1 DiabloII")[0] == "Diablo II" and tidy("Kofmlv2.exe")[0] == "The King of Fighters Memorial LV2"
    for line in compatibility_list.GAME_NAMES.read_text(encoding="utf-8").splitlines():
        if " = " in line and not line.startswith("#"):
            right = line.split(" = ", 1)[1].strip()
            assert tidy(right)[0] == right, f"game-names.txt: {right} isn't kept as it is"
    # A heading further down that starts with a form's label isn't its answer (#915, #943).
    fields = compatibility_list.answers("### Game\n\nResident Evil Requiem\n\n### Game & System Info\n- **Game:** x\n"
                                        "### Game build\nMatches Steam's\n")
    assert fields["Game"] == "Resident Evil Requiem"
    assert compatibility_list.answers("### Game\n\n_No response_\n\n### Game: Tunic\n")["Game"] == "Tunic"


def played_results_win() -> None:
    # PC5's automatic results: a game played on a console works, whatever its issue said; one only
    # started needs testing; a player's "playable with issues" stays; a game no one reported gets a row.
    c = compatibility_list
    rows = [{"game": "Spelunky 2", "shown": c.NEEDS_TESTING, "pc5": "2.6.2"},
            {"game": "Foo", "shown": c.UNRESOLVED, "pc5": "2.3"},
            {"game": "Bar", "shown": "Playable with issues", "pc5": "2.5"}]
    found = {c.game_key(t): dict(title=t, playable=p, menu=1, boots=2, playable_on="2.6.3", last=1797700000)
             for t, p in (("Spelunky 2", 2), ("Foo", 0), ("Bar", 1), ("New One", 1), ("Menu Only", 0))}
    made = {r["game"]: r for r in c.auto_rows(rows, found)}
    assert rows[0]["shown"] == "Works perfectly" and rows[0]["was"] == c.NEEDS_TESTING and rows[0]["pc5"] == "2.6.3"
    assert rows[1]["shown"] == c.UNRESOLVED and "was" not in rows[1]
    assert rows[2]["shown"] == "Playable with issues"
    assert made["New One"]["shown"] == "Works perfectly" and made["New One"]["auto_only"]
    assert made["Menu Only"]["shown"] == c.NEEDS_TESTING


def unresolved_needs_its_label() -> None:
    # Closed as not planned: listed by its label; without one (a request, a question) not listed.
    shown = compatibility_list.issue_shown
    c = compatibility_list
    assert shown("CLOSED", "NOT_PLANNED", []) is None
    assert shown("CLOSED", "NOT_PLANNED", ["doesn't run"]) == c.UNRESOLVED
    assert shown("CLOSED", "COMPLETED", ["wontfix"]) == c.UNRESOLVED
    assert shown("CLOSED", "NOT_PLANNED", ["needs testing"]) == c.NEEDS_TESTING
    assert shown("CLOSED", "NOT_PLANNED", ["anti-cheat"]) == c.ANTI_CHEAT
    assert shown("CLOSED", "NOT_PLANNED", ["needs store app"]) == c.NEEDS_STORE
    assert shown("CLOSED", "NOT_PLANNED", ["playable with issues"]) == "Playable with issues"
    assert shown("CLOSED", "COMPLETED", []) == c.FIXED and shown("CLOSED", "DUPLICATE", []) is None
    assert shown("OPEN", None, ["fix ready"]) == c.FIX_READY and shown("OPEN", None, []) == c.LOOKED_AT


def fix_ready_closes_once_played() -> None:
    # A fix-ready issue closes as fixed once a console played its game after the label, unless the
    # reporter said something since, or it was closed so once already.
    fixed = compatibility_list.fixed_by_results
    at = "2026-12-10T12:00:00Z"
    after = 1797000000   # 2026-12-13
    before = 1796000000  # 2026-12-01
    owner = "bornaradusin"
    me = {"body": "Fixed in test13, try it", "createdAt": "2026-12-11T00:00:00Z", "author": {"login": owner}}
    them = {"body": "still crashes", "createdAt": "2026-12-11T00:00:00Z", "author": {"login": "player"}}
    old = {"body": "log", "createdAt": "2026-12-01T00:00:00Z", "author": {"login": "player"}}
    once = {"body": compatibility_list.AUTO_FIXED_MARK, "createdAt": "2026-12-12T00:00:00Z", "author": {"login": "github-actions"}}
    assert fixed(at, after, [old, me], owner)
    assert not fixed(at, before, [old, me], owner)
    assert not fixed(at, 0, [], owner) and not fixed("", after, [], owner)
    assert not fixed(at, after, [old, them], owner)
    assert not fixed(at, after, [once], owner)
    # A reply opens it again, without "fixed (automatic)" and "fix ready"; the maintainer's doesn't.
    issue = {"state": "closed", "labels": [{"name": "fixed (automatic)"}, {"name": "fix ready"}]}
    assert no_reply.reopened_by(issue, {"login": "player", "type": "User"}, owner) == ["fixed (automatic)", "fix ready"]
    assert no_reply.reopened_by(issue, {"login": owner, "type": "User"}, owner) == []
    assert no_reply.reopened_by({"state": "closed", "labels": [{"name": "needs testing"}]},
                                {"login": "player", "type": "User"}, owner) == ["needs testing"]


def main() -> int:
    assert callable(compatibility_list.issue_reports) and "keep open" in no_reply.KEEP
    closed_before_keeps_the_row()
    name_splits_from_its_version()
    names_are_cleaned()
    played_results_win()
    unresolved_needs_its_label()
    fix_ready_closes_once_played()
    print("GitHub scripts passed: they load; an earlier issue that closed a game keeps its row, the new one is "
          "labelled; a version after a game's name goes to its own column; names are cleaned; a game a console played shows as working; "
          "unresolved only by its label; a fix-ready issue closes once a console played its game")
    return 0

if __name__ == "__main__":
    sys.exit(main())
