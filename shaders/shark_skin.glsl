// shark_skin.glsl - the shark's skin (2026-12-03; vk_engine/sharks.cpp draws it with normal index -17;
// the model and what its UVs mean: tools/shark/make_shark.py - keep the gill slits' places in step).
//   uv.x = metres behind the snout's tip / 4.6
//   uv.y = 2 * part + v: part 0 the body (v: 0 the belly's middle .. 1 the back's ridge), 1 a fin
//          (v: how dark), 2 an eye, 3 the mouth's inside (v: 1 the gum at the lips .. 0 deep), 4 teeth
// Countershading: a slate back and a white belly meeting in a ragged line along the flank. All of it
// is laid out in the skin's own coordinates, so it bends with the body. Included by cube.frag after
// people.glsl: it says "plain material, this roughness" through that file's two globals.

float sk_hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
float sk_noise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(sk_hash(i), sk_hash(i + vec2(1.0, 0.0)), f.x), mix(sk_hash(i + vec2(0.0, 1.0)), sk_hash(i + vec2(1.0, 1.0)), f.x), f.y);
}
float sk_fbm(vec2 p) {
    return 0.5 * sk_noise(p) + 0.25 * sk_noise(p * 2.03 + 7.1) + 0.125 * sk_noise(p * 4.1 + 3.3) + 0.0625 * sk_noise(p * 8.3 + 1.7);
}

vec3 shark_skin(vec2 uv, vec3 tint) {
    float fw = fwidth(uv.y);
    float part = floor(uv.y * 0.5 + 1e-4);
    float v = clamp(uv.y - 2.0 * part, 0.0, 1.0);
    float z = uv.x * 4.6;
    const vec3 back = vec3(0.150, 0.164, 0.188), ridge = vec3(0.090, 0.099, 0.116), belly = vec3(0.74, 0.74, 0.72);
    vec3 col;
    float rough = 0.4;
    if (part < 0.5) {
        // THE BODY: where the back's grey ends - a line along the flank, wandering and torn
        float line = 0.43 + 0.03 * sin(z * 2.1 + 0.6) - 0.05 * smoothstep(1.3, 0.7, z) * smoothstep(0.3, 0.7, z);
        line += (sk_fbm(vec2(z * 2.6, 1.0)) - 0.47) * 0.24 + (sk_fbm(vec2(z * 11.0, 5.0)) - 0.47) * 0.10 + (sk_noise(vec2(z * 34.0, 9.0)) - 0.5) * 0.035;
        float torn = (sk_noise(vec2(z * 55.0, v * 38.0)) - 0.5) * 0.025;
        float w = max(fw * 1.2, 0.005);
        float dark = smoothstep(line - w, line + w, v + torn);
        float mott = sk_fbm(vec2(z * 5.0, v * 9.0));
        vec3 up = mix(back, ridge, smoothstep(0.62, 1.0, v)) * (0.86 + 0.30 * mott);
        // (the white is a little grey toward the line and down the middle of the belly it is cleanest)
        vec3 dn = belly * (0.90 + 0.10 * sk_noise(vec2(z * 9.0, v * 14.0))) * mix(1.0, 0.86, smoothstep(line - 0.16, line, v));
        col = mix(dn, up, dark);
        // old scars: pale scratches along the back and the flank
        float scar = smoothstep(0.87, 0.91, sk_noise(vec2(z * 2.3 + 11.0, v * 70.0))) * smoothstep(0.55, 0.75, sk_noise(vec2(z * 0.9, v * 3.0) + 40.0));
        col = mix(col, col * 1.8 + 0.03, scar * dark * 0.55);
        // the five gill slits (the model has their grooves): dark lines leaning back
        float gl = 0.0;
        for (int k = 0; k < 5; ++k) {
            float zg = 0.84 + 0.065 * float(k) + 0.07 * (v - 0.45);
            gl = max(gl, 1.0 - smoothstep(0.003, 0.010, abs(z - zg - 0.003)));
        }
        gl *= smoothstep(0.24, 0.30, v) * (1.0 - smoothstep(0.62, 0.68, v));
        col *= 1.0 - 0.72 * gl;
        // a nostril each side under the snout's edge, and the pores of the snout
        vec2 nd = vec2((z - 0.105) / 0.020, (v - 0.36) / 0.055);
        col *= 1.0 - 0.8 * (1.0 - smoothstep(0.55, 1.0, length(nd)));
        if (z < 0.34) {
            vec2 pc = vec2(z * 70.0, v * 34.0);
            float pore = 1.0 - smoothstep(0.10, 0.20, length(fract(pc) - 0.5 - (vec2(sk_hash(floor(pc)), sk_hash(floor(pc) + 9.0)) - 0.5) * 0.5));
            col *= 1.0 - 0.35 * pore * step(0.45, sk_hash(floor(pc) + 3.0)) * smoothstep(0.34, 0.2, z);
        }
        rough = mix(0.44, 0.36, dark);
    } else if (part < 1.5) {
        // A FIN: the back's grey or the belly's white as the model says, darker toward its edge
        col = mix(belly * 0.92, back * 0.66, smoothstep(0.25, 0.75, v)) * (0.88 + 0.24 * sk_fbm(vec2(z * 6.0, v * 3.0 + 5.0)));
        rough = 0.40;
    } else if (part < 2.5) {
        col = vec3(0.010, 0.011, 0.013);            // the eye: black, wet
        rough = 0.10;
    } else if (part < 3.5) {
        col = mix(vec3(0.045, 0.008, 0.012), vec3(0.46, 0.20, 0.21), v * v);      // the mouth: pink gums, dark behind
        rough = 0.30;
    } else {
        col = vec3(0.80, 0.78, 0.70);               // teeth
        rough = 0.22;
    }
    g_people_mat = 1;
    g_people_rough = rough;
    return col * tint;
}
