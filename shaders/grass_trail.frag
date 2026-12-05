#version 460
// The trail: where people and cars have just been, as a texture round the player - one
// frame's step of it. See vk_engine/grass_trail.cpp for what it is and who reads it.
//
//   out .xy  direction things were pushed in (world x, z)
//       .z   how fast what pushed went (0 slow .. 1 a run or a car)
//       .w   how much the plants here are down (0 standing .. 1 pushed over)
//
// The numbers are the reference game's (interaction shader GenerateTrailInteractionCS, read from
// the compiled shader): .z and .w fall off by exp2(-1.784658 dt); under a body .w climbs by
// dt * (3.03 + 30.3 a * 2a * (3 - 2a)), a from its speed - a third of a second to lie down
// under somebody standing, a tenth under somebody walking; the direction is the old one plus
// 0.1 .. 0.3 of the new. (The game finds the bodies in a top-down picture of everything that
// moves; here they are a list of discs.)
//
// Drawn with the full-screen triangle into the trail texture, reading last frame's.

layout(set = 0, binding = 42) uniform sampler2D u_trail_prev;
// [marks 2026-12-05] The tyre tracks in the soil (post_fx.cpp post_fx_tracks: the wear in .z of a 64 m window whose corner
// track_stamp.comp writes into the post-effects block - the frame before's, as this pass runs first): along a wheel's line
// the grass STAYS down while the wear lasts (engine/soil_tracks.h grass_down). Without it the blades stood up again in a
// second and hid the ruts in a field: the owner saw no marks behind a car.
#include "depth_conv.glsl"     // (post_fx.glsl needs dz_buf)
#include "post_fx.glsl"
#include "track_soil.glsl"
layout(set = 0, binding = 55) uniform sampler2D u_tracks;
layout(std430, set = 0, binding = 59) readonly buffer PfxTrkB { PostFxData d; } pfx_trk;
float soil_grass_down(vec2 w, float tex) {
    if (pfx_trk.d.trk_on < 0.5) return 0.0;
    float wr = 0.0;
    for (int k = 0; k < 4; ++k) {      // (the four quarters of this 25 cm texel: a 30 cm tyre's line is caught wherever it lies)
        vec2 uv = (w + (vec2(k & 1, k >> 1) - 0.5) * 0.5 * tex - vec2(pfx_trk.d.trk_x, pfx_trk.d.trk_z)) * (1.0 / 64.0);
        if (all(greaterThan(uv, vec2(0.004))) && all(lessThan(uv, vec2(0.996)))) wr = max(wr, textureLod(u_tracks, uv, 0.0).z);
    }
    return 0.85 * track_soil_mark(wr);      // (soil_tracks.h kGrassDownMax; [ruts] the mark by the wear)
}

// (the engine's one push-constant block, read as what grass_trail.cpp puts in it)
layout(push_constant) uniform PC {
    vec4 pusher[12];    // xy = world x, z; zw = velocity x, z (m/s)
    vec4 org;           // xy = this frame's window corner (world x, z), zw = last frame's
    vec4 par;           // x = dt (s), y = pushers in use, z = metres a texel, w = texels a side
    vec4 radius0;       // radius (m) of pushers 0..3
    vec4 radius1;       // ... 4..7 (the rest: 0.6, a person)
} pc;

layout(location = 0) out vec4 outTrail;

float radius_of(int i) { return i < 4 ? pc.radius0[i] : (i < 8 ? pc.radius1[i - 4] : 0.6); }

void main() {
    ivec2 t  = ivec2(gl_FragCoord.xy);
    vec2  w  = pc.org.xy + (vec2(t) + 0.5) * pc.par.z;          // this texel's place in the world
    float dt = pc.par.x;

    // Last frame's value for this place: the window moves in whole texels.
    ivec2 pt = t + ivec2(round((pc.org.xy - pc.org.zw) / pc.par.z));
    vec4  prev = vec4(0.0);
    if (all(greaterThanEqual(pt, ivec2(0))) && all(lessThan(pt, ivec2(int(pc.par.w)))))
        prev = texelFetch(u_trail_prev, pt, 0);
    vec2  dir = prev.xy;
    // Coming back up: half of it in 0.56 s.
    float decay = exp2(-1.784658 * dt);
    float fast = prev.z * decay;
    float down = prev.w * decay;
    if (down < 0.004) { down = 0.0; fast = 0.0; dir = vec2(0.0); }

    int n = int(pc.par.y + 0.5);
    for (int i = 0; i < n; ++i) {
        vec2  dl = w - pc.pusher[i].xy;
        float r  = radius_of(i);
        float d  = length(dl);
        if (d >= r) continue;
        // Outward from its middle, turned toward the way it goes: what is walked through is
        // laid forward and aside, not only aside.
        vec2  vel = pc.pusher[i].zw;
        float sp  = length(vel);
        vec2  nd  = d > 1e-3 ? dl / d : vec2(0.0, 1.0);
        if (sp > 0.05) nd = normalize(nd + vel / sp * (0.6 * clamp(sp * 0.5, 0.0, 1.0)));
        vec2  mixd = dir + (0.1 + 0.2 * clamp(sp * dt * 30.303, 0.0, 1.0)) * nd;
        dir = dot(mixd, mixd) > 1e-8 ? normalize(mixd) : nd;
        float speed = sp / 30.303 - 0.03;
        float zs = clamp(speed * 5.882, 0.0, 1.0);
        fast = max(fast, zs * zs * (3.0 - 2.0 * zs));
        float a = clamp(speed * 2.7027, 0.0, 1.0);
        // (ours: a person standing still presses the grass only part of the way - the game lays
        // it flat under any body, which here left a bare disc round the feet; a car lays it flat)
        float cap = r > 1.0 ? 1.0 : mix(0.4, 1.0, clamp(sp * 0.7, 0.0, 1.0));
        down = max(down, min(cap, down + dt * 3.0303 + a * dt * 30.303 * (2.0 * a) * (3.0 - 2.0 * a)));
    }
    // [marks 2026-12-05] held down along the wheels' lines while their wear lasts (above); the way it was laid stays
    if (down > 0.004 || dot(dir, dir) > 1e-6) down = max(down, soil_grass_down(w, pc.par.z));
    outTrail = vec4(dir, fast, down);
}
