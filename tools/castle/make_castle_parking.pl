#!/usr/bin/perl
# THE CASTLE CAR PARK'S CARS (2026-12-10; the owner: "the car parks at the power station, the castle and the hospital
# are empty"). The car park itself - slab, bay lines, kerbs, lamps - is made in code (vk_engine/places/rocket.cpp
# place_castle_parking; its rectangle: engine/terrain.h kCastlePark). This writes the place package
# assets/places/castle_car_park/ that stands parked cars in it the way every package does (engine/place_package.h
# `parked`): its sidecar castle_car_park.col with the bays a car may stand in (`bay x y z yaw toward`) and a small
# model, castle_car_park.mesh - a concrete wheel stop at the head of every bay. The manifest place.pkg is kept by
# hand; the place is the level's `castle_car_park` (assets/world/home.places: its `at` is the slab's middle and top).
# Run from the project root:  perl tools/castle/make_castle_parking.pl
# KEEP IN STEP with place_castle_parking: 26 x 22 m, a row of nine 2.7 m bays, 5.2 m deep, along each long side
# (north and south), 0.5 m in from the edge, nose to the kerb; the gate is in the east side.
# PAINT (2026-12-11; engine/paint.h): the bays' lines are castle_car_park.paint, written here and projected onto the
# slab by the engine; place_castle_parking no longer lays them as boxes (only with VIBE_NO_PAINT=1).
use strict;
use warnings;

my $dir = "assets/places/castle_car_park";
my ($X0, $Z0, $X1, $Z1) = (100.0, 324.0, 126.0, 346.0);      # kCastlePark
my ($CX, $CZ) = (0.5 * ($X0 + $X1), 0.5 * ($Z0 + $Z1));      # the place's `at`
my ($BAY_W, $BAY_D) = (2.7, 5.2);
my $n = int(($X1 - $X0 - 1.0) / $BAY_W);
my $bx0 = 0.5 * ($X0 + $X1) - 0.5 * $n * $BAY_W;

my (@tris, @bays, @paint);
sub corner { my ($p, $nm, $uv) = @_; return sprintf("%.4f %.4f %.4f %.3f %.3f %.3f %.4f %.4f", @$p, @$nm, @$uv); }
sub quad { my ($nm, @q) = @_; push @tris, map { corner($_, $nm, [$_->[0] + $_->[1], $_->[2] + $_->[1]]) } ($q[0], $q[1], $q[2], $q[0], $q[2], $q[3]); }
# a box: its top and four sides, each wound to face out (counter-clockwise seen from outside)
sub box {
    my ($x0, $y0, $z0, $x1, $y1, $z1) = @_;
    quad([0, 1, 0], [$x0, $y1, $z0], [$x0, $y1, $z1], [$x1, $y1, $z1], [$x1, $y1, $z0]);
    quad([0, 0, 1], [$x0, $y0, $z1], [$x1, $y0, $z1], [$x1, $y1, $z1], [$x0, $y1, $z1]);
    quad([0, 0, -1], [$x1, $y0, $z0], [$x0, $y0, $z0], [$x0, $y1, $z0], [$x1, $y1, $z0]);
    quad([1, 0, 0], [$x1, $y0, $z1], [$x1, $y0, $z0], [$x1, $y1, $z0], [$x1, $y1, $z1]);
    quad([-1, 0, 0], [$x0, $y0, $z0], [$x0, $y0, $z1], [$x0, $y1, $z1], [$x0, $y1, $z0]);
}
for my $row (0, 1) {
    my $z0 = $row ? $Z1 - 0.5 - $BAY_D : $Z0 + 0.5;
    # the bays' paint: a line 12 cm wide between each two bays and at the row's ends, one along the bays' heads
    my $hz = $row ? $z0 + $BAY_D : $z0;
    for my $k (0 .. $n) {
        my $x = $bx0 + $k * $BAY_W - $CX;
        push @paint, sprintf("line %.3f 0.000 %.3f  %.3f 0.000 %.3f  0.12 white", $x, $z0 - $CZ, $x, $z0 + $BAY_D - $CZ);
    }
    push @paint, sprintf("line %.3f 0.000 %.3f  %.3f 0.000 %.3f  0.12 white", $bx0 - $CX, $hz - $CZ, $bx0 + $n * $BAY_W - $CX, $hz - $CZ);
    my $zc = $z0 + 0.5 * $BAY_D;
    my $head = $row ? $z0 + $BAY_D - 0.75 : $z0 + 0.75;      # the wheel stop: 0.75 m from the bay's head
    for my $k (0 .. $n - 1) {
        my $x = $bx0 + ($k + 0.5) * $BAY_W;
        box($x - 0.85 - $CX, 0.0, $head - 0.08 - $CZ, $x + 0.85 - $CX, 0.10, $head + 0.08 - $CZ);
        next if $k == $n - 1;                                # (the bay by the gate stays free: the lane's mouth turns in beside it)
        push @bays, [$x - $CX, 0.0, $zc - $CZ, $row ? 3.14159 : 0.0, 0.0];      # (yaw: forward = (sin yaw, -cos yaw) - north row nose north)
    }
}
open my $m, '>', "$dir/castle_car_park.mesh" or die "cannot write $dir/castle_car_park.mesh: $!";
printf $m "mesh main.stop %d\n", scalar(@tris) / 3;
print $m "$_\n" for @tris;
close $m;
open my $s, '>', "$dir/castle_car_park.col" or die "cannot write $dir/castle_car_park.col: $!";
print $s "# the castle car park's sidecar (engine/place_package.h) - from its `at` (the slab's middle, its top), game space.\n";
print $s "# Written by tools/castle/make_castle_parking.pl. `bay x y z yaw toward`: a bay a parked car may stand in.\n";
printf $s "bay %.3f %.3f %.3f %.4f %.2f\n", @$_ for @bays;
close $s;
open my $pf, '>', "$dir/castle_car_park.paint" or die "cannot write $dir/castle_car_park.paint: $!";
print $pf "vibe-paint 1
wear_seed 335
";
print $pf "# the castle car park's bay lines, in the place's frame (the slab's middle, its top). Written by tools/castle/make_castle_parking.pl.
";
print $pf "$_
" for @paint;
close $pf;
print "castle_car_park.paint: ", scalar(@paint), " items
";
print "wrote $dir/castle_car_park.mesh (", scalar(@tris) / 3, " triangles) and $dir/castle_car_park.col (", scalar(@bays), " bays)\n";
