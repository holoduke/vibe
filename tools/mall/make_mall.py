# Builds KESTREL COURT, the shopping centre by the interchange - the mall (120 m x 64 m: a glass entrance porch
# under a sign wall, a canopy along the front, shop windows, two anchor stores, a concourse with a roof light,
# twelve shop fronts, a food court, a cafe, a loading dock, roof plant), its car park (300 marked bays, islands,
# lamp masts, trolley shelters, a plaza), and the pylon sign the highways see - in Blender, for the game:
#   "C:\Program Files\Blender Foundation\Blender 5.3\blender.exe" -b --python tools/mall/make_mall.py
# Output (assets/places/mall/ - a place package: place.pkg there is written by hand and says what is drawn when):
#   mall.mesh      the NEAR model, groups "s.<material>[@<metres>]" (the shell) and "p.<material>[@<metres>]" (the
#                  car park's furniture; @metres: drawn only that near), and the MID model "l1.<material>"
#                  ("mesh <name> <triangles>", then position, normal, uv in metres per vertex)
#   mall_in.mesh   "i.<material>[@<metres>]": the shops' dressing, the concourse's furniture, the food court
#   mall_far.mesh  "l2.<material>": the far model
#   mall.col       colliders ("box"), lamps ("light", "lightin"), roofs ("shelter"), pads, planting ("planter",
#                  "pot", "plant": engine/garden.h), the parking bays ("bay x y z yaw toward"), "building", "gate"
#   mall.nav       where shoppers sit, stand and walk (src/npc add_site)
# ONE CODE PATH makes all three levels (LOD; `upto(n)` = also in the coarser models up to n, `only(n...)`): the
# coarse models are the same walls with less on them.
#
# THE PLOT: 156 m (x) by 162 m (y), the origin at its CENTRE, the terrace at z = 0. The script's frame (Blender:
# X, Y, Z up) has the building's FRONT toward -Y; the game's frame is that turned half round (the front looks
# north): game x = -X, y = Z, z = Y (assets/places/mall/place.pkg, mall.places, mall.roads - keep the numbers there in step).
# All shop names are invented.
import bpy, math, os, random
from contextlib import contextmanager
from mathutils import Vector

bpy.ops.wm.read_factory_settings(use_empty=True)
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, 'assets', 'places', 'mall')
os.makedirs(OUT, exist_ok=True)
TAU = 2.0 * math.pi
RNG = random.Random(5)
UP = Vector((0, 0, 1))

G = {}; COL = []; L = []; LIN = []; SH = []; PAD = []; TXT = []; BAYS = []; NAV = []
LOD = 0; SET = 's'; MAXLOD = 0; ONLY = None

TOP, FL = 0.06, 0.20                    # the asphalt's top; the plaza's pavers and the floor inside
PX, PY = 78.0, 81.0                     # the plot's half sizes
BX0, BX1, BY0, BY1 = -60.0, 60.0, 8.0, 72.0     # the building
H = 8.0                                 # the roof slab's top; the parapet's 8.6
CX = 44.0                               # the concourse runs from -CX to CX ...
CY0, CY1 = 30.0, 40.0                   # ... between these
HALL = 8.0                              # the entrance hall's half width
SHOP_H, CEIL = 3.6, 7.0                 # a shop front's head; the concourse's ceiling


# ------------------------------------------------------------------ levels
def skip(): return LOD > MAXLOD or (ONLY is not None and LOD not in ONLY)


@contextmanager
def upto(n):
    global MAXLOD
    o = MAXLOD; MAXLOD = n
    yield
    MAXLOD = o


@contextmanager
def only(*n):
    global ONLY, MAXLOD
    o = (ONLY, MAXLOD); ONLY = n; MAXLOD = 2
    yield
    ONLY, MAXLOD = o


@contextmanager
def part(s):
    global SET
    o = SET; SET = s
    yield
    SET = o


# ------------------------------------------------------------------ geometry
def planar_uv(p, n):
    if abs(n.z) > 0.95: t, b = Vector((1, 0, 0)), Vector((0, 1, 0))
    else:
        t = UP.cross(n).normalized()
        b = n.cross(t).normalized()
    return (p.dot(t), -p.dot(b))


def tri(g, a, b, c, n=None):
    if skip(): return
    a, b, c = Vector(a), Vector(b), Vector(c)
    fn = (b - a).cross(c - a)
    if fn.length < 1e-10: return
    fn.normalize()
    N = [fn, fn, fn] if n is None else [Vector(x).normalized() for x in n]
    key = (SET + '.' + g) if LOD == 0 else ('l%d.' % LOD + g.split('@')[0])
    G.setdefault(key, []).extend([(a, N[0], planar_uv(a, fn)), (b, N[1], planar_uv(b, fn)), (c, N[2], planar_uv(c, fn))])


def quad(g, a, b, c, d): tri(g, a, b, c); tri(g, a, c, d)
def quad2(g, a, b, c, d): quad(g, a, b, c, d); quad(g, d, c, b, a)
def fS(g, x0, x1, z0, z1, y): quad(g, (x0, y, z0), (x1, y, z0), (x1, y, z1), (x0, y, z1))      # faces -Y (the front)
def fN(g, x0, x1, z0, z1, y): quad(g, (x1, y, z0), (x0, y, z0), (x0, y, z1), (x1, y, z1))
def fE(g, y0, y1, z0, z1, x): quad(g, (x, y0, z0), (x, y1, z0), (x, y1, z1), (x, y0, z1))      # faces +X
def fW(g, y0, y1, z0, z1, x): quad(g, (x, y1, z0), (x, y0, z0), (x, y0, z1), (x, y1, z1))
def fU(g, x0, y0, x1, y1, z): quad(g, (x0, y0, z), (x1, y0, z), (x1, y1, z), (x0, y1, z))
def fD(g, x0, y0, x1, y1, z): quad(g, (x0, y1, z), (x1, y1, z), (x1, y0, z), (x0, y0, z))


def collide(lo, hi):
    if LOD or skip(): return
    COL.append((tuple(min(a, b) for a, b in zip(lo, hi)), tuple(max(a, b) for a, b in zip(lo, hi))))


def box(g, lo, hi, col=False, bottom=False, top=True):
    x0, y0, z0 = (min(a, b) for a, b in zip(lo, hi)); x1, y1, z1 = (max(a, b) for a, b in zip(lo, hi))
    if top: fU(g, x0, y0, x1, y1, z1)
    if bottom: fD(g, x0, y0, x1, y1, z0)
    fS(g, x0, x1, z0, z1, y0); fN(g, x0, x1, z0, z1, y1); fE(g, y0, y1, z0, z1, x1); fW(g, y0, y1, z0, z1, x0)
    if col: collide((x0, y0, z0), (x1, y1, z1))


def cyl(g, p0, p1, r, seg=8, caps=True, r1=None):
    p0, p1 = Vector(p0), Vector(p1)
    if r1 is None: r1 = r
    ax = (p1 - p0).normalized()
    u = ax.cross(UP)
    if u.length < 1e-4: u = ax.cross(Vector((1, 0, 0)))
    u.normalize(); v = ax.cross(u)
    ring = [(u * math.cos(TAU * i / seg) + v * math.sin(TAU * i / seg)) for i in range(seg)]
    for i in range(seg):
        a, b = ring[i], ring[(i + 1) % seg]
        tri(g, p0 + a * r, p0 + b * r, p1 + b * r1, (a, b, b)); tri(g, p0 + a * r, p1 + b * r1, p1 + a * r1, (a, b, a))
        if caps: tri(g, p0, p0 + b * r, p0 + a * r); tri(g, p1, p1 + a * r1, p1 + b * r1)


def ball(g, c, r, sz=1.0, seg=8, rings=5):
    c = Vector(c)
    def P(i, j):
        th = math.pi * j / rings; ph = TAU * i / seg
        return Vector((r * math.sin(th) * math.cos(ph), r * math.sin(th) * math.sin(ph), r * sz * math.cos(th)))
    for j in range(rings):
        for i in range(seg):
            a, b, c2, d = P(i, j), P(i + 1, j), P(i + 1, j + 1), P(i, j + 1)
            tri(g, c + a, c + c2, c + b, (a, c2, b)); tri(g, c + a, c + d, c + c2, (a, d, c2))


def text(g, body, size, pos, face, depth=0.0, squeeze=1.0):
    """Letters (Blender's own font) on an upright plane, the middle of the baseline at pos. face: the way the
    letters look - 'S' (-Y), 'N', 'E' (+X), 'W'."""
    if skip(): return
    cu = bpy.data.curves.new('t', 'FONT')
    cu.body = body; cu.size = size; cu.extrude = depth; cu.align_x = 'CENTER'; cu.resolution_u = 2
    ob = bpy.data.objects.new('t', cu)
    bpy.context.scene.collection.objects.link(ob)
    me = bpy.data.meshes.new_from_object(ob.evaluated_get(bpy.context.evaluated_depsgraph_get()))
    me.calc_loop_triangles()
    ox, oy, oz = pos
    def W(q):
        a, u, d = q.x * squeeze, q.y, q.z
        if face == 'E': return (ox + d, oy + a, oz + u)
        if face == 'W': return (ox - d, oy - a, oz + u)
        if face == 'S': return (ox + a, oy - d, oz + u)
        return (ox - a, oy + d, oz + u)
    for t in me.loop_triangles: tri(g, *[W(me.vertices[i].co) for i in t.vertices])
    bpy.data.objects.remove(ob); bpy.data.meshes.remove(me); bpy.data.curves.remove(cu)


def light_out(x, y, z):
    if LOD or skip(): return
    L.append((x, y, z))


def light_in(x, y, z, k=0.8):
    if LOD or skip(): return
    LIN.append((x, y, z, k))


def rec(lst, *v):
    if LOD or skip(): return
    lst.append(v)


def gyaw(dx, dy):
    """The game's yaw (forward = (sin, ., -cos)) of the script's direction (dx, dy)."""
    return math.atan2(-dx, -dy)


def seat(kind, x, y, z, dx, dy): rec(NAV, 'seat %s %.3f %.3f %.3f %.4f' % (kind, -x, z, y, gyaw(dx, dy)))
def plant(kind, x, y, z, h, where='out'): rec(TXT, 'plant %s %.3f %.3f %.3f %.3f %s' % (kind, -x, z, y, h, where))
def pot(kind, x, y, z, r, where='in'): rec(TXT, 'pot %s %.3f %.3f %.3f %.3f %s' % (kind, -x, z, y, r, where))
def planter(x0, y0, x1, y1, z, where='out', style='mixed'): rec(TXT, 'planter %.3f %.3f %.3f %.3f %.3f %s %s' % (-max(x0, x1), min(y0, y1), -min(x0, x1), max(y0, y1), z, where, style))


# ------------------------------------------------------------------ the car park
ISL_Y = [(-74.0, -72.0), (-55.5, -52.75), (-36.25, -33.5), (-17.0, -14.0)]      # the islands along x (between the rows)
ROWS = [(-72.0, 1), (-60.5, -1), (-52.75, 1), (-41.25, -1), (-33.5, 1), (-22.0, -1)]      # a row of bays: its low y, the way its cars nose (+1: toward +y)
BAY_W, BAY_L = 2.56, 5.0
HALF = ((-69.5, -5.5), (5.5, 69.5))


def island(x0, y0, x1, y1, trees=0, lamp=None):
    """A kerbed island with mulch and trees; `lamp`: x positions of lamp masts."""
    with upto(1): fU('green', x0 + 0.15, y0 + 0.15, x1 - 0.15, y1 - 0.15, 0.17)
    for (a, b) in (((x0, y0), (x1, y0 + 0.15)), ((x0, y1 - 0.15), (x1, y1)), ((x0, y0), (x0 + 0.15, y1)), ((x1 - 0.15, y0), (x1, y1))):
        box('kerb@220', (a[0], a[1], TOP - 0.02), (b[0], b[1], 0.20))
    collide((x0, y0, -0.3), (x1, y1, 0.20))
    long_x = (x1 - x0) > (y1 - y0)
    for k in range(trees):
        t = (k + 0.5) / trees
        px, py = (x0 + (x1 - x0) * t, (y0 + y1) / 2) if long_x else ((x0 + x1) / 2, y0 + (y1 - y0) * t)
        plant('tree', px, py, 0.17, 4.6 + 1.6 * RNG.random())
        collide((px - 0.12, py - 0.12, 0), (px + 0.12, py + 0.12, 2.2))
    for lx in (lamp or ()): lamp_mast(lx, (y0 + y1) / 2)


def lamp_mast(x, y, h=9.0):
    """A car park mast: two heads, along x."""
    with part('p'):
        cyl('metal_d@260', (x, y, 0.17), (x, y, h), 0.09, 8, True, 0.06)
        box('conc@120', (x - 0.25, y - 0.25, 0.1), (x + 0.25, y + 0.25, 0.45))
        box('metal_d@260', (x - 1.3, y - 0.05, h - 0.06), (x + 1.3, y + 0.05, h + 0.04), bottom=True)
        for sx in (-1, 1): box('metal_d@260', (x + sx * 0.75, y - 0.16, h - 0.14), (x + sx * 1.45, y + 0.16, h - 0.04), top=True)
    with upto(1):
        for sx in (-1, 1): fD('lamp', x + sx * 0.80, y - 0.13, x + sx * 1.40, y + 0.13, h - 0.145)
    collide((x - 0.25, y - 0.25, 0), (x + 0.25, y + 0.25, h))
    light_out(x, y, h - 0.6)


def trolley_shelter(x0, y0):
    """In one bay's place (x0, y0: its low corner): a steel frame, a curved clear roof, two rows of trolleys."""
    x1, y1 = x0 + BAY_W * 2, y0 + BAY_L
    with part('p'):
        for (px, py) in ((x0 + 0.1, y0 + 0.1), (x1 - 0.1, y0 + 0.1), (x0 + 0.1, y1 - 0.1), (x1 - 0.1, y1 - 0.1)):
            cyl('steel@140', (px, py, TOP), (px, py, 2.3), 0.04, 6)
            collide((px - 0.06, py - 0.06, 0), (px + 0.06, py + 0.06, 2.3))
        for py in (y0 + 0.1, y1 - 0.1): cyl('steel@140', (x0 + 0.1, py, 2.3), (x1 - 0.1, py, 2.3), 0.035, 6)
        n = 6
        for k in range(n):
            a0, a1 = math.pi * k / n, math.pi * (k + 1) / n
            xa, xb = (x0 + x1) / 2 - math.cos(a0) * (x1 - x0) / 2, (x0 + x1) / 2 - math.cos(a1) * (x1 - x0) / 2
            za, zb = 2.3 + 0.55 * math.sin(a0), 2.3 + 0.55 * math.sin(a1)
            quad2('glass@140', (xa, y0, za), (xb, y0, zb), (xb, y1, zb), (xa, y1, za))
        for sx in (x0 + 0.02, x1 - 0.08): box('panel_b@140', (sx, y0 + 0.2, 0.5), (sx + 0.06, y1 - 0.2, 1.5))
        box('sign_w@60', (x0 + 0.5, y0 - 0.03, 2.35), (x1 - 0.5, y0 + 0.03, 2.75))
        text('black@40', 'TROLLEYS', 0.22, ((x0 + x1) / 2, y0 - 0.04, 2.44), 'S')
        for row in (0, 1):                               # the trolleys, nested
            cx = x0 + 1.3 + row * 2.4
            for k in range(7):
                cy = y1 - 0.9 - k * 0.33
                box('chrome@70', (cx - 0.28, cy - 0.45, 0.45), (cx + 0.28, cy + 0.4, 0.95), bottom=True)
                box('panel_a@45', (cx - 0.28, cy - 0.5, 0.95), (cx + 0.28, cy - 0.44, 1.02))
            box('chrome@70', (cx - 0.3, y1 - 3.5, 0.12), (cx + 0.3, y1 - 0.4, 0.18))
        collide((x0 + 0.9, y1 - 3.5, 0), (x1 - 0.9, y1 - 0.3, 1.0))


def car_park():
    # the paving: asphalt from edge to edge, a skirt down its rim
    with upto(2):
        fU('asph', -PX, -PY, PX, BY0 - 15.0, TOP); fU('asph', -PX, BY1, PX, PY, TOP)
        fU('asph', -PX, BY0 - 15.0, BX0 - 2.5, BY1, TOP); fU('asph', BX1 + 2.5, BY0 - 15.0, PX, BY1, TOP)
    with upto(1):
        fS('kerb', -PX, PX, -0.9, TOP, -PY); fN('kerb', -PX, PX, -0.9, TOP, PY); fW('kerb', -PY, PY, -0.9, TOP, -PX); fE('kerb', -PY, PY, -0.9, TOP, PX)
    rec(PAD, -PX, -PY, PX, PY, TOP)
    # the plaza before the front and the pavements round the building
    with upto(1):
        fU('paver', BX0 - 2.5, BY0 - 15.0, BX1 + 2.5, BY0, FL); fU('paver', BX0 - 2.5, BY0, BX0, BY1, FL); fU('paver', BX1, BY0, BX1 + 2.5, BY1, FL)
    fS('kerb@220', BX0 - 2.5, BX1 + 2.5, TOP - 0.02, FL, BY0 - 15.0)
    fW('kerb@220', BY0 - 15.0, BY1, TOP - 0.02, FL, BX0 - 2.5); fE('kerb@220', BY0 - 15.0, BY1, TOP - 0.02, FL, BX1 + 2.5)
    fN('kerb@220', BX0 - 2.5, BX0, TOP - 0.02, FL, BY1); fN('kerb@220', BX1, BX1 + 2.5, TOP - 0.02, FL, BY1)
    rec(PAD, BX0 - 2.5, BY0 - 15.0, BX1 + 2.5, BY1, FL)
    # the islands between the rows, with trees and the lamp masts
    for k, (y0, y1) in enumerate(ISL_Y):
        for (x0, x1) in HALF:
            lamps = [x0 + (x1 - x0) * t for t in (0.2, 0.8)] if k in (1, 2) else [x0 + (x1 - x0) * 0.5] if k == 0 else []
            island(x0 - 2.0 if x0 < 0 else x0 - 2.0, y0, x1 + 2.0, y1, trees=4 if k in (1, 2) else 2, lamp=lamps)
    # the islands at the rows' ends
    for (ya, yb) in ((-72.0, -55.5), (-52.75, -36.25), (-33.5, -17.0)):
        for (xa, xb) in ((-71.5, -69.5), (-5.5, -3.5), (3.5, 5.5), (69.5, 71.5)): island(xa, ya + 0.6, xb, yb - 0.6, trees=1 if abs(xa) < 10 else 0)
    # the beds along the building's sides
    for (xa, xb) in ((BX0 - 9.5, BX0 - 2.5), (BX1 + 2.5, BX1 + 9.5)): island(xa, BY0 - 13.0, xb, BY1 - 6.0, trees=4)
    # masts at the plot's corners of the front road and along the back
    for (x, y) in ((-66, -10.5), (-33, -10.5), (33, -10.5), (66, -10.5)): lamp_mast(x, y - 4.9)
    for x in (-52, -8, 62): lamp_mast(x, PY - 1.2)
    # the bays: lines, and where a car stands
    shelters = {(1, 0, 6), (1, 1, 14), (2, 0, 16), (2, 1, 5), (4, 0, 10), (4, 1, 12), (5, 0, 20), (5, 1, 2)}
    with part('p'):
        for ri, (y0, nose) in enumerate(ROWS):
            for hi, (x0, x1) in enumerate(HALF):
                n = int((x1 - x0) / BAY_W + 1e-3)
                for k in range(n + 1):
                    xx = x0 + k * BAY_W
                    fU('line@150', xx - 0.07, y0, xx + 0.07, y0 + BAY_L, TOP + 0.012)
                k = 0
                while k < n:
                    if (ri, hi, k) in shelters:
                        trolley_shelter(x0 + k * BAY_W, y0); k += 2; continue
                    # (the row nearest the doors, by the middle: wide bays with a blue field)
                    if ri == 5 and abs(x0 + (k + 0.5) * BAY_W) < 14:
                        fU('line_b@150', x0 + k * BAY_W + 0.3, y0 + 0.4, x0 + (k + 1) * BAY_W - 0.3, y0 + BAY_L - 0.4, TOP + 0.010)
                    toward = ri / 5.0
                    if LOD == 0: BAYS.append((x0 + (k + 0.5) * BAY_W, y0 + BAY_L / 2, nose, toward))
                    k += 1
        # arrows in the aisles, a crossing to the doors, stop lines
        for ya in (-66.25, -47.0, -27.75):
            for xa in (-55, -25, 25, 55):
                z = TOP + 0.012
                if int(ya) % 2:
                    tri('line@110', (xa + 1.2, ya, z), (xa + 0.2, ya + 0.5, z), (xa + 0.2, ya - 0.5, z)); fU('line@110', xa - 1.4, ya - 0.12, xa + 0.2, ya + 0.12, z)
                else:
                    tri('line@110', (xa - 1.2, ya, z), (xa - 0.2, ya - 0.5, z), (xa - 0.2, ya + 0.5, z)); fU('line@110', xa - 0.2, ya - 0.12, xa + 1.4, ya + 0.12, z)
        for k in range(9): fU('line@150', -4.2 + k * 1.0, -13.6, -3.7 + k * 1.0, -7.4, TOP + 0.012)          # the crossing
        # the yellow hatch before the dock
        for k in range(12): quad('line_y@150', (16.0 + k * 3.0, BY1 + 3.4, TOP + 0.012), (16.4 + k * 3.0, BY1 + 3.4, TOP + 0.012), (18.4 + k * 3.0, BY1 + 8.6, TOP + 0.012), (18.0 + k * 3.0, BY1 + 8.6, TOP + 0.012))
    # trees along the plot's edges, on its rim. (2026-12-09, measured from the car park's middle: 102 trees cost
    # 1.5 ms of the frame - the shadow and occlusion rays through their leaves - against 0.8 for the whole mall
    # with its 96 parked cars. 57 now: every other one here, four to an island.)
    for k in range(0, 13, 2):
        for sx in (-1, 1):
            if sx > 0 and k < 2: continue                # (the gate's corner)
            plant('tree', sx * (PX - 0.9), -PY + 6 + k * 12.3, TOP, 5.2 + 1.8 * RNG.random())
    for k in range(0, 12, 2): plant('tree', -PX + 8 + k * 12.6, PY - 0.9, TOP, 5.5 + 1.5 * RNG.random())


def plaza():
    """Before the front: bollards along the kerb, benches, bins, planters, bike stands, flag poles."""
    with part('p'):
        for k in range(47):
            x = -57.5 + k * 2.5
            if abs(x) < 4.0: continue
            cyl('steel@90', (x, BY0 - 14.5, FL), (x, BY0 - 14.5, FL + 0.9), 0.07, 8)
            collide((x - 0.08, BY0 - 14.58, 0), (x + 0.08, BY0 - 14.42, 1.1))
        for (x, turn) in ((-40, 1), (-28, 1), (-16, 1), (16, 1), (28, 1), (40, 1)):
            y = BY0 - 9.0
            for k in range(4): box('wood@90', (x - 0.9, y - 0.25 + 0.12 * k, FL + 0.42), (x + 0.9, y - 0.15 + 0.12 * k, FL + 0.46), bottom=True)
            for sx in (-0.75, 0.7): box('metal_d@90', (x + sx, y - 0.25, FL), (x + sx + 0.05, y + 0.22, FL + 0.42))
            collide((x - 0.9, y - 0.25, 0), (x + 0.9, y + 0.22, FL + 0.46))
            for sx in (-0.45, 0.45): seat('bench', x + sx, y, FL + 0.46, 0, -1)
            cyl('metal_d@70', (x + 1.6, y, FL), (x + 1.6, y, FL + 0.95), 0.22, 10)
            collide((x + 1.38, y - 0.22, 0), (x + 1.82, y + 0.22, FL + 0.95))
        for (xa, xb) in ((-36, -32), (-24, -20), (20, 24), (32, 36), (-52, -46), (46, 52)):
            y0, y1 = BY0 - 12.5, BY0 - 11.3
            box('conc@160', (xa, y0, FL), (xb, y1, FL + 0.55)); fU('soil@90', xa + 0.1, y0 + 0.1, xb - 0.1, y1 - 0.1, FL + 0.56)
            collide((xa, y0, 0), (xb, y1, FL + 0.55)); planter(xa + 0.1, y0 + 0.1, xb - 0.1, y1 - 0.1, FL + 0.5)
        for k in range(8):                               # bike stands
            x = -13.0 + k * 0.8 if k < 4 else 10.6 + (k - 4) * 0.8
            for (a, b) in (((x, BY0 - 12.6, FL), (x, BY0 - 12.6, FL + 0.8)), ((x, BY0 - 12.6, FL + 0.8), (x, BY0 - 11.6, FL + 0.8)), ((x, BY0 - 11.6, FL + 0.8), (x, BY0 - 11.6, FL))): cyl('steel@60', a, b, 0.025, 6)
        for k, x in enumerate((-9.5, -7.5, 7.5, 9.5)):   # flag poles
            cyl('steel@200', (x, BY0 - 13.6, FL), (x, BY0 - 13.6, 10.5), 0.05, 6, True, 0.035)
            quad2(('panel_a@200', 'panel_c@200')[k % 2], (x, BY0 - 13.6, 8.6), (x + 1.7, BY0 - 13.6, 8.6), (x + 1.7, BY0 - 13.6, 10.3), (x, BY0 - 13.6, 10.3))
            collide((x - 0.06, BY0 - 13.66, 0), (x + 0.06, BY0 - 13.54, 10.5))


def pylon(x, y):
    """The sign the highways see: two posts, the centre's name on a lit head, the anchors' panels under it."""
    with upto(1):
        for sx in (-2.4, 2.4): box('clad_d', (x + sx - 0.35, y - 0.35, TOP), (x + sx + 0.35, y + 0.35, 17.0))
        box('panel_k', (x - 3.2, y - 0.45, 12.4), (x + 3.2, y + 0.45, 16.6), bottom=True)
        for (z0, z1, g) in ((10.3, 12.0, 'panel_a'), (8.4, 10.1, 'panel_c'), (6.5, 8.2, 'panel_d'), (4.6, 6.3, 'panel_e')): box(g, (x - 2.05, y - 0.3, z0), (x + 2.05, y + 0.3, z1), bottom=True)
        for (f, yy) in (('S', y - 0.46), ('N', y + 0.46)):
            text('sign_w', 'KESTREL', 1.25, (x, yy, 14.75), f, 0.03); text('sign_w', 'COURT', 1.25, (x, yy, 13.25), f, 0.03)
            fr = (lambda a, b, c, d, yy=yy, f=f: (fS if f == 'S' else fN)('sign_o', x + a, x + b, c, d, yy))
            fr(-3.0, 3.0, 12.6, 12.78); fr(-3.0, 3.0, 16.25, 16.4)
    for (f, yy) in (('S', y - 0.31), ('N', y + 0.31)):
        for (z, s, sq) in ((10.75, 'FERNLEY & ROOK', 0.62), (8.9, 'BIGBARN FOODS', 0.68), (7.0, 'FOOD COURT', 0.8), (5.1, '300 FREE SPACES', 0.6)):
            text('sign_w', s, 0.78, (x, yy, z), f, 0.0, sq)
    with only(2):
        box('clad_d', (x - 2.8, y - 0.4, TOP), (x + 2.8, y + 0.4, 12.4), top=False)
        box('panel_k', (x - 3.2, y - 0.45, 12.4), (x + 3.2, y + 0.45, 16.6))
        fS('sign_w', x - 2.6, x + 2.6, 13.3, 15.7, y - 0.47); fN('sign_w', x - 2.6, x + 2.6, 13.3, 15.7, y + 0.47)
    collide((x - 2.75, y - 0.35, 0), (x - 2.05, y + 0.35, 17)); collide((x + 2.05, y - 0.35, 0), (x + 2.75, y + 0.35, 17))
    light_out(x, y - 3.0, 9.0)


# ------------------------------------------------------------------ the building's outside
UNITS_S = [(-44, -32), (-32, -20), (-20, -8), (8, 20), (20, 32), (32, 44)]       # the shops south of the concourse (their windows look on the car park)
UNITS_N = [(-44, -28), (-28, -12), (12, 28), (28, 44)]                              # ... and north of it
NAMES_S = [('PELLO SHOES', 'a', 'sign_w'), ('MIRU BOOKS', 'c', 'sign_y'), ('TANDEM SPORT', 'd', 'sign_w'), ('LUMO OPTIC', 'e', 'sign_w'), ('DAPPLE KIDS', 'f', 'sign_y'), ('QUILL & INK', 'b', 'sign_w')]
NAMES_N = [('NOOKERY HOME', 'e', 'sign_w'), ('VOLTWORKS', 'b', 'sign_y'), ('SALTLINE SURF', 'c', 'sign_w'), ('HALCYON GEMS', 'd', 'sign_y')]


def glazing(x0, x1, y, z0, z1, face, g='glass', bays=None, mull=0.08, col=True, lit='win_lit', backed=False):
    """A glazed wall along x at y: panes, mullions, a head and a sill rail. In the coarse models one lit quad."""
    if lit:
        with only(1):
            (fS if face == 'S' else fN)(lit, x0, x1, z0, z1, y)
    if backed: (fS if face == 'S' else fN)(lit, x0, x1, z0, z1, y + (0.015 if face == 'S' else -0.015))
    quad2(g, (x0, y, z0), (x1, y, z0), (x1, y, z1), (x0, y, z1))
    n = bays or max(1, int(round((x1 - x0) / 3.0)))
    for k in range(n + 1):
        xx = x0 + (x1 - x0) * k / n
        box('frame@200', (xx - mull / 2, y - 0.07, z0), (xx + mull / 2, y + 0.07, z1))
    for zz in (z0, z1 - mull): box('frame@200', (x0, y - 0.07, zz), (x1, y + 0.07, zz + mull), bottom=True)
    if z1 - z0 > 4.5:
        for zz in [z0 + 3.2 * k for k in range(1, int((z1 - z0) / 3.2) + 1) if z0 + 3.2 * k < z1 - 0.5]: box('frame@200', (x0, y - 0.06, zz), (x1, y + 0.06, zz + 0.06), bottom=True)
    if col: collide((x0, y - 0.08, z0), (x1, y + 0.08, z1))


def glazing_y(y0, y1, x, z0, z1, face, g='glass', col=True):
    """The same along y at x."""
    if g != 'glass_i':
        with only(1):
            (fE if face == 'E' else fW)('win_lit', y0, y1, z0, z1, x)
    quad2(g, (x, y0, z0), (x, y1, z0), (x, y1, z1), (x, y0, z1))
    n = max(1, int(round((y1 - y0) / 3.0)))
    for k in range(n + 1):
        yy = y0 + (y1 - y0) * k / n
        box('frame@200', (x - 0.07, yy - 0.04, z0), (x + 0.07, yy + 0.04, z1))
    for zz in (z0, z1 - 0.08): box('frame@200', (x - 0.07, y0, zz), (x + 0.07, y1, zz + 0.08), bottom=True)
    if z1 - z0 > 4.5:
        for zz in [z0 + 3.2 * k for k in range(1, int((z1 - z0) / 3.2) + 1) if z0 + 3.2 * k < z1 - 0.5]: box('frame@200', (x - 0.06, y0, zz), (x + 0.06, y1, zz + 0.06), bottom=True)
    if col: collide((x - 0.08, y0, z0), (x + 0.08, y1, z1))


def outside():
    P = 8.6                                   # the parapet's top
    # ---- the far model: boxes
    with only(2):
        box('clad', (BX0, BY0, 0), (BX1, BY1, P), top=False); fU('roof', BX0, BY0, BX1, BY1, P)
        fS('win_lit', -44, -9, 0.6, 3.8, BY0 - 0.05); fS('win_lit', 9, 44, 0.6, 3.8, BY0 - 0.05)
        box('win_lit', (-9, BY0 - 6, 0), (9, BY0, 9.5)); box('clad_d', (-11, BY0, 8.6), (11, BY0 + 1.2, 14.0))
        fS('sign_w', -8.5, 8.5, 10.9, 12.9, BY0 - 0.05)
        box('clad_d', (BX0, BY0 - 4.2, 4.0), (-9, BY0, 4.5), bottom=True); box('clad_d', (9, BY0 - 4.2, 4.0), (BX1, BY0, 4.5), bottom=True)
        box('win_lit', (-40, 32.5, P), (40, 37.5, P + 1.6))
    # ---- the roof (near and mid)
    with upto(1):
        fU('roof', BX0 + 0.4, BY0 + 0.4, BX1 - 0.4, 32.5, H); fU('roof', BX0 + 0.4, 37.5, BX1 - 0.4, BY1 - 0.4, H)
        fU('roof', BX0 + 0.4, 32.5, -40, 37.5, H); fU('roof', 40, 32.5, BX1 - 0.4, 37.5, H)
        # the parapet: its inner faces and coping
        fN('clad', BX0, BX1, H, P, BY0 + 0.4); fS('clad', BX0, BX1, H, P, BY1 - 0.4); fE('clad', BY0, BY1, H, P, BX0 + 0.4); fW('clad', BY0, BY1, H, P, BX1 - 0.4)
        fU('coping', BX0 - 0.05, BY0 - 0.05, BX1 + 0.05, BY0 + 0.45, P + 0.02); fU('coping', BX0 - 0.05, BY1 - 0.45, BX1 + 0.05, BY1 + 0.05, P + 0.02)
        fU('coping', BX0 - 0.05, BY0, BX0 + 0.45, BY1, P + 0.02); fU('coping', BX1 - 0.45, BY0, BX1 + 0.05, BY1, P + 0.02)
        # the roof light over the concourse: a glazed ridge
        for (ya, yb, za, zb) in ((32.5, 35.0, H + 0.5, H + 1.7), (35.0, 37.5, H + 1.7, H + 0.5)):
            with upto(0): quad2('glass_r', (-40, ya, za), (40, ya, za), (40, yb, zb), (-40, yb, zb))
            with only(1): quad('win_lit', (-40, ya, za), (40, ya, za), (40, yb, zb), (-40, yb, zb))
        box('frame', (-40.1, 32.4, H), (40.1, 32.6, H + 0.5)); box('frame', (-40.1, 37.4, H), (40.1, 37.6, H + 0.5))
        for sx in (-40, 40): tri('frame', (sx, 32.5, H + 0.5), (sx, 37.5, H + 0.5), (sx, 35.0, H + 1.7)) if sx > 0 else tri('frame', (sx, 37.5, H + 0.5), (sx, 32.5, H + 0.5), (sx, 35.0, H + 1.7))
        # the roof plant: air handling units, a chiller compound
        for (x, y) in ((-48, 18), (-24, 18), (24, 18), (48, 18), (-36, 56), (36, 56)):
            box('plant_g', (x - 2.4, y - 1.4, H + 0.3), (x + 2.4, y + 1.4, H + 2.2))
        box('clad_d', (-8, 52, H), (8, 64, H + 2.6))
    for k in range(27): box('frame@200', (-40 + k * 3.077 - 0.04, 32.5, H + 0.5), (-40 + k * 3.077 + 0.04, 35.0, H + 0.56))      # (glazing bars, flat: read as lines)
    for (x, y) in ((-48, 18), (-24, 18), (24, 18), (48, 18), (-36, 56), (36, 56)):
        for sx in (-1.6, 1.6): box('steel@160', (x + sx - 0.2, y - 1.6, H), (x + sx + 0.2, y + 1.6, H + 0.3))
        cyl('black@160', (x - 1.2, y, H + 2.2), (x - 1.2, y, H + 2.35), 0.8, 12); cyl('black@160', (x + 1.2, y, H + 2.2), (x + 1.2, y, H + 2.35), 0.8, 12)
        box('steel@200', (x + 2.4, y - 0.5, H + 0.6), (x + 6.5, y + 0.5, H + 1.5), bottom=True)                 # a duct
        box('steel@200', (x + 5.5, y - 0.5, H), (x + 6.5, y + 0.5, H + 0.6))
        for k in range(6): box('plant_d@120', (x - 2.42, y - 1.2, H + 0.6 + k * 0.25), (x - 2.4, y + 1.2, H + 0.72 + k * 0.25))
    for k in range(4):
        cyl('steel@200', (-6 + k * 4, 58, H + 2.6), (-6 + k * 4, 58, H + 3.0), 1.3, 14)
        cyl('black@200', (-6 + k * 4, 58, H + 3.0), (-6 + k * 4, 58, H + 3.02), 1.1, 14)
    for (x, y) in ((-52, 44), (-18, 46), (18, 46), (52, 44), (0, 22), (-40, 24), (40, 24)):
        cyl('steel@160', (x, y, H), (x, y, H + 0.7), 0.25, 8); cyl('steel@160', (x, y, H + 0.7), (x, y, H + 0.85), 0.4, 8)
    # ---- the walls: a brick base, cladding above, pilasters; plain quads at the mid level
    def wall_x(x0, x1, y, face, z0=0.0, z1=P, base=2.6):
        f = fS if face == 'S' else fN
        with upto(1):
            if z0 < base: f('brick', x0, x1, z0, min(base, z1), y)
            if z1 > base: f('clad', x0, x1, max(base, z0), z1, y)
    def wall_y(y0, y1, x, face, z0=0.0, z1=P, base=2.6):
        f = fE if face == 'E' else fW
        with upto(1):
            f('brick', y0, y1, z0, base, x); f('clad', y0, y1, base, z1, x)
    # the sides and the back
    wall_y(BY0, BY1, BX0, 'W'); wall_y(BY0, BY1, BX1, 'E')
    wall_x(BX0, BX1, BY1, 'N')
    collide((BX0, BY0, 0), (BX0 + 0.4, BY1, P)); collide((BX1 - 0.4, BY0, 0), (BX1, BY1, P)); collide((BX0, BY1 - 0.4, 0), (BX1, BY1, P))
    for k in range(7):
        yy = BY0 + 4 + k * 9.3
        for (x, sg) in ((BX0, -1), (BX1, 1)):
            box('brick@200', (x + sg * 0.0, yy - 0.3, 0), (x + sg * 0.18, yy + 0.3, P))
            if k % 2 == 0:
                box('metal_d@90', (x + sg * 0.02, yy + 4.0, 2.9), (x + sg * 0.3, yy + 4.5, 3.05), bottom=True)
                (fE if sg > 0 else fW)('lamp@200', yy + 4.05, yy + 4.45, 2.6, 2.9, x + sg * 0.03)
                light_out(x + sg * 1.5, yy + 4.25, 2.8)
    for k in range(13):
        xx = BX0 + k * 10.0
        box('brick@200', (xx - 0.3, BY1, 0), (xx + 0.3, BY1 + 0.18, P))
    for (x, sg) in ((BX0, -1), (BX1, 1)):                        # staff doors, signs on the anchors' side walls
        box('door_g@160', (x + sg * 0.0, 46.0, FL), (x + sg * 0.06, 47.1, 2.3))
        box('door_g@160', (x + sg * 0.0, 22.0, FL), (x + sg * 0.06, 23.1, 2.3))
    with upto(1):
        text('sign_w', 'FERNLEY & ROOK', 1.5, (BX1 + 0.2, 40.0, 5.6), 'E', 0.04)
        text('sign_y', 'BIGBARN FOODS', 1.5, (BX0 - 0.2, 40.0, 5.6), 'W', 0.04)
    # ---- the loading dock at the back: a raised platform, three roller doors, a canopy
    DX0, DX1 = 18.0, 52.0
    with upto(1):
        box('conc', (DX0, BY1, 0), (DX1, BY1 + 3.2, 1.2))
        box('clad_d', (DX0 - 0.5, BY1, 5.0), (DX1 + 0.5, BY1 + 4.6, 5.35), bottom=True)
        for k in range(3): fN('door_g', DX0 + 2.5 + k * 11.0, DX0 + 9.5 + k * 11.0, 1.2, 4.8, BY1 + 0.03)
    collide((DX0, BY1, 0), (DX1, BY1 + 3.2, 1.2))
    rec(SH, DX0 - 0.5, BY1, DX1 + 0.5, BY1 + 4.6, 5.0)
    for k in range(3):
        x0 = DX0 + 2.5 + k * 11.0
        for j in range(12): box('steel@120', (x0, BY1 + 0.03, 1.2 + j * 0.3), (x0 + 7.0, BY1 + 0.05, 1.22 + j * 0.3))
        box('line_y@160', (x0 - 0.2, BY1 + 0.02, 1.2), (x0, BY1 + 0.1, 4.8)); box('line_y@160', (x0 + 7.0, BY1 + 0.02, 1.2), (x0 + 7.2, BY1 + 0.1, 4.8))
        for sx in (0.4, 6.0): box('black@120', (x0 + sx, BY1 + 3.2, 0.5), (x0 + sx + 0.6, BY1 + 3.4, 1.15))        # dock bumpers
        text('sign_w@120', 'BAY %d' % (k + 1), 0.5, (x0 + 3.5, BY1 + 0.06, 5.45), 'N')
        (fD)('lamp@200', x0 + 3.0, BY1 + 2.0, x0 + 4.0, BY1 + 2.4, 4.99); light_out(x0 + 3.5, BY1 + 2.5, 4.6)
    for k in range(6):                                           # steps up to the platform at its west end
        box('conc@160', (DX0 - 1.2, BY1 + 0.2 + k * 0.3, 0), (DX0, BY1 + 0.5 + k * 0.3, 1.2 - k * 0.2))
    for k in range(6): collide((DX0 - 1.2, BY1 + 0.2 + k * 0.3, 0), (DX0, BY1 + 0.5 + k * 0.3, 1.2 - k * 0.2))
    for (x, y) in ((8.0, BY1 + 1.2), (11.0, BY1 + 1.2), (56.0, BY1 + 1.3)):          # bins and a compactor by the dock
        box('plant_g@160', (x - 1.1, y - 0.8, TOP), (x + 1.1, y + 0.8, 1.5), col=True)
        box('black@90', (x - 1.15, y - 0.85, 1.5), (x + 1.15, y + 0.85, 1.58))
    for k in range(5):                                           # pallets and crates on the platform
        x = DX0 + 1.0 + k * 0.1 + (k % 2) * 9.5 + (k // 2) * 11.0
        box('wood@90', (x, BY1 + 1.4, 1.2), (x + 1.2, BY1 + 2.4, 1.34), bottom=True)
        box(('goods_k@90', 'goods_w@90', 'goods_y@90')[k % 3], (x + 0.05, BY1 + 1.45, 1.34), (x + 1.15, BY1 + 2.35, 2.2 + 0.2 * (k % 2)), col=True)
    # ---- the front
    # the anchors' fronts: brick and cladding, a high band of windows, the name
    for (x0, x1, name, g) in ((BX0, -CX, 'BIGBARN FOODS', 'sign_y'), (CX, BX1, 'FERNLEY & ROOK', 'sign_w')):
        wall_x(x0, x1, BY0, 'S')
        collide((x0, BY0, 0), (x1, BY0 + 0.4, P))
        with upto(1): fS('panel_k', x0 + 1.0, x1 - 1.0, 5.0, 7.4, BY0 - 0.06)
        with upto(1): text(g, name, 1.15, ((x0 + x1) / 2, BY0 - 0.08, 5.75), 'S', 0.04, 0.82 if len(name) > 13 else 0.92)
        glazing(x0 + 2.0, x1 - 2.0, BY0 - 0.04, 0.7, 3.6, 'S', bays=4, col=False, backed=True)
        box('brick@200', (x0 - 0.0, BY0 - 0.2, 0), (x0 + 0.6, BY0, P)); box('brick@200', (x1 - 0.6, BY0 - 0.2, 0), (x1, BY0, P))
    # the shops' windows on the car park, a sign band over the canopy
    for i, (x0, x1) in enumerate(UNITS_S):
        name, pc, sg = NAMES_S[i]
        with upto(1): fS('brick', x0, x1, 0, 0.6, BY0)
        glazing(x0 + 0.3, x1 - 0.3, BY0 + 0.1, 0.6, 3.8, 'S', bays=4)
        box('brick@200', (x0 - 0.3, BY0 - 0.15, 0), (x0 + 0.3, BY0 + 0.2, 4.0)); box('brick@200', (x1 - 0.3, BY0 - 0.15, 0), (x1 + 0.3, BY0 + 0.2, 4.0))
        with upto(1):
            fS('clad', x0, x1, 3.8, P, BY0)
            fS('panel_' + pc, x0 + 0.5, x1 - 0.5, 4.7, 6.3, BY0 - 0.05)
        text(sg, name, 0.85, ((x0 + x1) / 2, BY0 - 0.07, 5.15), 'S', 0.03, 0.9 if len(name) < 12 else 0.78)
        with only(1): fS(sg, (x0 + x1) / 2 - 3.2, (x0 + x1) / 2 + 3.2, 5.25, 5.75, BY0 - 0.07)
        collide((x0, BY0, 0), (x1, BY0 + 0.3, P))
    # the canopy along the front: a slab on steel posts, lights under it
    for (x0, x1) in ((BX0, -9.5), (9.5, BX1)):
        with upto(1): box('clad_d', (x0, BY0 - 4.2, 4.0), (x1, BY0, 4.45), bottom=True)
        rec(SH, x0, BY0 - 4.2, x1, BY0, 4.0)
        n = int((x1 - x0) / 8.4)
        for k in range(n + 1):
            xx = x0 + 0.4 + (x1 - x0 - 0.8) * k / n
            cyl('steel@200', (xx, BY0 - 3.8, FL), (xx, BY0 - 3.8, 4.0), 0.09, 8)
            collide((xx - 0.1, BY0 - 3.9, 0), (xx + 0.1, BY0 - 3.7, 4.0))
            if k < n:
                xm = xx + (x1 - x0 - 0.8) / n / 2
                fD('lamp@200', xm - 0.6, BY0 - 2.3, xm + 0.6, BY0 - 2.0, 3.99)
                if k % 2 == 0: light_out(xm, BY0 - 2.2, 3.5)
    # the entrance: a glass porch before the hall, a sign wall over it
    PY0, PH = BY0 - 6.0, 9.5
    glazing(-9, -3, PY0, FL, PH, 'S'); glazing(3, 9, PY0, FL, PH, 'S'); glazing(-3, 3, PY0, 3.0, PH, 'S', bays=2, col=False)
    glazing_y(PY0, BY0, -9, FL, PH, 'W'); glazing_y(PY0, BY0, 9, FL, PH, 'E')
    with upto(1):
        with upto(0): quad2('glass_r', (-9, PY0, PH), (9, PY0, PH), (9, BY0, PH + 0.6), (-9, BY0, PH + 0.6))
        with only(1):
            quad('win_lit', (-9, PY0, PH), (9, PY0, PH), (9, BY0, PH + 0.6), (-9, BY0, PH + 0.6)); fS('win_in', -HALL, HALL, FL, 8.0, CY0); fU('floor', -HALL, PY0, HALL, CY0, FL + 0.004)
        for sx in (-9, 9): box('frame', (sx - 0.15, PY0 - 0.15, FL), (sx + 0.15, PY0 + 0.15, PH + 0.1))
        box('frame', (-9.15, PY0 - 0.15, PH - 0.1), (9.15, PY0 + 0.15, PH + 0.15), bottom=True)
        box('panel_k', (-3.2, PY0 - 0.25, 3.0), (3.2, PY0 + 0.1, 3.7), bottom=True)
        # the sign wall
        box('clad_d', (-11, BY0, 8.6), (11, BY0 + 1.2, 14.0)); fS('clad_d', -9, 9, PH + 0.6, 8.7, BY0)
        text('sign_w', 'KESTREL COURT', 2.0, (0, BY0 - 0.05, 11.1), 'S', 0.06)
        fS('sign_o', -8.6, 8.6, 10.55, 10.7, BY0 - 0.04); fS('sign_o', -8.6, 8.6, 13.25, 13.4, BY0 - 0.04)
    text('sign_w@150', 'ENTRANCE', 0.42, (0, PY0 - 0.27, 3.16), 'S', 0.02)

    # the doors stand open: two glass leaves slid aside
    for sx in (-1, 1): quad2('glass@120', (sx * 1.6, PY0 + 0.12, FL), (sx * 3.0, PY0 + 0.12, FL), (sx * 3.0, PY0 + 0.12, 2.9), (sx * 1.6, PY0 + 0.12, 2.9))
    collide((-9, BY0 - 0.1, 9.6), (9, BY0 + 0.3, P))             # (the wall over the hall's mouth)
    rec(SH, BX0, BY0, BX1, BY1, H); rec(SH, -9, PY0, 9, BY0, PH)
    light_out(0, PY0 - 2.5, 3.2)


# ------------------------------------------------------------------ inside: the shell's inner skin (set s), and the dressing (set i)
def shop_front(x0, x1, y, face, name, pc, sg):
    """A shop's front on the concourse (along x at y; face: the way it looks): glass either side of an open
    doorway 3.2 m wide, a bulkhead over it with the name."""
    f = fS if face == 'S' else fN
    sgn = -1 if face == 'S' else 1
    xm = (x0 + x1) / 2
    glazing(x0 + 0.3, xm - 1.6, y, FL, SHOP_H, face, 'glass_i', lit=None); glazing(xm + 1.6, x1 - 0.3, y, FL, SHOP_H, face, 'glass_i', lit=None)
    box('wall_in', (x0 - 0.3, y - 0.25, FL), (x0 + 0.3, y + 0.25, CEIL)); box('wall_in', (x1 - 0.3, y - 0.25, FL), (x1 + 0.3, y + 0.25, CEIL))
    collide((x0 - 0.3, y - 0.25, 0), (x0 + 0.3, y + 0.25, CEIL)); collide((x1 - 0.3, y - 0.25, 0), (x1 + 0.3, y + 0.25, CEIL))
    f('wall_in', x0 + 0.3, x1 - 0.3, SHOP_H, CEIL, y + sgn * 0.12)
    (fN if face == 'S' else fS)('wall_in', x0 + 0.3, x1 - 0.3, SHOP_H, 4.0, y - sgn * 0.12)
    fD('wall_in', x0 + 0.3, min(y - 0.12, y + 0.12), x1 - 0.3, max(y - 0.12, y + 0.12), SHOP_H)
    collide((x0, y - 0.12, SHOP_H), (x1, y + 0.12, CEIL))
    f('panel_' + pc, x0 + 0.8, x1 - 0.8, SHOP_H + 0.25, SHOP_H + 1.45, y + sgn * 0.14)
    with part('i'): text(sg + '_d', name, 0.62, (xm, y + sgn * 0.16, SHOP_H + 0.62), face, 0.02, 0.9 if len(name) < 12 else 0.8)


def room(x0, y0, x1, y1, floor='floor_s', walls='wall_in', open_side=None, h=4.0):
    """A dressed room: floor, ceiling, the walls that are not `open_side` ('S', 'N', 'E', 'W')."""
    fU(floor, x0, y0, x1, y1, FL + 0.005); fD('ceil', x0, y0, x1, y1, h)
    if open_side != 'S': fN(walls, x0, x1, FL, h, y0); collide((x0, y0 - 0.2, 0), (x1, y0, h))
    if open_side != 'N': fS(walls, x0, x1, FL, h, y1); collide((x0, y1, 0), (x1, y1 + 0.2, h))
    if open_side != 'W': fE(walls, y0, y1, FL, h, x0); collide((x0 - 0.2, y0, 0), (x0, y1, h))
    if open_side != 'E': fW(walls, y0, y1, FL, h, x1); collide((x1, y0, 0), (x1 + 0.2, y1, h))


GOODS = ['goods_r', 'goods_b', 'goods_g', 'goods_y', 'goods_k', 'goods_w']


def shelf_x(x0, x1, y, face, h=2.0, seed=0, d=0.4):
    """Shelving along x against a wall at y, facing `face`: boards and rows of goods."""
    sg = -1 if face == 'S' else 1
    box('shelf@60', (x0, y, FL), (x1, y + sg * 0.04, FL + h)); collide((x0, min(y, y + sg * d), 0), (x1, max(y, y + sg * d), FL + h))
    r = random.Random(seed)
    for k in range(int(h / 0.45) + 1):
        z = FL + 0.1 + k * 0.45
        box('shelf@60', (x0, y, z), (x1, y + sg * d, z + 0.03), bottom=True)
        if k * 0.45 + 0.4 > h: continue
        xx = x0 + 0.1
        while xx < x1 - 0.5:
            w = 0.35 + 0.5 * r.random()
            if r.random() < 0.85: box(r.choice(GOODS) + '@38', (xx, y + sg * 0.05, z + 0.03), (min(xx + w, x1 - 0.05), y + sg * (d - 0.06), z + 0.14 + 0.2 * r.random()))
            xx += w + 0.06


def shelf_y(y0, y1, x, face, h=2.0, seed=0, d=0.4):
    sg = 1 if face == 'E' else -1
    box('shelf@60', (x, y0, FL), (x + sg * 0.04, y1, FL + h)); collide((min(x, x + sg * d), y0, 0), (max(x, x + sg * d), y1, FL + h))
    r = random.Random(seed)
    for k in range(int(h / 0.45) + 1):
        z = FL + 0.1 + k * 0.45
        box('shelf@60', (x, y0, z), (x + sg * d, y1, z + 0.03), bottom=True)
        if k * 0.45 + 0.4 > h: continue
        yy = y0 + 0.1
        while yy < y1 - 0.5:
            w = 0.35 + 0.5 * r.random()
            if r.random() < 0.85: box(r.choice(GOODS) + '@38', (x + sg * 0.05, yy, z + 0.03), (x + sg * (d - 0.06), min(yy + w, y1 - 0.05), z + 0.14 + 0.2 * r.random()))
            yy += w + 0.06


def table(x, y, w, d, h=0.85, g='veneer', goods=0, seed=0):
    box(g + '@60', (x - w / 2, y - d / 2, FL + h - 0.06), (x + w / 2, y + d / 2, FL + h), bottom=True)
    box('shelf@45', (x - w / 2 + 0.08, y - d / 2 + 0.08, FL), (x + w / 2 - 0.08, y + d / 2 - 0.08, FL + h - 0.06), top=False)
    collide((x - w / 2, y - d / 2, 0), (x + w / 2, y + d / 2, FL + h))
    r = random.Random(seed)
    for k in range(goods):
        gx, gy = x + (r.random() - 0.5) * (w - 0.5), y + (r.random() - 0.5) * (d - 0.4)
        box(r.choice(GOODS) + '@30', (gx - 0.14, gy - 0.1, FL + h), (gx + 0.14, gy + 0.1, FL + h + 0.08 + 0.18 * r.random()))


def counter(x0, y0, x1, y1, till=True):
    box('veneer@70', (x0, y0, FL), (x1, y1, FL + 1.0)); box('worktop@70', (x0 - 0.04, y0 - 0.04, FL + 1.0), (x1 + 0.04, y1 + 0.04, FL + 1.05), bottom=True)
    collide((x0, y0, 0), (x1, y1, FL + 1.05))
    if till:
        cx, cy = (x0 + x1) / 2, (y0 + y1) / 2
        box('black@35', (cx - 0.2, cy - 0.15, FL + 1.05), (cx + 0.2, cy + 0.15, FL + 1.2)); box('screen@35', (cx - 0.18, cy - 0.02, FL + 1.2), (cx + 0.18, cy + 0.02, FL + 1.5))


def mannequin(x, y, g='goods_r', z=None, tall=1.0):
    z = FL if z is None else z
    cyl('manq@45', (x, y, z), (x, y, z + 0.03), 0.2, 10)
    for sx in (-0.09, 0.09): cyl(('goods_k@45', 'goods_b@45')[int(abs(x * 7)) % 2], (x + sx, y, z + 0.03), (x + sx, y, z + 0.85 * tall), 0.075, 6)
    cyl(g + '@45', (x, y, z + 0.85 * tall), (x, y, z + 1.42 * tall), 0.17, 8, True, 0.2)
    for sx in (-0.26, 0.26): cyl(g + '@45', (x + sx, y, z + 0.8 * tall), (x + sx * 0.92, y, z + 1.38 * tall), 0.05, 6)
    cyl('manq@45', (x, y, z + 1.42 * tall), (x, y, z + 1.5 * tall), 0.05, 6); ball('manq@45', (x, y, z + 1.6 * tall), 0.105, 1.15, 8, 5)


def rail(x0, x1, y, seed=0):
    """A clothes rail along x with garments."""
    for xx in (x0, x1): cyl('chrome@45', (xx, y, FL), (xx, y, FL + 1.5), 0.02, 6)
    cyl('chrome@45', (x0, y, FL + 1.5), (x1, y, FL + 1.5), 0.02, 6)
    r = random.Random(seed); xx = x0 + 0.1
    while xx < x1 - 0.1:
        box(r.choice(GOODS) + '@38', (xx, y - 0.22, FL + 0.55 + 0.3 * r.random()), (xx + 0.05, y + 0.22, FL + 1.45), bottom=True); xx += 0.09
    collide((x0, y - 0.22, 0), (x1, y + 0.22, FL + 1.5))


def dress_shop(x0, y0, x1, y1, open_side, kind, seed):
    """The dressing of a room whose front (glass) is `open_side`."""
    with part('i'):
        xm, ym = (x0 + x1) / 2, (y0 + y1) / 2
        back_y = y0 + 0.02 if open_side == 'N' else y1 - 0.02
        bf = 'N' if open_side == 'N' else 'S'
        shelf_x(x0 + 0.4, x1 - 0.4, back_y, bf, 2.3, seed)
        shelf_y(y0 + 0.6, y1 - 1.2, x0 + 0.02, 'E', 2.0, seed + 1); shelf_y(y0 + 0.6, y1 - 1.2, x1 - 0.02, 'W', 2.0, seed + 2)
        cy = (y0 + 1.6) if open_side == 'N' else (y1 - 1.6)
        counter(xm + 2.2, cy - 0.35, xm + 4.4, cy + 0.35)
        if kind == 'clothes':
            rail(x0 + 1.4, x0 + 3.6, ym, seed + 3); rail(x1 - 3.6, x1 - 1.4, ym + 0.8, seed + 4)
            for k in range(3): mannequin(xm - 4.2 + k * 0.9, (y0 + 1.0) if open_side == 'S' else (y1 - 1.0), GOODS[(seed + k) % 4])
        elif kind == 'home':
            table(xm - 2.5, ym, 2.0, 1.1, 0.75, 'veneer', 5, seed); table(x1 - 2.6, ym + 0.5, 1.6, 1.0, 0.45, 'wood', 3, seed + 1)
            box('fab_a@60', (x0 + 1.4, ym - 0.5, FL), (x0 + 3.4, ym + 0.4, FL + 0.42), col=True); box('fab_a@60', (x0 + 1.4, ym + 0.2, FL + 0.42), (x0 + 3.4, ym + 0.4, FL + 0.85))
        else:
            table(xm - 2.6, ym, 2.2, 1.2, 0.85, 'veneer', 8, seed); table(xm + 0.6, ym + 0.2, 1.8, 1.0, 0.85, 'shelf', 6, seed + 1)
        for (lx, ly) in ((xm - 3, ym), (xm + 3, ym)):
            fD('lamp_in@70', lx - 0.6, ly - 0.15, lx + 0.6, ly + 0.15, 3.99)
        light_in(xm, ym, 3.5, 0.9)


def inside():
    # ---- floors (the shell's): the concourse, the hall, borders
    fU('floor', -CX, CY0, CX, CY1, FL); fU('floor', -HALL, BY0, HALL, CY0, FL); fU('floor', -9, BY0 - 6.0, 9, BY0, FL + 0.004)
    fU('floor_b@120', -CX, CY0, -HALL, CY0 + 0.4, FL + 0.004); fU('floor_b@120', HALL, CY0, CX, CY0 + 0.4, FL + 0.004); fU('floor_b@120', -CX, CY1 - 0.4, CX, CY1, FL + 0.004)
    rec(PAD, BX0, BY0 - 6.0, BX1, BY1, FL)
    # ---- ceilings: the concourse's, with its long roof light; the hall's
    fD('ceil', -CX, CY0, CX, 32.5, CEIL); fD('ceil', -CX, 37.5, CX, CY1, CEIL); fD('ceil', -CX, 32.5, -40, 37.5, CEIL); fD('ceil', 40, 32.5, CX, 37.5, CEIL)
    fE('wall_in', 32.5, 37.5, CEIL, H + 0.5, -40); fW('wall_in', 32.5, 37.5, CEIL, H + 0.5, 40); fN('wall_in', -40, 40, CEIL, H + 0.5, 32.5); fS('wall_in', -40, 40, CEIL, H + 0.5, 37.5)
    for k in range(9): box('frame@120', (-40 + k * 10.0 - 0.12, 32.5, CEIL - 0.25), (-40 + k * 10.0 + 0.12, 37.5, CEIL), bottom=True)
    fD('ceil', -HALL, BY0, HALL, CY0, 8.0)
    # ---- the hall's side walls (the shops beside it are behind them), the wall over the concourse's mouth
    fE('wall_in', BY0, CY0, FL, 8.0, -HALL); fW('wall_in', BY0, CY0, FL, 8.0, HALL)
    collide((-HALL - 0.3, BY0, 0), (-HALL, CY0 - 0.3, 8.0)); collide((HALL, BY0, 0), (HALL + 0.3, CY0 - 0.3, 8.0))
    fS('wall_in', -HALL, HALL, CEIL, 8.0, CY0)
    # the concourse's end walls are the anchors' fronts; the food court opens north of the middle
    shop_front_y(-CX, 'E', 'BIGBARN FOODS', 'k', 'sign_y'); shop_front_y(CX, 'W', 'FERNLEY & ROOK', 'k', 'sign_w')
    for i, (x0, x1) in enumerate(UNITS_S):
        n, pc, sg = NAMES_S[i]; shop_front(x0, x1, CY0, 'N', n, pc, sg)
        room(x0 + 0.3, 23.0, x1 - 0.3, CY0 - 0.1, open_side='N')
        dress_shop(x0 + 0.3, 23.0, x1 - 0.3, CY0 - 0.1, 'N', ('clothes', 'goods', 'clothes', 'goods', 'clothes', 'goods')[i], 10 + i * 7)
        # ... and its window on the car park: a shallow display
        room(x0 + 0.3, BY0 + 0.3, x1 - 0.3, BY0 + 3.2, floor='floor_w', open_side='S')
        with part('i'):
            for k in range(3):
                if i % 2 == 0: mannequin(x0 + 2.5 + k * 3.2, BY0 + 1.6, GOODS[(i + k) % 4], FL + 0.3)
                else: box(GOODS[(i + k) % 6] + '@60', (x0 + 2.0 + k * 3.2, BY0 + 1.2, FL + 1.0), (x0 + 3.0 + k * 3.2, BY0 + 1.9, FL + 1.5 + 0.2 * k))
                box('shelf@70', (x0 + 1.9 + k * 3.2, BY0 + 1.0, FL), (x0 + 3.1 + k * 3.2, BY0 + 2.2, FL + (0.3 if i % 2 == 0 else 1.0)))
            fS('panel_' + NAMES_S[i][1] + '@90', x0 + 0.3, x1 - 0.3, FL, 4.0, BY0 + 3.19)
            fD('lamp_in@90', x0 + 2.0, BY0 + 1.0, x1 - 2.0, BY0 + 1.2, 3.99)
    for i, (x0, x1) in enumerate(UNITS_N):
        n, pc, sg = NAMES_N[i]; shop_front(x0, x1, CY1, 'S', n, pc, sg)
        room(x0 + 0.3, CY1 + 0.1, x1 - 0.3, 48.0, open_side='S')
        dress_shop(x0 + 0.3, CY1 + 0.1, x1 - 0.3, 48.0, 'S', ('home', 'goods', 'clothes', 'goods')[i], 60 + i * 7)
    # ---- the anchors' rooms behind their fronts
    room(-CX - 7.0, 24.0, -CX - 0.1, 46.0, floor='floor_w', open_side='E'); room(CX + 0.1, 24.0, CX + 7.0, 46.0, floor='floor_w', open_side='W')
    with part('i'):
        for k in range(4):                                    # the food store: aisles of shelving, tills
            shelf_x(-CX - 6.6, -CX - 2.6, 25.0 + k * 2.2, 'N', 1.8, 200 + k, 0.5)
            shelf_x(-CX - 6.6, -CX - 2.6, 39.4 + k * 2.2, 'S', 1.8, 210 + k, 0.5)
        for k in range(2): counter(-CX - 2.4, 31.2 + k * 4.6, -CX - 1.4, 33.6 + k * 4.6)
        shelf_y(24.4, 45.6, -CX - 6.98, 'E', 2.4, 220, 0.5)
        for k in range(5): mannequin(CX + 2.0 + (k % 2) * 2.2, 26.0 + k * 4.2, GOODS[k % 4])      # the department store
        rail(CX + 3.6, CX + 6.4, 28.0, 230); rail(CX + 3.6, CX + 6.4, 34.0, 231); rail(CX + 3.6, CX + 6.4, 41.0, 232)
        table(CX + 2.2, 44.0, 2.0, 1.2, 0.85, 'veneer', 8, 233); counter(CX + 5.0, 36.5, CX + 6.0, 39.0)
        shelf_y(24.4, 45.6, CX + 6.98, 'W', 2.4, 234, 0.45)
        for (sx, yy) in ((-CX - 3.5, 35.0), (CX + 3.5, 35.0), (-CX - 3.5, 27.0), (CX + 3.5, 43.0)):
            fD('lamp_in@90', sx - 1.5, yy - 0.2, sx + 1.5, yy + 0.2, 3.99)
        light_in(-CX - 3.5, 35.0, 3.5, 1.0); light_in(CX + 3.5, 35.0, 3.5, 1.0)
    # ---- the food court: open to the concourse, three counters along its back, tables
    fU('floor_w', -12, CY1, 12, 58, FL + 0.003); fD('ceil', -12, CY1, 12, 58, 5.0)
    fS('wall_in', -12, 12, 5.0, CEIL, CY1 + 0.02); collide((-12, CY1 - 0.1, 5.0), (12, CY1 + 0.1, CEIL))
    fE('wall_in', CY1, 58, FL, 5.0, -12); fW('wall_in', CY1, 58, FL, 5.0, 12); fS('tile_w', -12, 12, FL, 5.0, 58)
    collide((-12.3, CY1 + 0.3, 0), (-12, 58, 5)); collide((12, CY1 + 0.3, 0), (12.3, 58, 5)); collide((-12, 58, 0), (12, 58.3, 5))
    fS('panel_c@120', -11, 11, 5.4, 6.6, CY1 - 0.01)
    with part('i'):
        text('sign_w_d', 'FOOD COURT', 0.75, (0, CY1 - 0.03, 5.7), 'S', 0.02)
        for k, (nm, pc, sg) in enumerate((('NOODLE YARD', 'a', 'sign_y_d'), ('BUN & EMBER', 'k', 'sign_o_d'), ('GELATO GIRO', 'f', 'sign_w_d'))):
            x0 = -11.0 + k * 7.5
            counter(x0, 54.6, x0 + 6.5, 55.4)
            box('chrome@60', (x0 + 0.3, 57.2, FL), (x0 + 6.2, 57.95, FL + 0.95), col=True)
            fS('panel_' + pc + '@90', x0, x0 + 6.5, 3.2, 4.6, 57.98); text(sg, nm, 0.5, (x0 + 3.25, 57.96, 4.05), 'S', 0.0, 0.9)
            for j in range(3): fS('screen_lit@70', x0 + 0.3 + j * 2.1, x0 + 2.0 + j * 2.1, 2.2, 3.1, 57.97)
            box('glass_i@45', (x0 + 3.6, 54.62, FL + 1.05), (x0 + 6.3, 55.3, FL + 1.45))
            for j in range(4): box(GOODS[(j + k) % 6] + '@30', (x0 + 3.8 + j * 0.6, 54.8, FL + 1.06), (x0 + 4.2 + j * 0.6, 55.1, FL + 1.2))
            fD('lamp_in@90', x0 + 1.0, 55.8, x0 + 5.5, 56.1, 4.99)
        r = random.Random(77)
        for i in range(4):
            for j in range(3):
                tx, ty = -8.4 + i * 5.6, 43.0 + j * 3.6
                cyl('chrome@45', (tx, ty, FL), (tx, ty, FL + 0.72), 0.05, 6); cyl('veneer@70', (tx, ty, FL + 0.72), (tx, ty, FL + 0.76), 0.55, 12)
                collide((tx - 0.4, ty - 0.4, 0), (tx + 0.4, ty + 0.4, FL + 0.76))
                for (dx, dy) in ((0.95, 0), (-0.95, 0), (0, 0.95), (0, -0.95)):
                    cx, cy = tx + dx, ty + dy
                    box(('fab_b@45', 'fab_c@45')[(i + j) % 2], (cx - 0.21, cy - 0.21, FL + 0.42), (cx + 0.21, cy + 0.21, FL + 0.47), bottom=True)
                    for (lx, ly) in ((-0.18, -0.18), (0.18, -0.18), (-0.18, 0.18), (0.18, 0.18)): cyl('chrome@28', (cx + lx, cy + ly, FL), (cx + lx, cy + ly, FL + 0.42), 0.015, 4, False)
                    bx, by = cx + dx * 0.22, cy + dy * 0.22
                    box(('fab_b@45', 'fab_c@45')[(i + j) % 2], (bx - (0.2 if dy else 0.02), by - (0.2 if dx else 0.02), FL + 0.47), (bx + (0.2 if dy else 0.02), by + (0.2 if dx else 0.02), FL + 0.9), bottom=True)
                    seat('chair', cx, cy, FL + 0.47, -dx, -dy)
                if r.random() < 0.6: box('goods_r@25', (tx - 0.2, ty - 0.14, FL + 0.76), (tx + 0.2, ty + 0.14, FL + 0.78)); cyl('goods_w@25', (tx + 0.1, ty + 0.25, FL + 0.76), (tx + 0.1, ty + 0.25, FL + 0.88), 0.04, 6)
        for sx in (-10.8, 10.8): box('shelf@60', (sx - 0.5, 50.5, FL), (sx + 0.5, 52.0, FL + 1.2), col=True)      # tray stations
        for (lx, ly) in ((-6, 46), (6, 46), (-6, 51), (6, 51)): light_in(lx, ly, 4.4, 0.9)
        for (lx, ly) in ((-6, 46), (0, 46), (6, 46), (-6, 51), (0, 51), (6, 51)): cyl('lamp_in@90', (lx, ly, 4.9), (lx, ly, 4.99), 0.35, 10)
        # ---- the cafe in the hall: a kiosk, small tables
        kx, ky = -4.6, 19.0
        box('veneer@90', (kx - 2.2, ky - 1.4, FL), (kx + 2.2, ky - 1.0, FL + 1.1)); box('veneer@90', (kx - 2.2, ky - 1.4, FL), (kx - 1.8, ky + 1.4, FL + 1.1)); box('veneer@90', (kx - 2.2, ky + 1.0, FL), (kx + 2.2, ky + 1.4, FL + 1.1))
        box('worktop@90', (kx - 2.25, ky - 1.45, FL + 1.1), (kx + 2.25, ky - 0.95, FL + 1.15), bottom=True)
        collide((kx - 2.2, ky - 1.4, 0), (kx + 2.2, ky + 1.4, FL + 1.15))
        box('chrome@45', (kx - 1.5, ky + 1.0, FL + 1.1), (kx - 0.7, ky + 1.35, FL + 1.55)); box('glass_i@45', (kx + 0.2, ky - 1.4, FL + 1.15), (kx + 1.9, ky - 1.0, FL + 1.55))
        for sx in (-2.1, 2.1): cyl('steel@90', (kx + sx, ky - 1.3, FL + 1.1), (kx + sx, ky - 1.3, 3.0), 0.04, 6)
        box('panel_e@120', (kx - 2.3, ky - 1.5, 3.0), (kx + 2.3, ky + 1.5, 3.5), bottom=True)
        text('sign_w_d', 'COPPER KETTLE', 0.3, (kx, ky - 1.52, 3.12), 'S', 0.0); text('sign_w_d', 'COFFEE', 0.3, (kx + 2.32, ky, 3.12), 'E', 0.0)
        fD('lamp_in@90', kx - 1.8, ky - 0.6, kx + 1.8, ky + 0.6, 2.99); light_in(kx, ky - 2.0, 2.8, 0.8)
        for k in range(4):
            tx, ty = 2.6 + (k % 2) * 3.0, 15.5 + (k // 2) * 4.2
            cyl('chrome@45', (tx, ty, FL), (tx, ty, FL + 0.72), 0.04, 6); cyl('wood@70', (tx, ty, FL + 0.72), (tx, ty, FL + 0.75), 0.4, 10)
            collide((tx - 0.3, ty - 0.3, 0), (tx + 0.3, ty + 0.3, FL + 0.75))
            for dx in (-0.75, 0.75):
                box('leather@45', (tx + dx - 0.2, ty - 0.2, FL + 0.42), (tx + dx + 0.2, ty + 0.2, FL + 0.47), bottom=True); cyl('chrome@28', (tx + dx, ty, FL), (tx + dx, ty, FL + 0.42), 0.03, 5)
                seat('chair', tx + dx, ty, FL + 0.47, -dx, 0)
        # ---- the concourse's furniture: benches back to back round planters, bins, an information stand, banners
        for cx in (-33, -20, 20, 33):
            box('conc_p@90', (cx - 1.5, 34.3, FL), (cx + 1.5, 35.7, FL + 0.5), col=True); fU('soil@60', cx - 1.4, 34.4, cx + 1.4, 35.6, FL + 0.51)
            planter(cx - 1.3, 34.5, cx + 1.3, 35.5, FL + 0.45, 'in')
            for (sy, dy) in ((33.75, -1), (36.25, 1)):
                box('wood@70', (cx - 1.4, sy - 0.25, FL + 0.4), (cx + 1.4, sy + 0.25, FL + 0.46), bottom=True)
                for sx in (-1.2, 1.15): box('metal_d@60', (cx + sx, sy - 0.22, FL), (cx + sx + 0.05, sy + 0.22, FL + 0.4))
                collide((cx - 1.4, sy - 0.25, 0), (cx + 1.4, sy + 0.25, FL + 0.46))
                for sx in (-0.7, 0.7): seat('bench', cx + sx, sy, FL + 0.46, 0, dy)
            cyl('metal_d@60', (cx + 2.3, 35, FL), (cx + 2.3, 35, FL + 0.9), 0.2, 10); collide((cx + 2.1, 34.8, 0), (cx + 2.5, 35.2, FL + 0.9))
        for (px, py) in ((-7.0, 28.5), (7.0, 28.5), (-11.0, 39.0), (11.0, 39.0), (-41, 31.5), (41, 31.5), (-41, 38.5), (41, 38.5), (-7.2, BY0 + 1.2), (7.2, BY0 + 1.2)):
            cyl('pot@70', (px, py, FL), (px, py, FL + 0.6), 0.3, 10, True, 0.38); pot('any', px, py, FL + 0.55, 0.34); collide((px - 0.35, py - 0.35, 0), (px + 0.35, py + 0.35, FL + 0.6))
        box('panel_k@90', (-0.6, 31.0, FL), (0.6, 31.3, FL + 2.1), col=True); fS('screen_lit@70', -0.5, 0.5, FL + 0.9, FL + 2.0, 30.99); text('sign_w_d', 'INFORMATION', 0.11, (0, 30.98, FL + 0.6), 'S', 0.0)
        for k, cx in enumerate((-36, -26, -14, 14, 26, 36)):
            for yy in (31.3, 38.7):
                quad2(('panel_a@90', 'panel_c@90', 'panel_e@90')[k % 3], (cx - 0.45, yy, 4.4), (cx + 0.45, yy, 4.4), (cx + 0.45, yy, 6.6), (cx - 0.45, yy, 6.6))
        for k in range(12):                                   # the concourse's lamps: rings under the ceiling
            cx = -38.5 + k * 7.0
            for yy in (31.2, 38.8): cyl('lamp_in@120', (cx, yy, CEIL - 0.06), (cx, yy, CEIL - 0.01), 0.4, 10)
            if k % 2 == 0: light_in(cx + 3.5, 35.0, 5.6, 1.1)
        for yy in (12.0, 19.0, 26.0):
            for sx in (-4.0, 4.0): cyl('lamp_in@120', (sx, yy, 7.9), (sx, yy, 7.99), 0.5, 10)
            light_in(0, yy, 6.0, 1.1)
        light_in(0, BY0 - 3.0, 6.0, 1.0)
    # ---- where shoppers walk
    nodes = [('h0', 0, BY0 - 10), ('h1', 0, BY0 - 2), ('h2', 0, 20), ('c0', 0, 35), ('c1', -15, 35), ('c2', -30, 35), ('c3', -42, 35), ('c4', 15, 35), ('c5', 30, 35), ('c6', 42, 35), ('f0', 0, 44), ('f1', 0, 52)]
    for (nm, x, y) in nodes: rec(NAV, 'node %s %.3f %.3f %.3f' % (nm, -x, FL, y))
    for (a, b) in (('h0', 'h1'), ('h1', 'h2'), ('h2', 'c0'), ('c0', 'c1'), ('c1', 'c2'), ('c2', 'c3'), ('c0', 'c4'), ('c4', 'c5'), ('c5', 'c6'), ('c0', 'f0'), ('f0', 'f1')): rec(NAV, 'link %s %s' % (a, b))
    for (x, y, yaw) in ((-24.0, 32.0, 0.4), (-23.2, 31.2, -2.3), (-24.6, 31.0, 2.6), (25.0, 38.0, 1.2), (25.8, 38.8, -1.9), (3.0, BY0 - 9.0, 0.5), (3.8, BY0 - 9.8, -2.4)):
        rec(NAV, 'spot group %.3f %.3f %.3f %.4f' % (-x, FL, y, yaw))


def shop_front_y(x, face, name, pc, sg):
    """An anchor's front across the concourse's end (along y at x, looking `face`)."""
    f = fE if face == 'E' else fW
    sgn = 1 if face == 'E' else -1
    ym = (CY0 + CY1) / 2
    glazing_y(CY0 + 0.3, ym - 2.2, x, FL, SHOP_H, face, 'glass_i'); glazing_y(ym + 2.2, CY1 - 0.3, x, FL, SHOP_H, face, 'glass_i')
    f('wall_in', CY0, CY1, SHOP_H, CEIL, x + sgn * 0.12)
    (fW if face == 'E' else fE)('wall_in', CY0, CY1, SHOP_H, 4.0, x - sgn * 0.12)
    fD('wall_in', x - 0.12, CY0, x + 0.12, CY1, SHOP_H)
    collide((x - 0.12, CY0, SHOP_H), (x + 0.12, CY1, CEIL))
    f('panel_' + pc, CY0 + 0.8, CY1 - 0.8, SHOP_H + 0.25, SHOP_H + 1.65, x + sgn * 0.14)
    with part('i'): text(sg + '_d', name, 0.62, (x + sgn * 0.16, ym, SHOP_H + 0.7), face, 0.02, 0.8)
    # (the anchor's side walls beside its mouth: from the concourse's corner to its room)
    for (ya, yb) in ((24.0, CY0), (CY1, 46.0)):
        (fW if face == 'E' else fE)('wall_in', ya, yb, FL, 4.0, x - sgn * 0.1)
        collide((x - 0.2, ya, 0), (x + 0.2, yb, 4.0))


# ------------------------------------------------------------------ build all levels
def build():
    car_park(); plaza(); pylon(-67.5, -73.0); outside()
    if LOD == 0: inside()


for LOD in (0, 1, 2):
    RNG.seed(5)
    build()
LOD = 0


def gp(p): return (-p[0], p[2], p[1])                    # the script's frame -> the game's (the half turn)
def gn(n): return (-n[0], n[2], n[1])


def write_mesh(name, pred):
    tris = 0
    with open(os.path.join(OUT, name), 'w') as f:
        for g in sorted(G):
            if not pred(g): continue
            v = G[g]
            f.write('mesh %s %d\n' % (g, len(v) // 3)); tris += len(v) // 3
            for p, n, uv in v:
                a, b = gp(p), gn(n)
                f.write('%.4f %.4f %.4f %.3f %.3f %.3f %.4f %.4f\n' % (a[0], a[1], a[2], b[0], b[1], b[2], uv[0], uv[1]))
    return tris


def count(pre): return sum(len(v) for g, v in G.items() if g.startswith(pre)) // 3, sum(1 for g in G if g.startswith(pre))


write_mesh('mall.mesh', lambda g: g.startswith(('s.', 'p.', 'l1.')))
write_mesh('mall_in.mesh', lambda g: g.startswith('i.'))
write_mesh('mall_far.mesh', lambda g: g.startswith('l2.'))
with open(os.path.join(OUT, 'mall.col'), 'w') as f:
    f.write('# Kestrel Court (tools/mall/make_mall.py): the plot in the game\'s frame from its origin (x east, y up, z south) -\n')
    f.write('# colliders, lamps, roofs, pads, planting, bays (x y z yaw toward: 0 the far rows, 1 the row by the doors)\n')
    f.write('building %.3f %.3f %.3f %.3f\n' % (-BX1, BY0, -BX0, BY1))
    f.write('gate %.3f %.3f %.3f\n' % (-PX, TOP, -77.5))
    for lo, hi in COL: f.write('box %.3f %.3f %.3f %.3f %.3f %.3f\n' % (-hi[0], lo[2], lo[1], -lo[0], hi[2], hi[1]))
    for p in L: f.write('light %.3f %.3f %.3f\n' % gp(p))
    for p in LIN: f.write('lightin %.3f %.3f %.3f %.2f\n' % (gp(p) + (p[3],)))
    for (x0, y0, x1, y1, top) in SH: f.write('shelter %.3f %.3f %.3f %.3f %.3f 1.5\n' % (-x1, y0, -x0, y1, top))       # (1.5 m of paving round a roof kept clear of snow)
    for (x0, y0, x1, y1, h) in PAD: f.write('pad %.3f %.3f %.3f %.3f %.3f %.3f\n' % (-x1, y0, -x0, y1, h, h))
    for (t,) in TXT: f.write(t + '\n')
    for (x, y, nose, toward) in BAYS: f.write('bay %.3f %.3f %.3f %.4f %.2f\n' % (-x, TOP, y, gyaw(0, nose), toward))
    f.write('nograss %.3f %.3f %.3f %.3f\n' % (-PX - 0.4, -PY - 0.4, PX + 0.4, PY + 0.4))       # (no grass through the paving)
with open(os.path.join(OUT, 'mall.nav'), 'w') as f:
    f.write('# Kestrel Court: where shoppers sit, stand and walk - game space (x east, y up, z south), from the plot\'s origin\n')
    for (t,) in NAV: f.write(t + '\n')

for pre, what in (('s.', 'shell'), ('p.', 'car park furniture'), ('i.', 'dressing'), ('l1.', 'mid model'), ('l2.', 'far model')):
    t, n = count(pre)
    print('MALL %s: %d triangles in %d groups' % (what, t, n))
print('MALL %d colliders, %d lamps, %d lamps inside, %d roofs, %d bays, %d garden lines' % (len(COL), len(L), len(LIN), len(SH), len(BAYS), len(TXT)))
