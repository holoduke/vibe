# Builds the hospital beside the tower - a ward block with a helipad on its roof, an emergency
# wing with a drive-through ambulance bay under a canopy, the ambulance station (ten bays), a
# visitors' car park - in Blender and exports it for the game:
#   blender -b --python tools/hospital/make_hospital.py
# Output (assets/hospital/): hospital.mesh, hospital.col (the formats of tools/gasstation and
# tools/tower), hospital.blend.
#
# The plot (158 x 120 m, level; game: src/engine/terrain.h kHospitalRect - the tower's terrace
# runs on over it, terrain.cpp wm::tower / shaders/world_map.glsl wm_tower) lies north of the
# tower's and touches it; its own road comes in from the south highway at the east edge
# (src/engine/highway.cpp build_south_highway, "the hospital's road").
#   * west: the ward block, 59 x 41 m, seven floors of 4 m. Each floor, each bay of 2.7 m: a
#     white spandrel, a window set 22 cm into the wall whose room is drawn by the shader (the
#     tower's material g_t_window: uv = half a room a bay, the floor), its reveals, a mullion;
#     sun blades on the south face. The main entrance under a canopy on the south face.
#     On the roof: plant, a lift overrun and the HELIPAD - a deck of 22 m on posts, its circle,
#     its H, edge lights, a safety shelf, a stair, a windsock.
#   * east of it: the emergency wing, two floors. Its east face opens on the AMBULANCE BAY: a
#     drive-through lane under a canopy whose fascia carries the lit EMERGENCY sign; sliding
#     doors behind it.
#   * north-east: the AMBULANCE STATION - a shed of ten bays, each with its number, lights and
#     a charging post; the ambulances stand in it facing out. An apron before it.
#   * south: the visitors' car park; between it and the buildings a plaza.
#   * east: the gate to the road; an island with the sign pylon (a red cross, EMERGENCY).
# THE MEDICS' WAYS (hospital.col, read by vk_engine/medic_world.cpp for npc/medic.h): the ten
# bays (`bay`), the way from the apron out to the gate (`out`), the way in from the gate to the
# stop under the canopy (`in`, `stop`), the doors the paramedics carry the stretcher through
# (`door`), the lane from the stop back to the apron (`apron`).
#
# The helpers (tri, quad, box, rbox, cyl, sculpt, text, collide ...) are the service station's.
# Blender space: X east, Y north, Z up. Game space: x = X, y = Z, z = -Y.
# Origin: the middle of the plot, at the level of the terrace (the paving's top: 66 m).
import bpy, bmesh, math, os, random
from mathutils import Vector

bpy.ops.wm.read_factory_settings(use_empty=True)
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
OUT = os.path.join(ROOT, 'assets', 'hospital')
os.makedirs(OUT, exist_ok=True)
TAU = 2.0 * math.pi

exec(open(os.path.join(ROOT, 'tools', 'doors', 'door_lib.py')).read())       # (put_door, door_room: the doors of the world, 2026-12-04)
# PAINT (2026-12-11; engine/paint.h): the markings on the ground - the car park's bays, the disabled bays, the entry road's
# line, stop line and SLOW, the ambulance lane's edges, stop bar and AMBULANCES ONLY, the station's bay lines and numbers
# - are hospital.paint, projected onto the paving by the engine, no longer triangles of the model. (The helipad's
# markings on the roof stay in the model.)
exec(open(os.path.join(ROOT, 'tools', 'paint', 'paint_lib.py')).read())
def hp_rect(x0, y0, x1, y1, z, colour, **o):
    p_rect(x0, -y1, x1, -y0, z, colour, **o)          # (Blender's plan (X, Y) -> the package frame (x, -z))
def hp_text(body, size, pos, colour):
    # (letters lying on the ground read from the south, as text(.., 'U'): Blender's capitals are 0.69 x size tall)
    p_text((pos[0], pos[2], -(pos[1] + 0.345 * size)), 0.0, 0.69 * size, colour, body)
G = {}          # material -> [(p, n, uv)] three per triangle
COL = []        # (lo, hi) boxes the player collides with
LIGHTS = []     # points
LIGHTS_IN = []  # lamps of rooms one can walk into: on by day too (`lightin`, 2026-12-04)
SHELTERS = []   # (x0, y0, x1, y1, top)
NOGRASS = []    # (x0, y0, x1, y1)
PADS = []       # (x0, y0, x1, y1, h at x0, h at x1)
NAV = []        # lines of the medics' ways (game space, written as they are)
RNG = random.Random(41)
PLANTERS = []   # (x0, y0, x1, y1, soil z, inside, style): beds the game plants (src/engine/garden.h)
PLANTS = []     # (kind, x, y, z, height): single plants the game grows there

_src = open(os.path.join(ROOT, 'tools', 'gasstation', 'make_gasstation.py'), encoding='utf-8').read()
_a = _src.index('# ------------------------------------------------------------------ geometry helpers')
_b = _src.index('# ------------------------------------------------------------------ the measures')
exec(compile(_src[_a:_b], 'gasstation_helpers', 'exec'))
STRUCT.update({'g_t_window', 'g_t_spandrel', 'g_t_frame', 'g_t_stone', 'g_white', 'g_red', 'g_yellow', 'g_neon_r', 'g_neon_w', 'g_neon_g'})


def quv(g, pts, uvs, n=None):
    """A quad with its own texture coordinates (a, b, c, d counter-clockwise from outside)."""
    a, b, c, d = [Vector(p) for p in pts]
    fn = (b - a).cross(c - a)
    if fn.length < 1e-10: fn = (c - a).cross(d - a)
    fn.normalize()
    nn = fn if n is None else Vector(n).normalized()
    L = G.setdefault(g, [])
    for i in (0, 1, 2, 0, 2, 3):
        L.append(([a, b, c, d][i], nn, uvs[i]))


def nav(kind, x, y, z, *more):
    """A point of the medics' ways, given in Blender space, written in game space."""
    NAV.append('%s %.3f %.3f %.3f%s' % (kind, x, z, -y, ''.join(' %.4f' % m for m in more)))


# ------------------------------------------------------------------ the measures
ASPH, WALK = 0.06, 0.16
DEEP = -0.7                                   # the slabs reach this far down: the ground lies 45 cm under the paving
PX0, PX1, PY0, PY1 = -79.0, 79.0, -60.0, 60.0 # the plot
FLOOR = 4.0                                   # a storey (the room shader's room is 4 m high)
BAY = 2.7                                     # a window bay: half a room of the shader (5.4 m)
NFL = 7                                       # the ward block's floors
WX0, WY0 = -74.0, 8.0
WX1, WY1 = WX0 + 22 * BAY, WY0 + 15 * BAY     # -14.6, 48.5
WTOP = NFL * FLOOR                            # 28 m
EX0, EY0 = WX1, WY0 + 2 * BAY                 # the emergency wing: abuts the ward block's east face
EX1, EY1 = EX0 + 13 * BAY, EY0 + 10 * BAY     # 20.5, 40.4
ETOP = 2 * FLOOR
LANE = 28.5                                   # the ambulance lane's middle (X) under the canopy
CAN_X1, CAN_Y0, CAN_Y1, CAN_Z = 36.0, EY0 + 1.0, EY1 - 1.0, 5.2
SHX0, SHX1, SHY0, SHY1 = 30.0, 72.0, 46.0, 58.0   # the ambulance station
NBAYS = 10
SH_Z = 4.6
HX, HY, HZ, HR = -44.0, 0.5 * (WY0 + WY1), WTOP + 1.7, 11.0      # the helipad: middle, deck top, half size


# ------------------------------------------------------------------ a facade
def facade(p0, p1, nb, floors, skip=lambda i, f: False, blades=False, ground=None, fins=False, balcony=lambda i, f: False):
    """A face of a block from p0 to p1 (Blender XY, counter-clockwise seen from above, so the
    outside is to the right of the way p0 -> p1), nb bays, `floors` storeys from the ground.
    skip(i, f): leave that bay (another block stands against it); ground(i): what the ground
    floor's bay is instead of a window ('door', 'glass') or None."""
    p0, p1 = Vector((p0[0], p0[1], 0.0)), Vector((p1[0], p1[1], 0.0))
    t = (p1 - p0) / nb
    tu = t.normalized()
    n = Vector((tu.y, -tu.x, 0.0))
    up = Vector((0, 0, 1))
    D = 0.42                                    # how deep the window sits (a deep reveal: the wall reads thick)
    M = 0.09                                    # half a mullion
    room0 = RNG.randint(0, 4000)                # (rooms of each face numbered apart: no two faces alike)
    for f in range(floors):
        z0, z1 = f * FLOOR, (f + 1) * FLOOR
        zs = z0 + 0.95                          # the spandrel's top
        zh = z1 - 0.30                          # the window's head
        for i in range(nb):
            if skip(i, f): continue
            a = p0 + t * i; b = a + t
            g0 = ground(i) if (ground and f == 0) else None
            if g0 == 'door' or g0 == 'glass':
                # a shop front: glass from 10 cm to 3.4 m between frames, a band over it
                a1, b1 = a + tu * M, b - tu * M
                if g0 == 'door':        # (the doorway: the leaves are the door kit's - auto_entry() below; glass over the track)
                    if ground(i - 1) == 'door': a1 = a
                    if ground(i + 1) == 'door': b1 = b
                    quad2('g_glass', a1 + up * 2.84 - n * 0.06, b1 + up * 2.84 - n * 0.06, b1 + up * 3.4 - n * 0.06, a1 + up * 3.4 - n * 0.06)
                else: quad2('g_glass', a1 + up * 0.10 - n * 0.06, b1 + up * 0.10 - n * 0.06, b1 + up * 3.4 - n * 0.06, a1 + up * 3.4 - n * 0.06)
                quad('g_t_frame', a1 + up * 3.4, b1 + up * 3.4, b1 + up * 3.55, a1 + up * 3.55)
                quad('g_white', a + up * 3.55, b + up * 3.55, b + up * z1, a + up * z1)
                quad('g_t_frame', a1 + up * 3.4 - n * 0.06, b1 + up * 3.4 - n * 0.06, b1 + up * 3.4, a1 + up * 3.4)
                if g0 == 'glass':
                    quad('g_t_frame', a1, b1, b1 + up * 0.10, a1 + up * 0.10)
                    m = (a + b) * 0.5
                    box('g_t_frame', tuple(m - tu * 0.03 - n * 0.08), tuple(m + tu * 0.03 + up * 3.4))
                if not (g0 == 'door' and ground(i - 1) == 'door'): box('g_t_frame', tuple(a - tu * M - n * 0.10), tuple(a + tu * M + n * 0.14 + up * z1))
                continue
            # the spandrel and the band over the window, in the face
            quad('g_white', a + up * z0, b + up * z0, b + up * zs, a + up * zs)
            quad('g_white', a + up * zh, b + up * zh, b + up * z1, a + up * z1)
            # the opening: between the mullions, D deep; the window at the back of it
            a1, b1 = a + tu * M, b - tu * M
            ad, bd = a1 - n * D, b1 - n * D
            room = room0 + i
            u0 = room * 0.5 + 0.5 * (M / BAY); u1 = room * 0.5 + 0.5 * (1.0 - M / BAY)
            v0 = f + (zs - z0) / FLOOR; v1 = f + (zh - z0) / FLOOR
            quv('g_t_window', [ad + up * zs, bd + up * zs, bd + up * zh, ad + up * zh], [(u0, v0), (u1, v0), (u1, v1), (u0, v1)])
            quad('g_white', a1 + up * zs, a1 + up * zh, ad + up * zh, ad + up * zs)        # the jambs
            quad('g_white', b1 + up * zh, b1 + up * zs, bd + up * zs, bd + up * zh)
            quad('g_white', a1 + up * zh, b1 + up * zh, bd + up * zh, ad + up * zh)        # the head
            quad('g_t_frame', ad + up * zs, bd + up * zs, b1 + up * zs + n * 0.04, a1 + up * zs + n * 0.04)      # the sill, a little proud
            quad('g_t_frame', a1 + up * (zs - 0.05) + n * 0.04, b1 + up * (zs - 0.05) + n * 0.04, b1 + up * zs + n * 0.04, a1 + up * zs + n * 0.04)
            # a frame round the glass, and a transom: the window in two lights
            for (pa, pb) in ((ad + up * (zh - 0.06), bd + up * zh), (ad + up * zs, bd + up * (zs + 0.06)), (ad + up * (zs + 1.9), bd + up * (zs + 1.95))):
                quad('g_t_frame', pa + n * 0.03, Vector((pb.x, pb.y, pa.z)) + n * 0.03, pb + n * 0.03, Vector((pa.x, pa.y, pb.z)) + n * 0.03)
            mm = (ad + bd) * 0.5
            quad('g_t_frame', mm - tu * 0.03 + n * 0.03 + up * zs, mm + tu * 0.03 + n * 0.03 + up * zs, mm + tu * 0.03 + n * 0.03 + up * zh, mm - tu * 0.03 + n * 0.03 + up * zh)
            # the mullion at the bay's first edge: a fin 14 cm proud, chamfered
            for (da, wa, db, wb) in ((0.0, -M, 0.10, -M), (0.10, -M, 0.14, -0.04), (0.14, -0.04, 0.14, 0.04), (0.14, 0.04, 0.10, M), (0.10, M, 0.0, M)):
                quad('g_clad', a + n * da + tu * wa + up * z0, a + n * db + tu * wb + up * z0, a + n * db + tu * wb + up * z1, a + n * da + tu * wa + up * z1)
            # a bronze surround proud of the wall round every window: head, jambs, a deep sill
            box('g_t_frame', tuple(a1 - tu * 0.07 + up * (zh - 0.02)), tuple(b1 + tu * 0.07 + n * 0.20 + up * (zh + 0.10)))
            box('g_t_frame', tuple(a1 - tu * 0.07 + up * (zs - 0.10)), tuple(b1 + tu * 0.07 + n * 0.26 + up * zs))
            box('g_t_frame', tuple(a1 - tu * 0.07 + up * zs), tuple(a1 + n * 0.20 + up * (zh - 0.02)))
            box('g_t_frame', tuple(b1 + up * zs), tuple(b1 + tu * 0.07 + n * 0.20 + up * (zh - 0.02)))
            if balcony(i, f):
                # a balcony: a slab on two brackets, a glass balustrade in a steel frame, a handrail
                box('g_conc', tuple(a - tu * 0.02 + up * (z0 - 0.05)), tuple(b + tu * 0.02 + n * 1.70 + up * (z0 + 0.18)))
                for e in (a + tu * 0.25, b - tu * 0.25):
                    box('g_steel', tuple(e - tu * 0.06 + up * (z0 - 0.55)), tuple(e + tu * 0.06 + n * 1.5 + up * (z0 - 0.05)))
                quad2('g_glass', a + n * 1.62 + up * (z0 + 0.18), b + n * 1.62 + up * (z0 + 0.18), b + n * 1.62 + up * (z0 + 1.05), a + n * 1.62 + up * (z0 + 1.05))
                for (pa, pb) in ((a, a + n * 1.62), (b, b + n * 1.62)):
                    quad2('g_glass', pa + n * 0.45 + up * (z0 + 0.18), pb + up * (z0 + 0.18), pb + up * (z0 + 1.05), pa + n * 0.45 + up * (z0 + 1.05))
                cyl('g_steel', tuple(a + n * 1.64 + up * (z0 + 1.08)), tuple(b + n * 1.64 + up * (z0 + 1.08)), 0.03, 8)
                for k in range(5):
                    e = a + (b - a) * (k / 4.0) + n * 1.64
                    cyl('g_steel', tuple(e + up * (z0 + 0.18)), tuple(e + up * (z0 + 1.08)), 0.018, 6)
            # sun blades over the window (the south face)
            if blades:
                for zk in (zh + 0.05, zs + 1.95):
                    pa = a1 + up * zk; pb = b1 + up * zk
                    quad('g_t_frame', pa + n * 0.02 + up * 0.05, pb + n * 0.02 + up * 0.05, pb + n * 0.62 + up * 0.03, pa + n * 0.62 + up * 0.03)
                    quad('g_t_frame', pb + n * 0.02, pa + n * 0.02, pa + n * 0.62, pb + n * 0.62)
                    quad('g_t_frame', pa + n * 0.62, pb + n * 0.62, pb + n * 0.62 + up * 0.03, pa + n * 0.62 + up * 0.03)
        # the slab's edge between floors: a band 6 cm proud
        if f > 0:
            quad('g_conc', p0 + n * 0.06 + up * (z0 - 0.12), p1 + n * 0.06 + up * (z0 - 0.12), p1 + n * 0.06 + up * (z0 + 0.12), p0 + n * 0.06 + up * (z0 + 0.12))
            quad('g_conc', p0 + n * 0.06 + up * (z0 + 0.12), p1 + n * 0.06 + up * (z0 + 0.12), p1 + up * (z0 + 0.12), p0 + up * (z0 + 0.12))
    # deep aluminium fins at every mullion from the first floor to the roof (the east and west faces: the low sun)
    if fins:
        for i in range(nb + 1):
            a = p0 + t * i
            if any(skip(min(i, nb - 1), f) for f in range(floors)): continue
            box('g_metal', tuple(a - tu * 0.035 + n * 0.14 + up * FLOOR), tuple(a + tu * 0.035 + n * 0.85 + up * (floors * FLOOR - 0.2)))
            for f in range(1, floors):
                box('g_metal', tuple(a - tu * 0.05 + n * 0.80 + up * (f * FLOOR - 0.04)), tuple(a + tu * 0.05 + n * 0.90 + up * (f * FLOOR + 0.04)))
    # the last mullion, at the face's end
    for (da, wa, db, wb) in ((0.0, -M, 0.10, -M), (0.10, -M, 0.14, -0.04), (0.14, -0.04, 0.14, 0.04), (0.14, 0.04, 0.10, M), (0.10, M, 0.0, M)):
        quad('g_clad', p1 + n * da + tu * wa, p1 + n * db + tu * wb, p1 + n * db + tu * wb + up * floors * FLOOR, p1 + n * da + tu * wa + up * floors * FLOOR)


def parapet(x0, y0, x1, y1, z, h=1.1, t=0.35):
    for (a, b) in (((x0 - 0.1, y0 - 0.1), (x1 + 0.1, y0 + t)), ((x0 - 0.1, y1 - t), (x1 + 0.1, y1 + 0.1)),
                   ((x0 - 0.1, y0 + t), (x0 + t, y1 - t)), ((x1 - t, y0 + t), (x1 + 0.1, y1 - t))):
        box('g_white', (a[0], a[1], z), (b[0], b[1], z + h))
        box('g_metal', (a[0] - 0.02, a[1] - 0.02, z + h), (b[0] + 0.02, b[1] + 0.02, z + h + 0.06))      # the coping


def roof_deck(x0, y0, x1, y1, z):
    box('g_roof', (x0, y0, z - 0.3), (x1, y1, z))


# ------------------------------------------------------------------ doors (2026-12-04)
INF = 0.22                                    # a floor indoors (2 cm over the walk before the door)
ROOM_H = 3.5


def auto_entry(c, tu, n, z):
    """An automatic entrance in two door bays of a facade(): c the middle of the doorway on the face's line,
    tu along the face, n outward. Fixed glass at both sides, the track at 2.7 m, two sliding leaves of the door
    kit (`slide_tall`) that part in the middle."""
    c, tu, n = Vector((c[0], c[1], 0.0)), Vector((tu[0], tu[1], 0.0)), Vector((n[0], n[1], 0.0))
    up = Vector((0, 0, 1)); g = c - n * 0.06; half = BAY - 0.09
    def cbox(p, q): collide((min(p.x, q.x), min(p.y, q.y), min(p.z, q.z)), (max(p.x, q.x), max(p.y, q.y), max(p.z, q.z)))
    for (a, b) in ((-half, -1.4), (1.4, half)):
        quad2('g_glass', g + tu * a + up * z, g + tu * b + up * z, g + tu * b + up * 2.7, g + tu * a + up * 2.7)
        box('g_t_frame', tuple(g + tu * a - n * 0.05 + up * (z - 0.04)), tuple(g + tu * b + n * 0.05 + up * (z + 0.06)))
        cbox(g + tu * a - n * 0.12, g + tu * b + n * 0.12 + up * 3.6)
    for s in (-1.4, 1.4): box('g_t_frame', tuple(g + tu * (s - 0.04) - n * 0.05 + up * z), tuple(g + tu * (s + 0.04) + n * 0.05 + up * 2.7))
    box('g_t_frame', tuple(g - tu * half - n * 0.18 + up * 2.7), tuple(g + tu * half + n * 0.06 + up * 2.84))
    cbox(g - tu * half - n * 0.12 + up * 2.7, g + tu * half + n * 0.12 + up * 3.6)
    box('g_black', tuple(c - tu * 1.5 + n * 0.1 + up * WALK), tuple(c + tu * 1.5 + n * 1.3 + up * (WALK + 0.012)))      # (a mat before it)
    m = g - n * 0.12
    put_pair('slide_tall', 'l', AUTO | NPC, (m.x, m.y, z), math.degrees(math.atan2(tu.y, tu.x)), 1.4, 2.68, 1.36, 0.9, 0, 'white')


def solid_but(lo, hi, hole_lo, hole_hi, g=None):
    """The box lo..hi as colliders (and, with g, as drawn boxes) with the box hole_lo..hole_hi left out
    (a room inside a block that was one solid)."""
    (x0, y0, z0), (x1, y1, z1) = lo, hi
    (a0, b0, c0), (a1, b1, c1) = hole_lo, hole_hi
    a0, b0, c0, a1, b1, c1 = max(a0, x0), max(b0, y0), max(c0, z0), min(a1, x1), min(b1, y1), min(c1, z1)
    parts = [((x0, y0, z0), (a0, y1, z1)), ((a1, y0, z0), (x1, y1, z1)), ((a0, y0, z0), (a1, b0, z1)), ((a0, b1, z0), (a1, y1, z1)),
             ((a0, b0, z0), (a1, b1, c0)), ((a0, b0, c1), (a1, b1, z1))]
    for (p, q) in parts:
        if q[0] - p[0] < 0.01 or q[1] - p[1] < 0.01 or q[2] - p[2] < 0.01: continue
        if g: box(g, p, q, col=True)
        else: collide(p, q)


def seats_row(x, y, n, face):
    """A row of n waiting-room seats on a beam, along X from x, facing face (+1 = +Y)."""
    box('g_metal', (x, y - 0.04, INF + 0.34), (x + 0.6 * n, y + 0.04, INF + 0.40))
    for k in (0, n):
        box('g_metal', (x + 0.6 * k - 0.03 - (0.0 if k == 0 else 0.03), y - 0.22, INF), (x + 0.6 * k + 0.03 - (0.0 if k == 0 else 0.03), y + 0.22, INF + 0.34))
    for k in range(n):
        x0 = x + 0.6 * k + 0.04
        box('g_seat', (x0, y - 0.24, INF + 0.40), (x0 + 0.52, y + 0.24, INF + 0.46))
        ya, yb = sorted((y - face * 0.24, y - face * 0.30))
        box('g_seat', (x0, ya, INF + 0.46), (x0 + 0.52, yb, INF + 0.92))
    collide((x, y - 0.3, 0.0), (x + 0.6 * n, y + 0.3, INF + 0.9))


# ------------------------------------------------------------------ the ward block
def ward():
    # the faces: south (with the entrance), east (the wing against floors 0 and 1), north, west
    entrance = lambda i: 'door' if i in (10, 11) else ('glass' if 8 <= i <= 13 else None)
    facade((WX0, WY0), (WX1, WY0), 22, NFL, blades=True, ground=entrance, balcony=lambda i, f: 2 <= f <= 5 and i % 6 in (1, 2) and not 7 <= i <= 14)
    facade((WX1, WY0), (WX1, WY1), 15, NFL, skip=lambda i, f: f < 2 and 2 <= i < 12, fins=True)
    facade((WX1, WY1), (WX0, WY1), 22, NFL, balcony=lambda i, f: 1 <= f <= 5 and i % 7 == 3)
    facade((WX0, WY1), (WX0, WY0), 15, NFL, fins=True)
    roof_deck(WX0, WY0, WX1, WY1, WTOP)
    parapet(WX0, WY0, WX1, WY1, WTOP)
    # THE LOBBY (2026-12-04: the entrance was glass on a solid block, a revolving drum that did not turn). A room
    # 16 x 9 m behind the six glazed bays: automatic doors, a mat, the reception, rows of seats, and at the back
    # the double doors to the wards - locked: staff only.
    L0, L1, LY1 = WX0 + 8 * BAY + 0.1, WX0 + 14 * BAY - 0.1, WY0 + 9.0
    solid_but((WX0 - 0.2, WY0 - 0.2, 0.0), (WX1 + 0.2, WY1 + 0.2, WTOP + 1.2), (L0, WY0 - 0.3, -1.0), (L1, LY1, ROOM_H + 0.1))
    cxe = WX0 + 11 * BAY
    for (a, b) in ((L0 - 0.1, cxe - BAY), (cxe + BAY, L1 + 0.1)): collide((a, WY0 - 0.2, 0.0), (b, WY0 + 0.1, ROOM_H + 0.1))       # (the glazed bays beside the doors)
    auto_entry((cxe, WY0), (1, 0), (0, -1), INF)
    box('g_t_marble', (L0, WY0 - 0.06, DEEP), (L1, LY1, INF)); PADS.append((L0, WY0 - 0.06, L1, LY1, INF, INF))
    box('g_white', (L0, WY0 + 0.02, ROOM_H), (L1, LY1, ROOM_H + 0.1))
    box('g_wall', (L0 - 0.1, WY0 + 0.1, INF), (L0, LY1, ROOM_H)); box('g_wall', (L1, WY0 + 0.1, INF), (L1 + 0.1, LY1, ROOM_H))
    wx = cxe + 4.0                                       # the ward doors' middle, in the back wall
    box('g_wall', (L0 - 0.1, LY1, INF), (wx - 0.98, LY1 + 0.1, ROOM_H)); box('g_wall', (wx + 0.98, LY1, INF), (L1 + 0.1, LY1 + 0.1, ROOM_H))
    box('g_wall', (wx - 0.98, LY1, INF + 2.14), (wx + 0.98, LY1 + 0.1, ROOM_H))
    box('g_t_frame', (wx - 1.04, LY1 - 0.03, INF), (wx - 0.96, LY1 + 0.02, INF + 2.18)); box('g_t_frame', (wx + 0.96, LY1 - 0.03, INF), (wx + 1.04, LY1 + 0.02, INF + 2.18))
    box('g_t_frame', (wx - 1.04, LY1 - 0.03, INF + 2.12), (wx + 1.04, LY1 + 0.02, INF + 2.20))
    box('g_black', (wx - 0.96, LY1 + 0.06, INF), (wx + 0.96, LY1 + 0.1, INF + 2.14))                 # (what shows behind the leaves' glass: the dark of a corridor)
    put_pair('ward', 's', LOCKED, (wx, LY1 - 0.01, INF), 0.0, 0.95, 2.1, 95.0, 1.0, 0, 'white')
    text('g_t_frame', 'WARDS', 0.20, (wx, LY1 - 0.02, INF + 2.45), 'S', depth=0.02)
    text('g_red', 'STAFF ONLY', 0.11, (wx, LY1 - 0.02, INF + 2.28), 'S', depth=0.015)
    # the reception: a long white desk with a stone top before a lit wall, its name over it
    rx = cxe - 3.6
    box('g_white', (rx - 2.6, LY1 - 2.6, INF), (rx + 2.6, LY1 - 2.0, INF + 1.05), col=True)
    box('g_t_stone', (rx - 2.7, LY1 - 2.7, INF + 1.05), (rx + 2.7, LY1 - 1.9, INF + 1.10))
    box('g_light', (rx - 2.5, LY1 - 2.62, INF + 0.02), (rx + 2.5, LY1 - 2.60, INF + 0.10))
    box('g_light', (rx - 2.4, LY1 - 0.04, INF + 1.5), (rx + 2.4, LY1, INF + 2.6))
    text('g_t_frame', 'RECEPTION', 0.26, (rx, LY1 - 0.06, INF + 2.85), 'S', depth=0.02)
    for k in range(2):
        box('g_black', (rx - 1.5 + 2.4 * k, LY1 - 2.35, INF + 1.10), (rx - 0.9 + 2.4 * k, LY1 - 2.30, INF + 1.48))      # (screens on the desk)
    # the seats: three rows west, a row east; planters; lights in the ceiling
    for k in range(3): seats_row(L0 + 1.0, WY0 + 2.2 + 1.5 * k, 6, 1.0)
    seats_row(L1 - 4.6, WY0 + 2.2, 6, 1.0)
    for (px, py) in ((L0 + 0.6, WY0 + 0.9), (L1 - 0.6, WY0 + 0.9), (L1 - 0.6, LY1 - 0.7)):
        box('g_t_stone', (px - 0.35, py - 0.35, INF), (px + 0.35, py + 0.35, INF + 0.7), col=True)
    for kx in range(3):
        for ky in range(2):
            lx, ly = L0 + (L1 - L0) * (kx + 0.5) / 3.0, WY0 + 2.2 + 4.4 * ky
            box('g_light', (lx - 0.6, ly - 0.3, ROOM_H - 0.03), (lx + 0.6, ly + 0.3, ROOM_H))
        LIGHTS_IN.append((L0 + (L1 - L0) * (kx + 0.5) / 3.0, WY0 + 4.5, ROOM_H - 0.6))
    SHELTERS.append((WX0, WY0, WX1, WY1, WTOP))
    # the hospital's name over the south face, lit; a red cross at the corner
    text('g_neon_w', 'HOSPITAL', 2.1, (0.5 * (WX0 + WX1) + 6.0, WY0 - 0.12, WTOP - 3.05), 'S', depth=0.10)
    box('g_white', (WX1 - 9.0, WY0 - 0.30, WTOP - 3.6), (WX1 - 2.6, WY0 - 0.02, WTOP - 0.6))
    box('g_neon_r', (WX1 - 6.55, WY0 - 0.40, WTOP - 3.3), (WX1 - 5.05, WY0 - 0.25, WTOP - 0.9))
    box('g_neon_r', (WX1 - 7.0, WY0 - 0.40, WTOP - 2.85), (WX1 - 4.6, WY0 - 0.25, WTOP - 1.35))
    # the main entrance: a glass canopy on two steel frames, lit; the doors are in ward(): auto_entry
    ex0, ex1 = WX0 + 8 * BAY, WX0 + 14 * BAY
    quad2('g_glass', (ex0, WY0 - 6.0, 4.15), (ex1, WY0 - 6.0, 4.15), (ex1, WY0, 4.35), (ex0, WY0, 4.35))
    for x in (ex0 + 0.3, ex1 - 0.3, 0.5 * (ex0 + ex1)):
        box('g_steel', (x - 0.08, WY0 - 6.1, 4.0), (x + 0.08, WY0, 4.15))
    for x in (ex0 + 0.3, ex1 - 0.3):
        cyl('g_steel', (x, WY0 - 5.6, WALK), (x, WY0 - 5.6, 4.05), 0.11, 12)
        collide((x - 0.15, WY0 - 5.75, 0.0), (x + 0.15, WY0 - 5.45, 4.0))
    box('g_lamp_can', (ex0 + 1.0, WY0 - 4.0, 3.92), (ex1 - 1.0, WY0 - 3.8, 4.0))
    LIGHTS.append((0.5 * (ex0 + ex1), WY0 - 3.0, 3.6))
    text('g_t_frame', 'MAIN ENTRANCE', 0.42, (0.5 * (ex0 + ex1), WY0 - 6.12, 4.2), 'S', depth=0.03)
    # on the roof: plant, a lift overrun, ducts, vents
    box('g_conc', (WX1 - 16.0, WY0 + 4.0, WTOP), (WX1 - 9.0, WY0 + 10.0, WTOP + 4.2), col=True)
    for k in range(3):
        x = WX0 + 3.0 + k * 5.2
        rbox('g_metal', (x, WY1 - 9.0, WTOP), (x + 4.2, WY1 - 2.5, WTOP + 2.4), 0.06)
        for j in range(2):
            cyl('g_steel', (x + 1.05 + 2.1 * j, WY1 - 5.75, WTOP + 2.4), (x + 1.05 + 2.1 * j, WY1 - 5.75, WTOP + 2.75), 0.85, 20)
            cyl('g_black', (x + 1.05 + 2.1 * j, WY1 - 5.75, WTOP + 2.75), (x + 1.05 + 2.1 * j, WY1 - 5.75, WTOP + 2.76), 0.8, 20, caps=True)
    tube('g_metal', [(WX0 + 5.0, WY1 - 9.0, WTOP + 0.55), (WX0 + 5.0, WY1 - 11.5, WTOP + 0.55), (WX0 + 20.0, WY1 - 11.5, WTOP + 0.55), (WX0 + 20.0, WY0 + 15.0, WTOP + 0.55), (WX1 - 16.0, WY0 + 7.0, WTOP + 0.55)], 0.4, 10)
    for k in range(8):
        x = WX1 - 4.0 - 2.5 * k
        cyl('g_metal', (x, WY1 - 3.0, WTOP), (x, WY1 - 3.0, WTOP + 1.2), 0.18, 10)
        cyl('g_metal', (x, WY1 - 3.0, WTOP + 1.2), (x, WY1 - 3.0, WTOP + 1.35), 0.30, 10, r1=0.05)


# ------------------------------------------------------------------ the helipad
def helipad():
    x0, x1, y0, y1 = HX - HR, HX + HR, HY - HR, HY + HR
    box('g_conc', (x0, y0, HZ - 0.30), (x1, y1, HZ))
    box('g_steel', (x0 - 0.05, y0 - 0.05, HZ - 0.55), (x1 + 0.05, y1 + 0.05, HZ - 0.30))
    for i in range(4):
        for j in range(4):
            x = x0 + 1.0 + (x1 - x0 - 2.0) * i / 3.0; y = y0 + 1.0 + (y1 - y0 - 2.0) * j / 3.0
            cyl('g_steel', (x, y, WTOP), (x, y, HZ - 0.55), 0.16, 10)
            for (dx, dy) in ((1, 0), (0, 1)):
                if (i < 3 and dx) or (j < 3 and dy):
                    nx = x + dx * (x1 - x0 - 2.0) / 3.0; ny = y + dy * (y1 - y0 - 2.0) / 3.0
                    cyl('g_steel', (x, y, WTOP + 0.2), (nx, ny, HZ - 0.6), 0.05, 6)
    # the markings: the touchdown circle (yellow), the H (white), the edge line
    zm = HZ + 0.004
    for k in range(48):
        a0, a1 = TAU * k / 48, TAU * (k + 1) / 48
        def P(a, r): return (HX + r * math.cos(a), HY + r * math.sin(a), zm)
        quad('g_yellow', P(a0, 6.0), P(a1, 6.0), P(a1, 6.9), P(a0, 6.9))
    box('g_white', (HX - 2.2, HY - 3.0, HZ), (HX - 1.4, HY + 3.0, zm))
    box('g_white', (HX + 1.4, HY - 3.0, HZ), (HX + 2.2, HY + 3.0, zm))
    box('g_white', (HX - 1.4, HY - 0.4, HZ), (HX + 1.4, HY + 0.4, zm))
    for (a, b) in (((x0 + 0.3, y0 + 0.3), (x1 - 0.3, y0 + 0.6)), ((x0 + 0.3, y1 - 0.6), (x1 - 0.3, y1 - 0.3)),
                   ((x0 + 0.3, y0 + 0.6), (x0 + 0.6, y1 - 0.6)), ((x1 - 0.6, y0 + 0.6), (x1 - 0.3, y1 - 0.6))):
        box('g_white', (a[0], a[1], HZ), (b[0], b[1], zm))
    # edge lights (green), floodlights at two corners
    for k in range(20):
        s, f = k // 5, (k % 5) / 5.0
        pts = [(x0 + 0.15 + (x1 - x0 - 0.3) * f, y0 + 0.15), (x1 - 0.15, y0 + 0.15 + (y1 - y0 - 0.3) * f),
               (x1 - 0.15 - (x1 - x0 - 0.3) * f, y1 - 0.15), (x0 + 0.15, y1 - 0.15 - (y1 - y0 - 0.3) * f)]
        px, py = pts[s]
        cyl('g_neon_g', (px, py, HZ), (px, py, HZ + 0.14), 0.07, 8)
    for (px, py) in ((x0 + 0.4, y0 + 0.4), (x1 - 0.4, y1 - 0.4)):
        cyl('g_steel', (px, py, HZ), (px, py, HZ + 0.9), 0.04, 6)
        box('g_lamp', (px - 0.2, py - 0.12, HZ + 0.9), (px + 0.2, py + 0.12, HZ + 1.1))
        LIGHTS.append((px, py, HZ + 1.3))
    # the safety shelf: a steel frame 1.5 m wide round the deck, a little lower, with a mesh of bars
    for side in range(4):
        for k in range(23):
            f = k / 22.0
            if side == 0: p, d = (x0 + (x1 - x0) * f, y0), (0.0, -1.0)
            elif side == 1: p, d = (x1, y0 + (y1 - y0) * f), (1.0, 0.0)
            elif side == 2: p, d = (x1 - (x1 - x0) * f, y1), (0.0, 1.0)
            else: p, d = (x0, y1 - (y1 - y0) * f), (-1.0, 0.0)
            cyl('g_metal', (p[0], p[1], HZ - 0.35), (p[0] + d[0] * 1.5, p[1] + d[1] * 1.5, HZ - 0.15), 0.025, 5, caps=False)
    for (a, b) in (((x0 - 1.5, y0 - 1.5), (x1 + 1.5, y0 - 1.5)), ((x1 + 1.5, y0 - 1.5), (x1 + 1.5, y1 + 1.5)),
                   ((x1 + 1.5, y1 + 1.5), (x0 - 1.5, y1 + 1.5)), ((x0 - 1.5, y1 + 1.5), (x0 - 1.5, y0 - 1.5))):
        cyl('g_metal', (a[0], a[1], HZ - 0.15), (b[0], b[1], HZ - 0.15), 0.04, 6)
    # the stair from the roof to the deck, with its rails
    sx, sy = x1 + 0.2, y0 + 2.0
    for k in range(9):
        z = WTOP + (HZ - WTOP) * (k + 1) / 9.0
        box('g_metal', (sx, sy + 0.28 * k, z - 0.04), (sx + 1.1, sy + 0.28 * (k + 1), z))
    for e in (0.0, 1.1):
        cyl('g_steel', (sx + e, sy, WTOP + 1.0), (sx + e, sy + 2.52, HZ + 1.0), 0.03, 6)
    # the windsock: a mast at the roof's corner, an orange sock
    mx, my = WX0 + 2.5, WY0 + 2.5
    cyl('g_steel', (mx, my, WTOP), (mx, my, WTOP + 6.0), 0.06, 8)
    for k in range(5):
        r0 = 0.42 - 0.06 * k
        g = 'g_p_orange' if k % 2 == 0 else 'g_white'
        cyl(g, (mx + 0.5 + 0.7 * k, my, WTOP + 5.6 - 0.1 * k), (mx + 0.5 + 0.7 * (k + 1), my, WTOP + 5.6 - 0.1 * (k + 1)), r0, 12, caps=False, r1=r0 - 0.06)
    cyl('g_neon_r', (mx, my, WTOP + 6.0), (mx, my, WTOP + 6.25), 0.09, 8)


# ------------------------------------------------------------------ the emergency wing and its bay
def wing():
    doors = lambda i: 'door' if i in (4, 5) else ('glass' if i in (3, 6) else None)
    facade((EX0, EY0), (EX1, EY0), 13, 2)
    facade((EX1, EY0), (EX1, EY1), 10, 2, ground=doors)
    facade((EX1, EY1), (EX0, EY1), 13, 2)
    roof_deck(EX0, EY0, EX1, EY1, ETOP)
    parapet(EX0, EY0, EX1, EY1, ETOP)
    # THE STRETCHER HALL (2026-12-04: it was seen through glass, inside a solid). A room 5.7 x 10.6 m behind the
    # four glazed bays: automatic doors from the ambulance bay, the trolleys, a nurses' desk, and in the back wall
    # the double doors to resuscitation - locked: staff only.
    R0, R1, RX0 = EY0 + 3 * BAY + 0.1, EY0 + 7 * BAY - 0.1, EX1 - 5.8
    solid_but((EX0, EY0 - 0.2, 0.0), (EX1 + 0.2, EY1 + 0.2, ETOP + 1.2), (RX0, R0, -1.0), (EX1 + 0.3, R1, ROOM_H + 0.1))
    cye = EY0 + 5 * BAY
    for (a, b) in ((R0 - 0.1, cye - BAY), (cye + BAY, R1 + 0.1)): collide((EX1 - 0.1, a, 0.0), (EX1 + 0.2, b, ROOM_H + 0.1))
    auto_entry((EX1, cye), (0, 1), (1, 0), INF)
    box('g_t_marble', (RX0, R0, DEEP), (EX1 + 0.06, R1, INF)); PADS.append((RX0, R0, EX1 + 0.06, R1, INF, INF))
    box('g_wall', (RX0, R0 - 0.1, INF), (EX1 - 0.02, R0, ROOM_H)); box('g_wall', (RX0, R1, INF), (EX1 - 0.02, R1 + 0.1, ROOM_H))
    wy = cye + 2.6
    box('g_t_frame', (RX0 - 0.02, wy - 1.04, INF), (RX0 + 0.03, wy - 0.96, INF + 2.18)); box('g_t_frame', (RX0 - 0.02, wy + 0.96, INF), (RX0 + 0.03, wy + 1.04, INF + 2.18))
    box('g_t_frame', (RX0 - 0.02, wy - 1.04, INF + 2.12), (RX0 + 0.03, wy + 1.04, INF + 2.20))
    put_pair('ward', 's', LOCKED, (RX0 + 0.045, wy, INF), 90.0, 0.95, 2.1, -95.0, 1.0, 0, 'white')
    text('g_red', 'RESUSCITATION', 0.16, (RX0 + 0.02, wy, INF + 2.42), 'E', depth=0.02)
    text('g_t_frame', 'STAFF ONLY', 0.10, (RX0 + 0.02, wy, INF + 2.27), 'E', depth=0.015)
    box('g_white', (RX0 + 0.3, R0 + 0.4, INF), (RX0 + 0.9, R0 + 3.4, INF + 1.05), col=True)          # the nurses' desk
    box('g_t_stone', (RX0 + 0.25, R0 + 0.35, INF + 1.05), (RX0 + 1.0, R0 + 3.45, INF + 1.10))
    box('g_black', (RX0 + 0.5, R0 + 1.4, INF + 1.10), (RX0 + 0.55, R0 + 2.0, INF + 1.46))
    seats_row(RX0 + 1.6, R1 - 0.5, 5, -1.0)
    SHELTERS.append((EX0, EY0, EX1, EY1, ETOP))
    for k in range(4):                                     # plant on its roof
        rbox('g_metal', (EX0 + 4.0 + 7.0 * k, EY0 + 4.0, ETOP), (EX0 + 9.0 + 7.0 * k, EY0 + 8.0, ETOP + 1.8), 0.05)
    # THE CANOPY over the ambulance lane: a steel deck on four round columns, a fascia with the sign
    zt = CAN_Z + 0.9
    box('g_white', (EX1, CAN_Y0, CAN_Z), (CAN_X1, CAN_Y1, CAN_Z + 0.25))           # its soffit
    box('g_roof', (EX1, CAN_Y0, CAN_Z + 0.25), (CAN_X1, CAN_Y1, zt - 0.1))
    box('g_white', (CAN_X1 - 0.3, CAN_Y0 - 0.3, CAN_Z - 0.05), (CAN_X1 + 0.3, CAN_Y1 + 0.3, zt + 0.5))      # the fascia
    box('g_white', (EX1, CAN_Y0 - 0.3, CAN_Z - 0.05), (CAN_X1, CAN_Y0, zt + 0.5))
    box('g_white', (EX1, CAN_Y1, CAN_Z - 0.05), (CAN_X1, CAN_Y1 + 0.3, zt + 0.5))
    box('g_red', (CAN_X1 + 0.3, CAN_Y0 - 0.3, CAN_Z + 0.05), (CAN_X1 + 0.32, CAN_Y1 + 0.3, CAN_Z + 0.30))
    for y in (CAN_Y0 + 0.8, 0.5 * (CAN_Y0 + CAN_Y1), CAN_Y1 - 0.8):
        cyl('g_white', (CAN_X1 - 1.0, y, WALK), (CAN_X1 - 1.0, y, CAN_Z), 0.25, 16)
        cyl('g_yellow', (CAN_X1 - 1.0, y, WALK), (CAN_X1 - 1.0, y, WALK + 1.0), 0.27, 16)      # a guard collar at bumper height
        collide((CAN_X1 - 1.3, y - 0.3, 0.0), (CAN_X1 - 0.7, y + 0.3, CAN_Z))
    for k in range(6):                                     # lights under it
        y = CAN_Y0 + 2.0 + (CAN_Y1 - CAN_Y0 - 4.0) * k / 5.0
        for x in (EX1 + 4.0, CAN_X1 - 4.0):
            box('g_lamp_can', (x - 0.6, y - 0.3, CAN_Z - 0.04), (x + 0.6, y + 0.3, CAN_Z))
        LIGHTS.append((LANE, y, CAN_Z - 0.6))
    SHELTERS.append((EX1, CAN_Y0, CAN_X1, CAN_Y1, CAN_Z))
    # the lit EMERGENCY sign on the fascia (to the road), and on the face over the doors
    text('g_neon_r', 'EMERGENCY', 1.05, (CAN_X1 + 0.36, 0.5 * (CAN_Y0 + CAN_Y1) + 2.6, CAN_Z + 0.42), 'E', depth=0.08)
    box('g_neon_r', (CAN_X1 + 0.33, 0.5 * (CAN_Y0 + CAN_Y1) - 8.6, CAN_Z + 0.35), (CAN_X1 + 0.42, 0.5 * (CAN_Y0 + CAN_Y1) - 7.6, CAN_Z + 1.35))
    box('g_neon_r', (CAN_X1 + 0.33, 0.5 * (CAN_Y0 + CAN_Y1) - 9.1, CAN_Z + 0.65), (CAN_X1 + 0.42, 0.5 * (CAN_Y0 + CAN_Y1) - 7.1, CAN_Z + 1.05))
    text('g_neon_r', 'EMERGENCY DEPARTMENT', 0.55, (EX1 + 0.1, EY0 + 5.0 * BAY, 3.75), 'E', depth=0.05)
    hp_text('AMBULANCES ONLY', 1.1, (LANE, CAN_Y0 - 6.0, ASPH), 'white')
    # the lane's markings: its yellow edges, a stop bar abreast of the doors (paint)
    hp_rect(LANE - 3.4, CAN_Y0 - 8.0, LANE - 3.25, CAN_Y1 + 2.0, ASPH, 'yellow')
    hp_rect(LANE + 3.25, CAN_Y0 - 8.0, LANE + 3.4, CAN_Y1 + 2.0, ASPH, 'yellow')
    hp_rect(LANE - 3.2, 0.5 * (CAN_Y0 + CAN_Y1) + 3.0, LANE + 3.2, 0.5 * (CAN_Y0 + CAN_Y1) + 3.4, ASPH, 'white')
    # a raised walk between the lane and the doors, with a ramp; bollards
    box('g_paver', (EX1, CAN_Y0, DEEP), (EX1 + 4.2, CAN_Y1, WALK))
    PADS.append((EX1, CAN_Y0, EX1 + 4.2, CAN_Y1, WALK, WALK))
    box('g_kerb', (EX1 + 4.2, CAN_Y0, DEEP), (EX1 + 4.4, CAN_Y1, WALK), col=False)
    for k in range(7):
        y = CAN_Y0 + 1.0 + (CAN_Y1 - CAN_Y0 - 2.0) * k / 6.0
        if abs(y - 0.5 * (CAN_Y0 + CAN_Y1)) < 3.2: continue
        cyl('g_yellow', (EX1 + 4.0, y, WALK), (EX1 + 4.0, y, WALK + 0.95), 0.1, 10)
        collide((EX1 + 3.88, y - 0.12, 0.0), (EX1 + 4.12, y + 0.12, 1.1))
    # a stretcher bay inside the glass: two trolleys standing ready (seen through the doors)
    for k in range(2):
        y = EY0 + 4.0 * BAY + 0.9 + 1.6 * k
        box('g_steel', (EX1 - 3.2, y - 0.3, 0.75), (EX1 - 1.2, y + 0.3, 0.85))
        box('g_white', (EX1 - 3.15, y - 0.28, 0.85), (EX1 - 1.25, y + 0.28, 0.95))
        for (dx, dy) in ((-3.1, -0.25), (-1.3, -0.25), (-3.1, 0.25), (-1.3, 0.25)):
            cyl('g_steel', (EX1 + dx, y + dy, 0.1), (EX1 + dx, y + dy, 0.75), 0.02, 6)
        collide((EX1 - 3.2, y - 0.3, 0.0), (EX1 - 1.2, y + 0.3, 0.95))
    box('g_wall', (EX1 - 6.0, EY0 + 0.5, 0.0), (EX1 - 5.8, EY1 - 0.5, ETOP - 0.3))       # (a wall behind: the glass is not a hole into nothing)
    box('g_white', (EX1 - 6.0, EY0 + 0.5, 3.5), (EX1 - 0.2, EY1 - 0.5, 3.6))
    box('g_light', (EX1 - 4.0, EY0 + 4.0 * BAY, 3.46), (EX1 - 2.0, EY0 + 6.0 * BAY, 3.5))
    LIGHTS_IN.append((EX1 - 3.0, EY0 + 5.0 * BAY, 3.0)); LIGHTS_IN.append((EX1 - 3.0, EY0 + 3.6 * BAY, 3.0))
    # THE WAYS of the medics here (npc/medic.h): the stop under the canopy (facing north), the doors
    ym = 0.5 * (CAN_Y0 + CAN_Y1)
    nav('stop', LANE, ym, ASPH, 0.0)
    nav('door', EX1 + 0.6, EY0 + 5.0 * BAY, WALK)


# ------------------------------------------------------------------ the ambulance station
def station():
    w = (SHX1 - SHX0) / NBAYS
    box('g_brick', (SHX0, SHY1 - 0.3, 0.0), (SHX1, SHY1, SH_Z), col=True)                         # the back wall
    for x in (SHX0, SHX1 - 0.3):
        box('g_brick', (x, SHY0, 0.0), (x + 0.3, SHY1, SH_Z), col=True)
    box('g_roof', (SHX0 - 0.3, SHY0 - 1.5, SH_Z), (SHX1 + 0.3, SHY1 + 0.3, SH_Z + 0.35))
    box('g_white', (SHX0 - 0.35, SHY0 - 1.55, SH_Z - 0.2), (SHX1 + 0.35, SHY0 - 1.25, SH_Z + 0.55))     # the fascia
    box('g_red', (SHX0 - 0.37, SHY0 - 1.57, SH_Z - 0.05), (SHX1 + 0.37, SHY0 - 1.53, SH_Z + 0.15))
    text('g_red', 'AMBULANCE STATION', 0.42, (0.5 * (SHX0 + SHX1), SHY0 - 1.58, SH_Z + 0.2), 'S', depth=0.03)
    SHELTERS.append((SHX0, SHY0 - 1.5, SHX1, SHY1, SH_Z))
    box('g_conc', (SHX0, SHY0, DEEP), (SHX1, SHY1, ASPH + 0.02))
    PADS.append((SHX0, SHY0, SHX1, SHY1, ASPH + 0.02, ASPH + 0.02))
    for i in range(NBAYS + 1):
        x = SHX0 + w * i
        if 0 < i < NBAYS:
            box('g_steel', (x - 0.12, SHY0 - 1.3, 0.0), (x + 0.12, SHY0 - 1.06, SH_Z), col=True)      # the posts
            hp_rect(x - 0.06, SHY0 + 0.5, x + 0.06, SHY1 - 1.0, ASPH + 0.02, 'yellow')
        if i < NBAYS:
            xc = x + 0.5 * w
            hp_text(str(i + 1), 0.9, (xc, SHY0 + 1.0, ASPH + 0.02), 'white')
            box('g_light', (xc - 0.7, SHY0 + 3.0, SH_Z - 0.06), (xc + 0.7, SHY0 + 9.0, SH_Z))
            LIGHTS.append((xc, SHY0 + 6.0, SH_Z - 0.5))
            # a charging post at the back wall, its cable, a cabinet of kit
            box('g_white', (xc - 1.6, SHY1 - 0.7, 0.0), (xc - 1.1, SHY1 - 0.3, 1.5))
            box('g_neon_g', (xc - 1.5, SHY1 - 0.72, 1.2), (xc - 1.2, SHY1 - 0.70, 1.3))
            tube('g_black', [(xc - 1.35, SHY1 - 0.72, 1.0), (xc - 1.2, SHY1 - 1.4, 0.4), (xc - 1.0, SHY1 - 2.0, 0.08)], 0.02, 5)
            rbox('g_metal', (xc + 0.6, SHY1 - 0.9, 0.0), (xc + 1.6, SHY1 - 0.3, 1.9), 0.03)
            box('g_red', (xc + 0.62, SHY1 - 0.91, 1.55), (xc + 1.58, SHY1 - 0.89, 1.75))
            # THE BAY (npc/medic.h): the middle of where the ambulance stands, facing south (yaw pi)
            nav('bay', xc, SHY0 + 5.5, ASPH + 0.02, math.pi)
    # a crew room at the east end: glazed, a door, a light
    box('g_brick', (SHX1, SHY0 + 2.0, 0.0), (SHX1 + 6.5, SHY1, SH_Z), col=True)
    for k in range(3):
        y0 = SHY0 + 3.0 + 2.8 * k
        quad2('g_glass', (SHX1 + 6.52, y0, 1.0), (SHX1 + 6.52, y0 + 2.2, 1.0), (SHX1 + 6.52, y0 + 2.2, 2.6), (SHX1 + 6.52, y0, 2.6))
    box('g_roof', (SHX1 - 0.3, SHY0 + 1.7, SH_Z), (SHX1 + 6.8, SHY1 + 0.3, SH_Z + 0.35))
    SHELTERS.append((SHX1, SHY0 + 2.0, SHX1 + 6.5, SHY1, SH_Z))


# ------------------------------------------------------------------ the ground: roads, car park, plaza, island
def sign_pylon(x, y):
    box('g_white', (x - 0.45, y - 1.4, 0.0), (x + 0.45, y + 1.4, 6.4), col=True)
    box('g_red', (x - 0.47, y - 1.42, 0.0), (x + 0.47, y + 1.42, 0.6))
    for s in (-1.0, 1.0):                              # a red cross each face (east and west), lit
        xf = x + s * 0.48
        box('g_neon_r', (xf - 0.03, y - 0.3, 4.3), (xf + 0.03, y + 0.3, 6.0))
        box('g_neon_r', (xf - 0.03, y - 0.85, 4.85), (xf + 0.03, y + 0.85, 5.45))
    text('g_neon_r', 'EMERGENCY', 0.38, (x + 0.48, y, 3.2), 'E', depth=0.03)
    text('g_neon_r', 'EMERGENCY', 0.38, (x - 0.48, y, 3.2), 'W', depth=0.03)
    text('g_t_frame', 'HOSPITAL', 0.42, (x + 0.48, y, 2.3), 'E', depth=0.03)
    LIGHTS.append((x + 1.2, y, 5.0))


def mast(x, y, h=8.0):
    cyl('g_metal', (x, y, ASPH), (x, y, h), 0.09, 8, r1=0.06)
    for sx in (-1.0, 1.0):
        box('g_metal', (x + sx * 0.05, y - 0.05, h - 0.12), (x + sx * 1.3, y + 0.05, h - 0.04))
        box('g_lamp', (x + sx * 0.9, y - 0.14, h - 0.16), (x + sx * 1.35, y + 0.14, h - 0.12))
        LIGHTS.append((x + sx * 1.1, y, h - 0.3))
    collide((x - 0.12, y - 0.12, 0.0), (x + 0.12, y + 0.12, 2.5))


def tree(x, y, z):
    """A young tree: grown by the game (src/engine/garden.h, kind 'tree'); here its place and its trunk's collider."""
    h = 4.0 + 1.5 * RNG.random()
    PLANTS.append(('tree', x, y, z, h))
    for k in range(7 * 3): RNG.random()      # (the draws the old green balls took: what follows stays where it was)
    collide((x - 0.2, y - 0.2, 0.0), (x + 0.2, y + 0.2, 2.0))


PARK = []      # (x, y, yaw, toward): the visitors' bays a parked car may stand in


def ground():
    # the drive, the lane and the apron (one sheet), the car park; their kerbs
    box('g_asphalt', (EX1 + 4.4, -8.0, DEEP), (PX1, SHY0, ASPH)); PADS.append((EX1 + 4.4, -8.0, PX1, SHY0, ASPH, ASPH))
    box('g_asphalt', (-74.0, -58.0, DEEP), (74.0, -8.0, ASPH)); PADS.append((-74.0, -58.0, 74.0, -8.0, ASPH, ASPH))
    NOGRASS.extend([(EX1, -8.0, PX1, PY1), (-79.0, -60.0, PX1, -8.0)])
    # the plaza and the walks round the buildings: pavers
    box('g_paver', (PX0, -8.0, DEEP), (EX1 + 4.4, WY0, WALK)); PADS.append((PX0, -8.0, EX1 + 4.4, WY0, WALK, WALK))
    box('g_paver', (WX1, WY0, DEEP), (EX1 + 4.4, EY0, WALK)); PADS.append((WX1, WY0, EX1 + 4.4, EY0, WALK, WALK))
    # (every walk is a pad too: the game makes the pads solid - rocket.cpp paved_colliders - and stands people on them)
    for (a, b) in (((PX0, WY0), (WX0, WY1 + 3.0)), ((WX0, WY1), (EX1 + 4.4, WY1 + 3.0)), ((WX1, EY1), (EX1 + 4.4, WY1)),
                   ((EX1 + 4.4, SHY0), (SHX0, PY1)), ((SHX1 + 6.5, SHY0), (PX1, PY1))):
        box('g_paver', (a[0], a[1], DEEP), (b[0], b[1], WALK)); PADS.append((a[0], a[1], b[0], b[1], WALK, WALK))
    NOGRASS.extend([(PX0, -8.0, EX1 + 4.4, WY1 + 3.0)])
    # (north of the paving: a lawn with trees - the terrace's own ground, with a kerb at the paving's edge)
    box('g_kerb', (PX0, WY1 + 3.0, DEEP), (EX1 + 4.4, WY1 + 3.25, WALK + 0.02))
    for k in range(9):
        tree(PX0 + 6.0 + 11.0 * k, PY1 - 3.5 - 1.5 * (k % 2), -0.45)
    # kerbs: round the car park (open to the drive at x 36 .. 52), along the lane
    box('g_kerb', (-74.0, -58.3, DEEP), (74.3, -58.0, ASPH + 0.14), col=True)
    box('g_kerb', (-74.3, -58.3, DEEP), (-74.0, -8.0, ASPH + 0.14), col=True)
    box('g_kerb', (74.0, -58.0, DEEP), (74.3, -8.0, ASPH + 0.14), col=True)
    box('g_kerb', (-74.0, -8.15, DEEP), (EX1 + 4.4, -7.85, WALK + 0.02))
    box('g_kerb', (EX1 + 4.4, -8.15, DEEP), (36.0, -7.85, ASPH + 0.14))
    box('g_kerb', (52.0, -8.15, DEEP), (74.3, -7.85, ASPH + 0.14))
    box('g_kerb', (PX1 - 0.3, 6.0, DEEP), (PX1, SHY0, ASPH + 0.14), col=True)
    box('g_kerb', (PX1 - 0.3, -8.0, DEEP), (PX1, -6.0, ASPH + 0.14), col=True)
    # the car park: four double rows of bays (5 x 2.5 m), aisles of 7 m, masts, trees at the row ends
    bays = 0
    for yr in (-17.0, -32.5, -48.0):
        hp_rect(-70.0, yr - 0.06, 70.0, yr + 0.06, ASPH, 'white')
        x = -70.0
        while x <= 70.0 + 1e-3:
            hp_rect(x - 0.06, yr - 5.0, x + 0.06, yr + 5.0, ASPH, 'white')
            x += 2.5
        bays += 2 * 56
        for xm in (-52.0, -17.0, 17.0, 52.0):
            mast(xm, yr)
    for k in range(6):                                  # disabled bays near the entrance
        x = -45.0 + 2.5 * k + 1.25
        hp_rect(x - 1.1, -16.9, x + 1.1, -12.1, ASPH, 'rgb 0.10 0.25 0.62', order=-1)
        p_symbol((x, ASPH, 14.5), 3.14159, 1.5, 'wheelchair', 'white')      # (its top toward the bay's head: read by who drives in, heading south)
    # THE VISITORS' CARS (2026-12-10; the owner: "the car park at the hospital is empty"): every bay a parked car may
    # stand in, for the packages' loader (parking.col `bay x y z yaw toward`; place.pkg `parked`: which share of them
    # has one) - not the two bays beside a mast (it stands at their head), not the disabled bays. toward 1: the row
    # by the plaza, fuller than the two behind it.
    for yr in (-17.0, -32.5, -48.0):
        for k in range(56):
            x = -70.0 + 2.5 * k + 1.25
            if any(abs(x - xm) < 1.9 for xm in (-52.0, -17.0, 17.0, 52.0)): continue
            for (dy, yaw) in ((2.5, math.pi), (-2.5, 0.0)):      # (nose to the row's middle line)
                if yr == -17.0 and dy > 0.0 and -45.0 < x < -30.0: continue
                PARK.append((x, yr + dy, yaw, 1.0 if yr == -17.0 else 0.0))
    # the entry road's markings: the middle line, the arrows, the stop line at the gate
    x = EX1 + 12.0
    while x < PX1 - 4.0:
        hp_rect(x, -0.06, x + 3.0, 0.06, ASPH, 'white'); x += 6.0
    hp_rect(PX1 - 3.2, -3.0, PX1 - 2.8, -0.2, ASPH, 'white')
    hp_text('SLOW', 1.4, (PX1 - 9.0, 1.6, ASPH), 'white')
    # the island between the way in and the way out: kerb, soil, shrubs, the sign pylon
    ix0, ix1, iy0, iy1 = 42.0, 66.0, 7.0, 27.0
    box('g_kerb', (ix0, iy0, ASPH), (ix1, iy1, ASPH + 0.16), col=True)
    box('g_soil', (ix0 + 0.2, iy0 + 0.2, ASPH + 0.16), (ix1 - 0.2, iy1 - 0.2, ASPH + 0.19))
    for k in range(40):
        bx, by = ix0 + 1.0 + (ix1 - ix0 - 2.0) * RNG.random(), iy0 + 1.0 + (iy1 - iy0 - 2.0) * RNG.random()
        if abs(bx - 60.0) < 2.0 and abs(by - 12.0) < 3.0: continue
        RNG.random()      # (the island is planted by the game: the planter lines below)
    for (a0, b0, a1, b1) in ((ix0 + 0.2, iy0 + 0.2, 57.6, iy1 - 0.2), (62.4, iy0 + 0.2, ix1 - 0.2, iy1 - 0.2), (57.6, 15.4, 62.4, iy1 - 0.2)):      # (round the sign)
        PLANTERS.append((a0, b0, a1, b1, ASPH + 0.19, False, 'mixed'))
    for (tx, ty) in ((46.0, 22.0), (54.0, 21.0), (62.0, 23.0)):
        tree(tx, ty, ASPH + 0.19)
    sign_pylon(60.0, 12.0)
    # benches and planters on the plaza; bollards along the car park's edge
    for x in (-66.0, -56.0, -30.0, -20.0, -6.0, 6.0):
        box('g_t_stone', (x - 2.5, -4.0, WALK), (x + 2.5, -1.2, WALK + 0.55), col=True)
        box('g_soil', (x - 2.3, -3.8, WALK + 0.53), (x + 2.3, -1.4, WALK + 0.56))
        PLANTERS.append((x - 2.3, -3.8, x + 2.3, -1.4, WALK + 0.56, False, 'mixed'))      # (planted by the game: garden.h)
        for k in range(14 * 3): RNG.random()
        box('g_wood', (x - 1.1, 0.4, WALK + 0.42), (x + 1.1, 0.9, WALK + 0.48))
        for e in (-0.9, 0.9): box('g_steel', (x + e - 0.04, 0.45, WALK), (x + e + 0.04, 0.85, WALK + 0.42))
    for k in range(30):
        x = -72.0 + 3.0 * k
        if x > EX1 + 3.0: break
        if -50.0 < x < -36.0: continue
        cyl('g_steel', (x, -7.4, WALK), (x, -7.4, WALK + 0.85), 0.07, 10)
        collide((x - 0.09, -7.49, 0.0), (x + 0.09, -7.31, 0.95))
    # THE WAYS (npc/medic.h): out of the apron to the gate (the right-hand lane: south of the middle),
    # and in from the gate to the stop under the canopy; from the stop on to the apron
    for (x, y) in ((40.0, 37.5), (66.0, 37.5), (72.0, 33.5), (73.5, 27.0), (73.5, 2.5), (75.5, -1.6), (PX1 + 0.5, -1.6)):
        nav('out', x, y, ASPH)
    for (x, y) in ((PX1 + 0.5, 1.6), (70.0, 1.6), (40.0, 1.6), (33.0, 2.6), (LANE, 7.5), (LANE, 18.0)):
        nav('in', x, y, ASPH)
    for (x, y) in ((LANE, 0.5 * (CAN_Y0 + CAN_Y1) + 7.0), (LANE + 2.0, 37.0), (LANE + 7.0, 39.0)):
        nav('apron', x, y, ASPH)


# ------------------------------------------------------------------ depth: plinth, cores, roof plant, the canopy's structure
def detail():
    # a stone plinth round the ward block's foot, 12 cm proud (not across the entrance)
    ex0, ex1 = WX0 + 8 * BAY, WX0 + 14 * BAY
    for (a, b) in (((WX0 - 0.12, WY0 - 0.12), (ex0, WY0)), ((ex1, WY0 - 0.12), (WX1 + 0.12, WY0)),
                   ((WX0 - 0.12, WY1), (WX1 + 0.12, WY1 + 0.12)), ((WX0 - 0.12, WY0), (WX0, WY1))):
        box('g_t_stone', (a[0], a[1], WALK - 0.05), (b[0], b[1], 0.75))
        box('g_t_stone', (a[0] - 0.03, a[1] - 0.03, 0.75), (b[0] + 0.03, b[1] + 0.03, 0.82))
    # two stair cores on the north face: brick towers 3.5 m out of it, 4.5 m over the roof, slit windows,
    # a lit EXIT over the door at the foot
    for cx in (WX0 + 9.0, WX1 - 9.0):
        x0, x1, y0, y1 = cx - 3.2, cx + 3.2, WY1 - 0.2, WY1 + 3.5
        # (2026-12-04: the door at the foot was a panel on solid brick. Now: a fire door of the door kit that opens
        #  outward, a stair lobby 3.2 x 3.0 m behind it - the first flight going up behind a mesh gate, and the door
        #  to the wards, locked from this side.)
        solid_but((x0, y0, 0.0), (x1, y1, WTOP + 4.5), (cx - 1.6, y1 - 3.0, -1.0), (cx + 1.6, y1 + 0.1, 2.8), g='g_brick')
        door_room(box, collide, (cx - 1.6, y1 - 3.0, INF), (cx + 1.6, y1, 2.7), 'N', cx - 0.6, cx + 0.6, dh=2.2 - INF, wall='g_brick', floor='g_conc', ceil='g_white', t=0.2, lights=LIGHTS_IN)
        PADS.append((cx - 1.6, y1 - 3.0, cx + 1.6, y1, INF, INF))
        put_door('steel', 's', 0, (cx - 0.6, y1 - 0.04, INF), 0.0, 1.2, 2.2 - INF, 100.0, 1.0, 4.0, 'green')
        put_door('steel', 's', LOCKED, (cx + 0.3, y1 - 2.76, INF), 0.0, 1.0, 2.08, 95.0, 1.0, 0, 'white', 1)
        for k in range(5):                                # the flight up, behind a gate of bars
            box('g_conc', (cx - 1.4, y1 - 2.8 + 0.28 * k, INF), (cx - 0.3, y1 - 2.52 + 0.28 * k, INF + 0.18 * (5 - k)))
        for k in range(9): cyl('g_steel', (cx - 0.25, y1 - 2.75 + 0.2 * k, INF), (cx - 0.25, y1 - 2.75 + 0.2 * k, 2.1), 0.012, 6)
        box('g_steel', (cx - 0.28, y1 - 2.8, 2.08), (cx - 0.22, y1 - 1.1, 2.14))
        collide((cx - 1.4, y1 - 2.8, 0.0), (cx - 0.2, y1 - 1.1, 2.2))
        box('g_red', (cx + 1.25, y1 - 1.3, INF + 0.5), (cx + 1.39, y1 - 1.1, INF + 1.05))               # (an extinguisher)
        box('g_metal', (x0 - 0.08, y0, WTOP + 4.5), (x1 + 0.08, y1 + 0.08, WTOP + 4.75))
        for f in range(NFL):
            z = f * FLOOR + 1.0
            quad2('g_glass', (cx - 0.35, y1 + 0.02, z), (cx + 0.35, y1 + 0.02, z), (cx + 0.35, y1 + 0.02, z + 2.6), (cx - 0.35, y1 + 0.02, z + 2.6))
            box('g_t_frame', (cx - 0.45, y1, z - 0.10), (cx + 0.45, y1 + 0.12, z))
        box('g_t_frame', (cx - 0.75, y1, 2.2), (cx + 0.75, y1 + 0.25, 2.35))
        box('g_neon_g', (cx - 0.25, y1 + 0.05, 2.4), (cx + 0.25, y1 + 0.09, 2.6))
    # the roof plant: four cooling towers with fan shrouds and grilles, their pipes; a louvred screen round
    # the air handlers; an aerial mast
    for (tx, ty) in ((-29.0, 41.0), (-23.0, 41.0), (-29.0, 34.5), (-23.0, 34.5)):
        cyl('g_metal', (tx, ty, WTOP), (tx, ty, WTOP + 2.6), 1.45, 24)
        cyl('g_steel', (tx, ty, WTOP + 2.6), (tx, ty, WTOP + 3.3), 1.35, 24, caps=False, r1=1.25)
        cyl('g_black', (tx, ty, WTOP + 3.25), (tx, ty, WTOP + 3.27), 1.22, 24)
        for k in range(6):
            a = TAU * k / 6
            box('g_steel', (tx + 1.2 * math.cos(a) - 0.04, ty + 1.2 * math.sin(a) - 0.04, WTOP + 3.27), (tx + 1.2 * math.cos(a) + 0.04, ty + 1.2 * math.sin(a) + 0.04, WTOP + 3.32))
        for k in range(8):
            z = WTOP + 0.3 + 0.28 * k
            cyl('g_steel', (tx, ty, z), (tx, ty, z + 0.04), 1.47, 24, caps=False)
        tube('g_steel', [(tx + 1.4, ty, WTOP + 0.5), (tx + 2.2, ty, WTOP + 0.5), (tx + 2.2, ty - 3.0, WTOP + 0.5)], 0.12, 8)
    x0, x1, y0, y1 = WX0 + 1.5, WX0 + 17.0, WY1 - 10.5, WY1 - 1.2
    k = 0
    for (a, b) in (((x0, y0), (x1, y0)), ((x1, y0), (x1, y1)), ((x1, y1), (x0, y1)), ((x0, y1), (x0, y0))):
        L = math.hypot(b[0] - a[0], b[1] - a[1])
        n = int(L / 0.32)
        for i in range(n):
            px = a[0] + (b[0] - a[0]) * i / n; py = a[1] + (b[1] - a[1]) * i / n
            ang = math.atan2(b[1] - a[1], b[0] - a[0])
            obox('g_metal', px, py, ang + 0.6, (-0.14, -0.012, WTOP + 0.2), (0.14, 0.012, WTOP + 3.0))
    for (px, py) in ((x0, y0), (x1, y0), (x1, y1), (x0, y1)):
        box('g_steel', (px - 0.08, py - 0.08, WTOP), (px + 0.08, py + 0.08, WTOP + 3.1))
    cyl('g_steel', (WX1 - 3.0, WY1 - 3.0, WTOP), (WX1 - 3.0, WY1 - 3.0, WTOP + 9.0), 0.08, 8, r1=0.03)
    for z in (WTOP + 4.0, WTOP + 6.5):
        cyl('g_steel', (WX1 - 3.6, WY1 - 3.0, z), (WX1 - 2.4, WY1 - 3.0, z), 0.02, 6)
    cyl('g_neon_r', (WX1 - 3.0, WY1 - 3.0, WTOP + 9.0), (WX1 - 3.0, WY1 - 3.0, WTOP + 9.2), 0.07, 8)
    # solar panels on the emergency wing's roof: five rows facing south, tilted, on frames
    for r in range(5):
        y = EY0 + 11.0 + 3.2 * r
        for i in range(9):
            x = EX0 + 2.0 + 3.6 * i
            lo, hi = (x, y, ETOP + 0.35), (x + 3.3, y + 1.9, ETOP + 1.25)
            quad('g_black', (lo[0], lo[1], lo[2]), (hi[0], lo[1], lo[2]), (hi[0], hi[1], hi[2]), (lo[0], hi[1], hi[2]))
            quad('g_metal', (lo[0], hi[1], hi[2]), (hi[0], hi[1], hi[2]), (hi[0], lo[1], lo[2]), (lo[0], lo[1], lo[2]))
            for e in (lo[0] + 0.2, hi[0] - 0.2):
                box('g_steel', (e - 0.03, y + 0.1, ETOP), (e + 0.03, y + 0.16, ETOP + 0.4))
                box('g_steel', (e - 0.03, y + 1.75, ETOP), (e + 0.03, y + 1.81, ETOP + 1.25))
            for j in range(1, 6):
                xx = lo[0] + 3.3 * j / 6
                quad('g_metal', (xx - 0.012, lo[1], lo[2] + 0.01), (xx + 0.012, lo[1], lo[2] + 0.01), (xx + 0.012, hi[1], hi[2] + 0.01), (xx - 0.012, hi[1], hi[2] + 0.01))
    # THE CANOPY'S STRUCTURE: steel beams under the soffit both ways, capitals and base plates on the
    # columns, a glazed rooflight down its middle, a gutter and downpipes
    for i in range(7):
        y = CAN_Y0 + 0.4 + (CAN_Y1 - CAN_Y0 - 0.8) * i / 6.0
        box('g_steel', (EX1, y - 0.12, CAN_Z - 0.45), (CAN_X1 - 0.3, y + 0.12, CAN_Z))
        box('g_steel', (EX1, y - 0.18, CAN_Z - 0.48), (CAN_X1 - 0.3, y + 0.18, CAN_Z - 0.45))
    for x in (EX1 + 1.0, LANE, CAN_X1 - 1.0):
        box('g_steel', (x - 0.15, CAN_Y0, CAN_Z - 0.62), (x + 0.15, CAN_Y1, CAN_Z - 0.45))
    for y in (CAN_Y0 + 0.8, 0.5 * (CAN_Y0 + CAN_Y1), CAN_Y1 - 0.8):
        cyl('g_steel', (CAN_X1 - 1.0, y, CAN_Z - 0.9), (CAN_X1 - 1.0, y, CAN_Z - 0.62), 0.26, 16, r1=0.55)
        box('g_steel', (CAN_X1 - 1.45, y - 0.45, WALK - 0.02), (CAN_X1 - 0.55, y + 0.45, WALK + 0.04))
        for (dx, dy) in ((-0.35, -0.35), (0.35, -0.35), (-0.35, 0.35), (0.35, 0.35)):
            cyl('g_steel', (CAN_X1 - 1.0 + dx, y + dy, WALK + 0.04), (CAN_X1 - 1.0 + dx, y + dy, WALK + 0.10), 0.03, 6)
        cyl('g_metal', (CAN_X1 - 0.7, y + 0.3, WALK), (CAN_X1 - 0.7, y + 0.3, CAN_Z + 0.5), 0.05, 8)        # the downpipe
    rl0, rl1 = LANE - 2.0, LANE + 2.0
    box('g_metal', (rl0 - 0.15, CAN_Y0 + 1.0, CAN_Z + 0.9), (rl1 + 0.15, CAN_Y1 - 1.0, CAN_Z + 1.05))
    for k in range(10):
        y0 = CAN_Y0 + 1.2 + (CAN_Y1 - CAN_Y0 - 2.4) * k / 10.0; y1 = y0 + (CAN_Y1 - CAN_Y0 - 2.4) / 10.0 - 0.06
        quad2('g_glass', (rl0, y0, CAN_Z + 1.05), (LANE, y0, CAN_Z + 1.55), (LANE, y1, CAN_Z + 1.55), (rl0, y1, CAN_Z + 1.05))
        quad2('g_glass', (LANE, y0, CAN_Z + 1.55), (rl1, y0, CAN_Z + 1.05), (rl1, y1, CAN_Z + 1.05), (LANE, y1, CAN_Z + 1.55))
        box('g_steel', (rl0, y1, CAN_Z + 1.05), (rl1, y1 + 0.06, CAN_Z + 1.58))
    box('g_metal', (CAN_X1 - 0.55, CAN_Y0 - 0.3, CAN_Z + 1.35), (CAN_X1 - 0.3, CAN_Y1 + 0.3, CAN_Z + 1.45))



ward()
helipad()
wing()
station()
ground()
if not os.environ.get("HOSP_PLAIN"): detail()

tris = sum(len(v) // 3 for v in G.values())
with open(os.path.join(os.path.dirname(OUT), 'places', 'hospital', 'hospital.mesh'), 'w') as f:      # (the place package hospital since 2026-12-10)
    for g, v0 in G.items():
      # (in parts of at most 20 000 triangles under the same name: a bigger part broke the game's drawing of
      #  the whole plot - streaks across the sky, 2026-12-01 - when the facade's detail made two groups pass 65 536 points)
      for c0 in range(0, len(v0), 60000):
        v = v0[c0:c0 + 60000]
        if not v: continue
        f.write('mesh %s %d\n' % (g, len(v) // 3))
        for p, n, uv in v:
            f.write('%.4f %.4f %.4f %.3f %.3f %.3f %.4f %.4f\n' % (p.x, p.z, -p.y, n.x, n.z, -n.y, uv[0], uv[1]))
paint_write(os.path.join(os.path.dirname(OUT), 'places', 'hospital', 'hospital.paint'), 4101,
            "the hospital's markings, in the place's frame (as hospital.col). Written by tools/hospital/make_hospital.py.")
write_doors(os.path.join(OUT, 'hospital.doors'), "the hospital's doors (tools/hospital/make_hospital.py)")
with open(os.path.join(os.path.dirname(OUT), 'places', 'hospital', 'hospital.col'), 'w') as f:
    f.write('# hospital.mesh: colliders, lights, shelters, no-grass rectangles, paved pads, the medics\' ways - game space (x east, y up, z south), from its origin\n')
    for lo, hi in COL:
        f.write('box %.3f %.3f %.3f %.3f %.3f %.3f\n' % (lo[0], lo[2], -hi[1], hi[0], hi[2], -lo[1]))
    for p in LIGHTS:
        f.write('light %.3f %.3f %.3f\n' % (p[0], p[2], -p[1]))
    for p in LIGHTS_IN: f.write('lightin %.3f %.3f %.3f 1.6\n' % (p[0], p[2], -p[1]))
    for (x0, y0, x1, y1, top) in SHELTERS:
        f.write('shelter %.3f %.3f %.3f %.3f %.3f 6\n' % (x0, -y1, x1, -y0, top))
    for (x0, y0, x1, y1) in NOGRASS:
        f.write('nograss %.3f %.3f %.3f %.3f\n' % (x0, -y1, x1, -y0))
    for (x0, y0, x1, y1, h0, h1) in PADS:
        f.write('pad %.3f %.3f %.3f %.3f %.3f %.3f\n' % (x0, -y1, x1, -y0, h0, h1))
    for (x0, y0, x1, y1, z, inside, style) in PLANTERS:      # (src/engine/garden.h plants them)
        f.write('planter %.3f %.3f %.3f %.3f %.3f %s %s\n' % (x0, -y1, x1, -y0, z, 'in' if inside else 'out', style))
    for (kind, x, y, z, h) in PLANTS:
        f.write('plant %s %.3f %.3f %.3f %.3f out\n' % (kind, x, z, -y, h))
    for line in NAV:
        f.write(line + '\n')

with open(os.path.join(os.path.dirname(OUT), 'places', 'hospital', 'parking.col'), 'w') as f:
    f.write('# the hospital\'s visitors\' car park: the bays a parked car may stand in (the packages\' loader; place.pkg `parked`) -\n')
    f.write('# `bay x y z yaw toward`, game space from its origin. A file of its own: hospital.col\'s `bay` lines are the ambulances\'.\n')
    for (x, y, yaw, toward) in PARK: f.write('bay %.3f %.3f %.3f %.4f %.2f\n' % (x, ASPH, -y, yaw, toward))

col = bpy.data.collections.new('hospital'); bpy.context.scene.collection.children.link(col)
for g, v in G.items():
    if not v: continue
    me = bpy.data.meshes.new('hp_' + g)
    me.from_pydata([tuple(p) for p, _, _ in v], [], [(i, i + 1, i + 2) for i in range(0, len(v), 3)])
    me.update()
    col.objects.link(bpy.data.objects.new('hp_' + g, me))
bpy.ops.wm.save_as_mainfile(filepath=os.path.join(OUT, 'hospital.blend'))
print('HOSPITAL', tris, 'triangles;', {g: len(v) // 3 for g, v in G.items()}, 'colliders', len(COL), 'lights', len(LIGHTS), 'nav', len(NAV))
