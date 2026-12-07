# The dirt race track's PIT (2026-12-06): run in Blender -  blender -b --python tools/track/make_pit.py
# Writes assets/track/pit.mesh (one piece, "pit|<material>", the materials the yards' q_* and the track's t_*: quarry.cpp
# kQMats, race_track.cpp kTMats - flat paints and the scans those name, no new texture) and assets/track/pit.col (its
# colliders and the spots the game's crew uses), both in the piece's own frame.
#
# The frame is the track kit's: the origin on the ground in the middle of the pit's apron, +X ALONG the track (the way
# it is driven), +Y the driver's left - the pit stands on the driver's RIGHT of the start straight, so +Y looks at the
# track -, Z up. Game coordinates: x = X, y = Z, z = -Y.
#
#   the apron        a concrete slab 25 x 7.2 m: the garages' floor and a strip before them, bay numbers. THE LANE in front
#                    (2026-12-07) is no longer concrete: it is the ground's dirt - the track's pit lane (home.track `pit`,
#                    a dirt line of the road system), and the game lays this piece's lane (`lane` in pit.col) on it
#   the garage       four bays of 5 x 5.6 m under one mono-pitch roof on steel portals, clad at the back and the ends,
#                    open to the lane; a canopy over the bays' mouths, rolled-up shutters, a fascia with the pit's name
#   in the bays      workbenches with a vice, pegboards hung with tools, shelves of cans and boxes, tyre racks and
#                    stacks, trolley jacks and axle stands, a parts washer, tool chests on castors, strip lights
#   the air          a compressor and its receiver in bay 1, a ring main under the canopy, a hose reel and a coiled
#                    hose with a wheel gun at every bay
#   the fuel         a fuel rig at the lane's far end behind a low bund: two drums on a rack, a tower tank on a frame
#                    with its hose and dry-break nozzle, an extinguisher, a drip tray
#   the pit wall     a low concrete wall along the track side with two gaps, bunting on poles over it, work lights
#   the timing stand on the wall: a raised deck under a roof, a desk with screens, stools, a lap board, an aerial
import math, os
from mathutils import Vector

OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), 'assets', 'track')
os.makedirs(OUT, exist_ok=True)
TAU = 2.0 * math.pi
G = {}
COL = []        # (x0, y0, z0, x1, y1, z1) in the piece's frame
SPOT = []       # (name, x, y, yaw degrees about Z: 0 looks along +X)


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
    G.setdefault('pit|' + m, []).extend([(a, N[0], planar_uv(a, fn)), (b, N[1], planar_uv(b, fn)), (c, N[2], planar_uv(c, fn))])


def quad(m, a, b, c, d): tri(m, a, b, c); tri(m, a, c, d)


def quad2(m, a, b, c, d): quad(m, a, b, c, d); quad(m, d, c, b, a)


def box(m, lo, hi, solid=False):
    x0, y0, z0 = [min(a, b) for a, b in zip(lo, hi)]; x1, y1, z1 = [max(a, b) for a, b in zip(lo, hi)]
    quad(m, (x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1)); quad(m, (x0, y1, z0), (x1, y1, z0), (x1, y0, z0), (x0, y0, z0))
    quad(m, (x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1)); quad(m, (x1, y1, z0), (x0, y1, z0), (x0, y1, z1), (x1, y1, z1))
    quad(m, (x1, y0, z0), (x1, y1, z0), (x1, y1, z1), (x1, y0, z1)); quad(m, (x0, y1, z0), (x0, y0, z0), (x0, y0, z1), (x0, y1, z1))
    if solid: collide(lo, hi)


def collide(lo, hi, piece=1.5):
    """A collider. A long thin one is cut into pieces along X so that the game's axis-aligned boxes stay thin when the
    pit is turned a few degrees with the track."""
    x0, y0, z0 = [min(a, b) for a, b in zip(lo, hi)]; x1, y1, z1 = [max(a, b) for a, b in zip(lo, hi)]
    n = max(1, int(math.ceil((x1 - x0) / piece))) if (y1 - y0) < 0.8 else 1
    for i in range(n):
        COL.append((x0 + (x1 - x0) * i / n, y0, z0, x0 + (x1 - x0) * (i + 1) / n, y1, z1))


def frame(ax):
    ax = Vector(ax).normalized()
    u = ax.cross(Vector((0, 0, 1)))
    if u.length < 1e-4: u = ax.cross(Vector((1, 0, 0)))
    u.normalize(); v = ax.cross(u)
    return ax, u, v


def cone(m, p0, p1, r0, r1, seg=12, cap0=False, cap1=True):
    p0, p1 = Vector(p0), Vector(p1)
    ax, u, v = frame(p1 - p0)
    ring = [(u * math.cos(TAU * i / seg) + v * math.sin(TAU * i / seg)) for i in range(seg)]
    for i in range(seg):
        a, b = ring[i], ring[(i + 1) % seg]
        tri(m, p0 + a * r0, p1 + b * r1, p1 + a * r1, (a, b, a)); tri(m, p0 + a * r0, p0 + b * r0, p1 + b * r1, (a, b, b))
        if cap1 and r1 > 1e-4: tri(m, p1, p1 + a * r1, p1 + b * r1)
        if cap0 and r0 > 1e-4: tri(m, p0, p0 + b * r0, p0 + a * r0)


def cyl(m, p0, p1, r, seg=12, caps=True): cone(m, p0, p1, r, r, seg, caps, caps)


def pipe(m, pts, r, seg=8):
    """A round bar through the points, a ball of a joint at each bend."""
    for a, b in zip(pts[:-1], pts[1:]): cyl(m, a, b, r, seg)


def torus(m, c, axis, R, r, seg=20, tseg=8):
    """A ring about `axis` through c: a tyre, a coil's turn."""
    c = Vector(c); ax, u, v = frame(axis)
    for i in range(seg):
        a0, a1 = TAU * i / seg, TAU * (i + 1) / seg
        for j in range(tseg):
            b0, b1 = TAU * j / tseg, TAU * (j + 1) / tseg
            def P(a, b):
                d = u * math.cos(a) + v * math.sin(a)
                n = d * math.cos(b) + ax * math.sin(b)
                return c + d * R + n * r, n
            (p00, n00), (p10, n10), (p11, n11), (p01, n01) = P(a0, b0), P(a1, b0), P(a1, b1), P(a0, b1)
            tri(m, p00, p10, p11, (n00, n10, n11)); tri(m, p00, p11, p01, (n00, n11, n01))


def tyre(c, axis, R=0.31, w=0.20, mat='q_tyre'):
    """A tyre lying or standing: a band with rounded shoulders and a dark hole."""
    c = Vector(c); ax, u, v = frame(axis)
    prof = [(R - 0.11, -0.5 * w), (R - 0.03, -0.5 * w), (R, -0.36 * w), (R, 0.36 * w), (R - 0.03, 0.5 * w), (R - 0.11, 0.5 * w), (R - 0.115, 0.0)]
    seg = 14
    for i in range(seg):
        a0, a1 = TAU * i / seg, TAU * (i + 1) / seg
        d0 = u * math.cos(a0) + v * math.sin(a0); d1 = u * math.cos(a1) + v * math.sin(a1)
        for k in range(len(prof)):
            (r0, h0), (r1, h1) = prof[k], prof[(k + 1) % len(prof)]
            quad(mat, c + d0 * r0 + ax * h0, c + d1 * r0 + ax * h0, c + d1 * r1 + ax * h1, c + d0 * r1 + ax * h1)


def helix(m, p0, p1, R, r, turns, seg=10):
    """A coiled hose hanging from p0 to p1."""
    p0, p1 = Vector(p0), Vector(p1)
    ax, u, v = frame(p1 - p0)
    n = int(turns * seg)
    pts = [p0 + (p1 - p0) * (i / n) + (u * math.cos(TAU * i / seg) + v * math.sin(TAU * i / seg)) * R for i in range(n + 1)]
    for a, b in zip(pts[:-1], pts[1:]): cyl(m, a, b, r, 5, False)


FONT = {
    'A': ('01110', '10001', '10001', '11111', '10001', '10001', '10001'), 'C': ('01110', '10001', '10000', '10000', '10000', '10001', '01110'),
    'D': ('11110', '10001', '10001', '10001', '10001', '10001', '11110'), 'E': ('11111', '10000', '10000', '11110', '10000', '10000', '11111'),
    'F': ('11111', '10000', '10000', '11110', '10000', '10000', '10000'), 'G': ('01110', '10001', '10000', '10111', '10001', '10001', '01111'),
    'I': ('11111', '00100', '00100', '00100', '00100', '00100', '11111'), 'K': ('10001', '10010', '10100', '11000', '10100', '10010', '10001'),
    'L': ('10000', '10000', '10000', '10000', '10000', '10000', '11111'), 'M': ('10001', '11011', '10101', '10101', '10001', '10001', '10001'),
    'N': ('10001', '11001', '10101', '10011', '10001', '10001', '10001'), 'O': ('01110', '10001', '10001', '10001', '10001', '10001', '01110'),
    'P': ('11110', '10001', '10001', '11110', '10000', '10000', '10000'), 'R': ('11110', '10001', '10001', '11110', '10100', '10010', '10001'),
    'S': ('01111', '10000', '10000', '01110', '00001', '00001', '11110'), 'T': ('11111', '00100', '00100', '00100', '00100', '00100', '00100'),
    'U': ('10001', '10001', '10001', '10001', '10001', '10001', '01110'), 'W': ('10001', '10001', '10001', '10101', '10101', '11011', '10001'),
    'Y': ('10001', '10001', '01010', '00100', '00100', '00100', '00100'),
    '1': ('00100', '01100', '00100', '00100', '00100', '00100', '01110'), '2': ('01110', '10001', '00001', '00110', '01000', '10000', '11111'),
    '3': ('11110', '00001', '00001', '01110', '00001', '00001', '11110'), '4': ('00010', '00110', '01010', '10010', '11111', '00010', '00010'),
    ' ': ('00000',) * 7,
}


def text_y(m, s, x_mid, y, z_mid, width, height):
    """`s` on the plane y = const facing +Y, centred on x_mid about z_mid. Seen from +Y the text runs toward -X."""
    cols = len(s) * 6 - 1
    px = min(width / cols, height / 7.0 * 0.72)
    pz = height / 7.0
    x_left = x_mid + 0.5 * cols * px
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


def text_floor(m, s, x_mid, y_mid, z, width, height):
    """`s` painted on the floor, read from the lane (+Y side): its top toward -Y."""
    cols = len(s) * 6 - 1
    px = min(width / cols, height / 7.0 * 0.72)
    py = height / 7.0
    x_left = x_mid + 0.5 * cols * px
    for ci, ch in enumerate(s):
        g = FONT[ch]
        for r in range(7):
            row = g[r]; c = 0
            while c < 5:
                if row[c] != '1': c += 1; continue
                c0 = c
                while c < 5 and row[c] == '1': c += 1
                xa = x_left - (ci * 6 + c0) * px; xb = x_left - (ci * 6 + c) * px
                yt = y_mid - 0.5 * height + r * py; yb = yt + py
                quad(m, (xa, yb, z), (xb, yb, z), (xb, yt, z), (xa, yt, z))


# ---- the measures ----
AX, AY = 12.5, 7.0              # the apron's half sizes
SLAB = 0.06                     # its top over the origin's ground (the game sinks the piece so that this is a step of a few cm)
BAYS, BAY_W = 4, 5.0
GX = 0.5 * BAYS * BAY_W         # the garage's half length: 10
GY0, GY1 = -6.6, -1.0           # its back and its mouth
H_FRONT, H_BACK = 3.9, 3.2      # the roof's underside at the mouth and at the back
WALL_Y = 6.0                    # the pit wall's line
APRON_Y = 0.2                   # the concrete ends here toward the track: beyond it the lane is the ground's dirt (2026-12-07)
LANE_Y = 2.5                    # the lane's middle (the game puts the track's pit lane here)
FOOT = -0.45                    # what stands on the lane's dirt goes this far down (the ground is not level to the centimetre)


def apron():
    # the slab, with a skirt that goes down into the ground (the land is not level to the centimetre)
    box('q_concrete', (-AX, -AY, -0.9), (AX, APRON_Y, SLAB))
    z = SLAB + 0.004
    # (the lane before it is dirt: no paint there - a white line along the concrete's edge)
    box('q_paint_w', (-AX + 0.3, APRON_Y - 0.2, z), (AX - 0.3, APRON_Y - 0.08, z + 0.002))
    # each bay: a yellow box on the floor where the car stands, its number before it
    for b in range(BAYS):
        xc = -GX + (b + 0.5) * BAY_W
        for (a0, a1) in (((xc - 1.5, GY0 + 1.6), (xc + 1.5, GY0 + 1.68)), ((xc - 1.5, GY1 - 0.3), (xc + 1.5, GY1 - 0.22)),
                         ((xc - 1.5, GY0 + 1.6), (xc - 1.42, GY1 - 0.22)), ((xc + 1.42, GY0 + 1.6), (xc + 1.5, GY1 - 0.22))):
            box('q_paint_y', (a0[0], a0[1], z), (a1[0], a1[1], z + 0.002))
        text_floor('q_paint_w', str(b + 1), xc, GY1 + 0.45, z + 0.001, 0.6, 0.7)
    # oil stains: dark thin patches
    for (x, y, r) in ((-6.8, -3.6, 0.5), (3.1, -4.1, 0.38), (7.6, -2.9, 0.44)):
        cyl('q_black', (x, y, z - 0.003), (x, y, z + 0.0005), r, 10)


def garage():
    # the portals: a column at every bay line, front and back, a rafter over them
    for i in range(BAYS + 1):
        x = -GX + i * BAY_W
        box('q_steel', (x - 0.09, GY1 - 0.18, SLAB), (x + 0.09, GY1, H_FRONT), True)
        box('q_steel', (x - 0.09, GY0, SLAB), (x + 0.09, GY0 + 0.18, H_BACK), True)
        # the rafter, sloping: a box drawn as two quads' worth of beam
        y0, y1 = GY0, GY1 + 1.6                         # (it runs on over the lane as the canopy's arm)
        zb0, zb1 = H_BACK, H_FRONT + (H_FRONT - H_BACK) * 1.6 / (GY1 - GY0)
        for dx in (-0.07, 0.07):
            quad2('q_steel', (x + dx, y0, zb0 - 0.22), (x + dx, y1, zb1 - 0.22), (x + dx, y1, zb1), (x + dx, y0, zb0))
        quad('q_steel', (x - 0.07, y0, zb0 - 0.22), (x + 0.07, y0, zb0 - 0.22), (x + 0.07, y1, zb1 - 0.22), (x - 0.07, y1, zb1 - 0.22))
        box('q_plate', (x - 0.16, GY1 - 0.26, SLAB), (x + 0.16, GY1 + 0.08, SLAB + 0.02))      # (base plates)
        # a yellow and black guard on the front column's foot
        box('q_yellow', (x - 0.12, GY1 - 0.21, SLAB + 0.02), (x + 0.12, GY1 + 0.03, SLAB + 0.9))
        for k in range(3):
            box('q_black', (x - 0.122, GY1 - 0.212, SLAB + 0.12 + k * 0.28), (x + 0.122, GY1 + 0.032, SLAB + 0.24 + k * 0.28))
    # the roof: corrugated sheet on purlins, from the back out over the lane
    y0, y1 = GY0 - 0.35, GY1 + 1.6
    slope = (H_FRONT - H_BACK) / (GY1 - GY0)
    zr = lambda y: H_BACK + (y - GY0) * slope
    n = 56
    for i in range(n):                                   # (the corrugation runs down the slope: ribs along Y)
        xa = -GX - 0.4 + (2 * GX + 0.8) * i / n; xb = -GX - 0.4 + (2 * GX + 0.8) * (i + 1) / n
        up = 0.05 if i % 2 == 0 else 0.0
        quad2('q_clad', (xa, y0, zr(y0) + 0.03 + up), (xb, y0, zr(y0) + 0.03 + 0.05 - up), (xb, y1, zr(y1) + 0.03 + 0.05 - up), (xa, y1, zr(y1) + 0.03 + up))
    for y in (GY0 + 0.1, GY0 + 1.9, GY0 + 3.7, GY1 - 0.1, GY1 + 1.5):
        box('q_galv', (-GX - 0.3, y - 0.04, zr(y) - 0.07), (GX + 0.3, y + 0.04, zr(y) + 0.03))
    box('q_galv', (-GX - 0.42, y1 - 0.02, zr(y1) - 0.10), (GX + 0.42, y1 + 0.10, zr(y1) + 0.02))      # (the gutter)
    for x in (-GX - 0.3, GX + 0.3):
        pipe('q_galv', [(x, y1 + 0.04, zr(y1) - 0.08), (x, GY1 + 0.12, zr(y1) - 0.5), (x, GY1 + 0.12, SLAB + 0.1)], 0.045)
    # the back wall and the two ends: corrugated cladding on rails, a plinth of blocks
    box('q_block', (-GX, GY0 - 0.02, SLAB), (GX, GY0 + 0.16, SLAB + 1.0))
    box('q_clad', (-GX, GY0, SLAB + 1.0), (GX, GY0 + 0.07, H_BACK))
    collide((-GX, GY0 - 0.05, 0.0), (GX, GY0 + 0.18, H_BACK))
    for i in range(40):
        x = -GX + (2 * GX) * (i + 0.5) / 40
        box('q_clad', (x - 0.05, GY0 - 0.03, SLAB + 1.0), (x + 0.05, GY0, H_BACK))
    for sx in (-1, 1):
        x = sx * GX
        box('q_block', (x - 0.09, GY0, SLAB), (x + 0.09, GY1 - 0.18, SLAB + 1.0))
        # (the end wall follows the roof's slope)
        quad2('q_clad', (x, GY0, SLAB + 1.0), (x, GY1 - 0.18, SLAB + 1.0), (x, GY1 - 0.18, zr(GY1 - 0.18)), (x, GY0, zr(GY0)))
        for k in range(12):
            y = GY0 + (GY1 - 0.18 - GY0) * (k + 0.5) / 12
            box('q_clad', (x - 0.02 * sx, y - 0.05, SLAB + 1.0), (x + 0.03 * sx, y + 0.05, zr(y) - 0.02))
        for k in range(4):                               # (cut along Y: thin boxes for the game)
            ya = GY0 + (GY1 - GY0) * k / 4; yb = GY0 + (GY1 - GY0) * (k + 1) / 4
            COL.append((x - 0.1, ya, 0.0, x + 0.1, yb, H_BACK))
    # partitions between the bays: mesh screens on a low rail, so the crew sees through
    for i in range(1, BAYS):
        x = -GX + i * BAY_W
        box('q_steel', (x - 0.03, GY0 + 0.2, SLAB + 0.95), (x + 0.03, GY1 - 1.6, SLAB + 1.0))
        for k in range(9):
            y = GY0 + 0.3 + k * 0.45
            box('q_grate', (x - 0.012, y - 0.012, SLAB + 1.0), (x + 0.012, y + 0.012, 2.4))
        for zz in (1.35, 1.7, 2.05, 2.4):
            box('q_grate', (x - 0.012, GY0 + 0.2, zz - 0.012), (x + 0.012, GY0 + 3.95, zz + 0.012))
        box('q_block', (x - 0.07, GY0 + 0.2, SLAB), (x + 0.07, GY1 - 1.6, SLAB + 0.95))
        COL.append((x - 0.08, GY0 + 0.2, 0.0, x + 0.08, GY0 + 2.2, 2.4)); COL.append((x - 0.08, GY0 + 2.2, 0.0, x + 0.08, GY1 - 1.6, 2.4))
    # the fascia over the mouths with the pit's name, the rolled shutters behind it, a number over every bay
    zf = H_FRONT - 0.55
    box('q_paint_k', (-GX - 0.1, GY1 - 0.02, zf), (GX + 0.1, GY1 + 0.05, H_FRONT + 0.02))
    box('t_orange', (-GX - 0.1, GY1 + 0.05, zf), (GX + 0.1, GY1 + 0.056, zf + 0.06))
    text_y('q_paint_w', 'DIRT TRACK PIT CREW', 0.0, GY1 + 0.056, zf + 0.33, 9.0, 0.30)
    for b in range(BAYS):
        xc = -GX + (b + 0.5) * BAY_W
        cyl('q_galv', (xc - 2.25, GY1 - 0.30, zf - 0.02), (xc + 2.25, GY1 - 0.30, zf - 0.02), 0.17, 10)          # (the shutter's roll)
        box('q_galv', (xc - 2.3, GY1 - 0.33, zf - 0.55), (xc + 2.3, GY1 - 0.27, zf - 0.15))                   # (a hand's breadth of curtain down)
        for k in range(4): box('q_steel', (xc - 2.3, GY1 - 0.335, zf - 0.53 + k * 0.1), (xc + 2.3, GY1 - 0.265, zf - 0.515 + k * 0.1))
        box('q_paint_y', (xc + 1.75, GY1 + 0.056, zf + 0.12), (xc + 2.35, GY1 + 0.060, zf + 0.52))
        text_y('q_paint_k', str(b + 1), xc + 2.05, GY1 + 0.061, zf + 0.32, 0.4, 0.30)
        # two strip lights under the roof, lit
        for y in (GY0 + 1.7, GY0 + 3.9):
            box('q_galv', (xc - 0.75, y - 0.07, zr(y) - 0.30), (xc + 0.75, y + 0.07, zr(y) - 0.25))
            box('q_lamp_w', (xc - 0.72, y - 0.05, zr(y) - 0.33), (xc + 0.72, y + 0.05, zr(y) - 0.30))
            for x in (xc - 0.6, xc + 0.6): cyl('q_galv', (x, y, zr(y) - 0.25), (x, y, zr(y) - 0.05), 0.008, 4, False)
        SPOT.append(('bay%d' % (b + 1), xc, 0.5 * (GY0 + 1.64 + GY1 - 0.26), 90.0))


def bench(x0, x1, y0, tools=True):
    """A workbench against the back wall: a timber top on a steel frame, a shelf under it, a pegboard over it."""
    y1 = y0 + 0.7
    box('q_wood', (x0, y0, SLAB + 0.86), (x1, y1, SLAB + 0.92))
    for x in (x0 + 0.05, x1 - 0.05):
        for y in (y0 + 0.05, y1 - 0.05): box('q_steel', (x - 0.025, y - 0.025, SLAB), (x + 0.025, y + 0.025, SLAB + 0.86))
    box('q_plate', (x0 + 0.04, y0 + 0.04, SLAB + 0.25), (x1 - 0.04, y1 - 0.04, SLAB + 0.27))
    collide((x0, y0, 0.0), (x1, y1, SLAB + 0.92))
    # on the shelf: an oil drum on its side, boxes of parts
    box('q_cont', (x0 + 0.15, y0 + 0.12, SLAB + 0.27), (x0 + 0.6, y1 - 0.12, SLAB + 0.55))
    box('q_desk', (x0 + 0.7, y0 + 0.15, SLAB + 0.27), (x0 + 1.1, y1 - 0.15, SLAB + 0.50))
    # a vice at one end
    xv = x1 - 0.35
    box('q_paint_b', (xv - 0.07, y1 - 0.26, SLAB + 0.92), (xv + 0.07, y1 - 0.04, SLAB + 0.98))
    box('q_paint_b', (xv - 0.06, y1 - 0.10, SLAB + 0.98), (xv + 0.06, y1 - 0.06, SLAB + 1.10))
    box('q_paint_b', (xv - 0.06, y1 + 0.00, SLAB + 0.98), (xv + 0.06, y1 + 0.04, SLAB + 1.10))
    cyl('q_chrome', (xv, y1 - 0.2, SLAB + 1.02), (xv, y1 + 0.16, SLAB + 1.02), 0.012, 6)
    cyl('q_chrome', (xv - 0.09, y1 + 0.15, SLAB + 1.02), (xv + 0.09, y1 + 0.15, SLAB + 1.02), 0.008, 5)
    # things left on the top: a rag, a can, a torque wrench, a gearbox casing
    box('q_paint_r', (x0 + 0.25, y0 + 0.2, SLAB + 0.92), (x0 + 0.5, y0 + 0.42, SLAB + 0.935))
    cyl('q_paint_y', (x0 + 0.8, y0 + 0.3, SLAB + 0.92), (x0 + 0.8, y0 + 0.3, SLAB + 1.12), 0.05, 8)
    cyl('q_chrome', (x0 + 1.05, y0 + 0.5, SLAB + 0.935), (x0 + 1.5, y0 + 0.38, SLAB + 0.935), 0.012, 6)
    box('q_galv', (x0 + 1.7, y0 + 0.18, SLAB + 0.92), (x0 + 2.05, y0 + 0.5, SLAB + 1.12))
    if not tools: return
    # the pegboard, hung with tools: spanners by size, hammers, a hacksaw, screwdrivers, pliers
    zp0, zp1 = SLAB + 1.15, SLAB + 2.05
    box('q_desk', (x0, y0 + 0.07, zp0), (x1, y0 + 0.09, zp1))
    yf = y0 + 0.095
    n = int((x1 - x0 - 0.5) / 0.14)
    for i in range(min(n, 9)):                           # (spanners, each a little shorter)
        x = x0 + 0.2 + i * 0.12; ln = 0.42 - i * 0.03
        box('q_chrome', (x - 0.012, yf, zp1 - 0.1 - ln), (x + 0.012, yf + 0.008, zp1 - 0.1))
        box('q_chrome', (x - 0.03, yf, zp1 - 0.12), (x + 0.03, yf + 0.008, zp1 - 0.07))
        box('q_chrome', (x - 0.025, yf, zp1 - 0.13 - ln), (x + 0.025, yf + 0.008, zp1 - 0.09 - ln))
    xh = x0 + 1.45
    for k in range(2):                                   # (hammers)
        box('q_wood', (xh + k * 0.2 - 0.012, yf, zp0 + 0.12), (xh + k * 0.2 + 0.012, yf + 0.02, zp0 + 0.48))
        box('q_plate', (xh + k * 0.2 - 0.06, yf, zp0 + 0.46), (xh + k * 0.2 + 0.06, yf + 0.035, zp0 + 0.52))
    xs = xh + 0.5
    box('q_paint_r', (xs, yf, zp0 + 0.42), (xs + 0.42, yf + 0.012, zp0 + 0.45))      # (a hacksaw's frame)
    box('q_paint_r', (xs, yf, zp0 + 0.30), (xs + 0.02, yf + 0.012, zp0 + 0.45)); box('q_paint_r', (xs + 0.40, yf, zp0 + 0.30), (xs + 0.42, yf + 0.012, zp0 + 0.45))
    box('q_chrome', (xs, yf, zp0 + 0.30), (xs + 0.42, yf + 0.004, zp0 + 0.31)); box('q_black', (xs + 0.40, yf, zp0 + 0.22), (xs + 0.45, yf + 0.02, zp0 + 0.34))
    for k in range(6):                                   # (screwdrivers in a rail)
        x = x0 + 0.25 + k * 0.09
        cyl(('q_paint_y', 'q_paint_r')[k % 2], (x, yf + 0.02, zp0 + 0.18), (x, yf + 0.02, zp0 + 0.28), 0.014, 6)
        cyl('q_chrome', (x, yf + 0.02, zp0 + 0.04), (x, yf + 0.02, zp0 + 0.18), 0.004, 4)
    box('q_steel', (x0 + 0.2, yf, zp0 + 0.17), (x0 + 0.78, yf + 0.04, zp0 + 0.185))


def shelves(x0, x1, y0):
    """Steel shelving against the back wall: cans of oil, boxes, a coil of cable, brake discs."""
    y1 = y0 + 0.45
    for x in (x0, x1):
        for y in (y0, y1): box('q_galv', (x - 0.02, y - 0.02, SLAB), (x + 0.02, y + 0.02, SLAB + 2.1))
    for k, z in enumerate((0.15, 0.65, 1.15, 1.65, 2.08)):
        box('q_galv', (x0, y0, SLAB + z), (x1, y1, SLAB + z + 0.025))
        if z > 2.0: break
        w = (x1 - x0)
        if k == 0:
            for i in range(3): cyl(('q_paint_b', 'q_paint_r', 'q_tank')[i], (x0 + 0.2 + i * 0.36, y0 + 0.22, SLAB + z + 0.025), (x0 + 0.2 + i * 0.36, y0 + 0.22, SLAB + z + 0.40), 0.14, 10)
        elif k == 1:
            for i in range(int(w / 0.22) - 1): box(('q_paint_y', 'q_paint_k', 'q_paint_r', 'q_cont')[i % 4], (x0 + 0.08 + i * 0.22, y0 + 0.08, SLAB + z + 0.025), (x0 + 0.25 + i * 0.22, y0 + 0.32, SLAB + z + 0.30))
        elif k == 2:
            box('q_desk', (x0 + 0.06, y0 + 0.05, SLAB + z + 0.025), (x0 + 0.56, y1 - 0.05, SLAB + z + 0.33))
            for i in range(4): cyl('q_plate', (x0 + 0.85, y0 + 0.22, SLAB + z + 0.03 + i * 0.035), (x0 + 0.85, y0 + 0.22, SLAB + z + 0.055 + i * 0.035), 0.15, 12)      # (brake discs)
        else:
            torus('q_black', (x0 + 0.3, y0 + 0.22, SLAB + z + 0.07), (0, 0, 1), 0.16, 0.035, 12, 6)
            box('q_cabin', (x0 + 0.62, y0 + 0.06, SLAB + z + 0.025), (x0 + 1.05, y1 - 0.06, SLAB + z + 0.25))
    collide((x0, y0, 0.0), (x1, y1, SLAB + 2.1))


def tyre_stack(x, y, n, lean=0.0):
    for i in range(n): tyre((x + lean * i, y, SLAB + 0.10 + i * 0.205), (0, 0, 1))
    COL.append((x - 0.32, y - 0.32, 0.0, x + 0.32, y + 0.32, SLAB + 0.205 * n))


def tyre_rack(x0, x1, y):
    """A rack of tyres standing in two rows, on rails."""
    for z in (SLAB + 0.25, SLAB + 1.15):
        for yy in (y - 0.16, y + 0.16): cyl('q_galv', (x0, yy, z), (x1, yy, z), 0.02, 6)
        n = int((x1 - x0 - 0.1) / 0.23)
        for i in range(n): tyre((x0 + 0.16 + i * 0.23, y, z + 0.30), (1, 0, 0))
    for x in (x0, x1):
        for yy in (y - 0.2, y + 0.2): box('q_galv', (x - 0.02, yy - 0.02, SLAB), (x + 0.02, yy + 0.02, SLAB + 1.85))
    collide((x0, y - 0.33, 0.0), (x1, y + 0.33, SLAB + 1.85))


def trolley_jack(x, y, ang):
    c, s = math.cos(ang), math.sin(ang)
    P = lambda a, b, z: (x + a * c - b * s, y + a * s + b * c, SLAB + z)
    # the chassis: two side plates and a saddle arm, four wheels, a long handle
    for b in (-0.13, 0.13):
        quad2('q_paint_r', P(-0.35, b, 0.04), P(0.33, b, 0.04), P(0.33, b, 0.13), P(-0.35, b, 0.17))
        cyl('q_plate', P(0.27, b - 0.02, 0.045), P(0.27, b + 0.02, 0.045), 0.045, 8)
        cyl('q_plate', P(-0.30, b * 1.35 - 0.02, 0.04), P(-0.30, b * 1.35 + 0.02, 0.04), 0.04, 8)
    quad2('q_paint_r', P(-0.35, -0.13, 0.17), P(-0.35, 0.13, 0.17), P(0.1, 0.13, 0.15), P(0.1, -0.13, 0.15))
    cyl('q_plate', P(0.22, 0.0, 0.13), P(0.22, 0.0, 0.20), 0.055, 8)
    cyl('q_steel', P(-0.30, 0.0, 0.16), P(-0.95, 0.0, 0.85), 0.016, 6)
    cyl('q_black', P(-0.86, 0.0, 0.755), P(-0.97, 0.0, 0.872), 0.022, 6)


def axle_stand(x, y):
    for a in range(3):
        d = (math.cos(TAU * a / 3), math.sin(TAU * a / 3))
        cyl('q_paint_y', (x + d[0] * 0.14, y + d[1] * 0.14, SLAB), (x, y, SLAB + 0.28), 0.012, 5)
    cyl('q_plate', (x, y, SLAB + 0.2), (x, y, SLAB + 0.42), 0.02, 6)
    box('q_plate', (x - 0.05, y - 0.02, SLAB + 0.42), (x + 0.05, y + 0.02, SLAB + 0.45))


def tool_chest(x, y, mat='q_paint_r'):
    """A roller cabinet: drawers with bright handles, a top box, castors."""
    box(mat, (x - 0.38, y - 0.24, SLAB + 0.10), (x + 0.38, y + 0.24, SLAB + 0.95))
    box(mat, (x - 0.36, y - 0.22, SLAB + 0.95), (x + 0.36, y + 0.22, SLAB + 1.32))
    for k in range(5):
        z = SLAB + 0.16 + k * 0.155
        box('q_paint_k', (x - 0.36, y + 0.24, z), (x + 0.36, y + 0.243, z + 0.006))
        box('q_chrome', (x - 0.30, y + 0.243, z + 0.07), (x + 0.30, y + 0.258, z + 0.085))
    for k in range(3):
        box('q_chrome', (x - 0.28, y + 0.22, SLAB + 1.0 + k * 0.1), (x + 0.28, y + 0.235, SLAB + 1.012 + k * 0.1))
    for dx in (-0.32, 0.32):
        for dy in (-0.18, 0.18): cyl('q_black', (dx + x - 0.02, y + dy, SLAB + 0.05), (dx + x + 0.02, y + dy, SLAB + 0.05), 0.05, 8)
    COL.append((x - 0.38, y - 0.24, 0.0, x + 0.38, y + 0.24, SLAB + 1.32))


def compressor(x, y):
    """A workshop compressor: a receiver lying on feet, the pump and motor on top, a gauge, the first leg of the main."""
    cyl('q_paint_b', (x - 0.7, y, SLAB + 0.5), (x + 0.7, y, SLAB + 0.5), 0.30, 14)
    for sx in (-1, 1):
        torus('q_paint_b', (x + sx * 0.7, y, SLAB + 0.5), (1, 0, 0), 0.2, 0.1, 12, 6)
        box('q_paint_k', (x + sx * 0.5 - 0.04, y - 0.3, SLAB), (x + sx * 0.5 + 0.04, y + 0.3, SLAB + 0.25))
    box('q_plate', (x - 0.5, y - 0.2, SLAB + 0.78), (x + 0.5, y + 0.2, SLAB + 0.82))
    cyl('q_steel', (x - 0.42, y, SLAB + 0.98), (x - 0.02, y, SLAB + 0.98), 0.15, 12)                # (the motor)
    for k in range(6): cyl('q_plate', (x - 0.38 + k * 0.06, y, SLAB + 0.98), (x - 0.365 + k * 0.06, y, SLAB + 0.98), 0.165, 12)
    box('q_paint_k', (x + 0.1, y - 0.16, SLAB + 0.82), (x + 0.44, y + 0.16, SLAB + 1.02))                # (the pump: crankcase, two finned pots)
    for dx in (0.18, 0.36):
        cyl('q_galv', (x + dx, y, SLAB + 1.02), (x + dx, y, SLAB + 1.28), 0.07, 10)
        for k in range(5): cyl('q_plate', (x + dx, y, SLAB + 1.04 + k * 0.045), (x + dx, y, SLAB + 1.05 + k * 0.045), 0.092, 10)
    torus('q_black', (x + 0.03, y + 0.19, SLAB + 0.98), (0, 1, 0), 0.16, 0.012, 14, 4)                      # (the belt guard's rim)
    cyl('q_paint_w', (x + 0.62, y + 0.31, SLAB + 0.62), (x + 0.62, y + 0.33, SLAB + 0.62), 0.05, 10)       # (the gauge)
    pipe('q_galv', [(x + 0.44, y, SLAB + 1.15), (x + 0.6, y, SLAB + 1.15), (x + 0.6, y, SLAB + 0.8)], 0.012, 6)
    COL.append((x - 0.9, y - 0.34, 0.0, x + 0.9, y + 0.34, SLAB + 1.3))


def air(zm):
    """The ring main under the canopy with a drop, a reel and a coiled hose with a wheel gun at every bay."""
    y = GY1 + 0.35
    pipe('q_paint_b', [(-GX + 0.9, GY0 + 0.6, SLAB + 0.8), (-GX + 0.9, GY0 + 0.6, zm), (-GX + 0.9, y, zm), (GX - 0.3, y, zm)], 0.022, 8)
    for b in range(BAYS):
        xc = -GX + (b + 0.5) * BAY_W - 1.9
        pipe('q_paint_b', [(xc, y, zm), (xc, y, zm - 0.25)], 0.018, 6)
        # the reel: a drum between two cheeks on a bracket
        cyl('q_paint_r', (xc - 0.09, y, zm - 0.45), (xc + 0.09, y, zm - 0.45), 0.2, 14)
        cyl('q_black', (xc - 0.07, y, zm - 0.45), (xc + 0.07, y, zm - 0.45), 0.16, 12)
        box('q_steel', (xc - 0.11, y - 0.03, zm - 0.45), (xc + 0.11, y + 0.03, zm - 0.22))
        # the coiled hose down to a hook at hand height, the wheel gun hanging on it
        helix('q_paint_y', (xc, y + 0.05, zm - 0.65), (xc + 0.25, y + 0.1, SLAB + 1.55), 0.045, 0.008, 22)
        gx, gy, gz = xc + 0.27, y + 0.1, SLAB + 1.42
        cyl('q_steel', (gx, gy - 0.09, gz), (gx, gy + 0.11, gz), 0.035, 8)
        box('q_black', (gx - 0.022, gy - 0.02, gz - 0.16), (gx + 0.022, gy + 0.03, gz))
        cyl('q_chrome', (gx, gy + 0.11, gz), (gx, gy + 0.16, gz), 0.014, 6)


def fuel_rig(x, y):
    """Behind a low bund: two drums on a rack, a tower tank on a frame with its hose and nozzle, an extinguisher."""
    # the bund: a steel tray with a lip
    box('q_plate', (x - 1.5, y - 1.0, SLAB), (x + 1.5, y + 1.0, SLAB + 0.02))
    for (a, b) in (((x - 1.5, y - 1.0), (x + 1.5, y - 0.96)), ((x - 1.5, y + 0.96), (x + 1.5, y + 1.0)), ((x - 1.5, y - 1.0), (x - 1.46, y + 1.0)), ((x + 1.46, y - 1.0), (x + 1.5, y + 1.0))):
        box('q_yellow', (a[0], a[1], SLAB), (b[0], b[1], SLAB + 0.14))
    # the tower: four legs, cross braces, a tank lying on top, a sight tube, the hose down to a nozzle on a hook
    tx = x - 0.7
    for dx in (-0.4, 0.4):
        for dy in (-0.35, 0.35): box('q_paint_r', (tx + dx - 0.025, y + dy - 0.025, SLAB), (tx + dx + 0.025, y + dy + 0.025, SLAB + 2.3))
    for dy in (-0.35, 0.35):
        cyl('q_paint_r', (tx - 0.4, y + dy, SLAB + 0.3), (tx + 0.4, y + dy, SLAB + 1.2), 0.012, 5); cyl('q_paint_r', (tx + 0.4, y + dy, SLAB + 0.3), (tx - 0.4, y + dy, SLAB + 1.2), 0.012, 5)
        cyl('q_paint_r', (tx - 0.4, y + dy, SLAB + 1.25), (tx + 0.4, y + dy, SLAB + 2.2), 0.012, 5)
    box('q_plate', (tx - 0.45, y - 0.4, SLAB + 2.3), (tx + 0.45, y + 0.4, SLAB + 2.33))
    cyl('q_paint_r', (tx - 0.55, y, SLAB + 2.68), (tx + 0.55, y, SLAB + 2.68), 0.34, 14)
    box('q_paint_w', (tx - 0.3, y + 0.33, SLAB + 2.6), (tx + 0.3, y + 0.345, SLAB + 2.78))
    text_y('q_paint_r', 'FUEL', tx, y + 0.346, SLAB + 2.69, 0.5, 0.13)
    cyl('q_galv', (tx, y, SLAB + 3.02), (tx, y, SLAB + 3.1), 0.06, 8)                                  # (the filler cap)
    cyl('q_glass', (tx + 0.56, y + 0.1, SLAB + 2.45), (tx + 0.56, y + 0.1, SLAB + 2.9), 0.012, 6)      # (the sight tube)
    pipe('q_black', [(tx + 0.3, y + 0.2, SLAB + 2.36), (tx + 0.42, y + 0.42, SLAB + 1.9), (tx + 0.44, y + 0.5, SLAB + 0.9), (tx + 0.35, y + 0.52, SLAB + 0.6),
                     (tx + 0.2, y + 0.5, SLAB + 0.9), (tx + 0.2, y + 0.42, SLAB + 1.35)], 0.022, 7)
    cyl('q_chrome', (tx + 0.2, y + 0.42, SLAB + 1.35), (tx + 0.2, y + 0.6, SLAB + 1.42), 0.03, 8)      # (the dry-break nozzle)
    # two drums on a cradle, lying, with taps
    for k, m in enumerate(('q_paint_r', 'q_paint_y')):
        dx = x + 0.55 + k * 0.0; dz = SLAB + 0.42 + k * 0.62
        cyl(m, (dx, y - 0.44, dz), (dx, y + 0.44, dz), 0.29, 12)
        for yy in (-0.44, -0.15, 0.15, 0.415): cyl(m, (dx, y + yy, dz), (dx, y + yy + 0.025, dz), 0.302, 12)
        cyl('q_chrome', (dx, y + 0.44, dz - 0.2), (dx, y + 0.56, dz - 0.2), 0.02, 6)
    for dy in (-0.3, 0.3):
        box('q_steel', (x + 0.2, y + dy - 0.03, SLAB), (x + 0.9, y + dy + 0.03, SLAB + 0.13))
        box('q_steel', (x + 0.2, y + dy - 0.03, SLAB + 0.71), (x + 0.9, y + dy + 0.03, SLAB + 0.75))
        for dx in (0.22, 0.88): box('q_steel', (x + dx - 0.02, y + dy - 0.03, SLAB), (x + dx + 0.02, y + dy + 0.03, SLAB + 0.75))
    # a funnel and jerry cans
    for k in range(3):
        box(('q_paint_r', 'q_paint_g', 'q_paint_r')[k], (x + 1.05, y - 0.8 + k * 0.42, SLAB + 0.02), (x + 1.4, y - 0.62 + k * 0.42, SLAB + 0.48))
        cyl('q_black', (x + 1.3, y - 0.71 + k * 0.42, SLAB + 0.48), (x + 1.3, y - 0.71 + k * 0.42, SLAB + 0.53), 0.025, 6)
    cone('q_galv', (x - 0.05, y - 0.7, SLAB + 0.02), (x - 0.05, y - 0.7, SLAB + 0.3), 0.02, 0.15, 10, False, False)
    # the extinguisher on a post, a sign over it
    box('q_galv', (x - 1.44, y + 0.86, SLAB), (x - 1.38, y + 0.92, SLAB + 1.9))
    cyl('q_paint_r', (x - 1.41, y + 1.02, SLAB + 0.55), (x - 1.41, y + 1.02, SLAB + 1.05), 0.075, 10)
    cyl('q_black', (x - 1.41, y + 1.02, SLAB + 1.05), (x - 1.41, y + 1.02, SLAB + 1.14), 0.03, 6)
    box('q_paint_r', (x - 1.56, y + 0.925, SLAB + 1.55), (x - 1.26, y + 0.93, SLAB + 1.85))
    box('q_paint_w', (x - 1.5, y + 0.931, SLAB + 1.62), (x - 1.32, y + 0.934, SLAB + 1.78))
    COL.append((x - 1.5, y - 1.0, 0.0, x + 1.5, y + 1.0, SLAB + 2.9))


def work_light(x, y, ang):
    """A tripod with two flood lamps, lit."""
    for a in range(3):
        d = (math.cos(ang + TAU * a / 3), math.sin(ang + TAU * a / 3))
        cyl('q_paint_y', (x + d[0] * 0.45, y + d[1] * 0.45, SLAB), (x, y, SLAB + 0.9), 0.014, 5)
    cyl('q_galv', (x, y, SLAB + 0.5), (x, y, SLAB + 2.1), 0.016, 6)
    c, s = math.cos(ang), math.sin(ang)
    box('q_galv', (x - 0.32 * abs(s) - 0.02, y - 0.32 * abs(c) - 0.02, SLAB + 2.06), (x + 0.32 * abs(s) + 0.02, y + 0.32 * abs(c) + 0.02, SLAB + 2.1))
    for k in (-1, 1):
        px, py = x - s * 0.24 * k, y + c * 0.24 * k
        box('q_paint_y', (px - 0.11, py - 0.11, SLAB + 2.1), (px + 0.11, py + 0.11, SLAB + 2.3))
        quad('q_lamp_w', (px + c * 0.112 - s * 0.09, py + s * 0.112 + c * 0.09, SLAB + 2.12), (px + c * 0.112 + s * 0.09, py + s * 0.112 - c * 0.09, SLAB + 2.12),
             (px + c * 0.112 + s * 0.09, py + s * 0.112 - c * 0.09, SLAB + 2.28), (px + c * 0.112 - s * 0.09, py + s * 0.112 + c * 0.09, SLAB + 2.28))
    COL.append((x - 0.1, y - 0.1, 0.0, x + 0.1, y + 0.1, SLAB + 2.3))


def pit_wall():
    """A low concrete wall along the track side, two gaps for the crew, bunting over it, the timing stand on it."""
    segs = ((-AX + 0.2, -8.0), (-5.6, -2.2), (2.2, 5.6), (8.0, AX - 0.2))
    for (x0, x1) in segs:
        box('q_concrete', (x0, WALL_Y - 0.14, FOOT), (x1, WALL_Y + 0.14, SLAB + 0.92))
        box('q_paint_w', (x0, WALL_Y + 0.14, SLAB + 0.62), (x1, WALL_Y + 0.146, SLAB + 0.92))      # (a white band on the track side)
        n = int((x1 - x0) / 0.6)
        for i in range(n):
            if i % 2 == 0: box('q_paint_r', (x0 + i * (x1 - x0) / n, WALL_Y + 0.146, SLAB + 0.62), (x0 + (i + 1) * (x1 - x0) / n, WALL_Y + 0.150, SLAB + 0.92))
        collide((x0, WALL_Y - 0.14, 0.0), (x1, WALL_Y + 0.14, SLAB + 0.92))
    # bunting: poles at the wall's ends and gaps, a sagging line of pennants between them
    poles = (-AX + 0.3, -8.0, -5.6, 5.6, 8.0, AX - 0.3)
    for x in poles: cyl('q_galv', (x, WALL_Y, SLAB + 0.92), (x, WALL_Y, SLAB + 3.3), 0.022, 6)
    cols = ('q_paint_r', 'q_paint_y', 'q_paint_b', 'q_paint_w', 't_orange')
    k = 0
    for xa, xb in zip(poles[:-1], poles[1:]):
        n = max(2, int((xb - xa) / 0.42))
        for i in range(n):
            t0, t1 = i / n, (i + 1) / n
            sag = lambda t: SLAB + 3.25 - 0.35 * 4.0 * t * (1.0 - t) * min(1.0, (xb - xa) / 6.0)
            x0, x1 = xa + (xb - xa) * t0, xa + (xb - xa) * t1
            quad2(cols[k % len(cols)], (x0 + 0.03, WALL_Y, sag(t0)), (x1 - 0.03, WALL_Y, sag(t1)), (0.5 * (x0 + x1), WALL_Y, 0.5 * (sag(t0) + sag(t1)) - 0.30), (0.5 * (x0 + x1), WALL_Y, 0.5 * (sag(t0) + sag(t1)) - 0.30))
            cyl('q_black', (x0, WALL_Y, sag(t0)), (x1, WALL_Y, sag(t1)), 0.004, 3, False)
            k += 1
    # THE TIMING STAND astride the wall's middle gap: a deck 1.1 m up on a steel frame, steps from the lane, a roof,
    # a desk with two screens facing the lane side, stools, a lap board on the track side, an aerial
    x0, x1, y0, y1, zd = -2.0, 2.0, WALL_Y - 1.5, WALL_Y + 0.5, SLAB + 1.10
    for x in (x0 + 0.06, x1 - 0.06):
        for y in (y0 + 0.06, y1 - 0.06):
            box('q_steel', (x - 0.05, y - 0.05, FOOT), (x + 0.05, y + 0.05, zd + 2.25))
            COL.append((x - 0.06, y - 0.06, 0.0, x + 0.06, y + 0.06, zd + 2.25))
    box('q_grate', (x0, y0, zd - 0.06), (x1, y1, zd))
    box('q_steel', (x0, y0, zd - 0.16), (x1, y0 + 0.06, zd - 0.06)); box('q_steel', (x0, y1 - 0.06, zd - 0.16), (x1, y1, zd - 0.06))
    for sx in (x0, x1 - 0.05):
        cyl('q_steel', (sx + 0.025, y0 + 0.06, SLAB + 0.1), (sx + 0.025, y1 - 0.06, zd - 0.1), 0.014, 5)
    COL.append((x0, y0, zd - 0.16, x1, y1, zd))
    # rails round the deck (not on the steps' side), kick plates
    for (a, b) in (((x0, y1), (x1, y1)), ((x0, y0), (x0, y1)), ((x1, y0), (x1, y1)), ((x0 + 1.0, y0), (x1, y0))):
        for z in (zd + 0.55, zd + 1.05): cyl('q_paint_y', (a[0], a[1], z), (b[0], b[1], z), 0.018, 6)
    box('q_paint_k', (x0, y1 - 0.02, zd), (x1, y1, zd + 0.12))
    # the steps from the lane
    for i in range(5):
        box('q_grate', (x0 + 0.05, y0 - 0.25 * (5 - i), SLAB + 0.2 * (i + 1) - 0.03), (x0 + 0.95, y0 - 0.25 * (4 - i), SLAB + 0.2 * (i + 1)))
    for sx in (x0 + 0.05, x0 + 0.95):
        cyl('q_steel', (sx, y0 - 1.25, FOOT), (sx, y0, zd - 0.05), 0.02, 5)
        cyl('q_paint_y', (sx, y0 - 1.25, SLAB + 0.9), (sx, y0, zd + 0.9), 0.018, 6)
        cyl('q_paint_y', (sx, y0 - 1.25, FOOT), (sx, y0 - 1.25, SLAB + 0.9), 0.018, 6)
    COL.append((x0 + 0.05, y0 - 1.25, 0.0, x0 + 0.95, y0, SLAB + 0.6))
    # the roof: a shallow tin mono-pitch with a striped valance
    zt = zd + 2.25
    quad2('q_clad', (x0 - 0.3, y0 - 0.3, zt + 0.02), (x1 + 0.3, y0 - 0.3, zt + 0.02), (x1 + 0.3, y1 + 0.5, zt + 0.22), (x0 - 0.3, y1 + 0.5, zt + 0.22))
    for i in range(10):
        xa = x0 - 0.3 + (x1 - x0 + 0.6) * i / 10; xb = x0 - 0.3 + (x1 - x0 + 0.6) * (i + 1) / 10
        box(('q_paint_r', 'q_paint_w')[i % 2], (xa, y1 + 0.5, zt + 0.0), (xb, y1 + 0.505, zt + 0.22))
        box(('q_paint_r', 'q_paint_w')[i % 2], (xa, y0 - 0.305, zt - 0.2), (xb, y0 - 0.3, zt + 0.02))
    # the desk along the track side, two screens (lit), a keyboard, a stopwatch board, headsets
    box('q_desk', (x0 + 0.3, y1 - 0.62, zd + 0.72), (x1 - 0.3, y1 - 0.1, zd + 0.76))
    for x in (x0 + 0.35, x1 - 0.35): box('q_steel', (x - 0.02, y1 - 0.6, zd), (x + 0.02, y1 - 0.12, zd + 0.72))
    for sx in (-0.7, 0.45):
        box('q_paint_k', (sx - 0.3, y1 - 0.24, zd + 0.86), (sx + 0.3, y1 - 0.2, zd + 1.24))
        box('q_screen', (sx - 0.27, y1 - 0.245, zd + 0.89), (sx + 0.27, y1 - 0.24, zd + 1.21))
        box('q_paint_k', (sx - 0.05, y1 - 0.26, zd + 0.76), (sx + 0.05, y1 - 0.2, zd + 0.88))
        box('q_paint_k', (sx - 0.2, y1 - 0.5, zd + 0.76), (sx + 0.2, y1 - 0.36, zd + 0.775))
    torus('q_black', (1.3, y1 - 0.4, zd + 0.80), (0, 0, 1), 0.08, 0.018, 10, 5)
    for sx in (-0.7, 0.45):                              # (stools)
        cyl('q_seat', (sx, y1 - 0.95, zd + 0.60), (sx, y1 - 0.95, zd + 0.66), 0.17, 12)
        cyl('q_chrome', (sx, y1 - 0.95, zd), (sx, y1 - 0.95, zd + 0.60), 0.02, 6)
        torus('q_chrome', (sx, y1 - 0.95, zd + 0.22), (0, 0, 1), 0.13, 0.01, 12, 4)
        SPOT.append(('stool', sx, y1 - 0.95, 90.0))
    # the lap board hung on the track side: a black board, "LAP 3" in white
    box('q_paint_k', (x0 + 0.5, y1 + 0.02, zd - 0.95), (x0 + 2.1, y1 + 0.05, zd - 0.15))
    text_y('q_paint_w', 'LAP 3', x0 + 1.3, y1 + 0.051, zd - 0.55, 1.4, 0.5)
    box('q_paint_k', (x1 - 1.6, y1 + 0.02, zd - 0.95), (x1 - 0.4, y1 + 0.05, zd - 0.15))
    text_y('q_paint_y', 'PIT', x1 - 1.0, y1 + 0.051, zd - 0.55, 1.0, 0.5)
    cyl('q_galv', (x1 - 0.1, y1 - 0.1, zt), (x1 - 0.1, y1 - 0.1, zt + 2.4), 0.012, 5)      # (the aerial)
    cyl('q_lamp_a', (x0 + 0.1, y1 - 0.1, zt + 0.22), (x0 + 0.1, y1 - 0.1, zt + 0.38), 0.07, 10)   # (an amber beacon)


def fit_out():
    back = GY0 + 0.18
    # bay 1: the compressor, shelves, a bench, a rack of tyres at the side
    x0 = -GX
    compressor(x0 + 1.25, back + 0.5)
    shelves(x0 + 2.5, x0 + 3.7, back + 0.02)
    tyre_rack(x0 + 0.5, x0 + 2.4, GY0 + 3.6) if False else None
    tyre_stack(x0 + 0.55, GY0 + 2.2, 4); tyre_stack(x0 + 0.55, GY0 + 2.95, 3, 0.01); tyre_stack(x0 + 0.6, GY0 + 3.7, 5)
    tool_chest(x0 + 4.35, back + 0.3)
    # bay 2: a long bench with the pegboard, a jack and stands on the floor
    x0 = -GX + BAY_W
    bench(x0 + 0.5, x0 + 3.4, back + 0.02)
    tool_chest(x0 + 4.2, back + 0.3, 'q_paint_b')
    trolley_jack(x0 + 0.9, GY0 + 2.6, 0.5); axle_stand(x0 + 4.4, GY0 + 2.4); axle_stand(x0 + 4.55, GY0 + 2.9)
    # bay 3: shelves, a bench, a parts washer (a tub on legs with a lid up), tyres
    x0 = -GX + 2 * BAY_W
    shelves(x0 + 0.4, x0 + 1.9, back + 0.02)
    bench(x0 + 2.2, x0 + 4.6, back + 0.02, True)
    trolley_jack(x0 + 4.1, GY0 + 2.9, 2.4); axle_stand(x0 + 0.6, GY0 + 2.5)
    tyre_stack(x0 + 0.55, GY0 + 3.6, 3)
    # bay 4: the tyre racks and the welding corner (a set of bottles on a trolley, a screen)
    x0 = -GX + 3 * BAY_W
    tyre_rack(x0 + 0.5, x0 + 3.3, back + 0.4)
    for k, m in enumerate(('q_paint_b', 'q_paint_r')):       # (gas bottles)
        cyl(m, (x0 + 3.9 + k * 0.3, back + 0.3, SLAB + 0.08), (x0 + 3.9 + k * 0.3, back + 0.3, SLAB + 1.35), 0.11, 10)
        cyl('q_galv', (x0 + 3.9 + k * 0.3, back + 0.3, SLAB + 1.35), (x0 + 3.9 + k * 0.3, back + 0.3, SLAB + 1.5), 0.035, 6)
    box('q_steel', (x0 + 3.7, back + 0.12, SLAB + 0.04), (x0 + 4.4, back + 0.48, SLAB + 0.08))
    for dx in (3.72, 4.38): cyl('q_black', (x0 + dx, back + 0.1, SLAB + 0.07), (x0 + dx, back + 0.5, SLAB + 0.07), 0.07, 8)
    COL.append((x0 + 3.7, back + 0.1, 0.0, x0 + 4.4, back + 0.5, SLAB + 1.5))
    tool_chest(x0 + 4.4, GY0 + 2.4, 'q_paint_y')
    trolley_jack(x0 + 1.2, GY0 + 3.2, -0.6)
    # in front of the garage, on the lane's inner strip: tyre stacks between the bays, work lights, a wheel on its side
    for i in (1, 2, 3):
        x = -GX + i * BAY_W
        tyre_stack(x - 0.45, GY1 + 0.45, 3 if i != 2 else 2)
    tyre((GX - 0.9, GY1 + 0.7, SLAB + 0.31), (0.25, 1, 0))
    work_light(-GX + 0.7, GY1 + 0.6, 0.6); work_light(GX - 2.2, GY1 + 0.55, 2.2)
    air(H_FRONT - 0.75)
    # the fuel rig at the lane's far end (the way out), behind its bund
    fuel_rig(AX - 2.1, -4.2)
    # the near end (the way in): a board with the pit's rules, a bin, a broom against the wall
    box('q_galv', (-AX + 0.7, -5.4, SLAB), (-AX + 0.76, -5.34, SLAB + 2.2)); box('q_galv', (-AX + 0.7, -3.9, SLAB), (-AX + 0.76, -3.84, SLAB + 2.2))
    box('q_paint_w', (-AX + 0.715, -5.4, SLAB + 1.0), (-AX + 0.745, -3.84, SLAB + 2.1))
    for k in range(5): box('q_paint_k', (-AX + 0.746, -5.25, SLAB + 1.82 - k * 0.17), (-AX + 0.75, -4.0 - 0.2 * (k % 2), SLAB + 1.88 - k * 0.17))
    box('q_paint_r', (-AX + 0.746, -5.3, SLAB + 1.95), (-AX + 0.75, -3.95, SLAB + 2.06))
    COL.append((-AX + 0.68, -5.42, 0.0, -AX + 0.78, -3.82, SLAB + 2.2))
    cyl('q_paint_g', (-AX + 1.0, -6.2, SLAB), (-AX + 1.0, -6.2, SLAB + 0.85), 0.26, 10)
    cyl('q_wood', (-GX - 0.25, GY1 - 0.5, SLAB), (-GX - 0.12, GY1 - 0.5, SLAB + 1.4), 0.015, 5)
    box('q_wood', (-GX - 0.4, GY1 - 0.53, SLAB), (-GX - 0.1, GY1 - 0.47, SLAB + 0.06))


apron(); garage(); fit_out(); pit_wall()
# WHERE THE GAME'S PEOPLE AND ITS RECOVERY PICKUP STAND (the piece's frame: x, y, the way they face in degrees about
# Z, 0 = along +X): the crew at ease in front of the bays, the drivers by the wall's gap nearest the grid, the
# pickup beside the lane past the garages' far end.
for i, (x, y, a) in enumerate(((-6.2, -0.2, 80.0), (-2.4, 0.3, 100.0), (2.8, -0.1, 70.0), (6.4, 0.4, 110.0))): SPOT.append(('crew%d' % i, x, y, a))
for i, (x, y, a) in enumerate(((-9.6, 4.9, 60.0), (-8.6, 5.2, 95.0), (-7.4, 4.8, 120.0))): SPOT.append(('driver%d' % i, x, y, a))
SPOT.append(('pickup', AX + 4.5, -3.0, 0.0))     # (2026-12-07: beside the lane past the garages' far end - in the lane it stood in a car's way)
SPOT.append(('lane_in', -AX - 3.0, 2.5, 0.0)); SPOT.append(('lane_out', AX + 3.0, 2.5, 0.0))


def write():
    n = 0
    with open(os.path.join(OUT, 'pit.mesh'), 'w') as f:
        for g, v in G.items():
            f.write('mesh %s %d\n' % (g, len(v) // 3)); n += len(v) // 3
            for p, nn, uv in v:
                f.write('%.4f %.4f %.4f %.3f %.3f %.3f %.4f %.4f\n' % (p.x, p.z, -p.y, nn.x, nn.z, -nn.y, uv[0], uv[1]))
    with open(os.path.join(OUT, 'pit.col'), 'w') as f:
        f.write('# The pit\'s colliders and spots, in the piece\'s own GAME frame (x along the track, y up, z to the driver\'s right:\n')
        f.write('# away from the track). tools/track/make_pit.py writes this; vk_engine/minigame/race_pit.cpp reads it.\n')
        f.write('#   size <half length x> <half depth z> <slab top y>\n#   box <x0> <y0> <z0> <x1> <y1> <z1>\n#   spot <name> <x> <z> <yaw: radians, the game\'s, in the piece\'s frame - 0 looks toward -z (the track)>\n')
        f.write('size %.3f %.3f %.3f\n' % (AX, AY, SLAB))
        f.write('# (2026-12-07) slab <z0> <z1>: the concrete across, from the lane\'s edge to the back; lane <z>: the lane\'s middle\n')
        f.write('slab %.3f %.3f\n' % (-APRON_Y, AY))
        f.write('lane %.3f\n' % (-LANE_Y))
        for (x0, y0, z0, x1, y1, z1) in COL:
            f.write('box %.3f %.3f %.3f %.3f %.3f %.3f\n' % (x0, z0, -y1, x1, z1, -y0))
        for (name, x, y, a) in SPOT:
            # (Blender angle a about Z from +X -> the game's yaw: forward (sin yaw, -cos yaw) in (x, z) = (cos a, -sin a))
            f.write('spot %s %.3f %.3f %.4f\n' % (name, x, -y, math.atan2(math.cos(math.radians(a)), math.sin(math.radians(a)))))
    return n


n = write()
print('assets/track/pit.mesh: %d triangles, %d materials; pit.col: %d boxes, %d spots' % (n, len(G), len(COL), len(SPOT)))
