// part_imp.glsl - far impostors of mesh parts (vk_engine/part_impostor.cpp; docs/ARCHITECTURE.md
// "Far impostors for mesh parts"). Included by part_imp.frag (the cards are drawn in the colour
// pass only, writing their depth).
//
// A group of parts (a building, a stretch of roadside objects in one 64 m cell) is baked from
// kPiN x kPiN directions on a hemi-octahedron (orthographic, framed on the sphere round the group's
// middle - the tree impostors' layout, veg_leaf.glsl veg_imp_*) into one block of the atlas:
//   colour : rgb colour x coverage (premultiplied: the mips average it right), a coverage
//   aux    : xy the normal in the view's own right / up axes, z depth along the view (/ radius),
//            w the kind (0 a plain surface, 1/4 a window pane with a room behind it, 2/4 a light lit
//            at night, 3/4 a picture lit at night, 1 self-lit always) - all x coverage
// Looking a pixel up is the trees' rule: the view ray is cut with the plane through the middle
// facing the camera, that point is projected into the three baked views round the direction to the
// camera, they are blended (only in the middle fifth between two views), cut at coverage 0.5, and
// the point is moved by the blended depth - the depth written.

const float kPiN = 8.0;          // (PartImpState::kN)
const float kPiTile = 64.0;      // (PartImpState::kTile)
const float kPiPage = 2048.0;    // (PartImpState::kPage)

layout(set = 1, binding = 0) uniform sampler2DArray u_pi_col;
layout(set = 1, binding = 1) uniform sampler2DArray u_pi_aux;

// (the tree impostors' directions: veg_leaf.glsl veg_imp_enc / veg_imp_dir / veg_imp_axes)
vec2 pi_enc(vec3 n) {
    n.y = max(n.y, 0.0);
    n /= abs(n.x) + abs(n.y) + abs(n.z);
    return vec2(n.x + n.z, n.x - n.z);
}
vec3 pi_dir(vec2 e) {
    vec2 t = vec2(e.x + e.y, e.x - e.y) * 0.5;
    return normalize(vec3(t.x, 1.0 - abs(t.x) - abs(t.y), t.y));
}
void pi_axes(vec3 f, out vec3 rt, out vec3 up) {
    rt = normalize(cross(vec3(0.0, 1.0, 0.0), f) + vec3(1e-6, 0.0, 0.0));
    up = cross(f, rt);
}

// wpos: the pixel on the card; cr: the group's middle and radius; info: layer, block x, y (px).
// px: the pixel's footprint on the card (m). False: nothing of the group here.
bool pi_sample(vec3 wpos, vec3 cam, vec4 cr, vec4 info, float px,
               out vec3 col, out vec3 nrm, out float kind, out vec3 surf) {
    col = vec3(0.0); nrm = vec3(0.0, 1.0, 0.0); kind = 0.0; surf = wpos;
    vec3  c0 = cr.xyz;
    float R  = max(cr.w, 1e-3);
    vec3  vd = normalize(cam - c0);
    vec3  d  = wpos - cam;
    float t  = dot(c0 - cam, vd) / min(dot(d, vd), -1e-6);
    vec3  p  = cam + d * t - c0;                                   // on the plane through the middle
    if (dot(p, p) > R * R) return false;

    vec2  g  = (pi_enc(vd) * 0.5 + 0.5) * (kPiN - 1.0);
    vec2  ij = min(floor(g), vec2(kPiN - 2.0));
    vec2  fr = clamp((g - ij - 0.4) * 5.0, 0.0, 1.0);
    vec2  fs = fr * fr * (3.0 - 2.0 * fr);
    vec3  w  = vec3(min(1.0 - fs.x, 1.0 - fs.y), abs(fs.x - fs.y), min(fs.x, fs.y));
    vec2  fc[3] = vec2[3](ij, ij + (fs.x > fs.y ? vec2(1.0, 0.0) : vec2(0.0, 1.0)), ij + 1.0);

    float lod_raw = log2(px / (2.0 * R) * kPiTile + 1e-6);
    float lod = clamp(lod_raw, 0.0, 3.0);
    float cut = 0.5 - 0.1 * clamp(lod_raw - 2.0, 0.0, 2.0);
    float m   = 0.5 * exp2(ceil(lod)) / kPiTile + 0.5 / kPiTile;   // (keeps the taps inside the tile)
    float al = 0.0, kd = 0.0;
    vec3  off = vec3(0.0), nn = vec3(0.0);
    for (int k = 0; k < 3; ++k) {
        if (w[k] <= 0.001) continue;
        vec3 f = pi_dir(fc[k] / (kPiN - 1.0) * 2.0 - 1.0), rt, up;
        pi_axes(f, rt, up);
        vec2 uv = vec2(dot(rt, p), -dot(up, p)) / (2.0 * R) + 0.5;
        if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) continue;
        vec2 auv = (info.yz + (fc[k] + clamp(uv, m, 1.0 - m)) * kPiTile) / kPiPage;
        vec4 tc = textureLod(u_pi_col, vec3(auv, info.x), lod);
        vec4 ta = textureLod(u_pi_aux, vec3(auv, info.x), lod);
        al  += w[k] * tc.a;
        col += w[k] * tc.rgb;
        nn  += w[k] * (ta.x * rt + ta.y * up + sqrt(max(tc.a * tc.a - ta.x * ta.x - ta.y * ta.y, 0.0)) * f);
        off += w[k] * ta.z * R * f;
        kd  += w[k] * ta.w;
    }
    if (al < cut) return false;
    col /= al; off /= al; kind = kd / al;
    nrm = normalize(nn + vec3(0.0, 1e-5, 0.0));
    // (a texel toward the eye: the surface stands just in front of the mesh it was baked from -
    //  rays traced from it do not start inside that mesh, and while both are drawn during the
    //  hand-over the card wins the depth test where its dither keeps it)
    surf = c0 + p + off + vd * (2.0 * R / kPiTile);
    return true;
}

// The hand-over: the trees' screen-door dither (cube.frag), the card keeps the pixels n < fade.
bool pi_dither_out(float fade, uint frame) {
    if (fade >= 1.0) return false;
    float n = fract(52.9829189 * fract(dot(gl_FragCoord.xy + 5.588238 * float(frame & 7u),
                                          vec2(0.06711056, 0.00583715))));
    return n >= fade;
}
