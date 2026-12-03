# Builds the AMBULANCE (2026-12-01): the van of tools/van/make_van.py (its hull, cab, running gear and
# car.json are made by the same code, copied here) dressed as an ambulance - a band of red and yellow
# blocks along the flanks, AMBULANCE on the flanks and the back, red crosses, chevrons on the back
# doors, blue beacons and strobes, scene lights, an air-conditioning pod (ambulance_kit below). The
# flashing light bar on the roof is the engine's (jeep.cpp police_init: the NPC cars' light bars).
# The van's own description follows - an original mid-size panel delivery van (one box, front engine, short sloping
# nose, cab-forward) - in Blender and exports it for the game (same pipeline and file formats as
# tools/saloon/make_saloon.py and tools/pickup/make_pickup.py):
#   "C:\Program Files\Blender Foundation\Blender 5.3\blender.exe" -b --python tools/ambulance/make_ambulance.py
# (set AMB_PREVIEW=1 to also render assets/ambulance/preview_*.png with back-face culling on;
#  AMB_VIEWS=front34,side limits the views)
# Output (assets/ambulance/):
#   body.mesh      everything except the four road wheels and the steering wheel.
#                  Origin: on the ground under the middle of the wheelbase.
#   wheel.mesh     ONE wheel (tyre, steel rim with a hubcap, brake disc, caliper), centred on the
#                  origin, axle along the engine's X axis. Its OUTER face looks toward +X: draw it
#                  as it is for the right-hand wheels, turned 180 degrees about Y for the left.
#   steering.mesh  the steering wheel alone. Origin: the centre of the rim's plane (its hub).
#                  In the file its rotation axis is the engine's +Z (0, 0, 1) - the side the
#                  driver is on - and it is NOT tilted. To place it: spin it about its own Z,
#                  then rotate about the engine's +X by -STEER_TILT degrees, then translate to
#                  "steering_hub". The van's column is steep, so the wheel lies nearly flat.
#   car.json       the numbers the engine needs (same keys as assets/saloon/car.json).
# File format: "mesh <name> <triangles>", then per vertex: position, normal, uv (uv in metres).
#
# How the body is made: a coarse cage of cross-sections -> Catmull-Clark subdivision -> boolean
# cuts (wheel housings, the cab and the cargo box as two hollows with a bulkhead between them,
# window openings, light pockets, panel gaps, swage lines ...) -> triangles with normals smoothed
# below a crease angle. Everything else is put together from primitives. No badges, logos or
# lettering anywhere.
#
# The front doors: the game cuts them out of body.mesh by a box (see car.json "seat_driver"):
# front edge at seat z - 1.05, rear edge at seat z + 0.50, |x| > |seat x| + 0.30. The door gaps
# below are drawn on exactly that box (DOOR_F / DOOR_R); the A-pillar slants behind the door's
# front edge, so a small fixed quarter light sits ahead of each door window.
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
OUT = os.path.join(ROOT, 'assets', 'ambulance')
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
WR, WW = 0.34, 0.215           # wheel radius, tyre width
WB, TRACK = 3.30, 1.70
AXF, AXR = WB / 2, -WB / 2     # axle lines (Y)
WX = TRACK / 2
HALFW = 1.00                   # half the body's width
Y_FRONT, Y_REAR = 2.60, -2.66  # the hull's ends (the rear bumper reaches 0.06 further back)
Z_ROOF = 2.30
Z_BOT = 0.32                   # underside of the hull
ARCH_A, ARCH_H, ARCH_P = 0.43, 0.42, 2.4       # wheel opening: half length, height over the axle, squareness
ARCH_X = 0.66                  # the wheel housings' inner wall
FLOOR = 0.55                   # cab floor
CARGO_FLOOR = 0.60
BH = -0.50                     # the bulkhead (cab side)
SEAT_X = 0.55
SEAT_TOP = 0.85                # top of the seat cushions
STEER_TILT = 58.0              # the column rises toward the driver at this angle from the horizontal
STEER_R = 0.21                 # a big wheel
STEER_HUB = (-SEAT_X, 0.57, 1.30)
HIP = (-SEAT_X, 0.15, SEAT_TOP + 0.10)       # 0.95 over the ground
EYE_L = (-SEAT_X, HIP[1], HIP[2] + 0.52)     # "seat_driver": the engine puts the hip 0.52 under it
EYE_R = (SEAT_X, HIP[1], HIP[2] + 0.52)
DOOR_F, DOOR_R = HIP[1] + 1.05, HIP[1] - 0.50  # the game's door box (Blender Y)
DOOR_X = SEAT_X + 0.30
LEGS = 0.0                     # 0 = upright chair, 1 = low seat with the legs stretched forward
SEAT_BACK = 7.0
PAINT, DARK, CARBON, METAL, RUBBER, GLASS, DASH, SEAT = 's_paint', 's_paint_dark', 's_carbon', 's_metal', 's_rubber', 's_glass', 's_dash', 's_seat'
GROUPS = ['s_paint', 's_paint_dark', 's_carbon', 's_glass', 's_rim', 's_tyre', 's_brake', 's_caliper', 's_seat', 's_dash', 's_metal',
          's_rubber', 's_light', 's_light_lens', 's_light_drl', 's_light_red', 's_light_brake', 's_light_amber', 's_light_rev', 's_gauge', 's_red', 's_yellow', 's_blue']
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
    if os.environ.get("AMB_DEBUG") == "1":
        for k, c in enumerate(CUTS):
            m = body.modifiers.new("cut", "BOOLEAN")
            m.operation = "DIFFERENCE"; m.object = c; m.solver = "EXACT"
            body = bake(body, name)
            xs = [v.co for v in body.data.vertices]
            print("CAR cut %d (%d verts in cutter, first %s): body %d polys, y %.2f..%.2f z %.2f..%.2f" % (k, len(c.data.vertices), tuple(round(a, 2) for a in c.data.vertices[0].co), len(body.data.polygons), min(p.y for p in xs), max(p.y for p in xs), min(p.z for p in xs), max(p.z for p in xs)))
    for c in ([] if os.environ.get("AMB_DEBUG") == "1" else CUTS):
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
    """In the frame of wheel.mesh: axle = X, outer face toward +X. A road tyre on a plain
    pressed-steel wheel with a hubcap."""
    hw = WW / 2
    with xf(PX):                                        # lathe axis (local z) -> X
        half = [(0.205, -0.094), (0.214, -0.103), (0.236, -hw), (0.290, -hw), (0.316, -0.104), (0.331, -0.096), (0.338, -0.082),
                (0.340, -0.066), (0.340, -0.052), (0.332, -0.049), (0.332, -0.038), (0.340, -0.035), (0.340, -0.012), (0.332, -0.009),
                (0.332, 0.0)]
        tyre = half + [(r, -x) for r, x in reversed(half[:-1])]
        lathe('s_tyre', tyre, 56, uref=WR, sharp=0.80)
        # tread sipes: shallow slanted slots across the shoulder blocks
        for k in range(40):
            for s in (1, -1):
                th = TAU * (k + (0.5 if s < 0 else 0.0)) / 40
                c, sn = math.cos(th), math.sin(th)
                a = Vector((0.3405 * c, 0.3405 * sn, s * 0.056)); b = Vector((0.3405 * math.cos(th + 0.03), 0.3405 * math.sin(th + 0.03), s * 0.098))
                obox('s_rubber', a, b, 0.006, 0.004, (c, sn, 0))
        # the rim: flanges and barrel (faces inward), then the dished disc and the hubcap
        lathe('s_rim', [(0.205, 0.086), (0.211, 0.096), (0.205, 0.101), (0.193, 0.098), (0.187, 0.083), (0.181, -0.080), (0.193, -0.094),
                        (0.205, -0.098), (0.211, -0.093), (0.205, -0.085)], 40)
        lathe('s_rim', [(0.184, 0.010), (0.176, 0.030), (0.160, 0.046), (0.135, 0.052), (0.118, 0.056), (0.104, 0.068), (0.0, 0.070)], 40)
        for k in range(8):                              # the disc's vent holes (dark ovals)
            a = TAU * (k + 0.5) / 8
            c = Vector((0.145 * math.cos(a), 0.145 * math.sin(a), 0.0505))
            with xf(T(c.x, c.y, c.z) @ RZ(a)):
                with xf(Matrix.Diagonal((1.0, 0.65, 1.0, 1.0))):
                    cyl('s_tyre', (0, 0, -0.002), (0, 0, 0.0025), 0.024, 12, (False, True))
        lathe('s_metal', [(0.112, 0.060), (0.110, 0.072), (0.100, 0.082), (0.080, 0.090), (0.045, 0.095), (0.0, 0.0965)], 32)
        lathe('s_rim', [(0.024, 0.0962), (0.0, 0.0968)], 16)                  # plain centre, no badge
        # brake: disc with its bell, caliper on top (behind the steel disc)
        lathe('s_brake', [(0.080, -0.060), (0.150, -0.060), (0.150, -0.032), (0.080, -0.032)], 32)
        lathe('s_metal', [(0.0, -0.090), (0.050, -0.090), (0.050, -0.040), (0.082, -0.040), (0.082, 0.008), (0.070, 0.008)], 20)
        arc = [(r * math.cos(rad(a)), r * math.sin(rad(a))) for r, aa in ((0.172, range(60, 121, 10)), (0.105, range(120, 59, -10))) for a in aa]
        prism('s_caliper', arc, -0.075, -0.018, 0.006)


# ================================================================== the steering wheel
def build_steering():
    """In the frame of steering.mesh after RX(90): axis = Blender -Y = engine +Z."""
    with xf(RX(rad(90.0))):                             # local z (toward the driver) -> Blender -Y
        R = STEER_R
        with smooth(60.0):
            pipe('s_dash', [(R * math.cos(TAU * i / 44), R * math.sin(TAU * i / 44), 0.0) for i in range(44)], 0.0165, 10, closed=True)
        for a, w in ((200.0, 0.050), (340.0, 0.050)):                    # two low spokes
            c, s = math.cos(rad(a)), math.sin(rad(a))
            obox('s_carbon', (0.060 * c, 0.060 * s - 0.006, -0.030), (0.200 * c, 0.200 * s, -0.003), w, 0.016, (0, 0, 1), 0.005)
        lathe('s_dash', [(0.080, -0.060), (0.082, -0.030), (0.072, -0.015), (0.040, -0.008), (0.0, -0.007)], 24)
        lathe('s_carbon', [(0.036, -0.120), (0.044, -0.060), (0.080, -0.060)], 20)
        lathe('s_metal', [(0.024, -0.0095), (0.020, -0.0055), (0.0, -0.005)], 16)          # a plain boss, no badge


# ================================================================== the body shell
NR = 22                         # points per cross-section (12 on a half, centre points shared)
K = {}                          # things measured on the hull that the fittings need


def make_shell():
    def R(y, w, zb, zc, zs, ins, U, sw=0.0):
        half = [(0.0, zb), (0.55 * w, zb), (w - 0.07, zb), (w - 0.012, zb + 0.05), (w - 0.004, zc), (w, 0.5 * (zc + zs) + 0.05),
                (w - 0.004, zs - 0.05), (w - ins, zs)] + list(U)
        return [y, sw, w, half]
    def bon(w, zt, c): return [(w - 0.09, zt), (0.60 * w, zt + c), (0.30 * w, zt + 1.6 * c), (0.0, zt + 1.8 * c)]
    def roof(w, zr): return [(w - 0.03, zr - 0.30), (w - 0.075, zr - 0.025), (0.55 * w, zr), (0.0, zr + 0.006)]
    def mixr(a, b, t):
        return [lerp(a[0], b[0], t), lerp(a[1], b[1], t), lerp(a[2], b[2], t), [(lerp(p[0], q[0], t), lerp(p[1], q[1], t)) for p, q in zip(a[3], b[3])]]
    N0 = R(2.60, 0.86, 0.42, 0.56, 0.95, 0.05, bon(0.86, 0.985, 0.006), 0.06)
    N1 = R(2.52, 0.96, 0.36, 0.53, 1.01, 0.05, bon(0.96, 1.04, 0.012))
    N2 = R(2.30, 0.995, 0.33, 0.51, 1.08, 0.04, bon(0.995, 1.11, 0.016))
    N3 = R(2.02, 1.00, 0.32, 0.50, 1.14, 0.035, bon(1.00, 1.17, 0.02))
    W0 = R(1.82, 1.00, 0.32, 0.50, 1.18, 0.03, bon(1.00, 1.215, 0.02))
    W1 = R(1.00, 1.00, 0.32, 0.50, 1.25, 0.015, roof(1.00, 2.22))
    C0 = R(0.78, 1.00, 0.32, 0.50, 1.26, 0.012, roof(1.00, 2.30))
    C1 = R(-0.50, 1.00, 0.32, 0.50, 1.26, 0.012, roof(1.00, 2.30))
    B1 = R(-1.60, 1.00, 0.32, 0.50, 1.26, 0.012, roof(1.00, 2.30))
    B2 = R(-2.40, 1.00, 0.32, 0.50, 1.26, 0.012, roof(1.00, 2.30))
    B3 = R(-2.63, 0.995, 0.33, 0.51, 1.26, 0.012, roof(0.995, 2.295))
    B4 = R(-2.70, 0.97, 0.37, 0.53, 1.26, 0.012, roof(0.97, 2.26), 0.012)
    RG = [N0, N1, N2, N3, W0, mixr(W0, W1, 0.07), mixr(W0, W1, 0.93), W1, C0, C1, B1, B2, B3, B4]
    WSI = (5, 6)                                         # the rings at the windscreen's ends
    verts = []; faces = []; fm = []
    for y, sw, w, half in RG:
        ring = [(x, y - sw * (x / w) ** 2, z) for x, z in half] + [(-half[j][0], y - sw * (half[j][0] / w) ** 2, half[j][1]) for j in range(10, 0, -1)]
        assert len(ring) == NR
        verts += ring
    def gm(k):
        kk = k if k < 11 else NR - 1 - k
        return DARK if kk <= 3 else PAINT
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
                if k == 4: cr = 0.5
                elif k == 7: cr = 0.35
                elif k == 9 and ia >= 7 and ib >= 7: cr = 0.55
                elif k == 8 and ia >= 7 and ib >= 7: cr = 0.3
            elif ia == ib:
                if ia == 0: cr = 0.6
                elif ia in WSI and min(ka, NR - ka) >= 8 and min(kb, NR - kb) >= 8: cr = 0.7
                elif ia == last: cr = 0.85
                elif ia == last - 1: cr = 0.4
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
        v.co.z = Z_BOT + (v.co.z - z0) * (Z_ROOF - Z_BOT) / (z1 - z0)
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
def Rr(x, z): return Vector((x, tail_y(x, z), z))        # a point on the rear face


def cavity(ys, floor, skin, g, xmax=9.0):
    """A hollow that follows the hull at `skin` inside it, from the floor up, through the rows ys."""
    V = []; n = 0
    for y in ys:
        zt = top_z(0.0, y) - skin
        half = []
        for t in (0.03, 0.25, 0.50, 0.70, 0.84, 0.93):
            z = lerp(floor + 0.04, zt, t)
            try: x = side_x(y, z) - skin
            except AssertionError: x = half[-1][0]
            x = min(x, xmax)
            half.append((x, min(z, top_z(x, y) - skin)))
        xl = half[-1][0]
        for f in (0.66, 0.33):
            half.append((xl * f, top_z(xl * f, y) - skin))
        half = [(half[0][0] - 0.02, floor)] + half
        ring = [(0.0, floor)] + half + [(0.0, zt)] + [(-x, z) for x, z in reversed(half)]
        n = len(ring)
        V += [(x, y, z) for x, z in ring]
    F = []
    for i in range(len(ys) - 1):
        for k in range(n):
            a, b = i * n + k, i * n + (k + 1) % n
            F.append((a, b, b + n, a + n))
    F += [tuple(range(n)), tuple(range((len(ys) - 1) * n, len(ys) * n))]
    cutter(V, F, g)


def build_shell():
    """The subdivided hull with every opening cut into it; fills BVH (the uncut surface)."""
    global BVH
    body = make_shell()
    BVH = bvh_of(body.data)
    K['ty'] = tail_y(0.0, 1.2)
    K['ny'] = nose_y(0.0, 0.80)
    print('CAR tail profile', [(x, round(tail_y(x, 1.1), 3)) for x in (0.80, 0.85, 0.88, 0.91, 0.94, 0.96, 0.98, 0.99)], 'side at -2.5/-2.6', round(side_x(-2.5, 1.1), 3), round(side_x(-2.6, 1.1), 3))
    print('CAR hull: tail %.3f, nose %.3f, roof %.3f, bonnet %.3f / %.3f, cowl %.3f, screen z at y 1.4 %.3f, side %.3f %.3f' %
          (K['ty'], K['ny'], top_z(0, -0.3), top_z(0, 2.4), top_z(0, 2.0), top_z(0, 1.80), top_z(0, 1.4), side_x(0.3, 1.0), side_x(0.3, 1.9)))
    # wheel housings
    for yc in (AXF, AXR):
        out = [(yc + ARCH_A, -0.2)] + arch_outline(yc) + [(yc - ARCH_A, -0.2)]
        m = len(out); V = []
        for x in (ARCH_X, 1.4): V += [(x, y, z) for y, z in out]
        F = [(i, (i + 1) % m, m + (i + 1) % m, m + i) for i in range(m)] + [tuple(range(m)), tuple(range(m, 2 * m))]
        cutter(V, F, DARK, True)
    # the cab and the cargo box: two hollows, the bulkhead between them
    cavity([1.64, 1.52, 1.38, 1.22, 1.0, 0.7, 0.35, 0.0, -0.3, BH], FLOOR, 0.05, CARBON)
    K['cargo_y0'] = BH - 0.06; K['cargo_y1'] = K['ty'] + 0.05
    cavity([K['cargo_y0'], -0.9, -1.4, -1.9, -2.3, -2.55, K['cargo_y1']], CARGO_FLOOR, 0.045, DARK)
    box_cutter((-0.34, BH - 0.12, 1.60), (0.34, BH + 0.06, 1.90), DARK)             # the bulkhead's window
    # grille, lower intake, head lamp and tail lamp pockets
    g2 = cast_grid(patch((-0.44, 0.70), (0.44, 0.70), (0.44, 0.93), (-0.44, 0.93), (1, 4.0), 6.0), 11, 5, (0, -1, 0))
    slab(g2, (0, 1, 0), 0.06, 0.05, DARK, DARK)
    K['grille'] = g2
    g2 = cast_grid(patch((-0.56, 0.43), (0.56, 0.43), (0.56, 0.52), (-0.56, 0.52), (1, 4.0)), 9, 3, (0, -1, 0))
    slab(g2, (0, 1, 0), 0.06, 0.04, DARK, DARK)
    K['intake'] = g2
    g2 = cast_grid(patch((0.52, 0.74), (0.88, 0.76), (0.88, 0.95), (0.52, 0.95), (1, 4.0)), 9, 5, (0, -1, 0))
    slab(g2, (0, 1, 0), 0.10, 0.07, DARK, DARK, True)
    K['head'] = g2
    g2 = cast_grid(patch((0.87, 0.72), (0.972, 0.72), (0.972, 1.50), (0.87, 1.50), (1, -4.0), 8.0), 4, 9, (0, 1, 0))
    slab(g2, (0, -1, 0), 0.06, 0.03, DARK, DARK, True)
    K['tail'] = g2
    # glazing: windscreen, quarter lights, door windows, bulkhead, rear door windows
    g2 = cast_grid(patch((-0.89, 1.74), (0.89, 1.74), (0.83, 1.07), (-0.83, 1.07), (2, 4.0), 3.0), 13, 7, (0, 0, -1))
    slab(g2, (0, 0, 1), 0.06, 0.10, RUBBER, RUBBER)
    K['ws'] = g2
    g2 = cast_grid(bilin((1.58, 1.33), (1.25, 1.33), (1.25, 1.60), (1.27, 1.60), (0, 3.0)), 4, 4, (-1, 0, 0))
    slab(g2, (1, 0, 0), 0.06, 0.10, RUBBER, RUBBER, True)
    K['wq'] = g2
    g2 = cast_grid(patch((1.13, 1.33), (-0.27, 1.33), (-0.27, 1.92), (0.90, 1.92), (0, 3.0), 4.0), 10, 6, (-1, 0, 0))
    slab(g2, (1, 0, 0), 0.06, 0.10, RUBBER, RUBBER, True)
    K['wf'] = g2
    g2 = cast_grid(patch((0.10, 1.50), (0.78, 1.50), (0.78, 2.00), (0.10, 2.00), (1, -4.0), 4.0), 6, 5, (0, 1, 0))
    slab(g2, (0, -1, 0), 0.05, 0.11, RUBBER, RUBBER, True)
    K['rw'] = g2
    # panel gaps: cab doors, sliding door (right), bonnet, rear barn doors, fuel flap
    groove([S(DOOR_F, 0.38), S(DOOR_F, 1.62), S(1.06, 1.86), S(0.96, 1.99), S(DOOR_R, 1.99), S(DOOR_R, 0.38)], True, mirror=True, radius=0.05)
    groove([S(-0.45, 0.38), S(-0.45, 1.99), S(-1.68, 1.99), S(-1.68, 0.38)], True, radius=0.05)
    groove([Tp(-0.86, 1.92), Tp(-0.86, 2.46), Tp(0.86, 2.46), Tp(0.86, 1.92)], False, radius=0.07)
    groove([Rr(0.875, 0.56), Rr(0.875, 2.14), Rr(-0.875, 2.14), Rr(-0.875, 0.56)], True, radius=0.03)
    groove([Rr(0.0, 0.56), Rr(0.0, 2.14)], False, radius=0.01)
    fp = [S(-2.05, 1.12), S(-2.22, 1.12), S(-2.22, 0.98), S(-2.05, 0.98)]
    groove([(-p.x, p.y, p.z) for p in fp], True, radius=0.035)
    # swage lines along the cargo flanks (shallow painted channels)
    groove([S(-0.50, 1.02), S(-2.58, 1.02)], False, hw=0.010, depth=0.006, mirror=True, g=PAINT)
    groove([S(-0.50, 1.80), S(-2.58, 1.80)], False, hw=0.008, depth=0.005, mirror=True, g=PAINT)
    groove([S(DOOR_F - 0.02, 1.02), S(2.42, 1.02)], False, hw=0.010, depth=0.006, mirror=True, g=PAINT)
    body = apply_cuts(body, 'shell3')
    return body


# ================================================================== the body
def gauge(x, y, z, r, needle_deg, tilt=0.0):
    with xf(T(x, y, z) @ RX(rad(90.0 + tilt))):          # local z -> toward the driver (-Y)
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


def build_body():
    body = build_shell()
    # ---------------------------------------------------------------- the hull
    with smooth(38.0, 'box'):
        for g, P in tris_of(body): tri(g, P)
    ty = K['ty']; ny = K['ny']

    # ---------------------------------------------------------------- glazing
    glass(K['ws'], (0, 0, 1), False)
    glass(K['wq'], (1, 0, 0), True)
    glass(K['wf'], (1, 0, 0), True)
    glass(K['rw'], (0, -1, 0), True)
    bw = [[Vector((-0.34 + 0.68 * i, BH - 0.03, 1.60 + 0.30 * j)) for j in range(2)] for i in range(2)]
    with smooth(60.0):
        if True:
            quad2(GLASS, bw[0][0], bw[1][0], bw[1][1], bw[0][1])
        pipe(DARK, [Vector((-0.34, BH - 0.03, 1.60)), Vector((0.34, BH - 0.03, 1.60)), Vector((0.34, BH - 0.03, 1.90)), Vector((-0.34, BH - 0.03, 1.90))],
             0.012, 5, closed=True)
    for x in (-0.25, -0.12, 0.0, 0.12, 0.25):                                     # a guard grille behind it
        cyl(METAL, (x, BH - 0.075, 1.60), (x, BH - 0.075, 1.90), 0.004, 6, False)
    # the dark cowl panel between bonnet and screen
    yw = K['ws'][6][0].y + 0.01
    cw = [[Tp(-0.86 + 0.215 * i, y) for y in (yw + 0.09, yw + 0.045, yw)] for i in range(9)]
    with smooth(60.0): slabmesh(DARK, cw, (0, 0, 1), 0.005, -0.02)
    # wipers, parked on the lower edge of the screen
    GP = K['ws']; NS = len(GP) - 1
    gn = (GP[NS // 2][2] - GP[NS // 2][1]).cross(Vector((1, 0, 0))).normalized()
    if gn.z < 0: gn = -gn
    for i0, i1, ip in ((1, 6, 6), (7, 12, 12)):
        wa = GP[i0][0].lerp(GP[i0][1], 0.25) + gn * 0.016; wb = GP[i1][0].lerp(GP[i1][1], 0.25) + gn * 0.016
        obox(RUBBER, wa, wb, 0.016, 0.014, gn)
        piv = GP[ip][0] + gn * 0.014 + Vector((0.05, 0.035, -0.01))
        cyl(METAL, piv - gn * 0.03, piv + gn * 0.012, 0.013, 10)
        obox(RUBBER, piv + gn * 0.010, (wa + wb) / 2 + gn * 0.010, 0.014, 0.006, gn)
    # ---------------------------------------------------------------- front: grille, lamps, bumper step, plate
    gr = K['grille']; nu, nv = len(gr), len(gr[0])
    back = Vector((0, -0.022, 0))
    with smooth(60.0):
        pipe(DARK, [p + Vector((0, 0.002, 0)) for p in perimeter(gr)], 0.012, 6, closed=True)
    for j in range(1, nv - 1):                                                                       # horizontal slats
        for i in range(nu - 1):
            a, b = gr[i][j] + back, gr[i + 1][j] + back
            a = Vector((a.x, a.y, gr[0][j].z)); b = Vector((b.x, b.y, gr[0][j].z))
            obox(DARK, a, b, 0.030, 0.026, (0, 1, 0))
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
            mid = nv // 2
            # The lamp unit behind the clear cover (sections by material, the engine lights each by itself):
            # two reflector bowls (s_light_lens, glow dimly with the beam) - the outer one holds a projector
            # (its lens is the low beam, s_light), the inner one two LED cells (s_light) - a daytime running
            # strip along the top and down the inner edge (s_light_drl), the indicator at the outer edge.
            for kind, pc, r in (('led', hl[2][mid].lerp(hl[3][mid], 0.5), 0.040), ('proj', hl[5][mid], 0.044)):
                p = pc - Vector((0, 0.062, 0))
                with xf(T(p.x, min(p.y, hl[4][mid].y - 0.062), p.z) @ RX(rad(-90.0))):
                    lathe(METAL, [(r * 1.30, -0.01), (r * 1.30, 0.014), (r, 0.018)], 18)                 # bezel
                    lathe('s_light_lens', [(r, 0.018), (r * 0.62, 0.008), (r * 0.30, 0.003), (0.0, 0.002)], 18)   # the bowl, hollow
                    if kind == 'proj':
                        lathe(METAL, [(0.027, 0.002), (0.027, 0.021), (0.022, 0.023)], 16)                # the projector's barrel
                        lathe('s_light', [(0.022, 0.023), (0.019, 0.030), (0.011, 0.035), (0.0, 0.037)], 16)
                    else:
                        for s in (-1, 1):                                                                  # two cells, one over the other
                            cbox(DARK, (-0.021, s * 0.013 - 0.011, 0.003), (0.021, s * 0.013 + 0.011, 0.015), 0.002)
                            cbox('s_light', (-0.017, s * 0.013 - 0.007, 0.010), (0.017, s * 0.013 + 0.007, 0.019), 0.002)
            drl = [hl[i][nv - 1].lerp(hl[i][nv - 2], 0.7) for i in range(nu - 3, 0, -1)] + [hl[0][j].lerp(hl[1][j], 0.75) for j in range(nv - 2, 0, -1)]
            pipe('s_light_drl', [q - Vector((0, 0.022, 0)) for q in drl], 0.007, 6)
            pipe('s_light_amber', [hl[nu - 2][j] - Vector((0, 0.026, 0)) for j in range(1, nv - 1)], 0.012, 6)   # indicator
            # side repeater on the front wing
            p = S(2.10, 0.92)
            cbox('s_light_amber', p + Vector((-0.006, -0.035, -0.012)), p + Vector((0.006, 0.035, 0.012)), 0.004)
            # fog lamp in the bumper
            fz = 0.49; fx = 0.74; fy = nose_y(fx, fz)
            with xf(T(fx, fy - 0.004, fz) @ RX(rad(-90.0))):
                lathe(DARK, [(0.050, -0.03), (0.050, 0.006), (0.040, 0.012)], 20)
                lathe('s_light_lens', [(0.040, 0.012), (0.030, 0.016), (0.015, 0.0174)], 20)       # a reflector lamp: its face ...
                lathe('s_light', [(0.015, 0.0174), (0.011, 0.0215), (0.0, 0.0235)], 12)                # ... and the bulb's spot
    cy = nose_y(0.0, 0.60)
    cbox(DARK, (-0.24, cy - 0.004, 0.565), (0.24, cy + 0.02, 0.675), 0.006)                       # blank plate panel
    cbox(DARK, (-0.62, nose_y(0.0, 0.40) - 0.10, 0.34), (0.62, nose_y(0.0, 0.40) + 0.01, 0.37), 0.01)     # chin spoiler

    # ---------------------------------------------------------------- rear: lamps, bumper step, doors' hardware
    tl = K['tail']
    # tall clusters, top to bottom: tail, brake, indicator, reverse - a dark surround, dark dividers between
    def tg(i, j): return ('s_light_rev', 's_light_rev', 's_light_amber', 's_light_amber', 's_light_brake', 's_light_brake', 's_light_red', 's_light_red')[j]
    for m in (IDN, MIR):
        with xf(m):
            with smooth(60.0): slabmesh(tg, tl, (0, -1, 0), 0.006, -0.028)
            for j in (2, 4, 6):                                                                  # dividers
                obox(DARK, tl[0][j] - Vector((0.001, 0.010, 0)), tl[-1][j] - Vector((-0.003, 0.010, 0)), 0.008, 0.012, (0, 0, 1))
            with smooth(60.0): pipe(DARK, [q - Vector((0, 0.004, 0)) for q in perimeter(tl)], 0.006, 5, closed=True)
    hy = tail_y(0.0, 2.22)
    cbox(DARK, (-0.175, hy - 0.006, 2.199), (0.175, hy + 0.02, 2.238), 0.004)                      # high brake light: housing ...
    for i in range(8):                                                                             # ... and a row of cells
        cbox('s_light_brake', (-0.16 + 0.04 * i + 0.002, hy - 0.011, 2.206), (-0.12 + 0.04 * i - 0.002, hy + 0.01, 2.231), 0.003)
    by0, by1 = ty - 0.06, ty + 0.12
    with smooth(40.0, 'box'):
        cbox(DARK, (-0.985, by0, 0.36), (0.985, by1, 0.55), 0.035)                                 # rear bumper
    cbox(RUBBER, (-0.50, by0 + 0.008, 0.55), (0.50, ty - 0.006, 0.558), 0.003)                     # its step pad
    for i in range(10):
        x = -0.45 + 0.10 * i
        box(DARK, (x - 0.03, by0 + 0.014, 0.558), (x + 0.03, ty - 0.012, 0.562), '-z')
    cbox(DARK, (-0.24, ty - 0.010, 0.60), (0.24, ty + 0.01, 0.71), 0.006)                          # blank plate panel
    for sx in (-1, 1):
        cbox('s_light_red', (sx * 0.86 - 0.06, by0 - 0.003, 0.43), (sx * 0.86 + 0.06, by0 + 0.01, 0.47), 0.004)   # reflectors
        for z in (0.78, 1.36, 1.98):                                                              # barn door hinges
            p = Rr(sx * 0.875, z)
            cbox(DARK, (sx * 0.84 - 0.025, p.y - 0.022, z - 0.035), (sx * 0.84 + 0.045, p.y + 0.01, z + 0.035), 0.006)
            cyl(METAL, (sx * 0.875, p.y - 0.03, z - 0.05), (sx * 0.875, p.y - 0.03, z + 0.05), 0.010, 8)
    p = Rr(0.10, 1.20)                                                                            # handle on the right-hand door
    cbox(DARK, (0.04, p.y - 0.012, 1.17), (0.20, p.y + 0.004, 1.23), 0.006)
    obox(METAL, (0.06, p.y - 0.028, 1.20), (0.18, p.y - 0.028, 1.20), 0.022, 0.014, (0, -1, 0), 0.005)
    cbox(METAL, (-0.035, p.y - 0.02, 1.08), (-0.005, p.y + 0.004, 1.11), 0.004)                     # lock barrel
    with xf(T(0.26, by0 + 0.02, 0.37) @ RX(rad(90.0))):                                            # exhaust tip (local z -> rearward)
        lathe(METAL, [(0.034, -0.12), (0.034, 0.0), (0.027, 0.0), (0.027, -0.09)], 16)
        lathe(DARK, [(0.027, -0.09), (0.0, -0.09)], 16)
    with smooth(60.0):
        pipe(DARK, fillet([(0.32, 2.0, 0.42), (0.32, 1.0, 0.36), (0.30, -0.6, 0.36), (0.30, -1.2, 0.36), (0.26, -2.2, 0.37),
                           (0.26, by0 + 0.10, 0.37)], 0.05, 3), 0.024, 8)
    cyl(DARK, (0.30, -0.70, 0.37), (0.30, -0.10, 0.37), 0.08, 14)                                 # silencer

    # ---------------------------------------------------------------- running gear that shows
    for sx in (-1, 1):
        box(DARK, (sx * 0.40, -2.55, 0.30), (sx * 0.48, 2.2, 0.36))                                 # frame rails
        cyl(DARK, (sx * 0.40, AXF, WR), (sx * 0.74, AXF, WR), 0.045, 12)                           # drive shafts
        cyl(METAL, (sx * 0.60, AXF, 0.40), (sx * 0.56, AXF, 0.80), 0.022, 10)                      # front strut
        cyl(DARK, (sx * 0.59, AXF, 0.55), (sx * 0.565, AXF, 0.78), 0.055, 12)
        cyl(METAL, (sx * 0.56, AXR - 0.10, 0.36), (sx * 0.54, AXR - 0.16, 0.70), 0.022, 10)        # rear damper
        for k in range(4):                                                                         # leaf spring
            z = WR + 0.03 + 0.016 * k; hl_ = 0.62 - 0.12 * k
            cbox(DARK, (sx * 0.62, AXR - hl_, z), (sx * 0.68, AXR + hl_, z + 0.014), 0.003)
    cyl(DARK, (-0.76, AXR, WR), (0.76, AXR, WR), 0.045, 12)                                       # rear beam axle
    cbox(DARK, (-0.45, 1.70, 0.36), (0.45, 2.30, 0.42), 0.02)                                     # engine sump guard

    # ---------------------------------------------------------------- cab steps, handles, sliding door rail
    for m in (IDN, MIR):
        with xf(m):
            cbox(DARK, (0.70, -0.30, 0.24), (0.985, 1.10, 0.295), 0.012)                            # cab step (under the door box)
            for k in range(11):
                y = -0.24 + 0.12 * k
                box(RUBBER, (0.74, y, 0.295), (0.96, y + 0.07, 0.299), '-z')
            y = DOOR_R + 0.14                                                                      # cab door handle
            xs = side_x(y, 1.20)
            cbox(DARK, (xs - 0.01, y - 0.08, 1.175), (xs + 0.004, y + 0.08, 1.225), 0.004)
            obox(METAL, (xs + 0.016, y - 0.065, 1.20), (xs + 0.016, y + 0.065, 1.20), 0.026, 0.014, (1, 0, 0), 0.005)
    # sliding door (right): its rail behind the door at window height, handle, lower track cover
    for z in (1.40,):
        pts = [S(y, z) + Vector((0.008, 0, 0)) for y in (-1.66, -1.90, -2.15, -2.36)]
        with smooth(50.0):
            for a, b in zip(pts[:-1], pts[1:]):
                obox(DARK, a, b, 0.032, 0.022, (0, 0, 1), 0.006)
    xs = side_x(-0.58, 1.20)
    cbox(DARK, (xs - 0.01, -0.66, 1.17), (xs + 0.004, -0.50, 1.23), 0.004)
    obox(METAL, (xs + 0.016, -0.645, 1.20), (xs + 0.016, -0.515, 1.20), 0.026, 0.014, (1, 0, 0), 0.005)
    for y0, y1 in ((-0.47, -1.66),):
        a, b = S(y0, 0.45), S(y1, 0.45)
        obox(DARK, a + Vector((0.004, 0, 0)), b + Vector((0.004, 0, 0)), 0.016, 0.03, (0, 0, 1), 0.004)

    # ---------------------------------------------------------------- the cab: seats
    dy = HIP[1] + 0.085                                                    # the path below is drawn for a hip at y -0.085
    dz = SEAT_TOP - 0.80                                                   # ... and a 0.80 cushion
    fpath = [(0.285, 0.66), (0.27, 0.70), (0.24, 0.775), (0.10, 0.80), (-0.10, 0.80), (-0.22, 0.79), (-0.285, 0.86), (-0.33, 1.05), (-0.37, 1.25),
             (-0.40, 1.42), (-0.415, 1.50), (-0.42, 1.53)]
    fpath = [(y if y > -0.285 else -0.285 + (y + 0.285) * 0.6, z) for y, z in fpath]     # a more upright back
    fpar = [(0.21, 0.004, 0.06), (0.24, 0.015, 0.10), (0.25, 0.03, 0.14), (0.25, 0.04, 0.14), (0.25, 0.045, 0.13), (0.25, 0.05, 0.12), (0.25, 0.06, 0.11),
            (0.25, 0.07, 0.10), (0.245, 0.06, 0.09), (0.22, 0.04, 0.08), (0.19, 0.02, 0.07), (0.13, 0.004, 0.04)]
    fpath = [(y + dy, z + dz) for y, z in fpath]
    seat(-SEAT_X, fpath, fpar)
    cbox(CARBON, (-SEAT_X - 0.20, -0.22 + dy, FLOOR), (-SEAT_X + 0.20, 0.20 + dy, 0.69 + dz), 0.02)
    hy_ = -0.285 - 0.14 * 0.6 + dy
    ball(SEAT, (-SEAT_X, hy_ - 0.01, 1.60 + dz), 1.0, 16, 10, (0.13, 0.055, 0.095))
    for ddx in (-0.06, 0.06): cyl(METAL, (-SEAT_X + ddx, hy_, 1.46 + dz), (-SEAT_X + ddx, hy_ - 0.005, 1.58 + dz), 0.007, 6)
    bx = (0.08 + DOOR_X - 0.01) / 2; bwid = (DOOR_X - 0.01 - 0.08) / 2       # the passenger bench (two places)
    bpar = [(bwid, b, t) for _, b, t in fpar]
    seat(bx, fpath, bpar)
    cbox(CARBON, (bx - bwid + 0.02, -0.22 + dy, FLOOR), (bx + bwid - 0.02, 0.20 + dy, 0.69 + dz), 0.02)
    for x in (0.27, SEAT_X + 0.08):
        ball(SEAT, (x, hy_ - 0.01, 1.60 + dz), 1.0, 16, 10, (0.11, 0.05, 0.085))
        for ddx in (-0.05, 0.05): cyl(METAL, (x + ddx, hy_, 1.46 + dz), (x + ddx, hy_ - 0.005, 1.58 + dz), 0.007, 6)
    # the dashboard: a flat upright face, a deep shelf up to the screen
    hw = DOOR_X - 0.01
    rings = []
    for i in range(17):
        x = -hw + 2 * hw * i / 16
        zt = min(top_z(x, 1.66) - 0.035, 1.31)
        prof = [(1.66, zt), (1.25, 1.31), (1.02, 1.30), (0.955, 1.275), (0.94, 1.24), (0.935, 1.00), (0.96, 0.86), (1.15, 0.80), (1.66, 0.80)]
        rings.append([(x, y, z) for y, z in prof])
    with smooth(50.0):
        loft(DASH, rings, (DASH, DASH))
    dx = -SEAT_X
    cbox(DASH, (dx - 0.19, 0.95, 1.26), (dx + 0.19, 1.12, 1.43), 0.03)                   # the instrument pod on the dash top
    cbox(DASH, (dx - 0.20, 0.925, 1.405), (dx + 0.20, 1.00, 1.435), 0.012)                # its hood
    cbox(CARBON, (dx - 0.17, 0.944, 1.285), (dx + 0.17, 0.952, 1.405), 0.004)
    gauge(dx - 0.085, 0.943, 1.345, 0.048, 110.0); gauge(dx + 0.085, 0.943, 1.345, 0.048, 210.0)
    for i in range(4):
        cbox('s_light_amber' if i % 2 else 's_gauge', (dx - 0.03 + 0.02 * i - 0.006, 0.942, 1.296), (dx - 0.03 + 0.02 * i + 0.006, 0.946, 1.304), 0.001)
    for x in (-hw + 0.09, hw - 0.09): vent(x, 0.937, 1.17)
    for x in (-0.08, 0.08): vent(x, 0.937, 1.17)
    cbox(CARBON, (-0.13, 0.925, 0.98), (0.13, 0.945, 1.08), 0.006)                         # radio slot (blank)
    for i in range(3): cyl(METAL, (-0.07 + 0.07 * i, 0.94, 0.93), (-0.07 + 0.07 * i, 0.915, 0.93), 0.016, 12)
    cbox(CARBON, (0.25, 0.92, 0.98), (hw - 0.12, 0.945, 1.10), 0.006)                      # glovebox lid
    cbox(METAL, (0.47, 0.915, 1.075), (0.55, 0.925, 1.09), 0.003)
    cbox(CARBON, (-0.30, 1.30, 1.302), (0.30, 1.58, 1.31), 0.003)                          # shelf mat
    # dash-mounted gear lever
    cyl(DASH, (-0.17, 0.94, 1.04), (-0.17, 0.90, 1.04), 0.035, 12)
    cyl(METAL, (-0.17, 0.92, 1.04), (-0.13, 0.78, 1.08), 0.010, 8)
    ball(DASH, (-0.13, 0.77, 1.085), 1.0, 10, 8, (0.026, 0.030, 0.026))
    # steering column and stalks
    t = rad(STEER_TILT)
    hub = Vector(STEER_HUB); A = Vector((0.0, -math.cos(t), math.sin(t)))   # the column's axis, toward the driver
    cyl(CARBON, hub - A * 0.42, hub - A * 0.10, 0.040, 14)
    cbox(CARBON, (dx - 0.07, 0.86, 1.05), (dx + 0.07, 0.96, 1.20), 0.02)                  # the column's shroud at the dash
    with xf(T(*STEER_HUB) @ RX(-t)):
        for sx in (-1, 1):
            obox(CARBON, (sx * 0.03, 0.08, -0.03), (sx * 0.17, 0.075, -0.01), 0.014, 0.014)
    # door cards with pockets and pulls, inside door handles
    for m in (IDN, MIR):
        with xf(m):
            y0, y1 = DOOR_F - 0.06, DOOR_R + 0.04
            card = [[Vector((side_x(lerp(y0, y1, i / 5), z) - 0.092, lerp(y0, y1, i / 5), z)) for z in (0.45, 0.70, 0.95, 1.12, 1.30)] for i in range(6)]
            with smooth(50.0, 'box'): slabmesh(DASH, card, (1, 0, 0), 0.0, 0.05)
            xa = card[2][2].x
            cbox(SEAT, (xa - 0.05, y1 + 0.10, 1.05), (xa + 0.01, y0 - 0.30, 1.10), 0.012)
            cbox(METAL, (xa - 0.012, y1 + 0.08, 1.17), (xa + 0.004, y1 + 0.20, 1.195), 0.004)
            cbox(CARBON, (xa - 0.05, y1 + 0.08, 0.52), (xa + 0.004, y0 - 0.12, 0.78), 0.006)   # map pocket
            cbox(CARBON, (0.62, 1.18, FLOOR - 0.01), (0.95, 1.66, 0.84), 0.03)                 # wheel tub in the footwell
            cbox(CARBON, (0.90, BH + 0.02, FLOOR), (0.96, DOOR_R - 0.02, 2.10), 0.01)          # B-pillar trim
            cbox(CARBON, (0.70, DOOR_R - 0.12, FLOOR), (0.96, DOOR_R - 0.02, FLOOR + 0.18), 0.01)  # seat-belt reel cover (behind the door box)
    # pedals, floor mats
    for x0, x1, z0 in ((-0.66, -0.56, 0.66), (-0.48, -0.40, 0.62), (-0.33, -0.26, 0.60)):
        with xf(T((x0 + x1) / 2, 0.80, z0 + 0.06) @ RX(rad(-25.0))):
            cbox(METAL, (-(x1 - x0) / 2, -0.008, -0.055), ((x1 - x0) / 2, 0.004, 0.055), 0.003)
        cyl(METAL, ((x0 + x1) / 2, 0.80, z0 + 0.07), ((x0 + x1) / 2, 0.90, z0 + 0.30), 0.007, 6)
    box(RUBBER, (-0.82, 0.35, FLOOR), (0.82, 0.90, FLOOR + 0.006), '-z')
    # inside mirror (it looks at the bulkhead window) and sun visors
    mz = top_z(0.0, 1.00) - 0.08
    cbox(CARBON, (-0.13, 0.98, mz - 0.08), (0.13, 1.002, mz - 0.005), 0.006)
    box(METAL, (-0.115, 0.9785, mz - 0.073), (0.115, 0.98, mz - 0.012), '+y')
    cyl(CARBON, (0.0, 1.0, mz - 0.03), (0.0, 1.03, mz + 0.05), 0.012, 8)
    for sx in (-1, 1):
        zv = top_z(sx * 0.45, 0.80) - 0.09
        cbox(DASH, (sx * 0.15, 0.62, zv - 0.015), (sx * 0.78, 0.84, zv + 0.015), 0.01)
    # the cargo box: wheel boxes, floor battens, lashing rails
    for sx in (-1, 1):
        cbox(DARK, (sx * 0.60, AXR - 0.46, CARGO_FLOOR - 0.02), (sx * 0.96, AXR + 0.46, 0.84), 0.05)
        cbox(DARK, (sx * 0.90, -2.60, 1.10), (sx * 0.955, -0.62, 1.14), 0.008)
    for i in range(7):
        x = -0.75 + 0.25 * i
        box(CARBON, (x - 0.03, -2.62, CARGO_FLOOR), (x + 0.03, BH - 0.08, CARGO_FLOOR + 0.012), '-z')
    hull = bounds(G)

    # ---------------------------------------------------------------- door mirrors: big, two-piece, on two arms
    for m in (IDN, MIR):
        with xf(m):
            pa = S(1.12, 1.36); pb = S(1.12, 1.62)
            c = Vector((pa.x + 0.25, 1.07, 1.52))
            with smooth(60.0):
                pipe(DARK, [pa - Vector((0.01, 0, 0)), pa + Vector((0.12, -0.02, 0.02)), c + Vector((-0.05, 0.0, -0.13))], 0.016, 8)
                pipe(DARK, [pb - Vector((0.01, 0, 0)), pb + Vector((0.12, -0.02, -0.01)), c + Vector((-0.05, 0.0, 0.12))], 0.016, 8)
            with smooth(40.0):
                cbox(DARK, c + Vector((-0.06, -0.025, -0.20)), c + Vector((0.07, 0.035, 0.17)), 0.03)
            cbox(METAL, c + Vector((-0.050, -0.032, -0.02)), c + Vector((0.060, -0.024, 0.16)), 0.006)     # the main glass
            cbox(METAL, c + Vector((-0.050, -0.032, -0.19)), c + Vector((0.060, -0.024, -0.05)), 0.010)    # the wide-angle glass
            cbox(DARK, c + Vector((-0.055, -0.034, -0.04)), c + Vector((0.065, -0.026, -0.03)), 0.002)
            cbox('s_light_amber', c + Vector((0.02, 0.034, 0.10)), c + Vector((0.068, 0.040, 0.15)), 0.003)
    ambulance_kit()
    return hull



# ================================================================== the ambulance's own kit
def text3(g, body, size, depth=0.002):
    """Raised letters (Blender's own font) in the plane z = 0 of the current transform: x along
    the line (centred), y up from the baseline, z out of the face."""
    try:
        cu = bpy.data.curves.new('t', 'FONT')
        cu.body = body; cu.size = size; cu.extrude = depth; cu.align_x = 'CENTER'
        ob = bpy.data.objects.new('t', cu)
        bpy.context.scene.collection.objects.link(ob)
        dg = bpy.context.evaluated_depsgraph_get()
        me = bpy.data.meshes.new_from_object(ob.evaluated_get(dg))
        me.calc_loop_triangles()
        for t in me.loop_triangles:
            tri(g, [me.vertices[i].co.copy() + Vector((0, 0, depth)) for i in t.vertices])
        bpy.data.objects.remove(ob)
    except Exception as e:
        print('CAR text "%s" skipped (%s)' % (body, e))


def flank_strip(g, y0, y1, z0, z1, off=0.004, n=None):
    """A painted strip laid on the right flank from y0 to y1 (forward), z0 to z1: following the
    hull (rays), `off` proud of it."""
    n = n or max(2, int(abs(y1 - y0) / 0.10))
    for i in range(n):
        ya, yb = y0 + (y1 - y0) * i / n, y0 + (y1 - y0) * (i + 1) / n
        a, b = S(ya, z0) + Vector((off, 0, 0)), S(yb, z0) + Vector((off, 0, 0))
        c, d = S(yb, z1) + Vector((off, 0, 0)), S(ya, z1) + Vector((off, 0, 0))
        quad_out(g, a, b, c, d, (0.0, 0.5 * (ya + yb), 0.5 * (z0 + z1)))


def rear_strip(g, pts, off=0.004):
    """A painted shape on the rear face: (x, z) points (four), laid on the face."""
    P = [Rr(x, z) - Vector((0, off, 0)) for x, z in pts]
    quad_out(g, P[0], P[1], P[2], P[3], (0.0, 0.0, 1.2))


def ambulance_kit():
    """What makes the van an ambulance: a band of red and yellow blocks along both flanks, a red
    line over it, the word AMBULANCE on the flanks and the back, red crosses, chevrons on the back
    doors, blue beacons at the roof's back corners and in the grille, scene lights over the flanks,
    an air-conditioning pod on the roof, a grab rail by the back doors."""
    # (the blocks stop short of the wheel arches' tops and run under the cab door's handle)
    y_lo, y_hi = -2.56, 1.52
    for m in (IDN, MIR):
        sgn = 1.0 if m is IDN else -1.0
        with xf(m):
            k = 0; y = y_lo
            while y < y_hi - 1e-3:
                yb = min(y + 0.30, y_hi)
                flank_strip('s_yellow' if k % 2 == 0 else 's_red', y, yb, 0.80, 0.98)
                flank_strip('s_red' if k % 2 == 0 else 's_yellow', y, yb, 0.98, 1.16)
                y = yb; k += 1
            flank_strip('s_red', -2.58, -0.36, 1.84, 1.92)                                   # the line under the roof
            # AMBULANCE on the flank, between the band and the windows' line
            xs = side_x(-1.35, 1.60) + 0.004
            with xf(Matrix(((0, 0, 1, xs), (sgn, 0, 0, -1.35), (0, 1, 0, 1.50), (0, 0, 0, 1)))):
                text3('s_red', 'AMBULANCE', 0.30)
            # a red cross ahead of it on the cargo side
            xs = side_x(-0.30, 1.55) + 0.005
            cy, cz = -0.30, 1.62
            for (dy, dz) in ((0.06, 0.18), (0.18, 0.06)):
                flank_strip('s_red', cy - dy, cy + dy, cz - dz, cz + dz, off=0.006, n=2)
            # scene light over the flank (rear), a blue beacon at the roof's back corner
            p = S(-2.20, 2.08)
            cbox('s_light', (p.x - 0.01, -2.40, 2.02), (p.x + 0.03, -2.00, 2.14), 0.01)
            cyl('s_dash', (0.86, -2.52, 2.30), (0.86, -2.52, 2.36), 0.075, 16)
            cyl('s_blue', (0.86, -2.52, 2.36), (0.86, -2.52, 2.47), 0.065, 16, r1=0.055)
            cyl('s_dash', (0.86, -2.52, 2.47), (0.86, -2.52, 2.49), 0.058, 16)
            # strobes in the grille's corners
            gp = K['grille'][2][1]
            cbox('s_blue', (0.30, gp.y - 0.03, 0.78), (0.42, gp.y + 0.01, 0.84), 0.006)
    # the back: chevrons (red and yellow slants) on the lower doors, AMBULANCE over them, a cross
    for k in range(-5, 6):
        x0 = 0.18 * k
        g = 's_red' if k % 2 == 0 else 's_yellow'
        pts = [(x0 - 0.09, 0.62), (x0 + 0.09, 0.62), (x0 + 0.27, 0.98), (x0 + 0.09, 0.98)]
        if min(p[0] for p in pts) < -0.86 or max(p[0] for p in pts) > 0.86: continue
        rear_strip(g, pts)
    ty_ = tail_y(0.0, 1.30) - 0.004
    with xf(Matrix(((1, 0, 0, 0.0), (0, 0, -1, ty_), (0, 1, 0, 1.08), (0, 0, 0, 1)))):
        text3('s_red', 'AMBULANCE', 0.17)
    for (dx, dz) in ((0.05, 0.15), (0.15, 0.05)):
        rear_strip('s_red', [(-0.62 - dx, 1.35 - dz), (-0.62 + dx, 1.35 - dz), (-0.62 + dx, 1.35 + dz), (-0.62 - dx, 1.35 + dz)], off=0.005)
    # the roof: the air-conditioning pod and its grille, a red cross for the helicopter
    cbox(PAINT, (-0.45, -1.90, 2.29), (0.45, -0.90, 2.46), 0.05)
    for i in range(8):
        y = -1.80 + 0.11 * i
        box(DARK, (-0.38, y, 2.46), (0.38, y + 0.05, 2.465), '-z')
    for (dx, dy) in ((0.12, 0.42), (0.42, 0.12)):
        box('s_red', (-dx, 0.05 - dy, 2.301), (dx, 0.05 + dy, 2.306), '-z')
    # the grab rail by the back doors (right), the step's edge in yellow
    p0, p1 = Rr(0.93, 0.90), Rr(0.93, 1.80)
    with smooth(60.0):
        pipe(METAL, [p0 - Vector((0, 0.05, 0)), p0 - Vector((0, 0.10, 0)), p1 - Vector((0, 0.10, 0)), p1 - Vector((0, 0.05, 0))], 0.016, 8)
    by_ = K['ty'] - 0.06
    box('s_yellow', (-0.50, by_ - 0.001, 0.545), (0.50, by_ + 0.004, 0.556), '-z')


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
print('CAR headroom over the driver: headliner %.3f, cushion top %.3f, hip %.3f' % (top_z(-SEAT_X, HIP[1]) - 0.05, SEAT_TOP, HIP[2]))
print('CAR size L %.3f W %.3f H %.3f, clearance %.3f, full bounds %s %s' % (L_, W_, H_, blo.z, tuple(round(a, 3) for a in flo), tuple(round(a, 3) for a in fhi)))
assert abs(L_ - 5.30) < 0.08, 'length %.3f' % L_
assert abs(W_ - 2.00) < 0.05, 'width %.3f' % W_
assert abs(H_ - 2.30) < 0.02, 'height %.3f' % H_
assert 0.22 <= blo.z <= 0.30, 'ground clearance %.3f' % blo.z
NEED = {'body': ['s_paint', 's_paint_dark', 's_carbon', 's_glass', 's_seat', 's_dash', 's_metal', 's_rubber', 's_light', 's_light_red',
                 's_light_amber', 's_gauge', 's_light_lens', 's_light_drl', 's_light_brake', 's_light_rev'],
        'wheel': ['s_tyre', 's_rim', 's_brake', 's_caliper', 's_metal'], 'steering': ['s_dash', 's_carbon', 's_metal']}
for nm, grp in (('body', BODY), ('wheel', WHEEL), ('steering', STEER)):
    for g in NEED[nm]: assert len(grp.get(g, [])) >= 3, '%s: group %s is empty' % (nm, g)
    for g, v in grp.items(): assert len(v) >= 3 and g in GROUPS
    write_mesh(nm, grp)
assert ntri(BODY) <= 80000, 'body triangles %d' % ntri(BODY)
assert ntri(WHEEL) <= 8000, 'wheel triangles %d' % ntri(WHEEL)
assert ntri(STEER) <= 3000, 'steering triangles %d' % ntri(STEER)

t_ = rad(STEER_TILT)
HEAD = K['head'][4][len(K['head'][0]) // 2]
TAIL = K['tail'][1][6]


def cbx(lo, hi):
    return {'center': E(((lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2, (lo[2] + hi[2]) / 2)),
            'half_extents': [round((hi[0] - lo[0]) / 2, 4), round((hi[2] - lo[2]) / 2, 4), round((hi[1] - lo[1]) / 2, 4)]}

HW_ = W_ / 2
INFO = {
    'comment': 'engine frame: +y up, front = -z, +x = right; metres. body.mesh origin = on the ground under the middle of the wheelbase',
    'wheel_radius': WR, 'wheel_width': WW, 'wheelbase': WB, 'track': TRACK,
    'wheel_mesh_axle_axis': [1, 0, 0],
    'wheel_mesh_outer_side': '+x (draw as is on the right, rotated 180 deg about y on the left)',
    'wheels': {'front_left': E((-WX, AXF, WR)), 'front_right': E((WX, AXF, WR)), 'rear_left': E((-WX, AXR, WR)), 'rear_right': E((WX, AXR, WR))},
    'seat_driver': E(EYE_L), 'seat_passenger': E(EYE_R),
    'hip_driver': E(HIP),
    'pedal_gas': E((-0.295, 0.80, 0.66)),
    'floor_y': FLOOR,
    'foot_rest': [-0.70, round(-(HIP[1] + 0.50), 4)],
    'seat_back_deg': SEAT_BACK,
    'legs': LEGS,
    'steering_hub': E(STEER_HUB),
    'steering_axis': [0.0, round(math.sin(t_), 5), round(math.cos(t_), 5)],
    'steering_tilt_deg': STEER_TILT,
    'steering_mesh_axis': [0, 0, 1],
    'steering_placement': 'spin about mesh +z, then rotate about +x by -steering_tilt_deg, then translate to steering_hub',
    'headlights': [E((-HEAD.x, HEAD.y + 0.02, HEAD.z)), E((HEAD.x, HEAD.y + 0.02, HEAD.z))],
    'tail_lights': [E((-TAIL.x, TAIL.y - 0.02, TAIL.z)), E((TAIL.x, TAIL.y - 0.02, TAIL.z))],
    'exit_left': E((-(HW_ + 1.0), HIP[1] - 0.1, 0.0)), 'exit_right': E((HW_ + 1.0, HIP[1] - 0.1, 0.0)),
    'bounds_min': E((flo.x, fhi.y, flo.z)), 'bounds_max': E((fhi.x, flo.y, fhi.z)),
    'bounds_note': 'bounds are of the whole body.mesh, door mirrors included; without the mirrors it is %.3f wide' % W_,
    'collision_boxes': [
        dict(name='nose', **cbx((-HW_, 1.00, 0.36), (HW_, bhi.y - 0.02, 1.20))),
        dict(name='body', **cbx((-HW_, blo.y + 0.02, 0.36), (HW_, 1.00, Z_ROOF))),
        dict(name='windscreen', **cbx((-0.95, 1.00, 1.20), (0.95, 1.62, 1.62))),
        dict(name='header', **cbx((-0.95, 1.00, 1.62), (0.95, 1.25, 2.05))),
    ],
}
with open(os.path.join(OUT, 'car.json'), 'w') as f:
    json.dump(INFO, f, indent=2)
    f.write('\n')
print('CAR written to', OUT)


# ================================================================== preview renders (AMB_PREVIEW=1)
def preview():
    COLS = {'s_paint': (0.80, 0.80, 0.78), 's_paint_dark': (0.035, 0.035, 0.04), 's_carbon': (0.10, 0.10, 0.11), 's_glass': (0.55, 0.75, 0.85),
            's_rim': (0.30, 0.30, 0.32), 's_tyre': (0.03, 0.03, 0.03), 's_brake': (0.42, 0.41, 0.40), 's_caliper': (0.30, 0.30, 0.30),
            's_seat': (0.30, 0.30, 0.32), 's_dash': (0.06, 0.06, 0.065), 's_metal': (0.75, 0.75, 0.74), 's_rubber': (0.015, 0.015, 0.015),
            's_light': (1.0, 0.98, 0.88), 's_light_red': (0.85, 0.04, 0.03), 's_light_amber': (1.0, 0.55, 0.05),
            's_light_lens': (0.86, 0.87, 0.90), 's_light_drl': (0.95, 0.97, 1.0), 's_light_brake': (0.55, 0.0, 0.0), 's_light_rev': (0.93, 0.93, 0.90), 's_gauge': (0.92, 0.90, 0.84), 's_red': (0.70, 0.03, 0.03), 's_yellow': (0.90, 0.72, 0.03), 's_blue': (0.05, 0.15, 0.90)}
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
    eye = (HIP[0], HIP[1] + 0.10, HIP[2] + 0.70)          # the game's cockpit eye
    # name, camera, look-at, lens, hide ground, near clip, hide glass
    views = [('front34', (4.4, 6.6, 2.6), (0.0, 0.2, 1.05), 40.0, False, 0.03, False),
             ('rear34', (-4.4, -7.0, 2.9), (0.0, -0.3, 1.05), 40.0, False, 0.03, False),
             ('side', (10.0, 0.0, 1.3), (0.0, -0.05, 1.15), 50.0, False, 0.03, False),
             ('top', (0.0, -0.05, 12.5), (0.0, -0.05, 0.5), 50.0, False, 0.03, False),
             ('interior', (-3.6, 0.10, 1.65), (0.0, 0.40, 1.15), 30.0, False, 2.75, True),      # the left side cut away
             ('front', (0.6, 8.0, 1.3), (0.0, 1.0, 1.05), 50.0, False, 0.03, False),
             ('rear', (-0.6, -8.2, 1.5), (0.0, -1.0, 1.05), 50.0, False, 0.03, False),
             ('wheel', (2.2, 2.9, 0.7), (0.85, 1.6, 0.45), 50.0, False, 0.03, False),
             ('driver', eye, (-0.40, 3.0, 1.20), 14.0, False, 0.03, True),
             ('cabin', (0.0, 0.3, 4.2), (0.0, 0.3, 0.9), 22.0, False, 2.03, True),               # the roof cut away
             ('cargo', (0.0, -2.20, 1.75), (0.0, 0.5, 1.30), 18.0, False, 0.03, True),           # from inside the cargo box
             ('close', (2.6, 3.9, 1.75), (0.6, 1.2, 1.15), 35.0, False, 0.03, False),
             ('closerear', (-2.4, -4.6, 1.9), (-0.3, -2.2, 1.2), 35.0, False, 0.03, False),
             ('under', (2.9, 3.2, -2.4), (0.0, 0.0, 0.5), 35.0, True, 0.03, False)]
    only = os.environ.get('AMB_VIEWS')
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


if os.environ.get('AMB_PREVIEW') == '1':
    preview()
