# The shark (2026-12-03): run in Blender -
#   blender -b --python tools/shark/make_shark.py
# Writes assets/shark/shark_lod0.qsk, shark_lod1.qsk, shark_lod2.qsk (the engine's skinned shark:
# vk_engine/sharks.cpp) and assets/shark/shark.blend (the three levels as objects, to look at).
#
# THE ANIMAL: a great-white-like body 4.5 m long - a torpedo with its greatest girth a little before
# the middle, a conical snout, an underslung mouth (a U cut into the underside: the lower jaw is the
# tongue of skin inside the U and swings down about its corners; a palate and a floor behind it,
# two rows of teeth above and below; the upper teeth and gum come down as the mouth opens - the
# upper jaw's protrusion), eyes, five gill slits (grooves here, their dark lines in the material:
# shaders/shark_skin.glsl - keep GILL_Z / GILL_SLANT in step), a first dorsal fin, long sickle
# pectorals, pelvic fins, a small second dorsal and anal fin, keels on the tail's stalk and a
# crescent tail with the larger upper lobe.
#
# HOW: every surface is a parametric grid (the body: rings of a superellipse section whose half
# width / top / bottom follow tables down the length; a fin: aerofoil sections lofted along its
# span, flared at the root) at three densities - the same shapes, so the levels agree. Normals
# are the smooth normals of each surface. Nothing is sculpted by hand: change a number, run again.
#
# FOR THE ENGINE: vertex = position, normal, uv, 4 bones + weights (the .qchar vertex).
#   uv.x = z / LT (0 the snout's tip .. ~1 the tail's)            - the material's "along the body"
#   uv.y = 2 * part + v:  part 0 body (v: 0 belly .. 1 back, by height in its section)
#                         part 1 fin  (v: how dark - 1 the back's grey, 0 the belly's white)
#                         part 2 eye, part 3 the mouth's inside (v: 1 gum at the lips .. 0 deep),
#                         part 4 teeth
#   bones: the spine's joints from the snout back ("spine00".., each carries the body from its
#   joint to the next; a vertex blends two), "jaw" (hinged at the mouth's corners), "ujaw" (the
#   upper teeth and gum), "pecL", "pecR" (the pectoral fins about their roots).
# Model space = game space: x right, y up, the snout toward -z, the origin on the body's axis
# 1.35 m behind the snout's tip (about where it balances).
import bpy, math, os, struct
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.normpath(os.path.join(HERE, '..', '..', 'assets', 'shark'))
os.makedirs(OUT, exist_ok=True)

LB = 3.90          # snout tip to the tail fin's origin (m)
LT = 4.60          # the length uv.x is measured in
ZA = 1.35          # the model's origin behind the snout tip
GILL_Z = [0.84, 0.905, 0.97, 1.035, 1.10]
GILL_SLANT = 0.07  # a slit's z grows by this over v 0..1 (it leans back going up)
GILL_V = (0.26, 0.66)

# ---------------------------------------------------------------- the body's section down its length
#        t      half width  top     bottom
TAB = [(0.000, 0.000, 0.000, 0.000),
       (0.004, 0.030, 0.021, 0.015),
       (0.010, 0.050, 0.036, 0.025),
       (0.020, 0.086, 0.063, 0.043),
       (0.050, 0.142, 0.110, 0.078),
       (0.100, 0.205, 0.180, 0.150),
       (0.150, 0.262, 0.236, 0.225),
       (0.220, 0.320, 0.300, 0.290),
       (0.300, 0.355, 0.360, 0.345),
       (0.400, 0.365, 0.385, 0.368),
       (0.500, 0.345, 0.365, 0.348),
       (0.600, 0.295, 0.315, 0.298),
       (0.700, 0.225, 0.250, 0.232),
       (0.800, 0.155, 0.180, 0.162),
       (0.900, 0.100, 0.115, 0.100),
       (0.960, 0.082, 0.082, 0.068),
       (1.000, 0.078, 0.068, 0.058),
       (1.080, 0.060, 0.050, 0.045)]
TAB = np.array(TAB)


def pchip(xs, ys):
    """a monotone cubic through (xs, ys): no overshoot between the table's rows"""
    n = len(xs)
    h = np.diff(xs); d = np.diff(ys) / h
    m = np.zeros(n)
    m[0], m[-1] = d[0], d[-1]
    for i in range(1, n - 1):
        if d[i - 1] * d[i] > 0:
            w1, w2 = 2 * h[i] + h[i - 1], h[i] + 2 * h[i - 1]
            m[i] = (w1 + w2) / (w1 / d[i - 1] + w2 / d[i])

    def f(x):
        x = min(max(x, xs[0]), xs[-1])
        if x < xs[1]:
            return ys[1] * math.sqrt(x / xs[1])          # (the snout's tip is round, not a cone's point)
        i = min(max(int(np.searchsorted(xs, x)) - 1, 0), n - 2)
        t = (x - xs[i]) / h[i]
        h00 = (1 + 2 * t) * (1 - t) ** 2; h10 = t * (1 - t) ** 2
        h01 = t * t * (3 - 2 * t); h11 = t * t * (t - 1)
        return h00 * ys[i] + h10 * h[i] * m[i] + h01 * ys[i + 1] + h11 * h[i] * m[i + 1]
    return f


F_HW, F_TOP, F_BOT = pchip(TAB[:, 0], TAB[:, 1]), pchip(TAB[:, 0], TAB[:, 2]), pchip(TAB[:, 0], TAB[:, 3])


def sstep(a, b, x):
    if a == b:
        return 0.0 if x < a else 1.0
    t = min(max((x - a) / (b - a), 0.0), 1.0)
    return t * t * (3 - 2 * t)


def yc(t):                       # the axis rises a little into the tail's stalk
    return 0.05 * sstep(0.6, 1.0, t)


def e_top(t): return 2.0 / 2.25
def e_bot(t): return 2.0 / (2.25 + 0.85 * (1.0 - sstep(0.10, 0.30, t)))      # the head's underside is flatter


def body_pt(t, th):
    """a point of the body's skin: t along (0 snout .. 1 the tail fin's origin), th round (0 = +x, pi/2 = the back)"""
    hw, top, bot = F_HW(t), F_TOP(t), F_BOT(t)
    c, s = math.cos(th), math.sin(th)
    e = e_top(t) if s >= 0 else e_bot(t)
    x = hw * math.copysign(abs(c) ** e, c)
    y = (top if s >= 0 else bot) * math.copysign(abs(s) ** e, s)
    # the keels on the tail's stalk
    x += math.copysign(0.035 * sstep(0.86, 0.97, t) * math.exp(-(s / 0.33) ** 2), c)
    return np.array([x, yc(t) + y, t * LB])


def belly_y(z, x):
    """the underside's height at plan position (z, x)"""
    t = z / LB
    hw, bot = max(F_HW(t), 1e-5), F_BOT(t)
    e = e_bot(t)
    c = min(abs(x) / hw, 1.0) ** (1.0 / e)
    s = math.sqrt(max(1.0 - c * c, 0.0))
    return yc(t) - bot * s ** e


def body_v(t, y):
    top, bot = F_TOP(t), F_BOT(t)
    return min(max((y - (yc(t) - bot)) / max(top + bot, 1e-5), 0.0), 1.0)


# ---------------------------------------------------------------- the skeleton
SPINE_T = [0.0, 0.20, 0.29, 0.38, 0.47, 0.56, 0.65, 0.73, 0.81, 0.88, 0.95, 1.02, 1.09]
SPINE_END = 1.17
NS = len(SPINE_T)
B_JAW, B_UJAW, B_PECL, B_PECR = NS, NS + 1, NS + 2, NS + 3
MOUTH_ZF, MOUTH_ZC, MOUTH_XC = 0.27, 0.62, 0.205      # the U: its front, its corners (z), half width at the corners


def spine_w(z):
    """the two spine bones a point at z hangs on"""
    t = z / LB
    k = NS - 1
    for i in range(NS - 1):
        if t < SPINE_T[i + 1]:
            k = i
            break
    t0 = SPINE_T[k]; t1 = SPINE_T[k + 1] if k + 1 < NS else SPINE_END
    a = min(max((t - t0) / (t1 - t0), 0.0), 1.0)
    if a < 0.5 and k > 0:
        w = 0.5 - a
        return [(k, 1.0 - w), (k - 1, w)]
    if a > 0.5 and k < NS - 1:
        w = a - 0.5
        return [(k, 1.0 - w), (k + 1, w)]
    return [(k, 1.0)]


def mix_w(base, bone, w):
    """`w` of a vertex's weight goes to `bone`"""
    w = min(max(w, 0.0), 1.0)
    out = [(b, x * (1.0 - w)) for (b, x) in base if x * (1.0 - w) > 1e-4]
    if w > 1e-4:
        out.append((bone, w))
    return out


def mouth_x(z):                  # the U's half width at z
    a = min(max((z - MOUTH_ZF) / (MOUTH_ZC - MOUTH_ZF), 0.0), 1.0)
    return MOUTH_XC * a ** 0.52


_U = None
def u_curve():
    """the U as plan points (z, x >= 0), from the front to the corner"""
    global _U
    if _U is None:
        pts = []
        for i in range(400):
            a = (i / 399.0) ** 2            # (dense at the front, where it turns)
            z = MOUTH_ZF + (MOUTH_ZC - MOUTH_ZF) * a
            pts.append((z, mouth_x(z)))
        _U = np.array(pts)
    return _U


def u_nearest(z, x):
    U = u_curve()
    d = (U[:, 0] - z) ** 2 + (U[:, 1] - abs(x)) ** 2
    i = int(np.argmin(d))
    return U[i, 0], math.copysign(U[i, 1], x) if abs(x) > 1e-6 else 0.0, math.sqrt(d[i])


def jaw_w(z):                    # how much of the lower jaw's swing a point at z takes (none at the hinge)
    return sstep(MOUTH_ZC + 0.02, MOUTH_ZC - 0.13, z)


class Soup:
    """one level's surfaces: vertices with what the engine needs, triangles oriented outward by each vertex's 'inside' point"""
    def __init__(self):
        self.p, self.uv, self.w, self.inner, self.tris, self.flat = [], [], [], [], [], []

    def vert(self, p, u, v2, w, inner):
        self.p.append(np.array(p, dtype=float)); self.uv.append((u, v2)); self.w.append(w); self.inner.append(np.array(inner, dtype=float))
        return len(self.p) - 1

    def tri(self, a, b, c):
        if a == b or b == c or a == c:
            return
        pa, pb, pc = self.p[a], self.p[b], self.p[c]
        n = np.cross(pb - pa, pc - pa)
        if float(np.dot(n, n)) < 1e-18:
            return
        out = (pa + pb + pc) / 3.0 - (self.inner[a] + self.inner[b] + self.inner[c]) / 3.0
        self.tris.append((a, b, c) if float(np.dot(n, out)) >= 0 else (a, c, b))

    def quad(self, a, b, c, d):
        self.tri(a, b, c); self.tri(a, c, d)


# ---------------------------------------------------------------- the body, with the mouth cut into it
def rings(lod):
    """where the body's rings stand (z): close together on the head and across the gills"""
    if lod == 0:
        spec = [(0.0, 0.012), (0.10, 0.016), (0.74, 0.0095), (1.14, 0.03), (1.6, 0.042), (3.3, 0.03), (LB, 0.03)]
    elif lod == 1:
        spec = [(0.0, 0.03), (0.12, 0.045), (0.70, 0.07), (1.2, 0.11), (3.2, 0.08), (LB, 0.08)]
    else:
        spec = [(0.0, 0.07), (0.15, 0.16), (0.9, 0.24), (3.0, 0.18), (LB, 0.18)]
    zs = [0.0015, 0.004, 0.009] if lod == 0 else [0.006, 0.02] if lod == 1 else [0.03]
    while zs[-1] < LB:
        z = zs[-1]
        step = spec[-1][1]
        for i in range(len(spec) - 1):
            if spec[i][0] <= z < spec[i + 1][0]:
                a = (z - spec[i][0]) / (spec[i + 1][0] - spec[i][0])
                step = spec[i][1] + (spec[i + 1][1] - spec[i][1]) * a
                break
        zs.append(z + step)
    zs[-1] = LB
    if lod < 2:      # a ring exactly on the mouth's front and on its hinge line
        for zz in (MOUTH_ZF, MOUTH_ZC):
            i = int(np.argmin([abs(z - zz) for z in zs]))
            zs[i] = zz
    return zs


def gill_dent(z, v):
    """how far the skin is pressed in at a gill slit (m)"""
    if v < GILL_V[0] - 0.05 or v > GILL_V[1] + 0.05:
        return 0.0
    win = sstep(GILL_V[0] - 0.04, GILL_V[0] + 0.05, v) * (1.0 - sstep(GILL_V[1] - 0.05, GILL_V[1] + 0.04, v))
    d = 0.0
    for g in GILL_Z:
        zz = g + GILL_SLANT * (v - 0.45)
        # a slit: the skin behind it dips under the flap before it
        r = z - zz
        d += math.exp(-(r / 0.011) ** 2) * (1.0 + 0.6 * math.tanh(r / 0.006))
    return 0.0065 * d * win


def body(S, lod):
    na = (72, 32, 14)[lod]
    zs = rings(lod)
    nz = len(zs)
    grid = [[0] * na for _ in range(nz)]
    info = {}
    for i, z in enumerate(zs):
        t = z / LB
        for j in range(na):
            th = 2 * math.pi * j / na
            p = body_pt(t, th)
            v = body_v(t, p[1])
            if lod == 0 and 0.75 < z < 1.2:
                dent = gill_dent(z, v)
                if dent > 0:
                    ax = np.array([0.0, yc(t), z])
                    r = p - ax
                    p = p - r / max(np.linalg.norm(r), 1e-6) * dent
            inner = np.array([0.0, yc(t), min(max(z, 0.25), LB - 0.25)])
            grid[i][j] = S.vert(p, z / LT, v, spine_w(z), inner)
            info[grid[i][j]] = (i, j)
    # the snout's tip and the stalk's end
    tip = S.vert((0.0, 0.0, 0.0), 0.0, 0.5, spine_w(0.0), (0.0, 0.0, 0.3))
    end = S.vert((0.0, yc(1.0), LB + 0.02), LB / LT, 0.5, spine_w(LB), (0.0, 0.0, LB - 0.3))
    for j in range(na):
        S.tri(tip, grid[0][j], grid[0][(j + 1) % na])
        S.tri(end, grid[nz - 1][j], grid[nz - 1][(j + 1) % na])

    # THE MOUTH: the quads inside the U (up to the hinge line) are the lower jaw
    def inside(i, j):
        if lod == 2:
            return False
        p = S.p[grid[i][j]]
        th = 2 * math.pi * j / na
        return math.sin(th) < -1e-6 and MOUTH_ZF - 1e-6 <= p[2] <= MOUTH_ZC + 1e-6 and abs(p[0]) < mouth_x(p[2]) + 1e-6 and (p[2] > MOUTH_ZF + 1e-6 or abs(p[0]) < 1e-6)
    ins = [[inside(i, j) for j in range(na)] for i in range(nz)]
    jawq = set()
    for i in range(nz - 1):
        for j in range(na):
            j1 = (j + 1) % na
            if ins[i][j] and ins[i][j1] and ins[i + 1][j] and ins[i + 1][j1]:
                jawq.add((i, j))
    jawv, otherv = set(), set()
    for i in range(nz - 1):
        for j in range(na):
            vs = (grid[i][j], grid[i][(j + 1) % na], grid[i + 1][(j + 1) % na], grid[i + 1][j])
            (jawv if (i, j) in jawq else otherv).update(vs)
    iback = max([i + 1 for (i, j) in jawq], default=0)
    rim = [v for v in jawv if v in otherv and info[v][0] < iback]
    # the rim's vertices onto the U itself
    for v in rim:
        z, x, _ = u_nearest(S.p[v][2], S.p[v][0])
        S.p[v] = np.array([x, belly_y(z, x), z])
        S.uv[v] = (z / LT, body_v(z / LB, S.p[v][1]))
    # the lower lip: a copy of each rim vertex for the jaw's side
    low = {}
    for v in rim:
        low[v] = S.vert(S.p[v], S.uv[v][0], S.uv[v][1], S.w[v], S.inner[v])
    for v in jawv:
        k = low.get(v, v)
        S.w[k] = mix_w(spine_w(S.p[k][2]), B_JAW, jaw_w(S.p[k][2]))
    for i in range(nz - 1):
        for j in range(na):
            vs = [grid[i][j], grid[i][(j + 1) % na], grid[i + 1][(j + 1) % na], grid[i + 1][j]]
            if (i, j) in jawq:
                vs = [low.get(v, v) for v in vs]
            S.quad(*vs)
    if not jawq:
        return
    zback = zs[iback]

    def depth(p, D, rho):
        _, _, d = u_nearest(p[2], p[0])
        t = p[2] / LB
        room = 0.62 * (F_TOP(t) + F_BOT(t))
        return min(D * (1.0 - math.exp(-d / rho)) * sstep(0.0, 0.12, zback - p[2]) ** 0.7, room), d

    # the palate (the head's side of the mouth) and the floor (the jaw's): the jaw's patch again, pushed in
    for (D, rho, up, is_floor) in ((0.17, 0.035, 1.0, False), (0.05, 0.012, -1.0, True)):
        cp = {}
        for v in jawv:
            p = S.p[v].copy()
            dep, d = depth(p, D, rho)
            p[1] += dep
            if is_floor:
                w = mix_w(spine_w(p[2]), B_JAW, jaw_w(p[2]))
            else:
                w = mix_w(spine_w(p[2]), B_UJAW, sstep(0.0, 0.012, d) * (1.0 - sstep(0.03, 0.09, d)))
            gum = math.exp(-d / 0.05)
            cp[v] = S.vert(p, p[2] / LT, 6.0 + gum, w, p + np.array([0.0, up, 0.0]))
        for (i, j) in jawq:
            S.quad(cp[grid[i][j]], cp[grid[i][(j + 1) % na]], cp[grid[i + 1][(j + 1) % na]], cp[grid[i + 1][j]])

    # THE TEETH: two rows above and two below, along the U
    U = u_curve()
    seg = np.sqrt(np.sum(np.diff(U, axis=0) ** 2, axis=1))
    arc = np.concatenate([[0.0], np.cumsum(seg)])
    total = arc[-1]
    rows = [(False, 0.020, 0.030, 0.050, 0.034, 0.0),       # upper: inset, width, height, pitch, offset along
            (False, 0.040, 0.024, 0.036, 0.034, 0.5),
            (True,  0.016, 0.022, 0.036, 0.030, 0.5),
            (True,  0.034, 0.018, 0.026, 0.030, 0.0)]
    if lod == 1:
        rows = [(False, 0.020, 0.034, 0.050, 0.050, 0.0), (True, 0.016, 0.026, 0.036, 0.046, 0.5)]
    for (lower, inset, wd, ht, pitch, off) in rows:
        n = int(total * 0.88 / pitch)
        for side in (1.0, -1.0):
            for k in range(n):
                a = (k + off + (0.5 if side < 0 else 0.0)) * pitch      # (the two sides meet at the front without a pair on one spot)
                if a > total * 0.88:
                    continue
                i = min(int(np.searchsorted(arc, a)), len(U) - 2)
                z, x = U[i]
                tz, tx = U[i + 1] - U[i - 1] if i > 0 else U[1] - U[0]
                tl = math.hypot(tz, tx); tz /= tl; tx /= tl
                nz_, nx_ = -tx, tz                       # a normal in plan; toward the inside of the U:
                if nz_ * (MOUTH_ZC - z) + nx_ * (0.0 - x) < 0:
                    nz_, nx_ = -nz_, -nx_
                bz, bx = z + nz_ * inset, (x + nx_ * inset) * side
                base = np.array([bx, belly_y(bz, bx), bz])
                dep, _ = depth(base, 0.05 if lower else 0.17, 0.012 if lower else 0.035)
                base[1] += dep
                tang = np.array([tx * side, 0.0, tz]); inw = np.array([nx_ * side, 0.0, nz_])
                axis = np.array([0.0, 1.0 if lower else -1.0, 0.0]) + inw * 0.18
                axis /= np.linalg.norm(axis)
                size = 1.0 - 0.35 * (a / total) ** 2     # smaller toward the corners
                w = mix_w(spine_w(bz), B_JAW, jaw_w(bz)) if lower else [(B_UJAW, 1.0)]
                apex = base + axis * ht * size
                c = base + axis * ht * size * 0.3
                q = [base + tang * wd * 0.5 * size, base + inw * 0.005, base - tang * wd * 0.5 * size, base - inw * 0.005]
                for e in range(4):
                    ids = [S.vert(pp, bz / LT, 8.5, w, c) for pp in (q[e], q[(e + 1) % 4], apex)]
                    S.tri(*ids)
                    S.flat.append(ids)


# ---------------------------------------------------------------- fins
def naca(c):                     # half thickness of a symmetric aerofoil, 0.5 at its thickest
    c = min(max(c, 0.0), 1.0)
    return (0.2969 * math.sqrt(c) - 0.1260 * c - 0.3516 * c * c + 0.2843 * c ** 3 - 0.1036 * c ** 4) * 5.0


def fin(S, lod, root, span, chord, length, le, ch, thick, dark, bone=None, flare=1.3, n_span=(26, 11, 5), n_sec=(28, 12, 8), h0=-0.16):
    """a fin: aerofoil sections along `span` from `root` (the leading edge's foot). le(h), ch(h): the leading edge's
    offset along the chord and the chord at h 0..1; thick: thickness over chord; dark(h, upper): the material's v."""
    span = np.array(span, dtype=float); span /= np.linalg.norm(span)
    chord = np.array(chord, dtype=float); chord -= span * np.dot(chord, span); chord /= np.linalg.norm(chord)
    nrm = np.cross(span, chord)
    ns, m = n_span[lod], n_sec[lod]
    ringv = []
    for i in range(ns):
        a = i / (ns - 1.0)
        h = h0 + (1.0 - h0) * (a ** 1.0)
        hh = max(h, 0.0)
        hq = min(hh, 0.985)
        fl = math.exp(-hh / 0.075)
        c = ch(hq) * (1.0 + 0.22 * fl)
        l0 = le(hq) - 0.10 * ch(hq) * fl
        th = thick * c * (1.0 + flare * fl) * (0.55 + 0.45 * (1.0 - hq))
        centre = np.array(root) + span * length * h + chord * (l0 + 0.5 * c)
        row = []
        for j in range(m):
            ang = 2 * math.pi * j / m
            cx = 0.5 * (1.0 - math.cos(ang))
            sd = 1.0 if ang < math.pi else -1.0
            p = np.array(root) + span * length * h + chord * (l0 + c * cx) + nrm * sd * th * naca(cx)
            upper = (nrm * sd)[1] > 0 if abs(nrm[1]) > 0.3 else True
            w = [(bone, 1.0)] if bone is not None else spine_w(p[2])
            row.append(S.vert(p, p[2] / LT, 2.0 + min(max(dark(hq, upper, cx), 0.0), 1.0), w, centre))
        ringv.append((row, centre))
    for i in range(ns - 1):
        for j in range(m):
            S.quad(ringv[i][0][j], ringv[i][0][(j + 1) % m], ringv[i + 1][0][(j + 1) % m], ringv[i + 1][0][j])
    row, centre = ringv[-1]
    tipp = centre + span * length * 0.012
    w = [(bone, 1.0)] if bone is not None else spine_w(tipp[2])
    tip = S.vert(tipp, tipp[2] / LT, 2.0 + min(max(dark(1.0, True, 0.5), 0.0), 1.0), w, centre - span * 0.05)
    for j in range(m):
        S.tri(tip, row[j], row[(j + 1) % m])


def fins(S, lod):
    grey = lambda h, up, cx: 0.92
    # first dorsal: a tall triangle, its tip rounded and leaning back, a free rear tip
    z0 = 0.40 * LB
    fin(S, lod, (0.0, yc(0.42) + F_TOP(0.42) - 0.03, z0), (0, 1, 0), (0, 0, 1), 0.56,
        lambda h: 0.40 * h ** 1.25, lambda h: 0.56 * (1.0 - h) ** 0.85 + 0.035 + 0.05 * math.exp(-h / 0.1), 0.08, grey, flare=0.8)
    # second dorsal and anal fin: small
    fin(S, lod, (0.0, yc(0.80) + F_TOP(0.81) - 0.015, 0.795 * LB), (0, 1, 0.25), (0, 0, 1), 0.10,
        lambda h: 0.07 * h, lambda h: 0.12 * (1.0 - h) ** 0.7 + 0.012, 0.13, grey, n_span=(10, 5, 3), n_sec=(14, 8, 6))
    fin(S, lod, (0.0, yc(0.82) - F_BOT(0.83) + 0.015, 0.815 * LB), (0, -1, 0.25), (0, 0, 1), 0.10,
        lambda h: 0.07 * h, lambda h: 0.12 * (1.0 - h) ** 0.7 + 0.012, 0.13, lambda h, up, cx: 0.10, n_span=(10, 5, 3), n_sec=(14, 8, 6))
    for s in (1.0, -1.0):
        # pectoral: a long sickle from the lower flank, out, a little down and swept back; grey above, white below with a dark tip
        tp = 0.292
        pr = body_pt(tp, -0.72)
        root = np.array([s * (abs(pr[0]) - 0.07), pr[1] + 0.03, tp * LB])
        dn, sw = math.radians(22.0), math.radians(33.0)
        span = (s * math.cos(dn) * math.cos(sw), -math.sin(dn), math.cos(dn) * math.sin(sw))
        fin(S, lod, root, span, (0, 0.10, 1), 1.0,
            lambda h: 0.13 * h * h, lambda h: 0.43 * (1.0 - h) ** 0.72 + 0.03, 0.105,
            lambda h, up, cx: 0.92 if up else 0.10 + 0.8 * sstep(0.72, 0.93, h),
            bone=B_PECL if s < 0 else B_PECR, flare=1.0)
        # pelvic: small, under the body, angled out
        tq = 0.655
        pq = body_pt(tq, -1.05)
        rootq = np.array([s * (abs(pq[0]) - 0.03), pq[1] + 0.03, tq * LB])
        fin(S, lod, rootq, (s * 0.55, -0.75, 0.35), (0, 0, 1), 0.21,
            lambda h: 0.08 * h, lambda h: 0.24 * (1.0 - h) ** 0.7 + 0.02, 0.12, lambda h, up, cx: 0.10,
            n_span=(12, 6, 3), n_sec=(16, 8, 6))
    # THE TAIL: a crescent, the upper lobe the larger
    for (ang, length, c0) in ((64.0, 1.12, 0.36), (-58.0, 0.84, 0.31)):
        a = math.radians(ang)
        span = np.array([0.0, math.sin(a), math.cos(a)])
        chord = np.array([0.0, -math.cos(a), math.sin(a)]) if ang > 0 else np.array([0.0, math.cos(a), -math.sin(a)])
        root = np.array([0.0, yc(1.0), LB - 0.02]) - chord * 0.12 - span * 0.03
        fin(S, lod, root, span, chord, length,
            lambda h: 0.17 * h * h, lambda h, c0=c0: c0 * (1.0 - h) ** 0.70 + 0.028, 0.10,
            (lambda h, up, cx: 0.92) if ang > 0 else (lambda h, up, cx: 0.75), flare=0.5, h0=0.0)


def eyes(S, lod):
    if lod == 2:
        return
    nu, nv = ((14, 9), (8, 5))[lod]
    for s in (1.0, -1.0):
        c0 = body_pt(0.088, 0.22)
        ax = np.array([0.0, yc(0.088), 0.088 * LB])
        out = c0 - ax; out /= np.linalg.norm(out)
        r = 0.027
        c = c0 - out * r * 0.55
        c[0] *= s
        ids = {}
        for i in range(nv + 1):
            la = -math.pi / 2 + math.pi * i / nv
            for j in range(nu):
                lo = 2 * math.pi * j / nu
                p = c + r * np.array([math.cos(la) * math.cos(lo), math.sin(la), math.cos(la) * math.sin(lo)])
                ids[(i, j)] = S.vert(p, p[2] / LT, 4.5, [(0, 1.0)], c)
        for i in range(nv):
            for j in range(nu):
                S.quad(ids[(i, j)], ids[(i, (j + 1) % nu)], ids[(i + 1, (j + 1) % nu)], ids[(i + 1, j)])


# ---------------------------------------------------------------- out
def bones():
    out = []
    for k in range(NS):
        t0 = SPINE_T[k]; t1 = SPINE_T[k + 1] if k + 1 < NS else SPINE_END
        out.append(('spine%02d' % k, k - 1, (0.0, yc(min(t0, 1.0)), t0 * LB), (0.0, yc(min(t1, 1.0)), t1 * LB)))
    hy = belly_y(MOUTH_ZC, MOUTH_XC)
    out.append(('jaw', 0, (0.0, hy, MOUTH_ZC), (0.0, belly_y(MOUTH_ZF, 0.0), MOUTH_ZF)))
    out.append(('ujaw', 0, (0.0, hy + 0.08, MOUTH_ZC), (0.0, hy + 0.08, MOUTH_ZF)))
    for s, nm in ((-1.0, 'pecL'), (1.0, 'pecR')):
        pr = body_pt(0.292, -0.72)
        root = (s * (abs(pr[0]) - 0.07), pr[1] + 0.03, 0.292 * LB + 0.16)
        dn, sw = math.radians(22.0), math.radians(33.0)
        sp = (s * math.cos(dn) * math.cos(sw), -math.sin(dn), math.cos(dn) * math.sin(sw))
        out.append((nm, 2, root, tuple(root[i] + sp[i] * 0.92 for i in range(3))))
    return out


def normals(S):
    P = np.array(S.p); T = np.array(S.tris, dtype=np.int64)
    fn = np.cross(P[T[:, 1]] - P[T[:, 0]], P[T[:, 2]] - P[T[:, 0]])      # (area-weighted)
    N = np.zeros_like(P)
    for k in range(3):
        np.add.at(N, T[:, k], fn)
    # the grids' own seams: vertices on one spot of one surface share a normal only if they are one vertex - they are
    ln = np.linalg.norm(N, axis=1)
    N[ln < 1e-12] = (0.0, 1.0, 0.0)
    ln[ln < 1e-12] = 1.0
    return N / ln[:, None]


def write(S, path):
    N = normals(S)
    bl = bones()
    used = sorted(set(i for t in S.tris for i in t))
    remap = {v: k for k, v in enumerate(used)}
    with open(path, 'wb') as f:
        f.write(b'QSK1')
        f.write(struct.pack('<III', len(bl), len(used), len(S.tris) * 3))
        for (name, parent, head, tail) in bl:
            f.write(name.encode().ljust(32, b'\0'))
            f.write(struct.pack('<i', parent))
            f.write(struct.pack('<3f', head[0], head[1], head[2] - ZA))
            f.write(struct.pack('<3f', tail[0], tail[1], tail[2] - ZA))
        for v in used:
            p, n, uv = S.p[v], N[v], S.uv[v]
            ws = sorted(S.w[v], key=lambda bw: -bw[1])[:4]
            tot = sum(w for _, w in ws)
            q = [int(round(255.0 * w / tot)) for _, w in ws]
            q[0] += 255 - sum(q)
            b = [bw[0] for bw in ws] + [0] * (4 - len(ws))
            q = q + [0] * (4 - len(q))
            f.write(struct.pack('<3f3f2f4B4B', p[0], p[1], p[2] - ZA, n[0], n[1], n[2], uv[0], uv[1], *b, *q))
        for (a, b, c) in S.tris:
            f.write(struct.pack('<3I', remap[a], remap[b], remap[c]))
    print('[shark] %s: %d vertices, %d triangles, %d bones' % (os.path.basename(path), len(used), len(S.tris), len(bl)))
    return N


def to_blender(S, N, name, x_off):
    me = bpy.data.meshes.new(name)
    # Blender: z up. (x, y, z) of the game -> (x, -z, y)
    me.from_pydata([(p[0] + x_off, -(p[2] - ZA), p[1]) for p in S.p], [], [t for t in S.tris])
    me.validate(); me.update()
    for poly in me.polygons:
        poly.use_smooth = True
    try:
        uvl = me.uv_layers.new(name='skin')
        for loop in me.loops:
            uvl.data[loop.index].uv = S.uv[loop.vertex_index]
    except Exception as e:
        print('[shark] uv layer:', e)
    ob = bpy.data.objects.new(name, me)
    bpy.context.scene.collection.objects.link(ob)
    return ob


def main():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    for lod in range(3):
        S = Soup()
        body(S, lod); fins(S, lod); eyes(S, lod)
        N = write(S, os.path.join(OUT, 'shark_lod%d.qsk' % lod))
        to_blender(S, N, 'shark_lod%d' % lod, 2.5 * lod)
    try:
        bpy.ops.wm.save_as_mainfile(filepath=os.path.join(OUT, 'shark.blend'))
    except Exception as e:
        print('[shark] blend not saved:', e)


main()
