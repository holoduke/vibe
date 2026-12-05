#!/usr/bin/perl
# car_truth.pl <sender.log> <receiver.log> [min m/s = 20]
# How far a remote car is shown from where it really is (docs/ARCHITECTURE.md "Remote cars: where they really are").
# A player on foot is "car" 900 (multiplayer.cpp: the sender's TX, the receiver's SH): give a min speed of 5 for a sprint.
# Both copies run with VIBE_LOG_CAR_TRUTH=1 on ONE PC: the sender logs "[cartruth] TX <ms> <car> x y z speed" every
# frame, the receiver "[cartruth] SH <ms> <car> x y z speed extrapolated ahead_ms" - both on the PC's steady clock.
# For each shown frame: the sender's true place at that moment (between its two frames around it), the distance,
# and that distance in milliseconds of travel at the car's speed. Prints count, mean, median, 95th percentile, worst.
use strict; use warnings;
my ($tx_log, $sh_log, $min_v) = @ARGV;
die "usage: car_truth.pl <sender.log> <receiver.log> [min m/s]\n" unless $sh_log;
$min_v = 20 unless defined $min_v;
my %tx;
open(my $f, '<', $tx_log) or die "$tx_log: $!\n";
while (<$f>) {
    next unless /\[cartruth\] TX (\S+) (\d+) (\S+) (\S+) (\S+) (\S+)/;
    push @{ $tx{$2} }, [ $1, $3, $4, $5, $6 ];
}
close $f;
my (@err, @ms, $ext, $n);
$ext = 0; $n = 0;
open(my $g, '<', $sh_log) or die "$sh_log: $!\n";
while (<$g>) {
    next unless /\[cartruth\] SH (\S+) (\d+) (\S+) (\S+) (\S+) (\S+) (\d+)/;
    my ($t, $car, $x, $y, $z, $v, $ex) = ($1, $2, $3, $4, $5, $6, $7);
    my $T = $tx{$car} or next;
    next if $t < $T->[0][0] || $t > $T->[-1][0];
    my ($lo, $hi) = (0, $#$T);
    while ($hi - $lo > 1) { my $m = int(($lo + $hi) / 2); if ($T->[$m][0] <= $t) { $lo = $m } else { $hi = $m } }
    my ($a, $b) = ($T->[$lo], $T->[$hi]);
    next if $b->[0] - $a->[0] > 100;                       # (a gap in the sender's frames: no truth there)
    next if $a->[4] < $min_v;
    my $k = ($b->[0] > $a->[0]) ? ($t - $a->[0]) / ($b->[0] - $a->[0]) : 0;
    my @p = map { $a->[$_] + ($b->[$_] - $a->[$_]) * $k } (1, 2, 3);
    my $d = sqrt(($x - $p[0]) ** 2 + ($y - $p[1]) ** 2 + ($z - $p[2]) ** 2);
    push @err, $d; push @ms, $d / $a->[4] * 1000.0;
    $ext += $ex; ++$n;
}
close $g;
die "no shown frames at $min_v m/s or more with a truth around them\n" unless $n;
my @s = sort { $a <=> $b } @err; my @sm = sort { $a <=> $b } @ms;
my $mean = 0; $mean += $_ for @err; $mean /= $n;
my $mm = 0; $mm += $_ for @ms; $mm /= $n;
printf "frames %d (at %.0f m/s or more), extrapolated %.0f %%\n", $n, $min_v, 100.0 * $ext / $n;
printf "off by: mean %.2f m, median %.2f, 95%% %.2f, worst %.2f\n", $mean, $s[int($n / 2)], $s[int($n * 0.95)], $s[-1];
printf "in time of travel: mean %.0f ms, median %.0f, 95%% %.0f, worst %.0f\n", $mm, $sm[int($n / 2)], $sm[int($n * 0.95)], $sm[-1];
