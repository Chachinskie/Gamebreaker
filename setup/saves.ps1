# The game's save, from the command line: find and check a save, or import it
# into an install (the current save is backed up first). Tests use every action.
#   saves.ps1 -Action inspect -From <folder or nbastreet2.sav> -Folder <install>
#   saves.ps1 -Action import  -From <folder or nbastreet2.sav> -Folder <install>
# -From may be a save folder copied off an Xbox (UDATA\45410027\<12 digits>),
# the 45410027 folder, a folder holding either, or another install's saves
# folder. Prints one JSON object (or, with -Events <file>, appends it there as a
# JSON line): saveinspect or saveimported, with ok, text, reason and the
# details. Exit code 0 on success, 1 when refused, 2 on an unexpected error.
param(
    [Parameter(Mandatory)][ValidateSet('inspect', 'import')][string]$Action,
    [Parameter(Mandatory)][string]$From,
    [Parameter(Mandatory)][string]$Folder,
    [string]$Events = '',
    [switch]$NoPrompt               # nothing here asks; accepted because the launcher always passes it
)
$ErrorActionPreference = 'Stop'

function Out-Ev($o) {
    $j = $o | ConvertTo-Json -Compress -Depth 5
    if ($Events) { [IO.File]::AppendAllText($Events, $j + "`n", (New-Object Text.UTF8Encoding($false))) } else { $j }
}

$ev = if ($Action -eq 'inspect') { 'saveinspect' } else { 'saveimported' }
try {
    . (Join-Path $PSScriptRoot 'saves_lib.ps1')
    $r = if ($Action -eq 'inspect') { Get-GbSaveInfo $From $Folder } else { Import-GbSave $From $Folder }
    $o = [ordered]@{ ev = $ev }
    foreach ($k in $r.Keys) { $o[$k] = $r[$k] }
    Out-Ev $o
    exit $(if ($r.ok) { 0 } else { 1 })
} catch {
    $t = if ($Action -eq 'inspect') { 'The save could not be read.' } else { 'The save could not be imported.' }
    Out-Ev ([ordered]@{ ev = $ev; ok = $false; reason = 'failed'; text = $t; detail = $_.Exception.Message })
    exit 2
}
