// The haze of distance near the ground: one formula for everything that stands in the
// landscape. The raymarched ground (terrain_rm_main_gi.glsl) and the lit geometry on it -
// trees, buildings, rocks (deferred_lighting.frag) - both call ground_haze(), so a far tree
// fades into the same air as the hill it stands on. Needs scene_ubo.glsl before it, and a
// `sampler2D u_skyview` (the atmosphere's sky-view LUT) declared by the file that includes it.

// The haze is tuned for the 1500 m seen from the ground. Beyond that (only reached from
// the air, looking down through thinner air) it grows slowly. And only the part of the ray
// inside the hazy air near the ground (2.5 km) counts: from high up most of the way down
// is through clear air.
float ground_haze_dist(float t) {
    float tl = t * min(1.0, 2500.0 / max(scene.camera_pos.y, 1.0));
    return (tl > 1500.0) ? 1500.0 + (tl - 1500.0) * 0.004 : tl;
}

// The colour of fully hazed air along rd: the sky that is seen just over the horizon that way.
// What is far enough away has this colour - so it has to be the colour of what lies behind
// it, or a far forest ends in a hard outline against the sky. It was a fixed grey (dark at
// night by a factor): by day a grey-blue band of trees in front of a brighter, bluer sky; at
// night a band LIGHTER than the sky, since the night sky is darker than the grey times that
// factor. The sky itself is right at every hour: bright and pale by day, warm toward a low
// sun, dark at night.
// (a little over the horizon and no higher than a far ridge reaches: the row of the LUT at
//  the horizon itself holds the ground's own bounce, a bright white)
vec3 ground_haze_air(vec3 rd, vec3 sun_dir) {
    if (scene.atmo_params.x > 0.5) {
// Looking DOWN (from a hill, from the air) the air between the eye and the ground is not
        // the bright band over the horizon - that band is bright because the line of sight
        // runs through hundreds of kilometres of air. A line of sight that goes down at an
        // angle crosses about as much air as one that goes up at that angle: it takes the
        // sky's colour from there (mirrored). With the horizon's colour for every downward ray
        // the land seen from 600 m up was washed out to white (2026-11-24).
        float e_rd = asin(clamp(rd.y, -1.0, 1.0));
        // (2026-12-01: an upward ray takes the sky at its own elevation - the sky drawn right behind
        //  what it meets, so a far thing converges to it. It was 0.025 rad over it: near the horizon
        //  a bluer, darker sky than the pale band behind, and a dark far tower went bluer than the sky.)
        // (at the horizon itself the 0.025 of the downward rays, so the two halves of something that
        //  stands across the horizon meet)
        float elev = e_rd >= 0.0 ? mix(0.025, min(e_rd, 0.30), smoothstep(0.0, 0.05, e_rd)) : clamp(-e_rd, 0.0, 1.30) + 0.025;
        float az = 0.0;
        if (dot(rd.xz, rd.xz) > 1e-8 && dot(sun_dir.xz, sun_dir.xz) > 1e-8)
            az = acos(clamp(dot(normalize(rd.xz), normalize(sun_dir.xz)), -1.0, 1.0));
        // Not the glow round the sun itself. That glow is light scattered in the air in FRONT
        // of the sun - and a mountain that stands between the eye and a low sun has the sun
        // behind it: the air on this side of it lies in its shadow. With the sky's colour taken
        // straight toward the sun, an evening mountain was washed orange as if the sun shone
        // through it. So the haze on things takes the sky no nearer than 40 degrees round from
        // the sun: the glow stays in the sky, above and beside the mountain.
        az = max(az, 0.70);
        // (the LUT's own mapping, atmosphere.glsl skyview_uv: x = angle from the sun round the
        //  horizon, y = elevation with the horizon stretched)
        float v = elev / 1.5707963;
        vec2 uv = vec2(az / 3.14159265, 0.5 + 0.5 * sqrt(v));
        // (x atmo_params.w, 2026-12-01: the drawn sky's own scale - compose.frag atmo_sun_illum takes the sun
        //  intensity x sun_glare_strength. Without it the haze was 1 / 0.565 = 1.8 x brighter than the sky behind:
        //  a dark facade at 1.5 km went paler than the land, as if one saw through it.)
        vec3 air = textureLod(u_skyview, uv, 0.0).rgb * scene.sun_color.rgb * (scene.sun_color.a * scene.atmo_params.y * max(scene.atmo_params.w, 0.0));
        // ... and that sky is the light of the whole depth of the atmosphere, while the air
        // under the eye is only what lies below it: the share of the air's light that a
        // downward view gets grows with the camera's height (about a fifth at 600 m, two
        // fifths at 1500 m, all of it from high up). Without it the land from 1500 m was a
        // sheet of the sky's blue.
        float below = 1.0 - exp(-max(scene.camera_pos.y - scene.water_params.y, 0.0) / 3000.0);
        return air * mix(1.0, below, smoothstep(0.0, 0.25, -rd.y));
    }
    // No sky model (the plain sky): the grey it was, warm toward the sun.
    float sundot = clamp(dot(rd, sun_dir), 0.0, 1.0);
    float sn2 = sundot * sundot;
    float sn4 = sn2 * sn2;
    float sn8 = sn4 * sn4;
    return scene.crater_info.w * mix(vec3(0.55, 0.55, 0.58), vec3(1.0, 0.7, 0.3), 0.3 * sn8);
}

// How much of what lies t metres away along the ground comes through the air. Blue fades faster
// than red.
// ONE HAZE (2026-12-01): this was 0.00025 x (1, 1.3, 2) per metre, and compose.frag laid its
// aerial-perspective volume (the physical air, stretched by aerial_scale) over everything again
// - the same air counted twice, and the second time with an in-scatter of its own on top of a
// haze that had already reached the sky's colour: a dark facade 1.5 km off came out BRIGHTER and
// bluer than the sky behind it. Now this is the only haze near the ground (compose's volume
// eases in only from 300 m up, where this one thins out), and it carries what the volume added:
// at the ground the volume's 7.2 km of air (1.2 km x aerial_scale 6) let 0.857 through on average
// - 0.000129 per metre more on every channel. Water uses the same (terrain_rm_main_water.glsl).
// THINNER IN CLEAR WEATHER (2026-12-01): that sum - (0.00038, 0.00045, 0.00063) per metre - is a
// visibility of 6 - 8 km, a hazy day; a clear day sees 20 km and more, which is why a glass tower
// 1.5 km off reads as a solid building. So in clear weather it is half that, and less blue (an
// aerosol haze dims all colours nearly alike): 0.00019 x (1, 1.12, 1.3). The weather thickens it
// (scene.atmo_params.z, environment.cpp haze_k: overcast, rain, fog, snowfall - up to 8 x in fog).
const vec3 kGroundHazeClear = vec3(0.00019, 0.000213, 0.000247);
vec3 ground_haze_ext(float t) {
    return exp(-ground_haze_dist(t) * kGroundHazeClear * clamp(scene.atmo_params.z, 1.0, 8.0));
}

// col seen through t metres of air along rd: toward the colour of the sky just over the horizon
// that way (ground_haze_air), the sky that is drawn behind it.
vec3 ground_haze_colour(vec3 rd, vec3 sun_dir) {
    // (a quarter of the way to grey: aerosol haze is paler than the clear sky over the horizon - 2026-12-01)
    vec3 air = ground_haze_air(rd, sun_dir);
    return mix(air, vec3(dot(air, vec3(0.2126, 0.7152, 0.0722))), 0.25);
}
vec3 ground_haze(vec3 col, float t, vec3 rd, vec3 sun_dir) {
    vec3 extinction = ground_haze_ext(t);
    return col * extinction + ground_haze_colour(rd, sun_dir) * (1.0 - extinction);
}
