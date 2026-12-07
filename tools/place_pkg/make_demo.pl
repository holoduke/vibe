#!/usr/bin/perl
# make_demo.pl <folder> [<x> <y> <z>] - writes the DEMO PLACE PACKAGE (engine/place_package.h): a small pavilion with a
# timber walk, made of boxes, as a sealed package - place.pkg (with every file's size and checksum), pavilion.places
# (its outline, claims, ground and `at`), pavilion.mesh (groups <zone>.<material>), pavilion.col (colliders, lamps,
# its roof, its walk). It is the proof that a place can come from outside assets/: the unit test reads it
# (tests/test_place_package.cpp) and the game places it with VIBE_PLACE_PACKAGES=tests/data/place_pkg.
# Run: perl tools/place_pkg/make_demo.pl tests/data/place_pkg/pavilion
use strict; use warnings;
my $dir = shift or die "folder?";
my ($AX, $AY, $AZ) = @ARGV ? @ARGV : (-1800.0, 44.4, 400.0);
use File::Path qw(make_path); make_path($dir) unless -d $dir;

my %groups;           # name -> [ triangles as [ [x y z nx ny nz u v] x3 ] ]
my @cols;
# An axis-aligned box from (x0 y0 z0) to (x1 y1 z1) into a group, its uv in metres on each face; solid: a collider too.
sub box {
    my ($g, $x0, $y0, $z0, $x1, $y1, $z1, $solid) = @_;
    my @f = (
        [ [1,0,0],  [[$x1,$y0,$z0],[$x1,$y1,$z0],[$x1,$y1,$z1],[$x1,$y0,$z1]], sub { ($_[2], $_[1]) } ],
        [ [-1,0,0], [[$x0,$y0,$z1],[$x0,$y1,$z1],[$x0,$y1,$z0],[$x0,$y0,$z0]], sub { ($_[2], $_[1]) } ],
        [ [0,1,0],  [[$x0,$y1,$z0],[$x0,$y1,$z1],[$x1,$y1,$z1],[$x1,$y1,$z0]], sub { ($_[0], $_[2]) } ],
        [ [0,-1,0], [[$x0,$y0,$z1],[$x0,$y0,$z0],[$x1,$y0,$z0],[$x1,$y0,$z1]], sub { ($_[0], $_[2]) } ],
        [ [0,0,1],  [[$x1,$y0,$z1],[$x1,$y1,$z1],[$x0,$y1,$z1],[$x0,$y0,$z1]], sub { ($_[0], $_[1]) } ],
        [ [0,0,-1], [[$x0,$y0,$z0],[$x0,$y1,$z0],[$x1,$y1,$z0],[$x1,$y0,$z0]], sub { ($_[0], $_[1]) } ],
    );
    for my $face (@f) {
        my ($n, $q, $uv) = @$face;
        my @v = map { my @p = @$_; my ($u, $w) = $uv->(@p); [ @p, @$n, $u, $w ] } @$q;
        # (counter-clockwise seen from outside, as the models written by Blender: 0 1 2, 0 2 3 for these corner orders)
        push @{ $groups{$g} }, [ $v[0], $v[1], $v[2] ], [ $v[0], $v[2], $v[3] ];
    }
    push @cols, sprintf("box %.3f %.3f %.3f %.3f %.3f %.3f", $x0, $y0, $z0, $x1, $y1, $z1) if $solid;
}

# THE PAVILION: a slab 14 x 9 m, six columns, a flat roof with a fascia, a back wall, a kiosk, benches; a timber walk
# from its front 12 m out to the south, with a rail. Origin: the slab's top, the middle of its front edge (z = 0 front,
# z negative into the pavilion: north).
box('pav.concrete', -7.0, -0.6, -9.0, 7.0, 0.0, 0.0, 1);                     # the slab (its foot in the ground)
for my $x (-6.4, 0.0, 6.4) { for my $z (-8.4, -0.6) { box('pav.steel', $x - 0.15, 0.0, $z - 0.15, $x + 0.15, 3.4, $z + 0.15, 1); } }
box('pav.roof', -7.6, 3.4, -9.6, 7.6, 3.7, 0.6, 0);                          # the roof
box('pav.fascia', -7.7, 3.25, 0.6, 7.7, 3.85, 0.75, 0);                       # its fascia, front
box('pav.fascia', -7.7, 3.25, -9.75, 7.7, 3.85, -9.6, 0);                     # ... back
box('pav.render', -6.6, 0.0, -8.9, 6.6, 3.4, -8.6, 1);                        # the back wall
box('pav.render', -6.6, 0.0, -8.6, -3.6, 2.6, -6.2, 1);                       # the kiosk
box('pav.glass_k', -3.62, 1.0, -8.4, -3.58, 2.2, -6.4, 0);                    # its window (a dark pane)
for my $x (-1.5, 2.5) { box('d60_bench.timber', $x, 0.42, -7.8, $x + 2.4, 0.48, -7.3, 1); box('d60_bench.steel', $x + 0.1, 0.0, -7.7, $x + 0.2, 0.42, -7.4, 0); box('d60_bench.steel', $x + 2.2, 0.0, -7.7, $x + 2.3, 0.42, -7.4, 0); }
# the walk: decking on bearers, a rail on the east side
box('walk.timber', -0.9, 0.2, 0.0, 0.9, 0.36, 12.0, 0);      # (36 cm up: the ground's own relief stands up to 25 cm)
for my $z (0.5, 4.0, 8.0, 11.5) { box('walk.timber_d', -1.0, -0.6, $z - 0.1, 1.0, 0.2, $z + 0.1, 0); }
for my $z (0.3, 3.0, 6.0, 9.0, 11.8) { box('walk.timber_d', 0.85, 0.36, $z - 0.06, 0.97, 1.30, $z + 0.06, 0); }
box('walk.timber_d', 0.85, 1.22, 0.2, 0.97, 1.32, 11.9, 1);
# the lamps: a post at the walk's end and two under the roof's edge, their glass glowing
box('lamp.steel', 1.2, 0.0, 11.4, 1.32, 3.0, 11.52, 1);
box('lamp.glow', 1.1, 3.0, 11.3, 1.42, 3.25, 11.62, 0);
for my $x (-4.0, 4.0) { box('lamp.glow', $x - 0.25, 3.3, -0.25, $x + 0.25, 3.4, 0.25, 0); }

my $mesh = '';
for my $g (sort keys %groups) {
    my $t = $groups{$g};
    $mesh .= sprintf("mesh %s %d\n", $g, scalar @$t);
    for my $tri (@$t) { for my $v (@$tri) { $mesh .= sprintf("%.4f %.4f %.4f %.3f %.3f %.3f %.4f %.4f\n", @$v); } }
}
my $col = "# the pavilion's sidecar (engine/place_package.h; the .col syntax of the places)\n" . join("\n", @cols) . "\n" .
          "light 1.26 3.1 11.46\nlight -4.0 3.25 0.0\nlight 4.0 3.25 0.0\n" .
          "shelter -7.6 -9.6 7.6 0.6 3.4\n" .
          "deck 0 0 0 12 1.8\n";
my ($px0, $pz0, $px1, $pz1) = ($AX - 7.0, $AZ - 9.0, $AX + 7.0, $AZ);
my $x0 = $AX - 9.0; my $x1 = $AX + 9.0; my $z0 = $AZ - 12.0; my $z1 = $AZ + 14.0;
my $places = <<"EOT";
# THE DEMO PAVILION (a place package: engine/place_package.h; made by tools/place_pkg/make_demo.pl)
place demo_pavilion
  shape rect $x0 $z0 $x1 $z1
  clear rocks 8
  clear props 3
  clear trees 6
  at $AX $AY $AZ
  ground flat $AY blend 22
  woods 6 24
# ... and under its slab the ground lies 40 cm lower (no grass through the concrete)
place demo_pavilion_paving
  shape rect $px0 $pz0 $px1 $pz1
  tag paving
  ground sink 0.40 feather -0.8 -0.3
EOT

sub put { my ($f, $s) = @_; open(my $h, '>', "$dir/$f") or die "$dir/$f: $!"; binmode $h; print $h $s; close $h; }
put('pavilion.mesh', $mesh);
put('pavilion.col', $col);
put('pavilion.places', $places);
# FNV-1a 64 (engine/resource.h fnv1a64) in two 32-bit halves: exact in any perl
sub fnv { my $s = shift; my ($hi, $lo) = (0xcbf29ce4, 0x84222325);
    for my $c (unpack('C*', $s)) { $lo ^= $c; my $l = $lo * 0x1b3; my $h2 = $hi * 0x1b3 + $lo * 0x100 + int($l / 4294967296); $lo = $l % 4294967296; $hi = $h2 % 4294967296; }
    return sprintf("%08x%08x", $hi, $lo); }
my $pkg = "# THE DEMO PAVILION - a place package (engine/place_package.h), made by tools/place_pkg/make_demo.pl\n" .
          "vibe-place 1\nid demo_pavilion\nversion 1\nplaces pavilion.places\nmodel pavilion.mesh\ncol pavilion.col\n" .
          "material concrete 24 0.95 0.93 0.88 tile 3\n" .
          "material steel -2 0.55 0.57 0.58\n" .
          "material roof -1 0.22 0.24 0.26\n" .
          "material fascia -1 0.80 0.80 0.78\n" .
          "material render 24 1.25 1.18 1.02 tile 3\n" .
          "material glass_k -1 0.03 0.035 0.04\n" .
          "material timber 17 1.60 1.45 1.25 tile 1.3\n" .
          "material timber_d 17 1.00 0.84 0.66 tile 1.3\n" .
          "material glow -1 1.0 0.9 0.7 glow 1.0 0.85 0.6\n";
for my $f ('pavilion.places', 'pavilion.mesh', 'pavilion.col') {
    open(my $h, '<', "$dir/$f") or die; binmode $h; local $/; my $s = <$h>; close $h;
    $pkg .= sprintf("file %s %d %s\n", $f, length($s), fnv($s));
}
put('place.pkg', $pkg);
print "wrote $dir: ", scalar(keys %groups), " groups, ", scalar(@cols), " colliders\n";
