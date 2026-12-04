# Builds the ROAD-REPAIR TEAM's kit in Blender and exports it for the game:
#   "C:\Program Files\Blender Foundation\Blender 5.3\blender.exe" -b --python tools/works/make_roller.py
# (WORKS_PREVIEW=0 skips the preview pictures)
# Output (assets/works/), all in the engine frame of the cars (+y up, FRONT = -z, +x = right, metres):
#   roller_front.mesh  the tandem roller's front half: the yoke round the front drum, scrapers, spray bar,
#                      water tank, bonnet, front lamps. Origin: on the ground under the ARTICULATION PIVOT.
#                      Front drum axle at (0, 0.60, -1.45).
#   roller_rear.mesh   the rear half: engine cover, platform, seat, steering column and wheel, levers,
#                      roll-over frame + canopy, beacon (group s_beacon), steps, rails, rear lamps, exhaust.
#                      Same origin. Rear drum axle at (0, 0.60, +1.45).
#   roller_drum.mesh   ONE drum, axle along x through the origin, radius 0.60, width 1.50.
#   cone.mesh, conestack.mesh, beaconbar.mesh, rake.mesh, shovel.mesh, signboard.mesh, patchheap.mesh
#   roller.json        the numbers the engine needs.
# File format (as tools/tipper/make_tipper.py): "mesh <group> <triangles>", then per vertex: position,
# normal, uv (uv in metres). The winding always follows the normals. No badges or lettering anywhere.
#
# Blender space: X = right, Y = forward, Z up.   Game space: x = X, y = Z, z = -Y.
import bpy, math, os, json, random
from mathutils import Vector, Matrix
from mathutils.geometry import tessellate_polygon

bpy.ops.wm.read_factory_settings(use_empty=True)
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, "assets", "works")
os.makedirs(OUT, exist_ok=True)
TAU = 2.0 * math.pi
rad = math.radians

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
MIRY = Matrix.Scale(-1.0, 4, Vector((0, 1, 0)))
MIRZ = Matrix.Scale(-1.0, 4, Vector((0, 0, 1)))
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
    mirrored transforms are safe."""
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
    if uvs is None: uvs = [planar_uv(p, fn) for p in P]
    G.setdefault(g, []).extend(zip(P, N, uvs))


def quad(g, a, b, c, d, nrms=None, uvs=None):
    tri(g, (a, b, c), None if nrms is None else (nrms[0], nrms[1], nrms[2]), None if uvs is None else (uvs[0], uvs[1], uvs[2]))
    tri(g, (a, c, d), None if nrms is None else (nrms[0], nrms[2], nrms[3]), None if uvs is None else (uvs[0], uvs[2], uvs[3]))


def quad2(g, a, b, c, d):                   # a thin sheet seen from both sides
    quad(g, a, b, c, d); quad(g, d, c, b, a)


def box(g, lo, hi, skip=''):
    x0, y0, z0 = [min(a, b) for a, b in zip(lo, hi)]; x1, y1, z1 = [max(a, b) for a, b in zip(lo, hi)]
    F = {'-x': ((x0, y0, z0), (x0, y0, z1), (x0, y1, z1), (x0, y1, z0), (-1, 0, 0)),
         '+x': ((x1, y0, z0), (x1, y1, z0), (x1, y1, z1), (x1, y0, z1), (1, 0, 0)),
         '-y': ((x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1), (0, -1, 0)),
         '+y': ((x0, y1, z0), (x0, y1, z1), (x1, y1, z1), (x1, y1, z0), (0, 1, 0)),
         '-z': ((x0, y0, z0), (x0, y1, z0), (x1, y1, z0), (x1, y0, z0), (0, 0, -1)),
         '+z': ((x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1), (0, 0, 1))}
    for k, (a, b, c, d, n) in F.items():
        if k in skip: continue
        quad(g, a, b, c, d, [n] * 4)


def cbox(g, lo, hi, c=0.015):
    """A box with every edge chamfered by c (44 triangles)."""
    lo, hi = [min(a, b) for a, b in zip(lo, hi)], [max(a, b) for a, b in zip(lo, hi)]
    c = min(c, 0.49 * min(hi[i] - lo[i] for i in range(3)))
    def P(s, ax):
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
    for ax in range(3):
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


def fillet(pts, rd, n=5):
    """Round the inner corners of a polyline."""
    P = [Vector(p) for p in pts]; out = [P[0]]
    for i in range(1, len(P) - 1):
        d1 = (P[i - 1] - P[i]); d2 = (P[i + 1] - P[i])
        l1, l2 = d1.length, d2.length; d1 /= l1; d2 /= l2
        ang = d1.angle(d2)
        t = min(rd / max(math.tan(ang * 0.5), 1e-4), 0.49 * l1, 0.49 * l2)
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
    """Push the (x, y) outline out along local Z from z0 to z1; `cham` chamfers the end faces' edges."""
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
        bolt(p0.lerp(p1, (i + 0.5) / count), n, r, h, g)


def take():
    global G
    g = G; G = {}
    return g


def ntris(groups): return sum(len(v) // 3 for v in groups.values())


def write_mesh(name, groups):
    with open(os.path.join(OUT, name + '.mesh'), 'w') as f:
        for g, v in groups.items():
            f.write('mesh %s %d\n' % (g, len(v) // 3))
            for p, n, uv in v:
                f.write('%.4f %.4f %.4f %.3f %.3f %.3f %.4f %.4f\n' % (p.x, p.z, -p.y, n.x, n.z, -n.y, uv[0], uv[1]))
    print('WORKS %-14s %6d triangles  groups: %s' % (name, ntris(groups), ', '.join('%s %d' % (g, len(v) // 3) for g, v in groups.items())))


def bounds(groups, m=IDN, lo=None, hi=None):
    lo = lo or Vector((1e9, 1e9, 1e9)); hi = hi or Vector((-1e9, -1e9, -1e9))
    for v in groups.values():
        for p, _, _ in v:
            q = m @ p
            for i in range(3):
                lo[i] = min(lo[i], q[i]); hi[i] = max(hi[i], q[i])
    return lo, hi


def E(p): return [round(p[0], 4), round(p[2], 4), round(-p[1], 4) + 0.0]      # Blender -> engine


PAINT, DARK, CARBON, METAL, CHROME, RUBBER, SEAT = 's_paint', 's_paint_dark', 's_carbon', 'j_metal', 's_metal', 's_tyre', 's_seat'

# ================================================================== the roller's measures (Blender space)
DR, DW = 0.60, 1.50            # drum radius, width
AXY = 1.45                     # the drums' axles: Y = +AXY (front), -AXY (rear), Z = DR
HW = 0.875                     # half of the overall width (1.75)
FLOOR = 1.15                   # the platform's floor
HIP = (0.0, -0.46, 1.72)       # the seated operator's hip point
WHEEL_HUB = (0.0, 0.00, 1.97)  # the steering wheel's centre
WHEEL_TILT = 30.0              # its axis leans this far back from the vertical, toward the operator
WHEEL_R = 0.19
BEACON = (-0.55, -0.72, 2.90)  # the beacon's foot on the canopy roof
HEAD = [(-0.55, 2.20, 1.40), (0.55, 2.20, 1.40)]
TAIL = [(-0.62, -2.20, 1.415), (0.62, -2.20, 1.415)]


# ================================================================== the drum
def build_drum():
    """roller_drum.mesh: axle = X through the origin."""
    with xf(PX):
        lathe(CHROME, [(DR - 0.008, -DW / 2), (DR, -DW / 2 + 0.008), (DR, DW / 2 - 0.008), (DR - 0.008, DW / 2)], 96, uref=DR)
    for s in (1, -1):
        with xf(PX @ (IDN if s > 0 else MIRZ)):
            lathe(CHROME, [(DR - 0.008, 0.75), (0.572, 0.75), (0.572, 0.70)], 96)          # the shell's edge and its inside
            lathe(PAINT, [(0.572, 0.70), (0.40, 0.70), (0.20, 0.70)], 64)                  # the end plate
            lathe(DARK, [(0.20, 0.70), (0.20, 0.725), (0.17, 0.745), (0.10, 0.745), (0.10, 0.76), (0.0, 0.76)], 32)      # the hub
            for k in range(6):                                   # stiffening ribs welded on the plate
                a = TAU * k / 6 + 0.2
                c, sn = math.cos(a), math.sin(a)
                obox(METAL, (0.205 * c, 0.205 * sn, 0.708), (0.565 * c, 0.565 * sn, 0.708), 0.022, 0.018, (0, 0, 1))
            for k in range(10):
                a = TAU * k / 10
                bolt((0.135 * math.cos(a), 0.135 * math.sin(a), 0.745), (0, 0, 1), 0.013, 0.011)
            for k in range(12):
                a = TAU * (k + 0.5) / 12 + 0.2
                bolt((0.535 * math.cos(a), 0.535 * math.sin(a), 0.70), (0, 0, 1), 0.012, 0.008)
            # dirt bands and a drain plug: nothing on the plate repeats, so the spin is seen
            for a0, a1, r0, r1 in ((0.45, 1.10, 0.30, 0.50), (3.55, 4.05, 0.40, 0.555), (5.35, 5.60, 0.24, 0.36)):
                n = 6
                for i in range(n):
                    b0 = a0 + (a1 - a0) * i / n; b1 = a0 + (a1 - a0) * (i + 1) / n
                    quad(CARBON, (r0 * math.cos(b0), r0 * math.sin(b0), 0.7012), (r1 * math.cos(b0), r1 * math.sin(b0), 0.7012),
                         (r1 * math.cos(b1), r1 * math.sin(b1), 0.7012), (r0 * math.cos(b1), r0 * math.sin(b1), 0.7012), [(0, 0, 1)] * 4)
            cyl(METAL, (0.40 * math.cos(2.0), 0.40 * math.sin(2.0), 0.70), (0.40 * math.cos(2.0), 0.40 * math.sin(2.0), 0.716), 0.032, 8, (False, True))
            cyl(DARK, (0.33 * math.cos(2.9), 0.33 * math.sin(2.9), 0.70), (0.33 * math.cos(2.9), 0.33 * math.sin(2.9), 0.703), 0.045, 12, (False, True))


# ================================================================== lamps
def headlamp(pos, r, depth=0.04):
    """A round work/head lamp looking forward (+Y): bright rim, reflector bowl (s_light_lens), bulb (s_light)."""
    with xf(T(*pos) @ RX(rad(-90.0))):
        lathe(DARK, [(r * 1.22, -0.05), (r * 1.22, depth * 0.8)], 20)
        lathe(CHROME, [(r * 1.22, depth * 0.8), (r, depth)], 20)
        lathe('s_light_lens', [(r, depth), (r * 0.80, depth * 0.62), (r * 0.52, depth * 0.34), (r * 0.27, depth * 0.2)], 20)
        lathe('s_light', [(r * 0.27, depth * 0.2), (r * 0.27, depth * 0.62), (r * 0.20, depth * 0.86), (r * 0.10, depth * 0.95), (0.0, depth)], 16)


def lamp(pos, r, g_lens, front=True, depth=0.02):
    with xf(T(*pos) @ RX(rad(-90.0 if front else 90.0))):
        lathe(DARK, [(r * 1.25, 0.0), (r * 1.25, depth * 0.8), (r, depth)], 14)
        lathe(g_lens, [(r, depth), (r * 0.86, depth + r * 0.20), (r * 0.5, depth + r * 0.32), (0.0, depth + r * 0.36)], 14)


def tail_cluster(x0, x1, y, z0, z1):
    """A rear lamp cluster on a face at y, looking back (-Y): dark housing, tail (s_light_red) inside,
    indicator (s_light_amber) outside."""
    cbox(DARK, (x0, y - 0.014, z0), (x1, y + 0.004, z1), 0.004)
    w = x1 - x0 - 0.012
    x = x0 + 0.006
    for g, f in (('s_light_red', 0.58), ('s_light_amber', 0.42)):
        cbox(g, (x + 0.003, y - 0.022, z0 + 0.008), (x + w * f - 0.003, y - 0.006, z1 - 0.008), 0.004)
        x += w * f


# ================================================================== the yoke round a drum
def yoke():
    """The frame round the FRONT drum (axle at Y = +AXY); the rear one is this mirrored in Y."""
    for m in (IDN, MIR):
        with xf(m):
            with xf(PX):                                  # the side plate that carries the drum
                prism(PAINT, [(0.66, 1.30), (2.20, 1.30), (2.20, 0.98), (1.88, 0.40), (1.02, 0.40), (0.66, 0.98)], 0.775, 0.86, 0.012)
                prism(DARK, [(0.70, 1.26), (2.16, 1.26), (2.16, 1.21), (0.70, 1.21)], 0.858, 0.866, 0.003)     # a dark stripe
            cyl(CARBON, (0.755, AXY, DR), (0.776, AXY, DR), 0.11, 20, False)            # the drive hub between drum and plate
            with xf(T(0.86, AXY, DR) @ PX):
                lathe(DARK, [(0.20, 0.0), (0.20, 0.006), (0.13, 0.006), (0.12, 0.015), (0.0, 0.015)], 24)       # the motor's cover
            for k in range(10):
                a = TAU * k / 10
                bolt((0.866, AXY + 0.165 * math.cos(a), DR + 0.165 * math.sin(a)), (1, 0, 0), 0.012, 0.008)
            for k in range(4):                            # the rubber buffers' bolts in the plate
                a = TAU * (k + 0.5) / 4
                cyl(RUBBER, (0.86, AXY + 0.33 * math.cos(a), DR + 0.02 + 0.30 * abs(math.sin(a)) * (1 if math.sin(a) > 0 else -0.45)),
                    (0.868, AXY + 0.33 * math.cos(a), DR + 0.02 + 0.30 * abs(math.sin(a)) * (1 if math.sin(a) > 0 else -0.45)), 0.04, 12, (False, True))
            bolts((0.86, 0.74, 1.10), (0.86, 2.14, 1.10), 9, (1, 0, 0), 0.010, 0.006)
            # a tie-down ring on the front beam
            pipe(METAL, [(0.52 + 0.045 * math.cos(TAU * i / 12), 2.212, 0.80 + 0.045 * math.sin(TAU * i / 12)) for i in range(12)], 0.010, 6, closed=True)
            cbox(DARK, (0.47, 2.195, 0.83), (0.57, 2.21, 0.87), 0.003)
    cbox(PAINT, (-0.775, 2.07, 0.62), (0.775, 2.20, 1.30), 0.015)          # the beam in front of the drum
    cbox(PAINT, (-0.775, 0.66, 0.62), (0.775, 0.80, 1.30), 0.015)          # the beam behind it
    bolts((-0.70, 2.20, 1.22), (0.70, 2.20, 1.22), 10, (0, 1, 0), 0.010, 0.006)
    bolts((-0.70, 2.20, 0.70), (0.70, 2.20, 0.70), 10, (0, 1, 0), 0.010, 0.006)
    cbox(DARK, (-0.30, 2.196, 0.86), (0.30, 2.206, 1.08), 0.004)            # a plain plate (no lettering)
    cbox(PAINT, (-0.80, 0.62, 1.24), (0.80, 2.20, 1.30), 0.012)            # the deck over the drum
    # scrapers: a holder bar across, a rubber blade on the drum - before and behind the top
    for a in (38.0, 142.0):
        with xf(T(0, AXY, DR) @ RX(rad(a))):
            box(RUBBER, (-0.74, DR + 0.003, -0.006), (0.74, DR + 0.10, 0.006))
            cbox(DARK, (-0.775, DR + 0.085, -0.028), (0.775, DR + 0.145, 0.028), 0.006)
            bolts((-0.70, DR + 0.115, 0.028), (0.70, DR + 0.115, 0.028), 8, (0, 0, 1), 0.009, 0.006)
            for sx in (-0.5, 0.0, 0.5):                   # the springs' arms up to the deck
                obox(DARK, (sx, DR + 0.14, 0.0), (sx, DR + 0.14 + 0.16, -0.10 if a < 90 else 0.10), 0.03, 0.012)
    # the spray bar with its nozzles
    with xf(T(0, AXY, DR) @ RX(rad(66.0))):
        cyl(CHROME, (-0.76, DR + 0.075, 0), (0.76, DR + 0.075, 0), 0.012, 8)
        for i in range(6):
            x = -0.60 + 1.20 * i / 5
            cyl(METAL, (x, DR + 0.075, 0), (x, DR + 0.035, 0), 0.010, 6, True, 0.006)


def grille_x(y0, y1, z0, z1, n):
    """Louvres on the +x side face at x = 0.80."""
    cbox(DARK, (0.790, y0, z0), (0.806, y1, z1), 0.004)
    for i in range(n):
        z = z0 + 0.012 + (z1 - z0 - 0.024) * (i + 0.5) / n
        cbox(PAINT, (0.803, y0 + 0.012, z - 0.008), (0.817, y1 - 0.012, z + 0.008), 0.003)


def studs(x0, x1, y0, y1, z, step=0.085):
    """Tread-plate studs on a floor."""
    nx = int((x1 - x0) / step); ny = int((y1 - y0) / step)
    for i in range(nx):
        for j in range(ny):
            x = x0 + (x1 - x0) * (i + 0.5) / nx; y = y0 + (y1 - y0) * (j + 0.5) / ny
            if (i + j) % 2: box(METAL, (x - 0.020, y - 0.005, z), (x + 0.020, y + 0.005, z + 0.004), '-z')
            else: box(METAL, (x - 0.005, y - 0.020, z), (x + 0.005, y + 0.020, z + 0.004), '-z')


# ================================================================== the front half
def build_front():
    yoke()
    # the water tank behind the bonnet, strapped down
    cbox(METAL, (-0.77, 0.63, 1.30), (0.77, 1.12, 1.80), 0.06)
    for x in (-0.42, 0.42):
        cbox(DARK, (x - 0.025, 0.622, 1.30), (x + 0.025, 1.128, 1.808), 0.065)
    cyl(DARK, (0.0, 0.87, 1.79), (0.0, 0.87, 1.835), 0.085, 16)                         # the filler cap
    cyl(DARK, (0.0, 0.87, 1.835), (0.0, 0.87, 1.845), 0.06, 16)
    pipe(CHROME, [(-0.785, 0.80, 1.36), (-0.785, 0.80, 1.72)], 0.010, 6)               # the level tube
    for z in (1.36, 1.72): cbox(DARK, (-0.80, 0.785, z - 0.015), (-0.765, 0.815, z + 0.015), 0.004)
    # the bonnet (pump, filters, the drum's drive)
    with xf(PX):
        prism(PAINT, [(1.14, 1.29), (2.20, 1.29), (2.20, 1.52), (2.05, 1.66), (1.14, 1.76)], -0.80, 0.80, 0.03)
    for m in (IDN, MIR):
        with xf(m):
            grille_x(1.30, 1.90, 1.36, 1.56, 5)
            pipe(DARK, fillet([(0.60, 1.30, 1.745), (0.60, 1.30, 1.80), (0.60, 1.80, 1.75), (0.60, 1.80, 1.69)], 0.03, 3), 0.012, 6)      # grab handle
            cbox(DARK, (0.24, 0.06, 0.70), (0.40, 0.20, 0.86), 0.01)                    # the steering ram's eye
            bolts((0.80, 1.20, 1.33), (0.80, 2.14, 1.33), 6, (1, 0, 0), 0.009, 0.006)
    for p in HEAD:
        headlamp(p, 0.075, 0.035)
        s = 1 if p[0] > 0 else -1
        lamp((p[0] + s * 0.16, 2.20, 1.40), 0.03, 's_light_amber', True, 0.015)
    cbox(DARK, (-0.36, 2.196, 1.34), (0.36, 2.206, 1.47), 0.004)                         # the front panel between the lamps
    for i in range(5):
        z = 1.36 + 0.022 * i
        cbox(PAINT, (-0.34, 2.203, z - 0.006), (0.34, 2.214, z + 0.006), 0.002)
    # the neck to the pivot and the hinge
    cbox(PAINT, (-0.24, 0.12, 0.55), (0.24, 0.70, 1.06), 0.02)
    for z0, z1 in ((0.62, 0.70), (0.90, 0.98)):
        cbox(DARK, (-0.16, -0.02, z0), (0.16, 0.14, z1), 0.01)
        cyl(DARK, (0, 0, z0), (0, 0, z1), 0.13, 20)
    cyl(METAL, (0, 0, 0.47), (0, 0, 1.13), 0.05, 14)                                     # the pin
    cyl(METAL, (0, 0, 1.13), (0, 0, 1.145), 0.07, 6)
    for x in (-0.12, 0.12):                                                            # hoses from the neck up to the tank deck
        pipe(RUBBER, fillet([(x, 0.30, 1.05), (x, 0.30, 1.16), (x * 1.6, 0.52, 1.20), (x * 1.6, 0.64, 1.26)], 0.05, 3), 0.016, 6)


# ================================================================== the rear half
def build_rear():
    with xf(MIRY): yoke()
    # the engine cover
    with xf(PX):
        prism(PAINT, [(-0.80, 1.29), (-2.20, 1.29), (-2.20, 1.56), (-2.03, 1.74), (-0.80, 1.82)], -0.80, 0.80, 0.03)
    for m in (IDN, MIR):
        with xf(m):
            grille_x(-1.95, -1.00, 1.36, 1.62, 7)
            tail_cluster(0.50, 0.74, -2.20, 1.36, 1.47)
            pipe(DARK, fillet([(0.62, -1.05, 1.80), (0.62, -1.05, 1.86), (0.62, -1.45, 1.835), (0.62, -1.45, 1.775)], 0.03, 3), 0.012, 6)
            cbox(DARK, (0.30, -0.83, 1.70), (0.36, -0.79, 1.80), 0.005)                 # the cover's hinges
            bolts((0.80, -0.90, 1.33), (0.80, -2.14, 1.33), 8, (1, 0, 0), 0.009, 0.006)
    cbox(DARK, (-0.42, -2.206, 1.33), (0.42, -2.196, 1.52), 0.004)                       # the radiator grille at the back
    for i in range(7):
        z = 1.35 + 0.025 * i
        cbox(PAINT, (-0.40, -2.215, z - 0.007), (0.40, -2.203, z + 0.007), 0.002)
    # exhaust stack with a heat shield, air cleaner, fuel cap
    pipe(CARBON, fillet([(0.50, -1.72, 1.70), (0.50, -1.72, 2.42), (0.50, -1.92, 2.52)], 0.07, 4), 0.040, 12)
    cyl(METAL, (0.50, -1.72, 1.82), (0.50, -1.72, 2.22), 0.058, 12, True)
    for i in range(5): cyl(DARK, (0.50, -1.72, 1.86 + 0.08 * i), (0.50, -1.72, 1.875 + 0.08 * i), 0.0605, 12, False)
    cyl(DARK, (-0.45, -1.55, 1.74), (-0.45, -1.55, 1.92), 0.045, 12)
    with xf(T(-0.45, -1.55, 1.92)):
        lathe(DARK, [(0.045, 0.0), (0.10, 0.01), (0.10, 0.07), (0.07, 0.10), (0.0, 0.105)], 16)
    cyl(DARK, (0.0, -1.95, 1.74), (0.0, -1.95, 1.775), 0.05, 12)
    # the chassis under the platform, the hinge's lugs, the steering rams
    cbox(PAINT, (-0.42, -0.80, 0.50), (0.42, -0.14, 1.10), 0.02)
    for z0, z1 in ((0.52, 0.60), (0.74, 0.86), (1.00, 1.08)):
        cbox(DARK, (-0.18, -0.30, z0), (0.18, 0.0, z1), 0.01)
        cyl(DARK, (0, 0, z0), (0, 0, z1), 0.14, 20)
    for sx in (-1, 1):
        cyl(CARBON, (sx * 0.33, -0.58, 0.78), (sx * 0.33, -0.14, 0.78), 0.045, 12)
        cyl(CHROME, (sx * 0.33, -0.14, 0.78), (sx * 0.33, 0.02, 0.78), 0.022, 10)
        cbox(DARK, (sx * 0.33 - 0.06, -0.66, 0.70), (sx * 0.33 + 0.06, -0.56, 0.86), 0.01)
        pipe(RUBBER, fillet([(sx * 0.30, -0.50, 0.82), (sx * 0.30, -0.50, 0.95), (sx * 0.20, -0.25, 0.97), (sx * 0.20, -0.16, 0.90)], 0.05, 3), 0.014, 6)
    # the platform: floor, tanks under it, steps on both sides
    cbox(DARK, (-0.80, -0.80, 1.08), (0.80, 0.20, FLOOR), 0.008)
    studs(-0.76, 0.76, -0.24, 0.12, FLOOR)
    studs(-0.76, -0.50, -0.76, -0.24, FLOOR)
    cbox(PAINT, (-0.79, -0.80, 0.60), (-0.44, -0.47, 1.08), 0.02)                        # hydraulic oil
    cbox(DARK, (0.44, -0.80, 0.60), (0.79, -0.47, 1.08), 0.03)                           # fuel
    cyl(METAL, (0.80, -0.63, 0.98), (0.80, -0.63, 0.98) , 0.04, 10)
    cyl(METAL, (0.785, -0.63, 0.98), (0.815, -0.63, 0.98), 0.04, 10)                     # the fuel cap
    pipe(CHROME, [(-0.795, -0.63, 0.72), (-0.795, -0.63, 0.98)], 0.010, 6)              # oil level glass
    for m in (IDN, MIR):
        with xf(m):
            for z in (0.50, 0.80):
                cbox(DARK, (0.45, -0.42, z), (0.86, 0.02, z + 0.035), 0.006)
                studs(0.47, 0.84, -0.40, 0.0, z + 0.035, 0.075)
            cbox(PAINT, (0.82, -0.455, 0.50), (0.86, -0.415, 1.09), 0.006)
            cbox(PAINT, (0.82, 0.015, 0.50), (0.86, 0.055, 1.09), 0.006)
            # the side guard beside the seat and the grab rail at the entry
            pipe(DARK, fillet([(0.78, -0.66, FLOOR), (0.78, -0.66, 1.74), (0.78, -0.30, 1.74), (0.78, -0.30, FLOOR)], 0.07, 4), 0.017, 8)
            pipe(DARK, [(0.78, -0.66, 1.45), (0.78, -0.30, 1.45)], 0.013, 6)
            pipe(DARK, fillet([(0.74, 0.17, 1.50), (0.74, 0.11, 1.60), (0.74, 0.11, 2.00), (0.74, 0.17, 2.08)], 0.04, 3), 0.015, 8)
            # the canopy's front stay
            pipe(DARK, [(0.77, 0.17, 1.50), (0.77, 0.27, 2.825)], 0.022, 8)
            cbox(DARK, (0.72, 0.12, 1.50), (0.80, 0.22, 1.515), 0.004)
            # work lamps under the canopy's front edge
            cbox(DARK, (0.46, 0.24, 2.72), (0.64, 0.31, 2.82), 0.01)
            quad('s_light', (0.475, 0.3105, 2.735), (0.625, 0.3105, 2.735), (0.625, 0.3105, 2.805), (0.475, 0.3105, 2.805), [(0, 1, 0)] * 4)
    # the kick panel in front, a rail on it
    cbox(PAINT, (-0.80, 0.14, FLOOR - 0.02), (0.80, 0.20, 1.50), 0.012)
    pipe(DARK, fillet([(-0.60, 0.17, 1.50), (-0.60, 0.17, 1.58), (0.60, 0.17, 1.58), (0.60, 0.17, 1.50)], 0.04, 3), 0.014, 8)
    # the console and the steering column
    with xf(PX):
        prism(DARK, [(-0.06, FLOOR), (0.14, FLOOR), (0.14, 1.78), (0.06, 1.84), (-0.10, 1.76)], -0.20, 0.20, 0.012)
    for i, x in enumerate((-0.12, 0.0, 0.12)):                                            # three round gauges on the sloping face
        with xf(T(x, -0.02, 1.80) @ RX(rad(63.0))):
            lathe(CHROME, [(0.042, 0.0), (0.042, 0.010), (0.034, 0.012)], 14)
            lathe(CARBON, [(0.034, 0.006), (0.0, 0.006)], 14)
            a = rad(200.0 - 70.0 * i)
            obox(CHROME, (0, 0, 0.0075), (0.028 * math.cos(a), 0.028 * math.sin(a), 0.0075), 0.004, 0.0015)
    for i in range(4):
        cbox('s_light_amber' if i == 0 else METAL, (-0.15 + 0.10 * i - 0.015, -0.064, 1.69), (-0.15 + 0.10 * i + 0.015, -0.050, 1.72), 0.003)
    ax = Vector((0.0, -math.sin(rad(WHEEL_TILT)), math.cos(rad(WHEEL_TILT))))
    hub = Vector(WHEEL_HUB)
    cyl(DARK, hub - ax * 0.22, hub - ax * 0.03, 0.032, 12)
    with xf(T(*WHEEL_HUB) @ RX(rad(WHEEL_TILT))):
        pipe(RUBBER, [(WHEEL_R * math.cos(TAU * i / 32), WHEEL_R * math.sin(TAU * i / 32), 0.0) for i in range(32)], 0.016, 8, closed=True)
        for a in (90.0, 210.0, 330.0):
            c, s = math.cos(rad(a)), math.sin(rad(a))
            obox(CHROME, (0.035 * c, 0.035 * s, -0.035), (0.180 * c, 0.180 * s, -0.003), 0.026, 0.008, (0, 0, 1))
        lathe(DARK, [(0.0, -0.06), (0.03, -0.06), (0.05, -0.045), (0.05, -0.02), (0.035, -0.008), (0.0, -0.004)], 16)
        cyl(DARK, (-0.165, 0.094, 0.012), (-0.165, 0.094, 0.075), 0.018, 10)             # the spinner knob
    # the seat on its pedestal
    cbox(DARK, (-0.17, -0.64, FLOOR), (0.17, -0.30, 1.50), 0.015)
    cbox(CARBON, (-0.22, -0.69, 1.48), (0.22, -0.25, 1.52), 0.008)
    cbox(SEAT, (-0.24, -0.70, 1.52), (0.24, -0.22, 1.62), 0.035)
    for x in (-0.19, 0.19): cbox(SEAT, (x - 0.05, -0.68, 1.60), (x + 0.05, -0.24, 1.655), 0.02)
    with xf(T(0, -0.68, 1.60) @ RX(rad(8.0))):
        cbox(SEAT, (-0.23, -0.05, 0.0), (0.23, 0.05, 0.56), 0.035)
        for x in (-0.19, 0.19): cbox(SEAT, (x - 0.045, 0.02, 0.04), (x + 0.045, 0.085, 0.50), 0.02)
        cbox(CARBON, (-0.24, -0.065, 0.0), (0.24, -0.045, 0.50), 0.008)
    for sx in (-1, 1):
        cbox(CARBON, (sx * 0.30 - 0.03, -0.66, 1.80), (sx * 0.30 + 0.03, -0.34, 1.84), 0.012)
        obox(DARK, (sx * 0.30, -0.64, 1.55), (sx * 0.30, -0.64, 1.80), 0.02, 0.03, (0, 1, 0))
        obox(DARK, (sx * 0.24, -0.64, 1.55), (sx * 0.31, -0.64, 1.55), 0.03, 0.02)
    # the lever console on the right, the brake lever on the left
    cbox(DARK, (0.36, -0.62, FLOOR), (0.52, -0.26, 1.70), 0.012)
    for y, h, tilt in ((-0.34, 0.24, 0.06), (-0.46, 0.17, -0.03), (-0.56, 0.12, 0.0)):
        cyl(CHROME, (0.44, y, 1.70), (0.44, y + tilt, 1.70 + h), 0.011, 8)
        ball(DARK, (0.44, y + tilt, 1.70 + h + 0.02), 0.030, 10, 6)
        cbox(CARBON, (0.415, y - 0.03, 1.70), (0.465, y + 0.03, 1.706), 0.002)
    cyl(CHROME, (-0.40, -0.30, FLOOR), (-0.40, -0.22, 1.56), 0.012, 8)
    cyl(RUBBER, (-0.40, -0.222, 1.55), (-0.40, -0.204, 1.67), 0.020, 10)
    for x in (-0.20, 0.20):                                                               # two pedals / foot rests
        with xf(T(x, 0.02, FLOOR) @ RX(rad(35.0))):
            cbox(CARBON, (-0.05, -0.10, 0.0), (0.05, 0.02, 0.012), 0.004)
    # the roll-over frame: one heavy hoop behind the seat, the canopy on it
    path = [(-0.70, FLOOR), (-0.70, 2.60), (-0.58, 2.72), (0.58, 2.72), (0.70, 2.60), (0.70, FLOOR)]
    with xf(PY):
        prism(DARK, thick(path, 0.10), -0.80, -0.68, 0.012)
    for sx in (-1, 1):
        cbox(DARK, (sx * 0.75 - 0.10, -0.84, FLOOR), (sx * 0.75 + 0.07, -0.64, FLOOR + 0.02), 0.004)
        for dx in (-0.075, 0.045):
            for y in (-0.66, -0.82):
                bolt((sx * 0.75 + dx, y, FLOOR + 0.02), (0, 0, 1), 0.012, 0.009)
        obox(DARK, (sx * 0.75, -0.68, 2.45), (sx * 0.75, -0.40, 2.82), 0.05, 0.05, (0, 0, 1))      # gussets up to the roof
    cbox(DARK, (-0.80, -0.80, 2.20), (0.80, -0.786, 2.36), 0.004)                         # a plain plate on the hoop (no lettering)
    cbox(PAINT, (-0.84, -0.96, 2.82), (0.84, 0.36, 2.90), 0.03)
    cbox(DARK, (-0.80, -0.92, 2.805), (0.80, 0.32, 2.822), 0.006)
    for y in (-0.45, -0.05):
        cbox(DARK, (-0.78, y - 0.02, 2.78), (0.78, y + 0.02, 2.81), 0.004)
    # the beacon
    with xf(T(*BEACON)):
        lathe(DARK, [(0.080, 0.0), (0.080, 0.030), (0.066, 0.036)], 20)
        lathe('s_beacon', [(0.066, 0.036), (0.066, 0.125), (0.056, 0.150), (0.030, 0.165), (0.0, 0.168)], 20)
        for z in (0.06, 0.085, 0.11):
            lathe('s_beacon', [(0.0675, z - 0.006), (0.0695, z), (0.0675, z + 0.006)], 20)


# ================================================================== the props
def cone():
    """A traffic cone, 0.75 high, on a square rubber base of 0.38; origin = the base's centre on the ground."""
    cbox('c_base', (-0.19, -0.19, 0.0), (0.19, 0.19, 0.03), 0.012)
    lathe('c_base', [(0.168, 0.030), (0.160, 0.045)], 20)
    R0, R1, Z0, Z1 = 0.150, 0.030, 0.045, 0.735
    def rr(z): return R0 + (R1 - R0) * (z - Z0) / (Z1 - Z0)
    lathe('c_orange', [(0.160, 0.045), (R0, 0.050)], 20)
    for g, a, b in (('c_orange', 0.050, 0.30), ('c_white', 0.30, 0.42), ('c_orange', 0.42, 0.50), ('c_white', 0.50, 0.58), ('c_orange', 0.58, Z1)):
        lathe(g, [(rr(a), a), (rr(b), b)], 20, uref=0.15, sharp=2.0)
    lathe('c_orange', [(R1, Z1), (R1 - 0.008, 0.747), (0.012, 0.750), (0.0, 0.750)], 20)


def tri_outline(side, z0=0.0, k=1.0):
    h = side * math.sqrt(3.0) / 2.0; cz = z0 + h / 3.0
    return [(-side / 2 * k, cz + (z0 - cz) * k), (side / 2 * k, cz + (z0 - cz) * k), (0.0, cz + (z0 + h - cz) * k)]


def sign_face(z0):
    """The warning plate in the local (x, z) plane, its face toward +y: a red-bordered white triangle with a
    black exclamation mark."""
    S = 0.80
    with xf(PY):
        prism('s_metal', tri_outline(S, z0), -0.004, 0.0)
    def flat(g, pts, y):
        for a, b, c in tessellate_polygon([[Vector((p[0], p[1], 0.0)) for p in pts]]):
            tri(g, ((pts[a][0], y, pts[a][1]), (pts[b][0], y, pts[b][1]), (pts[c][0], y, pts[c][1])), [(0, 1, 0)] * 3)
    flat('c_red', tri_outline(S, z0, 0.985), 0.0010)
    flat('c_white', tri_outline(S, z0, 0.70), 0.0020)
    cz = z0 + S * math.sqrt(3.0) / 6.0
    flat('c_black', [(-0.022, cz - 0.045), (0.022, cz - 0.045), (0.034, cz + 0.19), (-0.034, cz + 0.19)], 0.0030)
    flat('c_black', [(0.030 * math.cos(TAU * i / 10), cz - 0.105 + 0.030 * math.sin(TAU * i / 10)) for i in range(10)], 0.0030)
    for i, (x, z) in enumerate(tri_outline(S, z0, 0.90)):
        bolt((x, 0.002, z), (0, 1, 0), 0.008, 0.004, 's_metal')


def signboard(fold=False):
    """A temporary warning sign on an A-frame stand, 1.3 high; the face looks toward +Y (the engine's -z)."""
    tilt = 0.0 if fold else rad(10.0)
    with xf((IDN if fold else T(0, 0.24, 0.008)) @ RX(tilt)):
        sign_face(0.52)
        for sx in (-1, 1):
            obox('s_metal', (sx * 0.30, -0.016, 0.0), (sx * 0.30, -0.016, 1.30), 0.03, 0.022, (0, 1, 0))
            cbox('c_black', (sx * 0.30 - 0.022, -0.035, -0.002), (sx * 0.30 + 0.022, 0.003, 0.03), 0.004)
        for z in (0.30, 0.50, 1.285):
            obox('s_metal', (-0.30, -0.016, z), (0.30, -0.016, z), 0.03, 0.022, (0, 1, 0))
    top = Vector((0.0, 0.24 - 1.28 * math.sin(tilt), 1.28 * math.cos(tilt)))
    if fold:
        for sx in (-1, 1):
            obox('s_metal', (sx * 0.265, -0.040, 0.03), (sx * 0.265, -0.040, 1.28), 0.03, 0.022, (0, 1, 0))
        obox('s_metal', (-0.265, -0.040, 0.30), (0.265, -0.040, 0.30), 0.03, 0.022, (0, 1, 0))
    else:
        for sx in (-1, 1):
            obox('s_metal', (sx * 0.265, -0.30, 0.0), (sx * 0.265, top.y - 0.02, top.z), 0.03, 0.022, (0, 1, 0))
            cbox('c_black', (sx * 0.265 - 0.022, -0.325, 0.0), (sx * 0.265 + 0.022, -0.285, 0.03), 0.004)
            obox('s_metal', (sx * 0.282, 0.24 - 0.40 * math.sin(tilt), 0.40), (sx * 0.282, -0.215, 0.40), 0.004, 0.02)      # the stay
        obox('s_metal', (-0.265, -0.232, 0.30), (0.265, -0.232, 0.30), 0.03, 0.022, (0, 1, 0))
        cyl('s_metal', (-0.31, top.y - 0.012, top.z - 0.01), (0.31, top.y - 0.012, top.z - 0.01), 0.008, 6)       # the hinge pin


def rake():
    """An asphalt rake (lute): the handle along Blender -Y (engine +z), origin at mid handle, head at the far end."""
    cyl('w_wood', (0, 0.90, 0), (0, -0.84, 0), 0.016, 10)
    cyl('s_metal', (0, -0.80, 0), (0, -0.90, 0), 0.020, 10)
    box('s_metal', (-0.45, -0.906, -0.085), (0.45, -0.898, 0.02))
    for i in range(15):
        x = -0.42 + 0.06 * i
        prism_pts = ((x - 0.018, -0.085), (x + 0.018, -0.085), (x, -0.125))
        tri('s_metal', ((prism_pts[0][0], -0.906, prism_pts[0][1]), (prism_pts[1][0], -0.906, prism_pts[1][1]), (prism_pts[2][0], -0.906, prism_pts[2][1])), [(0, -1, 0)] * 3)
        tri('s_metal', ((prism_pts[0][0], -0.898, prism_pts[0][1]), (prism_pts[1][0], -0.898, prism_pts[1][1]), (prism_pts[2][0], -0.898, prism_pts[2][1])), [(0, 1, 0)] * 3)
    for sx in (-1, 1):
        obox('s_metal', (0, -0.62, 0), (sx * 0.30, -0.898, -0.02), 0.012, 0.012)


def shovel():
    """A shovel, 1.5 long: shaft along Blender -Y (engine +z), origin at mid shaft, blade at the far end."""
    cyl('w_wood', (0, 0.64, 0), (0, -0.40, 0), 0.018, 10)
    # the D grip
    pipe('s_metal', [(0, 0.63, 0), (0, 0.66, 0)], 0.021, 8)
    pipe('w_wood', [(-0.055, 0.745, 0), (0.055, 0.745, 0)], 0.016, 8)
    for sx in (-1, 1):
        pipe('s_metal', [(sx * 0.012, 0.66, 0), (sx * 0.06, 0.70, 0), (sx * 0.06, 0.75, 0)], 0.009, 6)
    # the socket and the dished blade
    cyl('s_metal', (0, -0.36, 0), (0, -0.50, -0.012), 0.021, 10, True, 0.015)
    NU, NV = 4, 5
    def P(i, j):
        u = -1.0 + 2.0 * i / NU; v = j / NV
        w = 0.125 * (1.0 if v < 0.55 else 1.0 - 0.85 * ((v - 0.55) / 0.45) ** 1.6) * (0.85 + 0.15 * min(1.0, v * 4.0))
        return (u * w, -0.45 - 0.30 * v, -0.012 - 0.03 * v + 0.035 * u * u * (1.0 - 0.5 * v) - 0.02)
    for j in range(NV):
        for i in range(NU):
            quad2('s_metal', P(i, j), P(i + 1, j), P(i + 1, j + 1), P(i, j + 1))


def conestack():
    """A pickup-bed load: 4 cones standing in a stack, 4 lying in a stack, two folded sign boards, a rake and
    two shovels laid flat. Origin: the load's centre bottom; inside 1.4 (x) by 1.8 (z) by 1.0 high."""
    for i in range(4):
        with xf(T(-0.45, 0.66, 0.062 * i)): cone()
    for i in range(4):
        with xf(T(-0.45, -0.87 + 0.062 * i, 0.19) @ RX(rad(-90.0))): cone()
    with xf(T(0.28, 0.62, 0.062) @ RX(rad(90.0))): signboard(True)
    with xf(T(0.26, 0.66, 0.125) @ RZ(rad(-3.0)) @ RX(rad(90.0))): signboard(True)
    with xf(T(0.20, 0.0, 0.155) @ RY(rad(180.0))): rake()
    with xf(T(0.44, -0.10, 0.165) @ RY(rad(180.0))): shovel()
    with xf(T(0.60, 0.10, 0.165) @ RZ(rad(180.0)) @ RY(rad(180.0))): shovel()


def beaconbar():
    """A roof light bar: 1.1 wide (x), 0.28 deep, 0.14 high; origin at the bottom centre."""
    cbox(DARK, (-0.55, -0.14, 0.0), (0.55, 0.14, 0.038), 0.012)
    cbox(DARK, (-0.03, -0.132, 0.03), (0.03, 0.132, 0.14), 0.012)
    for sx, g in ((-1, 's_beacon_l'), (1, 's_beacon_r')):
        x0, x1 = (0.03, 0.545) if sx > 0 else (-0.545, -0.03)
        with xf(PX):
            n = 8
            prof = [(-0.128, 0.038)] + [(-0.128 + 0.045 - 0.045 * math.cos(0.5 * math.pi * i / n), 0.095 + 0.045 * math.sin(0.5 * math.pi * i / n)) for i in range(n + 1)]
            prof += [(-p[0], p[1]) for p in reversed(prof)]
            prism(g, prof, x0, x1, 0.012, (sx < 0, sx > 0), (sx < 0, sx > 0))
        for i in range(5):                                                     # dark ribs between the lamp cells
            x = x0 + (x1 - x0) * (i + 1) / 6
            cbox(DARK, (x - 0.004, -0.131, 0.036), (x + 0.004, 0.131, 0.1415), 0.003)
        cbox(DARK, (sx * 0.40 - 0.05, -0.10, -0.0), (sx * 0.40 + 0.05, 0.10, 0.012), 0.003)


def patchheap():
    """A low lumpy heap of loose fill: a dome over a disc of radius 1 and height 1 (the engine scales it),
    top surface only, 28 x 9 rings as the engine's heap_mesh."""
    NA, NR = 28, 9
    rnd = random.Random(11)
    bumps = [(rnd.uniform(-0.75, 0.75), rnd.uniform(-0.75, 0.75), rnd.uniform(-0.16, 0.20), rnd.uniform(0.16, 0.34)) for _ in range(12)]
    jit = [[rnd.uniform(-1.0, 1.0) for _ in range(NA)] for _ in range(NR + 1)]
    def P(i, j):
        i %= NA
        a = TAU * i / NA; s = j / NR
        k = 1.0 + 0.09 * math.sin(a * 2.0 + 1.3) + 0.05 * math.sin(a * 3.0 + 4.1) + 0.03 * math.sin(a * 5.0 + 0.7)
        if 0 < j: k += 0.015 * jit[j][i] * s
        x, y = math.cos(a) * s * k * 0.86, math.sin(a) * s * k * 0.86
        lump = 0.08 * math.sin(a * 3.0 + s * 4.0) + 0.04 * math.sin(a * 5.0 - s * 7.0)
        h = (1.0 - s * s) ** 0.85 * (1.0 + lump * s) * 0.88
        edge = min(1.0, (1.0 - s) * 3.0)
        for bx, by, ba, br in bumps:
            d2 = (x - bx) ** 2 + (y - by) ** 2
            h += ba * math.exp(-d2 / (br * br)) * edge
        if 0 < j < NR: h += 0.030 * jit[j][(i + 5) % NA] * edge
        return Vector((x, y, max(0.0, h) if j < NR else 0.0))
    top = max(P(i, j).z for j in range(NR + 1) for i in range(NA))
    rmax = max(math.hypot(P(i, NR).x, P(i, NR).y) for i in range(NA))
    def Q(i, j):
        p = P(i, j); p.z /= top; p.x /= rmax; p.y /= rmax
        return p
    def Nn(i, j):
        if j == 0: return Vector((0, 0, 1))
        n = (Q(i + 1, j) - Q(i - 1, j)).cross(Q(i, min(j + 1, NR)) - Q(i, j - 1))
        if n.z < 0: n = -n
        return n.normalized() if n.length > 1e-9 else Vector((0, 0, 1))
    for j in range(NR):
        for i in range(NA):
            ps = [Q(i, j), Q(i + 1, j), Q(i + 1, j + 1), Q(i, j + 1)]
            ns = [Nn(i, j), Nn(i + 1, j), Nn(i + 1, j + 1), Nn(i, j + 1)]
            quad('w_fill', ps[0], ps[1], ps[2], ps[3], ns, [(p.x, p.y) for p in ps])


# ================================================================== build + write
build_drum(); DRUM = take()
build_front(); FRONT = take()
build_rear(); REAR = take()
cone(); CONE = take()
conestack(); STACK = take()
beaconbar(); BAR = take()
rake(); RAKE = take()
shovel(); SHOVEL = take()
signboard(); SIGN = take()
patchheap(); HEAP = take()

ALL = [('roller_front', FRONT), ('roller_rear', REAR), ('roller_drum', DRUM), ('cone', CONE), ('conestack', STACK), ('beaconbar', BAR),
       ('rake', RAKE), ('shovel', SHOVEL), ('signboard', SIGN), ('patchheap', HEAP)]
for name, g in ALL:
    write_mesh(name, g)
    lo, hi = bounds(g)
    print('WORKS   bounds (engine) min %s max %s' % (E((lo.x, hi.y, lo.z)), E((hi.x, lo.y, hi.z))))
print('WORKS roller in all (two drums): %d triangles' % (ntris(FRONT) + ntris(REAR) + 2 * ntris(DRUM)))

lo, hi = bounds(FRONT); lo, hi = bounds(REAR, IDN, lo, hi)
lo, hi = bounds(DRUM, T(0, AXY, DR), lo, hi); lo, hi = bounds(DRUM, T(0, -AXY, DR), lo, hi)
ax = Vector((0.0, -math.sin(rad(WHEEL_TILT)), math.cos(rad(WHEEL_TILT))))


def cb(name, part, x, y0, y1, z0, z1):          # a box given in Blender space (half width x, Y range, Z range)
    return {"name": name, "part": part, "center": E((0.0, 0.5 * (y0 + y1), 0.5 * (z0 + z1))),
            "half_extents": [round(x, 4), round(0.5 * (z1 - z0), 4), round(0.5 * abs(y1 - y0), 4)]}


INFO = {
    "comment": "engine frame: +y up, front = -z, +x = right; metres. roller_front.mesh and roller_rear.mesh share one origin: on the ground under the articulation pivot (the two halves turn about the vertical through it). roller_drum.mesh: axle along x through its origin",
    "drum_radius": DR,
    "drum_width": DW,
    "drum_mesh_axle_axis": [1, 0, 0],
    "axle_front": E((0.0, AXY, DR)),
    "axle_rear": E((0.0, -AXY, DR)),
    "pivot": [0.0, 0.0, 0.0],
    "pivot_axis": [0, 1, 0],
    "pivot_pin_y": [0.47, 1.145],
    "articulation_max_deg": 30.0,
    "length": round(hi.y - lo.y, 3), "width": round(hi.x - lo.x, 3), "height": round(hi.z, 3),
    "floor_y": FLOOR,
    "hip_operator": E(HIP),
    "seat_operator": E((HIP[0], HIP[1], HIP[2] + 0.52)),
    "seat_note": "in roller_rear's frame. hip_operator = the seated hip point (cushion top 0.10 under it); seat_operator = 0.52 above it, as seat_driver in the cars' car.json",
    "seat_back_deg": 8.0,
    "steering_hub": E(WHEEL_HUB),
    "steering_axis": [0.0, round(ax.z, 5), round(-ax.y, 5)],
    "steering_tilt_deg": WHEEL_TILT,
    "steering_radius": WHEEL_R,
    "steering_note": "the wheel is part of roller_rear.mesh (it does not turn)",
    "hand_left": E((-WHEEL_R, WHEEL_HUB[1], WHEEL_HUB[2])),
    "hand_right": E((WHEEL_R, WHEEL_HUB[1], WHEEL_HUB[2])),
    "lever_right": E((0.44, -0.28, 1.96)),
    "foot_left": E((-0.20, -0.02, FLOOR)),
    "foot_right": E((0.20, -0.02, FLOOR)),
    "beacon": E((BEACON[0], BEACON[1], BEACON[2] + 0.10)),
    "beacon_note": "the lens' middle, in roller_rear's frame; its group is s_beacon",
    "headlights": [E(p) for p in HEAD],
    "headlights_note": "in roller_front's frame; bulb group s_light, reflector s_light_lens, indicators s_light_amber",
    "work_lights": [E((-0.55, 0.31, 2.77)), E((0.55, 0.31, 2.77))],
    "tail_lights": [E(p) for p in TAIL],
    "tail_lights_note": "in roller_rear's frame; group s_light_red, indicators beside them s_light_amber",
    "exhaust_tip": E((0.50, -1.92, 2.52)),
    "exit_left": [-1.6, 0.0, 0.2],
    "exit_right": [1.6, 0.0, 0.2],
    "bounds_min": E((lo.x, hi.y, lo.z)),
    "bounds_max": E((hi.x, lo.y, hi.z)),
    "bounds_note": "of the whole machine standing straight, drums in place, beacon included",
    "collision_boxes": [
        cb("front_drum", "front", DW / 2, AXY - DR, AXY + DR, 0.0, 2 * DR),
        cb("front_frame", "front", HW - 0.015, 0.62, 2.20, 0.40, 1.80),
        cb("neck", "front", 0.24, 0.0, 0.70, 0.47, 1.14),
        cb("rear_drum", "rear", DW / 2, -AXY - DR, -AXY + DR, 0.0, 2 * DR),
        cb("engine", "rear", HW - 0.015, -2.20, -0.80, 0.40, 1.82),
        cb("platform", "rear", 0.86, -0.80, 0.20, 0.50, FLOOR),
        cb("station", "rear", 0.80, -0.80, 0.20, FLOOR, 2.20),
        cb("canopy", "rear", 0.84, -0.96, 0.36, 2.60, 2.90),
    ],
}
with open(os.path.join(OUT, 'roller.json'), 'w') as f:
    json.dump(INFO, f, indent=2)
    f.write('\n')
print('WORKS written to', OUT)


# ================================================================== preview renders
def preview():
    COLS = {'s_paint': (0.90, 0.60, 0.04), 's_paint_dark': (0.035, 0.035, 0.04), 's_carbon': (0.10, 0.10, 0.11), 's_metal': (0.72, 0.73, 0.74),
            'j_metal': (0.50, 0.51, 0.52), 's_tyre': (0.02, 0.02, 0.02), 's_seat': (0.16, 0.15, 0.14), 's_light': (1.0, 0.98, 0.88),
            's_light_lens': (0.86, 0.87, 0.90), 's_light_red': (0.85, 0.04, 0.03), 's_light_amber': (1.0, 0.55, 0.05),
            's_beacon': (1.0, 0.50, 0.02), 's_beacon_l': (1.0, 0.50, 0.02), 's_beacon_r': (1.0, 0.62, 0.10),
            'c_orange': (0.95, 0.30, 0.03), 'c_white': (0.92, 0.92, 0.90), 'c_base': (0.03, 0.03, 0.03), 'c_red': (0.80, 0.05, 0.04),
            'c_black': (0.02, 0.02, 0.02), 'w_wood': (0.62, 0.45, 0.25), 'w_fill': (0.10, 0.10, 0.10)}
    sc = bpy.context.scene
    mats = {}
    for g, c in COLS.items():
        m = bpy.data.materials.new('pv_' + g)
        m.diffuse_color = (c[0], c[1], c[2], 1.0)
        m.roughness = 0.3 if g in ('s_paint', 's_metal') else 0.7
        m.metallic = 0.6 if g == 's_metal' else 0.0
        mats[g] = m

    def add(name, groups, mat):
        for g, v in groups.items():
            me = bpy.data.meshes.new(name + '_' + g)
            me.from_pydata([tuple(p) for p, _, _ in v], [], [(i, i + 1, i + 2) for i in range(0, len(v), 3)])
            me.update()
            for p in me.polygons: p.use_smooth = True
            try: me.normals_split_custom_set_from_vertices([tuple(n) for _, n, _ in v])
            except Exception as e: print('WORKS preview: no custom normals', e)
            me.materials.append(mats[g])
            ob = bpy.data.objects.new(name + '_' + g, me)
            ob.matrix_world = mat
            sc.collection.objects.link(ob)

    def clear():
        for ob in list(bpy.data.objects):
            if ob.name not in ('ground', 'cam'): bpy.data.objects.remove(ob)

    gm = bpy.data.meshes.new('ground')
    gm.from_pydata([(-16, -16, 0), (16, -16, 0), (16, 16, 0), (-16, 16, 0)], [], [(0, 1, 2, 3)])
    gmat = bpy.data.materials.new('ground'); gmat.diffuse_color = (0.50, 0.50, 0.48, 1.0); gm.materials.append(gmat)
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

    def shot(name, pos, look, lens):
        cob.location = Vector(pos)
        cob.rotation_euler = (Vector(look) - Vector(pos)).to_track_quat('-Z', 'Y').to_euler()
        cam.lens = lens; cam.clip_start = 0.03; cam.clip_end = 200.0
        sc.render.filepath = os.path.join(OUT, 'preview_%s.png' % name)
        bpy.ops.render.render(write_still=True)
        print('WORKS preview', sc.render.filepath)

    only = os.environ.get('WORKS_VIEWS')
    def want(n): return not only or n in only.split(',')
    add('front', FRONT, IDN); add('rear', REAR, IDN)
    add('drumf', DRUM, T(0, AXY, DR)); add('drumr', DRUM, T(0, -AXY, DR) @ RX(rad(40.0)))
    if want('roller_front34'): shot('roller_front34', (4.6, 6.4, 3.1), (0.0, 0.0, 1.35), 40.0)
    if want('roller_rear34'): shot('roller_rear34', (-4.6, -6.6, 3.2), (0.0, 0.0, 1.35), 40.0)
    if want('roller_side'): shot('roller_side', (10.5, 0.0, 1.6), (0.0, 0.0, 1.45), 50.0)
    if want('roller_station'): shot('roller_station', (-1.9, 1.5, 2.9), (0.1, -0.35, 1.65), 35.0)
    clear()
    add('cone', CONE, T(-2.7, 0, 0)); add('stack', STACK, T(-1.3, -0.3, 0)); add('sign', SIGN, T(0.3, 0, 0))
    add('bar', BAR, T(1.6, 0.3, 0)); add('rake', RAKE, T(0.6, 1.6, 0.13) @ RZ(rad(90.0))); add('shovel', SHOVEL, T(0.6, 2.2, 0.06) @ RZ(rad(90.0)))
    add('heap', HEAP, T(3.3, -0.6, 0) @ Matrix.Diagonal((1.0, 1.0, 0.45, 1.0)))
    if want('props'): shot('props', (0.9, 6.6, 3.6), (0.4, 0.2, 0.3), 36.0)
    if want('props2'): shot('props2', (-3.6, 3.4, 2.2), (-1.3, -0.1, 0.35), 40.0)


if os.environ.get('WORKS_PREVIEW', '1') != '0':
    preview()
