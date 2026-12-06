# The dirt race track's DRESSING (2026-12-06): run in Blender -  blender -b --python tools/track/make_track_dress.py
# Writes assets/track/dress.mesh: what stands round the track beside the first kit's pieces (make_track_kit.py ->
# kit.mesh) - the small things a car scatters and the bigger things of a grass-roots circuit. The game sets copies
# of them where engine/track_dress.h says (vk_engine/places/race_track.cpp); the loose ones break as the roadside's
# things do (engine/prop_break.h).
# A group is "<piece>|<material>", as in the first kit; the materials are the yards' (q_*: quarry.cpp kQMats) or the
# track's own (t_*: race_track.cpp kTMats).
#
# Each piece's origin is its foot, on the ground. +X runs ALONG the track (the way it is driven), +Y is the driver's
# left, Z up. A piece with a FACE (a hoarding, the stand, a marshal's post, a light pole's arm) faces +Y: the game
# turns it so that +Y looks at the track. Game coordinates: x = X, y = Z, z = -Y.
#
#   LOOSE (a car scatters them)
#   cone                a traffic cone, 0.7 m
#   barrel_b/_r/_y      an empty oil drum, 0.88 m
#   sbale               a small straw bale, 1.0 x 0.46 x 0.36 m (stacked in walls)
#   crate               a wooden crate
#   pallet              a pallet (stacked)
#   SNAP AT THE FOOT
#   hoard_0 .. hoard_5  an advertising hoarding, plywood 3.0 x 1.0 m on two stakes (invented names)
#   fence               a wooden post-and-rail fence panel, 2.4 m
#   kerb                a low red and white board on two stakes, 1.16 m: a row of them marks a ramp's side
#   dist_1/_2/_3        a distance board before a tight bend: one, two, three bars
#   flagpole_r/_y/_b/_w a thin pole with a pennant, 4.2 m
#   lpole               a wooden light pole with a lamp on an arm, 5.6 m
#   STAND (solid)
#   marshal             a marshal's post: a raised deck under a tin roof
#   stand               a spectators' stand, 10 m, five rows
#   catchf              a catch fence panel, 3 m (posts, cables, mesh)
#   toilet              a portable toilet
#   tent                a pit awning, 6 x 4 m, on four legs
#   bowser              a water bowser on its trailer
#   tractor             the track's old tractor
#   wreck               a stripped car shell on its belly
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


def quad2(m, a, b, c, d): quad(m, a, b, c, d); quad(m, d, c, b, a)      # (seen from both sides)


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


def cone(m, p0, p1, r0, r1, seg=12, cap0=False, cap1=True):
    """A round bar from p0 (radius r0) to p1 (radius r1), smooth round, its ends closed when asked."""
    p0, p1 = Vector(p0), Vector(p1)
    ax, u, v = frame(p1 - p0)
    ring = [(u * math.cos(TAU * i / seg) + v * math.sin(TAU * i / seg)) for i in range(seg)]
    for i in range(seg):
        a, b = ring[i], ring[(i + 1) % seg]
        tri(m, p0 + a * r0, p1 + b * r1, p1 + a * r1, (a, b, a)); tri(m, p0 + a * r0, p0 + b * r0, p1 + b * r1, (a, b, b))
        if cap1 and r1 > 1e-4: tri(m, p1, p1 + a * r1, p1 + b * r1)
        if cap0 and r0 > 1e-4: tri(m, p0, p0 + b * r0, p0 + a * r0)


def cyl(m, p0, p1, r, seg=12, caps=True): cone(m, p0, p1, r, r, seg, caps, caps)


def tube(m, p0, p1, r0, r1, seg=10):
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


# ---- lettering: a 5 x 7 dot face, each row's runs one quad (a hoarding's name is geometry, as a road sign's) ----
FONT = {
    'A': ('01110', '10001', '10001', '11111', '10001', '10001', '10001'),
    'B': ('11110', '10001', '10001', '11110', '10001', '10001', '11110'),
    'C': ('01110', '10001', '10000', '10000', '10000', '10001', '01110'),
    'D': ('11110', '10001', '10001', '10001', '10001', '10001', '11110'),
    'E': ('11111', '10000', '10000', '11110', '10000', '10000', '11111'),
    'F': ('11111', '10000', '10000', '11110', '10000', '10000', '10000'),
    'G': ('01110', '10001', '10000', '10111', '10001', '10001', '01111'),
    'H': ('10001', '10001', '10001', '11111', '10001', '10001', '10001'),
    'I': ('11111', '00100', '00100', '00100', '00100', '00100', '11111'),
    'K': ('10001', '10010', '10100', '11000', '10100', '10010', '10001'),
    'L': ('10000', '10000', '10000', '10000', '10000', '10000', '11111'),
    'M': ('10001', '11011', '10101', '10101', '10001', '10001', '10001'),
    'N': ('10001', '11001', '10101', '10011', '10001', '10001', '10001'),
    'O': ('01110', '10001', '10001', '10001', '10001', '10001', '01110'),
    'P': ('11110', '10001', '10001', '11110', '10000', '10000', '10000'),
    'Q': ('01110', '10001', '10001', '10001', '10101', '10010', '01101'),
    'R': ('11110', '10001', '10001', '11110', '10100', '10010', '10001'),
    'S': ('01111', '10000', '10000', '01110', '00001', '00001', '11110'),
    'T': ('11111', '00100', '00100', '00100', '00100', '00100', '00100'),
    'U': ('10001', '10001', '10001', '10001', '10001', '10001', '01110'),
    'V': ('10001', '10001', '10001', '10001', '10001', '01010', '00100'),
    'W': ('10001', '10001', '10001', '10101', '10101', '11011', '10001'),
    'Y': ('10001', '10001', '01010', '00100', '00100', '00100', '00100'),
    'Z': ('11111', '00001', '00010', '00100', '01000', '10000', '11111'),
    ' ': ('00000',) * 7,
}


def text_y(m, s, y, z_mid, width, height):
    """`s` on the plane y = const facing +Y, centred on x = 0 about z_mid, no wider than `width`, `height` high.
    Seen from +Y the text runs toward -X."""
    cols = len(s) * 6 - 1
    px = min(width / cols, height / 7.0 * 0.72)
    pz = height / 7.0
    x_left = 0.5 * cols * px                       # (the reader's left is +X)
    for ci, ch in enumerate(s):
        g = FONT[ch]
        for r in range(7):
            row = g[r]; c = 0
            while c < 5:
                if row[c] != '1': c += 1; continue
                c0 = c
                while c < 5 and row[c] == '1': c += 1
                xa = x_left - (ci * 6 + c0) * px; xb = x_left - (ci * 6 + c) * px
                zt = z_mid + 0.5 * height - r * pz; zb = zt - pz
                quad(m, (xa, y, zb), (xb, y, zb), (xb, y, zt), (xa, y, zt))


# ---- the loose things ----
def traffic_cone():
    PIECE[0] = 'cone'
    box('t_orange', (-0.19, -0.19, 0.0), (0.19, 0.19, 0.035))
    cone('t_orange', (0, 0, 0.035), (0, 0, 0.30), 0.135, 0.095, seg=10, cap1=False)
    cone('q_paint_w', (0, 0, 0.30), (0, 0, 0.47), 0.095, 0.065, seg=10, cap1=False)
    cone('t_orange', (0, 0, 0.47), (0, 0, 0.70), 0.065, 0.028, seg=10)


def barrel(tag, mat):
    PIECE[0] = 'barrel_' + tag
    r, h = 0.29, 0.88
    cyl(mat, (0, 0, 0.0), (0, 0, h), r, seg=10)
    for z in (0.0, 0.29, 0.58, h - 0.025):                       # (the rolled hoops and the rims)
        cyl(mat, (0, 0, z), (0, 0, z + 0.025), r + 0.012, seg=10)
    cyl('q_plate', (0, 0, h - 0.02), (0, 0, h - 0.012), r - 0.02, seg=10)      # (the lid, sunk a little)
    cyl('q_black', (0.14, 0.0, h - 0.012), (0.14, 0.0, h + 0.012), 0.03, seg=6)   # (the bung)


def straw_bale():
    PIECE[0] = 'sbale'
    box('t_hay', (-0.50, -0.23, 0.0), (0.50, 0.23, 0.36))
    for x in (-0.24, 0.24):
        box('t_twine', (x - 0.008, -0.236, -0.004), (x + 0.008, 0.236, 0.366))


def crate():
    PIECE[0] = 'crate'
    box('q_wood', (-0.40, -0.30, 0.0), (0.40, 0.30, 0.56))
    for x in (-0.37, 0.37):                                      # (battens at the ends, and the lid's)
        for y in (-0.315, 0.300):
            box('q_desk', (x - 0.04, y, 0.0), (x + 0.04, y + 0.015, 0.56))
    box('q_desk', (-0.42, -0.32, 0.56), (0.42, 0.32, 0.60))


def pallet():
    PIECE[0] = 'pallet'
    for y in (-0.46, 0.0, 0.46):
        box('q_wood', (-0.60, y - 0.045, 0.0), (0.60, y + 0.045, 0.10))
    for x in (-0.52, -0.26, 0.0, 0.26, 0.52):
        box('q_wood', (x - 0.07, -0.50, 0.10), (x + 0.07, 0.50, 0.122))


# ---- the things that snap at the foot ----
HOARDS = (
    ('GRIZZO OIL', 'q_paint_y', 'q_paint_k'),
    ('MOLEHILL TYRES', 'q_paint_k', 'q_paint_w'),
    ('DUSTBOWL DINER', 'q_paint_r', 'q_paint_w'),
    ('TORQA TOOLS', 'q_paint_w', 'q_paint_b'),
    ('VOLTI SPARK', 'q_paint_b', 'q_paint_y'),
    ('KRANK PARTS', 'q_paint_g', 'q_paint_w'),
)


def hoarding(k):
    name, bg, fg = HOARDS[k]
    PIECE[0] = 'hoard_%d' % k
    for x in (-1.2, 1.2):                                        # (the stakes, behind)
        box('q_wood', (x - 0.035, -0.085, 0.0), (x + 0.035, -0.015, 1.42))
    box(bg, (-1.5, -0.015, 0.35), (1.5, 0.015, 1.35))
    # (a border and the name, on the face toward the track)
    y = 0.021
    for z0, z1 in ((0.38, 0.42), (1.28, 1.32)):
        quad(fg, (1.46, y, z0), (-1.46, y, z0), (-1.46, y, z1), (1.46, y, z1))
    text_y(fg, name, y, 0.85, 2.6, 0.50)


def fence():
    PIECE[0] = 'fence'
    box('q_wood', (-1.25, -0.05, 0.0), (-1.15, 0.05, 1.15))
    for z in (0.32, 0.66, 1.00):
        box('q_wood', (-1.20, 0.05, z), (1.20, 0.078, z + 0.10))


def dist_board(n):
    PIECE[0] = 'dist_%d' % n
    for y in (-0.30, 0.30):
        box('q_wood', (-0.03, y - 0.03, 0.0), (0.03, y + 0.03, 1.45))
    box('q_paint_w', (-0.045, -0.42, 0.65), (-0.03, 0.42, 1.45))
    x = -0.047                                                   # (bars on the face toward the oncoming car)
    for k in range(n):
        yc = (k - 0.5 * (n - 1)) * 0.22
        quad('q_paint_k', (x, yc - 0.06, 0.75), (x, yc - 0.06, 1.35), (x, yc + 0.06, 1.35), (x, yc + 0.06, 0.75))


def kerb():
    PIECE[0] = 'kerb'
    for x in (-0.45, 0.45):
        box('q_wood', (x - 0.025, -0.045, -0.25), (x + 0.025, -0.015, 0.30))
    box('q_paint_r', (-0.58, -0.015, 0.04), (0.0, 0.015, 0.32))
    box('q_paint_w', (0.0, -0.015, 0.04), (0.58, 0.015, 0.32))


def flagpole(tag, mat):
    PIECE[0] = 'flagpole_' + tag
    cyl('q_paint_w', (0, 0, 0), (0, 0, 4.2), 0.022, seg=6)
    quad2(mat, (0.022, 0, 4.15), (0.022, 0, 3.55), (0.95, 0, 3.85), (0.95, 0, 3.87))


def light_pole():
    PIECE[0] = 'lpole'
    cyl('q_wood', (0, 0, 0), (0, 0, 5.6), 0.085, seg=8)
    box('q_galv', (-0.03, 0.0, 5.30), (0.03, 0.95, 5.36))        # (the arm, toward the track)
    box('q_steel', (-0.16, 0.70, 5.16), (0.16, 1.10, 5.30))      # (the lamp)
    quad('q_lamp_w', (-0.13, 0.73, 5.155), (-0.13, 1.07, 5.155), (0.13, 1.07, 5.155), (0.13, 0.73, 5.155))


# ---- the things that stand ----
def marshal():
    PIECE[0] = 'marshal'
    for x in (-1.05, 1.05):
        for y in (-1.05, 1.05):
            box('q_wood', (x - 0.06, y - 0.06, -0.3), (x + 0.06, y + 0.06, 2.75))
    box('q_wood', (-1.15, -1.15, 0.50), (1.15, 1.15, 0.58))                      # (the deck)
    box('t_orange', (-1.12, 1.09, 0.58), (1.12, 1.12, 1.45))                     # (the board toward the track)
    quad('q_paint_w', (1.12, 1.122, 0.95), (-1.12, 1.122, 0.95), (-1.12, 1.122, 1.10), (1.12, 1.122, 1.10))
    for x in (-1.11, 1.08):                                                       # (rails at the sides)
        box('q_wood', (x, -1.10, 1.38), (x + 0.03, 1.10, 1.45))
    box('q_wood', (0.2, -1.4, 0.24), (1.0, -1.15, 0.30))                          # (a step behind)
    # the tin roof, falling to the back
    quad2('q_galv', (-1.35, -1.35, 2.62), (1.35, -1.35, 2.62), (1.35, 1.35, 2.88), (-1.35, 1.35, 2.88))
    # a yellow flag on a stick at one corner
    cyl('q_paint_w', (1.0, 1.0, 1.45), (1.25, 1.35, 2.35), 0.015, seg=5)
    quad2('q_paint_y', (1.25, 1.35, 2.35), (1.17, 1.24, 2.05), (1.62, 1.50, 1.98), (1.70, 1.61, 2.28))


def stand():
    PIECE[0] = 'stand'
    L, rows = 10.0, 5
    x0, x1 = -L / 2, L / 2
    for k in range(rows):                                         # (row 0 nearest the track, +Y)
        y = 1.75 - k * 0.80; z = 0.45 + k * 0.40
        box('q_wood', (x0, y - 0.28, z), (x1, y, z + 0.05))                      # (the seat)
        box('q_wood', (x0, y + 0.10, z - 0.40), (x1, y + 0.42, z - 0.36))        # (the foot board)
    for x in (x0 + 0.05, x0 + 2.5, 0.0, x1 - 2.5, x1 - 0.05):                     # (the frames)
        for k in range(rows):
            y = 1.75 - k * 0.80; z = 0.45 + k * 0.40
            box('q_galv', (x - 0.035, y - 0.20, -0.25), (x + 0.035, y - 0.13, z))
        box('q_galv', (x - 0.035, -1.80, -0.25), (x + 0.035, -1.73, 3.10))       # (the back post)
        box('q_galv', (x - 0.03, -1.75, 0.05), (x + 0.03, 1.60, 0.12))           # (the foot beam)
    for z in (2.45, 3.02):                                        # (the back rail)
        box('q_galv', (x0, -1.80, z), (x1, -1.74, z + 0.06))
    for x in (x0, x1 - 0.04):                                     # (side rails, stepping up)
        for k in range(rows):
            y = 1.75 - k * 0.80; z = 0.45 + k * 0.40
            box('q_galv', (x, y - 0.80, z + 0.80), (x + 0.04, y + 0.05, z + 0.86))
    box('q_paint_r', (x0, -1.82, 1.2), (x1, -1.80, 2.4))                          # (a board behind the top row)


def catch_fence():
    PIECE[0] = 'catchf'
    for x in (-1.5,):
        box('q_galv', (x - 0.04, -0.04, -0.3), (x + 0.04, 0.04, 2.9))
    for z in (0.15, 0.85, 1.55, 2.25, 2.85):
        box('q_steel', (-1.5, -0.012, z), (1.5, 0.012, z + 0.024))
    for i in range(1, 12):                                        # (the mesh: upright wires)
        x = -1.5 + i * 0.25
        box('q_steel', (x - 0.006, -0.006, 0.15), (x + 0.006, 0.006, 2.85))


def toilet():
    PIECE[0] = 'toilet'
    box('q_black', (-0.62, -0.62, -0.2), (0.62, 0.62, 0.10))
    box('t_loo', (-0.58, -0.58, 0.10), (0.58, 0.58, 2.20))
    box('q_paint_w', (-0.62, -0.62, 2.20), (0.62, 0.62, 2.30))
    box('q_paint_w', (-0.40, 0.58, 0.18), (0.40, 0.60, 2.05))                    # (the door, +Y)
    box('q_black', (0.28, 0.60, 1.05), (0.34, 0.63, 1.20))
    cyl('q_black', (-0.40, -0.40, 2.30), (-0.40, -0.40, 2.55), 0.04, seg=6)


def tent():
    PIECE[0] = 'tent'
    hx, hy, he, hr = 3.0, 2.0, 2.3, 3.2
    for x in (-hx, hx):
        for y in (-hy, hy):
            box('q_galv', (x - 0.03, y - 0.03, -0.2), (x + 0.03, y + 0.03, he))
    # the canvas: four slopes to a ridge along X, and a valance
    a, b, c, d = (-hx, -hy, he), (hx, -hy, he), (hx, hy, he), (-hx, hy, he)
    r0, r1 = (-hx + 1.2, 0.0, hr), (hx - 1.2, 0.0, hr)
    quad2('t_canvas', a, b, r1, r0); quad2('t_canvas', c, d, r0, r1)
    tri('t_canvas', b, c, r1); tri('t_canvas', c, b, r1); tri('t_canvas', d, a, r0); tri('t_canvas', a, d, r0)
    for (p, q) in ((a, b), (b, c), (c, d), (d, a)):
        p2, q2 = (p[0], p[1], he - 0.28), (q[0], q[1], he - 0.28)
        quad2('q_paint_r', p2, q2, q, p)


def bowser():
    PIECE[0] = 'bowser'
    cyl('q_tank', (-1.6, 0, 1.45), (1.6, 0, 1.45), 0.80, seg=16)
    for x in (-1.0, 1.0):                                         # (its cradle straps)
        tube('q_galv', (x - 0.04, 0, 1.45), (x + 0.04, 0, 1.45), 0.79, 0.815, seg=16)
    box('q_black', (-1.8, -0.75, 0.55), (1.8, 0.75, 0.70))                        # (the chassis)
    box('q_black', (1.8, -0.06, 0.55), (3.1, 0.06, 0.67))                         # (the drawbar)
    box('q_steel', (3.0, -0.15, 0.0), (3.14, 0.15, 0.58))
    cyl('q_galv', (0.0, 0.0, 2.22), (0.0, 0.0, 2.36), 0.22, seg=10)               # (the filler)
    cyl('q_galv', (-1.6, 0.0, 0.95), (-2.0, 0.0, 0.95), 0.05, seg=8)              # (the spray bar's feed)
    box('q_galv', (-2.04, -0.9, 0.90), (-1.98, 0.9, 0.96))
    for y in (-0.92, 0.92):
        tube('q_tyre', (-0.2, y - 0.13, 0.42), (-0.2, y + 0.13, 0.42), 0.16, 0.42, seg=12)
        cyl('q_steel', (-0.2, y - 0.10, 0.42), (-0.2, y + 0.10, 0.42), 0.17, seg=8)


def tractor():
    PIECE[0] = 'tractor'
    R, r = 0.74, 0.40
    box('q_paint_r', (0.2, -0.36, 0.80), (1.9, 0.36, 1.42))                       # (the bonnet)
    box('q_black', (1.9, -0.30, 0.86), (1.94, 0.30, 1.36))                        # (the grille)
    box('q_steel', (-0.9, -0.30, 0.55), (1.8, 0.30, 0.82))                        # (the engine and gearbox)
    box('q_paint_r', (-1.1, -0.45, 0.80), (0.2, 0.45, 1.05))                      # (the platform)
    box('q_seat', (-0.85, -0.25, 1.05), (-0.40, 0.25, 1.15)); box('q_seat', (-0.92, -0.25, 1.15), (-0.82, 0.25, 1.60))
    cyl('q_black', (0.0, 0.0, 1.20), (-0.25, 0.0, 1.55), 0.02, seg=5)             # (the steering column and wheel)
    tube('q_black', (-0.26, 0, 1.55), (-0.29, 0, 1.585), 0.15, 0.19, seg=10)
    cyl('q_steel', (1.3, 0.25, 1.42), (1.3, 0.25, 2.30), 0.035, seg=6)            # (the exhaust)
    for y in (-0.80, 0.80):
        tube('q_tyre', (-0.75, y - 0.22, R), (-0.75, y + 0.22, R), 0.36, R, seg=14)
        cyl('q_paint_y', (-0.75, y - 0.16, R), (-0.75, y + 0.16, R), 0.37, seg=10)
        box('q_paint_r', (-1.35, y - 0.26, 1.42), (-0.15, y + 0.26, 1.48))        # (the mudguards)
    for y in (-0.62, 0.62):
        tube('q_tyre', (1.45, y - 0.12, r), (1.45, y + 0.12, r), 0.18, r, seg=12)
        cyl('q_paint_y', (1.45, y - 0.09, r), (1.45, y + 0.09, r), 0.19, seg=8)
    box('q_steel', (1.40, -0.62, r - 0.04), (1.50, 0.62, r + 0.04))               # (the front axle)
    for x in (-1.05, 0.15):                                                       # (a roll frame and a tin roof)
        for y in (-0.44, 0.44):
            box('q_black', (x - 0.025, y - 0.025, 1.05), (x + 0.025, y + 0.025, 2.35))
    box('q_paint_w', (-1.2, -0.55, 2.35), (0.3, 0.55, 2.40))


def wreck():
    PIECE[0] = 'wreck'
    m = 't_rust'
    box(m, (-2.05, -0.82, 0.02), (2.05, 0.82, 0.62))                              # (the body's lower half, on its belly)
    # the cabin: pillars and a roof, no glass
    for x, zt in ((0.75, 1.22), (-0.15, 1.28), (-1.05, 1.24)):
        for y in (-0.76, 0.76):
            box(m, (x - 0.04, y - 0.04, 0.62), (x + 0.04, y + 0.04, zt))
    quad2(m, (0.80, -0.78, 1.22), (0.80, 0.78, 1.22), (-0.15, 0.78, 1.28), (-0.15, -0.78, 1.28))
    quad2(m, (-0.15, -0.78, 1.28), (-0.15, 0.78, 1.28), (-1.10, 0.78, 1.24), (-1.10, -0.78, 1.24))
    # the bonnet, sprung open; the boot's lid gone
    quad2('q_plate', (0.95, -0.74, 0.64), (0.95, 0.74, 0.64), (1.75, 0.74, 1.25), (1.75, -0.74, 1.25))
    box('q_black', (0.95, -0.55, 0.30), (1.80, 0.55, 0.60))                       # (the engine bay, dark)
    box('q_black', (-2.0, -0.7, 0.45), (-1.25, 0.7, 0.63))
    for x in (1.35, -1.35):                                                       # (the arches, empty)
        for y in (-0.83, 0.83):
            box('q_black', (x - 0.36, min(y, y - 0.01 * (1 if y > 0 else -1)), 0.02), (x + 0.36, y + 0.005 * (1 if y > 0 else -1), 0.42))
    box('t_orange', (-0.9, 0.821, 0.22), (0.6, 0.826, 0.50))                      # (what is left of its race paint)
    box('q_paint_w', (-0.4, 0.827, 0.26), (0.1, 0.830, 0.46))


for fn in (traffic_cone, lambda: barrel('b', 'q_drum'), lambda: barrel('r', 'q_paint_r'), lambda: barrel('y', 'q_paint_y'),
           straw_bale, crate, pallet, fence, kerb, light_pole, marshal, stand, catch_fence, toilet, tent, bowser, tractor, wreck):
    fn()
for k in range(len(HOARDS)): hoarding(k)
for n in (1, 2, 3): dist_board(n)
for tag, mat in (('r', 'q_paint_r'), ('y', 'q_paint_y'), ('b', 'q_paint_b'), ('w', 'q_paint_w')): flagpole(tag, mat)
n = write('dress.mesh')
pieces = sorted(set(g.split('|')[0] for g in G))
per = {}
for g, v in G.items(): per[g.split('|')[0]] = per.get(g.split('|')[0], 0) + len(v) // 3
print('assets/track/dress.mesh: %d triangles, %d groups, pieces: %s' % (n, len(G), ' '.join('%s:%d' % (p, per[p]) for p in pieces)))
