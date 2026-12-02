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
        # the barrier: its housing on the verge, the boom raised (open: nobody is kept waiting here)
        hx, hy = 3.9, 3.85
        rbox('g_yellow', (hx - 0.22, Y(hy - 0.22), -D), (hx + 0.22, Y(hy + 0.22), 1.1), 0.03)
        box(DARK, (hx - 0.24, Y(hy - 0.24), 1.1), (hx + 0.24, Y(hy + 0.24), 1.14))
        tilt = math.radians(12.0)
        dy, dz = -math.sin(tilt), math.cos(tilt)
        for k in range(8):                                                             # white and red, 0.4 m each
            a, b = 0.1 + 0.4 * k, 0.1 + 0.4 * (k + 1)
            cyl('g_white' if k % 2 == 0 else 'g_red', (hx, Y(hy - 0.3 + dy * a), 0.95 + dz * a), (hx, Y(hy - 0.3 + dy * b), 0.95 + dz * b), 0.045, 8)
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


def stats(name, n): print('%-16s %6d triangles' % (name, n))


gate(); stats('gate.mesh', write('gate.mesh')); to_blend('gate'); G.clear()
stopline(); stats('stopline.mesh', write('stopline.mesh')); to_blend('stopline'); G.clear()
gate(False); stats('gate_site.mesh', write('gate_site.mesh')); to_blend('gate_site'); G.clear()
post(); stats('post.mesh', write('post.mesh')); to_blend('post'); G.clear()
for nm, sd in (('psign_r', 1.0), ('psign_l', -1.0)):
    psign(sd); stats(nm + '.mesh', write(nm + '.mesh')); to_blend(nm); G.clear()
bpy.ops.wm.save_as_mainfile(filepath=os.path.join(OUT, 'gate.blend'))
