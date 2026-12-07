# What the launcher's "Copy logs" button hands over. Dot-sourced by host.ps1.
#
# A report gets pasted into public places, so the text leaves out where the
# player's files are: the Windows profile folder (it holds the user name) and
# the name of a synced folder (a work OneDrive's name holds the employer's).
# The log files on disk are not changed.

function ConvertTo-GbPathPattern([string]$Path) {
    # Either slash, single or doubled: CMake writes C:/Users/..., JSON C:\\Users\\...
    # CMake's object files also spell the path C_/Users/..., with _ for : and for a space.
    $parts = @($Path.TrimEnd('\', '/') -split '[\\/]+' | ForEach-Object { [regex]::Escape($_).Replace('\ ', '[ _]').Replace(':', '[:_]') })
    '(?i)' + ($parts -join '[\\/]+') + '(?![\w.\-])'
}

function Hide-GbUserPaths {
    param(
        [string]$Text,
        [string]$UserProfile = $env:USERPROFILE,
        [string[]]$SyncedFolders = @($env:OneDriveCommercial, $env:OneDriveConsumer, $env:OneDrive)
    )
    if (-not $Text) { return $Text }
    $synced = '%USERPROFILE%\SyncedFolder'
    # Longest first: one synced folder's path can begin with another's.
    foreach ($s in @($SyncedFolders | Where-Object { $_ } | Sort-Object Length -Descending)) {
        $Text = [regex]::Replace($Text, (ConvertTo-GbPathPattern $s), $synced.Replace('$', '$$'))
    }
    if ($UserProfile) { $Text = [regex]::Replace($Text, (ConvertTo-GbPathPattern $UserProfile), '%USERPROFILE%') }
    # The same folder in another spelling, such as a short name (C:\Users\JOSMIT~1).
    $Text = [regex]::Replace($Text, '(?i)\b[A-Z][:_][\\/]+Users[\\/]+[^\\/\s:*?"<>|]+', '%USERPROFILE%')
    # A synced folder that no environment variable named.
    [regex]::Replace($Text, '(?im)%USERPROFILE%[\\/]+(?:OneDrive|Dropbox|Box|Google[ _]Drive|iCloudDrive)(?:[ _]-[ _][^\\/\r\n"]*|[ _]\([^\\/\r\n"]*\))?(?=[\\/"'']|\s*$)', $synced)
}

# ---- the last run of the game, and whether it ended in a crash ----
# port\src\gb_crash.c writes logs\crash <date> <time>.txt and up to two lines into
# game.log: "[CRASH] <what> (exit code 0x...); report: <file>". The second line has
# the function's name, so the last one is used.

# When the last run started: the first line of its log says it. $null without a log.
function Get-GbRunStart([string]$Folder) {
    $g = Join-Path $Folder 'logs\game.log'
    if (-not (Test-Path -LiteralPath $g)) { return $null }
    $l = [string](Get-Content -LiteralPath $g -TotalCount 1)
    if ($l -notmatch 'started (\d{4}-\d\d-\d\d \d\d:\d\d:\d\d)') { return $null }
    try { [datetime]::ParseExact($Matches[1], 'yyyy-MM-dd HH:mm:ss', [Globalization.CultureInfo]::InvariantCulture) } catch { $null }
}

# How the last run crashed: what (its words and place), code (eight hex digits) and
# file (the report's name in logs\, or ''). $null when it did not. $Since: when the
# run started; a log or report from before it is not its own.
function Get-GbCrash([string]$Folder, [datetime]$Since) {
    $logs = Join-Path $Folder 'logs'
    foreach ($n in 'game.log', 'game_stderr.txt') {
        $p = Join-Path $logs $n
        if (-not (Test-Path -LiteralPath $p) -or (Get-Item -LiteralPath $p).LastWriteTime -lt $Since) { continue }
        $m = Select-String -LiteralPath $p -Pattern '\[CRASH\] (.+) \(exit code 0x([0-9A-F]{8})\)(?:; (?:report: ([\w .\-]+\.txt)|no report could be written))?\s*$' | Select-Object -Last 1
        if (-not $m) { continue }
        $g = $m.Matches[0].Groups
        $file = $g[3].Value
        if ($file -and -not (Test-Path -LiteralPath (Join-Path $logs $file))) { $file = '' }
        return @{ what = $g[1].Value; code = $g[2].Value; file = $file }
    }
    # No line in the log: a report of that run's own. Its name is the time of the crash.
    $first = 'crash ' + $Since.ToString('yyyy-MM-dd HH-mm-ss', [Globalization.CultureInfo]::InvariantCulture) + '.txt'
    $f = Get-ChildItem -LiteralPath $logs -Filter 'crash *.txt' -File -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -match '^crash \d{4}-\d\d-\d\d \d\d-\d\d-\d\d\.txt$' -and [string]::CompareOrdinal($_.Name, $first) -ge 0 } |
        Sort-Object Name | Select-Object -Last 1
    if ($f -and [string](Get-Content -LiteralPath $f.FullName -TotalCount 1) -match '^(.+) \(exit code 0x([0-9A-F]{8})\)\s*$') {
        return @{ what = $Matches[1]; code = $Matches[2]; file = $f.Name }
    }
    $null
}

# The stamp a program was linked with (its header's), as a report prints it.
function Get-GbExeStamp([string]$Exe) {
    try {
        $fs = [IO.File]::Open($Exe, 'Open', 'Read', 'ReadWrite, Delete')
        try {
            $b = New-Object byte[] 4096
            if ($fs.Read($b, 0, 4096) -lt 4096) { return '' }
            $at = [BitConverter]::ToInt32($b, 0x3C)
            if ($at -lt 0 -or $at -gt 4080) { return '' }
            '{0:X8}' -f [BitConverter]::ToUInt32($b, $at + 8)
        } finally { $fs.Dispose() }
    } catch { '' }
}

# Names for a report that has none (gamebreaker.pdb was not there): the linker's map
# lists where each function begins. Only for the program the report came from.
function Get-GbMapNames([string]$Folder, [string]$Report) {
    $map = Join-Path $Folder 'build\gamebreaker.map'
    if ($Report -notmatch '(?m)^program: stamp ([0-9A-F]{8})' -or -not (Test-Path -LiteralPath $map)) { return '' }
    if ((Get-GbExeStamp (Join-Path $Folder 'build\gamebreaker.exe')) -ne $Matches[1]) { return '' }
    $want = @([regex]::Matches($Report, '(?m)^(?:where:|\d\d) gamebreaker\.exe\+0x([0-9A-F]{1,8})\s*$') | ForEach-Object { [Convert]::ToUInt32($_.Groups[1].Value, 16) } | Select-Object -Unique)
    if (-not $want) { return '' }
    # A function's row: address, size 0, then the name. Sections and object files have a size.
    $rows = [regex]::Matches([IO.File]::ReadAllText($map), '(?m)^([0-9a-f]{8}) 00000000 +\d+ {10,}([^\s:]+)\s*$')
    if (-not $rows.Count) { return '' }
    $addr = New-Object 'uint32[]' $rows.Count; $idx = New-Object 'int[]' $rows.Count
    for ($i = 0; $i -lt $rows.Count; $i++) { $addr[$i] = [Convert]::ToUInt32($rows[$i].Groups[1].Value, 16); $idx[$i] = $i }
    [Array]::Sort($addr, $idx)
    $out = foreach ($w in $want) {
        $k = [Array]::BinarySearch($addr, [uint32]$w)
        if ($k -lt 0) { $k = (-bnot $k) - 1 }
        if ($k -ge 0) { 'gamebreaker.exe+0x{0:X} {1} +0x{2:X}' -f $w, $rows[$idx[$k]].Groups[2].Value, ($w - $addr[$k]) }
    }
    @($out) -join "`r`n"
}

# One record of Windows' Application log (event 1000) in our words. A module that is
# not Windows' own or the game's is not named, as in the game's own report.
function Format-GbWinCrash([datetime]$Time, [string[]]$Prop, [string]$Exe) {
    $win = [IO.Path]::GetFullPath($env:SystemRoot).TrimEnd('\') + '\'
    $known = $Prop[11] -ieq $Exe -or $Prop[11].StartsWith($win, [StringComparison]::OrdinalIgnoreCase)
    $mod = $(if ($known) { $Prop[3] } else { 'a module that is not part of Windows or the game' })
    'The game stopped at {0} in {1}+0x{2}, code 0x{3}' -f $Time.ToString('yyyy-MM-dd HH:mm:ss', [Globalization.CultureInfo]::InvariantCulture),
        $mod, ($Prop[7] -replace '^0+(?=.)', '').ToUpper(), $Prop[6].ToUpper()
}
# What Windows recorded about the game stopping since $Since, '' when nothing. Its
# log can be slow to read: $WaitMs at most.
function Get-GbWinCrash([string]$Exe, [datetime]$Since, [int]$WaitMs = 1500) {
    try {
        $ps = [PowerShell]::Create()
        [void]$ps.AddScript('param($since) Get-WinEvent -FilterHashtable @{ LogName = "Application"; ProviderName = "Application Error"; Id = 1000; StartTime = $since } -MaxEvents 50 -ErrorAction SilentlyContinue | ForEach-Object { [pscustomobject]@{ Time = $_.TimeCreated; Prop = [string[]]@($_.Properties | ForEach-Object { [string]$_.Value }) } }').AddArgument($Since)
        $run = $ps.BeginInvoke()
        if (-not $run.AsyncWaitHandle.WaitOne($WaitMs)) { [void]$ps.BeginStop($null, $null); return '' }
        $out = @($ps.EndInvoke($run) | Where-Object { $_ -and $_.Prop.Count -ge 12 -and $_.Prop[10] -ieq $Exe } | Select-Object -First 3 |
            ForEach-Object { Format-GbWinCrash $_.Time $_.Prop $Exe })
        $ps.Dispose()
        $out -join "`r`n"
    } catch { '' }
}

# The crash report of the last run, with the names it may lack; or what Windows
# recorded when the game could not write one. '' when the run did not crash.
function Get-GbCrashText([string]$Folder, $Since) {
    if (-not $Since) { $Since = Get-GbRunStart $Folder }
    if (-not $Since) { return '' }
    $c = Get-GbCrash $Folder $Since
    if ($c -and $c.file) {
        $text = [IO.File]::ReadAllText((Join-Path $Folder "logs\$($c.file)")).Trim()
        if ($text.Length -gt 65536) { $text = $text.Substring(0, 65536) }
        $out = "===== crash report ($($c.file))`r`n" + $text
        if ($text -notmatch '(?m)^\d\d \S+\+0x[0-9A-F]+ \S') {
            $names = Get-GbMapNames $Folder $text
            if ($names) { $out += "`r`n`r`nnames from gamebreaker.map:`r`n" + $names }
        }
        return $out
    }
    $w = Get-GbWinCrash (Join-Path $Folder 'build\gamebreaker.exe') $Since
    if ($w) { return "===== crash, as Windows recorded it`r`n" + $w }
    ''
}

# Which build it is: the program's fingerprint and the lift's.
function Get-GbBuildText([string]$Folder) {
    $out = @()
    $exe = Join-Path $Folder 'build\gamebreaker.exe'
    if (Test-Path -LiteralPath $exe) { try { $out += 'exe sha256: ' + (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash.ToLower() } catch { } }
    $lift = Join-Path $Folder 'state\lift.done'
    if (Test-Path -LiteralPath $lift) { try { $l = ([IO.File]::ReadAllText($lift)).Trim(); if ($l) { $out += 'lift: ' + $l.Substring(0, [Math]::Min(16, $l.Length)) } } catch { } }
    if ($out) { "===== build`r`n" + ($out -join "`r`n") } else { '' }
}

# The latest setup log as a report needs it. After a setup that finished ("Result"
# and no "STOPPED"), only setup's own lines (setup\setup.ps1 Say: a label padded to
# 19 characters, then the text); the tools' output stays in the file. A setup that
# stopped is handed over whole: its tools' output is what explains the stop.
function Get-GbSetupText([IO.FileInfo]$File) {
    $lines = @(Get-Content -LiteralPath $File.FullName)
    $done = @($lines | Where-Object { $_ -match '^Result {13}\S' }).Count -gt 0 -and
            @($lines | Where-Object { $_ -match '^STOPPED at ' }).Count -eq 0
    if (-not $done) { return "===== $($File.Name)`r`n" + ($lines -join "`r`n") }
    # Labels are at most 17 characters, so at least two spaces close the 19.
    $own = @($lines | Where-Object { $_.Length -gt 19 -and $_[19] -ne ' ' -and $_.Substring(0, 19) -match '^(?:[A-Za-z][\w .\-]*  | {19})$' })
    "===== $($File.Name) (setup's own lines; the tools' output is in logs\$($File.Name))`r`n" + ($own -join "`r`n")
}

# What Copy logs hands over: the last run's crash report, the latest setup log, the
# end of the game's own log, the build and the end of the launcher's log. Nothing to
# report (none of the first three): $null. $Since: when the last run started, when
# the launcher knows it.
function Get-GbLogReport([string]$Folder, [string]$LauncherLog, $Since = $null) {
    $logs = Join-Path $Folder 'logs'
    $parts = @()
    try { $c = Get-GbCrashText $Folder $Since; if ($c) { $parts += $c } } catch { }
    $l = Get-ChildItem $logs -Filter 'setup_*.txt' -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending | Select-Object -First 1
    if ($l) { $parts += Get-GbSetupText $l }
    $g = Join-Path $logs 'game.log'
    if (Test-Path $g) { $parts += "===== game.log (last 300 lines)`r`n" + ((Get-Content $g -Tail 300) -join "`r`n") }
    if (-not $parts) { return $null }
    $b = Get-GbBuildText $Folder
    if ($b) { $parts += $b }
    if (Test-Path $LauncherLog) { $parts += "===== launcher`r`n" + ((Get-Content $LauncherLog -Tail 100) -join "`r`n") }
    Hide-GbUserPaths ($parts -join "`r`n`r`n")
}
