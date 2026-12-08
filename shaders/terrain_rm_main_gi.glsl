// Part of main() in terrain_raymarch.frag: bounce light (path-traced GI), the lamps and other local lights, the final colour.
// Not a file of its own - it is included in the middle of main() and uses its local
// variables (ro, rd, t, pos, nor, col, ...). Split off only to keep that file readable;
// the order of the parts is the order of the #include lines there.

    // === Path-traced GI on the raymarched terrain =================
    // Mirrors cube.frag's GI loop: stratified cosine-hemisphere
    // samples, N_bounces of throughput tracking, sun-shadow rays at
    // bounce hits up to gi_shadow_max_bounce, sky fallback on miss.
    // The terrain BLAS is skipped (mask 0x02) for the bounce closest
    // hits — we only want castle/dyn-prop bounce contributions; a
    // procedural-terrain self-bounce would need running getMaterial
    // at the hit point which is much more expensive than the BLAS
    // material lookup. The sun-shadow ray FROM a bounce hit uses
    // mask 0x01 (the standard shadow-caster mask) so the terrain
    // CAN occlude the sun for a castle wall hit deep in a valley.
    //
    // Energy: cosine-weighted sampling makes each hit's contribution
    // = albedo * Li (the BRDF/π and cos/π factors cancel). We tag
    // the raw GI with the surface albedo (`mate`) at the end — same
    // structure as cube.frag — and lerp toward a smooth sky-at-N
    // estimate by `gi_softener` for low-sample noise control.
    // THE WET BAND above the waterline (shore_wet.glsl, the reference's rule): linear over W above
    // max(the authored top, the solver's surface - 0.1 W), the sea's swash and dry line, a ragged
    // top; the albedo darkened as a * saturate(0.5 - 0.5 luma), the gloss in the rain block below
    // (a mirror at the line). Here - after the baked ground texture - so the moving line is never
    // baked; before the bounce light, which takes this albedo.
    float sw_line = -1e9, sw_swash_edge = 0.0;
    float sw_w = sw_terrain_band(pos, sw_line, sw_swash_edge);
    if (sw_w > 0.0) mate = sw_wet_albedo(mate, sw_wet_m(sw_w));
    vec3 gi_indirect = vec3(0.0);
    // Terrain GI sample count capped (was scene.rt_flags2.x directly).
    // 17+ samples * (1 BLAS hit + bounce shadow ray) per pixel was the
    // dominant per-frame RT cost and the smoking gun for the GPU TDR
    // observed during long idle frames as the TLAS grew with streamed
    // dyn-props. Slider still controls; we just clamp to 6 for the
    // raymarched terrain path. Cube.frag GI uses the full slider.
    int N_gi_user = scene.rt_flags2.x;
    int N_gi_cap  = max(0, int(scene.terrain_rt_extra.y));
    // Distance-LOD on sample count: rt_lod_t goes 1→0 across the
    // RT-LOD distance band. Scale the GI sample count smoothly so
    // mid-distance pixels pay 4 rays instead of the full 16, and
    // pixels just inside the LOD cliff pay 1. Avoids the binary
    // "full N or skip" cliff that produced visible noise rings.
    int N_gi_full = (N_gi_user > 0) ? min(N_gi_user, N_gi_cap) : 0;
    int N_gi = (N_gi_full > 0 && do_rt)
                ? max(1, int(ceil(float(N_gi_full) * rt_lod_t)))
                : 0;
    // Under DLSS Ray Reconstruction (rt_flags.x bit 1) the seed changes every frame and the
    // denoiser averages over time: half the rays a frame, as for the sun's shadow rays.
    if ((scene.rt_flags.x & 2) != 0) N_gi = (N_gi + 1) / 2;
    // Same pattern as the PCSS gate: gi_indirect is multiplied by
    // scene.rt_params2.x (the GI strength slider) at line ~2313 so
    // strength=0 makes the whole loop's output zero. Bail before the
    // ray fire instead of burning N_gi × N_bounces ray-queries to
    // produce a value that's about to be multiplied away.
    if (N_gi > 0 && scene.rt_params2.x > 1e-3) {
        int N_bounces     = max(1, int(scene.terrain_rt_extra.w));
        int gi_shadow_max = int(scene.rt_lod.z);
        // GI search radius — driven directly by the user's slider.
        // Earlier we forced a min of 80m so first-bounce rays could
        // reach distant castle walls, but combined with N_gi samples
        // the long-ray BLAS traversal pushed total per-frame work
        // over the GPU TDR threshold. Crank gi_radius in the UI to
        // 80m+ if you want stronger color bleed.
        float gi_radius   = max(scene.rt_params2.y, 1.0);
        // Soft sky fill for bounce hits that can't see the sun. Same
        // 5%-of-sky constant as cube.frag — keeps interior bounces
        // believably dark instead of glowing from a too-bright fill.
        vec3 sky_fill = scene.sky_color.rgb * 0.05;

        // Bounce rays and the sun ray from where they land take leaf cards as solid cards
        // (settings 'foliage rays' below 'every leaf', and not in the leafless season - as the
        // far shadow ray does): in a wood each of them asked the leaf texture at every card it
        // crossed (0.7 ms of the 7.8 ms terrain pass there; the picture: 0.09 grey levels).
        bool gi_solid = scene.season.w <= 0.02 && ((scene.rt_flags.x >> 2) & 3) >= 1;
        int strata = int(ceil(sqrt(float(N_gi))));
        float inv_strata = 1.0 / float(strata);
        int  taken = 0;
        int  first_bounce_misses = 0;
        vec3 sum   = vec3(0.0);
        uvec3 gi_seed = uvec3(gl_FragCoord.xy, scene.rt_flags.w);

        // Tangent basis around `nor` is constant across all GI samples
        // — precompute once, pass to cos_hemi_basis() to skip the
        // per-sample cross+normalize+cross.
        vec3 gi_up_a = abs(nor.y) < 0.999 ? vec3(0.0, 1.0, 0.0)
                                          : vec3(1.0, 0.0, 0.0);
        vec3 gi_t    = normalize(cross(gi_up_a, nor));
        vec3 gi_b    = cross(nor, gi_t);

        // THE CACHE (2026-12-04; scene.lp_flags.x bit 512, setting gi_cache_ground, VIBE_GI_OPT bit 128): the
        // bounce light that arrives at this place is asked of the world-space cache (irradiance_cache.glsl -
        // the cells, the turn of the feeding blocks and the calm rule are the objects' pass's, deferred_lighting.frag).
        // A settled cell's value is the pixel's bounce light and no ray is traced, but in the blocks whose turn
        // it is to feed: those take ONE ray and store it. A cell without a value: every pixel of it traces, as
        // before. What is stored is what the rays below give - the mean light that arrives (gi_raw) and the
        // share of rays that reached the sky - before the ground's own colour.
#ifdef RM_GI_CACHE
        bool  gc_on = (scene.rt_flags.x & 32) != 0 && (scene.lp_flags.x & 512) != 0;
        bool  gc_hit = false, gc_trace = true, gc_coarse = false;
        vec3  gc_irr = vec3(0.0);
        float gc_sv = 1.0;
        float gc_ra = rmRand(gi_seed + uvec3(5u, 311u, 29u));
        if (gc_on) {
            int gopt = scene.lp_flags.x, gc_why;
            vec3 gc_j = vec3(rmRand(gi_seed + uvec3(1u, 57u, 211u)), rmRand(gi_seed + uvec3(2u, 131u, 5u)), rmRand(gi_seed + uvec3(3u, 7u, 163u)));
            g_ic_lvl_add = 0;
            g_ic_early = (gopt & 1048576) != 0;
            g_ic_coarse = (gopt & 524288) != 0;
            gc_hit = ic_lookup(pos, nor, gc_j, gc_ra, gc_irr, gc_sv, gc_why, gc_coarse);
            if (gc_hit) {
                uvec2 fpx = uvec2(gl_FragCoord.xy);
                // (a pixel on a coarse cell's value: one frame in 17 with one ray under the one-feeding-ray switch, as the objects'
                //  pass - deferred_lighting.frag, 2026-12-05 "forest"; it was 1 in 5 with the whole set, the cost of moving)
                bool gc_feed1 = (gopt & 262144) != 0;
                if (gc_coarse) gc_trace = ic_feeds_block(fpx, uint(scene.rt_flags.w), gc_feed1 ? 17u : 5u, 3u);
                else gc_trace = ic_feeds_block(fpx, uint(scene.rt_flags.w),
                                               ((gopt & 8192) != 0 && !g_ic_calm) ? 17u : uint(max((gopt >> 24) & 127, 5)), 3u + uint((gopt >> 6) & 3));
                if (gc_trace && (!gc_coarse || gc_feed1)) N_gi = 1;       // (it only feeds a cell the picture does not wait for)
                if (!gc_trace) N_gi = 0;
                strata = int(ceil(sqrt(float(max(N_gi, 1)))));
                inv_strata = 1.0 / float(strata);
            }
        }
#endif

        for (int sy = 0; sy < strata && taken < N_gi; ++sy) {
            for (int sx = 0; sx < strata && taken < N_gi; ++sx) {
                float r1 = rmRand(gi_seed + uvec3(taken, 73u, 11u));
                float r2 = rmRand(gi_seed + uvec3(taken, 91u, 47u));
                float u1 = (float(sx) + r1) * inv_strata;
                float u2 = (float(sy) + r2) * inv_strata;

                vec3 ray_dir    = cos_hemi_basis(u1, u2, nor, gi_t, gi_b);
                vec3 ray_origin = pos + nor * 0.05;
                vec3 throughput = vec3(1.0);
                vec3 path       = vec3(0.0);

                for (int b = 0; b < N_bounces; ++b) {
                    float t_hit;
                    int   inst_id;
                    int   prim_id;
                    g_rq_leaf_solid = gi_solid;
                    bool gi_hit = closest_hit_material_no_terrain(ray_origin, ray_dir, gi_radius, t_hit, inst_id, prim_id);
                    g_rq_leaf_solid = false;
                    if (!gi_hit) {
                        // BLAS miss → sky in this direction. Bound by
                        // the halo's pow(8) so no fireflies. Terrain
                        // self-occlusion is intentionally NOT checked
                        // here — for short gi_radius (~20 m) on flat
                        // terrain the heightfield march false-blocks
                        // sky-bound rays, killing the GI signal. AO
                        // already carries terrain occlusion via the
                        // ambient term; GI keeps its sky-escape
                        // contribution undamped.
                        path += throughput * sample_sky(ray_dir);
                        if (b == 0) ++first_bounce_misses;
                        break;
                    }
                    int mat_idx = (inst_id == kStaticBlasSentinel)
                                    ? (prim_id / kCubeTrisPerBox)
                                    : inst_id;
                    Material m  = materials[mat_idx];
                    vec3 hit_pos = ray_origin + ray_dir * t_hit;
                    // No vertex normal in ray queries; -ray_dir is a
                    // good local approximation for cosine sampling
                    // and the sun-shadow's n·L test (matches cube.frag).
                    vec3 hit_n   = -ray_dir;

                    vec3 hit_light = sky_fill;
                    if (b < gi_shadow_max) {
                        float n_dot_sun = dot(hit_n, scene.sun_direction.xyz);
                        if (n_dot_sun > 0.0) {
                            g_rq_leaf_solid = gi_solid;
                            bool gi_sh = any_hit_shadow_caster(hit_pos + hit_n * 0.01, scene.sun_direction.xyz, 200.0);
                            g_rq_leaf_solid = false;
                            if (!gi_sh) {
                                hit_light += scene.sun_color.rgb *
                                             scene.sun_color.a * n_dot_sun;
                            }
                        }
                    }
                    path += throughput * (m.emissive.rgb +
                                          m.color.rgb * hit_light);
                    if (b + 1 >= N_bounces) break;

                    // Tint throughput by the surface albedo, kick
                    // off the next bounce in a cosine hemisphere
                    // around the approximate hit normal.
                    throughput *= m.color.rgb;
                    ray_origin  = hit_pos + hit_n * 0.01;
                    float br1 = rmRand(gi_seed + uvec3(taken * 7 + b, 31u, 17u));
                    float br2 = rmRand(gi_seed + uvec3(taken * 7 + b, 7u, 91u));
                    ray_dir = cos_hemi(br1, br2, hit_n);
                }
                sum += path;
                ++taken;
            }
        }
        vec3 gi_raw = (taken > 0) ? (sum / float(taken)) : vec3(0.0);
        // Sky visibility: fraction of FIRST-bounce rays that escaped
        // all occluders. Used to attenuate the smooth fallback so a
        // surface deep in a cavity doesn't get a bright "sky from
        // normal" lift even when the softener slider is high.
        float sky_vis = (taken > 0)
                          ? (float(first_bounce_misses) / float(taken))
                          : 1.0;
#ifdef RM_GI_CACHE
        if (gc_on && gc_trace && taken > 0) ic_store(pos, nor, gc_ra, gi_raw, sky_vis);
        if (gc_hit) { gi_raw = gc_irr; sky_vis = gc_sv; }
#endif
        // Softener: lerp toward a noise-free sky-at-normal estimate.
        // 0 = raw path-traced GI (most accurate, noisiest at low N),
        // 1 = smooth fallback (no per-pixel variance).
        // Both terms are AO-modulated AND sky_vis-modulated so corners
        // and cavities go genuinely dark regardless of softener value.
        float ao_p     = max(scene.ambient.w, 0.5);
        float occl = pow(ao, ao_p) * mix(0.4, 1.0, sky_vis);
        vec3 gi_smooth = sample_sky_atmosphere(nor) * occl;
        float soft = clamp(scene.terrain_extra.z, 0.0, 1.0);
        gi_indirect = mate * mix(gi_raw, gi_smooth, soft) *
                      scene.rt_params2.x;
        // Hard ceiling to keep a single bright bounce (e.g. a sun-
        // facing white box wall) from spiking the HDR + bloom.
        gi_indirect = min(gi_indirect, vec3(4.0));
        // Smooth-fade the GI contribution past 150 m so distant
        // terrain doesn't show a hard boundary where the loop stops.
        gi_indirect *= rt_lod_t;
    }

    vec3 lin = vec3(0.0);
    float cl_sh = cloud_shadow(pos);
    lin += dif * sha * cl_sh * scene.sun_color.rgb * scene.sun_color.a * g_rm_sun_tint;   // (g_rm_sun_tint: the hue the leaves let by - rm_rt_sun_shadow)
    // Ambient + Fresnel rim term darkened by RTAO. ao_punch pow-curves
    // the AO so > 1 makes mid-AO drop fast (corners punch dark) while
    // 1.0 keeps the original linear behaviour. Driven by the
    // 'AO darkness (raymarch terrain)' slider.
    float ao_punch  = max(scene.ambient.w, 0.5);
    float ao_shaped = pow(ao, ao_punch);
    // Sky fill. 0.35 left sun-shadowed ground almost black (far darker than
    // the mesh terrain shows the same shadow), so the shadow of a trunk or
    // rock read as a hole in the ground rather than as shade.
    // Under trees / beside objects the sky is partly covered as well: the
    // shadow of a canopy takes most of the sky fill with it (a forest
    // floor is dark, an open slope in the shade of a hill is not). Only a NEAR blocker's shadow counts
    // (rm_canopy, terrain_rm_main_light.glsl: by the blocker's distance and which way the ground faces).
    // (2026-12-01, fourth pass: in the white sandstone country the lower half of a sloping face's
    //  hemisphere is the warm sand ground, not more sky - the fill there takes the sand's light by
    //  the share of the hemisphere the ground fills (0 flat .. 0.5 upright), the sky's brightness
    //  kept: the shaded slopes read cream, not blue-grey. The objects' bounce: deferred_lighting.frag.)
    vec3 rm_fill = scene.sky_color.rgb;
    {
        float sfw = smoothstep(0.35, 0.5, sand_ground(pos.xz)) * 0.5 * (1.0 - clamp(nor.y, 0.0, 1.0));
        if (sfw > 0.001) {
            const vec3 kSandBounce = vec3(0.62, 0.51, 0.37);
            float skl = dot(rm_fill, vec3(0.299, 0.587, 0.114));
            rm_fill = mix(rm_fill, kSandBounce * (skl / dot(kSandBounce, vec3(0.299, 0.587, 0.114))), sfw);
        }
    }
    lin += amb * rm_fill * 0.75 * ao_shaped * mix(1.0, 0.30, rm_canopy);
    lin += fre * scene.sky_color.rgb * 0.25 * ao_shaped;
    vec3 prb_sun = dif * sha * cl_sh * scene.sun_color.rgb * scene.sun_color.a * g_rm_sun_tint;      // (road_probe.glsl)
    vec3 prb_fill = amb * rm_fill * 0.75 * ao_shaped * mix(1.0, 0.30, rm_canopy) + fre * scene.sky_color.rgb * 0.25 * ao_shaped;
    vec3 prb_sheen = vec3(0.0);

    // Dynamic point light (muzzle flash or the brightest explosion, same UBO
    // light the deferred pass applies to everything else - it skips this
    // pre-lit material). Objects can block it; terrain occlusion is ignored.
    if (scene.muzzle_pos.w > 0.0) {
        vec3  lv = scene.muzzle_pos.xyz - pos;
        float d  = length(lv);
        float r  = max(scene.muzzle_color.w, 0.1);
        if (d < r && distance(pos, scene.camera_pos.xyz) > 1.5) {
            vec3  Lp  = lv / max(d, 1e-3);
            float att = 1.0 - d / r; att *= att;
            float ndl = max(dot(nor, Lp), 0.0);     // no light on slopes facing away (hills behind a blast)
            if (ndl > 0.0 && att * scene.muzzle_pos.w > 0.01 && !any_hit_no_terrain(pos + nor * 0.1, Lp, max(d - 0.8, 0.05)))
                lin += scene.muzzle_color.rgb * (scene.muzzle_pos.w * att * ndl);
        }
    }
    // Hand flashlight on the ground: shadowed by objects, bushes and trees,
    // and near the camera by the lawn's own blades.
    {
        vec3 fl_dir; float fl_dist;
        vec3 fl = flashlight_at(pos, fl_dir, fl_dist);
        // (road_sheen.glsl road_graze_ndl: a beam that grazes the ground takes the surface without its grain)
        // (a baked pixel beyond home has no landscape normal of its own: the bake three levels coarser, as for the lamps below)
        vec3 n_fl = n_macro;
#if !defined(VIBE_WATER) && !defined(VIBE_BAKE) && !defined(VIBE_MARCH_ONLY) && !defined(VIBE_LITE)
        if ((fl.r + fl.g + fl.b) > 1e-4 && rm_baked && !g_nb_ok && !all(lessThan(abs(pos.xz), vec2(kHeightmapSide * 0.5 - 2.0)))) { vec3 nb; if (rm_bake_macro_n(pos, t, nb)) n_fl = nb; }
#endif
        float fl_ndl = max(road_graze_ndl(dot(nor, fl_dir), dot(n_fl, fl_dir), t), 0.0);
        if (fl_ndl > 0.0 && (fl.r + fl.g + fl.b) > 1e-4 &&
            !any_hit_no_terrain(pos + nor * 0.08, fl_dir, max(fl_dist - 0.05, 0.05))) {
            float blade_vis = 1.0;
#ifndef VIBE_WATER
            if (scene.grass_rm_params2.y > 0.5 && distance(pos, scene.camera_pos.xyz) < 20.0 &&
                grassEligibility(pos.xz, pos.y) > 0.02)
                blade_vis = mix(1.0, grass_blade_shadow(pos, fl_dir), scene.grass_rm_params2.z * 0.6 + 0.4);
#endif
            float plant_vis;
#ifndef VIBE_WATER
            FLASH_PLANT_VIS(u_clutter_shadow, pos + nor * 0.03, plant_vis)
#else
            plant_vis = 1.0;
#endif
            lin += fl * (fl_ndl * blade_vis * plant_vis);
        }
    }
    if (!vl_on()) lin += fx_lights_diffuse(pos, nor);   // tracers (no shadows; in the light list when it is on)
    // Laser bolts and gun flashes: shadowed by objects, bushes and trees, and
    // near the camera by the lawn's own blades.
    {
        int fxn = vl_on() ? 0 : int(scene.ripple_info.w + 0.5);     // (in the light list when it is on)
        for (int i = 0; i < fxn; ++i) {
            if (scene.fx_light_col[i].a < 0.5) continue;
            vec3 to = scene.fx_lights[i].xyz - pos;
            float r = scene.fx_lights[i].w;
            float d2 = dot(to, to);
            if (d2 >= r * r) continue;
            float d = sqrt(d2);
            vec3 ld = to / max(d, 1e-3);
            float w = max(0.3 + 0.7 * dot(nor, ld), 0.0);
            if (w <= 0.0) continue;
            float fall = 1.0 - d / r; fall *= fall;
            if (any_hit_no_terrain(pos + nor * 0.08, ld, max(d - 0.3, 0.05))) continue;
            float blade_vis = 1.0;
#ifndef VIBE_WATER
            if (scene.grass_rm_params2.y > 0.5 && distance(pos, scene.camera_pos.xyz) < 20.0 &&
                grassEligibility(pos.xz, pos.y) > 0.02)
                blade_vis = mix(1.0, grass_blade_shadow(pos, ld), scene.grass_rm_params2.z * 0.6 + 0.4);
#endif
            lin += scene.fx_light_col[i].rgb * (fall * w * blade_vis);
        }
    }
    // Local lights on the ground (dusk / night): lanterns' and street lamps' warm pools on the
    // road and verge, the cars' beams, floodlights, glow lights - each with a soft shadow (a ray
    // toward a random point of the light). With the light list (scene.lp_flags bit 16; lights.cpp,
    // light_list.glsl): the strongest K of this point's grid cell exactly and ONE of the rest
    // picked by weight, scaled by sum / weight (as deferred_lighting.frag) - at most K + 1 rays
    // whatever the number of lights. Off (VIBE_OLD_LIGHTS=1): the 24 slots, all looped.
    {
        vec2 lseed = gl_FragCoord.xy + vec2(float(scene.rt_flags.w & 31)) * vec2(17.13, 9.71);
        bool vl = vl_on();
        int   sh_i[4] = int[4](-1, -1, -1, -1);
        float sh_w[4] = float[4](1.0, 1.0, 1.0, 1.0);
        int   li_n = 0;
        if (vl) {
            // (all exactly when at most four reach here; else the strongest K + one stratified pick:
            //  light_list.glsl vl_select)
            int K = vl_K();
            if (K < 0) K = (scene.rt_flags.x & 2) != 0 ? 1 : 2;
            // (with the light tree - every light of the world - the light sprites too, summed:
            //  windows, signs, and every light seen from beyond the far band; vl_select_ex)
            vec3 vl_spr; int vl_pk; float vl_ws, vl_pp;
            li_n = vl_select_ex(pos, nor, nor, K, vl_ign(gl_FragCoord.xy, scene.rt_flags.w, 0.0),
                                vl_ign(gl_FragCoord.xy, scene.rt_flags.w * 5, 23.0), sh_i, sh_w, vl_spr, vl_pk, vl_ws, vl_pp);
            lin += vl_spr;
        } else {
            li_n = int(scene.lamp_info.y + 0.5);
        }
        // [road 2026-12-03] LIGHT THAT GRAZES THE GROUND (the owner, at night in a car: "much displacement at
        // 40 meters. i dont think thats realistic"). A car's lamps stand 0.7 m over the road: 40 m ahead their
        // light meets it at 1 degree, cosine 0.017. The fine normal (the asphalt's scan, the gravel, the bake's
        // texel-scale normal) turns by 0.1 and more from texel to texel - so the cosine went from 0 to seven
        // times its mean and the road looked like a sea in a storm. On a real road the grains shade each other
        // at that angle and what the eye gets is the mean over many of them: the cosine of the surface WITHOUT
        // its fine relief. So, as for a low sun (terrain_rm_main_ground.glsl, part 3): a lamp's cosine is taken
        // from the landscape's own normal as its light gets low, the fine relief left as a soft modulation
        // (at most +-30 % close by, gone by 70 m - no step anywhere); a lamp high over the ground (a street
        // lamp's pool, a floodlight) keeps the fine normal. n_lamp: n_macro where part 3 has one, else - a
        // baked pixel beyond home - the bake three levels coarser (rm_bake_macro_n), looked up once and only
        // for a pixel a lamp reaches.
        vec3 n_lamp = n_macro; bool n_lamp_set = false;
        for (int li = 0; li < li_n; ++li) {
            VlLight Lr;
            float wmul = 1.0;
            if (vl) { Lr = vl_light(sh_i[min(li, 3)]); wmul = sh_w[min(li, 3)]; }
            else {
                vec4 lamp = scene.lamp_lights[li];
                bool candle = lamp.w < 0.0;
                // (the old ground loop: a candle was a lantern here too - kept)
                Lr.pos_reach = vec4(lamp.xyz, 34.0);
                Lr.col_size  = vec4(vec3(1.0, 0.62, 0.28) * (candle ? 0.0 : lamp.w), 0.17);
                Lr.dir_cos   = vec4(0.0, 0.0, 0.0, -2.0);
                Lr.info      = vec4(5.0, float(li), 1.0, 1.0);
            }
            vec3 ld; float d;
            vec3 lc = vl_at(Lr, pos, ld, d);
            if (dot(lc, lc) <= 1e-12) continue;
            int   lfl = vl_flags(Lr);
            float lrad = Lr.col_size.w;
            if (!n_lamp_set) {
                n_lamp_set = true;
#if !defined(VIBE_WATER) && !defined(VIBE_BAKE) && !defined(VIBE_MARCH_ONLY) && !defined(VIBE_LITE)
                if (rm_baked && !g_nb_ok && !all(lessThan(abs(pos.xz), vec2(kHeightmapSide * 0.5 - 2.0)))) { vec3 nb; if (rm_bake_macro_n(pos, t, nb)) n_lamp = nb; }
#endif
            }
            float ndl_f = dot(nor, ld), ndl_m = dot(n_lamp, ld);
            ndl_f = road_graze_ndl(ndl_f, ndl_m, t);      // (road_sheen.glsl: one rule with a mesh's asphalt)
            float ndl = (lfl & VL_FLAG_GLOW) != 0 ? max(0.3 + 0.7 * ndl_f, 0.0) : max(ndl_f, 0.0);
            if (ndl <= 0.0) continue;
            if ((lfl & VL_FLAG_SHADOW) != 0) {
                float tsh;      // (a point on the lamp's disc, the ray ending clear of its fixture: light_list.glsl vl_shadow_ray)
                vec3 dsh = vl_shadow_ray(pos, Lr.pos_reach.xyz, lrad, vl_ign(gl_FragCoord.xy, scene.rt_flags.w, 1.0 + float(li) * 3.0),
                                         vl_ign(gl_FragCoord.xy, scene.rt_flags.w * 3, 2.0 + float(li) * 3.0), tsh);
                if (any_hit_no_terrain(pos + nor * 0.08, dsh, tsh)) continue;
            }
            // The lawn's own blades shade the ground from the light (the same
            // blade field the sun uses): exact near the camera, an averaged
            // darkening further out.
            float blade_vis = 1.0;
#ifndef VIBE_WATER
            if (scene.grass_rm_params2.y > 0.5) {
                float gp = grassEligibility(pos.xz, pos.y);
                if (gp > 0.02) {
                    float gstr = scene.grass_rm_params2.z;
                    float near_w = 1.0 - smoothstep(13.0, 26.0, distance(pos, scene.camera_pos.xyz));
                    blade_vis = 1.0 - 0.45 * gstr * gp * scene.grass_rm_params.w;
                    if (near_w > 0.01)
                        blade_vis = mix(blade_vis, mix(1.0, grass_blade_shadow(pos, ld), gstr * 0.6 + 0.4), near_w);
                }
            }
#endif
            float lamp_pv = 1.0;
#ifndef VIBE_WATER
            int slot = int(floor(Lr.info.y + 0.5));
            if (slot >= 0 && slot < 24) LAMP_PLANT_VIS(u_clutter_shadow, pos + nor * 0.03, slot, lamp_pv)
#endif
            lin += lc * (ndl * blade_vis * lamp_pv * wmul);
        }
    }
    vec3 col = mate * lin + gi_indirect;
    vec3 prb_lamps = lin - prb_sun - prb_fill;      // (every local light: road_probe.glsl)
    if (RMDBG(2097152)) col = vec3(0.9 * cl_sh * cl_sh);      // view: the cloud shadow map on the ground (white = open sky)
#if RM_PART == 4 || !defined(RM_PART)
    // (view: the sun on the ground - r its visibility (shadows, the far horizon), g the far horizon alone,
    //  b the cosine; white = full sun)
    bool dbg_sun = RMDBG(268435456) && !RMDBG(1073741824);      // (with 1073741824: the ruler of road_probe.glsl, below)
    if (dbg_sun) col = vec3(sha, sun_horizon_lit(u_sun_horizon, pos), dif);
    // (the sun's terms one by one, 1 = that term shadows: with 134217728 r the ground's own march,
    //  g the traced object shadow, b the contact shadow; with 67108864 r grass / clutter / stones,
    //  g the cloud shadow (1 - cl_sh), b the road / relief term (1 - rm_road_vis))
    if (dbg_sun && RMDBG(134217728)) col = vec3(dbg_sh_self, dyn_shadow, dbg_sh_cs);
    if (dbg_sun && RMDBG(67108864))  col = vec3(dbg_sh_near, 1.0 - cl_sh, 1.0 - rm_road_vis);
    // (with 33554432: the shade's light - r the AO as applied, g the sky fill's strength x 4, b the
    //  GI's x 4 (luminance), to compare with the sun's: the sun term is dif x sun intensity)
    if (dbg_sun && RMDBG(33554432)) col = vec3(ao_shaped, 4.0 * dot(amb * scene.sky_color.rgb * 0.75, vec3(0.2126, 0.7152, 0.0722)), 4.0 * dot(gi_indirect, vec3(0.2126, 0.7152, 0.0722)));
#endif
    // A highway's sheen: asphalt is matt seen from above and glares toward a low sun; the
    // polished wheel tracks and the tar more so.
    if (hw_pave > 0.001) {
        // (road_sheen.glsl: the same for a mesh's asphalt, deferred_lighting.frag)
        col += road_sheen(nor, -rd, sunDir, hw_gloss, scene.sun_color.rgb * (scene.sun_color.a * sha), scene.sky_color.rgb * ao_shaped) * hw_pave;
        prb_sheen = road_sheen(nor, -rd, sunDir, hw_gloss, scene.sun_color.rgb * (scene.sun_color.a * sha), scene.sky_color.rgb * ao_shaped) * hw_pave;
    }
    // Rain: a wet sheen on the ground and standing water in the flats.
    // A puddle is a small mirror: flat normal (plus rain rings), darker
    // bed, Fresnel reflection of the sky and a sun glint.
    {
        // The beach where the water laps: the sand is soaked (darker, a
        // thin mirror of water on it) up to a waterline that moves in and
        // out with the wavelets.
        float shore = 0.0, shore_foam = 0.0;
        if (scene.water_params.x > 0.5) {
            float tw = scene.water_params.w;
            float lap = 0.045 * sin(tw * 0.8 + pos.x * 0.31 + pos.z * 0.23) + 0.03 * sin(tw * 1.37 + pos.x * 0.83 - pos.z * 0.57);
            float above = pos.y - scene.water_params.y - lap;
            float flat_w = smoothstep(0.55, 0.85, nor.y);
            shore = (1.0 - smoothstep(0.03, 0.50, above)) * flat_w;
            shore_foam = (1.0 - smoothstep(0.0, 0.022, abs(above - 0.010))) * flat_w;
            if (SW_ON(1)) {
                // (the reference's band replaces the analytic lap: soaked and glossy as the band
                //  says, on every slope; at the sea the foam line rides the swash's edge)
                shore = sw_w;
                // (a lake's and the river's foam line on the bank: as their lace on the water - half in a
                //  breeze, broken, none on still water; it drew a thin white line along every bank)
                float sk_f = wt_sea_k(pos.xz);
                shore_foam *= mix(0.5 * smoothstep(0.2, 0.8, wt_lake()) * smoothstep(0.35, 0.75, tile_noise2(pos.xz, 0.6, vec2(11.0))), 1.0, sk_f);
                if (sw_swash_edge > 0.0) shore_foam = max(shore_foam * (1.0 - sk_f), sw_swash_edge * flat_w);
            }
            // The beach itself: bare sand with darker grit and pebbles from
            // the waterline up to about 70 cm above it (also under water).
            float beach = (1.0 - smoothstep(0.30, 0.75, above + 0.10 * tile_noise2(pos.xz, 0.9, vec2(0.0)))) * flat_w;
            if (beach > 0.01) {
                float grit = tile_noise2(pos.xz, 6.0, vec2(0.0)) * 0.6 + tile_noise2(pos.xz, 19.0, vec2(0.0)) * 0.4;
                float peb = smoothstep(0.62, 0.72, tile_noise2(pos.xz, 11.0, vec2(3.7))) * smoothstep(0.35, 0.6, tile_noise2(pos.xz, 2.3, vec2(0.0)));
                vec3 sandc = mix(scene.terrain_sand_color.rgb, vec3(0.200, 0.172, 0.125), 0.65) * mix(0.78, 1.12, grit);
                sandc = mix(sandc, vec3(0.10, 0.097, 0.09) * mix(0.6, 1.3, tile_noise2(pos.xz, 5.1, vec2(0.0))), peb * 0.8);
                if (sw_w > 0.0) sandc = sw_wet_albedo(sandc, sw_wet_m(sw_w));        // (the wet band, as on the ground it replaces)
                // Lit with a smoothed normal: sand is fine-grained, the rocky
                // relief of the ground it replaces would show through as veins.
                vec3 bn = normalize(mix(nor, vec3(0.0, 1.0, 0.0), 0.8));
                vec3 blin = scene.sun_color.rgb * scene.sun_color.a * (max(dot(bn, sunDir), 0.0) * sha * cl_sh) +
                            scene.sky_color.rgb * (0.40 * ao_shaped);
                col = mix(col, sandc * blin + gi_indirect * 0.5, beach);
            }
        }
        // WEATHER OVER TIME (weather_surface.glsl; 2026-12-01): the film the rain left less what has
        // dried - the ground is porous (rate 1.2), steep ground sheds its water, the sun dries what it
        // lies on (sha x cl_sh: its shadow here); the puddles have their own level, which outlasts the
        // film; heavy rain runs down steep ground in streams. A listed roof keeps it all dry.
        // (what is over the ground: the shelter map traced from above round the player - mesh roofs,
        //  the canopy, bridges, cars; a crown lets less rain by and dries slower - weather_shelter.cpp)
        vec2  wx_cv = (scene.weather.x > 0.01 || scene.weather.z > 0.01) ? wx_cover(pos) : vec2(0.0);
        bool  wx_roof = wx_cv.x > 0.98;
        float wx_open = (1.0 - wx_cv.x) * (1.0 - 0.6 * wx_cv.y);
        float pd = distance(pos, ro);
        float wx_rain = wx_roof ? 0.0 : wx_open * wx_wet(1.2 * mix(1.0, 1.5, 1.0 - smoothstep(0.6, 0.95, nor.y)) * mix(1.0, 0.45, wx_cv.y), sha * cl_sh);
        float wx_pl = wx_roof ? 0.0 : wx_puddle() * (1.0 - wx_cv.x) * (1.0 - 0.8 * wx_cv.y);
        vec3  wx_tilt = vec3(0.0);
        float wx_st = (wx_roof || pd > 200.0) ? 0.0 : wx_streams(pos, nor, scene.water_params.w, pd * 1.2 * scene.viewport.w, wx_tilt);
        // (the bay's sand below Shoreside - beach_place.glsl - drains: rain darkens it, but no standing water and no
        //  runnels on it; the whole flat beach was one green-mirrored pond in a shower)
        { float wx_bs = 1.0 - 0.92 * smoothstep(0.12, 0.45, beach_sand(pos.xz)); wx_pl *= wx_bs; wx_st *= wx_bs; }
        float wet = max(max(wx_rain, wx_st), shore);
        col *= mix(1.0, 0.68, max(wx_rain, wx_st) * (1.0 - shore));     // (soaked soil and stone are darker: was the palette's, descriptors.cpp)
        if ((wet > 0.01 || wx_pl > 0.01) && pd < 400.0) {
            float flatn = smoothstep(0.80, 0.95, nor.y);            // (was 0.90..0.985: almost no ground qualified)
            float pn = tile_noise2(pos.xz, 0.33, vec2(0.0)) * 0.65 + tile_noise2(pos.xz, 1.21, vec2(7.0)) * 0.35;
            float wx_pw = max(wx_pl, shore);          // (the puddles' own level: they fill and dry slower than the film)
            float thr = 0.66 - 0.34 * wx_pw;
            float puddle = flatn * smoothstep(thr, thr + 0.06, pn) * smoothstep(0.2, 0.6, wx_pw);
            float pd_flat = puddle;          // (how far the puddle's normal goes to straight up)
            if (SW_ON(4)) {
                // PUDDLES IN THE HOLLOWS (the reference's rule): the material's height h (the
                // displacement's height byte, else the scan's) is taken off the puddle noise x 1.5,
                // so water stands first in the cobbles' joints, between pebbles and in ripple
                // troughs, then spreads over the tops as the rain goes on.
                //   P = saturate((saturate(2.5 rate noise - 1.5 h) - 0.5) 2.5 + 0.5) flat
                float hb = (GND_SSDM && g_gnd_ssdm_h > 0.0) ? clamp(g_gnd_ssdm_h / kGndSsdmMax, 0.0, 1.0) : g_sw_mat_h * 0.6;
                float fl = clamp(2.0 * (nor.y - 0.5), 0.0, 1.0); fl *= fl * fl;
                float x = clamp(2.5 * wx_pl * smoothstep(0.15, 0.75, pn) - 1.5 * hb, 0.0, 1.0);
                puddle = clamp((x - 0.5) * 2.5 + 0.5, 0.0, 1.0) * fl * smoothstep(0.2, 0.6, wx_pl) * (1.0 - sw_w);
                // (height x (1 - 0.4 p): standing water flattens the relief by up to 40 %)
                if (GND_SSDM && g_gnd_ssdm_h > 0.0) g_gnd_ssdm_h = max(g_gnd_ssdm_h * (1.0 - 0.4 * puddle), 0.006 * kGndSsdmMax);
                // (the flat water normal only in the lowest texels: m^2 (1 - saturate((h' - 0.1) / 0.9))^4 > 0.8)
                float h2 = hb * (1.0 - 0.4 * puddle);
                float lo = 1.0 - clamp((h2 - 0.1) / 0.9, 0.0, 1.0); lo *= lo; lo *= lo;
                float mw = sw_wet_m(max(puddle, wet * 0.5));
                pd_flat = puddle * smoothstep(0.6, 0.8, mw * mw * lo * (0.5 + 0.5 * puddle) * 1.6) * smoothstep(0.90, 0.96, nor.y);
            } else {
            // (standing water is level: what the ground's material stands out by is scaled down in a
            //  puddle, for the screen-space displacement - the reference game's rule. Here, in the
            //  lighting, so it is the same for a baked pixel and one worked out)
            if (GND_SSDM && g_gnd_ssdm_h > 0.0) g_gnd_ssdm_h = max(g_gnd_ssdm_h * (1.0 - 0.9 * puddle), 0.006 * kGndSsdmMax);
            }
            vec3 pn_n = normalize(mix(nor, vec3(0.0, 1.0, 0.0), max(max(pd_flat, 0.5 * wet), 0.92 * shore * smoothstep(0.55, 0.85, nor.y))));
            if (puddle > 0.01 && pd < 60.0) {
                vec3 rw = water_ripples(pos.xz);
                pn_n = normalize(vec3(pn_n.x - rw.x * puddle, pn_n.y, pn_n.z - rw.y * puddle));
            }
            if (wx_st > 0.001) pn_n = normalize(pn_n + wx_tilt * wx_st);      // (a stream's rounded bead catches the light)
            vec3 rr = reflect(rd, pn_n);
            rr.y = max(rr.y, 0.03);
            float cv = clamp(dot(-rd, pn_n), 0.0, 1.0);
            float om = 1.0 - cv; float om2 = om * om;
            float Fw = 0.02 + 0.98 * om2 * om2 * om;
            vec3 skyr = sample_sky_atmosphere(normalize(rr));
            // (2026-11-29, the owner: "the river bed at the sides reflects the sun, but the sun is behind the
            //  mountains" - at sunset the wet band's mirror showed the sky's glow round the sun, orange, while
            //  the ridge hid the sun: a ray that close to the sun meets the same ridge. Dimmed by the sun's
            //  own visibility here - sha: the horizon map, the traced shadow - as it nears the sun.)
            skyr *= mix(1.0, sha, 0.9 * smoothstep(0.70, 0.97, dot(normalize(rr), sunDir)));
            float cov = scene.crater_info.y;
            skyr = mix(skyr, vec3(dot(skyr, vec3(0.2126, 0.7152, 0.0722))), cov);
            float film = max(max(puddle, 0.11 * wet * smoothstep(0.5, 0.95, nor.y)), 0.5 * wx_st);
            if (SW_ON(1)) {
                // (the band's roughness (1 - w') r: a mirror at the waterline fading up the bank;
                //  its darkening is already in the albedo, above)
                film = max(film, 0.4 * shore * shore);      // (x 0.4: at full mirror the line glinted as a white strip along the bank)
            } else {
            film = max(film, 0.40 * shore);                          // the glassy sheet on wet sand
            col *= mix(1.0, 0.70, shore * (1.0 - puddle));           // soaked sand is darker
            }
            col *= mix(1.0, 0.55, puddle);
            col += skyr * Fw * film * ao_shaped;
            float sg = max(dot(normalize(rr), sunDir), 0.0);
            float sg2 = sg * sg; float sg8 = sg2 * sg2 * sg2 * sg2;
            float sg64 = sg8 * sg8 * sg8 * sg8 * sg8 * sg8 * sg8 * sg8;
            // (2026-12-01, the owner's "flashing where the waves hit the beach, like an LED strip": the sea's swash
            //  raises the band - and with it the puddles - over the whole beach at once as each wave runs up and
            //  drains, and every puddle took the rain puddle's pin-sharp sun glint (sg^128 x 1.5): the beach lit up
            //  in sun-coloured blots along its full length and went dark again, the sharp lobe crawling with the
            //  camera's jitter. The share of the water that is the swash's (moving, rippled, gritty) takes a wide
            //  lobe of the same energy - a sheen that comes and goes with the water instead of a flash.)
            float sw_sh = wx_pw > 1e-3 ? clamp((shore - wx_pl) / wx_pw, 0.0, 1.0) : 0.0;
            float sg_n = mix(128.0, 20.0, sw_sh);
            float sg_lobe = mix(sg64 * sg64, pow(sg, sg_n) * (sg_n + 2.0) / 130.0, sw_sh);
            col += scene.sun_color.rgb * scene.sun_color.a * sg_lobe * sha * cl_sh * max(puddle, 0.12 * film) * 1.5;
            // A thin line of foam where the water runs out.
            if (shore_foam > 0.01) {
                float fb = tile_noise2(pos.xz, 9.0, vec2(scene.water_params.w * 0.4, 0.0)) * 0.6 + tile_noise2(pos.xz, 23.0, vec2(0.0)) * 0.4;
                col = mix(col, (scene.sun_color.rgb * scene.sun_color.a * (0.25 + 0.75 * sha) + scene.sky_color.rgb * 0.6) * 0.55,
                          shore_foam * smoothstep(0.48, 0.74, fb) * 0.5);
            }
        }
    }

    // Final-colour AO multiplier — dampens the WHOLE pixel (sun term
    // included) by the shaped AO, making corner darkening visibly
    // pronounced even when the sun is hitting the ground. Without
    // this, AO only modulated the ambient term which is small
    // relative to the sun, so the corner-vs-open contrast was
    // imperceptible. Mirrors the visible "darker between objects"
    // look on cube.frag — there the higher-contrast albedos plus
    // GI hit-shading make the effect read; on terrain we have to
    // fold AO into the final colour to match.
    //
    // Strength comes from the user-facing 'AO final strength' slider
    // (terrain_rt_extra.z). 0 = no extra darkening, 1 = full punch.
    // ao_shaped drives the AO contour, so the 'AO darkness' slider
    // tunes the curve and 'AO final strength' tunes how much that
    // curve actually shows up on screen.
    float ao_final_str = clamp(scene.terrain_rt_extra.z, 0.0, 1.0);
    float ao_floor     = 1.0 - ao_final_str;
    col *= mix(ao_floor, 1.0, ao_shaped);
    // From the air: beyond the range of the occlusion and shadow terms above the ground
    // was fully lit, a step brighter than the land near the camera (snow went to plain
    // white). The average of what those terms take, faded in past their range.
    col *= mix(1.0, 0.74, rm_air_look(t));

    // Contrast ('contrast (raymarch terrain)' slider): a power curve on
    // luminance around the brightness of average ground under the current
    // sun + sky, so it tracks time of day. Hue is kept (RGB scaled alike).
    {
        float rm_con = scene.grass_rm_params2.w;
        if (abs(rm_con - 1.0) > 0.005) {
            const vec3 kLum = vec3(0.2126, 0.7152, 0.0722);
            float piv = 0.12 * dot(scene.sun_color.rgb * scene.sun_color.a * 0.45 +
                                   scene.sky_color.rgb * 0.35, kLum);
            float l = dot(col, kLum);
            // Below the pivot the curve is much gentler: full strength there
            // crushed shadowed ground to black.
            float rel = max(l, 1e-5) / max(piv, 1e-4);
            // (not on the ground seen from the air, beyond the normal range: with nothing dark left in
            // it the curve only pushed sunlit snow past white)
            col *= mix(clamp(pow(rel, (rm_con - 1.0) * (rel < 1.0 ? 0.3 : 1.0)), 0.15, 4.0), 1.0, rm_air_look(t));
        }
    }

    // (the light's terms as numbers, to compare a road the ground draws with asphalt on a mesh: road_probe.glsl)
    if (RMDBG(1073741824) && RMDBG(268435456)) col = road_probe(gl_FragCoord.xy, col, mate, prb_sun, prb_fill, gi_indirect / max(mate, vec3(1e-4)), prb_sheen, ao_shaped, prb_lamps);
    // Debug viz: replace the final colour with the GI contribution
    // only (scaled). 0 = off, 1 = scaled gi_indirect, 2 = scaled raw
    // gi (no albedo modulation, no softener). Toggled from
    // Settings -> Lighting -> "GI debug viz (raymarch terrain)".
    if (scene.terrain_extra.w > 0.5) {
        col = gi_indirect * 4.0;
    }

    // Wavelength-dependent atmospheric extinction (blue attenuates
    // ~4× faster than red), with a sun-tinted fog colour near the sun
    // direction so the horizon glows warm where the sun touches it.
    // (ground_haze.glsl: the same call the trees and buildings get in deferred_lighting.frag)
    col = ground_haze(col, t, rd, sunDir);

