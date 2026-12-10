# Builds the senior officers' houses by the launch pad in Blender and exports them for the game:
#   blender -b --python tools/houses/make_houses.py
# Output (assets/houses/): houses.mesh (one block per material: "mesh <name> <triangles>", then
# position, normal, uv in metres per vertex), houses.col (colliders "box", lights "light",
# roofs "shelter x0 z0 x1 z1 top", no-grass rectangles "nograss", paved ground a car drives on
# "pad x0 z0 x1 z1 h0 h1"), houses.blend (the same geometry, to look at).
#
# (2026-11-29, the owner: "add buildings where the higher tier officers live. they have their own
#  house with a view on the sea. private parking spot. make it in blender".)
#
# WHERE: on the launch terrace (level 36.0), the strip north of the pavilion and of the car park -
# game x 1572 .. 1646, z 676 .. 724. The origin is game (1600, 36, 698). The sea lies to the
# east, beyond the coast road, 16 m below.
#
# THE DESIGN: four villas in echelon - each 18 m east of the last and 9 m further north, so every
# one looks east and south-east past its neighbour, over the car park and the road, to the
# sea. A villa: two storeys, 13 x 10 m. The ground floor is board-marked concrete and glass - a
# living room open to a timber terrace on the east; the upper floor is a timber-clad box that
# reaches 2.4 m out over the terrace (the bedroom, with a glazed east wall and a balcony under
# the roof's overhang). A flat dark roof with a deep eave. On the south side a carport under
# the upper floor's overhang, a paved pad for one car - the private parking - and a drive to
# the lane that runs along the strip's south edge and joins the car park.
#
# Blender space: X east, Y north, Z up. Game space: x = X, y = Z, z = -Y.
import bpy, math, os, random
from mathutils import Vector

bpy.ops.wm.read_factory_settings(use_empty=True)
OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), 'assets', 'houses')
os.makedirs(OUT, exist_ok=True)
TAU = 2.0 * math.pi
RNG = random.Random(11)

G = {}; COL = []; LIGHTS = []; LIGHTS_IN = []; SHELTERS = []; NOGRASS = []; PADS = []      # (LIGHTS_IN: the rooms' ceiling lamps - they light the rooms by day too)
PLANTERS = []; POTS = []     # beds and pots the game plants (src/engine/garden.h): (x0, y0, x1, y1, soil z, inside, style), (kind, x, y, soil z, radius, inside)

CONC, WOOD, GLASS, ROOF, STEEL, WALL, FLOOR = 'o_concrete', 'o_wood', 'o_glass', 'o_roof', 'o_steel', 'o_wall', 'o_floor'
ASPH, PAVER, BLACK, WHITE, LIGHT, SEAT, FABRIC, PLANT, SOIL, DOOR, CHROME = 'g_asphalt', 'g_paver', 'o_black', 'o_white', 'o_light', 'g_seat', 'o_fabric', 'o_plant', 'o_soil', 'g_door', 'g_chrome'


def planar_uv(p, n):
    if abs(n.z) > 0.95: t, b = Vector((1, 0, 0)), Vector((0, 1, 0))
    else:
        t = Vector((0, 0, 1)).cross(n).normalized()
        b = n.cross(t).normalized()
    return (p.dot(t), -p.dot(b))


def tri(g, a, b, c, n=None):
    a, b, c = Vector(a), Vector(b), Vector(c)
    fn = (b - a).cross(c - a)
    if fn.length < 1e-10: return
    fn.normalize()
    N = [fn, fn, fn] if n is None else [Vector(x).normalized() for x in n]
    G.setdefault(g, []).extend([(a, N[0], planar_uv(a, fn)), (b, N[1], planar_uv(b, fn)), (c, N[2], planar_uv(c, fn))])


def quad(g, a, b, c, d): tri(g, a, b, c); tri(g, a, c, d)
def quad2(g, a, b, c, d): quad(g, a, b, c, d); quad(g, d, c, b, a)


def box(g, lo, hi, col=False):
    x0, y0, z0 = [min(a, b) for a, b in zip(lo, hi)]; x1, y1, z1 = [max(a, b) for a, b in zip(lo, hi)]
    quad(g, (x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1))
    quad(g, (x0, y1, z0), (x1, y1, z0), (x1, y0, z0), (x0, y0, z0))
    quad(g, (x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1))
    quad(g, (x1, y1, z0), (x0, y1, z0), (x0, y1, z1), (x1, y1, z1))
    quad(g, (x1, y0, z0), (x1, y1, z0), (x1, y1, z1), (x1, y0, z1))
    quad(g, (x0, y1, z0), (x0, y0, z0), (x0, y0, z1), (x0, y1, z1))
    if col: COL.append(((x0, y0, z0), (x1, y1, z1)))


def cyl(g, p0, p1, r, seg=10, caps=True):
    p0, p1 = Vector(p0), Vector(p1)
    ax = (p1 - p0).normalized()
    u = ax.cross(Vector((0, 0, 1)))
    if u.length < 1e-4: u = ax.cross(Vector((1, 0, 0)))
    u.normalize(); v = ax.cross(u)
    ring = [(u * math.cos(TAU * i / seg) + v * math.sin(TAU * i / seg)) for i in range(seg)]
    for i in range(seg):
        a, b = ring[i], ring[(i + 1) % seg]
        tri(g, p0 + a * r, p0 + b * r, p1 + b * r, (a, b, b)); tri(g, p0 + a * r, p1 + b * r, p1 + a * r, (a, b, a))
        if caps:
            tri(g, p0, p0 + b * r, p0 + a * r); tri(g, p1, p1 + a * r, p1 + b * r)


def ball(g, c, r, sz=1.0, seg=8, rings=5):
    c = Vector(c)
    def P(i, j):
        th = math.pi * j / rings; ph = TAU * i / seg
        return Vector((r * math.sin(th) * math.cos(ph), r * math.sin(th) * math.sin(ph), r * sz * math.cos(th)))
    for j in range(rings):
        for i in range(seg):
            a, b, c2, d = P(i, j), P(i + 1, j), P(i + 1, j + 1), P(i, j + 1)
            tri(g, c + a, c + d, c + c2, (a, d, c2)); tri(g, c + a, c + c2, c + b, (a, c2, b))


def glass_x(x, y0, y1, z0, z1, n):
    """A glazed wall in the plane X = x: one sheet, slim dark mullions, a head and a sill."""
    quad2(GLASS, (x, y0, z0), (x, y1, z0), (x, y1, z1), (x, y0, z1))
    for i in range(n + 1):
        y = y0 + (y1 - y0) * i / n
        box(BLACK, (x - 0.035, y - 0.03, z0), (x + 0.035, y + 0.03, z1))
    box(BLACK, (x - 0.04, y0, z1 - 0.06), (x + 0.04, y1, z1)); box(BLACK, (x - 0.04, y0, z0), (x + 0.04, y1, z0 + 0.06))
    COL.append(((x - 0.06, min(y0, y1), z0), (x + 0.06, max(y0, y1), z1)))


def glass_y(y, x0, x1, z0, z1, n):
    quad2(GLASS, (x0, y, z0), (x1, y, z0), (x1, y, z1), (x0, y, z1))
    for i in range(n + 1):
        x = x0 + (x1 - x0) * i / n
        box(BLACK, (x - 0.03, y - 0.035, z0), (x + 0.03, y + 0.035, z1))
    box(BLACK, (x0, y - 0.04, z1 - 0.06), (x1, y + 0.04, z1)); box(BLACK, (x0, y - 0.04, z0), (x1, y + 0.04, z0 + 0.06))
    COL.append(((min(x0, x1), y - 0.06, z0), (max(x0, x1), y + 0.06, z1)))


def plant(x, y, z, h=1.3, inside=True):
    """A black pot. Its plant is the game's (src/engine/garden.h): written to houses.col as a pot line."""
    cyl(BLACK, (x, y, z), (x, y, z + 0.42), 0.22, 10); cyl(SOIL, (x, y, z + 0.40), (x, y, z + 0.43), 0.2, 10)
    POTS.append(('any', x, y, z + 0.43, 0.2, inside))
    for k in range(7 * 4): RNG.random()      # (the draws the old green balls took: what follows stays where it was)


def sofa(x, y, z, along_y=True, n=3):
    L = 0.75 * n
    if along_y:
        box(SEAT, (x - 0.45, y - L / 2, z + 0.12), (x + 0.45, y + L / 2, z + 0.42)); box(SEAT, (x - 0.45, y - L / 2, z + 0.42), (x - 0.25, y + L / 2, z + 0.82))
        for s in (-1, 1): box(SEAT, (x - 0.45, y + s * L / 2 - 0.18 * (s > 0), z + 0.12), (x + 0.45, y + s * L / 2 + 0.18 * (s < 0), z + 0.6))
        COL.append(((x - 0.45, y - L / 2, z), (x + 0.45, y + L / 2, z + 0.8)))
    else:
        box(SEAT, (x - L / 2, y - 0.45, z + 0.12), (x + L / 2, y + 0.45, z + 0.42)); box(SEAT, (x - L / 2, y + 0.25, z + 0.42), (x + L / 2, y + 0.45, z + 0.82))
        COL.append(((x - L / 2, y - 0.45, z), (x + L / 2, y + 0.45, z + 0.8)))


DOORS = []
def villa(X, Y, k):
    """One villa: its south-west corner at (X, Y). 13 m east-west, 10 m north-south."""
    W, D = 13.0, 10.0
    F0, F1, R = 0.30, 3.30, 6.30          # the ground floor, the upper floor, the roof's underside
    t = 0.25
    x0, x1, y0, y1 = X, X + W, Y, Y + D
    xe = x1 + 2.4                          # the upper floor reaches out east over the terrace
    # ---- the plinth and the terrace
    box(CONC, (x0 - 0.4, y0 - 0.4, -0.5), (x1 + 0.4, y1 + 0.4, F0), True)
    box(WOOD, (x1 + 0.4, y0 + 0.2, F0 - 0.14), (x1 + 4.6, y1 - 0.2, F0), True)                   # the timber terrace, east
    box(CONC, (x1 + 0.4, y0 + 0.2, -0.5), (x1 + 4.6, y1 - 0.2, F0 - 0.14))
    for s in range(2): box(CONC, (x1 + 4.6 + 0.4 * s, y0 + 2.0, -0.5), (x1 + 5.0 + 0.4 * s, y1 - 2.0, F0 - 0.14 - 0.15 * (s + 1) + 0.15), True)   # two steps down to the grass
    NOGRASS.append((x0 - 1.0, y0 - 1.0, x1 + 5.6, y1 + 1.0))
    # ---- the ground floor: concrete walls north, west and south; the east all glass
    box(FLOOR, (x0 + t, y0 + t, F0), (x1 - t, y1 - t, F0 + 0.012))
    box(CONC, (x0, y1 - t, F0), (x1, y1, F1), True)                                               # north
    box(WALL, (x0 + t, y1 - t - 0.012, F0), (x1 - t, y1 - t, F1 - 0.3))
    box(CONC, (x0, y0 + t, F0), (x0 + t, y1 - t, F1), True)                                       # west
    box(WALL, (x0 + t, y0 + t, F0), (x0 + t + 0.012, y1 - t, F1 - 0.3))
    # south: a wall with the front door and a long low window
    dx = x0 + 6.0
    box(CONC, (x0, y0, F0), (dx, y0 + t, F1), True); box(CONC, (dx + 1.1, y0, F0), (x1, y0 + t, F0 + 1.0), True)
    box(CONC, (dx + 1.1, y0, F0 + 2.3), (x1, y0 + t, F1), True); box(CONC, (dx, y0, F0 + 2.25), (dx + 1.1, y0 + t, F1))
    box(CONC, (x1 - 0.5, y0, F0 + 1.0), (x1, y0 + t, F0 + 2.3), True)
    glass_y(y0 + 0.12, dx + 1.1, x1 - 0.5, F0 + 1.0, F0 + 2.3, 4)
    # the front door (2026-12-04: a door of the world's - src/npc/door.h, tools/doors; shut, it opens inward)
    DOORS.append('door front_g s 8 %.3f %.3f %.3f 0.00 1.040 2.240 95.000 0.90 0 wood 1' % (dx + 0.03, y0 + 0.11, F0))
    box(WALL, (x0 + t, y0 + t, F0), (dx, y0 + t + 0.012, F1 - 0.3))
    glass_x(x1 - 0.1, y0 + 0.3, y1 - 0.3, F0, F1 - 0.3, 6)                                         # east: the living room's glass
    box(CONC, (x1 - t, y0, F0), (x1, y0 + 0.3, F1), True); box(CONC, (x1 - t, y1 - 0.3, F0), (x1, y1, F1), True)
    # ---- the slab between, and the upper floor: a timber box reaching east
    box(CONC, (x0, y0, F1 - 0.3), (xe, y1, F1), False); COL.append(((x0, y0, F1 - 0.3), (xe, y1, F1)))
    box('o_soffit', (x1, y0 + 0.01, F1 - 0.305), (xe, y1 - 0.01, F1 - 0.3))
    for c in ((xe - 0.2, y0 + 0.2), (xe - 0.2, y1 - 0.2)): cyl(STEEL, (c[0], c[1], F0 - 0.14), (c[0], c[1], F1 - 0.3), 0.07, 10)
    for c in ((xe - 0.2, y0 + 0.2), (xe - 0.2, y1 - 0.2)): COL.append(((c[0] - 0.08, c[1] - 0.08, 0.0), (c[0] + 0.08, c[1] + 0.08, F1)))
    box(FLOOR, (x0 + t, y0 + t, F1), (xe - 1.6, y1 - t, F1 + 0.012))
    box(WOOD, (x0, y1 - t, F1), (xe, y1, R), True); box(WALL, (x0 + t, y1 - t - 0.012, F1), (xe - 1.6, y1 - t, R - 0.25))
    box(WOOD, (x0, y0, F1), (x0 + t, y1, R), True); box(WALL, (x0 + t, y0 + t, F1), (x0 + t + 0.012, y1 - t, R - 0.25))
    # south: timber with two windows
    box(WOOD, (x0, y0, F1), (x0 + 2.0, y0 + t, R), True); box(WOOD, (x0 + 4.4, y0, F1), (x0 + 8.0, y0 + t, R), True); box(WOOD, (x0 + 10.4, y0, F1), (xe, y0 + t, R), True)
    for wx in (x0 + 2.0, x0 + 8.0):
        box(WOOD, (wx, y0, F1), (wx + 2.4, y0 + t, F1 + 0.9), True); box(WOOD, (wx, y0, R - 0.5), (wx + 2.4, y0 + t, R), True)
        glass_y(y0 + 0.12, wx, wx + 2.4, F1 + 0.9, R - 0.5, 2)
    box(WALL, (x0 + t, y0 + t, F1), (xe - 1.6, y0 + t + 0.012, F1 + 0.9))
    # east: the bedroom's glass, set 1.6 m back - the balcony - behind a glass balustrade
    glass_x(xe - 1.6, y0 + t, y1 - t, F1, R - 0.25, 6)
    quad2(GLASS, (xe - 0.05, y0 + t, F1), (xe - 0.05, y1 - t, F1), (xe - 0.05, y1 - t, F1 + 1.05), (xe - 0.05, y0 + t, F1 + 1.05))
    box(CHROME, (xe - 0.08, y0 + t, F1 + 1.05), (xe - 0.02, y1 - t, F1 + 1.09)); COL.append(((xe - 0.1, y0, F1), (xe, y1, F1 + 1.1)))
    box(WOOD, (xe - 1.6, y0 + t, F1 - 0.001), (xe, y1 - t, F1 + 0.02))                              # the balcony's deck
    # ---- the roof: a dark slab with a deep eave all round
    box(ROOF, (x0 - 0.9, y0 - 0.9, R), (xe + 1.3, y1 + 0.9, R + 0.28), False); COL.append(((x0, y0, R), (xe, y1, R + 0.28)))
    box('o_soffit', (x0 - 0.88, y0 - 0.88, R - 0.004), (xe + 1.28, y1 + 0.88, R))
    box(WALL, (x0 + t, y0 + t, R - 0.25), (xe - 1.6, y1 - t, R - 0.24))                            # the upper ceiling
    box(WALL, (x0 + t, y0 + t, F1 - 0.31), (x1 - t, y1 - t, F1 - 0.30))                            # the ground floor's ceiling
    SHELTERS.append((x0, y0, xe, y1, R + 0.28))
    # ---- inside, ground floor: a stair on the north wall, a sofa group by the glass, a dining table, a kitchen run on the west
    for s in range(12):
        box(WOOD, (x0 + 1.2 + 0.28 * s, y1 - t - 1.1, F0 + 0.25 * s), (x0 + 1.2 + 0.28 * (s + 1), y1 - t - 0.05, F0 + 0.25 * (s + 1)))
    COL.append(((x0 + 1.2, y1 - t - 1.1, F0), (x0 + 4.6, y1 - t, F1)))
    sofa(x1 - 3.4, y0 + 5.0, F0, True, 3); sofa(x1 - 1.9, y0 + 2.6, F0, False, 2)
    box(WOOD, (x1 - 2.6, y0 + 4.4, F0 + 0.32), (x1 - 1.4, y0 + 5.6, F0 + 0.38), True); box(BLACK, (x1 - 2.5, y0 + 4.5, F0), (x1 - 1.5, y0 + 5.5, F0 + 0.32))
    box(FABRIC, (x1 - 4.4, y0 + 1.8, F0 + 0.012), (x1 - 0.8, y0 + 6.6, F0 + 0.022))                 # a rug
    box(WOOD, (x0 + 5.4, y0 + 6.0, F0 + 0.72), (x0 + 7.8, y0 + 7.1, F0 + 0.76), True)                # the dining table
    for (lx, ly) in ((x0 + 5.5, y0 + 6.1), (x0 + 7.64, y0 + 6.1), (x0 + 5.5, y0 + 6.94), (x0 + 7.64, y0 + 6.94)): box(BLACK, (lx, ly, F0), (lx + 0.06, ly + 0.06, F0 + 0.72))
    for cx in (x0 + 5.9, x0 + 6.6, x0 + 7.3):
        for (cy, bs) in ((y0 + 5.6, -1), (y0 + 7.5, 1)):
            box(SEAT, (cx - 0.22, cy - 0.22, F0 + 0.42), (cx + 0.22, cy + 0.22, F0 + 0.48)); box(SEAT, (cx - 0.22, cy + bs * 0.18, F0 + 0.48), (cx + 0.22, cy + bs * 0.22, F0 + 0.92))
            for (lx, ly) in ((-0.2, -0.2), (0.16, -0.2), (-0.2, 0.16), (0.16, 0.16)): box(BLACK, (cx + lx, cy + ly, F0), (cx + lx + 0.04, cy + ly + 0.04, F0 + 0.42))
    box(WHITE, (x0 + t + 0.02, y0 + 1.0, F0), (x0 + t + 0.65, y0 + 5.2, F0 + 0.9), True); box(BLACK, (x0 + t, y0 + 0.98, F0 + 0.9), (x0 + t + 0.68, y0 + 5.22, F0 + 0.94))
    box(WHITE, (x0 + t + 0.02, y0 + 1.0, F0 + 1.5), (x0 + t + 0.38, y0 + 5.2, F0 + 2.3)); box(CHROME, (x0 + t + 0.2, y0 + 2.6, F0 + 0.94), (x0 + t + 0.55, y0 + 3.3, F0 + 0.96))
    box(WOOD, (x0 + 2.6, y0 + 2.0, F0), (x0 + 3.4, y0 + 4.6, F0 + 0.92), True); box(BLACK, (x0 + 2.55, y0 + 1.95, F0 + 0.92), (x0 + 3.45, y0 + 4.65, F0 + 0.96))   # the island
    plant(x1 - 0.9, y1 - 1.0, F0); plant(x0 + 4.9, y0 + 0.9, F0, 1.0)
    # ---- inside, upper floor: a bed facing the glass, a wardrobe wall, a desk
    bx = xe - 5.6
    box(WOOD, (bx, y0 + 3.6, F1 + 0.012), (bx + 2.1, y0 + 5.6, F1 + 0.3), True); box(WHITE, (bx + 0.05, y0 + 3.65, F1 + 0.3), (bx + 2.05, y0 + 5.55, F1 + 0.5))
    box(WOOD, (bx - 0.08, y0 + 3.5, F1), (bx, y0 + 5.7, F1 + 1.1)); box(FABRIC, (bx + 1.0, y0 + 3.65, F1 + 0.5), (bx + 2.05, y0 + 5.55, F1 + 0.54))
    for py in (y0 + 3.9, y0 + 4.9): box(WHITE, (bx + 0.1, py, F1 + 0.5), (bx + 0.6, py + 0.6, F1 + 0.6))
    box(WOOD, (x0 + t + 0.02, y0 + 0.6, F1), (x0 + t + 0.62, y1 - 3.0, R - 0.25), True)                 # wardrobes along the west wall
    box(WOOD, (x0 + 4.0, y1 - t - 0.7, F1 + 0.72), (x0 + 6.2, y1 - t - 0.02, F1 + 0.76), True); box(SEAT, (x0 + 4.8, y1 - 1.6, F1 + 0.42), (x0 + 5.3, y1 - 1.1, F1 + 0.48))
    box(BLACK, (x0 + 4.9, y1 - t - 0.12, F1 + 0.9), (x0 + 5.5, y1 - t - 0.08, F1 + 1.3)); box('o_screen_b', (x0 + 4.92, y1 - t - 0.125, F1 + 0.92), (x0 + 5.48, y1 - t - 0.12, F1 + 1.28))
    # ---- lights: ceiling panels in both floors, a lamp by the door, two on the terrace
    for (lx, ly, lz) in ((x0 + 4.0, y0 + 5.0, F1 - 0.32), (x1 - 3.0, y0 + 5.0, F1 - 0.32), (x0 + 4.0, y0 + 5.0, R - 0.26), (xe - 4.6, y0 + 5.0, R - 0.26)):
        box(LIGHT, (lx - 0.5, ly - 0.25, lz - 0.02), (lx + 0.5, ly + 0.25, lz)); LIGHTS_IN.append((lx, ly, lz - 0.35))
    box('o_lamp', (dx + 1.3, y0 - 0.08, F0 + 2.0), (dx + 1.45, y0, F0 + 2.25)); LIGHTS.append((dx + 1.4, y0 - 0.5, F0 + 2.1))
    # ---- on the terrace: two loungers and a low table, planters at its corners
    for ly in (y0 + 2.6, y0 + 4.2):
        box(WOOD, (x1 + 1.9, ly, F0 + 0.22), (x1 + 3.7, ly + 0.7, F0 + 0.30)); box(WHITE, (x1 + 1.95, ly + 0.04, F0 + 0.30), (x1 + 3.65, ly + 0.66, F0 + 0.38))
        quad2(WOOD, (x1 + 1.9, ly, F0 + 0.30), (x1 + 1.9, ly + 0.7, F0 + 0.30), (x1 + 1.45, ly + 0.7, F0 + 0.85), (x1 + 1.45, ly, F0 + 0.85))
        for lx in (x1 + 2.0, x1 + 3.6): box(BLACK, (lx, ly + 0.05, F0), (lx + 0.05, ly + 0.65, F0 + 0.22))
        COL.append(((x1 + 1.45, ly, F0), (x1 + 3.7, ly + 0.7, F0 + 0.5)))
    plant(x1 + 4.1, y0 + 0.8, F0, 1.1, inside=False); plant(x1 + 4.1, y1 - 0.8, F0, 1.1, inside=False)
    # ---- THE PRIVATE PARKING: a paved pad south of the house under a timber-and-steel carport, a number on a post
    px0, px1, py0, py1 = x0 + 1.6, x0 + 5.4, y0 - 6.4, y0 - 0.4
    box(PAVER, (px0, py0, -0.3), (px1, py1, 0.10)); PADS.append((px0, py0, px1, py1, 0.10, 0.10)); NOGRASS.append((px0 - 0.3, py0 - 0.3, px1 + 0.3, py1 + 0.3))
    for (cx, cy) in ((px0 + 0.1, py0 + 0.3), (px1 - 0.1, py0 + 0.3), (px0 + 0.1, py1 - 0.3), (px1 - 0.1, py1 - 0.3)):
        cyl(STEEL, (cx, cy, 0.10), (cx, cy, 2.7), 0.05, 8); COL.append(((cx - 0.06, cy - 0.06, 0.0), (cx + 0.06, cy + 0.06, 2.7)))
    box(ROOF, (px0 - 0.3, py0 - 0.2, 2.7), (px1 + 0.3, py1 + 0.4, 2.82)); box(WOOD, (px0 - 0.28, py0 - 0.18, 2.66), (px1 + 0.28, py1 + 0.38, 2.7))
    SHELTERS.append((px0 - 0.3, py0 - 0.2, px1 + 0.3, py1 + 0.4, 2.82))
    box('o_lamp', (px0 + 1.5, py0 + 2.8, 2.63), (px0 + 2.3, py0 + 3.2, 2.66)); LIGHTS.append((px0 + 1.9, py0 + 3.0, 2.3))
    box(WHITE, (px1 + 0.5, py0 + 0.2, 0.0), (px1 + 0.58, py0 + 0.28, 1.1)); box(BLACK, (px1 + 0.42, py0 + 0.19, 0.8), (px1 + 0.66, py0 + 0.2, 1.1))   # the house's number post
    # a path of pavers from the pad to the front door
    box(PAVER, (px1, y0 - 1.6, -0.3), (dx + 1.3, y0 - 0.4, 0.08)); NOGRASS.append((px1, y0 - 1.9, dx + 1.6, y0 - 0.1))
    # the drive: from the pad south to the lane
    box(ASPH, (px0 + 0.3, LANE_Y1, -0.3), (px1 - 0.3, py0, 0.10)); PADS.append((px0 + 0.3, LANE_Y1, px1 - 0.3, py0, 0.10, 0.10)); NOGRASS.append((px0, LANE_Y1, px1, py0))
    # a hedge along the north and west sides of the plot
    PLANTERS.append((x0 - 1.8, y1 + 1.1, x0 + W + 4.6, y1 + 2.1, 0.0, False, 'hedge'))      # (clipped by the game: garden.h)
    COL.append(((x0 - 1.8, y1 + 1.1, 0.0), (x0 + W + 4.6, y1 + 2.1, 1.1)))


LANE_Y0, LANE_Y1 = -24.6, -21.2            # the lane along the strip's south edge (game z 719.2 .. 722.6)


def lane():
    # from west of the first drive to the car park (game x 1626 .. 1670, north kerb z 724, top 36.35)
    x0, x1 = -29.0, 31.0
    box(ASPH, (x0, LANE_Y0, -0.3), (x1, LANE_Y1, 0.10)); PADS.append((x0, LANE_Y0, x1, LANE_Y1, 0.10, 0.10)); NOGRASS.append((x0 - 0.3, LANE_Y0 - 0.3, x1 + 0.3, LANE_Y1 + 0.3))
    # the link down... up on to the car park: a ramp from the lane's level to 0.35 over 2.2 m
    a0, a1 = 27.0, 31.0
    quad(ASPH, (a0, -26.4, 0.36), (a1, -26.4, 0.36), (a1, LANE_Y0, 0.10), (a0, LANE_Y0, 0.10))
    quad(ASPH, (a0, -26.4, -0.3), (a0, -26.4, 0.36), (a0, LANE_Y0, 0.10), (a0, LANE_Y0, -0.3)); quad(ASPH, (a1, LANE_Y0, -0.3), (a1, LANE_Y0, 0.10), (a1, -26.4, 0.36), (a1, -26.4, -0.3))
    PADS.append((a0, -26.4, a1, LANE_Y0, 0.36, 0.10)); NOGRASS.append((a0 - 0.3, -26.6, a1 + 0.3, LANE_Y0))
    # white edge lines, and a street lamp at each end
    for y in (LANE_Y0 + 0.12, LANE_Y1 - 0.2): box('g_line', (x0, y, 0.10), (x1, y + 0.08, 0.105))
    for lx in (-27.0, -5.0, 16.0):
        cyl(STEEL, (lx, LANE_Y1 + 0.5, 0.0), (lx, LANE_Y1 + 0.5, 4.2), 0.06, 8); box(STEEL, (lx - 0.05, LANE_Y1 - 0.5, 4.14), (lx + 0.05, LANE_Y1 + 0.5, 4.2))
        box('o_lamp', (lx - 0.12, LANE_Y1 - 0.6, 4.1), (lx + 0.12, LANE_Y1 - 0.2, 4.14)); LIGHTS.append((lx, LANE_Y1 - 0.4, 3.9))
        COL.append(((lx - 0.07, LANE_Y1 + 0.43, 0.0), (lx + 0.07, LANE_Y1 + 0.57, 4.2)))


lane()
for k in range(4):
    villa(-26.0 + 18.0 * k, -13.0 + 9.0 * k, k)

tris = sum(len(v) for v in G.values()) // 3
with open(os.path.join(os.path.dirname(OUT), 'places', 'houses', 'houses.mesh'), 'w') as f:      # (the place package houses since 2026-12-10)
    for g, v in G.items():
        f.write('mesh %s %d\n' % (g, len(v) // 3))
        for p, n, uv in v:
            f.write('%.4f %.4f %.4f %.3f %.3f %.3f %.4f %.4f\n' % (p.x, p.z, -p.y, n.x, n.z, -n.y, uv[0], uv[1]))
with open(os.path.join(OUT, 'villas.doors'), 'w') as f:
    f.write("# the officers' villas: their doors (tools/houses/make_houses.py; the format: src/engine/vk_engine/doors.cpp)\n")
    for t in DOORS: f.write(t + "\n")
with open(os.path.join(os.path.dirname(OUT), 'places', 'houses', 'houses.col'), 'w') as f:
    f.write('# houses.mesh: colliders, lights, roofs, no-grass rectangles, drive pads - game space (x east, y up, z south), from its origin\n')
    for lo, hi in COL: f.write('box %.3f %.3f %.3f %.3f %.3f %.3f\n' % (lo[0], lo[2], -hi[1], hi[0], hi[2], -lo[1]))
    for p in LIGHTS: f.write('light %.3f %.3f %.3f\n' % (p[0], p[2], -p[1]))
    for p in LIGHTS_IN: f.write('lightin %.3f %.3f %.3f 0.55\n' % (p[0], p[2], -p[1]))
    for (a0, b0, a1, b1, top) in SHELTERS: f.write('shelter %.3f %.3f %.3f %.3f %.3f 3\n' % (min(a0, a1), -max(b0, b1), max(a0, a1), -min(b0, b1), top))
    for (a0, b0, a1, b1) in NOGRASS: f.write('nograss %.3f %.3f %.3f %.3f\n' % (min(a0, a1), -max(b0, b1), max(a0, a1), -min(b0, b1)))
    for (a0, b0, a1, b1, h0, h1) in PADS: f.write('pad %.3f %.3f %.3f %.3f %.3f %.3f\n' % (min(a0, a1), -max(b0, b1), max(a0, a1), -min(b0, b1), h0, h1))
    for (a0, b0, a1, b1, z, inside, style) in PLANTERS: f.write('planter %.3f %.3f %.3f %.3f %.3f %s %s\n' % (min(a0, a1), -max(b0, b1), max(a0, a1), -min(b0, b1), z, 'in' if inside else 'out', style))
    for (kind, x, y, z, r, inside) in POTS: f.write('pot %s %.3f %.3f %.3f %.3f %s\n' % (kind, x, z, -y, r, 'in' if inside else 'out'))

col = bpy.data.collections.new('houses'); bpy.context.scene.collection.children.link(col)
for g, v in G.items():
    me = bpy.data.meshes.new('houses_' + g)
    me.from_pydata([tuple(p) for p, _, _ in v], [], [(i, i + 1, i + 2) for i in range(0, len(v), 3)])
    me.update()
    col.objects.link(bpy.data.objects.new('houses_' + g, me))
bpy.ops.wm.save_as_mainfile(filepath=os.path.join(OUT, 'houses.blend'))
print('HOUSES', tris, 'triangles;', len(COL), 'colliders', len(LIGHTS), 'lights', len(SHELTERS), 'roofs')
