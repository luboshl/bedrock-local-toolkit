"""Verify origin/main and fast-forward only the clean primary main checkout."""

import json
import os
from pathlib import Path
import subprocess
import sys


REPO = "luboshl/bedrock-local-toolkit"
ORIGINS = {prefix + REPO + suffix
           for prefix in ("https://github.com/", "git@github.com:", "ssh://git@github.com/")
           for suffix in ("", ".git")}
SCRIPT = Path(__file__).resolve()
OPERATIONS = {
    "MERGE_HEAD": "merge", "CHERRY_PICK_HEAD": "cherry-pick", "REVERT_HEAD": "revert",
    "rebase-merge": "rebase", "rebase-apply": "rebase or am", "REBASE_HEAD": "rebase",
    "sequencer": "sequencer", "BISECT_START": "bisect", "index.lock": "locked index",
}


def git(root, *args):
    return subprocess.run(
        ["git", "-C", root, *args], check=True, encoding="utf-8", stdout=subprocess.PIPE
    ).stdout.strip()


def require(condition, message):
    if not condition:
        raise ValueError(message)


def check_origin(root):
    for flags in ([], ["--push"]):
        require(git(root, "remote", "get-url", "--all", *flags, "origin") in ORIGINS,
                "Unexpected origin. Check fetch and push URLs.")


def fetch_main(root):
    check_origin(root)
    ref = "refs/remotes/origin/main"
    require(not git(root, "for-each-ref", "--format=%(symref)", ref),
            "Unexpected symbolic origin/main.")
    git(root, "fetch", "origin", "--no-tags", "--no-prune", "--no-write-fetch-head",
        "--no-recurse-submodules", "--refmap=", f"+refs/heads/main:{ref}")
    base = git(root, "rev-parse", "--verify", ref + "^{commit}")
    require(git(root, "ls-remote", "--refs", "origin", "refs/heads/main")
            == f"{base}\trefs/heads/main", "Fetched main changed. Retry the fetch.")
    return base


def check_primary(root):
    require(not any(key in os.environ for key in
                    ("GIT_DIR", "GIT_WORK_TREE", "GIT_COMMON_DIR", "GIT_INDEX_FILE")),
            "Unexpected Git checkout or index override.")
    require(root == Path.cwd().resolve()
            and SCRIPT == root / ".agents/skills/issue-workflow/scripts/sync_main.py"
            and Path(git(root, "rev-parse", "--show-toplevel")).resolve() == root
            and Path(git(root, "rev-parse", "--path-format=absolute",
                         "--git-common-dir")).resolve() == root / ".git",
            "Run the trusted helper from the main checkout.")
    primary = git(root, "worktree", "list", "--porcelain", "-z").split("\0", 1)[0]
    require(Path(primary.removeprefix("worktree ")) == root, "Unexpected primary worktree.")


def checkout_blocker(root):
    for marker, operation in OPERATIONS.items():
        if (root / ".git" / marker).exists():
            return f"Git operation in progress: {operation}."
    branch = git(root, "branch", "--show-current")
    if not branch:
        return "Detached HEAD."
    if branch != "main":
        return f"Current branch is {branch}."
    changes = git(root, "--no-optional-locks", "status", "--porcelain=v2",
                  "--untracked-files=all", "--ignore-submodules=none")
    if changes:
        # Porcelain v2 puts the index and worktree codes before the path.
        if changes.startswith("? "):
            return "Untracked files."
        if changes.startswith("u "):
            return "Unmerged index entries."
        return "Unstaged changes." if changes[2] == "." else "Staged changes."
    return None


def synchronize(root):
    check_primary(root)
    base = fetch_main(root)
    head = git(root, "rev-parse", "--verify", "HEAD")
    result = dict(base=base, before=head)
    reason = checkout_blocker(root)
    if reason:
        return dict(result, status="skipped", reason=reason)
    if head == base:
        return dict(result, status="current")
    ahead, behind = map(int, git(root, "rev-list", "--left-right", "--count",
                                 f"{head}...{base}").split())
    if ahead:
        reason = "Diverged history." if behind else "Local main is ahead of origin/main."
        return dict(result, status="skipped", reason=reason)

    # Recheck after the history walk in case the checkout changed in the meantime.
    reason = checkout_blocker(root)
    if reason:
        return dict(result, status="skipped", reason=reason)
    require(git(root, "symbolic-ref", "HEAD") == "refs/heads/main"
            and git(root, "rev-parse", "HEAD") == head, "Main changed before fast-forward.")
    try:
        git(root, "merge", "--ff-only", "--no-squash", "--no-autostash",
            "--no-overwrite-ignore", base)
    except subprocess.CalledProcessError:
        # Git can refuse a clean checkout when an ignored path would be overwritten.
        if git(root, "rev-parse", "HEAD") != head or checkout_blocker(root):
            raise
        return dict(result, status="skipped", reason="Git refused the fast-forward. See Git diagnostics.")
    require(git(root, "rev-parse", "HEAD") == base and not checkout_blocker(root),
            "Unexpected branch, HEAD or local changes after fast-forward. Inspect main.")
    return dict(result, status="updated")


def main():
    print(json.dumps(synchronize(Path.cwd().resolve())))


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(f"Main synchronization failed. {error}")
