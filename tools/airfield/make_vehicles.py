# Builds the airfield's vehicles and the parked aircraft's landing gear in Blender and exports them
# for the game:
#   "C:\Program Files\Blender Foundation\Blender 5.3\blender.exe" -b --python tools/airfield/make_vehicles.py
# Output (assets/airfield/):
#   vehicles.mesh  what is no car (2026-12-05: the tow bar), standing where it stands on the airfield, one
#                  block per material ("mesh <name> <triangles>", then position, normal, uv in metres per
#                  vertex) - in the airfield's own frame (tools/airfield/make_airfield.py: origin game (1200,
#                  66, -450), Blender X east, Y north).
#   vehicles.col   its colliders ("box", game space from the same origin), and "jetlift h": how
#                  far the parked aircraft stand up on their landing gear (vk_engine/airfield.cpp).
#   vehicles.spots where the drivable ones stand (2026-12-05, the owner: "drive all cars"): each a car folder
#                  of its own - assets/crashtender, assets/refueller, assets/tug (body.mesh, wheel.mesh,
#                  wheel_rear.mesh, steering.mesh, car.json in the cars' frame: export_car below) - loaded as
#                  players' cars by vk_engine/jeep.cpp init_jeep "THE AIRFIELD'S VEHICLES".
#
# What is here (all invented; no badges, logos or real names):
#   * an airport crash tender - 6x6, a four-door crew cab with seats, dash and steering wheel, a
#     roof turret and a bumper turret, roller-shutter lockers (one open: hose, extinguishers,
#     breathing sets), a rear pump bay with two hose reels, ladders, a light bar, beacons, work
#     lights, reflective striping, rear chevrons, lettering;
#   * two aviation refuellers - 6x4 cab-over tractor units with an elliptical tank, catwalk with
#     rails, manlids, a rear pump cabinet with a hose reel, placards, extinguishers;
#   * an aircraft tow tractor with its tow bar;
#   * landing gear for the four parked aircraft (the patrol aircraft's own model has none): nose
#     and main legs with oleos, torque links, wheels, gear doors, wheel chocks, a boarding ladder.
# The cargo trucks are the game's own truck model (assets/truck), players' cars placed by the engine
# (their spots are written here).
#
# The ground: every vehicle stands on the paving, whose top is PAVE (4 cm) over the terrace level
# (engine/airfield.h kPaveTop; the terrace is level east of game x 1000, where all of them stand).
# A wheel's lowest point is put exactly there.
#
# Helpers: the primitives of tools/truck/make_truck.py (transform stack, lathe, prism, pipe ...).
import bpy, math, os, json
from mathutils import Vector, Matrix
from mathutils.geometry import tessellate_polygon

bpy.ops.wm.read_factory_settings(use_empty=True)
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, 'assets', 'airfield')
PKG = os.path.join(ROOT, 'assets', 'places', 'airfield')      # (vehicles.mesh / .col are the place package's)
os.makedirs(OUT, exist_ok=True)
TAU = 2.0 * math.pi

# ---- the primitives (copied from tools/truck/make_truck.py) ----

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



# ================================================================== materials
RED, RED_D, YEL, WHITE, BLACK = 'v_red', 'v_red_d', 'v_yellow', 'v_white', 'v_black'
OLIVE, OLIVE_D, SAND = 'v_olive', 'v_olive_d', 'v_sand'
CHROME, METAL, ALU, GLASS = 'v_chrome', 'v_metal', 'v_alu', 'v_glass'
TYRE, RIM, HUB, DASH, SEAT, GAUGE = 'v_tyre', 'v_rim', 'v_hub', 'v_dash', 'v_seat', 'v_gauge'
L_W, L_R, L_B, L_A = 'v_light', 'v_light_r', 'v_light_b', 'v_light_a'
HOSE, ORANGE, RUBBER = 'v_hose', 'v_orange', 'v_rubber'
BEACON_R = 'v_beacon_r'        # (2026-12-05: the light bar's red - not a tail lamp of the drivable car)
PAVE = 0.04
COLS = []                   # (lo, hi) in the airfield's Blender space


def lamp(pos, r, g_lens, front=True, depth=0.03, rim=CHROME):
    with xf(T(*pos) @ RX(math.radians(-90.0 if front else 90.0))):
        lathe(rim, [(r * 1.18, 0.0), (r * 1.18, depth * 0.8), (r, depth)], 20)
        lathe(g_lens, [(r, depth), (r * 0.86, depth + r * 0.20), (r * 0.5, depth + r * 0.32), (0.0, depth + r * 0.36)], 20)


def gauge(x, y, z, r):
    with xf(T(x, y, z) @ RX(math.radians(90.0))):
        lathe(CHROME, [(r + 0.009, 0.0), (r + 0.009, 0.010), (r, 0.012)], 16)
        lathe(GAUGE, [(r, 0.006), (0.0, 0.006)], 16)
        obox(DASH, (0, 0, 0.0075), (r * 0.8 * 0.7, r * 0.8 * 0.7, 0.0075), r * 0.07, 0.0015)


def text(g, body, size, frame, depth=0.01):
    """Raised letters (Blender's font) in the current transform, laid in the local XZ plane of
    `frame` (a Matrix): letters along +X, up +Z, out of the plane -Y."""
    try:
        cu = bpy.data.curves.new('t', 'FONT')
        cu.body = body; cu.size = size; cu.extrude = depth; cu.align_x = 'CENTER'
        ob = bpy.data.objects.new('t', cu)
        bpy.context.scene.collection.objects.link(ob)
        dg = bpy.context.evaluated_depsgraph_get()
        me = bpy.data.meshes.new_from_object(ob.evaluated_get(dg))
        me.calc_loop_triangles()
        with xf(frame @ RX(math.radians(90.0))):
            for t in me.loop_triangles:
                tri(g, [me.vertices[i].co.copy() for i in t.vertices])
        bpy.data.objects.remove(ob)
    except Exception as e:
        print('TEXT "%s": skipped (%s)' % (body, e))


# ================================================================== a wheel
def wheel(r, w, rim=RIM, lugs=16, hub_g=HUB, deep=0.60, seg=32):
    """At the origin, axle along X, outer face toward +X. A tyre with a lugged tread (lathe
    profile of tools/truck's tyre scaled to r and w), a steel disc rim with bolts, a hub."""
    k, kw = r / 0.503, w / 0.34
    with xf(PX):
        tyre = [(0.300, -0.135), (0.330, -0.150), (0.370, -0.163), (0.420, -0.170), (0.460, -0.166), (0.484, -0.154),
                (0.497, -0.134), (0.502, -0.100), (0.503, -0.050), (0.503, 0.0)]
        tyre = tyre + [(rr, -x) for rr, x in reversed(tyre[:-1])]
        lathe(TYRE, [(rr * k, z * kw) for rr, z in tyre[::2] + ([tyre[-1]] if len(tyre) % 2 == 0 else [])], seg, uref=r)
        N = lugs; pitch = TAU / max(N, 1)
        ST = [(0.006, 0.531, 0.498, 0.30), (0.105, 0.531, 0.498, 0.0), (0.152, 0.516, 0.488, -0.10), (0.172, 0.478, 0.452, -0.16)]
        for s in ((1, -1) if N > 0 else ()):
            for kk in range(N):
                th0 = pitch * (kk + (0.5 if s < 0 else 0.0))
                def P(i, side, top):
                    x, rt, rb, sk = ST[i]
                    th = th0 + (sk + side * 0.22) * pitch; rr = (rt if top else rb) * k
                    return Vector((rr * math.cos(th), rr * math.sin(th), s * x * kw))
                for i in range(3):
                    c8 = [P(a, sd, tp) for a in (i, i + 1) for sd in (-1, 1) for tp in (0, 1)]
                    ref = sum(c8, Vector((0, 0, 0))) / 8.0
                    quad_out(TYRE, P(i, -1, 1), P(i, 1, 1), P(i + 1, 1, 1), P(i + 1, -1, 1), ref)
                    for sd in (-1, 1): quad_out(TYRE, P(i, sd, 0), P(i, sd, 1), P(i + 1, sd, 1), P(i + 1, sd, 0), ref)
                    if i == 0: quad_out(TYRE, P(0, -1, 0), P(0, 1, 0), P(0, 1, 1), P(0, -1, 1), ref)
                    if i == 2: quad_out(TYRE, P(3, -1, 0), P(3, 1, 0), P(3, 1, 1), P(3, -1, 1), ref)
        rr = 0.300 * k; zf = 0.10 * kw
        lathe(rim, [(rr * 1.02, zf), (rr * 0.98, zf + 0.012), (rr * 0.92, zf + 0.004), (rr * 0.88, zf - 0.03 * deep), (rr * 0.62, zf - 0.05 * deep),
                    (rr * 0.42, zf - 0.03 * deep), (rr * 0.30, zf - 0.02 * deep), (0.0, zf - 0.02 * deep)], 24)
        lathe(rim, [(rr * 0.5, -zf), (rr, -zf + 0.02), (rr * 1.02, -zf)], 24)
        for b in range(10):
            a = TAU * (b + 0.5) / 10
            c = Vector((rr * 0.36 * math.cos(a), rr * 0.36 * math.sin(a), zf - 0.02 * deep))
            cyl(CHROME, c, c + Vector((0, 0, 0.028)), 0.016, 6, (False, True))
        for b in range(8):                              # the disc's cooling holes: dark dimples
            a = TAU * (b + 0.25) / 8
            c = Vector((rr * 0.70 * math.cos(a), rr * 0.70 * math.sin(a), zf - 0.04 * deep + 0.001))
            cyl(BLACK, c, c + Vector((0, 0, 0.002)), rr * 0.11, 12, (False, True))
        lathe(hub_g, [(rr * 0.24, zf - 0.02 * deep), (rr * 0.20, zf + 0.03), (rr * 0.10, zf + 0.05), (0.0, zf + 0.055)], 16)


CAP = None                  # (2026-12-05) while a vehicle is built as a drivable car: its wheels and steering wheel are
                            # noted here instead of built into the body (export_car: wheel.mesh, steering.mesh, car.json)


def wheel_at(x, y, r, w, side, dual=False, rim=RIM):
    """A road wheel standing on the ground (z = 0 in the vehicle's frame) at (x, y); side +1
    right (outer face +X), -1 left. `dual`: a pair, the outer one at x."""
    if CAP is not None:
        CAP['wheels'].append((x, y, r, w, side, dual))
        return
    offs = [0.0, -side * (w + 0.03)] if dual else [0.0]
    for o in offs:
        with xf(T(x + o, y, r) @ (IDN if side > 0 else MIR)):
            wheel(r, w, rim)


def arch(x0, x1, y, r, z_top=None, g=BLACK):
    """A wheel arch liner: a half tube over a wheel at y, from x0 to x1 (across)."""
    R = r + 0.08
    n = 12
    for i in range(n):
        a0, a1 = math.pi * i / n, math.pi * (i + 1) / n
        p = lambda a, x: (x, y + R * math.cos(a), r + R * math.sin(a))
        quad_out(g, p(a0, x0), p(a1, x0), p(a1, x1), p(a0, x1), (0.5 * (x0 + x1), y, r))


def mirror(x, y, z, side):
    """A truck's mirror on a tube arm, out from the cab's corner."""
    pipe(METAL, [(x, y, z - 0.35), (x + side * 0.25, y + 0.1, z - 0.35), (x + side * 0.32, y + 0.1, z + 0.45)], 0.018, 6)
    pipe(METAL, [(x, y, z + 0.55), (x + side * 0.32, y + 0.1, z + 0.45)], 0.015, 6)
    cbox(BLACK, (x + side * 0.30 - 0.06, y + 0.06, z - 0.05), (x + side * 0.30 + 0.06, y + 0.20, z + 0.45), 0.02)
    box(GLASS, (x + side * 0.30 - 0.05, y + 0.205, z - 0.03), (x + side * 0.30 + 0.05, y + 0.207, z + 0.43))


def seat(x, y, z, face=1.0, g=SEAT):
    """A truck seat facing +Y (face = -1: facing -Y)."""
    with xf(T(x, y, z) @ (IDN if face > 0 else RZ(math.pi))):
        cbox(g, (-0.25, -0.25, 0.0), (0.25, 0.25, 0.12), 0.03)
        cbox(g, (-0.25, -0.33, 0.10), (0.25, -0.22, 0.78), 0.03)
        cbox(g, (-0.13, -0.33, 0.80), (0.13, -0.25, 0.98), 0.03)
        box(BLACK, (-0.18, -0.18, -0.35), (0.18, 0.18, 0.0))


def steering(x, y, z, tilt=35.0):
    # (2026-12-05: RX(+tilt) - the rim's far edge up toward the dash, its face to the driver; it was the other way)
    if CAP is not None:
        CAP['steer'] = (x, y, z, tilt)
        return
    with xf(T(x, y, z) @ RX(math.radians(tilt))):
        R = 0.24
        pipe(BLACK, [(R * math.cos(TAU * i / 32), R * math.sin(TAU * i / 32), 0.0) for i in range(32)], 0.018, 6, closed=True)
        for a in (0.0, 180.0, 270.0):
            c, s = math.cos(math.radians(a)), math.sin(math.radians(a))
            obox(DASH, (0.04 * c, 0.04 * s, 0.0), (0.228 * c, 0.228 * s, 0.0), 0.03, 0.008)
        cyl(DASH, (0, 0, 0.0), (0, 0, -0.6), 0.04, 8)


def rails(pts, z0, z1, g=ALU):
    """A hand rail on posts along the points (x, y) from z0 to z1."""
    for p in pts: cyl(g, (p[0], p[1], z0), (p[0], p[1], z1), 0.02, 6)
    pipe(g, [(p[0], p[1], z1) for p in pts], 0.022, 6)
    pipe(g, [(p[0], p[1], 0.5 * (z0 + z1)) for p in pts], 0.016, 6)


def ladder(p0, p1, width, g=ALU, step=0.3, rail_r=0.022):
    """A ladder from p0 to p1 (the middle of its foot and top), its rungs along X."""
    p0, p1 = Vector(p0), Vector(p1)
    L = (p1 - p0).length; n = max(2, int(L / step))
    for s in (-0.5, 0.5):
        o = Vector((s * width, 0, 0))
        cyl(g, p0 + o, p1 + o, rail_r, 8)
    for i in range(1, n):
        c = p0.lerp(p1, i / n)
        cyl(g, c - Vector((0.5 * width, 0, 0)), c + Vector((0.5 * width, 0, 0)), 0.016, 6, False)


def hose_reel(x, y, z, r, w):
    """A hose reel with its axle along X: two side discs, the hose wound on (layers), a crank."""
    for s in (-0.5, 0.5):
        cyl(RED_D, (x + s * w - 0.01, y, z), (x + s * w + 0.01, y, z), r, 24)
    for j in range(4):
        rr = r * (0.45 + 0.13 * j)
        cyl(HOSE, (x - 0.5 * w + 0.02, y, z), (x + 0.5 * w - 0.02, y, z), rr, 20, False)
    for k in range(6):                                   # the wound turns: shallow ridges
        xx = x - 0.5 * w + 0.05 + (w - 0.1) * k / 5.0
        cyl(HOSE, (xx - 0.015, y, z), (xx + 0.015, y, z), r * 0.86, 20, False)
    cyl(CHROME, (x - 0.5 * w - 0.08, y, z), (x + 0.5 * w + 0.08, y, z), 0.03, 8)
    pipe(CHROME, [(x + 0.5 * w + 0.08, y, z), (x + 0.5 * w + 0.12, y, z + 0.18), (x + 0.5 * w + 0.22, y, z + 0.18)], 0.015, 6)
    # the hose's end hanging down to its nozzle
    pipe(HOSE, [(x, y - r * 0.85, z), (x, y - r * 0.95, z - r * 0.8), (x + 0.05, y - r * 0.9, z - r * 1.15)], 0.03, 8)
    cyl(CHROME, (x + 0.05, y - r * 0.9, z - r * 1.15), (x + 0.05, y - r * 0.9, z - r * 1.15 - 0.22), 0.035, 8, True, 0.02)


def extinguisher(x, y, z, h=0.6, r=0.09, g=RED):
    cyl(g, (x, y, z), (x, y, z + h), r, 12)
    ball(g, (x, y, z + h), r, 12, 4, (1, 1, 0.5))
    cyl(BLACK, (x, y, z + h + r * 0.4), (x, y, z + h + r * 0.4 + 0.08), 0.025, 8)
    pipe(BLACK, [(x, y, z + h + 0.05), (x + r + 0.02, y, z + h * 0.7), (x + r + 0.02, y, z + h * 0.3)], 0.01, 5)


def shutter(x, y0, y1, z0, z1, side, g=RED, slat=0.055):
    """A roller-shutter locker door on the body's side at x (side +1: facing +X): a frame, the
    ribbed slats, the bar at its foot."""
    s = side
    xo = x + s * 0.004
    # frame
    for (a, b, c, d) in ((y0 - 0.04, y0, z0 - 0.04, z1 + 0.04), (y1, y1 + 0.04, z0 - 0.04, z1 + 0.04), (y0, y1, z1, z1 + 0.04), (y0, y1, z0 - 0.04, z0)):
        box(ALU, (min(x, xo + s * 0.025), a, c), (max(x, xo + s * 0.025), b, d))
    n = int((z1 - z0) / slat)
    for i in range(n):
        za = z0 + (z1 - z0) * i / n
        box(g, (min(x, xo), y0, za + 0.004), (max(x, xo + s * 0.006), y1, za + slat - 0.004))
        box(BLACK, (min(x, xo), y0, za), (max(x, xo + s * 0.002), y1, za + 0.004))
    box(ALU, (min(x, xo + s * 0.03), y0, z0), (max(x, xo + s * 0.03), y1, z0 + 0.06))
    for yy in (y0 + 0.15, y1 - 0.15):
        pipe(CHROME, [(xo + s * 0.03, yy - 0.08, z0 + 0.03), (xo + s * 0.07, yy - 0.06, z0 + 0.03), (xo + s * 0.07, yy + 0.06, z0 + 0.03), (xo + s * 0.03, yy + 0.08, z0 + 0.03)], 0.012, 6)


def stripe(x, y0, y1, z0, z1, side, g):
    box(g, (min(x, x + side * 0.008), y0, z0), (max(x, x + side * 0.008), y1, z1))


# ================================================================== the crash tender
def crash_tender():
    """An airport crash tender, 6x6. Frame: X right, Y forward, Z up, origin on the ground under
    its middle. 11 m long, 2.9 m wide, 3.6 m high."""
    W = 1.45; WR_, WW_ = 0.64, 0.50
    AX = (4.0, -1.45, -3.05)
    CAB0, CAB1, CF, CR = 3.15, 5.40, 1.15, 3.05        # cab: back, front, floor, roof
    B0, B1, BZ0, BZ1 = -5.0, 3.05, 1.40, 3.15           # body above the wheels
    # chassis, axles, differentials, fuel and air tanks, the drive line
    box(BLACK, (-0.55, -5.2, 0.62), (-0.40, 5.3, 0.98)); box(BLACK, (0.40, -5.2, 0.62), (0.55, 5.3, 0.98))
    for y in AX:
        cyl(BLACK, (-1.05, y, WR_), (1.05, y, WR_), 0.10, 10)
        cbox(BLACK, (-0.30, y - 0.28, WR_ - 0.25), (0.30, y + 0.28, WR_ + 0.22), 0.05)
    cyl(BLACK, (0, 3.6, 0.72), (0, -3.0, 0.72), 0.06, 8)
    for s in (-1, 1):
        cyl(ALU, (s * 1.05, 0.4, 0.82), (s * 1.05, 2.4, 0.82), 0.28, 16)
        cyl(BLACK, (s * 1.05, 2.05, 0.82), (s * 1.05, 2.1, 0.82), 0.285, 16, False)
        cyl(BLACK, (s * 1.05, 0.75, 0.82), (s * 1.05, 0.8, 0.82), 0.285, 16, False)
    # the wheels: one front axle, a rear tandem; arch liners and mud flaps
    for y in AX:
        for s in (-1, 1):
            wheel_at(s * (W - 0.30), y, WR_, WW_, s)
            arch(s * (W - 0.05), s * (W - 0.60), y, WR_)
            box(RUBBER, (s * (W - 0.55), y - WR_ - 0.25, 0.22), (s * (W - 0.05), y - WR_ - 0.22, 0.95))
    # the body: upper lockers along both sides, lower lockers between the arches, the roof deck
    cbox(RED, (-W, B0, BZ0), (W, B1, BZ1), 0.04)
    for (ya, yb) in ((-0.65, 3.05), (-5.0, -3.75)):
        cbox(RED, (-W, ya, 0.55), (W, yb, BZ0 + 0.02), 0.03)
    for s in (-1, 1):
        xs = s * W
        for (ya, yb) in ((1.75, 2.95), (0.45, 1.65), (-0.85, 0.35), (-2.15, -0.95), (-3.45, -2.25), (-4.85, -3.55)):
            shutter(xs, ya, yb, 1.62, 3.02, s)
        for (ya, yb) in ((-0.55, 1.15), (1.25, 2.95), (-4.9, -3.85)):
            shutter(xs, ya, yb, 0.66, 1.30, s)
        # reflective striping (yellow band, white edges), the lettering
        stripe(xs, -5.0, 3.05, 1.42, 1.56, s, YEL)
        stripe(xs + s * 0.0005, -5.0, 3.05, 1.40, 1.42, s, WHITE); stripe(xs + s * 0.0005, -5.0, 3.05, 1.56, 1.58, s, WHITE)
        with xf(T(xs + s * 0.012, -0.95, 2.62) @ RZ(math.radians(90.0 if s > 0 else -90.0))):
            text(WHITE, 'CRASH RESCUE', 0.36, IDN, 0.006)
        # the steps up to the roof, behind the cab
        for z in (0.75, 1.45, 2.15):
            box(ALU, (xs - s * 0.02, 2.98, z - 0.02), (xs + s * 0.22, 3.10, z + 0.02))
    # the roof deck: diamond plate, rails, the turret, a ladder and suction hoses in racks
    box(ALU, (-W + 0.05, B0 + 0.05, BZ1), (W - 0.05, B1 - 0.05, BZ1 + 0.03))
    for s in (-1, 1):
        rails([(s * (W - 0.08), y) for y in (-4.8, -3.2, -1.6, 0.0, 1.6, 2.9)], BZ1 + 0.03, BZ1 + 0.55)
    ladder((0.85, -4.4, BZ1 + 0.10), (0.85, 1.9, BZ1 + 0.10), 0.42, ALU, 0.3)
    for s in (-1, 1):
        cyl(BLACK, (s * 0.25, -4.6, BZ1 + 0.16), (s * 0.25, -1.0, BZ1 + 0.16), 0.09, 12)
        for y in (-4.3, -2.8, -1.3):
            box(ALU, (s * 0.25 - 0.13, y - 0.04, BZ1 + 0.03), (s * 0.25 + 0.13, y + 0.04, BZ1 + 0.27))
    # roof turret (monitor): a pedestal, the swivel, the boom with its nozzle, pointing forward
    with xf(T(-0.35, 1.2, BZ1 + 0.03)):
        cyl(METAL, (0, 0, 0), (0, 0, 0.30), 0.32, 20)
        cyl(RED_D, (0, 0, 0.30), (0, 0, 0.55), 0.22, 16)
        cbox(RED_D, (-0.18, -0.18, 0.40), (0.18, 0.25, 0.75), 0.04)
        pipe(METAL, [(0, 0.1, 0.62), (0, 0.6, 0.78), (0, 1.35, 0.88)], 0.09, 12)
        cyl(CHROME, (0, 1.35, 0.88), (0, 1.75, 0.92), 0.09, 14, True, 0.06)
        cyl(BLACK, (0, 1.75, 0.92), (0, 1.80, 0.925), 0.065, 14)
        pipe(BLACK, [(0.12, -0.05, 0.5), (0.25, -0.2, 0.62), (0.25, -0.45, 0.62)], 0.02, 6)
    # the cab: a frame of panels round a glass house, so that its inside can be seen
    with xf(IDN):
        box(RED, (-W, CAB0, CF - 0.25), (W, CAB1, CF))                                   # floor / lower body
        cbox(RED, (-W, CAB1 - 0.05, 0.55), (W, CAB1 + 0.05, 1.95), 0.03)                 # front panel
        cbox(BLACK, (-W + 0.15, CAB1 + 0.04, 0.70), (W - 0.15, CAB1 + 0.07, 1.10), 0.01) # grille
        for k in range(7): box(METAL, (-W + 0.2, CAB1 + 0.07, 0.74 + k * 0.05), (W - 0.2, CAB1 + 0.075, 0.76 + k * 0.05))
        cbox(BLACK, (-W - 0.02, CAB1 + 0.05, 0.45), (W + 0.02, CAB1 + 0.22, 0.82), 0.03) # bumper
        box(YEL, (-W - 0.02, CAB1 + 0.221, 0.58), (W + 0.02, CAB1 + 0.225, 0.68))
        for s in (-1, 1):
            lamp((s * 1.05, CAB1 + 0.05, 1.25), 0.11, L_W)
            lamp((s * 0.72, CAB1 + 0.05, 1.25), 0.07, L_W)
            box(L_A, (s * 1.30 - 0.06, CAB1 + 0.05, 1.18), (s * 1.30 + 0.06, CAB1 + 0.075, 1.32))
        # bumper turret: a small monitor low on the front
        cyl(METAL, (0.6, CAB1 + 0.22, 0.75), (0.6, CAB1 + 0.22, 0.95), 0.10, 12)
        pipe(CHROME, [(0.6, CAB1 + 0.25, 0.95), (0.6, CAB1 + 0.55, 1.0)], 0.05, 10)
        cyl(BLACK, (0.6, CAB1 + 0.55, 1.0), (0.6, CAB1 + 0.62, 1.0), 0.055, 10)
        # sides below the windows, the back wall, the roof
        for s in (-1, 1):
            box(RED, (s * W - 0.03, CAB0, CF), (s * W + 0.03, CAB1, 1.95))
            for yy in (CAB0, 4.18, CAB1 - 0.02):
                box(RED, (s * W - 0.03, yy - 0.05, 1.95), (s * W + 0.03, yy + 0.05, CR))      # pillars
            box(GLASS, (s * W - 0.01, CAB0 + 0.05, 1.97), (s * W + 0.01, 4.13, CR - 0.06))
            box(GLASS, (s * W - 0.01, 4.23, 1.97), (s * W + 0.01, CAB1 - 0.07, CR - 0.06))
            for yy in (CAB0 + 0.01, 4.17, CAB1 - 0.01):                                          # door shut lines
                box(BLACK, (s * W + s * 0.031 - 0.001, yy, CF + 0.05), (s * W + s * 0.031 + 0.001, yy + 0.012, 1.94))
            box(CHROME, (s * W + s * 0.03 - 0.01, 4.25, 1.75), (s * W + s * 0.03 + 0.01, 4.45, 1.78))
            box(CHROME, (s * W + s * 0.03 - 0.01, CAB0 + 0.15, 1.75), (s * W + s * 0.03 + 0.01, CAB0 + 0.35, 1.78))
            stripe(s * W + s * 0.03, CAB0, CAB1, 1.42, 1.56, s, YEL)
            for (ya, yb, z) in ((3.7, 4.7, 0.42), (3.7, 4.7, 0.82)):                             # steps
                box(ALU, (s * W - s * 0.05, ya, z - 0.03), (s * W + s * 0.18, yb, z + 0.03))
            mirror(s * W, CAB1 - 0.15, 2.25, s)
        box(RED, (-W, CAB0 - 0.05, CF), (W, CAB0 + 0.03, CR))
        cbox(RED, (-W - 0.02, CAB0, CR), (W + 0.02, CAB1 + 0.02, CR + 0.12), 0.05)
        quad(GLASS, (-W + 0.05, CAB1 - 0.02, 1.95), (W - 0.05, CAB1 - 0.02, 1.95), (W - 0.05, CAB1 - 0.12, CR - 0.05), (-W + 0.05, CAB1 - 0.12, CR - 0.05))
        quad(GLASS, (W - 0.05, CAB1 - 0.02, 1.95), (-W + 0.05, CAB1 - 0.02, 1.95), (-W + 0.05, CAB1 - 0.12, CR - 0.05), (W - 0.05, CAB1 - 0.12, CR - 0.05))
        box(RED, (-0.05, CAB1 - 0.13, 1.95), (0.05, CAB1 - 0.01, CR - 0.05))
        for s in (-1, 1): pipe(BLACK, [(s * 0.1, CAB1 + 0.0, 2.0), (s * 0.7, CAB1 + 0.02, 2.05)], 0.01, 4)        # wipers
        # the light bar and the beacons, work lights
        cbox(BLACK, (-1.0, 4.55, CR + 0.12), (1.0, 4.85, CR + 0.20), 0.02)
        for k in range(8):
            x = -0.9 + k * 0.257
            cbox(BEACON_R if k % 2 == 0 else L_B, (x - 0.11, 4.57, CR + 0.20), (x + 0.11, 4.83, CR + 0.32), 0.02)
        for s in (-1, 1):
            cyl(BLACK, (s * 1.25, B0 + 0.2, BZ1), (s * 1.25, B0 + 0.2, BZ1 + 0.06), 0.1, 12)
            cyl(BEACON_R, (s * 1.25, B0 + 0.2, BZ1 + 0.06), (s * 1.25, B0 + 0.2, BZ1 + 0.24), 0.09, 12)
            box(BLACK, (s * 1.3 - 0.12, CAB0 - 0.05, CR - 0.05), (s * 1.3 + 0.12, CAB0 + 0.08, CR + 0.1))
            box(L_W, (s * 1.3 - 0.10, CAB0 + 0.081, CR - 0.03), (s * 1.3 + 0.10, CAB0 + 0.085, CR + 0.08))
        # inside: floor, dash, gauges, the steering wheel (left), four seats, a radio, breathing sets
        box(BLACK, (-W + 0.05, CAB0 + 0.05, CF), (W - 0.05, CAB1 - 0.1, CF + 0.02))
        cbox(DASH, (-W + 0.05, CAB1 - 0.55, 1.55), (W - 0.05, CAB1 - 0.05, 1.92), 0.04)
        for k in range(4): gauge(-0.95 + k * 0.17, CAB1 - 0.56, 1.80, 0.05)
        box(BLACK, (0.1, CAB1 - 0.56, 1.62), (0.6, CAB1 - 0.555, 1.85)); box('v_screen', (0.14, CAB1 - 0.5615, 1.65), (0.56, CAB1 - 0.5605, 1.82))
        steering(-0.72, CAB1 - 0.85, 1.98)
        seat(-0.72, 4.25, CF + 0.35); seat(0.72, 4.25, CF + 0.35)      # (2026-12-05: 0.3 m back - a driver sits behind the wheel)
        for x in (-0.95, -0.32, 0.32, 0.95): seat(x, 3.55, CF + 0.35, 1.0)
        for x in (-0.95, 0.95):
            cyl(YEL, (x, 3.32, CF + 0.95), (x, 3.32, CF + 1.55), 0.09, 10)
    # the rear: a pump bay with gauges and valves, two hose reels on a frame, a ladder, chevrons, lights
    RB = B0 - 0.02
    box(BLACK, (-W + 0.1, RB - 0.01, BZ0 + 0.1), (W - 0.1, RB, BZ1 - 0.1))
    for k in range(5): gauge(-0.8 + k * 0.4, RB - 0.012, 2.55, 0.07)
    for k in range(4):
        xx = -0.75 + k * 0.5
        cyl(CHROME, (xx, RB, 2.05), (xx, RB - 0.12, 2.05), 0.06, 10)
        cyl(RED_D, (xx, RB - 0.12, 2.05), (xx, RB - 0.16, 2.05), 0.09, 10)
        pipe(CHROME, [(xx, RB - 0.04, 2.25), (xx, RB - 0.12, 2.35), (xx + 0.14, RB - 0.12, 2.35)], 0.014, 6)
    box(METAL, (-W + 0.1, RB - 0.55, 0.85), (W - 0.1, RB - 0.45, 0.90))
    for s in (-1, 1):
        box(METAL, (s * 1.2 - 0.04, RB - 0.55, 0.9), (s * 1.2 + 0.04, RB - 0.45, 1.9))
        hose_reel(s * 0.62, RB - 0.38, 1.38, 0.38, 0.62)
    # chevrons: red and yellow, down and out from the middle, on the rear's lower face
    for k in range(-5, 6):
        x0 = k * 0.26
        g = YEL if k % 2 == 0 else RED
        quad_out(g, (x0, RB - 0.005, 0.60), (x0 + 0.26, RB - 0.005, 0.60), (x0 + 0.26 - 0.2 * (1 if x0 >= 0 else -1), RB - 0.005, 1.30),
                 (x0 - 0.2 * (1 if x0 >= 0 else -1), RB - 0.005, 1.30), (x0, RB + 1.0, 0.95))
    cbox(BLACK, (-W, RB - 0.25, 0.48), (W, RB, 0.58), 0.02)
    for s in (-1, 1):
        lamp((s * 1.2, RB - 0.01, 0.75), 0.07, L_R, front=False)
        lamp((s * 1.0, RB - 0.01, 0.75), 0.06, L_A, front=False)
    ladder((-1.25, RB - 0.62, 0.55), (-1.25, RB - 0.20, BZ1 + 0.4), 0.40, ALU, 0.3)
    COLLIDE = ((-W - 0.35, -5.75, 0.0), (W + 0.35, 5.85, 3.7))
    return COLLIDE


# ================================================================== the refueller
def refueller():
    """An aviation refueller: a cab-over 6x4 with an elliptical tank. 10.4 m long, 2.5 m wide."""
    W = 1.25; WR_, WW_ = 0.52, 0.36
    AX = (4.0, -2.3, -3.65)
    CAB0, CAB1, CF, CR = 3.35, 5.15, 1.20, 3.10
    box(BLACK, (-0.55, -5.1, 0.55), (-0.42, 5.0, 0.86)); box(BLACK, (0.42, -5.1, 0.55), (0.55, 5.0, 0.86))
    for y in AX:
        cyl(BLACK, (-0.95, y, WR_), (0.95, y, WR_), 0.09, 10)
        cbox(BLACK, (-0.25, y - 0.25, WR_ - 0.22), (0.25, y + 0.25, WR_ + 0.20), 0.05)
    for s in (-1, 1):
        wheel_at(s * (W - 0.22), AX[0], WR_, WW_, s)
        for y in AX[1:]: wheel_at(s * (W - 0.20), y, WR_, WW_, s, dual=True)
        for y in AX: arch(s * (W - 0.02), s * (W - 0.92 if y < 0 else W - 0.5), y, WR_)
        box(RUBBER, (s * (W - 0.9), AX[2] - WR_ - 0.25, 0.20), (s * (W - 0.02), AX[2] - WR_ - 0.22, 0.85))
    # the cab
    box(OLIVE, (-W, CAB0, CF - 0.3), (W, CAB1, CF))
    cbox(OLIVE, (-W, CAB1 - 0.05, 0.55), (W, CAB1 + 0.05, 1.95), 0.03)
    cbox(BLACK, (-W + 0.2, CAB1 + 0.04, 0.75), (W - 0.2, CAB1 + 0.07, 1.15), 0.01)
    for k in range(6): box(METAL, (-W + 0.25, CAB1 + 0.07, 0.8 + k * 0.06), (W - 0.25, CAB1 + 0.075, 0.82 + k * 0.06))
    cbox(BLACK, (-W - 0.02, CAB1 + 0.05, 0.42), (W + 0.02, CAB1 + 0.2, 0.75), 0.03)
    for s in (-1, 1):
        lamp((s * 0.95, CAB1 + 0.05, 1.3), 0.10, L_W)
        box(L_A, (s * 1.12 - 0.05, CAB1 + 0.05, 1.22), (s * 1.12 + 0.05, CAB1 + 0.075, 1.36))
        box(OLIVE, (s * W - 0.03, CAB0, CF), (s * W + 0.03, CAB1, 1.95))
        for yy in (CAB0, CAB1 - 0.02): box(OLIVE, (s * W - 0.03, yy - 0.05, 1.95), (s * W + 0.03, yy + 0.05, CR))
        box(GLASS, (s * W - 0.01, CAB0 + 0.05, 1.97), (s * W + 0.01, CAB1 - 0.07, CR - 0.06))
        box(BLACK, (s * W + s * 0.031 - 0.001, CAB0 + 0.4, CF + 0.05), (s * W + s * 0.031 + 0.001, CAB0 + 0.412, 1.94))
        box(CHROME, (s * W + s * 0.03 - 0.01, CAB0 + 0.55, 1.75), (s * W + s * 0.03 + 0.01, CAB0 + 0.75, 1.78))
        for z in (0.45, 0.85): box(ALU, (s * W - s * 0.05, CAB0 + 0.5, z - 0.03), (s * W + s * 0.18, CAB0 + 1.3, z + 0.03))
        mirror(s * W, CAB1 - 0.15, 2.2, s)
    box(OLIVE, (-W, CAB0 - 0.05, CF), (W, CAB0 + 0.03, CR))
    cbox(OLIVE, (-W - 0.02, CAB0, CR), (W + 0.02, CAB1 + 0.02, CR + 0.12), 0.05)
    quad(GLASS, (-W + 0.05, CAB1 - 0.02, 1.95), (W - 0.05, CAB1 - 0.02, 1.95), (W - 0.05, CAB1 - 0.10, CR - 0.05), (-W + 0.05, CAB1 - 0.10, CR - 0.05))
    quad(GLASS, (W - 0.05, CAB1 - 0.02, 1.95), (-W + 0.05, CAB1 - 0.02, 1.95), (-W + 0.05, CAB1 - 0.10, CR - 0.05), (W - 0.05, CAB1 - 0.10, CR - 0.05))
    cyl(BLACK, (0.0, 4.3, CR + 0.12), (0.0, 4.3, CR + 0.18), 0.1, 12); cyl(L_A, (0.0, 4.3, CR + 0.18), (0.0, 4.3, CR + 0.34), 0.085, 12)
    box(BLACK, (-W + 0.05, CAB0 + 0.05, CF), (W - 0.05, CAB1 - 0.1, CF + 0.02))
    cbox(DASH, (-W + 0.05, CAB1 - 0.5, 1.55), (W - 0.05, CAB1 - 0.05, 1.9), 0.04)
    for k in range(3): gauge(-0.85 + k * 0.17, CAB1 - 0.51, 1.78, 0.05)
    steering(-0.6, CAB1 - 0.8, 1.96)
    seat(-0.6, 3.95, CF + 0.35); seat(0.6, 3.95, CF + 0.35)
    # placard on the cab front
    box(ORANGE, (-0.3, CAB1 + 0.071, 1.55), (0.3, CAB1 + 0.075, 1.85)); box(BLACK, (-0.3, CAB1 + 0.0755, 1.695), (0.3, CAB1 + 0.077, 1.705))
    # the tank: an elliptical shell (a circle's lathe scaled 1.2 wide) with dished ends, bands
    TY0, TY1, TZ = -4.7, 3.15, 2.05
    half = 0.5 * (TY1 - TY0); mid = 0.5 * (TY0 + TY1)
    with xf(T(0.0, mid, TZ) @ Matrix.Scale(1.2, 4, Vector((1, 0, 0))) @ RX(math.radians(-90.0))):
        prof = [(0.0, -half - 0.22), (0.45, -half - 0.19), (0.75, -half - 0.12), (0.93, -half - 0.04), (1.0, -half),
                (1.0, half), (0.93, half + 0.04), (0.75, half + 0.12), (0.45, half + 0.19), (0.0, half + 0.22)]
        lathe(OLIVE, prof, 36)
        for k in range(5):
            z = -half + 0.3 + (2 * half - 0.6) * k / 4
            lathe(OLIVE_D, [(1.0, z - 0.05), (1.025, z - 0.04), (1.025, z + 0.04), (1.0, z + 0.05)], 36)
    # saddles and the sub-frame under it
    for y in (-3.0, -0.4, 2.2):
        box(BLACK, (-0.8, y - 0.15, 0.86), (0.8, y + 0.15, 1.25))
    # catwalk, manlids, rails, rear ladder
    box(ALU, (-0.35, -4.1, TZ + 1.0), (0.35, 2.6, TZ + 1.04))
    for y in (-2.6, -0.4, 1.8):
        cyl(METAL, (0, y, TZ + 1.04), (0, y, TZ + 1.12), 0.28, 20)
        cyl(METAL, (0, y, TZ + 1.12), (0, y, TZ + 1.16), 0.20, 20)
        for k in range(8):
            a = TAU * k / 8
            cyl(CHROME, (0.24 * math.cos(a), y + 0.24 * math.sin(a), TZ + 1.12), (0.24 * math.cos(a), y + 0.24 * math.sin(a), TZ + 1.15), 0.015, 6)
    for s in (-1, 1): rails([(s * 0.4, y) for y in (-4.0, -2.0, 0.0, 2.0, 2.5)], TZ + 1.04, TZ + 1.5)
    ladder((0.0, TY0 - 0.42, 0.55), (0.0, TY0 - 0.12, TZ + 1.0), 0.40, ALU, 0.3)
    # the rear cabinet: pump, meter, a hose reel, the deadman handle
    cbox(OLIVE, (-W, -5.45, 0.65), (W, TY0 - 0.25, 1.85), 0.03)
    box(BLACK, (-W + 0.1, -5.46, 0.75), (W - 0.1, -5.45, 1.75))
    hose_reel(0.25, -5.75, 1.3, 0.38, 0.9)
    cbox(ALU, (-1.1, -5.65, 0.75), (-0.5, -5.45, 1.7), 0.02)
    gauge(-0.8, -5.66, 1.45, 0.08); gauge(-0.8, -5.66, 1.15, 0.05)
    box(BLACK, (-W, -5.9, 0.5), (W, -5.45, 0.6))
    for s in (-1, 1):
        lamp((s * 1.05, -5.91, 0.75), 0.06, L_R, front=False)
        box(BLACK, (s * 1.25 - 0.02, -5.2, 0.55), (s * 1.25 + 0.02, -4.6, 0.95))
    # side lockers under the tank, extinguishers, placards, warnings
    for s in (-1, 1):
        xs = s * W
        cbox(OLIVE_D, (xs - s * 0.6, -1.7, 0.7), (xs, 1.4, 1.35), 0.03)
        for (ya, yb) in ((-1.65, -0.15), (-0.1, 1.35)):
            box(BLACK, (min(xs, xs + s * 0.002), ya + 0.02, 0.72), (max(xs, xs + s * 0.002), ya + 0.025, 1.33))
            box(CHROME, (min(xs, xs + s * 0.03), 0.5 * (ya + yb) - 0.1, 1.2), (max(xs, xs + s * 0.03), 0.5 * (ya + yb) + 0.1, 1.23))
        extinguisher(xs + s * 0.12, 2.25, 0.9, 0.55, 0.09)
        with xf(T(s * (1.2 * 1.0 + 0.004), -1.2, TZ) @ RZ(math.radians(90.0 if s > 0 else -90.0))):
            text(BLACK, 'FLAMMABLE', 0.32, IDN, 0.006)
            box(ORANGE, (-0.3, -0.006, -0.62), (0.3, 0.0, -0.32)); box(BLACK, (-0.3, -0.008, -0.475), (0.3, -0.006, -0.465))
        with xf(T(s * 1.2045, 1.6, TZ + 0.1) @ RZ(math.radians(90.0 if s > 0 else -90.0))):
            text(WHITE, 'NO SMOKING', 0.16, IDN, 0.005)
    return ((-W - 0.3, -6.0, 0.0), (W + 0.3, 5.4, 3.6))


# ================================================================== the tow tractor
def tow_tractor():
    """A low aircraft tow tractor with a roll cage. 4.4 m long, 2.1 m wide."""
    W = 1.05; WR_, WW_ = 0.42, 0.32
    cbox(YEL, (-W, -2.0, 0.22), (W, 2.0, 0.95), 0.05)
    cbox(BLACK, (-W - 0.02, 2.0, 0.25), (W + 0.02, 2.2, 0.65), 0.04)
    cbox(BLACK, (-W - 0.02, -2.2, 0.25), (W + 0.02, -2.0, 0.65), 0.04)
    for (y, s) in ((2.2, 1), (-2.2, -1)):                       # hazard stripes on the bumpers
        for k in range(8):
            x0 = -W + k * 2 * W / 8
            if k % 2 == 0: quad_out(BLACK, (x0, y + s * 0.002, 0.3), (x0 + 0.13, y + s * 0.002, 0.3), (x0 + 0.26, y + s * 0.002, 0.6), (x0 + 0.13, y + s * 0.002, 0.6), (0, 0, 0.45))
            else: quad_out(YEL, (x0, y + s * 0.002, 0.3), (x0 + 0.13, y + s * 0.002, 0.3), (x0 + 0.26, y + s * 0.002, 0.6), (x0 + 0.13, y + s * 0.002, 0.6), (0, 0, 0.45))
        cbox(METAL, (-0.12, y, 0.38), (0.12, y + s * 0.25, 0.5), 0.02)
        cyl(METAL, (0, y + s * 0.2, 0.38), (0, y + s * 0.2, 0.55), 0.03, 8)
    for y in (1.45, -1.45):
        for s in (-1, 1):
            wheel_at(s * (W - 0.12), y, WR_, WW_, s)
            arch(s * (W + 0.02), s * (W - 0.32), y, WR_, g=YEL)
    for s in (-1, 1):                                            # the ballast's plates
        for k in range(4): box(BLACK, (s * W - 0.004, -0.9 + k * 0.45, 0.35), (s * W + 0.004, -0.6 + k * 0.45, 0.85))
        lamp((s * 0.75, 2.2, 0.78), 0.07, L_W)
        lamp((s * 0.75, -2.2, 0.78), 0.05, L_R, front=False)
    # the driver's place: floor, seat, wheel, dash; the roll cage and canopy; a beacon
    box(BLACK, (-0.8, -0.6, 0.95), (0.8, 1.0, 0.97))
    seat(0.0, -0.1, 0.97)
    cbox(DASH, (-0.6, 0.85, 0.97), (0.6, 1.15, 1.45), 0.03)
    for k in range(3): gauge(-0.25 + k * 0.25, 0.84, 1.35, 0.045)
    steering(0.0, 0.55, 1.55)
    for (x, y) in ((-0.9, -0.75), (0.9, -0.75), (-0.9, 1.1), (0.9, 1.1)):
        cyl(BLACK, (x, y, 0.95), (x, y, 2.05), 0.035, 8)
    cbox(YEL, (-0.98, -0.85, 2.05), (0.98, 1.2, 2.12), 0.02)
    cyl(BLACK, (0.6, -0.5, 2.12), (0.6, -0.5, 2.18), 0.08, 10); cyl(L_A, (0.6, -0.5, 2.18), (0.6, -0.5, 2.32), 0.07, 10)
    return ((-W - 0.05, -2.25, 0.0), (W + 0.05, 2.25, 2.3))


def tow_bar():
    """(2026-12-05: apart from the tractor, which is a drivable car now) the tow bar on its own wheels,
    along +Y from the origin: 3.9 m."""
    with xf(IDN):
        cyl(YEL, (0, 0.0, 0.35), (0, 3.6, 0.35), 0.06, 10)
        cyl(METAL, (0, 3.6, 0.35), (0, 3.9, 0.30), 0.05, 8)
        for s in (-1, 1):
            pipe(YEL, [(0, 0.2, 0.35), (s * 0.35, 0.45, 0.22)], 0.04, 8)
        with xf(T(-0.42, 0.45, 0.18) @ MIR):
            wheel(0.18, 0.10, RIM, 0, seg=16)
        with xf(T(0.42, 0.45, 0.18)):
            wheel(0.18, 0.10, RIM, 0, seg=16)
        cyl(METAL, (0, -0.05, 0.35), (0, 0.1, 0.35), 0.08, 10)
    return ((-0.45, -0.1, 0.0), (0.45, 3.9, 0.45))


# ================================================================== the parked aircraft's gear
def jet_gear(stands, scale, lift, flying=False):
    """Landing gear under each parked aircraft (the patrol aircraft's model, scaled `scale` and
    raised `lift` m on the gear - vk_engine/airfield.cpp does the same with the model). The legs
    reach up to the model's real underside: it is imported here and probed with rays."""
    bpy.ops.import_scene.gltf(filepath=os.path.join(ROOT, 'assets', 'spacejet', 'scene.gltf'))
    obs = [o for o in bpy.context.scene.objects if o.type == 'MESH']
    dg = bpy.context.evaluated_depsgraph_get()
    lo = Vector((1e9,) * 3); hi = Vector((-1e9,) * 3)
    for o in obs:
        for v in o.evaluated_get(dg).to_mesh().vertices:
            p = o.matrix_world @ v.co
            for i in range(3): lo[i] = min(lo[i], p[i]); hi[i] = max(hi[i], p[i])
    c = (lo + hi) * 0.5
    s = 6.0 / max(hi - lo) * scale
    def belly(xb, yb):
        """The model's underside over (xb, yb) of its Blender frame, z (model units)."""
        best = None
        for o in obs:
            mw = o.matrix_world; inv = mw.inverted()
            org = inv @ Vector((xb, yb, lo.z - 1.0)); dr = (inv.to_3x3() @ Vector((0, 0, 1))).normalized()
            ok, loc, nrm, idx = o.ray_cast(org, dr)
            if ok:
                z = (mw @ loc).z
                best = z if best is None else min(best, z)
        return best if best is not None else c.z
    legs = [(0.0, lo.y + (hi.y - lo.y) * 0.80, 0.55), (-0.17, lo.y + (hi.y - lo.y) * 0.40, 0.75), (0.17, lo.y + (hi.y - lo.y) * 0.40, 0.75)]
    for (sx, sy, sz, fx, fy) in stands:
        yaw = math.atan2(fx, fy)                         # the way the nose points (Blender: from +Y toward +X)
        # the model's frame -> the airfield's: centred, scaled, turned (its nose is +Y), set on the gear
        M = T(sx, sy, sz + (c.z - lo.z) * s + 0.02 + lift) @ RZ(-yaw) @ Matrix.Scale(s, 4) @ T(-c.x, -c.y, -c.z)
        for li, (fx_, fy_, wr) in enumerate(legs):
            # (flying: the parts that move go into groups of their own - "u_" the leg's top, fixed to the body;
            #  "lN_" leg N's lower part, which slides up as the strut compresses; "wN_" its wheels, which turn)
            U = (lambda g: "u_" + g) if flying else (lambda g: g)
            Lw = (lambda g, i=li: "l%d_" % i + g) if flying else (lambda g: g)
            Wh = (lambda g, i=li: "w%d_" % i + g) if flying else (lambda g: g)
            xb = c.x + fx_ * (hi.x - lo.x); yb = fy_
            zt = belly(xb, yb)
            top = M @ Vector((xb, yb, zt)); foot = M @ Vector((xb, yb, lo.z))
            ground = sz
            r = wr * 0.6 * scale / 1.6
            wcz = ground + r
            with xf(T(top.x, top.y, 0.0) @ RZ(-yaw)):
                # leg: the outer cylinder, the oleo, torque links, the axle, the wheels, a door
                ztop = top.z + 0.05
                cyl(U(METAL), (0, 0, ztop), (0, 0, wcz + 0.45), 0.07, 12)
                cyl(Lw(CHROME), (0, 0, wcz + 0.60), (0, 0, wcz + 0.05), 0.045, 12)
                pipe(Lw(METAL), [(0, -0.06, wcz + 0.42), (0, -0.16, wcz + 0.28), (0, -0.06, wcz + 0.12)], 0.02, 6)
                pipe(U(METAL), [(0, 0.0, ztop - 0.1), (0.0, 0.35, (ztop + wcz) * 0.5)], 0.025, 6)
                box(U(OLIVE_D), (-0.02, -0.55, ztop - 0.75), (0.02, 0.25, ztop - 0.02))
                cyl(Lw(METAL), (-0.22, 0, wcz), (0.22, 0, wcz), 0.04, 10)
                for sd in (-1, 1):
                    with xf(T(sd * 0.16, 0, wcz) @ (IDN if sd > 0 else MIR)):
                        G0 = {k: len(v) for k, v in G.items()}; wheel(r, 0.13, RIM, 0, seg=24)
                        if flying:                       # (what the wheel added goes into its own groups)
                            for k in (TYRE, RIM, HUB, CHROME, BLACK):
                                if k in G and len(G[k]) > G0.get(k, 0):
                                    G.setdefault(Wh(k), []).extend(G[k][G0.get(k, 0):]); G[k] = G[k][:G0.get(k, 0)]
                if flying: AXLES.append((top.x, top.y, wcz, r, li))
                if flying: continue                     # (an aircraft that flies: no chocks, no tag, no ladder)
                # chocks fore and aft of the wheels, a red tag on the leg
                for cy in (-1, 1):
                    with xf(T(0, cy * (r + 0.12), ground)):
                        cbox(YEL, (-0.32, -0.08, 0.0), (0.32, 0.08, 0.12), 0.02)
                box('v_light_r', (0.07, -0.01, ztop - 0.5), (0.075, 0.01, ztop - 0.2))
        if flying: continue
        # a boarding ladder hooked to the cockpit's left side
        ck = M @ Vector((c.x - 0.12 * (hi.x - lo.x), lo.y + (hi.y - lo.y) * 0.72, belly(c.x, lo.y + (hi.y - lo.y) * 0.72) + 0.55 * (hi.z - lo.z)))
        with xf(T(ck.x, ck.y, 0.0) @ RZ(-yaw)):
            ladder((-0.9, 0.0, sz), (-0.15, 0.0, ck.z), 0.45, YEL, 0.28)
        COLS.append(((sx - 0.9, sy - 0.9, sz), (sx + 0.9, sy + 0.9, sz + lift)))
    for o in obs: bpy.data.objects.remove(o)
    return c, lo, s


# ================================================================== on the airfield
def place(fn, x, y, heading, z=PAVE):
    """A vehicle made in its own frame (nose +Y) stood at (x, y) of the airfield, its nose toward
    `heading` (radians from +Y toward +X... i.e. Blender: rotate by -heading), wheels on z."""
    with xf(T(x, y, z) @ RZ(-heading)):
        lo, hi = fn()
    # the collider: the turned box (headings are multiples of 90 degrees)
    c, s = round(math.cos(heading)), round(math.sin(heading))
    pts = []
    for X in (lo[0], hi[0]):
        for Y in (lo[1], hi[1]):
            pts.append((x + X * c + Y * s, y - X * s + Y * c))
    COLS.append(((min(p[0] for p in pts), min(p[1] for p in pts), z + lo[2]), (max(p[0] for p in pts), max(p[1] for p in pts), z + hi[2])))


# ================================================================== the vehicles as drivable cars
# (2026-12-05, the owner: "drive all cars". The crash tender, the refuellers and the tow tractor are no longer baked
#  into vehicles.mesh: each is a car folder of the engine's (assets/<kind>/: body.mesh, wheel.mesh [wheel_rear.mesh],
#  steering.mesh, car.json - the frame of the cars: +y up, FRONT = -z, +x right, its origin on the ground under the
#  middle of its wheelbase), and the game stands them where they stood (vehicles.spots, read by vk_engine/jeep.cpp
#  init_jeep "THE AIRFIELD'S VEHICLES"). The physics has four wheels: a third axle (the crash tender's and the
#  refuellers' rear tandem) is drawn behind the rear one, turning with it ("axles_extra"). Materials: the cars' own
#  (jeep.cpp kSMats); the livery colour is the s_paint group, painted by the game.)
VMAT = {'v_black': 's_paint_dark', 'v_chrome': 's_metal', 'v_metal': 'j_metal', 'v_alu': 's_rim', 'v_glass': 's_glass',
        'v_tyre': 's_tyre', 'v_rim': 's_rim', 'v_hub': 's_brake', 'v_dash': 's_dash', 'v_seat': 's_dash', 'v_gauge': 's_gauge',
        'v_screen': 's_dash', 'v_light': 's_light', 'v_light_r': 's_light_red', 'v_light_b': 's_blue', 'v_light_a': 's_light_amber',
        'v_hose': 's_rust', 'v_rubber': 's_rubber', 'v_white': 's_gauge', 'v_orange': 's_yellow', 'v_yellow': 's_yellow',
        'v_red': 's_red', 'v_red_d': 's_red', 'v_olive': 's_paint_dark', 'v_olive_d': 's_paint_dark', 'v_sand': 's_gauge',
        'v_beacon_r': 's_red'}
SPOTS = []                  # (kind, x, y, heading) in the airfield's Blender frame, for vehicles.spots


def gpt(p, yo):             # a Blender point of the vehicle's frame -> the car's frame (origin moved yo along Y)
    return (p.x, p.z, -(p.y - yo))


def write_groups(path, groups, mat, yo, xform=None):
    tris = 0
    with open(path, 'w') as f:
        for g, v in groups.items():
            if not v: continue
            f.write('mesh %s %d\n' % (mat(g), len(v) // 3)); tris += len(v) // 3
            for p, n, uv in v:
                q = gpt(p, yo); m = (n.x, n.z, -n.y)
                if xform: q, m = xform(q), xform(m, True)
                f.write('%.4f %.4f %.4f %.3f %.3f %.3f %.4f %.4f\n' % (q[0], q[1], q[2], m[0], m[1], m[2], uv[0], uv[1]))
    return tris


def gbox(lo, hi, yo):       # a Blender box (x, y, z) -> the car's json box (center, half extents)
    c = ((lo[0] + hi[0]) * 0.5, (lo[2] + hi[2]) * 0.5, -((lo[1] + hi[1]) * 0.5 - yo))
    h = (abs(hi[0] - lo[0]) * 0.5, abs(hi[2] - lo[2]) * 0.5, abs(hi[1] - lo[1]) * 0.5)
    return {'center': [round(v, 3) for v in c], 'half_extents': [round(v, 3) for v in h]}


def export_car(kind, fn, paint, rear_y, seat, steer_y_fix, boxes, lamps_head, lamps_tail, extra=None, floor=None):
    """Builds `fn`'s vehicle in its own frame as a car folder assets/<kind>/. paint: its material names that are
    the livery (-> s_paint); rear_y: the rear axle the physics has (the others behind it are drawn: axles_extra);
    seat: (x, y, cushion z) of the driver's seat; boxes: [(name, lo, hi)] Blender boxes; lamps: Blender points."""
    global CAP, G
    CAP = {'wheels': [], 'steer': None}
    G = {}
    lo, hi = fn()
    body = take()
    cap = CAP; CAP = None
    out = os.path.join(ROOT, 'assets', kind)
    os.makedirs(out, exist_ok=True)
    ys = sorted({round(w[1], 3) for w in cap['wheels']}, reverse=True)
    fy = ys[0]
    yo = 0.5 * (fy + rear_y)
    mat = lambda g: 's_paint' if g in paint else VMAT.get(g, g)
    tb = write_groups(os.path.join(out, 'body.mesh'), body, mat, yo)
    # the wheels: one front wheel at the origin (axle x, outer face +x), the rear's - a pair when they are twins
    fw = [w for w in cap['wheels'] if abs(w[1] - fy) < 1e-3 and w[4] > 0][0]
    rw = [w for w in cap['wheels'] if abs(w[1] - rear_y) < 1e-3 and w[4] > 0][0]
    wheel(fw[2], fw[3])
    write_groups(os.path.join(out, 'wheel.mesh'), take(), lambda g: VMAT.get(g, g), 0.0)
    dual = rw[5]
    rear_x = rw[0]
    rear_w = rw[3]
    if dual:
        # (the pair about the physics wheel's middle: the outer one at x, the inner w + 0.03 further in)
        half = 0.5 * (rw[3] + 0.03)
        rear_x = rw[0] - half
        for o in (half, -half):
            with xf(T(o, 0.0, 0.0)): wheel(rw[2], rw[3])
        write_groups(os.path.join(out, 'wheel_rear.mesh'), take(), lambda g: VMAT.get(g, g), 0.0)
        rear_w = 2.0 * rw[3] + 0.03
    elif os.path.exists(os.path.join(out, 'wheel_rear.mesh')):
        os.remove(os.path.join(out, 'wheel_rear.mesh'))
    # the steering wheel: built where it is, then put in the engine's frame for it (spun about the mesh's +z,
    # turned about +x by -steering_tilt_deg, moved to steering_hub): t = 90 - its tilt from the horizontal
    sx, sy, sz, tilt = cap['steer']
    sy += steer_y_fix
    with xf(T(sx, sy, sz) @ RX(math.radians(tilt))):
        R = 0.24
        pipe(BLACK, [(R * math.cos(TAU * i / 32), R * math.sin(TAU * i / 32), 0.0) for i in range(32)], 0.018, 6, closed=True)
        for a in (0.0, 180.0, 270.0):
            c, s = math.cos(math.radians(a)), math.sin(math.radians(a))
            obox(DASH, (0.04 * c, 0.04 * s, 0.0), (0.228 * c, 0.228 * s, 0.0), 0.03, 0.008)
        cyl(DASH, (0, 0, 0.0), (0, 0, -0.35), 0.04, 8)
    hub = gpt(Vector((sx, sy, sz)), yo)
    t = math.radians(90.0 - tilt)
    ct, st = math.cos(t), math.sin(t)
    def to_mesh(q, normal=False):
        x, y, z = (q[0], q[1], q[2]) if normal else (q[0] - hub[0], q[1] - hub[1], q[2] - hub[2])
        return (x, y * ct - z * st, y * st + z * ct)
    write_groups(os.path.join(out, 'steering.mesh'), take(), lambda g: VMAT.get(g, g), yo, to_mesh)
    # car.json
    r = fw[2]
    def w3(x, y): return [round(x, 3), round(r, 3), round(-(y - yo), 3)]
    hipx, hipy, cush = seat
    hip = [hipx, cush + 0.12 + 0.10, -((hipy - 0.12) - yo)]
    if floor is None: floor = cush - 0.35 + 0.02      # (a cab's floor: the seat's box stands 0.35 on it)
    J = {
        'comment': 'engine frame: +y up, front = -z, +x = right; metres. Made by tools/airfield/make_vehicles.py (export_car) - do not edit',
        'wheel_radius': round(r, 3), 'wheel_width': round(fw[3], 3),
        'wheelbase': round(fy - rear_y, 3), 'track': round(2 * fw[0], 3),
        'wheels': {'front_left': w3(-fw[0], fy), 'front_right': w3(fw[0], fy), 'rear_left': w3(-rear_x, rear_y), 'rear_right': w3(rear_x, rear_y)},
        'seat_driver': [round(hip[0], 3), round(hip[1] + 0.52, 3), round(hip[2], 3)],
        'seat_passenger': [round(-hip[0], 3), round(hip[1] + 0.52, 3), round(hip[2], 3)],
        'hip_driver': [round(v, 3) for v in hip],
        'legs': 0.0,
        'pedal_gas': [round(hip[0] + 0.16, 3), round(floor + 0.10, 3), round(hip[2] - 0.70, 3)],
        'floor_y': round(floor, 3),
        'foot_rest': [round(hip[0] - 0.16, 3), round(hip[2] - 0.60, 3)],
        'seat_back_deg': 8.0,
        'steering_hub': [round(v, 3) for v in hub],
        'steering_tilt_deg': round(90.0 - tilt, 2),
        'headlights': [[round(v, 3) for v in gpt(Vector(p), yo)] for p in lamps_head],
        'tail_lights': [[round(v, 3) for v in gpt(Vector(p), yo)] for p in lamps_tail],
        'exit_left': [round(lo[0] - 0.75, 3), 0.0, round(hip[2], 3)],
        'exit_right': [round(hi[0] + 0.75, 3), 0.0, round(hip[2], 3)],
        'bounds_min': [round(lo[0], 3), 0.0, round(-(hi[1] - yo), 3)],
        'bounds_max': [round(hi[0], 3), round(hi[2], 3), round(-(lo[1] - yo), 3)],
        'collision_boxes': [dict(name=n, **gbox(a, b, yo)) for (n, a, b) in boxes],
        'doors': 0, 'pieces': 0,
    }
    if dual:
        J['wheel_rear_mesh'] = 1
        J['wheel_width_rear'] = round(rear_w, 3)
    xs = [y for y in ys if y < rear_y - 1e-3]
    if xs: J['axles_extra'] = [round(rear_y - y, 3) for y in xs]      # (metres behind the rear axle, +z)
    if extra: J.update(extra)
    with open(os.path.join(out, 'car.json'), 'w') as f:
        json.dump(J, f, indent=2)
    print('CAR', kind, 'body', tb, 'triangles; axles', ys, 'physics rear', rear_y, 'origin at Y', yo)


export_car('crashtender', crash_tender, {'v_red', 'v_red_d'}, -1.45, (-0.72, 4.25, 1.15 + 0.35), 0.0,
           [('body', (-1.45, -5.0, 0.55), (1.45, 3.05, 3.15)), ('cab', (-1.45, 3.15, 0.9), (1.45, 5.40, 3.17)),
            ('bumper', (-1.47, 5.45, 0.45), (1.47, 5.62, 0.82)), ('rear', (-1.35, -5.6, 0.48), (1.35, -5.0, 1.9))],
           [(-1.05, 5.45, 1.25), (1.05, 5.45, 1.25)], [(-1.2, -5.03, 0.75), (1.2, -5.03, 0.75)], {'toughness': 2.6})
export_car('refueller', refueller, {'v_olive', 'v_olive_d'}, -2.3, (-0.6, 3.95, 1.20 + 0.35), 0.0,
           [('cab', (-1.25, 3.35, 0.55), (1.25, 5.15, 3.22)), ('tank', (-1.2, -4.92, 0.86), (1.2, 3.37, 3.25)),
            ('cabinet', (-1.25, -5.9, 0.5), (1.25, -4.95, 1.85)), ('bumper', (-1.27, 5.2, 0.42), (1.27, 5.35, 0.75))],
           [(-0.95, 5.2, 1.3), (0.95, 5.2, 1.3)], [(-1.05, -5.91, 0.75), (1.05, -5.91, 0.75)], {'toughness': 2.4})
export_car('tug', tow_tractor, {'v_yellow'}, -1.45, (0.0, -0.1, 0.97), -0.15,
           [('body', (-1.07, -2.2, 0.22), (1.07, 2.2, 0.95)), ('canopy', (-0.98, -0.85, 2.05), (0.98, 1.2, 2.12))],
           [(-0.75, 2.2, 0.78), (0.75, 2.2, 0.78)], [(-0.75, -2.2, 0.78), (0.75, -2.2, 0.78)], {'toughness': 2.2}, floor=0.97)
CAP = None
G = {}

# where they stand (the game reads this: jeep.cpp init_jeep). The crash tender on the forecourt west of the staff car park
# (2026-12-07: it stood in the car park's south row), nose north; the refuellers in the apron's west corner, noses east; the tow tractor beside
# them, its tow bar lying south of it; the two cargo trucks (the game's own truck model) on the forecourt.
SPOTS += [('crashtender', 112.0, -2.0, 0.0), ('refueller', -112.0, 98.0, math.pi * 0.5), ('refueller', -112.0, 88.0, math.pi * 0.5),
          ('tug', -100.0, 76.0, math.pi * 0.5), ('truck', 220.0, 5.0, math.pi * 0.5), ('truck', 220.0, 20.0, math.pi * 0.5)]
with open(os.path.join(OUT, 'vehicles.spots'), 'w') as f:
    f.write('# the airfield\x27s drivable vehicles (tools/airfield/make_vehicles.py): car <folder> <x> <y> <heading> - the\n')
    f.write('# airfield\x27s Blender frame (game x = origin x + x, z = origin z - y); heading: radians from +y toward +x\n')
    for (k, x, y, hd) in SPOTS: f.write('car %s %.3f %.3f %.5f\n' % (k, x, y, hd))
place(tow_bar, -104.0, 71.0, math.pi * 0.5)
# the parked aircraft (tools/airfield/make_airfield.py JETS: two on the apron, two in the hangar)
AXLES = []                  # the flying gear's legs: axle centre (airfield frame), wheel radius, leg
JET_SCALE, JET_LIFT = 1.6, 1.05
HY0 = 123.0
# (2026-12-01: no gear is built under the stands any more - every stand's aircraft is a flyable live
#  flight (vk_engine/airfield.cpp airfield_flyable_count) that draws its own gear below (jetgear.mesh);
#  gear, chocks and a ladder baked here stayed behind on the stand when it taxied away. The stands:)
# jet_gear([(-70.0, 60.0, PAVE, 0.0, -1.0), (35.0, 60.0, PAVE, 0.0, -1.0), (-42.0, HY0 + 20.0, 0.15, 0.0, -1.0), (-2.0, HY0 + 20.0, 0.15, 0.0, -1.0)], JET_SCALE, JET_LIFT)

groups = take()
# The same gear for the aircraft that fly (vk_engine/airfield.cpp draws it with the aircraft's own
# model matrix): built under a stand at the origin, nose +Y, then taken back into the model's own
# frame (its glTF coordinates: x, y up, z = -Blender y) - so it fits the model at any scale.
jc, jlo, js = jet_gear([(0.0, 0.0, 0.0, 0.0, 1.0)], JET_SCALE, JET_LIFT, flying=True)
gear = take()
Minv = (T(0.0, 0.0, (jc.z - jlo.z) * js + 0.02 + JET_LIFT) @ Matrix.Scale(js, 4) @ T(-jc.x, -jc.y, -jc.z)).inverted()
gtris = 0
with open(os.path.join(OUT, 'jetgear.mesh'), 'w') as f:
    for g, v in gear.items():
        if not v: continue
        f.write('mesh %s %d\n' % (g, len(v) // 3)); gtris += len(v) // 3
        for p, n, uv in v:
            q = Minv @ p
            f.write('%.4f %.4f %.4f %.3f %.3f %.3f %.4f %.4f\n' % (q.x, q.z, -q.y, n.x, n.z, -n.y, uv[0], uv[1]))
with open(os.path.join(OUT, 'jetgear.txt'), 'w') as f:
    f.write('# the flying aircraft\x27s gear (jetgear.mesh): its legs\x27 length in the model\x27s own units, from the wheels\x27 bottom to the model\x27s lowest point\n')
    f.write('legs %.4f\n' % ((0.02 + JET_LIFT) / js))
    for (ax, ay, az, r, li) in AXLES:          # (in the model's glTF frame: x, y up, z = -Blender y)
        q = Minv @ Vector((ax, ay, az))
        f.write('axle %d %.4f %.4f %.4f %.4f\n' % (li, q.x, q.z, -q.y, r / js))
print('JETGEAR', gtris, 'triangles')
tris = sum(len(v) for v in groups.values()) // 3
with open(os.path.join(PKG, 'vehicles.mesh'), 'w') as f:
    for g, v in groups.items():
        if not v: continue
        f.write('mesh %s %d\n' % (g, len(v) // 3))
        for p, n, uv in v:
            f.write('%.4f %.4f %.4f %.3f %.3f %.3f %.4f %.4f\n' % (p.x, p.z, -p.y, n.x, n.z, -n.y, uv[0], uv[1]))
with open(os.path.join(PKG, 'vehicles.col'), 'w') as f:
    f.write('# vehicles.mesh: colliders - game space from the airfield\'s origin; jetlift: the parked aircraft on their gear (m)\n')
    f.write('jetlift %.3f\n' % JET_LIFT)
    for lo, hi in COLS:
        f.write('box %.3f %.3f %.3f %.3f %.3f %.3f\n' % (lo[0], lo[2], -hi[1], hi[0], hi[2], -lo[1]))
print('VEHICLES', tris, 'triangles;', {g: len(v) // 3 for g, v in sorted(groups.items(), key=lambda kv: -len(kv[1]))}, 'colliders', len(COLS))
