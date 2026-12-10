#pragma once
// THE NUCLEAR POWER STATION (2026-12-06; the owner: "a high quality nuclear power station ... also powerlines ...
// the power station must also be high security premises"). Where it stands - numbers only, for its road
// (highway.cpp build_power_road), its place's record (assets/world/home.places `power_station`: keep in step),
// its gate (gates.cpp) and its loader (vk_engine/places/power_station.cpp). The model: tools/power/make_station.py
// -> the place package assets/places/power_station/ (station.mesh|.col|.nav), its origin at the plot's middle on the ground.
//
// WHERE, AND WHY THERE: the owner asked for "a few miles east of the airfield" - east of the airfield is open
// sea (the coast runs north-south 250 m beyond the runway's end). It stands on the coast 3.5 km north-north-east
// of the airfield instead: a terrace at 30 m cut into the seaward slope, its east edge a sea wall (the cooling
// water's intake and outfall stand in the sea there). The bay south of it lies between it and the road loop,
// so its road comes round the bay's west side. Home coordinates (x east, z south), metres.
namespace vibe::power_station {

constexpr float kOriginX = 1705.0f, kOriginY = 30.0f, kOriginZ = -3760.0f;
constexpr float kHalfX = 140.0f, kHalfZ = 300.0f;                   // the plot: 280 m x 600 m
constexpr float kSlabTop = 0.06f;                                   // the paving over the origin's height
// The road arrives from the south along x = kRoadX, on the plot from its south edge; the lock (the gate between
// the two fences, the booms) is kGateIn metres inside that edge.
constexpr float kRoadX = kOriginX + 60.0f;
constexpr float kEdgeZ = kOriginZ + kHalfZ;                         // the plot's south edge: where the road's line ends
constexpr float kGateZ = kOriginZ + 223.0f;                         // the inner fence's line across the road: the booms
// The road loop's point nearest this is where its road leaves (the course's north side).
constexpr float kRoadFrom[2] = { 1000.0f, -1900.0f };
// Way points of its road round the bay (the builder finds the way between them over the land).
constexpr float kRoadVia[][2] = { { 1330.0f, -2550.0f }, { 1385.0f, -3120.0f }, { 1470.0f, -3335.0f }, { 1600.0f, -3412.0f }, { 1715.0f, -3410.0f }, { 1740.0f, -3417.0f }, { 1758.0f, -3435.0f } };      // (2026-12-10: the last three a 50 m curve into the edge - it turned 35 m before it)

}  // namespace vibe::power_station
