# The dirt race track's kit (2026-12-04): run in Blender -  blender -b --python tools/track/make_track_kit.py
# Writes assets/track/kit.mesh: the pieces the game sets along the track and in its paddock
# (vk_engine/places/race_track.cpp; the track itself: assets/world/home.track, engine/race_track.h).
# A group is "<piece>|<material>": the game takes each piece apart by its name and puts copies of it where
# the track wants them, the materials being the yards' (q_*: quarry.cpp kQMats) or the track's own (t_*).
#
# Each piece's origin is its foot, on the ground. Its +X runs ALONG the track (the way it is driven), +Y is the
# driver's left, Z up. Game coordinates: x = X, y = Z, z = -Y (as every model here).
#
#   tyres     a wall of old tyres, 2.4 m long: three stacks of three, the top tyres painted in turn
#   bale      a round bale of straw lying along the track (1.5 m across)
#   post      a marker post, white with a red head (1.1 m)
#   board_l / board_r   a corner board on two legs, red chevrons on white toward the oncoming car, pointing
#             the way the bend goes (l: left)
#   gantry    the start / finish gantry, 18 m across between its towers (centred on the track), a chequered
#             banner both sides
#   shed      a paddock shed 10 x 6 m, a roller door on its -Y side
#   trailer   a team's box trailer, 7.5 m
#   cabin     race control: a cabin with a window band
#   light     a floodlight mast, 12 m, four heads (the game puts its lamp at 11.4 m)
#   flag      a flag pole with a chequered flag
import bpy, math, os
from mathutils import Vector

OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), 'assets', 'track')
os.makedirs(OUT, exist_ok=True)
TAU = 2.0 * math.pi
G = {}
PIECE = ['']


def planar_uv(p, n):
    if abs(n.z) > 0.95: t, b = Vector((1, 0, 0)), Vector((0, 1, 0))
    else:
        t = Vector((0, 0, 1)).cross(n).normalized()
        b = n.cross(t).normalized()
    return (p.dot(t), -p.dot(b))


def tri(m, a, b, c, n=None):
    a, b, c = Vector(a), Vector(b), Vector(c)
    fn = (b - a).cross(c - a)
    if fn.length < 1e-10: return
    fn.normalize()
    N = [fn, fn, fn] if n is None else [Vector(x).normalized() for x in n]
    G.setdefault(PIECE[0] + '|' + m, []).extend([(a, N[0], planar_uv(a, fn)), (b, N[1], planar_uv(b, fn)), (c, N[2], planar_uv(c, fn))])


def quad(m, a, b, c, d): tri(m, a, b, c); tri(m, a, c, d)


def box(m, lo, hi):
    x0, y0, z0 = [min(a, b) for a, b in zip(lo, hi)]; x1, y1, z1 = [max(a, b) for a, b in zip(lo, hi)]
    quad(m, (x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1)); quad(m, (x0, y1, z0), (x1, y1, z0), (x1, y0, z0), (x0, y0, z0))
    quad(m, (x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1)); quad(m, (x1, y1, z0), (x0, y1, z0), (x0, y1, z1), (x1, y1, z1))
    quad(m, (x1, y0, z0), (x1, y1, z0), (x1, y1, z1), (x1, y0, z1)); quad(m, (x0, y1, z0), (x0, y0, z0), (x0, y0, z1), (x0, y1, z1))


def frame(ax):
    ax = Vector(ax).normalized()
    u = ax.cross(Vector((0, 0, 1)))
    if u.length < 1e-4: u = ax.cross(Vector((1, 0, 0)))
    u.normalize(); v = ax.cross(u)
    return ax, u, v


def cyl(m, p0, p1, r, seg=14, caps=True):
    p0, p1 = Vector(p0), Vector(p1)
    ax, u, v = frame(p1 - p0)
    ring = [(u * math.cos(TAU * i / seg) + v * math.sin(TAU * i / seg)) for i in range(seg)]
    for i in range(seg):
        a, b = ring[i], ring[(i + 1) % seg]
        tri(m, p0 + a * r, p1 + b * r, p1 + a * r, (a, b, a)); tri(m, p0 + a * r, p0 + b * r, p1 + b * r, (a, b, b))
    if caps:
        for i in range(seg):
            a, b = ring[i], ring[(i + 1) % seg]
            tri(m, p1, p1 + a * r, p1 + b * r); tri(m, p0, p0 + b * r, p0 + a * r)


def tube(m, p0, p1, r0, r1, seg=9):
    """A tyre: outer wall, inner wall (facing in), the two rings between."""
    p0, p1 = Vector(p0), Vector(p1)
    ax, u, v = frame(p1 - p0)
    ring = [(u * math.cos(TAU * i / seg) + v * math.sin(TAU * i / seg)) for i in range(seg)]
    for i in range(seg):
        a, b = ring[i], ring[(i + 1) % seg]
        tri(m, p0 + a * r1, p1 + b * r1, p1 + a * r1, (a, b, a)); tri(m, p0 + a * r1, p0 + b * r1, p1 + b * r1, (a, b, b))
        tri(m, p0 + a * r0, p1 + a * r0, p1 + b * r0, (-a, -a, -b)); tri(m, p0 + a * r0, p1 + b * r0, p0 + b * r0, (-a, -b, -b))
        quad(m, p1 + a * r0, p1 + a * r1, p1 + b * r1, p1 + b * r0)
        quad(m, p0 + b * r0, p0 + b * r1, p0 + a * r1, p0 + a * r0)


def write(name):
    with open(os.path.join(OUT, name), 'w') as f:
        for g, v in G.items():
            f.write('mesh %s %d\n' % (g, len(v) // 3))
            for p, n, uv in v:
                f.write('%.4f %.4f %.4f %.3f %.3f %.3f %.4f %.4f\n' % (p.x, p.z, -p.y, n.x, n.z, -n.y, uv[0], uv[1]))
    return sum(len(v) for v in G.values()) // 3


# ---- the pieces ----
def tyres():
    PIECE[0] = 'tyres'
    h, r1, r0 = 0.24, 0.34, 0.19
    for k, x in enumerate((-0.80, 0.0, 0.80)):
        for j in range(3):
            mat = 'q_paint_w' if (j == 2 and k % 2 == 0) else ('q_paint_r' if (j == 2) else 'q_tyre')
            tube(mat, (x, 0.0, j * h), (x, 0.0, (j + 1) * h - 0.01), r0, r1)
    # (a plank strapped along the front, at the cars' bumpers: the stacks read as one wall)
    box('q_wood', (-1.2, -0.40, 0.20), (1.2, -0.35, 0.42))


def bale():
    PIECE[0] = 'bale'
    r, L = 0.75, 1.2
    cyl('t_hay', (-L / 2, 0, r), (L / 2, 0, r), r, seg=18)
    for x in (-0.3, 0.3):                         # (the twine)
        tube('t_twine', (x - 0.02, 0, r), (x + 0.02, 0, r), r - 0.01, r + 0.012, seg=18)


def post():
    PIECE[0] = 'post'
    box('q_paint_w', (-0.06, -0.06, 0.0), (0.06, 0.06, 0.92))
    box('q_paint_r', (-0.065, -0.065, 0.92), (0.065, 0.065, 1.10))


def board(left):
    PIECE[0] = 'board_l' if left else 'board_r'
    for y in (-0.55, 0.55):
        box('q_galv', (-0.04, y - 0.04, 0.0), (0.04, y + 0.04, 1.75))
    box('q_paint_w', (-0.03, -0.75, 0.85), (0.03, 0.75, 1.75))
    # chevrons on the face toward -X (the oncoming car); the car's left is +Y
    x = -0.032
    s = 1.0 if left else -1.0
    for c in (-0.42, 0.0, 0.42):
        tip_y, back_y = c * s + 0.16 * s, c * s - 0.16 * s
        zt, zm, zb = 1.62, 1.30, 0.98
        w = 0.12 * s
        # a '<' (or '>'): two slanted bars meeting at the tip
        quad('q_paint_r', (x, back_y, zt), (x, tip_y, zm), (x, tip_y - w, zm), (x, back_y - w, zt)) if left else \
            quad('q_paint_r', (x, back_y - w, zt), (x, tip_y - w, zm), (x, tip_y, zm), (x, back_y, zt))
        quad('q_paint_r', (x, tip_y, zm), (x, back_y, zb), (x, back_y - w, zb), (x, tip_y - w, zm)) if left else \
            quad('q_paint_r', (x, tip_y - w, zm), (x, back_y - w, zb), (x, back_y, zb), (x, tip_y, zm))


def checker(x, y0, y1, z0, z1, n, rows, face):
    """Squares on a plane x = const, facing -X (face -1) or +X (face 1)."""
    dy, dz = (y1 - y0) / n, (z1 - z0) / rows
    for i in range(n):
        for j in range(rows):
            m = 'q_paint_k' if (i + j) % 2 == 0 else 'q_paint_w'
            a, b = y0 + i * dy, y0 + (i + 1) * dy
            c, d = z0 + j * dz, z0 + (j + 1) * dz
            if face < 0: quad(m, (x, a, c), (x, a, d), (x, b, d), (x, b, c))
            else: quad(m, (x, b, c), (x, b, d), (x, a, d), (x, a, c))


def gantry():
    PIECE[0] = 'gantry'
    for y in (-9.0, 9.0):
        box('q_concrete', (-0.7, y - 0.7, -0.3), (0.7, y + 0.7, 0.4))
        for dx in (-0.35, 0.35):                  # (a tower of four legs and rungs)
            for dy in (-0.35, 0.35):
                box('q_galv', (dx - 0.05, y + dy - 0.05, 0.4), (dx + 0.05, y + dy + 0.05, 6.6))
        for z in (1.0, 2.2, 3.4, 4.6, 5.8):
            box('q_galv', (-0.40, y - 0.40, z), (0.40, y + 0.40, z + 0.06))
    box('q_galv', (-0.45, -9.4, 6.6), (0.45, 9.4, 7.0))                 # (the beam)
    box('q_paint_r', (-0.22, -8.6, 5.3), (0.22, 8.6, 6.6))              # (the banner's board)
    checker(-0.225, -8.6, 8.6, 5.55, 6.35, 28, 2, -1)
    checker(0.225, -8.6, 8.6, 5.55, 6.35, 28, 2, 1)
    for y in (-3.0, 3.0):                                               # (the start lights' box over each half)
        box('q_paint_k', (-0.25, y - 0.8, 7.0), (0.25, y + 0.8, 7.45))
        for k in range(4):
            cyl('q_lamp_r', (-0.26, y - 0.6 + 0.4 * k, 7.22), (-0.30, y - 0.6 + 0.4 * k, 7.22), 0.12, seg=10)


def shed():
    PIECE[0] = 'shed'
    L, W, H, R = 10.0, 6.0, 3.6, 4.5
    box('q_concrete', (-L / 2 - 0.2, -W / 2 - 0.2, -0.3), (L / 2 + 0.2, W / 2 + 0.2, 0.12))
    x0, x1, y0, y1 = -L / 2, L / 2, -W / 2, W / 2
    quad('q_clad', (x0, y1, 0.12), (x1, y1, 0.12), (x1, y1, H), (x0, y1, H))                   # (back, +Y)
    quad('q_clad', (x1, y0, 0.12), (x0, y0, 0.12), (x0, y0, H), (x1, y0, H))                   # (front, -Y)
    for x, s in ((x0, -1), (x1, 1)):                                                        # (gable ends)
        a, b = (x, y0, 0.12), (x, y1, 0.12)
        if s > 0: quad('q_clad', a, b, (x, y1, H), (x, y0, H)); tri('q_clad', (x, y0, H), (x, y1, H), (x, 0.0, R))
        else: quad('q_clad', b, a, (x, y0, H), (x, y1, H)); tri('q_clad', (x, y1, H), (x, y0, H), (x, 0.0, R))
    quad('q_galv', (x0 - 0.3, y0 - 0.3, H - 0.1), (x1 + 0.3, y0 - 0.3, H - 0.1), (x1 + 0.3, 0.0, R), (x0 - 0.3, 0.0, R))
    quad('q_galv', (x1 + 0.3, y1 + 0.3, H - 0.1), (x0 - 0.3, y1 + 0.3, H - 0.1), (x0 - 0.3, 0.0, R), (x1 + 0.3, 0.0, R))
    quad('q_galv', (x0 - 0.3, 0.0, R - 0.06), (x1 + 0.3, 0.0, R - 0.06), (x1 + 0.3, y0 - 0.3, H - 0.16), (x0 - 0.3, y0 - 0.3, H - 0.16))
    quad('q_galv', (x1 + 0.3, 0.0, R - 0.06), (x0 - 0.3, 0.0, R - 0.06), (x0 - 0.3, y1 + 0.3, H - 0.16), (x1 + 0.3, y1 + 0.3, H - 0.16))
    quad('q_cabin_d', (2.8, y0 - 0.02, 0.12), (-2.8, y0 - 0.02, 0.12), (-2.8, y0 - 0.02, 3.1), (2.8, y0 - 0.02, 3.1))   # (the roller door)
    box('q_paint_r', (-L / 2, y0 - 0.04, 3.2), (L / 2, y0, 3.5))                                # (a red band under the eaves)


def trailer():
    PIECE[0] = 'trailer'
    box('q_paint_w', (-3.75, -1.25, 0.95), (3.75, 1.25, 3.6))
    box('q_paint_r', (-3.76, -1.26, 1.6), (3.76, 1.26, 1.9))
    box('q_black', (-3.6, -0.9, 0.55), (3.4, 0.9, 0.95))
    box('q_black', (3.4, -0.08, 0.55), (5.0, 0.08, 0.7))                 # (the drawbar)
    box('q_steel', (4.9, -0.2, 0.0), (5.1, 0.2, 0.6))                    # (its jockey wheel's leg)
    for x in (-1.1, 0.0):
        for y in (-1.0, 1.0):
            tube('q_tyre', (x, y - 0.12, 0.38), (x, y + 0.12, 0.38), 0.12, 0.38)
            cyl('q_steel', (x, y - 0.10, 0.38), (x, y + 0.10, 0.38), 0.14, seg=10)


def cabin():
    PIECE[0] = 'cabin'
    box('q_concrete', (-3.3, -1.5, -0.3), (3.3, 1.5, 0.25))
    box('q_cabin', (-3.0, -1.25, 0.25), (3.0, 1.25, 2.85))
    box('q_glass', (-2.7, -1.27, 1.3), (2.7, -1.24, 2.3))                 # (the window band toward the track, -Y)
    box('q_glass', (-3.02, -0.9, 1.3), (-2.99, 0.9, 2.3))
    box('q_cabin_d', (-3.2, -1.45, 2.85), (3.2, 1.45, 3.0))               # (the roof's lip)
    box('q_cabin_d', (2.0, 1.24, 0.25), (2.9, 1.27, 2.3))                 # (the door, behind)
    box('q_galv', (1.9, 1.27, 0.0), (3.0, 2.0, 0.25))                     # (its step)


def light():
    PIECE[0] = 'light'
    box('q_concrete', (-0.5, -0.5, -0.4), (0.5, 0.5, 0.3))
    cyl('q_galv', (0, 0, 0.3), (0, 0, 11.6), 0.14, seg=12)
    box('q_galv', (-0.06, -1.3, 11.45), (0.06, 1.3, 11.6))
    for y in (-1.0, -0.35, 0.35, 1.0):
        box('q_steel', (-0.32, y - 0.26, 11.6), (0.10, y + 0.26, 12.1))
        quad('q_lamp_w', (-0.33, y - 0.22, 11.65), (-0.33, y + 0.22, 11.65), (-0.33, y + 0.22, 12.05), (-0.33, y - 0.22, 12.05))


def flag():
    PIECE[0] = 'flag'
    cyl('q_galv', (0, 0, 0), (0, 0, 6.0), 0.05, seg=10)
    cyl('q_paint_w', (0, 0, 6.0), (0, 0, 6.08), 0.08, seg=10)
    for f in (-1, 1):                                                   # (both faces)
        dz, dy = 0.25, 0.25
        for i in range(6):
            for j in range(4):
                m = 'q_paint_k' if (i + j) % 2 == 0 else 'q_paint_w'
                y0, y1 = 0.06 + i * dy, 0.06 + (i + 1) * dy
                z0, z1 = 4.9 + j * dz, 4.9 + (j + 1) * dz
                xa = 0.005 * f
                if f > 0: quad(m, (xa, y1, z0), (xa, y1, z1), (xa, y0, z1), (xa, y0, z0))
                else: quad(m, (xa, y0, z0), (xa, y0, z1), (xa, y1, z1), (xa, y1, z0))


for fn in (tyres, bale, post, lambda: board(True), lambda: board(False), gantry, shed, trailer, cabin, light, flag):
    fn()
n = write('kit.mesh')
pieces = sorted(set(g.split('|')[0] for g in G))
print('assets/track/kit.mesh: %d triangles, %d groups, pieces: %s' % (n, len(G), ' '.join(pieces)))
