# Builds the airfield - a military airbase in the green valley west of the coast road - in
# Blender and exports it for the game:
#   blender -b --python tools/airfield/make_airfield.py
# Output (the place package assets/places/airfield/ - its manifest place.pkg is kept by hand; engine/place_package.h;
# after a run: vibe_placepack assets/places/airfield --far 3300 writes its far stand-in again):
#   airfield.mesh   everything, one block per material ("mesh <name> <triangles>", then position,
#                   normal, uv in metres per vertex - the format of tools/office, tools/gasstation)
#   airfield.col    colliders ("box"), lights that light the ground at night ("light"), lights
#                   in rooms, also on by day ("lightin"), roofed boxes ("shelter x0 z0 x1 z1 top"),
#                   where no grass grows ("nograss"), paved ground a car drives on ("pad"), where
#                   aircraft stand ("jet x y z yaw"), and the runway ("runway x0 x1 z half_width")
#   airfield.nav    where its people stand, sit and walk (the NPC engine: src/npc, add_site)
#   airfield.blend  the same geometry as Blender objects, to look at
#
# THE PLACE AND THE GROUND are the engine's (src/engine/airfield.h - keep in step): a terrace at
# 66 m east of game x = 1000, rising 1 % westward; the ground lies 40 cm down under the paving
# rectangles listed there, so every paved surface here lies kPave (4 cm) over the terrace level.
#
# Blender space: X east, Y north, Z up. Game space: x = X + 1200, y = Z + 66, z = -Y - 450.
# Origin: game (1200, 66, -450).
#
# What stands here:
#   * a 1200 x 45 m concrete runway (09 / 27, toward the sea) with blast pads, threshold bars,
#     designations, centre line, edge lines, aiming points, touchdown zones; edge, threshold,
#     end and approach lights; PAPI boxes; a windsock at each end;
#   * two taxiways and a parallel taxiway to an apron; hold lines, taxiway signs, blue edge lights;
#   * a steel arched hangar (open doors, work stands, tool chests, lights); a control tower; an
#     operations building with a briefing room, a pilots' ready room (lockers, sofas, coffee, a
#     television), a locker room and an operations office; a guard house, barrier arms and sliding
#     gates at the gate; a fence with barbed wire round all of it;
#   * fuel trucks, a tug, a fire tender, a tow bar, chocks and cones; floodlight masts.
import bpy, math, os, random
from mathutils import Vector

bpy.ops.wm.read_factory_settings(use_empty=True)
OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), 'assets', 'places', 'airfield')
os.makedirs(OUT, exist_ok=True)
TAU = 2.0 * math.pi

exec(open(os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'doors', 'door_lib.py')).read())       # (put_door, door_room: the doors of the world, 2026-12-04)
# PAINT (2026-12-11; engine/paint.h): the markings on the paving - runway, taxiways, apron, the road in, the staff lane and
# car park - are no longer triangles of the model but airfield.paint (section `field`; make_taxi.py writes section
# `taxi`), projected onto the paving by the engine. mark() / mark_quad() / text() lying on the ground in a paint colour
# write paint; the slab joints and rubber (dark, a_joint / a_rubber) stay in the model, as do the hangar's floor lines
# (its floor is a glossy material the paint does not take) and paint on raised things (kerbs, wheel stops, bumps).
exec(open(os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'paint', 'paint_lib.py')).read())
PAINT_COLOUR = {'a_paint_w': 'white', 'a_paint_y': 'yellow', 'a_paint_r': 'red', 'a_white': 'white'}
G = {}         # material -> [(p, n, uv)] three per triangle
COL = []        # (lo, hi) boxes the player collides with
LIGHTS = []     # points that light the ground at night (floodlights, lamps)
LIGHTS_IN = []  # room lights: also on by day
SHELTERS = []   # (x0, y0, x1, y1, top)
NOGRASS = []    # (x0, y0, x1, y1)
PADS = []       # (x0, y0, x1, y1, h at x0, h at x1)
JETS = []       # (x, y, z, heading x, heading y): where an aircraft stands
SEATS = []; NODES = []; LINKS = []; SPOTS = []
RNG = random.Random(7)
POTS = []       # (kind, x, y, soil z, radius, inside): pots the game plants (src/engine/garden.h)


# ------------------------------------------------------------------ geometry helpers (as tools/gasstation)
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


def tri_up(g, a, b, c):
    """A triangle facing up, whatever the order of its corners."""
    if (Vector(b) - Vector(a)).cross(Vector(c) - Vector(a)).z < 0: b, c = c, b
    tri(g, a, b, c)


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


def coping(g, x0, y0, x1, y1, z0, z1, e):
    """A band round the edge of a flat roof slab (x0, y0) .. (x1, y1): four boxes `e` thick outside it, from z0 to z1.
    (2026-12-10: the roofs' white edges were whole boxes round the slab with their top in the slab's top plane - two
    coplanar faces over the whole roof, which flickered. A band has no face over the slab; keep z1 over its top.)"""
    box(g, (x0 - e, y0 - e, z0), (x1 + e, y0, z1)); box(g, (x0 - e, y1, z0), (x1 + e, y1 + e, z1))
    box(g, (x0 - e, y0, z0), (x0, y1, z1)); box(g, (x1, y0, z0), (x1 + e, y1, z1))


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


def ball(g, c, r, sx=1.0, sz=1.0, seg=10, rings=6):
    c = Vector(c)
    def P(i, j):
        th = math.pi * j / rings; ph = TAU * i / seg
        return Vector((r * sx * math.sin(th) * math.cos(ph), r * sx * math.sin(th) * math.sin(ph), r * sz * math.cos(th)))
    for j in range(rings):
        for i in range(seg):
            a, b, c2, d = P(i, j), P(i + 1, j), P(i + 1, j + 1), P(i, j + 1)
            tri(g, c + a, c + d, c + c2, (a, d, c2)); tri(g, c + a, c + c2, c + b, (a, c2, b))


def obox(g, x, y, ang, lo, hi):
    """A box turned by `ang` about the vertical through (x, y); lo / hi in its own frame."""
    c, s = math.cos(ang), math.sin(ang)
    def W(px, py, pz): return (x + px * c - py * s, y + px * s + py * c, pz)
    x0, y0, z0 = [min(a, b) for a, b in zip(lo, hi)]; x1, y1, z1 = [max(a, b) for a, b in zip(lo, hi)]
    p = [W(x0, y0, z0), W(x1, y0, z0), W(x1, y1, z0), W(x0, y1, z0), W(x0, y0, z1), W(x1, y0, z1), W(x1, y1, z1), W(x0, y1, z1)]
    quad(g, p[4], p[5], p[6], p[7]); quad(g, p[3], p[2], p[1], p[0]); quad(g, p[0], p[1], p[5], p[4])
    quad(g, p[2], p[3], p[7], p[6]); quad(g, p[1], p[2], p[6], p[5]); quad(g, p[3], p[0], p[4], p[7])


def flat(g, x0, y0, x1, y1, z):
    """A level rectangle facing up."""
    quad(g, (x0, y0, z), (x1, y0, z), (x1, y1, z), (x0, y1, z))


def text(g, body, size, pos, face, depth=0.03, align='CENTER', squeeze=1.0):
    """Raised letters (Blender's own font). face: 'E', 'W', 'N', 'S' (upright, the way the letters
    look), or lying on the ground: 'U' (read from the south), 'UE' (read by somebody heading east:
    their top toward +X), 'UW' (heading west)."""
    if g in PAINT_COLOUR and face in ('U', 'UE', 'UW'):
        # (paint: Blender's font has capitals 0.69 x size tall from the baseline, centred along the line)
        up = {'U': (0.0, 1.0), 'UE': (1.0, 0.0), 'UW': (-1.0, 0.0)}[face]
        X, Y = pos[0] + up[0] * 0.345 * size, pos[1] + up[1] * 0.345 * size
        p_text((X, lv(X) + PAVE, -Y), {'U': 0.0, 'UE': 0.5 * math.pi, 'UW': -0.5 * math.pi}[face], 0.69 * size, PAINT_COLOUR[g], body)
        return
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
            a, u, d = q.x * squeeze, q.y, q.z
            if face == 'E': return (ox + d, oy + a, oz + u)
            if face == 'W': return (ox - d, oy - a, oz + u)
            if face == 'S': return (ox + a, oy - d, oz + u)
            if face == 'N': return (ox - a, oy + d, oz + u)
            if face == 'UE': return (ox + u, oy - a, oz + d)
            if face == 'UW': return (ox - u, oy + a, oz + d)
            return (ox + a, oy + u, oz + d)
        for t in me.loop_triangles:
            tri(g, *[W(me.vertices[i].co) for i in t.vertices])
        bpy.data.objects.remove(ob)
    except Exception as e:
        print('TEXT "%s": skipped (%s)' % (body, e))


# ------------------------------------------------------------------ the measures (engine/airfield.h)
OX, OZ = 1200.0, -450.0
def B(x, z): return (x - OX, -z + OZ)            # game (x, z) -> Blender (X, Y)
PAVE = 0.04                                       # paving's top over the terrace
def lv(X):                                        # the terrace level at X (0 east of game x 1000)
    x = max(X + OX, 100.0)
    return 0.01 * max(0.0, 1000.0 - x)
RWY_Y = -120.0; RWY_HW = 22.5
RWY_X0, RWY_X1 = 180.0 - OX, 1380.0 - OX          # thresholds: -1020 (09), 180 (27)
BLAST = 60.0
FENCE = [(-1096.0, -196.0), (251.0, -196.0), (251.0, 171.0), (-166.0, 171.0), (-166.0, -44.0), (-1096.0, -44.0)]
GATE_Y0, GATE_Y1 = -30.0, -6.0                    # the gate's opening in the east fence (to -6 since the staff lane: 2026-12-07)
ROAD_Y0, ROAD_Y1 = -26.0, -14.0                   # the road in (game z -424 .. -436)
# THE STAFF LANE (2026-12-07; engine/airfield.h kStaffLane* - KEEP IN STEP): a second lane in, north of the road,
# its middle at Y -10 (game z -440), 3.5 m wide; it leaves the road's lane in over a taper (X 300 .. 285), runs past
# a traffic island (the scanner's north leg stands on it) to its own booth and boom at X 238, inside the fence, and
# on over the forecourt into the staff car park. A badge check (a few seconds) for the people who live and work
# here; everybody else (visitors, deliveries, players) goes through the scanner.
STAFF_Y, STAFF_HW = -10.0, 1.75
STAFF_BOOM_X = 238.0
STAFF_TAPER0, STAFF_TAPER1 = 285.0, 300.0
ISLAND_X0, ISLAND_X1, ISLAND_Y0, ISLAND_Y1 = 234.0, 266.0, -13.85, -11.95
HIGHWAY_X = 1534.0 - OX                            # the coast road's centre line at game z -430, and its height over the terrace
HIGHWAY_H = 0.30
CONC, ASPH, PAINT_W, PAINT_Y, PAINT_R = 'a_conc', 'a_asph', 'a_paint_w', 'a_paint_y', 'a_paint_r'
STEEL, METAL, GALV, BLACK, WHITE = 'a_steel', 'a_metal', 'a_galv', 'a_black', 'a_white'
OLIVE, SAND, RED, YEL, GLASS = 'a_olive', 'a_sand', 'a_red', 'a_yellow', 'a_glass'
WALL, CEIL, LIGHT, FLOOR = 'a_wall', 'a_ceiling', 'a_light', 'a_floor'


# ------------------------------------------------------------------ paving
def paving(g, x0, y0, x1, y1, step=20.0, uvscale=None):
    """A paved rectangle at PAVE over the terrace (following its slope west of game x 1000),
    with a 30 cm skirt down its edges into the 40 cm dip under it."""
    nx = max(1, int(math.ceil((x1 - x0) / step)))
    for i in range(nx):
        a, b = x0 + (x1 - x0) * i / nx, x0 + (x1 - x0) * (i + 1) / nx
        quad(g, (a, y0, lv(a) + PAVE), (b, y0, lv(b) + PAVE), (b, y1, lv(b) + PAVE), (a, y1, lv(a) + PAVE))
        for (ya, yb) in ((y0, y0), (y1, y1)):
            pass
        quad(g, (a, y0, lv(a) - 0.3), (b, y0, lv(b) - 0.3), (b, y0, lv(b) + PAVE), (a, y0, lv(a) + PAVE))
        quad(g, (b, y1, lv(b) - 0.3), (a, y1, lv(a) - 0.3), (a, y1, lv(a) + PAVE), (b, y1, lv(b) + PAVE))
    for (xe, sgn) in ((x0, -1), (x1, 1)):
        if sgn < 0: quad(g, (xe, y1, lv(xe) - 0.3), (xe, y0, lv(xe) - 0.3), (xe, y0, lv(xe) + PAVE), (xe, y1, lv(xe) + PAVE))
        else: quad(g, (xe, y0, lv(xe) - 0.3), (xe, y1, lv(xe) - 0.3), (xe, y1, lv(xe) + PAVE), (xe, y0, lv(xe) + PAVE))


def mark(g, x0, y0, x1, y1, lift=0.012, far=None):
    """Paint: a rectangle on the paving (in a paint colour: a stripe of airfield.paint; else triangles). far: the
    metres it is drawn to (paint's `range`; None: by its width - 0.9 m is 1.35 km)."""
    if g in PAINT_COLOUR:
        if far is None: p_rect(x0, -y1, x1, -y0, 0.0, PAINT_COLOUR[g], yfun=lambda x, z: lv(x) + PAVE, knees=(-200.0,))
        else: p_rect(x0, -y1, x1, -y0, 0.0, PAINT_COLOUR[g], yfun=lambda x, z: lv(x) + PAVE, knees=(-200.0,), range=far)
        return
    nx = max(1, int(math.ceil((x1 - x0) / 40.0)))
    for i in range(nx):
        a, b = x0 + (x1 - x0) * i / nx, x0 + (x1 - x0) * (i + 1) / nx
        quad(g, (a, y0, lv(a) + PAVE + lift), (b, y0, lv(b) + PAVE + lift), (b, y1, lv(b) + PAVE + lift), (a, y1, lv(a) + PAVE + lift))


def mark_quad(g, a, b, c, d, lift=0.012):
    """Paint: any four-cornered shape on the paving (corners (X, Y) in order round it)."""
    if g in PAINT_COLOUR:
        p_fill([(p[0], lv(p[0]) + PAVE, -p[1]) for p in (a, b, c, d)], PAINT_COLOUR[g])
        return
    P = [(p[0], p[1], lv(p[0]) + PAVE + lift) for p in (a, b, c, d)]
    n = Vector(P[1]) - Vector(P[0]); m = Vector(P[3]) - Vector(P[0])
    if n.cross(m).z < 0: P = [P[0], P[3], P[2], P[1]]
    quad(g, *P)


def pad(x0, y0, x1, y1):
    """Paved ground a car drives on (the engine: drive_pads_), in pieces of even slope."""
    if x0 < -200.0 < x1:
        PADS.append((x0, y0, -200.0, y1, lv(x0) + PAVE, PAVE)); PADS.append((-200.0, y0, x1, y1, PAVE, PAVE))
    else:
        PADS.append((x0, y0, x1, y1, lv(x0) + PAVE, lv(x1) + PAVE))


RWY_FAR = 2500.0        # m: the draw range of the runway's edge and centre lines (engine/paint.h `range`)


def runway():
    y0, y1 = RWY_Y - RWY_HW, RWY_Y + RWY_HW
    paving(CONC, RWY_X0 - BLAST, y0, RWY_X1 + BLAST, y1, step=15.0)
    pad(RWY_X0 - BLAST, y0, RWY_X1 + BLAST, y1)
    # the concrete's joints: a slab grid 7.5 m across, 5 m along (dark, a hair over the concrete)
    for k in range(1, 6):
        y = y0 + 7.5 * k
        mark('a_joint', RWY_X0 - BLAST, y - 0.025, RWY_X1 + BLAST, y + 0.025, lift=0.004)
    X = RWY_X0 - BLAST + 5.0
    while X < RWY_X1 + BLAST:
        mark('a_joint', X - 0.025, y0, X + 0.025, y1, lift=0.004); X += 5.0
    # rubber where the wheels come down (dark streaks past each aiming point)
    for (xa, xb) in ((RWY_X0 + 250.0, RWY_X0 + 700.0), (RWY_X1 - 700.0, RWY_X1 - 250.0)):
        for k in range(26):
            a = RNG.uniform(xa, xb); L = RNG.uniform(12.0, 60.0); y = RWY_Y + RNG.uniform(-5.0, 5.0); w = RNG.uniform(0.25, 0.7)
            mark('a_rubber', a, y - w * 0.5, min(a + L, xb + 30.0), y + w * 0.5, lift=0.007)
    # edge lines (0.9 m), centre line (30 m of paint, 20 m gap, 0.9 m)
    # (RWY_FAR: the runway's long lines are what an approach reads it by - drawn to 2.5 km, the near range's end; by their
    #  width alone they ended at 1.35 km while the threshold bars and the numbers went on. 2026-12-11)
    for ye in (y0 + 0.6, y1 - 1.5):
        mark(PAINT_W, RWY_X0, ye, RWY_X1, ye + 0.9, far=RWY_FAR)
    X = RWY_X0 + 60.0
    while X + 30.0 < RWY_X1 - 50.0:
        mark(PAINT_W, X, RWY_Y - 0.45, X + 30.0, RWY_Y + 0.45, far=RWY_FAR); X += 50.0
    for (thr, d) in ((RWY_X0, 1.0), (RWY_X1, -1.0)):
        # threshold: a bar across and 12 stripes (1.8 m wide, 30 m long)
        a, b = sorted((thr, thr + d * 1.8))
        mark(PAINT_W, a, y0 + 0.6, b, y1 - 0.6)
        for k in range(12):
            yy = y0 + 2.5 + k * 3.6 + (2.2 if k >= 6 else 0.0)
            a, b = sorted((thr + d * 6.0, thr + d * 36.0))
            mark(PAINT_W, a, yy, b, yy + 1.8)
        # the designation (09 at the west end, 27 at the east), 9 m tall
        text(PAINT_W, '09' if d > 0 else '27', 12.0, (thr + d * 46.0, RWY_Y, lv(thr + d * 46.0) + PAVE + 0.012), 'UE' if d > 0 else 'UW', depth=0.0, squeeze=1.0)
        # aiming point (300 m), touchdown zone (150, 450, 600 m)
        for side in (-1.0, 1.0):
            a, b = sorted((thr + d * 300.0, thr + d * 345.0))
            yy = RWY_Y + side * 9.0
            mark(PAINT_W, a, min(yy, yy + side * 9.0), b, max(yy, yy + side * 9.0))
            for (dist, n) in ((150.0, 3), (450.0, 2), (600.0, 1)):
                for k in range(n):
                    a, b = sorted((thr + d * dist, thr + d * (dist + 22.5)))
                    yy = RWY_Y + side * (6.0 + 3.0 * k)
                    mark(PAINT_W, a, min(yy, yy + side * 1.8), b, max(yy, yy + side * 1.8))
        # the blast pad beyond: yellow chevrons pointing at the threshold
        end = thr - d * BLAST
        for k in range(3):
            xs = thr - d * (8.0 + 17.0 * k)
            for side in (-1.0, 1.0):
                # an arm: from the apex on the centre line back to the pad's edge, 1.8 m wide along x
                a0 = (xs, RWY_Y); a1 = (xs - d * 1.8, RWY_Y)
                b0 = (xs - d * 14.0, RWY_Y + side * (RWY_HW - 1.2)); b1 = (xs - d * 15.8, RWY_Y + side * (RWY_HW - 1.2))
                mark_quad(PAINT_Y, a0, b0, b1, a1)
        # lights: green across the threshold (outward), red at the runway's end (inward)
        for k in range(14):
            yy = y0 + 1.5 + k * (2.0 * RWY_HW - 3.0) / 13.0
            inset_light('a_lamp_g', thr - d * 0.6, yy)
            inset_light('a_lamp_r', thr + d * 0.6, yy)
        # approach lights: a centre row of bars on the blast pad and a crossbar
        for k in range(1, 4):
            xs = thr - d * 15.0 * k
            for j in range(-2, 3): inset_light('a_lamp_w', xs, RWY_Y + j * 1.2)
        for j in range(-6, 7): inset_light('a_lamp_w', thr - d * 30.0, RWY_Y + j * 1.5)
        # PAPI: four boxes on the south side, 300 m in
        for k in range(4):
            px = thr + d * 300.0; py = y0 - 15.0 - k * 9.0
            z = lv(px)
            box(STEEL, (px - 0.4, py - 1.2, z), (px + 0.4, py + 1.2, z + 0.35), col=False)
            box('a_lamp_r' if k < 2 else 'a_lamp_w', (px - d * 0.42 - 0.02, py - 1.0, z + 0.4), (px - d * 0.42 + 0.02, py + 1.0, z + 0.75))
            box(GALV, (px - 0.4, py - 1.25, z + 0.35), (px + 0.4, py + 1.25, z + 0.8))
    # edge lights every 60 m along both edges (elevated, frangible)
    X = RWY_X0
    while X <= RWY_X1 + 0.1:
        for ye in (y0 + 0.3, y1 - 0.3):           # (on the paving: in the grass beside it they were lost)
            edge_light('a_lamp_w' if abs(X - RWY_X1) > 600 or True else 'a_lamp_y', X, ye)
        X += 60.0


def inset_light(g, x, y):
    z = lv(x) + PAVE
    cyl(GALV, (x, y, z), (x, y, z + 0.02), 0.16, 10)
    box(g, (x - 0.05, y - 0.12, z + 0.02), (x + 0.05, y + 0.12, z + 0.045))


def edge_light(g, x, y):
    z = lv(x) + PAVE
    cyl(GALV, (x, y, z), (x, y, z + 0.05), 0.12, 8)
    cyl('a_yellow', (x, y, z + 0.05), (x, y, z + 0.28), 0.025, 6, caps=False)
    cyl(g, (x, y, z + 0.28), (x, y, z + 0.40), 0.085, 8)
    ball(g, (x, y, z + 0.40), 0.085, sz=0.7, seg=8, rings=3)


def taxiways():
    paving(ASPH, 90.0, -97.5, 110.0, 10.0, step=20.0); pad(90.0, -97.5, 110.0, 10.0)
    paving(ASPH, -150.0, -97.5, -130.0, 10.0, step=20.0); pad(-150.0, -97.5, -130.0, 10.0)
    paving(ASPH, -150.0, -10.0, 110.0, 10.0, step=20.0); pad(-150.0, -10.0, 110.0, 10.0)
    paving(CONC, -130.0, 10.0, 100.0, 120.0, step=20.0); pad(-130.0, 10.0, 100.0, 120.0)
    # centre lines (yellow, 15 cm), edge lines (two yellow), hold lines 75 m from the runway's centre
    for xc in (100.0, -140.0):
        mark(PAINT_Y, xc - 0.075, -97.0, xc + 0.075, 0.0)
        for xe in (xc - 9.6, xc + 9.45): mark(PAINT_Y, xe, -97.0, xe + 0.15, -10.0 if True else 0.0)
        yh = RWY_Y + 75.0
        for k in range(2): mark(PAINT_Y, xc - 9.5, yh + k * 0.45, xc + 9.5, yh + k * 0.45 + 0.15)
        for k in range(2):
            x = xc - 9.5
            while x < xc + 9.5:
                mark(PAINT_Y, x, yh + 1.2 + k * 0.45, min(x + 0.9, xc + 9.5), yh + 1.35 + k * 0.45); x += 1.8
        # the runway's own centre-line lead-off: a curve of paint onto the runway
        pts = []
        for k in range(25):
            u = k / 24.0
            pts.append((xc + (-1.0 if xc > 0 else 1.0) * (1.0 - math.cos(u * math.pi / 2)) * 22.0, -97.0 - math.sin(u * math.pi / 2) * 22.0))
        p_polyline([(p[0], lv(p[0]) + PAVE, -p[1]) for p in pts], 0.15, 'yellow')
        hold_sign(xc + 12.5, yh + 0.5)
        taxi_sign(xc - 12.5, yh - 8.0, 'A' if xc > 0 else 'B')
    mark(PAINT_Y, -140.0, -0.075, 100.0, 0.075)
    for ye in (-9.6, 9.45): mark(PAINT_Y, -130.0 if ye > 0 else -150.0, ye, 90.0, ye + 0.15)
    # blue edge lights every 30 m
    for (x0, x1, y) in ((-150.0, 110.0, -9.7),):          # (its north side is the apron's edge: open)
        x = x0
        while x <= x1:
            if y > 0 or min(abs(x - 100.0), abs(x + 140.0)) > 11.0: edge_light('a_lamp_b', x, y)       # (not across a connector's mouth)
            x += 30.0
    for xc in (100.0, -140.0):
        y = -90.0
        while y < -12.0:
            edge_light('a_lamp_b', xc - 9.7, y); edge_light('a_lamp_b', xc + 9.7, y); y += 30.0
    # the apron: stands (a lead-in line and a stop bar each), a no-parking hatch, the name of each stand
    for (k, x) in enumerate((-105.0, -70.0, -35.0, 0.0, 35.0, 70.0)):
        mark(PAINT_Y, x - 0.075, 10.0, x + 0.075, 85.0)
        mark(PAINT_Y, x - 3.0, 85.0, x + 3.0, 85.3)
        text(PAINT_Y, str(k + 1), 2.4, (x, 88.0, PAVE + 0.012), 'U', depth=0.0)
    for k in range(10):
        x = -125.0 + k * 2.5
        mark(PAINT_R, x, 105.0, x + 0.6, 118.0)
    # apron edge: a kerb line and a drain channel at the hangar
    mark('a_joint', -130.0, 119.6, 100.0, 119.9, lift=0.006)


def hold_sign(x, y):
    """A runway holding position sign: red, the designations in white."""
    z = lv(x)
    for dx in (-0.9, 0.9): box(GALV, (x + dx - 0.04, y - 0.04, z), (x + dx + 0.04, y + 0.04, z + 0.45))
    box('a_sign_r', (x - 1.4, y - 0.15, z + 0.45), (x + 1.4, y + 0.15, z + 1.35))
    text(WHITE, '09-27', 0.6, (x, y - 0.16, z + 0.65), 'S', depth=0.01)
    collide((x - 1.4, y - 0.15, z), (x + 1.4, y + 0.15, z + 1.35))


def taxi_sign(x, y, letter):
    z = lv(x)
    for dx in (-0.5, 0.5): box(GALV, (x + dx - 0.04, y - 0.04, z), (x + dx + 0.04, y + 0.04, z + 0.45))
    box(BLACK, (x - 0.8, y - 0.15, z + 0.45), (x + 0.8, y + 0.15, z + 1.35))
    box(YEL, (x - 0.55, y - 0.16, z + 0.55), (x + 0.55, y + 0.16, z + 1.25))
    text(BLACK, letter, 0.6, (x, y - 0.17, z + 0.65), 'S', depth=0.01)
    collide((x - 0.8, y - 0.15, z), (x + 0.8, y + 0.15, z + 1.35))


def windsock(x, y):
    z = lv(x)
    cyl(GALV, (x, y, z), (x, y, z + 6.0), 0.07, 8)
    box(CONC, (x - 0.5, y - 0.5, z - 0.3), (x + 0.5, y + 0.5, z + 0.12))
    cyl(GALV, (x, y, z + 6.0), (x + 0.6, y, z + 6.0), 0.03, 6)
    # the sock: blowing toward the north-west, half full, in five bands
    d = Vector((-0.75, 0.55, -0.22)).normalized()
    p = Vector((x + 0.6, y, z + 6.0))
    for k in range(5):
        r0, r1 = 0.45 - 0.05 * k, 0.4 - 0.05 * k
        cyl('a_orange' if k % 2 == 0 else WHITE, p + d * (0.75 * k), p + d * (0.75 * (k + 1)), r0, 12, caps=False, r1=r1)
        cyl('a_orange' if k % 2 == 0 else WHITE, p + d * (0.75 * (k + 1)), p + d * (0.75 * k), r1 - 0.01, 12, caps=False, r1=r0 - 0.01)
    collide((x - 0.5, y - 0.5, z), (x + 0.5, y + 0.5, z + 6.0))


# ------------------------------------------------------------------ the fence and the gate
def fence():
    H = 2.4
    pts = FENCE + [FENCE[0]]
    for (a, b) in zip(pts[:-1], pts[1:]):
        (xa, ya), (xb, yb) = a, b
        L = math.hypot(xb - xa, yb - ya)
        n = max(1, int(round(L / 3.0)))
        ux, uy = (xb - xa) / L, (yb - ya) / L
        nx, ny = -uy, ux                                   # (the outward side for the outriggers)
        cx, cy = (xa + xb) * 0.5, (ya + yb) * 0.5
        if (cx - (-450.0)) * nx + (cy - (-30.0)) * ny < 0: nx, ny = -nx, -ny
        segs = []
        if abs(xa - 251.0) < 0.1 and abs(xb - 251.0) < 0.1:          # the east side: the gate's opening
            lo, hi = min(ya, yb), max(ya, yb)
            segs = [((251.0, lo), (251.0, GATE_Y0)), ((251.0, GATE_Y1), (251.0, hi))]
        else:
            segs = [(a, b)]
        for (p, q) in segs:
            (xa2, ya2), (xb2, yb2) = p, q
            L2 = math.hypot(xb2 - xa2, yb2 - ya2)
            if L2 < 0.5: continue
            m = max(1, int(round(L2 / 3.0)))
            for i in range(m + 1):
                t = i / m
                x, y = xa2 + (xb2 - xa2) * t, ya2 + (yb2 - ya2) * t
                z = lv(x)
                cyl(GALV, (x, y, z - 0.4), (x, y, z + H), 0.045, 6, caps=False)
                cyl(GALV, (x, y, z + H), (x + nx * 0.45, y + ny * 0.45, z + H + 0.42), 0.022, 5, caps=False)
            # mesh panels: horizontal wires every 25 cm, vertical every 20 cm (thin two-sided strips)
            for k in range(10):
                h = 0.08 + k * 0.25
                za, zb = lv(xa2) + h, lv(xb2) + h
                quad2('a_wire', (xa2, ya2, za), (xb2, yb2, zb), (xb2, yb2, zb + 0.012), (xa2, ya2, za + 0.012))
            nv = int(L2 / 0.2)
            for i in range(nv + 1):
                t = i / max(nv, 1)
                x, y = xa2 + (xb2 - xa2) * t, ya2 + (yb2 - ya2) * t
                z = lv(x)
                quad2('a_wire', (x - ux * 0.006, y - uy * 0.006, z + 0.05), (x + ux * 0.006, y + uy * 0.006, z + 0.05), (x + ux * 0.006, y + uy * 0.006, z + H - 0.05), (x - ux * 0.006, y - uy * 0.006, z + H - 0.05))
            # top rail and three strands of barbed wire on the outriggers
            cyl(GALV, (xa2, ya2, lv(xa2) + H - 0.05), (xb2, yb2, lv(xb2) + H - 0.05), 0.022, 6, caps=False)
            for k in range(3):
                o = 0.15 + 0.15 * k
                cyl('a_wire', (xa2 + nx * o, ya2 + ny * o, lv(xa2) + H + o * 0.93), (xb2 + nx * o, yb2 + ny * o, lv(xb2) + H + o * 0.93), 0.006, 4, caps=False)
            # colliders along the run, 60 m each (a car's obstacles skip boxes longer than 800 m)
            nc = max(1, int(math.ceil(L2 / 60.0)))
            for i in range(nc):
                t0, t1 = i / nc, (i + 1) / nc
                xa3, ya3 = xa2 + (xb2 - xa2) * t0, ya2 + (yb2 - ya2) * t0
                xb3, yb3 = xa2 + (xb2 - xa2) * t1, ya2 + (yb2 - ya2) * t1
                lo = (min(xa3, xb3) - 0.06, min(ya3, yb3) - 0.06, min(lv(xa3), lv(xb3)) - 0.4)
                hi = (max(xa3, xb3) + 0.06, max(ya3, yb3) + 0.06, max(lv(xa3), lv(xb3)) + H + 0.5)
                collide(lo, hi)


def gate():
    """The way in: the road from the coast road, a guard house, barrier arms, sliding gates."""
    # the road: from the gate in to the base's road, out to x 305 (game 1505) on the terrace. The rest -
    # 18 m over the ground as it rises to the coast road, to the junction's own paving (engine/highway.h
    # Junction kMouth: its rounded corners, the stop line, the broken edge line) - is laid by the engine
    # on the ground as it is drawn (vk_engine/airfield.cpp): the coast road's height at the junction is
    # the highway's, not a number here (the first ramp, made here from a guessed height, met it 34 cm low).
    paving(ASPH, 100.0, ROAD_Y0, 305.0, ROAD_Y1, step=20.0); pad(100.0, ROAD_Y0, 305.0, ROAD_Y1)
    # its paint: edge lines, a dashed centre, a stop line at the barrier, the word STOP
    mark(WHITE, 100.0, ROAD_Y0 + 0.3, 305.0, ROAD_Y0 + 0.45); mark(WHITE, 100.0, ROAD_Y1 - 0.45, 210.0, ROAD_Y1 - 0.3)
    # (the north edge line: broken where the staff lane leaves it (the taper), solid beside it to the island; west of
    #  the staff lane's way into the car park the forecourt's own)
    mark(WHITE, 266.0, ROAD_Y1 - 0.45, STAFF_TAPER0 - 3.0, ROAD_Y1 - 0.3)
    x = STAFF_TAPER0 - 1.0
    while x < 305.0:
        mark(WHITE, x, ROAD_Y1 - 0.45, min(x + 2.0, 305.0), ROAD_Y1 - 0.3); x += 4.0
    x = 104.0
    while x < 302.0:
        mark(WHITE, x, -20.08, x + 3.0, -19.92); x += 9.0
    mark(WHITE, 254.0, ROAD_Y0 + 0.5, 254.5, -20.2)
    text(WHITE, 'STOP', 2.0, (258.5, -23.0, PAVE + 0.012), 'UW', depth=0.0)
    mark(WHITE, 244.5, -19.8, 245.0, ROAD_Y1 - 0.5)
    # speed bumps inside
    for xb in (215.0, 150.0):
        box(YEL, (xb - 0.25, ROAD_Y0 + 0.3, PAVE), (xb + 0.25, ROAD_Y1 - 0.3, PAVE + 0.07))
    # the guard house, south of the road inside the fence
    hx0, hx1, hy0, hy1 = 233.0, 245.0, -39.0, -29.0
    hut(hx0, hx1, hy0, hy1)
    # a traffic island between the lanes at the barrier, with the barrier posts
    box(CONC, (240.0, -20.6, 0.0), (252.0, -19.4, 0.18), col=True)
    box(YEL, (240.0, -20.62, 0.18), (252.0, -19.38, 0.2))
    for (py, s) in ((-20.0, -1.0), (-20.0, 1.0)):
        bx = 248.0 if s < 0 else 247.0
        box(WHITE, (bx - 0.25, py - 0.25, 0.2), (bx + 0.25, py + 0.25, 1.2), col=True)
        box(RED, (bx - 0.26, py - 0.26, 0.9), (bx + 0.26, py + 0.26, 1.0))
        # (the arm is a part of its own, hinged on the post 1.05 m up, and it moves: assets/signal/boom_mid.mesh,
        #  vk_engine/gates.cpp - it is 5.4 m long, to where it rests)
        y_end = ROAD_Y0 + 0.4 if s < 0 else ROAD_Y1 - 0.4
        box(BLACK, (bx - 0.07, y_end - 0.3 * s - 0.05, 0.2), (bx + 0.07, y_end - 0.3 * s + 0.05, 1.0))
    # the sliding gates, open, along the fence south and north of the opening
    for (ya, yb) in ((GATE_Y0 - 9.0, GATE_Y0), (GATE_Y1, GATE_Y1 + 9.0)):
        for X in (251.6,):
            for yy in (ya, yb): box(GALV, (X - 0.05, yy - 0.05, 0.0), (X + 0.05, yy + 0.05, 2.3))
            box(GALV, (X - 0.04, ya, 2.2), (X + 0.04, yb, 2.3)); box(GALV, (X - 0.04, ya, 0.12), (X + 0.04, yb, 0.22))
            y = ya
            while y <= yb + 0.01:
                box(GALV, (X - 0.015, y - 0.015, 0.22), (X + 0.015, y + 0.015, 2.2)); y += 0.15
            cyl(BLACK, (X, ya + 0.6, 0.12), (X, ya + 0.6, 0.12), 0.1, 6)
    # gate pillars with the name board and lamps
    for py in (GATE_Y0, GATE_Y1):
        box(CONC, (250.6, py - 0.4, 0.0), (251.4, py + 0.4, 3.0), col=True)
        box(BLACK, (250.55, py - 0.42, 3.0), (251.45, py + 0.42, 3.1))
        cyl(BLACK, (251.0, py, 3.1), (251.0, py, 3.5), 0.12, 8)
        ball('a_lamp_w', (251.0, py, 3.55), 0.16, seg=8, rings=4)
        LIGHTS.append((251.0, py, 3.6))
    box('a_sign_b', (255.0, -34.5, 0.9), (255.2, -31.0, 2.6))
    for yy in (-34.3, -31.2): box(GALV, (255.05, yy - 0.05, 0.0), (255.15, yy + 0.05, 0.9))
    text(WHITE, 'AIR BASE', 0.42, (255.25, -32.75, 2.0), 'E', depth=0.01)
    text(WHITE, 'AUTHORISED', 0.2, (255.25, -32.75, 1.55), 'E', depth=0.01)
    text(WHITE, 'PERSONNEL ONLY', 0.2, (255.25, -32.75, 1.25), 'E', depth=0.01)
    collide((255.0, -34.5, 0.0), (255.2, -31.0, 2.6))
    # a guard's post: sandbags beside the hut
    for k in range(9):
        a = k / 8.0 * math.pi
        x, y = 244.0 + 2.2 * math.cos(a + math.pi * 0.5), -33.0 + 2.2 * math.sin(a + math.pi * 0.5) * 0.0 + (k - 4) * 0.55
        for j in range(3):
            obox(SAND, 247.5, y, 0.0, (-0.28, -0.24, 0.12 + j * 0.2), (0.28, 0.24, 0.3 + j * 0.2))
    collide((247.2, -35.4, 0.0), (247.8, -30.6, 0.7))
    # what the guards stand at
    SPOTS.append(('guard', 248.6, -27.2, PAVE, 0.0, 1.0))
    SPOTS.append(('guard', 246.5, -31.0, 0.0, 1.0, 0.0))
    SPOTS.append(('guard', 239.0, -27.6, PAVE, 1.0, 0.0))
    staff_lane()


def staff_lane():
    """THE STAFF LANE (2026-12-07, the owner: "the entrance to the airfield is causing major traffic jams" - the third
    round: the scanner lets one car in every 14 - 20 s, and its queue ran back into the coast road's junction). A
    second lane in, north of the road: a taper off the lane in, a traffic island between the two lanes (the scanner's
    north leg and masts stand on it), a glazed booth on the island with a guard and a badge reader at the driver's
    window, a boom (the engine's: vk_engine/places/gates.cpp, hinged at the housing here), a canopy with lights over
    booth and lane, its signs and paint. KEEP IN STEP: engine/airfield.h kStaffLane*, home.places airfield_paving."""
    yN, yS = STAFF_Y + STAFF_HW, STAFF_Y - STAFF_HW            # (-8.25, -11.75: the lane's edges)
    PY = yN + 0.75                                              # (the paving's north edge, -7.5: a margin past the line)
    # the paving: asphalt from the forecourt's edge to the taper, the taper a triangle back to the road's edge at X 300
    paving(ASPH, 240.0, ROAD_Y1, STAFF_TAPER0, PY, step=15.0); pad(240.0, ROAD_Y1, STAFF_TAPER1 - 2.0, PY)
    a, b, c = (STAFF_TAPER0, PY), (STAFF_TAPER1, ROAD_Y1), (STAFF_TAPER0, ROAD_Y1)
    tri_up(ASPH, (a[0], a[1], lv(a[0]) + PAVE), (c[0], c[1], lv(c[0]) + PAVE), (b[0], b[1], lv(b[0]) + PAVE))
    quad(ASPH, (b[0], b[1], lv(b[0]) - 0.3), (a[0], a[1], lv(a[0]) - 0.3), (a[0], a[1], lv(a[0]) + PAVE), (b[0], b[1], lv(b[0]) + PAVE))
    # its paint: the north edge line (on along the forecourt to the car park's way in), the taper's edge, a stop line
    # before the boom, STAFF on the lane, arrows
    mark(WHITE, 218.0, yN - 0.15, STAFF_TAPER0, yN)
    import math as _m
    L = _m.hypot(STAFF_TAPER1 - STAFF_TAPER0, PY - ROAD_Y1); ux, uy = (STAFF_TAPER1 - STAFF_TAPER0) / L, (ROAD_Y1 - PY) / L
    p0 = (STAFF_TAPER0, yN); p1 = (STAFF_TAPER1 - 1.5, ROAD_Y1 - 0.3)
    p_line((p0[0], PAVE, -(p0[1] - 0.075)), (p1[0], PAVE, -(p1[1] - 0.075)), 0.15, 'white')
    mark(WHITE, STAFF_BOOM_X + 0.5, yS + 0.1, STAFF_BOOM_X + 0.9, yN - 0.15)
    text(WHITE, 'STAFF', 2.0, (276.0, STAFF_Y, PAVE + 0.012), 'UW', depth=0.0)
    text(WHITE, 'BADGE', 1.4, (258.0, STAFF_Y, PAVE + 0.012), 'UW', depth=0.0)
    for x0 in (280.0, 250.0):
        p_arrow((x0, PAVE, -STAFF_Y), -0.5 * math.pi, 'ahead', 4.0, 'white')      # (pointing west, the way in)
    # the island: a concrete kerb with a yellow top, a nose of black and yellow chevrons toward the traffic
    box(CONC, (ISLAND_X0, ISLAND_Y0, 0.0), (ISLAND_X1, ISLAND_Y1, 0.18), col=True)
    box(YEL, (ISLAND_X0, ISLAND_Y0 - 0.02, 0.18), (ISLAND_X1, ISLAND_Y1 + 0.02, 0.2))
    for k in range(5):                                                  # (black bands across the nose's yellow top)
        x = ISLAND_X1 - 0.4 - 0.8 * k
        box(BLACK, (x - 0.2, ISLAND_Y0 - 0.025, 0.18), (x, ISLAND_Y1 + 0.025, 0.205))
    # (the hatched gore before the nose: two lines closing on it from the lanes' edges)
    nx0 = ISLAND_X1 + 0.5
    p_line((nx0, PAVE, -(ISLAND_Y0 + 0.175)), (nx0 + 7.5, PAVE, -(ISLAND_Y0 - 0.075)), 0.15, 'white')
    p_line((nx0, PAVE, -(ISLAND_Y1 - 0.175)), (nx0 + 7.5, PAVE, -((ISLAND_Y0 + ISLAND_Y1) * 0.5 - 0.025)), 0.15, 'white')
    # bollards with reflectors at the nose
    for (x, y) in ((ISLAND_X1 - 0.4, ISLAND_Y0 + 0.4), (ISLAND_X1 - 0.4, ISLAND_Y1 - 0.4)):
        cyl(YEL, (x, y, 0.18), (x, y, 1.0), 0.08, 10); cyl(BLACK, (x, y, 0.7), (x, y, 0.82), 0.084, 10)
        collide((x - 0.1, y - 0.1, 0.0), (x + 0.1, y + 0.1, 1.0))
    # THE BOOTH: on the island beside where a car stands with its nose at the boom - the guard at its window is level
    # with the driver's. A plinth, a white wall to the sill, glass all round, a flat roof with a lit edge, a desk.
    bx0, bx1, by0, by1, bz = STAFF_BOOM_X + 1.1, STAFF_BOOM_X + 3.9, ISLAND_Y0 + 0.1, ISLAND_Y1 - 0.15, 0.2
    box(CONC, (bx0 - 0.1, by0, 0.0), (bx1 + 0.1, by1, bz))
    box(WHITE, (bx0, by0, bz), (bx1, by1, bz + 0.9))
    box(BLACK, (bx0 - 0.02, by0 - 0.02, bz + 0.9), (bx1 + 0.02, by1 + 0.02, bz + 0.96))
    for (x, y) in ((bx0, by0), (bx1 - 0.08, by0), (bx0, by1 - 0.08), (bx1 - 0.08, by1 - 0.08)):
        box(BLACK, (x, y, bz + 0.96), (x + 0.08, y + 0.08, bz + 2.2))
    gz0, gz1 = bz + 0.96, bz + 2.2
    quad2(GLASS, (bx0 + 0.04, by0 + 0.03, gz0), (bx1 - 0.04, by0 + 0.03, gz0), (bx1 - 0.04, by0 + 0.03, gz1), (bx0 + 0.04, by0 + 0.03, gz1))
    quad2(GLASS, (bx0 + 0.04, by1 - 0.03, gz0), (bx1 - 0.04, by1 - 0.03, gz0), (bx1 - 0.04, by1 - 0.03, gz1), (bx0 + 0.04, by1 - 0.03, gz1))
    quad2(GLASS, (bx0 + 0.04, by0, gz0), (bx0 + 0.04, by1, gz0), (bx0 + 0.04, by1, gz1), (bx0 + 0.04, by0, gz1))
    quad2(GLASS, (bx1 - 0.04, by0, gz0), (bx1 - 0.04, by1, gz0), (bx1 - 0.04, by1, gz1), (bx1 - 0.04, by0, gz1))
    box(STEEL, (bx0 - 0.3, by0 - 0.25, gz1), (bx1 + 0.3, by1 + 0.3, gz1 + 0.22))
    box('a_lamp_w', (bx0 - 0.25, by1 + 0.24, gz1 - 0.02), (bx1 + 0.25, by1 + 0.3, gz1))
    box(BLACK, (bx0 + 0.3, by1 - 0.55, bz), (bx1 - 0.3, by1 - 0.1, bz + 0.85))                 # the desk under the lane's window
    box('a_screen', (bx0 + 0.6, by1 - 0.5, bz + 0.85), (bx0 + 1.1, by1 - 0.45, bz + 1.2))
    LIGHTS_IN.append((0.5 * (bx0 + bx1), 0.5 * (by0 + by1), gz1 - 0.15, 0.5))
    collide((bx0, by0, 0.0), (bx1, by1, gz1 + 0.2))
    # the badge reader: a post at the kerb by the driver's window, its head leaning toward the lane
    rx, ry = STAFF_BOOM_X + 2.1, ISLAND_Y1 - 0.25
    box(GALV, (rx - 0.06, ry - 0.06, 0.18), (rx + 0.06, ry + 0.06, 1.0))
    obox(BLACK, rx, ry, 0.0, (-0.13, -0.08, 1.0), (0.13, 0.12, 1.32))
    box('a_screen', (rx - 0.09, ry + 0.12, 1.08), (rx + 0.09, ry + 0.125, 1.26))
    box('a_lamp_w', (rx - 0.03, ry + 0.12, 1.27), (rx + 0.03, ry + 0.13, 1.3))
    # the boom's housing (the boom itself: assets/signal/boom_staff.mesh, hinged by the engine 0.3 m into the lane
    # from here at 0.95 m - KEEP IN STEP with gates.cpp), and the post its tip rests on beyond the lane's north edge
    hx, hy = STAFF_BOOM_X, ISLAND_Y1 - 0.35
    box(YEL, (hx - 0.22, hy - 0.22, 0.18), (hx + 0.22, hy + 0.22, 1.1), col=True)
    box(BLACK, (hx - 0.24, hy - 0.24, 1.1), (hx + 0.24, hy + 0.24, 1.14))
    cyl(BLACK, (hx, hy, 0.95), (hx, hy + 0.3, 0.95), 0.06, 8)
    cyl(BLACK, (hx, yN + 0.4, 0.0), (hx, yN + 0.4, 0.86), 0.05, 8); collide((hx - 0.07, yN + 0.33, 0.0), (hx + 0.07, yN + 0.47, 0.86))
    # THE CANOPY over booth and lane: four columns (two on the island, two on the north verge), a deck 4.8 m up with a
    # lit underside, the lane's sign on its face to the traffic
    cx0, cx1, cy0, cy1, ch = STAFF_BOOM_X - 1.6, STAFF_BOOM_X + 6.0, ISLAND_Y0 + 0.25, PY + 0.45, 4.8
    for x in (cx0 + 0.3, cx1 - 0.3):
        for y in (cy0 + 0.25, cy1 - 0.15):
            box(GALV, (x - 0.13, y - 0.13, 0.0), (x + 0.13, y + 0.13, ch), col=True)
    box(STEEL, (cx0, cy0, ch), (cx1, cy1, ch + 0.45))
    box(WHITE, (cx0 - 0.02, cy0 - 0.02, ch + 0.32), (cx1 + 0.02, cy1 + 0.02, ch + 0.4))
    for x in (STAFF_BOOM_X + 0.6, STAFF_BOOM_X + 3.8):
        box('a_lamp_w', (x - 0.9, STAFF_Y - 0.35, ch - 0.02), (x + 0.9, STAFF_Y + 0.35, ch))
        LIGHTS.append((x, STAFF_Y, ch - 0.3))
    # its face to the traffic (east): a dark blue band, STAFF ONLY - BADGE; red/green lamps are the boom's
    box('a_sign_b', (cx1 + 0.02, cy0 + 0.2, ch + 0.02), (cx1 + 0.05, cy1 - 0.2, ch + 0.43))
    text(WHITE, 'STAFF  -  BADGE', 0.3, (cx1 + 0.06, 0.5 * (cy0 + cy1), ch + 0.1), 'E', depth=0.01)
    # the sign at the island's nose: which lane is whose
    sx, sy = ISLAND_X1 - 1.2, 0.5 * (ISLAND_Y0 + ISLAND_Y1)
    for yy in (sy - 0.6, sy + 0.6): box(GALV, (sx - 0.05, yy - 0.05, 0.18), (sx + 0.05, yy + 0.05, 2.7))
    box('a_sign_b', (sx + 0.05, sy - 0.85, 1.5), (sx + 0.09, sy + 0.85, 2.65))
    text(WHITE, 'STAFF', 0.26, (sx + 0.1, sy + 0.42, 2.25), 'E', depth=0.008)
    text(WHITE, 'BADGE', 0.18, (sx + 0.1, sy + 0.42, 1.95), 'E', depth=0.008)
    text(WHITE, 'VISITORS', 0.2, (sx + 0.1, sy - 0.42, 2.25), 'E', depth=0.008)
    text(WHITE, 'SCAN', 0.18, (sx + 0.1, sy - 0.42, 1.95), 'E', depth=0.008)
    box(WHITE, (sx + 0.09, sy - 0.02, 1.6), (sx + 0.1, sy + 0.02, 2.55))
    collide((sx - 0.1, sy - 0.9, 0.0), (sx + 0.1, sy + 0.9, 2.7))
    # the guard in the booth (he stood on the old island's north end, by the lane in - now his place is here)
    SPOTS.append(('guard', 0.5 * (bx0 + bx1), 0.5 * (by0 + by1) + 0.15, bz, 0.0, 1.0))


def hut(x0, x1, y0, y1):
    """The guard house: a small concrete room with a window all round, a flat roof, a desk."""
    F = 0.2; H = 2.7
    box(CONC, (x0 - 0.3, y0 - 0.3, -0.3), (x1 + 0.3, y1 + 0.3, F), col=True)
    t = 0.25
    # walls: solid to 1.0, glass to 2.4 (but the door on the north side, x 237 .. 238)
    for (a, b, c, d, side) in ((x0, y0, x1, y0 + t, 'S'), (x0, y1 - t, x1, y1, 'N'), (x0, y0, x0 + t, y1, 'W'), (x1 - t, y0, x1, y1, 'E')):
        if side == 'N':
            box('a_render', (a, c and y1 - t, F), (236.8, y1, F + H), col=True)
            box('a_render', (238.0, y1 - t, F), (x1, y1, F + H), col=True)
            box('a_render', (236.8, y1 - t, F + 2.15), (238.0, y1, F + H))
            put_door('steel', 's', NPC, (236.8, y1 - 0.125, F), 0.0, 1.2, 2.15, 95.0, 1.0, 4.0, 'steel')       # (the door kit's leaf; it opens outward)
            continue
        box('a_render', (a, b, F), (c, d, F + 1.0), col=True)
        box('a_render', (a, b, F + 2.4), (c, d, F + H))
        if side in ('S', 'N'):
            box(GLASS, (a + 0.3, b + 0.1, F + 1.0), (c - 0.3, d - 0.1, F + 2.4)); collide((a, b, F + 1.0), (c, d, F + 2.4))
        else:
            box(GLASS, (a + 0.1, b + 0.3, F + 1.0), (c - 0.1, d - 0.3, F + 2.4)); collide((a, b, F + 1.0), (c, d, F + 2.4))
        for k in range(4):
            if side in ('S', 'N'):
                xx = a + 0.3 + (c - a - 0.6) * k / 3.0; box(BLACK, (xx - 0.04, b, F + 1.0), (xx + 0.04, d, F + 2.4))
            else:
                yy = b + 0.3 + (d - b - 0.6) * k / 3.0; box(BLACK, (a, yy - 0.04, F + 1.0), (c, yy + 0.04, F + 2.4))
    box(CONC, (x0 - 0.6, y0 - 0.6, F + H), (x1 + 0.6, y1 + 0.6, F + H + 0.35), col=True)
    coping(WHITE, x0 - 0.6, y0 - 0.6, x1 + 0.6, y1 + 0.6, F + H + 0.2, F + H + 0.38, 0.02)
    flat('a_floor', x0 + t, y0 + t, x1 - t, y1 - t, F + 0.005)
    flat(CEIL, x1 - t, y0 + t, x0 + t, y1 - t, F + H - 0.005)
    box(LIGHT, (x0 + 4.0, y0 + 4.0, F + H - 0.05), (x0 + 6.0, y0 + 4.6, F + H - 0.005)); LIGHTS_IN.append((x0 + 5.0, y0 + 4.3, F + H - 0.3))
    # inside: a desk along the east window with a monitor and a radio, a chair, a key cabinet
    box('a_desk', (x1 - 1.0, y0 + 1.0, F + 0.72), (x1 - t, y1 - 1.0, F + 0.76), col=True)
    box(STEEL, (x1 - 0.95, y0 + 1.05, F), (x1 - 0.9, y1 - 1.05, F + 0.72))
    monitor(x1 - 0.6, y0 + 3.0, F + 0.76, 0.0)
    box(BLACK, (x1 - 0.7, y0 + 5.5, F + 0.76), (x1 - 0.35, y0 + 6.1, F + 0.98)); box('a_lamp_g', (x1 - 0.71, y0 + 5.6, F + 0.85), (x1 - 0.70, y0 + 5.75, F + 0.9))
    chair(x1 - 1.6, y0 + 3.0, 0.0, F)
    box(OLIVE, (x0 + t, y0 + 1.0, F), (x0 + t + 0.45, y0 + 2.2, F + 1.9), col=True)
    box('a_board', (x0 + t, y1 - 3.0, F + 1.1), (x0 + t + 0.03, y1 - 1.6, F + 1.9))
    SHELTERS.append((x0 - 0.6, y0 - 0.6, x1 + 0.6, y1 + 0.6, F + H))
    NOGRASS.append((x0 - 0.5, y0 - 0.5, x1 + 0.5, y1 + 0.5))
    SEATS.append(('guardseat', x1 - 1.6, y0 + 3.0, F + 0.47, 1.0, 0.0))
    SPOTS.append(('guard', x0 + 2.0, y0 + 2.0, F, 1.0, 0.0))


# ------------------------------------------------------------------ furniture
def chair(x, y, face, z=0.0, g='a_seat'):
    """An office chair: five-star base, a padded seat and back. `face`: the way the sitter looks
    (radians from +X toward +Y)."""
    c, s = math.cos(face), math.sin(face)
    for k in range(5):
        a = face + TAU * k / 5.0
        cyl(BLACK, (x, y, z + 0.06), (x + 0.3 * math.cos(a), y + 0.3 * math.sin(a), z + 0.05), 0.018, 5, caps=False)
    cyl(METAL, (x, y, z + 0.06), (x, y, z + 0.44), 0.025, 6)
    obox(g, x, y, face, (-0.24, -0.24, z + 0.44), (0.24, 0.24, z + 0.52))
    obox(g, x, y, face, (-0.3, -0.23, z + 0.6), (-0.25, 0.23, z + 1.02))


def monitor(x, y, z, face, g='a_screen'):
    c, s = math.cos(face), math.sin(face)
    obox(BLACK, x, y, face, (-0.04, -0.09, z), (0.04, 0.09, z + 0.02))
    obox(BLACK, x, y, face, (-0.02, -0.02, z), (0.02, 0.02, z + 0.3))
    obox(BLACK, x, y, face, (-0.05, -0.3, z + 0.2), (-0.02, 0.3, z + 0.56))
    obox(g, x, y, face, (-0.055, -0.28, z + 0.22), (-0.05, 0.28, z + 0.54))


def sofa(x, y, face, n=3):
    w = 0.75 * n
    obox('a_leather', x, y, face, (-0.45, -w * 0.5 - 0.15, 0.0), (0.45, w * 0.5 + 0.15, 0.42))
    obox('a_leather', x, y, face, (-0.45, -w * 0.5 - 0.15, 0.42), (-0.25, w * 0.5 + 0.15, 0.85))
    for sgn in (-1, 1): obox('a_leather', x, y, face, (-0.45, sgn * (w * 0.5) - 0.15 + (0.15 if sgn < 0 else 0.0), 0.42), (0.4, sgn * (w * 0.5) + (0.0 if sgn < 0 else 0.15) , 0.62))
    for k in range(n):
        yy = -w * 0.5 + 0.375 + 0.75 * k
        obox('a_leather_l', x, y, face, (-0.25, yy - 0.35, 0.42), (0.38, yy + 0.35, 0.5))
        c, s = math.cos(face), math.sin(face)
        px, py = x + 0.05 * c - yy * s, y + 0.05 * s + yy * c
        SEATS.append(('sofa', px, py, 0.5, c, s))
    collide((x - 1.2, y - 1.2, 0.0), (x + 1.2, y + 1.2, 0.5))


def locker_bank(x0, y, n, face_y, z=0.0):
    """A row of steel lockers along X at y, their doors toward face_y (+1 / -1)."""
    d = 0.5
    y0, y1 = (y, y + d) if face_y < 0 else (y - d, y)
    box('a_locker', (x0, y0, z), (x0 + 0.4 * n, y1, z + 1.9), col=True)
    yf = y0 - 0.005 if face_y < 0 else y1 + 0.005
    for k in range(n):
        xa = x0 + 0.4 * k + 0.02
        box('a_locker_d', (xa, min(yf, yf + 0.01 * face_y), z + 0.08), (xa + 0.36, max(yf, yf + 0.01 * face_y), z + 1.85))
        for zz in (z + 1.55, z + 1.6, z + 1.65):
            box(BLACK, (xa + 0.08, min(yf, yf + 0.012 * face_y), zz), (xa + 0.28, max(yf, yf + 0.012 * face_y), zz + 0.02))
        box(METAL, (xa + 0.3, min(yf, yf + 0.02 * face_y), z + 0.95), (xa + 0.33, max(yf, yf + 0.02 * face_y), z + 1.1))
        if RNG.random() < 0.3:      # a helmet on top
            ball('a_helmet', (xa + 0.18, (y0 + y1) * 0.5, z + 1.98), 0.14, sz=0.75, seg=10, rings=4)


def table(x0, y0, x1, y1, z=0.0, h=0.74, top='a_desk'):
    box(top, (x0, y0, z + h - 0.04), (x1, y1, z + h), col=True)
    for (lx, ly) in ((x0 + 0.05, y0 + 0.05), (x1 - 0.05, y0 + 0.05), (x0 + 0.05, y1 - 0.05), (x1 - 0.05, y1 - 0.05)):
        box(STEEL, (lx - 0.025, ly - 0.025, z), (lx + 0.025, ly + 0.025, z + h - 0.04))


# ------------------------------------------------------------------ the hangar
HX0, HX1, HY0, HY1 = -62.0, 18.0, 123.0, 167.0     # an 80 x 44 m arched steel hangar, its doors south toward the apron
HE, HC = 8.0, 19.0                                 # eaves, crown


def arch_z(X):
    """The roof's height over X: a segment of a circle through the eaves and the crown."""
    w = (HX1 - HX0) * 0.5; h = HC - HE
    R = (w * w + h * h) / (2.0 * h)
    xc = (HX0 + HX1) * 0.5
    return HC - R + math.sqrt(max(R * R - (X - xc) ** 2, 0.0))


def hangar():
    F = 0.15
    # the floor slab (sealed concrete), and the apron's concrete runs in under the doors
    box('a_conc_f', (HX0, HY0, -0.3), (HX1, HY1, F - 0.004), col=True)
    flat('a_hfloor', HX0 + 0.3, HY0, HX1 - 0.3, HY1 - 0.25, F)                 # a sealed, glossy floor: the lamps and the aircraft show in it
    NOGRASS.append((HX0 - 1.0, HY0 - 1.0, HX1 + 1.0, HY1 + 1.0))
    box(CONC, (HX0 + 2.0, HY0 - 3.0, -0.3), (HX1 - 2.0, HY0, PAVE + 0.03))           # a ramp under the doors
    # painted bays and safety lines on the floor
    for xc in (-42.0, -2.0):
        for (a, b, c, d) in ((xc - 14.0, HY0 + 4.0, xc - 13.85, HY1 - 6.0), (xc + 13.85, HY0 + 4.0, xc + 14.0, HY1 - 6.0), (xc - 14.0, HY1 - 6.15, xc + 14.0, HY1 - 6.0)):
            box(PAINT_Y, (a, b, F), (c, d, F + 0.006))
        box(PAINT_Y, (xc - 0.08, HY0 + 2.0, F), (xc + 0.08, HY1 - 10.0, F + 0.006))
    # the side walls (cladding over a steel frame), and the arched roof on ribs every 5.5 m
    t = 0.3
    nrib = 8
    for k in range(nrib + 1):
        y = HY0 + (HY1 - HY0) * k / nrib
        prev = None
        for i in range(25):
            X = HX0 + (HX1 - HX0) * i / 24.0
            z = arch_z(X)
            p = (X, y, z - 0.55)
            if prev:
                cyl(STEEL, prev, p, 0.22, 6, caps=False)
            prev = p
        for X in (HX0 + 0.35, HX1 - 0.35):
            box(STEEL, (X - 0.2, y - 0.2, F), (X + 0.2, y + 0.2, HE))
    for X0 in (HX0, HX1 - t):
        if X0 == HX0: box('a_clad', (X0, HY0, F), (X0 + t, HY1, HE), col=True)
        else: solid_but(box, collide, (X0, HY0, F), (X0 + t, HY1, HE), (X0 - 0.1, HY0 + 6.0, F - 0.1), (X0 + t + 0.1, HY0 + 7.2, F + 2.2), g='a_clad')
        # a band of translucent panels near the top
        box('a_panel', (X0 - 0.01, HY0 + 1.0, HE - 1.6), (X0 + t + 0.01, HY1 - 1.0, HE - 0.6))
    # the roof: cladding over the arch, outside; a lining inside
    nseg = 40
    for i in range(nseg):
        Xa, Xb = HX0 + (HX1 - HX0) * i / nseg, HX0 + (HX1 - HX0) * (i + 1) / nseg
        za, zb = arch_z(Xa), arch_z(Xb)
        quad('a_roof', (Xa, HY0 - 0.6, za), (Xb, HY0 - 0.6, zb), (Xb, HY1 + 0.3, zb), (Xa, HY1 + 0.3, za))
        quad(CEIL, (Xa, HY1, za - 0.6), (Xb, HY1, zb - 0.6), (Xb, HY0, zb - 0.6), (Xa, HY0, za - 0.6))
        # roof lights in the ceiling: rows of high-bay lamps
    for X in (-52.0, -32.0, -12.0, 8.0):
        for y in (HY0 + 8.0, HY0 + 22.0, HY0 + 36.0):
            z = arch_z(X) - 2.2
            cyl(BLACK, (X, y, z + 0.6), (X, y, arch_z(X) - 0.6), 0.01, 4, caps=False)
            cyl(METAL, (X, y, z), (X, y, z + 0.6), 0.45, 12, caps=False, r1=0.15)
            cyl(LIGHT, (X, y, z + 0.02), (X, y, z + 0.05), 0.4, 12)
            LIGHTS_IN.append((X, y, z - 0.3))
    # the back (north) wall, following the arch, with a door and a row of windows
    for i in range(nseg):
        Xa, Xb = HX0 + (HX1 - HX0) * i / nseg, HX0 + (HX1 - HX0) * (i + 1) / nseg
        za, zb = arch_z(Xa), arch_z(Xb)
        quad('a_clad', (Xb, HY1, F), (Xa, HY1, F), (Xa, HY1, za), (Xb, HY1, zb))
        quad('a_clad', (Xa, HY1 - 0.25, F), (Xb, HY1 - 0.25, F), (Xb, HY1 - 0.25, zb - 0.6), (Xa, HY1 - 0.25, za - 0.6))
    collide((HX0, HY1 - 0.3, F), (HX1, HY1, HE))
    # the front: an arched header over the door opening (the doors run on a track at HE + 3)
    DH = 11.0                                     # the doors' height
    for i in range(nseg):
        Xa, Xb = HX0 + (HX1 - HX0) * i / nseg, HX0 + (HX1 - HX0) * (i + 1) / nseg
        za, zb = arch_z(Xa), arch_z(Xb)
        if za <= DH + 0.3 and zb <= DH + 0.3: continue
        quad('a_clad', (Xa, HY0, max(DH, F)), (Xb, HY0, max(DH, F)), (Xb, HY0, zb), (Xa, HY0, za))
        quad('a_clad', (Xb, HY0 + 0.25, DH), (Xa, HY0 + 0.25, DH), (Xa, HY0 + 0.25, za - 0.6), (Xb, HY0 + 0.25, zb - 0.6))
    box(STEEL, (HX0, HY0 - 0.5, DH), (HX1, HY0 + 0.3, DH + 0.6))
    text('a_paint_w', 'HANGAR 1', 2.2, ((HX0 + HX1) * 0.5, HY0 - 0.02, DH + 2.0), 'S', depth=0.03)
    # six door leaves, 13.3 m each: three stacked open at each end
    leaf = (HX1 - HX0) / 6.0
    # (2026-12-04: they are doors of the world now - the door kit's `hangar` leaf, src/npc/door.h: each slides on
    #  its own track, the three of a side stack 6 m out past the corner on an outrigger; they stand open at the
    #  start, the key shuts and opens each. 1.6 m/s.)
    OUTR = 6.0
    box(STEEL, (HX0 - OUTR - 1.0, HY0 - 2.0, DH), (HX1 + OUTR + 1.0, HY0 - 0.5, DH + 0.35))          # the tracks' box
    for X in (HX0 - OUTR - 0.8, HX1 + OUTR + 0.8):                                                  # the outriggers' posts
        box(STEEL, (X - 0.2, HY0 - 1.45, F - 0.15), (X + 0.2, HY0 - 1.05, DH)); collide((X - 0.2, HY0 - 1.45, 0.0), (X + 0.2, HY0 - 1.05, DH))
    for k in range(3): box(STEEL, (HX0 - OUTR - 1.0, HY0 - 0.78 - 0.45 * k, F - 0.02), (HX1 + OUTR + 1.0, HY0 - 0.72 - 0.45 * k, F + 0.012))      # the floor rails
    for side in (-1, 1):
        for k in range(3):
            yy = HY0 - 0.75 - 0.45 * k
            run = k * leaf + OUTR
            if side < 0: put_door('hangar', 'l', OPEN | NPC, (HX0 + k * leaf, yy, F - 0.02), 0.0, leaf, DH - F, -run, run / 1.6, 0, '#8d9499')
            else: put_door('hangar', 'l', OPEN | NPC, (HX1 - k * leaf, yy, F - 0.02), 180.0, leaf, DH - F, -run, run / 1.6, 0, '#8d9499')
    # a door in the east wall for people (toward the tower): the door kit's steel leaf, outward
    put_door('steel', 's', NPC, (HX1 - 0.15, HY0 + 6.0, F), 90.0, 1.2, 2.2, -100.0, 1.0, 4.0, 'steel')
    box(BLACK, (HX1 + 0.01, HY0 + 5.9, F + 2.2), (HX1 + 0.08, HY0 + 7.3, F + 2.3))
    SHELTERS.append((HX0, HY0, HX1, HY1, HE))
    # inside: the back wall's workshop - benches, tool chests, a parts rack, oil drums, a compressor
    for k in range(6):
        x = HX0 + 4.0 + k * 12.0
        table(x, HY1 - 1.6, x + 3.0, HY1 - 0.6, F, 0.9, top='a_bench')
        box('a_toolchest', (x + 3.6, HY1 - 1.3, F), (x + 4.6, HY1 - 0.6, F + 1.1), col=True)
        for j in range(5): box(BLACK, (x + 3.62, HY1 - 1.31, F + 0.2 + j * 0.18), (x + 4.58, HY1 - 1.305, F + 0.21 + j * 0.18))
        box('a_pegboard', (x, HY1 - 0.32, F + 1.1), (x + 3.0, HY1 - 0.3, F + 2.2))
        for j in range(8):
            px = x + 0.25 + j * 0.35
            box(METAL, (px - 0.015, HY1 - 0.35, F + 1.4 + (j % 3) * 0.2), (px + 0.015, HY1 - 0.33, F + 1.6 + (j % 3) * 0.2))
    for k in range(4):
        x = HX0 + 2.0; y = HY0 + 6.0 + k * 1.2
        cyl('a_drum' if k % 2 else RED, (x, y, F), (x, y, F + 0.88), 0.29, 12); collide((x - 0.3, y - 0.3, F), (x + 0.3, y + 0.3, F + 0.88))
    box('a_rack', (HX0 + 0.5, HY0 + 14.0, F), (HX0 + 1.6, HY0 + 26.0, F + 3.0), col=True)
    for j in range(4): box(OLIVE, (HX0 + 0.55, HY0 + 14.2, F + 0.3 + j * 0.7), (HX0 + 1.55, HY0 + 25.8, F + 0.34 + j * 0.7))
    for j in range(10):
        box('a_crate', (HX0 + 0.6, HY0 + 14.3 + j * 1.1, F + 0.34 + (j % 4) * 0.7), (HX0 + 1.5, HY0 + 15.2 + j * 1.1, F + 0.84 + (j % 4) * 0.7))
    # work stands beside the jets (yellow steps on wheels), a jack, an engine on its trolley
    for xc in (-42.0, -2.0):
        work_stand(xc + 5.5, HY0 + 20.0)
        work_stand(xc - 6.5, HY0 + 26.0)
        JETS.append((xc, HY0 + 20.0, F, 0.0, -1.0))
        SPOTS.append(('tech', xc + 4.2, HY0 + 19.0, F, -1.0, 0.0))
        SPOTS.append(('tech', xc - 4.0, HY0 + 23.0, F, 1.0, 0.0))
    box(YEL, (-24.0, HY0 + 30.0, F), (-21.0, HY0 + 31.5, F + 0.8), col=True)
    for (wx, wy) in ((-23.8, HY0 + 30.1), (-21.2, HY0 + 30.1), (-23.8, HY0 + 31.4), (-21.2, HY0 + 31.4)): cyl(BLACK, (wx, wy - 0.06, F + 0.12), (wx, wy + 0.06, F + 0.12), 0.12, 8)
    cyl(METAL, (-22.5, HY0 + 30.75, F + 1.1), (-22.5, HY0 + 30.75 + 1.8, F + 1.1), 0.45, 14)
    # the workshop spots and the walk through the hangar
    for k in range(6): SPOTS.append(('tech', HX0 + 5.5 + k * 12.0, HY1 - 2.2, F, 0.0, 1.0))
    NODES.append(('h_door', 0.0, HY0 - 4.0, PAVE)); NODES.append(('h_mid', -22.0, HY0 + 12.0, F)); NODES.append(('h_back', -22.0, HY1 - 4.0, F))
    NODES.append(('h_w', -42.0, HY0 + 12.0, F)); NODES.append(('h_e', -2.0, HY0 + 12.0, F))
    NODES.append(('h_bw', -42.0, HY1 - 4.0, F)); NODES.append(('h_be', -2.0, HY1 - 4.0, F))
    LINKS.extend([('h_door', 'h_e'), ('h_e', 'h_mid'), ('h_mid', 'h_w'), ('h_mid', 'h_back'), ('h_back', 'h_bw'), ('h_back', 'h_be'), ('h_w', 'h_bw'), ('h_e', 'h_be')])
    SPOTS.append(('group', -22.0, HY0 + 8.0, F, 0.0, 1.0)); SPOTS.append(('group', -20.6, HY0 + 8.6, F, -1.0, 0.0)); SPOTS.append(('group', -21.0, HY0 + 7.0, F, -0.5, 1.0))


def hangar_tech():
    """The hangar as a place where aircraft are looked after by machines (2026-11-29): a scanning
    gantry over each bay, lines of light in the floor round the bays, consoles with screens, a
    row of avionics racks with their lamps, a robot arm on a pedestal, a light table with the
    aircraft's picture, power carts with their cables, drones on their charging pads, cable
    trays under the roof."""
    F = 0.15
    for xc in (-42.0, -2.0):
        # lines of light in the floor, inside the painted bay
        for (a, b, c, d) in ((xc - 13.5, HY0 + 4.6, xc - 13.44, HY1 - 6.6), (xc + 13.44, HY0 + 4.6, xc + 13.5, HY1 - 6.6), (xc - 13.5, HY1 - 6.66, xc + 13.5, HY1 - 6.6)):
            box('a_lamp_b', (a, b, F + 0.002), (c, d, F + 0.012))
        # the scanning gantry: two portals over the aircraft, a beam of lamps under each, a
        # scanner head on a carriage, the rails they would run on
        for y in (HY0 + 14.0, HY0 + 27.0):
            for sx in (-1.0, 1.0):
                X = xc + sx * 12.4
                box('a_white', (X - 0.18, y - 0.18, F), (X + 0.18, y + 0.18, F + 6.4)); collide((X - 0.2, y - 0.2, F), (X + 0.2, y + 0.2, F + 6.4))
                box('a_black', (X - 0.26, y - 0.26, F), (X + 0.26, y + 0.26, F + 0.35))
                box('a_lamp_b', (X - 0.19 if sx < 0 else X + 0.17, y - 0.04, F + 0.6), (X - 0.17 if sx < 0 else X + 0.19, y + 0.04, F + 5.8))
            box('a_white', (xc - 12.6, y - 0.22, F + 6.4), (xc + 12.6, y + 0.22, F + 6.85))
            box('a_lamp_w', (xc - 11.8, y - 0.10, F + 6.36), (xc + 11.8, y + 0.10, F + 6.40))
            box('a_black', (xc - 0.7, y - 0.35, F + 5.95), (xc + 0.7, y + 0.35, F + 6.4))            # the scanner head
            box('a_lamp_g', (xc - 0.5, y - 0.02, F + 5.93), (xc + 0.5, y + 0.02, F + 5.95))
            cyl('a_glass', (xc, y, F + 5.7), (xc, y, F + 5.95), 0.16, 12)
            LIGHTS_IN.append((xc, y, F + 5.6))
        for sx in (-1.0, 1.0):
            X = xc + sx * 12.4
            box('a_galv', (X - 0.05, HY0 + 12.0, F), (X + 0.05, HY0 + 29.0, F + 0.03))
        # a console island by the nose: a slanted desk, three screens, a stool
        cx, cy = xc + 8.5, HY0 + 7.0
        box('a_console', (cx - 1.6, cy - 0.45, F), (cx + 1.6, cy + 0.45, F + 0.95), col=True)
        box('a_black', (cx - 1.65, cy - 0.5, F + 0.95), (cx + 1.65, cy + 0.5, F + 1.0))
        box('a_lamp_b', (cx - 1.6, cy - 0.47, F + 0.05), (cx + 1.6, cy - 0.45, F + 0.08))
        for k in (-1, 0, 1):
            box('a_black', (cx + k * 1.05 - 0.48, cy + 0.20, F + 1.05), (cx + k * 1.05 + 0.48, cy + 0.26, F + 1.75))
            box('a_screen' if k else 'a_screen_b', (cx + k * 1.05 - 0.45, cy + 0.19, F + 1.08), (cx + k * 1.05 + 0.45, cy + 0.20, F + 1.72))
            box('a_black', (cx + k * 1.05 - 0.2, cy - 0.3, F + 1.0), (cx + k * 1.05 + 0.2, cy - 0.1, F + 1.02))       # a keyboard
        cyl('a_black', (cx, cy - 1.0, F), (cx, cy - 1.0, F + 0.62), 0.05, 8); cyl('a_seat', (cx, cy - 1.0, F + 0.62), (cx, cy - 1.0, F + 0.70), 0.2, 12)
        SPOTS.append(('tech', cx - 0.9, cy - 0.95, F, 0.0, 1.0))
        # a power cart with its cable to the aircraft
        px, py = xc - 9.0, HY0 + 16.0
        box('a_yellow', (px - 0.7, py - 0.45, F + 0.25), (px + 0.7, py + 0.45, F + 1.05), col=True)
        box('a_black', (px - 0.72, py - 0.47, F + 1.05), (px + 0.72, py + 0.47, F + 1.09))
        box('a_screen', (px - 0.3, py - 0.46, F + 0.7), (px + 0.3, py - 0.45, F + 0.95)); box('a_lamp_g', (px + 0.4, py - 0.46, F + 0.85), (px + 0.5, py - 0.45, F + 0.9))
        for (wx, wy) in ((-0.5, -0.4), (0.5, -0.4), (-0.5, 0.4), (0.5, 0.4)): cyl('a_black', (px + wx, py + wy - 0.04, F + 0.13), (px + wx, py + wy + 0.04, F + 0.13), 0.13, 10)
        prev = (px + 0.7, py, F + 0.5)
        for (qx, qy, qz) in ((px + 1.4, py + 0.3, F + 0.04), (px + 3.5, py + 1.6, F + 0.04), (px + 6.0, py + 2.6, F + 0.04), (px + 7.6, py + 3.6, F + 0.9)):
            cyl('a_black', prev, (qx, qy, qz), 0.03, 6, caps=False); prev = (qx, qy, qz)
    # the avionics racks along the east wall: black cabinets with glass doors and rows of lamps
    for k in range(14):
        y0 = HY0 + 6.0 + k * 1.05
        box('a_black', (HX1 - 1.35, y0, F), (HX1 - 0.4, y0 + 0.95, F + 2.15))
        box('a_glass', (HX1 - 1.37, y0 + 0.06, F + 0.15), (HX1 - 1.35, y0 + 0.89, F + 2.05))
        for r in range(9):
            z = F + 0.3 + r * 0.2
            box('a_metal', (HX1 - 1.352, y0 + 0.1, z), (HX1 - 1.348, y0 + 0.85, z + 0.12))
            for c in range(5):
                if RNG.random() < 0.7:
                    box(RNG.choice(('a_lamp_g', 'a_lamp_g', 'a_lamp_b', 'a_lamp_r')), (HX1 - 1.356, y0 + 0.14 + c * 0.13, z + 0.04), (HX1 - 1.352, y0 + 0.17 + c * 0.13, z + 0.07))
    collide((HX1 - 1.4, HY0 + 6.0, F), (HX1 - 0.4, HY0 + 6.0 + 14 * 1.05, F + 2.15))
    box('a_lamp_b', (HX1 - 1.45, HY0 + 6.0, F + 0.002), (HX1 - 1.40, HY0 + 6.0 + 14 * 1.05, F + 0.012))
    box('a_galv', (HX1 - 1.3, HY0 + 5.5, F + 2.6), (HX1 - 0.5, HY0 + 21.5, F + 2.7))                          # a cable tray over them
    # the robot arm between the bays: a pedestal, three limbs, a wrist with a tool and a lamp
    rx, ry = -22.0, HY0 + 20.0
    cyl('a_black', (rx, ry, F), (rx, ry, F + 0.25), 0.75, 20); cyl('a_orange', (rx, ry, F + 0.25), (rx, ry, F + 1.1), 0.42, 16)
    collide((rx - 0.75, ry - 0.75, F), (rx + 0.75, ry + 0.75, F + 1.1))
    j = [(rx, ry, F + 1.1), (rx - 0.5, ry + 0.2, F + 3.0), (rx - 2.6, ry + 0.5, F + 3.9), (rx - 3.9, ry + 0.6, F + 3.0)]
    for a, b, r in ((j[0], j[1], 0.22), (j[1], j[2], 0.17), (j[2], j[3], 0.12)):
        cyl('a_orange', a, b, r, 12)
    for p, r in ((j[0], 0.30), (j[1], 0.27), (j[2], 0.20), (j[3], 0.14)): ball('a_black', p, r, 1.0, 1.0, 12, 8)
    cyl('a_galv', j[3], (j[3][0] - 0.1, j[3][1], j[3][2] - 0.5), 0.06, 8); box('a_lamp_r', (j[3][0] - 0.14, j[3][1] - 0.03, j[3][2] - 0.56), (j[3][0] - 0.06, j[3][1] + 0.03, j[3][2] - 0.5))
    box('a_lamp_b', (rx - 0.9, ry - 0.9, F + 0.002), (rx + 0.9, ry - 0.86, F + 0.012)); box('a_lamp_b', (rx - 0.9, ry + 0.86, F + 0.002), (rx + 0.9, ry + 0.9, F + 0.012))
    box('a_lamp_b', (rx - 0.9, ry - 0.9, F + 0.002), (rx - 0.86, ry + 0.9, F + 0.012)); box('a_lamp_b', (rx + 0.86, ry - 0.9, F + 0.002), (rx + 0.9, ry + 0.9, F + 0.012))
    # the light table: a round table that shows the aircraft in lines of light
    tx, ty = -22.0, HY0 + 31.0
    cyl('a_console', (tx, ty, F), (tx, ty, F + 0.85), 0.5, 16, r1=0.9); cyl('a_black', (tx, ty, F + 0.85), (tx, ty, F + 0.95), 1.25, 28)
    cyl('a_screen', (tx, ty, F + 0.95), (tx, ty, F + 0.956), 1.15, 28)
    collide((tx - 1.25, ty - 1.25, F), (tx + 1.25, ty + 1.25, F + 0.95))
    for (ax, ay, bx, by) in ((0.0, 0.9, 0.0, -0.8), (-0.85, -0.35, 0.0, 0.25), (0.85, -0.35, 0.0, 0.25), (-0.3, -0.75, 0.0, -0.45), (0.3, -0.75, 0.0, -0.45)):
        cyl('a_screen_b', (tx + ax, ty + ay, F + 1.25), (tx + bx, ty + by, F + 1.25), 0.012, 5)
    for k in range(3): cyl('a_lamp_b', (tx, ty, F + 0.96), (tx, ty, F + 0.962), 0.35 + k * 0.33, 28, caps=False)
    SPOTS.append(('point', tx + 1.7, ty - 0.2, F, -1.0, 0.0)); SPOTS.append(('group', tx - 1.7, ty + 0.4, F, 1.0, 0.0))
    # drones on charging pads by the west wall
    for k in range(4):
        dx, dy = HX0 + 2.2, HY0 + 8.0 + k * 2.2
        box('a_black', (dx - 0.7, dy - 0.7, F), (dx + 0.7, dy + 0.7, F + 0.06)); box('a_lamp_g' if k != 2 else 'a_lamp_r', (dx - 0.7, dy - 0.7, F + 0.06), (dx - 0.6, dy + 0.7, F + 0.07))
        box('a_white', (dx - 0.22, dy - 0.16, F + 0.16), (dx + 0.22, dy + 0.16, F + 0.30))
        for (ox, oy) in ((-0.38, -0.38), (0.38, -0.38), (-0.38, 0.38), (0.38, 0.38)):
            cyl('a_black', (dx, dy, F + 0.24), (dx + ox, dy + oy, F + 0.26), 0.02, 5); cyl('a_black', (dx + ox, dy + oy, F + 0.27), (dx + ox, dy + oy, F + 0.29), 0.2, 12)
            cyl('a_galv', (dx + ox * 0.6, dy + oy * 0.6, F + 0.06), (dx + ox * 0.6, dy + oy * 0.6, F + 0.16), 0.012, 4)
    # services under the roof: two cable trays and a duct along the hall, drops to the gantries
    for X in (-22.0, HX0 + 4.0):
        box('a_galv', (X - 0.3, HY0 + 2.0, HE + 1.0), (X + 0.3, HY1 - 1.0, HE + 1.1))
        for k in range(8): cyl('a_black', (X, HY0 + 4.0 + k * 5.0, HE + 1.1), (X, HY0 + 4.0 + k * 5.0, arch_z(X) - 0.6), 0.02, 4, caps=False)
    cyl('a_galv', (HX1 - 5.0, HY0 + 2.0, HE + 1.6), (HX1 - 5.0, HY1 - 1.0, HE + 1.6), 0.45, 14)
    for k in range(6): box('a_black', (HX1 - 5.3, HY0 + 5.0 + k * 6.5, HE + 1.1), (HX1 - 4.7, HY0 + 5.6 + k * 6.5, HE + 1.16))


def door_leaf(X0, y, w, h):
    box('a_door_h', (X0, y - 0.3, 0.2), (X0 + w, y, h), col=False)
    for k in range(1, 6):
        box(STEEL, (X0, y - 0.32, 0.2 + k * h / 6.0), (X0 + w, y - 0.3, 0.3 + k * h / 6.0))
    box(BLACK, (X0, y - 0.32, 0.15), (X0 + w, y + 0.02, 0.3))


def work_stand(x, y):
    F = 0.15
    box(YEL, (x - 0.8, y - 1.5, F + 1.8), (x + 0.8, y + 1.5, F + 1.9))
    for (dx, dy) in ((-0.75, -1.45), (0.75, -1.45), (-0.75, 1.45), (0.75, 1.45)):
        box(YEL, (x + dx - 0.04, y + dy - 0.04, F + 0.15), (x + dx + 0.04, y + dy + 0.04, F + 2.9))
        cyl(BLACK, (x + dx, y + dy - 0.04, F + 0.08), (x + dx, y + dy + 0.04, F + 0.08), 0.08, 8)
    box(YEL, (x - 0.8, y - 1.5, F + 2.8), (x + 0.8, y - 1.45, F + 2.85)); box(YEL, (x - 0.8, y + 1.45, F + 2.8), (x + 0.8, y + 1.5, F + 2.85))
    for k in range(6):
        z = F + 0.3 * (k + 1)
        box(YEL, (x - 0.8 - 0.3 * (6 - k) * 0.3, y - 0.5, z - 0.03), (x - 0.8 - 0.3 * (5 - k) * 0.3, y + 0.5, z))
    collide((x - 0.8, y - 1.5, F), (x + 0.8, y + 1.5, F + 1.9))


# ------------------------------------------------------------------ the control tower
TX, TY = 123.0, 31.0


def shaft_window(cx, cy, ox, oy, z, w=1.0, h=1.0):
    """A small window in the tower's solid shaft, on the face through (cx, cy) that looks along (ox, oy).
    (2026-12-10: they were panes of glass laid flat on the concrete - pale squares. Now: a dark reveal behind the
    pane, the glass set 5 cm proud of it in a steel frame that stands 10 cm out of the wall, a sill under it.)"""
    tx, ty = -oy, ox                                   # along the wall
    def P(a, o, zz): return (cx + tx * a + ox * o, cy + ty * a + oy * o, zz)
    def bx(g, a0, a1, o0, o1, z0, z1): box(g, P(a0, o0, z0), P(a1, o1, z1))
    hw = 0.5 * w
    bx(BLACK, -hw, hw, -0.04, 0.012, z, z + h)                       # the dark room behind
    bx(GLASS, -hw, hw, 0.05, 0.062, z, z + h)                        # the pane
    for a in (-hw - 0.06, hw): bx(STEEL, a, a + 0.06, -0.02, 0.10, z - 0.06, z + h + 0.06)      # jambs
    bx(STEEL, -hw, hw, -0.02, 0.10, z + h, z + h + 0.06)             # head
    bx(STEEL, -hw - 0.10, hw + 0.10, -0.02, 0.16, z - 0.07, z)       # sill
    bx(STEEL, -0.02, 0.02, 0.04, 0.08, z, z + h)                     # a mullion


def tower():
    F = PAVE
    s = 3.2; H = 15.0
    box(CONC, (TX - s - 1.5, TY - s - 1.5, -0.3), (TX + s + 1.5, TY + s + 1.5, F + 0.15), col=True)
    # (2026-12-04: the door was a panel on the solid shaft. Now: the door kit's steel door, a stair lobby
    #  3.0 x 2.8 m behind it, and the door to the stair up to the cab - locked: controllers only.)
    TZ = F + 0.15
    solid_but(box, collide, (TX - s, TY - s, TZ), (TX + s, TY + s, H), (TX - 1.5, TY - s - 0.1, TZ - 0.1), (TX + 1.5, TY - s + 2.8, TZ + 2.65), g='a_tower')      # (2026-12-10: smooth cast concrete - the board-marked one's relief, lit along the wall by a low sun, read as diagonal streaks)
    door_room(box, collide, (TX - 1.5, TY - s, TZ), (TX + 1.5, TY - s + 2.8, TZ + 2.6), 'S', TX - 0.6, TX + 0.6, dh=2.15, wall='a_render', floor=CONC, ceil=WHITE, t=0.15, lights=LIGHTS_IN, lamp=LIGHT)
    put_door('steel', 's', 0, (TX - 0.6, TY - s + 0.07, TZ), 0.0, 1.2, 2.15, -100.0, 1.0, 4.0, 'steel')
    put_door('steel', 's', LOCKED, (TX + 0.5, TY - s + 2.61, TZ), 180.0, 1.0, 2.08, 95.0, 1.0, 0, 'white', 1)
    text(BLACK, 'TOWER CAB', 0.12, (TX, TY - s + 2.64, TZ + 2.28), 'S', depth=0.01)
    box('a_lamp_r', (TX + 1.15, TY - s + 2.62, TZ + 1.2), (TX + 1.25, TY - s + 2.65, TZ + 1.3))          # (the card reader's red eye)
    for k in range(4):        # small windows up the shaft, south and west
        z = F + 2.5 + k * 3.0
        shaft_window(TX, TY - s, 0.0, -1.0, z)
        shaft_window(TX - s, TY, -1.0, 0.0, z)
    box(CONC, (TX - 1.2, TY - s - 1.5, F), (TX + 1.2, TY - s, F + 0.15))
    # the cab: wider than the shaft, a balcony round it, glass leaning out
    c = 4.6; Z0 = H; Z1 = H + 3.6
    box(CONC, (TX - c - 0.9, TY - c - 0.9, Z0 - 0.3), (TX + c + 0.9, TY + c + 0.9, Z0 + 0.1), col=True)
    for (a, b) in (((TX - c - 0.9, TY - c - 0.9), (TX + c + 0.9, TY - c - 0.8)), ((TX - c - 0.9, TY + c + 0.8), (TX + c + 0.9, TY + c + 0.9)),
                   ((TX - c - 0.9, TY - c - 0.9), (TX - c - 0.8, TY + c + 0.9)), ((TX + c + 0.8, TY - c - 0.9), (TX + c + 0.9, TY + c + 0.9))):
        box(GALV, (a[0], a[1], Z0 + 1.0), (b[0], b[1], Z0 + 1.08))
        box(GALV, (a[0], a[1], Z0 + 0.5), (b[0], b[1], Z0 + 0.54))
    for (px, py) in ((TX - c - 0.85, TY - c - 0.85), (TX + c + 0.85, TY - c - 0.85), (TX - c - 0.85, TY + c + 0.85), (TX + c + 0.85, TY + c + 0.85)):
        box(GALV, (px - 0.04, py - 0.04, Z0 + 0.1), (px + 0.04, py + 0.04, Z0 + 1.08))
    box('a_tower', (TX - c, TY - c, Z0 + 0.1), (TX + c, TY + c, Z0 + 1.0))
    lean = 0.5
    for (p0, p1, o) in (((TX - c, TY - c), (TX + c, TY - c), (0, -1)), ((TX + c, TY - c), (TX + c, TY + c), (1, 0)),
                        ((TX + c, TY + c), (TX - c, TY + c), (0, 1)), ((TX - c, TY + c), (TX - c, TY - c), (-1, 0))):
        a = (p0[0], p0[1], Z0 + 1.0); b = (p1[0], p1[1], Z0 + 1.0)
        a2 = (p0[0] + o[0] * lean, p0[1] + o[1] * lean, Z1); b2 = (p1[0] + o[0] * lean, p1[1] + o[1] * lean, Z1)
        quad2(GLASS, a, b, b2, a2)
        for k in range(5):
            t = k / 4.0
            q0 = (a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, Z0 + 1.0)
            q1 = (a2[0] + (b2[0] - a2[0]) * t, a2[1] + (b2[1] - a2[1]) * t, Z1)
            cyl(BLACK, q0, q1, 0.05, 4, caps=False)
    box(BLACK, (TX - c - lean - 0.3, TY - c - lean - 0.3, Z1), (TX + c + lean + 0.3, TY + c + lean + 0.3, Z1 + 0.6), col=True)
    coping(WHITE, TX - c - lean - 0.3, TY - c - lean - 0.3, TX + c + lean + 0.3, TY + c + lean + 0.3, Z1 + 0.4, Z1 + 0.63, 0.02)
    collide((TX - c, TY - c, Z0), (TX + c, TY + c, Z1))
    # inside the cab: consoles round the windows, screens, two chairs
    flat('a_floor', TX - c, TY - c, TX + c, TY + c, Z0 + 0.11)
    for (x0, y0, x1, y1, face) in ((TX - c + 0.2, TY - c + 0.2, TX + c - 0.2, TY - c + 0.9, math.pi * 0.5), (TX + c - 0.9, TY - c + 1.0, TX + c - 0.2, TY + c - 1.0, math.pi)):
        box('a_console', (x0, y0, Z0 + 0.1), (x1, y1, Z0 + 0.95))
        for k in range(4):
            # (the screens look INTO the cab - they faced the windows)
            if face == math.pi * 0.5: monitor(x0 + 1.0 + k * 2.2, (y0 + y1) * 0.5, Z0 + 0.95, -math.pi * 0.5)
            else: monitor((x0 + x1) * 0.5, y0 + 1.0 + k * 2.0, Z0 + 0.95, 0.0)
    box(LIGHT, (TX - 1.0, TY - 1.0, Z1 - 0.05), (TX + 1.0, TY + 1.0, Z1)); LIGHTS_IN.append((TX, TY, Z1 - 0.4))
    # on the roof: an antenna mast, a radar dish, the rotating beacon (green and white)
    cyl(GALV, (TX + 2.5, TY + 2.5, Z1 + 0.6), (TX + 2.5, TY + 2.5, Z1 + 7.0), 0.06, 6)
    for k in range(4): cyl(GALV, (TX + 2.5, TY + 2.5, Z1 + 2.0 + k * 1.3), (TX + 3.3, TY + 2.5, Z1 + 2.0 + k * 1.3), 0.02, 4)
    ball('a_lamp_r', (TX + 2.5, TY + 2.5, Z1 + 7.1), 0.12, seg=8, rings=4)
    cyl(BLACK, (TX - 2.0, TY - 2.0, Z1 + 0.6), (TX - 2.0, TY - 2.0, Z1 + 1.6), 0.25, 8)
    cyl('a_lamp_g', (TX - 2.0, TY - 2.0, Z1 + 1.6), (TX - 2.0, TY - 2.0, Z1 + 1.95), 0.28, 10)
    cyl(WHITE, (TX + 2.0, TY - 2.5, Z1 + 0.6), (TX + 2.0, TY - 2.5, Z1 + 1.2), 0.1, 6)
    for k in range(10):
        a0, a1 = -0.9 + 1.8 * k / 10.0, -0.9 + 1.8 * (k + 1) / 10.0
        for (b0, b1) in ((-0.5, 0.0), (0.0, 0.5)):
            def P(a, b): return (TX + 2.0 + 0.3 * math.cos(b) * 2.0 * math.sin(a) * 0.9, TY - 2.5 + 1.1 * math.sin(b), Z1 + 1.6 + 0.9 * math.cos(a) * 0.4)
            quad2(WHITE, P(a0, b0), P(a1, b0), P(a1, b1), P(a0, b1))
    SHELTERS.append((TX - c, TY - c, TX + c, TY + c, Z1))
    NOGRASS.append((TX - s - 2.0, TY - s - 2.0, TX + s + 2.0, TY + s + 2.0))
    NODES.append(('tw_door', TX, TY - s - 1.6, F)); LINKS.append(('tw_door', 'fc_w'))
    SPOTS.append(('terrace', TX + 1.5, TY - s - 1.6, F, 0.0, -1.0))


# ------------------------------------------------------------------ the operations building
OX0, OX1, OY0, OY1 = 150.0, 230.0, 41.0, 63.0
CORR0, CORR1 = 50.0, 53.0               # the corridor, east - west
OH = 3.4                                # ceiling height
OF = 0.2                                # floor over the terrace


def ops():
    F = OF; T = 0.3; R = OH + 0.9
    box(CONC, (OX0 - 0.4, OY0 - 0.4, -0.3), (OX1 + 0.4, OY1 + 0.4, F), col=True)
    NOGRASS.append((OX0 - 1.0, OY0 - 3.5, OX1 + 1.0, OY1 + 1.0))
    # the entrance (2026-11-28: a glass front, a wing of a canopy, light - entrance() below)
    # the outer walls: render, a window band 1.0 .. 2.6 (but the doors)
    def wall_x(y, x0, x1, inner, windows=True, doors=()):
        """A wall along X at y (from y - T/2 to y + T/2) with a window band and door openings."""
        cuts = sorted(doors)
        segs = []; xa = x0
        for (d0, d1) in cuts: segs.append((xa, d0, False)); segs.append((d0, d1, True)); xa = d1
        segs.append((xa, x1, False))
        for (a, b, door) in segs:
            if b - a < 0.01: continue
            if door:
                box('a_render', (a, y - T / 2, F + 2.3), (b, y + T / 2, R)); continue
            if windows:
                box('a_render', (a, y - T / 2, F), (b, y + T / 2, F + 1.0), col=True)
                box('a_render', (a, y - T / 2, F + 2.6), (b, y + T / 2, R))
                box(GLASS, (a, y - 0.03, F + 1.0), (b, y + 0.03, F + 2.6)); collide((a, y - T / 2, F + 1.0), (b, y + T / 2, F + 2.6))
                m = max(1, int((b - a) / 1.5))
                for k in range(m + 1):
                    xx = a + (b - a) * k / m
                    box(STEEL, (xx - 0.04, y - T / 2, F + 1.0), (xx + 0.04, y + T / 2, F + 2.6))
                box(STEEL, (a, y - T / 2 - 0.01, F + 0.98), (b, y + T / 2 + 0.01, F + 1.04))
            else:
                box('a_render', (a, y - T / 2, F), (b, y + T / 2, R), col=True)
        # the room side's plaster
        for (a, b, door) in segs:
            if b - a < 0.01: continue
            yy = y + (T / 2 + 0.006) * inner
            if door: box(WALL, (a, min(yy, yy - 0.006 * inner), F + 2.3), (b, max(yy, yy - 0.006 * inner), F + OH)); continue
            if windows:
                box(WALL, (a, min(yy, yy - 0.006 * inner), F), (b, max(yy, yy - 0.006 * inner), F + 1.0))
                box(WALL, (a, min(yy, yy - 0.006 * inner), F + 2.6), (b, max(yy, yy - 0.006 * inner), F + OH))
            else:
                box(WALL, (a, min(yy, yy - 0.006 * inner), F), (b, max(yy, yy - 0.006 * inner), F + OH))
    def wall_y(x, y0, y1, inner, windows=True, doors=()):
        cuts = sorted(doors)
        segs = []; ya = y0
        for (d0, d1) in cuts: segs.append((ya, d0, False)); segs.append((d0, d1, True)); ya = d1
        segs.append((ya, y1, False))
        for (a, b, door) in segs:
            if b - a < 0.01: continue
            if door: box('a_render', (x - T / 2, a, F + 2.3), (x + T / 2, b, R)); continue
            if windows:
                box('a_render', (x - T / 2, a, F), (x + T / 2, b, F + 1.0), col=True)
                box('a_render', (x - T / 2, a, F + 2.6), (x + T / 2, b, R))
                box(GLASS, (x - 0.03, a, F + 1.0), (x + 0.03, b, F + 2.6)); collide((x - T / 2, a, F + 1.0), (x + T / 2, b, F + 2.6))
                m = max(1, int((b - a) / 1.5))
                for k in range(m + 1):
                    yy = a + (b - a) * k / m
                    box(STEEL, (x - T / 2, yy - 0.04, F + 1.0), (x + T / 2, yy + 0.04, F + 2.6))
            else:
                box('a_render', (x - T / 2, a, F), (x + T / 2, b, R), col=True)
        for (a, b, door) in segs:
            if b - a < 0.01: continue
            xx = x + (T / 2 + 0.006) * inner
            lo, hi = min(xx, xx - 0.006 * inner), max(xx, xx - 0.006 * inner)
            if door: box(WALL, (lo, a, F + 2.3), (hi, b, F + OH)); continue
            if windows:
                box(WALL, (lo, a, F), (hi, b, F + 1.0)); box(WALL, (lo, a, F + 2.6), (hi, b, F + OH))
            else: box(WALL, (lo, a, F), (hi, b, F + OH))
    # outside walls (inner side: +1 = toward +Y / +X)
    wall_x(OY0, OX0, 182.0, 1, True)                    # (182 .. 198: the glass front - entrance())
    wall_x(OY0, 198.0, OX1, 1, True)
    wall_x(OY1, OX0, OX1, -1, True, doors=((214.0, 215.4),))
    wall_y(OX0, OY0, OY1, 1, True, doors=((CORR0 + 0.3, CORR1 - 0.3),))
    wall_y(OX1, OY0, OY1, -1, False)
    # inside walls: the corridor's two sides (doors into every room), and the rooms' partitions
    wall_x(CORR0, OX0 + 0.15, OX1 - 0.15, -1, False, doors=((175.0, 176.2), (186.5, 193.5), (205.0, 206.2)))
    wall_x(CORR0, OX0 + 0.15, OX1 - 0.15, 1, False, doors=((175.0, 176.2), (186.5, 193.5), (205.0, 206.2))) if False else None
    wall_x(CORR1, OX0 + 0.15, OX1 - 0.15, 1, False, doors=((168.0, 169.4), (186.0, 187.4), (199.0, 200.2), (214.0, 215.4)))
    for (x, y0, y1) in ((182.0, OY0 + 0.15, CORR0 - 0.15), (198.0, OY0 + 0.15, CORR0 - 0.15), (172.0, CORR1 + 0.15, OY1 - 0.15), (190.0, CORR1 + 0.15, OY1 - 0.15), (210.0, CORR1 + 0.15, OY1 - 0.15)):
        wall_y(x, y0, y1, 1, False)
    # floors and ceilings: carpet in the briefing and the ready room, tiles elsewhere
    flat('a_carpet', OX0 + 0.15, OY0 + 0.15, 182.0, CORR0, F + 0.004)         # ready room
    flat('a_floor', 182.0, OY0 + 0.15, OX1 - 0.15, CORR0, F + 0.004)          # lobby, operations office
    flat('a_floor', OX0 + 0.15, CORR0, OX1 - 0.15, CORR1, F + 0.004)          # corridor
    flat('a_carpet_b', OX0 + 0.15, CORR1, 190.0, OY1 - 0.15, F + 0.004)        # briefing room
    flat('a_floor', 190.0, CORR1, OX1 - 0.15, OY1 - 0.15, F + 0.004)          # lockers, kit store
    quad(CEIL, (OX0, OY1, F + OH), (OX1, OY1, F + OH), (OX1, OY0, F + OH), (OX0, OY0, F + OH))
    box('a_roofdeck', (OX0 - 0.5, OY0 - 0.5, R), (OX1 + 0.5, OY1 + 0.5, R + 0.25), col=True)
    coping(WHITE, OX0 - 0.5, OY0 - 0.5, OX1 + 0.5, OY1 + 0.5, R + 0.05, R + 0.28, 0.05)
    for (x, y) in ((165.0, 58.0), (205.0, 45.0)):         # the plant, under the wing (ops_roof)
        box(METAL, (x - 1.5, y - 1.0, R + 0.25), (x + 1.5, y + 1.0, R + 1.6))
        cyl(BLACK, (x, y, R + 1.6), (x, y, R + 1.7), 0.7, 14)
    ops_roof()
    # ceiling lights: panels in every room, one light each for the shader by day
    for (x0, x1, y0, y1) in ((150.0, 182.0, 41.0, 50.0), (182.0, 198.0, 41.0, 50.0), (198.0, 230.0, 41.0, 50.0), (150.0, 230.0, 50.0, 53.0),
                             (150.0, 172.0, 53.0, 63.0), (172.0, 190.0, 53.0, 63.0), (190.0, 210.0, 53.0, 63.0), (210.0, 230.0, 53.0, 63.0)):
        # (2026-11-29, the owner: "where there is light there must be also physical light. no fake
        #  lights". Every panel is a lamp for the shader now - the fourth value is its strength -
        #  so there are fewer, larger panels: one every 5.3 x 4.5 m.)
        nx, ny = max(1, int((x1 - x0) / 5.3)), max(1, int((y1 - y0) / 4.5))
        for i in range(nx):
            for j in range(ny):
                cx, cy = x0 + (x1 - x0) * (i + 0.5) / nx, y0 + (y1 - y0) * (j + 0.5) / ny
                box(LIGHT, (cx - 0.75, cy - 0.4, F + OH - 0.03), (cx + 0.75, cy + 0.4, F + OH - 0.002))
                LIGHTS_IN.append((cx, cy, F + OH - 0.4, 0.5))
                # (the corridor is 80 m long: a light for the shader every fourth panel, 16 m apart - one
                #  in its middle left both ends dark)
        # (a light for the shader every 9 m or so along a room: one in the middle of the 32 m ready
        #  room and the 32 m operations office left both their ends dark by day)
    SHELTERS.append((OX0, OY0, OX1, OY1, R))
    briefing(); planning(); ready_room(); ops_office(); lockers_room(); kit_store(); lobby(); entrance(); corridor(); interior_details()


def briefing():
    """The briefing room (x 150 .. 190, y 53 .. 63): rows of chairs with writing tablets facing
    the west wall - a projection screen, map boards, a lectern, a weather board."""
    F = OF
    x_wall = OX0 + 0.35
    # the screen and the boards on the west wall
    box('a_screen_b', (x_wall, 55.2, F + 1.0), (x_wall + 0.03, 60.8, F + 3.0))
    box(BLACK, (x_wall, 55.1, F + 0.95), (x_wall + 0.02, 60.9, F + 3.05))
    for (y0, y1, g) in ((53.5, 55.0, 'a_map'), (61.0, 62.6, 'a_map2')):
        box(g, (x_wall, y0, F + 1.0), (x_wall + 0.025, y1, F + 2.6)); box('a_desk', (x_wall, y0 - 0.05, F + 0.95), (x_wall + 0.035, y1 + 0.05, F + 1.0))
    # a big map of the area on the north wall, a weather board and a clock
    box('a_map', (156.0, OY1 - 0.18, F + 1.0), (166.0, OY1 - 0.15, F + 2.8))
    box('a_board', (166.5, OY1 - 0.18, F + 1.2), (171.0, OY1 - 0.15, F + 2.6))
    for k in range(5): box(BLACK, (166.8, OY1 - 0.19, F + 2.3 - k * 0.22), (170.7 - (k % 3), OY1 - 0.185, F + 2.34 - k * 0.22))
    cyl(WHITE, (171.83, 58.0, F + 2.75), (171.78, 58.0, F + 2.75), 0.2, 16); cyl(BLACK, (171.85, 58.0, F + 2.75), (171.83, 58.0, F + 2.75), 0.21, 16)
    # the lectern and a projector on the ceiling
    box('a_desk', (152.0, 53.6, F), (152.7, 54.4, F + 1.1), col=True)
    box(BLACK, (166.0, 57.7, F + OH - 0.4), (166.5, 58.3, F + OH - 0.2)); cyl(BLACK, (166.25, 58.0, F + OH - 0.2), (166.25, 58.0, F + OH), 0.03, 6)
    # five rows of eight seats (two blocks of four, an aisle in the middle), facing west
    for r in range(5):
        x = 157.0 + r * 1.6
        for (k, y) in enumerate((54.3, 55.0, 55.7, 56.4, 59.6, 60.3, 61.0, 61.7)):
            brief_seat(x, y)
            SEATS.append(('brief', x - 0.05, y, F + 0.47, -1.0, 0.0))
    NODES.append(('br_door', 168.7, CORR1 + 0.9, F)); NODES.append(('br_aisle', 165.0, 58.0, F)); NODES.append(('br_front', 154.0, 58.0, F))
    NODES.append(('br_back', 167.5, 58.0, F))
    LINKS.extend([('br_door', 'br_back'), ('br_back', 'br_aisle'), ('br_aisle', 'br_front')])
    for r in range(5):
        x = 157.0 + r * 1.6 - 0.7
        NODES.append(('br_r%d' % r, x, 58.0, F)); LINKS.append(('br_r%d' % r, 'br_aisle'))
    SPOTS.append(('wall', 152.6, 54.0, F, 0.0, 1.0))           # the briefer, at the lectern
    SPOTS.append(('wall', 158.0, OY1 - 1.2, F, 0.0, 1.0)); SPOTS.append(('wall', 161.0, OY1 - 1.2, F, 0.0, 1.0))
    SPOTS.append(('wall', 164.0, OY1 - 1.2, F, 0.0, 1.0))


def planning():
    """The mission planning room (x 172 .. 190, y 53 .. 63): a big map table with chairs round it,
    charts on the walls, a printer, a safe."""
    F = OF
    cx, cy = 181.0, 58.0
    table(cx - 3.0, cy - 1.4, cx + 3.0, cy + 1.4, F, 0.92, top='a_desk')
    box('a_map', (cx - 2.8, cy - 1.2, F + 0.92), (cx + 2.8, cy + 1.2, F + 0.925))
    for k in range(7):                       # pins, rulers, papers on the chart
        box(RNG.choice((RED, 'a_book_b', WHITE)), (cx - 2.4 + k * 0.7, cy - 0.6 + (k % 3) * 0.4, F + 0.925), (cx - 2.3 + k * 0.7, cy - 0.5 + (k % 3) * 0.4, F + 0.945))
    box(WHITE, (cx + 1.2, cy - 1.0, F + 0.925), (cx + 1.5, cy - 0.6, F + 0.93))
    for (x, y, face) in ((cx - 1.8, cy - 2.0, math.pi * 0.5), (cx, cy - 2.0, math.pi * 0.5), (cx + 1.8, cy - 2.0, math.pi * 0.5),
                         (cx - 1.8, cy + 2.0, -math.pi * 0.5), (cx + 1.8, cy + 2.0, -math.pi * 0.5)):
        chair(x, y, face, F)
    for (x, y, fx, fy) in ((cx - 0.9, cy - 1.9, 0.0, 1.0), (cx + 0.9, cy - 1.9, 0.0, 1.0), (cx, cy + 1.9, 0.0, -1.0), (cx - 3.6, cy, 1.0, 0.0), (cx + 3.6, cy + 0.4, -1.0, 0.0)):
        SPOTS.append(('wall', x, y, F, fx, fy))
    # charts on the north wall, a status board on the partition, a printer and a safe
    for k in range(3):
        box('a_map' if k != 1 else 'a_map2', (173.5 + k * 5.2, OY1 - 0.18, F + 1.0), (177.8 + k * 5.2, OY1 - 0.15, F + 2.6))
        box(BLACK, (173.45 + k * 5.2, OY1 - 0.19, F + 0.97), (177.85 + k * 5.2, OY1 - 0.175, F + 1.0))
    box('a_board', (172.17, 54.0, F + 1.1), (172.2, 57.0, F + 2.5))
    box(WHITE, (188.6, 53.6, F), (189.6, 54.4, F + 1.0), col=True); box(BLACK, (188.6, 53.6, F + 1.0), (189.6, 54.4, F + 1.05))
    box('a_rack', (188.9, 61.4, F), (189.7, 62.7, F + 1.3), col=True)
    NODES.append(('pl_door', 186.7, CORR1 + 0.9, F)); NODES.append(('pl_mid', 185.5, 58.0, F))
    LINKS.append(('pl_door', 'pl_mid'))


def brief_seat(x, y):
    F = OF
    box(BLACK, (x - 0.02, y - 0.02, F), (x + 0.02, y + 0.02, F + 0.42))
    box(BLACK, (x - 0.25, y - 0.25, F), (x + 0.25, y + 0.25, F + 0.03))
    box('a_seat', (x - 0.25, y - 0.27, F + 0.42), (x + 0.22, y + 0.27, F + 0.5))
    box('a_seat', (x + 0.2, y - 0.26, F + 0.5), (x + 0.27, y + 0.26, F + 0.98))
    box('a_desk', (x - 0.5, y + 0.18, F + 0.7), (x - 0.05, y + 0.32, F + 0.72))
    collide((x - 0.3, y - 0.3, F), (x + 0.3, y + 0.3, F + 0.5))


def ready_room():
    """The pilots' ready room (x 150 .. 182, y 41 .. 50): sofas round a low table and a TV,
    a coffee bar, a row of lockers, a window to the apron."""
    F = OF
    sofa(160.0, 44.5, math.pi * 0.5, 3)          # facing north (toward +Y): its back to the window
    sofa(156.5, 47.2, 0.0, 2)                    # facing east
    sofa(164.5, 47.8, math.pi, 2)                # facing west
    table(158.8, 46.2, 161.6, 47.6, F, 0.42, top='a_wood')
    for k in range(3):
        box(RNG.choice(('a_book_r', 'a_book_b', WHITE)), (159.0 + k * 0.6, 46.6, F + 0.42), (159.4 + k * 0.6, 46.9, F + 0.44 + 0.02 * k))
    # the television on the corridor wall
    box(BLACK, (157.5, CORR0 - 0.3, F + 1.2), (162.5, CORR0 - 0.2, F + 2.0))
    box('a_screen', (157.6, CORR0 - 0.305, F + 1.25), (162.4, CORR0 - 0.3, F + 1.95))
    # the coffee bar on the east wall, a fridge, a water cooler
    box('a_wood', (178.6, 42.0, F), (181.7, 44.5, F + 0.9), col=True)
    box(WHITE, (178.6, 42.0, F + 0.9), (181.7, 44.5, F + 0.94))
    box(BLACK, (180.6, 42.3, F + 0.94), (181.3, 42.9, F + 1.4)); box('a_lamp_r', (180.59, 42.45, F + 1.2), (180.6, 42.55, F + 1.25))
    for k in range(4): cyl(WHITE, (179.2 + k * 0.18, 43.6, F + 0.94), (179.2 + k * 0.18, 43.6, F + 1.04), 0.04, 8)
    box(WHITE, (180.9, 44.8, F), (181.7, 45.6, F + 1.8), col=True)
    cyl(WHITE, (181.3, 46.3, F), (181.3, 46.3, F + 1.0), 0.18, 10); cyl('a_water', (181.3, 46.3, F + 1.0), (181.3, 46.3, F + 1.45), 0.15, 10)
    # lockers along the corridor wall, west part; a board with the flight schedule
    locker_bank(151.0, CORR0 - 0.2, 14, -1, F)
    box('a_board', (166.0, CORR0 - 0.18, F + 1.1), (172.0, CORR0 - 0.15, F + 2.3))
    for k in range(6):
        box(RNG.choice(('a_book_r', 'a_book_b', 'a_paint_y')), (166.3, CORR0 - 0.19, F + 2.1 - k * 0.17), (166.3 + RNG.uniform(2.0, 5.4), CORR0 - 0.185, F + 2.17 - k * 0.17))
    # a dartboard and a few things on the window sill
    cyl('a_book_r', (152.0, CORR0 - 0.2, F + 1.7), (152.0, CORR0 - 0.15, F + 1.7), 0.22, 16)
    SPOTS.append(('coffee', 178.0, 43.2, F, 1.0, 0.0)); SPOTS.append(('coffee', 178.2, 44.6, F, 1.0, -0.4))
    SPOTS.append(('window', 151.2, 45.0, F, -1.0, 0.0)); SPOTS.append(('window', 152.0, 41.8, F, 0.0, -1.0))
    SPOTS.append(('wall', 169.0, CORR0 - 1.1, F, 0.0, 1.0))
    NODES.append(('rr_door', 175.6, CORR0 - 0.9, F)); NODES.append(('rr_mid', 170.0, 45.5, F)); NODES.append(('rr_w', 154.5, 45.0, F))
    LINKS.extend([('rr_door', 'rr_mid'), ('rr_mid', 'rr_w')])


def ops_office():
    """The operations office (x 198 .. 230, y 41 .. 50): two rows of desks with screens, a radio
    rack, a status board."""
    F = OF
    for r in range(2):
        y = 43.0 + r * 3.4
        for k in range(4):
            x = 201.0 + k * 6.5
            table(x, y, x + 2.8, y + 0.9, F)
            monitor(x + 0.9, y + 0.6, F + 0.74, math.pi * 0.5); monitor(x + 1.9, y + 0.6, F + 0.74, math.pi * 0.5)
            box(BLACK, (x + 1.0, y + 0.1, F + 0.74), (x + 1.8, y + 0.3, F + 0.76))
            chair(x + 1.4, y - 0.55, math.pi * 0.5, F)
            SEATS.append(('desk', x + 1.4, y - 0.55, F + 0.47, 0.0, 1.0, x + 1.4, y + 0.2, F + 0.77))       # (the keyboard: where the hands go)
    box(BLACK, (228.6, 42.0, F), (229.7, 45.0, F + 2.0), col=True)
    for k in range(12):
        box('a_lamp_g' if k % 3 else 'a_lamp_r', (228.59, 42.2 + (k % 6) * 0.45, F + 1.0 + (k // 6) * 0.5), (228.6, 42.3 + (k % 6) * 0.45, F + 1.08 + (k // 6) * 0.5))
    box('a_screen_b', (229.75, 46.0, F + 1.0), (229.8, 49.6, F + 2.8))
    SPOTS.append(('wall', 228.0, 47.8, F, 1.0, 0.0))
    NODES.append(('oo_door', 205.6, CORR0 - 0.9, F)); NODES.append(('oo_mid', 214.0, 45.0, F))
    LINKS.append(('oo_door', 'oo_mid'))


def lockers_room():
    """The locker room (x 190 .. 210, y 53 .. 63): flight suits and helmets, benches."""
    F = OF
    for (y, face) in ((53.5, 1), (62.6, -1)):
        locker_bank(191.0, y if face > 0 else y, 45, face, F) if False else locker_bank(191.0, y, 45 // 2, face, F)
    for k in range(2):
        box('a_wood', (193.0 + k * 8.0, 57.6, F + 0.42), (198.0 + k * 8.0, 58.4, F + 0.47), col=True)
        for dx in (0.2, 4.8): box(STEEL, (193.0 + k * 8.0 + dx - 0.04, 57.9, F), (193.0 + k * 8.0 + dx + 0.04, 58.1, F + 0.42))
        for s in range(4): SEATS.append(('bench', 193.7 + k * 8.0 + s * 1.2, 58.0, F + 0.47, 0.0, 1.0 if s % 2 else -1.0))
    for k in range(6):      # helmets and flight suits on hooks
        x = 191.5 + k * 3.0
        ball('a_helmet', (x, OY1 - 0.4, F + 2.1), 0.15, sz=0.8, seg=10, rings=4)
    NODES.append(('lk_door', 199.6, CORR1 + 0.9, F)); NODES.append(('lk_mid', 199.6, 56.0, F))
    LINKS.append(('lk_door', 'lk_mid'))
    SPOTS.append(('wall', 196.0, 55.8, F, 0.0, -1.0))


def kit_store():
    F = OF
    for k in range(3):
        y = 55.0 + k * 2.8
        box('a_rack', (211.0, y, F), (228.0, y + 0.6, F + 2.2), col=True)
        for j in range(4):
            box(GALV, (211.0, y - 0.01, F + 0.3 + j * 0.55), (228.0, y + 0.61, F + 0.33 + j * 0.55))
            for i in range(10):
                if RNG.random() < 0.7:
                    box(RNG.choice(('a_crate', OLIVE, 'a_book_b')), (211.3 + i * 1.65, y + 0.05, F + 0.33 + j * 0.55), (212.4 + i * 1.65, y + 0.55, F + 0.6 + j * 0.55))


def lobby():
    """The lobby (x 182 .. 198, y 41 .. 50; 2026-11-28 made over): a curved white reception desk
    with a light line along its foot and a ring of light over it, the base's screens on the east
    wall, flags, a row of seats by the glass."""
    F = OF
    # the desk: an arc of white facing the door (centre (193.5, 45.6), 1.5 .. 2.05 m out, the south half)
    cx, cy, r0, r1, n = 193.5, 45.6, 1.5, 2.05, 14
    for k in range(n):
        a0 = math.radians(-160.0 + 140.0 * k / n); a1 = math.radians(-160.0 + 140.0 * (k + 1) / n)
        for (z0, z1, g, rin, rout) in ((F + 0.08, F + 1.02, WHITE, r0, r1 - 0.06), (F + 1.02, F + 1.08, 'a_desk', r0 - 0.05, r1 + 0.02), (F, F + 0.08, 'a_lamp_b', r0, r1 - 0.12)):
            q = [(cx + rr * math.cos(a), cy + rr * math.sin(a)) for (rr, a) in ((rin, a0), (rout, a0), (rout, a1), (rin, a1))]
            quad(g, (q[0][0], q[0][1], z1), (q[1][0], q[1][1], z1), (q[2][0], q[2][1], z1), (q[3][0], q[3][1], z1))          # top
            quad(g, (q[1][0], q[1][1], z0), (q[2][0], q[2][1], z0), (q[2][0], q[2][1], z1), (q[1][0], q[1][1], z1))          # outer face
            quad(g, (q[3][0], q[3][1], z0), (q[0][0], q[0][1], z0), (q[0][0], q[0][1], z1), (q[3][0], q[3][1], z1))          # inner face
        p = [(cx + r * math.cos(a), cy + r * math.sin(a)) for (r, a) in ((r0, a0), (r1, a0), (r1, a1), (r0, a1))]
        collide((min(x for x, _ in p), min(y for _, y in p), F), (max(x for x, _ in p), max(y for _, y in p), F + 1.08))
    monitor(193.0, 45.0, F + 1.08, math.pi * 1.5); chair(193.5, 46.1, -math.pi * 0.5, F)
    SEATS.append(('desk', 193.5, 46.1, F + 0.47, 0.0, -1.0))              # (the receptionist)
    # a ring of light over it
    for k in range(24):
        a0, a1 = k * math.tau / 24, (k + 1) * math.tau / 24
        rr0, rr1 = 2.3, 2.5
        quad(LIGHT, (cx + rr1 * math.cos(a0), cy + rr1 * math.sin(a0), F + OH - 0.02), (cx + rr0 * math.cos(a0), cy + rr0 * math.sin(a0), F + OH - 0.02),
             (cx + rr0 * math.cos(a1), cy + rr0 * math.sin(a1), F + OH - 0.02), (cx + rr1 * math.cos(a1), cy + rr1 * math.sin(a1), F + OH - 0.02))
    # the base's screens on the east wall (facing west), framed in black, a light line under them
    box(BLACK, (197.78, 42.2, F + 1.0), (197.84, 47.8, F + 2.75))
    box('a_screen', (197.74, 42.3, F + 1.08), (197.78, 44.95, F + 2.67))
    box('a_screen_b', (197.74, 45.05, F + 1.08), (197.78, 47.7, F + 2.67))
    box('a_lamp_b', (197.7, 42.2, F + 0.9), (197.8, 47.8, F + 0.94))
    text(BLACK, 'WELCOME', 0.3, (190.0, CORR0 - 0.17, F + 2.4), 'S', depth=0.01)
    for k in range(4):                       # seats by the glass: white shells on a steel bar
        x = 184.0 + k * 0.75
        box(WHITE, (x - 0.3, 42.0, F + 0.44), (x + 0.3, 42.6, F + 0.5))
        box(WHITE, (x - 0.3, 41.9, F + 0.5), (x + 0.3, 42.0, F + 0.95))
        SEATS.append(('wait', x, 42.35, F + 0.47, 0.0, 1.0))
    box(STEEL, (183.6, 42.15, F), (186.7, 42.35, F + 0.42))
    SPOTS.append(('window', 186.0, 42.2, F, 0.0, -1.0))
    for k in range(3):                       # flags in the lobby
        x = 195.0 + k * 0.8
        cyl(GALV, (x, 48.8, F), (x, 48.8, F + 2.5), 0.02, 6)
        quad2(('a_flag_g', 'a_flag_b', 'a_flag_w')[k], (x, 48.8, F + 2.45), (x, 48.8 - 0.01, F + 1.6), (x + 0.02, 48.2, F + 1.65), (x + 0.02, 48.2, F + 2.4))
    SPOTS.append(('wall', 196.6, 45.0, F, 1.0, 0.0))        # (somebody at the screens)
    # the ways through the building: the front door, the corridor, the west door to the apron
    NODES.append(('o_front', 190.0, OY0 - 2.0, 0.0)); NODES.append(('o_lobby', 190.0, 46.0, F)); NODES.append(('o_cx', 190.0, 51.5, F))
    NODES.append(('o_cw', 158.0, 51.5, F)); NODES.append(('o_wdoor', OX0 - 1.2, 51.5, 0.0))
    for (nm, x) in (('o_c175', 175.6), ('o_c170', 168.7), ('o_c186', 186.7), ('o_c199', 199.6), ('o_c205', 205.6), ('o_c214', 214.7)):
        NODES.append((nm, x, 51.5, F))
    LINKS.extend([('o_front', 'o_lobby'), ('o_lobby', 'o_cx'), ('o_cx', 'o_c186'), ('o_c186', 'o_c175'), ('o_c186', 'pl_door'), ('o_c175', 'o_c170'), ('o_c170', 'o_cw'), ('o_cw', 'o_wdoor'),
                  ('o_cx', 'o_c199'), ('o_c199', 'o_c205'), ('o_c205', 'o_c214'),
                  ('o_c175', 'rr_door'), ('o_c170', 'br_door'), ('o_c199', 'lk_door'), ('o_c205', 'oo_door')])


def entrance():
    """THE ENTRANCE (2026-11-28, the owner: "much much nicer and futuristic"): the front between
    x 182 and 198 is glass from the floor to above the ceiling, in slim steel mullions, its doors two
    glass leaves slid open; the doorway is framed by two upright lines of blue light under a white
    header with the name in light; over it all a thin white wing of a canopy, deepest over the door,
    its front edge a curve, blue light lines and down-lights under it; a raised plaza of polished
    concrete with a lit step and two lines of guide lights to the door."""
    F = OF; T = 0.3; R = OH + 0.9; y = OY0
    # the glass front, the transom over the door, the render above
    for (a, b) in ((182.0, 188.5), (191.5, 198.0)):
        box(GLASS, (a, y - 0.03, F), (b, y + 0.03, F + OH + 0.5)); collide((a, y - T / 2, F), (b, y + T / 2, F + OH + 0.5))
        m = max(1, int(round((b - a) / 1.6)))
        for k in range(m + 1):
            xx = a + (b - a) * k / m
            box(STEEL, (xx - 0.03, y - 0.06, F), (xx + 0.03, y + 0.06, F + OH + 0.5))
    box(GLASS, (188.5, y - 0.03, F + 2.75), (191.5, y + 0.03, F + OH + 0.5))
    box('a_render', (182.0, y - T / 2, F + OH + 0.5), (198.0, y + T / 2, R))
    box(STEEL, (182.0, y - 0.06, F - 0.01), (198.0, y + 0.06, F + 0.04))
    # the doors: two automatic glass leaves that slide behind the glass
    put_pair('slide_tall', 'l', AUTO | NPC, (190.0, y + 0.10, F), 0.0, 1.5, 2.72, 1.5, 0.9, 0, 'white')       # (the door kit's leaves: they part for whoever comes)
    # the doorway's frame: two upright lines of light, a white header with the name in light
    for x0 in (188.25, 191.6):
        box('a_lamp_b', (x0, y - 0.32, F), (x0 + 0.15, y - 0.06, F + 2.75))
    box(WHITE, (187.7, y - 0.42, F + 2.75), (192.3, y - 0.02, F + 3.05))
    box('a_lamp_b', (187.75, y - 0.43, F + 2.74), (192.25, y - 0.38, F + 2.77))
    text(LIGHT, 'OPERATIONS', 0.24, (190.0, y - 0.43, F + 2.79), 'S', depth=0.02)
    # the canopy: a wing from x 176 to 204, deepest (6.5 m) over the door, its front a curve,
    # rising a little toward its edge; white over, white under with lines of light
    xs = [176.0 + 28.0 * k / 28 for k in range(29)]
    def depth(x): return 1.6 + 4.9 * (1.0 - ((x - 190.0) / 14.0) ** 2)
    for k in range(28):
        x0, x1 = xs[k], xs[k + 1]
        d0, d1 = depth(x0), depth(x1)
        zb, zt = F + 3.45, F + 3.62
        lift0, lift1 = 0.05 * d0, 0.05 * d1
        A, B_, C, D = (x0, y - 0.02), (x1, y - 0.02), (x1, y - d1), (x0, y - d0)
        quad(WHITE, (A[0], A[1], zt), (D[0], D[1], zt + lift0), (C[0], C[1], zt + lift1), (B_[0], B_[1], zt))                    # top
        quad(WHITE, (A[0], A[1], zb), (B_[0], B_[1], zb), (C[0], C[1], zb + lift1), (D[0], D[1], zb + lift0))                    # under
        quad(WHITE, (D[0], D[1], zb + lift0), (C[0], C[1], zb + lift1), (C[0], C[1], zt + lift1), (D[0], D[1], zt + lift0))     # front edge
        # two lines of blue light under it, following the front
        for (o, wl) in ((0.45, 0.06), (1.4, 0.04)):
            e0, e1 = max(d0 - o, 0.3), max(d1 - o, 0.3)
            quad('a_lamp_b', (x0, y - e0 + wl, zb + 0.05 * e0 - 0.005), (x1, y - e1 + wl, zb + 0.05 * e1 - 0.005), (x1, y - e1, zb + 0.05 * e1 - 0.005), (x0, y - e0, zb + 0.05 * e0 - 0.005))
    for (x, d) in ((184.0, 2.6), (190.0, 3.6), (196.0, 2.6), (187.0, 1.6), (193.0, 1.6)):
        cyl('a_lamp_can', (x, y - d, F + 3.43), (x, y - d, F + 3.45), 0.16, 14)
        LIGHTS.append((x, y - d, F + 3.1))
    # the plaza: polished concrete raised to the floor, a lit step down to the apron, guide lights
    box('a_conc_f', (175.0, y - 7.0, -0.2), (205.0, y, F - 0.01), col=True)
    box('a_conc_f', (175.0, y - 8.0, -0.2), (205.0, y - 7.0, 0.5 * F), col=True)
    box('a_lamp_b', (175.4, y - 7.04, 0.5 * F + 0.02), (204.6, y - 7.0, F - 0.03))
    for k in range(9):
        yy = y - 6.2 + k * 0.7
        for xx in (188.3, 191.7):
            box('a_lamp_w', (xx - 0.06, yy - 0.06, F - 0.012), (xx + 0.06, yy + 0.06, F - 0.004))
    NOGRASS.append((174.0, y - 9.0, 206.0, y))
    SPOTS.append(('terrace', 184.0, y - 4.0, F, 0.0, -1.0)); SPOTS.append(('terrace', 196.5, y - 3.2, F, 0.0, -1.0))


# THE WING (2026-12-10, the owner: "make the roof nice, with fancy architecture"): a doubly curved roof floats over
# the operations building - a wing rising from its north eaves (6 m) to a lifted front over the apron (9 m), its
# eaves waving along the building (crests at both ends and over the entrance), 6 m overhang at the ends, 5.5 m at
# the front, 3 m at the back. Standing-seam metal over, white under, a slim metal fascia (0.25 m at the eaves,
# 0.8 m in the middle), a skylight ribbon along the ridge over the corridor, tapered steel beams under it, a band
# of glass under the eaves all round (the old flat roof is the floor of the space under the wing), four white
# branching steel trees holding the front, down-lights in its soffit.
WX0, WX1, WY0, WY1 = OX0 - 6.0, OX1 + 6.0, OY0 - 5.5, OY1 + 3.0
SKY0, SKY1 = 50.6, 53.4                 # the skylight ribbon (over the corridor)


def wing_t(y): return (WY1 - y) / (WY1 - WY0)        # 0 at the north eaves, 1 at the front


def wing_soffit(x, y):
    t = wing_t(y)
    return 6.0 + 3.0 * t + 1.2 * math.sin(math.pi * t) + 0.6 * math.cos(TAU * (x - 190.0) / 46.0) * (0.4 + 0.6 * abs(2.0 * t - 1.0))


def wing_thick(y): return 0.42 + 0.50 * math.sin(math.pi * wing_t(y))      # (2026-12-10: 0.25 at the eaves - a sheet with no depth from above)


def wing_top(x, y): return wing_soffit(x, y) + wing_thick(y)


def ops_roof():
    R = OH + 0.9
    def nrm(f, x, y, up):
        e = 0.05
        n = Vector((-(f(x + e, y) - f(x - e, y)) / (2 * e), -(f(x, y + e) - f(x, y - e)) / (2 * e), 1.0)).normalized()
        return n if up else -n
    def quad_n(g, P, N):
        tri(g, P[0], P[1], P[2], (N[0], N[1], N[2])); tri(g, P[0], P[2], P[3], (N[0], N[2], N[3]))
    xs = [WX0 + (WX1 - WX0) * i / 40 for i in range(41)]
    ys = [WY0 + (SKY0 - WY0) * j / 12 for j in range(12)] + [SKY0, 0.5 * (SKY0 + SKY1)] + [SKY1 + (WY1 - SKY1) * j / 10 for j in range(11)]
    # the skin over, the soffit under, the skylight's glass between SKY0 and SKY1
    for i in range(40):
        x0, x1 = xs[i], xs[i + 1]
        for j in range(len(ys) - 1):
            y0, y1 = ys[j], ys[j + 1]
            sky = y0 >= SKY0 - 1e-6 and y1 <= SKY1 + 1e-6
            P = [(x0, y0), (x1, y0), (x1, y1), (x0, y1)]
            if sky:
                quad_n(GLASS, [(x, y, wing_top(x, y) - 0.04) for (x, y) in P], [nrm(wing_top, x, y, True) for (x, y) in P])
            else:
                quad_n('a_roof_l', [(x, y, wing_top(x, y)) for (x, y) in P], [nrm(wing_top, x, y, True) for (x, y) in P])      # (light zinc: the hangar's dark steel read as a black roof)
                Q = P[::-1]
                quad_n(WHITE, [(x, y, wing_soffit(x, y)) for (x, y) in Q], [nrm(wing_soffit, x, y, False) for (x, y) in Q])
        # the skylight's kerbs over and its white reveals under, at both edges of the ribbon
        for (y, s) in ((SKY0, 1.0), (SKY1, -1.0)):            # s: the way into the ribbon
            a, b = (x1, x0) if s > 0 else (x0, x1)              # (a, b) faces into the ribbon, (b, a) out of it
            quad(METAL, (a, y, wing_top(a, y) - 0.04), (b, y, wing_top(b, y) - 0.04), (b, y, wing_top(b, y) + 0.06), (a, y, wing_top(a, y) + 0.06))
            quad(METAL, (b, y, wing_top(b, y)), (a, y, wing_top(a, y)), (a, y, wing_top(a, y) + 0.06), (b, y, wing_top(b, y) + 0.06))
            quad(WHITE, (a, y, wing_soffit(a, y)), (b, y, wing_soffit(b, y)), (b, y, wing_top(b, y) - 0.04), (a, y, wing_top(a, y) - 0.04))
    # standing seams along the slope every 2.3 m (fine detail: a_galv), the skylight's glazing bars on the same lines
    for x in xs[1:-1]:
        for j in range(len(ys) - 1):
            y0, y1 = ys[j], ys[j + 1]
            sky = y0 >= SKY0 - 1e-6 and y1 <= SKY1 + 1e-6
            g, base, h, w = (METAL, -0.04, 0.05, 0.04) if sky else (GALV, 0.0, 0.05, 0.025)
            z00, z01 = wing_top(x - w, y0) + base, wing_top(x - w, y1) + base
            z10, z11 = wing_top(x + w, y0) + base, wing_top(x + w, y1) + base
            quad(g, (x - w, y0, z00 + h), (x + w, y0, z10 + h), (x + w, y1, z11 + h), (x - w, y1, z01 + h))
            quad(g, (x - w, y1, z01), (x - w, y0, z00), (x - w, y0, z00 + h), (x - w, y1, z01 + h))
            quad(g, (x + w, y0, z10), (x + w, y1, z11), (x + w, y1, z11 + h), (x + w, y0, z10 + h))
    # the fascia: a slim metal edge all round
    for i in range(40):
        x0, x1 = xs[i], xs[i + 1]
        quad(METAL, (x0, WY0, wing_soffit(x0, WY0)), (x1, WY0, wing_soffit(x1, WY0)), (x1, WY0, wing_top(x1, WY0)), (x0, WY0, wing_top(x0, WY0)))
        quad(METAL, (x1, WY1, wing_soffit(x1, WY1)), (x0, WY1, wing_soffit(x0, WY1)), (x0, WY1, wing_top(x0, WY1)), (x1, WY1, wing_top(x1, WY1)))
    for j in range(len(ys) - 1):
        y0, y1 = ys[j], ys[j + 1]
        quad(METAL, (WX0, y1, wing_soffit(WX0, y1)), (WX0, y0, wing_soffit(WX0, y0)), (WX0, y0, wing_top(WX0, y0)), (WX0, y1, wing_top(WX0, y1)))
        quad(METAL, (WX1, y0, wing_soffit(WX1, y0)), (WX1, y1, wing_soffit(WX1, y1)), (WX1, y1, wing_top(WX1, y1)), (WX1, y0, wing_top(WX1, y0)))
    # THE EDGE (2026-12-10; the owner: "the roof has no edge thickness"): a box-section verge all round - it stands
    # 12 cm out beyond the fascia, hangs 10 cm under the soffit, rises 12 cm over the skin as an upstand 32 cm wide.
    # Seen from above the roof has a rim, from the ground a fascia half a metre and more deep.
    EO, ED, EU, EW = 0.12, 0.10, 0.12, 0.32
    def cl(x, y): return (min(max(x, WX0), WX1), min(max(y, WY0), WY1))
    def facing(g, pts, d):
        a, b, c = Vector(pts[0]), Vector(pts[1]), Vector(pts[2])
        if (b - a).cross(c - a).dot(Vector(d)) < 0: pts = pts[::-1]
        quad(g, *pts)
    def verge(p0, p1, ox, oy):
        def col_(p, o, dz, top):          # a point of the section: o metres out of the edge (negative: in), on the soffit or the skin
            e = cl(p[0], p[1]); q = cl(p[0] + ox * min(o, 0.0), p[1] + oy * min(o, 0.0))
            z = (wing_top(*e) if o > -1e-6 else max(wing_top(*q), wing_top(*e) - 0.02)) if top else wing_soffit(*e)
            return (p[0] + ox * o, p[1] + oy * o, z + dz)
        facing('a_roof_l', [col_(p0, EO, -ED, False), col_(p1, EO, -ED, False), col_(p1, EO, EU, True), col_(p0, EO, EU, True)], (ox, oy, 0))        # the outer face
        o0, o1, i1, i0 = col_(p0, EO, EU, True), col_(p1, EO, EU, True), col_(p1, 0.0, EU, True), col_(p0, 0.0, EU, True)
        j0 = (p0[0] - ox * EW, p0[1] - oy * EW, i0[2]); j1 = (p1[0] - ox * EW, p1[1] - oy * EW, i1[2])
        facing('a_roof_l', [o0, o1, j1, j0], (0, 0, 1))                                                                                        # its top
        facing('a_roof_l', [j0, j1, col_(p1, -EW, 0.0, True), col_(p0, -EW, 0.0, True)], (-ox, -oy, 0))                                         # the upstand's inner face
        facing('a_roof_l', [col_(p0, EO, -ED, False), col_(p1, EO, -ED, False), col_(p1, 0.0, -ED, False), col_(p0, 0.0, -ED, False)], (0, 0, -1))   # under
        facing('a_roof_l', [col_(p0, 0.0, -ED, False), col_(p1, 0.0, -ED, False), col_(p1, 0.0, 0.0, False), col_(p0, 0.0, 0.0, False)], (-ox, -oy, 0))   # its return to the soffit
    for i in range(40):
        a, b = xs[i] - (EO if i == 0 else 0.0), xs[i + 1] + (EO if i == 39 else 0.0)
        verge((a, WY0), (b, WY0), 0.0, -1.0); verge((a, WY1), (b, WY1), 0.0, 1.0)
    for j in range(len(ys) - 1):
        verge((WX0, ys[j]), (WX0, ys[j + 1]), -1.0, 0.0); verge((WX1, ys[j]), (WX1, ys[j + 1]), 1.0, 0.0)
    # tapered steel beams under the soffit every 9.2 m, deepest in the middle
    for i in range(2, 40, 4):
        x = xs[i]; w = 0.12
        for j in range(len(ys) - 1):
            y0, y1 = max(ys[j], WY0 + 0.3), min(ys[j + 1], WY1 - 0.3)
            if y1 <= y0: continue
            d0, d1 = 0.12 + 0.45 * math.sin(math.pi * wing_t(y0)), 0.12 + 0.45 * math.sin(math.pi * wing_t(y1))
            a0, a1, b0, b1 = wing_soffit(x - w, y0), wing_soffit(x - w, y1), wing_soffit(x + w, y0), wing_soffit(x + w, y1)
            quad(STEEL, (x - w, y1, a1 - d1), (x + w, y1, b1 - d1), (x + w, y0, b0 - d0), (x - w, y0, a0 - d0))          # under
            quad(STEEL, (x - w, y0, a0 - d0), (x - w, y0, a0), (x - w, y1, a1), (x - w, y1, a1 - d1))                      # west face
            quad(STEEL, (x + w, y1, b1 - d1), (x + w, y1, b1), (x + w, y0, b0), (x + w, y0, b0 - d0))                      # east face
        for (y, s) in ((WY0 + 0.3, -1.0), (WY1 - 0.3, 1.0)):                                                            # its ends
            d = 0.12 + 0.45 * math.sin(math.pi * wing_t(y))
            a, b = (x - w, x + w) if s < 0 else (x + w, x - w)
            quad(STEEL, (a, y, wing_soffit(a, y) - d), (b, y, wing_soffit(b, y) - d), (b, y, wing_soffit(b, y)), (a, y, wing_soffit(a, y)))
    # glass under the eaves, all round: from the old roof up to the soffit, steel mullions on the roof's grid
    zb = R + 0.25
    def glaze_x(y, s):
        cuts = [OX0] + [x for x in xs if OX0 + 0.3 < x < OX1 - 0.3] + [OX1]
        for k in range(len(cuts) - 1):
            a, b = cuts[k], cuts[k + 1]
            za, zbb = wing_soffit(a, y), wing_soffit(b, y)
            for o in (0.03 * s, -0.03 * s):                                         # its outer face (facing s), its inner face
                p = [(a, y + o, zb), (b, y + o, zb), (b, y + o, zbb), (a, y + o, za)]          # (this order faces -Y)
                quad(GLASS, *p) if (o * s > 0) == (s < 0) else quad(GLASS, *p[::-1])
        for x in cuts:
            z = wing_soffit(x, y)
            box(STEEL, (x - 0.05, y - 0.09, zb), (x + 0.05, y + 0.09, z - 0.01))
        collide((OX0, y - 0.15, zb), (OX1, y + 0.15, min(wing_soffit(x, y) for x in cuts)))
    def glaze_y(x, s):
        cuts = [OY0] + [y for y in ys if OY0 + 0.3 < y < OY1 - 0.3] + [OY1]
        for k in range(len(cuts) - 1):
            a, b = cuts[k], cuts[k + 1]
            za, zbb = wing_soffit(x, a), wing_soffit(x, b)
            for o in (0.03 * s, -0.03 * s):
                p = [(x + o, b, zb), (x + o, a, zb), (x + o, a, za), (x + o, b, zbb)]          # (this order faces -X)
                quad(GLASS, *p) if (o * s > 0) == (s < 0) else quad(GLASS, *p[::-1])
        for y in cuts:
            z = wing_soffit(x, y)
            box(STEEL, (x - 0.09, y - 0.05, zb), (x + 0.09, y + 0.05, z - 0.01))
        collide((x - 0.15, OY0, zb), (x + 0.15, OY1, min(wing_soffit(x, y) for y in cuts)))
    glaze_x(OY0, -1.0); glaze_x(OY1, 1.0); glaze_y(OX0, -1.0); glaze_y(OX1, 1.0)
    # the trees: white steel columns that branch into four arms under the front overhang
    TY_ = OY0 - 3.8
    for x in (156.0, 170.0, 210.0, 224.0):
        box(CONC, (x - 0.6, TY_ - 0.6, -0.3), (x + 0.6, TY_ + 0.6, PAVE + 0.12))
        top = (x, TY_, 4.8)
        cyl(WHITE, (x, TY_, PAVE + 0.12), top, 0.32, 12, caps=False, r1=0.24)
        ball(WHITE, top, 0.26, seg=12, rings=6)
        for (dx, dy) in ((-2.6, -1.6), (2.6, -1.6), (-2.6, 1.6), (2.6, 1.6)):
            ex, ey = x + dx, TY_ + dy
            ez = wing_soffit(ex, ey) - 0.05
            cyl(WHITE, top, (ex, ey, ez), 0.17, 10, caps=False, r1=0.09)
            cyl(STEEL, (ex, ey, ez - 0.02), (ex, ey, ez + 0.06), 0.22, 10)                 # its shoe on the soffit
        collide((x - 0.35, TY_ - 0.35, 0.0), (x + 0.35, TY_ + 0.35, 4.8))
    # down-lights in the soffit (the entrance canopy has its own; the ground under the front is the forecourt's paving)
    for k in range(12):
        x = WX0 + 4.0 + k * 7.6
        if 174.0 < x < 206.0: continue
        y = OY0 - 2.4; z = wing_soffit(x, y)
        cyl('a_lamp_can', (x, y, z - 0.03), (x, y, z + 0.02), 0.2, 12)
        LIGHTS.append((x, y, z - 0.4))
    # it is solid: coarse boxes round the shell, 9.2 x ~6 m each
    for i in range(0, 40, 4):
        for j in range(0, len(ys) - 1, 5):
            jj = min(j + 5, len(ys) - 1)
            pts = [(xs[a], ys[b]) for a in (i, i + 2, i + 4) for b in (j, (j + jj) // 2, jj)]
            collide((xs[i], ys[j], min(wing_soffit(x, y) for (x, y) in pts)), (xs[i + 4], ys[jj], max(wing_top(x, y) for (x, y) in pts)))


def award_poster(i, x, y, z0, face, w=0.8):
    """Award poster i (0..11) on the corridor wall: (x, y) its foot on the wall's face, z0 its lower
    edge, face 'N' (looks +Y) or 'S' (looks -Y). The pictures are the screens sheet's bottom third
    (tools/airfield/award/a00..a11.png, packed by tools/gasstation/make_poster_atlas.ps1: 6 x 2 cells
    of 682.67 x 1024 from row 4096 of 6144); uv = that cell with v + 3 (cube.frag maps it).
    A black frame, a small light bar over it."""
    h = w * 1.5; e = 0.035; off = 0.018
    col, row = i % 6, i // 6
    u0, u1 = (col + 0.006) / 6.0, (col + 0.994) / 6.0
    v0, v1 = 3.0 + (row * 1024 + 4) / 2048.0, 3.0 + ((row + 1) * 1024 - 4) / 2048.0
    s = 1.0 if face == 'N' else -1.0
    box(BLACK, (x - w / 2 - e, min(y, y + 0.014 * s), z0 - e), (x + w / 2 + e, max(y, y + 0.014 * s), z0 + h + e))
    box(LIGHT, (x - w / 2, min(y, y + 0.09 * s), z0 + h + 0.14), (x + w / 2, max(y, y + 0.09 * s), z0 + h + 0.17))
    if face == 'N':
        a, b, c, d = (x + w / 2, y + off, z0), (x - w / 2, y + off, z0), (x - w / 2, y + off, z0 + h), (x + w / 2, y + off, z0 + h)
    else:
        a, b, c, d = (x - w / 2, y - off, z0), (x + w / 2, y - off, z0), (x + w / 2, y - off, z0 + h), (x - w / 2, y - off, z0 + h)
    a, b, c, d = Vector(a), Vector(b), Vector(c), Vector(d)
    n = (b - a).cross(d - a).normalized()
    uv = [(u0, v1), (u1, v1), (u1, v0), (u0, v0)]
    G.setdefault('a_poster', []).extend([(a, n, uv[0]), (b, n, uv[1]), (c, n, uv[2]), (a, n, uv[0]), (c, n, uv[2]), (d, n, uv[3])])


def corridor():
    """The corridor (x 150 .. 230, y 50 .. 53; 2026-11-28): lines of light along both edges of the
    ceiling, and twelve award posters of the base's people between the doors - somebody stops now
    and then to look at one."""
    F = OF
    for (y0, y1) in ((CORR0 + 0.15, CORR0 + 0.21), (CORR1 - 0.21, CORR1 - 0.15)):
        box(LIGHT, (150.3, y0, F + OH - 0.10), (229.7, y1, F + OH - 0.05))
        for k in range(8): LIGHTS_IN.append((155.0 + k * 10.0, (y0 + y1) * 0.5 + (0.25 if y0 < CORR0 + 1.0 else -0.25), F + OH - 0.3, 0.12))
    # the corridor's own faces of its two walls: white panels (they were the outside's board-marked
    # concrete), a dark skirting and a low line of blue light - all of it round the doors
    for (y, s, doors) in ((CORR0 + 0.15, 1.0, ((175.0, 176.2), (186.5, 193.5), (205.0, 206.2))),
                          (CORR1 - 0.15, -1.0, ((168.0, 169.4), (186.0, 187.4), (199.0, 200.2), (214.0, 215.4)))):
        y0, y1 = sorted((y, y + 0.008 * s)); k0, k1 = sorted((y, y + 0.02 * s)); l0, l1 = sorted((y + 0.02 * s, y + 0.03 * s))
        xa = OX0 + 0.15
        for (d0, d1) in list(doors) + [(OX1 - 0.15, OX1 - 0.15)]:
            if d0 - xa > 0.01:
                box(WALL, (xa, y0, F), (d0, y1, F + OH))
                box(BLACK, (xa, k0, F), (d0, k1, F + 0.10))
                box('a_lamp_b', (xa, l0, F + 0.10), (d0, l1, F + 0.13))
            if d1 > d0:
                box(WALL, (d0, y0, F + 2.3), (d1, y1, F + OH))
            xa = d1
    zp = F + 1.15
    for (k, x) in enumerate((160.0, 166.5, 180.5, 199.0, 212.0, 222.0)):
        award_poster(k, x, CORR0 + 0.15, zp, 'N')
    for (k, x) in enumerate((158.0, 164.0, 176.0, 193.0, 207.0, 222.0)):
        award_poster(6 + k, x, CORR1 - 0.15, zp, 'S')
    for (x, y, fy) in ((166.5, CORR0 + 1.0, -1.0), (199.0, CORR0 + 1.0, -1.0), (176.0, CORR1 - 1.0, 1.0), (207.0, CORR1 - 1.0, 1.0)):
        SPOTS.append(('wall', x, y, F, 0.0, fy))


# ------------------------------------------------------------------ what a lived-in building has (2026-11-29)
def plant(x, y, z, h=1.5):
    """A terracotta pot and its soil. The plant is the game's (src/engine/garden.h): written to airfield.col as a pot line."""
    cyl('a_pot', (x, y, z), (x, y, z + 0.42), 0.20, 14, r1=0.26)
    cyl('a_black', (x, y, z + 0.40), (x, y, z + 0.425), 0.24, 14)
    POTS.append(('any', x, y, z + 0.425, 0.24, True))
    for k in range(9 * 6): RNG.random()      # (the draws the old leaf clumps took: what follows stays where it was)


def door_set(d0, d1, y, s, z):
    """A door in a wall along X at y: a frame in the opening and the leaf standing open into the
    room (s: +1 the room lies toward +Y), a green exit sign over it on the corridor side."""
    T = 0.3
    for (a, b) in ((d0, d0 + 0.05), (d1 - 0.05, d1)):
        box('a_desk', (a, y - T / 2 - 0.02, z), (b, y + T / 2 + 0.02, z + 2.3))
    box('a_desk', (d0, y - T / 2 - 0.02, z + 2.25), (d1, y + T / 2 + 0.02, z + 2.3))
    w = d1 - d0 - 0.12
    # (2026-11-29, the owner: "some doors are half closed". The leaf stood square into the room,
    #  across the way in: now it is swung right back, flat on the room's wall beside the opening.)
    # (2026-12-04: the leaf is the door kit's - a door of the world; it stands open, swung back on the room's
    #  wall as before, and the key shuts it.)
    put_door('office', 's', OPEN | NPC, (d0 + 0.06, y + s * (T / 2 - 0.02), z + 0.01), 0.0, w, 2.23, s * 174.0, 1.2, 0, 'white')
    e0, e1 = sorted((y - s * (T / 2 + 0.03), y - s * (T / 2 + 0.06)))
    box('a_exit', ((d0 + d1) * 0.5 - 0.22, e0, z + 2.42), ((d0 + d1) * 0.5 + 0.22, e1, z + 2.58))


def radiator(x0, x1, y, s, z):
    """A panel radiator on a wall along X (s: +1 it stands out toward +Y)."""
    y0, y1 = sorted((y, y + s * 0.10))
    box('a_white', (x0, y0, z + 0.14), (x1, y1, z + 0.70))
    r0, r1 = sorted((y + s * 0.10, y + s * 0.115))
    for k in range(int((x1 - x0) / 0.08)):
        xx = x0 + 0.04 + k * 0.08
        box('a_white', (xx - 0.012, r0, z + 0.17), (xx + 0.012, r1, z + 0.67))
    for xx in (x0 + 0.08, x1 - 0.08): cyl('a_galv', (xx, y + s * 0.05, z), (xx, y + s * 0.05, z + 0.14), 0.012, 6)


def notice_board(x, y, s, z, w=1.6):
    """A cork board with papers pinned to it on a wall along X."""
    y0, y1 = sorted((y, y + s * 0.03)); p0, p1 = sorted((y + s * 0.03, y + s * 0.036))
    box('a_wood', (x - w / 2 - 0.04, y0, z + 1.06), (x + w / 2 + 0.04, y1, z + 2.14))
    c0, c1 = sorted((y, y + s * 0.032))
    box('a_cork', (x - w / 2, c0, z + 1.10), (x + w / 2, c1, z + 2.10))
    for k in range(9):
        px = x - w / 2 + 0.08 + RNG.uniform(0.0, w - 0.40); pz = z + 1.16 + RNG.uniform(0.0, 0.60)
        pw, ph = RNG.choice(((0.21, 0.30), (0.30, 0.21), (0.15, 0.21)))
        box(RNG.choice((WHITE, WHITE, WHITE, 'a_paint_y', 'a_board')), (px, p0, pz), (px + pw, p1, pz + ph))
        n0, n1 = sorted((y + s * 0.036, y + s * 0.046))
        box('a_red', (px + pw / 2 - 0.008, n0, pz + ph - 0.03), (px + pw / 2 + 0.008, n1, pz + ph - 0.014))


def extinguisher(x, y, s, z):
    yy = y + s * 0.10
    cyl('a_red', (x, yy, z + 0.55), (x, yy, z + 1.02), 0.07, 12)
    cyl('a_black', (x, yy, z + 1.02), (x, yy, z + 1.10), 0.03, 8)
    b0, b1 = sorted((yy, yy + s * 0.10))
    box('a_black', (x - 0.02, b0, z + 1.08), (x + 0.02, b1, z + 1.11))
    p0, p1 = sorted((y, y + s * 0.006)); q0, q1 = sorted((y, y + s * 0.008))
    box('a_sign_r', (x - 0.10, p0, z + 1.35), (x + 0.10, p1, z + 1.60)); box(WHITE, (x - 0.06, q0, z + 1.42), (x + 0.06, q1, z + 1.46))


def vending(x, y, s, z):
    """A drinks machine against a wall along X: a lit front, a dark body, the tray, cans."""
    y0, y1 = sorted((y, y + s * 0.78))
    box('a_sign_b', (x - 0.48, y0, z), (x + 0.48, y1, z + 1.86), col=True)
    f0, f1 = sorted((y + s * 0.78, y + s * 0.79))
    box('a_screen_b', (x - 0.42, f0, z + 0.75), (x + 0.18, f1, z + 1.78))
    box('a_black', (x + 0.22, f0, z + 0.95), (x + 0.42, f1, z + 1.55))
    l0, l1 = sorted((y + s * 0.79, y + s * 0.794))
    box('a_lamp_r', (x + 0.27, l0, z + 1.42), (x + 0.37, l1, z + 1.46))
    box('a_black', (x - 0.40, f0, z + 0.25), (x + 0.30, f1, z + 0.50))
    for r in range(4):
        for c in range(5):
            cx = x - 0.36 + c * 0.11
            cyl(RNG.choice(('a_red', 'a_paint_y', 'a_orange', 'a_water', WHITE)), (cx, y + s * 0.80, z + 0.84 + r * 0.24), (cx, y + s * 0.80, z + 0.99 + r * 0.24), 0.033, 8)


def wall_bench(x, y, s, z, w=1.8):
    y0, y1 = sorted((y + s * 0.04, y + s * 0.46))
    box('a_wood', (x - w / 2, y0, z + 0.42), (x + w / 2, y1, z + 0.47))
    for xx in (x - w / 2 + 0.12, x + w / 2 - 0.12):
        box('a_galv', (xx - 0.02, y0 + 0.04, z), (xx + 0.02, y0 + 0.08, z + 0.42)); box('a_galv', (xx - 0.02, y1 - 0.08, z), (xx + 0.02, y1 - 0.04, z + 0.42))
    collide((x - w / 2, y0, z), (x + w / 2, y1, z + 0.47))


def bin_(x, y, z):
    cyl('a_galv', (x, y, z), (x, y, z + 0.62), 0.16, 14, r1=0.19); cyl('a_black', (x, y, z + 0.60), (x, y, z + 0.63), 0.15, 14)


def wall_clock(x, y, s, z):
    y0, y1 = sorted((y, y + s * 0.03))
    box('a_black', (x - 0.19, y0, z - 0.19), (x + 0.19, y1, z + 0.19))
    w0, w1 = sorted((y + s * 0.03, y + s * 0.034))
    box(WHITE, (x - 0.17, w0, z - 0.17), (x + 0.17, w1, z + 0.17))
    h0, h1 = sorted((y + s * 0.034, y + s * 0.038))
    box('a_black', (x - 0.008, h0, z), (x + 0.008, h1, z + 0.13)); box('a_black', (x, h0, z - 0.008), (x + 0.09, h1, z + 0.008))


def outer_doors():
    """The operations building's outer doors (2026-12-04; they were bare openings): the north door - a frame
    that narrows the opening to one leaf - and the west door to the apron, a pair. The door kit's leaves, closers."""
    F = OF; T = 0.3
    for (a, b) in ((214.0, 214.15), (215.25, 215.4)): box('a_desk', (a, OY1 - T / 2 - 0.02, F), (b, OY1 + T / 2 + 0.02, F + 2.3))
    box('a_desk', (214.0, OY1 - T / 2 - 0.02, F + 2.23), (215.4, OY1 + T / 2 + 0.02, F + 2.3))
    collide((214.0, OY1 - T / 2, F), (214.15, OY1 + T / 2, F + 2.3)); collide((215.25, OY1 - T / 2, F), (215.4, OY1 + T / 2, F + 2.3))
    put_door('office', 's', NPC, (214.15, OY1 + 0.05, F + 0.01), 0.0, 1.1, 2.22, 95.0, 1.0, 4.0, 'steel')
    y0, y1 = CORR0 + 0.3, CORR1 - 0.3
    for (a, b) in ((y0, y0 + 0.05), (y1 - 0.05, y1)): box('a_desk', (OX0 - T / 2 - 0.02, a, F), (OX0 + T / 2 + 0.02, b, F + 2.3))
    box('a_desk', (OX0 - T / 2 - 0.02, y0, F + 2.25), (OX0 + T / 2 + 0.02, y1, F + 2.3))
    put_pair('office', 's', NPC, (OX0 - 0.05, 0.5 * (y0 + y1), F + 0.01), 90.0, 1.15, 2.24, 95.0, 1.0, 4.0, 'steel')


def interior_details():
    """Doors with frames and exit signs, radiators under the windows, and what stands and hangs
    in a building people work in: plants, benches, drinks machines, notice boards, fire
    extinguishers, bins, a clock, air grilles in the corridor ceiling."""
    F = OF
    for (d0, d1) in ((175.0, 176.2), (205.0, 206.2)): door_set(d0, d1, CORR0, -1.0, F)
    for (d0, d1) in ((168.0, 169.4), (186.0, 187.4), (199.0, 200.2), (214.0, 215.4)): door_set(d0, d1, CORR1, 1.0, F)
    ys, yn = CORR0 + 0.16, CORR1 - 0.16                   # the corridor: its south and north wall faces
    wall_bench(153.5, ys, 1.0, F); vending(170.6, ys, 1.0, F); extinguisher(184.2, ys, 1.0, F); notice_board(216.8, ys, 1.0, F)
    plant(196.0, ys + 0.32, F, 1.6); plant(226.5, ys + 0.32, F, 1.5); bin_(172.0, ys + 0.24, F)
    plant(152.0, yn - 0.32, F, 1.6); extinguisher(161.0, yn, -1.0, F); wall_bench(172.3, yn, -1.0, F); notice_board(181.0, yn, -1.0, F)
    bin_(190.2, yn - 0.24, F); vending(203.6, yn, -1.0, F); wall_bench(218.4, yn, -1.0, F); extinguisher(227.4, yn, -1.0, F)
    wall_clock(190.0, yn, -1.0, F + 2.75)
    for k in range(10): box('a_galv', (154.0 + k * 8.0 - 0.3, 51.2, F + OH - 0.025), (154.0 + k * 8.0 + 0.3, 51.8, F + OH - 0.003))
    # radiators: under the window bands of the south and north walls, one every 6 m
    for k in range(5): radiator(152.5 + k * 6.0, 154.1 + k * 6.0, OY0 + 0.16, 1.0, F)
    for k in range(5): radiator(200.5 + k * 6.0, 202.1 + k * 6.0, OY0 + 0.16, 1.0, F)
    for k in range(13):
        x = 152.5 + k * 6.0
        if 212.5 < x < 217.0: continue
        radiator(x, x + 1.6, OY1 - 0.16, -1.0, F)
    # the lobby and the ready room
    plant(183.0, 42.4, F, 1.8); plant(197.0, 49.0, F, 1.7); plant(183.0, 49.0, F, 1.5)
    plant(166.0, 42.3, F, 1.6); bin_(177.9, 41.9, F)


# ------------------------------------------------------------------ vehicles and things on the apron
def wheel(x, y, z, r, w, axis_y=True):
    if axis_y:
        cyl(BLACK, (x, y - w * 0.5, z), (x, y + w * 0.5, z), r, 14)
        cyl(METAL, (x, y - w * 0.5 - 0.005, z), (x, y + w * 0.5 + 0.005, z), r * 0.55, 10)
    else:
        cyl(BLACK, (x - w * 0.5, y, z), (x + w * 0.5, y, z), r, 14)
        cyl(METAL, (x - w * 0.5 - 0.005, y, z), (x + w * 0.5 + 0.005, y, z), r * 0.55, 10)


def truck(x, y, face, kind):
    """A six-wheeled military truck along X (face +1: its nose to +X): 'fuel' (a tank), 'fire'
    (red, with a monitor and lockers), 'cargo' (a canvas tilt)."""
    z = PAVE
    s = face
    body = OLIVE if kind != 'fire' else RED
    L = 9.0; W = 2.5
    xc = x
    # chassis and wheels
    box(BLACK, (xc - L * 0.5 + 0.3, y - 0.5, z + 0.6), (xc + L * 0.5 - 0.3, y + 0.5, z + 0.95))
    for wx in (L * 0.5 - 1.4, -L * 0.5 + 2.2, -L * 0.5 + 0.9):
        for wy in (-W * 0.5 + 0.2, W * 0.5 - 0.2):
            wheel(xc + s * wx, y + wy, z + 0.55, 0.55, 0.42)
    # the cab
    cx0, cx1 = (xc + s * (L * 0.5 - 2.6), xc + s * (L * 0.5)) if s > 0 else (xc + s * (L * 0.5), xc + s * (L * 0.5 - 2.6))
    box(body, (min(cx0, cx1), y - W * 0.5, z + 1.0), (max(cx0, cx1), y + W * 0.5, z + 3.0), col=True)
    fx = xc + s * L * 0.5
    box(GLASS, (fx - 0.03 + 0.03 * s, y - W * 0.5 + 0.15, z + 2.0), (fx + 0.03 * s, y + W * 0.5 - 0.15, z + 2.85))
    for wy in (y - W * 0.5 - 0.005, y + W * 0.5):
        box(GLASS, (fx - s * 2.0 - 0.6, wy, z + 2.0), (fx - s * 0.4 + 0.0, wy + 0.005, z + 2.8)) if s > 0 else box(GLASS, (fx + 0.4, wy, z + 2.0), (fx + 2.0 + 0.6, wy + 0.005, z + 2.8))
    box(BLACK, (fx - 0.1 * s - 0.1, y - W * 0.5, z + 0.9), (fx + 0.1 * s + 0.1, y + W * 0.5, z + 1.25))
    for wy in (y - 0.9, y + 0.9): box('a_lamp_w', (fx - 0.02, wy - 0.15, z + 1.4), (fx + 0.02, wy + 0.15, z + 1.6))
    # the load
    lx0, lx1 = sorted((xc + s * (L * 0.5 - 2.8), xc - s * (L * 0.5)))
    if kind == 'fuel':
        cyl(body, (lx0 + 0.2, y, z + 2.25), (lx1, y, z + 2.25), 1.15, 18)
        for k in range(3): cyl(BLACK, (lx0 + 1.0 + k * 1.8, y, z + 2.25), (lx0 + 1.1 + k * 1.8, y, z + 2.25), 1.17, 18, caps=False)
        box(GALV, (lx0 + 1.0, y - 0.3, z + 3.38), (lx1 - 1.0, y + 0.3, z + 3.45))
        box(METAL, (min(lx0, lx1) + 0.1, y - 1.25, z + 0.9), (min(lx0, lx1) + 1.0, y + 1.25, z + 1.9))
        text('a_sign_r', 'FLAMMABLE', 0.28, ((lx0 + lx1) * 0.5, y - 1.16, z + 1.9), 'S', depth=0.01)
    elif kind == 'fire':
        box(body, (lx0, y - W * 0.5, z + 1.0), (lx1, y + W * 0.5, z + 3.1))
        for k in range(4): box(GALV, (lx0 + 0.3 + k * 1.4, y - W * 0.5 - 0.01, z + 1.2), (lx0 + 1.5 + k * 1.4, y - W * 0.5, z + 2.8))
        cyl(METAL, ((lx0 + lx1) * 0.5, y, z + 3.1), ((lx0 + lx1) * 0.5, y, z + 3.4), 0.2, 8)
        cyl(METAL, ((lx0 + lx1) * 0.5, y, z + 3.4), ((lx0 + lx1) * 0.5 + 1.2 * s, y, z + 3.6), 0.08, 8)
        box('a_lamp_b', (min(cx0, cx1) + 0.5, y - 0.8, z + 3.0), (max(cx0, cx1) - 0.5, y + 0.8, z + 3.15))
    else:
        box(body, (lx0, y - W * 0.5, z + 1.0), (lx1, y + W * 0.5, z + 1.6))
        for k in range(5):
            xx = lx0 + (lx1 - lx0) * k / 4.0
            cyl(SAND, (xx, y - W * 0.5, z + 1.6), (xx, y - W * 0.5, z + 3.0), 0.03, 4)
        box(SAND, (lx0, y - W * 0.5, z + 1.6), (lx1, y + W * 0.5, z + 3.2))
    collide((xc - L * 0.5, y - W * 0.5, z), (xc + L * 0.5, y + W * 0.5, z + 3.2))


def tug(x, y):
    z = PAVE
    box(YEL, (x - 1.8, y - 1.0, z + 0.4), (x + 1.8, y + 1.0, z + 1.1), col=True)
    box(YEL, (x - 1.6, y - 0.9, z + 1.1), (x - 0.2, y + 0.9, z + 1.3))
    box(BLACK, (x - 1.3, y - 0.6, z + 1.1), (x - 0.5, y + 0.6, z + 1.6))
    for (wx, wy) in ((-1.2, -1.0), (1.2, -1.0), (-1.2, 1.0), (1.2, 1.0)): wheel(x + wx, y + wy, z + 0.4, 0.4, 0.3)
    box('a_lamp_y', (x - 0.2, y - 0.15, z + 1.3), (x + 0.2, y + 0.15, z + 1.45))
    # a tow bar beside it
    cyl(YEL, (x + 2.2, y, z + 0.4), (x + 6.0, y, z + 0.4), 0.06, 8)
    wheel(x + 2.6, y - 0.3, z + 0.18, 0.18, 0.1); wheel(x + 2.6, y + 0.3, z + 0.18, 0.18, 0.1)


def cone(x, y):
    z = PAVE
    box('a_orange', (x - 0.2, y - 0.2, z), (x + 0.2, y + 0.2, z + 0.03))
    cyl('a_orange', (x, y, z + 0.03), (x, y, z + 0.7), 0.15, 10, r1=0.03)
    cyl(WHITE, (x, y, z + 0.35), (x, y, z + 0.45), 0.105, 10, r1=0.088, caps=False)


def floodmast(x, y, face_x, face_y, h=18.0):
    z = PAVE
    box(CONC, (x - 0.6, y - 0.6, -0.4), (x + 0.6, y + 0.6, z + 0.3))
    cyl(GALV, (x, y, z + 0.3), (x, y, z + h), 0.22, 10, r1=0.12)
    box(GALV, (x - 1.4, y - 0.15, z + h), (x + 1.4, y + 0.15, z + h + 0.15))
    for k in range(4):
        px = x - 1.05 + k * 0.7
        obox(BLACK, px, y, 0.0, (-0.28, -0.28, z + h + 0.15), (0.28, 0.28, z + h + 0.65))
        box('a_lamp_w', (px - 0.25 + face_x * 0.29, y - 0.25 + face_y * 0.29, z + h + 0.2), (px + 0.25 + face_x * 0.29, y + 0.25 + face_y * 0.29, z + h + 0.6))
    LIGHTS.append((x + face_x * 3.0, y + face_y * 3.0, z + h - 1.0))
    collide((x - 0.6, y - 0.6, z), (x + 0.6, y + 0.6, z + h))


def street_lamp(x, y, ax, ay):
    z = PAVE
    cyl(GALV, (x, y, z), (x, y, z + 8.0), 0.09, 8, r1=0.06)
    cyl(GALV, (x, y, z + 8.0), (x + ax * 1.6, y + ay * 1.6, z + 8.2), 0.04, 6)
    box(BLACK, (x + ax * 1.6 - 0.3, y + ay * 1.6 - 0.15, z + 8.05), (x + ax * 1.6 + 0.3, y + ay * 1.6 + 0.15, z + 8.25))
    box('a_lamp_w', (x + ax * 1.6 - 0.25, y + ay * 1.6 - 0.12, z + 8.03), (x + ax * 1.6 + 0.25, y + ay * 1.6 + 0.12, z + 8.05))
    LIGHTS.append((x + ax * 1.6, y + ay * 1.6, z + 7.9))
    collide((x - 0.12, y - 0.12, z), (x + 0.12, y + 0.12, z + 8.0))


def staff_car_park():
    """THE STAFF CAR PARK on the forecourt (2026-12-07, the owner: "on the airfield cars are driving to the airplanes.
    add a car park where cars park and people walk to their offices or hangars"). One way round: in from the road at
    X 210 (a right turn off the lane in), north to the aisle at Y 12, WEST along it, out at X 128 (a left turn across
    the lane in, onto the lane out - downstream of the way in, where no queue for the car park stands: the first layout,
    in at the west end and out at the east, crossed the lane in where its queue stood, and the car park locked up). A row of bays each side of the aisle, nose first: north of it noses north,
    south of it noses south; a gap in the north row at X 189 for the walk to the operations building's door.
    KEEP IN STEP: engine/airfield.h kStaff* (the commuters' lanes, bays and walks: vk_engine/npc_world.cpp)."""
    AY, XIN, XOUT = 12.0, 210.0, 128.0
    NY, SY, HALF = AY + 5.25, AY - 5.25, 1.3
    for k in range(24):
        x = 138.0 + 2.6 * k
        for (yc, sgn) in ((NY, 1.0), (SY, -1.0)):
            if sgn > 0 and abs(x - 189.1) < 2.0: continue          # (the walk through the north row)
            for xe in (x - HALF, x + HALF):
                mark(WHITE, xe - 0.06, min(yc - 2.65 * sgn, yc + 2.65 * sgn), xe + 0.06, max(yc - 2.65 * sgn, yc + 2.65 * sgn))
            ys = yc + 1.85 * sgn                                    # (the wheel stop: just before the front wheels)
            box(CONC, (x - 0.85, min(ys, ys + 0.18 * sgn), PAVE), (x + 0.85, max(ys, ys + 0.18 * sgn), PAVE + 0.11))
            box(PAINT_Y, (x - 0.86, min(ys, ys + 0.18 * sgn) - 0.005, PAVE + 0.11), (x - 0.55, max(ys, ys + 0.18 * sgn) + 0.005, PAVE + 0.115))
            box(PAINT_Y, (x + 0.55, min(ys, ys + 0.18 * sgn) - 0.005, PAVE + 0.11), (x + 0.86, max(ys, ys + 0.18 * sgn) + 0.005, PAVE + 0.115))
    # one-way arrows: along the aisle east, up the way in, down the way out
    def arrow(x, y, dx, dy, L=4.0):
        p_arrow((x, PAVE, -y), math.atan2(dx, dy), 'ahead', L, 'white')      # (Blender (dx, dy), Y north: yaw = atan2(east, north))
    for x in (140.0, 165.0, 196.0): arrow(x, AY, -1.0, 0.0)
    arrow(XIN, -3.0, 0.0, 1.0); arrow(XOUT, 2.0, 0.0, -1.0)
    # the aisle's and the ways' edges, dashed
    for x0 in range(132, 206, 4):
        for yy in (AY - 2.9, AY + 2.9):
            if abs(x0 + 1.0 - 189.1) < 3.2 and yy > AY: continue
            mark(WHITE, float(x0), yy - 0.06, x0 + 2.0, yy + 0.06)
    for y0 in range(-12, 10, 4):
        for xx in (XIN - 2.7, XIN + 2.7, XOUT - 2.7, XOUT + 2.7):
            mark(WHITE, xx - 0.06, float(y0), xx + 0.06, y0 + 2.0)
    text(WHITE, 'STAFF', 1.6, (XIN, -8.5, PAVE + 0.012), 'U', depth=0.0)
    # the footpath behind the north row (1.2 m past the cars' noses): the drivers walk from their doors to it and along
    # it to the lobby, the tower or the hangar - never along the aisle (engine/airfield.h; npc_world.cpp FY)
    FY = AY + 5.25 + 3.6
    for yy in (FY - 0.7, FY + 0.7):
        mark(WHITE, 132.0, yy - 0.05, 200.0, yy + 0.05)
    # the walk to the operations building: across the aisle (a zebra) and between the bays to the door
    # (five bars of 0.6 m, 0.5 m apart, each as long as the walk over the aisle - as the model had them. The paint's zebra
    #  repeats its bars along its yaw, so it is given turned a quarter: yaw east, `length` the 5.0 m the bars span along the
    #  aisle, `width` the 5.2 m walk. The sidecar's `mark crossing` keeps the walk's own way.)
    p_zebra((189.1, PAVE, -AY), 0.5 * math.pi, 5.0, 5.2, 0.6, 0.5, 'white')
    for xx in (186.3, 192.0):
        mark(WHITE, xx - 0.07, AY + 3.2, xx + 0.07, OY0 - 1.0)
    # the sign at the way in: a post and a blue board, facing the road
    sx, sy = XIN - 4.2, -11.0           # (west of the way in: east of it runs the staff lane, 2026-12-07)
    box(GALV, (sx - 0.05, sy - 0.05, PAVE), (sx + 0.05, sy + 0.05, PAVE + 2.6), col=True)
    box('a_sign_b', (sx - 1.1, sy - 0.07, PAVE + 1.6), (sx + 1.1, sy - 0.03, PAVE + 2.55))
    box(GALV, (sx - 1.13, sy - 0.03, PAVE + 1.57), (sx + 1.13, sy + 0.02, PAVE + 2.58))
    text(WHITE, 'STAFF', 0.32, (sx, sy - 0.08, PAVE + 2.12), 'S', depth=0.01)
    text(WHITE, 'PARKING', 0.26, (sx, sy - 0.08, PAVE + 1.72), 'S', depth=0.01)
    box(WHITE, (sx - 0.95, sy - 0.08, PAVE + 2.02), (sx - 0.55, sy - 0.075, PAVE + 2.42))
    text('a_sign_b', 'P', 0.34, (sx - 0.75, sy - 0.09, PAVE + 2.08), 'S', depth=0.005)
    # lamps over the rows
    for x in (150.0, 182.0):
        street_lamp(x, 2.4, 0.0, 1.0)


def apron_things():
    # aircraft stands on the apron (the engine puts its jets there): stands 2 and 5
    for x in (-70.0, 35.0):
        JETS.append((x, 60.0, PAVE, 0.0, -1.0))
        cone(x - 5.0, 52.0); cone(x + 5.0, 52.0); cone(x, 46.0)
        SPOTS.append(('tech', x + 3.0, 60.0, PAVE, -1.0, 0.0)); SPOTS.append(('tech', x - 2.5, 64.0, PAVE, 1.0, -0.5))
        SPOTS.append(('tech', x, 55.0, PAVE, 0.0, 1.0))
    # the vehicles (the refuellers and the tow tractor in the apron's west corner, the crash tender by
    # the tower, the parked aircraft's gear) are tools/airfield/make_vehicles.py's; the two cargo trucks
    # on the forecourt (X 220, Y 5 and 20, noses east) are the game's truck model, placed by the engine.
    for yy in (5.0, 20.0): collide((220.0 - 3.4, yy - 1.3, PAVE), (220.0 + 3.4, yy + 1.3, PAVE + 3.0))
    # the forecourt: the car park, the tower's foot, the way to the operations building (engine/airfield.h
    # kPaved[6]: game x 1300 .. 1440, z -490.6 .. -436). (2026-12-07: up to the building's slab, OY0 - 0.4 - it
    # ended 2.6 m short at Y 38, and the strip before the lobby's door was bare terrace whose clods and grass showed
    # between the forecourt and the building - "the ground is coming through the floor in front of the entrance")
    paving(CONC, 100.0, -14.0, 240.0, OY0 - 0.4, step=20.0); pad(100.0, -14.0, 240.0, OY0 - 0.4)
    SPOTS.append(('tech', -104.5, 98.0, PAVE, -1.0, 0.0)); SPOTS.append(('tech', -104.5, 88.0, PAVE, -1.0, 0.0))
    SPOTS.append(('tech', -100.0, 78.5, PAVE, 0.0, -1.0))
    # groups that talk on the apron and by the tower
    for (cx, cy) in ((-20.0, 95.0), (60.0, 30.0), (150.0, 28.0)):
        SPOTS.append(('group', cx - 0.75, cy, PAVE, 1.0, 0.0)); SPOTS.append(('group', cx + 0.6, cy - 0.6, PAVE, -0.7, 0.7)); SPOTS.append(('group', cx + 0.55, cy + 0.75, PAVE, -0.6, -0.8))
    # the floodlight masts round the apron, street lamps along the road and the car park
    for (x, y, fx, fy) in ((-134.0, 62.0, 1.0, 0.0), (104.0, 62.0, -1.0, 0.0), (-134.0, 116.0, 1.0, -0.5), (104.0, 116.0, -1.0, -0.5), (-15.0, 6.0, 0.0, 1.0)):
        floodmast(x, y, fx, fy)
    for x in (115.0, 160.0, 205.0, 250.0 - 10.0):
        street_lamp(x, -28.0, 0.0, 1.0)
    for x in (160.0, 200.0):
        street_lamp(x, 32.0, 0.0, -1.0)
    staff_car_park()
    # a zebra crossing on the road to the ops building (six bars of 0.6 m, 0.6 m apart)
    p_zebra((189.8, PAVE, -0.5 * (ROAD_Y0 + ROAD_Y1)), 0.5 * math.pi, 6.6, (ROAD_Y1 - 0.6) - (ROAD_Y0 + 0.6), 0.6, 0.6, 'white')      # (turned a quarter, as the aisle's)
    windsock(RWY_X0 + 120.0, RWY_Y + 40.0); windsock(RWY_X1 - 120.0, RWY_Y + 40.0)


def nav():
    def node(name, x, y, z=PAVE): NODES.append((name, x, y, z))
    def link(*names):
        for a, b in zip(names[:-1], names[1:]): LINKS.append((a, b))
    # the forecourt and the apron: the ops building's front and west door, the tower, the apron's
    # stands, the hangar's doors, the fuel trucks, the gate and the guard house
    node('fc_e', 190.0, 33.0); node('fc_w', 123.0, 22.0); node('fc_m', 160.0, 33.0)
    link('o_front', 'fc_e', 'fc_m', 'fc_w')
    node('ow_out', 146.0, 51.5, 0.0); link('o_wdoor', 'ow_out'); node('ow_ap', 104.0, 51.5); link('ow_out', 'ow_ap')
    node('ap_e', 95.0, 30.0); node('ap_ne', 95.0, 100.0); node('ap_mid', -15.0, 30.0); node('ap_n', -15.0, 100.0); node('ap_w', -110.0, 30.0); node('ap_nw', -100.0, 105.0)
    link('fc_w', 'ap_e', 'ap_mid', 'ap_w'); link('ow_ap', 'ap_e'); link('ap_e', 'ap_ne', 'ap_n', 'ap_nw'); link('ap_mid', 'ap_n'); link('ap_w', 'ap_nw')
    link('ap_n', 'h_door')
    node('s2', -70.0, 50.0); node('s5', 35.0, 50.0); link('ap_mid', 's2', 'ap_w'); link('ap_mid', 's5', 'ap_e')
    node('fuel', -104.0, 93.0); link('ap_nw', 'fuel'); link('ap_w', 'fuel')
    node('road_g', 238.0, -20.0); node('road_m', 190.0, -20.0); node('guard_n', 240.0, -28.0)
    link('fc_e', 'road_m', 'road_g', 'guard_n')
    node('hut_door', 237.4, -27.8); link('guard_n', 'hut_door')
    node('gate_o', 249.0, -20.0); link('road_g', 'gate_o')
    # outdoor places people walk to and stand at for a while (the "terrace" kind: on the way
    # between the buildings), and the tower's foot
    # physical training on the lawn between the apron and the operations building: a squad of
    # six in two ranks and the one who leads them, facing each other (the "drill" kind)
    # (on the apron's east edge, on the concrete: on the lawn they stood knee-deep in the grass)
    for (x, y) in ((84.0, 63.0), (88.0, 63.0), (92.0, 63.0), (84.0, 67.0), (88.0, 67.0), (92.0, 67.0)):
        SPOTS.append(('drill', x, y, PAVE, 0.0, -1.0))
    SPOTS.append(('drill', 88.0, 57.5, PAVE, 0.0, 1.0))
    # work with a tool in the hands: brooms in the hangar, a rake on the lawn, and a marshaller
    # with two wands 16 m in front of the aircraft on stand 5, facing it
    for (x, y, fx, fy) in ((-22.0, 152.0, 1.0, 0.0), (9.0, 134.0, 0.0, -1.0), (-55.0, 160.0, 1.0, -0.3)):
        SPOTS.append(('sweep', x, y, 0.15, fx, fy))
    SPOTS.append(('sweep', 150.0, 36.0, PAVE, -1.0, 0.0))
    for (x, y, fx, fy) in ((138.0, 73.0, -1.0, 0.0), (109.0, 76.0, 0.3, -1.0)):
        SPOTS.append(('rake', x, y, 0.0, fx, fy))
    SPOTS.append(('marshal', 35.0, 43.0, PAVE, 0.0, 1.0))
    for (x, y, fx, fy, nd) in ((190.0, 36.0, 0.0, -1.0, 'fc_e'), (150.0, 31.0, -1.0, 0.0, 'fc_m'), (110.0, 38.0, -1.0, 0.3, 'ap_e'), (-10.0, 112.0, 0.0, -1.0, 'ap_n'),
                               (60.0, 112.0, -1.0, 0.0, 'ap_ne'), (-120.0, 60.0, 1.0, 0.0, 'ap_w')):
        SPOTS.append(('terrace', x, y, PAVE, fx, fy))


runway()
taxiways()
fence()
gate()
hangar()
hangar_tech()
tower()
ops()
outer_doors()
apron_things()
nav()

# ------------------------------------------------------------------ write it out
tris = sum(len(v) // 3 for v in G.values())
# the painted markings (engine/paint.h): this script's section of airfield.paint (make_taxi.py writes the taxi lanes')
paint_write(os.path.join(OUT, 'airfield.paint'), 7101,
            "the airfield's markings, in the place's frame (as airfield.col). Sections: `field` by tools/airfield/make_airfield.py,\n`taxi` by tools/airfield/make_taxi.py - each script writes its own.", section='field')
def gx(X): return X
with open(os.path.join(OUT, 'airfield.mesh'), 'w') as f:
    for g, v in G.items():
        if not v: continue
        f.write('mesh %s %d\n' % (g, len(v) // 3))
        for p, n, uv in v:
            f.write('%.4f %.4f %.4f %.3f %.3f %.3f %.4f %.4f\n' % (p.x, p.z, -p.y, n.x, n.z, -n.y, uv[0], uv[1]))
def yaw(fx, fy): return math.atan2(fx, fy)        # the game's yaw of a way of facing (0 = north, toward -z)
write_doors(os.path.join(OUT, 'airfield.doors'), "the airfield's doors (tools/airfield/make_airfield.py)")
with open(os.path.join(OUT, 'airfield.col'), 'w') as f:
    f.write('# airfield.mesh: colliders, lights, shelters, no-grass rectangles, pads, aircraft stands - game space (x east, y up, z south), from its origin (engine/airfield.h kOriginX/Z)\n')
    for lo, hi in COL:
        f.write('box %.3f %.3f %.3f %.3f %.3f %.3f\n' % (lo[0], lo[2], -hi[1], hi[0], hi[2], -lo[1]))
    for p in LIGHTS: f.write('light %.3f %.3f %.3f\n' % (p[0], p[2], -p[1]))
    for p in LIGHTS_IN: f.write('lightin %.3f %.3f %.3f %.2f\n' % (p[0], p[2], -p[1], p[3] if len(p) > 3 else 1.0))
    for (x0, y0, x1, y1, top) in SHELTERS: f.write('shelter %.3f %.3f %.3f %.3f %.3f 10.000\n' % (x0, -y1, x1, -y0, top))      # (the sixth: metres of paving round it kept clear of snow)
    for (x0, y0, x1, y1) in NOGRASS: f.write('nograss %.3f %.3f %.3f %.3f\n' % (x0, -y1, x1, -y0))
    for (x0, y0, x1, y1, h0, h1) in PADS: f.write('pad %.3f %.3f %.3f %.3f %.3f %.3f\n' % (x0, -y1, x1, -y0, h0, h1))
    # (2026-12-10: where its two zebras are, for whoever handles pedestrian crossings by one rule - the form of the shopping
    #  centre's sidecar: mark crossing <x> <y> <z> <yaw of the walk> <metres across the road> <width> <name>; both on the model's own paving)
    f.write('mark crossing 189.10 %.2f -12.00 0.0000 5.20 5.00 airfield:car_park_aisle\n' % PAVE)
    f.write('mark crossing 189.80 %.2f 20.00 0.0000 10.80 6.60 airfield:road_in\n' % PAVE)
    for (x, y, z, fx, fy) in JETS: f.write('jet %.3f %.3f %.3f %.4f\n' % (x, z, -y, yaw(fx, fy)))
    for (kind, x, y, z, r, inside) in POTS: f.write('pot %s %.3f %.3f %.3f %.3f %s\n' % (kind, x, z, -y, r, 'in' if inside else 'out'))      # (src/engine/garden.h plants them)
    f.write('runway %.3f %.3f %.3f %.3f\n' % (RWY_X0, RWY_X1, -RWY_Y, RWY_HW))
with open(os.path.join(OUT, 'airfield.nav'), 'w') as f:
    f.write('# airfield: where its people sit, stand and walk - game space (x east, y up, z south), from its origin (engine/airfield.h kOriginX/Z)\n')
    f.write('# kinds: guard (the gate), tech (the jets, the trucks, the workshop), group (talk), brief (the briefing room), desk (operations),\n')
    f.write('#        sofa / bench / wait (sit a while), coffee, window, wall (maps, boards), terrace (outdoors, between the buildings)\n')
    for s in SEATS:
        k, x, y, z, fx, fy = s[:6]
        f.write('seat %s %.3f %.3f %.3f %.4f' % (k, x, z, -y, yaw(fx, fy)) + (' %.3f %.3f %.3f' % (s[6], s[8], -s[7]) if len(s) > 6 else '') + '\n')
    for (nm, x, y, z) in NODES: f.write('node %s %.3f %.3f %.3f\n' % (nm, x, z, -y))
    for (a, b) in LINKS: f.write('link %s %s\n' % (a, b))
    for (k, x, y, z, fx, fy) in SPOTS: f.write('spot %s %.3f %.3f %.3f %.4f\n' % (k, x, z, -y, yaw(fx, fy)))

col = bpy.data.collections.new('airfield'); bpy.context.scene.collection.children.link(col)
for g, v in G.items():
    if not v: continue
    me = bpy.data.meshes.new('af_' + g)
    me.from_pydata([tuple(p) for p, _, _ in v], [], [(i, i + 1, i + 2) for i in range(0, len(v), 3)])
    me.update()
    col.objects.link(bpy.data.objects.new('af_' + g, me))
bpy.ops.wm.save_as_mainfile(filepath=os.path.join(OUT, 'airfield.blend'))
print('AIRFIELD', tris, 'triangles;', {g: len(v) // 3 for g, v in sorted(G.items(), key=lambda kv: -len(kv[1]))}, 'colliders', len(COL), 'lights', len(LIGHTS), len(LIGHTS_IN),
      'seats', len(SEATS), 'spots', len(SPOTS), 'nodes', len(NODES))
