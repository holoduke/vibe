# Builds the sandstone quarry's works - the crusher and screening plant, conveyors, stockpiles, the
# site office, the weighbridge, the fuel tank, floodlight masts, a tracked excavator, a wheel loader,
# a rigid haul truck, cut blocks on pallets, spoil heaps - in Blender and exports it for the game:
#   "C:\Program Files\Blender Foundation\Blender 5.3\blender.exe" -b --python tools/quarry/make_quarry.py
# Output (assets/places/quarry/ - the place package; its manifest place.pkg is written by hand):
#   quarry.mesh   everything, one block per material ("mesh <name> <triangles>", then position,
#                 normal, uv in metres per vertex - the format of tools/airfield, tools/gasstation)
#   quarry.col    colliders ("box"), the floodlights ("light"), lamps in the cabins ("lightin"),
#                 roofs ("shelter"), the crusher's and the screen's places ("noise x y z": its sound)
#   quarry.nav    where its people stand and sit (the NPC engine: src/npc, add_site); "dress worker"
#                 puts them all in high-vis and hard hats
#
# THE PLACE is the engine's (src/engine/quarry.h - keep in step): the pit's floor and the works yard
# level at kF (92 m); the yard x -475 .. -340, z 355 .. 420; the pit's floor x -590 .. -480,
# z 400 .. 470. The lorries' ways in the yard (in along z 388 to the loading bay, round at the west
# end, out along z 400 over the weighbridge) are quarry.h's kYardWay - the model leaves them clear.
#
# Blender space: X east, Y north, Z up. Game space: x = X - 420, y = Z + 92, z = 390 - Y.
# Origin: game (-420, 92, 390).
import bpy, math, os, random
from mathutils import Vector

bpy.ops.wm.read_factory_settings(use_empty=True)
OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), 'assets', 'places', 'quarry')
os.makedirs(OUT, exist_ok=True)
TAU = 2.0 * math.pi

exec(open(os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'doors', 'door_lib.py')).read())       # (put_door: the doors of the world, 2026-12-04)
G = {}          # material -> [(p, n, uv)] three per triangle
COL = []        # (lo, hi) boxes the player collides with
LIGHTS = []     # floodlights: light the ground at night
LIGHTS_IN = []  # lamps in the cabins: also on by day
SHELTERS = []   # (x0, y0, x1, y1, top)
NOISES = []     # (kind, x, y, z): what makes a sound
SEATS = []; NODES = []; LINKS = []; SPOTS = []
RNG = random.Random(11)


# ------------------------------------------------------------------ geometry helpers (as tools/airfield)
def planar_uv(p, n):
    if abs(n.z) > 0.95: t, b = Vector((1, 0, 0)), Vector((0, 1, 0))
    else:
        t = Vector((0, 0, 1)).cross(n).normalized()
        b = n.cross(t).normalized()
    return (p.dot(t), -p.dot(b))


def tri(g, a, b, c, n=None):
    a, b, c = Vector(a), Vector(b), Vector(c)
    fn = (b - a).cross(c - a)
    if fn.length < 1e-12: return
    fn.normalize()
    N = [fn, fn, fn] if n is None else [Vector(x).normalized() for x in n]
    G.setdefault(g, []).extend([(a, N[0], planar_uv(a, fn)), (b, N[1], planar_uv(b, fn)), (c, N[2], planar_uv(c, fn))])


def quad(g, a, b, c, d):
    tri(g, a, b, c); tri(g, a, c, d)


def quad2(g, a, b, c, d):
    quad(g, a, b, c, d); quad(g, d, c, b, a)


def box(g, lo, hi, col=False, bottom=True):
    x0, y0, z0 = lo; x1, y1, z1 = hi
    if x1 < x0: x0, x1 = x1, x0
    if y1 < y0: y0, y1 = y1, y0
    if z1 < z0: z0, z1 = z1, z0
    quad(g, (x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1))
    if bottom: quad(g, (x0, y1, z0), (x1, y1, z0), (x1, y0, z0), (x0, y0, z0))
    quad(g, (x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1))
    quad(g, (x1, y1, z0), (x0, y1, z0), (x0, y1, z1), (x1, y1, z1))
    quad(g, (x1, y0, z0), (x1, y1, z0), (x1, y1, z1), (x1, y0, z1))
    quad(g, (x0, y1, z0), (x0, y0, z0), (x0, y0, z1), (x0, y1, z1))
    if col: COL.append(((x0, y0, z0), (x1, y1, z1)))


def collide(lo, hi):
    COL.append((tuple(min(a, b) for a, b in zip(lo, hi)), tuple(max(a, b) for a, b in zip(lo, hi))))


def cyl(g, p0, p1, r, seg=12, caps=True, r1=None):
    p0, p1 = Vector(p0), Vector(p1)
    if r1 is None: r1 = r
    ax = (p1 - p0).normalized()
    u = ax.cross(Vector((0, 0, 1)))
    if u.length < 1e-4: u = ax.cross(Vector((1, 0, 0)))
    u.normalize(); v = ax.cross(u)
    ring = [(u * math.cos(TAU * i / seg) + v * math.sin(TAU * i / seg)) for i in range(seg)]
    for i in range(seg):
        a, b = ring[i], ring[(i + 1) % seg]
        tri(g, p0 + a * r, p0 + b * r, p1 + b * r1, (a, b, b)); tri(g, p0 + a * r, p1 + b * r1, p1 + a * r1, (a, b, a))
        if caps:
            tri(g, p0, p0 + b * r, p0 + a * r); tri(g, p1, p1 + a * r1, p1 + b * r1)


def beam(g, p0, p1, w, h=None):
    """A square-section bar from p0 to p1 (w across, h up)."""
    if h is None: h = w
    p0, p1 = Vector(p0), Vector(p1)
    ax = (p1 - p0)
    if ax.length < 1e-6: return
    ax.normalize()
    u = ax.cross(Vector((0, 0, 1)))
    if u.length < 1e-4: u = ax.cross(Vector((1, 0, 0)))
    u.normalize(); v = u.cross(ax).normalized()
    hw, hh = w * 0.5, h * 0.5
    c = [(-hw, -hh), (hw, -hh), (hw, hh), (-hw, hh)]
    A = [p0 + u * x + v * y for x, y in c]; Bq = [p1 + u * x + v * y for x, y in c]
    for i in range(4):
        j = (i + 1) % 4
        quad(g, A[i], A[j], Bq[j], Bq[i])
    quad(g, A[3], A[2], A[1], A[0]); quad(g, Bq[0], Bq[1], Bq[2], Bq[3])


def ball(g, c, r, sx=1.0, sz=1.0, seg=10, rings=6):
    c = Vector(c)
    def P(i, j):
        th = math.pi * j / rings; ph = TAU * i / seg
        return Vector((r * sx * math.sin(th) * math.cos(ph), r * sx * math.sin(th) * math.sin(ph), r * sz * math.cos(th)))
    for j in range(rings):
        for i in range(seg):
            a, b, c2, d = P(i, j), P(i + 1, j), P(i + 1, j + 1), P(i, j + 1)
            tri(g, c + a, c + d, c + c2, (a, d, c2)); tri(g, c + a, c + c2, c + b, (a, c2, b))


class Frame:
    """A local frame: origin (x, y, z) and a heading `ang` about Z; maps local points to Blender."""
    def __init__(self, x, y, z, ang):
        self.o = Vector((x, y, z)); self.c = math.cos(ang); self.s = math.sin(ang)
    def __call__(self, p):
        return (self.o.x + p[0] * self.c - p[1] * self.s, self.o.y + p[0] * self.s + p[1] * self.c, self.o.z + p[2])
    def box(self, g, lo, hi):
        x0, y0, z0 = [min(a, b) for a, b in zip(lo, hi)]; x1, y1, z1 = [max(a, b) for a, b in zip(lo, hi)]
        P = self
        p = [P((x0, y0, z0)), P((x1, y0, z0)), P((x1, y1, z0)), P((x0, y1, z0)), P((x0, y0, z1)), P((x1, y0, z1)), P((x1, y1, z1)), P((x0, y1, z1))]
        quad(g, p[4], p[5], p[6], p[7]); quad(g, p[3], p[2], p[1], p[0]); quad(g, p[0], p[1], p[5], p[4])
        quad(g, p[2], p[3], p[7], p[6]); quad(g, p[1], p[2], p[6], p[5]); quad(g, p[3], p[0], p[4], p[7])
    def cyl(self, g, a, b, r, seg=12, caps=True, r1=None): cyl(g, self(a), self(b), r, seg, caps, r1)
    def beam(self, g, a, b, w, h=None): beam(g, self(a), self(b), w, h)
    def quad(self, g, a, b, c, d): quad(g, self(a), self(b), self(c), self(d))
    def quad2(self, g, a, b, c, d): quad2(g, self(a), self(b), self(c), self(d))
    def tri(self, g, a, b, c): tri(g, self(a), self(b), self(c))
    def ball(self, g, c, r, sx=1.0, sz=1.0, seg=10, rings=6): ball(g, self(c), r, sx, sz, seg, rings)
    def collide(self, lo, hi):
        pts = [self((x, y, z)) for x in (lo[0], hi[0]) for y in (lo[1], hi[1]) for z in (lo[2], hi[2])]
        collide(tuple(min(p[i] for p in pts) for i in range(3)), tuple(max(p[i] for p in pts) for i in range(3)))


def text(g, body, size, pos, face, depth=0.03, align='CENTER'):
    try:
        cu = bpy.data.curves.new('t', 'FONT')
        cu.body = body; cu.size = size; cu.extrude = depth; cu.align_x = align
        ob = bpy.data.objects.new('t', cu)
        bpy.context.scene.collection.objects.link(ob)
        dg = bpy.context.evaluated_depsgraph_get()
        me = bpy.data.meshes.new_from_object(ob.evaluated_get(dg))
        me.calc_loop_triangles()
        ox, oy, oz = pos
        def W(q):
            a, u, d = q.x, q.y, q.z
            if face == 'E': return (ox + d, oy + a, oz + u)
            if face == 'W': return (ox - d, oy - a, oz + u)
            if face == 'S': return (ox + a, oy - d, oz + u)
            return (ox - a, oy + d, oz + u)
        for t in me.loop_triangles:
            tri(g, *[W(me.vertices[i].co) for i in t.vertices])
        bpy.data.objects.remove(ob)
    except Exception as e:
        print('TEXT "%s": skipped (%s)' % (body, e))


# ------------------------------------------------------------------ the measures (engine/quarry.h)
OX, OZ, F = -420.0, 390.0, 92.0
def B(x, z): return (x - OX, OZ - z)              # game (x, z) -> Blender (X, Y)
def BX(x): return x - OX
def BY(z): return OZ - z
# (the lorries' ways in the yard: in along game z 388, round at the west end, out along z 400 to the loading
#  bay at x -445,
#  the weighbridge's deck x -372 .. -354 on z 400 - quarry.h kLoad / kWeigh: keep in step)
LOAD = B(-445.0, 400.0)
WEIGH = B(-363.0, 400.0)
LANES = (BY(404.0), BY(384.0))                     # (Blender Y: the band of the lanes)


# ------------------------------------------------------------------ a conveyor: a truss on trestles
def conveyor(p0, p1, w=1.0, legs=True, cover=False):
    p0, p1 = Vector(p0), Vector(p1)
    d = p1 - p0; L = d.length
    if L < 0.5: return
    ax = d / L
    side = Vector((-ax.y, ax.x, 0.0))
    if side.length < 1e-4: side = Vector((1, 0, 0))
    side.normalize()
    up = side.cross(ax).normalized()
    hw = w * 0.5 + 0.15
    # the two stringers (channels), the walkway's handrail on one side
    for s in (-1, 1):
        beam('q_steel_y', p0 + side * (s * hw), p1 + side * (s * hw), 0.12, 0.30)
    n = max(2, int(L / 1.6))
    for i in range(n + 1):
        q = p0 + d * (i / n)
        beam('q_steel_y', q + side * (-hw) - up * 0.1, q + side * hw - up * 0.1, 0.07, 0.07)                # cross member
        cyl('q_steel', q + side * (-w * 0.5) + up * 0.12, q + side * (w * 0.5) + up * 0.12, 0.055, 8)        # carrying idler
        if i % 2 == 0:
            beam('q_steel_y', q + side * (s * hw) + up * 0.15, q + side * (s * hw) + up * 1.05, 0.04, 0.04) if False else None
    # the belt: carrying side troughed (flat here), loaded with a ridge of sand on the carrying side
    for s0, s1 in ((-0.5, 0.5),):
        a0 = p0 + side * (s0 * w) + up * 0.19; a1 = p0 + side * (s1 * w) + up * 0.19
        b0 = p1 + side * (s0 * w) + up * 0.19; b1 = p1 + side * (s1 * w) + up * 0.19
        quad('q_rubber', a0, a1, b1, b0)
        quad('q_rubber', b0, b1, a1, a0)
    # the material on the belt: a low ridge
    for k in (-1, 1):
        quad('q_sand', p0 + up * 0.32, p0 + side * (k * 0.35 * w) + up * 0.2, p1 + side * (k * 0.35 * w) + up * 0.2, p1 + up * 0.32) if k > 0 else \
            quad('q_sand', p1 + up * 0.32, p1 + side * (k * 0.35 * w) + up * 0.2, p0 + side * (k * 0.35 * w) + up * 0.2, p0 + up * 0.32)
    # handrails along one side
    for i in range(n + 1):
        q = p0 + d * (i / n) + side * (hw + 0.6)
        beam('q_steel_y', q - up * 0.1, q + up * 1.0, 0.04, 0.04)
    beam('q_steel_y', p0 + side * (hw + 0.6) + up * 1.0, p1 + side * (hw + 0.6) + up * 1.0, 0.045, 0.045)
    beam('q_steel_y', p0 + side * (hw + 0.6) + up * 0.5, p1 + side * (hw + 0.6) + up * 0.5, 0.035, 0.035)
    beam('q_grate', p0 + side * (hw + 0.3) - up * 0.12, p1 + side * (hw + 0.3) - up * 0.12, 0.6, 0.03)       # the walkway
    if cover:
        for s in (-1, 1):
            quad2('q_clad', p0 + side * (s * hw) + up * 0.3, p1 + side * (s * hw) + up * 0.3, p1 + side * (s * hw * 0.3) + up * 0.75, p0 + side * (s * hw * 0.3) + up * 0.75)
    # head and tail pulleys, a drive motor at the head
    cyl('q_steel', p0 + side * (-w * 0.55) + up * 0.05, p0 + side * (w * 0.55) + up * 0.05, 0.25, 14)
    cyl('q_steel', p1 + side * (-w * 0.55) + up * 0.05, p1 + side * (w * 0.55) + up * 0.05, 0.32, 14)
    cyl('q_paint_b', p1 + side * (w * 0.55 + 0.1) - up * 0.1, p1 + side * (w * 0.55 + 0.8) - up * 0.1, 0.24, 12)   # motor
    box('q_paint_b', tuple(p1 + side * (w * 0.55 + 0.1) - up * 0.45 - ax * 0.3), tuple(p1 + side * (w * 0.55 + 0.9) - up * 0.3 + ax * 0.3))
    # trestles down to the ground every 6 m
    if legs:
        nl = max(1, int(L / 6.0))
        for i in range(nl + 1):
            t = i / nl
            if t < 0.05 and p0.z < 1.5: continue
            q = p0 + d * t - up * 0.2
            if q.z < 0.8: continue
            if LANES[0] < q.y < LANES[1]: continue                 # (no trestle in the lorries' lanes)
            for s in (-1, 1):
                foot = Vector((q.x + side.x * s * (hw + 0.35), q.y + side.y * s * (hw + 0.35), 0.0))
                beam('q_steel_y', q + side * (s * hw), foot, 0.14, 0.14)
                box('q_concrete', (foot.x - 0.35, foot.y - 0.35, -0.3), (foot.x + 0.35, foot.y + 0.35, 0.15))
            beam('q_steel_y', q + side * (-hw) - Vector((0, 0, q.z * 0.5)), q + side * hw - Vector((0, 0, q.z * 0.5)), 0.08, 0.08)
            collide((q.x - hw - 0.5, q.y - hw - 0.5, 0.0), (q.x + hw + 0.5, q.y + hw + 0.5, q.z))


# ------------------------------------------------------------------ a stockpile cone
def stockpile(x, y, r, h, g='q_sand', seed=0, lump=0.12, bites=3, bite_dir=0.5 * math.pi):
    """A heap tipped off a stacker: not a cone - lumps and slumps all round (harmonics of the angle with
    random phases, a ripple down the slope), a flared toe where the material has run out, a rounded top
    where the stacker drops it, and bucket bites on the loading side (bite_dir: Blender angle, +Y = the
    lanes): scoops with steep faces out of its foot. Smooth normals (the grain is the material's)."""
    R = random.Random(seed)
    seg, rings = 96, 22
    harm = [(k, R.uniform(0.0, TAU), lump * R.uniform(0.35, 1.0) / (k ** 0.7)) for k in range(2, 14)]
    ripple = [(k, R.uniform(0.0, TAU), R.uniform(0.01, 0.03)) for k in (5, 9, 13)]
    cuts = [(bite_dir + R.uniform(-0.55, 0.55), R.uniform(0.16, 0.26), R.uniform(0.9, 1.9), R.uniform(1.4, 2.4)) for _ in range(bites)]
    def ang_d(a, b): return (a - b + math.pi) % TAU - math.pi
    def P(i, j):
        s = 1.0 - j / rings                # 1 at the toe .. 0 at the top
        a = TAU * (i % seg) / seg
        k = 1.0 + sum(amp * math.sin(n * a + ph) for n, ph, amp in harm)
        k += sum(amp * math.sin(n * a + 3.0 * s + ph) for n, ph, amp in ripple) * s
        rr = r * s * k
        # the profile: the angle of repose, a rounded crown, a flared toe
        zz = h * (1.0 - s ** 1.12)
        if s < 0.2:                        # (a rounded crown where the stacker drops it)
            z0 = h * (1.0 - 0.2 ** 1.12)
            zz = z0 + (h * 0.97 - z0) * (1.0 - (s / 0.2) ** 2)
        if s > 0.82: rr += r * 0.10 * ((s - 0.82) / 0.18) ** 2              # (the toe runs out)
        zz *= 1.0 - 0.10 * max(0.0, (s - 0.82) / 0.18)
        if j == rings: rr = 0.0
        # bucket bites: a scoop at the foot, deepest low down, its face steep
        for ab, hw, depth, top in cuts:
            d = abs(ang_d(a, ab))
            if d < hw and zz < top:
                w = (1.0 - (d / hw) ** 2) * (1.0 - (zz / top) ** 1.5)
                rr = max(0.2, rr - depth * w)
        return Vector((x + rr * math.cos(a), y + rr * math.sin(a), zz - 0.12))
    pts = [[P(i, j) for i in range(seg)] for j in range(rings + 1)]
    # smooth normals: the mean of the faces round each vertex
    nrm = [[Vector((0.0, 0.0, 0.0)) for i in range(seg)] for j in range(rings + 1)]
    for j in range(rings):
        for i in range(seg):
            a, b, c, d = pts[j][i], pts[j][(i + 1) % seg], pts[j + 1][(i + 1) % seg], pts[j + 1][i]
            fn = (b - a).cross(c - a) + (c - a).cross(d - a)
            for (jj, ii) in ((j, i), (j, (i + 1) % seg), (j + 1, (i + 1) % seg), (j + 1, i)): nrm[jj][ii] += fn
    for j in range(rings):
        for i in range(seg):
            i1 = (i + 1) % seg
            a, b, c, d = pts[j][i], pts[j][i1], pts[j + 1][i1], pts[j + 1][i]
            na, nb, nc, nd = nrm[j][i], nrm[j][i1], nrm[j + 1][i1], nrm[j + 1][i]
            tri(g, a, b, c, (na, nb, nc)); tri(g, a, c, d, (na, nc, nd))
    # loose lumps and spilled grit round the foot
    for k in range(int(r * 3)):
        a = R.uniform(0.0, TAU); rr = r * R.uniform(0.95, 1.25); s = R.uniform(0.15, 0.45)
        ball(g, (x + rr * math.cos(a), y + rr * math.sin(a), -0.05), s, 1.0, 0.45, 8, 4)
    collide((x - r * 0.55, y - r * 0.55, 0.0), (x + r * 0.55, y + r * 0.55, h * 0.6))


def mound(x, y, rx, ry, h, g='q_spoil', seed=0):
    """A spoil heap: a long irregular mound, lumpy, with boulders in it."""
    R = random.Random(seed)
    seg, rings = 36, 8
    nz = [R.uniform(0.82, 1.18) for _ in range(seg)]
    for k in range(2): nz = [(nz[i - 1] + 2 * nz[i] + nz[(i + 1) % seg]) / 4 for i in range(seg)]
    def P(i, j):
        t = j / rings; a = TAU * i / seg
        k = (1.0 - t) * nz[i % seg]
        zz = h * math.sin(0.5 * math.pi * t) * (0.9 + 0.2 * R.random() if 0 < j < rings else 1.0)
        return Vector((x + rx * k * math.cos(a), y + ry * k * math.sin(a), zz - 0.2 * (1 - t)))
    pts = [[P(i, j) for i in range(seg)] for j in range(rings + 1)]
    for j in range(rings):
        for i in range(seg):
            a, b, c, d = pts[j][i], pts[j][(i + 1) % seg], pts[j + 1][(i + 1) % seg], pts[j + 1][i]
            tri(g, a, b, c); tri(g, a, c, d)
    for k in range(int(rx * ry / 6)):
        a = R.uniform(0, TAU); t = R.uniform(0.2, 0.95)
        bx, by = x + rx * t * math.cos(a), y + ry * t * math.sin(a)
        bz = h * math.cos(0.5 * math.pi * t) * 0.9
        s = R.uniform(0.3, 0.9)
        sx_ = s * R.uniform(1.0, 1.8); sz_ = s * R.uniform(0.7, 1.1)        # (the draws in the order they were: the heap's other boulders stay put)
        stone_in_ground(bx, by, bz, sx_, s, sz_, R.uniform(0, TAU), 0.4 * s, 0.12 + 0.1 * s, skirt=False)
    collide((x - rx * 0.6, y - ry * 0.6, 0.0), (x + rx * 0.6, y + ry * 0.6, h * 0.7))


def stone_in_ground(x, y, z, sx, sy, sz, ang, sink, foot, skirt=True):
    """(2026-12-10, the owner: the quarry's white angular stones "look pasted on the ground") A raw block LYING
    IN the ground, by the rule for every stone on the ground (docs/ARCHITECTURE.md "Stones lie in the ground"):
    let in by `sink` (m) of its height; its lower band, from the ground line up `foot` m, the soil's colour
    (q_block_foot: stained, as the ground's dust and wet cling to a block's foot); and - `skirt` - a low fillet of
    soil heaped against its sides that runs out under the ground (q_soil at the foot, q_dust further out: the
    contact shade, and no crease where block meets ground; its outer edge lies under the floor, so the ground's
    own relief cuts it raggedly). `z`: the ground's height where it lies. No random numbers are drawn (the
    model's other blocks stay where they were)."""
    fr = Frame(x, y, z - sink, ang)
    c = min(sx, sy, sz) * 0.09
    hx, hy = sx * 0.5, sy * 0.5
    zf = sink + foot                                    # (the band's top, over the block's base)
    # ONE closed solid (rock_block is three boxes through each other: in the ray-traced light a face inside
    # another box's volume is in its shadow - the raw blocks came out near black): an eight-sided prism, its
    # corners and its top edge broken by c. Rings: the base, the band's top, the top edge's start, the top.
    plan = [(hx - c, -hy), (hx, -hy + c), (hx, hy - c), (hx - c, hy), (-hx + c, hy), (-hx, hy - c), (-hx, -hy + c), (-hx + c, -hy)]
    def inset(p, d):
        return (p[0] - math.copysign(d, p[0]) * (1.0 if abs(p[0]) > hx - c - 1e-6 else 0.0), p[1] - math.copysign(d, p[1]) * (1.0 if abs(p[1]) > hy - c - 1e-6 else 0.0))
    rings = [(0.0, plan), (min(zf, sz - c), plan), (sz - c, plan), (sz, [inset(p, c) for p in plan])]
    mats = ['q_block_foot', 'q_block_raw', 'q_block_raw']
    for r in range(3):
        (za, A), (zb, Bp) = rings[r], rings[r + 1]
        if zb - za < 1e-4: continue
        for k in range(8):
            a0, a1, b0, b1 = A[k], A[(k + 1) % 8], Bp[k], Bp[(k + 1) % 8]
            fr.quad(mats[r], (a0[0], a0[1], za), (a1[0], a1[1], za), (b1[0], b1[1], zb), (b0[0], b0[1], zb))
    top = rings[3][1]
    for k in range(1, 7): fr.tri('q_block_raw', (top[0][0], top[0][1], sz), (top[k][0], top[k][1], sz), (top[k + 1][0], top[k + 1][1], sz))
    if not skirt: return
    n, ph = 20, 7.3 * x + 3.1 * y                       # (its ragged outline from its place, not the generator)
    m = min(sx, sy)
    def ring(off, h, k):
        t = TAU * k / n
        ct, st = math.cos(t), math.sin(t)
        e = 1.0 + 0.22 * math.sin(3.0 * t + ph) + 0.12 * math.sin(5.0 * t + 2.0 * ph)
        o = off * e
        # (a rounded rectangle: the block's outline, pushed out by o)
        px = (hx + o) * math.copysign(abs(ct) ** 0.35, ct)
        py = (hy + o) * math.copysign(abs(st) ** 0.35, st)
        return fr((px, py, sink + h))
    rows = [(-0.03, 0.07 + 0.05 * m), (0.10 + 0.06 * m, 0.03 + 0.02 * m), (0.32 + 0.16 * m, -0.06)]      # (out from the side, over the ground)
    for r in range(2):
        g = 'q_soil' if r == 0 else 'q_dust'
        for k in range(n):
            a0, a1 = ring(rows[r][0], rows[r][1], k), ring(rows[r][0], rows[r][1], k + 1)
            b0, b1 = ring(rows[r + 1][0], rows[r + 1][1], k), ring(rows[r + 1][0], rows[r + 1][1], k + 1)
            quad(g, a0, b0, b1, a1)


def rock_block(x, y, z, sx, sy, sz, ang, g='q_block'):
    """A sawn or split block: a box with its edges knocked off."""
    fr = Frame(x, y, z, ang)
    c = min(sx, sy, sz) * 0.06
    hx, hy = sx * 0.5, sy * 0.5
    fr.box(g, (-hx + c, -hy + c, 0.0), (hx - c, hy - c, sz))
    fr.box(g, (-hx, -hy + c, c), (hx, hy - c, sz - c))
    fr.box(g, (-hx + c, -hy, c), (hx - c, hy, sz - c))


# ------------------------------------------------------------------ the plant
def crusher(x, y):
    """The primary jaw crusher: a feed hopper with a grizzly over a steel crusher on a concrete
    plinth, a vibrating feeder, flywheels, a motor and its belt guard, a walkway round the top,
    the control cabin beside it; the product conveyor leaves to the east."""
    fr = Frame(x, y, 0.0, 0.0)
    fr.box('q_concrete', (-4.5, -3.5, -0.3), (4.5, 3.5, 1.2)); fr.collide((-4.5, -3.5, 0.0), (4.5, 3.5, 1.2))
    # the crusher's body: side plates, the front frame, the jaw's swing stock
    fr.box('q_paint_g', (-1.6, -1.4, 1.2), (1.6, 1.4, 4.4)); fr.collide((-1.6, -1.4, 1.2), (1.6, 1.4, 4.4))
    for s in (-1, 1):
        fr.box('q_paint_g', (-1.8, s * 1.4, 1.2), (1.8, s * 1.55, 4.6))
        for k in range(4):
            fr.box('q_steel', (-1.5 + k * 1.0, s * 1.55, 1.6), (-1.35 + k * 1.0, s * 1.62, 4.2))       # stiffening ribs
        # the flywheels (one grooved for the belts) and their spokes
        fr.cyl('q_steel', (0.6, s * 1.62, 3.4), (0.6, s * 1.95, 3.4), 1.25, 28)
        fr.cyl('q_paint_y', (0.6, s * 1.96, 3.4), (0.6, s * 2.0, 3.4), 0.28, 12)
        for k in range(6):
            a = TAU * k / 6
            fr.beam('q_steel', (0.6, s * 1.98, 3.4), (0.6 + 1.1 * math.cos(a), s * 1.98, 3.4 + 1.1 * math.sin(a)), 0.1, 0.06)
    # the motor on its own base and the belt guard (yellow mesh)
    fr.box('q_concrete', (1.5, 2.0, -0.3), (4.2, 3.4, 0.7))
    fr.cyl('q_paint_b', (2.2, 2.7, 1.3), (4.0, 2.7, 1.3), 0.55, 16)
    fr.box('q_paint_b', (2.0, 2.15, 0.7), (4.1, 3.25, 0.9))
    fr.box('q_guard', (0.2, 1.9, 1.0), (2.6, 2.3, 4.6))
    # the feeder and the hopper (a steel box flaring out, wear liners, a grizzly of bars)
    fr.box('q_paint_g', (-4.5, -1.2, 4.4), (-1.4, 1.2, 5.2))
    for i in range(9):
        fr.beam('q_steel', (-4.3, -1.0 + 0.25 * i, 5.35), (-1.6, -1.0 + 0.25 * i, 5.05), 0.08, 0.1)    # grizzly bars
    H0, H1, Z0, Z1 = 1.4, 3.2, 5.2, 8.0
    cx = -2.9
    rim = [(cx - H1, -H1), (cx + H1 * 0.6, -H1), (cx + H1 * 0.6, H1), (cx - H1, H1)]
    bot = [(cx - H0, -H0), (cx + H0 * 0.6, -H0), (cx + H0 * 0.6, H0), (cx - H0, H0)]
    for i in range(4):
        j = (i + 1) % 4
        fr.quad2('q_paint_g', (bot[i][0], bot[i][1], Z0), (bot[j][0], bot[j][1], Z0), (rim[j][0], rim[j][1], Z1), (rim[i][0], rim[i][1], Z1))
        fr.beam('q_steel', (rim[i][0], rim[i][1], Z1), (rim[j][0], rim[j][1], Z1), 0.2, 0.25)
    # stone in the hopper
    for k in range(14):
        rock_block(x + cx + RNG.uniform(-1.6, 1.0), y + RNG.uniform(-1.6, 1.6), Z0 + 0.4 + RNG.uniform(0.0, 1.2), RNG.uniform(0.5, 1.1), RNG.uniform(0.5, 0.9), RNG.uniform(0.4, 0.8), RNG.uniform(0, TAU), 'q_block_raw')
    # the hopper's legs and the tipping wall on the west (the loader comes up a ramp of fill)
    for sx in (cx - H1 + 0.3, cx + H1 * 0.6 - 0.3):
        for sy in (-H1 + 0.3, H1 - 0.3):
            fr.beam('q_steel_y', (sx, sy, 0.0), (sx, sy, Z1 - 0.3), 0.3, 0.3)
    fr.collide((cx - H1, -H1, 0.0), (cx + H1 * 0.6, H1, Z1))
    # the walkway round the crusher's top, its handrails, the ladder
    fr.box('q_grate', (-1.9, -2.6, 4.6), (1.9, -1.6, 4.68))
    fr.box('q_grate', (-1.9, 1.6, 4.6), (1.9, 2.6, 4.68))
    for s in (-1, 1):
        y0 = s * 2.6
        for k in range(6):
            fr.beam('q_steel_y', (-1.9 + 0.76 * k, y0, 4.68), (-1.9 + 0.76 * k, y0, 5.75), 0.05)
        fr.beam('q_steel_y', (-1.9, y0, 5.75), (1.9, y0, 5.75), 0.06)
        fr.beam('q_steel_y', (-1.9, y0, 5.2), (1.9, y0, 5.2), 0.045)
    for k in range(14):
        fr.beam('q_steel_y', (2.05, -2.0, 0.3 + 0.32 * k), (2.05, -2.4, 0.3 + 0.32 * k), 0.04)
    fr.beam('q_steel_y', (2.05, -2.0, 0.0), (2.05, -2.0, 5.6), 0.06); fr.beam('q_steel_y', (2.05, -2.4, 0.0), (2.05, -2.4, 5.6), 0.06)
    # the chute under the jaw onto the conveyor
    fr.box('q_paint_g', (1.6, -0.6, 1.4), (2.8, 0.6, 2.2))
    NOISES.append(('crusher', x, y, 3.0))


def screen_tower(x, y):
    """A three-deck vibrating screen on a steel tower with a stair; the oversize back to the crusher
    is left out; three chutes below give onto the three stacker conveyors."""
    fr = Frame(x, y, 0.0, 0.0)
    for sx in (-2.4, 2.4):
        for sy in (-1.8, 1.8):
            fr.beam('q_steel_y', (sx, sy, 0.0), (sx, sy, 7.0), 0.35, 0.35)
            fr.box('q_concrete', (sx - 0.5, sy - 0.5, -0.3), (sx + 0.5, sy + 0.5, 0.2))
    for z in (2.5, 4.8, 7.0):
        for s in (-1.8, 1.8):
            fr.beam('q_steel_y', (-2.4, s, z), (2.4, s, z), 0.25, 0.3)
        for s in (-2.4, 2.4):
            fr.beam('q_steel_y', (s, -1.8, z), (s, 1.8, z), 0.25, 0.3)
    for sy in (-1.8, 1.8):
        fr.beam('q_steel', (-2.4, sy, 2.5), (2.4, sy, 4.8), 0.12)          # bracing
        fr.beam('q_steel', (2.4, sy, 2.5), (-2.4, sy, 4.8), 0.12)
    fr.box('q_grate', (-2.6, -2.0, 7.0), (2.6, 2.0, 7.1))
    # the screen box: tilted 18 degrees, side plates, decks, the vibrator's motor
    tilt = math.radians(18.0)
    def S(u, v, w):                         # u along the screen (down-slope to +x), v across, w up
        return (u * math.cos(tilt), v, 8.6 - u * math.sin(tilt) + w)
    for v in (-1.3, 1.3):
        q = [S(-2.6, v, 0.0), S(2.6, v, 0.0), S(2.6, v, 1.6), S(-2.6, v, 1.6)]
        fr.quad2('q_paint_g', *q)
    for w in (0.25, 0.75, 1.25):
        fr.quad2('q_grate', S(-2.6, -1.3, w), S(2.6, -1.3, w), S(2.6, 1.3, w), S(-2.6, 1.3, w))
    for u in (-1.5, 0.0, 1.5):
        fr.beam('q_steel', S(u, -1.45, 0.8), S(u, 1.45, 0.8), 0.18)
    fr.cyl('q_paint_b', S(-0.5, -1.4, 0.8), S(-0.5, -2.1, 0.8), 0.32, 14)
    for u in (-2.2, 2.2):
        for v in (-1.3, 1.3):
            fr.cyl('q_steel_y', S(u, v, -0.4), S(u, v, 0.0), 0.15, 10)       # the springs' seats
    # chutes
    for k, u in enumerate((-1.6, 0.2, 2.0)):
        fr.box('q_paint_g', (u - 0.5, -0.6, 5.0), (u + 0.5, 0.6, 7.0))
    # the stair up the north side with its rails
    for k in range(18):
        z = 0.38 * (k + 1)
        xs = -2.4 + 0.27 * k
        fr.box('q_grate', (xs, 2.0, z - 0.03), (xs + 0.3, 2.9, z))
    fr.beam('q_steel_y', (-2.4, 2.9, 0.0), (2.5, 2.9, 6.9), 0.12, 0.25)
    fr.beam('q_steel_y', (-2.4, 2.0, 0.0), (2.5, 2.0, 6.9), 0.12, 0.25)
    fr.beam('q_steel_y', (-2.4, 2.95, 1.0), (2.5, 2.95, 7.9), 0.05)
    fr.collide((-2.6, -2.0, 0.0), (2.6, 3.0, 9.6))
    NOISES.append(('screen', x, y, 8.0))


def control_cabin(x, y):
    """The plant's control cabin on legs, a window over the crusher."""
    fr = Frame(x, y, 2.4, 0.0)
    for sx in (-1.4, 1.4):
        for sy in (-1.1, 1.1):
            fr.beam('q_steel_y', (sx, sy, -2.4), (sx, sy, 0.0), 0.18)
    fr.box('q_clad', (-1.5, -1.2, 0.0), (1.5, 1.2, 2.6))
    fr.box('q_paint_w', (-1.6, -1.3, 2.6), (1.6, 1.3, 2.75))
    fr.box('q_glass', (-1.2, -1.22, 1.0), (1.2, -1.19, 2.2))
    fr.box('q_glass', (-1.52, -0.8, 1.0), (-1.49, 0.8, 2.2))
    fr.box('q_screen', (-0.6, -1.0, 1.0), (0.6, -0.95, 1.4))
    for k in range(9):
        fr.box('q_grate', (1.6, -1.1 + 0.1 * k, -2.4 + 0.27 * k), (2.4, -1.0 + 0.1 * k, -2.37 + 0.27 * k))
    fr.collide((-1.6, -1.3, -2.4), (1.6, 1.3, 2.75))
    LIGHTS_IN.append((x, y, 2.4 + 2.4, 0.6))
    SPOTS.append(('tech', x + 2.6, y - 1.6, 0.0, -1.0, 0.0))


# ------------------------------------------------------------------ the office: portacabins
def portacabin(x, y, z, ang, L=9.6, W=3.0, Hh=2.8, door=True):
    fr = Frame(x, y, z, ang)
    hl, hw = L * 0.5, W * 0.5
    # (2026-12-04: a cabin was one solid box with a door painted on it. Now it is a room: a floor, a roof, four
    #  thin walls, a doorway with a leaf of the door kit - src/npc/door.h - and what stands in it is really in it.)
    wt = 0.07
    nwin = int(L / 2.4)
    du = -hl + 1.0 + (nwin // 2) * (L - 2.0) / max(nwin - 1, 1)
    fr.box('q_cabin_d', (-hl, -hw, 0.0), (hl, hw, 0.2)); fr.collide((-hl, -hw, 0.0), (hl, hw, 0.2))
    fr.box('q_cabin', (-hl, -hw, Hh - 0.14), (hl, hw, Hh)); fr.collide((-hl, -hw, Hh - 0.14), (hl, hw, Hh))
    walls = [((-hl, hw - wt, 0.2), (hl, hw, Hh - 0.14)), ((-hl, -hw + wt, 0.2), (-hl + wt, hw - wt, Hh - 0.14)), ((hl - wt, -hw + wt, 0.2), (hl, hw - wt, Hh - 0.14))]
    if door: walls += [((-hl, -hw, 0.2), (du - 0.48, -hw + wt, Hh - 0.14)), ((du + 0.48, -hw, 0.2), (hl, -hw + wt, Hh - 0.14)), ((du - 0.48, -hw, 2.22), (du + 0.48, -hw + wt, Hh - 0.14))]
    else: walls.append(((-hl, -hw, 0.2), (hl, -hw + wt, Hh - 0.14)))
    for (a, b) in walls: fr.box('q_cabin', a, b); fr.collide(a, b)
    fr.box('q_desk', (-hl + wt, -hw + wt, 0.2), (hl - wt, hw - wt, 0.215))                                # a vinyl floor
    fr.box('q_cabin_d', (-hl - 0.05, -hw - 0.05, Hh - 0.12), (hl + 0.05, hw + 0.05, Hh + 0.05))      # the roof's lip
    fr.box('q_cabin_d', (-hl - 0.04, -hw - 0.04, -0.05), (hl + 0.04, hw + 0.04, 0.18))                # the base frame
    for sx in (-hl, hl):
        for sy in (-hw, hw):
            fr.box('q_cabin_d', (sx - 0.12, sy - 0.12, 0.0), (sx + 0.12, sy + 0.12, Hh + 0.05))       # corner posts
    for k in range(nwin):
        u = -hl + 1.0 + k * (L - 2.0) / max(nwin - 1, 1)
        if door and k == nwin // 2: continue
        fr.box('q_paint_w', (u - 0.62, -hw - 0.06, 1.0), (u + 0.62, -hw - 0.01, 2.05))
        fr.box('q_glass', (u - 0.55, -hw - 0.07, 1.07), (u + 0.55, -hw - 0.05, 1.98))
        fr.box('q_paint_w', (u - 0.02, -hw - 0.08, 1.07), (u + 0.02, -hw - 0.06, 1.98))
        for g in range(5):                                                                            # the security grille
            fr.box('q_steel', (u - 0.55 + 0.275 * g - 0.01, -hw - 0.13, 1.03), (u - 0.55 + 0.275 * g + 0.01, -hw - 0.11, 2.02))
    if door:
        u = -hl + 1.0 + (nwin // 2) * (L - 2.0) / max(nwin - 1, 1)
        for (a, b) in (((u - 0.53, 0.2), (u - 0.48, 2.27)), ((u + 0.48, 0.2), (u + 0.53, 2.27)), ((u - 0.53, 2.22), (u + 0.53, 2.27))):      # the frame
            fr.box('q_cabin_d', (a[0], -hw - 0.02, a[1]), (b[0], -hw + wt + 0.01, b[1]))
        fr.box('q_grate', (u - 0.6, -hw - 0.7, 0.0), (u + 0.6, -hw - 0.02, 0.1)); fr.collide((u - 0.6, -hw - 0.7, -0.2), (u + 0.6, -hw - 0.02, 0.1))        # a step
        h = fr((u - 0.48, -hw + 0.035, 0.2))
        put_door('cabin', 's', NPC, h, math.degrees(ang), 0.96, 2.02, -100.0, 0.9, 4.0, '#1c3a6e')
        fr.box('q_lamp_w', (u - 0.12, -hw - 0.2, 2.35), (u + 0.12, -hw - 0.05, 2.45))
    for k in range(2):                                                                                # the end windows
        fr.box('q_glass', (hl + 0.01, -0.6, 1.07), (hl + 0.05, 0.6, 1.98))
    fr.box('q_steel', (hl - 1.0, hw, 1.8), (hl - 0.3, hw + 0.4, 2.3))                                # an air conditioner
    return fr


def office(x, y):
    """Two portacabins stacked, a third beside them, a stair and a landing with rails, a container
    store, the site's sign; a car park for the staff."""
    # (game x -392 .. -378, z 360 .. 366: the yard's north-east)
    lo = portacabin(x, y, 0.0, 0.0)
    portacabin(x, y, 2.85, 0.0)
    portacabin(x + 10.6, y, 0.0, 0.0, L=7.2)
    # the stair to the upper cabin's door and its landing
    for k in range(14):
        z = 0.2 * (k + 1)
        box('q_grate', (x - 4.9 + 0.25 * k, y - 2.6, z - 0.03), (x - 4.6 + 0.25 * k, y - 1.6, z))
        collide((x - 4.9 + 0.25 * k, y - 2.6, z - 0.2), (x - 4.6 + 0.25 * k, y - 1.6, z))
    box('q_grate', (x - 1.4, y - 2.8, 2.82), (x + 1.4, y - 1.55, 2.88)); collide((x - 1.4, y - 2.8, 2.7), (x + 1.4, y - 1.5, 2.88))
    # the third cabin is the mess room: a table, two benches, lockers, a kettle's shelf
    mx = x + 10.6
    box('q_desk', (mx - 1.0, y - 0.1, 0.92), (mx + 1.0, y + 0.6, 0.96)); collide((mx - 1.0, y - 0.1, 0.2), (mx + 1.0, y + 0.6, 0.96))
    for lx in (mx - 0.9, mx + 0.9): box('q_steel', (lx - 0.03, y - 0.05, 0.2), (lx + 0.03, y + 0.55, 0.92))
    for by in (y - 0.5, y + 0.85): box('q_desk', (mx - 0.9, by, 0.62), (mx + 0.9, by + 0.3, 0.66))
    for k in range(4): box('q_cabin_d', (mx + 1.9 + 0.38 * k, y + 0.95, 0.2), (mx + 2.26 + 0.38 * k, y + 1.4, 2.0))
    collide((mx + 1.9, y + 0.95, 0.2), (mx + 3.42, y + 1.43, 2.0))
    LIGHTS_IN.append((mx, y, 2.5, 0.7))
    for xs in (x - 1.4, x + 1.4):
        beam('q_steel_y', (xs, y - 2.8, 0.0), (xs, y - 2.8, 2.85), 0.1)
    beam('q_paint_y', (x - 4.9, y - 2.6, 1.0), (x - 1.4, y - 2.6, 3.85), 0.05)
    beam('q_paint_y', (x - 1.4, y - 2.8, 3.85), (x + 1.4, y - 2.8, 3.85), 0.05)
    beam('q_paint_y', (x + 1.4, y - 2.8, 3.85), (x + 1.4, y - 1.55, 3.85), 0.05)
    for xs in (x - 1.4, x - 0.5, x + 0.5, x + 1.4):
        beam('q_paint_y', (xs, y - 2.8, 2.88), (xs, y - 2.8, 3.85), 0.04)
    # inside: desks and seats (the people: desk seats; a lamp each cabin)
    for (cx, cz) in ((x - 2.5, 0.0), (x + 2.0, 0.0), (x - 2.0, 2.85)):
        box('q_desk', (cx - 0.8, y + 0.4, cz + 0.72), (cx + 0.8, y + 1.2, cz + 0.76))
        for lx in (cx - 0.75, cx + 0.75):
            box('q_steel', (lx - 0.03, y + 0.45, cz + 0.18), (lx + 0.03, y + 1.15, cz + 0.72))
        box('q_screen', (cx - 0.25, y + 0.95, cz + 0.76), (cx + 0.25, y + 1.0, cz + 1.1))
        SEATS.append(('desk', cx, y + 0.0, cz + 0.45, 0.0, 1.0))
        LIGHTS_IN.append((cx, y, cz + 2.5, 0.8))
    SHELTERS.append((x - 4.8, y - 1.5, x + 4.8, y + 1.5, 5.7))
    SHELTERS.append((x + 6.8, y - 1.5, x + 14.4, y + 1.5, 2.85))
    # a shipping container used as the store, its doors open
    cx0 = x - 9.0
    box('q_cont', (cx0 - 6.06, y - 1.22, 0.0), (cx0 + 0.0, y + 1.22, 2.59)); collide((cx0 - 6.06, y - 1.22, 0.0), (cx0, y + 1.22, 2.59))
    for k in range(20):
        u = cx0 - 6.0 + 0.3 * k
        box('q_cont_d', (u, y - 1.26, 0.2), (u + 0.12, y - 1.22, 2.4))
        box('q_cont_d', (u, y + 1.22, 0.2), (u + 0.12, y + 1.26, 2.4))
    # the people outside: by the door, at the cabins' end, at the store
    SPOTS.append(('group', x - 2.0, y - 3.6, 0.0, 0.0, 1.0)); SPOTS.append(('group', x - 0.8, y - 4.2, 0.0, -1.0, 0.5))
    SPOTS.append(('group', x - 2.6, y - 4.8, 0.0, 0.5, 1.0))
    SPOTS.append(('tech', cx0 - 3.0, y - 2.2, 0.0, 0.0, 1.0))
    NODES.append(('off', x, y - 3.5, 0.0)); NODES.append(('store', cx0 - 3.0, y - 3.0, 0.0))
    LINKS.append(('off', 'store'))


def site_sign(x, y):
    """The board at the gate, facing the road (east)."""
    box('q_steel', (x - 0.05, y - 2.6, 0.0), (x + 0.05, y - 2.45, 3.3)); box('q_steel', (x - 0.05, y + 2.45, 0.0), (x + 0.05, y + 2.6, 3.3))
    box('q_paint_g', (x - 0.04, y - 2.8, 1.6), (x + 0.04, y + 2.8, 3.2))
    box('q_paint_w', (x + 0.04, y - 2.7, 1.7), (x + 0.06, y + 2.7, 3.1))
    text('q_paint_g', 'SANDSTONE QUARRY', 0.42, (x + 0.07, y, 2.55), 'E', 0.01)
    text('q_paint_r', 'HARD HATS AND HI-VIS', 0.22, (x + 0.07, y, 2.05), 'E', 0.01)
    text('q_paint_r', 'BEYOND THIS POINT', 0.22, (x + 0.07, y, 1.78), 'E', 0.01)
    collide((x - 0.1, y - 2.8, 0.0), (x + 0.1, y + 2.8, 3.3))


# ------------------------------------------------------------------ the weighbridge
def weighbridge(x, y):
    """An 18 m steel deck flush with concrete approaches, its kerbs, the weigh office on the south
    side with a window to the deck, a traffic light each way, a reader on a post."""
    box('q_concrete', (x - 13.0, y - 2.4, -0.4), (x + 13.0, y + 2.4, 0.03))
    box('q_plate', (x - 9.0, y - 1.6, 0.03), (x + 9.0, y + 1.6, 0.06))
    for k in range(7):
        box('q_steel', (x - 9.0 + 3.0 * k - 0.02, y - 1.6, 0.06), (x - 9.0 + 3.0 * k + 0.02, y + 1.6, 0.065))
    for s in (-1, 1):
        box('q_paint_y', (x - 9.0, y + s * 1.75 - 0.15, 0.03), (x + 9.0, y + s * 1.75 + 0.15, 0.3))             # kerbs
        for k in range(10):
            box('q_paint_k', (x - 9.0 + 1.8 * k, y + s * 1.75 - 0.152, 0.03), (x - 8.1 + 1.8 * k, y + s * 1.75 + 0.152, 0.302))
    # the weigh office (south = -Y side in Blender is +z in game: game z 405 -> Blender Y -15)
    oy = y - 4.4
    portacabin(x, oy, 0.0, 0.0, L=4.8, W=2.6)
    box('q_glass', (x - 1.5, oy + 1.29, 1.0), (x + 1.5, oy + 1.33, 2.05))
    LIGHTS_IN.append((x, oy, 2.5, 0.7))
    SEATS.append(('desk', x, oy + 0.4, 0.45, 0.0, 1.0))
    box('q_desk', (x - 1.2, oy + 0.8, 0.72), (x + 1.2, oy + 1.2, 0.76))
    box('q_screen', (x - 0.3, oy + 0.9, 0.76), (x + 0.3, oy + 0.95, 1.1))
    # the traffic lights and the card reader
    for s, xx in ((-1, x - 10.5), (1, x + 10.5)):
        box('q_steel', (xx - 0.05, y - 2.1, 0.0), (xx + 0.05, y - 2.0, 2.6))
        box('q_paint_b', (xx - 0.18, y - 2.2, 2.0), (xx + 0.18, y - 1.9, 2.9))
        box('q_lamp_r', (xx + s * 0.19 - 0.01, y - 2.12, 2.6), (xx + s * 0.19 + 0.01, y - 1.98, 2.75))
        box('q_lamp_g', (xx + s * 0.19 - 0.01, y - 2.12, 2.25), (xx + s * 0.19 + 0.01, y - 1.98, 2.4))
    box('q_steel', (x + 6.0, y - 2.1, 0.0), (x + 6.1, y - 2.0, 1.3)); box('q_paint_b', (x + 5.9, y - 2.2, 1.3), (x + 6.2, y - 1.9, 1.7))
    SPOTS.append(('tech', x - 3.4, oy + 1.6, 0.0, 0.0, 1.0))


# ------------------------------------------------------------------ the fuel tank
def fuel_tank(x, y):
    """A horizontal diesel tank on saddles in a concrete bund, a pump on a stand, a hose reel,
    a ladder and a walkway on top, warning signs."""
    box('q_concrete', (x - 5.2, y - 2.4, -0.3), (x + 5.2, y + 2.4, 0.15))
    for s in (-1, 1):
        box('q_concrete', (x - 5.2, y + s * 2.4 - 0.1, 0.0), (x + 5.2, y + s * 2.4 + 0.1, 1.0))
        box('q_concrete', (x + s * 5.2 - 0.1, y - 2.4, 0.0), (x + s * 5.2 + 0.1, y + 2.4, 1.0))
    collide((x - 5.3, y - 2.5, 0.0), (x + 5.3, y + 2.5, 1.0))
    for u in (-2.8, 0.0, 2.8):
        box('q_concrete', (x + u - 0.3, y - 1.2, 0.15), (x + u + 0.3, y + 1.2, 0.9))
    cyl('q_tank', (x - 4.0, y, 2.15), (x + 4.0, y, 2.15), 1.25, 24)
    for u in (-3.0, 0.0, 3.0):
        cyl('q_steel', (x + u - 0.05, y, 2.15), (x + u + 0.05, y, 2.15), 1.27, 24, False)
    collide((x - 4.0, y - 1.25, 0.9), (x + 4.0, y + 1.25, 3.4))
    box('q_grate', (x - 1.0, y - 0.6, 3.4), (x + 1.0, y + 0.6, 3.45))
    for k in range(11):
        box('q_steel', (x + 4.3, y - 0.3, 0.3 * k + 0.2), (x + 4.35, y + 0.3, 0.3 * k + 0.24))
    box('q_steel', (x + 4.3, y - 0.32, 0.0), (x + 4.36, y - 0.28, 3.5)); box('q_steel', (x + 4.3, y + 0.28, 0.0), (x + 4.36, y + 0.32, 3.5))
    box('q_paint_r', (x - 1.0, y - 2.9, 0.0), (x - 0.3, y - 2.5, 1.5))                         # the pump
    box('q_screen', (x - 0.9, y - 2.92, 1.1), (x - 0.4, y - 2.9, 1.35))
    cyl('q_rubber', (x - 0.65, y - 2.95, 1.2), (x - 0.65, y - 3.1, 0.6), 0.03, 6)
    text('q_paint_k', 'DIESEL', 0.45, (x, y - 1.27, 2.0), 'S', 0.01)
    SPOTS.append(('tech', x - 0.6, y - 3.6, 0.0, 0.0, 1.0))


# ------------------------------------------------------------------ the floodlight masts
def mast(x, y, aim_x, aim_y, h=18.0):
    """A tapering steel mast on a concrete base, a frame of four floodlights at the top aimed at
    (aim_x, aim_y), a ladder with a cage."""
    box('q_concrete', (x - 0.9, y - 0.9, -0.3), (x + 0.9, y + 0.9, 0.4))
    cyl('q_galv', (x, y, 0.4), (x, y, h), 0.28, 12, True, 0.14)
    collide((x - 0.9, y - 0.9, 0.0), (x + 0.9, y + 0.9, h))
    ang = math.atan2(aim_y - y, aim_x - x)
    fr = Frame(x, y, h, ang)
    fr.box('q_galv', (-0.2, -1.6, -0.1), (0.2, 1.6, 0.05))
    fr.box('q_galv', (-0.2, -1.6, -0.9), (0.2, 1.6, -0.8))
    for v in (-1.2, -0.4, 0.4, 1.2):
        for zz in (-0.45,):
            # a lamp: a box tilted down toward the pit, its face the light
            fr.box('q_paint_k', (0.2, v - 0.33, zz - 0.3), (0.55, v + 0.33, zz + 0.3))
            fr.quad('q_lamp_w', (0.56, v - 0.28, zz - 0.25), (0.62, v + 0.28, zz - 0.25), (0.62, v + 0.28, zz + 0.2), (0.56, v - 0.28, zz + 0.25)) if False else \
                fr.box('q_lamp_w', (0.55, v - 0.28, zz - 0.25), (0.58, v + 0.28, zz + 0.25))
    for k in range(int(h / 0.35)):
        box('q_galv', (x + 0.3, y - 0.2, 0.4 + 0.35 * k), (x + 0.33, y + 0.2, 0.43 + 0.35 * k))
    LIGHTS.append((x + 1.2 * math.cos(ang), y + 1.2 * math.sin(ang), h - 0.5))


# ------------------------------------------------------------------ the machines
def tyre(fr, c, r, w, axis_y=True, g='q_tyre', lugs=16):
    cx, cy, cz = c
    if axis_y:
        fr.cyl(g, (cx, cy - w * 0.5, cz), (cx, cy + w * 0.5, cz), r, 24)
        fr.cyl('q_paint_y', (cx, cy - w * 0.52, cz), (cx, cy + w * 0.52, cz), r * 0.55, 18)
        for k in range(lugs):
            a = TAU * k / lugs
            for s in (-1, 1):
                p0 = (cx + r * math.cos(a), cy + s * w * 0.1, cz + r * math.sin(a))
                p1 = (cx + (r + 0.06) * math.cos(a + 0.08 * s), cy + s * w * 0.48, cz + (r + 0.06) * math.sin(a + 0.08 * s))
                fr.beam(g, p0, p1, 0.12, 0.1)
    else:
        fr.cyl(g, (cx - w * 0.5, cy, cz), (cx + w * 0.5, cy, cz), r, 24)
        fr.cyl('q_paint_y', (cx - w * 0.52, cy, cz), (cx + w * 0.52, cy, cz), r * 0.55, 18)
        for k in range(lugs):
            a = TAU * k / lugs
            for s in (-1, 1):
                p0 = (cx + s * w * 0.1, cy + r * math.cos(a), cz + r * math.sin(a))
                p1 = (cx + s * w * 0.48, cy + (r + 0.06) * math.cos(a + 0.08 * s), cz + (r + 0.06) * math.sin(a + 0.08 * s))
                fr.beam(g, p0, p1, 0.12, 0.1)


def cab(fr, x0, x1, y0, y1, z0, z1, g='q_yellow'):
    """A machine's cab: corner posts, glass all round, a roof."""
    for x in (x0, x1):
        for y in (y0, y1):
            fr.box(g, (x - 0.06, y - 0.06, z0), (x + 0.06, y + 0.06, z1))
    fr.box(g, (x0 - 0.08, y0 - 0.08, z1), (x1 + 0.08, y1 + 0.08, z1 + 0.12))
    fr.box('q_black', (x0, y0, z0), (x1, y1, z0 + 0.5))
    fr.box('q_glass', (x0 + 0.04, y0 + 0.04, z0 + 0.5), (x1 - 0.04, y1 - 0.04, z1))
    fr.box('q_seat', ((x0 + x1) / 2 - 0.25, (y0 + y1) / 2 - 0.25, z0 + 0.4), ((x0 + x1) / 2 + 0.25, (y0 + y1) / 2 + 0.25, z0 + 0.55))
    fr.box('q_lamp_a', ((x0 + x1) / 2 - 0.1, (y0 + y1) / 2 - 0.1, z1 + 0.12), ((x0 + x1) / 2 + 0.1, (y0 + y1) / 2 + 0.1, z1 + 0.3))     # the beacon


def excavator(x, y, ang, swing=0.0):
    """A 40-tonne tracked excavator: tracks with shoes, rollers and sprockets, the turntable, the upper
    house with its counterweight and engine cover, the cab on the left, the boom, the stick, the
    bucket with teeth, the cylinders."""
    fr = Frame(x, y, 0.0, ang)
    # the undercarriage (along local X)
    for s in (-1, 1):
        yc = s * 1.45
        fr.box('q_steel', (-2.3, yc - 0.35, 0.25), (2.3, yc + 0.35, 0.95))
        fr.cyl('q_steel', (-2.3, yc - 0.33, 0.6), (-2.3, yc + 0.33, 0.6), 0.45, 16)
        fr.cyl('q_steel', (2.3, yc - 0.33, 0.6), (2.3, yc + 0.33, 0.6), 0.45, 16)
        for k in range(36):                                                              # the shoes, round the loop
            if k < 14: px, pz, nz = -2.3 + 4.6 * k / 13, 0.08, 0
            elif k < 18: a = math.pi * (k - 14) / 4; px, pz = 2.3 + 0.52 * math.sin(a), 0.6 - 0.52 * math.cos(a)
            elif k < 32: px, pz = 2.3 - 4.6 * (k - 18) / 13, 1.12
            else: a = math.pi * (k - 32) / 4; px, pz = -2.3 - 0.52 * math.sin(a), 0.6 + 0.52 * math.cos(a)
            fr.box('q_track', (px - 0.17, yc - 0.42, pz - 0.06), (px + 0.17, yc + 0.42, pz + 0.06))
        for k in range(7):
            fr.cyl('q_steel', (-1.8 + 0.6 * k, yc - 0.3, 0.28), (-1.8 + 0.6 * k, yc + 0.3, 0.28), 0.16, 10)
    fr.box('q_steel', (-1.2, -1.1, 0.6), (1.2, 1.1, 1.05))
    fr.collide((-2.9, -1.9, 0.0), (2.9, 1.9, 1.2))
    # the upper structure, turned by `swing`
    up = Frame(x, y, 1.15, ang + swing)
    up.cyl('q_steel', (0.0, 0.0, 0.0), (0.0, 0.0, 0.25), 1.1, 24)
    up.box('q_yellow', (-2.9, -1.5, 0.25), (1.2, 1.5, 1.4))
    up.box('q_yellow', (-3.5, -1.5, 0.35), (-2.9, 1.5, 1.55))                       # counterweight
    up.box('q_black', (-3.55, -1.3, 0.6), (-3.5, 1.3, 1.2))
    up.box('q_yellow', (-2.8, -1.5, 1.4), (-0.6, 0.2, 2.1))                         # engine cover
    for k in range(8):
        up.box('q_black', (-2.6 + 0.25 * k, -1.52, 1.5), (-2.5 + 0.25 * k, -1.5, 2.0))
    up.cyl('q_steel', (-2.2, -0.8, 2.1), (-2.2, -0.8, 2.9), 0.09, 8)                 # exhaust
    up.box('q_galv', (-2.8, -1.55, 2.1), (-0.6, -1.5, 2.6))                          # handrail
    cab(up, -0.6, 1.2, 0.45, 1.5, 1.4, 3.3)
    # the boom (two plates), the stick, the bucket; the cylinders
    bf = (1.0, -0.3, 1.6)                                                            # the boom's foot
    bk = (4.4, -0.3, 4.6)                                                            # its knee
    bt = (6.6, -0.3, 3.9)                                                            # its tip
    for s in (-0.28, 0.28):
        up.beam('q_yellow', (bf[0], bf[1] + s, bf[2]), (bk[0], bk[1] + s, bk[2]), 0.12, 0.8)
        up.beam('q_yellow', (bk[0], bk[1] + s, bk[2]), (bt[0], bt[1] + s, bt[2]), 0.12, 0.6)
    up.box('q_yellow', (bf[0] - 0.2, -0.6, bf[2] - 0.5), (bf[0] + 0.4, 0.0, bf[2] + 0.4))
    st = (7.3, -0.3, 0.9)                                                            # the stick's foot (the bucket's pin)
    up.beam('q_yellow', (bt[0] - 0.4, -0.3, bt[2] + 0.6), st, 0.45, 0.55)
    up.cyl('q_chrome', (1.3, -0.3, 1.3), (3.6, -0.3, 3.0), 0.1, 10)                 # boom cylinder
    up.cyl('q_yellow', (1.3, -0.3, 1.3), (2.6, -0.3, 2.25), 0.16, 10)
    up.cyl('q_chrome', (4.6, -0.3, 5.1), (6.3, -0.3, 4.6), 0.09, 10)                # stick cylinder
    up.cyl('q_yellow', (4.6, -0.3, 5.1), (5.5, -0.3, 4.85), 0.15, 10)
    up.cyl('q_rubber', (2.0, -0.05, 2.6), (6.2, -0.05, 4.4), 0.04, 6)                # hoses
    # the bucket: a curved back, sides, teeth
    bu = Frame(0, 0, 0, 0)
    pin = up(st)
    for i in range(6):
        a0, a1 = math.radians(-40 + 25 * i), math.radians(-40 + 25 * (i + 1))
        for s in (-1, 1): pass
        p = [Vector(up((st[0] + 0.3 + 1.1 * math.cos(a0), st[1] + yy, st[2] - 0.2 - 1.1 * math.sin(a0)))) for yy in (-0.85, 0.85)]
        q = [Vector(up((st[0] + 0.3 + 1.1 * math.cos(a1), st[1] + yy, st[2] - 0.2 - 1.1 * math.sin(a1)))) for yy in (-0.85, 0.85)]
        quad2('q_steel', p[0], p[1], q[1], q[0])
    for yy in (-0.85, 0.85):
        poly = [up((st[0] + 0.3 + 1.1 * math.cos(math.radians(-40 + 25 * i)), st[1] + yy, st[2] - 0.2 - 1.1 * math.sin(math.radians(-40 + 25 * i)))) for i in range(7)]
        for i in range(6): tri('q_yellow', up((st[0] + 0.3, st[1] + yy, st[2] - 0.2)), poly[i], poly[i + 1]); tri('q_yellow', up((st[0] + 0.3, st[1] + yy, st[2] - 0.2)), poly[i + 1], poly[i])
    for k in range(5):
        yy = -0.7 + 0.35 * k
        tip = (st[0] + 0.3 + 1.1 * math.cos(math.radians(110)), st[1] + yy, st[2] - 0.2 - 1.1 * math.sin(math.radians(110)))
        up.beam('q_steel', tip, (tip[0] - 0.25, tip[1], tip[2] - 0.2), 0.12, 0.08)
    up.collide((-3.6, -1.6, 0.0), (1.3, 1.6, 2.2))
    NOISES.append(('excavator', x, y, 2.0))


def wheel_loader(x, y, ang, lift=0.6):
    """A big wheel loader: articulated, the front frame with the lift arms and a 5 m3 bucket, the
    rear frame with the engine and counterweight, the cab over the joint, four big lugged tyres."""
    fr = Frame(x, y, 0.0, ang)
    R = 0.95
    for xx in (-1.6, 1.6):
        for s in (-1, 1):
            tyre(fr, (xx, s * 1.05, R), R, 0.75)
    fr.box('q_yellow', (0.0, -0.75, 0.6), (2.6, 0.75, 1.6))                       # front frame
    fr.box('q_yellow', (-3.6, -0.95, 0.6), (-0.2, 0.95, 1.7))                     # rear frame
    fr.box('q_yellow', (-3.4, -0.9, 1.7), (-1.0, 0.9, 2.5))                       # engine hood
    for k in range(7): fr.box('q_black', (-3.3 + 0.32 * k, -0.92, 1.8), (-3.15 + 0.32 * k, -0.9, 2.4))
    fr.box('q_yellow', (-4.1, -1.0, 0.7), (-3.6, 1.0, 1.9))                       # counterweight
    fr.box('q_lamp_r', (-4.12, -0.9, 1.6), (-4.1, -0.7, 1.75)); fr.box('q_lamp_r', (-4.12, 0.7, 1.6), (-4.1, 0.9, 1.75))
    fr.cyl('q_steel', (-2.0, 0.5, 2.5), (-2.0, 0.5, 3.2), 0.08, 8)
    for s in (-1, 1):                                                              # fenders
        fr.box('q_yellow', (-2.6, s * 1.05 - 0.4, 2.0), (-0.7, s * 1.05 + 0.4, 2.08))
        fr.box('q_yellow', (0.9, s * 1.05 - 0.4, 2.0), (2.3, s * 1.05 + 0.4, 2.08))
    cab(fr, -1.0, 0.4, -0.75, 0.75, 1.7, 3.6)
    # the lift arms and the bucket (raised by `lift` m)
    for s in (-0.55, 0.55):
        fr.beam('q_yellow', (0.6, s, 1.7), (3.4, s, 1.0 + lift), 0.2, 0.45)
        fr.cyl('q_chrome', (0.9, s * 1.3, 1.1), (2.3, s * 1.3, 1.8 + lift * 0.5), 0.07, 8)
    fr.beam('q_yellow', (1.6, 0.0, 2.2), (3.0, 0.0, 1.8 + lift), 0.25, 0.3)
    bx, bz = 3.4, 0.4 + lift
    for i in range(5):
        a0, a1 = math.radians(-60 + 30 * i), math.radians(-60 + 30 * (i + 1))
        p0 = [fr((bx + 0.2 + 0.75 * math.cos(a0) * 0.8, yy, bz + 0.75 - 0.75 * math.sin(a0))) for yy in (-1.5, 1.5)]
        p1 = [fr((bx + 0.2 + 0.75 * math.cos(a1) * 0.8, yy, bz + 0.75 - 0.75 * math.sin(a1))) for yy in (-1.5, 1.5)]
        quad2('q_yellow', p0[0], p0[1], p1[1], p1[0])
    fr.box('q_steel', (bx + 0.6, -1.5, bz - 0.05), (bx + 1.2, 1.5, bz + 0.05))        # the cutting edge
    for s in (-1.5, 1.5):
        fr.box('q_yellow', (bx, s - 0.03, bz), (bx + 1.2, s + 0.03, bz + 1.3))
    fr.collide((-4.1, -1.5, 0.0), (4.6, 1.5, 2.6))
    NOISES.append(('loader', x, y, 1.5))


def haul_truck(x, y, ang, raised=0.0):
    """A 60-tonne rigid dump truck: two axles of huge tyres, a ribbed dump body sloping up to a
    canopy over the cab, the cab on a deck to the left, a ladder up the front, the radiator grille."""
    fr = Frame(x, y, 0.0, ang)
    R = 1.35
    for s in (-1, 1):
        tyre(fr, (2.6, s * 2.0, R), R, 0.95, lugs=20)
        tyre(fr, (-2.0, s * 1.55, R), R, 0.95, lugs=20)
        tyre(fr, (-2.0, s * 2.5, R), R, 0.95, lugs=20)
    fr.box('q_yellow', (-3.6, -1.0, 1.1), (3.9, 1.0, 2.0))                        # the frame
    fr.box('q_yellow', (2.2, -1.2, 2.0), (4.2, 1.2, 3.5))                         # the engine
    fr.box('q_black', (4.2, -1.1, 2.1), (4.25, 1.1, 3.4))                         # the grille
    for k in range(9): fr.box('q_steel', (4.25, -1.0 + 0.25 * k, 2.15), (4.28, -0.95 + 0.25 * k, 3.35))
    fr.box('q_yellow', (2.0, -2.6, 3.5), (4.4, 2.6, 3.65))                        # the deck
    for s in (-1, 1):
        fr.box('q_galv', (4.4, s * 2.6 - 0.03, 3.65), (2.0, s * 2.6 + 0.03, 4.6)) if False else fr.box('q_galv', (2.0, s * 2.58, 3.65), (4.4, s * 2.62, 4.6))
    cab(fr, 2.3, 4.0, 0.3, 2.5, 3.65, 5.6)
    for k in range(10):                                                            # the ladder
        fr.box('q_galv', (4.45, -0.6, 0.5 + 0.32 * k), (4.6, 0.6, 0.53 + 0.32 * k))
    fr.box('q_lamp_w', (4.26, -1.0, 3.0), (4.3, -0.6, 3.2)); fr.box('q_lamp_w', (4.26, 0.6, 3.0), (4.3, 1.0, 3.2))
    # the dump body: floor rising toward the front, sides, the canopy over the cab
    tip = Frame(x, y, 0.0, ang)
    def D(u, v, w):
        a = math.radians(raised); px, pz = -3.7, 2.2
        return (px + u * math.cos(a) - w * math.sin(a), v, pz + u * math.sin(a) + w * math.cos(a))
    L0, L1, H = 0.0, 6.2, 2.4
    tip.quad2('q_yellow', D(L0, -2.7, 0.0), D(L1, -2.7, 0.3), D(L1, 2.7, 0.3), D(L0, 2.7, 0.0))
    for s in (-1, 1):
        tip.quad2('q_yellow', D(L0, s * 2.7, 0.0), D(L1, s * 2.7, 0.3), D(L1, s * 2.9, H + 0.3), D(L0, s * 2.9, H))
        for k in range(6):
            u = L0 + 0.5 + k * 1.05
            tip.beam('q_yellow', D(u, s * 2.95, 0.2), D(u, s * 2.95, H), 0.15, 0.15)
    tip.quad2('q_yellow', D(L1, -2.9, 0.3), D(L1, 2.9, 0.3), D(L1 + 0.3, 2.9, H + 1.2), D(L1 + 0.3, -2.9, H + 1.2))
    tip.quad2('q_yellow', D(L1 + 0.3, -2.9, H + 1.2), D(L1 + 0.3, 2.9, H + 1.2), D(L1 + 2.8, 2.9, H + 1.4), D(L1 + 2.8, -2.9, H + 1.4))
    # a heaped load of broken stone
    if raised < 1.0:
        for k in range(18):
            u, v = RNG.uniform(0.6, 5.6), RNG.uniform(-2.2, 2.2)
            pp = tip(D(u, v, 0.4 + 0.9 * (1.0 - (v / 2.6) ** 2)))
            rock_block(pp[0], pp[1], pp[2] - 0.3, RNG.uniform(0.6, 1.2), RNG.uniform(0.5, 1.0), RNG.uniform(0.4, 0.8), RNG.uniform(0, TAU), 'q_block_raw')
    fr.collide((-4.0, -3.0, 0.0), (4.6, 3.0, 4.8))
    NOISES.append(('truck', x, y, 2.5))


# ------------------------------------------------------------------ blocks on pallets
def pallet(x, y, ang, block=True, h=0.75):
    fr = Frame(x, y, 0.0, ang)
    for k in range(5):
        fr.box('q_wood', (-0.6, -0.6 + 0.29 * k, 0.1), (0.6, -0.5 + 0.29 * k, 0.14))
    for k in range(3):
        fr.box('q_wood', (-0.6 + 0.55 * k, -0.6, 0.0), (-0.5 + 0.55 * k, 0.6, 0.1))
    if block:
        rock_block(*fr((0.0, 0.0, 0.14))[:2], 0.14, 1.1, 1.05, h, ang + RNG.uniform(-0.03, 0.03), 'q_block')


def block_yard(x0, y0, nx, ny):
    for i in range(nx):
        for j in range(ny):
            x, y = x0 + 1.6 * i, y0 - 1.6 * j
            if RNG.random() < 0.12: continue
            h = RNG.choice((0.6, 0.75, 0.9))
            pallet(x, y, 0.0, True, h)
            if RNG.random() < 0.45:                              # a second one on top
                fr = Frame(x, y, h + 0.14, 0.0)
                for k in range(5):
                    fr.box('q_wood', (-0.6, -0.6 + 0.29 * k, 0.1), (0.6, -0.5 + 0.29 * k, 0.14))
                for k in range(3):
                    fr.box('q_wood', (-0.6 + 0.55 * k, -0.6, 0.0), (-0.5 + 0.55 * k, 0.6, 0.1))
                rock_block(x, y, h + 0.28, 1.1, 1.05, RNG.choice((0.6, 0.75)), RNG.uniform(-0.03, 0.03), 'q_block')
    collide((x0 - 0.8, y0 - 1.6 * (ny - 1) - 0.8, 0.0), (x0 + 1.6 * (nx - 1) + 0.8, y0 + 0.8, 1.9))
    SPOTS.append(('tech', x0 - 1.6, y0 - 1.0, 0.0, 1.0, 0.0))


def raw_blocks(x, y, n, seed):
    R = random.Random(seed)
    for k in range(n):
        bx, by, sx, sy, sz = x + R.uniform(-6, 6), y + R.uniform(-3, 3), R.uniform(1.6, 2.8), R.uniform(1.2, 1.8), R.uniform(1.0, 1.5)
        stone_in_ground(bx, by, 0.0, sx, sy, sz, R.uniform(-0.3, 0.3), 0.22 * sz, 0.16 * sz)


# ------------------------------------------------------------------ the place
def yard_edge_bund(x0, y0, x1, y1):
    """A low bund of earth along an edge (keeps the lorries off the drop), with posts."""
    L = math.hypot(x1 - x0, y1 - y0)
    n = max(2, int(L / 3.0))
    for k in range(n):
        t0, t1 = k / n, (k + 1) / n
        a = (x0 + (x1 - x0) * t0, y0 + (y1 - y0) * t0); b = (x0 + (x1 - x0) * t1, y0 + (y1 - y0) * t1)
        d = Vector((b[0] - a[0], b[1] - a[1], 0.0)).normalized(); s = Vector((-d.y, d.x, 0.0))
        h = 1.2 + 0.2 * math.sin(k * 1.7)
        for side in (-1, 1):
            quad('q_spoil', (a[0] + s.x * side * 1.6, a[1] + s.y * side * 1.6, -0.1), (b[0] + s.x * side * 1.6, b[1] + s.y * side * 1.6, -0.1),
                 (b[0] + s.x * side * 0.3, b[1] + s.y * side * 0.3, h), (a[0] + s.x * side * 0.3, a[1] + s.y * side * 0.3, h)) if side > 0 else \
                quad('q_spoil', (a[0] + s.x * side * 0.3, a[1] + s.y * side * 0.3, h), (b[0] + s.x * side * 0.3, b[1] + s.y * side * 0.3, h),
                     (b[0] + s.x * side * 1.6, b[1] + s.y * side * 1.6, -0.1), (a[0] + s.x * side * 1.6, a[1] + s.y * side * 1.6, -0.1))
        quad('q_spoil', (a[0] + s.x * 0.3, a[1] + s.y * 0.3, h), (b[0] + s.x * 0.3, b[1] + s.y * 0.3, h), (b[0] - s.x * 0.3, b[1] - s.y * 0.3, h), (a[0] - s.x * 0.3, a[1] - s.y * 0.3, h))
        collide((min(a[0], b[0]) - 1.0, min(a[1], b[1]) - 1.0, 0.0), (max(a[0], b[0]) + 1.0, max(a[1], b[1]) + 1.0, h))


# THE PLANT (game coordinates in the comments): the crusher at (-462, 368), the screen at (-438, 368),
# the stockpiles along the yard's south side at z 410 - 414, the lorries' lanes between (z 388 in,
# z 400 out), the office at (-388, 363), the fuel tank at (-412, 362), the weighbridge on the out
# lane at x -363, the blocks in the south-east corner.
CR = B(-462.0, 368.0); SC = B(-438.0, 368.0)
crusher(*CR)
control_cabin(*B(-468.0, 361.0))
screen_tower(*SC)
conveyor((CR[0] + 3.0, CR[1], 1.6), (SC[0] - 2.4, SC[1], 9.4), 1.0)                       # crusher -> screen
# three stacker conveyors from the screen's chutes south over the in-lane to the cone stockpiles
PILES = [(-458.0, 412.0, 7.5, 5.4, 'q_sand'), (-440.0, 413.0, 7.0, 5.0, 'q_gravel'), (-422.0, 412.0, 6.5, 4.6, 'q_sand_c')]
for k, (px, pz, r, h, g) in enumerate(PILES):
    P = B(px, pz)
    stockpile(P[0], P[1], r, h, g, seed=k * 7 + 1)
    chute = (SC[0] - 1.6 + 1.8 * k, SC[1] - 0.8, 5.2)
    conveyor(chute, (P[0], P[1] + 1.0, h + 1.6), 0.8)
# a fourth, a low radial stacker, and a small pile of oversize by the crusher
stockpile(*B(-474.0, 381.0), 3.2, 2.2, 'q_gravel', seed=31, lump=0.2, bites=1, bite_dir=0.0)
# THE OFFICE, the fuel tank, the sign at the gate, the weighbridge
office(*B(-386.0, 363.0))
fuel_tank(*B(-410.0, 362.0))
site_sign(*B(-347.0, 378.0))
weighbridge(*WEIGH)
# the blocks: cut blocks on pallets in rows, the yard's south-east corner
block_yard(*B(-404.0, 409.0), 10, 5)
# a skip and some drums by the office
box('q_paint_g', B(-372.0, 358.0) + (0.0,), B(-368.0, 360.0) + (1.4,)) if False else None
SK = B(-370.0, 359.0)
box('q_paint_g', (SK[0] - 2.0, SK[1] - 1.0, 0.0), (SK[0] + 2.0, SK[1] + 1.0, 1.5)); collide((SK[0] - 2.0, SK[1] - 1.0, 0.0), (SK[0] + 2.0, SK[1] + 1.0, 1.5))
for k in range(4):
    cyl('q_drum', (SK[0] - 3.0 - 0.65 * k, SK[1] + 0.4, 0.0), (SK[0] - 3.0 - 0.65 * k, SK[1] + 0.4, 0.9), 0.29, 12)
# THE MACHINES: the wheel loader between the stockpiles and the loading bay, its bucket up;
# the excavator at the pit's south-west face with the haul truck under it; another loader at the
# crusher's feed
wheel_loader(*B(-445.0, 407.5), math.radians(90.0), lift=2.4)
excavator(*B(-545.0, 463.0), math.radians(-90.0), swing=math.radians(150.0))
haul_truck(*B(-552.0, 452.0), math.radians(0.0))
wheel_loader(*B(-480.0, 372.0), math.radians(0.0), lift=0.4)
# the pit floor: spoil heaps at its west end, raw blocks by the face, a bund along the floor's open edge
mound(*B(-575.0, 425.0), 11.0, 7.0, 4.2, seed=3)
mound(*B(-568.0, 446.0), 8.0, 6.0, 3.2, seed=5)
raw_blocks(*B(-520.0, 464.0), 7, 13)
raw_blocks(*B(-588.0, 460.0), 4, 17)
# THE FLOODLIGHTS: four round the yard, three in the pit
for (gx, gz, ax, az) in ((-472.0, 357.0, -445.0, 385.0), (-343.0, 357.0, -380.0, 390.0), (-343.0, 419.0, -380.0, 400.0), (-470.0, 419.0, -440.0, 400.0),
                         (-484.0, 466.0, -530.0, 440.0), (-588.0, 402.0, -540.0, 440.0), (-586.0, 468.0, -540.0, 440.0)):
    M = B(gx, gz); A = B(ax, az)
    mast(M[0], M[1], A[0], A[1])
# the people: at the plant, the loader's bay, the excavator, the stockpiles
SPOTS.append(('tech', CR[0] + 3.0, CR[1] - 4.0, 0.0, 0.0, 1.0))
SPOTS.append(('tech', SC[0] + 3.4, SC[1] - 2.5, 0.0, -1.0, 0.0))
SPOTS.append(('tech', *B(-430.0, 394.0), 0.0, 0.0, 1.0))
SPOTS.append(('tech', *B(-536.0, 456.0), 0.0, -1.0, -0.5))
SPOTS.append(('group', *B(-430.0, 362.0), 0.0, 1.0, 0.0)); SPOTS.append(('group', *B(-428.6, 361.6), 0.0, -1.0, 0.0))
NODES.append(('plant', *B(-445.0, 362.0), 0.0)); LINKS.append(('plant', 'off'))
SHELTERS.append((CR[0] - 4.0, CR[1] - 3.0, CR[0] + 2.0, CR[1] + 3.0, 8.0))


# ------------------------------------------------------------------ write it out
tris = sum(len(v) // 3 for v in G.values())
with open(os.path.join(OUT, 'quarry.mesh'), 'w') as f:
    for g, v in G.items():
        if not v: continue
        f.write('mesh %s %d\n' % (g, len(v) // 3))
        for p, n, uv in v:
            f.write('%.4f %.4f %.4f %.3f %.3f %.3f %.4f %.4f\n' % (p.x, p.z, -p.y, n.x, n.z, -n.y, uv[0], uv[1]))
def yaw(fx, fy): return math.atan2(fx, fy)        # the game's yaw of a way of facing (0 = north, toward -z)
write_doors(os.path.join(OUT, 'quarry.doors'), "the quarry's doors (tools/quarry/make_quarry.py)")
with open(os.path.join(OUT, 'quarry.col'), 'w') as f:
    f.write('# quarry.mesh: colliders, lights, roofs, what makes a noise - game space (x east, y up, z south), from its origin (engine/quarry.h kOriginX/Z, kF)\n')
    for lo, hi in COL:
        f.write('box %.3f %.3f %.3f %.3f %.3f %.3f\n' % (lo[0], lo[2], -hi[1], hi[0], hi[2], -lo[1]))
    for p in LIGHTS: f.write('light %.3f %.3f %.3f\n' % (p[0], p[2], -p[1]))
    for p in LIGHTS_IN: f.write('lightin %.3f %.3f %.3f %.2f\n' % (p[0], p[2], -p[1], p[3] if len(p) > 3 else 1.0))
    for (x0, y0, x1, y1, top) in SHELTERS: f.write('shelter %.3f %.3f %.3f %.3f %.3f 10\n' % (x0, -y1, x1, -y0, top))
    for (k, x, y, z) in NOISES: f.write('noise %s %.3f %.3f %.3f\n' % (k, x, z, -y))
with open(os.path.join(OUT, 'quarry.nav'), 'w') as f:
    f.write('# quarry: where its people sit, stand and walk - game space (x east, y up, z south), from its origin (engine/quarry.h)\n')
    f.write('dress worker\n')
    for s in SEATS:
        k, x, y, z, fx, fy = s[:6]
        f.write('seat %s %.3f %.3f %.3f %.4f\n' % (k, x, z, -y, yaw(fx, fy)))
    for (nm, x, y, z) in NODES: f.write('node %s %.3f %.3f %.3f\n' % (nm, x, z, -y))
    for (a, b) in LINKS: f.write('link %s %s\n' % (a, b))
    for (k, x, y, z, fx, fy) in SPOTS: f.write('spot %s %.3f %.3f %.3f %.4f\n' % (k, x, z, -y, yaw(fx, fy)))

print('QUARRY', tris, 'triangles;', {g: len(v) // 3 for g, v in sorted(G.items(), key=lambda kv: -len(kv[1]))}, 'colliders', len(COL), 'lights', len(LIGHTS), len(LIGHTS_IN),
      'seats', len(SEATS), 'spots', len(SPOTS), 'nodes', len(NODES))
