# Auto Req on Bedrock 1.26.7101.0

[Issue #183](https://github.com/luboshl/bedrock-local-toolkit/issues/183) targets repeat matchmaking on The Hive. Home exposes the saved preference under Auto RQ with an explicit offline status. The [runtime](../GameMod/AutoReqRuntime.h) checks local prerequisites in GameMod. Only tests provide a Hive session, observations and a request receiver for the [controller](../GameMod/AutoReq.h). No live command can be emitted.

## Local readiness check

This one-time diagnostic requires `[Diagnostics] Enabled=true` at startup and an explicit switch from off to on in Client Menu. A saved preference or reload alone does nothing. The settings worker must confirm the same enabled revision and delay in a stable read within one second of the check. A settings change, failed read or safe detach revokes the request. Once safe detach begins, the module instance permanently blocks further activation.

After the menu closes, the existing counted update callback checks the exact package and PE independently of compatibility mode, the installed update replacement and caller, foreground window thread, screen profile, paired client and game, and connection lifecycle. It makes no new hook and reads no gameplay events. In `logs/zoom-status-<pid>.log`, `auto-rq-offline-prerequisite-failed` means a local guard failed. `auto-rq-offline-no-verified-binding` means those checks passed but the Hive binding is missing. Neither status reports a server, player or session identifier. There is no background connection sampling.

In a local Creative world, starting with diagnostics and the saved preference enabled produced no readiness entry. Two separate off-to-on activations each produced exactly one `auto-rq-offline-no-verified-binding` entry after closing the menu. Disabling Auto RQ before closing produced no additional entry. The local world therefore also passed the [lifecycle check](../GameMod/AutoReqProfile.h). State 3 with a clear bypass flag cannot distinguish local play from multiplayer or identify The Hive.

F10 was blocked while Client Menu was open. After the menu closed and the diagnostic ran, F10 in gameplay unloaded the module and Minecraft continued running. Cancellation during an active check still has only offline coverage.

## Authorized Hive observations

After joining The Hive from Minecraft's featured server list, the hub produced no readiness entry until Auto RQ was enabled and the menu closed. The same `auto-rq-offline-no-verified-binding` entry appeared once. Disabling the preference produced no further entry. F10 unloaded the module in the hub.

With the module unloaded, a tester used Minecraft's command UI. The English `/connection` display included `You are connected to server name HUB<digits>` in the hub. A single `/q SKY` led to a 12-player game labeled **SkyWars: Lucky Ores**. In the match the name line ended in `SKY<digits>`. Neither numbered name is a canonical queue code. The [exact-match parser](../GameMod/AutoReq.h) rejects both. This observation does not establish a general suffix rule, identify the exact team size or verify an authenticated native reply.

Another team's elimination appeared while the local player still had full health. The local death notice was later followed by the local team's elimination, Game Over and a different team's victory. A new countdown and a second **SkyWars: Lucky Ores** round began without a second queue command or a replay selection. The module remained unloaded. Arrival in a new round alone cannot establish that Auto RQ caused it. No exact-variant replay control was verified.

## Evidence and limits

[Onix Hive Autoqueue](https://github.com/OnixClient-Scripts/OnixClient_Scripts/blob/c0ae44c245e09d0a68f37f12294cd7767d2e06e2/Modules/HiveAutoQueue.lua#L91-L118) keeps the leading letters and hyphens from a connection reply. [Latite AutoReQ](https://github.com/LatiteScripting/Scripts/blob/c1ac8049ca340f80984d233cbfc5213b074cd3d2/Plugins/AutoReQ/main.js#L117-L181) removes digits. These conventions do not establish which numbered instances map to a match. For example, [Solstice](https://github.com/surukotonai/solstice/blob/bdaefe03fcfb55d05dd07bd1cd868a3726e21208/src/Features/Modules/Misc/AutoQueue.cpp#L134-L147) documents `HUB-SKY9`, a hub containing a game name. The offline implementation accepts an exact canonical code from match UI or an independently authenticated, correlated response to its own probe. The English reply fixture uses the Onix prefix followed by an exact code.

Flarial's [mode listener](https://github.com/flarialmc/dll-oss/blob/40ad1870efd021138241192894cfbfacef1aefa5/src/Client/Module/Modules/Misc/HiveModeCatcher/HiveModeCatcherListener.hpp) and [HiveUtils](https://github.com/flarialmc/dll-oss/blob/40ad1870efd021138241192894cfbfacef1aefa5/src/Client/Module/Modules/HiveUtils/HiveUtils.cpp) use packet events for transitions, titles and chat. The [historical AutoRQ module](https://github.com/flarialmc/dll-oss/blob/d037de37b6bf47e7d0d58524b2c2c88714ff1456/src/Client/Module/Modules/AutoRQ/AutoRQ.cpp) relies on packet events and team colors. The [Auto RQ exception](../SPECIFICATION.md#auto-rq-restricted-network-exception) permits only the minimum passive observations on a verified Hive connection and two fixed requests through the game. It does not permit chat triggers, suppression or a shared packet API.

### Reproducing the local UI investigation

Run `python diagnostics/InspectBuildProfile.py <path-to-Minecraft.Windows.exe>` first. The following references apply only to the matching package, PE timestamp `0x6B1C57C1` and image size `0x149EE000`. Inspect the installed `data/gui/dist/hbui/index-a4f182116a64afbf2657.js` and the executable's references to the strings below. All addresses are relative to the image base. These are static observations. No private game function was invoked.

- In the packaged UI, `playingOnServerId` is used for friends and party presence. Join telemetry includes `networkDetails.name`. Neither establishes where the local player is after a transfer.
- The social tab reads `vanilla.matchmaking` fields `isQueued`, `queueTitle` and `elapsedSeconds`. Its `vanillaMatchmakingCommandGroup` exposes `exitQueue` (native string reference at `0x738605D`). Leaving an existing queue cannot establish replay availability. The English resource `matchmaking.toast.requeueAsParty` describes a notification. No exact-variant replay control was found here.
- The native UI references `server_form.third_party_server_screen` at `0xED35D7`. The form construction path (`0x65E5F54` through `0x65E5FEB`) binds `#title_text` and `#form_text` for `server_form_factory`. This path supplies presentation strings without an authenticated local result, team attribution or match generation. A displayed “Play Again” label alone cannot authorize a request. Unrecognized form roots remain blocked by the two-stack screen reader.
- The command macro path associated with `char.commandMacroFail` copies a configurable slot, normalizes a leading slash and uses a guarded client reference before calling a local helper (`0x21087F0` through `0x2108C0F`). The configured string is editable. Static inspection established neither safe ownership and lifetime for a separate submission nor proof of delivery. The toolkit does not trigger a macro, change a slot or enter chat.

### Native connection and command paths

On the reference PE, `InspectBuildProfile.py` compares the [lifecycle profile](../GameMod/AutoReqProfile.h), join and command call sites and both request and output type bindings. An exact match reproduces static evidence only.

- The join continuation at `0x1264F10` calls the identity verifier factory at `0x126580A` and continues the join at `0x1265C71`. This is a proposed destination. It cannot establish the accepted session after a transfer.
- The client success and cancellation methods at vtable offsets `0xAB0` and `0x20` reference `onConnectingResultSuccess` and `onConnectingResultCanceled`. Normal success changes the state at `ClientInstance+0xBB0` from 2 to 3. Cancellation and the disconnect helper at `0x210E1A0` reset it to zero. A nonzero bypass byte at `+0xBB4` or any state other than 3 vetoes the check. State 3 alone says nothing about the destination.
- The UI and macro sites at `0x1686287` and `0x2108C0F` converge on `0x772D4E0`, which returns a status byte. Its command branch creates the 16-byte invocation internally at `0x772DF97`. The Player origin supplies that UUID to the command processor, which takes ownership of the context. The remote branch constructs a request at `0x2706429`. Neither caller receives the invocation UUID. No caller-owned origin with a verified lifetime was found.
- Local code can also construct a CommandOutput at `0x27152B5`. The output type alone cannot distinguish remote delivery from a local result. Neither an authenticated reply consumer nor the native Hive reply format has been verified. No outgoing interception, UI macro or private function call is used.

### Incoming events and request ownership

The pinned executable contains schema registration code matching the names in Mojang's [v1.26.71 protocol documentation](https://github.com/Mojang/bedrock-protocol-docs/tree/dce46076462ac277d023710900563406987e77d2/json). To reproduce the comparison, inspect the RIP-relative string references within the following functions on the verified executable. The documents identify themselves as `1.26.70-beta.0`. Schema names alone establish neither the native event layout nor the messages actually used by The Hive.

| Function RVA | Observed metadata | Limit |
| --- | --- | --- |
| `0x18B6670`, `0x75D61D0`, `0x6B1C440` | `ThirdPartyServerId` beside join information, `isServerTransfer` in connection telemetry, `ServerTelemetryData` in StartGame | No independent binding to the current authenticated Hive session. |
| `0x2AEC7D0` | `TofuServerIdentityVerifier::verify` reports an asynchronous Boolean result for two string views | No verified Hive identity or current session lifetime from this signature. |
| `0x89B4D00`, `0x89B0C60`, `0x9EE8B40`, `0x9EEA1C0` | `CommandRequestPacketPayload`, `CommandOutputPacketPayload`, `CommandOriginData`, `CommandOutputMessage` | The schemas expose a command invocation UUID. They do not prove that the local command path returns that UUID to the caller or that Hive replies through CommandOutput. |
| `0x8981460` | `ClientboundMatchmakingStatePacketPayload` with state, destination and options | Queue updates can invalidate pending work. None identifies a terminal outcome or replay offer for a particular Hive game. |

The controller handles bounded decoded values in memory only. A successful probe needs a nonzero, unique per-invocation UUID issued by the game for a Player command. Optional player and request identifiers are excluded. Require both UUID halves, current session and match, one successful AllOutput message and no parameters, raw JSON or data set. The English message ID is only a test fixture. A mismatched, repeated or late reply invalidates the entire attempt. The UUID is cleared on consumption or cancellation. No chat, title, party name or player identity enters the controller.

## Offline checks

Run `python tests/visual/isolated.py build` for the native tests and `.\visual-test.ps1 -Scene Auto-Req -Frames 3` for the settings page. The latter uses the production Home registry. The editor test saves both settings to a temporary INI, reloads them and checks that the controller uses the persisted delay.

`python tests/InspectBuildProfileTests.py` checks missing or changed executable evidence. The native screen fixtures pair a synthetic game and client, exercise valid and rejected connection states and verify that the unbound runtime stops after one check. A test receiver drives the same runtime through a probe, correlated reply, terminal result and one exact queue. The runtime verifies the current session before reading a snapshot, then rechecks the owner, settings, session and decision age before submission. A newly known exact mode can supersede an unnecessary probe. The binding must live through the counted callback drain.

The [queue command list](https://support.playhive.com/commands/) supplies 27 individual game and variant codes, including `SKY`, `SKY-DUOS`, `SKY-SQUADS`, `SKY-MEGA` and `BUILD-DUOSX`. Only one canonical code per destination is accepted. Availability of limited-time games still requires a positive replay indication. Random choices, hubs, unlisted variants and conflicting observations cannot trigger a queue request.

The [native tests](../tests/AutoReqTests.cpp) replay match transitions, wins, losses, eliminations, final deaths and placements. The observer must distinguish a terminal death from a respawn and a team loss from another team's elimination. Results and modes have independent provenance and session and match identifiers. The controller checks both against the current frame. No result or code can arm a later round. The next observed mode is compared with the requested variant, without using the previous code as a fallback.

Each session and match generation must increase monotonically on its owner thread, without reuse. An absent matchmaking event means the continuous observer received no update. A lost read must invalidate the snapshot. Only Idle can preserve a pending action. All other states, including MatchFound and RequeueAsParty, cancel it. The fixture uses a five-second probe deadline, a 250 ms maximum decision age and a 35-second maximum terminal age. These are conservative local limits.

The first verified terminal result starts the delay. A queue decision requires results and replay availability. Before the next update, `TryDispatch` requires a fresh snapshot and settings. Only a fixed command literal reaches the synchronous test callback. Reentry, dropped attempts, stale generations, conflicting evidence, lost controls, a disappearing replay control and transitions cancel work for that match. The next match can confirm arrival once when its variant is independently observed in the same session without an intervening cancellation. [Screen tests](../tests/ScreenInputTests.h) use the actual reader on synthetic player and shared stacks to interrupt a request with chat, a server form, a transition or Client Menu.

In ANSI, UTF-16 and UTF-8 BOM files, both Auto Req settings accept one matching pair of single or double quotes around the value. The reader rejects values of 127 or more characters after removing the quotes and before trimming whitespace inside them. An absent delay uses two seconds. An explicitly empty, malformed or out-of-range delay disables Auto Req. Both controls use the same validation on save and reload. Enabling with an invalid delay fails without changing the saved switch. Correcting a delay makes the existing switch value effective immediately.

## Remaining verification

An earlier local Creative check toggled the offline preference, changed the delay from 2 to 16 seconds and verified the saved values. This exercised the menu only.

The current build lacks a verified Hive identity, match generations, local or team result, exact variant and replay availability. Native request ownership, lifetime, owner thread and F10 restoration and drain for any live binding also remain unverified. No hooks or requests were added. Do not enable live behavior without a permitted test environment under [The Hive's client modification rules](https://support.playhive.com/allowed-and-denied-mods/).

Live verification of automated requeueing still requires independent checks of the game and variant before and after each request. Include SkyWars Solos and Duos, other supported variants, win and loss, final elimination, delayed and duplicate notices, manual departure, lobby transfers, interrupted input and a different server.
