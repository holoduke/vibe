# Builds the highway service station - fuel forecourt, food mart and diner - in Blender and
# exports it for the game:
#   blender -b --python tools/gasstation/make_gasstation.py
# Output (assets/gasstation/):
#   gasstation.mesh   everything, one block per material ("mesh <name> <triangles>", then
#                     position, normal, uv in metres per vertex - the format of tools/office).
#   gasstation.col    what the player bumps into ("box"), where its lights hang ("light"),
#                     what is roofed ("shelter x0 z0 x1 z1 top") and where no grass grows
#                     ("nograss x0 z0 x1 z1") - game space, from the same origin.
#   gasstation.blend  the same geometry as Blender objects, to look at.
#
# The site (54 x 72 m, level, beside the coast highway which runs along its east side):
#   * east half: an asphalt forecourt under a steel canopy on four columns, two pump islands
#     with two dispensers each, a sloped apron out to the road, a price pylon at the corner;
#   * west half: one long flat-roofed building - brick piers, ribbed cladding, a red fascia -
#     with a food mart (shelves, fridges, counter, coffee bar) in its south part and a diner
#     (booths at the windows, counter with stools, kitchen behind a pass) in its north part;
#   * round it: parking bays, an air and water post, vacuum, ice and propane, picnic terrace,
#     a bin store, light masts, roof plant and a rooftop sign.
#
# Blender space: X east (to the road), Y north, Z up. Game space: x = X, y = Z, z = -Y.
# Origin: the middle of the plot, at the level of the terrace it stands on.
import bpy, bmesh, math, os, random
import sys; sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'mesh'))
from mesh_parts import MeshParts      # (a model over 40 MB of text is written in parts: tools/mesh/mesh_parts.py)
from mathutils import Vector

bpy.ops.wm.read_factory_settings(use_empty=True)
OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), 'assets', 'gasstation')
PKG = os.path.join(os.path.dirname(OUT), 'places', 'service_station')      # (the model and its sidecar are the place package service_station since 2026-12-10)
os.makedirs(OUT, exist_ok=True)
TAU = 2.0 * math.pi

G = {}          # material -> [(p, n, uv)] three per triangle
COL = []        # (lo, hi) boxes the player collides with
LIGHTS = []     # points
SHELTERS = []   # (x0, y0, x1, y1, top) in Blender space
NOGRASS = []    # (x0, y0, x1, y1)
PADS = []       # (x0, y0, x1, y1, h at x0, h at x1): paved ground a car drives on
PLANTERS = []   # (x0, y0, x1, y1, soil z, inside, style): beds the game plants (src/engine/garden.h)
# What the people and cars that live here go by (gasstation.nav; the NPC engine, src/npc):
SEATS = []      # (kind, x, y, z of the seat's top, facing x, facing y)
NODES = []      # (name, x, y, z): where a walker can stand
LINKS = []      # (name a, name b): he can walk straight from one to the other
SPOTS = []      # (kind, x, y, z, facing x, facing y): a place to stand and do something
BAYS = []       # (x, y, z, facing x, facing y): a parked car's place
STOPS = []      # (name, x, y, z, facing x, facing y): where a car stops at a pump
PATHS = []      # (name, [(x, y, z)]): a car's way, in order
RNG = random.Random(11)


# ------------------------------------------------------------------ geometry helpers
UVC = [None]      # a centre the uv is measured from (g_brushed_c: turned metal - the brush circles round it)


def planar_uv(p, n):
    if UVC[0] is not None: p = p - UVC[0]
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


def quad(g, a, b, c, d):
    tri(g, a, b, c); tri(g, a, c, d)


def quad2(g, a, b, c, d):
    quad(g, a, b, c, d); quad(g, d, c, b, a)


STRUCT = {'g_brick', 'g_clad', 'g_glass', 'g_wall', 'g_ceiling', 'g_asphalt', 'g_paver', 'g_kerb', 'g_conc', 'g_line', 'g_roof',
          'g_checker', 'g_subway', 'g_light', 'g_lamp', 'g_lamp_can', 'g_light_c', 'g_lcd', 'g_poster', 'g_neon_r', 'g_neon_w', 'g_neon_b', 'g_neon_g', 'g_neon_y',
          'o_concrete', 'g_soil'}


def rbox(g, lo, hi, r):
    """A box with its edges and corners rounded off (2026-11-29: everything that is a thing -
    a pump, a machine, a cabinet, a seat - was a box with knife edges, which is what made it
    read as made of cardboard). The six faces are set in by r; the strips along the edges and
    the corner pieces carry the normals of the faces they join, so the light rolls round them."""
    x0, y0, z0 = lo; x1, y1, z1 = hi
    C = Vector(((x0 + x1) * 0.5, (y0 + y1) * 0.5, (z0 + z1) * 0.5))
    def out(a, b, c, n):
        a, b, c = Vector(a), Vector(b), Vector(c)
        if (b - a).cross(c - a).dot((a + b + c) / 3.0 - C) < 0.0: b, c = c, b; n = (n[0], n[2], n[1])
        tri(g, a, b, c, n)
    X = (x0, x1); Y = (y0, y1); Z = (z0, z1)
    def P(ax, i, j, k):
        """The corner (i, j, k)'s point on the face across axis ax."""
        sx, sy, sz = (-1.0, 1.0)[i], (-1.0, 1.0)[j], (-1.0, 1.0)[k]
        return (X[i] - (sx * r if ax != 0 else 0.0), Y[j] - (sy * r if ax != 1 else 0.0), Z[k] - (sz * r if ax != 2 else 0.0))
    def Nn(ax, i, j, k): return ((-1.0, 1.0)[i] if ax == 0 else 0.0, (-1.0, 1.0)[j] if ax == 1 else 0.0, (-1.0, 1.0)[k] if ax == 2 else 0.0)
    # faces
    for i in (0, 1):
        n = Nn(0, i, 0, 0); a, b, c, d = P(0, i, 0, 0), P(0, i, 1, 0), P(0, i, 1, 1), P(0, i, 0, 1); out(a, b, c, (n, n, n)); out(a, c, d, (n, n, n))
    for j in (0, 1):
        n = Nn(1, 0, j, 0); a, b, c, d = P(1, 0, j, 0), P(1, 1, j, 0), P(1, 1, j, 1), P(1, 0, j, 1); out(a, b, c, (n, n, n)); out(a, c, d, (n, n, n))
    for k in (0, 1):
        n = Nn(2, 0, 0, k); a, b, c, d = P(2, 0, 0, k), P(2, 1, 0, k), P(2, 1, 1, k), P(2, 0, 1, k); out(a, b, c, (n, n, n)); out(a, c, d, (n, n, n))
    # edges: along z (between an x face and a y face), along y, along x
    for i in (0, 1):
        for j in (0, 1):
            a, b, c, d = P(0, i, j, 0), P(1, i, j, 0), P(1, i, j, 1), P(0, i, j, 1); n0, n1 = Nn(0, i, j, 0), Nn(1, i, j, 0)
            out(a, b, c, (n0, n1, n1)); out(a, c, d, (n0, n1, n0))
    for i in (0, 1):
        for k in (0, 1):
            a, b, c, d = P(0, i, 0, k), P(2, i, 0, k), P(2, i, 1, k), P(0, i, 1, k); n0, n1 = Nn(0, i, 0, k), Nn(2, i, 0, k)
            out(a, b, c, (n0, n1, n1)); out(a, c, d, (n0, n1, n0))
    for j in (0, 1):
        for k in (0, 1):
            a, b, c, d = P(1, 0, j, k), P(2, 0, j, k), P(2, 1, j, k), P(1, 1, j, k); n0, n1 = Nn(1, 0, j, k), Nn(2, 0, j, k)
            out(a, b, c, (n0, n1, n1)); out(a, c, d, (n0, n1, n0))
    # corners
    for i in (0, 1):
        for j in (0, 1):
            for k in (0, 1):
                out(P(0, i, j, k), P(1, i, j, k), P(2, i, j, k), (Nn(0, i, j, k), Nn(1, i, j, k), Nn(2, i, j, k)))


def box(g, lo, hi, col=False):
    x0, y0, z0 = lo; x1, y1, z1 = hi
    if x1 < x0: x0, x1 = x1, x0
    if y1 < y0: y0, y1 = y1, y0
    if z1 < z0: z0, z1 = z1, z0
    if col: COL.append(((x0, y0, z0), (x1, y1, z1)))
    dmin, dmax = min(x1 - x0, y1 - y0, z1 - z0), max(x1 - x0, y1 - y0, z1 - z0)
    if g not in STRUCT and dmin >= 0.014 and dmax <= 3.2:
        rbox(g, (x0, y0, z0), (x1, y1, z1), min(max(0.10 * dmin, 0.004), 0.018))
        return
    quad(g, (x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1))
    quad(g, (x0, y1, z0), (x1, y1, z0), (x1, y0, z0), (x0, y0, z0))
    quad(g, (x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1))
    quad(g, (x1, y1, z0), (x0, y1, z0), (x0, y1, z1), (x1, y1, z1))
    quad(g, (x1, y0, z0), (x1, y1, z0), (x1, y1, z1), (x1, y0, z1))
    quad(g, (x0, y1, z0), (x0, y0, z0), (x0, y0, z1), (x0, y1, z1))


def rrect(hx, hy, r):
    """A ring of eight points: a rectangle hx x hy (half sizes) with its corners cut by r - under
    the subdivision it becomes a rectangle with round corners."""
    return [(hx - r, -hy), (hx, -hy + r), (hx, hy - r), (hx - r, hy), (-hx + r, hy), (-hx, hy - r), (-hx, -hy + r), (-hx + r, -hy)]


def circ(r, n=8, ry=None):
    ry = r if ry is None else ry
    return [(r * math.cos(TAU * k / n), ry * math.sin(TAU * k / n)) for k in range(n)]


SC_LEVEL = [1]      # how many times the cage is subdivided: 1 for the many small things, 2 for the few large ones


def sculpt(g, rings, at=(0.0, 0.0), yaw=0.0, level=None, cap=True):
    """A SCULPTED solid (2026-11-29): a cage of rings - (z, [(x, y) ...]), all with the same
    number of points, bottom to top - is made into a Blender mesh, given a Subdivision Surface
    modifier, and what Blender makes of it (the evaluated mesh, with its own smooth normals) is
    what goes into the model. Rings close together keep an edge crisp; rings far apart let the
    surface swell. Local x, y are turned by `yaw` and moved to `at`."""
    bm = bmesh.new()
    vs = [[bm.verts.new((p[0], p[1], z)) for p in pts] for (z, pts) in rings]
    n = len(vs[0])
    for a, b in zip(vs[:-1], vs[1:]):
        for k in range(n):
            bm.faces.new((a[k], a[(k + 1) % n], b[(k + 1) % n], b[k]))
    if cap:
        bm.faces.new(tuple(reversed(vs[0]))); bm.faces.new(tuple(vs[-1]))
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces[:])
    me = bpy.data.meshes.new('sc')
    bm.to_mesh(me); bm.free()
    for p in me.polygons: p.use_smooth = True
    ob = bpy.data.objects.new('sc', me)
    bpy.context.scene.collection.objects.link(ob)
    level = SC_LEVEL[0] if level is None else level
    md = ob.modifiers.new('sub', 'SUBSURF'); md.levels = level; md.render_levels = level
    dg = bpy.context.evaluated_depsgraph_get()
    ev = ob.evaluated_get(dg)
    em = ev.to_mesh()
    em.calc_loop_triangles()
    c, s = math.cos(yaw), math.sin(yaw)
    def W(v): return (at[0] + v.x * c - v.y * s, at[1] + v.x * s + v.y * c, v.z)
    def N(v): return (v.x * c - v.y * s, v.x * s + v.y * c, v.z)
    V = em.vertices
    for t in em.loop_triangles:
        i0, i1, i2 = t.vertices
        tri(g, W(V[i0].co), W(V[i1].co), W(V[i2].co), (N(V[i0].normal), N(V[i1].normal), N(V[i2].normal)))
    ev.to_mesh_clear()
    bpy.data.objects.remove(ob); bpy.data.meshes.remove(me)


def collide(lo, hi):
    COL.append((tuple(min(a, b) for a, b in zip(lo, hi)), tuple(max(a, b) for a, b in zip(lo, hi))))


def cyl(g, p0, p1, r, seg=12, caps=True, r1=None):
    p0, p1 = Vector(p0), Vector(p1)
    if r1 is None: r1 = r
    UVC[0] = p0.copy() if g == 'g_brushed_c' else None
    ax = (p1 - p0).normalized()
    u = ax.cross(Vector((0, 0, 1)))
    if u.length < 1e-4: u = ax.cross(Vector((1, 0, 0)))
    u.normalize(); v = ax.cross(u)
    ring = [(u * math.cos(TAU * i / seg) + v * math.sin(TAU * i / seg)) for i in range(seg)]
    for i in range(seg):
        a, b = ring[i], ring[(i + 1) % seg]
        tri(g, p0 + a * r, p0 + b * r, p1 + b * r1, (a, b, b)); tri(g, p0 + a * r, p1 + b * r1, p1 + a * r1, (a, b, a))
        if caps:
            tri(g, p0, p0 + b * r, p0 + a * r); tri(g, p1, p1 + a * r1, p1 + b * r1)
    UVC[0] = None


def ball(g, c, r, sx=1.0, sz=1.0, seg=10, rings=6):
    c = Vector(c)
    def P(i, j):
        th = math.pi * j / rings; ph = TAU * i / seg
        return Vector((r * sx * math.sin(th) * math.cos(ph), r * sx * math.sin(th) * math.sin(ph), r * sz * math.cos(th)))
    for j in range(rings):
        for i in range(seg):
            a, b, c2, d = P(i, j), P(i + 1, j), P(i + 1, j + 1), P(i, j + 1)
            tri(g, c + a, c + d, c + c2, (a, d, c2)); tri(g, c + a, c + c2, c + b, (a, c2, b))


DOORS = []
def put_door(design, kind, flags, hinge, yaw, width, height, travel, secs, after, paint, frame=0):
    """A door of the world's (src/npc/door.h; the leaves: tools/doors/make_doors.py): the foot of its hinge edge, the
    way the shut leaf runs (degrees from +X, counter-clockwise), how it opens. Written to station.doors."""
    DOORS.append('door %s %s %d %.3f %.3f %.3f %.2f %.3f %.3f %.3f %.2f %.1f %s %d' % (design, kind, flags, hinge[0], hinge[1], hinge[2], yaw, width, height, travel, secs, after, paint, frame))


def obox(g, x, y, ang, lo, hi):
    """A box turned by `ang` about the vertical through (x, y); lo / hi in its own frame."""
    c, s = math.cos(ang), math.sin(ang)
    def W(px, py, pz): return (x + px * c - py * s, y + px * s + py * c, pz)
    x0, y0, z0 = [min(a, b) for a, b in zip(lo, hi)]; x1, y1, z1 = [max(a, b) for a, b in zip(lo, hi)]
    p = [W(x0, y0, z0), W(x1, y0, z0), W(x1, y1, z0), W(x0, y1, z0), W(x0, y0, z1), W(x1, y0, z1), W(x1, y1, z1), W(x0, y1, z1)]
    quad(g, p[4], p[5], p[6], p[7]); quad(g, p[3], p[2], p[1], p[0]); quad(g, p[0], p[1], p[5], p[4])
    quad(g, p[2], p[3], p[7], p[6]); quad(g, p[1], p[2], p[6], p[5]); quad(g, p[3], p[0], p[4], p[7])


def tube(g, pts, r, seg=6):
    """A hose or pipe through the points."""
    for a, b in zip(pts[:-1], pts[1:]):
        cyl(g, a, b, r, seg, caps=False)
    for p in pts[1:-1]: ball(g, p, r, seg=seg, rings=3)


def text(g, body, size, pos, face, depth=0.03, align='CENTER', squeeze=1.0):
    """Raised letters (Blender's own font) on an upright plane. `face`: the way the letters
    look - 'E', 'W', 'N', 'S' - or 'U' for letters lying on the ground, read from the south.
    pos: the middle of the baseline (CENTER) or its left end (LEFT)."""
    try:
        cu = bpy.data.curves.new('t', 'FONT')
        cu.body = body; cu.size = size; cu.extrude = depth; cu.align_x = align
        ob = bpy.data.objects.new('t', cu)
        bpy.context.scene.collection.objects.link(ob)
        dg = bpy.context.evaluated_depsgraph_get()
        me = bpy.data.meshes.new_from_object(ob.evaluated_get(dg))
        me.calc_loop_triangles()
        ox, oy, oz = pos
        def W(q):
            a, u, d = q.x * squeeze, q.y, q.z          # along the line, up, out of the plane
            if face == 'E': return (ox + d, oy + a, oz + u)
            if face == 'W': return (ox - d, oy - a, oz + u)
            if face == 'S': return (ox + a, oy - d, oz + u)
            if face == 'N': return (ox - a, oy + d, oz + u)
            return (ox + a, oy + u, oz + d)
        for t in me.loop_triangles:
            tri(g, *[W(me.vertices[i].co) for i in t.vertices])
        bpy.data.objects.remove(ob)
    except Exception as e:
        print('TEXT "%s": skipped (%s)' % (body, e))


# ------------------------------------------------------------------ the measures
ASPH = 0.06               # top of the asphalt over the terrace
WALK = 0.20               # top of the pavers and of the building's floor slab
FL = 0.22                 # finished floor inside
PX0, PX1, PY0, PY1 = -28.0, 26.0, -36.0, 36.0        # the plot
BX0, BX1, BY0, BY1 = -26.0, -8.0, -22.0, 22.0        # the building
PARTY = -2.0              # the wall between the food mart (south) and the diner (north)
HEAD = 3.2                # top of the glazing
CEIL = 3.5
ROOF = 4.6                # top of the roof deck
PARA = 5.2                # top of the parapet
CAN_X0, CAN_X1, CAN_Y0, CAN_Y1 = 3.0, 23.0, -13.0, 13.0
CAN_Z0, CAN_Z1 = 5.3, 6.25
ISL_X = (9.0, 17.0)       # the two pump islands (they run north-south)
# The highway, in the plot's own coordinates (the engine logs it: VIBE_LOG_LOOK). Its centre
# line runs 6 degrees off the plot's long axis; it climbs to the north.
def road_x(y): return 42.7 - 0.104 * y            # the centre line
def road_h(y): return 0.0879 * y                  # its height over the terrace
ROAD_PAVED, ROAD_VERGE = 5.5, 8.0                 # engine/highway.h kPaved, kVerge
WALL_DEEP = -45.0                                 # the retaining wall's foot: below the river's bed at the plot's south-west (9 m left it open underneath)
EDGE = 0.6                                        # the ground starts to leave the terrace's level this far east of the plot (terrain.h kStationEdge)


def ground_east(x, y):
    """The landscape between the plot's east edge and the road, as the engine makes it
    (highway.cpp ground(), terrain_rm_noise_road.glsl rm_highway - keep in step): the road's
    shelf out to its verge, and from there a straight ramp down (or up) to the terrace."""
    d = (road_x(y) - x) * 0.9946
    fall = 0.02 * min(d, ROAD_PAVED) + 0.05 * min(max(d - ROAD_PAVED, 0.0), ROAD_VERGE - ROAD_PAVED)
    if d <= ROAD_VERGE: return road_h(y) - fall
    a, b = x - (PX1 + EDGE), d - ROAD_VERGE
    if a <= 0.0: return 0.0
    k = a / (a + b); k = k * k * (3.0 - 2.0 * k)
    return (road_h(y) - fall) * k

BRICK, CLAD, GLASS, STEEL, METAL = 'g_brick', 'g_clad', 'g_glass', 'g_steel', 'g_metal'
WHITE, BLACK, RED, YELLOW = 'g_white', 'g_black', 'g_red', 'g_yellow'
WALL, CEILM, LIGHT = 'g_wall', 'g_ceiling', 'g_light'
PRODUCTS = ['g_p_red', 'g_p_yellow', 'g_p_blue', 'g_p_green', 'g_p_orange', 'g_white', 'g_p_purple']


# ------------------------------------------------------------------ small things, used many times
def bollard(x, y, z=ASPH, h=1.0, g=YELLOW):
    sculpt(g, [(z, circ(0.095)), (z + 0.02, circ(0.095)), (z + 0.06, circ(0.085)), (z + h * 0.6, circ(0.085)), (z + h - 0.06, circ(0.085)),
               (z + h, circ(0.07)), (z + h + 0.045, circ(0.03))], at=(x, y))
    sculpt(BLACK, [(z + h * 0.62, circ(0.089)), (z + h * 0.63, circ(0.091)), (z + h * 0.71, circ(0.091)), (z + h * 0.72, circ(0.089))], at=(x, y), cap=False)
    collide((x - 0.09, y - 0.09, z), (x + 0.09, y + 0.09, z + h))


def bin_(x, y, z=ASPH):
    """A litter bin: a barrel that swells a little, a rolled rim, a domed lid with its opening."""
    sculpt(STEEL, [(z, circ(0.23)), (z + 0.015, circ(0.25)), (z + 0.06, circ(0.262)), (z + 0.45, circ(0.278)), (z + 0.80, circ(0.268)),
                   (z + 0.84, circ(0.272)), (z + 0.86, circ(0.262))], at=(x, y))
    sculpt('g_p_green', [(z + 0.30, circ(0.276)), (z + 0.31, circ(0.281)), (z + 0.49, circ(0.282)), (z + 0.50, circ(0.277))], at=(x, y), cap=False)
    UVC[0] = Vector((x, y, 0.0))
    sculpt('g_brushed_c', [(z + 0.86, circ(0.285)), (z + 0.875, circ(0.292)), (z + 0.90, circ(0.288)), (z + 0.95, circ(0.22)), (z + 0.975, circ(0.12)), (z + 0.98, circ(0.05))], at=(x, y))
    UVC[0] = None
    box(BLACK, (x - 0.12, y - 0.295, z + 0.885), (x + 0.12, y - 0.27, z + 0.945))
    collide((x - 0.28, y - 0.28, z), (x + 0.28, y + 0.28, z + 0.95))


def chair(x, y, face, z=FL, seat='g_seat'):
    """A diner chair: bent chrome legs, a padded seat that domes, a padded back that curves."""
    SEATS.append(('chair', x, y, z + 0.5, -math.sin(face), math.cos(face)))
    for (lx, ly) in ((-0.19, -0.19), (0.19, -0.19), (-0.19, 0.19), (0.19, 0.19)):
        px, py = x + lx * math.cos(face) - ly * math.sin(face), y + lx * math.sin(face) + ly * math.cos(face)
        qx, qy = x + lx * 0.86 * math.cos(face) - ly * 0.86 * math.sin(face), y + lx * 0.86 * math.sin(face) + ly * 0.86 * math.cos(face)
        cyl('g_chrome', (px, py, z), (qx, qy, z + 0.44), 0.012, 8, caps=False); ball(BLACK, (px, py, z + 0.008), 0.016, seg=8, rings=4)
    sculpt('g_chrome', [(z + 0.43, rrect(0.205, 0.205, 0.05)), (z + 0.445, rrect(0.21, 0.21, 0.05)), (z + 0.455, rrect(0.205, 0.205, 0.05))], at=(x, y), yaw=face)
    sculpt(seat, [(z + 0.45, rrect(0.20, 0.20, 0.06)), (z + 0.462, rrect(0.212, 0.212, 0.06)), (z + 0.495, rrect(0.212, 0.212, 0.06)),
                  (z + 0.515, rrect(0.19, 0.19, 0.07)), (z + 0.522, rrect(0.12, 0.12, 0.05))], at=(x, y), yaw=face)
    # the back: a cushion standing up, a little wider at the top, on two chrome stays
    c, s = math.cos(face), math.sin(face)
    for k, (zz, hw, th) in enumerate(((0.62, 0.17, 0.012), (0.64, 0.195, 0.022), (0.78, 0.205, 0.026), (0.90, 0.20, 0.022), (0.925, 0.17, 0.012))):
        pass
    sculpt(seat, [(z + 0.615, [(a, b - 0.215) for (a, b) in rrect(0.165, 0.010, 0.006)]), (z + 0.635, [(a, b - 0.215) for (a, b) in rrect(0.195, 0.024, 0.012)]),
                  (z + 0.78, [(a, b - 0.220) for (a, b) in rrect(0.205, 0.028, 0.014)]), (z + 0.905, [(a, b - 0.225) for (a, b) in rrect(0.198, 0.024, 0.012)]),
                  (z + 0.928, [(a, b - 0.226) for (a, b) in rrect(0.165, 0.010, 0.006)])], at=(x, y), yaw=face)
    for sx in (-0.17, 0.17):
        px, py = x + sx * c + 0.235 * s, y + sx * s - 0.235 * c
        cyl('g_chrome', (px, py, z + 0.44), (px + 0.012 * s, py - 0.012 * c, z + 0.88), 0.011, 8, caps=False)


def stool(x, y, z=FL, rest=None):
    # rest: (x, z) of the bar counter's near edge and top straight in front - the NPC engine's seat aim,
    # where the sitter's forearms rest (npc_world.cpp "AT THE BAR")
    SEATS.append(('stool', x, y, z + 0.78, -1.0, 0.0) + (((rest[0], y, rest[1]),) if rest else ()))
    # a turned chrome pedestal: a foot that flares, a column, a foot ring, a cup under the seat
    sculpt('g_chrome', [(z, circ(0.205)), (z + 0.012, circ(0.215)), (z + 0.03, circ(0.20)), (z + 0.055, circ(0.10)), (z + 0.09, circ(0.045)),
                        (z + 0.20, circ(0.036)), (z + 0.60, circ(0.036)), (z + 0.655, circ(0.06)), (z + 0.685, circ(0.17)), (z + 0.70, circ(0.186))], at=(x, y))
    for k in range(16):
        a0, a1 = TAU * k / 16, TAU * (k + 1) / 16
        cyl('g_chrome', (x + 0.165 * math.cos(a0), y + 0.165 * math.sin(a0), z + 0.24), (x + 0.165 * math.cos(a1), y + 0.165 * math.sin(a1), z + 0.24), 0.011, 6, caps=False)
    for k in range(3):
        a = TAU * k / 3 + 0.5
        cyl('g_chrome', (x + 0.03 * math.cos(a), y + 0.03 * math.sin(a), z + 0.235), (x + 0.165 * math.cos(a), y + 0.165 * math.sin(a), z + 0.24), 0.009, 6, caps=False)
    # the cushion: a band of piping, a dome, a button
    sculpt('g_chrome', [(z + 0.70, circ(0.192)), (z + 0.705, circ(0.197)), (z + 0.715, circ(0.197)), (z + 0.72, circ(0.192))], at=(x, y), cap=False)
    sculpt('g_seat', [(z + 0.715, circ(0.185)), (z + 0.725, circ(0.196)), (z + 0.76, circ(0.196)), (z + 0.785, circ(0.17)), (z + 0.798, circ(0.10)), (z + 0.80, circ(0.03))], at=(x, y))
    collide((x - 0.19, y - 0.19, z), (x + 0.19, y + 0.19, z + 0.78))


def planter_box(x0, y0, x1, y1, z, h=0.55, inside=False):
    """A concrete planter with a mulched top. Its plants are the game's (garden.h): the box is written to
    gasstation.col as a planter line and planted by the foliage generator's garden plants."""
    box('g_conc', (x0, y0, z), (x1, y1, z + h), col=True)
    box('g_soil', (x0 + 0.08, y0 + 0.08, z + h - 0.04), (x1 - 0.08, y1 - 0.08, z + h + 0.01))
    PLANTERS.append((x0 + 0.08, y0 + 0.08, x1 - 0.08, y1 - 0.08, z + h + 0.01, inside, 'mixed'))
    n = max(2, int((x1 - x0 + y1 - y0) / 0.5))
    for i in range(n):             # (the random numbers the old green balls took: everything after stays where it was)
        if (x1 - x0) <= (y1 - y0): RNG.random()
        if (y1 - y0) < (x1 - x0): RNG.random()
        RNG.uniform(0.26, 0.4)


def table_setting(x, y, z):
    """What stands on a diner table: ketchup, mustard, a napkin box, salt and pepper."""
    cyl('g_p_red', (x - 0.09, y, z), (x - 0.09, y, z + 0.16), 0.028, 8); cyl(WHITE, (x - 0.09, y, z + 0.16), (x - 0.09, y, z + 0.19), 0.014, 6)
    cyl('g_p_yellow', (x - 0.02, y + 0.03, z), (x - 0.02, y + 0.03, z + 0.15), 0.026, 8); cyl('g_p_yellow', (x - 0.02, y + 0.03, z + 0.15), (x - 0.02, y + 0.03, z + 0.19), 0.01, 6)
    box('g_chrome', (x + 0.04, y - 0.06, z), (x + 0.1, y + 0.06, z + 0.11)); box(WHITE, (x + 0.045, y - 0.05, z + 0.11), (x + 0.095, y + 0.05, z + 0.125))
    for dy in (-0.11, -0.16):
        cyl(GLASS, (x - 0.03, y + dy, z), (x - 0.03, y + dy, z + 0.07), 0.018, 6); cyl('g_chrome', (x - 0.03, y + dy, z + 0.07), (x - 0.03, y + dy, z + 0.085), 0.019, 6)


def plate(x, y, z, food=True):
    cyl(WHITE, (x, y, z), (x, y, z + 0.015), 0.13, 14)
    if food:
        k = RNG.randrange(3)
        if k == 0:
            cyl('g_bun', (x, y, z + 0.015), (x, y, z + 0.05), 0.06, 10); cyl('g_p_brown', (x, y, z + 0.05), (x, y, z + 0.068), 0.063, 10)
            cyl('g_p_green', (x, y, z + 0.068), (x, y, z + 0.076), 0.066, 10); ball('g_bun', (x, y, z + 0.085), 0.062, sz=0.6, seg=10, rings=4)
        elif k == 1:
            cyl('g_p_yellow', (x, y, z + 0.015), (x, y, z + 0.035), 0.085, 12); ball('g_p_yellow', (x + 0.02, y, z + 0.04), 0.022, seg=6, rings=3)
        else:
            for i in range(7):
                a = RNG.uniform(0, TAU); obox('g_p_yellow', x + RNG.uniform(-0.05, 0.05), y + RNG.uniform(-0.05, 0.05), a, (-0.035, -0.006, z + 0.015 + 0.006 * i), (0.035, 0.006, z + 0.027 + 0.006 * i))


def cup(x, y, z, g=WHITE):
    cyl(g, (x, y, z), (x, y, z + 0.09), 0.036, 8, r1=0.042)


def pendant(x, y, z, top=CEIL):
    cyl(BLACK, (x, y, z + 0.16), (x, y, top), 0.006, 4, caps=False)
    cyl(RED, (x, y, z + 0.02), (x, y, z + 0.2), 0.2, 14, caps=False, r1=0.05)
    ball(LIGHT, (x, y, z + 0.06), 0.07, seg=8, rings=4)


def ceiling_panel(x, y, z=CEIL, w=1.2, d=0.6):
    box(LIGHT, (x - w * 0.5, y - d * 0.5, z - 0.03), (x + w * 0.5, y + d * 0.5, z + 0.005))
    box(WHITE, (x - w * 0.5 - 0.03, y - d * 0.5 - 0.03, z - 0.02), (x + w * 0.5 + 0.03, y + d * 0.5 + 0.03, z + 0.004))


def wall(lo, hi, ext, inner=None, col=True):
    """A wall piece (its faces axis-aligned). `inner`: which side is a room ('W', 'E', 'N',
    'S') - that face gets the room's plaster as a thin lining; the rest is `ext`."""
    x0, y0, z0 = [min(a, b) for a, b in zip(lo, hi)]; x1, y1, z1 = [max(a, b) for a, b in zip(lo, hi)]
    box(ext, (x0, y0, z0), (x1, y1, z1), col)
    t = 0.012
    # (2026-11-29, the owner: "flashing textures ... on the backside of fuelstation": a lining ran to
    #  the building's outer corner, its 12 mm end in the plane of the wall round the corner - plaster
    #  and brick fought there. A lining now stops 2 cm short of the building's outline.)
    lx0, lx1 = max(x0, BX0 + 0.02), min(x1, BX1 - 0.02)
    ly0, ly1 = max(y0, BY0 + 0.02), min(y1, BY1 - 0.02)
    if inner == 'W': box(WALL, (x0 - t, ly0, z0), (x0, ly1, min(z1, CEIL)))
    if inner == 'E': box(WALL, (x1, ly0, z0), (x1 + t, ly1, min(z1, CEIL)))
    if inner == 'S': box(WALL, (lx0, y0 - t, z0), (lx1, y0, min(z1, CEIL)))
    if inner == 'N': box(WALL, (lx0, y1, z0), (lx1, y1 + t, min(z1, CEIL)))


def glazing_x(x, y0, y1, z0, z1, n, col=True):
    """A glazed front in the plane X = x from y0 to y1: one sheet and slim dark mullions."""
    quad2(GLASS, (x, y0, z0), (x, y1, z0), (x, y1, z1), (x, y0, z1))
    for i in range(n + 1):
        y = y0 + (y1 - y0) * i / n
        box(STEEL, (x - 0.05, y - 0.03, z0), (x + 0.05, y + 0.03, z1))
    for z in (z0, z1):
        box(STEEL, (x - 0.05, y0, z - 0.03), (x + 0.05, y1, z + 0.03))
    if col: collide((x - 0.06, y0, z0 - 0.3), (x + 0.06, y1, z1))


def glazing_y(y, x0, x1, z0, z1, n, col=True):
    quad2(GLASS, (x0, y, z0), (x1, y, z0), (x1, y, z1), (x0, y, z1))
    for i in range(n + 1):
        x = x0 + (x1 - x0) * i / n
        box(STEEL, (x - 0.03, y - 0.05, z0), (x + 0.03, y + 0.05, z1))
    for z in (z0, z1):
        box(STEEL, (x0, y - 0.05, z - 0.03), (x1, y + 0.05, z + 0.03))
    if col: collide((x0, y - 0.06, z0 - 0.3), (x1, y + 0.06, z1))


# ------------------------------------------------------------------ the ground
def ground():
    # asphalt forecourt and the pavers the building stands on (deep slabs: the terrace under
    # them is the landscape, level but not to the millimetre)
    box('g_asphalt', (-4.0, PY0, -1.2), (PX1, PY1, ASPH))
    box('g_paver', (PX0, PY0, -1.2), (-4.0, PY1, WALK))
    box('g_kerb', (-4.16, PY0, -0.2), (-3.98, PY1, WALK + 0.02))
    collide((PX0, PY0, -1.2), (PX1, PY1, -0.04))      # (under the ground: the level ground itself is walked on. With its top AT the ground its east face stopped a walker coming in from the road.)
    collide((PX0, PY0, -1.2), (-4.0, PY1, WALK))
    NOGRASS.append((PX0 - 1.5, PY0 - 1.5, PX1 + 1.5, PY1 + 1.5))
    # The terrace is level, but the river's bank cuts into it at the south-west and the road's
    # bank at the east: a concrete retaining wall goes down round the whole plot.
    for (a, b, top) in (((PX0 - 0.55, PY0 - 0.55), (PX1 + 0.55, PY0 - 0.18), WALK), ((PX0 - 0.55, PY1 + 0.18), (PX1 + 0.55, PY1 + 0.55), WALK),
                        ((PX0 - 0.55, PY0 - 0.55), (PX0 - 0.18, PY1 + 0.55), WALK), ((PX1 + 0.18, PY0 - 0.55), (PX1 + 0.55, -9.2), ASPH + 0.1), ((PX1 + 0.18, 9.2), (PX1 + 0.55, PY1 + 0.55), ASPH + 0.1)):
        box('o_concrete', (a[0], a[1], WALL_DEEP), (b[0], b[1], top - 0.02))
        collide((a[0], a[1], WALL_DEEP), (b[0], b[1], top - 0.02))
    PADS.append((-4.0, PY0, PX1, PY1, ASPH, ASPH)); PADS.append((PX0, PY0, -4.0, PY1, WALK, WALK))
    # a kerb round the asphalt, open at the apron
    for (a, b) in (((-4.0, PY0 - 0.18), (PX1 + 0.18, PY0)), ((-4.0, PY1), (PX1 + 0.18, PY1 + 0.18)),
                   ((PX1, PY0), (PX1 + 0.18, -9.0)), ((PX1, 9.0), (PX1 + 0.18, PY1))):
        box('g_kerb', (a[0], a[1], -0.6), (b[0], b[1], ASPH + 0.14), col=True)
    for (a, b) in (((PX0 - 0.18, PY0 - 0.18), (-4.0, PY0)), ((PX0 - 0.18, PY1), (-4.0, PY1 + 0.18)), ((PX0 - 0.18, PY0), (PX0, PY1))):
        box('g_kerb', (a[0], a[1], -0.6), (b[0], b[1], WALK + 0.02))
    # The way in and out: a flared mouth from the forecourt's edge to the road's asphalt. It lies
    # on the ground the engine makes between the two (ground_east), a hand above it, and runs
    # out to nothing on the road's own surface. White edge lines, a give-way line at the road,
    # kerbs round the two flares.
    NU, NV = 14, 12
    HALF0, HALF1 = 9.0, 14.0
    def mouth(u, v):
        half = HALF0 + (HALF1 - HALF0) * u * u
        y = v * half
        x = PX1 + u * (road_x(y) - ROAD_PAVED + 0.35 - PX1)
        # (a hand above the ground at the plot, more over the ramp where the road's real line and this
        #  script's straight one differ by centimetres, down to nearly nothing on the road itself)
        lift = 0.03 + 0.03 * (1.0 - max(0.0, min(1.0, (u - 0.8) / 0.2))) + 0.09 * math.sin(math.pi * min(u / 0.85, 1.0))
        return Vector((x, y, max(ground_east(x, y), ASPH - 0.02 if u < 0.05 else -99.0) + lift if u > 0.0 else ASPH))
    for i in range(NU):
        for j in range(NV):
            u0, u1 = i / NU, (i + 1) / NU; v0, v1 = -1.0 + 2.0 * j / NV, -1.0 + 2.0 * (j + 1) / NV
            quad('g_asphalt', mouth(u0, v0), mouth(u1, v0), mouth(u1, v1), mouth(u0, v1))
    up = Vector((0, 0, 1))
    for s in (-1.0, 1.0):
        for i in range(NU):
            u0, u1 = i / NU, (i + 1) / NU
            # the edge line, just inside the flare
            a, b, c, d = mouth(u0, s * 0.955), mouth(u1, s * 0.955), mouth(u1, s * 0.975), mouth(u0, s * 0.975)
            if s > 0: quad('g_line', a + up * 0.02, b + up * 0.02, c + up * 0.02, d + up * 0.02)
            else: quad('g_line', d + up * 0.02, c + up * 0.02, b + up * 0.02, a + up * 0.02)
            if u1 > 0.86: continue
            # the kerb round the flare: a raised strip outside the asphalt
            p0, p1 = mouth(u0, s), mouth(u1, s)
            q0, q1 = p0 + Vector((0, s * 0.2, 0)), p1 + Vector((0, s * 0.2, 0))
            h = Vector((0, 0, 0.13))
            if s > 0:
                quad('g_kerb', p0 + h, p1 + h, q1 + h, q0 + h); quad('g_kerb', p0 - h * 3, p1 - h * 3, p1 + h, p0 + h); quad('g_kerb', q1 - h * 6, q0 - h * 6, q0 + h, q1 + h)
            else:
                quad('g_kerb', q0 + h, q1 + h, p1 + h, p0 + h); quad('g_kerb', p1 - h * 3, p0 - h * 3, p0 + h, p1 + h); quad('g_kerb', q0 - h * 6, q1 - h * 6, q1 + h, q0 + h)
    for j in range(NV):                             # the give-way line: dashes across the mouth at the road
        if j % 2: continue
        v0, v1 = -0.94 + 1.88 * j / NV, -0.94 + 1.88 * (j + 0.6) / NV
        a, b, c, d = mouth(0.86, v0), mouth(0.9, v0), mouth(0.9, v1), mouth(0.86, v1)
        quad('g_line', a + up * 0.02, b + up * 0.02, c + up * 0.02, d + up * 0.02)
    for k in range(5):                              # a short centre line down the middle of the throat
        a, b, c, d = mouth(0.1 + 0.15 * k, -0.01), mouth(0.19 + 0.15 * k, -0.01), mouth(0.19 + 0.15 * k, 0.01), mouth(0.1 + 0.15 * k, 0.01)
        quad('g_line', a + up * 0.02, b + up * 0.02, c + up * 0.02, d + up * 0.02)
    for j in range(8):                              # what a car drives on: strips across the mouth
        ya, yb = -HALF1 + 2.0 * HALF1 * j / 8, -HALF1 + 2.0 * HALF1 * (j + 1) / 8
        ym = 0.5 * (ya + yb); xe = road_x(ym) - ROAD_PAVED
        PADS.append((PX1, ya, xe, yb, ASPH, ground_east(xe, ym) + 0.03))
    NOGRASS.append((PX1, -HALF1 - 2.0, road_x(0.0) - ROAD_PAVED + 2.0, HALF1 + 2.0))
    # paint: parking bays in front of the building, an accessible bay, arrows, stop bars
    def line(x0, y0, x1, y1, g='g_line'):
        box(g, (x0, y0, ASPH), (x1, y1, ASPH + 0.05))      # (2 cm over the asphalt flickered against it from a distance, and against a coloured bay)
    for i in range(16):
        y = -20.0 + 2.6 * i
        if -2.9 < y < 2.0: continue                 # (clear in front of the diner's door)
        line(-3.9, y - 0.06, 1.2, y + 0.06)
    line(-3.9, -20.0 - 0.06, 1.2, -20.0 + 0.06); line(1.14, -20.0, 1.26, 21.6)
    box('g_p_blue', (-3.8, -19.9, ASPH), (1.1, -17.5, ASPH + 0.03))
    text('g_line', 'P', 1.3, (-1.4, -19.3, ASPH + 0.03), 'U', depth=0.03)
    for i in range(15):                             # wheel stops
        y = -18.7 + 2.6 * i
        if -2.9 < y - 1.3 < 0.8 or y > 20.5: continue
        box('g_conc', (-3.7, y - 0.85, ASPH), (-3.45, y + 0.85, ASPH + 0.11), col=True)
        for dy in (-0.6, 0.6): box(YELLOW, (-3.712, y + dy - 0.1, ASPH + 0.02), (-3.438, y + dy + 0.1, ASPH + 0.122))
    # lanes under the canopy and the way in and out
    for x in (5.0, 13.0, 21.0):
        text('g_line', '>', 1.6, (x, -17.5, ASPH), 'U', depth=0.05)
    for y in (-8.0, 8.0):
        line(24.6, y - 1.6, 25.0, y + 1.6)
    text('g_line', 'STOP', 1.0, (22.4, 4.6, ASPH), 'U', depth=0.05)
    for (x, y) in ((6.5, -22.0), (13.0, 22.5), (20.0, -24.0), (2.0, 27.0)):      # tank fills and manholes
        cyl('g_steel', (x, y, ASPH), (x, y, ASPH + 0.02), 0.42, 16); cyl(YELLOW if x > 6 else 'g_steel', (x, y, ASPH + 0.02), (x, y, ASPH + 0.035), 0.2, 12)
    for y in (-28.0, 0.0, 28.0):                    # drain gratings
        box('g_steel', (25.2, y - 1.0, ASPH - 0.01), (25.6, y + 1.0, ASPH + 0.02))
        for k in range(9): box(BLACK, (25.24, y - 0.9 + 0.2 * k, ASPH + 0.02), (25.56, y - 0.82 + 0.2 * k, ASPH + 0.032))
    # the tanks' vent pipes, at the south edge
    for i in range(3):
        x = 22.0 + 0.45 * i
        cyl(METAL, (x, -34.6, ASPH), (x, -34.6, 4.2), 0.04, 8); cyl(METAL, (x, -34.6, 4.2), (x, -34.6, 4.32), 0.07, 8)
    box('g_steel', (21.7, -34.75, 0.9), (23.2, -34.68, 1.0)); box('g_steel', (21.7, -34.75, 2.6), (23.2, -34.68, 2.7))


# ------------------------------------------------------------------ the canopy and the pumps
def hose(g, pts, r, seg=10, sub=6):
    """A hose through the points, bent smoothly (Catmull-Rom between them)."""
    P = [Vector(p) for p in pts]
    P = [P[0] + (P[0] - P[1])] + P + [P[-1] + (P[-1] - P[-2])]
    out = []
    for i in range(1, len(P) - 2):
        for k in range(sub):
            t = k / sub
            out.append(0.5 * ((2.0 * P[i]) + (-P[i - 1] + P[i + 1]) * t + (2.0 * P[i - 1] - 5.0 * P[i] + 4.0 * P[i + 1] - P[i + 2]) * t * t + (-P[i - 1] + 3.0 * P[i] - 3.0 * P[i + 1] + P[i + 2]) * t * t * t))
    out.append(P[-2])
    for a, b in zip(out[:-1], out[1:]):
        cyl(g, a, b, r, seg, caps=False)
    for p in out[1:-1]: ball(g, p, r, seg=seg, rings=4)


def dispenser(x, y, number):
    """A fuel dispenser on the island at (x, y), its two faces east and west (2026-11-29, made
    again): a plinth with a kick plate, a lower cabinet with a service door, vents and a red
    skirt, the nozzle bay with three holsters a side - boots, nozzles with guard, spout and
    grade collar, hoses that hang in a loop from swivels under the head -, a head with a hooded
    screen, the three prices, grade buttons, a card reader with keypad and a receipt slot, a
    speaker grille, and a lit crown with the pump's number."""
    z = ASPH + 0.16
    # THE BODY, SCULPTED (sculpt(): a cage under Blender's subdivision surface): a plinth, a lower
    # cabinet that leans in a little toward its top, a red skirt round its foot, a waist, the
    # spine and cheeks of the nozzle bay, a head whose top edge is rolled, and a crown that
    # swells and domes over it.
    P = (x, y)
    SC_LEVEL[0] = 2
    sculpt('g_steel', [(z, rrect(0.33, 0.56, 0.06)), (z + 0.012, rrect(0.335, 0.565, 0.06)), (z + 0.085, rrect(0.335, 0.565, 0.06)), (z + 0.10, rrect(0.32, 0.55, 0.06))], at=P)
    sculpt('g_brushed_u', [(z + 0.095, rrect(0.300, 0.530, 0.06)), (z + 0.105, rrect(0.306, 0.536, 0.06)), (z + 0.155, rrect(0.306, 0.536, 0.06)), (z + 0.165, rrect(0.30, 0.53, 0.06))], at=P, cap=False)
    sculpt(WHITE, [(z + 0.16, rrect(0.279, 0.50, 0.055)), (z + 0.18, rrect(0.279, 0.50, 0.055)), (z + 0.95, rrect(0.279, 0.50, 0.055)), (z + 0.975, rrect(0.279, 0.50, 0.055)),
                   (z + 0.985, rrect(0.262, 0.483, 0.05))], at=P)
    sculpt(RED, [(z + 0.158, rrect(0.292, 0.513, 0.058)), (z + 0.17, rrect(0.296, 0.517, 0.058)), (z + 0.43, rrect(0.294, 0.515, 0.058)), (z + 0.455, rrect(0.290, 0.511, 0.058)),
                 (z + 0.462, rrect(0.280, 0.501, 0.056))], at=P, cap=False)
    sculpt('g_steel', [(z + 0.975, rrect(0.25, 0.46, 0.05)), (z + 0.985, rrect(0.255, 0.465, 0.05)), (z + 1.035, rrect(0.255, 0.465, 0.05)), (z + 1.045, rrect(0.25, 0.46, 0.05))], at=P)
    sculpt(WHITE, [(z + 1.03, rrect(0.20, 0.50, 0.05)), (z + 1.05, rrect(0.20, 0.50, 0.05)), (z + 1.40, rrect(0.20, 0.50, 0.05)), (z + 1.425, rrect(0.20, 0.50, 0.05))], at=P)
    for sy in (-1.0, 1.0):
        sculpt(WHITE, [(z + 1.03, rrect(0.279, 0.034, 0.016)), (z + 1.05, rrect(0.279, 0.034, 0.016)), (z + 1.40, rrect(0.279, 0.034, 0.016)), (z + 1.425, rrect(0.279, 0.034, 0.016))], at=(x, y + sy * 0.468))
    sculpt('g_steel', [(z + 1.415, rrect(0.26, 0.48, 0.05)), (z + 1.425, rrect(0.265, 0.485, 0.05)), (z + 1.465, rrect(0.265, 0.485, 0.05)), (z + 1.475, rrect(0.26, 0.48, 0.05))], at=P)
    sculpt(WHITE, [(z + 1.465, rrect(0.262, 0.483, 0.05)), (z + 1.475, rrect(0.279, 0.50, 0.055)), (z + 1.50, rrect(0.279, 0.50, 0.055)), (z + 2.02, rrect(0.279, 0.50, 0.055)),
                   (z + 2.05, rrect(0.279, 0.50, 0.055)), (z + 2.065, rrect(0.262, 0.483, 0.05))], at=P)
    sculpt(RED, [(z + 2.075, rrect(0.285, 0.505, 0.06)), (z + 2.09, rrect(0.318, 0.538, 0.07)), (z + 2.12, rrect(0.326, 0.546, 0.075)), (z + 2.27, rrect(0.326, 0.546, 0.075)),
                 (z + 2.33, rrect(0.30, 0.52, 0.09)), (z + 2.375, rrect(0.20, 0.42, 0.09)), (z + 2.385, rrect(0.08, 0.30, 0.05))], at=P)
    SC_LEVEL[0] = 1
    box('g_neon_w', (x - 0.33, y - 0.50, z + 2.068), (x + 0.33, y + 0.50, z + 2.082))            # a line of light under the crown
    collide((x - 0.33, y - 0.56, z), (x + 0.33, y + 0.56, z + 2.36))
    for s, face in ((1.0, 'E'), (-1.0, 'W')):
        fx = x + s * 0.28
        def X(d0, d1): return tuple(sorted((fx + s * d0, fx + s * d1)))
        # lower cabinet: a service door with its lock and a row of vents
        a, b = X(0.0, 0.006); box('g_steel', (a, y - 0.42, z + 0.50), (b, y + 0.42, z + 0.94))
        a, b = X(0.006, 0.010); box(WHITE, (a, y - 0.40, z + 0.52), (b, y + 0.40, z + 0.92))
        a, b = X(0.010, 0.018); cyl('g_chrome', (a, y + 0.34, z + 0.72), (b, y + 0.34, z + 0.72), 0.018, 10)
        for k in range(6):
            a, b = X(0.010, 0.014); box('g_steel', (a, y - 0.30, z + 0.56 + 0.035 * k), (b, y + 0.10, z + 0.575 + 0.035 * k))
        a, b = X(0.012, 0.016); box(YELLOW, (a, y - 0.50, z + 0.36), (b, y + 0.50, z + 0.44))    # a hazard band
        # the head: a hooded screen, three prices, grade buttons
        a, b = X(0.0, 0.05); box(BLACK, (a, y - 0.44, z + 1.98), (b, y + 0.10, z + 2.02))        # the hood
        a, b = X(0.0, 0.014); box(BLACK, (a, y - 0.44, z + 1.52), (b, y + 0.10, z + 1.98))        # the bezel
        a, b = X(0.014, 0.018); box('g_lcd', (a, y - 0.40, z + 1.76), (b, y + 0.06, z + 1.95))    # sale and litres
        for k, gcol in enumerate(('g_neon_g', 'g_neon_w', 'g_neon_y')):
            yy = y - 0.40 + 0.155 * k
            a, b = X(0.014, 0.018); box('g_lcd', (a, yy, z + 1.62), (b, yy + 0.14, z + 1.72))
            a, b = X(0.014, 0.022); box(gcol, (a, yy + 0.02, z + 1.55), (b, yy + 0.12, z + 1.60)) # the grade's button, lit
        # the card reader: a housing with a small screen, a keypad, a card slot, a receipt slot
        a, b = X(0.0, 0.040); box('g_steel', (a, y + 0.15, z + 1.52), (b, y + 0.44, z + 1.98))
        a, b = X(0.040, 0.044); box('g_lcd', (a, y + 0.18, z + 1.84), (b, y + 0.41, z + 1.95))
        for k in range(12):
            a, b = X(0.040, 0.048); ky, kz = y + 0.19 + 0.058 * (k % 4), z + 1.64 + 0.055 * (k // 4)
            box('g_chrome', (a, ky, kz), (b, ky + 0.042, kz + 0.04))
        a, b = X(0.040, 0.046); box(BLACK, (a, y + 0.20, z + 1.585), (b, y + 0.40, z + 1.60))     # the card slot
        a, b = X(0.040, 0.052); box('g_neon_g', (a, y + 0.18, z + 1.588), (b, y + 0.195, z + 1.597))
        a, b = X(0.040, 0.046); box(BLACK, (a, y + 0.22, z + 1.545), (b, y + 0.38, z + 1.555))    # the receipt slot
        for k in range(5):                                                                        # a speaker grille
            a, b = X(0.0, 0.004); box(BLACK, (a, y - 0.30 + 0.0, z + 1.485 + 0.0), (b, y - 0.10, z + 1.487)) if k == 0 else None
        text(WHITE, str(number), 0.20, (x + s * 0.328, y, z + 2.125), face, depth=0.012)
        # the nozzle bay: a dark back, three holsters with boot, nozzle and hose
        a, b = X(-0.08, -0.074); box(BLACK, (a, y - 0.44, z + 1.04), (b, y + 0.44, z + 1.42))
        for k, col in enumerate(('g_p_green', BLACK, YELLOW)):
            ny = y - 0.29 + 0.29 * k
            a, b = X(-0.074, 0.03); box('g_steel', (a, ny - 0.085, z + 1.06), (b, ny + 0.085, z + 1.16))        # the boot
            a, b = X(-0.074, -0.02); box('g_chrome', (a, ny - 0.07, z + 1.16), (b, ny + 0.07, z + 1.40))         # the holster's back plate
            # the nozzle: body, grade collar, guard, lever, spout down into the boot
            a, b = X(-0.01, 0.13); box(col, (a, ny - 0.035, z + 1.24), (b, ny + 0.035, z + 1.33))
            a, b = X(0.02, 0.05); box('g_chrome', (a, ny - 0.04, z + 1.235), (b, ny + 0.04, z + 1.335))
            hose(BLACK, [(fx + s * 0.11, ny, z + 1.24), (fx + s * 0.12, ny, z + 1.14), (fx + s * 0.03, ny, z + 1.10), (fx + s * 0.0, ny, z + 1.22)], 0.007, 6, 3)   # the guard
            cyl('g_chrome', (fx + s * 0.005, ny, z + 1.27), (fx - s * 0.03, ny, z + 1.13), 0.014, 8)
            cyl('g_chrome', (fx + s * 0.13, ny, z + 1.285), (fx + s * 0.17, ny, z + 1.30), 0.020, 8)             # the swivel at the hose end
            # the hose: from the nozzle out, down in a loop nearly to the plinth, up to the swivel under the head
            hose(BLACK, [(fx + s * 0.17, ny, z + 1.30), (fx + s * 0.30, ny, z + 1.20), (fx + s * 0.36, ny + 0.02, z + 0.80), (fx + s * 0.30, ny + 0.04, z + 0.42),
                         (fx + s * 0.20, ny + 0.05, z + 0.34), (fx + s * 0.12, ny + 0.05, z + 0.50), (fx + s * 0.10, ny + 0.04, z + 1.00), (fx + s * 0.06, ny + 0.03, z + 1.44)], 0.016, 8, 5)
            cyl('g_chrome', (fx + s * 0.06, ny + 0.03, z + 1.42), (fx + s * 0.06, ny + 0.03, z + 1.47), 0.024, 8)
        a, b = X(0.0, 0.02); box(YELLOW, (a, y - 0.50, z + 1.00), (b, y + 0.50, z + 1.04))


def island(x):
    z = ASPH
    y0, y1 = -5.6, 5.6
    box('g_kerb', (x - 0.75, y0, z - 0.3), (x + 0.75, y1, z + 0.16), col=True)
    for yy in (y0, y1):                             # rounded ends
        cyl('g_kerb', (x, yy, z - 0.3), (x, yy, z + 0.16), 0.75, 16)
    box(YELLOW, (x - 0.76, y0, z + 0.1), (x - 0.74, y1, z + 0.16)); box(YELLOW, (x + 0.74, y0, z + 0.1), (x + 0.76, y1, z + 0.16))
    dispenser(x, -2.4, 1 if x < 12 else 3); dispenser(x, 2.4, 2 if x < 12 else 4)
    # the canopy's columns stand on the island: square, clad white, a red base, a steel shoe
    for yy in (-4.7, 4.7):
        box(WHITE, (x - 0.22, yy - 0.22, z + 0.16), (x + 0.22, yy + 0.22, CAN_Z0), col=True)
        box(RED, (x - 0.235, yy - 0.235, z + 0.16), (x + 0.235, yy + 0.235, z + 1.2))
        box('g_steel', (x - 0.3, yy - 0.3, z + 0.16), (x + 0.3, yy + 0.3, z + 0.24))
        box('g_steel', (x - 0.32, yy - 0.32, CAN_Z0 - 0.25), (x + 0.32, yy + 0.32, CAN_Z0))
        # extinguisher and emergency stop on the column
        s = 1.0 if yy < 0 else -1.0
        box(RED, (x - 0.09, yy + s * 0.22, z + 1.3), (x + 0.09, yy + s * 0.34, z + 1.8))
        cyl('g_p_red', (x, yy + s * 0.28, z + 1.34), (x, yy + s * 0.28, z + 1.72), 0.055, 8)
        box(YELLOW, (x - 0.235, yy - 0.08, z + 1.5), (x - 0.225, yy + 0.08, z + 1.66)); cyl(RED, (x - 0.235, yy, z + 1.58), (x - 0.26, yy, z + 1.58), 0.04, 10)
    # between the pumps: bin, squeegee bucket and paper towels on a post
    bin_(x, 0.0, z + 0.16)
    box('g_p_blue', (x - 0.14, 0.42, z + 0.16), (x + 0.14, 0.72, z + 0.42)); cyl('g_chrome', (x, 0.5, z + 0.3), (x + 0.1, 0.62, z + 0.95), 0.008, 5); box(BLACK, (x + 0.06, 0.58, z + 0.92), (x + 0.2, 0.66, z + 0.96))
    cyl('g_steel', (x, -0.62, z + 0.16), (x, -0.62, z + 1.3), 0.025, 6); box(WHITE, (x - 0.14, -0.74, z + 1.05), (x + 0.14, -0.5, z + 1.36))
    for (bx, by) in ((x - 0.55, y0 - 0.55), (x + 0.55, y0 - 0.55), (x - 0.55, y1 + 0.55), (x + 0.55, y1 + 0.55)):
        bollard(bx, by, z)


def canopy():
    # deck: a deep fascia in the station's red with a white band, a white soffit
    box(WHITE, (CAN_X0 + 0.25, CAN_Y0 + 0.25, CAN_Z0), (CAN_X1 - 0.25, CAN_Y1 - 0.25, CAN_Z0 + 0.12))
    box('g_roof', (CAN_X0 + 0.25, CAN_Y0 + 0.25, CAN_Z1 - 0.12), (CAN_X1 - 0.25, CAN_Y1 - 0.25, CAN_Z1 - 0.03))
    for (a, b) in (((CAN_X0, CAN_Y0), (CAN_X1, CAN_Y0 + 0.25)), ((CAN_X0, CAN_Y1 - 0.25), (CAN_X1, CAN_Y1)),
                   ((CAN_X0, CAN_Y0), (CAN_X0 + 0.25, CAN_Y1)), ((CAN_X1 - 0.25, CAN_Y0), (CAN_X1, CAN_Y1))):
        box(RED, (a[0], a[1], CAN_Z0 - 0.05), (b[0], b[1], CAN_Z1))
    e = 0.03
    for (a, b) in (((CAN_X0 - e, CAN_Y0 - e), (CAN_X1 + e, CAN_Y0)), ((CAN_X0 - e, CAN_Y1), (CAN_X1 + e, CAN_Y1 + e)), ((CAN_X0 - e, CAN_Y0), (CAN_X0, CAN_Y1)), ((CAN_X1, CAN_Y0), (CAN_X1 + e, CAN_Y1))):
        box(WHITE, (a[0], a[1], CAN_Z0 + 0.12), (b[0], b[1], CAN_Z0 + 0.3))
    for (a, b) in (((CAN_X0, CAN_Y0), (CAN_X1, CAN_Y0 + 0.2)), ((CAN_X0, CAN_Y1 - 0.2), (CAN_X1, CAN_Y1)), ((CAN_X0, CAN_Y0), (CAN_X0 + 0.2, CAN_Y1)), ((CAN_X1 - 0.2, CAN_Y0), (CAN_X1, CAN_Y1))):
        box('g_neon_w', (a[0], a[1], CAN_Z0 - 0.07), (b[0], b[1], CAN_Z0 - 0.05))
    SHELTERS.append((CAN_X0, CAN_Y0, CAN_X1, CAN_Y1, CAN_Z1))
    # the frame under the soffit: two beams over the islands and purlins
    for x in ISL_X:
        box('g_steel', (x - 0.16, CAN_Y0 + 0.4, CAN_Z0 - 0.02), (x + 0.16, CAN_Y1 - 0.4, CAN_Z0 + 0.02))
    # recessed lights, a grid of them (their own material: lamps out of doors, toned down by day - place.pkg, night lamp)
    for x in (5.5, 9.0, 13.0, 17.0, 20.5):
        for y in (-10.0, -5.0, 0.0, 5.0, 10.0):
            box('g_lamp_can', (x - 0.38, y - 0.38, CAN_Z0 - 0.025), (x + 0.38, y + 0.38, CAN_Z0 + 0.004))
            box('g_steel', (x - 0.43, y - 0.43, CAN_Z0 - 0.015), (x + 0.43, y + 0.43, CAN_Z0 + 0.002))
    for x in (9.0, 17.0):
        for y in (-7.0, 0.0, 7.0): LIGHTS.append((x, y, CAN_Z0 - 0.5))
    # the name, on three sides
    text(WHITE, 'VIBE FUEL', 0.55, (CAN_X1 + 0.02, 0.0, CAN_Z0 + 0.42), 'E', depth=0.05)
    text(WHITE, 'VIBE FUEL', 0.55, (13.0, CAN_Y0 - 0.02, CAN_Z0 + 0.42), 'S', depth=0.05)
    text(WHITE, 'VIBE FUEL', 0.55, (13.0, CAN_Y1 + 0.02, CAN_Z0 + 0.42), 'N', depth=0.05)
    text(WHITE, 'VIBE FUEL', 0.55, (CAN_X0 - 0.02, 0.0, CAN_Z0 + 0.42), 'W', depth=0.05)
    # clearance bar, cameras, a speaker
    box(YELLOW, (CAN_X0 + 0.3, CAN_Y0 - 0.02, CAN_Z0 - 0.3), (CAN_X1 - 0.3, CAN_Y0 + 0.02, CAN_Z0 - 0.12))
    text(BLACK, 'CLEARANCE 4.9 m', 0.13, (13.0, CAN_Y0 - 0.025, CAN_Z0 - 0.26), 'S', depth=0.006)
    for (x, y) in ((CAN_X0 + 0.6, CAN_Y0 + 0.6), (CAN_X1 - 0.6, CAN_Y1 - 0.6)):
        cyl(WHITE, (x, y, CAN_Z0), (x, y, CAN_Z0 - 0.14), 0.035, 6); ball(BLACK, (x, y, CAN_Z0 - 0.2), 0.09, seg=10, rings=5)
    for x in ISL_X: island(x)


# ------------------------------------------------------------------ the building's shell
def shell():
    t = 0.3
    # floor slabs: checker in the diner, polished concrete in the mart, tile in the wet rooms
    box('g_checker', (BX0 + t, PARTY + 0.15, WALK - 0.1), (BX1 - t, BY1 - t, FL))
    box('o_floor', (BX0 + t, BY0 + t, WALK - 0.1), (BX1 - t, PARTY - 0.15, FL))
    collide((BX0, BY0, 0.0), (BX1, BY1, FL))
    SHELTERS.append((BX0, BY0, BX1, BY1, PARA))
    # ---- east front (to the forecourt)
    E = BX1
    def pier(y0, y1): wall((E - t, y0, WALK), (E, y1, HEAD), BRICK, 'W')
    pier(BY0 + t, -20.5); pier(-4.0, -1.0); pier(1.2, 2.0); pier(20.5, BY1 - t)
    # the mart: a storefront from the kerb up, a doorway in it
    for (a, b, n) in ((-20.5, -13.2, 5), (-10.8, -4.0, 5)):
        box('g_steel', (E - 0.2, a, WALK), (E - 0.05, b, 0.5), col=False)
        glazing_x(E - 0.12, a, b, 0.5, HEAD, n)
    box('g_steel', (E - 0.2, -13.26, WALK), (E - 0.04, -13.14, HEAD)); box('g_steel', (E - 0.2, -10.86, WALK), (E - 0.04, -10.74, HEAD))
    box('g_steel', (E - 0.2, -13.2, 2.45), (E - 0.04, -10.8, 2.55)); quad2(GLASS, (E - 0.12, -13.2, 2.55), (E - 0.12, -10.8, 2.55), (E - 0.12, -10.8, HEAD), (E - 0.12, -13.2, HEAD))
    # (its two door leaves, slid open behind the glass on either side)
    # (2026-12-04: doors of the world's - src/npc/door.h, tools/doors: they slide apart for whoever comes)
    put_door('slide', 'l', 10, (E - 0.2, -12.0, WALK + 0.03), -90.0, 1.2, 2.39, 1.15, 0.9, 0, 'white')
    put_door('slide', 'l', 10, (E - 0.2, -12.0, WALK + 0.03), 90.0, 1.2, 2.39, 1.15, 0.9, 0, 'white')
    # the diner: a doorway, then four windows over a brick sill between piers
    box('g_steel', (E - 0.2, -1.0, 2.45), (E - 0.04, 1.2, 2.55)); quad2(GLASS, (E - 0.12, -1.0, 2.55), (E - 0.12, 1.2, 2.55), (E - 0.12, 1.2, HEAD), (E - 0.12, -1.0, HEAD))
    # (2026-12-04: a pair of doors of the world's, shut, with closers: they open outward)
    put_door('shop', 's', 8, (E - 0.1, -0.98, WALK + 0.02), 90.0, 1.08, 2.41, -95.0, 0.9, 3.0, 'steel')
    put_door('shop', 's', 8, (E - 0.1, 1.18, WALK + 0.02), -90.0, 1.08, 2.41, 95.0, 0.9, 3.0, 'steel')
    bays = [(2.0, 6.3), (6.7, 11.0), (11.4, 15.7), (16.1, 20.5)]
    for i, (a, b) in enumerate(bays):
        wall((E - t, a, WALK), (E, b, 0.95), BRICK, 'W')
        box('g_conc', (E - t - 0.04, a, 0.95), (E + 0.06, b, 1.02))
        glazing_x(E - 0.14, a, b, 1.02, HEAD, 3)
        if i < 3: wall((E - t, b, WALK), (E, bays[i + 1][0], HEAD), BRICK, 'W')
    # over every opening: the cladding band, then the fascia and the parapet
    wall((E - t, BY0, HEAD), (E, BY1, ROOF), CLAD, None)
    box(WALL, (E - t - 0.012, BY0 + t, HEAD), (E - t, BY1 - t, CEIL))
    # ---- north end (the diner looks up the coast): windows over a sill
    N = BY1
    wall((BX0, N - t, WALK), (BX0 + 1.2, N, HEAD), BRICK, 'S'); wall((BX1 - 1.2, N - t, WALK), (BX1, N, HEAD), BRICK, 'S')
    nb = [(BX0 + 1.2, -19.2), (-18.8, -13.2), (-12.8, BX1 - 1.2)]
    for i, (a, b) in enumerate(nb):
        wall((a, N - t, WALK), (b, N, 0.95), BRICK, 'S')
        box('g_conc', (a, N - t - 0.04, 0.95), (b, N + 0.06, 1.02))
        glazing_y(N - 0.14, a, b, 1.02, HEAD, 3)
        if i < 2: wall((b, N - t, WALK), (nb[i + 1][0], N, HEAD), BRICK, 'S')
    wall((BX0, N - t, HEAD), (BX1, N, ROOF), CLAD, None); box(WALL, (BX0 + t, N - t - 0.012, HEAD), (BX1 - t, N - t, CEIL))
    # ---- south end and the back: cladding over a brick plinth, service doors
    wall((BX0, BY0, WALK), (BX1, BY0 + t, 1.1), BRICK, 'N'); wall((BX0, BY0, 1.1), (BX1, BY0 + t, ROOF), CLAD, 'N')
    for (a, b) in ((BY0 + t, -9.0), (-7.8, 9.0), (10.2, BY1 - t)):
        wall((BX0, a, WALK), (BX0 + t, b, 1.1), BRICK, 'E'); wall((BX0, a, 1.1), (BX0 + t, b, ROOF), CLAD, 'E')
    for y in (-8.4, 9.6):                           # two steel doors in the back wall
        wall((BX0, y - 0.6, 2.3), (BX0 + t, y + 0.6, ROOF), CLAD, 'E')
        # (2026-12-04: a door of the world's: steel, a closer - it opens outward, into the yard)
        put_door('steel', 's', 0, (BX0 + 0.13, y - 0.59, WALK), 90.0, 1.18, 2.09, 100.0, 1.0, 4.0, 'steel')
        box('g_lamp', (BX0 - 0.1, y - 0.2, 2.5), (BX0, y + 0.2, 2.62)); box('g_steel', (BX0 - 0.12, y - 0.22, 2.62), (BX0, y + 0.22, 2.66))
    # ---- parapet, fascia, roof deck
    for (a, b) in (((BX0, BY0), (BX1, BY0 + 0.25)), ((BX0, BY1 - 0.25), (BX1, BY1)), ((BX0, BY0), (BX0 + 0.25, BY1)), ((BX1 - 0.25, BY0), (BX1, BY1))):
        box(CLAD, (a[0], a[1], ROOF), (b[0], b[1], PARA))
    box('g_roof', (BX0 + 0.25, BY0 + 0.25, 4.4), (BX1 - 0.25, BY1 - 0.25, ROOF))
    for (a, b) in (((BX0 - 0.05, BY0 - 0.05), (BX1 + 0.05, BY0)), ((BX0 - 0.05, BY1), (BX1 + 0.05, BY1 + 0.05)), ((BX0 - 0.05, BY0), (BX0, BY1)), ((BX1, BY0), (BX1 + 0.05, BY1))):
        box(RED, (a[0], a[1], 4.55), (b[0], b[1], 5.0))
    for (a, b) in (((BX0 - 0.08, BY0 - 0.08), (BX1 + 0.08, BY0 + 0.27)), ((BX0 - 0.08, BY1 - 0.27), (BX1 + 0.08, BY1 + 0.08)), ((BX0 - 0.08, BY0), (BX0 + 0.27, BY1)), ((BX1 - 0.27, BY0), (BX1 + 0.08, BY1))):
        box(WHITE, (a[0], a[1], PARA), (b[0], b[1], PARA + 0.06))
    box('g_neon_r', (BX1 + 0.05, BY0, 4.5), (BX1 + 0.085, BY1, 4.54))                                   # a red line of light under the fascia
    box('g_neon_r', (BX0, BY1 + 0.05, 4.5), (BX1, BY1 + 0.085, 4.54))
    # a flat steel awning over the whole front walk, on tie rods
    box('g_roof', (BX1, BY0 + 0.5, 3.42), (BX1 + 2.2, BY1 - 0.5, 3.5)); box(RED, (BX1 + 2.2, BY0 + 0.5, 3.36), (BX1 + 2.26, BY1 - 0.5, 3.56))
    box(WHITE, (BX1 + 0.02, BY0 + 0.52, 3.4), (BX1 + 2.18, BY1 - 0.52, 3.42))
    for y in range(-20, 22, 4):
        cyl('g_steel', (BX1 + 2.0, y, 3.5), (BX1 + 0.02, y, 4.4), 0.015, 5, caps=False)
        box('g_lamp_can', (BX1 + 0.9, y + 1.8, 3.385), (BX1 + 1.3, y + 2.2, 3.402))
    SHELTERS.append((BX1, BY0 + 0.5, BX1 + 2.2, BY1 - 0.5, 3.5))
    # names over the doors
    text(WHITE, 'FOOD MART', 0.5, (BX1 + 0.07, -12.0, 4.6), 'E', depth=0.05)
    text(WHITE, 'OPEN 24 HOURS', 0.3, (BX1 + 0.07, 11.0, 4.63), 'E', depth=0.04)
    # ---- the ceiling and the wall between the two halves
    box(CEILM, (BX0 + t, BY0 + t, CEIL), (BX1 - t, BY1 - t, CEIL + 0.05))
    wall((BX0 + t, PARTY - 0.12, FL), (-14.2, PARTY + 0.12, CEIL), WALL); wall((-12.6, PARTY - 0.12, FL), (BX1 - t, PARTY + 0.12, CEIL), WALL)
    wall((-14.2, PARTY - 0.12, 2.3), (-12.6, PARTY + 0.12, CEIL), WALL)
    # ---- on the roof
    for (x, y) in ((-22.0, -14.0), (-22.0, 6.0), (-13.0, 14.0)):
        box(METAL, (x - 1.0, y - 0.7, ROOF + 0.15), (x + 1.0, y + 0.7, ROOF + 1.1)); box('g_steel', (x - 1.05, y - 0.75, ROOF), (x + 1.05, y + 0.75, ROOF + 0.15))
        cyl(BLACK, (x - 0.4, y, ROOF + 1.1), (x - 0.4, y, ROOF + 1.13), 0.38, 14); cyl(BLACK, (x + 0.45, y, ROOF + 1.1), (x + 0.45, y, ROOF + 1.13), 0.38, 14)
        for k in range(9): box('g_steel', (x - 0.95, y - 0.72, ROOF + 0.25 + 0.09 * k), (x + 0.95, y - 0.7, ROOF + 0.29 + 0.09 * k))
    cyl(METAL, (-24.2, 16.0, ROOF), (-24.2, 16.0, ROOF + 1.5), 0.3, 12); cyl(METAL, (-24.2, 16.0, ROOF + 1.5), (-24.2, 16.0, ROOF + 1.62), 0.42, 12)   # the kitchen's flue
    for (x, y) in ((-18.0, 18.0), (-16.0, -6.0), (-11.0, -18.0)):
        cyl(METAL, (x, y, ROOF), (x, y, ROOF + 0.5), 0.11, 8); ball(METAL, (x, y, ROOF + 0.55), 0.16, sz=0.6, seg=8, rings=4)
    cyl('g_steel', (-10.5, 19.0, ROOF), (-10.5, 19.0, ROOF + 1.1), 0.03, 6); ball(WHITE, (-10.5, 19.3, ROOF + 1.2), 0.45, sx=1.0, sz=0.35, seg=12, rings=5)      # a dish
    # the diner's sign: big letters on a steel frame over the east parapet, lit red
    for y in (4.0, 8.0, 12.0, 16.0, 18.0):
        cyl('g_steel', (BX1 - 0.6, y, ROOF), (BX1 - 0.6, y, PARA + 2.3), 0.035, 6)
        cyl('g_steel', (BX1 - 0.6, y, PARA + 1.6), (BX1 - 2.2, y, ROOF), 0.025, 5)
    for z in (PARA + 0.35, PARA + 2.15): box('g_steel', (BX1 - 0.64, 3.6, z - 0.03), (BX1 - 0.56, 18.4, z + 0.03))
    text('g_neon_r', 'DINER', 1.7, (BX1 - 0.54, 11.0, PARA + 0.5), 'E', depth=0.12, squeeze=1.15)
    text('g_neon_w', 'EAT', 0.55, (BX1 - 0.54, 4.8, PARA + 0.55), 'E', depth=0.08)


# ------------------------------------------------------------------ the diner
def poster(i, x, y, z0, face, w=0.72):
    """Poster number i (0..17) of the atlas on a wall: (x, y) the middle of its foot on the wall's
    surface, z0 its lower edge, `face` the way it looks ('N' or 'E'). 2:3, in a thin black frame.
    The pictures: tools/gasstation/posters/p00..p17.png, packed by make_poster_atlas.ps1 into
    assets/office/tex/screens.png under the pavilion's screens - 6 x 3 cells of 682.67 x 981 px
    from row 1152 of 4096. uv = that cell (v + 2: tells cube.frag it is a picture on paper, not
    one of the displays, which share the texture)."""
    h = w * 1.5; e = 0.03; off = 0.016
    col, row = i % 6, i // 6
    u0, u1 = (col + 0.006) / 6.0, (col + 0.994) / 6.0
    v0, v1 = 2.0 + (1152 + row * 981 + 4) / 4096.0, 2.0 + (1152 + (row + 1) * 981 - 4) / 4096.0
    if face == 'N':
        box(BLACK, (x - w / 2 - e, y, z0 - e), (x + w / 2 + e, y + 0.012, z0 + h + e))
        a, b, c, d = (x + w / 2, y + off, z0), (x - w / 2, y + off, z0), (x - w / 2, y + off, z0 + h), (x + w / 2, y + off, z0 + h)
    else:
        box(BLACK, (x, y - w / 2 - e, z0 - e), (x + 0.012, y + w / 2 + e, z0 + h + e))
        a, b, c, d = (x + off, y - w / 2, z0), (x + off, y + w / 2, z0), (x + off, y + w / 2, z0 + h), (x + off, y - w / 2, z0 + h)
    a, b, c, d = Vector(a), Vector(b), Vector(c), Vector(d)
    n = (b - a).cross(d - a).normalized()
    uv = [(u0, v1), (u1, v1), (u1, v0), (u0, v0)]
    G.setdefault('g_poster', []).extend([(a, n, uv[0]), (b, n, uv[1]), (c, n, uv[2]), (a, n, uv[0]), (c, n, uv[2]), (d, n, uv[3])])


def diner():
    E, N = BX1 - 0.3, BY1 - 0.3
    W = BX0 + 0.3
    KX = -21.6                                       # the kitchen's wall
    # ---- booths at the east windows
    def booth(yc):
        z = FL
        box('g_table', (E - 2.25, yc - 0.36, z + 0.72), (E - 0.12, yc + 0.36, z + 0.76)); box('g_chrome', (E - 2.27, yc - 0.38, z + 0.7), (E - 0.1, yc + 0.38, z + 0.72))
        cyl('g_chrome', (E - 1.5, yc, z), (E - 1.5, yc, z + 0.7), 0.045, 8); cyl('g_chrome', (E - 1.5, yc, z), (E - 1.5, yc, z + 0.03), 0.26, 12)
        collide((E - 2.27, yc - 0.38, z), (E - 0.1, yc + 0.38, z + 0.76))
        table_setting(E - 0.32, yc, z + 0.76)
        for s in (-1.0, 1.0):
            if RNG.random() < 0.7: plate(E - RNG.uniform(0.9, 1.9), yc + s * 0.18, z + 0.76)
            if RNG.random() < 0.7: cup(E - RNG.uniform(0.7, 2.0), yc + s * 0.08, z + 0.76)
    def bench(y0, y1, back_at):
        """A booth bench from y0 to y1; its back stands at `back_at` (y0 or y1)."""
        z = FL
        box('g_steel', (E - 2.25, y0, z), (E - 0.12, y1, z + 0.12)); box('g_seat', (E - 2.25, y0, z + 0.12), (E - 0.12, y1, z + 0.46))
        b0, b1 = (y0, y0 + 0.16) if back_at == y0 else (y1 - 0.16, y1)
        box('g_seat', (E - 2.25, b0, z + 0.46), (E - 0.12, b1, z + 1.12)); box('g_chrome', (E - 2.27, b0 - 0.01, z + 1.12), (E - 0.1, b1 + 0.01, z + 1.15))
        for k in range(4):                           # the piping of the upholstery
            x = E - 2.25 + 2.13 * (k + 0.5) / 4
            box(WHITE, (x - 0.008, b0 - 0.003, z + 0.5), (x + 0.008, b1 + 0.003, z + 1.1))
        collide((E - 2.25, y0, z), (E - 0.12, y1, z + 1.15))
    ycs = [3.6 + 2.5 * k for k in range(7)]
    for i, yc in enumerate(ycs):
        booth(yc)
        bench(yc - 1.02, yc - 0.48, yc - 1.02)
        bench(yc + 0.48, yc + 1.02, yc + 1.02)
        pendant(E - 1.2, yc, 2.25)
    # ---- the counter: a long bar with stools, the back bar against the kitchen wall
    cx0, cx1 = -19.9, -19.2
    box('g_clad', (cx0, 5.5, FL + 0.1), (cx1, 18.5, FL + 1.02)); box('g_steel', (cx0 + 0.04, 5.5, FL), (cx1 - 0.04, 18.5, FL + 0.1))
    box('g_table', (cx0 - 0.1, 5.4, FL + 1.02), (cx1 + 0.28, 18.6, FL + 1.07)); box('g_chrome', (cx0 - 0.12, 5.38, FL + 0.99), (cx1 + 0.3, 18.62, FL + 1.02))
    box(RED, (cx1, 5.5, FL + 0.55), (cx1 + 0.012, 18.5, FL + 0.72))
    cyl('g_chrome', (cx1 + 0.22, 5.6, FL + 0.18), (cx1 + 0.22, 18.4, FL + 0.18), 0.025, 8)                 # the foot rail
    collide((cx0 - 0.1, 5.4, FL), (cx1 + 0.28, 18.6, FL + 1.07))
    for k in range(10):
        y = 6.3 + 1.26 * k
        stool(cx1 + 0.75, y, rest=(cx1 + 0.28, FL + 1.07))
        if k % 2 == 0: plate(cx1 - 0.1, y, FL + 1.07, food=RNG.random() < 0.6)
        if k % 3 == 1: cup(cx1 + 0.05, y + 0.2, FL + 1.07)
        if k % 3 == 0: table_setting(cx0 + 0.2, y + 0.5, FL + 1.07)
    # till, pie stand and a coffee machine on the counter
    box('g_steel', (cx0 + 0.1, 5.7, FL + 1.07), (cx1 - 0.1, 6.15, FL + 1.3)); box('g_lcd', (cx0 + 0.16, 5.74, FL + 1.3), (cx1 - 0.16, 5.78, FL + 1.52))
    cyl('g_chrome', (cx0 + 0.35, 12.0, FL + 1.07), (cx0 + 0.35, 12.0, FL + 1.2), 0.03, 6); cyl('g_chrome', (cx0 + 0.35, 12.0, FL + 1.2), (cx0 + 0.35, 12.0, FL + 1.22), 0.2, 14)
    cyl('g_bun', (cx0 + 0.35, 12.0, FL + 1.22), (cx0 + 0.35, 12.0, FL + 1.28), 0.16, 12); ball(GLASS, (cx0 + 0.35, 12.0, FL + 1.26), 0.21, sz=0.75, seg=12, rings=5)
    # back bar
    bx0, bx1 = KX + 0.12, KX + 0.75
    box('g_steel', (bx0, 5.5, FL), (bx1, 18.5, FL + 0.9), col=True); box('g_brushed', (bx0, 5.5, FL + 0.9), (bx1 + 0.03, 18.5, FL + 0.94))
    for k, y in enumerate((6.4, 9.0, 15.2, 17.6)):
        if k % 2 == 0:                               # coffee machines
            box('g_brushed', (bx0 + 0.08, y - 0.3, FL + 0.94), (bx1 - 0.08, y + 0.3, FL + 1.4)); box(BLACK, (bx1 - 0.08, y - 0.22, FL + 1.0), (bx1 - 0.06, y + 0.22, FL + 1.2))
            for dy in (-0.14, 0.14): cyl(GLASS, (bx1 + 0.02, y + dy, FL + 0.94), (bx1 + 0.02, y + dy, FL + 1.1), 0.07, 8); cyl('g_p_brown', (bx1 + 0.02, y + dy, FL + 0.95), (bx1 + 0.02, y + dy, FL + 1.04), 0.065, 8)
        else:                                        # a milkshake mixer and stacked cups
            box('g_p_green', (bx0 + 0.15, y - 0.12, FL + 0.94), (bx1 - 0.2, y + 0.12, FL + 1.45)); cyl('g_chrome', (bx1 - 0.15, y, FL + 0.98), (bx1 - 0.15, y, FL + 1.18), 0.045, 8)
            for j in range(3): cyl(WHITE, (bx0 + 0.2, y + 0.3 + 0.1 * j, FL + 0.94), (bx0 + 0.2, y + 0.3 + 0.1 * j, FL + 1.2), 0.04, 8)
    # ---- the kitchen behind its wall: a pass, a door gap, a range and a hood to look at
    wall((KX - 0.1, 4.0, 2.3), (KX + 0.1, 5.2, CEIL), WALL, col=False)                                  # the doorway's head
    # (2026-12-04: the gap has a door - a steel leaf of the world's that swings into the kitchen and shuts itself)
    put_door('steel', 's', 8, (KX, 4.0, FL), 90.0, 1.2, 2.3 - FL, 95.0, 0.8, 2.5, 'white')
    wall((KX - 0.1, 5.2, FL), (KX + 0.1, N, 1.15), 'g_subway'); wall((KX - 0.1, 5.2, 2.05), (KX + 0.1, N, CEIL), WALL)
    wall((KX - 0.1, 5.2, 1.15), (KX + 0.1, 7.6, 2.05), WALL); wall((KX - 0.1, 16.4, 1.15), (KX + 0.1, N, 2.05), WALL)
    wall((KX - 0.1, 2.9, FL), (KX + 0.1, 4.0, CEIL), WALL)
    box('g_brushed', (KX - 0.2, 7.6, 1.13), (KX + 0.3, 16.4, 1.17))                                       # the pass shelf
    for y in (9.0, 11.5, 14.0): plate(KX + 0.1, y, 1.17); box(WHITE, (KX + 0.12, y + 0.4, 1.17), (KX + 0.13, y + 0.55, 1.3))
    for y in (8.5, 12.0, 15.5): box('g_neon_r', (KX + 0.02, y - 0.3, 1.96), (KX + 0.06, y + 0.3, 2.0))   # heat lamps over the pass
    # (the menu over the pass: three boards in the fine-detail layer, make_station_detail.py)
    box('g_subway', (W + 0.012, 5.2, FL), (W + 0.026, N - 0.012, CEIL)); box('g_subway', (W + 0.012, N - 0.026, FL), (KX - 0.1, N - 0.012, CEIL))
    box('g_brushed', (W + 0.05, 7.0, FL), (W + 0.85, 16.5, FL + 0.9), col=True); box('g_brushed', (W + 0.026, 6.8, FL + 0.9), (W + 0.04, 16.7, 2.05))      # (and its splashback: brushed steel - shaders/metal_finish.glsl)                             # the cook line
    for y in (8.0, 9.2):
        box(BLACK, (W + 0.1, y - 0.5, FL + 0.9), (W + 0.8, y + 0.5, FL + 0.93))
        for (dx, dy) in ((0.28, -0.25), (0.28, 0.25), (0.62, -0.25), (0.62, 0.25)): cyl('g_steel', (W + dx, y + dy, FL + 0.93), (W + dx, y + dy, FL + 0.95), 0.1, 10)
    box('g_steel', (W + 0.1, 10.4, FL + 0.9), (W + 0.8, 12.6, FL + 0.94))                                  # the griddle
    for k in range(5): cyl('g_p_brown', (W + 0.3 + 0.1 * (k % 2), 10.7 + 0.4 * k, FL + 0.94), (W + 0.3 + 0.1 * (k % 2), 10.7 + 0.4 * k, FL + 0.96), 0.055, 8)
    for y in (13.4, 14.4): box('g_brushed', (W + 0.15, y - 0.3, FL + 0.9), (W + 0.75, y + 0.3, FL + 1.12)); cyl(BLACK, (W + 0.45, y, FL + 1.12), (W + 0.78, y, FL + 1.2), 0.012, 5)      # fryers
    box('g_brushed', (W + 0.02, 6.8, 2.05), (W + 1.1, 16.7, 2.5)); box('g_steel', (W + 0.02, 6.8, 2.5), (W + 0.7, 16.7, CEIL))                               # the hood
    cyl('g_p_brown', (W + 0.45, 8.0, FL + 0.95), (W + 0.45, 8.0, FL + 1.1), 0.12, 10); cyl('g_brushed_c', (W + 0.45, 9.45, FL + 0.95), (W + 0.45, 9.45, FL + 1.02), 0.14, 16); cyl('g_brushed_c', (W + 0.45, 11.9, FL + 0.94), (W + 0.45, 11.9, FL + 1.06), 0.17, 18); cyl(BLACK, (W + 0.45, 11.9, FL + 1.06), (W + 0.45, 11.9, FL + 1.085), 0.02, 6)
    box('g_brushed', (KX - 0.9, 17.0, FL), (KX - 0.15, 21.3, FL + 2.0), col=True)                             # fridges
    for y in (18.0, 20.2): box('g_steel', (KX - 0.92, y - 0.02, FL + 0.1), (KX - 0.9, y + 0.02, FL + 1.9))
    box('g_brushed_u', (W + 1.6, 19.2, FL), (KX - 1.2, 21.4, FL + 0.9), col=True); box('g_steel', (W + 1.9, 19.6, FL + 0.9), (W + 2.7, 21.0, FL + 0.92))            # a sink
    cyl('g_chrome', (W + 2.3, 21.2, FL + 0.9), (W + 2.3, 21.2, FL + 1.25), 0.02, 6)
    LIGHTS.append((W + 2.0, 12.0, 3.0))
    # ---- the wet rooms in the south-west corner: two doors, signs
    wall((W, 2.9, FL), (KX + 0.1, 3.1, CEIL), WALL)
    wall((KX - 0.1, PARTY + 0.12, FL), (KX + 0.1, -0.9, CEIL), WALL); wall((KX - 0.1, 0.1, FL), (KX + 0.1, 0.6, CEIL), WALL); wall((KX - 0.1, 1.6, FL), (KX + 0.1, 2.9, CEIL), WALL)
    for (a, b, lab) in ((-0.9, 0.1, 'W'), (0.6, 1.6, 'M')):
        wall((KX - 0.1, a, 2.15), (KX + 0.1, b, CEIL), WALL)
        # (2026-12-04: doors of the world's, with their signs: they open into the room)
        put_door('wc_w' if lab == 'W' else 'wc_m', 's', 8, (KX, a, FL), 90.0, b - a, 1.93, 95.0, 0.9, 3.0, 'white')
    # ---- the floor of the room: round tables, a jukebox, a gumball machine, plants
    for (x, y) in ((-14.4, 5.8), (-14.9, 10.6), (-14.4, 15.4), (-15.2, 19.6)):
        cyl('g_chrome', (x, y, FL), (x, y, FL + 0.03), 0.28, 14); cyl('g_chrome', (x, y, FL + 0.03), (x, y, FL + 0.72), 0.045, 8)
        cyl('g_chrome', (x, y, FL + 0.72), (x, y, FL + 0.74), 0.5, 20); cyl('g_table', (x, y, FL + 0.74), (x, y, FL + 0.77), 0.49, 20)
        collide((x - 0.42, y - 0.42, FL), (x + 0.42, y + 0.42, FL + 0.77))
        table_setting(x, y, FL + 0.77)
        for k in range(4):
            a = TAU * k / 4 + 0.6 + RNG.uniform(-0.2, 0.2)
            chair(x + 0.78 * math.sin(a), y - 0.78 * math.cos(a), a + RNG.uniform(-0.15, 0.15))       # (its back - local -y - away from the table: whoever sits on it faces the table)
            if RNG.random() < 0.5: plate(x + 0.3 * math.sin(a), y - 0.3 * math.cos(a), FL + 0.77)
    jx, jy = -16.5, PARTY + 0.5                                                                        # the jukebox, against the party wall
    # (the jukebox itself: tools/gasstation/make_station_detail.py jukebox() - the fine-detail layer; its collider stays here)
    collide((jx - 0.42, jy - 0.3, FL), (jx + 0.42, jy + 0.34, FL + 1.42))
    gx, gy = -9.3, 1.7                                                                                 # gumballs by the door
    cyl(RED, (gx, gy, FL), (gx, gy, FL + 0.05), 0.16, 10); cyl('g_chrome', (gx, gy, FL + 0.05), (gx, gy, FL + 0.8), 0.025, 6); box(RED, (gx - 0.1, gy - 0.1, FL + 0.8), (gx + 0.1, gy + 0.1, FL + 0.95))
    ball(GLASS, (gx, gy, FL + 1.1), 0.16, seg=10, rings=6)
    for k in range(16): ball(PRODUCTS[k % 5], (gx + RNG.uniform(-0.09, 0.09), gy + RNG.uniform(-0.09, 0.09), FL + 1.02 + RNG.uniform(0.0, 0.1)), 0.025, seg=5, rings=3)
    planter_box(-19.0, 3.4, -17.2, 4.0, FL, 0.5, inside=True); planter_box(-11.6, PARTY + 0.2, -9.6, PARTY + 0.7, FL, 0.5, inside=True)
    # ---- on the walls: frames, a clock, a neon in the window, the specials
    # THE BASE'S POSTERS. The diner is where the launch site's people eat: its walls carry what
    # the base pins up - recruiting, the anniversary, a party, the rules, its history, the
    # softball game, a lost cat. Ten at eye level along the party wall (the one over the
    # jukebox higher), eight in the band over the kitchen's pass, left and right of the menu.
    for k, (i, x) in enumerate(((0, -20.75), (2, -19.85), (6, -18.95), (7, -18.05), (3, -16.5), (4, -15.0),
                                (8, -11.95), (16, -11.05), (15, -10.15), (17, -9.25))):
        poster(i, x, PARTY + 0.12, 1.62 if i == 3 else 1.32, 'N')
    for i, y in ((1, 5.95), (11, 6.85), (5, 7.75), (13, 8.65), (9, 15.6), (10, 16.5), (12, 17.4), (14, 18.3)):
        poster(i, KX + 0.1, y, 2.24, 'E')
    cyl(WHITE, (-13.4, PARTY + 0.12, 2.7), (-13.4, PARTY + 0.15, 2.7), 0.24, 20); cyl(BLACK, (-13.4, PARTY + 0.115, 2.7), (-13.4, PARTY + 0.135, 2.7), 0.26, 20)
    box(BLACK, (-13.41, PARTY + 0.15, 2.7), (-13.39, PARTY + 0.155, 2.88)); box(BLACK, (-13.4, PARTY + 0.15, 2.69), (-13.28, PARTY + 0.155, 2.71))
    text('g_neon_r', 'OPEN', 0.34, (E + 0.05, 4.1, 2.45), 'E', depth=0.03)
    text('g_neon_b', 'COFFEE', 0.26, (E + 0.05, 13.5, 2.6), 'E', depth=0.03)
    # ceiling: light panels in rows, two fans
    for x in (-18.2, -14.6, -11.0):
        for y in (0.5, 5.0, 9.5, 14.0, 18.5): ceiling_panel(x, y)
    for (x, y) in ((-16.4, 7.5), (-16.4, 15.5)):
        cyl('g_steel', (x, y, CEIL), (x, y, CEIL - 0.3), 0.03, 6); cyl('g_steel', (x, y, CEIL - 0.3), (x, y, CEIL - 0.38), 0.1, 10)
        for k in range(4): obox('g_table', x, y, TAU * k / 4 + 0.3, (0.1, -0.07, CEIL - 0.36), (0.75, 0.07, CEIL - 0.345))
    for (x, y) in ((-12.0, 4.0), (-12.0, 11.0), (-12.0, 18.0), (-17.5, 12.0)): LIGHTS.append((x, y, 2.9))


# ------------------------------------------------------------------ the food mart
# THE GOODS are not modelled here any more: every shelf records where its goods stand
# (SHELVES -> gasstation.shelf) and the engine fills it from the goods kit (tools/shop/
# make_goods.py, src/engine/vk_engine/shop_goods.cpp). The old placeholder boxes are still
# "made" by gbox / gcyl / gobox, which draw nothing - so the seeded RNG is called exactly as
# before and the rest of the station's small disorder stays where it was.
SHELVES = []    # (kind, (ax, ay, az), (bx, by, bz), (ox, oy), depth, height): front edge a -> b, facing o


def gbox(*a, **k): pass
def gcyl(*a, **k): pass
def gobox(*a, **k): pass


def shelf(kind, a, b, o, depth, height):
    SHELVES.append((kind, a, b, o, depth, height))


def gondola(y, x0, x1):
    """A shelving run along X at y: a base, a spine, four shelves each side, full of goods."""
    box('g_steel', (x0, y - 0.45, FL), (x1, y + 0.45, FL + 0.14)); box(WHITE, (x0, y - 0.03, FL + 0.14), (x1, y + 0.03, FL + 1.62))
    for x in (x0, x1): box(WHITE, (x - 0.03, y - 0.44, FL + 0.14), (x + 0.03, y + 0.44, FL + 1.62))
    box(RED, (x0 - 0.035, y - 0.45, FL + 1.5), (x0 - 0.03, y + 0.45, FL + 1.62))
    collide((x0 - 0.04, y - 0.46, FL), (x1 + 0.04, y + 0.46, FL + 1.62))
    for lvl in range(4):
        z = FL + 0.16 + 0.37 * lvl
        for s in (-1.0, 1.0):
            d = 0.42 - 0.04 * lvl
            box(WHITE, (x0 + 0.03, y + s * 0.03, z - 0.02), (x1 - 0.03, y + s * d, z))
            box(YELLOW if lvl == 1 else WHITE, (x0 + 0.03, y + s * d, z - 0.035), (x1 - 0.03, y + s * (d + 0.006), z + 0.005))     # the price strip
            aisle = {-18.4: 'snacks', -14.8: 'grocery', -11.2: 'auto'}.get(round(y, 1), 'grocery')
            shelf(aisle, (x0 + 0.06, y + s * (d - 0.005), z), (x1 - 0.06, y + s * (d - 0.005), z), (0.0, s), d - 0.06, 0.33 if lvl < 3 else 0.36)
            x = x0 + 0.06
            while x < x1 - 0.2:
                w = RNG.uniform(0.09, 0.2); h = RNG.uniform(0.12, 0.3); g = RNG.choice(PRODUCTS)
                n = RNG.randrange(2, 5)
                for k in range(n):
                    if x + w > x1 - 0.05: break
                    if RNG.random() < 0.93:
                        if RNG.random() < 0.3: gcyl(g, (x + w * 0.5, y + s * (d - 0.09), z), (x + w * 0.5, y + s * (d - 0.09), z + h), w * 0.42, 6)
                        else: gbox(g, (x, y + s * (d - 0.17), z), (x + w - 0.012, y + s * (d - 0.03), z + h))
                    x += w
                x += RNG.uniform(0.0, 0.03)


def fridge(y0, y1):
    """A glass-doored drinks fridge on the west wall, from y0 to y1."""
    W = BX0 + 0.3
    box(BLACK, (W, y0, FL), (W + 0.72, y1, FL + 2.2)); box('g_fridge', (W + 0.06, y0 + 0.05, FL + 0.12), (W + 0.12, y1 - 0.05, FL + 2.08))
    for yy in (y0 + 0.05, y1 - 0.07): box('g_fridge', (W + 0.12, yy, FL + 0.12), (W + 0.7, yy + 0.02, FL + 2.08))
    box('g_light_c', (W + 0.62, y0 + 0.05, FL + 2.02), (W + 0.7, y1 - 0.05, FL + 2.08))
    quad2(GLASS, (W + 0.73, y0 + 0.04, FL + 0.14), (W + 0.73, y1 - 0.04, FL + 0.14), (W + 0.73, y1 - 0.04, FL + 2.06), (W + 0.73, y0 + 0.04, FL + 2.06))
    box('g_chrome', (W + 0.73, y1 - 0.12, FL + 0.9), (W + 0.77, y1 - 0.08, FL + 1.4)); box('g_brushed', (W + 0.72, y0, FL + 0.02), (W + 0.745, y1, FL + 0.14))
    box('g_brushed', (W + 0.722, y0, FL + 2.06), (W + 0.745, y1, FL + 2.2))                              # the frame round the glass door: brushed steel
    for yy in (y0, y1 - 0.04): box('g_brushed', (W + 0.722, yy, FL + 0.14), (W + 0.745, yy + 0.04, FL + 2.06))
    for lvl in range(5):
        z = FL + 0.16 + 0.37 * lvl
        box('g_chrome', (W + 0.08, y0 + 0.05, z - 0.012), (W + 0.68, y1 - 0.05, z))
        shelf('fridge', (W + 0.69, y0 + 0.07, z), (W + 0.69, y1 - 0.07, z), (1.0, 0.0), 0.58, 0.33 if lvl < 4 else 0.36)
        g = PRODUCTS[(lvl + int(y0 * 3)) % 7]
        y = y0 + 0.13
        while y < y1 - 0.1:
            for dx in (0.56, 0.42):
                gcyl(g, (W + dx, y, z), (W + dx, y, z + 0.2), 0.034, 6); gcyl(WHITE if lvl % 2 else g, (W + dx, y, z + 0.2), (W + dx, y, z + 0.27), 0.014, 5)
            y += 0.085
            if RNG.random() < 0.15: g = RNG.choice(PRODUCTS)
    collide((W, y0, FL), (W + 0.75, y1, FL + 2.2))


def mart():
    E = BX1 - 0.3; S = BY0 + 0.3; W = BX0 + 0.3
    for y in (-18.4, -14.8, -11.2): gondola(y, -22.2, -13.2)
    for k in range(6): fridge(-21.4 + 2.05 * k, -21.4 + 2.05 * (k + 1) - 0.05)
    text('g_p_blue', 'COLD DRINKS', 0.3, (W + 0.02, -15.2, 2.85), 'E', depth=0.012)
    # ---- the counter by the door, with everything a counter has
    box(CLAD, (-11.9, -8.2, FL), (-11.3, -3.2, FL + 1.0)); box(CLAD, (-11.9, -8.2, FL), (-9.2, -7.6, FL + 1.0))
    box('g_table', (-12.0, -8.3, FL + 1.0), (-11.2, -3.1, FL + 1.04)); box('g_table', (-12.0, -8.3, FL + 1.0), (-9.1, -7.5, FL + 1.04))
    box(RED, (-11.91, -8.21, FL + 0.6), (-11.9, -3.2, FL + 0.75))
    collide((-12.0, -8.3, FL), (-11.2, -3.1, FL + 1.04)); collide((-12.0, -8.3, FL), (-9.1, -7.5, FL + 1.04))
    box('g_steel', (-11.8, -5.9, FL + 1.04), (-11.35, -5.3, FL + 1.22)); box('g_lcd', (-11.75, -5.85, FL + 1.22), (-11.7, -5.35, FL + 1.5))                       # the till
    box(BLACK, (-11.7, -6.6, FL + 1.04), (-11.5, -6.4, FL + 1.12)); box('g_lcd', (-11.68, -6.58, FL + 1.12), (-11.52, -6.42, FL + 1.125))                         # card terminal
    box(GLASS, (-11.85, -4.9, FL + 1.04), (-11.4, -3.5, FL + 1.38))                                                                                              # a glass case of pastries
    for k in range(8): cyl('g_bun', (-11.7 + 0.13 * (k % 2), -4.75 + 0.17 * (k // 2) * 2, FL + 1.05), (-11.7 + 0.13 * (k % 2), -4.75 + 0.17 * (k // 2) * 2, FL + 1.1), 0.05, 8)
    for k in range(10):                             # sweets on the counter front, in a rack
        gbox(PRODUCTS[k % 7], (-12.08, -7.9 + 0.36 * k, FL + 0.3 + 0.0), (-12.0, -7.6 + 0.36 * k, FL + 0.42)); gbox(PRODUCTS[(k + 3) % 7], (-12.08, -7.9 + 0.36 * k, FL + 0.5), (-12.0, -7.6 + 0.36 * k, FL + 0.62))
    box('g_steel', (-12.09, -8.0, FL + 0.26), (-12.07, -4.3, FL + 0.66))
    for zz in (FL + 0.3, FL + 0.5): shelf('rack', (-12.1, -7.95, zz), (-12.1, -4.35, zz), (-1.0, 0.0), 0.06, 0.15)
    # the wall of small things behind the counter
    box('g_steel', (-11.0, PARTY - 0.5, FL), (-8.6, PARTY - 0.12, FL + 2.4), col=True)
    for lvl in range(6):
        z = FL + 1.05 + 0.22 * lvl
        shelf('wall', (-10.92, PARTY - 0.57, z), (-8.68, PARTY - 0.57, z), (0.0, -1.0), 0.07, 0.2)
        box(WHITE, (-10.95, PARTY - 0.52, z - 0.01), (-8.65, PARTY - 0.5, z))
        x = -10.9
        while x < -8.7:
            g = RNG.choice(PRODUCTS)
            for k in range(RNG.randrange(2, 6)):
                if x > -8.75: break
                gbox(g, (x, PARTY - 0.56, z), (x + 0.058, PARTY - 0.5, z + 0.1)); x += 0.062
            x += 0.01
    text(RED, 'PAY HERE', 0.22, (-10.0, PARTY - 0.53, FL + 2.48), 'S', depth=0.012)
    # ---- the coffee bar on the south wall
    box(WHITE, (-21.5, S, FL), (-12.5, S + 0.7, FL + 0.92), col=True); box('g_table', (-21.55, S, FL + 0.92), (-12.45, S + 0.75, FL + 0.96))
    box('g_subway', (-21.6, S + 0.012, FL + 0.96), (-12.4, S + 0.026, FL + 2.4))
    for k, x in enumerate((-20.6, -19.2)):          # bean-to-cup machines
        box(BLACK, (x - 0.3, S + 0.08, FL + 0.96), (x + 0.3, S + 0.6, FL + 1.7)); box('g_lcd', (x - 0.2, S + 0.6, FL + 1.4), (x + 0.2, S + 0.605, FL + 1.62))
        box('g_brushed_u', (x - 0.24, S + 0.6, FL + 0.98), (x + 0.24, S + 0.68, FL + 1.0)); box('g_brushed_u', (x - 0.31, S + 0.07, FL + 0.96), (x + 0.31, S + 0.6, FL + 0.98)); box('g_brushed_u', (x - 0.3, S + 0.595, FL + 1.0), (x + 0.3, S + 0.602, FL + 1.38)); cup(x, S + 0.63, FL + 1.0)
    for j in range(4):                              # stacked cups and lids
        for k in range(6): cyl(WHITE, (-18.3 + 0.13 * j, S + 0.3, FL + 0.96 + 0.035 * k), (-18.3 + 0.13 * j, S + 0.3, FL + 1.0 + 0.035 * k), 0.045, 8, r1=0.05)
    for k, g in enumerate(('g_p_red', 'g_p_blue', 'g_p_green')):     # slush machine
        x = -17.0 + 0.36 * k
        box(BLACK, (x - 0.16, S + 0.12, FL + 0.96), (x + 0.16, S + 0.55, FL + 1.15)); cyl(g, (x, S + 0.34, FL + 1.15), (x, S + 0.34, FL + 1.5), 0.14, 10); cyl(BLACK, (x, S + 0.34, FL + 1.5), (x, S + 0.34, FL + 1.54), 0.15, 10)
    box('g_brushed_u', (-15.6, S + 0.1, FL + 0.96), (-14.6, S + 0.6, FL + 1.12))                           # hot dog roller
    for k in range(6): cyl('g_p_brown', (-15.55, S + 0.16 + 0.075 * k, FL + 1.14), (-14.65, S + 0.16 + 0.075 * k, FL + 1.14), 0.022, 6)
    quad2(GLASS, (-15.65, S + 0.62, FL + 0.96), (-14.55, S + 0.62, FL + 0.96), (-14.55, S + 0.4, FL + 1.4), (-15.65, S + 0.4, FL + 1.4))
    box(WHITE, (-14.2, S + 0.1, FL + 0.96), (-13.5, S + 0.55, FL + 1.3)); box(BLACK, (-14.15, S + 0.55, FL + 1.0), (-13.75, S + 0.555, FL + 1.26))     # microwave
    text('g_p_brown', 'FRESH COFFEE', 0.28, (-17.0, S + 0.005, FL + 2.5), 'N', depth=0.012)
    # ---- by the entrance: a cash machine, papers, an ice-cream chest, a rack of maps
    box('g_p_blue', (E - 0.75, -20.6, FL), (E - 0.1, -19.8, FL + 1.75), col=True); box('g_lcd', (E - 0.76, -20.45, FL + 1.05), (E - 0.75, -19.95, FL + 1.4)); box('g_chrome', (E - 0.78, -20.4, FL + 0.82), (E - 0.75, -20.0, FL + 0.98))
    text(WHITE, 'ATM', 0.16, (E - 0.755, -20.2, FL + 1.5), 'W', depth=0.006)
    box(WHITE, (E - 1.3, -18.8, FL), (E - 0.15, -17.0, FL + 0.85), col=True); quad2(GLASS, (E - 1.28, -18.75, FL + 0.86), (E - 0.17, -18.75, FL + 0.86), (E - 0.17, -17.05, FL + 0.86), (E - 1.28, -17.05, FL + 0.86))
    for k in range(18): gbox(PRODUCTS[k % 7], (E - 1.2 + 0.26 * (k % 4), -18.65 + 0.33 * (k // 4), FL + 0.6), (E - 1.0 + 0.26 * (k % 4), -18.4 + 0.33 * (k // 4), FL + 0.72))
    shelf('chest', (E - 1.25, -18.72, FL + 0.6), (E - 0.2, -18.72, FL + 0.6), (0.0, -1.0), 1.6, 0.22)
    for k in range(4):                              # newspapers, in a wire rack inside the door
        box('g_steel', (E - 0.5, -9.6 + 0.0, FL + 0.2 + 0.32 * k), (E - 0.12, -8.6, FL + 0.22 + 0.32 * k)); box(WHITE, (E - 0.48, -9.55, FL + 0.22 + 0.32 * k), (E - 0.14, -8.65, FL + 0.3 + 0.32 * k))
        box(BLACK, (E - 0.47, -9.5, FL + 0.3 + 0.32 * k), (E - 0.3, -8.7, FL + 0.302 + 0.32 * k))
    collide((E - 0.5, -9.6, FL), (E - 0.12, -8.6, FL + 1.3))
    # a rotating rack of sunglasses and a stack of baskets by the door
    cyl('g_chrome', (-10.2, -14.6, FL), (-10.2, -14.6, FL + 1.7), 0.02, 6); cyl('g_chrome', (-10.2, -14.6, FL), (-10.2, -14.6, FL + 0.04), 0.22, 10)
    for k in range(24):
        a = TAU * (k % 6) / 6; z = FL + 0.6 + 0.26 * (k // 6)
        obox(BLACK, -10.2 + 0.2 * math.cos(a), -14.6 + 0.2 * math.sin(a), a + math.pi / 2, (-0.07, -0.01, z), (0.07, 0.01, z + 0.05))
    collide((-10.4, -14.8, FL), (-10.0, -14.4, FL + 1.7))
    for k in range(5): box(RED, (-9.4, -10.4, FL + 0.02 + 0.06 * k), (-8.9, -10.05, FL + 0.07 + 0.06 * k))
    # ---- an open chiller of sandwiches and salads against the party wall
    cx0, cx1, cy0, cy1 = -21.0, -15.2, PARTY - 0.95, PARTY - 0.14
    box(WHITE, (cx0, cy0, FL), (cx1, cy1, FL + 0.55), col=False); box(BLACK, (cx0, cy0, FL), (cx1, cy1, FL + 0.1)); box(WHITE, (cx0, cy1 - 0.08, FL + 0.55), (cx1, cy1, FL + 1.9))
    box(RED, (cx0 - 0.005, cy0 - 0.005, FL + 0.38), (cx1 + 0.005, cy0, FL + 0.52))
    for lvl in range(4):
        z = FL + 0.56 + 0.34 * lvl; d = 0.72 - 0.13 * lvl
        box('g_fridge', (cx0 + 0.03, cy1 - 0.08 - d, z - 0.012), (cx1 - 0.03, cy1 - 0.08, z))
        x = cx0 + 0.08
        while x < cx1 - 0.2:
            g = RNG.choice(PRODUCTS); w = RNG.uniform(0.11, 0.17)
            for k in range(RNG.randrange(2, 5)):
                if x + w > cx1 - 0.05: break
                if lvl < 2: obox(g, x + w * 0.5, cy1 - 0.08 - d + 0.1, 0.0, (-w * 0.45, -0.07, z), (w * 0.45, 0.07, z + 0.05)); obox(WHITE, x + w * 0.5, cy1 - 0.08 - d + 0.1, 0.0, (-w * 0.3, -0.05, z + 0.05), (w * 0.3, 0.05, z + 0.055))
                else: cyl(g, (x + w * 0.5, cy1 - 0.08 - d + 0.09, z), (x + w * 0.5, cy1 - 0.08 - d + 0.09, z + 0.2), 0.035, 6)
                x += w
            x += 0.02
    box('g_light_c', (cx0 + 0.03, cy1 - 0.3, FL + 1.86), (cx1 - 0.03, cy1 - 0.1, FL + 1.9))
    text('g_p_green', 'FRESH  TO  GO', 0.24, (0.5 * (cx0 + cx1), cy1 - 0.085, FL + 2.05), 'S', depth=0.012)
    collide((cx0, cy0, FL), (cx1, cy1, FL + 1.9))
    # ---- pallet displays of drinks near the front, each with a price on a pole
    for (px, py, ga, gb) in ((-10.0, -17.2, 'g_p_red', 'g_p_blue'), (-10.0, -12.4, 'g_p_green', 'g_p_orange'), (-13.0, -5.2, 'g_p_blue', 'g_p_yellow')):
        for j in range(3): box('g_wood', (px - 0.6, py - 0.5 + 0.42 * j, FL), (px + 0.6, py - 0.38 + 0.42 * j, FL + 0.1))
        for j in range(5): box('g_wood', (px - 0.6 + 0.27 * j, py - 0.5, FL + 0.1), (px - 0.48 + 0.27 * j, py + 0.46, FL + 0.125))
        for lvl in range(4):
            for i in range(3):
                for j in range(2):
                    if lvl == 3 and RNG.random() < 0.45: continue
                    g = ga if (i + j + lvl) % 2 == 0 else gb
                    x0 = px - 0.58 + 0.39 * i; y0 = py - 0.48 + 0.48 * j; z0 = FL + 0.125 + 0.26 * lvl
                    gbox(g, (x0, y0, z0), (x0 + 0.37, y0 + 0.45, z0 + 0.25)); gbox(WHITE, (x0 + 0.06, y0 - 0.002, z0 + 0.07), (x0 + 0.31, y0, z0 + 0.18))
        shelf('pallet', (px - 0.58, py - 0.48, FL + 0.125), (px + 0.58, py - 0.48, FL + 0.125), (0.0, -1.0), 0.94, 1.05)
        cyl('g_steel', (px + 0.62, py + 0.5, FL), (px + 0.62, py + 0.5, FL + 1.75), 0.012, 5); box(YELLOW, (px + 0.3, py + 0.49, FL + 1.4), (px + 0.94, py + 0.51, FL + 1.8))
        text(RED, '2 FOR 5', 0.13, (px + 0.62, py + 0.488, FL + 1.53), 'S', depth=0.006)
        collide((px - 0.6, py - 0.5, FL), (px + 0.6, py + 0.46, FL + 1.2))
    # ---- end caps on the shelving runs, facing the front
    for k, y in enumerate((-18.4, -14.8, -11.2)):
        x = -13.12
        box(WHITE, (x, y - 0.44, FL + 0.14), (x + 0.04, y + 0.44, FL + 1.62))
        for lvl in range(4):
            z = FL + 0.2 + 0.36 * lvl
            shelf('endcap', (x + 0.3, y - 0.41, z), (x + 0.3, y + 0.41, z), (1.0, 0.0), 0.24, 0.32)
            box(WHITE, (x + 0.04, y - 0.42, z - 0.02), (x + 0.3, y + 0.42, z))
            g = PRODUCTS[(k * 2 + lvl) % 7]
            for j in range(6): gbox(g, (x + 0.06, y - 0.4 + 0.135 * j, z), (x + 0.26, y - 0.29 + 0.135 * j, z + RNG.uniform(0.18, 0.28)))
        collide((x, y - 0.44, FL), (x + 0.3, y + 0.44, FL + 1.62))
    # ---- a door mat, a wet-floor sign, a stand of crisps by the counter
    box(BLACK, (E - 1.9, -13.1, FL), (E - 0.3, -10.9, FL + 0.012))
    quad2(YELLOW, (-12.75, -9.75, FL), (-12.45, -9.75, FL), (-12.6, -9.6, FL + 0.62), (-12.6, -9.6, FL + 0.62)); quad2(YELLOW, (-12.75, -9.45, FL), (-12.45, -9.45, FL), (-12.6, -9.6, FL + 0.62), (-12.6, -9.6, FL + 0.62))
    cyl('g_steel', (-12.4, -6.6, FL), (-12.4, -6.6, FL + 1.6), 0.014, 5)
    for lvl in range(5):
        for k in range(6):
            a = TAU * k / 6 + 0.3 * lvl
            gobox(PRODUCTS[(k + lvl) % 7], -12.4 + 0.16 * math.cos(a), -6.6 + 0.16 * math.sin(a), a + math.pi / 2, (-0.07, -0.02, FL + 0.3 + 0.27 * lvl), (0.07, 0.02, FL + 0.5 + 0.27 * lvl))
    collide((-12.6, -6.8, FL), (-12.2, -6.4, FL + 1.6))
    for lvl in range(5):
        for k in range(6):
            a = TAU * k / 6 + 0.3 * lvl; c, s_ = math.cos(a), math.sin(a)
            shelf('clip', (-12.4 + 0.19 * c + 0.07 * s_, -6.6 + 0.19 * s_ - 0.07 * c, FL + 0.3 + 0.27 * lvl), (-12.4 + 0.19 * c - 0.07 * s_, -6.6 + 0.19 * s_ + 0.07 * c, FL + 0.3 + 0.27 * lvl), (c, s_), 0.04, 0.24)
    # ---- back stock by the service door: stacks of cartons on the floor
    for (sy0, sy1) in ((-7.0, -4.9), (-4.6, -2.6)):
        shelf('stack', (-24.0, sy0, FL), (-24.0, sy1, FL), (1.0, 0.0), 1.55, 1.6)
        collide((-25.7, sy0, FL), (-24.0, sy1, FL + 1.3))
    # ceiling lights and signs over the aisles
    for x in (-22.5, -19.0, -15.5, -12.0):
        for y in (-19.8, -16.6, -13.0, -9.4, -5.6): ceiling_panel(x, y)
    for k, (y, lab) in enumerate(((-18.4, 'SNACKS'), (-14.8, 'GROCERY'), (-11.2, 'AUTO'))):
        box(WHITE, (-18.4, y - 0.02, 2.75), (-17.0, y + 0.02, 3.1)); text(RED, lab, 0.17, (-17.7, y - 0.025, 2.86), 'S', depth=0.006); text(RED, lab, 0.17, (-17.7, y + 0.025, 2.86), 'N', depth=0.006)
        for x in (-18.3, -17.1): cyl('g_steel', (x, y, 3.1), (x, y, CEIL), 0.006, 4, caps=False)
    for (x, y) in ((-20.0, -16.5), (-14.5, -16.5), (-17.0, -7.0), (-10.5, -6.0)): LIGHTS.append((x, y, 2.9))


# ------------------------------------------------------------------ round the site
def price_pylon(x, y):
    z = ASPH
    for dy in (-1.25, 1.25):
        box('g_steel', (x - 0.2, y + dy - 0.2, z), (x + 0.2, y + dy + 0.2, z + 9.2), col=True)
    box('g_conc', (x - 0.5, y - 1.8, z), (x + 0.5, y + 1.8, z + 0.35), col=True)
    box(RED, (x - 0.3, y - 1.7, z + 6.6), (x + 0.3, y + 1.7, z + 9.4))
    rows = (('UNLEADED', '1.59'), ('PREMIUM', '1.79'), ('DIESEL', '1.49'))
    for face, s in (('E', 1.0), ('W', -1.0), ):
        fx = x + s * 0.3
        text('g_neon_w', 'VIBE', 0.95, (fx + s * 0.005, y, z + 8.15), face, depth=0.05)
        text('g_neon_w', 'FUEL', 0.62, (fx + s * 0.005, y, z + 7.1), face, depth=0.05)
    for k, (lab, price) in enumerate(rows):
        z0 = z + 5.5 - 1.05 * k
        box(BLACK, (x - 0.26, y - 1.6, z0), (x + 0.26, y + 1.6, z0 + 0.95))
        for face, s in (('E', 1.0), ('W', -1.0)):
            fx = x + s * 0.262
            ya = y - s * 1.5
            text(WHITE, lab, 0.26, (fx, ya, z0 + 0.36), face, depth=0.02, align='LEFT')
            text('g_neon_g' if k < 2 else 'g_neon_y', price, 0.5, (fx, y + s * 0.85, z0 + 0.24), face, depth=0.03)
    box('g_p_blue', (x - 0.26, y - 1.6, z + 2.25), (x + 0.26, y + 1.6, z + 3.25))
    for face, s in (('E', 1.0), ('W', -1.0)):
        text(WHITE, 'DINER  SHOP', 0.34, (x + s * 0.262, y, z + 2.6), face, depth=0.02)
    LIGHTS.append((x + 1.5, y, z + 6.0))


def light_mast(x, y, arm=(-1.0, 0.0)):
    z = ASPH
    box('g_conc', (x - 0.3, y - 0.3, z), (x + 0.3, y + 0.3, z + 0.5), col=True)
    cyl('g_steel', (x, y, z + 0.5), (x, y, z + 8.0), 0.09, 10, r1=0.06)
    ax, ay = arm
    cyl('g_steel', (x, y, z + 7.9), (x + ax * 1.4, y + ay * 1.4, z + 8.1), 0.04, 6)
    obox('g_steel', x + ax * 1.6, y + ay * 1.6, math.atan2(ay, ax), (-0.45, -0.22, z + 8.02), (0.45, 0.22, z + 8.14))
    obox('g_lamp', x + ax * 1.6, y + ay * 1.6, math.atan2(ay, ax), (-0.4, -0.18, z + 8.0), (0.4, 0.18, z + 8.02))
    LIGHTS.append((x + ax * 1.6, y + ay * 1.6, z + 7.4))


def picnic_table(x, y, ang=0.0, z=WALK):
    obox('g_wood', x, y, ang, (-0.9, -0.38, z + 0.72), (0.9, 0.38, z + 0.77))
    for s in (-1.0, 1.0):
        obox('g_wood', x, y, ang, (-0.9, s * 0.62 - 0.14, z + 0.42), (0.9, s * 0.62 + 0.14, z + 0.46))
    for ex in (-0.7, 0.7):
        obox('g_steel', x, y, ang, (ex - 0.03, -0.76, z + 0.38), (ex + 0.03, 0.76, z + 0.42))
        obox('g_steel', x, y, ang, (ex - 0.03, -0.3, z), (ex + 0.03, 0.3, z + 0.04))
        obox('g_steel', x, y, ang, (ex - 0.03, -0.03, z), (ex + 0.03, 0.03, z + 0.72))
    c, s_ = abs(math.cos(ang)), abs(math.sin(ang))
    collide((x - 0.9 * c - 0.76 * s_, y - 0.9 * s_ - 0.76 * c, z), (x + 0.9 * c + 0.76 * s_, y + 0.9 * s_ + 0.76 * c, z + 0.77))


def parasol(x, y, g, z=WALK):
    cyl('g_conc', (x, y, z), (x, y, z + 0.1), 0.25, 10); cyl('g_steel', (x, y, z + 0.1), (x, y, z + 2.5), 0.022, 6)
    seg = 8
    for i in range(seg):
        a, b = TAU * i / seg, TAU * (i + 1) / seg
        pa = (x + 1.5 * math.cos(a), y + 1.5 * math.sin(a), z + 2.05); pb = (x + 1.5 * math.cos(b), y + 1.5 * math.sin(b), z + 2.05)
        gg = g if i % 2 == 0 else WHITE
        tri(gg, pa, pb, (x, y, z + 2.5)); tri(gg, pb, pa, (x, y, z + 2.5))


def site():
    # the price pylon at the north-east corner, by the road
    price_pylon(23.5, 31.0)
    # light masts
    light_mast(24.6, -30.0, (-1.0, 0.3)); light_mast(24.6, 20.0, (-1.0, 0.0)); light_mast(1.5, -33.0, (0.3, 1.0)); light_mast(1.5, 33.0, (0.3, -1.0))
    # ---- air, water and vacuum, at the south end of the forecourt
    ax, ay = 9.0, -29.5
    box('g_conc', (ax - 1.6, ay - 0.5, ASPH), (ax + 1.6, ay + 0.5, ASPH + 0.14), col=True)
    box('g_p_blue', (ax - 1.2, ay - 0.25, ASPH + 0.14), (ax - 0.5, ay + 0.25, ASPH + 1.6), col=True); box('g_lcd', (ax - 1.05, ay + 0.25, ASPH + 1.15), (ax - 0.65, ay + 0.255, ASPH + 1.4))
    text(WHITE, 'AIR', 0.2, (ax - 0.85, ay + 0.256, ASPH + 0.75), 'N', depth=0.008)
    tube(BLACK, [(ax - 0.5, ay, ASPH + 1.3), (ax - 0.3, ay + 0.1, ASPH + 1.5), (ax - 0.2, ay + 0.2, ASPH + 0.8), (ax - 0.35, ay + 0.3, ASPH + 0.3), (ax - 0.5, ay + 0.2, ASPH + 0.9)], 0.014, 5)
    cyl(YELLOW, (ax + 0.7, ay, ASPH + 0.14), (ax + 0.7, ay, ASPH + 1.5), 0.33, 14); cyl('g_steel', (ax + 0.7, ay, ASPH + 1.5), (ax + 0.7, ay, ASPH + 1.62), 0.35, 14)
    text(BLACK, 'VAC', 0.18, (ax + 0.7, ay + 0.335, ASPH + 0.9), 'N', depth=0.006)
    tube(BLACK, [(ax + 1.0, ay, ASPH + 1.3), (ax + 1.35, ay + 0.1, ASPH + 1.45), (ax + 1.45, ay + 0.2, ASPH + 0.6), (ax + 1.2, ay + 0.3, ASPH + 0.25)], 0.03, 6)
    collide((ax + 0.36, ay - 0.34, ASPH), (ax + 1.04, ay + 0.34, ASPH + 1.62))
    for bx in (ax - 1.9, ax + 1.9): bollard(bx, ay + 0.9)
    # ---- two car chargers at the south parking bays
    for y in (-23.3, -25.9):
        x = -3.3
        box(WHITE, (x - 0.18, y - 0.28, WALK), (x + 0.18, y + 0.28, WALK + 1.75), col=True); box('g_p_green', (x + 0.18, y - 0.28, WALK + 1.35), (x + 0.185, y + 0.28, WALK + 1.75))
        box('g_lcd', (x + 0.18, y - 0.16, WALK + 1.0), (x + 0.186, y + 0.16, WALK + 1.28))
        tube(BLACK, [(x + 0.18, y + 0.2, WALK + 0.9), (x + 0.4, y + 0.25, WALK + 0.7), (x + 0.42, y + 0.1, WALK + 0.3), (x + 0.25, y - 0.1, WALK + 0.45), (x + 0.19, y - 0.2, WALK + 0.85)], 0.018, 5)
    for i in range(3): box('g_line', (-3.9, -22.6 - 2.6 * i - 0.06, ASPH), (1.2, -22.6 - 2.6 * i + 0.06, ASPH + 0.05))
    box('g_p_green', (-3.8, -27.7, ASPH), (1.1, -22.7, ASPH + 0.03))
    # ---- along the front walk: ice, propane, papers, a bench, bins, planters
    ix, iy = BX1 + 0.05, -17.5                       # the ice freezer, against the mart's front
    box(WHITE, (ix, iy - 1.0, WALK), (ix + 0.85, iy + 1.0, WALK + 1.9), col=True); box('g_p_blue', (ix + 0.85, iy - 0.95, WALK + 1.35), (ix + 0.865, iy + 0.95, WALK + 1.85))
    text(WHITE, 'ICE', 0.36, (ix + 0.865, iy, WALK + 1.42), 'E', depth=0.015)
    for dy in (-0.5, 0.5): box('g_chrome', (ix + 0.85, iy + dy - 0.42, WALK + 0.2), (ix + 0.87, iy + dy + 0.42, WALK + 1.25)); box(BLACK, (ix + 0.87, iy + dy + 0.3, WALK + 0.7), (ix + 0.9, iy + dy + 0.34, WALK + 0.95))
    px, py = BX1 + 0.05, -7.2                        # propane cage
    box('g_steel', (px, py - 0.9, WALK), (px + 0.7, py + 0.9, WALK + 0.1), col=False)
    for k in range(13): box('g_steel', (px + 0.68, py - 0.9 + 0.15 * k, WALK + 0.1), (px + 0.7, py - 0.88 + 0.15 * k, WALK + 1.8))
    for z in (0.1, 0.95, 1.8): box('g_steel', (px, py - 0.9, WALK + z - 0.02), (px + 0.7, py + 0.9, WALK + z + 0.02))
    for lvl in range(2):
        for k in range(4):
            cy = py - 0.66 + 0.44 * k; cz = WALK + 0.12 + 0.85 * lvl
            cyl(WHITE, (px + 0.34, cy, cz), (px + 0.34, cy, cz + 0.42), 0.16, 10); ball(WHITE, (px + 0.34, cy, cz + 0.42), 0.16, sz=0.6, seg=10, rings=4); cyl('g_steel', (px + 0.34, cy, cz + 0.5), (px + 0.34, cy, cz + 0.58), 0.1, 8, caps=False)
    collide((px, py - 0.9, WALK), (px + 0.72, py + 0.9, WALK + 1.82))
    text(RED, 'PROPANE', 0.16, (px + 0.705, py, WALK + 1.84), 'E', depth=0.006)
    for k, g in enumerate(('g_p_blue', 'g_p_red', YELLOW)):        # newspaper boxes
        y = -3.4 + 0.62 * k
        box(g, (BX1 + 0.1, y - 0.26, WALK + 0.25), (BX1 + 0.58, y + 0.26, WALK + 1.1), col=True); cyl('g_steel', (BX1 + 0.34, y, WALK), (BX1 + 0.34, y, WALK + 0.25), 0.04, 6)
        quad2(GLASS, (BX1 + 0.585, y - 0.2, WALK + 0.6), (BX1 + 0.585, y + 0.2, WALK + 0.6), (BX1 + 0.585, y + 0.2, WALK + 1.02), (BX1 + 0.585, y - 0.2, WALK + 1.02))
    for y in (4.2, 13.6):                            # benches under the diner's windows
        box('g_wood', (BX1 + 0.15, y - 0.9, WALK + 0.42), (BX1 + 0.6, y + 0.9, WALK + 0.47)); box('g_wood', (BX1 + 0.1, y - 0.9, WALK + 0.55), (BX1 + 0.15, y + 0.9, WALK + 0.9))
        for dy in (-0.75, 0.75): box('g_steel', (BX1 + 0.12, y + dy - 0.03, WALK), (BX1 + 0.58, y + dy + 0.03, WALK + 0.42))
        collide((BX1 + 0.1, y - 0.9, WALK), (BX1 + 0.6, y + 0.9, WALK + 0.9))
    bin_(BX1 + 0.5, -14.6, WALK); bin_(BX1 + 0.5, 1.9, WALK); bin_(BX1 + 0.5, 21.0, WALK)
    planter_box(BX1 + 0.1, 7.0, BX1 + 0.75, 10.6, WALK); planter_box(BX1 + 0.1, 16.3, BX1 + 0.75, 19.9, WALK)
    planter_box(-5.2, -21.6, -4.3, -20.4, WALK, 0.5); planter_box(-5.2, 20.6, -4.3, 21.8, WALK, 0.5)
    # a rack with windscreen fluid and firewood bundles
    box('g_steel', (BX1 + 0.1, -9.9, WALK), (BX1 + 0.6, -8.5, WALK + 0.06), col=False)
    for k in range(8): box('g_p_blue', (BX1 + 0.14 + 0.24 * (k % 2), -9.85 + 0.34 * (k // 2), WALK + 0.06), (BX1 + 0.34 + 0.24 * (k % 2), -9.55 + 0.34 * (k // 2), WALK + 0.4)); cyl(WHITE, (BX1 + 0.24 + 0.24 * (k % 2), -9.7 + 0.34 * (k // 2), WALK + 0.4), (BX1 + 0.24 + 0.24 * (k % 2), -9.7 + 0.34 * (k // 2), WALK + 0.46), 0.03, 6)
    collide((BX1 + 0.1, -9.9, WALK), (BX1 + 0.6, -8.5, WALK + 0.46))
    # ---- the picnic terrace north of the diner
    for (x, y, a, g) in ((-22.0, 27.5, 0.1, RED), (-16.0, 30.5, -0.2, 'g_p_blue'), (-10.5, 27.0, 0.3, RED)):
        picnic_table(x, y, a); parasol(x + 1.4 * math.cos(a + 1.2), y + 1.4 * math.sin(a + 1.2), g)
    planter_box(PX0 + 0.3, 24.0, PX0 + 1.0, 35.0, WALK, 0.6); planter_box(-26.5, 34.9, -8.0, 35.6, WALK, 0.6)
    bin_(-7.0, 25.0, WALK)
    # a bike rack
    for k in range(4):
        x = -7.0; y = 29.0 + 0.6 * k
        tube('g_chrome', [(x - 0.35, y, WALK), (x - 0.35, y, WALK + 0.8), (x + 0.35, y, WALK + 0.8), (x + 0.35, y, WALK)], 0.02, 6)
    # ---- the bin store at the south-west: a slatted fence, two skips, crates
    sx0, sx1, sy0, sy1 = -27.0, -19.5, -35.0, -27.0
    for (a, b) in (((sx0, sy0), (sx1, sy0 + 0.08)), ((sx0, sy0), (sx0 + 0.08, sy1)), ((sx0, sy1 - 0.08), (sx0 + 3.0, sy1))):
        collide((a[0], a[1], WALK), (b[0], b[1], WALK + 2.0))
        horiz = (b[0] - a[0]) > (b[1] - a[1])
        n = int(((b[0] - a[0]) if horiz else (b[1] - a[1])) / 0.16)
        for k in range(n):
            if horiz: box('g_wood', (a[0] + 0.16 * k, a[1], WALK + 0.05), (a[0] + 0.16 * k + 0.13, b[1], WALK + 2.0))
            else: box('g_wood', (a[0], a[1] + 0.16 * k, WALK + 0.05), (b[0], a[1] + 0.16 * k + 0.13, WALK + 2.0))
    for k, g in enumerate(('g_p_green', 'g_p_blue')):
        x = sx0 + 1.4 + 2.6 * k
        box(g, (x - 1.0, sy0 + 0.6, WALK + 0.15), (x + 1.0, sy0 + 2.0, WALK + 1.25), col=True); box(BLACK, (x - 1.05, sy0 + 0.55, WALK + 1.25), (x + 1.05, sy0 + 2.05, WALK + 1.32))
        for (dx, dy) in ((-0.8, 0.8), (0.8, 0.8), (-0.8, 1.8), (0.8, 1.8)): cyl(BLACK, (x + dx, sy0 + dy - 0.05, WALK + 0.08), (x + dx, sy0 + dy + 0.05, WALK + 0.08), 0.08, 8)
    for k in range(7):                               # crates and a stack of pallets
        box(PRODUCTS[k % 4 + 1], (sx0 + 0.5 + 0.5 * (k % 3), sy1 - 1.6, WALK + 0.3 * (k // 3)), (sx0 + 0.95 + 0.5 * (k % 3), sy1 - 1.2, WALK + 0.28 + 0.3 * (k // 3)))
    for k in range(5):
        z = WALK + 0.15 * k
        for j in range(5): box('g_wood', (sx1 - 2.2, sy0 + 3.2 + 0.24 * j, z + 0.1), (sx1 - 1.0, sy0 + 3.34 + 0.24 * j, z + 0.125))
        for j in range(3): box('g_wood', (sx1 - 2.2 + 0.55 * j, sy0 + 3.2, z), (sx1 - 2.1 + 0.55 * j, sy0 + 4.3, z + 0.1))
    collide((sx1 - 2.2, sy0 + 3.2, WALK), (sx1 - 1.0, sy0 + 4.3, WALK + 0.75))
    # ---- on the back wall: meters, a gas pipe, a ladder to the roof, two gas bottles
    box('g_steel', (BX0 - 0.22, -2.0, 1.0), (BX0, -1.0, 2.2)); box('g_steel', (BX0 - 0.16, -0.6, 1.2), (BX0, 0.0, 1.9))
    tube(YELLOW, [(BX0 - 0.1, 2.0, WALK), (BX0 - 0.1, 2.0, 3.0), (BX0 - 0.1, 14.0, 3.0), (BX0 - 0.1, 14.0, 4.0)], 0.03, 6)
    for dy in (-0.25, 0.25): cyl('g_steel', (BX0 - 0.3, -16.0 + dy, WALK), (BX0 - 0.3, -16.0 + dy, PARA + 0.9), 0.02, 5)
    for k in range(17): cyl('g_steel', (BX0 - 0.3, -16.25, WALK + 0.35 + 0.33 * k), (BX0 - 0.3, -15.75, WALK + 0.35 + 0.33 * k), 0.015, 5)
    for dy in (0.0, 0.5): cyl('g_p_orange', (BX0 - 0.35, 4.0 + dy, WALK), (BX0 - 0.35, 4.0 + dy, WALK + 1.3), 0.17, 10); ball('g_p_orange', (BX0 - 0.35, 4.0 + dy, WALK + 1.3), 0.17, sz=0.5, seg=10, rings=4)
    collide((BX0 - 0.55, 3.8, WALK), (BX0, 4.75, WALK + 1.4))
    # ---- road signs at the apron: the way in, the way out
    for (y, lab) in ((11.5, 'IN'), (-11.5, 'OUT')):
        x = 24.8
        cyl('g_steel', (x, y, ASPH), (x, y, ASPH + 2.4), 0.04, 6); box('g_p_blue', (x - 0.04, y - 0.45, ASPH + 1.8), (x + 0.04, y + 0.45, ASPH + 2.4))
        text(WHITE, lab, 0.3, (x + 0.042, y, ASPH + 1.96), 'E', depth=0.01); text(WHITE, lab, 0.3, (x - 0.042, y, ASPH + 1.96), 'W', depth=0.01)
        collide((x - 0.05, y - 0.05, ASPH), (x + 0.05, y + 0.05, ASPH + 2.4))



# ------------------------------------------------------------------ for those who live here
def nav():
    E = BX1 - 0.3
    def node(name, x, y, z=FL): NODES.append((name, x, y, z))
    def link(*names):
        for a, b in zip(names[:-1], names[1:]): LINKS.append((a, b))
    def spot(kind, x, y, z, fx, fy): SPOTS.append((kind, x, y, z, fx, fy))
    # ---- seats: the booths (two a bench), the benches outside, the picnic tables
    for k in range(7):
        yc = 3.6 + 2.5 * k
        for sx in (E - 0.65, E - 1.7):
            SEATS.append(('booth', sx, yc - 0.74, FL + 0.46, 0.0, 1.0)); SEATS.append(('booth', sx, yc + 0.74, FL + 0.46, 0.0, -1.0))
    for y in (4.2, 13.6):
        for dy in (-0.5, 0.5): SEATS.append(('bench', BX1 + 0.4, y + dy, WALK + 0.47, 1.0, 0.0))
    for (x, y, a) in ((-22.0, 27.5, 0.1), (-16.0, 30.5, -0.2), (-10.5, 27.0, 0.3)):
        c, s = math.cos(a), math.sin(a)
        for side in (-1.0, 1.0):
            for along in (-0.45, 0.45):
                px, py = x + along * c - side * 0.62 * s, y + along * s + side * 0.62 * c
                SEATS.append(('picnic', px, py, WALK + 0.46, side * s, -side * c))
    # ---- the walk outside: along the front, to the terrace, across the forecourt at the diner's door
    for (nm, y) in (('w_s', -21.0), ('w_mart', -12.0), ('w_mid', -5.0), ('w_diner', 0.1), ('w_n', 12.0), ('w_ne', 23.0)): node(nm, -6.2, y, WALK)
    link('w_s', 'w_mart', 'w_mid', 'w_diner', 'w_n', 'w_ne')
    for (nm, x, y) in (('t_a', -10.5, 24.6), ('t_b', -16.0, 27.6), ('t_c', -22.0, 24.8), ('t_d', -13.0, 31.5)): node(nm, x, y, WALK)
    link('w_ne', 't_a', 't_b', 't_c'); link('t_b', 't_d'); link('t_a', 't_d')
    node('gap_w', -4.5, -0.4, WALK); node('gap_e', 2.2, -0.4, ASPH); link('w_diner', 'gap_w', 'gap_e')
    node('fc_n', 2.4, 8.0, ASPH); node('fc_s', 2.4, -8.0, ASPH); link('fc_n', 'gap_e', 'fc_s')
    for (nm, x) in (('l5', 5.6), ('l13', 13.0), ('l20', 20.6)):
        node(nm + '_n', x, 8.0, ASPH); node(nm + '_s', x, -8.0, ASPH); node(nm + '_c', x, 0.0, ASPH)
        link(nm + '_n', nm + '_c', nm + '_s')
    link('fc_n', 'l5_n', 'l13_n', 'l20_n'); link('fc_s', 'l5_s', 'l13_s', 'l20_s')
    node('air', 9.0, -28.2, ASPH); link('l13_s', 'air'); node('smoke', -6.6, -23.5, WALK); link('w_s', 'smoke')
    # where a driver stands to fill up, by the car stop of the same name
    for (nm, x, y, fx) in (('pump13a', 10.0, 2.4, -1.0), ('pump13b', 10.0, -2.4, -1.0), ('pump20a', 18.0, 2.4, -1.0), ('pump20b', 18.0, -2.4, -1.0)):
        node(nm, x, y + 0.9, ASPH); link(nm, nm[4:6].join(['l', '_c']))
        spot(nm, x, y + 0.9, ASPH, fx, -0.4)
    # ---- the mart
    node('m_door', -8.15, -12.0); node('m_in', -8.95, -12.0); node('m_x', -11.7, -11.0); link('w_mart', 'm_door', 'm_in', 'm_x')
    for (i, y) in enumerate((-20.0, -16.6, -13.0, -9.6)):
        node('a%dw' % i, -23.3, y); node('a%de' % i, -12.3, y); link('a%dw' % i, 'a%de' % i)
        for k in range(4):
            x = -21.0 + 2.4 * k + RNG.uniform(-0.3, 0.3)
            if i > 0: spot('browse', x, y + 0.55, FL, 0.0, 1.0)
            if i < 3: spot('browse', x + 0.9, y - 0.55, FL, 0.0, -1.0)
    link('a0w', 'a1w', 'a2w', 'a3w'); link('a0e', 'a1e', 'a2e', 'a3e'); link('m_x', 'a2e'); link('m_x', 'a3e')
    for k in range(5): spot('browse', -24.6, -20.4 + 2.05 * k, FL, -1.0, 0.0)             # at the fridges
    spot('browse', -19.9, -20.25, FL, 0.0, -1.0); spot('browse', -17.0, -20.25, FL, 0.0, -1.0)   # the coffee bar
    node('m_n', -17.0, -4.6); link('a3w', 'm_n'); link('a3e', 'm_n')
    spot('browse', -18.5, -3.3, FL, 0.0, 1.0); spot('browse', -16.2, -3.3, FL, 0.0, 1.0)          # the chiller
    node('till_c', -12.85, -7.5); link('a3e', 'till_c'); spot('pay', -12.85, -7.5, FL, 1.0, 0.25)
    spot('cashier', -10.5, -5.7, FL, -1.0, 0.0)
    node('pd_s', -13.4, -3.0); node('pd_n', -13.4, -1.0); link('m_n', 'pd_s', 'pd_n')
    # ---- the diner
    node('d_door', -8.15, 0.1); node('d_in', -9.5, 0.1); link('w_diner', 'd_door', 'd_in')
    node('d_a', -12.0, 1.1); link('d_in', 'd_a'); link('pd_n', 'd_a')
    prev = 'd_a'
    for k in range(7):
        nm = 'b%d' % k; node(nm, -11.5, 3.6 + 2.5 * k); link(prev, nm); prev = nm
    node('d_w', -16.9, 1.6); link('pd_n', 'd_w'); link('d_a', 'd_w')
    prev = 'd_w'
    for k in range(5):
        nm = 'c%d' % k; node(nm, -17.1, 5.0 + 3.4 * k); link(prev, nm); prev = nm
    node('k_out', -20.45, 4.6); link('c0', 'k_out'); node('k_in', -22.7, 4.6); link('k_out', 'k_in')
    prev = 'k_out'
    for k in range(4):
        nm = 'bar%d' % k; node(nm, -20.42, 6.2 + 3.7 * k); link(prev, nm); prev = nm
        spot('serve', -20.42, 6.2 + 3.7 * k, FL, 1.0, 0.0)
    node('k_a', -23.6, 7.5); node('k_b', -24.25, 11.5); link('k_in', 'k_a', 'k_b')
    spot('cook', -24.25, 9.0, FL, -1.0, 0.0); spot('cook', -24.25, 11.5, FL, -1.0, 0.0); spot('cook', -24.25, 14.0, FL, -1.0, 0.0)
    spot('host', -10.6, 1.4, FL, 1.0, -0.3)
    # ---- cars: the parking bays in front (nose in), the stops at the pumps, the ways in and out
    for i in range(16):
        y = -18.7 + 2.6 * i
        if -2.9 < y - 1.3 < 0.8 or y > 20.5 or i == 0: continue
        BAYS.append((-1.25, y, ASPH, -1.0, 0.0)); node('bay%d' % len(BAYS), 2.0, y, ASPH)
    for i in range(1, len(BAYS) + 1):
        by = [n for n in NODES if n[0] == 'bay%d' % i][0][2]
        link('bay%d' % i, 'fc_n' if by > 0 else 'fc_s')
    # (the ground east of the plot as the engine makes it - it lies BELOW the terrace south of the
    #  mouth: clamped at the terrace's level the cars drove out through the air - and the mouth's
    #  asphalt a hand above it, down to the road's own surface at the lane)
    def onroad(x, y):
        if x <= PX1: return (x, y, ASPH)
        d = road_x(y) - x
        return (x, y, ground_east(x, y) + (0.02 if d < ROAD_PAVED - 0.5 else 0.10))
    def way(name, pts): PATHS.append((name, [onroad(x, y) for (x, y) in pts]))
    rin = (road_x(16.0) - 1.9, 16.0); rout = (road_x(-17.0) - 1.9, -17.0)                  # on the road's near lane (it runs south)
    mouth_in = [rin, (road_x(9.0) - 4.6, 9.0), (31.5, 6.2), (26.5, 5.4)]
    mouth_out = [(26.5, -5.2), (31.5, -6.0), (road_x(-10.0) - 4.6, -10.0), rout]
    for (nm, x, turn) in (('13', 13.0, [(23.0, 8.4), (19.0, 10.8), (16.4, 10.8), (14.2, 9.8), (13.05, 7.2)]), ('20', 20.5, [(24.2, 8.4), (22.6, 9.3), (21.1, 8.4), (20.55, 6.4)])):
        way('in' + nm, mouth_in + turn + [(x, 2.4)])
        way('mid' + nm, [(x, 2.4), (x, -2.4)])
        back = [(x, -7.0), (14.6, -10.2), (18.0, -11.2), (22.6, -8.6)] if nm == '13' else [(x, -6.6), (21.3, -8.8), (23.4, -8.4)]
        way('out' + nm, [(x, -2.4)] + back + mouth_out)
        STOPS.append(('pump' + nm + 'a', x, 2.4, ASPH, 0.0, -1.0)); STOPS.append(('pump' + nm + 'b', x, -2.4, ASPH, 0.0, -1.0))
    way('inpark', mouth_in + [(23.0, 9.6), (19.0, 14.6), (8.5, 15.6), (4.6, 14.6), (3.3, 11.5)])
    way('aisle', [(3.3, 11.5), (3.3, -11.5)])
    way('outpark', [(3.3, -11.5), (4.2, -14.2), (7.0, -15.4), (18.0, -14.2), (23.2, -9.6)] + mouth_out)


def equipment_detail():
    """What makes the machines inside read as machines (2026-11-29): the tills' screens on arms
    with scanner, printer and drawer; the coffee machines' hoppers, spouts, buttons and drip
    trays; the cash machine's hood, keypad and slots; the slush machine's taps; the microwave's
    door and handle; handles and feet on the fridges; the kitchen's fryer baskets and knobs."""
    def till(x, y, z, sx):
        """A point of sale at (x, y) on a counter top at z; sx: +1 the customer stands toward +x."""
        box(BLACK, (x - 0.20, y - 0.24, z), (x + 0.20, y + 0.24, z + 0.11))                       # the cash drawer
        box('g_brushed', (x - 0.27, y - 0.31, z), (x + 0.27, y + 0.31, z + 0.006))                   # on a brushed steel plate
        box('g_chrome', (x + sx * 0.20 - 0.004, y - 0.06, z + 0.045), (x + sx * 0.20 + 0.004, y + 0.06, z + 0.065))
        cyl('g_steel', (x, y, z + 0.11), (x - sx * 0.04, y, z + 0.36), 0.022, 10)                 # the arm
        a = x - sx * 0.07
        box(BLACK, (min(a, a - sx * 0.03), y - 0.19, z + 0.26), (max(a, a - sx * 0.03), y + 0.19, z + 0.52))            # the cashier's screen
        box('g_lcd', (min(a - sx * 0.03, a - sx * 0.034), y - 0.17, z + 0.28), (max(a - sx * 0.03, a - sx * 0.034), y + 0.17, z + 0.50))
        b = x + sx * 0.02
        box(BLACK, (min(b, b + sx * 0.02), y - 0.10, z + 0.36), (max(b, b + sx * 0.02), y + 0.10, z + 0.50))            # the customer's display
        box('g_lcd', (min(b + sx * 0.02, b + sx * 0.024), y - 0.085, z + 0.375), (max(b + sx * 0.02, b + sx * 0.024), y + 0.085, z + 0.485))
        box('g_steel', (x - 0.07, y + 0.30, z), (x + 0.07, y + 0.44, z + 0.13))                   # the receipt printer
        box(WHITE, (x - 0.045, y + 0.34, z + 0.13), (x + 0.045, y + 0.345, z + 0.19))
        box(BLACK, (x + sx * 0.10 - 0.05, y - 0.46, z), (x + sx * 0.10 + 0.05, y - 0.36, z + 0.02))  # the scanner's foot, its neck, its head
        cyl(BLACK, (x + sx * 0.10, y - 0.41, z + 0.02), (x + sx * 0.10, y - 0.41, z + 0.16), 0.012, 8)
        box(BLACK, (x + sx * 0.10 - 0.035, y - 0.45, z + 0.16), (x + sx * 0.10 + 0.045, y - 0.37, z + 0.23))
        box('g_neon_r', (x + sx * 0.145, y - 0.44, z + 0.18), (x + sx * 0.149, y - 0.38, z + 0.21))
        box(BLACK, (x + sx * 0.16 - 0.045, y + 0.56, z), (x + sx * 0.16 + 0.045, y + 0.72, z + 0.06))  # the card terminal on its stand
        box('g_lcd', (x + sx * 0.16 - 0.035, y + 0.64, z + 0.06), (x + sx * 0.16 + 0.035, y + 0.71, z + 0.064))
        for k in range(12): box('g_chrome', (x + sx * 0.16 - 0.032 + 0.024 * (k % 3), y + 0.565 + 0.018 * (k // 3), z + 0.06), (x + sx * 0.16 - 0.014 + 0.024 * (k % 3), y + 0.578 + 0.018 * (k // 3), z + 0.066))

    def coffee(x, y, z, fx, fy, w=0.60, h=0.74):
        """Detail on a bean-to-cup machine whose front is at (x, y) facing (fx, fy), standing on z."""
        def at(u, d0, d1, z0, z1, g):          # a box u wide (centre offset), from d0 to d1 out of the front
            px, py = -fy, fx
            lo = (x + px * u[0] + fx * d0, y + py * u[0] + fy * d0, z + z0); hi = (x + px * u[1] + fx * d1, y + py * u[1] + fy * d1, z + z1)
            box(g, tuple(min(a, b) for a, b in zip(lo, hi)), tuple(max(a, b) for a, b in zip(lo, hi)))
        at((-w / 2 + 0.02, w / 2 - 0.02), 0.0, 0.012, 0.30, 0.34, 'g_chrome')                     # the outlet's bar
        for u in (-0.09, 0.09):
            px, py = -fy, fx
            cyl('g_chrome', (x + px * u + fx * 0.05, y + py * u + fy * 0.05, z + 0.24), (x + px * u + fx * 0.05, y + py * u + fy * 0.05, z + 0.31), 0.012, 8)
        at((-0.16, 0.16), 0.0, 0.10, 0.275, 0.33, BLACK)                                          # the spout head
        at((-w / 2 + 0.03, w / 2 - 0.03), 0.0, 0.16, 0.0, 0.03, 'g_steel')                        # the drip tray
        for k in range(7): at((-w / 2 + 0.06 + k * 0.07, -w / 2 + 0.085 + k * 0.07), 0.02, 0.15, 0.03, 0.034, BLACK)
        for k in range(6):                                                                        # six drink buttons round the screen
            u0 = -0.24 + 0.085 * k
            at((u0, u0 + 0.06), 0.0, 0.008, 0.36, 0.40, 'g_neon_w' if k != 2 else 'g_neon_g')
        at((-w / 2 + 0.04, -0.02), -0.30, -0.06, h, h + 0.20, BLACK)                              # two bean hoppers, smoked
        at((0.02, w / 2 - 0.04), -0.30, -0.06, h, h + 0.20, BLACK)
        at((-w / 2 + 0.03, w / 2 - 0.03), -0.32, -0.04, h + 0.20, h + 0.215, 'g_chrome')
        at((w / 2 - 0.10, w / 2 - 0.04), 0.0, 0.006, 0.05, 0.25, 'g_neon_b')                      # the water level's light

    # ---- the diner: the till on the counter, the two machines on the back bar, the kitchen
    till(-19.55, 5.92, FL + 1.07, 1.0)
    for y in (6.4, 15.2): coffee(-20.93, y, FL + 0.94, 1.0, 0.0, 0.60, 0.46)
    for y in (13.4, 14.4):                                                                         # fryer baskets with their handles, and the knobs
        for d in (-0.14, 0.14):
            box('g_steel', (-25.5, y + d - 0.10, FL + 1.12), (-25.2, y + d + 0.10, FL + 1.16)); cyl(BLACK, (-25.2, y + d, FL + 1.15), (-24.92, y + d, FL + 1.24), 0.012, 6)
    for k in range(14):
        yy = 7.3 + 0.66 * k
        cyl(BLACK, (-24.85, yy, FL + 0.80), (-24.82, yy, FL + 0.80), 0.028, 10); box('g_neon_r' if k % 5 == 0 else 'g_chrome', (-24.852, yy - 0.004, FL + 0.84), (-24.848, yy + 0.004, FL + 0.848))
    for y in (17.4, 19.55):                                                                        # the fridges' door handles and their feet
        box('g_steel', (-22.55, y, FL + 0.9), (-22.5, y + 0.04, FL + 1.5))
    # ---- the mart: the counter's till, the two machines of the coffee bar, slush taps, microwave, cash machine
    till(-11.58, -5.6, FL + 1.04, -1.0)
    S = BY0 + 0.3; E = BX1 - 0.3
    for x in (-20.6, -19.2): coffee(x, S + 0.60, FL + 0.96, 0.0, 1.0, 0.60, 0.74)
    for k in range(3):
        x = -17.0 + 0.36 * k
        box('g_chrome', (x - 0.02, S + 0.55, FL + 1.10), (x + 0.02, S + 0.60, FL + 1.20)); cyl(BLACK, (x, S + 0.59, FL + 1.20), (x, S + 0.66, FL + 1.27), 0.012, 6)
        box('g_steel', (x - 0.13, S + 0.55, FL + 0.96), (x + 0.13, S + 0.66, FL + 0.985))
        cyl('g_chrome', (x, S + 0.34, FL + 1.18), (x, S + 0.34, FL + 1.48), 0.02, 6)                # the auger's shaft, seen through the bowl
    box('g_chrome', (-13.72, S + 0.555, FL + 1.02), (-13.56, S + 0.56, FL + 1.24))                   # the microwave's panel, its handle, its feet
    box('g_lcd', (-13.70, S + 0.56, FL + 1.19), (-13.58, S + 0.562, FL + 1.23))
    box('g_steel', (-13.80, S + 0.555, FL + 1.02), (-13.77, S + 0.59, FL + 1.24))
    for k in range(6): box('g_steel', (-13.70 + 0.045 * (k % 3), S + 0.56, FL + 1.06 + 0.05 * (k // 3)), (-13.67 + 0.045 * (k % 3), S + 0.564, FL + 1.09 + 0.05 * (k // 3)))
    # the cash machine: a hood over the screen, side blinds, a keypad on a sloped shelf, card and cash slots, a light
    ax = E - 0.75
    box(BLACK, (ax - 0.10, -20.52, FL + 1.42), (ax, -19.88, FL + 1.46)); box(BLACK, (ax - 0.08, -20.52, FL + 1.02), (ax, -20.49, FL + 1.42)); box(BLACK, (ax - 0.08, -19.91, FL + 1.02), (ax, -19.88, FL + 1.42))
    box('g_steel', (ax - 0.16, -20.45, FL + 0.90), (ax, -19.95, FL + 0.98))
    for k in range(12): box('g_chrome', (ax - 0.14 + 0.03 * (k // 4), -20.36 + 0.07 * (k % 4), FL + 0.98), (ax - 0.12 + 0.03 * (k // 4), -20.31 + 0.07 * (k % 4), FL + 0.988))
    box(BLACK, (ax - 0.012, -20.08, FL + 0.99), (ax, -19.98, FL + 1.0)); box('g_neon_g', (ax - 0.016, -20.08, FL + 1.005), (ax, -19.98, FL + 1.012))
    box(BLACK, (ax - 0.012, -20.40, FL + 0.70), (ax, -20.0, FL + 0.74)); box('g_chrome', (ax - 0.018, -20.42, FL + 0.68), (ax, -19.98, FL + 0.70))
    box('g_neon_b', (ax - 0.02, -20.6, FL + 1.70), (ax, -19.8, FL + 1.74))


def services():
    """What runs under the ceiling (2026-11-29: it was a bare white sheet): the ceiling itself is
    a dark painted deck, and under it hang a supply duct with outlets, a spiral duct, two red
    sprinkler lines with heads, a cable tray, a pair of conduits - all on rods from the deck,
    in the gaps between the rows of light panels."""
    t = 0.25
    y0, y1 = BY0 + t + 0.1, BY1 - t - 0.1
    def rods(x, zt, step=2.6):
        y = y0 + 0.8
        while y < y1:
            cyl('g_steel', (x, y, zt), (x, y, CEIL), 0.006, 4, caps=False)
            y += step
    # the supply duct: a galvanised box, flanged every 1.5 m, an outlet grille every 4.4 m
    box('g_metal', (-13.75, y0, 3.08), (-13.05, y1, 3.42))
    y = y0 + 0.2
    while y < y1:
        box('g_chrome', (-13.78, y - 0.02, 3.06), (-13.02, y + 0.02, 3.44)); y += 1.5
    y = y0 + 2.2
    while y < y1 - 1.0:
        box('g_black', (-13.65, y - 0.25, 3.065), (-13.15, y + 0.25, 3.08)); y += 4.4
    rods(-13.78, 3.42); rods(-13.02, 3.42)
    # a spiral duct with its ribs
    cyl('g_metal', (-17.35, y0, 3.27), (-17.35, y1, 3.27), 0.16, 14)
    y = y0 + 0.3
    while y < y1:
        cyl('g_chrome', (-17.35, y, 3.27), (-17.35, y + 0.025, 3.27), 0.168, 14, caps=False); y += 0.6
    rods(-17.35, 3.43, 3.0)
    # sprinklers: two red lines, a head every 3 m
    for x in (-10.2, -20.9):
        cyl('g_red', (x, y0, 3.40), (x, y1, 3.40), 0.028, 8)
        y = y0 + 1.5
        while y < y1:
            cyl('g_chrome', (x, y, 3.30), (x, y, 3.38), 0.012, 6); cyl('g_chrome', (x, y, 3.285), (x, y, 3.30), 0.035, 8)
            y += 3.0
        rods(x, 3.43, 3.4)
    # the cable tray: two rails and rungs, cables lying in it
    for x in (-9.45, -9.15): box('g_metal', (x - 0.012, y0, 3.31), (x + 0.012, y1, 3.37))
    y = y0 + 0.2
    while y < y1:
        box('g_metal', (-9.45, y - 0.012, 3.31), (-9.15, y + 0.012, 3.325)); y += 0.45
    for (x, g) in ((-9.38, 'g_black'), (-9.31, 'g_black'), (-9.24, 'g_p_blue'), (-9.19, 'g_black')):
        cyl(g, (x, y0, 3.34), (x, y1, 3.34), 0.014, 5, caps=False)
    rods(-9.3, 3.37, 3.2)
    # conduits
    for x in (-21.5, -21.38, -21.26):
        cyl('g_chrome', (x, y0, 3.44), (x, y1, 3.44), 0.016, 6, caps=False)
    y = y0 + 1.0
    while y < y1:
        box('g_steel', (-21.56, y - 0.015, 3.42), (-21.2, y + 0.015, 3.47)); y += 2.4
    # cross runs over the party wall's side and the two ends: a duct branch and the sprinklers' feed
    for y in (PARTY + 0.6, y0 + 0.5, y1 - 0.5):
        cyl('g_red', (-20.9, y, 3.40), (-10.2, y, 3.40), 0.028, 8)
    for y in (PARTY - 4.0, PARTY + 9.0):
        cyl('g_metal', (-17.35, y, 3.27), (-13.75, y, 3.27), 0.12, 12)


ground()
canopy()
shell()
diner()
mart()
services()
equipment_detail()
site()
nav()

tris = sum(len(v) // 3 for v in G.values())
with MeshParts(os.path.join(PKG, 'gasstation.mesh')) as f:
    for g, v in G.items():
        if not v: continue
        f.group(g, len(v) // 3)
        for p, n, uv in v:
            f.write('%.4f %.4f %.4f %.3f %.3f %.3f %.4f %.4f\n' % (p.x, p.z, -p.y, n.x, n.z, -n.y, uv[0], uv[1]))
with open(os.path.join(OUT, 'station.doors'), 'w') as f:
    f.write('# the service station\'s doors (tools/gasstation/make_gasstation.py put_door; the format: src/engine/vk_engine/doors.cpp)\n')
    for t in DOORS: f.write(t + '\n')
with open(os.path.join(PKG, 'gasstation.col'), 'w') as f:
    f.write('# gasstation.mesh: colliders, lights, shelters, no-grass rectangles - game space (x east, y up, z south), from its origin\n')
    for lo, hi in COL:
        f.write('box %.3f %.3f %.3f %.3f %.3f %.3f\n' % (lo[0], lo[2], -hi[1], hi[0], hi[2], -lo[1]))
    for p in LIGHTS:      # (the rooms' lamps - west of x -8, under 3.2 m - are lit by day too: `lightin`, the manifest's `roomlights .. day`)
        f.write(('lightin %.3f %.3f %.3f 1.6\n' if (p[2] < 3.2 and p[0] < -8.0) else 'light %.3f %.3f %.3f\n') % (p[0], p[2], -p[1]))
    for (x0, y0, x1, y1, top) in SHELTERS:      # (14 m round them kept clear of snow: the forecourt is ploughed)
        f.write('shelter %.3f %.3f %.3f %.3f %.3f 14\n' % (x0, -y1, x1, -y0, top))
    for (x0, y0, x1, y1) in NOGRASS:
        f.write('nograss %.3f %.3f %.3f %.3f\n' % (x0, -y1, x1, -y0))
    for (x0, y0, x1, y1, h0, h1) in PADS:
        f.write('pad %.3f %.3f %.3f %.3f %.3f %.3f\n' % (x0, -y1, x1, -y0, h0, h1))
    for (x0, y0, x1, y1, z, inside, style) in PLANTERS:      # (src/engine/garden.h plants them)
        f.write('planter %.3f %.3f %.3f %.3f %.3f %s %s\n' % (x0, -y1, x1, -y0, z, 'in' if inside else 'out', style))
with open(os.path.join(OUT, 'gasstation.shelf'), 'w') as f:
    f.write('# gasstation: where the mart\'s goods stand (src/engine/vk_engine/shop_goods.cpp fills them from assets/shop/goods.kit) - game space (x east, y up, z south), from its origin\n')
    f.write('# shelf <kind> <front edge a: x y z> <front edge b: x y z> <facing: x z> <depth> <clear height>\n')
    for (k, a, b, o, d, h) in SHELVES:
        f.write('shelf %s %.3f %.3f %.3f %.3f %.3f %.3f %.4f %.4f %.3f %.3f\n' % (k, a[0], a[2], -a[1], b[0], b[2], -b[1], o[0], -o[1], d, h))
def yaw(fx, fy): return math.atan2(fx, fy)        # the game's yaw of a way of facing (0 = north, toward -z)
with open(os.path.join(OUT, 'gasstation.nav'), 'w') as f:
    f.write('# gasstation: where people sit, stand and walk and where cars park, stop and drive - game space (x east, y up, z south), from its origin\n')
    for s in SEATS:
        (k, x, y, z, fx, fy) = s[:6]
        aim = (' %.3f %.3f %.3f' % (s[6][0], s[6][2], -s[6][1])) if len(s) > 6 else ''      # (a stool: the counter's edge in front)
        f.write('seat %s %.3f %.3f %.3f %.4f%s\n' % (k, x, z, -y, yaw(fx, fy), aim))
    for (nm, x, y, z) in NODES: f.write('node %s %.3f %.3f %.3f\n' % (nm, x, z, -y))
    for (a, b) in LINKS: f.write('link %s %s\n' % (a, b))
    for (k, x, y, z, fx, fy) in SPOTS: f.write('spot %s %.3f %.3f %.3f %.4f\n' % (k, x, z, -y, yaw(fx, fy)))
    for (x, y, z, fx, fy) in BAYS: f.write('bay %.3f %.3f %.3f %.4f\n' % (x, z, -y, yaw(fx, fy)))
    for (nm, x, y, z, fx, fy) in STOPS: f.write('stop %s %.3f %.3f %.3f %.4f\n' % (nm, x, z, -y, yaw(fx, fy)))
    for (nm, pts) in PATHS:
        for (x, y, z) in pts: f.write('path %s %.3f %.3f %.3f\n' % (nm, x, z, -y))

col = bpy.data.collections.new('gasstation'); bpy.context.scene.collection.children.link(col)
for g, v in G.items():
    if not v: continue
    me = bpy.data.meshes.new('gs_' + g)
    me.from_pydata([tuple(p) for p, _, _ in v], [], [(i, i + 1, i + 2) for i in range(0, len(v), 3)])
    me.update()
    col.objects.link(bpy.data.objects.new('gs_' + g, me))
bpy.ops.wm.save_as_mainfile(filepath=os.path.join(OUT, 'gasstation.blend'))
print('GASSTATION', tris, 'triangles;', {g: len(v) // 3 for g, v in G.items()}, 'colliders', len(COL), 'lights', len(LIGHTS))
