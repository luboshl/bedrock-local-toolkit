# Interactive Codex workflow

Open the main checkout on a dedicated Windows test machine in a trusted Codex session with GPT-6.3 Astra High, GitHub access, Git and Python 3.11+. The [issue workflow](../.agents/skills/issue-workflow/SKILL.md) uses Codex exclusively. The trusted implementer edits, builds, tests and commits in `.worktrees/issue-<number>/`. It can inherit full local access. Its scope relies on instructions, so keep unrelated data and secrets away from this environment.

**Live tests can change existing worlds.** The implementer may launch Minecraft and the launcher, take control of a game in progress, change and save existing local worlds and capture screenshots without further confirmation. This permission covers testing. The toolkit itself must still leave saved worlds untouched.

The implementer can use Computer Use or scripted input. For scripted input, [Show-ControlBorder.ps1](../.agents/skills/issue-workflow/scripts/Show-ControlBorder.ps1) shows a blue, click-through border on each screen while the script controls the desktop. The border disappears when the sequence ends, including on errors. It may appear at the edges of desktop screenshots. Computer Use handles its own visual feedback.

If the implementer starts or reuses Minecraft, it saves and quits any open world, closes the game and verifies that the process exited before handing back the work. This applies to every implementation and fix round, even when testing fails or is blocked.

Only the orchestrator pushes and publishes to GitHub. Each revision gets a fresh GPT-6.2 Sol High reviewer. Review pauses if the host cannot enforce read-only isolation for that role. The local helper reads public GitHub REST metadata to verify review receipts and stops if the API is unavailable or rate-limited.

| Request | Action |
| --- | --- |
| `$issue-workflow 135` | Implement issue #135, run checks, push its branch, open a PR and publish review rounds on GitHub. |
| `$issue-workflow resume 135` | Continue the same issue on this machine with its existing branch and remaining attempts. |
| `$issue-workflow review 136` | Publish one independent review of PR #136 without changing code. |

These are example numbers. The workflow pauses for unresolved decisions, required live checks the implementer cannot complete or exhausted limits. It leaves merging and issue closure to the maintainer. Run `python tests/IssueWorkflowTests.py` to test the workflow locally with temporary repositories.
