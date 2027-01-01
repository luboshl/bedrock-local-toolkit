# Interactive Codex workflow

Open the main checkout on a dedicated Windows test machine in a trusted Codex session with GPT-6.3 Astra High, GitHub access, Git and Python 3.11+. The [issue workflow](../.agents/skills/issue-workflow/SKILL.md) uses Codex exclusively. The trusted implementer edits, builds, tests and commits in a dedicated issue worktree. It can inherit full local access. Its scope relies on instructions, so keep unrelated data and secrets away from this environment.

For a new task in T3 Code, start the chat in the project root. When T3 offers worktree handoff, the orchestrator moves that same chat to the new feature branch and continues there automatically. T3 chooses the worktree directory. The helper verifies the checkout against the reserved branch and commit before implementation. The main checkout still supplies the trusted workflow, roles and helper.

In the ChatGPT desktop app, Codex CLI or any session without these T3 tools, Git creates `.worktrees/issue-<number>/` and the chat stays where it started. This also applies if the T3 chat already has a worktree. Resuming an issue reuses its recorded checkout. To see an existing branch in T3, select its worktree manually if needed. If a move was interrupted, use the original command with `resume <ID>`.

## Local changes

The orchestrator checks main, branches, worktrees and work in progress first. With automatic selection it waits until it has read the selected issue to assess relevance. It checks staged edits, unstaged edits and untracked files separately. Two edits in the same specification can belong to different tasks.

Unrelated changes stay in main without a prompt. The same applies to content already in the base or issue. The orchestrator follows earlier instructions through T3 handoff and resume. If a related edit still needs a decision, it identifies the specific parts and asks before reserving the issue or continuing. If you want to prepare main yourself, it waits before reservation and worktree creation.

The helper starts new work from freshly fetched `origin/main` and copies no local edits. During implementation, only approved parts still missing from the verified issue worktree are incorporated there. See [local change handling](../.agents/skills/issue-workflow/SKILL.md#local-changes) and the [project rules for discussion and documentation](../AGENTS.md#discussion-and-requirements).

## Local main synchronization

Before reserving a new task, `start` uses [sync_main.py](../.agents/skills/issue-workflow/scripts/sync_main.py) from the trusted primary checkout. The helper verifies the checkout and both origin URLs, fetches the exact remote main ref and verifies its SHA against GitHub. Both Git and T3 use that verified revision. A failed fetch or source check stops the start.

A clean `main` behind origin advances by fast-forward only. The helper verifies the resulting branch, SHA and clean status. The `reload` response means no reservation or worktree exists yet. The orchestrator reloads the updated instructions, skills, roles and tools and retries the same task. Selecting a Todo, reviewing a PR separately and resuming an existing task leave local main alone. Resume retains the original checkout, branch and base.

Equal revisions need no update. Staged, unstaged or untracked changes, another branch, detached HEAD, a Git operation, local commits or diverged history cause a safe skip with a reason. Git also protects ignored files from overwrite. A safe skip still allows the task to start from verified `origin/main`.

The [merge and release skill](../.agents/skills/merge-release-and-cleanup/SKILL.md#synchronize-local-main-last) runs the same helper last after a confirmed merge, even if release failed or cleanup stopped early. It reports synchronization separately. A local synchronization problem never warrants repeating a release.

## Testing and publication

**Live tests can change existing worlds.** The implementer may launch Minecraft and the launcher, take control of a game in progress, change and save existing local worlds and capture screenshots without further confirmation. This permission covers testing. The toolkit itself must still leave saved worlds untouched.

The implementer can use Computer Use or scripted input. For scripted input, [Show-ControlBorder.ps1](../.agents/skills/issue-workflow/scripts/Show-ControlBorder.ps1) shows a blue, click-through border on each screen while the script controls the desktop. The border disappears when the sequence ends, including on errors. It may appear at the edges of desktop screenshots. Computer Use handles its own visual feedback.

If the implementer starts or reuses Minecraft, it saves and quits any open world, closes the game and verifies that the process exited before handing back the work. This applies to every implementation and fix round, even when testing fails or is blocked.

Only the orchestrator pushes and publishes to GitHub. Each revision gets a fresh GPT-6.2 Sol High reviewer. When the host cannot enforce read-only isolation, the reviewer follows explicit instructions restricting access to the assigned material. The local helper reads public GitHub REST metadata to verify review receipts and stops if the API is unavailable or rate-limited.

## Requests

| Request | Action |
| --- | --- |
| `$ship` | Take only the first open Todo in project 3, view 1 through review, merge, stable patch release and cleanup. Stop on empty selection or error. |
| `$ship 135` | Ship issue #135. The workflow discovers its PR separately. |
| `$ship Add a filter to the settings screen` | Ship a chat assignment without creating an issue. |
| `$ship resume 135` or `$ship resume chat-settings-filter` | Resume that task, including remaining authorized steps after merge. |
| `$issue-workflow Add a filter to the settings screen` | Implement and review a chat task. Resume with `$issue-workflow resume chat-settings-filter` using the assigned ID. |
| `$issue-workflow` | Implement the first open Todo issue for this repository, reading [Bedrock Local Toolkit](https://github.com/users/luboshl/projects/3/views/1) from top to bottom and skipping In Progress. |
| `$issue-workflow 135` | Implement issue #135, run checks, push its branch, open a PR and publish review rounds on GitHub. |
| `$issue-workflow resume 135` | Continue the same issue on this machine with its existing branch and remaining attempts. |
| `$issue-workflow review 136` | Publish one independent review of PR #136 without changing code. |

These are example numbers. For issue #135, the workflow includes `Closes #135` in the PR description so GitHub closes the issue when the PR merges into `main`. Standalone reviews leave the description unchanged.

Chat tasks skip project and issue lookup and closing keywords. The orchestrator announces
a unique `chat-<slug>` ID and keeps a short sanitized brief in the same local history
as numbered tasks. Git fallback uses `.worktrees/<chat-ID>/`. T3 verifies the same
reservation after moving the thread. Keep the ID and original conversation for recovery.

## Shipping

An explicit [`$ship`](../.agents/skills/ship/SKILL.md) authorizes both phases for one task.
The issue workflow alone stops before merge. Local-only limits stop before publication.
Use `$issue-workflow review <PR>` for standalone review. Neither `$ship review` nor
`$ship resume` without an ID starts work.

The orchestrator waits for a verified Clean verdict on the current head and main,
resolved findings, required tests, CI and approvals. Any revision change requires
independent review within the remaining budget. Manual verification alone is insufficient.
On success it proceeds directly to [merge and release](../.agents/skills/merge-release-and-cleanup/SKILL.md).
After merge, recovery checks the original authorization, review, merge parents and
existing release activity without needing the worktree. It never retries an uncertain
dispatch. Publication, cleanup and local synchronization have separate outcomes.
A retained branch or failed synchronization does not call for another release.

## Publication and checks

For visual changes, the PR description shows every affected screen. The implementer captures these screenshots offline without launching Minecraft and uses settings or simulated states that make each change clear. The orchestrator updates the images after visual fixes.

Automatic selection uses the local GitHub CLI with `read:project` access. To add it, run `gh auth refresh --hostname github.com --scopes read:project`. To preview the selection without starting work, run `python .agents/skills/issue-workflow/scripts/workflow.py next` from the main checkout. The command returns a null issue for an empty queue and stops on access errors or an unsupported view order.

The workflow pauses for unresolved decisions, required live checks the implementer cannot complete or exhausted limits. Run `python tests/IssueWorkflowTests.py` for temporary-repository checks including synchronization, and `python tests/MergeReleaseAndCleanupTests.py` for offline release checks.
