# Build Diagnostics

## Zoom and menu timing on 1.26.7101.0

In a stationary first-person Creative view at 30°, capture the central 1920 × 960 pixels of a 3840 × 2036 client with DXGI Desktop Duplication. Match the fixed stone wall against scaled copies of the initial frame, masking the crosshair. For each desktop presentation, estimate the angle as `2 × atan(tan(15°) / scale)`. Compare its performance-counter timestamp with the logged key edge. Keep the configured curve and duration fixed and fit only a constant presentation delay per transition.

Ten trials used 500 ms In, 320 ms Out and ease strength 7. Three entry and seven release windows had no accumulated frames from the key edge through the target duration plus 165 ms. In those windows the fitted delay was 51–55 ms and each window's mean absolute angular error was below 0.10°. Other windows included merged desktop updates. The worker timings below include all trials and measure key release to the restoration log, including scheduling and cleanup.

| Preset / minimum | Release from | Calculated release | Worker observation |
|---|---|---|---|
| 20° / 10° | 20° | 500 ms | 513 ms |
| 20° / 10° | 12.61° | 367 ms | 374–413 ms |
| 20° / 10° | 10° | 320 ms | 333 ms |
| 25° / 5° | 25° | 500 ms | 506–519 ms |
| 25° / 5° | 13.75° | 399 ms | 406–416 ms |

Entry completion took 501–512 ms. In the 413 ms outlier, successive wall measurements after release showed approximately 12.6° at 55 ms, 14.8° at 72 ms, 24.0° at 155 ms, 28.8° at 255 ms and 29.97° at 355 ms. The final eased steps are smaller than the measurement resolution. The observations cannot establish an exact endpoint from pixels or cover every native FOV.

One menu cycle showed the first change 118 ms after input and the settled panel at 451 ms. Closing took about 132 ms from the first visible dimming to near-clear. Desktop updates can merge, so these are sampled intervals. On the ground, V toggled crouch and both opening the menu and detaching with F10 restored standing.

## Build profiles

For the resource-pack investigation, see [Pack switching on Bedrock 1.26.7101.0](PackSwitcher.md). It compares the saved selection, effective client stack and rendered textures during live reload and recovery tests.

For the **1.26.7101.0** port, run the standard-library static inspector against the installed executable:

```powershell
$game = Get-AppxPackage Microsoft.MinecraftUWP
python diagnostics\InspectBuildProfile.py (Join-Path $game.InstallLocation 'Minecraft.Windows.exe')
```

It validates the exact PE identity, option and screen vtable bindings, screen and input instructions, camera and FPS call destinations, and complete Full Bright producer and consumer bytes. It also validates Nametag gates/getter bindings and all Always day helper/caller contexts. It does not open a process, modify files, or establish visual behavior.

On the reference PE, `tabList.staticEvidenceMatches` checks the [social player list, level title, identity and skin landmarks](TabList.md). These static checks cannot establish runtime contents or live input routing.

On the reference PE, `packSwitcher.staticEvidenceMatches` reports the [pack loading and recovery landmarks](PackSwitcher.md#can-a-prepared-replacement-keep-the-current-owner) and the native reload instructions and bindings. Inspect `packSwitcher.checks` for mismatches. These checks contribute to the exit status. Static matches alone cannot establish live readiness or rendered results.

On the reference PE, `autoReq.staticEvidenceMatches` covers the [connection lifecycle, signalling and peer checks](AutoReq.md#resolved-signalling-target-and-registered-session) and [incoming event and request sites](AutoReq.md#incoming-events-and-request-ownership). The separate `liveBindingAvailable` field remains false. These comparisons cannot establish an authenticated Hive session.

After a game update, the inspector reports the observed PE timestamp and image size and exits with status 1 if the identity differs. To compare the same reference addresses against the newly installed executable, use:

```powershell
$game = Get-AppxPackage Microsoft.MinecraftUWP
python diagnostics\InspectBuildProfile.py --compare-reference (Join-Path $game.InstallLocation 'Minecraft.Windows.exe')
```

The JSON lists each comparison, including the camera smoothing contexts, the Client Menu input and render call sites, and the mouse event argument loads. A missing range counts as a mismatch. A matching range alone cannot establish feature compatibility. The exit status remains 1 for an unrecognized image regardless of individual matches.

## Live and Snapshot Rendering Tools

`InspectNametag.py`, `InspectAlwaysDay.py`, `InspectFullBright.py` and `InspectScreenInput.py` target 1.26.7101.0. Older FOV/probe scripts retain their previous-build profiles and are not the current build validator. Before using any tool with another version, independently verify its profile.

The Python scripts use the standard library. When reading a live process, they verify the supported package identity and open it only for querying and reading memory. They do not inject DLLs or modify game memory. `FovMemoryProbe.ps1` is also read-only, but it can scan a large memory range and saves the resulting snapshot to a local JSON file. PID is a required parameter and must not be copied from an old example.

`InspectNametag.py --snapshot` and the `--coff` option write local files/snapshots for analysis; these outputs are not part of the repository. Treat them as local diagnostic data and inspect their contents before sharing.

Examples for the currently supported build:

```powershell
$processId = Get-Process -Name Minecraft.Windows | Select-Object -First 1 -ExpandProperty Id
python diagnostics\InspectNametag.py $processId
python diagnostics\InspectNametag.py $processId --always-day
python diagnostics\InspectNametag.py $processId --full-bright
python diagnostics\InspectNametag.py $processId --snapshot artifacts\nametag-image
python diagnostics\InspectAlwaysDay.py --snapshot artifacts\nametag-image
python diagnostics\InspectFullBright.py --snapshot artifacts\nametag-image
python diagnostics\InspectScreenInput.py --snapshot artifacts\nametag-image
```

A static inspection, snapshot, or diagnostic counter does not replace in-game behavior verification. The technical rationale for the current hooks and reference addresses for the supported build are in [FINDINGS.md](../FINDINGS.md); exact bytes are in `GameMod\*Profile.h`.

`InspectNametag.py` reports the own-player, depth-material, HUD-suppression, actor-loop-exit, player-name-mask, and name-cache-refresh sites. For installed bridges it checks their continuation addresses and reports active callbacks. Set `[Diagnostics] Enabled=true` before startup to collect detailed traces in the `logs` directory next to the launcher. Nametag traces include `hud_overrides`, `names_mask_overrides`, and `name_refreshes`. Check the visibility and text of the label in-game alongside those counters.

`InspectScreenInput.py` checks the native screen getters, transition producer, constructors, background name, and vtable bindings against an image snapshot with the supported PE identity. ScreenView `+0x480` is a transition flag; stable debug/toast overlays have zero there. The native cubemap is accepted only at the bottom of the shared stack, after verifying its separate vtable and fixed-name getter. The module's Zoom log records `screen_profile` and `screen_client`; zero means the profile or client is not available and shortcuts must remain disabled.

In local 1.26.7101.0 worlds, holding `T` activated Zoom and wheel input changed FOV without moving the hotbar selection. Release and safe detach restored the original FOV and bounds. Chat accepted `T` and `K` as text. `F10` was blocked in pause and detached the module from gameplay.

For additional live checks, try a configured Zoom letter such as `F` and sign or anvil text entry. Open chat while holding Zoom and confirm FOV restoration and normal UI scrolling. Close chat while keeping a shortcut held, then release and press it again. Only the fresh gameplay press should activate it. Repeat with other feature shortcuts temporarily configured to letters.
