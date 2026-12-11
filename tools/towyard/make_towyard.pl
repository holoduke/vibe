#!/usr/bin/perl
# THE TOW YARD (2026-12-09; the owner: "make a tow centre: a small fenced yard with a sign by a road"). Writes the place
# package assets/places/tow_yard/: its model (tow_yard.mesh: a gravel yard, a steel-bar fence with a gate on the road
# side, a sign "TOW YARD" by the road) and its sidecar (tow_yard.col: the fence and the sign's posts as colliders, the
# yard's floor as a pad cars stand on, no grass on it, and the BAYS towed cars are parked in - read by
# vk_engine/places/tow_yard.cpp). The place's ground and outline are tow_yard.places, its manifest place.pkg (both by
# hand). Run from the project root:  perl tools/towyard/make_towyard.pl
# Coordinates are from the place's `at` (x east, y up, z south).
# WHERE IT STANDS (2026-12-10). The depot's access road comes down from the highway along the yard's north side: 54.7 m
# at the yard's west end, 53.1 m at its east end. The yard stood 3 m from it at 53.0 m: the road's bank reached 10 m
# into it (a mound of ground through the gravel in its north-west corner) and the gate's drive lay 0.8 m under the
# road. Now: the yard is 17 m from the road's middle - clear of its bank (met by the land 16.4 m out) -, level at
# 53.3 m, and its gate is at the east end, where the road is at that height; a drive of 14 m joins them, laid on the
# road's own heights (@ROADH: `TOURA_PROBE`-style numbers of highway::nearest along z = 2025 - measure them again when
# the road moves).
# PAINT (2026-12-11): the yard's markings - bay lines, bay numbers, the truck's box, the gate's hatching, an arrow in - are
# no longer white strips of the model but tow_yard.paint (engine/paint.h), drawn as paint on whatever lies there.
use strict;
use warnings;

my $dir = "assets/places/tow_yard";
my %groups;            # "set.material" => [ corner lines ]
my @col;

my ($HX, $HZ) = (14.0, 12.0);          # the yard: 28 m x 24 m
my $FH = 2.0;                          # the fence's height
my ($GATE0, $GATE1) = (5.0, 13.0);     # the gate: an opening in the north fence, at its east end
my $DRIVE = 14.0;                      # the drive: from the gate north to the road's asphalt (3 m from its middle)
my ($ATX, $ATY) = (1524.0, 53.3);     # the place's `at` (tow_yard.places): x and height
# the road's height where the drive meets it, by home x (the depot's access road along z = 2025)
my @ROADH = ([1524, 53.85], [1528, 53.59], [1532, 53.36], [1536, 53.18], [1540, 53.06], [1544, 53.06]);
sub roadh {      # ... from the place's `at`, at local x
    my $xw = $_[0] + $ATX;
    for my $i (0 .. $#ROADH - 1) {
        my ($a, $b) = ($ROADH[$i], $ROADH[$i + 1]);
        next if $xw > $b->[0] && $i < $#ROADH - 1;
        my $t = ($xw - $a->[0]) / ($b->[0] - $a->[0]); $t = 0 if $t < 0; $t = 1 if $t > 1;
        return $a->[1] + ($b->[1] - $a->[1]) * $t - $ATY;
    }
    return 0;
}
# the drive's top at local x, s metres north of the fence: from the yard's floor to the road's height, 10 cm over the
# ground's nominal level on the way (the ground there is the road's bank, not sunk: its relief must stay under), and
# diving 30 cm under the road's edge in the last 1.2 m (the asphalt's edge lies under its middle's height by the crown:
# 6 cm was not enough - the slab's end stood in the air over the verge)
sub drive_y {
    my ($x, $s) = @_;
    my $t = $s / $DRIVE;
    my $d = $DRIVE - $s;
    my $lift = $d < 1.2 ? -0.30 + 0.40 * $d / 1.2 : $s < 3.0 ? 0.05 + 0.05 * $s / 3.0 : 0.10;
    return roadh($x) * $t + $lift;
}

sub corner { my ($p, $n, $uv) = @_; return sprintf("%.4f %.4f %.4f %.3f %.3f %.3f %.4f %.4f", @$p, @$n, @$uv); }
sub sub3 { my ($a, $b) = @_; return [ $a->[0] - $b->[0], $a->[1] - $b->[1], $a->[2] - $b->[2] ]; }
sub cross { my ($a, $b) = @_; return [ $a->[1] * $b->[2] - $a->[2] * $b->[1], $a->[2] * $b->[0] - $a->[0] * $b->[2], $a->[0] * $b->[1] - $a->[1] * $b->[0] ]; }
sub dot { my ($a, $b) = @_; return $a->[0] * $b->[0] + $a->[1] * $b->[1] + $a->[2] * $b->[2]; }
# a triangle facing along n (the winding made to agree: (b-a) x (c-a) along n)
sub tri {
    my ($g, $n, @v) = @_;     # @v: three [p, uv]
    my $c = cross(sub3($v[1][0], $v[0][0]), sub3($v[2][0], $v[0][0]));
    @v = ($v[0], $v[2], $v[1]) if dot($c, $n) < 0;
    push @{ $groups{$g} }, map { corner($_->[0], $n, $_->[1]) } @v;
}
sub quad { my ($g, $n, @q) = @_; tri($g, $n, $q[0], $q[1], $q[2]); tri($g, $n, $q[0], $q[2], $q[3]); }
# a box from (x0 y0 z0) to (x1 y1 z1): its five faces (no bottom); uv in metres
sub box {
    my ($g, $x0, $y0, $z0, $x1, $y1, $z1) = @_;
    quad($g, [0, 1, 0], [[$x0, $y1, $z0], [$x0, $z0]], [[$x1, $y1, $z0], [$x1, $z0]], [[$x1, $y1, $z1], [$x1, $z1]], [[$x0, $y1, $z1], [$x0, $z1]]);
    quad($g, [0, 0, -1], [[$x0, $y0, $z0], [$x0, $y0]], [[$x1, $y0, $z0], [$x1, $y0]], [[$x1, $y1, $z0], [$x1, $y1]], [[$x0, $y1, $z0], [$x0, $y1]]);
    quad($g, [0, 0, 1], [[$x0, $y0, $z1], [$x0, $y0]], [[$x1, $y0, $z1], [$x1, $y0]], [[$x1, $y1, $z1], [$x1, $y1]], [[$x0, $y1, $z1], [$x0, $y1]]);
    quad($g, [-1, 0, 0], [[$x0, $y0, $z0], [$z0, $y0]], [[$x0, $y0, $z1], [$z1, $y0]], [[$x0, $y1, $z1], [$z1, $y1]], [[$x0, $y1, $z0], [$z0, $y1]]);
    quad($g, [1, 0, 0], [[$x1, $y0, $z0], [$z0, $y0]], [[$x1, $y0, $z1], [$z1, $y0]], [[$x1, $y1, $z1], [$z1, $y1]], [[$x1, $y1, $z0], [$z0, $y1]]);
}
sub collide { push @col, sprintf("box %.3f %.3f %.3f %.3f %.3f %.3f", @_); }

# ---- the floor: gravel over the yard and the drive out to the road's edge
my $FY = 0.05;
quad("main.gravel", [0, 1, 0], [[-$HX, $FY, -$HZ], [-$HX, -$HZ]], [[$HX, $FY, -$HZ], [$HX, -$HZ]], [[$HX, $FY, $HZ], [$HX, $HZ]], [[-$HX, $FY, $HZ], [-$HX, $HZ]]);
{
    my ($nx, $nz) = (10, 14);
    my ($x0, $x1) = ($GATE0 - 1, $GATE1 + 1);
    for my $i (0 .. $nx - 1) {
        for my $j (0 .. $nz - 1) {
            my ($xa, $xb) = ($x0 + ($x1 - $x0) * $i / $nx, $x0 + ($x1 - $x0) * ($i + 1) / $nx);
            my ($sa, $sb) = ($DRIVE * $j / $nz, $DRIVE * ($j + 1) / $nz);
            my @p = map { [[$_->[0], drive_y($_->[0], $_->[1]), -$HZ - $_->[1]], [$_->[0], -$HZ - $_->[1]]] } ([$xa, $sb], [$xb, $sb], [$xb, $sa], [$xa, $sa]);
            quad("main.gravel", [0, 1, 0], @p);
        }
    }
    # its sides: skirts down into the ground (and its end at the road)
    quad("main.gravel", [0, 0, -1], [[$x0, -1.0, -$HZ - $DRIVE], [$x0, -1.0]], [[$x1, -1.0, -$HZ - $DRIVE], [$x1, -1.0]], [[$x1, drive_y($x1, $DRIVE), -$HZ - $DRIVE], [$x1, 0]], [[$x0, drive_y($x0, $DRIVE), -$HZ - $DRIVE], [$x0, 0]]);
    for my $x ($x0, $x1) {
        for my $j (0 .. $nz - 1) {
            my ($sa, $sb) = ($DRIVE * $j / $nz, $DRIVE * ($j + 1) / $nz);
            my @n = ($x == $x0 ? -1 : 1, 0, 0);
            quad("main.gravel", [@n], [[$x, -1.0, -$HZ - $sa], [$sa, -1.0]], [[$x, -1.0, -$HZ - $sb], [$sb, -1.0]], [[$x, drive_y($x, $sb), -$HZ - $sb], [$sb, 0]], [[$x, drive_y($x, $sa), -$HZ - $sa], [$sa, 0]]);
        }
    }
}
# THE YARD'S OWN (2026-12-10; the owner: "the yard is completely empty"): three bays along the west fence where old
# cars stand for good - the package's parked cars (`bay` below, place.pkg `parked`) -, apart from the eight bays towed
# cars are put in (`towbay`: all eight stay free for them), and a place for the yard's own recovery truck inside the
# north fence (`towtruck`: a players' car - jeep.cpp init_jeep, places/tow_yard.cpp tow_yard_truck_spot)
my @old_bays;
for my $i (0 .. 2) { push @old_bays, [-10.8, $FY, -8.0 + 3.2 * $i, -1.5708, 1.0]; }      # (nose west, to the fence)
# (its bay lines: painted - tow_yard.paint below)
my @paint;
for my $i (0 .. 3) {
    my $z = -9.6 + 3.2 * $i;
    push @paint, sprintf("line %.2f %.3f %.2f  %.2f %.3f %.2f  0.12 white", -13.5, $FY, $z, -8.2, $FY, $z);
}
my @truck = (-2.5, $FY, -9.4, 1.5708);      # (facing east, toward the gate)
# painted bay lines along the south fence, each bay its number at its open end (read by who drives in, facing south)
my @bays;
for my $i (0 .. 7) {
    my $x = -11.2 + 3.2 * $i;
    push @bays, [$x, $FY, 7.0, 3.14159];      # (nose south, to the fence: yaw pi - forward (sin yaw, -cos yaw))
}
for my $i (0 .. 8) {
    my $x = -12.8 + 3.2 * $i;
    push @paint, sprintf("line %.2f %.3f %.2f  %.2f %.3f %.2f  0.12 white", $x, $FY, 4.4, $x, $FY, 10.2);
}
for my $i (0 .. 7) { push @paint, sprintf("text %.2f %.3f %.2f  3.14159 1.1 white \"%d\"", -11.2 + 3.2 * $i, $FY, 5.4, $i + 1); }
# the recovery truck's place: a yellow box with TOW in it; the gate's way in kept clear (yellow hatching) and an arrow in
my ($TX, $TZ) = (-2.5, -9.4);
push @paint, sprintf("polyline 0.12 yellow n 5  %.2f %.3f %.2f  %.2f %.3f %.2f  %.2f %.3f %.2f  %.2f %.3f %.2f  %.2f %.3f %.2f", $TX - 3.6, $FY, $TZ - 1.6, $TX + 3.6, $FY, $TZ - 1.6, $TX + 3.6, $FY, $TZ + 1.6, $TX - 3.6, $FY, $TZ + 1.6, $TX - 3.6, $FY, $TZ - 1.6);
push @paint, sprintf("text %.2f %.3f %.2f  1.5708 1.2 yellow \"TOW\"", $TX - 2.6, $FY, $TZ);
push @paint, sprintf("hatch 0.25 0.9 45 yellow wear 0.3 n 4  %.2f %.3f %.2f  %.2f %.3f %.2f  %.2f %.3f %.2f  %.2f %.3f %.2f", $GATE0 + 0.5, $FY, -$HZ + 0.4, $GATE1 - 0.5, $FY, -$HZ + 0.4, $GATE1 - 0.5, $FY, -$HZ + 2.6, $GATE0 + 0.5, $FY, -$HZ + 2.6);
push @paint, sprintf("arrow %.2f %.3f %.2f  3.14159 ahead 3.0 white", 0.5 * ($GATE0 + $GATE1), $FY, -$HZ + 5.0);

# ---- the fence: posts every 3 m, a top and a bottom rail, bars every 0.3 m; an opening for the gate
sub fence_run {
    my ($ax, $az, $bx, $bz) = @_;      # along x or along z
    my $len = abs($bx - $ax) + abs($bz - $az);
    my ($ux, $uz) = (($bx - $ax) / $len, ($bz - $az) / $len);
    my $t = 0.025;
    for (my $s = 0.15; $s < $len - 0.1; $s += 0.3) {
        my ($x, $z) = ($ax + $ux * $s, $az + $uz * $s);
        box("main.steel", $x - 0.012, 0.10, $z - 0.012, $x + 0.012, $FH - 0.05, $z + 0.012);
    }
    my $n = int($len / 3.0 + 0.5); $n = 1 if $n < 1;
    for my $k (0 .. $n) {
        my ($x, $z) = ($ax + ($bx - $ax) * $k / $n, $az + ($bz - $az) * $k / $n);
        box("main.post", $x - 0.05, 0.10, $z - 0.05, $x + 0.05, $FH + 0.1, $z + 0.05);
    }
    for my $y (0.15, $FH - 0.08) {
        my ($x0, $x1) = $ax < $bx ? ($ax, $bx) : ($bx, $ax); my ($z0, $z1) = $az < $bz ? ($az, $bz) : ($bz, $az);
        box("main.post", $x0 - $t, $y - 0.03, $z0 - $t, $x1 + $t, $y + 0.03, $z1 + $t);
    }
    my ($x0, $x1) = $ax < $bx ? ($ax, $bx) : ($bx, $ax); my ($z0, $z1) = $az < $bz ? ($az, $bz) : ($bz, $az);
    # (2026-12-10: a concrete plinth under the run, 1.2 m into the ground - where the land falls away outside the terrace
    #  the fence stood in the air, its bottom rail hanging over the slope at a corner)
    box("main.plinth", $x0 - 0.09, -1.2, $z0 - 0.09, $x1 + 0.09, 0.12, $z1 + 0.09);
    collide($x0 - 0.06, 0.0, $z0 - 0.06, $x1 + 0.06, $FH, $z1 + 0.06);
}
fence_run(-$HX, $HZ, $HX, $HZ);           # south
fence_run(-$HX, -$HZ, -$HX, $HZ);         # west
fence_run($HX, -$HZ, $HX, $HZ);           # east
fence_run(-$HX, -$HZ, $GATE0, -$HZ);      # north, west of the gate
fence_run($GATE1, -$HZ, $HX, -$HZ);       # north, east of the gate
# the gate's posts, taller, and the gate itself standing open against the fence inside (folded back west)
for my $x ($GATE0, $GATE1) { box("main.post", $x - 0.09, -1.0, -$HZ - 0.09, $x + 0.09, 2.5, -$HZ + 0.09); collide($x - 0.09, 0.0, -$HZ - 0.09, $x + 0.09, 2.5, -$HZ + 0.09); }
box("main.gatepaint", $GATE0 - 4.0, 0.25, -$HZ + 0.25, $GATE0 - 0.2, 0.33, -$HZ + 0.31);
box("main.gatepaint", $GATE0 - 4.0, 1.75, -$HZ + 0.25, $GATE0 - 0.2, 1.83, -$HZ + 0.31);
for (my $x = $GATE0 - 3.95; $x < $GATE0 - 0.2; $x += 0.35) { box("main.gatepaint", $x, 0.25, -$HZ + 0.26, $x + 0.04, 1.83, -$HZ + 0.30); }
collide($GATE0 - 4.0, 0.0, -$HZ + 0.2, $GATE0 - 0.2, 1.85, -$HZ + 0.36);

# ---- the sign by the road, west of the gate, facing the road (north): "TOW YARD", white on blue
my ($SX0, $SX1, $SZ) = (-1.4, 3.0, -$HZ - $DRIVE + 2.6);      # the board's ends and its middle's z (5.4 m from the road's middle: beyond its verge)
my $SG = roadh(0.8) - 0.1;                      # the ground there: the road's bank
my ($SY0, $SY1, $ST) = ($SG + 1.35, $SG + 2.45, 0.06);
for my $x ($SX0 + 0.35, $SX1 - 0.35) { box("main.post", $x - 0.05, $SG - 1.0, $SZ - 0.05 + $ST, $x + 0.05, $SY1 - 0.1, $SZ + 0.05 + $ST); collide($x - 0.05, $SG - 0.2, $SZ - 0.05 + $ST, $x + 0.05, $SY1, $SZ + 0.05 + $ST); }
box("main.sign_b", $SX0, $SY0, $SZ - $ST / 2, $SX1, $SY1, $SZ + $ST / 2);
quad("main.sign_b", [0, -1, 0], [[$SX0, $SY0, $SZ - $ST / 2], [0, 0]], [[$SX1, $SY0, $SZ - $ST / 2], [1, 0]], [[$SX1, $SY0, $SZ + $ST / 2], [1, 1]], [[$SX0, $SY0, $SZ + $ST / 2], [0, 1]]);
# a white border, then the letters (5 x 7 cells) on the face toward the road (-z). Seen from the road (looking south)
# the reader's right hand is west (-x): the text runs from the east end westward.
my %font = (
    'T' => [ "#####", "..#..", "..#..", "..#..", "..#..", "..#..", "..#.." ],
    'O' => [ ".###.", "#...#", "#...#", "#...#", "#...#", "#...#", ".###." ],
    'W' => [ "#...#", "#...#", "#...#", "#.#.#", "#.#.#", "##.##", "#...#" ],
    'Y' => [ "#...#", "#...#", ".#.#.", "..#..", "..#..", "..#..", "..#.." ],
    'A' => [ ".###.", "#...#", "#...#", "#####", "#...#", "#...#", "#...#" ],
    'R' => [ "####.", "#...#", "#...#", "####.", "#.#..", "#..#.", "#...#" ],
    'D' => [ "####.", "#...#", "#...#", "#...#", "#...#", "#...#", "####." ],
    ' ' => [ ".....", ".....", ".....", ".....", ".....", ".....", "....." ],
);
my $fz = $SZ - $ST / 2 - 0.004;
my $n_f = [0, 0, -1];
for my $b ([$SX0 + 0.06, $SY0 + 0.06, $SX1 - 0.06, $SY0 + 0.10], [$SX0 + 0.06, $SY1 - 0.10, $SX1 - 0.06, $SY1 - 0.06],
           [$SX0 + 0.06, $SY0 + 0.06, $SX0 + 0.10, $SY1 - 0.06], [$SX1 - 0.10, $SY0 + 0.06, $SX1 - 0.06, $SY1 - 0.06]) {
    my ($x0, $y0, $x1, $y1) = @$b;
    quad("main.letters", $n_f, [[$x0, $y0, $fz], [0, 0]], [[$x1, $y0, $fz], [1, 0]], [[$x1, $y1, $fz], [1, 1]], [[$x0, $y1, $fz], [0, 1]]);
}
my $text = "TOW YARD";
my $px = 0.078;
my $adv = 6 * $px;
my $tw = length($text) * $adv - $px;
my $xe = 0.5 * ($SX0 + $SX1) + 0.5 * $tw;          # the east end of the text (where it begins for the reader)
my $ytop = 0.5 * ($SY0 + $SY1) + 3.5 * $px;
for my $i (0 .. length($text) - 1) {
    my $rows = $font{ substr($text, $i, 1) };
    my $cx = $xe - $i * $adv;                        # this letter's first column (the reader's left), going west
    for my $r (0 .. 6) {
        my $line = $rows->[$r];
        my $c = 0;
        while ($c < 5) {
            if (substr($line, $c, 1) ne '#') { ++$c; next; }
            my $c1 = $c; ++$c1 while $c1 < 5 && substr($line, $c1, 1) eq '#';
            my ($xa, $xb) = ($cx - $c1 * $px, $cx - $c * $px);       # (the run of cells c .. c1-1, westward)
            my ($ya, $yb) = ($ytop - ($r + 1) * $px, $ytop - $r * $px);
            quad("main.letters", $n_f, [[$xa, $ya, $fz], [0, 0]], [[$xb, $ya, $fz], [1, 0]], [[$xb, $yb, $fz], [1, 1]], [[$xa, $yb, $fz], [0, 1]]);
            $c = $c1;
        }
    }
}

# ---- the mesh file
open my $m, '>', "$dir/tow_yard.mesh" or die "cannot write $dir/tow_yard.mesh: $!";
for my $g (sort keys %groups) {
    my $c = $groups{$g};
    printf $m "mesh %s %d\n", $g, scalar(@$c) / 3;
    print $m "$_\n" for @$c;
}
close $m;

# ---- the sidecar
open my $s, '>', "$dir/tow_yard.col" or die "cannot write $dir/tow_yard.col: $!";
print $s "# the tow yard's sidecar (engine/place_package.h; the .col syntax of the places) - from its `at`, game space.\n";
print $s "# Written by tools/towyard/make_towyard.pl. `towbay x y z yaw`: where a towed car is parked (yaw: forward = (sin yaw, -cos yaw));\n";
print $s "# read by vk_engine/places/tow_yard.cpp (the package's own `bay` lines would fill it with parked cars of the loader's).\n";
print $s "$_\n" for @col;
printf $s "pad %.3f %.3f %.3f %.3f %.3f %.3f\n", -$HX, -$HZ, $HX, $HZ, $FY, $FY;
for my $j (0 .. 6) {      # the drive, in strips of 2 m (a pad's height runs along x only)
    my ($sa, $sb) = (2.0 * $j, 2.0 * $j + 2.0);
    printf $s "pad %.3f %.3f %.3f %.3f %.3f %.3f\n", $GATE0 - 1, -$HZ - $sb, $GATE1 + 1, -$HZ - $sa, drive_y($GATE0 - 1, $sa + 1.0), drive_y($GATE1 + 1, $sa + 1.0);
}
printf $s "nograss %.3f %.3f %.3f %.3f\n", -$HX - 0.3, -$HZ - 0.3, $HX + 0.3, $HZ + 0.3;
printf $s "nograss %.3f %.3f %.3f %.3f\n", $GATE0 - 1.3, -$HZ - $DRIVE, $GATE1 + 1.3, -$HZ;
printf $s "towbay %.3f %.3f %.3f %.5f\n", @$_ for @bays;
printf $s "towgate %.3f %.3f %.3f %.5f\n", 3.0, $FY, -3.6, 3.14159;
print $s "# the yard's own: `bay x y z yaw toward` - an old car stands there for good (the package's parked cars);\n";
print $s "# `towtruck x y z yaw` - where the yard's recovery truck is parked (a players' car)\n";
printf $s "bay %.3f %.3f %.3f %.4f %.2f\n", @$_ for @old_bays;
printf $s "towtruck %.3f %.3f %.3f %.5f\n", @truck;
close $s;
# ---- the painted markings (2026-12-11; engine/paint.h, `vibe-paint 1`): the package's `paint` line names them
open my $pf, '>', "$dir/tow_yard.paint" or die "cannot write $dir/tow_yard.paint: $!";
print $pf "vibe-paint 1\nwear_seed 1524\n";
print $pf "# the tow yard's markings, in the place's frame (from its `at`, as tow_yard.col). Written by tools/towyard/make_towyard.pl.\n";
print $pf "$_\n" for @paint;
close $pf;
my $t = 0; $t += scalar(@$_) / 3 for values %groups;
print "wrote $dir/tow_yard.mesh ($t triangles in ", scalar(keys %groups), " groups), $dir/tow_yard.col (", scalar(@col), " colliders, ", scalar(@bays), " bays) and $dir/tow_yard.paint (", scalar(@paint), " items)\n";
