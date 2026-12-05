#!/usr/bin/perl
# THE ROAD ROLLER AS A DRIVABLE CAR (2026-12-05; the owner: "drive all cars").
#   perl tools/works/make_roller_car.pl        (after tools/works/make_roller.py; from the project root)
# Writes assets/roller/ from the road works' roller (assets/works/roller_*.mesh, roller.json), in the cars' frame
# (+y up, front = -z, +x right, metres; the origin on the ground under the articulation pivot = the middle of the
# wheelbase):
#   body.mesh   the rear half (roller_rear.mesh: platform, seat, steering wheel, canopy, engine) - the physics body
#   front.mesh  the front half (roller_front.mesh), drawn turned about the pivot by the articulation the steering
#               asks for (car.json "front_pivot"; vk_engine/jeep.cpp jeep_place, engine/machine_drive.h)
#   wheel.mesh  HALF a drum (roller_drum.mesh 0.75 m wide instead of 1.5): the physics' four wheels are the two
#               halves of each drum, side by side - the rear pair turns as one drum, the front pair is drawn with
#               the front half (as one drum, turned with it)
#   car.json    the numbers jeep_load reads.
use strict; use warnings;
my $in = 'assets/works'; my $out = 'assets/roller';
mkdir $out unless -d $out;
sub copy_mesh {
    my ($src, $dst, $sx) = @_;
    open my $i, '<', $src or die "$src: $!";
    open my $o, '>', $dst or die "$dst: $!";
    while (my $l = <$i>) {
        if ($l =~ /^mesh /) { print $o $l; next; }
        my @v = split ' ', $l;
        if (@v == 8 && $sx != 1.0) {
            $v[0] *= $sx;
            my ($nx, $ny, $nz) = ($v[3] / $sx, $v[4], $v[5]);
            my $len = sqrt($nx * $nx + $ny * $ny + $nz * $nz) || 1.0;
            @v[3, 4, 5] = ($nx / $len, $ny / $len, $nz / $len);
            $l = sprintf("%.4f %.4f %.4f %.3f %.3f %.3f %.4f %.4f\n", @v);
        }
        print $o $l;
    }
    close $i; close $o;
}
copy_mesh("$in/roller_rear.mesh", "$out/body.mesh", 1.0);
copy_mesh("$in/roller_front.mesh", "$out/front.mesh", 1.0);
copy_mesh("$in/roller_drum.mesh", "$out/wheel.mesh", 0.5);
unlink "$out/steering.mesh";          # (its steering wheel is part of the rear half: roller.json "steering_note")
# The numbers (roller.json's, in the cars' names). The drums: radius 0.60, 1.50 wide - two wheels 0.75 wide each,
# their middles 0.375 m either side of the machine's middle line, the axles 1.45 m ahead of and behind the pivot.
open my $j, '>', "$out/car.json" or die;
print $j <<'JSON';
{
  "comment": "engine frame: +y up, front = -z, +x = right; metres. Made by tools/works/make_roller_car.pl from assets/works (the road works' roller) - do not edit. The origin: on the ground under the articulation pivot. Each drum is two wheels of the physics (wheel.mesh: half a drum).",
  "wheel_radius": 0.6,
  "wheel_width": 0.75,
  "wheelbase": 2.9,
  "track": 0.75,
  "wheels": {
    "front_left": [-0.375, 0.6, -1.45],
    "front_right": [0.375, 0.6, -1.45],
    "rear_left": [-0.375, 0.6, 1.45],
    "rear_right": [0.375, 0.6, 1.45]
  },
  "seat_driver": [0.0, 2.24, 0.46],
  "seat_passenger": [0.55, 2.24, 0.30],
  "hip_driver": [0.0, 1.72, 0.46],
  "legs": 0.0,
  "pedal_gas": [0.2, 1.22, -0.08],
  "floor_y": 1.15,
  "foot_rest": [-0.2, -0.08],
  "seat_back_deg": 8.0,
  "steering_hub": [0.0, 1.97, 0.0],
  "steering_tilt_deg": 60.0,
  "headlights": [[-0.55, 1.4, -2.2], [0.55, 1.4, -2.2]],
  "tail_lights": [[-0.62, 1.415, 2.2], [0.62, 1.415, 2.2]],
  "exit_left": [-1.6, 0.0, 0.2],
  "exit_right": [1.6, 0.0, 0.2],
  "bounds_min": [-0.875, 0.0, -2.235],
  "bounds_max": [0.875, 3.068, 2.222],
  "front_pivot": [0.0, 0.0, 0.0],
  "doors": 0,
  "pieces": 0,
  "toughness": 3.5,
  "collision_boxes": [
    { "name": "front_frame", "center": [0.0, 1.1, -1.41], "half_extents": [0.86, 0.7, 0.79] },
    { "name": "neck", "center": [0.0, 0.805, -0.35], "half_extents": [0.24, 0.335, 0.35] },
    { "name": "engine", "center": [0.0, 1.11, 1.5], "half_extents": [0.86, 0.71, 0.7] },
    { "name": "platform", "center": [0.0, 0.825, 0.3], "half_extents": [0.86, 0.325, 0.5] },
    { "name": "station", "center": [0.0, 1.675, 0.3], "half_extents": [0.8, 0.525, 0.5] },
    { "name": "canopy", "center": [0.0, 2.75, 0.3], "half_extents": [0.84, 0.15, 0.66] }
  ]
}
JSON
close $j;
print "assets/roller: body.mesh, front.mesh, wheel.mesh (half a drum), car.json\n";
