#!/usr/bin/perl
# session.pl <vibe.log> : what the log of a PLAYED session says (2026-12-12, docs/ARCHITECTURE.md "Frame time and memory round").
#
#   perl tools/perf/session.pl vibe.log          (also vibe.log.prev, vibe.log.prev2: the two sessions before)
#
# Frame time (the [cpu] avg lines, 300 frames each), the GPU passes (gpu-passes lines, one a second), the hitch frames by
# their largest named section, how long the once-a-second block of log lines took (player pos .. gpu-passes: three writes -
# over a millisecond means the log's writer waited for something, as the console did until 2026-12-12), memory lines.
# These lines are always written, so every session of the owner is a measurement at his settings and size.
use strict; use warnings;
open(my $f, "<", $ARGV[0]) or die "usage: session.pl <vibe.log>
"; my @l = <$f>; close $f; s/?
$// for @l;
sub med { my @s = sort { $a <=> $b } @_; return @s ? $s[int(@s / 2)] : 0; }
sub pct { my ($p, @v) = @_; my @s = sort { $a <=> $b } @v; return @s ? $s[int($#s * $p)] : 0; }
my (@avg, %cpu, %p, @sum, @fps);
for (@l) {
  if (/\[cpu\] avg frame ([\d.]+) ms \| (.*)/) { push @avg, $1; my $r = $2; while ($r =~ /([a-z+ :-]+?) ([\d.]+)(,|$)/g) { my ($k, $v) = ($1, $2); $k =~ s/^\s+|draw: //g; push @{$cpu{$k}}, $v; } }
  if (/ gpu-passes (.*)\| sum=([\d.]+)/) { push @sum, $2; my $r = $1; while ($r =~ /([a-z_0-9]+)=([\d.]+)/g) { push @{$p{$1}}, $2; } }
  if (/player pos=.* fps=([\d.]+)/) { push @fps, $1; }
}
my ($first) = $l[0] =~ /^(\S+)/; my ($last) = $l[-1] =~ /^(\S+)/;
my @sw = grep { /swapchain: / } @l; my @re = grep { /render_extent: / } @l;
print "session $first .. $last; ", ($sw[-1] =~ /(swapchain: \S+)/)[0], "; ", ($re[-1] =~ /(render_extent: \S+)/)[0], "\n";
printf "frame time, means of 300 frames (%d of them): median %.2f ms, p90 %.2f, p99 %.2f, worst %.2f\n", scalar(@avg), med(@avg), pct(0.9, @avg), pct(0.99, @avg), pct(1.0, @avg) if @avg;
printf "  cpu split (medians): %s\n", join(', ', map { sprintf "%s %.2f", $_, med(@{$cpu{$_}}) } sort { med(@{$cpu{$b}}) <=> med(@{$cpu{$a}}) } keys %cpu) if %cpu;
printf "fps shown in the once-a-second line: median %.0f, p10 %.0f, p1 %.0f (%d s)\n", med(@fps), pct(0.1, @fps), pct(0.01, @fps), scalar(@fps) if @fps;
if (@sum) {
  printf "gpu passes sum (%d lines): median %.2f ms, p90 %.2f, p99 %.2f\n", scalar(@sum), med(@sum), pct(0.9, @sum), pct(0.99, @sum);
  my %m = map { $_ => med(@{$p{$_}}) * @{$p{$_}} / @sum } keys %p;      # (a pass that is not in every line counts for its share)
  my @k = sort { $m{$b} <=> $m{$a} } keys %m;
  printf "  largest (median x share of lines): %s\n", join(' ', map { sprintf "%s=%.2f", $_, $m{$_} } @k[0 .. ($#k < 13 ? $#k : 13)]);
}
my $nh = grep { /\[hitch\] #/ } @l; printf "hitch frames: %d\n", $nh;
for (grep { /\[vram\] \d+ MB in use|\[boot\].*(first frame|everything loaded)/ } @l) { s/^\S+ \S+\s+//; print "  $_
"; }
# the once-a-second block's own time, and the hitch frames by section (8 ms and more)
sub tms { my ($h, $m, $s) = $_[0] =~ /^(\d+):(\d+):([\d.]+)/ or return undef; return ($h * 3600 + $m * 60 + $s) * 1000; }
my (@blk, $t0, %hn, %hs, %hm, $chain, $prev_h);
for (@l) {
  if (/ INFO  player pos=/) { $t0 = tms($_); }
  elsif (/ INFO  gpu-passes / && defined $t0) { my $t = tms($_); push @blk, $t - $t0 if defined $t && $t >= $t0; undef $t0; }
  if (/\[hitch\] #(\d+) frame [\d.]+ ms: (.*)/) {
    my ($n, $r) = ($1, $2); $r =~ s/ \(unaccounted ([\d.]+)\)/, unaccounted $1/;
    for (split /, /, $r) { if (/^(.+) ([\d.]+)$/ && $2 >= 8) { $hn{$1}++; $hs{$1} += $2; $hm{$1} = $2 if $2 > ($hm{$1} // 0); } }
    ++$chain if defined $prev_h && $n == $prev_h + 1; $prev_h = $n;
  }
}
if (@blk) { my $s = 0; $s += $_ for @blk; printf "the once-a-second log lines (%d blocks) took: median %.1f ms, mean %.1f, p90 %.1f, p99 %.1f, worst %.1f; over 8 ms: %d\n", scalar(@blk), med(@blk), $s / @blk, pct(0.9, @blk), pct(0.99, @blk), pct(1.0, @blk), scalar(grep { $_ > 8 } @blk); }
printf "hitch frames right after another hitch frame: %d\n", $chain // 0;
for (grep { defined } (sort { $hs{$b} <=> $hs{$a} } keys %hs)[0 .. 11]) { printf "  %-20s %4d frames, %7.0f ms in all, worst %.0f ms\n", $_, $hn{$_}, $hs{$_}, $hm{$_}; }
