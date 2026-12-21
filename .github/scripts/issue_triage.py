#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What the issue Actions share about a player's issue: the game it is about, the open issue about
the same game it duplicates, what goes on that issue from the duplicate, and whether it has a log.

- Duplicates (linked_check.py when an issue opens, auto_issues.py for two made at once): a player's
  issue about a game that already has an open issue (the same game by game_key, game-names.txt's
  names included, or the same results server key) is closed as a duplicate with a short note, and
  its details (PC5 version, firmware, program, what goes wrong, its log's link) go on the open one
  as one comment ("Also seen by another player"). Issues by the repository's own people (owner,
  members, collaborators) and bots are never closed so.
- No log (linked_check.py when an issue opens, no_reply.py after): an issue without a log (no file
  attached, no log PC5 put in it, no whole log a console sent) gets one comment asking for it, with
  how to get it from PC5, and the NEEDS_LOG label. Its author's reply takes the label off (and opens
  it again when no_reply.py closed it); no reply in no_reply.WAIT (the time an issue waits on its
  reporter before it is closed): closed as not planned, politely.
"""
import json
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import compatibility_list as listing   # noqa: E402  the same names and reading of an issue's game

APP = "pc5-reports"                         # the GitHub App PC5 opens issues with
TRUSTED = {"OWNER", "MEMBER", "COLLABORATOR"}
SUMMARY_TITLE = "PC5 automatic reports"
ALSO_SEEN = "<!-- pc5-also-seen: {} -->"   # on the open issue, for the duplicate's number: once
NEEDS_LOG = "needs log"
NEEDS_LOG_ABOUT = "Waiting for the game's log from the reporter"   # 100 at most
NUDGE_MARK = "<!-- pc5-needs-log -->"
NUDGE_CLOSED_MARK = "<!-- pc5-needs-log-closed -->"
NOT_A_GAME = {"notknown", "agame", "nogame", "unknown", "noresponse"}   # a field left as PC5 or the form fills it

ATTACHMENT = re.compile(r"https://github\.com/(?:user-attachments/files/\d+/|[\w.-]+/[\w.-]+/files/\d+/)[^\s)\]\"'<>]+", re.I)
LOG_LINK = re.compile(r"https://[\w.-]+/v1/log/\d+/[0-9a-f]{32}\.log")
LOG_BLOCK = re.compile(r"<summary>(?:The end of the log|The log)</summary>\s*```\s*\S", re.I)
FULL_LOG = "<!-- pc5-auto-full-log:"
MARKS = (re.compile(r"<!-- pc5-auto: (\{.*?\}) -->"), re.compile(r"<!-- pc5-report: (\{.*?\}) -->"))
OLD_WORKER = re.compile(r"<!-- pc5-results: (\S+) -->")

NUDGE = f"""Thanks for the report. Could you add the log? Without it the cause is hard to find.

To get it from PC5: turn on **Settings › Network › Web page**, open the address it shows on a phone or PC, go to **Logs**, download the game's newest zip (or `…_launcher.zip` for PC5 itself) and drag it into a comment here.

If there's no reply within 2 days, this issue is closed for now. Replying opens it again.

{NUDGE_MARK}"""
NUDGE_CLOSE = f"""Closing for now, as there's no log yet. Reply here with the log and this opens again.

{NUDGE_CLOSED_MARK}"""


def by_pc5(item: dict) -> bool:
    return ((item.get("performed_via_github_app") or {}).get("slug") or "") == APP


def trusted(issue: dict) -> bool:
    """The repository's own people, and bots: their issues are never closed by the triage."""
    user = issue.get("user") or {}
    return (issue.get("author_association") in TRUSTED or user.get("type") == "Bot"
            or user.get("login", "").endswith("[bot]"))


def issue_keys(issue: dict, named=None) -> set:
    """The games an issue is about: game_key of each name (game-names.txt's name for it), and
    ("server", key) for the results server's key its marks name."""
    body = issue.get("body") or ""
    keys = set()
    found = {"number": issue["number"], "body": body, "labels": []}
    for game in listing.issue_games(found, listing.answers(body), {}, named or {}):
        key = listing.game_key(listing.tidy_title(game)[0])
        if key and key not in NOT_A_GAME:
            keys.add(key)
    for mark in MARKS:
        found_mark = mark.search(body)
        if found_mark:
            try:
                game = json.loads(found_mark.group(1)).get("game")
            except ValueError:
                game = ""
            if game:
                keys.add(("server", game))
    old = OLD_WORKER.search(body)
    if old:
        keys.add(("server", old.group(1)))
    return keys


def original_of(issue: dict, open_issues: list, named=None):
    """The oldest open issue, opened before this one, about a game this one is about; None for none."""
    keys = issue_keys(issue, named)
    if not keys:
        return None
    homes = [other for other in open_issues
             if other["number"] < issue["number"] and other.get("state", "open") == "open"
             and "pull_request" not in other and other.get("title") != SUMMARY_TITLE
             and keys & issue_keys(other, named)]
    return min(homes, key=lambda other: other["number"]) if homes else None


def log_links(text: str) -> list:
    """Files attached on GitHub and log links of PC5's results server, in order, each once."""
    seen = []
    for found in ATTACHMENT.findall(text or "") + LOG_LINK.findall(text or ""):
        found = found.rstrip(".,;")
        if found not in seen:
            seen.append(found)
    return seen


def has_log(issue: dict, comments=()) -> bool:
    """A log came with the issue: a file attached (to it, or to a comment of its author's), the end of
    the log PC5 puts in it, a log link, or a whole log a console sent."""
    author = ((issue.get("user") or {}).get("login") or "").casefold()
    body = issue.get("body") or ""
    if log_links(body) or LOG_BLOCK.search(body):
        return True
    for comment in comments:
        text = comment.get("body") or ""
        if FULL_LOG in text or LOG_BLOCK.search(text):
            return True
        if ((comment.get("user") or {}).get("login") or "").casefold() == author and log_links(text):
            return True
    return False


def also_seen(issue: dict) -> str:
    """The comment on the open issue with a duplicate's details: one short table, no one's name."""
    fields = listing.answers(issue.get("body") or "")
    rows = []
    for label, shown in (("PC5 version", "PC5 version"), ("Firmware", "Firmware"), ("Program", "Program"),
                         ("Where is your copy from?", "Copy from"), ("What goes wrong", "What goes wrong")):
        value = listing.first_line(fields.get(label, ""))
        if value and value not in ("Not known", "Not known (automatic report)"):
            rows.append(f"| {shown} | {listing.cell(value, 80)} |")
    said = fields.get("What happened", "")
    if said and said != "Reported from PC5 after playing it.":
        rows.append(f"| What happened | {listing.cell(said, 300)} |")
    links = log_links(issue.get("body") or "")
    if links:
        rows.append("| Log | " + ", ".join(f"[{listing.cell(link.rsplit('/', 1)[-1], 60)}]({link})" for link in links[:3]) + " |")
    elif LOG_BLOCK.search(issue.get("body") or ""):
        rows.append(f"| Log | In #{issue['number']} |")
    table = "\n".join(["| | |", "|---|---|"] + rows) if rows else ""
    return "\n\n".join(filter(None, [f"Also seen by another player (#{issue['number']}).", table,
                                     ALSO_SEEN.format(issue["number"])]))


def duplicate_note(original: int) -> str:
    return (f"Thanks — this looks like the same problem as #{original}, so we'll track it there. "
            "Your details have been added to that issue.")
