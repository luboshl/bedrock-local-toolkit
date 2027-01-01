# Offline visual tests

Run these checks while developing or fixing Client Menu visuals. From the repository root in PowerShell 7.3 or later on Windows x64, start with

```powershell
.\visual-test.ps1
.\visual-test.ps1 -Scene Press -Frames 12 -Width 960 -Height 540
```

The script prints the path to a fresh `artifacts/visual/<timestamp>-<id>/index.html`. Each run builds its own renderer in the output directory's `bin` subfolder so concurrent runs can use different source trees. Inspect the PNGs directly or open the gallery locally to choose a scene, play or scrub a sequence, and check actual pixels. No server, desktop capture, input automation or running game is needed. The script never opens the gallery. The frame rate selector controls preview playback only.

Use the same MSVC and Windows SDK prerequisites as the [normal build](../../README.md), with Direct3D 12 WARP available. The script locates the installed Minecraft package for its fonts. If discovery fails, pass `-GameRoot` with the installation directory containing `data/fonts/Mojangles.ttf` and `data/resource_packs/vanilla/font/minecraft-ten.ttf`. Menu text uses installed Proxima Soft Bold, then Arial Rounded MT Bold, then Segoe UI Bold if both are missing. The native tests simulate face availability. The gallery uses the installed fonts and fails to initialize the renderer if none of these faces is available. Minecraft TEN supplies the large menu headings. Values use Minecraftia or Mojangles. No game files are downloaded or bundled.

## Choose a scene

`-Scene All` (default) runs every supported scene once. Use `-Frames 9` to sample each motion at nine evenly spaced positions including both endpoints. The range is 1–300. With one frame, each motion uses its midpoint except `Press`, which samples at 20% to show the press. Static scenes always produce one PNG.

| Scene | What to inspect |
| --- | --- |
| `Home`, `General`, `Main-Color`, `Zoom`, `Zoom-Bottom`, `Fps`, `Nametag` | Check equal left and vertical capital insets, rounded squares, title buttons and scrolling limits. Zoom shows disabled In animation time beside enabled Out animation time. Main-Color shows an orange accent, HEX preview and the disabled blur slider over a sharp scene. Fps shows the settings page. |
| `Tab-List` | Use `-Frames 3 -Width 2566 -Height 1440` for 8, 13 and 64 synthetic players. Check column-major order, centered heading and count, local name first in the orange test accent, face spacing and fit. Repeat at 640×360. |
| `Tab-Favorites`, `Tab-Settings`, `Tab-Custom` | Check Tab List pinned alongside the four default Favorites. Three settings frames cover the top, middle and bottom of the module page, including the live preview, independent blur strengths 0, 4 and 8, and Reset Settings. The custom list shows five rows per column, repositioned and enlarged text, 45% background opacity and all three optional elements hidden. These fixtures use the production painter with invented names and faces. They never read a game session. |
| `Player` | Check the bundled circular portrait on Home. Older source trees with skin projection use the installed vanilla skin pack here. |
| `Home-Scroll` | With three or more frames inspect the top, both clipped edges and the bottom. The fixture extends Home beyond five rows to exercise clipping. The avatar stays fixed. |
| `Auto-Req` | Three frames show the switch and requeue delay at 0, 15 and 30 seconds. This uses the real registry and edits offline settings only. |
| `Navigation`, `Navigation-Back`, `Module-Toggle`, `Binding`, `Packs` | Use three frames for module motion in both directions between Home and Favorites with a stationary panel and avatar, and synchronized title and square tint. At 640×360 use five Binding frames to check the visible key prompt, half fade and disappearance above navigation. Packs toggles the Pack Switcher square on Home. |
| `Packs-Invalid` | Check that neither Pack Switcher nor Auto RQ has a status line. Check the Auto RQ notification above navigation. |
| `Sneak` | Use three frames to see the switch off, halfway and on with an orange Main Color and a long key name. |
| `Gear`, `Favorite`, `Confirm` | Inspect the gear hover ring, the star transition with its two-color notification and the reset confirmation. |
| `Menu-Only`, `Boxes-Only`, `Background-Only` | Inspect each independent blur mask over the synthetic grid. The two local masks also compare the game-buffer path with a transparent artwork reference while background blur is off. |
| `Hover`, `Press` | Zoom tile scale on the Home page |
| `Open-Press` | Hover over Zoom during opening, then press at 48 ms and release while the panel is still scaling. Opening lasts 340 ms and closing lasts 140 ms by default. Compare frames in reverse order to check scale (85% to 100%) and opacity (0% to 100%). |
| `Scroll` | Zoom viewport clipping at evenly spaced positions. The fixture skips production scroll easing. |
| `Drag` | First FOV slider rendering and track hit testing. The fixture supplies display values directly and skips value application and release handling. |
| `Open`, `Close`, `Slide`, `Return`, `Switch` | Menu visibility, Home to Zoom and back, and the Nametag HUD switch. With `-Frames 10`, Slide and Return sample the 150 ms entrances (5% from the right and 5% from the left) every 1/60 s. Inspect the departing page at the first sample, then the incoming labels, fixed glass and final navigation state. On the synthetic grid, both directions also verify Box Blur alone against the departing page, a translated and faded mask at full and partial menu scale, and the final page. |
| `Background` | Use `-Frames 5` for foreground, passive, overlapping window, passive and foreground views of the same scrolled Zoom edit. The midpoint adds a colored rectangle covering part of the simulated game. Use `-Frames 11` to include half-transparent windows at frames 004 and 006. The fixture always composites the covering window last, even with a historical `-SourceRoot`. Comparisons show changes to painting and blending. They cannot reproduce a previous version's Windows Z-order. Check for unchanged pixels on the game side, complete coverage under an opaque window and a single blend under translucent windows. Only Minecraft's simulated scene is blurred. Check the actual popup, activation and input separately. |
| `Suspend` | Use `-Frames 5` to see a scrolled Zoom page with an unfinished sensitivity edit, three hidden frames during a native screen, then the same page and edit. The fixture supplies the visibility states. Native tests exercise screen detection and session recovery. |
| `Hud-Open`, `Hud-Close`, `Fov-Only`, `Fps-Only`, `Hud-Large` | Inverse menu fade, separate FOV and FPS panels, and maximum font size at 144 DPI. `Hud-Dpi` renders both counters at 31 DIP and 144 DPI. Check the mirrored anchors, the blurred scene inside the FPS panel, the Main Color label, white value and square, pixel-aligned panels. Uses the production counter raster and opacity with sample numbers, without a desktop popup. |
| `Fps-Position` | Preview the position sliders and move the FPS panel from bottom left to top right over the FPS settings page. |
| `Zoom-In`, `Zoom-Out`, `Zoom-Partial`, `Zoom-Deep`, `Zoom-Linear`, `Zoom-Gentle`, `Zoom-Strong`, `Zoom-Wheel` | Synthetic grid projection over 300 ms. Use 13 frames for 25 ms steps. The first two go between 70° and 25° in 200 ms on both press and release. Wheel moves one notch inward from 25° over 200 ms. Partial releases after a 40 ms hold. Deep returns from 5° in 300 ms. Linear disables Ease out on activation. Gentle and Strong exercise strengths 1 and 10 over the same timeline. These scenes exercise timing and cannot determine the game’s camera limits. |
| `Zoom-Switches` | Ease out switching off and Show current FOV switching on at the bottom of Zoom Settings. |
| `Started`, `Closing`, `Notice-Menu` | With one frame, fully visible notifications. Use nine frames for entry, expansion, collapse and exit, skipping the stationary hold. Notice-Menu checks a transparent zero-blur menu, then draws a visible Home page beneath the banner. It compares the standalone banner and overlapping Home against the original notice-on-top order during entrance and hold, including five successive game frames per pose while the worker keeps its last sharp image. It also compares retained samples across landscape, portrait and width-capped resizes against fresh renders during entrance, hold and exit. Use 640×360 to inspect the overlap with the Home avatar. At 480×800, verify that the banner stays 108 pixels high when the longest measured message and glow fit. At narrower widths, compare the height of the startup and closing banners. |

HUD and Zoom motion scenes require a renderer with Current FOV support. The menu and startup animations need the renderer with notification and transition support. The build detects it in `GameMod/ClientMenuDxgi.h`. Requesting an unavailable scene explicitly fails. For another trusted local checkout, supply `-SourceRoot` to compile against its GameMod headers and load its avatar. Renderers predating the icon menu use the original 150 ms opening timeline for both visibility and tile motion. The earlier tabbed Home fixture also retains the Auto RQ and Pack Switcher descriptions.

The default target is 1280 × 720 with blur strengths 0, 3 and 6. The individual mask fixtures use 4 for the selected effect. The General fixture also compares each mask interior to its full-frame Gaussian reference. Use `-Width` (320–7680), `-Height` (200–4320) and `-Blur` (0–8) to vary the fixture. An explicit blur overrides all three strengths. The default background is a synthetic grid. To check contrast against an existing local image, use e.g. `-Background .\artifacts\scene.png`. A PNG or JPEG is scaled to the target dimensions. Keep private screenshots and resulting images out of source control.

## Compare a change

Capture a known-good reference, make the change, then render the same scenes with matching dimensions, fonts, background, blur, frame count and environment.

```powershell
.\visual-test.ps1 -Scene Hover -Frames 9 -Output artifacts/visual/before
# Edit the renderer, then compare.
.\visual-test.ps1 -Scene Hover -Frames 9 -Baseline artifacts/visual/before -Output artifacts/visual/after -Tolerance 0
```

Each output directory must be new. Only requested frames are compared, by filename. Missing or differently sized references fail. If an older baseline lacks a new scene such as `Suspend`, use `-Scene` to compare existing scenes individually and capture a separate baseline for the new scene. A pixel differs if any RGB channel changes by more than `-Tolerance` (default 2, range 0–255). Zero requests exact RGB equality. Alpha is ignored. The script reports pixel counts, writes red-on-black `*-diff.png` masks for changed frames and fails after creating the gallery. Inspect intentional changes before accepting a new reference.

## Checks that create windows

Use Python 3 on Windows with the standard library to run the full build and its window-based fixtures on a separate inactive desktop. The helper verifies the child desktop before running tests and never switches desktops. Both commands accept `--source-root <checkout>`. Use trusted source trees only. Desktop separation does not sandbox code.

```powershell
python tests/visual/isolated.py build
# Optional for launchers that implement StartupErrorNotice, after building that checkout
python tests/visual/isolated.py error
```

- `build` runs `.\build.ps1 -Test`. This includes the native RGB comparison and mask self-test without requiring game fonts. Run `.\visual-test.ps1` separately to render and inspect the actual scenes.
- `error` loads the selected checkout's built `artifacts/launcher/Launcher.dll` into a .NET 10 WPF test host without invoking the launcher entry point. It checks the notice's placement and dimensions at four host rectangles, window styles and automatic dismissal. Inspect `error.png` alongside `run.log` in the printed `artifacts/visual/<id>` directory. The WPF bitmap excludes desktop composition behind the window.

## Scope of verification

[VisualTests.cpp](VisualTests.cpp) supplies fixed view values and exercises production layout, hit testing, motion and painting. [WarpSurface.h](WarpSurface.h) restores the background before each draw, runs the production DXGI compositor on a software Direct3D 12 device and reads back the result without presenting a window. Extend the fixtures for new states. Inspect intermediate frames and final positions, including at a small size, and rerun affected checks after fixes.

Once the build and offline results pass, reserve the final authorized Minecraft session for remaining game-dependent checks such as real input routing, actual frame pacing, composition over a live world and detach/relaunch behavior. Report those observations separately. If the user has restricted desktop or game access, leave affected live checks explicitly pending.
