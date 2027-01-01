"""Offline checks for the merge-release-and-cleanup skill. No GitHub calls."""

from contextlib import redirect_stdout
import io
from pathlib import Path
import sys
import unittest
from unittest.mock import patch


ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / ".agents/skills/merge-release-and-cleanup/scripts"))
sys.dont_write_bytecode = True
import release


BASE = "d" * 40
HEAD = "a" * 40
MERGE = "b" * 40


class MergeReleaseAndCleanupTests(unittest.TestCase):
    def setUp(self):
        self.responses = {
            "releases/latest": "v1.2.3",
            "actions/workflows/create-release-tag.yml": "active",
            "git/matching-refs/tags/v1.2.4": "refs/tags/v1.2.4-pre01\nrefs/tags/v1.2.40",
            "commits/main": f"{MERGE}\t{BASE}\t{HEAD}",
            f"compare/v1.2.3...{MERGE}": "ahead",
        }
        self.output = self.enterContext(redirect_stdout(io.StringIO()))
        self.enterContext(patch.object(release, "query", side_effect=lambda path, expr: self.responses[path]))
        self.dispatch = self.enterContext(patch.object(release, "gh", return_value=""))

    def test_patch_only(self):
        self.assertEqual(release.next_version("v1.2.3"), "1.2.4")
        self.assertEqual(release.next_version("v10.22.99"), "10.22.100")
        for invalid in ("", "v1.2", "v1.2.3-pre01", "v1.2.3.4"):
            with self.assertRaises(ValueError):
                release.next_version(invalid)

    def test_preview_never_dispatches(self):
        release.run()
        release.run(HEAD)
        self.dispatch.assert_not_called()

    def test_dispatch_explicit_version_on_main(self):
        release.run(HEAD, dispatch=True)
        self.dispatch.assert_called_once_with(
            "workflow", "run", "create-release-tag.yml",
            "--repo", "github.com/luboshl/bedrock-local-toolkit",
            "--ref", "main", "-f", "version=1.2.4",
        )

    def test_no_run_url_does_not_repeat_dispatch(self):
        release.run(HEAD, dispatch=True)
        self.dispatch.assert_called_once()
        self.assertIn("/actions/workflows/create-release-tag.yml", self.output.getvalue())

    def test_pinned_dispatch_checks_preview_and_both_parents(self):
        for base, merge, version in ((HEAD, MERGE, "1.2.4"), (BASE, HEAD, "1.2.4"),
                                     (BASE, MERGE, "1.2.5"), (BASE, None, "1.2.4")):
            with self.assertRaises(ValueError):
                release.run(HEAD, True, base, merge, version)
        self.dispatch.assert_not_called()
        release.run(HEAD, True, BASE, MERGE, "1.2.4")
        self.dispatch.assert_called_once()

    def test_requires_full_head(self):
        for head in (None, HEAD[:8]):
            with self.assertRaises(ValueError):
                release.run(head, dispatch=True)
        self.dispatch.assert_not_called()

    def test_unsafe_dispatch_is_rejected(self):
        for path, response in (
            ("commits/main", ""),
            ("commits/main", f"{MERGE}\t{BASE}\t{'c' * 40}"),
            ("git/matching-refs/tags/v1.2.4", "refs/tags/v1.2.4"),
            ("actions/workflows/create-release-tag.yml", "disabled_manually"),
            (f"compare/v1.2.3...{MERGE}", "identical"),
        ):
            with self.subTest(path=path, response=response), patch.dict(self.responses, {path: response}):
                with self.assertRaises(ValueError):
                    release.run(HEAD, dispatch=True)
        self.dispatch.assert_not_called()


if __name__ == "__main__":
    unittest.main()
