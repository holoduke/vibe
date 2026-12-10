// water_course.glsl - water above the sea: the streams (CPU twin: src/engine/water_course.cpp -
// keep the two in step). Their points come from the scene block (scene_ubo.glsl stream_*):
// x, z, the water surface, the channel's half width (negative: a STEP ends at this point); the
// courses one after the other, each its own range of points and boxes (stream_crange; the lines
// themselves: assets/world/home.streams).
// Along a segment the surface runs evenly, or - for a step - lies level (the pool) and drops at
// the lower end, its lip wandering up and down the stream across the width (wc_n1 of the
// distance across). Included by terrain_rm_noise_road.glsl (after scene_ubo.glsl) and cube.frag.

struct WcAt {
    bool  on;       // within the carve's reach (40 m)
    float dist;     // m from the centre line
    float surf;     // the water surface here
    float hw;       // the channel's half width
    float depth;    // its depth under the surface
    float slope;    // the surface's fall per metre downstream
    float f;        // 0 at the spring .. 1 at the mouth (by points)
    vec2  dir;      // the way it flows
    float lat;      // m across from the centre line (left of the flow > 0)
    float seg;      // segment + how far along it
    float foot;     // 0..1: in the boiling pool at a step's foot
    float drop;     // the height of the step this segment ends in (0: a run)
    float sslope;   // the run's slope smoothed across the points (for shading: no line where a pool meets a sheet)
    float seam;     // how far (in the reach key) the next segment's region begins: two reaches of the course side by side (a bend doubling back)
    float surf1, surf2;     // ... this segment's own surface and that one's, before they are blended (the bank between them: wc_stream_carve)
    // THE PATTERNS' FRAME, smooth across the joints (2026-11-28, the owner's crease across the pool from the fall's
    // foot - VIBE_RM_SKIP=134217728 showed it on a segment boundary): `seg` x 8 and `lat` belong to the segment that
    // holds the point and jumped where that changed - the carried streaks and ripples were cut along a line. Here,
    // within a few metres of each joint, the two segments' frames (each line carried on past the joint) and their
    // directions are blended: fx metres down (8 a segment, as before), fy metres across, fdir the way it flows.
    float fx, fy;
    vec2  fdir;
    ivec2 rng;      // the points of the course this is on: first, last (its mouth: stream_pts[rng.y])
};

// The course holding point k: its first and last point (water_course.cpp run_of).
ivec2 wc_range(int k) {
    int nc = int(scene.stream_info.w + 0.5);
    for (int c = 0; c < nc; ++c) {
        ivec2 r = ivec2(scene.stream_crange[c].xy + 0.5);
        if (k >= r.x && k <= r.y) return r;
    }
    return ivec2(0, max(int(scene.stream_info.x + 0.5) - 1, 0));
}

// 1D value noise from an integer hash (water_course.cpp n1: the same bits).
float wc_h1(int i) {
    uint v = uint(i) * 0x9E3779B1u;
    v ^= v >> 15; v *= 0x85EBCA6Bu; v ^= v >> 13;
    return float(v >> 8) * (1.0 / 16777216.0);
}
float wc_n1(float x) {
    float fl = floor(x), f = x - fl;
    int i = int(fl);
    float u = f * f * (3.0 - 2.0 * f);
    return mix(wc_h1(i), wc_h1(i + 1), u);
}

// The channel's depth at point k (water_course.cpp depth_pt): deep in pools and runs, a thin
// sheet (0.22 m) where the water runs down steep ground.
float wc_seg_slope(int j, ivec2 R) {
    if (j < R.x || j >= R.y) return 0.0;
    if (scene.stream_pts[j + 1].w < 0.0) return 0.0;
    return (scene.stream_pts[j].z - scene.stream_pts[j + 1].z) / max(distance(scene.stream_pts[j].xy, scene.stream_pts[j + 1].xy), 1e-3);
}
float wc_depth_pt(int k, ivec2 R, vec2 dl) {
    float sheet = smoothstep(0.06, 0.12, max(wc_seg_slope(k - 1, R), wc_seg_slope(k, R)));
    return mix(mix(dl.x, dl.y, float(k - R.x) / float(max(R.y - R.x, 1))), min(0.38, dl.x), sheet);
}

// The boiling pool at a step's foot along segment k at u (the first metres after a step; it fades out
// before its segment ends: the next segment has none, and on a short one the churn, foam and cloud
// stopped in a straight line - the owner's hard border below the fall). water_course.cpp seg_foot.
float wc_seg_foot(int k, float u, ivec2 R) {
    if (k <= R.x || scene.stream_pts[k].w >= 0.0) return 0.0;
    vec4 P0 = scene.stream_pts[k];
    float L = distance(P0.xy, scene.stream_pts[k + 1].xy);
    return exp(-u * L / 4.0) * smoothstep(0.0, 1.2, u * L) * min((scene.stream_pts[k - 1].z - P0.z) / 1.2, 1.0) * (1.0 - smoothstep(max(L - 2.5, 0.5), L, u * L));
}
// The course's slope round segment k at u (the steepest of it and its neighbours, along it).
float wc_seg_sslope(int k, float u, ivec2 R) {
    return mix(max(wc_seg_slope(k - 1, R), wc_seg_slope(k, R)), max(wc_seg_slope(k, R), wc_seg_slope(k + 1, R)), u);
}

// A step's face along segment k (L long, dropping `drop`) for the point `lat` across it (hw: the half
// width at the lip): where the face begins (a, m along) and how long it is (fl). (2026-11-28, the
// owner: "the waterfalls are often a very straight line where they go down - make them bend nicely".
// The lip was a line straight across the width, wandering 0.9 m; now as a real fall's: set back in
// the middle (a horseshoe - the lip wears back fastest where most water goes over), wandering at two
// sizes, and the water arcs out further in some tongues than in others (fl varies across). Kept
// inside the segment: a + fl <= L, or the surface would jump at its end. water_course.cpp fall_lip.)
void wc_fall_lip(int k, float lat, float hw, float drop, float L, out float a, out float fl) {
    fl = min(drop > 1.2 ? clamp(0.35 * drop, 0.6, 1.3) : clamp(drop * 0.5, 0.4, 2.0), 0.6 * L);
    fl *= mix(0.75, 1.3, wc_n1(lat * 1.4 + float(k) * 5.3));
    fl = min(fl, 0.6 * L);
    float shift = 1.3 * (wc_n1(lat * 0.6 + float(k) * 3.17) - 0.5) * 2.0 + 0.45 * (wc_n1(lat * 1.9 + float(k) * 7.1) - 0.5) * 2.0;
    float x = clamp(lat / max(hw, 0.5), -1.0, 1.0);
    float hs = min(0.25 * L, 0.5 + 0.3 * drop) * (1.0 - x * x);
    a = clamp(L - fl - 0.9 + shift - hs, 0.5, max(L - fl - 0.02, 0.5));
}
// The face's shape, 0..1 down it at t (and its slope per unit t): a real fall (over 1.2 m) leaves its
// lip level and plunges, easing a little into the pool (1.6 t^2 - 0.6 t^3: it no longer meets the pool
// at its steepest, a hard crease); a small step is the S of a cascade.
float wc_fall_shape(float drop, float t, out float dshape) {
    if (drop > 1.2) { dshape = 3.2 * t - 1.8 * t * t; return t * t * (1.6 - 0.6 * t); }
    dshape = 6.0 * t * (1.0 - t);
    return t * t * (3.0 - 2.0 * t);
}

// How far along a step's segment k the point wp is (m), measured to the plane through its foot joint along
// the joint's bisector - not by the projection on the segment. (2026-11-28: where the course bends at the
// step, a point beside the pool, on the bend's outer side, projected onto the face's segment AHEAD of its
// lip; the seam's blend took half that lip-level water in, and with the lip's wander across the width the
// pool stood up in a row of glassy peaks in front of the sheet. Measured to the bisector, both segments
// agree on which side of the step a point lies, and the face line turns with the bend.) water_course.cpp
// fall_x, the same.
float wc_fall_x(int k, vec2 wp, float u, float L, ivec2 R) {
    if (k + 2 > R.y) return u * L;
    vec2 P1 = scene.stream_pts[k + 1].xy;
    vec2 da = normalize(P1 - scene.stream_pts[k].xy + vec2(1e-6, 0.0)), db = normalize(scene.stream_pts[k + 2].xy - P1 + vec2(1e-6, 0.0));
    vec2 bis = normalize(da + db + vec2(1e-5, 0.0));
    return clamp(L + dot(wp - P1, bis) / max(dot(bis, da), 0.5), 0.0, L);
}
// The surface along segment k at u for the point wp (the lip of a step wanders with wp's distance across)
// - wc_stream_at's own rule, for the second segment it blends with at a seam.
float wc_seg_surf(int k, float u, vec2 wp) {
    ivec2 R = wc_range(k);
    vec4 P0 = scene.stream_pts[k], P1 = scene.stream_pts[k + 1];
    float L = distance(P0.xy, P1.xy);
    vec2 dir = (P1.xy - P0.xy) / max(L, 1e-4);
    float lat = dot(wp - P0.xy, vec2(-dir.y, dir.x));
    float drop = P0.z - P1.z;
    if (P1.w < 0.0 && drop > 0.05) {
        float a, fl, ds;
        wc_fall_lip(k, lat, abs(P1.w), drop, L, a, fl);
        float t = clamp((wc_fall_x(k, wp, u, L, R) - a) / fl, 0.0, 1.0);
        return P0.z - drop * wc_fall_shape(drop, t, ds);
    }
    return P0.z - drop * u;
}

WcAt wc_stream_at(vec2 wp) {
    WcAt r;
    r.on = false; r.dist = 1e9; r.surf = 0.0; r.hw = 0.0; r.depth = 0.0; r.slope = 0.0; r.f = 0.0; r.dir = vec2(1.0, 0.0);
    r.lat = 0.0; r.seg = 0.0; r.foot = 0.0; r.drop = 0.0; r.sslope = 0.0; r.seam = 1e9; r.surf1 = 0.0; r.surf2 = 0.0; r.fx = 0.0; r.fy = 0.0; r.fdir = vec2(1.0, 0.0);
    r.rng = ivec2(0);
    int n = int(scene.stream_info.x + 0.5);
    if (n < 2) return r;
    float best = 1e18, bu = 0.0, bkey = 1e18;
    int bk = -1, bc = 0;
    float bkey2 = 1e18, bu2 = 0.0;      // (the runner-up: the surface is blended with it near the seam)
    int bk2 = -1;
    float bkey3 = 1e18, bu3 = 0.0;      // (and the third: where the runner-up is the next segment of the same reach, this may be the other reach across a bend)
    int bk3 = -1;
    // The segment that holds wp is the one wp lies DEEPEST inside the reach of (its distance less
    // an estimate of its reach: the half width, the depth's bank, the margin - water_course.cpp at,
    // keep in step), not merely the nearest: where two segments' nearest regions met (a bend, the
    // course doubling back) the nearest one's reach could end while the other's water stood there,
    // and the water was cut along the straight line between the regions (the owner's straight edge
    // by the rapid). VIBE_NO_STREAM_SEAM_FIX=1 (water_wet bit 256): the nearest, as before.
    bool reach_pick = (int(scene.water_wet.x + 0.5) & 256) != 0;
    // (course by course, its own box first: away from every course a point costs one test a course)
    int nc = int(scene.stream_info.w + 0.5);
    for (int c = 0; c < nc; ++c) {
      vec4 CB = scene.stream_course[c];
      if (wp.x < CB.x || wp.y < CB.y || wp.x > CB.z || wp.y > CB.w) continue;
      ivec4 CR = ivec4(scene.stream_crange[c] + 0.5);
      float dl0 = scene.stream_cdepth[c].x, dl1 = scene.stream_cdepth[c].y, inv_n = 1.0 / float(max(CR.y - CR.x, 1));
      for (int j = 0; j < CR.w; ++j) {
        vec4 B = scene.stream_box[CR.z + j];
        if (wp.x < B.x || wp.y < B.y || wp.x > B.z || wp.y > B.w) continue;
        int k0 = CR.x + j * 8, k1 = min(k0 + 8, CR.y);
        for (int k = k0; k < k1; ++k) {
            vec2 a = scene.stream_pts[k].xy, ab = scene.stream_pts[k + 1].xy - a;
            float u = clamp(dot(wp - a, ab) / max(dot(ab, ab), 1e-6), 0.0, 1.0);
            vec2 dv = wp - (a + ab * u);
            float d2 = dot(dv, dv);
            float key = d2;
#ifndef WC_NO_REACH
            if (reach_pick) {
                float ra = mix(abs(scene.stream_pts[k].w), abs(scene.stream_pts[k + 1].w), u) + 1.18 * mix(dl0, dl1, (float(k - CR.x) + u) * inv_n) + 0.35;
                key = sqrt(d2) - ra;
            }
#endif
            if (key < bkey) { bkey3 = bkey2; bk3 = bk2; bu3 = bu2; bkey2 = bkey; bk2 = bk; bu2 = bu; bkey = key; best = d2; bk = k; bu = u; bc = c; }
            else if (key < bkey2) { bkey3 = bkey2; bk3 = bk2; bu3 = bu2; bkey2 = key; bk2 = k; bu2 = u; }
            else if (key < bkey3) { bkey3 = key; bk3 = k; bu3 = u; }
        }
      }
    }
    if (bk < 0 || best > 1600.0) return r;
    ivec2 R = ivec2(scene.stream_crange[bc].xy + 0.5);
    vec2  DL = scene.stream_cdepth[bc].xy;
    r.rng = R;
    vec4 P0 = scene.stream_pts[bk], P1 = scene.stream_pts[bk + 1];
    float L = distance(P0.xy, P1.xy);
    r.dir = (P1.xy - P0.xy) / max(L, 1e-4);
    r.lat = dot(wp - P0.xy, vec2(-r.dir.y, r.dir.x));
    float drop = P0.z - P1.z;
    if (P1.w < 0.0 && drop > 0.05) {
        float a, fl, ds;
        wc_fall_lip(bk, r.lat, abs(P1.w), drop, L, a, fl);      // (a real fall drops nearly sheer: water_course.cpp)
        float t = clamp((wc_fall_x(bk, wp, bu, L, R) - a) / fl, 0.0, 1.0);
        r.surf = P0.z - drop * wc_fall_shape(drop, t, ds);
        r.slope = drop * ds / fl;
        r.drop = drop;
    } else {
        r.slope = drop / max(L, 1e-3);
        r.surf = P0.z - drop * bu;
    }
    // THE SEAM (2026-11-27, the owner's straight water edge by the rapid - VIBE_DEBUG_STREAM_EDGE showed
    // it): where the region one segment holds meets another's, their surfaces differ (across a bend,
    // at a step), so the surface JUMPED along the straight line between them; the hit's search then
    // ended on the jump, took it for the water's edge and drew the ground. Within 1.2 m of the seam
    // (in the reach key) the two are blended, half and half on the seam itself: one continuous
    // surface. water_course.cpp at(), the same.
    r.surf1 = r.surf; r.surf2 = r.surf;
#ifndef WC_NO_REACH
    if (reach_pick && bk2 >= 0 && bkey2 - bkey < 1.6) {
        float s2 = wc_seg_surf(bk2, bu2, wp);
        // (2026-11-28: smoothstep, not linear - a linear weight left a kink in the surface's slope at the blend's two
        //  ends and the light showed it as a line across the pool, the owner's crease from the fall's foot)
        if (bkey2 - bkey < 1.2) r.surf = mix(r.surf, s2, 0.5 - 0.5 * smoothstep(0.0, 1.2, bkey2 - bkey));
    }
    // (the bank between two reaches: only one that is not a neighbour - two segments meeting at a step
    //  differ by its drop too; the runner-up, or else the third)
    if (reach_pick) {
        int ko = bk2 >= 0 && abs(bk2 - bk) >= 3 ? bk2 : (bk3 >= 0 && abs(bk3 - bk) >= 3 ? bk3 : -1);      // (three segments apart along the course at least: an ordinary bend's inside touches the segment two on)
        float keyo = ko == bk2 ? bkey2 : bkey3;
        if (ko >= 0 && keyo - bkey < 1.6) { r.seam = keyo - bkey; r.surf2 = wc_seg_surf(ko, ko == bk2 ? bu2 : bu3, wp); }
    }
#endif
    // (the foot fades out before its segment ends: the next segment has none, and on a short one the
    //  churn, foam and cloud stopped in a straight line - the owner's hard border below the fall)
    r.foot = wc_seg_foot(bk, bu, R);
    r.sslope = wc_seg_sslope(bk, bu, R);
#ifndef WC_NO_REACH
    // (2026-11-28, the owner: "still a visible seam where the white foam stops". The surface was
    //  blended across the seam, the foam's terms were not: the foot's churn and the slope's white
    //  water belonged to the one segment holding the point and stopped on the straight line between
    //  the regions. Now blended with the runner-up as the surface is. water_course.cpp at(), the same.)
    if (reach_pick && bk2 >= 0 && bkey2 - bkey < 1.2) {
        float w2 = 0.5 - 0.5 * smoothstep(0.0, 1.2, bkey2 - bkey);
        ivec2 R2 = wc_range(bk2);
        r.foot = mix(r.foot, wc_seg_foot(bk2, bu2, R2), w2);
        r.sslope = mix(r.sslope, wc_seg_sslope(bk2, bu2, R2), w2);
    }
#endif
    r.on = true;
    r.dist = sqrt(best);
    r.hw = mix(abs(P0.w), abs(P1.w), bu);
    r.seg = float(bk) + bu;
    r.f = (r.seg - float(R.x)) / float(max(R.y - R.x, 1));
    r.depth = mix(wc_depth_pt(bk, R, DL), wc_depth_pt(bk + 1, R, DL), bu);
    // the patterns' frame (see the struct): the joint nearer the point, the segments a (before it) and b (after)
    {
        r.fx = r.seg * 8.0; r.fy = r.lat; r.fdir = r.dir;
        const int ja = bu < 0.5 ? bk - 1 : bk;
        if (ja >= R.x && ja + 2 <= R.y) {
            const vec2 A0 = scene.stream_pts[ja].xy, J = scene.stream_pts[ja + 1].xy, B1 = scene.stream_pts[ja + 2].xy;
            const float La = max(distance(A0, J), 1e-3), Lb = max(distance(J, B1), 1e-3);
            const vec2 da = (J - A0) / La, db = (B1 - J) / Lb;
            const vec2 bis = normalize(da + db + vec2(1e-5, 0.0));
            const float R = min(4.0, 0.45 * min(La, Lb));
            const float w = smoothstep(-R, R, dot(wp - J, bis));
            const float xa = (float(ja) + dot(wp - A0, da) / La) * 8.0, xb = (float(ja + 1) + dot(wp - J, db) / Lb) * 8.0;      // (each line carried on past the joint)
            const float ya = dot(wp - A0, vec2(-da.y, da.x)), yb = dot(wp - J, vec2(-db.y, db.x));
            r.fx = mix(xa, xb, w); r.fy = mix(ya, yb, w);
            r.fdir = normalize(mix(da, db, w) + vec2(1e-5, 0.0));
        }
    }
    return r;
}

// The last point (a course's mouth) nearest p within r m, -1 if none (the confluence's look: terrain_rm_main_water.glsl).
int wc_near_mouth(vec2 p, float r) {
    int nc = int(scene.stream_info.w + 0.5), best = -1;
    float bd = r * r;
    for (int c = 0; c < nc; ++c) {
        int m = int(scene.stream_crange[c].y + 0.5);
        vec2 e = p - scene.stream_pts[m].xy;
        if (dot(e, e) < bd) { bd = dot(e, e); best = m; }
    }
    return best;
}

// The channel's half width at the bed on this side (water_course.cpp bank_hw), and how far the
// water can reach (wet_reach: the bank's foot + the bank up to the surface + a margin).
float wc_bank_hw(WcAt A) { return A.hw * (0.85 + 0.4 * wc_n1(A.seg * 0.7 + (A.lat >= 0.0 ? 37.0 : 0.0))); }
float wc_wet_reach(WcAt A) { return wc_bank_hw(A) + 0.65 * A.depth / 0.55 + 0.35; }

// The channel cut into the ground height h (water_course.cpp carve): its banks wander in and out
// (each side its own way) and rise gently; the bed shallows toward them. The rounding where the
// bank meets the land is never deeper than half the meeting point's height above the water (a
// fixed 4 m one dug the ground under the surface: a slab of water with a cut edge).
float wc_stream_carve(float h, vec2 wp) {
    if (scene.stream_info.x < 1.5) return h;
    WcAt A = wc_stream_at(wp);
    if (!A.on) return h;
    float hw = wc_bank_hw(A);
    float e = max(A.dist - hw, 0.0);
    float bed = A.surf - A.depth * (1.0 - 0.35 * smoothstep(0.5, 1.0, A.dist / max(hw, 0.1)));
    float cap = bed + e * 0.55 + max(e - 2.5, 0.0) * 0.45 + 0.25 * max(e - 24.0, 0.0) * max(e - 24.0, 0.0);      // (the side climbs ever faster from 24 m out: water_course.cpp rim_rise)
    float kr = clamp(2.0 * (min(cap, h) - A.surf), 0.0, 4.0);
    float r = min(cap, h);
    if (kr >= 1e-4) {
        float t = clamp(0.5 + 0.5 * (cap - h) / kr, 0.0, 1.0);
        r = mix(cap, h, t) - kr * t * (1.0 - t);
    }
    // The bank that holds the water (water_course.cpp bank_lift - keep in step): where the land
    // beside the channel lies under the surface, the bank's profile is built up to 0.15 m over the
    // surface at the reach, falling 0.5 m a metre beyond it; not at the mouth.
    float k = smoothstep(0.2, 0.6, A.surf - scene.stream_pts[A.rng.y].z);
    if (k > 0.0) {
        float top = A.surf + 0.15 - 0.5 * max(A.dist - wc_wet_reach(A) - 1.0, 0.0);
        r = max(r, min(cap, top) - (1.0 - k));
    }
    // THE BANK BETWEEN TWO REACHES (2026-11-28): where the course doubles back and two reaches at
    // different levels lie side by side (more than 35 cm apart), a narrow bank stands between them
    // just over the higher water - the two surfaces met in a straight line with a sliver of water
    // standing between them. water_course.cpp carve, the same.
    if (A.seam < 1.6 && abs(A.surf1 - A.surf2) > 0.35)
        r = max(r, mix(r, max(A.surf1, A.surf2) + 0.2, (1.0 - smoothstep(0.7, 1.6, A.seam)) * smoothstep(0.35, 0.6, abs(A.surf1 - A.surf2))));
    // (the other segments' banks - water_course.cpp carve's others() - are on the CPU side only:
    //  the stream lies on the home tile, whose ground is the CPU's height grid; here they ran the
    //  terrain shader past SPIR-V's id limit)
    // (over the last 6 m of the 40 m reach the carve fades to the land: no wall where the land
    //  stands higher than the side - water_course.cpp reach_fade)
    return mix(r, h, smoothstep(34.0, 40.0, A.dist));
}

// The stream's water surface at wp when wp lies within its wet reach, else -1e9
// (water_course.cpp stream_surface).
float wc_stream_surface(vec2 wp) {
    if (scene.stream_info.x < 1.5) return -1e9;
    WcAt A = wc_stream_at(wp);
    // (past the reach the surface sinks 1 m per metre for 1.5 m - water_course.cpp stream_surface:
    //  the water ends where it meets the ground through the 8 cm depth fade, not in a straight cut)
    if (!A.on) return -1e9;
    float over = A.dist - wc_wet_reach(A);
    return over < 1.5 ? A.surf - max(over, 0.0) : -1e9;
}
