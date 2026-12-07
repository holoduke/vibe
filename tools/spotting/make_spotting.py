# Builds the PLANE SPOTTERS' VIEWPOINT at the end of the hill track - a place package (engine/place_package.h):
#   blender -b --python tools/spotting/make_spotting.py
# The owner (2026-12-07): "the other dirt road near the airfield has a dead end. that's good. at the dead end make a
# plane-spotting location: a little take-away caravan where you can buy something, a parking spot, some people
# spotting etc. make it high quality."
#
# Where: the hill track (engine/highway.cpp build_hill_track) ends on the saddle above the airfield, (1069, 98, -163);
# the runway lies 32 m below, 150 m to the north. The plot is a level gravel terrace at 98 m north of the track's end,
# 38 x 34 m, with its north edge on the brow of the slope down to the runway.
#
# Output (assets/places/spotting/, a working copy of a package - no checksums):
#   place.pkg        the manifest: its files, how each material is dressed
#   spotting.places  its blocks of the level file: outline, claims, ground, `at` (where the model stands)
#   spotting.mesh    the model, groups `<zone>.<material>` (zone d<m>_...: fine detail drawn within that distance)
#   spotting.col     colliders, lamps, the caravan's roof, the gravel as a walk (no grass on it)
#   spotting.nav     where its people stand, sit and walk (the NPC engine: add_site; vk_engine/places/spotting.cpp)
#   spotting.blend   the same as Blender objects, to look at
#
# Blender space: X east, Y north, Z up, from the place's `at`. Game space: (x, y, z) = (X, Z, -Y) + at.
# KEEP IN STEP: engine/spotting.h (the caravan's counter, the parked cars' bays, the menu and its prices).
import bpy, math, os, random
from mathutils import Vector

bpy.ops.wm.read_factory_settings(use_empty=True)
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, 'assets', 'places', 'spotting')
os.makedirs(OUT, exist_ok=True)
TAU = 2.0 * math.pi
RNG = random.Random(11)

AT = (1069.0, 98.0, -181.0)          # game x, y, z of the origin (the terrace's level)
PX0, PX1, PY0, PY1 = -16.5, 19.0, -15.5, 17.0      # the plot (Blender X, Y)
TOP = 0.05                            # the gravel's top over the terrace level

G = {}          # group -> [(p, n, uv)] three per triangle
COL = []        # (lo, hi) boxes
LIGHTS = []     # lamps that light the ground at night
SHELTERS = []   # (x0, y0, x1, y1, top)
DECKS = []      # (x0, y0, x1, y1, width): walks - no grass
PADS = []       # (x0, y0, x1, y1, top): paving a car drives and stands on (the ground is sunk under the gravel: without it a car stood in it)
SEATS = []; NODES = []; LINKS = []; SPOTS = []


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


def obox(g, x, y, ang, lo, hi, z_ang=0.0):
    """A box turned by `ang` about the vertical through (x, y); lo / hi in its own frame (and tipped by z_ang about its own X)."""
    c, s = math.cos(ang), math.sin(ang)
    ct, st = math.cos(z_ang), math.sin(z_ang)
    def W(px, py, pz):
        py2, pz2 = py * ct - pz * st, py * st + pz * ct
        return (x + px * c - py2 * s, y + px * s + py2 * c, pz2)
    x0, y0, z0 = [min(a, b) for a, b in zip(lo, hi)]; x1, y1, z1 = [max(a, b) for a, b in zip(lo, hi)]
    p = [W(x0, y0, z0), W(x1, y0, z0), W(x1, y1, z0), W(x0, y1, z0), W(x0, y0, z1), W(x1, y0, z1), W(x1, y1, z1), W(x0, y1, z1)]
    quad(g, p[4], p[5], p[6], p[7]); quad(g, p[3], p[2], p[1], p[0]); quad(g, p[0], p[1], p[5], p[4])
    quad(g, p[2], p[3], p[7], p[6]); quad(g, p[1], p[2], p[6], p[5]); quad(g, p[3], p[0], p[4], p[7])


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


def sphere(g, c, r, seg=10, rings=6, squash=1.0):
    c = Vector(c)
    P = lambda i, j: c + Vector((math.cos(TAU * i / seg) * math.sin(math.pi * j / rings) * r, math.sin(TAU * i / seg) * math.sin(math.pi * j / rings) * r, math.cos(math.pi * j / rings) * r * squash))
    for j in range(rings):
        for i in range(seg):
            a, b, d, e = P(i, j), P(i + 1, j), P(i + 1, j + 1), P(i, j + 1)
            na, nb, nd, ne = [(q - c).normalized() for q in (a, b, d, e)]
            if j > 0: tri(g, a, d, b, (na, nd, nb))
            if j < rings - 1: tri(g, a, e, d, (na, ne, nd))


def text(g, body, size, pos, face, depth=0.01, align='CENTER'):
    """Raised letters (Blender's own font). face: 'E', 'W', 'N', 'S' - upright, read from that side; 'U' lying up."""
    try:
        cu = bpy.data.curves.new('t', 'FONT')
        cu.body = body; cu.size = size; cu.extrude = depth; cu.align_x = align
        cu.resolution_u = 3                                   # (few points a curve: small letters need no more)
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
            if face == 'N': return (ox - a, oy + d, oz + u)
            return (ox + a, oy + u, oz + d)
        for t in me.loop_triangles:
            tri(g, *[W(me.vertices[i].co) for i in t.vertices])
        bpy.data.objects.remove(ob)
    except Exception as e:
        print('TEXT "%s": skipped (%s)' % (body, e))


def rounded_section(w, h, r, n=5):
    """The outline of a box section w x h (centred on X, from Z 0 up) with its top corners rounded by r: (x, z) points."""
    pts = [(-w * 0.5, 0.0), (w * 0.5, 0.0), (w * 0.5, 0.62)]
    for i in range(n + 1):
        a = (math.pi * 0.5) * i / n
        pts.append((w * 0.5 - r + r * math.cos(a), h - r + r * math.sin(a)))
    for i in range(n + 1):
        a = math.pi * 0.5 + (math.pi * 0.5) * i / n
        pts.append((-w * 0.5 + r + r * math.cos(a), h - r + r * math.sin(a)))
    pts.append((-w * 0.5, 0.62))
    return pts      # (a closed loop: the last point joins the first)


# ------------------------------------------------------------------ the gravel terrace
def gravel():
    # the gravel itself (its top TOP over the terrace; a skirt down into the 40 cm the ground is sunk under it), in
    # 6 m squares so that the levels of detail can drop it piece by piece
    for i in range(int((PX1 - PX0) / 6.333) + 1):
        x0 = PX0 + i * (PX1 - PX0) / 6.0; x1 = PX0 + (i + 1) * (PX1 - PX0) / 6.0
        if x0 >= PX1 - 1e-3: break
        for j in range(6):
            y0 = PY0 + j * (PY1 - PY0) / 6.0; y1 = PY0 + (j + 1) * (PY1 - PY0) / 6.0
            quad('main.gravel', (x0, y0, TOP), (x1, y0, TOP), (x1, y1, TOP), (x0, y1, TOP))
    for (a, b) in (((PX0, PY0), (PX1, PY0)), ((PX1, PY0), (PX1, PY1)), ((PX1, PY1), (PX0, PY1)), ((PX0, PY1), (PX0, PY0))):
        quad('main.gravel', (a[0], a[1], -0.42), (b[0], b[1], -0.42), (b[0], b[1], TOP), (a[0], a[1], TOP))
    DECKS.append((0.0, PY0, 0.0, PY1, PX1 - PX0))
    PADS.append((PX0, PY0, PX1, PY1, TOP))
    # a darker band of packed gravel where the cars come in and turn (the track's ruts carried on)
    for (x0, y0, x1, y1) in ((-2.2, PY0, 2.2, -6.0), (2.2, -14.5, 16.0, -1.0)):
        quad('main.gravel_d', (x0, y0, TOP + 0.004), (x1, y0, TOP + 0.004), (x1, y1, TOP + 0.004), (x0, y1, TOP + 0.004))
    # a kerb of railway sleepers round three sides (the brow side has the fence)
    for (x0, y0, x1, y1) in ((PX0 + 0.1, PY0 + 0.1, PX0 + 0.35, PY1 - 0.6), (PX1 - 0.35, PY0 + 0.1, PX1 - 0.1, PY1 - 0.6)):
        n = int((y1 - y0) / 2.6)
        for k in range(n):
            a = y0 + k * (y1 - y0) / n; b = a + (y1 - y0) / n - 0.05
            box('main.timber_d', (x0, a, TOP - 0.02), (x1, b, TOP + 0.13))
    for (x0, x1) in ((PX0 + 0.35, -2.6), (2.6, PX1 - 0.35)):
        n = int((x1 - x0) / 2.6)
        for k in range(n):
            a = x0 + k * (x1 - x0) / n; b = a + (x1 - x0) / n - 0.05
            box('main.timber_d', (a, PY0 + 0.1, TOP - 0.02), (b, PY0 + 0.35, TOP + 0.13))


# ------------------------------------------------------------------ the terrace's edge (2026-12-07, the owner: "from above it is a
# flat gravel square sitting hard in the slope") - built into the hillside: a ragged spill of gravel thinning out into the
# ground all round (its outer edge a few cm under the ground as drawn: the ground's own relief breaks through it), worn
# earth at the corners and where the track comes in, and boulders set into the bank in groups - the stones that came out
# when the terrace was dug. With the gentler embankment of the place's ground (blend 24, the brow 12: spotting.places).
ERNG = random.Random(23)
def edges():
    # the outline, walked anticlockwise from the south-west corner every ~0.7 m, with the outward normal (corners: round)
    per = []
    def side(a, b, n):
        L = math.hypot(b[0] - a[0], b[1] - a[1]); k = max(2, int(L / 0.7))
        for i in range(k): t = i / k; per.append(((a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t), n))
    side((PX0, PY0), (PX1, PY0), (0.0, -1.0)); side((PX1, PY0), (PX1, PY1), (1.0, 0.0))
    side((PX1, PY1), (PX0, PY1), (0.0, 1.0)); side((PX0, PY1), (PX0, PY0), (-1.0, 0.0))
    n = len(per)
    # how far the spill reaches: a smoothed random walk, 1.2 .. 3.5 m; wider at the corners, narrow along the brow
    raw = [ERNG.random() for _ in range(n)]
    w = []
    for i in range(n):
        s = sum(raw[(i + k) % n] for k in range(-3, 4)) / 7.0
        (px, py), nn = per[i]
        corner = max(0.0, 1.0 - min(abs(px - PX0), abs(px - PX1)) / 4.0) * max(0.0, 1.0 - min(abs(py - PY0), abs(py - PY1)) / 4.0)
        brow = 0.45 if nn[1] > 0.5 else 1.0
        w.append(brow * (1.2 + 2.3 * min(max((s - 0.3) / 0.4, 0.0), 1.0)) + 1.5 * corner)
    def outer(i, f):
        (px, py), (nx, ny) = per[i]
        cx = 1.0 if px >= PX1 - 1e-3 else (-1.0 if px <= PX0 + 1e-3 else 0.0)
        cy = 1.0 if py >= PY1 - 1e-3 else (-1.0 if py <= PY0 + 1e-3 else 0.0)
        if cx and cy: nx, ny = cx * 0.7071, cy * 0.7071          # (a corner: out along the diagonal)
        return (px + nx * w[i] * f, py + ny * w[i] * f)
    for i in range(n):
        j = (i + 1) % n
        a, b = per[i][0], per[j][0]
        m0, m1 = outer(i, 0.35), outer(j, 0.35)
        e0, e1 = outer(i, 0.88), outer(j, 0.88)
        o0, o1 = outer(i, 1.0), outer(j, 1.0)
        # (gravel, then trodden earth - the verge a lot in the snow has. They lie OVER the ground's close relief, which
        #  only ever lifts the ground - up to some 20 cm: raymarch_ground_relief -, its bumps breaking through here and
        #  there; the last metre or so falls to 5 cm under the ground, a ragged edge)
        quad('main.gravel', (a[0], a[1], TOP + 0.06), (m0[0], m0[1], 0.15), (m1[0], m1[1], 0.15), (b[0], b[1], TOP + 0.06))
        quad('main.earth', (m0[0], m0[1], 0.15), (e0[0], e0[1], 0.12), (e1[0], e1[1], 0.12), (m1[0], m1[1], 0.15))
        quad('main.earth', (e0[0], e0[1], 0.12), (o0[0], o0[1], -0.05), (o1[0], o1[1], -0.05), (e1[0], e1[1], 0.12))
    # worn earth: where the track comes in (south, its middle) and at the two southern corners, cars and feet cut the corner
    for (cx, cy, r) in ((0.0, PY0 - 1.6, 3.2), (PX0 - 0.6, PY0 - 0.6, 2.0), (PX1 + 0.6, PY0 - 0.6, 2.2)):
        seg = 14
        pts = []
        for k in range(seg):
            a = TAU * k / seg; rr = r * (0.75 + 0.45 * ERNG.random())
            pts.append((cx + math.cos(a) * rr, cy + math.sin(a) * rr * 0.7))
        for k in range(seg):
            p, q = pts[k], pts[(k + 1) % seg]
            tri('main.earth', (cx, cy, 0.035), (p[0], p[1], -0.06), (q[0], q[1], -0.06))
    # boulders set into the bank, in groups of two to four, on the three landward sides (the brow has the fence)
    groups = ((PX0 - 2.0, PY0 + 4.0), (PX0 - 2.3, PY0 + 13.0), (PX0 - 1.8, PY1 - 5.0), (PX1 + 2.0, PY0 + 3.5), (PX1 + 2.2, PY0 + 18.0),
              (PX1 + 1.9, PY1 - 3.0), (PX0 + 7.0, PY0 - 2.2), (PX1 - 6.5, PY0 - 2.4), (PX0 - 1.5, PY1 + 1.2), (PX1 + 1.4, PY1 + 1.0))
    for (gx, gy) in groups:
        for k in range(ERNG.randint(2, 4)):
            r = ERNG.uniform(0.4, 1.1) * (1.0 if k == 0 else 0.7)
            bx, by = gx + ERNG.uniform(-1.1, 1.1), gy + ERNG.uniform(-1.1, 1.1)
            boulder(bx, by, r)


def boulder(x, y, r):
    """A rough stone: a squashed ball whose every vertex is pushed in or out, sunk a third into the ground."""
    seg, rings = 9, 6
    sq = ERNG.uniform(0.5, 0.75)
    jit = {}
    def V(i, j):
        i %= seg
        if (i, j) not in jit: jit[(i, j)] = 1.0 + ERNG.uniform(-0.22, 0.18) if 0 < j < rings else 1.0
        th, ph = TAU * i / seg, math.pi * j / rings
        k = jit[(i, j)] * r
        return Vector((x + math.cos(th) * math.sin(ph) * k * 1.15, y + math.sin(th) * math.sin(ph) * k, math.cos(ph) * k * sq - 0.36 * r * sq * 2.0 + r * sq * 0.5))
    for j in range(rings):
        for i in range(seg):
            a, b, d, e = V(i, j), V(i + 1, j), V(i + 1, j + 1), V(i, j + 1)
            if j > 0: tri('main.rock', a, d, b)
            if j < rings - 1: tri('main.rock', a, e, d)


# ------------------------------------------------------------------ the parking: four bays nose east, sleepers as wheel stops
BAYS = [(13.5, y) for y in (-12.6, -9.6, -6.6, -3.6)]       # (the car's middle; engine/spotting.h kBays)
def parking():
    for (x, y) in BAYS:
        box('main.timber_d', (x + 2.05, y - 0.85, TOP), (x + 2.30, y + 0.85, TOP + 0.13))      # (the stop before the front wheels)
        for k in range(3):                                   # (pegs into the gravel)
            cyl('d40_peg.steel', (x + 2.18, y - 0.6 + k * 0.6, TOP + 0.13), (x + 2.18, y - 0.6 + k * 0.6, TOP + 0.145), 0.02, 6)
    for y in (-14.1, -11.1, -8.1, -5.1, -2.1):               # (the bays' edges: low timber posts at their back)
        cyl('main.timber', (16.8, y, TOP), (16.8, y, TOP + 0.55), 0.07, 8)
        cyl('d60_cap.timber_d', (16.8, y, TOP + 0.55), (16.8, y, TOP + 0.57), 0.075, 8)
        collide((16.73, y - 0.07, TOP), (16.87, y + 0.07, TOP + 0.55))
    # the sign: P and an arrow, on a post at the bays' north end
    cyl('main.steel', (17.3, -0.8, TOP), (17.3, -0.8, TOP + 2.3), 0.04, 8)
    box('main.sign_b', (17.25, -1.15, TOP + 1.75), (17.28, -0.45, TOP + 2.35))
    text('d60_sign.white', 'P', 0.45, (17.24, -0.8, TOP + 1.88), 'W', depth=0.005)
    collide((17.25, -0.85, TOP), (17.35, -0.75, TOP + 2.3))


# ------------------------------------------------------------------ the caravan: a food trailer, its hatch to the east
CX, CY = -12.4, 1.0                  # its middle (engine/spotting.h kCaravan)
CL, CW, CH, CZ = 5.2, 2.3, 2.15, 0.50        # length (along Y), width, the body's height, its floor's height
HATCH_Y0, HATCH_Y1, HATCH_Z0, HATCH_Z1 = CY - 1.45, CY + 1.25, CZ + 0.85, CZ + 1.85      # (the counter 1.35 m over the gravel, 0.85 m over the floor inside)
def caravan():
    # the body: a box with rounded roof edges and rounded ends (plan), in cream over a mint band, chrome trim
    sec = rounded_section(CW, CH, 0.42, 6)
    ends = 0.55                                               # (the ends' rounding in plan)
    def ring_at(y, shrink):
        return [(CX + x * shrink, y, CZ + z) for (x, z) in sec]
    ys = [CY - CL * 0.5, CY - CL * 0.5 + ends * 0.35, CY - CL * 0.5 + ends, CY + CL * 0.5 - ends, CY + CL * 0.5 - ends * 0.35, CY + CL * 0.5]
    sh = [0.80, 0.95, 1.0, 1.0, 0.95, 0.80]
    rings = [ring_at(y, s) for y, s in zip(ys, sh)]
    for a in range(len(rings) - 1):
        r0, r1 = rings[a], rings[a + 1]
        for i in range(1, len(sec)):
            j = (i + 1) % len(sec)
            p0, p1, q0, q1 = r0[i], r0[j], r1[i], r1[j]
            zmid = 0.5 * (p0[2] + p1[2]) - CZ
            # (the hatch is cut out of the east side - drawn below as its frame)
            xmid = 0.5 * (p0[0] + p1[0]) - CX
            if xmid > CW * 0.45 and a == 2 and HATCH_Z0 - CZ < zmid < HATCH_Z1 - CZ: continue
            g = 'main.mint' if zmid < 0.62 else 'main.cream'
            quad(g, p0, q0, q1, p1)
        # the floor's underside
        quad('main.dark', r0[1], r1[1], r1[0], r0[0])
    # the east side between the hatch's ends (left and right of the opening) and over / under it
    xe = CX + CW * 0.5
    for (y0, y1) in ((ys[2], HATCH_Y0), (HATCH_Y1, ys[3])):
        for (z0, z1, g) in ((CZ, CZ + 0.62, 'main.mint'), (CZ + 0.62, CZ + CH - 0.42, 'main.cream')):
            quad(g, (xe, y0, z0), (xe, y1, z0), (xe, y1, z1), (xe, y0, z1))
    for (z0, z1, g) in ((CZ, CZ + 0.62, 'main.mint'), (CZ + 0.62, HATCH_Z0, 'main.cream'), (HATCH_Z1, CZ + CH - 0.42, 'main.cream')):
        quad(g, (xe, HATCH_Y0, z0), (xe, HATCH_Y1, z0), (xe, HATCH_Y1, z1), (xe, HATCH_Y0, z1))
    # end caps
    for k, sgn in ((0, -1), (len(rings) - 1, 1)):
        r = rings[k]; c = Vector((CX, ys[k], CZ + CH * 0.45))
        for i in range(len(sec)):
            j = (i + 1) % len(sec)
            gz = 'main.cream' if 0.5 * (r[i][2] + r[j][2]) - CZ > 0.62 else 'main.mint'
            if sgn < 0: tri(gz, c, r[j], r[i])
            else: tri(gz, c, r[i], r[j])
    # chrome trim along the band and round the roof
    for (x, s) in ((xe + 0.005, 1), (CX - CW * 0.5 - 0.005, -1)):
        box('main.chrome', (x - 0.01, ys[1], CZ + 0.60), (x + 0.01, ys[4], CZ + 0.66))
    box('main.chrome', (CX - CW * 0.5 + 0.30, ys[1], CZ + CH - 0.02), (CX + CW * 0.5 - 0.30, ys[1] + 0.05, CZ + CH + 0.02))
    # the hatch: a frame, the flap raised as an awning (hinged at the top), its struts, a counter outside
    for (y0, y1, z0, z1) in ((HATCH_Y0 - 0.06, HATCH_Y0, HATCH_Z0 - 0.06, HATCH_Z1 + 0.06), (HATCH_Y1, HATCH_Y1 + 0.06, HATCH_Z0 - 0.06, HATCH_Z1 + 0.06),
                             (HATCH_Y0, HATCH_Y1, HATCH_Z1, HATCH_Z1 + 0.06), (HATCH_Y0, HATCH_Y1, HATCH_Z0 - 0.06, HATCH_Z0)):
        box('main.chrome', (xe - 0.02, y0, z0), (xe + 0.03, y1, z1))
    flap = 0.95; ang = math.radians(68.0)
    fx, fz = flap * math.sin(ang), flap * math.cos(ang)
    p = [(xe + 0.03, HATCH_Y0, HATCH_Z1 + 0.04), (xe + 0.03, HATCH_Y1, HATCH_Z1 + 0.04), (xe + 0.03 + fx, HATCH_Y1, HATCH_Z1 + 0.04 + fz), (xe + 0.03 + fx, HATCH_Y0, HATCH_Z1 + 0.04 + fz)]
    quad('main.cream', p[0], p[1], p[2], p[3]); quad('main.cream', p[3], p[2], p[1], p[0])
    for y in (HATCH_Y0 + 0.1, HATCH_Y1 - 0.1):
        cyl('d60_strut.chrome', (xe + 0.03, y, HATCH_Z0 + 0.35), (xe + 0.03 + fx * 0.85, y, HATCH_Z1 + 0.04 + fz * 0.85), 0.012, 6)
    # the striped canvas awning beyond the flap (scalloped edge)
    ay0, ay1 = HATCH_Y0 - 0.4, HATCH_Y1 + 0.4
    az0 = HATCH_Z1 + 0.30; ad = 1.55
    n = 10
    for k in range(n):
        y0 = ay0 + (ay1 - ay0) * k / n; y1 = ay0 + (ay1 - ay0) * (k + 1) / n
        g = 'main.canvas_r' if k % 2 == 0 else 'main.canvas_w'
        a = [(xe + 0.02, y0, az0 + 0.25), (xe + 0.02, y1, az0 + 0.25), (xe + ad, y1, az0 - 0.25), (xe + ad, y0, az0 - 0.25)]
        quad(g, a[0], a[1], a[2], a[3]); quad(g, a[3], a[2], a[1], a[0])
        m = (xe + ad, 0.5 * (y0 + y1), az0 - 0.50)
        tri(g, (xe + ad, y0, az0 - 0.25), (xe + ad, y1, az0 - 0.25), m); tri(g, m, (xe + ad, y1, az0 - 0.25), (xe + ad, y0, az0 - 0.25))
    cyl('d60_bar.steel', (xe + ad, ay0, az0 - 0.25), (xe + ad, ay1, az0 - 0.25), 0.02, 6)
    for y in (ay0, ay1):
        cyl('main.steel', (xe + ad, y, TOP), (xe + ad, y, az0 - 0.25), 0.025, 8)
        collide((xe + ad - 0.04, y - 0.04, TOP), (xe + ad + 0.04, y + 0.04, az0 - 0.25))
    SHELTERS.append((xe, ay0, xe + ad, ay1, az0 - 0.25))
    # the counter outside the hatch (stainless, on brackets), and inside: the worktop, a coffee machine, shelves
    box('main.worktop', (xe, HATCH_Y0 - 0.1, HATCH_Z0 - 0.06), (xe + 0.42, HATCH_Y1 + 0.1, HATCH_Z0 - 0.02))
    for y in (HATCH_Y0 + 0.1, HATCH_Y1 - 0.1):
        obox('d60_bracket.steel', xe + 0.18, y, 0.0, (-0.18, -0.015, -0.30), (0.18, 0.015, 0.0), 0.0)
    box('main.worktop', (xe - 0.65, HATCH_Y0, HATCH_Z0 - 0.10), (xe - 0.02, HATCH_Y1, HATCH_Z0 - 0.04))     # (the worktop inside)
    box('main.interior', (CX - CW * 0.5 + 0.06, ys[1], CZ), (xe - 0.04, ys[4], CZ + 0.04))                 # (the floor)
    box('main.interior', (CX - CW * 0.5 + 0.06, ys[2], CZ), (CX - CW * 0.5 + 0.10, ys[3], CZ + CH - 0.3))     # (the back wall's lining)
    box('main.stainless', (xe - 0.65, HATCH_Y0, CZ), (xe - 0.06, HATCH_Y1, HATCH_Z0 - 0.10))                 # (the cupboards under the worktop)
    # the coffee machine, a hot plate, the till, cups
    box('d60_machine.stainless', (xe - 0.60, HATCH_Y0 + 0.1, HATCH_Z0 - 0.04), (xe - 0.18, HATCH_Y0 + 0.75, HATCH_Z0 + 0.42))
    box('d60_machine.dark', (xe - 0.17, HATCH_Y0 + 0.2, HATCH_Z0 + 0.05), (xe - 0.16, HATCH_Y0 + 0.65, HATCH_Z0 + 0.38))
    for k in range(2): cyl('d60_machine.chrome', (xe - 0.18, HATCH_Y0 + 0.28 + k * 0.2, HATCH_Z0 + 0.30), (xe - 0.10, HATCH_Y0 + 0.28 + k * 0.2, HATCH_Z0 + 0.26), 0.02, 6)
    box('d60_grill.dark', (xe - 0.55, HATCH_Y1 - 0.85, HATCH_Z0 - 0.04), (xe - 0.12, HATCH_Y1 - 0.15, HATCH_Z0 + 0.04))
    box('d60_grill.chrome', (xe - 0.52, HATCH_Y1 - 0.82, HATCH_Z0 + 0.04), (xe - 0.15, HATCH_Y1 - 0.18, HATCH_Z0 + 0.05))
    box('d60_till.dark', (xe + 0.05, HATCH_Y1 - 0.45, HATCH_Z0 - 0.02), (xe + 0.30, HATCH_Y1 - 0.15, HATCH_Z0 + 0.10))
    for k in range(5):
        cyl('d40_cup.white', (xe + 0.12, HATCH_Y0 + 0.05 + k * 0.09, HATCH_Z0 - 0.02), (xe + 0.12, HATCH_Y0 + 0.05 + k * 0.09, HATCH_Z0 + 0.09), 0.035, 8, r1=0.042)
    for k in range(3):        # (shelves on the back wall with tins and jars)
        z = CZ + 1.15 + k * 0.35
        box('main.interior', (CX - CW * 0.5 + 0.10, ys[2] + 0.2, z), (CX - CW * 0.5 + 0.40, ys[3] - 0.2, z + 0.03))
        for j in range(8):
            g = ('d40_tin.red', 'd40_tin.mint', 'd40_tin.cream', 'd40_tin.chrome')[(j + k) % 4]
            cyl(g, (CX - CW * 0.5 + 0.25, ys[2] + 0.35 + j * 0.42, z + 0.03), (CX - CW * 0.5 + 0.25, ys[2] + 0.35 + j * 0.42, z + 0.20), 0.06, 8)
    box('main.chrome', (CX - CW * 0.5 + 0.12, ys[3] - 0.85, CZ), (CX - CW * 0.5 + 0.75, ys[3] - 0.25, CZ + 1.55))      # (the fridge)
    box('main.glow', (CX - 0.3, ys[2] + 0.3, CZ + CH - 0.33), (CX + 0.3, ys[3] - 0.3, CZ + CH - 0.30))          # (the light strip in the roof)
    # windows: the west side (two), the ends (one each); the door at the south end of the west side, two steps
    xw = CX - CW * 0.5 - 0.01
    for (y0, y1) in ((CY - 0.6, CY + 0.3), (CY + 0.8, CY + 1.9)):
        box('main.glass', (xw - 0.01, y0, CZ + 1.05), (xw + 0.02, y1, CZ + 1.70))
        box('main.chrome', (xw - 0.02, y0 - 0.04, CZ + 1.01), (xw, y1 + 0.04, CZ + 1.05)); box('main.chrome', (xw - 0.02, y0 - 0.04, CZ + 1.70), (xw, y1 + 0.04, CZ + 1.74))
    for (y, s) in ((ys[0] - 0.005, -1), (ys[-1] + 0.005, 1)):
        box('main.glass', (CX - 0.55, y - 0.01, CZ + 1.10), (CX + 0.55, y + 0.01, CZ + 1.62))
    dy0, dy1 = ys[1] + 0.15, ys[1] + 0.85
    box('main.mint', (xw - 0.03, dy0, CZ + 0.05), (xw, dy1, CZ + 1.92))
    box('main.glass', (xw - 0.04, dy0 + 0.15, CZ + 1.30), (xw - 0.03, dy1 - 0.15, CZ + 1.78))
    cyl('d40_handle.chrome', (xw - 0.06, dy1 - 0.12, CZ + 1.0), (xw - 0.06, dy1 - 0.12, CZ + 1.18), 0.012, 6)
    for k in range(2):
        box('main.alu', (xw - 0.75 + k * 0.28, dy0, TOP + 0.2 + k * 0.2), (xw - 0.45 + k * 0.28, dy1, TOP + 0.24 + k * 0.2))
    # the chassis: two wheels with mudguards, an A-frame drawbar to the north with a jockey wheel and two gas bottles,
    # four corner steadies down on pads
    for s in (-1, 1):
        x = CX + s * (CW * 0.5 - 0.15)
        cyl('main.tyre', (x - 0.12 * s, CY - 0.2, 0.32), (x + 0.10 * s, CY - 0.2, 0.32), 0.30, 16)
        cyl('main.chrome', (x + 0.10 * s, CY - 0.2, 0.32), (x + 0.115 * s, CY - 0.2, 0.32), 0.18, 12)
        for k in range(7):
            a0 = math.pi * k / 7; a1 = math.pi * (k + 1) / 7
            r = 0.40
            p0 = (x - 0.15 * s, CY - 0.2 + r * math.cos(a0), 0.32 + r * math.sin(a0)); p1 = (x - 0.15 * s, CY - 0.2 + r * math.cos(a1), 0.32 + r * math.sin(a1))
            q0 = (x + 0.15 * s, p0[1], p0[2]); q1 = (x + 0.15 * s, p1[1], p1[2])
            quad('main.chrome', p0, q0, q1, p1); quad('main.chrome', p1, q1, q0, p0)
    box('main.dark', (CX - 0.9, ys[0] - 0.05, CZ - 0.12), (CX + 0.9, ys[-1] + 0.05, CZ))     # (the chassis rails)
    ny = ys[-1]
    for s in (-1, 1):
        cyl('main.dark', (CX + s * 0.8, ny, CZ - 0.06), (CX, ny + 1.6, CZ - 0.06), 0.045, 8)
    cyl('main.dark', (CX, ny + 1.6, CZ - 0.06), (CX, ny + 1.9, CZ - 0.06), 0.05, 8)
    cyl('main.dark', (CX + 0.15, ny + 1.2, CZ - 0.06), (CX + 0.15, ny + 1.2, TOP + 0.14), 0.035, 8)
    cyl('main.tyre', (CX + 0.09, ny + 1.2, TOP + 0.10), (CX + 0.21, ny + 1.2, TOP + 0.10), 0.09, 10)
    for s in (-1, 1):
        cyl('main.red', (CX + s * 0.25, ny + 0.45, CZ), (CX + s * 0.25, ny + 0.45, CZ + 0.55), 0.15, 12)
        sphere('main.red', (CX + s * 0.25, ny + 0.45, CZ + 0.55), 0.15, 12, 4, 0.6)
        cyl('d40_valve.chrome', (CX + s * 0.25, ny + 0.45, CZ + 0.62), (CX + s * 0.25, ny + 0.45, CZ + 0.70), 0.03, 6)
    for (x, y) in ((CX - 0.95, ys[0] + 0.25), (CX + 0.95, ys[0] + 0.25), (CX - 0.95, ys[-1] - 0.25), (CX + 0.95, ys[-1] - 0.25)):
        cyl('main.dark', (x, y, CZ - 0.05), (x, y, TOP + 0.05), 0.03, 6)
        box('main.conc', (x - 0.14, y - 0.14, TOP - 0.01), (x + 0.14, y + 0.14, TOP + 0.05))
    # the name on its side, under the hatch and on the west side
    text('d120_name.dark', 'FINAL APPROACH', 0.26, (xe + 0.012, CY - 0.10, CZ + 0.30), 'E', depth=0.006)
    text('d120_name.red', 'COFFEE  -  SNACKS', 0.14, (xe + 0.012, CY - 0.10, CZ + 0.10), 'E', depth=0.006)
    text('d120_name.dark', 'FINAL APPROACH', 0.30, (xw - 0.012, CY + 0.35, CZ + 0.24), 'W', depth=0.006)
    # colliders: the floor, the walls (the inside stays free: the vendor stands on the floor), the drawbar
    collide((CX - CW * 0.5, ys[0], 0.0), (CX + CW * 0.5, ys[-1], CZ + 0.04))
    collide((CX - CW * 0.5, ys[0], CZ), (CX - CW * 0.5 + 0.12, ys[-1], CZ + CH))
    collide((CX - CW * 0.5, ys[0], CZ), (CX + CW * 0.5, ys[0] + 0.12, CZ + CH))
    collide((CX - CW * 0.5, ys[-1] - 0.12, CZ), (CX + CW * 0.5, ys[-1], CZ + CH))
    collide((xe - 0.12, ys[0], CZ), (xe, HATCH_Y0, CZ + CH)); collide((xe - 0.12, HATCH_Y1, CZ), (xe, ys[-1], CZ + CH))
    collide((xe - 0.65, HATCH_Y0, CZ), (xe + 0.42, HATCH_Y1, HATCH_Z0 - 0.02))
    collide((CX - CW * 0.5, ys[0], CZ + CH - 0.3), (CX + CW * 0.5, ys[-1], CZ + CH + 0.05))
    collide((CX - 0.9, ny, TOP), (CX + 0.9, ny + 1.95, CZ + 0.7))
    SHELTERS.append((CX - CW * 0.5, ys[0], CX + CW * 0.5, ys[-1], CZ + CH))
    LIGHTS.append((xe + 0.8, CY - 0.1, CZ + 2.2))
    # the vendor's place inside, and where customers stand at the counter
    SPOTS.append(('vendor', xe - 0.85, CY - 0.1, CZ + 0.04, 1.0, 0.0))
    for k, y in enumerate((HATCH_Y0 + 0.3, CY - 0.1, HATCH_Y1 - 0.3)):
        SPOTS.append(('counter', xe + 0.95, y, TOP, -1.0, 0.0))
    NODES.append(('hatch', xe + 2.2, CY - 0.1, TOP))


# ------------------------------------------------------------------ the menu board, an A-board, the stools
MENU = [('COFFEE', 3), ('TEA', 2), ('HOT CHOCOLATE', 3), ('HOT DOG', 5), ('BACON ROLL', 5), ('SOUP OF THE DAY', 4), ('CAKE', 3), ('COLD DRINK', 2)]
def menu_board():
    xe = CX + CW * 0.5
    # on the caravan's side over the hatch's south end: a chalkboard in a timber frame
    y0, y1, z0, z1 = HATCH_Y0 - 1.15, HATCH_Y0 - 0.18, CZ + 0.85, CZ + 1.95
    box('main.timber_d', (xe + 0.01, y0 - 0.05, z0 - 0.05), (xe + 0.05, y1 + 0.05, z1 + 0.05))
    box('main.board', (xe + 0.05, y0, z0), (xe + 0.06, y1, z1))
    text('d60_menu.chalk', 'MENU', 0.13, (xe + 0.065, 0.5 * (y0 + y1), z1 - 0.17), 'E', depth=0.002)
    for i, (name, price) in enumerate(MENU):
        z = z1 - 0.30 - i * 0.095
        text('d40_menu.chalk', name, 0.055, (xe + 0.065, y0 + 0.06, z), 'E', depth=0.002, align='LEFT')
        text('d40_menu.chalk', '$%d' % price, 0.055, (xe + 0.065, y1 - 0.06, z), 'E', depth=0.002, align='RIGHT')
    # an A-board on the gravel by the counter: OPEN / HOT DRINKS
    ax, ay = xe + 2.0, HATCH_Y1 + 1.1
    for s in (-1, 1):
        obox('main.timber_d', ax + s * 0.18, ay, 0.0, (-0.02, -0.32, TOP), (0.02, 0.32, TOP + 0.95), -s * 0.0)
    for s in (-1, 1):
        a = [(ax + s * 0.02, ay - 0.30, TOP + 0.92), (ax + s * 0.02, ay + 0.30, TOP + 0.92), (ax + s * 0.20, ay + 0.30, TOP + 0.02), (ax + s * 0.20, ay - 0.30, TOP + 0.02)]
        quad('main.board', a[0], a[1], a[2], a[3]); quad('main.board', a[3], a[2], a[1], a[0])
    text('d60_aboard.chalk', 'OPEN', 0.12, (ax + 0.135, ay, TOP + 0.62), 'E', depth=0.002)
    text('d60_aboard.chalk', 'HOT DRINKS', 0.065, (ax + 0.16, ay, TOP + 0.45), 'E', depth=0.002)
    text('d60_aboard.chalk', 'SNACKS', 0.065, (ax + 0.18, ay, TOP + 0.34), 'E', depth=0.002)
    collide((ax - 0.22, ay - 0.32, TOP), (ax + 0.22, ay + 0.32, TOP + 0.95))
    # bar stools before the counter
    for y in (HATCH_Y0 + 0.3, CY - 0.1, HATCH_Y1 - 0.3):
        x = xe + 0.62
        cyl('main.chrome', (x, y, TOP), (x, y, TOP + 0.72), 0.025, 8)
        cyl('main.dark', (x, y, TOP), (x, y, TOP + 0.02), 0.20, 12)
        cyl('main.red', (x, y, TOP + 0.72), (x, y, TOP + 0.80), 0.18, 14)
        cyl('d40_ring.chrome', (x, y, TOP + 0.28), (x, y, TOP + 0.30), 0.15, 12)
        collide((x - 0.18, y - 0.18, TOP), (x + 0.18, y + 0.18, TOP + 0.8))


# ------------------------------------------------------------------ picnic tables, a parasol, bins, a bench
def picnic(x, y, ang):
    c, s = math.cos(ang), math.sin(ang)
    def W(px, py): return (x + px * c - py * s, y + px * s + py * c)
    for k in range(5):                                         # (the top: five boards along X)
        py = -0.40 + k * 0.2
        obox('main.oak', x, y, ang, (-0.95, py - 0.085, TOP + 0.72), (0.95, py + 0.085, TOP + 0.76))
    for sy in (-0.72, 0.72):                                   # (the two benches)
        for k in range(2):
            py = sy - 0.09 + k * 0.18
            obox('main.oak', x, y, ang, (-0.95, py - 0.075, TOP + 0.43), (0.95, py + 0.075, TOP + 0.47))
    for sx in (-0.7, 0.7):                                     # (the A-frames and the rails that tie them)
        for sgn in (-1, 1):
            obox('main.timber', x, y, ang, (sx - 0.04, -0.06, TOP), (sx + 0.04, 0.06, TOP + 0.78), sgn * 0.42)
        obox('main.timber', x, y, ang, (sx - 0.04, -0.85, TOP + 0.35), (sx + 0.04, 0.85, TOP + 0.43))
    a = W(-1.0, -0.95); b = W(1.0, 0.95)
    collide((min(a[0], b[0]), min(a[1], b[1]), TOP), (max(a[0], b[0]), max(a[1], b[1]), TOP + 0.47))
    a = W(-0.95, -0.45); b = W(0.95, 0.45)
    collide((min(a[0], b[0]), min(a[1], b[1]), TOP + 0.47), (max(a[0], b[0]), max(a[1], b[1]), TOP + 0.76))
    for sy, face in ((-0.72, 1.0), (0.72, -1.0)):              # the seats: two a bench, facing the table
        for px in (-0.45, 0.45):
            p = W(px, sy)
            SEATS.append(('spotseat', p[0], p[1], TOP + 0.47, -s * face, c * face))
    # a cup and a plate on some
    if RNG.random() < 0.7:
        p = W(0.3, 0.1)
        cyl('d40_cup.white', (p[0], p[1], TOP + 0.76), (p[0], p[1], TOP + 0.86), 0.035, 8, r1=0.042)
        p = W(-0.35, -0.15)
        cyl('d40_plate.white', (p[0], p[1], TOP + 0.76), (p[0], p[1], TOP + 0.775), 0.11, 12)


def parasol(x, y):
    cyl('main.steel', (x, y, TOP + 0.75), (x, y, TOP + 2.45), 0.022, 8)
    n = 8
    for k in range(n):
        a0 = TAU * k / n; a1 = TAU * (k + 1) / n
        g = 'main.canvas_r' if k % 2 == 0 else 'main.canvas_w'
        p0 = (x + 1.35 * math.cos(a0), y + 1.35 * math.sin(a0), TOP + 2.05); p1 = (x + 1.35 * math.cos(a1), y + 1.35 * math.sin(a1), TOP + 2.05)
        tri(g, (x, y, TOP + 2.48), p0, p1); tri(g, p1, p0, (x, y, TOP + 2.48))
    SHELTERS.append((x - 1.2, y - 1.2, x + 1.2, y + 1.2, TOP + 2.0))


def litter_bin(x, y):
    cyl('main.bin', (x, y, TOP), (x, y, TOP + 0.85), 0.27, 14)
    cyl('main.dark', (x, y, TOP + 0.85), (x, y, TOP + 0.93), 0.29, 14, r1=0.22)
    box('d60_bin.dark', (x - 0.09, y - 0.30, TOP + 0.62), (x + 0.09, y - 0.27, TOP + 0.74))
    for k in range(3): box('d60_bin.steel', (x - 0.28, y - 0.02, TOP + 0.2 + k * 0.25), (x + 0.28, y + 0.02, TOP + 0.22 + k * 0.25)) if False else None
    collide((x - 0.28, y - 0.28, TOP), (x + 0.28, y + 0.28, TOP + 0.93))


def bench(x, y, face_y):
    for k in range(3):
        box('main.oak', (x - 1.0, y - 0.22 + k * 0.15, TOP + 0.44), (x + 1.0, y - 0.10 + k * 0.15, TOP + 0.48))
    for k in range(2):
        box('main.oak', (x - 1.0, y + 0.22 * -face_y + 0.02, TOP + 0.60 + k * 0.15), (x + 1.0, y + 0.22 * -face_y + 0.06, TOP + 0.70 + k * 0.15))
    for sx in (-0.85, 0.85):
        box('main.dark', (x + sx - 0.03, y - 0.25, TOP), (x + sx + 0.03, y + 0.25, TOP + 0.48))
        box('main.dark', (x + sx - 0.03, y + 0.22 * -face_y, TOP + 0.48), (x + sx + 0.03, y + 0.22 * -face_y + 0.04 * -face_y, TOP + 0.95))
    collide((x - 1.0, y - 0.25, TOP), (x + 1.0, y + 0.25, TOP + 0.48))
    for px in (-0.5, 0.5): SEATS.append(('spotseat', x + px, y, TOP + 0.48, 0.0, face_y))


# ------------------------------------------------------------------ the fence on the brow, ladders, the viewing step, signs
FY = 15.8
def fence():
    xs = [PX0 + 0.8 + k * 2.4 for k in range(int((PX1 - PX0 - 1.6) / 2.4) + 1)]
    for x in xs:
        box('main.timber', (x - 0.07, FY - 0.07, TOP - 0.3), (x + 0.07, FY + 0.07, TOP + 1.15))
        obox('d60_post.timber_d', x, FY, 0.0, (-0.075, -0.075, TOP + 1.15), (0.075, 0.075, TOP + 1.17))
    for (z, h) in ((TOP + 0.45, 0.09), (TOP + 0.98, 0.11)):
        box('main.timber', (xs[0], FY + 0.07, z), (xs[-1], FY + 0.11, z + h))
    box('main.timber_d', (xs[0], FY - 0.08, TOP + 1.13), (xs[-1], FY + 0.12, TOP + 1.17))      # (the handrail people lean on)
    # weld mesh behind the rails (the slope drops away beyond)
    for k in range(int((xs[-1] - xs[0]) / 0.15)):
        x = xs[0] + k * 0.15
        box('d80_mesh.steel', (x - 0.004, FY + 0.12, TOP + 0.05), (x + 0.004, FY + 0.13, TOP + 1.1))
    for z in (TOP + 0.25, TOP + 0.55, TOP + 0.85):
        box('d80_mesh.steel', (xs[0], FY + 0.12, z - 0.004), (xs[-1], FY + 0.13, z + 0.004))
    for k in range(len(xs) - 1):
        collide((xs[k], FY - 0.1, TOP), (xs[k + 1], FY + 0.14, TOP + 1.2))
    # the spotters along it (some with binoculars, some with cameras: their hands are the NPC engine's)
    aim = (0.0, 150.0, -30.0)          # (the runway's middle, from here: north and below)
    for x in (-15.5, -11.0, -7.5, -3.0, 1.0, 4.5, 9.0, 12.5, 16.0):
        SPOTS.append(('spotter', x, FY - 0.55, TOP, 0.0, 1.0, aim))
    NODES.append(('fence_w', -10.0, FY - 2.0, TOP)); NODES.append(('fence_m', 0.0, FY - 2.0, TOP)); NODES.append(('fence_e', 10.0, FY - 2.0, TOP))
    # two step ladders at the fence, a spotter on each (aluminium A-frames, the top step 0.9 m up)
    for (x, y) in ((-5.2, FY - 0.75), (7.0, FY - 0.75)):
        ladder(x, y)
        SPOTS.append(('spotter_hi', x, y, TOP + 0.90, 0.0, 1.0, aim))
    # a raised viewing step: a timber platform 0.45 m up, three treads, a rail
    sx0, sx1, sy0, sy1 = -1.2, 2.8, FY - 2.2, FY - 0.25
    box('main.timber', (sx0, sy0, TOP + 0.38), (sx1, sy1, TOP + 0.45), col=False)
    for k in range(int((sx1 - sx0) / 0.15)):
        box('d60_deck.timber_d', (sx0 + k * 0.15 + 0.135, sy0, TOP + 0.45), (sx0 + k * 0.15 + 0.15, sy1, TOP + 0.452))
    for (x, y) in ((sx0 + 0.1, sy0 + 0.1), (sx1 - 0.1, sy0 + 0.1), (sx0 + 0.1, sy1 - 0.1), (sx1 - 0.1, sy1 - 0.1)):
        box('main.timber_d', (x - 0.06, y - 0.06, TOP), (x + 0.06, y + 0.06, TOP + 0.38))
    for k in range(2):
        box('main.timber', (sx0 + 0.6, sy0 - 0.35 - k * 0.3, TOP + 0.13 + k * 0.15), (sx1 - 0.6, sy0 - 0.05 - k * 0.3, TOP + 0.17 + k * 0.15))
    collide((sx0, sy0, TOP), (sx1, sy1, TOP + 0.45))
    collide((sx0 + 0.6, sy0 - 0.35, TOP), (sx1 - 0.6, sy0 - 0.05, TOP + 0.32))
    collide((sx0 + 0.6, sy0 - 0.65, TOP), (sx1 - 0.6, sy0 - 0.35, TOP + 0.17))
    DECKS.append((sx0 - 0.3, 0.5 * (sy0 + sy1), sx1 + 0.3, 0.5 * (sy0 + sy1), sy1 - sy0 + 0.6))
    for x in (sx0 + 0.6, sx0 + 2.0, sx1 - 0.4):
        SPOTS.append(('spotter_hi', x, FY - 0.7, TOP + 0.45, 0.0, 1.0, aim))
    # the bench by the fence, facing the runway
    bench(-12.5, FY - 2.6, 1.0)
    bench(12.0, FY - 2.6, 1.0)
    # the information board at the fence: the runway and its aircraft
    bx, by = -8.8, FY - 0.6
    for s in (-1, 1): box('main.timber_d', (bx + s * 0.75 - 0.05, by - 0.05, TOP), (bx + s * 0.75 + 0.05, by + 0.05, TOP + 1.25))
    obox('main.board', bx, by, 0.0, (-0.8, -0.02, 0.0), (0.8, 0.02, 0.62), 0.0) if False else None
    a = [(bx - 0.8, by - 0.15, TOP + 0.85), (bx + 0.8, by - 0.15, TOP + 0.85), (bx + 0.8, by + 0.15, TOP + 1.20), (bx - 0.8, by + 0.15, TOP + 1.20)]
    quad('main.sign_g', a[0], a[1], a[2], a[3]); quad('main.timber_d', a[3], a[2], a[1], a[0])
    def on_board(u, v): return (bx + u, by - 0.15 + 0.30 * v + 0.004, TOP + 0.85 + 0.35 * v + 0.004)
    # (the runway as a white strip, the letters lying on the sloped board: written flat, then tipped by hand)
    for (u0, u1, v0, v1) in ((-0.70, 0.70, 0.40, 0.48),):
        quad('d60_info.white', on_board(u0, v0), on_board(u1, v0), on_board(u1, v1), on_board(u0, v1))
    collide((bx - 0.85, by - 0.1, TOP), (bx + 0.85, by + 0.1, TOP + 1.25))
    text('d60_info.white', 'RUNWAY 09 / 27', 0.07, (bx, by - 0.10, TOP + 1.06), 'S', depth=0.003)
    text('d60_info.white', 'PLEASE STAY BEHIND THE FENCE', 0.045, (bx, by - 0.10, TOP + 0.93), 'S', depth=0.003)


def ladder(x, y):
    """An aluminium step ladder, opened, its top platform 0.9 m up (a spotter stands on it)."""
    h = 0.9
    for s in (-1, 1):
        cyl('main.alu', (x + s * 0.24, y - 0.45, TOP), (x + s * 0.21, y - 0.05, TOP + h), 0.022, 6)
        cyl('main.alu', (x + s * 0.24, y + 0.40, TOP), (x + s * 0.21, y + 0.05, TOP + h), 0.022, 6)
        box('d40_foot.dark', (x + s * 0.24 - 0.03, y - 0.48, TOP), (x + s * 0.24 + 0.03, y - 0.42, TOP + 0.04))
        box('d40_foot.dark', (x + s * 0.24 - 0.03, y + 0.37, TOP), (x + s * 0.24 + 0.03, y + 0.43, TOP + 0.04))
    for k in range(3):
        t = (k + 1) / 4.0
        box('main.alu', (x - 0.23, y - 0.45 + 0.40 * t - 0.06, TOP + h * t - 0.02), (x + 0.23, y - 0.45 + 0.40 * t + 0.06, TOP + h * t))
    box('main.alu', (x - 0.24, y - 0.12, TOP + h - 0.03), (x + 0.24, y + 0.12, TOP + h))
    box('main.alu', (x - 0.22, y + 0.05, TOP + h + 0.30), (x + 0.22, y + 0.09, TOP + h + 0.34))       # (the hand bar)
    cyl('main.alu', (x - 0.21, y + 0.07, TOP + h), (x - 0.21, y + 0.07, TOP + h + 0.32), 0.015, 6)
    cyl('main.alu', (x + 0.21, y + 0.07, TOP + h), (x + 0.21, y + 0.07, TOP + h + 0.32), 0.015, 6)
    collide((x - 0.25, y - 0.14, TOP), (x + 0.25, y + 0.14, TOP + h))


def signs_and_lights():
    # at the way in: the place's name on a timber frame, an aircraft over it (a flat cut-out)
    sx, sy = -3.6, PY0 + 1.2
    for s in (-1, 1): box('main.timber_d', (sx + s * 0.95 - 0.06, sy - 0.06, TOP), (sx + s * 0.95 + 0.06, sy + 0.06, TOP + 2.4))
    box('main.sign_g', (sx - 1.0, sy - 0.05, TOP + 1.55), (sx + 1.0, sy - 0.01, TOP + 2.25))
    text('d120_sign.white', "SPOTTERS'", 0.20, (sx, sy - 0.055, TOP + 1.95), 'S', depth=0.006)
    text('d120_sign.white', 'VIEWPOINT', 0.20, (sx, sy - 0.055, TOP + 1.66), 'S', depth=0.006)
    # the aircraft: fuselage, wings, tail, in white on the frame's top
    ax, az = sx, TOP + 2.62
    cyl('d120_sign.white', (ax - 0.55, sy, az), (ax + 0.55, sy, az), 0.07, 10, r1=0.035)
    sphere('d120_sign.white', (ax - 0.55, sy, az), 0.07, 8, 4)
    a = [(ax - 0.10, sy, az), (ax + 0.20, sy, az), (ax - 0.05, sy, az + 0.0)]
    for s in (-1, 1):
        quad('d120_sign.white', (ax - 0.15, sy - 0.02, az + s * 0.02), (ax + 0.12, sy - 0.02, az + s * 0.02), (ax + 0.30, sy - 0.02, az + s * 0.42), (ax + 0.18, sy - 0.02, az + s * 0.42))
        quad('d120_sign.white', (ax + 0.18, sy + 0.02, az + s * 0.42), (ax + 0.30, sy + 0.02, az + s * 0.42), (ax + 0.12, sy + 0.02, az + s * 0.02), (ax - 0.15, sy + 0.02, az + s * 0.02))
    quad('d120_sign.white', (ax + 0.40, sy - 0.02, az), (ax + 0.55, sy - 0.02, az), (ax + 0.60, sy - 0.02, az + 0.22), (ax + 0.52, sy - 0.02, az + 0.22))
    quad('d120_sign.white', (ax + 0.52, sy + 0.02, az + 0.22), (ax + 0.60, sy + 0.02, az + 0.22), (ax + 0.55, sy + 0.02, az), (ax + 0.40, sy + 0.02, az))
    cyl('main.timber_d', (sx, sy, TOP + 2.25), (sx, sy, az - 0.05), 0.03, 6)
    collide((sx - 1.05, sy - 0.08, TOP), (sx - 0.85, sy + 0.08, TOP + 2.4)); collide((sx + 0.85, sy - 0.08, TOP), (sx + 1.05, sy + 0.08, TOP + 2.4))
    # festoon lights over the seating: from the caravan's corner to two poles, bulbs every 0.8 m
    poles = [(2.6, 9.6), (2.6, -6.2)]
    for (x, y) in poles:
        cyl('main.timber', (x, y, TOP), (x, y, TOP + 3.6), 0.06, 8)
        collide((x - 0.07, y - 0.07, TOP), (x + 0.07, y + 0.07, TOP + 3.6))
    runs = [((CX + CW * 0.5 - 0.1, ys_n(), CZ + CH + 0.1), (poles[0][0], poles[0][1], TOP + 3.5)), ((CX + CW * 0.5 - 0.1, ys_s(), CZ + CH + 0.1), (poles[1][0], poles[1][1], TOP + 3.5)),
            ((poles[0][0], poles[0][1], TOP + 3.5), (poles[1][0], poles[1][1], TOP + 3.5))]
    for (a, b) in runs:
        a, b = Vector(a), Vector(b)
        L = (b - a).length; n = max(2, int(L / 0.8))
        prev = a
        for k in range(1, n + 1):
            t = k / n
            p = a.lerp(b, t) - Vector((0, 0, 0.45 * 4.0 * t * (1.0 - t)))
            cyl('d60_wire.dark', prev, p, 0.006, 4, caps=False)
            if k < n:
                sphere('d60_bulb.glow', (p.x, p.y, p.z - 0.06), 0.035, 6, 4)
            prev = p
        m = a.lerp(b, 0.5) - Vector((0, 0, 0.45))
        LIGHTS.append((m.x, m.y, m.z - 0.1))
    # a lamp by the parking
    lx, ly = 17.4, 2.5
    cyl('main.steel', (lx, ly, TOP), (lx, ly, TOP + 4.5), 0.06, 10, r1=0.045)
    cyl('main.steel', (lx, ly, TOP + 4.5), (lx - 0.9, ly, TOP + 4.6), 0.03, 6)
    box('main.dark', (lx - 1.15, ly - 0.14, TOP + 4.5), (lx - 0.75, ly + 0.14, TOP + 4.62))
    box('main.glow', (lx - 1.12, ly - 0.11, TOP + 4.49), (lx - 0.78, ly + 0.11, TOP + 4.50))
    collide((lx - 0.08, ly - 0.08, TOP), (lx + 0.08, ly + 0.08, TOP + 4.5))
    LIGHTS.append((lx - 0.95, ly, TOP + 4.3))
    # a windsock on the brow at the east end (the spotters read the wind off it)
    wx, wy = 17.6, FY - 0.6
    cyl('main.steel', (wx, wy, TOP), (wx, wy, TOP + 5.0), 0.05, 8, r1=0.035)
    collide((wx - 0.06, wy - 0.06, TOP), (wx + 0.06, wy + 0.06, TOP + 5.0))
    for k in range(5):
        a0 = 0.25 + 0.42 * k; a1 = a0 + 0.42
        g = 'main.orange' if k % 2 == 0 else 'main.canvas_w'
        cyl(g, (wx - a0 * 0.9, wy + a0 * 0.35, TOP + 4.85 - a0 * 0.18), (wx - a1 * 0.9, wy + a1 * 0.35, TOP + 4.85 - a1 * 0.18), 0.26 - 0.03 * k, 12, caps=False, r1=0.23 - 0.03 * k)


def portaloo(x, y):
    """A portable toilet cabin in the plot's south-west corner, its door to the east."""
    w, d, h = 1.16, 1.16, 2.25
    box('main.bin', (x - w * 0.5, y - d * 0.5, TOP), (x + w * 0.5, y + d * 0.5, TOP + 0.12))
    box('main.bin', (x - w * 0.5 + 0.02, y - d * 0.5 + 0.02, TOP + 0.12), (x + w * 0.5 - 0.02, y + d * 0.5 - 0.02, TOP + h))
    for k in range(6):                                          # (the moulded ribs of its walls)
        yy = y - d * 0.5 + 0.12 + k * 0.18
        box('main.bin', (x - w * 0.5, yy, TOP + 0.3), (x - w * 0.5 + 0.03, yy + 0.06, TOP + h - 0.25))
    box('main.white', (x - w * 0.5 - 0.03, y - d * 0.5 - 0.03, TOP + h), (x + w * 0.5 + 0.03, y + d * 0.5 + 0.03, TOP + h + 0.10))      # (the light roof)
    box('main.bin', (x + w * 0.5 - 0.01, y - 0.40, TOP + 0.16), (x + w * 0.5 + 0.02, y + 0.40, TOP + 2.0))                  # (the door)
    box('d40_lock.red', (x + w * 0.5 + 0.02, y + 0.25, TOP + 1.05), (x + w * 0.5 + 0.03, y + 0.33, TOP + 1.11))
    cyl('d60_vent.dark', (x - 0.35, y - 0.35, TOP + h + 0.1), (x - 0.35, y - 0.35, TOP + h + 0.45), 0.04, 8)
    collide((x - w * 0.5, y - d * 0.5, TOP), (x + w * 0.5, y + d * 0.5, TOP + h + 0.1))


def water_butt(x, y):
    cyl('main.bin', (x, y, TOP), (x, y, TOP + 0.95), 0.32, 14)
    cyl('main.dark', (x, y, TOP + 0.95), (x, y, TOP + 0.99), 0.33, 14)
    cyl('d60_tap.chrome', (x + 0.30, y, TOP + 0.2), (x + 0.40, y, TOP + 0.2), 0.02, 6)
    collide((x - 0.32, y - 0.32, TOP), (x + 0.32, y + 0.32, TOP + 0.99))


def ys_n(): return CY + CL * 0.5 - 0.6
def ys_s(): return CY - CL * 0.5 + 0.6


def seating():
    for (x, y, a) in ((-5.0, 6.5, 0.0), (-1.2, 4.0, 0.25), (-5.2, -4.8, -0.15), (-1.0, -1.8, 0.1)):
        picnic(x, y, a)
    parasol(-1.2, 4.0)
    litter_bin(-8.6, 4.6); litter_bin(5.4, FY - 1.4); litter_bin(15.2, 0.8)
    NODES.append(('mid', 0.0, 0.0, TOP)); NODES.append(('park', 10.0, -6.0, TOP)); NODES.append(('in', 0.0, PY0 + 2.5, TOP))
    NODES.append(('tables', -3.0, 1.2, TOP))
    LINKS.extend([('in', 'mid'), ('mid', 'park'), ('mid', 'tables'), ('tables', 'hatch'), ('mid', 'fence_m'), ('fence_m', 'fence_w'), ('fence_m', 'fence_e'), ('mid', 'hatch'), ('park', 'fence_e')])
    for (x, y) in ((-8.0, 10.0), (6.0, 7.0), (-14.5, 9.0)):
        SPOTS.append(('group', x - 0.6, y, TOP, 1.0, 0.0)); SPOTS.append(('group', x + 0.5, y - 0.5, TOP, -0.7, 0.7)); SPOTS.append(('group', x + 0.45, y + 0.6, TOP, -0.6, -0.8))


gravel()
edges()
parking()
caravan()
menu_board()
fence()
seating()
signs_and_lights()
portaloo(PX0 + 1.6, PY0 + 2.2); portaloo(PX0 + 3.0, PY0 + 2.2)
water_butt(CX - 1.0, CY - CL * 0.5 - 0.9)

# ------------------------------------------------------------------ write it out (game space: x = X, y = Z, z = -Y)
def yaw(fx, fy): return math.atan2(fx, fy)
tris = sum(len(v) // 3 for v in G.values())
with open(os.path.join(OUT, 'spotting.mesh'), 'w', newline='\n') as f:
    for g, v in G.items():
        if not v: continue
        f.write('mesh %s %d\n' % (g, len(v) // 3))
        for p, n, uv in v:
            f.write('%.4f %.4f %.4f %.3f %.3f %.3f %.4f %.4f\n' % (p.x, p.z, -p.y, n.x, n.z, -n.y, uv[0], uv[1]))
with open(os.path.join(OUT, 'spotting.col'), 'w', newline='\n') as f:
    f.write("# the spotters' viewpoint's sidecar (engine/place_package.h; the .col syntax of the places) - from its `at`, game space\n")
    for lo, hi in COL: f.write('box %.3f %.3f %.3f %.3f %.3f %.3f\n' % (lo[0], lo[2], -hi[1], hi[0], hi[2], -lo[1]))
    for p in LIGHTS: f.write('light %.3f %.3f %.3f\n' % (p[0], p[2], -p[1]))
    for (x0, y0, x1, y1, top) in SHELTERS: f.write('shelter %.3f %.3f %.3f %.3f %.3f\n' % (x0, -y1, x1, -y0, top))
    for (x0, y0, x1, y1, w) in DECKS: f.write('deck %.3f %.3f %.3f %.3f %.3f\n' % (x0, -y0, x1, -y1, w))
    for (x0, y0, x1, y1, top) in PADS: f.write('pad %.3f %.3f %.3f %.3f %.3f %.3f\n' % (x0, -y1, x1, -y0, top, top))
with open(os.path.join(OUT, 'spotting.nav'), 'w', newline='\n') as f:
    f.write("# the spotters' viewpoint: where its people stand, sit and walk - game space (x east, y up, z south), from its `at`\n")
    f.write('# kinds: spotter / spotter_hi (at the fence, on a ladder or the step: binoculars, cameras), vendor (in the caravan),\n')
    f.write('#        counter (before the hatch), spotseat (benches, picnic tables), group (talk)\n')
    for s in SEATS:
        k, x, y, z, fx, fy = s[:6]
        f.write('seat %s %.3f %.3f %.3f %.4f\n' % (k, x, z, -y, yaw(fx, fy)))
    for (nm, x, y, z) in NODES: f.write('node %s %.3f %.3f %.3f\n' % (nm, x, z, -y))
    for (a, b) in LINKS: f.write('link %s %s\n' % (a, b))
    for s in SPOTS:
        k, x, y, z, fx, fy = s[:6]
        line = 'spot %s %.3f %.3f %.3f %.4f' % (k, x, z, -y, yaw(fx, fy))
        if len(s) > 6: line += ' %.3f %.3f %.3f' % (s[6][0], s[6][2], -s[6][1])
        f.write(line + '\n')
with open(os.path.join(OUT, 'spotting.places'), 'w', newline='\n') as f:
    f.write("# THE PLANE SPOTTERS' VIEWPOINT (a place package: engine/place_package.h; made by tools/spotting/make_spotting.py)\n")
    f.write('# at the hill track\'s end on the saddle above the airfield: a gravel terrace at 98 m, the slope to the runway beyond its fence\n')
    f.write('place spotting\n')
    f.write('  shape rect %.1f %.1f %.1f %.1f\n' % (AT[0] + PX0, AT[2] - PY1, AT[0] + PX1, AT[2] - PY0))
    f.write('  clear rocks 10\n  clear props 3\n  clear trees 8\n')
    f.write('  at %.1f %.2f %.1f\n' % AT)
    f.write('  tag roadside\n')
    f.write('  ground flat %.2f blend 24 north 12\n' % AT[1])      # (2026-12-07: blend 16, north 9 - it sat hard in the slope)
    f.write('  woods 6 22\n')
    f.write('# ... and under its gravel the ground lies 40 cm lower (no grass or clods through it)\n')
    f.write('place spotting_paving\n')
    f.write('  shape rect %.1f %.1f %.1f %.1f\n' % (AT[0] + PX0 + 0.4, AT[2] - PY1 + 0.4, AT[0] + PX1 - 0.4, AT[2] - PY0 - 0.4))
    f.write('  tag roadside\n  tag paving\n')
    f.write('  ground sink 0.40 feather -0.8 -0.3\n')

col = bpy.data.collections.new('spotting'); bpy.context.scene.collection.children.link(col)
for g, v in G.items():
    if not v: continue
    me = bpy.data.meshes.new('sp_' + g)
    me.from_pydata([tuple(p) for p, _, _ in v], [], [(i, i + 1, i + 2) for i in range(0, len(v), 3)])
    me.update()
    col.objects.link(bpy.data.objects.new('sp_' + g, me))
bpy.ops.wm.save_as_mainfile(filepath=os.path.join(OUT, 'spotting.blend'))
print('SPOTTING', tris, 'triangles;', {g: len(v) // 3 for g, v in sorted(G.items(), key=lambda kv: -len(kv[1]))}, 'colliders', len(COL), 'lights', len(LIGHTS),
      'seats', len(SEATS), 'spots', len(SPOTS), 'nodes', len(NODES))
