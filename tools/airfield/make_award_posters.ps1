# The award posters in the airfield's operations corridor: each of the twelve portraits
# (tools/airfield/award/portrait_NN.png, make_award_portraits.py) made into a poster of 683 x 1024 -
# deep navy, a gold double border, the base's name, the award's title, the portrait in a gold
# frame, the person's rank and name, the year, three gold stars. All people and names invented.
#   powershell -File tools/airfield/make_award_posters.ps1
# Writes tools/airfield/award/a00..a11.png; tools/gasstation/make_poster_atlas.ps1 packs them.
Add-Type -AssemblyName System.Drawing
$root = Split-Path (Split-Path $PSScriptRoot)
$dir = "$root/tools/airfield/award"
$awards = @(
    @("PILOT OF THE YEAR",          "CAPT. DANIEL REYES"),
    @("OUTSTANDING SERVICE",        "SGT. AMARA OKAFOR"),
    @("INSTRUCTOR OF THE YEAR",     "MAJ. PETER HOLM"),
    @("FLIGHT SAFETY AWARD",        "LT. MEI TANAKA"),
    @("ENGINEER OF THE YEAR",       "CPL. KOFI MENSAH"),
    @("AIR TRAFFIC CONTROL AWARD",  "LT. HANNA VERMEER"),
    @("LOGISTICS EXCELLENCE",       "SGT. RAJ PATEL"),
    @("TEAMWORK AWARD",             "CPL. LENA FISCHER"),
    @("LIFETIME OF SERVICE",        "COL. ARTHUR BELL"),
    @("MEDIC OF THE YEAR",          "LT. GRACE MBEKI"),
    @("LEADERSHIP AWARD",           "MAJ. OMAR HADDAD"),
    @("RESCUE MISSION HONOUR",      "LT. SOFIA LINDQVIST")
)
$W = 683; $H = 1024
$gold  = [System.Drawing.Color]::FromArgb(255, 214, 176, 92)
$goldD = [System.Drawing.Color]::FromArgb(255, 150, 112, 46)
$white = [System.Drawing.Color]::FromArgb(255, 236, 238, 244)
function Star($g, $cx, $cy, $r, $brush) {
    $pts = New-Object 'System.Drawing.PointF[]' 10
    for ($k = 0; $k -lt 10; $k++) {
        $a = -[math]::PI / 2 + $k * [math]::PI / 5; $rr = if ($k % 2 -eq 0) { $r } else { $r * 0.42 }
        $pts[$k] = New-Object System.Drawing.PointF ([single]($cx + $rr * [math]::Cos($a))), ([single]($cy + $rr * [math]::Sin($a)))
    }
    $g.FillPolygon($brush, $pts)
}
for ($i = 0; $i -lt $awards.Count; $i++) {
    $bmp = New-Object System.Drawing.Bitmap $W, $H
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = 'AntiAlias'; $g.TextRenderingHint = 'AntiAliasGridFit'; $g.InterpolationMode = 'HighQualityBicubic'
    # the ground: a navy gradient, darker at the foot
    $r = New-Object System.Drawing.Rectangle 0, 0, $W, $H
    $lg = New-Object System.Drawing.Drawing2D.LinearGradientBrush $r, ([System.Drawing.Color]::FromArgb(255, 18, 34, 72)), ([System.Drawing.Color]::FromArgb(255, 6, 12, 28)), 90.0
    $g.FillRectangle($lg, $r)
    # the gold double border
    $g.DrawRectangle((New-Object System.Drawing.Pen $gold, 6), 18, 18, $W - 36, $H - 36)
    $g.DrawRectangle((New-Object System.Drawing.Pen $goldD, 2), 32, 32, $W - 64, $H - 64)
    $sf = New-Object System.Drawing.StringFormat; $sf.Alignment = 'Center'; $sf.LineAlignment = 'Center'
    # the base, the award
    $g.DrawString("VIBE AIR BASE", (New-Object System.Drawing.Font "Segoe UI", 15, ([System.Drawing.FontStyle]::Bold)), (New-Object System.Drawing.SolidBrush $gold), (New-Object System.Drawing.RectangleF 40, 48, ($W - 80), 34), $sf)
    $title = $awards[$i][0]
    $size = if ($title.Length -gt 20) { 26 } else { 32 }
    $g.DrawString($title, (New-Object System.Drawing.Font "Segoe UI Black", $size, ([System.Drawing.FontStyle]::Bold)), (New-Object System.Drawing.SolidBrush $white), (New-Object System.Drawing.RectangleF 40, 86, ($W - 80), 96), $sf)
    # the portrait: the middle of the render, in a gold frame
    $p = [System.Drawing.Bitmap]::FromFile(("{0}/portrait_{1:d2}.png" -f $dir, $i))
    $src = New-Object System.Drawing.Rectangle 80, 20, 560, 600
    $dst = New-Object System.Drawing.Rectangle 101, 196, 481, 515
    $g.DrawImage($p, $dst, $src, [System.Drawing.GraphicsUnit]::Pixel); $p.Dispose()
    $g.DrawRectangle((New-Object System.Drawing.Pen $gold, 8), 97, 192, 489, 523)
    # the name, the year, the stars
    $g.DrawString($awards[$i][1], (New-Object System.Drawing.Font "Segoe UI", 26, ([System.Drawing.FontStyle]::Bold)), (New-Object System.Drawing.SolidBrush $white), (New-Object System.Drawing.RectangleF 40, 738, ($W - 80), 52), $sf)
    $gb = New-Object System.Drawing.SolidBrush $gold
    for ($k = -1; $k -le 1; $k++) { Star $g ($W / 2 + $k * 58) 828 22 $gb }
    $g.DrawString("2026", (New-Object System.Drawing.Font "Segoe UI Black", 40, ([System.Drawing.FontStyle]::Bold)), $gb, (New-Object System.Drawing.RectangleF 40, 862, ($W - 80), 70), $sf)
    $g.DrawString("IN RECOGNITION OF EXCEPTIONAL DEDICATION", (New-Object System.Drawing.Font "Segoe UI", 11), (New-Object System.Drawing.SolidBrush $white), (New-Object System.Drawing.RectangleF 40, 938, ($W - 80), 30), $sf)
    $g.Dispose()
    $bmp.Save(("{0}/a{1:d2}.png" -f $dir, $i), [System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
}
"award posters written"
