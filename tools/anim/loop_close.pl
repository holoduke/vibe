#!/usr/bin/perl
# loop_close.pl [--frames=N] <in.bvh> <out.bvh>  - make a take that is played as a loop end where it starts
# (docs/animation/actions.md "The bar clips"). Every joint's rotation (and the root's position) over the last
# N frames (default 45) is turned, a little more each frame, by what still separates the last frame from the
# first: the last frame IS the first afterwards, and the seam is spread over 1.5 s instead of a jump.
# Any BVH whose rotation channels are Euler angles in degrees (the 22-joint SMPL-H BVH the cook's --actions
# path reads: Zrotation Yrotation Xrotation); the hierarchy is copied as it is.
use strict; use warnings;
my $N = 45;
if (@ARGV && $ARGV[0] =~ /^--frames=(\d+)/) { $N = $1; shift @ARGV; }
my ($in, $out) = @ARGV; die "usage: loop_close.pl [--frames=N] <in.bvh> <out.bvh>\n" unless $out;
my $D = 3.14159265358979 / 180;
sub mul { my ($a,$b)=@_; my @c; for my $i (0..2) { for my $j (0..2) { $c[$i*3+$j] = $a->[$i*3]*$b->[$j] + $a->[$i*3+1]*$b->[3+$j] + $a->[$i*3+2]*$b->[6+$j]; } } return \@c; }
sub rx { my $t=$_[0]*$D; my ($c,$s)=(cos $t, sin $t); [1,0,0, 0,$c,-$s, 0,$s,$c] }
sub ry { my $t=$_[0]*$D; my ($c,$s)=(cos $t, sin $t); [$c,0,$s, 0,1,0, -$s,0,$c] }
sub rz { my $t=$_[0]*$D; my ($c,$s)=(cos $t, sin $t); [$c,-$s,0, $s,$c,0, 0,0,1] }
my %rotf = (Xrotation => \&rx, Yrotation => \&ry, Zrotation => \&rz);
# quaternions (w, x, y, z)
sub m2q {
    my ($m) = @_; my $tr = $m->[0] + $m->[4] + $m->[8]; my @q;
    if ($tr > 0) { my $s = sqrt($tr + 1) * 2; @q = (0.25 * $s, ($m->[7] - $m->[5]) / $s, ($m->[2] - $m->[6]) / $s, ($m->[3] - $m->[1]) / $s); }
    elsif ($m->[0] > $m->[4] && $m->[0] > $m->[8]) { my $s = sqrt(1 + $m->[0] - $m->[4] - $m->[8]) * 2; @q = (($m->[7] - $m->[5]) / $s, 0.25 * $s, ($m->[1] + $m->[3]) / $s, ($m->[2] + $m->[6]) / $s); }
    elsif ($m->[4] > $m->[8]) { my $s = sqrt(1 + $m->[4] - $m->[0] - $m->[8]) * 2; @q = (($m->[2] - $m->[6]) / $s, ($m->[1] + $m->[3]) / $s, 0.25 * $s, ($m->[5] + $m->[7]) / $s); }
    else { my $s = sqrt(1 + $m->[8] - $m->[0] - $m->[4]) * 2; @q = (($m->[3] - $m->[1]) / $s, ($m->[2] + $m->[6]) / $s, ($m->[5] + $m->[7]) / $s, 0.25 * $s); }
    return \@q;
}
sub q2m { my ($w,$x,$y,$z) = @{$_[0]}; return [1-2*($y*$y+$z*$z), 2*($x*$y-$z*$w), 2*($x*$z+$y*$w), 2*($x*$y+$z*$w), 1-2*($x*$x+$z*$z), 2*($y*$z-$x*$w), 2*($x*$z-$y*$w), 2*($y*$z+$x*$w), 1-2*($x*$x+$y*$y)]; }
sub qmul { my ($a,$b)=@_; return [ $a->[0]*$b->[0]-$a->[1]*$b->[1]-$a->[2]*$b->[2]-$a->[3]*$b->[3], $a->[0]*$b->[1]+$a->[1]*$b->[0]+$a->[2]*$b->[3]-$a->[3]*$b->[2], $a->[0]*$b->[2]-$a->[1]*$b->[3]+$a->[2]*$b->[0]+$a->[3]*$b->[1], $a->[0]*$b->[3]+$a->[1]*$b->[2]-$a->[2]*$b->[1]+$a->[3]*$b->[0] ]; }
sub qinv { my ($q)=@_; return [ $q->[0], -$q->[1], -$q->[2], -$q->[3] ]; }
sub qpow { # the rotation q turned only a fraction t of the way (shortest arc)
    my ($q, $t) = @_; my @q = @$q; @q = map { -$_ } @q if $q[0] < 0;
    my $w = $q[0] > 1 ? 1 : $q[0]; my $a = atan2(sqrt(1 - $w*$w), $w); my $s = sin($a);
    return [1, 0, 0, 0] if abs($s) < 1e-9;
    my $k = sin($a * $t) / $s; return [ cos($a * $t), $q[1] * $k, $q[2] * $k, $q[3] * $k ];
}
sub euler { # R -> the channels' angles (degrees), for the orders R = R1 R2 R3 the file uses
    my ($m, $order) = @_;
    my %ix = (X => 0, Y => 1, Z => 2);
    my ($i, $j, $k) = map { $ix{$_} } @$order;
    my $sgn = (($j - $i + 3) % 3 == 1) ? 1 : -1;       # (an even permutation of XYZ or not)
    my $e = sub { $m->[$_[0] * 3 + $_[1]] };
    my $b = asin_($sgn * $e->($i, $k));
    my $a = atan2(-$sgn * $e->($j, $k), $e->($k, $k));
    my $c = atan2(-$sgn * $e->($i, $j), $e->($i, $i));
    return ($a / $D, $b / $D, $c / $D);
}
sub asin_ { my $x = $_[0]; $x = 1 if $x > 1; $x = -1 if $x < -1; return atan2($x, sqrt(1 - $x*$x)); }

open(my $fh, '<', $in) or die "$in: $!"; my $text = do { local $/; <$fh> }; close $fh;
my ($hier, $motion) = split /^MOTION\s*$/m, $text, 2;
my @chan; for my $line (split /\n/, $hier) { push @chan, [split /\s+/, $1] if $line =~ /^\s*CHANNELS\s+\d+\s+(.*?)\s*$/; }
my @lines = split /\n/, $motion;
my @head = grep { !/^\s*-?[\d.]/ } @lines; my @rows = map { [split ' ', $_] } grep { /^\s*-?[\d.]/ } @lines;
my $T = @rows; $N = $T - 1 if $N > $T - 1;
my $c = 0;
for my $ch (@chan) {
    my @pos = grep { $ch->[$_] =~ /position$/ } 0..$#$ch; my @rot = grep { $ch->[$_] =~ /rotation$/ } 0..$#$ch;
    die "rotation order of 3 channels expected\n" if @rot && @rot != 3;
    for my $p (@pos) {      # positions: the gap shared out linearly
        my $gap = $rows[0][$c + $p] - $rows[$T-1][$c + $p];
        for my $u (0..$N-1) { my $t = $T - $N + $u; my $w = ($u + 1) / $N; $w = $w * $w * (3 - 2 * $w); $rows[$t][$c + $p] += $gap * $w; }
    }
    if (@rot) {
        my @order = map { substr($ch->[$_], 0, 1) } @rot;
        my $mat = sub { my $r = $_[0]; my $m = [1,0,0, 0,1,0, 0,0,1]; $m = mul($m, $rotf{$ch->[$_]}->($r->[$c + $_])) for @rot; return $m; };
        my $q0 = m2q($mat->($rows[0])); my $qe = m2q($mat->($rows[$T-1]));
        my $gap = qmul($q0, qinv($qe));         # (turns the last frame's rotation into the first's: q0 = gap * qe)
        for my $u (0..$N-1) {
            my $t = $T - $N + $u; my $w = ($u + 1) / $N; $w = $w * $w * (3 - 2 * $w);
            my $q = qmul(qpow($gap, $w), m2q($mat->($rows[$t])));
            my @ang = euler(q2m($q), \@order);
            $rows[$t][$c + $rot[$_]] = sprintf('%.6f', $ang[$_]) for 0..2;
        }
    }
    $c += @$ch;
}
open(my $oh, '>', $out) or die "$out: $!";
print $oh $hier, "MOTION\n", join("\n", grep { /\S/ } @head), "\n";
print $oh join(' ', @$_), "\n" for @rows;
close $oh;
