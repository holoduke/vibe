# Builds the banger - an original beaten-up late-1970s style two-door rear-drive saloon, prepared for
# dirt-oval banger racing - in Blender and exports it for the game (same pipeline and file formats as
# tools/muscle/make_muscle.py, whose generic helpers this script carries):
#   "C:\Program Files\Blender Foundation\Blender 5.3\blender.exe" -b --python tools/banger/make_banger.py
# (set BANGER_PREVIEW=1 to also render assets/banger/preview_*.png with back-face culling on;
#  BANGER_VIEWS=side,top limits the views; BANGER_NUMBER=<n> shows that race number in the previews)
# Output (assets/banger/):
#   body.mesh        everything except the four road wheels and the steering wheel.
#                    Origin: on the ground under the middle of the wheelbase.
#   wheel.mesh       ONE wheel (all four alike: a dirt tyre with blocks on a plain steel wheel), centred on
#                    the origin, axle along the engine's X axis, outer face toward +X.
#   steering.mesh    the steering wheel alone (a small dished three-spoke). Origin: the rim's plane centre;
#                    its axis is the engine's +Z, not tilted (as the muscle car's).
#   car.json         the numbers the engine needs (the muscle car's keys), "race_number": 0;
#   car_<n>.json     the same with "race_number": n - one file a livery (jeep.cpp init_jeep loads each).
#   spawns.txt       is NOT written here: it is hand-kept placement data (where bangers stand in the world).
# File format: "mesh <name> <triangles>", then per vertex: position, normal, uv (uv in metres).
#
# THE CAR (an original design - no real or game car's shape, livery, logo or name): a boxy three-box
# two-door saloon of the late seventies, rear-driven, raised on long springs for dirt. Stripped and
# prepared: no side glass (a window net on the driver's side), a welded roll cage seen through the
# windows, one race seat, a steel push bar in place of the front bumper and a tube at the back, bolted
# steel plates on both doors, a replaced front wing still in primer, rust round the arches and sills,
# a taped crack and a taped-over headlamp, dents at three corners, mud flaps, a straight side exhaust.
# THE RACE NUMBER is two hand-painted stencil digits on a white roundel on each door and on the roof:
# every segment of both digits is in the mesh as a group of its own (s_seg<digit><a..g>), and the game
# paints each one black or white by the json's "race_number" (jeep.cpp jeep_load, "THE RACE NUMBER").
# The body's paint (s_paint) is the livery's colour, set by the game.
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
OUT = os.path.join(ROOT, 'assets', 'banger')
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
WR, WW, RIM = 0.315, 0.205, 0.190         # the wheels (all four alike): tyre radius, tyre width, rim radius
WB = 2.62
AXF, AXR = WB / 2, -WB / 2                # axle lines (Y)
WX = 0.73                                 # half the track (the tyre's outer face 0.83: inside the hull)
HALFW = 0.87                              # half the body's width
Y_NOSE, Y_TAIL = 2.28, -2.30              # 4.58 m
Z_UNDER, Z_ROOF = 0.21, 1.40              # raised for dirt
ARCH = 0.405                              # wheel housing radius (room for the long travel)
WALL = 0.045
FLOOR = Z_UNDER + WALL
SEAT_X = 0.36
SEAT_TOP = 0.40
HIP = (-SEAT_X, -0.20, SEAT_TOP + 0.10)   # "hip_driver"
EYE_L = (-SEAT_X, HIP[1], HIP[2] + 0.52)
EYE_R = (SEAT_X, HIP[1], HIP[2] + 0.52)
LEGS = 0.75
SEAT_BACK = 10.0
STEER_TILT = 22.0
STEER_HUB = (-SEAT_X, HIP[1] + 0.45, SEAT_TOP + 0.43)
STEER_DISH = 0.060
PEDAL_Y = HIP[1] + 0.83
PAINT, DARK, CARBON, METAL, RUBBER, GLASS, DASH, SEAT = 's_paint', 's_paint_dark', 's_carbon', 's_metal', 's_rubber', 's_glass', 's_dash', 's_seat'
PRIMER, RUST, TAPE, STEEL, WHITE, RED = 's_primer', 's_rust', 's_tape', 's_brake', 's_gauge', 's_red'
SEGS = ['s_seg%d%s' % (k, c) for k in range(2) for c in 'abcdefg']
GROUPS = ['s_paint', 's_paint_dark', 's_carbon', 's_glass', 's_rim', 's_tyre', 's_brake', 's_seat', 's_dash', 's_metal',
          's_rubber', 's_light', 's_light_red', 's_light_amber', 's_gauge', 's_light_lens', 's_light_brake', 's_light_rev',
          PRIMER, RUST, TAPE, RED] + SEGS
GI = {g: i for i, g in enumerate(GROUPS)}
MAT = {g: bpy.data.materials.new(g) for g in GROUPS}
rad = math.radians
DOOR_Y0, DOOR_Y1 = HIP[1] + 1.05, HIP[1] - 0.50       # the engine's door: from 1.05 m ahead of the hip to 0.5 m behind
SILL_Z = 0.33
WS_BASE = 0.62                            # the windscreen's foot (Y, at the middle)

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
    if os.environ.get("BANGER_DEBUG") == "1":
        for k, c in enumerate(CUTS):
            if os.environ.get('BANGER_ONLY') and str(k) not in os.environ['BANGER_ONLY'].split(','): continue
            m = body.modifiers.new("cut", "BOOLEAN")
            m.operation = "DIFFERENCE"; m.object = c; m.solver = "MANIFOLD"
            body = bake(body, name)
            bm_ = bmesh.new(); bm_.from_mesh(body.data); print('CAR cut %d: non-manifold edges %d' % (k, sum(1 for e in bm_.edges if not e.is_manifold))); bm_.free()
            xs = [v.co for v in body.data.vertices]
            print("CAR cut %d (%d verts in cutter, first %s): body %d polys, y %.2f..%.2f z %.2f..%.2f" % (k, len(c.data.vertices), tuple(round(a, 2) for a in c.data.vertices[0].co), len(body.data.polygons), min(p.y for p in xs), max(p.y for p in xs), min(p.z for p in xs), max(p.z for p in xs)))
    for c in ([] if os.environ.get("BANGER_DEBUG") == "1" else CUTS):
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



# ================================================================== the wheel
def build_wheel(R, W, rr):
    """In the frame of wheel.mesh: axle = X, outer face toward +X. A dirt tyre - a carcass with two rows of
    staggered tread blocks - on a plain pressed-steel wheel with round holes and four nuts."""
    hw = W / 2
    RT = R - 0.012                                      # the carcass under the blocks
    with xf(PX):                                        # lathe axis (local z) -> X
        half = [(rr, -hw * 0.80), (rr + 0.012, -hw * 0.94), (rr + 0.040, -hw), (rr + (RT - rr) * 0.60, -hw * 1.0), (RT - 0.020, -hw * 0.97),
                (RT - 0.006, -hw * 0.90), (RT, -hw * 0.80), (RT, -hw * 0.10)]
        tyre = half + [(r, -x) for r, x in reversed(half)]
        lathe('s_tyre', tyre, 40, uref=R, sharp=0.80)
        # the tread blocks: two staggered rows, a third across the middle every other pitch
        n = 30
        for k in range(n):
            for row, (x0, x1, ph) in enumerate(((-hw * 0.92, -hw * 0.12, 0.0), (hw * 0.12, hw * 0.92, 0.5), (-hw * 0.30, hw * 0.30, 0.25))):
                if row == 2 and k % 2: continue
                a = TAU * (k + ph) / n; da = TAU / n * 0.30
                c0, s0, c1, s1 = math.cos(a - da), math.sin(a - da), math.cos(a + da), math.sin(a + da)
                for r_in, r_out in ((RT - 0.002, R),):
                    P = [Vector((r * c, r * s, z)) for (r, c, s, z) in
                         ((r_in, c0, s0, x0), (r_in, c1, s1, x0), (r_in, c1, s1, x1), (r_in, c0, s0, x1),
                          (r_out, c0, s0, x0 + 0.004), (r_out, c1, s1, x0 + 0.004), (r_out, c1, s1, x1 - 0.004), (r_out, c0, s0, x1 - 0.004))]
                    F = ((4, 5, 6, 7), (0, 1, 5, 4), (1, 2, 6, 5), (2, 3, 7, 6), (3, 0, 4, 7))
                    cen = sum(P, Vector((0, 0, 0))) / 8.0
                    for f in F: quad_out('s_tyre', P[f[0]], P[f[1]], P[f[2]], P[f[3]], cen)
        # the steel wheel: rim lips and barrel, a dished centre disc with six round holes, the hub and four nuts
        lathe('s_carbon', [(rr, hw * 0.84), (rr + 0.006, hw * 0.92), (rr - 0.002, hw * 0.96), (rr - 0.014, hw * 0.92), (rr - 0.018, hw * 0.78),
                           (rr - 0.022, -hw * 0.78), (rr - 0.014, -hw * 0.92), (rr - 0.002, -hw * 0.96), (rr + 0.006, -hw * 0.92),
                           (rr, -hw * 0.84)], 40)
        zd = hw * 0.25
        lathe('s_carbon', [(rr - 0.020, hw * 0.70), (rr - 0.045, zd + 0.012), (0.105, zd + 0.008), (0.090, zd + 0.020), (0.060, zd + 0.024)], 36)
        for k in range(6):                              # the holes: dark discs a hair proud of the disc
            a = TAU * (k + 0.5) / 6
            c = Vector((0.135 * math.cos(a), 0.135 * math.sin(a), zd + 0.0105))
            cyl('s_tyre', c, c + Vector((0, 0, 0.002)), 0.020, 10, (False, True))
        lathe('s_metal', [(0.060, zd + 0.024), (0.045, zd + 0.030), (0.0, zd + 0.032)], 20)
        for k in range(4):
            a = TAU * (k + 0.5) / 4
            c = Vector((0.075 * math.cos(a), 0.075 * math.sin(a), zd + 0.020))
            cyl('s_metal', c, c + Vector((0, 0, 0.016)), 0.0095, 6, (False, True))
        lathe('s_brake', [(0.0, -hw * 0.6), (0.120, -hw * 0.6), (0.120, zd - 0.020), (0.110, zd - 0.012), (0.05, zd - 0.012)], 28)


# ================================================================== the steering wheel
def build_steering():
    """A small dished three-spoke wheel with a thick dark rim (axis = Blender -Y = engine +Z)."""
    with xf(RX(rad(90.0))):
        R = 0.172; D = STEER_DISH
        with smooth(60.0):
            pipe('s_dash', [(R * math.cos(TAU * i / 40), R * math.sin(TAU * i / 40), 0.0) for i in range(40)], 0.016, 8, closed=True)
        for a in (90.0, 210.0, 330.0):
            c, s = math.cos(rad(a)), math.sin(rad(a))
            obox('s_metal', (0.035 * c, 0.035 * s, -D + 0.008), (0.165 * c, 0.165 * s, -0.004), 0.030, 0.004, (0, 0, 1))
            for f in (0.40, 0.70):
                p = Vector((lerp(0.035, 0.165, f) * c, lerp(0.035, 0.165, f) * s, lerp(-D + 0.008, -0.004, f)))
                ax = Vector((0.13 * c, 0.13 * s, D - 0.012)).normalized()
                nrm = ax.cross(Vector((-s, c, 0))).normalized()
                if nrm.z < 0: nrm = -nrm
                cyl('s_carbon', p, p + nrm * 0.003, 0.008, 8, (False, True))
        lathe('s_carbon', [(0.028, -D - 0.050), (0.034, -D - 0.004), (0.046, -D + 0.004)], 18)
        with smooth(50.0):
            lathe('s_dash', [(0.044, -D + 0.004), (0.042, -D + 0.016), (0.030, -D + 0.022), (0.0, -D + 0.024)], 20)


# ================================================================== the body shell
# cross-sections, nose to tail (the muscle car's columns):
#   y, half width, underside, sill top, widest (low), widest (high), shoulder, shoulder inset,
#   the upper points 7, 8, 9: three heights on a deck (bonnet, boot) or three (x, z) of the greenhouse,
#   top centre, sweep of the whole section, sweep of its upper points only, lean
# A boxy notchback: a long flat bonnet, an upright glasshouse, a flat boot deck, a straight tail.
GH = lambda z7, x8, z8, z9: ((0.825, z7), (x8, z8), (0.40, z9))
ST = [( 2.290, 0.80,  0.34,  0.38,  0.46, 0.74, 0.865, 0.025, (0.876, 0.883, 0.886),          0.887, 0.03, 0.0,  0.03),
      ( 2.270, 0.85,  0.32,  0.37,  0.45, 0.76, 0.878, 0.030, (0.890, 0.898, 0.901),          0.902, 0.03, 0.0,  0.02),
      ( 2.180, 0.870, 0.29,  0.35,  0.44, 0.78, 0.888, 0.035, (0.902, 0.911, 0.914),          0.915, 0.01, 0.0,  0.0),
      ( 1.900, 0.875, 0.26,  0.33,  0.44, 0.79, 0.895, 0.040, (0.910, 0.919, 0.922),          0.923, 0.0,  0.0,  0.0),
      ( 1.310, 0.875, 0.24,  0.32,  0.44, 0.80, 0.902, 0.040, (0.920, 0.929, 0.932),          0.933, 0.0,  0.0,  0.0),
      ( 0.900, 0.875, 0.23,  0.31,  0.44, 0.80, 0.906, 0.040, (0.927, 0.936, 0.939),          0.940, 0.0,  0.0,  0.0),
      ( 0.700, 0.875, 0.23,  0.31,  0.44, 0.80, 0.908, 0.040, (0.930, 0.940, 0.943),          0.944, 0.0,  0.0,  0.0),
      ( 0.640, 0.875, 0.23,  0.31,  0.44, 0.80, 0.908, 0.040, GH(0.975, 0.775, 0.990, 1.000), 1.004, 0.0,  0.04, 0.0),
      ( 0.420, 0.874, 0.23,  0.31,  0.44, 0.80, 0.908, 0.040, GH(1.010, 0.745, 1.180, 1.205), 1.212, 0.0,  0.05, 0.0),
      ( 0.200, 0.873, 0.23,  0.31,  0.44, 0.80, 0.908, 0.040, GH(1.030, 0.725, 1.345, 1.378), 1.386, 0.0,  0.03, 0.0),
      (-0.400, 0.872, 0.23,  0.31,  0.44, 0.80, 0.908, 0.040, GH(1.030, 0.720, 1.362, 1.395), 1.402, 0.0,  0.0,  0.0),
      (-0.950, 0.872, 0.23,  0.31,  0.44, 0.80, 0.910, 0.040, GH(1.030, 0.725, 1.352, 1.385), 1.392, 0.0, -0.02, 0.0),
      (-1.180, 0.873, 0.235, 0.315, 0.44, 0.80, 0.915, 0.040, GH(1.020, 0.745, 1.200, 1.228), 1.236, 0.0, -0.05, 0.0),
      (-1.420, 0.874, 0.24,  0.32,  0.45, 0.80, 0.920, 0.040, GH(0.990, 0.775, 1.000, 1.008), 1.012, 0.0, -0.04, 0.0),
      (-1.550, 0.875, 0.24,  0.32,  0.45, 0.80, 0.922, 0.040, (0.950, 0.958, 0.961),          0.962, 0.0,  0.0,  0.0),
      (-1.900, 0.875, 0.25,  0.33,  0.45, 0.80, 0.922, 0.040, (0.948, 0.956, 0.959),          0.960, 0.0,  0.0,  0.0),
      (-2.180, 0.870, 0.28,  0.35,  0.46, 0.79, 0.915, 0.035, (0.944, 0.952, 0.955),          0.956, 0.01, 0.0,  0.0),
      (-2.280, 0.85,  0.31,  0.37,  0.47, 0.77, 0.905, 0.030, (0.936, 0.944, 0.947),          0.948, 0.03, 0.0, -0.01),
      (-2.300, 0.80,  0.33,  0.38,  0.48, 0.75, 0.892, 0.025, (0.922, 0.930, 0.933),          0.934, 0.03, 0.0, -0.02)]


def belt(y):
    """Height of the shoulder line along the car."""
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
        half = [(0.0, zb), (0.55 * w, zb), (w - 0.05, zb), (w - 0.010, zk), (w, zlo), (w - 0.003, zhi), (w - ins, zs), p7, p8, p9, (0.0, zc)]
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
    for base in (0, (len(ST) - 1) * NR):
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



QSLOPE = 1.10                   # the rear quarter window's back edge: slanted with the C-pillar
Q_END = -1.20
GRILLE = (0.775, 0.585, 0.795)  # the nose's recess (grille and both lamps): half width, bottom, top
HEAD_X0, HEAD_X1, HEAD_Z0, HEAD_Z1 = 0.47, 0.735, 0.625, 0.765      # a rectangular headlamp a side
TAILP = (0.79, 0.615, 0.805)    # the tail panel's recess
PY_PLATE = (-0.58, 0.62)       # the bolted plates on the doors (Y)
DENTS = [((-0.86, 1.92, 0.55), (0.75, -0.66, 0.0), 0.20, 0.045),     # the left front corner, pushed in and back
         ((0.87, -1.92, 0.68), (-1.0, 0.0, 0.0), 0.21, 0.040),       # the right rear quarter
         ((-0.80, -2.06, 0.55), (0.55, 0.83, 0.0), 0.19, 0.035),     # the left rear corner
         ((0.32, 1.88, 0.93), (0.0, 0.0, -1.0), 0.17, 0.022),        # a buckle in the bonnet
         ((0.0, -0.55, 1.40), (0.0, 0.0, -1.0), 0.35, 0.025)]        # the roof, sagged where it was rolled once
SEG7 = {0: 'abcdef', 1: 'bc', 2: 'abged', 3: 'abgcd', 4: 'fgbc', 5: 'afgcd', 6: 'afgedc', 7: 'abc', 8: 'abcdefg', 9: 'abcdfg'}


def dent_of(p):
    d = Vector((0, 0, 0))
    for c, dirn, r, dd in DENTS:
        q = p - Vector(c)
        w = math.exp(-q.length_squared / (r * r))
        if w > 1e-4: d += Vector(dirn).normalized() * (dd * w)
    return d


def noise(c):
    return 0.5 + 0.25 * (math.sin(c.y * 6.0 + c.z * 4.0 + c.x * 2.0) + math.sin(c.y * 3.1 - c.z * 9.0 + c.x * 3.0)) \
        + 0.10 * math.sin(c.y * 13.0 + c.z * 11.0)


def build_shell():
    """The subdivided hull with every opening cut into it; fills BVH (the uncut surface)."""
    global BVH
    body = make_shell()
    BVH = bvh_of(body.data)
    for y in (2.2, 1.9, 1.4, 0.9, 0.62, 0.4, 0.2, 0.0, -0.4, -0.8, -1.1, -1.3, -1.45, -1.8, -2.2):
        r = ridge(y) if -1.25 < y < 0.6 else (0, 0)
        print('CAR probe y %.2f: top centre %.3f, top at x 0.5 %.3f, half width at z 0.6 %.3f, ridge x %.3f z %.3f'
              % (y, top_z(0.0, y), top_z(0.5, y), side_x(y, 0.6), r[0], r[1]))
    # ---------------------------------------------------------------- the cabin: stripped, its inside the body's own paint
    def gcab(z): return DARK if z < FLOOR + 0.035 else PAINT
    N = 72
    ang = [TAU * (k + 0.5) / N for k in range(N)]
    ring_cutter([inner_ring(y, 0.62, ang) for y in (0.74, 0.62, 0.45, 0.25, 0.0, -0.30, -0.60, -0.80, -0.88)], gcab, DARK)
    box_cutter((-0.52, -1.36, FLOOR), (0.52, -0.86, 0.90), PAINT)                     # between the rear wheel housings
    # ---------------------------------------------------------------- wheel housings
    for yc in (AXF, AXR):
        n = 48; V = []
        for x in (0.56, 1.3):
            V += [(x, yc + ARCH * math.cos(TAU * i / n), WR + ARCH * math.sin(TAU * i / n)) for i in range(n)]
        F = [(i, (i + 1) % n, n + (i + 1) % n, n + i) for i in range(n)] + [tuple(range(n)), tuple(range(n, 2 * n))]
        cutter(V, F, DARK, True)
    # ---------------------------------------------------------------- window openings (no side glass: open)
    y = WS_BASE
    while win_top(y) - win_bot(y) < 0.035: y -= 0.01
    gf = side_window([lerp(y, DOOR_Y1 + 0.05, i / 17) for i in range(18)], 7)
    y = -0.95
    while win_top(y - 0.01, Q_END) - win_bot(y - 0.01) > 0.035: y -= 0.01
    gr = side_window([lerp(DOOR_Y1 - 0.05, y, i / 9) for i in range(10)], 7, Q_END)
    for g2 in (gf, gr): slab(g2, (1, 0, 0), 0.05, 0.12, RUBBER, RUBBER, True)
    gw = screen(WS_BASE - 0.04, 0.04, 0.22, 0.03, 16, 8, 0.0, half=lambda yy: min(ridge(yy)[0] - 0.07, 0.66))
    gb = screen(-1.38, -0.04, -0.98, -0.03, 14, 8, 0.0, half=lambda yy: min(ridge(yy)[0] - 0.08, 0.62))
    for g2 in (gw, gb): slab(g2, (0, 0, 1), 0.05, 0.12, RUBBER, RUBBER)
    LAMPS.update(gf=gf, gr=gr, gw=gw, gb=gb)
    print('CAR side openings: front y %.2f..%.2f, rear ..%.2f; height at the driver %.3f' % (gf[0][0].y, gf[-1][0].y, gr[-1][0].y, gf[12][-1].z - gf[12][0].z))
    # ---------------------------------------------------------------- the nose: one recess for grille and lamps
    gx, gz0, gz1 = GRILLE
    grid = cast_grid(bilin((-gx, gz0), (gx, gz0), (gx, gz1), (-gx, gz1), (1, 4.0)), 25, 5, (0, -1, 0))
    slab(grid, (0, 1, 0), 0.05, 0.06, DARK, DARK)
    LAMPS['grille'] = grid
    # ---------------------------------------------------------------- the tail: a recessed panel
    tx, tz0, tz1 = TAILP
    grid = cast_grid(bilin((-tx, tz0), (tx, tz0), (tx, tz1), (-tx, tz1), (1, -4.0)), 25, 5, (0, 1, 0))
    slab(grid, (0, -1, 0), 0.05, 0.025, DARK, DARK)
    LAMPS['tail'] = grid
    # ---------------------------------------------------------------- panel gaps: doors, bonnet, boot lid
    groove([P_side(DOOR_Y0, belt(DOOR_Y0) - 0.005), P_side(DOOR_Y0, SILL_Z), P_side(DOOR_Y1, SILL_Z), P_side(DOOR_Y1, win_bot(DOOR_Y1) + 0.01)],
           False, mirror=True, radius=0.04)
    groove([P_top(0.80, WS_BASE + 0.05), P_top(0.81, 1.40), P_top(0.80, 2.05), P_top(0.74, 2.24), P_top(-0.74, 2.24), P_top(-0.80, 2.05),
            P_top(-0.81, 1.40), P_top(-0.80, WS_BASE + 0.05)], True, radius=0.05)
    groove([P_top(0.72, -1.50), P_top(0.73, -2.20), P_top(-0.73, -2.20), P_top(-0.72, -1.50)], True, radius=0.04)
    body = apply_cuts(body, 'shell3')
    return body


# ================================================================== the body
def seat_loft(xc, path, par, gmain, gedge):
    rings = []
    for i, ((y, z), (W, B, th)) in enumerate(zip(path, par)):
        a = Vector(path[max(i - 1, 0)]); b = Vector(path[min(i + 1, len(path) - 1)])
        t = (b - a).normalized(); n = Vector((t.y, -t.x))
        bw = min(0.08, W * 0.34); gap = min(0.04, W * 0.16)
        sec = [(-W, -th), (-W, B * 0.7), (-W + 0.02, B), (-W + bw * 0.65, B), (-W + bw, B * 0.4), (-W + bw + gap, 0.0), (0.0, 0.0),
               (W - bw - gap, 0.0), (W - bw, B * 0.4), (W - bw * 0.65, B), (W - 0.02, B), (W, B * 0.7), (W, -th)]
        rings.append([(xc + s, y + n.x * h, z + n.y * h) for s, h in sec])
    gs = [gedge] + [gmain] * 10 + [gedge, gedge]
    with smooth(50.0):
        loft(gs, rings, (gmain, gmain))


def race_seat(xc):
    """A high-backed bucket with head wings, on a steel frame; a harness over it."""
    S = SEAT_TOP; dy = HIP[1] + 0.03
    path = [(0.33, S - 0.04), (0.30, S), (0.12, S - 0.01), (-0.05, S - 0.02), (-0.15, S + 0.0), (-0.20, S + 0.08), (-0.24, S + 0.25),
            (-0.28, S + 0.45), (-0.31, S + 0.62), (-0.33, S + 0.74), (-0.335, S + 0.78)]
    par = [(0.23, 0.03, 0.06), (0.24, 0.06, 0.08), (0.24, 0.07, 0.08), (0.24, 0.07, 0.08), (0.24, 0.08, 0.08), (0.24, 0.10, 0.07),
           (0.24, 0.12, 0.06), (0.23, 0.11, 0.05), (0.22, 0.13, 0.05), (0.21, 0.14, 0.045), (0.19, 0.10, 0.04)]
    seat_loft(xc, [(y + dy, z) for y, z in path], par, DASH, CARBON)
    box(STEEL, (xc - 0.20, dy - 0.16, FLOOR - 0.005), (xc - 0.17, dy + 0.30, S - 0.06), '-z')
    box(STEEL, (xc + 0.17, dy - 0.16, FLOOR - 0.005), (xc + 0.20, dy + 0.30, S - 0.06), '-z')
    for sx in (-0.09, 0.09):                                # the harness: two shoulder straps over the back to the hoop
        pts = [(xc + sx, dy - 0.33, S + 0.70), (xc + sx * 0.9, dy - 0.26, S + 0.62), (xc + sx * 0.8, dy - 0.05, S + 0.40), (xc + sx * 0.6, dy + 0.06, S + 0.10)]
        with smooth(60.0):
            for a, b in zip(pts, pts[1:]): obox(RED, a, b, 0.048, 0.004, (0, 1, 0.4))


def tube(pts, r=0.021, g=STEEL):
    with smooth(70.0):
        pipe(g, pts, r, 8)


def build_body():
    body = build_shell()
    # ---------------------------------------------------------------- the hull: dents, a primer wing, rust
    tl = list(tris_of(body))
    keymove = {}
    def moved(p):
        k = (round(p.x, 4), round(p.y, 4), round(p.z, 4))
        if k not in keymove: keymove[k] = p + dent_of(p)
        return keymove[k]
    n_primer = n_rust = 0
    with smooth(38.0, 'box'):
        for g, P in tl:
            c = (P[0] + P[1] + P[2]) / 3.0
            if g == PAINT:
                # the replaced front wing, never painted: grey primer (inside the engine's wing piece)
                if c.x < -0.55 and DOOR_Y0 + 0.02 < c.y < 2.22 and 0.33 < c.z < 0.895: g = PRIMER; n_primer += 1
                # a sprayed primer patch on the right rear quarter, ragged at its edge
                elif c.x > 0.55 and -1.95 < c.y < -1.25 and 0.40 < c.z < 0.80 and noise(c) + 0.6 * (1.0 - min(1.0, abs(c.y + 1.6) / 0.35)) > 0.95:
                    g = PRIMER; n_primer += 1
                else:
                    # rust: along the sills and the lower edges, and round the arches' lips
                    near_arch = abs(c.x) > 0.6 and any(ARCH - 0.01 < math.hypot(c.y - yc, c.z - WR) < ARCH + 0.075 for yc in (AXF, AXR))
                    low = c.z < 0.37 and abs(c.x) > 0.55
                    edge = (c.y > 2.20 or c.y < -2.24) and c.z < 0.50
                    if (near_arch and noise(c) > 0.52) or (low and noise(c) > 0.60) or (edge and noise(c) > 0.62): g = RUST; n_rust += 1
            tri(g, [moved(p) for p in P])
    print('CAR hull retinted: primer %d, rust %d triangles' % (n_primer, n_rust))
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

    # ---------------------------------------------------------------- glass: the two screens only; rubber surrounds
    gf, gr, gw, gb = LAMPS['gf'], LAMPS['gr'], LAMPS['gw'], LAMPS['gb']
    sheet(GLASS, gw, -Z1 * 0.003); sheet(GLASS, gb, -Z1 * 0.003)
    with smooth(70.0):
        pipe(RUBBER, [p + Z1 * 0.001 for p in border(gw)], 0.009, 6, closed=True)
        pipe(RUBBER, [p + Z1 * 0.001 for p in border(gb)], 0.009, 6, closed=True)
        for m in (IDN, MIR):
            with xf(m):
                loop = [r[0] for r in gf] + [r[-1] for r in reversed(gf)]
                pipe(RUBBER, [p - X1 * 0.004 for p in loop], 0.007, 6, closed=True)
                loop = [r[0] for r in gr] + [r[-1] for r in reversed(gr)]
                pipe(RUBBER, [p - X1 * 0.004 for p in loop], 0.007, 6, closed=True)
    # the window net in the driver's (left) opening: straps on a frame, inside the door's plane
    with xf(MIR):
        i0, i1 = 5, 15
        xs = max(gf[i][j].x for i in range(i0, i1 + 1) for j in range(len(gf[0]))) - 0.03
        ya, yb_ = gf[i0][0].y, gf[i1][0].y
        za, zb_ = max(gf[i0][0].z, gf[i1][0].z) + 0.02, min(gf[i0][-1].z, gf[i1][-1].z) - 0.02
        for k in range(8):
            yy = lerp(ya, yb_, k / 7)
            obox(RUBBER, (xs, yy, za), (xs, yy, zb_), 0.004, 0.020, (1, 0, 0))
        for k in range(4):
            zz = lerp(za, zb_, k / 3)
            obox(RUBBER, (xs, ya, zz), (xs, yb_, zz), 0.004, 0.020, (1, 0, 0))
    # one wiper on the driver's side
    ns = len(gw) - 1
    gn = (gw[ns // 2][2] - gw[ns // 2][0]).cross(X1).normalized()
    if gn.z < 0: gn = -gn
    pts = [gw[i][0].lerp(gw[i][1], 0.75) + gn * 0.016 for i in range(2, 9)]
    with smooth(70.0):
        pipe(RUBBER, pts, 0.006, 6)
    piv = gw[8][0] + Vector((0.03, 0.03, 0.0)); piv.z = top_z(piv.x, piv.y) + 0.004
    cyl(METAL, piv - Z1 * 0.01, piv + Z1 * 0.014, 0.011, 10)
    obox(METAL, piv + Z1 * 0.012, pts[len(pts) // 2] + gn * 0.010, 0.012, 0.005, gn)

    # ---------------------------------------------------------------- the nose: two rectangular lamps in a dark grille
    gx, gz0, gz1 = GRILLE
    def gfloor(x, z): return nose_y(x, z) - 0.06
    hc = {}
    for side, m in ((1, IDN), (-1, MIR)):
        with xf(m):
            xm, zm = (HEAD_X0 + HEAD_X1) / 2, (HEAD_Z0 + HEAD_Z1) / 2
            yf = gfloor(xm, zm)
            cbox(DARK, (HEAD_X0 - 0.012, yf - 0.01, HEAD_Z0 - 0.012), (HEAD_X1 + 0.012, yf + 0.030, HEAD_Z1 + 0.012), 0.006)
            cbox(METAL, (HEAD_X0 - 0.010, yf + 0.028, HEAD_Z0 - 0.010), (HEAD_X1 + 0.010, yf + 0.036, HEAD_Z1 + 0.010), 0.003)
            cbox('s_light_lens', (HEAD_X0, yf + 0.030, HEAD_Z0), (HEAD_X1, yf + 0.041, HEAD_Z1), 0.004)
            cbox('s_light', (xm - 0.055, yf + 0.039, zm - 0.032), (xm + 0.055, yf + 0.045, zm + 0.032), 0.003)
            hc[side] = Vector((xm * side, yf + 0.045, zm))
            # the indicator under the lamp, in the nose below the recess
            yb = nose_y(0.64, 0.545)
            cbox('s_light_amber', (0.57, yb - 0.010, 0.525), (0.71, yb + 0.006, 0.565), 0.004)
            if side == -1:                                                 # the left lamp: taped over in an X (its glass broke)
                for s in (-1.0, 1.0):
                    a = Vector((HEAD_X0 - 0.01, yf + 0.0475, zm - s * 0.075)); b = Vector((HEAD_X1 + 0.01, yf + 0.0475, zm + s * 0.075))
                    obox(TAPE, a, b, 0.045, 0.002, (0, 1, 0))
    xb = HEAD_X0 - 0.025
    for k in range(6):                                                   # the grille's bars between the lamps
        z = lerp(gz0 + 0.025, gz1 - 0.025, k / 5)
        for x0, x1 in ((-xb, 0.0), (0.0, xb)):
            obox(CARBON, (x0, gfloor(x0, z) + 0.03, z), (x1, gfloor(x1, z) + 0.03, z), 0.03, 0.008, (0, 0, 1))
    for x in (-xb, -xb / 2, 0.0, xb / 2, xb):
        obox(CARBON, (x, gfloor(x, gz0) + 0.03, gz0 + 0.004), (x, gfloor(x, gz1) + 0.03, gz1 - 0.004), 0.010, 0.032, (0, 1, 0))

    # ---------------------------------------------------------------- the push bar (front) and the tube (back): below the bumper line
    yn = Y_NOSE + 0.10
    for z in (0.335, 0.455):
        tube([(-0.905, 2.02, z), (-0.885, 2.20, z), (-0.76, yn, z), (0.76, yn, z), (0.885, 2.20, z), (0.905, 2.02, z)], 0.030, DARK)
    for x in (-0.50, -0.18, 0.18, 0.50):
        tube([(x, yn, 0.30), (x, yn, 0.475)], 0.026, DARK)
        obox(STEEL, (x, yn - 0.02, 0.38), (x, 2.08, 0.38), 0.05, 0.06, (0, 0, 1))      # the mounts back under the nose
    cbox(STEEL, (-0.62, yn - 0.006, 0.352), (0.62, yn + 0.0, 0.438), 0.002)            # the plate between the tubes
    for x in (-0.56, -0.28, 0.0, 0.28, 0.56):
        for z in (0.365, 0.425):
            cyl(METAL, (x, yn - 0.006, z), (x, yn - 0.014, z), 0.008, 6, (False, True))
    yt = Y_TAIL - 0.09
    tube([(-0.89, -2.05, 0.42), (-0.86, -2.24, 0.42), (-0.74, yt, 0.42), (0.74, yt, 0.42), (0.86, -2.24, 0.42), (0.89, -2.05, 0.42)], 0.032, DARK)
    for x in (-0.45, 0.45):
        obox(STEEL, (x, yt + 0.02, 0.40), (x, -2.12, 0.40), 0.05, 0.06, (0, 0, 1))

    # ---------------------------------------------------------------- the tail: red, brake, amber and reverse in the recess
    def tfloor(x, z): return tail_y(x, z) + 0.025
    TZ0, TZ1 = 0.64, 0.785
    zmid = (TZ0 + TZ1) / 2
    for m in (IDN, MIR):
        with xf(m):
            for x0, x1, kind in ((0.36, 0.48, 'in'), (0.495, 0.605, 'mid'), (0.62, 0.765, 'out')):
                yf = tfloor((x0 + x1) / 2, zmid)
                ya, yb = yf - 0.021, yf + 0.004
                if kind == 'in':
                    cbox('s_light_red', (x0, ya, zmid + 0.002), (x1, yb, TZ1), 0.004)
                    cbox('s_light_rev', (x0, ya, TZ0), (x1, yb, zmid - 0.002), 0.004)
                elif kind == 'mid':
                    cbox('s_light_brake', (x0, ya, TZ0), (x1, yb, TZ1), 0.005)
                else:
                    cbox('s_light_red', (x0, ya, zmid + 0.002), (x1, yb, TZ1), 0.004)
                    cbox('s_light_amber', (x0, ya, TZ0), (x1, yb, zmid - 0.002), 0.004)
                cbox(DARK, (x0 - 0.008, yf - 0.012, TZ0 - 0.008), (x1 + 0.008, yf + 0.004, TZ1 + 0.008), 0.004)
    with smooth(70.0):
        pipe(DARK, [p - Y1 * 0.001 for p in border(LAMPS['tail'])], 0.006, 6, closed=True)

    # ---------------------------------------------------------------- the straight exhaust: under the floor, out beside the right sill
    with smooth(60.0):
        pipe(STEEL, [(0.30, 1.05, 0.20), (0.36, 0.70, 0.175), (0.55, 0.10, 0.170), (0.70, -0.30, 0.175), (0.82, -0.48, 0.185), (0.93, -0.56, 0.205)], 0.034, 10)
    with xf(T(0.93, -0.56, 0.205) @ RZ(rad(-36.0)) @ RY(rad(90.0)) @ RX(rad(-8.0))):
        lathe(RUST, [(0.034, -0.02), (0.038, 0.0), (0.038, 0.012), (0.031, 0.012), (0.031, -0.05)], 14)
    for y in (0.40, -0.20):
        obox(STEEL, (0.45 if y > 0 else 0.66, y, 0.21), (0.45 if y > 0 else 0.66, y, 0.24), 0.03, 0.01, (0, 1, 0))

    # ---------------------------------------------------------------- bolted plates on both doors
    (PY0, PY1), PZ0, PZ1 = PY_PLATE, 0.40, 0.56
    for s in (1, -1):
        xo = max(side_x(lerp(PY0, PY1, i / 8), z) for i in range(9) for z in (PZ0, (PZ0 + PZ1) / 2, PZ1)) + 0.002
        a, b = (xo, PY0, PZ0), (xo + 0.006, PY1, PZ1)
        if s < 0: a, b = (-xo - 0.006, PY0, PZ0), (-xo, PY1, PZ1)
        cbox(STEEL, a, b, 0.002)
        for k in range(9):
            for z in (PZ0 + 0.022, PZ1 - 0.022):
                y = lerp(PY0 + 0.03, PY1 - 0.03, k / 8)
                cyl(METAL, (s * (xo + 0.006), y, z), (s * (xo + 0.012), y, z), 0.009, 6, (False, True))
    # tape over a crack on the right rear quarter
    for k, (y0, z0, y1, z1) in enumerate(((-1.38, 0.50, -1.20, 0.74), (-1.42, 0.60, -1.16, 0.66), (-1.34, 0.70, -1.24, 0.53))):
        n = 6
        pts = [P_side(lerp(y0, y1, i / n), lerp(z0, z1, i / n), 0.0025 + 0.0006 * k) for i in range(n + 1)]
        for i in range(n):
            a, b = pts[i], pts[i + 1]
            d = (b - a).normalized(); up = X1.cross(d).normalized() * 0.024
            quad_out(TAPE, a - up, b - up, b + up, a + up, (0.0, (a.y + b.y) / 2, (a.z + b.z) / 2))

    # ---------------------------------------------------------------- the race number: white roundels, two stencil digits of segments
    def digits(frame, w, h, t, gap, inset):
        """Both digits' segments (u across, v up; the pair centred) -> {group: [quads in u, v]}."""
        out = {}
        for pos in range(2):
            u0 = -(w + gap / 2) if pos == 0 else gap / 2
            R_ = {'a': (0.0, w, h - t, h), 'g': (0.0, w, h / 2 - t / 2, h / 2 + t / 2), 'd': (0.0, w, 0.0, t),
                  'f': (0.0, t, h / 2 + t / 2 + inset, h - t - inset), 'b': (w - t, w, h / 2 + t / 2 + inset, h - t - inset),
                  'e': (0.0, t, t + inset, h / 2 - t / 2 - inset), 'c': (w - t, w, t + inset, h / 2 - t / 2 - inset)}
            for c, (ua, ub, va, vb) in R_.items():
                out['s_seg%d%s' % (pos, c)] = (u0 + ua, u0 + ub, va - h / 2, vb - h / 2)
        return out

    def paint_quad(g, ua, ub, va, vb, P, ref, nu=3, nv=3, shear=0.14, seed=0):
        """A quad in (u, v), sheared like a hand's italic and a little uneven, laid on the body by P(u, v)."""
        import random
        rnd = random.Random(seed)
        jit = [[(rnd.uniform(-0.003, 0.003), rnd.uniform(-0.003, 0.003)) for _ in range(nv + 1)] for _ in range(nu + 1)]
        def at(i, j):
            u, v = lerp(ua, ub, i / nu), lerp(va, vb, j / nv)
            ju, jv = jit[i][j] if (i in (0, nu) or j in (0, nv)) else (0.0, 0.0)
            return P(u + shear * v + ju, v + jv)
        for i in range(nu):
            for j in range(nv):
                a, b, c, d = at(i, j), at(i + 1, j), at(i + 1, j + 1), at(i, j + 1)
                quad_out(g, a, b, c, d, ref(a))

    def roundel(P, ref, R_):
        nr, na = 3, 32
        pts = [[P(R_ * (k / nr) * math.cos(TAU * i / na), R_ * (k / nr) * math.sin(TAU * i / na)) for i in range(na)] for k in range(nr + 1)]
        for k in range(nr):
            for i in range(na):
                i2 = (i + 1) % na
                if k == 0: tri(lambda n_, c_: WHITE, (pts[0][0], pts[1][i], pts[1][i2]), [(P(0, 0) - ref(P(0, 0))).normalized()] * 3)
                else: quad_out(WHITE, pts[k][i], pts[k][i2], pts[k + 1][i2], pts[k + 1][i], ref(pts[k][i]))

    DOOR_YC, DOOR_ZC, DR = 0.06, 0.735, 0.175
    for s in (1, -1):
        def Pd(u, v, off, s=s):
            y = DOOR_YC + (u if s > 0 else -u); z = DOOR_ZC + v
            q = Vector((s * side_x(y, z), y, z)); q += dent_of(q)
            return q + Vector((s * off, 0.0, 0.0))
        refd = lambda p: Vector((0.0, p.y, p.z))
        roundel(lambda u, v: Pd(u, v, 0.004), refd, DR)
        for g, (ua, ub, va, vb) in digits(None, 0.125, 0.21, 0.030, 0.024, 0.003).items():
            paint_quad(g, ua, ub, va, vb, lambda u, v: Pd(u, v, 0.0075), refd, 2, 3, seed=sum(map(ord, g)) + (7 if s > 0 else 0))
    ROOF_YC, RR = -0.42, 0.27
    def Pr(u, v, off):
        q = Vector((u, ROOF_YC + v, top_z(u, ROOF_YC + v))); q += dent_of(q)
        return q + Vector((0.0, 0.0, off))
    refr = lambda p: Vector((p.x, p.y, 0.0))
    roundel(lambda u, v: Pr(u, v, 0.005), refr, RR)
    for g, (ua, ub, va, vb) in digits(None, 0.170, 0.30, 0.044, 0.040, 0.004).items():
        paint_quad(g, ua, ub, va, vb, lambda u, v: Pr(u, v, 0.0095), refr, 2, 3, seed=sum(map(ord, g)) + 3)

    # ---------------------------------------------------------------- mud flaps behind all four wheels
    for yc in (AXF, AXR):
        y = yc - ARCH + 0.03
        for s in (1, -1):
            cbox(RUBBER, (s * 0.60, y - 0.004, 0.105), (s * 0.85, y + 0.004, 0.36), 0.003)

    # ---------------------------------------------------------------- the cabin: dash, one race seat, pedals, levers, the cage
    race_seat(-SEAT_X)
    DF = STEER_HUB[1] + 0.19                                                 # the dash's face
    rings = []
    for i in range(17):
        x = -0.645 + 1.29 * i / 16
        zt = top_z(x, WS_BASE) - 0.045
        zr = 0.90
        prof = [(WS_BASE, zt), (DF + 0.09, zr), (DF + 0.025, zr - 0.012), (DF, zr - 0.05), (DF - 0.01, 0.72), (DF + 0.005, 0.64), (DF + 0.08, 0.59), (WS_BASE, 0.58)]
        rings.append([(x, y, z) for y, z in prof])
    with smooth(50.0):
        loft(DASH, rings, (DASH, DASH))
    gauge(-SEAT_X, DF - 0.004, 0.81, 0.062, 150.0)                         # a big tacho in front of the driver
    gauge(-SEAT_X + 0.14, DF - 0.004, 0.80, 0.032, 200.0)                  # oil
    cbox(CARBON, (-0.12, DF - 0.016, 0.66), (0.14, DF + 0.004, 0.76), 0.004)       # a plate of switches where the radio was
    for k in range(5):
        x = -0.09 + 0.05 * k
        cyl(METAL, (x, DF - 0.016, 0.72), (x, DF - 0.040, 0.735), 0.005, 6, (False, True))
        cbox('s_light_red' if k == 0 else CARBON, (x - 0.008, DF - 0.020, 0.68), (x + 0.008, DF - 0.014, 0.695), 0.002)
    t = rad(STEER_TILT)
    hub = Vector(STEER_HUB); A = Vector((0.0, -math.cos(t), math.sin(t)))
    cyl(METAL, hub - A * 0.34, hub - A * (STEER_DISH + 0.04), 0.028, 14)
    # the transmission tunnel, the shifter, a tall handbrake lever beside the seat
    with xf(PX):
        prism(DARK, [(DF + 0.03, FLOOR - 0.005), (DF + 0.03, 0.52), (DF - 0.05, 0.47), (-0.03, 0.40), (-0.80, 0.38), (-0.82, FLOOR - 0.005)],
              -0.10, 0.10, 0.012)
    SHY = HIP[1] + 0.40
    cyl(METAL, (0.0, SHY, 0.40), (0.0, SHY - 0.05, 0.62), 0.008, 8)
    with smooth(70.0):
        ball(CARBON, (0.0, SHY - 0.052, 0.635), 0.026, 12, 8)
    cbox(STEEL, (-0.115, HIP[1] + 0.02, 0.39), (-0.095, HIP[1] + 0.22, 0.43), 0.003)
    cyl(STEEL, (-0.105, HIP[1] + 0.15, 0.42), (-0.105, HIP[1] + 0.22, 0.78), 0.011, 8)
    with smooth(70.0):
        ball(RED, (-0.105, HIP[1] + 0.225, 0.80), 0.022, 10, 6)
    # a fire extinguisher on the passenger's floor
    cyl(RED, (0.30, 0.25, FLOOR + 0.07), (0.30, -0.15, FLOOR + 0.07), 0.055, 14)
    cyl(METAL, (0.30, 0.25, FLOOR + 0.07), (0.30, 0.30, FLOOR + 0.07), 0.018, 8)
    # pedals
    for x0, x1, z0 in ((-0.555, -0.495, 0.35), (-0.445, -0.365, 0.35), (-0.305, -0.25, 0.31)):
        with xf(T((x0 + x1) / 2, PEDAL_Y, z0 + 0.06) @ RX(rad(-20.0))):
            cbox(METAL, (-(x1 - x0) / 2, -0.008, -0.055), ((x1 - x0) / 2, 0.004, 0.055), 0.003)
        cyl(METAL, ((x0 + x1) / 2, PEDAL_Y, z0 + 0.07), ((x0 + x1) / 2, PEDAL_Y + 0.07, z0 + 0.16), 0.007, 6)
    # THE ROLL CAGE (welded steel tube, its own grey): a main hoop behind the seat, the front hoop up the A-pillars, roof
    # rails, an X of door bars each side, a diagonal in the hoop, two stays back to the rear housings. Inside |x| < 0.64
    # everywhere: the engine's door piece begins at the seat's x + 0.30 and must not take the cage with it.
    YH, YA = DOOR_Y1 + 0.05, WS_BASE + 0.02
    for s in (1, -1):
        tube([(s * 0.60, YH, FLOOR), (s * 0.60, YH, 1.16), (s * 0.55, YH, 1.28), (s * 0.40, YH, 1.31)])
        tube([(s * 0.61, YA, FLOOR), (s * 0.62, YA, 0.93), (s * 0.58, 0.40, 1.13), (s * 0.54, 0.24, 1.28), (s * 0.40, 0.22, 1.31)])
        tube([(s * 0.54, 0.24, 1.29), (s * 0.55, YH, 1.29)])
        tube([(s * 0.62, YA - 0.02, 0.38), (s * 0.60, YH + 0.02, 0.86)], 0.019)
        tube([(s * 0.62, YA - 0.02, 0.86), (s * 0.60, YH + 0.02, 0.38)], 0.019)
        tube([(s * 0.55, YH, 1.27), (s * 0.50, -1.32, 0.80)], 0.019)
        cbox(STEEL, (s * 0.60 - 0.06, YH - 0.06, FLOOR - 0.004), (s * 0.60 + 0.06, YH + 0.06, FLOOR + 0.004), 0.002)
        cbox(STEEL, (s * 0.61 - 0.06, YA - 0.06, FLOOR - 0.004), (s * 0.61 + 0.06, YA + 0.06, FLOOR + 0.004), 0.002)
    tube([(-0.40, YH, 1.31), (0.40, YH, 1.31)])
    tube([(-0.40, 0.22, 1.31), (0.40, 0.22, 1.31)])
    tube([(-0.56, YH, 1.25), (0.59, YH, FLOOR + 0.06)], 0.019)
    tube([(-0.60, YH, 0.92), (0.60, YH, 0.92)], 0.019)                     # the harness bar
    return hull


# ================================================================== build, check, write
build_wheel(WR, WW, RIM); WHEEL = take()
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
blo, bhi = HULL
flo, fhi = bounds(BODY)
L_, W_, H_ = bhi.y - blo.y, bhi.x - blo.x, bhi.z
HEADLINER = top_z(HIP[0], HIP[1] - 0.25) - WALL
print('CAR hull L %.3f W %.3f H %.3f, clearance %.3f, full bounds %s %s' % (L_, W_, H_, blo.z, tuple(flo), tuple(fhi)))
print('CAR cushion top %.3f, headliner over the driver %.3f (%.3f above the cushion)' % (SEAT_TOP, HEADLINER, HEADLINER - SEAT_TOP))
assert abs(L_ - 4.58) < 0.03, 'length %.3f' % L_
assert abs(W_ - 1.74) < 0.02, 'width %.3f' % W_
assert abs(H_ - 1.40) < 0.03, 'height %.3f' % H_
assert 0.20 <= blo.z <= 0.23, 'ground clearance %.3f' % blo.z
assert HEADLINER - SEAT_TOP >= 0.88, 'head room %.3f' % (HEADLINER - SEAT_TOP)
NEED = {'body': ['s_paint', 's_paint_dark', 's_carbon', 's_glass', 's_dash', 's_metal', 's_rubber', 's_light', 's_light_red',
                 's_light_amber', 's_gauge', 's_light_lens', 's_light_brake', 's_light_rev', PRIMER, RUST, TAPE, STEEL] + SEGS,
        'wheel': ['s_tyre', 's_carbon', 's_brake', 's_metal'], 'steering': ['s_dash', 's_carbon', 's_metal']}
for nm, grp in (('body', BODY), ('wheel', WHEEL), ('steering', STEER)):
    for g in NEED[nm]: assert len(grp.get(g, [])) >= 3, '%s: group %s is empty' % (nm, g)
    for g, v in grp.items(): assert len(v) >= 3 and g in GROUPS
    write_mesh(nm, grp)
assert ntri(BODY) <= 60000, 'body triangles %d' % ntri(BODY)
assert ntri(WHEEL) <= 8000, 'wheel triangles %d' % ntri(WHEEL)
assert ntri(STEER) <= 3000, 'steering triangles %d' % ntri(STEER)
# no cage tube, seat or lever may sit in the engine's door piece (|x| > seat x + 0.30 beside the seat), nor stand
# past the hull's sides where it is no mirror
for g in (STEEL, DASH, RED):
    for p, _, _ in BODY.get(g, []):
        if DOOR_Y1 < p.y < DOOR_Y0 and 0.30 < p.z < 1.35 and abs(p.x) > SEAT_X + 0.30 and not (PY_PLATE[0] - 0.01 < p.y < PY_PLATE[1] + 0.01 and p.z < 0.60):
            raise AssertionError('%s at %s is inside the door piece' % (g, tuple(p)))

t_ = rad(STEER_TILT)
HX = (HEAD_X0 + HEAD_X1) / 2; HZ = (HEAD_Z0 + HEAD_Z1) / 2
HEAD = Vector((HX, nose_y(HX, HZ), HZ))
TX = 0.56
TAILL = Vector((TX, tail_y(TX, 0.71), 0.71))


def cbx(lo, hi):
    return {'center': E(((lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2, (lo[2] + hi[2]) / 2)),
            'half_extents': [round((hi[0] - lo[0]) / 2, 4), round((hi[2] - lo[2]) / 2, 4), round((hi[1] - lo[1]) / 2, 4)]}

CB = 0.30                                                # the boxes' underside (the wheels are simulated on their own)
BELT = round(belt(-0.4), 3)
INFO = {
    'comment': 'engine frame: +y up, front = -z, +x = right; metres. body.mesh origin = on the ground under the middle of the wheelbase',
    'wheel_radius': WR, 'wheel_width': WW,
    'wheelbase': WB, 'track': 2 * WX,
    'wheel_mesh_axle_axis': [1, 0, 0],
    'wheel_mesh_outer_side': '+x (draw as is on the right, rotated 180 deg about y on the left)',
    'wheels': {'front_left': E((-WX, AXF, WR)), 'front_right': E((WX, AXF, WR)), 'rear_left': E((-WX, AXR, WR)), 'rear_right': E((WX, AXR, WR))},
    'seat_driver': E(EYE_L), 'seat_passenger': E(EYE_R),
    'hip_driver': E(HIP),
    'pedal_gas': E((-0.2775, PEDAL_Y - 0.03, 0.31 + 0.09)),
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
    'bounds_note': 'bounds are of the whole body.mesh, push bar and exhaust included; the hull alone is %.3f wide' % W_,
    'race_number_note': 'the groups s_seg<0 tens|1 units><a..g> are the digits\' seven segments; the game paints them by race_number (jeep.cpp)',
    'collision_boxes': [
        dict(name='nose', **cbx((-0.86, 1.93, CB), (0.86, Y_NOSE + 0.12, round(top_z(0.0, 2.12), 3)))),
        dict(name='bonnet', **cbx((-0.87, WS_BASE - 0.05, CB), (0.87, 1.93, round(top_z(0.0, 1.50), 3)))),
        dict(name='cabin', **cbx((-HALFW, -1.45, CB), (HALFW, WS_BASE - 0.05, BELT))),
        dict(name='roof', **cbx((-0.70, -1.00, BELT), (0.70, 0.22, bhi.z - 0.01))),
        dict(name='screens', **cbx((-0.70, -1.45, BELT), (0.70, -1.00, round(top_z(0.0, -1.20), 3)))),
        dict(name='boot', **cbx((-HALFW + 0.02, blo.y - 0.06, CB + 0.04), (HALFW - 0.02, -1.45, round(top_z(0.0, -1.9), 3)))),
    ],
}
LIVERIES = [7, 23, 41, 88]
for num in [0] + LIVERIES:
    INFO['race_number'] = num
    with open(os.path.join(OUT, 'car.json' if num == 0 else 'car_%d.json' % num), 'w') as f:
        json.dump(INFO, f, indent=2)
        f.write('\n')
print('CAR written to', OUT)


# ================================================================== preview renders (BANGER_PREVIEW=1)
def preview():
    num = int(os.environ.get('BANGER_NUMBER', '23'))
    COLS = {'s_paint': (0.80, 0.30, 0.03), 's_paint_dark': (0.035, 0.035, 0.04), 's_carbon': (0.10, 0.10, 0.11), 's_glass': (0.55, 0.75, 0.85),
            's_rim': (0.60, 0.61, 0.63), 's_tyre': (0.03, 0.03, 0.03), 's_brake': (0.42, 0.42, 0.44),
            's_seat': (0.66, 0.50, 0.33), 's_dash': (0.07, 0.07, 0.075), 's_metal': (0.82, 0.82, 0.81), 's_rubber': (0.015, 0.015, 0.015),
            's_light': (1.0, 0.98, 0.88), 's_light_red': (0.85, 0.04, 0.03), 's_light_amber': (1.0, 0.55, 0.05), 's_gauge': (0.92, 0.90, 0.84),
            's_light_lens': (0.86, 0.88, 0.90), 's_light_brake': (0.55, 0.0, 0.0), 's_light_rev': (0.95, 0.96, 1.0),
            PRIMER: (0.36, 0.37, 0.36), RUST: (0.30, 0.12, 0.04), TAPE: (0.62, 0.62, 0.60), RED: (0.62, 0.04, 0.03)}
    if os.environ.get('BANGER_COLOR'): COLS['s_paint'] = tuple(float(c) for c in os.environ['BANGER_COLOR'].split(','))
    for pos in range(2):
        d = (num // 10) if pos == 0 else (num % 10)
        on = '' if (pos == 0 and num < 10) else SEG7[d]
        for c in 'abcdefg': COLS['s_seg%d%s' % (pos, c)] = (0.02, 0.02, 0.02) if c in on else COLS['s_gauge']
    for ob in list(bpy.data.objects): bpy.data.objects.remove(ob)
    sc = bpy.context.scene
    mats = {}
    for g, c in COLS.items():
        m = bpy.data.materials.new('pv_' + g)
        m.diffuse_color = (c[0], c[1], c[2], 0.30 if g == 's_glass' else 1.0)
        m.roughness = 0.25 if g in ('s_paint', 's_glass', 's_rim', 's_metal') else 0.7
        m.metallic = 0.6 if g in ('s_rim', 's_metal', 's_brake') else 0.0
        mats[g] = m

    def add(name, groups, mat):
        for g, v in groups.items():
            if g in os.environ.get("BANGER_HIDE", "").split(","): continue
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
        for ax in (AXF, AXR):
            add('wheel', WHEEL, T(sx * WX, ax, WR) @ (IDN if sx > 0 else RZ(math.pi)))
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
    views = [('front34', (3.2, 5.2, 1.55), (0.0, 0.1, 0.60), 40.0, 0.03, False),
             ('rear34', (-3.3, -5.4, 1.7), (0.0, -0.2, 0.62), 40.0, 0.03, False),
             ('side', (-7.4, 0.0, 0.95), (0.0, -0.05, 0.66), 50.0, 0.03, False),
             ('top', (0.0, -0.05, 13.5), (0.0, -0.05, 0.5), 50.0, 0.03, False),
             ('interior', (-3.6, -0.20, 1.25), (0.0, -0.20, 0.75), 34.0, 2.95, False),
             ('cage', (2.6, -1.2, 1.9), (0.0, -0.1, 0.95), 35.0, 0.03, False),
             ('front', (0.5, 6.2, 0.9), (0.0, 1.0, 0.55), 45.0, 0.03, False),
             ('rear', (-0.5, -6.2, 1.0), (0.0, -1.0, 0.60), 45.0, 0.03, False),
             ('driver', (EYE_L[0], EYE_L[1], EYE_L[2] + 0.10), (-0.25, 2.5, 0.78), 14.0, 0.03, False),
             ('under', (2.8, 2.8, -2.2), (0.0, 0.0, 0.4), 35.0, 0.03, True)]
    if os.environ.get("BANGER_CAM"):
        c = [float(a) for a in os.environ["BANGER_CAM"].split(",")]
        views.append(("debug", tuple(c[0:3]), tuple(c[3:6]), c[6], c[7], False))
    only = os.environ.get('BANGER_VIEWS')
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


if os.environ.get('BANGER_PREVIEW') == '1':
    preview()
