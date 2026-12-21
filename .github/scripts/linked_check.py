#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Issues come from players PC5 can follow up with: a GitHub account linked to PC5 on a console.

PC5 links an account with the "PC5 Reports" GitHub App (Settings › Network › GitHub account) and
tells PC5's results server so: the SHA-256 of the account's name in lower case, never the name
(GET /v1/linked/<sha256> -> {"linked": true|false}). An account counts as linked when the server
says so, or when it has opened an issue or posted a comment here through PC5 (performed_via_github_app,
as before PC5 told the server). When the server can't be reached and GitHub doesn't show it either,
nothing is done: the issue stays open, unlabelled, so an outage never closes a real player's issue.

- An issue opened (issues: opened) on GitHub's site by an account that hasn't: one comment with the
  steps to link and report from PC5, the NO_LINK label, and closed as not planned. The repository's
  own people (owner, members, collaborators) and bots are left alone, as are issues PC5 opened.
- A comment by its author on such an issue (issue_comment: created): checked again; linked now, the
  issue opens again and the label comes off.
- An issue that stays open (its author linked, or PC5 opened it) is looked at once more
  (issue_triage.py): about a game with an open issue already, it is closed as a duplicate and its
  details go on that issue; without a log, it is asked for one (no_reply.py closes it after two days
  without a reply, and opens it again on its author's).

Issues opened before this ran are never looked at. Run with GITHUB_TOKEN, GITHUB_REPOSITORY and
GITHUB_EVENT_NAME, GITHUB_EVENT_PATH (the Action's event).
"""
import hashlib
import json
import os
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import compatibility_list as listing   # noqa: E402  the issues' games by number (games-by-issue.txt)
import issue_triage as triage          # noqa: E402  duplicates and logs

SERVER = os.environ.get("PC5_RESULTS_SERVER", "https://pc5-results.pc5-results.workers.dev")
APP = "pc5-reports"                 # the GitHub App PC5 links accounts with (PC5_GITHUB_CLIENT_ID's)
NO_LINK = "no linked console"
NO_LINK_ABOUT = "Closed: the author's GitHub account isn't linked to PC5 on a console"   # 100 at most
TRUSTED = {"OWNER", "MEMBER", "COLLABORATOR"}
COMMENTS_DAYS = 180                 # comments made through PC5 looked for this far back
MARK = "<!-- pc5-linked-check -->"
STEPS = f"""Thanks for the report. Issues here are opened from PC5, by players who link their GitHub account, so we can follow up with you and the report comes with the game's details.

To report this:

1. Update PC5 to the newest version.
2. In PC5, open **Settings › Network › GitHub account** and link this GitHub account.
3. Play the game again. When it goes wrong, press **△** on PC5's message to report it.

PC5 then opens the issue for you. This one is closed for now; once your account is linked, comment here and it reopens.

{MARK}"""
REOPENED = "Thanks, your GitHub account is linked now. Reopened."


def gh(method: str, path: str, body=None):
    request = urllib.request.Request(f"https://api.github.com/{path}", method=method,
                                     data=None if body is None else json.dumps(body).encode(), headers={
        "Authorization": f"Bearer {os.environ['GITHUB_TOKEN']}", "Accept": "application/vnd.github+json",
        "User-Agent": "pc5-linked-check", "X-GitHub-Api-Version": "2022-11-28"})
    with urllib.request.urlopen(request, timeout=60) as response:
        text = response.read()
        return json.loads(text) if text else {}


def pages(path: str, most: int = 50):
    for page in range(1, most + 1):
        items = gh("GET", f"{path}{'&' if '?' in path else '?'}per_page=100&page={page}")
        yield from items
        if len(items) < 100:
            return


def by_pc5(item: dict) -> bool:
    return triage.by_pc5(item)


def server_linked(login: str):
    """True or False as PC5's results server says, None when it can't be asked."""
    account = hashlib.sha256(login.lower().encode()).hexdigest()
    request = urllib.request.Request(f"{SERVER}/v1/linked/{account}", headers={"User-Agent": "pc5-linked-check"})
    try:
        with urllib.request.urlopen(request, timeout=30) as response:
            answer = json.loads(response.read() or b"{}")
    except (OSError, ValueError) as error:   # urllib's errors are OSErrors
        print(f"::warning::linked check: PC5's results server didn't answer ({error})")
        return None
    return answer.get("linked") if isinstance(answer.get("linked"), bool) else None


def linked(repo: str, login: str):
    """True when linked (the server says so, or the account posted here through PC5), False when it
    isn't, None when the server couldn't be asked and GitHub shows nothing through PC5."""
    said = server_linked(login)
    if said:
        return True
    if posted(repo, login):
        return True
    return None if said is None else False


def posted(repo: str, login: str) -> bool:
    """The account opened an issue, or posted a comment, here through PC5."""
    who = urllib.parse.quote(login)
    if any(by_pc5(i) for i in pages(f"repos/{repo}/issues?state=all&creator={who}", 10)):
        return True
    since = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(time.time() - COMMENTS_DAYS * 86400))
    return any(by_pc5(c) and (c.get("user") or {}).get("login", "").casefold() == login.casefold()
               for c in pages(f"repos/{repo}/issues/comments?since={since}&sort=created&direction=desc"))


def exempt(issue: dict) -> bool:
    """Never asked to link: PC5 opened it (as a linked player), or the repository's own people or a bot."""
    return by_pc5(issue) or triage.trusted(issue) or "pull_request" in issue


def triage_issue(repo: str, issue: dict) -> str:
    """A player's issue that stays open, looked at once: "duplicate" (closed, its details on the open
    issue about its game), "needs log" (asked for one), or "" (left as it is). The repository's own
    people's and bots' issues are left alone."""
    if triage.trusted(issue) or "pull_request" in issue:
        return ""
    number = issue["number"]
    named = listing.games_by_issue()
    open_issues = [i for i in pages(f"repos/{repo}/issues?state=open") if "pull_request" not in i and i["number"] != number]
    original = triage.original_of(issue, open_issues, named)
    if original:
        comments = [c.get("body") or "" for c in pages(f"repos/{repo}/issues/{original['number']}/comments", 10)]
        if not any(triage.ALSO_SEEN.format(number) in c for c in comments):
            gh("POST", f"repos/{repo}/issues/{original['number']}/comments", {"body": triage.also_seen(issue)})
        gh("POST", f"repos/{repo}/issues/{number}/comments", {"body": triage.duplicate_note(original["number"])})
        gh("PATCH", f"repos/{repo}/issues/{number}", {"state": "closed", "state_reason": "duplicate"})
        print(f"linked check: #{number}: the same game as #{original['number']}, closed as a duplicate")
        return "duplicate"
    body = issue.get("body") or ""
    labels = {label["name"].casefold() for label in issue.get("labels") or []}
    if triage.MARKS[0].search(body) or labels & {"enhancement", "keep open", "automatic"}:
        return ""   # an automatic issue's log comes from the consoles; an idea needs none
    comments = list(pages(f"repos/{repo}/issues/{number}/comments", 10))
    if triage.has_log(issue, comments) or any(triage.NUDGE_MARK in (c.get("body") or "") for c in comments):
        return ""
    try:
        gh("POST", f"repos/{repo}/labels", {"name": triage.NEEDS_LOG, "color": "fbca04", "description": triage.NEEDS_LOG_ABOUT})
    except urllib.error.HTTPError:
        pass   # there already
    gh("POST", f"repos/{repo}/issues/{number}/comments", {"body": triage.NUDGE})
    gh("POST", f"repos/{repo}/issues/{number}/labels", {"labels": [triage.NEEDS_LOG]})
    print(f"linked check: #{number}: no log, asked for one")
    return "needs log"


def main() -> int:
    repo = os.environ["GITHUB_REPOSITORY"]
    event = json.loads(Path(os.environ["GITHUB_EVENT_PATH"]).read_text(encoding="utf-8"))
    issue = event.get("issue") or {}
    number, login = issue.get("number"), (issue.get("user") or {}).get("login", "")
    labels = {label["name"] for label in issue.get("labels") or []}
    if not number or triage.trusted(issue) or "pull_request" in issue:
        return 0
    if os.environ.get("GITHUB_EVENT_NAME") == "issues":
        if event.get("action") != "opened":
            return 0
        state = True if by_pc5(issue) else linked(repo, login)
        if state is None:
            print(f"linked check: #{number} by {login}: the results server can't be asked, left open")
            return 0
        if state:
            if triage_issue(repo, issue) == "duplicate":
                remake_list(repo)
            return 0
        try:
            gh("POST", f"repos/{repo}/labels", {"name": NO_LINK, "color": "d4c5f9", "description": NO_LINK_ABOUT})
        except urllib.error.HTTPError:
            pass   # there already
        gh("POST", f"repos/{repo}/issues/{number}/comments", {"body": STEPS})
        gh("POST", f"repos/{repo}/issues/{number}/labels", {"labels": [NO_LINK]})
        gh("PATCH", f"repos/{repo}/issues/{number}", {"state": "closed", "state_reason": "not_planned"})
        print(f"linked check: #{number} by {login}: not linked, closed")
    else:   # a comment
        comment = event.get("comment") or {}
        if (issue.get("state") != "closed" or NO_LINK not in labels
                or (comment.get("user") or {}).get("login", "").casefold() != login.casefold() or linked(repo, login) is not True):
            return 0
        gh("DELETE", f"repos/{repo}/issues/{number}/labels/{urllib.parse.quote(NO_LINK)}")
        gh("PATCH", f"repos/{repo}/issues/{number}", {"state": "open"})
        gh("POST", f"repos/{repo}/issues/{number}/comments", {"body": REOPENED})
        print(f"linked check: #{number} by {login}: linked now, reopened")
        triage_issue(repo, dict(issue, state="open"))
    remake_list(repo)
    return 0


def remake_list(repo: str) -> None:
    try:   # the list made again: the Action's own changes start no other workflow
        gh("POST", f"repos/{repo}/actions/workflows/compatibility.yml/dispatches", {"ref": "main"})
    except urllib.error.HTTPError as error:
        print(f"::warning::linked check: the compatibility list wasn't asked for ({error})")


if __name__ == "__main__":
    sys.exit(main())
