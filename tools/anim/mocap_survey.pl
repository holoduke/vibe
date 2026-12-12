#!/usr/bin/perl
# mocap_survey.pl <a.bvh> [<b.bvh> ...]  - a quick survey of locomotion takes from the hips' path alone (2026-12-12, agent
# "locodata"; docs/animation/locomotion_data.md). Any BVH whose root-most moving joint is "Hips" with position and rotation
# channels in centimetres, Y up. One tab-separated line per file:
#   frames fps secs     the take's length
#   dist m_s            metres the hips travel on the ground and that over the take's time
#   mid p90             the median and the 90th percentile of the hips' ground speed (m/s, 0.5 s windows)
#   start end           the mean ground speed over the first / the last 0.5 s: a start begins near 0, a stop ends near 0
#   fwd side back       per cent of the moving frames (over 0.3 m/s) that travel forward / sideways / backward of the facing
#                       (the facing: the hips' left-right line turned a quarter; the hips' own axes must have -Y to the left,
#                       as in the takes it was written for - check one plain forward walk: fwd near 100)
#   turn                degrees the facing turns over the take (+ = to the left), yaw_max the fastest turn (deg/s)
use strict; use warnings;
my $PI = 4 * atan2(1, 1);
sub rz { my ($c, $s) = (cos $_[0], sin $_[0]); [[$c, -$s, 0], [$s, $c, 0], [0, 0, 1]] }
sub rx { my ($c, $s) = (cos $_[0], sin $_[0]); [[1, 0, 0], [0, $c, -$s], [0, $s, $c]] }
sub ry { my ($c, $s) = (cos $_[0], sin $_[0]); [[$c, 0, $s], [0, 1, 0], [-$s, 0, $c]] }
sub mm { my ($A, $B) = @_; my $C; for my $i (0 .. 2) { for my $j (0 .. 2) { my $t = 0; $t += $A->[$i][$_] * $B->[$_][$j] for 0 .. 2; $C->[$i][$j] = $t } } $C }
sub mv { my ($A, $v) = @_; [ map { $A->[$_][0] * $v->[0] + $A->[$_][1] * $v->[1] + $A->[$_][2] * $v->[2] } 0 .. 2 ] }
sub wrap { my $a = shift; $a -= 2 * $PI while $a > $PI; $a += 2 * $PI while $a < -$PI; $a }
print join("\t", qw(file frames fps secs dist m_s mid p90 start end fwd side back turn yaw_max)), "\n";
for my $file (@ARGV) {
    open my $fh, '<', $file or do { warn "$file: $!\n"; next };
    my ($col, $hcol, $hord, $ft, $motion, $cur, @rows) = (0, undef, undef, undef, 0, '');
    while (my $l = <$fh>) {
        if (!$motion) {
            if ($l =~ /^\s*(?:ROOT|JOINT)\s+(\S+)/) { $cur = $1 }
            elsif ($l =~ /CHANNELS\s+(\d+)\s+(.*)/) { my @c = split ' ', $2; ($hcol, $hord) = ($col, [@c]) if $cur eq 'Hips'; $col += $1 }
            elsif ($l =~ /^Frame Time:\s*(\S+)/) { $ft = $1; $motion = 1 }
        } else {
            my @v = split ' ', $l;
            push @rows, [ @v[$hcol .. $hcol + $#$hord] ] if @v && defined $hcol;
        }
    }
    close $fh;
    next unless @rows > 10 && $ft;
    my ($n, $fps) = (scalar @rows, 1 / $ft);
    my (@px, @pz, @fx, @fz);
    for my $r (@rows) {
        my %v; @v{@$hord} = @$r;
        my $R = [[1, 0, 0], [0, 1, 0], [0, 0, 1]];
        for my $c (@$hord) {
            next unless $c =~ /rotation/;
            my $a = $v{$c} * $PI / 180;
            $R = mm($R, $c =~ /^X/ ? rx($a) : $c =~ /^Y/ ? ry($a) : rz($a));
        }
        my $left = mv($R, [0, -1, 0]);
        push @fx, -$left->[2]; push @fz, $left->[0];          # forward = left x up
        push @px, ($v{Xposition} // 0) / 100; push @pz, ($v{Zposition} // 0) / 100;
    }
    my $w = int($fps * 0.25 + 0.5) || 1;
    my ($dist, $fw, $sd, $bk) = (0, 0, 0, 0);
    my (@sp, @yaw);
    for my $i (0 .. $n - 1) {
        my ($a, $b) = ($i - $w < 0 ? 0 : $i - $w, $i + $w > $n - 1 ? $n - 1 : $i + $w);
        my ($dx, $dz) = ($px[$b] - $px[$a], $pz[$b] - $pz[$a]);
        my $s = sqrt($dx * $dx + $dz * $dz) * $fps / ($b - $a);
        push @sp, $s;
        my $fl = sqrt($fx[$i] ** 2 + $fz[$i] ** 2) || 1;
        my ($ux, $uz) = ($fx[$i] / $fl, $fz[$i] / $fl);
        if ($s > 0.3) {
            my ($along, $across) = ($dx * $ux + $dz * $uz, abs($dx * $uz - $dz * $ux));
            if ($across > abs($along)) { $sd++ } elsif ($along > 0) { $fw++ } else { $bk++ }
        }
        push @yaw, atan2($fx[$i], $fz[$i]);
        $dist += sqrt(($px[$i] - $px[$i - 1]) ** 2 + ($pz[$i] - $pz[$i - 1]) ** 2) if $i;
    }
    my $mov = ($fw + $sd + $bk) || 1;
    my @s2 = sort { $a <=> $b } @sp;
    my $k = int($fps * 0.5); $k = $n - 1 if $k >= $n;
    my ($st, $en) = (0, 0);
    $st += $sp[$_] for 0 .. $k;            $st /= $k + 1;
    $en += $sp[$_] for $n - 1 - $k .. $n - 1; $en /= $k + 1;
    my ($turn, $ym) = (0, 0);
    $turn += wrap($yaw[$_] - $yaw[$_ - 1]) for 1 .. $n - 1;
    for my $i ($w .. $n - 1 - $w) { my $r = abs(wrap($yaw[$i + $w] - $yaw[$i - $w])) * $fps / (2 * $w) * 180 / $PI; $ym = $r if $r > $ym }
    (my $short = $file) =~ s{.*[/\\]}{}; $short =~ s/\.bvh$//i;
    printf "%s\t%d\t%.0f\t%.1f\t%.1f\t%.2f\t%.2f\t%.2f\t%.2f\t%.2f\t%.0f\t%.0f\t%.0f\t%.0f\t%.0f\n", $short, $n, $fps, $n / $fps, $dist,
        $dist * $fps / $n, $s2[int($n / 2)], $s2[int($n * 0.9)], $st, $en, 100 * $fw / $mov, 100 * $sd / $mov, 100 * $bk / $mov,
        $turn * 180 / $PI, $ym;
}
