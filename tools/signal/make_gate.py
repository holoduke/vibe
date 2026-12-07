# The car park's gate and the stop line (2026-12-02): run in Blender -
#   blender -b --python tools/signal/make_gate.py
# Writes assets/signal/gate.mesh (the entrance of the tower's car park: kerbs, flank walls with hedges, a
# portal over the road, two booths with raised barriers, a parking sign, bollards, lamps), stopline.mesh (a
# white line 1 m wide: the engine widens it to the lane) and gate.blend.
# Origin: the end of the tower's road at the car park's kerb, on the road's middle. +X: back along the road,
# away from the car park. +Y: left of that (north when the road runs east). Z up. The lanes are 1.5 m either
# side of the middle; nothing here stands within 3.3 m of it.
# Game coordinates: x = X, y = Z, z = -Y (as every model here); the engine turns it to the road (signals.cpp).
import bpy, bmesh, math, os

_here = os.path.dirname(os.path.abspath(__file__))
_src = open(os.path.join(_here, 'make_signal.py')).read()
exec(_src[:_src.index('\ndef signal():')])       # (the helpers: tri, quad, box, rbox, cyl, write, to_blend)

CONC, CAP, KERB, HEDGE, DARK, METAL = 'o_concrete', 'g_steel', 'g_kerb', 'o_plant_d', 'g_steel', 'g_metal'
D = 0.35      # how deep everything is set into the ground (the ground is not quite level)


def gate(sign=True):
    for s in (1.0, -1.0):
        Y = lambda y: s * y
        # the kerb along the road's edge, and a rounded end at the car park's kerb
        rbox(KERB, (0.4, Y(3.3), -D), (15.5, Y(3.58), 0.16), 0.03)
        # the flank wall along the car park's edge, a dark cap, a hedge behind it
        rbox(CONC, (0.3, Y(4.3), -D), (0.85, Y(14.0), 1.0), 0.03)
        box(CAP, (0.24, Y(4.24), 1.0), (0.91, Y(14.06), 1.07))
        # (a strip of dark planting at its foot, low)
        rbox('o_soil', (0.95, Y(4.4), -D), (1.75, Y(13.9), 0.12), 0.03)
        for i in range(12):
            cx, cy = 1.35, 4.9 + 0.78 * i
            rbox(HEDGE, (cx - 0.33, Y(cy - 0.36), 0.05), (cx + 0.33, Y(cy + 0.36), 0.5 + 0.12 * ((i * 7) % 3)), 0.2, 4)
        rbox(CONC, (0.2, Y(13.9), -D), (1.0, Y(14.6), 1.25), 0.03)                    # the wall's end pier
        box(CAP, (0.14, Y(13.84), 1.25), (1.06, Y(14.66), 1.32))
        # the portal's column
        rbox(CONC, (8.7, Y(4.35), -D), (9.3, Y(4.95), 5.0), 0.04)
        # the booth: a plinth, a low wall, glass all round, a roof with a lit edge
        bx0, bx1, by0, by1 = 4.9, 7.3, 3.95, 5.65
        rbox(CONC, (bx0 - 0.25, Y(by0 - 0.2), -D), (bx1 + 0.25, Y(by1 + 0.2), 0.2), 0.03)
        box('g_white', (bx0, Y(by0), 0.2), (bx1, Y(by1), 1.1))
        box(DARK, (bx0 - 0.02, Y(by0 - 0.02), 1.1), (bx1 + 0.02, Y(by1 + 0.02), 1.16))
        for (x, y) in ((bx0, by0), (bx1 - 0.08, by0), (bx0, by1 - 0.08), (bx1 - 0.08, by1 - 0.08)):
            y0, y1 = sorted((Y(y), Y(y + 0.08)))
            box(DARK, (x, y0, 1.16), (x + 0.08, y1, 2.3))                              # the corner posts
        g0, g1 = sorted((Y(by0 + 0.03), Y(by1 - 0.03)))
        quad2('o_glass', (bx0 + 0.04, g0, 1.16), (bx1 - 0.04, g0, 1.16), (bx1 - 0.04, g0, 2.3), (bx0 + 0.04, g0, 2.3))
        quad2('o_glass', (bx0 + 0.04, g1, 1.16), (bx1 - 0.04, g1, 1.16), (bx1 - 0.04, g1, 2.3), (bx0 + 0.04, g1, 2.3))
        quad2('o_glass', (bx0 + 0.04, g0, 1.16), (bx0 + 0.04, g1, 1.16), (bx0 + 0.04, g1, 2.3), (bx0 + 0.04, g0, 2.3))
        quad2('o_glass', (bx1 - 0.04, g0, 1.16), (bx1 - 0.04, g1, 1.16), (bx1 - 0.04, g1, 2.3), (bx1 - 0.04, g0, 2.3))
        rbox('g_roof', (bx0 - 0.4, Y(by0 - 0.4), 2.3), (bx1 + 0.4, Y(by1 + 0.4), 2.5), 0.04)
        box('o_light', (bx0 - 0.3, Y(by0 - 0.34), 2.27), (bx1 + 0.3, Y(by0 - 0.24), 2.3))  # (the lit edge, road side)
        box('console', (bx0 + 0.3, Y(by0 + 0.25), 0.2), (bx1 - 0.3, Y(by0 + 0.75), 1.0))   # a desk inside
        # the barrier: its housing on the verge. The boom is a part of its own (boom(), below): the engine
        # hinges it at (hx, hy - 0.3, 0.95) and moves it (vk_engine/gates.cpp) - and a lamp on the housing.
        hx, hy = 3.9, 3.85
        rbox('g_yellow', (hx - 0.22, Y(hy - 0.22), -D), (hx + 0.22, Y(hy + 0.22), 1.1), 0.03)
        box(DARK, (hx - 0.24, Y(hy - 0.24), 1.1), (hx + 0.24, Y(hy + 0.24), 1.14))
        cyl(DARK, (hx, Y(hy - 0.3), 0.95), (hx, Y(hy), 0.95), 0.06, 8)
        # bollards down the verge
        for x in (10.8, 12.4, 14.0, 15.6):
            cyl('g_yellow', (x, Y(3.95), -D), (x, Y(3.95), 0.85), 0.07, 10)
            cyl(DARK, (x, Y(3.95), 0.55), (x, Y(3.95), 0.68), 0.074, 10)
        # a lamp at the end of the wall
        lx, ly = 0.6, 14.25
        cyl(METAL, (lx, Y(ly), 1.3), (lx, Y(ly), 6.2), 0.06, 10)
        cyl(METAL, (lx, Y(ly), 6.2), (lx + 1.3, Y(ly), 6.35), 0.04, 8)
        rbox(DARK, (lx + 0.8, Y(ly - 0.14), 6.3), (lx + 1.5, Y(ly + 0.14), 6.42), 0.03)
        box('o_light', (lx + 0.86, Y(ly - 0.1), 6.285), (lx + 1.44, Y(ly + 0.1), 6.3))
    # the portal's beam, a lit strip under it over each lane
    rbox(DARK, (8.6, -5.25, 5.0), (9.4, 5.25, 5.75), 0.05)
    box(METAL, (8.55, -5.3, 5.3), (9.45, 5.3, 5.36))
    for y in (-1.6, 1.6):
        box('o_light', (8.75, y - 1.0, 4.975), (9.25, y + 1.0, 5.0))
    # the sign on the beam, both faces: a blue square, a white P
    if not sign:
        # (the launch site's: no parking sign - a hazard band along the beam instead)
        for i in range(20):
            box('g_yellow' if i % 2 == 0 else 'g_black', (8.58, -5.0 + 0.5 * i, 5.08), (9.42, -4.5 + 0.5 * i, 5.24))
        return
    box(DARK, (8.92, -0.7, 5.75), (9.08, 0.7, 7.15))                                    # the sign's board
    for face in (1.0, -1.0):
        x0 = 9.0 + face * 0.08
        x1 = x0 + face * 0.015
        x2 = x1 + face * 0.012
        box('g_sign_b', (x0, -0.6, 5.85), (x1, 0.6, 7.05))
        m = face                                                                        # (the P reads the right way from each side)
        P = lambda ya, za, yb, zb: box('g_sign_w', (x1, m * ya, 5.85 + za), (x2, m * yb, 5.85 + zb))
        P(-0.30, 0.20, -0.12, 1.00)       # the stem
        P(-0.12, 0.84, 0.22, 1.00)        # the bowl: top
        P(-0.12, 0.50, 0.22, 0.66)        #           bottom
        P(0.14, 0.50, 0.32, 1.00)         #           side


def stopline():
    quad('g_line', (-0.5, 0.0, 0.0), (0.5, 0.0, 0.0), (0.5, 0.45, 0.0), (-0.5, 0.45, 0.0))


def post():
    """A marker post on the verge: white, a black band, a red reflector to the traffic (-Y)."""
    rbox('g_white', (-0.06, -0.045, -D), (0.06, 0.045, 1.0), 0.02)
    box('g_black', (-0.065, -0.05, 0.62), (0.065, 0.05, 0.86))
    box('lamp_red', (-0.035, -0.056, 0.67), (0.035, -0.05, 0.81))


def psign(side):
    """The parking sign before the junction: a blue board on two posts, a white P and an arrow to the side
    the road leaves (side: +1 right, -1 left). Origin: on the right-hand verge; it faces the traffic (-Y)."""
    for x in (-0.55, 0.55):
        cyl('g_metal', (x, 0.0, -D), (x, 0.0, 3.1), 0.045, 10)
    box('g_metal', (-0.95, 0.02, 1.75), (0.95, 0.06, 3.15))
    box('g_sign_b', (-0.9, 0.005, 1.8), (0.9, 0.02, 3.1))
    W = lambda x0, z0, x1, z1: box('g_sign_w', (x0, -0.008, 1.8 + z0), (x1, 0.005, 1.8 + z1))
    px = -0.62 if side > 0 else 0.1                     # (the P on the far side from the arrow)
    W(px, 0.25, px + 0.14, 1.05); W(px + 0.14, 0.91, px + 0.42, 1.05); W(px + 0.14, 0.62, px + 0.42, 0.76); W(px + 0.38, 0.62, px + 0.52, 1.05)
    # the arrow: a shaft and a head (stepped bars)
    ax = 0.05 if side > 0 else -0.05
    d = 1.0 if side > 0 else -1.0
    lo, hi = sorted((ax, ax + d * 0.45))
    W(lo, 0.58, hi, 0.72)
    for i in range(5):
        x0 = ax + d * (0.45 + 0.06 * i); h = 0.26 - 0.055 * i
        lo, hi = sorted((x0, x0 + d * 0.06))
        W(lo, 0.65 - h, hi, 0.65 + h)


def boom(L):
    """A barrier's boom, L metres: from its hinge (the origin) along -Y, white and red; a counterweight
    behind the hinge, a red reflector at its tip. The engine turns it about X (gates.cpp)."""
    n = max(2, int(round(L / 0.45)))
    for k in range(n):
        a, b = 0.12 + (L - 0.12) * k / n, 0.12 + (L - 0.12) * (k + 1) / n
        box('g_white' if k % 2 == 0 else 'g_red', (-0.05, -b, -0.05), (0.05, -a, 0.05))
    box(DARK, (-0.07, -0.12, -0.09), (0.07, 0.42, 0.09))
    box('lamp_red', (-0.056, -L + 0.02, -0.03), (0.056, -L + 0.1, 0.03))


def gate_lamp(mat):
    """The lamp on a barrier's housing (red: wait; green: drive). Origin: its foot."""
    cyl(DARK, (0.0, 0.0, 0.0), (0.0, 0.0, 0.05), 0.085, 10)
    cyl(mat, (0.0, 0.0, 0.05), (0.0, 0.0, 0.17), 0.07, 10)


SCAN = 'g_scan'       # (rocket.cpp kMats: a lit cyan)


def scanner():
    """The airbase's scanner: an arch over the road, sensor masts along the bay of the lane that goes in, the
    bay's outline lit on the road, the first boom's housing. Origin: the road's middle, the bay's middle.
    +X: back along the road (out of the base), +Y: the side of the lane that goes in (it is 6 m wide).
    The bay: X -8 (the second boom, on the base's island) .. +7.5 (the first boom, here)."""
    W = 6.9
    for s in (1.0, -1.0):
        y0, y1 = sorted((s * (W - 0.4), s * (W + 0.4)))
        rbox(DARK, (-0.5, y0, -D), (0.5, y1, 5.6), 0.06)                       # the arch's leg
        rbox(METAL, (-0.62, y0 - 0.08, -D), (0.62, y1 + 0.08, 0.5), 0.05)      # its foot
        yi = s * (W - 0.4)
        ya, yb = sorted((yi - s * 0.02, yi))
        box(SCAN, (-0.14, ya, 0.7), (0.14, yb, 5.3))                           # a lit strip down its inner face
        for z in (1.4, 2.4, 3.4, 4.4):                                         # the sensors: dark lenses on it
            lo, hi = sorted((yi - s * 0.03, yi))
            box('g_black', (-0.2, lo, z - 0.09), (0.2, hi, z + 0.09))
    rbox(DARK, (-0.55, -W - 0.4, 5.6), (0.55, W + 0.4, 6.25), 0.06)            # the beam
    box(METAL, (-0.6, -W - 0.45, 5.9), (0.6, W + 0.45, 5.96))
    box(SCAN, (-0.16, 0.5, 5.575), (0.16, 6.0, 5.6))                           # lit under it, over the bay
    box('o_light', (-0.3, -5.6, 5.575), (0.3, -0.6, 5.6))                      # a plain light over the lane out
    # the sensor masts along the bay's outer side, leaning in at the top
    for x in (-5.6, -2.8, 2.8, 5.6):
        rbox(DARK, (x - 0.14, 6.25, -D), (x + 0.14, 6.55, 3.5), 0.04)
        box(SCAN, (x - 0.05, 6.23, 0.5), (x + 0.05, 6.25, 3.3))
        rbox(DARK, (x - 0.2, 5.75, 3.5), (x + 0.2, 6.6, 3.66), 0.03)
        box(SCAN, (x - 0.12, 5.8, 3.48), (x + 0.12, 6.2, 3.5))
    # ... and low ones on the middle of the road (between the lanes)
    for x in (-4.2, 0.0, 4.2):
        rbox(DARK, (x - 0.12, -0.15, -D), (x + 0.12, 0.15, 1.1), 0.04)
        box(SCAN, (x - 0.05, 0.15, 0.25), (x + 0.05, 0.17, 1.0))
    # the bay on the road: its outline lit, bars across it
    for y in (0.55, 5.95):
        box(SCAN, (-7.6, y - 0.04, 0.012), (7.1, y + 0.04, 0.03))
    for x in (-7.6, 7.1):
        box(SCAN, (x - 0.04, 0.55, 0.012), (x + 0.04, 5.95, 0.03))
    for i in range(9):
        x = -6.0 + 1.5 * i
        box('g_line', (x - 0.06, 0.9, 0.012), (x + 0.06, 5.6, 0.022))
    # the first boom's housing, on the bay's outer side (the boom: boom(5.8), hinged at (7.5, 6.3, 0.95))
    hx, hy = 7.5, 6.6
    rbox('g_yellow', (hx - 0.22, hy - 0.22, -D), (hx + 0.22, hy + 0.22, 1.1), 0.03)
    box(DARK, (hx - 0.24, hy - 0.24, 1.1), (hx + 0.24, hy + 0.24, 1.14))
    cyl(DARK, (hx, hy - 0.3, 0.95), (hx, hy, 0.95), 0.06, 8)
    cyl(DARK, (hx, 0.35, -D), (hx, 0.35, 0.86), 0.05, 8)                       # where its tip rests


def scan_ring():
    """The plane of light that runs along the car in the bay: a lit frame across the lane. The engine moves it."""
    y0, y1, z0, z1, t = 0.6, 5.9, 0.12, 3.9, 0.035
    box(SCAN, (-t, y0, z0), (t, y0 + 0.07, z1)); box(SCAN, (-t, y1 - 0.07, z0), (t, y1, z1))
    box(SCAN, (-t, y0, z1 - 0.07), (t, y1, z1)); box(SCAN, (-t, y0, z0), (t, y1, z0 + 0.07))
    for z in (1.0, 1.9, 2.8):
        box(SCAN, (-0.01, y0, z - 0.012), (0.01, y1, z + 0.012))


def scan_light(mat):
    """The arch's sign to whoever waits in the bay and before it: a lit bar on both faces of the beam."""
    for x0, x1 in ((0.55, 0.58), (-0.58, -0.55)):
        box(mat, (x0, 1.0, 5.72), (x1, 5.5, 5.82))
        box(mat, (x0, 1.0, 6.02), (x1, 5.5, 6.12))


def stats(name, n): print('%-16s %6d triangles' % (name, n))


for nm, L in (('boom', 3.3), ('boom_long', 5.8), ('boom_mid', 5.4), ('boom_staff', 4.0)):      # (boom_staff: the airbase's staff lane, 2026-12-07)
    boom(L); stats(nm + '.mesh', write(nm + '.mesh')); to_blend(nm); G.clear()
for nm, m in (('gate_lamp_r', 'g_sig_r'), ('gate_lamp_g', 'g_sig_g')):
    gate_lamp(m); stats(nm + '.mesh', write(nm + '.mesh')); to_blend(nm); G.clear()
scanner(); stats('scanner.mesh', write('scanner.mesh')); to_blend('scanner'); G.clear()
scan_ring(); stats('scan_ring.mesh', write('scan_ring.mesh')); to_blend('scan_ring'); G.clear()
for nm, m in (('scan_red', 'g_sig_r'), ('scan_green', 'g_sig_g')):
    scan_light(m); stats(nm + '.mesh', write(nm + '.mesh')); to_blend(nm); G.clear()


gate(); stats('gate.mesh', write('gate.mesh')); to_blend('gate'); G.clear()
stopline(); stats('stopline.mesh', write('stopline.mesh')); to_blend('stopline'); G.clear()
gate(False); stats('gate_site.mesh', write('gate_site.mesh')); to_blend('gate_site'); G.clear()
post(); stats('post.mesh', write('post.mesh')); to_blend('post'); G.clear()
for nm, sd in (('psign_r', 1.0), ('psign_l', -1.0)):
    psign(sd); stats(nm + '.mesh', write(nm + '.mesh')); to_blend(nm); G.clear()
bpy.ops.wm.save_as_mainfile(filepath=os.path.join(OUT, 'gate.blend'))
