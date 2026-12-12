"""Offline integration tests for the issue workflow. No GitHub or model calls."""

import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / ".agents/skills/issue-workflow/scripts/workflow.py"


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


class IssueWorkflowTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        root = Path(temp.name).resolve()
        self.origin = root / "origin"
        self.main = root / "main checkout"
        self.issue = self.main / ".worktrees" / "issue-42"
        git(root, "init", "-b", "main", str(self.origin))
        (self.origin / ".gitignore").write_bytes((ROOT / ".gitignore").read_bytes())
        self.base = commit(self.origin, "base")
        git(root, "clone", str(self.origin), str(self.main))

    def workflow(self, action, *args, error=None):
        result = subprocess.run(
            [sys.executable, SCRIPT, action, "42", *args],
            cwd=self.main, text=True, capture_output=True
        )
        if error is not None:
            self.assertNotEqual(result.returncode, 0)
            self.assertIn(error, result.stderr)
            return
        self.assertEqual(result.returncode, 0, result.stderr)
        return json.loads(result.stdout)

    def test_isolation_and_resume(self):
        latest = commit(self.origin, "updated main")
        user_file = self.main / "local.txt"
        user_file.write_text("pending", encoding="utf-8")
        self.workflow("start", error="local changes")
        self.assertFalse(self.issue.exists())
        state = self.workflow("start", "--allow-dirty-main", "--branch", "fix/42-test")
        self.assertEqual(Path(state["path"]), self.issue)
        self.assertEqual(git(self.issue, "rev-parse", "HEAD"), latest)
        self.assertEqual(git(self.issue, "branch", "--show-current"), "fix/42-test")
        self.assertEqual(git(self.main, "rev-parse", "HEAD"), self.base)
        self.assertEqual(git(self.main, "status", "--porcelain"), "?? local.txt")
        self.assertEqual(user_file.read_text(encoding="utf-8"), "pending")
        self.workflow("start", error="already started")
        self.assertEqual(self.workflow("resume"), state)
        git(self.issue, "switch", "-c", "different")
        self.workflow("resume", error="Unexpected repository or branch")

    def test_failed_fetch(self):
        git(self.main, "remote", "set-url", "origin", str(self.main / "missing"))
        self.workflow("start", error="fetch")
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
        (history / "0001.json").rename(history / "0002.json")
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
        self.workflow("complete", "87", updated, error="no pending review")
        self.workflow("fix", "R001", error="revision changed")
        self.workflow("review", "87", updated)
        self.assertEqual(self.workflow("complete", "87", updated)["phase"], "complete")

    def test_per_finding_limit_and_reversion(self):
        self.workflow("start")
        for index in range(3):
            head = commit(self.issue, f"revision {index}")
            self.workflow("review", "87", head)
            if index < 2:
                self.workflow("fix", "R001")
                self.workflow("fix", "R001", error="No review")
        self.workflow("fix", "R002", "R001", error="exhausted")
        self.assertEqual(self.workflow("resume")["attempts"], {"R001": 2})
        old_tree = commit(self.issue, "revision 0")
        self.workflow("review", "87", old_tree, error="earlier implementation")

    def test_dispute_on_same_commit(self):
        self.workflow("start")
        head = commit(self.issue, "initial")
        self.workflow("review", "87", head)
        self.workflow("fix", "--dispute", "R001")
        self.workflow("review", "87", head)
        self.workflow("fix", "--dispute", "R001", error="remains disputed")
        self.workflow("fix", "R001", error="remains disputed")

    def test_review_limit_across_new_findings(self):
        self.workflow("start")
        for index in range(5):
            head = commit(self.issue, f"revision {index}")
            self.workflow("review", "87", head)
            if index < 4:
                self.workflow("fix", f"R00{index + 1}")
        self.workflow("fix", "R005", error="No review left")
        head = commit(self.issue, "one more")
        self.workflow("review", "87", head, error="Review limit")
        self.assertEqual(len(self.workflow("resume")["reviews"]), 5)


if __name__ == "__main__":
    unittest.main()
