// road_field.glsl - THE ROAD'S SURFACE, for whoever draws asphalt (2026-12-04).
// A road is drawn by the ground (terrain_raymarch.frag) and by meshes (an apron, a mouth, a car park, a deck:
// cube.frag, material 16). Both come through here, so the paving is ONE across the line where they meet:
//   - the noise the surface is made of (hash21, noised, noise2),
//   - the highway's field round the camera (rm_hw_in, rm_hw_dh, rm_hw_s, rm_hw_width) and the junction
//     records (rm_jn_*, rm_bay_*, rm_hw_ad, rm_hw_jn_surface): where a point is on which road,
//   - rm_hw_asphalt: the asphalt's colour, gloss and level there,
//   - road_sheen: what asphalt mirrors of the sun and the sky (the ground adds it in terrain_rm_main_gi.glsl,
//     the deferred pass for a mesh's asphalt).
// Needs: scene_ubo.glsl (scene, tile_noise2), u_normal[] (30, 31: the field's two pictures).
// The text below was moved here from terrain_rm_noise_road.glsl unchanged.
#ifndef ROAD_FIELD_GLSL
#define ROAD_FIELD_GLSL
// === Hash + Value-Noise with analytical derivatives ===
// dot/fract pattern (avoids sin() precision artifacts on some GPUs).
float hash21(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 19.19);
    return fract((p3.x + p3.y) * p3.z);
}

// Value Noise + ∂n/∂x, ∂n/∂y. Hermite smoothstep `3t²-2t³` for C¹
// continuity; `du = 6t(1-t)` is the chain-rule derivative used by the
// FBM-erosion accumulator. (Reverted from a quintic experiment —
// kept the proven cubic that matches the look the project shipped
// with and stays consistent with the CPU rm_noised bake.)
vec3 noised(in vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u  = f * f * (3.0 - 2.0 * f);
    vec2 du = 6.0 * f * (1.0 - f);
    float a = hash21(i + vec2(0.0, 0.0));
    float b = hash21(i + vec2(1.0, 0.0));
    float c = hash21(i + vec2(0.0, 1.0));
    float d = hash21(i + vec2(1.0, 1.0));
    float value = a + (b - a) * u.x + (c - a) * u.y + (a - b - c + d) * u.x * u.y;
    vec2  deriv = du * (vec2(b - a, c - a) + (a - b - c + d) * u.yx);
    return vec3(value, deriv);
}

float noise2(vec2 p) { return noised(p).x; }

// A highway (engine/highway.h): the field round the camera holds, for every 4 m, the signed
// distance to the nearest road line, the road's height there and the distance along it; all
// three are linear across a straight stretch, so the bilinear read is exact.
bool rm_hw_in(vec2 wp) {
    return scene.hw_info.z > 0.5 && all(greaterThan(wp, scene.hw_bbox.xy)) && all(lessThan(wp, scene.hw_bbox.zw));
}
// The distance is in the ROAD'S OWN MEASURE: metres divided by the road's width against a
// highway's (highway.h nearest). 5.5 is the asphalt's edge and 8 the verge's on any road, so
// the shelf, the relief's cut-out and the surface's layout need not know how wide a road is;
// what is laid out in real metres (wheel tracks, paint, cracks) asks rm_hw_width.
float rm_hw_width(vec2 wp) {         // 1 a highway; 0.364 the castle lane
    return max(textureLod(u_normal[31], (wp - scene.hw_info.xy) / scene.hw_info.w + 0.5, 0.0).a, 0.2);
}
vec2 rm_hw_dh(vec2 wp) {             // x: signed distance to the centre line (the road's measure), y: the road's height
    vec2 uv = (wp - scene.hw_info.xy) / scene.hw_info.w + 0.5;
    vec4 f = textureLod(u_normal[30], uv, 0.0);
    vec2 dh = vec2((f.r * 65280.0 + f.g * 255.0) * (128.0 / 65535.0) - 64.0, (f.b * 65280.0 + f.a * 255.0) * (512.0 / 65535.0) - 64.0);
    // Under a bridge the field says "far" with the side's sign kept (highway.cpp bake): -64 on
    // one side of the centre line, +64 on the other. Read bilinearly that goes THROUGH ZERO
    // along the centre line - a strip of road two metres wide under the whole deck, shelf and
    // asphalt: a wall across the river. So a distance that reads near is checked against the
    // four texels it was made from: all four "far" (the top byte 0 or 255) is no road.
    // (highway.cpp ground() - keep in step.)
    if (abs(dh.x) < 34.0) {
        vec4 g = textureGather(u_normal[30], uv, 0);
        if (all(lessThan(min(g, 1.0 - g), vec4(0.002)))) dh.x = 64.0;
        // The same between two ROADS: where the nearest road changes from one texel to the next
        // (beside a junction: along a line some 20 degrees off the side road) the one's distance
        // may be +40 and the other's -40, and the read between them goes through zero - a streak
        // of asphalt, paint and shelf across the field. A real centre line has a texel within
        // 16 on each side of it (the road's measure; 5.7 m - a texel's diagonal - on a road as
        // narrow as the castle lane, the narrowest this holds for); four texels of both signs
        // that are all further off than that are two roads, not one.
        vec4 gd = g * 127.5 - 63.75;
        if (min(min(gd.x, gd.y), min(gd.z, gd.w)) < -16.5 && max(max(gd.x, gd.y), max(gd.z, gd.w)) > 16.5
            && all(greaterThan(abs(gd), vec4(16.5)))) {
            // (2026-12-10, agent "polish": read WITHOUT SIGNS here, no longer "far". Past a ROAD'S END the signed distance
            //  flips across the line's extension too, and this rule took it for two roads: "no road" - the natural ground -
            //  in a strip along the axis 6 - 11 m past the castle lane's end, while the CPU's ground (highway.cpp ground_but:
            //  the exact distance) and the car park's terrace counted the shelf there. The difference stood 1.5 m up through
            //  the car park's asphalt as a grassy hump with walls (the delta over the baseline cannot cancel a step). Read
            //  unsigned, every texel here is 16.5 or more off its road: no asphalt and no paint can come of it, only the
            //  shelf's outer part - as the CPU has it. Kept this small on purpose: the water variant of terrain_raymarch.frag
            //  is at SPIR-V's ID limit, and a second texture read here overflowed it.)
            vec2 fe = fract(uv * vec2(textureSize(u_normal[30], 0)) - 0.5);
            dh.x = mix(mix(abs(gd.w), abs(gd.z), fe.x), mix(abs(gd.x), abs(gd.y), fe.x), fe.y);
        }
        // And a RAMP'S SHELF (highway.cpp Line::ramp, bake_field): a ramp is written as verge only, 5.7 and up,
        // never nearer - its surface is a mesh. Where its texels meet texels of the other sign (two ramps in a
        // gore, a ramp beside a road's far side) the read went through zero: bands of asphalt and paint, zigzag
        // from texel to texel. Four texels of both signs NONE of which is inside 5.6 are not a road's middle (a
        // real one has a texel within 2.83 m: 5.2 in the measure of a road as narrow as 0.545 - the narrowest but
        // the castle lane, which is left out by its width, 0.364; a ramp is 0.42): the distance there is read
        // WITHOUT SIGNS - the shelf stays whole, and no asphalt is made.
        else if (min(min(gd.x, gd.y), min(gd.z, gd.w)) < 0.0 && max(max(gd.x, gd.y), max(gd.z, gd.w)) > 0.0 && rm_hw_width(wp) > 0.39) {
            vec4 ad4 = abs((g * 65280.0 + textureGather(u_normal[30], uv, 1) * 255.0) * (128.0 / 65535.0) - 64.0);
            if (all(greaterThan(ad4, vec4(5.6)))) {
                vec2 fr = fract(uv * vec2(textureSize(u_normal[30], 0)) - 0.5);
                dh.x = mix(mix(ad4.w, ad4.z, fr.x), mix(ad4.x, ad4.y, fr.x), fr.y);
            }
        }
    }
    return dh;
}
float rm_hw_s(vec2 wp) {             // metres along the road (from a reference that keeps the dashes' place)
    vec3 f = textureLod(u_normal[31], (wp - scene.hw_info.xy) / scene.hw_info.w + 0.5, 0.0).rgb;
    return (f.r * 16711680.0 + f.g * 65280.0 + f.b * 255.0 - 8388608.0) * 0.001;
}

// ---- A junction: a side road leaving a highway (engine/highway.h Junction: the rule and the
// numbers are written there; highway.cpp ground(), junction_lane_h, junction_ad - keep in step).
// Round it the field holds the highway alone; the side road is worked out here from the
// record in scene.hw_jn and laid over the highway's ground.
// Records: scene.hw_jn[4 r ..], r < RM_JN_MAX (highway.h kJnMax). [1].x: the kind - 0 none, 1 a road
// line leaves (the castle lane: all of the rule below), 2 a mouth (somebody else's paving leaves -
// the airfield's access road: only the paving's union, the broken edge line and the stop line; its
// ground is the model's terrace).
// [road 2026-12-03] Kind 3: a DIRT road's mouth (highway.h Junction kDirtMouth - the quarry's haul road). Round J
// (u -8 .. 22, |v| < 16) BOTH roads are worked out from the record: the highway's distance is |u| (the side road
// leaves square), its sign and metres come with the record, the dirt road's are v and u - the field's texels there
// mix the two roads' distances (of opposite signs on one side: a streak of asphalt across the dirt).
// [signs round 2, 2026-12-03] Kind 4: a BUS BAY (highway.h Junction kBay) - no side road: the highway's own paving
// widened beside a bus stop. u: metres to the right of the centre line, v: along it. [1].y: its depth; [2]: v of
// its middle on the +u side, on the -u side, half its full-depth length, the length of each taper. rm_bay_w: how
// much wider the paving is at a point; rm_bay_ad: the distance from the centre line taken that much shorter
// beyond 4 m - asphalt, verge and shelf move out with it (highway.cpp bay_widen, highway.h bay_ad: keep in step).
#define RM_JN_MAX 32      // (the records are packed from 0: every loop stops at the first empty one, kind 0)
int   rm_jn_kind(int r) { return int(scene.hw_jn[4 * r + 1].x + 0.5); }
// u: metres from J along the side road, v: metres to the side of its axis.
vec2  rm_jn_uv(int r, vec2 wp) { vec2 q = wp - scene.hw_jn[4 * r].xy, w = scene.hw_jn[4 * r].zw; return vec2(dot(q, w), dot(q, vec2(-w.y, w.x))); }
float rm_bay_w(vec2 wp) {
    float w = 0.0;
    for (int r = 0; r < RM_JN_MAX; ++r) {
        int kd4 = rm_jn_kind(r);
        if (kd4 == 0) break;
        if (kd4 != 4) continue;
        vec2 uv = rm_jn_uv(r, wp);
        vec4 b = scene.hw_jn[4 * r + 2];
        float av = abs(uv.y - (uv.x > 0.0 ? b.x : b.y));
        if (abs(uv.x) < 48.0 && av < b.z + b.w) w = max(w, scene.hw_jn[4 * r + 1].y * (1.0 - smoothstep(b.z, b.z + b.w, av)));
    }
    return w;
}
float rm_bay_ad(float ad, float w) {
    if (ad <= 4.0) return ad;
    float a = max(4.0, ad - w), t = clamp((a - 5.5) / 3.0, 0.0, 1.0);
    return a - 0.5 * w * t * t * (3.0 - 2.0 * t);          // (the verge half the depth wider: the platform stands on it)
}
// (where the surface is the junction's: a road line's hands back to the field at 43.5 m, where the
//  field's side road is whole again; a mouth's ends at 12 m, where its model's paving has taken over)
// [2026-12-03] Kind 5: a PAVED side road leaving square, its line beginning beside the asphalt (highway.h kSideMouth -
// Shoreside's road): kind 3's rule with asphalt - no apron; the side road's own lines, give-way dashes. [2].z: its metres at J.
// [2026-12-04] Kind 6: a GAP (highway.h kGap - the service station's way in and out, a model with its own corners
// and paint): nothing but the highway's edge line in dashes across it, on the side u > 0, |v| < 5.5 k.
// Kind 7: a road's END at open paving that is a mesh (highway.h kEnd). 1 where a mesh's asphalt lies beyond it:
// road_mesh.glsl takes its place from the world's axes there, not from the road that ends.
float rm_jn_open(vec2 wp) {
    float w = 0.0;
    for (int r = 0; r < RM_JN_MAX; ++r) {
        int kd7 = rm_jn_kind(r);
        if (kd7 == 0) break;
        if (kd7 != 7) continue;
        vec2 uv = rm_jn_uv(r, wp);
        if (uv.x < 300.0 && abs(uv.y) < 5.5 * scene.hw_jn[4 * r + 1].y) w = max(w, smoothstep(-0.3, 0.3, uv.x));
    }
    return w;
}
bool  rm_jn_sq(int kd) { return kd == 3 || kd == 5; }
// [hill track 2026-12-04] The width class of the road a kind 3 / 5 mouth leaves ([3].x; 0 in older records: a highway, 1) -
// the hill track leaves the castle lane (0.364). xh below is in METRES from that road's centre line (its edge: 5.5 km).
float rm_jn_km(int r) { float km = scene.hw_jn[4 * r + 3].x; return rm_jn_sq(rm_jn_kind(r)) && km > 0.01 ? km : 1.0; }
// A mouth's corner radius (kind 3 / 5): 4 m, or the record's own ([3].y - a package road's `mouth <r>`: place_roads.h; highway.cpp junction_ad).
float rm_jn_rr(int r) { float f = scene.hw_jn[4 * r + 3].y; return rm_jn_sq(rm_jn_kind(r)) && f > 0.5 ? f : 4.0; }
bool  rm_jn_surf_in(int r, vec2 uv) { int kd = rm_jn_kind(r); return uv.x > -8.0 && uv.x < (kd == 2 ? 12.0 : rm_jn_sq(kd) ? 22.0 : 43.5) && abs(uv.y) < (rm_jn_sq(kd) ? 16.0 : 24.0); }

// Metres from the highway's centre line: the field's distance - not in the side road's corridor
// beyond 29 m, where the field's texels turn into the side road's (the highway has ended by there).
float rm_jn_xh(int r, vec2 uv, float d) { int kd = rm_jn_kind(r); return rm_jn_sq(kd) ? mix(abs(uv.x), abs(d) * rm_jn_km(r), smoothstep(9.0, 15.0, abs(uv.y))) : (kd == 1 && uv.x > 29.0 && abs(uv.y) < 18.0) ? 64.0 : abs(d); }
float rm_jn_cr(float p0, float p1, float p2, float p3, float t) {
    float t2 = t * t, t3 = t2 * t;
    return 0.5 * ((2.0 * p1) + (-p0 + p2) * t + (2.0 * p0 - 5.0 * p1 + 4.0 * p2 - p3) * t2 + (-p0 + 3.0 * p1 - 3.0 * p2 + p3) * t3);
}
float rm_jn_hs(int r, int i) { return i < 4 ? scene.hw_jn[4 * r + 2][i] : scene.hw_jn[4 * r + 3][i - 4]; }
// The side road's centre line height u metres from J: its line is a Catmull-Rom curve through
// points 8 m apart, cut into four straight pieces a span - the same pieces here.
float rm_jn_lane_h(int r, float u) {
    u = clamp(u, 0.0, 47.999);
    int i = int(u / 8.0), a = max(i - 1, 0);
    float h0 = rm_jn_hs(r, a), h1 = rm_jn_hs(r, i), h2 = rm_jn_hs(r, i + 1), h3 = rm_jn_hs(r, i + 2);
    float u0 = 8.0 * float(a), u1 = 8.0 * float(i), u2 = u1 + 8.0, u3 = u1 + 16.0;
    float ua = u1, ha = h1;
    for (int k = 1; k <= 4; ++k) {
        float t = 0.25 * float(k);
        float ub = k == 4 ? u2 : rm_jn_cr(u0, u1, u2, u3, t), hb = k == 4 ? h2 : rm_jn_cr(h0, h1, h2, h3, t);
        if (u <= ub || k == 4) return mix(ha, hb, clamp((u - ua) / max(ub - ua, 1e-4), 0.0, 1.0));
        ua = ub; ha = hb;
    }
    return h2;
}
// The paving: the two roads' asphalt and the corners between them rounded to 4 m, as a
// distance in a road's measure (5.5 = the edge). xh: metres from the highway's centre line.
float rm_jn_ad(int r, vec2 uv, float xh) {
    float k = scene.hw_jn[4 * r + 1].y, av = abs(uv.y), km = rm_jn_km(r);
    float a = xh - 5.5 * km, b = uv.x > 0.0 ? av - 5.5 * k : 1.0e3, rr = rm_jn_rr(r);
    float sd = max(rr, min(a, b)) - length(max(vec2(rr - a, rr - b), vec2(0.0)));
    float lw = smoothstep(5.5 * km, 5.5 * km + 4.0, xh) * (1.0 - smoothstep(8.0, 12.0, av));      // (the side road's measure where it is its edge)
    return 5.5 + sd / mix(km, k, lw);
}

// "How far from the asphalt", as a distance from a centre line in a road's measure (5.5 = the
// paving's edge, 8 = the verge's): the field's distance, and at a junction the two roads
// and the rounded corners between them. d: rm_hw_dh's distance here.
float rm_hw_ad(vec2 wp, float d) {
    float ad = rm_bay_ad(abs(d), rm_bay_w(wp));
    for (int r = 0; r < RM_JN_MAX; ++r) {
        int kd6 = rm_jn_kind(r);
        if (kd6 == 0) break;
        // [2026-12-04, the joins round] THE GROUND DRAWS THE ROAD THROUGH under a model's paving (engine/road_joins.h
        // "THE EDGE OF A MODEL'S PAVING AT A JOIN": the model's edge dives under the ground's asphalt - so the asphalt
        // must be there):
        //   kind 6, a gap: across the opening the highway's paving is 1.6 m wider on that side (the verge's gravel
        //           began at the ragged edge, under the model's last metre);
        //   kind 7, a road's end: the road ends SQUARE and runs on 1.6 m under the slab - a line's end is round in
        //           the field, which left a wedge of verge in each corner between the road and the slab.
        if (kd6 == 6 || kd6 == 7) {
            vec2  uv6 = rm_jn_uv(r, wp);
            float k6 = scene.hw_jn[4 * r + 1].y;
            if (kd6 == 6 && uv6.x > 0.0 && uv6.x < 12.0) ad -= 1.6 * (1.0 - smoothstep(5.5 * k6 - 0.5, 5.5 * k6 + 0.5, abs(uv6.y))) * smoothstep(4.5, 5.5, ad);
            if (kd6 == 7 && uv6.x > -6.0 && uv6.x < 1.6 && abs(uv6.y) < 10.0) {
                float wk7 = max(rm_hw_width(wp), 0.2);
                // (2026-12-10: a BELL MOUTH, [1].z its corners' radius - highway.h end_mouth_out, keep in step: the road
                //  widens with a quarter circle each side from its own edge R before the line to hw + R at it)
                float R7 = scene.hw_jn[4 * r + 1].z, hw7 = 5.5 * wk7, av7 = abs(uv6.y), out7 = av7 - hw7;
                if (R7 > 0.0 && uv6.x > -R7 && av7 > hw7) {
                    if (av7 <= hw7 + R7) out7 = uv6.x >= 0.0 ? av7 - (hw7 + R7) : R7 - length(vec2(uv6.x + R7, av7 - hw7 - R7));
                    else                 out7 = uv6.x >= 0.0 ? av7 - (hw7 + R7) : length(vec2(uv6.x, av7 - hw7 - R7));
                }
                ad = min(ad, (hw7 + out7) / wk7);
            }
            continue;
        }
        if (rm_jn_kind(r) == 0 || rm_jn_kind(r) == 4 || rm_jn_kind(r) >= 6) continue;
        vec2 uv = rm_jn_uv(r, wp);
        if (!rm_jn_surf_in(r, uv)) continue;

        // (a dirt road's mouth: all from the record - handed back to the field's highway over the box's outer 6 m,
        //  where the field is the highway's alone again: a highway is not quite straight, and |u| against the
        //  field's distance was a jog of a hand or two in its edge lines at the box's edge)
        if (rm_jn_sq(rm_jn_kind(r))) { ad = rm_jn_ad(r, uv, rm_jn_xh(r, uv, d)); continue; }
        ad = min(ad, rm_jn_ad(r, uv, rm_jn_xh(r, uv, d)));
    }
    return ad;
}
// The surface at a junction: whose asphalt this is, and the paint that belongs to the junction.
// In: d, s, wk as the field has them (the highway's, round a junction). Out: the same of the
// road whose surface is here - the highway's inside its own paving, the side road's beyond -
// and mk for rm_hw_asphalt: x = how much of the edge line is there (broken across the mouth),
// y = paint laid across (the stop line: a bar 45 cm wide a metre short of the highway's edge
// line, and the side road's own edge lines up to it).
// [road 2026-12-03] A dirt road's mouth (kind 3), set by rm_hw_jn_surface: g_hw_apron = the ASPHALT's share there
// (1 on the highway and on the apron that runs a few metres into the mouth, 0 where the dirt road is all earth;
// -1: not at such a mouth - the field's width class says what the road is made of); g_hw_spill = how much earth
// and gravel the lorries have carried out over the asphalt (0..1: the apron, and a fan on the highway's edge).
// (road_surface.h dirt_apron is the CPU's twin of the apron's middle.)
float g_hw_apron = -1.0, g_hw_spill = 0.0;
// [joins 2026-12-04] g_hw_dust: how much of the highway's EDGE DUST lies here (rm_hw_asphalt: grit in the pores from
// 4.2 m out). 1 along a road; 0 in a junction's mouth - wheels cross the edge there and carry it off. It lay
// across every mouth as a pale band (the airfield's), and on over the mouth's paving and the mesh beyond it: a
// mouth a sixth brighter than the road it leaves (the launch site's).
float g_hw_dust = 1.0;
void rm_hw_jn_surface(vec2 wp, float t, inout float d, inout float s, inout float wk, out vec2 mk) {
    mk = vec2(1.0, 0.0);
    g_hw_apron = -1.0; g_hw_spill = 0.0; g_hw_dust = 1.0;
    {   // a bus bay (kind 4): the paving runs on outward; the edge line in dashes along it, a line along its kerb
        float bw = rm_bay_w(wp);
        if (bw > 0.0 && wk > 0.9) {
            float adp = rm_bay_ad(abs(d), bw), pw = max(t * 0.0022, 0.01);
            float dash = clamp((0.25 - abs(fract(s * 0.5) - 0.5)) * 2.0 / pw + 0.5, 0.0, 1.0);        // (1 m of every 2)
            mk.x = mix(1.0, dash, smoothstep(0.05, 0.25, bw));
            mk.y = clamp((0.06 - abs(adp - 5.28)) / pw + 0.5, 0.0, 1.0) * min(1.0, 0.12 / pw) * smoothstep(0.25, 0.6, bw) * step(5.6, abs(d));
            d = sign(d) * adp;
        }
    }
    for (int r = 0; r < RM_JN_MAX; ++r) {
    int kind = rm_jn_kind(r);
    if (kind == 0) break;
    if (kind == 4) continue;
    vec2 uv = rm_jn_uv(r, wp);
    // (a road's end at a slab, kind 7: its paint ends square at the line's end - the asphalt runs on under the slab's
    //  edge (rm_hw_ad), the lines do not: round a line's end the field's distance turns, and they curled outward.
    //  With a bell mouth ([1].z) they end where the widening begins: the mouth is open paving.)
    if (kind == 7) { if (uv.x > -0.05 - scene.hw_jn[4 * r + 1].z && uv.x < 3.0 && abs(uv.y) < 10.0) mk = vec2(-1.0, 0.0); continue; }
    if (kind == 6) {
        // (no edge dust across the opening either: it lay as a pale band on the forecourt along the highway)
        if (uv.x > 0.0 && uv.x < 14.0) g_hw_dust = min(g_hw_dust, smoothstep(5.5 * scene.hw_jn[4 * r + 1].y - 1.5, 5.5 * scene.hw_jn[4 * r + 1].y + 1.5, abs(uv.y)));
        if (uv.x > 0.0 && abs(d) < 5.5 && abs(uv.x) < 5.5) {
            float pw6 = max(t * 0.0022, 0.01);
            float in_m = clamp((5.5 * scene.hw_jn[4 * r + 1].y - abs(uv.y)) / pw6 + 0.5, 0.0, 1.0);
            float dash = clamp((0.25 - abs(fract(uv.y * 0.5) - 0.5)) * 2.0 / pw6 + 0.5, 0.0, 1.0);      // (1 m of every 2, as at every mouth)
            mk.x = min(mk.x, 1.0 - in_m * (1.0 - dash));
        }
        continue;
    }
    if (kind == 7) continue;
    if (!rm_jn_surf_in(r, uv)) continue;
    float u = uv.x, av = abs(uv.y), k = scene.hw_jn[4 * r + 1].y, side = scene.hw_jn[4 * r + 1].w;
    float xh = rm_jn_xh(r, uv, d);
    float pw = max(t * 0.0022, 0.01);
    if (kind == 5) {
        // (whose surface: the side road's where it is the nearer in its own measure; its own lines from the highway's
        //  edge on, and GIVE-WAY dashes - 50 cm of every metre, 40 cm deep - across the half that drives up to the highway)
        if (u > 5.5 && av < k * u) {
            float gw = clamp((0.2 - abs(u - 6.1)) / pw + 0.5, 0.0, 1.0) * clamp((0.25 - abs(fract(uv.y) - 0.5)) * 2.0 / pw + 0.5, 0.0, 1.0)
                     * step(uv.y, -0.12) * step(-5.5 * k + 0.25, uv.y) * min(1.0, 0.4 / pw) * (1.0 - step(0.5, scene.hw_jn[4 * r + 3].z));
            d = uv.y / k; s = scene.hw_jn[4 * r + 2].z + u; wk = k; mk = vec2(1.0, gw); return;
        }
    }
    if (kind == 3) {
        float km3 = rm_jn_km(r), ka = max(km3, 0.5);
        float e = u - 5.5 * km3;                             // metres beyond the highway's asphalt (the lane's, for the hill track: a shorter apron)
        float nz = (tile_noise2(wp, 0.35, vec2(17.0)) - 0.5) * 2.6 + (tile_noise2(wp, 2.3, vec2(5.0)) - 0.5) * 0.7;
        g_hw_apron = 1.0 - smoothstep(3.0 * ka, 5.5 * ka, e + nz * ka);
        g_hw_spill = (1.0 - smoothstep(1.2, 4.8, -e)) * (1.0 - smoothstep(3.5, 10.0, av));
        // (whose surface: the dirt road's where it is the nearer in its own measure, as the field has it further out)
        if (u > 5.5 * km3 && av < k * u / km3) { d = uv.y / k; s = u; wk = k; mk = vec2(0.0); return; }
    }
    if (rm_jn_sq(kind)) {
        float wf = smoothstep(9.0, 15.0, av);                  // (the field's own highway again toward the box's edge)
        float kmq = rm_jn_km(r);
        // ([2].w, 2026-12-12: the bend of the road it leaves - its centre line in the mouth is u = [2].w v^2 / 2, not the
        //  straight line through J: a chord that met the field's curved distance at the box's edge with a step, and the
        //  centre and edge lines waved there. highway.cpp bake.)
        float uc = u - 0.5 * scene.hw_jn[4 * r + 2].w * uv.y * uv.y;
        d = mix(scene.hw_jn[4 * r + 1].w * uc / kmq, d, wf); s = mix(scene.hw_jn[4 * r + 2].x + scene.hw_jn[4 * r + 2].y * uv.y, s, wf); wk = kmq;
        if (u > 0.0) g_hw_dust = smoothstep(5.5 * k + 1.0, 5.5 * k + 4.0, av);      // (no edge dust in the mouth)
        if (u > 0.0 && u < 5.5 * kmq) {                        // (the highway's edge line: broken across the mouth; no stop line)
            float in_m = clamp((5.5 * k + rm_jn_rr(r) - av) / pw + 0.5, 0.0, 1.0);
            float dash = clamp((0.25 - abs(fract(uv.y * 0.5) - 0.5)) * 2.0 / pw + 0.5, 0.0, 1.0);
            mk.x = 1.0 - in_m * (1.0 - dash);
        }
        return;
    }
    if (u <= 0.0) continue;
    g_hw_dust = min(g_hw_dust, smoothstep(5.5 * k + 1.0, 5.5 * k + 4.0, av));      // (no edge dust in the mouth: the lane and the inside of its corners)
    if (xh < 5.5) {
        float in_m = clamp((5.5 * k + 4.0 - av) / pw + 0.5, 0.0, 1.0);                       // (the mouth: the lane and its two corners)
        float dash = clamp((0.25 - abs(fract(uv.y * 0.5) - 0.5)) * 2.0 / pw + 0.5, 0.0, 1.0);    // (1 m of every 2)
        mk.x = min(mk.x, 1.0 - in_m * (1.0 - dash));
        // (the stop line: across the road, or - a two-lane road - across the half that drives up to the highway)
        float sidew = side == 0.0 ? 1.0 : clamp((uv.y * side - 0.15) / pw + 0.5, 0.0, 1.0);
        float bar  = clamp((0.225 - abs(xh - 5.025)) / pw + 0.5, 0.0, 1.0) * clamp((5.5 * k - 0.2 - av) / pw + 0.5, 0.0, 1.0) * min(1.0, 0.45 / pw) * sidew;
        float stub = kind == 1 ? clamp((0.05 - abs(av - 1.74)) / pw + 0.5, 0.0, 1.0) * min(1.0, 0.10 / pw) * step(5.25, xh) : 0.0;
        mk.y = max(mk.y, max(bar, stub));
        return;
    }
    if (kind == 1 && av < 12.0) { d = uv.y / k; s = scene.hw_jn[4 * r + 1].z + u; wk = k; g_hw_dust = 1.0; return; }      // (the lane's own surface from here: its own edges, its own dust)
    }
}

// ---- A highway's asphalt (engine/highway.h) --------------------------------------------------
// What makes a road look used rather than drawn: it is laid in stretches that have aged
// differently, the wheels polish two tracks in each lane and oil darkens the strip between
// them, holes are cut out and patched with newer, blacker asphalt, cracks are sealed with tar,
// dust gathers toward the edge, and the paint is worn where tyres cross it.
//   d: signed distance from the centre line, s: metres along the road, t: distance from the eye,
//   tex: the scan's colour here, hgt: its height (0 pores .. 1 stone tops).
// Returns the colour; gloss: 0 matt .. 1 like tar; lvl: the surface's level as a factor on the
// asphalt's height for the screen-space displacement (1 the sheet, 0 the bottom of a crack,
// below 1 in the wheel ruts, above 1 on a patch laid on top).
float rm_hw_hash(float x) { return fract(sin(x * 12.9898) * 43758.5453); }
// Plates: the plane cut into irregular cells (one a unit across). Returns how far p is from the
// nearest joint between two cells (0 on it), id: a number 0..1 for the cell p is in.
float rm_hw_plates(vec2 p, out float id) {
    vec2 n = floor(p), f = fract(p);
    float f1 = 8.0, f2 = 8.0; id = 0.0;
    for (int j = -1; j <= 1; ++j) for (int i = -1; i <= 1; ++i) {
        vec2 g = vec2(float(i), float(j)), c = n + g;
        float dd = length(g + vec2(hash21(c), hash21(c + 37.3)) - f);
        if (dd < f1) { f2 = f1; f1 = dd; id = hash21(c + 11.7); } else if (dd < f2) f2 = dd;
    }
    return f2 - f1;
}
// `wk`: the road's width (rm_hw_width). A road of one lane (wk < 0.75) has one pair of wheel
// tracks about its middle, an edge line a hand inside each edge, and no line down the middle.
// `mk`: a junction's paint (rm_hw_jn_surface): x = how much of the edge line is there, y = paint laid across;
// x < 0: no paint at all (a mesh's asphalt - road_mesh.glsl: its markings are the mesh's own).
vec3 rm_hw_asphalt(vec2 wp, float d, float s, float t, vec3 tex, float hgt, float wk, vec2 mk, out float gloss, out float lvl) {
    float ad = abs(d), lane = d < 0.0 ? -1.0 : 1.0;
    bool  one = wk < 0.75;
    float ar = ad * wk;                                   // metres from the centre line
    if (one) lane = 1.0;
    float near = 1.0 - smoothstep(4.0, 30.0, t), mid = 1.0 - smoothstep(60.0, 220.0, t);
    float fw = max(t * 0.0022, 0.004);                    // what a pixel covers, about
    vec3 a = tex * 0.60;
    a *= mix(0.84, 1.14, noise2(vec2(s * 0.011, d * 0.06 + lane * 3.0) + 3.0));
    a *= mix(0.93, 1.06, tile_noise2(wp, 0.9, vec2(0.0)));
    gloss = 0.22;
    float track = 1.0 - smoothstep(0.20, 0.62, one ? abs(ar - 0.80) : abs(abs(ad - 1.95) - 0.85));
    float oil = (1.0 - smoothstep(0.10, 0.50, one ? ar : abs(ad - 1.95))) * smoothstep(0.25, 0.7, noise2(vec2(s * 0.05, lane * 5.0)));
    a *= 1.0 + 0.11 * track - 0.20 * oil * mid;
    gloss += 0.16 * track + 0.10 * oil;
    lvl = 1.0 - 0.30 * track;
    {   // a patch: a rectangle of newer asphalt, in some 37 m stretches of a lane
        float cell = floor(s / 37.0), r = rm_hw_hash(cell * 1.7 + lane * 31.0);
        if (r > 0.70) {
            float r2 = rm_hw_hash(cell * 3.1 + 7.0), r3 = rm_hw_hash(cell * 5.3 + 2.0), r4 = rm_hw_hash(cell * 7.9 + 4.0);
            vec2 c = vec2((cell + 0.3 + 0.4 * r2) * 37.0, 0.9 + 2.2 * r3), hs = vec2(1.5 + 5.0 * r4, 0.7 + 0.9 * r2);
            vec2 q = abs(vec2(s, one ? ar + 0.9 : ad) - c) - hs;
            float sd = max(q.x, q.y);
            float in_p = 1.0 - smoothstep(-fw, fw, sd);
            a = mix(a, tex * 0.36 * vec3(0.96, 0.98, 1.04), in_p);
            gloss = mix(gloss, 0.30, in_p);
            lvl = mix(lvl, 1.35, in_p);
            float seam = (1.0 - smoothstep(0.012, 0.012 + fw, abs(sd))) * min(1.0, 0.03 / fw);     // its tarred joint
            a = mix(a, vec3(0.012), seam * 0.85);
            gloss = mix(gloss, 0.75, seam);
            lvl *= 1.0 - seam;
        }
    }
    {   // cracks across the lane, sealed with tar
        float per = 19.0, cell = floor(s / per + 0.5), r = rm_hw_hash(cell * 2.3 + lane * 11.0);
        if (r > 0.45) {
            float x = s - cell * per + (noise2(vec2(ar * 0.9, cell)) - 0.5) * 1.1 + (r - 0.7) * 6.0;
            float ext = 1.0 - smoothstep(3.2 + 2.0 * r, 3.6 + 2.0 * r, ad);
            float cr = (1.0 - smoothstep(0.016, 0.016 + fw, abs(x))) * min(1.0, 0.04 / fw) * ext;
            a = mix(a, vec3(0.013), cr * 0.9);
            gloss = mix(gloss, 0.8, cr);
            lvl *= 1.0 - cr;
        }
    }
    {   // a crack along the lane, wandering, in stretches
        float y = ad - (2.95 + 0.30 * (noise2(vec2(s * 0.045, lane * 9.0)) - 0.5) + 0.05 * (noise2(vec2(s * 0.9, lane)) - 0.5));
        float gate = smoothstep(0.55, 0.7, noise2(vec2(s * 0.013, lane * 4.0 + 8.0)));
        float cr = (1.0 - smoothstep(0.006, 0.006 + fw, abs(y))) * min(1.0, 0.02 / fw) * gate;
        a = mix(a, a * 0.25, cr);
        lvl *= 1.0 - cr;
    }
    // Wear that no texture carries, generated here (close by only; colour and level together, so
    // the screen-space displacement gives it depth): the sheet broken into plates where the
    // wheels run, and potholes.
    if (t < 40.0) {
        float cl = 1.0 - smoothstep(25.0, 40.0, t);
        vec2 p = vec2(s, d * wk);                          // metres along, metres across
        float gate = smoothstep(0.62, 0.78, noise2(vec2(s * 0.021, lane * 6.0 + 13.0))) * (0.35 + 0.65 * track) * cl;
        if (gate > 0.01) {
            float id;
            float e = rm_hw_plates(p * 5.5 + (noise2(p * 2.3) - 0.5) * 0.6, id);      // plates a hand or two across
            float w = 0.05 + fw * 5.5;
            float cr = (1.0 - smoothstep(w * 0.4, w, e)) * gate * min(1.0, 0.012 / fw);
            a *= mix(1.0, mix(0.86, 1.06, id), gate);       // (each plate its own shade, and settled its own way)
            a = mix(a, a * 0.22, cr);
            lvl = mix(lvl, lvl * mix(0.55, 1.05, id), gate) * (1.0 - cr);
            gloss *= 1.0 - 0.5 * cr;
        }
        float cell = floor(s / 53.0), r = rm_hw_hash(cell * 4.7 + lane * 17.0);
        if (r > 0.72) {                                     // a pothole, in some 53 m stretches: in a wheel track
            float r2 = rm_hw_hash(cell * 2.9 + 1.0), r3 = rm_hw_hash(cell * 6.1 + 3.0);
            float yc = one ? (d < 0.0 ? -0.80 : 0.80) : lane * (1.95 + (r3 > 0.5 ? 0.85 : -0.85));
            vec2 q = p - vec2((cell + 0.25 + 0.5 * r2) * 53.0, yc);
            float dist = length(q * vec2(0.7, 1.0)) + (noise2(q * 6.0 + cell) - 0.5) * 0.14 - (0.20 + 0.22 * r3);
            float in_h = (1.0 - smoothstep(-0.03 - fw, fw, dist)) * cl;
            float rim = (1.0 - smoothstep(0.0, 0.12, abs(dist))) * cl;
            a = mix(a, a * 0.70, rim * (1.0 - in_h));       // (the broken rim)
            a = mix(a, vec3(0.085, 0.078, 0.070) * (0.6 + 0.8 * hgt), in_h);          // the base course: grit
            gloss = mix(gloss, 0.05, in_h);
            lvl = mix(lvl, 0.0, in_h);
        }
    }
    // Dust and grit toward the edge: it lies in the pores.
    // (beyond the edge - a junction's mouth, a mesh's apron or forecourt: road_mesh.glsl - wheels cross again: the
    //  dust is the edge's, a band, not all there is from the edge on; 2026-12-04)
    // (a mesh's asphalt - mk.x < 0 - beyond the band: open paving, none. A fifth of the dust stayed on it everywhere:
    //  a car park, an access road and a mouth's apron a tenth to a sixth brighter than the road's lanes - the
    //  "albedo gap" of 2026-12-04. In a junction's mouth: g_hw_dust.)
    float dusty = smoothstep(4.2, 5.4, ad) * (1.0 - (mk.x < 0.0 ? 1.0 : 0.8) * smoothstep(5.6, 7.6, ad)) * (0.45 + 0.55 * noise2(vec2(s * 0.08, lane * 2.0 + 1.0))) * g_hw_dust;
    a = mix(a, vec3(0.21, 0.19, 0.16) * (1.25 - 0.6 * hgt), dusty * 0.55);
    gloss *= 1.0 - 0.6 * dusty;
    {   // Markings: thermoplastic, 15 cm - a solid line 3.75 m out on each side, a broken one
        // (3 m of every 12) down the middle; ragged at the edge, chipped off the stone tops and
        // worn where the wheels cross.
        float pw = max(fw, 0.01);
        float jit = (tile_noise2(wp, 11.0, vec2(0.0)) - 0.5) * 0.014 * near;
        float e = one ? clamp((0.05 + jit - abs(ar - 1.74)) / pw + 0.5, 0.0, 1.0) * min(1.0, 0.10 / pw)
                      : clamp((0.075 + jit - abs(ad - 3.75)) / pw + 0.5, 0.0, 1.0) * min(1.0, 0.15 / pw);
        float dx = abs(fract(s / 12.0) * 12.0 - 1.5);
        float c = clamp((0.075 + jit - ad) / pw + 0.5, 0.0, 1.0) * min(1.0, 0.15 / pw) * clamp((1.5 - dx) / (pw * 3.0) + 0.5, 0.0, 1.0);
        float paint = mk.x < 0.0 ? 0.0 : max(one ? e * mk.x : max(e * mk.x, c), mk.y);      // (mk.x 0: a dirt road's apron - no paint)
        float wear = smoothstep(0.42, 0.82, tile_noise2(wp, 1.7, vec2(7.0)) * 0.55 + tile_noise2(wp, 23.0, vec2(0.0)) * 0.25 * near + hgt * 0.35 * near + 0.10);
        paint *= 1.0 - mix(0.22, 0.80 * wear, near);
        a = mix(a, vec3(0.50, 0.50, 0.47) * mix(0.85, 1.0, tile_noise2(wp, 0.8, vec2(0.0))), paint);
        gloss = mix(gloss, 0.38, paint);
    }
    return a;
}

#include "road_sheen.glsl"
#endif
