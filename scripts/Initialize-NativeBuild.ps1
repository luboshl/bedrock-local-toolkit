$vswhereCandidates = @(
    (Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'),
    (Join-Path $env:ProgramFiles 'Microsoft Visual Studio\Installer\vswhere.exe')
) | Where-Object { Test-Path -LiteralPath $_ }

$clCandidates = @()
if ($vswhereCandidates.Count -gt 0) {
    $vsInstallations = & $vswhereCandidates -all -products '*' -property installationPath
    foreach ($installation in $vsInstallations) {
        $clCandidates += Get-ChildItem -Path (Join-Path $installation 'VC\Tools\MSVC\*\bin\Hostx64\x64\cl.exe') -ErrorAction SilentlyContinue
    }
}

if ($clCandidates.Count -eq 0) {
    foreach ($visualStudioRoot in @(
        (Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio'),
        (Join-Path $env:ProgramFiles 'Microsoft Visual Studio')
    )) {
        $clCandidates += Get-ChildItem -Path (Join-Path $visualStudioRoot '*\*\VC\Tools\MSVC\*\bin\Hostx64\x64\cl.exe') -ErrorAction SilentlyContinue
    }
}

$cl = $clCandidates |
    Sort-Object { [version]([regex]::Match($_.FullName, '\\MSVC\\(?<version>[^\\]+)\\bin\\Hostx64\\x64\\cl\.exe$').Groups['version'].Value) } -Descending |
    Select-Object -First 1
if ($null -eq $cl) {
    throw 'x64 MSVC cl.exe is missing. Nothing was installed.'
}

$compilerBin = Split-Path $cl.FullName -Parent
$toolsetRoot = Split-Path (Split-Path (Split-Path $compilerBin -Parent) -Parent) -Parent
$windowsKitsInclude = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\Include'
$windowsKitsLib = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\Lib'
$sdkVersion = Get-ChildItem -LiteralPath $windowsKitsInclude -Directory -ErrorAction Stop |
    Where-Object { $_.Name -match '^\d+\.\d+\.\d+\.\d+$' } |
    Sort-Object { [version]$_.Name } -Descending |
    Select-Object -First 1 -ExpandProperty Name

if (-not $sdkVersion) {
    throw 'Windows 10/11 SDK is missing. Nothing was installed.'
}

$sdkInclude = Join-Path $windowsKitsInclude $sdkVersion
$sdkLib = Join-Path $windowsKitsLib $sdkVersion
$env:INCLUDE = @(
    (Join-Path $toolsetRoot 'include'),
    (Join-Path $sdkInclude 'ucrt'),
    (Join-Path $sdkInclude 'shared'),
    (Join-Path $sdkInclude 'um'),
    (Join-Path $sdkInclude 'winrt'),
    (Join-Path $sdkInclude 'cppwinrt')
) -join ';'
$env:LIB = @(
    (Join-Path $toolsetRoot 'lib\x64'),
    (Join-Path $sdkLib 'ucrt\x64'),
    (Join-Path $sdkLib 'um\x64')
) -join ';'
