#!/usr/bin/perl
# motion_metrics.pl [--flat=<m>] <a.bvh> [<b.bvh> ...]  - objective flaws of raw motions on the 22-joint SMPL-H body
# (what HY-Motion writes and what soma_to_smplh.pl makes; metres, +Y up, +Z forward, +X the body's left,
# the rest pose a T-pose with the palms down). One line per file, tab separated:
#   slide    cm/s  the feet's mean horizontal speed (toe joint) while planted: the foot flat on the ground,
#                  its ankle and its toe within 2.5 cm of the level they stand at, this frame and the last
#   planted  %     of foot-frames planted (to see what the slide was measured over)
#   sink     cm    the deepest the lower ankle (or a toe, against a flat foot's toe) goes below the level the
#                  clip stands at - the median of the lower ankle, which the cook puts on the ground
#                  (retarget.cpp: ground_percentile 0.5); sink% = frames more than 2 cm below
#   limits   %     frames with a joint past a human range: knee bent sideways > 15 deg or over-straight
#                  < -10 deg or > 160; elbow out of its plane > 25 deg, over-straight < -10 or > 155;
#                  wrist bent > 85 deg; head on the chest tilted > 60 deg or turned > 85 deg.
#                  `worst` = the joint and how far past (deg)
#   jitter   mm    RMS of the upper body's joints (chest, neck, head, shoulders, elbows, wrists) against
#                  their 5-frame moving average: shaking a smooth motion does not have
#   lean     deg   the trunk's mean angle from upright, hips -> neck (the "hunched at the bar" check)
#   hips     m     the hips' mean height over the lower ankle (a stool's sitter: seat + ~0.1 m over the rail/floor)
#   seam     cm    the largest jump of a joint (seen from the hips) between the last frame and the first: a loop's seam
# A sitting or lying clip has no planted feet in this sense: its slide/sink say little.
use strict; use warnings;
my $D = atan2(1,1) / 45;
sub mul { my ($a,$b)=@_; my @c; for my $i (0..2) { for my $j (0..2) { $c[$i*3+$j] = $a->[$i*3]*$b->[$j] + $a->[$i*3+1]*$b->[3+$j] + $a->[$i*3+2]*$b->[6+$j]; } } return \@c; }
sub tr3 { my ($a)=@_; return [ @$a[0,3,6,1,4,7,2,5,8] ]; }
sub app { my ($a,$v)=@_; return [ map { $a->[$_*3]*$v->[0] + $a->[$_*3+1]*$v->[1] + $a->[$_*3+2]*$v->[2] } 0..2 ]; }
sub rx { my $t=$_[0]*$D; my ($c,$s)=(cos $t, sin $t); [1,0,0, 0,$c,-$s, 0,$s,$c] }
sub ry { my $t=$_[0]*$D; my ($c,$s)=(cos $t, sin $t); [$c,0,$s, 0,1,0, -$s,0,$c] }
sub rz { my $t=$_[0]*$D; my ($c,$s)=(cos $t, sin $t); [$c,-$s,0, $s,$c,0, 0,0,1] }
my %rotf = (Xrotation => \&rx, Yrotation => \&ry, Zrotation => \&rz);
sub norm { my ($v)=@_; my $l = sqrt($v->[0]**2 + $v->[1]**2 + $v->[2]**2) || 1; return [ map { $_ / $l } @$v ]; }
sub asin { my $x = $_[0]; $x = 1 if $x > 1; $x = -1 if $x < -1; return atan2($x, sqrt(1 - $x*$x)); }
sub acos { my $x = $_[0]; $x = 1 if $x > 1; $x = -1 if $x < -1; return atan2(sqrt(1 - $x*$x), $x); }
sub median { my @s = sort { $a <=> $b } @_; return $s[int(@s / 2)]; }

sub load {
    my ($f) = @_;
    open(my $fh, '<', $f) or die "$f: $!";
    my $text = do { local $/; <$fh> }; close $fh;
    my ($hier, $motion) = split /^MOTION\s*$/m, $text, 2;
    my (@name, @parent, @off, @chan, @stack); my $last = -1; my $es = 0;
    for my $line (split /\n/, $hier) {
        $line =~ s/^\s+|\s+$//g;
        if ($line =~ /^(ROOT|JOINT)\s+(\S+)/) { push @name, $2; push @parent, (@stack ? $stack[-1] : -1); push @off, [0,0,0]; push @chan, []; $last = $#name; }
        elsif ($line =~ /^End Site/) { $es = 1; }
        elsif ($line eq '{') { push @stack, ($es ? -2 : $last); }
        elsif ($line eq '}') { my $p = pop @stack; $es = 0 if $p == -2; }
        elsif ($line =~ /^OFFSET\s+(\S+)\s+(\S+)\s+(\S+)/) { $off[$last] = [$1,$2,$3] unless $es; }
        elsif ($line =~ /^CHANNELS\s+\d+\s+(.*)/) { $chan[$last] = [split /\s+/, $1]; }
    }
    my ($ft) = $motion =~ /Frame Time:\s*(\S+)/;
    my @rows = grep { /^\s*-?[\d.]/ } split /\n/, $motion;
    my (@G, @P);
    for my $r (@rows) {
        my @v = split ' ', $r; my $c = 0; my (@g, @p);
        for my $j (0..$#name) {
            my $R = [1,0,0, 0,1,0, 0,0,1]; my @t = @{$off[$j]};
            for my $ch (@{$chan[$j]}) { my $x = $v[$c++]; if ($ch =~ /^([XYZ])position$/) { $t[ord($1) - ord('X')] = $x; } else { $R = mul($R, $rotf{$ch}->($x)); } }
            my $p = $parent[$j];
            if ($p < 0) { $g[$j] = $R; $p[$j] = \@t; }
            else { $g[$j] = mul($g[$p], $R); my $w = app($g[$p], \@t); $p[$j] = [ map { $p[$p][$_] + $w->[$_] } 0..2 ]; }
        }
        push @G, \@g; push @P, \@p;
    }
    my %idx; $idx{$name[$_]} = $_ for 0..$#name;
    return { name => \@name, parent => \@parent, off => \@off, idx => \%idx, G => \@G, P => \@P, fps => 1.0 / $ft };
}

my $flat;      # --flat=<m>: a flat foot's toe joint below its ankle, measured on a quiet standing frame of the model
if (@ARGV && $ARGV[0] =~ /^--flat=(\S+)/) { $flat = $1; shift @ARGV; }
print join("\t", qw(clip frames slide_cm/s planted% sink_cm sink% limits% worst jitter_mm lean_deg hips_m seam_cm)), "\n";
for my $f (@ARGV) {
    my $m = load($f);
    my %i = %{$m->{idx}};
    for my $n (qw(L_Ankle R_Ankle L_Foot R_Foot L_Knee R_Knee L_Hip R_Hip L_Elbow R_Elbow L_Wrist R_Wrist L_Shoulder R_Shoulder Spine3 Head Neck)) { die "$f: no $n\n" unless exists $i{$n}; }
    my $N = @{$m->{P}}; my $fps = $m->{fps};
    my @P = @{$m->{P}}; my @G = @{$m->{G}};
    # ---- the level it stands at ----
    my @low = map { my $p = $_; $p->[$i{L_Ankle}][1] < $p->[$i{R_Ankle}][1] ? $p->[$i{L_Ankle}][1] : $p->[$i{R_Ankle}][1] } @P;
    my $level = median(@low);
    my %drop = map { my $s = $_; ($s => defined $flat ? $flat : -$m->{off}[$i{"${s}_Foot"}][1]) } qw(L R);    # a flat foot's toe joint below its ankle (else the rest pose's)
    my ($sink, $sinkn) = (0, 0);
    for my $t (0..$N-1) {
        my $d = $level - $low[$t];
        for my $s (qw(L R)) { my $td = ($level - $drop{$s}) - $P[$t][$i{"${s}_Foot"}][1]; $d = $td if $td > $d; }
        $sink = $d if $d > $sink; $sinkn++ if $d > 0.02;
    }
    # ---- slide while planted ----
    my ($sl, $sln, $tot) = (0, 0, 0);
    for my $s (qw(L R)) {
        my $toe = $i{"${s}_Foot"}; my $ank = $i{"${s}_Ankle"}; my $tl = $level - $drop{$s};
        for my $t (1..$N-1) {
            $tot++;
            my $down = sub { my $u = shift; return $P[$u][$toe][1] < $tl + 0.025 && $P[$u][$ank][1] < $level + 0.025; };
            next unless $down->($t) && $down->($t - 1);
            my $dx = $P[$t][$toe][0] - $P[$t-1][$toe][0]; my $dz = $P[$t][$toe][2] - $P[$t-1][$toe][2];
            $sl += sqrt($dx*$dx + $dz*$dz) * $fps; $sln++;
        }
    }
    # ---- joint ranges ----
    my ($bad, %worst) = (0);
    my $local = sub { my ($t, $c, $p) = @_; return mul(tr3($G[$t][$i{$p}]), $G[$t][$i{$c}]); };
    for my $t (0..$N-1) {
        my $any = 0;
        my $past = sub { my ($what, $x) = @_; if ($x > 0) { $any = 1; $worst{$what} = $x if !defined $worst{$what} || $x > $worst{$what}; } };
        for my $s (qw(L R)) {
            # knee: the shin's rest direction turned by the knee's rotation
            my $d = app($local->($t, "${s}_Knee", "${s}_Hip"), norm($m->{off}[$i{"${s}_Ankle"}]));
            my $flex = atan2(-$d->[2], -$d->[1]) / $D; my $side = abs(asin($d->[0])) / $D;
            $past->('knee_side', $side - 15); $past->('knee_over', -10 - $flex); $past->('knee_flex', $flex - 160);
            # elbow: the forearm's rest direction (along +-x) turned by the elbow's rotation; flexion brings it forward (+z)
            my $sx = $s eq 'L' ? 1 : -1;
            my $e = app($local->($t, "${s}_Elbow", "${s}_Shoulder"), norm($m->{off}[$i{"${s}_Wrist"}]));
            my $eflex = atan2($e->[2], $sx * $e->[0]) / $D; my $eoff = abs(asin($e->[1])) / $D;
            $past->('elbow_plane', $eoff - 25); $past->('elbow_over', -10 - $eflex); $past->('elbow_flex', $eflex - 155);
            # wrist: how far the hand's axis is bent from the forearm's
            my $w = app($local->($t, "${s}_Wrist", "${s}_Elbow"), [$sx, 0, 0]);
            $past->('wrist', acos($w->[0] * $sx) / $D - 85);
        }
        my $h = mul(tr3($G[$t][$i{Spine3}]), $G[$t][$i{Head}]);
        my $u = app($h, [0, 1, 0]); my $fw = app($h, [0, 0, 1]);
        $past->('neck_tilt', acos($u->[1]) / $D - 60);
        $past->('neck_turn', abs(atan2($fw->[0], $fw->[2])) / $D - 85);
        $bad++ if $any;
    }
    my ($wn, $wv) = ('-', 0);
    for my $k (keys %worst) { ($wn, $wv) = ($k, $worst{$k}) if $worst{$k} > $wv; }
    # ---- jitter of the upper body ----
    my @ub = map { $i{$_} } qw(Spine3 Neck Head L_Shoulder R_Shoulder L_Elbow R_Elbow L_Wrist R_Wrist);
    my ($js, $jn) = (0, 0);
    for my $t (2..$N-3) { for my $j (@ub) { for my $a (0..2) {
        my $avg = 0; $avg += $P[$_][$j][$a] for $t-2..$t+2; $avg /= 5;
        my $r = $P[$t][$j][$a] - $avg; $js += $r*$r; $jn++; } } }
    # ---- posture and loop ----
    # lean: the trunk's mean angle from upright (hips -> neck); hips: the hips' mean height over the lowest ankle;
    # seam: the largest distance of a joint between the last frame and the first, both seen from the hips (a loop's jump)
    my ($ls, $hs) = (0, 0); my $hip = $i{$m->{name}[0]};
    for my $t (0..$N-1) {
        my @d = map { $P[$t][$i{Neck}][$_] - $P[$t][$hip][$_] } 0..2;
        $ls += acos($d[1] / (sqrt($d[0]**2 + $d[1]**2 + $d[2]**2) || 1)) / $D;
        $hs += $P[$t][$hip][1] - $low[$t];
    }
    my $seam = 0;
    for my $j (0..$#{$m->{name}}) {
        my $s2 = 0; $s2 += (($P[$N-1][$j][$_] - $P[$N-1][$hip][$_]) - ($P[0][$j][$_] - $P[0][$hip][$_]))**2 for 0..2;
        $seam = sqrt($s2) if sqrt($s2) > $seam;
    }
    (my $clip = $f) =~ s{.*[/\\]}{}; $clip =~ s/\.bvh$//;
    printf "%s\t%d\t%.1f\t%.0f\t%.1f\t%.0f\t%.0f\t%s\t%.2f\t%.0f\t%.2f\t%.1f\n", $clip, $N, $sln ? 100 * $sl / $sln : 0, $tot ? 100 * $sln / $tot : 0,
        100 * $sink, 100 * $sinkn / $N, 100 * $bad / $N, $wv > 0 ? sprintf('%s +%.0f', $wn, $wv) : '-', $jn ? 1000 * sqrt($js / $jn) : 0,
        $ls / $N, $hs / $N, 100 * $seam;
}
