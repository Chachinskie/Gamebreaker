# Run from any working directory. No original assets or installed mods are changed.
param([ValidateSet("Modern","Baseline")][string]$Profile="Modern", [switch]$SkipBuild, [switch]$Geometry, [switch]$Capture, [switch]$NoDLAA, [switch]$NoContact, [switch]$ValidateReplacement)
$ErrorActionPreference = "Stop"
$root = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
Set-Location $root
$out = Join-Path $root "ai_output"
New-Item -ItemType Directory -Force -Path $out | Out-Null
$report = Join-Path $out "modern_diagnostics.txt"
$buildLog = Join-Path $out "modern_build.txt"
"Gamebreaker rendering test | $(Get-Date -Format o) | $Profile" | Set-Content $report
"Revision: $(git rev-parse HEAD)" | Add-Content $report
if (-not $SkipBuild) {
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $root "port\regen.ps1") -BuildOnly 2>&1 | Tee-Object -FilePath $buildLog
    $buildExit = $LASTEXITCODE
    "Build exit: $buildExit" | Add-Content $report
    if ($buildExit -ne 0) {
        Get-Content $buildLog -Tail 100 | Add-Content $report
        Write-Host "Build failed. Upload $report"
        exit $buildExit
    }
}
$settings = @{
    GB_D3D11_FULLSCREEN="1"; GB_D3D11_RES="4.5"; GB_ASPECT="16:9";
    GB_D3D11_VSYNC="0"; GB_D3D11_ANISO="16"; GB_D3D11_MSAA="0";
    GB_VSH_GPU="1"; GB_GAME_HZ="120"; GB_SHOW_FPS="1";
    GB_DLSS_PREP="1"; GB_DLSS_NORMALIZE="1"; GB_DLSS_TRACE="0";
    GB_DLSS_LIVE_PROBE="0"; GB_DLSS_DISPLAY="1"; GB_DLSS_TEMPORAL="0";
    GB_DLAA="1"; GB_TEXTURE_DUMP="0"; GB_MODS="1";
    GB_MODS_DIR=(Join-Path $root "remaster_mods");
    GB_NORMAL_TRACE="0"; GB_MATERIALS="5"; GB_REALISM="3"; GB_GEOMETRY="0"
}
if ($Profile -eq "Baseline") { $settings.GB_MATERIALS="4"; $settings.GB_REALISM="1"; $settings.GB_GEOMETRY="0" }
if ($Geometry -and $Profile -eq "Modern") { $settings.GB_GEOMETRY="1" }
if ($NoDLAA) { $settings.GB_DLAA="0"; $settings.GB_DLSS_DISPLAY="0" }
if ($NoContact) { $settings.GB_REALISM="0" }
Write-Host "Geometry=$($settings.GB_GEOMETRY) DLAA=$($settings.GB_DLAA) Contact=$($settings.GB_REALISM)"
foreach ($key in ($settings.Keys | Sort-Object)) {
    [Environment]::SetEnvironmentVariable($key,[string]$settings[$key],"Process")
    "$key=$($settings[$key])" | Add-Content $report
}
$map=Join-Path $root "remaster_mods\materials.txt"
if (Test-Path $map) { $env:GB_MATERIAL_MAP=$map; "GB_MATERIAL_MAP=$map" | Add-Content $report }
else { Remove-Item Env:GB_MATERIAL_MAP -ErrorAction SilentlyContinue }
$exe=Join-Path $root "port\build-mingw\gamebreaker.exe"
$log=Join-Path $root "logs\game.log"
if (-not (Test-Path $exe)) { "Executable missing" | Add-Content $report; throw "Executable missing: $exe" }
$captureDir=Join-Path $out "mesh_captures"
New-Item -ItemType Directory -Force -Path $captureDir | Out-Null
$capturePath=Join-Path $captureDir ("character_"+(Get-Date -Format "yyyyMMdd_HHmmss_fff")+".gbm")
$env:GB_MESH_CAPTURE=if ($Capture -and $Profile -eq "Modern") { "1" } else { "0" }
$env:GB_MESH_CAPTURE_FILE=$capturePath
"GB_MESH_CAPTURE=$env:GB_MESH_CAPTURE" | Add-Content $report
Remove-Item Env:GB_REPLACEMENT_KEYS -ErrorAction SilentlyContinue
if ($ValidateReplacement) {
    $latest=Get-ChildItem -LiteralPath $captureDir -Filter "*.gbm" -File | Sort-Object LastWriteTime -Descending | Select-Object -First 1
    if (-not $latest) { throw "No existing GBM mesh capture found in $captureDir" }
    $keyPath=Join-Path $out "replacement_keys.txt"
    & py -3.12 (Join-Path $root "port\tools\mesh_match_keys.py") $latest.FullName $keyPath
    if ($LASTEXITCODE -ne 0) { throw "Mesh match key generation failed" }
    $env:GB_REPLACEMENT_KEYS=$keyPath
    "Replacement identity validation: $($latest.Name)" | Add-Content $report
}
$started=Get-Date
Write-Host "Play a match, note FPS, take a screenshot, then close the game."
try {
    $p=Start-Process -FilePath $exe -WorkingDirectory $root -PassThru -Wait
    "Game exit: $($p.ExitCode)" | Add-Content $report
} catch {
    "Launch error: $_" | Add-Content $report
}
if ((Test-Path $log) -and ((Get-Item $log).LastWriteTime -ge $started.AddSeconds(-2))) {
    "--- Relevant runtime log ---" | Add-Content $report
    Get-Content $log | Where-Object { $_ -match '\[(D3D11|VSH-GPU|MODERN|GEOMETRY|MESH|REPLACEMENT|MATERIALS|REALISM|DLSS-DISPLAY|MODS|CRASH)\]|error|failed|exception|fallback|fps' } | Add-Content $report
    "--- Last 40 log lines ---" | Add-Content $report
    Get-Content $log -Tail 40 | Add-Content $report
} else { "No fresh runtime log found." | Add-Content $report }
if ($env:GB_MESH_CAPTURE -eq "1") {
    if (Test-Path $capturePath) {
        try {
            & py -3.12 (Join-Path $root "port\tools\export_character_mesh.py") $capturePath 2>&1 | Tee-Object -FilePath $report -Append
            "Mesh exporter exit: $LASTEXITCODE" | Add-Content $report
        } catch { "Mesh exporter error: $_" | Add-Content $report }
    } else { "[MESH] No capture produced; play a match for longer." | Add-Content $report }
}
Write-Host "Diagnostic report: $report"
if ($ValidateReplacement) { Get-Content $report | Select-String -SimpleMatch "[REPLACEMENT]" | Select-Object -Last 45 }
Get-Content $report -Tail 35
