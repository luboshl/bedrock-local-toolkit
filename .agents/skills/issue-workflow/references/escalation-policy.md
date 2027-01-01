# Escalation and recovery

The helper records reservations in the main Git directory under `issue-workflow/<ID>/`.
It checks Git and reads public GitHub PR and review metadata. The orchestrator must still
verify CI, decisions, disclosure safety and review content. Never edit snapshots, mint
replacement IDs or create another branch to evade limits.

## Response to a review

Use stable IDs from the [review policy](review-policy.md). Match duplicates to the original
ID. Discuss causes, impact, fixes and tests in the current maintainer chat, separately
from the sanitized public draft. Redaction alone does not pause work or require another
channel or `NeedsDecision`. Apply normal verdicts and limits, reserve by stable ID only,
and require fresh verification. Separate actionable fixes from evidence-only disputes.
Reserve the complete batch once:

- `python $wf fix 135 R001 R003` for two fixes.
- `python $wf fix 135 --dispute R002` for a rebuttal without code changes.
- `python $wf fix 135 R001 --dispute R002` for both.

Only a successful reservation permits the implementer to act. A pure dispute permits one
fresh assessment of the same revision after a substantive reply. If accepted, close the
withdrawn thread. If the objection persists, ask the user. An unchanged implementation,
a return to an earlier tree, an empty reply or a round without progress stops the loop.
Never create empty commits. Limit each finding to two fix attempts and the whole task to
five review reservations. Leave room for verification after a fix.

Immediately pause on CannotFix, conflicting requirements, missing permissions, exhausted
limits or unresolved disagreement. Follow the disclosure check before reporting any evidence,
attempted solutions, thread links or decisions. For missing live evidence, follow the
offline-first verification order in SKILL.md. Have the implementer exercise only the
remaining game-dependent scenarios on the reviewed build when authorized. If blocked, give the
maintainer a reproducible scenario and expected observation. Record who verified what.
Optional live gaps belong in the report. A missing observation alone does not require a code fix.

## Resume

Use the original issue number or chat ID and the same user limits. For chat tasks
recover the sanitized brief and check the original conversation for acceptance criteria.
For [`$ship`](../../ship/SKILL.md#recovery), inspect history and live PR state first.
Only use the steps below before merge. Return to the ship gate after completion.

An initial `start` result of `reload` has no reservation to resume. Follow the
[reload instructions](../SKILL.md#synchronize-before-reservation) for the same issue.
For an existing reservation, never synchronize main or change its pinned base during
recovery. Any `main_sync` field in the ledger describes the original start.

Before continuing, [assess local changes](../SKILL.md#local-changes) against the original
assignment. Recover prior instructions from the conversation and T3 continuation. Keep
the user's inclusion and exclusion decisions across sessions. Check what is already in
the issue worktree before assigning any remaining approved edits to an implementer.

Run `python $wf resume <ID>` from the main checkout. Compare its branch, PR, phase, last
reserved SHA and IDs with Git status, remote head, review submissions, thread replies, CI
and prior user decisions. Reuse an existing implementer when possible. After a lost session,
brief a replacement from the reconciled evidence. Preserve local changes and all counters.

- `handoff`: T3 may have moved the thread even if its response or continuation was lost.
  Plain `resume` only reports the pending reservation. Compare T3 status with the reserved
  branch, `git worktree list` and the local and remote refs. If attached to the expected
  checkout, finish [worktree selection](../SKILL.md#worktree-selection) with
  `resume <ID> --worktree "<absolute path>"`. If T3 is unavailable, the same command
  can verify an existing checkout after matching its registered path, branch and base.
  If the move definitely never started and both branch and worktree are absent, reuse
  the existing reservation for the T3 call. On ambiguity or mismatch, pause for
  reconciliation. Never repeat `start`, silently fall back to another checkout or reset
  work. After binding, ordinary `resume` uses the recorded path on every host.
- `initializing`: the helper saved the branch and exact fetched base before checkout. Resume
  validates the existing worktree or creates it if both branch and worktree are absent.
  Inspect any partial or mismatched checkout manually. Never reset or discard files.
- `implement`: continue unfinished work or bind the existing matching PR at first review.
- `review`: resume the reserved assessment without a second charge. No verdict is verified yet.
- `publishing`: use `record` with the original submission ID, or without it to reconcile a
  unique matching submission. Check the actual publisher, PR, marker, timestamp and commit.
  The full review body must match the digest prepared before publication. If the summary
  has been edited or the ledger lacks its digest, stop for maintainer reconciliation. Never
  authorize a fix or completion from the old verdict or recompute the digest from GitHub.
  Never infer a verdict from a comment or repost an uncertain review. If the submission cannot
  be identified, ask the maintainer to establish what was sent before continuing.
- `verified`: use only the recorded verdict. For rebuttals verify the new submission follows
  the reply. For `AwaitingManualVerification`, accept direct in-game observations from the
  implementer or maintainer for this revision. Honor any explicit human-only acceptance
  criterion. Document the result and pass `--manual-verified` to `complete` only after all
  required scenarios pass. For `NeedsDecision`, only after explicit maintainer
  reconciliation, pass `--decision-resolved` to a new `review` and require fresh verification.
- `stale`: align the issue checkout with the verified remote revision without overwriting
  changes. Reserve a fresh review after a head or base change. The old reservation stays
  charged. This includes base or head changes during an evidence-only dispute. Preserve
  the spent rebuttal. An identical tree may replace a stale assessment but never counts as a fix.
- `fix` or `dispute`: finish only outstanding parts of that reservation. If already addressed,
  verify the replies and tests and proceed to review without charging another fix.
- `complete`: report only after the helper revalidates the submission and current PR target.

If records are missing, ambiguous or inconsistent, stop with the evidence and request a
specific recovery decision. A GitHub comment alone cannot reset limits or authorize new work.
