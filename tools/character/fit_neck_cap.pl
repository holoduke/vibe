#!/usr/bin/perl
# fit_neck_cap.pl <soldier_fp*.qchar> ...   (2026-12-06)
# The soldier's neck cap (the last 21 vertices: a disc that closes the collar for the player's
# own view down) was 16.4 x 19.6 cm about the neck joint - the neck there is 18.4 x 11 cm and
# further forward, so the disc stood 7 cm out behind the neck inside the collar (a pale shelf
# seen from behind) and 2 cm out in front. This moves it inside the neck: 17 x 10 cm about
# z = -0.043. make_people.py writes it so now; this is for files written before. Run once.
use strict; use warnings;
my ($RX, $RZ, $ZC) = (0.085, 0.050, -0.043);
for my $f (@ARGV) {
    open(my $h, '<:raw', $f) or die "$f: $!"; local $/; my $b = <$h>; close $h;
    die "$f: not a QCH1 file" unless substr($b, 0, 4) eq 'QCH1';
    my ($nb, $nv, $ni) = unpack('V3', substr($b, 4, 12));
    my $vo = 16 + $nb * 60;
    my @c = unpack('f<3', substr($b, $vo + ($nv - 21) * 40, 12));        # the disc's middle
    my ($ok, $rx, $rz) = (1, 0, 0);
    for my $k ($nv - 21 .. $nv - 1) {
        my @n = unpack('f<3', substr($b, $vo + $k * 40 + 12, 12));
        $ok = 0 unless abs($n[1] - 1) < 1e-6;
        my @p = unpack('f<3', substr($b, $vo + $k * 40, 12));
        $rx = abs($p[0] - $c[0]) if abs($p[0] - $c[0]) > $rx; $rz = abs($p[2] - $c[2]) if abs($p[2] - $c[2]) > $rz;
    }
    unless ($ok && $rx > 0.01 && $rz > 0.01) { print "$f: no neck cap\n"; next; }
    if (abs($rx - $RX) < 1e-4 && abs($rz - $RZ) < 1e-4) { print "$f: fitted already\n"; next; }
    for my $k ($nv - 21 .. $nv - 1) {
        my @p = unpack('f<3', substr($b, $vo + $k * 40, 12));
        $p[0] = $c[0] + ($p[0] - $c[0]) * $RX / $rx; $p[2] = $ZC + ($p[2] - $c[2]) * $RZ / $rz;
        substr($b, $vo + $k * 40, 12) = pack('f<3', @p);
    }
    open($h, '>:raw', $f) or die "$f: $!"; print $h $b; close $h;
    printf "%s: neck cap %.3f x %.3f about z %.3f -> %.3f x %.3f about z %.3f\n", $f, $rx, $rz, $c[2], $RX, $RZ, $ZC;
}
