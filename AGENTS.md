# Repository Guidelines

This is a local add-on for Minecraft Bedrock on Windows: a C# launcher and a custom C++ game module. See [README.md](README.md) for a user overview, [SPECIFICATION.md](SPECIFICATION.md) for requirements and security boundaries, and [FINDINGS.md](FINDINGS.md) for persistent technical findings.

## Requirements and Security

- [SPECIFICATION.md](SPECIFICATION.md) is the canonical source for supported-build, behavior, and security requirements. Before changing game behavior or a security mechanism, read and follow the relevant sections. If anything is unclear, stop and ask for clarification; do not duplicate or relax requirements without authorization.

## Technical Changes

- Before starting or resuming work on a GitHub issue, check the working tree. If there are unrelated local changes, describe them to the user and ask how to proceed. Wait for the user's decision before switching branches or editing files. Never overwrite or discard local changes.
- When implementing a GitHub issue for the first time, run `git fetch origin` after checking the working tree and resolving how to handle any unrelated local changes. If the fetch fails, report the failure and pause before creating the branch or starting implementation. After a successful fetch, create a dedicated branch from the updated `origin/main`. For the [interactive issue workflow](.agents/skills/issue-workflow/SKILL.md), use the verified worktree created by T3 handoff when available, or the main repository's `.worktrees/issue-<number>/` for the Git fallback. Leave the main checkout unchanged. Otherwise use `git switch --create <issue-branch> origin/main`.
- When resuming work on an issue or addressing pull request feedback, use the existing branch for that issue.
- Keep all human-readable text in the repository in English, regardless of the language used to communicate with the user. This includes documentation, code comments, notes, tests, and user-facing strings such as logs and errors. Preserve identifiers and other literals whose exact wording is required by an API, file format, or game.
- Write all GitHub issues and pull requests in English, regardless of the language used to communicate with the user.
- Before editing, inspect the affected code and relevant sections of the specification and technical findings. Preserve the principles in [FINDINGS.md](FINDINGS.md), especially the distinction between cumulative GameInput state and actual input deltas.
- When porting to a new build, use [FINDINGS.md](FINDINGS.md) only as a guide; revalidate the profiles in `GameMod\*Profile.h` against the specification requirements.
- Distinguish builds, isolated automated tests, and actual in-game verification. Mark behavior as verified only after performing the corresponding check.
- When updating documentation, remove obsolete or one-off notes; `FINDINGS.md` is not a chronological work log.

For code changes, run the relevant checks; use `.\build.ps1 -Test` for a full build and native tests.

## Offline visual verification first

- For UI, rendering and animation work, use the [offline visual tests](tests/visual/README.md) during initial implementation and every fix round. Start with `.\visual-test.ps1`. Inspect the relevant PNGs, intermediate frames and final state. Exercise affected controls and representative window sizes. Use a matching baseline to check for regressions. Extend the fixtures when the change needs a new state.
- Whenever an implementation changes the appearance of a screen, embed current screenshots of every affected screen in the PR description. Capture them offline without launching Minecraft. Choose settings and states that make each change easy to see, simulating values or interactions when needed. Refresh the screenshots after further visual changes.
- Do not launch Minecraft during iteration. Leave any running game session untouched. Use `python tests/visual/isolated.py build` for the full build and tests on an inactive desktop when test windows would interrupt the user. Run the isolated launcher notice test when applicable. Never switch the user's desktop or take focus to run offline checks.
- Fix offline failures and rerun the affected checks first. Only after the build and offline results are satisfactory, use Minecraft for the final checks that require the game, such as real input routing, frame pacing, or safe detach and relaunch. Respect any user limits on live testing. Report missing evidence explicitly and keep synthetic results separate from live observations.
