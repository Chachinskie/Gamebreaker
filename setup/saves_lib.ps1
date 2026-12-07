# The game's save on the player's PC: find a save somewhere else, check it,
# and import it into this install. Functions only (dot-sourced by
# setup\saves.ps1, and by the launcher host).
#
# The game keeps one save: <install>\saves\UDATA\45410027\387E8D371AC2\
# nbastreet2.sav beside SaveMeta.xbx (port\src\gb_save.c). The game finds the
# folder by that fixed name, so an import always writes there, whatever the
# source folder was called (a console's folder for the same save may have
# another 12-digit name).
#
# nbastreet2.sav is 42,040 bytes: a 20-byte signature, then six blocks, each a
# little-endian u32 size and that many bytes of data (96, 24, 2660, 6016,
# 32080, 1120). The signature is HMAC-SHA1 over everything after it. The game
# checks it at start and refuses the save ("Unable to load save game.") when it
# does not match. A save this program's game wrote is signed with a key of 16
# zero bytes. A save from an Xbox is signed with a key this project does not
# have and never asks for, so its own signature cannot be checked: such a save
# gets a few checks of its content instead, and is then signed again with the
# zero key so the game accepts it.
#
# Nothing here changes the source. The current save is always copied to
# saves\backups\<yyyy-MM-dd_HHmmss>_before-import\ first, and the new save
# folder is written beside the old one and swapped in by renaming, so a failure
# part-way leaves the old save (or its backup), never half of one.

$script:GbSaveTitleId  = '45410027'
$script:GbSaveSubdir   = '387E8D371AC2'
$script:GbSaveFile     = 'nbastreet2.sav'
$script:GbSaveMeta     = 'SaveMeta.xbx'
$script:GbSaveSize     = 42040
$script:GbSaveBlocks   = @(96, 24, 2660, 6016, 32080, 1120)
$script:GbSaveSigLen   = 20
$script:GbSaveSearchDepth = 6         # folders below the chosen one: <main folder>\app\game\saves\UDATA\45410027\<12 digits>
                                      # (the folder with Gamebreaker.exe, where a player looks first)
$script:GbSaveSearchMax   = 4000      # folders looked at, at most
# Files of a source save folder that come along besides the save itself. The
# game writes its other files (TitleMeta.xbx, TitleImage.xbx) at every start.
$script:GbSaveExtras   = @('SaveImage.xbx')
$script:GbSaveExtraMax = 262144

# What the player reads (the launcher shows these as they are).
$script:GbSaveText = @{
    notfound = 'No save for this game was found there.'
    version  = 'This save is from another version of the game.'
    damaged  = 'This save looks damaged.'
    own      = "That is this install's own save."
    nometa   = 'Save once in the game (Options, Game Data, Save), then import again.'
    running  = 'Close the game first.'
    noinstall = 'The install folder was not found.'
    failed   = 'The save could not be imported.'
    done     = 'Save imported. The old save is under Restore backup.'
    donenew  = 'Save imported.'
}

. (Join-Path $PSScriptRoot 'retry.ps1')

# Which file or folder a path really is: volume serial and file index, through
# links. Two paths with the same identity are the same file or folder.
if (-not ('GbSaves.Id' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;
namespace GbSaves {
    public static class Id {
        [StructLayout(LayoutKind.Sequential)]
        struct Info { public uint attr; public long c, a, w; public uint vol, sizeHi, sizeLo, links, idxHi, idxLo; }
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        static extern SafeFileHandle CreateFileW(string name, uint access, uint share, IntPtr sec, uint disp, uint flags, IntPtr tmpl);
        [DllImport("kernel32.dll", SetLastError = true)]
        static extern bool GetFileInformationByHandle(SafeFileHandle h, out Info info);
        // "" when the path cannot be opened. Opened for no access at all, so a
        // file another program holds is still named; links are followed.
        public static string Of(string path) {
            // FILE_SHARE_READ | WRITE | DELETE; OPEN_EXISTING; FILE_FLAG_BACKUP_SEMANTICS (folders)
            using (SafeFileHandle h = CreateFileW(path, 0, 7, IntPtr.Zero, 3, 0x02000000, IntPtr.Zero)) {
                if (h.IsInvalid) return "";
                Info i;
                if (!GetFileInformationByHandle(h, out i)) return "";
                return i.vol.ToString("X8") + ":" + i.idxHi.ToString("X8") + i.idxLo.ToString("X8");
            }
        }
    }
}
'@
}

function Get-GbSaveRoot([string]$Folder) { Join-Path $Folder 'saves' }
function Get-GbSaveDir([string]$Folder) { Join-Path (Get-GbSaveRoot $Folder) "UDATA\$script:GbSaveTitleId\$script:GbSaveSubdir" }

# The game of this install, running now (the launcher's own test: the exact program path).
function Test-GbSaveGameRunning([string]$Folder) {
    $exe = Join-Path $Folder 'build\gamebreaker.exe'
    [bool](Get-Process gamebreaker -ErrorAction SilentlyContinue | Where-Object { try { $_.Path -eq $exe } catch { $false } })
}

# The identities of this install's save folder, its backups folder and every
# folder and save file under them: a source that is any of these is refused.
function Get-GbOwnSaveIds([string]$Folder) {
    $ids = @{}
    $root = Get-GbSaveRoot $Folder
    foreach ($d in @((Get-GbSaveDir $Folder), (Join-Path $root 'backups'))) {
        if (-not [IO.Directory]::Exists($d)) { continue }
        $i = [GbSaves.Id]::Of($d); if ($i) { $ids[$i] = $d }
        foreach ($e in @(Get-ChildItem -LiteralPath $d -Recurse -Force -ErrorAction SilentlyContinue)) {
            $i = [GbSaves.Id]::Of($e.FullName); if ($i) { $ids[$i] = $e.FullName }
        }
    }
    $ids
}

# True when the file or any folder above it (each opened through links) is one of $ids.
function Test-GbSaveIsOwn([string]$Path, [hashtable]$Ids) {
    if (-not $Ids.Count) { return $false }
    $p = [IO.Path]::GetFullPath($Path)
    while ($p) {
        $i = [GbSaves.Id]::Of($p)
        if ($i -and $Ids.ContainsKey($i)) { return $true }
        $up = [IO.Path]::GetDirectoryName($p)
        if (-not $up -or $up -eq $p) { break }
        $p = $up
    }
    $false
}

# Every nbastreet2.sav at most GbSaveSearchDepth folders below $From (or $From
# itself when it is the file). Links and folders starting with "." are not
# entered. Best first: a path through a 45410027 folder, then the shallowest,
# then the newest.
function Find-GbSaveFiles([string]$From) {
    $found = New-Object System.Collections.ArrayList
    if ([IO.File]::Exists($From)) {
        if ([IO.Path]::GetFileName($From) -eq $script:GbSaveFile) { [void]$found.Add([pscustomobject]@{ path = [IO.Path]::GetFullPath($From); depth = 0 }) }
    } elseif ([IO.Directory]::Exists($From)) {
        $queue = New-Object System.Collections.Queue
        $queue.Enqueue(@([IO.Path]::GetFullPath($From), 0)); $seen = 0
        while ($queue.Count -and $seen -lt $script:GbSaveSearchMax) {
            $dir, $depth = $queue.Dequeue(); $seen++
            $f = Join-Path $dir $script:GbSaveFile
            if ([IO.File]::Exists($f)) { [void]$found.Add([pscustomobject]@{ path = $f; depth = $depth }) }
            if ($depth -ge $script:GbSaveSearchDepth) { continue }
            try { $subs = [IO.Directory]::GetDirectories($dir) } catch { continue }
            foreach ($s in $subs) {
                if ([IO.Path]::GetFileName($s).StartsWith('.')) { continue }
                try { if (([IO.File]::GetAttributes($s) -band [IO.FileAttributes]::ReparsePoint)) { continue } } catch { continue }
                $queue.Enqueue(@($s, ($depth + 1)))
            }
        }
    }
    @($found | ForEach-Object {
        $t = try { [IO.File]::GetLastWriteTimeUtc($_.path) } catch { [DateTime]::MinValue }
        $_ | Add-Member -NotePropertyName title -NotePropertyValue ([int](-not ($_.path -match "\\$script:GbSaveTitleId\\"))) -PassThru |
             Add-Member -NotePropertyName time -NotePropertyValue $t -PassThru
    } | Sort-Object title, depth, @{ Expression = 'time'; Descending = $true })
}

# The layout: size and the six block headers. Returns '' or the reason code.
function Test-GbSaveLayout([byte[]]$Bytes) {
    if ($null -eq $Bytes -or $Bytes.Length -ne $script:GbSaveSize) { return 'version' }
    $o = $script:GbSaveSigLen
    foreach ($n in $script:GbSaveBlocks) {
        if ($o + 4 -gt $Bytes.Length) { return 'version' }
        if ([BitConverter]::ToUInt32($Bytes, $o) -ne [uint32]$n) { return 'version' }
        $o += 4 + $n
    }
    if ($o -ne $Bytes.Length) { return 'version' }
    ''
}

# The signature the game expects: HMAC-SHA1, key 16 zero bytes, over bytes 20 to the end.
function Get-GbSaveSignature([byte[]]$Bytes) {
    $h = New-Object Security.Cryptography.HMACSHA1 (, (New-Object byte[] 16))
    try { $h.ComputeHash($Bytes, $script:GbSaveSigLen, $Bytes.Length - $script:GbSaveSigLen) } finally { $h.Dispose() }
}
function Test-GbSaveSigned([byte[]]$Bytes) {
    $s = Get-GbSaveSignature $Bytes
    for ($i = 0; $i -lt $script:GbSaveSigLen; $i++) { if ($Bytes[$i] -ne $s[$i]) { return $false } }
    $true
}
# A copy of $Bytes with the zero-key signature in its first 20 bytes.
function Set-GbSaveSignature([byte[]]$Bytes) {
    $b = [byte[]]$Bytes.Clone()
    $s = Get-GbSaveSignature $b
    [Array]::Copy($s, 0, $b, 0, $script:GbSaveSigLen)
    , $b
}

# Checks of the content, for a save whose own signature cannot be checked.
# The Options block (block 1, data at 0x7C, 24 bytes):
#   byte 0, bits 0-1: Difficulty. The game offers three levels (0, 1, 2); 3 is
#     never written.
#   byte 6, bits 4-7; byte 7, bits 0-3; byte 7, bits 4-7: the three volume
#     sliders the game applies when it loads a save, each a level 0 to 10.
# Returns '' or a short description of the first failure.
function Test-GbSaveContent([byte[]]$Bytes) {
    $opt = $script:GbSaveSigLen + 4 + $script:GbSaveBlocks[0] + 4    # 0x7C
    if (($Bytes[$opt] -band 3) -eq 3) { return 'difficulty' }
    $levels = @((($Bytes[$opt + 6] -shr 4) -band 0xF), ($Bytes[$opt + 7] -band 0xF), (($Bytes[$opt + 7] -shr 4) -band 0xF))
    foreach ($v in $levels) { if ($v -gt 10) { return 'volume' } }
    ''
}

# SaveMeta.xbx: a small UTF-16 text file, "Name=" first (after a byte-order mark).
function Test-GbSaveMeta([string]$Path) {
    if (-not [IO.File]::Exists($Path)) { return $false }
    $len = (New-Object IO.FileInfo $Path).Length
    if ($len -lt 10 -or $len -gt 4096 -or ($len % 2)) { return $false }
    $b = [IO.File]::ReadAllBytes($Path)
    $t = [Text.Encoding]::Unicode.GetString($b).TrimStart([char]0xFEFF)
    $t.StartsWith('Name=')
}

# One save file found: its size and layout, then its signature or its content.
# Returns reason ('' when it can be imported), detail, and kind.
function Test-GbSaveCandidate([string]$Path) {
    $t = @{ reason = ''; detail = ''; kind = '' }
    $len = (New-Object IO.FileInfo $Path).Length
    if ($len -ne $script:GbSaveSize) { $t.reason = 'version'; $t.detail = "size $len"; return $t }
    $b = [IO.File]::ReadAllBytes($Path)
    $why = Test-GbSaveLayout $b
    if ($why) { $t.reason = $why; $t.detail = 'block sizes'; return $t }
    if (Test-GbSaveSigned $b) { $t.kind = 'gamebreaker'; return $t }
    $t.kind = 'xbox'
    $why = Test-GbSaveContent $b
    if ($why) { $t.reason = 'damaged'; $t.detail = $why }
    $t
}

# Find and check a save, without changing anything. The saves found are tried
# in order and the first that passes its checks is taken: a save folder copied
# off a console may hold an empty file of the same name under TDATA. When none
# passes, the first one's reason is given.
# Returns ok, reason (code), text, path (the save file), folder, date (local,
# ISO 8601), kind ('gamebreaker': signed by a Gamebreaker game; 'xbox': to be
# signed again), meta ('install', 'source' or ''); others (how many more were
# found) and skipped (how many before it failed their checks) when not 0.
function Get-GbSaveInfo([string]$From, [string]$Folder) {
    $r = [ordered]@{ ok = $false; reason = ''; text = ''; path = ''; folder = ''; date = ''; kind = ''; meta = '' }
    $fail = { param($code, $detail) $r.reason = $code; $r.text = $script:GbSaveText[$code]; if ($detail) { $r.detail = $detail }; $r }
    if (-not $Folder -or -not [IO.Directory]::Exists($Folder)) { return (& $fail 'noinstall') }
    $own = Get-GbOwnSaveIds $Folder
    $all = @(Find-GbSaveFiles $From)
    $cands = @($all | Where-Object { -not (Test-GbSaveIsOwn $_.path $own) })
    if (-not $cands.Count) {
        if ($all.Count -or (Test-GbSaveIsOwn $From $own)) { return (& $fail 'own') }
        return (& $fail 'notfound')
    }
    $c = $null; $t = $null; $skipped = 0
    foreach ($one in $cands) {
        $try = Test-GbSaveCandidate $one.path
        if (-not $c) { $c = $one; $t = $try }                           # the first, for its reason if none passes
        if (-not $try.reason) { $c = $one; $t = $try; break }
        $skipped++
    }
    $r.path = $c.path; $r.folder = Split-Path $c.path
    $r.date = [IO.File]::GetLastWriteTime($c.path).ToString('s')
    $r.kind = $t.kind
    if ($cands.Count -gt 1) { $r.others = $cands.Count - 1 }
    if ($t.reason) { return (& $fail $t.reason $t.detail) }
    if ($skipped) { $r.skipped = $skipped }
    if (Test-GbSaveMeta (Join-Path (Get-GbSaveDir $Folder) $script:GbSaveMeta)) { $r.meta = 'install' }
    elseif (Test-GbSaveMeta (Join-Path $r.folder $script:GbSaveMeta)) { $r.meta = 'source' }
    else { return (& $fail 'nometa') }
    $r.ok = $true
    $r
}

# Delete a folder the import made or set aside. It holds files only; a link is
# removed as a link, never followed.
function Remove-GbSaveTree([string]$Dir) {
    if (-not [IO.Directory]::Exists($Dir)) { return }
    if ([IO.File]::GetAttributes($Dir) -band [IO.FileAttributes]::ReparsePoint) { [IO.Directory]::Delete($Dir, $false); return }
    foreach ($s in [IO.Directory]::GetDirectories($Dir)) { Remove-GbSaveTree $s }
    foreach ($f in [IO.Directory]::GetFiles($Dir)) { [IO.File]::SetAttributes($f, 'Normal'); [IO.File]::Delete($f) }
    [IO.Directory]::Delete($Dir, $false)
}

# Leftovers of an import cut short (the program stopped between two renames):
# a save set aside and never replaced is put back; staged folders are removed.
function Repair-GbSaveImport([string]$Folder) {
    $root = Get-GbSaveRoot $Folder
    if (-not [IO.Directory]::Exists($root)) { return }
    $dst = Get-GbSaveDir $Folder
    $old = @(Get-ChildItem -LiteralPath $root -Directory -Force -Filter '.import-old-*' -ErrorAction SilentlyContinue | Sort-Object LastWriteTimeUtc -Descending)
    if ($old.Count -and -not [IO.Directory]::Exists($dst)) {
        Invoke-GbRetry { [IO.Directory]::Move($old[0].FullName, $dst) } 'The save folder'
        $old = @($old | Select-Object -Skip 1)
    }
    foreach ($d in @($old) + @(Get-ChildItem -LiteralPath $root -Directory -Force -Filter '.import-new-*' -ErrorAction SilentlyContinue)) {
        try { Remove-GbSaveTree $d.FullName } catch { }
    }
}

# A point where a test can make the import fail; it does nothing for players.
function Step-GbSaveTest([string]$Where) {
}

# Import the save found under $From into the install at $Folder.
# Returns ok, reason, text, kind, signed ('kept' or 'new'), backup (the backup
# folder's name, or '' when there was no save), path, date, detail.
function Import-GbSave([string]$From, [string]$Folder) {
    $r = Get-GbSaveInfo $From $Folder
    if (-not $r.ok) { return $r }
    $r.ok = $false; $r.backup = ''; $r.signed = ''
    if (Test-GbSaveGameRunning $Folder) { $r.reason = 'running'; $r.text = $script:GbSaveText.running; return $r }
    $root = Get-GbSaveRoot $Folder
    $dst = Get-GbSaveDir $Folder
    $id = [guid]::NewGuid().ToString('N').Substring(0, 8)
    $new = Join-Path $root ".import-new-$id"
    $old = Join-Path $root ".import-old-$id"
    $phase = 'start'
    try {
        Repair-GbSaveImport $Folder

        # 1. The new folder, complete and checked, beside the old one.
        $phase = 'stage'
        $b = [IO.File]::ReadAllBytes($r.path)
        if ($r.kind -eq 'xbox') { $b = Set-GbSaveSignature $b; $r.signed = 'new' } else { $r.signed = 'kept' }
        if (Test-GbSaveLayout $b) { throw 'the save changed while it was read' }
        $meta = if ($r.meta -eq 'install') { [IO.File]::ReadAllBytes((Join-Path $dst $script:GbSaveMeta)) } else { [IO.File]::ReadAllBytes((Join-Path $r.folder $script:GbSaveMeta)) }
        New-Item -ItemType Directory -Force $new | Out-Null
        $sav = Join-Path $new $script:GbSaveFile
        [IO.File]::WriteAllBytes($sav, $b)
        [IO.File]::SetLastWriteTime($sav, [IO.File]::GetLastWriteTime($r.path))
        [IO.File]::WriteAllBytes((Join-Path $new $script:GbSaveMeta), $meta)
        foreach ($x in $script:GbSaveExtras) {
            $f = Join-Path $r.folder $x
            if ([IO.File]::Exists($f) -and (New-Object IO.FileInfo $f).Length -le $script:GbSaveExtraMax) { [IO.File]::Copy($f, (Join-Path $new $x), $true) }
        }
        $check = [IO.File]::ReadAllBytes($sav)
        if ((Test-GbSaveLayout $check) -or -not (Test-GbSaveSigned $check)) { throw 'the staged save does not check' }
        Step-GbSaveTest 'stage'

        # 2. The current save to backups\<date time>_before-import\.
        $phase = 'backup'
        $cur = @(if ([IO.Directory]::Exists($dst)) { Get-ChildItem -LiteralPath $dst -File -Force })
        if ($cur.Count) {
            $t = Get-Date
            do { $name = $t.ToString('yyyy-MM-dd_HHmmss') + '_before-import'; $keep = Join-Path $root "backups\$name"; $t = $t.AddSeconds(1) } while (Test-Path -LiteralPath $keep)
            New-Item -ItemType Directory -Force $keep | Out-Null
            foreach ($f in $cur) { [IO.File]::Copy($f.FullName, (Join-Path $keep $f.Name), $false) }
            foreach ($f in $cur) {
                $a = [IO.File]::ReadAllBytes($f.FullName); $c = [IO.File]::ReadAllBytes((Join-Path $keep $f.Name))
                if ($a.Length -ne $c.Length -or [Convert]::ToBase64String($a) -ne [Convert]::ToBase64String($c)) { throw "the backup of $($f.Name) does not match" }
            }
            $r.backup = $name
        }
        Step-GbSaveTest 'backup'

        # 3. Swap by renaming: the old folder aside, the new one in its place.
        $phase = 'aside'
        $title = Split-Path $dst
        if (-not [IO.Directory]::Exists($title)) { New-Item -ItemType Directory -Force $title | Out-Null }
        if ([IO.Directory]::Exists($dst)) { Invoke-GbRetry { [IO.Directory]::Move($dst, $old) } 'The save folder' }
        Step-GbSaveTest 'aside'
        $phase = 'swap'
        Invoke-GbRetry { [IO.Directory]::Move($new, $dst) } 'The save folder'

        # 4. The old folder is in the backup; remove it.
        $phase = 'done'
        try { Remove-GbSaveTree $old } catch { }
        $r.ok = $true
        $r.text = if ($r.backup) { $script:GbSaveText.done } else { $script:GbSaveText.donenew }
        $r.reason = ''
    } catch {
        $r.ok = $false; $r.reason = 'failed'; $r.text = $script:GbSaveText.failed
        $r.detail = "$phase`: " + $_.Exception.Message
        # Put things back: the old folder into place if it was set aside, the staged one away.
        try { if (-not [IO.Directory]::Exists($dst) -and [IO.Directory]::Exists($old)) { [IO.Directory]::Move($old, $dst) } } catch { $r.detail += '; the old save folder could not be put back: ' + $_.Exception.Message }
        try { Remove-GbSaveTree $new } catch { }
        # With the old save back in place, a backup made for this import is not needed.
        if ($r.backup -and [IO.Directory]::Exists($dst) -and -not [IO.Directory]::Exists($old)) {
            try { Remove-GbSaveTree (Join-Path $root "backups\$($r.backup)"); $r.backup = '' } catch { }
        }
    }
    $r
}
