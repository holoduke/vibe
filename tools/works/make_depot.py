# Builds the ROAD WORKS DEPOT - the yard the road-repair teams are sent out from: a fenced yard slab with a
# sliding gate, the office (a real interior), the vehicle shed, an asphalt plant, material bays with heaps,
# parked machines and stores, floodlights, six marked bays for the works vehicles - in Blender, for the game:
#   "C:\Program Files\Blender Foundation\Blender 5.3\blender.exe" -b --python tools/works/make_depot.py
# Output (assets/places/works_depot/ - the place package; its manifest place.pkg is written by hand):
#   depot.mesh    everything, one block per material ("mesh <name> <triangles>", then position, normal,
#                 uv in metres per vertex - the format of tools/quarry/make_quarry.py)
#   depot.col     colliders ("box"), floodlights and wall lamps ("light"), lamps in the rooms ("lightin"),
#                 roofs ("shelter") - the quarry's records - and three of its own: "bay x y z yaw" (the
#                 middle of each of the six parking bays on the slab, yaw in radians, forward =
#                 (sin yaw, ., -cos yaw)), "gate x y z" (the middle of the gateway on the slab),
#                 "officedoor x y z yaw" (the middle of the office's front door on its floor; yaw = the way out)
#   depot.nav     where its people sit, stand and walk (src/npc add_site); "dress worker"
#   depot.doors   its doors (tools/doors/door_lib.py; the format: src/engine/vk_engine/doors.cpp)
#   preview_depot_*.png   pictures of the model (Blender's workbench), to look at
#
# THE PLOT: 72 m (x) by 52 m (z), the origin at its CENTRE, the ground at y = 0; the slab's top at +0.06.
# Blender space: X east, Y north, Z up. Game space: x = X, y = Z, z = -Y.
# GATE_SIDE mirrors the whole layout in x (the script is written for 'west'; 'east' is mirrored on writing).
import bpy, math, os, random
from mathutils import Vector

GATE_SIDE = 'west'            # 'west' | 'east'
PREVIEWS = True
GATE_SIDE = os.environ.get('DEPOT_GATE', GATE_SIDE)       # (a test: DEPOT_GATE=east DEPOT_OUT=<folder> writes the mirrored files elsewhere)

bpy.ops.wm.read_factory_settings(use_empty=True)
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.environ.get('DEPOT_OUT', os.path.join(ROOT, 'assets', 'places', 'works_depot'))
os.makedirs(OUT, exist_ok=True)
TAU = 2.0 * math.pi
MIRROR = GATE_SIDE == 'east'
MS = -1.0 if MIRROR else 1.0

exec(open(os.path.join(ROOT, 'tools', 'doors', 'door_lib.py')).read())       # (put_door: the doors of the world)
G = {}          # material -> [(p, n, uv)] three per triangle
COL = []        # (lo, hi) boxes the player collides with
LIGHTS = []     # floodlights and wall lamps: light the ground at night
LIGHTS_IN = []  # lamps in the rooms: also on by day
SHELTERS = []   # (x0, y0, x1, y1, top)
SEATS = []; NODES = []; LINKS = []; SPOTS = []
BAYS = []       # (x, y) the parking bays' middles
RNG = random.Random(23)

TOP = 0.06      # the slab's top: what everything stands on
FL = 0.20       # the office's floor


# ------------------------------------------------------------------ geometry helpers (as tools/quarry)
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


def hexa(g, p):
    """Eight corners: 0..3 the bottom (counter-clockwise from above), 4..7 the top over them."""
    quad(g, p[4], p[5], p[6], p[7]); quad(g, p[3], p[2], p[1], p[0]); quad(g, p[0], p[1], p[5], p[4])
    quad(g, p[2], p[3], p[7], p[6]); quad(g, p[1], p[2], p[6], p[5]); quad(g, p[3], p[0], p[4], p[7])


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
    """A local frame: origin (x, y, z), a heading `ang` about Z and a scale; maps local points to Blender."""
    def __init__(self, x, y, z, ang, s=1.0):
        self.o = Vector((x, y, z)); self.c = math.cos(ang); self.s = math.sin(ang); self.k = s
    def __call__(self, p):
        k = self.k
        return (self.o.x + k * (p[0] * self.c - p[1] * self.s), self.o.y + k * (p[0] * self.s + p[1] * self.c), self.o.z + k * p[2])
    def box(self, g, lo, hi):
        x0, y0, z0 = [min(a, b) for a, b in zip(lo, hi)]; x1, y1, z1 = [max(a, b) for a, b in zip(lo, hi)]
        P = self
        hexa(g, [P((x0, y0, z0)), P((x1, y0, z0)), P((x1, y1, z0)), P((x0, y1, z0)), P((x0, y0, z1)), P((x1, y0, z1)), P((x1, y1, z1)), P((x0, y1, z1))])
    def cyl(self, g, a, b, r, seg=12, caps=True, r1=None): cyl(g, self(a), self(b), r * self.k, seg, caps, None if r1 is None else r1 * self.k)
    def beam(self, g, a, b, w, h=None): beam(g, self(a), self(b), w * self.k, None if h is None else h * self.k)
    def quad(self, g, a, b, c, d): quad(g, self(a), self(b), self(c), self(d))
    def quad2(self, g, a, b, c, d): quad2(g, self(a), self(b), self(c), self(d))
    def tri(self, g, a, b, c): tri(g, self(a), self(b), self(c))
    def collide(self, lo, hi):
        pts = [self((x, y, z)) for x in (lo[0], hi[0]) for y in (lo[1], hi[1]) for z in (lo[2], hi[2])]
        collide(tuple(min(p[i] for p in pts) for i in range(3)), tuple(max(p[i] for p in pts) for i in range(3)))


FACE_OUT = {'E': Vector((1, 0, 0)), 'W': Vector((-1, 0, 0)), 'S': Vector((0, -1, 0)), 'N': Vector((0, 1, 0))}
def text(g, body, size, pos, face, align='CENTER'):
    """Flat letters on a wall that faces E / W / S / N, pos = the line's middle at its foot. Only the faces
    that look out are kept. (A mirrored layout: the letters are laid out the other way round here, so that
    they read right once the whole model is mirrored.)"""
    try:
        cu = bpy.data.curves.new('t', 'FONT')
        cu.body = body; cu.size = size; cu.extrude = 0.0; cu.align_x = align
        ob = bpy.data.objects.new('t', cu)
        bpy.context.scene.collection.objects.link(ob)
        dg = bpy.context.evaluated_depsgraph_get()
        me = bpy.data.meshes.new_from_object(ob.evaluated_get(dg))
        me.calc_loop_triangles()
        ox, oy, oz = pos
        out = FACE_OUT[face]
        def W(q):
            a, u = q.x * MS, q.y
            if face == 'E': return Vector((ox, oy + a, oz + u))
            if face == 'W': return Vector((ox, oy - a, oz + u))
            if face == 'S': return Vector((ox + a, oy, oz + u))
            return Vector((ox - a, oy, oz + u))
        for t in me.loop_triangles:
            a, b, c = [W(me.vertices[i].co) for i in t.vertices]
            if (b - a).cross(c - a).dot(out) < 0: b, c = c, b
            tri(g, a, b, c)
        bpy.data.objects.remove(ob)
    except Exception as e:
        print('TEXT "%s": skipped (%s)' % (body, e))


def door(design, kind, flags, hinge, yaw, width, height, travel, secs, after, paint, frame=0):
    """put_door, mirrored with the layout."""
    if MIRROR: hinge = (-hinge[0], hinge[1], hinge[2]); yaw = 180.0 - yaw; travel = -travel if kind == 's' else travel
    put_door(design, kind, flags, hinge, yaw, width, height, travel, secs, after, paint, frame)


# ------------------------------------------------------------------ walls with windows and doorways
def wall(g, axis, a, b, c0, c1, z0, z1, opens=(), col=True):
    """A wall along `axis` ('x' / 'y') from a to b, c0..c1 thick on the other axis, z0..z1. opens:
    (u0, u1, za, zb, 'win' | 'door' | 'gap'): a window gets a frame, a mullion and glass and stays solid; a
    doorway gets a frame (the leaf is the door kit's) and is free to walk through."""
    def bx(gg, u0, u1, za, zb, d0=c0, d1=c1, solid=False):
        if u1 - u0 < 0.004 or zb - za < 0.004: return
        lo, hi = ((u0, d0, za), (u1, d1, zb)) if axis == 'x' else ((d0, u0, za), (d1, u1, zb))
        box(gg, lo, hi)
        if solid and col: collide(lo, hi)
    cm = 0.5 * (c0 + c1)
    cur = a
    for (u0, u1, za, zb, kind) in sorted(opens):
        bx(g, cur, u0, z0, z1, solid=True)
        bx(g, u0, u1, z0, za, solid=(kind != 'win')); bx(g, u0, u1, zb, z1, solid=(kind != 'win'))
        if kind == 'win':
            if col:
                lo, hi = ((u0, c0, z0), (u1, c1, z1)) if axis == 'x' else ((c0, u0, z0), (c1, u1, z1))
                collide(lo, hi)
            f = 0.05
            for (p, q, r, s) in ((u0, u0 + f, za, zb), (u1 - f, u1, za, zb), (u0 + f, u1 - f, za, za + f), (u0 + f, u1 - f, zb - f, zb), (0.5 * (u0 + u1) - 0.02, 0.5 * (u0 + u1) + 0.02, za + f, zb - f)):
                bx('q_paint_w', p, q, r, s, c0 - 0.02, c1 + 0.02)
            bx('q_glass', u0 + f, u1 - f, za + f, zb - f, cm - 0.008, cm + 0.008)
            bx('q_paint_w', u0 - 0.04, u1 + 0.04, za - 0.04, za, c0 - 0.05, c1 + 0.05)            # the sill
        elif kind == 'door':
            for (p, q, r, s) in ((u0 - 0.05, u0, z0, zb + 0.05), (u1, u1 + 0.05, z0, zb + 0.05), (u0, u1, zb, zb + 0.05)):
                bx('q_cabin_d', p, q, r, s, c0 - 0.015, c1 + 0.015)
        cur = u1
    bx(g, cur, b, z0, z1, solid=True)


# ------------------------------------------------------------------ furniture
def chair(x, y, face, z=FL, g='q_seat'):
    """A task chair facing `face` (radians, 0 = +Y). Its seat's top is z + 0.46."""
    fr = Frame(x, y, z, 0.5 * math.pi - face)                   # (local +X = the way it faces: (sin face, cos face))
    for k in range(5):
        a = TAU * k / 5
        fr.beam('q_steel', (0, 0, 0.05), (0.28 * math.cos(a), 0.28 * math.sin(a), 0.03), 0.035, 0.03)
    fr.cyl('q_chrome', (0, 0, 0.05), (0, 0, 0.40), 0.025, 6, False)
    fr.box(g, (-0.22, -0.22, 0.40), (0.22, 0.22, 0.46))
    fr.beam('q_steel', (-0.22, 0, 0.42), (-0.27, 0, 0.62), 0.04, 0.03)
    fr.box(g, (-0.30, -0.20, 0.60), (-0.25, 0.20, 0.98))
    return fr


def plain_chair(x, y, face, z=FL, g='q_wood'):
    """A four-legged chair (the mess corner, the visitors')."""
    fr = Frame(x, y, z, 0.5 * math.pi - face)
    for sx in (-0.19, 0.19):
        for sy in (-0.19, 0.19):
            fr.box('q_steel', (sx - 0.012, sy - 0.012, 0.0), (sx + 0.012, sy + 0.012, 0.44))
    fr.box(g, (-0.21, -0.21, 0.44), (0.21, 0.21, 0.46))
    fr.box(g, (-0.21, -0.20, 0.62), (-0.185, 0.20, 0.90))
    for sy in (-0.19, 0.19): fr.box('q_steel', (-0.202, sy - 0.012, 0.44), (-0.178, sy + 0.012, 0.64))


def desk(x, y, face, z=FL, w=1.6, d=0.8, screen=True):
    """A desk; the sitter is on its -local-Y side, looking `face` (radians, 0 = +Y) over it."""
    fr = Frame(x, y, z, -face)
    fr.box('q_desk', (-w / 2, -d / 2, 0.72), (w / 2, d / 2, 0.75))
    for sx in (-w / 2 + 0.02, w / 2 - 0.05): fr.box('q_cabin_d', (sx, -d / 2 + 0.03, 0.0), (sx + 0.03, d / 2 - 0.03, 0.72))
    fr.box('q_cabin_d', (-w / 2 + 0.05, d / 2 - 0.08, 0.30), (w / 2 - 0.05, d / 2 - 0.06, 0.70))
    fr.box('q_cabin_d', (w / 2 - 0.47, -d / 2 + 0.05, 0.14), (w / 2 - 0.05, d / 2 - 0.10, 0.70))          # drawers
    for k in range(3): fr.box('q_chrome', (w / 2 - 0.34, -d / 2 + 0.035, 0.26 + 0.18 * k), (w / 2 - 0.18, -d / 2 + 0.05, 0.275 + 0.18 * k))
    fr.collide((-w / 2, -d / 2, 0.0), (w / 2, d / 2, 0.75))
    if screen:
        fr.box('q_black', (-0.12, 0.10, 0.75), (0.12, 0.26, 0.765)); fr.box('q_black', (-0.02, 0.17, 0.765), (0.02, 0.20, 0.90))
        fr.box('q_black', (-0.28, 0.15, 0.86), (0.28, 0.175, 1.20)); fr.box('q_screen', (-0.26, 0.143, 0.88), (0.26, 0.151, 1.18))
        fr.box('q_black', (-0.22, -0.22, 0.75), (0.22, -0.08, 0.765))                                      # keyboard
        fr.box('q_paint_w', (-0.62, -0.20, 0.75), (-0.38, 0.12, 0.756))                                    # papers
        fr.cyl('q_paint_r', (0.42, -0.05, 0.75), (0.42, -0.05, 0.84), 0.04, 8)                            # a mug
    return fr


def shelf_unit(x, y, ang, w=1.0, d=0.35, h=2.0, z=FL, n=5, g='q_cabin_d', fill=True, seed=0):
    """Open shelving against a wall: its back along local X at local y = 0, the front toward -Y."""
    R = random.Random(seed + 7)
    fr = Frame(x, y, z, ang)
    for sx in (-w / 2, w / 2 - 0.025): fr.box(g, (sx, -d, 0.0), (sx + 0.025, 0.0, h))
    fr.box(g, (-w / 2, -0.012, 0.0), (w / 2, 0.0, h))
    for k in range(n + 1):
        zz = 0.06 + k * (h - 0.09) / n
        fr.box(g, (-w / 2, -d, zz), (w / 2, 0.0, zz + 0.025))
        if fill and k < n:
            u = -w / 2 + 0.05
            cols = ('q_paint_b', 'q_paint_r', 'q_paint_k', 'q_paint_g', 'q_paint_w', 'q_paint_y')
            while u < w / 2 - 0.12:
                bw = R.uniform(0.05, 0.085); bh = R.uniform(0.26, min(0.33, (h - 0.09) / n - 0.04))
                if R.random() < 0.82: fr.box(R.choice(cols), (u, -d + 0.05, zz + 0.025), (u + bw, -0.03, zz + 0.025 + bh))
                u += bw + 0.006
    fr.collide((-w / 2, -d, 0.0), (w / 2, 0.0, h))


def lockers(x, y, ang, n=5, z=FL):
    """A row of n steel lockers: backs along local X at y = 0, doors toward -Y."""
    fr = Frame(x, y, z, ang)
    for k in range(n):
        u = k * 0.4
        fr.box('q_paint_b', (u, -0.5, 0.08), (u + 0.39, 0.0, 1.88))
        fr.box('q_drum', (u + 0.02, -0.515, 0.12), (u + 0.37, -0.5, 1.84))
        for zz in (1.55, 1.62, 1.69): fr.box('q_paint_k', (u + 0.10, -0.52, zz), (u + 0.29, -0.515, zz + 0.02))     # vents
        fr.box('q_chrome', (u + 0.31, -0.53, 0.98), (u + 0.335, -0.515, 1.10))
    fr.box('q_paint_k', (0.0, -0.48, 0.0), (n * 0.4, -0.02, 0.08))
    fr.box('q_wood', (0.0, -0.95, 0.42), (n * 0.4, -0.62, 0.46))                                        # the bench
    for u in (0.1, n * 0.4 - 0.14): fr.box('q_steel', (u, -0.92, 0.0), (u + 0.04, -0.65, 0.42))
    fr.collide((0.0, -0.95, 0.0), (n * 0.4, 0.0, 1.88))


def ceiling_lamp(x, y, z, lx=1.2, ly=0.16, power=0.8):
    box('q_paint_w', (x - lx / 2 - 0.02, y - ly / 2 - 0.02, z - 0.05), (x + lx / 2 + 0.02, y + ly / 2 + 0.02, z))
    box('q_lamp_w', (x - lx / 2, y - ly / 2, z - 0.062), (x + lx / 2, y + ly / 2, z - 0.05))
    LIGHTS_IN.append((x, y, z - 0.4, power))


def wall_lamp(x, y, z, face, lit=True):
    """A bulkhead lamp on a wall that faces E / W / S / N."""
    o = FACE_OUT[face]; s = Vector((-o.y, o.x, 0.0))
    def P(a, b, c): return (x + o.x * a + s.x * b, y + o.y * a + s.y * b, z + c)
    box('q_paint_k', P(0.0, -0.16, -0.06), P(0.14, 0.16, 0.10))
    quad('q_lamp_w', P(0.02, -0.14, -0.065), P(0.02, 0.14, -0.065), P(0.14, 0.14, -0.065), P(0.14, -0.14, -0.065))
    quad('q_lamp_w', P(0.14, 0.14, -0.065), P(0.02, 0.14, -0.065), P(0.02, -0.14, -0.065), P(0.14, -0.14, -0.065))
    if lit: LIGHTS.append((x + o.x * 0.5, y + o.y * 0.5, z - 0.3))


# ------------------------------------------------------------------ THE YARD: slab, marks, fence, gate
PX, PY = 36.0, 26.0
GATE_W = 9.0
FX, FY = PX - 0.2, PY - 0.2                 # the fence's line
FENCE_H = 2.2


def yard():
    box('w_asphalt', (-PX, -PY, -0.6), (PX, PY, TOP), bottom=False)
    # (no collider for the slab: its top is 6 cm over the ground - a step nobody feels, and the ground carries)
    def mark(x0, y0, x1, y1, g='w_line'):
        z = TOP + 0.012
        quad(g, (x0, y0, z), (x1, y0, z), (x1, y1, z), (x0, y1, z))
    # THE SIX BAYS along the south fence: 4 m wide, 9 m long, heading north
    y0, y1 = -25.0, -16.0
    for k in range(7):
        x = -12.0 + 4.0 * k
        mark(x - 0.06, y0, x + 0.06, y1)
    mark(-12.06, y0 - 0.06, 12.06, y0 + 0.06)
    for k in range(6):
        x = -10.0 + 4.0 * k
        BAYS.append((x, 0.5 * (y0 + y1)))
        for j in range(4): mark(x - 1.5 + 0.8 * j, y1 - 0.1, x - 1.1 + 0.8 * j, y1 + 0.02, 'q_paint_y')           # a broken line across the nose
        # the bay's number on a plate on the fence behind it
        box('q_paint_b', (x - 0.35, -FY + 0.05, 1.25), (x + 0.35, -FY + 0.08, 1.95))
        text('q_paint_w', str(k + 1), 0.5, (x, -FY + 0.085, 1.42), 'N')
    # the gateway's stop line and the driveway's edge lines (8 m wide, from the gate to the yard's middle)
    mark(-34.3, -4.0, -34.0, 4.0)
    for s in (-1, 1):
        for k in range(9):
            mark(-33.0 + 2.4 * k, s * 4.0 - 0.05, -31.8 + 2.4 * k, s * 4.0 + 0.05, 'q_paint_y')
    # a few patches of new asphalt and a drain's cover (the yard is used)
    for (x, y, w, d) in ((-3.0, 2.0, 0.6, 0.6), (9.0, -8.0, 0.6, 0.6)):
        quad('q_plate', (x, y, TOP + 0.006), (x + w, y, TOP + 0.006), (x + w, y + d, TOP + 0.006), (x, y + d, TOP + 0.006))


def fence_run(a, b):
    """Chain-link between two points: posts every 3 m, a top rail, wires at the foot, the mesh as thin
    diagonal strips both ways (two-sided)."""
    (xa, ya), (xb, yb) = a, b
    L = math.hypot(xb - xa, yb - ya)
    if L < 0.3: return
    ux, uy = (xb - xa) / L, (yb - ya) / L
    n = max(1, int(round(L / 3.0)))
    for i in range(n + 1):
        x, y = xa + ux * L * i / n, ya + uy * L * i / n
        cyl('q_galv', (x, y, TOP - 0.3), (x, y, FENCE_H + 0.05), 0.04, 6, False)
        box('q_galv', (x - 0.05, y - 0.05, FENCE_H + 0.05), (x + 0.05, y + 0.05, FENCE_H + 0.07))
    cyl('q_galv', (xa, ya, FENCE_H), (xb, yb, FENCE_H), 0.022, 5, False)
    cyl('q_galv', (xa, ya, 0.14), (xb, yb, 0.14), 0.008, 3, False)
    z0, z1 = 0.12, FENCE_H - 0.02
    h = z1 - z0; sp = 0.30; hw = 0.007
    def P(u, v): return Vector((xa + ux * u, ya + uy * u, z0 + v))
    k = -int(h / sp) - 1
    while k * sp < L:
        for d in (1, -1):
            # the line u = k * sp + d * v (d = 1) or u = k * sp + h - v ... : from the foot to the top, clipped to 0..L
            u0 = k * sp if d == 1 else k * sp + h
            u1 = u0 + d * h
            v0, v1 = 0.0, h
            if u0 < 0.0: v0 = -u0 * d; u0 = 0.0
            if u0 > L: v0 = (u0 - L) * 1.0; u0 = L
            if u1 > L: v1 = h - (u1 - L); u1 = L
            if u1 < 0.0: v1 = h + u1; u1 = 0.0
            if v1 - v0 < 0.04: continue
            pa, pb = P(u0, v0), P(u1, v1)
            dz = Vector((0, 0, hw * 1.4))
            quad2('w_fence', pa - dz, pb - dz, pb + dz, pa + dz)
        k += 1
    collide((min(xa, xb) - 0.06, min(ya, yb) - 0.06, 0.0), (max(xa, xb) + 0.06, max(ya, yb) + 0.06, FENCE_H))


def fence_and_gate():
    g0, g1 = -GATE_W / 2, GATE_W / 2
    fence_run((-FX, -FY), (FX, -FY)); fence_run((FX, -FY), (FX, FY)); fence_run((FX, FY), (-FX, FY))
    fence_run((-FX, FY), (-FX, g1 + 0.25)); fence_run((-FX, g0 - 0.25), (-FX, -FY))
    # the gate's posts, and the leaf DRAWN OPEN: slid north along the inside of the fence
    for y in (g0 - 0.12, g1 + 0.12):
        box('q_paint_k', (-FX - 0.11, y - 0.11, TOP - 0.3), (-FX + 0.11, y + 0.11, 2.45), col=True)
        box('q_paint_y', (-FX - 0.115, y - 0.115, 0.5), (-FX + 0.115, y + 0.115, 0.9))
        box('q_lamp_a', (-FX - 0.06, y - 0.06, 2.45), (-FX + 0.06, y + 0.06, 2.57))
    gx = -FX + 0.42
    ya, yb = g1 + 0.45, g1 + 0.45 + GATE_W + 0.9                     # the leaf, parked
    box('q_steel', (gx - 0.03, g0 - 0.6, TOP), (gx + 0.03, yb + 0.3, TOP + 0.02))                       # the track
    box('q_paint_g', (gx - 0.05, ya, 0.17), (gx + 0.05, yb, 0.29)); box('q_paint_g', (gx - 0.04, ya, 2.02), (gx + 0.04, yb, 2.10))
    for y in (ya, yb - 0.08, 0.5 * (ya + yb) - 0.04): box('q_paint_g', (gx - 0.04, y, 0.29), (gx + 0.04, y + 0.08, 2.02))
    nb = int((yb - ya) / 0.14)
    for k in range(1, nb):
        y = ya + (yb - ya) * k / nb
        beam('q_paint_g', (gx, y, 0.29), (gx, y, 2.02), 0.022)
    beam('q_paint_g', (gx, ya + 0.1, 0.3), (gx, 0.5 * (ya + yb), 2.0), 0.05); beam('q_paint_g', (gx, yb - 0.1, 0.3), (gx, 0.5 * (ya + yb), 2.0), 0.05)
    for y in (ya + 0.6, yb - 0.6): cyl('q_steel', (gx - 0.03, y, TOP + 0.1), (gx + 0.03, y, TOP + 0.1), 0.08, 10)
    collide((gx - 0.08, ya, 0.0), (gx + 0.08, yb, 2.1))
    # the guide posts with rollers, the drive in its box, the catch post
    for y in (g1 + 0.6, g1 + 5.2):
        box('q_paint_k', (gx + 0.10, y - 0.05, TOP), (gx + 0.20, y + 0.05, 2.25)); box('q_paint_k', (gx - 0.05, y - 0.04, 2.15), (gx + 0.20, y + 0.04, 2.25))
    box('q_steel', (gx + 0.12, g1 + 0.9, TOP), (gx + 0.62, g1 + 1.5, 0.75), col=True)
    box('q_paint_y', (gx + 0.115, g1 + 1.0, 0.45), (gx + 0.625, g1 + 1.4, 0.62))
    box('q_paint_k', (gx - 0.05, g0 - 0.5, TOP), (gx + 0.05, g0 - 0.4, 2.2))
    # THE SIGNS, outside the fence, facing the road
    sx = -FX - 0.1
    def board(y0, y1, z0, z1, g):
        for y in (y0 + 0.25, y1 - 0.25): box('q_galv', (sx - 0.02, y - 0.04, TOP - 0.3), (sx + 0.06, y + 0.04, z1))
        box(g, (sx - 0.05, y0, z0), (sx - 0.02, y1, z1))
        box('q_paint_w', (sx - 0.054, y0 + 0.04, z0 + 0.04), (sx - 0.05, y1 - 0.04, z0 + 0.07)); box('q_paint_w', (sx - 0.054, y0 + 0.04, z1 - 0.07), (sx - 0.05, y1 - 0.04, z1 - 0.04))
        return sx - 0.056
    tx = board(-12.6, -5.6, 1.0, 2.9, 'q_paint_b')
    text('q_paint_w', 'ROAD WORKS DEPOT', 0.55, (tx, -9.1, 2.12), 'W')
    text('q_paint_y', 'HIGHWAY MAINTENANCE', 0.27, (tx, -9.1, 1.62), 'W')
    text('q_paint_w', 'YARD  -  STORES  -  ASPHALT PLANT', 0.17, (tx, -9.1, 1.25), 'W')
    tx = board(5.6, 9.4, 1.1, 2.9, 'q_paint_w')
    text('q_paint_r', 'VISITORS REPORT', 0.30, (tx, 7.5, 2.42), 'W'); text('q_paint_r', 'TO OFFICE', 0.30, (tx, 7.5, 2.02), 'W')
    text('q_paint_k', 'SITE SPEED LIMIT 10', 0.21, (tx, 7.5, 1.62), 'W'); text('q_paint_k', 'HIGH VIS AND HARD HATS', 0.17, (tx, 7.5, 1.30), 'W')
    tx = board(10.0, 12.6, 1.3, 2.5, 'q_paint_y')
    text('q_paint_k', 'CAUTION', 0.30, (tx, 11.3, 2.05), 'W'); text('q_paint_k', 'WORKS TRAFFIC', 0.19, (tx, 11.3, 1.72), 'W'); text('q_paint_k', 'TURNING', 0.19, (tx, 11.3, 1.44), 'W')


def mast(x, y, aim_x, aim_y, h=12.0):
    """A tapering floodlight mast on a concrete base, a frame of three lamps aimed into the yard, a ladder."""
    box('q_concrete', (x - 0.5, y - 0.5, -0.3), (x + 0.5, y + 0.5, 0.45))
    cyl('q_galv', (x, y, 0.45), (x, y, h), 0.20, 10, True, 0.10)
    collide((x - 0.5, y - 0.5, 0.0), (x + 0.5, y + 0.5, h))
    ang = math.atan2(aim_y - y, aim_x - x)
    fr = Frame(x, y, h, ang)
    fr.box('q_galv', (-0.12, -1.2, -0.08), (0.12, 1.2, 0.04))
    for v in (-0.85, 0.0, 0.85):
        fr.box('q_paint_k', (0.12, v - 0.3, -0.55), (0.42, v + 0.3, -0.05))
        fr.box('q_lamp_w', (0.42, v - 0.26, -0.5), (0.45, v + 0.26, -0.1))
    for k in range(int((h - 1.0) / 0.4)):
        box('q_galv', (x + 0.21, y - 0.17, 0.9 + 0.4 * k), (x + 0.235, y + 0.17, 0.925 + 0.4 * k))
    LIGHTS.append((x + 1.0 * math.cos(ang), y + 1.0 * math.sin(ang), h - 0.5))


# ------------------------------------------------------------------ THE OFFICE (14 x 8 m, one storey)
OX0, OX1, OY0, OY1 = -32.0, -18.0, 12.0, 20.0
WT = 0.14           # the outer walls
CE = 2.80           # the ceiling
EV = 3.0            # the walls' top (the roof's low edge)
DOOR_X = -27.2      # the front door's hinge edge (the doorway: 0.96 m east of it)


def office():
    x0, x1, y0, y1 = OX0, OX1, OY0, OY1
    # the base and the floor
    box('q_concrete', (x0 - 0.06, y0 - 0.06, -0.3), (x1 + 0.06, y1 + 0.06, FL - 0.012)); collide((x0, y0, 0.0), (x1, y1, FL))
    box('w_floor', (x0 + WT, y0 + WT, FL - 0.012), (x1 - WT, y1 - WT, FL), bottom=False)
    # the outer walls, their windows; the front doorway
    win = lambda a, b: (a, b, FL + 0.85, FL + 2.0, 'win')
    wall('w_render', 'x', x0, x1, y0, y0 + WT, FL, EV,
         [win(-31.0, -29.4), (DOOR_X, DOOR_X + 0.96, FL, FL + 2.02, 'door'), win(-25.5, -24.1), win(-22.8, -21.4), (-19.7, -19.0, FL + 1.55, FL + 2.0, 'win')])
    wall('w_render', 'x', x0, x1, y1 - WT, y1, FL, EV, [win(-30.8, -29.2), win(-27.3, -25.7), win(-21.8, -20.2)])
    wall('w_render', 'y', y0 + WT, y1 - WT, x0, x0 + WT, FL, EV, [win(14.6, 15.8)])
    wall('w_render', 'y', y0 + WT, y1 - WT, x1 - WT, x1, FL, EV, [win(16.8, 18.4)])
    # the partitions: the manager's room (north-east), the WC (south-east); the mess corner is open to the main room
    PT = 0.10
    wall('w_wall_in', 'y', 15.5, y1 - WT, -23.55, -23.45, FL, CE, [(16.3, 17.22, FL, FL + 2.05, 'door')])
    wall('w_wall_in', 'x', -23.45, x1 - WT, 15.45, 15.55, FL, CE)
    wall('w_wall_in', 'y', y0 + WT, 15.45, -20.25, -20.15, FL, CE, [(13.3, 14.15, FL, FL + 2.0, 'door')])
    # the ceiling, the wedge under the mono-pitch roof, the roof with its overhang, a gutter and a pipe
    box('w_ceiling', (x0 + WT, y0 + WT, CE), (x1 - WT, y1 - WT, CE + 0.05))
    RH = 3.55
    hexa('w_render', [(x0, y0, EV), (x1, y0, EV), (x1, y1, EV), (x0, y1, EV), (x0, y0, EV + 0.001), (x1, y0, EV + 0.001), (x1, y1, RH), (x0, y1, RH)])
    o = 0.45; sl = (RH - EV) / (y1 - y0)
    za, zb = EV - o * sl, RH + o * sl
    hexa('w_roof', [(x0 - o, y0 - o, za), (x1 + o, y0 - o, za), (x1 + o, y1 + o, zb), (x0 - o, y1 + o, zb),
                    (x0 - o, y0 - o, za + 0.14), (x1 + o, y0 - o, za + 0.14), (x1 + o, y1 + o, zb + 0.14), (x0 - o, y1 + o, zb + 0.14)])
    collide((x0, y0, CE), (x1, y1, RH + 0.15))
    box('q_galv', (x0 - o, y0 - o - 0.12, za - 0.06), (x1 + o, y0 - o, za + 0.05))
    cyl('q_galv', (x1 + 0.08, y0 - 0.08, TOP), (x1 + 0.08, y0 - 0.08, za - 0.05), 0.045, 8, False)
    cyl('q_galv', (x1 + 0.08, y0 - 0.08, za - 0.05), (x1 + o - 0.1, y0 - o - 0.06, za - 0.02), 0.045, 8, False)
    SHELTERS.append((x0 - o, y0 - o, x1 + o, y1 + o, RH + 0.3))
    # THE FRONT DOOR (a leaf of the door kit, outward), its step, its lamp, the sign over it
    door('cabin', 's', NPC, (DOOR_X, y0 + WT * 0.5, FL), 0.0, 0.96, 2.02, -100.0, 0.9, 4.0, '#1c3a6e')
    dm = DOOR_X + 0.48
    box('q_concrete', (dm - 0.9, y0 - 1.1, -0.2), (dm + 0.9, y0 - 0.06, 0.13)); collide((dm - 0.9, y0 - 1.1, -0.2), (dm + 0.9, y0, 0.13))
    box('q_paint_b', (dm - 1.0, y0 - 0.03, FL + 2.22), (dm + 1.0, y0, FL + 2.62))
    text('q_paint_w', 'OFFICE', 0.28, (dm, y0 - 0.035, FL + 2.30), 'S')
    wall_lamp(dm + 1.5, y0, 2.45, 'S'); wall_lamp(x0, 13.4, 2.45, 'W'); wall_lamp(x1, 14.0, 2.45, 'E', lit=False)
    # a notice board by the door, a bench, a bin, the air conditioner on the east wall, a boot scraper
    box('q_cabin_d', (-28.9, y0 - 0.04, 1.15), (-27.6, y0, 2.05)); box('q_desk', (-28.85, y0 - 0.045, 1.2), (-27.65, y0 - 0.04, 2.0))
    for k in range(5): box('q_paint_w', (-28.75 + 0.23 * k, y0 - 0.05, 1.35 + 0.1 * (k % 2)), (-28.57 + 0.23 * k, y0 - 0.045, 1.62 + 0.1 * (k % 2)))
    box('q_wood', (-25.6, y0 - 0.55, 0.50), (-24.0, y0 - 0.15, 0.55))
    for u in (-25.5, -24.15): box('q_steel', (u, y0 - 0.5, TOP), (u + 0.05, y0 - 0.2, 0.50))
    collide((-25.6, y0 - 0.55, 0.0), (-24.0, y0, 0.55))
    cyl('q_paint_k', (-23.5, y0 - 0.35, TOP), (-23.5, y0 - 0.35, 0.85), 0.22, 10)
    box('q_steel', (x1, 13.0, 1.9), (x1 + 0.35, 13.9, 2.45)); box('q_paint_k', (x1 + 0.35, 13.1, 1.98), (x1 + 0.36, 13.8, 2.38))
    OFFICE_DOOR.extend([dm, y0 + WT * 0.5, FL])

    # ---------------- inside: THE MAIN ROOM (x -31.86 .. -23.55)
    ceiling_lamp(-29.6, 14.0, CE); ceiling_lamp(-26.0, 14.0, CE); ceiling_lamp(-29.6, 17.8, CE); ceiling_lamp(-26.0, 17.8, CE)
    # the counter: a high front toward the door, the work top behind, a flap's gap at its east end
    cx0, cx1, cy = -29.6, -24.6, 15.2
    box('q_cabin', (cx0, cy, FL), (cx1, cy + 0.08, FL + 1.08))
    box('q_desk', (cx0 - 0.03, cy - 0.12, FL + 1.08), (cx1 + 0.03, cy + 0.22, FL + 1.12))
    box('q_desk', (cx0, cy + 0.08, FL + 0.72), (cx1, cy + 0.72, FL + 0.75))
    for u in (cx0, cx1 - 0.04, 0.5 * (cx0 + cx1)): box('q_cabin_d', (u, cy + 0.08, FL), (u + 0.04, cy + 0.72, FL + 0.72))
    box('q_cabin_d', (cx0, cy - 0.01, FL), (cx1, cy, FL + 0.1))
    collide((cx0 - 0.03, cy - 0.12, FL), (cx1 + 0.03, cy + 0.72, FL + 1.12))
    # on it: a screen, a signing-in book, a bell, a tray of keys, a radio charger
    box('q_black', (-27.5, cy + 0.42, FL + 0.75), (-27.3, cy + 0.55, FL + 0.77)); box('q_black', (-27.7, cy + 0.36, FL + 0.84), (-27.1, cy + 0.385, FL + 1.19)); box('q_screen', (-27.68, cy + 0.385, FL + 0.86), (-27.12, cy + 0.39, FL + 1.17))
    box('q_black', (-27.6, cy + 0.50, FL + 0.75), (-27.2, cy + 0.63, FL + 0.765))
    box('q_paint_w', (-26.6, cy - 0.06, FL + 1.12), (-26.2, cy + 0.18, FL + 1.135)); box('q_paint_b', (-26.62, cy - 0.07, FL + 1.12), (-26.18, cy + 0.19, FL + 1.125))
    cyl('q_chrome', (-25.5, cy + 0.05, FL + 1.12), (-25.5, cy + 0.05, FL + 1.16), 0.045, 10)
    box('q_paint_k', (-29.2, cy + 0.2, FL + 0.75), (-28.7, cy + 0.6, FL + 0.80))
    for k in range(4): box('q_paint_y', (-29.15 + 0.12 * k, cy + 0.3, FL + 0.80), (-29.08 + 0.12 * k, cy + 0.36, FL + 0.95))        # radios in their charger
    text('q_paint_k', 'RECEPTION', 0.14, (-27.1, cy - 0.004, FL + 0.82), 'S')
    chair(-27.4, cy + 1.25, math.pi); SEATS.append(('desk', -27.4, cy + 1.25, FL + 0.46, 0.0, -1.0))
    # two desks under the north windows
    for dx in (-30.0, -26.5):
        desk(dx, 19.35, 0.0); chair(dx, 18.55, 0.0)
        SEATS.append(('desk', dx, 18.55, FL + 0.46, 0.0, 1.0))
    # the wall map on the west wall: the district's roads, pins where the gangs are out
    mx = x0 + WT
    box('q_cabin_d', (mx, 16.3, FL + 0.95), (mx + 0.03, 19.3, FL + 2.35)); box('w_map', (mx + 0.03, 16.36, FL + 1.01), (mx + 0.036, 19.24, FL + 2.29))
    Rm = random.Random(4)
    def M(u, v): return (mx + 0.039, 16.36 + u * 2.88, FL + 1.01 + v * 1.28)
    roads = [[(0.02, 0.3), (0.2, 0.36), (0.42, 0.5), (0.63, 0.47), (0.98, 0.7)], [(0.3, 0.02), (0.36, 0.3), (0.42, 0.5), (0.4, 0.75), (0.5, 0.98)],
             [(0.63, 0.47), (0.7, 0.2), (0.9, 0.05)], [(0.05, 0.8), (0.25, 0.7), (0.4, 0.75)], [(0.63, 0.47), (0.75, 0.6), (0.72, 0.95)]]
    for ri, rd in enumerate(roads):
        for (a, b) in zip(rd[:-1], rd[1:]):
            beam('q_paint_r' if ri < 2 else 'q_paint_k', M(*a), M(*b), 0.006, 0.03 if ri < 2 else 0.016)
    for k in range(9):
        p = M(Rm.uniform(0.08, 0.92), Rm.uniform(0.1, 0.9)); ball('q_paint_y' if k % 3 else 'q_paint_b', (p[0] + 0.012, p[1], p[2]), 0.022, 1.0, 1.0, 6, 4)
    text('q_paint_k', 'DISTRICT ROADS', 0.11, (mx + 0.04, 17.8, FL + 2.14), 'E')
    # lockers and their bench on the west wall's south end; coat hooks with high-vis jackets
    lockers(mx, 12.3, 0.5 * math.pi, n=5)
    # shelves: by the south wall west of the door, at the north wall's east end
    shelf_unit(-28.45, y0 + WT, math.pi, w=1.5, seed=1)
    shelf_unit(-24.6, y1 - WT, 0.0, w=1.6, seed=2)
    # the whiteboard (the week's rota) on the partition, the clock, a first-aid box, an extinguisher
    px = -23.55
    box('q_galv', (px - 0.02, 17.6, FL + 0.95), (px, 19.6, FL + 2.15)); box('q_paint_w', (px - 0.026, 17.64, FL + 0.99), (px - 0.02, 19.56, FL + 2.11))
    for k in range(1, 6): box('q_paint_k', (px - 0.028, 17.64, FL + 0.99 + 0.187 * k), (px - 0.026, 19.56, FL + 0.996 + 0.187 * k))
    for k in range(1, 7): box('q_paint_k', (px - 0.028, 17.64 + 0.274 * k, FL + 0.99), (px - 0.026, 17.646 + 0.274 * k, FL + 2.11))
    for k in range(14):
        u, v = Rm.randrange(1, 7), Rm.randrange(0, 5)
        box(Rm.choice(('q_paint_r', 'q_paint_b', 'q_paint_g')), (px - 0.03, 17.68 + 0.274 * u, FL + 1.05 + 0.187 * v), (px - 0.028, 17.86 + 0.274 * u, FL + 1.10 + 0.187 * v))
    text('q_paint_k', 'ROTA', 0.09, (px - 0.03, 17.78, FL + 1.99), 'W')
    cyl('q_paint_w', (px - 0.03, 15.95, FL + 2.2), (px, 15.95, FL + 2.2), 0.15, 16); cyl('q_paint_k', (px - 0.035, 15.95, FL + 2.2), (px - 0.03, 15.95, FL + 2.2), 0.012, 6)
    box('q_paint_g', (px - 0.1, 15.62, FL + 1.3), (px, 15.9, FL + 1.6)); box('q_paint_w', (px - 0.104, 15.73, FL + 1.36), (px - 0.1, 15.79, FL + 1.54)); box('q_paint_w', (px - 0.104, 15.67, FL + 1.42), (px - 0.1, 15.85, FL + 1.48))
    cyl('q_paint_r', (-26.0, y0 + WT + 0.12, FL + 0.05), (-26.0, y0 + WT + 0.12, FL + 0.55), 0.075, 10); cyl('q_paint_k', (-26.0, y0 + WT + 0.12, FL + 0.55), (-26.0, y0 + WT + 0.12, FL + 0.63), 0.03, 6)
    # the visitors' chairs under the south window, a plant, a mat inside the door
    plain_chair(-25.2, y0 + WT + 0.35, 0.0); plain_chair(-24.5, y0 + WT + 0.35, 0.0)
    box('q_rubber', (dm - 0.5, y0 + WT + 0.05, FL), (dm + 0.5, y0 + WT + 0.75, FL + 0.012))
    cyl('q_paint_k', (-31.4, 15.0, FL), (-31.4, 15.0, FL + 0.4), 0.2, 10, True, 0.25)
    for k in range(7):
        a = TAU * k / 7
        beam('q_paint_g', (-31.4, 15.0, FL + 0.4), (-31.4 + 0.35 * math.cos(a), 15.0 + 0.35 * math.sin(a), FL + 1.0 + 0.2 * (k % 3)), 0.02, 0.1)
    # coat hooks on the south wall by the lockers: three high-vis jackets
    box('q_wood', (-31.7, y0 + WT, FL + 1.6), (-29.4 - 1.7, y0 + WT + 0.02, FL + 1.68))
    # ---------------- THE MESS CORNER (x -23.5 .. -20.25, y 12.14 .. 15.45)
    ceiling_lamp(-21.9, 13.8, CE, 0.9)
    kx0, kx1, ky = -23.3, -20.6, y0 + WT
    box('q_paint_b', (kx0, ky, FL + 0.1), (kx1, ky + 0.58, FL + 0.88)); box('q_paint_k', (kx0, ky, FL), (kx1, ky + 0.52, FL + 0.1))
    box('q_desk', (kx0 - 0.01, ky, FL + 0.88), (kx1 + 0.01, ky + 0.62, FL + 0.92))
    for k in range(4):
        u = kx0 + 0.675 * k
        box('q_paint_w', (u + 0.02, ky + 0.58, FL + 0.14), (u + 0.655, ky + 0.595, FL + 0.84)); box('q_chrome', (u + 0.28, ky + 0.595, FL + 0.74), (u + 0.40, ky + 0.61, FL + 0.76))
    box('q_galv', (-22.6, ky + 0.1, FL + 0.921), (-21.9, ky + 0.5, FL + 0.925)); box('q_steel', (-22.5, ky + 0.15, FL + 0.922), (-22.0, ky + 0.45, FL + 0.93))
    cyl('q_chrome', (-22.25, ky + 0.08, FL + 0.92), (-22.25, ky + 0.08, FL + 1.12), 0.015, 6); cyl('q_chrome', (-22.25, ky + 0.08, FL + 1.12), (-22.25, ky + 0.24, FL + 1.10), 0.012, 6)
    cyl('q_paint_w', (-23.0, ky + 0.3, FL + 0.92), (-23.0, ky + 0.3, FL + 1.14), 0.085, 10)                         # the kettle
    box('q_paint_k', (-21.5, ky + 0.08, FL + 0.92), (-20.95, ky + 0.46, FL + 1.22)); box('q_glass', (-21.45, ky + 0.46, FL + 0.96), (-21.12, ky + 0.465, FL + 1.18))     # the microwave
    for k in range(3): cyl(('q_paint_r', 'q_paint_w', 'q_paint_y')[k], (-21.75 - 0.0 * k, ky + 0.2 + 0.11 * k, FL + 0.92), (-21.75, ky + 0.2 + 0.11 * k, FL + 1.01), 0.04, 8)
    box('q_paint_w', (-20.85, 14.75, FL), (-20.27, 15.38, FL + 1.75)); box('q_chrome', (-20.88, 14.8, FL + 0.9), (-20.85, 14.83, FL + 1.3)); collide((-20.85, 14.75, FL), (-20.25, 15.4, FL + 1.75))     # the fridge
    collide((kx0, ky, FL), (kx1, ky + 0.62, FL + 0.92))
    tx, ty = -22.35, 14.45
    box('q_desk', (tx - 0.45, ty - 0.45, FL + 0.72), (tx + 0.45, ty + 0.45, FL + 0.75)); cyl('q_steel', (tx, ty, FL), (tx, ty, FL + 0.72), 0.04, 8); cyl('q_steel', (tx, ty, FL), (tx, ty, FL + 0.03), 0.28, 12)
    collide((tx - 0.45, ty - 0.45, FL), (tx + 0.45, ty + 0.45, FL + 0.75))
    plain_chair(tx - 0.8, ty, 0.5 * math.pi); plain_chair(tx, ty + 0.72, math.pi)
    cyl('q_paint_w', (tx - 0.15, ty + 0.1, FL + 0.75), (tx - 0.15, ty + 0.1, FL + 0.84), 0.04, 8); box('q_paint_w', (tx + 0.05, ty - 0.25, FL + 0.75), (tx + 0.35, ty - 0.03, FL + 0.756))
    box('q_cabin_d', (-23.3, 15.41, FL + 1.3), (-21.6, 15.45, FL + 2.0)); box('q_desk', (-23.25, 15.405, FL + 1.35), (-21.65, 15.41, FL + 1.95))      # a pin board
    for k in range(6): box(('q_paint_w', 'q_paint_y')[k % 2], (-23.15 + 0.26 * k, 15.40, FL + 1.45 + 0.08 * (k % 3)), (-22.96 + 0.26 * k, 15.405, FL + 1.72 + 0.08 * (k % 3)))
    # ---------------- THE WC (x -20.15 .. -18.14, y 12.14 .. 15.45): behind its door, a real room
    door('wc_m', 's', NPC, (-20.2, 13.3, FL), 90.0, 0.85, 2.0, -95.0, 0.9, 3.0, 'white')
    ceiling_lamp(-19.15, 13.9, CE, 0.6, 0.16, 0.5)
    cyl('q_paint_w', (-19.1, 15.0, FL), (-19.1, 14.95, FL + 0.40), 0.17, 10, True, 0.21); box('q_paint_w', (-19.33, 15.12, FL + 0.38), (-18.87, 15.31, FL + 0.82)); box('q_paint_k', (-19.3, 14.7, FL + 0.40), (-18.9, 15.14, FL + 0.43))
    collide((-19.35, 14.7, FL), (-18.85, 15.31, FL + 0.82))
    box('q_paint_w', (x1 - WT - 0.42, 12.8, FL + 0.78), (x1 - WT, 13.35, FL + 0.9)); cyl('q_paint_w', (x1 - WT - 0.2, 13.07, FL), (x1 - WT - 0.2, 13.07, FL + 0.78), 0.07, 8); cyl('q_chrome', (x1 - WT - 0.08, 13.07, FL + 0.9), (x1 - WT - 0.08, 13.07, FL + 1.02), 0.012, 6)
    box('q_chrome', (x1 - WT - 0.012, 12.85, FL + 1.2), (x1 - WT, 13.3, FL + 1.8)); box('q_paint_w', (x1 - WT - 0.12, 13.6, FL + 1.1), (x1 - WT, 13.85, FL + 1.4))
    # ---------------- THE MANAGER'S ROOM (x -23.45 .. -18.14, y 15.55 .. 19.86)
    door('room', 's', NPC, (-23.5, 16.3, FL), 90.0, 0.92, 2.05, -95.0, 0.9, 0, 'white')
    ceiling_lamp(-20.8, 17.7, CE)
    desk(-20.6, 18.3, -0.5 * math.pi, w=1.7, d=0.85); chair(-19.75, 18.3, -0.5 * math.pi)
    SEATS.append(('desk', -19.75, 18.3, FL + 0.46, -1.0, 0.0))
    plain_chair(-21.7, 18.0, 0.5 * math.pi, g='q_seat'); plain_chair(-21.7, 18.8, 0.5 * math.pi, g='q_seat')
    for k in range(3):                                                                                   # filing cabinets on the south wall
        u = -20.2 + 0.5 * k
        box('q_steel', (u, 15.55, FL), (u + 0.48, 16.15, FL + 1.32))
        for j in range(4): box('q_galv', (u + 0.02, 16.15, FL + 0.05 + 0.32 * j), (u + 0.46, 16.165, FL + 0.34 + 0.32 * j)); box('q_chrome', (u + 0.17, 16.165, FL + 0.24 + 0.32 * j), (u + 0.31, 16.18, FL + 0.26 + 0.32 * j))
    collide((-20.2, 15.55, FL), (-18.7, 16.17, FL + 1.32))
    shelf_unit(-22.6, y1 - WT, 0.0, w=1.4, seed=5)
    box('q_cabin_d', (-22.4, 15.55, FL + 1.1), (-20.6, 15.58, FL + 2.2)); box('w_map', (-22.35, 15.58, FL + 1.15), (-20.65, 15.585, FL + 2.15))     # a plan of the works on the wall
    for k in range(5): beam('q_paint_k', (-22.3 + 0.35 * k, 15.588, FL + 1.3 + 0.1 * (k % 2)), (-22.0 + 0.35 * k, 15.588, FL + 1.9 - 0.12 * (k % 3)), 0.012, 0.004)
    # nodes of the people's ways (heights: the floor inside, the slab outside)
    NODES.extend([('off_out', dm, y0 - 1.6, TOP), ('off_in', dm, y0 + 1.5, FL), ('off_w', -30.6, 15.5, FL), ('off_n', -28.2, 17.4, FL),
                  ('off_flap', -24.05, 15.6, FL), ('off_e', -24.4, 16.76, FL), ('boss', -22.6, 16.9, FL), ('mess', -22.4, 13.4, FL)])
    LINKS.extend([('off_out', 'off_in'), ('off_in', 'off_w'), ('off_w', 'off_n'), ('off_n', 'off_e'), ('off_in', 'off_flap'), ('off_flap', 'off_e'), ('off_e', 'boss'), ('off_in', 'mess')])
    SPOTS.append(('coffee', -22.9, 13.15, FL, 0.0, -1.0))
    SPOTS.append(('group', dm + 2.3, y0 - 2.2, TOP, -1.0, 0.3)); SPOTS.append(('group', dm + 1.1, y0 - 2.9, TOP, 1.0, 0.6)); SPOTS.append(('group', dm + 1.5, y0 - 1.5, TOP, 0.2, -1.0))


OFFICE_DOOR = []


# ------------------------------------------------------------------ THE VEHICLE SHED (24 x 10 m, four open bays)
SX0, SX1, SY0, SY1 = -6.0, 18.0, 15.0, 25.0
EAVE, RIDGE = 5.2, 6.4


def tyre_flat(x, y, z, r=0.5, w=0.28, g='q_tyre', seg=14):
    """A tyre lying flat: the tread, the side wall on top, the hole."""
    ri = r * 0.55
    for i in range(seg):
        a0, a1 = TAU * i / seg, TAU * (i + 1) / seg
        c0, s0, c1, s1 = math.cos(a0), math.sin(a0), math.cos(a1), math.sin(a1)
        tri(g, (x + r * c0, y + r * s0, z), (x + r * c1, y + r * s1, z), (x + r * c1, y + r * s1, z + w), ((c0, s0, 0), (c1, s1, 0), (c1, s1, 0)))
        tri(g, (x + r * c0, y + r * s0, z), (x + r * c1, y + r * s1, z + w), (x + r * c0, y + r * s0, z + w), ((c0, s0, 0), (c1, s1, 0), (c0, s0, 0)))
        quad(g, (x + ri * c0, y + ri * s0, z + w), (x + r * c0, y + r * s0, z + w), (x + r * c1, y + r * s1, z + w), (x + ri * c1, y + ri * s1, z + w))
        quad(g, (x + ri * c1, y + ri * s1, z), (x + ri * c0, y + ri * s0, z), (x + ri * c0, y + ri * s0, z + w), (x + ri * c1, y + ri * s1, z + w))


def drum(x, y, z=TOP, g='q_drum'):
    cyl(g, (x, y, z), (x, y, z + 0.88), 0.29, 14)
    for zz in (0.30, 0.58): cyl(g, (x, y, z + zz - 0.012), (x, y, z + zz + 0.012), 0.30, 14, False)
    cyl('q_paint_k', (x + 0.16, y, z + 0.88), (x + 0.16, y, z + 0.90), 0.035, 6)


def shed():
    x0, x1, y0, y1 = SX0, SX1, SY0, SY1
    ym = 0.5 * (y0 + y1)
    box('q_concrete', (x0, y0 - 1.0, TOP - 0.02), (x1, y1, TOP + 0.02), bottom=False)                     # the floor and its apron
    F = 'q_paint_b'
    for k in range(5):
        x = x0 + 6.0 * k
        xi = min(max(x, x0 + 0.13), x1 - 0.13)
        for y in (y0 + 0.16, y1 - 0.16):
            box(F, (xi - 0.12, y - 0.15, TOP), (xi + 0.12, y + 0.15, EAVE)); box('q_steel', (xi - 0.2, y - 0.22, TOP), (xi + 0.2, y + 0.22, TOP + 0.03))
            collide((xi - 0.12, y - 0.15, 0.0), (xi + 0.12, y + 0.15, EAVE))
        beam(F, (xi, y0 + 0.16, EAVE - 0.05), (xi, ym, RIDGE - 0.25), 0.2, 0.34); beam(F, (xi, y1 - 0.16, EAVE - 0.05), (xi, ym, RIDGE - 0.25), 0.2, 0.34)
        beam(F, (xi, y0 + 0.3, EAVE - 0.9), (xi, y0 + 1.6, EAVE + 0.1), 0.18, 0.2); beam(F, (xi, y1 - 0.3, EAVE - 0.9), (xi, y1 - 1.6, EAVE + 0.1), 0.18, 0.2)      # the haunches
        # the bay's yellow bump posts at each column's foot (front)
        cyl('q_paint_y', (xi, y0 - 0.25, TOP), (xi, y0 - 0.25, 1.1), 0.08, 8); collide((xi - 0.1, y0 - 0.35, 0.0), (xi + 0.1, y0 - 0.15, 1.1))
    # purlins, eaves beams, wind bracing in the back wall's end bays
    for s in (-1, 1):
        for k in range(5):
            t = (k + 0.3) / 4.6
            y = ym + s * (ym - y0 - 0.1) * (1.0 - t); z = EAVE + (RIDGE - EAVE) * t - 0.02
            beam('q_galv', (x0, y, z), (x1, y, z), 0.07, 0.16)
    for (xa, xb) in ((x0 + 0.13, x0 + 6.0), (x1 - 6.0, x1 - 0.13)):
        beam('q_galv', (xa, y1 - 0.2, TOP + 0.2), (xb, y1 - 0.2, EAVE - 0.3), 0.05); beam('q_galv', (xb, y1 - 0.2, TOP + 0.2), (xa, y1 - 0.2, EAVE - 0.3), 0.05)
    # the roof: two slopes of corrugated sheet with an overhang at the front, a ridge cap, a gutter
    T = 0.05; ov = 0.6
    slope = (RIDGE - EAVE) / (ym - y0)
    zf = EAVE - ov * slope
    hexa('q_clad', [(x0 - 0.15, y0 - ov, zf + 0.12), (x1 + 0.15, y0 - ov, zf + 0.12), (x1 + 0.15, ym, RIDGE + 0.12), (x0 - 0.15, ym, RIDGE + 0.12),
                    (x0 - 0.15, y0 - ov, zf + 0.12 + T), (x1 + 0.15, y0 - ov, zf + 0.12 + T), (x1 + 0.15, ym, RIDGE + 0.12 + T), (x0 - 0.15, ym, RIDGE + 0.12 + T)])
    hexa('q_clad', [(x0 - 0.15, ym, RIDGE + 0.12), (x1 + 0.15, ym, RIDGE + 0.12), (x1 + 0.15, y1 + 0.15, EAVE + 0.09), (x0 - 0.15, y1 + 0.15, EAVE + 0.09),
                    (x0 - 0.15, ym, RIDGE + 0.12 + T), (x1 + 0.15, ym, RIDGE + 0.12 + T), (x1 + 0.15, y1 + 0.15, EAVE + 0.09 + T), (x0 - 0.15, y1 + 0.15, EAVE + 0.09 + T)])
    box('q_galv', (x0 - 0.2, ym - 0.2, RIDGE + 0.14), (x1 + 0.2, ym + 0.2, RIDGE + 0.2))
    box('q_galv', (x0 - 0.15, y0 - ov - 0.14, zf + 0.0), (x1 + 0.15, y0 - ov, zf + 0.12))
    for x in (x0 + 0.1, x1 - 0.1): cyl('q_galv', (x, y0 - 0.1, TOP), (x, y0 - 0.1, zf), 0.05, 8, False)
    # the cladding: the back wall, the two end walls with their gables; a block upstand at their foot
    W = 0.07
    box('q_clad', (x0, y1 - W, 1.2), (x1, y1, EAVE + 0.08)); collide((x0, y1 - 0.25, 0.0), (x1, y1, EAVE))
    for (xa, xb) in ((x0, x0 + W), (x1 - W, x1)):
        box('q_clad', (xa, y0, 1.2), (xb, y1 - W, EAVE))
        hexa('q_clad', [(xa, y0, EAVE), (xb, y0, EAVE), (xb, ym, EAVE), (xa, ym, EAVE), (xa, y0, EAVE + 0.001), (xb, y0, EAVE + 0.001), (xb, ym, RIDGE + 0.1), (xa, ym, RIDGE + 0.1)])
        hexa('q_clad', [(xa, ym, EAVE), (xb, ym, EAVE), (xb, y1 - W, EAVE), (xa, y1 - W, EAVE), (xa, ym, RIDGE + 0.1), (xb, ym, RIDGE + 0.1), (xb, y1 - W, EAVE + 0.001), (xa, y1 - W, EAVE + 0.001)])
        collide((min(xa, xb) - (0.18 if xa == x0 else 0.0), y0, 0.0), (max(xa, xb) + (0.18 if xa != x0 else 0.0), y1, RIDGE))
    box('q_concrete', (x0, y1 - 0.22, TOP), (x1, y1, 1.2)); box('q_concrete', (x0, y0, TOP), (x0 + 0.22, y1 - 0.22, 1.2)); box('q_concrete', (x1 - 0.22, y0, TOP), (x1, y1 - 0.22, 1.2))
    # the front: a fascia over the bays (its foot 4.5 m up), the bays' numbers, lamps
    box('q_clad', (x0, y0 - 0.02, 4.5), (x1, y0 + 0.05, EAVE + 0.02))
    box('q_paint_y', (x0, y0 - 0.03, 4.5), (x1, y0 - 0.02, 4.62))
    for k in range(4):
        xm = x0 + 3.0 + 6.0 * k
        box('q_paint_w', (xm - 0.35, y0 - 0.035, 4.72), (xm + 0.35, y0 - 0.02, 5.12)); text('q_paint_k', str(k + 1), 0.32, (xm, y0 - 0.04, 4.77), 'S')
        box('q_paint_k', (xm - 0.3, y0 - 0.3, 4.28), (xm + 0.3, y0 - 0.02, 4.48)); box('q_lamp_w', (xm - 0.26, y0 - 0.27, 4.265), (xm + 0.26, y0 - 0.05, 4.28))
        if k % 2 == 0: LIGHTS.append((xm + 3.0, y0 - 1.0, 4.1))
        # strip lamps under the rafters inside
        box('q_lamp_w', (xm - 0.8, ym - 0.08, EAVE + 0.2), (xm + 0.8, ym + 0.08, EAVE + 0.24)); box('q_paint_w', (xm - 0.85, ym - 0.1, EAVE + 0.24), (xm + 0.85, ym + 0.1, EAVE + 0.3))
        for xs in (xm - 0.7, xm + 0.7): cyl('q_steel', (xs, ym, EAVE + 0.3), (xs, ym, RIDGE - 0.3), 0.008, 3, False)
    LIGHTS_IN.append((x0 + 6.0, ym, EAVE - 0.2, 1.0)); LIGHTS_IN.append((x1 - 6.0, ym, EAVE - 0.2, 1.0))
    SHELTERS.append((x0, y0 - ov, x1, y1, RIDGE + 0.3))
    # ---- inside. BAY 4 (x 12 .. 18): the workshop - a bench along the back wall, a board of tools, shelves
    bx0, bx1, by = 12.5, 17.3, y1 - 0.22
    box('q_wood', (bx0, by - 0.8, 0.90), (bx1, by, 0.96))
    for u in (bx0 + 0.05, 0.5 * (bx0 + bx1) - 0.03, bx1 - 0.11):
        for v in (by - 0.75, by - 0.11): box('q_paint_g', (u, v, TOP), (u + 0.06, v + 0.06, 0.90))
    box('q_paint_g', (bx0, by - 0.78, 0.25), (bx1, by - 0.02, 0.29)); box('q_paint_g', (bx0, by - 0.8, 0.80), (bx1, by - 0.74, 0.90))
    collide((bx0, by - 0.8, 0.0), (bx1, by, 0.96))
    box('q_steel', (13.0, by - 0.7, 0.96), (13.3, by - 0.45, 1.12)); box('q_steel', (12.95, by - 0.78, 1.06), (13.35, by - 0.7, 1.14)); cyl('q_chrome', (13.15, by - 0.95, 1.08), (13.15, by - 0.7, 1.08), 0.012, 6)      # the vice
    box('q_paint_r', (14.2, by - 0.6, 0.96), (14.9, by - 0.2, 1.22)); box('q_chrome', (14.4, by - 0.42, 1.22), (14.7, by - 0.38, 1.26))                # a tool box
    cyl('q_paint_y', (15.6, by - 0.4, 0.96), (15.6, by - 0.4, 1.2), 0.11, 10); box('q_paint_k', (16.2, by - 0.65, 0.96), (16.9, by - 0.25, 1.1))
    for k in range(3): box(('q_paint_b', 'q_paint_r', 'q_paint_g')[k], (bx0 + 0.3 + 0.5 * k, by - 0.6, 0.29), (bx0 + 0.7 + 0.5 * k, by - 0.2, 0.62))    # crates under it
    box('q_desk', (bx0 + 0.2, by - 0.03, 1.25), (bx1 - 0.2, by, 2.35))                                       # the tool board
    Rt = random.Random(9)
    u = bx0 + 0.4
    while u < bx1 - 0.5:
        hgt = Rt.uniform(0.25, 0.6); w = Rt.uniform(0.03, 0.09)
        box(Rt.choice(('q_steel', 'q_chrome', 'q_paint_r', 'q_paint_k')), (u, by - 0.05, 1.5 + Rt.uniform(0, 0.25)), (u + w, by - 0.03, 1.5 + hgt + 0.25))
        u += w + Rt.uniform(0.08, 0.16)
    # racking along the east wall: uprights, beams, decks with boxes, cans and coils
    rx0, rx1 = x1 - 0.22 - 0.75, x1 - 0.22
    for y in (16.4, 18.6, 20.8, 23.0):
        for x in (rx0, rx1 - 0.06): box('q_paint_b', (x, y - 0.03, TOP), (x + 0.06, y + 0.03, 3.0))
    Rr = random.Random(12)
    for zz in (0.25, 1.1, 1.95, 2.8):
        for x in (rx0, rx1 - 0.06): box('q_steel_y', (x, 16.4, zz - 0.1), (x + 0.06, 23.0, zz))
        box('q_wood', (rx0, 16.45, zz), (rx1, 22.95, zz + 0.03))
        y = 16.6
        while y < 22.4 and zz < 2.7:
            w = Rr.uniform(0.35, 0.8); h = Rr.uniform(0.25, 0.65)
            r = Rr.random()
            if r < 0.5: box(Rr.choice(('q_desk', 'q_desk', 'q_paint_b', 'q_paint_k')), (rx0 + 0.08, y, zz + 0.03), (rx1 - 0.08, y + w, zz + 0.03 + h))
            elif r < 0.75: cyl(Rr.choice(('q_paint_r', 'q_paint_w', 'q_paint_g')), (rx0 + 0.4, y + w * 0.5, zz + 0.03), (rx0 + 0.4, y + w * 0.5, zz + 0.03 + min(h, 0.4)), min(w * 0.4, 0.17), 10)
            else: cyl('q_rubber', (rx0 + 0.4, y + w * 0.5, zz + 0.03), (rx0 + 0.4, y + w * 0.5, zz + 0.15), min(w * 0.5, 0.3), 12)
            y += w + Rr.uniform(0.05, 0.3)
    collide((rx0, 16.4, 0.0), (rx1, 23.0, 3.0))
    # BAY 3 (x 6 .. 12), at the back: oil drums, two on a pallet, a drip tray, a hand pump; a waste-oil tank
    for (dx, dy, g) in ((7.0, 24.3, 'q_drum'), (7.65, 24.3, 'q_drum'), (8.3, 24.3, 'q_paint_r'), (7.3, 23.7, 'q_drum'), (7.95, 23.7, 'q_paint_g')):
        drum(dx, dy, TOP, g)
    pallet(9.6, 24.0, 0.0); drum(9.3, 24.0, TOP + 0.14); drum(9.92, 24.0, TOP + 0.14, 'q_paint_r')
    cyl('q_chrome', (9.3, 24.0, TOP + 1.02), (9.3, 24.0, TOP + 1.5), 0.02, 6); beam('q_chrome', (9.3, 24.0, TOP + 1.5), (9.55, 24.0, TOP + 1.42), 0.03)
    collide((6.6, 23.3, 0.0), (10.4, 24.78, 1.1))
    box('q_paint_k', (10.8, 23.9, TOP), (11.8, 24.7, 1.0)); box('q_paint_y', (10.79, 24.0, 0.55), (10.8, 24.6, 0.8)); collide((10.8, 23.9, 0.0), (11.8, 24.7, 1.0))
    # BAY 1 (x -6 .. 0), at the back: tyres stacked, two leaning on the wall; gas bottles in a cage by the west wall
    for (tx, ty, n, r) in ((-5.0, 24.1, 5, 0.52), (-3.85, 24.15, 4, 0.52), (-2.7, 24.1, 5, 0.5), (-4.4, 23.0, 3, 0.52), (-1.6, 24.2, 3, 0.42)):
        for k in range(n): tyre_flat(tx + RNG.uniform(-0.03, 0.03), ty + RNG.uniform(-0.03, 0.03), TOP + 0.29 * k, r)
    collide((-5.6, 22.4, 0.0), (-1.1, 24.78, 1.5))
    for k in range(2):
        cyl('q_tyre', (-0.6 + 0.0 * k, 24.2 - 0.33 * k, TOP + 0.52), (-0.6 + 0.3, 24.3 - 0.33 * k, TOP + 0.62), 0.52, 14)
    cx, cy = x0 + 0.22, 17.0
    for k in range(3):
        cyl(('q_paint_r', 'q_paint_k', 'q_paint_r')[k], (cx + 0.25, cy + 0.3 * k, TOP), (cx + 0.25, cy + 0.3 * k, 1.35), 0.115, 10); cyl('q_chrome', (cx + 0.25, cy + 0.3 * k, 1.35), (cx + 0.25, cy + 0.3 * k, 1.5), 0.04, 6)
    for (a, b) in (((cx, cy - 0.2), (cx + 0.5, cy - 0.2)), ((cx + 0.5, cy - 0.2), (cx + 0.5, cy + 0.8)), ((cx + 0.5, cy + 0.8), (cx, cy + 0.8))):
        for zz in (0.3, 1.0, 1.7): beam('q_paint_y', (a[0], a[1], zz), (b[0], b[1], zz), 0.03)
        beam('q_paint_y', (a[0], a[1], TOP), (a[0], a[1], 1.7), 0.03)
    collide((cx, cy - 0.2, 0.0), (cx + 0.5, cy + 0.8, 1.7))
    # a trolley jack and a creeper in bay 4, a broom on the wall, a bin
    box('q_paint_r', (13.5, 21.0, TOP + 0.05), (14.4, 21.3, TOP + 0.17)); beam('q_steel', (13.5, 21.15, TOP + 0.15), (12.7, 21.15, TOP + 0.85), 0.03); cyl('q_steel', (14.3, 21.15, TOP + 0.17), (14.3, 21.15, TOP + 0.24), 0.07, 8)
    cyl('q_paint_g', (12.4, 23.2, TOP), (12.4, 23.2, 0.95), 0.27, 10)
    wall_lamp(x0, 20.0, 3.8, 'W', lit=False); wall_lamp(x1, 20.0, 3.8, 'E', lit=False)
    # the people's ways and what they see to
    NODES.extend([('yard', -9.0, 9.0, TOP), ('shed', 9.0, 13.2, TOP), ('shed_in', 14.6, 21.0, TOP), ('store', -11.5, 14.0, TOP)])
    LINKS.extend([('off_out', 'yard'), ('yard', 'shed'), ('shed', 'shed_in'), ('yard', 'store'), ('off_out', 'store'), ('store', 'shed')])
    SPOTS.append(('tech', 13.8, by - 1.25, TOP, 0.0, 1.0)); SPOTS.append(('tech', 15.8, by - 1.25, TOP, 0.0, 1.0))
    SPOTS.append(('tech', 8.2, 22.9, TOP, 0.0, 1.0)); SPOTS.append(('tech', -3.6, 21.9, TOP, 0.0, 1.0))


def pallet(x, y, ang, z=TOP):
    fr = Frame(x, y, z, ang)
    for k in range(5): fr.box('q_wood', (-0.6, -0.5 + 0.22 * k, 0.11), (0.6, -0.38 + 0.22 * k, 0.14))
    for k in range(3): fr.box('q_wood', (-0.6 + 0.55 * k, -0.5, 0.0), (-0.5 + 0.55 * k, 0.5, 0.11))
    return fr


# ------------------------------------------------------------------ THE MATERIAL BAYS and their heaps
def block_wall(xa, ya, xb, yb, courses=4, g='q_concrete'):
    """A wall of interlocking concrete blocks (1.6 x 0.6 x 0.6 m), laid in bond."""
    L = math.hypot(xb - xa, yb - ya); ang = math.atan2(yb - ya, xb - xa)
    fr = Frame(xa, ya, TOP, ang)
    for c in range(courses):
        u = -0.8 if c % 2 else 0.0
        while u < L - 0.01:
            a, b = max(u, 0.0), min(u + 1.6, L)
            if b - a > 0.05:
                fr.box(g, (a + 0.012, -0.3, c * 0.6 + 0.008), (b - 0.012, 0.3, c * 0.6 + 0.6))
                if c == courses - 1 and b - a > 1.0:
                    for s in (0.4, 1.2): fr.box(g, (a + s - 0.15, -0.15, c * 0.6 + 0.6), (a + s + 0.15, 0.15, c * 0.6 + 0.67))      # the lifting studs
            u += 1.6
    fr.collide((0.0, -0.3, -TOP), (L, 0.3, courses * 0.6))


def bay_heap(x0, y0, x1, y1, H, g, seed):
    """A heap tipped into a three-sided bay (its back at y0, open toward y1): a lumpy dome banked against
    the back and the side walls, its toe running out toward the front. Smooth normals."""
    R = random.Random(seed)
    nx, ny = 26, 28
    ph = [(R.uniform(0.6, 2.4), R.uniform(0.6, 2.4), R.uniform(0, TAU), R.uniform(0, TAU), R.uniform(0.03, 0.07)) for _ in range(6)]
    skew = R.uniform(-0.18, 0.18); front = R.uniform(0.78, 0.95)
    def Hh(u, v):
        if v < 0.28: p = 0.86 + 0.14 * (v / 0.28)
        else: p = max(0.0, 1.0 - (v - 0.28) / (front - 0.28)); p = p * p * (3 - 2 * p) if p < 1 else 1.0
        s = 0.72 + 0.28 * math.sin(math.pi * min(max(u + skew * (u - 0.5) * 2 * (1 - u), 0.0), 1.0)) ** 0.8
        l = sum(a * math.sin(fu * u * TAU + pu) * math.sin(fv * v * TAU + pv) for fu, fv, pu, pv, a in ph)
        h = H * p * s * (1.0 + l * 1.2)
        return TOP + h if p > 0.0 and h > 0.0 else TOP - 0.04
    P = [[Vector((x0 + (x1 - x0) * i / nx, y0 + (y1 - y0) * j / ny, Hh(i / nx, j / ny))) for i in range(nx + 1)] for j in range(ny + 1)]
    N = [[Vector((0, 0, 0)) for i in range(nx + 1)] for j in range(ny + 1)]
    flip = (x1 - x0) * (y1 - y0) < 0
    for j in range(ny):
        for i in range(nx):
            a, b, c, d = P[j][i], P[j][i + 1], P[j + 1][i + 1], P[j + 1][i]
            fn = (b - a).cross(c - a) + (c - a).cross(d - a)
            if flip: fn = -fn
            for (jj, ii) in ((j, i), (j, i + 1), (j + 1, i + 1), (j + 1, i)): N[jj][ii] += fn
    for j in range(ny):
        for i in range(nx):
            a, b, c, d = P[j][i], P[j][i + 1], P[j + 1][i + 1], P[j + 1][i]
            if max(a.z, b.z, c.z, d.z) < TOP: continue
            na, nb, nc, nd = N[j][i], N[j][i + 1], N[j + 1][i + 1], N[j + 1][i]
            if flip: tri(g, a, c, b, (na, nc, nb)); tri(g, a, d, c, (na, nd, nc))
            else: tri(g, a, b, c, (na, nb, nc)); tri(g, a, c, d, (na, nc, nd))
    for k in range(10):                                                                               # spilled lumps at the toe
        ball(g, (R.uniform(x0 + 0.5, x1 - 0.5), y0 + (y1 - y0) * R.uniform(front - 0.05, min(front + 0.12, 1.0)), TOP), R.uniform(0.12, 0.3), 1.0, 0.4, 7, 4)
    collide((x0 + 0.4, y0, 0.0), (x1 - 0.4, y0 + (y1 - y0) * 0.5, H * 0.55))


def material_bays():
    xa, xb, yb, yf = -33.8, -13.6, -25.0, -17.0
    n = 3; pitch = (xb - xa) / n
    block_wall(xa, yb, xb, yb)
    for k in range(n + 1):
        x = xa + pitch * k
        block_wall(x, yb + 0.3, x, yf, courses=4)
    for k, (g, H, nm) in enumerate((('q_sand', 2.5, 'SAND'), ('q_gravel', 2.2, 'GRAVEL'), ('w_millings', 2.7, 'MILLINGS'))):
        x0, x1 = xa + pitch * k + 0.3, xa + pitch * (k + 1) - 0.3
        bay_heap(x0 - 0.05, yb + 0.25, x1 + 0.05, yf + 0.6, H, g, 40 + k)
        # the bay's name on a plate on the dividing wall's end
        xp = xa + pitch * (k + 1)
        box('q_paint_w', (xp - 1.5 - 0.02, yf + 0.0, 1.55), (xp - 0.3, yf + 0.02, 2.05)) if False else None
        box('q_paint_w', (xp - 0.3, yf, 1.45), (xp + 0.3, yf + 0.02, 1.95))
        text('q_paint_k', nm, 0.12, (xp, yf + 0.025, 1.64), 'N')
    SPOTS.append(('tech', -23.7, -15.2, TOP, 0.0, -1.0))
    NODES.append(('bays', -22.0, -13.0, TOP)); LINKS.append(('bays', 'yard'))


# ------------------------------------------------------------------ THE ASPHALT PLANT
def conveyor(p0, p1, w=0.8, legs=True, load='q_gravel'):
    """A belt conveyor: two stringers, cross members and idlers, the belt with a ridge of stone on it, a
    hand rail and walkway on one side, pulleys and a drive, trestles to the ground."""
    p0, p1 = Vector(p0), Vector(p1)
    d = p1 - p0; L = d.length
    ax = d / L
    side = Vector((-ax.y, ax.x, 0.0)).normalized()
    up = side.cross(ax).normalized()
    hw = w * 0.5 + 0.12
    for s in (-1, 1): beam('q_steel_y', p0 + side * (s * hw), p1 + side * (s * hw), 0.10, 0.26)
    n = max(2, int(L / 1.5))
    for i in range(n + 1):
        q = p0 + d * (i / n)
        beam('q_steel_y', q + side * (-hw) - up * 0.1, q + side * hw - up * 0.1, 0.06, 0.06)
        cyl('q_steel', q + side * (-w * 0.5) + up * 0.10, q + side * (w * 0.5) + up * 0.10, 0.05, 6)
    a0 = p0 + side * (-0.5 * w) + up * 0.16; a1 = p0 + side * (0.5 * w) + up * 0.16
    b0 = p1 + side * (-0.5 * w) + up * 0.16; b1 = p1 + side * (0.5 * w) + up * 0.16
    quad2('q_rubber', a0, a1, b1, b0)
    quad2('q_rubber', a0 - up * 0.3, a1 - up * 0.3, b1 - up * 0.3, b0 - up * 0.3)                       # the return strand
    quad(load, p0 + up * 0.28, p0 + side * (0.32 * w) + up * 0.165, p1 + side * (0.32 * w) + up * 0.165, p1 + up * 0.28)
    quad(load, p1 + up * 0.28, p1 - side * (0.32 * w) + up * 0.165, p0 - side * (0.32 * w) + up * 0.165, p0 + up * 0.28)
    cyl('q_steel', p0 + side * (-w * 0.55), p0 + side * (w * 0.55), 0.2, 12); cyl('q_steel', p1 + side * (-w * 0.55), p1 + side * (w * 0.55), 0.26, 12)
    cyl('q_paint_b', p1 + side * (w * 0.55 + 0.08) - up * 0.05, p1 + side * (w * 0.55 + 0.7) - up * 0.05, 0.2, 10)
    if legs:
        for i in range(n + 1):
            q = p0 + d * (i / n) + side * (hw + 0.55)
            beam('q_steel_y', q - up * 0.1, q + up * 1.0, 0.04)
        beam('q_steel_y', p0 + side * (hw + 0.55) + up * 1.0, p1 + side * (hw + 0.55) + up * 1.0, 0.045)
        beam('q_steel_y', p0 + side * (hw + 0.55) + up * 0.5, p1 + side * (hw + 0.55) + up * 0.5, 0.03)
        beam('q_grate', p0 + side * (hw + 0.28) - up * 0.1, p1 + side * (hw + 0.28) - up * 0.1, 0.55, 0.03)
        nl = max(1, int(L / 4.0))
        for i in range(nl + 1):
            q = p0 + d * (i / nl) - up * 0.15
            if q.z < 0.9: continue
            for s in (-1, 1):
                foot = Vector((q.x + side.x * s * (hw + 0.3), q.y + side.y * s * (hw + 0.3), TOP))
                beam('q_steel_y', q + side * (s * hw), foot, 0.12)
                box('q_concrete', (foot.x - 0.25, foot.y - 0.25, TOP - 0.2), (foot.x + 0.25, foot.y + 0.25, TOP + 0.12))
            beam('q_steel_y', q + side * (-hw) - Vector((0, 0, q.z * 0.5)), q + side * hw - Vector((0, 0, q.z * 0.5)), 0.07)
            collide((q.x - hw - 0.4, q.y - hw - 0.4, 0.0), (q.x + hw + 0.4, q.y + hw + 0.4, q.z + 0.4))


def cold_bins(x, ya, n=4, pitch=2.5):
    """The cold-feed bins: a row of n steel hoppers on a frame, a feeder belt under each onto the
    gathering belt; heaped with stone. The loader fills them from the west."""
    for k in range(n):
        y = ya + pitch * (k + 0.5)
        Z0, Z1 = 1.55, 3.7
        rim = [(x - 1.55, y - 1.2), (x + 1.55, y - 1.2), (x + 1.55, y + 1.2), (x - 1.55, y + 1.2)]
        bot = [(x - 0.4, y - 0.3), (x + 0.4, y - 0.3), (x + 0.4, y + 0.3), (x - 0.4, y + 0.3)]
        for i in range(4):
            j = (i + 1) % 4
            quad2('q_paint_g', (bot[i][0], bot[i][1], Z0), (bot[j][0], bot[j][1], Z0), (rim[j][0], rim[j][1], Z1), (rim[i][0], rim[i][1], Z1))
            beam('q_steel', (rim[i][0], rim[i][1], Z1), (rim[j][0], rim[j][1], Z1), 0.12, 0.14)
        # the back board (east) and the wings: the loader tips against them
        box('q_paint_g', (x + 1.5, y - 1.2, Z1), (x + 1.56, y + 1.2, Z1 + 0.9))
        for s in (-1, 1): quad2('q_paint_g', (x + 1.53, y + s * 1.2, Z1), (x + 1.53, y + s * 1.2, Z1 + 0.9), (x + 0.2, y + s * 1.2, Z1), (x + 0.2, y + s * 1.2, Z1))
        # the stone in it: a low dome
        g = ('q_gravel', 'q_sand', 'q_gravel', 'w_millings')[k % 4]
        seg = 10
        for i in range(seg):
            a0, a1 = TAU * i / seg, TAU * (i + 1) / seg
            p0 = (x + 1.3 * math.cos(a0), y + 1.0 * math.sin(a0), Z1 - 0.25); p1 = (x + 1.3 * math.cos(a1), y + 1.0 * math.sin(a1), Z1 - 0.25)
            tri(g, (x + 0.2, y, Z1 + 0.35), p0, p1, ((0, 0, 1), (math.cos(a0), math.sin(a0), 0.8), (math.cos(a1), math.sin(a1), 0.8)))
        box('q_paint_b', (x - 0.45, y - 0.35, Z0 - 0.35), (x + 0.45, y + 0.35, Z0))                         # the feeder
        cyl('q_paint_b', (x - 0.9, y, Z0 - 0.2), (x - 0.45, y, Z0 - 0.2), 0.14, 8)
        text('q_paint_w', str(k + 1), 0.4, (x - 1.0, y, 2.55), 'W') if False else None
    y0, y1 = ya, ya + pitch * n
    for y in [ya + pitch * k for k in range(n + 1)]:
        yy = min(max(y, y0 + 0.08), y1 - 0.08)
        for xx in (x - 1.5, x + 1.5):
            box('q_steel_y', (xx - 0.08, yy - 0.08, TOP), (xx + 0.08, yy + 0.08, 3.7)); collide((xx - 0.1, yy - 0.1, 0.0), (xx + 0.1, yy + 0.1, 3.7))
        beam('q_steel_y', (x - 1.5, yy, 1.5), (x + 1.5, yy, 1.5), 0.1)
    for xx in (x - 1.5, x + 1.5):
        beam('q_steel_y', (xx, y0, 3.62), (xx, y1, 3.62), 0.12, 0.16); beam('q_steel_y', (xx, y0, 1.5), (xx, y1, 1.5), 0.1)
        beam('q_steel', (xx, y0 + 0.1, TOP + 0.1), (xx, y0 + pitch, 1.5), 0.05); beam('q_steel', (xx, y1 - 0.1, TOP + 0.1), (xx, y1 - pitch, 1.5), 0.05)
    collide((x - 1.6, y0, 1.2), (x + 1.6, y1, 4.6))
    conveyor((x, y0 - 0.3, 0.75), (x, y1 + 0.9, 0.75), 0.7, legs=False)
    collide((x - 0.6, y0 - 0.4, 0.0), (x + 0.6, y1 + 1.0, 1.1))


def dryer(x, y0, y1, zc0=3.95, zc1=3.45, r=1.1):
    """The dryer drum: a long steel drum on two riding rings and trunnions, sloping down to its burner
    end, a feed hood at the high end, the burner and its blower at the low end, a frame under it."""
    p0, p1 = Vector((x, y0, zc0)), Vector((x, y1, zc1))
    cyl('q_steel', p0, p1, r, 28)
    ax = (p1 - p0).normalized()
    for t in (0.22, 0.78):
        c = p0 + (p1 - p0) * t
        cyl('q_galv', c - ax * 0.12, c + ax * 0.12, r + 0.12, 28)
        for s in (-1, 1):                                                                                # the trunnion rollers on their stands
            cyl('q_steel', (x + s * 0.95, c.y - 0.15, c.z - r - 0.05), (x + s * 0.95, c.y + 0.15, c.z - r - 0.05), 0.2, 10)
            box('q_steel_y', (x + s * 0.95 - 0.25, c.y - 0.3, c.z - r - 0.55), (x + s * 0.95 + 0.25, c.y + 0.3, c.z - r - 0.25))
    c = p0 + (p1 - p0) * 0.5
    cyl('q_paint_k', c - ax * 0.08, c + ax * 0.08, r + 0.16, 28)                                           # the girth gear
    box('q_paint_b', (x + r + 0.1, c.y - 0.5, c.z - r - 0.3), (x + r + 0.9, c.y + 0.5, c.z - r + 0.5))      # its drive
    for k in range(10):                                                                                   # lifter bolts along the shell
        a = TAU * k / 10
        beam('q_galv', p0 + (p1 - p0) * 0.3 + Vector((math.cos(a), 0, math.sin(a))) * (r + 0.01), p0 + (p1 - p0) * 0.7 + Vector((math.cos(a), 0, math.sin(a))) * (r + 0.01), 0.05, 0.03)
    # the frame: two long beams, legs, cross ties
    zb = zc1 - r - 0.55
    for s in (-1, 1):
        beam('q_steel_y', (x + s * 0.95, y0 - 0.3, zb + 0.35), (x + s * 0.95, y1 + 0.3, zb - 0.15), 0.2, 0.3)
        for t in (0.03, 0.35, 0.67, 0.97):
            yy = y0 + (y1 - y0) * t
            box('q_steel_y', (x + s * 0.95 - 0.1, yy - 0.1, TOP), (x + s * 0.95 + 0.1, yy + 0.1, zb + 0.2 - 0.5 * t + 0.1))
            box('q_concrete', (x + s * 0.95 - 0.3, yy - 0.3, TOP - 0.2), (x + s * 0.95 + 0.3, yy + 0.3, TOP + 0.15))
    for t in (0.03, 0.35, 0.67, 0.97):
        yy = y0 + (y1 - y0) * t
        beam('q_steel_y', (x - 0.95, yy, 1.0), (x + 0.95, yy, 1.0), 0.1); beam('q_steel', (x - 0.95, yy, TOP + 0.2), (x + 0.95, yy, 1.9), 0.05)
    collide((x - r - 0.2, y0 - 0.3, 0.0), (x + r + 0.2, y1 + 0.3, zc0 + r))
    # the feed hood (south, high end): a box the belt drops into, the dust duct's stub on top
    box('q_paint_g', (x - 1.25, y0 - 1.3, zc0 - 1.3), (x + 1.25, y0 + 0.15, zc0 + 1.35))
    for xx in (x - 1.15, x + 1.15): box('q_steel_y', (xx - 0.08, y0 - 1.2, TOP), (xx + 0.08, y0 - 1.04, zc0 - 1.3))
    collide((x - 1.25, y0 - 1.3, 0.0), (x + 1.25, y0 + 0.15, zc0 + 1.35))
    # the burner end (north): the discharge box, the burner's barrel, the blower, the fuel line
    box('q_paint_g', (x - 1.3, y1 - 0.15, zc1 - 1.7), (x + 1.3, y1 + 0.9, zc1 + 1.3))
    cyl('q_paint_r', (x, y1 + 0.9, zc1), (x, y1 + 2.0, zc1), 0.42, 14)
    cyl('q_paint_r', (x, y1 + 1.6, zc1), (x + 0.9, y1 + 1.6, zc1 - 0.5), 0.3, 10); box('q_paint_b', (x + 0.7, y1 + 1.2, zc1 - 1.1), (x + 1.4, y1 + 2.0, zc1 - 0.3))
    for xx in (x - 0.5, x + 0.5): box('q_steel_y', (xx - 0.06, y1 + 1.5, TOP), (xx + 0.06, y1 + 1.62, zc1 - 0.42))
    collide((x - 1.4, y1 - 0.15, 0.0), (x + 1.4, y1 + 2.0, zc1 + 1.3))


def silo(x, y, r=1.9, zb=6.0, zt=13.0, zg=4.3):
    """The hot-mix storage silo on four legs (a lorry stands under it): a tall cylinder, a cone down to
    the gate, a deck and rails on top, a ladder with a cage up the west side."""
    cyl('q_galv', (x, y, zb), (x, y, zt), r, 28)
    for z in (zb + 0.05, zb + 2.3, zb + 4.6, zt - 0.1): cyl('q_steel', (x, y, z - 0.05), (x, y, z + 0.05), r + 0.03, 28, False)
    cyl('q_galv', (x, y, zg), (x, y, zb), 0.55, 28, False, r)                                              # the cone
    box('q_paint_k', (x - 0.6, y - 0.6, zg - 0.3), (x + 0.6, y + 0.6, zg)); cyl('q_chrome', (x + 0.6, y, zg - 0.15), (x + 1.3, y, zg - 0.15), 0.05, 8)
    L = r * 0.72
    for sx in (-1, 1):
        for sy in (-1, 1):
            box('q_steel_y', (x + sx * L - 0.14, y + sy * L - 0.14, TOP), (x + sx * L + 0.14, y + sy * L + 0.14, zb + 0.6))
            box('q_concrete', (x + sx * L - 0.4, y + sy * L - 0.4, TOP - 0.2), (x + sx * L + 0.4, y + sy * L + 0.4, TOP + 0.2))
            collide((x + sx * L - 0.2, y + sy * L - 0.2, 0.0), (x + sx * L + 0.2, y + sy * L + 0.2, zb))
    for s in (-1, 1):
        for z in (zg + 0.1, zb - 0.2):
            beam('q_steel_y', (x - L, y + s * L, z), (x + L, y + s * L, z), 0.12); beam('q_steel_y', (x + s * L, y - L, z), (x + s * L, y + L, z), 0.12)
        beam('q_steel', (x + s * L, y - L, TOP + 0.3), (x + s * L, y + L, zg), 0.06); beam('q_steel', (x + s * L, y + L, TOP + 0.3), (x + s * L, y - L, zg), 0.06)     # cross bracing on the two sides a lorry does not pass
    collide((x - r, y - r, zg - 0.3), (x + r, y + r, zt + 1.1))
    # the deck and its rail on top
    cyl('q_grate', (x, y, zt), (x, y, zt + 0.05), r + 0.05, 28)
    n = 16
    for i in range(n):
        a0, a1 = TAU * i / n, TAU * (i + 1) / n
        p0 = Vector((x + r * math.cos(a0), y + r * math.sin(a0), zt)); p1 = Vector((x + r * math.cos(a1), y + r * math.sin(a1), zt))
        beam('q_paint_y', p0, p0 + Vector((0, 0, 1.1)), 0.04)
        for zz in (0.55, 1.1): beam('q_paint_y', p0 + Vector((0, 0, zz)), p1 + Vector((0, 0, zz)), 0.04)
    box('q_paint_g', (x - 0.5, y - 0.5, zt + 0.05), (x + 0.5, y + 0.5, zt + 0.6))                        # the inlet's hood
    # the ladder (west) with hoops from 2.4 m up
    lx = x - r - 0.22
    for s in (-0.22, 0.22): beam('q_galv', (lx, y + s, TOP), (lx, y + s, zt + 1.1), 0.04)
    for k in range(int((zt + 0.9) / 0.3)): beam('q_galv', (lx, y - 0.22, 0.3 + 0.3 * k), (lx, y + 0.22, 0.3 + 0.3 * k), 0.025)
    for z in (zb + 0.5, zb + 3.5, zt - 0.4): beam('q_galv', (lx, y - 0.22, z), (lx + 0.22, y - 0.22, z), 0.03); beam('q_galv', (lx, y + 0.22, z), (lx + 0.22, y + 0.22, z), 0.03)
    hoops = []
    z = 2.4
    while z < zt + 0.9:
        pts = [Vector((lx - 0.36 - 0.36 * math.cos(math.pi * (i / 6.0 - 0.5) * 1.0) * 0.0 - 0.38 * math.cos(math.pi * (i / 6.0 - 0.5)), y + 0.38 * math.sin(math.pi * (i / 6.0 - 0.5)), z)) for i in range(7)]
        pts = [Vector((lx, y - 0.22, z))] + [Vector((lx - 0.72 * math.sin(math.pi * i / 6.0) , y - 0.36 * math.cos(math.pi * i / 6.0), z)) for i in range(7)] + [Vector((lx, y + 0.22, z))]
        for a, b in zip(pts[:-1], pts[1:]): beam('q_galv', a, b, 0.012, 0.04)
        hoops.append(pts); z += 0.9
    for i in (2, 4, 6):
        beam('q_galv', hoops[0][i], hoops[-1][i], 0.012, 0.04)
    collide((lx - 0.75, y - 0.4, 0.0), (lx + 0.1, y + 0.4, 2.2))


def plant():
    BX = 31.0                                        # the bins' and the dryer's line
    cold_bins(BX, -14.2)
    conveyor((BX, -3.0, 0.75), (BX, 8.4, 5.05), 0.7)                                                    # up to the dryer's hood
    dryer(BX, 9.6, 16.4)
    # the hot elevator: a tall casing beside the burner end, its boot fed by a drag conveyor from the dryer's
    # discharge, its head chute to the silo's top
    ex, ey = 28.6, 19.6
    SX, SY = 24.6, 19.6
    box('q_paint_g', (ex - 0.45, ey - 0.4, TOP), (ex + 0.45, ey + 0.4, 14.9)); box('q_paint_g', (ex - 0.6, ey - 0.55, 14.9), (ex + 0.6, ey + 0.55, 15.7))
    for z in (2.0, 4.5, 7.0, 9.5, 12.0, 14.4): box('q_steel', (ex - 0.48, ey - 0.43, z), (ex + 0.48, ey + 0.43, z + 0.08))
    cyl('q_paint_b', (ex + 0.6, ey, 15.3), (ex + 1.2, ey, 15.3), 0.25, 10)
    collide((ex - 0.6, ey - 0.55, 0.0), (ex + 0.6, ey + 0.55, 15.7))
    beam('q_paint_g', (BX, 17.0, 2.0), (ex + 0.2, ey - 0.2, 0.9), 0.6, 0.5); collide((ex, 17.0, 0.0), (BX + 0.4, ey, 2.3))
    beam('q_paint_g', (ex - 0.4, ey, 14.6), (SX + 0.2, SY, 13.5), 0.55, 0.55)
    for t in (0.3, 0.7): beam('q_steel', (ex - 0.45, ey, 13.6 - 3.0 * t), (ex - 0.4 + (SX + 0.2 - ex + 0.4) * t, SY, 14.5 - 1.1 * t - 0.3), 0.06)
    silo(SX, SY)
    # the bag filter: a box on legs with hoppers under it, the duct from the dryer's hood, the fan, the stack
    fx0, fx1, fy0, fy1 = 32.9, 35.2, 10.6, 15.4
    box('q_clad', (fx0, fy0, 3.6), (fx1, fy1, 7.2)); box('q_galv', (fx0 - 0.05, fy0 - 0.05, 7.2), (fx1 + 0.05, fy1 + 0.05, 7.3))
    for k in range(2):
        yy = fy0 + 1.2 + 2.4 * k
        cyl('q_galv', (0.5 * (fx0 + fx1), yy, 2.3), (0.5 * (fx0 + fx1), yy, 3.6), 0.2, 4, False, 1.55)
    for xx in (fx0 + 0.1, fx1 - 0.1):
        for yy in (fy0 + 0.1, 0.5 * (fy0 + fy1), fy1 - 0.1): box('q_steel_y', (xx - 0.08, yy - 0.08, TOP), (xx + 0.08, yy + 0.08, 3.6))
    for yy in (fy0 + 0.1, fy1 - 0.1): beam('q_steel', (fx0 + 0.1, yy, TOP + 0.2), (fx1 - 0.1, yy, 3.4), 0.05); beam('q_steel', (fx1 - 0.1, yy, TOP + 0.2), (fx0 + 0.1, yy, 3.4), 0.05)
    for k in range(6): box('q_galv', (fx0 + 0.3 + 0.32 * k, fy0 + 0.4, 7.3), (fx0 + 0.5 + 0.32 * k, fy1 - 0.4, 7.42))
    collide((fx0, fy0, 0.0), (fx1, fy1, 7.4))
    cyl('q_galv', (BX, 8.9, 5.3), (BX, 8.9, 6.4), 0.4, 12, False); cyl('q_galv', (BX, 8.9, 6.4), (34.0, 10.0, 6.4), 0.4, 12); cyl('q_galv', (34.0, 10.0, 6.4), (34.0, 10.7, 6.0), 0.4, 12)
    stx, sty = 34.0, 18.2
    box('q_paint_b', (stx - 0.7, 16.0, TOP), (stx + 0.7, 17.2, 1.6)); cyl('q_galv', (stx, 15.4, 4.2), (stx, 16.6, 1.4), 0.35, 10)
    cyl('q_galv', (stx, 17.2, 0.9), (stx, sty, 0.9), 0.35, 10)
    cyl('q_galv', (stx, sty, TOP), (stx, sty, 13.2), 0.5, 18, True, 0.42)
    for z in (4.0, 8.0, 12.9): cyl('q_steel', (stx, sty, z), (stx, sty, z + 0.1), 0.52 - 0.006 * z, 18, False)
    cyl('q_paint_r', (stx, sty, 11.6), (stx, sty, 12.4), 0.45, 18, False)
    box('q_concrete', (stx - 0.9, sty - 0.9, TOP - 0.2), (stx + 0.9, sty + 0.9, TOP + 0.25))
    collide((stx - 0.8, 16.0, 0.0), (stx + 0.8, sty + 0.7, 13.2))
    # the bitumen tank: an upright lagged tank with its pipe to the mixer end, a ladder
    tx, ty = 26.4, 12.6
    cyl('q_galv', (tx, ty, 0.5), (tx, ty, 6.2), 1.15, 20); cyl('q_paint_k', (tx, ty, TOP), (tx, ty, 0.5), 1.2, 20, False)
    for z in (1.6, 3.2, 4.8): cyl('q_steel', (tx, ty, z), (tx, ty, z + 0.06), 1.17, 20, False)
    cyl('q_paint_k', (tx + 1.0, ty + 0.3, 1.0), (BX - 1.2, 15.6, 1.4), 0.07, 8)
    for s in (-0.2, 0.2): beam('q_galv', (tx - 1.2, ty + s, TOP), (tx - 1.2, ty + s, 6.6), 0.035)
    for k in range(21): beam('q_galv', (tx - 1.2, ty - 0.2, 0.3 + 0.3 * k), (tx - 1.2, ty + 0.2, 0.3 + 0.3 * k), 0.022)
    text('q_paint_k', 'BITUMEN', 0.3, (tx, ty - 1.16, 3.6), 'S') if False else None
    collide((tx - 1.25, ty - 1.2, 0.0), (tx + 1.2, ty + 1.2, 6.2))
    # THE CONTROL CABIN: a small real room (floor, roof, thin walls, windows toward the plant, a kit door)
    cx0, cx1, cy0, cy1 = 22.0, 25.2, 3.2, 5.8
    cz = TOP + 0.14; ch = 2.6; wt = 0.08
    box('q_cabin_d', (cx0, cy0, TOP), (cx1, cy1, cz)); collide((cx0, cy0, 0.0), (cx1, cy1, cz))
    box('q_cabin', (cx0 - 0.06, cy0 - 0.06, ch), (cx1 + 0.06, cy1 + 0.06, ch + 0.14)); collide((cx0, cy0, ch), (cx1, cy1, ch + 0.14))
    wall('q_cabin', 'x', cx0, cx1, cy0, cy0 + wt, cz, ch, [(cx0 + 0.5, cx1 - 0.5, cz + 0.95, cz + 2.0, 'win')])
    wall('q_cabin', 'x', cx0, cx1, cy1 - wt, cy1, cz, ch, [(cx0 + 0.6, cx1 - 0.6, cz + 0.95, cz + 2.0, 'win')])
    wall('q_cabin', 'y', cy0 + wt, cy1 - wt, cx1 - wt, cx1, cz, ch, [(cy0 + 0.4, cy1 - 0.4, cz + 0.95, cz + 2.0, 'win')])
    dy = cy0 + 0.75
    wall('q_cabin', 'y', cy0 + wt, cy1 - wt, cx0, cx0 + wt, cz, ch, [(dy, dy + 0.96, cz, cz + 2.02, 'door')])
    door('cabin', 's', NPC, (cx0 + wt * 0.5, dy + 0.96, cz), -90.0, 0.96, 2.02, -100.0, 0.9, 4.0, '#1c3a6e')
    box('q_grate', (cx0 - 0.8, dy - 0.15, TOP), (cx0 - 0.02, dy + 1.1, TOP + 0.07))
    box('q_desk', (cx0 + wt, cy0 + wt, cz), (cx1 - wt, cy1 - wt, cz + 0.012), bottom=False)
    box('q_desk', (cx1 - wt - 0.7, cy0 + 0.25, cz + 0.74), (cx1 - wt, cy1 - 0.25, cz + 0.78)); box('q_cabin_d', (cx1 - wt - 0.66, cy0 + 0.3, cz), (cx1 - wt - 0.1, cy1 - 0.3, cz + 0.74))
    collide((cx1 - wt - 0.7, cy0 + 0.25, cz), (cx1 - wt, cy1 - 0.25, cz + 0.78))
    for k in range(3):
        yy = cy0 + 0.7 + 0.6 * k
        box('q_black', (cx1 - wt - 0.25, yy - 0.26, cz + 0.84), (cx1 - wt - 0.22, yy + 0.26, cz + 1.17)); box('q_screen', (cx1 - wt - 0.257, yy - 0.24, cz + 0.86), (cx1 - wt - 0.25, yy + 0.24, cz + 1.15))
        box('q_black', (cx1 - wt - 0.24, yy - 0.03, cz + 0.78), (cx1 - wt - 0.2, yy + 0.03, cz + 0.86))
    box('q_paint_k', (cx1 - wt - 0.62, cy0 + 0.45, cz + 0.78), (cx1 - wt - 0.36, cy1 - 0.45, cz + 0.80))
    for k in range(8): cyl(('q_lamp_g', 'q_lamp_r', 'q_lamp_a')[k % 3], (cx1 - wt - 0.5, cy0 + 0.6 + 0.2 * k, cz + 0.80), (cx1 - wt - 0.5, cy0 + 0.6 + 0.2 * k, cz + 0.82), 0.02, 6)
    chair(cx1 - wt - 1.15, 0.5 * (cy0 + cy1), 0.5 * math.pi, cz)
    SEATS.append(('desk', cx1 - wt - 1.15, 0.5 * (cy0 + cy1), cz + 0.46, 1.0, 0.0))
    box('q_lamp_w', (cx0 + 1.0, 0.5 * (cy0 + cy1) - 0.07, ch - 0.03), (cx1 - 1.0, 0.5 * (cy0 + cy1) + 0.07, ch)); LIGHTS_IN.append((0.5 * (cx0 + cx1), 0.5 * (cy0 + cy1), ch - 0.4, 0.6))
    box('q_paint_w', (cx0 - 0.02, cy1 - 1.3, 1.5), (cx0, cy1 - 0.2, 1.9)); text('q_paint_k', 'PLANT CONTROL', 0.11, (cx0 - 0.025, cy1 - 0.75, 1.64), 'W')
    wall_lamp(cx0, cy1 - 0.75, 2.3, 'W')
    SHELTERS.append((cx0, cy0, cx1, cy1, ch + 0.3))
    # a panel on a stand by the bins, a heap of spilled stone, a walkway plate
    box('q_steel', (27.9, -2.0, TOP), (28.0, -1.9, 1.0)); box('q_paint_w', (27.7, -2.25, 1.0), (28.2, -1.65, 1.75)); box('q_paint_k', (27.69, -2.15, 1.3), (27.7, -1.75, 1.65))
    collide((27.7, -2.25, 0.0), (28.2, -1.65, 1.75))
    NODES.extend([('plant', 20.0, 6.0, TOP), ('cabin', 21.0, 4.45, TOP), ('cabin_in', 22.9, 4.45, cz), ('bins', 27.0, -3.5, TOP), ('silo', 22.2, 15.0, TOP)])
    LINKS.extend([('shed', 'plant'), ('yard', 'plant'), ('plant', 'cabin'), ('cabin', 'cabin_in'), ('plant', 'bins'), ('plant', 'silo'), ('silo', 'shed')])
    SPOTS.append(('tech', 27.3, -1.95, TOP, 1.0, 0.0)); SPOTS.append(('tech', 29.2, 13.0, TOP, 1.0, 0.0))


# ------------------------------------------------------------------ the machines and the stores
def tyre(fr, c, r, w, g='q_tyre', lugs=14, hub='q_yellow'):
    cx, cy, cz = c
    fr.cyl(g, (cx, cy - w * 0.5, cz), (cx, cy + w * 0.5, cz), r, 20)
    fr.cyl(hub, (cx, cy - w * 0.52, cz), (cx, cy + w * 0.52, cz), r * 0.55, 14)
    fr.cyl('q_steel', (cx, cy - w * 0.56, cz), (cx, cy + w * 0.56, cz), r * 0.2, 8)
    for k in range(lugs):
        a = TAU * k / lugs
        for s in (-1, 1):
            p0 = (cx + r * math.cos(a), cy + s * w * 0.1, cz + r * math.sin(a))
            p1 = (cx + (r + 0.05) * math.cos(a + 0.08 * s), cy + s * w * 0.48, cz + (r + 0.05) * math.sin(a + 0.08 * s))
            fr.beam(g, p0, p1, 0.12, 0.09)


def cab(fr, x0, x1, y0, y1, z0, z1, g='q_yellow'):
    for x in (x0, x1):
        for y in (y0, y1): fr.box(g, (x - 0.06, y - 0.06, z0), (x + 0.06, y + 0.06, z1))
    fr.box(g, (x0 - 0.08, y0 - 0.08, z1), (x1 + 0.08, y1 + 0.08, z1 + 0.12))
    fr.box('q_black', (x0, y0, z0), (x1, y1, z0 + 0.5))
    fr.box('q_glass', (x0 + 0.04, y0 + 0.04, z0 + 0.5), (x1 - 0.04, y1 - 0.04, z1))
    fr.box('q_seat', ((x0 + x1) / 2 - 0.25, (y0 + y1) / 2 - 0.25, z0 + 0.4), ((x0 + x1) / 2 + 0.25, (y0 + y1) / 2 + 0.25, z0 + 0.55))
    fr.box('q_lamp_a', ((x0 + x1) / 2 - 0.1, (y0 + y1) / 2 - 0.1, z1 + 0.12), ((x0 + x1) / 2 + 0.1, (y0 + y1) / 2 + 0.1, z1 + 0.3))
    for y in (y0 - 0.1, y1 + 0.1): fr.box('q_black', (x1 - 0.1, y - 0.03, z1 - 0.6), (x1 - 0.04, y + 0.03, z1 - 0.25))        # mirrors


def wheel_loader(x, y, ang, lift=0.3, s=0.8):
    """A wheel loader (the quarry's, four fifths its size): the front frame with the lift arms and the
    bucket on the ground, the rear frame with the engine and the counterweight, the cab over the joint."""
    fr = Frame(x, y, TOP, ang, s)
    R = 0.95
    for xx in (-1.6, 1.6):
        for sd in (-1, 1): tyre(fr, (xx, sd * 1.05, R), R, 0.75)
    fr.box('q_yellow', (0.0, -0.75, 0.6), (2.6, 0.75, 1.6))
    fr.box('q_yellow', (-3.6, -0.95, 0.6), (-0.2, 0.95, 1.7))
    fr.box('q_yellow', (-3.4, -0.9, 1.7), (-1.0, 0.9, 2.5))
    for k in range(7):
        for sd in (-1, 1): fr.box('q_black', (-3.3 + 0.32 * k, sd * 0.9 - 0.012, 1.8), (-3.15 + 0.32 * k, sd * 0.9 + 0.012, 2.4))
    fr.box('q_yellow', (-4.1, -1.0, 0.7), (-3.6, 1.0, 1.9))
    fr.box('q_black', (-4.12, -0.6, 1.0), (-4.1, 0.6, 1.7))
    fr.box('q_lamp_r', (-4.12, -0.9, 1.6), (-4.1, -0.7, 1.75)); fr.box('q_lamp_r', (-4.12, 0.7, 1.6), (-4.1, 0.9, 1.75))
    fr.cyl('q_steel', (-2.0, 0.5, 2.5), (-2.0, 0.5, 3.2), 0.08, 8)
    fr.cyl('q_black', (-2.6, -0.5, 2.5), (-2.6, -0.5, 2.85), 0.16, 8)                                    # the air cleaner
    for sd in (-1, 1):
        fr.box('q_yellow', (-2.6, sd * 1.05 - 0.4, 2.0), (-0.7, sd * 1.05 + 0.4, 2.08))
        fr.box('q_yellow', (0.9, sd * 1.05 - 0.4, 2.0), (2.3, sd * 1.05 + 0.4, 2.08))
        for k in range(3): fr.box('q_grate', (-0.9, sd * 1.15 - 0.25, 0.7 + 0.42 * k), (-0.55, sd * 1.15 + 0.25, 0.74 + 0.42 * k))      # the steps
        fr.box('q_lamp_w', (2.58, sd * 0.55 - 0.12, 1.3), (2.62, sd * 0.55 + 0.12, 1.5))
    cab(fr, -1.0, 0.4, -0.75, 0.75, 1.7, 3.6)
    for sd in (-0.55, 0.55):
        fr.beam('q_yellow', (0.6, sd, 1.7), (3.4, sd, 0.75 + lift), 0.2, 0.45)
        fr.cyl('q_chrome', (0.9, sd * 1.3, 1.1), (2.3, sd * 1.3, 1.5 + lift * 0.5), 0.07, 8)
    fr.beam('q_yellow', (1.6, 0.0, 2.1), (3.0, 0.0, 1.5 + lift), 0.25, 0.3)
    bx, bz = 3.4, 0.05 + lift
    for i in range(5):
        a0, a1 = math.radians(-60 + 30 * i), math.radians(-60 + 30 * (i + 1))
        p0 = [fr((bx + 0.2 + 0.6 * math.cos(a0), yy, bz + 0.75 - 0.75 * math.sin(a0))) for yy in (-1.5, 1.5)]
        p1 = [fr((bx + 0.2 + 0.6 * math.cos(a1), yy, bz + 0.75 - 0.75 * math.sin(a1))) for yy in (-1.5, 1.5)]
        quad2('q_yellow', p0[0], p0[1], p1[1], p1[0])
    fr.box('q_steel', (bx + 0.5, -1.5, bz - 0.02), (bx + 1.3, 1.5, bz + 0.05))
    for k in range(8): fr.box('q_steel', (bx + 1.3, -1.4 + 0.4 * k - 0.06, bz - 0.02), (bx + 1.5, -1.4 + 0.4 * k + 0.06, bz + 0.04))      # teeth
    for sd in (-1.5, 1.5):
        fr.quad2('q_yellow', (bx - 0.4, sd, bz + 0.75), (bx + 1.3, sd, bz + 0.02), (bx + 0.9, sd, bz + 1.3), (bx + 0.2, sd, bz + 1.5))
    fr.collide((-4.1, -1.5, 0.0), (4.9, 1.5, 3.7))


def compressor(x, y, ang):
    """A towed road compressor: a canopy on a single axle, a drawbar with a jockey wheel, hose reels,
    a breaker lying beside it."""
    fr = Frame(x, y, TOP, ang)
    fr.box('q_steel', (-1.3, -0.7, 0.45), (1.3, 0.7, 0.55))
    fr.box('q_paint_y', (-1.25, -0.72, 0.55), (1.25, 0.72, 1.35))
    for (a, b) in (((-1.25, 1.35), (-0.9, 1.6)), ((0.9, 1.6), (1.25, 1.35))):
        fr.quad2('q_paint_y', (a[0], -0.72, a[1]), (a[0], 0.72, a[1]), (b[0], 0.72, b[1]), (b[0], -0.72, b[1]))
    fr.box('q_paint_y', (-0.9, -0.72, 1.35), (0.9, 0.72, 1.6))
    for sd in (-1, 1):
        for k in range(6): fr.box('q_black', (-1.0 + 0.2 * k, sd * 0.72 - 0.01, 0.75), (-0.88 + 0.2 * k, sd * 0.72 + 0.01, 1.25))
        fr.cyl('q_tyre', (0.1, sd * 0.78, 0.36), (0.1, sd * 1.0, 0.36), 0.36, 14); fr.cyl('q_steel', (0.1, sd * 0.79, 0.36), (0.1, sd * 1.01, 0.36), 0.18, 10)
        fr.box('q_black', (-0.4, sd * 0.74, 0.74), (0.6, sd * 1.02, 0.78))                              # mudguards
    fr.box('q_black', (1.25, -0.45, 0.7), (1.27, 0.45, 1.25))
    fr.beam('q_steel', (1.3, 0.3, 0.5), (2.6, 0.0, 0.5), 0.07); fr.beam('q_steel', (1.3, -0.3, 0.5), (2.6, 0.0, 0.5), 0.07)
    fr.box('q_steel', (2.5, -0.06, 0.45), (2.85, 0.06, 0.55)); fr.cyl('q_steel', (2.2, 0.0, 0.5), (2.2, 0.0, 0.12), 0.03, 6); fr.cyl('q_tyre', (2.2, -0.04, 0.1), (2.2, 0.04, 0.1), 0.1, 8)
    fr.cyl('q_chrome', (-0.3, 0.3, 1.6), (-0.3, 0.3, 1.9), 0.04, 6)
    fr.cyl('q_rubber', (-1.3, 0.0, 0.95), (-1.45, 0.0, 0.95), 0.3, 12); fr.cyl('q_paint_r', (-1.45, 0.0, 0.95), (-1.48, 0.0, 0.95), 0.12, 8)       # a hose reel
    fr.box('q_lamp_r', (-1.26, -0.65, 0.6), (-1.25, -0.45, 0.72)); fr.box('q_lamp_r', (-1.26, 0.45, 0.6), (-1.25, 0.65, 0.72))
    fr.cyl('q_steel', (-1.9, -0.9, 0.06), (-1.9, 0.1, 0.06), 0.05, 6); fr.box('q_paint_k', (-2.05, 0.1, 0.0), (-1.75, 0.5, 0.14)); fr.beam('q_steel', (-2.0, 0.3, 0.1), (-1.8, 0.3, 0.1), 0.5, 0.03)       # the breaker
    fr.collide((-1.5, -1.05, 0.0), (2.85, 1.05, 1.6))


def fuel_tank(x, y):
    """A diesel tank on saddles in a concrete bund, a pump in a cabinet, a hose, its sign toward the yard."""
    box('q_concrete', (x - 3.2, y - 1.6, TOP), (x + 3.2, y + 1.6, TOP + 0.1))
    for s in (-1, 1):
        box('q_concrete', (x - 3.2, y + s * 1.6 - 0.1, TOP), (x + 3.2, y + s * 1.6 + 0.1, 0.75))
        box('q_concrete', (x + s * 3.2 - 0.1, y - 1.6, TOP), (x + s * 3.2 + 0.1, y + 1.6, 0.75))
    collide((x - 3.3, y - 1.7, 0.0), (x + 3.3, y + 1.7, 0.75))
    for u in (-1.5, 1.5): box('q_concrete', (x + u - 0.2, y - 0.8, TOP + 0.1), (x + u + 0.2, y + 0.8, 0.7))
    cyl('q_tank', (x - 2.3, y, 1.6), (x + 2.3, y, 1.6), 0.95, 22)
    for u in (-1.5, 1.5): cyl('q_steel', (x + u - 0.04, y, 1.6), (x + u + 0.04, y, 1.6), 0.97, 22, False)
    cyl('q_steel', (x - 0.8, y, 2.5), (x - 0.8, y, 2.75), 0.12, 8); cyl('q_steel', (x + 1.2, y, 2.5), (x + 1.2, y, 3.3), 0.03, 6)
    collide((x - 2.3, y - 0.95, 0.7), (x + 2.3, y + 0.95, 2.6))
    box('q_paint_r', (x - 2.9, y + 1.75, TOP), (x - 2.2, y + 2.15, 1.5)); box('q_screen', (x - 2.8, y + 2.15, 1.1), (x - 2.3, y + 2.16, 1.35))
    cyl('q_rubber', (x - 2.2, y + 1.95, 1.2), (x - 1.9, y + 1.95, 0.7), 0.025, 6); cyl('q_rubber', (x - 1.9, y + 1.95, 0.7), (x - 2.2, y + 1.95, 0.3), 0.025, 6)
    collide((x - 2.9, y + 1.75, 0.0), (x - 2.2, y + 2.15, 1.5))
    box('q_paint_w', (x - 1.1, y + 0.955, 1.3), (x + 1.1, y + 0.965, 1.9))
    text('q_paint_k', 'DIESEL', 0.36, (x, y + 0.97, 1.42), 'N')
    box('q_paint_y', (x + 1.6, y + 1.71, 0.8), (x + 2.6, y + 1.72, 1.4)); text('q_paint_k', 'NO SMOKING', 0.13, (x + 2.1, y + 1.725, 1.04), 'N')
    for k in range(2): cyl('q_paint_r', (x + 3.6, y + 1.2 + 0.3 * k, TOP), (x + 3.6, y + 1.2 + 0.3 * k, 0.6), 0.08, 8)
    SPOTS.append(('tech', x - 2.5, y + 2.9, TOP, 0.0, -1.0))


def skip(x, y, ang):
    """A builder's skip: sloped ends, lifting lugs, rubble in it."""
    fr = Frame(x, y, TOP, ang)
    b = [(-1.1, -0.8, 0.0), (1.1, -0.8, 0.0), (1.1, 0.8, 0.0), (-1.1, 0.8, 0.0)]
    t = [(-1.85, -0.9, 1.25), (1.85, -0.9, 1.25), (1.85, 0.9, 1.25), (-1.85, 0.9, 1.25)]
    for i in range(4):
        j = (i + 1) % 4
        fr.quad2('q_paint_y', b[i], b[j], t[j], t[i])
        fr.beam('q_paint_y', t[i], t[j], 0.08, 0.1)
    fr.quad2('q_paint_y', b[0], b[1], b[2], b[3])
    for s in (-1, 1):
        for u in (-0.9, 0.9): fr.box('q_steel', (u - 0.06, s * 0.92 - 0.04, 0.85), (u + 0.06, s * 0.92 + 0.06 * s, 1.05))
        fr.beam('q_paint_y', (-0.9, s * 0.86, 0.2), (-0.9, s * 0.9, 1.2), 0.06); fr.beam('q_paint_y', (0.9, s * 0.86, 0.2), (0.9, s * 0.9, 1.2), 0.06)
    R = random.Random(3)
    for k in range(16):
        u, v = R.uniform(-1.3, 1.3), R.uniform(-0.6, 0.6)
        fr.box(R.choice(('q_concrete', 'w_millings', 'w_millings', 'q_wood')), (u - R.uniform(0.15, 0.4), v - R.uniform(0.1, 0.3), 0.5), (u + R.uniform(0.15, 0.4), v + R.uniform(0.1, 0.3), R.uniform(0.9, 1.3)))
    fr.collide((-1.85, -0.9, 0.0), (1.85, 0.9, 1.3))


def cone(x, y, z=TOP, n=1):
    """A traffic cone, or a stack of n: only the lowest is whole, the rest show their rims."""
    box('w_cone', (x - 0.17, y - 0.17, z), (x + 0.17, y + 0.17, z + 0.03))
    for k in range(n):
        zz = z + 0.03 + 0.075 * k
        if k < n - 1:
            cyl('w_cone', (x, y, zz), (x, y, zz + 0.08), 0.125, 8, False, 0.11)
            box('w_cone', (x - 0.17, y - 0.17, zz + 0.045), (x + 0.17, y + 0.17, zz + 0.07)) if k < n - 1 else None
        else:
            cyl('w_cone', (x, y, zz), (x, y, zz + 0.22), 0.125, 8, False, 0.085)
            cyl('q_paint_w', (x, y, zz + 0.22), (x, y, zz + 0.38), 0.085, 8, False, 0.055)
            cyl('w_cone', (x, y, zz + 0.38), (x, y, zz + 0.50), 0.055, 8, True, 0.03)


def barrier(x, y, ang, z=TOP):
    """A barrier board on two feet: red and white."""
    fr = Frame(x, y, z, ang)
    for u in (-0.8, 0.8):
        fr.box('q_paint_k', (u - 0.05, -0.3, 0.0), (u + 0.05, 0.3, 0.06)); fr.box('q_steel', (u - 0.02, -0.02, 0.06), (u + 0.02, 0.02, 1.0))
    for (z0, z1) in ((0.72, 0.97), (0.30, 0.45)):
        for k in range(8):
            fr.box('q_paint_r' if k % 2 == 0 else 'q_paint_w', (-1.0 + 0.25 * k, -0.02, z0), (-0.75 + 0.25 * k, 0.02, z1))


def sign_stand(x, y, ang, kind):
    """A road sign on a folding frame with a sandbag on its foot: 'tri' (a warning triangle), 'round'
    (a red-ringed disc), 'arrow' (a blue disc with a white arrow), 'board' (a yellow board with words)."""
    fr = Frame(x, y, TOP, ang)                       # (it faces local -Y)
    for u in (-0.3, 0.3):
        fr.beam('q_galv', (u, -0.3, 0.0), (u, 0.05, 1.7), 0.03); fr.beam('q_galv', (u, 0.45, 0.0), (u, 0.05, 1.1), 0.03)
    fr.beam('q_galv', (-0.3, -0.3, 0.02), (0.3, -0.3, 0.02), 0.03); fr.beam('q_galv', (-0.3, 0.45, 0.02), (0.3, 0.45, 0.02), 0.03)
    fr.box('q_spoil', (-0.25, 0.25, 0.03), (0.25, 0.6, 0.14))
    yf = -0.06
    def D(u, w, d=0.0): return fr((u, yf - d + (w - 1.25) * 0.2, w))
    if kind == 'tri':
        tri('q_paint_r', D(-0.48, 0.85), D(0.48, 0.85), D(0.0, 1.68)); tri('q_paint_w', D(-0.34, 0.93, 0.004), D(0.34, 0.93, 0.004), D(0.0, 1.52, 0.004))
        tri('q_paint_r', D(0.0, 1.68), D(0.48, 0.85), D(-0.48, 0.85))
        fr.box('q_paint_k', (-0.03, yf - 0.03, 1.02), (0.03, yf - 0.012, 1.3)) if False else None
        for (a, b) in (((-0.12, 1.0), (0.0, 1.3)), ((0.12, 1.0), (0.0, 1.3))): beam('q_paint_k', D(a[0], a[1], 0.008), D(b[0], b[1], 0.008), 0.04, 0.004)
    elif kind in ('round', 'arrow'):
        n = 16
        for (g, r, d) in ((('q_paint_r', 0.42, 0.0), ('q_paint_w', 0.31, 0.004)) if kind == 'round' else (('q_paint_b', 0.42, 0.0),)):
            for i in range(n):
                a0, a1 = TAU * i / n, TAU * (i + 1) / n
                tri(g, D(0.0, 1.25, d), D(r * math.cos(a0), 1.25 + r * math.sin(a0), d), D(r * math.cos(a1), 1.25 + r * math.sin(a1), d))
                if d == 0.0: tri(g, D(0.0, 1.25, -0.004), D(r * math.cos(a1), 1.25 + r * math.sin(a1), -0.004), D(r * math.cos(a0), 1.25 + r * math.sin(a0), -0.004))
        if kind == 'arrow':
            beam('q_paint_w', D(0.2, 1.42, 0.008), D(-0.2, 1.08, 0.008), 0.07, 0.004)
            tri('q_paint_w', D(-0.28, 1.0, 0.008), D(-0.02, 1.08, 0.008), D(-0.2, 1.26, 0.008))
        else:
            beam('q_paint_k', D(-0.12, 1.25, 0.008), D(0.12, 1.25, 0.008), 0.004, 0.16)
    else:
        fr.box('q_paint_y', (-0.55, yf - 0.02, 0.8), (0.55, yf, 1.6)); fr.box('q_paint_k', (-0.5, yf - 0.024, 1.52), (0.5, yf - 0.02, 1.55)); fr.box('q_paint_k', (-0.5, yf - 0.024, 0.85), (0.5, yf - 0.02, 0.88))
        if abs(math.sin(ang)) < 0.01 and math.cos(ang) > 0:
            text('q_paint_k', 'ROAD', 0.2, (x, y + yf - 0.026, TOP + 1.25), 'S'); text('q_paint_k', 'AHEAD CLOSED', 0.12, (x, y + yf - 0.026, TOP + 1.0), 'S')


def stores():
    """Between the office and the shed (x -17 .. -7, y 16 .. 25): the cones, the barriers, the signs on
    their stands, pallets of bags and kerbs, drums of line paint. The strip y 12 .. 15.5 stays clear to walk."""
    # the cones: two rows of stacks, a few singles
    for i in range(5):
        for j in range(2):
            cone(-16.4 + 0.5 * i, 24.2 - 0.5 * j, TOP, RNG.choice((6, 8, 10, 7)))
    for (cx, cy) in ((-13.6, 23.9), (-13.2, 24.3), (-13.4, 23.3), (-12.9, 23.7)): cone(cx, cy)
    collide((-16.7, 23.4, 0.0), (-14.0, 24.5, 1.1))
    # the barriers: a row standing, a stack of boards lying on bearers
    for k in range(4): barrier(-16.0, 21.9 - 0.45 * k, 0.0)
    collide((-17.05, 20.3, 0.0), (-14.95, 22.2, 1.0))
    for k in range(6):
        for j in range(8):
            box('q_paint_r' if (j + k) % 2 == 0 else 'q_paint_w', (-13.6 + 0.25 * j, 21.2 + 0.0, TOP + 0.1 + 0.05 * k), (-13.35 + 0.25 * j, 21.45, TOP + 0.145 + 0.05 * k))
            box('q_paint_w' if (j + k) % 2 == 0 else 'q_paint_r', (-13.6 + 0.25 * j, 21.5, TOP + 0.1 + 0.05 * k), (-13.35 + 0.25 * j, 21.75, TOP + 0.145 + 0.05 * k))
    for u in (-13.3, -11.9): box('q_wood', (u, 21.15, TOP), (u + 0.1, 21.8, TOP + 0.1))
    collide((-13.6, 21.15, 0.0), (-11.6, 21.8, 0.45))
    # the signs on their stands, in a row facing the yard (south)
    for k, kind in enumerate(('tri', 'round', 'arrow', 'board', 'tri', 'arrow')):
        sign_stand(-16.2 + 1.25 * k, 18.6 + 0.12 * (k % 2), 0.0, kind)
    collide((-16.8, 18.2, 0.0), (-9.4, 19.3, 1.7))
    # pallets: bags of cold-lay asphalt, kerbs, drums of line paint; a stack of empties
    fr = pallet(-9.3, 23.6, 0.0)
    for lv in range(4):
        for i in range(2):
            for j in range(3):
                fr.box('q_paint_k' if lv % 2 else 'q_cabin_d', (-0.58 + 0.59 * i, -0.48 + 0.33 * j, 0.14 + 0.16 * lv), (-0.03 + 0.59 * i, -0.17 + 0.33 * j, 0.29 + 0.16 * lv))
    collide((-9.95, 23.05, 0.0), (-8.65, 24.15, 0.85))
    fr = pallet(-9.3, 21.9, 0.03)
    for lv in range(3):
        for j in range(4): fr.box('q_concrete', (-0.5, -0.46 + 0.24 * j, 0.14 + 0.16 * lv), (0.5, -0.25 + 0.24 * j, 0.29 + 0.16 * lv))
    collide((-9.95, 21.35, 0.0), (-8.65, 22.45, 0.7))
    fr = pallet(-11.2, 23.7, -0.04)
    for (u, v, g) in ((-0.3, -0.25, 'q_paint_w'), (0.3, -0.25, 'q_paint_y'), (-0.3, 0.25, 'q_paint_w'), (0.3, 0.25, 'q_paint_w')):
        p = fr((u, v, 0.14)); cyl(g, p, (p[0], p[1], p[2] + 0.45), 0.2, 12)
    collide((-11.85, 23.15, 0.0), (-10.55, 24.25, 0.7))
    for k in range(5): pallet(-11.3, 22.3, 0.02 * k, TOP + 0.145 * k)
    collide((-11.95, 21.9, 0.0), (-10.65, 22.85, 0.75))
    # a wheelbarrow-sized road plate stack and a hand roller's place is the other script's; a salt bin
    box('q_paint_y', (-8.9, 16.3, TOP), (-7.7, 17.2, 0.85)); hexa('q_paint_y', [(-8.95, 16.25, 0.85), (-7.65, 16.25, 0.85), (-7.65, 17.25, 0.85), (-8.95, 17.25, 0.85), (-8.95, 16.25, 0.9), (-7.65, 16.25, 0.9), (-7.65, 17.25, 1.1), (-8.95, 17.25, 1.1)])
    text('q_paint_k', 'GRIT', 0.2, (-8.3, 16.295, 0.4), 'S')
    collide((-8.95, 16.25, 0.0), (-7.65, 17.25, 1.1))
    SPOTS.append(('tech', -13.0, 22.5, TOP, -1.0, 0.6))


# ================================================================== BUILD
yard()
fence_and_gate()
for (mx_, my_) in ((-34.7, -24.9), (34.6, -24.9), (34.6, 24.9), (-34.7, 24.9)):
    mast(mx_, my_, mx_ * 0.35, my_ * 0.25)
office()
shed()
stores()
material_bays()
plant()
wheel_loader(21.5, -17.2, math.radians(8.0))
compressor(22.6, -23.4, math.radians(180.0))
skip(16.2, -23.6, 0.0)
fuel_tank(30.2, -22.6)
SPOTS.append(('tech', 21.0, -14.9, TOP, 0.2, -1.0))
NODES.append(('gate', -31.0, 0.0, TOP)); LINKS.append(('gate', 'yard')); LINKS.append(('gate', 'off_out'))
NODES.append(('south', 16.0, -12.5, TOP)); LINKS.append(('south', 'yard')); LINKS.append(('south', 'bins'))


# ================================================================== WRITE
def mx(x): return -x if MIRROR else x
tris = sum(len(v) // 3 for v in G.values())
with open(os.path.join(OUT, 'depot.mesh'), 'w') as f:
    for g, v in G.items():
        if not v: continue
        f.write('mesh %s %d\n' % (g, len(v) // 3))
        for t in range(0, len(v), 3):
            order = (t, t + 2, t + 1) if MIRROR else (t, t + 1, t + 2)             # (a mirror turns the winding round)
            for i in order:
                p, n, uv = v[i]
                f.write('%.4f %.4f %.4f %.3f %.3f %.3f %.4f %.4f\n' % (mx(p.x), p.z, -p.y, mx(n.x), n.z, -n.y, uv[0], uv[1]))
def yaw(fx, fy): return math.atan2(mx(fx), fy)        # the game's yaw of a way of facing (0 = north, toward -z)
write_doors(os.path.join(OUT, 'depot.doors'), "the road works depot's doors (tools/works/make_depot.py)")
# (the crossroads' marks of the depot's arm are written into depot.col by tools/mall/make_mall.py - kept here: 2026-12-11)
_marks = [l for l in open(os.path.join(OUT, 'depot.col')).read().splitlines() if l.startswith(('mark ', '# the crossroads'))] if os.path.exists(os.path.join(OUT, 'depot.col')) else []
with open(os.path.join(OUT, 'depot.col'), 'w') as f:
    f.write('# depot.mesh: colliders, lights, roofs; the parking bays, the gate, the office door - game space (x east, y up, z south), from the plot\'s centre on the ground; gate side: %s\n' % GATE_SIDE)
    for lo, hi in COL:
        xa, xb = sorted((mx(lo[0]), mx(hi[0])))
        f.write('box %.3f %.3f %.3f %.3f %.3f %.3f\n' % (xa, lo[2], -hi[1], xb, hi[2], -lo[1]))
    for p in LIGHTS: f.write('light %.3f %.3f %.3f\n' % (mx(p[0]), p[2], -p[1]))
    for p in LIGHTS_IN: f.write('lightin %.3f %.3f %.3f %.2f\n' % (mx(p[0]), p[2], -p[1], p[3] if len(p) > 3 else 1.0))
    for (x0, y0, x1, y1, top) in SHELTERS:
        xa, xb = sorted((mx(x0), mx(x1)))
        f.write('shelter %.3f %.3f %.3f %.3f %.3f 10\n' % (xa, -y1, xb, -y0, top))        # (10: metres of paving round it kept clear of snow)
    # the yard's slab is what stands on it (a drive pad, solid), and no grass comes through it: the package loader's lines
    f.write('pad %.3f %.3f %.3f %.3f %.3f %.3f\n' % (-PX, -PY, PX, PY, TOP, TOP))
    f.write('nograss %.3f %.3f %.3f %.3f\n' % (-PX - 0.4, -PY - 0.4, PX + 0.4, PY + 0.4))
    for (x, y) in sorted(BAYS, key=lambda b: mx(b[0])): f.write('bay %.3f %.3f %.3f %.4f\n' % (mx(x), TOP, -y, 0.0))
    f.write('gate %.3f %.3f %.3f\n' % (mx(-FX), TOP, 0.0))
    f.write('officedoor %.3f %.3f %.3f %.4f\n' % (mx(OFFICE_DOOR[0]), OFFICE_DOOR[2], -OFFICE_DOOR[1], yaw(0.0, -1.0)))
    for l in _marks: f.write(l + '\n')
with open(os.path.join(OUT, 'depot.nav'), 'w') as f:
    f.write('# the road works depot: where its people sit, stand and walk - game space (x east, y up, z south), from the plot\'s centre on the ground\n')
    f.write('dress worker\n')
    for s in SEATS:
        k, x, y, z, fx, fy = s[:6]
        f.write('seat %s %.3f %.3f %.3f %.4f\n' % (k, mx(x), z, -y, yaw(fx, fy)))
    for (nm, x, y, z) in NODES: f.write('node %s %.3f %.3f %.3f\n' % (nm, mx(x), z, -y))
    for (a, b) in LINKS: f.write('link %s %s\n' % (a, b))
    for (k, x, y, z, fx, fy) in SPOTS: f.write('spot %s %.3f %.3f %.3f %.4f\n' % (k, mx(x), z, -y, yaw(fx, fy)))

print('DEPOT', tris, 'triangles;', {g: len(v) // 3 for g, v in sorted(G.items(), key=lambda kv: -len(kv[1]))}, 'colliders', len(COL), 'lights', len(LIGHTS), len(LIGHTS_IN),
      'seats', len(SEATS), 'spots', len(SPOTS), 'nodes', len(NODES), 'doors', len(DOORS))


# ================================================================== PREVIEW PICTURES (the unmirrored layout)
PREVIEW = {  # the engine's tints, near enough (quarry.cpp kQMats; the w_ names: this script's proposal)
    'q_steel': (0.40, 0.41, 0.43), 'q_steel_y': (0.78, 0.58, 0.06), 'q_paint_g': (0.12, 0.26, 0.16), 'q_paint_y': (0.84, 0.62, 0.05), 'q_paint_b': (0.05, 0.11, 0.28),
    'q_paint_w': (0.82, 0.82, 0.80), 'q_paint_r': (0.60, 0.05, 0.04), 'q_paint_k': (0.03, 0.03, 0.03), 'q_grate': (0.34, 0.35, 0.36), 'q_rubber': (0.022, 0.022, 0.024),
    'q_sand': (0.80, 0.62, 0.40), 'q_gravel': (0.62, 0.57, 0.50), 'q_spoil': (0.44, 0.36, 0.27), 'q_concrete': (0.62, 0.62, 0.60), 'q_cabin': (0.86, 0.86, 0.82),
    'q_cabin_d': (0.22, 0.24, 0.25), 'q_clad': (0.70, 0.72, 0.70), 'q_glass': (0.25, 0.40, 0.48), 'q_screen': (0.5, 0.7, 0.9), 'q_desk': (0.62, 0.55, 0.45), 'q_seat': (0.05, 0.05, 0.055),
    'q_wood': (0.62, 0.50, 0.34), 'q_tank': (0.10, 0.26, 0.13), 'q_drum': (0.06, 0.18, 0.40), 'q_plate': (0.38, 0.39, 0.40), 'q_galv': (0.60, 0.61, 0.62), 'q_yellow': (0.86, 0.60, 0.04),
    'q_black': (0.02, 0.02, 0.022), 'q_chrome': (0.70, 0.71, 0.73), 'q_tyre': (0.02, 0.02, 0.021), 'q_lamp_w': (1.0, 0.97, 0.90), 'q_lamp_r': (1.0, 0.10, 0.06), 'q_lamp_g': (0.2, 1.0, 0.35),
    'q_lamp_a': (1.0, 0.55, 0.05),
    'w_asphalt': (0.16, 0.16, 0.17), 'w_line': (0.85, 0.85, 0.80), 'w_fence': (0.55, 0.57, 0.58), 'w_render': (0.80, 0.76, 0.66), 'w_wall_in': (0.86, 0.86, 0.83), 'w_floor': (0.30, 0.36, 0.40),
    'w_ceiling': (0.90, 0.90, 0.88), 'w_roof': (0.20, 0.22, 0.24), 'w_millings': (0.07, 0.07, 0.075), 'w_cone': (0.95, 0.30, 0.03), 'w_map': (0.78, 0.82, 0.68),
}
if PREVIEWS:
    try:
        sc = bpy.context.scene
        for g, v in G.items():
            me = bpy.data.meshes.new(g)
            me.from_pydata([tuple(p) for p, n, uv in v], [], [(i, i + 1, i + 2) for i in range(0, len(v), 3)])
            me.update()
            ob = bpy.data.objects.new(g, me)
            sc.collection.objects.link(ob)
            m = bpy.data.materials.new(g)
            c = PREVIEW.get(g, (1.0, 0.0, 1.0))
            m.diffuse_color = (c[0], c[1], c[2], 0.35 if g == 'q_glass' else 1.0)
            me.materials.append(m)
        sc.render.engine = 'BLENDER_WORKBENCH'
        sh = sc.display.shading
        sh.light = 'STUDIO'; sh.color_type = 'MATERIAL'; sh.show_shadows = True; sh.shadow_intensity = 0.4; sh.show_cavity = True; sh.show_backface_culling = True
        sc.display.light_direction = (0.4, 0.5, 0.75)
        sc.render.resolution_x, sc.render.resolution_y = 1280, 720
        sc.render.image_settings.file_format = 'PNG'
        sc.world = bpy.data.worlds.new('w'); sc.world.color = (0.55, 0.65, 0.78)
        sc.render.film_transparent = False
        cam = bpy.data.cameras.new('c'); co = bpy.data.objects.new('c', cam); sc.collection.objects.link(co); sc.camera = co
        cam.clip_start = 0.05; cam.clip_end = 500.0
        only = os.environ.get('DEPOT_SHOT')
        shots = [('top', (0.0, -8.0, 88.0), (0.0, 0.0, 0.0), 32.0), ('gate', (-52.0, -10.0, 8.0), (-10.0, 6.0, 1.5), 24.0), ('office', (-31.3, 15.4, 1.85), (-24.5, 15.6, 1.1), 12.0), ('office2', (-24.0, 19.5, 1.85), (-30.5, 13.5, 1.0), 12.0),
                 ('plant', (6.0, -6.0, 7.0), (28.0, 8.0, 5.0), 24.0), ('shed', (-4.0, -4.0, 4.0), (6.0, 20.0, 2.0), 22.0), ('yard', (30.0, -30.0, 16.0), (-8.0, 2.0, 0.0), 24.0),
                 ('mess', (-25.2, 15.0, 1.8), (-21.5, 13.4, 1.0), 13.0), ('boss', (-23.2, 15.9, 1.8), (-19.5, 19.0, 1.0), 13.0), ('stores', (-12.0, 9.0, 3.0), (-12.5, 22.0, 0.6), 26.0),
                 ('bays', (-10.0, -4.0, 5.0), (-24.0, -21.0, 1.0), 24.0), ('south', (8.0, -8.0, 4.0), (24.0, -21.0, 1.0), 24.0)]
        for (nm, at, to, lens) in shots:
            if only and nm not in only.split(','): continue
            co.location = at
            d = Vector(to) - Vector(at)
            co.rotation_euler = d.to_track_quat('-Z', 'Y').to_euler()
            cam.lens = lens
            sc.render.filepath = os.path.join(OUT, 'preview_depot_%s.png' % nm)
            bpy.ops.render.render(write_still=True)
    except Exception as e:
        import traceback; traceback.print_exc()
        print('PREVIEW failed:', e)
