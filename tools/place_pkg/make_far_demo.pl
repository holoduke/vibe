#!/usr/bin/perl
# make_far_demo.pl <out folder> <x> <y> <z> [<id>] - a place package with EVERYTHING A SIDECAR CAN HOLD, to stand far
# from home (docs/ARCHITECTURE.md "A far package carries the rest of its sidecar", 2026-12-10): a small hall of boxes
# with a glass front (material -3: breakable, and `o_glass`: lit at night), a far stand-in, and in its sidecar
# colliders, a roof, a level pad and a ramp, a grass cut and a lawn, a bed, planters and pots, a timber walk, lamps
# outside and inside. Its places file lays a terrace (`ground flat`), a ramp and a clearing in the woods.
#   perl tools/place_pkg/make_far_demo.pl <folder>/far_demo 150000 300 20000
#   VIBE_PLACE_PACKAGES=<folder> VIBE_TEST_VIEWS=3000:H150030,302,20040,-0.6,-0.05 ...
# (x, y, z: its `at` in home coordinates - 150 km east, say; y: the terrace's height over the sea.)
use strict; use warnings; use File::Path qw(make_path);
my ($out, $X, $Y, $Z, $id) = @ARGV; die "make_far_demo.pl <out folder> <x> <y> <z> [<id>]\n" unless defined $Z; $id ||= "far_demo";
make_path($out);
my %groups; my @cols;
sub box { my ($g, $x0, $y0, $z0, $x1, $y1, $z1, $solid) = @_;
  my @f = ( [ [1,0,0],  [[$x1,$y0,$z0],[$x1,$y1,$z0],[$x1,$y1,$z1],[$x1,$y0,$z1]], sub { ($_[2], $_[1]) } ],
            [ [-1,0,0], [[$x0,$y0,$z1],[$x0,$y1,$z1],[$x0,$y1,$z0],[$x0,$y0,$z0]], sub { ($_[2], $_[1]) } ],
            [ [0,1,0],  [[$x0,$y1,$z0],[$x0,$y1,$z1],[$x1,$y1,$z1],[$x1,$y1,$z0]], sub { ($_[0], $_[2]) } ],
            [ [0,-1,0], [[$x0,$y0,$z1],[$x0,$y0,$z0],[$x1,$y0,$z0],[$x1,$y0,$z1]], sub { ($_[0], $_[2]) } ],
            [ [0,0,1],  [[$x1,$y0,$z1],[$x1,$y1,$z1],[$x0,$y1,$z1],[$x0,$y0,$z1]], sub { ($_[0], $_[1]) } ],
            [ [0,0,-1], [[$x0,$y0,$z0],[$x0,$y1,$z0],[$x1,$y1,$z0],[$x1,$y0,$z0]], sub { ($_[0], $_[1]) } ] );
  for my $face (@f) { my ($n, $q, $uv) = @$face;
    my @v = map { my @p = @$_; my ($u, $w) = $uv->(@p); [ @p, @$n, $u, $w ] } @$q;
    push @{ $groups{$g} }, [ $v[0], $v[1], $v[2] ], [ $v[0], $v[2], $v[3] ]; }
  push @cols, sprintf("box %.3f %.3f %.3f %.3f %.3f %.3f", $x0, $y0, $z0, $x1, $y1, $z1) if $solid; }
sub mesh_text { my ($pick) = @_; my $s = "";
  for my $g (sort keys %groups) { next unless $pick->($g); my $t = $groups{$g};
    $s .= sprintf("mesh %s %d\n", $g, scalar @$t);
    for my $tri (@$t) { $s .= sprintf("%.4f %.4f %.4f %.3f %.3f %.3f %.4f %.4f\n", @$_) for @$tri; } }
  return $s; }
# THE HALL: 14 x 8 m, 3.6 m high, its glass front to the south (+z), on a slab; a paved yard south of it
box("s.slab", -8, -0.5, -5, 8, 0.0, 5, 1);
box("s.wall", -7, 0, -4, 7, 3.6, -3.7, 1);                        # the back wall
box("s.wall", -7, 0, -4, -6.7, 3.6, 4, 1); box("s.wall", 6.7, 0, -4, 7, 3.6, 4, 1);      # the ends
box("s.roof", -7.6, 3.6, -4.6, 7.6, 3.9, 4.6, 0);
box("s.frame", $_ - 0.06, 0, 3.94, $_ + 0.06, 3.6, 4.06, 1) for (-6.7, -3.35, 0, 3.35, 6.7);      # the mullions
box("s.frame", -6.7, 3.4, 3.94, 6.7, 3.6, 4.06, 0);
for my $k (0 .. 3) { my ($a, $b) = (-6.64 + 3.35 * $k, -6.64 + 3.35 * $k + 3.23);                # four sheets of glass between them
  box("s.o_glass", $a, 0.05, 3.99, $b, 3.38, 4.01, 0);
  push @cols, sprintf("box %.3f %.3f %.3f %.3f %.3f %.3f", $a, 0.05, 3.96, $b, 3.38, 4.04); }      # (a thin box on each sheet: the glass's own collider)
box("s.bedframe", -6.2, 0, -3.4, -4.2, 0.45, -2.4, 1);            # a bed inside
box("s.planter", 3.0, 0, 5.2, 7.0, 0.5, 6.2, 1);                  # a planter by the door
box("s.planter", -7.0, 0, 5.2, -3.0, 0.5, 6.2, 1);
box("s.deck", -0.9, 0.0, 4.1, 0.9, 0.08, 14.0, 0);                # a timber walk south from the front
box("s.yard", 9, 0.0, -5, 21, 0.06, 5, 0);                        # the paved yard east of the hall
box("far.wall", -7.6, 0, -4.6, 7.6, 3.9, 4.6, 0);
open my $f, ">", "$out/main.mesh" or die; print $f mesh_text(sub { $_[0] =~ /^s\./ }); close $f;
open $f, ">", "$out/far.mesh" or die; print $f mesh_text(sub { $_[0] =~ /^far\./ }); close $f;
open $f, ">", "$out/place.pkg" or die;
print $f "# A FAR DEMO PLACE with everything a sidecar can hold (tools/place_pkg/make_far_demo.pl; a working copy)\n";
print $f "vibe-place 2\nid $id\nversion 1\nplaces $id.places\ncol $id.col\n";
print $f "stream far far.mesh read 4000 free 4600\nstream main main.mesh read 480 free 620\nlevel near in 340 out 420 draw main:*\nlevel far draw far:*\nroomlights 60 90\n";
print $f "material slab 28 1.1 1.1 1.05 tile 3.6\nmaterial wall 1 0.95 0.92 0.86 tile 4.5 relief 0.75\nmaterial roof -2 0.2 0.21 0.23\nmaterial frame -1 0.05 0.05 0.055\n";
print $f "material o_glass -3 0.055 0.085 0.095\nmaterial bedframe -1 0.75 0.72 0.66\nmaterial planter -1 0.4 0.4 0.38\nmaterial deck 17 0.9 0.74 0.56 tile 0.55\nmaterial yard 28 0.8 0.8 0.8 tile 3.6\n";
close $f;
open $f, ">", "$out/$id.places" or die;
printf $f "place %s\n  shape rect %.1f %.1f %.1f %.1f\n  clear rocks 6\n  clear trees 8\n  at %.1f %.2f %.1f\n  ground flat %.2f blend 18 rough 4\n  woods 6 30\n",
  $id, $X - 24, $Z - 12, $X + 26, $Z + 20, $X, $Y, $Z, $Y;
close $f;
open $f, ">", "$out/$id.col" or die;
print $f "# $id: its sidecar (engine/place_package.h) - made by tools/place_pkg/make_far_demo.pl\n";
print $f "$_\n" for @cols;
print $f "shelter -7.6 -4.6 7.6 4.6 3.9 2\n";                      # the roof: no rain under it
print $f "pad 9 -5 21 5 0.06 0.06\n";                              # the yard: level paving
print $f "pad 21 -3 27 3 0.06 -1.2\n";                             # a ramp from it down to the east
print $f "nograss -8.4 -5.4 21.4 6.6\n";                           # no grass on the slab, the yard, by the planters
print $f "mown -20 7 8 18\n";                                      # a lawn south of the hall
print $f "bed -5.2 0.5 -2.9 -6.0 0.5 -2.9 0.9\n";                  # where a player lies down
print $f "planter 3.1 5.3 6.9 6.1 0.5 out mixed\nplanter -6.9 5.3 -3.1 6.1 0.5 out hedge\npot any -2.0 0.0 5.4 0.35 out\nplant boxball 2.0 0.0 5.6 0.9 out\n";
print $f "deck 0 4.1 0 14 1.8\n";                                  # the walk: no grass on it
print $f "light -7.4 3.4 6.5\nlight 7.4 3.4 6.5\nlight 15 3.2 0\n";
print $f "lightin -3 3.2 0 1.2\nlightin 3 3.2 0 1.2\n";
close $f;
print "$id at ($X, $Y, $Z) in $out\n";
