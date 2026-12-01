// interior_window.glsl - part of cube.frag (included there). THE ROOM BEHIND A WINDOW, WITHOUT THE ROOM
// (2026-11-30; the trick is known as interior mapping, van Dongen 2008, and is what the big engines'
// "fake interiors" are): a pane of the tower (material -7, tools/tower/make_tower.py) is one quad, and
// behind every one of its 4 600 windows a room is seen - with a back wall, side walls, a floor and a
// ceiling that shift against each other as the eye moves, as a real room's do.
//
// How: the pane's texture coordinates say which room this is (x: half a bay a unit, so a room is two
// bays wide; y: the floor) and where in its window the pixel lies. The ray from the eye through that
// point is carried into the room's own box (width 5.4 m, height 4 m, depth 6 m as 0..1 each way) and
// met with the box's five inner faces by arithmetic - no geometry, no texture. What the face is
// (wall, floor, ceiling with its lit panels, a desk-high band of furniture half way in) and how the
// room is lit come from a hash of the room's number: no two rooms need look alike.
//   by day    the rooms are dim against the daylight, and the glass mirrors the sky - more, the
//             flatter one looks along it (Fresnel);
//   at night  about half the rooms are lit, warm or cool, some bright, some with only a lamp on;
//             the dark ones show a little of the sky.
// A blind hangs in some windows, as far down as the room's hash says.
float iw_hash(vec2 p) {
    vec3 q = fract(vec3(p.xyx) * vec3(0.1031, 0.1030, 0.0973));
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}

// THE FACADE FROM AFAR (2026-12-01, "from a distance the skyscraper is a bit transparent"). It was
// a sky-coloured cut-out: every pane mirrored the SKY whichever way it faced - 0.55 .. 1.15 x the sky
// colour even where the mirrored ray points down at the land and the sea - and every room had the
// same light, sun side or shade side. From a kilometre the rooms are their dim average, so what
// was left was the sky's own hue on every face, and the haze added more of it. A real curtain
// wall mirrors its surroundings: the sky above the horizon (bright toward the sun, paler and darker
// low down), the land and the sea below it - much darker than the sky - and the faces toward the
// sun are lit inside, those away from it are not. So the face of a tower differs from face to
// face and from top (sky) to foot (ground), and reads as a building, not a hole.
//
// What the glass mirrors in the direction r (the scene's own sky and sun numbers, as every lit
// surface uses them; below the horizon a ground of land and sea lit by the sun and the sky, the
// horizon's haze over the first degrees).
vec3 iw_environment(vec3 r) {
    vec3  L = normalize(scene.sun_direction.xyz);
    vec3  sun = scene.sun_color.rgb * scene.sun_color.a * step(0.0, L.y);
    vec3  horizon = scene.sky_color.rgb * 0.55 + scene.sun_color.rgb * 0.10;
    vec3  sky = mix(horizon, scene.sky_color.rgb, sqrt(clamp(r.y, 0.0, 1.0)));
    float h = max(dot(r, L), 0.0); h *= h; h *= h; h *= h;
    sky += sun * 0.08 * h;                                            // (brighter toward the sun)
    vec3  ground = vec3(0.075, 0.085, 0.085) * (sun * max(L.y, 0.0) + scene.sky_color.rgb * 0.6);
    return mix(sky, ground, smoothstep(0.0, 0.10, -r.y));
}

// The daylight that reaches a room through a face with outward normal Ng: the sky's, and the sun's
// where the face looks toward it (a sunlit room is bright, one on the shade side is not).
vec3 iw_day_light(vec3 Ng) {
    vec3  L = normalize(scene.sun_direction.xyz);
    float sun_in = 0.15 + 0.85 * max(dot(Ng, L), 0.0);
    return scene.sun_color.rgb * scene.sun_color.a * sun_in + 0.5 * scene.sky_color.rgb;
}

// A room's light averaged over all the rooms and over the window (what interior_window gives from
// afar): the walls (0.58 on average, x the fall-off into the room ~0.65), the lit ceiling panels
// where seen, half the rooms lit at night (mean level 0.675, mean tone), a blind over 12 % of the
// glass on average. Keep in step with the numbers in interior_window.
vec3 interior_window_room_mean(float night, vec3 Ng) {
    vec3  day_light = iw_day_light(Ng);
    const vec3 tone = vec3(0.92, 0.87, 0.79);
    vec3  room_day = 0.38 * day_light * 0.16 + vec3(0.9, 0.88, 0.82) * 0.25 * 0.6 * 0.05;
    vec3  room_night = 0.52 * tone * 0.675 * (0.38 * 0.55 + 0.05 * 1.9);
    vec3  blind_c = vec3(0.70, 0.68, 0.62) * mix(day_light * 0.30, 0.52 * tone * 0.675 * 0.9, night);
    return mix(mix(room_day, room_night, night), blind_c, 0.12);
}

// The glass over a room's light: tinted, and a mirror of the surroundings by the angle (Fresnel).
// d: from the eye. glint: how much of the sun's glint is kept (none from afar: one pane in a pixel).
// TINTED GLASS (2026-12-01, "the facade is too bright before the haze"): a curtain wall's glass is
// tinted - it lets through some 40 - 50 % (more of the green), and mirrors 5 - 8 % head-on, rising
// only at a grazing angle. Daylight in a room passes the glass twice (in, and back out to the eye):
// T^2; a lamp's light at night once: T. It was a near-clear 0.72 - 0.86 once, which made the
// facade by day brighter than the land round it, and pale in the haze.
const vec3 kIwGlassT = vec3(0.42, 0.52, 0.50);
vec3 iw_glass(vec3 room, vec3 d, vec3 Ng, float night, float glint) {
    float cosv = clamp(dot(-d, Ng), 0.0, 1.0);
    float F = 0.06 + 0.94 * pow(1.0 - cosv, 5.0);
    vec3  r = reflect(d, Ng);
    vec3  env = iw_environment(r);
    env += scene.sun_color.rgb * scene.sun_color.a * pow(max(dot(r, normalize(scene.sun_direction.xyz)), 0.0), 600.0) * 6.0 * glint;
    return room * pow(kIwGlassT, vec3(2.0 - clamp(night, 0.0, 1.0))) * (1.0 - F) + env * F * mix(1.0, 0.25, night);
}

// P: the pixel's place on the pane (world). Ng: the pane's outward normal. uv: as above.
// night: 0 day .. 1 night. Returns the light that comes off the pane toward the eye (HDR).
vec3 interior_window(vec3 P, vec3 Ng, vec2 uv, float night) {
    const vec3 kRoom = vec3(5.4, 4.0, 6.0);                  // width, height, depth, metres
    vec2  id = floor(uv);
    vec2  f  = fract(uv);
    // (the pane begins 0.95 m over the floor - the spandrel - which is v = 0.24: f.y runs 0.24 .. 1)
    vec3  d  = normalize(P - scene.camera_pos.xyz);
    vec3  up = vec3(0.0, 1.0, 0.0);
    vec3  T  = normalize(cross(up, Ng));                      // along the facade
    // the ray in the room's box: x across, y up, z in (all 0..1)
    vec3  rd = vec3(dot(d, T), dot(d, up), dot(d, -Ng)) / kRoom;
    rd.z = max(rd.z, 1e-4);
    vec3  ro = vec3(f.x, f.y, 0.0);
    float tx = rd.x > 0.0 ? (1.0 - ro.x) / rd.x : (rd.x < 0.0 ? -ro.x / rd.x : 1e9);
    float ty = rd.y > 0.0 ? (1.0 - ro.y) / rd.y : (rd.y < 0.0 ? -ro.y / rd.y : 1e9);
    float tz = 1.0 / rd.z;
    float t  = min(tz, min(tx, ty));
    vec3  hit = ro + rd * t;

    float h0 = iw_hash(id), h1 = iw_hash(id + 17.3), h2 = iw_hash(id + 41.9), h3 = iw_hash(id * 1.7 + 5.1);
    // the room's surfaces: a wall colour of its own, a paler ceiling with lit panels, a carpet
    vec3 wall_c = mix(vec3(0.62, 0.60, 0.56), mix(vec3(0.50, 0.56, 0.62), vec3(0.66, 0.58, 0.46), h1), 0.6 * h0);
    vec3 col;
    float lamp = 0.0;                                          // a surface that is itself a light
    if (t == tz) {                                             // the back wall: a door, a picture or shelves by the hash
        col = wall_c;
        vec2 q = hit.xy;
        if (h2 < 0.45) { if (abs(q.x - (0.25 + 0.5 * h3)) < 0.085 && q.y < 0.56) col = vec3(0.20, 0.13, 0.08); }              // a door
        else if (h2 < 0.75) { if (abs(q.x - 0.5) < 0.22 && abs(q.y - 0.55) < 0.14) col = mix(vec3(0.12, 0.20, 0.34), vec3(0.50, 0.26, 0.12), h3); }   // a picture
        else { if (q.y > 0.2 && q.y < 0.8) col *= 0.55 + 0.45 * step(0.5, fract(q.y * 6.0)) * step(0.15, fract(q.x * 9.0 + h3)); }                    // shelves
    } else if (t == ty) {
        if (rd.y > 0.0) {                                      // the ceiling: a grid of tiles, some of them lit panels
            col = vec3(0.74);
            vec2 g = fract(hit.xz * vec2(4.0, 5.0));
            vec2 c = floor(hit.xz * vec2(4.0, 5.0));
            if (mod(c.x + c.y, 2.0) < 0.5 && g.x > 0.12 && g.x < 0.88 && g.y > 0.2 && g.y < 0.8) lamp = 1.0;
        } else col = mix(vec3(0.16, 0.17, 0.20), vec3(0.24, 0.18, 0.13), h1);      // the floor
    } else col = wall_c * 0.88;                                // a side wall
    // (the light falls off into the room, and the corners are darker)
    float depth_k = mix(1.0, 0.55, clamp(hit.z, 0.0, 1.0));
    col *= depth_k * (0.75 + 0.25 * smoothstep(0.0, 0.12, min(min(hit.x, 1.0 - hit.x), min(hit.y, 1.0 - hit.y))));
    // furniture: a desk-high band half way into the room (a plane at z = 0.45), in front of whatever lies behind it
    float tf = 0.45 / rd.z;
    if (tf < t) {
        vec3 fh = ro + rd * tf;
        float desk = step(fh.y, 0.20 + 0.06 * step(0.5, fract(fh.x * 3.0 + h3)));          // desks and chair backs
        float seg = step(0.12, fract(fh.x * 3.0 + h0)) ;                                    // gaps between them
        float screen = step(abs(fract(fh.x * 3.0 + h0) - 0.55), 0.10) * step(0.20, fh.y) * step(fh.y, 0.29);
        if (fh.x > 0.02 && fh.x < 0.98 && desk * seg > 0.5) col = mix(vec3(0.10, 0.08, 0.07), vec3(0.30, 0.24, 0.18), h2) * 0.8;
        if (fh.x > 0.02 && fh.x < 0.98 && screen > 0.5) { col = vec3(0.05); lamp = max(lamp, 0.35 * step(0.4, h1)); }
    }

    // how the room is lit
    float lit_night = step(h0, 0.52);                                                       // about half the rooms have their light on
    vec3  tone = mix(vec3(1.0, 0.86, 0.66), vec3(0.80, 0.90, 1.0), step(0.6, h1));          // warm or cool
    float level = mix(0.35, 1.0, h2);                                                       // dimmed .. bright
    vec3  day_light = iw_day_light(Ng);                                                    // (the sun's share by the face: above)
    vec3  room_day = col * day_light * 0.16 + lamp * vec3(0.9, 0.88, 0.82) * 0.25 * step(h3, 0.6);
    vec3  room_night = lit_night * (col * tone * level * 0.55 + lamp * tone * level * 1.9);
    vec3  room = mix(room_day, room_night, night);
    // a blind, in a third of the windows: a pale sheet from the top down, lit from behind at night
    float blind = step(0.66, h3) * step(1.0 - 0.75 * (0.25 + 0.75 * h2) * 0.76, f.y);
    vec3  blind_c = vec3(0.70, 0.68, 0.62) * (mix(day_light * 0.30, lit_night * tone * level * 0.9, night));
    room = mix(room, blind_c, blind);
    // FROM AFAR (2026-12-01): when a room is a pixel or less, the rooms above are point samples of a
    // pattern finer than the pixel - dark rooms, pale blinds, lit panels in a speckle that crawls as the
    // eye moves, and reads as a facade one sees the sky through ("the skyscraper is a bit
    // transparent"). There the room fades to its average (interior_window_room_mean), as a texture's
    // smaller mips would. (The far card of the tower, part_imp.frag, shows the same average.)
    float far_k = smoothstep(0.12, 0.5, max(fwidth(uv.x) * 0.5, fwidth(uv.y)));      // (all of it once a storey is two pixels or less)
    room = mix(room, interior_window_room_mean(night, Ng), far_k);

    // the glass over it: tinted, a mirror of the surroundings by the angle, the sun's glint where it
    // mirrors the sun (from afar a glint is one pane in a pixel: a sparkle, not a reflection - gone
    // with the rooms)
    // (VIBE_RM_SKIP=1207959552: r the mirror's share F, g how far the rooms are averaged, b the rooms' light)
    if ((int(scene.globe_info.w) & 1207959552) == 1207959552)
        return vec3(0.05 + 0.95 * pow(1.0 - clamp(dot(-d, Ng), 0.0, 1.0), 5.0), far_k, dot(room, vec3(0.3333)));
    return iw_glass(room, d, Ng, night, 1.0 - far_k);
}
