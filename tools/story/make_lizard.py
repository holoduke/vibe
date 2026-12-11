# The intro's lizard, its stone and the ground round it (story mode; third version 2026-12-11, agent "lizard"): run in
# Blender -
#   blender -b --python tools/story/make_lizard.py
#   (LIZ_ROCK_SRC=<folder with ambientCG's Rock047_2K-JPG_*.jpg>: the stone's scan is packed again; LIZ_BLEND=1: also
#    lizard.blend to look at; LIZ_RENDER=<file.png>: a close render of the lizard on its stone, textured, Cycles;
#    LIZ_VIEWS=<prefix>: the head from the front, from below, raised with the tongue out, three-quarter, from above;
#    LIZ_QUICK=1: the stone and the ground are left as they are)
# Writes assets/story/lizard/:
#   <part>.mesh   one file per moving part, each about its own joint (posed in code every frame: game/story_lizard.h,
#                 joints kept in step - liz::kS is this file's K):
#     body          origin on the ground under the middle of the trunk; the trunk, the neck's root, the tail's root
#     head          origin at the neck joint; the head (its shields, lips, nostrils, ears), eyes in lids
#     tongue        origin at the snout's tip; forked (the code scales it along its length to flick it)
#     tail1..tail5  origin at each segment's root (tail1 at the vent)
#     leg_fl, leg_fr, leg_bl, leg_br   origin at the shoulder / hip: upper limb out to the side, the elbow / knee
#                 bent, the lower limb down to a hand / foot flat on the ground, five toes with claws (the fourth
#                 toe of the hind foot the longest)
#   ONE SKIN. Head, trunk and tail are cut from one smooth surface (the profile PROF, the displacements in skin_at):
#   every part is that surface over its own stretch plus a SLEEVE past its joint into the next part, shrunk 3 % so it
#   tucks under it - straight, the parts meet as one skin; bent, the sleeves keep the joint closed (overlap >= 0.75 x
#   the radius closes a bend of about 48 degrees). The texture is painted from the same (along, around) coordinates on
#   both sides of a joint, so it runs on across them.
#   stone.mesh    the field stone, 48 x 38 cm, 10.5 cm high; its relief is the scan's own height (Rock047) on a dense
#                 mesh, so its outline and the lizard's footing are the scan's
#   pebbles.mesh  the ground round it (story.cpp story_dressing): groups `p<k>.l_peb` twelve pebbles 1 - 6 cm,
#                 `g<k>.l_grav` four patches of gravel, `t<k>.l_grass` / `t<k>.l_grass_d` six tufts of grass (green and
#                 dry blades)
#   tex/lizard_c.png, lizard_n.png, lizard_r.png   THE SKIN'S ATLAS, 2048 x 2048, painted here (numpy) from the same
#                 coordinates as the mesh: c the colour (sRGB), n the normal (r, g: tangent x along +s, y along +t - the
#                 rows going down; b: ambient occlusion), r the roughness. Regions (s across, t down):
#                   A  t 0 .. 0.5     head + trunk: s = along (y from 0.0915 back to -0.035), t = round (0 / 0.5 the
#                                     belly's middle, 0.25 the spine)
#                   B  t 0.5 .. 0.75  the tail: s = along (y -0.017 .. -0.199), t round
#                   C  s 0 .. 0.5, t 0.75 .. 1      limbs (metres along, round)
#                   D  s 0.5 .. 0.75, t 0.75 .. 0.875  toes;   E  s 0.5 .. 0.75, t 0.875 .. 1   soles, eyelids
#   tex/stone_c.jpg, stone_n.jpg, stone_r.png   the stone's and the pebbles' surface: ambientCG Rock047 (CC0), 2048 px,
#                 the normal turned to the same convention (y along +t), b = its occlusion; r its roughness, g its height
# Game coordinates: x = X, y = Z, z = -Y (as every model here); everything scaled by K. Materials (rocket.cpp kMats):
#   l_skin (-37: the atlas, skin_finish.glsl), l_eye (-35: a wet eye worked out in the shader; uv.y = the cosine from
#   the eye's axis), l_claw, l_mouth, l_tongue, l_stone (-38: the scan, tri-planar in the stone's own space),
#   l_peb / l_grav (-39: the scan at pebble scale), l_grass, l_grass_d.
import bpy, math, os, random, struct, zlib
import numpy as np
from mathutils import Vector

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, 'assets', 'story', 'lizard')
TEX = os.path.join(OUT, 'tex')
os.makedirs(TEX, exist_ok=True)
TAU = 2.0 * math.pi
K = 0.84            # the whole animal scaled: 24.3 cm snout to tail tip (game/story_lizard.h liz::kS)

# ---- the joints (design units: Blender metres before K). Keep in step with game/story_lizard.h liz:: ----------
NECK = np.array((0.0, 0.060, 0.0190))
SNOUT = np.array((0.0, 0.0905, 0.0172))
TAIL = [np.array(v) for v in ((0.0, -0.026, 0.0118), (0.0, -0.058, 0.0082), (0.0, -0.092, 0.0060), (0.0, -0.126, 0.0047), (0.0, -0.160, 0.0038))]
LEG = {'fl': np.array((-0.0115, 0.040, 0.0140)), 'fr': np.array((0.0115, 0.040, 0.0140)),
       'bl': np.array((-0.0125, -0.016, 0.0120)), 'br': np.array((0.0125, -0.016, 0.0120))}
TIP_Y, TAIL_TIP_Y = 0.0912, -0.1985


def smoothstep(a, b, x):
    t = np.clip((np.asarray(x, dtype=np.float64) - a) / (b - a), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


# ---- the profile: (y, centre z, half width, half height, flat belly 0..1, superellipse exponent) -----------------
PROF = np.array([
    (-0.1850, 0.0032, 0.0010, 0.0009, 0.20, 2.0), (-0.1600, 0.0038, 0.0021, 0.0019, 0.25, 2.0),
    (-0.1260, 0.0047, 0.0035, 0.0031, 0.30, 2.0), (-0.0920, 0.0060, 0.0053, 0.0046, 0.30, 2.0),
    (-0.0580, 0.0082, 0.0074, 0.0065, 0.35, 2.05), (-0.0400, 0.0100, 0.0090, 0.0079, 0.40, 2.1),
    (-0.0280, 0.0117, 0.0110, 0.0091, 0.50, 2.15), (-0.0200, 0.0127, 0.0132, 0.0100, 0.60, 2.2),
    (-0.0120, 0.0136, 0.0155, 0.0109, 0.70, 2.25), (-0.0020, 0.0143, 0.0171, 0.0116, 0.75, 2.3),
    (0.0080, 0.0148, 0.0176, 0.0119, 0.75, 2.3), (0.0200, 0.0153, 0.0168, 0.0117, 0.72, 2.3),
    (0.0300, 0.0160, 0.0153, 0.0113, 0.68, 2.25), (0.0380, 0.0168, 0.0136, 0.0107, 0.62, 2.2),
    (0.0450, 0.0177, 0.0118, 0.0100, 0.55, 2.2), (0.0510, 0.0185, 0.0104, 0.0093, 0.50, 2.2),
    (0.0560, 0.0190, 0.0099, 0.0089, 0.45, 2.3), (0.0610, 0.0193, 0.0103, 0.0087, 0.42, 2.45),
    (0.0660, 0.0194, 0.0105, 0.0085, 0.40, 2.6), (0.0710, 0.0194, 0.0095, 0.0079, 0.38, 2.6),
    (0.0750, 0.0192, 0.0085, 0.0072, 0.35, 2.55), (0.0790, 0.0188, 0.0074, 0.0063, 0.32, 2.5),
    (0.0830, 0.0183, 0.0061, 0.0053, 0.28, 2.4), (0.0860, 0.0179, 0.0049, 0.0043, 0.25, 2.3),
    (0.0880, 0.0176, 0.0038, 0.0034, 0.22, 2.2)])


def pchip(xs, ys, x):
    """Monotone cubic through (xs, ys): a smooth profile without overshoot."""
    n = len(xs); h = np.diff(xs); d = np.diff(ys) / h
    m = np.zeros(n)
    for k in range(1, n - 1):
        if d[k - 1] * d[k] > 0:
            w1, w2 = 2 * h[k] + h[k - 1], h[k] + 2 * h[k - 1]
            m[k] = (w1 + w2) / (w1 / d[k - 1] + w2 / d[k])
    m[0], m[-1] = d[0], d[-1]
    x = np.clip(np.asarray(x, dtype=np.float64), xs[0], xs[-1])
    i = np.clip(np.searchsorted(xs, x) - 1, 0, n - 2)
    t = (x - xs[i]) / h[i]
    t2, t3 = t * t, t * t * t
    return (2 * t3 - 3 * t2 + 1) * ys[i] + (t3 - 2 * t2 + t) * h[i] * m[i] + (-2 * t3 + 3 * t2) * ys[i + 1] + (t3 - t2) * h[i] * m[i + 1]


def prof(Y):
    """(zc, hw, hh, flat, ex) at y; the snout rounded off past 0.088, the tail drawn to a point past -0.185."""
    Y = np.asarray(Y, dtype=np.float64)
    out = [pchip(PROF[:, 0], PROF[:, j], Y) for j in range(1, 6)]
    zc, hw, hh, fl, ex = out
    s = np.clip((Y - 0.0880) / (TIP_Y - 0.0880), 0.0, 1.0)
    k = np.sqrt(np.maximum(1.0 - s * s, 0.0))
    zc = zc - 0.0004 * s * s                                   # (the snout's tip a little down)
    t = np.clip((-0.1850 - Y) / (-0.1850 - TAIL_TIP_Y), 0.0, 1.0)
    kt = np.power(1.0 - t, 0.85) * (1.0 - 0.2 * t * t) + 0.0
    kk = np.where(Y > 0.0880, k, np.where(Y < -0.1850, kt, 1.0))
    return zc, np.maximum(hw * kk, 2e-5), np.maximum(hh * kk, 2e-5), fl, ex


# The lip line (2026-12-11, liz4): a HEIGHT along the head (lip_z, design metres), not a place round the ring - so it
# runs on round the front of the snout under its tip, where the tongue leaves, instead of ending 1.5 mm short of it
# either side. The mouth's corner at y 0.0645.
LIP = -0.30


def lip_zs(Y):
    return LIP - 0.10 * smoothstep(0.0700, 0.0645, Y)


def lip_z(Y):
    Y = np.asarray(Y, dtype=np.float64)
    zc, hh, fl = (pchip(PROF[:, 0], PROF[:, j], Y) for j in (1, 3, 4))
    return zc + hh * lip_zs(Y) * (1.0 - 0.55 * fl)


def jaw_k(Y):
    """0 on the neck, 1 on the head: where the ring's lower half is the lower jaw."""
    return smoothstep(0.0600, 0.0690, Y)


def ring_xz(Y, U):
    """The skin's ring at y (n,) for u (m,) - 0 the belly's middle, 0.25 the right side (+X), 0.5 the spine:
    x, z (n, m) before the 3D displacements, and the normalised height zs.
    The head's lower half is the LOWER JAW (liz4): the upper head keeps its flat-topped box (exponent 2.5), the jaw under
    it is round (exponent 2 - never under 2: a superellipse under 2 has a keel down its middle), narrower toward its
    underside and a little deeper. Before, it was the same box as the skull: a wide flat plate seen from the front."""
    zc, hw, hh, fl, ex = prof(Y)
    jaw = jaw_k(Y)[:, None]
    a = TAU * np.asarray(U)[None, :]
    s, c = np.sin(a), -np.cos(a)
    exl = ex[:, None] + (2.0 - ex[:, None]) * jaw
    e = np.where(c < 0, 2.0 / exl, (2.0 / ex)[:, None])
    xs = np.sign(s) * np.abs(s) ** e
    zs = np.sign(c) * np.abs(c) ** e
    x = hw[:, None] * xs
    z = hh[:, None] * zs
    z = np.where(z < 0, z * (1.0 - 0.55 * fl[:, None] * (1.0 - 0.45 * jaw)), z)
    x = x * (1.0 - 0.20 * jaw * smoothstep(-0.15, -1.0, zs))
    return x, zc[:, None] + z, zs


def head_features():
    """The places of the eyes, the ears and the nostrils on the skin (design units)."""
    F = {}
    for side, sx in (('r', 1.0), ('l', -1.0)):
        def surf(y, zs_t):
            zc, hw, hh, fl, ex = [v.item() for v in prof(np.array([y]))]
            c = math.copysign(abs(zs_t) ** (ex / 2.0), zs_t)
            a = math.acos(max(-1.0, min(1.0, -c)))
            u = a / TAU if sx > 0 else 1.0 - a / TAU
            x, z, _ = ring_xz(np.array([y]), np.array([u]))
            return np.array((x[0, 0], y, z[0, 0])), u
        p, u = surf(0.0732, 0.50)
        n = np.array((sx * 0.86, 0.22, 0.46)); n /= np.linalg.norm(n)
        F['eye_' + side] = (p, n, u)
        p, u = surf(0.0607, 0.05)
        F['ear_' + side] = (p, u)
        p, u = surf(0.0874, 0.10)
        F['nos_' + side] = (p, u)
    return F


FEAT = head_features()
EYE_R = 0.0022


def skin_at(Y, U, ins=None):
    """The skin's points (n, m, 3): the ring, then the bulges and dents of the head and the shoulders.
    ins (n,) or (n, m): how far each ring (each point) is shrunk (a sleeve's tuck)."""
    x, z, zs = ring_xz(Y, U)
    P = np.stack([x, np.broadcast_to(np.asarray(Y)[:, None], x.shape), z], axis=-1).astype(np.float64)
    zc = prof(Y)[0][:, None]
    out = np.stack([x, np.zeros_like(x), z - zc], axis=-1)
    on = out / np.maximum(np.linalg.norm(out, axis=-1, keepdims=True), 1e-9)
    disp = np.zeros(x.shape)
    for side in ('r', 'l'):
        e, en, _ = FEAT['eye_' + side]
        d2 = np.sum((P - e) ** 2, axis=-1)
        disp += 0.00045 * np.exp(-d2 / 0.0031 ** 2)                       # the eye's socket stands out (the brow)
        a, _ = FEAT['ear_' + side]
        q = (P - a) / np.array((0.0012, 0.0009, 0.0012))
        disp -= 0.00045 * np.exp(-np.sum(q * q, axis=-1))                  # the ear's opening: a hollow
        b, _ = FEAT['nos_' + side]
        disp -= 0.00030 * np.exp(-np.sum((P - b) ** 2, axis=-1) / 0.00042 ** 2)   # the nostril
    for key, L in LEG.items():
        q = (P - L) / np.array((0.0050, 0.0060, 0.0045))
        disp += 0.0008 * np.exp(-np.sum(q * q, axis=-1)) * (np.sign(P[..., 0]) == np.sign(L[0]))      # shoulder / hip
    # the neck: the folds where the head turns
    for yf, amp in ((0.0575, 0.00018), (0.0545, 0.00015)):
        disp -= amp * np.exp(-((P[..., 1] - yf) / 0.0006) ** 2) * smoothstep(0.1, 0.5, np.abs(on[..., 0]))
    # the mouth (liz4): the upper lip stands out over the line, a groove along it, the lower jaw set in under it - all by
    # the height over the lip line, so they go round the snout's front; faded where the ring is small (the tip)
    Yn = np.asarray(Y, dtype=np.float64)
    mouth = (smoothstep(0.0638, 0.0662, Yn) * np.clip(prof(Yn)[2] / 0.0016, 0.0, 1.0))[:, None]
    gl = P[..., 2] - lip_z(Yn)[:, None]
    disp += mouth * (0.00022 * np.exp(-((gl - 0.00075) / 0.00060) ** 2) - 0.00034 * np.exp(-(gl / 0.00032) ** 2)
                     - 0.00028 * smoothstep(-0.0002, -0.0012, gl))
    # the mouth's corner: a small hollow where the lips end
    for sx in (1.0, -1.0):
        q = (P - np.array((sx * 0.0100, 0.0648, lip_z(0.0648)))) / np.array((0.0030, 0.0011, 0.0009))
        disp -= 0.00030 * np.exp(-np.sum(q * q, axis=-1))
    if ins is not None:
        disp -= ins if np.ndim(ins) == 2 else ins[:, None]
    return P + on * disp[..., None]


# ---- the mesh being written ----------------------------------------------------------------------------------------
G = {}          # group -> list of (P (m,3,3), N (m,3,3), UV (m,3,2))


def put(group, P, N, UV):
    G.setdefault(group, []).append((np.asarray(P, np.float64), np.asarray(N, np.float64), np.asarray(UV, np.float64)))


def vnormals(V, T):
    fn = np.cross(V[T[:, 1]] - V[T[:, 0]], V[T[:, 2]] - V[T[:, 0]])
    N = np.zeros_like(V)
    for k in range(3): np.add.at(N, T[:, k], fn)
    return N / np.maximum(np.linalg.norm(N, axis=1, keepdims=True), 1e-20)


def emit_grid(group, P, S, Tc, centre=None, cap0=False, cap1=False, closed=True):
    """A grid of rings P (n, R, 3) as triangles: S (n,) the s of each ring, Tc (R + 1,) the t of each column (the
    seam's own last one). Normals from the welded grid, turned outward (away from the rings' centres)."""
    n, R, _ = P.shape
    V = P.reshape(-1, 3)
    J, I = np.meshgrid(np.arange(n - 1), np.arange(R), indexing='ij')
    J, I = J.ravel(), I.ravel()
    Ip = (I + 1) % R
    a, b, c, d = J * R + I, J * R + Ip, (J + 1) * R + Ip, (J + 1) * R + I
    T = np.concatenate([np.stack([a, b, c], 1), np.stack([a, c, d], 1)])
    UVc = np.concatenate([np.stack([np.stack([S[J], Tc[I]], 1), np.stack([S[J], Tc[I + 1]], 1), np.stack([S[J + 1], Tc[I + 1]], 1)], 1),
                          np.stack([np.stack([S[J], Tc[I]], 1), np.stack([S[J + 1], Tc[I + 1]], 1), np.stack([S[J + 1], Tc[I]], 1)], 1)])
    extraV, extraT, extraUV = [], [], []
    for on, j in ((cap0, 0), (cap1, n - 1)):
        if not on: continue
        cidx = len(V) + len(extraV)
        extraV.append(P[j].mean(axis=0))
        for i in range(R):
            extraT.append((j * R + i, j * R + (i + 1) % R, cidx))
            extraUV.append(((S[j], Tc[i]), (S[j], Tc[i + 1]), (S[j], 0.5 * (Tc[0] + Tc[-1]))))
    if extraV:
        V = np.concatenate([V, np.array(extraV)])
        T = np.concatenate([T, np.array(extraT)])
        UVc = np.concatenate([UVc, np.array(extraUV)])
    N = vnormals(V, T)
    C = centre if centre is not None else np.repeat(P.mean(axis=1), R, axis=0)
    C = np.concatenate([C, np.array(extraV)]) if extraV else C
    if np.mean(np.sum(N * (V - C), axis=1)) < 0: N = -N
    put(group, V[T], N[T], UVc)


def emit_mesh(group, V, T, UV=None):
    """Any closed mesh (welded vertices V, triangles T): normals from the mesh, outward from its middle."""
    V = np.asarray(V, np.float64); T = np.asarray(T)
    N = vnormals(V, T)
    if np.mean(np.sum(N * (V - V.mean(axis=0)), axis=1)) < 0: N = -N
    if UV is None: UV = np.zeros((len(V), 2))
    put(group, V[T], N[T], np.asarray(UV)[T])


def frames_along(C, ref=np.array((0.0, 0.0, 1.0))):
    """Per point of a path: tangent, side, up (up as near `ref` as the tangent allows)."""
    Tg = np.gradient(C, axis=0)
    Tg /= np.maximum(np.linalg.norm(Tg, axis=1, keepdims=True), 1e-12)
    r = np.broadcast_to(ref, Tg.shape).copy()
    bad = np.abs(np.sum(Tg * r, axis=1)) > 0.97
    r[bad] = np.array((0.0, 1.0, 0.0))
    side = np.cross(Tg, r); side /= np.linalg.norm(side, axis=1, keepdims=True)
    up = np.cross(side, Tg)
    return Tg, side, up


def catmull_path(pts, vals, step):
    """Points and values sampled about every `step` metres along a Catmull-Rom through pts."""
    pts = [np.asarray(p, np.float64) for p in pts]
    out_p, out_v = [], []
    n = len(pts)
    for k in range(n - 1):
        p0, p1, p2, p3 = pts[max(k - 1, 0)], pts[k], pts[k + 1], pts[min(k + 2, n - 1)]
        v0, v1, v2, v3 = vals[max(k - 1, 0)], vals[k], vals[k + 1], vals[min(k + 2, n - 1)]
        m = max(2, int(math.ceil(np.linalg.norm(p2 - p1) / step)))
        for i in range(m):
            t = i / m; t2, t3 = t * t, t * t * t
            f = lambda a0, a1, a2, a3: 0.5 * ((2 * a1) + (-a0 + a2) * t + (2 * a0 - 5 * a1 + 4 * a2 - a3) * t2 + (-a0 + 3 * a1 - 3 * a2 + a3) * t3)
            out_p.append(f(p0, p1, p2, p3)); out_v.append(max(f(v0, v1, v2, v3), 0.0))
    out_p.append(pts[-1]); out_v.append(vals[-1])
    return np.array(out_p), np.array(out_v)


def tube(group, pts, radii, R, step, region, cap0=True, cap1=True, flat=0.0, ref=np.array((0.0, 0.0, 1.0)), wobble=None):
    """A limb, a toe, a claw: a tube along a smooth path, u = 0 underneath. region(s_m, u) -> (s, t) in the atlas."""
    C, r = catmull_path(pts, radii, step)
    if wobble is not None: r = r * wobble(np.linspace(0.0, 1.0, len(r)))
    Tg, side, up = frames_along(C, ref)
    a = TAU * np.arange(R) / R
    ca, sa = -np.cos(a), np.sin(a)                    # (u 0: underneath)
    z = np.where(ca < 0, ca * (1.0 - flat), ca)
    P = C[:, None, :] + (side[:, None, :] * sa[None, :, None] + up[:, None, :] * z[None, :, None]) * r[:, None, None]
    sm = np.concatenate([[0.0], np.cumsum(np.linalg.norm(np.diff(C, axis=0), axis=1))])
    uu = np.arange(R + 1) / R
    st = [region(sm, u) for u in uu]
    S = st[0][0]
    Tc = np.array([q[1] for q in st])
    # (the region's t depends on u only, its s on the length only)
    emit_grid(group, P, S if np.ndim(S) else np.full(len(C), S), Tc if np.ndim(Tc[0]) == 0 else Tc[:, 0], centre=np.repeat(C, R, axis=0), cap0=cap0, cap1=cap1)
    return C, r


def ellipsoid(group, c, rad, seg, axis=None, uvfn=None, deform=None):
    """An ellipsoid (radii rad = (x, y, z)), welded; uv from uvfn(direction) or the cosine from `axis` (an eye)."""
    rows = seg // 2
    th = np.linspace(0.0, math.pi, rows + 1)[1:-1]
    ph = np.arange(seg) * TAU / seg
    D = np.stack([np.sin(th)[:, None] * np.cos(ph)[None, :], np.sin(th)[:, None] * np.sin(ph)[None, :], np.repeat(np.cos(th)[:, None], seg, 1)], -1).reshape(-1, 3)
    D = np.concatenate([np.array([(0, 0, 1.0)]), D, np.array([(0, 0, -1.0)])])
    P = D * np.asarray(rad)
    if deform is not None: P = deform(D, P)
    V = np.asarray(c) + P
    T = []
    nr = rows - 1
    for i in range(seg): T.append((0, 1 + i, 1 + (i + 1) % seg))
    for j in range(nr - 1):
        for i in range(seg):
            a, b = 1 + j * seg + i, 1 + j * seg + (i + 1) % seg
            T += [(a, a + seg, b + seg), (a, b + seg, b)]
    last = len(V) - 1
    for i in range(seg): T.append((last, 1 + (nr - 1) * seg + (i + 1) % seg, 1 + (nr - 1) * seg + i))
    T = np.array(T)
    if axis is not None: UV = np.stack([np.zeros(len(D)), D @ (np.asarray(axis) / np.linalg.norm(axis))], 1)
    elif uvfn is not None: UV = uvfn(D, V)
    else: UV = None
    emit_mesh(group, V, T, UV)


def write(name, origin):
    with open(os.path.join(OUT, name), 'w', newline='\n') as f:
        for g, chunks in G.items():
            P = np.concatenate([c[0] for c in chunks]).reshape(-1, 3)
            N = np.concatenate([c[1] for c in chunks]).reshape(-1, 3)
            UV = np.concatenate([c[2] for c in chunks]).reshape(-1, 2)
            Q = (P - origin) * K
            A = np.stack([Q[:, 0], Q[:, 2], -Q[:, 1], N[:, 0], N[:, 2], -N[:, 1], UV[:, 0], UV[:, 1]], 1)
            f.write('mesh %s %d\n' % (g, len(P) // 3))
            np.savetxt(f, A, fmt=['%.6f', '%.6f', '%.6f', '%.4f', '%.4f', '%.4f', '%.5f', '%.5f'])
    n = sum(sum(len(c[0]) for c in chunks) for chunks in G.values())
    print('%-14s %7d triangles' % (name, n))
    TRIS[name] = n
    return n


TRIS = {}
BLEND = []


def part(name, build, origin):
    G.clear(); build(); write(name + '.mesh', origin)
    BLEND.append((name, {g: [(c[0].copy(), c[2].copy()) for c in v] for g, v in G.items()}))


# ---- atlas regions ------------------------------------------------------------------------------------------------
A_Y0, A_Y1 = 0.0915, -0.0350           # region A: head + trunk
B_Y0, B_Y1 = -0.0170, -0.1990          # region B: the tail
C_LEN, C_CIRC = 0.036, 0.020           # region C: limbs (metres along over s 0..0.5; the design round)
D_LEN, D_CIRC = 0.012, 0.0055          # region D: toes
E_W, E_H = 0.012, 0.006                # region E: soles and lids (planar)


def uv_A(Y, U): return (A_Y0 - Y) / (A_Y0 - A_Y1), U * 0.5
def uv_B(Y, U): return (B_Y0 - Y) / (B_Y0 - B_Y1), 0.5 + U * 0.25
def reg_C(s_m, u): return np.minimum(s_m, C_LEN) / C_LEN * 0.5, 0.75 + u * 0.25
def reg_D(s_m, u): return 0.5 + np.minimum(s_m, D_LEN) / D_LEN * 0.25, 0.75 + u * 0.125


def ysteps(y0, y1):
    """The rings' places from y0 down to y1: 0.26 mm apart on the head, 0.45 on the trunk, 0.65 on the tail."""
    ys = [y0]
    y = y0
    while y > y1:
        st = 0.00026 if y > 0.056 else (0.00045 if y > -0.030 else 0.00065)
        y = max(y - st, y1)
        ys.append(y)
    return np.array(ys)


def skin_part(y0, y1, joints, R, strip, cap0=False, cap1=False):
    """The skin from y0 down to y1. joints: [(joint y, sleeve side +1 = the part goes on past the joint toward +y)]."""
    Y = ysteps(y0, y1)
    ins = np.zeros(len(Y))
    for yj, side in joints:
        hw = prof(np.array([yj]))[1][0]
        o = max(0.75 * hw, 0.0016)
        past = (Y - yj) * side
        ins = np.maximum(ins, 0.03 * hw * smoothstep(0.0, o, past))
    U = np.arange(R) / R
    # (liz4) the neck's sleeves are drawn UP underneath, 19 degrees from the joint on: the head is carried 9 - 17 degrees
    # up, and a sleeve as deep as the skin stood out under the other part as a step (the trunk's under the raised jaw,
    # the head's under the throat). Level, each still lies inside the other part's skin.
    under = np.zeros((len(Y), R))
    for yj, side in joints:
        if abs(yj - NECK[1]) < 1e-9:
            under = np.maximum(under, math.tan(math.radians(19.0)) * np.clip((Y - yj) * side, 0.0, None)[:, None]
                               * (np.clip(np.cos(TAU * U), 0.0, 1.0) ** 0.7)[None, :])
    P = skin_at(Y, U, ins[:, None] + under)
    uvf = uv_A if strip == 'A' else uv_B
    S, _ = uvf(Y, 0.0)
    Tc = uvf(0.0, np.arange(R + 1) / R)[1]
    zc = prof(Y)[0]
    centre = np.repeat(np.stack([np.zeros_like(Y), Y, zc], 1), R, axis=0)
    emit_grid('l_skin', P, S, Tc, centre=centre, cap0=cap0, cap1=cap1)


def overlap(yj):
    return max(0.75 * prof(np.array([yj]))[1][0], 0.0016)


# ---- the parts -----------------------------------------------------------------------------------------------------
def body():
    yn, yt = NECK[1], TAIL[0][1]
    skin_part(yn + overlap(yn), yt - overlap(yt), [(yn, 1), (yt, -1)], 96, 'A', cap0=True, cap1=True)


def head():
    yn = NECK[1]
    skin_part(TIP_Y, yn - overlap(yn), [(yn, -1)], 160, 'A', cap1=True)
    for side in ('r', 'l'):
        e, n, _ = FEAT['eye_' + side]
        c = e - n * 0.0007                                   # the eyeball's middle, sunk: 1.2 mm stands out
        ellipsoid('l_eye', c, (EYE_R, EYE_R, EYE_R), 40, axis=n)
        # the lids: a rim round the opening, lying on the ball (an ellipse 1.9 x 1.5 mm about the eye's axis)
        t1 = np.cross(n, np.array((0.0, 0.0, 1.0))); t1 /= np.linalg.norm(t1)       # (along the head)
        t2 = np.cross(t1, n)
        m = 72
        ang = np.arange(m + 1) / m * TAU
        ra, rb = 0.00205, 0.00165
        rho = np.sqrt((ra * np.cos(ang)) ** 2 + (rb * np.sin(ang)) ** 2)
        h = np.sqrt(np.maximum(EYE_R ** 2 - rho ** 2, 0.0)) - 0.00005
        Cl = c[None, :] + t1[None, :] * (ra * np.cos(ang))[:, None] + t2[None, :] * (rb * np.sin(ang))[:, None] + n[None, :] * h[:, None]
        Cl = Cl[:-1]
        # (a closed tube: the rim's own frame, radius 0.42 mm, thicker over the eye than under it)
        Tg = np.roll(Cl, -1, 0) - np.roll(Cl, 1, 0); Tg /= np.linalg.norm(Tg, axis=1, keepdims=True)
        rr = 0.00042 * (1.0 + 0.25 * np.clip(np.sin(ang[:-1]), 0, 1))
        out = Cl - c; out -= Tg * np.sum(out * Tg, 1, keepdims=True); out /= np.linalg.norm(out, axis=1, keepdims=True)
        bi = np.cross(Tg, out)
        R = 16
        a = np.arange(R) / R * TAU
        P = Cl[:, None, :] + (out[:, None, :] * np.cos(a)[None, :, None] + bi[:, None, :] * np.sin(a)[None, :, None]) * rr[:, None, None]
        # (a ring of rings: close it by repeating the first ring at the end - welded through emit_mesh)
        nr = len(Cl)
        V = P.reshape(-1, 3)
        T = []
        for j in range(nr):
            for i in range(R):
                a0, b0 = j * R + i, j * R + (i + 1) % R
                a1, b1 = ((j + 1) % nr) * R + i, ((j + 1) % nr) * R + (i + 1) % R
                T += [(a0, b0, b1), (a0, b1, a1)]
        T = np.array(T)
        N = vnormals(V, T)
        Cc = np.repeat(Cl, R, axis=0)
        if np.mean(np.sum(N * (V - Cc), 1)) < 0: N = -N
        sl = np.repeat(np.arange(nr) / nr, R)
        tl = np.tile(np.arange(R) / R, nr)
        UV = np.stack([0.5 + 0.25 * sl, 0.875 + 0.125 * (0.5 + 0.45 * np.cos(tl * TAU) * 0.5)], 1)
        put('l_skin', V[T], N[T], UV[T])


def tongue():
    # forked, pink, wet: 2.2 cm out from inside the mouth
    pts = [(0, 0.0870, 0.0166), (0, 0.0960, 0.0167), (0, 0.1050, 0.0168)]
    tube('l_tongue', pts, [0.0009, 0.0008, 0.0006], 12, 0.0005, reg_D, cap0=True, cap1=False, flat=0.4)
    for sx in (-1, 1):
        tube('l_tongue', [(0, 0.1048, 0.0168), (sx * 0.0008, 0.1095, 0.0169), (sx * 0.0016, 0.1128, 0.0170)], [0.0005, 0.00032, 0.0001], 8, 0.0004, reg_D, cap0=False, cap1=True, flat=0.4)


def tail_seg(k):
    a = TAIL[k][1]
    b = TAIL[k + 1][1] if k + 1 < len(TAIL) else None
    R = (80, 64, 48, 40, 28)[k]
    joints = [(a, 1)]
    y1 = TAIL_TIP_Y
    if b is not None:
        joints.append((b, -1)); y1 = b - overlap(b)
    skin_part(a + overlap(a), y1, joints, R, 'B', cap0=True, cap1=b is not None)


def leg(key):
    o = LEG[key]
    sx = -1.0 if key[1] == 'l' else 1.0
    front = key[0] == 'f'
    out = np.array((sx, 0.0, 0.0))
    if front:
        elbow = o + np.array((sx * 0.0135, -0.0040, -0.0010))
        wrist = elbow + np.array((sx * 0.0030, 0.0060, -0.0098))
        r_root, r_up, r_el, r_fa, r_wr = 0.0046, 0.0038, 0.0029, 0.0027, 0.0019
        toes = ((-28, 0.0026), (-2, 0.0040), (22, 0.0050), (46, 0.0047), (80, 0.0030))
        toe_r = 0.00085
    else:
        elbow = o + np.array((sx * 0.0160, 0.0055, 0.0006))           # (the knee)
        wrist = elbow + np.array((sx * 0.0045, -0.0105, -0.0100))     # (the ankle)
        r_root, r_up, r_el, r_fa, r_wr = 0.0062, 0.0053, 0.0036, 0.0031, 0.0021
        toes = ((-14, 0.0032), (10, 0.0052), (32, 0.0072), (54, 0.0096), (112, 0.0044))
        toe_r = 0.00095
    pad = wrist + np.array((sx * 0.0012, 0.0018 if front else -0.0005, -0.0012))
    pad[2] = max(pad[2], 0.0014)
    root = o - out * 0.004 + np.array((0, 0, 0.001))
    mid = (o + elbow) * 0.5 + np.array((0, 0, 0.0014))
    mid2 = (elbow + wrist) * 0.5 + out * 0.0007
    # one tube from inside the trunk through the shoulder, the elbow, the wrist into the palm (u 0 underneath)
    tube('l_skin', [root, o, mid, elbow, mid2, wrist, pad], [r_root, r_up * 1.05, r_up * 0.92, r_el, r_fa, r_wr, r_wr * 0.9],
         28, 0.00045, reg_C, cap0=True, cap1=False, flat=0.15)
    # the palm / sole: a flat pad on the ground
    def uv_pad(D, V):
        return np.stack([0.5 + 0.25 * np.clip((V[:, 0] - pad[0]) / E_W + 0.5, 0, 1), 0.875 + 0.125 * np.clip((V[:, 1] - pad[1]) / E_H + 0.5, 0, 1)], 1)
    ellipsoid('l_skin', pad, (r_wr * 1.35, r_wr * 1.45, r_wr * 0.62), 32, uvfn=uv_pad)
    for ang, ln in toes:
        a = math.radians(ang)
        d = np.array((sx * math.sin(a), math.cos(a), 0.0)); d /= np.linalg.norm(d)
        base = pad + d * r_wr * 0.7
        tip = base + d * ln
        tip[2] = toe_r * 0.62
        k1 = base + d * ln * 0.35 + np.array((0, 0, 0.0005))
        k2 = base + d * ln * 0.70 + np.array((0, 0, 0.0003))
        phal = 3 if ln < 0.004 else 4
        wob = lambda t, ph=phal: 1.0 + 0.10 * np.cos(t * ph * TAU) ** 8          # (the joints of the toe: a bump each)
        tube('l_skin', [base - d * 0.0006, base, k1, k2, tip], [toe_r * 1.15, toe_r, toe_r * 0.86, toe_r * 0.70, toe_r * 0.55],
             12, 0.00025, reg_D, cap0=True, cap1=True, flat=0.35, wobble=wob)
        # the claw: curved down to a point
        c0 = tip - d * 0.0002 + np.array((0, 0, 0.00012))
        c1 = tip + d * 0.0007 + np.array((0, 0, 0.00008))
        c2 = tip + d * 0.0013 + np.array((0, 0, -0.00022))
        tube('l_claw', [c0, c1, c2], [toe_r * 0.42, toe_r * 0.30, 0.00003], 8, 0.00012, reg_D, cap0=True, cap1=False)


# ---- the stone and the ground round it -----------------------------------------------------------------------------
def load_rgba(path):
    im = bpy.data.images.load(path)
    w, h = im.size
    a = np.empty(w * h * 4, np.float32); im.pixels.foreach_get(a)
    bpy.data.images.remove(im)
    return np.flipud(a.reshape(h, w, 4))          # (Blender keeps the bottom row first: rows top-down here)


ROCK = {}


def rock_height():
    """The scan's height (0..1, rows top-down) - from the packed stone_r.png (its g) or the source."""
    if 'h' not in ROCK:
        p = os.path.join(TEX, 'stone_r.png')
        ROCK['h'] = load_rgba(p)[..., 1].astype(np.float64) if os.path.exists(p) else None
    return ROCK['h']


def tri_height(P, Nd, tile):
    """The scan's height at points P (k, 3) by their directions Nd, tri-planar, tile metres a repeat (as the shader)."""
    H = rock_height()
    if H is None: return np.zeros(len(P))
    n = H.shape[0]
    def samp(u, v):
        x = (u / tile % 1.0) * n; y = (v / tile % 1.0) * n
        x0 = np.floor(x).astype(int) % n; y0 = np.floor(y).astype(int) % n
        fx, fy = x - np.floor(x), y - np.floor(y)
        x1, y1 = (x0 + 1) % n, (y0 + 1) % n
        return (H[y0, x0] * (1 - fx) + H[y0, x1] * fx) * (1 - fy) + (H[y1, x0] * (1 - fx) + H[y1, x1] * fx) * fy
    w = np.abs(Nd) ** 4; w /= w.sum(1, keepdims=True)
    # (the shader's planes in game axes: x = X, y = Z, z = -Y)
    gx, gy, gz = P[:, 0], P[:, 2], -P[:, 1]
    return w[:, 0] * samp(gz, gy) + w[:, 1] * samp(gx, gy) + w[:, 2] * samp(gx, gz)


def stone():
    """A field stone worn round: about 48 x 38 cm, its top 10.5 cm over the ground and a little flatter where the
    lizard lies; lumps and facets of its own, its foot sunk a few cm into the ground; the scan's relief on it (4 mm).
    Origin on the ground under its middle."""
    rnd = random.Random(11)
    seg, rows = 320, 160
    lumps = [(Vector((rnd.uniform(-1, 1), rnd.uniform(-1, 1), rnd.uniform(-0.3, 1))).normalized(), rnd.uniform(0.04, 0.09), rnd.uniform(2.0, 3.6)) for _ in range(9)]
    facets = [(Vector((rnd.uniform(-1, 1), rnd.uniform(-1, 1), rnd.uniform(-0.2, 1))).normalized(), rnd.uniform(0.80, 0.93)) for _ in range(7)]

    def shape(d):
        r = 1.0
        for ld, amp, sharp in lumps: r += amp * max(0.0, d.dot(ld)) ** sharp
        r += 0.018 * math.sin(d.x * 9.0 + 1.3) * math.sin(d.y * 7.0 + 0.4) * math.cos(d.z * 6.0)
        p = Vector((d.x * 0.235, d.y * 0.185, d.z * 0.135)) * r
        for fd, k in facets:
            s = p.dot(fd) - k * 0.20
            if s > 0: p -= fd * s * 0.75
        if p.z > 0: p.z *= 0.78 + 0.22 * min(1.0, (p.x * p.x / 0.035 + p.y * p.y / 0.025))
        return p + Vector((0, 0, -0.025))

    th = np.linspace(0.0, math.pi, rows + 1)
    ph = np.arange(seg) * TAU / seg
    P = np.zeros((rows + 1, seg, 3))
    for j in range(rows + 1):
        for i in range(seg):
            d = Vector((math.sin(th[j]) * math.cos(ph[i]), math.sin(th[j]) * math.sin(ph[i]), math.cos(th[j])))
            P[j, i] = shape(d)
    V = P.reshape(-1, 3)
    J, I = np.meshgrid(np.arange(rows), np.arange(seg), indexing='ij'); J, I = J.ravel(), I.ravel()
    a, b, c, d = J * seg + I, (J + 1) * seg + I, (J + 1) * seg + (I + 1) % seg, J * seg + (I + 1) % seg
    T = np.concatenate([np.stack([a, b, c], 1), np.stack([a, c, d], 1)])
    # (the poles' rows are single points: weld them)
    V[:seg] = V[0]; V[-seg:] = V[-1]
    N = vnormals(V, T)
    if np.mean(np.sum(N * (V - np.array((0, 0, -0.025))), 1)) < 0: N = -N
    # the scan's relief: out along the normal by its height (4 mm, the tile the shader's), then normals again
    hgt = tri_height(V * K, N, 0.62)
    V = V + N * ((hgt - 0.5) * 0.0045 / K)[:, None]
    N = vnormals(V, T)
    if np.mean(np.sum(N * (V - np.array((0, 0, -0.025))), 1)) < 0: N = -N
    keep = np.max(V[T][:, :, 2], axis=1) >= -0.02          # (under the ground: never seen)
    T = T[keep]
    put('l_stone', V[T], N[T], np.zeros((len(T), 3, 2)))


def rock_blob(rnd, size, flat, rough):
    """A pebble: a squashed sphere bent by a few low waves, its facets worn round; origin under its middle, sunk."""
    waves = [(np.array((rnd.gauss(0, 1), rnd.gauss(0, 1), rnd.gauss(0, 1))), rnd.uniform(0, TAU), rnd.uniform(0.04, 0.12) * rough) for _ in range(6)]
    def deform(D, P):
        r = np.ones(len(D))
        for w, ph, amp in waves: r += amp * np.sin(D @ w * 2.2 + ph)
        Q = D * r[:, None] * np.array((size, size * rnd.uniform(0.7, 0.95), size * flat))
        return Q
    return deform


def pebbles():
    rnd = random.Random(5)
    # twelve pebbles, 1 .. 6 cm (the sizes in metres before K is undone: they are not the lizard's)
    for k in range(12):
        size = (0.006, 0.008, 0.010, 0.012, 0.014, 0.017, 0.020, 0.024, 0.028, 0.034, 0.040, 0.050)[k] / K * 0.5
        flat = rnd.uniform(0.45, 0.75)
        df = rock_blob(rnd, size, flat, 1.0)
        ellipsoid('p%d.l_peb' % k, (0, 0, size * flat * 0.55), (1, 1, 1), 40 if size * K > 0.008 else 24, deform=df)
    # four patches of gravel, 50 x 50 cm, thinning out to their edges
    for k in range(4):
        n_chips = 260
        for i in range(n_chips):
            r = 0.25 / K * math.sqrt(rnd.random()) * (0.7 + 0.3 * math.sin(rnd.random() * TAU))
            a = rnd.random() * TAU
            size = rnd.uniform(0.0025, 0.0085) / K * (1.0 - 0.5 * r * K / 0.25)
            c = (r * math.cos(a), r * math.sin(a), size * 0.25)
            ellipsoid('g%d.l_grav' % k, c, (1, 1, 1), 8, deform=rock_blob(rnd, size, rnd.uniform(0.4, 0.8), 2.2))
    # six tufts of grass: 35 .. 70 blades from one root, green and dry, curved, tapered
    for k in range(6):
        n_bl = rnd.randint(35, 70)
        height = rnd.uniform(0.06, 0.14) / K
        for i in range(n_bl):
            dry = rnd.random() < 0.35
            a = rnd.random() * TAU
            r0 = rnd.uniform(0.0, 0.012) / K
            lean = rnd.uniform(0.15, 0.75)
            h = height * rnd.uniform(0.45, 1.0)
            w = rnd.uniform(0.0018, 0.0032) / K
            base = np.array((r0 * math.cos(a), r0 * math.sin(a), 0.0))
            out = np.array((math.cos(a), math.sin(a), 0.0))
            segs = 6
            ts = np.linspace(0.0, 1.0, segs + 1)
            C = base[None, :] + out[None, :] * (lean * h * ts ** 1.7)[:, None] + np.array((0, 0, 1.0))[None, :] * (h * (ts - 0.25 * lean * ts ** 2))[:, None]
            side = np.cross(out, np.array((0, 0, 1.0))); side /= np.linalg.norm(side)
            twist = rnd.uniform(-0.6, 0.6)
            ww = w * (1.0 - ts) ** 0.8 + 0.00005
            V, T = [], []
            for j, t in enumerate(ts):
                s = side * math.cos(twist * t) + out * math.sin(twist * t)
                fold = np.cross(s, (C[min(j + 1, segs)] - C[max(j - 1, 0)])); fold /= max(np.linalg.norm(fold), 1e-9)
                # (a blade folded along its middle: three points across, the middle a little forward - two faces)
                V += [C[j] - s * ww[j], C[j] + fold * ww[j] * 0.25, C[j] + s * ww[j]]
            for j in range(segs):
                q = j * 3
                T += [(q, q + 3, q + 4), (q, q + 4, q + 1), (q + 1, q + 4, q + 5), (q + 1, q + 5, q + 2)]
            V = np.array(V); T = np.array(T)
            N = vnormals(V, T)
            g = 't%d.%s' % (k, 'l_grass_d' if dry else 'l_grass')
            # (both sides: the back faces again, turned)
            put(g, V[T], N[T], np.zeros((len(T), 3, 2)))
            put(g, V[T[:, ::-1]], -N[T[:, ::-1]], np.zeros((len(T), 3, 2)))


# ---- the atlas: painted in numpy -----------------------------------------------------------------------------------
def u32(x): return (np.asarray(x) & 0xFFFFFFFF).astype(np.uint64)


def hash2(ix, iy, seed):
    """0..1 per integer cell."""
    h = (u32(ix.astype(np.int64)) * np.uint64(73856093)) ^ (u32(iy.astype(np.int64)) * np.uint64(19349663)) ^ np.uint64(seed * 83492791 + 1)
    h = h & np.uint64(0xFFFFFFFF)
    h ^= h >> np.uint64(13); h = (h * np.uint64(0x5bd1e995)) & np.uint64(0xFFFFFFFF); h ^= h >> np.uint64(15)
    return (h & np.uint64(0xFFFFFF)).astype(np.float64) / float(0xFFFFFF)


def vnoise(x, y, seed):
    """A smooth value noise (0..1)."""
    ix, iy = np.floor(x), np.floor(y); fx, fy = x - ix, y - iy
    fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy)
    a, b = hash2(ix, iy, seed), hash2(ix + 1, iy, seed)
    c, d = hash2(ix, iy + 1, seed), hash2(ix + 1, iy + 1, seed)
    return (a * (1 - fx) + b * fx) * (1 - fy) + (c * (1 - fx) + d * fx) * fy


def fbm(x, y, seed, oct=4):
    s, a, t = 0.0, 0.5, 0.0
    for o in range(oct):
        s = s + a * vnoise(x, y, seed + o * 7); t += a; a *= 0.5; x = x * 2.03 + 1.7; y = y * 2.03 + 3.1
    return s / t


def voronoi(px, py, jit, seed):
    """Cells: f1, f2 (distances in cell units), the nearest centre (cx, cy) and its id 0..1."""
    ix, iy = np.floor(px), np.floor(py)
    f1 = np.full(px.shape, 9.0); f2 = np.full(px.shape, 9.0)
    cx = np.zeros(px.shape); cy = np.zeros(px.shape); cid = np.zeros(px.shape)
    for dy in (-1, 0, 1):
        for dx in (-1, 0, 1):
            gx, gy = ix + dx, iy + dy
            ox = gx + 0.5 + (hash2(gx, gy, seed) - 0.5) * jit
            oy = gy + 0.5 + (hash2(gx, gy, seed + 1) - 0.5) * jit
            d = np.hypot(px - ox, py - oy)
            closer = d < f1
            f2 = np.where(closer, f1, np.minimum(f2, d))
            f1 = np.where(closer, d, f1)
            cx = np.where(closer, ox, cx); cy = np.where(closer, oy, cy)
            cid = np.where(closer, hash2(gx, gy, seed + 2), cid)
    return f1, f2, cx, cy, cid


# The head's shields: (y mm, across mm, half length, half width) - mirrored either side of the midline.
SHIELDS = [(90.6, 0, 0.9, 2.4), (88.7, 0, 1.0, 1.4), (88.6, 2.3, 0.7, 0.8), (86.7, 1.25, 1.1, 1.1), (81.9, 0, 3.3, 1.05),
           (83.2, 2.9, 0.9, 0.9), (80.6, 3.05, 1.4, 1.05), (77.9, 3.05, 1.3, 1.05), (75.7, 2.8, 0.8, 0.8),
           (77.0, 1.3, 1.3, 1.05), (74.7, 0, 1.5, 0.65), (73.0, 2.45, 2.3, 1.55), (71.3, 0, 0.6, 0.65),
           (84.6, 3.95, 1.2, 0.85), (86.9, 3.2, 0.6, 0.6)]


def ring_tables(Y, n=512):
    """Per y: the ring's round (metres), the arc from the spine as a table over u (n + 1 entries), and the arc from the
    spine at which the ring crosses the lip line's height (past the belly's middle where it does not: the snout's tip)."""
    U = np.arange(n + 1) / n
    P = skin_at(Y, U[:-1])
    P = np.concatenate([P, P[:, :1]], axis=1)
    seg = np.linalg.norm(np.diff(P, axis=1), axis=-1)
    cum = np.concatenate([np.zeros((len(Y), 1)), np.cumsum(seg, axis=1)], axis=1)
    circ = cum[:, -1]
    arc = cum - cum[:, n // 2:n // 2 + 1]                 # (0 on the spine: u 0.5)
    h = n // 2
    z = P[:, :h + 1, 2]; lz = lip_z(Y)[:, None]
    i = np.argmax(z >= lz, axis=1)                        # (the first point from the belly's middle that is over the line)
    r = np.arange(len(Y)); i0 = np.maximum(i - 1, 0)
    f = np.clip((lz[:, 0] - z[r, i0]) / np.maximum(z[r, i] - z[r, i0], 1e-9), 0.0, 1.0)
    lip = np.abs(arc[r, i0] * (1 - f) + arc[r, i] * f)
    lip = np.where(i == 0, circ, lip)
    return circ, arc, lip


def paint_tube(Y, U):
    """The skin's colour, height (m), roughness and occlusion over a grid of (y rows (W,), u (H,)): arrays (H, W)."""
    W, H = len(Y), len(U)
    circ, arc_t, lip_arc = ring_tables(Y)
    fi = U * 512.0
    i0 = np.clip(np.floor(fi).astype(int), 0, 511); fr = fi - i0
    A = arc_t[:, i0] * (1 - fr) + arc_t[:, i0 + 1] * fr          # (W, H)
    A = A.T                                                         # (H, W): arc from the spine (+ toward the left)
    Cc = np.broadcast_to(np.maximum(circ, 0.004)[None, :], (H, W))      # (past the snout's tip the ring is a point: no 0 / 0)
    Yg = np.broadcast_to(Y[None, :], (H, W))
    Ug = np.broadcast_to(U[:, None], (H, W))
    d = np.clip(np.abs(A) / (Cc * 0.5), 0.0, 1.0)                  # 0 on the spine, 1 the belly's middle
    along = TIP_Y - Yg                                              # metres from the snout
    side = np.sign(A + 1e-9)
    c_mid = 0.0915
    col = np.zeros((H, W, 3)); hgt = np.zeros((H, W)); rough = np.full((H, W), 0.5); ao = np.ones((H, W))
    sid = np.zeros((H, W)); edge = np.ones((H, W))
    PCX = np.zeros((H, W)); PCY = np.zeros((H, W))     # each scale's middle (along, arc): the pattern is laid by scales
    is_head = Yg > 0.0565
    is_tail = Yg < -0.0262
    is_trunk = ~is_head & ~is_tail
    # -- trunk and neck: keeled granules on the back, rounder on the flanks; the belly's plates in straight rows
    sz = 0.00088 * (Cc / c_mid) ** 0.55
    f1, f2, cx, cy, cid = voronoi(along / (sz * 1.25), A / sz, 0.75, 11)
    gran_e = np.clip((f2 - f1) * 1.7, 0, 1)
    keel = np.clip(1.0 - np.abs(A / sz - cy) * 3.0, 0, 1) * np.clip(1.0 - np.abs(along / (sz * 1.25) - cx) * 1.2, 0, 1)
    belly_k = smoothstep(0.70, 0.76, d)
    b_arc = (Cc * 0.5 - np.abs(A)) * side                       # arc from the belly's middle
    bw = np.maximum(Cc * 0.5 * 0.26 / 3.0, 1e-4)
    row_l = 0.0023
    vb = b_arc / bw + 3.0; rb = along / row_l
    pid = hash2(np.floor(vb), np.floor(rb), 21)
    fx, fy = vb - np.floor(vb), rb - np.floor(rb)
    plate_e = np.clip(np.minimum(np.minimum(fx, 1 - fx) * 6.0, np.minimum(fy * 3.0, (1 - fy) * 9.0)), 0, 1)
    tr = is_trunk
    sid = np.where(tr, np.where(belly_k > 0.5, pid, cid), sid)
    edge = np.where(tr, np.where(belly_k > 0.5, plate_e, gran_e), edge)
    PCX = np.where(tr, np.where(belly_k > 0.5, (np.floor(rb) + 0.5) * row_l, cx * sz * 1.25), PCX)
    PCY = np.where(tr, np.where(belly_k > 0.5, A, cy * sz), PCY)
    h_tr = np.where(belly_k > 0.5, 0.00012 * np.sqrt(plate_e) * (0.6 + 0.4 * fy), 0.00010 * np.sqrt(gran_e) + 0.00004 * keel * (1.0 - smoothstep(0.35, 0.55, d)))
    hgt = np.where(tr, h_tr, hgt)
    # the collar: a row of big plates across the throat (a free edge)
    coll = tr & (Yg > 0.0475) & (Yg < 0.0530) & (d > 0.62)
    cq = A / 0.0016
    ce = np.clip(np.minimum((cq - np.floor(cq)) * 5, (1 - (cq - np.floor(cq))) * 5), 0, 1) * np.clip((0.0530 - Yg) / 0.0009, 0, 1)
    edge = np.where(coll, ce, edge); sid = np.where(coll, hash2(np.floor(cq), np.zeros_like(cq), 31), sid)
    hgt = np.where(coll, 0.00016 * np.sqrt(ce) * (1.0 + 0.6 * smoothstep(0.0475, 0.0525, Yg)), hgt)
    # -- the tail: whorls of rectangular keeled scales, alternate whorls half a scale round
    c_root = np.interp(-0.0262, Y[::-1], circ[::-1])
    lw = 0.0019 * np.clip(Cc[0] / c_root, 0.15, 1.5) ** 0.6
    phase = np.cumsum(np.concatenate([[0.0], np.abs(np.diff(Y)) / lw[1:]]))
    phase = phase - np.interp(-0.0262, Y[::-1], phase[::-1])
    ph = np.broadcast_to(phase[None, :], (H, W))
    rw = np.floor(ph)
    q = (A / Cc + 0.5) * 28.0 + 0.5 * (rw % 2)
    tf, tg = ph - rw, q - np.floor(q)
    tid = hash2(np.floor(q), rw, 41)
    t_e = np.clip(np.minimum(np.minimum(tg, 1 - tg) * 5.0, np.minimum(tf * 4.0, (1 - tf) * 10.0)), 0, 1)
    t_keel = np.clip(1.0 - np.abs(tg - 0.5) * 7.0, 0, 1) * (1.0 - smoothstep(0.45, 0.7, d))
    ta = is_tail
    sid = np.where(ta, tid, sid); edge = np.where(ta, t_e, edge)
    PCX = np.where(ta, along - (tf - 0.5) * lw[None, :], PCX); PCY = np.where(ta, (np.floor(q) + 0.5 - 0.5 * (rw % 2)) / 28.0 * Cc - Cc * 0.5, PCY)
    hgt = np.where(ta, 0.00011 * np.sqrt(t_e) * (0.55 + 0.45 * tf) + 0.00004 * t_keel * t_e, hgt)
    # -- the head: shields on top, lips, temporal granules, chin shields and throat granules underneath
    hd = is_head
    ymm, amm = Yg * 1000.0, A * 1000.0
    # (liz4: the shields' sutures bent a little - the straight line between the paired shields read as a seam down the
    #  middle of the head - and their crevices milder, below)
    ymm_w = ymm + 0.22 * (fbm(along * 380.0, A * 380.0, 95, 2) - 0.5) * 2.0
    amm_w = amm + 0.16 * np.sin(ymm * 2.3 + 0.7) + 0.20 * (fbm(along * 380.0 + 5.1, A * 380.0 + 2.2, 97, 2) - 0.5) * 2.0
    best1 = np.full((H, W), 9.0); best2 = np.full((H, W), 9.0); bid = np.zeros((H, W)); bcx = np.zeros((H, W)); bcy = np.zeros((H, W))
    for k, (sy, sa, ly, la) in enumerate(SHIELDS):
        for sgn in ((1,) if sa == 0 else (1, -1)):
            dd = np.hypot((ymm_w - sy) / ly, (amm_w - sgn * sa) / la)
            closer = dd < best1
            best2 = np.where(closer, best1, np.minimum(best2, dd)); best1 = np.where(closer, dd, best1)
            bid = np.where(closer, (k * 2 + (sgn > 0)) / 40.0, bid); bcx = np.where(closer, sy, bcx); bcy = np.where(closer, sgn * sa, bcy)
    sh_e = np.clip((best2 - best1) * 2.2, 0, 1)
    top = (best1 < 1.35) & (d < 0.50) & (Yg > 0.0700)
    # granules where no shield is (the temples, the neck's top, round the eyes)
    hs = 0.00055
    g1, g2, gx_, gy_, gid = voronoi(along / hs, A / hs, 0.8, 51)
    g_e = np.clip((g2 - g1) * 1.8, 0, 1)
    # lips: the supralabials above the line, the sublabials under it; their length 1.5 mm
    # (the lip line's arc from the spine, per column: where the ring crosses the lip's height - ring_tables)
    la_ = np.broadcast_to(lip_arc[None, :], (H, W))
    dl = np.abs(A) - la_                                             # (+ under the lip line)
    lq = (Yg - 0.0640) / 0.0015
    lab = np.clip(np.minimum((lq - np.floor(lq)) * 6, (1 - (lq - np.floor(lq))) * 6), 0, 1)
    supra = (dl < 0) & (dl > -0.0013) & (Yg > 0.0640)
    sub = (dl >= 0) & (dl < 0.0011) & (Yg > 0.0640)
    lab_e = np.clip(np.minimum(lab, np.minimum(np.abs(dl) / 0.00025, 1.0)), 0, 1) * np.clip((np.where(supra, 0.0013 + dl, 0.0011 - dl)) / 0.0002, 0, 1)
    mouth = np.exp(-(dl / 0.00012) ** 2) * smoothstep(0.0640, 0.0660, Yg)
    head_sid = np.where(top, bid, np.where(supra | sub, hash2(np.floor(lq), np.sign(dl), 61), gid))
    head_e = np.where(top, sh_e, np.where(supra | sub, lab_e, g_e))
    head_h = np.where(top, 0.00007 * np.sqrt(sh_e), np.where(supra | sub, 0.00008 * np.sqrt(lab_e), 0.00007 * np.sqrt(g_e))) - 0.00012 * mouth
    sid = np.where(hd, head_sid, sid); edge = np.where(hd, head_e, edge); hgt = np.where(hd, head_h, hgt)
    PCX = np.where(hd, np.where(top, (TIP_Y * 1000 - bcx) / 1000.0, gx_ * hs), PCX); PCY = np.where(hd, np.where(top, bcy / 1000.0, gy_ * hs), PCY)
    # -- the throat (liz4): gular scales from the chin back to the collar, under the sublabials. Small at the chin
    #    (0.34 mm) and growing to 0.85 mm at the collar, IRREGULAR (cells in a bent, stretched frame), nearly flat, their
    #    crevices only a little darker than the scales. Laid in the arc from the BELLY'S middle, which runs on across it:
    #    the arc from the spine jumps there, and the cells of the two sides met in a straight line down the chin.
    #    (Before: square chin shields in a 1.9 mm grid and 0.55 mm granules, their crevices at a quarter of the cream
    #    scales' brightness - wire mesh from below.)
    g0, gg = 0.00034, (0.00085 - 0.00034) / 0.038
    gs = g0 + gg * np.clip(along, 0.0, 0.05)
    wx = fbm(along * 420.0, b_arc * 420.0, 71, 3) - 0.5; wy = fbm(along * 420.0 + 9.3, b_arc * 420.0 + 4.1, 73, 3) - 0.5
    q1, q2, qx, qy, qid = voronoi(np.log1p(gg * np.clip(along, 0.0, 0.05) / g0) / gg / 1.15 + 2.4 * wx, b_arc / gs + 2.4 * wy, 0.95, 75)
    gu_e = np.clip((q2 - q1) * 2.4, 0, 1)
    gul = (dl >= 0.0011) & (Yg > 0.0530) & ~(supra | sub)          # (under the lip line and its run on to the collar)
    w_gul = gul * np.where(Yg > 0.0640, 1.0, smoothstep(0.0011, 0.0040, dl))        # (its cream: soft-edged behind the mouth)
    sid = np.where(gul, qid, sid); edge = np.where(gul, gu_e, edge)
    hgt = np.where(gul, 0.000035 * np.sqrt(gu_e) - 0.00012 * mouth, hgt)
    PCX = np.where(gul, along, PCX); PCY = np.where(gul, A, PCY)
    soft = np.where(gul, 1.0, np.where(sub & hd, 0.5, np.where(top & hd, 0.45, 0.0)))            # (how much milder a scale's crevice and tone are)
    # ---- colour: a sand lizard's (a female's: brown, the rows of dark spots with white centres)
    pd = np.clip(np.abs(PCY) / (Cc * 0.5), 0, 1)                    # (the pattern by the scale's own middle)
    big = fbm(along * 90.0, A * 90.0, 3)
    back = np.array((0.56, 0.38, 0.18)); flank = np.array((0.40, 0.35, 0.25)); belly = np.array((0.80, 0.76, 0.58))
    w_back = 1.0 - smoothstep(0.30, 0.40, pd)
    w_belly = smoothstep(0.68, 0.78, pd)
    base = back[None, None, :] * w_back[..., None] + flank[None, None, :] * (1 - w_back)[..., None]
    base = base * (1 - w_belly)[..., None] + belly[None, None, :] * w_belly[..., None]
    base *= (0.88 + 0.24 * big)[..., None]
    # the vertebral band: darker, with a broken pale line in its middle
    vb_k = (1.0 - smoothstep(0.05, 0.09, pd)) * (~is_head) * (1.0 - smoothstep(0.03, 0.12, -Yg - 0.03))
    base = base * (1 - 0.25 * vb_k)[..., None]
    # dorsolateral pale lines
    dl_k = np.exp(-((pd - 0.33) / 0.025) ** 2) * (vnoise(PCX * 900.0, side * 3.0, 7) > 0.35) * (~is_head) * (1.0 - smoothstep(0.0, 0.06, -Yg - 0.03))
    base = base * (1 - 0.6 * dl_k)[..., None] + np.array((0.72, 0.66, 0.50))[None, None, :] * (0.6 * dl_k)[..., None]
    # rows of dark spots with white centres (ocelli): on the back (two lanes) and the flanks (one); by whole scales
    spot_t = np.zeros((H, W)); eye_t = np.zeros((H, W))
    for lane, period, seed in ((0.17, 0.0052, 81), (0.27, 0.0060, 83), (0.50, 0.0066, 85)):
        off = (seed * 0.37) % 1.0 + (side > 0) * 0.43
        k = np.floor(PCX / period + off)
        jl = hash2(k, np.full_like(k, seed) + (side > 0), seed)
        ctr = (k + 0.5 - off + (jl - 0.5) * 0.3) * period
        dx = (PCX - ctr) / (period * 0.30)
        dy = (pd - lane - (hash2(k, side, seed + 1) - 0.5) * 0.05) / 0.055
        rr = np.sqrt(dx * dx + dy * dy) + 0.25 * (vnoise(PCX * 2500.0, PCY * 2500.0, seed) - 0.5)
        on = (jl > 0.18)
        spot_t = np.maximum(spot_t, (1.0 - smoothstep(0.75, 1.0, rr)) * on)
        eye_t = np.maximum(eye_t, (1.0 - smoothstep(0.18, 0.32, rr)) * on * (hash2(k, side, seed + 2) > 0.35))
    fade = (~is_head) * (1.0 - smoothstep(0.02, 0.11, -Yg - 0.03)) * (1.0 - w_belly)
    base = base * (1 - 0.85 * spot_t * fade)[..., None] + np.array((0.08, 0.06, 0.04))[None, None, :] * (0.85 * spot_t * fade)[..., None]
    base = base * (1 - 0.85 * eye_t * fade)[..., None] + np.array((0.88, 0.86, 0.76))[None, None, :] * (0.85 * eye_t * fade)[..., None]
    # the tail: the pattern fades to a plain grey-brown toward its tip, with faint bars
    tk = smoothstep(-0.05, -0.17, Yg)
    tailc = np.array((0.45, 0.40, 0.31)) * (0.9 + 0.2 * big[..., None])
    base = base * (1 - 0.7 * tk * (1 - w_belly))[..., None] + tailc * (0.7 * tk * (1 - w_belly))[..., None]
    # the head: brown on top with dark freckles on the shields, paler sides, cream lips with dark bars, cream underneath
    hk = is_head.astype(np.float64)
    # (freckles: soft blots - a hard threshold on a value noise drew square blocks on the shields)
    freck = smoothstep(0.57, 0.64, fbm(along * 1300.0, A * 1300.0, 91, 3)) * (d < 0.45)
    hcol = np.where((d < 0.45)[..., None], np.array((0.45, 0.35, 0.23)), np.array((0.58, 0.50, 0.37)))
    hcol = hcol * (1 - 0.50 * freck)[..., None]
    hcol = np.where(supra[..., None], np.array((0.62, 0.55, 0.41)), np.where(sub[..., None], np.array((0.72, 0.67, 0.54)), hcol))
    bar = (np.abs(lq - np.floor(lq)) < 0.10) & (supra | sub) & (hash2(np.floor(lq), np.zeros_like(lq), 63) > 0.45)
    hcol = np.where(bar[..., None], hcol * 0.55, hcol)
    cream = np.array((0.82, 0.80, 0.68)) * (1.0 - 0.10 * smoothstep(0.45, 0.65, fbm(along * 500.0, b_arc * 500.0, 93, 3)))[..., None]
    hcol = np.where((d > 0.80)[..., None], cream, hcol * (1 - w_gul)[..., None] + cream * w_gul[..., None])
    hcol = hcol * (0.9 + 0.2 * big)[..., None]
    base = base * (1 - hk)[..., None] + hcol * hk[..., None]
    wt = w_gul * (1 - hk)                                          # (the throat behind the head's end, to the collar)
    base = base * (1 - wt)[..., None] + cream * wt[..., None]
    # the ears' openings and the nostrils: dark
    for side_k in ('r', 'l'):
        p, u = FEAT['ear_' + side_k]
        dd = ((Yg - p[1]) / 0.0009) ** 2 + ((Ug - u) * Cc / 0.0012) ** 2
        base = base * (1 - 0.8 * np.exp(-dd ** 2))[..., None] + np.array((0.08, 0.06, 0.05)) * (0.8 * np.exp(-dd ** 2))[..., None]
        p, u = FEAT['nos_' + side_k]
        dd = ((Yg - p[1]) / 0.00030) ** 2 + ((Ug - u) * np.maximum(Cc, 0.014) / 0.00026) ** 2
        base = base * (1 - 0.9 * np.exp(-dd ** 2))[..., None] + np.array((0.03, 0.025, 0.02)) * (0.9 * np.exp(-dd ** 2))[..., None]
    base = base * (1 - 0.8 * mouth)[..., None] + np.array((0.10, 0.07, 0.05)) * (0.8 * mouth)[..., None]
    # every scale its own tone; the crevices dark
    tone = 1.0 + (0.28 - 0.18 * soft) * (sid - 0.5)
    se = np.sqrt(np.clip(edge, 0, 1))
    cd = 0.50 - 0.36 * soft
    base = base * tone[..., None] * (1.0 - cd + cd * smoothstep(0.0, 0.45, edge))[..., None]
    col = base
    rough = 0.48 + 0.30 * (1.0 - se) - 0.04 * w_belly
    ao = 1.0 - (0.42 - 0.30 * soft) * (1.0 - smoothstep(0.0, 0.5, edge))
    rough = rough - 0.12 * soft * (1.0 - se)                       # (shallow crevices: not as matt)
    return np.clip(np.nan_to_num(col, nan=0.4), 0, 1), np.nan_to_num(hgt), np.clip(np.nan_to_num(rough, nan=0.5), 0.05, 1), np.nan_to_num(ao, nan=1.0), Cc


def paint_small(W, H, len_m, circ_m, gran, seed, under_pale=True, rings=None):
    """Limbs, toes: granules (or rings of plates) in (metres along, round); u 0 underneath."""
    s = (np.arange(W) + 0.5) / W * len_m
    u = (np.arange(H) + 0.5) / H
    S, U = np.meshgrid(s, u)
    Aa = (U - 0.5) * circ_m
    d = np.abs(U - 0.5) * 2.0
    if rings is None:
        f1, f2, cx, cy, cid = voronoi(S / (gran * 1.2), Aa / gran, 0.8, seed)
        e = np.clip((f2 - f1) * 1.8, 0, 1)
        pcx, pcy = cx * gran * 1.2, cy * gran
    else:
        rq = S / rings; rw = np.floor(rq)
        q = U * 8.0 + 0.5 * (rw % 2)
        cid = hash2(np.floor(q), rw, seed)
        e = np.clip(np.minimum(np.minimum(q - np.floor(q), 1 - (q - np.floor(q))) * 5, np.minimum((rq - rw) * 4, (1 - (rq - rw)) * 8)), 0, 1)
        pcx, pcy = (rw + 0.5) * rings, Aa
    big = fbm(S * 300.0, Aa * 300.0, seed + 5)
    top = np.array((0.45, 0.37, 0.25)); und = np.array((0.74, 0.70, 0.56))
    w_und = smoothstep(0.55, 0.85, d) if under_pale else np.zeros_like(d)
    col = top * (1 - w_und)[..., None] + und * w_und[..., None]
    col = col * (0.86 + 0.28 * big)[..., None]
    sp = vnoise(pcx * 700.0, pcy * 700.0, seed + 9)
    col = np.where(((sp > 0.70) & (w_und < 0.5))[..., None], col * 0.45, col)
    col = np.where(((sp < 0.12) & (w_und < 0.5))[..., None], np.array((0.80, 0.77, 0.66)), col)
    col = col * (0.86 + 0.28 * cid)[..., None] * (0.55 + 0.45 * smoothstep(0.0, 0.45, e))[..., None]
    h = 0.00006 * np.sqrt(e)
    rough = 0.40 + 0.30 * (1 - np.sqrt(e))
    ao = 0.62 + 0.38 * smoothstep(0.0, 0.5, e)
    return np.clip(col, 0, 1), h, rough, ao


def normals_from(h, ds, dt):
    """The tangent normal (x along +s, y along +t) of a height field h (rows = t) with texel sizes ds, dt (metres;
    dt may vary per column)."""
    gy, gx = np.gradient(h)
    nx = -gx / ds; ny = -gy / dt
    n = np.stack([nx, ny, np.ones_like(h)], -1)
    return n / np.linalg.norm(n, axis=-1, keepdims=True)


def write_png(path, arr):
    arr = np.ascontiguousarray(np.clip(arr, 0, 255).astype(np.uint8))
    if arr.ndim == 2: arr = arr[..., None]
    H, W, C = arr.shape
    ct = {1: 0, 3: 2, 4: 6}[C]
    raw = np.concatenate([np.zeros((H, 1), np.uint8), arr.reshape(H, W * C)], axis=1).tobytes()
    def chunk(t, d): return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', W, H, 8, ct, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(raw, 8)) + chunk(b'IEND', b''))


def save_jpeg(path, arr, quality=92):
    """arr (H, W, 3) 0..1, rows top-down."""
    H, W, _ = arr.shape
    im = bpy.data.images.new('tmp_jpg', W, H, alpha=False)
    px = np.ones((H, W, 4), np.float32); px[..., :3] = np.flipud(arr)
    im.pixels.foreach_set(px.ravel())
    im.filepath_raw = path; im.file_format = 'JPEG'
    im.save(filepath=path, quality=quality)          # (the bytes as they are: no view transform)
    bpy.data.images.remove(im)


def paint_atlas():
    N = 2048
    col = np.zeros((N, N, 3)); nrm = np.zeros((N, N, 3)); nrm[..., 2] = 1.0; rough = np.full((N, N), 0.6); ao = np.ones((N, N))
    # A: head + trunk (rows 0..1023)
    Y = A_Y0 - (np.arange(N) + 0.5) / N * (A_Y0 - A_Y1)
    U = (np.arange(1024) + 0.5) / 1024
    c, h, r, o, Cc = paint_tube(Y, U)
    col[0:1024], rough[0:1024], ao[0:1024] = c, r, o
    nrm[0:1024] = normals_from(h, (A_Y0 - A_Y1) / N, Cc / 1024.0)
    print('[atlas] A done')
    Y = B_Y0 - (np.arange(N) + 0.5) / N * (B_Y0 - B_Y1)
    U = (np.arange(512) + 0.5) / 512
    c, h, r, o, Cc = paint_tube(Y, U)
    col[1024:1536], rough[1024:1536], ao[1024:1536] = c, r, o
    nrm[1024:1536] = normals_from(h, (B_Y0 - B_Y1) / N, Cc / 512.0)
    print('[atlas] B done')
    c, h, r, o = paint_small(1024, 512, C_LEN, C_CIRC, 0.00050, 101)
    col[1536:, :1024], rough[1536:, :1024], ao[1536:, :1024] = c, r, o
    nrm[1536:, :1024] = normals_from(h, C_LEN / 1024, C_CIRC / 512)
    c, h, r, o = paint_small(512, 256, D_LEN, D_CIRC, 0.0, 111, rings=0.00045)
    col[1536:1792, 1024:1536], rough[1536:1792, 1024:1536], ao[1536:1792, 1024:1536] = c, r, o
    nrm[1536:1792, 1024:1536] = normals_from(h, D_LEN / 512, D_CIRC / 256)
    c, h, r, o = paint_small(512, 256, E_W, E_H, 0.00035, 121, under_pale=False)
    col[1792:, 1024:1536], rough[1792:, 1024:1536], ao[1792:, 1024:1536] = c, r, o
    nrm[1792:, 1024:1536] = normals_from(h, E_W / 512, E_H / 256)
    c, h, r, o = paint_small(512, 512, C_LEN, C_CIRC, 0.00050, 131)
    col[1536:, 1536:], rough[1536:, 1536:], ao[1536:, 1536:] = c, r, o
    nrm[1536:, 1536:] = normals_from(h, C_LEN / 512, C_CIRC / 512)
    write_png(os.path.join(TEX, 'lizard_c.png'), col * 255.0 + 0.5)
    write_png(os.path.join(TEX, 'lizard_n.png'), np.concatenate([(nrm[..., :2] * 0.5 + 0.5) * 255.0 + 0.5, ao[..., None] * 255.0 + 0.5], -1))
    write_png(os.path.join(TEX, 'lizard_r.png'), rough * 255.0 + 0.5)
    print('[atlas] written')


def pack_rock(src):
    """ambientCG Rock047 (CC0) 2K: colour, the normal (GL: y up the picture -> y down the rows here), roughness,
    occlusion, height -> stone_c.jpg, stone_n.jpg (r, g normal, b occlusion), stone_r.png (r roughness, g height)."""
    pre = os.path.join(src, 'Rock047_2K-JPG_')
    c = load_rgba(pre + 'Color.jpg')[..., :3]
    n = load_rgba(pre + 'NormalGL.jpg')[..., :3]
    r = load_rgba(pre + 'Roughness.jpg')[..., 0]
    o = load_rgba(pre + 'AmbientOcclusion.jpg')[..., 0]
    h = load_rgba(pre + 'Displacement.jpg')[..., 0]
    save_jpeg(os.path.join(TEX, 'stone_c.jpg'), c, 90)
    save_jpeg(os.path.join(TEX, 'stone_n.jpg'), np.stack([n[..., 0], 1.0 - n[..., 1], o], -1), 92)
    write_png(os.path.join(TEX, 'stone_r.png'), np.stack([r, h, np.zeros_like(r)], -1) * 255.0 + 0.5)
    ROCK.clear()
    print('[rock] packed from', src)


# ---- a close render (LIZ_RENDER) ------------------------------------------------------------------------------------
def build_blend():
    for ob in list(bpy.data.objects): bpy.data.objects.remove(ob)
    mats = {}
    def img(name, cs):
        p = os.path.join(TEX, name)
        if not os.path.exists(p): return None
        im = bpy.data.images.load(p); im.colorspace_settings.name = cs
        return im
    def mat_skin():
        m = bpy.data.materials.new('l_skin'); m.use_nodes = True
        nt = m.node_tree; bs = nt.nodes['Principled BSDF']
        tc, tn, tr = img('lizard_c.png', 'sRGB'), img('lizard_n.png', 'Non-Color'), img('lizard_r.png', 'Non-Color')
        uvm = nt.nodes.new('ShaderNodeUVMap'); uvm.uv_map = 'UV'
        ic = nt.nodes.new('ShaderNodeTexImage'); ic.image = tc
        inn = nt.nodes.new('ShaderNodeTexImage'); inn.image = tn
        ir = nt.nodes.new('ShaderNodeTexImage'); ir.image = tr
        for i in (ic, inn, ir): nt.links.new(uvm.outputs['UV'], i.inputs['Vector'])
        sep = nt.nodes.new('ShaderNodeSeparateColor'); nt.links.new(inn.outputs['Color'], sep.inputs['Color'])
        inv = nt.nodes.new('ShaderNodeMath'); inv.operation = 'SUBTRACT'; inv.inputs[0].default_value = 1.0
        nt.links.new(sep.outputs['Green'], inv.inputs[1])
        com = nt.nodes.new('ShaderNodeCombineColor')
        nt.links.new(sep.outputs['Red'], com.inputs['Red']); nt.links.new(inv.outputs[0], com.inputs['Green']); com.inputs['Blue'].default_value = 1.0
        nm = nt.nodes.new('ShaderNodeNormalMap'); nm.uv_map = 'UV'; nt.links.new(com.outputs['Color'], nm.inputs['Color'])
        nt.links.new(nm.outputs['Normal'], bs.inputs['Normal'])
        mul = nt.nodes.new('ShaderNodeMixRGB'); mul.blend_type = 'MULTIPLY'; mul.inputs['Fac'].default_value = 1.0
        nt.links.new(ic.outputs['Color'], mul.inputs['Color1']); nt.links.new(sep.outputs['Blue'], mul.inputs['Color2'])
        nt.links.new(mul.outputs['Color'], bs.inputs['Base Color'])
        nt.links.new(ir.outputs['Color'], bs.inputs['Roughness'])
        bs.inputs['Subsurface Weight'].default_value = 0.08
        bs.inputs['Subsurface Radius'].default_value = (0.002, 0.001, 0.0006)
        return m
    def mat_flat(name, rgb, rough, spec=0.5):
        m = bpy.data.materials.new(name); m.use_nodes = True
        bs = m.node_tree.nodes['Principled BSDF']
        bs.inputs['Base Color'].default_value = (*rgb, 1.0); bs.inputs['Roughness'].default_value = rough
        return m
    def mat_eye():
        m = bpy.data.materials.new('l_eye'); m.use_nodes = True
        nt = m.node_tree; bs = nt.nodes['Principled BSDF']
        uvm = nt.nodes.new('ShaderNodeUVMap'); uvm.uv_map = 'UV'
        sep = nt.nodes.new('ShaderNodeSeparateXYZ'); nt.links.new(uvm.outputs['UV'], sep.inputs['Vector'])
        ramp = nt.nodes.new('ShaderNodeValToRGB')
        cr = ramp.color_ramp
        cr.elements[0].position = 0.66; cr.elements[0].color = (0.02, 0.015, 0.01, 1)
        cr.elements[1].position = 0.92; cr.elements[1].color = (0.45, 0.24, 0.06, 1)
        e = cr.elements.new(0.935); e.color = (0.003, 0.003, 0.003, 1)
        nt.links.new(sep.outputs['Y'], ramp.inputs['Fac'])
        nt.links.new(ramp.outputs['Color'], bs.inputs['Base Color'])
        bs.inputs['Roughness'].default_value = 0.03
        bs.inputs['Coat Weight'].default_value = 1.0
        return m
    mats['l_skin'] = mat_skin(); mats['l_eye'] = mat_eye()
    mats['l_claw'] = mat_flat('l_claw', (0.04, 0.032, 0.025), 0.3)
    mats['l_mouth'] = mat_flat('l_mouth', (0.02, 0.015, 0.012), 0.6)
    mats['l_tongue'] = mat_flat('l_tongue', (0.40, 0.11, 0.13), 0.25)
    def mat_stone():
        m = bpy.data.materials.new('l_stone'); m.use_nodes = True
        nt = m.node_tree; bs = nt.nodes['Principled BSDF']
        tc = img('stone_c.jpg', 'sRGB')
        tco = nt.nodes.new('ShaderNodeTexCoord')
        mp = nt.nodes.new('ShaderNodeMapping'); mp.inputs['Scale'].default_value = (1 / 0.62, 1 / 0.62, 1 / 0.62)
        nt.links.new(tco.outputs['Object'], mp.inputs['Vector'])
        ic = nt.nodes.new('ShaderNodeTexImage'); ic.image = tc; ic.projection = 'BOX'; ic.projection_blend = 0.3
        nt.links.new(mp.outputs['Vector'], ic.inputs['Vector'])
        nt.links.new(ic.outputs['Color'], bs.inputs['Base Color'])
        bs.inputs['Roughness'].default_value = 0.85
        return m
    mats['l_stone'] = mat_stone()
    rest = {'body': (0, 0, 0), 'head': tuple(NECK), 'tongue': tuple(SNOUT)}
    for k in range(5): rest['tail%d' % (k + 1)] = tuple(TAIL[k])
    for key, L in LEG.items(): rest['leg_' + key] = tuple(L)
    rest['stone'] = (0, 0, 0)
    stone_top = max(np.concatenate([c[0] for c in BLEND[[n for n, _ in BLEND].index('stone')][1]['l_stone']]).reshape(-1, 3)[:, 2]) if 'stone' in [n for n, _ in BLEND] else 0.0
    for name, groups in BLEND:
        if name not in rest: continue
        for g, chunks in groups.items():
            P = np.concatenate([c[0] for c in chunks]).reshape(-1, 3)
            UV = np.concatenate([c[1] for c in chunks]).reshape(-1, 2)
            me = bpy.data.meshes.new(name + '_' + g)
            n = len(P)
            me.from_pydata(P.tolist(), [], [(i, i + 1, i + 2) for i in range(0, n, 3)])
            uvl = me.uv_layers.new(name='UV')
            uv = UV.copy(); uv[:, 1] = 1.0 - uv[:, 1]
            uvl.data.foreach_set('uv', uv.ravel())
            me.update()
            me.shade_smooth()
            ob = bpy.data.objects.new(name + '_' + g, me)
            mn = g.split('.')[-1]
            if mn in mats: me.materials.append(mats[mn])
            bpy.context.scene.collection.objects.link(ob)
            # merge the duplicates for smooth shading
            bpy.context.view_layer.objects.active = ob
            ob.select_set(True)
            bpy.ops.object.mode_set(mode='EDIT'); bpy.ops.mesh.select_all(action='SELECT'); bpy.ops.mesh.remove_doubles(threshold=1e-7)
            bpy.ops.object.mode_set(mode='OBJECT'); ob.select_set(False)
            if name == 'stone':
                ob.location = (0.03, -0.02, -stone_top + 0.0015)      # (the lizard on its top)
            else:
                ob.scale = (K, K, K)


def tongue_rel(head_pitch):
    """The tongue's pitch against the head (radians, + up): game/story_lizard.h liz_tongue_pitch."""
    return min(max(-0.12 - head_pitch, math.radians(-40.0)), 0.0)


def pose(pitch_deg=0.0, tongue=0.0, yaw_deg=0.0):
    """The head raised by pitch_deg and turned by yaw_deg (+ to its right) about the neck, the tongue out 0 .. 1
    (as lizard_pose lays them)."""
    from mathutils import Matrix
    a = math.radians(pitch_deg)
    S = Matrix.Scale(K, 4)
    Hm = Matrix.Translation(Vector(NECK) * K) @ Matrix.Rotation(-math.radians(yaw_deg), 4, 'Z') @ Matrix.Rotation(a, 4, 'X') @ Matrix.Translation(-Vector(NECK) * K)
    for ob in bpy.data.objects:
        if ob.name.startswith('head_'): ob.matrix_world = Hm @ S
        elif ob.name.startswith('tongue_'):
            ob.hide_render = tongue <= 0.0
            ob.matrix_world = (Hm @ Matrix.Translation(Vector(SNOUT) * K) @ Matrix.Rotation(tongue_rel(a), 4, 'X')
                               @ Matrix.Diagonal((1.0, max(tongue, 0.02), 1.0, 1.0)) @ Matrix.Translation((0.0, -0.003 * K, 0.0))
                               @ S @ Matrix.Translation(-Vector(SNOUT)))


def render_scene():
    s = bpy.context.scene
    s.render.engine = 'CYCLES'
    s.cycles.samples = 128; s.cycles.use_denoising = True
    try:
        prefs = bpy.context.preferences.addons['cycles'].preferences
        prefs.compute_device_type = 'OPTIX'; prefs.get_devices()
        for d in prefs.devices: d.use = True
        s.cycles.device = 'GPU'
    except Exception:
        pass
    w = bpy.data.worlds.new('w'); s.world = w; w.use_nodes = True
    bg = w.node_tree.nodes['Background']; bg.inputs['Color'].default_value = (0.55, 0.62, 0.72, 1); bg.inputs['Strength'].default_value = 0.6
    sun = bpy.data.lights.new('sun', 'SUN'); sun.energy = 4.0; sun.angle = math.radians(1.5); sun.color = (1.0, 0.88, 0.72)
    so = bpy.data.objects.new('sun', sun); s.collection.objects.link(so)
    cam = bpy.data.cameras.new('cam'); cam.clip_start = 0.01
    co = bpy.data.objects.new('cam', cam); s.collection.objects.link(co); s.camera = co
    return so, co


def shot(so, co, path, pos, tgt, lens=100.0, fstop=8.0, sun=(62.0, -35.0), size=(1600, 1000), stone=True, **how):
    """One picture: the camera at pos looking at tgt (metres, the lizard's own frame: +y its snout's way, z up)."""
    s = bpy.context.scene
    pose(**how)
    for ob in bpy.data.objects:
        if ob.name.startswith('stone_'): ob.hide_render = not stone
    so.rotation_euler = (math.radians(sun[0]), 0, math.radians(sun[1]))
    pos, tgt = Vector(pos), Vector(tgt)
    co.location = pos
    co.rotation_euler = (tgt - pos).to_track_quat('-Z', 'Y').to_euler()
    co.data.lens = lens; co.data.dof.use_dof = fstop > 0; co.data.dof.aperture_fstop = max(fstop, 0.1)
    co.data.dof.focus_distance = (tgt - pos).length
    s.render.resolution_x, s.render.resolution_y = size
    s.render.filepath = path
    bpy.ops.render.render(write_still=True)


def render(path):
    so, co = render_scene()
    shot(so, co, path, (0.25, 0.34, 0.11), (0.0, 0.055, 0.016))


def render_views(prefix):
    """The head from where its flaws show (LIZ_VIEWS=<prefix>): head-on, from below, the head raised with the tongue
    out (level with it, and from the front a little under it), three-quarter."""
    so, co = render_scene()
    hd = (0.0, 0.064, 0.016)
    shot(so, co, prefix + 'front.png', (0.0, 0.40, 0.026), (0.0, 0.085, 0.018), lens=200, fstop=45, sun=(55.0, 150.0), size=(1280, 800), pitch_deg=9.0)
    shot(so, co, prefix + 'below.png', (0.03, 0.14, -0.26), (0.0, 0.050, 0.012), lens=150, fstop=16, sun=(160.0, 20.0), size=(1280, 800), stone=False, pitch_deg=9.0)
    shot(so, co, prefix + 'pitch_front.png', (0.0, 0.40, 0.020), (0.0, 0.085, 0.020), lens=200, fstop=45, sun=(55.0, 150.0), size=(1280, 800), pitch_deg=17.0, tongue=1.0)
    shot(so, co, prefix + 'pitch_side.png', (0.36, 0.075, 0.022), (0.0, 0.075, 0.018), lens=180, fstop=16, sun=(55.0, 70.0), size=(1280, 800), pitch_deg=17.0, tongue=1.0)
    shot(so, co, prefix + 'q34.png', (0.20, 0.28, 0.075), hd, lens=150, fstop=11, sun=(60.0, 110.0), size=(1280, 800), pitch_deg=9.0, tongue=1.0)
    shot(so, co, prefix + 'top.png', (0.0, 0.085, 0.30), (0.0, 0.070, 0.016), lens=150, fstop=16, sun=(40.0, -30.0), size=(1280, 800), pitch_deg=0.0)


# ---- write ---------------------------------------------------------------------------------------------------------
if os.environ.get('LIZ_ROCK_SRC'):
    pack_rock(os.environ['LIZ_ROCK_SRC'])
QUICK = bool(os.environ.get('LIZ_QUICK'))        # (the stone and the ground are kept as they are: a look at the lizard)
for f in os.listdir(OUT):
    if f.endswith('.mesh') and not (QUICK and f in ('stone.mesh', 'pebbles.mesh')): os.remove(os.path.join(OUT, f))

part('body', body, np.zeros(3))
part('head', head, NECK)
part('tongue', tongue, SNOUT)
for k in range(len(TAIL)):
    part('tail%d' % (k + 1), lambda k=k: tail_seg(k), TAIL[k])
for key in ('fl', 'fr', 'bl', 'br'):
    part('leg_' + key, lambda key=key: leg(key), LEG[key])
# (the stone and the ground round it are not the lizard's size: written unscaled - K is undone here)
K_LIZ = K
if not QUICK:
    K = 1.0
    part('stone', stone, np.zeros(3))
    K = K_LIZ
    part('pebbles', pebbles, np.zeros(3))
print('lizard total %d triangles' % sum(v for k, v in TRIS.items() if k not in ('stone.mesh', 'pebbles.mesh')))
if not os.environ.get('LIZ_NO_TEX'):
    paint_atlas()
if os.environ.get('LIZ_BLEND') or os.environ.get('LIZ_RENDER') or os.environ.get('LIZ_VIEWS'):
    build_blend()
    if os.environ.get('LIZ_BLEND'):
        bpy.ops.wm.save_as_mainfile(filepath=os.path.join(OUT, 'lizard.blend'))
    if os.environ.get('LIZ_RENDER'):
        render(os.environ['LIZ_RENDER'])
    if os.environ.get('LIZ_VIEWS'):
        render_views(os.environ['LIZ_VIEWS'])
