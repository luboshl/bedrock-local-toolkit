# Bedrock Local Toolkit

A local add-on for Minecraft Bedrock on Windows. It consists of a C# launcher and a custom C++ game module that adds local controls and rendering features. It is not a replacement game client.

This is an unofficial community project. It is not affiliated with, endorsed by, or sponsored by Mojang or Microsoft.

Use this software at your own risk. It is provided "as is", without warranties of any kind. To the maximum extent permitted by applicable law, the authors and contributors are not liable for damage or loss arising from its use.

## Basic project principles

- **Local-only changes:** No server or world changes.
- **No external client or updater:** No automatic updates.
- **No hidden network activity:** No telemetry or runtime downloads.
- **Auditable source:** Built from source; MinHook source and license included.
- **Verified changes:** Exact game build and targets checked before modification.

## Current build status

The launcher supports **Bedrock v26.71 (package 1.26.7101.0 x64)**. The native profiles passed 165 static checks against the installed game image.

The launcher started Minecraft and reloaded the module in an existing session with strict checks enabled. Local Overworld checks covered held Zoom, wheel adjustment and restoration, ordinary T and K input in chat, the FPS display in windowed and F11 modes, both third-person Nametags with hidden HUD, the F7 toggle, the F6 sky and cloud change, the F8 lighting change, Client Menu rendering and blur settings, and safe detach. See the [specification](SPECIFICATION.md) for the verification limits.

## Features

| Feature | Key (default) | Details and verification |
| --- | --- | --- |
| Zoom | T (hold), mouse wheel | Hold to zoom, scroll to adjust the FOV, and release to return to the original view. Zoom adjusts horizontal and vertical mouse sensitivity throughout each transition. |
| Tab List | Y (hold) | Enable it on Home to see up to 64 players in the current world. Static and offline checks only. |
| Toggle Sneak | Minecraft Sneak or Custom Key (default V) | Enable it on Home. Press once to sneak and again to stand. |
| Always day | F6 | Keeps the rendered sun at noon and the moon below the horizon, with daytime sky colours. World time keeps progressing normally. Day/night toggling was visually checked in a local world; exact celestial position still needs a dedicated check. |
| Nametag | F7 | Displays your name in both third-person views, including when F1 hides the HUD. Both third-person views, hidden HUD, F7 toggling, and first-person suppression were checked in a local world. |
| Full Bright | F8 | Temporarily changes parameters of the standard local light texture; it does not change gamma, player state, or saved lighting. F8 visibly changed cave lighting in the local test world. |
| FPS counter | INI setting | Bottom-left `FPS: 60` display with a Main Color label, white number and a 65%-opaque black panel over a blurred background. Counts game updates over one-second intervals. Off by default. The display was visible in gameplay with the HUD shown and hidden. |

Always day and Full Bright are enabled automatically after their profiles are verified, and Nametag is enabled when valid camera options are available. Their shortcuts toggle them off and on. Zoom preparation is automatic, but Zoom remains hold-to-use.

### Utility controls

| Control | Key (default) | Behavior |
| --- | --- | --- |
| Client Menu | 2 | Shows local status, module switches, and settings over blurred, live gameplay in the Minecraft client area. |
| Safe detach | F10 | Restores modified values and hooks, and detaches the module. Minecraft keeps running. |

Press the menu key (default **2**) during windowed or borderless gameplay to open the menu over the world. The menu grows from 85% to full size as it fades in. Closing retraces the same motion. Opening takes 340 ms and closing takes 140 ms. A numeric `AnimationDurationMs` under `[ClientMenu]` overrides both durations (0 to 500 ms). Leave it blank for the separate defaults.
Reset All Settings restores both default durations for the next fresh opening. The three icons above it open **Home**, **Favorites** and **Settings**. The Windows hand pointer marks clickable controls.

- **Home** lists modules alphabetically across each row beneath the bundled portrait. A square in Main Color means on and a dark grey square means off. Click a row or its square to toggle a module. Click its gear or right-click the row to open its settings. Pack Switcher has a session switch and no settings page. Use the wheel over the list, drag the scrollbar thumb, or click the track to scroll without changing your hotbar slot.
- **Favorites** starts with Always Day, Full Bright, Nametag and Zoom. An existing list, including an empty one, stays as you saved it. Click the star on a module page to add or remove it. For modules without settings, right-click their row. A star in Main Color means pinned. The list is saved in the toolkit INI. Use the back arrow to return to the originating grid.
- **Settings** always opens General Settings, including from a module page. It controls the menu shortcut, three blur layers and accent color.

Module headings use Minecraft TEN from the installed game. Values use Minecraftia or the game's Mojangles fallback. Labels use Proxima Soft Bold, falling back to Arial Rounded MT Bold and then Segoe UI Bold. Without any of those three faces the menu renderer cannot start. No fonts are bundled or downloaded.

**Tab List** starts off. Enable it on Home, close the menu and hold **Y** during gameplay. Release the key to hide the list. Open its gear to change the key, scale, position, background opacity, independent background blur (0 to 8), text and avatar sizes, rows per column, or hide the title, count or avatars. The preview uses sample players and fits beside the settings. The switches and settings are saved. The default grid grows from left to right after every eight players, with at most eight columns. The count includes the whole roster even when only 64 fit.

Your name appears first in Main Color. On a verified Hive connection the title displays **The Hive**, even with Auto RQ off. Otherwise it uses the world name supplied to Minecraft. Unavailable skins leave an empty space. The shortcut leaves Minecraft's controls intact, so pick a free key if Y already has an action in your game. Tab still navigates the Client Menu. When Y is taken, the toolkit uses the first free key from Tab, F4, F5, F9, F11, F12, F13 and F14. See the [roster source and verification limits](diagnostics/TabList.md).

**Auto RQ** is unavailable for live queuing. [Issue #213](https://github.com/luboshl/bedrock-local-toolkit/issues/213) tracks live requeueing into the same variant. The Home switch saves your preference. A notification above the menu explains the limitation when you enable it. The exact-variant controller can start the delay at a verified final death or elimination, with or without a death menu. The current build lacks a verified live variant source, proof of final elimination and an owned command sender. It sends no commands and never selects a generic New Game. See the [offline tests and optional diagnostics](diagnostics/AutoReq.md).

**Pack Switcher** is experimental on Minecraft for Windows 1.26.7101.0 x64. Turn it on at Home, close the Client Menu and use Minecraft’s own **Settings → Global Resources** to change installed packs. Exit Settings normally. Check the saved list in Global Resources and verify the actual textures separately. Back captures the selection immediately. A background check verifies the active profile, pack inventory and new textures before saving the native list. A previous selection is backed up as `global_resource_packs.json.blt.bak`. Refreshing graphics can briefly interrupt rendering. If the renderer stays busy, the refresh can time out while the saved choice remains in place. Required server packs and the game’s global-pack exclusions still take precedence.

In a local Creative world, turning a test pack on and off changed the terrain and hotbar textures without rejoining. The active pack persisted across a full game restart. Other worlds and asset types may behave differently. The guarded reload supports newly activated standalone local packs with valid manifests and textures. Check the selection in Global Resources after a failed reload. See [pack switching and recovery](diagnostics/PackSwitcher.md).

Click a switch to toggle it, or click a track or drag its thumb to change a number.
The box on the right shows the saved value. Click it to type an exact number or change a key.
Camera smoothing, Ease out and both animation times have separate keyboard selections for the switch and slider. While a switch is off, its dependent control is dimmed and ignores input.

Use **Tab** to cycle through the three tabs unless it is your menu key. Use the arrows to navigate Home,
**Enter** to toggle the selected module, and the keyboard **Menu** key to open its
settings. Press **F** to pin or unpin a selected module or the current module page if F is not your menu shortcut. Select the back arrow and press **Enter** to return to the grid. In a settings page,
use **Left** and **Right** to adjust a slider or **Enter** to edit a key binding or toggle a switch. Only a click inside the number box starts numeric typing. **Esc** or the menu key closes the menu. A click outside the panel and navigation closes the menu. While waiting for a key, an outside click cancels the binding and closes the menu. **Esc** cancels an edit in place. An outside click during numeric or color editing cancels that edit in place.
The gameplay crosshair disappears while the menu is open. Closing restores it and Minecraft's mouse controls.
Switching applications with **Alt+Tab** or clicking another window keeps the menu anchored to Minecraft. Windows covering Minecraft also cover the menu. While another app has focus, clicks, scrolling and keys pass through to that app. Only the game scene is blurred. Return to Minecraft to interact with the menu again, or press **Esc** or your menu shortcut there to close it. The page, selection, scroll position and unfinished edit survive the switch.

Minimizing Minecraft or opening pause, chat or inventory hides the menu until verified gameplay resumes. Minecraft's usual focus-loss pause applies again after you close the menu.
In **Settings**, adjust **Background Blur** for the game scene, **Menu Blur** for the panel and **Box Blur** for individual rows. Each has a switch and a slider from 0 to 8. New configurations start at 0, 3 and 6 respectively. Each enabled, nonzero region uses its own blur strength. The navigation bar uses Box Blur. The panel and avatar stay still while shared modules slide between their Home and Favorites positions. Turning a layer off preserves its value. Changes apply immediately and persist across launches.

**Reset Settings** restores a single module's defaults. Scroll to the bottom of Zoom or Tab List to find it. Resetting Tab List turns it off and restores its **Y** shortcut. In General Settings, choose **Reset All Settings** and then **Confirm Reset All** to restore the menu and every configurable module. Press **Esc** to cancel. Resets preserve your Favorites, session switches and launcher-only settings. If a default key conflicts with a shortcut outside the reset, free the key first.

Choose **Settings → Main Color** and click the color value. Type six hexadecimal digits after the supplied #, or paste **#FF8800** or **FF8800** with **Ctrl+V**. A complete valid color saves immediately. Use **Backspace** to correct a digit, **Delete** to clear the field and **Enter** to finish. **Esc** discards unfinished input. Main Color applies to active controls, slider fills and handles, notification branding, the FPS label, the Tab List heading and your name. The default is `[ClientMenu] MainColor=#00BAFF`.

Choose **Settings → Client Menu Key** and press an unused key. The new binding takes effect immediately for both opening and closing the menu. It is saved as `[Shortcuts] ClientMenu`. The default is **2**. Existing bindings stay in place. When the menu key is missing and 2 is assigned elsewhere, the menu tries 6, then K.

**Toggle Sneak** starts disabled each session. Left-click its Home tile to enable it. Right-click for **Use Custom Key** and **Custom Key**. With the switch off, tap your Minecraft **Sneak / Fly Down** key to start or stop sneaking. With the switch on, that key remains a regular hold. Tap your separate custom key to latch or release the hold. Either source keeps Sneak active. In Creative flight the same action descends.

Keep Minecraft's keyboard toggle crouch option off. The toolkit reads the active profile's saved keyboard layout and binding. Profiles can use different keys. Unreadable options, an unknown account or a conflicting active shortcut leave input unchanged. Opening menus, leaving gameplay, focus loss, rebinding, disabling or detaching clears the latch.

Choose an unused **Custom Key** distinct from Minecraft's own controls. It is saved in `[Shortcuts] ToggleSneak`. When omitted, the toolkit uses the first free toolkit shortcut from V, B, N, M, J, H and G. The old `[ToggleSneak] Custom` setting is ignored.

All toolkit shortcuts must be distinct. The launcher logs invalid feature settings, including conflicting shortcuts. The module uses validated startup defaults when the Zoom or shortcut configuration is invalid. Legacy `[Shortcuts] StatusIndicator` entries are ignored.

Zoom, Nametag, Always day, Toggle Sneak and Full Bright switches apply for the current
session. The menu saves settings to `bedrock-toolkit.ini` and applies Zoom and
Nametag changes immediately. FPS position updates as you move either slider. Font and visibility changes apply on the next configuration refresh. The menu preserves the BOM when saving UTF-8 configuration files.

Use the in-game Client Menu for module settings, or edit `bedrock-toolkit.ini` next to the launcher. Manual edits use the same format as [`config/bedrock-toolkit.ini`](config/bedrock-toolkit.ini). Shortcuts and feature settings reload during gameplay. Experimental compatibility applies at the next module startup. The build script copies the packaged default INI only when the destination has no INI. Individual missing settings use their built-in defaults, and the older `Fov` setting remains a fallback for both perspectives.

Under `[Zoom]`, set the mouse sensitivity for each destination field of view. Each value accepts decimals from −50 to +50. Add 50 to obtain the percentage of normal rotation. The destination uses linear interpolation between the two settings and holds the nearest endpoint outside them. Sensitivity follows the displayed FOV throughout key and wheel motion. It reaches the preset scale as you cross the preset, even if you scroll during entry. Releasing T follows the same path back to normal. When the preset equals your original view, the final 2.5° of the last wheel notch blend back to normal sensitivity. Older 100 FOV values are ignored.

| Setting | Default | Normal mouse rotation | Legacy percentage fallback |
| --- | ---: | ---: | --- |
| `SensitivityOffsetAtFov30` | −10 | 40% | `SensitivityAtFov45`, then `SensitivityAtFov25` |
| `SensitivityOffsetAtFov1` | −45 | 5% | `SensitivityAtFov1` |

If an older INI sets a midpoint below 5% and omits the deep sensitivity, the deep value starts at that same percentage. For example, a 3% midpoint imports as −47 at both 30 and 1 FOV. You can edit either value independently.

The **In animation time** and **Out animation time** sliders show whole numbers from 1 to 50. Multiply by 10 for milliseconds. For example, 25 means 250 ms. The INI stores whole milliseconds (0–500). An older value between steps keeps its exact timing until edited and displays the nearest selectable unit. The switches disable each direction independently without changing the saved time. Older INIs supply `TransitionDurationMs` and `ZoomOutDurationAtFov1Ms` as fallbacks, capped at 500 ms.

Pressing T takes `ZoomInDurationMs` to reach your perspective preset. When you release T, the displayed FOV determines how long it takes to return to your original view, even if you pressed T again during a return. At or above the active preset, the return takes the full In time. Below the preset, the time changes linearly in degrees from In at the preset to Out at your minimum FOV. With a 25° preset and 200/300 ms, releasing at 15° takes 250 ms. The Out switch disables the return animation at any depth. Wheel and live preset adjustments use In for a lower FOV and Out for a higher one.

With **Ease out** enabled, key and wheel motion starts fast and slows down toward the destination. Pressing and releasing without scrolling uses the same easing in logarithmic image scale in both directions. Wheel motion eases to a full stop at every enabled strength. Adjust `EaseOutStrength` from 1 (quadratic) to 10 (strong slowdown). The default is 7. Turn it off for constant speed in projection space. Changing strength keeps the animation times intact.

The two perspective presets and **Minimum FOV** support 5°–107.4°. Holding T moves toward the active preset, bounded by the chosen minimum and your original gameplay FOV. Scroll in to the minimum or out to that original angle, including angles above the preset. The default 25° to 5° interval takes eight notches. A reversal starts from the displayed value. The checked release returns to your original angle, including native settings above 107.4°. Minecraft can limit the final view independently. At a normal FOV of 110° in stationary Creative flight, a short zoom toward 107.4° can appear delayed because the camera stops widening around 107.5° even as the option changes.

Set `CameraSmoothingEnabled=true` under `[Zoom]` to smooth mouse-driven camera turns while holding Zoom. `CameraSmoothingStrength` accepts 1–10 and defaults to 5. Higher values spread each turn over a longer interval. The Zoom log reports whether the supported game's camera input profile validated.

Under `[nametag]`, `show_when_hud_hidden=true` keeps your own name visible when F1 hides the HUD; it defaults to `true`. Set it to `false` to hide the name with the HUD. F7 still controls Nametag, and the name stays hidden in first person. Other actors' names and hovered-object labels retain their native HUD suppression.

Turn on **Show current FOV** at the bottom of Zoom Settings to see the verified Minecraft FOV option throughout gameplay, including when Zoom is inactive. It uses the same text and padding as FPS in a separate bottom-right panel and works with FPS off. Minecraft may apply additional gameplay modifiers to the final camera projection. An unavailable reading hides the panel. Both readings fade out as the Client Menu opens and reappear for positioning on the FPS page. Opening the menu restores normal FOV and blocks the Zoom key.

The FPS counter starts off. Enable it on Home or set `enabled=true`. In `bedrock-toolkit.ini` **next to the launcher**, configure it with:

```ini
[fps_counter]
enabled=true
font_size=32
x_position=0
y_position=0
```

Set `enabled=false` to hide it or adjust `font_size` from 12 to 48 device-independent units. The square-cornered panel starts at the bottom left with the same padding on all four sides of the rendered text. X and Y range from 0 to 100 percent of available travel, measured rightward and upward. The sliders keep eight device-independent units clear at each edge and leave room for the FOV panel. Text, padding and margins follow display scaling. External changes reload within about half a second without restarting the client or module; missing or invalid font sizes use 32, while invalid enabled values disable the counter. The counter appears in foreground gameplay, including with the F1 HUD hidden, and hides over Minecraft interfaces and loading screens. It shows `FPS: --` until the first one-second measurement of game updates. Sampling continues while another app has focus or Client Menu is open, so the current reading is available when you return. It uses installed Minecraftia or privately loads Minecraft's own `data\fonts\Mojangles.ttf`; no fonts are bundled or downloaded. If neither font is available, the counter remains hidden.

Version checking is strict by default. To let the launcher attempt to start with a different Minecraft package version, add:

```ini
[Compatibility]
AllowUnsupportedGameVersion=true
```

This experimental option bypasses only the launcher’s exact package-version check and the module’s exact PE build identity gate. The package family, game process identity, and x64 architecture checks remain mandatory. It does not make another build compatible: each feature still requires its existing profile and target validation, so features whose checks do not match remain disabled. A failed or ambiguous check must not result in a memory write or hook installation. Set the value to `false` or remove it to restore strict version checking; missing, invalid, and false values all keep the strict default.

Module shortcuts work only on verified gameplay screens. In chat, menus, and other text entry screens, keys and the mouse wheel remain available to Minecraft. Opening one of these screens restores the original FOV and ends active Zoom; release any held shortcut before using it again after returning to gameplay. Chat input and blocking F10 in the pause menu were confirmed in a local world.

## Compatibility

- **Operating system:** Windows, x64.
- **Verified game build:** `Microsoft.MinecraftUWP_1.26.7101.0_x64__8wekyb3d8bbwe`. Other versions are unsupported; the opt-in below permits an experimental launch attempt only.
- **Game modes:** The toolkit targets local single-player and multiplayer without server setup or operator privileges. In-game verification to date covers local worlds.

The launcher checks the exact game build and rejects unsupported versions by default. Do not assume another game version is compatible.

## Install and run

To use a prebuilt package, download a `win-x64` ZIP from [GitHub Releases](https://github.com/luboshl/bedrock-local-toolkit/releases). If no release is published yet, follow the source build steps below.

1. Download the `win-x64` ZIP and extract it into a permanent, writable folder.
2. Install the [x64 .NET 10 Desktop Runtime](https://dotnet.microsoft.com/en-us/download/dotnet/10.0) and Minecraft for Windows if needed.
3. Double-click `Launcher.exe` in File Explorer. The launcher starts Minecraft for Windows or reuses the running session, starts the toolkit module, and exits silently. Press **F10** in gameplay to detach the toolkit, then open the launcher again to start a new toolkit session.

The circular SkyDon avatar slides in at the top center and expands into a **SkyDon Client** banner. After five seconds it collapses and slides away. Opening the menu keeps the banner above it. **Closing...** replaces it during safe detach. The game keeps focus. Closing Minecraft ends the toolkit session automatically. If only some features are available, check Client Menu or the logs for their status. The launcher shows **OLD Version** for a rejected game build and **ERROR** for other startup failures, even if the game renderer is unavailable. Check `logs/latest.log` beside the launcher for the cause.

If you launch again during **Closing**, the launcher waits up to fifteen seconds for safe shutdown and then starts the toolkit once. If shutdown is still pending, the launcher reports **ERROR** and leaves restoration running. Allow it to finish before trying again.

Keep the extracted files together, including `menu-avatar.bmp` and `menu-icons.png`. A missing portrait or icon sheet is reported as an incomplete installation. If another toolkit copy is already active, its current banner finishes before the launcher shows the error. Check Client Menu and the per-feature logs for readiness after startup.

To pin the toolkit, right-click its open taskbar icon and choose **Pin to taskbar**. To add it to Start, create a shortcut to `Launcher.exe` in your user Start Menu Programs folder, then find **Bedrock Local Toolkit** in Start and pin it. Keep the extracted folder in place so the shortcut continues to work.

To update in place, close the toolkit and Minecraft. Extract the new ZIP into a temporary folder and copy its files over the original installation, keeping the original `bedrock-toolkit.ini`. The existing shortcuts still point to the same `Launcher.exe`. The release INI is available in the temporary folder if you want to compare defaults.

Alternatively, build the project locally:

1. Install the [build requirements](#build-from-source).
2. Run the build and test command below.
3. Run `artifacts\launcher\Launcher.exe`.

The launcher rejects game builds other than the one listed above by default. The optional `[Compatibility] AllowUnsupportedGameVersion=true` setting permits an experimental attempt, but does not provide compatibility or bypass feature profile checks. Use the add-on only in worlds where you accept the risks of unofficial software.

## Build from source

Requirements:

- Windows x64
- x64 MSVC and the Windows SDK
- .NET 10 SDK

From the repository root, run:

```powershell
.\build.ps1 -Test
```

This builds the C++ game module and C# launcher, then runs the isolated automated tests. The tests cover launcher settings and native behavior against synthetic memory. See [`SPECIFICATION.md`](SPECIFICATION.md) for the security requirements and live verification boundaries.

For UI changes, run `.\visual-test.ps1` in PowerShell 7.3 or later to render the Client Menu
through DirectX 12 WARP without starting Minecraft. Inspect the PNGs and local gallery
under `artifacts/visual/`. The [visual testing guide](tests/visual/README.md) covers
animation frames, saved backgrounds, regression comparisons and tests on an inactive desktop.

Zoom uses a high-resolution animation clock, deferred diagnostics and input-aware waits. The supported camera path scales floating-point mouse turns before optional smoothing. Cumulative mouse readings retain their native precision.

## Publish a release

Releases are built by GitHub Actions when a version tag is pushed. From a clean checkout of the changes intended for release, create and push a version tag:

```powershell
git tag -a v1.0.0 -m "v1.0.0"
git push origin v1.0.0
```

The `Create Release Tag` workflow builds and tests the project, then publishes a GitHub Release with generated notes and a `win-x64` ZIP containing the launcher and its required files. It adds the `v` prefix to the version and publishes versions such as `1.0.7-pre01` as prereleases. The ZIP contains the framework-dependent WPF launcher, which requires the x64 .NET 10 Desktop Runtime.

## Continuous integration

GitHub Actions builds the project and runs the automated tests for pull requests targeting `main` and every push to `main`. It uses the same `.\build.ps1 -Test` command documented in [Build from source](#build-from-source).

## Safety and limitations

- Features affect only local controls or rendering. The toolkit leaves the server protocol, world time, saved world, player attributes, and persistent game objects untouched.
- The project has verified profiles for one exact game build. A game update may make it incompatible. The optional `AllowUnsupportedGameVersion` setting only permits an experimental launch attempt; unmatched feature profiles continue to disable their feature.
- Some features or rendering combinations still need in-game verification. The feature table distinguishes verified behavior from outstanding checks.
- Safe detach may defer restoration and detachment if another party has changed the relevant code or a callback is still running. Do not force-unload the module in that state.

## Troubleshooting

- **The launcher rejects the game:** Check that the installed package is exactly `Microsoft.MinecraftUWP_1.26.7101.0_x64__8wekyb3d8bbwe`. Other builds are unsupported unless the experimental `[Compatibility] AllowUnsupportedGameVersion=true` setting is enabled.
- **A shortcut does not work:** Return to gameplay, release the key and press it again. If the keyboard hook missed the menu key, the toolkit can reinstall it automatically. The missed press is never replayed. Check [`config/bedrock-toolkit.ini`](config/bedrock-toolkit.ini) for distinct shortcuts under `[Shortcuts]`. Shortcuts also remain disabled while screen discovery is incomplete or cannot safely identify the active screen. With diagnostics enabled, see `screen_profile` and `screen_client` in `logs/zoom-status-<PID>.log`.
- **Logs:** The launcher creates `logs/latest.log` on errors. Native feature failures produce per-feature files in the same folder. Set `Enabled=true` under `[Diagnostics]` before launching the toolkit to collect detailed startup and runtime traces.
- **A feature behaves differently than expected:** Check its verification status in [Features](#features); some behavior has not yet been tested in-game.
- **The build fails:** Confirm that the x64 MSVC tools, Windows SDK, and .NET 10 SDK are installed, then review the build output.

## Contributing

Before starting substantial work, open an [issue](https://github.com/luboshl/bedrock-local-toolkit/issues) to discuss the proposed change. Changes to game behavior or security mechanisms must follow [`SPECIFICATION.md`](SPECIFICATION.md).

## Support and bug reports

Please use the [GitHub issue tracker](https://github.com/luboshl/bedrock-local-toolkit/issues) for questions and bug reports. Include the supported game build, steps to reproduce, expected and actual behavior, and relevant build or test output. Do not include personal data or sensitive files.

## Third-party components

The repository includes MinHook source under [`GameMod/vendor/minhook/`](GameMod/vendor/minhook/). See its included [`LICENSE.txt`](GameMod/vendor/minhook/LICENSE.txt) for the third-party license. The release ZIP includes the project and MinHook license texts in its `licenses/` folder.

## Project documentation

- [`docs/`](docs/) - additional project documentation and guides.
- [`AGENTS.md`](AGENTS.md) - repository guidelines for development.
- [`SPECIFICATION.md`](SPECIFICATION.md) - project scope, security requirements, and verification limits.
- [`FINDINGS.md`](FINDINGS.md) - technical findings and design rationale.
- [`diagnostics/`](diagnostics/) - read-only diagnostic tools for the supported game build.

## License

Original code in this repository is licensed under the [MIT License](LICENSE). This license does not cover Minecraft or grant rights to Minecraft's code, assets, or trademarks. Third-party components retain their own licenses; see [`GameMod/vendor/minhook/LICENSE.txt`](GameMod/vendor/minhook/LICENSE.txt).
