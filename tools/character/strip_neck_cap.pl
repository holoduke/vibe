#!/usr/bin/perl
# strip_neck_cap.pl <file.qchar> ...   (2026-12-06)
# Takes the "neck cap" out of people_body_*.qchar files written before make_people.py stopped
# adding it there: a flat disc of 21 vertices / 20 triangles at the base of the neck, the last
# thing in the file. It closes the collar for the player's own view down (soldier_fp keeps it);
# on everybody else the head's mesh closes the neck, and the disc (16 x 20 cm) stood out of a
# bare neck as a plate. A file without the disc is left alone.
use strict; use warnings;
for my $f (@ARGV) {
    open(my $h, '<:raw', $f) or die "$f: $!"; local $/; my $b = <$h>; close $h;
    die "$f: not a QCH1 file" unless substr($b, 0, 4) eq 'QCH1';
    my ($nb, $nv, $ni) = unpack('V3', substr($b, 4, 12));
    my $vo = 16 + $nb * 60; my $io = $vo + $nv * 40;
    next if $nv < 21 || $ni < 60;
    # the disc: 21 vertices with normal (0, 1, 0), all on one bone; its 20 triangles use only them
    my $ok = 1; my $bone;
    for my $k ($nv - 21 .. $nv - 1) {
        my @n = unpack('f<3', substr($b, $vo + $k * 40 + 12, 12));
        my @w = unpack('C8', substr($b, $vo + $k * 40 + 32, 8));
        $bone //= $w[0];
        $ok = 0 unless abs($n[0]) < 1e-6 && abs($n[1] - 1) < 1e-6 && abs($n[2]) < 1e-6 && $w[4] == 255 && $w[0] == $bone;
    }
    my @tail = unpack('V60', substr($b, $io + ($ni - 60) * 4, 240));
    $ok = 0 if grep { $_ < $nv - 21 } @tail;
    my @rest = unpack('V*', substr($b, $io, ($ni - 60) * 4));
    $ok = 0 if grep { $_ >= $nv - 21 } @rest;
    unless ($ok) { print "$f: no neck cap\n"; next; }
    my $out = 'QCH1' . pack('V3', $nb, $nv - 21, $ni - 60) . substr($b, 16, $nb * 60 + ($nv - 21) * 40) . substr($b, $io, ($ni - 60) * 4);
    open($h, '>:raw', $f) or die "$f: $!"; print $h $out; close $h;
    print "$f: neck cap taken out\n";
}
