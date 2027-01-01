"""Offline integration tests for the issue workflow. No GitHub or model calls."""

from contextlib import chdir, redirect_stdout
import io
import json
from unittest.mock import patch
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / ".agents/skills/issue-workflow/scripts"))
sys.dont_write_bytecode = True
import sync_main
import workflow as wf


def git(root, *args):
    return subprocess.run(
        ["git", "-C", root, *args], text=True, capture_output=True, check=True
    ).stdout.strip()


def commit(root, text):
    (root / "file.txt").write_text(text, encoding="utf-8")
    git(root, "add", ".gitignore", "file.txt")
    git(root, "-c", "user.name=Tester", "-c", "user.email=test@example.com",
        "-c", "commit.gpgsign=false", "commit", "-m", text)
    return git(root, "rev-parse", "HEAD")


class ProjectSelectionTests(unittest.TestCase):
    def setUp(self):
        self.view = dict(filter='status:Todo,"In Progress"', sortByFields=dict(totalCount=0),
                         groupByFields=dict(totalCount=0),
                         verticalGroupByFields=dict(totalCount=1, nodes=[dict(name="Status")]))

    def item(self, number, status="Todo", repo=wf.REPO, state="OPEN", kind="ISSUE"):
        return dict(type=kind, status=dict(name=status),
                    content=dict(number=number, state=state, repository=dict(nameWithOwner=repo)))

    def page(self, nodes, cursor=None):
        project = dict(title="Bedrock Local Toolkit", view=self.view,
                       items=dict(nodes=nodes, pageInfo=dict(hasNextPage=bool(cursor), endCursor=cursor)))
        return subprocess.CompletedProcess([], 0, stdout=json.dumps(dict(data=dict(user=dict(projectV2=project)))))

    def test_first_todo_in_position_order_across_pages(self):
        first = self.page([self.item(3, "In Progress"), self.item(4, kind="PULL_REQUEST"),
                           self.item(5, kind="DRAFT_ISSUE"), self.item(6, repo="someone/else"),
                           self.item(7, state="CLOSED")], "more")
        second = self.page([self.item(42), self.item(1), self.item(99)])
        with patch.object(subprocess, "run", side_effect=[first, second]) as gh:
            self.assertEqual(wf.next_issue(), 42)
            self.assertEqual(json.loads(gh.call_args.kwargs["input"])["variables"], {"after": "more"})

    def test_no_todo(self):
        with patch.object(subprocess, "run", return_value=self.page([self.item(7, "In Progress")])):
            self.assertIsNone(wf.next_issue())

    def test_cannot_infer_view_order(self):
        for field in ("sortByFields", "groupByFields", "verticalGroupByFields", "filter"):
            changed = 'status:Done' if field == "filter" else dict(totalCount=1, nodes=[dict(name="Priority")])
            with self.subTest(field=field), patch.dict(self.view, {field: changed}), \
                    patch.object(subprocess, "run", return_value=self.page([self.item(42)])):
                with self.assertRaisesRegex(ValueError, "Cannot verify"):
                    wf.next_issue()


class IssueWorkflowTests(unittest.TestCase):
    task = "42"

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        root = Path(temp.name).resolve()
        self.origin = root / "origin"
        self.main = root / "main checkout"
        self.issue = self.main / ".worktrees" / "issue-42"
        self.t3 = root / "T3 worktrees" / "issue 42"
        git(root, "init", "-b", "main", str(self.origin))
        (self.origin / ".gitignore").write_bytes((ROOT / ".gitignore").read_bytes())
        self.base = commit(self.origin, "base")
        git(root, "clone", str(self.origin), str(self.main))

        self.history = self.main / ".git/issue-workflow/42"
        self.origins = {git(self.main, "remote", "get-url", "origin")}
        self.enterContext(patch.object(sync_main, "ORIGINS", self.origins))
        self.enterContext(patch.object(sync_main, "SCRIPT", self.main / sync_main.SCRIPT.relative_to(ROOT)))
        self.reviews = {}
        repo = {"full_name": wf.REPO}
        self.pr = dict(number=87, state="open", base=dict(ref="main", sha=self.base, repo=repo),
                       head=dict(ref="feature/issue-42", sha=self.base, repo=repo))

    def github(self, pr, suffix=""):
        self.assertEqual(pr, 87)
        if not suffix:
            return self.pr
        if suffix.startswith("/reviews?"):
            return list(self.reviews.values())
        return self.reviews[int(suffix.split("/")[-1])]

    def workflow(self, action, *args, error=None):
        argv = ["workflow.py", action, self.task, *args]
        if action == "review":
            argv += ["--publisher", "123"]
            self.pr["head"]["sha"] = args[1]
        output = io.StringIO()
        with (chdir(self.main), redirect_stdout(output), patch.object(sys, "argv", argv),
              patch.object(wf, "github", self.github)):
            if error is not None:
                with self.assertRaisesRegex((ValueError, OSError, subprocess.CalledProcessError), error):
                    wf.main(wf.parse_args())
                return
            wf.main(wf.parse_args())
        return json.loads(output.getvalue())

    def prepare(self, verdict):
        summary = f"**{verdict}**\n\nChecked the current revision."
        draft = self.history / "draft.md"
        draft.write_text(summary + "\n", encoding="utf-8")
        review = self.workflow("prepare", verdict, "--body-file", str(draft))["reviews"][-1]
        body = review["marker"] + "\n" + summary
        number = len(self.reviews) + 1
        self.reviews[number] = dict(id=number, commit_id=review["sha"], user={"id": 123},
                                    state="COMMENTED", submitted_at=wf.now(), body=body)
        return number

    def publish(self, verdict="ChangesRequested"):
        return self.workflow("record", str(self.prepare(verdict)))

    def use_chat(self):
        self.task = "chat-settings-filter"
        self.history = self.history.parent / self.task
        self.issue = self.issue.parent / self.task
        self.pr["head"]["ref"] = "feature/" + self.task

    def test_chat_identity_and_brief(self):
        self.workflow("start", "--brief", "Wrong assignment", error="Only chat")
        for task in ("0", "01", "../42", "chat-", "chat-../x", "chat-a\\b", "chat-x.",
                     "chat-UPPER", "chat-a--b", "chat-a-", "chat-ü", "chat-" + "a" * 60):
            with self.subTest(task=task):
                self.task = task
                self.workflow("start", error="positive issue")
                self.workflow("inspect", error="positive issue")
        self.use_chat()
        self.workflow("start", error="chat brief")
        for brief in (" ", "a\nb", "b" * 501):
            self.workflow("start", "--brief", brief, error="chat brief")
        self.assertFalse(self.history.parent.exists())

    def test_chat_fix_review_and_post_merge_inspection(self):
        self.use_chat()
        with patch.object(wf, "next_issue", side_effect=AssertionError):
            state = self.workflow("start", "--brief", "Filter settings")
        self.assertEqual(state["task"], self.task)
        self.assertIsNone(state["issue"])
        self.assertEqual(state["brief"], "Filter settings")
        self.assertEqual(Path(state["path"]), self.issue)
        self.workflow("start", "--brief", "Other work", error="already started")
        self.assertEqual(self.workflow("resume"), state)
        head = commit(self.issue, "filter")
        self.workflow("check-publish", head)
        self.workflow("review", "87", head)
        self.publish()
        self.workflow("fix", "R001")
        self.assertEqual(self.workflow("resume")["attempts"], {"R001": 1})
        head = commit(self.issue, "handle empty filter")
        self.workflow("review", "87", head)
        self.publish("Clean")
        done = self.workflow("complete", "87", head)
        self.assertEqual(self.workflow("resume"), done)
        self.pr.update(state="closed", merged=True)
        git(self.main, "worktree", "remove", str(self.issue))
        self.assertEqual(self.workflow("inspect"), done)
        self.reviews[2]["body"] = "edited"
        self.workflow("inspect", error="authorized submission")

    def test_chat_handoff_preserves_reservation(self):
        self.use_chat()
        args = ("--brief", "Filter settings", "--t3-handoff")
        latest = commit(self.origin, "updated main")
        self.assertEqual(self.workflow("start", *args)["phase"], "reload")
        pending = self.workflow("start", *args)
        self.assertEqual(self.workflow("inspect"), pending)
        git(self.main, "worktree", "add", "-b", pending["branch"], str(self.t3), latest)
        ready = self.workflow("resume", "--worktree", str(self.t3))
        self.assert_clean_checkout(ready, self.t3, "feature/chat-settings-filter", latest)
        self.assertEqual(self.workflow("resume"), ready)
        self.assertEqual(ready["brief"], "Filter settings")

    def test_legacy_numeric_history(self):
        state = self.workflow("start")
        self.assertEqual(state["issue"], 42)
        state.pop("task", None)
        (self.history / "0002.json").write_text(json.dumps(state), encoding="utf-8")
        self.assertEqual(self.workflow("resume"), state)
        self.workflow("review", "87", self.base)
        self.publish("AwaitingManualVerification")
        done = self.workflow("complete", "87", self.base, "--manual-verified")
        self.assertEqual(done["phase"], "complete")
        self.assertEqual(self.workflow("inspect")["reviews"][-1]["verdict"], "AwaitingManualVerification")

    def test_next_does_not_reserve_or_start_issue(self):
        commit(self.origin, "updated main")
        output = io.StringIO()
        with (chdir(self.main), redirect_stdout(output), patch.object(sys, "argv", ["workflow.py", "next"]),
              patch.object(wf, "next_issue", return_value=42)):
            wf.main(wf.parse_args())
        self.assertEqual(json.loads(output.getvalue()), {"issue": 42})
        self.assertEqual(git(self.main, "rev-parse", "HEAD"), self.base)
        self.assertEqual(git(self.main, "rev-parse", "refs/remotes/origin/main"), self.base)
        self.assertFalse(self.history.exists())
        self.assertFalse(self.issue.exists())

    def sync(self):
        # Exercise the standalone entry point used after cleanup.
        output = io.StringIO()
        with chdir(self.main), redirect_stdout(output):
            sync_main.main()
        return json.loads(output.getvalue())

    def test_post_cleanup_fast_forward_and_noop(self):
        latest = commit(self.origin, "updated main")
        git(self.main, "config", "branch.main.mergeOptions", "--squash")
        git(self.main, "config", "merge.autoStash", "true")
        ignored = self.main / ".local/notes.md"
        ignored.parent.mkdir()
        ignored.write_bytes(b"draft")
        self.assertEqual(self.sync(), dict(status="updated", before=self.base, base=latest))
        self.assertEqual(git(self.main, "symbolic-ref", "HEAD"), "refs/heads/main")
        self.assertEqual(git(self.main, "rev-parse", "HEAD"), latest)
        self.assertEqual(git(self.main, "status", "--porcelain"), "")
        self.assertEqual(ignored.read_bytes(), b"draft")
        log = git(self.main, "reflog")
        self.assertEqual(self.sync(), dict(status="current", before=latest, base=latest))
        self.assertEqual(git(self.main, "reflog"), log)
        self.assertFalse(self.history.exists())

    def test_reload_before_reservation_and_resume_pins_original_base(self):
        latest = commit(self.origin, "updated main")
        result = self.workflow("start")
        self.assertEqual(result["phase"], "reload")
        self.assertEqual(result["main_sync"], dict(status="updated", before=self.base, base=latest))
        self.assertFalse(self.history.exists())
        self.assertFalse(self.issue.exists())
        self.assertFalse(git(self.main, "branch", "--list", "feature/issue-42"))
        state = self.workflow("start")
        self.assert_clean_checkout(state, self.issue, "feature/issue-42", latest)
        commit(self.origin, "later")
        git(self.main, "fetch", "origin")
        self.assertEqual(self.workflow("resume"), state)
        self.assert_clean_checkout(state, self.issue, "feature/issue-42", latest)
        self.assertEqual(git(self.main, "rev-parse", "HEAD"), latest)

    def test_t3_reload_and_resume(self):
        latest = commit(self.origin, "updated main")
        self.assertEqual(self.workflow("start", "--t3-handoff")["phase"], "reload")
        self.assertFalse(self.history.exists())
        pending = self.workflow("start", "--t3-handoff")
        self.assertEqual(pending["phase"], "handoff")
        self.assertEqual(pending["base"], latest)
        git(self.main, "worktree", "add", "-b", pending["branch"], str(self.t3),
            "refs/remotes/origin/main")
        commit(self.origin, "later")
        git(self.main, "fetch", "origin")
        ready = self.workflow("resume", "--worktree", str(self.t3))
        self.assertEqual(self.workflow("resume"), ready)
        self.assert_clean_checkout(ready, self.t3, "feature/issue-42", latest)
        self.assertEqual(git(self.main, "rev-parse", "HEAD"), latest)

    def test_independent_local_edits(self):
        latest = commit(self.origin, "updated main")
        for kind in ("untracked", "unstaged", "staged"):
            with self.subTest(kind=kind):
                path = self.main / ("notes.md" if kind == "untracked" else "file.txt")
                path.write_bytes(b"local")
                if kind == "staged":
                    git(self.main, "add", "file.txt")
                status = git(self.main, "status", "--porcelain")
                result = self.sync()
                self.assertEqual(result["status"], "skipped")
                self.assertIn(kind, result["reason"].lower())
                self.assertEqual(result["base"], latest)
                self.assertEqual(git(self.main, "rev-parse", "HEAD"), self.base)
                self.assertEqual(git(self.main, "status", "--porcelain"), status)
                self.assertEqual(path.read_bytes(), b"local")
                if kind == "untracked":
                    path.unlink()

    def test_ignored_collision_preserves_data_and_allows_issue(self):
        name = ".local/notes.md"
        for root, data in ((self.main, b"private"), (self.origin, b"upstream")):
            (root / ".local").mkdir()
            (root / name).write_bytes(data)
        git(self.origin, "add", "-f", name)
        latest = commit(self.origin, "updated main")
        state = self.workflow("start")
        self.assertEqual(state["main_sync"]["status"], "skipped")
        self.assertEqual((self.main / name).read_bytes(), b"private")
        self.assertEqual(git(self.main, "rev-parse", "HEAD"), self.base)
        self.assertEqual(git(self.main, "status", "--porcelain"), "")
        self.assert_clean_checkout(state, self.issue, "feature/issue-42", latest)

    def test_other_branch_and_detached_head(self):
        latest = commit(self.origin, "updated main")
        git(self.main, "switch", "-c", "other")
        self.assertIn("other", self.sync()["reason"])
        self.assertEqual(git(self.main, "branch", "--show-current"), "other")
        self.assertEqual(git(self.main, "rev-parse", "HEAD"), self.base)
        git(self.main, "switch", "--detach")
        state = self.workflow("start")
        self.assertIn("Detached", state["main_sync"]["reason"])
        self.assertEqual(git(self.main, "branch", "--show-current"), "")
        self.assertEqual(git(self.main, "rev-parse", "HEAD"), self.base)
        self.assert_clean_checkout(state, self.issue, "feature/issue-42", latest)

    def test_git_operations(self):
        commit(self.origin, "updated main")
        for name in ("MERGE_HEAD", "CHERRY_PICK_HEAD", "REVERT_HEAD", "BISECT_START",
                     "rebase-apply", "rebase-merge", "sequencer"):
            with self.subTest(marker=name):
                marker = self.main / ".git" / name
                directory = name.islower()
                if directory:
                    marker.mkdir()
                else:
                    marker.write_text(self.base, encoding="ascii")
                result = self.sync()
                self.assertEqual(result["status"], "skipped")
                self.assertIn("operation", result["reason"])
                self.assertEqual(git(self.main, "rev-parse", "HEAD"), self.base)
                if directory:
                    marker.rmdir()
                else:
                    marker.unlink()

    def test_local_commits_and_divergence(self):
        local = commit(self.main, "private work")
        self.assertIn("ahead", self.sync()["reason"])
        latest = commit(self.origin, "updated main")
        state = self.workflow("start")
        self.assertIn("Diverged", state["main_sync"]["reason"])
        self.assertEqual(git(self.main, "rev-parse", "HEAD"), local)
        self.assertEqual((self.main / "file.txt").read_bytes(), b"private work")
        self.assert_clean_checkout(state, self.issue, "feature/issue-42", latest)

    def test_rejects_wrong_checkout_and_source(self):
        commit(self.origin, "updated main")
        git(self.main, "worktree", "add", "-b", "other", str(self.t3))
        with chdir(self.t3), self.assertRaisesRegex(ValueError, "main checkout"):
            sync_main.main()
        with patch.object(sync_main, "SCRIPT", self.t3 / "sync_main.py"):
            self.workflow("start", error="main checkout")
        git(self.main, "remote", "set-url", "origin", "wrong")
        self.workflow("start", error="Unexpected origin")
        self.assertFalse(self.history.exists())
        self.assertEqual(git(self.main, "rev-parse", "HEAD"), self.base)

    def test_remote_moves_between_fetch_and_verification(self):
        original = sync_main.git

        def move_remote(root, *args):
            if args[0] == "ls-remote":
                commit(self.origin, "new tip")
            return original(root, *args)

        with patch.object(sync_main, "git", move_remote):
            self.workflow("start", "--t3-handoff", error="Fetched main changed")
        self.assertFalse(self.history.exists())
        self.assertEqual(git(self.main, "rev-parse", "HEAD"), self.base)

    def test_failed_post_update_check_cannot_reserve(self):
        latest = commit(self.origin, "updated main")
        original = sync_main.git

        def edit_after_merge(root, *args):
            result = original(root, *args)
            if args[0] == "merge":
                (root / "notes.md").write_bytes(b"new local work")
            return result

        with patch.object(sync_main, "git", edit_after_merge):
            self.workflow("start", error="after fast-forward")
        self.assertFalse(self.history.exists())
        self.assertFalse(self.issue.exists())
        self.assertEqual(git(self.main, "rev-parse", "HEAD"), latest)
        self.assertEqual((self.main / "notes.md").read_bytes(), b"new local work")

    def prepare_local_changes(self):
        tracked = self.main / "file.txt"
        tracked.write_bytes(b"staged edit")
        git(self.main, "add", "file.txt")
        tracked.write_bytes(b"working copy edit")
        (self.main / "local.txt").write_bytes(b"untracked draft")
        return commit(self.origin, "updated main")

    def assert_main_preserved(self):
        self.assertEqual(git(self.main, "branch", "--show-current"), "main")
        self.assertEqual(git(self.main, "rev-parse", "HEAD"), self.base)
        self.assertEqual(git(self.main, "status", "--porcelain", "--untracked-files=all"),
                         "MM file.txt\n?? local.txt")
        self.assertEqual(git(self.main, "show", ":file.txt"), "staged edit")
        self.assertEqual((self.main / "file.txt").read_bytes(), b"working copy edit")
        self.assertEqual((self.main / "local.txt").read_bytes(), b"untracked draft")

    def assert_clean_checkout(self, state, path, branch, latest):
        self.assertEqual(state["phase"], "implement")
        self.assertEqual(Path(state["path"]), path)
        self.assertEqual(state["branch"], branch)
        self.assertEqual(state["base"], latest)
        self.assertEqual(git(path, "branch", "--show-current"), branch)
        self.assertEqual(git(path, "rev-parse", "HEAD"), latest)
        self.assertEqual(git(path, "status", "--porcelain", "--untracked-files=all"), "")
        self.assertEqual((path / "file.txt").read_bytes(), b"updated main")
        self.assertFalse((path / "local.txt").exists())

    def test_isolation_and_resume(self):
        latest = self.prepare_local_changes()
        state = self.workflow("start", "--branch", "fix/42-test")
        self.assertEqual(state["main_sync"]["status"], "skipped")
        self.assert_main_preserved()
        self.assert_clean_checkout(state, self.issue, "fix/42-test", latest)
        self.workflow("start", error="already started")
        self.assertEqual(self.workflow("resume"), state)
        self.assert_main_preserved()
        self.assert_clean_checkout(state, self.issue, "fix/42-test", latest)
        git(self.issue, "switch", "-c", "different")
        self.workflow("resume", error="Unexpected repository or branch")

    def test_t3_handoff_and_resume_through_completion(self):
        latest = self.prepare_local_changes()
        pending = self.workflow("start", "--t3-handoff")
        self.assertEqual(pending["main_sync"]["status"], "skipped")
        self.assert_main_preserved()
        self.assertEqual(pending["phase"], "handoff")
        self.assertEqual(pending["base"], latest)
        self.assertIsNone(pending["path"])
        self.assertEqual(self.workflow("resume"), pending)
        self.workflow("start", error="already started")
        self.workflow("check-publish", latest, error="handoff first")
        self.assertFalse(self.issue.exists())
        self.assertFalse(git(self.main, "branch", "--list", pending["branch"]))

        # Simulate the host creating its own checkout before the next turn.
        git(self.main, "worktree", "add", "-b", pending["branch"], str(self.t3), latest)
        self.assertEqual(self.workflow("resume"), pending)
        ready = self.workflow("resume", "--worktree", str(self.t3))
        self.assert_clean_checkout(ready, self.t3, "feature/issue-42", latest)
        self.assertEqual(self.workflow("resume", "--worktree", str(self.t3)), ready)
        self.assertEqual(self.workflow("resume"), ready)
        self.assert_main_preserved()
        self.assertFalse(self.issue.exists())
        head = commit(self.t3, "implementation")
        self.assertEqual(self.workflow("resume"), ready)
        self.workflow("check-publish", head)
        self.workflow("review", "87", head)
        self.publish("Clean")
        self.assertEqual(self.workflow("complete", "87", head)["phase"], "complete")
        self.assert_main_preserved()

    def test_t3_rejects_mismatched_and_dirty_checkouts(self):
        pending = self.workflow("start", "--t3-handoff", "--branch", "fix/42-test")
        for path in (".", str(self.main)):
            self.workflow("resume", "--worktree", path, error="absolute T3 worktree")
        self.workflow("resume", "--worktree", str(self.origin), error="registered worktree")
        git(self.main, "worktree", "add", "-b", "unrelated", str(self.t3), self.base)
        self.workflow("resume", "--worktree", str(self.t3), error="registered worktree")
        git(self.t3, "switch", "-c", pending["branch"])
        local = self.t3 / "pending.txt"
        local.write_text("pending", encoding="utf-8")
        self.workflow("resume", "--worktree", str(self.t3), error="worktree is dirty")
        self.assertEqual(local.read_text(encoding="utf-8"), "pending")
        self.assertEqual(self.workflow("resume"), pending)
        local.unlink()
        self.workflow("resume", "--worktree", str(self.t3))
        self.workflow("resume", "--worktree", str(self.origin), error="recorded path")
        git(self.t3, "switch", "unrelated")
        self.workflow("resume", error="registered worktree")

    def test_t3_rejects_main_advancing_during_handoff(self):
        pending = self.workflow("start", "--t3-handoff")
        latest = commit(self.origin, "main changed during handoff")
        git(self.main, "fetch", "origin")
        git(self.main, "worktree", "add", "-b", pending["branch"], str(self.t3), latest)
        self.workflow("resume", "--worktree", str(self.t3), error="reserved base")
        self.assertEqual(self.workflow("resume"), pending)
        self.assertEqual(git(self.t3, "rev-parse", "HEAD"), latest)
        self.assertFalse(self.issue.exists())

    def test_git_checkout_cannot_be_rebound_to_t3(self):
        state = self.workflow("start")
        self.workflow("resume", "--worktree", str(self.t3), error="workspace or ledger")
        self.assertEqual(self.workflow("resume"), state)

    def test_failed_fetch(self):
        git(self.main, "remote", "set-url", "origin", str(self.main / "missing"))
        self.origins.add(git(self.main, "remote", "get-url", "origin"))
        self.workflow("start", error="fetch")
        self.assertFalse(self.history.exists())
        self.assertEqual(git(self.main, "rev-parse", "HEAD"), self.base)
        self.assertFalse(self.issue.exists())
        self.assertFalse(git(self.main, "branch", "--list", "feature/issue-42"))

    def test_remote_branch_after_clone(self):
        git(self.origin, "branch", "feature/issue-42")
        self.workflow("start", error="Branch already exists")
        self.assertFalse(self.issue.exists())
        self.assertFalse(git(self.main, "branch", "--list", "feature/issue-42"))

    def test_dirty_worktree_and_incomplete_history(self):
        self.workflow("start")
        pending = self.issue / "pending.txt"
        pending.write_text("pending", encoding="utf-8")
        self.workflow("review", "87", self.base, error="worktree is dirty")
        self.assertEqual(self.workflow("resume")["reviews"], [])
        self.assertEqual(pending.read_text(encoding="utf-8"), "pending")
        history = self.main / ".git/issue-workflow/42"
        (history / "0001.json").rename(history / "0003.json")
        self.workflow("resume", error="Incomplete local history")

    def test_current_revision_and_clean_handoff(self):
        self.workflow("start")
        head = commit(self.issue, "implementation")
        self.workflow("review", "87", self.base, error="live PR SHA")
        self.workflow("review", "87", head)
        self.workflow("review", "87", head, error="No new tree")
        self.workflow("complete", "88", head, error="PR mismatch")
        updated = commit(self.issue, "external change")
        self.workflow("complete", "87", head, error="live PR SHA")
        self.workflow("complete", "87", updated, error="revision changed")
        self.workflow("fix", "R001", error="revision changed")
        self.workflow("review", "87", updated)
        self.publish("Clean")
        self.assertEqual(self.workflow("complete", "87", updated)["phase"], "complete")

    def test_per_finding_limit_and_reversion(self):
        self.workflow("start")
        for index in range(3):
            head = commit(self.issue, f"revision {index}")
            self.workflow("review", "87", head)
            self.publish()
            if index < 2:
                self.workflow("fix", "R001")
                self.workflow("fix", "R001", error="No verified review")
        self.workflow("fix", "R002", "R001", error="exhausted")
        self.assertEqual(self.workflow("resume")["attempts"], {"R001": 2})
        old_tree = commit(self.issue, "revision 0")
        self.workflow("review", "87", old_tree, error="earlier implementation")

    def test_dispute_on_same_commit(self):
        self.workflow("start")
        head = commit(self.issue, "initial")
        self.workflow("review", "87", head)
        self.publish()
        self.workflow("fix", "--dispute", "R001")
        self.workflow("review", "87", head)
        self.workflow("record", "1", error="No pending publication")
        self.prepare("ChangesRequested")
        self.workflow("record", "1", error="authorized submission")
        self.workflow("record", "2")
        self.workflow("fix", "--dispute", "R001", error="remains disputed")
        self.workflow("fix", "R001", error="remains disputed")

    def test_review_limit_across_new_findings(self):
        self.workflow("start")
        for index in range(5):
            head = commit(self.issue, f"revision {index}")
            self.workflow("review", "87", head)
            self.publish()
            if index < 4:
                self.workflow("fix", f"R00{index + 1}")
        self.workflow("fix", "R005", error="No review left")
        head = commit(self.issue, "one more")
        self.workflow("review", "87", head, error="Review limit")
        resumed = self.workflow("resume")
        self.assertEqual(resumed["phase"], "stale")
        self.assertEqual(len(resumed["reviews"]), 5)

    def test_base_advance_during_dispute_on_resume(self):
        self.workflow("start")
        head = commit(self.issue, "implementation")
        self.workflow("review", "87", head)
        self.publish()
        self.workflow("fix", "--dispute", "R001")
        self.pr["base"]["sha"] = commit(self.origin, "main advanced")
        resumed = self.workflow("resume")
        self.assertEqual(resumed["phase"], "stale")
        self.assertTrue(resumed["reviews"][0]["stale"])
        state = self.workflow("review", "87", head)
        self.assertEqual(len(state["reviews"]), 2)
        self.assertEqual(state["reviews"][-1]["base"], self.pr["base"]["sha"])
        self.publish()
        self.workflow("fix", "--dispute", "R001", error="remains disputed")

    def test_replacement_head_during_dispute_without_resume(self):
        self.workflow("start")
        head = commit(self.issue, "implementation")
        self.workflow("review", "87", head)
        self.publish()
        self.workflow("fix", "--dispute", "R001")
        git(self.issue, "-c", "user.name=Tester", "-c", "user.email=test@example.com",
            "commit", "--amend", "--no-gpg-sign", "-m", "new message")
        replacement = git(self.issue, "rev-parse", "HEAD")
        state = self.workflow("review", "87", replacement)
        self.assertTrue(state["reviews"][0]["stale"])
        self.assertEqual(len(state["reviews"]), 2)
        self.assertEqual(state["disputes"], ["R001"])

    def test_pinned_main_despite_narrow_fetch_and_ambiguous_tag(self):
        git(self.main, "tag", "origin/main")
        git(self.main, "config", "remote.origin.fetch", "+refs/heads/topic:refs/remotes/origin/topic")
        latest = commit(self.origin, "updated")
        self.assertEqual(self.workflow("start")["phase"], "reload")
        self.assertEqual(self.workflow("start")["base"], latest)
        self.assertEqual(git(self.issue, "rev-parse", "HEAD"), latest)

    def test_wrong_push_target(self):
        git(self.main, "remote", "set-url", "--push", "origin", "wrong")
        self.workflow("start", error="Unexpected origin")
        self.assertFalse(self.issue.exists())

    def test_publication_checks_exact_revision_and_ci_on_both_branches(self):
        self.workflow("start")
        head = commit(self.issue, "ordinary code")
        self.workflow("check-publish", self.base, error="differs from HEAD")
        self.workflow("check-publish", head)
        for root, name in [(self.origin, ".github/actions/local/action.yml"),
                           (self.issue, ".github/workflows/new.yml")]:
            config = root / name
            config.parent.mkdir(parents=True)
            config.write_text("name: changed", encoding="utf-8")
            git(root, "add", name)
            changed = commit(root, "CI change")
            if root == self.issue:
                head = changed
            self.workflow("check-publish", head, error="CI definitions changed")
            if root == self.origin:
                git(root, "rm", name)
                commit(root, "restore CI")
                self.workflow("check-publish", head)

    def interrupt_start(self):
        save = wf.save

        def fail_final(history, index, state):
            if index == 2:
                raise OSError("interrupted")
            save(history, index, state)

        with patch.object(wf, "save", fail_final):
            self.workflow("start", error="interrupted")

    def test_resume_interrupted_checkout(self):
        self.interrupt_start()
        pending = self.issue / "file.txt"
        pending.write_text("pending edit", encoding="utf-8")
        self.assertEqual(self.workflow("resume")["phase"], "implement")
        self.assertEqual(pending.read_text(encoding="utf-8"), "pending edit")

    def test_wrong_base_after_interruption(self):
        self.interrupt_start()
        changed = commit(self.issue, "changed")
        self.workflow("resume", error="reserved base")
        self.assertEqual(git(self.issue, "rev-parse", "HEAD"), changed)

    def test_replacement_sha_vs_unchanged_fix(self):
        self.workflow("start")
        head = commit(self.issue, "revision")
        self.workflow("review", "87", head)

        def amend(message):
            git(self.issue, "-c", "user.name=Tester", "-c", "user.email=test@example.com",
                "commit", "--amend", "--no-gpg-sign", "-m", message)
            return git(self.issue, "rev-parse", "HEAD")

        replacement = amend("message only")
        self.pr["head"]["sha"] = replacement
        self.assertEqual(self.workflow("resume")["phase"], "stale")
        reviews = self.workflow("review", "87", replacement)["reviews"]
        self.assertTrue(reviews[0]["stale"])
        self.assertEqual(len(reviews), 2)
        self.publish()
        self.workflow("fix", "R001")
        self.workflow("review", "87", amend("no actual fix"), error="No new tree")

    def test_review_receipt_and_live_metadata(self):
        self.workflow("start")
        self.workflow("review", "87", self.base)
        self.workflow("fix", "R001", error="No verified")
        self.workflow("complete", "87", self.base, error="No verified")
        review = self.reviews[self.prepare("Clean")]
        for wrong in (dict(id=2), dict(user={"id": 321}), dict(commit_id="wrong"),
                      dict(body="Clean"), dict(state="PENDING"), dict(submitted_at="2000-01-01T00:00:00Z")):
            with patch.dict(review, wrong):
                self.workflow("record", "1", error="authorized submission")
        self.reviews[2] = dict(review, id=2)
        self.workflow("record", error="Uncertain publication")
        del self.reviews[2]
        verified = self.workflow("record")["reviews"][-1]
        self.assertEqual(verified["id"], 1)
        self.assertEqual(verified["verdict"], "Clean")
        self.workflow("fix", "R001", error="No actionable")
        with patch.dict(review, state="DISMISSED"):
            self.workflow("complete", "87", self.base, error="authorized submission")
        with patch.dict(self.pr["base"], ref="other"):
            self.workflow("resume", error="PR target")
        self.pr["base"]["sha"] = "changed"
        self.workflow("complete", "87", self.base, error="PR base changed")
        self.assertTrue(self.workflow("review", "87", self.base)["reviews"][0]["stale"])

    def test_sensitive_blocker(self):
        self.workflow("start")
        self.workflow("review", "87", self.base)
        self.publish("NeedsDecision")
        self.workflow("complete", "87", self.base, "--manual-verified", error="still blocks")
        self.workflow("fix", "R001", error="No actionable")
        self.workflow("review", "87", self.base, error="Awaiting maintainer")
        self.workflow("review", "87", self.base, "--decision-resolved")
        self.publish("Clean")
        self.workflow("complete", "87", self.base)

    def test_edited_visible_summary_cannot_authorize_completion(self):
        self.workflow("start")
        self.workflow("review", "87", self.base)
        item = self.reviews[self.prepare("Clean")]
        original = item["body"]
        item["body"] = original.replace("**Clean**", "**ChangesRequested**")
        self.workflow("record", error="authorized submission")
        item["body"] = original.replace("\n", "\r\n")
        self.workflow("record", "1")
        item["body"] += "\nNew blocker"
        self.workflow("resume", error="authorized submission")
        self.workflow("complete", "87", self.base, error="authorized submission")

    def test_edited_visible_summary_cannot_authorize_fix(self):
        self.workflow("start")
        self.workflow("review", "87", self.base)
        self.publish()
        self.reviews[1]["body"] += "\nAdditional scope"
        self.workflow("fix", "R001", error="authorized submission")


if __name__ == "__main__":
    unittest.main()
