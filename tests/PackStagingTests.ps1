#Requires -Version 7.3
# Offline contract experiment. All identities and decoded pixels belong to this process.
# The optional fixture root is a disposable copy of the four development pack probes.
param([string]$FixtureRoot)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$markers = [ordered]@{
    Hud = 'textures/ui/selected_hotbar_slot.png'
    Terrain = 'textures/blocks/stone.png'
    Item = 'textures/items/apple.png'
}

function New-ProbePack([string]$Letter, [string]$Color) {
    $files = @{}
    if ($FixtureRoot) {
        $root = Join-Path $FixtureRoot "BLT182$Letter"
        $manifest = Get-Content -LiteralPath (Join-Path $root 'manifest.json') -Raw | ConvertFrom-Json -AsHashtable
        foreach ($name in $markers.Keys) {
            $files[$name] = [IO.File]::ReadAllBytes((Join-Path $root $markers[$name]))
        }
    } else {
        $manifest = @{header = @{version = @(1, 0, 0)}}
        if ($Letter -eq 'D') { $manifest.dependencies = @(@{uuid = [guid]::NewGuid()}) }
        $bitmap = [Drawing.Bitmap]::new(16, 16)
        $stream = [IO.MemoryStream]::new()
        try {
            $bitmap.SetPixel(2, 3, [Drawing.Color]::FromName($Color))
            $bitmap.Save($stream, [Drawing.Imaging.ImageFormat]::Png)
            foreach ($name in $markers.Keys) { $files[$name] = $stream.ToArray() }
        } finally {
            $bitmap.Dispose()
            $stream.Dispose()
        }
    }
    # Never reuse installation or retained pack identities.
    $id = [guid]::NewGuid()
    return @{Color = $Color; Key = "$id@$($manifest.header.version -join '.')"; Files = $files
             NeedsDependency = $manifest.Contains('dependencies')}
}

function Start-Probe($State, $Key) {
    if ($State.Pending) { throw 'Busy' }
    $matchesForKey = @($State.Inventory | Where-Object Key -EQ $Key)
    if ($matchesForKey.Count -ne 1) { throw 'Missing or ambiguous identity' }
    $State.Pending = @{Source = $matchesForKey[0]; Generation = $State.Generation
                       Cancelled = $false; Pixels = @{}}
    return $State.Pending
}

function Complete-Probe($State, $Ticket) {
    # A timeout only marks the ticket cancelled. This simulated completion drains it.
    if (![object]::ReferenceEquals($Ticket, $State.Pending)) { return 'Stale' }
    try {
        if ($Ticket.Source.NeedsDependency) { return 'Missing dependency' }
        foreach ($name in $markers.Keys) {
            if (!$Ticket.Source.Files.Contains($name)) { return "Missing $name" }
            $stream = [IO.MemoryStream]::new($Ticket.Source.Files[$name], $false)
            try {
                $image = [Drawing.Bitmap]::new($stream)
                try { $Ticket.Pixels[$name] = $image.GetPixel(2, 3).ToArgb() }
                finally { $image.Dispose() }
            } catch [System.Management.Automation.MethodInvocationException] {
                return "Invalid $name"
            } finally { $stream.Dispose() }
        }
        if ($Ticket.Cancelled -or $Ticket.Generation -ne $State.Generation) { return 'Cancelled' }
        # The model owns all three markers. Minecraft has no proven equivalent commit point.
        $State.Active = @{Stack = @($State.Required, $Ticket.Source.Key); Pixels = $Ticket.Pixels.Clone()}
        return 'Published'
    } finally { $State.Pending = $null }
}

function Assert-ActiveMarkers($State, $Pack) {
    Assert-Probe ($State.Active.Stack.Count -eq 2 -and $State.Active.Stack[0] -eq $State.Required -and
        $State.Active.Stack[1] -eq $Pack.Key) 'Order changed'
    foreach ($name in $markers.Keys) {
        $color = [Drawing.Color]::FromArgb($State.Active.Pixels[$name])
        $actual = if ($color.R -gt 200 -and $color.G -gt 200 -and $color.B -lt 50) { 'Yellow' }
                  elseif ($color.B -gt 200 -and $color.R -lt 50 -and $color.G -lt 100) { 'Blue' }
                  elseif ($color.R -gt 200 -and $color.G -lt 50 -and $color.B -lt 50) { 'Red' }
                  else { 'Unexpected' }
        Assert-Probe ($color.A -eq 255 -and $actual -eq $Pack.Color) "Unexpected $name marker for $($Pack.Color)"
    }
}

function Assert-Probe([bool]$Condition, [string]$Message) {
    if (!$Condition) { throw $Message }
}

$a = New-ProbePack A Red
$b = New-ProbePack B Blue
$c = New-ProbePack C Yellow
$d = New-ProbePack D Magenta
$state = @{Required = [guid]::NewGuid(); Active = $null; Pending = $null
           Generation = 1; Inventory = @($a, $b, $c, $d)}
$initial = Start-Probe $state $a.Key
Assert-Probe ((Complete-Probe $state $initial) -eq 'Published') 'Initial preparation failed'
Assert-ActiveMarkers $state $a
$original = $state.Active
$snapshot = ConvertTo-Json $original

foreach ($reason in 'Missing dependency', 'Missing Hud', 'Invalid Terrain', 'Invalid Item', 'Removed', 'Timeout') {
    $ticket = Start-Probe $state $(if ($reason -eq 'Missing dependency') { $d.Key } else { $b.Key })
    $files = $b.Files.Clone()
    $expected = $reason
    switch ($reason) {
        'Missing Hud' { $b.Files.Remove('Hud') }
        'Invalid Terrain' { $b.Files.Terrain = [byte[]](1, 2, 3) }
        'Invalid Item' { $b.Files.Item = [byte[]](1, 2, 3) }
        'Removed' {
            $state.Inventory = @($a, $c, $d)
            $state.Generation++
            $expected = 'Cancelled'
        }
        'Timeout' {
            $ticket.Cancelled = $true
            $expected = 'Cancelled'
            try { Start-Probe $state $c.Key; throw 'Accepted concurrent work' }
            catch { if ($_.Exception.Message -ne 'Busy') { throw } }
        }
    }
    Assert-Probe ((Complete-Probe $state $ticket) -eq $expected) "Unexpected result for $reason"
    if ($reason -eq 'Invalid Terrain') {
        Assert-Probe ($ticket.Pixels.Count -eq 1 -and $ticket.Pixels.Hud -ne $original.Pixels.Hud) 'Expected a new HUD only'
    }
    Assert-Probe ([object]::ReferenceEquals($original, $state.Active) -and
        (ConvertTo-Json $state.Active) -eq $snapshot) "Active state changed after $reason"
    $b.Files = $files
    $state.Inventory = @($a, $b, $c, $d)
}
foreach ($inventory in (,$a), @($a, $b, $b.Clone())) {
    $state.Inventory = $inventory
    try { Start-Probe $state $b.Key; throw 'Accepted missing or duplicate key' }
    catch { if ($_.Exception.Message -ne 'Missing or ambiguous identity') { throw } }
}
$state.Inventory = @($a, $b, $c, $d)
foreach ($pack in $b, $a, $c, $a) {
    $next = Start-Probe $state $pack.Key
    Assert-Probe ((Complete-Probe $state $ticket) -eq 'Stale') 'Replayed completion accepted'
    Assert-Probe ((Complete-Probe $state $next) -eq 'Published') 'Valid retry failed'
    Assert-ActiveMarkers $state $pack
}
Write-Output 'Offline preparation, failure isolation, cancellation, stale completion and A-B-A-C-A passed.'
