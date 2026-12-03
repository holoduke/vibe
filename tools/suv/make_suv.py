# Builds the suv - an original modern mid/large five-door SUV, tall and chunky - in Blender and
# exports it for the game (same pipeline and file formats as tools/pickup/make_pickup.py and
# tools/saloon/make_saloon.py):
#   "C:\Program Files\Blender Foundation\Blender 5.3\blender.exe" -b --python tools/suv/make_suv.py
# (set SUV_PREVIEW=1 to also render assets/suv/preview_*.png with back-face culling on;
#  SUV_VIEWS=front34,side limits the views)
# Output (assets/suv/):
#   body.mesh      everything except the four road wheels and the steering wheel.
#                  Origin: on the ground under the middle of the wheelbase.
#   wheel.mesh     ONE wheel (tyre, rim, brake disc, caliper), centred on the origin, axle along
#                  the engine's X axis. Its OUTER face looks toward +X: draw it as it is for the
#                  right-hand wheels, turned 180 degrees about Y for the left.
#   steering.mesh  the steering wheel alone. Origin: the centre of the rim's plane (its hub).
#                  In the file its rotation axis is the engine's +Z (0, 0, 1) - the side the
#                  driver is on - and it is NOT tilted. To place it: spin it about its own Z,
#                  then rotate about the engine's +X by -STEER_TILT degrees, then translate to
#                  "steering_hub".
#   car.json       the numbers the engine needs (same keys as assets/jeep/jeep.json, plus
#                  "hip_driver", "legs", and the feet: "pedal_gas", "floor_y", "foot_rest",
#                  "seat_back_deg").
# File format: "mesh <name> <triangles>", then per vertex: position, normal, uv (uv in metres).
#
# How the body is made: a coarse cage of cross-sections -> Catmull-Clark subdivision -> boolean
# cuts (wheel housings, the cabin and cargo area as one hollow, window openings, light
# pockets, panel gaps ...) -> triangles with normals smoothed below a crease angle. Everything else is
# put together from primitives. No badges, logos or lettering anywhere.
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
OUT = os.path.join(ROOT, 'assets', 'suv')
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


# ================================================================== the measures
WR, WW = 0.37, 0.255           # wheel radius, tyre width
WB, TRACK = 2.85, 1.66
AXF, AXR = WB / 2, -WB / 2     # axle lines (Y)
WX = TRACK / 2
HALFW = 0.95                   # half the hull's width (the arch cladding stands 0.025 proud of it)
Y_FRONT, Y_REAR = 2.31, -2.39    # the hull's ends (the skid plate and the spoiler stand proud): 4.75 m over all
Z_BASE = 0.26                  # the hull's underside
Z_ROOF = 1.73                  # the roof skin (the rails reach 1.78)
ARCH_A, ARCH_H, ARCH_P = 0.445, 0.44, 2.7      # wheel opening: half length, height over the axle, squareness
ARCH_IN = (0.48, 0.60)         # inner faces of the front / rear wheel housings (|x|)
FLOOR = 0.38                   # cabin floor
CARGO_FLOOR = 0.68             # the load floor behind the rear bench
SEAT_X = 0.42
SEAT_TOP = 0.65                # top of the front seat cushions
STEER_TILT = 25.0              # the column rises toward the driver at this angle from the horizontal
HIP = (-SEAT_X, -0.15, SEAT_TOP + 0.10)      # rear third of the cushion, 0.10 above it: 0.75 over the ground
STEER_HUB = (-SEAT_X, HIP[1] + 0.50, HIP[2] + 0.27)
EYE_L = (-SEAT_X, HIP[1], HIP[2] + 0.52)     # "seat_driver": the engine puts the hip 0.52 under it
EYE_R = (SEAT_X, HIP[1], HIP[2] + 0.52)
LEGS = 0.3                     # 0 = upright chair, 1 = low seat with the legs stretched forward
SEAT_BACK = 12.0               # how far the backrest leans (deg)
# the front doors are cut out of body.mesh by the game: |x| > SEAT_X + 0.30, Y from DOOR_R to DOOR_F
DOOR_F, DOOR_R = HIP[1] + 1.05, HIP[1] - 0.50       # 0.90, -0.65
PAINT, DARK, CARBON, METAL, RUBBER, GLASS, DASH, SEAT = 's_paint', 's_paint_dark', 's_carbon', 's_metal', 's_rubber', 's_glass', 's_dash', 's_seat'
GROUPS = ['s_paint', 's_paint_dark', 's_carbon', 's_glass', 's_rim', 's_tyre', 's_brake', 's_caliper', 's_seat', 's_dash', 's_metal',
          's_rubber', 's_light', 's_light_red', 's_light_amber', 's_gauge',
          's_light_lens', 's_light_drl', 's_light_brake', 's_light_rev']
GI = {g: i for i, g in enumerate(GROUPS)}
MAT = {g: bpy.data.materials.new(g) for g in GROUPS}
rad = math.radians


def slabmesh(g, grid, D, front, back):
    """A solid slab between grid + D * front (its face) and grid + D * back. `g` may be a
    function (i, j) -> group of the cell."""
    D = Vector(D); nu, nv = len(grid), len(grid[0])
    A = [[Vector(p) + D * front for p in row] for row in grid]
    B = [[Vector(p) + D * back for p in row] for row in grid]
    cen = sum((p for row in A for p in row), Vector((0, 0, 0))) / (nu * nv) + D * (back - front) * 0.5
    def gg(i, j): return g(i, j) if callable(g) else g
    for i in range(nu - 1):
        for j in range(nv - 1):
            a, b, c, d = A[i][j], A[i + 1][j], A[i + 1][j + 1], A[i][j + 1]
            quad_out(gg(i, j), a, b, c, d, (a + c) / 2 + D * (back - front))
            a, b, c, d = B[i][j], B[i + 1][j], B[i + 1][j + 1], B[i][j + 1]
            quad_out(gg(i, j), a, b, c, d, (a + c) / 2 - D * (back - front))
    for i in range(nu - 1):
        for j in (0, nv - 1):
            quad_out(gg(i, min(j, nv - 2)), A[i][j], A[i + 1][j], B[i + 1][j], B[i][j], cen)
    for j in range(nv - 1):
        for i in (0, nu - 1):
            quad_out(gg(min(i, nu - 2), j), A[i][j], A[i][j + 1], B[i][j + 1], B[i][j], cen)


def perimeter(grid):
    nu, nv = len(grid), len(grid[0])
    return ([grid[i][0] for i in range(nu)] + [grid[nu - 1][j] for j in range(1, nv)] +
            [grid[i][nv - 1] for i in range(nu - 2, -1, -1)] + [grid[0][j] for j in range(nv - 2, 0, -1)])


def patch(c00, c10, c11, c01, far, p=5.0):
    """Like bilin, with the corners rounded (the unit square is squeezed toward a superellipse)."""
    def fn(u, v):
        m = max(abs(u), abs(v))
        if p and m > 1e-9:
            r = (abs(u) ** p + abs(v) ** p) ** (1.0 / p)
            u, v = u * m / r, v * m / r
        s, t = (u + 1) / 2, (v + 1) / 2
        a = [lerp(lerp(c00[k], c10[k], s), lerp(c01[k], c11[k], s), t) for k in range(2)]
        a.insert(far[0], far[1])
        return a
    return fn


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
    if os.environ.get("SUV_DEBUG") == "1":
        for k, c in enumerate(CUTS):
            m = body.modifiers.new("cut", "BOOLEAN")
            m.operation = "DIFFERENCE"; m.object = c; m.solver = "EXACT"
            body = bake(body, name)
            xs = [v.co for v in body.data.vertices]
            print("CAR cut %d (%d verts in cutter, first %s): body %d polys, y %.2f..%.2f z %.2f..%.2f" % (k, len(c.data.vertices), tuple(round(a, 2) for a in c.data.vertices[0].co), len(body.data.polygons), min(p.y for p in xs), max(p.y for p in xs), min(p.z for p in xs), max(p.z for p in xs)))
    for c in ([] if os.environ.get("SUV_DEBUG") == "1" else CUTS):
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


# ================================================================== the wheel
def build_wheel():
    """In the frame of wheel.mesh: axle = X, outer face toward +X. A road tyre with a tall
    sidewall on a 20-inch two-tone rim: bright machined spoke faces, dark spoke sides and barrel."""
    k = WW / 0.28
    def RM(r): return r if r <= 0.262 else 0.262 + (r - 0.262) * (WR - 0.262) / (0.340 - 0.262)
    with xf(PX @ Matrix.Diagonal((1.0, 1.0, k, 1.0))):  # lathe axis (local z) -> X
        half = [(0.262, -0.128), (0.287, -0.139), (0.312, -0.140), (0.325, -0.134), (0.333, -0.120), (0.3355, -0.100), (0.340, -0.098),
                (0.340, -0.092), (0.3335, -0.090), (0.3335, -0.078), (0.340, -0.076),
                (0.340, -0.044), (0.3335, -0.042), (0.3335, -0.030), (0.340, -0.028), (0.340, -0.006), (0.3335, -0.004)]
        tyre = [(RM(r), x) for r, x in half + [(r, -x) for r, x in reversed(half)]]
        lathe('s_tyre', tyre, 48, uref=WR, sharp=0.80)
        # shoulder blocks between short cross grooves, on both shoulders
        N = 44
        for s in (1, -1):
            for i in range(N):
                a0 = TAU * (i + (0.5 if s < 0 else 0.0)) / N; da = TAU / N * 0.30
                def P(a, r, x): return Vector((RM(r) * math.cos(a), RM(r) * math.sin(a), s * x))
                A = [P(a0 - da, 0.340, 0.0985), P(a0 + da, 0.340, 0.0985), P(a0 + da, 0.3375, 0.119), P(a0 - da, 0.3375, 0.119)]
                Bq = [P(a0 - da, 0.3355, 0.0985), P(a0 + da, 0.3355, 0.0985), P(a0 + da, 0.3332, 0.119), P(a0 - da, 0.3332, 0.119)]
                C = [P(a0 - da, 0.3285, 0.1335), P(a0 + da, 0.3285, 0.1335)]
                ref = P(a0, 0.30, 0.10)
                u0, u1 = (a0 - da) * WR, (a0 + da) * WR
                quad_out('s_tyre', A[0], A[1], A[2], A[3], ref, [(u0, s * 0.097), (u1, s * 0.097), (u1, s * 0.118), (u0, s * 0.118)])
                quad_out('s_tyre', A[3], A[2], C[1], C[0], ref, [(u0, s * 0.118), (u1, s * 0.118), (u1, s * 0.131), (u0, s * 0.131)])
                for i0, i1 in ((0, 3), (1, 2)):
                    quad_out('s_tyre', A[i0], A[i1], Bq[i1], Bq[i0], P(a0, 0.3385, 0.11))
        # the rim: a bright outer lip, a dark barrel and inner flange
        lathe('s_rim', [(0.262, 0.118), (0.266, 0.128), (0.259, 0.132), (0.247, 0.128)], 48)
        lathe(DARK, [(0.247, 0.128), (0.242, 0.110), (0.236, -0.110), (0.247, -0.128), (0.259, -0.132), (0.266, -0.128), (0.262, -0.118)], 48)
        # five split spokes (ten arms): machined faces, dark sides
        SP = [(0.050, 0.022, 0.080, 0.036), (0.085, 0.017, 0.083, 0.032), (0.125, 0.0135, 0.089, 0.028), (0.165, 0.0125, 0.097, 0.026),
              (0.205, 0.0135, 0.106, 0.026), (0.232, 0.018, 0.113, 0.028), (0.250, 0.028, 0.118, 0.030)]
        gs = ['s_rim', 's_rim', 's_rim', DARK, DARK, DARK]
        with smooth(50.0):
            for i in range(5):
                for da in (-10.0, 10.0):
                    rings = []
                    for r, hw, zf, th in SP:
                        a = TAU * (i + 0.25) / 5 + rad(da) * (0.25 + 0.75 * (r - 0.05) / 0.20)
                        er = Vector((math.cos(a), math.sin(a), 0)); et = Vector((-math.sin(a), math.cos(a), 0)); ez = Vector((0, 0, 1))
                        c = er * r
                        rings.append([c - et * hw + ez * (zf - 0.010), c - et * hw * 0.5 + ez * zf, c + et * hw * 0.5 + ez * zf,
                                      c + et * hw + ez * (zf - 0.010), c + et * hw * 0.8 + ez * (zf - th), c - et * hw * 0.8 + ez * (zf - th)])
                    loft(gs, rings)
        # hub, centre cap (blank), wheel nuts
        lathe(DARK, [(0.070, 0.046), (0.070, 0.082), (0.062, 0.091)], 30)
        lathe('s_rim', [(0.062, 0.091), (0.030, 0.095), (0.0, 0.0955)], 30)
        lathe('s_metal', [(0.030, 0.095), (0.027, 0.099), (0.0, 0.100)], 20)
        for i in range(5):
            a = TAU * (i + 0.75) / 5
            c = Vector((0.047 * math.cos(a), 0.047 * math.sin(a), 0.090))
            cyl('s_metal', c, c + Vector((0, 0, 0.012)), 0.0085, 6, (False, True))
        # brake: disc with its bell, caliper on top
        lathe('s_brake', [(0.085, 0.008), (0.210, 0.008), (0.210, 0.038), (0.085, 0.038)], 40)
        lathe('s_metal', [(0.0, -0.085), (0.050, -0.085), (0.050, -0.020), (0.092, -0.020), (0.092, 0.046), (0.070, 0.046)], 24)
        arc = [(r * math.cos(rad(a)), r * math.sin(rad(a))) for r, aa in ((0.228, range(58, 123, 8)), (0.135, range(122, 57, -8))) for a in aa]
        prism('s_caliper', arc, -0.014, 0.056, 0.007)
        for a in (72.0, 90.0, 108.0):                    # the pistons' bosses
            c = Vector((0.180 * math.cos(rad(a)), 0.180 * math.sin(rad(a)), 0.056))
            cyl('s_caliper', c, c + Vector((0, 0, 0.004)), 0.017, 10, (False, True))


# ================================================================== the steering wheel
def build_steering():
    """In the frame of steering.mesh after RX(90): axis = Blender -Y = engine +Z."""
    with xf(RX(rad(90.0))):                             # local z (toward the driver) -> Blender -Y
        R = 0.185
        with smooth(60.0):
            pipe('s_dash', [(R * math.cos(TAU * i / 40), R * math.sin(TAU * i / 40), 0.0) for i in range(40)], 0.0165, 10, closed=True)
        for a, w in ((5.0, 0.044), (175.0, 0.044), (270.0, 0.036)):
            c, s = math.cos(rad(a)), math.sin(rad(a))
            obox('s_carbon', (0.045 * c, 0.045 * s - 0.006, -0.026), (0.178 * c, 0.178 * s, -0.003), w, 0.014, (0, 0, 1), 0.004)
        lathe('s_dash', [(0.070, -0.055), (0.072, -0.028), (0.064, -0.014), (0.034, -0.007), (0.0, -0.006)], 24)
        lathe('s_carbon', [(0.036, -0.110), (0.042, -0.055), (0.070, -0.055)], 20)
        lathe('s_metal', [(0.022, -0.0085), (0.019, -0.0045), (0.0, -0.004)], 16)          # a plain boss, no badge
        for sx in (-1, 1):                                                                  # thumb switches
            cyl('s_metal', (sx * 0.098, 0.004, -0.012), (sx * 0.098, 0.004, -0.004), 0.009, 10, (False, True))
            cyl('s_metal', (sx * 0.126, 0.006, -0.008), (sx * 0.126, 0.006, -0.0005), 0.007, 10, (False, True))


# ================================================================== the body shell
NR = 22                         # points per cross-section (12 on a half, centre points shared)
K = {}                          # things measured on the hull that the fittings need


def make_shell():
    def R(y, w, zb, zc, zs, ins, U, sw=0.0):
        half = [(0.0, zb), (0.55 * w, zb), (w - 0.07, zb), (w - 0.012, zb + 0.05), (w - 0.004, zc), (w, 0.5 * (zc + zs) + 0.05),
                (w - 0.004, zs - 0.05), (w - ins, zs)] + list(U)
        return [y, sw, w, half]
    def bon(w, ins, zt, c): return [(w - ins - 0.08, zt), (0.60 * w, zt + c), (0.30 * w, zt + 1.6 * c), (0.0, zt + 1.8 * c)]
    def gh(w, zs, zt, zr): return [(w - 0.105, zs + 0.24), (w - 0.17, zt), (0.44, zr - 0.012), (0.0, zr)]
    def mixr(a, b, t):
        return [lerp(a[0], b[0], t), lerp(a[1], b[1], t), lerp(a[2], b[2], t), [(lerp(p[0], q[0], t), lerp(p[1], q[1], t)) for p, q in zip(a[3], b[3])]]
    F0 = R(2.325, 0.82, 0.36, 0.64, 1.02, 0.04, bon(0.82, 0.04, 1.055, 0.004))
    F1 = R(2.27, 0.92, 0.30, 0.62, 1.05, 0.04, bon(0.92, 0.04, 1.085, 0.008))
    F2 = R(2.08, 0.95, 0.27, 0.60, 1.08, 0.04, bon(0.95, 0.04, 1.105, 0.012))
    F3 = R(1.50, 0.955, 0.26, 0.56, 1.11, 0.04, bon(0.955, 0.04, 1.13, 0.014))
    F4 = R(1.12, 0.955, 0.26, 0.55, 1.14, 0.04, bon(0.955, 0.04, 1.155, 0.014))
    C0 = R(1.03, 0.955, 0.26, 0.55, 1.15, 0.04, [(0.875, 1.165), (0.80, 1.17), (0.44, 1.18), (0.0, 1.185)])
    C1 = R(0.36, 0.95, 0.26, 0.55, 1.165, 0.03, gh(0.95, 1.165, 1.665, 1.715))
    C2 = R(-0.40, 0.95, 0.26, 0.55, 1.175, 0.03, gh(0.95, 1.175, 1.67, 1.72))
    C3 = R(-1.30, 0.95, 0.26, 0.55, 1.185, 0.03, gh(0.95, 1.185, 1.665, 1.715))
    C4 = R(-1.95, 0.945, 0.27, 0.56, 1.19, 0.03, gh(0.945, 1.19, 1.65, 1.70))
    R0 = R(-2.30, 0.935, 0.31, 0.60, 1.18, 0.035, gh(0.935, 1.18, 1.625, 1.675))
    R1 = R(-2.425, 0.90, 0.35, 0.64, 1.16, 0.04, gh(0.90, 1.16, 1.585, 1.635), 0.015)
    RG = [F0, F1, F2, F3, F4, C0, mixr(C0, C1, 0.1), mixr(C0, C1, 0.9), C1, C2, C3, C4, mixr(C4, R0, 0.6), R0, R1]
    CAB = range(5, 14)
    verts = []; faces = []; fm = []
    for y, sw, w, half in RG:
        ring = [(x, y - sw * (x / w) ** 2, z) for x, z in half] + [(-half[j][0], y - sw * (half[j][0] / w) ** 2, half[j][1]) for j in range(10, 0, -1)]
        assert len(ring) == NR
        verts += ring
    def gm(k):
        kk = k if k < 11 else NR - 1 - k
        return DARK if kk <= 3 else PAINT                # the lower body all round: dark cladding
    for i in range(len(RG) - 1):
        for k in range(NR):
            a, b = i * NR + k, i * NR + (k + 1) % NR
            faces.append((a, b, b + NR, a + NR)); fm.append(gm(k))
    for base in (0, (len(RG) - 1) * NR):                 # the end faces, as strips from side to side
        for j in range(1, 10):
            faces.append((base + j, base + j + 1, base + NR - (j + 1), base + NR - j)); fm.append(DARK if j <= 3 else PAINT)
        faces.append((base, base + 1, base + NR - 1)); fm.append(DARK)
        faces.append((base + 11, base + 12, base + 10)); fm.append(PAINT)
    ob = new_obj('shell', verts, faces, fm)
    me = ob.data
    try:                                                 # edge creases keep the feature lines from washing out
        att = me.attributes.get('crease_edge') or me.attributes.new('crease_edge', 'FLOAT', 'EDGE')
        last = len(RG) - 1
        for e in me.edges:
            (ia, ka), (ib, kb) = divmod(e.vertices[0], NR), divmod(e.vertices[1], NR)
            cr = 0.0
            if ka == kb:
                k = min(ka, NR - ka)
                if k == 7: cr = 0.55
                elif k == 9 and ia in CAB and ib in CAB: cr = 0.6
                elif k == 4: cr = 0.45
            elif ia == ib:
                if ia == 0: cr = 0.7
                elif ia == 5 and min(ka, NR - ka) >= 8 and min(kb, NR - kb) >= 8: cr = 0.5
                elif ia == last: cr = 0.7
            att.data[e.index].value = cr
    except Exception as ex:
        print('CAR no creases:', ex)
    m = ob.modifiers.new('ss', 'SUBSURF'); m.levels = 2; m.render_levels = 2
    ob = bake(ob, 'shell1')
    me = ob.data
    wmax = max(abs(v.co.x) for v in me.vertices)
    y0 = min(v.co.y for v in me.vertices); y1 = max(v.co.y for v in me.vertices)
    z0 = min(v.co.z for v in me.vertices); z1 = max(v.co.z for v in me.vertices)
    print('CAR raw shell: half width %.3f, y %.3f..%.3f, z %.3f..%.3f' % (wmax, y0, y1, z0, z1))
    for v in me.vertices:
        v.co.x *= HALFW / wmax
        v.co.y = Y_REAR + (v.co.y - y0) * (Y_FRONT - Y_REAR) / (y1 - y0)
        v.co.z = Z_BASE + (v.co.z - z0) * (Z_ROOF - Z_BASE) / (z1 - z0)
    me.update()
    return ob


def tris_of(ob):
    me = ob.data
    me.calc_loop_triangles()
    for lt in me.loop_triangles:
        yield GROUPS[lt.material_index], [me.vertices[i].co.copy() for i in lt.vertices]


def arch_outline(yc, n=40):
    out = []
    for i in range(n + 1):
        th = math.pi * i / n; c, s = math.cos(th), math.sin(th)
        out.append((yc + ARCH_A * math.copysign(abs(c) ** (2.0 / ARCH_P), c), WR + ARCH_H * abs(s) ** (2.0 / ARCH_P)))
    return out


def box_cutter(lo, hi, g, mirror=False, bevel=0.0):
    x0, y0, z0 = lo; x1, y1, z1 = hi
    V = [(x0, y0, z0), (x1, y0, z0), (x1, y1, z0), (x0, y1, z0), (x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1)]
    F = [(0, 1, 2, 3), (4, 7, 6, 5), (0, 4, 5, 1), (1, 5, 6, 2), (2, 6, 7, 3), (3, 7, 4, 0)]
    cutter(V, F, g, mirror, bevel)


def S(y, z): return Vector((side_x(y, z), y, z))         # a point on the right flank
def Tp(x, y): return Vector((x, y, top_z(x, y)))         # a point on the top
def Bk(x, z): return Vector((x, tail_y(x, z), z))        # a point on the tail


def build_shell():
    """The subdivided hull with every opening cut into it; fills BVH (the uncut surface)."""
    global BVH
    body = make_shell()
    BVH = bvh_of(body.data)
    K['ty'] = max(tail_y(0.0, z) for z in (0.6, 0.8, 1.0, 1.2, 1.4, 1.6))     # the most forward point of the tail
    K['ny'] = nose_y(0.0, 0.80)
    print('CAR hull: tail %.3f, nose %.3f, roof %.3f, bonnet %.3f / %.3f, belt half widths %.3f %.3f, cowl %.3f' %
          (K['ty'], K['ny'], top_z(0, -0.3), top_z(0, 2.1), top_z(0, 1.2), side_x(0.3, 1.0), side_x(0.3, 1.5), top_z(0, 1.0)))
    # wheel housings
    for yc, xin in ((AXF, ARCH_IN[0]), (AXR, ARCH_IN[1])):
        out = [(yc + ARCH_A, -0.2)] + arch_outline(yc) + [(yc - ARCH_A, -0.2)]
        m = len(out); V = []
        for x in (xin, 1.4): V += [(x, y, z) for y, z in out]
        F = [(i, (i + 1) % m, m + (i + 1) % m, m + i) for i in range(m)] + [tuple(range(m)), tuple(range(m, 2 * m))]
        cutter(V, F, DARK, True)
    # the cabin and the cargo area: one hollow that keeps 4..6 cm of skin
    K['cavb'] = K['ty'] + 0.06
    ys = [0.95, 0.82, 0.68, 0.54, 0.38, 0.20, 0.0, -0.4, -0.8, -1.2, -1.6, -1.9, -2.1, K['cavb']]
    V = []; n = 0
    for y in ys:
        zt = top_z(0.0, y) - 0.03
        half = []
        for z in (0.52, 0.80, 1.06):
            half.append((side_x(y, z) - 0.06, z))
        for t in (0.25, 0.55, 0.80, 0.94):
            z = lerp(1.12, zt, t)
            x = side_x(y, z) - 0.06
            half.append((x, min(z, top_z(x, y) - 0.03)))
        xl = half[-1][0]
        for f in (0.66, 0.33):
            half.append((xl * f, top_z(xl * f, y) - 0.03))
        half = [(half[0][0] - 0.03, FLOOR)] + half
        ring = [(0.0, FLOOR)] + half + [(0.0, zt)] + [(-x, z) for x, z in reversed(half)]
        n = len(ring)
        V += [(x, y, z) for x, z in ring]
    F = []
    for i in range(len(ys) - 1):
        for k in range(n):
            a, b = i * n + k, i * n + (k + 1) % n
            F.append((a, b, b + n, a + n))
    F += [tuple(range(n)), tuple(range((len(ys) - 1) * n, len(ys) * n))]
    cutter(V, F, CARBON)
    K['cav_hw'] = side_x(0.75, 1.05) - 0.06
    K['cav_hwr'] = side_x(-1.9, 0.9) - 0.06
    # grille, lower intake, headlight and tail light pockets
    g2 = cast_grid(patch((-0.50, 0.60), (0.50, 0.60), (0.53, 0.985), (-0.53, 0.985), (1, 4.0), 7.0), 13, 7, (0, -1, 0))
    slab(g2, (0, 1, 0), 0.06, 0.05, DARK, DARK)
    K['grille'] = g2
    g2 = cast_grid(patch((-0.46, 0.40), (0.46, 0.40), (0.50, 0.50), (-0.50, 0.50), (1, 4.0)), 9, 3, (0, -1, 0))
    slab(g2, (0, 1, 0), 0.06, 0.04, DARK, DARK)
    K['intake'] = g2
    g2 = cast_grid(patch((0.56, 0.912), (0.89, 0.928), (0.88, 1.012), (0.57, 1.012), (1, 4.0), 6.0), 9, 4, (0, -1, 0))
    slab(g2, (0, 1, 0), 0.10, 0.06, DARK, DARK, True)
    K['head'] = g2
    g2 = cast_grid(patch((0.745, 0.94), (0.885, 0.94), (0.785, 1.42), (0.725, 1.42), (1, -4.0), 8.0), 4, 10, (0, 1, 0))
    slab(g2, (0, -1, 0), 0.06, 0.03, DARK, DARK, True)
    K['tail'] = g2
    # glazing: windscreen, front and rear door windows, quarter windows, the tailgate's screen
    g2 = cast_grid(patch((-0.735, 1.00), (0.735, 1.00), (0.69, 0.43), (-0.69, 0.43), (2, 3.0)), 13, 7, (0, 0, -1))
    slab(g2, (0, 0, 1), 0.06, 0.10, RUBBER, RUBBER)
    K['ws'] = g2
    g2 = cast_grid(patch((0.80, 1.225), (-0.58, 1.235), (-0.58, 1.595), (0.37, 1.60), (0, 3.0)), 9, 6, (-1, 0, 0))
    slab(g2, (1, 0, 0), 0.06, 0.10, RUBBER, RUBBER, True)
    K['wf'] = g2
    g2 = cast_grid(patch((-0.73, 1.24), (-1.42, 1.245), (-1.42, 1.595), (-0.73, 1.595), (0, 3.0)), 8, 6, (-1, 0, 0))
    slab(g2, (1, 0, 0), 0.06, 0.10, RUBBER, RUBBER, True)
    K['wr'] = g2
    g2 = cast_grid(patch((-1.55, 1.25), (-2.02, 1.255), (-1.94, 1.58), (-1.55, 1.585), (0, 3.0), 4.0), 6, 5, (-1, 0, 0))
    slab(g2, (1, 0, 0), 0.06, 0.10, RUBBER, RUBBER, True)
    K['wq'] = g2
    g2 = cast_grid(patch((-0.64, 1.23), (0.64, 1.23), (0.61, 1.535), (-0.61, 1.535), (1, -4.0), 3.5), 9, 5, (0, 1, 0))
    slab(g2, (0, -1, 0), 0.05, 0.11, RUBBER, RUBBER)
    K['rs'] = g2
    # panel gaps: doors, bonnet, tailgate, fuel flap
    zd = 0.40                                             # the doors' lower edge, over the sill cladding
    groove([S(DOOR_F, zd), S(DOOR_F, 1.15), S(0.40, 1.625), S(0.30, 1.645), S(DOOR_R, 1.648), S(DOOR_R, zd)], True, mirror=True, radius=0.05)
    groove([S(DOOR_R, 1.648), S(-1.45, 1.64), S(-1.50, 1.22), S(-1.50, 0.95), S(-0.93, 0.93), S(-0.87, zd), S(DOOR_R, zd)], False, mirror=True, radius=0.05)
    ny = K['ny']
    groove([Tp(-0.86, 1.10), Tp(-0.86, ny - 0.10), Tp(-0.70, ny - 0.05), Tp(0.70, ny - 0.05), Tp(0.86, ny - 0.10), Tp(0.86, 1.10)], False, radius=0.07)
    groove([Bk(-0.73, 0.62), Bk(0.73, 0.62), Bk(0.715, 1.40), Bk(0.66, 1.585), Bk(-0.66, 1.585), Bk(-0.715, 1.40)], True, radius=0.06)
    fp = [S(-2.03, 1.11), S(-2.18, 1.11), S(-2.18, 0.97), S(-2.03, 0.97)]
    groove([(-p.x, p.y, p.z) for p in fp], True, radius=0.035)
    body = apply_cuts(body, 'shell3')
    return body


# ================================================================== the body
def gauge(x, y, z, r, needle_deg):
    with xf(T(x, y, z) @ RX(rad(90.0))):                # local z -> toward the driver (-Y)
        lathe(METAL, [(r + 0.006, 0.0), (r + 0.006, 0.008), (r, 0.010)], 24)
        lathe('s_gauge', [(r, 0.005), (0.0, 0.005)], 24)
        for i in range(11):
            a = rad(225.0 - 270.0 * i / 10)
            c, s = math.cos(a), math.sin(a)
            obox(DASH, (r * 0.76 * c, r * 0.76 * s, 0.0055), (r * 0.94 * c, r * 0.94 * s, 0.0055), r * 0.06, 0.001)
        a = rad(needle_deg)
        obox('s_light_red', (0, 0, 0.0065), (r * 0.82 * math.cos(a), r * 0.82 * math.sin(a), 0.0065), r * 0.06, 0.0015)
        cyl(DASH, (0, 0, 0.005), (0, 0, 0.009), r * 0.14, 10, (False, True))


def vent(x, y, z, r=0.04):
    with xf(T(x, y, z) @ RX(rad(90.0))):
        lathe(METAL, [(r + 0.006, 0.0), (r + 0.006, 0.010), (r, 0.012), (r - 0.004, 0.004)], 20)
        lathe(CARBON, [(r - 0.004, 0.004), (0.0, 0.004)], 20)
        for dz in (-0.5, 0.0, 0.5):
            hw = r * math.sqrt(1.0 - dz * dz) * 0.92
            box(DASH, (-hw, dz * r - 0.003, 0.004), (hw, dz * r + 0.003, 0.009), '-z')


def seat(xc, path, par):
    rings = []
    for i, ((y, z), (W, B, th)) in enumerate(zip(path, par)):
        a = Vector(path[max(i - 1, 0)]); b = Vector(path[min(i + 1, len(path) - 1)])
        t = (b - a).normalized(); n = Vector((t.y, -t.x))
        bw = min(0.07, W * 0.32); gap = min(0.04, W * 0.16)
        hs = [(-W + 0.035, -th), (-W, -th * 0.5), (-W, B * 0.55), (-W + 0.02, B), (-W + bw * 0.65, B), (-W + bw, B * 0.4), (-W + bw + gap, 0.0)]
        sec = hs + [(0.0, 0.0)] + [(-s, h) for s, h in reversed(hs)]
        rings.append([(xc + s, y + n.x * h, z + n.y * h) for s, h in sec])
    gs = [SEAT] * 14 + [CARBON]
    with smooth(62.0):
        loft(gs, rings, (SEAT, SEAT))


def build_body():
    body = build_shell()
    # ---------------------------------------------------------------- the hull
    with smooth(38.0, 'box'):
        for g, P in tris_of(body): tri(g, P)
    ty = K['ty']; ny = K['ny']; cavb = K['cavb']
    V3 = Vector

    # ---------------------------------------------------------------- wheel arch cladding (thick, dark)
    for yc, zlf, zlr in ((AXF, 0.42, 0.42), (AXR, 0.42, 0.44)):
        zlow = min(zlf, zlr)
        O = [(y, max(z, zlf if y > yc else zlr)) for y, z in arch_outline(yc, 30)]
        O = [(O[0][0], zlf)] + O + [(O[-1][0], zlr)]
        pts = [Vector(O[0])]
        for p in O[1:]:
            if (Vector(p) - pts[-1]).length > 0.006: pts.append(Vector(p))
        secs = []
        for i, p in enumerate(pts):
            a = pts[max(i - 1, 0)]; b = pts[min(i + 1, len(pts) - 1)]
            t = (b - a).normalized(); nn = Vector((-t.y, t.x))
            if nn.dot(p - Vector((yc, WR + 0.1))) < 0.0: nn = -nn
            if p.y < WR + 0.02 and abs(nn.y) < 0.9: nn = Vector((math.copysign(1.0, p.x - yc), 0.0))
            q = p + nn * 0.04
            xs = side_x(q.x, max(q.y, zlow + 0.12))
            def P3(dx, dn): return Vector((xs + dx, p.x + nn.x * dn, p.y + nn.y * dn))
            secs.append([P3(-0.035, 0.0), P3(0.025, 0.0), P3(0.025, 0.066), P3(-0.004, 0.09)])
        for m in (IDN, MIR):
            with xf(m):
                with smooth(50.0, 'box'):
                    for i in range(len(secs) - 1):
                        A, B = secs[i], secs[i + 1]
                        ref = (A[0] + A[3] + B[0] + B[3]) / 4.0 + Vector((-0.02, 0, 0))
                        for k in range(3): quad_out(DARK, A[k], A[k + 1], B[k + 1], B[k], ref)
                for sec in (secs[0], secs[-1]):                                     # close the ends (they look down)
                    quad(DARK, sec[0], sec[1], sec[2], sec[3], [(0, 0, -1)] * 4)
    # the sill cladding between the arches: the front door's piece apart, so it swings with the door
    for m in (IDN, MIR):
        with xf(m):
            for y0, y1 in ((DOOR_R + 0.006, DOOR_F - 0.006), (AXR + ARCH_A + 0.10, DOOR_R - 0.006)):
                xs = side_x((y0 + y1) / 2, 0.40)
                with smooth(50.0, 'box'):
                    with xf(PY):
                        prism(DARK, [(xs - 0.05, 0.27), (xs + 0.012, 0.27), (xs + 0.026, 0.33), (xs + 0.022, 0.42), (xs - 0.01, 0.45)], y0, y1, 0.008)
    # the skin under the floor that sets the ground clearance
    box(DARK, (-0.55, -0.90, 0.22), (0.55, 0.90, Z_BASE + 0.02), '+z')
    hull = bounds(G)

    # ---------------------------------------------------------------- glazing
    def glass(grid, D, mir):
        D = Vector(D)
        for m in ((IDN, MIR) if mir else (IDN,)):
            with xf(m):
                with smooth(60.0):
                    for i in range(len(grid) - 1):
                        for j in range(len(grid[0]) - 1):
                            quad2(GLASS, *[p - D * 0.012 for p in (grid[i][j], grid[i + 1][j], grid[i + 1][j + 1], grid[i][j + 1])])
                with smooth(70.0):
                    pipe(RUBBER, [p - D * 0.003 for p in perimeter(grid)], 0.008, 5, closed=True)
    glass(K['ws'], (0, 0, 1), False)
    glass(K['wf'], (1, 0, 0), True)
    glass(K['wr'], (1, 0, 0), True)
    glass(K['wq'], (1, 0, 0), True)
    glass(K['rs'], (0, -1, 0), False)
    # the blacked-out B and C pillars between the side windows
    for ya, yb in ((-0.575, -0.735), (-1.415, -1.555)):
        bp = cast_grid(bilin((ya, 1.235), (yb, 1.24), (yb, 1.60), (ya, 1.60), (0, 3.0)), 2, 5, (-1, 0, 0))
        for m in (IDN, MIR):
            with xf(m):
                with smooth(60.0): slabmesh(DARK, bp, (1, 0, 0), 0.003, -0.01)
    # the dark cowl panel between bonnet and screen
    cw = [[Tp(-0.82 + 0.205 * i, y) for y in (1.095, 1.055, 1.015)] for i in range(9)]
    with smooth(60.0): slabmesh(DARK, cw, (0, 0, 1), 0.005, -0.02)
    # wipers, parked on the lower edge of the screen
    GP = K['ws']; NS = len(GP) - 1
    gn = (GP[NS // 2][2] - GP[NS // 2][1]).cross(Vector((1, 0, 0))).normalized()
    if gn.z < 0: gn = -gn
    for i0, i1, ip in ((2, 6, 6), (7, 11, 11)):
        wa = GP[i0][1].lerp(GP[i0][2], 0.1) + gn * 0.016; wb = GP[i1][1].lerp(GP[i1][2], 0.1) + gn * 0.016
        obox(RUBBER, wa, wb, 0.016, 0.014, gn)
        piv = GP[ip][0] + gn * 0.014 + Vector((0.05, 0.035, -0.01))
        cyl(METAL, piv - gn * 0.03, piv + gn * 0.012, 0.013, 10)
        obox(RUBBER, piv + gn * 0.010, (wa + wb) / 2 + gn * 0.010, 0.014, 0.006, gn)
    # the rear wiper, parked along the bottom of the tailgate's screen
    RS = K['rs']; nr = len(RS)
    rn = Vector((0, -1, 0))
    piv = RS[nr // 2][0] + Vector((0, -0.016, 0.03))
    cyl(DARK, piv + Vector((0, 0.03, 0)), piv - Vector((0, 0.012, 0)), 0.018, 10)
    obox(RUBBER, piv - Vector((0, 0.014, 0)), RS[1][1] + Vector((0, -0.026, 0.0)), 0.016, 0.012, rn)
    obox(RUBBER, RS[2][1] + Vector((0, -0.018, -0.01)), RS[nr // 2 - 1][1] + Vector((0, -0.018, -0.02)), 0.014, 0.014, rn)

    # ---------------------------------------------------------------- front: grille, lamps, skid plate
    gr = K['grille']; nu, nv = len(gr), len(gr[0])
    back = Vector((0, -0.022, 0))
    with smooth(60.0):
        pipe(METAL, [p + Vector((0, 0.002, 0)) for p in perimeter(gr)], 0.014, 6, closed=True)       # the bright surround
    for j in range(1, nv - 1):                                                                       # a mesh: dark bars across ...
        for i in range(nu - 1):
            a, b = gr[i][j] + back, gr[i + 1][j] + back
            a = Vector((a.x, a.y, gr[0][j].z)); b = Vector((b.x, b.y, gr[0][j].z))
            obox(DARK, a, b, 0.024, 0.030, (0, 1, 0))
    for i in range(1, nu - 1):                                                                       # ... and bright uprights
        obox(METAL if i % 2 == 0 else DARK, gr[i][0] + back * 1.4, gr[i][nv - 1] + back * 1.4, 0.014, 0.020, (0, 1, 0))
    it = K['intake']
    for i in range(len(it) - 1):
        a, b = it[i][1] + back, it[i + 1][1] + back
        obox(DARK, a, b, 0.016, 0.03, (0, 1, 0))
    hl = K['head']; nu, nv = len(hl), len(hl[0])
    for m in (IDN, MIR):
        with xf(m):
            with smooth(60.0, 'box'):                                        # the clear cover, flush with the nose
                for i in range(nu - 1):
                    for j in range(nv - 1):
                        a, b, c, d = [p - Vector((0, 0.003, 0)) for p in (hl[i][j], hl[i + 1][j], hl[i + 1][j + 1], hl[i][j + 1])]
                        quad_out(GLASS, a, b, c, d, (a + c) / 2 - Vector((0, 1, 0)))
            yc = hl[4][1].y - 0.05
            for i in (2, 4, 6):                                              # the low beam: three square matrix cells in bright frames
                p = hl[i][1].lerp(hl[i][2], 0.5); p = Vector((p.x, min(p.y - 0.05, yc), p.z)); cw, ch = 0.019, 0.016
                cbox(METAL, p + Vector((-cw - 0.005, -0.014, -ch - 0.005)), p + Vector((cw + 0.005, 0.0, ch + 0.005)), 0.003)
                box('s_light', p + Vector((-cw, -0.001, -ch)), p + Vector((cw, 0.004, ch)), '-y')
                box(DARK, p + Vector((-0.0008, 0.0, -ch)), p + Vector((0.0008, 0.0048, ch)), '-y')       # each cell is two LEDs side by side
            pipe('s_light_drl', [hl[i][nv - 1].lerp(hl[i][nv - 2], 0.25) - Vector((0, 0.018, 0)) for i in range(0, nu)], 0.0055, 6)   # LED strip on top
            pipe('s_light_amber', [hl[i][0].lerp(hl[i][1], 0.5) - Vector((0, 0.022, 0)) for i in range(nu - 4, nu)], 0.007, 6)   # indicator
            # fog lamp in the bumper
            fz = 0.45; fx = 0.66; fy = nose_y(fx, fz)
            with xf(T(fx, fy - 0.004, fz) @ RX(rad(-90.0))):
                lathe(DARK, [(0.050, -0.03), (0.050, 0.006), (0.040, 0.012)], 20)
                lathe('s_light', [(0.040, 0.012), (0.030, 0.017), (0.0, 0.019)], 20)
    # ... which runs on across the nose over the grille: one thin running-light strip from side to side
    zs = hl[0][nv - 1].lerp(hl[0][nv - 2], 0.25).z
    P = [Vector((x, nose_y(x, zs), zs)) for x in [-0.555 + 1.11 * k / 14 for k in range(15)]]
    for a, b in zip(P, P[1:]):
        obox(DARK, a, b, 0.018, 0.010, (0, 1, 0))
        obox('s_light_drl', a + Vector((0, 0.004, 0)), b + Vector((0, 0.004, 0)), 0.008, 0.008, (0, 1, 0))
    cy = nose_y(0.0, 0.42)
    obox(METAL, (0, cy + 0.012, 0.43), (0, cy - 0.20, 0.30), 0.92, 0.02, (0, 0, 1), 0.006)           # front skid plate
    for x in (-0.30, 0.30):
        cbox(METAL, (x - 0.04, cy - 0.02, 0.37), (x + 0.04, cy + 0.02, 0.40), 0.006)                 # tow eyes' covers
    cbox(DARK, (-0.24, ny - 0.006, 0.52), (0.24, ny + 0.012, 0.585), 0.005)                         # blank plate panel

    # ---------------------------------------------------------------- rear: lamps, tailgate, bumper, skid plate
    tl = K['tail']
    # the tail light guide is a tall bracket: the outer edge with a foot and a head. Inside it, from the top: the brake block
    # (a block of its own, proud of a dark field), the indicator, the reverse lamp
    def tg(i, j):
        if i == 2 or j in (0, 8): return 's_light_red'
        return DARK if j >= 4 else ('s_light_rev' if j == 1 else 's_light_amber')
    for m in (IDN, MIR):
        with xf(m):
            with smooth(60.0): slabmesh(tg, tl, (0, -1, 0), 0.006, -0.028)
            sub = [[tl[i][j].lerp(tl[1][j], 0.0 if i == 1 else 0.3) for j in range(5, 9)] for i in range(3)]
            sub = [[r[k].lerp(r[1], 0.25) if k == 0 else (r[k].lerp(r[2], 0.25) if k == 3 else r[k]) for k in range(4)] for r in sub]
            with smooth(60.0): slabmesh('s_light_brake', sub, (0, -1, 0), 0.010, 0.004)
    # a roof spoiler over the screen, the high brake light under it
    yt = tail_y(0.0, 1.60)
    with smooth(50.0):
        with xf(PX):
            prism(PAINT, [(yt + 0.06, 1.625), (yt - 0.045, 1.60), (yt - 0.05, 1.585), (yt + 0.02, 1.585)], -0.62, 0.62, 0.01)
    cbox('s_light_brake', (-0.13, yt - 0.035, 1.572), (0.13, yt - 0.005, 1.586), 0.003)
    yp = tail_y(0.0, 0.79)
    cbox(DARK, (-0.26, yp - 0.006, 0.72), (0.26, yp + 0.012, 0.86), 0.005)                        # blank plate panel
    cbox(METAL, (-0.30, tail_y(0.0, 0.92) - 0.012, 0.90), (0.30, tail_y(0.0, 0.92) + 0.01, 0.925), 0.005)   # tailgate handle bar
    yb = tail_y(0.0, 0.48)
    obox(METAL, (0, yb - 0.012, 0.49), (0, yb + 0.22, 0.33), 0.96, 0.02, (0, 0, 1), 0.006)           # rear skid plate
    for sx in (-1, 1):
        xr = sx * 0.80
        cbox('s_light_red', (xr - 0.07, tail_y(xr, 0.57) - 0.006, 0.555), (xr + 0.07, tail_y(xr, 0.57) + 0.01, 0.585), 0.004)  # reflectors
    for sx in (-1, 1):                                                                                  # twin exhaust tips under the bumper
        ex = sx * 0.52; ey = tail_y(ex, 0.40) + 0.02
        with xf(T(ex, ey, 0.345) @ RX(rad(90.0))):
            lathe(METAL, [(0.036, -0.14), (0.036, 0.0), (0.029, 0.0), (0.029, -0.10)], 18)
            lathe(DARK, [(0.029, -0.10), (0.0, -0.10)], 18)
    with smooth(60.0):
        pipe(DARK, fillet([(0.20, 0.9, 0.30), (0.20, -0.9, 0.30), (0.30, -1.10, 0.33), (0.30, -1.80, 0.33), (0.52, -2.0, 0.34),
                           (0.52, ty + 0.10, 0.345)], 0.06, 3), 0.026, 8)
        pipe(DARK, fillet([(0.30, -1.80, 0.33), (-0.52, -2.0, 0.34), (-0.52, ty + 0.10, 0.345)], 0.06, 3), 0.026, 8)
    cyl(DARK, (-0.35, -2.05, 0.35), (0.35, -2.05, 0.35), 0.075, 14)                                   # rear silencer
    box(DARK, (-0.55, -1.75, 0.26), (0.55, -1.05, 0.40), '+z')                                         # fuel tank

    # ---------------------------------------------------------------- running gear that shows
    for sx in (-1, 1):
        cyl(DARK, (sx * 0.25, AXF, WR), (sx * (WX - 0.12), AXF, WR), 0.035, 12)                         # drive shafts
        cyl(DARK, (sx * 0.25, AXR, WR), (sx * (WX - 0.12), AXR, WR), 0.035, 12)
        cyl(METAL, (sx * 0.58, AXF, 0.44), (sx * 0.55, AXF, 0.80), 0.022, 10)                          # front strut
        cyl(DARK, (sx * 0.575, AXF, 0.58), (sx * 0.556, AXF, 0.78), 0.052, 12)
        cyl(METAL, (sx * 0.62, AXR + 0.10, 0.36), (sx * 0.62, AXR + 0.16, 0.76), 0.022, 10)            # rear damper
        obox(DARK, (sx * 0.30, AXF - 0.05, 0.32), (sx * 0.62, AXF + 0.02, 0.36), 0.06, 0.03)           # lower arms
        obox(DARK, (sx * 0.30, AXR + 0.05, 0.32), (sx * 0.66, AXR - 0.02, 0.35), 0.06, 0.03)
    ball(DARK, (0.0, AXR, WR), 0.12, 14, 10, (1.0, 1.1, 1.0))                                         # rear differential
    box(DARK, (-0.42, AXF - 0.30, 0.26), (0.42, AXF + 0.35, 0.34), '+z')                                # front subframe
    cyl(DARK, (0.0, AXR + 0.12, WR), (0.0, 1.0, 0.36), 0.033, 10)                                     # propeller shaft

    # ---------------------------------------------------------------- door handles, roof rails
    for m in (IDN, MIR):
        with xf(m):
            for y in (DOOR_R + 0.17, -1.30):
                xs = side_x(y, 1.075)
                cbox(DARK, (xs - 0.01, y - 0.085, 1.05), (xs + 0.003, y + 0.085, 1.10), 0.004)
                obox(METAL, (xs + 0.015, y - 0.075, 1.075), (xs + 0.015, y + 0.075, 1.075), 0.026, 0.016, (1, 0, 0), 0.005)
            # the roof rail: a bar on three feet
            xr = 0.66
            ys = [0.28 - 2.30 * i / 16 for i in range(17)]
            rp = [Vector((xr, y, top_z(xr, y) + 0.062)) for y in ys]
            with smooth(60.0):
                pipe(METAL, rp, 0.0165, 8)
            for i in (0, 8, 16):
                p = rp[i]
                cbox(DARK, (xr - 0.022, p.y - 0.06, top_z(xr, p.y) - 0.01), (xr + 0.022, p.y + 0.06, p.z + 0.004), 0.008)

    # ---------------------------------------------------------------- the cabin
    fpath = [(0.285, 0.66), (0.27, 0.70), (0.24, 0.775), (0.10, 0.80), (-0.10, 0.80), (-0.22, 0.79), (-0.285, 0.86), (-0.33, 1.05), (-0.37, 1.25),
             (-0.40, 1.42), (-0.415, 1.50), (-0.42, 1.53)]
    fpar = [(0.21, 0.004, 0.06), (0.24, 0.015, 0.10), (0.25, 0.03, 0.14), (0.25, 0.04, 0.14), (0.25, 0.045, 0.13), (0.25, 0.05, 0.12), (0.25, 0.06, 0.11),
            (0.25, 0.07, 0.10), (0.245, 0.06, 0.09), (0.22, 0.04, 0.08), (0.19, 0.02, 0.07), (0.13, 0.004, 0.04)]
    dz = SEAT_TOP - 0.80; dy = HIP[1] + 0.085                               # the path above is drawn for a 0.80 cushion, hip at -0.085
    fpath = [(y + dy, z + dz) for y, z in fpath]
    fpar = [(w * 1.06, b, t) for w, b, t in fpar]                           # big seats
    for xc in (-SEAT_X, SEAT_X):
        seat(xc, fpath, fpar)
        cbox(CARBON, (xc - 0.20, -0.22 + dy, FLOOR), (xc + 0.20, 0.20 + dy, 0.69 + dz), 0.02)
        ball(SEAT, (xc, -0.425 + dy, 1.60 + dz), 1.0, 16, 10, (0.14, 0.06, 0.10))
        for ddx in (-0.06, 0.06): cyl(METAL, (xc + ddx, -0.41 + dy, 1.46 + dz), (xc + ddx, -0.425 + dy, 1.58 + dz), 0.007, 6)
    # the rear bench, clear of the rear wheel housings
    yb = -1.36; dzr = -0.11
    bpath = [(yb + 0.44, 0.69), (yb + 0.42, 0.765), (yb + 0.32, 0.79), (yb + 0.14, 0.78), (yb + 0.105, 0.84), (yb + 0.085, 1.05),
             (yb + 0.07, 1.30), (yb + 0.065, 1.40)]
    bpath = [(y, z + dzr) for y, z in bpath]
    WB_ = ARCH_IN[1] - 0.02
    bpar = [(WB_ - 0.01, 0.01, 0.10), (WB_, 0.02, 0.13), (WB_, 0.025, 0.13), (WB_, 0.03, 0.12), (WB_, 0.03, 0.09), (WB_, 0.03, 0.05),
            (WB_ - 0.01, 0.025, 0.05), (WB_ - 0.03, 0.01, 0.045)]
    seat(0.0, bpath, bpar)
    cbox(CARBON, (-WB_ + 0.02, yb + 0.03, FLOOR), (WB_ - 0.02, yb + 0.40, 0.68 + dzr), 0.02)
    for x in (-0.40, 0.0, 0.40):
        ball(SEAT, (x, yb + 0.07, (1.49 if x else 1.45) + dzr), 1.0, 16, 10, (0.12, 0.05, 0.085 if x else 0.06))
    # the cargo area: load floor, side trims over the wheel housings, the rear tubs
    hwr = K['cav_hwr']
    cbox(DASH, (-hwr, cavb - 0.005, FLOOR), (hwr, yb + 0.02, CARGO_FLOOR), 0.01)
    for i in range(6):                                                                    # rubber strips on the load floor
        x = -0.50 + 0.20 * i
        box(RUBBER, (x - 0.02, cavb + 0.06, CARGO_FLOOR), (x + 0.02, yb - 0.04, CARGO_FLOOR + 0.006), '-z')
    for sx in (-1, 1):
        cbox(DARK, (sx * ARCH_IN[1], AXR - ARCH_A - 0.03, FLOOR - 0.02), (sx * (hwr + 0.03), AXR + ARCH_A + 0.03, WR + ARCH_H + 0.07), 0.05)
    for y0, y1 in ((yb - 0.02, cavb + 0.02),):
        card = [[Vector((side_x(lerp(y0, y1, i / 5), z) - 0.08, lerp(y0, y1, i / 5), z)) for z in (0.70, 0.90, 1.08, 1.20)] for i in range(6)]
        for m in (IDN, MIR):
            with xf(m):
                with smooth(50.0, 'box'): slabmesh(DASH, card, (1, 0, 0), 0.0, 0.05)
                for y in (y0 - 0.15, y1 + 0.15):                                           # lashing eyes
                    cyl(METAL, (0.60, y, CARGO_FLOOR), (0.60, y, CARGO_FLOOR + 0.02), 0.022, 10)
    # dashboard: high, with a hood over the dials and a screen on top in the middle
    hw = K['cav_hw']; dd = -0.12                                            # dash heights relative to the pickup's
    rings = []
    for i in range(15):
        x = -hw + 2 * hw * i / 14
        zt = top_z(x, 0.94) - 0.05
        zd = min(zt - 0.01, 1.20 + dd)
        prof = [(0.94, zt), (0.74, zd), (0.62, zd - 0.012), (0.565, zd - 0.05), (0.555, zd - 0.20), (0.60, zd - 0.34), (0.72, 0.78 + dd), (0.94, 0.76 + dd)]
        rings.append([(x, y, z) for y, z in prof])
    with smooth(50.0):
        loft(DASH, rings, (DASH, DASH))
    dx = -SEAT_X; hy = STEER_HUB[1] - 0.42                                    # the hood and dials sit relative to the hub
    zc = 1.09 + dd
    arch_o = [(dx + 0.21 * math.cos(math.pi * k / 16), zc + 0.18 * math.sin(math.pi * k / 16)) for k in range(17)]
    arch_i = [(dx + 0.196 * math.cos(math.pi * k / 16), zc + 0.166 * math.sin(math.pi * k / 16)) for k in range(17)]
    with smooth(50.0):
        with xf(PY):
            prism(DASH, arch_o + arch_i[::-1], 0.50 + hy, 0.72)              # the instrument hood
            prism(CARBON, arch_i, 0.535 + hy, 0.60)                          # the panel the dials sit on
    gauge(dx - 0.085, 0.535 + hy, 1.15 + dd, 0.046, 100.0); gauge(dx + 0.085, 0.535 + hy, 1.15 + dd, 0.046, 200.0)
    for x in (-hw + 0.09, hw - 0.09): vent(x, 0.566, 1.13 + dd)
    for x in (-0.065, 0.065): vent(x, 0.566, 0.96 + dd + 0.06)
    # the centre screen, standing on the dash top
    with xf(T(0.0, 0.64, 1.065) @ RX(rad(-14.0))):
        cbox(CARBON, (-0.17, -0.012, 0.0), (0.17, 0.012, 0.19), 0.008)
        box('s_gauge', (-0.158, -0.0135, 0.012), (0.158, -0.012, 0.178), '+y')
        for i in range(4):                                                    # a few dark tiles on it
            x0 = -0.14 + 0.072 * i
            box(DASH, (x0, -0.0142, 0.030), (x0 + 0.06, -0.0135, 0.075), '+y')
    for i in range(3): cyl(METAL, (-0.07 + 0.07 * i, 0.60, 0.89 + dd), (-0.07 + 0.07 * i, 0.565, 0.89 + dd), 0.016, 12)
    cbox(CARBON, (0.20, 0.55, 0.95 + dd), (hw - 0.16, 0.58, 1.06 + dd), 0.005)      # trim panel in front of the passenger
    # steering column and stalks
    t = rad(STEER_TILT)
    hub = Vector(STEER_HUB); A = Vector((0.0, -math.cos(t), math.sin(t)))   # the column's axis, toward the driver
    cyl(CARBON, hub - A * 0.40, hub - A * 0.10, 0.036, 14)
    with xf(T(*STEER_HUB) @ RX(-t)):
        for sx in (-1, 1):
            obox(CARBON, (sx * 0.03, 0.07, 0.0), (sx * 0.17, 0.065, 0.02), 0.014, 0.014)
    # centre console with the selector lever and an armrest
    with xf(PX):
        prism(DASH, [(0.85, FLOOR), (0.85, 0.83), (0.58, 0.83), (0.50, 0.68), (0.30, 0.64), (-0.10, 0.64), (-0.15, 0.72), (-0.50, 0.72),
                     (-0.52, FLOOR)], -0.11, 0.11, 0.012)
    cbox(SEAT, (-0.10, -0.48, 0.715), (0.10, -0.18, 0.755), 0.012)
    cbox(CARBON, (-0.075, -0.05, 0.637), (0.075, 0.44, 0.646), 0.003)
    cyl(METAL, (0.0, 0.25, 0.64), (0.0, 0.22, 0.74), 0.011, 8)
    ball(DASH, (0.0, 0.215, 0.755), 1.0, 10, 8, (0.026, 0.034, 0.026))
    for x in (-0.04, 0.04): cyl(CARBON, (x, 0.04, 0.63), (x, 0.04, 0.648), 0.034, 14, (False, True))
    # door cards, armrests, pulls
    for y0, y1 in ((0.86, DOOR_R + 0.03), (DOOR_R - 0.03, -1.40)):
        card = [[Vector((side_x(lerp(y0, y1, i / 4), z) - 0.092, lerp(y0, y1, i / 4), z)) for z in (0.45, 0.65, 0.85, 1.02, 1.17)] for i in range(5)]
        for m in (IDN, MIR):
            with xf(m):
                with smooth(50.0, 'box'): slabmesh(DASH, card, (1, 0, 0), 0.0, 0.05)
                xa = card[2][2].x
                cbox(SEAT, (xa - 0.055, min(y0, y1) + 0.10, 0.87), (xa + 0.01, max(y0, y1) - 0.12, 0.92), 0.012)
                cbox(METAL, (xa - 0.012, max(y0, y1) - 0.20, 1.03), (xa + 0.004, max(y0, y1) - 0.10, 1.055), 0.004)
                cbox(CARBON, (xa - 0.008, min(y0, y1) + 0.10, 0.50), (xa + 0.004, max(y0, y1) - 0.20, 0.68), 0.006)   # map pocket
    # pedals, a footrest, floor mats, inside mirror
    PY_ = 0.80
    for x0, x1, z0 in ((-0.50, -0.42, 0.50), (-0.35, -0.29, 0.46)):
        with xf(T((x0 + x1) / 2, PY_, z0 + 0.06) @ RX(rad(-20.0))):
            cbox(METAL, (-(x1 - x0) / 2, -0.008, -0.055), ((x1 - x0) / 2, 0.004, 0.055), 0.003)
        cyl(METAL, ((x0 + x1) / 2, PY_, z0 + 0.07), ((x0 + x1) / 2, PY_ + 0.06, z0 + 0.17), 0.007, 6)
    K['pedal'] = (-0.32, PY_, 0.52)
    with xf(T(-0.62, PY_ - 0.06, FLOOR + 0.10) @ RX(rad(-35.0))):
        cbox(RUBBER, (-0.04, -0.01, -0.09), (0.04, 0.01, 0.09), 0.004)
    K['heel'] = (-0.58, PY_ - 0.30)
    for sx in (-1, 1):
        box(RUBBER, (sx * 0.14, 0.18, FLOOR), (sx * 0.72, 0.80, FLOOR + 0.006), '-z')
        box(RUBBER, (sx * 0.14, yb + 0.46, FLOOR), (sx * 0.58, -0.42, FLOOR + 0.006), '-z')
    mz = top_z(0.0, 0.46) - 0.05
    cbox(CARBON, (-0.115, 0.44, mz - 0.075), (0.115, 0.462, mz - 0.005), 0.006)
    box(METAL, (-0.10, 0.4385, mz - 0.068), (0.10, 0.44, mz - 0.012), '+y')
    cyl(CARBON, (0.0, 0.46, mz - 0.03), (0.0, 0.50, mz + 0.012), 0.012, 8)

    hull = bounds(G)
    # ---------------------------------------------------------------- door mirrors (outside the hull's bounds), on the front doors
    for m in (IDN, MIR):
        with xf(m):
            p0 = S(0.80, 1.19)
            c = p0 + Vector((0.15, -0.02, 0.085))
            with smooth(60.0):
                pipe(DARK, [p0 - Vector((0.012, 0, 0)), p0 + Vector((0.05, -0.005, 0.03)), p0 + Vector((0.09, -0.012, 0.06))], 0.027, 8)
            ball(PAINT, c, 1.0, 16, 10, (0.10, 0.058, 0.076))
            ball(METAL, c + Vector((0, -0.036, 0)), 1.0, 16, 8, (0.084, 0.026, 0.062))      # the mirror glass
            cbox('s_light_amber', c + Vector((0.02, 0.048, -0.012)), c + Vector((0.088, 0.059, 0.008)), 0.003)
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
blo, bhi = HULL                                          # everything but the door mirrors
flo, fhi = bounds(BODY)
L_, W_, H_ = bhi.y - blo.y, bhi.x - blo.x, bhi.z
print('CAR headroom over the driver: headliner %.3f, cushion top %.3f' % (top_z(-SEAT_X, HIP[1]) - 0.03, SEAT_TOP))
print('CAR size L %.3f W %.3f H %.3f, clearance %.3f, full bounds %s %s' % (L_, W_, H_, blo.z, tuple(round(a, 3) for a in flo), tuple(round(a, 3) for a in fhi)))
assert abs(L_ - 4.75) < 0.05, 'length %.3f' % L_
assert abs(W_ - 1.95) < 0.03, 'width %.3f' % W_
assert abs(H_ - 1.78) < 0.02, 'height %.3f' % H_
assert 0.20 <= blo.z <= 0.24, 'ground clearance %.3f' % blo.z
NEED = {'body': ['s_paint', 's_paint_dark', 's_carbon', 's_glass', 's_seat', 's_dash', 's_metal', 's_rubber', 's_light', 's_light_red',
                 's_light_amber', 's_gauge', 's_light_drl', 's_light_brake', 's_light_rev'],
        'wheel': ['s_tyre', 's_rim', 's_brake', 's_caliper', 's_metal'], 'steering': ['s_dash', 's_carbon', 's_metal']}
for nm, grp in (('body', BODY), ('wheel', WHEEL), ('steering', STEER)):
    for g in NEED[nm]: assert len(grp.get(g, [])) >= 3, '%s: group %s is empty' % (nm, g)
    for g, v in grp.items(): assert len(v) >= 3 and g in GROUPS
    write_mesh(nm, grp)
assert ntri(BODY) <= 62000, 'body triangles %d' % ntri(BODY)
assert ntri(WHEEL) <= 8000, 'wheel triangles %d' % ntri(WHEEL)
assert ntri(STEER) <= 3000, 'steering triangles %d' % ntri(STEER)

t_ = rad(STEER_TILT)
HEAD = K['head'][4][len(K['head'][0]) // 2]
TAIL = K['tail'][1][5]


def cbx(lo, hi):
    return {'center': E(((lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2, (lo[2] + hi[2]) / 2)),
            'half_extents': [round((hi[0] - lo[0]) / 2, 4), round((hi[2] - lo[2]) / 2, 4), round((hi[1] - lo[1]) / 2, 4)]}

HW_ = W_ / 2                                             # half width over the wheel arch cladding
INFO = {
    'comment': 'engine frame: +y up, front = -z, +x = right; metres. body.mesh origin = on the ground under the middle of the wheelbase',
    'wheel_radius': WR, 'wheel_width': WW, 'wheelbase': WB, 'track': TRACK,
    'wheel_mesh_axle_axis': [1, 0, 0],
    'wheel_mesh_outer_side': '+x (draw as is on the right, rotated 180 deg about y on the left)',
    'wheels': {'front_left': E((-WX, AXF, WR)), 'front_right': E((WX, AXF, WR)), 'rear_left': E((-WX, AXR, WR)), 'rear_right': E((WX, AXR, WR))},
    'seat_driver': E(EYE_L), 'seat_passenger': E(EYE_R),
    'hip_driver': E(HIP),
    'pedal_gas': E(K['pedal']), 'floor_y': round(FLOOR + 0.006, 4), 'foot_rest': [K['heel'][0], round(-K['heel'][1], 4)],
    'seat_back_deg': SEAT_BACK, 'legs': LEGS,
    'steering_hub': E(STEER_HUB),
    'steering_axis': [0.0, round(math.sin(t_), 5), round(math.cos(t_), 5)],
    'steering_tilt_deg': STEER_TILT,
    'steering_mesh_axis': [0, 0, 1],
    'steering_placement': 'spin about mesh +z, then rotate about +x by -steering_tilt_deg, then translate to steering_hub',
    'headlights': [E((-HEAD.x, HEAD.y + 0.02, HEAD.z)), E((HEAD.x, HEAD.y + 0.02, HEAD.z))],
    'tail_lights': [E((-TAIL.x, TAIL.y - 0.02, TAIL.z)), E((TAIL.x, TAIL.y - 0.02, TAIL.z))],
    'exit_left': E((-(HW_ + 1.0), HIP[1], 0.0)), 'exit_right': E((HW_ + 1.0, HIP[1], 0.0)),
    'bounds_min': E((flo.x, fhi.y, flo.z)), 'bounds_max': E((fhi.x, flo.y, fhi.z)),
    'bounds_note': 'bounds are of the whole body.mesh, door mirrors included; without the mirrors it is %.3f wide' % W_,
    'collision_boxes': [
        dict(name='bonnet', **cbx((-HW_, 1.00, 0.30), (HW_, bhi.y - 0.02, 1.13))),
        dict(name='cabin', **cbx((-HW_, blo.y + 0.03, 0.28), (HW_, 1.00, 1.17))),
        dict(name='windscreen', **cbx((-0.78, 0.45, 1.17), (0.78, 1.00, 1.42))),
        dict(name='roof', **cbx((-0.84, blo.y + 0.06, 1.17), (0.84, 0.45, bhi.z - 0.05))),
    ],
}
with open(os.path.join(OUT, 'car.json'), 'w') as f:
    json.dump(INFO, f, indent=2)
    f.write('\n')
print('CAR written to', OUT)


# ================================================================== preview renders (SUV_PREVIEW=1)
def preview():
    COLS = {'s_paint': (0.10, 0.22, 0.42), 's_paint_dark': (0.035, 0.035, 0.04), 's_carbon': (0.10, 0.10, 0.11), 's_glass': (0.55, 0.75, 0.85),
            's_rim': (0.55, 0.56, 0.58), 's_tyre': (0.03, 0.03, 0.03), 's_brake': (0.42, 0.41, 0.40), 's_caliper': (0.75, 0.10, 0.08),
            's_seat': (0.45, 0.38, 0.30), 's_dash': (0.06, 0.06, 0.065), 's_metal': (0.75, 0.75, 0.74), 's_rubber': (0.015, 0.015, 0.015),
            's_light': (1.0, 0.98, 0.88), 's_light_red': (0.85, 0.04, 0.03), 's_light_amber': (1.0, 0.55, 0.05), 's_gauge': (0.92, 0.90, 0.84),
            's_light_lens': (0.86, 0.88, 0.90), 's_light_drl': (0.92, 0.96, 1.0), 's_light_brake': (0.55, 0.0, 0.0), 's_light_rev': (0.95, 0.95, 0.92)}
    for ob in list(bpy.data.objects): bpy.data.objects.remove(ob)
    sc = bpy.context.scene
    mats = {}
    for g, c in COLS.items():
        m = bpy.data.materials.new('pv_' + g)
        m.diffuse_color = (c[0], c[1], c[2], 0.30 if g == 's_glass' else 1.0)
        m.roughness = 0.25 if g in ('s_paint', 's_glass', 's_rim', 's_metal') else 0.7
        m.metallic = 0.6 if g in ('s_rim', 's_metal') else 0.0
        mats[g] = m
    glass_obs = []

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
            if g == 's_glass': glass_obs.append(ob)

    add('body', BODY, IDN)
    add('steer', STEER, T(*STEER_HUB) @ RX(-t_))
    for sx, y in ((1, AXF), (1, AXR), (-1, AXF), (-1, AXR)):
        add('wheel', WHEEL, T(sx * WX, y, WR) @ (IDN if sx > 0 else RZ(math.pi)))
    gm = bpy.data.meshes.new('ground')
    gm.from_pydata([(-14, -14, 0), (14, -14, 0), (14, 14, 0), (-14, 14, 0)], [], [(0, 1, 2, 3)])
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
    # name, camera, look-at, lens, hide ground, near clip, hide glass
    views = [('front34', (3.9, 6.0, 2.2), (0.0, 0.2, 0.85), 40.0, False, 0.03, False),
             ('rear34', (-4.0, -6.2, 2.5), (0.0, -0.3, 0.85), 40.0, False, 0.03, False),
             ('side', (9.0, 0.0, 1.1), (0.0, -0.1, 0.92), 50.0, False, 0.03, False),
             ('top', (0.0, -0.1, 11.5), (0.0, -0.1, 0.5), 50.0, False, 0.03, False),
             ('interior', (-3.4, -0.6, 1.35), (0.0, -0.6, 0.95), 34.0, False, 2.62, True),      # the left side cut away
             ('front', (0.6, 7.0, 1.1), (0.0, 1.0, 0.85), 50.0, False, 0.03, False),
             ('rear', (-0.6, -7.2, 1.3), (0.0, -1.0, 0.85), 50.0, False, 0.03, False),
             ('wheel', (2.2, 2.9, 0.7), (0.85, 1.6, 0.45), 50.0, False, 0.03, False),
             ('cargo', (-0.5, -4.4, 2.3), (0.0, -1.7, 0.9), 35.0, False, 0.03, True),
             ('driver', (HIP[0], HIP[1] + 0.10, HIP[2] + 0.70), (HIP[0] + 0.1, 3.0, HIP[2] + 0.45), 16.0, False, 0.03, True),
             ('cabin', (0.0, -0.5, 4.2), (0.0, -0.5, 0.9), 24.0, False, 2.55, True),             # the roof cut away
             ('close', (2.3, 3.6, 1.55), (0.5, 1.2, 0.95), 35.0, False, 0.03, False),
             ('closerear', (-2.3, -4.3, 1.75), (-0.3, -1.9, 1.0), 35.0, False, 0.03, False),
             ('under', (2.9, 3.2, -2.4), (0.0, 0.0, 0.5), 35.0, True, 0.03, False)]
    only = os.environ.get('SUV_VIEWS')
    for name, pos, look, lens, hide_ground, near, no_glass in views:
        if only and name not in only.split(','): continue
        cob.location = Vector(pos)
        d = Vector(look) - Vector(pos)
        cob.rotation_euler = d.to_track_quat('-Z', 'Y').to_euler()
        if name == 'top': cob.rotation_euler = (0.0, 0.0, math.radians(90.0))      # front to the right
        cam.lens = lens
        cam.clip_start = near; cam.clip_end = 200.0
        ground.hide_render = hide_ground
        for ob in glass_obs: ob.hide_render = no_glass
        sc.render.filepath = os.path.join(OUT, 'preview_%s.png' % name)
        bpy.ops.render.render(write_still=True)
        print('CAR preview', sc.render.filepath)


if os.environ.get('SUV_PREVIEW') == '1':
    preview()
