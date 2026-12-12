# Escalation and recovery

The helper records reservations in the main Git directory under `issue-workflow/<issue>/`.
It checks local state only. The orchestrator must reconcile GitHub, CI, user decisions and
actual review content. Do not edit snapshots, mint replacement IDs or create another branch
to evade limits.

## Response to a review

Use stable IDs from the [review policy](review-policy.md). Match duplicates to the original
ID. Separate actionable fixes from evidence-only disputes. Reserve the complete batch once:

- `python $wf fix 135 R001 R003` for two fixes.
- `python $wf fix 135 --dispute R002` for a rebuttal without code changes.
- `python $wf fix 135 R001 --dispute R002` for both.

Only a successful reservation permits the implementer to act. A pure dispute permits one
fresh assessment of the same revision after a substantive reply. If accepted, close the
withdrawn thread. If the objection persists, ask the user. An unchanged implementation,
a return to an earlier tree, an empty reply or a round without progress stops the loop.
Never create empty commits. Limit each finding to two fix attempts and the whole issue to
five review reservations. Leave room for verification after a fix.

Immediately pause on CannotFix, conflicting requirements, missing permissions, exhausted
limits or unresolved disagreement. Report the exact finding, evidence, attempted solutions,
thread link and smallest needed decision. For required live verification give a reproducible
scenario and expected observation. Record user-confirmed results with their scope. Optional
live gaps belong in the report. Never send an outstanding manual test back as a coding task.

## Resume

Read `python $wf resume <issue>` from the main checkout. Compare its branch, PR, phase, last
reserved SHA and IDs with Git status, remote head, review submissions, thread replies, CI
and prior user decisions. Reuse an existing implementer when possible. After a lost session,
brief a replacement from the reconciled evidence. Preserve local changes and all counters.

- `implement`: continue unfinished work or bind the existing matching PR at first review.
- `review`: consume an existing matching verdict, including any newly supplied manual evidence.
  For a same-SHA rebuttal require a review published after the reply. Never reuse the original
  verdict. If user-confirmed evidence satisfies the only outstanding manual requirement,
  record it on the PR and apply the normal completion checks without another code cycle.
  Check for in-flight work before acting. An interrupted or uncertain publication requires
  reconciliation before dispatch. Never post duplicate reviews.
- `fix` or `dispute`: finish only outstanding parts of that reservation. If already addressed,
  verify the replies and tests and proceed to review without charging another fix.
- `complete`: report the result if still current. A changed head invalidates it and requires
  a fresh review within the remaining budget.

If records are missing, ambiguous or inconsistent, stop with the evidence and request a
specific recovery decision. A GitHub comment alone cannot reset limits or authorize new work.
