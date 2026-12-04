# Builds the truck - an invented light military 4x4 cargo truck (bonneted, steel cab, canvas tilt
# over a dropside cargo bed) - in Blender and exports it for the game:
#   "C:\Program Files\Blender Foundation\Blender 5.3\blender.exe" -b --python tools/truck/make_truck.py
# (set TRUCK_PREVIEW=1 to also render assets/truck/preview_*.png with back-face culling on;
#  TRUCK_VIEWS=front34,side limits the views)
# Output (assets/truck/):
#   body.mesh      everything except the four road wheels and the steering wheel.
#                  Origin: on the ground under the middle of the wheelbase.
#   wheel.mesh     ONE wheel (tyre, rim, hub, brake drum), centred on the origin, axle along
#                  the engine's X axis. Its OUTER face looks toward +X: draw it as it is for the
#                  right-hand wheels, turned 180 degrees about Y for the left.
#   steering.mesh  the steering wheel alone. Origin: the centre of the rim's plane (its hub).
#                  In the file its rotation axis is the engine's +Z (0, 0, 1) - the side the
#                  driver is on - and it is NOT tilted. To place it: spin it about its own Z,
#                  then rotate about the engine's +X by -STEER_TILT degrees, then translate to
#                  "steering_hub".
#   car.json       the numbers the engine needs (same keys as assets/pickup/car.json).
# File format: "mesh <name> <triangles>", then per vertex: position, normal, uv (uv in metres).
#
# How it is made: a boxy vehicle, so - like tools/jeep/make_jeep.py - it is put together from
# primitives only (chamfered boxes, prisms, lathes, pipes). The FRONT DOORS are cut out of
# body.mesh by the game (every triangle whose centre lies in the door box beside the seat), so
# the cab's sides are built as separate pieces split exactly on that box: the door panels lie
# inside it, the pillars, gap strips, wings, steps and mirrors lie outside it.
# No badges, logos or lettering anywhere.
#
# Blender space: X = the vehicle's right, Y = forward, Z up.
# Game space:    x = X, y = Z, z = -Y   (so the front points to -z, +x is the right side).
import bpy, math, os, json
from mathutils import Vector, Matrix
from mathutils.geometry import tessellate_polygon

bpy.ops.wm.read_factory_settings(use_empty=True)
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, 'assets', 'truck')
# TRUCK_TOW=1 (2026-12-05): the depot's recovery truck instead - assets/towtruck: the same cab and chassis, no load bed,
# canvas or spare wheel; a sub-frame and the ram for a tilting deck, written apart as bed.mesh (build_bed)
TOW = os.environ.get('TRUCK_TOW') == '1'
if TOW: OUT = os.path.join(ROOT, 'assets', 'towtruck')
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


def bolt(p, n, r=0.011, h=0.007, g='j_metal'):
    p = Vector(p); n = Vector(n).normalized()
    cyl(g, p, p + n * h, r, 6, (False, True))


def bolts(p0, p1, count, n, r=0.011, h=0.007, g='j_metal'):
    p0, p1 = Vector(p0), Vector(p1)
    for i in range(count):
        s = (i + 0.5) / count
        bolt(p0.lerp(p1, s), n, r, h, g)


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


# ================================================================== the measures
WR, WW = 0.54, 0.36            # wheel radius, tyre width
WB, TRACK = 3.60, 1.90
AXF, AXR = WB / 2, -WB / 2     # axle lines (Y)
WX = TRACK / 2
SEAT_X = 0.50
HIP = (-SEAT_X, -0.10, 1.35)   # the driver's hip: upright seat, cushion top 0.10 under it
EYE_L = (-SEAT_X, HIP[1], HIP[2] + 0.52)     # "seat_driver": the engine puts the hip 0.52 under it
EYE_R = (SEAT_X, HIP[1], HIP[2] + 0.52)
LEGS = 0.0
SEAT_TOP = HIP[2] - 0.10
# the game's door box (Blender Y): from HIP.y + 1.05 (front edge) back to HIP.y - 0.50
DOOR_F, DOOR_R = HIP[1] + 1.05, HIP[1] - 0.50                 # 0.95, -0.60
DY1, DY0 = DOOR_F - 0.005, DOOR_R + 0.005                    # the door panel itself
GF0, GF1 = DOOR_F - 0.003, DOOR_F + 0.012                    # front gap strip (outside the box)
GR0, GR1 = DOOR_R - 0.012, DOOR_R + 0.003                    # rear gap strip (outside the box)
CHW, CHI = 1.07, 1.00          # cab half width: outer skin, inner skin
CAB_Y0, CAB_Y1 = -0.67, 1.12   # cab back, cab front (firewall)
SILL, FLOOR = 0.95, 1.00
BELT, WTOP = 1.80, 2.30        # door window: sill, top
ROOF0, ROOF = 2.385, 2.45
BON_Y1, BON_Z, BON_HW = 2.60, 1.62, 0.56
WING_Z, WING_X = 1.27, 1.15
FRAME_X0, FRAME_X1, FRAME_Z0, FRAME_Z1 = 0.42, 0.52, 0.78, 0.98
BED_Y0, BED_Y1 = -1.07, -3.28  # load bed: front (outside of the headboard), rear
BED_HW, BED_Z, SIDE_Z = 1.15, 1.32, 1.82
TILT_H, TILT_ZB, TILT_ZT, TILT_R = 1.175, 1.70, 2.95, 0.20
TY0, TY1 = BED_Y0 + 0.01, BED_Y1 - 0.005
STEER_TILT = 20.0              # the column rises toward the driver at this angle from the horizontal
STEER_HUB = (-SEAT_X, 0.52, 1.75)
PAINT, DARK, STEEL, METAL, CHROME, RUBBER, GLASS, DASH, SEAT, CANVAS = (
    's_paint', 's_paint_dark', 's_carbon', 'j_metal', 's_metal', 's_rubber', 's_glass', 's_dash', 's_seat', 'j_seat')
GROUPS = ['s_paint', 's_paint_dark', 's_carbon', 's_glass', 's_rim', 's_tyre', 's_brake', 's_caliper', 's_seat', 's_dash', 's_metal',
          's_rubber', 's_light', 's_light_lens', 's_light_drl', 's_light_red', 's_light_brake', 's_light_amber', 's_light_rev', 's_gauge',
          'j_seat', 'j_metal']
rad = math.radians


# ================================================================== the wheel
def build_wheel():
    """In the frame of wheel.mesh: axle = X, outer face toward +X."""
    with xf(PX):                                        # lathe axis (local z) -> X
        tyre = [(0.300, -0.135), (0.330, -0.150), (0.370, -0.163), (0.420, -0.170), (0.460, -0.166), (0.484, -0.154),
                (0.497, -0.134), (0.502, -0.100), (0.503, -0.050), (0.503, 0.0)]
        tyre = tyre + [(r, -x) for r, x in reversed(tyre[:-1])]
        lathe('s_tyre', tyre, 64, uref=WR)
        # the tread: two staggered rows of deep chevron lugs from the middle over the shoulder
        N = 18; pitch = TAU / N
        ST = [(0.006, 0.540, 0.498, 0.30), (0.105, 0.540, 0.498, 0.0), (0.152, 0.522, 0.488, -0.10), (0.180, 0.478, 0.452, -0.16)]
        for s in (1, -1):
            for k in range(N):
                th0 = pitch * (k + (0.5 if s < 0 else 0.0))
                def P(i, side, top):
                    x, rt, rb, sk = ST[i]
                    th = th0 + (sk + side * 0.25) * pitch; r = rt if top else rb
                    return Vector((r * math.cos(th), r * math.sin(th), s * x)), (th * WR, s * x)
                for i in range(3):
                    c8 = [P(a, sd, tp) for a in (i, i + 1) for sd in (-1, 1) for tp in (0, 1)]
                    ref = sum((c[0] for c in c8), Vector((0, 0, 0))) / 8.0
                    def Q(a, b, c, d):
                        quad_out('s_tyre', a[0], b[0], c[0], d[0], ref, [a[1], b[1], c[1], d[1]])
                    Q(P(i, -1, 1), P(i, 1, 1), P(i + 1, 1, 1), P(i + 1, -1, 1))             # top
                    for sd in (-1, 1): Q(P(i, sd, 0), P(i, sd, 1), P(i + 1, sd, 1), P(i + 1, sd, 0))
                    if i == 0: Q(P(0, -1, 0), P(0, 1, 0), P(0, 1, 1), P(0, -1, 1))
                    if i == 2: Q(P(3, -1, 0), P(3, 1, 0), P(3, 1, 1), P(3, -1, 1))
        kr, kz = 1.36, 1.35
        def S(prof): return [(r * kr, z * kz) for r, z in prof]
        # a plain steel disc wheel: dished face, hub boss, then the back
        lathe('s_rim', S([(0.232, 0.100), (0.229, 0.108), (0.216, 0.108), (0.205, 0.095), (0.200, 0.062), (0.186, 0.046),
                          (0.150, 0.040), (0.112, 0.052), (0.076, 0.056), (0.058, 0.056), (0.058, 0.076), (0.050, 0.089),
                          (0.030, 0.097), (0.0, 0.099)]), 40)
        lathe('s_rim', S([(0.150, 0.020), (0.195, 0.030), (0.195, -0.095), (0.216, -0.108), (0.229, -0.108), (0.232, -0.100)]), 40)
        lathe('s_brake', S([(0.0, -0.088), (0.060, -0.088), (0.150, -0.080), (0.150, 0.020)]), 32)      # brake drum
        for k in range(8):
            a = TAU * (k + 0.25) / 8
            c = Vector((0.124 * math.cos(a), 0.124 * math.sin(a), 0.048 * kz))
            cyl('s_metal', c, c + Vector((0, 0, 0.028)), 0.017, 6, (False, True))
            cyl('s_metal', c, c + Vector((0, 0, 0.036)), 0.008, 6, (False, True))
        for k in range(6):                              # round holes in the disc: dark dimples
            a = TAU * (k + 0.5) / 6
            c = Vector((0.205 * math.cos(a), 0.205 * math.sin(a), 0.0405 * kz + 0.0005))
            cyl('s_brake', c, c + Vector((0, 0, 0.002)), 0.026, 12, (False, True))


# ================================================================== the steering wheel
def build_steering():
    """In the frame of steering.mesh after RX(90): axis = Blender -Y = engine +Z."""
    with xf(RX(math.radians(90.0))):                    # local z (toward the driver) -> Blender -Y
        R = 0.24
        pipe('s_rubber', [(R * math.cos(TAU * i / 40), R * math.sin(TAU * i / 40), 0.0) for i in range(40)], 0.017, 8, closed=True)
        for a in (0.0, 180.0, 270.0):
            c, s = math.cos(math.radians(a)), math.sin(math.radians(a))
            obox('s_metal', (0.04 * c, 0.04 * s, -0.05), (0.228 * c, 0.228 * s, -0.004), 0.030, 0.008, (0, 0, 1))
        lathe('s_dash', [(0.0, -0.09), (0.03, -0.09), (0.055, -0.072), (0.055, -0.040), (0.042, -0.030)], 16)
        lathe('s_metal', [(0.042, -0.030), (0.038, -0.020), (0.0, -0.016)], 16)


# ================================================================== helpers for the body
def lamp(pos, r, g_lens, front=True, depth=0.03, rim=CHROME):
    with xf(T(*pos) @ RX(math.radians(-90.0 if front else 90.0))):
        lathe(rim, [(r * 1.18, 0.0), (r * 1.18, depth * 0.8), (r, depth)], 20)
        lathe(g_lens, [(r, depth), (r * 0.86, depth + r * 0.20), (r * 0.5, depth + r * 0.32), (0.0, depth + r * 0.36)], 20)


def headlamp(pos, r, depth=0.04):
    """A round reflector head lamp looking forward: chrome rim, the hollow reflector bowl (s_light_lens: it
    glows dimly with the beam), the bulb with its cap in the middle (s_light: the low beam itself) and a
    domed clear lens over them."""
    with xf(T(*pos) @ RX(math.radians(-90.0))):
        lathe(CHROME, [(r * 1.18, 0.0), (r * 1.18, depth * 0.8), (r, depth)], 20)
        lathe('s_light_lens', [(r, depth), (r * 0.80, depth * 0.62), (r * 0.52, depth * 0.34), (r * 0.27, depth * 0.2)], 20)
        lathe('s_light', [(r * 0.27, depth * 0.2), (r * 0.27, depth * 0.62), (r * 0.20, depth * 0.86), (r * 0.10, depth * 0.95)], 16)
        lathe(CHROME, [(r * 0.10, depth * 0.95), (r * 0.08, depth * 1.08), (0.0, depth * 1.12)], 12)        # the bulb's cap
        lathe(GLASS, [(r, depth), (r * 0.86, depth + r * 0.20), (r * 0.5, depth + r * 0.32), (0.0, depth + r * 0.36)], 20)


def tail_cluster(x0, x1, y, z0, z1):
    """A lorry's rear lamp cluster on a face at y, looking back: a dark housing with four chambers in a
    row - from the outside in: indicator, brake, tail, reverse - the housing showing between them."""
    cbox(DARK, (x0, y - 0.014, z0), (x1, y + 0.004, z1), 0.004)
    w = x1 - x0 - 0.012
    cells = (('s_light_rev', 0.17), ('s_light_red', 0.29), ('s_light_brake', 0.29), ('s_light_amber', 0.25))
    x = x0 + 0.006
    for g, f in cells:
        cbox(g, (x + 0.003, y - 0.021, z0 + 0.008), (x + w * f - 0.003, y - 0.006, z1 - 0.008), 0.004)
        x += w * f


def gauge(x, y, z, r, needle_deg):
    with xf(T(x, y, z) @ RX(math.radians(90.0))):       # local z -> toward the driver (-Y)
        lathe(CHROME, [(r + 0.009, 0.0), (r + 0.009, 0.010), (r, 0.012)], 20)
        lathe('s_gauge', [(r, 0.006), (0.0, 0.006)], 20)
        for i in range(9):
            a = math.radians(225.0 - 270.0 * i / 8)
            c, s = math.cos(a), math.sin(a)
            obox(DASH, (r * 0.74 * c, r * 0.74 * s, 0.0065), (r * 0.93 * c, r * 0.93 * s, 0.0065), r * 0.07, 0.001)
        a = math.radians(needle_deg)
        obox(DASH, (0, 0, 0.0075), (r * 0.80 * math.cos(a), r * 0.80 * math.sin(a), 0.0075), r * 0.07, 0.0015)
        cyl(DASH, (0, 0, 0.006), (0, 0, 0.010), r * 0.13, 8, (False, True))


def toggle(x, y, z):
    """A toggle switch on a panel facing -Y."""
    cyl(CHROME, (x, y, z), (x, y - 0.008, z), 0.011, 8)
    obox(CHROME, (x, y - 0.006, z), (x, y - 0.034, z + 0.012), 0.005, 0.005)


def leaf_spring(xs, yc, L=0.62):
    zc = WR + 0.075
    for k in range(4):
        Lk = L * (1.0 - 0.2 * k); z0 = zc - 0.014 * k
        top = [(yc - Lk + 2 * Lk * i / 10, z0 + 0.13 * ((-Lk + 2 * Lk * i / 10) / L) ** 2) for i in range(11)]
        poly = top + [(y, z - 0.013) for y, z in reversed(top)]
        with xf(PX): prism(STEEL, poly, xs - 0.04, xs + 0.04)
    for e in (-1, 1):
        y = yc + e * L
        cyl(STEEL, (xs - 0.045, y, zc + 0.13), (xs + 0.045, y, zc + 0.13), 0.024, 8)
        box(STEEL, (xs - 0.045, y - 0.03, zc + 0.12), (xs + 0.045, y + 0.03, FRAME_Z0 + 0.01))      # hanger
    box(STEEL, (xs - 0.055, yc - 0.065, zc - 0.07), (xs + 0.055, yc + 0.065, zc - 0.055))           # the U-bolt plate
    for dx in (-0.048, 0.048):
        for dy in (-0.05, 0.05):
            cyl(METAL, (xs + dx, yc + dy, zc - 0.08), (xs + dx, yc + dy, zc + 0.04), 0.008, 6)


def axle(yc, diff_x):
    cyl(STEEL, (-0.76, yc, WR), (0.76, yc, WR), 0.06, 12)
    ball(STEEL, (diff_x, yc, WR), 0.14, 16, 8, (1.0, 1.2, 1.0))
    for sx in (-1, 1):
        cyl(STEEL, (sx * 0.62, yc, WR), (sx * 0.77, yc, WR), 0.10, 14)        # hub carrier
        cyl(STEEL, (diff_x + sx * 0.12, yc, WR), (diff_x + sx * 0.26, yc, WR), 0.085, 12, False, 0.06)
    for i in range(10):
        a = TAU * i / 10
        bolt((diff_x + 0.10 * math.cos(a), yc - math.copysign(0.165, yc), WR + 0.10 * math.sin(a)), (0, -math.copysign(1.0, yc), 0), 0.009, 0.012)


def tilt_prof(H, zb, zt, rr, n=7):
    p = [(H, zb), (H, zt - rr)]
    for i in range(1, n):
        a = 0.5 * math.pi * i / n
        p.append((H - rr + rr * math.cos(a), zt - rr + rr * math.sin(a)))
    p += [(H - rr, zt), (-(H - rr), zt)]
    for i in range(1, n):
        a = 0.5 * math.pi + 0.5 * math.pi * i / n
        p.append((-(H - rr) + rr * math.cos(a), zt - rr + rr * math.sin(a)))
    p += [(-H, zt - rr), (-H, zb)]
    return p


def shell(g, prof, y0, y1, inward=False):
    """The open (x, z) profile swept along Y from y0 to y1, facing out (or in) with smooth normals."""
    n = len(prof); sn = []
    for i in range(n - 1):
        dx, dz = prof[i + 1][0] - prof[i][0], prof[i + 1][1] - prof[i][1]
        l = math.hypot(dx, dz); sn.append(Vector((dz / l, 0.0, -dx / l)))
    vn = []
    for i in range(n):
        a = sn[max(i - 1, 0)]; b = sn[min(i, n - 2)]
        v = (a + b) if a.dot(b) > 0.6 else (b if i < n - 1 else a)
        vn.append(v.normalized() * (-1.0 if inward else 1.0))
    for i in range(n - 1):
        (ax, az), (bx, bz) = prof[i], prof[i + 1]
        if a_dot_sharp(sn, i):
            na, nb = vn[i], vn[i + 1]
        else:
            na = nb = sn[i] * (-1.0 if inward else 1.0)
        quad(g, (ax, y0, az), (bx, y0, bz), (bx, y1, bz), (ax, y1, az), [na, nb, nb, na])


def a_dot_sharp(sn, i):
    """True when segment i joins its neighbours smoothly (an arc), False at a hard corner."""
    ok = True
    if i > 0 and sn[i - 1].dot(sn[i]) < 0.6: ok = False
    if i < len(sn) - 1 and sn[i + 1].dot(sn[i]) < 0.6: ok = False
    return ok


def cap(g, prof, y, ny):
    pts = [Vector((x, z, 0.0)) for x, z in prof]
    for a, b, c in tessellate_polygon([pts]):
        tri(g, ((prof[a][0], y, prof[a][1]), (prof[b][0], y, prof[b][1]), (prof[c][0], y, prof[c][1])), [(0, ny, 0)] * 3)


def offset_prof(prof, d):
    """Push the profile out (d > 0) or in along its normals."""
    n = len(prof); out = []
    for i in range(n):
        a = Vector(prof[max(i - 1, 0)]); b = Vector(prof[min(i + 1, n - 1)])
        t = (b - a).normalized(); nn = Vector((t.y, -t.x))
        out.append((prof[i][0] + nn.x * d, prof[i][1] + nn.y * d))
    return out


def jerrycan(x0, y0, z0, w=0.165, d=0.345, h=0.47, along_x=False):
    """A jerrycan standing at (x0, y0, z0) (its min corner); the wide side is `d` long."""
    X, Y = (d, w) if along_x else (w, d)
    cbox(PAINT, (x0, y0, z0), (x0 + X, y0 + Y, z0 + h), 0.022)
    cx, cy = x0 + X / 2, y0 + Y / 2
    for k in (-1, 0, 1):                                 # three handles along the long side
        if along_x:
            pipe(PAINT, fillet([(cx - 0.10, cy + k * 0.04, z0 + h - 0.01), (cx - 0.10, cy + k * 0.04, z0 + h + 0.035),
                                (cx + 0.04, cy + k * 0.04, z0 + h + 0.035), (cx + 0.04, cy + k * 0.04, z0 + h - 0.01)], 0.015, 3), 0.008, 6)
        else:
            pipe(PAINT, fillet([(cx + k * 0.04, cy - 0.10, z0 + h - 0.01), (cx + k * 0.04, cy - 0.10, z0 + h + 0.035),
                                (cx + k * 0.04, cy + 0.04, z0 + h + 0.035), (cx + k * 0.04, cy + 0.04, z0 + h - 0.01)], 0.015, 3), 0.008, 6)
    sp = (cx + 0.12, cy, z0 + h) if along_x else (cx, cy + 0.12, z0 + h)
    cyl(PAINT, (sp[0], sp[1], sp[2] - 0.01), (sp[0], sp[1], sp[2] + 0.04), 0.026, 10)
    cyl(CHROME, (sp[0], sp[1], sp[2] + 0.04), (sp[0], sp[1], sp[2] + 0.052), 0.029, 10)
    # the pressed X on the broad faces
    if along_x:
        for yy, sg in ((y0, -1), (y0 + Y, 1)):
            for a, b in (((x0 + 0.04, z0 + 0.06), (x0 + X - 0.04, z0 + h - 0.08)), ((x0 + X - 0.04, z0 + 0.06), (x0 + 0.04, z0 + h - 0.08))):
                obox(PAINT, (a[0], yy + sg * 0.002, a[1]), (b[0], yy + sg * 0.002, b[1]), 0.02, 0.006, (0, 1, 0))
    else:
        for xx, sg in ((x0, -1), (x0 + X, 1)):
            for a, b in (((y0 + 0.04, z0 + 0.06), (y0 + Y - 0.04, z0 + h - 0.08)), ((y0 + Y - 0.04, z0 + 0.06), (y0 + 0.04, z0 + h - 0.08))):
                obox(PAINT, (xx + sg * 0.002, a[0], a[1]), (xx + sg * 0.002, b[0], b[1]), 0.02, 0.006, (1, 0, 0))


# ================================================================== the body
def build_body():

    # ---------------------------------------------------------------- the frame and running gear
    for sx in (-1, 1):
        box(STEEL, (sx * FRAME_X0, BED_Y1 + 0.04, FRAME_Z0), (sx * FRAME_X1, 2.64, FRAME_Z1))
    for y in (2.55, 1.15, 0.30, -0.65, -1.30, -2.40, BED_Y1 + 0.10):
        box(STEEL, (-FRAME_X0, y - 0.04, FRAME_Z0 + 0.03), (FRAME_X0, y + 0.04, FRAME_Z1 - 0.03))
    axle(AXF, 0.16); axle(AXR, 0.0)
    for sx in (-1, 1):
        leaf_spring(sx * 0.47, AXF); leaf_spring(sx * 0.47, AXR)
        cyl(STEEL, (sx * 0.36, AXR + 0.10, WR + 0.03), (sx * 0.38, AXR + 0.30, FRAME_Z0), 0.026, 8)          # dampers
        cyl(STEEL, (sx * 0.37, AXR + 0.20, 0.66), (sx * 0.38, AXR + 0.30, FRAME_Z0), 0.036, 8)
        cyl(STEEL, (sx * 0.36, AXF - 0.10, WR + 0.03), (sx * 0.38, AXF - 0.30, FRAME_Z0), 0.026, 8)
        cyl(STEEL, (sx * 0.37, AXF - 0.20, 0.66), (sx * 0.38, AXF - 0.30, FRAME_Z0), 0.036, 8)
        cyl(STEEL, (sx * 0.70, AXF + 0.20, 0.48), (sx * 0.70, AXF, 0.50), 0.016, 6)                         # steering arms
    cyl(STEEL, (-0.70, AXF + 0.20, 0.48), (0.70, AXF + 0.20, 0.48), 0.018, 8)                               # tie rod
    cbox(STEEL, (-0.30, 1.30, 0.80), (0.30, 2.30, 1.50), 0.04)                                              # engine block
    cbox(STEEL, (-0.20, 1.40, 0.70), (0.20, 2.20, 0.82), 0.03)                                              # sump
    cyl(STEEL, (0, 1.05, 0.88), (0, 1.30, 0.90), 0.20, 14, True, 0.24)                                      # bell housing
    cbox(STEEL, (-0.17, 0.45, 0.78), (0.17, 1.05, 0.98), 0.03)                                              # gearbox
    cbox(STEEL, (-0.12, -0.05, 0.70), (0.30, 0.45, 0.92), 0.03)                                             # transfer case
    cyl(STEEL, (0.0, 0.0, 0.76), (0.0, AXR + 0.28, WR), 0.035, 10)                                          # rear propeller shaft
    cyl(STEEL, (0.0, AXR + 0.28, WR), (0.0, AXR + 0.15, WR), 0.07, 10)
    cyl(STEEL, (0.16, 0.45, 0.76), (0.16, AXF - 0.28, WR), 0.032, 10)                                       # front propeller shaft
    cyl(STEEL, (0.16, AXF - 0.28, WR), (0.16, AXF - 0.15, WR), 0.07, 10)
    # exhaust: down from the manifold, along under the right side to a silencer behind the cab
    pipe(STEEL, fillet([(0.32, 1.80, 1.10), (0.36, 1.60, 0.80), (0.62, 1.20, 0.74), (0.66, 0.40, 0.74), (0.66, -0.66, 0.82)], 0.08, 3), 0.032, 8)
    cyl(STEEL, (0.66, -0.66, 0.82), (0.66, -1.06, 0.82), 0.10, 14)
    for y in (-0.68, -1.04): cyl(STEEL, (0.66, y - 0.012, 0.82), (0.66, y + 0.012, 0.82), 0.106, 14)
    pipe(STEEL, fillet([(0.66, -1.06, 0.82), (0.66, -1.16, 0.82), (0.74, -1.20, 0.70)], 0.04, 3), 0.032, 8)
    # fuel tank on the left, behind the cab
    cyl(STEEL, (-0.80, -0.70, 0.88), (-0.80, -1.20, 0.88), 0.18, 16)
    for y in (-0.80, -1.10):
        cyl(STEEL, (-0.80, y - 0.015, 0.88), (-0.80, y + 0.015, 0.88), 0.186, 16, False)
        box(STEEL, (-FRAME_X1, y - 0.015, 0.94), (-0.62, y + 0.015, 0.97))
    cyl(CHROME, (-0.95, -0.95, 0.99), (-0.95, -0.95, 1.06), 0.04, 12)                                      # filler cap
    cyl(METAL, (-0.95, -0.95, 1.06), (-0.95, -0.95, 1.075), 0.045, 12)

    # ---------------------------------------------------------------- the bonnet
    sect = [(-BON_HW, 1.05), (BON_HW, 1.05), (BON_HW, BON_Z - 0.035), (BON_HW - 0.035, BON_Z), (-BON_HW + 0.035, BON_Z), (-BON_HW, BON_Z - 0.035)]
    with xf(PY): prism(PAINT, sect, CAB_Y1, BON_Y1, 0.012, (False, True), (False, True))
    box(PAINT, (-0.006, CAB_Y1 + 0.02, BON_Z), (0.006, BON_Y1 - 0.03, BON_Z + 0.008), '-z')               # the centre hinge
    for sx in (-1, 1):
        # louvres on the bonnet's sides, catches, the side hinge line
        for i in range(8):
            y = 1.40 + 0.10 * i
            obox(DARK, (sx * (BON_HW + 0.001), y, 1.36), (sx * (BON_HW + 0.001), y, 1.52), 0.06, 0.004, (sx, 0, 0))
            obox(PAINT, (sx * (BON_HW + 0.006), y + 0.03, 1.36), (sx * (BON_HW + 0.006), y + 0.03, 1.52), 0.012, 0.010, (sx, 0, 0))
        for y in (1.45, 2.35):
            box(CHROME, (sx * (BON_HW - 0.001), y - 0.015, 1.48), (sx * (BON_HW + 0.014), y + 0.015, 1.58))
            cyl(CHROME, (sx * (BON_HW + 0.014), y - 0.035, 1.575), (sx * (BON_HW + 0.014), y + 0.035, 1.575), 0.009, 6)
        cyl(PAINT, (sx * (BON_HW + 0.002), CAB_Y1 + 0.02, BON_Z - 0.04), (sx * (BON_HW + 0.002), BON_Y1 - 0.03, BON_Z - 0.04), 0.008, 6)
        bolts((sx * (BON_HW - 0.05), CAB_Y1 + 0.06, BON_Z), (sx * (BON_HW - 0.05), BON_Y1 - 0.06, BON_Z), 9, (0, 0, 1), 0.008, 0.005)
    # radiator behind the grille
    box(STEEL, (-0.50, BON_Y1, 1.08), (0.50, BON_Y1 + 0.012, 1.56))
    for i in range(16):
        x = -0.47 + 0.94 * i / 15
        box(DARK, (x - 0.006, BON_Y1 + 0.012, 1.10), (x + 0.006, BON_Y1 + 0.02, 1.54), '-y')

    # ---------------------------------------------------------------- the brush guard (vertical bars)
    GY = BON_Y1 + 0.075
    pipe(DARK, fillet([(-0.54, BON_Y1, 1.62), (-0.54, GY, 1.62), (0.54, GY, 1.62), (0.54, BON_Y1, 1.62)], 0.05, 3), 0.018, 8)
    pipe(DARK, [(-0.56, GY, 1.03), (0.56, GY, 1.03)], 0.018, 8)
    for sx in (-1, 1):
        pipe(DARK, [(sx * 0.54, GY, 1.62), (sx * 0.54, GY, 1.03)], 0.018, 8)
    for i in range(9):
        x = -0.44 + 0.11 * i
        cyl(DARK, (x, GY, 1.03), (x, GY, 1.62), 0.013, 8, False)
    for sx in (-1, 1):
        box(DARK, (sx * 0.52, BON_Y1, 1.01), (sx * 0.56, GY, 1.05))

    # ---------------------------------------------------------------- front wings (square edged)
    for m in (IDN, MIR):
        with xf(m):
            cbox(PAINT, (BON_HW, CAB_Y1 + 0.01, WING_Z - 0.04), (WING_X, BON_Y1, WING_Z), 0.01)              # top
            box(PAINT, (WING_X - 0.03, CAB_Y1 + 0.01, 1.13), (WING_X, BON_Y1, WING_Z - 0.04), '+z')          # outer skirt
            box(lambda n, c: DARK if n.y < -0.5 else PAINT, (BON_HW, BON_Y1 - 0.03, 0.92), (WING_X, BON_Y1, WING_Z - 0.04), '+z')   # front apron
            box(lambda n, c: DARK if n.y > 0.5 else PAINT, (BON_HW, CAB_Y1 + 0.01, 0.94), (WING_X, CAB_Y1 + 0.04, WING_Z - 0.04), '+z')    # rear apron
            box(DARK, (BON_HW - 0.01, CAB_Y1 + 0.04, 1.05), (BON_HW + 0.03, BON_Y1 - 0.03, WING_Z - 0.04))   # inner wheel house
            bolts((BON_HW + 0.03, CAB_Y1 + 0.08, WING_Z), (BON_HW + 0.03, BON_Y1 - 0.05, WING_Z), 9, (0, 0, 1), 0.008, 0.005)
            bolts((WING_X, CAB_Y1 + 0.08, WING_Z - 0.06), (WING_X, BON_Y1 - 0.05, WING_Z - 0.06), 9, (1, 0, 0), 0.008, 0.005)
            # head lamp, guard, indicator, marker
            headlamp((0.86, BON_Y1, 1.08), 0.095, 0.04)
            cyl(DARK, (0.86, BON_Y1, 1.08), (0.86, BON_Y1 + 0.03, 1.08), 0.118, 20, False)
            for dx in (-0.055, 0.0, 0.055):
                pipe(DARK, fillet([(0.86 + dx, BON_Y1, 1.20), (0.86 + dx, BON_Y1 + 0.12, 1.20), (0.86 + dx, BON_Y1 + 0.12, 0.96), (0.86 + dx, BON_Y1, 0.96)], 0.03, 3), 0.007, 6)
            lamp((0.66, BON_Y1, 1.15), 0.034, 's_light_amber', True, 0.02)
            lamp((0.66, BON_Y1, 1.065), 0.028, 's_light_drl', True, 0.016)                                  # white position / day lamp under it
            cyl(DARK, (1.06, 2.46, WING_Z), (1.06, 2.46, WING_Z + 0.07), 0.012, 6, False)                    # width marker rod
            ball('s_light_amber', (1.06, 2.46, WING_Z + 0.08), 0.022, 10, 6)

    # ---------------------------------------------------------------- front bumper, tow hooks, plate
    cbox(PAINT, (-1.12, 2.64, 0.80), (1.12, 2.82, 1.00), 0.015)
    for sx in (-1, 1):
        box(STEEL, (sx * FRAME_X0, 2.55, 0.82), (sx * FRAME_X1, 2.64, 0.96))
        x = sx * 0.78
        box(STEEL, (x - 0.05, 2.82, 0.84), (x + 0.05, 2.85, 0.96))
        pipe(STEEL, fillet([(x, 2.84, 0.90), (x, 2.90, 0.90), (x, 2.90, 0.96), (x, 2.86, 1.00)], 0.025, 3), 0.018, 8)
        bolts((x - 0.03, 2.85, 0.86), (x + 0.03, 2.85, 0.86), 2, (0, 1, 0), 0.011, 0.008)
        bolts((sx * 1.04, 2.82, 0.86), (sx * 1.04, 2.82, 0.94), 2, (0, 1, 0), 0.010, 0.006)
    box(DARK, (0.22, 2.82, 0.84), (0.58, 2.826, 0.96), '-y')                                                  # blank plate
    for a, b in (((0.22, 0.84), (0.58, 0.848)), ((0.22, 0.952), (0.58, 0.96)), ((0.22, 0.84), (0.228, 0.96)), ((0.572, 0.84), (0.58, 0.96))):
        box(CHROME, (a[0], 2.826, a[1]), (b[0], 2.829, b[1]), '-y')

    # ---------------------------------------------------------------- the cab
    def side_pieces(m):
        with xf(m):
            # the door (inside the game's door box)
            box(PAINT, (CHI, DY0, SILL), (CHW, DY1, BELT))                                                    # lower panel
            box(PAINT, (CHI, DY0, WTOP), (CHW, DY1, ROOF0))                                                   # top rail
            box(PAINT, (CHI, DY1 - 0.10, BELT), (CHW, DY1, WTOP))                                             # front post
            box(PAINT, (CHI, DY0, BELT), (CHW, DY0 + 0.10, WTOP))                                             # rear post
            quad2(GLASS, (1.035, DY0 + 0.10, BELT), (1.035, DY1 - 0.10, BELT), (1.035, DY1 - 0.10, WTOP), (1.035, DY0 + 0.10, WTOP))
            cbox(PAINT, (CHW, DY0 + 0.06, 1.12), (CHW + 0.006, DY1 - 0.06, 1.70), 0.004)                      # the pressed panel
            box(RUBBER, (CHW - 0.004, DY0 + 0.095, BELT - 0.012), (CHW + 0.004, DY1 - 0.095, BELT))           # window seal
            box(CHROME, (CHW, DY0 + 0.14, 1.72), (CHW + 0.022, DY0 + 0.30, 1.745))                            # handle
            box(CHROME, (CHW, DY0 + 0.15, 1.705), (CHW + 0.012, DY0 + 0.17, 1.735))
            cyl(CHROME, (CHW, DY0 + 0.34, 1.73), (CHW + 0.01, DY0 + 0.34, 1.73), 0.012, 8)                    # lock
            for z in (1.20, 2.10):                                                                            # hinges
                cyl(CHROME, (CHW + 0.012, DY1 - 0.02, z - 0.06), (CHW + 0.012, DY1 - 0.02, z + 0.06), 0.012, 8)
                box(CHROME, (CHW, DY1 - 0.10, z - 0.04), (CHW + 0.008, DY1 - 0.02, z + 0.04))
            # the door card inside
            box(DARK, (CHI - 0.012, DY0 + 0.04, 1.06), (CHI, DY1 - 0.04, 1.72), '+x')
            box(PAINT, (CHI - 0.06, DY0 + 0.10, 1.62), (CHI - 0.012, DY0 + 0.50, 1.66))                       # armrest bar
            cyl(CHROME, (CHI - 0.012, DY0 + 0.70, 1.62), (CHI - 0.05, DY0 + 0.70, 1.62), 0.02, 10)            # window winder
            obox(CHROME, (CHI - 0.05, DY0 + 0.70, 1.62), (CHI - 0.05, DY0 + 0.80, 1.56), 0.012, 0.010)
            cyl(RUBBER, (CHI - 0.05, DY0 + 0.80, 1.56), (CHI - 0.09, DY0 + 0.80, 1.56), 0.012, 8)
            box(CHROME, (CHI - 0.03, DY0 + 0.12, 1.70), (CHI - 0.012, DY0 + 0.22, 1.72))                      # inner lever
            # outside the door box: the gaps, the windscreen pillar, the rear pillar
            box(DARK, (CHI + 0.02, GF0, SILL), (CHW - 0.004, GF1, ROOF0), '-x-y+y-z+z')
            box(DARK, (CHI + 0.02, GR0, SILL), (CHW - 0.004, GR1, ROOF0), '-x-y+y-z+z')
            box(PAINT, (CHI, GF1, SILL), (CHW, CAB_Y1, ROOF0))
            box(PAINT, (CHI, CAB_Y0, SILL), (CHW, GR0, ROOF0))
            pipe(CHROME, fillet([(CHW, CAB_Y1 - 0.05, 1.35), (CHW + 0.05, CAB_Y1 - 0.05, 1.35), (CHW + 0.05, CAB_Y1 - 0.05, 1.95), (CHW, CAB_Y1 - 0.05, 1.95)], 0.03, 3), 0.012, 8)
            bolts((CHW, CAB_Y0 + 0.025, 1.0), (CHW, CAB_Y0 + 0.025, 2.33), 9, (1, 0, 0), 0.008, 0.005)
            # the recessed step under the door: inboard of the door box, hung from the frame
            cbox(DARK, (0.55, DY0 + 0.05, 0.56), (0.79, DY1 - 0.30, 0.60), 0.008)
            for i in range(4):
                box(CHROME, (0.57 + 0.055 * i, DY0 + 0.08, 0.60), (0.60 + 0.055 * i, DY1 - 0.33, 0.605), '-z')
            for y in (DY0 + 0.10, DY1 - 0.35):
                box(STEEL, (FRAME_X1, y - 0.02, 0.58), (0.56, y + 0.02, FRAME_Z1))
                box(STEEL, (0.55, y - 0.02, 0.58), (0.58, y + 0.02, 0.60))
    side_pieces(IDN); side_pieces(MIR)
    # floor, firewall, back wall with its window, cowl, roof
    box(DARK, (-CHI, CAB_Y0 + 0.03, SILL), (CHI, CAB_Y1 - 0.03, FLOOR), '-x+x')
    for i in range(10):
        x = -0.90 + 0.20 * i
        box(RUBBER, (x - 0.05, -0.55, FLOOR), (x + 0.05, 0.90, FLOOR + 0.006), '-z')
    box(PAINT, (-CHW, CAB_Y1 - 0.03, SILL), (CHW, CAB_Y1, BELT - 0.02))                                       # firewall / cab front
    box(PAINT, (-CHW, 1.00, BELT - 0.06), (CHW, 1.22, BELT - 0.02))                                           # cowl top
    cbox(PAINT, (-0.45, 1.13, BELT - 0.025), (0.45, 1.21, BELT - 0.005), 0.006)                               # the vent flap
    BW0, BW1 = 1.86, 2.20
    box(PAINT, (-CHW, CAB_Y0, SILL), (CHW, CAB_Y0 + 0.03, BW0))
    box(PAINT, (-CHW, CAB_Y0, BW1), (CHW, CAB_Y0 + 0.03, ROOF0))
    for sx in (-1, 1):
        box(PAINT, (sx * 0.55, CAB_Y0, BW0), (sx * CHI, CAB_Y0 + 0.03, BW1))
    quad2(GLASS, (-0.55, CAB_Y0 + 0.015, BW0), (0.55, CAB_Y0 + 0.015, BW0), (0.55, CAB_Y0 + 0.015, BW1), (-0.55, CAB_Y0 + 0.015, BW1))
    box(RUBBER, (-0.56, CAB_Y0 - 0.006, BW0 - 0.01), (0.56, CAB_Y0, BW0), '+y')
    box(RUBBER, (-0.56, CAB_Y0 - 0.006, BW1), (0.56, CAB_Y0, BW1 + 0.01), '+y')
    box(PAINT, (-CHW - 0.008, CAB_Y0 - 0.02, ROOF0), (CHW + 0.008, CAB_Y1 + 0.03, ROOF))                     # roof
    cbox(PAINT, (-CHW + 0.03, CAB_Y0 + 0.01, ROOF - 0.01), (CHW - 0.03, CAB_Y1 + 0.0, ROOF + 0.02), 0.02)
    for i in range(5):                                                                                       # pressed ribs
        y = CAB_Y0 + 0.25 + 0.30 * i
        cbox(PAINT, (-0.90, y - 0.03, ROOF + 0.02), (0.90, y + 0.03, ROOF + 0.03), 0.004)
    with xf(T(0.50, -0.25, ROOF + 0.03)):                                                                     # roof hatch over the passenger
        lathe(PAINT, [(0.30, 0.0), (0.30, 0.04), (0.28, 0.06), (0.0, 0.06)], 24)
        for a in (0.0, 120.0, 240.0):
            c, s = math.cos(rad(a)), math.sin(rad(a))
            box(CHROME, (0.27 * c - 0.02, 0.27 * s - 0.02, 0.0), (0.27 * c + 0.02, 0.27 * s + 0.02, 0.045))
    box(PAINT, (0.20, -0.55, ROOF0 - 0.04), (0.80, 0.05, ROOF0), '+z')                                         # the hatch's ring inside
    # rain gutters along the roof edge (above the door box: z > 2.4)
    for sx in (-1, 1):
        box(PAINT, (sx * CHW, CAB_Y0 - 0.02, ROOF - 0.03), (sx * (CHW + 0.02), CAB_Y1 + 0.03, ROOF - 0.005))

    # ---------------------------------------------------------------- the windscreen: two flat panes
    WY = CAB_Y1 - 0.01
    box(PAINT, (-CHW, WY - 0.02, BELT - 0.02), (CHW, WY + 0.02, BELT + 0.04))
    box(PAINT, (-CHW, WY - 0.02, WTOP + 0.03), (CHW, WY + 0.02, ROOF0))
    box(PAINT, (-0.03, WY - 0.02, BELT + 0.04), (0.03, WY + 0.02, WTOP + 0.03))
    for sx in (-1, 1):
        box(PAINT, (sx * 0.99, WY - 0.02, BELT + 0.04), (sx * CHW, WY + 0.02, WTOP + 0.03))
        quad2(GLASS, (sx * 0.03, WY, BELT + 0.04), (sx * 0.99, WY, BELT + 0.04), (sx * 0.99, WY, WTOP + 0.03), (sx * 0.03, WY, WTOP + 0.03))
        for z in (BELT + 0.04, WTOP + 0.03):
            box(RUBBER, (sx * 0.03, WY + 0.02, z - 0.006), (sx * 0.99, WY + 0.026, z + 0.006), '-y')
        # a wiper hanging from the top rail
        wx = sx * 0.50
        box(STEEL, (wx - 0.03, WY + 0.02, WTOP + 0.035), (wx + 0.03, WY + 0.05, WTOP + 0.075))
        cyl(CHROME, (wx, WY + 0.02, WTOP + 0.05), (wx, WY + 0.06, WTOP + 0.05), 0.009, 6)
        obox(CHROME, (wx, WY + 0.055, WTOP + 0.05), (wx - 0.10, WY + 0.03, 2.02), 0.010, 0.004, (0, 1, 0))
        obox(RUBBER, (wx - 0.04, WY + 0.022, 2.24), (wx - 0.14, WY + 0.022, 1.88), 0.012, 0.016, (0, 1, 0))
        # marker / blackout lamps on the cab's front corners above the wings
        box(STEEL, (sx * 0.86, CAB_Y1, 1.62), (sx * 0.96, CAB_Y1 + 0.07, 1.70))
        lamp((sx * 0.91, CAB_Y1 + 0.07, 1.66), 0.025, 's_light_amber', True, 0.01)

    # ---------------------------------------------------------------- inside the cab: dash, wheel, seats, controls
    box(PAINT, (-CHI, 0.97, 1.28), (CHI, CAB_Y1 - 0.03, BELT - 0.06))                                          # the flat steel dash
    box(PAINT, (-CHI, 0.956, BELT - 0.09), (CHI, 1.00, BELT - 0.06))                                           # its top lip
    box(DASH, (-0.80, 0.962, 1.40), (-0.20, 0.97, 1.70))                                                       # instrument panel
    gauge(-0.62, 0.962, 1.58, 0.055, 150.0); gauge(-0.38, 0.962, 1.58, 0.055, 200.0)
    gauge(-0.70, 0.962, 1.46, 0.032, 60.0); gauge(-0.50, 0.962, 1.46, 0.032, 120.0); gauge(-0.30, 0.962, 1.46, 0.032, 80.0)
    for i in range(6):
        toggle(-0.12 + 0.05 * i, 0.97, 1.56)
        cyl('s_gauge', (-0.12 + 0.05 * i, 0.97, 1.61), (-0.12 + 0.05 * i, 0.966, 1.61), 0.008, 8, (False, True))  # little lamps
    for i in range(3):
        cyl(RUBBER, (-0.10 + 0.08 * i, 0.97, 1.44), (-0.10 + 0.08 * i, 0.945, 1.44), 0.016, 10)               # pull knobs
    for x0, x1, z0, z1 in ((0.30, 0.52, 1.52, 1.62), (0.58, 0.82, 1.52, 1.62), (0.30, 0.82, 1.38, 1.48)):     # data plates
        box(METAL, (x0, 0.9685, z0), (x1, 0.97, z1), '+y')
        for bx in (x0 + 0.01, x1 - 0.01):
            for bz in (z0 + 0.01, z1 - 0.01): bolt((bx, 0.9685, bz), (0, -1, 0), 0.004, 0.002, DASH)
    pipe(CHROME, fillet([(0.30, 0.97, 1.70), (0.30, 0.92, 1.70), (0.82, 0.92, 1.70), (0.82, 0.97, 1.70)], 0.03, 3), 0.011, 8, False)   # grab bar
    bolts((-0.95, 0.97, 1.735), (0.95, 0.97, 1.735), 12, (0, -1, 0), 0.006, 0.004)
    # interior mirror
    cyl(STEEL, (0.0, WY - 0.02, WTOP + 0.03), (0.0, WY - 0.06, WTOP - 0.02), 0.008, 6)
    cbox(DARK, (-0.13, WY - 0.09, WTOP - 0.08), (0.13, WY - 0.055, WTOP - 0.01), 0.008)
    box(CHROME, (-0.12, WY - 0.094, WTOP - 0.07), (0.12, WY - 0.09, WTOP - 0.02), '+y')
    # steering column
    t = rad(STEER_TILT)
    hub = Vector(STEER_HUB); A = Vector((0.0, -math.cos(t), math.sin(t)))
    cyl(STEEL, hub - A * 0.62, hub - A * 0.08, 0.024, 10)
    cyl(STEEL, hub - A * 0.62, hub - A * 0.32, 0.04, 10)
    # pedals: clutch, brake, accelerator
    for x in (-0.66, -0.52):
        with xf(T(x, 0.62, 1.20) @ RX(rad(-30.0))):
            cbox(RUBBER, (-0.04, -0.012, -0.035), (0.04, 0.0, 0.035), 0.004)
            box(STEEL, (-0.035, 0.0, -0.03), (0.035, 0.005, 0.03))
        pipe(STEEL, [(x, 0.625, 1.20), (x, 0.72, 1.26), (x, 0.85, 1.38)], 0.01, 6)
    obox(RUBBER, (-0.34, 0.52, FLOOR + 0.03), (-0.34, 0.66, 1.18), 0.06, 0.014, (0, -1, 1))
    cyl(STEEL, (-0.34, 0.64, 1.16), (-0.34, 0.80, 1.24), 0.007, 6)
    # the gearbox cover, gear lever, two transfer levers, handbrake
    cbox(PAINT, (-0.22, 0.05, FLOOR), (0.22, 0.96, 1.22), 0.03)
    cyl(RUBBER, (0.0, 0.55, 1.22), (0.0, 0.54, 1.27), 0.06, 12, (False, True), 0.02)
    cyl(STEEL, (0.0, 0.545, 1.25), (-0.03, 0.42, 1.72), 0.011, 8)
    ball(RUBBER, (-0.03, 0.42, 1.74), 0.032, 10, 7)
    for i, x in enumerate((0.10, 0.155)):
        cyl(RUBBER, (x, 0.40, 1.22), (x, 0.40, 1.25), 0.03, 10, (False, True), 0.015)
        cyl(STEEL, (x, 0.40, 1.24), (x + 0.01, 0.32 - 0.02 * i, 1.52 - 0.04 * i), 0.009, 6)
        ball(RUBBER, (x + 0.01, 0.32 - 0.02 * i, 1.54 - 0.04 * i), 0.022, 8, 6)
    box(STEEL, (0.24, 0.10, FLOOR), (0.27, 0.22, 1.10))
    obox(STEEL, (0.255, 0.16, 1.08), (0.255, -0.05, 1.40), 0.014, 0.024)
    cyl(RUBBER, (0.255, -0.04, 1.385), (0.255, -0.10, 1.475), 0.018, 8)
    # two hard seats: a steel pan on a box pedestal, a thin cushion, an upright back
    for xc in (-SEAT_X, SEAT_X):
        box(PAINT, (xc - 0.22, -0.45, FLOOR), (xc + 0.22, 0.05, SEAT_TOP - 0.08))
        box(STEEL, (xc - 0.25, -0.46, SEAT_TOP - 0.08), (xc + 0.25, 0.14, SEAT_TOP - 0.06))
        for i in range(3):
            w = 0.48 / 3
            cbox(SEAT, (xc - 0.24 + w * i + 0.003, -0.44, SEAT_TOP - 0.065), (xc - 0.24 + w * (i + 1) - 0.003, 0.13, SEAT_TOP), 0.02)
        with xf(T(xc, -0.46, SEAT_TOP + 0.02) @ RX(rad(8.0))):
            box(STEEL, (-0.24, -0.04, 0.0), (0.24, -0.02, 0.62))
            for i in range(3):
                w = 0.46 / 3
                cbox(SEAT, (-0.23 + w * i + 0.003, -0.02, 0.06), (-0.23 + w * (i + 1) - 0.003, 0.045, 0.60), 0.02)
            for sx in (-1, 1):
                box(STEEL, (sx * 0.245 - 0.012, -0.045, -0.06), (sx * 0.245 + 0.012, 0.0, 0.64))
        box(STEEL, (xc - 0.012 - 0.245, -0.50, SEAT_TOP - 0.08), (xc + 0.012 - 0.245, -0.44, SEAT_TOP + 0.08))
        box(STEEL, (xc - 0.012 + 0.245, -0.50, SEAT_TOP - 0.08), (xc + 0.012 + 0.245, -0.44, SEAT_TOP + 0.08))
    # rifle rack / tool box on the back wall between the seats
    cbox(PAINT, (-0.18, CAB_Y0 + 0.03, FLOOR), (0.18, CAB_Y0 + 0.33, 1.40), 0.012)
    for x in (-0.12, 0.0, 0.12):
        box(CHROME, (x - 0.02, CAB_Y0 + 0.33, 1.34), (x + 0.02, CAB_Y0 + 0.34, 1.38))
    # the headliner's bracing (painted ribs under the roof)
    for i in range(4):
        y = CAB_Y0 + 0.30 + 0.40 * i
        box(PAINT, (-CHI, y - 0.025, ROOF0 - 0.03), (CHI, y + 0.025, ROOF0), '+z')

    if TOW: tow_frame()
    # ---------------------------------------------------------------- behind the cab: spare wheel, jerrycans
    SPARE = (0.50, -0.87, 1.64)
    if TOW: return rear_end()
    with xf(T(*SPARE) @ RZ(rad(-90.0))): build_wheel()
    box(STEEL, (SPARE[0] - 0.04, -0.80, FRAME_Z1), (SPARE[0] + 0.04, -0.94, 1.10))                             # its post
    cyl(STEEL, (SPARE[0], CAB_Y0, SPARE[2]), (SPARE[0], -0.69, SPARE[2]), 0.07, 10)
    cbox(STEEL, (SPARE[0] - 0.16, CAB_Y0 - 0.012, SPARE[2] - 0.16), (SPARE[0] + 0.16, CAB_Y0, SPARE[2] + 0.16), 0.004)
    obox(STEEL, (SPARE[0], -0.87, SPARE[2]), (SPARE[0], -1.06, SPARE[2]), 0.05, 0.05)
    cyl(CHROME, (SPARE[0], -1.06, SPARE[2]), (SPARE[0], -1.075, SPARE[2]), 0.04, 6)
    # jerrycan holders on the left: a tray on the frame, a back frame and a strap
    box(STEEL, (-1.04, -1.02, 1.08), (-0.28, -0.70, 1.11))
    box(STEEL, (-0.30, -0.70, FRAME_Z1), (-0.26, -1.02, 1.08))
    box(STEEL, (-1.04, -1.02, FRAME_Z1), (-1.00, -0.98, 1.08))
    box(STEEL, (-1.04, -0.74, FRAME_Z1), (-1.00, -0.70, 1.08))
    for x0 in (-0.98, -0.64):
        jerrycan(x0, -0.945, 1.11, w=0.165, d=0.345, h=0.47, along_x=True)
        for z in (1.30,):
            box(STEEL, (x0 - 0.01, -0.955, z), (x0 + 0.355, -0.945, z + 0.04))
            box(STEEL, (x0 - 0.01, -0.78, z), (x0 + 0.355, -0.77, z + 0.04))
        box(CHROME, (x0 + 0.15, -0.962, 1.295), (x0 + 0.20, -0.955, 1.345))
    for x in (-1.00, -0.29):
        box(STEEL, (x - 0.012, -0.785, 1.11), (x + 0.012, -0.77, 1.62))
    box(STEEL, (-1.01, -0.785, 1.58), (-0.28, -0.77, 1.62))

    return rear_end()


def load_bed_and_tilt():
    # ---------------------------------------------------------------- the load bed
    box(STEEL, (-0.52, BED_Y1, FRAME_Z1), (-0.42, BED_Y0, 1.25))                                               # sub-frame
    box(STEEL, (0.42, BED_Y1, FRAME_Z1), (0.52, BED_Y0, 1.25))
    for i in range(8):
        y = BED_Y0 - 0.10 - (BED_Y0 - BED_Y1 - 0.20) * i / 7
        box(STEEL, (-BED_HW, y - 0.04, 1.17), (BED_HW, y + 0.04, 1.25))
    cbox(DARK, (-BED_HW, BED_Y1, 1.25), (BED_HW, BED_Y0, BED_Z), 0.008)                                         # floor
    for i in range(12):
        x = -1.06 + 2.12 * i / 11
        box(PAINT, (x - 0.012, BED_Y1 + 0.06, BED_Z), (x + 0.012, BED_Y0 - 0.06, BED_Z + 0.006), '-z')         # floor battens
    for m in (IDN, MIR):
        with xf(m):
            box(PAINT, (BED_HW - 0.04, BED_Y1 + 0.04, BED_Z), (BED_HW, BED_Y0 - 0.04, SIDE_Z))                 # dropside
            for k in range(1, 4):                                                                              # plank lines
                z = BED_Z + (SIDE_Z - BED_Z) * k / 4
                box(DARK, (BED_HW, BED_Y1 + 0.04, z - 0.006), (BED_HW + 0.003, BED_Y0 - 0.04, z + 0.006), '-x')
                box(DARK, (BED_HW - 0.043, BED_Y1 + 0.04, z - 0.006), (BED_HW - 0.04, BED_Y0 - 0.04, z + 0.006), '+x')
            for i in range(5):                                                                                 # stakes
                y = BED_Y0 - 0.06 - (BED_Y0 - BED_Y1 - 0.12) * i / 4
                cbox(PAINT, (BED_HW, y - 0.035, 1.22), (BED_HW + 0.02, y + 0.035, SIDE_Z + 0.01), 0.005)
                box(CHROME, (BED_HW + 0.02, y - 0.015, 1.50), (BED_HW + 0.026, y + 0.015, 1.56))              # lashing hooks
            for y in (BED_Y0 - 0.50, (BED_Y0 + BED_Y1) / 2, BED_Y1 + 0.50):                                     # hinges along the bottom
                cyl(CHROME, (BED_HW + 0.012, y - 0.06, 1.30), (BED_HW + 0.012, y + 0.06, 1.30), 0.012, 8)
            box(PAINT, (BED_HW - 0.04, BED_Y1, 1.22), (BED_HW + 0.02, BED_Y1 + 0.04, SIDE_Z + 0.01))            # corner posts
            box(PAINT, (BED_HW - 0.04, BED_Y0 - 0.04, 1.22), (BED_HW + 0.02, BED_Y0, SIDE_Z + 0.01))
            # benches along the sides, folding legs
            for k in range(3):
                x0 = 0.72 + 0.14 * k
                cbox(PAINT, (x0, BED_Y1 + 0.16, 1.73), (x0 + 0.13, BED_Y0 - 0.14, 1.76), 0.006)
            for y in (BED_Y0 - 0.20, (BED_Y0 + BED_Y1) / 2, BED_Y1 + 0.22):
                box(STEEL, (0.73, y - 0.02, BED_Z), (0.76, y + 0.02, 1.73))
                obox(STEEL, (0.745, y, 1.45), (1.10, y, 1.72), 0.025, 0.02)
                box(STEEL, (0.72, y - 0.03, 1.71), (1.10, y + 0.03, 1.73))
            for z in (1.88, 2.02):                                                                            # back slats
                cbox(PAINT, (1.09, BED_Y1 + 0.16, z), (1.12, BED_Y0 - 0.14, z + 0.09), 0.006)
    # the headboard and the tailgate, planked like the sides
    for y0, y1, sg in ((BED_Y0 - 0.04, BED_Y0, 1), (BED_Y1, BED_Y1 + 0.04, -1)):
        box(PAINT, (-BED_HW + 0.04, y0, BED_Z), (BED_HW - 0.04, y1, SIDE_Z))
        for k in range(1, 4):
            z = BED_Z + (SIDE_Z - BED_Z) * k / 4
            yo = y1 if sg > 0 else y0
            yi = y0 if sg > 0 else y1
            box(DARK, (-BED_HW + 0.04, yo, z - 0.006), (BED_HW - 0.04, yo + sg * 0.003, z + 0.006), '-y' if sg > 0 else '+y')
            box(DARK, (-BED_HW + 0.04, yi - sg * 0.003, z - 0.006), (BED_HW - 0.04, yi, z + 0.006), '+y' if sg > 0 else '-y')
    for x in (-0.80, -0.27, 0.27, 0.80):
        cbox(PAINT, (x - 0.035, BED_Y1 - 0.02, 1.25), (x + 0.035, BED_Y1, SIDE_Z), 0.005)                      # tailgate ribs
    for sx in (-1, 1):
        box(CHROME, (sx * 1.04, BED_Y1 - 0.03, SIDE_Z - 0.10), (sx * 1.10, BED_Y1, SIDE_Z - 0.04))            # latches
        pipe(CHROME, [(sx * 1.12, BED_Y1 + 0.02, SIDE_Z - 0.04), (sx * 1.16, BED_Y1 - 0.01, SIDE_Z - 0.22), (sx * 1.155, BED_Y1 + 0.01, SIDE_Z - 0.40)], 0.006, 5)
        for y in (BED_Y1 + 0.10,):
            cyl(CHROME, (sx * 0.62, BED_Y1 - 0.01, 1.28), (sx * 0.48, BED_Y1 - 0.01, 1.28), 0.014, 8)            # tailgate hinges

    # ---------------------------------------------------------------- the canvas tilt
    prof = tilt_prof(TILT_H, TILT_ZB, TILT_ZT, TILT_R)
    inner = offset_prof(prof, -0.012)
    shell(CANVAS, prof, TY1, TY0)
    shell(CANVAS, inner, TY1, TY0, inward=True)
    cap(CANVAS, prof, TY0, 1.0)
    cap(CANVAS, inner, TY0 - 0.012, -1.0)
    for i in range(len(prof) - 1):                                                                            # the hem round the open back
        (ax, az), (bx, bz) = prof[i], prof[i + 1]
        (cx, cz), (dx, dz) = inner[i], inner[i + 1]
        quad(CANVAS, (ax, TY1, az), (bx, TY1, bz), (dx, TY1, dz), (cx, TY1, cz), [(0, -1, 0)] * 4)
    for y in [TY0 - 0.02 - (TY0 - TY1 - 0.06) * i / 4 for i in range(5)]:
        band = offset_prof(prof, 0.007)
        shell(CANVAS, band, y - 0.025, y + 0.025)
        bow = offset_prof(prof, -0.035)
        pipe(STEEL, [(x, y, z) for x, z in bow], 0.016, 6)
    # the rear flap rolled up under the back edge, with its straps
    cyl(CANVAS, (-TILT_H + 0.06, TY1 + 0.07, TILT_ZT - 0.22), (TILT_H - 0.06, TY1 + 0.07, TILT_ZT - 0.22), 0.085, 14)
    for x in (-0.80, 0.0, 0.80):
        box(DARK, (x - 0.025, TY1 + 0.07 - 0.095, TILT_ZT - 0.33), (x + 0.025, TY1 + 0.07 + 0.095, TILT_ZT - 0.01))
    # rope / lashing eyes along the bottom edge
    for sx in (-1, 1):
        for i in range(9):
            y = TY0 - 0.12 - (TY0 - TY1 - 0.24) * i / 8
            box(DARK, (sx * TILT_H - 0.004, y - 0.02, TILT_ZB + 0.02), (sx * (TILT_H + 0.006), y + 0.02, TILT_ZB + 0.06))
        box(DARK, (sx * TILT_H - 0.003, TY1, TILT_ZB), (sx * (TILT_H + 0.004), TY0, TILT_ZB + 0.012))



def rear_end():
    if not TOW: load_bed_and_tilt()
    # ---------------------------------------------------------------- rear: mudguards, flaps, lamp boxes, bumper, hook
    for m in (IDN, MIR):
        with xf(m):
            box(DARK, (0.74, AXR - 0.62, 1.20), (1.14, AXR + 0.62, 1.23))                                       # mudguard over the rear wheel
            box(RUBBER, (0.76, AXR - 0.64, 0.52), (1.13, AXR - 0.625, 1.20))                                    # mud flap behind it
            box(STEEL, (0.52, AXR - 0.66, 1.08), (0.76, AXR - 0.62, 1.20))
            # tail lamp box with its guard
            box(STEEL, (0.80, BED_Y1 + 0.02, 1.02), (1.08, BED_Y1 + 0.14, 1.20))
            box(STEEL, (0.90, BED_Y1 + 0.02, 1.20), (0.94, BED_Y1 + 0.14, 1.25))
            tail_cluster(0.815, 1.065, BED_Y1 + 0.02, 1.068, 1.188)
            cyl('s_light_red', (0.94, BED_Y1 + 0.02, 1.045), (0.94, BED_Y1 + 0.01, 1.045), 0.016, 10, (False, True))   # reflector
            for x in (0.80, 1.08):
                pipe(DARK, [(x, BED_Y1 + 0.02, 0.99), (x, BED_Y1 - 0.035, 0.99), (x, BED_Y1 - 0.035, 1.23), (x, BED_Y1 + 0.02, 1.23)], 0.008, 6)
            pipe(DARK, [(0.80, BED_Y1 - 0.035, 0.99), (1.08, BED_Y1 - 0.035, 0.99)], 0.008, 6)
            pipe(DARK, [(0.80, BED_Y1 - 0.035, 1.23), (1.08, BED_Y1 - 0.035, 1.23)], 0.008, 6)
            for x in (0.945,):
                pipe(DARK, [(x, BED_Y1 - 0.035, 0.99), (x, BED_Y1 - 0.035, 1.23)], 0.007, 6)
    cbox(PAINT, (-0.72, BED_Y1 + 0.08, 0.86), (0.72, BED_Y1 + 0.20, 1.04), 0.012)                              # rear cross beam
    box(STEEL, (-0.08, BED_Y1 + 0.06, 0.86), (0.08, BED_Y1 + 0.08, 1.02))                                      # pintle
    cyl(STEEL, (0, BED_Y1 + 0.06, 0.93), (0, BED_Y1 - 0.01, 0.93), 0.03, 10)
    pipe(STEEL, fillet([(0, BED_Y1 - 0.005, 0.93), (0, BED_Y1 - 0.045, 0.93), (0, BED_Y1 - 0.045, 1.00), (0, BED_Y1 + 0.0, 1.00)], 0.02, 3), 0.018, 8)
    for sx in (-1, 1):
        pipe(STEEL, fillet([(sx * 0.55, BED_Y1 + 0.08, 0.90), (sx * 0.55, BED_Y1 + 0.02, 0.90), (sx * 0.55, BED_Y1 + 0.02, 0.98), (sx * 0.55, BED_Y1 + 0.06, 1.0)], 0.02, 3), 0.016, 8)
    box(DARK, (-0.62, BED_Y1 + 0.074, 0.89), (-0.26, BED_Y1 + 0.08, 1.01), '+y')                              # blank plate
    for a, b in (((-0.62, 0.89), (-0.26, 0.898)), ((-0.62, 1.002), (-0.26, 1.01)), ((-0.62, 0.89), (-0.612, 1.01)), ((-0.268, 0.89), (-0.26, 1.01))):
        box(CHROME, (a[0], BED_Y1 + 0.071, a[1]), (b[0], BED_Y1 + 0.074, b[1]), '+y')
    # a step bar under the tailgate to climb in
    for sx in (-1, 1):
        box(STEEL, (sx * 0.30 - 0.02, BED_Y1 + 0.03, 0.74), (sx * 0.30 + 0.02, BED_Y1 + 0.07, 1.17))
    box(DARK, (-0.34, BED_Y1 - 0.02, 0.72), (0.34, BED_Y1 + 0.10, 0.76))
    hull = bounds(G)
    for sx in (-1, 1):
        # door mirror on an arm from the windscreen pillar (outside the door box)
        pipe(STEEL, [(sx * CHW, CAB_Y1 - 0.04, 2.12), (sx * 1.22, CAB_Y1 - 0.04, 2.12), (sx * 1.30, CAB_Y1 - 0.05, 2.10)], 0.012, 8)
        pipe(STEEL, [(sx * CHW, CAB_Y1 - 0.04, 1.86), (sx * 1.22, CAB_Y1 - 0.04, 1.90), (sx * 1.30, CAB_Y1 - 0.05, 1.94)], 0.012, 8)
        cbox(DARK, (sx * 1.27, CAB_Y1 - 0.08, 1.90), (sx * 1.44, CAB_Y1 - 0.03, 2.20), 0.012)
        box(CHROME, (sx * 1.285, CAB_Y1 - 0.084, 1.915), (sx * 1.425, CAB_Y1 - 0.08, 2.185), '+y')
    return hull


def tow_frame():
    # the sub-frame the deck slides on, from behind the cab to the pivot over the rear end; the ram that tips it
    for sx in (-1, 1):
        box(STEEL, (sx * 0.47 - 0.05, BED_Y1 + 0.02, FRAME_Z1), (sx * 0.47 + 0.05, CAB_Y0 - 0.12, 1.20))
        cyl(STEEL, (sx * 0.30, -1.30, 1.02), (sx * 0.30, -0.80, 1.14), 0.065, 12)
        cyl(CHROME, (sx * 0.30, -1.70, 0.96), (sx * 0.30, -1.30, 1.02), 0.04, 10)
    for y in (CAB_Y0 - 0.20, -1.60, -2.50):
        box(STEEL, (-0.52, y - 0.04, 1.10), (0.52, y + 0.04, 1.20))
    cyl(STEEL, (-0.62, BED_Y1 + 0.15, 1.12), (0.62, BED_Y1 + 0.15, 1.12), 0.07, 12)                         # the pivot
    cbox(DARK, (-0.95, -1.15, FRAME_Z1 - 0.30), (-0.62, -0.70, FRAME_Z1 + 0.05), 0.02)                      # the pump


# ================================================================== the recovery truck's bed (TRUCK_TOW=1, 2026-12-05)
# bed.mesh: the tilting deck of the recovery truck, drawn by the game on the truck's body (npc/works.h tow_bed,
# vk_engine/people/works_world.cpp). Origin: the deck's top at its tail, in the middle; the deck runs forward from it
# (Blender +Y, the engine's -z) for BED_LEN m, its top at Z = 0. The winch and the headboard are at its front.
BED_LEN, BED_W2, BED_T = 4.90, 1.15, 0.06


def build_bed():
    L, HW, T_ = BED_LEN, BED_W2, BED_T
    box(PAINT, (-HW, 0.30, -T_), (HW, L, 0.0))                                                          # the deck
    obox(PAINT, (0.0, 0.0, -0.035), (0.0, 0.30, -0.5 * T_), 2.0 * HW, 0.035)                            # the tail's lip
    box(DARK, (-HW + 0.10, 0.06, 0.0), (HW - 0.10, L - 0.16, 0.004), '-z')                               # the tread plate
    for sx in (-1, 1):
        box(PAINT, (sx * HW - 0.06, 0.02, 0.0), (sx * HW, L - 0.12, 0.07) if sx > 0 else (sx * HW + 0.06, L - 0.12, 0.07))
        box(STEEL, (sx * 0.42 - 0.05, 0.40, -0.26), (sx * 0.42 + 0.05, L - 0.10, -T_))                 # the long beams under it
        for i in range(7):                                                                              # tie-down slots
            y = 0.35 + (L - 0.80) * i / 6
            box(DARK, (sx * (HW - 0.16) - 0.03, y - 0.06, 0.004), (sx * (HW - 0.16) + 0.03, y + 0.06, 0.008), '-z')
        box('s_light_red', (sx * 0.95 - 0.10, -0.012, -T_ - 0.02), (sx * 0.95 + 0.10, 0.0, -0.01))         # its tail lamps
    for y in (0.6, 1.6, 2.6, 3.6, L - 0.3):
        box(STEEL, (-0.47, y - 0.04, -0.22), (0.47, y + 0.04, -T_))                                      # cross members
    # the headboard, and the winch before it
    box(PAINT, (-HW, L - 0.10, 0.0), (HW, L, 0.95))
    for sx in (-1, 1):
        cbox(PAINT, (sx * HW - 0.08 if sx > 0 else sx * HW, L - 0.14, 0.0), (sx * HW if sx > 0 else sx * HW + 0.08, L + 0.02, 1.05), 0.01)
    for k in range(1, 4):
        box(DARK, (-HW + 0.08, L - 0.105, 0.24 * k - 0.01), (HW - 0.08, L - 0.10, 0.24 * k + 0.01), '+y')
    cbox(STEEL, (-0.50, L - 0.62, 0.0), (0.50, L - 0.12, 0.08), 0.01)                                   # the winch's plate
    cyl(STEEL, (-0.32, L - 0.38, 0.24), (0.32, L - 0.38, 0.24), 0.15, 16)                              # its drum
    cyl(DARK, (-0.30, L - 0.38, 0.24), (0.30, L - 0.38, 0.24), 0.155, 16, False)                       # the cable on it
    for sx in (-1, 1):
        cbox(STEEL, (sx * 0.34 - 0.04, L - 0.56, 0.06), (sx * 0.34 + 0.04, L - 0.20, 0.44), 0.01)
    cbox(DARK, (0.36, L - 0.52, 0.10), (0.56, L - 0.24, 0.36), 0.02)                                   # the motor
    cyl(METAL, (0.0, L - 0.52, 0.24), (0.0, 0.10, 0.03), 0.008, 6)                                     # the cable down the deck
    cbox(METAL, (-0.06, 0.02, 0.0), (0.06, 0.12, 0.05), 0.008)                                         # its hook at the tail

# ================================================================== build, check, write
build_wheel(); WHEEL = take()
build_steering(); STEER = take()
HULL = build_body(); BODY = take()
if TOW: build_bed(); BED = take()


def ntri(groups): return sum(len(v) for v in groups.values()) // 3


print('TRUCK body %d tris %s' % (ntri(BODY), {g: len(v) // 3 for g, v in sorted(BODY.items())}))
print('TRUCK wheel %d tris %s' % (ntri(WHEEL), {g: len(v) // 3 for g, v in sorted(WHEEL.items())}))
print('TRUCK steering %d tris %s' % (ntri(STEER), {g: len(v) // 3 for g, v in sorted(STEER.items())}))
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
print('TRUCK size L %.3f W %.3f H %.3f, clearance %.3f, full bounds %s %s' % (L_, W_, H_, blo.z, tuple(round(a, 3) for a in flo), tuple(round(a, 3) for a in fhi)))
assert abs(L_ - 6.20) < 0.08, 'length %.3f' % L_
assert abs(W_ - 2.35) < 0.04 or TOW, 'width %.3f' % W_
assert abs(H_ - (2.54 if TOW else 2.95)) < 0.03, 'height %.3f' % H_

# what the game will cut out as the doors (same test as the loader, in Blender space)
SEAT_E = (EYE_L[0], EYE_L[2], -EYE_L[1])
def door_of(c):
    ex, ey, ez = c.x, c.z, -c.y
    if ey < 0.30 or ey > 2.4 or ez < SEAT_E[2] - 1.05 or ez > SEAT_E[2] + 0.50: return 0
    sx = abs(SEAT_E[0])
    return 1 if ex < -(sx + 0.30) else 2 if ex > sx + 0.30 else 0
dn = [0, 0, 0]; dlo = [Vector((1e9,) * 3), Vector((1e9,) * 3)]; dhi = [Vector((-1e9,) * 3), Vector((-1e9,) * 3)]
for g, v in BODY.items():
    for i in range(0, len(v), 3):
        c = (v[i][0] + v[i + 1][0] + v[i + 2][0]) / 3.0
        d = door_of(c); dn[d] += 1
        if d:
            for k in range(3):
                for a in range(3):
                    dlo[d - 1][a] = min(dlo[d - 1][a], v[i + k][0][a]); dhi[d - 1][a] = max(dhi[d - 1][a], v[i + k][0][a])
print('TRUCK doors: left %d tris, right %d tris; left door spans %s .. %s' % (dn[1], dn[2], tuple(round(a, 3) for a in dlo[0]), tuple(round(a, 3) for a in dhi[0])))

NEED = {'body': ['s_light_lens', 's_light_drl', 's_light_brake', 's_light_rev', 's_paint', 's_paint_dark', 's_carbon', 's_glass', 's_seat', 's_dash', 's_metal', 's_rubber', 's_light', 's_light_red',
                 's_light_amber', 's_gauge', 'j_seat'],
        'wheel': ['s_tyre', 's_rim', 's_brake', 's_metal'], 'steering': ['s_dash', 's_rubber', 's_metal']}
for nm, grp in (('body', BODY), ('wheel', WHEEL), ('steering', STEER)):
    for g in NEED[nm]: assert len(grp.get(g, [])) >= 3 or (TOW and g == 'j_seat'), '%s: group %s is empty' % (nm, g)
    for g, v in grp.items(): assert len(v) >= 3 and g in GROUPS, g
    write_mesh(nm, grp)
assert ntri(BODY) <= 62000, 'body triangles %d' % ntri(BODY)
if TOW:
    write_mesh('bed', BED)
    blo2, bhi2 = bounds(BED)
    print('TRUCK bed %d tris, bounds %s %s' % (ntri(BED), tuple(round(a, 3) for a in blo2), tuple(round(a, 3) for a in bhi2)))
assert ntri(WHEEL) <= 8000, 'wheel triangles %d' % ntri(WHEEL)
assert ntri(STEER) <= 3000, 'steering triangles %d' % ntri(STEER)

t_ = rad(STEER_TILT)


def cbx(lo, hi):
    return {'center': E(((lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2, (lo[2] + hi[2]) / 2)),
            'half_extents': [round((hi[0] - lo[0]) / 2, 4), round((hi[2] - lo[2]) / 2, 4), round((hi[1] - lo[1]) / 2, 4)]}


INFO = {
    'comment': 'engine frame: +y up, front = -z, +x = right; metres. body.mesh origin = on the ground under the middle of the wheelbase',
    'wheel_radius': WR, 'wheel_width': WW, 'wheelbase': WB, 'track': TRACK,
    'wheel_mesh_axle_axis': [1, 0, 0],
    'wheel_mesh_outer_side': '+x (draw as is on the right, rotated 180 deg about y on the left)',
    'wheels': {'front_left': E((-WX, AXF, WR)), 'front_right': E((WX, AXF, WR)), 'rear_left': E((-WX, AXR, WR)), 'rear_right': E((WX, AXR, WR))},
    'seat_driver': E(EYE_L), 'seat_passenger': E(EYE_R),
    'hip_driver': E(HIP), 'legs': LEGS,
    'pedal_gas': E((-0.34, 0.60, 1.10)),
    'floor_y': FLOOR,
    'foot_rest': [-0.66, -0.50],
    'seat_back_deg': 8.0,
    'steering_hub': E(STEER_HUB),
    'steering_axis': [0.0, round(math.sin(t_), 5), round(math.cos(t_), 5)],
    'steering_tilt_deg': STEER_TILT,
    'steering_mesh_axis': [0, 0, 1],
    'steering_placement': 'spin about mesh +z, then rotate about +x by -steering_tilt_deg, then translate to steering_hub',
    'headlights': [E((-0.86, BON_Y1 + 0.08, 1.08)), E((0.86, BON_Y1 + 0.08, 1.08))],
    'tail_lights': [E((-0.88, BED_Y1 - 0.01, 1.11)), E((0.88, BED_Y1 - 0.01, 1.11))],
    'exit_left': E((-(BED_HW + 1.0), 0.0, 0.0)), 'exit_right': E((BED_HW + 1.0, 0.0, 0.0)),
    'bounds_min': E((flo.x, fhi.y, flo.z)), 'bounds_max': E((fhi.x, flo.y, fhi.z)),
    'bounds_note': 'bounds are of the whole body.mesh, door mirrors included; without the mirrors it is %.3f wide' % W_,
    'collision_boxes': [
        dict(name='cab', **cbx((-CHW, CAB_Y0, SILL - 0.15), (CHW, CAB_Y1, ROOF))),
        dict(name='bonnet', **cbx((-WING_X, CAB_Y1, 0.85), (WING_X, BON_Y1 + 0.08, BON_Z))),
        dict(name='bumper', **cbx((-1.12, BON_Y1 + 0.04, 0.80), (1.12, 2.86, 1.00))),
        dict(name='bed', **(cbx((-0.6, BED_Y1 - 0.04, 0.85), (0.6, CAB_Y0, 1.20)) if TOW else cbx((-TILT_H, BED_Y1 - 0.04, 0.85), (TILT_H, CAB_Y0, TILT_ZT)))),
    ],
}
with open(os.path.join(OUT, 'car.json'), 'w') as f:
    json.dump(INFO, f, indent=2)
    f.write('\n')
print('TRUCK written to', OUT)


# ================================================================== preview renders (TRUCK_PREVIEW=1)
def preview():
    COLS = {'s_paint': (0.30, 0.34, 0.19), 's_paint_dark': (0.035, 0.035, 0.04), 's_carbon': (0.09, 0.09, 0.10), 's_glass': (0.55, 0.75, 0.85),
            's_rim': (0.55, 0.56, 0.58), 's_tyre': (0.03, 0.03, 0.03), 's_brake': (0.42, 0.41, 0.40), 's_caliper': (0.75, 0.10, 0.08),
            's_seat': (0.45, 0.38, 0.30), 's_dash': (0.06, 0.06, 0.065), 's_metal': (0.75, 0.75, 0.74), 's_rubber': (0.015, 0.015, 0.015),
            's_light': (1.0, 0.98, 0.88), 's_light_red': (0.85, 0.04, 0.03), 's_light_amber': (1.0, 0.55, 0.05),
            's_light_lens': (0.86, 0.87, 0.90), 's_light_drl': (0.95, 0.97, 1.0), 's_light_brake': (0.55, 0.0, 0.0), 's_light_rev': (0.93, 0.93, 0.90), 's_gauge': (0.92, 0.90, 0.84),
            'j_seat': (0.42, 0.40, 0.27), 'j_metal': (0.50, 0.51, 0.52)}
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
            except Exception as e: print('TRUCK preview: no custom normals', e)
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
    gm.from_pydata([(-16, -16, 0), (16, -16, 0), (16, 16, 0), (-16, 16, 0)], [], [(0, 1, 2, 3)])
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
    EYE = (HIP[0], HIP[1] + 0.10, HIP[2] + 0.70)          # the game's cockpit eye
    # name, camera, look-at, lens, hide ground, near clip, hide glass
    views = [('front34', (5.2, 8.0, 3.0), (0.0, 0.0, 1.35), 40.0, False, 0.03, False),
             ('rear34', (-5.4, -8.6, 3.4), (0.0, -0.5, 1.35), 40.0, False, 0.03, False),
             ('side', (12.5, 0.0, 1.6), (0.0, -0.2, 1.45), 50.0, False, 0.03, False),
             ('top', (0.0, -0.2, 14.0), (0.0, -0.2, 0.5), 50.0, False, 0.03, False),
             ('interior', (-3.4, 0.1, 2.0), (0.0, 0.1, 1.55), 30.0, False, 2.47, True),       # the left side cut away
             ('front', (0.6, 8.5, 1.6), (0.0, 1.0, 1.3), 50.0, False, 0.03, False),
             ('rear', (-0.6, -9.0, 1.8), (0.0, -1.0, 1.4), 50.0, False, 0.03, False),
             ('wheel', (2.8, 3.6, 1.0), (1.0, 1.8, 0.7), 50.0, False, 0.03, False),
             ('bed', (-0.6, -6.0, 2.4), (0.0, -2.0, 1.8), 30.0, False, 0.03, False),
             ('driver', EYE, (-0.35, 4.0, 1.75), 14.0, False, 0.03, True),
             ('cabin', (0.0, 0.25, 4.6), (0.0, 0.2, 1.2), 26.0, False, 2.23, True),             # the roof cut away
             ('under', (3.6, 4.0, -3.0), (0.0, 0.0, 0.7), 35.0, True, 0.03, False)]
    only = os.environ.get('TRUCK_VIEWS')
    for name, pos, look, lens, hide_ground, near, no_glass in views:
        if only and name not in only.split(','): continue
        cob.location = Vector(pos)
        d = Vector(look) - Vector(pos)
        cob.rotation_euler = d.to_track_quat('-Z', 'Y').to_euler()
        if name in ('top', 'cabin'): cob.rotation_euler = (0.0, 0.0, math.radians(90.0))      # front to the right
        cam.lens = lens
        cam.clip_start = near; cam.clip_end = 200.0
        ground.hide_render = hide_ground
        for ob in glass_obs: ob.hide_render = no_glass
        sc.render.filepath = os.path.join(OUT, 'preview_%s.png' % name)
        bpy.ops.render.render(write_still=True)
        print('TRUCK preview', sc.render.filepath)


if os.environ.get('TRUCK_PREVIEW') == '1':
    preview()
