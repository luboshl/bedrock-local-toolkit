param(
    [Parameter(Mandatory)][string]$Compiler,
    [Parameter(Mandatory)][string]$Module,
    [Parameter(Mandatory)][string]$Bin
)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Path $Bin -Force | Out-Null
$options = @('/nologo', '/std:c++17', '/EHsc', '/MT', '/O2', '/W4',
    '/DWIN32_LEAN_AND_MEAN', '/DUNICODE', '/D_UNICODE', "/I$Module",
    "/Fo$Bin\VisualTests.obj", (Join-Path $PSScriptRoot 'VisualTests.cpp'))
if (Test-Path -LiteralPath (Join-Path $Module 'ClientMenuOverlay.h')) {
    $options += '/DVISUAL_BACKGROUND_MENU'
    if (Select-String -LiteralPath (Join-Path $Module 'ClientMenuDxgi.h') -Pattern 'class\s+MenuArtwork' -Quiet) {
        $options += '/DVISUAL_RETAINED_MENU'
        if (Select-String -LiteralPath (Join-Path $Module 'ClientMenuDxgi.h') -Pattern 'struct\s+PageBoxes' -Quiet) {
            $options += '/DVISUAL_PAGE_BOXES'
        }
        if (Select-String -LiteralPath (Join-Path $Module 'ClientMenuDxgi.h') -Pattern 'struct\s+NoticeSample' -Quiet) {
            $options += '/DVISUAL_NOTICE_SAMPLE'
        }
    }
}
if (Select-String -LiteralPath (Join-Path $Module 'ClientMenu.h') -Pattern '\bMenuMinimumFov\b' -Quiet) {
    $options += '/DVISUAL_ANGULAR_FOV'
}
if (Select-String -LiteralPath (Join-Path $Module 'ClientMenu.h') -Pattern '\bBlurEnabled\b' -Quiet) {
    $options += '/DVISUAL_ICON_MENU'
    if (Select-String -LiteralPath (Join-Path $Module 'ClientMenu.h') -Pattern 'kDefaultMenu(Duration|Open)Ms' -Quiet) {
        $options += '/DVISUAL_GRID_MOTION'
        if (Select-String -LiteralPath (Join-Path $Module 'ClientMenuPresent.h') -Pattern 'void AnchorGrid' -Quiet) {
            $options += '/DVISUAL_GRID_COMMIT'
        }
    }
    if (Select-String -LiteralPath (Join-Path $Module 'ClientMenu.h') -Pattern '\bPanelStrength\b' -Quiet) {
        $options += '/DVISUAL_LAYERED_BLUR'
    }
    if (!(Test-Path -LiteralPath (Join-Path $Module 'ClientMenuSkin.h'))) {
        $options += '/DVISUAL_ORIGINAL_AVATAR'
    } elseif (Select-String -LiteralPath (Join-Path $Module 'ClientMenuSkin.h') -Pattern '\bInstalledPack\b' -Quiet) {
        $options += '/DVISUAL_LOCAL_SKIN'
    }
}
if (Test-Path -LiteralPath (Join-Path $Module 'TabListPainter.h')) {
    $options += '/DVISUAL_TAB_LIST'
    if (Test-Path -LiteralPath (Join-Path $Module 'HudBlur.h')) {
        $options += '/DVISUAL_HUD_BLUR'
    }
}
if (Select-String -LiteralPath (Join-Path $Module 'ClientMenu.h') -Pattern '\bMenuPacks\b' -Quiet) {
    $options += '/DVISUAL_TABS'
}
if (Select-String -LiteralPath (Join-Path $Module 'ClientMenu.h') -Pattern '\bMenuAutoReq\b' -Quiet) {
    $options += '/DVISUAL_AUTO_REQ'
}
if (Select-String -LiteralPath (Join-Path $Module 'ClientMenu.h') -Pattern '\bMenuSneak\b' -Quiet) {
    $options += '/DVISUAL_SNEAK'
}
if (Select-String -LiteralPath (Join-Path $Module 'ClientMenu.h') -Pattern 'struct NoticeWidths' -Quiet) {
    $options += '/DVISUAL_MEASURED_NOTICES'
}
elseif (Select-String -LiteralPath (Join-Path $Module 'ClientMenu.h') -Pattern 'kNoticeSpan' -Quiet) {
    $options += '/DVISUAL_NOTICE_WIDTH'
}
if ((Test-Path -LiteralPath (Join-Path $Module 'ZoomMotion.h')) -and
    (Select-String -LiteralPath (Join-Path $Module 'ZoomMotion.h') -Pattern 'KeyCurve\(double t, double strength' -Quiet)) {
    $options += '/DVISUAL_EASE_STRENGTH'
    if (Select-String -LiteralPath (Join-Path $Module 'ZoomMotion.h') -Pattern 'double ReleaseDuration\(float current' -Quiet) {
        $options += '/DVISUAL_ZOOM_DEPTH'
    }
}
# Older checkouts expose the three-argument compositor without notification support.
if (Select-String -LiteralPath (Join-Path $Module 'ClientMenuDxgi.h') -Pattern 'struct\s+NoticePixels\b' -Quiet) {
    $options += '/DVISUAL_NOTICES'
}
if (Select-String -LiteralPath (Join-Path $Module 'ClientMenu.h') -Pattern '\bkDefaultMainColor\b' -Quiet) {
    $options += '/DVISUAL_MAIN_COLOR'
}
if (Select-String -LiteralPath (Join-Path $Module 'ClientMenu.h') -Pattern '\bMenuFpsX\b' -Quiet) {
    $options += '/DVISUAL_PAGE_LAYERS'
    if (Select-String -LiteralPath (Join-Path $Module 'FpsCounter.h') -Pattern 'HFONT fpsFont' -Quiet) {
        $options += '/DVISUAL_NATIVE_FPS'
    }
}
if (Select-String -LiteralPath (Join-Path $Module 'ClientMenu.h') -Pattern '\bMenuShowCurrentFov\b' -Quiet) {
    $options += '/DVISUAL_FOV', '/DVISUAL_ZOOM_SETTINGS'
}
elseif (Select-String -LiteralPath (Join-Path $Module 'ClientMenu.h') -Pattern '\bCurrentFov\b' -Quiet) {
    $options += '/DVISUAL_FOV'
}
$options += @('/link', "/OUT:$Bin\VisualTests.exe", 'user32.lib', 'gdi32.lib')
& $Compiler @options
if ($LASTEXITCODE) { throw "Visual test compilation failed ($LASTEXITCODE)." }
