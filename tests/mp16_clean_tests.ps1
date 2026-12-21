# Run on Windows after closing the game. Exercise only a synthetic tree.
$ErrorActionPreference = 'Stop'
$tempRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath())
$name = 'mp16-clean-' + [guid]::NewGuid().ToString('N')
$fixture = Join-Path $tempRoot $name
try {
    $tool = Join-Path $fixture 'tools\mp16-clean.ps1'
    $main = Join-Path $fixture 'build\user_data'
    $profile = Join-Path $fixture 'build\online-instances\mp16\base\runs\check\a\attempts\12345678901234567890123456789012\user_data'
    $bad = Join-Path $fixture 'build\online-instances\mp16\runs\check\bogus\user_data'
    $kept = '4D5307DC\profile\identity', '4D5307DC\00000001\save', 'mp16.tail', 'mp16.replay', 'settings.toml', 'test.log'
    $generated = 'title_update\4D5307DC\Default.xexp', '4D5307DC\cache\shader'
    foreach ($directory in $profile,$bad,$main) {
        foreach ($relative in 'title_update\4D5307DC','4D5307DC\cache','4D5307DC\profile','4D5307DC\00000001') {
            New-Item -ItemType Directory -Path (Join-Path $directory $relative) -Force | Out-Null
        }
        foreach ($relative in ($generated + $kept)) {
            Set-Content -LiteralPath (Join-Path $directory $relative) -Value 'test'
        }
    }
    New-Item -ItemType Directory -Path (Split-Path $tool -Parent) | Out-Null
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot '..\tools\mp16-clean.ps1') -Destination $tool
    $preview = & $tool
    if ($preview.Profiles -ne 1 -or !$preview.Bytes) {throw 'preview failed'}
    try {
        & $tool -Profile $bad
        throw 'accepted unknown seat'
    } catch {
        if ($_ -notmatch 'Unexpected MP16 profile') { throw }
    }
    Set-Content -LiteralPath "$profile\title_update\4D5307DC\Default.xexp" -Value 'TEST'
    foreach ($lockName in 'online_instance.lock', '.mp16-staging') {
        $locked = [IO.FileStream]::new((Join-Path $profile $lockName), 'CreateNew', 'Write', 'None', 1,
                                      [IO.FileOptions]::DeleteOnClose)
        try {
            $result = & $tool -Apply -Profile $profile -WarningAction SilentlyContinue
            if ($result.Skipped -ne 1 -or $result.Bytes) { throw "ignored $lockName" }
        } finally {
            $locked.Dispose()
        }
    }
    $r = & $tool -Apply -Profile $profile
    if ($r.Skipped -ne 1 -or $r.Bytes * 2 -ne $preview.Bytes -or (Test-Path "$profile\4D5307DC\cache")) {throw 'modified copy or cache check failed'}
    Set-Content -LiteralPath "$profile\title_update\4D5307DC\Default.xexp" -Value 'test'
    $r = & $tool -Apply
    if ($r.Skipped -or $r.Bytes * 2 -ne $preview.Bytes -or (& $tool).Bytes) {throw 'matching copy failed'}
    foreach ($relative in $kept) {
        if ((Get-Content -LiteralPath (Join-Path $profile $relative)) -cne 'test') {throw "lost $relative"}
    }
    if (!(Test-Path "$bad\4D5307DC\cache\shader") -or !(Test-Path "$main\4D5307DC\cache\shader")) {throw 'out of scope'}
    Write-Output 'Cleanup fixture passed'
} finally {
    $resolved = [IO.Path]::GetFullPath($fixture)
    if ($resolved -eq (Join-Path $tempRoot $name) -and (Test-Path -LiteralPath $resolved)) {
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}
