#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""A first draft of the next release's notes (release-notes/<version>.md), from the issues closed as
completed since the newest published release, for the maintainer to write up: nothing is committed,
no version is made or changed.

- The next version: title/pc5.h's PC5_VERSION when it is newer than the newest published release,
  else that release with its last number one up (a name only: nothing is bumped).
- The issues: closed as completed since that release was published, by a person (not closed by an
  Action, nor labelled "fixed (automatic)": those were fixed in a release out already), not
  pull requests, not the automatic reports issue. Grouped: "Improved" for one labelled
  enhancement (or improvement, feature), "Fixed" for the rest, a game's issue by its game's name.

Run by .github/workflows/release-notes.yml (on demand): the draft goes in the run's summary and as
its artifact. By hand: GITHUB_TOKEN=... GITHUB_REPOSITORY=bornaradusin/PC5 release_notes.py [--out FILE].
"""
import argparse
import json
import os
import re
import sys
import urllib.request
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import compatibility_list as listing   # noqa: E402  the releases, and an issue's game

ROOT = Path(__file__).resolve().parents[2]
SUMMARY_TITLE = "PC5 automatic reports"
IMPROVED = {"enhancement", "improvement", "feature"}


def version_key(version: str):
    found = re.match(r"v?(\d+)\.(\d+)\.(\d+)(?:-test(\d+))?", version or "")
    if not found:
        return (-1, 0, 0, 0)
    a, b, c, t = found.groups()
    return (int(a), int(b), int(c), int(t) if t is not None else 10 ** 6)


def source_version() -> str:
    found = re.search(r'#define PC5_VERSION "([^"]+)"', (ROOT / "title" / "pc5.h").read_text(encoding="utf-8"))
    return found.group(1) if found else ""


def next_version(last: str, source: str) -> str:
    """The version the notes are for: the source's when newer than the last release, else the last
    release's last number one up."""
    if source and version_key(source) > version_key(last):
        return source
    found = re.match(r"v?(\d+)\.(\d+)\.(\d+)", last or "")
    return f"{found.group(1)}.{found.group(2)}.{int(found.group(3)) + 1}" if found else (source or "next")


def gh(path: str):
    request = urllib.request.Request(f"https://api.github.com/{path}", headers={
        "Authorization": f"Bearer {os.environ['GITHUB_TOKEN']}", "Accept": "application/vnd.github+json",
        "User-Agent": "pc5-release-notes", "X-GitHub-Api-Version": "2022-11-28"})
    with urllib.request.urlopen(request, timeout=60) as response:
        return json.load(response)


def closed_since(repo: str, since: str) -> list:
    """Issues closed as completed by a person since the time given (ISO 8601)."""
    found, page = [], 1
    while True:
        items = gh(f"repos/{repo}/issues?state=closed&since={since}&per_page=100&page={page}")
        for issue in items:
            if (included(issue, since)
                    and not ((gh(f"repos/{repo}/issues/{issue['number']}").get("closed_by") or {}).get("type") == "Bot")):
                found.append(issue)
        if len(items) < 100:
            return sorted(found, key=lambda i: i["number"])
        page += 1


def included(issue: dict, since: str) -> bool:
    labels = {label["name"].casefold() for label in issue.get("labels") or []}
    return ("pull_request" not in issue and issue.get("state_reason") == "completed" and (issue.get("closed_at") or "") >= since
            and issue.get("title") != SUMMARY_TITLE and listing.AUTO_FIXED not in labels)


def entry(issue: dict) -> tuple:
    """("Fixed" | "Improved", its line)."""
    labels = {label["name"].casefold() for label in issue.get("labels") or []}
    body = issue.get("body") or ""
    games = listing.issue_games({"number": issue["number"], "body": body, "labels": []}, listing.answers(body), {},
                                listing.games_by_issue())
    title = listing.cell(issue["title"], 160)
    if labels & IMPROVED:
        return "Improved", f"- {title} (#{issue['number']})"
    if games:
        game = listing.tidy_title(games[0])[0]
        what = title[len(games[0]):].lstrip(" :-—") if title.casefold().startswith(games[0].casefold()) else title
        what = re.sub(r"\s*\(reported in PC5\)\s*$", "", what)
        return "Fixed", f"- **{listing.cell(game, 80)}** (#{issue['number']})" + (f": {what}" if what else "")
    return "Fixed", f"- {title} (#{issue['number']})"


def draft(version: str, last: str, since: str, issues: list) -> str:
    groups = {"Improved": [], "Fixed": []}
    for issue in issues:
        group, line = entry(issue)
        groups[group].append(line)
    lines = [f"<!-- Draft for PC5 {version}: issues closed as completed since PC5 {last or '?'} ({since[:10]}). "
             "Write it up before the release; nothing here is published. -->", "",
             f"PC5 {version} brings ...", ""]
    for group in ("Improved", "Fixed"):
        if groups[group]:
            lines += [f"### {group}", ""] + groups[group] + [""]
    if not issues:
        lines += ["No issues were closed as completed since the last release.", ""]
    return "\n".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--out", help="write the draft here as well")
    args = parser.parse_args()
    repo = os.environ["GITHUB_REPOSITORY"]
    releases = listing.published_releases(*repo.split("/"))
    since, last = releases[-1] if releases else ("1970-01-01T00:00:00Z", "")
    version = next_version(last, source_version())
    text = draft(version, last, since, closed_since(repo, since))
    print(text)
    if args.out:
        Path(args.out).write_text(text, encoding="utf-8")
    summary = os.environ.get("GITHUB_STEP_SUMMARY")
    if summary:
        with open(summary, "a", encoding="utf-8") as out:
            out.write(f"## Draft: release-notes/{version}.md\n\nCopy it into `release-notes/{version}.md` and write it up.\n\n"
                      f"````markdown\n{text}\n````\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
