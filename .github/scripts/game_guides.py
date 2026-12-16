#!/usr/bin/env python3
"""Answers a new issue or Game compatibility report about a game that has a setup guide.

Each guide is a Markdown file in .github/game-guides/, whose first line names the game the
ways players write it:

    <!-- names: Phantom Blade Zero | PBZ | 影之刃零 -->

When an issue, or a report in the "Game compatibility" discussions, names one of them in its
title or its Game field, the guide is posted on it as a comment, once: the comment carries
<!-- pc5-guide: <file name> -->, and a post that has it already gets nothing more, however
often it is edited. A name of 3 characters or fewer ("PBZ") must be a word of its own.

A guide for a game that doesn't run has a second line

    <!-- close: not planned -->

and an issue it is posted on is closed then as not planned (the compatibility list shows the game
as unresolved); a report in the discussions is answered only.
"""
import json
import os
import re
import sys
import urllib.request
from pathlib import Path

GUIDES = Path(__file__).resolve().parents[1] / "game-guides"
CATEGORY = "Game compatibility"
LIST_TITLE = "Game compatibility list"


def graphql(query: str, **variables):
    request = urllib.request.Request(
        "https://api.github.com/graphql",
        data=json.dumps({"query": query, "variables": variables}).encode(),
        headers={"Authorization": f"bearer {os.environ['GITHUB_TOKEN']}", "Content-Type": "application/json"})
    with urllib.request.urlopen(request, timeout=60) as response:
        answer = json.load(response)
    if answer.get("errors"):
        print(f"::error::game guides: {json.dumps(answer['errors'])[:900]}")
        sys.exit(1)
    return answer["data"]


def game_field(body: str) -> str:
    """The form's Game answer ("" when there is none)."""
    match = re.search(r"^ {0,3}###\s+Game\s*\n(.*?)(?=^ {0,3}###\s|\Z)", body.replace("\r\n", "\n"), re.M | re.S)
    return match.group(1).strip() if match else ""


def guides() -> list:
    found = []
    for path in sorted(GUIDES.glob("*.md")):
        text = path.read_text(encoding="utf-8")
        first, _, rest = text.partition("\n")
        names = re.match(r"<!--\s*names:\s*(.*?)\s*-->", first)
        if not names:
            continue
        close = re.match(r"\s*<!--\s*close:\s*not planned\s*-->\s*\n", rest)
        if close:
            rest = rest[close.end():]
        found.append((path.stem, [n.strip() for n in names.group(1).split("|") if n.strip()], rest.strip(), bool(close)))
    return found


def names_game(text: str, names: list) -> bool:
    folded = text.casefold()
    for name in names:
        name = name.casefold()
        if len(name) <= 3:
            if re.search(rf"(?<![\w]){re.escape(name)}(?![\w])", folded):
                return True
        elif name in folded:
            return True
    return False


def main() -> int:
    event = json.loads(Path(os.environ["GITHUB_EVENT_PATH"]).read_text(encoding="utf-8"))
    if "discussion" in event:
        post = event["discussion"]
        if post["category"]["name"] != CATEGORY or post["title"] == LIST_TITLE:
            return 0
        comments = graphql("""query($id: ID!) { node(id: $id) { ... on Discussion {
            comments(first: 100) { nodes { body } } } } }""", id=post["node_id"])["node"]["comments"]["nodes"]
    else:
        post = event["issue"]
        if post.get("pull_request"):
            return 0
        comments = graphql("""query($id: ID!) { node(id: $id) { ... on Issue {
            comments(first: 100) { nodes { body } } } } }""", id=post["node_id"])["node"]["comments"]["nodes"]
    text = f"{post['title']}\n{game_field(post.get('body') or '')}"
    for slug, names, guide, close in guides():
        if not names_game(text, names):
            continue
        marker = f"<!-- pc5-guide: {slug} -->"
        if any(marker in (c.get("body") or "") for c in comments):
            print(f"#{post['number']}: the {slug} guide is there already")
            continue
        body = f"{marker}\n{guide}"
        if "discussion" in event:
            graphql("""mutation($id: ID!, $body: String!) { addDiscussionComment(input: {discussionId: $id, body: $body}) {
                comment { url } } }""", id=post["node_id"], body=body)
        else:
            graphql("""mutation($id: ID!, $body: String!) { addComment(input: {subjectId: $id, body: $body}) {
                clientMutationId } }""", id=post["node_id"], body=body)
            if close and post.get("state") == "open":
                graphql("""mutation($id: ID!) { closeIssue(input: {issueId: $id, stateReason: NOT_PLANNED}) {
                    clientMutationId } }""", id=post["node_id"])
                print(f"#{post['number']}: closed as not planned")
        print(f"#{post['number']}: posted the {slug} guide")
    return 0


if __name__ == "__main__":
    sys.exit(main())
