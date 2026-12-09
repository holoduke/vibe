#!/usr/bin/perl
# THE TOW YARD (2026-12-09; the owner: "make a tow centre: a small fenced yard with a sign by a road"). Writes the place
# package assets/places/tow_yard/: its model (tow_yard.mesh: a gravel yard, a steel-bar fence with a gate on the road
# side, a sign "TOW YARD" by the road) and its sidecar (tow_yard.col: the fence and the sign's posts as colliders, the
# yard's floor as a pad cars stand on, no grass on it, and the BAYS towed cars are parked in - read by
# vk_engine/places/tow_yard.cpp). The place's ground and outline are tow_yard.places, its manifest place.pkg (both by
# hand). Run from the project root:  perl tools/towyard/make_towyard.pl
# Coordinates are from the place's `at` (x east, y up, z south); the road (the depot's access road) runs along the
# yard's north side, 3 m beyond its fence.
use strict;
use warnings;

my $dir = "assets/places/tow_yard";
my %groups;            # "set.material" => [ corner lines ]
my @col;

my ($HX, $HZ) = (14.0, 12.0);          # the yard: 28 m x 24 m
my $FH = 2.0;                          # the fence's height
my ($GATE0, $GATE1) = (-4.0, 4.0);     # the gate: an opening in the north fence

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
quad("main.gravel", [0, 1, 0], [[$GATE0 - 1, $FY, -$HZ - 3.2], [$GATE0 - 1, -$HZ - 3.2]], [[$GATE1 + 1, $FY, -$HZ - 3.2], [$GATE1 + 1, -$HZ - 3.2]], [[$GATE1 + 1, $FY, -$HZ], [$GATE1 + 1, -$HZ]], [[$GATE0 - 1, $FY, -$HZ], [$GATE0 - 1, -$HZ]]);
# painted bay lines along the south fence (white strips on the gravel)
my @bays;
for my $i (0 .. 7) {
    my $x = -11.2 + 3.2 * $i;
    push @bays, [$x, $FY, 7.0, 3.14159];      # (nose south, to the fence: yaw pi - forward (sin yaw, -cos yaw))
}
for my $i (0 .. 8) {
    my $x = -12.8 + 3.2 * $i;
    quad("main.white", [0, 1, 0], [[$x - 0.06, $FY + 0.01, 4.4], [0, 0]], [[$x + 0.06, $FY + 0.01, 4.4], [1, 0]], [[$x + 0.06, $FY + 0.01, 10.2], [1, 1]], [[$x - 0.06, $FY + 0.01, 10.2], [0, 1]]);
}

# ---- the fence: posts every 3 m, a top and a bottom rail, bars every 0.3 m; an opening for the gate
sub fence_run {
    my ($ax, $az, $bx, $bz) = @_;      # along x or along z
    my $len = abs($bx - $ax) + abs($bz - $az);
    my ($ux, $uz) = (($bx - $ax) / $len, ($bz - $az) / $len);
    my $t = 0.025;
    for (my $s = 0.15; $s < $len - 0.1; $s += 0.3) {
        my ($x, $z) = ($ax + $ux * $s, $az + $uz * $s);
        box("main.steel", $x - 0.012, 0.0, $z - 0.012, $x + 0.012, $FH - 0.05, $z + 0.012);
    }
    my $n = int($len / 3.0 + 0.5); $n = 1 if $n < 1;
    for my $k (0 .. $n) {
        my ($x, $z) = ($ax + ($bx - $ax) * $k / $n, $az + ($bz - $az) * $k / $n);
        box("main.post", $x - 0.05, 0.0, $z - 0.05, $x + 0.05, $FH + 0.1, $z + 0.05);
    }
    for my $y (0.15, $FH - 0.08) {
        my ($x0, $x1) = $ax < $bx ? ($ax, $bx) : ($bx, $ax); my ($z0, $z1) = $az < $bz ? ($az, $bz) : ($bz, $az);
        box("main.post", $x0 - $t, $y - 0.03, $z0 - $t, $x1 + $t, $y + 0.03, $z1 + $t);
    }
    my ($x0, $x1) = $ax < $bx ? ($ax, $bx) : ($bx, $ax); my ($z0, $z1) = $az < $bz ? ($az, $bz) : ($bz, $az);
    collide($x0 - 0.06, 0.0, $z0 - 0.06, $x1 + 0.06, $FH, $z1 + 0.06);
}
fence_run(-$HX, $HZ, $HX, $HZ);           # south
fence_run(-$HX, -$HZ, -$HX, $HZ);         # west
fence_run($HX, -$HZ, $HX, $HZ);           # east
fence_run(-$HX, -$HZ, $GATE0, -$HZ);      # north, west of the gate
fence_run($GATE1, -$HZ, $HX, -$HZ);       # north, east of the gate
# the gate's posts, taller, and the gate itself standing open against the fence inside (folded back east)
for my $x ($GATE0, $GATE1) { box("main.post", $x - 0.09, 0.0, -$HZ - 0.09, $x + 0.09, 2.5, -$HZ + 0.09); collide($x - 0.09, 0.0, -$HZ - 0.09, $x + 0.09, 2.5, -$HZ + 0.09); }
box("main.gatepaint", $GATE1 + 0.2, 0.25, -$HZ + 0.25, $GATE1 + 4.0, 0.33, -$HZ + 0.31);
box("main.gatepaint", $GATE1 + 0.2, 1.75, -$HZ + 0.25, $GATE1 + 4.0, 1.83, -$HZ + 0.31);
for (my $x = $GATE1 + 0.25; $x < $GATE1 + 4.0; $x += 0.35) { box("main.gatepaint", $x, 0.25, -$HZ + 0.26, $x + 0.04, 1.83, -$HZ + 0.30); }
collide($GATE1 + 0.2, 0.0, -$HZ + 0.2, $GATE1 + 4.0, 1.85, -$HZ + 0.36);

# ---- the sign by the road, west of the gate, facing the road (north): "TOW YARD", white on blue
my ($SX0, $SX1, $SZ) = (-12.4, -8.0, -13.4);      # the board's ends and its middle's z
my ($SY0, $SY1, $ST) = (1.35, 2.45, 0.06);
for my $x ($SX0 + 0.35, $SX1 - 0.35) { box("main.post", $x - 0.05, 0.0, $SZ - 0.05 + $ST, $x + 0.05, $SY1 - 0.1, $SZ + 0.05 + $ST); collide($x - 0.05, 0.0, $SZ - 0.05 + $ST, $x + 0.05, $SY1, $SZ + 0.05 + $ST); }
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
printf $s "pad %.3f %.3f %.3f %.3f %.3f %.3f\n", $GATE0 - 1, -$HZ - 3.2, $GATE1 + 1, -$HZ, $FY, $FY;
printf $s "nograss %.3f %.3f %.3f %.3f\n", -$HX - 0.3, -$HZ - 0.3, $HX + 0.3, $HZ + 0.3;
printf $s "nograss %.3f %.3f %.3f %.3f\n", $GATE0 - 1, -$HZ - 3.2, $GATE1 + 1, -$HZ;
printf $s "towbay %.3f %.3f %.3f %.5f\n", @$_ for @bays;
printf $s "towgate %.3f %.3f %.3f %.5f\n", 0.0, $FY, -6.0, 3.14159;
close $s;
my $t = 0; $t += scalar(@$_) / 3 for values %groups;
print "wrote $dir/tow_yard.mesh ($t triangles in ", scalar(keys %groups), " groups) and $dir/tow_yard.col (", scalar(@col), " colliders, ", scalar(@bays), " bays)\n";
