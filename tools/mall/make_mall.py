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
#   mall.paint     THE MARKINGS (2026-12-11, agent "mall5"; engine/paint.h, tools/paint/paint_lib.py): bay lines, the blue
#                  bays with their wheelchair, the aisles' arrows, every zebra, stop and give-way line, the hatched walkway
#                  and dock - paint on the asphalt, in no model (mp_rect / mp_on below; mall_roads.py zebra, stop_bar, arrow)
# ONE CODE PATH makes all three levels (LOD; `upto(n)` = also in the coarser models up to n, `only(n...)`): the
# coarse models are the same walls with less on them.
#
# THE PLOT: 156 m (x) by 162 m (y), the origin at its CENTRE, the terrace at z = 0. The script's frame (Blender:
# X, Y, Z up) has the building's FRONT toward -Y, and so has the game's since 2026-12-11 (agent "mall4": the centre moved
# 50 m south and faces SOUTH, toward its main entrance off the south highway): game x = X, y = Z, z = -Y. (Until then the
# game's frame was this one turned half round and the front looked north.) Keep place.pkg, mall.places, mall.roads and
# src/engine/mall_park.h (whose layout numbers are the old turned frame: to_plot) in step.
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
exec(open(os.path.join(ROOT, 'tools', 'paint', 'paint_lib.py')).read())      # (PAINT, p_line, p_zebra ..: the markings are paint)
BLUE = 'rgb 0.10 0.25 0.62'
LOD = 0; SET = 's'; MAXLOD = 0; ONLY = None

TOP, FL = 0.06, 0.20                    # the asphalt's top; the plaza's pavers and the floor inside
PX, PY = 78.0, 81.0                     # the plot's half sizes
BX0, BX1, BY0, BY1 = -60.0, 60.0, 8.0, 72.0     # the building
H = 8.0                                 # the roof slab's top; the parapet's 8.6
CX = 44.0                               # the concourse runs from -CX to CX ...
CY0, CY1 = 30.0, 40.0                   # ... between these
HALL = 8.0                              # the entrance hall's half width
SHOP_H, CEIL = 4.2, 7.4                 # a shop front's head (and a shop's ceiling); the galleria's ceiling (2026-12-10: 3.6, 7.0)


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


def tri(g, a, b, c, n=None, uv=None):
    """uv: the corners' own (an atlas' picture, a template's metres); else metres on the face's plane."""
    if skip(): return
    a, b, c = Vector(a), Vector(b), Vector(c)
    fn = (b - a).cross(c - a)
    if fn.length < 1e-10: return
    fn.normalize()
    N = [fn, fn, fn] if n is None else [Vector(x).normalized() for x in n]
    T = (planar_uv(a, fn), planar_uv(b, fn), planar_uv(c, fn)) if uv is None or uv[0] is None else uv
    key = (SET + '.' + g) if LOD == 0 else ('l%d.' % LOD + g.split('@')[0])
    G.setdefault(key, []).extend([(a, N[0], T[0]), (b, N[1], T[1]), (c, N[2], T[2])])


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


def light_in(x, y, z, k=0.8, spot=None):
    """A lamp inside (day and night). spot = (dx, dy, dz, inner, outer): a SPOT LAMP - its axis in this script's frame and
    the half angles of its cone in degrees (place_package.h RoomLamp; 2026-12-10, agent "mallnight")."""
    if LOD or skip(): return
    LIN.append((x, y, z, k, spot))


def rec(lst, *v):
    if LOD or skip(): return
    lst.append(v)


def mp_on():
    """Paint is written once: with the near model."""
    return LOD == 0 and not skip()


def mp_rect(x0, y0, x1, y1, colour, z=None, **o):
    """A rectangle of PAINT on the plot's paving (this script's plan; a stripe along its longer side)."""
    if mp_on(): p_rect(x0, -max(y0, y1), x1, -min(y0, y1), TOP if z is None else z, colour, **o)


def gyaw(dx, dy):
    """The game's yaw (forward = (sin, ., -cos)) of the script's direction (dx, dy)."""
    return math.atan2(dx, dy)


def seat(kind, x, y, z, dx, dy): rec(NAV, 'seat %s %.3f %.3f %.3f %.4f' % (kind, x, z, -y, gyaw(dx, dy)))
def plant(kind, x, y, z, h, where='out'): rec(TXT, 'plant %s %.3f %.3f %.3f %.3f %s' % (kind, x, z, -y, h, where))
def pot(kind, x, y, z, r, where='in'): rec(TXT, 'pot %s %.3f %.3f %.3f %.3f %s' % (kind, x, z, -y, r, where))
def planter(x0, y0, x1, y1, z, where='out', style='mixed'): rec(TXT, 'planter %.3f %.3f %.3f %.3f %.3f %s %s' % (min(x0, x1), -max(y0, y1), max(x0, x1), -min(y0, y1), z, where, style))


# ------------------------------------------------------------------ the car park
ISL_Y = [(-74.0, -72.0), (-55.5, -52.75), (-36.25, -33.5), (-17.0, -14.0)]      # the islands along x (between the rows)
ROWS = [(-72.0, 1), (-60.5, -1), (-52.75, 1), (-41.25, -1), (-33.5, 1), (-22.0, -1)]      # a row of bays: its low y, the way its cars nose (+1: toward +y)
BAY_W, BAY_L = 2.56, 5.0
HALF = ((-69.5, -5.5), (5.5, 69.5))


def island(x0, y0, x1, y1, trees=0, lamp=None, gap=None, ends=True):
    """A kerbed island with mulch and trees; `lamp`: x positions of lamp masts; `gap`: (xa, xb) left open across it (a
    walkway goes through: two islands, the trees keep their places but for one that would stand in it). trees: how many,
    spread evenly - or their x themselves (a row island's trees stand ON A BAY LINE, between two cars, never before a
    car's nose). ends=False: no kerb across its two ends (a rounded cap goes on there: cap_island)."""
    for (xa, xb) in (((x0, gap[0]), (gap[1], x1)) if gap and x0 < gap[0] and gap[1] < x1 else ((x0, x1),)):
        ea, eb = ends or xa != x0, ends or xb != x1
        with upto(1): fU('green', xa + (0.15 if ea else 0.0), y0 + 0.15, xb - (0.15 if eb else 0.0), y1 - 0.15, 0.17)
        for (a, b, on) in (((xa, y0), (xb, y0 + 0.15), True), ((xa, y1 - 0.15), (xb, y1), True), ((xa, y0), (xa + 0.15, y1), ea), ((xb - 0.15, y0), (xb, y1), eb)):
            if on: box('kerb@220', (a[0], a[1], TOP - 0.02), (b[0], b[1], 0.20))
        collide((xa, y0, -0.3), (xb, y1, 0.20))
    long_x = (x1 - x0) > (y1 - y0)
    spots = list(trees) if isinstance(trees, (list, tuple)) else None
    for k in range(len(spots) if spots is not None else trees):
        t = (k + 0.5) / (trees if spots is None else 1)
        px, py = (x0 + (x1 - x0) * t, (y0 + y1) / 2) if long_x else ((x0 + x1) / 2, y0 + (y1 - y0) * t)
        if spots is not None: px, py = spots[k], (y0 + y1) / 2
        if gap and gap[0] - 1.2 < px < gap[1] + 1.2: continue
        plant('tree', px, py, 0.17, 4.6 + 1.6 * RNG.random())
        collide((px - 0.12, py - 0.12, 0), (px + 0.12, py + 0.12, 2.2))
    for lx in (lamp or ()): lamp_mast(lx, (y0 + y1) / 2)


def cap_island(xin, xout, y0, y1, r=1.5, tree=False):
    """THE END OF A BLOCK OF BAYS (2026-12-10, agent "mall3"; the traffic's finding: the aisles were closed at both ends
    by an island across them, and cars drove over 2 m of kerb and mulch). A kerbed island only as long as the bays it
    ends - one row, or two nose to nose with their row island between - from the bays' side `xin` out to `xout`, its two
    outer corners rounded to r metres: the kerb a car turns round from the ring road (or the middle lane) into the
    aisle, which is OPEN. tree: one in its middle."""
    sg = 1.0 if xout > xin else -1.0
    n = 6
    arc0 = [(xout - sg * r + sg * r * math.sin(0.5 * math.pi * k / n), y0 + r - r * math.cos(0.5 * math.pi * k / n)) for k in range(n + 1)]
    arc1 = [(xout - sg * r + sg * r * math.cos(0.5 * math.pi * k / n), y1 - r + r * math.sin(0.5 * math.pi * k / n)) for k in range(n + 1)]
    out = [(xin, y0)] + arc0 + arc1 + [(xin, y1)]
    cx, cy = (xin + xout) / 2, (y0 + y1) / 2
    def inner(p):                                    # (15 cm in from the outline: toward the middle, more along the long side)
        dx, dy = cx - p[0], cy - p[1]
        return (p[0] + 0.15 * (1 if dx > 0 else -1) * min(1.0, abs(dx) / 0.5), p[1] + 0.15 * (1 if dy > 0 else -1) * min(1.0, abs(dy) / 0.5))
    inn = [inner(p) for p in out]
    def up(g, a, b, c, z):
        if (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]) > 0: tri(g, (a[0], a[1], z), (b[0], b[1], z), (c[0], c[1], z))
        else: tri(g, (a[0], a[1], z), (c[0], c[1], z), (b[0], b[1], z))
    with upto(1):
        for i in range(len(inn) - 1): up('green', (cx, cy), inn[i], inn[i + 1], 0.17)
        up('green', (cx, cy), inn[-1], inn[0], 0.17)
    m = len(out)
    for i in range(m):
        a, b, ia, ib = out[i], out[(i + 1) % m], inn[i], inn[(i + 1) % m]
        up('kerb@220', a, b, ib, 0.20); up('kerb@220', a, ib, ia, 0.20)
        q = [(a[0], a[1], TOP - 0.02), (b[0], b[1], TOP - 0.02), (b[0], b[1], 0.20), (a[0], a[1], 0.20)]
        nrm = (Vector(q[1]) - Vector(q[0])).cross(Vector(q[2]) - Vector(q[0]))
        if nrm.x * ((a[0] + b[0]) / 2 - cx) + nrm.y * ((a[1] + b[1]) / 2 - cy) >= 0: quad('kerb@220', *q)
        else: quad('kerb@220', q[3], q[2], q[1], q[0])
    lo, hi = min(xin, xout - sg * r), max(xin, xout - sg * r)
    collide((lo, y0, -0.3), (hi, y1, 0.20))
    collide((min(xout - sg * r, xout), y0 + r, -0.3), (max(xout - sg * r, xout), y1 - r, 0.20))
    collide((min(xout - sg * r, xout - sg * 0.45), y0 + 0.45, -0.3), (max(xout - sg * r, xout - sg * 0.45), y1 - 0.45, 0.20))
    if tree:
        plant('tree', cx, cy, 0.17, 4.6 + 1.6 * RNG.random())
        collide((cx - 0.12, cy - 0.12, 0), (cx + 0.12, cy + 0.12, 2.2))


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
    mast_banners(x, y)


def mast_banners(x, y):
    """THE CENTRE'S BANNERS on a car park mast (2026-12-10, agent "brand"): two hung either side of it across the aisles'
    way (a driver in an aisle sees their faces), 0.8 x 2.0 m, 4.2 - 6.2 m up, on steel arms; the centre's own on one side,
    on every other mast a shop's (the brand atlas' banner cells) on the other. Self-lit (`brand`): lit at night, a
    panel by day; drawn within 150 m."""
    k = int(round(abs(x) * 0.37 + abs(y) * 0.71)) % 4
    with part('p'):
        for sy in (-1, 1):
            slug = 'kestrel_court' if (sy < 0 or k < 2) else ('saltline', 'dapple')[k % 2]
            yc = y + sy * 0.58
            for z in (4.15, 6.25): cyl('steel@150', (x, y + sy * 0.08, z), (x, y + sy * 1.0, z), 0.018, 6)
            box('panel_k@150', (x - 0.012, yc - 0.41, 4.18), (x + 0.012, yc + 0.41, 6.22), bottom=True)
            for fc in ('E', 'W'): brand_face('brand@150', x, yc, 4.2, 2.0, fc, MB.BANNER[slug], 0.014, w=0.8)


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
    # (their trees on bay lines - between two cars - clear of the masts on lines 5 and 20 and of the walkway)
    for k, (y0, y1) in enumerate(ISL_Y):
        for (x0, x1) in HALF:
            lamps = [x0 + (x1 - x0) * t for t in (0.2, 0.8)] if k in (1, 2) else [x0 + (x1 - x0) * 0.5] if k == 0 else []
            island(x0, y0, x1, y1, trees=[x0 + j * BAY_W for j in ((2, 9, 16, 23) if k in (1, 2) else (6, 17))], lamp=lamps, gap=WALK, ends=False)
    # THE BLOCKS' ENDS: a rounded cap at each end of every block of bays (the single rows by the ring road and by the
    # front road with their island, the double rows with theirs) - and every aisle open at both ends, onto the ring
    # road's legs and onto the middle lane (cap_island). The caps by the middle lane carry a tree.
    for (ya, yb) in ((-74.0, -67.0), (-60.5, -47.75), (-41.25, -28.5), (-22.0, -14.0)):
        for (xin, xout) in ((-69.5, -71.5), (-5.5, -3.5), (5.5, 3.5), (69.5, 71.5)): cap_island(xin, xout, ya, yb, tree=abs(xin) < 10)
    # the beds along the building's sides
    # (the west one begins where the plaza's west end stops: EXT_Y1 - mall_roads.py, the west gate's crossing lands there)
    for (xa, xb) in ((BX0 - 9.5, BX0 - 2.5), (BX1 + 2.5, BX1 + 9.5)): island(xa, EXT_Y1 if xa < 0 else BY0 - 13.0, xb, BY1 - 6.0, trees=4)
    # ... and the plaza runs on east to the ring road, where the east gate's crossing lands (2026-12-10: mall_roads.py park_walks)
    with upto(1): fU('paver', BX0 - 9.5, BY0 - 15.0, BX0 - 2.5, EXT_Y1, FL)
    fS('kerb@220', BX0 - 9.5, BX0 - 2.5, TOP - 0.02, FL, BY0 - 15.0); fW('kerb@220', BY0 - 15.0, EXT_Y1, TOP - 0.02, FL, BX0 - 9.5)
    rec(PAD, BX0 - 9.5, BY0 - 15.0, BX0 - 2.5, EXT_Y1, FL)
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
                    mp_rect(xx - 0.07, y0, xx + 0.07, y0 + BAY_L, 'white')
                k = 0
                while k < n:
                    if WALK[0] - 0.1 < x0 + (k + 0.5) * BAY_W < WALK[1] + 0.1: k += 1; continue      # (the marked walkway: mall_roads.py park_walks)
                    if (ri, hi, k) in shelters:
                        trolley_shelter(x0 + k * BAY_W, y0); k += 2; continue
                    # (the row nearest the doors, by the middle: wide bays with a blue field)
                    if ri == 5 and abs(x0 + (k + 0.5) * BAY_W) < 14:
                        mp_rect(x0 + k * BAY_W + 0.3, y0 + 0.4, x0 + (k + 1) * BAY_W - 0.3, y0 + BAY_L - 0.4, BLUE, order=-1)
                        if mp_on(): p_symbol((x0 + (k + 0.5) * BAY_W, TOP, -(y0 + BAY_L / 2)), gyaw(0, -nose), 1.5, 'wheelchair', 'white')      # (read by who drives in)
                    toward = ri / 5.0
                    # (a car stands 15 cm from the bay's middle toward the AISLE - `nose` points from the bay to its aisle: the
                    #  longest of the game's cars is 5.3 m in a bay of 5 - centred, its nose stood in the island's kerb. 2026-12-11, agent
                    #  "mall4": the point moved toward the island until then, against this comment; the traffic's "cross2" found it.)
                    if LOD == 0: BAYS.append((x0 + (k + 0.5) * BAY_W, y0 + BAY_L / 2 + nose * 0.15, nose, toward))
                    k += 1
        # ARROWS IN THE AISLES, one on each lane (engine/mall_park.h kAisleZ, kLaneOff: of an aisle's two lanes the one nearer
        # the building runs east, the other west - the west half's way in and the east half's way out, and the reverse),
        # the crossing before the doors (its bars across the walk), the yellow hatch before the dock - all PAINT.
        if mp_on():
            for ya in (-63.75, -44.5, -25.25):
                for xa in (-55, -25, 25, 44):      # (44: clear of the walkway at 51.6 .. 54.1)
                    p_arrow((xa - 2.0, TOP, -(ya + 1.4)), gyaw(1, 0), 'ahead', 2.6, 'white')
                    p_arrow((xa + 2.0, TOP, -(ya - 1.4)), gyaw(-1, 0), 'ahead', 2.6, 'white')
            p_zebra((0.05, TOP, 10.5), 0.0, 6.2, 8.5, 0.5, 0.5, 'white')          # the crossing (park:doors)
            # (12 yellow stripes 3 m apart, leaning 2 m in 5.2: one hatched polygon)
            p_hatch([(16.0, TOP, -(BY1 + 8.6)), (54.0, TOP, -(BY1 + 8.6)), (54.0, TOP, -(BY1 + 3.4)), (16.0, TOP, -(BY1 + 3.4))], 0.37, 2.80, 111.04, 'yellow')
    # trees along the plot's edges, on its rim. (2026-12-09, measured from the car park's middle: 102 trees cost
    # 1.5 ms of the frame - the shadow and occlusion rays through their leaves - against 0.8 for the whole mall
    # with its 96 parked cars. 57 now: every other one here, four to an island.)
    for k in range(0, 13, 2):
        for sx in (-1, 1):
            th = 5.2 + 1.8 * RNG.random()
            if sx < 0 and abs(-PY + 6 + k * 12.3 - GATE_E_Y) < 8.0: continue      # (none in the west gate's mouth)
            plant('tree', sx * (PX - 0.9), -PY + 6 + k * 12.3, TOP, th)
    for k in range(0, 12, 2): plant('tree', -PX + 8 + k * 12.6, PY - 0.9, TOP, 5.5 + 1.5 * RNG.random())


def plaza():
    """Before the front: bollards along the kerb, benches, bins, planters, bike stands, flag poles."""
    with part('p'):
        for k in range(47):
            x = -57.5 + k * 2.5
            if abs(x) < 4.0 or WALK[0] - 0.6 < x < WALK[1] + 0.6: continue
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
    """The sign the highways see: two posts and between them the centre's PYLON PANEL (2026-12-10, agent "brand": the brand
    atlas' pylon picture - the stacked lockup and the two anchors on charcoal in a gold frame - on both faces, 4 x 12 m,
    self-lit; it was letters of Blender's font on four coloured panels)."""
    with upto(1):
        for sx in (-2.4, 2.4): box('clad_d', (x + sx - 0.35, y - 0.35, TOP), (x + sx + 0.35, y + 0.35, 17.0))
        box('panel_k', (x - 2.05, y - 0.3, 4.4), (x + 2.05, y + 0.3, 16.8), bottom=True)
    with only(2):
        box('clad_d', (x - 2.8, y - 0.4, TOP), (x + 2.8, y + 0.4, 4.4), top=False)
        box('panel_k', (x - 2.05, y - 0.3, 4.4), (x + 2.05, y + 0.3, 16.8))
    with upto(2):
        for f in ('S', 'N'): brand_face('brand', x, y, 4.6, 12.0, f, MB.PYLON, 0.31)
    collide((x - 2.75, y - 0.35, 0), (x - 2.05, y + 0.35, 17)); collide((x + 2.05, y - 0.35, 0), (x + 2.75, y + 0.35, 17))
    collide((x - 2.05, y - 0.3, 4.4), (x + 2.05, y + 0.3, 16.8))
    light_out(x, y - 3.0, 9.0)


# ------------------------------------------------------------------ the building's outside
UNITS_S = [(-44, -32), (-32, -20), (-20, -8), (8, 20), (20, 32), (32, 44)]       # the shops south of the concourse (their windows look on the car park)
UNITS_N = [(-44, -28), (-28, -12), (12, 28), (28, 44)]                              # ... and north of it
# (name, livery of its window display, the old sign's colour, its slug in the brand atlas - tools/mall/mall_brand.py)
NAMES_S = [('PELLO SHOES', 'a', 'sign_w', 'pello'), ('MIRU BOOKS', 'c', 'sign_y', 'miru'), ('TANDEM SPORT', 'd', 'sign_w', 'tandem'), ('LUMO OPTIC', 'e', 'sign_w', 'lumo'), ('DAPPLE KIDS', 'f', 'sign_y', 'dapple'), ('QUILL & INK', 'b', 'sign_w', 'quill_ink')]
NAMES_N = [('NOOKERY HOME', 'e', 'sign_w', 'nookery'), ('VOLTWORKS', 'b', 'sign_y', 'voltworks'), ('SALTLINE SURF', 'c', 'sign_w', 'saltline'), ('SORREL PHARMACY', 'c', 'sign_w', 'sorrel')]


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
        box('clad_d', (-9.15, BY0 - 6.2, 9.5), (9.15, BY0 - 5.5, 12.5)); brand_face('brand', 0.0, BY0 - 6.25, 9.7, 2.6, 'S', MB.WORD['kestrel_court'])
        box('clad_d', (BX0, BY0 - 4.2, 4.0), (-9, BY0, 4.5), bottom=True); box('clad_d', (9, BY0 - 4.2, 4.0), (BX1, BY0, 4.5), bottom=True)
        box('win_lit', (-42, 31, P), (42, 39, P + 1.8)); box('win_lit', (-5, 13, P), (5, 28, P + 2.2))
    # ---- the roof (near and mid)
    with upto(1):
        # (round the galleria's vault, VX x 31 .. 39, and the atrium's lantern, -5 .. 5 x 13 .. 28: mall_inside.py)
        fU('roof', BX0 + 0.4, BY0 + 0.4, BX1 - 0.4, 12.75, H)
        fU('roof', BX0 + 0.4, 12.75, -5.25, 28.25, H); fU('roof', 5.25, 12.75, BX1 - 0.4, 28.25, H)
        fU('roof', BX0 + 0.4, 28.25, BX1 - 0.4, 30.75, H)
        fU('roof', BX0 + 0.4, 30.75, -42.25, 39.25, H); fU('roof', 42.25, 30.75, BX1 - 0.4, 39.25, H)
        fU('roof', BX0 + 0.4, 39.25, BX1 - 0.4, BY1 - 0.4, H)
        # the parapet: its inner faces and coping
        fN('clad', BX0, BX1, H, P, BY0 + 0.4); fS('clad', BX0, BX1, H, P, BY1 - 0.4); fE('clad', BY0, BY1, H, P, BX0 + 0.4); fW('clad', BY0, BY1, H, P, BX1 - 0.4)
        fU('coping', BX0 - 0.05, BY0 - 0.05, BX1 + 0.05, BY0 + 0.45, P + 0.02); fU('coping', BX0 - 0.05, BY1 - 0.45, BX1 + 0.05, BY1 + 0.05, P + 0.02)
        fU('coping', BX0 - 0.05, BY0, BX0 + 0.45, BY1, P + 0.02); fU('coping', BX1 - 0.45, BY0, BX1 + 0.05, BY1, P + 0.02)
        # the galleria's glass vault and the atrium's lantern (mall_inside.py)
        skylights_outside()
        # the roof plant: air handling units, a chiller compound
        for (x, y) in ((-48, 18), (-24, 18), (24, 18), (48, 18), (-36, 56), (36, 56)):
            box('plant_g', (x - 2.4, y - 1.4, H + 0.3), (x + 2.4, y + 1.4, H + 2.2))
        box('clad_d', (-8, 52, H), (8, 64, H + 2.6))
    for (x, y) in ((-48, 18), (-24, 18), (24, 18), (48, 18), (-36, 56), (36, 56)):
        for sx in (-1.6, 1.6): box('steel@160', (x + sx - 0.2, y - 1.6, H), (x + sx + 0.2, y + 1.6, H + 0.3))
        cyl('black@160', (x - 1.2, y, H + 2.2), (x - 1.2, y, H + 2.35), 0.8, 12); cyl('black@160', (x + 1.2, y, H + 2.2), (x + 1.2, y, H + 2.35), 0.8, 12)
        box('steel@200', (x + 2.4, y - 0.5, H + 0.6), (x + 6.5, y + 0.5, H + 1.5), bottom=True)                 # a duct
        box('steel@200', (x + 5.5, y - 0.5, H), (x + 6.5, y + 0.5, H + 0.6))
        for k in range(6): box('plant_d@120', (x - 2.42, y - 1.2, H + 0.6 + k * 0.25), (x - 2.4, y + 1.2, H + 0.72 + k * 0.25))
    for k in range(4):
        cyl('steel@200', (-6 + k * 4, 58, H + 2.6), (-6 + k * 4, 58, H + 3.0), 1.3, 14)
        cyl('black@200', (-6 + k * 4, 58, H + 3.0), (-6 + k * 4, 58, H + 3.02), 1.1, 14)
    for (x, y) in ((-52, 44), (-18, 46), (18, 46), (52, 44), (0, 60), (-40, 24), (40, 24)):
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
    with upto(1):                                                # (the anchors' wordmarks on their side walls, on a charcoal board: 2026-12-10, agent "brand")
        box('panel_k', (BX1 + 0.01, 34.4, 4.6), (BX1 + 0.26, 45.6, 7.6), bottom=True); brand_face('brand', BX1 + 0.26, 40.0, 4.7, 2.8, 'E', MB.WORD['fernley_rook'], 0.006)
        box('panel_k', (BX0 - 0.26, 34.4, 4.6), (BX0 - 0.01, 45.6, 7.6), bottom=True); brand_face('brand', BX0 - 0.26, 40.0, 4.7, 2.8, 'W', MB.WORD['bigbarn'], 0.006)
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
    for (x0, x1, name, slug) in ((BX0, -CX, 'BIGBARN FOODS', 'bigbarn'), (CX, BX1, 'FERNLEY & ROOK', 'fernley_rook')):
        wall_x(x0, x1, BY0, 'S')
        collide((x0, BY0, 0), (x1, BY0 + 0.4, P))
        with upto(1): fS('panel_k', x0 + 1.0, x1 - 1.0, 5.0, 7.4, BY0 - 0.06)
        with upto(1): brand_face('brand', (x0 + x1) / 2, BY0 - 0.065, 5.1, 2.2, 'S', MB.WORD[slug])      # (its wordmark over its entrance: 2026-12-10, agent "brand")
        # (2026-12-10, agent "mall3": the band of windows was glass over a blank lit quad - grey by day. Behind each pane now
        #  a dark reveal and a lit poster, as a store's window bills.)
        glazing(x0 + 2.0, x1 - 2.0, BY0 - 0.04, 0.7, 3.6, 'S', bays=4, col=False, backed=False)
        fS('panel_k', x0 + 2.0, x1 - 2.0, 0.7, 3.6, BY0 - 0.012)
        if LOD == 0:
            for k in range(4):
                xc = x0 + 2.0 + (x1 - x0 - 4.0) * (k + 0.5) / 4
                picture_face('atlas_lit@150', xc, BY0 - 0.02, 0.9, 1.7, 2.55, 'S', MA.POSTER[((0, 5, 4, 1) if x0 < 0 else (0, 3, 1, 5))[k]], 0.0)
        box('brick@200', (x0 - 0.0, BY0 - 0.2, 0), (x0 + 0.6, BY0, P)); box('brick@200', (x1 - 0.6, BY0 - 0.2, 0), (x1, BY0, P))
    # the shops' windows on the car park, a sign band over the canopy
    for i, (x0, x1) in enumerate(UNITS_S):
        name, pc, sg, slug = NAMES_S[i]
        with upto(1): fS('brick', x0, x1, 0, 0.6, BY0)
        glazing(x0 + 0.3, x1 - 0.3, BY0 + 0.1, 0.6, 3.8, 'S', bays=4)
        box('brick@200', (x0 - 0.3, BY0 - 0.15, 0), (x0 + 0.3, BY0 + 0.2, 4.0)); box('brick@200', (x1 - 0.3, BY0 - 0.15, 0), (x1 + 0.3, BY0 + 0.2, 4.0))
        # (the two signs next to the porch end 3.5 m short of it: the glass box, 6 m proud of the front, stood before their
        #  ends from anywhere on the plaza - and its side wall went through the panel itself)
        pa, pb = x0 + 0.5, x1 - 0.5
        if x1 == -8: pb = -12.0
        if x0 == 8: pa = 12.0
        with upto(1):
            fS('clad', x0, x1, 3.8, P, BY0)
            fS('panel_k', pa, pb, 4.7, 6.3, BY0 - 0.05)
            # (the shop's wordmark, self-lit, on the charcoal band - 2026-12-10, agent "brand"; were letters on a band in its colour)
            brand_face('brand', (pa + pb) / 2, BY0 - 0.055, 4.8, 1.4, 'S', MB.WORD[slug])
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
        # THE NAME STANDS ON THE PORCH'S HEAD (2026-12-10, agent "mall3"). It was on the sign wall 6 m behind the glass
        # box: from the plaza and the car park the box's head bar and roof edge lay across the letters. A dark fascia on
        # the box's front edge now, carried by its corner posts, the letters and their two bars on it - nothing stands
        # before it. The wall behind is its plain backdrop.
        box('panel_k', (-9.15, PY0 - 0.2, PH + 0.15), (9.15, PY0 + 0.5, PH + 3.0), bottom=True)
        for sx in (-9, 9): box('frame', (sx - 0.15, PY0 - 0.15, PH + 0.1), (sx + 0.15, PY0 + 0.15, PH + 0.15))
        # (2026-12-10, agent "brand": the centre's LOCKUP - the kestrel and KESTREL COURT, gold, self-lit - 2.7 x 10.8 m on
        #  a charcoal fascia; it was letters of Blender's font between two lit bars)
        brand_face('brand', 0.0, PY0 - 0.205, PH + 0.22, 2.7, 'S', MB.WORD['kestrel_court'])
    text('sign_w@150', 'ENTRANCE', 0.42, (0, PY0 - 0.27, 3.16), 'S', 0.02)

    # the doors stand open: two glass leaves slid aside
    for sx in (-1, 1): quad2('glass@120', (sx * 1.6, PY0 + 0.12, FL), (sx * 3.0, PY0 + 0.12, FL), (sx * 3.0, PY0 + 0.12, 2.9), (sx * 1.6, PY0 + 0.12, 2.9))
    collide((-9, BY0 - 0.1, 9.6), (9, BY0 + 0.3, P))             # (the wall over the hall's mouth)
    rec(SH, BX0, BY0, BX1, BY1, H); rec(SH, -9, PY0, 9, BY0, PH)
    light_out(0, PY0 - 2.5, 3.2)


# ------------------------------------------------------------------ inside (2026-12-10, agent mall2: a designed galleria and atrium, real shops)
# The public space, the shops, the anchors, the food court and the cafe are made by tools/mall/mall_inside.py and
# mall_shops.py, read here into this script's namespace (they use its writers, levels and sets).
for _f in ('mall_inside.py', 'mall_shops.py', 'mall_roads.py'):
    _p = os.path.join(os.path.dirname(os.path.abspath(__file__)), _f)
    exec(compile(open(_p, encoding='utf-8').read(), _p, 'exec'))


# ------------------------------------------------------------------ build all levels
def build():
    car_park(); park_walks(); plaza(); pylon(67.5, -73.0); roads_outside(); outside()
    if LOD == 0: inside()


# (the roads' own pass first: it asks for the ground's heights it stands on - mall_roads.py - and what it made without them is thrown away)
roads_read()
LOD = 0
roads_outside()
heights_read()
for _l in (G, COL, L, LIN, SH, PAD, TXT, BAYS, NAV, NOG, DEPOT_MARKS, PAINT): _l.clear()
for LOD in (0, 1, 2):
    RNG.seed(5)
    build()
if _WANT: raise SystemExit('mall_roads.py: %d heights were not asked in the first pass' % len(_WANT))
LOD = 0


def gp(p): return (p[0], p[2], -p[1])                   # the script's frame -> the game's (since 2026-12-11 unturned: the front looks SOUTH)
def gn(n): return (n[0], n[2], -n[1])


import sys as _sys
_sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'mesh'))
from mesh_parts import MeshParts      # (a model over 40 MB of text is written in parts: tools/mesh/mesh_parts.py)


def write_mesh(name, pred):
    tris = 0
    with MeshParts(os.path.join(OUT, name)) as f:
        for g in sorted(G):
            if not pred(g): continue
            v = G[g]
            f.group(g, len(v) // 3); tris += len(v) // 3
            for p, n, uv in v:
                a, b = gp(p), gn(n)
                f.write('%.4f %.4f %.4f %.3f %.3f %.3f %.5g %.5g\n' % (a[0], a[1], a[2], b[0], b[1], b[2], uv[0], uv[1]))
    return tris


def count(pre): return sum(len(v) for g, v in G.items() if g.startswith(pre)) // 3, sum(1 for g in G if g.startswith(pre))


# THE DRESSING'S SETS BY REGION (2026-12-10, agent mall2): the script writes a set a shop (`iS0` .. `iN3`), the atrium
# (`ia`), the galleria (`ic`) ...; here they are joined into six regions - the shops south and north of the galleria, the
# galleria with the atrium, the supermarket, the department store, the food court. Every set's material is a mesh part
# and an instance of the ray-tracing structure: 390 parts a set a shop took the world past the structure's room for
# mesh parts near the centre (rt.cpp "mesh parts N of M taken") and the frame's ray passes went from 1 to 12 ms.
def _region(s):
    return 'iS' if s.startswith('iS') else 'iN' if s.startswith('iN') else 'ic' if s in ('ia', 'ic') else s
_joined = {}
for _g, _v in G.items():
    if _g.startswith('i'):
        _st, _rest = _g.split('.', 1)
        _joined.setdefault(_region(_st) + '.' + _rest, []).extend(_v)
    else:
        _joined[_g] = _v
G.clear(); G.update(_joined)
write_mesh('mall.mesh', lambda g: g.startswith(('s.', 'p.', 'l1.')))
write_mesh('mall_in.mesh', lambda g: g.split('.')[0].startswith('i'))      # (the dressing's sets: i<zone> - a shop, the galleria, the atrium ...)
write_mesh('mall_far.mesh', lambda g: g.startswith('l2.'))
with open(os.path.join(OUT, 'mall.col'), 'w') as f:
    f.write('# Kestrel Court (tools/mall/make_mall.py): the plot in the game\'s frame from its origin (x east, y up, z south) -\n')
    f.write('# colliders, lamps, roofs, pads, planting, bays (x y z yaw toward: 0 the far rows, 1 the row by the doors)\n')
    f.write('building %.3f %.3f %.3f %.3f\n' % (BX0, -BY1, BX1, -BY0))
    f.write('gate %.3f %.3f %.3f\n' % (GATE_X, TOP, PY))
    f.write('gate %.3f %.3f %.3f\n' % (-PX, TOP, -GATE_E_Y))
    for lo, hi in COL: f.write('box %.3f %.3f %.3f %.3f %.3f %.3f\n' % (lo[0], lo[2], -hi[1], hi[0], hi[2], -lo[1]))
    for p in L: f.write('light %.3f %.3f %.3f\n' % gp(p))
    for p in LIN:
        s = '' if p[4] is None else ' spot %.4f %.4f %.4f %g %g' % (gn(p[4][:3]) + tuple(p[4][3:]))
        f.write('lightin %.3f %.3f %.3f %.2f%s\n' % (gp(p) + (p[3], s)))
    for (x0, y0, x1, y1, top) in SH: f.write('shelter %.3f %.3f %.3f %.3f %.3f 1.5\n' % (x0, -y1, x1, -y0, top))       # (1.5 m of paving round a roof kept clear of snow)
    for (x0, y0, x1, y1, h) in PAD: f.write('pad %.3f %.3f %.3f %.3f %.3f %.3f\n' % (x0, -y1, x1, -y0, h, h))
    for (t,) in TXT: f.write(t + '\n')
    for (x, y, nose, toward) in BAYS: f.write('bay %.3f %.3f %.3f %.4f %.2f\n' % (x, TOP, -y, gyaw(0, nose), toward))
    f.write('nograss %.3f %.3f %.3f %.3f\n' % (-PX - 0.4, -PY - 0.4, PX + 0.4, PY + 0.4))       # (no grass through the paving)
    for (x0, y0, x1, y1) in NOG: f.write('nograss %.3f %.3f %.3f %.3f\n' % (x0, -y1, x1, -y0))       # (... nor through a pavement out in the land: mall_roads.py)
# THE DEPOT'S ARM OF THE CROSSROADS (2026-12-11, agent "mall4"): its marks go in the depot's own sidecar, in its frame -
# any `mark` line there is replaced (tools/works/make_depot.py keeps them when it writes the file again).
_dc = os.path.join(ROOT, 'assets', 'places', 'works_depot', 'depot.col')
if DEPOT_MARKS and os.path.exists(_dc):
    _keep = [l for l in open(_dc, encoding='utf-8').read().splitlines() if not l.startswith('mark ') and not l.startswith('# the crossroads')]
    with open(_dc, 'w', newline='\n') as f:
        for l in _keep: f.write(l + '\n')
        f.write("# the crossroads with the shopping centre's road on the south highway: the marks of the depot's arm (tools/mall/mall_roads.py)\n")
        for l in DEPOT_MARKS: f.write(l + '\n')
# THE MARKINGS (place.pkg `paint mall.paint`): the plot's and the roads', in the plot's frame as the marks above
paint_write(os.path.join(OUT, 'mall.paint'), 5211,
            "Kestrel Court's markings, in the place's frame (as mall.col): the car park's bays, blue bays, arrows, zebras, the\n"
            "hatched walkway and dock; the zebras, stop lines and arrows of its two roads, the crossroads and the bus stop.\n"
            'Written by tools/mall/make_mall.py (mall_roads.py) - do not edit.')
with open(os.path.join(OUT, 'mall.shelf'), 'w') as f:
    f.write('# Kestrel Court (tools/mall/make_mall.py): its shelves for the goods (vk_engine/places/shop_goods.cpp) - game space from the plot\'s origin:\n')
    f.write('# shelf <kind> <front edge a xyz> <front edge b xyz> <facing x z> <depth> <clear height>\n')
    for t in SHELF: f.write(t + '\n')
with open(os.path.join(OUT, 'mall.nav'), 'w') as f:
    f.write('# Kestrel Court: where shoppers sit, stand and walk - game space (x east, y up, z south), from the plot\'s origin\n')
    for (t,) in NAV: f.write(t + '\n')

for pre, what in (('s.', 'shell'), ('p.', 'car park furniture'), ('i', 'dressing'), ('l1.', 'mid model'), ('l2.', 'far model')):
    t, n = count(pre)
    print('MALL %s: %d triangles in %d groups' % (what, t, n))
for z in sorted(set(g.split('.')[0] for g in G if g.startswith('i'))):
    t, n = count(z + '.')
    print('MALL   %s: %d triangles in %d groups' % (z, t, n))
print('MALL %d shelves for the goods' % len(SHELF))
print('MALL %d colliders, %d lamps, %d lamps inside, %d roofs, %d bays, %d garden lines' % (len(COL), len(L), len(LIN), len(SH), len(BAYS), len(TXT)))
