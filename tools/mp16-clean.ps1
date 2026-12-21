<#
.SYNOPSIS
  Preview disposable MP16 data. Pass -Apply to reclaim it after closing the games.
  Preserves profiles, saves, identities, replays, logs and settings. A later
  mp16-instance launch recopies the installed TU6 and mode content as needed.
#>
[CmdletBinding()]
param(
    [switch]$Apply,
    [string]$Profile,
    [ValidateRange(1,2147483647)][int]$AfterExit
)

$ErrorActionPreference = 'Stop'
$build = [IO.Path]::GetFullPath((Join-Path (Split-Path $PSScriptRoot -Parent) 'build'))
$root = Join-Path $build 'online-instances\mp16'
$source = Join-Path $build 'user_data'
$link = [IO.FileAttributes]::ReparsePoint
foreach ($path in $build, (Join-Path $build 'online-instances'), $root) {
    if ((Get-Item -LiteralPath $path -Force).Attributes -band $link) { throw "Linked directory: $path" }
}
if ($AfterExit) {
    if (!$Apply -or !$Profile) { throw 'AfterExit requires -Apply and -Profile.' }
    $game = Get-Process -Id $AfterExit -ErrorAction SilentlyContinue
    if ($game -and $game.ProcessName -eq 'crackdown') { $game.WaitForExit() }
    # A reconnect may already be using this profile again.
    while (Get-Process -Name crackdown -ErrorAction SilentlyContinue) { Start-Sleep -Seconds 2 }
}
if ($Apply -and (Get-Process -Name crackdown -ErrorAction SilentlyContinue)) {
    throw 'Close Crackdown before cleaning test profiles.'
}

function Test-PlainPath([string]$Path) {
    if (!$Path.StartsWith($build + '\', [StringComparison]::OrdinalIgnoreCase)) { return $false }
    while ($Path -ne $build) {
        if ([IO.File]::GetAttributes($Path) -band $link) { return $false }
        $Path = [IO.Path]::GetDirectoryName($Path)
    }
    return $true
}

$hashes = @{}
function Get-CopyHash([string]$Path) {
    $stream = [IO.File]::OpenRead($Path)
    $sha = [Security.Cryptography.SHA256]::Create()
    try { return [Convert]::ToBase64String($sha.ComputeHash($stream)) }
    finally { $stream.Dispose(); $sha.Dispose() }
}

function Measure-DisposableTree([IO.FileSystemInfo]$Item, [bool]$Copy) {
    if ($Item.Attributes -band $link) { return -1 }
    if ($Item -is [IO.DirectoryInfo]) {
        [long]$total = 0
        foreach ($entry in $Item.EnumerateFileSystemInfos()) {
            $size = Measure-DisposableTree $entry $Copy
            if ($size -lt 0) { return -1 }
            $total += $size
        }
        return $total
    }
    if ($Copy) {
        $original = $source + $Item.FullName.Substring($profilePath.Length)
        if (![IO.File]::Exists($original) -or !(Test-PlainPath $original) -or
            ([IO.FileInfo]$original).Length -ne $Item.Length) { return -1 }
        if (!$hashes.ContainsKey($original)) { $hashes[$original] = Get-CopyHash $original }
        if ((Get-CopyHash $Item.FullName) -cne $hashes[$original]) { return -1 }
    }
    return $Item.Length
}

$pack = 'AA10729E62721B4EAF674486684E31CD9B94AC4F'
$copies = @('title_update\4D5307DC', "0000000000000000\4D5307DC\00000002\$pack",
            "0000000000000000\4D5307DC\Headers\00000002\$pack.header")
$generated = @('4D5307DC\cache', '4D5307DC\glyphs', '4D5307DC\localization\online',
               '4D5307DC\localization\pt-BR', 'cache\shaders\shareable\4D5307DC.rtv.d3d12.xpso',
               'cache\shaders\shareable\4D5307DC.xsh')
$pending = [Collections.Generic.Stack[IO.DirectoryInfo]]::new()
$shape = '^(?:base\\)?(?:runs\\[a-z0-9_-]{1,40}\\)?[a-p]\\(?:attempts\\[a-f0-9]{32}\\)?user_data$'
if ($Profile) {
    $path = [IO.Path]::GetFullPath($Profile)
    if (!$path.StartsWith($root + '\', [StringComparison]::OrdinalIgnoreCase) -or
        $path.Substring($root.Length + 1) -notmatch $shape -or !(Test-PlainPath $path)) {
        throw "Unexpected MP16 profile: $path"
    }
    $pending.Push($path)
} else {
    $pending.Push($root)
}
[long]$bytes = 0
$profiles = $skipped = 0
while ($pending.Count) {
    $dir = $pending.Pop()
    if ($dir.Attributes -band $link) { continue }
    if ($dir.Name -ne 'user_data') {
        foreach ($child in $dir.EnumerateDirectories()) { $pending.Push($child) }
        continue
    }
    $profilePath = $dir.FullName
    $relative = $profilePath.Substring($root.Length + 1)
    if ($relative -notmatch $shape) { continue }
    $targets = foreach ($name in ($generated + $copies)) {
        $candidate = [IO.Path]::Combine($profilePath, $name)
        if ([IO.Directory]::Exists($candidate) -or [IO.File]::Exists($candidate)) { $name }
    }
    if (!$targets) { $profiles++; continue }
    $lock = $staging = $null
    try {
        if ($Apply) {
            # Exclude the interval between staging content and the guest
            # acquiring its own instance lock.
            $staging = [IO.FileStream]::new((Join-Path $profilePath '.mp16-staging'), 'CreateNew', 'Write', 'None', 1, [IO.FileOptions]::DeleteOnClose)
            if (Get-Process -Name crackdown -ErrorAction SilentlyContinue) { $skipped++; continue }
        }
        $lockPath = Join-Path $profilePath 'online_instance.lock'
        if ($Apply -and [IO.File]::Exists($lockPath)) {
            if (!(Test-PlainPath $lockPath)) { $skipped++; continue }
            $lock = [IO.File]::Open($lockPath, 'Open', 'ReadWrite', 'None')
        }
        $profiles++
        foreach ($name in $targets) {
            $target = [IO.Path]::GetFullPath((Join-Path $profilePath $name))
            if (![IO.Directory]::Exists($target) -and ![IO.File]::Exists($target)) { continue }
            if (!$target.StartsWith($root + '\') -or !(Test-PlainPath $target)) { $skipped++; continue }
            $item = Get-Item -LiteralPath $target -Force
            $size = Measure-DisposableTree $item ($name -in $copies)
            if ($size -lt 0) { $skipped++; continue }
            Write-Verbose "$size bytes  $target"
            if ($Apply) {
                if ($item -is [IO.DirectoryInfo]) { $item.Delete($true) }
                else { $item.Delete() }
            }
            $bytes += $size
        }
    } catch [IO.IOException] {
        Write-Warning "$relative - $_"
        $skipped++
    } finally {
        if ($lock) { $lock.Dispose() }
        if ($staging) { $staging.Dispose() }
    }
}
[pscustomobject]@{ Applied = $Apply.IsPresent; Profiles = $profiles; Skipped = $skipped
                   Bytes = $bytes; GiB = [Math]::Round($bytes / 1GB, 2) }
