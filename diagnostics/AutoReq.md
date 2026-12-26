# Auto RQ on Bedrock 1.26.7101.0

## Game Overview

The [live path](../GameMod/AutoReqOverview.h) accepts the English final spectator overviews for SkyWars, Survival Games and BedWars. A saved opt-in starts automatically. Hive chooses the destination when Minecraft answers **New Game**. The module cannot independently attest the destination variant. The [command controller](../GameMod/AutoReq.h) and its [test binding](../GameMod/AutoReqRuntime.h) are a separate offline experiment. Neither command is sent by the module.

The counted game update checks the supported image, caller, foreground window thread, controls and [current remote session](../GameMod/AutoReqProfile.h). State 3 and a clear bypass flag can also occur in local Creative worlds. The connection must have a present, nonlocal record. The attempt counter alone cannot authenticate a server. On a confirmed Hive session the worker can install the [receive hooks](#receiving-structured-events). Each observation checks peer ownership and session again. A stable idle queue is necessary but insufficient.

A subtitle and title within 250 ms on the same connection only start a candidate. An unconfirmed pair expires after five seconds. Another complete pair may supersede it before a form arrives. This handles role announcements, respawn countdowns and the two pairs observed together in Survival Games. A new hint after a confirmed form cancels the offer and cannot restart the timer.

The first server form must arrive 2.5–5 seconds after the latest subtitle. The grammar requires the complete compact English template, the local spectator statement and four specific actions. After Experience and Kills, each game has its own ordered counters.

| Game | Remaining counters | Deaths |
| --- | --- | --- |
| SkyWars | Final Kills, Deaths, Mystery Chests, Ores Mined | Exactly one |
| Survival Games | Deaths, Crates Opened | Exactly one |
| BedWars | Assists, Deaths, Final Kills, Beds Destroyed | At least one, including prior respawns |

The controller copy must retain the game and every counter. The parser rejects different field order, duplicate keys, alternate escaping, added controls, changed labels and trailing data. The first action is an offer for Hive+. Never select the first or currently focused action. The grammar deliberately misses other locales, account-specific offers and changed layouts.

At `0x7A1553B` the game passes the form ID and JSON to its server-screen factory. The controller retains its own copy at `+0xD60` and the optional ID at `+0xD80`. During a live push, the local scene vector grew from three to four entries before the published count changed. The new controller initialized about 14 ms later and the count caught up after another 14 ms. The first 100 ms are reserved for presentation even at zero delay. A pending push may only establish the expected controller. Selection requires a stable top `third_party_server_screen`, no blocking shared screen, matching ID and complete template, unchanged counters, initialized controller, no earlier reply and no pending close.

The registered action at `0x65E5075` uses callback `0x6646BA0`. The client checks the four parsed buttons, their unsigned `option_index` mapping and the unique formatted New Game label at index one. On the UI thread it pins the current view's inline shared controller for the call, creates a temporary collection argument with Minecraft's own JSON operations and invokes that single registered action. Minecraft selects the option, owns response construction, sets its answered flag and schedules dismissal. The module releases the temporary argument and reference synchronously. It never simulates input or edits packets.

The delay starts at the confirmed form. A changed settings generation, stale readback, missed update window, owner change, menu, loss of focus, dismissal, new result, transition or busy queue cancels pending work. A dimension event discards the old generation. It alone cannot start a request. Retirement precedes invocation, including an unconfirmed attempt. Pressing the configured Safe Detach key (default F10) cancels the offer on key-down, including a press and release between game updates. On a form the key passes through to Minecraft. A separate fresh press in gameplay is required to unload the module.

The presenting window's thread reports deactivation, focus loss, hiding, minimization and destruction through a local sent-message hook. A loss invalidates the offer even if the foreground returns between two updates. The hook observes only the relevant window and message metadata. It forwards every message unchanged.

Before accepting the form, Auto RQ records the local gameplay entries and both stack owners. During the first 100 ms it defers controller access but still checks both stacks on each update. The original HUD must remain eligible beneath exactly one added form. In a SkyWars capture the HUD transition flag rose 38 ms before the fourth entry appeared. The count was published at 68 ms and the flag cleared at 174 ms. The HUD scene, view, tree and root remained identical. Only that same HUD may transition during opening. A transition permits waiting within the opening deadline, never selection. The appended form itself must have a complete, non-transitioning view. A second form, chat, pause, inventory, a changed view or a missing HUD cancels the offer. The same checks apply at dispatch. Stable debug and toast overlays remain eligible.

While opted in, Auto RQ checks the launcher INI's file identity and per-file update sequence number (USN) at settings refresh and again on the held file at dispatch. This requires a filesystem supporting file IDs and `FSCTL_READ_FILE_USN_DATA` with a nonzero version 2 USN record, as on the tested NTFS volume. An unavailable or changed generation prevents selection even if two saves restore the same values and timestamps. Only this file is queried. No identity or sequence values are logged.

When the delay expires, the game update requests a fresh INI read on the background settings thread. This thread checks requests after ordinary settings work, including on ticks without a full reload. Neither the keyboard hook nor the game update waits for the read. The reader accepts ANSI, UTF-8 BOM and UTF-16LE BOM files up to 1 MiB. A disabled switch, changed delay, conflicting writer, unreadable file or expired result prevents selection. The reader excludes writes and replacement until cancellation, expiry or handoff to the synchronous action. Before a general poll it releases any unclaimed handle. A new read must still meet the original 250 ms deadline measured from the due time. Shutdown restores independent hooks while a blocked read finishes and retains the module until the settings thread exits.

## Detailed logging

Use the existing section in the launcher's `bedrock-toolkit.ini`. Both logging options can remain off during normal operation.

```ini
[AutoReq]
Enabled=true
RequeueDelaySeconds=2
DetailedLogging=true
```

The optional file is `logs\auto-req-status-<process-id>.log` beside the INI. The asynchronous sink can drop entries and caps a module load at 512 records. It excludes names, raw messages, form contents, identifiers and addresses.

| Decision | Meaning |
| --- | --- |
| `stage=receive decision=ready` | All private dispatcher hooks passed verification. Receive times are relative to activation. |
| `stage=result decision=skywars-spectator` | The SkyWars result was verified. Elapsed time is measured from the latest subtitle. |
| `stage=result decision=survival-games-spectator` | Verified Survival Games result, with the same timing origin. |
| `stage=result decision=bedwars-spectator` | Verified BedWars result, with the same timing origin. |
| `stage=result decision=server-advancing` | Hive announced its own next game on the podium. Time is relative to activation. This veto never identifies a winner or selects an option. |
| `stage=selection decision=new-game` | The single attempt was consumed. Elapsed time is measured from receipt of the verified form. |
| `stage=selection decision=answered` | Minecraft marked the controller answered and closing. The session still matched. This does not prove arrival. |
| `stage=selection decision=unconfirmed` | The attempt is final even when its outcome is uncertain. |

To exercise the offline command parser with fabricated examples after a test build, run


```powershell
.\artifacts\AutoReqTests.exe --explain-reply 'You are connected to server name SKY-DUOS123'
.\artifacts\AutoReqTests.exe --explain-reply 'You are connected to server name HUB42'
```

The first prints `source=offline prefix=matched digits=3 code=SKY-DUOS decision=candidate` and exits with 0. The second reports `digits=2 code=- decision=unknown-variant` and exits with 1. Use made-up samples only. Shell history may retain command lines. This test program is separate from the launcher and cannot submit the result.

## Authorized Hive observations

### Safe Detach and background read verification

On Bedrock 1.26.7101.0, the loaded module matched the isolated build with key-down cancellation and the background INI check. SkyWars Solo produced one New Game selection and one confirmed answer 2,172 ms after the overview appeared at the two-second setting. Staging and another round followed.

On the next verified overview, a short F10 press canceled the offer. The form stayed open beyond the 20-second delay, with no second selection. The module remained loaded both on the form and after returning to the HUD. A fresh F10 in gameplay unloaded it. All eight dispatch entries matched the executable. Save & Quit and normal exit completed and the INI matched the backup. The precise between-update timing, rebinding and a deliberately blocked settings read were exercised offline.

### Earlier native New Game verification

The installed Minecraft package was `1.26.7101.0` x64. The loaded module matched the isolated build. The tester used the featured Hive entry and Minecraft's normal command UI to start Solo (`/q SKY`) or Duos (`/q SKY-DUOS`). No tester action selected New Game in the automatic cases. A separate read-only sample checked the active controller's answered and pending-close flags in the two Solo runs. The account displayed the four-button English offer.

| Scenario | Observed outcome |
| --- | --- |
| Saved opt-in, Solo, two seconds | The form arrived 3,016 ms after the subtitle. One selection at 2,125 ms from the form, one answered decision, then staging and a new twelve-color SkyWars round. |
| Next Solo round, both logs off | The controller changed from unanswered to answered and closing about 2,070 ms after presentation. Staging and another round followed. The previous log's SHA-256 stayed unchanged. |
| F10 during a 15-second delay | The pending decision was canceled. The same form stayed open beyond the deadline. The normal gameplay-only shortcut policy deferred unloading until a separate F10 in gameplay. |
| Duos after the local team's elimination | The form arrived 3,000 ms after the result pair. One selection and answered decision at 2,110 ms, followed by staging and a six-color SkyWars round. |
| Disabled from Home | The INI showed disabled. The next overview stayed open beyond the configured delay and produced no new receive or selection records. |
| Detach | F10 in gameplay unloaded GameMod. All eight 26-byte dispatch entries matched the executable. Save & Quit and normal exit completed. The launcher INI matched the backup. |

An earlier build was retested after adding queue-owner continuity and callback drain checks. With Auto RQ enabled in a local Creative world, all eight entry points still matched the original image, including after toggling the switch off and on. In the same process, joining Hive installed the observer. The Solo warmup return caused no selection. A subsequent final elimination produced one answer 2,109 ms after the verified form. A read-only check independently observed the controller switch to answered and closing, then the HUD and staging. During the next ten-second delay, disabling and re-enabling through the INI canceled the pending offer. The form stayed open past the deadline. After F10 in gameplay, reloading with logging off installed all eight hooks again without acting on the earlier match. A second F10 restored all eight sites again.

HUD observations support the tested transitions. They do not authenticate an exact destination code. The module delegates matchmaking to Hive. A new round by itself is insufficient evidence of an automatic action.

With the original HUD and saved file generation checks active, a SkyWars Solo spectator overview produced one confirmed answer after 2,125 ms at the two-second setting. Staging and a new round followed. Two immediate external saves switched Auto RQ off and on during the next 20-second delay. The overview stayed open beyond its deadline and no second selection was logged. The offline test separately controls the exact interval between polls. F10 in gameplay unloaded the module and all eight entries matched the executable. Rapid focus changes and partial rollback failures were tested offline only.

### Additional game modes

On the same supported package the tester entered Survival Games and BedWars through the normal command UI. The loaded module matched the isolated build. No tester action selected a form option. An independent read-only sample of the active controller observed its answered flag change from zero to one in both runs.

| Scenario | Observed outcome |
| --- | --- |
| Survival Games Solo | Two subtitle/title pairs had the same receive timestamp. The local spectator overview followed after 3,000 ms. One New Game selection and answered decision at 2,094 ms, then staging and a new Survival Games round. |
| BedWars Solo | Two respawns with repeated subtitle/title pairs caused no selection. After final elimination the spectator form arrived in 3,000 ms. One selection and answered decision at 2,094 ms, then staging and another BedWars round. |
| Murder Mystery | The local victory count increased from three to four. At the podium the server displayed **Game Over!** and **We'll find a new game shortly...** alongside New Game. The module recorded one `server-advancing` veto and no selection. Hive transferred the player 10,609 ms after the form. Two subsequent podium forms also triggered the veto. |
| Block Drop | Elimination produced a subtitle/title pair and spectator HUD without an immediate overview. After 178 seconds the match ended. The podium form triggered the server-advancing veto. Hive started the transfer 11 seconds after that form. No client selection occurred. |

A SkyWars Solo regression run on this build produced one confirmed selection 2,094 ms after the form and returned to staging. Across the session there were three selections, three confirmed answers and four server-advancing decisions. After F10 all eight dispatcher entries matched the installed executable. The tester used Save & Quit, exited Minecraft normally and restored the launcher INI byte for byte.

### Passive SkyWars observations before enabling responses

With general diagnostics off, the first passive build observed two dimension changes and a display objective after one tester-entered `/q SKY` in the featured hub. The game showed staging. A second pair of dimension changes coincided with loading the arena. Falling during warmup returned the player to the arena. Falling after warmup showed a local death, spectating and elimination. Only the title discriminator was recorded at elimination. Neither the warmup return nor the elimination produced an observed Respawn, DeathInfo or SetPlayerGameType decision. These events cannot serve as required positive signals on this path.

With the extended observer, explicit activation in a local Creative world stopped at `local-server`. Joining the featured Hive with the saved preference did not arm observation. After an off/on toggle, the tester entered `/connection` in the hub and `/q SKY` once. The tester reactivated the observer in the arena and entered `/connection` there once. Neither command experiment recorded a qualifying system envelope or CommandOutput. This does not identify the reply format. The observer excludes other shapes and the diagnostic sink can drop records.

| Observation | Milliseconds since the corresponding activation | Fixed decisions |
| --- | ---: | --- |
| Hub to staging | 35515, 35781, 35968 | Dimension twice, then objective |
| Staging to arena | 51359, 51609 | Dimension twice |
| Another team eliminated while the player was alive | After the second activation | No corresponding terminal decision |
| Local elimination | 90797 | Subtitle and title |
| Game Overview showing one death and spectating | 93813 | Form |
| Tester selected New Game in Game Overview | 129859, 130172 | Dimension twice, staging visible |
| Next arena | 148609, 148797 | Dimension twice |

The two transition pairs occurred without a new objective decision after New Game. Neither pair uniquely identifies a round or variant. A form appeared about three seconds after the title pair. Its presence does not identify the form or permit a response. The form had a promotional action above New Game. An arbitrary first action would be unsafe. The tester disabled Auto RQ before the next elimination and saw Game Overview again with no new receive records.

F10 unloaded the module. All ten 26-byte dispatcher entries in the running process matched the installed executable afterwards. Relaunching the module with both logging options off and enabling Auto RQ left those entries unchanged. F10 unloaded the module again. The tester used Save & Quit and exited Minecraft. The process exited and the launcher INI was restored. The module issued zero commands or form responses. No automatic replay, variant match or timing guarantee was established.

### Matchmaking and command ownership

On the supported build with global diagnostics disabled, a featured join and four explicit activations produced the following results. Times are approximate seconds since game launch, recorded by the tester. The end of each sample is shown.

| Time | Independently observed game phase | Detailed log records | Diagnostic |
| --- | --- | --- | --- |
| +142 s | Featured Hive hub | 2–6 | Host and session matched, idle, owner matched |
| +214 s | SkyWars hub via the game selector | 8–12 | Same decisions |
| +263 s | Staging after one tester-entered `/q SKY` at about +246 s | 14–18 | Same decisions |
| +297 s | Playing after the Game Start countdown seen at +283 s | 20–24 | Same decisions |

All four checks reported unverified eligibility, origin and lifetime. These samples cannot exclude a brief queue state in between. The game also displayed a team elimination while the local player retained full health. No match or result was inferred. F10 recorded detach and the module unloaded before Save & Quit. The toolkit issued no command. There was no live busy-state veto, correlated reply, terminal detection or automated requeue.

### Earlier checks

An earlier local Creative check produced one `auto-rq-offline-local-server` entry. Joining The Hive with the saved preference still enabled produced no further entry.

Earlier, both a featured-list join and a temporary `Add and play` entry for [the official address](https://support.playhive.com/how-to-join/) reached the Hive hub. Both exposed a ready primary handler with a nonzero NetherNet peer. Explicit activation on the direct join produced one `auto-rq-offline-host-unverified` entry. A targeted read-only check confirmed that the same live network system held the handler registration and the guarded connector. Neither route yielded a bare hostname. F10 unloaded the module in the hub. After Save & Quit the temporary entry was removed and the original empty server list verified. Neither diagnostic run issued a command.

With the module unloaded, a tester used Minecraft's command UI. The English `/connection` display included `You are connected to server name HUB<digits>` in the hub. A single `/q SKY` led to a 12-player game labeled **SkyWars: Lucky Ores**. In the match the name line ended in `SKY<digits>`. The [reply parser](../GameMod/AutoReq.h) now recognizes `SKY` followed by up to ten ASCII digits and rejects `HUB` with or without digits. Parsing the display alone cannot establish the native reply origin, correlation or team size.

Another team's elimination appeared while the local player still had full health. The local death notice was later followed by the local team's elimination, Game Over and a different team's victory. A new countdown and a second **SkyWars: Lucky Ores** round began without a second queue command or a replay selection. The module remained unloaded. Arrival in a new round alone cannot establish that Auto RQ caused it. No exact-variant replay control was verified.

With the earlier detailed diagnostic enabled and global diagnostics off, a featured join produced `host=official session=matched decision=continuity-unverified` in the hub. After one tester-entered `/q SKY`, separate checks matched during staging and after the Game Start countdown. During approximately eight seconds of sampling after submission, the client lifecycle, attempt, handler and signalling owner showed no change. A queue transition can therefore escape detection by an identity-only poll. This check did not establish whether Minecraft received a TransferPacket or whether the session was uninterrupted. Toggling detailed logging in the INI during play started a new diagnostic sequence. F10 logged detach and the module unloaded. The toolkit issued no command.

A later featured hub check with the guarded owner diagnostic and global diagnostics off recorded `host=official session=matched decision=binding-unavailable`, `stage=receiver decision=origin-unverified` and `stage=request owner=present decision=lifetime-unverified`. This confirms a nonempty service slot behind live guards on the matched instance. No receiver was installed and neither the tester nor the toolkit sent a command during this check. F10 logged detach and the module unloaded before Save & Quit. No live automatic queue, cancellation or outcome observation was exercised.

## Evidence and limits

[Onix Hive Autoqueue](https://github.com/OnixClient-Scripts/OnixClient_Scripts/blob/c0ae44c245e09d0a68f37f12294cd7767d2e06e2/Modules/HiveAutoQueue.lua#L91-L118) keeps the leading letters and hyphens from a connection reply. [Latite AutoReQ](https://github.com/LatiteScripting/Scripts/blob/c1ac8049ca340f80984d233cbfc5213b074cd3d2/Plugins/AutoReQ/main.js#L117-L181) removes digits. These conventions do not establish which numbered instances map to a match. For example, [Solstice](https://github.com/surukotonai/solstice/blob/bdaefe03fcfb55d05dd07bd1cd868a3726e21208/src/Features/Modules/Misc/AutoQueue.cpp#L134-L147) documents `HUB-SKY9`, a hub containing a game name. The offline implementation accepts a complete canonical code from match UI. Only the exact English connection reply allows a trailing instance number, and the remaining code must match a single fixed queue. It rejects internal digits, arbitrary suffixes and all hubs.

Flarial's [mode listener](https://github.com/flarialmc/dll-oss/blob/40ad1870efd021138241192894cfbfacef1aefa5/src/Client/Module/Modules/Misc/HiveModeCatcher/HiveModeCatcherListener.hpp) and [HiveUtils](https://github.com/flarialmc/dll-oss/blob/40ad1870efd021138241192894cfbfacef1aefa5/src/Client/Module/Modules/HiveUtils/HiveUtils.cpp) use packet events for transitions, titles and chat. The [historical AutoRQ module](https://github.com/flarialmc/dll-oss/blob/d037de37b6bf47e7d0d58524b2c2c88714ff1456/src/Client/Module/Modules/AutoRQ/AutoRQ.cpp) relies on packet events and team colors. The [Auto RQ exception](../SPECIFICATION.md#auto-rq-restricted-network-exception) permits only the minimum passive observations on a verified Hive connection and restricted actions through the game, including the verified New Game form. It does not permit chat triggers, suppression or a shared packet API.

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

The static inspector checks distinct packet tables for Text (9), Transfer (85), SetTitle (88), CommandOutput (79) and ClientboundMatchmakingState (353). It also checks the following instructions without installing hooks.

- The client handler at `+0x98` processes managed chat, including sender and verification failures. The separate `+0x7C8` method at `0x79F6D20` reads the text variant at `+0xE8` and type at `+0xA0`. Before the switch, it handles translation, filtering and optional author data. The check at `0x79F71ED` receives the type, an author or empty fallback and the two metadata fields at `+0x38` and `+0x58`. The incoming second argument is overwritten before dispatch. No verified current peer, source classification or generation reaches case 6 at `0x79F795F`. The case receives already processed text. It cannot prove the original shape or distinguish server-owned text from relayed user content. The display call at `0x79F79CE` shares its destination with local command sites `0x772DE5C` and `0x772E18B`. No message body was captured.
- The method at `+0x478` branches on the Transfer reload byte at `0x7A0F89C`. Its other path uses the address and port and calls `0xA475D0`. These fields match the Transfer schema at `0x60ABB60`. This is a potential veto on a verified session. There is no proof it runs for every proxy-side match transition, or that its callback lifetime and restoration are safe. No polling interval proves that an intervening transition was absent.
- The command context moves the origin from the caller at `0x2714CA1` and destroys it after processing. The remote branch looks up the game-owned sender again at `0x2706432` and hands off a stack request at `0x2706454`. At `0x270645B` it copies a global result value before immediate cleanup. No acknowledgement bound to the current session returns through that dispatch. The lifetime of the guarded client and permission to invoke this path from an update remain unverified. Neither a status byte nor a UUID alone would establish an exclusive text probe.

### Guarded matchmaking model

The factory at `0x2BA8233` pairs ClientboundMatchmakingState with dispatcher `0x2BBD5B0`. Client handler slot `+0xB8` gets the game through client slot `+0x1C8` and its guarded owner through game slot `+0x400`. The getter at `0x1246090` reads `game+0x15D8`. The constructor at `0x2A18A00` initializes a separately guarded model at `owner+0x188` and a 32-bit state at `model+0x18`. The switch at `0x7A11B63` selects writers at `0x2A1E8C5` and `0x2A1EFF5` for Matchmaking and MatchFound. Idle and cancellation paths can reset the state to zero.

Only this scalar is sampled. The game owns the model, which need not distinguish individual Hive rounds. Two reads must agree on both guards, the owner and the entire state. Unknown and nonzero states veto the check. No destination, name or options are read. The surrounding registered peer and host must match again before any result is reported.

### Other structured candidates

SetTitle slot `+0x460` checks metadata at `0x7A1653A`, then selects the title type and string at `0x7A1658C`. This does not distinguish server-controlled titles from arbitrary relayed text. The schema at `0x1F59410` exposes objective names and display strings, and `0x6AEA040` exposes score changes. Neither supplies a trusted mapping to this player’s final outcome. DeathInfo at `0x436CA70` describes a cause without proving elimination. ServerStats at `0x1F12CE0` carries timing. GameTestResults at `0x4393590` reports an internal test result.

### Before the display handler

At `0x2B977BC` the factory constructs a TextPacket, then installs the dispatcher at `0x13921E58`. Its table at `0x103E4990` points to `0x2BBB620`. This thunk forwards the second argument unchanged, moves the handler into the first argument, takes the packet from the fourth argument and jumps to slot `+0x7C8`. It performs no comparison with the registered peer and supplies no independent server-only indicator. A different caller at `0x275F0DA` constructs a stack TextPacket and calls the same slot at `0x275F279`. Neither slot dispatch nor an empty sender field establishes who controlled the message. There is no verified source boundary for exposing a body, even with exact identity checks around the operation.

### Receiving structured events

The [Hive observer](../GameMod/AutoReqEvents.h) uses the inbound path before the display handler. At `0x2B92945` the game selects the registered handler from the incoming header and copies the peer. It retains the handler at `0x2B929AA`, creates a shared packet from the masked ID at `0x2B92A52` and passes the peer, handler and shared owner to the packet-specific dispatcher at `0x2B932E7`. The return address is `0x2B932ED`. Local direct handler calls bypass this dispatch. The observer compares the incoming transport, peer kind and ID against the primary handler and checks the registered owner, signalling client, host and live transport session on both sides of each synchronous read. It checks the dispatcher singleton, packet table and back-reference before reading any discriminator. No reference escapes the callback.

The observer uses the existing bundled MinHook source. The worker verifies every route before installation. It enables observation only after checking all installed jumps and relay destinations. Each callback forwards the original arguments once and stays counted until the original returns. During detach, it stops sampling, checks patch ownership, disables each hook, verifies restored instructions, drains callbacks and checks thread positions in both the module and trampoline regions before removal.

An incomplete installation starts the same checked rollback immediately. The worker retries blocked cleanup in the current session and requires fresh eligibility before reinstalling. An unsafe route stays owned and inactive while other routes and independent toolkit features shut down. MinHook and the module stay loaded until every remaining hook, including the window notification, can be removed safely.

The worker disables verified entries even when a callback is still executing. The original function pointers and trampolines remain valid until callbacks drain and the instruction checks pass. Each independent shutdown wait also retries pending route cleanup.

The live path has no text or command-output hook. It reads no chat, title or scoreboard strings. Only the dedicated form route can compare a bounded result template after the expected server event pair. On that same authenticated route a fixed suffix check can veto a reply without inspecting the counters or determining the winner. The podium appears after dimension changes, so this check does not require an earlier pair. It requires the exact English announcement of server matchmaking and the Game Over! form ending. An unknown layout cannot authorize a reply. The earlier passive measurements included two additional metadata-only routes that were removed from the live path.

### Structured command output

The CommandOutput factory at `0x2B9D1E5` installs dispatcher `0x2BBC1F0`. Handler slot `+0x530` checks a guarded level and passes the origin data, sender argument and subclient to the resolver at `0x276D4C0`. It then uses the service at `handler+0xB0` to process output at `0x79F6C6C`. Local command paths at `0x2706821` and `0x27069B7` also reach that processor. Observing the common processor would lose the distinction. The typed path has no demonstrated Hive response correlated with an invocation created and owned by Auto RQ.

### Ordinary command ownership

The UI obtains a reference at `0x1686249` before calling `0x772D4E0`. That path checks a live client guard, can move and reset its input string at `0x772DD04` and takes a second guarded instance via client slot `+0x468`. At `0x1241277` and `0x1241295` the getter reads `client+0x1E0` and acquires the guard reference. After another guard check the command path loads the service from `instance+0xD8` at `0x772DF33`. Guard failure can be fatal. The processor calls a provider through `service+8` at `0x27063BD` and reacquires the sender through virtual slot `+0xA40`. The provider getter at `0x27095F0` follows the instance back to the same network owner and its guarded level. Level methods at `0x2B49F30` and `0x2B4A210` test a flag and fetch a guarded sender. The diagnostic compares the provider and service with the instance, checks the service and level against the registered CommandOutput handler, and checks for a live sender guard and nonempty slot. It never follows the sender or calls the service.

Both the UI and macro paths supply an owned client reference to `0x772D4E0`. The routine clears and releases that reference at `0x772E9FF`. The command context moves the player origin and releases it at `0x2714CD9`. The shared entry returns status at `0x772EA73` without exposing the invocation UUID. Other callers construct their own origins and command storage for specific UI actions. The counted update supplies neither the owned reference and storage nor a verified command phase. Matching read-only guards cannot substitute for ownership. No exclusive probe boundary or authenticated reply was established.

The controller accepts decoded server system messages (`MessageOnly`, type 6) or plain titles (type 2) only after independent verification of server origin. A missing author alone is insufficient. Reject sender or platform identity, translation, filtered content and unknown shapes. No verified native receiver yet distinguishes these server-owned bodies from user-controlled text before exposing the body. The schema alone cannot supply that guarantee.

The text probe requires an accepted request, exclusive observation and a nonzero event sequence at submission. Accept the first exact subsequent system reply immediately in the same verified match before the five-second deadline. A second reply or conflicting observation before submission retires the match. A title cannot supply the reply. A separate CommandOutput fixture requires the exact Player invocation UUID and a single successful AllOutput message without optional identifiers, parameters, raw JSON or a data set. Mixed receipts fail. Neither fixture establishes the native sender's ownership, safe invocation on the current thread or receipt of the actual Hive reply.

## Offline checks

The screen tests install real MinHook trampolines on synthetic sites. They exercise a late installation failure, entry restoration while a callback holds its trampoline, a changed first patch and cleanup retries during independent shutdown. Separate fixtures check rapid focus loss and return, two immediate same-size saves between polls, competing writes, cancellation and expired readback. The settings cases exercise all three supported encodings. Tests drive the low-level keyboard callback with complete default and rebound key presses between updates. A controlled blocked read checks cancellation, late completion and safe thread lifetime during shutdown. Synthetic gameplay stacks cover the pending and published overview, local and shared blockers, duplicate forms and dismissal.

Run `python tests/visual/isolated.py build` for the native tests and `.\visual-test.ps1 -Scene Auto-Req -Frames 3` for the settings page. The latter uses the production Home registry. The editor test saves both settings to a temporary INI, reloads them and checks that the controller uses the persisted delay.

`python tests/InspectBuildProfileTests.py` checks missing or changed executable evidence. The native screen fixtures pair a synthetic game and client, exercise valid and rejected connection states and verify that the unbound runtime stops after one check. They reject mismatched service owners, provider back-references, handler levels and sender guards. They also cover both busy states, a changed model, malformed high bytes and an unverified session despite matching owner evidence. A test receiver drives the same runtime through a probe, correlated reply, terminal result and one exact queue. The runtime verifies the current session before reading a snapshot, then rechecks the owner, settings, session and decision age before submission. A newly known exact mode can supersede an unnecessary probe. The binding must live through the counted callback drain.

The [queue command list](https://support.playhive.com/commands/) supplies 27 individual game and variant codes, including `SKY`, `SKY-DUOS`, `SKY-SQUADS`, `SKY-MEGA` and `BUILD-DUOSX`. Only one canonical code per destination is accepted. Explicit unavailability cancels the attempt. Random choices, hubs, unlisted variants and conflicting observations cannot trigger a queue request.

The [overview fixtures](../tests/ScreenInputTests.h) exercise the production receive guard, every truncation and embedded NUL position, mismatched and duplicate labels, a second response, controller ownership, stack publication, generation changes and the delay window. The separate [command tests](../tests/AutoReqTests.cpp) replay match transitions, wins, losses, eliminations, final deaths and placements. The observer must distinguish a terminal death from a respawn and a team loss from another team's elimination. Results and modes have independent provenance and session and match identifiers. The controller checks both against the current frame. No result or code can arm a later round. The next observed mode is compared with the requested variant, without using the previous code as a fallback.

Each session and match generation must increase monotonically on its owner thread, without reuse. An absent matchmaking event means the continuous observer received no update. A lost read must invalidate the snapshot. Only Idle can preserve a pending action. All other states, including MatchFound and RequeueAsParty, cancel it. The fixture uses a five-second probe deadline, a 250 ms maximum decision age and a 35-second maximum terminal age. These are conservative local limits.

The first verified terminal result starts the delay. No replay offer is required. A negative indication, withdrawn offer, unreadable snapshot or server-started countdown retires the match even if matchmaking still reports Idle. Consume the match on the first attempt, including an unconfirmed submission. The trace distinguishes consumption from handoff to a receiver. Before the next update, `TryDispatch` requires a fresh snapshot and settings. Only a fixed command literal reaches the synchronous test callback. Reentry, dropped attempts, stale generations, conflicting evidence, lost controls and transitions cancel work for that match. The next match can confirm arrival once when its variant is independently observed in the same session without an intervening cancellation. [Screen tests](../tests/ScreenInputTests.h) use the actual reader on synthetic player and shared stacks to interrupt a request with chat, a server form, a transition or Client Menu.

In ANSI, UTF-16 and UTF-8 BOM files, all three Auto Req settings accept one matching pair of single or double quotes around the value. The reader rejects values of 127 or more characters after removing the quotes and before trimming whitespace inside them. An absent delay uses two seconds. An explicitly empty, malformed or out-of-range delay disables Auto Req. Both controls use the same validation on save and reload. Enabling with an invalid delay fails without changing the saved switch. Correcting a delay makes the existing switch value effective immediately.

## Remaining verification

New Game responses were verified in SkyWars Solo and Duos, Survival Games Solo and BedWars Solo. Murder Mystery wins showed automatic advancement by Hive. There is no verified win template requiring a client response. Other variants, placements, account-specific layouts and locales remain unverified. A non-Hive server was not authorized for live testing. Foreign session rejection, lost focus, busy queues and changed owners have offline coverage only. The native command path remains unbound. Public testing requires authorization under [The Hive's client modification rules](https://support.playhive.com/allowed-and-denied-mods/).
