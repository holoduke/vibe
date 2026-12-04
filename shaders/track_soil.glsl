// [roads 2026-12-05] Tyre tracks in the soil (track_stamp.comp keeps the WEAR - how often wheels have rolled over a
// place -, track_rim.comp the pushed-up rim, terrain_rm_pebbles.glsl track_soil reads both): how deep a rut that wear
// presses into firm soil. The first pass of a car about 1.7 cm, three 3 cm, then it hardly grows (the earth is packed);
// the ground scales it by how soft it is there (a dirt road less, mud more: terrain_rm_main_ground.glsl).
float track_soil_depth(float wear) { return 0.035 * (1.0 - exp(-0.7 * wear)); }
