# Pack switching on Bedrock 1.26.7101.0

**No tested operation switched installed global packs during uninterrupted gameplay.** A world reload refreshed assets in a pack that was already active. When the client lost that pack, restoring its files and saved selection failed to bring it back, even after another world reload. Returning through the main menu and re-entering the world recovered it without restarting Minecraft.

The Client Menu therefore offers read-only discovery and marks live switching unavailable. These findings address [#182](https://github.com/luboshl/bedrock-local-toolkit/issues/182) on one retail Windows build. They leave open the possibility of a different native operation.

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

Read-only inspection of the matching installed executable traced the specific branch used by the global loader. At 0x11C0012 the loader selects mode 1. In that branch, differences in list length or compared entry fields lead to the ownership transfer at 0x1A079A5. It clears the source, replaces the slot at +0x138 and invokes the displaced object's virtual cleanup at 0x1A07AA9 if present. The caller only checks the rebuild flag at 0x11C0032 afterwards. The listener vote at 0x1A08AEC can still bypass both rebuild calls at 0x1A08B1A and 0x1A08B23. A repository refresh before this transfer provides no proof of atlas readiness or retention through a failed listener vote. Forcing graphics resume or delaying it by a frame count cannot establish those guarantees either.

The browser looks only for nonempty manifests in ordinary subdirectories of the shared resource and development pack folders. Its automated test includes a valid resource manifest, an incomplete one, a missing one and a development folder. Only the directory category and folder name are displayed. Removing a manifest and scanning again leaves the other entries intact and creates no selection file. The browser has no operation to activate, mutate or reload a pack.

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

This alternative recovered two resources by explicitly undoing file changes and **interrupting play with a second world reload**. It did not preserve the old images through the failure, prove recovery for all resources, or provide a regular player with a safe live switch. Switching remains unavailable.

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

## What would change the decision

The observed UI restriction, world reload and resource fallback are client behavior. The toolkit has a separate constraint under its [security requirements](../SPECIFICATION.md#security-and-implementation-requirements). It cannot force acceptance by modifying persistent game state or bypassing the normal checks. Neither the [Nickel implementation](https://github.com/Mitsuaaki/nickel-client/blob/288073812fad30738cdaac75914f145aed120d17/native/game_pack_switcher.hpp) nor the [Flarial implementation](https://github.com/flarialmc/dll-oss/blob/40ad1870efd021138241192894cfbfacef1aefa5/src/Client/Module/Modules/Misc/PackChanger/PackChanger.hpp) was run.

A useful next investigation is to trace whether the repository's asynchronous preparation can build a separate candidate stack, including its atlas, without publishing it. Look for an owner-thread completion signal covering all consumers and a cancellation path that keeps the old resources usable. Require failure isolation for dependencies, loss of a source after discovery and late texture errors before attempting repeated switches in a local world and on a server. A menu toast, successful discovery or saved ID cannot substitute for those checks.
