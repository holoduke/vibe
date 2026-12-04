# sweep_table.pl <log> : a VIBE_PROF_SWEEP run's log as a table - each step's GPU pass sum, its difference
# from the first step ("base"), and the passes that moved by 0.08 ms or more.
# (gfx_quality.cpp prof_sweep_tick writes "[prof] <label> | frame .. ms" and then the step's gpu-passes line.)
# Two runs of the same step differ by 0.1 - 0.3 ms in the sum: compare "base" with "base again" first.
use strict;
my (%base, $label, $bs);
open(my $h, '<', $ARGV[0]) or die "cannot read $ARGV[0]";
while (<$h>) {
    if (/\[prof\] (.*?) \| frame/) { $label = $1; next; }
    next unless defined $label && /gpu-passes (.*) \| sum=([\d.]+)/;
    my ($l, $sum) = ($1, $2);
    my %p = $l =~ /(\S+)=([\d.]+)/g;
    if (!%base) {
        %base = %p; $bs = $sum;
        printf "%-52s %6.2f\n", $label, $sum;
    } else {
        my @d;
        for my $k (sort keys %{{ %p, %base }}) {
            my $x = ($p{$k} // 0) - ($base{$k} // 0);
            push @d, sprintf("%s %+.2f", $k, $x) if abs($x) >= 0.08;
        }
        printf "%-52s %6.2f %+6.2f  %s\n", $label, $sum, $sum - $bs, join(', ', @d);
    }
    undef $label;
}
