# The service station's FINE DETAIL, a second layer over make_gasstation.py's model (2026-12-03):
#   blender -b --python tools/gasstation/make_station_detail.py
# Output (assets/gasstation/):
#   detail.mesh   one block per ZONE and material ("mesh <zone>.<material> <triangles>", the format of
#                 gasstation.mesh). A zone is a part of the plot - the diner's two halves, the shop's two, the
#                 forecourt, the front walk, the lots north and south, the signs of light - that the game shows
#                 only from near (src/engine/vk_engine/station_detail.cpp): a napkin holder is not drawn, and
#                 not in the ray-tracing structure, from across the road.
#   detail.col    "zone <name> <box> <shown within m of the box>", "box" colliders, "sound jukebox|radio x y z".
#
# What is in it: the diner - a jukebox with tubes of light, stitched and buttoned booths with a selector box
# at every table, menus, placemats and cutlery, the counter's napkin holders and pie case, coffee pots, a
# toaster and a juice dispenser on the back bar, heat lamps, an order rail and a bell at the pass, three menu
# boards one can read, pendant lamps over the counter, gold records, a coat stand, signs; the shop - a
# magazine rack, lottery tickets, a tobacco gantry over the counter, the radio, condiments and price boards at
# the coffee bar, mats, mirrors and cameras, hanging offers, window posters; outside - the pumps' number
# boxes, oil racks and signs on the islands, a detailed air / water / vacuum corner, cones and tyres, two
# vending machines, a payphone, a pavement sign, bollards at the doors, a bicycle in the rack, tubes of light
# along the awning and words of light in the windows.
#
# The helpers (box, sculpt, cyl, text ...) and the measures are make_gasstation.py's own: its head is run
# here, so the two cannot drift apart. Small things use pbox (a plain box, 12 triangles) and lab (flat
# lettering at a low curve resolution) - this layer is many small things.
import bpy, math, os
HERE = os.path.dirname(os.path.abspath(__file__))
_src = open(os.path.join(HERE, 'make_gasstation.py')).read()
exec(compile(_src.split('# ------------------------------------------------------------------ the ground')[0], 'make_gasstation.py', 'exec'), globals())
from mathutils import Vector

G.clear(); COL.clear()
SHOW = {'diner_s': 38.0, 'diner_n': 38.0, 'shop_s': 38.0, 'shop_n': 38.0, 'sign': 150.0, 'fore': 95.0,
        'walk_s': 70.0, 'walk_n': 70.0, 'lot_s': 80.0, 'lot_n': 80.0, 'back': 50.0}
ZB = {}                 # zone -> [lo, hi]
ZFORCE = [None]
SOUNDS = []


def zone_of(c):
    x, y, z = c
    if -26.0 < x < -8.0 and -22.0 < y < 22.0 and z < 4.4:
        return 'shop_s' if y < -12.0 else 'shop_n' if y < -2.0 else 'diner_s' if y < 10.0 else 'diner_n'
    if x >= 2.0: return 'lot_s' if y < -14.0 else 'lot_n' if y > 14.0 else 'fore'
    if x >= -8.0: return 'lot_s' if y < -22.0 else 'lot_n' if y > 22.0 else 'walk_s' if y < 0.0 else 'walk_n'
    return 'lot_n' if y > 22.0 else 'lot_s' if y < -22.0 else 'back'


def tri(g, a, b, c, n=None):
    a, b, c = Vector(a), Vector(b), Vector(c)
    fn = (b - a).cross(c - a)
    if fn.length < 1e-12: return
    fn.normalize()
    N = [fn, fn, fn] if n is None else [Vector(x).normalized() for x in n]
    zn = ZFORCE[0] or zone_of((a + b + c) / 3.0)
    zb = ZB.setdefault(zn, [Vector((1e9, 1e9, 1e9)), Vector((-1e9, -1e9, -1e9))])
    for p in (a, b, c):
        for k in range(3): zb[0][k] = min(zb[0][k], p[k]); zb[1][k] = max(zb[1][k], p[k])
    G.setdefault(zn + '.' + g, []).extend([(a, N[0], planar_uv(a, fn)), (b, N[1], planar_uv(b, fn)), (c, N[2], planar_uv(c, fn))])


def pbox(g, lo, hi):
    x0, y0, z0 = [min(a, b) for a, b in zip(lo, hi)]; x1, y1, z1 = [max(a, b) for a, b in zip(lo, hi)]
    quad(g, (x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1))
    quad(g, (x0, y1, z0), (x1, y1, z0), (x1, y0, z0), (x0, y0, z0))
    quad(g, (x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1))
    quad(g, (x1, y1, z0), (x0, y1, z0), (x0, y1, z1), (x1, y1, z1))
    quad(g, (x1, y0, z0), (x1, y1, z0), (x1, y1, z1), (x1, y0, z1))
    quad(g, (x0, y1, z0), (x0, y0, z0), (x0, y0, z1), (x0, y1, z1))


FACE_N = {'E': (1, 0, 0), 'W': (-1, 0, 0), 'N': (0, 1, 0), 'S': (0, -1, 0), 'U': (0, 0, 1)}
def lab(g, body, size, pos, face, align='CENTER', res=2):
    """Flat lettering on a surface: Blender's font at a low curve resolution, one layer of triangles facing
    the reader. pos: the middle of the baseline (CENTER), its left end (LEFT) or its right end (RIGHT)."""
    cu = bpy.data.curves.new('t', 'FONT')
    cu.body = body; cu.size = size; cu.extrude = 0.0; cu.align_x = align; cu.resolution_u = res
    ob = bpy.data.objects.new('t', cu)
    bpy.context.scene.collection.objects.link(ob)
    dg = bpy.context.evaluated_depsgraph_get()
    me = bpy.data.meshes.new_from_object(ob.evaluated_get(dg))
    me.calc_loop_triangles()
    ox, oy, oz = pos
    def W(q):
        a, u = q.x, q.y
        if face == 'E': return Vector((ox, oy + a, oz + u))
        if face == 'W': return Vector((ox, oy - a, oz + u))
        if face == 'S': return Vector((ox + a, oy, oz + u))
        if face == 'N': return Vector((ox - a, oy, oz + u))
        return Vector((ox + a, oy + u, oz))
    want = Vector(FACE_N[face])
    for t in me.loop_triangles:
        p = [W(me.vertices[i].co) for i in t.vertices]
        if (p[1] - p[0]).cross(p[2] - p[0]).dot(want) < 0.0: p[1], p[2] = p[2], p[1]
        tri(g, p[0], p[1], p[2], (want, want, want))
    bpy.data.objects.remove(ob); bpy.data.meshes.remove(me); bpy.data.curves.remove(cu)


def fquad(g, a, b, c, d, want):
    a, b, c, d = Vector(a), Vector(b), Vector(c), Vector(d)
    if (b - a).cross(c - a).dot(Vector(want)) < 0.0: b, d = d, b
    quad(g, a, b, c, d)


def torus(g, c, axis, R, r, n=20, m=6, a0=0.0, a1=TAU):
    c = Vector(c)
    def P(a):
        if axis == 'y': return Vector((math.cos(a), 0.0, math.sin(a)))
        if axis == 'x': return Vector((0.0, math.cos(a), math.sin(a)))
        return Vector((math.cos(a), math.sin(a), 0.0))
    pts = [c + P(a0 + (a1 - a0) * i / n) * R for i in range(n + 1)]
    for p, q in zip(pts[:-1], pts[1:]): cyl(g, p, q, r, m, caps=False)


def sign_board(g, x0, x1, y, z0, z1, lines, faces='NS', tcol=None, th=0.03):
    """A board in the x-z plane at y, lettered on the faces named. lines: (text, size, height above z0, colour)."""
    pbox(g, (x0, y - th / 2, z0), (x1, y + th / 2, z1))
    for f in faces:
        yy = y + (th / 2 + 0.002) * (1 if f == 'N' else -1)
        for (body, size, h, col) in lines: lab(col, body, size, ((x0 + x1) / 2, yy, z0 + h), f)


def sign_board_x(g, x, y0, y1, z0, z1, lines, faces='EW', th=0.03):
    """The same in the y-z plane at x (faces 'E' / 'W')."""
    pbox(g, (x - th / 2, y0, z0), (x + th / 2, y1, z1))
    for f in faces:
        xx = x + (th / 2 + 0.002) * (1 if f == 'E' else -1)
        for (body, size, h, col) in lines: lab(col, body, size, (xx, (y0 + y1) / 2, z0 + h), f)


# ------------------------------------------------------------------ small things of a table
def tent(x, y, z):
    """A menu card standing on a table."""
    pbox('g_chrome', (x - 0.02, y - 0.055, z), (x + 0.02, y + 0.055, z + 0.008))
    pbox('g_c_paper', (x - 0.004, y - 0.05, z + 0.008), (x + 0.004, y + 0.05, z + 0.16))
    pbox(RED, (x - 0.005, y - 0.05, z + 0.125), (x + 0.005, y + 0.05, z + 0.16))
    lab(WHITE, 'MENU', 0.024, (x + 0.0062, y, z + 0.132), 'E'); lab(WHITE, 'MENU', 0.024, (x - 0.0062, y, z + 0.132), 'W')
    for k in range(4):
        for s, f in ((1, 'E'), (-1, 'W')): fquad('g_c_grey', (x + s * 0.0045, y - 0.038, z + 0.03 + 0.022 * k), (x + s * 0.0045, y + 0.038, z + 0.03 + 0.022 * k),
                                                 (x + s * 0.0045, y + 0.038, z + 0.036 + 0.022 * k), (x + s * 0.0045, y - 0.038, z + 0.036 + 0.022 * k), FACE_N[f])


def vase(x, y, z):
    cyl(GLASS, (x, y, z), (x, y, z + 0.09), 0.016, 6, r1=0.022); cyl('g_p_green', (x, y, z + 0.02), (x + 0.01, y, z + 0.17), 0.003, 4, caps=False)
    ball('g_c_pink' if int(abs(x * 7 + y * 3)) % 2 else 'g_p_yellow', (x + 0.01, y, z + 0.18), 0.02, seg=6, rings=4)


def sugar(x, y, z):
    cyl(GLASS, (x, y, z), (x, y, z + 0.10), 0.03, 8); cyl(WHITE, (x, y, z + 0.004), (x, y, z + 0.075), 0.027, 8)
    cyl('g_chrome', (x, y, z + 0.10), (x, y, z + 0.135), 0.031, 8, r1=0.008)


def napkins(x, y, z):
    box('g_chrome', (x - 0.05, y - 0.065, z), (x + 0.05, y + 0.065, z + 0.13)); pbox(WHITE, (x - 0.052, y - 0.05, z + 0.03), (x + 0.052, y + 0.05, z + 0.10))
    pbox(WHITE, (x - 0.03, y - 0.045, z + 0.13), (x + 0.03, y + 0.045, z + 0.142))


def placemat(x, y, z):
    pbox('g_c_paper', (x - 0.2, y - 0.13, z), (x + 0.2, y + 0.13, z + 0.002))
    for (a, b) in (((x - 0.2, y - 0.13), (x + 0.2, y - 0.118)), ((x - 0.2, y + 0.118), (x + 0.2, y + 0.13))): pbox('g_c_teal', (a[0], a[1], z + 0.002), (b[0], b[1], z + 0.0026))
    pbox(WHITE, (x + 0.215, y - 0.085, z), (x + 0.265, y + 0.085, z + 0.005))                          # a napkin, a fork and a knife on it
    pbox('g_chrome', (x + 0.225, y - 0.075, z + 0.005), (x + 0.236, y + 0.075, z + 0.008)); pbox('g_chrome', (x + 0.246, y - 0.08, z + 0.005), (x + 0.256, y + 0.08, z + 0.008))


def mug(x, y, z):
    """A cup of coffee on its saucer."""
    cyl(WHITE, (x, y, z), (x, y, z + 0.008), 0.07, 12); cyl(WHITE, (x, y, z + 0.008), (x, y, z + 0.075), 0.034, 10, r1=0.04)
    cyl('g_p_brown', (x, y, z + 0.066), (x, y, z + 0.0765), 0.036, 10); torus(WHITE, (x + 0.045, y, z + 0.042), 'y', 0.02, 0.005, 8, 4, -1.6, 1.6)


def lamp(x, y, z, shade='g_c_mint'):
    cyl(BLACK, (x, y, z + 0.2), (x, y, CEIL), 0.006, 4, caps=False)
    cyl(shade, (x, y, z + 0.02), (x, y, z + 0.22), 0.21, 16, caps=False, r1=0.045)
    cyl('g_chrome', (x, y, z + 0.21), (x, y, z + 0.27), 0.048, 10); ball(LIGHT, (x, y, z + 0.07), 0.065, seg=8, rings=4)


def camera(x, y, z=CEIL):
    cyl(WHITE, (x, y, z - 0.03), (x, y, z), 0.075, 12); ball(BLACK, (x, y, z - 0.03), 0.06, seg=10, rings=6)
    pbox('g_neon_r', (x + 0.05, y - 0.004, z - 0.045), (x + 0.058, y + 0.004, z - 0.037))


def exit_sign(x, y, z, face):
    sign_board_x(WHITE, x, y - 0.19, y + 0.19, z, z + 0.17, [('EXIT', 0.10, 0.035, 'g_neon_g')], faces=face, th=0.04)


# ------------------------------------------------------------------ the diner
def jukebox(jx, jy):
    """The jukebox against the party wall, its front to the room (north): an arched wooden cabinet, two
    arches of light tubes round the front, the records behind a window, the title strips, two rows of
    lit buttons, a chrome grille over the speaker. Its music: station_detail.cpp (`sound jukebox`)."""
    yf = jy + 0.30; z = FL
    sculpt('g_p_brown', [(z + 0.05, rrect(0.42, 0.30, 0.05)), (z + 0.07, rrect(0.425, 0.305, 0.05)), (z + 0.5, rrect(0.425, 0.305, 0.05)), (z + 0.99, rrect(0.42, 0.30, 0.05))], at=(jx, jy), level=2)
    cyl('g_p_brown', (jx, jy - 0.3, z + 0.98), (jx, yf, z + 0.98), 0.42, 28)
    box('g_chrome', (jx - 0.44, jy - 0.32, z), (jx + 0.44, jy + 0.32, z + 0.055))
    torus('g_chrome', (jx, yf + 0.004, z + 0.98), 'y', 0.418, 0.014, 22, 6, 0.0, math.pi)
    # the two arches of light and their legs
    for (g, R, r, foot) in (('g_neon_y', 0.375, 0.024, 0.10), ('g_neon_r', 0.318, 0.018, 0.60)):
        torus(g, (jx, yf + 0.022, z + 0.98), 'y', R, r, 20, 8, 0.0, math.pi)
        for s in (-1, 1): cyl(g, (jx + s * R, yf + 0.022, z + foot), (jx + s * R, yf + 0.022, z + 0.98), r, 8)
    # the records behind their window
    cyl('g_c_grey', (jx, yf - 0.002, z + 0.98), (jx, yf + 0.004, z + 0.98), 0.295, 24)
    for k, (dx, g) in enumerate(((-0.14, 'g_p_red'), (0.0, 'g_yellow'), (0.14, 'g_c_teal'))):
        cyl(BLACK, (jx + dx, yf + 0.006, z + 1.13), (jx + dx, yf + 0.012, z + 1.13), 0.105, 18); cyl(g, (jx + dx, yf + 0.012, z + 1.13), (jx + dx, yf + 0.015, z + 1.13), 0.036, 12)
        cyl('g_chrome', (jx + dx, yf + 0.015, z + 1.13), (jx + dx, yf + 0.02, z + 1.13), 0.006, 6)
    cyl('g_chrome', (jx - 0.2, yf + 0.02, z + 1.02), (jx + 0.06, yf + 0.02, z + 1.2), 0.007, 6)          # the arm
    # the titles, the buttons
    pbox('g_c_paper', (jx - 0.29, yf, z + 0.735), (jx + 0.29, yf + 0.012, z + 0.955))
    for r in range(4):
        for c in range(6):
            x0 = jx - 0.275 + 0.093 * c; zz = z + 0.75 + 0.05 * r
            pbox(RED if (r + c) % 2 else 'g_c_teal', (x0, yf + 0.012, zz + 0.026), (x0 + 0.083, yf + 0.0135, zz + 0.038))
            pbox('g_c_grey', (x0 + 0.006, yf + 0.012, zz + 0.012), (x0 + 0.07, yf + 0.0135, zz + 0.018)); pbox('g_c_grey', (x0 + 0.006, yf + 0.012, zz + 0.002), (x0 + 0.055, yf + 0.0135, zz + 0.008))
    for k in range(12):
        x0 = jx - 0.282 + 0.0475 * k
        pbox('g_neon_w', (x0, yf, z + 0.675), (x0 + 0.036, yf + 0.016, z + 0.715)); pbox('g_neon_r' if k % 4 else 'g_neon_g', (x0, yf, z + 0.62), (x0 + 0.036, yf + 0.016, z + 0.66))
    # the grille
    pbox('g_c_grey', (jx - 0.3, yf, z + 0.15), (jx + 0.3, yf + 0.006, z + 0.57))
    for k in range(13): cyl('g_chrome', (jx - 0.27 + 0.045 * k, yf + 0.012, z + 0.15), (jx - 0.27 + 0.045 * k, yf + 0.012, z + 0.57), 0.007, 6, caps=False)
    cyl('g_chrome', (jx, yf + 0.012, z + 0.36), (jx, yf + 0.03, z + 0.36), 0.085, 16); cyl('g_neon_b', (jx, yf + 0.03, z + 0.36), (jx, yf + 0.034, z + 0.36), 0.05, 14)
    for s in (-1, 1): cyl('g_neon_g', (jx + s * 0.22, yf + 0.02, z + 0.16), (jx + s * 0.22, yf + 0.02, z + 0.56), 0.013, 6)
    box('g_chrome', (jx + 0.42, jy + 0.04, z + 0.74), (jx + 0.45, jy + 0.2, z + 0.95)); pbox(BLACK, (jx + 0.45, jy + 0.11, z + 0.86), (jx + 0.452, jy + 0.13, z + 0.9))
    SOUNDS.append(('jukebox', jx, yf + 0.1, z + 1.0))


def diner():
    E = BX1 - 0.3; KX = -21.6
    zt = FL + 0.76
    # ---- the booths
    for i, yc in enumerate([3.6 + 2.5 * k for k in range(7)]):
        tent(E - 2.14, yc, zt); vase(E - 0.56, yc - 0.25, zt); sugar(E - 0.56, yc + 0.17, zt)
        for (x, y) in ((E - 0.95, yc - 0.2), (E - 1.6, yc - 0.2), (E - 0.95, yc + 0.2), (E - 1.6, yc + 0.2)): placemat(x, y, zt)
        if i % 2 == 0: mug(E - 1.25, yc + 0.27, zt)
        # the selector box on the window sill: choose a record from the table
        xw, z0 = E + 0.13, 1.02
        box('g_chrome', (xw - 0.11, yc - 0.11, z0), (xw, yc + 0.11, z0 + 0.23)); cyl('g_chrome', (xw - 0.11, yc, z0 + 0.23), (xw, yc, z0 + 0.23), 0.11, 14)
        pbox('g_c_paper', (xw - 0.116, yc - 0.085, z0 + 0.085), (xw - 0.11, yc + 0.085, z0 + 0.22))
        for k in range(5): pbox(RED if k % 2 else 'g_c_teal', (xw - 0.118, yc - 0.078, z0 + 0.095 + 0.025 * k), (xw - 0.116, yc + 0.078, z0 + 0.105 + 0.025 * k))
        pbox('g_neon_r', (xw - 0.118, yc - 0.09, z0 + 0.228), (xw - 0.11, yc + 0.09, z0 + 0.244))
        for k in range(8): pbox('g_neon_w', (xw - 0.12, yc - 0.092 + 0.024 * k, z0 + 0.03), (xw - 0.11, yc - 0.076 + 0.024 * k, z0 + 0.055))
        for s in (-1.0, 1.0):
            yb, yfr = yc + s * 0.86, yc + s * 0.48                 # the back's face, the seat's front edge
            # buttons in the back, a welt along its top and along the seat's front, a row of stitches beside each
            for k in (1, 2, 3):
                for zz in (FL + 0.66, FL + 0.92): ball('g_chrome', (E - 2.25 + 2.13 * k / 4.0, yb - s * 0.004, zz), 0.013, seg=6, rings=3)
            cyl(WHITE, (E - 2.25, yb - s * 0.006, FL + 1.105), (E - 0.12, yb - s * 0.006, FL + 1.105), 0.011, 5, caps=False)
            cyl(WHITE, (E - 2.25, yfr, FL + 0.455), (E - 0.12, yfr, FL + 0.455), 0.011, 5, caps=False)
            for k in range(35):
                x0 = E - 2.2 + 0.06 * k
                for yy in (yfr + s * 0.035, yb - s * 0.035):
                    fquad(WHITE, (x0, yy - 0.003, FL + 0.4615), (x0 + 0.032, yy - 0.003, FL + 0.4615), (x0 + 0.032, yy + 0.003, FL + 0.4615), (x0, yy + 0.003, FL + 0.4615), (0, 0, 1))
                for zz in (FL + 1.06, FL + 0.52):
                    fquad(WHITE, (x0, yb - s * 0.0015, zz - 0.003), (x0 + 0.032, yb - s * 0.0015, zz - 0.003), (x0 + 0.032, yb - s * 0.0015, zz + 0.003), (x0, yb - s * 0.0015, zz + 0.003), (0, -s, 0))
            # a coat hook on the bench's end
            ym = yc + s * 0.94
            cyl('g_chrome', (E - 2.27, ym, FL + 1.02), (E - 2.34, ym, FL + 1.02), 0.008, 6); ball('g_chrome', (E - 2.345, ym, FL + 1.03), 0.016, seg=6, rings=4)
    # ---- the round tables
    for (x, y) in ((-14.4, 5.8), (-14.9, 10.6), (-14.4, 15.4), (-15.2, 19.6)):
        tent(x + 0.16, y + 0.1, FL + 0.77); vase(x - 0.12, y + 0.14, FL + 0.77); sugar(x + 0.1, y - 0.16, FL + 0.77)
    # ---- the counter: napkins, sugar and a menu between every two stools; a pie case; more cups
    zc = FL + 1.07
    for y in (8.25, 10.1, 12.75, 14.65, 17.25):
        napkins(-19.1, y, zc); sugar(-19.1, y + 0.13, zc); tent(-19.1, y - 0.17, zc)
    for y in (7.3, 9.9, 13.3, 17.6): mug(-19.12, y + 0.35, zc)
    px0, px1, py0, py1 = -19.86, -19.42, 15.55, 16.15
    box('g_chrome', (px0, py0, zc), (px1, py1, zc + 0.03))
    pbox(GLASS, (px0 + 0.01, py0 + 0.01, zc + 0.03), (px1 - 0.01, py1 - 0.01, zc + 0.52)); box('g_chrome', (px0, py0, zc + 0.52), (px1, py1, zc + 0.545))
    for (ax, ay) in ((px0 + 0.012, py0 + 0.012), (px1 - 0.012, py0 + 0.012), (px0 + 0.012, py1 - 0.012), (px1 - 0.012, py1 - 0.012)): cyl('g_chrome', (ax, ay, zc + 0.03), (ax, ay, zc + 0.52), 0.007, 5, caps=False)
    for lv, tops in enumerate((('g_p_red', 'g_c_cream'), ('g_p_yellow', 'g_p_brown'), ('g_c_cream', 'g_p_red'))):
        zz = zc + 0.035 + 0.16 * lv
        if lv: pbox(GLASS, (px0 + 0.02, py0 + 0.02, zz - 0.008), (px1 - 0.02, py1 - 0.02, zz))
        for k, top in enumerate(tops):
            cx, cy = 0.5 * (px0 + px1), py0 + 0.16 + 0.28 * k
            cyl('g_chrome', (cx, cy, zz), (cx, cy, zz + 0.006), 0.125, 14); cyl('g_bun', (cx, cy, zz + 0.006), (cx, cy, zz + 0.04), 0.10, 14, r1=0.115)
            cyl(top, (cx, cy, zz + 0.04), (cx, cy, zz + 0.047), 0.098, 14)
            for q in range(4): pbox('g_bun', (cx - 0.09, cy - 0.004 + 0.0, zz + 0.047), (cx + 0.09, cy + 0.004, zz + 0.051)) if q == 0 else pbox('g_bun', (cx - 0.004, cy - 0.09, zz + 0.047), (cx + 0.004, cy + 0.09, zz + 0.051)) if q == 1 else None
    lab(WHITE, 'PIE', 0.05, (px1 + 0.001, 0.5 * (py0 + py1), zc + 0.527), 'E')
    # ---- the back bar: two pots on a warmer, a toaster, a juice dispenser, plates
    zb = FL + 0.94
    box(BLACK, (-21.38, 10.72, zb), (-20.95, 11.28, zb + 0.07))
    for k, y in enumerate((10.86, 11.14)):
        cyl('g_chrome', (-21.14, y, zb + 0.07), (-21.14, y, zb + 0.078), 0.085, 12)
        ball(GLASS, (-21.14, y, zb + 0.15), 0.082, sz=0.85, seg=10, rings=6); ball('g_p_brown', (-21.14, y, zb + 0.135), 0.074, sz=0.6, seg=10, rings=5)
        cyl('g_p_orange' if k else BLACK, (-21.14, y, zb + 0.215), (-21.14, y, zb + 0.245), 0.05, 10)
        pbox(BLACK, (-21.07, y - 0.012, zb + 0.10), (-21.03, y + 0.012, zb + 0.22))
    box('g_chrome', (-21.36, 12.02, zb), (-20.99, 12.38, zb + 0.2))
    for k in range(4): pbox(BLACK, (-21.31 + 0.08 * (k % 2) * 2, 12.07 + 0.16 * (k // 2), zb + 0.2), (-21.21 + 0.08 * (k % 2) * 2, 12.11 + 0.16 * (k // 2) + 0.06, zb + 0.203))
    pbox(BLACK, (-20.99, 12.18, zb + 0.1), (-20.97, 12.22, zb + 0.15))
    box(BLACK, (-21.4, 13.15, zb), (-20.95, 13.65, zb + 0.22))
    for k, g in enumerate(('g_p_orange', 'g_p_yellow')):
        y = 13.28 + 0.24 * k
        pbox(GLASS, (-21.3, y - 0.1, zb + 0.22), (-21.05, y + 0.1, zb + 0.55)); pbox(g, (-21.29, y - 0.09, zb + 0.225), (-21.06, y + 0.09, zb + 0.46)); pbox(BLACK, (-21.31, y - 0.11, zb + 0.55), (-21.04, y + 0.11, zb + 0.58))
        cyl('g_chrome', (-21.0, y, zb + 0.17), (-20.93, y, zb + 0.17), 0.012, 6)
    for k in range(7): cyl(WHITE, (-21.15, 14.25, zb + 0.014 * k), (-21.15, 14.25, zb + 0.011 + 0.014 * k), 0.125, 14)
    for k in range(3): cyl(WHITE, (-21.15, 14.6, zb + 0.06 * k), (-21.15, 14.6, zb + 0.085 + 0.06 * k), 0.036, 8, r1=0.042)
    # ---- the pass: a bell, the order rail with its tickets, three heat lamps on arms
    cyl('g_chrome', (-21.42, 8.05, 1.17), (-21.42, 8.05, 1.18), 0.05, 12); ball('g_chrome', (-21.42, 8.05, 1.18), 0.042, sz=0.7, seg=10, rings=5); cyl(BLACK, (-21.42, 8.05, 1.205), (-21.42, 8.05, 1.225), 0.008, 5)
    cyl('g_chrome', (-21.485, 8.3, 2.0), (-21.485, 15.7, 2.0), 0.009, 6)
    for k, y in enumerate((8.7, 9.3, 10.6, 11.2, 11.75, 13.1, 14.9, 15.3)):
        pbox('g_c_paper', (-21.482, y - 0.035, 1.86 + 0.01 * (k % 3)), (-21.478, y + 0.035, 2.0))
        for q in range(4): fquad('g_c_grey', (-21.4775, y - 0.025, 1.95 - 0.02 * q), (-21.4775, y + 0.02, 1.95 - 0.02 * q), (-21.4775, y + 0.02, 1.955 - 0.02 * q), (-21.4775, y - 0.025, 1.955 - 0.02 * q), (1, 0, 0))
    for y in (9.75, 12.0, 14.25):
        cyl('g_chrome', (-21.5, y, 2.14), (-21.36, y, 2.14), 0.012, 6); cyl(BLACK, (-21.37, y, 1.97), (-21.37, y, 2.14), 0.006, 4, caps=False)
        cyl('g_chrome', (-21.37, y, 1.80), (-21.37, y, 1.97), 0.14, 14, caps=False, r1=0.035)
        ball('g_neon_y', (-21.37, y, 1.84), 0.045, seg=8, rings=5)
    # ---- three menu boards over the pass, to be read from the counter
    boards = (('BREAKFAST  ALL DAY', (('TWO EGGS ANY STYLE', '4.50'), ('PANCAKE STACK', '5.25'), ('CORNED BEEF HASH', '6.00'), ('FRENCH TOAST', '5.50'), ('BISCUITS + GRAVY', '4.75'), ('OATMEAL, BROWN SUGAR', '3.25'))),
              ('BURGERS + PLATES', (('LAUNCH PAD BURGER', '7.50'), ('PATTY MELT', '6.75'), ('CHILI DOG', '5.00'), ('CLUB SANDWICH', '7.00'), ('MEATLOAF, MASH, GRAVY', '8.25'), ('FRIES 2.50   RINGS', '3.00'))),
              ('PIE + FOUNTAIN', (('APPLE PIE', '3.25'), ('CHERRY PIE', '3.25'), ('PIE A LA MODE', '4.25'), ('MALTED SHAKE', '4.00'), ('ROOT BEER FLOAT', '3.75'), ('COFFEE, BOTTOMLESS', '1.50'))))
    for i, (title, items) in enumerate(boards):
        y0 = 9.17 + 1.96 * i; y1 = y0 + 1.9; xf = KX + 0.115
        pbox(BLACK, (xf, y0, 2.2), (xf + 0.025, y1, 3.3))
        for (a, b) in (((y0 - 0.02, 2.18), (y1 + 0.02, 2.2)), ((y0 - 0.02, 3.3), (y1 + 0.02, 3.32)), ((y0 - 0.02, 2.2), (y0, 3.3)), ((y1, 2.2), (y1 + 0.02, 3.3))):
            pbox('g_chrome', (xf, a[0], a[1]), (xf + 0.032, b[0], b[1]))
        lab('g_c_cream', title, 0.11, (xf + 0.027, 0.5 * (y0 + y1), 3.12), 'E', res=3)
        pbox(RED, (xf + 0.025, y0 + 0.1, 3.075), (xf + 0.027, y1 - 0.1, 3.085))
        for k, (name, price) in enumerate(items):
            zz = 2.93 - 0.135 * k
            lab(WHITE, name, 0.078, (xf + 0.027, y0 + 0.08, zz), 'E', align='LEFT', res=3); lab(WHITE, price, 0.085, (xf + 0.027, y1 - 0.09, zz), 'E', align='RIGHT', res=3)
    # ---- lamps over the counter
    for y in (7.0, 9.5, 12.0, 14.5, 17.0): lamp(-19.35, y, 2.3)
    # ---- the jukebox and what hangs round it: words of light, two gold records, a ring of light round the clock
    jukebox(-16.5, PARTY + 0.5)
    yw = PARTY + 0.125
    text('g_neon_p', "ROCK 'N' ROLL", 0.2, (-16.5, yw, 2.86), 'N', depth=0.025)
    for x in (-18.05, -15.0):
        pbox(BLACK, (x - 0.2, yw, 2.6), (x + 0.2, yw + 0.02, 3.0)); pbox('g_c_cream', (x - 0.17, yw + 0.02, 2.63), (x + 0.17, yw + 0.024, 2.97))
        cyl('g_yellow', (x, yw + 0.024, 2.82), (x, yw + 0.03, 2.82), 0.125, 20); cyl('g_c_teal' if x < -16 else RED, (x, yw + 0.03, 2.82), (x, yw + 0.033, 2.82), 0.045, 12)
        pbox('g_yellow', (x - 0.07, yw + 0.024, 2.645), (x + 0.07, yw + 0.027, 2.675))
    torus('g_neon_b', (-13.4, PARTY + 0.15, 2.7), 'y', 0.31, 0.013, 28, 6)
    # ---- a coat stand by the way through to the shop
    sx, sy = -12.1, PARTY + 0.45
    cyl('g_chrome', (sx, sy, FL), (sx, sy, FL + 1.75), 0.018, 8); ball('g_chrome', (sx, sy, FL + 1.77), 0.03, seg=8, rings=5)
    for k in range(4):
        a = TAU * k / 4 + 0.4
        cyl('g_chrome', (sx, sy, FL + 0.25), (sx + 0.27 * math.cos(a), sy + 0.27 * math.sin(a), FL + 0.01), 0.012, 6)
        cyl('g_chrome', (sx, sy, FL + 1.55), (sx + 0.13 * math.cos(a), sy + 0.13 * math.sin(a), FL + 1.66), 0.008, 5)
    sculpt('g_c_navy', [(FL + 0.75, rrect(0.10, 0.05, 0.02)), (FL + 0.8, rrect(0.16, 0.07, 0.03)), (FL + 1.3, rrect(0.17, 0.08, 0.03)), (FL + 1.55, rrect(0.15, 0.07, 0.03)), (FL + 1.62, rrect(0.05, 0.03, 0.012))],
           at=(sx + 0.13 * math.cos(0.4), sy + 0.13 * math.sin(0.4)), yaw=0.4 + math.pi / 2)
    sculpt('g_p_brown', [(FL + 1.68, circ(0.15)), (FL + 1.69, circ(0.155)), (FL + 1.70, circ(0.09)), (FL + 1.78, circ(0.085)), (FL + 1.80, circ(0.05))], at=(sx + 0.13 * math.cos(0.4 + TAU / 2), sy + 0.13 * math.sin(0.4 + TAU / 2)))
    # ---- signs: the wet rooms, the way out, the extinguisher; a mat at the door; a camera
    pbox('g_p_blue', (KX + 0.1, 0.33, 2.32), (KX + 0.62, 0.37, 2.5))
    for f, yy in (('N', 0.372), ('S', 0.328)): lab(WHITE, 'RESTROOMS', 0.062, (KX + 0.36, yy, 2.385), f, res=3)
    for (yd, woman) in ((-0.4, True), (1.1, False)):
        xs = KX + 0.045
        pbox(WHITE, (xs - 0.005, yd - 0.1, 1.9), (xs, yd + 0.1, 2.14))
        ball('g_p_blue', (xs + 0.004, yd, 2.095), 0.022, sx=1.0, sz=1.0, seg=8, rings=4)
        if woman: tri('g_p_blue', (xs + 0.002, yd - 0.055, 1.96), (xs + 0.002, yd + 0.055, 1.96), (xs + 0.002, yd, 2.07))
        else: pbox('g_p_blue', (xs, yd - 0.035, 1.97), (xs + 0.003, yd + 0.035, 2.065))
        for dy in (-0.018, 0.018): pbox('g_p_blue', (xs, yd + dy - 0.011, 1.915), (xs + 0.003, yd + dy + 0.011, 1.975))
    exit_sign(E - 0.06, 0.1, 2.6, 'W')
    cyl('g_p_red', (E - 0.09, 1.6, 0.75), (E - 0.09, 1.6, 1.2), 0.065, 10); cyl(BLACK, (E - 0.09, 1.6, 1.2), (E - 0.09, 1.6, 1.28), 0.02, 6); pbox(BLACK, (E - 0.13, 1.6, 1.24), (E - 0.1, 1.72, 1.26))
    pbox('g_chrome', (E - 0.02, 1.52, 0.9), (E, 1.68, 0.94)); pbox(RED, (E - 0.012, 1.48, 1.38), (E, 1.72, 1.6)); lab(WHITE, 'FIRE', 0.06, (E - 0.0135, 1.6, 1.46), 'W')
    pbox(BLACK, (-10.3, -0.85, FL), (-8.75, 1.05, FL + 0.012))
    for k in range(9): pbox('g_c_grey', (-10.25 + 0.18 * k, -0.8, FL + 0.012), (-10.19 + 0.18 * k, 1.0, FL + 0.016))
    camera(-12.2, 12.0); camera(-20.4, 4.4)


# ------------------------------------------------------------------ the shop
def shop():
    E = BX1 - 0.3; S = BY0 + 0.3; W = BX0 + 0.3
    # ---- the magazine rack on the front wall, between the ice-cream chest and the door
    titles = ('MOTOR', 'ORBIT', 'ANGLER', 'HOMES', 'PUZZLE', 'TV WEEK', 'STYLE', 'FARMER', 'COMIX', 'TRAVEL', 'CHEF', 'SCIENCE')
    cols = ('g_p_red', 'g_c_navy', 'g_p_green', 'g_c_cream', 'g_p_yellow', 'g_p_purple', 'g_c_pink', 'g_p_brown', 'g_p_orange', 'g_c_teal', WHITE, 'g_p_blue')
    y0, y1, xb = -16.85, -14.5, E - 0.09
    pbox(WHITE, (xb, y0, FL), (xb + 0.03, y1, FL + 1.72)); box('g_steel', (xb - 0.33, y0, FL), (xb, y1, FL + 0.12))
    for t in range(4):
        zz = FL + 0.2 + 0.38 * t; xo = xb - 0.3 + 0.07 * t
        pbox('g_steel', (xo - 0.012, y0, zz - 0.02), (xb, y1, zz)); pbox('g_steel', (xo - 0.012, y0, zz), (xo, y1, zz + 0.07))
        for k in range(8):
            ya = y0 + 0.04 + 0.287 * k; i = (t * 5 + k * 7) % 12
            pbox(cols[i], (xo + 0.004, ya, zz), (xo + 0.022, ya + 0.265, zz + 0.33))
            tc = BLACK if cols[i] in (WHITE, 'g_c_cream', 'g_p_yellow', 'g_c_pink') else WHITE
            lab(tc, titles[i], 0.05 if len(titles[i]) < 6 else 0.04, (xo + 0.003, ya + 0.1325, zz + 0.26), 'W')
            pbox(cols[(i + 5) % 12], (xo + 0.002, ya + 0.03, zz + 0.07), (xo + 0.004, ya + 0.235, zz + 0.23))
            fquad(tc, (xo + 0.003, ya + 0.03, zz + 0.03), (xo + 0.003, ya + 0.16, zz + 0.03), (xo + 0.003, ya + 0.16, zz + 0.045), (xo + 0.003, ya + 0.03, zz + 0.045), (-1, 0, 0))
    sign_board_x(RED, xb - 0.01, y0, y1, FL + 1.74, FL + 1.92, [('MAGAZINES + PAPERS', 0.085, 0.045, WHITE)], faces='W', th=0.03)
    collide((xb - 0.33, y0, FL), (xb + 0.03, y1, FL + 1.9))
    # ---- on the counter's short arm (customers stand south of it): lottery, lighters, a charity box, the radio
    zc = FL + 1.04; yc = -7.9
    pbox(GLASS, (-10.85, yc - 0.12, zc), (-10.45, yc + 0.12, zc + 0.5))
    for k in range(8):
        g = ('g_p_red', 'g_p_yellow', 'g_p_green', 'g_p_blue', 'g_p_orange', 'g_c_pink', 'g_p_purple', 'g_c_teal')[k]
        x0 = -10.83 + 0.095 * (k % 4); zz = zc + 0.03 + 0.24 * (k // 4)
        pbox(g, (x0, yc - 0.1, zz), (x0 + 0.08, yc - 0.02, zz + 0.2)); pbox('g_yellow', (x0 + 0.01, yc - 0.102, zz + 0.12), (x0 + 0.07, yc - 0.1, zz + 0.17))
    cyl('g_chrome', (-10.3, yc + 0.1, zc), (-10.3, yc + 0.1, zc + 0.62), 0.01, 6)
    sign_board('g_yellow', -10.52, -10.08, yc + 0.1, zc + 0.62, zc + 0.9, [('LOTTO', 0.1, 0.15, RED), ('JACKPOT 12 MILLION', 0.034, 0.07, BLACK), ('PLAY HERE', 0.034, 0.02, BLACK)], faces='S', th=0.02)
    box(BLACK, (-10.0, yc - 0.16, zc), (-9.72, yc + 0.02, zc + 0.03))
    for k in range(10): cyl(('g_p_red', 'g_p_blue', 'g_p_green', 'g_yellow', 'g_c_pink')[k % 5], (-9.975 + 0.05 * (k % 5), yc - 0.12 + 0.08 * (k // 5), zc + 0.03), (-9.975 + 0.05 * (k % 5), yc - 0.12 + 0.08 * (k // 5), zc + 0.105), 0.012, 6)
    pbox(GLASS, (-11.2, yc - 0.1, zc), (-11.05, yc + 0.05, zc + 0.2)); pbox('g_chrome', (-11.19, yc - 0.09, zc), (-11.06, yc + 0.04, zc + 0.03)); pbox(RED, (-11.205, yc - 0.105, zc + 0.2), (-11.045, yc + 0.055, zc + 0.215))
    rx, ry = -9.5, yc + 0.02                         # the radio: a small set, its dial lit
    box('g_c_cream', (rx - 0.15, ry - 0.07, zc), (rx + 0.15, ry + 0.07, zc + 0.18))
    pbox('g_c_grey', (rx - 0.135, ry - 0.073, zc + 0.03), (rx + 0.02, ry - 0.07, zc + 0.15))
    for k in range(7): pbox('g_chrome', (rx - 0.13, ry - 0.075, zc + 0.04 + 0.016 * k), (rx + 0.015, ry - 0.073, zc + 0.046 + 0.016 * k))
    pbox('g_neon_y', (rx + 0.04, ry - 0.073, zc + 0.09), (rx + 0.135, ry - 0.07, zc + 0.14))
    for dx in (0.06, 0.115): cyl('g_chrome', (rx + dx, ry - 0.07, zc + 0.05), (rx + dx, ry - 0.085, zc + 0.05), 0.016, 8)
    cyl('g_chrome', (rx + 0.13, ry + 0.05, zc + 0.18), (rx + 0.2, ry + 0.05, zc + 0.5), 0.004, 4)
    SOUNDS.append(('radio', rx, ry, zc + 0.1))
    # ... and on the long arm: gum by the till, a dish of coins
    box('g_steel', (-11.88, -7.2, zc), (-11.7, -6.85, zc + 0.02))
    for k in range(12): pbox(('g_p_green', 'g_p_blue', 'g_c_pink', 'g_p_yellow')[k % 4], (-11.87 + 0.045 * (k % 4), -7.19 + 0.115 * (k // 4), zc + 0.02), (-11.835 + 0.045 * (k % 4), -7.09 + 0.115 * (k // 4), zc + 0.045 + 0.01 * (k % 3)))
    cyl(WHITE, (-11.75, -6.2, zc), (-11.75, -6.2, zc + 0.02), 0.06, 10, r1=0.075); cyl('g_p_orange', (-11.75, -6.2, zc + 0.012), (-11.75, -6.2, zc + 0.021), 0.05, 8)
    # ---- the tobacco gantry over the short arm: packets behind a rail on both sides, lit from under
    gx0, gx1, gy0, gy1, gz0, gz1 = -11.9, -9.2, -8.25, -7.55, 2.12, 2.78
    box('g_c_grey', (gx0, gy0 + 0.1, gz0), (gx1, gy1 - 0.1, gz1)); pbox('g_light_c', (gx0 + 0.05, gy0 + 0.15, gz0 - 0.012), (gx1 - 0.05, gy1 - 0.15, gz0))
    for (ax, ay) in ((gx0 + 0.1, gy0 + 0.2), (gx1 - 0.1, gy0 + 0.2), (gx0 + 0.1, gy1 - 0.2), (gx1 - 0.1, gy1 - 0.2)): cyl('g_steel', (ax, ay, gz1), (ax, ay, CEIL), 0.01, 5, caps=False)
    brands = ('g_p_red', WHITE, 'g_c_navy', 'g_yellow', 'g_p_green', 'g_c_teal', 'g_p_brown', BLACK, 'g_c_cream', 'g_p_blue')
    for s, yf in ((-1, gy0 + 0.1), (1, gy1 - 0.1)):
        for r in range(3):
            zz = gz0 + 0.06 + 0.17 * r
            pbox(WHITE, (gx0 + 0.04, yf + s * 0.0, zz - 0.02), (gx1 - 0.04, yf + s * 0.075, zz)); pbox('g_chrome', (gx0 + 0.04, yf + s * 0.07, zz), (gx1 - 0.04, yf + s * 0.075, zz + 0.02))
            for k in range(44):
                x0 = gx0 + 0.06 + 0.059 * k; g = brands[(k // 4 + r * 3) % 10]
                pbox(g, (x0, yf, zz), (x0 + 0.054, yf + s * 0.06, zz + 0.088))
                fquad(WHITE if g != WHITE else 'g_p_red', (x0 + 0.004, yf + s * 0.0605, zz + 0.05), (x0 + 0.05, yf + s * 0.0605, zz + 0.05), (x0 + 0.05, yf + s * 0.0605, zz + 0.075), (x0 + 0.004, yf + s * 0.0605, zz + 0.075), (0, s, 0))
        f = 'S' if s < 0 else 'N'
        pbox(BLACK, (gx0, yf + s * 0.001, gz1 - 0.14), (gx1, yf + s * 0.09, gz1))
        lab(WHITE, 'TOBACCO   -   ADULTS ONLY   -   ASK AT THE TILL', 0.06, (0.5 * (gx0 + gx1), yf + s * 0.092, gz1 - 0.095), f, res=3)
    # ---- the coffee bar: condiment pumps, napkins and straws, milk and sugar; two price boards on the tiles
    zb = FL + 0.96
    for k, g in enumerate(('g_p_red', 'g_p_yellow', WHITE)):
        x = -13.25 + 0.17 * k
        cyl(g, (x, S + 0.3, zb), (x, S + 0.3, zb + 0.2), 0.055, 10); cyl(BLACK, (x, S + 0.3, zb + 0.2), (x, S + 0.3, zb + 0.23), 0.058, 10)
        cyl('g_chrome', (x, S + 0.3, zb + 0.23), (x, S + 0.3, zb + 0.31), 0.008, 5); cyl('g_chrome', (x, S + 0.3, zb + 0.31), (x, S + 0.4, zb + 0.29), 0.007, 5)
    napkins(-12.72, S + 0.42, zb)
    cyl(GLASS, (-12.72, S + 0.2, zb), (-12.72, S + 0.2, zb + 0.16), 0.04, 8)
    for k in range(7): cyl(('g_p_red', WHITE)[k % 2], (-12.72 + 0.02 * math.cos(k), S + 0.2 + 0.02 * math.sin(k), zb + 0.01), (-12.72 + 0.03 * math.cos(k), S + 0.2 + 0.03 * math.sin(k), zb + 0.23), 0.003, 4, caps=False)
    box('g_chrome', (-21.42, S + 0.25, zb), (-21.02, S + 0.5, zb + 0.09))
    for k in range(3): cyl(('g_c_cream', WHITE, 'g_p_brown')[k], (-21.35 + 0.13 * k, S + 0.37, zb + 0.09), (-21.35 + 0.13 * k, S + 0.37, zb + 0.19), 0.045, 8)
    cyl('g_chrome', (-21.3, S + 0.58, zb), (-21.3, S + 0.58, zb + 0.22), 0.05, 10); cyl(BLACK, (-21.3, S + 0.58, zb + 0.22), (-21.3, S + 0.58, zb + 0.26), 0.03, 8)
    sign_board('g_yellow', -15.75, -14.45, S + 0.045, FL + 1.78, FL + 2.2, [('HOT DOGS', 0.15, 0.22, RED), ('2 FOR 3.00  -  HELP YOURSELF', 0.05, 0.08, BLACK)], faces='N', th=0.03)
    sign_board(BLACK, -21.0, -18.8, S + 0.045, FL + 1.82, FL + 2.3, [('COFFEE  TEA  COCOA', 0.1, 0.33, 'g_yellow'), ('SMALL 1.29     MEDIUM 1.59     LARGE 1.89', 0.06, 0.19, WHITE), ('REFILL YOUR OWN CUP 0.99', 0.06, 0.07, WHITE)], faces='N', th=0.03)
    sign_board('g_c_teal', -17.4, -15.95, S + 0.045, FL + 1.78, FL + 2.2, [('ICE SLUSH', 0.14, 0.22, WHITE), ('CHERRY   BLUE   LIME    1.79', 0.05, 0.08, WHITE)], faces='N', th=0.03)
    # ---- mats: in front of the coffee bar, behind the counter; the queue's mark on the floor
    for (a, b) in (((-21.0, S + 0.85), (-13.4, S + 1.6)), ((-11.1, -7.3), (-9.0, -3.6))):
        pbox(BLACK, (a[0], a[1], FL), (b[0], b[1], FL + 0.01))
        n = int((b[1] - a[1]) / 0.11)
        for k in range(n): pbox('g_c_grey', (a[0] + 0.05, a[1] + 0.04 + 0.11 * k, FL + 0.01), (b[0] - 0.05, a[1] + 0.08 + 0.11 * k, FL + 0.014))
    lab('g_yellow', 'QUEUE HERE', 0.16, (-13.1, -9.3, FL + 0.003), 'U', res=3)
    pbox('g_yellow', (-13.9, -9.05, FL), (-12.3, -9.0, FL + 0.003))
    # ---- the round mirrors in the corners, the cameras
    for (x, y) in ((W + 0.5, S + 0.5), (W + 0.5, PARTY - 0.6)):
        cyl('g_steel', (x, y, CEIL - 0.25), (x, y, CEIL), 0.012, 5, caps=False); cyl(BLACK, (x, y, CEIL - 0.27), (x, y, CEIL - 0.25), 0.36, 20)
        ball('g_chrome', (x, y, CEIL - 0.27), 0.34, sx=1.0, sz=0.5, seg=18, rings=10)
    camera(-17.0, -12.0); camera(-10.4, -5.6); camera(-9.6, -12.0); camera(-22.0, -19.5)
    cyl(WHITE, (-10.6, -9.2, CEIL - 0.01), (-10.6, -9.2, CEIL), 0.13, 16); cyl('g_c_grey', (-10.6, -9.2, CEIL - 0.014), (-10.6, -9.2, CEIL - 0.01), 0.1, 14)      # a ceiling speaker
    # ---- offers hanging over the aisles, posters in the window, the way out
    for (y, front, back) in ((-16.6, ('COFFEE + DONUT', '2.99'), ('ICE COLD SODA', '2 FOR 3.50')), (-13.0, ('HOT DOGS', '2 FOR 3.00'), ('CAR WASH TOKENS', 'AT THE TILL'))):
        x0, x1 = -16.2, -15.0
        pbox('g_yellow', (x0, y - 0.012, 2.45), (x1, y + 0.012, 2.98)); pbox(RED, (x0, y - 0.014, 2.92), (x1, y + 0.014, 2.98))
        for x in (x0 + 0.08, x1 - 0.08): cyl('g_steel', (x, y, 2.98), (x, y, CEIL), 0.004, 4, caps=False)
        for f, (l1, l2) in (('S', front), ('N', back)):
            yy = y + 0.014 * (1 if f == 'N' else -1)
            lab(BLACK, l1, 0.095 if len(l1) < 14 else 0.08, (0.5 * (x0 + x1), yy, 2.76), f, res=3); lab(RED, l2, 0.15 if len(l2) < 8 else 0.1, (0.5 * (x0 + x1), yy, 2.54), f, res=3)
    for (y, g, tc, l1, l2) in ((-19.4, 'g_yellow', RED, 'HOT COFFEE', '0.99'), (-9.6, 'g_c_paper', 'g_c_navy', 'LOTTO', 'PLAY HERE'), (-6.2, RED, WHITE, 'PHONE CARDS', 'ROAD MAPS')):
        x = E + 0.12
        pbox(g, (x - 0.004, y - 0.42, 1.15), (x + 0.004, y + 0.42, 2.25))
        lab(tc, l1, 0.15 if len(l1) < 8 else 0.1, (x + 0.0055, y, 1.85), 'E', res=3); lab(tc, l2, 0.22 if len(l2) < 6 else 0.1, (x + 0.0055, y, 1.4), 'E', res=3)
    exit_sign(E - 0.26, -12.0, 2.6, 'W')
    lab(WHITE, 'OPEN 24 HOURS', 0.055, (BX1 - 0.038, -12.0, 2.475), 'E', res=3)
    # ---- tickets on the price strips of the three shelving runs (make_gasstation.py gondola(): four shelves a side)
    for y in (-18.4, -14.8, -11.2):
        for s in (-1, 1):
            for lvl in range(4):
                zz = FL + 0.16 + 0.37 * lvl; yy = y + s * (0.42 - 0.04 * lvl + 0.0075)
                for k in range(30):
                    x0 = -22.1 + 0.3 * k
                    fquad('g_yellow' if (k + lvl) % 6 == 0 and lvl != 1 else 'g_c_paper', (x0, yy, zz - 0.031), (x0 + 0.07, yy, zz - 0.031), (x0 + 0.07, yy, zz + 0.002), (x0, yy, zz + 0.002), (0, s, 0))
                    fquad(BLACK, (x0 + 0.008, yy + s * 0.0006, zz - 0.02), (x0 + 0.045, yy + s * 0.0006, zz - 0.02), (x0 + 0.045, yy + s * 0.0006, zz - 0.008), (x0 + 0.008, yy + s * 0.0006, zz - 0.008), (0, s, 0))


# ------------------------------------------------------------------ outside
def vending(y0, kind):
    z = WALK; x0, x1 = BX1 + 0.06, BX1 + 0.82; y1 = y0 + 0.92
    body = 'g_p_blue' if kind == 0 else 'g_c_grey'
    box(body, (x0, y0, z + 0.06), (x1, y1, z + 1.86)); pbox(BLACK, (x0 + 0.03, y0 + 0.03, z), (x1 - 0.03, y1 - 0.03, z + 0.06))
    xf = x1 + 0.002
    if kind == 0:        # drinks: a lit front, a column of buttons, the hatch
        pbox('g_light_c', (x1, y0 + 0.06, z + 0.62), (x1 + 0.012, y1 - 0.24, z + 1.78))
        lab('g_c_navy', 'FIZZ', 0.2, (xf + 0.011, y0 + 0.37, z + 1.5), 'E', res=3); lab(RED, 'ICE COLD', 0.075, (xf + 0.011, y0 + 0.37, z + 1.36), 'E', res=3)
        for k, g in enumerate(('g_p_red', 'g_p_orange', 'g_p_green', 'g_c_navy')):
            cyl(g, (x1 + 0.014, y0 + 0.13 + 0.16 * k, z + 0.72), (x1 + 0.014, y0 + 0.13 + 0.16 * k, z + 1.15), 0.05, 8); cyl(WHITE, (x1 + 0.014, y0 + 0.13 + 0.16 * k, z + 1.15), (x1 + 0.014, y0 + 0.13 + 0.16 * k, z + 1.25), 0.022, 6)
        for k in range(8):
            pbox('g_neon_w', (x1, y1 - 0.19, z + 0.95 + 0.1 * k), (x1 + 0.012, y1 - 0.07, z + 1.02 + 0.1 * k)); pbox(('g_p_red', 'g_p_orange', 'g_p_green', 'g_c_navy')[k % 4], (x1 + 0.012, y1 - 0.18, z + 0.96 + 0.1 * k), (x1 + 0.014, y1 - 0.14, z + 1.01 + 0.1 * k))
        pbox('g_chrome', (x1, y1 - 0.19, z + 0.72), (x1 + 0.012, y1 - 0.07, z + 0.9)); pbox(BLACK, (x1 + 0.012, y1 - 0.14, z + 0.8), (x1 + 0.014, y1 - 0.12, z + 0.86))
        pbox(BLACK, (x1, y0 + 0.12, z + 0.2), (x1 + 0.02, y1 - 0.3, z + 0.48)); lab(WHITE, 'PUSH', 0.05, (x1 + 0.022, y0 + 0.37, z + 0.32), 'E')
    else:                # snacks: behind glass on five trays, a keypad
        pbox(BLACK, (x1 - 0.3, y0 + 0.06, z + 0.6), (x1 - 0.02, y1 - 0.26, z + 1.78)); quad(GLASS, (x1 + 0.004, y0 + 0.06, z + 0.6), (x1 + 0.004, y1 - 0.26, z + 0.6), (x1 + 0.004, y1 - 0.26, z + 1.78), (x1 + 0.004, y0 + 0.06, z + 1.78))
        for t in range(5):
            zz = z + 0.64 + 0.225 * t
            pbox(WHITE, (x1 - 0.28, y0 + 0.07, zz - 0.012), (x1 - 0.03, y1 - 0.27, zz))
            for k in range(5):
                g = ('g_p_red', 'g_p_yellow', 'g_p_blue', 'g_p_green', 'g_p_orange', 'g_c_pink', 'g_p_purple', 'g_c_teal')[(t * 3 + k) % 8]
                pbox(g, (x1 - 0.1, y0 + 0.09 + 0.115 * k, zz), (x1 - 0.05, y0 + 0.18 + 0.115 * k, zz + 0.15 + 0.02 * ((t + k) % 2)))
                fquad(WHITE, (x1 - 0.0495, y0 + 0.1 + 0.115 * k, zz + 0.06), (x1 - 0.0495, y0 + 0.17 + 0.115 * k, zz + 0.06), (x1 - 0.0495, y0 + 0.17 + 0.115 * k, zz + 0.1), (x1 - 0.0495, y0 + 0.1 + 0.115 * k, zz + 0.1), (1, 0, 0))
        pbox(BLACK, (x1, y1 - 0.22, z + 1.0), (x1 + 0.012, y1 - 0.05, z + 1.5)); pbox('g_lcd', (x1 + 0.012, y1 - 0.2, z + 1.38), (x1 + 0.014, y1 - 0.07, z + 1.46))
        for k in range(12): pbox('g_chrome', (x1 + 0.012, y1 - 0.195 + 0.045 * (k % 3), z + 1.08 + 0.055 * (k // 3)), (x1 + 0.016, y1 - 0.165 + 0.045 * (k % 3), z + 1.115 + 0.055 * (k // 3)))
        pbox(BLACK, (x1, y0 + 0.1, z + 0.2), (x1 + 0.02, y1 - 0.3, z + 0.46)); lab(WHITE, 'SNACKS', 0.09, (xf, y0 + 0.37, z + 1.8), 'E', res=3)
    collide((x0, y0, z), (x1, y1, z + 1.86))


def cone(x, y, z=ASPH):
    box(BLACK, (x - 0.17, y - 0.17, z), (x + 0.17, y + 0.17, z + 0.03))
    cyl('g_p_orange', (x, y, z + 0.03), (x, y, z + 0.5), 0.13, 12, r1=0.025); cyl(WHITE, (x, y, z + 0.24), (x, y, z + 0.34), 0.084, 12, caps=False, r1=0.058)


def bicycle(x, y, z=WALK):
    """A bicycle standing along x: its wheels' middles 1.04 m apart."""
    R = 0.33
    for wx in (x - 0.52, x + 0.52):
        torus(BLACK, (wx, y, z + R), 'y', R, 0.018, 20, 6); torus('g_chrome', (wx, y, z + R), 'y', R - 0.03, 0.007, 16, 4)
        for k in range(8): a = TAU * k / 8; cyl('g_chrome', (wx, y, z + R), (wx + (R - 0.03) * math.cos(a), y, z + R + (R - 0.03) * math.sin(a)), 0.002, 3, caps=False)
    bb = (x - 0.08, y, z + 0.29); seat = (x - 0.2, y, z + 0.82); head = (x + 0.36, y, z + 0.8)
    for (a, b) in ((bb, seat), ((x - 0.17, y, z + 0.72), head), (bb, (x + 0.34, y, z + 0.72)), (bb, (x - 0.52, y, z + R)), (seat, (x - 0.52, y, z + R))): cyl('g_p_red', a, b, 0.015, 6)
    cyl('g_chrome', (x + 0.33, y, z + 0.86), (x + 0.52, y, z + R), 0.012, 6); cyl('g_chrome', (x + 0.33, y - 0.24, z + 0.9), (x + 0.33, y + 0.24, z + 0.9), 0.011, 6)
    for s in (-1, 1): cyl(BLACK, (x + 0.33, y + s * 0.15, z + 0.9), (x + 0.33, y + s * 0.25, z + 0.9), 0.016, 6)
    box(BLACK, (x - 0.32, y - 0.06, z + 0.82), (x - 0.08, y + 0.06, z + 0.86)); cyl('g_chrome', bb, (x - 0.08, y + 0.09, z + 0.29), 0.012, 5); cyl('g_chrome', (x - 0.08, y + 0.09, z + 0.29), (x + 0.02, y + 0.09, z + 0.14), 0.008, 5)
    cyl('g_chrome', (x - 0.08, y - 0.01, z + 0.29), (x - 0.08, y + 0.01, z + 0.29), 0.09, 12)


def outside():
    z = ASPH + 0.16
    for x in ISL_X:
        for n, yy in ((1 if x < 12 else 3, -2.4), (2 if x < 12 else 4, 2.4)):
            # the pump's number, a lit box under the canopy
            box(RED, (x - 0.08, yy - 0.4, 4.42), (x + 0.08, yy + 0.4, 5.08))
            for s, f in ((1, 'E'), (-1, 'W')):
                pbox('g_light_c', (x + s * 0.08, yy - 0.34, 4.48), (x + s * 0.092, yy + 0.34, 5.02)); lab(BLACK, str(n), 0.46, (x + s * 0.094, yy, 4.58), f, res=4)
            for dy in (-0.3, 0.3): cyl('g_steel', (x, yy + dy, 5.08), (x, yy + dy, CAN_Z0), 0.012, 5, caps=False)
        # an oil rack and a washer-fluid stack on the island
        ry = 3.75
        for (a, b) in ((x - 0.26, ry - 0.2), (x + 0.26, ry - 0.2), (x - 0.26, ry + 0.2), (x + 0.26, ry + 0.2)): cyl('g_steel', (a, b, z), (a, b, z + 1.3), 0.012, 5)
        for lv in range(3):
            zz = z + 0.12 + 0.4 * lv
            pbox('g_steel', (x - 0.27, ry - 0.21, zz - 0.015), (x + 0.27, ry + 0.21, zz))
            for k in range(8):
                g = ('g_c_navy', 'g_yellow', 'g_p_red', 'g_c_grey')[(k + lv) % 4]; bx = x - 0.24 + 0.125 * (k % 4); by = ry - 0.17 + 0.2 * (k // 4)
                box(g, (bx, by, zz), (bx + 0.105, by + 0.15, zz + 0.24)); cyl(BLACK if g != 'g_c_grey' else RED, (bx + 0.03, by + 0.075, zz + 0.24), (bx + 0.03, by + 0.075, zz + 0.27), 0.02, 6)
                for s, f in ((-1, 'W'), (1, 'E')):
                    if (k % 4 == 0 and s < 0) or (k % 4 == 3 and s > 0): fquad(WHITE, (bx + (0.1055 if s > 0 else -0.0005), by + 0.02, zz + 0.08), (bx + (0.1055 if s > 0 else -0.0005), by + 0.13, zz + 0.08), (bx + (0.1055 if s > 0 else -0.0005), by + 0.13, zz + 0.17), (bx + (0.1055 if s > 0 else -0.0005), by + 0.02, zz + 0.17), (s, 0, 0))
        sign_board_x('g_yellow', x, ry - 0.24, ry + 0.24, z + 1.3, z + 1.52, [('MOTOR OIL', 0.07, 0.115, BLACK), ('PAY INSIDE', 0.045, 0.035, RED)], th=0.04)
        ry = -3.75
        for k in range(6): box('g_p_blue', (x - 0.24 + 0.17 * (k % 3), ry - 0.15 + 0.17 * (k // 3), z), (x - 0.09 + 0.17 * (k % 3), ry + 0.0 + 0.17 * (k // 3), z + 0.3)); cyl(WHITE, (x - 0.2 + 0.17 * (k % 3), ry - 0.075 + 0.17 * (k // 3), z + 0.3), (x - 0.2 + 0.17 * (k % 3), ry - 0.075 + 0.17 * (k // 3), z + 0.34), 0.025, 6)
        cyl('g_p_red', (x + 0.32, ry, z), (x + 0.32, ry, z + 0.3), 0.12, 12, r1=0.15); lab(WHITE, 'FIRE', 0.06, (x + 0.47, ry, z + 0.13), 'E'); torus('g_chrome', (x + 0.32, ry, z + 0.3), 'x', 0.14, 0.006, 10, 4, 0.0, math.pi)
        # signs on the canopy's columns
        for yy in (-4.7, 4.7):
            for s, f in ((1, 'E'), (-1, 'W')):
                xs = x + s * 0.238
                pbox(WHITE, (xs - 0.004, yy - 0.19, z + 1.86), (xs + 0.004, yy + 0.19, z + 2.44))
                xl = xs + s * 0.0055
                torus(RED, (xl, yy, z + 2.25), 'x', 0.1, 0.012, 16, 4); cyl(RED, (xl, yy - 0.07, z + 2.18), (xl, yy + 0.07, z + 2.32), 0.01, 4)
                pbox(BLACK, (xs + s * 0.004, yy - 0.05, z + 2.24), (xs + s * 0.006, yy + 0.04, z + 2.26))
                lab(RED, 'NO SMOKING', 0.045, (xl, yy, z + 2.045), f); lab(BLACK, 'SWITCH OFF ENGINE', 0.03, (xl, yy, z + 1.97), f); lab(BLACK, 'NO PHONES AT THE PUMP', 0.024, (xl, yy, z + 1.91), f)
    # ---- the air / water / vacuum corner
    ax, ay = 9.0, -29.5
    cyl('g_steel', (ax + 0.05, ay - 0.42, ASPH + 0.14), (ax + 0.05, ay - 0.42, ASPH + 2.75), 0.035, 8)
    sign_board('g_p_blue', ax - 0.85, ax + 0.95, ay - 0.42, ASPH + 2.2, ASPH + 2.72, [('AIR   WATER   VACUUM', 0.13, 0.3, WHITE), ('COINS OR TOKENS FROM THE SHOP', 0.06, 0.1, WHITE)], faces='N', th=0.04)
    for k in range(3): torus('g_p_green', (ax - 1.215 - 0.03 * k, ay, ASPH + 1.0), 'x', 0.17, 0.018, 16, 6)                       # the water hose, coiled on its hook
    cyl('g_chrome', (ax - 1.2, ay, ASPH + 1.17), (ax - 1.32, ay, ASPH + 1.17), 0.012, 6); cyl('g_chrome', (ax - 1.2, ay - 0.15, ASPH + 0.6), (ax - 1.27, ay - 0.15, ASPH + 0.6), 0.02, 8)
    lab(WHITE, 'WATER', 0.08, (ax - 1.202, ay, ASPH + 1.35), 'W')
    box('g_chrome', (ax - 0.5, ay - 0.15, ASPH + 1.05), (ax - 0.46, ay + 0.1, ASPH + 1.4)); pbox(BLACK, (ax - 0.46, ay - 0.04, ASPH + 1.25), (ax - 0.457, ay - 0.02, ASPH + 1.32))
    cyl(WHITE, (ax - 0.85, ay + 0.25, ASPH + 0.5), (ax - 0.85, ay + 0.262, ASPH + 0.5), 0.1, 16); cyl(BLACK, (ax - 0.85, ay + 0.262, ASPH + 0.5), (ax - 0.8, ay + 0.264, ASPH + 0.56), 0.004, 3)       # the gauge
    torus(BLACK, (ax - 0.85, ay + 0.258, ASPH + 0.5), 'y', 0.1, 0.008, 16, 4)
    box('g_chrome', (ax + 0.55, ay + 0.3, ASPH + 0.95), (ax + 0.85, ay + 0.36, ASPH + 1.3)); pbox(BLACK, (ax + 0.68, ay + 0.36, ASPH + 1.15), (ax + 0.7, ay + 0.363, ASPH + 1.22))
    lab(BLACK, '1.00', 0.07, (ax + 0.7, ay + 0.362, ASPH + 1.0), 'N')
    cone(ax + 2.6, ay + 0.1); cone(ax + 2.95, ay - 0.25); cone(ax + 3.3, ay + 0.15)
    for k in range(3): torus(BLACK, (ax - 2.7, ay - 0.1 + 0.02 * k, ASPH + 0.11 + 0.21 * k), 'z', 0.2, 0.105, 14, 8)
    # ---- the front walk: vending machines, a payphone, a board for the day's special, bollards at the doors
    vending(-21.55, 1); vending(-20.58, 0)
    px, py, pz = -4.75, 6.0, WALK
    box('g_metal', (px - 0.06, py - 0.06, pz), (px + 0.06, py + 0.06, pz + 1.05)); box('g_steel', (px - 0.16, py - 0.16, pz), (px + 0.16, py + 0.16, pz + 0.03))
    pbox('g_metal', (px + 0.0, py - 0.32, pz + 1.05), (px + 0.03, py + 0.32, pz + 2.0))
    for s in (-1, 1): pbox('g_metal', (px - 0.34, py + s * 0.32 - 0.012, pz + 1.05), (px + 0.03, py + s * 0.32 + 0.012, pz + 2.0))
    pbox('g_metal', (px - 0.36, py - 0.34, pz + 2.0), (px + 0.04, py + 0.34, pz + 2.03)); pbox('g_metal', (px - 0.34, py - 0.32, pz + 1.03), (px + 0.03, py + 0.32, pz + 1.06))
    box(BLACK, (px - 0.13, py - 0.13, pz + 1.3), (px, py + 0.13, pz + 1.78))
    for k in range(12): pbox('g_chrome', (px - 0.134, py + 0.07 - 0.045 * (k % 3) - 0.03, pz + 1.36 + 0.045 * (k // 3)), (px - 0.13, py + 0.07 - 0.045 * (k % 3), pz + 1.39 + 0.045 * (k // 3)))
    pbox('g_lcd', (px - 0.133, py - 0.07, pz + 1.58), (px - 0.13, py + 0.07, pz + 1.62)); pbox('g_chrome', (px - 0.134, py - 0.03, pz + 1.66), (px - 0.13, py + 0.03, pz + 1.7))
    cyl(BLACK, (px - 0.15, py + 0.2, pz + 1.42), (px - 0.15, py + 0.2, pz + 1.66), 0.02, 6); ball(BLACK, (px - 0.15, py + 0.2, pz + 1.68), 0.035, seg=6, rings=4); ball(BLACK, (px - 0.15, py + 0.2, pz + 1.40), 0.035, seg=6, rings=4)
    tube('g_chrome', [(px - 0.13, py + 0.1, pz + 1.32), (px - 0.2, py + 0.14, pz + 1.15), (px - 0.2, py + 0.2, pz + 1.25), (px - 0.15, py + 0.2, pz + 1.38)], 0.006, 4)
    sign_board_x('g_p_blue', px + 0.015, py - 0.3, py + 0.3, pz + 2.03, pz + 2.25, [('PHONE', 0.12, 0.05, WHITE)], th=0.05)
    collide((px - 0.34, py - 0.33, pz), (px + 0.04, py + 0.33, pz + 2.0))
    bx, by = -5.35, 2.75
    for s in (-1, 1): box('g_wood', (bx - 0.03, by + s * 0.33 - 0.025, WALK), (bx + 0.03, by + s * 0.33 + 0.025, WALK + 1.12)); box('g_wood', (bx - 0.22, by + s * 0.33 - 0.03, WALK), (bx + 0.22, by + s * 0.33 + 0.03, WALK + 0.04))
    sign_board_x(BLACK, bx, by - 0.31, by + 0.31, WALK + 0.2, WALK + 1.1, [('TODAY', 0.13, 0.7, 'g_yellow'), ('MEATLOAF', 0.085, 0.52, WHITE), ('MASH + GRAVY', 0.06, 0.4, WHITE), ('+ PIE', 0.085, 0.24, WHITE), ('6.95', 0.13, 0.06, 'g_yellow')], th=0.03)
    for y in (-13.5, -12.0, -10.5, -1.45, 0.1, 1.65): bollard(-4.55, y, WALK, 0.9, 'g_metal')
    bicycle(-7.0, 29.22)
    # ---- light: tubes along the awning's edge, words in the diner's windows, a frame round its door
    ZFORCE[0] = 'sign'
    cyl('g_neon_p', (BX1 + 2.285, -0.4, 3.5), (BX1 + 2.285, 21.45, 3.5), 0.02, 6); cyl('g_neon_b', (BX1 + 2.285, -21.45, 3.5), (BX1 + 2.285, -0.6, 3.5), 0.02, 6)
    cyl('g_neon_w', (BX1 + 2.285, -21.45, 3.42), (BX1 + 2.285, 21.45, 3.42), 0.014, 6)
    E = BX1 - 0.3
    text('g_neon_y', 'BURGERS', 0.26, (E + 0.05, 8.85, 2.5), 'E', depth=0.03)
    text('g_neon_p', 'SHAKES', 0.26, (E + 0.05, 18.3, 2.5), 'E', depth=0.03)
    for y in (-1.06, 1.26): cyl('g_neon_r', (BX1 + 0.03, y, WALK + 0.1), (BX1 + 0.03, y, 2.62), 0.016, 6)
    cyl('g_neon_r', (BX1 + 0.03, -1.06, 2.62), (BX1 + 0.03, 1.26, 2.62), 0.016, 6)
    ZFORCE[0] = None


diner()
shop()
outside()

def gs(p): return (p[0], p[2], -p[1])
tris = sum(len(v) // 3 for v in G.values())
PKG = os.path.join(os.path.dirname(OUT), 'places', 'service_station')      # (the detail is a place package: engine/place_package.h; its manifest place.pkg is kept by hand)
with open(os.path.join(PKG, 'detail.mesh'), 'w') as f:
    for g in sorted(G):
        v = G[g]
        f.write('mesh %s %d\n' % (g, len(v) // 3))
        for p, n, uv in v:
            f.write('%.4f %.4f %.4f %.3f %.3f %.3f %.4f %.4f\n' % (p.x, p.z, -p.y, n.x, n.z, -n.y, uv[0], uv[1]))
with open(os.path.join(PKG, 'detail.col'), 'w') as f:
    f.write('# detail.mesh (tools/gasstation/make_station_detail.py): its zones, colliders and what sounds - game space (x east, y up, z south), from the station\'s origin\n')
    f.write('# zone <name> <x0 y0 z0 x1 y1 z1> <shown within this many metres of the box>\n')
    for zn in sorted(ZB):
        lo, hi = ZB[zn]
        f.write('zone %s %.3f %.3f %.3f %.3f %.3f %.3f %.0f\n' % (zn, lo.x, lo.z, -hi.y, hi.x, hi.z, -lo.y, SHOW[zn]))
    for lo, hi in COL:
        f.write('box %.3f %.3f %.3f %.3f %.3f %.3f\n' % (lo[0], lo[2], -hi[1], hi[0], hi[2], -lo[1]))
    for (nm, x, y, z) in SOUNDS:
        f.write('sound %s %.3f %.3f %.3f\n' % (nm, x, z, -y))
per = {}
for g, v in G.items(): per[g.split('.')[0]] = per.get(g.split('.')[0], 0) + len(v) // 3
print('STATION DETAIL', tris, 'triangles in', len(G), 'parts;', per, 'colliders', len(COL))
