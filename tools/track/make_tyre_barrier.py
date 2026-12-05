# THE TYRE BARRIER (2026-12-05): run in Blender -  blender -b --python tools/track/make_tyre_barrier.py
# Writes assets/track/tyres.mesh: one used car tyre (205/55 R16, 0.63 m across, 9.5 kg) lying flat, in six
# looks, and the straps that hold a stack of 2, 3 or 4 of them. The game stacks them along the race track's
# tight bends (vk_engine/places/race_track.cpp hands the wall over, places/tyre_walls.cpp builds the stacks, draws
# them and lets them loose; the rules: engine/tyre_wall.h; docs/ARCHITECTURE.md "The tyre walls").
#
# A group is "<piece>|<material>". Pieces:
#   tyre_<c><d>   c: k unpainted, r red, w white; d: 0 an upper tyre, 1 the bottom one of a stack (dirtier)
#   strap<n>      two ratchet straps round a stack of n tyres, with their buckles
# Materials: t_rubber, t_rubber_w (worn, scuffed rubber), t_paint_r / t_paint_w (the barrier paint),
# t_grime_r / t_grime_w (paint under a film of dust), t_mud, t_strap; q_galv (the buckles: the yards' steel).
#
# The tyre's frame: its axis is Z (it lies flat), its origin the middle of its lowest face - the sidewalls'
# bulge touches Z = 0 and Z = 2 HH. Game coordinates: x = X, y = Z, z = -Y (as every model here).
#
# How it is made: a cross-section (the profile, r and z) turned round the axis in NA steps, with hard edges
# where the profile turns sharply (the grooves' walls, the bead) and smooth ones elsewhere: the carcass'
# bulge, the shoulder's round, the rim protector rib. The shoulder's tread blocks: every other step round the
# shoulder is pressed in 5 mm (the lateral grooves between the blocks). On the upper sidewall the maker's
# name in raised letters (1.2 mm). The paint, the wear and the dirt are chosen per face by smooth noise over
# the tyre: paint on the tread and the outer sidewall, rubbed off in patches on the ribs' tops; dust on the
# paint of the lower half, mud low down - more of both on the bottom tyre of a stack.
import math, os, random

OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), 'assets', 'track')
os.makedirs(OUT, exist_ok=True)
TAU = 2.0 * math.pi

# ---- the tyre's numbers (KEEP IN STEP with engine/tyre_wall.h kR, kHalfW, kBead)
R = 0.315          # outer radius (m)
HH = 0.1025        # half its width at the sidewalls' bulge
RB = 0.203         # the bead (the rim's seat): the hole is 0.406 across
NA = 36            # steps round
GD = 0.008         # groove depth (a used tyre)

G = {}             # group name -> list of (p, n) triangles' corners (game coordinates written at the end)


def emit(group, tris):
    G.setdefault(group, []).extend(tris)


def v3(x, y, z): return (x, y, z)


def sub(a, b): return (a[0] - b[0], a[1] - b[1], a[2] - b[2])


def cross(a, b): return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def dot(a, b): return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


def norm(a):
    l = math.sqrt(dot(a, a))
    return (a[0] / l, a[1] / l, a[2] / l) if l > 1e-12 else (0.0, 0.0, 1.0)


def tri(group, a, b, c, na=None, nb=None, nc=None):
    fn = cross(sub(b, a), sub(c, a))
    if dot(fn, fn) < 1e-16: return
    fn = norm(fn)
    na, nb, nc = na or fn, nb or fn, nc or fn
    emit(group, [(a, na), (b, nb), (c, nc)])


def quad(group, a, b, c, d, na=None, nb=None, nc=None, nd=None):
    tri(group, a, b, c, na, nb, nc); tri(group, a, c, d, na, nc, nd)


def quad_out(group, a, b, c, d, centre):
    """A flat quad facing away from `centre` (the middle of the little solid it is a face of)."""
    fn = norm(cross(sub(c, a), sub(d, b)))
    mid = ((a[0] + c[0]) * 0.5, (a[1] + c[1]) * 0.5, (a[2] + c[2]) * 0.5)
    if dot(fn, sub(mid, centre)) < 0: fn = (-fn[0], -fn[1], -fn[2])
    quad(group, a, b, c, d, fn, fn, fn, fn)


# ---- smooth noise over the tyre (value noise on a periodic angle and on z), seeded per look
class Noise:
    def __init__(self, seed, na, nz):
        rnd = random.Random(seed)
        self.na, self.nz = na, nz
        self.v = [[rnd.random() for _ in range(nz + 1)] for _ in range(na)]

    def at(self, th, z):                       # th in radians, z in -1..1
        a = (th / TAU) % 1.0 * self.na
        i0 = int(a) % self.na; i1 = (i0 + 1) % self.na; fa = a - int(a)
        b = (max(-1.0, min(1.0, z)) * 0.5 + 0.5) * self.nz
        j0 = min(int(b), self.nz - 1); j1 = j0 + 1; fb = b - j0
        sa = fa * fa * (3 - 2 * fa); sb = fb * fb * (3 - 2 * fb)
        top = self.v[i0][j0] * (1 - sa) + self.v[i1][j0] * sa
        bot = self.v[i0][j1] * (1 - sa) + self.v[i1][j1] * sa
        return top * (1 - sb) + bot * sb


# ---- THE PROFILE: (r, z, region) from the upper bead over the tread to the lower bead, then the inner liner
#   region: 'bead', 'side', 'rib' (rim protector), 'shoulder', 'tread', 'groove', 'inner'
def profile():
    up = [   # (r, z-above-centre, region, hard): the upper half, from the bead outward
        (RB + 0.000, 0.070, 'bead', True),
        (RB + 0.006, 0.085, 'bead', False),
        (0.220, 0.093, 'rib', False),          # the rim protector rib
        (0.229, 0.097, 'rib', False),
        (0.238, 0.0985, 'side', False),        # (the lettering lies here, 0.238 .. 0.284)
        (0.262, 0.1025, 'side', False),        # the bulge
        (0.284, 0.1010, 'side', False),
        (0.300, 0.0955, 'shoulder', False),
        (0.311, 0.0860, 'shoulder', False),
        (R, 0.0720, 'tread', True),            # the shoulder block's top edge
        (R, 0.0400, 'tread', True),            # the outer groove
        (R - GD, 0.0400, 'groove', True),
        (R - GD, 0.0290, 'groove', True),
        (R, 0.0290, 'tread', True),
    ]
    out = []
    for r, z, reg, hard in up: out.append((r, z, reg, hard))
    # (the middle rib: from the upper inner groove's edge to the lower's, one face)
    for r, z, reg, hard in reversed(up): out.append((r, -z, reg, hard))
    return out


def inner():
    # The inner liner, seen only through the hole: from the lower bead's heel up inside to the upper one's.
    return [(0.250, -0.088), (0.297, -0.055), (0.297, 0.055), (0.250, 0.088)]


# ---- the raised letters: a 5 x 7 font of the few letters used
FONT = {
    'V': ["X...X", "X...X", "X...X", "X...X", ".X.X.", ".X.X.", "..X.."],
    'I': ["XXX", ".X.", ".X.", ".X.", ".X.", ".X.", "XXX"],
    'B': ["XXXX.", "X...X", "X...X", "XXXX.", "X...X", "X...X", "XXXX."],
    'E': ["XXXXX", "X....", "X....", "XXXX.", "X....", "X....", "XXXXX"],
    'R': ["XXXX.", "X...X", "X...X", "XXXX.", "X.X..", "X..X.", "X...X"],
    'A': [".XXX.", "X...X", "X...X", "XXXXX", "X...X", "X...X", "X...X"],
    'C': [".XXXX", "X....", "X....", "X....", "X....", "X....", ".XXXX"],
    'G': [".XXXX", "X....", "X....", "X.XXX", "X...X", "X...X", ".XXXX"],
}


def side_z(r):
    """The upper sidewall's height at radius r (the profile between the rib and the shoulder)."""
    pts = [(p[0], p[1]) for p in profile()[:9]]
    for (r0, z0), (r1, z1) in zip(pts, pts[1:]):
        if r0 <= r <= r1: return z0 + (z1 - z0) * (r - r0) / (r1 - r0)
    return pts[-1][1]


def letters(group, text, th0, r_lo, r_hi, cz):
    """Raised letters on the upper sidewall, read from outside the tyre looking at its top, starting at
    angle th0 and running clockwise as seen from above; the letter's foot toward the bead."""
    H = 1.2e-3
    rows = 7
    dr = (r_hi - r_lo) / rows
    cell_th = dr / ((r_lo + r_hi) * 0.5) * 1.05          # a square pixel at the middle radius
    th = th0
    for ch in text:
        g = FONT.get(ch)
        if g is None: th -= 3 * cell_th; continue
        w = len(g[0])
        for row in range(rows):
            line = g[row]
            r1 = r_hi - row * dr; r0 = r1 - dr            # (row 0 = the letter's top, at the outer radius)
            c = 0
            while c < w:
                if line[c] != 'X': c += 1; continue
                c1 = c
                while c1 + 1 < w and line[c1 + 1] == 'X': c1 += 1
                ta = th - c * cell_th; tb = th - (c1 + 1) * cell_th      # (clockwise from above: the angle falls)
                box_polar(group, r0, r1, tb, ta, cz, H)
                c = c1 + 1
        th -= (w + 1) * cell_th


def polar(r, th, z): return (r * math.cos(th), r * math.sin(th), z)


def box_polar(group, r0, r1, t0, t1, cz, H):
    zb0, zb1 = cz + side_z(r0) - 0.0006, cz + side_z(r1) - 0.0006
    zt0, zt1 = cz + side_z(r0) + H, cz + side_z(r1) + H
    a, b, c, d = polar(r0, t0, zt0), polar(r1, t0, zt1), polar(r1, t1, zt1), polar(r0, t1, zt0)
    a0, b0, c0, d0 = polar(r0, t0, zb0), polar(r1, t0, zb1), polar(r1, t1, zb1), polar(r0, t1, zb0)
    rm, tm = 0.5 * (r0 + r1), 0.5 * (t0 + t1)
    ctr = polar(rm, tm, 0.25 * (zb0 + zb1 + zt0 + zt1))
    quad_out(group, a, b, c, d, (ctr[0], ctr[1], ctr[2] - 0.01))       # the top
    quad_out(group, a0, d0, d, a, polar(rm + 0.01, tm, ctr[2]))       # the inner side (r0)
    quad_out(group, b0, b, c, c0, polar(rm - 0.01, tm, ctr[2]))       # the outer side (r1)
    # (the run's two ends are 1.2 mm high and 4 - 30 mm apart: left out)


# ---- ONE TYRE
LOOK = {   # colour -> paint / grime material, wear and dirt amounts
    'k': (None, None),
    'r': ('t_paint_r', 't_grime_r'),
    'w': ('t_paint_w', 't_grime_w'),
}


def tyre(name, colour, dirty, seed):
    paint, grime = LOOK[colour]
    n_wear = Noise(seed * 7 + 1, 9, 3)
    n_dust = Noise(seed * 7 + 2, 7, 4)
    n_mud = Noise(seed * 7 + 3, 11, 4)
    prof = profile()
    nP = len(prof)
    cz = HH
    dust_lim = 0.55 if dirty else 0.72         # (a face with noise over this is dusty)
    mud_lim = 0.62 if dirty else 0.82
    # the profile's 2D normals per segment (outward), and per vertex (smooth unless hard)
    seg_n = []
    for k in range(nP - 1):
        r0, z0 = prof[k][0], prof[k][1]; r1, z1 = prof[k + 1][0], prof[k + 1][1]
        dr, dz = r1 - r0, z1 - z0
        l = math.hypot(dr, dz) or 1.0
        seg_n.append((-dz / l, dr / l))           # (outward: the profile runs from the upper bead out, down over the tread, back in to the lower bead)
    def vn(k, side):                              # normal of vertex k for the segment on `side` (0: before, 1: after)
        if prof[k][3] or k == 0 or k == nP - 1:
            s = seg_n[k - 1] if side == 0 else seg_n[min(k, nP - 2)]
            if k == 0: s = seg_n[0]
            if k == nP - 1: s = seg_n[-1]
            return s
        a, b = seg_n[k - 1], seg_n[k]
        n = (a[0] + b[0], a[1] + b[1]); l = math.hypot(*n) or 1.0
        return (n[0] / l, n[1] / l)
    def ring_r(k, j):
        r = prof[k][0]
        # the shoulder blocks: every other step round the shoulder is a lateral groove, 5 mm in
        if j % 2 == 1 and prof[k][2] == 'shoulder': r -= 0.005
        if j % 2 == 1 and prof[k][2] == 'tread' and abs(prof[k][1]) > 0.07: r -= 0.005
        return r
    def P(k, j):
        th = TAU * j / NA
        return polar(ring_r(k, j), th, cz + prof[k][1])
    def N(k, j, side):
        th = TAU * j / NA
        nr, nz = vn(k, side)
        return (nr * math.cos(th), nr * math.sin(th), nz)
    for j in range(NA):
        j1 = (j + 1) % NA
        thm = TAU * (j + 0.5) / NA
        for k in range(nP - 1):
            reg0, reg1 = prof[k][2], prof[k + 1][2]
            zm = 0.5 * (prof[k][1] + prof[k + 1][1]) / HH            # -1 (bottom) .. 1 (top)
            rm = 0.5 * (prof[k][0] + prof[k + 1][0])
            # what this face is
            outer = rm > 0.282                                         # tread, shoulder, outer sidewall
            on_top = reg0 == 'tread' and reg1 == 'tread' and prof[k][0] >= R - 1e-6 and prof[k + 1][0] >= R - 1e-6
            mat = 't_rubber'
            if paint and outer:
                mat = paint
                if on_top and n_wear.at(thm * 2.0, zm) > (0.76 if j % 2 == 0 else 0.82): mat = 't_rubber_w'       # (rubbed off where it struck: a few small patches)
                elif on_top and n_wear.at(thm * 2.0, zm) > 0.60: mat = grime                     # (scuffed: the paint dulled)
                elif zm < 0.15 and n_dust.at(thm, zm) > dust_lim - (0.25 * (0.15 - zm)): mat = grime
                if zm < -0.35 and n_mud.at(thm, zm) > mud_lim: mat = 't_mud'
            else:
                if on_top and n_wear.at(thm * 2.0, zm) > 0.55: mat = 't_rubber_w'
                elif (reg0 == 'shoulder' or reg1 == 'shoulder') and n_wear.at(thm * 3.0, zm) > 0.66: mat = 't_rubber_w'
                if zm < -0.35 and (outer or reg0 == 'side') and n_mud.at(thm, zm) > mud_lim - 0.05: mat = 't_mud'
                elif zm < -0.2 and outer and n_dust.at(thm, zm) > dust_lim + 0.05: mat = 't_rubber_w'
            a, b, c, d = P(k, j), P(k, j1), P(k + 1, j1), P(k + 1, j)
            # (the profile runs downward over the outside: a, d at k; the face's front is outward)
            quad(name + '|' + mat, a, d, c, b, N(k, j, 1), N(k + 1, j, 0), N(k + 1, j1, 0), N(k, j1, 1))
    # the bead's face down into the hole: from the upper bead to the inner liner's upper heel, and the lower
    inn = inner()
    for j in range(NA):
        j1 = (j + 1) % NA
        th0, th1 = TAU * j / NA, TAU * j1 / NA
        pts = [(prof[-1][0], prof[-1][1])] + inn + [(prof[0][0], prof[0][1])]
        for k in range(len(pts) - 1):
            (r0, z0), (r1, z1) = pts[k], pts[k + 1]
            a, b = polar(r0, th0, cz + z0), polar(r0, th1, cz + z0)
            c, d = polar(r1, th1, cz + z1), polar(r1, th0, cz + z1)
            # (the liner faces the tyre's inside: toward the axis at the crown, toward the middle plane on the
            #  walls - the same rule as the outside's: the loop outside + liner runs one way round)
            l = math.hypot(r1 - r0, z1 - z0) or 1.0
            nr, nz = -(z1 - z0) / l, (r1 - r0) / l
            n0 = (nr * math.cos(th0), nr * math.sin(th0), nz); n1 = (nr * math.cos(th1), nr * math.sin(th1), nz)
            quad(name + '|t_rubber', a, b, c, d, n0, n1, n1, n0)
    # the maker's name, twice, on the upper sidewall
    for th0 in (0.9, 0.9 + math.pi):
        letters(name + "|t_rubber", "VIBE", th0, 0.244, 0.278, cz)


# ---- THE STRAPS round a stack of n (two, across from each other, each with a buckle on its outside)
def strap(n):
    name = 'strap%d' % n
    top = 2 * HH * n + 0.0015
    W, T = 0.025, 0.0025                          # half width, thickness
    for th in (0.5 * math.pi, 1.5 * math.pi):
        c, s = math.cos(th), math.sin(th)
        t = (-s, c, 0.0)                          # across the strap
        # its path (r, z): up the outside, over the top to the hole, down through it, under the bottom, out
        path = [(R + 0.003, 0.012), (R + 0.003, top - 0.012), (R - 0.012, top - 0.0015), (0.285, top + 0.0005),
                (RB + 0.01, top - 0.006), (RB - 0.004, top - 0.03), (RB - 0.004, 0.03), (RB + 0.01, 0.006),
                (0.285, -0.0005), (R - 0.012, 0.0015), (R + 0.003, 0.012)]
        er = (c, s, 0.0)
        # (the path runs round the stack's section counter-clockwise in (r, z): its outward side is (dz, -dr))
        def P3(r, z, a=0.0, b=(0.0, 0.0)): return (er[0] * (r + b[0]) + t[0] * a, er[1] * (r + b[0]) + t[1] * a, z + b[1])
        for k in range(len(path) - 1):
            (r0, z0), (r1, z1) = path[k], path[k + 1]
            l = math.hypot(r1 - r0, z1 - z0) or 1.0
            on = ((z1 - z0) / l, -(r1 - r0) / l)            # outward in (r, z)
            n3 = (er[0] * on[0], er[1] * on[0], on[1])
            off = (on[0] * T, on[1] * T)
            A, B = P3(r0, z0, -W, off), P3(r0, z0, W, off)
            C, D = P3(r1, z1, W, off), P3(r1, z1, -W, off)
            a_, b_, c_, d_ = P3(r0, z0, -W), P3(r0, z0, W), P3(r1, z1, W), P3(r1, z1, -W)
            mid = P3(0.5 * (r0 + r1), 0.5 * (z0 + z1), 0.0, (0.5 * off[0], 0.5 * off[1]))
            quad_out(name + '|t_strap', A, B, C, D, sub(mid, (n3[0] * 0.01, n3[1] * 0.01, n3[2] * 0.01)))     # (outer face)
            quad_out(name + '|t_strap', a_, b_, c_, d_, (mid[0] + n3[0] * 0.01, mid[1] + n3[1] * 0.01, mid[2] + n3[2] * 0.01))      # (inner face)
            quad_out(name + '|t_strap', A, a_, d_, D, mid)
            quad_out(name + '|t_strap', B, C, c_, b_, mid)
        # the ratchet buckle on the outside, half way up
        zc = top * 0.5
        def bp(r, a, z): return (r * c + t[0] * a, r * s + t[1] * a, z)
        x0, x1, y0, y1, z0, z1 = R + 0.006, R + 0.030, -0.035, 0.035, zc - 0.045, zc + 0.045
        corners = [bp(x0, y0, z0), bp(x0, y1, z0), bp(x0, y1, z1), bp(x0, y0, z1), bp(x1, y0, z0), bp(x1, y1, z0), bp(x1, y1, z1), bp(x1, y0, z1)]
        bmid = bp(0.5 * (x0 + x1), 0.0, zc)
        for f in ((4, 5, 6, 7), (0, 1, 5, 4), (3, 7, 6, 2), (0, 4, 7, 3), (1, 2, 6, 5)):
            a, b, cc, d = (corners[i] for i in f)
            quad_out(name + '|q_galv', a, b, cc, d, bmid)


def write(path):
    n = 0
    with open(path, 'w') as f:
        for g, v in G.items():
            f.write('mesh %s %d\n' % (g, len(v) // 3))
            for p, nn in v:
                f.write('%.5f %.5f %.5f %.4f %.4f %.4f 0 0\n' % (p[0], p[2], -p[1], nn[0], nn[2], -nn[1]))
            n += len(v) // 3
    return n


seed = 11
for c in ('k', 'r', 'w'):
    for d in (0, 1):
        tyre('tyre_%s%d' % (c, d), c, d == 1, seed); seed += 1
for n in (2, 3, 4):
    strap(n)
total = write(os.path.join(OUT, 'tyres.mesh'))
per = {}
for g, v in G.items():
    p = g.split('|')[0]; per[p] = per.get(p, 0) + len(v) // 3
print('assets/track/tyres.mesh: %d triangles, %d groups' % (total, len(G)))
for p in sorted(per): print('  %-8s %5d triangles' % (p, per[p]))
