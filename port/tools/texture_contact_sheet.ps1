param(
    [string]$DumpDir = ".\texture_dump",
    [string]$OutputDir = ".\texture_review"
)
$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.Drawing
$dump = (Resolve-Path -LiteralPath $DumpDir).Path
$rows = @(Import-Csv (Join-Path $dump "index.txt") -Delimiter ([char]9) |
    Where-Object { $_.scene -eq '3D' -and $_.fingerprint -match '^[a-fA-F0-9]{16}$' } |
    Group-Object fingerprint | ForEach-Object { $_.Group[0] } |
    Sort-Object @{Expression={ $s=$_.size -split 'x'; [int]$s[0]*[int]$s[1] };Descending=$true},fingerprint)
if (-not $rows.Count) { throw "No 3D entries in texture index." }
New-Item -ItemType Directory -Force -Path $OutputDir | Out-Null
$columns=5; $perPage=25; $cw=240; $ch=210
for ($start=0; $start -lt $rows.Count; $start+=$perPage) {
    $count=[Math]::Min($perPage,$rows.Count-$start)
    $height=[int]([Math]::Ceiling($count/$columns)*$ch)
    $bmp=New-Object System.Drawing.Bitmap ($columns*$cw),$height
    $g=[System.Drawing.Graphics]::FromImage($bmp)
    $font=New-Object System.Drawing.Font("Consolas",11)
    $white=[System.Drawing.Brushes]::White
    try {
        $g.Clear([System.Drawing.Color]::FromArgb(28,30,34))
        $g.InterpolationMode=[System.Drawing.Drawing2D.InterpolationMode]::NearestNeighbor
        $g.PixelOffsetMode=[System.Drawing.Drawing2D.PixelOffsetMode]::Half
        for ($k=0; $k -lt $count; $k++) {
            $r=$rows[$start+$k]
            $x=($k % $columns)*$cw; $y=[Math]::Floor($k/$columns)*$ch
            $g.FillRectangle([System.Drawing.Brushes]::DimGray,[int]($x+6),[int]($y+6),228,158)
            for($cy=0;$cy -lt 9;$cy++){
                for($cx=0;$cx -lt 13;$cx++){
                    if(($cx+$cy)%2 -eq 0){
                        $g.FillRectangle([System.Drawing.Brushes]::Gray,[int]($x+6+$cx*18),[int]($y+6+$cy*18),[Math]::Min(18,228-$cx*18),[Math]::Min(18,158-$cy*18))
                    }
                }
            }
            $file=Join-Path $dump ($r.fingerprint+'.png')
            if(Test-Path -LiteralPath $file){
                $im=[System.Drawing.Image]::FromFile($file)
                try {
                    $scale=[Math]::Min(228.0/$im.Width,158.0/$im.Height)
                    $iw=[int][Math]::Max(1,[Math]::Round($im.Width*$scale))
                    $ih=[int][Math]::Max(1,[Math]::Round($im.Height*$scale))
                    $rect=New-Object System.Drawing.Rectangle ([int]($x+6+(228-$iw)/2)),([int]($y+6+(158-$ih)/2)),$iw,$ih
                    $g.DrawImage($im,$rect)
                } finally { $im.Dispose() }
            }
            $g.DrawString(("{0:D3} {1}" -f ($start+$k+1),$r.fingerprint),$font,$white,[single]($x+6),[single]($y+168))
            $g.DrawString(("{0} {1}" -f $r.size,$r.format),$font,$white,[single]($x+6),[single]($y+185))
        }
        $page=1+[int][Math]::Floor($start/$perPage)
        $file=Join-Path $OutputDir ("gameplay-{0:D2}.png" -f $page)
        $bmp.Save([System.IO.Path]::GetFullPath($file),[System.Drawing.Imaging.ImageFormat]::Png)
        Write-Host $file
    } finally { $font.Dispose(); $g.Dispose(); $bmp.Dispose() }
}
Write-Host "Created contact sheets for $($rows.Count) unique 3D textures."
