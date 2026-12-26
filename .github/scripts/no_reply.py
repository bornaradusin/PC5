#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Closes an issue whose reporter hasn't answered for two days, and opens it again when they do.

- Each day (.github/workflows/no-reply.yml): an open issue whose newest comment, bots' aside,
  is the maintainer's (the repository's owner) and two days old or more gets one comment
  saying so, the "needs testing" label, and is closed as not planned. The game compatibility
  list (compatibility_list.py) then shows its game as needing testing: it didn't run for its
  reporter, but another copy or version of it may. An issue labelled "in progress", "planned"
  or "keep open", an idea ("enhancement"), an automatic one ("automatic", "auto-report": no
  reporter to answer) or one "known not to run" (kept open on purpose), is left open; so is one the maintainer hasn't
  answered yet.
- An issue asked for its log (issue_triage.py's NEEDS_LOG label, put on by linked_check.py when it
  opened without one) whose author hasn't commented in the WAIT since: closed as not planned, with
  one short comment, keeping the label. Its author's comment takes the label off, and opens it again
  when it was closed so.
- A comment by someone other than the maintainer on an issue closed that way opens it again,
  without the label: the game is being looked at again. So does one on an issue the compatibility
  list closed as fixed from PC5's automatic results ("fixed (automatic)"): the reporter may be
  saying it still fails, so it opens again without that label and without "fix ready".

The list is made again afterwards (an Action's own changes start no other workflow, but it
can ask for one). Run with GITHUB_TOKEN, GITHUB_REPOSITORY, GITHUB_EVENT_NAME and
GITHUB_EVENT_PATH; NO_REPLY_DRY_RUN=1 only says what it would do.
"""
import json
import os
import re
import sys
import urllib.error
import urllib.parse
import urllib.request
from datetime import datetime, timedelta, timezone
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import compatibility_list as listing   # noqa: E402  the same reading of an issue's game
import issue_triage as triage          # noqa: E402  the log asked for

LABEL = listing.NO_REPLY
KEEP = {"in progress", "planned", "keep open", "enhancement", "automatic", "auto-report",   # automatic: no reporter to answer
        "known not to run"}   # kept open on purpose: it shows the game is known not to run
WAIT = timedelta(days=2)
DRY_RUN = os.environ.get("NO_REPLY_DRY_RUN") == "1"


def api(method: str, path: str, body=None):
    """GitHub's REST API: the answer's JSON (None for no content); raises on an error."""
    url = path if path.startswith("https://") else f"https://api.github.com/{path}"
    request = urllib.request.Request(url, method=method, data=None if body is None else json.dumps(body).encode(),
                                     headers={"Authorization": f"Bearer {os.environ['GITHUB_TOKEN']}",
                                              "Accept": "application/vnd.github+json",
                                              "X-GitHub-Api-Version": "2022-11-28"})
    with urllib.request.urlopen(request, timeout=60) as response:
        text = response.read()
    return json.loads(text) if text else None


def pages(path: str):
    """Every item of a listing, 100 a page."""
    page = 1
    while True:
        items = api("GET", f"{path}{'&' if '?' in path else '?'}per_page=100&page={page}")
        yield from items
        if len(items) < 100:
            return
        page += 1


def is_bot(user) -> bool:
    return not user or user.get("type") == "Bot" or user.get("login", "").endswith("[bot]")


def label_ready(repo: str) -> None:
    """The label, made the first time."""
    try:
        api("GET", f"repos/{repo}/labels/{urllib.parse.quote(LABEL)}")
    except urllib.error.HTTPError as error:
        if error.code != 404:
            raise
        api("POST", f"repos/{repo}/labels", {"name": LABEL, "color": "c5def5",
                                             "description": "Closed for no reply: another copy or version may run"})


def remake_list(repo: str) -> None:
    try:
        api("POST", f"repos/{repo}/actions/workflows/compatibility.yml/dispatches", {"ref": "main"})
    except urllib.error.HTTPError as error:
        print(f"::warning::no reply: the compatibility list wasn't asked for again ({error.code})")


def is_game(issue: dict, by_number: dict) -> bool:
    body = issue.get("body") or ""
    found = {"number": issue["number"], "body": body, "labels": []}
    return bool(listing.issue_games(found, listing.answers(body), {}, by_number))


def sweep(repo: str, owner: str, now: datetime) -> int:
    """The open issues waiting on their reporter for two days, closed. How many."""
    by_number, closed = listing.games_by_issue(), 0
    for issue in pages(f"repos/{repo}/issues?state=open"):
        if "pull_request" in issue:
            continue
        labels = {label["name"].casefold() for label in issue["labels"]}
        if labels & KEEP:
            continue
        if triage.NEEDS_LOG in labels:
            closed += close_no_log(repo, issue, list(pages(f"repos/{repo}/issues/{issue['number']}/comments")), now)
            continue
        comments = [c for c in pages(f"repos/{repo}/issues/{issue['number']}/comments") if not is_bot(c.get("user"))]
        if not comments or comments[-1]["user"]["login"].casefold() != owner.casefold():
            continue   # the maintainer hasn't answered, or the reporter has: not waiting on them
        last = datetime.fromisoformat(comments[-1]["created_at"].replace("Z", "+00:00"))
        if now - last < WAIT:
            continue
        game = is_game(issue, by_number)
        body = "\n".join([
            "No reply for two days, so I'm closing this for now."
            + (f" The [game compatibility list](https://github.com/{repo}/wiki/Game-compatibility) shows the game as "
               "**needs testing**: it didn't run here, but another copy or version of it may." if game else ""),
            "",
            "Reply here (with a new log from the newest PC5, if you can) and this opens again.",
        ])
        print(f"no reply: #{issue['number']} {issue['title'][:80]!r}, the maintainer's last {last:%Y-%m-%d %H:%M}"
              f"{' (a game)' if game else ''}: closed{' (dry run)' if DRY_RUN else ''}")
        if DRY_RUN:
            continue
        if not closed:
            label_ready(repo)
        api("POST", f"repos/{repo}/issues/{issue['number']}/comments", {"body": body})
        api("POST", f"repos/{repo}/issues/{issue['number']}/labels", {"labels": [LABEL]})
        api("PATCH", f"repos/{repo}/issues/{issue['number']}", {"state": "closed", "state_reason": "not_planned"})
        closed += 1
    return closed


def brings_log(body: str) -> bool:
    """A comment that may hold the log: any, but PC5's own answer that says it has none
    ("<!-- pc5-answer: fails log=0 -->", from My reports' Still fails or Works now)."""
    return not re.search(r"<!-- pc5-answer: \w+ log=0 -->", body or "")


def log_overdue(issue: dict, comments: list, now: datetime) -> bool:
    """An issue asked for its log (triage.NUDGE_MARK) WAIT ago or more, and its author hasn't commented since."""
    author = ((issue.get("user") or {}).get("login") or "").casefold()
    asked = [c for c in comments if triage.NUDGE_MARK in (c.get("body") or "")]
    if not asked:
        return False
    at = datetime.fromisoformat(asked[-1]["created_at"].replace("Z", "+00:00"))
    replied = any(((c.get("user") or {}).get("login") or "").casefold() == author
                  and datetime.fromisoformat(c["created_at"].replace("Z", "+00:00")) > at
                  and brings_log(c.get("body") or "") for c in comments)
    return now - at >= WAIT and not replied


def close_no_log(repo: str, issue: dict, comments: list, now: datetime) -> int:
    """Closed for no log: 1 when it was (or would be, in a dry run)."""
    if not log_overdue(issue, comments, now):
        return 0
    print(f"no reply: #{issue['number']} {issue['title'][:80]!r}: no log after being asked, closed{' (dry run)' if DRY_RUN else ''}")
    if DRY_RUN:
        return 1
    api("POST", f"repos/{repo}/issues/{issue['number']}/comments", {"body": triage.NUDGE_CLOSE})
    api("PATCH", f"repos/{repo}/issues/{issue['number']}", {"state": "closed", "state_reason": "not_planned"})
    return 1


def log_answered(issue: dict, user: dict, body: str = "") -> bool:
    """Its author's comment on an issue asked for its log: the label comes off (and it opens again when closed).
    PC5's answer without a log (brings_log) leaves it on."""
    labels = {label["name"].casefold() for label in issue.get("labels", [])}
    author = ((issue.get("user") or {}).get("login") or "").casefold()
    return (triage.NEEDS_LOG in labels and "pull_request" not in issue and not is_bot(user)
            and bool(author) and user.get("login", "").casefold() == author and brings_log(body))


def reopened_by(issue: dict, user: dict, owner: str) -> list:
    """The labels to take off an issue a reply opens again ([] for one it doesn't): closed for no
    reply, or closed as fixed from PC5's automatic results, and answered by someone other than the
    maintainer or a bot."""
    labels = {label["name"].casefold() for label in issue.get("labels", [])}
    if ("pull_request" in issue or issue.get("state") != "closed" or is_bot(user) or
            user.get("login", "").casefold() == owner.casefold()):
        return []
    if LABEL in labels:
        return [LABEL]
    if listing.AUTO_FIXED in labels:
        return [listing.AUTO_FIXED] + [listing.FIX_LABEL] * (listing.FIX_LABEL in labels)
    return []


def reopen(repo: str, owner: str, event: dict) -> int:
    """A reply on an issue closed for no reply, or as fixed from automatic results: open again. 1 when it was."""
    issue, comment = event.get("issue") or {}, event.get("comment") or {}
    user = comment.get("user") or {}
    if log_answered(issue, user, comment.get("body") or ""):
        print(f"no reply: #{issue['number']} its author replied after the log was asked for"
              f"{', opened again' if issue.get('state') == 'closed' else ''}{' (dry run)' if DRY_RUN else ''}")
        if not DRY_RUN:
            api("DELETE", f"repos/{repo}/issues/{issue['number']}/labels/{urllib.parse.quote(triage.NEEDS_LOG)}")
            if issue.get("state") == "closed":
                api("PATCH", f"repos/{repo}/issues/{issue['number']}", {"state": "open"})
        return 1 if issue.get("state") == "closed" else 0
    drop = reopened_by(issue, user, owner)
    if not drop:
        return 0
    print(f"no reply: #{issue['number']} answered by {user.get('login')}: opened again{' (dry run)' if DRY_RUN else ''}")
    if DRY_RUN:
        return 1
    for label in drop:
        api("DELETE", f"repos/{repo}/issues/{issue['number']}/labels/{urllib.parse.quote(label)}")
    api("PATCH", f"repos/{repo}/issues/{issue['number']}", {"state": "open"})
    return 1


def main() -> int:
    repo = os.environ["GITHUB_REPOSITORY"]
    owner = repo.split("/")[0]
    if os.environ.get("GITHUB_EVENT_NAME") == "issue_comment":
        changed = reopen(repo, owner, json.loads(Path(os.environ["GITHUB_EVENT_PATH"]).read_text()))
    else:
        changed = sweep(repo, owner, datetime.now(timezone.utc))
        print(f"no reply: {changed} closed")
    if changed and not DRY_RUN:
        remake_list(repo)
    return 0


if __name__ == "__main__":
    sys.exit(main())
