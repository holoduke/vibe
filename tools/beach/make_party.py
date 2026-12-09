# The beach bar's party kit (2026-12-06, evening): run in Blender -
#   blender -b --python tools/beach/make_party.py              (add `-- preview` for pictures in build/trshot/party_model_*.png)
# Writes into assets/places/beach/ (the bar itself is make_beach.py's; same space, same helpers - beach_lib.py):
#   party.mesh      what stands still: the truss rig over the stage with the moving heads' bases and the PAR cans,
#                   the mirror ball's arm and chain, the DJ's things, sub cabinets, LED strip channels, the dance
#                   floor's border, tiki torches and fire bowls on the sand, storm lanterns, the twinkle lights' wires
#   party_dyn.mesh  what the game moves or colours each frame, a group `<part>.<material>` per thing:
#                   head / headlens (ONE moving head at its pivot, beam down: the game places four), ball (at the
#                   origin), par0..5 (lens discs in place), ledbar, leddeck, tw0..3 (twinkle bulbs in four phase
#                   groups), embers (the fire bowls' beds), lanterns (the storm lanterns' flames)
#   party.col       colliders and where everything is (game space from the beach's origin: x = X, y = Z, z = -Y)
# The party's nav spots (dance, order, queue, roof, fire ...) are make_beach.py's `party_nav` (`-- nav` writes beach.nav alone).
# Blender space: X east, Y north, Z up from the beach's origin (the foot of the stairway).
import bpy, math, os, random, sys
from mathutils import Vector, Matrix

_here = os.path.dirname(os.path.abspath(__file__))
exec(open(os.path.join(_here, 'beach_lib.py')).read())
ROOT = os.path.dirname(os.path.dirname(_here))
OUT = os.path.join(ROOT, 'assets', 'places', 'beach')
PREVIEW = '--' in sys.argv and 'preview' in sys.argv[sys.argv.index('--') + 1:]

SLOPE = 11.6 / 232.0             # (make_beach.py SLOPE - 1 in 20 since 2026-12-07)
def ground(x): return -min(max(x, 0.0), 232.0) * SLOPE          # (make_beach.py ground(), east of the stairs)
DZ = 0.35                                                       # the deck's top
SZ = DZ + 0.22                                                  # the stage's top
TRUSS, GLOW, BAMBOO, EMBER = 'truss', 'glow', 'bamboo', 'ember'  # the new materials (places/beach.cpp)
COL = []                                                        # party.col's lines other than boxes
def gp(p): return (p[0], p[2], -p[1])                           # Blender -> game
def col(kind, *vals): COL.append(kind + ' ' + ' '.join('%.3f' % v for v in vals))


def truss(p0, p1, s=0.29, bay=0.5, chord=0.024, lace=0.011, g=TRUSS):
    """A box truss from p0 to p1 (its middle line): four chords, a zigzag on each face, a frame at both ends."""
    p0, p1 = Vector(p0), Vector(p1)
    ax = p1 - p0; L = ax.length; ax.normalize()
    u, v = _frame(ax)
    h = s / 2 - chord
    cs = [(u * a + v * b) * h for (a, b) in ((-1, -1), (1, -1), (1, 1), (-1, 1))]
    for c in cs: tube(g, p0 + c, p1 + c, chord, chord, 6)
    n = max(1, int(round(L / bay)))
    for k in range(n):
        a, b = p0 + ax * (L * k / n), p0 + ax * (L * (k + 1) / n)
        for f in range(4):
            c0, c1 = cs[f], cs[(f + 1) % 4]
            if (k + f) % 2: tube(g, a + c0, b + c1, lace, lace, 4, caps=False)
            else: tube(g, a + c1, b + c0, lace, lace, 4, caps=False)
    for e in (p0, p1):
        for f in range(4): tube(g, e + cs[f], e + cs[(f + 1) % 4], lace * 1.3, lace * 1.3, 4, caps=False)


def clamp(p, top):
    """A hook clamp: from the thing at p up round the truss chord at height `top`."""
    tube('steel_d', p, (p[0], p[1], top), 0.012, 0.012, 5)
    lathe('steel_d', (p[0], p[1], top - 0.01), [(0.035, 0.0), (0.04, 0.03), (0.035, 0.06)], 6)


TOP = DZ + 3.5                      # the truss's underside
MID = TOP + 0.145                   # its middle line
NW, NE, SE = (3.45, -30.2), (9.85, -30.2), (9.85, -34.45)
HEADS = [(5.6, -30.2), (7.9, -30.2), (9.85, -31.7), (9.85, -33.25)]
PIVOT = TOP - 0.36
BALL = Vector((12.9, -31.8, DZ + 3.05)); BALL_R = 0.25
# (where each PAR hangs, what it lights)
PARS = [((4.3, -30.2), (6.6, -33.0, DZ + 1.3)), ((6.75, -30.2), (6.8, -29.2, DZ)), ((9.0, -30.2), (11.3, -30.0, DZ)),
        ((9.85, -30.95), (12.6, -30.6, DZ)), ((9.85, -32.45), (12.3, -32.6, DZ)), ((9.85, -34.0), (12.0, -33.8, DZ))]
PAR_LENS = []
TORCHES = [(22.2, -20.2), (23.8, -20.2), (22.2, -23.8), (23.8, -23.8), (22.9, -28.2), (22.9, -32.8), (22.9, -11.7), (22.9, -16.3), (22.0, -35.7), (18.6, -36.3)]
BOWLS = [(22.9, -30.5), (22.9, -14.0)]
LANTERNS = [(20.72, -20.55, DZ), (20.72, -23.45, DZ), (10.75, -11.3, DZ), (13.25, -11.3, DZ), (19.7, -34.72, DZ), (3.95, -30.75, SZ),
            (21.75, -20.55, ground(21.75) - 0.02), (21.75, -23.45, ground(21.75) - 0.02)]


def rig():
    with zone('party'):
        # THE TRUSS: an L over the stage's north and east edges on three legs, the corner leg carried up as a
        # king post that stays the arm the mirror ball hangs from
        for (x, y) in (NW, NE, SE):
            top = MID + 0.145 if (x, y) != NE else DZ + 4.75
            z0 = DZ
            truss((x, y, z0 + 0.02), (x, y, top))
            cbox('steel_d', (x - 0.24, y - 0.24, z0), (x + 0.24, y + 0.24, z0 + 0.02), 0.004)
            BOX((x - 0.17, y - 0.17, z0), (x + 0.17, y + 0.17, z0 + 3.6))
        truss((NW[0] + 0.145, NW[1], MID), (NE[0] - 0.145, NE[1], MID))
        truss((NE[0], NE[1] - 0.145, MID), (SE[0], SE[1] + 0.145, MID))
        # the arm: a flat ladder truss out over the dance floor, a stay from the king post, the ball's chain
        a0, a1 = Vector((NE[0], NE[1], MID)), Vector((BALL.x, BALL.y, MID))
        d = (a1 - a0).normalized(); side = Vector((-d.y, d.x, 0.0)) * 0.1
        a0 = a0 + d * 0.16; a1e = a1 + d * 0.15
        for s in (-1, 1): tube(TRUSS, a0 + side * s, a1e + side * s, 0.022, 0.022, 6)
        L = (a1e - a0).length; n = int(L / 0.3)
        for k in range(n + 1):
            p = a0 + d * (L * k / n)
            tube(TRUSS, p - side, p + side if k % 2 == 0 or k == n else p + side + d * (L / n), 0.01, 0.01, 4, caps=False)
        kp = Vector((NE[0], NE[1], DZ + 4.7))
        for t in (1.0, 0.55): tube('steel', kp, a0 + d * (L * t) + Vector((0, 0, 0.02)), 0.004, 0.004, 4, caps=False)
        tube('steel', (SE[0], SE[1], MID + 0.14), kp, 0.004, 0.004, 4, caps=False); tube('steel', (NW[0], NW[1], MID + 0.14), kp, 0.004, 0.004, 4, caps=False)
        # (the chain: links as short bars turned in turn; a little motor housing on the arm)
        cbox('p_black', (BALL.x - 0.06, BALL.y - 0.06, MID - 0.11), (BALL.x + 0.06, BALL.y + 0.06, MID - 0.02), 0.01)
        z = MID - 0.11; k = 0
        while z > BALL.z + BALL_R + 0.02:
            o = (0.006, 0.0) if k % 2 else (0.0, 0.006)
            tube('steel', (BALL.x - o[0], BALL.y - o[1], z), (BALL.x + o[0], BALL.y + o[1], z - 0.035), 0.004, 0.004, 4, caps=False)
            z -= 0.03; k += 1
        lathe('steel', (BALL.x, BALL.y, BALL.z + BALL_R - 0.01), [(0.02, 0.0), (0.012, 0.04)], 6)
        # a pin spot under the arm's root, on the ball
        pin = a0 + d * 0.5 + Vector((0, 0, -0.12))
        aim = (BALL - pin).normalized()
        tube('p_black', pin - aim * 0.12, pin + aim * 0.02, 0.035, 0.045, 8); clamp(tuple(pin - aim * 0.05), MID - 0.02)
        col('pin', *gp(pin + aim * 0.02))
        # THE MOVING HEADS' BASES (what does not move): a box under the truss on two clamps
        for (x, y) in HEADS:
            cbox('p_black', (x - 0.13, y - 0.13, TOP - 0.19), (x + 0.13, y + 0.13, TOP - 0.06), 0.02)
            lathe('p_black', (x, y, TOP - 0.215), [(0.07, 0.0), (0.07, 0.025)], 10)
            along_x = abs(y - NW[1]) < 0.01
            for s in (-0.08, 0.08): clamp((x + (s if along_x else 0.0), y + (0.0 if along_x else s), TOP - 0.06), TOP + 0.03)
            # (a safety wire round the chord)
            rope('steel', sag((x + 0.1, y + 0.1, TOP - 0.08), (x + (0.0 if along_x else 0.12), y + (0.12 if along_x else 0.0), TOP + 0.03), 0.03, 4), 0.003, 3)
            col('head', *gp((x, y, PIVOT)))
        # THE PAR CANS: a short can in a yoke, each aimed at its patch
        for (x, y), tgt in PARS:
            c = Vector((x, y, TOP - 0.27)); aim = (Vector(tgt) - c).normalized()
            tube('p_black', c - aim * 0.13, c + aim * 0.10, 0.075, 0.095, 10)
            lathe('p_black', (0, 0, 0), [(0.0, 0.0), (0.0, 0.0)], 3)
            sd = aim.cross(Vector((0, 0, 1))); sd.normalize()
            for s in (-1, 1):
                tube('steel_d', c + sd * (0.1 * s), c + sd * (0.1 * s) + Vector((0, 0, 0.17)), 0.008, 0.008, 4)
            tube('steel_d', c - sd * 0.1 + Vector((0, 0, 0.17)), c + sd * 0.1 + Vector((0, 0, 0.17)), 0.008, 0.008, 4)
            clamp((x, y, TOP - 0.10), TOP + 0.03)
            lens = c + aim * 0.101
            PAR_LENS.append((lens, aim))
            col('par', *(gp(lens) + gp(aim)))
        # power and signal: a loom along the truss, down the corner leg to the stage
        rope('p_black', [(NW[0] + 0.4, NW[1] + 0.09, TOP + 0.03), (NE[0] - 0.1, NE[1] + 0.09, TOP + 0.03), (NE[0] + 0.09, NE[1] - 0.2, TOP + 0.03), (SE[0] + 0.09, SE[1] + 0.3, TOP + 0.03)], 0.012, 5)
        rope('p_black', [(NE[0] - 0.1, NE[1] + 0.09, TOP + 0.03), (NE[0] - 0.13, NE[1] - 0.13, TOP - 0.3), (NE[0] - 0.13, NE[1] - 0.13, SZ + 0.02), (8.2, -31.6, SZ + 0.012)], 0.012, 5)


def stage_things():
    with zone('party'):
        # two sub cabinets at the stage's front, a hazer between them
        for x0 in (5.55, 6.85):
            cbox('p_black', (x0, -31.0, SZ), (x0 + 0.8, -30.52, SZ + 0.55), 0.02)
            for k in range(5): box('p_grey', (x0 + 0.08, -30.519, SZ + 0.08 + 0.085 * k), (x0 + 0.72, -30.514, SZ + 0.13 + 0.085 * k))
            BOX((x0, -31.0, SZ), (x0 + 0.8, -30.52, SZ + 0.55))
        cbox('steel_d', (6.42, -30.9, SZ), (6.78, -30.62, SZ + 0.2), 0.012); tube('p_black', (6.6, -30.62, SZ + 0.13), (6.6, -30.56, SZ + 0.15), 0.03, 0.035, 8)
        col('hazer', *gp((6.6, -30.55, SZ + 0.15)))
        # the DJ's things. The desk (make_beach.py lounge): its top at 0.94 over the stage, 2.1 x 0.8 about (6.6, -33.0)
        with at(6.6, -33.0, SZ, 0.0):
            col('dj', *gp(tuple(W((0.0, 0.0, 0.94)))))
            with zone('d30_party'):
                # a laptop on a raised stand at the desk's east end, its screen toward the DJ (south)
                for s in (0.80, 1.02):
                    tube('steel', (s, -0.08, 0.94), (s, 0.1, 1.13), 0.006, 0.006, 4); tube('steel', (s, -0.14, 1.11), (s, 0.1, 1.13), 0.006, 0.006, 4)
                cbox('p_grey', (0.77, -0.15, 1.115), (1.05, 0.07, 1.127), 0.004)
                quad('p_grey', (0.77, 0.07, 1.127), (1.05, 0.07, 1.127), (1.05, 0.12, 1.31), (0.77, 0.12, 1.31))
                quad('screen', (0.785, 0.066, 1.14), (0.785, 0.113, 1.30), (1.035, 0.113, 1.30), (1.035, 0.066, 1.14))
                # headphones lying on the desk
                for s in (-0.07, 0.07): lathe('p_black', (-0.86 + s, -0.2, 0.94), [(0.04, 0.0), (0.045, 0.02), (0.035, 0.04)], 8)
                rope('p_black', [(-0.93, -0.2, 0.97), (-0.9, -0.2, 1.03), (-0.86, -0.2, 1.05), (-0.82, -0.2, 1.03), (-0.79, -0.2, 0.97)], 0.008, 4)
            # a monitor wedge on the floor west of the DJ, a crate of records and a flight case east
            for (a, b, c, d2) in ((( -1.75, -0.95, 0.0), (-1.25, -0.55, 0.0), 0.34, 0.16),):
                x0, y0, _ = a; x1, y1, _ = b
                quad('p_black', (x0, y0, 0.0), (x1, y0, 0.0), (x1, y0, c), (x0, y0, c)); quad('p_black', (x1, y1, 0.0), (x0, y1, 0.0), (x0, y1, d2), (x1, y1, d2))
                quad('p_grey', (x0, y0, c), (x1, y0, c), (x1, y1, d2), (x0, y1, d2))
                quad('p_black', (x0, y1, 0.0), (x0, y0, 0.0), (x0, y0, c), (x0, y1, d2)); quad('p_black', (x1, y0, 0.0), (x1, y1, 0.0), (x1, y1, d2), (x1, y0, c))
            BOX((-1.75, -0.95, 0.0), (-1.25, -0.55, 0.34))
            # (the crate: slatted, records standing in it)
            for (y0, y1) in ((-0.92, -0.905), (-0.555, -0.54)): cbox('wood_w', (1.3, y0, 0.0), (1.72, y1, 0.3), 0.004)
            for (x0, x1) in ((1.3, 1.315), (1.705, 1.72)): cbox('wood_w', (x0, -0.92, 0.0), (x1, -0.54, 0.3), 0.004)
            box('wood_w', (1.3, -0.92, 0.0), (1.72, -0.54, 0.012))
            rr = random.Random(5)
            for k in range(16):
                x = 1.33 + 0.023 * k
                quad2(rr.choice(('p_navy', 'p_coral', 'p_cream', 'p_teal', 'p_black', 'p_yellow')), (x, -0.9, 0.012), (x, -0.56, 0.012), (x + rr.uniform(-0.004, 0.012), -0.56, 0.325), (x + rr.uniform(-0.004, 0.012), -0.9, 0.325))
            BOX((1.3, -0.92, 0.0), (1.72, -0.54, 0.32))
            cbox('p_black', (-2.75, -0.9, 0.0), (-2.05, -0.4, 0.48), 0.015)
            for z in (0.012, 0.455):
                for (y0, y1) in ((-0.905, -0.89), (-0.41, -0.395)): box('steel', (-2.755, y0, z), (-2.045, y1, z + 0.02))
            for x in (-2.755, -2.065): box('steel', (x, -0.905, 0.0), (x + 0.02, -0.395, 0.02)); box('steel', (x, -0.905, 0.46), (x + 0.02, -0.395, 0.485))
            for x in (-2.55, -2.25): cbox('steel', (x - 0.04, -0.912, 0.2), (x + 0.04, -0.9, 0.27), 0.004)
            BOX((-2.75, -0.9, 0.0), (-2.05, -0.4, 0.48))
        # a microphone on a stand by the east speaker
        with at(8.75, -32.3, SZ, 0.0):
            lathe('steel_d', (0, 0, 0), [(0.14, 0.0), (0.14, 0.012), (0.02, 0.03)], 10)
            tube('steel_d', (0, 0, 0.02), (0, 0, 1.38), 0.01, 0.008, 5)
            tube('steel_d', (0, 0, 1.38), (-0.12, 0.05, 1.5), 0.008, 0.008, 5)
            tube('p_black', (-0.12, 0.05, 1.5), (-0.2, 0.085, 1.58), 0.018, 0.022, 6); ball('p_grey', (-0.215, 0.092, 1.595), 0.03, 6, 4)
            BOX((-0.1, -0.1, 0.0), (0.1, 0.1, 1.5))
        # cables over the stage floor: desk to the speakers and the subs
        z = SZ + 0.008
        rope('p_black', [(6.0, -32.65, z), (5.2, -32.2, z), (4.7, -31.4, z), (4.5, -31.15, z)], 0.008, 4)
        rope('p_black', [(7.2, -32.65, z), (8.0, -32.0, z), (8.6, -31.3, z), (8.8, -31.15, z)], 0.008, 4)
        rope('p_black', [(6.6, -32.62, z), (6.55, -31.8, z), (6.7, -31.02, z)], 0.008, 4)
        # THE DANCE FLOOR's border: a thin line of dark oiled boards let into the deck (6 mm proud - nothing to trip on)
        def border(x0, y0, x1, y1, open_w=False):
            w = 0.1
            runs = [((x0, y0), (x1, y0 + w)), ((x0, y1 - w), (x1, y1)), ((x1 - w, y0), (x1, y1))] + ([] if open_w else [((x0, y0), (x0 + w, y1))])
            for (a, b) in runs: cbox('wood_d', (a[0], a[1], DZ - 0.002), (b[0], b[1], DZ + 0.006), 0.003)
        border(9.95, -34.5, 15.0, -28.7, open_w=True)
        col('floor', 9.9, 28.7, 15.0, 34.5); col('floor', 4.0, 28.8, 9.6, 30.2)


def led_strips():
    # the channels (static); the lit faces are party_dyn.mesh's ledbar / leddeck
    with zone('party'):
        box('steel', (9.452, -26.6, DZ + 1.012), (9.50, -17.4, DZ + 1.03))
        for (a, b) in (((21.052, -35.0), (21.064, -23.2)), ((21.052, -20.8), (21.064, -11.0))): box('p_black', (a[0], a[1], DZ - 0.1), (b[0], b[1], DZ - 0.04))
        box('p_black', (3.0, -35.064, DZ - 0.1), (21.0, -35.052, DZ - 0.04))
    col('ledbar', *(gp((9.48, -26.6, DZ + 1.0)) + gp((9.48, -17.4, DZ + 1.0))))
    col('leddeck', *(gp((21.07, -35.0, DZ - 0.07)) + gp((21.07, -23.2, DZ - 0.07))))
    col('leddeck', *(gp((21.07, -20.8, DZ - 0.07)) + gp((21.07, -11.0, DZ - 0.07))))
    col('leddeck', *(gp((3.0, -35.07, DZ - 0.07)) + gp((21.0, -35.07, DZ - 0.07))))


def torch(x, y, seed):
    rr = random.Random(seed)
    g = ground(x)
    lean = (rr.uniform(-0.04, 0.04), rr.uniform(-0.04, 0.04))
    top = Vector((x + lean[0], y + lean[1], g + 1.9))
    tube(BAMBOO, (x, y, g - 0.3), top, 0.026, 0.021, 8)
    for k in range(1, 7):                       # the cane's knots
        p = Vector((x, y, g)).lerp(top, k / 7.0 + rr.uniform(-0.02, 0.02))
        lathe(BAMBOO, p - Vector((0, 0, 0.008)), [(0.025, 0.0), (0.029, 0.008), (0.025, 0.016)], 8, False, False)
    # the head: split cane splayed round a metal cup, bound with rope
    for k in range(8):
        a = TAU * k / 8
        tube(BAMBOO, top - Vector((0, 0, 0.2)) + Vector((math.cos(a), math.sin(a), 0)) * 0.022, top + Vector((math.cos(a) * 0.075, math.sin(a) * 0.075, 0.06)), 0.008, 0.007, 4)
    rope('rope', [top + Vector((0.03 * math.cos(a), 0.03 * math.sin(a), -0.19 + 0.012 * a)) for a in [k * 1.0 for k in range(14)]], 0.006, 4)
    lathe('steel_d', top + Vector((0, 0, -0.06)), [(0.02, 0.0), (0.055, 0.03), (0.06, 0.13), (0.05, 0.13), (0.045, 0.05)], 8)
    tube(EMBER, top + Vector((0, 0, 0.0)), top + Vector((0, 0, 0.1)), 0.012, 0.008, 5)
    BOX((x - 0.05, y - 0.05, g - 0.2), (x + 0.05, y + 0.05, g + 1.9))
    col('torch', *gp(tuple(top + Vector((0, 0, 0.09)))))


def bowl(x, y, seed):
    rr = random.Random(seed)
    g = ground(x)
    c = (x, y, g)
    # a spun steel bowl 0.9 m across on three legs
    prof = [(0.06, 0.34), (0.2, 0.36), (0.33, 0.42), (0.42, 0.52), (0.45, 0.62), (0.435, 0.625), (0.40, 0.535), (0.31, 0.445), (0.18, 0.39), (0.0, 0.375)]
    lathe('steel_d', c, prof, 16, True, False)
    for k in range(3):
        a = TAU * k / 3 + 0.4
        tube('steel_d', (x + 0.5 * math.cos(a), y + 0.5 * math.sin(a), g - 0.12), (x + 0.24 * math.cos(a), y + 0.24 * math.sin(a), g + 0.4), 0.02, 0.02, 5)
    lathe('steel_d', (x, y, g + 0.14), [(0.3, 0.0), (0.31, 0.012), (0.3, 0.024)], 12, False, False)
    # logs laid across each other, charred
    for k in range(6):
        a = rr.uniform(0, TAU); r = rr.uniform(0.02, 0.12); L = rr.uniform(0.22, 0.32)
        m = Vector((x + r * math.cos(a * 1.7), y + r * math.sin(a * 1.7), g + 0.46 + 0.035 * k))
        dd = Vector((math.cos(a), math.sin(a), rr.uniform(-0.25, 0.35))).normalized()
        tube(EMBER, m - dd * L, m + dd * L, rr.uniform(0.035, 0.05), rr.uniform(0.03, 0.045), 6)
    BOX((x - 0.45, y - 0.45, g - 0.1), (x + 0.45, y + 0.45, g + 0.65))
    col('bowl', *(gp((x, y, g + 0.5)) + (0.32,)))
    # two driftwood logs to sit by it (not seats of the nav: people stand round the fire), outside the ring where they stand
    for k in range(2):
        a = (2.2, 4.0)[k] + rr.uniform(-0.15, 0.15)
        m = Vector((x + 2.05 * math.cos(a), y + 2.05 * math.sin(a), ground(x + 2.05 * math.cos(a)) + 0.1))
        t = Vector((-math.sin(a), math.cos(a), 0.0)) * rr.uniform(0.55, 0.75)
        tube('drift', m - t, m + t, 0.13, 0.11, 8)
        BOX(tuple(min(a_, b_) - 0.13 for a_, b_ in zip(m - t, m + t)), tuple(max(a_, b_) + 0.13 for a_, b_ in zip(m - t, m + t)))


def lantern_shell(c, h=0.3):
    """A storm lantern standing on the floor: a frame, a glass, a handle. Its flame is party_dyn.mesh's."""
    x, y, z = c
    cbox('p_black', (x - 0.075, y - 0.075, z), (x + 0.075, y + 0.075, z + 0.025), 0.005)
    cbox('p_black', (x - 0.075, y - 0.075, z + h), (x + 0.075, y + 0.075, z + h + 0.02), 0.005)
    for (sx, sy) in ((-1, -1), (1, -1), (1, 1), (-1, 1)): box('p_black', (x + sx * 0.07 - 0.006, y + sy * 0.07 - 0.006, z + 0.025), (x + sx * 0.07 + 0.006, y + sy * 0.07 + 0.006, z + h))
    lathe('p_black', (x, y, z + h + 0.02), [(0.06, 0.0), (0.02, 0.04), (0.0, 0.045)], 4)
    rope('steel_d', [(x - 0.03, y, z + h + 0.045), (x - 0.045, y, z + h + 0.1), (x, y, z + h + 0.13), (x + 0.045, y, z + h + 0.1), (x + 0.03, y, z + h + 0.045)], 0.004, 3)
    tube('p_cream', (x, y, z + 0.025), (x, y, z + 0.13), 0.022, 0.022, 6)
    col('lantern', *gp((x, y, z + 0.17)))


def sand_things():
    with zone('party_sand'):
        for k, (x, y) in enumerate(TORCHES): torch(x, y, 40 + k)
        for k, (x, y) in enumerate(BOWLS): bowl(x, y, 70 + k)
    with zone('party'):
        for c in LANTERNS: lantern_shell(c)
    for p in ((20.95, -20.8, DZ + 1.08), (11.0, -11.0, DZ + 1.08), (10.0, -22.0, DZ + 2.35)): col('safety', *gp(p))


# ---- the twinkle lights: where the bulbs hang (the wires static, the bulbs party_dyn.mesh's tw0..3)
def twinkle_runs():
    runs = []
    for (x, y) in (NW, NE, SE):                    # wound round the legs
        runs.append([(x + 0.2 * math.cos(a), y + 0.2 * math.sin(a), DZ + 0.35 + 0.115 * a) for a in [k * 0.95 for k in range(28)]])
    h = TOP - 0.03
    runs.append([(NW[0] + 0.3 + 0.01 * k, NW[1] + 0.17, h - 0.02 * math.sin(k * 1.9)) for k in range(0, 590, 28)])          # under the truss's outer chords
    runs.append([(NE[0] + 0.17, NE[1] - 0.3 - 0.01 * k, h - 0.02 * math.sin(k * 1.9)) for k in range(0, 380, 28)])
    runs.append(sag((11.92, -28.6, DZ + 2.42), (11.92, -15.4, DZ + 2.42), 0.06, 44))                                           # along the bar's east eave
    tip = (BALL.x, BALL.y, MID + 0.05)
    runs.append(sag(tip, (20.8, -27.2, DZ + 3.38), 0.42, 26))                                                                 # from the arm out over the lounge
    runs.append(sag(tip, (12.0, -34.8, DZ + 3.38), 0.12, 9))
    return runs


def build_static():
    rig(); stage_things(); led_strips(); sand_things()
    with zone('d60_party'):
        for pts in twinkle_runs():
            pts = [Vector(p) for p in pts]
            rope('p_black', pts, 0.004, 3)


def build_dyn():
    ZONE.append('head')
    # ONE moving head at its pivot, beam down (-Z): a yoke, a barrel
    for s in (-1, 1): cbox('p_black', (s * 0.115 - 0.02, -0.045, -0.06), (s * 0.115 + 0.02, 0.045, 0.13), 0.012)
    cbox('p_black', (-0.135, -0.05, 0.115), (0.135, 0.05, 0.145), 0.01)
    lathe('p_black', (0, 0, 0), [(0.06, -0.185), (0.092, -0.18), (0.098, -0.06), (0.09, 0.05), (0.06, 0.095), (0.0, 0.1)], 12, False, False)
    for s in (-1, 1): tube('steel_d', (s * 0.095, 0, 0), (s * 0.118, 0, 0), 0.025, 0.025, 8)
    ZONE[-1] = 'headlens'
    lathe(GLOW, (0, 0, -0.186), [(0.0, 0.0), (0.078, 0.0)], 12, False, False)
    quad(GLOW, (-0.001, -0.001, -0.187), (-0.001, 0.001, -0.187), (0.001, 0.001, -0.187), (0.001, -0.001, -0.187))
    lathe(GLOW, (0, 0, -0.187), [(0.078, 0.0), (0.0, 0.0001)], 12, False, False)          # (facing down)
    ZONE[-1] = 'ball'
    # the mirror ball: rows of flat little mirrors, each row set in a touch
    rings, seg = 14, 24
    for k in range(rings):
        t0, t1 = math.pi * k / rings, math.pi * (k + 1) / rings
        n = max(6, int(round(seg * math.sin(0.5 * (t0 + t1)))))
        off = 0.37 * k
        for i in range(n):
            a0, a1 = TAU * (i + off) / n, TAU * (i + 1 + off) / n
            def P(t, a): return Vector((math.sin(t) * math.cos(a), math.sin(t) * math.sin(a), math.cos(t))) * BALL_R
            q = [P(t0, a0), P(t1, a0), P(t1, a1), P(t0, a1)]
            cen = (q[0] + q[1] + q[2] + q[3]) / 4
            q = [cen + (p - cen) * 0.9 for p in q]
            nn = cen.normalized()
            tri('mirror', q[0], q[1], q[2], (nn, nn, nn)); tri('mirror', q[0], q[2], q[3], (nn, nn, nn))
    ball('mirror', (0, 0, 0), BALL_R * 0.985, 12, 8)
    for i, (lens, aim) in enumerate(PAR_LENS):
        ZONE[-1] = 'par%d' % i
        u, v = _frame(aim)
        ring = [lens + (u * math.cos(TAU * k / 12) + v * math.sin(TAU * k / 12)) * 0.088 for k in range(12)]
        for k in range(12):
            a, b = ring[k], ring[(k + 1) % 12]
            if (a - lens).cross(b - lens).dot(aim) < 0: a, b = b, a
            tri(GLOW, lens, a, b, (aim, aim, aim))
    ZONE[-1] = 'ledbar'
    quad(GLOW, (9.50, -26.6, DZ + 1.012), (9.50, -17.4, DZ + 1.012), (9.455, -17.4, DZ + 0.992), (9.455, -26.6, DZ + 0.992))
    quad(GLOW, (9.50, -26.6, DZ + 1.012), (9.455, -26.6, DZ + 0.992), (9.455, -17.4, DZ + 0.992), (9.50, -17.4, DZ + 1.012))
    ZONE[-1] = 'leddeck'
    for (y0, y1) in ((-35.0, -23.2), (-20.8, -11.0)):
        quad(GLOW, (21.066, y0, DZ - 0.09), (21.066, y1, DZ - 0.09), (21.066, y1, DZ - 0.05), (21.066, y0, DZ - 0.05))
    quad(GLOW, (21.0, -35.066, DZ - 0.09), (3.0, -35.066, DZ - 0.09), (3.0, -35.066, DZ - 0.05), (21.0, -35.066, DZ - 0.05))
    n = 0
    for pts in twinkle_runs():
        for p in pts[1:-1] if len(pts) < 40 or True else pts:
            ZONE[-1] = 'tw%d' % (n % 4)
            ball(GLOW, Vector(p) - Vector((0, 0, 0.03)), 0.02, 6, 3, 1.2)
            n += 1
    ZONE[-1] = 'embers'
    for (x, y) in BOWLS:
        rr = random.Random(int(x * 10 + y))
        lathe(GLOW, (x, y, ground(x) + 0.44), [(0.3, 0.0), (0.2, 0.03), (0.0, 0.045)], 10, False, False)
        for k in range(7):
            a = rr.uniform(0, TAU); r = rr.uniform(0.05, 0.22)
            ball(GLOW, (x + r * math.cos(a), y + r * math.sin(a), ground(x) + 0.47 + rr.uniform(0.0, 0.05)), rr.uniform(0.025, 0.045), 5, 3)
    ZONE[-1] = 'lanterns'
    for (x, y, z) in LANTERNS: lathe(GLOW, (x, y, z + 0.13), [(0.0, 0.0), (0.016, 0.02), (0.012, 0.05), (0.0, 0.085)], 6, False, False)
    ZONE.pop()
    return n


def tris_of(): return sum(len(v) for v in G.values()) // 3


build_static()
static_tris = write_mesh(os.path.join(OUT, 'party.mesh'))
static_groups = sorted(G)
G_static = dict(G)
G.clear()
bulbs = build_dyn()
dyn_tris = write_mesh(os.path.join(OUT, 'party_dyn.mesh'))
dyn_groups = sorted(G)
with open(os.path.join(OUT, 'party.col'), 'w', newline='\n') as f:
    f.write('# The beach bar\'s party kit: colliders and where its things are (tools/beach/make_party.py; places/beach_party.cpp).\n')
    f.write('# Game space from the beach\'s origin (x east, y up, z south). box: a collider; head: a moving head\'s pivot; par: a lens and its aim;\n')
    f.write('# ball: the mirror ball and its radius; pin: the pin spot on it; ledbar / leddeck: a strip\'s ends; torch: a flame\'s foot; bowl: a fire\'s\n')
    f.write('# middle and radius; lantern: a flame; hazer; floor: a dance floor rectangle (x0 z0 x1 z1); dj: the desk\'s top; safety: a lamp that stays on.\n')
    for b in BOXES: f.write('box %.3f %.3f %.3f %.3f %.3f %.3f\n' % (b[0], b[2], -b[4], b[3], b[5], -b[1]))
    for l in COL: f.write(l + '\n')
    f.write('ball %.3f %.3f %.3f %.3f\n' % (gp(BALL) + (BALL_R,)))
print('PARTY party.mesh %d triangles, %d groups, %d bytes' % (static_tris, len(static_groups), os.path.getsize(os.path.join(OUT, 'party.mesh'))))
print('PARTY party_dyn.mesh %d triangles, %d groups (%d bulbs), %d bytes' % (dyn_tris, len(dyn_groups), bulbs, os.path.getsize(os.path.join(OUT, 'party_dyn.mesh'))))
print('PARTY static groups: ' + ' '.join(static_groups))
print('PARTY dyn groups: ' + ' '.join('%s:%d' % (g, len(G[g]) // 3) for g in dyn_groups))
print('PARTY col: %d boxes, %s' % (len(BOXES), ', '.join('%d %s' % (sum(1 for l in COL if l.split()[0] == k), k) for k in sorted(set(l.split()[0] for l in COL)))))

if PREVIEW:
    # pictures to look at (workbench): the party kit in colour over the beach's model in grey
    TINT = {'truss': (0.75, 0.76, 0.78), 'glow': (1.0, 0.5, 0.1), 'bamboo': (0.72, 0.58, 0.3), 'ember': (0.08, 0.06, 0.05), 'p_black': (0.05, 0.05, 0.06), 'steel_d': (0.15, 0.15, 0.17),
            'steel': (0.6, 0.6, 0.62), 'mirror': (0.85, 0.9, 1.0), 'wood_d': (0.3, 0.2, 0.12), 'wood_w': (0.75, 0.68, 0.55), 'p_grey': (0.35, 0.35, 0.36), 'screen': (0.2, 0.8, 0.9), 'drift': (0.6, 0.58, 0.52), 'rope': (0.6, 0.5, 0.3)}
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    def add(gs, place=None, tint=None):
        for g, v in gs.items():
            me = bpy.data.meshes.new(g)
            me.from_pydata([tuple(p) for p, _, _ in v], [], [(i, i + 1, i + 2) for i in range(0, len(v), 3)]); me.update()
            o = bpy.data.objects.new(g, me); scene.collection.objects.link(o)
            c = tint or TINT.get(g.split('.', 1)[1], (0.8, 0.3, 0.6)); o.color = (c[0], c[1], c[2], 1.0)
            if place: o.matrix_world = place
            yield o
    list(add(G_static))
    for g, v in G.items():
        part = g.split('.')[0]
        if part in ('head', 'headlens'):
            for (x, y) in HEADS: list(add({g: v}, Matrix.Translation((x, y, PIVOT)) @ Matrix.Rotation(math.radians(35), 4, 'X')))
        elif part == 'ball': list(add({g: v}, Matrix.Translation(BALL)))
        else: list(add({g: v}))
    try:
        with bpy.data.libraries.load(os.path.join(OUT, 'beach.blend')) as (src, dst): dst.objects = list(src.objects)
        for o in dst.objects:
            if o is None or o.type != 'MESH': continue
            scene.collection.objects.link(o)
            m = o.name.split('.', 1)[-1]
            c = (0.62, 0.55, 0.42) if m.startswith('wood') else (0.45, 0.38, 0.2) if m.startswith('thatch') else (0.5, 0.5, 0.5)
            o.color = (c[0], c[1], c[2], 1.0)
    except Exception as e: print('PARTY (no beach.blend for the pictures: %s)' % e)
    gm = bpy.data.meshes.new('sand'); gm.from_pydata([(-5, -45, 0), (40, -45, ground(40)), (40, 0, ground(40)), (-5, 0, 0)], [], [(0, 1, 2, 3)])
    go = bpy.data.objects.new('sand', gm); scene.collection.objects.link(go); go.color = (0.8, 0.72, 0.55, 1.0)
    scene.render.engine = 'BLENDER_WORKBENCH'
    scene.display.shading.light = 'STUDIO'; scene.display.shading.color_type = 'OBJECT'; scene.display.shading.show_shadows = False; scene.display.shading.show_cavity = True
    scene.render.resolution_x, scene.render.resolution_y = 1280, 720
    cam = bpy.data.objects.new('cam', bpy.data.cameras.new('cam')); scene.collection.objects.link(cam); scene.camera = cam
    cam.data.clip_start = 0.05; cam.data.clip_end = 400.0
    shots = {'rig': ((15.5, -26.5, 2.4), (8.5, -32.0, 2.6), 24), 'stage': ((8.6, -29.2, 2.2), (6.4, -32.8, 1.3), 22), 'wide': ((30.0, -40.0, 5.0), (13.0, -27.0, 1.0), 28),
             'sand': ((27.5, -24.0, 0.6), (22.0, -28.0, -0.8), 24), 'bar': ((14.5, -20.0, 1.9), (9.5, -23.0, 1.2), 24), 'top': ((12.0, -27.0, 26.0), (12.0, -26.9, 0.0), 30)}
    os.makedirs(os.path.join(ROOT, 'build', 'trshot'), exist_ok=True)
    for name, (eye, tgt, lens) in shots.items():
        cam.location = eye; cam.data.lens = lens
        cam.rotation_euler = (Vector(tgt) - Vector(eye)).to_track_quat('-Z', 'Y').to_euler()
        scene.render.filepath = os.path.join(ROOT, 'build', 'trshot', 'party_model_%s.png' % name)
        bpy.ops.render.render(write_still=True)
print('PARTY DONE')
