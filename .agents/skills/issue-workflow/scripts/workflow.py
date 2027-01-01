"""Prepare the issue workspace and reserve bounded rounds before agents run."""

import argparse
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import re
import secrets
import subprocess
import sys
import tempfile
from urllib.request import urlopen

sys.dont_write_bytecode = True  # Importing the shared helper must leave main clean.
from sync_main import REPO, check_origin, fetch_main, git, require, synchronize

MAX_REVIEWS = 5
MAX_FIXES = 2
ASSESSMENT_PHASES = {"review", "publishing", "verified", "complete", "dispute"}
VERDICTS = ("ChangesRequested", "Clean", "NeedsDecision", "AwaitingManualVerification")


def parse_args():
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_subparsers(dest="action", required=True)
    modes.add_parser("next", help="Read the first Todo issue in Bedrock Local Toolkit view 1.")
    for action in ("start", "inspect", "resume", "check-publish", "review", "prepare", "record", "fix", "complete"):
        command = modes.add_parser(action)
        command.add_argument("task", help="Positive issue number or chat-<slug>.")
        if action == "start":
            command.add_argument("--brief", help="Short sanitized chat assignment.")
            command.add_argument("--branch")
            command.add_argument("--t3-handoff", action="store_true",
                                 help="Reserve the branch and base before T3 creates the worktree.")
        if action == "resume":
            command.add_argument("--worktree", type=Path,
                                 help="Verify the absolute checkout path reported by T3 after handoff.")
        if action in ("review", "complete"):
            command.add_argument("pr", type=int)
        if action in ("check-publish", "review", "complete"):
            command.add_argument("sha")
        if action == "review":
            command.add_argument("--publisher", type=int, required=True)
            command.add_argument("--decision-resolved", action="store_true")
        if action == "prepare":
            command.add_argument("verdict", choices=VERDICTS)
            command.add_argument("--body-file", type=Path, required=True,
                                 help="UTF-8 file containing the sanitized summary without the marker.")
        if action == "record":
            command.add_argument("review_id", type=int, nargs="?")
        if action == "complete":
            command.add_argument("--manual-verified", action="store_true")
        if action == "fix":
            command.add_argument("ids", nargs="*")
            command.add_argument("--dispute", nargs="+", default=[])
    return parser.parse_args()


PROJECT_QUERY = """
query($after: String) {
  user(login: "luboshl") {
    projectV2(number: 3) {
      title
      view(number: 1) {
        filter
        sortByFields(first: 1) { totalCount }
        groupByFields(first: 1) { totalCount nodes { ... on ProjectV2FieldCommon { name } } }
        verticalGroupByFields(first: 1) { totalCount nodes { ... on ProjectV2FieldCommon { name } } }
      }
      items(first: 50, after: $after, query: "status:Todo", orderBy: {field: POSITION, direction: ASC}) {
        pageInfo { hasNextPage endCursor }
        nodes {
          type
          status: fieldValueByName(name: "Status") {
            ... on ProjectV2ItemFieldSingleSelectValue { name }
          }
          content { ... on Issue { number state repository { nameWithOwner } } }
        }
      }
    }
  }
}
"""


def status_group_only(group):
    return group["totalCount"] == 0 or (group["totalCount"] == 1 and group["nodes"][0]["name"] == "Status")


def next_issue():
    cursor = None
    while True:
        result = subprocess.run(
            ["gh", "api", "graphql", "--hostname", "github.com", "--input", "-"],
            input=json.dumps({"query": PROJECT_QUERY, "variables": {"after": cursor}}),
            encoding="utf-8", stdout=subprocess.PIPE, check=True)
        response = json.loads(result.stdout)
        require(not response.get("errors"), "Incomplete GitHub project result.")
        project = response["data"]["user"]["projectV2"]
        require(project and project["title"] == "Bedrock Local Toolkit", "Unexpected project.")
        view = project["view"]
        # Grouping by Status preserves the relative position within Todo.
        require(view and (view["filter"] or "").strip() == 'status:Todo,"In Progress"'
                and view["sortByFields"]["totalCount"] == 0
                and status_group_only(view["groupByFields"])
                and status_group_only(view["verticalGroupByFields"]),
                "Cannot verify the filter or manual Todo order in view 1. Specify an issue number.")
        items = project["items"]
        for item in items["nodes"]:
            require(item["type"] != "REDACTED", "Cannot identify a project item.")
            if not item["status"] or item["status"]["name"] != "Todo":
                continue
            if item["type"] == "ISSUE":
                issue = item["content"]
                if issue["repository"]["nameWithOwner"] == REPO and issue["state"] == "OPEN":
                    return issue["number"]
        page = items["pageInfo"]
        if not page["hasNextPage"]:
            return None
        require(page["endCursor"] and page["endCursor"] != cursor, "Invalid project cursor.")
        cursor = page["endCursor"]


def check_branch(root, branch):
    ref = f"refs/heads/{branch}"
    require(not git(root, "for-each-ref", "--format=%(refname)", ref)
            and not git(root, "ls-remote", "--refs", "origin", ref),
            "Branch already exists. Inspect the existing work instead.")


def check_publish(root, path, state, sha):
    require(git(path, "rev-parse", "HEAD") == sha, "Publication SHA differs from HEAD.")
    require(not git(path, "status", "--porcelain", "--untracked-files=all"),
            "Issue worktree is dirty. Reconcile it before publication.")
    main = fetch_main(root)
    for revision in {sha, main}:
        changes = git(root, "diff", "--no-ext-diff", "--no-renames", "--name-only",
                      state["base"], revision, "--", ".github/workflows", ".github/actions")
        require(not changes, "CI definitions changed. Request maintainer review before publication.")


def start(root, path, args):
    if args.issue is None:
        brief = (args.brief or "").strip()
        require(brief and len(brief) <= 500 and brief.isprintable(),
                "Provide a single-line chat brief of up to 500 characters.")
    else:
        require(args.brief is None, "Only chat tasks accept a brief.")
    branch = args.branch or f"feature/{path.name}"
    require(not path.exists() and not path.is_symlink(), "Issue directory already exists.")
    require(git(root, "check-ignore", "--", str(path)), "Worktree location must be ignored.")
    require(git(root, "check-ref-format", "--branch", branch) == branch,
            "Use a literal issue branch name.")
    sync = synchronize(root)
    if sync["status"] == "updated":
        # This process is still running the previous workflow and policy.
        return dict(task=args.task, issue=args.issue, phase="reload", main_sync=sync)
    check_branch(root, branch)
    state = dict(task=args.task, issue=args.issue, branch=branch, path=str(path), phase="initializing",
                 base=sync["base"], main_sync=sync,
                 pr=None, reviews=[], attempts={}, disputes=[])
    if args.issue is None:
        state["brief"] = brief
    if args.t3_handoff:
        # Only T3 can bind the existing conversation to the checkout it creates.
        state.update(t3=True, phase="handoff", path=None)
    return state


def t3_checkout(root, state, reported):
    # Check Git's registration before running any commands in a host-supplied path.
    path = reported if state["phase"] == "handoff" else Path(state["path"])
    require(path and path.is_absolute() and path != root and path.resolve() == path,
            "Expected an absolute T3 worktree path without redirection.")
    require(reported is None or reported == path, "T3 worktree differs from the recorded path.")
    records = git(root, "worktree", "list", "--porcelain", "-z").split("\0\0")
    branch = "branch refs/heads/" + state["branch"]
    matches = [Path(record.split("\0", 1)[0].removeprefix("worktree "))
               for record in records if branch in record.split("\0")]
    require(matches == [path], "Expected one registered worktree for the reserved T3 branch.")
    return path


def verify_checkout(path, common, state):
    require(Path(git(path, "rev-parse", "--show-toplevel")).resolve() == path
            and Path(git(path, "rev-parse", "--path-format=absolute",
                         "--git-common-dir")).resolve() == common.resolve()
            and git(path, "symbolic-ref", "HEAD") == "refs/heads/" + state["branch"],
            "Unexpected repository or branch.")
    if state["phase"] in ("initializing", "handoff"):
        require(git(path, "rev-parse", "HEAD") == state["base"],
                "Interrupted checkout differs from the reserved base. Inspect manually.")
    if state["phase"] == "handoff":
        require(not git(path, "status", "--porcelain", "--untracked-files=all"),
                "T3 worktree is dirty. Reconcile local changes before implementation.")


def save(history, index, state):
    # Publish a fully written snapshot without replacing a concurrent reservation.
    history.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=history, mode="w", encoding="utf-8",
                                     delete=False) as file:
        temp = Path(file.name)
        json.dump(state, file, indent=2)
        file.flush()
        os.fsync(file.fileno())
    try:
        os.link(temp, history / f"{index:04}.json")
    finally:
        temp.unlink()


def github(pr, suffix=""):
    """Read public GitHub metadata without exposing a publication credential."""
    url = f"https://api.github.com/repos/{REPO}/pulls/{pr}{suffix}"
    with urlopen(url, timeout=15) as response:
        require(response.url == url, "Unexpected GitHub redirect.")
        return json.load(response)


def live_base(state, sha):
    pr = github(state["pr"])
    require(pr["number"] == state["pr"] and pr["state"] == "open"
            and pr["head"]["repo"]["full_name"] == pr["base"]["repo"]["full_name"] == REPO
            and pr["head"]["ref"] == state["branch"] and pr["base"]["ref"] == "main",
            "Wrong repository, branch or PR target.")
    require(pr["head"]["sha"] == sha, "Remote head changed. Reconcile the PR.")
    return pr["base"]["sha"]


def reserve_review(state, path, args):
    reviews = state["reviews"]
    require(len(reviews) < MAX_REVIEWS, "Review limit reached.")
    require(args.publisher > 0, "Expected the authorized GitHub publisher's numeric ID.")
    base = live_base(state, args.sha)
    tree = git(path, "rev-parse", "HEAD^{tree}")
    if reviews:
        last = reviews[-1]
        changed = (last["sha"], last["base"]) != (args.sha, base)
        stale = changed and (state["phase"] in ASSESSMENT_PHASES or state["phase"] == "stale")
        rebuttal = state["phase"] == "dispute" and not changed
        decision = last.get("verdict") == "NeedsDecision"
        require(not decision or args.decision_resolved, "Awaiting maintainer reconciliation.")
        repeat = any(item["tree"] == tree for item in reviews)
        require(not repeat or rebuttal or ((stale or decision) and tree == last["tree"]),
                "No new tree or an earlier implementation recurred.")
        if decision:
            last["decision_resolved"] = True
        if stale:
            last["stale"] = True
    reviews.append(dict(sha=args.sha, base=base, tree=tree, publisher=args.publisher,
                        reserved=now(), nonce=secrets.token_hex(16)))
    state["phase"] = "review"


def now():
    return datetime.now(timezone.utc).replace(microsecond=0).isoformat()


def recover_id(pr, review):
    matches = []
    page = 1
    while True:
        batch = github(pr, f"/reviews?per_page=100&page={page}")
        matches.extend(item["id"] for item in batch
                       if item["user"]["id"] == review["publisher"]
                       and review["nonce"] in (item["body"] or ""))
        if len(batch) < 100:
            break
        page += 1
    require(len(matches) == 1, "Uncertain publication. Ask the maintainer to reconcile it.")
    return matches[0]


def body_digest(body):
    # GitHub and Windows may use different line endings. Preserve Markdown whitespace.
    return hashlib.sha256(body.replace("\r\n", "\n").encode("utf-8")).hexdigest()


def verify_submission(state, review, review_id):
    require(review_id > 0, "Invalid review ID.")
    item = github(state["pr"], f"/reviews/{review_id}")
    require(item["id"] == review_id and item["state"] == "COMMENTED"
            and item["user"]["id"] == review["publisher"]
            and item["commit_id"] == review["sha"]
            and body_digest(item["body"] or "") == review.get("body_sha256")
            and item["submitted_at"]
            and datetime.fromisoformat(item["submitted_at"]) >= datetime.fromisoformat(review["prepared"]),
            "Review does not match the authorized submission.")
    require(not any(old.get("id") == review_id for old in state["reviews"][:-1]),
            "Review ID already used.")
    review.update(id=review_id, submitted=item["submitted_at"])


def check_revision(state, head):
    require(state["reviews"] and state["reviews"][-1]["sha"] == head,
            "The reviewed revision changed.")
    review = state["reviews"][-1]
    require(live_base(state, head) == review["base"], "PR base changed. Review again.")
    return review


def reserve_fix(state, args):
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
    if args.action in ("review", "complete"):
        require(args.pr > 0 and state["pr"] in (None, args.pr), "PR mismatch.")
        require(head == args.sha, "Local HEAD does not match the live PR SHA.")
        state["pr"] = args.pr
    if args.action == "review":
        reserve_review(state, path, args)
        return
    review = check_revision(state, head)
    if args.action == "prepare":
        require(state["phase"] == "review", "No unpublished reservation.")
        marker = f"<!-- issue-workflow {review['nonce']} {args.verdict} -->"
        summary = args.body_file.read_text(encoding="utf-8-sig").rstrip("\n")
        require(summary.strip(), "The sanitized review summary must not be empty.")
        review.update(prepared=now(), verdict=args.verdict, marker=marker,
                      body_sha256=body_digest(f"{marker}\n{summary}"))
        state["phase"] = "publishing"
    elif args.action == "record":
        require(state["phase"] == "publishing", "No pending publication.")
        review_id = args.review_id if args.review_id is not None else recover_id(state["pr"], review)
        verify_submission(state, review, review_id)
        state["phase"] = "verified"
    else:
        require(state["phase"] == "verified", "No verified review awaiting a response.")
        verify_submission(state, review, review["id"])
        if args.action == "fix":
            require(review["verdict"] == "ChangesRequested", "No actionable verdict.")
            require(len(state["reviews"]) < MAX_REVIEWS, "No review left to verify a fix.")
            reserve_fix(state, args)
        else:
            require(review["verdict"] == "Clean" or
                    (review["verdict"] == "AwaitingManualVerification" and args.manual_verified),
                    "The review still blocks completion.")
            state["phase"] = "complete"


def main(args):
    root = Path(git(".", "rev-parse", "--show-toplevel")).resolve()
    common = Path(git(root, "rev-parse", "--path-format=absolute", "--git-common-dir"))
    require(common.resolve() == root / ".git", "Run from the main checkout.")
    if args.action == "next":
        check_origin(root)
        print(json.dumps({"issue": next_issue()}))
        return
    require(len(args.task) <= 64 and re.fullmatch(r"[1-9][0-9]*|chat-[a-z0-9]+(?:-[a-z0-9]+)*", args.task),
            "Expected a positive issue number or chat-<slug> (64 characters maximum).")
    args.issue = int(args.task) if args.task.isdecimal() else None
    name = f"issue-{args.issue}" if args.issue else args.task
    path = root / ".worktrees" / name
    require(path.resolve() == path, "Unexpected worktree redirection.")
    history = common / "issue-workflow" / args.task
    require(history.resolve() == history, "Unexpected history redirection.")
    # Append one exclusive snapshot per transition. Concurrent writers cannot both
    # reserve the same turn. An incomplete snapshot stops recovery for inspection.
    snapshots = sorted(history.glob("*.json"))
    require(all(p.name == f"{i:04}.json" for i, p in enumerate(snapshots, 1)),
            "Incomplete local history. Reconcile before continuing.")
    index = len(snapshots) + 1
    check_origin(root)
    if args.action == "start":
        require(not snapshots, "Task already started. Use resume.")
        state = start(root, path, args)
        if state["phase"] == "reload":
            print(json.dumps(state, indent=2))
            return
        save(history, index, state)
        index += 1
    else:
        require(snapshots, "Missing local history. Reconcile GitHub and Git before continuing.")
        state = json.loads(snapshots[-1].read_text(encoding="utf-8"))
        # Legacy numeric snapshots identify the task by issue alone.
        require(state.get("task", str(state["issue"])) == args.task
                and state["issue"] == args.issue and "base" in state
                and (args.issue or state.get("brief")),
                "Issue workspace or ledger version mismatch. Reconcile manually.")

    if args.action == "inspect":
        # Recovery after merge must work even when cleanup removed the checkout.
        if state["phase"] == "complete":
            review = state["reviews"][-1]
            verify_submission(state, review, review["id"])
        print(json.dumps(state, indent=2))
        return

    reported = args.worktree if args.action == "resume" else None
    if state.get("t3"):
        if state["phase"] == "handoff":
            require(args.action in ("start", "resume"), "Complete the T3 handoff first.")
            if reported is None:
                # The move ends the session. A plain resume may inspect a pending
                # reservation but must never create a second worktree.
                print(json.dumps(state, indent=2))
                return
        path = t3_checkout(root, state, reported)
    else:
        require(reported is None and Path(state["path"]) == path,
                "Issue workspace or ledger version mismatch. Reconcile manually.")

    if state["phase"] in ("initializing", "handoff"):
        require(args.action in ("start", "resume"), "Resume initialization first.")
        if state["phase"] == "initializing" and not path.exists():
            if args.action == "resume":
                check_branch(root, state["branch"])
            git(root, "worktree", "add", "--no-track", "-b", state["branch"], str(path), state["base"])
        verify_checkout(path, common, state)
        state["path"] = str(path)
        state["phase"] = "implement"
        save(history, index, state)
    else:
        verify_checkout(path, common, state)
        if args.action == "check-publish":
            check_publish(root, path, state, args.sha)
        elif args.action != "resume":
            advance(state, path, args)
            save(history, index, state)
        elif state["phase"] in ASSESSMENT_PHASES:
            review = state["reviews"][-1]
            head = git(path, "rev-parse", "HEAD")
            base = live_base(state, head)
            if (review["sha"], review["base"]) != (head, base):
                review["stale"] = True
                state["phase"] = "stale"
                save(history, index, state)
            elif state["phase"] in ("verified", "complete", "dispute"):
                verify_submission(state, review, review["id"])
    print(json.dumps(state, indent=2))


if __name__ == "__main__":
    try:
        main(parse_args())
    except (OSError, ValueError, KeyError, TypeError, subprocess.CalledProcessError) as error:
        sys.exit(f"Workflow stopped. {error}")
