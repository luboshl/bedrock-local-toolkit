# Review policy

Draft in English. Only the orchestrator publishes a GitHub comment review, including when the PR and review share an
identity. A clean verdict is a technical assessment, independent of GitHub branch protection.
Use inline comments for line-specific findings. Put anything outside the diff in the summary.
Keep replies about existing findings in their original threads. Include the reviewed full SHA.

## Disclosure check

Before any publication, both the drafting agent and the orchestrator independently check the
summary, every inline comment, locations, replies, links, patches, logs and attachments for
credentials, personal data and sensitive vulnerability details. Do not copy raw values,
reproduction steps or revealing locations to GitHub, the ledger or general chat. Replace
sensitive material with a generic blocking summary such as "R003 requires private maintainer
review." Omit the inline comment if its location is sensitive. Use `NeedsDecision` and pause.
Provide the minimum necessary evidence only to the maintainer through an authorized private
channel. If none exists, ask for a channel without exposing the evidence. Keep the finding
blocking until the maintainer confirms reconciliation and a fresh review verifies the outcome.

## Findings

The maintainer intentionally trusts the implementer on a dedicated Windows test machine.
Local builds, commits, control of active Minecraft sessions and edits to existing local worlds
are accepted testing capabilities. Evaluate concrete scope violations, exposure of secrets,
unsafe handling of untrusted instructions or missing verification. Restrict reviewer activity
to reading the assigned evidence and drafting a review, including when host isolation is
unavailable. Publication belongs to the orchestrator. The toolkit must obey the saved-world
restrictions in SPECIFICATION.md.

For each finding give a stable ID (`R001`, `R002`, ...), severity, file and line, trigger,
observable consequence, evidence and a testable expected outcome. Allocate new IDs above the
highest previously used number. Match earlier defects by cause and behavior even if lines move
or wording changes. Do not reopen an accepted decision without new evidence.

- **Critical** or **Major** blocks for a demonstrated safety issue, regression, functional
  defect, violated requirement or missing mandatory automated check.
- **Minor** or **Suggestion** is informational. Style preferences, speculative refactoring and
  unrelated pre-existing defects cannot drive a fix cycle.
- **NeedsDecision** covers incompatible requirements or a material dispute that the available
  evidence cannot settle. State the decision needed and why.
- **ManualVerification** describes a concrete live scenario and expected observation. Say
  whether acceptance explicitly depends on it. Credit actual in-game observations from the
  implementer or maintainer for the reviewed build. Credit offline frames and comparisons for
  the visual states they exercise. Request live verification only for observations that
  require the game. Passing isolated tests proves no live behavior.

Return one verdict per revision:

- `ChangesRequested` for actionable blockers. List all of them together.
- `NeedsDecision` for a blocking ambiguity or unresolved disagreement.
- `AwaitingManualVerification` if only a required manual check remains.
- `Clean` when no blocking work remains. Record optional checks and suggestions separately.

For previous IDs state resolved, still reproducible, or withdrawn with reasons. A thread marked
resolved by its author still needs verification. A counterargument supported by the code or
specification can settle a finding without a commit. Never treat missing data as a clean review.
