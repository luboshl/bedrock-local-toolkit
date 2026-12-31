#Requires -Version 7.3
[CmdletBinding()]
param(
    [ValidateSet('All', 'Home', 'Player', 'Home-Scroll', 'Sneak', 'Auto-Req', 'Tab-List', 'Tab-Settings', 'Tab-Custom', 'Tab-Favorites', 'Navigation', 'Navigation-Back', 'Packs', 'Packs-Invalid', 'Gear', 'Favorite', 'Confirm', 'Menu-Only', 'Boxes-Only', 'Background-Only', 'Module-Toggle', 'Binding', 'General', 'Main-Color', 'Zoom', 'Zoom-Bottom', 'Fps', 'Nametag',
        'Hover', 'Press', 'Scroll', 'Drag', 'Open', 'Open-Press', 'Close', 'Suspend', 'Background', 'Slide', 'Return', 'Switch',
        'Started', 'Closing', 'Notice-Menu', 'Hud-Open', 'Hud-Close', 'Fov-Only', 'Fps-Only', 'Hud-Large', 'Zoom-In', 'Zoom-Out', 'Zoom-Partial', 'Zoom-Deep', 'Zoom-Linear', 'Zoom-Gentle', 'Zoom-Strong', 'Zoom-Wheel', 'Hud-Dpi', 'Zoom-Switches', 'Fps-Position')]
    [string]$Scene = 'All',
    [ValidateRange(320, 7680)][int]$Width = 1280,
    [ValidateRange(200, 4320)][int]$Height = 720,
    [ValidateRange(0, 8)][int]$Blur = 4,
    [ValidateRange(1, 300)][int]$Frames = 1,
    [string]$Background,
    [string]$Baseline,
    [ValidateRange(0, 255)][int]$Tolerance = 2,
    [string]$Output,
    [string]$SourceRoot = $PSScriptRoot,
    [string]$GameRoot
)

$ErrorActionPreference = 'Stop'
# A comparison mismatch still produces a gallery and a nonzero exit below.
$PSNativeCommandUseErrorActionPreference = $false
$PSNativeCommandArgumentPassing = 'Standard'
$source = (Resolve-Path -LiteralPath $SourceRoot).ProviderPath
$module = Join-Path $source 'GameMod'
$avatar = (Resolve-Path -LiteralPath (Join-Path $module 'menu-avatar.bmp')).ProviderPath
if ($Background) { $Background = (Resolve-Path -LiteralPath $Background).ProviderPath }
if ($Baseline) { $Baseline = (Resolve-Path -LiteralPath $Baseline).ProviderPath }
if (-not $GameRoot -and (Get-Command Get-AppxPackage -ErrorAction SilentlyContinue)) {
    $GameRoot = (Get-AppxPackage Microsoft.MinecraftUWP | Select-Object -First 1).InstallLocation
}
$font = $title = ''
if ($GameRoot) {
    $font = Join-Path $GameRoot 'data/fonts/Mojangles.ttf'
    $title = Join-Path $GameRoot 'data/resource_packs/vanilla/font/minecraft-ten.ttf'
}
if (-not $title -or -not (Test-Path -LiteralPath $title -PathType Leaf)) {
    Write-Warning 'Minecraft Ten unavailable. The production renderer will use its fallback title font.'
    $title = ''
}
if (-not $Output) {
    $Output = Join-Path $PSScriptRoot ("artifacts/visual/{0:yyyyMMdd-HHmmss-fff}-{1:N}" -f (Get-Date), [guid]::NewGuid())
}
# Keep prior baselines and screenshots intact, including on failed comparisons.
$outDir = (New-Item -ItemType Directory -Path $Output).FullName
Write-Host "Visual output: $outDir"
# Concurrent runs may compile different renderers from different source trees.
$bin = Join-Path $outDir 'bin'
$exe = Join-Path $bin 'VisualTests.exe'
$previousInclude = $env:INCLUDE
$previousLib = $env:LIB
try {
    . (Join-Path $PSScriptRoot 'scripts/Initialize-NativeBuild.ps1')
    & (Join-Path $PSScriptRoot 'tests/visual/Build.ps1') -Compiler $cl.FullName -Module $module -Bin $bin
}
finally {
    $env:INCLUDE = $previousInclude
    $env:LIB = $previousLib
}
Write-Host "D3D12 WARP $Width x $Height, source $source"
$level = if ($PSBoundParameters.ContainsKey('Blur')) { $Blur } else { -1 }
& $exe $Width $Height $level $Frames $Tolerance $outDir "$Baseline" "$Background" $Scene.ToLowerInvariant() $avatar "$font" "$title"
$result = $LASTEXITCODE
if ($result -notin 0, 1) { throw "Visual rendering failed ($result)." }
$images = @(Get-ChildItem -LiteralPath $outDir -File | Where-Object Name -Match '^[a-z0-9-]+\.png$' |
    Sort-Object Name | Select-Object -ExpandProperty Name)
if (-not $images.Count) { throw 'No frames were rendered.' }
$template = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'tests/visual/gallery.html') -Raw
$gallery = Join-Path $outDir 'index.html'
$template.Replace('__SIZE__', "$Width × $Height").Replace('__FILES__', (ConvertTo-Json -InputObject $images -Compress)) |
    Set-Content -LiteralPath $gallery -Encoding utf8
Write-Host "Gallery: $gallery"
if ($result -eq 1) { throw "Visual differences found. Inspect the red masks in $outDir." }
