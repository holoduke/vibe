#!/usr/bin/perl
# soma_to_smplh.pl <in.bvh> <out.bvh>
# A motion on the SOMA skeleton (77 joints, as a text-to-motion model writes it with its standard T-pose as
# the rest pose, centimetres) -> the 22-joint SMPL-H body the cook's `--actions` path reads (smplh_params()
# in anim/offline/retarget.cpp: joint names L_Hip .. R_Wrist, metres, +Y up, +Z forward, +X the body's left).
# The cook works from each joint's rotation in the world against its rest pose and from the rest pose's bone
# directions, so the SOMA joints' world rotations are carried over as they are and the 22-joint rest pose is
# the SOMA rest pose's joint places. Joints left out (Neck2, the fingers, the eyes, the jaw) are folded into
# the next joint kept: Head keeps its world rotation, so the neck's two parts become one.
use strict; use warnings;
my ($in, $out) = @ARGV;
die "usage: soma_to_smplh.pl in.bvh out.bvh\n" unless $in && $out;

# ---- read the BVH ----
open(my $fh, '<', $in) or die "$in: $!";
my $text = do { local $/; <$fh> }; close $fh;
my ($hier, $motion) = split /^MOTION\s*$/m, $text, 2;
my (@name, @parent, @off, @chan, @stack);
my $last = -1; my $endsite = 0;
for my $line (split /\n/, $hier) {
    $line =~ s/^\s+|\s+$//g;
    if ($line =~ /^(ROOT|JOINT)\s+(\S+)/) {
        push @name, $2; push @parent, (@stack ? $stack[-1] : -1); push @off, [0,0,0]; push @chan, [];
        $last = $#name;
    } elsif ($line =~ /^End Site/) { $endsite = 1;
    } elsif ($line eq '{') { push @stack, ($endsite ? -2 : $last);
    } elsif ($line eq '}') { my $p = pop @stack; $endsite = 0 if $p == -2;
    } elsif ($line =~ /^OFFSET\s+(\S+)\s+(\S+)\s+(\S+)/) { $off[$last] = [$1,$2,$3] unless $endsite;
    } elsif ($line =~ /^CHANNELS\s+\d+\s+(.*)/) { $chan[$last] = [split /\s+/, $1];
    }
}
# (an End Site's braces pushed -2: parents above were taken from the stack before it)
my %idx; $idx{$name[$_]} = $_ for 0..$#name;
my @lines = split /\n/, $motion;
my ($frames) = map { /Frames:\s*(\d+)/ ? $1 : () } @lines;
my ($ft) = map { /Frame Time:\s*(\S+)/ ? $1 : () } @lines;
my @data = grep { /^\s*-?[\d.]/ } @lines;
die "no frames\n" unless @data;

# ---- 3x3 matrices as flat arrays, row major ----
sub mul { my ($a,$b)=@_; my @c; for my $i (0..2) { for my $j (0..2) { $c[$i*3+$j] = $a->[$i*3]*$b->[$j] + $a->[$i*3+1]*$b->[3+$j] + $a->[$i*3+2]*$b->[6+$j]; } } return \@c; }
sub tr3 { my ($a)=@_; return [ @$a[0,3,6,1,4,7,2,5,8] ]; }
sub app { my ($a,$v)=@_; return [ map { $a->[$_*3]*$v->[0] + $a->[$_*3+1]*$v->[1] + $a->[$_*3+2]*$v->[2] } 0..2 ]; }
my $D = atan2(1,1) / 45;
sub rx { my $t=$_[0]*$D; my ($c,$s)=(cos $t, sin $t); [1,0,0, 0,$c,-$s, 0,$s,$c] }
sub ry { my $t=$_[0]*$D; my ($c,$s)=(cos $t, sin $t); [$c,0,$s, 0,1,0, -$s,0,$c] }
sub rz { my $t=$_[0]*$D; my ($c,$s)=(cos $t, sin $t); [$c,-$s,0, $s,$c,0, 0,0,1] }
sub euler_zyx {     # R = Rz Ry Rx -> degrees (z, y, x)
    my ($R) = @_;
    my $sy = -$R->[6]; $sy = 1 if $sy > 1; $sy = -1 if $sy < -1;
    my $y = atan2($sy, sqrt(1 - $sy*$sy));
    my ($x, $z);
    if (abs($sy) < 0.99999) { $x = atan2($R->[7], $R->[8]); $z = atan2($R->[3], $R->[0]); }
    else { $x = 0; $z = atan2(-$R->[1], $R->[4]); }
    return ($z/$D, $y/$D, $x/$D);
}

# ---- the map: SMPL-H joint <- SOMA joint, the SMPL-H parent, and what a leaf points at ----
my @out = (
    # name,      soma,           parent,     end-site soma joint (leaves)
    ['Hips',     'Hips',          '',        ''],
    ['L_Hip',    'LeftLeg',       'Hips',    ''], ['L_Knee', 'LeftShin', 'L_Hip', ''], ['L_Ankle', 'LeftFoot', 'L_Knee', ''], ['L_Foot', 'LeftToeBase', 'L_Ankle', 'LeftToeEnd'],
    ['R_Hip',    'RightLeg',      'Hips',    ''], ['R_Knee', 'RightShin', 'R_Hip', ''], ['R_Ankle', 'RightFoot', 'R_Knee', ''], ['R_Foot', 'RightToeBase', 'R_Ankle', 'RightToeEnd'],
    ['Spine1',   'Spine1',        'Hips',    ''], ['Spine2', 'Spine2', 'Spine1', ''], ['Spine3', 'Chest', 'Spine2', ''],
    ['Neck',     'Neck1',         'Spine3',  ''], ['Head', 'Head', 'Neck', 'HeadEnd'],
    ['L_Collar', 'LeftShoulder',  'Spine3',  ''], ['L_Shoulder', 'LeftArm', 'L_Collar', ''], ['L_Elbow', 'LeftForeArm', 'L_Shoulder', ''], ['L_Wrist', 'LeftHand', 'L_Elbow', 'LeftHandMiddle1'],
    ['R_Collar', 'RightShoulder', 'Spine3',  ''], ['R_Shoulder', 'RightArm', 'R_Collar', ''], ['R_Elbow', 'RightForeArm', 'R_Shoulder', ''], ['R_Wrist', 'RightHand', 'R_Elbow', 'RightHandMiddle1'],
);
for my $o (@out) { for my $s ($o->[1], ($o->[3] ? $o->[3] : ())) { die "$in has no joint $s\n" unless exists $idx{$s}; } }
my %oi; $oi{$out[$_][0]} = $_ for 0..$#out;

# ---- the rest pose's joint places (world, cm) ----
my @restp;
for my $j (0..$#name) { my $p = $parent[$j]; $restp[$j] = $p < 0 ? [@{$off[$j]}] : [ map { $restp[$p][$_] + $off[$j][$_] } 0..2 ]; }
my $cm = 0.01;

# ---- write ----
open(my $oh, '>', $out) or die "$out: $!";
print $oh "HIERARCHY\n";
my %kids; for my $k (0..$#out) { push @{$kids{$out[$k][2]}}, $k if $out[$k][2] ne ''; }
my @order;
sub emit {
    my ($k, $depth) = @_;
    my $pad = "\t" x $depth;
    my ($n, $s, $p, $end) = @{$out[$k]};
    push @order, $k;
    my @o = $p eq '' ? (0,0,0) : map { ($restp[$idx{$s}][$_] - $restp[$idx{$out[$oi{$p}][1]}][$_]) * $cm } 0..2;
    printf $oh "%s%s %s\n%s{\n", $pad, ($depth ? 'JOINT' : 'ROOT'), $n, $pad;
    printf $oh "%s\tOFFSET %.6f %.6f %.6f\n", $pad, @o;
    printf $oh "%s\tCHANNELS %s\n", $pad, $depth ? '3 Zrotation Yrotation Xrotation' : '6 Xposition Yposition Zposition Zrotation Yrotation Xrotation';
    emit($_, $depth + 1) for @{$kids{$n} || []};
    if ($end) {
        my @e = map { ($restp[$idx{$end}][$_] - $restp[$idx{$s}][$_]) * $cm } 0..2;
        printf $oh "%s\tEnd Site\n%s\t{\n%s\t\tOFFSET %.6f %.6f %.6f\n%s\t}\n", $pad, $pad, $pad, @e, $pad;
    }
    print $oh "$pad}\n";
}
emit(0, 0);
printf $oh "MOTION\nFrames: %d\nFrame Time: %s\n", scalar(@data), $ft;

my %rotf = (Xrotation => \&rx, Yrotation => \&ry, Zrotation => \&rz);
for my $row (@data) {
    my @v = split ' ', $row; my $c = 0;
    my (@G, @P);
    for my $j (0..$#name) {
        my $R = [1,0,0, 0,1,0, 0,0,1]; my @t = @{$off[$j]};
        for my $ch (@{$chan[$j]}) {
            my $x = $v[$c++];
            if ($ch =~ /^([XYZ])position$/) { $t[ord($1) - ord('X')] = $x; }
            else { $R = mul($R, $rotf{$ch}->($x)); }
        }
        my $p = $parent[$j];
        if ($p < 0) { $G[$j] = $R; $P[$j] = \@t; }
        else { $G[$j] = mul($G[$p], $R); my $w = app($G[$p], \@t); $P[$j] = [ map { $P[$p][$_] + $w->[$_] } 0..2 ]; }
    }
    my @f;
    for my $k (@order) {
        my ($n, $s, $p) = @{$out[$k]};
        my $g = $G[$idx{$s}];
        my $L = $p eq '' ? $g : mul(tr3($G[$idx{$out[$oi{$p}][1]}]), $g);
        push @f, map { $_ * $cm } @{$P[$idx{$s}]} if $p eq '';
        push @f, euler_zyx($L);
    }
    print $oh join(' ', map { sprintf '%.5f', $_ } @f), "\n";
}
close $oh;
