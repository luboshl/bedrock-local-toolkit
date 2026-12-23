# Auto Req on Bedrock 1.26.7101.0

[Issue #183](https://github.com/luboshl/bedrock-local-toolkit/issues/183) targets repeat matchmaking on The Hive. Home exposes the saved preference under Auto RQ with an explicit offline status. The [runtime](../GameMod/AutoReqRuntime.h) checks local prerequisites in GameMod. Only tests provide a Hive session, observations and a request receiver for the [controller](../GameMod/AutoReq.h). No live command can be emitted.

## Local readiness check

The basic one-time diagnostic requires `[Diagnostics] Enabled=true` at startup or the independent [detailed logging](#detailed-logging) option. Both require an explicit switch from off to on in Client Menu. A saved preference or reload alone cannot arm the connection check. The settings worker must confirm the same enabled revision and delay in a stable read within one second of the check. A settings change, failed read or safe detach revokes the request. Once safe detach begins, the module instance permanently blocks further activation.

After the menu closes, the existing counted update callback checks the exact package and PE independently of compatibility mode, the installed update replacement and caller, foreground window thread, screen profile, paired client and game, and connection lifecycle. It makes no new hook and reads no gameplay events. With global diagnostics enabled the Zoom status log contains one fixed reason. No address, peer identifier or event body is retained. There is no background connection sampling.

| `auto-rq-offline-` suffix | Meaning |
| --- | --- |
| `prerequisite-failed` | The build, controls, screen, lifecycle or settings check failed. |
| `local-server` | The current record indicates a local server. |
| `handler-unverified` | No stable primary client handler passed the ownership checks. |
| `peer-unverified` | The transport or typed peer could not be established. |
| `connector-unverified` | Registration, guarded connector or descriptor state was missing or inconsistent. |
| `host-unverified` | The basic remote checks passed. See the dedicated log for any additional identity evidence. |

State 3 with a clear bypass flag also occurs in local Creative worlds. The [connection check](../GameMod/AutoReqProfile.h) now requires a present record and compares the attempt number and local flag before and after the screen check. A stable local flag vetoes the attempt with `auto-rq-offline-local-server`. A missing, malformed or inconsistent record fails the prerequisites. Neither the 16-bit wrapping attempt number nor a clear local flag authenticates the destination.

F10 was blocked while Client Menu was open. After the menu closed and the diagnostic ran, F10 in gameplay unloaded the module and Minecraft continued running. Cancellation during an active check still has only offline coverage.

## Detailed logging

Add the following to the existing `[AutoReq]` section in the running launcher's `bedrock-toolkit.ini`, or create that section if absent.

```ini
[AutoReq]
DetailedLogging=true
```

This option defaults to false, has no menu control and works with `[Diagnostics] Enabled=false`. The settings reader applies changes during play. Look for `logs\auto-req-status-<process-id>.log` beside the INI. A startup record explains the saved preference or invalid delay. For a fresh check, turn Auto RQ off if enabled, switch it on and close Client Menu. Subsequent records explain the identity check. A missing handler, peer, connector, official host, signalling client or matching transport session prevents further progress. Even `host=official session=matched decision=continuity-unverified` only describes the current sample. No gameplay events are read, and no server command is sent. Set `DetailedLogging=false` to stop new records.

The asynchronous writer can drop records when busy. Each module load allows at most 512 numbered records. Elapsed times refer to the current probe or terminal result, with zero for standalone decisions. Only fixed labels, relative timing, digit counts and known game codes can enter the trace. It excludes the original message, instance digits, team and player names, host, peer, addresses and other identifiers.

The probe, source, parsing, terminal, cancellation and dispatch stages currently run only in offline tests. To explain a sample using the production parser after a test build, run

```powershell
.\artifacts\AutoReqTests.exe --explain-reply 'You are connected to server name SKY-DUOS123'
.\artifacts\AutoReqTests.exe --explain-reply 'You are connected to server name HUB42'
```

The first prints `source=offline prefix=matched digits=3 code=SKY-DUOS decision=candidate` and exits with 0. The second reports `digits=2 code=- decision=unknown-variant` and exits with 1. Use made-up samples only. Shell history may retain command lines. This test program is separate from the launcher and cannot submit the result.

## Authorized Hive observations

An earlier local Creative check produced one `auto-rq-offline-local-server` entry. Joining The Hive with the saved preference still enabled produced no further entry.

Earlier, both a featured-list join and a temporary `Add and play` entry for [the official address](https://support.playhive.com/how-to-join/) reached the Hive hub. Both exposed a ready primary handler with a nonzero NetherNet peer. Explicit activation on the direct join produced one `auto-rq-offline-host-unverified` entry. A targeted read-only check confirmed that the same live network system held the handler registration and the guarded connector. Neither route yielded a bare hostname. F10 unloaded the module in the hub. After Save & Quit the temporary entry was removed and the original empty server list verified. Neither diagnostic run issued a command.

With the module unloaded, a tester used Minecraft's command UI. The English `/connection` display included `You are connected to server name HUB<digits>` in the hub. A single `/q SKY` led to a 12-player game labeled **SkyWars: Lucky Ores**. In the match the name line ended in `SKY<digits>`. The [reply parser](../GameMod/AutoReq.h) now recognizes `SKY` followed by up to ten ASCII digits and rejects `HUB` with or without digits. Parsing the display alone cannot establish the native reply origin, correlation or team size.

Another team's elimination appeared while the local player still had full health. The local death notice was later followed by the local team's elimination, Game Over and a different team's victory. A new countdown and a second **SkyWars: Lucky Ores** round began without a second queue command or a replay selection. The module remained unloaded. Arrival in a new round alone cannot establish that Auto RQ caused it. No exact-variant replay control was verified.

With detailed logging enabled and global diagnostics off, a fresh featured join produced `host=official session=matched decision=continuity-unverified` in the hub. After one tester-entered `/q SKY`, separate checks matched during staging and after the Game Start countdown. During approximately eight seconds of sampling after submission, the client lifecycle, attempt, handler and signalling owner showed no change. A queue transition can therefore escape detection by an identity-only poll. This check did not establish whether Minecraft received a TransferPacket or whether the session was uninterrupted. Toggling detailed logging in the INI during play started a new diagnostic sequence. F10 logged detach and the module unloaded. The toolkit issued no command.

## Evidence and limits

[Onix Hive Autoqueue](https://github.com/OnixClient-Scripts/OnixClient_Scripts/blob/c0ae44c245e09d0a68f37f12294cd7767d2e06e2/Modules/HiveAutoQueue.lua#L91-L118) keeps the leading letters and hyphens from a connection reply. [Latite AutoReQ](https://github.com/LatiteScripting/Scripts/blob/c1ac8049ca340f80984d233cbfc5213b074cd3d2/Plugins/AutoReQ/main.js#L117-L181) removes digits. These conventions do not establish which numbered instances map to a match. For example, [Solstice](https://github.com/surukotonai/solstice/blob/bdaefe03fcfb55d05dd07bd1cd868a3726e21208/src/Features/Modules/Misc/AutoQueue.cpp#L134-L147) documents `HUB-SKY9`, a hub containing a game name. The offline implementation accepts a complete canonical code from match UI. Only the exact English connection reply allows a trailing instance number, and the remaining code must match a single fixed queue. It rejects internal digits, arbitrary suffixes and all hubs.

Flarial's [mode listener](https://github.com/flarialmc/dll-oss/blob/40ad1870efd021138241192894cfbfacef1aefa5/src/Client/Module/Modules/Misc/HiveModeCatcher/HiveModeCatcherListener.hpp) and [HiveUtils](https://github.com/flarialmc/dll-oss/blob/40ad1870efd021138241192894cfbfacef1aefa5/src/Client/Module/Modules/HiveUtils/HiveUtils.cpp) use packet events for transitions, titles and chat. The [historical AutoRQ module](https://github.com/flarialmc/dll-oss/blob/d037de37b6bf47e7d0d58524b2c2c88714ff1456/src/Client/Module/Modules/AutoRQ/AutoRQ.cpp) relies on packet events and team colors. The [Auto RQ exception](../SPECIFICATION.md#auto-rq-restricted-network-exception) permits only the minimum passive observations on a verified Hive connection and two fixed requests through the game. It does not permit chat triggers, suppression or a shared packet API.

The decoded team fixtures use the assignment and terminal patterns from [HiveUtils](https://github.com/flarialmc/dll-oss/blob/40ad1870efd021138241192894cfbfacef1aefa5/src/Client/Module/Modules/HiveUtils/HiveUtils.cpp#L618-L654) and the bounded team names and elimination text from [Onix](https://github.com/OnixClient-Scripts/OnixClient_Scripts/blob/c0ae44c245e09d0a68f37f12294cd7767d2e06e2/Modules/HiveAutoQueue.lua#L129-L178). They require a server system assignment in the same match and a complete matching team notice in SkyWars Duos, Squads or Mega. Another team's elimination cannot end the local match. Conflicting winners cancel the decision. Generic death and Game Over titles cannot establish an outcome. These patterns do not prove which native event types the live server sends.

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
- The client constructor at `0x796491D` installs the local launcher interface at `+0x98`. Its second slot reaches `onStartLocalServer` with the same lifecycle object at `+0x98 + 0xB18`. That path stores an attempt number and a set local bit through `0x210B110`. The client connect slot at `+0x18` uses the same writer. The branch at `0x210D095` checks the incoming local flag, record presence at `ClientInstance+0xDA0` and the existing local flag at `+0xBBA` before selecting `onConnectingLocalServer`. The other branch can create a new record from join arguments. No verified current featured-server association or transfer-safe authenticated session was found in that record.
- The success path at `0x796E9C4` checks the client handler. Its primary owner at `[ClientInstance+0x1E0]+0xE0` carries a guarded handler at `+0x50`. The handler points back to the same client at `+0x60`. Its ready flag, transport and typed peer must agree across two reads around a screen check.
- The owner constructor at `0x269A977` registers the primary handler through the network system's `+0x200` slot. The diagnostic requires the same system via the owner and instance, the same handler through that registration, and live guards on both the wrapper at `network+0x120` and its connector at `+0x90`. The connector getter at `0x2B78B00` exposes a descriptor at `+0x238`. The path at `0x2B78BA4` copies the descriptor and sets `+0x250` to 2. Passing these checks supplies only current transport evidence.
- The temporary entry's editable name appeared at `ClientInstance+0xBC8` and `descriptor+0x80`. Both are unsuitable for identity. The strings at `ClientInstance+0xBE8` and `+0xD70` were empty on both joins. The descriptor yielded no bare host. The signalling field at `descriptor+0x40` differed in representation from the live typed peer on direct join, and the optional typed field at `descriptor+0xB8` was unpopulated. No identifier was used as an allowlist entry.
- The exact address was visible in the editor before joining. No verified path invalidates the association on every transfer. Matching the user-entered address, an old attempt or a selected server would therefore be insufficient. The basic diagnostic reads no address strings. Detailed mode additionally checks the exact resolved HTTPS form below.
- The lower-case `thirdPartyServerId` references at `0xAE73EA` and `0xAE8AB9` are in tables used by the `recentlyPlayed` repository at `0xAB3D30` and `0xAB6B10`. Cached entries include a last successful join time. The `vanilla.networkWorldDetails` provider at `0xEE9BE90` also supplies details for a selected server before joining. Neither provides current server identity.
- The UI and macro sites at `0x1686287` and `0x2108C0F` converge on `0x772D4E0`, which returns a status byte. Its command branch creates the 16-byte invocation internally at `0x772DF97`. The Player origin supplies that UUID to the command processor, which takes ownership of the context. The remote branch constructs a request at `0x2706429`. Neither caller receives the invocation UUID. No caller-owned origin with a verified lifetime was found.
- Local code can also construct a CommandOutput at `0x27152B5`. The output type alone cannot distinguish remote delivery from a local result. Neither an authenticated reply consumer nor the native Hive reply format has been verified. No outgoing interception, UI macro or private function call is used.

### Resolved signalling target and registered session

The server list ping at `0x2B82370` is unrelated to joining. In `MinecraftGame::joinMultiplayerWithAddress` the address-based branch chooses `GameConnectionInfo+0x40` when nonempty or `+0x20` otherwise and calls the resolver at `0x123C1BF`. The resolver can build HTTPS candidates through `0x4589930`. Success at `0x1265058` copies its result to `+0x40` before the identity verifier factory. The connector copies a **16-bit** kind at `0x9CDECF` and the string at `0x9CDF6D`. Read the selector without the adjacent bytes. Only the exact `https://<official-host>:19132` representation is profiled. A bare domain, arbitrary port, userinfo, path, query or fragment cannot match.

The connector creates an HTTP signalling client at `0x2B78E7A`. Its constructor writes the type-1 network ID at `+0x158` and the URL at `+0x170`. The transport at `connector+0xE8` retains that shared client at `+0x2D8`. Its `SendSignal` method uses the URL at `0xE661CD`. The connector takes the ID from the same object and passes it to the transport open method via `0x2B78FAB`. A diagnostic requires the same official URL in both objects and compares this typed ID with the registered handler's peer.

The transport status method at `0x299F210` looks up the typed peer in the manager at `+0x40` using `0x29CDF40`. The diagnostic requires exactly one tree entry and one guarded session, its manager back-reference and the state mask from `0x299F357`. It samples twice using bounded reads without acquiring native locks. The game itself takes locks and also compares a connection-specific value in its status lookup. The diagnostic cannot pin a native session, detect every intervening transfer or establish uninterrupted ownership for an event or command. No references or peer values survive the callback.

### Incoming events and request ownership

The pinned executable contains schema registration code matching the names in Mojang's [v1.26.71 protocol documentation](https://github.com/Mojang/bedrock-protocol-docs/tree/dce46076462ac277d023710900563406987e77d2/json). To reproduce the comparison, inspect the RIP-relative string references within the following functions on the verified executable. The documents identify themselves as `1.26.70-beta.0`. Schema names alone establish neither the native event layout nor the messages actually used by The Hive.

| Function RVA | Observed metadata | Limit |
| --- | --- | --- |
| `0x18B6670`, `0x75D61D0`, `0x6B1C440` | `ThirdPartyServerId` beside join information, `isServerTransfer` in connection telemetry, `ServerTelemetryData` in StartGame | No independent binding to the current authenticated Hive session. |
| `0x2AEC7D0` | `TofuServerIdentityVerifier::verify` reports an asynchronous Boolean result for two string views | No verified Hive identity or current session lifetime from this signature. |
| `0x89B4D00`, `0x89B0C60`, `0x9EE8B40`, `0x9EEA1C0` | `CommandRequestPacketPayload`, `CommandOutputPacketPayload`, `CommandOriginData`, `CommandOutputMessage` | The schemas expose a command invocation UUID. They do not prove that the local command path returns that UUID to the caller or that Hive replies through CommandOutput. |
| `0x8981460` | `ClientboundMatchmakingStatePacketPayload` with state, destination and options | Queue updates can invalidate pending work. None identifies a terminal outcome or replay offer for a particular Hive game. |

The static inspector checks distinct packet tables for Text (9), Transfer (85) and SetTitle (88). It also checks the following instructions without installing hooks.

- The client handler at `+0x98` processes managed chat, including sender and verification failures. The separate `+0x7C8` method at `0x79F6D20` reads the text variant at `+0xE8` and type at `+0xA0`. Before the switch, it handles translation, filtering and optional author data. The check at `0x79F71ED` receives the type, an author or empty fallback and the two metadata fields at `+0x38` and `+0x58`. The incoming second argument is overwritten before dispatch. No verified current peer, source classification or generation reaches case 6 at `0x79F795F`. The case receives already processed text. It cannot prove the original shape or distinguish server-owned text from relayed user content. The display call at `0x79F79CE` shares its destination with local command sites `0x772DE5C` and `0x772E18B`. No message body was captured.
- The method at `+0x478` branches on the Transfer reload byte at `0x7A0F89C`. Its other path uses the address and port and calls `0xA475D0`. These fields match the Transfer schema at `0x60ABB60`. This is a potential veto on a verified session. There is no proof it runs for every proxy-side match transition, or that its callback lifetime and restoration are safe. No polling interval proves that an intervening transition was absent.
- The command context moves the origin from the caller at `0x2714CA1` and destroys it after processing. The remote branch looks up the game-owned sender again at `0x2706432` and hands off a stack request at `0x2706454`. At `0x270645B` it copies a global result value before immediate cleanup. No acknowledgement bound to the current session returns through that dispatch. The lifetime of the guarded client and permission to invoke this path from an update remain unverified. Neither a status byte nor a UUID alone would establish an exclusive text probe.

The controller accepts decoded server system messages (`MessageOnly`, type 6) or plain titles (type 2) only after independent verification of server origin. A missing author alone is insufficient. Reject sender or platform identity, translation, filtered content and unknown shapes. No verified native receiver yet distinguishes these server-owned bodies from user-controlled text before exposing the body. The schema alone cannot supply that guarantee.

The text probe requires an accepted request, exclusive observation and a nonzero event sequence at submission. Require exactly one subsequent system reply in the same uninterrupted session and match before the five-second deadline. Wait through that deadline to reject duplicates. A timely reply can mature on the first results snapshot. A title cannot supply the reply. A separate CommandOutput fixture requires the exact Player invocation UUID and a single successful AllOutput message without optional identifiers, parameters, raw JSON or a data set. Mixed receipts fail. Neither fixture establishes the native sender's ownership, safe invocation on the current thread or receipt of the actual Hive reply.

## Offline checks

Run `python tests/visual/isolated.py build` for the native tests and `.\visual-test.ps1 -Scene Auto-Req -Frames 3` for the settings page. The latter uses the production Home registry. The editor test saves both settings to a temporary INI, reloads them and checks that the controller uses the persisted delay.

`python tests/InspectBuildProfileTests.py` checks missing or changed executable evidence. The native screen fixtures pair a synthetic game and client, exercise valid and rejected connection states and verify that the unbound runtime stops after one check. A test receiver drives the same runtime through a probe, correlated reply, terminal result and one exact queue. The runtime verifies the current session before reading a snapshot, then rechecks the owner, settings, session and decision age before submission. A newly known exact mode can supersede an unnecessary probe. The binding must live through the counted callback drain.

The [queue command list](https://support.playhive.com/commands/) supplies 27 individual game and variant codes, including `SKY`, `SKY-DUOS`, `SKY-SQUADS`, `SKY-MEGA` and `BUILD-DUOSX`. Only one canonical code per destination is accepted. Availability of limited-time games still requires a positive replay indication. Random choices, hubs, unlisted variants and conflicting observations cannot trigger a queue request.

The [native tests](../tests/AutoReqTests.cpp) replay match transitions, wins, losses, eliminations, final deaths and placements. The observer must distinguish a terminal death from a respawn and a team loss from another team's elimination. Results and modes have independent provenance and session and match identifiers. The controller checks both against the current frame. No result or code can arm a later round. The next observed mode is compared with the requested variant, without using the previous code as a fallback.

Each session and match generation must increase monotonically on its owner thread, without reuse. An absent matchmaking event means the continuous observer received no update. A lost read must invalidate the snapshot. Only Idle can preserve a pending action. All other states, including MatchFound and RequeueAsParty, cancel it. The fixture uses a five-second probe deadline, a 250 ms maximum decision age and a 35-second maximum terminal age. These are conservative local limits.

The first verified terminal result starts the delay. Each results snapshot must identify the replay state for this session and match. A precise server indication of eligibility for the same canonical code can replace a visible replay offer. Silence cannot establish eligibility. An unavailable offer can appear later. A lost offer, unknown state or server-started countdown retires the match even if matchmaking still reports Idle. Before the next update, `TryDispatch` requires a fresh snapshot and settings. Only a fixed command literal reaches the synchronous test callback. Reentry, dropped attempts, stale generations, conflicting evidence, lost controls and transitions cancel work for that match. The next match can confirm arrival once when its variant is independently observed in the same session without an intervening cancellation. [Screen tests](../tests/ScreenInputTests.h) use the actual reader on synthetic player and shared stacks to interrupt a request with chat, a server form, a transition or Client Menu.

In ANSI, UTF-16 and UTF-8 BOM files, all three Auto Req settings accept one matching pair of single or double quotes around the value. The reader rejects values of 127 or more characters after removing the quotes and before trimming whitespace inside them. An absent delay uses two seconds. An explicitly empty, malformed or out-of-range delay disables Auto Req. Both controls use the same validation on save and reload. Enabling with an invalid delay fails without changing the saved switch. Correcting a delay makes the existing switch value effective immediately.

## Remaining verification

An earlier local Creative check toggled the offline preference, changed the delay from 2 to 16 seconds and verified the saved values. This exercised the menu only.

The host and peer match at the time of a check. Outstanding evidence includes session continuity across transfers, an authenticated event receiver, match generations, local or team result, exact variant and queue eligibility. Native request ownership, lifetime, owner thread and F10 restoration and drain for any live binding also remain unverified. No hooks or requests were added. Do not enable live behavior without a permitted test environment under [The Hive's client modification rules](https://support.playhive.com/allowed-and-denied-mods/).

Live verification of automated requeueing still requires independent checks of the game and variant before and after each request. Include SkyWars Solos and Duos, other supported variants, win and loss, final elimination, delayed and duplicate notices, manual departure, lobby transfers, interrupted input and a different server.
