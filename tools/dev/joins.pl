#!/usr/bin/perl
# joins.pl [--against <table.md>] <log> [<log> ...]  - the road joins' table from the "[join] shot" lines of the
# runs (tools/dev/joins.sh). With --against <the table of an earlier pass> that pass's verdict is put beside.
#
# A cell, per light: "L+12 H3 S+9 D-30"
#   L  the level: side B's brightness against side A's in per cent of linear luminance, patches 1 m either side of
#      the seam; the worse of the two views ALONG the seam (l3, l8: both patches at one distance and one angle from
#      the eye - the views across the seam see side B further off and flatter, where asphalt mirrors more of the sky)
#   H  the difference in hue of the same patches, per cent
#   S  the step: the greatest jump in brightness at a line within 0.6 m of the seam (30 cm against 30 cm), per cent;
#      the worse of the two near views that see both sides alike (l3, top)
#   D  the line: the darkest (-) or brightest (+) 10 cm stripe there against what lies either side of it, per cent
# Tolerance (engine/road_joins.h): L 4, H 3, S 5, D 8 - or, where that is more, 1.3 x what the `control` row has in
# that light: a seam that is none, in the middle of a lane - what the road's own cracks and wear and the method
# itself give (a road's surface is not one flat grey; a join is right when it shows no more than the road does).
# "dark": under 3/255.
use strict;
my ($against, @logs);
while (@ARGV) { my $a = shift @ARGV; if ($a eq "--against") { $against = shift @ARGV; } else { push @logs, $a; } }
my (%d, @order, %who, %sun, %seen);
for my $f (@logs) {
    open(my $h, "<", $f) or next;
    while (<$h>) {
        if (/\[join\] table (\S+)\s+at \(([^)]*)\) across \(([^)]*)\)\s+A (.*?) \| B (\S+)/) { $who{$1} = "$4 / $5"; push @order, $1 unless $seen{$1}++; }
        next unless /\[join\] shot (\S+) (\S+) (\S+) \| A (\S+) (\S+) (\S+) sd (\S+) n (\d+) \| B (\S+) (\S+) (\S+) sd (\S+) n (\d+) \| dlum (\S+) dhue (\S+) step (\S+) line (\S+) pn (\d+) \| sun (\S+)/;
        $d{$1}{$2}{$3} = { a => [$4, $5, $6], sa => $7, na => $8, b => [$9, $10, $11], sb => $12, nb => $13, lum => $14, hue => $15, step => $16, line => $17, pn => $18 };
        $sun{$2} = $19;
        push @order, $1 unless $seen{$1}++;
    }
    close $h;
}
my %old;
if ($against && open(my $h, "<", $against)) { while (<$h>) { $old{$1} = $2 if /^\| (\S+) \|.*\| ([^|]+) \|\s*$/; } close $h; }
my @lights = grep { exists $sun{$_} } qw(noon low night wet);
sub is_dark { my $s = shift; my $ma = (sort { $b <=> $a } @{ $s->{a} })[0]; my $mb = (sort { $b <=> $a } @{ $s->{b} })[0]; return $ma < 3 && $mb < 3; }
sub cell {
    my ($j, $l) = @_;
    my ($lv, $hue, $st, $ln, $any, $dark) = (0, 0, 0, 0, 0, 0);
    for my $v ("l3", "l8") {
        my $s = $d{$j}{$l}{$v} or next;
        next if $s->{na} < 8 || $s->{nb} < 8;
        if (is_dark($s)) { $dark = 1; next; }
        $any = 1;
        $lv = $s->{lum} if abs($s->{lum}) > abs($lv);
        $hue = $s->{hue} if $s->{hue} > $hue;
    }
    for my $v ("l3", "top") {
        my $s = $d{$j}{$l}{$v} or next;
        next if $s->{pn} < 40 || is_dark($s);
        $any = 1;
        $st = $s->{step} if abs($s->{step}) > abs($st);
        $ln = $s->{line} if abs($s->{line}) > abs($ln);
    }
    return ($dark ? "dark" : "-", ()) unless $any;
    return (sprintf("L%+.0f H%.0f S%+.0f D%+.0f", $lv, $hue, $st, $ln), $lv, $hue, $st, $ln);
}
print "| join | sides A / B | " . join(" | ", @lights) . " | grain A / B | verdict |" . ($against ? " before |" : "") . "\n";
print "|---|---|" . ("---|" x (@lights + 2)) . ($against ? "---|" : "") . "\n";
my ($ok, $bad) = (0, 0);
for my $j (@order) {
    next unless $d{$j};
    my (@c, @why);
    for my $l (@lights) {
        my ($t, @m) = cell($j, $l);
        push @c, $t;
        next unless @m;
        my ($ct, @cm) = cell("control", $l);
        @cm = (0, 0, 0, 0) unless @cm;
        my @tol = (4.0, 3.0, 5.0, 8.0); my @nm = ("level", "hue", "step", "line"); my @w;
        for my $i (0 .. 3) { my $lim = $tol[$i]; $lim = 1.3 * abs($cm[$i]) if 1.3 * abs($cm[$i]) > $lim; push @w, sprintf("%s %+.0f", $nm[$i], $m[$i]) if abs($m[$i]) > $lim; }
        push @why, "$l " . join(" ", @w) if @w;
    }
    my $n = $d{$j}{noon}{l3} // $d{$j}{$lights[0]}{l3};
    my $g = $n ? sprintf("%.0f / %.0f", $n->{sa}, $n->{sb}) : "-";
    my $v = @why ? "OUT: " . join("; ", @why) : "within";
    if ($j ne "control") { if (@why) { $bad++; } else { $ok++; } }
    print "| $j | " . ($who{$j} // "") . " | " . join(" | ", @c) . " | $g | $v |" . ($against ? " " . ($old{$j} // "-") . " |" : "") . "\n";
}
print "\n$ok joins within tolerance, $bad out (L 4 %, H 3 %, S 5 %, D 8 %, or 1.3 x the control's). The sun's height: " . join(", ", map { "$_ " . $sun{$_} . " deg" } @lights) . ".\n";
