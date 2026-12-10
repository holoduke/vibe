# Builds the tower - a 300 m glass high-rise with a lobby one can walk into, its plaza and its
# car park - in Blender and exports it for the game:
#   blender -b --python tools/tower/make_tower.py
# Output (assets/tower/): tower.mesh, tower.col (the formats of tools/gasstation), tower.blend.
#
# The plot (194 x 152 m, level; game: src/engine/terrain.h kTowerRect, the terrace wm_tower):
#   * west: the tower. A rounded square 46 m across at its foot that narrows to 36 m and turns
#     by 0.6 degrees a floor - 41 degrees by the roof - so no two floors stand alike. 72 floors
#     of 4 m; a crown of fins round the roof plant, a lit band under it, a mast to 334 m.
#     Each floor, each of its 64 bays: a pane (its room is drawn by the shader: material
#     g_t_window, uv = bay and floor), a spandrel at the slab, a fin that stands 45 cm proud
#     with a chamfered nose, two sunshade blades.
#   * its foot, 12 m high and not turned: stone piers at the corners, glass between bronze
#     fins, a portal and a glass canopy on the east face. Inside, one room 44 m square and
#     11 m high: a marble floor with dark inlays, four clad columns, a stone reception desk
#     under a lit onyx wall, six lifts in the core behind it, two lounges, three ring
#     chandeliers and lit coves.
#   * east: a paved plaza with planters and a drop-off, then the car park - 100 x 140 m,
#     six double rows of bays, light masts - and the gate to the road at the east edge.
#
# The helpers (tri, quad, box, rbox, cyl, sculpt, text, collide ...) are the service
# station's own: this script runs that part of tools/gasstation/make_gasstation.py.
#
# Blender space: X east, Y north, Z up. Game space: x = X, y = Z, z = -Y.
# Origin: the middle of the plot, at the level of the terrace it stands on.
import bpy, bmesh, math, os, random
from mathutils import Vector

bpy.ops.wm.read_factory_settings(use_empty=True)
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
OUT = os.path.join(ROOT, 'assets', 'tower')
os.makedirs(OUT, exist_ok=True)
TAU = 2.0 * math.pi

exec(open(os.path.join(ROOT, 'tools', 'doors', 'door_lib.py')).read())       # (put_door: the doors of the world, 2026-12-04)
G = {}          # material -> [(p, n, uv)] three per triangle
COL = []        # (lo, hi) boxes the player collides with
LIGHTS = []     # points
SHELTERS = []   # (x0, y0, x1, y1, top)
NOGRASS = []    # (x0, y0, x1, y1)
PADS = []       # (x0, y0, x1, y1, h at x0, h at x1)
RNG = random.Random(29)
PLANTERS = []   # (x0, y0, x1, y1, soil z, inside, style): beds the game plants (src/engine/garden.h)
POTS = []       # (kind, x, y, soil z, radius, inside): pots the game plants

# ---- the service station's geometry helpers
_src = open(os.path.join(ROOT, 'tools', 'gasstation', 'make_gasstation.py'), encoding='utf-8').read()
_a = _src.index('# ------------------------------------------------------------------ geometry helpers')
_b = _src.index('# ------------------------------------------------------------------ the measures')
exec(compile(_src[_a:_b], 'gasstation_helpers', 'exec'))
STRUCT.update({'g_t_window', 'g_t_spandrel', 'g_t_frame', 'g_t_marble', 'g_t_stone', 'g_t_onyx', 'g_t_rug', 'g_t_crown'})


def quv(g, pts, uvs, n=None):
    """A quad with its own texture coordinates (a, b, c, d counter-clockwise from outside)."""
    a, b, c, d = [Vector(p) for p in pts]
    fn = (b - a).cross(c - a)
    if fn.length < 1e-10: fn = (c - a).cross(d - a)
    fn.normalize()
    nn = fn if n is None else Vector(n).normalized()
    L = G.setdefault(g, [])
    for i in (0, 1, 2, 0, 2, 3):
        L.append(([a, b, c, d][i], nn, uvs[i]))


# ------------------------------------------------------------------ the measures
ASPH, WALK, FL = 0.06, 0.20, 0.22
DEEP = -0.7                                           # the slabs reach this far down: the ground of the plot lies 45 cm under the paving (terrain.h kTowerGround)
PX0, PX1, PY0, PY1 = -84.0, 110.0, -76.0, 76.0        # the plot
TX, TY = -52.0, 0.0                                   # the tower's axis
FLOOR = 4.0
POD = 12.0                                            # top of the podium (three floors' height, one room)
NFL = 72                                              # floors in all (the podium's three with them)
ROOF = NFL * FLOOR                                    # 288 m
NB = 64                                               # bays round a floor: 12 a side, 4 a corner
R0, R1 = 23.0, 18.0                                   # half the width at the foot / at the roof
TWIST = math.radians(0.6)                             # a floor


def half(z):
    if z <= POD: return R0
    return R0 - (R0 - R1) * ((z - POD) / (ROOF - POD)) ** 1.6


def turn(z):
    return 0.0 if z <= POD else TWIST * (z - POD) / FLOOR


def plan(z, grow=0.0):
    """The floor's outline at height z: NB points, counter-clockwise from the middle of the east side's south end.
    grow: metres outward."""
    R = half(z); c = 0.28 * R; a = turn(z); ca, sa = math.cos(a), math.sin(a)
    pts = []
    side = 2.0 * (R - c)
    for s in range(4):                                   # side s runs along +y, -x, -y, +x
        for k in range(12):
            t = (k / 12.0) * side - (R - c)
            pts.append((s, (R, t), (1.0, 0.0)))
        for k in range(4):
            ang = (k / 4.0) * (math.pi / 2.0)
            pts.append((s, (R - c + c * math.cos(ang), R - c + c * math.sin(ang)), (math.cos(ang), math.sin(ang))))
    out = []
    for (s, (x, y), (nx, ny)) in pts:
        for _ in range(s): x, y, nx, ny = -y, x, -ny, nx     # a quarter turn a side
        x += nx * grow; y += ny * grow
        out.append((Vector((TX + x * ca - y * sa, TY + x * sa + y * ca, z)), Vector((nx * ca - ny * sa, nx * sa + ny * ca, 0.0))))
    return out


# ------------------------------------------------------------------ the shaft
def shaft():
    rings = {}
    def ring(z, grow=0.0):
        key = (round(z, 3), round(grow, 3))
        if key not in rings: rings[key] = plan(z, grow)
        return rings[key]
    for f in range(3, NFL):
        z0, z1 = f * FLOOR, (f + 1) * FLOOR
        A, B = ring(z0), ring(z1)
        zs = z0 + 0.95                                    # top of the spandrel
        S0, S1 = ring(z0, 0.10), ring(zs, 0.10)
        Am = ring(zs)
        for i in range(NB):
            j = (i + 1) % NB
            # the pane: from the spandrel's top to the slab above. uv = (half a bay a room's width, the floor)
            u0, u1 = i * 0.5, i * 0.5 + 0.5
            quv('g_t_window', [Am[i][0], Am[j][0], B[j][0], B[i][0]], [(u0, f + 0.24), (u1, f + 0.24), (u1, f + 1.0), (u0, f + 1.0)])
            # the spandrel: a band 10 cm proud, with its top and bottom
            quad('g_t_spandrel', S0[i][0], S0[j][0], S1[j][0], S1[i][0])
            quad('g_t_spandrel', S1[i][0], S1[j][0], Am[j][0], Am[i][0])
            quad('g_t_spandrel', A[i][0], A[j][0], S0[j][0], S0[i][0])
            # the fin on the bay's first post: 45 cm proud, 14 cm thick, a chamfered nose
            p0, n0 = A[i]; p1, n1 = B[i]
            t0 = Vector((-n0.y, n0.x, 0.0)); t1 = Vector((-n1.y, n1.x, 0.0))
            def post(p, n, t, d, w): return p + n * d + t * w
            for (da, wa, db, wb) in ((0.0, -0.07, 0.36, -0.07), (0.36, -0.07, 0.45, -0.02), (0.45, -0.02, 0.45, 0.02), (0.45, 0.02, 0.36, 0.07), (0.36, 0.07, 0.0, 0.07)):
                quad('g_t_frame', post(p0, n0, t0, db, wb), post(p0, n0, t0, da, wa), post(p1, n1, t1, da, wa), post(p1, n1, t1, db, wb))
            # two sunshade blades across the bay, at a third and two thirds of the glass
            for zk in (z0 + 2.05, z0 + 3.05):
                La, Lb = ring(zk), ring(zk + 0.05)
                a0, an = La[i]; b0, bn = La[j]
                a1 = Lb[i][0]; b1 = Lb[j][0]
                quad('g_t_frame', a1 + an * 0.02, b1 + bn * 0.02, b1 + bn * 0.34, a1 + an * 0.34)                 # top
                quad('g_t_frame', a0 + an * 0.34, b0 + bn * 0.34, b0 + bn * 0.02, a0 + an * 0.02)                 # underside
                quad('g_t_frame', a0 + an * 0.34, a1 + an * 0.34, b1 + bn * 0.34, b0 + bn * 0.34)                 # nose
    # the roof deck and the crown: fins that stand 16 m over it, a lit band at their foot, plant, the mast
    top = ring(ROOF)
    c = Vector((TX, TY, ROOF))
    for i in range(NB):
        j = (i + 1) % NB
        tri('g_roof', c, top[i][0], top[j][0])
        hi = ring(ROOF + 16.0)
        p0, n0 = top[i]; p1 = hi[i][0]; n1 = hi[i][1]
        t0 = Vector((-n0.y, n0.x, 0.0)); t1 = Vector((-n1.y, n1.x, 0.0))
        for (da, wa, db, wb) in ((-0.5, -0.08, 0.55, -0.08), (0.55, -0.08, 0.55, 0.08), (0.55, 0.08, -0.5, 0.08), (-0.5, 0.08, -0.5, -0.08)):
            quad('g_t_frame', p0 + n0 * db + t0 * wb, p0 + n0 * da + t0 * wa, p1 + n1 * da + t1 * wa, p1 + n1 * db + t1 * wb)
        band0, band1 = ring(ROOF + 0.3, -0.4), ring(ROOF + 2.6, -0.4)
        quad('g_t_crown', band0[i][0], band0[j][0], band1[j][0], band1[i][0])
        top2 = ring(ROOF + 16.0, 0.3)
        quad('g_t_frame', hi[i][0] - Vector((0, 0, 0.5)), hi[j][0] - Vector((0, 0, 0.5)), top2[j][0], top2[i][0])
    box('g_metal', (TX - 9.0, TY - 6.0, ROOF), (TX + 9.0, TY + 6.0, ROOF + 6.0))
    box('g_metal', (TX - 5.0, TY - 12.0, ROOF), (TX + 3.0, TY - 7.0, ROOF + 4.0))
    cyl('g_metal', (TX, TY, ROOF + 6.0), (TX, TY, ROOF + 30.0), 0.9, 12, r1=0.45)
    cyl('g_metal', (TX, TY, ROOF + 30.0), (TX, TY, ROOF + 46.0), 0.30, 8, r1=0.10)
    for z in (ROOF + 16.5, ROOF + 30.2, ROOF + 46.1):
        box('g_neon_r', (TX - 0.5, TY - 0.5, z), (TX + 0.5, TY + 0.5, z + 0.7))
    LIGHTS.append((TX, TY, ROOF + 46.5))


# ------------------------------------------------------------------ the podium and the lobby
LX0, LX1, LY0, LY1 = TX - R0, TX + R0, TY - R0, TY + R0     # the foot's square (its corners are rounded outside)
CORE = TX - 8.0                                            # the core's east wall
CEIL = 11.2


def podium():
    A, B = plan(0.0), plan(POD)
    band0, band1 = plan(POD - 1.1, 0.25), plan(POD, 0.25)
    for i in range(NB):
        j = (i + 1) % NB
        p0, n0 = A[i]; p1, n1 = B[i]; q0 = A[j][0]; q1 = B[j][0]
        side, k = i // 16, i % 16
        corner = k >= 12
        door = (side == 0 and k in (5, 6))                 # the two middle bays of the east side
        west = side == 2
        # a bronze fin on every post, 60 cm proud, full height
        t0 = Vector((-n0.y, n0.x, 0.0))
        for (da, wa, db, wb) in ((0.0, -0.09, 0.50, -0.09), (0.50, -0.09, 0.60, -0.03), (0.60, -0.03, 0.60, 0.03), (0.60, 0.03, 0.50, 0.09), (0.50, 0.09, 0.0, 0.09)):
            f0 = p0 + Vector((0, 0, 3.6)) if (side == 0 and k == 6) else p0       # (the post in the middle of the doorway: its fin starts over the portal - it stood in the way in)
            quad('g_t_frame', f0 + n0 * db + t0 * wb, f0 + n0 * da + t0 * wa, p1 + n0 * da + t0 * wa, p1 + n0 * db + t0 * wb)
        # the stone band under the first floor of glass
        quad('g_t_stone', band0[i][0], band0[j][0], band1[j][0], band1[i][0])
        quad('g_t_stone', B[i][0] - Vector((0, 0, 1.1)), B[j][0] - Vector((0, 0, 1.1)), band0[j][0], band0[i][0])
        quad('g_t_stone', band1[i][0], band1[j][0], B[j][0], B[i][0])
        hi = POD - 1.1
        if corner or west:                                 # stone: the corners, and the back of the house
            quad('g_t_stone', p0, q0, q0 + Vector((0, 0, hi)), p0 + Vector((0, 0, hi)))
            quad('g_t_stone', q0 + n0 * -0.4, p0 + n0 * -0.4, p0 + n0 * -0.4 + Vector((0, 0, hi)), q0 + n0 * -0.4 + Vector((0, 0, hi)))
        elif door:                                         # open to 3.4 m, glass over it
            quad2('g_glass', p0 + Vector((0, 0, 3.4)), q0 + Vector((0, 0, 3.4)), q0 + Vector((0, 0, hi)), p0 + Vector((0, 0, hi)))
        else:                                              # glass from a 45 cm stone kerb up, a transom at 3.4 m
            quad('g_t_stone', p0, q0, q0 + Vector((0, 0, 0.45)), p0 + Vector((0, 0, 0.45)))
            quad('g_t_stone', q0 + n0 * -0.25, p0 + n0 * -0.25, p0 + n0 * -0.25 + Vector((0, 0, 0.45)), q0 + n0 * -0.25 + Vector((0, 0, 0.45)))
            quad('g_t_stone', p0 + Vector((0, 0, 0.45)), q0 + Vector((0, 0, 0.45)), q0 + n0 * -0.25 + Vector((0, 0, 0.45)), p0 + n0 * -0.25 + Vector((0, 0, 0.45)))
            quad2('g_glass', p0 + Vector((0, 0, 0.45)), q0 + Vector((0, 0, 0.45)), q0 + Vector((0, 0, hi)), p0 + Vector((0, 0, hi)))
            m0, m1 = p0 + Vector((0, 0, 3.4)), q0 + Vector((0, 0, 3.4))
            quad('g_t_frame', m0 + n0 * 0.08 - Vector((0, 0, 0.06)), m1 + n0 * 0.08 - Vector((0, 0, 0.06)), m1 + n0 * 0.08 + Vector((0, 0, 0.06)), m0 + n0 * 0.08 + Vector((0, 0, 0.06)))
        if not door:                                       # what the player bumps into: the wall, bay by bay
            lo = Vector((min(p0.x, q0.x), min(p0.y, q0.y), 0.0)); hh = Vector((max(p0.x, q0.x), max(p0.y, q0.y), POD))
            pad = 0.18
            collide((lo.x - pad, lo.y - pad, 0.0), (hh.x + pad, hh.y + pad, POD))
    # the portal: a bronze frame round the doorway, 60 cm deep, and a glass canopy on brass arms
    x = LX1
    box('g_t_frame', (x - 0.15, -2.95, 0.0), (x + 0.75, -2.75, 3.6))
    box('g_t_frame', (x - 0.15, 2.75, 0.0), (x + 0.75, 2.95, 3.6))
    box('g_t_frame', (x - 0.15, -2.95, 3.4), (x + 0.75, 2.95, 3.6))
    quad2('g_glass', (x + 0.6, -6.0, 4.3), (x + 7.5, -6.0, 3.9), (x + 7.5, 6.0, 3.9), (x + 0.6, 6.0, 4.3))
    for y in (-5.6, -1.9, 1.9, 5.6):
        box('g_t_brass', (x + 0.5, y - 0.06, 4.05), (x + 7.6, y + 0.06, 4.25))
        cyl('g_t_brass', (x + 0.6, y, 7.2), (x + 6.6, y, 4.25), 0.035, 8)
    text('g_t_brass', 'VIBE TOWER', 0.95, (x + 0.68, 0.0, 5.0), 'E', depth=0.06)
    # THE DOORS (2026-12-04; the doorway was a bare gap 5.5 m wide): fixed glass at both sides, a transom with the
    # track at 2.7 m, glass over it, and two automatic sliding leaves of the door kit (`slide_tall`) that part
    # in the middle and run behind the side glass.
    for (a, b) in ((-2.76, -1.4), (1.4, 2.76)):
        quad2('g_glass', (x, a, FL), (x, b, FL), (x, b, 2.7), (x, a, 2.7))
        box('g_t_frame', (x - 0.05, a, FL - 0.02), (x + 0.05, b, FL + 0.06))
        collide((x - 0.1, a, 0.0), (x + 0.1, b, 3.4))
    for yy in (-1.4, 1.4): box('g_t_frame', (x - 0.05, yy - 0.04, FL), (x + 0.05, yy + 0.04, 2.7))
    box('g_t_frame', (x - 0.16, -2.76, 2.7), (x + 0.08, 2.76, 2.84))
    box('g_lcd', (x + 0.08, -0.12, 2.74), (x + 0.09, 0.12, 2.80))                    # (the sensor's eye)
    quad2('g_glass', (x, -2.76, 2.84), (x, 2.76, 2.84), (x, 2.76, 3.4), (x, -2.76, 3.4))
    collide((x - 0.1, -2.76, 2.7), (x + 0.1, 2.76, 3.4))
    put_pair('slide_tall', 'l', AUTO | NPC, (x - 0.10, 0.0, FL), 90.0, 1.4, 2.68, 1.36, 0.9, 0, 'white')
    SHELTERS.append((LX0, LY0, LX1 + 7.5, LY1, POD))

    # ---- inside: the floor, the ceiling, the core
    box('g_t_marble', (LX0 + 0.3, LY0 + 0.3, DEEP), (LX1 - 0.3, LY1 - 0.3, FL))
    PADS.append((LX0 + 0.3, LY0 + 0.3, LX1 - 0.3, LY1 - 0.3, FL, FL))      # (the game makes it solid: rocket.cpp paved_colliders - else one stood on the plaza's 0.20 under it)
    for (a, b) in (((CORE + 2.0, LY0 + 3.0), (LX1 - 3.0, LY0 + 3.5)), ((CORE + 2.0, LY1 - 3.5), (LX1 - 3.0, LY1 - 3.0)),
                   ((CORE + 2.0, LY0 + 3.0), (CORE + 2.5, LY1 - 3.0)), ((LX1 - 3.5, LY0 + 3.0), (LX1 - 3.0, LY1 - 3.0)),
                   ((CORE + 2.0, -0.25), (LX1 - 3.0, 0.25)), ((TX + 6.0, LY0 + 3.0), (TX + 6.5, LY1 - 3.0))):
        box('g_t_stone', (a[0], a[1], FL), (b[0], b[1], FL + 0.006))
    box('g_ceiling', (LX0 + 0.3, LY0 + 0.3, CEIL), (LX1 - 0.3, LY1 - 0.3, POD - 0.2))
    # (lit coves round the ceiling's edge and across it)
    for (a, b) in (((CORE + 1.0, LY0 + 1.4), (LX1 - 1.4, LY0 + 1.9)), ((CORE + 1.0, LY1 - 1.9), (LX1 - 1.4, LY1 - 1.4)),
                   ((LX1 - 1.9, LY0 + 1.4), (LX1 - 1.4, LY1 - 1.4)), ((CORE + 1.0, -7.3), (LX1 - 2.0, -7.0)), ((CORE + 1.0, 7.0), (LX1 - 2.0, 7.3))):
        box('g_light', (a[0], a[1], CEIL - 0.05), (b[0], b[1], CEIL))
    # the core: a stone block from the west wall to CORE, the lifts in its east face
    box('g_t_stone', (LX0 + 0.3, LY0 + 0.3, FL), (CORE, LY1 - 0.3, CEIL), col=True)
    for k in range(6):                                     # six lifts, three each side of the onyx wall
        y = (-17.5 + 3.6 * k) if k < 3 else (10.3 + 3.6 * (k - 3))
        box('g_t_brass', (CORE, y - 0.12, FL), (CORE + 0.10, y, 2.75))
        box('g_t_brass', (CORE, y + 2.2, FL), (CORE + 0.10, y + 2.32, 2.75))
        box('g_t_brass', (CORE, y - 0.12, 2.63), (CORE + 0.10, y + 2.32, 2.75))
        box('g_steel', (CORE, y, FL), (CORE + 0.04, y + 1.08, 2.63))
        box('g_steel', (CORE, y + 1.12, FL), (CORE + 0.04, y + 2.2, 2.63))
        box('g_lcd', (CORE + 0.02, y + 0.85, 2.85), (CORE + 0.06, y + 1.35, 3.0))
        box('g_t_brass', (CORE + 0.02, y + 2.5, 1.05), (CORE + 0.07, y + 2.62, 1.30))
    # the onyx wall behind the desk: lit stone, 12 m wide, to the ceiling, in brass-framed panels
    for i in range(6):
        for j in range(5):
            y0 = -6.0 + 2.0 * i; z0 = 1.1 + 2.0 * j
            box('g_t_onyx', (CORE, y0 + 0.04, z0 + 0.04), (CORE + 0.06, y0 + 1.96, z0 + 1.96))
    for i in range(7): box('g_t_brass', (CORE, -6.04 + 2.0 * i, 1.1), (CORE + 0.09, -5.96 + 2.0 * i, 11.1))
    for j in range(6): box('g_t_brass', (CORE, -6.0, 1.06 + 2.0 * j), (CORE + 0.09, 6.0, 1.14 + 2.0 * j))
    LIGHTS.append((CORE + 2.5, 0.0, 6.0))
    # the reception desk: stone, 10 m long, a brass band and a lit foot
    dx = CORE + 3.2
    box('g_t_stone', (dx, -5.0, FL + 0.10), (dx + 1.0, 5.0, 1.12), col=True)
    box('g_t_marble', (dx - 0.06, -5.1, 1.12), (dx + 1.12, 5.1, 1.17))
    box('g_t_brass', (dx + 1.0, -5.0, 0.72), (dx + 1.015, 5.0, 0.80))
    box('g_light', (dx + 0.05, -4.95, FL), (dx + 0.95, 4.95, FL + 0.10))
    for y in (-3.0, 0.0, 3.0):
        box('g_black', (dx + 0.25, y - 0.28, 1.17), (dx + 0.29, y + 0.28, 1.52))
        box('g_lcd', (dx + 0.245, y - 0.26, 1.20), (dx + 0.25, y + 0.26, 1.50))
    # four columns: stone on a brass foot, a brass collar under the ceiling
    for (cx, cy) in ((TX + 6.0, -11.0), (TX + 6.0, 11.0), (TX + 16.0, -11.0), (TX + 16.0, 11.0)):
        box('g_t_stone', (cx - 0.7, cy - 0.7, FL + 0.3), (cx + 0.7, cy + 0.7, CEIL - 0.3), col=True)
        box('g_t_brass', (cx - 0.76, cy - 0.76, FL), (cx + 0.76, cy + 0.76, FL + 0.3))
        box('g_t_brass', (cx - 0.76, cy - 0.76, CEIL - 0.3), (cx + 0.76, cy + 0.76, CEIL))
    # three ring chandeliers: brass hoops with a lit inner face, on rods
    for (cx, cy, r, z) in ((TX + 11.0, 0.0, 3.2, 6.6), (TX + 11.0, -13.5, 2.2, 7.4), (TX + 11.0, 13.5, 2.2, 7.4)):
        n = 40
        for k in range(n):
            a0, a1 = TAU * k / n, TAU * (k + 1) / n
            def P(a, rr, zz): return (cx + rr * math.cos(a), cy + rr * math.sin(a), zz)
            quad('g_t_brass', P(a0, r + 0.06, z), P(a1, r + 0.06, z), P(a1, r + 0.06, z + 0.22), P(a0, r + 0.06, z + 0.22))
            quad('g_t_brass', P(a0, r - 0.06, z + 0.22), P(a1, r - 0.06, z + 0.22), P(a1, r + 0.06, z + 0.22), P(a0, r + 0.06, z + 0.22))
            quad('g_light', P(a1, r - 0.06, z), P(a0, r - 0.06, z), P(a0, r - 0.06, z + 0.22), P(a1, r - 0.06, z + 0.22))
            quad('g_light', P(a1, r + 0.06, z), P(a0, r + 0.06, z), P(a0, r - 0.06, z), P(a1, r - 0.06, z))
        for k in range(4):
            a = TAU * (k + 0.5) / 4
            cyl('g_t_brass', (cx + r * math.cos(a), cy + r * math.sin(a), z + 0.22), (cx + 0.3 * math.cos(a), cy + 0.3 * math.sin(a), CEIL), 0.015, 6)
        LIGHTS.append((cx, cy, z - 0.4))
    # two lounges: a rug, two sofas face to face, armchairs, a low stone table, planters
    for sy in (-1.0, 1.0):
        cy = sy * 13.5; cx = TX + 13.0
        box('g_t_rug', (cx - 4.2, cy - 3.2, FL), (cx + 4.2, cy + 3.2, FL + 0.012))
        for sx in (-1.0, 1.0):
            x0 = cx + sx * 2.6
            box('g_t_leather', (x0 - 0.50, cy - 1.5, FL + 0.12), (x0 + 0.50, cy + 1.5, FL + 0.44), col=True)
            box('g_t_leather', (x0 + sx * 0.30, cy - 1.5, FL + 0.44), (x0 + sx * 0.50, cy + 1.5, FL + 0.86))
            for e in (-1.5, 1.32):
                box('g_t_leather', (x0 - 0.50, cy + e, FL + 0.44), (x0 + 0.50, cy + e + 0.18, FL + 0.64))
            for (lx, ly) in ((-0.42, -1.4), (0.42, -1.4), (-0.42, 1.4), (0.42, 1.4)):
                box('g_t_brass', (x0 + lx - 0.03, cy + ly - 0.03, FL), (x0 + lx + 0.03, cy + ly + 0.03, FL + 0.12))
        box('g_t_stone', (cx - 0.8, cy - 0.5, FL + 0.30), (cx + 0.8, cy + 0.5, FL + 0.36))
        for (lx, ly) in ((-0.7, -0.4), (0.7, -0.4), (-0.7, 0.4), (0.7, 0.4)):
            box('g_t_brass', (cx + lx - 0.02, cy + ly - 0.02, FL), (cx + lx + 0.02, cy + ly + 0.02, FL + 0.30))
        for px in (cx - 5.4, cx + 5.4):
            box('g_t_stone', (px - 0.45, cy - 0.45, FL), (px + 0.45, cy + 0.45, FL + 0.80), col=True)
            box('g_soil', (px - 0.40, cy - 0.40, FL + 0.78), (px + 0.40, cy + 0.40, FL + 0.81))
            POTS.append(('palm' if px > cx else 'any', px, cy, FL + 0.81, 0.40, True))      # (planted by the game: garden.h)
            for k in range(9): RNG.random()      # (the draws the old stalks took: what follows stays where it was)
        LIGHTS.append((cx, cy, 4.5))


# ------------------------------------------------------------------ the plaza and the car park
CPX0, CPX1, CPY0, CPY1 = 4.0, 104.0, -70.0, 70.0


def mast(x, y, h=9.0):
    cyl('g_metal', (x, y, ASPH), (x, y, h), 0.09, 8, r1=0.06)
    for sx in (-1.0, 1.0):
        box('g_metal', (x + sx * 0.05, y - 0.05, h - 0.12), (x + sx * 1.3, y + 0.05, h - 0.04))
        box('g_light', (x + sx * 0.9, y - 0.14, h - 0.16), (x + sx * 1.35, y + 0.14, h - 0.12))
        LIGHTS.append((x + sx * 1.1, y, h - 0.3))
    collide((x - 0.12, y - 0.12, 0.0), (x + 0.12, y + 0.12, 2.5))


def site():
    # the plaza: pavers from the tower's foot to the car park, a strip round the tower
    box('g_paver', (PX0 + 2.0, PY0 + 4.0, DEEP), (CPX0, PY1 - 4.0, WALK))
    PADS.append((PX0 + 2.0, PY0 + 4.0, CPX0, PY1 - 4.0, WALK, WALK))
    # (the way from the door to the car park: a dark band of stone, bollards with lights)
    box('g_t_stone', (LX1 + 0.4, -3.0, WALK), (CPX0, 3.0, WALK + 0.006))
    for x in (LX1 + 8.0, LX1 + 14.0, LX1 + 20.0):
        for y in (-3.6, 3.6):
            cyl('g_t_frame', (x, y, WALK), (x, y, WALK + 0.9), 0.09, 10)
            box('g_light', (x - 0.07, y - 0.07, WALK + 0.9), (x + 0.07, y + 0.07, WALK + 0.96))
            collide((x - 0.1, y - 0.1, 0.0), (x + 0.1, y + 0.1, 1.0))
    # (planters along the plaza's north and south, a bench before each)
    for y in (PY0 + 9.0, PY1 - 9.0):
        for x in (-24.0, -14.0, -4.0):
            box('g_t_stone', (x - 3.5, y - 1.5, WALK), (x + 3.5, y + 1.5, WALK + 0.55), col=True)
            box('g_soil', (x - 3.3, y - 1.3, WALK + 0.53), (x + 3.3, y + 1.3, WALK + 0.56))
            PLANTERS.append((x - 3.3, y - 1.3, x + 3.3, y + 1.3, WALK + 0.56, False, 'mixed'))      # (planted by the game: garden.h)
            for k in range(26 * 4): RNG.random()
            s = 1.0 if y < 0 else -1.0
            box('g_wood', (x - 1.2, y + s * 2.0, WALK + 0.42), (x + 1.2, y + s * 2.5, WALK + 0.48))
            for e in (-1.0, 1.0): box('g_t_frame', (x + e * 1.0 - 0.04, y + s * 2.05, WALK), (x + e * 1.0 + 0.04, y + s * 2.45, WALK + 0.42))
    # the car park: asphalt, a kerb round it, six double rows of bays (5 x 2.5 m), aisles of 7 m
    box('g_asphalt', (CPX0, CPY0, DEEP), (CPX1, CPY1, ASPH))
    PADS.append((CPX0, CPY0, CPX1, CPY1, ASPH, ASPH))
    for (a, b) in (((CPX0, CPY0 - 0.3), (CPX1, CPY0)), ((CPX0, CPY1), (CPX1, CPY1 + 0.3)), ((CPX1, CPY0), (CPX1 + 0.3, -5.0)), ((CPX1, 5.0), (CPX1 + 0.3, CPY1))):
        box('g_kerb', (a[0], a[1], DEEP), (b[0], b[1], ASPH + 0.14), col=True)
    bays = 0
    for r in range(6):
        xr = CPX0 + 9.5 + 15.5 * r                           # the row's spine
        box('g_line', (xr - 0.06, CPY0 + 6.0, ASPH), (xr + 0.06, CPY1 - 6.0, ASPH + 0.05))
        y = CPY0 + 6.0
        while y <= CPY1 - 6.0 + 1e-3:
            if abs(y) > 4.6 or True:
                box('g_line', (xr - 5.0, y - 0.06, ASPH), (xr + 5.0, y + 0.06, ASPH + 0.05))
            y += 2.5
        bays += 2 * int((CPY1 - CPY0 - 12.0) / 2.5)
        for y in (CPY0 + 12.0, 0.0, CPY1 - 12.0):
            mast(xr, y)
    # (the gate: the kerb is open for 10 m at the east edge; an arrow each way, a stop line)
    box('g_line', (CPX1 - 1.2, -5.0, ASPH), (CPX1 - 0.9, 0.0, ASPH + 0.05))
    text('g_line', 'IN', 1.6, (CPX1 - 6.0, 2.6, ASPH + 0.05), 'U', depth=0.004)
    text('g_line', 'OUT', 1.6, (CPX1 - 6.0, -2.6, ASPH + 0.05), 'U', depth=0.004)
    # (the drop-off: a lay-by of asphalt before the door)
    box('g_asphalt', (LX1 + 22.0, -16.0, 0.0), (CPX0, 16.0, ASPH + 0.15))
    NOGRASS.append((PX0, PY0, PX1, PY1))
    print('TOWER car park:', bays, 'bays')


shaft()
podium()
site()

tris = sum(len(v) // 3 for v in G.values())
with open(os.path.join(os.path.dirname(OUT), 'places', 'tower', 'tower.mesh'), 'w') as f:      # (the place package tower since 2026-12-10)
    for g, v in G.items():
        if not v: continue
        f.write('mesh %s %d\n' % (g, len(v) // 3))
        for p, n, uv in v:
            f.write('%.4f %.4f %.4f %.3f %.3f %.3f %.4f %.4f\n' % (p.x, p.z, -p.y, n.x, n.z, -n.y, uv[0], uv[1]))
with open(os.path.join(os.path.dirname(OUT), 'places', 'tower', 'tower.col'), 'w') as f:
    f.write('# tower.mesh: colliders, lights, shelters, no-grass rectangles, paved pads - game space (x east, y up, z south), from its origin\n')
    for lo, hi in COL:
        f.write('box %.3f %.3f %.3f %.3f %.3f %.3f\n' % (lo[0], lo[2], -hi[1], hi[0], hi[2], -lo[1]))
    for p in LIGHTS:
        f.write(('lightin %.3f %.3f %.3f 1.6\n' if (p[2] < 11.0 and p[0] < -28.0) else 'light %.3f %.3f %.3f\n') % (p[0], p[2], -p[1]))      # (the lobby's lamps: by day too - the manifest's `roomlights .. day`)
    for (x0, y0, x1, y1, top) in SHELTERS:
        f.write('shelter %.3f %.3f %.3f %.3f %.3f 6\n' % (x0, -y1, x1, -y0, top))
    for (x0, y0, x1, y1) in NOGRASS:
        f.write('nograss %.3f %.3f %.3f %.3f\n' % (x0, -y1, x1, -y0))
    for (x0, y0, x1, y1, h0, h1) in PADS:
        f.write('pad %.3f %.3f %.3f %.3f %.3f %.3f\n' % (x0, -y1, x1, -y0, h0, h1))
    for (x0, y0, x1, y1, z, inside, style) in PLANTERS:      # (src/engine/garden.h plants them)
        f.write('planter %.3f %.3f %.3f %.3f %.3f %s %s\n' % (x0, -y1, x1, -y0, z, 'in' if inside else 'out', style))
    for (kind, x, y, z, r, inside) in POTS:
        f.write('pot %s %.3f %.3f %.3f %.3f %s\n' % (kind, x, z, -y, r, 'in' if inside else 'out'))

write_doors(os.path.join(OUT, 'tower.doors'), "the tower's doors (tools/tower/make_tower.py)")
col = bpy.data.collections.new('tower'); bpy.context.scene.collection.children.link(col)
for g, v in G.items():
    if not v: continue
    me = bpy.data.meshes.new('tw_' + g)
    me.from_pydata([tuple(p) for p, _, _ in v], [], [(i, i + 1, i + 2) for i in range(0, len(v), 3)])
    me.update()
    col.objects.link(bpy.data.objects.new('tw_' + g, me))
bpy.ops.wm.save_as_mainfile(filepath=os.path.join(OUT, 'tower.blend'))
print('TOWER', tris, 'triangles;', {g: len(v) // 3 for g, v in G.items()}, 'colliders', len(COL), 'lights', len(LIGHTS))
