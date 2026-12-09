# Shoreside's beach (2026-12-06): run in Blender -
#   blender -b --python tools/beach/make_beach.py
# Writes assets/places/beach/beach.mesh (the stairway down the bluff, boardwalks, the beach bar on its deck,
# sunbeds and parasols, the lifeguard's tower, cabins, showers, the volleyball court, the pier, boats,
# rocks, dunes and all the small things), beach.col (colliders, the walks' and decks' footprints, lamps, the bar's roof, plants),
# beach.nav (where its people walk, sit and stand: src/npc) and beach.blend.
#
# Blender space: X east (toward the sea), Y north, Z up. Origin: the foot of the stairway at the top
# of the sand - home (2018, 23.0, 2667), engine/beach.h kOrigin, `place beach` of assets/world/home.places.
# THE GROUND is the game's (a `ground slope` there): 1 in 20 down to the east from the origin; the
# bluff behind (x < 0) as PROFILE below - heights the game printed along the stairway's line
# (VIBE_DUMP_MAP=...,1966,2659,2022,2675,1). If the place or its slope is moved, print them again.
# Game coordinates: x = X, y = Z, z = -Y (as every model here).
import bpy, math, os, random, sys
from mathutils import Vector, Matrix

_here = os.path.dirname(os.path.abspath(__file__))
exec(open(os.path.join(_here, 'beach_lib.py')).read())
exec(open(os.path.join(_here, 'bar_roof.py')).read())                                   # (the bar's thatched roof: bar_roof(), write_bar_roof())
exec(open(os.path.join(os.path.dirname(_here), 'signs', 'sign_lib.py')).read())      # (text(): lettering as geometry)
OUT = os.path.join(os.path.dirname(os.path.dirname(_here)), 'assets', 'places', 'beach')
os.makedirs(OUT, exist_ok=True)
R = random.Random(20261206)

SLOPE = 11.6 / 232.0             # (1 in 20 since 2026-12-07: engine/beach.h kSlopeLowX; 1 in 14.83 before)
SEA = 19.9 - 23.0                 # the sea's level from the origin
WATER_X = -SEA / SLOPE            # where it meets the sand: 62 m out
# the bluff along the stairway: (x from the origin, height from the origin)
PROFILE = [(-52.0 + 2.3333 * i, h - 23.0) for i, h in enumerate(
    (48.5, 48.5, 48.5, 48.3, 47.8, 46.9, 45.7, 44.3, 42.7, 40.9, 39.0, 37.3, 35.6, 34.2, 33.2, 31.9, 30.8, 29.9, 28.5, 26.5, 24.7, 23.5, 23.0))]


SHORE_X, SHORE_K = 2088.0 - 2018.0, 0.04       # THE SHOREFACE (engine/beach.h shore_ground): the bed bends down from here


def ground(x):
    if x >= 0.0: return -min(x, 232.0) * SLOPE - (SHORE_K * (x - SHORE_X) ** 2 if x > SHORE_X else 0.0)
    if x <= PROFILE[0][0]: return PROFILE[0][1]
    for (x0, h0), (x1, h1) in zip(PROFILE[:-1], PROFILE[1:]):
        if x <= x1: return h0 + (h1 - h0) * (x - x0) / (x1 - x0)
    return 0.0


WOOD, OAK, DARK = 'wood_w', 'wood_o', 'wood_d'


def lay(g, tris, O, U, V, lift=0.0):
    """Flat lettering (sign_lib) onto a board: O its origin, U / V its axes, lifted off it."""
    O, U, V = Vector(O), Vector(U), Vector(V)
    n = U.cross(V).normalized()
    for t in tris:
        tri(g, *[O + U * p[0] + V * p[1] + n * lift for p in t])


exec(open(os.path.join(_here, 'dressing.py')).read())       # (2026-12-07: the lanterns, the neon, the info board, more dressing, the dunes)


# ------------------------------------------------------------------------------------------------ stairway
def stairway():
    """Timber stairs down the bluff, on the ground's own line, from the quarter's edge to the sand; a
    plank path from the car park to its head."""
    Wd, TREAD = 1.7, 0.30
    x0 = -46.2
    with zone('stair'):
        # the path on the bench: planks across, two bearers under them
        xa = -66.5
        # (2026-12-07: the path stands on short posts, its boards 26 cm over the bench - laid 9.5 cm over it, the first
        #  metres from the car park were under the ground as drawn: its relief and the paving's feather; at the stair
        #  head it comes down to the treads' 9.5 cm; a step at the car park's end)
        lift = lambda x: 0.095 + 0.17 * min(1.0, max(0.0, (x0 - 0.3 - x) / 4.0))
        top = lambda x: ground(x) + lift(x)
        n = int(round((x0 - xa) / 0.145))
        for i in range(n):
            x = xa + 0.145 * i
            w = 0.128 + R.uniform(-0.004, 0.004)
            cbox(WOOD, (x, -Wd / 2 + R.uniform(-0.012, 0.012), top(x) - 0.04), (x + w, Wd / 2 + R.uniform(-0.012, 0.012), top(x)), 0.006)
        xs_ = [xa + 0.1 + 2.0 * k for k in range(int((x0 - xa) / 2.0) + 1)] + [x0 - 0.1]
        for s in (-0.6, 0.6):
            for a, b in zip(xs_[:-1], xs_[1:]): beam(DARK, (a, s, top(a) - 0.1), (b, s, top(b) - 0.1), 0.1, 0.12, 0.006)
            for a in xs_: cbox(DARK, (a - 0.05, s - 0.05, ground(a) - 0.5), (a + 0.05, s + 0.05, top(a) - 0.16), 0.008, along=(0, 0, 1))
        cbox(WOOD, (xa - 0.34, -Wd / 2, top(xa) - 0.2), (xa - 0.02, Wd / 2, top(xa) - 0.135), 0.008, along=(0, 1, 0))       # the step up from the car park
        box(DARK, (xa - 0.05, -Wd / 2 + 0.05, ground(xa) - 0.3), (xa - 0.02, Wd / 2 - 0.05, top(xa) - 0.04))
        BOX((xa - 0.34, -Wd / 2, ground(xa) - 0.3), (xa, Wd / 2, top(xa) - 0.135))
        for k in range(4):
            a, b = xa + (x0 - xa) * k / 4, xa + (x0 - xa) * (k + 1) / 4
            BOX((a, -Wd / 2, ground(b) - 0.3), (b, Wd / 2, min(top(a), top(b))))
        DECK(xa, -Wd / 2, 0.0, Wd / 2)                         # (the path and the stairs down to the sand: no grass through them)
        # the treads: each as low as the ground lets it, never more than 19 cm under the last
        tops, x, top = [], x0, ground(x0) + 0.095
        while x < -0.2:
            top = min(top, max(ground(x + TREAD) + 0.20, top - 0.19))
            tops.append((x, top)); x += TREAD
        for k, (x, top) in enumerate(tops):
            cbox(WOOD, (x - 0.02, -Wd / 2 + 0.06, top - 0.045), (x + TREAD - 0.012, Wd / 2 - 0.06, top), 0.008, along=(0, 1, 0))
            box(DARK, (x + TREAD - 0.04, -Wd / 2 + 0.08, top - 0.2), (x + TREAD - 0.012, Wd / 2 - 0.08, top - 0.045))       # (a riser board: nothing to see through)
            BOX((x, -Wd / 2, top - 0.6), (x + TREAD, Wd / 2, top))
        # strings, posts and rails each side: a post every 7 treads, set in the ground
        for s in (-1.0, 1.0):
            y = s * (Wd / 2 - 0.03)
            last = None
            for k in range(0, len(tops), 7):
                x, top = tops[k]
                kk = min(k + 7, len(tops) - 1)
                xn, topn = tops[kk]
                beam(DARK, (x, y, top - 0.16), (xn, y, topn - 0.16), 0.06, 0.24)
                cbox(DARK, (x - 0.05, y - 0.05, ground(x) - 0.7), (x + 0.05, y + 0.05, top + 1.02), 0.01, along=(0, 0, 1))
                cbox(WOOD, (x - 0.065, y - 0.065, top + 1.02), (x + 0.065, y + 0.065, top + 1.05), 0.006)
                if last:
                    beam(WOOD, (last[0], y, last[1] + 0.95), (x, y, top + 0.95), 0.085, 0.045)
                    beam(WOOD, (last[0], y, last[1] + 0.52), (x, y, top + 0.52), 0.035, 0.07)
                last = (x, top)
            x, top = tops[-1]
            x += TREAD
            cbox(DARK, (x - 0.05, y - 0.05, -0.8), (x + 0.05, y + 0.05, top + 1.02), 0.01, along=(0, 0, 1))
            beam(WOOD, (last[0], y, last[1] + 0.95), (x, y, top + 0.95), 0.085, 0.045)
            beam(WOOD, (last[0], y, last[1] + 0.52), (x, y, top + 0.52), 0.035, 0.07)
        # three lamps down it: a post with a small hooded lantern
        for k in (4, len(tops) // 2, len(tops) - 12):
            x, top = tops[k]
            lamp_post(x + 0.1, Wd / 2 + 0.22, ground(x) - 0.5, top + 2.5)
        # the nav: the car park's edge, the head, the flights, the foot
        NODE('town', (-65.5, 0.0, PROFILE[0][1] + 0.265))
        NODE('head', (x0, 0.0, PROFILE[0][1] + 0.1), 'town')
        NODE('pk', (-66.2, -10.6, PROFILE[0][1] + 0.1), 'town')      # (the car park's side: the guests' cars - src/npc)
        prev = 'head'
        for j, k in enumerate(range(18, len(tops) - 6, 18)):
            prev_n = NODE('st%d' % j, (tops[k][0] + 0.15, 0.0, tops[k][1]), prev); prev = prev_n
        NODE('foot', (1.2, 0.0, ground(1.2) + 0.08), prev)
    return tops


def lamp_post(x, y, z0, z1, zone_lamp=True):
    cbox(DARK, (x - 0.045, y - 0.045, z0), (x + 0.045, y + 0.045, z1), 0.008, along=(0, 0, 1))
    box('steel_d', (x - 0.1, y - 0.1, z1), (x + 0.1, y + 0.1, z1 + 0.02))
    lathe('lantern', (x, y, z1 - 0.2), [(0.03, 0.0), (0.06, 0.03), (0.06, 0.15), (0.03, 0.18)], 8)
    lathe('steel_d', (x, y, z1 - 0.21), [(0.065, 0.19), (0.11, 0.2), (0.02, 0.26)], 8)
    LIGHT((x, y, z1 - 0.12))


# ------------------------------------------------------------------------------------------------ boardwalk
def planks(x0, y0, x1, y1, zf, across_x=True, pitch=0.145, g=WOOD, thick=0.04):
    """A walk of planks laid ACROSS its run: across_x - the planks lie along Y, the walk runs along X."""
    DECK(x0, y0, x1, y1)
    if across_x:
        n = int(round((x1 - x0) / pitch))
        for i in range(n):
            x = x0 + pitch * i; w = pitch - 0.016 + R.uniform(-0.004, 0.004)
            z = zf(x + pitch / 2, 0.5 * (y0 + y1))
            cbox(g, (x, y0 + R.uniform(-0.012, 0.012), z - thick), (x + w, y1 + R.uniform(-0.012, 0.012), z), 0.006)
    else:
        n = int(round((y1 - y0) / pitch))
        for i in range(n):
            y = y0 + pitch * i; w = pitch - 0.016 + R.uniform(-0.004, 0.004)
            z = zf(0.5 * (x0 + x1), y + pitch / 2)
            cbox(g, (x0 + R.uniform(-0.012, 0.012), y, z - thick), (x1 + R.uniform(-0.012, 0.012), y + w, z), 0.006)


def boardwalk():
    with zone('walk'):
        zf = lambda x, y: ground(x) + 0.10
        planks(0.0, -0.9, 22.0, 0.9, zf)                      # from the stairs' foot toward the sea
        for s in (-0.6, 0.6): beam(DARK, (0.0, s, ground(0.0) + 0.02), (22.0, s, ground(22.0) + 0.02), 0.07, 0.09)
        for k in range(11):
            x = 2.0 * k
            BOX((x, -0.9, ground(x + 2.0) - 0.4), (x + 2.0, 0.9, ground(x + 1.0) + 0.10))
        zy = lambda x, y: ground(12.0) + 0.10
        planks(11.1, -9.3, 12.9, -0.9, zy, across_x=False)    # the branch to the bar's steps
        for s in (11.4, 12.6): box(DARK, (s - 0.035, -9.3, ground(12.0) - 0.05), (s + 0.035, -0.9, ground(12.0) + 0.06))
        BOX((11.1, -9.3, ground(12.0) - 0.4), (12.9, -0.9, ground(12.0) + 0.10))
        NODE('bwj', (12.0, 0.0, ground(12.0) + 0.1), 'foot')
        NODE('bwe', (21.5, 0.0, ground(21.5) + 0.1), 'bwj')
        NODE('dn', (12.0, -8.6, ground(12.0) + 0.1), 'bwj')
        # two benches along it
        for bx in (5.0, 17.0):
            with at(bx, 1.45, ground(bx) + 0.02, 0.0): bench(SEAT_KIND='bench')
        lamp_post(8.6, 1.15, ground(8.6) - 0.5, ground(8.6) + 2.7)
        lamp_post(20.5, -1.15, ground(20.5) - 0.5, ground(20.5) + 2.7)


def bench(SEAT_KIND=None, L=1.6):
    """A slatted bench: faces -Y. Origin: the ground under its middle."""
    for s in (-L / 2 + 0.12, L / 2 - 0.12):
        cbox(DARK, (s - 0.03, -0.26, -0.15), (s + 0.03, -0.2, 0.44), 0.006, along=(0, 0, 1)); cbox(DARK, (s - 0.03, 0.18, -0.15), (s + 0.03, 0.24, 0.86), 0.006, along=(0, 0, 1))
        cbox(DARK, (s - 0.03, -0.26, 0.38), (s + 0.03, 0.24, 0.42), 0.006)
    for k in range(5): cbox(WOOD, (-L / 2, -0.27 + 0.1 * k, 0.42), (L / 2, -0.27 + 0.1 * k + 0.085, 0.45), 0.006)
    for k in range(3): cbox(WOOD, (-L / 2, 0.175, 0.54 + 0.11 * k), (L / 2, 0.2, 0.54 + 0.11 * k + 0.09), 0.006)
    BOX((-L / 2, -0.27, 0.0), (L / 2, 0.24, 0.45))
    if SEAT_KIND:
        for s in (-0.4, 0.4): SEAT(SEAT_KIND, (s, -0.05, 0.45), (0, -1))


# ------------------------------------------------------------------------------------------------ small things
# THE BOTTLES' LABELS (2026-12-06; labels.py: 18 invented brands, their prints cells of the goods atlas).
# A label is a few triangles of the ONE material `label` (places/beach.cpp: texture slot kTexGoods, the
# print by its own uv), so every label of the bar is one group = one draw. A brand has its glass, its
# cap and the shapes it is bottled in. RL is the labels' own random stream: the calls on R below are
# kept as they were (their results unused) so that nothing else of the beach moves.
exec(open(os.path.join(_here, 'labels.py')).read())
RL = random.Random(20261207)
SHAPES = ('wine', 'squat', 'tall', 'round')
_brand_bag = {}


def brand_for(shape):
    """The next brand sold in this shape: each in turn, in a shuffled order, so a shelf shows them all."""
    bag = _brand_bag.setdefault(shape, [])
    if not bag:
        bag.extend(i for i, L in enumerate(LABELS) if shape in L[5])
        RL.shuffle(bag)
    return bag.pop()


def label_arc(i, c, r, z0, h, turn=0.0, seg=6):
    """Label i on a round bottle (axis the vertical through c, radius r): its foot at z0, h high, as wide
    as the print's shape makes it, its middle facing +X turned by `turn` radians."""
    c = Vector(c)
    u0, v0, u1, v1 = label_uv(i)
    ang = min(h * LABEL_ASPECT / r, 2.7)
    for k in range(seg):
        a0, a1 = turn + ang * (k / seg - 0.5), turn + ang * ((k + 1) / seg - 0.5)
        d0, d1 = Vector((math.cos(a0), math.sin(a0), 0)), Vector((math.cos(a1), math.sin(a1), 0))
        ua, ub = u0 + (u1 - u0) * k / seg, u0 + (u1 - u0) * (k + 1) / seg
        p00, p01 = c + d0 * r + Vector((0, 0, z0)), c + d1 * r + Vector((0, 0, z0))
        p10, p11 = p00 + Vector((0, 0, h)), p01 + Vector((0, 0, h))
        tri('label', p00, p01, p11, (d0, d1, d1), uv=[(ua, v1), (ub, v1), (ub, v0)])
        tri('label', p00, p11, p10, (d0, d1, d0), uv=[(ua, v1), (ub, v0), (ua, v0)])


def liquid(name, c, prof, fill, seg=8, phase=0.0, inset=0.93):
    """The drink in a bottle or a glass: the turned shape `prof` (the GLASS's own, from the bottom up) drawn
    in by `inset`, filled to the height `fill`, flat on top. Part of the labels' material: its colour is a
    tile of the atlas (labels.py LIQUIDS). 'clear' is its surface and a thin rim under it alone."""
    c = Vector(c)
    uv = liquid_uv(name)
    z_lo = prof[0][1] + 0.004
    pts = []
    for k, (r, z) in enumerate(prof):
        if z >= fill:
            (r0, z0) = prof[k - 1] if k else (r, z)
            t = (fill - z0) / (z - z0) if z > z0 else 0.0
            pts.append(((r0 + (r - r0) * t) * inset, fill))
            break
        pts.append((r * inset, max(z, z_lo)))
    else: pts[-1] = (pts[-1][0], min(pts[-1][1], fill))
    if name == 'clear': pts = [(pts[-1][0], pts[-1][1] - 0.004), pts[-1]]
    for k in range(len(pts) - 1):
        (r0, z0), (r1, z1) = pts[k], pts[k + 1]
        for i in range(seg):
            a0, a1 = phase + TAU * i / seg, phase + TAU * (i + 1) / seg
            d0, d1 = Vector((math.cos(a0), math.sin(a0), 0)), Vector((math.cos(a1), math.sin(a1), 0))
            p00, p01, p10, p11 = c + d0 * r0 + Vector((0, 0, z0)), c + d1 * r0 + Vector((0, 0, z0)), c + d0 * r1 + Vector((0, 0, z1)), c + d1 * r1 + Vector((0, 0, z1))
            tri('label', p00, p01, p11, (d0, d1, d1), uv=[uv, uv, uv]); tri('label', p00, p11, p10, (d0, d1, d0), uv=[uv, uv, uv])
    r, z = pts[-1]
    up = Vector((0, 0, 1))
    for i in range(seg):
        a0, a1 = phase + TAU * i / seg, phase + TAU * (i + 1) / seg
        tri('label', c + Vector((0, 0, z)), c + Vector((math.cos(a0) * r, math.sin(a0) * r, z)), c + Vector((math.cos(a1) * r, math.sin(a1) * r, z)), (up, up, up), uv=[uv, uv, uv])


def fill_level(prof, sealed=False):
    """How full a bottle is: most to the foot of the neck, one in four of the open ones part-used."""
    body = prof[2][1]
    full = body + 0.75 * (prof[-3][1] - body) if len(prof) > 4 else body
    if sealed or RL.random() > 0.27: return full
    return prof[1][1] + (body - prof[1][1]) * RL.uniform(0.25, 0.9)


def bottle(c, kind, g=None, brand=None):
    """A round bottle with its brand's label, glass and cap. `g` is no longer used: the brand says the glass."""
    prof = { 0: [(0.036, 0.0), (0.038, 0.02), (0.038, 0.17), (0.014, 0.24), (0.013, 0.30), (0.016, 0.305), (0.016, 0.32)],          # wine
             1: [(0.045, 0.0), (0.047, 0.015), (0.047, 0.14), (0.03, 0.17), (0.014, 0.2), (0.014, 0.26), (0.017, 0.265), (0.017, 0.28)],  # squat spirit
             2: [(0.03, 0.0), (0.032, 0.02), (0.032, 0.2), (0.012, 0.27), (0.012, 0.33), (0.015, 0.335), (0.015, 0.35)],            # tall liqueur
             3: [(0.05, 0.0), (0.052, 0.02), (0.052, 0.125), (0.04, 0.16), (0.015, 0.19), (0.015, 0.23), (0.018, 0.235), (0.018, 0.25)] }[kind]  # round, short
    if kind in (0, 1, 2):       # (R as before the labels were pictures)
        R.choice(range(8)); R.choice(range(3)); R.choice(range(3))
        v = R.random()
        if v < 0.4: R.choice(range(5))
        elif v < 0.65: R.choice(range(3))
    i = brand_for(SHAPES[kind]) if brand is None else brand
    glass_m, cap = LABELS[i][3], LABELS[i][4]
    lathe(glass_m, c, prof, 12)
    liquid(LABELS[i][6], c, prof, fill_level(prof, kind == 0))
    lathe(cap, c, [(prof[-1][0] + 0.002, prof[-1][1] - 0.012), (prof[-1][0] + 0.002, prof[-1][1] + 0.012)], 8)
    if kind == 0: lathe(cap, c, [(prof[-3][0] + 0.0012, prof[-3][1] - 0.02), (prof[-3][0] + 0.0012, prof[-3][1] + 0.058)], 8, False, False)     # (a wine's capsule)
    z0, h = ((0.045, 0.092), (0.03, 0.095), (0.06, 0.10), (0.03, 0.085))[kind]
    label_arc(i, c, prof[2][0] + 0.0015, z0, h, RL.uniform(-0.3, 0.3))


def square_bottle(c, turn, g=None, brand=None):
    """A square spirit bottle, its label facing +X (turned by `turn` degrees)."""
    R.choice(range(3)); R.choice(range(5))       # (R as before)
    i = brand_for('square') if brand is None else brand
    glass_m, cap = LABELS[i][3], LABELS[i][4]
    u0, v0, u1, v1 = label_uv(i)
    with at(c[0], c[1], c[2], turn):
        cbox(glass_m, (-0.04, -0.04, 0.0), (0.04, 0.04, 0.19), 0.008, along=(0, 0, 1))
        lathe(glass_m, (0, 0, 0), [(0.032, 0.19), (0.014, 0.22), (0.013, 0.265)], 10, False, False)
        sq = 0.04 * math.sqrt(2.0)
        liquid(LABELS[i][6], (0, 0, 0), [(sq, 0.0), (sq, 0.19), (0.014, 0.22)], 0.19 if RL.random() > 0.3 else RL.uniform(0.05, 0.16), 4, TAU / 8, 0.88)
        lathe(cap, (0, 0, 0), [(0.016, 0.26), (0.016, 0.29), (0.0, 0.291)], 8, False, True)
        x, w, z0 = 0.0406, 0.030, 0.05
        z1 = z0 + 2 * w / LABEL_ASPECT
        tri('label', (x, -w, z0), (x, w, z0), (x, w, z1), uv=[(u0, v1), (u1, v1), (u1, v0)])
        tri('label', (x, -w, z0), (x, w, z1), (x, -w, z1), uv=[(u0, v1), (u1, v0), (u0, v0)])


def beer_bottle(c, i):
    """A small beer bottle in the fridge: brand i (labels.py), its label to the door (+X)."""
    lathe(LABELS[i][3], c, [(0.028, 0.0), (0.028, 0.12), (0.011, 0.17), (0.011, 0.2)], 8)
    liquid(LABELS[i][6], c, [(0.028, 0.0), (0.028, 0.12), (0.011, 0.17), (0.011, 0.2)], 0.165, 6, 0.0, 0.88)
    lathe(LABELS[i][4], c, [(0.0125, 0.192), (0.0125, 0.202), (0.0, 0.203)], 6, False, False)
    label_arc(i, c, 0.0292, 0.03, 0.07, 0.0, 4)


def glass(c, kind=0, empty=False):
    """A glass on a table or the counter. A tumbler and a cocktail glass have a drink in them (labels.py LIQUIDS) unless `empty`."""
    if kind == 0:                          # a tumbler
        lathe('glass_c', c, [(0.03, 0.0), (0.036, 0.11), (0.037, 0.115)], 8, True, False)
        if not empty: liquid(RL.choice(('amber', 'amber', 'dark', 'gold')), c, [(0.03, 0.0), (0.036, 0.11)], RL.uniform(0.03, 0.06), 8, 0.0, 0.9)
    elif kind == 1:                                                                                                           # a cocktail glass
        lathe('glass_c', c, [(0.034, 0.0), (0.006, 0.006), (0.004, 0.09), (0.05, 0.15)], 8, True, False)
        if not empty: liquid(RL.choice(('orange', 'red', 'pink', 'lime', 'green')), (c[0], c[1], c[2] + 0.09), [(0.004, 0.0), (0.05, 0.06)], RL.uniform(0.04, 0.052), 8, 0.0, 0.9)
    else:                                                                                                                     # a tall drink: its colour, a straw
        lathe('glass_c', c, [(0.028, 0.0), (0.032, 0.15)], 8, True, False)
        lathe(R.choice(('p_orange', 'p_pink', 'p_yellow', 'p_teal')), c, [(0.025, 0.006), (0.029, 0.12)], 8, True, True)
        tube(R.choice(('p_red', 'p_white', 'p_green')), Vector(c) + Vector((0.01, 0, 0.02)), Vector(c) + Vector((0.03, 0.01, 0.2)), 0.003, 0.003, 5)


def fruit_bowl(c):
    lathe('wood_o', c, [(0.05, 0.0), (0.13, 0.05), (0.15, 0.08)], 12, True, False)
    for (dx, dy, m, r) in ((0.0, 0.0, 'p_orange', 0.04), (0.07, 0.02, 'p_yellow', 0.035), (-0.06, 0.04, 'p_orange', 0.04), (0.02, -0.07, 'p_lime', 0.03), (-0.04, -0.05, 'p_yellow', 0.035), (0.03, 0.06, 'p_red', 0.035)):
        ball(m, Vector(c) + Vector((dx, dy, 0.085 + r * 0.6)), r, 8, 5)


def lantern(c, h=0.22):
    """A storm lantern for a table: a frame, a glass, a flame that is lit at dusk."""
    c = Vector(c)
    lathe('steel_d', c, [(0.06, 0.0), (0.06, 0.02), (0.045, 0.03)], 8)
    lathe('lantern', c, [(0.04, 0.03), (0.05, 0.03 + h * 0.5), (0.035, 0.03 + h)], 8, False, False)
    lathe('steel_d', c, [(0.045, 0.03 + h), (0.055, 0.05 + h), (0.012, 0.09 + h)], 8)


def beach_ball(c, r=0.2):
    c = Vector(c)
    cols = ('p_red', 'p_white', 'p_yellow', 'p_white', 'p_blue', 'p_white')
    seg, rings = 12, 7
    for i in range(seg):
        g = cols[(i // 2) % 6]
        for k in range(rings):
            def P(ii, kk):
                th = math.pi * kk / rings; ph = TAU * ii / seg
                return Vector((math.sin(th) * math.cos(ph), math.sin(th) * math.sin(ph), math.cos(th)))
            q = [P(i, k + 1), P(i + 1, k + 1), P(i + 1, k), P(i, k)]
            tri(g, c + q[0] * r, c + q[1] * r, c + q[2] * r, (q[0], q[1], q[2])); tri(g, c + q[0] * r, c + q[2] * r, c + q[3] * r, (q[0], q[2], q[3]))


def bin_(x, y):
    with at(x, y, ground(x), 0.0):
        for i in range(12):         # a slatted timber bin round a steel liner
            a = TAU * i / 12
            with at(0.27 * math.cos(a), 0.27 * math.sin(a), 0.0, math.degrees(a)): cbox(WOOD, (-0.012, -0.06, 0.03), (0.012, 0.06, 0.82), 0.005, along=(0, 0, 1))
        lathe('steel_d', (0, 0, 0), [(0.25, 0.0), (0.25, 0.8), (0.28, 0.82), (0.28, 0.85), (0.2, 0.85)], 12)
        BOX((-0.28, -0.28, -0.2), (0.28, 0.28, 0.85))


def towel(x, y, turn, col, stripe=None, things=True, seat=False):
    """A towel on the sand, a little rumpled, and what lies on it. seat: a `towel` seat - somebody may lie on
    it (the hips 10 cm head-ward of its middle, the feet toward +X; 2 m of free towel)."""
    with at(x, y, ground(x) + 0.012, turn):
        nx, ny, L, Wt = 9, 5, (2.0 if seat else 1.8), 0.85
        if seat:
            SEAT('towel', (-0.1, 0.0, 0.022), (1, 0))
            with zone('d25_beds'):
                flipflops(0.75, -0.6, 80.0, 'p_coral'); lotion((-0.6, 0.55, 0.0))
        ph = R.uniform(0, 6)
        for stripe_k in range(nx - 1):
            g = stripe if (stripe and stripe_k % 2 == 1) else col
            pts = [[(-L / 2 + L * (stripe_k + i) / (nx - 1), -Wt / 2 + Wt * j / (ny - 1), 0.012 * math.sin(ph + 2.1 * (stripe_k + i)) * math.cos(1.3 * j + ph) + 0.01) for i in range(2)] for j in range(ny)]
            sheet(g, pts, two_sided=False)
        if things:
            k = R.randrange(4)
            if k == 0:      # a bag and a pair of sandals
                cbox(R.choice(('f_navy', 'f_sand', 'f_red')), (0.45, -0.2, 0.01), (0.8, 0.12, 0.3), 0.05)
                for s in (0.0, 0.14): cbox('p_black', (-0.9 - 0.26, 0.5 + s, 0.0), (-0.9, 0.6 + s, 0.02), 0.008)
            elif k == 1:    # a book, a bottle of water, a sun hat
                cbox('p_cream', (0.1, 0.1, 0.012), (0.3, 0.24, 0.04), 0.004); cbox('p_red', (0.095, 0.095, 0.04), (0.305, 0.245, 0.046), 0.003)
                lathe('glass_c', (0.5, -0.2, 0.012), [(0.035, 0.0), (0.035, 0.17), (0.014, 0.21), (0.014, 0.24)], 8)
                lathe('f_sand', (-0.4, 0.15, 0.012), [(0.2, 0.0), (0.09, 0.015), (0.085, 0.08), (0.0, 0.1)], 12)
            elif k == 2: beach_ball((0.3, 0.9, 0.2), 0.2)
            else: cbox('f_teal', (0.4, -0.25, 0.01), (0.75, 0.2, 0.22), 0.06)


def sandcastle(x, y):
    with at(x, y, ground(x), R.uniform(0, 90)):
        blob('sand_w', (0, 0, 0.0), 0.8, 0.8, 0.22, R.randrange(999), 10, 5, 0.1, bottom=-0.2)
        for (tx, ty, r, h) in ((0.3, 0.3, 0.12, 0.38), (-0.3, 0.3, 0.12, 0.38), (0.3, -0.3, 0.12, 0.38), (-0.3, -0.3, 0.12, 0.38), (0.0, 0.0, 0.17, 0.55)):
            lathe('sand_w', (tx, ty, 0.12), [(r * 1.15, 0.0), (r, h * 0.8), (r * 1.1, h * 0.82), (r * 1.1, h * 0.9), (0.0, h * 1.25)], 8)
        for (a, b) in (((0.3, 0.3), (-0.3, 0.3)), ((0.3, -0.3), (-0.3, -0.3)), ((0.3, 0.3), (0.3, -0.3)), ((-0.3, 0.3), (-0.3, -0.3))):
            box('sand_w', (min(a[0], b[0]) - 0.04, min(a[1], b[1]) - 0.04, 0.1), (max(a[0], b[0]) + 0.04, max(a[1], b[1]) + 0.04, 0.32))
        # a bucket and a spade beside it
        lathe('p_red', (0.75, -0.5, 0.0), [(0.07, 0.0), (0.1, 0.17)], 8, True, False)
        beam('p_yellow', (-0.7, -0.6, 0.02), (-0.4, -0.75, 0.02), 0.025, 0.02); cbox('p_yellow', (-0.86, -0.6, 0.0), (-0.7, -0.5, 0.02), 0.005)


def windbreak(x, y, turn, cols):
    """A striped canvas windbreak on four poles."""
    with at(x, y, ground(x), turn):
        n = 4
        for i in range(n):
            px = -2.1 + 1.4 * i
            tube(WOOD, (px, 0, -0.35), (px, 0, 1.22), 0.02, 0.016, 7)
        for i in range(n - 1):
            x0, x1 = -2.1 + 1.4 * i, -2.1 + 1.4 * (i + 1)
            for b in range(5):
                z0, z1 = 0.06 + 0.22 * b, 0.06 + 0.22 * (b + 1)
                pts = [[(x0 + (x1 - x0) * k / 6, 0.07 * math.sin(math.pi * k / 6), z) for k in range(7)] for z in (z0, z1)]
                sheet(cols[b % len(cols)], pts)
        BOX((-2.1, -0.05, 0.0), (2.1, 0.08, 1.2))


def sunbed(g_frame=WOOD, cushion='f_white', seat=None, back=32.0):
    """A slatted timber sunbed: head at -X, feet at +X (toward the sea). Origin: the sand under its middle.
    seat: +1 / -1 - somebody may sit on its side edge, looking that way along Y."""
    L, Wb, H = 1.95, 0.66, 0.36
    for s in (-Wb / 2 + 0.03, Wb / 2 - 0.03):
        cbox(g_frame, (-L / 2, s - 0.025, H - 0.07), (L / 2, s + 0.025, H), 0.006)
        for lx in (-L / 2 + 0.15, 0.25, L / 2 - 0.12):
            cbox(g_frame, (lx - 0.03, s - 0.025, -0.1), (lx + 0.03, s + 0.025, H - 0.07), 0.006, along=(0, 0, 1))
    hinge = -0.28
    n = 14
    for k in range(n):          # the flat part's slats
        xk = hinge + 0.02 + (L / 2 - hinge - 0.04) * k / n
        cbox(g_frame, (xk, -Wb / 2 + 0.06, H), (xk + 0.07, Wb / 2 - 0.06, H + 0.018), 0.004, along=(0, 1, 0))
    # the back rest, raised
    with at(hinge, 0.0, H, 0.0):
        XF.append(XF[-1] @ Matrix.Rotation(math.radians(back), 4, 'Y'))
        for s in (-Wb / 2 + 0.07, Wb / 2 - 0.07): cbox(g_frame, (-0.68, s - 0.02, 0.0), (0.0, s + 0.02, 0.035), 0.005)
        for k in range(8): cbox(g_frame, (-0.68 + 0.085 * k, -Wb / 2 + 0.06, 0.035), (-0.68 + 0.085 * k + 0.07, Wb / 2 - 0.06, 0.05), 0.004, along=(0, 1, 0))
        if cushion: cbox(cushion, (-0.66, -Wb / 2 + 0.07, 0.05), (-0.01, Wb / 2 - 0.07, 0.105), 0.022)
        XF.pop()
    bx = hinge - 0.68 * math.cos(math.radians(back)) * 0.75
    cbox(g_frame, (bx - 0.015, -Wb / 2 + 0.09, 0.05), (bx + 0.015, Wb / 2 - 0.09, H + 0.68 * math.sin(math.radians(back)) * 0.72), 0.004, along=(0, 0, 1))     # the prop
    if cushion:
        cbox(cushion, (hinge + 0.01, -Wb / 2 + 0.07, H + 0.018), (L / 2 - 0.02, Wb / 2 - 0.07, H + 0.075), 0.022)
        for q in (0.3, 0.85):       # (the mattress's seams)
            box('f_seam', (hinge + q, -Wb / 2 + 0.072, H + 0.074), (hinge + q + 0.012, Wb / 2 - 0.072, H + 0.077))
    BOX((-L / 2, -Wb / 2, 0.0), (L / 2, Wb / 2, H + 0.06))
    # A LOUNGER (2026-12-06, pass 2): who uses it lies on it - the hips on the mattress 22 cm foot-ward of the
    # backrest's hinge, facing the foot end; npc_world.cpp poses the body against the backrest (`back` degrees
    # from level: 32 everywhere, the pose is made for it) with the legs along the mattress.
    if seat: SEAT('sunbed', (hinge + 0.22, 0.0, H + 0.075), (1, 0))


def book(c, turn=0.0):
    with at(c[0], c[1], c[2], turn):
        col = R.choice(('p_red', 'p_teal', 'p_navy', 'p_yellow', 'p_green'))
        box('p_cream', (-0.07, -0.1, 0.002), (0.066, 0.1, 0.026)); cbox(col, (-0.074, -0.104, 0.0), (0.07, 0.104, 0.003), 0.001)
        cbox(col, (-0.074, -0.104, 0.026), (0.07, 0.104, 0.029), 0.001); box(col, (-0.076, -0.104, 0.0), (-0.07, 0.104, 0.029))
        box('p_white', (-0.04, 0.02, 0.029), (0.04, 0.07, 0.0296))          # (a title's block)


def lotion(c):
    lathe(R.choice(('p_orange', 'p_white', 'p_yellow')), c, [(0.022, 0.0), (0.024, 0.01), (0.024, 0.1), (0.012, 0.115)], 7)
    lathe(R.choice(('p_blue', 'p_navy', 'p_white')), Vector(c) + Vector((0, 0, 0.115)), [(0.012, 0.0), (0.012, 0.025)], 6)


def sunglasses(c, turn=0.0):
    with at(c[0], c[1], c[2], turn):
        for s in (-0.033, 0.033):
            box('p_black', (s - 0.026, -0.004, 0.0), (s + 0.026, 0.0, 0.036)); box('p_black', (s * 2.0 - 0.002, 0.0, 0.026), (s * 2.0 + 0.002, 0.12, 0.031))
        box('p_black', (-0.01, -0.004, 0.024), (0.01, -0.001, 0.03))


def flipflops(x, y, turn, col):
    """A pair left on the sand."""
    with at(x, y, 0.004, turn):
        for s, a in ((-0.06, -6.0), (0.07, 9.0)):
            with at(0.03 * s, s, 0.0, a):
                cbox(col, (-0.125, -0.045, 0.0), (0.125, 0.045, 0.016), 0.006)
                for q in (-1, 1): beam('p_white', (0.075, 0.0, 0.016), (-0.01, q * 0.04, 0.03), 0.01, 0.004, 0.001)


def beach_bag(x, y, turn, col):
    with at(x, y, 0.0, turn):
        cbox(col, (-0.2, -0.09, 0.0), (0.2, 0.09, 0.27), 0.04)
        box('f_white', (-0.2, -0.092, 0.17), (0.2, 0.092, 0.2))
        for s in (-0.09, 0.09): rope('rope', [(-0.1, s, 0.27), (-0.07, s, 0.4), (0.07, s, 0.4), (0.1, s, 0.27)], 0.007, 4)
        sheet(R.choice(('f_yellow', 'f_pink', 'f_white')), [[(-0.12, -0.06, 0.27), (0.1, -0.05, 0.3)], [(-0.1, 0.06, 0.28), (0.12, 0.07, 0.27)]], two_sided=False)      # (a towel pushed in on top)


def bed_things(side):
    """What lies about a sunbed (its local frame; `side` +1 / -1: its outer side): a towel hung over the
    backrest's top, flip-flops and a bag on the sand - never on the mattress, somebody lies there."""
    with zone('d25_beds'):
        if R.random() < 0.55:       # a towel over the head end of the backrest, hanging down behind
            c = R.choice(('f_yellow', 'f_teal', 'f_pink', 'f_orange', 'f_white', 'f_green'))
            hinge, back, H = -0.28, math.radians(32.0), 0.36
            ux, uz, nx_, nz_ = -math.cos(back), math.sin(back), math.sin(back), math.cos(back)      # up the backrest; out of its face
            w0 = R.uniform(-0.24, -0.1)
            prof = [(hinge + ux * 0.61 + nx_ * 0.112, H + uz * 0.61 + nz_ * 0.112), (hinge + ux * 0.695 + nx_ * 0.114, H + uz * 0.695 + nz_ * 0.114),
                    (hinge + ux * 0.71 + nx_ * 0.05, H + uz * 0.71 + nz_ * 0.05)]
            prof += [(prof[2][0] - 0.012, prof[2][1] - 0.16), (prof[2][0] - 0.018, prof[2][1] - 0.44)]
            rows = [[(px + 0.004 * math.sin(3.0 * k + j), w0 + 0.4 * k / 3, pz + 0.005 * math.cos(2.0 * k)) for k in range(4)] for j, (px, pz) in enumerate(prof)]
            sheet(c, rows)
        if R.random() < 0.6: flipflops(R.uniform(-0.3, 0.5), side * R.uniform(0.5, 0.62), 90.0 + R.uniform(-25, 25), R.choice(('p_blue', 'p_coral', 'p_black', 'p_lime', 'p_pink')))
        if R.random() < 0.4: beach_bag(-1.25 + R.uniform(-0.1, 0.1), side * R.uniform(-0.1, 0.3), R.uniform(0, 180), R.choice(('f_navy', 'f_sand', 'f_red', 'f_teal')))


def parasol(cols, r=1.55, h=2.25, tilt=0.0, valance=True):
    """A beach parasol: eight gores in two colours, ribs, a timber pole. Origin: the sand at its pole."""
    tube(WOOD, (0, 0, -0.5), (0, 0, h + 0.12), 0.024, 0.02, 8)
    lathe('chrome', (0, 0, h + 0.12), [(0.022, 0.0), (0.03, 0.02), (0.0, 0.07)], 8)
    XF.append(XF[-1] @ Matrix.Translation((0, 0, h)) @ Matrix.Rotation(math.radians(tilt), 4, 'Y'))
    n = 8
    rim = [Vector((r * math.cos(TAU * i / n), r * math.sin(TAU * i / n), -0.42)) for i in range(n + 1)]
    top = Vector((0, 0, 0.1))
    for i in range(n):
        g = cols[i % len(cols)]
        a, b = rim[i], rim[i + 1]
        m = (a + b) * 0.5 * 0.985; m.z -= 0.035            # (the cloth sags a little between two ribs)
        steps = 4
        def P(t, s):           # t: 0 at the top .. 1 at the rim; s: 0 at rib a .. 1 at rib b
            e = a.lerp(b, s); e = e + (m - (a + b) * 0.5) * (4.0 * s * (1.0 - s))
            p = top.lerp(e, t); p.z += 0.10 * math.sin(math.pi * t) * 0.6
            return p
        pts = [[P(t / steps, s / 2.0) for s in range(3)] for t in range(steps + 1)]
        sheet(g, pts)
        if valance:           # (the hanging edge: it moves in the wind)
            vp = [[P(1.0, s / 2.0) for s in range(3)], [P(1.0, s / 2.0) + Vector((0, 0, -0.13)) for s in range(3)]]
            sheet('sway_' + g, vp, sway=lambda j, i: (0.42 * j, 1.7 * i))
        tube('steel_d', top + Vector((0, 0, -0.02)), a + Vector((0, 0, -0.012)), 0.006, 0.005, 4, caps=False)
        tube('steel_d', a * 0.5 + Vector((0, 0, -0.2 - 0.02)), Vector((0, 0, -0.62)), 0.005, 0.005, 4, caps=False)
    lathe('steel_d', (0, 0, -0.66), [(0.03, 0.0), (0.03, 0.07)], 8)
    XF.pop()
    BOX((-0.04, -0.04, 0.0), (0.04, 0.04, h))


def palapa(r=1.9, h=2.5):
    """A thatched parasol: a stout pole, a cone of straw in three courses."""
    tube(DARK, (0, 0, -0.6), (0, 0, h + 0.75), 0.07, 0.055, 10)
    for k in range(8):
        a = TAU * k / 8
        beam(DARK, (0.05 * math.cos(a), 0.05 * math.sin(a), h + 0.62), ((r - 0.25) * math.cos(a), (r - 0.25) * math.sin(a), h - 0.02), 0.035, 0.045)
    thatch_cone((0, 0, h), r, 0.78, 14)
    BOX((-0.08, -0.08, 0.0), (0.08, 0.08, h))


def thatch_cone(c, r, rise, seg=14, g='thatch'):
    c = Vector(c)
    courses = 4
    for k in range(courses):            # from the eave up: each course lies over the one below
        r0 = r * (1.0 - 0.8 * k / courses) ; r1 = r * (1.0 - 0.8 * (k + 1.35) / courses)
        z0 = rise * k / courses * 0.8; z1 = rise * (k + 1.35) / courses * 0.8 + 0.05
        r1 = max(r1, 0.0)
        ring0, ring1 = [], []
        for i in range(seg * 2 + 1):
            a = TAU * i / (seg * 2)
            jag = 0.0 if i % 2 == 0 else -0.07 - 0.04 * ((i * 7 + k * 3) % 3)        # (the straw's ragged ends)
            ring0.append(c + Vector(((r0 + 0.02 * (i % 2)) * math.cos(a), (r0 + 0.02 * (i % 2)) * math.sin(a), z0 + jag + 0.04)))
            ring1.append(c + Vector((r1 * math.cos(a), r1 * math.sin(a), z1 + 0.04)))
        sheet(g if k % 2 == 0 else g + '_d', [ring1, ring0])
    lathe(g + '_d', c + Vector((0, 0, rise * 0.8 + 0.02)), [(0.2, 0.0), (0.13, 0.16), (0.0, 0.3)], 8)


def cluster(cx, cy, cols, kind=0):
    """Two sunbeds under a parasol, a small table between them; whoever sits there sits on the outer edges."""
    with at(cx, cy, ground(cx), 0.0):
        XF.append(XF[-1] @ Matrix.Rotation(-math.atan(SLOPE), 4, 'Y').inverted())
        cush = cols[0].replace('sway_', '')
        with at(0.0, 0.95, 0.0, R.uniform(-4, 4)): sunbed(cushion=cush, seat=1); bed_things(1)
        with at(0.0, -0.95, 0.0, R.uniform(-4, 4)): sunbed(cushion=cush, seat=-1); bed_things(-1)
        with at(-0.5, 0.0, 0.0, 0.0):
            if kind == 1: palapa()
            else: parasol(cols, tilt=R.uniform(-7, 7))
        # the side table: a slatted top on a crossed foot, a drink or a book on it
        with at(0.35, 0.0, 0.0, 0.0):
            for k in range(4): cbox(WOOD, (-0.2 + 0.1 * k, -0.2, 0.3), (-0.2 + 0.1 * k + 0.085, 0.2, 0.32), 0.004, along=(0, 1, 0))
            beam(WOOD, (-0.18, -0.18, -0.05), (0.18, 0.18, 0.3), 0.03, 0.03); beam(WOOD, (0.18, -0.18, -0.05), (-0.18, 0.18, 0.3), 0.03, 0.03)
            with zone('d25_beds'):
                if R.random() < 0.8: glass((0.05, 0.08, 0.32), 2)
                if R.random() < 0.6: book((-0.07, -0.08, 0.32), R.uniform(-30, 30))
                if R.random() < 0.6: lotion((0.12, -0.1, 0.32))
                if R.random() < 0.3: sunglasses((-0.1, 0.1, 0.32), R.uniform(0, 180))
            BOX((-0.2, -0.2, 0.0), (0.2, 0.2, 0.32))
        XF.pop()


# ------------------------------------------------------------------------------------------------ the bar
DX0, DX1, DY0, DY1, DZ = 3.0, 21.0, -35.0, -11.0, 0.35         # the deck: its outline and its top


def deck():
    with zone('deck'):
        DECK(DX0, DY0, DX1, DY1)
        # the boards run north-south; joists and beams under them, posts into the sand, bracing where it stands high
        n = int(round((DX1 - DX0) / 0.145))
        for i in range(n):
            x = DX0 + 0.145 * i; w = 0.129 + R.uniform(-0.003, 0.003)
            y = DY0
            while y < DY1 - 0.01:          # (boards of 3 - 4.8 m, butted)
                L = min(R.choice((3.0, 3.6, 4.2, 4.8)), DY1 - y)
                cbox(WOOD, (x, y + 0.004, DZ - 0.035), (x + w, y + L - 0.004, DZ), 0.005)
                y += L
        for x in [DX0 + 0.05 + 2.243 * k for k in range(9)]:
            box(DARK, (x - 0.04, DY0 + 0.02, DZ - 0.24), (x + 0.04, DY1 - 0.02, DZ - 0.035), along=(0, 1, 0))
            for y in [DY0 + 0.15 + 3.95 * j for j in range(7)]:
                cbox(DARK, (x - 0.075, y - 0.075, ground(x) - 0.8), (x + 0.075, y + 0.075, DZ - 0.035), 0.01, along=(0, 0, 1))
        for y in [DY0 + 0.15 + 3.95 * j for j in range(7)]:
            box(DARK, (DX0, y - 0.05, DZ - 0.44), (DX1, y + 0.05, DZ - 0.24), along=(1, 0, 0))
        # a skirt of spaced boards round the open sides (so that nobody looks into the dark under it)
        for (a, b) in (((DX0, DY0), (DX1, DY0)), ((DX1, DY0), (DX1, DY1)), ((DX1, DY1), (DX0, DY1))):
            L = math.hypot(b[0] - a[0], b[1] - a[1]); nn = int(L / 0.16)
            for i in range(nn):
                t = (i + 0.5) / nn
                x, y = a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t
                if ground(x) > DZ - 0.5: continue
                dx, dy = (0.055, 0.012) if a[1] == b[1] else (0.012, 0.055)
                box(DARK, (x - dx, y - dy, ground(x) - 0.25), (x + dx, y + dy, DZ - 0.05), along=(0, 0, 1))
        # the floor as colliders (tiles of 6 m: a box goes to the physics cell of its middle)
        for i in range(3):
            for j in range(4):
                BOX((DX0 + 6.0 * i, DY0 + 6.0 * j, DZ - 1.2), (DX0 + 6.0 * (i + 1), DY0 + 6.0 * (j + 1), DZ))
        # the north steps, down to the boardwalk's branch
        steps_run((11.0, DY1), (0, 1), 2.0, DZ, ground(12.0) + 0.10)
        # the front steps, down to the sand
        steps_run((DX1, -23.2), (1, 0), 2.4, DZ, ground(DX1 + 2.7) + 0.02, side=True)
        # the rail: posts, a top rail, two ropes; open at the steps
        def rail(a, b, gaps=()):
            L = math.hypot(b[0] - a[0], b[1] - a[1]); nn = max(1, int(round(L / 2.0)))
            pts = [(a[0] + (b[0] - a[0]) * k / nn, a[1] + (b[1] - a[1]) * k / nn) for k in range(nn + 1)]
            for p in pts: cbox(WOOD, (p[0] - 0.045, p[1] - 0.045, DZ), (p[0] + 0.045, p[1] + 0.045, DZ + 1.0), 0.008, along=(0, 0, 1))
            for p, q in zip(pts[:-1], pts[1:]):
                beam(WOOD, (p[0], p[1], DZ + 1.0), (q[0], q[1], DZ + 1.0), 0.11, 0.04)
                for z in (0.36, 0.68): rope('rope', sag((p[0], p[1], DZ + z), (q[0], q[1], DZ + z), 0.05, 5), 0.011, 5)
            BOX((min(a[0], b[0]) - 0.05, min(a[1], b[1]) - 0.05, DZ), (max(a[0], b[0]) + 0.05, max(a[1], b[1]) + 0.05, DZ + 1.0))
        rail((DX0, DY1), (11.0, DY1)); rail((13.0, DY1), (DX1, DY1))
        rail((DX1, DY1), (DX1, -20.8)); rail((DX1, -23.2), (DX1, DY0))
        rail((DX1, DY0), (DX0, DY0)); rail((DX0, DY0), (DX0, -28.0)); rail((DX0, -16.0), (DX0, DY1))


def steps_run(p, d, width, z_top, z_bot, side=False):
    """Open timber steps from a deck's edge at p, running out along d (a unit axis), `width` wide (to the
    left of d... along the other axis, from p)."""
    n = max(1, int(math.ceil((z_top - z_bot) / 0.185)))
    rise = (z_top - z_bot) / n
    ox, oy = (0.0, 1.0) if d[0] else (1.0, 0.0)
    for k in range(1, n):
        z = z_top - rise * k
        a = (p[0] + d[0] * 0.3 * (k - 1), p[1] + d[1] * 0.3 * (k - 1))
        lo = (a[0], a[1], z - 0.045); hi = (a[0] + d[0] * 0.3 + ox * width, a[1] + d[1] * 0.3 + oy * width, z)
        cbox(WOOD, lo, hi, 0.008, along=(ox, oy, 0))
        BOX((lo[0], lo[1], z - 0.5), hi)
    run = 0.3 * (n - 1)
    DECK(p[0], p[1], p[0] + d[0] * run + ox * width, p[1] + d[1] * run + oy * width)
    for s in (0.0, width):
        a = (p[0] + ox * s, p[1] + oy * s)
        beam(DARK, (a[0], a[1], z_top - 0.2), (a[0] + d[0] * run, a[1] + d[1] * run, z_bot - 0.05), 0.05, 0.22)
        if side:
            e = (a[0] + d[0] * run, a[1] + d[1] * run)
            cbox(WOOD, (e[0] - 0.045, e[1] - 0.045, z_bot - 0.5), (e[0] + 0.045, e[1] + 0.045, z_bot + 1.0), 0.008, along=(0, 0, 1))
            beam(WOOD, (a[0], a[1], z_top + 1.0), (e[0], e[1], z_bot + 1.0), 0.09, 0.04)


BAR_X0, BAR_X1, BAR_Y0, BAR_Y1 = 4.0, 10.6, -27.4, -16.6       # the hut's posts


def chair(g=OAK, cush=None):
    """A timber cafe chair: faces +X. Origin: the floor under its middle."""
    for (x, y) in ((-0.2, -0.2), (-0.2, 0.2)): cbox(g, (x - 0.02, y - 0.02, 0.0), (x + 0.02, y + 0.02, 0.88), 0.005, along=(0, 0, 1))
    for (x, y) in ((0.2, -0.2), (0.2, 0.2)): cbox(g, (x - 0.02, y - 0.02, 0.0), (x + 0.02, y + 0.02, 0.44), 0.005, along=(0, 0, 1))
    cbox(g, (-0.23, -0.23, 0.42), (0.23, 0.23, 0.45), 0.008)
    for z in (0.6, 0.72, 0.84): cbox(g, (-0.215, -0.2, z - 0.035), (-0.195, 0.2, z + 0.035), 0.005)
    for (a, b) in (((-0.2, -0.2), (0.2, -0.2)), ((-0.2, 0.2), (0.2, 0.2)), ((0.2, -0.2), (0.2, 0.2))): box(g, (min(a[0], b[0]) - 0.012, min(a[1], b[1]) - 0.012, 0.2), (max(a[0], b[0]) + 0.012, max(a[1], b[1]) + 0.012, 0.23))
    if cush:
        cbox(cush, (-0.2, -0.2, 0.45), (0.2, 0.2, 0.49), 0.015)
        with zone('d12_cush'):
            for s in (-1, 1): box('f_seam', (-0.19, s * 0.203 - 0.003, 0.466), (0.19, s * 0.203 + 0.003, 0.474)); box('f_seam', (s * 0.203 - 0.003, -0.19, 0.466), (s * 0.203 + 0.003, 0.19, 0.474))
            lathe('f_seam', (0, 0, 0.4885), [(0.014, 0.0), (0.01, 0.004), (0.0, 0.005)], 6, False, False)       # (a button)


def table(x, y, seats=True, node=None):
    """A round cafe table, a lantern and drinks on it; chairs east, west and one more; who sits takes the
    east and west chairs, reached from the aisle's side (`node` at dy)."""
    with at(x, y, DZ, 0.0):
        lathe(OAK, (0, 0, 0), [(0.42, 0.72), (0.42, 0.75), (0.4, 0.76)], 20, True, True)
        tube('steel_d', (0, 0, 0.02), (0, 0, 0.72), 0.03, 0.03, 8)
        lathe('steel_d', (0, 0, 0), [(0.24, 0.0), (0.24, 0.015), (0.04, 0.04)], 12)
        LIGHT((0.0, 0.0, 0.93), 3)
        with zone('d30_deck'):
            lantern((0.0, 0.0, 0.76))
            glass((0.2, 0.1, 0.76), 2); glass((-0.18, -0.12, 0.76), 1)
        with at(0.78, 0.0, 0.0, 180.0): chair(cush='f_teal')
        with at(-0.78, 0.0, 0.0, 0.0): chair(cush='f_teal')
        s = 1.0 if node and node > 0 else -1.0
        with at(0.0, s * 0.78, 0.0, -90.0 * s): chair(cush='f_teal')
        SEAT('chair', (0.75, 0.0, 0.45), (-1, 0), (0.25, 0.0, 0.78)); SEAT('chair', (-0.75, 0.0, 0.45), (1, 0), (-0.25, 0.0, 0.78))
        BOX((-0.2, -0.2, 0.0), (0.2, 0.2, 0.75))


def stool(x, y):
    with at(x, y, DZ, 0.0):
        for k in range(4):
            a = TAU * (k + 0.5) / 4
            beam(OAK, (0.2 * math.cos(a), 0.2 * math.sin(a), 0.0), (0.13 * math.cos(a), 0.13 * math.sin(a), 0.74), 0.035, 0.035)
        lathe('steel_d', (0, 0, 0.24), [(0.19, 0.0), (0.2, 0.01), (0.19, 0.02)], 12)
        lathe(OAK, (0, 0, 0), [(0.17, 0.72), (0.185, 0.74), (0.19, 0.765), (0.17, 0.78), (0.0, 0.782)], 14)
        with zone('d30_bar'):       # (a woven seat pad, its edge stitched)
            lathe('f_sand', (0, 0, 0), [(0.165, 0.781), (0.16, 0.792), (0.0, 0.795)], 12, False, False)
            lathe('f_seam', (0, 0, 0), [(0.168, 0.7805), (0.166, 0.7845)], 12, False, False)
        BOX((-0.17, -0.17, 0.0), (0.17, 0.17, 0.78))
        # THE STATION'S RULE (make_gasstation.py stool(rest=...), npc_world.cpp "AT THE BAR"): the seat 0.78 m
        # up, the counter's near edge at its top 0.47 m in front of the stool's middle - the forearms rest there
        SEAT('stool', (0.0, 0.0, 0.78), (-1, 0), (-0.47, 0.0, 1.08))


def bar():
    with zone('bar'):
        z = DZ
        EAVE, RIDGE = 2.75, 4.9
        cx, cy = 0.5 * (BAR_X0 + BAR_X1), 0.5 * (BAR_Y0 + BAR_Y1)
        # six round posts, plates, tie beams, rafters
        posts = [(x, y) for x in (BAR_X0, BAR_X1) for y in (BAR_Y0, cy, BAR_Y1)]
        for (x, y) in posts:
            tube(DARK, (x, y, z), (x, y, z + EAVE), 0.095, 0.085, 12)
            rope('rope', [(x + 0.1 * math.cos(a * 1.0), y + 0.1 * math.sin(a * 1.0), z + 1.2 + 0.012 * a) for a in [k * 0.9 for k in range(22)]], 0.012, 5)    # a rope lashing
            BOX((x - 0.1, y - 0.1, z), (x + 0.1, y + 0.1, z + EAVE))
        for x in (BAR_X0, BAR_X1): beam(DARK, (x, BAR_Y0 - 0.5, z + EAVE + 0.07), (x, BAR_Y1 + 0.5, z + EAVE + 0.07), 0.12, 0.14)
        for y in (BAR_Y0, cy, BAR_Y1): beam(DARK, (BAR_X0 - 0.5, y, z + EAVE + 0.2), (BAR_X1 + 0.5, y, z + EAVE + 0.2), 0.1, 0.14)
        beam(DARK, (cx, BAR_Y0 + 1.6, z + RIDGE - 0.12), (cx, BAR_Y1 - 1.6, z + RIDGE - 0.12), 0.1, 0.14)
        OV = 1.25           # the eaves' overhang
        ex0, ex1, ey0, ey1 = BAR_X0 - OV, BAR_X1 + OV, BAR_Y0 - OV, BAR_Y1 + OV
        ez = z + EAVE - 0.28
        ry0, ry1 = BAR_Y0 + 1.6, BAR_Y1 - 1.6
        # the roof itself - rafters, purlins, lashings, the thatch in courses, its fringe, the ridge's roll - is a
        # model of its own (tools/beach/bar_roof.py -> assets/places/beach/bar_roof.mesh)
        bar_roof(z, ex0, ex1, ey0, ey1, ez, cx, ry0, ry1, z + RIDGE)
        SHELTERS.append((ex0, ey0, ex1, ey1, RIDGE + z))
        # the back wall (west): boards with gaps; and half walls at the ends
        for i in range(int((BAR_Y1 - BAR_Y0) / 0.16)):
            y = BAR_Y0 + 0.16 * i
            cbox(WOOD, (BAR_X0 - 0.02, y + 0.008, z), (BAR_X0 + 0.012, y + 0.152, z + EAVE - 0.05), 0.004, along=(0, 0, 1))
        BOX((BAR_X0 - 0.05, BAR_Y0, z), (BAR_X0 + 0.05, BAR_Y1, z + EAVE))
        # THE COUNTER: a U open to the west - the front along x = 9.2 (the stools east of it), returns at both ends
        CX0, CX1, CYa, CYb, CH = 8.75, 9.45, -26.6, -17.4, 1.08
        def counter_run(x0, y0, x1, y1):
            # a front of vertical boards on a plinth, a thick oak top with an overhang, a brass foot rail
            cbox(DARK, (x0 + 0.03, y0 + 0.03, z), (x1 - 0.03, y1 - 0.03, z + 0.1), 0.01)
            horiz = (x1 - x0) > (y1 - y0)
            L = (x1 - x0) if horiz else (y1 - y0); nb = int(L / 0.12)
            for i in range(nb):
                t0, t1 = i / nb, (i + 1) / nb
                if horiz: cbox(WOOD, (x0 + L * t0 + 0.004, y0, z + 0.1), (x0 + L * t1 - 0.004, y1, z + CH - 0.05), 0.006, along=(0, 0, 1))
                else: cbox(WOOD, (x0, y0 + L * t0 + 0.004, z + 0.1), (x1, y0 + L * t1 - 0.004, z + CH - 0.05), 0.006, along=(0, 0, 1))
            cbox(OAK, (x0 - 0.16, y0 - 0.16, z + CH - 0.05), (x1 + 0.16, y1 + 0.16, z + CH), 0.018)
            BOX((x0, y0, z), (x1, y1, z + CH))
        counter_run(CX0, CYa, CX1, CYb)
        counter_run(6.4, CYa, CX0, CYa + 0.6); counter_run(7.1, CYb - 0.6, CX0, CYb)       # (the north return is short: the way in behind the bar)
        # (the foot rail: 6 cm inside the counter top's edge, 18 cm up - where the station's is from its stools)
        tube('brass', (CX1 + 0.10, CYa, z + 0.18), (CX1 + 0.10, CYb, z + 0.18), 0.02, 0.02, 8)
        for y in (CYa + 0.4, cy, CYb - 0.4): tube('brass', (CX1, y, z + 0.18), (CX1 + 0.10, y, z + 0.18), 0.012, 0.012, 6)
        for k in range(7): stool(CX1 + 0.16 + 0.47, CYa + 0.85 + 1.25 * k)
        # ON THE COUNTER (pass 2). The bartender's side (x < 9.05): taps, the blender, bar mats with shakers and a
        # jigger, a cutting board with fruit, a garnish tray, straws, clean glasses, an ice bucket. The guests' side:
        # a drink on a coaster to the right of every stool (clear of the elbows: they rest in front of the stool),
        # napkin holders, menu cards, tea lights. Fine detail: seen within 30 m.
        ct = z + CH
        with zone('d30_bar'):
            with at(8.95, -19.4 + 0.62, ct, 0.0):       # the taps: a brass column with two handles
                lathe('brass', (0, 0, 0), [(0.06, 0.0), (0.045, 0.02), (0.035, 0.3), (0.05, 0.34), (0.05, 0.4), (0.0, 0.42)], 10)
                for s in (-0.06, 0.06):
                    tube('brass', (0, s, 0.33), (-0.12, s, 0.3), 0.012, 0.01, 6); tube('brass', (-0.12, s, 0.3), (-0.12, s, 0.24), 0.01, 0.008, 6)
                    cbox('p_black' if s < 0 else 'p_cream', (-0.02, s - 0.015, 0.4), (0.02, s + 0.015, 0.56), 0.008, along=(0, 0, 1))
                cbox('steel', (-0.22, -0.16, 0.0), (-0.04, 0.16, 0.02), 0.005)
            with at(8.9, -21.38, ct, 0.0):      # the blender: a base, a jug with something pink in it
                cbox('p_black', (-0.08, -0.08, 0.0), (0.08, 0.08, 0.14), 0.02)
                lathe('glass_c', (0, 0, 0.14), [(0.05, 0.0), (0.075, 0.22), (0.078, 0.23)], 10, True, False)
                lathe('p_pink', (0, 0, 0.145), [(0.045, 0.0), (0.062, 0.12)], 10)
                lathe('p_black', (0, 0, 0.37), [(0.08, 0.0), (0.08, 0.02), (0.03, 0.035)], 10)
            # two rubber bar mats on the inner edge: shakers, a jigger, a strainer on them
            for (my, things) in ((-22.6, 0), (-24.9, 1)):
                cbox('p_black', (8.66, my - 0.27, ct), (8.82, my + 0.27, ct + 0.008), 0.003)
                for k in range(8): box('p_grey', (8.672, my - 0.25 + 0.064 * k, ct + 0.008), (8.808, my - 0.25 + 0.064 * k + 0.012, ct + 0.0095))
                lathe('chrome', (8.74, my - 0.15, ct + 0.008), [(0.035, 0.0), (0.045, 0.16), (0.04, 0.165), (0.03, 0.22), (0.02, 0.24), (0.0, 0.245)], 10)       # a shaker
                lathe('chrome', (8.74, my + 0.0, ct + 0.008), [(0.022, 0.0), (0.006, 0.04), (0.027, 0.09)], 8, True, False)                              # a jigger
                if things: lathe('chrome', (8.74, my + 0.16, ct + 0.008), [(0.038, 0.0), (0.045, 0.15), (0.045, 0.17)], 10, True, False)                # an open tin
                else:
                    lathe('chrome', (8.74, my + 0.15, ct + 0.008), [(0.045, 0.0), (0.045, 0.006)], 10); beam('chrome', (8.74, my + 0.19, ct + 0.012), (8.74, my + 0.3, ct + 0.02), 0.014, 0.004, 0.001)     # a strainer
            # the cutting board: a knife, lime halves, orange slices, a lemon
            with at(8.8, -23.75, ct, 0.0):
                cbox('wood_o', (-0.13, -0.2, 0.0), (0.13, 0.2, 0.018), 0.004)
                beam('steel', (0.07, -0.17, 0.021), (0.09, 0.0, 0.021), 0.022, 0.002, 0.0005); beam('p_black', (0.09, 0.0, 0.024), (0.1, 0.1, 0.024), 0.02, 0.012, 0.003)
                for (lx, ly) in ((-0.06, -0.12), (-0.02, -0.05), (-0.08, 0.0)):
                    lathe('p_lime', (lx, ly, 0.018), [(0.027, 0.0), (0.024, 0.014), (0.012, 0.024), (0.0, 0.027)], 7, False, False); lathe('p_cream', (lx, ly, 0.0185), [(0.021, 0.0), (0.0, 0.0)], 7, False, False)
                for k in range(4): lathe('p_orange', (-0.06 + 0.012 * k, 0.1 + 0.028 * k, 0.018 + 0.001 * k), [(0.036, 0.0), (0.036, 0.005), (0.0, 0.0052)], 9, False, False)
                ball('p_yellow', (0.02, 0.15, 0.042), 0.026, 7, 4, 1.25)
            # the garnish tray: four wells - limes, orange, cherries, mint - and a cup of straws beside it
            with at(8.78, -20.45, ct, 0.0):
                cbox('p_black', (-0.07, -0.22, 0.0), (0.07, 0.22, 0.06), 0.006)
                for k, g in enumerate(('p_lime', 'p_orange', 'p_red', 'p_green')):
                    box(g, (-0.055, -0.205 + 0.105 * k, 0.06), (0.055, -0.205 + 0.105 * k + 0.09, 0.064))
                    for q in range(3): ball(g, (-0.03 + 0.03 * q, -0.16 + 0.105 * k + 0.012 * (q % 2), 0.068), 0.014, 5, 3)
                lathe('steel', (0.0, 0.33, 0.0), [(0.035, 0.0), (0.04, 0.11)], 8, True, False)
                for k in range(9):
                    a = TAU * k / 9
                    tube(('p_red', 'p_white', 'p_teal', 'p_yellow')[k % 4], (0.012 * math.cos(a), 0.33 + 0.012 * math.sin(a), 0.005), (0.035 * math.cos(a), 0.33 + 0.035 * math.sin(a), 0.2), 0.003, 0.003, 4, caps=False)
            # an ice bucket with a bottle in it, tongs beside
            with at(8.85, -18.35, ct, 0.0):
                lathe('steel', (0, 0, 0), [(0.085, 0.0), (0.11, 0.19), (0.118, 0.2)], 12, True, False); lathe('steel', (0, 0, 0.001), [(0.118, 0.2), (0.105, 0.185), (0.08, 0.02)], 12, False, False)
                for k in range(7): cbox('glass_c', (-0.07 + 0.045 * (k % 3), -0.06 + 0.05 * (k // 3), 0.15 + 0.012 * (k % 2)), (-0.04 + 0.045 * (k % 3), -0.03 + 0.05 * (k // 3), 0.182 + 0.012 * (k % 2)), 0.004)
                lathe('glass_g', (0.03, 0.03, 0.06), [(0.036, 0.0), (0.036, 0.15), (0.013, 0.23), (0.013, 0.29)], 8); lathe('brass', (0.03, 0.03, 0.06), [(0.015, 0.26), (0.015, 0.3), (0.0, 0.301)], 8, False, True)
                beam('chrome', (-0.05, 0.15, 0.006), (0.1, 0.19, 0.006), 0.012, 0.004, 0.001); beam('chrome', (-0.05, 0.16, 0.012), (0.1, 0.21, 0.02), 0.012, 0.004, 0.001)
            fruit_bowl((7.3, CYa + 0.3, ct))
            # clean glasses, upside down on a cloth; cocktail glasses in a row
            cbox('f_white', (8.66, -26.3, ct), (8.98, -25.75, ct + 0.006), 0.002)
            for k in range(8): lathe('glass_c', (8.72 + 0.085 * (k % 4), -26.2 + 0.12 * (k // 4) + 0.04 * (k % 2), ct + 0.006), [(0.037, 0.0), (0.03, 0.105), (0.0, 0.107)], 8, False, False)
            for k in range(4): glass((8.76, -19.55 - 0.13 * k + 0.62 + 0.9, ct), 1, True)
            # THE GUESTS' SIDE: a drink on a coaster to the right of each stool
            for k in range(7):
                sy = CYa + 0.85 + 1.25 * k
                gx, gy = 9.27 + 0.03 * ((k * 3) % 2), sy + 0.36
                lathe('cork' if k % 2 else 'p_white', (gx, gy, ct), [(0.048, 0.0), (0.048, 0.004), (0.0, 0.0042)], 10, False, False)
                if k != 3: glass((gx, gy, ct + 0.004), (2, 1, 2, 0, 0, 2, 1)[k])
                if k % 2 == 0:      # a napkin holder: two steel plates, the napkins between
                    cbox('steel', (9.12, sy - 0.62, ct), (9.24, sy - 0.612, ct + 0.085), 0.002); cbox('steel', (9.12, sy - 0.572, ct), (9.24, sy - 0.564, ct + 0.085), 0.002)
                    box('p_white', (9.125, sy - 0.612, ct + 0.002), (9.235, sy - 0.572, ct + 0.078))
                elif k < 6:         # a menu card standing in a block, a tea light
                    cbox('wood_o', (9.16, sy - 0.66, ct), (9.2, sy - 0.56, ct + 0.02), 0.004)
                    quad2('p_cream', (9.18, sy - 0.655, ct + 0.02), (9.18, sy - 0.565, ct + 0.02), (9.185, sy - 0.565, ct + 0.15), (9.185, sy - 0.655, ct + 0.15))
                    lay('p_black', text('TIDELINE', 0.0, 0.125, 0.012, 0.5) + text('today', 0.0, 0.1, 0.008, 0.5), (9.186, sy - 0.61, ct), (0, 1, 0), (0, 0, 1), 0.0)
                    for q in range(4): quad('p_grey', (9.186, sy - 0.64, ct + 0.04 + 0.014 * q), (9.186, sy - 0.58, ct + 0.04 + 0.014 * q), (9.186, sy - 0.58, ct + 0.044 + 0.014 * q), (9.186, sy - 0.64, ct + 0.044 + 0.014 * q))
                    lathe('glass_a', (9.3, sy - 0.6, ct), [(0.028, 0.0), (0.03, 0.05)], 8, True, False); lathe('lantern', (9.3, sy - 0.6, ct + 0.004), [(0.02, 0.0), (0.02, 0.02), (0.0, 0.03)], 6, False, False)
            with at(7.9, CYb - 0.3, ct, 0.0):       # the till
                cbox('p_black', (-0.17, -0.15, 0.0), (0.17, 0.15, 0.09), 0.01)
                quad('p_grey', (-0.14, -0.12, 0.092), (0.14, -0.12, 0.092), (0.14, 0.02, 0.15), (-0.14, 0.02, 0.15))
                cbox('p_black', (-0.14, 0.03, 0.09), (0.14, 0.06, 0.3), 0.006); quad('screen', (-0.12, 0.029, 0.12), (0.12, 0.029, 0.12), (0.12, 0.029, 0.28), (-0.12, 0.029, 0.28))
            # a rail of hanging glasses over the counter
            for k in range(14):
                c = Vector((9.05, -24.9 + 0.2 * k, z + 2.28))
                lathe('glass_c', c, [(0.045, 0.0), (0.004, 0.06), (0.004, 0.13), (0.03, 0.135)], 7, False, True)
        for s in (-0.07, 0.07): beam('brass', (9.05 + s, -25.2, z + 2.43), (9.05 + s, -21.9, z + 2.43), 0.012, 0.012, 0.002)
        for y in (-25.2, -21.9): tube('brass', (9.05, y, z + 2.43), (9.05, y, z + EAVE + 0.1), 0.008, 0.008, 5)
        # THE BACK BAR along the west wall: a base with fridges and a work top, three shelves of bottles, a mirror strip
        BX0, BX1 = BAR_X0 + 0.06, BAR_X0 + 0.7
        cbox(OAK, (BX0, BAR_Y0 + 0.5, z + 0.92), (BX1 + 0.04, BAR_Y1 - 0.5, z + 0.97), 0.012)
        y = BAR_Y0 + 0.55
        k = 0
        while y < BAR_Y1 - 1.6:
            if k % 3 == 1:      # a fridge with a glass door: rows of bottles and cans behind it, a lit strip
                cbox('p_black', (BX0, y, z + 0.05), (BX1, y + 1.2, z + 0.92), 0.01)
                quad('fridge_in', (BX1 + 0.002, y + 0.06, z + 0.12), (BX1 + 0.002, y + 1.14, z + 0.12), (BX1 + 0.002, y + 1.14, z + 0.86), (BX1 + 0.002, y + 0.06, z + 0.86))
                with zone('d30_bar'):
                    for row in range(3):
                        for b in range(9):
                            c = (BX1 + 0.035, y + 0.14 + 0.115 * b, z + 0.14 + 0.25 * row)
                            if (b + row) % 3 == 0: lathe(R.choice(('p_red', 'p_teal', 'p_yellow')), c, [(0.03, 0.0), (0.03, 0.11), (0.024, 0.12)], 7)
                            else:
                                R.choice(range(2))       # (R as before)
                                beer_bottle(c, 14 if b < 5 else 15)
                        box('steel', (BX1 + 0.002, y + 0.06, z + 0.125 + 0.25 * row), (BX1 + 0.075, y + 1.14, z + 0.135 + 0.25 * row))
                quad('glass_c', (BX1 + 0.085, y + 0.05, z + 0.1), (BX1 + 0.085, y + 1.15, z + 0.1), (BX1 + 0.085, y + 1.15, z + 0.88), (BX1 + 0.085, y + 0.05, z + 0.88))
                box('steel', (BX1 + 0.08, y + 0.02, z + 0.08), (BX1 + 0.095, y + 0.05, z + 0.9)); box('steel', (BX1 + 0.08, y + 1.15, z + 0.08), (BX1 + 0.095, y + 1.18, z + 0.9))
                box('chrome', (BX1 + 0.095, y + 1.02, z + 0.4), (BX1 + 0.12, y + 1.05, z + 0.62))
            else:               # a cupboard: two panelled doors
                cbox(WOOD, (BX0, y, z + 0.05), (BX1, y + 1.2, z + 0.92), 0.01, along=(0, 0, 1))
                for d in (0.03, 0.615):
                    cbox(OAK, (BX1, y + d, z + 0.1), (BX1 + 0.02, y + d + 0.555, z + 0.88), 0.008, along=(0, 0, 1))
                    box('brass', (BX1 + 0.02, y + d + (0.48 if d < 0.3 else 0.05), z + 0.5), (BX1 + 0.035, y + d + (0.5 if d < 0.3 else 0.07), z + 0.62))
            y += 1.22; k += 1
        BOX((BX0, BAR_Y0 + 0.5, z), (BX1 + 0.05, BAR_Y1 - 0.5, z + 0.97))
        # a sink and an ice well in the work top
        box('steel', (BX0 + 0.1, BAR_Y1 - 1.5, z + 0.972), (BX1 - 0.04, BAR_Y1 - 0.75, z + 0.978))
        tube('chrome', (BX0 + 0.14, BAR_Y1 - 1.12, z + 0.975), (BX0 + 0.14, BAR_Y1 - 1.12, z + 1.2), 0.012, 0.012, 6); tube('chrome', (BX0 + 0.14, BAR_Y1 - 1.12, z + 1.2), (BX0 + 0.32, BAR_Y1 - 1.12, z + 1.17), 0.01, 0.01, 6)
        shelves = (z + 1.35, z + 1.72, z + 2.09)
        for sz in shelves:
            cbox(OAK, (BX0, BAR_Y0 + 0.7, sz - 0.03), (BX0 + 0.3, BAR_Y1 - 0.7, sz), 0.006)
            for yb in (BAR_Y0 + 0.9, cy - 1.7, cy + 1.7, BAR_Y1 - 0.9): box('steel_d', (BX0, yb - 0.01, sz - 0.14), (BX0 + 0.26, yb + 0.01, sz - 0.03))
        quad('mirror', (BX0 + 0.004, BAR_Y0 + 0.9, z + 1.0), (BX0 + 0.004, BAR_Y1 - 0.9, z + 1.0), (BX0 + 0.004, BAR_Y1 - 0.9, z + 1.3), (BX0 + 0.004, BAR_Y0 + 0.9, z + 1.3))
        with zone('d30_bar'):
            for si, sz in enumerate(shelves):
                y = BAR_Y0 + 0.85
                while y < BAR_Y1 - 0.85:
                    if R.random() < 0.9:
                        bottle((BX0 + 0.15 + R.uniform(-0.03, 0.03), y, sz), R.randrange(4), R.choice(('glass_g', 'glass_a', 'glass_c', 'glass_b', 'glass_a', 'glass_g', 'glass_r')))
                    y += R.uniform(0.105, 0.16)
            # on the work top: a cutting board with limes, a row of spirit bottles, an ice bucket
            cbox('wood_o', (BX0 + 0.15, cy - 0.3, z + 0.97), (BX0 + 0.5, cy + 0.2, z + 0.99), 0.004)
            for k in range(5): ball('p_lime', (BX0 + 0.22 + 0.06 * k, cy - 0.1 + 0.05 * (k % 2), z + 1.015), 0.027, 7, 4)
            for k in range(6): bottle((BX0 + 0.2, cy + 0.9 + 0.11 * k, z + 0.97), 2, R.choice(('glass_c', 'glass_a', 'glass_b')))
            for k in range(8): square_bottle((BX0 + 0.42, cy - 2.6 + 0.2 * k + R.uniform(-0.02, 0.02), z + 0.97), R.uniform(-14, 14), R.choice(('glass_c', 'glass_a', 'glass_g', 'glass_b')))
            for k in range(4): square_bottle((BX0 + 0.2, BAR_Y0 + 1.2 + 0.19 * k, shelves[1]), R.uniform(-10, 10), R.choice(('glass_a', 'glass_r', 'glass_c')))
            # FAIRY LIGHTS: a thin wire of tiny warm lamps looped along the top shelf's edge
            fy0, fy1, fz = BAR_Y0 + 0.75, BAR_Y1 - 0.75, shelves[2] - 0.035
            nfl = 64
            fpts = [(BX0 + 0.305, fy0 + (fy1 - fy0) * k / nfl, fz - 0.035 * abs(math.sin(math.pi * k / 8.0))) for k in range(nfl + 1)]
            rope('p_black', fpts, 0.0018, 3)
            for k, fp in enumerate(fpts):
                if k % 8 != 0: lathe('fairy', (fp[0] + 0.004, fp[1], fp[2] - 0.016), [(0.0, 0.0), (0.006, 0.005), (0.006, 0.011), (0.0, 0.016)], 5, False, False)
            lathe('steel', (BX0 + 0.35, cy - 1.2, z + 0.97), [(0.09, 0.0), (0.11, 0.2), (0.115, 0.21)], 12, True, False)
        # THE MENU: two chalk boards under the eaves' beam, facing the stools
        with zone('d45_bar'):
            for (y0, title, lines) in ((-25.9, 'COCKTAILS', ('Driftwood Mule', 'Low Tide Spritz', 'Dune Runner', 'Salt & Lime', 'Shoreside Sling', 'Marram Sour')),
                                       (-21.3, 'COLD & FRESH', ('Bay Lemonade', 'Mint Cooler', 'Iced Coast Coffee', 'Melon Crush', 'Pier Lager', 'Small plates all day'))):
                bx = BAR_X0 + 0.06
                # (hung over the top shelf, tilted to the room)
                Ob = Vector((bx + 0.32, y0, z + 2.22)); U = Vector((0, 1, 0)); V = Vector((0.28, 0, 1)).normalized()
                quad('chalk', Ob, Ob + U * 3.0, Ob + U * 3.0 + V * 0.62, Ob + V * 0.62)
                for (a, b) in ((0, 0), (0, 0.62)): beam(OAK, Ob + V * b - U * 0.03, Ob + V * b + U * 3.03, 0.03, 0.04)
                for a in (-0.02, 3.02): beam(OAK, Ob + U * a, Ob + U * a + V * 0.62, 0.03, 0.04)
                # sign_lib's text lies in (x, y): x along the board, y up it; seen from the east the board's U runs to the left
                lay('ink_y', text(title, 1.5, 0.5, 0.075, 0.5), Ob, U, V, 0.004)
                for li, s in enumerate(lines):
                    col, row = li // 3, li % 3
                    lay('ink_w', text(s, 0.12 + 1.5 * col, 0.36 - 0.125 * row, 0.052), Ob, U, V, 0.004)
            # the name over the front eave, on a driftwood board, both faces
            Ob = Vector((BAR_X1 + OV - 0.75, cy - 2.2, z + EAVE + 0.54))      # (it stands on the thatch, which is 0.3 m thick there: bar_roof.py)
            neon_roof(Ob)      # (2026-12-07: the name in neon on a dark board, where a driftwood board with painted letters was - dressing.py)
        # lamps under the roof: four hanging lamps with woven shades
        for (lx, ly) in ((6.2, -24.4), (6.2, -19.6), (9.9, -24.4), (9.9, -19.6)):
            tube('p_black', (lx, ly, z + 2.55), (lx, ly, z + 3.6), 0.006, 0.006, 4, caps=False)
            lathe('reed', (lx, ly, z + 2.35), [(0.2, 0.0), (0.17, 0.12), (0.05, 0.22)], 12, False, False)
            lathe('reed', (lx, ly, z + 2.351), [(0.05, 0.22), (0.17, 0.12), (0.2, 0.0)], 12, False, False)
            ball('bulb', (lx, ly, z + 2.4), 0.035, 8, 5)
            LIGHT((lx, ly, z + 2.3), 1)
        # the bartender's places behind the counter (her work clips: npc_world.cpp style 12), and where a guest stands at its end.
        # The aim: the inner edge of the top she works on, at its height. (2026-12-08: her hips 0.21 m behind that edge - the
        # clips put the wrists on the top 0.28 - 0.46 m in front of the hips; at 0.34 m, as before, half of it was in the air
        # in front of the edge. The first place clear of the blender (her left hand), the second with the board under her hands;
        # at the back bar its work top, 0.97 m.)
        SPOT('barman', (CX0 - 0.16 - 0.21, -21.8, z), (1, 0), (CX0 - 0.16, -21.8, z + CH)); SPOT('barman', (CX0 - 0.16 - 0.21, -23.9, z), (1, 0), (CX0 - 0.16, -23.9, z + CH))
        SPOT('barman', (BAR_X0 + 0.74 + 0.21, -20.0, z), (-1, 0), (BAR_X0 + 0.74, -20.0, z + 0.97))
        NODE('bar_in', (7.4, -22.0, z)); NODE('bar_n', (5.9, -18.6, z), 'bar_in'); NODE('bar_gate', (5.9, -15.4, z), 'bar_n'); NODE('a1', (12.0, -13.0, z), 'bar_gate', 'dn')
        NODE('a2', (12.0, -19.5, z), 'a1'); NODE('a3', (12.0, -22.0, z), 'a2'); NODE('a4', (12.0, -24.8, z), 'a3'); NODE('a5', (12.0, -30.5, z), 'a4')
        NODE('c15', (15.2, -22.0, z), 'a3'); NODE('c18', (18.4, -22.0, z), 'c15'); NODE('c20', (20.4, -22.0, z), 'c18')
        NODE('front', (24.6, -22.0, ground(24.6)), 'c20')


def lounge():
    with zone('deck'):
        z = DZ
        for (tx, ty, s) in ((15.2, -16.4, 1), (18.4, -16.4, 1), (15.2, -27.6, -1), (18.4, -27.6, -1)):
            table(tx, ty, node=s)
            NODE('t%d%d' % (int(tx), int(-ty)), (tx, ty - s * 2.5, z), 'c15' if tx < 17 else 'c18')
        # where guests stand with a drink: at the sea rail, and in a group by the stage
        for y in (-13.2, -14.6, -29.3, -30.5): SPOT('rail', (20.3, y, z), (1, 0), (60.0, y, -3.0))
        NODE('r_n', (19.4, -13.9, z), 'a1'); NODE('r_s', (19.0, -29.9, z), 'a5'); NODE('stage', (8.7, -33.7, z), 'a5')
        for (gx, gy) in ((13.4, -31.2), (14.3, -32.2), (13.2, -32.6)): SPOT('group', (gx, gy, z), (0, 1))
        for (gx, gy) in ((13.9, -12.6), (14.9, -13.3), (15.1, -12.2)): SPOT('group', (gx, gy, z), (0, 1))
        # THE STAGE in the south-west corner: a low platform, a DJ's desk, two speakers on stands, a rug
        sx0, sx1, sy0, sy1 = 3.6, 9.6, -34.4, -30.4
        for i in range(int((sx1 - sx0) / 0.2)):
            cbox(OAK, (sx0 + 0.2 * i + 0.004, sy0, z), (sx0 + 0.2 * i + 0.196, sy1, z + 0.22), 0.006, along=(0, 1, 0))
        BOX((sx0, sy0, z), (sx1, sy1, z + 0.22))
        with at(6.6, -33.0, z + 0.22, 0.0):
            cbox(DARK, (-1.0, -0.35, 0.0), (1.0, 0.35, 0.9), 0.02, along=(1, 0, 0)); cbox('p_black', (-1.05, -0.4, 0.9), (1.05, 0.4, 0.94), 0.008)
            with zone('d30_deck'):
                for s in (-0.55, 0.55):         # two decks and a mixer
                    cbox('p_grey', (s - 0.2, -0.2, 0.94), (s + 0.2, 0.2, 0.99), 0.008); lathe('p_black', (s, 0.0, 0.99), [(0.15, 0.0), (0.15, 0.01)], 16)
                    lathe('p_orange', (s, 0.0, 1.0), [(0.05, 0.0), (0.05, 0.003)], 10)
                cbox('p_black', (-0.16, -0.2, 0.94), (0.16, 0.2, 1.0), 0.008)
                for k in range(8): tube('chrome', (-0.12 + 0.08 * (k % 4), -0.1 + 0.16 * (k // 4), 1.0), (-0.12 + 0.08 * (k % 4), -0.1 + 0.16 * (k // 4), 1.02), 0.012, 0.01, 6)
                quad('screen', (-0.9, 0.2, 0.945), (-0.6, 0.2, 0.945), (-0.6, 0.38, 0.945), (-0.9, 0.38, 0.945))
            lay('ink_w', text('TIDELINE SOUNDS', 0.0, 0.38, 0.13, 0.5), (0.0, 0.355, 0.0), (-1, 0, 0), (0, 0, 1), 0.003)
            SPOT('dj', (0.0, -0.9, 0.0), (0, 1), (0.0, 0.0, 1.0))
        for s in (4.4, 8.9):
            with at(s, -31.0, z + 0.22, 0.0):
                for k in range(3):
                    a = TAU * k / 3 + 0.5
                    beam('steel_d', (0, 0, 0.9), (0.4 * math.cos(a), 0.4 * math.sin(a), 0.0), 0.025, 0.025)
                tube('steel_d', (0, 0, 0.5), (0, 0, 1.25), 0.02, 0.02, 6)
                cbox('p_black', (-0.22, -0.2, 1.25), (0.22, 0.2, 2.0), 0.025, along=(0, 0, 1))
                with at(0.0, 0.201, 1.52, 0.0):
                    XF.append(XF[-1] @ Matrix.Rotation(math.radians(-90), 4, 'X'))
                    lathe('p_grey', (0, 0, 0), [(0.16, 0.0), (0.15, 0.01), (0.05, -0.05), (0.0, -0.03)], 14, False, False)
                    lathe('p_grey', (0, -0.3, 0), [(0.06, 0.0), (0.05, 0.008), (0.0, -0.01)], 10, False, False)
                    XF.pop()
                BOX((-0.25, -0.25, 0.0), (0.25, 0.25, 2.0))
        SOUND.append(tuple(W((6.6, -31.5, z + 1.6))))
        # BEAN BAGS and a low table in the south-east corner, on a woven rug
        cbox('f_sand', (15.4, -34.2, z), (20.2, -30.6, z + 0.012), 0.004)
        for (bx, by, col) in ((16.2, -33.4, 'f_teal'), (17.6, -33.7, 'f_orange'), (19.2, -33.2, 'f_navy'), (19.4, -31.4, 'f_teal')):
            blob(col, (bx, by, z + 0.2), 0.48, 0.48, 0.34, R.randrange(999), 12, 7, 0.16, bottom=-0.6)
            BOX((bx - 0.4, by - 0.4, z), (bx + 0.4, by + 0.4, z + 0.4))
        with at(17.8, -32.2, z, 0.0):
            cbox(OAK, (-0.5, -0.3, 0.26), (0.5, 0.3, 0.3), 0.01)
            for (lx, ly) in ((-0.42, -0.22), (0.42, -0.22), (-0.42, 0.22), (0.42, 0.22)): cbox(OAK, (lx - 0.025, ly - 0.025, 0.0), (lx + 0.025, ly + 0.025, 0.26), 0.005, along=(0, 0, 1))
            with zone('d30_deck'):
                lantern((0.0, 0.0, 0.3), 0.26); glass((0.3, 0.1, 0.3), 2); glass((-0.28, -0.1, 0.3), 1)
            LIGHT((0.0, 0.0, 0.5), 3)
            BOX((-0.5, -0.3, 0.0), (0.5, 0.3, 0.3))
        # PLANTERS: timber tubs at the corners and by the steps (the game grows palms in them)
        for (px, py) in ((DX0 + 0.6, DY1 - 0.6), (DX1 - 0.6, DY1 - 0.6), (DX1 - 0.6, DY0 + 0.6), (DX1 - 0.6, -20.2), (DX1 - 0.6, -23.9), (10.3, DY1 - 0.6), (13.7, DY1 - 0.6), (DX0 + 0.6, -29.4)):
            with at(px, py, z, 0.0):
                for i in range(10):
                    a = TAU * i / 10
                    with at(0.3 * math.cos(a), 0.3 * math.sin(a), 0.0, math.degrees(a)): cbox(WOOD, (-0.015, -0.092, 0.0), (0.015, 0.092, 0.55), 0.005, along=(0, 0, 1))
                for hz in (0.1, 0.45): lathe('steel_d', (0, 0, hz), [(0.318, 0.0), (0.318, 0.03)], 10, False, False)
                lathe('soil', (0, 0, 0), [(0.0, 0.5), (0.29, 0.5)], 10, False, False)
                BOX((-0.32, -0.32, 0.0), (0.32, 0.32, 0.55))
            p = W((px, py, z + 0.5))
            PLANTS.append('pot palm %.3f %.3f %.3f 0.29 out' % (p.x, p.z, -p.y))
        # STRING LIGHTS: poles round the deck, lines of bulbs between them and to the roof
        poles = [(DX0 + 0.2, DY1 - 0.2), (12.0, DY1 - 0.2), (DX1 - 0.2, DY1 - 0.2), (DX1 - 0.2, -22.0 + 5.2), (DX1 - 0.2, -22.0 - 5.2), (DX1 - 0.2, DY0 + 0.2), (12.0, DY0 + 0.2), (DX0 + 0.2, DY0 + 0.2)]
        PH = 3.4
        for (px, py) in poles:
            tube(DARK, (px, py, z), (px, py, z + PH), 0.05, 0.04, 8)
            BOX((px - 0.05, py - 0.05, z), (px + 0.05, py + 0.05, z + PH))
        eave_pts = [(BAR_X1 + 1.2, BAR_Y1 + 1.0, z + 2.6), (BAR_X1 + 1.2, -22.0, z + 2.6), (BAR_X1 + 1.2, BAR_Y0 - 1.0, z + 2.6)]
        runs = [(poles[i], poles[i + 1]) for i in range(len(poles) - 1)]
        lines = [((a[0], a[1], z + PH - 0.05), (b[0], b[1], z + PH - 0.05)) for a, b in runs]
        lines += [(eave_pts[0], (poles[1][0], poles[1][1], z + PH - 0.05)), (eave_pts[0], (poles[2][0], poles[2][1], z + PH - 0.05)), (eave_pts[1], (poles[3][0], poles[3][1], z + PH - 0.05)),
                  (eave_pts[1], (poles[4][0], poles[4][1], z + PH - 0.05)), (eave_pts[2], (poles[5][0], poles[5][1], z + PH - 0.05)), (eave_pts[2], (poles[6][0], poles[6][1], z + PH - 0.05))]
        for (a, b) in lines:
            L = (Vector(b) - Vector(a)).length
            n = max(4, int(L / 0.55))
            pts = sag(a, b, 0.045 * L, n)
            rope('p_black', pts, 0.005, 4)
            for p in pts[1:-1]:
                tube('p_black', p, p - Vector((0, 0, 0.03)), 0.009, 0.009, 5)
                ball('bulb', p - Vector((0, 0, 0.055)), 0.021, 6, 4, 1.25)       # (a 4 cm golf-ball lamp: small and crisp at night - 6.4 cm bulbs burnt out to white blobs)
        # real lamps where the bulbs hang thickest (the light list), 30 cm under the lines
        for (lx, ly) in ((16.0, -14.5), (16.0, -22.0), (16.0, -29.5), (19.6, -18.0), (19.6, -26.0), (8.0, -13.2), (7.0, -32.0), (12.4, -33.0)): LIGHT((lx, ly, z + 2.75), 2)


# ------------------------------------------------------------------------------------------------ on the sand
def tower(x, y):
    """The lifeguard's tower: a white timber hut on four legs with a porch to the sea, steps behind, a flag."""
    with zone('tower'):
        with at(x, y, ground(x), 0.0):
            H = 2.5
            g0 = lambda dx: ground(x + dx) - ground(x)
            for (lx, ly) in ((-1.3, -1.3), (1.3, -1.3), (-1.3, 1.3), (1.3, 1.3)):
                beam('p_white', (lx * 1.25, ly * 1.25, g0(lx * 1.25) - 0.5), (lx, ly, H), 0.12, 0.12)
                BOX((lx * 1.15 - 0.1, ly * 1.15 - 0.1, -0.3), (lx * 1.15 + 0.1, ly * 1.15 + 0.1, H))
            for (a, b) in (((-1.6, -1.6), (-1.32, 1.32)), ((-1.6, 1.6), (-1.32, -1.32)), ((1.6, -1.6), (1.32, 1.32)), ((1.6, 1.6), (1.32, -1.32)),
                           ((-1.6, -1.6), (1.32, -1.32)), ((1.6, -1.6), (-1.32, -1.32)), ((-1.6, 1.6), (1.32, 1.32)), ((1.6, 1.6), (-1.32, 1.32))):
                beam('p_white', (a[0], a[1], 0.15), (b[0], b[1], H - 0.25), 0.04, 0.09)
            for s in (-1.3, 1.3): beam('p_white', (-1.7, s, H - 0.09), (2.5, s, H - 0.09), 0.08, 0.18)
            # the platform: boards, a porch on the sea side
            for i in range(int(4.2 / 0.15)):
                cbox(WOOD, (-1.7 + 0.15 * i + 0.004, -1.7, H), (-1.7 + 0.15 * i + 0.146, 1.7, H + 0.04), 0.005, along=(0, 1, 0))
            BOX((-1.7, -1.7, H - 0.2), (2.5, 1.7, H + 0.04))
            # the hut on its north part (a walk past it on the south side): boarded walls to the sill, open
            # above to the sea and the sides, a boarded back, a mono-pitch roof over hut and walk
            hx0, hx1, hy0, hy1 = -1.5, 0.7, -0.45, 1.5
            for i in range(int((hx1 - hx0) / 0.14)):
                for s in (hy0, hy1):
                    cbox('p_white', (hx0 + 0.14 * i + 0.003, s - 0.015, H + 0.04), (hx0 + 0.14 * i + 0.137, s + 0.015, H + 1.0), 0.004, along=(0, 0, 1))
            for i in range(int((hy1 - hy0) / 0.14)):
                yy = hy0 + 0.14 * i
                cbox('p_white', (hx0 - 0.015, yy + 0.003, H + 0.04), (hx0 + 0.015, yy + 0.137, H + 2.1), 0.004, along=(0, 0, 1))
                if not (0.1 < yy < 0.9): cbox('p_white', (hx1 - 0.015, yy + 0.003, H + 0.04), (hx1 + 0.015, yy + 0.137, H + 1.0), 0.004, along=(0, 0, 1))
            for (cxp, cyp) in ((hx0, hy0), (hx0, hy1), (hx1, hy0), (hx1, hy1), (hx0, -1.62), (hx1 + 0.85, -1.62), (hx1 + 0.85, hy1)):
                cbox('p_white', (cxp - 0.05, cyp - 0.05, H + 0.04), (cxp + 0.05, cyp + 0.05, H + 2.12 + 0.2 * (cxp - hx0) - 0.02), 0.008, along=(0, 0, 1))
            for s in (hy0, hy1): beam('p_white', (hx0, s, H + 1.0), (hx1, s, H + 1.0), 0.07, 0.05)
            beam('p_white', (hx1, hy0, H + 1.0), (hx1, 0.1, H + 1.0), 0.07, 0.05); beam('p_white', (hx1, 0.9, H + 1.0), (hx1, hy1, H + 1.0), 0.07, 0.05)
            rx0, rx1, ry0, ry1 = hx0 - 0.35, hx1 + 1.2, -1.95, hy1 + 0.35
            rz = lambda xx: H + 2.12 + 0.2 * (xx - hx0)
            quad2('p_red', (rx0, ry0, rz(rx0) + 0.05), (rx1, ry0, rz(rx1) + 0.05), (rx1, ry1, rz(rx1) + 0.05), (rx0, ry1, rz(rx0) + 0.05))
            for s in (ry0, ry1): beam('p_white', (rx0, s, rz(rx0)), (rx1, s, rz(rx1)), 0.03, 0.1)
            for xx in (rx0, rx1): beam('p_white', (xx, ry0, rz(xx)), (xx, ry1, rz(xx)), 0.03, 0.1)
            for k in range(1, 5):
                xx = rx0 + (rx1 - rx0) * k / 5
                beam('p_white', (xx, ry0, rz(xx) - 0.02), (xx, ry1, rz(xx) - 0.02), 0.04, 0.07)
            BOX((hx0 - 0.03, hy0, H), (hx0 + 0.03, hy1, H + 2.1)); BOX((hx0, hy0 - 0.03, H), (hx1, hy0 + 0.03, H + 1.0)); BOX((hx0, hy1 - 0.03, H), (hx1, hy1 + 0.03, H + 1.0))
            BOX((hx1 - 0.03, hy0, H), (hx1 + 0.03, 0.1, H + 1.0)); BOX((hx1 - 0.03, 0.9, H), (hx1 + 0.03, hy1, H + 1.0))
            # the rail round the platform (open at the steps' head), a rescue can and a ring, the word front and back
            for (px, py) in ((2.4, -1.6), (2.4, 1.6), (2.4, 0.0), (0.9, 1.6), (0.4, -1.6), (-1.6, 1.6)): cbox('p_white', (px - 0.04, py - 0.04, H + 0.04), (px + 0.04, py + 0.04, H + 1.0), 0.006, along=(0, 0, 1))
            for zz in (0.55, 1.0):
                beam('p_white', (2.4, -1.6, H + zz), (2.4, 1.6, H + zz), 0.06, 0.04); beam('p_white', (-1.5, -1.6, H + zz), (2.4, -1.6, H + zz), 0.06, 0.04); beam('p_white', (-1.6, 1.6, H + zz), (2.4, 1.6, H + zz), 0.06, 0.04)
            BOX((2.36, -1.6, H), (2.44, 1.6, H + 1.0)); BOX((-1.5, -1.64, H), (2.4, -1.56, H + 1.0)); BOX((-1.6, 1.56, H), (2.4, 1.64, H + 1.0))
            with zone('d40_tower'):
                with at(hx1 + 0.03, 1.2, H + 0.55, 0.0):
                    XF.append(XF[-1] @ Matrix.Rotation(math.radians(90), 4, 'Y'))
                    lathe('p_orange', (0, 0, 0), [(0.2, -0.03), (0.23, 0.0), (0.2, 0.03)], 16, False, False); lathe('p_white', (0, 0, 0), [(0.2, 0.03), (0.16, 0.0), (0.2, -0.03)], 16, False, False)
                    XF.pop()
                cbox('p_red', (hx1 + 0.03, -0.35, H + 0.25), (hx1 + 0.13, -0.07, H + 0.9), 0.04, along=(0, 0, 1))
                lay('p_red', text('LIFEGUARD', 0.0, 0.0, 0.2, 0.5), (2.445, 0.0, H + 0.68), (0, 1, 0), (0, 0, 1), 0.0)
                lay('p_red', text('LIFEGUARD', 0.0, 0.0, 0.2, 0.5), (hx0 - 0.02, 0.5, H + 1.3), (0, -1, 0), (0, 0, 1), 0.0)
            with at(1.55, 0.6, H + 0.04, 0.0): chair('p_white')
            # the steps behind (west): one straight flight up to the walk past the hut
            n = 14
            for k in range(1, n):
                zt = H + 0.04 - (H + 0.04 - g0(-1.7 - 0.3 * n)) * k / n
                cbox(WOOD, (-1.7 - 0.3 * k, -1.6, zt - 0.04), (-1.7 - 0.3 * (k - 1), -0.6, zt), 0.006, along=(0, 1, 0))
                BOX((-1.7 - 0.3 * k, -1.6, zt - 0.5), (-1.7 - 0.3 * (k - 1), -0.6, zt))
            for s in (-1.6, -0.6):
                beam('p_white', (-1.7, s, H - 0.14), (-1.7 - 0.3 * (n - 1), s, g0(-1.7 - 0.3 * n) + 0.0), 0.05, 0.2)
                beam('p_white', (-1.7, s, H + 1.0), (-1.7 - 0.3 * (n - 1), s, g0(-1.7 - 0.3 * n) + 0.95), 0.07, 0.04)
                cbox('p_white', (-1.7 - 0.3 * (n - 1) - 0.04, s - 0.04, g0(-6.0) - 0.4), (-1.7 - 0.3 * (n - 1) + 0.04, s + 0.04, g0(-1.7 - 0.3 * n) + 0.97), 0.006, along=(0, 0, 1))
                cbox('p_white', (-1.74, s - 0.04, H + 0.04), (-1.66, s + 0.04, H + 1.02), 0.006, along=(0, 0, 1))
            # the flag: a pole at the roof's corner, a red and yellow flag that moves in the wind
            fx, fy = rx1 - 0.1, ry0 + 0.1
            tube('p_white', (fx, fy, rz(fx)), (fx, fy, H + 5.2), 0.025, 0.018, 8)
            fl = [[(fx + 0.02, fy - 1.3 * i / 8, H + 5.15 - 0.75 * j / 4 - 0.1 * (i / 8) ** 2 + 0.04 * math.sin(i * 0.9)) for i in range(9)] for j in range(5)]
            sheet('sway_p_red', [fl[0], fl[1], fl[2]], sway=lambda j, i: (0.2 * i, 0.3 * j))
            sheet('sway_p_yellow', [fl[2], fl[3], fl[4]], sway=lambda j, i: (0.2 * i, 0.3 * (j + 2)))
            # the lifeguard's place on the porch; the way up
            SPOT('lifeguard', (1.75, -0.6, H + 0.04), (1, 0), (40.0, 0.0, -2.0))
            NODE('lg_top', (-1.2, -1.1, H + 0.04)); NODE('lg_porch', (1.3, -1.1, H + 0.04), 'lg_top')
            NODE('lg_foot', (-1.7 - 0.3 * n - 0.6, -1.1, g0(-1.7 - 0.3 * n - 0.6)), 'lg_top')


def volleyball(cx, cy):
    """The court: 8 x 16 m of blue webbing lines pegged on the sand, the net across its middle."""
    with zone('court'):
        zc = lambda x: ground(x) + 0.012
        hw, hl = 4.0, 8.0
        for s in (-hl, hl): quad('f_blue', (cx - hw, cy + s - 0.025, zc(cx - hw)), (cx + hw, cy + s - 0.025, zc(cx + hw)), (cx + hw, cy + s + 0.025, zc(cx + hw)), (cx - hw, cy + s + 0.025, zc(cx - hw)))
        for s in (-hw, hw): quad('f_blue', (cx + s - 0.025, cy - hl, zc(cx + s)), (cx + s + 0.025, cy - hl, zc(cx + s)), (cx + s + 0.025, cy + hl, zc(cx + s)), (cx + s - 0.025, cy + hl, zc(cx + s)))
        for (px, py) in ((-hw, -hl), (hw, -hl), (-hw, hl), (hw, hl)): lathe('p_yellow', (cx + px, cy + py, zc(cx + px)), [(0.05, 0.0), (0.05, 0.01)], 8)
        # the posts (padded), the net: bands top and bottom, a mesh of cord
        for s in (-1.0, 1.0):
            px = cx + s * (hw + 0.7)
            tube(WOOD, (px, cy, ground(px) - 0.6), (px, cy, ground(px) + 2.55), 0.05, 0.045, 10)
            tube('f_blue', (px, cy, ground(px) + 0.05), (px, cy, ground(px) + 1.7), 0.075, 0.075, 10)
            BOX((px - 0.08, cy - 0.08, ground(px)), (px + 0.08, cy + 0.08, ground(px) + 2.55))
            rope('rope', [(px, cy, ground(px) + 2.5), (px + s * 1.6, cy + 1.2, ground(px + s * 1.6))], 0.007, 4); rope('rope', [(px, cy, ground(px) + 2.5), (px + s * 1.6, cy - 1.2, ground(px + s * 1.6))], 0.007, 4)
        x0, x1 = cx - hw - 0.62, cx + hw + 0.62
        zt = ground(cx) + 2.43; zb = zt - 1.0
        quad2('p_white', (x0, cy, zt - 0.06), (x1, cy, zt - 0.06), (x1, cy, zt), (x0, cy, zt)); quad2('p_white', (x0, cy, zb), (x1, cy, zb), (x1, cy, zb + 0.05), (x0, cy, zb + 0.05))
        with zone('d60_court'):
            n = int((x1 - x0) / 0.1)
            for i in range(1, n):
                x = x0 + (x1 - x0) * i / n
                quad2('net', (x - 0.004, cy, zb + 0.05), (x + 0.004, cy, zb + 0.05), (x + 0.004, cy, zt - 0.06), (x - 0.004, cy, zt - 0.06))
            for j in range(1, 9):
                zz = zb + 0.05 + (0.89) * j / 9
                quad2('net', (x0, cy, zz - 0.004), (x1, cy, zz - 0.004), (x1, cy, zz + 0.004), (x0, cy, zz + 0.004))
        BOX((x0, cy - 0.03, zb), (x1, cy + 0.03, zt))
        beach_ball((cx + 1.2, cy - 3.0, ground(cx + 1.2) + 0.11), 0.11)
        # who plays warms up on the court; who watches stands by the side line
        for (dx, dy) in ((-1.8, -4.5), (1.8, -3.2), (-1.5, 3.4), (1.9, 5.0)): SPOT('warmup', (cx + dx, cy + dy, ground(cx + dx)), (0, -1 if dy > 0 else 1))
        for (dx, dy) in ((-5.6, -1.0), (-6.2, 0.0), (-5.5, 1.1)): SPOT('group', (cx + dx, cy + dy, ground(cx + dx)), (1, 0))
        NODE('court', (cx - 5.0, cy - 3.5, ground(cx - 5.0)))
        NODE('court_s', (cx, cy - 4.0, ground(cx)), 'court'); NODE('court_n', (cx, cy + 4.0, ground(cx)), 'court')


def cabins(x0, y0):
    """Four changing cabins in a row (doors to the south), striped; two showers on a plank pad beside them."""
    with zone('cabins'):
        cols = ('p_teal', 'p_cream', 'p_coral', 'p_cream')
        for k in range(4):
            with at(x0 + 1.5 * k, y0, ground(x0 + 1.5 * k) - 0.05, 0.0):
                c = cols[k]
                w, d, h = 1.4, 1.4, 2.15
                cbox(DARK, (0, 0, -0.3), (w, d, 0.12), 0.01)
                for i in range(10):
                    xx = w * i / 10
                    g = c if i % 2 == 0 else 'p_white'
                    cbox(g, (xx + 0.003, d - 0.03, 0.12), (xx + w / 10 - 0.003, d, h), 0.004, along=(0, 0, 1))                # back
                    if 2 <= i <= 7: cbox(g, (xx + 0.003, 0.0, 0.2), (xx + w / 10 - 0.003, 0.025, h - 0.25), 0.004, along=(0, 0, 1))     # the door
                    else: cbox(g, (xx + 0.003, 0.0, 0.12), (xx + w / 10 - 0.003, 0.03, h), 0.004, along=(0, 0, 1))
                    yy = d * i / 10
                    cbox(g, (0.0, yy + 0.003, 0.12), (0.03, yy + d / 10 - 0.003, h), 0.004, along=(0, 0, 1)); cbox(g, (w - 0.03, yy + 0.003, 0.12), (w, yy + d / 10 - 0.003, h), 0.004, along=(0, 0, 1))
                box('p_white', (0.25, -0.006, h - 0.25), (1.15, 0.03, h))
                tube('chrome', (1.05, -0.03, 1.0), (1.05, -0.03, 1.12), 0.012, 0.012, 6)
                # a pitched roof with a finial
                quad2(c, (-0.1, -0.1, h), (w + 0.1, -0.1, h), (w + 0.1, d / 2, h + 0.5), (-0.1, d / 2, h + 0.5)); quad2(c, (-0.1, d + 0.1, h), (-0.1, d / 2, h + 0.5), (w + 0.1, d / 2, h + 0.5), (w + 0.1, d + 0.1, h))
                tri2('p_white', (0, 0, h), (0, d, h), (0, d / 2, h + 0.46)); tri2('p_white', (w, d, h), (w, 0, h), (w, d / 2, h + 0.46))
                lathe('p_white', (w / 2, d / 2, h + 0.5), [(0.03, 0.0), (0.05, 0.06), (0.0, 0.16)], 8)
                with zone('d40_cabins'): lay('p_black', text(str(k + 1), 0.0, 0.0, 0.14, 0.5), (w / 2, -0.008, h - 0.2), (1, 0, 0), (0, 0, 1), 0.0)
                BOX((0, 0, 0), (w, d, h))
        sx = x0 + 7.2
        with at(sx, y0 + 0.2, ground(sx), 0.0):
            for i in range(14): cbox(WOOD, (0.14 * i, 0.0, 0.03), (0.14 * i + 0.125, 1.6, 0.07), 0.005, along=(0, 1, 0))
            BOX((0, 0, -0.3), (1.96, 1.6, 0.07))
            for px in (0.5, 1.45):
                cbox(WOOD, (px - 0.06, 1.3, 0.0), (px + 0.06, 1.42, 2.3), 0.01, along=(0, 0, 1))
                tube('chrome', (px, 1.3, 2.15), (px, 0.95, 2.2), 0.012, 0.012, 6); lathe('chrome', (px, 0.95, 2.1), [(0.02, 0.1), (0.06, 0.02), (0.06, 0.0)], 10)
                tube('chrome', (px, 1.29, 1.1), (px, 1.24, 1.1), 0.03, 0.03, 8)
                BOX((px - 0.06, 1.3, 0.0), (px + 0.06, 1.42, 2.3))


def beach_sign(x, y, turn):
    with zone('cabins'):
        with at(x, y, ground(x), turn):
            for s in (-0.8, 0.8): cbox(DARK, (s - 0.05, -0.05, -0.6), (s + 0.05, 0.05, 2.3), 0.01, along=(0, 0, 1))
            for k in range(5): cbox(WOOD, (-0.95, -0.075, 1.05 + 0.235 * k), (0.95, -0.05, 1.05 + 0.235 * k + 0.225), 0.008)
            with zone('d40_cabins'):
                lay('ink_w', text('SHORESIDE BEACH', 0.0, 2.0, 0.15, 0.5), (0, -0.077, 0), (1, 0, 0), (0, 0, 1), 0.0)
                for i, s in enumerate(('Lifeguard on duty 9 - 19', 'Red and yellow flag: bathe here', 'No glass on the sand', 'Dogs on a lead', 'Take your litter home')):
                    lay('ink_w', text(s, -0.82, 1.78 - 0.15 * i, 0.07), (0, -0.077, 0), (1, 0, 0), (0, 0, 1), 0.0)
                lay('ink_y', text('The Tideline bar: this way', -0.82, 1.1, 0.06), (0, -0.077, 0), (1, 0, 0), (0, 0, 1), 0.0)
            BOX((-0.95, -0.08, 0.0), (0.95, 0.05, 2.3))


def surf_rack(x, y, turn):
    with zone('cabins'):
        with at(x, y, ground(x), turn):
            for s in (-1.6, 1.6):
                for d in (-0.35, 0.35): cbox(WOOD, (s - 0.04, d - 0.04, -0.4), (s + 0.04, d + 0.04, 1.5), 0.008, along=(0, 0, 1))
                beam(WOOD, (s, -0.35, 1.4), (s, 0.35, 1.4), 0.06, 0.06)
            for zz in (0.25, 1.3): beam(WOOD, (-1.6, 0.35, zz), (1.6, 0.35, zz), 0.05, 0.07)
            beam(WOOD, (-1.6, -0.35, 0.12), (1.6, -0.35, 0.12), 0.05, 0.07)
            cols = (('p_white', 'p_teal'), ('p_yellow', 'p_white'), ('p_coral', 'p_white'), ('p_white', 'p_navy'), ('p_cream', 'p_coral'))
            for k in range(5):
                bx = -1.25 + 0.62 * k
                surfboard(bx, cols[k], 1.9 + 0.12 * (k % 3))
            BOX((-1.7, -0.4, 0.0), (1.7, 0.4, 1.5))


def surfboard(bx, cols, L):
    """A board standing in the rack, leaning back on its top rail: nose up."""
    n, m = 12, 6
    lean = math.radians(14)
    def P(t, s):          # t 0 tail .. 1 nose; s -1 .. 1 across
        w = 0.26 * (math.sin(math.pi * (0.08 + 0.92 * t) ** 0.8) ** 0.6) * (1.0 - 0.25 * t)
        zz = t * L; th = 0.03 * (1.0 - s * s) ** 0.5
        rocker = 0.06 * t * t
        y0 = -0.3 + zz * math.sin(lean) + rocker
        return (bx + s * w, y0, 0.14 + zz * math.cos(lean)), th
    for face in (1, -1):
        pts = []
        for j in range(n + 1):
            row = []
            for i in range(m + 1):
                p, th = P(j / n, -1.0 + 2.0 * i / m)
                row.append((p[0], p[1] + face * th, p[2]))
            pts.append(row)
        for i in range(m):
            g = cols[1] if i in (2, 3) and face > 0 else cols[0]
            strip = [[r[i], r[i + 1]] for r in pts]
            if face > 0: strip = [list(reversed(r)) for r in strip]
            sheet(g, strip)
    tri('p_black', (bx, -0.3 - 0.03, 0.2), (bx, -0.3 - 0.16, 0.16), (bx, -0.3 - 0.03, 0.36)); tri('p_black', (bx, -0.3 - 0.03, 0.36), (bx, -0.3 - 0.16, 0.16), (bx, -0.3 - 0.03, 0.2))


def hull(g_out, g_in, L, B, D, n=14, m=6, pointed_stern=False, sheer=0.12):
    """A small boat's shell, bow at +X: outside and inside skins, a gunwale. Origin: under its keel amidships."""
    def P(t, s):       # t 0 stern .. 1 bow; s 0 keel .. 1 gunwale
        x = -L / 2 + L * t
        tb = max(0.0, (t - 0.55) / 0.45); ts = max(0.0, (0.3 - t) / 0.3) if pointed_stern else max(0.0, (0.12 - t) / 0.12) * 0.25
        half = B / 2 * (1.0 - tb ** 2.2) * (1.0 - ts ** 2.2)
        y = half * math.sin(0.5 * math.pi * s) ** 0.8
        z = D * (1.0 - math.cos(0.5 * math.pi * s)) ** 1.0 * 1.0 + sheer * (2.0 * t - 1.0) ** 2 * s + 0.1 * tb ** 2 * (1 - s) + (0.1 * ts ** 2 * (1 - s) if pointed_stern else 0.0)
        return Vector((x, y, z))
    for side in (1, -1):
        pts = [[Vector((P(j / n, i / m).x, side * P(j / n, i / m).y, P(j / n, i / m).z)) for i in range(m + 1)] for j in range(n + 1)]
        if side > 0: sheet(g_out, pts, two_sided=False)
        else: sheet(g_out, [list(reversed(r)) for r in pts], two_sided=False)
        ins = [[p + Vector((0, 0, 0.012)) - Vector((0, side * 0.012, 0)) for p in r] for r in pts]
        if side > 0: sheet(g_in, [list(reversed(r)) for r in ins], two_sided=False)
        else: sheet(g_in, ins, two_sided=False)
        gun = [r[m] for r in pts]
        for a, b in zip(gun[:-1], gun[1:]): beam(g_in if g_in.startswith('wood') else g_out, a + Vector((0, 0, 0.012)), b + Vector((0, 0, 0.012)), 0.035, 0.03, 0.004)
    if not pointed_stern:
        a = [P(0.0, i / m) for i in range(m + 1)]
        for i in range(m):
            p0, p1 = a[i], a[i + 1]
            quad2(g_out, (p0.x, -p0.y, p0.z), (p0.x, p0.y, p0.z), (p1.x, p1.y, p1.z), (p1.x, -p1.y, p1.z))
    return P


def rowboat(x, y, turn, col):
    with zone('boats'):
        with at(x, y, ground(x) - 0.03, turn):
            XF.append(XF[-1] @ Matrix.Rotation(math.radians(9), 4, 'X'))
            P = hull(col, 'wood_o', 3.6, 1.4, 0.5)
            for t in (0.25, 0.52, 0.8):
                p = P(t, 0.72)
                cbox('wood_o', (p.x - 0.11, -p.y, p.z - 0.02), (p.x + 0.11, p.y, p.z + 0.008), 0.006, along=(0, 1, 0))
            for s in (1, -1):
                p = P(0.5, 1.0)
                beam(WOOD, (p.x - 0.9, s * (p.y - 0.1), 0.34), (p.x + 1.4, s * (p.y - 0.25), 0.3), 0.04, 0.04, 0.012)
                cbox(WOOD, (p.x + 1.4, s * (p.y - 0.25) - 0.07, 0.29), (p.x + 1.95, s * (p.y - 0.25) + 0.07, 0.31), 0.006)
            XF.pop()
            rope('rope', sag((1.8, 0.0, 0.5), (3.6, 0.6, 0.02), 0.25, 8), 0.012, 5)
            tube(DARK, (3.6, 0.6, -0.5), (3.6, 0.6, 0.35), 0.05, 0.04, 8)
            BOX((-1.7, -0.6, 0.0), (1.7, 0.6, 0.5))


def kayak(x, y, turn, col):
    with zone('boats'):
        with at(x, y, ground(x) - 0.02, turn):
            XF.append(XF[-1] @ Matrix.Rotation(math.radians(R.uniform(-14, 14)), 4, 'X'))
            P = hull(col, col, 3.9, 0.64, 0.26, 16, 5, True, 0.06)
            # the deck: closed fore and aft of the cockpit
            for (t0, t1) in ((0.0, 0.36), (0.62, 1.0)):
                rows = []
                for j in range(7):
                    t = t0 + (t1 - t0) * j / 6
                    p = P(t, 1.0)
                    rows.append([(p.x, p.y, p.z + 0.012), (p.x, 0.0, p.z + 0.012 + 0.05 * min(1.0, p.y / 0.3)), (p.x, -p.y, p.z + 0.012)])
                sheet(col, rows, two_sided=False)
            lathe('p_black', (-0.1, 0, 0.275), [(0.27, 0.0), (0.29, 0.012), (0.27, 0.024)], 14, False, False)
            XF.pop()
            # its paddle across it
            tube('p_black', (-0.9, -0.5, 0.33), (1.1, 0.45, 0.31), 0.014, 0.014, 6)
            for (px, py) in ((-0.9, -0.5), (1.1, 0.45)): cbox('p_yellow', (px - 0.2, py - 0.08, 0.3), (px + 0.2, py + 0.08, 0.32), 0.008)
            BOX((-1.8, -0.35, 0.0), (1.8, 0.35, 0.3))


def pier(y0):
    """A timber pier on piles, from the back of the wet sand 60 m out: planks across, a rail, a wider head
    with a bench, a ladder and two lamps."""
    with zone('pier'):
        x0, x1, w = 22.5, 82.0, 2.4
        zt = ground(x0) + 0.06
        planks(x0, y0 - w / 2, x1, y0 + w / 2, lambda x, y: zt)
        for s in (-w / 2 + 0.2, w / 2 - 0.2): box(DARK, (x0, y0 + s - 0.06, zt - 0.26), (x1 + 4.4, y0 + s + 0.06, zt - 0.04), along=(1, 0, 0))
        k = 0
        x = x0 + 2.0
        while x < x1 + 4.0:
            for s in (-w / 2 + 0.2, w / 2 - 0.2):
                tube(DARK, (x, y0 + s, ground(x) - 1.2), (x, y0 + s, zt + (1.05 if x < x1 else -0.04)), 0.11, 0.1, 10)
                if ground(x) < SEA: lathe('weed', (x, y0 + s, SEA - 0.45), [(0.115, 0.0), (0.125, 0.3), (0.118, 0.75)], 10, False, False)        # (the tide's green band)
                BOX((x - 0.11, y0 + s - 0.11, ground(x) - 0.5), (x + 0.11, y0 + s + 0.11, zt + (1.05 if x < x1 else 0.0)))
            beam(DARK, (x, y0 - w / 2 + 0.2, zt - 0.34), (x, y0 + w / 2 - 0.2, zt - 0.34), 0.08, 0.16)
            if zt - ground(x) > 1.6: beam(DARK, (x, y0 - w / 2 + 0.2, zt - 0.5), (x, y0 + w / 2 - 0.2, max(ground(x) + 0.3, zt - 2.6)), 0.05, 0.12)
            if x < x1 - 3.0 and k % 1 == 0:
                for s in (-w / 2 + 0.2, w / 2 - 0.2):
                    beam(WOOD, (x, y0 + s, zt + 1.05), (x + 3.5, y0 + s, zt + 1.05), 0.1, 0.045)
                    for zz in (0.4, 0.75): rope('rope', sag((x, y0 + s, zt + zz), (x + 3.5, y0 + s, zt + zz), 0.07, 6), 0.012, 5)
            x += 3.5; k += 1
        for i in range(17):
            xx = x0 + 3.5 * i
            BOX((xx, y0 - w / 2, zt - 0.3), (min(xx + 3.5, x1), y0 + w / 2, zt))
        for s in (-w / 2 + 0.2, w / 2 - 0.2): BOX((x0 + 2.0, y0 + s - 0.05, zt), (x1 - 1.5, y0 + s + 0.05, zt + 1.05))
        # the head: 4.4 x 6 m
        hx0, hx1, hw = x1, x1 + 4.4, 3.0
        planks(hx0, y0 - hw, hx1, y0 + hw, lambda x, y: zt)
        BOX((hx0, y0 - hw, zt - 0.3), (hx1, y0 + hw, zt))
        for (px, py) in ((hx0 + 0.15, -hw + 0.15), (hx1 - 0.15, -hw + 0.15), (hx0 + 0.15, hw - 0.15), (hx1 - 0.15, hw - 0.15), (hx1 - 0.15, 0.0)):
            tube(DARK, (px, y0 + py, ground(px) - 1.2), (px, y0 + py, zt + 1.05), 0.12, 0.1, 10)
            if True: lathe('weed', (px, y0 + py, SEA - 0.45), [(0.125, 0.0), (0.135, 0.3), (0.125, 0.75)], 10, False, False)
            BOX((px - 0.12, y0 + py - 0.12, ground(px) - 0.5), (px + 0.12, y0 + py + 0.12, zt + 1.05))
        for (a, b) in (((hx0 + 0.15, -hw + 0.15), (hx1 - 0.15, -hw + 0.15)), ((hx0 + 0.15, hw - 0.15), (hx1 - 0.15, hw - 0.15)), ((hx1 - 0.15, -hw + 0.15), (hx1 - 0.15, 0.0)), ((hx1 - 0.15, 0.0), (hx1 - 0.15, hw - 0.15)),
                       ((hx0 + 0.15, -hw + 0.15), (hx0 + 0.15, -w / 2 + 0.2)), ((hx0 + 0.15, hw - 0.15), (hx0 + 0.15, w / 2 - 0.2))):
            beam(WOOD, (a[0], y0 + a[1], zt + 1.05), (b[0], y0 + b[1], zt + 1.05), 0.1, 0.045)
            for zz in (0.4, 0.75): rope('rope', sag((a[0], y0 + a[1], zt + zz), (b[0], y0 + b[1], zt + zz), 0.06, 6), 0.012, 5)
            BOX((min(a[0], b[0]) - 0.05, y0 + min(a[1], b[1]) - 0.05, zt), (max(a[0], b[0]) + 0.05, y0 + max(a[1], b[1]) + 0.05, zt + 1.05))
        with at(hx0 + 2.0, y0 + hw - 0.75, zt, 0.0): bench(SEAT_KIND='bench', L=1.8)
        # a ladder down to the water on the south side, a life ring on a post, two lamps
        for s in (-0.25, 0.25): tube('steel', (hx0 + 2.4 + s, y0 - hw - 0.06, SEA - 1.2), (hx0 + 2.4 + s, y0 - hw - 0.06, zt + 0.9), 0.02, 0.02, 6)
        for k in range(9): tube('steel', (hx0 + 2.15, y0 - hw - 0.06, SEA - 1.0 + 0.3 * k), (hx0 + 2.65, y0 - hw - 0.06, SEA - 1.0 + 0.3 * k), 0.014, 0.014, 5)
        lamp_post(hx1 - 0.3, y0 - hw + 0.3, zt, zt + 2.8); lamp_post(x0 + 16.0, y0 + w / 2 - 0.2, zt + 1.0, zt + 2.8); lamp_post(x0 + 40.0, y0 - w / 2 + 0.2, zt + 1.0, zt + 2.8)
        with zone('d40_pier'):
            with at(hx1 - 0.22, y0 + 1.5, zt + 0.72, 0.0):
                XF.append(XF[-1] @ Matrix.Rotation(math.radians(90), 4, 'Y'))
                lathe('p_orange', (0, 0, 0), [(0.2, -0.03), (0.24, 0.0), (0.2, 0.03)], 16, False, False); lathe('p_white', (0, 0, 0), [(0.2, 0.03), (0.16, 0.0), (0.2, -0.03)], 16, False, False)
                XF.pop()
            # mooring cleats, a coil of rope
            for cxp in (x0 + 20.0, x0 + 34.0, x0 + 48.0): cbox('steel_d', (cxp - 0.12, y0 + w / 2 - 0.36, zt), (cxp + 0.12, y0 + w / 2 - 0.3, zt + 0.07), 0.01)
            for k in range(5): lathe('rope', (hx0 + 0.9, y0 - hw + 0.9, zt + 0.022 * k), [(0.2 - 0.01 * k, 0.0), (0.22 - 0.01 * k, 0.011), (0.2 - 0.01 * k, 0.022)], 12, False, False)
        NODE('p0', (x0 + 1.0, y0, zt)); NODE('p1', (x0 + 20.0, y0, zt), 'p0'); NODE('p2', (x0 + 40.0, y0, zt), 'p1'); NODE('p3', (hx0 + 1.6, y0, zt), 'p2')
        for yy in (-1.9, -0.6, 0.9): SPOT('rail', (hx1 - 0.75, y0 + yy, zt), (1, 0), (hx1 + 60.0, y0 + yy, SEA))
        SPOT('rail', (hx0 + 2.8, y0 - hw + 0.75, zt), (0, -1), (hx0 + 2.8, y0 - 60.0, SEA))
        return zt


def rocks(cx, cy, n, seed, spread=9.0):
    """A group of sea-worn boulders at an end of the bay: big ones bedded deep, small ones round them."""
    rr = random.Random(seed)
    with zone('rocks%d' % seed):
        for k in range(n):
            big = k < n // 3
            x = cx + rr.uniform(-spread, spread) * (0.6 if big else 1.0); y = cy + rr.uniform(-spread * 0.5, spread * 0.5)
            sx = rr.uniform(1.6, 3.4) if big else rr.uniform(0.5, 1.3)
            sy = sx * rr.uniform(0.7, 1.2); sz = sx * rr.uniform(0.45, 0.8)
            with at(x, y, ground(x) + sz * 0.15, rr.uniform(0, 360)):
                blob('rock', (0, 0, 0), sx, sy, sz, rr.randrange(99999), 14 if big else 9, 8 if big else 6, 0.3, bottom=-0.8)
                if big and ground(x) < SEA + 0.4: lathe('weed', (0, 0, 0), [(0.0, 0.0)], 3)
                r = 0.6 * min(sx, sy)
                BOX((-r, -r, -sz), (r, r, sz * 0.75))


def dune(x, y, rx, ry, h, seed):
    """A low dune at the bluff's foot: a heap of the sand; the game grows marram grass on it (`plant grass`)."""
    rr = random.Random(seed)
    with zone('dunes'):
        blob('sand', (x, y, ground(x) - 0.3), rx, ry, h + 0.3, seed, 20, 8, 0.12, bottom=-0.6)
        for k in range(int(rx * ry * 0.55)):
            a = rr.uniform(0, TAU); d = rr.uniform(0.0, 0.75) ** 0.7
            px, py = x + rx * d * math.cos(a), y + ry * d * math.sin(a)
            pz = ground(x) - 0.3 + (h + 0.3) * math.sqrt(max(0.0, 1.0 - d * d)) - 0.14
            p = W((px, py, pz))
            PLANTS.append('plant grass %.3f %.3f %.3f %.2f out' % (p.x, p.z, -p.y, rr.uniform(0.45, 0.8)))
        BOX((x - rx * 0.5, y - ry * 0.5, ground(x) - 1.0), (x + rx * 0.5, y + ry * 0.5, ground(x) + h * 0.7))


def sand_fence(x0, y0, x1, y1, seed):
    """A sand fence at the dunes' foot: split pales on two twisted wires, leaning, some down, sand drifted
    against it. Fine parts: within 70 m."""
    rr = random.Random(seed)
    L = math.hypot(x1 - x0, y1 - y0); n = int(L / 0.115)
    def P(s, h): 
        x = x0 + (x1 - x0) * s + 0.25 * math.sin(s * 7.0 + seed); y = y0 + (y1 - y0) * s
        return Vector((x, y, ground(x) + h))
    with zone('d70_fence%d' % seed):
        for k in range(0, int(L / 2.2) + 1):
            s = min(1.0, k * 2.2 / L); b = P(s, -0.4)
            tube(WOOD, b, b + Vector((rr.uniform(-0.05, 0.05), rr.uniform(-0.05, 0.05), 1.55)), 0.035, 0.03, 6)
        for hw in (0.3, 0.85):
            rope('steel_d', [P(i / 24.0, hw + 0.02 * math.sin(i * 1.7)) for i in range(25)], 0.004, 3)
        for i in range(n):
            if rr.random() < 0.07: continue                                   # (a pale gone)
            s = (i + 0.5) / n; b = P(s, -0.05 + 0.06 * rr.random())
            lean = Vector((rr.uniform(-0.06, 0.1), rr.uniform(-0.05, 0.05), rr.uniform(0.95, 1.12)))
            beam(WOOD if i % 4 else DARK, b, b + lean, 0.042, 0.012, 0.0)


def rope_fence(pts):
    """Low posts with a rope between them (the dunes' edge: keep off the marram grass)."""
    with zone('dunes'):
        for (x, y) in pts:
            tube(WOOD, (x, y, ground(x) - 0.4), (x, y, ground(x) + 0.75), 0.04, 0.035, 8)
        for a, b in zip(pts[:-1], pts[1:]):
            rope('rope', sag((a[0], a[1], ground(a[0]) + 0.66), (b[0], b[1], ground(b[0]) + 0.66), 0.12, 6), 0.013, 5)


# ------------------------------------------------------------------------------------------------ the whole
SOUND = []
AISLE = {}


def aisle_node(ax, y):
    key = (round(ax, 2), round(y, 2))
    if key not in AISLE:
        AISLE[key] = NODE('n%d_%d' % (int(ax * 10), int(round(y * 10)) + 2000), (ax, y, ground(ax) + 0.02))
    return AISLE[key]


def build():
    tops = stairway()
    path_lights(tops)
    neon_gate()
    boardwalk()
    deck(); bar(); lounge()
    cabins(2.2, 4.2); info_board(4.0, -3.3, 180.0); surf_rack(15.5, 5.6, 0.0)
    with zone('cabins'):
        bin_(1.6, 1.6); bin_(13.6, -3.0); bin_(23.2, 1.4)
    tower(31.0, 11.5)
    volleyball(32.0, 30.0)
    zt = pier(-68.0)

    # THE SUNBEDS: two bands of parasol sets in front of the bar and the stairs; cross lines between the
    # sets (where people walk in to sit), aisles behind, between and before the bands
    AX = (24.6, 31.2, 39.6)          # (the last: on the damp sand, clear of the swash at a high tide)
    BX = (27.6, 34.6)
    PITCH = 6.5
    cross = [1.25 - PITCH * k for k in range(10)]            # the cross lines' y
    cross = [y for y in cross]
    palettes = (('f_red', 'f_white'), ('f_blue', 'f_white'), ('f_yellow', 'f_white'), ('f_teal', 'f_sand'), ('f_orange', 'f_white'), ('f_navy', 'f_sand'), ('f_pink', 'f_white'), ('f_green', 'f_white'))
    with zone('beds'):
        k = 0
        for bi, bx in enumerate(BX):
            for ci in range(len(cross) - 1):
                cy = 0.5 * (cross[ci] + cross[ci + 1])
                if abs(cy + 22.0) < 3.0 and bi == 0: continue          # (the way from the bar's steps to the water)
                with zone('beds%d' % (ci // 3 + 3 * bi)):
                    cluster(bx, cy, palettes[k % len(palettes)], kind=1 if (ci in (3, 4) and bi == 0) else 0)
                k += 1
    for y in cross:
        names = [aisle_node(AX[0], y), NODE('x%d_%d' % (0, int(-y * 10) + 2000), (BX[0] + 0.42, y, ground(BX[0]) + 0.02)), aisle_node(AX[1], y),
                 NODE('x%d_%d' % (1, int(-y * 10) + 2000), (BX[1] + 0.42, y, ground(BX[1]) + 0.02)), aisle_node(AX[2], y)]
        for a, b in zip(names[:-1], names[1:]): LINKS.append((a, b))
    # the aisles run on: north past the tower to the court, south to the pier and beyond; the shore's walk
    for ax in AX:
        for y in (30.0, 20.0, 9.0, -68.0 + 3.0, -68.0 - 3.0, -84.0, -100.0, -116.0):
            if not (ax == AX[1] and y > 2.0): aisle_node(ax, y)       # (the tower and the court stand across the middle aisle)
    for ax in AX:
        ys = sorted([k[1] for k in AISLE if k[0] == round(ax, 2)])
        for a, b in zip(ys[:-1], ys[1:]):
            if a < -68.0 < b and ax > 30.0: continue              # (the pier stands across the two upper aisles: round its landward end... they stop there)
            LINKS.append((AISLE[(round(ax, 2), round(a, 2))], AISLE[(round(ax, 2), round(b, 2))]))
    for y in (30.0, 20.0, 9.0, -65.0, -71.0, -84.0, -100.0, -116.0):
        for a, b in zip(AX[:-1], AX[1:]):
            if y in (30.0, 20.0, 9.0): continue                   # (the tower, the court)
            LINKS.append((AISLE[(round(a, 2), round(y, 2))], AISLE[(round(b, 2), round(y, 2))]))
    LINKS.append(('bwe', aisle_node(AX[0], 1.25))); LINKS.append(('front', aisle_node(AX[0], -18.25))); LINKS.append(('front', aisle_node(AX[0], -24.75)))
    LINKS.append(('p0', aisle_node(AX[0], -65.0))); LINKS.append(('p0', aisle_node(AX[0], -71.0)))
    LINKS.append(('lg_foot', aisle_node(AX[0], 9.0))); LINKS.append(('lg_foot', aisle_node(AX[0], 20.0))); LINKS.append(('court', aisle_node(AX[0], 30.0))); LINKS.append(('court', aisle_node(AX[0], 20.0)))
    # the water's edge: where people stand in the shallows and look out, and little groups on the wet sand
    for y in (26.0, 12.0, 3.0, -8.0, -20.0, -33.0, -47.0, -58.0, -80.0, -96.0, -112.0):
        SPOT('paddle', (WATER_X + 1.0 + R.uniform(-0.5, 0.8), y + R.uniform(-1.5, 1.5), ground(WATER_X + 1.2)), (1, 0), (WATER_X + 60.0, y, SEA))
    for (gx, gy) in ((37.8, -4.0), (38.0, -41.0), (37.6, -90.0), (37.8, 14.0)):
        for (dx, dy) in ((0.0, 0.0), (0.9, 0.5), (0.2, 1.1)): SPOT('group', (gx + dx, gy + dy, ground(gx + dx)), (1, 0))
    for y in (-76.0, -95.5, -108.0, 19.5): SPOT('watch', (37.5 + R.uniform(-0.8, 0.8), y, ground(37.5)), (1, 0), (WATER_X + 60.0, y, SEA))

    # THE QUIET END (south of the pier) and the north end: towels, windbreaks, a few parasols without beds, sandcastles
    with zone('south'):
        tcols = (('f_red', 'f_white'), ('f_blue', None), ('f_yellow', 'f_orange'), ('f_teal', 'f_white'), ('f_pink', None), ('f_navy', 'f_white'), ('f_green', 'f_yellow'), ('f_orange', None))
        spots = [(28.0, -76.0), (35.0, -79.0), (28.6, -88.0), (36.0, -92.0), (27.0, -97.0), (35.0, -104.0), (28.4, -110.0), (27.5, -121.0)]
        for i, (tx, ty) in enumerate(spots):
            c = tcols[i % len(tcols)]
            towel(tx, ty, R.uniform(-25, 25), c[0], c[1])
            if i % 2 == 0: towel(tx + R.uniform(-0.2, 0.2), ty - 1.15, R.uniform(-25, 25), tcols[(i + 3) % len(tcols)][0], tcols[(i + 3) % len(tcols)][1], things=False, seat=True)
            if i % 3 == 0:
                with at(tx - 1.3, ty - 0.5, ground(tx - 1.3), 0.0): parasol(palettes[(i + 2) % len(palettes)], tilt=R.uniform(-10, 10))
            if i % 3 == 1: windbreak(tx - 1.6, ty - 0.4, 90.0 + R.uniform(-15, 15), ('f_red', 'f_white', 'f_blue', 'f_white', 'f_yellow') if i % 2 else ('f_teal', 'f_sand', 'f_orange', 'f_sand', 'f_teal'))
        sandcastle(38.0, -86.5); sandcastle(38.2, -111.0)
    with zone('north'):
        for i, (tx, ty) in enumerate(((27.0, 17.5), (35.6, 16.0), (37.0, 4.6), (26.5, 37.0))):
            c = tcols[(i + 2) % len(tcols)]
            towel(tx, ty, R.uniform(-25, 25), c[0], c[1])
            if i in (1, 3):
                with at(tx - 1.3, ty + 0.4, ground(tx - 1.3), 0.0): parasol(palettes[(i + 5) % len(palettes)], tilt=R.uniform(-10, 10))
        windbreak(35.2, 5.2, 100.0, ('f_navy', 'f_white', 'f_red', 'f_white', 'f_navy'))
        sandcastle(37.8, -13.0); sandcastle(38.0, -47.6)
        beach_ball((32.4, -8.6, ground(32.4) + 0.2)); beach_ball((25.7, -41.0, ground(25.7) + 0.2))
    # the boats, pulled up above the high-water mark by the pier; kayaks in a row
    rowboat(35.0, -61.5, 12.0, 'p_teal'); rowboat(35.4, -75.5, -8.0, 'p_coral')
    for i, c in enumerate(('p_yellow', 'p_orange', 'p_red', 'p_lime')): kayak(27.5 + 0.2 * i, -59.6 - 1.15 * i, 4.0 + 3.0 * i, c)
    # the ends of the bay: rocks; the dunes along the bluff's foot with a rope before them
    rocks(45.0, 40.0, 18, 5, 8.0); rocks(50.0, 35.0, 6, 6, 3.5); rocks(44.0, -124.5, 20, 7, 9.0); rocks(50.0, -119.0, 6, 8, 3.5)
    dune_field()          # (2026-12-07: ridges with a windward and a lee slope, not a row of balls - dressing.py)
    decoration()          # (2026-12-07: driftwood, rescue posts, flags, the net rack, deck chairs, paddle boards, kegs, palms in pots - dressing.py)
    sand_fence(7.0, 20.0, 7.3, 33.0, 1); sand_fence(7.2, -44.0, 6.9, -58.0, 2); sand_fence(7.0, -84.0, 7.3, -97.0, 3)
    rope_fence([(8.0, 14.5 + 3.4 * k) for k in range(8)]); rope_fence([(8.0, -38.5 - 3.4 * k) for k in range(26)])


def party_nav():
    """THE PARTY's places (2026-12-06, evening; the kit itself: make_party.py): where the bar's evening guests dance,
    order, stand under the roof, in groups turned to the stage, at the rail and round the fire bowls on the sand.
    Called LAST and without the script's random stream: every older line of beach.nav stays as it was."""
    z = DZ
    stage = (6.6, -33.0, z + 1.5)
    def facing(kind, p, aim): SPOT(kind, p, (aim[0] - p[0], aim[1] - p[1]), aim)
    # the dance floor: east of the stage and the strip before it (make_party.py `floor`)
    NODE('df_m', (12.0, -32.05, z), 'a5'); NODE('df_n', (13.9, -29.9, z), 'a5'); NODE('df_w', (11.3, -30.3, z), 'a5')
    NODE('df_e', (11.45, -28.75, z), 'a5'); NODE('df_st', (7.0, -28.6, z), 'df_e')
    dance = [(10.6, -29.3), (13.1, -29.3), (14.3, -29.3), (10.7, -30.5), (14.4, -30.5), (10.4, -31.6), (11.45, -31.6), (11.0, -32.7), (12.1, -32.7),
             (10.5, -33.8), (11.6, -33.8), (12.9, -33.8), (14.0, -33.5),
             (4.7, -29.3), (5.85, -29.6), (7.0, -29.3), (8.15, -29.6), (9.3, -29.3)]
    for i, a in enumerate(dance):
        for b in dance[i + 1:]:
            if math.hypot(a[0] - b[0], a[1] - b[1]) < 1.0: print('PARTY NAV: dance spots too close', a, b)
    for (x, y) in dance: facing('dance', (x, y, z), stage)
    # ordering at the counter's south return, two waiting their turn beside them
    for x in (7.0, 7.9): SPOT('order', (x, -27.25, z), (0, 1), (x, -26.3, z + 1.08))
    for (x, y) in ((8.9, -27.35), (9.7, -27.5)): SPOT('queue', (x, y, z), (-1, 0.25), (7.5, -26.3, z + 1.08))
    # under the thatch (where the party goes in the rain): a trio and a pair at the north end, a trio at the south-east post
    NODE('rf_n', (8.9, -14.9, z), 'a1', 'bar_gate')
    for grp in (((7.7, -16.0), (8.5, -16.55), (9.3, -16.0)), ((10.4, -15.7), (11.2, -15.9)), ((11.1, -26.6), (11.25, -27.5), (10.5, -28.2))):
        cx, cy = sum(p[0] for p in grp) / len(grp), sum(p[1] for p in grp) / len(grp)
        for (x, y) in grp: facing('roof', (x, y, z), (cx, cy, z + 1.5))
    # groups on the open deck, turned to the stage
    for name, link, gx, gy, s in (('g1', 'a3', 13.6, -21.35, 1), ('g2', 'c18', 16.8, -21.35, 1), ('g3', 'c18', 16.8, -22.65, -1)):
        NODE(name, (gx, gy, z), link)
        for (dx, dy) in ((-0.6, 0.85), (0.6, 0.85), (0.0, 1.55)): facing('group', (gx + dx, gy + s * dy, z), stage)
    # at the rail: two more on the east side, two on the north
    for y in (-18.4, -25.6): SPOT('rail', (20.3, y, z), (1, 0), (60.0, y, -3.0))
    for x in (16.8, 18.0): SPOT('rail', (x, -11.7, z), (0, 1), (x, 60.0, -3.0))
    # round the fire bowls on the sand (make_party.py BOWLS): two each side, a node east and west, the way round to the north
    for k, (bx, by, cross) in enumerate(((22.9, -30.5, -31.25), (22.9, -14.0, -11.75))):
        e, w, n1, n2 = 'fire%de' % k, 'fire%dw' % k, 'fire%dn' % k, 'fire%dm' % k
        NODE(e, (24.3, by, ground(24.3)), aisle_node(24.6, cross))
        NODE(n2, (24.3, by + 1.95, ground(24.3)), e); NODE(n1, (21.35, by + 1.95, ground(21.35)), n2); NODE(w, (21.35, by, ground(21.35)), n1)
        for (dx, dy) in ((1.06, 0.75), (1.06, -0.75), (-1.06, 0.75), (-1.06, -0.75)):
            facing('fire', (bx + dx, by + dy, ground(bx + dx)), (bx, by, ground(bx) + 0.6))


NAV_ONLY = '--' in sys.argv and 'nav' in sys.argv[sys.argv.index('--') + 1:]      # (`-- nav`: beach.nav alone - the model, its colliders and the .blend are left as they are)
build()
party_nav()

# ------------------------------------------------------------------------------------------------ files
if not NAV_ONLY: roof_tris, roof_groups = write_bar_roof(os.path.join(OUT, 'bar_roof.mesh'))      # (takes the roof's groups out of G: beach.mesh is the rest)
tris = 0 if NAV_ONLY else write_mesh(os.path.join(OUT, 'beach.mesh'))
with open(os.devnull if NAV_ONLY else os.path.join(OUT, 'beach.col'), 'w', newline='\n') as f:
    f.write('# Shoreside\'s beach: colliders, lamps, the bar\'s roof, plants, where the music plays (tools/beach/make_beach.py; places/beach.cpp).\n')
    f.write('# Game space from the place\'s origin (x east, y up, z south).\n')
    for b in BOXES: f.write('box %.3f %.3f %.3f %.3f %.3f %.3f\n' % (b[0], b[2], -b[4], b[3], b[5], -b[1]))
    for d in DECKS: f.write('deck %.3f %.3f %.3f %.3f %.3f\n' % d)      # (footprints: no grass on the walks and decks - src/engine/ground_cover.h)
    for p in LIGHTS: f.write('light %.3f %.3f %.3f %d\n' % (p[0], p[2], -p[1], p[3]))
    for s in SHELTERS: f.write('shelter %.3f %.3f %.3f %.3f %.3f\n' % (s[0], -s[3], s[2], -s[1], s[4]))
    for p in SOUND: f.write('sound %.3f %.3f %.3f\n' % (p[0], p[2], -p[1]))
    for l in PLANTS: f.write(l + '\n')
with open(os.path.join(OUT, 'beach.nav'), 'w', newline='\n') as f:
    f.write('# Shoreside\'s beach: where its people walk, sit and stand (tools/beach/make_beach.py; src/npc - an added site).\n')
    f.write('# `town` is where they come from and go to (the quarter\'s car park); sunbed / stool / chair / bench seats;\n')
    f.write('# barman, lifeguard, dj, rail, paddle, group, watch, warmup spots; the party\'s (party_nav): dance, order, queue, roof, fire.\n')
    # (the names carry the site's prefix: a node's name is looked up among ALL sites' nodes)
    for n, p in NODES.items(): f.write('node bch_%s %.3f %.3f %.3f\n' % (n, p[0], p[2], -p[1]))
    for a, b in LINKS: f.write('link bch_%s bch_%s\n' % (a, b))
    f.write('link bch_pk e0\n')          # (e0: a node of assets/residential/shoreside.nav, read before this file)
    for (kind, p, yaw, aim) in SEATS: f.write('seat %s %.3f %.3f %.3f %.4f%s\n' % (kind, p[0], p[2], -p[1], yaw, (' %.3f %.3f %.3f' % (aim[0], aim[2], -aim[1])) if aim else ''))
    for (kind, p, yaw, aim) in SPOTS: f.write('spot %s %.3f %.3f %.3f %.4f%s\n' % (kind, p[0], p[2], -p[1], yaw, (' %.3f %.3f %.3f' % (aim[0], aim[2], -aim[1])) if aim else ''))
print('beach.mesh %d triangles, %d groups; %d boxes, %d lamps, %d plants; %d nodes, %d links, %d seats, %d spots' % (tris, len(G), len(BOXES), len(LIGHTS), len(PLANTS), len(NODES), len(LINKS), len(SEATS), len(SPOTS)))
mats = sorted(set(g.split('.', 1)[1] for g in G))
print('materials: ' + ' '.join(mats))
for a, b in LINKS:
    if a not in NODES or b not in NODES: print('BAD LINK', a, b)
if not NAV_ONLY:
    print('bar_roof.mesh %d triangles: ' % roof_tris + ', '.join('%s %d' % (g, n) for g, n in sorted(roof_groups.items())))
    G.update(ROOF_KEEP)
    to_blend('beach')
    bpy.ops.wm.save_as_mainfile(filepath=os.path.join(OUT, 'beach.blend'))
