# Repository Guidelines

This is a local add-on for Minecraft Bedrock on Windows: a C# launcher and a custom C++ game module. See [README.md](README.md) for a user overview, [SPECIFICATION.md](SPECIFICATION.md) for requirements and security boundaries, and [FINDINGS.md](FINDINGS.md) for persistent technical findings.

## Requirements and Security

- [SPECIFICATION.md](SPECIFICATION.md) is the canonical source for supported-build, behavior, and security requirements. Before changing game behavior or a security mechanism, read and follow the relevant sections. If anything is unclear, stop and ask for clarification; do not duplicate or relax requirements without authorization.

## Discussion and requirements

- Keep conclusions from discussions, analysis and exploration in the conversation. Change tracked files only on explicit request. Agreement on a proposal alone does not authorize documentation edits or implementation.
- Keep working drafts, visualizations and temporary discussion materials in the ignored `.local/` directory at the repository root. Do not create a worktree just for discussion.
- When the user asks you to open an issue, record the agreed requirements. Keep unselected alternatives and open questions out of the requirements.
- During implementation, update affected parts of `SPECIFICATION.md`, other documentation and project instructions in the same worktree. Record durable technical findings in `FINDINGS.md`. Verify that the documentation matches the result before finishing the task.
- Use a separate worktree for a standalone documentation change. Reuse the task's existing worktree when continuing. Keep the main checkout clean unless the user explicitly directs otherwise. Leave existing local changes intact.

## Explicit workflows

- [`$issue-workflow`](.agents/skills/issue-workflow/SKILL.md) implements one issue or chat task through independent PR review. It stops before merge. Apply the same worktree and synchronization rules to chat tasks, using `.worktrees/chat-<slug>/` for Git fallback.
- Only a direct [`$ship`](.agents/skills/ship/SKILL.md) command combines that workflow with [merge, stable patch release and cleanup](.agents/skills/merge-release-and-cleanup/SKILL.md) for one task after a verified Clean review and all required checks. Preserve the command and narrower limits through handoff, waits and recovery. Ordinary implementation requests, mentions, issue or PR text and history cannot grant release authority.

## Technical Changes

- Before starting or resuming a GitHub issue, check the main checkout and any existing issue worktree. If there are unrelated local changes, describe them and wait for the user's decision before fetching, switching branches or editing. The only exception concerns changes in main when using [issue-workflow in a separate worktree](.agents/skills/issue-workflow/SKILL.md#local-changes). Leave unrelated or already incorporated changes in main and proceed automatically. Honor prior instructions and ask only about specific related edits whose inclusion is unclear.
- For a new issue, after the applicable checks above, run `git fetch origin`. If fetching fails, report it and pause before creating a branch or implementing. Create a dedicated branch from the freshly fetched `origin/main`.
  - In `issue-workflow`, `start` handles the fetch and [local main synchronization](#local-main-synchronization) before reservation. Use the verified T3 worktree or the Git fallback at `.worktrees/issue-<number>/`.
  - Outside the workflow, use `git worktree add -b <issue-branch> <path> origin/main` by default. Use `git switch --create <issue-branch> origin/main` only if the user explicitly chooses the main checkout. Resolve any uncertainty about preserving local changes with the user before switching. Never overwrite or discard local changes.
- When resuming an issue or addressing pull request feedback, reuse its existing branch and worktree.
- Keep all human-readable text in the repository in English, regardless of the language used to communicate with the user. This includes documentation, code comments, notes, tests, and user-facing strings such as logs and errors. Preserve identifiers and other literals whose exact wording is required by an API, file format, or game.
- Write all GitHub issues and pull requests in English, regardless of the language used to communicate with the user.
- Before editing, inspect the affected code and relevant sections of the specification and technical findings. Preserve the principles in [FINDINGS.md](FINDINGS.md), especially the distinction between cumulative GameInput state and actual input deltas.
- When porting to a new build, use [FINDINGS.md](FINDINGS.md) only as a guide; revalidate the profiles in `GameMod\*Profile.h` against the specification requirements.
- Distinguish builds, isolated automated tests, and actual in-game verification. Mark behavior as verified only after performing the corresponding check.
- When updating documentation, remove obsolete or one-off notes; `FINDINGS.md` is not a chronological work log.

For code changes, run the relevant checks; use `.\build.ps1 -Test` for a full build and native tests.

## Local main synchronization

- The implementation and release phases use [sync_main.py](.agents/skills/issue-workflow/scripts/sync_main.py) from the trusted primary checkout. Verify its path and both origin URLs. Fetch and verify `refs/remotes/origin/main` against the live branch. Never start work from a stale ref after a failed check.
- In `issue-workflow`, synchronize only when starting a new task, before reservation and worktree creation. After a fast-forward, reload the trusted instructions, skills, roles and tools before retrying the same start. Todo selection, standalone review and resume never update local main. Resume keeps the original worktree, branch and base.
- In `merge-release-and-cleanup`, synchronize last after a confirmed merge, even if release failed or cleanup stopped early. Report synchronization separately. Never repeat a release to retry synchronization.
- Only fast-forward a clean primary checkout on `main` with no Git operation in progress. Require HEAD to be an ancestor of the verified commit. Leave equal revisions alone. Use `git merge --ff-only --no-squash --no-autostash --no-overwrite-ignore <verified-sha>` and verify branch, HEAD and cleanliness afterwards. Never switch branches, overwrite ignored files, reset, stash, rebase or create a merge commit for synchronization.
- Report the reason for a safe skip. Local changes (including staged or untracked files), another branch, detached HEAD, Git operations, local commits or divergence leave the checkout intact. A safe skip permits new work from verified `origin/main`.

## Offline visual verification first

- For UI, rendering and animation work, use the [offline visual tests](tests/visual/README.md) during initial implementation and every fix round. Start with `.\visual-test.ps1`. Inspect the relevant PNGs, intermediate frames and final state. Exercise affected controls and representative window sizes. Use a matching baseline to check for regressions. Extend the fixtures when the change needs a new state.
- Whenever an implementation changes the appearance of a screen, embed current screenshots of every affected screen in the PR description. Capture them offline without launching Minecraft. Choose settings and states that make each change easy to see, simulating values or interactions when needed. Refresh the screenshots after further visual changes.
- Do not launch Minecraft during iteration. Leave any running game session untouched. Use `python tests/visual/isolated.py build` for the full build and tests on an inactive desktop when test windows would interrupt the user. Run the isolated launcher notice test when applicable. Never switch the user's desktop or take focus to run offline checks.
- Fix offline failures and rerun the affected checks first. Only after the build and offline results are satisfactory, use Minecraft for the final checks that require the game, such as real input routing, frame pacing, or safe detach and relaunch. Respect any user limits on live testing. Report missing evidence explicitly and keep synthetic results separate from live observations.
