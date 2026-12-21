<#
.SYNOPSIS
  Launch an isolated multiplayer test on loopback or an explicit MP16 WSS Worker.
  -Base selects an isolated retail profile without any update or DLC.
  TU6 copies the installed title update and, for FreeForAll, TagTest, KeysTest or RaceTest, the Free-For-All pack and its header.
  Never copies the main profile, saves or online identity.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidatePattern('^[a-p]$')][string]$Name,
    [ValidateRange(1024,65535)][int]$Port = 8791,
    # A shared run name selects a new set of profiles without overwriting prior saves.
    [ValidatePattern('^[a-zA-Z0-9_-]{1,40}$')][string]$Run,
    # Copy a prior isolated campaign for this same seat into a new run.
    [ValidatePattern('^[a-zA-Z0-9_-]{1,40}$')][string]$FromRun,
    [ValidateRange(30,18000)][int]$RecordTicks,
    [ValidatePattern('^[a-zA-Z0-9_-]{1,40}$')][string]$ReplayRun,
    [switch]$FastReplay,
    [ValidateRange(150,17970)][int]$ExportCheckpoint,
    [switch]$ResumeCheckpoint,
    [uri]$Worker,
    [switch]$Base,
    [switch]$RelayOnly,
    [switch]$StreamingTest,
    [switch]$StreetLevel,
    [switch]$AudioProbe,
    [switch]$RaceTest,
    [switch]$RaceTie,
    [switch]$RoadTest,
    [switch]$RoadTie,
    [switch]$RoadCombat,
    [switch]$FreeForAll,
    [switch]$KeysTest,
    [switch]$KeysSmoke,
    [switch]$KeysDamage,
    [switch]$RetaliationTest,
    [switch]$PatrolTest,
    [switch]$RapidPatrolTest,
    [switch]$AlertTest,
    [switch]$BystanderTest,
    [switch]$KeysXp,
    [switch]$TagTest,
    [switch]$GangTest,
    [switch]$EncounterTest,
    [switch]$ProvokeTest,
    [switch]$SwapTest,
    [switch]$TrafficTest,
    [switch]$BubbleTest,
    [switch]$JoinTest,
    [switch]$CheckpointJoinTest,
    [switch]$IdleJoinTest,
    [switch]$DocksJoinTest,
    [switch]$DriverJoinTest,
    [switch]$TwoDriverJoinTest,
    [switch]$RollingDriverJoinTest,
    [switch]$MultiJoinTest,
    [switch]$OccupiedJoinTest,
    [switch]$SupplyJoinTest,
    [switch]$StaggerSupplyJoin,
    [switch]$ReconnectTest,
    [switch]$BossTest,
    [switch]$BossPairTest,
    [switch]$SupplyTest,
    [switch]$LeaveTest,
    [switch]$EndRoomTest,
    [switch]$SkillTest,
    [switch]$WeaponTest,
    [switch]$OrbTest,
    [switch]$HiddenOrbTest,
    [ValidateSet(2,3,4,6)][int]$DocksSlot = 2,
    [switch]$TunnelTest,
    [switch]$DriverTest,
    [switch]$AutoRoom,
    [ValidateSet(4,6)][int]$AutoSeats = 4,
    [switch]$PrepareOnly
)
$ErrorActionPreference = 'Stop'
if ($FreeForAll -and $Base) { throw 'FreeForAll requires TU6.' }
if ($BossPairTest) {
    if ($Worker -or $AutoSeats -ne 4 -or !$EndRoomTest) {
        throw 'BossPairTest requires four loopback seats with EndRoomTest.'
    }
    $BossTest = [switch]$true
}
if ($RoadCombat) {
    if ($Base -or !$AutoRoom -or $AutoSeats -ne 4) { throw 'RoadCombat requires TU6 and -AutoRoom with four seats.' }
    $RoadTie = [switch]$true
}
if ($RoadTie) {
    if ($RoadTest -or $RaceTie) { throw 'RoadTie requires its own four-driver route.' }
    $RaceTest = [switch]$true
    $DriverTest = [switch]$true
}
if ($RaceTie) {
    if ($RoadTest -or $DriverTest) { throw 'RaceTie requires the rooftop StreetLevel route.' }
    $RaceTest = [switch]$true
}
if ($KeysXp) {
    if ($AutoSeats -ne 4 -or $KeysDamage -or $KeysSmoke) { throw 'KeysXp needs four seats and its own menu route.' }
    $KeysTest = [switch]$true
}
if ($BystanderTest) { $AlertTest = [switch]$true }
if ($RapidPatrolTest) { $PatrolTest = [switch]$true }
if ($PatrolTest) {
    if ($Base -or $AlertTest -or $GangTest) { throw 'PatrolTest needs TU6 without staged gang events.' }
    $RetaliationTest = [switch]$true
}
if ($AlertTest) { $RetaliationTest = [switch]$true }
if ($Base -and $RetaliationTest) {
    if (!$BystanderTest -or $Worker -or $DocksSlot -notin 2,3 -or $ProvokeTest -or $SwapTest -or
        $GangTest -or $DriverTest -or $TunnelTest -or $Run -or $FromRun -or $SkillTest -or $WeaponTest) {
        throw 'The retail alert route requires BystanderTest and fresh loopback profiles with seat 3 at the docks.'
    }
    $EncounterTest = [switch]$true
    $DocksSlot = 3
} elseif ($RetaliationTest) { $KeysDamage = [switch]$true }
if ($KeysDamage) {
    if ($AutoSeats -ne 4 -or $DocksSlot -notin 2,3) { throw 'KeysDamage requires four seats with slot 3 at the docks.' }
    $DocksSlot = 3
    $KeysSmoke = [switch]$true
}
if ($KeysSmoke) { $KeysTest = [switch]$true }
if ($KeysTest -and ($Base -or $Worker -or -not $AutoRoom -or -not $StreetLevel -or
    $DriverTest -or $TunnelTest -or $GangTest -or $EncounterTest -or $ProvokeTest -or $SwapTest -or
    $TrafficTest -or $BubbleTest -or $BossTest -or $SupplyTest -or $SkillTest -or $WeaponTest -or
    $OrbTest -or $HiddenOrbTest -or $Run -or $TagTest -or $RaceTest -or $RoadTest -or $JoinTest -or $MultiJoinTest -or
    $RecordTicks -or $ReplayRun -or $ReconnectTest -or $LeaveTest -or $EndRoomTest)) {
    throw 'KeysTest requires an isolated TU6 loopback AutoRoom StreetLevel session.'
}
if ($RoadTest) {
    $RaceTest = [switch]$true
    $DriverTest = [switch]$true
}
if ($StaggerSupplyJoin) { $SupplyJoinTest = [switch]$true }
if ($SupplyJoinTest) {
    if ($AutoSeats -ne 4 -or $MultiJoinTest -or $OccupiedJoinTest -or $DocksJoinTest -or $DriverJoinTest -or
        $RollingDriverJoinTest -or $ReconnectTest -or $KeysTest -or $RaceTest -or $TagTest -or $Run -or $FromRun) {
        throw 'SupplyJoinTest requires a fresh four-seat room with one late player.'
    }
    $StreetLevel = [switch]$true
    $JoinTest = [switch]$true
}
if ($OccupiedJoinTest) {
    if ($AutoSeats -ne 4) { throw 'OccupiedJoinTest requires four seats.' }
    $MultiJoinTest = [switch]$true
    $StreetLevel = [switch]$true
}
if ($RollingDriverJoinTest -or $TwoDriverJoinTest) {
    $DriverJoinTest = [switch]$true
    $CheckpointJoinTest = [switch]$true
}
if ($DriverJoinTest) {
    if ($AutoSeats -ne 4 -or $MultiJoinTest -or $ReconnectTest -or $DocksJoinTest -or
        $TagTest -or $RaceTest -or $KeysTest -or $DriverTest -or $Run -or $FromRun) {
        throw 'DriverJoinTest requires a fresh four-seat loopback room with one vacancy.'
    }
    $StreetLevel = [switch]$true
    $JoinTest = [switch]$true
}
if ($DocksJoinTest) {
    if ($Base -or $AutoSeats -ne 4 -or $ReconnectTest -or $DocksSlot -ne 2 -or $SwapTest) {
        throw 'DocksJoinTest requires four TU6 seats, a vacant fourth seat and slot two at the docks.'
    }
    if (-not $ReplayRun) { $CheckpointJoinTest = [switch]$true }
}
if ($IdleJoinTest) {
    if ($AutoSeats -ne 4 -or $ReconnectTest -or $DocksJoinTest -or
        ($DriverJoinTest -and !$TwoDriverJoinTest) -or $SupplyJoinTest -or $FromRun) {
        throw 'IdleJoinTest requires a fresh four-seat garage session with a vacant fourth seat.'
    }
    $CheckpointJoinTest = [switch]$true
}
if ($CheckpointJoinTest) {
    if ($Base -or $MultiJoinTest -or ($ReconnectTest -and $AutoSeats -ne 4) -or $KeysTest -or
        -not $StreetLevel -or -not $AutoRoom -or $ReplayRun -or $RaceTest -or $TagTest -or $Worker) {
        throw 'CheckpointJoinTest requires a TU6 StreetLevel AutoRoom without other modes. ReconnectTest requires four seats here.'
    }
    if (-not $ReconnectTest) { $JoinTest = [switch]$true }
}
if ($MultiJoinTest) {
    if ($ReconnectTest) { throw 'MultiJoinTest and ReconnectTest use different launch rosters.' }
    $JoinTest = [switch]$true
}
if ($ReconnectTest) {
    if ($JoinTest -or -not $Run -or $FromRun -or $TagTest -or $RaceTest) {
        throw 'ReconnectTest needs a dedicated -Run name and no other join or race test.'
    }
    $JoinTest = [switch]$true
}
if ($ResumeCheckpoint -and (-not $ReplayRun -or $ExportCheckpoint)) {
    throw 'ResumeCheckpoint requires ReplayRun without ExportCheckpoint.'
}
if ($ExportCheckpoint -and ($ExportCheckpoint % 30 -or
    (-not $ReplayRun -and ($Base -or $ExportCheckpoint -ge $RecordTicks)))) {
    throw 'ExportCheckpoint requires a whole second in ReplayRun or before the end of a TU6 RecordTicks run.'
}
if ($FastReplay -and -not $ReplayRun) { throw 'FastReplay requires ReplayRun.' }
if ($FromRun -and ($Worker -or $Run -or $SkillTest -or -not $AutoRoom)) {
    throw 'FromRun requires a new loopback AutoRoom without skill overrides.'
}
if ($DocksSlot -eq 6 -and -not $BubbleTest) { throw 'DocksSlot 6 requires BubbleTest.' }
if ($RaceTest -and ($TagTest -or ($StreetLevel -eq $DriverTest) -or -not $AutoRoom -or $AutoSeats -ne 4)) { throw 'RaceTest requires four-seat AutoRoom with StreetLevel or DriverTest and without TagTest.' }
if ($TagTest -and (-not $StreetLevel -or -not $AutoRoom -or $AutoSeats -ne 4)) { throw 'TagTest requires four-seat StreetLevel AutoRoom.' }
if ($AudioProbe -and (-not $StreetLevel -or -not $AutoRoom)) { throw 'AudioProbe requires StreetLevel and AutoRoom.' }
if ($DocksSlot -ne 2 -and -not $StreetLevel) { throw 'DocksSlot requires StreetLevel.' }
if ($SwapTest -and (-not $EncounterTest -or $DocksSlot -notin 3,4)) {
    throw 'SwapTest requires EncounterTest with DocksSlot 3 or 4.'
}
if ($ProvokeTest -and -not $EncounterTest) {
    throw 'ProvokeTest requires EncounterTest.'
}
if ($EncounterTest -and (-not $StreetLevel -or -not $AutoRoom -or $AutoSeats -ne 4 -or
    $JoinTest -or $SupplyTest -or $BossTest -or $TrafficTest -or $OrbTest -or $HiddenOrbTest -or
    $RaceTest -or $TagTest -or $RecordTicks -or $ReplayRun -or $LeaveTest -or $EndRoomTest)) {
    throw 'EncounterTest requires the four-seat AutoRoom street route.'
}
if ($GangTest -and (-not $StreetLevel -or -not $AutoRoom)) { throw 'GangTest requires StreetLevel and AutoRoom.' }
if ($TrafficTest -and (-not $StreetLevel -or -not $AutoRoom -or $AutoSeats -ne 4 -or $RecordTicks -or
    $ReplayRun -or $JoinTest -or $DriverTest -or $TunnelTest -or $SupplyTest -or $BossTest -or
    $OrbTest -or $HiddenOrbTest -or $GangTest -or $LeaveTest -or $EndRoomTest)) {
    throw 'TrafficTest requires the standard four-seat AutoRoom street route.'
}
if ($BubbleTest -and ($AutoSeats -ne 6 -or $JoinTest -or $RecordTicks -or $ReplayRun -or $DriverTest -or $TunnelTest -or $DocksSlot -notin @(2,6))) {
    throw 'BubbleTest requires the six-seat street smoke route without another test.'
}
if ($JoinTest -and (-not $AutoRoom -or -not $StreetLevel -or $Worker -or
        $BossTest -or $SupplyTest -or $GangTest -or $EndRoomTest -or
        (($OrbTest -or $HiddenOrbTest) -and !$ReconnectTest) -or
        $LeaveTest -or $DriverTest -or $TunnelTest -or ($RecordTicks -and -not $CheckpointJoinTest) -or $ReplayRun)) {
    throw 'JoinTest requires the loopback AutoRoom street route without another test.'
}
if ($BossTest -and (-not $StreetLevel -or -not $AutoRoom -or $SupplyTest -or $GangTest -or $OrbTest -or $HiddenOrbTest)) {
    throw 'BossTest requires the loopback AutoRoom street route without another encounter test.'
}
if ($SupplyTest -and (-not $StreetLevel -or -not $AutoRoom -or $GangTest)) {
    throw 'SupplyTest requires StreetLevel and AutoRoom without GangTest.'
}
if ($EndRoomTest -and $LeaveTest) { throw 'Choose a guest departure or host shutdown.' }
if (($LeaveTest -or $EndRoomTest) -and (-not $StreetLevel -or -not $AutoRoom -or $SupplyTest -or $GangTest)) {
    throw 'LeaveTest requires the standard loopback AutoRoom street route.'
}
if ($SkillTest -and (-not $StreetLevel -or -not $AutoRoom)) { throw 'SkillTest requires StreetLevel and AutoRoom.' }
if ($WeaponTest -and -not $SkillTest) { throw 'WeaponTest requires a fresh SkillTest sandbox.' }
if ($OrbTest -and $HiddenOrbTest) { throw 'Choose one orb route.' }
if (($OrbTest -or $HiddenOrbTest) -and (-not $StreetLevel -or -not $AutoRoom -or $SupplyTest -or $GangTest)) {
    throw 'OrbTest requires the loopback AutoRoom street route.'
}
if (($DriverTest -and ($StreetLevel -or $TunnelTest)) -or ($StreetLevel -and $TunnelTest)) {
    throw 'Choose only one scripted route.'
}
$root = Split-Path $PSScriptRoot -Parent
$build = Join-Path $root 'build'
$label = $Name.ToLowerInvariant()
if ($AutoSeats -eq 6 -and (-not $AutoRoom -or -not $StreetLevel -or $GangTest -or $BossTest -or
    $SupplyTest -or $OrbTest -or $HiddenOrbTest -or $LeaveTest -or $EndRoomTest -or $SkillTest)) {
    throw 'Six-seat AutoRoom requires the standard StreetLevel smoke route.'
}
if ($AutoRoom -and ($Worker -or 'abcdef'.Substring(0,$AutoSeats).IndexOf($label) -lt 0 -or
    -not ($StreamingTest -or $StreetLevel -or $TunnelTest -or $DriverTest))) {
    throw 'AutoRoom requires a loopback scripted route and a profile within the selected seats.'
}
$profiles = Join-Path $build 'online-instances\mp16'
if ($Base) {
    if ($TagTest -or $RaceTest) { throw 'Base does not support TU6 game modes.' }
    $profiles = Join-Path $profiles 'base'
}
if ($RecordTicks -or $ReplayRun) {
    if ($Worker -or $label -ne 'a' -or -not $StreetLevel -or -not $AutoRoom -or $FromRun -or
        $GangTest -or $BossTest -or $OrbTest -or $HiddenOrbTest -or $SupplyTest -or $LeaveTest -or
        $EndRoomTest -or $DocksSlot -ne 2 -or $SkillTest -or $Run -or
        ($RecordTicks -and $ReplayRun) -or ($RecordTicks % 30)) {
        throw 'RecordTicks or ReplayRun requires a fresh Roam-a AutoRoom StreetLevel run with default settings and whole seconds.'
    }
}
if ($ReplayRun) {
    $file = if ($ResumeCheckpoint) { 'mp16.tail' } else { 'mp16.replay' }
    $recording = Join-Path $profiles "runs\$ReplayRun\a\user_data\$file"
}
if ($FromRun) { $prior = Join-Path $profiles "runs\$FromRun\$label\user_data" }
# Each launch uses a fresh sandbox by default. The campaign save changes
# the starting vehicles even at the same supply point. Keep prior saves.
if (-not $Run) { $Run = [guid]::NewGuid().ToString('N') }
$profiles = Join-Path $profiles "runs\$Run"
$folder = Join-Path $profiles "$label\user_data"
# A reused run may contain a mixture of played and unplayed seats. Never
# resume one of those saves into an otherwise fresh lockstep world.
if (-not $ReconnectTest -and ((Test-Path -LiteralPath (Join-Path $folder '4D5307DC\profile')) -or
    (Test-Path -Path (Join-Path $folder '*\4D5307DC\00000001')))) {
    $attempt = [guid]::NewGuid().ToString('N')
    Write-Host "Preserving existing campaign for Roam-$label. Starting a fresh MP16 sandbox."
    $folder = Join-Path $profiles "$label\attempts\$attempt\user_data"
}
$game = Join-Path $root 'game\assets'
$source = Join-Path $build 'user_data\title_update\4D5307DC'
$patch = Join-Path $source 'Default.xexp'
if (-not $Base -and (Get-FileHash -Algorithm SHA256 -LiteralPath $patch).Hash -ne 'A0D4FE06D6A4A2FD96D18F5DE426F761FE1B8CCE5D5BC7F981D738C3519C819E') {
    throw 'Install the supported TU6 update in the main launcher first.'
}
$service = "ws://127.0.0.1:$Port/"
if ($Worker) {
    # Keep production and retired endpoints in sync with the client.
    $serviceHeader = Get-Content -Raw -LiteralPath (Join-Path $root 'src\online\online_service.h')
    $retiredHeader = Get-Content -Raw -LiteralPath (Join-Path $root 'src\service_endpoints.h')
    $production = [regex]::Match($serviceHeader, 'kDefaultServiceUrl\[\]\s*=\s*"wss://([^/]+)/"')
    $retired = [regex]::Matches($retiredHeader, 'host\s*==\s*"([^"]+)"')
    if (-not $production.Success -or $retired.Count -lt 2) {
        throw 'Cannot verify the client service exclusions for this MP16 Worker.'
    }
    $excludedHosts = @($production.Groups[1].Value) + @($retired | ForEach-Object { $_.Groups[1].Value })
    if ($StreamingTest -or $StreetLevel -or $TunnelTest -or $DriverTest) { throw 'The scripted streaming test requires loopback.' }
    if ($PSBoundParameters.ContainsKey('Port') -or -not $Worker.IsAbsoluteUri -or
        $Worker.Scheme -ne 'wss' -or $Worker.UserInfo -or $Worker.PathAndQuery -ne '/' -or
        $Worker.Fragment -or $Worker.HostNameType -notin 'Dns','IPv4' -or
        $Worker.Host.TrimEnd('.') -in $excludedHosts) {
        throw 'Specify a dedicated wss://host[:port]/ MP16 Worker without -Port or credentials.'
    }
    $service = $Worker.AbsoluteUri
}
New-Item -ItemType Directory -Path $folder -Force | Out-Null
$staging = [IO.FileStream]::new((Join-Path $folder '.mp16-staging'), 'CreateNew', 'Write', 'None', 1, [IO.FileOptions]::DeleteOnClose)
try {
    $settings = Join-Path $folder 'settings.toml'
    if ($ReplayRun) {
        New-Item -ItemType Directory -Path $folder -Force | Out-Null
        Copy-Item -LiteralPath $recording -Destination (Join-Path $folder 'mp16.replay')
    }
    if ($FromRun) {
        $files = @(
            '4D5307DC\profile\User\63E83FFF',
            'B13EBABEBABEBABE\4D5307DC\00000001\Crackdown.sav\Crackdown.sav',
            'B13EBABEBABEBABE\4D5307DC\Headers\00000001\Crackdown.sav.header'
        )
        # ReXGlue stores unlocks separately. A fresh campaign may have none.
        $unlocks = 'achievements\4D5307DC.toml'
        if (Test-Path -LiteralPath (Join-Path $prior $unlocks) -PathType Leaf) {
            $files += $unlocks
        }
        foreach ($file in $files) {
            $dest = Join-Path $folder $file
            New-Item -ItemType Directory -Path (Split-Path $dest -Parent) -Force | Out-Null
            Copy-Item -LiteralPath (Join-Path $prior $file) -Destination $dest
        }
    }
    if (-not (Test-Path -LiteralPath $settings)) {
        New-Item -ItemType Directory -Path $folder -Force | Out-Null
        @(
            'hid.mnk_mode = false'
            'crackdown.online_enabled = true'
            ('crackdown.online_name = "Roam-' + $label + '"')
            'crackdown.detailed_logging = true'
            'crackdown.launcher_width = 800'
            'crackdown.launcher_height = 490'
            'crackdown.window_size_units = "physical"'
            'ui.window_width = 800'
            'ui.window_height = 450'
            'ui.fullscreen = false'
        ) | Set-Content -LiteralPath $settings -Encoding utf8
    }
    if ($FreeForAll -or $TagTest -or $RaceTest -or $KeysTest) {
        $pack = '0000000000000000\4D5307DC\00000002\AA10729E62721B4EAF674486684E31CD9B94AC4F'
        $header = '0000000000000000\4D5307DC\Headers\00000002\AA10729E62721B4EAF674486684E31CD9B94AC4F.header'
        $targetHeader = Join-Path $folder $header
        if (-not (Test-Path -LiteralPath $targetHeader)) {
            New-Item -ItemType Directory -Path (Split-Path $targetHeader -Parent) -Force | Out-Null
            Copy-Item -LiteralPath (Join-Path (Join-Path $build 'user_data') $header) -Destination $targetHeader
        }
        $targetPack = Join-Path $folder $pack
        if (-not (Test-Path -LiteralPath $targetPack)) {
            New-Item -ItemType Directory -Path (Split-Path $targetPack -Parent) -Force | Out-Null
            Copy-Item -LiteralPath (Join-Path (Join-Path $build 'user_data') $pack) -Destination $targetPack -Recurse
        }
    }
    $update = Join-Path $folder 'title_update\4D5307DC'
    if ($Base) {
        if (Test-Path -LiteralPath $update) { throw "Unexpected title update in retail sandbox $folder" }
    } else {
        if (-not (Test-Path -LiteralPath $update)) {
            New-Item -ItemType Directory -Path (Split-Path $update -Parent) -Force | Out-Null
            Copy-Item -LiteralPath $source -Destination $update -Recurse
        }
        if ((Get-FileHash -LiteralPath (Join-Path $update 'Default.xexp')).Hash -ne (Get-FileHash -LiteralPath $patch).Hash) {
            throw "Mismatched TU6 install in $folder"
        }
    }
    Write-Host "Roam-$label  $service  $folder"
    if ($PrepareOnly) { return }
    if (-not $Worker) {
        $probe = [Net.Sockets.TcpClient]::new()
        try { $probe.Connect('127.0.0.1', $Port) } finally { $probe.Dispose() }
    }
    $start = [Diagnostics.ProcessStartInfo]::new((Join-Path $build 'crackdown.exe'))
    $start.WorkingDirectory = $build
    $start.UseShellExecute = $false
    $start.Environment['CRACKDOWN_LOBBY'] = $service
    $start.Environment['CRACKDOWN_MP16'] = if ($Base) { 'base' } else { '1' }
    $start.Environment['CRACKDOWN_MP16_EXPORT_CHECKPOINT'] = [string]$ExportCheckpoint
    $start.Environment['CRACKDOWN_MP16_RECORD'] = [string]$RecordTicks
    $start.Environment['CRACKDOWN_MP16_REPLAY'] = [string][int][bool]$ReplayRun
    $start.Environment['CRACKDOWN_MP16_FAST_REPLAY'] = [string][int]$FastReplay.IsPresent
    $start.Environment['CRACKDOWN_MP16_AUTO_ROOM'] = $(if ($AutoRoom) { $label } else { '' })
    $start.Environment['CRACKDOWN_MP16_AUTO_SEATS'] = [string]$AutoSeats
    $start.Environment['CRACKDOWN_MP16_STREAM_TEST'] = [string][int]($StreamingTest -or $StreetLevel -or $TunnelTest -or $DriverTest)
    $start.Environment['CRACKDOWN_MP16_TWO_DRIVERS'] = [string][int]$TwoDriverJoinTest.IsPresent
    $start.Environment['CRACKDOWN_MP16_DRIVER_ROLLING'] = [string][int]$RollingDriverJoinTest.IsPresent
    $start.Environment['CRACKDOWN_MP16_DRIVER'] = [string][int]($DriverTest -or $DriverJoinTest)
    $start.Environment['CRACKDOWN_MP16_TUNNEL'] = [string][int]$TunnelTest.IsPresent
    $start.Environment['CRACKDOWN_MP16_KEYS_TEST'] = [string][int]$KeysTest.IsPresent
    $start.Environment['CRACKDOWN_MP16_KEYS_XP'] = [string][int]$KeysXp.IsPresent
    $start.Environment['CRACKDOWN_MP16_BYSTANDER'] = [string][int]$BystanderTest.IsPresent
    $start.Environment['CRACKDOWN_MP16_ALERT'] = [string][int]$AlertTest.IsPresent
    $start.Environment['CRACKDOWN_MP16_PATROL'] = if ($RapidPatrolTest) { '2' } else { [string][int]$PatrolTest.IsPresent }
    $start.Environment['CRACKDOWN_MP16_RETALIATION'] = [string][int]$RetaliationTest.IsPresent
    $start.Environment['CRACKDOWN_MP16_KEYS_DAMAGE'] = [string][int]$KeysDamage.IsPresent
    $start.Environment['CRACKDOWN_MP16_KEYS_SMOKE'] = [string][int]$KeysSmoke.IsPresent
    $start.Environment['CRACKDOWN_MP16_RACE_TEST'] = if ($RoadCombat) { '5' } elseif ($RoadTie) { '4' } elseif ($RaceTie) { '3' } elseif ($RoadTest) { '2' } else { [string][int]$RaceTest.IsPresent }
    $start.Environment['CRACKDOWN_MP16_TAG_TEST'] = [string][int]$TagTest.IsPresent
    $start.Environment['CRACKDOWN_MP16_AUDIO_PROBE'] = [string][int]$AudioProbe.IsPresent
    $start.Environment['CRACKDOWN_MP16_STREET'] = [string][int]$StreetLevel.IsPresent
    $start.Environment['CRACKDOWN_MP16_SWAP'] = [string][int]$SwapTest.IsPresent
    $start.Environment['CRACKDOWN_MP16_PROVOKE'] = [string][int]$ProvokeTest.IsPresent
    $start.Environment['CRACKDOWN_MP16_ENCOUNTER'] = [string][int]$EncounterTest.IsPresent
    $start.Environment['CRACKDOWN_MP16_GANG_TEST'] = [string][int]$GangTest.IsPresent
    $start.Environment['CRACKDOWN_MP16_TRAFFIC_TEST'] = [string][int]$TrafficTest.IsPresent
    $start.Environment['CRACKDOWN_MP16_BUBBLE_TEST'] = [string][int]$BubbleTest.IsPresent
    $start.Environment['CRACKDOWN_MP16_DOCKS_JOIN'] = [string][int]$DocksJoinTest.IsPresent
    $start.Environment['CRACKDOWN_MP16_IDLE_JOIN'] = [string][int]$IdleJoinTest.IsPresent
    $start.Environment['CRACKDOWN_MP16_CHECKPOINT_JOIN'] = [string][int]$CheckpointJoinTest.IsPresent
    $start.Environment['CRACKDOWN_MP16_STAGGER_SUPPLY'] = [string][int]$StaggerSupplyJoin.IsPresent
    $start.Environment['CRACKDOWN_MP16_SUPPLY_JOIN'] = [string][int]$SupplyJoinTest.IsPresent
    $start.Environment['CRACKDOWN_MP16_OCCUPIED_JOIN'] = [string][int]$OccupiedJoinTest.IsPresent
    $start.Environment['CRACKDOWN_MP16_JOIN_TEST'] = if ($ReconnectTest) { '2' } elseif ($MultiJoinTest) { '3' } else { [string][int]$JoinTest.IsPresent }
    $start.Environment['CRACKDOWN_MP16_BOSS_PAIR'] = [string][int]$BossPairTest.IsPresent
    $start.Environment['CRACKDOWN_MP16_BOSS_TEST'] = [string][int]$BossTest.IsPresent
    $start.Environment['CRACKDOWN_MP16_SUPPLY_TEST'] = [string][int]$SupplyTest.IsPresent
    $start.Environment['CRACKDOWN_MP16_LEAVE_TEST'] = [string][int]$LeaveTest.IsPresent
    $start.Environment['CRACKDOWN_MP16_END_ROOM_TEST'] = [string][int]$EndRoomTest.IsPresent
    $start.Environment['CRACKDOWN_MP16_SKILL_TEST'] = [string][int]$SkillTest.IsPresent
    $start.Environment['CRACKDOWN_MP16_WEAPON_TEST'] = [string][int]$WeaponTest.IsPresent
    $start.Environment['CRACKDOWN_MP16_ORB_TEST'] = [string][int]$OrbTest.IsPresent
    if ($HiddenOrbTest) { $start.Environment['CRACKDOWN_MP16_ORB_TEST'] = '2' }
    $start.Environment['CRACKDOWN_MP16_DOCKS_SLOT'] = [string]$DocksSlot
    $start.Environment['CRACKDOWN_MP16_RELAY_ONLY'] = [string][int]$RelayOnly.IsPresent
    $start.Environment['CRACKDOWN_ONLINE_INSTANCE'] = "mp16-$label"
    foreach ($arg in @("--game_data_root=$game", "--user_data_root=$folder", '--crackdown_skip_launcher=true', '--crackdown_skip_intro=true')) {
        $start.ArgumentList.Add($arg)
    }
    $gameProcess = [Diagnostics.Process]::Start($start)
} finally {
    $staging.Dispose()
}
# The launcher returns the game PID immediately. An independent process
# waits for the batch to close and cleans only this launch's sandbox.
try {
    $watch = [Diagnostics.ProcessStartInfo]::new((Join-Path $PSHOME 'pwsh.exe'))
    $watch.UseShellExecute = $false
    $watch.CreateNoWindow = $true
    $watch.WindowStyle = 'Hidden'
    foreach ($arg in @('-NoProfile', '-NonInteractive', '-File', (Join-Path $PSScriptRoot 'mp16-clean.ps1'),
                       '-Apply', '-Profile', $folder, '-AfterExit', $gameProcess.Id)) {
        $watch.ArgumentList.Add($arg)
    }
    [Diagnostics.Process]::Start($watch).Dispose()
} catch {
    Write-Warning "Automatic cleanup unavailable. Run mp16-clean.ps1 -Apply after closing the games. $_"
}
$gameProcess.Id
