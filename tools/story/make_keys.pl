#!/usr/bin/perl
# make_keys.pl - the typewriter keys of the intro's title (assets/story/intro.seq `card ... typed`), synthesised:
# soft mechanical key clicks, four of them, and the space bar. No recordings, no sound library: each is made here from
# filtered noise and damped sines and written as a 48 kHz mono 16-bit WAV.
#   perl tools/story/make_keys.pl            -> assets/story/keys/key_1.wav .. key_4.wav, space.wav
#
# A KEY: the keycap hitting the bottom (a short burst of noise, band-passed round 2 - 5 kHz, gone in ~4 ms), the
# plastic's ring (a damped sine of 1.6 - 3.2 kHz, ~6 ms), the board's thump under it (a damped sine of 170 - 320 Hz,
# ~14 ms) and, 8 - 14 ms on, the spring's softer second tick. Soft: the noise is low-passed, nothing sharper than a
# quiet office keyboard. THE SPACE BAR: lower and longer - its wide cap rattles on the stabiliser wire (two ticks
# 5 ms apart), a thump of ~120 Hz, ~40 ms. Every file is normalised to -9 dBFS peak; the story plays them at `vol`.
use strict;
use warnings;

my $rate = 48000;
my $out = 'assets/story/keys';
mkdir 'assets/story' unless -d 'assets/story';
mkdir $out unless -d $out;

my $seed = 12345;
sub rnd { $seed = ($seed * 1103515245 + 12345) % 2147483648; return $seed / 2147483648.0; }    # (0..1, repeatable)
sub nz { return 2.0 * rnd() - 1.0; }

# a band-passed noise burst starting at t0 (s): two one-pole filters (high then low), an exponential decay
sub burst {
    my ($buf, $t0, $amp, $hp_hz, $lp_hz, $tau) = @_;
    my ($a_hp, $a_lp) = (exp(-2 * 3.14159265 * $hp_hz / $rate), exp(-2 * 3.14159265 * $lp_hz / $rate));
    my ($lpx, $hpy, $prev, $lp2) = (0, 0, 0, 0);
    my $i0 = int($t0 * $rate);
    for my $i (0 .. int($tau * 6 * $rate)) {
        last if $i0 + $i >= @$buf;
        my $x = nz();
        $hpy = $a_hp * ($hpy + $x - $prev); $prev = $x;                  # high pass
        $lp2 = (1 - $a_lp) * $hpy + $a_lp * $lp2;                         # low pass
        my $env = exp(-$i / ($tau * $rate)) * (1 - exp(-$i / (0.00015 * $rate)));
        $buf->[$i0 + $i] += $amp * $lp2 * $env;
    }
}
# a damped sine at t0
sub ring {
    my ($buf, $t0, $amp, $hz, $tau) = @_;
    my $i0 = int($t0 * $rate);
    my $ph = rnd() * 6.28;
    for my $i (0 .. int($tau * 6 * $rate)) {
        last if $i0 + $i >= @$buf;
        my $env = exp(-$i / ($tau * $rate)) * (1 - exp(-$i / (0.0003 * $rate)));
        $buf->[$i0 + $i] += $amp * sin($ph + 2 * 3.14159265 * $hz * $i / $rate) * $env;
    }
}
sub write_wav {
    my ($file, $buf) = @_;
    my $peak = 1e-9;
    for (@$buf) { $peak = abs($_) if abs($_) > $peak; }
    my $g = 10 ** (-9 / 20) / $peak;
    my $n = @$buf;
    # a 2 ms fade at the end (no click when it stops)
    my $fade = int(0.002 * $rate);
    for my $i (0 .. $fade - 1) { $buf->[$n - 1 - $i] *= $i / $fade; }
    open my $h, '>:raw', $file or die "$file: $!";
    print $h 'RIFF', pack('V', 36 + 2 * $n), 'WAVE', 'fmt ', pack('VvvVVvv', 16, 1, 1, $rate, 2 * $rate, 2, 16), 'data', pack('V', 2 * $n);
    print $h pack('s<*', map { my $v = int($_ * $g * 32767); $v > 32767 ? 32767 : $v < -32768 ? -32768 : $v } @$buf);
    close $h;
    printf "%s: %.0f ms\n", $file, 1000 * $n / $rate;
}

for my $k (1 .. 4) {
    my @b = (0) x int(0.12 * $rate);
    my $t = 0.002;
    burst(\@b, $t, 1.0, 1800 + 500 * rnd(), 4200 + 1500 * rnd(), 0.0009 + 0.0006 * rnd());     # the cap bottoming
    ring(\@b, $t, 0.30 + 0.10 * rnd(), 1600 + 1600 * rnd(), 0.0045 + 0.002 * rnd());            # the plastic
    ring(\@b, $t + 0.0005, 0.55 + 0.15 * rnd(), 170 + 150 * rnd(), 0.010 + 0.006 * rnd());      # the board
    my $t2 = $t + 0.008 + 0.006 * rnd();
    burst(\@b, $t2, 0.35 + 0.15 * rnd(), 2500, 5000, 0.0006);                                 # the spring's tick
    ring(\@b, $t2, 0.10, 2200 + 800 * rnd(), 0.003);
    write_wav("$out/key_$k.wav", \@b);
}
{
    my @b = (0) x int(0.16 * $rate);
    burst(\@b, 0.002, 0.9, 900, 3200, 0.0016);                    # the wide cap
    burst(\@b, 0.007, 0.6, 1200, 3600, 0.0012);                   # ... its stabiliser's rattle
    ring(\@b, 0.002, 0.25, 1150, 0.008);
    ring(\@b, 0.0025, 0.85, 118, 0.030);                          # the deep thump
    ring(\@b, 0.0025, 0.30, 260, 0.016);
    burst(\@b, 0.019, 0.25, 2000, 4500, 0.0008);                  # the spring
    write_wav("$out/space.wav", \@b);
}
