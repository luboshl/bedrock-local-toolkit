# Pack switching on Bedrock 1.26.7101.0

## Native Global Resources

**Experimental.** Enable Pack Switcher on Home, close Client Menu and open Minecraft's own Settings → Global Resources. Use the native Available and Active sections and leave with Minecraft's normal Back control. The module has no pack list or Apply button. Compare the selected order and effective textures separately.

The [settings integration](../GameMod/NativePackSettings.h) is restricted to this exact build. The five branch sites and related bindings are part of the [pack profile](../GameMod/PackSwitcherProfile.h). The code preserves the original pregame decisions and never changes the general settings mode flags.

1. The game update checks the original caller, owner thread, session, level, global manager and local pack policy. A busy renderer or loader leaves the settings context intact between Move and Back. The settings worker uses the unique Options owner to identify the matching account. Conflicting inactive profiles cannot supply the selection. A missing active path, changed profile or ambiguous inventory prevents activation.
2. The available and unowned callbacks share a thunk. The decision at `0x6897629` requires the original available callback, a verified owner and a type 3 controller with the global suffix. The selected-row decision at `0x6934A57` retains Minecraft's remaining per-row checks. Add-on, world, unowned and Realms actions receive no exception.
3. The global move callback at `0x692E106` records user intent without opening a file. On `button.menu_exit` at `0x66491B0`, check both controllers, the manager, global model, current session and unique writable path. Capture the previous and edited lists synchronously. The callback never waits for the worker and never enables the main-menu writer. In particular it leaves the original gameplay branch intact even on a successful capture.
4. The layout follows the native serializer at `0x2DE2770`. The unique global row contains the previous 0x50-byte entries at `+0x60` and the shared entries at `+0x30`. The serializer filters the latter by the enabled flag at `0x2DE281D`. The comparator at `0x2E8E84F` orders them by ascending unsigned priority. Take UUID and version from the metadata identified at `0x2DE2BE0`. Match the two-word UUID and three version components to the native formatter at `0x10111E0`. Each list is bounded to 512 entries. No borrowed row or string survives the callback.
5. An installed pack with variants is read-only. Match the previous name at entry offset `+0x30` to the optional JSON `subpack` field emitted at `0x101137D`. The selection logic at `0x2DE2B91` uses the enabled entry's signed index and a variant stride of `0x48`. Copy the selected name only, handling both inline and heap storage. Bound the list to 512 variants and each UTF-8 name to 1,024 bytes. A nonnegative index beyond the list uses the native empty default. A negative index with variants would omit the row, so refuse that snapshot. Require the previous, active and disk rows to agree on identity, version and name. An empty default can match an omitted field. Keep the original JSON object, including any unrelated metadata.
6. After Back, the game update rechecks selection ownership and global policy before handing the snapshot to the worker. Saving is independent of HUD visibility and renderer readiness. The settings worker checks the native previous list against the captured account's original selection. Reject duplicate identities or priorities, changed versions, unsupported activations, removed unrelated rows, changes to subpacks and invalid textures. Preserve the order and metadata of unrelated entries. Scan the same active profile before and after PNG validation. Recheck the file identity and contents under one exclusive handle before backup and writing. If the file was missing, create it only if still absent. Another process winning the race leaves its file and the previous backup untouched.
7. Recheck the owner and session before committing. Keep a read guard over the saved bytes through the loader handoff. A cancellation during a write permits checked recovery of those exact bytes. Once committed, opening another screen or a failed graphics refresh cannot reverse the user's choice. Only the graphics stage requires eligible gameplay, an idle loader, a ready renderer and a verified platform policy. If graphics stay busy for 60 seconds after Back, skip the refresh and release the guard. The saved selection and backup remain in place. The guarded global loader starts at `0x11BFED0`. The game update checks for state 2 as soon as the reload is submitted and on subsequent updates, waits for state 3, rebuilds generated textures and checks both hot-reload jobs before refreshing renderer caches. Detaching cannot cancel submitted jobs.

Opening Global Resources can rewrite the previous selection in Minecraft's JSON formatting. In a local world a 70-byte single-pack selection became 93 bytes before the next move. Treating this as a conflicting user edit prevented the following deactivation. The settings worker now accepts only whitespace changes outside string literals in the same existing file and directory chain before validating the native list. It keeps the refreshed bytes for backup and cancellation. The two inventory scans and final exclusive comparison still check the exact file identity and bytes.

The six synchronous suspension callbacks each return 1 on every normal exit on this build. The profile checks their return sequences as well as their entry points. Recheck the session, manager, loader, device and tables before each step and before queuing the full resume. An unexpected return, native fault or lost owner gives no evidence that a partial sequence can be resumed safely. Stop further reloads in that case. No independent partial-stage rollback is verified.

A **Check your selection in Global Resources** notification means the worker has not confirmed a changed file for the last native move. A refused move, unchanged selection, unsupported pack, lost owner, concurrent edit or interrupted write can leave this status. Check Global Resources again before retrying. The adjacent `.blt.bak` preserves previous bytes when available. It cannot provide crash-safe recovery or restore GPU resources.

Offline tests cover the five executable branches, a stalled worker at Back, native identity and priority, a conflicting creation, edit or identical-byte replacement after the last scan, two accounts, corrupt PNGs, unsupported dependencies, cancellation and retention of a committed list. Mixed-list tests activate and deactivate an ordinary pack alongside an unchanged variant or empty default. They check the preserved JSON and backup, and verify refusal on mismatches, malformed names and unsupported additions or removals. A separate phase test keeps the renderer or loader busy from before Back through timeout, verifies the committed file and backup, and checks that no graphics call occurs. Recovery before expiry requires the same manager and eligible gameplay, then dispatches one refresh without saving again. Suspension tests inject a lost owner or abnormal result at each stage.

In a local Creative world on 1.26.7101.0, enabling, disabling and enabling a standalone development pack through Global Resources changed both the stone terrain and selected hotbar slot after returning to gameplay each time. The native resume intervals were 1.94–2.24 seconds. The changes were visible without rejoining. After Save & Quit and a full game restart, the pack was still active and both textures were visible. Deactivating it restored the original visuals and empty selection. F10 unloaded the module in both sessions. This check covered one local world and one pack. Cross-world behavior, arbitrary assets and native failure recovery remain unverified.

## Historical live checks in a disposable local world

These checks used the previous custom pack list. They establish limits of the renderer refresh and do not verify the new Settings path.

The assigned launcher loaded the worktree module on Windows x64 1.26.7101.0 at 3840 × 2224. Four temporary development packs used fresh UUIDs and distinct marker colors. The tester used the Client Menu for all switches. The local Creative command `/packstack client` was only an independent observation.

- Blue → red → blue → yellow worked without leaving the world. Adding red above yellow and swapping priority both ways changed the effective order, terrain, selected slot and inventory icons. The held stone block and bow changed too. The held apple and stick kept their initial texture across switches even after a slot change. Both the client and the separate actor item renderer used the current item atlas handle. Clearing their maps did not resolve this visual mismatch.
- Eight completed switches in one run took 2.69–3.06 seconds each from preflight to renderer refresh. This measures the test machine and small fixtures only. A second Enter during Apply did not launch a second reload. Removing the selected manifest before Apply left the prior file and terrain intact. Restoring it and applying again worked.
- F10 with the menu open stayed in the menu. Closing the menu and pressing F10 while resume was queued unloaded the module and left the game running with the new global selection. The assigned launcher attached to the same process again and another switch worked.
- A trial that rebuilt the entire client renderer crashed Minecraft on the second switch (fault RVA `0x5F89CA7`). The implementation now refreshes individual caches. Before adding PNG validation, invalid stone plus a valid HUD marker yielded a checkerboard and the new HUD. Selecting the former pack restored the terrain in that world.
- With validation enabled, an invalid blue stone PNG triggered a menu error and left the red terrain and saved red selection intact. After restoring the PNG, red → blue → red worked in the same world. The client stack, terrain, hotbar and held bow agreed after both switches. The saved selection was red and its backup was blue.

The earlier menu reported renderer progress and saved order. It cannot certify every asset. Replacing files after validation, corrupt non-PNG content and asynchronous game failures can still result in partial updates. Sound, fonts, sky, animations, long sessions and multiplayer remain unverified. All switching tests ran in the local copy.

## What the client can refresh

The [static inspector](README.md#build-diagnostics) matched the installed x64 image and existing profiles. The following are read-only observations from the executable, using its strings, x64 cross-references, runtime function table and disassembly. RVAs identify inspection points on this build. They do not establish safe entry points, ownership or thread affinity.

| Area | Evidence and limits |
| --- | --- |
| Discovery | `0x1A54180` references the asynchronous repository refresher and `RepositoryLoading::reloadUserPacks`. `0x2EDF0E0` references the repository refresh queue. Discovering a pack leaves its activation and rendering unconfirmed. |
| Selection | `0x2EFDB70` references `global_resource_packs.json`. The global loader at `0x11BFED0` has direct calls at `0x1291B26` beside the startup label `loadGlobalResourcePacks`, and `0x11D4A66` in a conditional path that also references `/main-menu`. Direct calls alone cannot exclude indirect callers. |
| Replacement | The loader passes a candidate to `0x1A075C0` before the conditional call to `0x1A08AA0`. The setter can replace a stored pointer and invoke cleanup on the displaced object. The latter routine combines listener results and can return before rebuilding. A changed pointer gives no guarantee that textures are ready or that a previous complete stack is available for rollback. |
| Texture refresh | `0x3317C90` warns that the hot reloader excludes archived packs. The resume paths at `0x11E4E60` and `0x121C380` reference texture, atlas and font reload stages. A graphics-mode change was tested separately below. It does not establish that device recovery ran. |
| World reload | `0xA7AE920` references the two reload descriptions. `0xA7AF440` references the host-only restriction. The packaged English strings distinguish script reload from world reload. The latter requires the host, so it cannot serve regular server players. |
| Recovery | `0x1201CA0` references the global reset after a previous loading failure. `0x124E900` references a low-memory atlas fallback that reduces texture detail. Neither message establishes recovery of the previous live stack. |

## Can a prepared replacement keep the current owner?

**Minecraft can compose a separate list. No inspected path demonstrated an independent set of renderable resources.** To reproduce the static observations below, run the [build inspector](README.md#build-diagnostics), inspect `packSwitcher.checks` and follow the branches in x64 disassembly. All addresses are RVAs. These checks cover selected instructions, bindings and strings. They cannot resolve every indirect caller, prove thread ownership or authorize a game call.

### Global selection and listener veto

1. The loader calls `0x11C02F0` at `0x11BFF16`. Follow `0x11C0545` to the new stack allocation, the callback reference at `0x1B80FA2` and the jump at `0x1B9C385` into the function referencing `ResourcePackStackAnon::addToStack`. Constructing entries gives no guarantee that every dependency resolved. The unavailable-dependency trial below illustrates why saved and effective lists must be checked separately.
2. Before the setter, one branch can already clear the manager's inclusion flag at `0x11BFF55` and update its dirty flag. Mode 1 at `0x11C0012` can clear the source, replace slot `+0x138` at `0x1A079B3` and dispatch cleanup on the displaced owner at `0x1A07AA9`. The loader checks the dirty flag at `0x11C0032` afterwards. No safe cancellation point inside this loader was established. The switcher performs cancellation checks before entry.
3. The listener vote at `0x1A08AEC` can jump to `0x1A08BFD`, past both rebuild calls and the flag clear at `0x1A08BF4`. Game update checks the dirty flag and can call the same rebuild at `0x1207BD6`. A veto gives no assurance that the request is cancelled. The normal rebuild uses the current destination at `+0x58`, then can dispatch listener slot `+8` at `0x1A08BDE`. The loop advances without testing a per-listener success result.

### Independent composition and asynchronous work

The refresh path references `Async<void>` for `reloadUserPacks` at `0x1A54315`. The call at `0x1A42335` leads to a routine referencing `Async<PackModifications>` at `0x19F8277`. Neither result identifies a complete texture set or a GPU completion signal.

The composer at `0x1A08C40` accepts a destination. It tests the manager's inclusion flag at `0x1A08CF3` and reads manager slots `+0x140` and `+0x148`. Four other direct calls illustrate the limits of separate output.

| Call | What the caller does | Missing evidence |
| --- | --- | --- |
| `0x1A09C2B`, `0x1A0A4A1` | Compose into local temporaries from current slots `+0x130` and `+0x138`. Combine per-entry results or collect matching entries. | No separate atlas owner or render completion. |
| `0x207F73A` | Iterate temporary entries in steps of `0x120`, pass them to helpers and clean up the vector at `0x207F7FF`. | No retained candidate with a rollback lifetime. |
| `0x2DE43D2` | Use a separate allocation and two local inputs. The caller constructs a shared object via `0x19FDE90`, prepares `ui/_ui_defs.json` at `0x2DE4621` and dispatches at `0x2DE4674`. | A separate lookup does not establish isolation for terrain, items, fonts or the full HUD. |

### Atlas completion and recovery

The resume registrations associate `onResumeQueueReloadTexturesAtlas` with `0x1218A00` and `onResumeWaitReloadTexturesAtlas` with `0x1219520`. Both queue calls at `0x1218C66` and `0x1218F36` pass type 6. The registration table labels types 6 and 7 TerrainAtlas and ItemAtlas respectively. Counting those submissions as two independently completed groups would be unsafe.

- Preparation already touches game-owned objects. Before the two submissions, calls at `0x1218BA9` and `0x1218E70` pass the objects from game fields `+0x14D0` and `+0x14D8` respectively. With a non-null input, the helper reads a 32-bit field at receiver offset `+0xFC`, raises zero to one and stores it back at `0x330997E`. This does not prove a visible change, but rules out treating that preparation path as read-only.
- The wait starts with a true result. If the field at `+0x6A8` is null or its field at `+0x40` is nonzero, it returns directly. Otherwise it queries type 6 at `0x121959A`. One path through that query compares a count with zero at `0x1B77A01`. This cannot certify decoded content. Font, particle and actor waits are separate stages.
- Follow tables `0x1034C580` and `0x1034C5B0` through their third entries. Their callbacks independently pass game fields `+0x14D0` and `+0x14D8` to `0x121CFA0` with different flags. The shared fallback table at `0x1034C550` leads to `0x124E900`, which reads the current composed stack via `+0x230` then `+0x58` and references the reduced-detail notice. No inspected branch supplies the prior complete generation or a fence for its last GPU use.
- Microsoft's [hot reload table](https://learn.microsoft.com/en-us/minecraft/creator/documents/addondevelopmentworkflow?view=minecraft-bedrock-stable#hot-reloading) excludes textures, models and sounds from ordinary script reload. The [1.26.0 update notes](https://learn.microsoft.com/en-us/minecraft/creator/documents/update1.26.0?view=minecraft-bedrock-stable) describe refreshing already enabled development packs on world reload. Neither documents a regular player's uninterrupted switch between installed packs.

### Reproduce the offline checks

Run from the repository root in PowerShell 7.3 or later on Windows.

```powershell
python tests/InspectBuildProfileTests.py
.\tests\PackStagingTests.ps1
python tests/visual/isolated.py build
```

The [offline model](../tests/PackStagingTests.ps1) decodes HUD, terrain and item PNG markers with System.Drawing using generated probes or a disposable copy of BLT182A through BLT182D supplied via `-FixtureRoot`. It assigns fresh identities, assumes a fixed required entry and treats D's dependency as unavailable. Both runs passed A → B → A → C → A, missing and duplicate identities, removal, missing input, invalid terrain after HUD decode, invalid item after two decodes, timeout, busy and stale completion. Only a complete candidate replaces the simulated active reference. The model assumes a single owner and a generation change on removal. It cannot establish Minecraft's dependency resolution, rendering, cancellation, server precedence or resource lifetime.

Missing optional pack folders and folders without a manifest are skipped. A readable malformed manifest remains unavailable. If enumeration fails or a discovered manifest cannot be read, reopen Pack Switcher to retry. An incomplete scan cannot enable edits or overwrite the selection or backup.

The native tests exercise folder discovery and saved selection handling, including empty and bounded scans, interrupted enumeration, long labels, malformed and disappeared manifests and symbolic links when supported. Isolated temporary profiles cover backup and restoration, changes in either scan, an unreadable duplicate and PNG validation after a transient read failure.

## Preloaded candidate with a late texture error

On 1.26.7101.0, a tester used main-menu Global Resources to enable two disposable development packs with unique IDs. The initially empty candidate sat above a base supplying red patterned stone and a red selected hotbar slot. The original installation had no custom global selection. The assigned launcher loaded the tested module. Only the tester changed the fixtures and ran local commands. The following steps took place in one Creative world without leaving for the main menu between checks.

| Step | Effective stack and rendered resources |
| --- | --- |
| Enter the world | Both the saved order and `/packstack client` showed the candidate above the base. Both markers were red. |
| Add a non-PNG file named `textures/blocks/stone.png` and a valid blue `textures/ui/selected_hotbar_slot.png` to the candidate, then run `/reload all` | Both fixture names remained in order in `/packstack client`. Stone showed the black and magenta missing-texture checkerboard and the slot turned blue. The listed base did not protect either image. |
| Remove only those two candidate files | Stone still showed the checkerboard and the slot stayed blue. |
| Run `/reload all` again | The same two names appeared in the same order and both red markers returned. |

In 960-pixel-wide captures, a 146 × 101 stone sample at (208, 219) contained 10,678 red pixels initially, zero after the failure, zero after removal alone and 10,679 after recovery. The 36 × 32 slot at (492, 535) contained 904 red, 904 blue, 904 blue and 904 red pixels respectively. The selected channel had to exceed 25 and twice each other channel. A repeatable missing-texture pattern distinguished the failed asset from ordinary fallback.

The tester also opened Pack Switcher by keyboard with ten rows including the warning and seven extra folders with incomplete manifests. Four Down presses revealed the last folder and Enter returned Home. All temporary folders and the fixture-only selection were removed after Save & Quit and normal exit.

This alternative recovered two resources by explicitly undoing file changes and **interrupting play with a second world reload**. It did not preserve the old images through the failure, prove recovery for all resources, or provide a regular player with a safe live switch.

## Local experiments

The earlier fixtures were temporary, unpacked development resource packs with distinct UUIDs and version 1.0.0. They replaced common block, item and hotbar images, including `textures/blocks/stone.png` and `textures/ui/selected_hotbar_slot.png`, with 16 × 16 PNGs. Each used two white diagonals per eight pixels over a solid color. A used red, B blue, C yellow and D magenta. D declared an unavailable dependency. The test installation started with no custom global selection. Only test packs were moved or edited. The world was a local Creative world with commands available, stone in view and the hotbar visible.

Three observations were kept separate throughout the tests.

1. Read the ordered pack IDs in `global_resource_packs.json`. “Stage” below means changing only that test selection on disk.
2. Read the active list in Global Resources and use `/packstack client` in the local world to check effective pack names.
3. Inspect the stone and selected hotbar slot independently after loading. Both must match the intended pack in these fixtures. A pack name alone cannot show whether either image refreshed.

The assigned launcher and its loaded module were verified in the same game process throughout. No direct calls to unverified native methods, listener overrides or forced device resets were used.

| Experiment | Observation |
| --- | --- |
| Activate A in main-menu Settings → Global Resources | The activation toast and active count changed before the selection file existed. Leaving the page showed the loading dialog and saved A. In the world, the client listed A and both markers were red. |
| Stage B while playing with A | A remained active and red. In-world Global Resources listed B under My Packs. Selecting B offered no Activate action and selecting A offered no Deactivate action. Closing the page left B on disk. |
| Run `/reload`, then separately `/reload all` | The first reported reloading functions and scripts. The second displayed Loading World and interrupted play. Neither promoted B. The client still listed A and both markers stayed red. |
| Replace A's own images with C's yellow pattern, keeping B staged | The display stayed red initially. After `/reload all` both images turned yellow while the client still listed A. Removing just A's stone image and repeating gave vanilla stone with a yellow slot. Restoring A's files and selection and repeating recovered both red markers. |
| Stage D above A in the main-menu UI, then make D unavailable before applying | The missing dependency produced a warning with a choice to go back or continue. After continuing, the UI showed D above A. Moving D out of discovery before leaving the page resulted in D and A saved, but only A among the probes in the world. Both markers were red. This tests an unavailable candidate during menu application, not an in-world rollback. |
| Stage B and change A's files to yellow again. Switch Vibrant Visuals → Fancy → Vibrant Visuals in the world | Lighting changed in both directions. The client kept A and both markers stayed red. The main-menu option allowing in-game graphics changes was temporarily enabled for this test. |
| Deactivate A and activate B through the main menu, then re-enter. Stage A and try `/reload all` | The native menu applied B and both images were blue. The reverse request from gameplay left B active and blue with A saved. Staging C also left B active. |
| With C saved, move B out of discovery and run `/reload all` | All probes disappeared from the client list and both markers vanished. Restoring B's directory and saving B again failed to restore either the stack or the images, including after another `/reload all`. Save & Quit, viewing B as active in main-menu Global Resources and re-entering recovered B and both blue images. |
| Preload A above B through the main menu as a fallback experiment | Both packs appeared in order and both images were red. Removing A's stone image and reloading the world produced blue stone and a red slot with both packs listed. Removing A entirely and reloading left B alone with both images blue. |

As a cross-check, the same 120 × 140 terrain region and 31 × 30 slot region were sampled in 900-pixel-wide captures. A red or blue pixel required that channel to exceed 25 and twice each other channel. With A above B the samples contained 12,144 and 690 red pixels respectively. After removing A's stone image, the terrain sample contained 10,266 blue pixels and no red ones, while the slot still had 690 red pixels and no blue ones. With A absent both samples were blue by the same test (10,273 and 662 pixels).

The layered experiment demonstrates per-resource fallback. This is valid for a partial pack, but cannot distinguish an intentional omission from a failed replacement. The unavailable-folder trials model loss of access. They do not simulate every late decoding, allocation or rendering failure. The two markers give no assurance about all items, models, sounds or frame pacing.

The Servers tab stayed on its loading indicator on two visits. No server session was established. Regular-player switching, server pack priority and connection continuity remain **unverified**. No server commands were sent.

## Design references

The [Nickel source](https://github.com/Mitsuaaki/nickel-client/blob/288073812fad30738cdaac75914f145aed120d17/native/game_pack_switcher.hpp) describes quiet recomposition, graphics resume and item registry lifetime. The [Flarial source](https://github.com/flarialmc/dll-oss/blob/40ad1870efd021138241192894cfbfacef1aefa5/src/Client/Module/Modules/Misc/PackChanger/PackChanger.hpp) describes settings and device-loss changes. Neither client was run or bundled. The toolkit uses its own game update hook, Windows SDK JSON support and a build-specific native profile.
