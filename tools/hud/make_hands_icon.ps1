# The HUD weapon bay's icon atlas, assets/hud/weapon_icons.png: one 256 px cell per slot, white
# silhouettes on transparency (tinted when drawn, ui_gamehud.cpp). Cells 0..3 (laser, airstrike, rifle,
# light) are the original artwork; this script keeps them and draws cell 4: an open hand (empty
# hands, key 0) in the same style - a filled silhouette with its details cut out.
# Run from the repo root:  powershell -ExecutionPolicy Bypass -File tools/hud/make_hands_icon.ps1
# Idempotent: it always takes the first four cells of the current file and writes five.
param([string]$atlas = "assets/hud/weapon_icons.png")
Add-Type -AssemblyName System.Drawing
$atlas = (Resolve-Path $atlas).Path
$src = [System.Drawing.Bitmap]::FromFile($atlas)
$cell = $src.Height                                   # 256
$out = New-Object System.Drawing.Bitmap(($cell * 5), $cell, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
$g = [System.Drawing.Graphics]::FromImage($out)
$g.Clear([System.Drawing.Color]::Transparent)
$g.CompositingMode = [System.Drawing.Drawing2D.CompositingMode]::SourceCopy
$g.DrawImage($src, (New-Object System.Drawing.Rectangle(0, 0, ($cell * 4), $cell)),
             (New-Object System.Drawing.Rectangle(0, 0, ($cell * 4), $cell)), [System.Drawing.GraphicsUnit]::Pixel)
$src.Dispose()

$g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
$g.TranslateTransform(($cell * 4), 0)
$white = [System.Drawing.Color]::White
$clear = [System.Drawing.Color]::FromArgb(0, 255, 255, 255)
function Capsule($x0, $y0, $x1, $y1, $w, $col) {
    $p = New-Object System.Drawing.Pen($col, $w)
    $p.StartCap = [System.Drawing.Drawing2D.LineCap]::Round
    $p.EndCap = [System.Drawing.Drawing2D.LineCap]::Round
    $g.DrawLine($p, [single]$x0, [single]$y0, [single]$x1, [single]$y1)
    $p.Dispose()
}
function RoundRect($x, $y, $w, $h, $r) {
    $path = New-Object System.Drawing.Drawing2D.GraphicsPath
    $d = 2 * $r
    $path.AddArc($x, $y, $d, $d, 180, 90)
    $path.AddArc(($x + $w - $d), $y, $d, $d, 270, 90)
    $path.AddArc(($x + $w - $d), ($y + $h - $d), $d, $d, 0, 90)
    $path.AddArc($x, ($y + $h - $d), $d, $d, 90, 90)
    $path.CloseFigure()
    return $path
}
$brush = New-Object System.Drawing.SolidBrush($white)
# palm
$palm = RoundRect 84 108 92 92 26
$g.FillPath($brush, $palm)
# fingers: index, middle, ring, little (slightly fanned), then the thumb
Capsule 97 124 88 56 23 $white
Capsule 122 118 120 38 24 $white
Capsule 147 120 152 46 23 $white
Capsule 167 132 182 78 21 $white
Capsule 98 176 52 128 25 $white
# wrist and a cuff below it, split by a gap
$g.FillPath($brush, (RoundRect 98 192 66 26 6))
$g.FillPath($brush, (RoundRect 92 222 78 24 5))
# details cut out (transparent): finger gaps down into the palm, the crease at the thumb's root
$cut = New-Object System.Drawing.Pen($clear, 5)
$cut.StartCap = [System.Drawing.Drawing2D.LineCap]::Round
$cut.EndCap = [System.Drawing.Drawing2D.LineCap]::Round
$g.DrawLine($cut, 109, 66, 110, 118)
$g.DrawLine($cut, 135, 60, 135, 116)
$g.DrawLine($cut, 160, 76, 158, 122)
$g.DrawArc($cut, 104, 128, 70, 120, 180, 62)
$gap = New-Object System.Drawing.SolidBrush($clear)
$g.FillRectangle($gap, 90, 216, 82, 6)
$g.Dispose()
$out.Save($atlas, [System.Drawing.Imaging.ImageFormat]::Png)
$out.Dispose()
Write-Output "wrote $atlas"
