# Builds the base's shuttle bus and its stop in Blender and exports them for the game:
#   "C:\Program Files\Blender Foundation\Blender 5.3\blender.exe" -b --python tools/bus/make_bus.py
# (set BUS_PREVIEW=1 to also render assets/bus/preview_front34.png / preview_rear34.png / preview_front.png /
#  preview_rear.png of the drivable body, in the cars' material names)
# Output (assets/bus/): bus.mesh, wheel.mesh, door_open.mesh, door_shut.mesh, stop.mesh (one block
# per material: "mesh <name> <triangles>", then position, normal, uv in metres per vertex), bus.blend.
#
# (2026-11-29, the owner: "add bus where +20 people can go inside ... make it high quality in
#  blender ... bus stop with people waiting".)
# (2026-11-30, the owner: "the bus is really low polygon ... sculpt a highres one ... a driverless
#  bus, high tech, no steering wheel, futuristic".)
#
# THE BUS: a driverless electric shuttle, 8.9 m long, 2.5 m wide, 3.0 m high, the same at both
# ends. Its skin is ONE smooth lofted surface: a cross-section (vertical sides with a little
# tumblehome, a big rounded roof edge, a rolled-under sill) swept along the length and rounded
# into both end faces (radius RE), the windscreens raked back. The grid's lines lie exactly on
# the design's lines (glass band, LED bars, door, pillars), so a cell's material is crisp: the
# glass is flush with the paint. Wheel arches are cut by collapsing the section's lower samples
# onto the arch's circle. It has a thickness (an inner skin 35 mm in, seals where glass and
# door openings meet it).
#   Outside: panoramic glass that wraps round both ends, a cyan halo line along the roof edge,
#   full-width LED bars (white front, red back), destination displays front and back, a sensor
#   panel with cameras low in both ends, lidar pods on the roof's four corners, a sensor bar
#   on the roof's front, a roof module (batteries and air), camera pods instead of mirrors,
#   wheel arches with dark wells and lips, a two-leaf sliding door with a lit frame.
#   Inside: no driver's place - a rear-facing lounge bench in the front, a forward-facing one
#   at the back, six rows of 2 + 2 cantilevered seats, grab poles and ceiling rails with
#   handles, a ceiling spine with light strips, light coves, info screens, lit aisle lines.
# Its origin is the middle of its footprint on the road; it faces Blender +Y (the game's -z).
# Axles at +-3.8 m (rocket.cpp bus_place kW: four single wheels, radius 0.47 m).
# The seats' places are npc.cpp's kBusSeat (keep in step): rows 2.2 .. -1.8 m, +-0.40 / +-0.85;
# the door at Y 2.05 .. 3.25 on the right (npc.cpp bus_door_in / bus_door_out at 2.65).
#
# THE STOP: a glass shelter 4 m long with a bench, a roof, a lit panel and a sign post, on a
# paved strip. Its origin is the middle of its kerb edge; the road lies toward -Y (the game's
# +z in its own frame; the engine turns it to the road).
# Materials are the station's (rocket.cpp kMats g_* / o_*): no new ones.
#
# Blender space: X east, Y north, Z up. Game space: x = X, y = Z, z = -Y.
import bpy, bmesh, math, os
from mathutils import Vector, Matrix

bpy.ops.wm.read_factory_settings(use_empty=True)
OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), 'assets', 'bus')
os.makedirs(OUT, exist_ok=True)
TAU = 2.0 * math.pi
G = {}

WHITE, BLACK, GLASS, CHROME, STEEL, RED, YELLOW, SEAT, LIGHT, LAMP_R, FLOORM, PAVER, WOOD, BLUE = \
    'g_white', 'g_black', 'g_glass', 'g_chrome', 'g_steel', 'g_red', 'g_yellow', 'g_seat', 'g_light', 'g_neon_r', 'g_conc', 'g_paver', 'g_wood', 'g_p_blue'
METAL, DARK, CYAN, LED_W, LCD, LIGHT_C, FABRIC, FLOOR2 = 'g_metal', 'g_roof', 'g_neon_b', 'g_neon_w', 'g_lcd', 'g_light_c', 'o_fabric', 'o_floor'
# The lamps' sections (2026-12-03). Names of this script only: the drivable body.mesh takes the cars' section names
# (CAR_MAT below: s_light the low beam, s_light_lens the lit plate round it, s_light_drl, s_light_brake,
# s_light_amber, s_light_rev; the tail is LAMP_R = s_light_red), the shuttle's bus.mesh keeps the station's
# materials (SHUTTLE_MAT: no new ones there).
X_DRL, X_LOW, X_LENS, X_AMB_F, X_AMB_B, X_AMB, X_BRAKE, X_REV = 'x_drl', 'x_low', 'x_lens', 'x_amb_f', 'x_amb_b', 'x_amb', 'x_brake', 'x_rev'
TGLASS = 'g_glass_t'                       # the bus's tinted (privacy) glass - the shelter's stays clear (rocket.cpp, internal.h glass_shade)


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
    if n is not None and fn.dot(N[0] + N[1] + N[2]) < 0.0:      # wound against its normals (a grid's cells are wound by the grid's
        b, c = c, b; N[1], N[2] = N[2], N[1]; fn.negate()       # row order, not by its outside): the game culls back faces - turn it
    G.setdefault(g, []).extend([(a, N[0], planar_uv(a, fn)), (b, N[1], planar_uv(b, fn)), (c, N[2], planar_uv(c, fn))])


def quad(g, a, b, c, d): tri(g, a, b, c); tri(g, a, c, d)
def quad2(g, a, b, c, d): quad(g, a, b, c, d); quad(g, d, c, b, a)


def box(g, lo, hi):
    x0, y0, z0 = [min(a, b) for a, b in zip(lo, hi)]; x1, y1, z1 = [max(a, b) for a, b in zip(lo, hi)]
    quad(g, (x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1)); quad(g, (x0, y1, z0), (x1, y1, z0), (x1, y0, z0), (x0, y0, z0))
    quad(g, (x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1)); quad(g, (x1, y1, z0), (x0, y1, z0), (x0, y1, z1), (x1, y1, z1))
    quad(g, (x1, y0, z0), (x1, y1, z0), (x1, y1, z1), (x1, y0, z1)); quad(g, (x0, y1, z0), (x0, y0, z0), (x0, y0, z1), (x0, y1, z1))


def fbox(g, O, U, W, lo, hi):
    """A box in a frame of its own: origin O, U across, W outward, Z up; lo / hi in (u, w, z)."""
    O, U, W = Vector(O), Vector(U), Vector(W)
    P = lambda a, b, c: O + U * a + W * b + Vector((0, 0, c))
    mid = P(*[0.5 * (lo[k] + hi[k]) for k in range(3)])
    for ax in range(3):
        o1, o2 = (ax + 1) % 3, (ax + 2) % 3
        for v in (lo[ax], hi[ax]):
            q = []
            for (s1, s2) in ((0, 0), (1, 0), (1, 1), (0, 1)):
                c = [0.0, 0.0, 0.0]; c[ax] = v; c[o1] = (lo, hi)[s1][o1]; c[o2] = (lo, hi)[s2][o2]
                q.append(P(*c))
            if (q[1] - q[0]).cross(q[2] - q[0]).dot((q[0] + q[2]) * 0.5 - mid) < 0: q.reverse()
            quad(g, *q)


def rbox(g, lo, hi, r=0.05, seg=3, M=None):
    """A box with rounded edges: Blender's bevel modifier on a cube, evaluated - smooth normals.
    M (a 4x4 Matrix) places it, about the box's own middle, when given."""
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
    if M is not None:
        c = Vector((0.5 * (x0 + x1), 0.5 * (y0 + y1), 0.5 * (z0 + z1)))
        R3 = M.to_3x3()
        P = lambda p: M @ (p - c) + c
        Nf = lambda n: (R3 @ n).normalized()
    else:
        P = lambda p: p
        Nf = lambda n: n
    for t in em.loop_triangles:
        i0, i1, i2 = t.vertices
        tri(g, P(V[i0].co), P(V[i1].co), P(V[i2].co), (Nf(V[i0].normal), Nf(V[i1].normal), Nf(V[i2].normal)))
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
            tri(g, p0, p0 + b * r, p0 + a * r, (-ax, -ax, -ax)); tri(g, p1, p1 + a * r, p1 + b * r, (ax, ax, ax))


def smooth(e0, e1, x):
    t = max(0.0, min(1.0, (x - e0) / (e1 - e0)))
    return t * t * (3.0 - 2.0 * t)


# ============================================================ grids (the skin)
def grid_normals(P, periodic=False):
    R, C = len(P), len(P[0])
    N = [[Vector((0, 0, 0)) for _ in range(C)] for _ in range(R)]
    for i in range(R if periodic else R - 1):
        i1 = (i + 1) % R
        for j in range(C - 1):
            a, b, c, d = P[i][j], P[i1][j], P[i1][j + 1], P[i][j + 1]
            n = (b - a).cross(c - a) + (c - a).cross(d - a)
            for (ii, jj) in ((i, j), (i1, j), (i1, j + 1), (i, j + 1)): N[ii][jj] += n
    for row in N:
        for n in row:
            if n.length > 1e-12: n.normalize()
            else: n.z = 1.0
    return N


def orient(N, i, j, want):
    """Flips every normal of the grid if the one at (i, j) does not point along `want`."""
    if N[i][j].dot(Vector(want)) < 0:
        for row in N:
            for n in row: n.negate()


def emit_grid(P, N, cellfn, rim=BLACK, xf=None, periodic=False):
    """Every cell (i, j) of the grid: cellfn -> None, or (outer material, inner material or None,
    inner offset). The inner skin sits `offset` in along the normals (0 = the same surface, its
    back). A seal (rim) closes the skin's edge where a thick cell meets a missing or thin one."""
    R, C = len(P), len(P[0])
    X = xf or (lambda p: p)
    info = {}
    for i in range(R if periodic else R - 1):
        i1 = (i + 1) % R
        for j in range(C - 1):
            a, b, c, d = P[i][j], P[i1][j], P[i1][j + 1], P[i][j + 1]
            if ((c - a).cross(d - b)).length < 1e-7: continue
            k = cellfn(i, j)
            if k is not None: info[(i, j)] = k
    for (i, j), (mo, mi, off) in info.items():
        i1 = (i + 1) % R
        cs = [(i, j), (i1, j), (i1, j + 1), (i, j + 1)]
        p = [P[a][b] for a, b in cs]; n = [N[a][b] for a, b in cs]
        tri(mo, X(p[0]), X(p[1]), X(p[2]), (n[0], n[1], n[2])); tri(mo, X(p[0]), X(p[2]), X(p[3]), (n[0], n[2], n[3]))
        if mi is not None:
            q = [p[k] - n[k] * off for k in range(4)]; m = [-n[k] for k in range(4)]
            tri(mi, X(q[0]), X(q[2]), X(q[1]), (m[0], m[2], m[1])); tri(mi, X(q[0]), X(q[3]), X(q[2]), (m[0], m[3], m[2]))
        if off <= 0.0: continue
        mid = (p[0] + p[1] + p[2] + p[3]) * 0.25
        for (di, dj, e0, e1) in ((-1, 0, (i, j), (i, j + 1)), (1, 0, (i1, j), (i1, j + 1)), (0, -1, (i, j), (i1, j)), (0, 1, (i, j + 1), (i1, j + 1))):
            ni, nj = i + di, j + dj
            if periodic: ni %= R
            if not (0 <= ni < (R if periodic else R - 1) and 0 <= nj < C - 1): continue
            nb = info.get((ni, nj))
            if nb is not None and nb[2] > 0.0: continue
            A, B = P[e0[0]][e0[1]], P[e1[0]][e1[1]]
            if (B - A).length < 1e-5: continue
            NA, NB = N[e0[0]][e0[1]], N[e1[0]][e1[1]]
            fn = (B - A).cross(NA)
            if fn.length < 1e-9: continue
            fn.normalize()
            if fn.dot((A + B) * 0.5 - mid) < 0: fn.negate()
            tri(rim, X(A), X(B), X(B - NB * off), (fn, fn, fn)); tri(rim, X(A), X(B - NB * off), X(A - NA * off), (fn, fn, fn))


# ============================================================ the bus's shape
L, W = 8.9, 2.5
HW, Y0, Y1 = W / 2, -L / 2, L / 2          # the front is +Y
RE = 0.25                                  # the ends' rounding
FL = 0.62                                  # the floor
SILL, HEAD, ROOF = 1.10, 2.60, 3.0         # the glass band, the roof's top
DOOR0, DOOR1 = 2.05, 3.25                  # the door opening (front right: +X side), along Y
AXLE, RA, WR = 3.8, 0.54, 0.47             # the axles at +-AXLE, the arches' radius, the wheels'
SKIN = 0.035                               # the skin's thickness
PIL = [-3.0, -1.6, -0.2, 1.2]              # the side windows' pillars (each 0.1 m wide)


def xs(z):
    """The side's half width at height z: a little tumblehome above the belt, tucked in below."""
    if z >= 1.0: return HW - 0.08 * ((z - 1.0) / 1.6) ** 2
    return HW - 0.025 * ((1.0 - z) / 0.7) ** 2


def rake_f(z): return 0.30 * smooth(1.0, 3.0, z)       # the windscreen leans back
def rake_b(z): return 0.12 * smooth(1.0, 3.0, z)
def wf(s): return smooth(Y1 - RE - 0.85, Y1 - RE, s)
def wb(s): return smooth(Y1 - RE - 0.85, Y1 - RE, -s)


def zlow(y):
    """The arch's edge over a wheel: the skin's lowest point at y."""
    for ya in (AXLE, -AXLE):
        dy = y - ya
        if abs(dy) < RA: return WR + math.sqrt(RA * RA - dy * dy)
    return -1.0


# the right half of the cross-section, bottom to the roof's middle: (x, z)
LOWZ = [0.36, 0.43, 0.50, 0.56, 0.66, 0.78, 0.90, 0.96, 1.02, 1.10]
GLZ = [1.25, 1.40, 1.55, 1.70, 1.85, 2.00, 2.15, 2.30, 2.45, 2.52, 2.60]
SEC = [(HW - 0.12, 0.30), (xs(0.33) - 0.012, 0.325)] + [(xs(z), z) for z in LOWZ] + [(xs(z), z) for z in GLZ]
NLOW = 2 + len(LOWZ)                       # samples that the arches may collapse / that inset sideways only
_cx = xs(HEAD) - 0.40
for z in (2.63, 2.68, 2.78, 2.88, 2.94, 2.98):
    t = (z - HEAD) / 0.38
    SEC.append((_cx + 0.40 * math.sqrt(max(0.0, 1.0 - t * t)), z))
for x in (0.62, 0.45, 0.28, 0.12, 0.0):
    SEC.append((x, 2.98 + 0.02 * (1.0 - (x / _cx) ** 2)))
M_SEC = len(SEC)
SECN = []
for k in range(M_SEC):
    if k < NLOW: SECN.append((1.0, 0.0)); continue
    if k == M_SEC - 1: SECN.append((0.0, 1.0)); continue
    a, b = SEC[k - 1], SEC[k + 1]
    tx, tz = b[0] - a[0], b[1] - a[1]
    nx, nz = tz, -tx
    ln = math.hypot(nx, nz)
    if nx < 0 or (abs(nx) < 1e-6 and nz < 0): nx, nz = -nx, -nz
    SECN.append((nx / ln, nz / ln))


def shell_pt(kind, t, k, sx):
    x, z = SEC[k]; nx, nz = SECN[k]
    d = 0.0 if kind == 'L' else RE * (1.0 - math.cos(t))
    x1, z1 = x - d * nx, z - d * nz
    if kind == 'L': y = t - rake_f(z1) * wf(t) + rake_b(z1) * wb(t)
    elif kind == 'F': y = Y1 - RE - rake_f(z1) + RE * math.sin(t)
    else: y = Y0 + RE + rake_b(z1) - RE * math.sin(t)
    if k < NLOW:
        zl = zlow(y)
        if z1 < zl: z1 = zl; x1 = xs(zl) - d
    return Vector((sx * x1, y, z1))


# the stations along the length: rows of the grid
def stations():
    S = [DOOR0, DOOR1, 2.0, 2.10, 2.60, 2.65, 2.70, 3.20, 3.30, 3.35, 1.95]
    for p in PIL: S += [p - 0.05, p + 0.05]
    S += [3.95, -3.95, Y1 - RE, Y0 + RE]
    def add(v):
        if -4.2 - 1e-6 <= v <= 4.2 + 1e-6 and all(abs(v - u) > 0.015 for u in S): S.append(v)
    for ya in (AXLE, -AXLE):
        for q in range(-15, 16): add(ya + q * 0.037)
    v = Y0 + RE
    while v <= Y1 - RE + 1e-6: add(v); v += 0.10
    return sorted(u for u in S if -4.2 - 1e-6 <= u <= 4.2 + 1e-6)


NEND = 7
ROWS = [('B', 0.5 * math.pi * (1.0 - q / NEND)) for q in range(NEND)] + [('L', s) for s in stations()] + [('F', 0.5 * math.pi * q / NEND) for q in range(1, NEND + 1)]
COLS = [(k, -1) for k in range(M_SEC)] + [(k, 1) for k in range(M_SEC - 2, -1, -1)]
SP = [[shell_pt(kind, t, k, sx) for (k, sx) in COLS] for (kind, t) in ROWS]
SN = grid_normals(SP)
orient(SN, len(ROWS) // 2, len(COLS) - 1 - 15, (1, 0, 0))


def cap_y(x, z, xr, front):
    bulge = 0.05 * (1.0 - (x / xr) ** 2) if xr > 1e-4 else 0.0
    return Y1 - rake_f(z) + bulge if front else Y0 + rake_b(z) - bulge


CAPX = [-1.25, -1.1, -0.95, -0.75, -0.6, -0.42, -0.28, -0.14, 0.0, 0.14, 0.28, 0.42, 0.6, 0.75, 0.95, 1.1, 1.25]


def cap_grid(front):
    P = []
    for k in range(M_SEC):
        e = shell_pt('F' if front else 'B', 0.5 * math.pi, k, 1)
        xr, z = e.x, e.z
        P.append([Vector((max(-xr, min(xr, c)), cap_y(max(-xr, min(xr, c)), z, xr, front), z)) for c in CAPX])
    N = grid_normals(P)
    orient(N, 15, len(CAPX) // 2, (0, 1 if front else -1, 0))
    return P, N


def cell_kind(i, j):
    """(region, s, side, nominal z) of the skin's cell (i, j)."""
    (ka, ta), (kb, tb) = ROWS[i], ROWS[i + 1]
    region = 'L' if ka == 'L' and kb == 'L' else ('F' if 'F' in (ka, kb) else 'B')
    s = 0.5 * (ta + tb) if region == 'L' else None
    (k0, s0), (k1, s1) = COLS[j], COLS[j + 1]
    return region, s, (s0 if s0 == s1 else 0), 0.5 * (SEC[k0][1] + SEC[k1][1])


def in_door(region, s, sx, z): return region == 'L' and sx > 0 and DOOR0 < s < DOOR1 and 0.43 < z < HEAD


def side_mat(region, s, sx, z):
    if in_door(region, s, sx, z): return 'DOOR'
    if z < 0.50: return DARK
    if region == 'L' and sx > 0 and (2.00 < s < DOOR0 or DOOR1 < s < 3.30) and 0.66 < z < 2.52: return CYAN    # (the door's lit frame)
    if 0.96 < z < 1.02:
        if region == 'F' or (region == 'L' and s > 3.95): return X_AMB_F        # the bars' ends round the corners: the indicators
        if region == 'B' or (region == 'L' and s < -3.95): return X_AMB_B
    if SILL < z < HEAD:
        if region == 'L' and (any(abs(s - p) < 0.05 for p in PIL) or 1.95 < s < 2.05 or 3.25 < s < 3.35): return BLACK
        return TGLASS
    if HEAD < z < 2.63: return CYAN                                                                       # (the halo line)
    return WHITE


def thick(m):
    if m == TGLASS: return (TGLASS, TGLASS, 0.0)
    return (m, BLACK if m == BLACK else WHITE, SKIN)


def body_cell(i, j):
    m = side_mat(*cell_kind(i, j))
    return None if m == 'DOOR' else thick(m)


def cap_mat(x, z, front):
    if z < 0.50: return DARK
    if 0.56 < z < 0.90 and abs(x) < 0.75: return BLACK
    if 0.96 < z < 1.02: return X_DRL if front else LAMP_R                         # the full-width bars: day running light / tail
    if SILL < z < HEAD: return TGLASS
    if HEAD < z < 2.63: return CYAN
    if 2.68 < z < 2.88 and abs(x) < 0.75: return LCD
    return WHITE


def caps():
    for front in (True, False):
        P, N = cap_grid(front)
        def cf(i, j, P=P, front=front):
            x = 0.25 * (P[i][j].x + P[i + 1][j].x + P[i][j + 1].x + P[i + 1][j + 1].x)
            return thick(cap_mat(x, 0.5 * (SEC[i][1] + SEC[i + 1][1]), front))
        emit_grid(P, N, cf)


# ============================================================ the bus
def housing(ya, sx):
    """A wheel's well: a tunnel over the wheel (dark toward it, white toward the cabin) and a
    plate on its inner side."""
    RH, n = 0.56, 24
    a0, a1 = -0.30, math.pi + 0.30
    xi, xo = 0.86, 1.22
    pt = lambda a, x, r: Vector((sx * x, ya + r * math.cos(a), WR + r * math.sin(a)))
    for k in range(n):
        a, b = a0 + (a1 - a0) * k / n, a0 + (a1 - a0) * (k + 1) / n
        ra, rb = Vector((0, math.cos(a), math.sin(a))), Vector((0, math.cos(b), math.sin(b)))
        tri(BLACK, pt(a, xi, RH), pt(b, xo, RH), pt(b, xi, RH), (-ra, -rb, -rb)); tri(BLACK, pt(a, xi, RH), pt(a, xo, RH), pt(b, xo, RH), (-ra, -ra, -rb))
        tri(WHITE, pt(a, xi - 0.01, RH + 0.03), pt(b, xi - 0.01, RH + 0.03), pt(b, xo, RH + 0.03), (ra, rb, rb)); tri(WHITE, pt(a, xi - 0.01, RH + 0.03), pt(b, xo, RH + 0.03), pt(a, xo, RH + 0.03), (ra, rb, ra))
        c = Vector((sx * xi, ya, WR)); nx = Vector((sx, 0, 0))
        tri(BLACK, c, pt(a, xi, RH), pt(b, xi, RH), (nx, nx, nx))
        c2 = Vector((sx * (xi - 0.01), ya, WR))
        tri(WHITE, c2, pt(b, xi - 0.01, RH + 0.03), pt(a, xi - 0.01, RH + 0.03), (-nx, -nx, -nx))
    # the lip round the arch on the skin
    n2 = 22
    pts = []
    for k in range(n2 + 1):
        a = a0 + (a1 - a0) * k / n2
        z = WR + RA * math.sin(a)
        pts.append(Vector((sx * (xs(max(z, 0.3)) - 0.004), ya + RA * math.cos(a), max(z, 0.30))))
    for p, q in zip(pts[:-1], pts[1:]): cyl(BLACK, p, q, 0.022, 6, caps=False)


def seat(x, y):
    """A cantilevered shell seat facing +Y: the cushion's top at FL + 0.44 (npc.cpp sits there)."""
    rbox(WHITE, (x - 0.225, y - 0.21, FL + 0.31), (x + 0.225, y + 0.235, FL + 0.375), 0.025, 2)          # the pan
    rbox(FABRIC, (x - 0.205, y - 0.19, FL + 0.37), (x + 0.205, y + 0.215, FL + 0.44), 0.03, 2)            # the cushion
    tilt = Matrix.Rotation(math.radians(9.0), 4, 'X')
    rbox(FABRIC, (x - 0.205, y - 0.29, FL + 0.46), (x + 0.205, y - 0.22, FL + 1.00), 0.03, 2, tilt)       # the back
    rbox(WHITE, (x - 0.225, y - 0.335, FL + 0.40), (x + 0.225, y - 0.28, FL + 1.06), 0.025, 2, tilt)     # its shell
    cyl(CHROME, (x - 0.12, y - 0.385, FL + 1.04), (x + 0.12, y - 0.385, FL + 1.04), 0.013, 8)            # the grab handle
    for xo in (-0.12, 0.12): cyl(CHROME, (x + xo, y - 0.385, FL + 1.04), (x + xo, y - 0.35, FL + 0.97), 0.010, 6, caps=False)


def bus(driver=False):
    """driver: the drivable car's body (body.mesh) - a driver's place in front instead of the lounge bench and console."""
    # ---- the skin
    emit_grid(SP, SN, body_cell)
    caps()
    for ya in (AXLE, -AXLE):
        for sx in (-1, 1): housing(ya, sx)
    # the door's step (the floor is stepped down at the door) and its sill edge
    rbox(METAL, (HW - 0.55, DOOR0 + 0.03, 0.34), (HW - 0.04, DOOR1 - 0.03, 0.40), 0.012, 2)
    box(YELLOW, (HW - 0.10, DOOR0 + 0.05, 0.40), (HW - 0.05, DOOR1 - 0.05, 0.404))
    # ---- outside: the sensor panels' cameras, number plates, the charging flap
    for front in (True, False):
        sy = 1 if front else -1
        for x in (-0.32, 0.0, 0.32):
            y = cap_y(x, 0.73, xs(0.73) - RE, front)
            cyl(CHROME, (x, y - sy * 0.01, 0.73), (x, y + sy * 0.012, 0.73), 0.055 if x == 0 else 0.04, 18)
            cyl(BLACK, (x, y + sy * 0.012, 0.73), (x, y + sy * 0.016, 0.73), 0.043 if x == 0 else 0.03, 18)
        for x in (-0.95, 0.95):          # corner radars
            y = cap_y(x, 0.73, xs(0.73) - RE, front)
            rbox(BLACK, (x - 0.06, y - 0.03 * sy, 0.66), (x + 0.06, y + 0.012 * sy, 0.80), 0.02, 2)
        # the lamp units under the bar's ends, between the sensor panel and the corner radars: a dark
        # housing, upright, 0.1 x 0.3 m. Front: three LED cells one over the other (the low beam), each
        # in a lit plate. Back: four chambers, top to bottom tail, brake, indicator, reverse.
        for sx in (-1, 1):
            xc = sx * 0.825
            xr = xs(0.77) - RE
            th = -sy * math.atan(0.1 * xc / (xr * xr))                    # the end face's slope at xc
            U = Vector((math.cos(th), math.sin(th), 0.0)); Wn = Vector((-math.sin(th), math.cos(th), 0.0)) * sy
            O = Vector((xc, cap_y(xc, 0.77, xr, front), 0.0))
            fbox(BLACK, O, U, Wn, (-0.055, -0.012, 0.615), (0.055, 0.008, 0.925))
            if front:
                for k in range(3):
                    z0 = 0.628 + 0.097 * k
                    fbox(X_LENS, O, U, Wn, (-0.046, 0.0, z0), (0.046, 0.011, z0 + 0.090))
                    fbox(X_LOW, O, U, Wn, (-0.030, 0.0, z0 + 0.016), (0.030, 0.015, z0 + 0.074))
            else:
                for k, g in enumerate((X_REV, X_AMB, X_BRAKE, LAMP_R)):
                    z0 = 0.628 + 0.0725 * k
                    fbox(g, O, U, Wn, (-0.046, 0.0, z0), (0.046, 0.013, z0 + 0.066))
        if not front:                                                     # the high brake light on the top of the back glass
            yh = cap_y(0.0, 2.50, xs(2.50) - RE, False)
            box(BLACK, (-0.25, yh - 0.014, 2.478), (0.25, yh + 0.006, 2.522))
            for k in range(8):
                box(X_BRAKE, (-0.24 + 0.06 * k + 0.004, yh - 0.019, 2.486), (-0.18 + 0.06 * k - 0.004, yh, 2.514))
        yp = cap_y(0.0, 0.44, xs(0.44) - RE, front)
        rbox(WHITE, (-0.26, yp - 0.01 * sy, 0.38), (0.26, yp + 0.015 * sy, 0.48), 0.008, 1)               # the number plate
    rbox(BLACK, (-HW - 0.004, -2.80, 0.62), (-HW + 0.02, -2.50, 0.82), 0.01, 2)                              # the charging flap
    box(CYAN, (-HW - 0.006, -2.77, 0.78), (-HW - 0.002, -2.53, 0.795))
    # ---- the roof: lidar pods at the four corners, a sensor bar in front, the roof module
    for sx in (-1, 1):
        for sy in (-1, 1):
            x, y = sx * 0.62, sy * 3.62
            rbox(WHITE, (x - 0.14, y - 0.14, 2.95), (x + 0.14, y + 0.14, 3.08), 0.05, 3)
            cyl(BLACK, (x, y, 3.08), (x, y, 3.21), 0.085, 22, caps=False)
            cyl(CYAN, (x, y, 3.135), (x, y, 3.15), 0.088, 22, caps=False)
            cyl(WHITE, (x, y, 3.21), (x, y, 3.245), 0.092, 22)
            cyl(METAL, (x, y, 3.245), (x, y, 3.255), 0.05, 14)
    rbox(BLACK, (-0.42, 3.42, 2.95), (0.42, 3.66, 3.06), 0.04, 3)                                     # the front sensor bar
    box(CYAN, (-0.36, 3.66, 3.0), (0.36, 3.663, 3.012))
    for x in (-0.25, 0.0, 0.25): cyl(CHROME, (x, 3.655, 3.03), (x, 3.672, 3.03), 0.022, 12)
    rbox(WHITE, (-0.74, -3.0, 2.95), (0.74, 1.6, 3.15), 0.09, 4)                                       # the roof module
    rbox(DARK, (-0.58, -2.75, 3.14), (0.58, -0.55, 3.158), 0.006, 1)                                   # its vents
    for k in range(8): box(BLACK, (-0.52, -2.68 + 0.27 * k, 3.157), (0.52, -2.56 + 0.27 * k, 3.161))
    rbox(BLUE, (-0.58, -0.35, 3.14), (0.58, 1.38, 3.156), 0.006, 1)                                    # solar film
    box(CYAN, (-0.62, 1.58, 3.02), (0.62, 1.605, 3.035))
    # ---- camera pods instead of mirrors: at the roof edge, front and back, looking back / out
    for sx in (-1, 1):
        for (y0, y1, ly) in ((3.30, 3.62, 3.30), (-3.62, -3.30, -3.62)):
            x0, x1 = sorted((sx * 1.08, sx * 1.30))
            rbox(BLACK, (x0, y0, 2.62), (x1, y1, 2.74), 0.045, 3)
            d = -1 if ly > 0 else 1
            lx = sx * 1.22
            cyl(CHROME, (lx, ly + 0.005 * d, 2.68), (lx, ly - 0.012 * d, 2.68), 0.034, 16)
            cyl(BLACK, (lx, ly - 0.012 * d, 2.68), (lx, ly - 0.016 * d, 2.68), 0.025, 16)
            box(CYAN, (sx * 1.296, y0 + 0.1, 2.67), (sx * 1.305, y1 - 0.1, 2.69))                     # its status light
    # ---- inside: the floor (stepped down at the door, narrowed between the wheel wells)
    HXI = HW - SKIN - 0.01
    box(FLOOR2, (-HXI, -3.24, 0.36), (HXI, DOOR0, FL))
    box(FLOOR2, (-HXI, DOOR0, 0.36), (HW - 0.55, 3.24, FL))
    for y0, y1 in ((3.24, 4.38), (-4.38, -3.24)): box(FLOOR2, (-0.84, y0, 0.36), (0.84, y1, FL))
    for sx in (-1, 1): box(CYAN, (sx * 0.19 - 0.008, -3.2, FL), (sx * 0.19 + 0.008, 1.9, FL + 0.004))         # lit aisle lines
    # the seats: six rows of 2 + 2 (npc.cpp kBusSeat: rows at y 2.2 .. -1.8, x +-0.40 / +-0.85)
    for row in range(6):
        y = 2.2 - 0.8 * row
        for sx in (-1, 1):
            xs_ = [x for x in (sx * 0.40, sx * 0.85) if not (x > 0 and DOOR0 - 0.45 < y < DOOR1 + 0.1)]      # (the door's place)
            for x in xs_: seat(x, y)
            if xs_:   # the cantilever beam from the wall under the pair
                xa = min(abs(x) for x in xs_) - 0.17
                x0, x1 = sorted((sx * xa, sx * HXI))
                rbox(METAL, (x0, y - 0.08, FL + 0.22), (x1, y + 0.06, FL + 0.31), 0.02, 2)
                rbox(METAL, (sx * (HXI - 0.06), y - 0.10, FL + 0.10), (sx * HXI, y + 0.08, FL + 0.40), 0.015, 2)   # its wall plate
    # the lounge benches: rear-facing at the front (where a driver once sat), forward-facing at the back
    for sy in (1, -1):
        if driver and sy > 0: driver_place(); continue
        yb, yf = (3.40, 3.90) if sy > 0 else (-3.90, -3.40)
        rbox(WHITE, (-0.83, yb, FL), (0.83, yf, FL + 0.37), 0.04, 3)
        rbox(FABRIC, (-0.80, yb + 0.02, FL + 0.37), (0.80, yf - 0.02, FL + 0.45), 0.035, 2)
        bb = (yf - 0.02, yf + 0.08) if sy > 0 else (yb - 0.08, yb + 0.02)
        rbox(FABRIC, (-0.80, bb[0], FL + 0.45), (0.80, bb[1], FL + 1.02), 0.035, 2)
        sb = (bb[1], bb[1] + 0.05) if sy > 0 else (bb[0] - 0.05, bb[0])
        rbox(WHITE, (-0.83, sb[0], FL), (0.83, sb[1], FL + 1.08), 0.02, 2)
        for x in (-0.84, 0.84): rbox(WHITE, (x - 0.03, yb, FL + 0.37), (x + 0.03, yf, FL + 0.62), 0.015, 2)   # arm rests
        # a console under the windscreen with a screen on its top, a lit edge
        cy0, cy1 = (4.02, 4.36) if sy > 0 else (-4.36, -4.02)
        rbox(WHITE, (-0.84, cy0, FL), (0.84, cy1, FL + 0.52), 0.05, 3)        # (between the wheel wells: at 1.0 it stood in them, and the tyres in it)
        box(LCD, (-0.6, cy0 + 0.06, FL + 0.52), (0.6, cy1 - 0.10, FL + 0.524))
        box(CYAN, (-0.80, cy0 - 0.004 if sy > 0 else cy1, FL + 0.46), (0.80, cy0 if sy > 0 else cy1 + 0.004, FL + 0.475))
        # the big route screen high under the glass, facing the cabin
        ys = 3.98 if sy > 0 else -3.98
        rbox(BLACK, (-0.68, ys - 0.03, 2.22), (0.68, ys + 0.03, 2.58), 0.02, 2)
        box(LCD, (-0.64, ys - 0.034 * sy - 0.002, 2.25), (0.64, ys - 0.034 * sy + 0.002, 2.55))
    # the ceiling: a spine with light strips, light coves over the windows, rails with handles, screens
    rbox(WHITE, (-0.40, -3.95, 2.78), (0.40, 3.95, 2.96), 0.07, 3)
    for sx in (-1, 1):
        x0, x1 = sorted((sx * 0.25, sx * 0.37))
        box(LIGHT_C, (x0, -3.85, 2.776), (x1, 3.85, 2.781))
        x0, x1 = sorted((sx * 1.06, sx * 1.12))
        box(LIGHT_C, (x0, -4.0, 2.60), (x1, 4.0, 2.625))
        rbox(WHITE, (sx * 1.04, -4.0, 2.625), (sx * 1.14, 4.0, 2.66), 0.01, 1)                           # the cove's lip
        cyl(CHROME, (sx * 0.52, -3.3, 2.56), (sx * 0.52, 3.2, 2.56), 0.017, 10)
        for y in (-3.0, -1.4, 0.2, 1.8):
            cyl(CHROME, (sx * 0.52, y, 2.56), (sx * 0.45, y, 2.84), 0.012, 8, caps=False)
        for y in (-2.6, -1.8, -1.0, -0.2, 0.6, 1.4, 2.6):
            cyl(BLACK, (sx * 0.52, y, 2.545), (sx * 0.52, y, 2.36), 0.009, 6, caps=False)
            rbox(WHITE, (sx * 0.52 - 0.012, y - 0.06, 2.28), (sx * 0.52 + 0.012, y + 0.06, 2.37), 0.01, 2)
    for y in (0.95, -2.25):           # hanging info screens, both faces lit
        rbox(BLACK, (-0.34, y - 0.03, 2.40), (0.34, y + 0.03, 2.62), 0.015, 2)
        cyl(METAL, (0.0, y, 2.62), (0.0, y, 2.78), 0.02, 8, caps=False)
        for sy in (-1, 1): box(LCD, (-0.31, y + sy * 0.031 - 0.002, 2.42), (0.31, y + sy * 0.031 + 0.002, 2.60))
    # grab poles at the aisle (between the rows) and by the door, each with a lit ring
    poles = [(-0.21, 1.83), (0.21, 1.83), (-0.21, 0.23), (0.21, 0.23), (-0.21, -1.37), (0.21, -1.37), (0.62, 1.98), (0.62, 3.32)]
    for (x, y) in poles:
        cyl(CHROME, (x, y, FL), (x, y, 2.80), 0.018, 10)
        cyl(CYAN, (x, y, 1.62), (x, y, 1.66), 0.0195, 10, caps=False)


def wheel():
    """One wheel at the origin, its axle along X, the outer face toward +X: a tyre with three
    grooves round it and lateral notches, a dark rim lip, an aero cover (white with eight dark
    slots - they show it turning), a lit ring, a chrome hub; plain steel on the inner side."""
    prof = [  # (x, r, material of the segment to the next point)
        (-0.09, 0.0, STEEL), (-0.10, 0.20, STEEL), (-0.115, 0.305, BLACK),
        (-0.135, 0.33, BLACK), (-0.146, 0.37, BLACK), (-0.146, 0.40, BLACK), (-0.140, 0.43, BLACK), (-0.128, 0.452, BLACK), (-0.112, 0.465, BLACK),
        (-0.095, 0.47, BLACK), (-0.061, 0.47, BLACK), (-0.060, 0.458, BLACK), (-0.050, 0.458, BLACK), (-0.049, 0.47, BLACK),
        (-0.006, 0.47, BLACK), (-0.005, 0.458, BLACK), (0.005, 0.458, BLACK), (0.006, 0.47, BLACK),
        (0.049, 0.47, BLACK), (0.050, 0.458, BLACK), (0.060, 0.458, BLACK), (0.061, 0.47, BLACK), (0.095, 0.47, BLACK),
        (0.112, 0.465, BLACK), (0.128, 0.452, BLACK), (0.140, 0.43, BLACK), (0.146, 0.40, BLACK), (0.146, 0.37, BLACK), (0.135, 0.33, BLACK),
        (0.115, 0.305, METAL), (0.125, 0.300, METAL), (0.132, 0.292, WHITE),
        (0.130, 0.275, WHITE), (0.126, 0.25, WHITE), (0.122, 0.225, WHITE), (0.120, 0.205, CYAN),
        (0.121, 0.198, BLACK), (0.124, 0.185, BLACK), (0.128, 0.135, CHROME),
        (0.136, 0.125, CHROME), (0.148, 0.105, CHROME), (0.156, 0.075, CHROME), (0.160, 0.04, CHROME), (0.161, 0.0, CHROME),
    ]
    SEG = 64
    P = []
    for i in range(SEG):
        a = TAU * i / SEG
        row = []
        for (x, r, _) in prof:
            if abs(r - 0.47) < 1e-6 and i % 4 == 0: r = 0.461           # (lateral notches across the tread)
            row.append(Vector((x, r * math.cos(a), r * math.sin(a))))
        P.append(row)
    N = grid_normals(P, periodic=True)
    orient(N, 1, 14, (0, math.cos(TAU / SEG), math.sin(TAU / SEG)))
    def cf(i, j):
        m = prof[j][2]
        if m == WHITE and (i % 8) in (0, 1): m = BLACK
        return (m, None, 0.0)
    emit_grid(P, N, cf, periodic=True)


def door(open_):
    """The door's two leaves: the skin's own cells in the opening, given a thickness. Shut they
    fill it; open they have slid back, one behind the other, outside the skin."""
    for leaf in (0, 1):
        lo, hi = (DOOR0, 2.65) if leaf == 0 else (2.65, DOOR1)
        def cf(i, j, lo=lo, hi=hi):
            region, s, sx, z = cell_kind(i, j)
            if not in_door(region, s, sx, z) or not lo < s < hi: return None
            if s < lo + 0.05 or s > hi - 0.05 or z > 2.52: m = BLACK
            elif z < 0.50: m = DARK
            elif z < 0.66: m = WHITE
            else: m = TGLASS
            return (m, TGLASS if m == TGLASS else WHITE, 0.0 if m == TGLASS else 0.03)
        off = Vector((0.045, -0.60, 0.0)) if leaf == 0 else Vector((0.09, -1.20, 0.0))
        emit_grid(SP, SN, cf, xf=(lambda p, off=off: p + off) if open_ else None)
        # a lit stripe on each leaf's meeting edge, a handle bar inside
        if not open_:
            ye = 2.65 - 0.02 if leaf == 0 else 2.65 + 0.02
            cyl(CHROME, (HW - SKIN - 0.06, ye, FL + 0.55), (HW - SKIN - 0.06, ye, FL + 1.35), 0.014, 8)


# ============================================================ the drivable bus (2026-12-01)
# The owner: "make sure we can drive every car". When a player takes the shuttle it becomes one of the
# players' cars (vk_engine/jeep.cpp, car kind "bus" in npc/car_kinds.h): assets/bus/car.json, body.mesh,
# wheel.mesh, steering.mesh like every car folder. Its body is the same shuttle with the door shut and,
# where the front lounge bench was, a driver's place: a forward-facing driver's seat on the left and one
# beside it, a dashboard under the windscreen with a screen and a leg well, two pedals, a steering column
# (the wheel itself is steering.mesh, placed by the game at "steering_hub"). The materials are renamed to
# the cars' (jeep.cpp kSMats: s_paint takes the paint, s_glass breaks, s_light / s_light_red are the
# lamps).
DRV_X, DRV_Y = -0.45, 3.45                 # the driver's seat (Blender), its cushion's top at FL + 0.44
HUB = (DRV_X, 3.86, 1.50)                  # the steering wheel's middle (Blender)


def driver_place():
    seat(DRV_X, DRV_Y)
    seat(-DRV_X, DRV_Y)
    rbox(METAL, (DRV_X - 0.20, DRV_Y - 0.25, FL), (DRV_X + 0.20, DRV_Y + 0.15, FL + 0.31), 0.02, 2)        # their pedestals
    rbox(METAL, (-DRV_X - 0.20, DRV_Y - 0.25, FL), (-DRV_X + 0.20, DRV_Y + 0.15, FL + 0.31), 0.02, 2)
    # the dashboard: high over a leg well, a screen on its top, a lit edge; a toe board under it
    rbox(WHITE, (-0.84, 3.98, FL + 0.55), (0.84, 4.36, FL + 0.98), 0.05, 3)
    box(LCD, (-0.70, 4.04, FL + 0.98), (0.70, 4.30, FL + 0.984))
    box(CYAN, (-0.80, 3.976, FL + 0.90), (0.80, 3.98, FL + 0.915))
    rbox(DARK, (-0.84, 4.16, FL), (0.84, 4.36, FL + 0.55), 0.02, 2)
    for x, w in ((DRV_X + 0.11, 0.05), (DRV_X - 0.08, 0.07)):                                               # accelerator, brake
        rbox(BLACK, (x - w, 4.06, FL + 0.06), (x + w, 4.12, FL + 0.24), 0.01, 1)
    # the steering column from the dash to the wheel
    cyl(BLACK, (DRV_X, 4.10, FL + 0.70), (HUB[0], HUB[1] + 0.06, HUB[2] - 0.03), 0.035, 12)


def steering():
    """The steering wheel at the origin, in its own plane (Blender XZ), its axis along Blender Y (the
    game's z): a rim, three spokes, a hub - the game spins it and tilts it to the column."""
    R, N = 0.20, 32
    for i in range(N):
        a0, a1 = TAU * i / N, TAU * (i + 1) / N
        cyl(BLACK, (R * math.cos(a0), 0.0, R * math.sin(a0)), (R * math.cos(a1), 0.0, R * math.sin(a1)), 0.017, 8, caps=False)
    for a in (math.radians(-90), math.radians(30), math.radians(150)):
        cyl(METAL, (0.0, 0.0, 0.0), (R * math.cos(a), 0.0, R * math.sin(a)), 0.012, 6, caps=False)
    cyl(BLACK, (0.0, -0.02, 0.0), (0.0, 0.03, 0.0), 0.055, 16)
    box(CYAN, (-0.03, -0.022, -0.01), (0.03, -0.020, 0.01))


CAR_MAT = {WHITE: 's_paint', BLACK: 's_paint_dark', DARK: 's_paint_dark', GLASS: 's_glass', TGLASS: 's_glass',
           CHROME: 's_metal', STEEL: 's_metal', METAL: 's_metal', RED: 's_red', YELLOW: 's_yellow',
           SEAT: 's_seat', FABRIC: 's_seat', LIGHT: 's_light', LED_W: 's_light', LAMP_R: 's_light_red',
           X_DRL: 's_light_drl', X_LOW: 's_light', X_LENS: 's_light_lens', X_AMB_F: 's_light_amber', X_AMB_B: 's_light_amber',
           X_AMB: 's_light_amber', X_BRAKE: 's_light_brake', X_REV: 's_light_rev',
           CYAN: 's_blue', BLUE: 's_blue', LCD: 's_gauge', LIGHT_C: 's_gauge', FLOORM: 's_dash', FLOOR2: 's_dash'}


# the shuttle (bus.mesh) keeps the station's materials: its bars white in front and red behind as before
SHUTTLE_MAT = {X_DRL: LED_W, X_LOW: LED_W, X_LENS: CHROME, X_AMB_F: LED_W, X_AMB_B: LAMP_R, X_AMB: YELLOW, X_BRAKE: LAMP_R, X_REV: LED_W}
LAMP_SECTIONS = ('s_light', 's_light_lens', 's_light_drl', 's_light_red', 's_light_brake', 's_light_amber', 's_light_rev')


def lamps_face_out(merged):
    """Every lamp triangle is wound to its normals (the game culls back faces and takes a lamp cluster's axis
    from them), and each section's outermost face at an end looks out of that end."""
    for g in LAMP_SECTIONS:
        v = merged[g]
        far = {}
        for i in range(0, len(v), 3):
            (a, na, _), (b, nb, _), (c, nc, _) = v[i:i + 3]
            fn = (b - a).cross(c - a).normalized()
            assert fn.dot(na + nb + nc) > 0.0, 'body.mesh: a %s triangle is wound inside out' % g
            sy = 1 if a.y + b.y + c.y > 0 else -1
            d = sy * (a.y + b.y + c.y) / 3.0
            if sy not in far or d > far[sy][0]: far[sy] = (d, sy * fn.y)
        for sy, (d, out) in far.items(): assert out > 0.5, 'body.mesh: the %s face at the %s end looks inward' % (g, 'front' if sy > 0 else 'rear')


def write_car(name):
    """As write(), with the cars' material names (several of ours to one of theirs: merged)."""
    merged = {}
    for g, v in G.items(): merged.setdefault(CAR_MAT.get(g, 's_paint_dark'), []).extend(v)
    if name == 'body.mesh':
        for g in LAMP_SECTIONS: assert len(merged.get(g, [])) >= 3, 'body.mesh: lamp section %s is empty' % g
        lamps_face_out(merged)
    with open(os.path.join(OUT, name), 'w') as f:
        for g, v in merged.items():
            f.write('mesh %s %d\n' % (g, len(v) // 3))
            for p, n, uv in v:
                f.write('%.4f %.4f %.4f %.3f %.3f %.3f %.4f %.4f\n' % (p.x, p.z, -p.y, n.x, n.z, -n.y, uv[0], uv[1]))
    return sum(len(v) for v in merged.values()) // 3


def car_json():
    import json
    g = lambda x, y, z: [round(x, 4), round(z, 4), round(-y, 4)]        # Blender -> game
    hip = g(DRV_X, DRV_Y + 0.02, FL + 0.49)
    j = {
        "comment": "the shuttle bus as a players' car (tools/bus/make_bus.py). engine frame: +y up, front = -z, +x = right; metres. body.mesh origin = on the ground under the middle of the wheelbase",
        "wheel_radius": WR, "wheel_width": 0.29, "wheelbase": 2 * AXLE, "track": 2 * 1.04,
        "wheel_mesh_axle_axis": [1, 0, 0],
        "wheels": {"front_left": g(-1.04, AXLE, WR), "front_right": g(1.04, AXLE, WR), "rear_left": g(-1.04, -AXLE, WR), "rear_right": g(1.04, -AXLE, WR)},
        "seat_driver": [hip[0], round(hip[1] + 0.52, 4), hip[2]],
        "seat_passenger": [-hip[0], round(hip[1] + 0.52, 4), hip[2]],
        "hip_driver": hip,
        "legs": 0.0,
        "pedal_gas": g(DRV_X + 0.11, 4.09, FL + 0.16),
        "floor_y": FL,
        "foot_rest": [round(DRV_X - 0.20, 4), round(-4.02, 4)],
        "seat_back_deg": 9.0,
        "steering_hub": g(*HUB),
        "steering_axis": [0.0, 0.34202, 0.93969],
        "steering_tilt_deg": 20.0,
        "steering_mesh_axis": [0, 0, 1],
        "headlights": [g(-0.90, Y1 - 0.05, 0.99), g(0.90, Y1 - 0.05, 0.99)],
        "tail_lights": [g(-0.90, Y0 + 0.05, 0.99), g(0.90, Y0 + 0.05, 0.99)],
        "exit_left": g(-2.05, DRV_Y, 0.0),
        "exit_right": g(2.05, 0.5 * (DOOR0 + DOOR1), 0.0),
        "bounds_min": [-HW - 0.06, 0.30, -Y1], "bounds_max": [HW + 0.06, 3.26, -Y0],
        "collision_boxes": [
            {"name": "body", "center": [0.0, 1.68, 0.0], "half_extents": [HW - 0.02, 1.30, Y1 - 0.05]},
        ],
    }
    with open(os.path.join(OUT, 'car.json'), 'w') as f: json.dump(j, f, indent=2)


def stats(name, n): print('%-16s %6d triangles' % (name, n))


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
    merged = {}
    for g, v in G.items(): merged.setdefault(SHUTTLE_MAT.get(g, g), []).extend(v)
    with open(os.path.join(OUT, name), 'w') as f:
        for g, v in merged.items():
            f.write('mesh %s %d\n' % (g, len(v) // 3))
            for p, n, uv in v:
                f.write('%.4f %.4f %.4f %.3f %.3f %.3f %.4f %.4f\n' % (p.x, p.z, -p.y, n.x, n.z, -n.y, uv[0], uv[1]))
    return sum(len(v) for v in G.values()) // 3


def to_blend(col_name):
    col = bpy.data.collections.new(col_name); bpy.context.scene.collection.children.link(col)
    for g, v in G.items():
        me = bpy.data.meshes.new(col_name + '_' + g)
        me.from_pydata([tuple(p) for p, _, _ in v], [], [(i, i + 1, i + 2) for i in range(0, len(v), 3)]); me.update()
        col.objects.link(bpy.data.objects.new(col_name + '_' + g, me))


wheel(); stats('wheel.mesh', write('wheel.mesh')); to_blend('wheel'); G.clear()
door(True); stats('door_open.mesh', write('door_open.mesh')); G.clear()
door(False); stats('door_shut.mesh', write('door_shut.mesh')); to_blend('door'); G.clear()
bus()
stats('bus.mesh', write('bus.mesh'))
for g, v in sorted(G.items(), key=lambda kv: -len(kv[1])): print('   %-10s %6d' % (g, len(v) // 3))
to_blend('bus')
bpy.ops.wm.save_as_mainfile(filepath=os.path.join(OUT, 'bus.blend'))
G.clear()
stop()
stats('stop.mesh', write('stop.mesh'))
# the drivable bus (above, "the drivable bus"): its body, steering wheel and car.json
G.clear()
bus(driver=True); door(False)
stats('body.mesh', write_car('body.mesh')); G.clear()
steering(); stats('steering.mesh', write_car('steering.mesh')); G.clear()
car_json()


# ================================================================== preview renders (BUS_PREVIEW=1)
def preview():
    COLS = {'s_paint': (0.86, 0.87, 0.88), 's_paint_dark': (0.04, 0.04, 0.045), 's_glass': (0.10, 0.14, 0.18), 's_metal': (0.70, 0.70, 0.70),
            's_red': (0.70, 0.03, 0.03), 's_yellow': (0.90, 0.72, 0.03), 's_seat': (0.25, 0.28, 0.40), 's_blue': (0.05, 0.70, 0.90),
            's_gauge': (0.80, 0.85, 0.90), 's_dash': (0.20, 0.20, 0.21),
            's_light': (1.0, 0.98, 0.88), 's_light_lens': (0.72, 0.74, 0.80), 's_light_drl': (0.75, 0.90, 1.0), 's_light_red': (0.85, 0.04, 0.03),
            's_light_brake': (0.55, 0.0, 0.0), 's_light_amber': (1.0, 0.55, 0.05), 's_light_rev': (0.93, 0.93, 0.90)}
    G.clear(); bus(driver=True); door(False)
    merged = {}
    for g, v in G.items(): merged.setdefault(CAR_MAT.get(g, 's_paint_dark'), []).extend(v)
    G.clear()
    for ob in list(bpy.data.objects): bpy.data.objects.remove(ob)
    sc = bpy.context.scene
    for g, v in merged.items():
        me = bpy.data.meshes.new('pv_' + g)
        me.from_pydata([tuple(p) for p, _, _ in v], [], [(i, i + 1, i + 2) for i in range(0, len(v), 3)]); me.update()
        m = bpy.data.materials.new('pv_' + g); c = COLS.get(g, (0.5, 0.5, 0.5)); m.diffuse_color = (c[0], c[1], c[2], 1.0)
        me.materials.append(m)
        sc.collection.objects.link(bpy.data.objects.new('pv_' + g, me))
    gm = bpy.data.meshes.new('ground'); gm.from_pydata([(-20, -20, 0), (20, -20, 0), (20, 20, 0), (-20, 20, 0)], [], [(0, 1, 2, 3)])
    gmat = bpy.data.materials.new('ground'); gmat.diffuse_color = (0.55, 0.55, 0.52, 1.0); gm.materials.append(gmat)
    sc.collection.objects.link(bpy.data.objects.new('ground', gm))
    sc.render.engine = 'BLENDER_WORKBENCH'
    sc.render.resolution_x, sc.render.resolution_y = 1280, 720
    sc.render.image_settings.file_format = 'PNG'
    sh = sc.display.shading
    sh.light = 'STUDIO'; sh.color_type = 'MATERIAL'; sh.show_backface_culling = True; sh.show_cavity = True; sh.show_shadows = False     # (back faces culled, as the game draws: a face wound inside out shows as a hole)
    sc.world = bpy.data.worlds.new('w'); sc.world.color = (0.75, 0.80, 0.86)
    cam = bpy.data.cameras.new('cam'); cob = bpy.data.objects.new('cam', cam)
    sc.collection.objects.link(cob); sc.camera = cob
    for name, pos, look, lens in (('front34', (5.5, 10.5, 3.2), (0.0, 1.5, 1.4), 35.0), ('rear34', (-5.5, -10.5, 3.2), (0.0, -1.5, 1.4), 35.0),
                                  ('front', (0.5, 9.5, 1.3), (0.0, 4.4, 1.2), 50.0), ('rear', (-0.5, -9.5, 1.3), (0.0, -4.4, 1.2), 50.0)):
        cob.location = Vector(pos)
        cob.rotation_euler = (Vector(look) - Vector(pos)).to_track_quat('-Z', 'Y').to_euler()
        cam.lens = lens; cam.clip_start = 0.05; cam.clip_end = 200.0
        sc.render.filepath = os.path.join(OUT, 'preview_%s.png' % name)
        bpy.ops.render.render(write_still=True)
        print('BUS preview', sc.render.filepath)


if os.environ.get('BUS_PREVIEW') == '1':
    preview()
