# Builds the base's shuttle bus and its stop in Blender and exports them for the game:
#   blender -b --python tools/bus/make_bus.py
# Output (assets/bus/): bus.mesh, stop.mesh (one block per material: "mesh <name> <triangles>",
# then position, normal, uv in metres per vertex), bus.blend.
#
# (2026-11-29, the owner: "add bus where +20 people can go inside ... make it high quality in
#  blender ... bus stop with people waiting".)
#
# THE BUS: a 24-seat shuttle, 8.4 m long, 2.5 m wide, 3.0 m high - a rounded body (every solid
# is a box under Blender's bevel modifier, evaluated: real rounded edges with smooth normals),
# a deep windscreen, a band of side glass with slim pillars, a two-leaf door at the front right
# standing open, wheel arches with twin rear wheels, bumpers, lamps, mirrors on arms, a lit
# destination sign, a roof unit; inside a floor, six rows of 2 + 2 seats with grab handles, a
# driver's seat and wheel, rails along the ceiling, ceiling lamps.
# Its origin is the middle of its footprint on the road; it faces Blender +Y (the game's -z).
# The seats' places are npc.cpp's kBusSeat (keep in step): rows 2.2 .. -1.8 m, +-0.40 / +-0.85.
#
# THE STOP: a glass shelter 4 m long with a bench, a roof, a lit panel and a sign post, on a
# paved strip. Its origin is the middle of its kerb edge; the road lies toward Blender -X...
# no: toward -Y (the game's +z in its own frame; the engine turns it to the road).
# Materials are the station's (rocket.cpp kMats g_*): no new ones.
#
# Blender space: X east, Y north, Z up. Game space: x = X, y = Z, z = -Y.
import bpy, bmesh, math, os
from mathutils import Vector

bpy.ops.wm.read_factory_settings(use_empty=True)
OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), 'assets', 'bus')
os.makedirs(OUT, exist_ok=True)
TAU = 2.0 * math.pi
G = {}

WHITE, BLACK, GLASS, CHROME, STEEL, RED, YELLOW, SEAT, LIGHT, LAMP_R, FLOORM, PAVER, WOOD, BLUE = \
    'g_white', 'g_black', 'g_glass', 'g_chrome', 'g_steel', 'g_red', 'g_yellow', 'g_seat', 'g_light', 'g_neon_r', 'g_conc', 'g_paver', 'g_wood', 'g_p_blue'


def planar_uv(p, n):
    if abs(n.z) > 0.95: t, b = Vector((1, 0, 0)), Vector((0, 1, 0))
    else:
        t = Vector((0, 0, 1)).cross(n).normalized()
        b = n.cross(t).normalized()
    return (p.dot(t), -p.dot(b))


def tri(g, a, b, c, n=None):
    a, b, c = Vector(a), Vector(b), Vector(c)
    fn = (b - a).cross(c - a)
    if fn.length < 1e-10: return
    fn.normalize()
    N = [fn, fn, fn] if n is None else [Vector(x).normalized() for x in n]
    G.setdefault(g, []).extend([(a, N[0], planar_uv(a, fn)), (b, N[1], planar_uv(b, fn)), (c, N[2], planar_uv(c, fn))])


def quad(g, a, b, c, d): tri(g, a, b, c); tri(g, a, c, d)
def quad2(g, a, b, c, d): quad(g, a, b, c, d); quad(g, d, c, b, a)


def box(g, lo, hi):
    x0, y0, z0 = [min(a, b) for a, b in zip(lo, hi)]; x1, y1, z1 = [max(a, b) for a, b in zip(lo, hi)]
    quad(g, (x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1)); quad(g, (x0, y1, z0), (x1, y1, z0), (x1, y0, z0), (x0, y0, z0))
    quad(g, (x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1)); quad(g, (x1, y1, z0), (x0, y1, z0), (x0, y1, z1), (x1, y1, z1))
    quad(g, (x1, y0, z0), (x1, y1, z0), (x1, y1, z1), (x1, y0, z1)); quad(g, (x0, y1, z0), (x0, y0, z0), (x0, y0, z1), (x0, y1, z1))


def rbox(g, lo, hi, r=0.05, seg=3):
    """A box with rounded edges: Blender's bevel modifier on a cube, evaluated - smooth normals."""
    x0, y0, z0 = [min(a, b) for a, b in zip(lo, hi)]; x1, y1, z1 = [max(a, b) for a, b in zip(lo, hi)]
    r = min(r, 0.49 * min(x1 - x0, y1 - y0, z1 - z0))
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1.0)
    for v in bm.verts:
        v.co = Vector((x0 + (v.co.x + 0.5) * (x1 - x0), y0 + (v.co.y + 0.5) * (y1 - y0), z0 + (v.co.z + 0.5) * (z1 - z0)))
    me = bpy.data.meshes.new('rb'); bm.to_mesh(me); bm.free()
    for p in me.polygons: p.use_smooth = True
    ob = bpy.data.objects.new('rb', me); bpy.context.scene.collection.objects.link(ob)
    md = ob.modifiers.new('bev', 'BEVEL'); md.width = r; md.segments = seg; md.limit_method = 'NONE'
    ev = ob.evaluated_get(bpy.context.evaluated_depsgraph_get()); em = ev.to_mesh(); em.calc_loop_triangles()
    V = em.vertices
    for t in em.loop_triangles:
        i0, i1, i2 = t.vertices
        tri(g, V[i0].co, V[i1].co, V[i2].co, (V[i0].normal, V[i1].normal, V[i2].normal))
    ev.to_mesh_clear(); bpy.data.objects.remove(ob); bpy.data.meshes.remove(me)


def cyl(g, p0, p1, r, seg=14, caps=True):
    p0, p1 = Vector(p0), Vector(p1)
    ax = (p1 - p0).normalized()
    u = ax.cross(Vector((0, 0, 1)))
    if u.length < 1e-4: u = ax.cross(Vector((1, 0, 0)))
    u.normalize(); v = ax.cross(u)
    ring = [(u * math.cos(TAU * i / seg) + v * math.sin(TAU * i / seg)) for i in range(seg)]
    for i in range(seg):
        a, b = ring[i], ring[(i + 1) % seg]
        tri(g, p0 + a * r, p0 + b * r, p1 + b * r, (a, b, b)); tri(g, p0 + a * r, p1 + b * r, p1 + a * r, (a, b, a))
        if caps:
            tri(g, p0, p0 + b * r, p0 + a * r); tri(g, p1, p1 + a * r, p1 + b * r)


# ============================================================ the bus
L, W = 8.4, 2.5
HX, Y0, Y1 = W / 2, -L / 2, L / 2          # the front is +Y
FL = 0.62                                  # the floor
SILL, HEAD, ROOF = 1.45, 2.55, 3.0         # the glass band, the roof's top
DOOR0, DOOR1 = 2.05, 3.25                  # the door opening (front right: +X side), along Y


def bus():
    t = 0.06
    # ---- the body: skirt, the pillars' band, the roof - rounded
    rbox(WHITE, (-HX, Y0, 0.36), (HX, Y1, SILL), 0.14, 4) if False else None
    # (the skirt as four walls, so the inside is open: each a rounded slab)
    # (the sides: a band above the wheels' height, and below it the panels BETWEEN the wheel
    #  arches - the wheels stand in openings, with a dark well behind each)
    WY = (DOOR1 + 0.55, -2.25)
    ARCH = 0.60
    def side(sx, ya, yb):
        x0, x1 = (-HX, -HX + t) if sx < 0 else (HX - t, HX)
        rbox(WHITE, (x0, ya, 1.06), (x1, yb, SILL), 0.02)
        cuts = sorted((w - ARCH, w + ARCH) for w in WY if w + ARCH > ya and w - ARCH < yb)
        y = ya
        for (c0, c1) in cuts:
            if c0 > y + 0.02: rbox(WHITE, (x0, y, 0.36), (x1, c0, 1.08), 0.02)
            y = max(y, c1)
        if yb > y + 0.02: rbox(WHITE, (x0, y, 0.36), (x1, yb, 1.08), 0.02)
        for w in WY:
            if w + ARCH > ya and w - ARCH < yb:
                # (the well: a back plate behind the wheels, a top and two ends - the wheel itself stands in it)
                xa, xb = sorted((sx * (HX - 0.70), sx * (HX - 0.66))); xo = sorted((sx * (HX - 0.66), sx * (HX - t)))
                box(BLACK, (xa, w - ARCH, 0.30), (xb, w + ARCH, 1.06))
                box(BLACK, (xo[0], w - ARCH, 1.02), (xo[1], w + ARCH, 1.06))
                for ye in (w - ARCH, w + ARCH - 0.03): box(BLACK, (xo[0], ye, 0.36), (xo[1], ye + 0.03, 1.06))
    side(-1, Y0, Y1); side(1, Y0, DOOR0); side(1, DOOR1, Y1)
    rbox(WHITE, (-HX, Y0, 0.36), (HX, Y0 + t, SILL), 0.025)                                   # the back
    rbox(WHITE, (-HX, Y1 - t, 0.36), (HX, Y1, 1.15), 0.025)                                   # the front, under the windscreen
    rbox(RED, (-HX - 0.006, Y0 - 0.006, 0.80), (HX + 0.006, Y0 + 0.02, 0.95), 0.01)
    for sx in (-1, 1):                                                                        # a red band along the sides
        ya, yb = (Y0, Y1) if sx < 0 else (Y0, DOOR0)
        box(RED, (sx * HX - 0.006 * (sx < 0) + (0.0 if sx < 0 else 0.0), ya, 0.80), (sx * (HX + 0.006), yb, 0.95))
    box(RED, (HX, DOOR1, 0.80), (HX + 0.006, Y1, 0.95))
    rbox(WHITE, (-HX, Y0, HEAD), (HX, Y1, ROOF), 0.16, 5)                                     # the roof
    rbox(STEEL, (-0.8, -2.6, ROOF - 0.02), (0.8, -0.6, ROOF + 0.22), 0.07)                    # the roof unit
    box(BLACK, (-0.7, -2.5, ROOF + 0.22), (0.7, -0.7, ROOF + 0.235))
    # ---- the glass band: pillars and panes
    PIL = [Y0 + 0.08, -2.75, -1.35, 0.05, 1.45, DOOR0 - 0.02, DOOR1 + 0.02, Y1 - 0.10]
    for sx in (-1, 1):
        x = sx * (HX - 0.03)
        for y in PIL:
            if sx > 0 and DOOR0 - 0.03 < y < DOOR1 + 0.03 and y not in (DOOR0 - 0.02, DOOR1 + 0.02): continue
            rbox(BLACK, (x - 0.035, y - 0.05, SILL), (x + 0.035, y + 0.05, HEAD), 0.015)
        for a, b in zip(PIL[:-1], PIL[1:]):
            if sx > 0 and abs(a - (DOOR0 - 0.02)) < 1e-6: continue                                # (the door: open)
            quad2(GLASS, (x, a + 0.05, SILL + 0.02), (x, b - 0.05, SILL + 0.02), (x, b - 0.05, HEAD - 0.02), (x, a + 0.05, HEAD - 0.02))
    # the windscreen (deep, leaning back a little) and the rear window
    quad2(GLASS, (-HX + 0.12, Y1 - 0.02, 1.15), (HX - 0.12, Y1 - 0.02, 1.15), (HX - 0.14, Y1 - 0.16, HEAD - 0.02), (-HX + 0.14, Y1 - 0.16, HEAD - 0.02))
    for sx in (-1, 1): rbox(BLACK, (sx * (HX - 0.10) - 0.04, Y1 - 0.20, 1.12), (sx * (HX - 0.10) + 0.04, Y1 - 0.0, HEAD), 0.02)
    quad2(GLASS, (-HX + 0.25, Y0 + 0.02, SILL + 0.05), (HX - 0.25, Y0 + 0.02, SILL + 0.05), (HX - 0.25, Y0 + 0.02, HEAD - 0.1), (-HX + 0.25, Y0 + 0.02, HEAD - 0.1))
    # the destination sign over the windscreen, lit
    rbox(BLACK, (-0.85, Y1 - 0.10, HEAD - 0.02), (0.85, Y1 + 0.015, HEAD + 0.26), 0.02)
    box('g_neon_y', (-0.75, Y1 + 0.015, HEAD + 0.04), (0.75, Y1 + 0.02, HEAD + 0.20))
    # ---- bumpers, lamps, mirrors, wipers
    rbox(BLACK, (-HX - 0.02, Y1 - 0.05, 0.34), (HX + 0.02, Y1 + 0.09, 0.62), 0.05)
    rbox(BLACK, (-HX - 0.02, Y0 - 0.09, 0.34), (HX + 0.02, Y0 + 0.05, 0.62), 0.05)
    for sx in (-1, 1):
        cyl(LIGHT, (sx * 0.88, Y1 + 0.0, 0.86), (sx * 0.88, Y1 + 0.03, 0.86), 0.11, 16); cyl(CHROME, (sx * 0.88, Y1 - 0.01, 0.86), (sx * 0.88, Y1 + 0.02, 0.86), 0.135, 16, caps=False)
        cyl('g_neon_y', (sx * 1.08, Y1 + 0.0, 0.86), (sx * 1.08, Y1 + 0.025, 0.86), 0.06, 12)
        box(LAMP_R, (sx * 0.95 - 0.14, Y0 - 0.012, 0.98), (sx * 0.95 + 0.14, Y0, 1.30)); box('g_neon_y', (sx * 0.95 - 0.14, Y0 - 0.012, 1.32), (sx * 0.95 + 0.14, Y0, 1.42))
        # a mirror on an arm
        cyl(BLACK, (sx * HX, Y1 - 0.25, 2.25), (sx * (HX + 0.32), Y1 + 0.05, 2.15), 0.02, 8)
        rbox(BLACK, (sx * (HX + 0.26) - 0.03, Y1 + 0.02, 1.85), (sx * (HX + 0.26) + 0.10, Y1 + 0.08, 2.25), 0.02)
        cyl(BLACK, (sx * 0.35, Y1 + 0.0, 1.17), (sx * 0.05, Y1 - 0.06, 1.75), 0.012, 6)
    box(WHITE, (-0.26, Y0 - 0.008, 0.66), (0.26, Y0, 0.78))                                   # the number plate
    # ---- wheels: single at the front, twin at the back; arches
    for (y, twin) in ((2.55 - 0.0 if False else 1.45 + 1.15, False), (-2.35, True)):
        pass
    for (y, twin) in ((2.75, False), (-2.25, True)):
        if y > DOOR0 - 0.6 and y < DOOR1 + 0.6: y = DOOR1 + 0.55          # (the front axle is ahead of the door)
        for sx in (-1, 1):
            x_out = sx * (HX - 0.02)
            # (the wheels themselves are wheel.mesh: the game turns them - rocket.cpp bus_place)
            # the arch: a dark lip round the wheel
            for k in range(8):
                a0, a1 = math.pi * k / 8, math.pi * (k + 1) / 8
                p0 = (x_out + sx * 0.012, y + 0.56 * math.cos(a0), 0.47 + 0.56 * math.sin(a0)); p1 = (x_out + sx * 0.012, y + 0.56 * math.cos(a1), 0.47 + 0.56 * math.sin(a1))
                cyl(BLACK, p0, p1, 0.03, 6, caps=False)
    # ---- the door: two leaves folded open, standing out at the opening's ends; a step
    # (the two leaves are door_open.mesh / door_shut.mesh: the game shows one of them)
    rbox(STEEL, (HX - 0.55, DOOR0 + 0.05, 0.34), (HX, DOOR1 - 0.05, 0.40), 0.015)              # the entrance step
    rbox(YELLOW, (HX - 0.06, DOOR0 + 0.05, 0.40), (HX, DOOR1 - 0.05, 0.415), 0.004)
    # ---- inside: the floor (stepped down at the door), the ceiling, the lamps
    box(FLOORM, (-HX + t, Y0 + t, FL - 0.05), (HX - t, DOOR0, FL)); box(FLOORM, (-HX + t, DOOR0, FL - 0.05), (HX - 0.55, Y1 - t, FL)); box(FLOORM, (HX - 0.55, DOOR1, FL - 0.05), (HX - t, Y1 - t, FL))
    box(WHITE, (-HX + t, Y0 + t, HEAD - 0.012), (HX - t, Y1 - 0.2, HEAD))
    for y in (-3.0, -1.2, 0.6, 2.4):
        box(LIGHT, (-0.25, y - 0.5, HEAD - 0.03), (0.25, y + 0.5, HEAD - 0.012))
    for sx in (-1, 1):                                                                        # rails along the ceiling, with hand loops
        cyl(CHROME, (sx * 0.28, Y0 + 0.3, 2.28), (sx * 0.28, DOOR0 + 0.2, 2.28), 0.016, 8)
        for y in (-3.2, -1.6, 0.0, 1.6): cyl(CHROME, (sx * 0.28, y, 2.28), (sx * 0.28, y, HEAD - 0.012), 0.012, 6, caps=False)
        for y in (-2.6, -1.8, -1.0, -0.2, 0.6, 1.4):
            cyl(BLACK, (sx * 0.28, y, 2.27), (sx * 0.28, y, 2.10), 0.008, 5, caps=False); cyl(YELLOW, (sx * 0.28 - 0.05, y, 2.08), (sx * 0.28 + 0.05, y, 2.08), 0.012, 6)
    cyl(CHROME, (HX - 0.6, DOOR0 + 0.02, FL), (HX - 0.6, DOOR0 + 0.02, HEAD - 0.012), 0.018, 8)   # a pole by the door
    cyl(YELLOW, (HX - 0.6, DOOR1 - 0.02, FL), (HX - 0.6, DOOR1 - 0.02, 2.0), 0.018, 8)
    # ---- the seats: six rows of 2 + 2 (npc.cpp kBusSeat: rows at y 2.2 .. -1.8, x +-0.40 / +-0.85)
    for row in range(6):
        y = 2.2 - 0.8 * row
        for x in (-0.85, -0.40, 0.40, 0.85):
            if x > 0 and DOOR0 - 0.45 < y < DOOR1 + 0.1: continue                              # (the door's place)
            rbox(SEAT, (x - 0.21, y - 0.20, FL + 0.36), (x + 0.21, y + 0.22, FL + 0.44), 0.03)          # the cushion
            rbox(SEAT, (x - 0.21, y - 0.27, FL + 0.40), (x + 0.21, y - 0.19, FL + 1.02), 0.03)          # the back
            rbox(BLACK, (x - 0.19, y - 0.285, FL + 0.50), (x + 0.19, y - 0.268, FL + 0.98), 0.01)       # its shell
            cyl(STEEL, (x, y, FL), (x, y, FL + 0.36), 0.03, 8)
            cyl(YELLOW, (x - 0.15, y - 0.25, FL + 1.04), (x + 0.15, y - 0.25, FL + 1.04), 0.014, 6)     # the grab handle
    # ---- the driver's place (front left): a seat, the wheel on its column, a dash, a screen behind him
    dx, dy = -0.62, 3.15
    rbox(BLACK, (dx - 0.24, dy - 0.24, FL + 0.38), (dx + 0.24, dy + 0.24, FL + 0.48), 0.03); rbox(BLACK, (dx - 0.24, dy - 0.32, FL + 0.44), (dx + 0.24, dy - 0.22, FL + 1.15), 0.03)
    cyl(STEEL, (dx, dy, FL), (dx, dy, FL + 0.38), 0.05, 8)
    rbox(BLACK, (-HX + t, Y1 - 0.62, FL + 0.55), (HX - 0.6, Y1 - 0.2, FL + 0.80), 0.04)                 # the dash
    cyl(BLACK, (dx, Y1 - 0.42, FL + 0.78), (dx, dy + 0.42, FL + 0.98), 0.025, 8)
    wc, wn = Vector((dx, dy + 0.42, FL + 0.98)), Vector((0.0, -0.6, 0.8)).normalized()
    wu = wn.cross(Vector((1, 0, 0))).normalized(); wv = Vector((1, 0, 0))
    for k in range(18):
        a0, a1 = TAU * k / 18, TAU * (k + 1) / 18
        cyl(BLACK, wc + (wv * math.cos(a0) + wu * math.sin(a0)) * 0.21, wc + (wv * math.cos(a1) + wu * math.sin(a1)) * 0.21, 0.016, 6, caps=False)
    for a in (0.0, 2.1, 4.2): cyl(BLACK, wc, wc + (wv * math.cos(a) + wu * math.sin(a)) * 0.21, 0.012, 5, caps=False)
    quad2(GLASS, (-HX + t, dy - 0.45, FL + 0.9), (dx + 0.45, dy - 0.45, FL + 0.9), (dx + 0.45, dy - 0.45, 2.3), (-HX + t, dy - 0.45, 2.3))
    box('g_lcd', (-0.2, Y1 - 0.5, FL + 0.80), (0.15, Y1 - 0.30, FL + 0.82))


# ============================================================ the stop
def stop():
    # origin: the middle of the kerb edge; the road toward -Y, the shelter behind (+Y); along X
    box(PAVER, (-4.5, 0.0, -0.4), (4.5, 3.4, 0.14))                                           # the paved strip
    box('g_kerb', (-4.5, -0.16, -0.4), (4.5, 0.0, 0.16))
    box(YELLOW, (-4.5, 0.0, 0.14), (4.5, 0.12, 0.145))
    # the shelter: four posts, a glass back and ends, a roof that reaches forward
    sx0, sx1, sy0, sy1, sh = -2.0, 2.0, 1.5, 2.9, 2.45
    for (x, y) in ((sx0, sy1), (sx1, sy1), (sx0, sy0), (sx1, sy0)):
        rbox(BLACK, (x - 0.04, y - 0.04, 0.14), (x + 0.04, y + 0.04, sh), 0.012)
    quad2(GLASS, (sx0 + 0.05, sy1, 0.34), (sx1 - 0.05, sy1, 0.34), (sx1 - 0.05, sy1, sh - 0.1), (sx0 + 0.05, sy1, sh - 0.1))
    for x in (sx0, sx1): quad2(GLASS, (x, sy0 + 0.35, 0.34), (x, sy1 - 0.05, 0.34), (x, sy1 - 0.05, sh - 0.1), (x, sy0 + 0.35, sh - 0.1))
    for x in (-0.67, 0.67): rbox(BLACK, (x - 0.02, sy1 - 0.02, 0.14), (x + 0.02, sy1 + 0.02, sh), 0.008)
    rbox(BLACK, (sx0 - 0.25, sy0 - 0.7, sh), (sx1 + 0.25, sy1 + 0.2, sh + 0.10), 0.03)
    box(WHITE, (sx0 - 0.2, sy0 - 0.65, sh - 0.012), (sx1 + 0.2, sy1 + 0.15, sh))
    box(LIGHT, (-1.2, sy0 + 0.3, sh - 0.03), (1.2, sy0 + 0.5, sh - 0.012))
    # the bench: timber slats on two steel legs, a back rail
    for k in range(4): rbox(WOOD, (-1.5, sy1 - 0.62 + 0.11 * k, 0.58), (1.5, sy1 - 0.53 + 0.11 * k, 0.61), 0.008)
    for x in (-1.2, 1.2): rbox(STEEL, (x - 0.03, sy1 - 0.6, 0.14), (x + 0.03, sy1 - 0.2, 0.58), 0.01)
    rbox(WOOD, (-1.5, sy1 - 0.14, 0.85), (1.5, sy1 - 0.11, 0.97), 0.008)
    # a lit panel on the east end (a map), a bin, the sign post at the kerb
    rbox(BLACK, (sx1 - 0.06, sy0 + 0.4, 0.5), (sx1 + 0.02, sy1 - 0.1, 2.1), 0.015); box('g_lcd', (sx1 - 0.065, sy0 + 0.5, 0.6), (sx1 - 0.06, sy1 - 0.2, 2.0))
    cyl(STEEL, (-2.9, 2.2, 0.14), (-2.9, 2.2, 0.95), 0.2, 14); cyl(BLACK, (-2.9, 2.2, 0.95), (-2.9, 2.2, 1.0), 0.22, 14)
    cyl(STEEL, (3.2, 0.55, 0.14), (3.2, 0.55, 2.9), 0.04, 10)
    rbox(BLUE, (3.2 - 0.32, 0.52, 2.35), (3.2 + 0.32, 0.58, 2.95), 0.02)
    box(WHITE, (3.2 - 0.2, 0.515, 2.5), (3.2 + 0.2, 0.52, 2.8)); box(BLUE, (3.2 - 0.12, 0.51, 2.56), (3.2 + 0.12, 0.515, 2.74))
    box(WHITE, (3.2 - 0.25, 0.52, 1.5), (3.2 + 0.25, 0.58, 2.2)); box(BLACK, (3.2 - 0.2, 0.515, 1.55), (3.2 + 0.2, 0.52, 2.15))     # the timetable


def write(name):
    with open(os.path.join(OUT, name), 'w') as f:
        for g, v in G.items():
            f.write('mesh %s %d\n' % (g, len(v) // 3))
            for p, n, uv in v:
                f.write('%.4f %.4f %.4f %.3f %.3f %.3f %.4f %.4f\n' % (p.x, p.z, -p.y, n.x, n.z, -n.y, uv[0], uv[1]))
    return sum(len(v) for v in G.values()) // 3


def wheel():
    """One wheel at the origin, its axle along X, the outer face toward +X: tyre with a tread of
    blocks, a steel rim with holes' shadows, a hub with nuts."""
    cyl(BLACK, (-0.14, 0, 0), (0.14, 0, 0), 0.47, 26)
    for k in range(20):                                   # the tread: blocks standing 8 mm proud
        a = TAU * k / 20
        c, s = math.cos(a), math.sin(a)
        for xo in (-0.09, 0.03):
            p = Vector((xo, 0.474 * c, 0.474 * s))
            quad(BLACK, p + Vector((0, -0.05 * s, 0.05 * c)), p + Vector((0.06, -0.05 * s, 0.05 * c)), p + Vector((0.06, 0.05 * s, -0.05 * c)), p + Vector((0, 0.05 * s, -0.05 * c)))
    cyl(STEEL, (0.10, 0, 0), (0.145, 0, 0), 0.28, 22)
    cyl(BLACK, (0.146, 0, 0), (0.148, 0, 0), 0.20, 18)
    cyl(STEEL, (0.10, 0, 0), (0.165, 0, 0), 0.13, 16)
    cyl(CHROME, (0.16, 0, 0), (0.18, 0, 0), 0.06, 12)
    for k in range(8):
        a = TAU * k / 8
        cyl(CHROME, (0.165, 0.10 * math.cos(a), 0.10 * math.sin(a)), (0.178, 0.10 * math.cos(a), 0.10 * math.sin(a)), 0.014, 6)
        cyl(BLACK, (0.146, 0.215 * math.cos(a + 0.39), 0.215 * math.sin(a + 0.39)), (0.1475, 0.215 * math.cos(a + 0.39), 0.215 * math.sin(a + 0.39)), 0.04, 8)


def door(open_):
    if open_:       # folded out, standing at the opening's two ends
        for y in (DOOR0 + 0.03, DOOR1 - 0.03):
            rbox(BLACK, (HX - 0.05, y - 0.025, FL - 0.2), (HX + 0.55, y + 0.025, HEAD - 0.05), 0.012)
            quad2(GLASS, (HX + 0.02, y, FL + 0.5), (HX + 0.50, y, FL + 0.5), (HX + 0.50, y, HEAD - 0.15), (HX + 0.02, y, HEAD - 0.15))
    else:           # shut: two leaves side by side in the opening, a rubber joint between
        mid = 0.5 * (DOOR0 + DOOR1)
        for (a, b) in ((DOOR0 + 0.02, mid - 0.01), (mid + 0.01, DOOR1 - 0.02)):
            rbox(BLACK, (HX - 0.05, a, FL - 0.2), (HX - 0.01, b, FL + 0.48), 0.012)
            rbox(BLACK, (HX - 0.05, a, HEAD - 0.17), (HX - 0.01, b, HEAD - 0.05), 0.012)
            for y in (a, b - 0.04): rbox(BLACK, (HX - 0.05, y, FL + 0.48), (HX - 0.01, y + 0.04, HEAD - 0.17), 0.01)
            quad2(GLASS, (HX - 0.03, a + 0.04, FL + 0.48), (HX - 0.03, b - 0.04, FL + 0.48), (HX - 0.03, b - 0.04, HEAD - 0.17), (HX - 0.03, a + 0.04, HEAD - 0.17))
            cyl(YELLOW, (HX - 0.07, 0.5 * (a + b), FL + 0.5), (HX - 0.07, 0.5 * (a + b), FL + 1.3), 0.014, 6)


wheel(); tw = write('wheel.mesh'); G.clear()
door(True); write('door_open.mesh'); G.clear()
door(False); write('door_shut.mesh'); G.clear()
bus()
tb = write('bus.mesh')
col = bpy.data.collections.new('bus'); bpy.context.scene.collection.children.link(col)
for g, v in G.items():
    me = bpy.data.meshes.new('bus_' + g)
    me.from_pydata([tuple(p) for p, _, _ in v], [], [(i, i + 1, i + 2) for i in range(0, len(v), 3)]); me.update()
    col.objects.link(bpy.data.objects.new('bus_' + g, me))
bpy.ops.wm.save_as_mainfile(filepath=os.path.join(OUT, 'bus.blend'))
G.clear()
stop()
ts = write('stop.mesh')
print('BUS', tb, 'triangles; STOP', ts, 'triangles')
