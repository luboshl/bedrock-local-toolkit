"""Prepare the issue workspace and reserve bounded rounds before agents run."""

import argparse
import json
from pathlib import Path
import re
import subprocess
import sys

MAX_REVIEWS = 5
MAX_FIXES = 2


def git(root, *args):
    return subprocess.run(
        ["git", "-C", root, *args], check=True, text=True, stdout=subprocess.PIPE
    ).stdout.strip()


def require(condition, message):
    if not condition:
        raise ValueError(message)


def parse_args():
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_subparsers(dest="action", required=True)
    for action in ("start", "resume", "review", "fix", "complete"):
        command = modes.add_parser(action)
        command.add_argument("issue", type=int)
        if action == "start":
            command.add_argument("--branch")
            command.add_argument("--allow-dirty-main", action="store_true")
        if action in ("review", "complete"):
            command.add_argument("pr", type=int)
            command.add_argument("sha")
        if action == "fix":
            command.add_argument("ids", nargs="*")
            command.add_argument("--dispute", nargs="+", default=[])
    return parser.parse_args()


def start(root, path, args):
    branch = args.branch or f"feature/issue-{args.issue}"
    require(not path.exists() and not path.is_symlink(), "Issue directory already exists.")
    require(git(root, "check-ignore", "--", str(path)), "Worktree location must be ignored.")
    dirty = git(root, "status", "--porcelain", "--untracked-files=all")
    require(not dirty or args.allow_dirty_main, "Main checkout has local changes. Ask the user.")
    require(git(root, "check-ref-format", "--branch", branch) == branch,
            "Use a literal issue branch name.")
    git(root, "fetch", "origin")
    require(not git(root, "branch", "--list", "--all", branch, f"origin/{branch}"),
            "Branch already exists. Inspect the existing work instead.")
    git(root, "worktree", "add", "--no-track", "-b", branch, str(path), "origin/main")
    return dict(issue=args.issue, branch=branch, path=str(path), phase="implement",
                pr=None, reviews=[], attempts={}, disputes=[])


def reserve_review(state, path, sha):
    reviews = state["reviews"]
    require(len(reviews) < MAX_REVIEWS, "Review limit reached.")
    tree = git(path, "rev-parse", "HEAD^{tree}")
    if reviews:
        repeat = any(item["tree"] == tree for item in reviews)
        rebuttal = state["phase"] == "dispute" and sha == reviews[-1]["sha"]
        require(not repeat or rebuttal, "No new tree or an earlier implementation recurred.")
    reviews.append(dict(sha=sha, tree=tree))
    state["phase"] = "review"


def reserve_fix(state, args):
    require(state["phase"] == "review", "No review awaiting a response.")
    ids = args.ids + args.dispute
    require(ids and len(ids) == len(set(ids)), "Supply unique finding IDs.")
    for key in ids:
        require(re.fullmatch(r"R[0-9]{3,}", key), f"Invalid finding ID {key}.")
        require(key not in state["disputes"], f"{key} remains disputed. Ask the user.")
        require(state["attempts"].get(key, 0) < MAX_FIXES, f"{key} exhausted its fixes.")
    for key in args.ids:
        state["attempts"][key] = state["attempts"].get(key, 0) + 1
    state["disputes"].extend(args.dispute)
    state["phase"] = "fix" if args.ids else "dispute"
    state["reviews"][-1].update(fix=args.ids, dispute=args.dispute)


def advance(state, path, args):
    require(not git(path, "status", "--porcelain", "--untracked-files=all"),
            "Issue worktree is dirty. Reconcile it before advancing.")
    head = git(path, "rev-parse", "HEAD")
    if args.action == "fix":
        require(len(state["reviews"]) < MAX_REVIEWS, "No review left to verify a fix.")
        require(state["reviews"] and state["reviews"][-1]["sha"] == head,
                "The reviewed revision changed.")
        reserve_fix(state, args)
        return
    require(args.pr > 0 and state["pr"] in (None, args.pr), "PR mismatch.")
    require(head == args.sha, "Local HEAD does not match the live PR SHA.")
    state["pr"] = args.pr
    if args.action == "review":
        reserve_review(state, path, head)
    else:
        require(state["phase"] == "review" and state["reviews"][-1]["sha"] == head,
                "The current revision has no pending review.")
        state["phase"] = "complete"


def main(args):
    require(args.issue > 0, "Expected a positive issue number.")
    root = Path(git(".", "rev-parse", "--show-toplevel")).resolve()
    common = Path(git(root, "rev-parse", "--path-format=absolute", "--git-common-dir"))
    require(common.resolve() == root / ".git", "Run from the main checkout.")
    path = root / ".worktrees" / f"issue-{args.issue}"
    require(path.resolve() == path, "Unexpected worktree redirection.")
    history = common / "issue-workflow" / str(args.issue)
    # Append one exclusive snapshot per transition. Concurrent writers cannot both
    # reserve the same turn. An incomplete snapshot stops recovery for inspection.
    snapshots = sorted(history.glob("*.json"))
    require(all(p.name == f"{i:04}.json" for i, p in enumerate(snapshots, 1)),
            "Incomplete local history. Reconcile before continuing.")
    if args.action == "start":
        require(not snapshots, "Issue already started. Use resume.")
        state = start(root, path, args)
    else:
        require(snapshots, "Missing local history. Reconcile GitHub and Git before continuing.")
        state = json.loads(snapshots[-1].read_text(encoding="utf-8"))
        require(state["issue"] == args.issue and Path(state["path"]) == path,
                "Issue workspace mismatch.")
        require(Path(git(path, "rev-parse", "--show-toplevel")).resolve() == path
                and Path(git(path, "rev-parse", "--path-format=absolute",
                             "--git-common-dir")).resolve() == common.resolve()
                and git(path, "branch", "--show-current") == state["branch"],
                "Unexpected repository or branch.")
        if args.action != "resume":
            advance(state, path, args)
    if args.action != "resume":
        history.mkdir(parents=True, exist_ok=True)
        with (history / f"{len(snapshots) + 1:04}.json").open("x", encoding="utf-8") as file:
            json.dump(state, file, indent=2)
    print(json.dumps(state, indent=2))


if __name__ == "__main__":
    try:
        main(parse_args())
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(f"Workflow stopped. {error}")
