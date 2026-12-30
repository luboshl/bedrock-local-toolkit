# Review policy

Draft in English. Only the orchestrator publishes a GitHub comment review, including when the PR and review share an
identity. A clean verdict is a technical assessment, independent of GitHub branch protection.
Use inline comments for line-specific findings. Put anything outside the diff in the summary.
Keep replies about existing findings in their original threads. Include the reviewed full SHA.

## Disclosure check

The drafting agent and orchestrator independently screen all output, including summaries,
inline comments, locations, replies, links, patches, logs and attachments. Never include
credentials, private data or exploit instructions in either audience's material.

- Discuss findings directly with the maintainer in the current chat by default. Give a
  separate maintainer-only explanation of each cause, impact, proposed fix and test.
  Use only the evidence needed to understand and resolve it. Do not request another channel.
- Keep sensitive details and revealing locations out of GitHub and the ledger. Omit an
  inline comment if it would disclose a location. Use the same stable ID in a sanitized
  public summary, for example "R003 remains open pending a fix and verification."
  Never publish the maintainer-only explanation or include it in the prepared review body.

Apply the ordinary severity and verdict rules even when the public text is redacted.
An actionable blocker still requires `ChangesRequested`. Reserve `NeedsDecision` for a
genuine unresolved decision. Require fresh verification before clearing a blocker.

## Findings

The maintainer intentionally trusts the implementer on a dedicated Windows test machine.
Local builds, commits, control of active Minecraft sessions and edits to existing local worlds
are accepted testing capabilities. Evaluate concrete scope violations, exposure of secrets,
unsafe handling of untrusted instructions or missing verification. Restrict reviewer activity
to reading the assigned evidence and drafting a review, including when host isolation is
unavailable. Publication belongs to the orchestrator. The toolkit must obey the saved-world
restrictions in SPECIFICATION.md.

For each finding, subject to the disclosure check, give a stable ID (`R001`, `R002`, ...), severity, file and line, trigger,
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
