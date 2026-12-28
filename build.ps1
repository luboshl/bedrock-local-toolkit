param([switch]$Test)

$ErrorActionPreference = 'Stop'

$repoRoot = $PSScriptRoot
$artifacts = Join-Path $repoRoot 'artifacts'
$launcherOutput = Join-Path $artifacts 'launcher'
$sourceFile = Join-Path $repoRoot 'GameMod\GameMod.cpp'
$projectFile = Join-Path $repoRoot 'Launcher\Launcher.csproj'
$nugetConfig = Join-Path $repoRoot 'NuGet.Config'
$pointerConfig = Join-Path $repoRoot 'config\zoom-pointer.ini'
$toolkitConfig = Join-Path $repoRoot 'config\bedrock-toolkit.ini'
$nativeDll = Join-Path $artifacts 'GameMod.dll'
$minHookRoot = Join-Path $repoRoot 'GameMod\vendor\minhook'
$minHookObjectDirectory = Join-Path $artifacts 'minhook-build'

New-Item -ItemType Directory -Force -Path $artifacts | Out-Null

. (Join-Path $repoRoot 'scripts\Initialize-NativeBuild.ps1')

$objectFile = Join-Path $artifacts 'GameMod.obj'
$minHookSources = @(
    (Join-Path $minHookRoot 'src\buffer.c'),
    (Join-Path $minHookRoot 'src\hook.c'),
    (Join-Path $minHookRoot 'src\trampoline.c'),
    (Join-Path $minHookRoot 'src\hde\hde64.c')
)
New-Item -ItemType Directory -Force -Path $minHookObjectDirectory | Out-Null
$minHookObjects = @()
foreach ($minHookSource in $minHookSources) {
    $minHookObject = Join-Path $minHookObjectDirectory (([IO.Path]::GetFileNameWithoutExtension($minHookSource)) + '.obj')
    $minHookArgs = @(
        '/nologo',
        '/c',
        '/MT',
        '/O2',
        '/W4',
        '/DWIN32_LEAN_AND_MEAN',
        "/I$(Join-Path $minHookRoot 'include')",
        "/I$(Join-Path $minHookRoot 'src')",
        "/I$(Join-Path $minHookRoot 'src\hde')",
        "/Fo$minHookObject",
        $minHookSource
    )
    & $cl.FullName @minHookArgs
    if ($LASTEXITCODE -ne 0) {
        throw "MinHook source compilation failed for '$minHookSource' with exit code $LASTEXITCODE."
    }
    $minHookObjects += $minHookObject
}

$toolkitVersion = git -C $repoRoot describe --tags --always --dirty
if ($LASTEXITCODE -ne 0 -or $toolkitVersion -notmatch '^[A-Za-z0-9.-]+$') {
    $toolkitVersion = 'development'
}
$versionHeader = Join-Path $artifacts 'ToolkitVersion.h'
Set-Content -LiteralPath $versionHeader -Encoding ascii -Value ('constexpr wchar_t kToolkitVersion[] = L"{0}";' -f $toolkitVersion)

$compilerArgs = @(
    '/nologo',
    '/LD',
    '/MT',
    '/EHsc',
    '/std:c++17',
    '/O2',
    '/W4',
    '/DWIN32_LEAN_AND_MEAN',
    '/DUNICODE',
    '/D_UNICODE',
    "/Fo$objectFile",
    "/I$artifacts"
    $sourceFile
)
$compilerArgs += $minHookObjects
$compilerArgs += @(
    '/link',
    "/OUT:$nativeDll",
    "/IMPLIB:$(Join-Path $artifacts 'GameMod.lib')",
    'user32.lib',
    'gdi32.lib'
)

Write-Host "Building x64 GameMod.dll with $($cl.FullName)"
& $cl.FullName @compilerArgs
if ($LASTEXITCODE -ne 0) {
    throw "MSVC build failed with exit code $LASTEXITCODE."
}

if ($Test) {
    & (Join-Path $repoRoot 'tests\visual\Build.ps1') -Compiler $cl.FullName -Module (Join-Path $repoRoot 'GameMod') -Bin $artifacts
    & (Join-Path $artifacts 'VisualTests.exe') --self-test
    if ($LASTEXITCODE -ne 0) { throw "Visual comparison tests failed: $LASTEXITCODE" }

    $bridgeTestObject = Join-Path $artifacts 'NametagBridgeTests.obj'
    & (Join-Path $compilerBin 'ml64.exe') /nologo /c "/Fo$bridgeTestObject" (Join-Path $repoRoot 'tests\NametagBridgeTests.asm')
    if ($LASTEXITCODE -ne 0) { throw "Nametag bridge test assembly failed: $LASTEXITCODE" }
    $brightBridgeTestObject = Join-Path $artifacts 'FullBrightBridgeTests.obj'
    & (Join-Path $compilerBin 'ml64.exe') /nologo /c "/Fo$brightBridgeTestObject" (Join-Path $repoRoot 'tests\FullBrightBridgeTests.asm')
    if ($LASTEXITCODE -ne 0) { throw "Full Bright bridge test assembly failed: $LASTEXITCODE" }
    $dayBridgeTestObject = Join-Path $artifacts 'AlwaysDayBridgeTests.obj'
    & (Join-Path $compilerBin 'ml64.exe') /nologo /c "/Fo$dayBridgeTestObject" (Join-Path $repoRoot 'tests\AlwaysDayBridgeTests.asm')
    if ($LASTEXITCODE -ne 0) { throw "Always day bridge test assembly failed: $LASTEXITCODE" }
    foreach ($testName in @('FovDiscoveryTests', 'NametagTests', 'FullBrightTests', 'AlwaysDayTests', 'ClientMenuTests', 'AutoReqTests')) {
        $testExecutable = Join-Path $artifacts "$testName.exe"
        $testArgs = @('/nologo', '/MT', '/EHsc', '/std:c++17', '/O2', '/W4',
            '/DWIN32_LEAN_AND_MEAN', '/DUNICODE', '/D_UNICODE',
            "/I$artifacts", "/Fo$(Join-Path $artifacts "$testName.obj")",
            (Join-Path $repoRoot "tests\$testName.cpp"))
        if ($testName -eq 'NametagTests') { $testArgs += $bridgeTestObject }
        if ($testName -eq 'FullBrightTests') { $testArgs += $brightBridgeTestObject }
        if ($testName -eq 'AlwaysDayTests') { $testArgs += $dayBridgeTestObject }
        if ($testName -eq 'FovDiscoveryTests') { $testArgs += $minHookObjects }
        $testArgs += @('/link', "/OUT:$testExecutable", 'user32.lib', 'gdi32.lib')
        & $cl.FullName @testArgs
        if ($LASTEXITCODE -ne 0) { throw "Native test build failed: $LASTEXITCODE" }
        $testInputs = @()
        if ($testName -in 'ClientMenuTests', 'FovDiscoveryTests' -and (Get-Command Get-AppxPackage -ErrorAction SilentlyContinue)) {
            $installedGame = Get-AppxPackage Microsoft.MinecraftUWP | Select-Object -First 1
            if ($installedGame) {
                $gameFont = Join-Path $installedGame.InstallLocation 'data/fonts/Mojangles.ttf'
                if (Test-Path -LiteralPath $gameFont) {
                    $testInputs = @((Join-Path $repoRoot 'GameMod/menu-avatar.bmp'), $gameFont)
                    $titleFont = Join-Path $installedGame.InstallLocation 'data/resource_packs/vanilla/font/minecraft-ten.ttf'
                    if (Test-Path -LiteralPath $titleFont) { $testInputs += $titleFont }
                }
            }
        }
        & $testExecutable @testInputs
        if ($LASTEXITCODE -ne 0) { throw "$testName failed: $LASTEXITCODE" }
    }
}

# Keep the offline build independent of unreadable user NuGet configuration.
$dotnetEnvironment = @{
    APPDATA = (Join-Path $artifacts 'dotnet-appdata')
    DOTNET_CLI_HOME = (Join-Path $artifacts 'dotnet-cli-home')
    DOTNET_CLI_TELEMETRY_OPTOUT = '1'
    DOTNET_SKIP_FIRST_TIME_EXPERIENCE = '1'
    DOTNET_CLI_WORKLOAD_UPDATE_NOTIFY_DISABLE = 'true'
}
$previousEnvironment = @{}
try {
    foreach ($name in $dotnetEnvironment.Keys) {
        $previousEnvironment[$name] = [Environment]::GetEnvironmentVariable($name, 'Process')
        [Environment]::SetEnvironmentVariable($name, $dotnetEnvironment[$name], 'Process')
    }
    Write-Host 'Restoring the C# project from the local repository only.'
    & dotnet restore $projectFile --configfile $nugetConfig
    if ($LASTEXITCODE -ne 0) {
        throw "Offline .NET restore failed with exit code $LASTEXITCODE. No packages were downloaded."
    }
    Write-Host 'Publishing the framework-dependent x64 launcher.'
    & dotnet publish $projectFile --configuration Release --self-contained false --no-restore --output $launcherOutput
    if ($LASTEXITCODE -ne 0) {
        throw "Launcher publish failed with exit code $LASTEXITCODE."
    }
    if ($Test) {
        $settingsTests = Join-Path $repoRoot 'tests\LauncherSettingsTests\LauncherSettingsTests.csproj'
        & dotnet restore $settingsTests --configfile $nugetConfig
        if ($LASTEXITCODE -ne 0) { throw "Launcher settings test restore failed: $LASTEXITCODE" }
        & dotnet run --project $settingsTests --configuration Release --no-restore
        if ($LASTEXITCODE -ne 0) { throw "Launcher settings tests failed: $LASTEXITCODE" }
    }
}
finally {
    foreach ($name in $previousEnvironment.Keys) {
        [Environment]::SetEnvironmentVariable($name, $previousEnvironment[$name], 'Process')
    }
}

if (Test-Path -LiteralPath $pointerConfig) {
    Copy-Item -LiteralPath $pointerConfig -Destination (Join-Path $launcherOutput 'zoom-pointer.ini') -Force
}
else {
    Write-Host 'No saved Zoom pointer chain; launcher will use automatic FOV discovery.'
}
if (-not (Test-Path -LiteralPath $toolkitConfig)) {
    throw "Toolkit configuration is missing: $toolkitConfig"
}
$launcherConfig = Join-Path $launcherOutput 'bedrock-toolkit.ini'
if (-not (Test-Path -LiteralPath $launcherConfig)) {
    Copy-Item -LiteralPath $toolkitConfig -Destination $launcherConfig
}
else {
    Write-Host "Keeping existing configuration: $launcherConfig"
}
try {
    Copy-Item -LiteralPath $nativeDll -Destination (Join-Path $launcherOutput 'GameMod.dll') -Force
}
catch {
    throw "The DLL was compiled, but Windows could not replace '$launcherOutput\GameMod.dll'. Save and close Minecraft, then rerun build.ps1. Details: $($_.Exception.Message)"
}
Copy-Item -LiteralPath (Join-Path $repoRoot "GameMod/menu-avatar.bmp") -Destination $launcherOutput -Force
Copy-Item -LiteralPath (Join-Path $repoRoot "GameMod/menu-icons.png") -Destination $launcherOutput -Force
Write-Host "Build complete: $launcherOutput"
