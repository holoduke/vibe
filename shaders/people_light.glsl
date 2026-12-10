// PEOPLE close up, lit (deferred_lighting.frag "PEOPLE"): hair as strands, cloth's sheen. After the
// reference game's lighting pass (its many-lights resolve and hair scattering shaders; read
// 2026-12-01, notes in cd-shaders/characters/REPORT.md). The engine's convention: a diffuse term
// is albedo x E x N.L with the 1/pi folded into E, so a physical BRDF is multiplied by pi here.
#ifndef VIBE_PEOPLE_LIGHT_GLSL
#define VIBE_PEOPLE_LIGHT_GLSL

#include "people_gbuf.glsl"

// HAIR: the three-lobe strand model the reference uses (R reflected at the cuticle, TT through the
// strand, TRT in and back out), with the same approximations and constants as its shaders: index
// 1.55 (F0 0.04652), longitudinal Gaussians of width r^2 x (sqrt2 cos(phi/2), 1/2, 2) shifted by
// the cuticle's tilt (+2s, -s, -4s), azimuthal TT exp(-3.65 cos phi - 3.98), TRT exp(17 cos phi -
// 16.78), the strand's colour as absorption (TT: ^(sqrt(1 - (h a)^2) / 2cos thetaD), TRT:
// ^(0.8 / cos thetaD)). The tilt s and the roughness are run-time values in the game (not read):
// 0.035 and kPeopleHairRough here.
float ph_gauss(float B, float th) { return exp(-0.5 * th * th / (B * B)) / (2.5066283 * B); }
float ph_fresnel(float c) { float x = 1.0 - clamp(c, 0.0, 1.0); float x2 = x * x; return 0.04652056 + 0.95347944 * x2 * x2 * x; }
// THE SAME HAIR IN SUN AND SHADE (2026-12-10, "the hero's hair is brown in shade and orange-blond in the sun"). Out of the
// sun hair is lit as its colour x the light of the place; in the sun it was lit by terms that are all PALER than its
// colour - the cuticle's white lobe (R) as wide as 14 degrees of the strand's tilt, so on a head of cards a sheet over
// half the crown and 4 - 6 x the hair's own light; the light through a strand (TT) in the colour's square root (dark
// brown 0.075 0.032 0.007 -> 0.27 0.18 0.08: straw); the scattering in colour ^ 0.75. The reference's model takes the
// colour for the absorption of ONE fibre and gets the look of a head of hair from its scattering volume; here the colour
// of a tile is the colour the hair is to HAVE (the shade already shows it so). Hence: what goes through or is scattered
// by hair comes out in the hair's colour (TT: colour ^ 1 per crossing; the scattering: the colour itself, people_hair_multi),
// the second highlight (TRT) stays the colour ^ 0.8 - a tinted band a little lighter than the hair - and the white
// highlight is a narrow band: 0.6 of the width, a third of a lone fibre's share (strands in a head of hair shade each
// other's cuticle from the sun and from the eye). By the numbers: where the place's light is 15 % of the
// sun's, the body of sunlit hair is 2 - 3 x the same hair in shade, plus its highlights; on the hero (plight_*.png) the hue
// in sun and shade is the same brown (red : green 1.6 and 1.55), where it was straw beside near black.
const float kHairRWidth = 0.6, kHairRShare = 0.35;
const float kPeopleHairScatter = 0.6;      // (the scattering's share of the sun, deferred_lighting.frag)
// Returns the strand's BRDF x cos (physical units, as the reference: no separate N.L) - x pi by the caller.
vec3 people_hair_spec(vec3 T, vec3 V, vec3 L, vec3 base, float rough) {
    base = max(base, vec3(1e-4));
    float sl = clamp(dot(T, L), -1.0, 1.0), sv = clamp(dot(T, V), -1.0, 1.0);
    float cosD = max(cos(0.5 * abs(asin(sv) - asin(sl))), 0.05);
    vec3  Lp = L - sl * T, Vp = V - sv * T;
    float cosPhi = dot(Lp, Vp) * inversesqrt(dot(Lp, Lp) * dot(Vp, Vp) + 1e-4);
    float cosHalf = sqrt(clamp(0.5 + 0.5 * cosPhi, 0.0, 1.0));
    float r = clamp(rough, 0.098, 1.0), r2 = r * r;
    const float s = 0.035;
    float sum = sl + sv;
    // R (kHairR: its width and its share - THE SAME HAIR IN SUN AND SHADE, above)
    vec3 S = vec3(ph_gauss(r2 * 1.4142136 * kHairRWidth * max(cosHalf, 0.05), sum + 2.0 * s) * 0.25 * kHairRShare * cosHalf *
                  ph_fresnel(sqrt(clamp(0.5 + 0.5 * dot(L, V), 0.0, 1.0))));
    // TT
    float a = 1.0 / (1.19 / cosD + 0.36 * cosD);
    float h = cosHalf * (1.0 + a * (0.6 - 0.8 * cosPhi));
    float f = ph_fresnel(cosD * sqrt(clamp(1.0 - h * h, 0.0, 1.0)));
    vec3  Ttt = pow(base, vec3(sqrt(max(1.0 - (h * a) * (h * a), 0.0)) / cosD));      // (the colour itself, not its square root: above)
    S += ph_gauss(r2 * 0.5, sum - s) * exp(-3.65 * cosPhi - 3.98) * (1.0 - f) * (1.0 - f) * Ttt;
    // TRT
    float f2 = ph_fresnel(cosD * 0.5);
    S += ph_gauss(r2 * 2.0, sum - 4.0 * s) * exp(17.0 * cosPhi - 16.78) * (1.0 - f2) * (1.0 - f2) * f2 * pow(base, vec3(0.8 / cosD));
    return S;
}
// THE HEAD BEHIND THE STRAND (2026-12-09 "hairlit"). The strand model above is one fibre in the open; on a head the
// light reaches a strand through what lies between it and the light. A card's normal is the head's shell's (cube_skin.vert
// PEOPLE2-3), so N.L < 0 means the sun is on the far side of the head: its light comes only through the head itself
// (nothing) or, near the silhouette, along a chord through the shell of hair. Where the sun's shadow ray is not asked
// (N.L under 0.04, deferred_lighting.frag) that light was taken at full strength - with the sun behind her the whole
// crown, seen from in front, glowed pale (R and TRT, and TT through the head). The chord through a shell of hair of
// depth h on a head of radius R, entered at angle a below the tangent, is ~2 R sin a = 2 R (-N.L) (cut off by the scalp
// beyond); hair as dense as a card head of hair lets ~1/e through every 0.6 cm: exp(-2 x 9.5 cm / 0.6 cm x (-N.L))
// ~ exp(-32 (-N.L)). A strand a few degrees round the silhouette keeps a rim of light, the face side of the crown none.
// (people_hair_through, that exp, was replaced by people_hair_sun below: its step into shade was too hard.)
// THE STEP INTO SHADE (2026-12-09 "hair2"). exp(-32 (-N.L)) left ~4 % of the sun 6 degrees past the terminator: a hard
// line across the hair, mid-brown hair straw in the sun and near black beside it, the pale half swapping sides with
// the sun. A head of hair is a volume, not a shell: toward the terminator the light reaches fewer of the strands one
// sees (those further in are behind others), and past it the outer layer still takes it from the side and scatters
// it on. Hence two widths, x = the shell's N.L:
//  .x the strand lobes (R, TT, TRT: the colourless sheen): from 0 at the terminator to full at N.L 0.3 - none past it,
//     the face side of the crown with the sun behind keeps no pale sheen (the win of "hairlit");
//  .y the multiple scattering (the hair's own colour): from N.L -0.2 to full at 0.4 - about 35 degrees of the head
//     instead of 6. In that band the sun's shadow ray is asked (dl_vis.glsl SKIN_BAND_RAY), so hair in the shade of a
//     wall or a roof does not take it.
// And the scattering in the hair's colour to the power 0.75, not its square root (people_hair_multi) - since 2026-12-10 the
// colour itself (THE SAME HAIR IN SUN AND SHADE, at the top).
vec2 people_hair_sun(float ndl_shell) {
    return vec2(smoothstep(0.0, 0.3, ndl_shell), smoothstep(-0.2, 0.4, ndl_shell));
}
// The light of the place (sky, ground) reflected by the strands. A fibre mirrors the view into a CONE about its axis (the
// directions with L.T = -V.T); of it the direction nearest the shell's outside is taken (`Rc`, where the env is read).
// What it reflects is the cuticle's Fresnel at the angle the view makes with the fibre's cross-section (thetaD = asin V.T),
// averaged over the fibre's width (the cosine at offset h is cos thetaD sqrt(1 - h^2), on average pi/4 of it) - some
// 5 % seen across the strands, more looking along them. As a glossy shell (the plain split-sum on the shell's normal) the
// whole crown took the shell's grazing Fresnel (up to 1 at its outline): a pale, wet sheen all over.
float people_hair_env(vec3 T, vec3 N, vec3 V, out vec3 Rc) {
    float sv = clamp(dot(T, V), -1.0, 1.0);
    float cD = sqrt(max(1.0 - sv * sv, 0.0));
    vec3  Np = N - T * dot(N, T);
    Np = dot(Np, Np) > 1e-8 ? normalize(Np) : N;
    Rc = normalize(-sv * T + cD * Np);
    return ph_fresnel(cD * 0.7853982);
}
// Light scattered many times through the hair (the reference: a dual-scattering table and a
// hair-density volume - not ported). The cheap stand-in of the same family of models: a wrapped
// term toward the view about the strand, the colour deepened where the light came through hair
// (shadowed: less of it went straight). Engine units (no 1/pi).
vec3 people_hair_multi(vec3 T, vec3 V, vec3 L, vec3 base, float lit) {
    vec3  Nf = V - T * dot(V, T);
    Nf = dot(Nf, Nf) > 1e-8 ? normalize(Nf) : V;
    float wrapped = clamp((dot(Nf, L) + 1.0) * 0.25, 0.0, 1.0);
    float kk = 1.0 - abs(dot(T, L));
    float luma = max(dot(base, vec3(0.2126, 0.7152, 0.0722)), 1e-3);
    vec3  tint = pow(max(base / luma, vec3(1e-3)), vec3(1.0 - lit));
    // (2026-12-09 "hair2": base^0.75, was its square root. 2026-12-10: the colour itself - THE SAME HAIR IN SUN AND SHADE, above;
    //  the caller's share went from 0.35 to kPeopleHairScatter with it)
    return max(base, vec3(1e-4)) * mix(wrapped, kk, 0.33) * tint;
}

// CLOTH: the reference's cloth class lights the sheen with an inverted-Gaussian distribution
// D = (1 + 4 exp(-cot^2 / a2) / sin^4) / (pi (1 + 4 a2)), a2 = roughness^4, the cloth visibility
// 1 / (4 (N.L + N.V - N.L N.V)), Schlick toward the sheen colour (the 50 x F0 gate of its F90).
// The sheen colour there comes from the albedo (between its luminance and its square root) times a
// per-material sheen amount (4 bits in the G-buffer); here the amount is kPeopleSheen. Physical
// BRDF (x pi by the caller), without N.L.
const float kPeopleSheen = 0.45;
vec3 people_sheen_colour(vec3 albedo) {
    float luma = max(dot(albedo, vec3(0.2126, 0.7152, 0.0722)), 0.04);
    return mix(vec3(luma), sqrt(max(albedo, vec3(0.0))), 0.5) * kPeopleSheen;
}
vec3 people_cloth_spec(vec3 N, vec3 V, vec3 L, vec3 albedo, float rough) {
    vec3  H = normalize(L + V);
    float NoH = clamp(dot(N, H), 0.0, 0.9999), NoV = clamp(dot(N, V), 1e-4, 1.0), NoL = clamp(dot(N, L), 1e-4, 1.0);
    float VoH = clamp(dot(V, H), 0.0, 1.0);
    float a = rough * rough, a2 = a * a;
    float c2 = NoH * NoH, s2 = 1.0 - c2;
    float D = (4.0 * exp(-c2 / (s2 * a2)) / (s2 * s2) + 1.0) / (3.14159265 * (1.0 + 4.0 * a2));
    float Vis = 1.0 / (4.0 * (NoL + NoV - NoL * NoV));
    vec3  F0 = people_sheen_colour(albedo);
    float x = 1.0 - VoH, Fc = x * x; Fc = Fc * Fc * x;
    vec3  F = Fc * clamp(50.0 * F0.g, 0.0, 1.0) + (1.0 - Fc) * F0;
    return D * Vis * F;
}

// SKIN (2026-12-07; one function for the sun, the lamps and the hand lamp since 2026-12-08 "skinlit" - the lamps had
// the plain one-lobe highlight of F0 0.04 and a Lambert without the wrap: skin at night read as plastic). The oil on
// skin is two lobes (the dual specular of the usual skin model: 85 % at 0.75 x the roughness, 15 % at 1.3 x); f0 from
// people_skin_f0 (the map's specular x cavity). Returns the BRDF x Fresnel without N.L or pi (the caller multiplies),
// F = the Fresnel factor (the diffuse keeps 1 - F). Needs d_ggx, v_smith_ggx_correlated (deferred_lighting.frag).
float people_skin_spec(vec3 N, vec3 V, vec3 L, float NoV, float rough, float f0, out float F) {
    vec3  H = normalize(L + V);
    float NoH = clamp(dot(N, H), 0.0, 1.0), VoH = clamp(dot(V, H), 0.0, 1.0), NoL = max(dot(N, L), 1e-4);
    float r2 = rough * rough;
    float a0 = max(r2 * 0.5625, 0.002), a1 = max(r2 * 1.69, 0.002);
    float x = 1.0 - VoH, x2 = x * x;
    F = f0 + (1.0 - f0) * x2 * x2 * x;
    return F * (0.85 * d_ggx(NoH, a0) * v_smith_ggx_correlated(NoV, NoL, a0) +
                0.15 * d_ggx(NoH, a1) * v_smith_ggx_correlated(NoV, NoL, a1));
}
// The diffuse light reaches past the terminator, red furthest (light that went under the skin and came out on the
// shaded side); the screen-space blur (skin_blur.frag) spreads it over the surface. In place of N.L, per channel.
vec3 people_skin_wrap(float ndl_raw) {
    const vec3 wk = vec3(0.20, 0.10, 0.07);
    return clamp((vec3(ndl_raw) + wk) / (1.0 + wk), 0.0, 1.0);
}

#endif
