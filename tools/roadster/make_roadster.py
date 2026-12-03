# Builds the roadster - an original late-fifties style open two-seater (long bonnet, short tail,
# flowing wings, wire wheels, no roof) - in Blender and exports it for the game (same pipeline and
# file formats as tools/saloon/make_saloon.py and tools/sportscar/make_sportscar.py):
#   "C:\Program Files\Blender Foundation\Blender 5.3\blender.exe" -b --python tools/roadster/make_roadster.py
# (set ROADSTER_PREVIEW=1 to also render assets/roadster/preview_*.png with back-face culling on;
#  ROADSTER_VIEWS=side,front34 renders only those)
# Output (assets/roadster/):
#   body.mesh      everything except the four road wheels and the steering wheel.
#                  Origin: on the ground under the middle of the wheelbase.
#   wheel.mesh     ONE wire wheel (tyre, rim, spokes, drum, knock-off spinner), centred on the origin,
#                  axle along the engine's X axis. Its OUTER face looks toward +X: draw it as it is
#                  for the right-hand wheels, turned 180 degrees about Y for the left.
#   steering.mesh  the steering wheel alone. Origin: the centre of the rim's plane (its hub).
#                  In the file its rotation axis is the engine's +Z (0, 0, 1) - the side the
#                  driver is on - and it is NOT tilted. To place it: spin it about its own Z,
#                  then rotate about the engine's +X by -STEER_TILT degrees, then translate to
#                  "steering_hub".
#   car.json       the numbers the engine needs (same keys as assets/saloon/car.json).
# File format: "mesh <name> <triangles>", then per vertex: position, normal, uv (uv in metres).
#
# How the body is made: a coarse cage of cross-sections -> Catmull-Clark subdivision -> boolean
# cuts (wheel housings, open cockpit tub, footwells, lamp pockets, grille, panel gaps) ->
# triangles with normals smoothed below a crease angle. Everything else is put together from
# primitives. No badges, logos or lettering anywhere.
#
# The front doors are cut out of body.mesh by the game (the box around seat_driver, see the brief
# in the saloon script); the door gaps here are drawn on exactly that box: front edge at
# hip y + 1.05, rear edge at hip y - 0.50, bottom at 0.30 m, top inner edge at |x| = SEAT_X + 0.30.
#
# Blender space: X = the vehicle's right, Y = forward, Z up.
# Game space:    x = X, y = Z, z = -Y   (so the front points to -z, +x is the right side).
import bmesh
from mathutils.bvhtree import BVHTree
import bpy, math, os, json
from mathutils import Vector, Matrix
from mathutils.geometry import tessellate_polygon

bpy.ops.wm.read_factory_settings(use_empty=True)
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, 'assets', 'roadster')
os.makedirs(OUT, exist_ok=True)
TAU = 2.0 * math.pi

G = {}                      # material -> [(p, n, uv)] three per triangle
XF = [Matrix.Identity(4)]


class xf:
    def __init__(self, m): self.m = m
    def __enter__(self): XF.append(XF[-1] @ self.m)
    def __exit__(self, *a): XF.pop()


def T(x, y, z): return Matrix.Translation(Vector((x, y, z)))
def RX(a): return Matrix.Rotation(a, 4, 'X')
def RY(a): return Matrix.Rotation(a, 4, 'Y')
def RZ(a): return Matrix.Rotation(a, 4, 'Z')
MIR = Matrix.Scale(-1.0, 4, Vector((1, 0, 0)))
IDN = Matrix.Identity(4)
# local (x, y, z) -> world (z, x, y): a profile drawn in (Y, Z), pushed out / revolved along X
PX = Matrix(((0, 0, 1, 0), (1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 0, 1)))
# local (x, y, z) -> world (x, z, y): a profile drawn in (X, Z), pushed out along Y
PY = Matrix(((1, 0, 0, 0), (0, 0, 1, 0), (0, 1, 0, 0), (0, 0, 0, 1)))


def planar_uv(p, n):
    if abs(n.z) > 0.95: t, b = Vector((1, 0, 0)), Vector((0, 1, 0))
    else:
        t = Vector((0, 0, 1)).cross(n).normalized()
        b = n.cross(t).normalized()
    return (p.dot(t), -p.dot(b))


def tri(g, pts, nrms=None, uvs=None):
    """One triangle. The winding always follows the normals (as the engine's loader does), so
    mirrored transforms are safe. `g` may be a function (normal, centre) -> group name."""
    m = XF[-1]; nm = m.to_3x3().inverted().transposed()
    L = [Vector(p) for p in pts]
    lf = (L[1] - L[0]).cross(L[2] - L[0])
    if lf.length < 1e-11: return
    P = [m @ p for p in L]
    fn = (P[1] - P[0]).cross(P[2] - P[0])
    if fn.length < 1e-11: return
    fn.normalize()
    if nrms is None:
        ln = (nm @ lf).normalized(); N = [ln, ln, ln]
    else:
        N = []
        for n in nrms:
            v = nm @ Vector(n)
            N.append(v.normalized() if v.length > 1e-8 else None)
        ref = Vector((0, 0, 0))
        for v in N:
            if v is not None: ref += v
        if fn.dot(ref) < 0.0: fn = -fn
        N = [v if v is not None else fn for v in N]
    if uvs is not None: uvs = list(uvs)
    if (P[1] - P[0]).cross(P[2] - P[0]).dot(N[0] + N[1] + N[2]) < 0.0:
        P = [P[0], P[2], P[1]]; N = [N[0], N[2], N[1]]
        if uvs is not None: uvs = [uvs[0], uvs[2], uvs[1]]
    fn = (P[1] - P[0]).cross(P[2] - P[0]).normalized()
    if callable(g): g = g(fn, (P[0] + P[1] + P[2]) / 3.0)
    if uvs is None: uvs = [planar_uv(p, fn) for p in P]
    G.setdefault(g, []).extend(zip(P, N, uvs))


def quad(g, a, b, c, d, nrms=None, uvs=None):
    tri(g, (a, b, c), None if nrms is None else (nrms[0], nrms[1], nrms[2]), None if uvs is None else (uvs[0], uvs[1], uvs[2]))
    tri(g, (a, c, d), None if nrms is None else (nrms[0], nrms[2], nrms[3]), None if uvs is None else (uvs[0], uvs[2], uvs[3]))


def quad2(g, a, b, c, d):                   # a thin sheet seen from both sides
    quad(g, a, b, c, d); quad(g, d, c, b, a)


def quad_out(g, a, b, c, d, ref, uvs=None):
    """A flat quad facing away from the point `ref`."""
    a, b, c, d = Vector(a), Vector(b), Vector(c), Vector(d)
    n = (b - a).cross(c - a)
    if n.length < 1e-10: n = (c - a).cross(d - a)
    if n.length < 1e-10: return
    if n.dot((a + b + c + d) / 4.0 - Vector(ref)) < 0.0: n = -n
    quad(g, a, b, c, d, [n] * 4, uvs)


def box(g, lo, hi, skip='', inv=False):
    x0, y0, z0 = [min(a, b) for a, b in zip(lo, hi)]; x1, y1, z1 = [max(a, b) for a, b in zip(lo, hi)]
    F = {'-x': ((x0, y0, z0), (x0, y0, z1), (x0, y1, z1), (x0, y1, z0), (-1, 0, 0)),
         '+x': ((x1, y0, z0), (x1, y1, z0), (x1, y1, z1), (x1, y0, z1), (1, 0, 0)),
         '-y': ((x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1), (0, -1, 0)),
         '+y': ((x0, y1, z0), (x0, y1, z1), (x1, y1, z1), (x1, y1, z0), (0, 1, 0)),
         '-z': ((x0, y0, z0), (x0, y1, z0), (x1, y1, z0), (x1, y0, z0), (0, 0, -1)),
         '+z': ((x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1), (0, 0, 1))}
    for k, (a, b, c, d, n) in F.items():
        if k in skip: continue
        if inv: n = (-n[0], -n[1], -n[2])
        quad(g, a, b, c, d, [n] * 4)


def cbox(g, lo, hi, c=0.015):
    """A box with every edge chamfered by c (44 triangles)."""
    lo, hi = [min(a, b) for a, b in zip(lo, hi)], [max(a, b) for a, b in zip(lo, hi)]
    c = min(c, 0.49 * min(hi[i] - lo[i] for i in range(3)))
    def P(s, ax):                           # the corner s's point on the face of axis ax
        return tuple((hi[i] if s[i] > 0 else lo[i]) if i == ax else ((hi[i] - c) if s[i] > 0 else (lo[i] + c)) for i in range(3))
    for ax in range(3):
        o1, o2 = (ax + 1) % 3, (ax + 2) % 3
        for sg in (-1, 1):
            cs = []
            for s1, s2 in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
                s = [0, 0, 0]; s[ax] = sg; s[o1] = s1; s[o2] = s2
                cs.append(P(s, ax))
            n = [0, 0, 0]; n[ax] = sg
            quad(g, cs[0], cs[1], cs[2], cs[3], [n] * 4)
    for ax in range(3):                     # edges running along ax
        o1, o2 = (ax + 1) % 3, (ax + 2) % 3
        for s1 in (-1, 1):
            for s2 in (-1, 1):
                sa = [0, 0, 0]; sa[ax] = -1; sa[o1] = s1; sa[o2] = s2
                sb = list(sa); sb[ax] = 1
                n = [0, 0, 0]; n[o1] = s1; n[o2] = s2
                quad(g, P(sa, o1), P(sb, o1), P(sb, o2), P(sa, o2), [n] * 4)
    for sx in (-1, 1):
        for sy in (-1, 1):
            for sz in (-1, 1):
                s = (sx, sy, sz)
                tri(g, (P(s, 0), P(s, 1), P(s, 2)), [s] * 3)


def obox(g, p0, p1, w, h, up=(0, 0, 1), c=0.0):
    """A beam from p0 to p1 with a w x h section (w across, h along `up`)."""
    p0 = Vector(p0); ax = Vector(p1) - p0
    L = ax.length
    if L < 1e-6: return
    ax /= L
    side = ax.cross(Vector(up))
    if side.length < 1e-4: side = ax.cross(Vector((1, 0, 0)))
    side.normalize()
    upv = side.cross(ax).normalized()
    m = Matrix((side, upv, ax)).transposed().to_4x4()
    m.translation = p0
    with xf(m):
        if c > 0.0: cbox(g, (-w / 2, -h / 2, 0), (w / 2, h / 2, L), c)
        else: box(g, (-w / 2, -h / 2, 0), (w / 2, h / 2, L))


def cyl(g, p0, p1, r, seg=12, caps=True, r1=None):
    p0, p1 = Vector(p0), Vector(p1)
    if r1 is None: r1 = r
    ax = (p1 - p0).normalized()
    u = ax.cross(Vector((0, 0, 1)))
    if u.length < 1e-4: u = ax.cross(Vector((1, 0, 0)))
    u.normalize(); v = ax.cross(u)
    if caps is True: caps = (True, True)
    elif caps is False: caps = (False, False)
    ring = [(u * math.cos(TAU * i / seg) + v * math.sin(TAU * i / seg)) for i in range(seg)]
    for i in range(seg):
        a, b = ring[i], ring[(i + 1) % seg]
        quad(g, p0 + a * r, p0 + b * r, p1 + b * r1, p1 + a * r1, [a, b, b, a])
        if caps[0]: tri(g, (p0, p0 + b * r, p0 + a * r), [-ax] * 3)
        if caps[1]: tri(g, (p1, p1 + a * r1, p1 + b * r1), [ax] * 3)


def ball(g, c, r, seg=12, rings=8, sc=(1.0, 1.0, 1.0)):
    c = Vector(c)
    def D(i, j):
        th = math.pi * j / rings; ph = TAU * i / seg
        return Vector((math.sin(th) * math.cos(ph), math.sin(th) * math.sin(ph), math.cos(th)))
    def P(d): return c + Vector((d.x * r * sc[0], d.y * r * sc[1], d.z * r * sc[2]))
    def Nn(d): return Vector((d.x / sc[0], d.y / sc[1], d.z / sc[2]))
    for j in range(rings):
        for i in range(seg):
            a, b, c2, d = D(i, j), D(i + 1, j), D(i + 1, j + 1), D(i, j + 1)
            quad(g, P(a), P(b), P(c2), P(d), [Nn(a), Nn(b), Nn(c2), Nn(d)])


def fillet(pts, rad, n=5):
    """Round the inner corners of a polyline."""
    P = [Vector(p) for p in pts]; out = [P[0]]
    for i in range(1, len(P) - 1):
        d1 = (P[i - 1] - P[i]); d2 = (P[i + 1] - P[i])
        l1, l2 = d1.length, d2.length; d1 /= l1; d2 /= l2
        ang = d1.angle(d2)
        t = min(rad / max(math.tan(ang * 0.5), 1e-4), 0.49 * l1, 0.49 * l2)
        a, b = P[i] + d1 * t, P[i] + d2 * t
        for k in range(n + 1):
            s = k / n
            out.append(a * (1 - s) * (1 - s) + P[i] * 2 * s * (1 - s) + b * s * s)
    out.append(P[-1])
    return out


def pipe(g, pts, r, seg=8, caps=True, closed=False):
    """A round tube along a polyline."""
    P = [Vector(p) for p in pts]; n = len(P)
    tang = []
    for i in range(n):
        if closed: a, b = P[(i - 1) % n], P[(i + 1) % n]
        else: a, b = P[max(i - 1, 0)], P[min(i + 1, n - 1)]
        tang.append((b - a).normalized())
    u = tang[0].cross(Vector((0, 0, 1)))
    if u.length < 1e-3: u = tang[0].cross(Vector((1, 0, 0)))
    u.normalize()
    rings = []
    for i in range(n):
        t = tang[i]
        u = u - t * u.dot(t); u.normalize(); v = t.cross(u)
        rings.append([(u * math.cos(TAU * k / seg) + v * math.sin(TAU * k / seg)) for k in range(seg)])
    for i in range(n if closed else n - 1):
        j = (i + 1) % n
        for k in range(seg):
            k2 = (k + 1) % seg
            a, b, c, d = rings[i][k], rings[i][k2], rings[j][k2], rings[j][k]
            quad(g, P[i] + a * r, P[i] + b * r, P[j] + c * r, P[j] + d * r, [a, b, c, d])
    if caps and not closed:
        for i, sg in ((0, -1.0), (n - 1, 1.0)):
            for k in range(seg):
                a, b = rings[i][k], rings[i][(k + 1) % seg]
                tri(g, (P[i], P[i] + a * r, P[i] + b * r), [tang[i] * sg] * 3)


def lathe(g, prof, seg=32, uref=None, sharp=0.75):
    """Revolve the (r, z) profile about the local Z axis. The surface faces to the RIGHT of the
    profile's direction of travel (going up in z: outward)."""
    n = len(prof)
    sn = []
    for i in range(n - 1):
        dr, dz = prof[i + 1][0] - prof[i][0], prof[i + 1][1] - prof[i][1]
        l = math.hypot(dr, dz) or 1.0
        sn.append((dz / l, -dr / l))
    vl = [0.0]
    for i in range(n - 1): vl.append(vl[-1] + math.hypot(prof[i + 1][0] - prof[i][0], prof[i + 1][1] - prof[i][1]))
    ur = uref if uref is not None else max(p[0] for p in prof)

    def vn(i, s):
        o = s - 1 if i == s else s + 1
        if o < 0 or o >= n - 1: return sn[s]
        if sn[s][0] * sn[o][0] + sn[s][1] * sn[o][1] < sharp: return sn[s]
        x, z = sn[s][0] + sn[o][0], sn[s][1] + sn[o][1]
        l = math.hypot(x, z) or 1.0
        return (x / l, z / l)

    for s in range(n - 1):
        (r0, z0), (r1, z1) = prof[s], prof[s + 1]
        n0, n1 = vn(s, s), vn(s + 1, s)
        for k in range(seg):
            b0 = TAU * k / seg; b1 = TAU * (k + 1) / seg
            c0, s0, c1, s1 = math.cos(b0), math.sin(b0), math.cos(b1), math.sin(b1)
            pa = (r0 * c0, r0 * s0, z0); pb = (r0 * c1, r0 * s1, z0)
            pc = (r1 * c1, r1 * s1, z1); pd = (r1 * c0, r1 * s0, z1)
            na = (n0[0] * c0, n0[0] * s0, n0[1]); nb = (n0[0] * c1, n0[0] * s1, n0[1])
            nc = (n1[0] * c1, n1[0] * s1, n1[1]); nd = (n1[0] * c0, n1[0] * s0, n1[1])
            ua, ub = b0 * ur, b1 * ur
            quad(g, pa, pb, pc, pd, [na, nb, nc, nd], [(ua, vl[s]), (ub, vl[s]), (ub, vl[s + 1]), (ua, vl[s + 1])])


def prism(g, poly, z0, z1, cham=0.0, ends=(True, True), caps=(True, True)):
    """Push the (x, y) outline out along local Z from z0 to z1; `cham` chamfers the end
    faces' edges (ends = which of the two)."""
    pts = [Vector((p[0], p[1])) for p in poly]
    n = len(pts)
    if sum(pts[i].x * pts[(i + 1) % n].y - pts[(i + 1) % n].x * pts[i].y for i in range(n)) < 0.0: pts.reverse()
    en = []
    for i in range(n):
        d = (pts[(i + 1) % n] - pts[i]).normalized()
        en.append(Vector((d.y, -d.x)))
    def inset(c):
        out = []
        for i in range(n):
            n0, n1 = en[i - 1], en[i]
            out.append(pts[i] - (n0 + n1) * (c / max(0.35, 1.0 + n0.dot(n1))))
        return out
    c0 = cham if ends[0] else 0.0; c1 = cham if ends[1] else 0.0
    za, zb = z0 + c0, z1 - c1
    for i in range(n):
        j = (i + 1) % n; nn = (en[i].x, en[i].y, 0.0)
        quad(g, (pts[i].x, pts[i].y, za), (pts[j].x, pts[j].y, za), (pts[j].x, pts[j].y, zb), (pts[i].x, pts[i].y, zb), [nn] * 4)
    for zc, zs, c, sg, cap in ((z0, za, c0, -1.0, caps[0]), (z1, zb, c1, 1.0, caps[1])):
        ring = inset(c) if c > 0.0 else pts
        if c > 0.0:
            for i in range(n):
                j = (i + 1) % n; nn = (en[i].x, en[i].y, sg)
                quad(g, (pts[i].x, pts[i].y, zs), (pts[j].x, pts[j].y, zs), (ring[j].x, ring[j].y, zc), (ring[i].x, ring[i].y, zc), [nn] * 4)
        if cap:
            for a, b, c2 in tessellate_polygon([[Vector((p.x, p.y, 0.0)) for p in ring]]):
                tri(g, ((ring[a].x, ring[a].y, zc), (ring[b].x, ring[b].y, zc), (ring[c2].x, ring[c2].y, zc)), [(0, 0, sg)] * 3)


def thick(path, t):
    """A polyline given thickness t to the left of its direction of travel -> an outline."""
    P = [Vector(p) for p in path]; n = len(P); off = []
    for i in range(n):
        n0 = n1 = None
        if i > 0:
            d = (P[i] - P[i - 1]).normalized(); n0 = Vector((-d.y, d.x))
        if i < n - 1:
            d = (P[i + 1] - P[i]).normalized(); n1 = Vector((-d.y, d.x))
        if n0 is None: m = n1
        elif n1 is None: m = n0
        else: m = (n0 + n1) / max(0.35, 1.0 + n0.dot(n1))
        off.append(P[i] + m * t)
    return [tuple(p) for p in P] + [tuple(p) for p in reversed(off)]



def take():
    global G
    g = G; G = {}
    return g


def write_mesh(name, groups):
    with open(os.path.join(OUT, name + '.mesh'), 'w') as f:
        for g, v in groups.items():
            f.write('mesh %s %d\n' % (g, len(v) // 3))
            for p, n, uv in v:
                f.write('%.4f %.4f %.4f %.3f %.3f %.3f %.4f %.4f\n' % (p.x, p.z, -p.y, n.x, n.z, -n.y, uv[0], uv[1]))


def bounds(groups):
    lo = Vector((1e9, 1e9, 1e9)); hi = Vector((-1e9, -1e9, -1e9))
    for v in groups.values():
        for p, _, _ in v:
            for i in range(3):
                lo[i] = min(lo[i], p[i]); hi[i] = max(hi[i], p[i])
    return lo, hi


def E(p): return [round(p[0], 4), round(p[2], 4), round(-p[1], 4) + 0.0]      # Blender -> engine


def box_uv(p, n):
    """Box mapping in metres: project along the face normal's dominant axis."""
    ax, ay, az = abs(n.x), abs(n.y), abs(n.z)
    if az >= ax and az >= ay: return (p.x, p.y)
    if ax >= ay: return (p.y, p.z)
    return (p.x, p.z)


class smooth:
    """Everything emitted inside gets its normals averaged over the faces that meet at a point
    and differ by less than `deg` (so creases stay sharp); uv='box' also redoes the uvs."""
    def __init__(self, deg=40.0, uv=None):
        self.cos = math.cos(math.radians(deg)); self.uv = uv
    def __enter__(self):
        self.mark = {g: len(v) for g, v in G.items()}
    def __exit__(self, *a):
        tris = []
        for g, v in G.items():
            for i in range(self.mark.get(g, 0), len(v), 3): tris.append((g, i))
        acc = {}
        info = []
        for g, i in tris:
            v = G[g]
            P = [v[i][0], v[i + 1][0], v[i + 2][0]]
            fn = (P[1] - P[0]).cross(P[2] - P[0])
            if fn.length < 1e-12:
                info.append(None); continue
            fn.normalize()
            keys = []
            for k in range(3):
                e1 = P[(k + 1) % 3] - P[k]; e2 = P[(k + 2) % 3] - P[k]
                w = e1.angle(e2, 0.0) if e1.length > 1e-9 and e2.length > 1e-9 else 0.0
                key = (round(P[k].x, 4), round(P[k].y, 4), round(P[k].z, 4))
                acc.setdefault(key, []).append((fn, w))
                keys.append(key)
            info.append((fn, keys))
        for (g, i), inf in zip(tris, info):
            if inf is None: continue
            fn, keys = inf
            v = G[g]
            for k in range(3):
                n = Vector((0, 0, 0))
                for f2, w in acc[keys[k]]:
                    if f2.dot(fn) >= self.cos: n += f2 * w
                n = n.normalized() if n.length > 1e-9 else fn
                p, _, uv = v[i + k]
                if self.uv == 'box': uv = box_uv(p, fn)
                v[i + k] = (p, n, uv)


def loft(g, rings, caps=(None, None), closed=True):
    """Skin a row of rings (each the same number of points). `g` may be a list: one group per
    segment of the ring. caps = groups of the fan that closes the first / last ring."""
    R = [[Vector(p) for p in r] for r in rings]
    n = len(R[0]); m = n if closed else n - 1
    def gk(k): return g[k] if isinstance(g, (list, tuple)) else g
    cen = [sum(r, Vector((0, 0, 0))) / n for r in R]
    tot = 0.0
    for i in range(len(R) - 1):
        for k in range(m):
            a, b, c = R[i][k], R[i][(k + 1) % n], R[i + 1][(k + 1) % n]
            tot += (b - a).cross(c - a).dot((a + b + c) / 3 - (cen[i] + cen[i + 1]) / 2)
    flip = tot < 0
    for i in range(len(R) - 1):
        for k in range(m):
            a, b, c, d = R[i][k], R[i][(k + 1) % n], R[i + 1][(k + 1) % n], R[i + 1][k]
            if flip: quad(gk(k), d, c, b, a)
            else: quad(gk(k), a, b, c, d)
    for gc, i, j in ((caps[0], 0, 1), (caps[1], len(R) - 1, len(R) - 2)):
        if gc is None: continue
        nrm = cen[i] - cen[j]
        for k in range(m):
            tri(gc, (cen[i], R[i][k], R[i][(k + 1) % n]), [nrm] * 3)


def lerp(a, b, t): return a + (b - a) * t


def sealed_beam(r, z0, lens_g, hot_g, seg=24, nrib=9, lift=0.0015):
    """The face of a round sealed-beam lamp, local +z = outward, its rim at radius r, height z0:
    a bright seat ring, a slightly domed lens with vertical flutes (ribs along local y, real
    geometry) and a small raised hot centre (30 % of the radius) in a group of its own."""
    rf = r * 0.93; H = r * 0.20; rh = r * 0.30
    def zf(q): return z0 + 0.004 + H * (1.0 - min(1.0, q / rf) ** 2)
    lathe(METAL, [(r, z0), (rf, z0 + 0.004)], seg)                       # the reflector's rim round the glass
    with smooth(60.0):
        lathe(lens_g, [(rf * t, zf(rf * t)) for t in (1.0, 0.86, 0.68, 0.50)] + [(rh, zf(rh))], seg)
    with smooth(60.0):
        lathe(hot_g, [(rh, zf(rh)), (rh, zf(rh) + 0.0012), (rh * 0.6, zf(rh * 0.6) + 0.0016), (0.0, zf(0.0) + 0.0018)], seg)
    re = rf * 0.97; pitch = 2.0 * re / nrib; hw = pitch * 0.30
    for k in range(nrib):
        x = -re + pitch * (k + 0.5)
        ym = math.sqrt(max(1e-9, re * re - (abs(x) + hw) ** 2))
        gap = rh + 0.003
        if abs(x) < gap:
            yg = math.sqrt(gap * gap - x * x) if abs(x) < gap else 0.0
            spans = [(-ym, -yg), (yg, ym)]
        else:
            spans = [(-ym, ym)]
        for ya, yb in spans:
            if yb - ya < 0.004: continue
            m = max(2, int(math.ceil((yb - ya) / (r * 0.28))))
            L = []; Rr = []; Pk = []
            for i in range(m + 1):
                y = lerp(ya, yb, i / m)
                L.append((x - hw, y, zf(math.hypot(x - hw, y)) + 0.0002))
                Rr.append((x + hw, y, zf(math.hypot(x + hw, y)) + 0.0002))
                Pk.append((x, y, zf(math.hypot(x, y)) + lift))
            for i in range(m):
                quad(lens_g, L[i], L[i + 1], Pk[i + 1], Pk[i], [(-lift, 0.0, hw)] * 4)
                quad(lens_g, Rr[i], Rr[i + 1], Pk[i + 1], Pk[i], [(lift, 0.0, hw)] * 4)
            tri(lens_g, (L[0], Rr[0], Pk[0]), [(0.0, -lift, hw)] * 3)
            tri(lens_g, (L[m], Rr[m], Pk[m]), [(0.0, lift, hw)] * 3)



# ================================================================== the measures
WR, WW = 0.32, 0.165           # wheel radius, tyre width
WB, TRACK = 2.40, 1.30
AXF, AXR = WB / 2, -WB / 2     # axle lines (Y)
WX = TRACK / 2
HALFW = 0.81                   # half the body's width
ARCH = 0.37                    # wheel housing radius
TUB = 0.66                     # the cockpit's half width (its side walls belong to the doors)
TUB_Y0, TUB_Y1 = -0.80, 0.55   # the cockpit opening (rear bulkhead, dash)
FLOOR = 0.20
SEAT_X = 0.33
SEAT_TOP = 0.28                # top of the seat cushion
HIP = (-SEAT_X, -0.25, SEAT_TOP + 0.10)      # "hip_driver": the seated driver's pelvis joint
EYE_L = (-SEAT_X, HIP[1], HIP[2] + 0.52)     # "seat_driver" (as in the other cars: 0.52 above the hip)
EYE_R = (SEAT_X, HIP[1], HIP[2] + 0.52)
LEGS = 0.9                     # 0 = upright chair, 1 = low seat with the legs stretched forward
SEAT_BACK = 16.0
STEER_TILT = 30.0              # the column rises toward the driver at this angle from the horizontal
STEER_HUB = (-SEAT_X, 0.15, 0.71)
PEDAL_GAS = (-0.22, 0.80, 0.30)
DOOR_Y0, DOOR_Y1 = HIP[1] - 0.50, HIP[1] + 1.05   # the game's door box (rear and front edge)
DOOR_X = SEAT_X + 0.30
WS_Y0, WS_TOP = 0.665, 1.205   # windscreen: foot on the cowl, top rail centre height
PAINT, DARK, CARBON, METAL, RUBBER, GLASS, DASH, SEAT = 's_paint', 's_paint_dark', 's_carbon', 's_metal', 's_rubber', 's_glass', 's_dash', 's_seat'
CANVAS = 'j_seat'
GROUPS = ['s_paint', 's_paint_dark', 's_carbon', 's_glass', 's_rim', 's_tyre', 's_brake', 's_caliper', 's_seat', 's_dash', 's_metal',
          's_rubber', 's_light', 's_light_red', 's_light_amber', 's_gauge', 'j_seat',
          's_light_lens', 's_light_brake', 's_light_rev']
GI = {g: i for i, g in enumerate(GROUPS)}
MAT = {g: bpy.data.materials.new(g) for g in GROUPS}
rad = math.radians


# ================================================================== the wheel
def build_wheel():
    """In the frame of wheel.mesh: axle = X, outer face toward +X. A wire wheel."""
    with xf(PX):                                        # lathe axis (local z) -> X
        half = [(0.192, -0.066), (0.212, -0.076), (0.240, -0.0820), (0.2700, -0.0825), (0.296, -0.076), (0.310, -0.065), (0.3175, -0.050),
                (0.320, -0.042), (0.320, -0.034), (0.3155, -0.032), (0.3155, -0.024), (0.320, -0.022), (0.320, -0.010), (0.3155, -0.008),
                (0.3155, -0.003)]
        tyre = half + [(r, -x) for r, x in reversed(half)]
        lathe('s_tyre', tyre, 48, uref=WR, sharp=0.80)
        # the rim: outer flange, well, inner flange (seen from outside through the spokes)
        lathe('s_rim', [(0.195, 0.060), (0.199, 0.068), (0.193, 0.073), (0.184, 0.069), (0.180, 0.052), (0.172, 0.030), (0.172, -0.030),
                        (0.180, -0.052), (0.184, -0.069), (0.193, -0.073), (0.199, -0.068), (0.195, -0.060)], 48)
        # the spokes: two laced rows, crossing
        for row, (hx, rx) in enumerate(((0.036, 0.012), (-0.030, -0.014))):
            n = 32
            for k in range(n):
                a = TAU * (k + 0.5 * row) / n
                tw = 0.42 if k % 2 == 0 else -0.42
                p0 = Vector((0.042 * math.cos(a), 0.042 * math.sin(a), hx))
                p1 = Vector((0.173 * math.cos(a + tw), 0.173 * math.sin(a + tw), rx))
                cyl('s_rim', p0, p1, 0.0026, 4, False)
        # hub barrel, the knock-off spinner (three ears, plain)
        lathe(METAL, [(0.0, -0.060), (0.046, -0.060), (0.046, -0.034), (0.040, -0.026), (0.040, 0.030), (0.046, 0.036), (0.046, 0.048),
                      (0.034, 0.054), (0.034, 0.060), (0.0, 0.062)], 24)
        lathe(METAL, [(0.030, 0.058), (0.030, 0.072), (0.024, 0.078), (0.0, 0.079)], 8)
        with smooth(50.0):
            for k in range(3):
                a = TAU * k / 3 + 0.3
                c, s_ = math.cos(a), math.sin(a)
                obox(METAL, (0.018 * c, 0.018 * s_, 0.066), (0.066 * c, 0.066 * s_, 0.071), 0.024, 0.016, (0, 0, 1), 0.005)
        # the brake drum and its backing plate behind the spokes
        lathe('s_brake', [(0.030, -0.078), (0.150, -0.078), (0.150, -0.020), (0.138, -0.016), (0.060, -0.012)], 36)
        lathe('s_caliper', [(0.152, -0.080), (0.152, -0.070), (0.130, -0.068)], 36)


# ================================================================== the steering wheel
def build_steering():
    """In the frame of steering.mesh after RX(90): axis = Blender -Y = engine +Z. Thin rim,
    three spokes each of two flat metal blades, a plain boss (no badge)."""
    with xf(RX(rad(90.0))):                             # local z (toward the driver) -> Blender -Y
        R = 0.195
        with smooth(60.0):
            pipe(SEAT, [(R * math.cos(TAU * i / 56), R * math.sin(TAU * i / 56), 0.0) for i in range(56)], 0.0115, 10, closed=True)
        for a in (0.0, 180.0, 270.0):
            c, s = math.cos(rad(a)), math.sin(rad(a))
            er = Vector((c, s, 0)); et = Vector((-s, c, 0))
            for side in (-1, 1):
                p0 = er * 0.036 + et * side * 0.010 + Vector((0, 0, -0.036))
                p1 = er * (R - 0.006) + et * side * 0.020 + Vector((0, 0, -0.002))
                obox(METAL, p0, p1, 0.010, 0.0035, (0, 0, 1))
        lathe(METAL, [(0.045, -0.070), (0.045, -0.040), (0.038, -0.033), (0.030, -0.030), (0.0, -0.029)], 24)
        lathe(DASH, [(0.026, -0.0295), (0.022, -0.026), (0.0, -0.025)], 20)
        lathe(DASH, [(0.024, -0.13), (0.030, -0.070), (0.045, -0.070)], 16)


# ================================================================== Blender-side helpers (cage, cuts)
def new_obj(name, verts, faces, fmat=None, fix=True):
    me = bpy.data.meshes.new(name)
    me.from_pydata([tuple(v) for v in verts], [], faces)
    for g in GROUPS: me.materials.append(MAT[g])
    if fmat is not None:
        if isinstance(fmat, str): fmat = [fmat] * len(faces)
        for p, g in zip(me.polygons, fmat): p.material_index = GI[g]
    me.update()
    if fix:
        bm = bmesh.new(); bm.from_mesh(me)
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
        bm.to_mesh(me); bm.free()
    ob = bpy.data.objects.new(name, me)
    bpy.context.scene.collection.objects.link(ob)
    return ob


def evaluated_mesh(ob):
    dg = bpy.context.evaluated_depsgraph_get(); dg.update()
    return bpy.data.meshes.new_from_object(ob.evaluated_get(dg))


def bake(ob, name):
    me = evaluated_mesh(ob)
    o2 = bpy.data.objects.new(name, me)
    bpy.context.scene.collection.objects.link(o2)
    bpy.data.objects.remove(ob)
    return o2


def bvh_of(me):
    return BVHTree.FromPolygons([v.co.copy() for v in me.vertices], [tuple(p.vertices) for p in me.polygons])


CUTS = []                       # the cutter objects of the current stage
BVH = None


def cutter(verts, faces, fmat, mirror=False, bevel=0.0, fix=True):
    obs = [new_obj("cut", verts, faces, fmat, fix)]
    if mirror: obs.append(new_obj("cut", [(-v[0], v[1], v[2]) for v in verts], faces if fix else [tuple(reversed(f)) for f in faces], fmat, fix))
    for ob in obs:
        if bevel > 0.0:
            m = ob.modifiers.new('bev', 'BEVEL'); m.width = bevel; m.segments = 3; m.limit_method = 'NONE'
        ob.hide_render = True
        CUTS.append(ob)


def apply_cuts(body, name):
    if os.environ.get("ROADSTER_DEBUG") == "1":
        for k, c in enumerate(CUTS):
            m = body.modifiers.new("cut", "BOOLEAN")
            m.operation = "DIFFERENCE"; m.object = c; m.solver = "EXACT"
            body = bake(body, name)
            xs = [v.co for v in body.data.vertices]
            print("CAR cut %d (%d verts in cutter, first %s): body %d polys, y %.2f..%.2f z %.2f..%.2f" % (k, len(c.data.vertices), tuple(round(a, 2) for a in c.data.vertices[0].co), len(body.data.polygons), min(p.y for p in xs), max(p.y for p in xs), min(p.z for p in xs), max(p.z for p in xs)))
    for c in ([] if os.environ.get("ROADSTER_DEBUG") == "1" else CUTS):
        m = body.modifiers.new('cut', 'BOOLEAN')
        m.operation = 'DIFFERENCE'; m.object = c; m.solver = 'EXACT'
        try: m.material_mode = 'INDEX'
        except Exception: pass
    out = bake(body, name)
    for c in CUTS: bpy.data.objects.remove(c)
    CUTS.clear()
    return out


def ray(o, d):
    hit = BVH.ray_cast(Vector(o), Vector(d).normalized())
    assert hit[0] is not None, 'ray from %s along %s misses the body' % (tuple(o), tuple(d))
    return hit[0]


def top_z(x, y): return ray((x, y, 3.0), (0, 0, -1)).z
def side_x(y, z): return ray((3.0, y, z), (-1, 0, 0)).x
def tail_y(x, z): return ray((x, -4.0, z), (0, 1, 0)).y
def nose_y(x, z): return ray((x, 4.0, z), (0, -1, 0)).y


def cast_grid(fn, nu, nv, d):
    """fn(u, v) with u, v in -1..1 -> ray origin; returns the hit points [nu][nv]."""
    return [[ray(fn(-1.0 + 2.0 * i / (nu - 1), -1.0 + 2.0 * j / (nv - 1)), d) for j in range(nv)] for i in range(nu)]


def bilin(c00, c10, c11, c01, far):
    """A four-cornered patch in the plane across the axis `far` = (axis index, value)."""
    def fn(u, v):
        s, t = (u + 1) / 2, (v + 1) / 2
        a = [lerp(lerp(c00[k], c10[k], s), lerp(c01[k], c11[k], s), t) for k in range(2)]
        a.insert(far[0], far[1])
        return a
    return fn


def shell(top, bot, g, gfloor=None, closed=False, mirror=False):
    """A closed cutter between two grids of points [nu][nv] (top = outside the body)."""
    nu, nv = len(top), len(top[0])
    verts = [p for row in top for p in row] + [p for row in bot for p in row]
    def t(i, j): return (i % nu) * nv + j
    def b(i, j): return nu * nv + (i % nu) * nv + j
    faces = []; fm = []
    for i in range(nu if closed else nu - 1):
        for j in range(nv - 1):
            faces.append((t(i, j), t(i + 1, j), t(i + 1, j + 1), t(i, j + 1))); fm.append(g)
            faces.append((b(i, j), b(i, j + 1), b(i + 1, j + 1), b(i + 1, j))); fm.append(gfloor or g)
        faces.append((t(i, 0), b(i, 0), b(i + 1, 0), t(i + 1, 0))); fm.append(g)
        faces.append((t(i, nv - 1), t(i + 1, nv - 1), b(i + 1, nv - 1), b(i, nv - 1))); fm.append(g)
    if not closed:
        for j in range(nv - 1):
            faces.append((t(0, j), t(0, j + 1), b(0, j + 1), b(0, j))); fm.append(g)
            faces.append((t(nu - 1, j + 1), t(nu - 1, j), b(nu - 1, j), b(nu - 1, j + 1))); fm.append(g)
    vol = 0.0
    for f in faces:
        for k in range(1, len(f) - 1): vol += Vector(verts[f[0]]).dot(Vector(verts[f[k]]).cross(Vector(verts[f[k + 1]])))
    if vol < 0.0: faces = [tuple(reversed(f)) for f in faces]
    cutter(verts, faces, fm, mirror, fix=False)


def slab(grid, D, out, inn, g, gfloor=None, mirror=False):
    D = Vector(D)
    shell([[p + D * out for p in row] for row in grid], [[p - D * inn for p in row] for row in grid], g, gfloor, False, mirror)


def groove(path, closed=False, hw=0.0035, depth=0.009, mirror=False, radius=0.05, g=RUBBER):
    """A panel gap: a thin slot cut along a path that is snapped onto the body."""
    P = [Vector(p) for p in path]
    if closed:
        m = (P[-1] + P[0]) / 2
        P = fillet([m] + P + [m], radius, 5)[:-1]
    else:
        P = fillet(P, radius, 5)
    n = len(P); D = []
    for i in range(n if closed else n - 1):
        a, b = P[i], P[(i + 1) % n]
        k = max(1, int(math.ceil((b - a).length / 0.03)))
        for s in range(k): D.append(a.lerp(b, s / k))
    if not closed: D.append(P[-1])
    S = []
    for p in D:
        loc, nrm, _, _ = BVH.find_nearest(p)
        S.append((loc, nrm))
    n = len(S); top = []; bot = []
    for i in range(n):
        if closed: a, b = S[(i - 1) % n][0], S[(i + 1) % n][0]
        else: a, b = S[max(i - 1, 0)][0], S[min(i + 1, n - 1)][0]
        p, nr = S[i]
        ac = (b - a).cross(nr)
        if ac.length < 1e-6: ac = Vector((1, 0, 0))
        ac.normalize()
        top.append([p - ac * hw + nr * 0.03, p + ac * hw + nr * 0.03])
        bot.append([p - ac * hw - nr * depth, p + ac * hw - nr * depth])
    shell(top, bot, g, g, closed, mirror)



# ================================================================== the body shell
# cross-sections, nose to tail. The wings stand above the bonnet and the rear deck (crest higher
# than the points further in), the belt dips over the cut-down doors.
#   y, half width, underside, sill top, widest (low), widest (high), crest, crest inset, top at 0.62 w, top at 0.32 w, top centre, sweep, rake
ST = [( 2.12,  0.42,  0.27, 0.29,  0.34, 0.44, 0.50,  0.05, 0.525, 0.53,  0.53,  0.05, 0.0),
      ( 2.09,  0.66,  0.24, 0.27,  0.33, 0.50, 0.64,  0.08, 0.575, 0.565, 0.565, 0.16, 0.0),
      ( 1.98,  0.79,  0.21, 0.25,  0.34, 0.56, 0.70,  0.10, 0.625, 0.62,  0.625, 0.10, 0.0),
      ( 1.78,  0.81,  0.19, 0.23,  0.36, 0.61, 0.75,  0.11, 0.665, 0.67,  0.675, 0.02, 0.0),
      ( 1.45,  0.81,  0.17, 0.22,  0.40, 0.65, 0.79,  0.11, 0.70,  0.71,  0.715, 0.0, 0.0),
      ( 1.15,  0.81,  0.16, 0.22,  0.42, 0.66, 0.80,  0.11, 0.72,  0.73,  0.735, 0.0, 0.0),
      ( 0.85,  0.80,  0.15, 0.21,  0.42, 0.64, 0.785, 0.10, 0.745, 0.755, 0.76,  0.0, 0.0),
      ( 0.55,  0.79,  0.15, 0.21,  0.42, 0.62, 0.77,  0.08, 0.785, 0.80,  0.805, 0.0, 0.0),
      ( 0.20,  0.79,  0.15, 0.21,  0.42, 0.60, 0.72,  0.06, 0.74,  0.75,  0.755, 0.0, 0.0),
      (-0.30,  0.79,  0.15, 0.21,  0.42, 0.60, 0.71,  0.06, 0.73,  0.74,  0.745, 0.0, 0.0),
      (-0.80,  0.80,  0.15, 0.21,  0.43, 0.63, 0.76,  0.09, 0.735, 0.735, 0.74,  0.0, 0.0),
      (-1.20,  0.81,  0.16, 0.22,  0.44, 0.66, 0.80,  0.11, 0.725, 0.725, 0.725, 0.0, 0.0),
      (-1.60,  0.81,  0.19, 0.25,  0.44, 0.65, 0.79,  0.11, 0.715, 0.715, 0.715, 0.0, 0.0),
      (-1.88,  0.78,  0.23, 0.29,  0.44, 0.62, 0.745, 0.10, 0.70,  0.705, 0.705, 0.02, 0.05),
      (-2.02,  0.70,  0.29, 0.33,  0.45, 0.59, 0.67,  0.08, 0.655, 0.665, 0.665, 0.08, 0.12),
      (-2.08,  0.50,  0.33, 0.36,  0.46, 0.56, 0.615, 0.05, 0.615, 0.62,  0.62,  0.10, 0.12)]


def make_shell():
    verts = []; faces = []; fm = []
    NR = 18
    for (y, w, zb, zk, zlo, zhi, zs, ins, zm, z8, zc, sw, rk) in ST:
        y *= 0.968                                     # the table was drawn a little long
        half = [(0.0, zb), (0.55 * w, zb), (w - 0.07, zb), (w - 0.015, zk), (w, zlo), (w - 0.005, zhi), (w - ins, zs),
                (0.62 * w, zm), (0.32 * w, z8), (0.0, zc)]
        def yy(x, z): return y - sw * (x / w) ** 2 + rk * (zc - z)
        ring = [(x, yy(x, z), z) for x, z in half] + [(-half[j][0], yy(half[j][0], half[j][1]), half[j][1]) for j in range(8, 0, -1)]
        verts += ring
    def gm(k):
        kk = k if k < 9 else 17 - k
        return DARK if kk <= 1 else PAINT
    for i in range(len(ST) - 1):
        for k in range(NR):
            a, b = i * NR + k, i * NR + (k + 1) % NR
            faces.append((a, b, b + NR, a + NR)); fm.append(gm(k))
    for base in (0, (len(ST) - 1) * NR):                 # the end faces, as strips from side to side
        for j in range(1, 8):
            faces.append((base + j, base + j + 1, base + 18 - (j + 1), base + 18 - j)); fm.append(DARK if j <= 1 else PAINT)
        faces.append((base, base + 1, base + 17)); fm.append(DARK)
        faces.append((base + 9, base + 10, base + 8)); fm.append(PAINT)
    ob = new_obj('shell', verts, faces, fm)
    m = ob.modifiers.new('ss', 'SUBSURF'); m.levels = 2; m.render_levels = 2
    ob = bake(ob, 'shell1')
    me = ob.data
    wmax = max(abs(v.co.x) for v in me.vertices)
    for v in me.vertices: v.co.x *= HALFW / wmax
    me.update()
    return ob


def tris_of(ob):
    me = ob.data
    me.calc_loop_triangles()
    for lt in me.loop_triangles:
        yield GROUPS[lt.material_index], [me.vertices[i].co.copy() for i in lt.vertices]


LAMPS = {}
HEAD_X, HEAD_Z, HEAD_R = 0.585, 0.565, 0.078
TAIL_X, TAIL_Z, TAIL_R = 0.585, 0.585, 0.052
TAILA_Z, TAILA_R = 0.475, 0.032                       # the amber one under it
REV_AT = (-0.43, 0.47)                                 # the reverse lamp (x, z)
GR_Z, GR_A, GR_B = 0.405, 0.27, 0.115                  # the oval grille: centre height, half width, half height


def round_pocket(x, z, r, front, depth=0.05):
    """A round pocket cut along Y into the nose (front) or the tail, on both sides."""
    n = 32; V = []
    if front:
        ty = nose_y(x, z); ys = (ty - depth, ty + 0.3)
    else:
        ty = tail_y(x, z); ys = (ty - 0.3, ty + depth)
    for y in ys:
        V += [(x + r * math.cos(TAU * i / n), y, z + r * math.sin(TAU * i / n)) for i in range(n)]
    F = [(i, (i + 1) % n, n + (i + 1) % n, n + i) for i in range(n)] + [tuple(range(n)), tuple(range(n, 2 * n))]
    cutter(V, F, DARK, True)
    return ty


def grille_fn(u, v):                                   # square -> oval
    return (GR_A * u * math.sqrt(1.0 - v * v / 2), 4.0, GR_Z + GR_B * v * math.sqrt(1.0 - u * u / 2))


def build_shell():
    """The subdivided hull with every opening cut into it; fills BVH (the uncut surface)."""
    global BVH
    body = make_shell()
    BVH = bvh_of(body.data)
    # wheel housings
    for yc in (AXF, AXR):
        n = 48; V = []
        for x, r in ((0.50, 0.31), (0.60, ARCH), (1.3, ARCH)):      # narrower at the inner end
            V += [(x, yc + r * math.cos(TAU * i / n), WR + r * math.sin(TAU * i / n)) for i in range(n)]
        F = [(k * n + i, k * n + (i + 1) % n, (k + 1) * n + (i + 1) % n, (k + 1) * n + i) for k in (0, 1) for i in range(n)] + [tuple(range(n)), tuple(range(2 * n, 3 * n))]
        cutter(V, F, DARK, True)
    # the cockpit tub (with the cavity under the scuttle) and the footwells
    prof = [(0.64, FLOOR), (0.64, 0.56), (TUB_Y1, 0.62), (TUB_Y1, 1.5), (TUB_Y0, 1.5), (TUB_Y0, 0.50), (TUB_Y0 + 0.08, FLOOR)]
    n = len(prof)
    V = [(-TUB, y, z) for y, z in prof] + [(TUB, y, z) for y, z in prof]
    F = [(i, (i + 1) % n, n + (i + 1) % n, n + i) for i in range(n)] + [tuple(range(n)), tuple(range(n, 2 * n))]
    cutter(V, F, DASH)
    V = [(x, y, z) for x in (-0.48, 0.48) for y in (0.55, 0.98) for z in (FLOOR, 0.50)]
    cutter(V, [(0, 1, 3, 2), (4, 6, 7, 5), (0, 4, 5, 1), (2, 3, 7, 6), (0, 2, 6, 4), (1, 5, 7, 3)], DASH)
    # round lamp pockets: head lamps in the wings' noses, tail lamps in the rear wings
    LAMPS['head_y'] = round_pocket(HEAD_X, HEAD_Z, HEAD_R + 0.008, True)
    LAMPS['tail_y'] = round_pocket(TAIL_X, TAIL_Z, TAIL_R + 0.006, False, 0.035)
    LAMPS['taila_y'] = round_pocket(TAIL_X, TAILA_Z, TAILA_R + 0.005, False, 0.03)
    # the oval grille mouth
    g2 = cast_grid(grille_fn, 11, 7, (0, -1, 0))
    slab(g2, (0, 1, 0), 0.06, 0.075, DARK, DARK)
    LAMPS['grille'] = g2
    # panel gaps: doors on the game's door box, bonnet, boot lid
    gx = DOOR_X
    groove([(0.95, DOOR_Y1, 0.76), (0.95, DOOR_Y1, 0.30), (0.95, DOOR_Y0, 0.30), (0.95, DOOR_Y0, 0.76)], False, mirror=True, radius=0.05)
    def tp(x, y): return (x, y, top_z(x, y) + 0.005)
    groove([tp(gx, TUB_Y1 - 0.03), tp(gx, DOOR_Y1), tp(0.70, DOOR_Y1), tp(0.76, DOOR_Y1)], False, mirror=True, radius=0.03)
    groove([tp(gx - 0.03, DOOR_Y0), tp(0.70, DOOR_Y0), tp(0.76, DOOR_Y0)], False, mirror=True, radius=0.03)
    groove([(0.46, 0.70, 0.84), (0.46, 1.62, 0.80), (0.30, 1.93, 0.70), (-0.30, 1.93, 0.70), (-0.46, 1.62, 0.80), (-0.46, 0.70, 0.84)], True, radius=0.07)
    groove([tp(0.48, -1.15), tp(0.48, -1.74), tp(0.30, -1.90), tp(-0.30, -1.90), tp(-0.48, -1.74), tp(-0.48, -1.15)], True, radius=0.07)
    body = apply_cuts(body, 'shell3')
    return body


# ================================================================== the body
def gauge(x, y, z, r, needle_deg):
    with xf(T(x, y, z) @ RX(rad(90.0))):                # local z -> toward the driver (-Y)
        lathe(METAL, [(r + 0.007, 0.0), (r + 0.007, 0.008), (r, 0.010)], 24)
        lathe('s_gauge', [(r, 0.005), (0.0, 0.005)], 24)
        for i in range(11):
            a = rad(225.0 - 270.0 * i / 10)
            c, s = math.cos(a), math.sin(a)
            obox(DASH, (r * 0.76 * c, r * 0.76 * s, 0.0055), (r * 0.94 * c, r * 0.94 * s, 0.0055), r * 0.06, 0.001)
        a = rad(needle_deg)
        obox('s_light_red', (0, 0, 0.0065), (r * 0.82 * math.cos(a), r * 0.82 * math.sin(a), 0.0065), r * 0.06, 0.0015)
        cyl(DASH, (0, 0, 0.005), (0, 0, 0.009), r * 0.14, 10, (False, True))


S_OFF = HIP[1] + 0.29                                  # the seat profile below is drawn for a hip at y = -0.29


def seat_z(z):                                         # a lower backrest than the modern seat it comes from
    return max(z - 0.02, FLOOR + 0.012) if z < 0.30 else SEAT_TOP + (z - 0.30) * 0.78


def seat(xc):
    """A bucket seat: the surface the occupant touches is swept along the side profile `path`."""
    path = [(0.13, 0.262), (0.09, 0.303), (-0.10, 0.300), (-0.30, 0.280), (-0.40, 0.287), (-0.455, 0.36), (-0.52, 0.55), (-0.585, 0.75),
            (-0.625, 0.88), (-0.650, 0.95), (-0.668, 1.01), (-0.680, 1.06), (-0.688, 1.09), (-0.692, 1.102)]
    par = [(0.235, 0.02, 0.085), (0.25, 0.055, 0.12), (0.25, 0.07, 0.12), (0.25, 0.075, 0.105), (0.25, 0.085, 0.10), (0.25, 0.10, 0.09),
           (0.25, 0.11, 0.07), (0.245, 0.09, 0.06), (0.215, 0.055, 0.058), (0.165, 0.03, 0.058), (0.135, 0.018, 0.056), (0.125, 0.012, 0.05),
           (0.105, 0.006, 0.04), (0.06, 0.0, 0.022)]
    rings = []
    for i, ((y, z), (W, B, th)) in enumerate(zip(path, par)):
        W *= 0.92
        a = Vector(path[max(i - 1, 0)]); b = Vector(path[min(i + 1, len(path) - 1)])
        t = (b - a).normalized(); n = Vector((t.y, -t.x))
        bw = min(0.07, W * 0.32); gap = min(0.04, W * 0.16)
        sec = [(-W, -th * 0.75), (-W, B * 0.7), (-W + 0.02, B), (-W + bw * 0.65, B), (-W + bw, B * 0.4), (-W + bw + gap, 0.0), (0.0, 0.0),
               (W - bw - gap, 0.0), (W - bw, B * 0.4), (W - bw * 0.65, B), (W - 0.02, B), (W, B * 0.7), (W, -th * 0.75),
               (W * 0.62, -th * 1.25), (-W * 0.62, -th * 1.25)]
        rings.append([(xc + s, y + S_OFF + n.x * h, seat_z(z + n.y * h)) for s, h in sec])
    with smooth(62.0):
        loft([SEAT] * 15, rings, (SEAT, SEAT))
    for dx in (-0.07, 0.0, 0.07):                       # pleats down the backrest
        obox(DASH, (xc + dx, -0.468 + S_OFF, seat_z(0.43)), (xc + dx, -0.573 + S_OFF, seat_z(0.76)), 0.006, 0.004, (0, 1, 0.3))
    # the runners under it
    for dx in (-0.16, 0.16):
        box(METAL, (xc + dx - 0.012, -0.55 + S_OFF, FLOOR), (xc + dx + 0.012, 0.10 + S_OFF, FLOOR + 0.03))


def blade(pts, h, d, ref_y):
    """A chrome bumper blade: an oval section (d out, h high) swept along pts; the section faces
    away from the line y = ref_y."""
    P = [Vector(p) for p in pts]; n = len(P)
    rings = []
    for i in range(n):
        t = (P[min(i + 1, n - 1)] - P[max(i - 1, 0)]); t.z = 0.0; t.normalize()
        o = Vector((t.y, -t.x, 0.0))
        if o.dot(Vector((P[i].x * 0.2, P[i].y - ref_y, 0.0))) < 0.0: o = -o
        rings.append([P[i] + o * (d * math.cos(TAU * k / 14)) + Vector((0, 0, h * math.sin(TAU * k / 14))) for k in range(14)])
    with smooth(60.0):
        loft(METAL, rings, (METAL, METAL))


def build_body():
    body = build_shell()
    # ---------------------------------------------------------------- the hull
    with smooth(38.0, 'box'):
        for g, P in tris_of(body): tri(g, P)
    hull = bounds(G)

    # ---------------------------------------------------------------- lamps
    for m in (IDN, MIR):
        with xf(m):
            ty = LAMPS['head_y']; r = HEAD_R
            with xf(T(HEAD_X, ty - 0.05, HEAD_Z) @ RX(rad(-90.0))):          # local z -> forward
                with smooth(50.0):
                    lathe(METAL, [(r + 0.004, 0.0), (r + 0.006, 0.050), (r + 0.017, 0.060), (r + 0.014, 0.068), (r + 0.003, 0.070)], 32)
                sealed_beam(r + 0.003, 0.036, 's_light_lens', 's_light', 32, 11)                # a sealed beam behind the pod's glass
                lathe(GLASS, [(r + 0.004, 0.062), (r * 0.75, 0.070), (r * 0.40, 0.074), (0.0, 0.075)], 32)
            # indicator on the apron, under the lamp
            iy = nose_y(0.45, 0.40)
            with xf(T(0.45, iy - 0.01, 0.40) @ RX(rad(-90.0))):
                lathe(METAL, [(0.034, 0.0), (0.034, 0.016), (0.030, 0.020)], 20)
                lathe('s_light_amber', [(0.030, 0.012), (0.020, 0.024), (0.0, 0.027)], 20)
            # tail lamp (a red ring round a brake centre) and indicator (amber) on the rear wing
            for z, r, g, ty in ((TAIL_Z, TAIL_R, 's_light_red', LAMPS['tail_y']), (TAILA_Z, TAILA_R, 's_light_amber', LAMPS['taila_y'])):
                with xf(T(TAIL_X, ty + 0.035, z) @ RX(rad(90.0))):           # local z -> rearward
                    lathe(METAL, [(r + 0.003, 0.0), (r + 0.004, 0.040), (r + 0.011, 0.046), (r + 0.008, 0.052), (r + 0.001, 0.053)], 28)
                    if g == 's_light_red':
                        lathe(g, [(r + 0.002, 0.030), (r * 0.75, 0.050), (r * 0.52, 0.0545)], 28)
                        lathe(METAL, [(r * 0.52, 0.0545), (r * 0.52, 0.0570), (r * 0.45, 0.0570)], 28)
                        lathe('s_light_brake', [(r * 0.45, 0.0570), (r * 0.26, 0.0592), (0.0, 0.0600)], 28)
                    else:
                        lathe(g, [(r + 0.002, 0.030), (r * 0.75, 0.050), (r * 0.40, 0.056), (0.0, 0.057)], 28)
    # one small reverse lamp on the tail panel, beside the number plate
    rvx, rvz = REV_AT
    with xf(T(rvx, tail_y(rvx, rvz) + 0.006, rvz) @ RX(rad(90.0))):          # local z -> rearward
        with smooth(50.0):
            lathe(METAL, [(0.024, 0.0), (0.030, 0.012), (0.031, 0.024), (0.028, 0.029), (0.024, 0.030)], 20)
        lathe('s_light_rev', [(0.024, 0.026), (0.016, 0.032), (0.0, 0.034)], 20)
    # the grille: bright surround, vertical bars
    g2 = LAMPS['grille']; nu, nv = len(g2), len(g2[0])
    rim_pts = [g2[i][0] for i in range(nu)] + [g2[nu - 1][j] for j in range(1, nv)] + [g2[i][nv - 1] for i in range(nu - 2, -1, -1)] + [g2[0][j] for j in range(nv - 2, 0, -1)]
    with smooth(70.0):
        pipe(METAL, [p + Vector((0, 0.004, 0)) for p in rim_pts], 0.013, 8, closed=True)
    for k in range(-6, 7):
        x = GR_A * k / 7.0
        hh = GR_B * math.sqrt(max(0.0, 1.0 - (x / GR_A) ** 2)) - 0.004
        if hh < 0.02: continue
        y = nose_y(x, GR_Z) - 0.03
        obox(METAL, (x, y, GR_Z - hh), (x, y, GR_Z + hh), 0.007, 0.028, (0, 1, 0), 0.002)
    obox(METAL, (-GR_A + 0.01, nose_y(0, GR_Z) - 0.045, GR_Z), (GR_A - 0.01, nose_y(0, GR_Z) - 0.045, GR_Z), 0.03, 0.006, (0, 0, 1))
    # bumpers with over-riders
    fz, rz = 0.30, 0.33
    xs = [-0.74 + 1.48 * i / 30 for i in range(31)]
    fp = [(x, nose_y(x, fz) + 0.045, fz + 0.012 * (x / 0.74) ** 2) for x in xs]
    blade(fp, 0.035, 0.022, 0.0)
    rp = [(x, tail_y(x, rz) - 0.045, rz + 0.012 * (x / 0.74) ** 2) for x in xs]
    blade(rp, 0.035, 0.022, 0.0)
    for sx in (-1, 1):
        x = sx * 0.30
        yf = nose_y(x, fz) + 0.06; yr = tail_y(x, rz) - 0.06
        with smooth(60.0):
            ball(METAL, (x, yf, fz + 0.04), 1.0, 12, 10, (0.026, 0.030, 0.105))
            ball(METAL, (x, yr, rz + 0.04), 1.0, 12, 10, (0.026, 0.030, 0.105))
        for y0, y1, z in ((nose_y(x, fz) - 0.10, yf - 0.02, fz), (tail_y(x, rz) + 0.10, yr + 0.02, rz)):   # brackets
            obox(DARK, (x, y0, z - 0.03), (x, y1, z - 0.03), 0.03, 0.02, (0, 0, 1))
    # blank number plates
    yb = nose_y(0.0, fz) + 0.07
    cbox(METAL, (-0.215, yb - 0.004, 0.205), (0.215, yb + 0.004, 0.300), 0.003)
    cbox(DARK, (-0.205, yb + 0.004, 0.213), (0.205, yb + 0.008, 0.292), 0.002)
    yr = tail_y(0.0, 0.48)
    cbox(METAL, (-0.215, yr - 0.012, 0.425), (0.215, yr + 0.004, 0.535), 0.003)
    cbox(DARK, (-0.205, yr - 0.016, 0.433), (0.205, yr - 0.012, 0.527), 0.002)
    cyl(METAL, (-0.04, yr - 0.01, 0.55), (0.04, yr - 0.01, 0.55), 0.012, 10)                 # the plate lamp's hood
    # exhaust tail pipe on the right
    cyl(METAL, (0.36, -1.80, 0.21), (0.36, tail_y(0.36, rz) - 0.06, 0.21), 0.024, 14, (False, False))
    with xf(T(0.36, tail_y(0.36, rz) - 0.06, 0.21) @ RX(rad(90.0))):
        lathe(DARK, [(0.024, 0.0), (0.019, 0.0), (0.0, -0.02)], 14)
    # bonnet: a bright strip down the middle, a wing mirror on each wing
    sp = [(0.0, y, top_z(0.0, y) + 0.003) for y in [0.74 + (1.90 - 0.74) * i / 24 for i in range(25)]]
    with smooth(70.0):
        pipe(METAL, sp, 0.006, 6)
    for sx in (-1, 1):
        my = 0.98; mx = sx * 0.70
        mz = top_z(mx, my)
        with smooth(60.0):
            pipe(METAL, [(mx, my, mz - 0.01), (mx, my - 0.01, mz + 0.07), (mx, my - 0.02, mz + 0.10)], 0.007, 8)
            ball(METAL, (mx, my - 0.025, mz + 0.13), 1.0, 16, 10, (0.050, 0.020, 0.040))
            ball(DARK, (mx, my - 0.044, mz + 0.13), 1.0, 16, 8, (0.044, 0.006, 0.034))
    # boot lid handle
    hy = -1.86; hz = top_z(0.0, hy)
    obox(METAL, (-0.07, hy, hz + 0.006), (0.07, hy, hz + 0.006), 0.022, 0.012, (0, -0.4, 1), 0.005)
    # door handles (small push buttons on the door top)
    for sx in (-1, 1):
        y = DOOR_Y0 + 0.18; x = side_x(y, 0.64)
        cbox(METAL, (sx * (x - 0.004), y - 0.06, 0.63), (sx * (x + 0.006), y + 0.06, 0.655), 0.006)

    # ---------------------------------------------------------------- windscreen in a bright frame
    def Bc(s):
        x = 0.60 * s; y = WS_Y0 - 0.04 * s * s
        return Vector((x, y, top_z(x, y) + 0.006))
    def Tc(s):
        return Vector((0.585 * s, WS_Y0 - 0.125 - 0.04 * s * s, WS_TOP - 0.015 * s * s))
    NS, NV = 16, 6
    GP = [[Bc(-1 + 2 * i / NS).lerp(Tc(-1 + 2 * i / NS), j / NV) for j in range(NV + 1)] for i in range(NS + 1)]
    with smooth(60.0):
        for i in range(NS):
            for j in range(NV):
                quad2(GLASS, GP[i][j], GP[i + 1][j], GP[i + 1][j + 1], GP[i][j + 1])
    with smooth(70.0):
        for i in (0, NS):
            pipe(METAL, [GP[i][0] - Vector((0, 0, 0.03))] + GP[i][1:], 0.012, 10)
            ball(METAL, GP[i][NV], 0.012, 10, 8)
        pipe(METAL, [GP[i][NV] for i in range(NS + 1)], 0.012, 10)
        pipe(RUBBER, [GP[i][0] for i in range(NS + 1)], 0.009, 8)
    for sx in (-1, 1):                                                 # the frame's feet
        p = GP[NS if sx > 0 else 0][0]
        cbox(METAL, (p.x - 0.014, p.y - 0.04, p.z - 0.02), (p.x + 0.014, p.y + 0.04, p.z + 0.012), 0.006)
    # the rear-view mirror on the top rail
    hm = GP[NS // 2][NV]
    cyl(METAL, hm, hm + Vector((0, -0.025, -0.05)), 0.006, 8)
    cbox(METAL, (-0.075, hm.y - 0.04, hm.z - 0.10), (0.075, hm.y - 0.025, hm.z - 0.045), 0.010)
    box(DARK, (-0.067, hm.y - 0.0415, hm.z - 0.094), (0.067, hm.y - 0.04, hm.z - 0.051), '+y')
    # one wiper per side, parked along the lower edge
    gn = (GP[NS // 2][1] - GP[NS // 2][0]).cross(Vector((1, 0, 0))).normalized()
    if gn.y > 0: gn = -gn
    for i0, i1 in ((2, 7), (9, 14)):
        wa = GP[i0][0].lerp(GP[i0][1], 0.35) + gn * 0.010; wb = GP[i1][0].lerp(GP[i1][1], 0.35) + gn * 0.010
        obox(RUBBER, wa, wb, 0.010, 0.010, gn)
        obox(METAL, wa + gn * 0.006, wb + gn * 0.006, 0.006, 0.004, gn)

    # ---------------------------------------------------------------- the cabin
    seat(-SEAT_X); seat(SEAT_X)
    # dashboard: one painted-over panel from door to door under the cowl
    D = TUB_Y1 - 0.56
    rings = []
    for i in range(15):
        x = -0.625 + 1.25 * i / 14
        zt = top_z(x, 0.575 + D) + 0.002
        prof = [(0.575, zt), (0.45, zt - 0.004), (0.385, zt - 0.02), (0.348, zt - 0.05), (0.340, 0.60), (0.355, 0.54), (0.40, 0.52), (0.575, 0.51)]
        rings.append([(x, y + D, z) for y, z in prof])
    with smooth(50.0):
        loft(DASH, rings, (DASH, DASH))
    fy = 0.336 + D                                                     # the dash face
    cbox(METAL, (-0.62, fy - 0.006, 0.735), (0.62, fy + 0.01, 0.745), 0.003)          # a bright rail along its top
    gauge(-0.42, fy, 0.665, 0.048, 110.0); gauge(-0.24, fy, 0.665, 0.048, 150.0)
    for x, nd in ((-0.10, 60.0), (-0.035, 130.0), (0.03, 200.0), (0.095, 260.0)):
        gauge(x, fy, 0.69, 0.024, nd)
    for x in (-0.115, -0.07, -0.025, 0.02, 0.065, 0.11):               # chrome toggles
        cyl(METAL, (x, fy + 0.002, 0.615), (x, fy - 0.008, 0.615), 0.009, 12, (False, True))
        cyl(METAL, (x, fy - 0.008, 0.615), (x, fy - 0.032, 0.606), 0.0032, 6)
        ball(METAL, (x, fy - 0.033, 0.6058), 0.0045, 8, 6)
    cbox(DASH, (0.20, fy - 0.012, 0.605), (0.52, fy + 0.002, 0.715), 0.008)          # the glovebox lid
    cyl(METAL, (0.36, fy - 0.012, 0.66), (0.36, fy - 0.024, 0.66), 0.008, 10, (False, True))
    # steering column
    t = rad(STEER_TILT)
    hub = Vector(STEER_HUB); A = Vector((0.0, -math.cos(t), math.sin(t)))   # the column's axis, toward the driver
    cyl(DASH, hub - A * 0.45, hub - A * 0.13, 0.024, 14)
    cyl(METAL, hub - A * 0.16, hub - A * 0.13, 0.028, 14)
    # transmission tunnel, gear lever, handbrake
    with xf(PX):
        prism(DASH, [(0.62, FLOOR), (0.62, 0.50), (0.30, 0.42), (-0.10, 0.36), (-0.75, 0.33), (-0.75, FLOOR)], -0.085, 0.085, 0.015)
    gl = Vector((0.0, 0.05, 0.37))
    cyl(METAL, gl, gl + Vector((0, -0.08, 0.20)), 0.007, 8)
    ball(DASH, gl + Vector((0, -0.08, 0.215)), 0.022, 12, 8)
    cyl(RUBBER, gl - Vector((0, 0, 0.01)), gl + Vector((0, -0.01, 0.03)), 0.035, 12, (False, True), 0.015)
    # door cards (on the door's inner wall, so they swing with it), padded rolls along the door tops
    for sx in (-1, 1):
        cbox(SEAT, (sx * 0.645, TUB_Y0 + 0.08, 0.34), (sx * 0.664, TUB_Y1 - 0.04, 0.68), 0.008)
        obox(METAL, (sx * 0.640, -0.45, 0.56), (sx * 0.640, -0.05, 0.56), 0.010, 0.012, (0, 0, 1), 0.003)
        roll = [(sx * 0.672, y, top_z(sx * 0.672, y) + 0.004) for y in [TUB_Y0 + 0.02 + (TUB_Y1 - 0.02 - TUB_Y0 - 0.02) * i / 20 for i in range(21)]]
        with smooth(70.0):
            pipe(SEAT, roll, 0.016, 8)
        box(RUBBER, (sx * 0.10, TUB_Y0 + 0.10, FLOOR), (sx * 0.47, 0.95, FLOOR + 0.006), '-z')
    # pedals, foot rest
    for x, z0, w in ((PEDAL_GAS[0], PEDAL_GAS[2] - 0.05, 0.05), (-0.33, 0.27, 0.07), (-0.43, 0.27, 0.07)):
        with xf(T(x, PEDAL_GAS[1], z0 + 0.05) @ RX(rad(-20.0))):
            cbox(METAL, (-w / 2, -0.008, -0.055), (w / 2, 0.004, 0.055), 0.003)
        cyl(METAL, (x, PEDAL_GAS[1], z0 + 0.06), (x, PEDAL_GAS[1] + 0.08, z0 + 0.16), 0.007, 6)
    cbox(METAL, (-0.48, 0.80, 0.22), (-0.44, 0.82, 0.32), 0.004)
    # the soft top, folded on the deck behind the seats
    rings = []
    yc, ry, rz = TUB_Y0 - 0.15, 0.13, 0.065
    for i in range(15):
        x = -0.68 + 1.36 * i / 14
        f = (1.0 - (abs(x) / 0.70) ** 6) ** 0.5
        zd = top_z(x, yc) - 0.01
        rings.append([(x, yc + ry * f * math.cos(TAU * k / 16), zd + rz * f * (1.0 + math.sin(TAU * k / 16))) for k in range(16)])
    with smooth(60.0):
        loft(CANVAS, rings, (CANVAS, CANVAS))
    for sx in (-1, 1):                                                 # its straps
        x = sx * 0.40; zd = top_z(x, yc) - 0.01
        pipe(DASH, [(x, yc + 1.005 * ry * math.cos(TAU * k / 16), zd + 1.005 * rz * (1.0 + math.sin(TAU * k / 16))) for k in range(16)], 0.008, 4, closed=True)
    return hull


# ================================================================== build, check, write
build_wheel(); WHEEL = take()
build_steering(); STEER = take()
HULL = build_body(); BODY = take()


def ntri(groups): return sum(len(v) for v in groups.values()) // 3

print('CAR body %d tris %s' % (ntri(BODY), {g: len(v) // 3 for g, v in sorted(BODY.items())}))
print('CAR wheel %d tris %s' % (ntri(WHEEL), {g: len(v) // 3 for g, v in sorted(WHEEL.items())}))
print('CAR steering %d tris %s' % (ntri(STEER), {g: len(v) // 3 for g, v in sorted(STEER.items())}))
wlo, whi = bounds(WHEEL)
for i in range(3): assert abs(wlo[i] + whi[i]) * 0.5 < 0.005, 'wheel not centred on the origin'
wr = max(math.hypot(p.y, p.z) for v in WHEEL.values() for p, _, _ in v)
assert abs(wr - WR) < 0.005, 'wheel radius %.4f' % wr
assert abs((whi.x - wlo.x) - WW) < 0.005, 'tyre width %.4f' % (whi.x - wlo.x)
slo, shi = bounds(STEER)
for i in (0, 2): assert abs(slo[i] + shi[i]) * 0.5 < 0.005, 'steering wheel not centred'
blo, bhi = HULL                                          # the hull alone
flo, fhi = bounds(BODY)
L_, W_, H_ = fhi.y - flo.y, bhi.x - blo.x, fhi.z
print('CAR hull L %.3f (with bumpers %.3f) W %.3f, overall height %.3f, clearance %.3f, full bounds %s %s' % (bhi.y - blo.y, L_, W_, H_, blo.z, tuple(flo), tuple(fhi)))
assert abs(L_ - 4.20) < 0.08, 'length %.3f' % L_
assert abs(W_ - 1.62) < 0.01, 'width %.3f' % W_
assert 1.20 <= H_ <= 1.24, 'height %.3f' % H_
assert 0.13 <= blo.z <= 0.17, 'ground clearance %.3f' % blo.z
NEED = {'body': ['s_paint', 's_paint_dark', 's_glass', 's_seat', 's_dash', 's_metal', 's_rubber', 's_light', 's_light_red',
                 's_light_amber', 's_gauge', 'j_seat', 's_light_lens', 's_light_brake', 's_light_rev'],
        'wheel': ['s_tyre', 's_rim', 's_brake', 's_metal'], 'steering': ['s_seat', 's_dash', 's_metal']}
for nm, grp in (('body', BODY), ('wheel', WHEEL), ('steering', STEER)):
    for g in NEED[nm]: assert len(grp.get(g, [])) >= 3, '%s: group %s is empty' % (nm, g)
    for g, v in grp.items(): assert len(v) >= 3 and g in GROUPS
    write_mesh(nm, grp)
assert ntri(BODY) <= 62000, 'body triangles %d' % ntri(BODY)
assert ntri(WHEEL) <= 8000, 'wheel triangles %d' % ntri(WHEEL)
assert ntri(STEER) <= 3000, 'steering triangles %d' % ntri(STEER)
# the door box: report what of the body lies inside it (it swings with the door)
ndoor = 0
for g, v in BODY.items():
    for i in range(0, len(v), 3):
        c = (v[i][0] + v[i + 1][0] + v[i + 2][0]) / 3.0
        if 0.30 < c.z < 2.4 and DOOR_Y0 < c.y < DOOR_Y1 and abs(c.x) > DOOR_X: ndoor += 1
print('CAR door box y %.2f..%.2f |x| > %.2f: %d triangles' % (DOOR_Y0, DOOR_Y1, DOOR_X, ndoor))

t_ = rad(STEER_TILT)


def cbx(lo, hi):
    return {'center': E(((lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2, (lo[2] + hi[2]) / 2)),
            'half_extents': [round((hi[0] - lo[0]) / 2, 4), round((hi[2] - lo[2]) / 2, 4), round((hi[1] - lo[1]) / 2, 4)]}

CB = 0.22                                                # the boxes' underside (the wheels are simulated on their own)
HY = LAMPS['head_y']; TY = LAMPS['tail_y']
INFO = {
    'comment': 'engine frame: +y up, front = -z, +x = right; metres. body.mesh origin = on the ground under the middle of the wheelbase',
    'wheel_radius': WR, 'wheel_width': WW, 'wheelbase': WB, 'track': TRACK,
    'wheel_mesh_axle_axis': [1, 0, 0],
    'wheel_mesh_outer_side': '+x (draw as is on the right, rotated 180 deg about y on the left)',
    'wheels': {'front_left': E((-WX, AXF, WR)), 'front_right': E((WX, AXF, WR)), 'rear_left': E((-WX, AXR, WR)), 'rear_right': E((WX, AXR, WR))},
    'seat_driver': E(EYE_L), 'seat_passenger': E(EYE_R),
    'hip_driver': E(HIP),
    'pedal_gas': E(PEDAL_GAS),
    'floor_y': FLOOR,
    'foot_rest': [-0.46, round(-(PEDAL_GAS[1] + 0.02), 4)],
    'seat_back_deg': SEAT_BACK,
    'legs': LEGS,
    'steering_hub': E(STEER_HUB),
    'steering_axis': [0.0, round(math.sin(t_), 5), round(math.cos(t_), 5)],
    'steering_tilt_deg': STEER_TILT,
    'steering_mesh_axis': [0, 0, 1],
    'steering_placement': 'spin about mesh +z, then rotate about +x by -steering_tilt_deg, then translate to steering_hub',
    'headlights': [E((-HEAD_X, HY + 0.02, HEAD_Z)), E((HEAD_X, HY + 0.02, HEAD_Z))],
    'tail_lights': [E((-TAIL_X, TY - 0.02, TAIL_Z)), E((TAIL_X, TY - 0.02, TAIL_Z))],
    'exit_left': E((-(HALFW + 1.0), HIP[1], 0.0)), 'exit_right': E((HALFW + 1.0, HIP[1], 0.0)),
    'bounds_min': E((flo.x, fhi.y, flo.z)), 'bounds_max': E((fhi.x, flo.y, fhi.z)),
    'bounds_note': 'bounds are of the whole body.mesh, mirrors and bumpers included; the hull alone is %.3f wide' % W_,
    'collision_boxes': [
        dict(name='nose', **cbx((-0.78, 1.60, CB), (0.78, fhi.y - 0.02, 0.62))),
        dict(name='bonnet', **cbx((-HALFW, TUB_Y1, CB), (HALFW, 1.60, 0.79))),
        dict(name='cabin', **cbx((-HALFW, TUB_Y0, CB), (HALFW, TUB_Y1, 0.72))),
        dict(name='tail', **cbx((-HALFW, flo.y + 0.02, CB + 0.04), (HALFW, TUB_Y0, 0.78))),
        dict(name='windscreen', **cbx((-0.60, WS_Y0 - 0.17, 0.78), (0.60, WS_Y0 + 0.02, WS_TOP + 0.012))),
    ],
}
with open(os.path.join(OUT, 'car.json'), 'w') as f:
    json.dump(INFO, f, indent=2)
    f.write('\n')
print('CAR written to', OUT)


# ================================================================== preview renders (ROADSTER_PREVIEW=1)
def preview():
    COLS = {'s_paint': (0.08, 0.22, 0.14), 's_paint_dark': (0.035, 0.035, 0.04), 's_carbon': (0.09, 0.09, 0.10), 's_glass': (0.55, 0.75, 0.85),
            's_rim': (0.70, 0.71, 0.72), 's_tyre': (0.03, 0.03, 0.03), 's_brake': (0.32, 0.31, 0.30), 's_caliper': (0.10, 0.10, 0.10),
            's_seat': (0.62, 0.40, 0.22), 's_dash': (0.06, 0.06, 0.065), 's_metal': (0.80, 0.80, 0.80), 's_rubber': (0.015, 0.015, 0.015),
            's_light': (1.0, 0.98, 0.88), 's_light_red': (0.85, 0.04, 0.03), 's_light_amber': (1.0, 0.55, 0.05), 's_gauge': (0.92, 0.90, 0.84),
            'j_seat': (0.55, 0.50, 0.40),
            's_light_lens': (0.86, 0.88, 0.90), 's_light_brake': (0.55, 0.0, 0.0), 's_light_rev': (0.95, 0.96, 1.0)}
    for ob in list(bpy.data.objects): bpy.data.objects.remove(ob)
    sc = bpy.context.scene
    mats = {}
    for g, c in COLS.items():
        m = bpy.data.materials.new('pv_' + g)
        m.diffuse_color = (c[0], c[1], c[2], 0.30 if g == 's_glass' else 1.0)
        m.roughness = 0.25 if g in ('s_paint', 's_glass', 's_rim', 's_metal') else 0.7
        m.metallic = 0.6 if g in ('s_rim', 's_metal') else 0.0
        mats[g] = m

    def add(name, groups, mat):
        for g, v in groups.items():
            me = bpy.data.meshes.new(name + '_' + g)
            me.from_pydata([tuple(p) for p, _, _ in v], [], [(i, i + 1, i + 2) for i in range(0, len(v), 3)])
            me.update()
            for p in me.polygons: p.use_smooth = True
            try: me.normals_split_custom_set_from_vertices([tuple(n) for _, n, _ in v])
            except Exception as e: print('CAR preview: no custom normals', e)
            me.materials.append(mats[g])
            ob = bpy.data.objects.new(name + '_' + g, me)
            ob.matrix_world = mat
            sc.collection.objects.link(ob)

    add('body', BODY, IDN)
    add('steer', STEER, T(*STEER_HUB) @ RX(-t_))
    for sx, y in ((1, AXF), (1, AXR), (-1, AXF), (-1, AXR)):
        add('wheel', WHEEL, T(sx * WX, y, WR) @ (IDN if sx > 0 else RZ(math.pi)))
    gm = bpy.data.meshes.new('ground')
    gm.from_pydata([(-12, -12, 0), (12, -12, 0), (12, 12, 0), (-12, 12, 0)], [], [(0, 1, 2, 3)])
    gmat = bpy.data.materials.new('ground'); gmat.diffuse_color = (0.55, 0.55, 0.52, 1.0); gm.materials.append(gmat)
    ground = bpy.data.objects.new('ground', gm); sc.collection.objects.link(ground)

    sc.render.engine = 'BLENDER_WORKBENCH'
    sc.render.resolution_x, sc.render.resolution_y = 1280, 720
    sc.render.image_settings.file_format = 'PNG'
    sh = sc.display.shading
    sh.light = 'STUDIO'; sh.color_type = 'MATERIAL'
    sh.show_backface_culling = True
    sh.show_cavity = True
    sh.show_shadows = False
    sh.show_specular_highlight = True
    sc.world = bpy.data.worlds.new('w'); sc.world.color = (0.75, 0.80, 0.86)
    cam = bpy.data.cameras.new('cam'); cob = bpy.data.objects.new('cam', cam)
    sc.collection.objects.link(cob); sc.camera = cob
    cam.clip_start = 0.03; cam.clip_end = 200.0
    eye = (HIP[0], HIP[1] + 0.10, HIP[2] + 0.70)          # the game's cockpit eye
    views = [('front34', (3.0, 4.4, 1.45), (0.0, 0.1, 0.50), 40.0, False),
             ('rear34', (-3.0, -4.4, 1.6), (0.0, -0.2, 0.50), 40.0, False),
             ('side', (7.0, 0.0, 0.75), (0.0, 0.0, 0.55), 38.0, False),
             ('top', (0.0, 0.0, 8.5), (0.0, 0.0, 0.5), 40.0, False),
             ('cabin', (-1.4, -1.7, 1.9), (-0.10, 0.25, 0.55), 32.0, False),
             ('front', (0.4, 5.6, 0.8), (0.0, 1.0, 0.45), 45.0, False),
             ('rear', (-0.4, -5.4, 0.9), (0.0, -1.0, 0.50), 45.0, False),
             ('wheel', (1.8, 2.15, 0.50), (0.65, 1.20, 0.33), 50.0, False),
             ('driver', eye, (-0.25, 2.5, 0.80), 16.0, False),
             ('under', (2.6, 2.6, -2.0), (0.0, 0.0, 0.4), 35.0, True)]
    if os.environ.get('ROADSTER_CAM'):                  # a throw-away view: x,y,z,lookx,looky,lookz,lens
        c = [float(a) for a in os.environ['ROADSTER_CAM'].split(',')]
        views.append(('debug', tuple(c[0:3]), tuple(c[3:6]), c[6], False))
    only = os.environ.get('ROADSTER_VIEWS')
    for name, pos, look, lens, hide_ground in views:
        if only and name not in only.split(','): continue
        cob.location = Vector(pos)
        d = Vector(look) - Vector(pos)
        cob.rotation_euler = d.to_track_quat('-Z', 'Y').to_euler()
        if name == 'top': cob.rotation_euler = (0.0, 0.0, rad(-90.0))
        cam.lens = lens
        ground.hide_render = hide_ground
        sc.render.filepath = os.path.join(OUT, 'preview_%s.png' % name)
        bpy.ops.render.render(write_still=True)
        print('CAR preview', sc.render.filepath)


if os.environ.get('ROADSTER_PREVIEW') == '1':
    preview()
