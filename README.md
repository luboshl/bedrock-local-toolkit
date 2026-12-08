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

The launcher supports **Bedrock v26.65 (package 1.26.6501.0 x64)**. All native feature profiles have been ported and checked against the installed game image.

**Package 1.26.7003.0 is unsupported.** Its executable failed the static checks for the v26.65 profiles. The launcher reports the version mismatch when starting this build with default settings.

A local Overworld test confirmed startup and Zoom activation. The mouse wheel changed FOV, and opening chat or pressing Esc restored FOV and sensitivity. Physical Zoom-key release still awaits verification. The FPS display was visible with the HUD shown and hidden. The test also confirmed Nametag in both third-person views with hidden HUD, F7 toggling, first-person suppression, F6 switching between native nighttime and daytime sky, Full Bright (F8), and F10 restoration and unload. Camera smoothness at FOV 1, geometry occlusion, and the sun's exact overhead position still need dedicated visual checks.

## Features

| Feature | Key (default) | Details and verification |
| --- | --- | --- |
| Zoom | T (hold), mouse wheel | Smooth local FOV transition; defaults to 25° in first person and 29° in third person, with a 75 ms transition. `SensitivityScalingStrength` controls how quickly sensitivity falls as FOV narrows. `MouseSensitivity` sets the percentage of that curve used at maximum Zoom. The uniquely verified game option is adjusted with compare-and-swap and restored only while ownership remains unchanged. Cumulative GameInput mouse coordinates pass through unchanged. Local checks covered activation, wheel adjustment, option validation, and restoration when opening chat or pressing Esc. Physical Zoom-key release, low-FOV camera movement, and desktop mouse response still need dedicated checks. |
| Always day | F6 | Keeps the rendered sun at noon and the moon below the horizon, with daytime sky colours. World time keeps progressing normally. Day/night toggling was visually checked in a local world; exact celestial position still needs a dedicated check. |
| Nametag | F7 | Displays your name in both third-person views, including when F1 hides the HUD. Both third-person views, hidden HUD, F7 toggling, and first-person suppression were checked in a local world. |
| Full Bright | F8 | Temporarily changes parameters of the standard local light texture; it does not change gamma, player state, or saved lighting. The user visually confirmed it works on the supported build. |
| FPS counter | INI setting | Bottom-left `FPS: 60` display with larger white Minecraft-style text and a black, 65%-opaque rectangular background. Counts game updates over one-second intervals; enabled by default and configurable. The display was visible in gameplay with the HUD shown and hidden. |

Always day and Full Bright are enabled automatically after their profiles are verified, and Nametag is enabled when valid camera options are available. Their shortcuts toggle them off and on. Zoom preparation is automatic, but Zoom remains hold-to-use.

### Utility controls

| Control | Key (default) | Behavior |
| --- | --- | --- |
| Client Menu | K | Shows local status, module switches, and settings inside the game frame over blurred, live gameplay. |
| Safe detach | F10 | Restores modified values and hooks, then detaches the module when restoration is safe. |

Press **K** during windowed or borderless gameplay to open the menu over the lightly blurred world.
Use the Windows mouse pointer to interact. Left-click a module to toggle it, right-click
Zoom, Nametag, or FPS to open its settings, and click the avatar to return Home.
Scroll over a settings list to see more rows. One wheel notch moves one row while the hotbar keeps its slot. Use the arrows to navigate Home,
**Enter** to toggle the selected module, and the keyboard **Menu** key to open its
settings. Select the avatar and press **Enter** to return Home. In a settings page,
press **Enter** to edit the selected value. **Esc** and **K** close the menu.
The gameplay crosshair disappears while the menu is open. Closing restores it and Minecraft's mouse controls.
Switch applications with **Alt+Tab** and return to the same page, selection, and scroll position.
In **Settings**, drag **Background Blur Strength** or use the left and right arrows to adjust it
from 0 to 8 pixels. The default is 3. The background updates immediately and the toolkit saves
the value in its INI file.
K is reserved for the menu. The launcher flags conflicting shortcuts in older
configurations. Legacy `[Shortcuts] StatusIndicator` entries are ignored.

Zoom, Nametag, Always day, and Full Bright switches apply for the current
session. Menu settings are saved to `bedrock-toolkit.ini`. Zoom settings apply
after restarting the module. Nametag's HUD setting applies immediately, and
FPS counter changes apply on its next configuration refresh. The menu preserves the BOM when saving UTF-8 configuration files.

Open **Settings** in Bedrock Local Toolkit to edit shortcuts, Zoom, Nametag, the FPS counter, and experimental compatibility. The editor updates `bedrock-toolkit.ini` next to the launcher and keeps other entries and comments. Manual edits use the same format as [`config/bedrock-toolkit.ini`](config/bedrock-toolkit.ini). Use **Reload from disk** to pick up external edits while the window is open. FPS counter settings apply live. For the other settings, restart the module by using Safe detach in gameplay, then close and reopen the toolkit. Restarting both Minecraft and the toolkit also applies the changes. The build script copies the packaged default INI only when the destination has no INI. Individual missing settings use their built-in defaults, and the older `Fov` setting remains a fallback for both perspectives.

Under `[Zoom]`, `SensitivityScalingStrength` accepts values from 1 to 2 and defaults to `1.5`, including for existing configurations. Use `1` for the original optical curve or increase it for finer control at low FOV. For a normal FOV of 70°, the default gives about one ninth of the previous sensitivity at 1°. `MouseSensitivity` (0–100, default `45`) sets the percentage of the curve used at 1°. If a key appears more than once in a section, its first value takes precedence. Zooming out smoothly restores the player's original sensitivity. GameInput cumulative mouse coordinates remain unchanged so small input deltas are never discarded by scaling or rounding. If the sensitivity option cannot be uniquely verified, Zoom continues without changing it.

Set `TransitionDurationMs` under `[Zoom]` to change animation speed. Regular Zoom takes the configured time. Wheel adjustments and key release take at least that long, with more time for larger changes in magnification. Deep Zoom-out uses 65% of the magnification-based extension, so releasing the Zoom key starts a quicker return while preserving the smooth transition.

Set `CameraSmoothingEnabled=true` under `[Zoom]` to smooth mouse-driven camera turns while holding Zoom. `CameraSmoothingStrength` accepts 1–10 and defaults to 5. Higher values spread each turn over a longer interval. Restart the module after editing the settings. The Zoom log reports whether the supported game's camera input profile validated.

Under `[nametag]`, `show_when_hud_hidden=true` keeps your own name visible when F1 hides the HUD; it defaults to `true`. Set it to `false` to hide the name with the HUD. F7 still controls Nametag, and the name stays hidden in first person. Other actors' names and hovered-object labels retain their native HUD suppression. Restart the module to apply configuration changes.

The FPS counter is enabled by default. In `bedrock-toolkit.ini` **next to the launcher**, configure it with:

```ini
[fps_counter]
enabled=true
font_size=28
```

Set `enabled=false` to hide it or adjust `font_size` from 12 to 48. Both settings reload within about half a second without restarting the client or module; missing or invalid font sizes use 28, while invalid enabled values disable the counter. The counter appears during foreground gameplay, including F1-hidden HUD, and hides while Client Menu is open. It counts calls to the supported build's game update function once per second. It uses installed Minecraftia or privately loads Minecraft's own `data\fonts\Mojangles.ttf`; no fonts are bundled or downloaded. If neither font is available, the counter remains hidden.

Version checking is strict by default. To let the launcher attempt to start with a different Minecraft package version, add:

```ini
[Compatibility]
AllowUnsupportedGameVersion=true
```

This experimental option bypasses only the launcher’s exact package-version check and the module’s exact PE build identity gate. The package family, game process identity, and x64 architecture checks remain mandatory. It does not make another build compatible: each feature still requires its existing profile and target validation, so features whose checks do not match remain disabled. A failed or ambiguous check must not result in a memory write or hook installation. Set the value to `false` or remove it to restore strict version checking; missing, invalid, and false values all keep the strict default.

Module shortcuts work only on verified gameplay screens. In chat, menus, and other text entry screens, keys and the mouse wheel remain available to Minecraft. Opening one of these screens restores the original FOV and ends active Zoom; release any held shortcut before using it again after returning to gameplay. This screen filtering passes isolated tests but still needs in-game verification.

## Compatibility

- **Operating system:** Windows, x64.
- **Verified game build:** `Microsoft.MinecraftUWP_1.26.6501.0_x64__8wekyb3d8bbwe`. Other versions are unsupported; the opt-in below permits an experimental launch attempt only.
- **Game modes:** The toolkit targets local single-player and multiplayer without server setup or operator privileges. In-game verification to date covers local worlds.

The launcher checks the exact game build and rejects unsupported versions by default. Do not assume another game version is compatible.

## Install and run

To use a prebuilt package, download a `win-x64` ZIP from [GitHub Releases](https://github.com/luboshl/bedrock-local-toolkit/releases). If no release is published yet, follow the source build steps below.

1. Download the `win-x64` ZIP and extract it into a permanent, writable folder.
2. Install the [x64 .NET 10 Desktop Runtime](https://dotnet.microsoft.com/en-us/download/dotnet/10.0) and Minecraft for Windows if needed.
3. Double-click `Launcher.exe` in File Explorer. The toolkit opens in its own window and starts Minecraft for Windows or reuses the running session. If startup fails, follow the message in **Startup**, then select **Retry**. Use **Open Log** for launcher diagnostics. Closing the toolkit leaves Minecraft running.

While the game runs, **Minecraft is running** is disabled on the **Startup** tab. When Minecraft closes, the button changes to **Start Minecraft** so you can launch it again from the same window.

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

The gameplay/Zoom stutter fix uses precise animation timing, removes synchronous input diagnostics and repeated hook scans, and limits indicator redraws. Low-FOV Zoom adjusts the verified sensitivity option using the configured projection-based curve while preserving cumulative mouse readings (issues #50 and #55). Isolated tests cover the projection-based sensitivity curve, transition timing, sensitivity restoration, and deferred diagnostics; smooth camera movement at FOV 1 still needs an in-game retest (issues #30, #50, and #55).

## Publish a release

Releases are built by GitHub Actions when a version tag is pushed. From a clean checkout of the changes intended for release, create and push a version tag:

```powershell
git tag -a v1.0.0 -m "v1.0.0"
git push origin v1.0.0
```

The `Create Release Tag` workflow also accepts prerelease versions such as `1.0.7-pre01`; it adds the `v` prefix and creates a draft prerelease. The workflow builds and tests the project, then creates a draft GitHub Release with generated notes and a `win-x64` ZIP containing the launcher and its required files. Review the draft and its asset on GitHub, then publish it when ready. The ZIP contains the framework-dependent WPF launcher, which requires the x64 .NET 10 Desktop Runtime.

## Continuous integration

GitHub Actions builds the project and runs the automated tests for pull requests targeting `main` and every push to `main`. It uses the same `.\build.ps1 -Test` command documented in [Build from source](#build-from-source).

## Safety and limitations

- Features affect only local controls or rendering. The toolkit leaves the server protocol, world time, saved world, player attributes, and persistent game objects untouched.
- The project has verified profiles for one exact game build. A game update may make it incompatible. The optional `AllowUnsupportedGameVersion` setting only permits an experimental launch attempt; unmatched feature profiles continue to disable their feature.
- Some features or rendering combinations still need in-game verification. The feature table distinguishes verified behavior from outstanding checks.
- Safe detach may defer restoration and detachment if another party has changed the relevant code or a callback is still running. Do not force-unload the module in that state.

## Troubleshooting

- **The launcher rejects the game:** Check that the installed package is exactly `Microsoft.MinecraftUWP_1.26.6501.0_x64__8wekyb3d8bbwe`. Other builds are unsupported unless the experimental `[Compatibility] AllowUnsupportedGameVersion=true` setting is enabled.
- **A shortcut does not work:** Return to gameplay, release the key, and check [`config/bedrock-toolkit.ini`](config/bedrock-toolkit.ini) for distinct shortcuts under `[Shortcuts]`. Shortcuts also remain disabled while screen discovery is incomplete or cannot safely identify the active screen; see `screen_profile` and `screen_client` in `zoom-status-<PID>.log`.
- **A feature behaves differently than expected:** Check its verification status in [Features](#features); some behavior has not yet been tested in-game.
- **The build fails:** Confirm that the x64 MSVC tools, Windows SDK, and .NET 10 SDK are installed, then review the build output.

## Contributing

Before starting substantial work, open an [issue](https://github.com/luboshl/bedrock-local-toolkit/issues) to discuss the proposed change. Changes to game behavior or security mechanisms must follow [`SPECIFICATION.md`](SPECIFICATION.md).

## Support and bug reports

Please use the [GitHub issue tracker](https://github.com/luboshl/bedrock-local-toolkit/issues) for questions and bug reports. Include the supported game build, steps to reproduce, expected and actual behavior, and relevant build or test output. Do not include personal data or sensitive files.

## Third-party components

The repository includes MinHook source under [`GameMod/vendor/minhook/`](GameMod/vendor/minhook/). See its included [`LICENSE.txt`](GameMod/vendor/minhook/LICENSE.txt) for the third-party license. The release ZIP includes the project and MinHook license texts in its `licenses/` folder.

## Project documentation

- [`AGENTS.md`](AGENTS.md) - repository guidelines for development.
- [`SPECIFICATION.md`](SPECIFICATION.md) - project scope, security requirements, and verification limits.
- [`FINDINGS.md`](FINDINGS.md) - technical findings and design rationale.
- [`diagnostics/`](diagnostics/) - read-only diagnostic tools for the supported game build.

## License

Original code in this repository is licensed under the [MIT License](LICENSE). This license does not cover Minecraft or grant rights to Minecraft's code, assets, or trademarks. Third-party components retain their own licenses; see [`GameMod/vendor/minhook/LICENSE.txt`](GameMod/vendor/minhook/LICENSE.txt).
