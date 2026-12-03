# Builds the muscle car - an original late-1960s style two-door fastback - in Blender and exports
# it for the game (same pipeline and file formats as tools/saloon/make_saloon.py):
#   "C:\Program Files\Blender Foundation\Blender 5.3\blender.exe" -b --python tools/muscle/make_muscle.py
# (set MUSCLE_PREVIEW=1 to also render assets/muscle/preview_*.png with back-face culling on;
#  MUSCLE_VIEWS=side,top limits the views)
# Output (assets/muscle/):
#   body.mesh        everything except the four road wheels and the steering wheel.
#                    Origin: on the ground under the middle of the wheelbase.
#   wheel.mesh       ONE FRONT wheel (tyre, rim, hub cap, brake drum), centred on the origin, axle
#                    along the engine's X axis. Its OUTER face looks toward +X: draw it as it is for
#                    the right-hand wheels, turned 180 degrees about Y for the left.
#   wheel_rear.mesh  ONE REAR wheel: wider and a little larger, the same groups in the same order.
#   steering.mesh    the steering wheel alone. Origin: the centre of the rim's plane.
#                    In the file its rotation axis is the engine's +Z (0, 0, 1) - the side the
#                    driver is on - and it is NOT tilted. To place it: spin it about its own Z,
#                    then rotate about the engine's +X by -STEER_TILT degrees, then translate to
#                    "steering_hub" (the hub pad sits 85 mm down the column: a deep-dish wheel).
#   car.json         the numbers the engine needs (the saloon's keys, plus "wheel_radius_rear",
#                    "wheel_width_rear", "track_rear").
# File format: "mesh <name> <triangles>", then per vertex: position, normal, uv (uv in metres).
#
# How the body is made: a coarse cage of cross-sections -> Catmull-Clark subdivision -> the skin
# split along the edges of the two stripes -> boolean cuts (cabin, wheel housings, window openings,
# grille, tail panel, panel gaps ...) -> triangles with normals smoothed below a crease angle.
# The stripes are faces of the skin itself (group STRIPE), not strips laid over it.
# No badges, logos or lettering anywhere.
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
OUT = os.path.join(ROOT, 'assets', 'muscle')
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
WRF, WWF, RIMF = 0.335, 0.215, 0.195       # front wheel: radius, tyre width, rim radius
WRR, WWR, RIMR = 0.355, 0.295, 0.200       # rear wheel: larger and much wider
WB = 2.85
AXF, AXR = WB / 2, -WB / 2     # axle lines (Y)
WXF, WXR = 0.80, 0.79          # half the track, front / rear (the rear tyre's outer face stays inside the hips)
HALFW = 0.96                   # half the body's width (at the hips over the rear wheels)
Y_NOSE, Y_TAIL = 2.33, -2.52   # 4.85 m long
Z_UNDER, Z_ROOF = 0.17, 1.33
ARCHF, ARCHR = 0.39, 0.415     # wheel housing radii
WALL = 0.045                   # thickness of the body shell round the cabin
FLOOR = Z_UNDER + WALL
SEAT_X = 0.36
SEAT_TOP = 0.35                # top of the seat cushion
HIP = (-SEAT_X, -0.42, SEAT_TOP + 0.10)      # "hip_driver": the seated driver's pelvis joint (the cabin sits well back)
EYE_L = (-SEAT_X, HIP[1], HIP[2] + 0.52)     # "seat_driver" (as in the other cars: 0.52 above the hip)
EYE_R = (SEAT_X, HIP[1], HIP[2] + 0.52)
LEGS = 0.85                    # 0 = upright chair, 1 = low seat with the legs stretched forward
SEAT_BACK = 13.0
STEER_TILT = 20.0              # the column rises toward the driver at this angle from the horizontal
STEER_HUB = (-SEAT_X, 0.02, 0.775)
STEER_DISH = 0.085
PEDAL_Y = HIP[1] + 0.83
PAINT, DARK, CARBON, METAL, RUBBER, GLASS, DASH, SEAT = 's_paint', 's_paint_dark', 's_carbon', 's_metal', 's_rubber', 's_glass', 's_dash', 's_seat'
STRIPE = 's_gauge'             # the twin stripes: the engine's fixed off-white (one word to change if it gets its own group)
GROUPS = ['s_paint', 's_paint_dark', 's_carbon', 's_glass', 's_rim', 's_tyre', 's_brake', 's_caliper', 's_seat', 's_dash', 's_metal',
          's_rubber', 's_light', 's_light_red', 's_light_amber', 's_gauge',
          's_light_lens', 's_light_brake', 's_light_rev']
if STRIPE not in GROUPS: GROUPS.append(STRIPE)
GI = {g: i for i, g in enumerate(GROUPS)}
MAT = {g: bpy.data.materials.new(g) for g in GROUPS}
rad = math.radians
STRIPE_IN, STRIPE_OUT = 0.04, 0.20           # two stripes 0.16 m wide, 0.08 m apart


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
    if os.environ.get("MUSCLE_DEBUG") == "1":
        for k, c in enumerate(CUTS):
            if os.environ.get('MUSCLE_ONLY') and str(k) not in os.environ['MUSCLE_ONLY'].split(','): continue
            m = body.modifiers.new("cut", "BOOLEAN")
            m.operation = "DIFFERENCE"; m.object = c; m.solver = "MANIFOLD"
            body = bake(body, name)
            bm_ = bmesh.new(); bm_.from_mesh(body.data); print('CAR cut %d: non-manifold edges %d' % (k, sum(1 for e in bm_.edges if not e.is_manifold))); bm_.free()
            xs = [v.co for v in body.data.vertices]
            print("CAR cut %d (%d verts in cutter, first %s): body %d polys, y %.2f..%.2f z %.2f..%.2f" % (k, len(c.data.vertices), tuple(round(a, 2) for a in c.data.vertices[0].co), len(body.data.polygons), min(p.y for p in xs), max(p.y for p in xs), min(p.z for p in xs), max(p.z for p in xs)))
    for c in ([] if os.environ.get("MUSCLE_DEBUG") == "1" else CUTS):
        m = body.modifiers.new('cut', 'BOOLEAN')
        m.operation = 'DIFFERENCE'; m.object = c; m.solver = 'MANIFOLD'      # (the exact solver turns this body inside out after the side windows are cut: slivers)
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


def smoothstep(a, b, x):
    t = min(1.0, max(0.0, (x - a) / (b - a)))
    return t * t * (3.0 - 2.0 * t)


# ================================================================== the wheels
def build_wheel(R, W, rr):
    """In the frame of wheel.mesh: axle = X, outer face toward +X. R = tyre radius, W = tyre width,
    rr = rim radius. A fat tyre with plain side walls on a deep-dish five-spoke alloy wheel."""
    hw = W / 2
    with xf(PX):                                        # lathe axis (local z) -> X
        half = [(rr, -hw * 0.78), (rr + 0.012, -hw * 0.93), (rr + 0.045, -hw), (rr + (R - rr) * 0.62, -hw), (R - 0.030, -hw * 0.985),
                (R - 0.012, -hw * 0.93), (R - 0.003, -hw * 0.83), (R, -hw * 0.78),
                (R, -hw * 0.58), (R - 0.006, -hw * 0.57), (R - 0.006, -hw * 0.52), (R, -hw * 0.51),
                (R, -hw * 0.22), (R - 0.006, -hw * 0.21), (R - 0.006, -hw * 0.16), (R, -hw * 0.15)]
        tyre = half + [(r, -x) for r, x in reversed(half)]
        lathe('s_tyre', tyre, 48, uref=R, sharp=0.80)
        # the rim: outer lip, barrel, inner lip
        lathe('s_rim', [(rr, hw * 0.843), (rr + 0.004, hw * 0.914), (rr - 0.003, hw * 0.943), (rr - 0.015, hw * 0.914), (rr - 0.020, hw * 0.786),
                        (rr - 0.026, -hw * 0.786), (rr - 0.015, -hw * 0.914), (rr - 0.003, -hw * 0.943), (rr + 0.004, -hw * 0.914),
                        (rr, -hw * 0.843)], 48)
        # five broad spokes set back in the rim (the lip stays deep), rising toward the hub
        zr = hw * 0.45; zh = zr + 0.018
        r0, r1 = 0.045, rr - 0.019
        SP = [(0.0, 0.040, zh, 0.036), (0.2, 0.035, zh - 0.002, 0.034), (0.45, 0.030, lerp(zh, zr, 0.4), 0.032), (0.7, 0.028, lerp(zh, zr, 0.75), 0.030),
              (0.9, 0.031, zr + 0.001, 0.030), (1.0, 0.037, zr, 0.032)]
        with smooth(50.0):
            for i in range(5):
                a = TAU * (i + 0.25) / 5
                er = Vector((math.cos(a), math.sin(a), 0)); et = Vector((-math.sin(a), math.cos(a), 0)); ez = Vector((0, 0, 1))
                rings = []
                for t, sw_, zf, th in SP:
                    c = er * lerp(r0, r1, t)
                    rings.append([c - et * sw_ + ez * (zf - 0.010), c - et * sw_ * 0.55 + ez * zf, c + et * sw_ * 0.55 + ez * zf,
                                  c + et * sw_ + ez * (zf - 0.010), c + et * sw_ * 0.8 + ez * (zf - th), c - et * sw_ * 0.8 + ez * (zf - th)])
                loft('s_rim', rings)
        # hub, a plain bright centre cap, wheel nuts
        lathe('s_rim', [(0.064, zh - 0.034), (0.064, zh + 0.002), (0.056, zh + 0.010), (0.034, zh + 0.013)], 30)
        with smooth(60.0):
            lathe('s_metal', [(0.034, zh + 0.013), (0.031, zh + 0.024), (0.020, zh + 0.030), (0.0, zh + 0.032)], 20)
        for i in range(5):
            a = TAU * (i + 0.75) / 5
            c = Vector((0.047 * math.cos(a), 0.047 * math.sin(a), zh + 0.006))
            cyl('s_metal', c, c + Vector((0, 0, 0.015)), 0.008, 6, (False, True))
        # the brake drum behind the spokes, the axle's end
        lathe('s_brake', [(0.0, -hw * 0.6), (0.142, -hw * 0.6), (0.142, zr - 0.046), (0.136, zr - 0.036), (0.05, zr - 0.036)], 32)


# ================================================================== the steering wheel
def build_steering():
    """In the frame of steering.mesh after RX(90): axis = Blender -Y = engine +Z. A thin rim on
    three flat bright spokes, the hub deep in the dish."""
    with xf(RX(rad(90.0))):                             # local z (toward the driver) -> Blender -Y
        R = 0.190; D = STEER_DISH
        with smooth(60.0):
            pipe('s_dash', [(R * math.cos(TAU * i / 44), R * math.sin(TAU * i / 44), 0.0) for i in range(44)], 0.0115, 8, closed=True)
        for a in (0.0, 180.0, 270.0):
            c, s = math.cos(rad(a)), math.sin(rad(a))
            obox('s_metal', (0.040 * c, 0.040 * s, -D + 0.012), (0.183 * c, 0.183 * s, -0.003), 0.034, 0.004, (0, 0, 1))
            for f in (0.35, 0.55, 0.75):                # three dark slots in each spoke
                p = Vector((lerp(0.040, 0.183, f) * c, lerp(0.040, 0.183, f) * s, lerp(-D + 0.012, -0.003, f)))
                ax = Vector((0.143 * c, 0.143 * s, D - 0.015)).normalized()
                nrm = ax.cross(Vector((-s, c, 0))).normalized()
                if nrm.z < 0: nrm = -nrm
                cyl('s_carbon', p, p + nrm * 0.003, 0.0085, 8, (False, True))
        lathe('s_carbon', [(0.030, -D - 0.050), (0.036, -D - 0.005), (0.052, -D + 0.004)], 20)
        with smooth(50.0):
            lathe('s_dash', [(0.050, -D + 0.004), (0.048, -D + 0.020), (0.035, -D + 0.030), (0.0, -D + 0.033)], 24)
        lathe('s_metal', [(0.053, -D + 0.002), (0.054, -D + 0.009), (0.050, -D + 0.010)], 24)     # a bright ring round the horn pad, no badge


# ================================================================== the body shell
# cross-sections, nose to tail:
#   y, half width, underside, sill top, widest (low), widest (high), shoulder, shoulder inset,
#   the upper points 7, 8, 9: three heights on a deck (bonnet, boot) or three (x, z) of the greenhouse,
#   top centre, sweep of the whole section, sweep of its upper points only, lean (the section tips
#   forward by this much per metre of height: the nose leans forward, the tail panel is undercut)
ST = [( 2.335, 0.84,  0.24,  0.285, 0.40, 0.66, 0.775, 0.02,  (0.798, 0.808, 0.812),                    0.813, 0.04, 0.0,  0.10),
      ( 2.315, 0.90,  0.225, 0.28,  0.40, 0.68, 0.790, 0.025, (0.815, 0.826, 0.831),                    0.832, 0.05, 0.0,  0.10),
      ( 2.22,  0.925, 0.20,  0.27,  0.41, 0.70, 0.812, 0.035, (0.838, 0.850, 0.856),                    0.858, 0.03, 0.0,  0.06),
      ( 2.00,  0.93,  0.18,  0.26,  0.42, 0.72, 0.832, 0.045, (0.858, 0.871, 0.877),                    0.879, 0.0,  0.0,  0.02),
      ( 1.70,  0.93,  0.17,  0.25,  0.43, 0.73, 0.843, 0.05,  (0.867, 0.881, 0.887),                    0.889, 0.0,  0.0,  0.0),
      ( 1.35,  0.93,  0.17,  0.25,  0.44, 0.74, 0.850, 0.05,  (0.873, 0.887, 0.894),                    0.896, 0.0,  0.0,  0.0),
      ( 1.00,  0.928, 0.17,  0.25,  0.44, 0.74, 0.855, 0.05,  (0.876, 0.891, 0.898),                    0.900, 0.0,  0.0,  0.0),
      ( 0.72,  0.925, 0.17,  0.25,  0.44, 0.74, 0.857, 0.05,  (0.878, 0.893, 0.900),                    0.902, 0.0,  0.02, 0.0),
      ( 0.56,  0.922, 0.17,  0.25,  0.44, 0.74, 0.858, 0.05,  (0.878, 0.894, 0.902),                    0.905, 0.0,  0.05, 0.0),
      ( 0.48,  0.92,  0.17,  0.25,  0.44, 0.74, 0.858, 0.05,  ((0.825, 0.884), (0.745, 0.904), (0.37, 0.924)),  0.93,  0.0,  0.10, 0.0),
      ( 0.24,  0.917, 0.17,  0.25,  0.44, 0.74, 0.856, 0.05,  ((0.825, 0.97), (0.74, 1.075), (0.40, 1.11)),     1.12,  0.0,  0.20, 0.0),
      (-0.02,  0.908, 0.175, 0.255, 0.44, 0.74, 0.853, 0.05,  ((0.81, 1.08), (0.715, 1.25), (0.40, 1.29)),      1.30,  0.0,  0.14, 0.0),
      (-0.35,  0.905, 0.18,  0.26,  0.44, 0.74, 0.850, 0.05,  ((0.805, 1.10), (0.705, 1.285), (0.40, 1.322)),   1.33,  0.0,  0.04, 0.0),
      (-0.75,  0.912, 0.18,  0.26,  0.45, 0.75, 0.850, 0.05,  ((0.805, 1.10), (0.705, 1.272), (0.40, 1.31)),    1.318, 0.0,  0.0,  0.0),
      (-1.10,  0.94,  0.19,  0.27,  0.46, 0.78, 0.905, 0.05,  ((0.81, 1.085), (0.71, 1.21), (0.40, 1.245)),     1.253, 0.0, -0.04, 0.0),
      (-1.45,  0.96,  0.20,  0.28,  0.47, 0.81, 0.955, 0.055, ((0.82, 1.05), (0.72, 1.135), (0.40, 1.165)),     1.172, 0.0, -0.04, 0.0),
      (-1.80,  0.955, 0.21,  0.29,  0.48, 0.81, 0.955, 0.06,  ((0.815, 1.008), (0.72, 1.052), (0.40, 1.078)),    1.084, 0.0, -0.02, 0.0),
      (-2.10,  0.945, 0.235, 0.31,  0.49, 0.79, 0.940, 0.06,  ((0.805, 0.970), (0.71, 0.985), (0.38, 1.002)),   1.007, 0.0,  0.0,  0.0),
      (-2.33,  0.93,  0.27,  0.34,  0.50, 0.78, 0.925, 0.055, (0.950, 0.966, 0.975),                    0.978, 0.0,  0.0,  0.0),
      (-2.47,  0.90,  0.29,  0.355, 0.51, 0.77, 0.915, 0.045, (0.947, 0.968, 0.979),                    0.983, 0.03, 0.0, -0.04),
      (-2.52,  0.84,  0.30,  0.36,  0.51, 0.75, 0.900, 0.03,  (0.930, 0.950, 0.958),                    0.960, 0.04, 0.0, -0.06)]


def belt(y):
    """Height of the shoulder line (the cage's, near enough the finished one): low along the
    doors, kicked up over the rear wheels."""
    if y >= ST[0][0]: return ST[0][6]
    for a, b in zip(ST, ST[1:]):
        if y >= b[0]: return lerp(b[6], a[6], (y - b[0]) / (a[0] - b[0]))
    return ST[-1][6]


def make_shell():
    verts = []; faces = []; fm = []
    NR = 20
    for (y, w, zb, zk, zlo, zhi, zs, ins, top, zc, sw, su, ln) in ST:
        if isinstance(top[0], tuple): p7, p8, p9 = top
        else: p7, p8, p9 = (0.87 * w, top[0]), (0.72 * w, top[1]), (0.37 * w, top[2])
        half = [(0.0, zb), (0.55 * w, zb), (w - 0.07, zb), (w - 0.015, zk), (w, zlo), (w - 0.005, zhi), (w - ins, zs), p7, p8, p9, (0.0, zc)]
        def Y(j):
            f = (half[j][0] / w) ** 2
            return y - sw * f - su * f * (1.0 if j >= 7 else (0.5 if j == 6 else 0.0)) + ln * (half[j][1] - 0.5)
        verts += [(half[j][0], Y(j), half[j][1]) for j in range(11)] + [(-half[j][0], Y(j), half[j][1]) for j in range(9, 0, -1)]
    def gm(k):
        kk = k if k < 10 else 19 - k
        return DARK if kk <= 2 else PAINT
    for i in range(len(ST) - 1):
        for k in range(NR):
            a, b = i * NR + k, i * NR + (k + 1) % NR
            faces.append((a, b, b + NR, a + NR)); fm.append(gm(k))
    for base in (0, (len(ST) - 1) * NR):                 # the end faces, as strips from side to side
        for j in range(1, 9):
            faces.append((base + j, base + j + 1, base + 20 - (j + 1), base + 20 - j)); fm.append(DARK if j <= 2 else PAINT)
        faces.append((base, base + 1, base + 19)); fm.append(DARK)
        faces.append((base + 10, base + 11, base + 9)); fm.append(PAINT)
    ob = new_obj('shell', verts, faces, fm)
    m = ob.modifiers.new('ss', 'SUBSURF'); m.levels = 2; m.render_levels = 2
    ob = bake(ob, 'shell1')
    me = ob.data
    cs = [v.co for v in me.vertices]
    wmax = max(abs(c.x) for c in cs)
    y0, y1 = min(c.y for c in cs), max(c.y for c in cs)
    z0, z1 = min(c.z for c in cs), max(c.z for c in cs)
    for v in me.vertices:
        v.co.x *= HALFW / wmax
        v.co.y = Y_TAIL + (v.co.y - y0) * (Y_NOSE - Y_TAIL) / (y1 - y0)
        v.co.z = Z_UNDER + (v.co.z - z0) * (Z_ROOF - Z_UNDER) / (z1 - z0)
    me.update()
    return ob


def tris_of(ob):
    me = ob.data
    me.calc_loop_triangles()
    for lt in me.loop_triangles:
        yield GROUPS[lt.material_index], [me.vertices[i].co.copy() for i in lt.vertices]


LAMPS = {}
RIDGE = {}


def ridge(y):
    """Where the body side rolls over into the roof / the screens at station y: (x, z)."""
    key = round(y, 3)
    if key in RIDGE: return RIDGE[key]
    def probe(z):
        loc, n, _, _ = BVH.ray_cast(Vector((3.0, y, z)), Vector((-1.0, 0.0, 0.0)))
        if loc is None: return None, True
        return loc.x, n.z > 1.4 * n.x
    z = belt(y) + 0.015
    x, over = probe(z)
    assert x is not None, 'no body side at y %.3f' % y
    best = (x, z)
    while not over and z < 1.6:
        z2 = z + 0.01
        x2, over = probe(z2)
        if not over: z = z2; best = (x2, z2)
    lo, hi = z, z + 0.01
    for _ in range(6):
        mid = (lo + hi) / 2
        x2, ov = probe(mid)
        if ov: hi = mid
        else: lo = mid; best = (x2, mid)
    RIDGE[key] = best
    return best


def P_side(y, z, out=0.0): return Vector((side_x(y, z) + out, y, z))
def P_top(x, y, out=0.0): return Vector((x, y, top_z(x, y) + out))
def P_tail(x, z, out=0.0): return Vector((x, tail_y(x, z) - out, z))
def P_nose(x, z, out=0.0): return Vector((x, nose_y(x, z) + out, z))


QSLOPE = 0.80                   # the rear quarter window's back edge: a long point under the fastback
def win_bot(y): return belt(y) + 0.03
def win_top(y, y_end=None):
    zt = ridge(y)[1] - 0.042
    if y_end is not None: zt = min(zt, win_bot(y) + (y - y_end) * QSLOPE)
    return zt


def side_window(ys, nz, y_end=None):
    grid = []
    for y in ys:
        zb_ = win_bot(y); zt = max(win_top(y, y_end), zb_ + 0.03)
        grid.append([ray((3.0, y, lerp(zb_, zt, j / (nz - 1))), (-1, 0, 0)) for j in range(nz)])
    return grid


def screen(YB, cb, YT, ct, ns, nt, margin, half=None):
    """A screen's grid [across][up the glass]: base / top edges curved in plan, sides a margin inside
    the pillars' ridge (or at half(y) from the middle)."""
    grid = []
    for i in range(ns + 1):
        s = -1.0 + 2.0 * i / ns; row = []
        for j in range(nt + 1):
            y = lerp(YB - cb * s * s, YT - ct * s * s, j / nt)
            x = s * (half(y) if half else (ridge(y)[0] - margin))
            row.append(ray((x, y, 3.0), (0, 0, -1)))
        grid.append(row)
    return grid


def ring_cutter(rings, gfn, gcap=CARBON):
    n = len(rings[0]); verts = [p for r in rings for p in r]; faces = []; fm = []
    for i in range(len(rings) - 1):
        for k in range(n):
            a, b = i * n + k, i * n + (k + 1) % n
            faces.append((a, b, b + n, a + n))
            fm.append(gfn(sum(verts[q][2] for q in (a, b, b + n, a + n)) / 4.0))
    faces.append(tuple(range(n))); fm.append(gcap)
    faces.append(tuple(range((len(rings) - 1) * n, len(rings) * n))); fm.append(gcap)
    cutter(verts, faces, fm)


def inner_ring(y, cz, angles):
    """The body's section at y, seen from (0, y, cz), moved WALL inward."""
    pts = []
    for a in angles:
        d = Vector((math.cos(a), 0.0, math.sin(a)))
        loc = None
        for dy in (0.0, 0.0031, -0.0031):
            loc, n, _, _ = BVH.ray_cast(Vector((0.0, y + dy, cz)), d)
            if loc is not None: break
        assert loc is not None, 'cabin ray misses at y %.2f angle %.2f' % (y, a)
        if n.dot(d) < 0.0: n = -n
        npv = Vector((n.x, 0.0, n.z)); l = npv.length
        if l < 0.35: p = loc - d * WALL
        else: p = loc - npv / l * min(WALL / l, 0.11)
        pts.append(Vector((p.x, y, p.z)))
    return pts


def box_cutter(lo, hi, g):
    x0, y0, z0 = lo; x1, y1, z1 = hi
    V = [(x0, y0, z0), (x1, y0, z0), (x1, y1, z0), (x0, y1, z0), (x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1)]
    F = [(0, 1, 2, 3), (4, 7, 6, 5), (0, 4, 5, 1), (1, 5, 6, 2), (2, 6, 7, 3), (3, 7, 4, 0)]
    cutter(V, F, g)


GRILLE = (0.78, 0.565, 0.755)            # the grille's opening: half width, bottom, top
HEAD_X, HEAD_Z, HEAD_R = (0.52, 0.685), 0.66, 0.068
TAILP = (0.80, 0.635, 0.865)             # the tail panel's recess
TAIL_LAMPS = [(0.19 + 0.195 * k, 0.19 + 0.195 * k + 0.17) for k in range(3)]
TAIL_Z = (0.69, 0.81)
DOOR_Y0, DOOR_Y1 = HIP[1] + 1.05, HIP[1] - 0.50       # the engine's door: from 1.05 m ahead of the hip to 0.5 m behind
SILL_Z = 0.305


def build_shell():
    """The subdivided hull with every opening cut into it; fills BVH (the uncut surface)."""
    global BVH
    body = make_shell()
    BVH = bvh_of(body.data)
    for y in (2.2, 1.9, 1.4, 1.0, 0.6, 0.5, 0.4, 0.2, 0.0, -0.4, -0.8, -1.1, -1.45, -1.8, -2.1, -2.3, -2.45):
        r = ridge(y) if -1.6 < y < 0.5 else (0, 0)
        print('CAR probe y %.2f: top centre %.3f, top at x 0.5 %.3f, half width at z 0.6 %.3f, at belt %.3f, ridge x %.3f z %.3f'
              % (y, top_z(0.0, y), top_z(0.5, y), side_x(y, 0.6), side_x(y, min(belt(y), top_z(0.0, y) - 0.08)), r[0], r[1]))

    # ---------------------------------------------------------------- the cabin: three overlapping hollows
    def gcab(z): return RUBBER if z < FLOOR + 0.035 else (DASH if z < 0.87 else CARBON)
    N = 72
    ang = [TAU * (k + 0.5) / N for k in range(N)]
    ring_cutter([inner_ring(y, 0.60, ang) for y in (0.50, 0.40, 0.25, 0.08, -0.10, -0.30, -0.50, -0.70, -0.88, -0.97)], gcab)
    box_cutter((-0.56, -1.50, FLOOR), (0.56, -0.94, 0.86), CARBON)                  # between the rear wheel housings
    ang = [0.02] + [math.pi * k / 27 for k in range(1, 27)] + [math.pi - 0.02]
    ring_cutter([inner_ring(y, zf, ang) for y, zf in ((-0.94, 0.82), (-1.15, 0.82), (-1.44, 0.82), (-1.50, 0.90), (-1.65, 0.90),
                                                      (-1.78, 0.90), (-1.90, 0.90))], lambda z: CARBON)
    # ---------------------------------------------------------------- wheel housings
    for yc, R, A, x0 in ((AXF, WRF, ARCHF, 0.56), (AXR, WRR, ARCHR, 0.60)):
        n = 48; V = []
        for x in (x0, 1.3):
            V += [(x, yc + A * math.cos(TAU * i / n), R + A * math.sin(TAU * i / n)) for i in range(n)]
        F = [(i, (i + 1) % n, n + (i + 1) % n, n + i) for i in range(n)] + [tuple(range(n)), tuple(range(n, 2 * n))]
        cutter(V, F, DARK, True)
    # ---------------------------------------------------------------- window openings
    y = 0.50
    while win_top(y) - win_bot(y) < 0.035: y -= 0.01
    gf = side_window([lerp(y, DOOR_Y1 + 0.03, i / 17) for i in range(18)], 7)
    y = -1.20
    while win_top(y - 0.01, -1.62) - win_bot(y - 0.01) > 0.035: y -= 0.01
    gr = side_window([lerp(DOOR_Y1 - 0.03, y, i / 9) for i in range(10)], 7, -1.62)
    for g2 in (gf, gr): slab(g2, (1, 0, 0), 0.05, 0.12, RUBBER, RUBBER, True)
    gw = screen(0.45, 0.07, 0.03, 0.06, 16, 8, 0.0, half=lambda yy: min(ridge(yy)[0] - 0.07, 0.72))
    gb = screen(-1.86, -0.06, -0.93, -0.05, 14, 10, 0.0, half=lambda yy: lerp(0.60, 0.665, (-0.93 - yy) / 0.93))
    for g2 in (gw, gb): slab(g2, (0, 0, 1), 0.05, 0.12, RUBBER, RUBBER)
    LAMPS.update(gf=gf, gr=gr, gw=gw, gb=gb)
    print('CAR side glass: front y %.2f..%.2f, rear ..%.2f; height at the driver %.3f' % (gf[0][0].y, gf[-1][0].y, gr[-1][0].y, gf[12][-1].z - gf[12][0].z))
    # ---------------------------------------------------------------- the nose: a full-width recessed grille, an intake under the bumper
    gx, gz0, gz1 = GRILLE
    grid = cast_grid(bilin((-gx, gz0), (gx, gz0), (gx, gz1), (-gx, gz1), (1, 4.0)), 25, 5, (0, -1, 0))
    slab(grid, (0, 1, 0), 0.05, 0.06, DARK, DARK)
    LAMPS['grille'] = grid
    g2 = cast_grid(bilin((-0.42, 0.315), (0.42, 0.315), (0.45, 0.385), (-0.45, 0.385), (1, 4.0)), 9, 4, (0, -1, 0))
    slab(g2, (0, 1, 0), 0.05, 0.05, DARK, DARK)
    # ---------------------------------------------------------------- the tail: a full-width recessed panel
    tx, tz0, tz1 = TAILP
    grid = cast_grid(bilin((-tx, tz0), (tx, tz0), (tx, tz1), (-tx, tz1), (1, -4.0)), 25, 5, (0, 1, 0))
    slab(grid, (0, -1, 0), 0.05, 0.025, DARK, DARK)
    LAMPS['tail'] = grid
    # ---------------------------------------------------------------- panel gaps
    groove([P_side(DOOR_Y0, belt(DOOR_Y0) - 0.005), P_side(DOOR_Y0, SILL_Z), P_side(DOOR_Y1, SILL_Z), P_side(DOOR_Y1, win_bot(DOOR_Y1) + 0.01)],
           False, mirror=True, radius=0.05)
    groove([P_top(0.78, 0.535), P_top(0.80, 1.40), P_top(0.79, 2.00), P_top(0.70, 2.24), P_top(-0.70, 2.24), P_top(-0.79, 2.00),
            P_top(-0.80, 1.40), P_top(-0.78, 0.535)], True, radius=0.08)
    groove([P_top(0.63, -1.95), P_top(0.65, -2.43), P_top(-0.65, -2.43), P_top(-0.63, -1.95)], True, radius=0.05)
    body = apply_cuts(body, 'shell3')
    return body


# ================================================================== the body
def seat_loft(xc, path, par):
    """A seat as one skin: path = (y, z) of its surface from the cushion's front edge up to the top of
    the back; par = (half width, bolster height, thickness) at each point."""
    rings = []
    for i, ((y, z), (W, B, th)) in enumerate(zip(path, par)):
        a = Vector(path[max(i - 1, 0)]); b = Vector(path[min(i + 1, len(path) - 1)])
        t = (b - a).normalized(); n = Vector((t.y, -t.x))
        bw = min(0.07, W * 0.32); gap = min(0.04, W * 0.16)
        sec = [(-W, -th), (-W, B * 0.7), (-W + 0.02, B), (-W + bw * 0.65, B), (-W + bw, B * 0.4), (-W + bw + gap, 0.0), (0.0, 0.0),
               (W - bw - gap, 0.0), (W - bw, B * 0.4), (W - bw * 0.65, B), (W - 0.02, B), (W, B * 0.7), (W, -th)]
        rings.append([(xc + s, y + n.x * h, z + n.y * h) for s, h in sec])
    gs = [CARBON] + [SEAT] * 10 + [CARBON, CARBON]
    with smooth(50.0):
        loft(gs, rings, (SEAT, SEAT))


def headrest(x, y, z):
    with smooth(60.0):
        ball(SEAT, (x, y, z), 1.0, 12, 8, (0.10, 0.045, 0.068))
    for dx in (-0.045, 0.045):
        cyl(METAL, (x + dx, y + 0.012, z - 0.13), (x + dx, y, z - 0.03), 0.006, 6, False)


def front_seat(xc):
    """A low-backed bucket seat with a small headrest."""
    S = SEAT_TOP; dy = HIP[1] + 0.03
    path = [(0.36, S - 0.045), (0.325, S - 0.004), (0.15, S), (-0.03, S - 0.004), (-0.14, S + 0.004), (-0.20, S + 0.07), (-0.245, S + 0.22),
            (-0.295, S + 0.40), (-0.325, S + 0.50), (-0.34, S + 0.545), (-0.347, S + 0.565)]
    par = [(0.235, 0.015, 0.075), (0.25, 0.035, 0.105), (0.25, 0.04, 0.105), (0.25, 0.04, 0.10), (0.25, 0.045, 0.10), (0.25, 0.06, 0.09),
           (0.25, 0.065, 0.08), (0.245, 0.055, 0.07), (0.225, 0.035, 0.06), (0.20, 0.02, 0.055), (0.17, 0.006, 0.045)]
    seat_loft(xc, [(y + dy, z) for y, z in path], par)
    headrest(xc, dy - 0.385, S + 0.665)
    # the pleats across the cushion and the back, the base on its runners
    for y in (0.24, 0.13, 0.02):
        obox(CARBON, (xc - 0.13, y + dy, S + 0.0005), (xc + 0.13, y + dy, S + 0.0005), 0.006, 0.004, (0, 0, 1))
    cbox(CARBON, (xc - 0.215, dy - 0.15, FLOOR - 0.005), (xc + 0.215, dy + 0.30, S - 0.085), 0.012)
    cyl(METAL, (xc - 0.262 if xc < 0 else xc + 0.262, dy - 0.19, S - 0.02), (xc - 0.250 if xc < 0 else xc + 0.250, dy - 0.19, S - 0.02), 0.022, 10)   # the back's tilt knob


def rear_bench():
    S = SEAT_TOP + 0.02
    path = [(-0.90, S - 0.05), (-0.93, S - 0.004), (-1.08, S), (-1.20, S - 0.006), (-1.27, S + 0.004), (-1.315, S + 0.07), (-1.355, S + 0.20),
            (-1.40, S + 0.34), (-1.43, S + 0.43), (-1.45, S + 0.49)]
    par = [(0.52, 0.012, 0.09), (0.53, 0.03, 0.12), (0.53, 0.035, 0.125), (0.53, 0.035, 0.125), (0.53, 0.035, 0.12), (0.53, 0.05, 0.10),
           (0.53, 0.055, 0.09), (0.53, 0.05, 0.08), (0.52, 0.03, 0.06), (0.51, 0.008, 0.045)]
    seat_loft(0.0, path, par)
    obox(CARBON, (0.0, -0.94, S + 0.002), (0.0, -1.25, S - 0.002), 0.008, 0.006, (0, 0, 1))      # the seam between the two places
    obox(CARBON, (0.0, -1.325, S + 0.10), (0.0, -1.44, S + 0.46), 0.008, 0.006, (0, 1, 0.3))
    box(CARBON, (-0.53, -1.27, FLOOR - 0.005), (0.53, -0.93, S - 0.10), '-z')                    # the bench's base


def split_x(tris, xp):
    """Cut every triangle that crosses the plane x = xp in two along it (a shared edge is cut at
    the same point from both sides, so the skin stays closed)."""
    out = []
    for g, P in tris:
        d = [p.x - xp for p in P]
        if min(d) > -1e-6 or max(d) < 1e-6:
            out.append((g, P)); continue
        A = []; B = []
        for k in range(3):
            p, q = P[k], P[(k + 1) % 3]; dp, dq = d[k], d[(k + 1) % 3]
            if dp >= 0.0: A.append(p)
            if dp <= 0.0: B.append(p)
            if (dp > 0.0 and dq < 0.0) or (dp < 0.0 and dq > 0.0):
                lo_, hi_ = (p, q) if tuple(p) < tuple(q) else (q, p)
                t = (xp - lo_.x) / (hi_.x - lo_.x)
                m = lo_.lerp(hi_, t); m.x = xp
                A.append(m); B.append(m.copy())
        for poly in (A, B):
            for k in range(1, len(poly) - 1): out.append((g, [poly[0], poly[k], poly[k + 1]]))
    return out


def build_body():
    body = build_shell()
    # ---------------------------------------------------------------- the hull
    # THE STRIPES: the finished skin's triangles cut along the stripes' four edges, the painted
    # pieces between them on top of the car (bonnet, roof, boot lid) given the stripe's group.
    # They are the skin itself, so they bend with it.
    tl = list(tris_of(body))
    for xp in (-STRIPE_OUT, -STRIPE_IN, STRIPE_IN, STRIPE_OUT): tl = split_x(tl, xp)
    with smooth(38.0, 'box'):
        for g, P in tl:
            if g == PAINT:
                c = (P[0] + P[1] + P[2]) / 3.0
                n = (P[1] - P[0]).cross(P[2] - P[0])
                if STRIPE_IN < abs(c.x) < STRIPE_OUT and c.z > 0.6 and n.length > 1e-12 and n.z / n.length > 0.55: g = STRIPE
            tri(g, P)
    hull = bounds(G)
    X1 = Vector((1, 0, 0)); Y1 = Vector((0, 1, 0)); Z1 = Vector((0, 0, 1))

    def sheet(g, grid, off, two=True, sm=60.0):
        with smooth(sm, 'box'):
            for i in range(len(grid) - 1):
                for j in range(len(grid[0]) - 1):
                    a, b, c, d = [p + off for p in (grid[i][j], grid[i + 1][j], grid[i + 1][j + 1], grid[i][j + 1])]
                    if two: quad2(g, a, b, c, d)
                    else: quad_out(g, a, b, c, d, (a + c) / 2 - off.normalized())

    def border(grid):
        return [r[0] for r in grid] + list(grid[-1][1:]) + [r[-1] for r in reversed(grid[:-1])] + list(reversed(grid[0][1:-1]))

    # ---------------------------------------------------------------- glazing, flush with the body; bright surrounds
    gf, gr, gw, gb = LAMPS['gf'], LAMPS['gr'], LAMPS['gw'], LAMPS['gb']
    for m in (IDN, MIR):
        with xf(m):
            sheet(GLASS, gf, -X1 * 0.003); sheet(GLASS, gr, -X1 * 0.003)
            sheet(METAL, [gf[-1], gr[0]], X1 * 0.003, False)                 # the slim bright post between door glass and quarter glass
            loop = [r[0] for r in gf] + [r[0] for r in gr] + [r[-1] for r in reversed(gr)] + [r[-1] for r in reversed(gf)]
            with smooth(70.0):
                pipe(METAL, [p + X1 * 0.001 for p in loop], 0.007, 6, closed=True)
                pipe(METAL, [p + X1 * 0.002 for p in gf[5]], 0.005, 6)       # the quarter light's frame
    sheet(GLASS, gw, -Z1 * 0.003); sheet(GLASS, gb, -Z1 * 0.003)
    with smooth(70.0):
        pipe(METAL, [p + Z1 * 0.001 for p in border(gw)], 0.007, 6, closed=True)
        pipe(METAL, [p + Z1 * 0.001 for p in border(gb)], 0.007, 6, closed=True)
    # wipers, parked along the windscreen's lower edge
    ns = len(gw) - 1
    gn = (gw[ns // 2][2] - gw[ns // 2][0]).cross(X1).normalized()
    if gn.z < 0: gn = -gn
    for i0, i1, ip in ((2, 8, 8), (9, 14, 14)):
        pts = [gw[i][0].lerp(gw[i][1], 0.75) + gn * 0.016 for i in range(i0, i1 + 1)]
        with smooth(70.0):
            pipe(RUBBER, pts, 0.006, 6)
        piv = gw[ip][0] + Vector((0.03, 0.03, 0.0)); piv.z = top_z(piv.x, piv.y) + 0.004
        cyl(METAL, piv - Z1 * 0.01, piv + Z1 * 0.014, 0.011, 10)
        mid = pts[len(pts) // 2] + gn * 0.010
        obox(METAL, piv + Z1 * 0.012, mid, 0.012, 0.005, gn)
    # the mirror on the windscreen
    zh = top_z(0.0, -0.04) - WALL
    cbox(CARBON, (-0.10, -0.05, zh - 0.10), (0.10, -0.03, zh - 0.045), 0.006)
    cyl(METAL, (0.0, -0.035, zh - 0.06), (0.0, -0.01, zh + 0.01), 0.008, 8)

    # ---------------------------------------------------------------- the nose: four round lamps in a dark grille
    gx, gz0, gz1 = GRILLE
    def gfloor(x, z): return nose_y(x, z) - 0.06
    for m in (IDN, MIR):
        with xf(m):
            for kx, x in enumerate(HEAD_X):                                   # inner pair = high beams (lens only), outer pair = low beams
                r = HEAD_R
                with xf(T(x, gfloor(x, HEAD_Z) - 0.002, HEAD_Z) @ RX(rad(-90.0))):
                    lathe(METAL, [(r + 0.013, 0.0), (r + 0.013, 0.040), (r + 0.006, 0.047), (r, 0.042)], 24)
                    sealed_beam(r, 0.042, 's_light_lens', 's_light' if kx == len(HEAD_X) - 1 else 's_light_lens')
            # the indicator under the bumper
            yb = nose_y(0.63, 0.352)
            cbox('s_light_amber', (0.56, yb - 0.012, 0.332), (0.70, yb + 0.006, 0.372), 0.005)
            cbox(METAL, (0.553, yb - 0.014, 0.325), (0.707, yb + 0.001, 0.379), 0.005)
    xb = HEAD_X[0] - HEAD_R - 0.035
    for k in range(7):                                                       # the grille's bars between the lamps: dark, one bright
        z = lerp(gz0 + 0.02, gz1 - 0.02, k / 6)
        g = METAL if k == 3 else CARBON
        for x0, x1 in ((-xb, 0.0), (0.0, xb)):
            obox(g, (x0, gfloor(x0, z) + (0.034 if k == 3 else 0.028), z), (x1, gfloor(x1, z) + (0.034 if k == 3 else 0.028), z), 0.03, 0.010 if k == 3 else 0.008, (0, 0, 1))
    for x in (-xb, 0.0, xb):
        obox(CARBON, (x, gfloor(x, gz0) + 0.03, gz0 + 0.004), (x, gfloor(x, gz1) + 0.03, gz1 - 0.004), 0.012, 0.034, (0, 1, 0))
    with smooth(70.0):
        pipe(METAL, [p + Y1 * 0.001 for p in border(LAMPS['grille'])], 0.007, 6, closed=True)

    # ---------------------------------------------------------------- bumpers: slim bright blades round the corners
    def blade(z, sg, h=0.085, depth=0.042):
        C = Vector((0.0, (Y_NOSE if sg > 0 else Y_TAIL) - sg * 0.85, z))
        n = 73; rings = []
        for i in range(n):
            a = rad(lerp(-67.0, 67.0, i / (n - 1)))
            d = Vector((math.sin(a), sg * math.cos(a), 0.0))
            loc, nr, _, _ = BVH.ray_cast(C, d)
            assert loc is not None, 'bumper ray misses'
            if nr.dot(d) < 0.0: nr = -nr
            o = Vector((nr.x, nr.y, 0.0))
            o = o.normalized() if o.length > 0.2 else d
            e = min(1.0, 0.45 + 0.55 * min(i, n - 1 - i) / 4.0)              # the ends taper
            b = loc - o * 0.008
            hh = h * (0.6 + 0.4 * e) / 2; dd = depth * e
            rings.append([b - Z1 * hh, b + o * dd * 0.65 - Z1 * hh, b + o * dd - Z1 * hh * 0.45, b + o * dd + Z1 * hh * 0.45,
                          b + o * dd * 0.65 + Z1 * hh, b + Z1 * hh])
        with smooth(50.0):
            loft(METAL, rings, (METAL, METAL))
    blade(0.475, 1.0)
    blade(0.478, -1.0)

    # ---------------------------------------------------------------- the tail panel: three red lamps a side, the fuel cap between
    def tfloor(x, z): return tail_y(x, z) + 0.025
    zc = (TAIL_Z[0] + TAIL_Z[1]) / 2
    for m in (IDN, MIR):
        with xf(m):
            for k, (x0, x1) in enumerate(TAIL_LAMPS):
                yf = tfloor((x0 + x1) / 2, zc)
                ya, yb = yf - 0.021, yf + 0.004                             # the lens's face / its back, inside the frame
                z0, z1 = TAIL_Z
                if k == len(TAIL_LAMPS) - 1:                                 # outer: tail, with a narrow amber indicator at its outer end
                    xs = x1 - 0.030
                    cbox('s_light_red', (x0, ya, z0), (xs - 0.002, yb, z1), 0.004)
                    cbox('s_light_amber', (xs + 0.002, ya, z0), (x1, yb, z1), 0.004)
                    box(METAL, (xs - 0.002, ya - 0.0015, z0 + 0.002), (xs + 0.002, yb, z1 - 0.002), '+y')
                elif k == 0:                                                 # inner: tail over a white reverse window
                    zs = z0 + (z1 - z0) / 3
                    cbox('s_light_red', (x0, ya, zs + 0.002), (x1, yb, z1), 0.004)
                    cbox('s_light_rev', (x0, ya, z0), (x1, yb, zs - 0.002), 0.004)
                else:                                                        # middle: the brake light
                    cbox('s_light_brake', (x0, ya, z0), (x1, yb, z1), 0.006)
                for t in (1 / 3, 2 / 3):                                     # thin bright bars across the lens
                    zb = lerp(z0, z1, t)
                    box(METAL, (x0 + 0.002, ya - 0.0025, zb - 0.002), (x1 - 0.002, yb, zb + 0.002), '+y')
                cbox(METAL, (x0 - 0.009, yf - 0.012, TAIL_Z[0] - 0.009), (x1 + 0.009, yf + 0.004, TAIL_Z[1] + 0.009), 0.005)
            # twin exhaust tips under the bumper
            with xf(T(0.50, Y_TAIL + 0.11, 0.285) @ RX(rad(90.0))):
                lathe(METAL, [(0.036, -0.30), (0.036, 0.062), (0.031, 0.062), (0.031, 0.010)], 20)
                lathe(DARK, [(0.031, 0.010), (0.0, 0.010)], 20)
    with xf(T(0.0, tfloor(0.0, zc), zc) @ RX(rad(90.0))):                    # the fuel cap: a plain bright disc
        lathe(METAL, [(0.062, -0.004), (0.062, 0.014), (0.054, 0.020), (0.020, 0.023), (0.0, 0.0235)], 28)
        obox(METAL, (-0.045, 0.0, 0.026), (0.045, 0.0, 0.026), 0.016, 0.008, (0, 0, 1), 0.003)
    with smooth(70.0):
        pipe(METAL, [p - Y1 * 0.001 for p in border(LAMPS['tail'])], 0.006, 6, closed=True)

    # ---------------------------------------------------------------- the bonnet scoop: stripes over it, a dark mouth
    SY = [0.64, 0.72, 0.82, 0.95, 1.10, 1.26]
    SH = [-0.003, 0.012, 0.030, 0.044, 0.048, 0.048]
    SW = [0.215, 0.238, 0.252, 0.258, 0.258, 0.252]
    rings = []
    for y, h, w in zip(SY, SH, SW):
        ring = []
        for x, f in ((-w, None), (-w + 0.012, 0.80), (-STRIPE_OUT, 1.0), (-STRIPE_IN, 1.04), (STRIPE_IN, 1.04), (STRIPE_OUT, 1.0), (w - 0.012, 0.80), (w, None)):
            ring.append(Vector((x, y, top_z(x, y) + (-0.004 if f is None else h * f))))
        rings.append(ring)
    with smooth(50.0, 'box'):
        loft([PAINT, PAINT, STRIPE, PAINT, STRIPE, PAINT, PAINT], rings, closed=False)
    R5 = rings[-1]; y = SY[-1]; wo = SW[-1] - 0.030
    zo0 = max(p.z for p in (R5[0], R5[-1])) + 0.012; zo1 = R5[2].z - 0.012
    ref = Vector((0.0, y - 0.2, zo0))
    H = [Vector((max(-wo, min(wo, p.x)), y, zo1)) for p in R5]
    for k in range(1, 6): quad_out(PAINT, R5[k], R5[k + 1], H[k + 1], H[k], ref)
    quad_out(PAINT, R5[0], R5[1], Vector((-wo, y, zo1)), Vector((-wo, y, zo0)), ref)
    quad_out(PAINT, R5[7], R5[6], Vector((wo, y, zo1)), Vector((wo, y, zo0)), ref)
    quad_out(PAINT, R5[0], Vector((-wo, y, zo0)), Vector((wo, y, zo0)), R5[7], ref)
    box(DARK, (-wo, y - 0.07, zo0), (wo, y, zo1), '+y', inv=True)

    # ---------------------------------------------------------------- door handles, mirrors, sill strips
    for m in (IDN, MIR):
        with xf(m):
            yh = DOOR_Y1 + 0.10; zh = belt(yh) - 0.065
            a = P_side(yh, zh, 0.016); b = P_side(yh + 0.12, zh, 0.016)
            obox(METAL, a, b, 0.010, 0.022, (0, 0, 1), 0.003)
            for p in (a.lerp(b, 0.12), a.lerp(b, 0.88)):
                cyl(METAL, p - X1 * 0.024, p, 0.006, 6, False)
            cyl(METAL, P_side(yh - 0.035, zh, -0.004), P_side(yh - 0.035, zh, 0.007), 0.011, 10)      # the lock
            # a round bright mirror on a stalk (its head wholly outside the hull's width + 3 cm: the engine's rule for a mirror)
            my = 0.30; mz = belt(my) - 0.01
            p0 = P_side(my, mz, -0.01)
            hc = Vector((HALFW + 0.036 + 0.052, my - 0.01, mz + 0.085))
            with smooth(60.0):
                pipe(METAL, [p0, p0 + Vector((0.035, -0.004, 0.045)), hc - Vector((0.04, 0, 0.02))], 0.011, 8)
                ball(METAL, hc, 1.0, 14, 10, (0.052, 0.024, 0.046))
            # the sill strip between the wheels
            ys = [lerp(AXF - ARCHF - 0.04, AXR + ARCHR + 0.04, i / 24) for i in range(25)]
            with smooth(60.0):
                pipe(METAL, [P_side(yy, 0.268, 0.004) for yy in ys], 0.013, 6)

    # ---------------------------------------------------------------- the cabin
    front_seat(-SEAT_X); front_seat(SEAT_X)
    rear_bench()
    # dashboard: one skin from door to door, its top following the base of the windscreen
    DF = STEER_HUB[1] + 0.19                                                 # the dash's face
    rings = []
    for i in range(17):
        x = -0.84 + 1.68 * i / 16
        zt = top_z(x, 0.50) - 0.045
        zr = 0.84
        prof = [(0.50, zt), (DF + 0.09, zr), (DF + 0.025, zr - 0.012), (DF, zr - 0.05), (DF - 0.01, 0.66), (DF + 0.005, 0.58), (DF + 0.08, 0.53), (0.50, 0.52)]
        rings.append([(x, y, z) for y, z in prof])
    with smooth(50.0):
        loft(DASH, rings, (DASH, DASH))
    dx = -SEAT_X; GZ = 0.76
    arch_o = [(dx + 0.215 * math.cos(math.pi * k / 16), GZ - 0.01 + 0.105 * math.sin(math.pi * k / 16)) for k in range(17)]
    arch_i = [(dx + 0.203 * math.cos(math.pi * k / 16), GZ - 0.01 + 0.093 * math.sin(math.pi * k / 16)) for k in range(17)]
    with smooth(50.0):
        with xf(PY):
            prism(DASH, arch_o + arch_i[::-1], DF - 0.045, DF + 0.13)       # the hood over the two dials
            prism(CARBON, arch_i, DF + 0.002, DF + 0.02)                    # the panel the dials sit on
    gauge(dx - 0.095, DF + 0.002, GZ + 0.028, 0.058, 110.0)
    gauge(dx + 0.095, DF + 0.002, GZ + 0.028, 0.058, 200.0)
    cbox(METAL, (-0.84, DF - 0.014, 0.735), (0.84, DF - 0.004, 0.747), 0.003)       # a bright line across the dash
    cbox(CARBON, (-0.115, DF - 0.013, 0.60), (0.115, DF + 0.01, 0.70), 0.006)       # the radio: a dark face in a bright frame, two knobs
    cbox(METAL, (-0.123, DF - 0.009, 0.592), (0.123, DF + 0.012, 0.708), 0.006)
    for x in (-0.085, 0.085): cyl(METAL, (x, DF - 0.008, 0.65), (x, DF - 0.030, 0.65), 0.015, 12, (False, True))
    for x in (-0.03, 0.0, 0.03): cyl(METAL, (x, DF - 0.002, 0.555), (x, DF - 0.022, 0.555), 0.009, 8, (False, True))      # heater pulls
    cbox(CARBON, (0.18, DF - 0.012, 0.61), (0.70, DF - 0.004, 0.72), 0.004)         # the glove box's lid and its button
    cyl(METAL, (0.44, DF - 0.008, 0.70), (0.44, DF - 0.018, 0.70), 0.010, 10, (False, True))
    # steering column and the indicator stalk
    t = rad(STEER_TILT)
    hub = Vector(STEER_HUB); A = Vector((0.0, -math.cos(t), math.sin(t)))   # the column's axis, toward the driver
    cyl(METAL, hub - A * 0.34, hub - A * (STEER_DISH + 0.04), 0.030, 14)
    with xf(T(*STEER_HUB) @ RX(-t)):
        cyl(METAL, (-0.03, 0.165, -0.010), (-0.165, 0.150, 0.004), 0.005, 6)
        ball(DASH, (-0.165, 0.150, 0.004), 0.011, 8, 6)
    # the tunnel with the shifter - a white ball on a bright stick - and the handbrake
    with xf(PX):
        prism(DASH, [(DF + 0.03, FLOOR - 0.005), (DF + 0.03, 0.50), (DF - 0.05, 0.44), (-0.03, 0.375), (-0.72, 0.36), (-0.74, FLOOR - 0.005)],
              -0.10, 0.10, 0.012)
    SHY = HIP[1] + 0.38
    cbox(METAL, (-0.055, SHY - 0.075, 0.366), (0.055, SHY + 0.075, 0.378), 0.004)
    with xf(T(0.0, SHY, 0.376)):
        with smooth(50.0):
            lathe(CARBON, [(0.042, 0.0), (0.030, 0.022), (0.014, 0.050), (0.0, 0.052)], 14)
    cyl(METAL, (0.0, SHY, 0.39), (0.0, SHY - 0.055, 0.585), 0.0065, 8)
    with smooth(70.0):
        ball('s_gauge', (0.0, SHY - 0.058, 0.602), 0.028, 12, 8)
    cyl(METAL, (0.0, HIP[1] - 0.16, 0.365), (0.0, HIP[1] + 0.03, 0.435), 0.008, 8)
    cyl(DASH, (0.0, HIP[1] + 0.03, 0.435), (0.0, HIP[1] + 0.12, 0.468), 0.014, 10)
    cyl(METAL, (0.0, HIP[1] + 0.12, 0.468), (0.0, HIP[1] + 0.128, 0.471), 0.008, 8)
    # door trims: a raised panel in the seats' colour, arm rest, pull, window winder; the rear quarter's arm rest
    for sx in (-1, 1):
        y0, y1 = DOOR_Y1 + 0.07, DOOR_Y0 - 0.20
        xi = min(side_x(lerp(y0, y1, k / 8), zz) for k in range(9) for zz in (0.46, 0.60, 0.72)) - WALL
        cbox(SEAT, (sx * (xi - 0.012), y0, 0.40), (sx * (xi + 0.03), y1, 0.74), 0.008)
        cbox(METAL, (sx * (xi - 0.015), y0 + 0.02, 0.745), (sx * (xi + 0.03), y1 - 0.02, 0.757), 0.003)
        ya = HIP[1]
        cbox(DASH, (sx * (xi - 0.075), ya - 0.22, 0.555), (sx * (xi + 0.01), ya + 0.33, 0.61), 0.014)
        cyl(METAL, (sx * (xi - 0.012), ya + 0.42, 0.67), (sx * (xi - 0.035), ya + 0.42, 0.67), 0.013, 10)                # door release
        obox(METAL, (sx * (xi - 0.032), ya + 0.42, 0.67), (sx * (xi - 0.032), ya + 0.50, 0.675), 0.008, 0.014, (0, 0, 1), 0.002)
        cyl(METAL, (sx * (xi - 0.012), ya + 0.52, 0.50), (sx * (xi - 0.034), ya + 0.52, 0.50), 0.015, 10)                # window winder
        obox(METAL, (sx * (xi - 0.030), ya + 0.52, 0.50), (sx * (xi - 0.030), ya + 0.47, 0.435), 0.007, 0.012, (0, 0, 1), 0.002)
        ball(DASH, (sx * (xi - 0.045), ya + 0.47, 0.435), 0.013, 8, 6)
    # pedals: clutch, brake, gas; the dipper switch as the left foot's rest
    for x0, x1, z0 in ((-0.555, -0.495, 0.31), (-0.445, -0.365, 0.31), (-0.305, -0.25, 0.27)):
        with xf(T((x0 + x1) / 2, PEDAL_Y, z0 + 0.06) @ RX(rad(-20.0))):
            cbox(METAL, (-(x1 - x0) / 2, -0.008, -0.055), ((x1 - x0) / 2, 0.004, 0.055), 0.003)
        cyl(METAL, ((x0 + x1) / 2, PEDAL_Y, z0 + 0.07), ((x0 + x1) / 2, PEDAL_Y + 0.07, z0 + 0.16), 0.007, 6)
    cbox(METAL, (-0.70, PEDAL_Y - 0.01, FLOOR + 0.02), (-0.62, PEDAL_Y + 0.01, FLOOR + 0.15), 0.004)
    return hull


# ================================================================== build, check, write
build_wheel(WRF, WWF, RIMF); WHEEL = take()
build_wheel(WRR, WWR, RIMR); WHEEL_R = take()
build_steering(); STEER = take()
HULL = build_body(); BODY = take()


def ntri(groups): return sum(len(v) for v in groups.values()) // 3

print('CAR body %d tris %s' % (ntri(BODY), {g: len(v) // 3 for g, v in sorted(BODY.items())}))
print('CAR wheel %d tris %s' % (ntri(WHEEL), {g: len(v) // 3 for g, v in sorted(WHEEL.items())}))
print('CAR wheel_rear %d tris %s' % (ntri(WHEEL_R), {g: len(v) // 3 for g, v in sorted(WHEEL_R.items())}))
print('CAR steering %d tris %s' % (ntri(STEER), {g: len(v) // 3 for g, v in sorted(STEER.items())}))
for wh, R_, W_ in ((WHEEL, WRF, WWF), (WHEEL_R, WRR, WWR)):
    wlo, whi = bounds(wh)
    for i in range(3): assert abs(wlo[i] + whi[i]) * 0.5 < 0.005, 'wheel not centred on the origin'
    wr = max(math.hypot(p.y, p.z) for v in wh.values() for p, _, _ in v)
    assert abs(wr - R_) < 0.005, 'wheel radius %.4f' % wr
    assert abs((whi.x - wlo.x) - W_) < 0.005, 'tyre width %.4f' % (whi.x - wlo.x)
assert list(WHEEL.keys()) == list(WHEEL_R.keys()), 'the two wheels must have the same groups in the same order'
slo, shi = bounds(STEER)
for i in (0, 2): assert abs(slo[i] + shi[i]) * 0.5 < 0.005, 'steering wheel not centred'
blo, bhi = HULL                                          # the hull alone (without mirrors, bumpers)
flo, fhi = bounds(BODY)
L_, W_, H_ = bhi.y - blo.y, bhi.x - blo.x, bhi.z
HEADLINER = top_z(HIP[0], HIP[1] - 0.25) - WALL
print('CAR hull L %.3f W %.3f H %.3f, clearance %.3f, full bounds %s %s' % (L_, W_, H_, blo.z, tuple(flo), tuple(fhi)))
print('CAR cushion top %.3f, headliner over the driver %.3f (%.3f above the cushion)' % (SEAT_TOP, HEADLINER, HEADLINER - SEAT_TOP))
assert abs(L_ - 4.85) < 0.02, 'length %.3f' % L_
assert abs(W_ - 1.92) < 0.01, 'width %.3f' % W_
assert abs(H_ - 1.33) < 0.01, 'height %.3f' % H_
assert 0.16 <= blo.z <= 0.18, 'ground clearance %.3f' % blo.z
assert HEADLINER - SEAT_TOP >= 0.88, 'head room %.3f' % (HEADLINER - SEAT_TOP)
NEED = {'body': ['s_paint', 's_paint_dark', 's_carbon', 's_glass', 's_seat', 's_dash', 's_metal', 's_rubber', 's_light', 's_light_red',
                 's_light_amber', 's_gauge', STRIPE, 's_light_lens', 's_light_brake', 's_light_rev'],
        'wheel': ['s_tyre', 's_rim', 's_brake', 's_metal'], 'wheel_rear': ['s_tyre', 's_rim', 's_brake', 's_metal'],
        'steering': ['s_dash', 's_carbon', 's_metal']}
for nm, grp in (('body', BODY), ('wheel', WHEEL), ('wheel_rear', WHEEL_R), ('steering', STEER)):
    for g in NEED[nm]: assert len(grp.get(g, [])) >= 3, '%s: group %s is empty' % (nm, g)
    for g, v in grp.items(): assert len(v) >= 3 and g in GROUPS
    write_mesh(nm, grp)
assert ntri(BODY) <= 52000, 'body triangles %d' % ntri(BODY)
assert ntri(WHEEL) <= 8000 and ntri(WHEEL_R) <= 8000, 'wheel triangles %d' % ntri(WHEEL)
assert ntri(STEER) <= 3000, 'steering triangles %d' % ntri(STEER)

t_ = rad(STEER_TILT)
HX = (HEAD_X[0] + HEAD_X[1]) / 2
HEAD = Vector((HX, nose_y(HX, HEAD_Z), HEAD_Z))
TX = (TAIL_LAMPS[0][0] + TAIL_LAMPS[-1][1]) / 2
TAILL = Vector((TX, tail_y(TX, (TAIL_Z[0] + TAIL_Z[1]) / 2), (TAIL_Z[0] + TAIL_Z[1]) / 2))


def cbx(lo, hi):
    return {'center': E(((lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2, (lo[2] + hi[2]) / 2)),
            'half_extents': [round((hi[0] - lo[0]) / 2, 4), round((hi[2] - lo[2]) / 2, 4), round((hi[1] - lo[1]) / 2, 4)]}

CB = 0.26                                                # the boxes' underside (the wheels are simulated on their own)
BELT = round(belt(-0.4), 3)
INFO = {
    'comment': 'engine frame: +y up, front = -z, +x = right; metres. body.mesh origin = on the ground under the middle of the wheelbase',
    'wheel_radius': WRF, 'wheel_width': WWF, 'wheel_radius_rear': WRR, 'wheel_width_rear': WWR,
    'wheelbase': WB, 'track': 2 * WXF, 'track_rear': 2 * WXR,
    'wheel_mesh_axle_axis': [1, 0, 0],
    'wheel_mesh_outer_side': '+x (draw as is on the right, rotated 180 deg about y on the left)',
    'wheel_mesh_note': 'wheel.mesh = a front wheel, wheel_rear.mesh = a rear wheel (wider, larger): the same groups in the same order',
    'wheels': {'front_left': E((-WXF, AXF, WRF)), 'front_right': E((WXF, AXF, WRF)), 'rear_left': E((-WXR, AXR, WRR)), 'rear_right': E((WXR, AXR, WRR))},
    'seat_driver': E(EYE_L), 'seat_passenger': E(EYE_R),
    'eye_up': 0.62,      # the seat view's eye above the hips (the engine's rule put it at the headliner: state/jeep.h seat_eye)
    'hip_driver': E(HIP),
    'pedal_gas': E((-0.2775, PEDAL_Y - 0.03, 0.27 + 0.09)),
    'floor_y': round(FLOOR + 0.005, 3),
    'foot_rest': [-0.53, round(-(HIP[1] + 0.55), 3)],
    'seat_back_deg': SEAT_BACK,
    'legs': LEGS,
    'steering_hub': E(STEER_HUB),
    'steering_axis': [0.0, round(math.sin(t_), 5), round(math.cos(t_), 5)],
    'steering_tilt_deg': STEER_TILT,
    'steering_mesh_axis': [0, 0, 1],
    'steering_placement': 'spin about mesh +z, then rotate about +x by -steering_tilt_deg, then translate to steering_hub',
    'headlights': [E((-HEAD.x, HEAD.y + 0.02, HEAD.z)), E((HEAD.x, HEAD.y + 0.02, HEAD.z))],
    'tail_lights': [E((-TAILL.x, TAILL.y - 0.02, TAILL.z)), E((TAILL.x, TAILL.y - 0.02, TAILL.z))],
    'exit_left': E((-(HALFW + 1.0), HIP[1] - 0.12, 0.0)), 'exit_right': E((HALFW + 1.0, HIP[1] - 0.12, 0.0)),
    'bounds_min': E((flo.x, fhi.y, flo.z)), 'bounds_max': E((fhi.x, flo.y, fhi.z)),
    'bounds_note': 'bounds are of the whole body.mesh, door mirrors and bumpers included; the hull alone is %.3f wide' % W_,
    'collision_boxes': [
        dict(name='nose', **cbx((-0.88, 1.93, CB), (0.88, bhi.y - 0.03, round(top_z(0.0, 2.12), 3)))),
        dict(name='bonnet', **cbx((-0.93, 0.45, CB), (0.93, 1.93, round(top_z(0.0, 1.50), 3)))),
        dict(name='cabin', **cbx((-HALFW, -1.85, CB), (HALFW, 0.45, BELT))),
        dict(name='roof', **cbx((-0.66, -0.85, BELT), (0.66, -0.02, bhi.z - 0.01))),
        dict(name='rear_screen', **cbx((-0.66, -1.85, BELT), (0.66, -0.85, round(top_z(0.0, -1.40), 3)))),
        dict(name='boot', **cbx((-HALFW + 0.02, blo.y + 0.03, CB + 0.06), (HALFW - 0.02, -1.85, round(top_z(0.0, -2.2), 3)))),
    ],
}
with open(os.path.join(OUT, 'car.json'), 'w') as f:
    json.dump(INFO, f, indent=2)
    f.write('\n')
print('CAR written to', OUT)


# ================================================================== preview renders (MUSCLE_PREVIEW=1)
def preview():
    COLS = {'s_paint': (0.62, 0.16, 0.02), 's_paint_dark': (0.035, 0.035, 0.04), 's_carbon': (0.10, 0.10, 0.11), 's_glass': (0.55, 0.75, 0.85),
            's_rim': (0.60, 0.61, 0.63), 's_tyre': (0.03, 0.03, 0.03), 's_brake': (0.30, 0.29, 0.28), 's_caliper': (0.75, 0.08, 0.05),
            's_seat': (0.66, 0.50, 0.33), 's_dash': (0.07, 0.07, 0.075), 's_metal': (0.82, 0.82, 0.81), 's_rubber': (0.015, 0.015, 0.015),
            's_light': (1.0, 0.98, 0.88), 's_light_red': (0.85, 0.04, 0.03), 's_light_amber': (1.0, 0.55, 0.05), 's_gauge': (0.92, 0.90, 0.84),
            's_light_lens': (0.86, 0.88, 0.90), 's_light_brake': (0.55, 0.0, 0.0), 's_light_rev': (0.95, 0.96, 1.0)}
    COLS.setdefault(STRIPE, (0.92, 0.90, 0.84))
    if os.environ.get('MUSCLE_COLOR'): COLS['s_paint'] = tuple(float(c) for c in os.environ['MUSCLE_COLOR'].split(','))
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
            if g in os.environ.get("MUSCLE_HIDE", "").split(","): continue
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
    for sx in (1, -1):
        add('wheel', WHEEL, T(sx * WXF, AXF, WRF) @ (IDN if sx > 0 else RZ(math.pi)))
        add('wheelr', WHEEL_R, T(sx * WXR, AXR, WRR) @ (IDN if sx > 0 else RZ(math.pi)))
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
    cam.clip_end = 200.0
    # name, camera, target, lens, near clip (the "interior" view clips the near side of the car away), hide the ground
    views = [('front34', (3.2, 5.2, 1.45), (0.0, 0.1, 0.55), 40.0, 0.03, False),
             ('rear34', (-3.3, -5.4, 1.6), (0.0, -0.2, 0.58), 40.0, 0.03, False),
             ('side', (7.4, 0.0, 0.90), (0.0, -0.05, 0.62), 50.0, 0.03, False),
             ('top', (0.0, -0.05, 13.5), (0.0, -0.05, 0.5), 50.0, 0.03, False),
             ('interior', (-3.6, -0.45, 1.20), (0.0, -0.45, 0.70), 34.0, 2.90, False),
             ('front', (0.5, 6.2, 0.9), (0.0, 1.0, 0.55), 45.0, 0.03, False),
             ('rear', (-0.5, -6.2, 1.0), (0.0, -1.0, 0.60), 45.0, 0.03, False),
             ('wheel', (2.3, -2.6, 0.6), (0.85, -1.45, 0.40), 50.0, 0.03, False),
             ('driver', (EYE_L[0], EYE_L[1], EYE_L[2] + 0.10), (-0.25, 2.5, 0.72), 14.0, 0.03, False),
             ('cabin', (0.0, -0.95, 1.10), (-0.15, 0.3, 0.62), 14.0, 0.03, False),
             ('under', (2.8, 2.8, -2.2), (0.0, 0.0, 0.4), 35.0, 0.03, True)]
    if os.environ.get("MUSCLE_CAM"):                    # a throw-away view: x,y,z,lookx,looky,lookz,lens,near
        c = [float(a) for a in os.environ["MUSCLE_CAM"].split(",")]
        views.append(("debug", tuple(c[0:3]), tuple(c[3:6]), c[6], c[7], False))
    only = os.environ.get('MUSCLE_VIEWS')
    for name, pos, look, lens, near, hide_ground in views:
        if only and name not in only.split(','): continue
        cob.location = Vector(pos)
        d = Vector(look) - Vector(pos)
        cob.rotation_euler = d.to_track_quat('-Z', 'Y').to_euler()
        cam.lens = lens; cam.clip_start = near
        ground.hide_render = hide_ground
        sc.render.filepath = os.path.join(OUT, 'preview_%s.png' % name)
        bpy.ops.render.render(write_still=True)
        print('CAR preview', sc.render.filepath)


if os.environ.get('MUSCLE_PREVIEW') == '1':
    preview()
