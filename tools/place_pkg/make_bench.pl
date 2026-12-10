#!/usr/bin/perl
# make_bench.pl <out folder> [<n> [<km>]] - n (5000) place packages ON DISK, scattered over a square of <km> (60) round
# home, for measuring what a level of thousands costs (docs/ARCHITECTURE.md "The packed index"): each a folder with a
# manifest of two detail levels and a dozen materials, its own places file (a plot, a claim, a ground shape that lowers
# the ground 2 cm: nothing one can see), a sidecar (40 colliders, lamps, a roof, a pad, a no-grass box) and two small
# models (a far one of 10 triangles, a near one of 96). Then:
#   build_<name>/vibe_placepack --index <out folder>          the packed index
#   VIBE_PLACE_PACKAGES=<out folder> ...                      the game with them (VIBE_PLACE_INDEX=0: without the index)
# The spots are the bench's own rule (a hash of the number), not the game's: no package stands within 3 km of home's
# middle column of places, so that none of home's is touched.
use strict; use warnings; use File::Path qw(make_path);
my ($out, $n, $km, $ring0, $yy) = @ARGV; die "make_bench.pl <out folder> [<n> [<km> [<ring from km> [<height>]]]]\n" unless $out; $n ||= 5000; $km ||= 60;
# (2026-12-10, places in any chart: with <ring from km> the packages stand on a RING round home, from <ring from km> to
#  <km> out - 50 to 200 km, say: far beyond home's chart - at <height> m (300) over the sea)
sub h { my $x = shift; $x = ($x ^ 61) ^ ($x >> 16); $x = ($x * 9) & 0xffffffff; $x ^= $x >> 4; $x = ($x * 0x27d4eb2d) & 0xffffffff; $x ^= $x >> 15; return $x / 4294967296; }
sub box_mesh { my ($name, $x0, $y0, $z0, $x1, $y1, $z1, $cells) = @_; my @t;
  for my $i (0 .. $cells - 1) { for my $j (0 .. $cells - 1) {
    my ($a, $b) = ($x0 + ($x1 - $x0) * $i / $cells, $x0 + ($x1 - $x0) * ($i + 1) / $cells); my ($c, $d) = ($z0 + ($z1 - $z0) * $j / $cells, $z0 + ($z1 - $z0) * ($j + 1) / $cells);
    push @t, [$a, $y1, $c], [$a, $y1, $d], [$b, $y1, $d], [$a, $y1, $c], [$b, $y1, $d], [$b, $y1, $c]; } }
  my @w = ([$x0, $z0, $x1, $z0, 0, -1], [$x1, $z0, $x1, $z1, 1, 0], [$x1, $z1, $x0, $z1, 0, 1], [$x0, $z1, $x0, $z0, -1, 0]);
  my $s = "mesh $name " . (scalar(@t) / 3 + 8) . "\n";
  $s .= sprintf("%.3f %.3f %.3f 0 1 0 %.3f %.3f\n", @$_, $_->[0], $_->[2]) for @t;
  for my $q (@w) { my ($ax, $az, $bx, $bz, $nx, $nz) = @$q;
    for my $p ([$ax, $y0, $az], [$bx, $y0, $bz], [$bx, $y1, $bz], [$ax, $y0, $az], [$bx, $y1, $bz], [$ax, $y1, $az]) { $s .= sprintf("%.3f %.3f %.3f %d 0 %d %.3f %.3f\n", @$p, $nx, $nz, $p->[0] + $p->[2], $p->[1]); } }
  return $s; }
my $made = 0;
for (my $i = 0; $made < $n; ++$i) {
  my ($x, $z) = ((h(2 * $i + 1) - 0.5) * $km * 1000, (h(2 * $i + 2) - 0.5) * $km * 1000);
  if (defined $ring0) { my ($r, $a) = (($ring0 + ($km - $ring0) * h(2 * $i + 1)) * 1000, 6.2831853 * h(2 * $i + 2)); ($x, $z) = ($r * cos($a), $r * sin($a)); }
  next if abs($x - 1300) < 3000 && abs($z) < 6000;                       # (home's places)
  my $id = sprintf("bench_%05d", $made); my $d = "$out/$id"; make_path($d);
  my $y = defined $yy ? $yy : 300;      # (in the air over whatever ground is there: what is measured is the loader, not the view)
  open my $f, ">", "$d/place.pkg" or die; print $f "vibe-place 2\nid $id\nversion 1\nplaces $id.places\ncol $id.col\n";
  print $f "stream far far.mesh read 2500 free 3000\nstream main main.mesh read 400 free 520\nlevel near in 300 out 360 draw main:*\nlevel far draw far:*\n";
  printf $f "material m%d %d %.2f %.2f %.2f\n", $_, -1, 0.3 + 0.05 * $_, 0.4, 0.5 for 0 .. 11; close $f;
  open $f, ">", "$d/$id.places" or die; printf $f "place %s\n  order %d\n  shape rect %.1f %.1f %.1f %.1f\n  clear rocks 4\n  at %.1f %.1f %.1f\n  ground sink 0.02 feather -2 -1\n", $id, 100000 + $made, $x - 30, $z - 30, $x + 30, $z + 30, $x, $y, $z; close $f;
  open $f, ">", "$d/$id.col" or die;
  printf $f "box %.2f 0 %.2f %.2f 3 %.2f\n", -28 + 1.4 * $_, -20, -27 + 1.4 * $_, 20 for 0 .. 39;
  printf $f "light %.1f 6 %.1f\n", -20 + 10 * $_, -25 for 0 .. 4;
  print $f "shelter -10 -10 10 10 6 2\npad -28 -28 28 28 0.05 0.05\nnograss -30 -30 30 30\n"; close $f;
  open $f, ">", "$d/far.mesh" or die; print $f box_mesh("far.m0", -25, 0, -18, 25, 8, 18, 1); close $f;
  open $f, ">", "$d/main.mesh" or die; print $f box_mesh("s.m$_", -25 + 8 * $_, 0, -18, -19 + 8 * $_, 8, 18, 2) for 0 .. 5; close $f;
  ++$made;
}
print "$made packages in $out\n";
