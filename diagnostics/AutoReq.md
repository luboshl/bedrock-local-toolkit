# Auto Req on Bedrock 1.26.7101.0

[Issue #183](https://github.com/luboshl/bedrock-local-toolkit/issues/183) targets repeat matchmaking on The Hive. The [controller](../GameMod/AutoReq.h) processes synthetic observations and returns command strings to tests. It has no connection to the running game. The existing Client Menu settings editor and INI reader handle the two controls. Home exposes the saved preference under Auto RQ with an explicit offline status. No live command can be emitted.

## Evidence and limits

[Onix Hive Autoqueue](https://github.com/OnixClient-Scripts/OnixClient_Scripts/blob/master/Modules/HiveAutoQueue.lua) keeps a mode from a connection reply and recognizes several chat outcomes. The offline implementation accepts an exact canonical code from match UI or an independently authenticated, correlated response to its own probe. The English reply fixture uses the Onix prefix followed by an exact code. No captured server transcript establishes the current reply format. Do not strip arbitrary suffixes or treat a formatting match as proof of origin.

Flarial's [mode listener](https://github.com/flarialmc/dll-oss/blob/40ad1870efd021138241192894cfbfacef1aefa5/src/Client/Module/Modules/Misc/HiveModeCatcher/HiveModeCatcherListener.hpp) and [HiveUtils](https://github.com/flarialmc/dll-oss/blob/40ad1870efd021138241192894cfbfacef1aefa5/src/Client/Module/Modules/HiveUtils/HiveUtils.cpp) use packet events for transitions, titles and chat. The [historical AutoRQ module](https://github.com/flarialmc/dll-oss/blob/d037de37b6bf47e7d0d58524b2c2c88714ff1456/src/Client/Module/Modules/AutoRQ/AutoRQ.cpp) relies on packet events and team colors. Direct packet submission and interception are outside the [toolkit's scope](../SPECIFICATION.md#auto-req).

Inspection of the packaged English localization, executable string references and existing screen profile found the following limits.

- Join metadata includes third-party server information. It cannot establish the active destination after a transfer.
- The local HUD title and chat views display text. A known gameplay screen establishes input eligibility only. Neither display strings nor the foreground window establish that an event came from The Hive or belongs to the current match.
- The packaged English resource `matchmaking.toast.requeueAsParty` describes a party queue notification. Its presence does not identify a replay control for a completed Hive match.

## Offline checks

Run `python tests/visual/isolated.py build` for the native tests and `.\visual-test.ps1 -Scene Auto-Req -Frames 3` for the settings page. The latter uses the production Home registry. The editor test saves both settings to a temporary INI, reloads them and checks that the controller uses the persisted delay.

The [queue command list](https://support.playhive.com/commands/) supplies 27 individual game and variant codes, including `SKY`, `SKY-DUOS`, `SKY-SQUADS`, `SKY-MEGA` and `BUILD-DUOSX`. Only one canonical code per destination is accepted. Availability of limited-time games still requires a positive replay indication. Random choices, hubs, unlisted variants and conflicting observations cannot trigger a queue request.

The [native tests](../tests/AutoReqTests.cpp) replay match transitions, wins, losses, eliminations, final deaths and placements. The observer must distinguish a terminal death from a respawn and a team loss from another team's elimination. Results and modes have independent provenance and session and match identifiers. The controller checks both against the current frame. No result or code can arm a later round. The next observed mode is compared with the requested variant, without using the previous code as a fallback.

The first trusted terminal result starts the delay even if the results screen appears later. A queue decision still requires the results phase and replay availability. A decision consumes the attempt. The caller must pass the returned decision to `ConfirmDispatch` only after successful dispatch and before the next update. Dropping a probe leaves subsequent connection replies ineligible. Dropping a queue decision leaves no pending arrival. After a confirmed queue request, an invalid or conflicting trusted mode in the source match cancels the pending arrival. Repeating the original mode cannot confirm arrival or trigger another request. A transfer lobby before the next match preserves the pending comparison. The next match's first verified mode can confirm or contradict a pending request even when it first appears in the results phase. Returning to the lobby from that match cancels the comparison, so delayed results cannot confirm arrival.

In ANSI, UTF-16 and UTF-8 BOM files, both Auto Req settings accept one matching pair of single or double quotes around the value. The reader rejects values of 127 or more characters after removing the quotes and before trimming whitespace inside them. An absent delay uses two seconds. An explicitly empty, malformed or out-of-range delay disables Auto Req. Both controls use the same validation on save and reload. Enabling with an invalid delay fails without changing the saved switch. Correcting a delay makes the existing switch value effective immediately.

## Remaining verification

Find a validated local source for the current server identity, match generations, trusted result, exact game variant and replay availability. A future local input binding must recheck the session, foreground gameplay, menu and chat state at dispatch and discard an unsafe request. No network hooks are authorized. Do not enable live behavior without a permitted test environment under [The Hive's client modification rules](https://support.playhive.com/allowed-and-denied-mods/).

Verify the game and variant before and after each request in actual matches. Include SkyWars Solos and Duos, other supported variants, win and loss, final elimination, delayed and duplicate notices, manual departure, lobby transfers, interrupted input and a different server. None of these live checks is claimed here.
