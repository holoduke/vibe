# joins_sheet.ps1 <tag> <log> [<log> ...]  - contact sheets of the road joins' pictures (tools/dev/joins.sh).
# Per join three sheets, build/trshot/<tag>_sheet_<join>_<kind>.png, 1280 x 720:
#   x3   3 m from the seam looking across it: noon, low sun, night, wet
#   l3   3 m looking along it: the same four
#   far  noon: 8 m across, 8 m along, from 22 m above; low sun: 8 m across
# On each picture the two measured patches (A yellow, B cyan) and the numbers of its "[join] shot" line.
param([string]$tag)
Add-Type -AssemblyName System.Drawing
$shots = @{}; $order = New-Object System.Collections.ArrayList
foreach ($log in $args) {
    if (-not (Test-Path $log)) { continue }
    foreach ($line in [System.IO.File]::ReadLines($log)) {
        if ($line -match '\[join\] shot (\S+) (\S+) (\S+) \| A (\S+) (\S+) (\S+) sd (\S+) n (\d+) \| B (\S+) (\S+) (\S+) sd (\S+) n (\d+) \| dlum (\S+) dhue (\S+) step (\S+) line (\S+) pn (\d+) \| sun (\S+) \| qa (.*?) \| qb (.*?) \| (\S+)') {
            $j = $Matches[1]
            if (-not $shots.ContainsKey($j)) { $shots[$j] = @{}; [void]$order.Add($j) }
            $shots[$j]["$($Matches[2])_$($Matches[3])"] = @{ a = "$($Matches[4]) $($Matches[5]) $($Matches[6])"; b = "$($Matches[9]) $($Matches[10]) $($Matches[11])"; lum = $Matches[14]; hue = $Matches[15]; step = $Matches[16]; line = $Matches[17]; sun = $Matches[19]; qa = $Matches[20]; qb = $Matches[21]; file = $Matches[22] }
        }
    }
}
function Quad([string]$q, [float]$k) {
    $pts = New-Object System.Collections.ArrayList
    foreach ($p in $q.Trim().Split(' ')) { $xy = $p.Split(','); [void]$pts.Add((New-Object System.Drawing.PointF(([float]$xy[0] * $k), ([float]$xy[1] * $k)))) }
    return ,([System.Drawing.PointF[]]$pts.ToArray([System.Drawing.PointF]))
}
$font = New-Object System.Drawing.Font('Consolas', 10)
$kinds = @{ x3 = @('noon_x3', 'low_x3', 'night_x3', 'wet_x3'); l3 = @('noon_l3', 'low_l3', 'night_l3', 'wet_l3'); far = @('noon_x8', 'noon_l8', 'noon_top', 'low_x8') }
foreach ($j in $order) {
    foreach ($kind in $kinds.Keys) {
        $sheet = New-Object System.Drawing.Bitmap 1280, 720
        $g = [System.Drawing.Graphics]::FromImage($sheet)
        $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
        $g.Clear([System.Drawing.Color]::Black)
        $any = $false
        for ($i = 0; $i -lt 4; $i++) {
            $s = $shots[$j][$kinds[$kind][$i]]
            if (-not $s -or -not (Test-Path $s.file)) { continue }
            $any = $true
            $img = [System.Drawing.Image]::FromFile((Resolve-Path $s.file))
            $ox = ($i % 2) * 640; $oy = [int][Math]::Floor($i / 2) * 360
            $g.DrawImage($img, $ox, $oy, 640, 360)
            $k = 640.0 / $img.Width
            $img.Dispose()
            $g.TranslateTransform($ox, $oy)
            try { $g.DrawPolygon([System.Drawing.Pens]::Yellow, (Quad $s.qa $k)); $g.DrawPolygon([System.Drawing.Pens]::Cyan, (Quad $s.qb $k)) } catch {}
            $txt = "$j $($kinds[$kind][$i])  A $($s.a) | B $($s.b) | L $($s.lum) H $($s.hue) S $($s.step) D $($s.line) | sun $($s.sun)"
            $g.FillRectangle([System.Drawing.Brushes]::Black, 0, 0, 640, 16)
            $g.DrawString($txt, $font, [System.Drawing.Brushes]::White, 2, 0)
            $g.ResetTransform()
        }
        $g.Dispose()
        if ($any) { $sheet.Save((Join-Path (Get-Location) "build/trshot/${tag}_sheet_${j}_${kind}.png"), [System.Drawing.Imaging.ImageFormat]::Png) }
        $sheet.Dispose()
    }
}
