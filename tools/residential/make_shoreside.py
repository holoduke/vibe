# Builds SHORESIDE - the residential quarter between the south highway and the coast - in Blender
# and exports it for the game:
#   blender -b --python tools/residential/make_shoreside.py
#
# (2026-12-03, the owner: "half way the intersection and the tower make a residential area. between
#  road and the coast. use blender to create high quality middle class houses. most are workers for
#  the airfield and moonbase. really make it complete. houses, parking, interiors ... make sure the
#  entire area is optimized for closeup, medium to large distances. objects, groups, lods".)
#
# Output: THE PLACE PACKAGE assets/places/shoreside/ (engine/place_package.h; docs/ARCHITECTURE.md "Places as data").
# place.pkg, the manifest, is written here too: its materials, colour sets and distances are the table PKG below, and
# every plot is a `plot` line of it. After a run nothing else is needed (the far model is made when the designs are read).
#   house_a .. house_e .mesh   one PLOT each (18 x 22 m: the house, its drive, path, patio, bins,
#                              mailbox) in the plot's own frame. Groups are "<set>.<material>":
#                                s   the shell: walls (both skins), roof, windows, doors, slabs
#                                p   props: bins, mailbox, patio furniture, gutters' downpipes
#                                l1  the simplified house (plain walls, window and door quads, roof planes)
#                                l2  the far box (walls, roof planes, the larger windows)
#   house_a_in .. .mesh        set i: the rooms' furniture and fittings (read only when near)
#   house_*.col                colliders, lamps, roofs, grass-free rectangles, paved pads, pots,
#                              the number plate's place, the parking spot - the plot's frame
#   street.mesh / street.col   the quarter's streets, pavements, car park, lamps, fences, playground: sets s, l2,
#                              `lamp` (the street lamps' heads: drawn at every distance) and p - what stands along
#                              the street, cut into 32 m cells, each a group `p.<material>@110` (drawn within 110 m),
#                              and the HOUSE NUMBERS' figures where each plot's plate is (`p.number@38`)
#   place.pkg                  the manifest; WHERE EVERY PLOT STANDS is its
#                                plot <design> <mirrored 0|1> <colours> <quarter turns> <x> <y> <z> <number>
#   shoreside.nav              where its residents stand, sit and walk (src/npc: World::add_site)
#   shoreside.blend            the same geometry, to look at
#
# The game side: the one loader of all place packages, src/engine/vk_engine/places/package_stream.cpp (it places every
# plot as instances of its design, picks a level of detail per house, streams the rooms).
#
# THE PLOT'S FRAME (Blender): X along the street (right, seen from the street), Y into the plot
# (0 = the pavement's back edge, 22 = the back boundary), Z up (0 = the terrace). The house
# faces -Y. Game space: x = X, y = Z, z = -Y. THE QUARTER'S FRAME: X east, Y north, origin at its
# middle on the terrace (game 1916, 48.5, 2715 - assets/world/home.places `shoreside`).
#
# One code path makes all levels of detail: every design function runs three times (LOD 0, 1, 2);
# the helpers leave out what a level does not have.
import bpy, math, os, random
from contextlib import contextmanager
from mathutils import Vector

bpy.ops.wm.read_factory_settings(use_empty=True)
OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), 'assets', 'places', 'shoreside')
os.makedirs(OUT, exist_ok=True)
TAU = 2.0 * math.pi
RNG = random.Random(7)

T, TI, F0, SLAB = 0.24, 0.10, 0.32, 0.30        # outer wall, partition, ground floor's level, floor slab
F1 = F0 + 2.90                                  # the upper floor
ZA, ZP = 0.06, 0.20                             # asphalt's top, pavement's (and a drive's) top


class Model:
    def __init__(s, name):
        s.name = name; s.G = {}; s.COL = []; s.L = []; s.LIN = []; s.SH = []; s.NG = []; s.PAD = []; s.TXT = []; s.MOW = []; s.DOORS = []


M = None; SET = 's'; LOD = 0; SKIP = False; XFS = []; FR = 'frame'; WINN = [0]
UP = Vector((0, 0, 1))


@contextmanager
def part(s):
    global SET, SKIP
    o = (SET, SKIP); SET = s; SKIP = SKIP or (LOD > 0 and s != 's')
    yield
    SET, SKIP = o


@contextmanager
def detail(maxlod=0):
    global SKIP
    o = SKIP; SKIP = SKIP or LOD > maxlod
    yield
    SKIP = o


@contextmanager
def xf(swap=False, sx=1.0, sy=1.0, tx=0.0, ty=0.0):
    XFS.append((swap, sx, sy, tx, ty))
    yield
    XFS.pop()


def at(x, y, r=0):
    """Quarter turns counter-clockwise (seen from above), then a move."""
    r &= 3
    if r == 0: return xf(False, 1, 1, x, y)
    if r == 1: return xf(True, -1, 1, x, y)
    if r == 2: return xf(False, -1, -1, x, y)
    return xf(True, 1, -1, x, y)


def mirror_x(c=0.0): return xf(False, -1, 1, 2 * c, 0)


def xp(p):
    x, y, z = p[0], p[1], p[2]
    for (sw, sx, sy, tx, ty) in reversed(XFS):
        if sw: x, y = y, x
        x, y = sx * x + tx, sy * y + ty
    return Vector((x, y, z))


def xn(n):
    x, y, z = n[0], n[1], n[2]
    for (sw, sx, sy, tx, ty) in reversed(XFS):
        if sw: x, y = y, x
        x, y = sx * x, sy * y
    return Vector((x, y, z))


def planar_uv(p, n):
    if abs(n.z) > 0.95: t, b = Vector((1, 0, 0)), Vector((0, 1, 0))
    else:
        t = UP.cross(n).normalized()
        b = n.cross(t).normalized()
    return (p.dot(t), -p.dot(b))


def tri(g, a, b, c, n=None):
    """A triangle whose front is where its corners run counter-clockwise (before the frame's transform)."""
    if SKIP: return
    fa, fb, fc = Vector(a), Vector(b), Vector(c)
    fn0 = (fb - fa).cross(fc - fa)
    if fn0.length < 1e-10: return
    a, b, c = xp(a), xp(b), xp(c)
    fn = xn(fn0).normalized()
    N = [fn, fn, fn] if n is None else [xn(x).normalized() for x in n]
    key = ('l%d' % LOD if LOD else SET) + '.' + g
    M.G.setdefault(key, []).extend([(a, N[0], planar_uv(a, fn)), (b, N[1], planar_uv(b, fn)), (c, N[2], planar_uv(c, fn))])


def quad(g, a, b, c, d): tri(g, a, b, c); tri(g, a, c, d)
def quad2(g, a, b, c, d): quad(g, a, b, c, d); quad(g, d, c, b, a)


def opoly(g, pts, nrm):
    """A flat convex polygon facing `nrm`."""
    pts = [Vector(p) for p in pts]
    fn = (pts[1] - pts[0]).cross(pts[2] - pts[0])
    if fn.dot(Vector(nrm)) < 0: pts = pts[::-1]
    for i in range(1, len(pts) - 1): tri(g, pts[0], pts[i], pts[i + 1])


def addcol(lo, hi):
    if LOD or SKIP: return
    a, b = xp(lo), xp(hi)
    M.COL.append(((min(a.x, b.x), min(a.y, b.y), min(a.z, b.z)), (max(a.x, b.x), max(a.y, b.y), max(a.z, b.z))))


def box(g, lo, hi, col=False):
    x0, y0, z0 = [min(a, b) for a, b in zip(lo, hi)]; x1, y1, z1 = [max(a, b) for a, b in zip(lo, hi)]
    quad(g, (x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1))
    quad(g, (x0, y1, z0), (x1, y1, z0), (x1, y0, z0), (x0, y0, z0))
    quad(g, (x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1))
    quad(g, (x1, y1, z0), (x0, y1, z0), (x0, y1, z1), (x1, y1, z1))
    quad(g, (x1, y0, z0), (x1, y1, z0), (x1, y1, z1), (x1, y0, z1))
    quad(g, (x0, y1, z0), (x0, y0, z0), (x0, y0, z1), (x0, y1, z1))
    if col: addcol((x0, y0, z0), (x1, y1, z1))


def hexa(g, o, ex, ey, ez):
    """A box from a corner and three edges (any way round)."""
    o, ex, ey, ez = Vector(o), Vector(ex), Vector(ey), Vector(ez)
    c = o + (ex + ey + ez) * 0.5
    for (p, u, v) in ((o, ex, ey), (o + ez, ex, ey), (o, ex, ez), (o + ey, ex, ez), (o, ey, ez), (o + ex, ey, ez)):
        opoly(g, [p, p + u, p + u + v, p + v], (p + (u + v) * 0.5) - c)


def cyl(g, p0, p1, r, seg=8, caps=True):
    p0, p1 = Vector(p0), Vector(p1)
    ax = (p1 - p0).normalized()
    u = ax.cross(UP)
    if u.length < 1e-4: u = ax.cross(Vector((1, 0, 0)))
    u.normalize(); v = ax.cross(u)
    ring = [(u * math.cos(TAU * i / seg) + v * math.sin(TAU * i / seg)) for i in range(seg)]
    for i in range(seg):
        a, b = ring[i], ring[(i + 1) % seg]
        tri(g, p0 + a * r, p0 + b * r, p1 + b * r, (a, b, b)); tri(g, p0 + a * r, p1 + b * r, p1 + a * r, (a, b, a))
        if caps:
            tri(g, p0, p0 + b * r, p0 + a * r); tri(g, p1, p1 + a * r, p1 + b * r)


def ball(g, c, r, sz=1.0, seg=8, rings=5):
    c = Vector(c)
    def P(i, j):
        th = math.pi * j / rings; ph = TAU * i / seg
        return Vector((r * math.sin(th) * math.cos(ph), r * math.sin(th) * math.sin(ph), r * sz * math.cos(th)))
    for j in range(rings):
        for i in range(seg):
            a, b, c2, d = P(i, j), P(i + 1, j), P(i + 1, j + 1), P(i, j + 1)
            tri(g, c + a, c + d, c + c2, (a, d, c2)); tri(g, c + a, c + c2, c + b, (a, c2, b))


def rec(lst, *v):
    if LOD or SKIP: return
    lst.append(v)


def light_out(x, y, z):
    if LOD or SKIP: return
    p = xp((x, y, z)); M.L.append((p.x, p.y, p.z))


def light_in(x, y, z, k=0.55):
    if LOD or SKIP: return
    p = xp((x, y, z)); M.LIN.append((p.x, p.y, p.z, k))


def rect_rec(lst, x0, y0, x1, y1, *more):
    if LOD or SKIP: return
    a, b = xp((x0, y0, 0)), xp((x1, y1, 0))
    lst.append((min(a.x, b.x), min(a.y, b.y), max(a.x, b.x), max(a.y, b.y)) + tuple(more))


def txt(kind, x, y, z, *more):
    """A line of the .col file with a place in it (game space)."""
    if LOD or SKIP: return
    p = xp((x, y, z))
    M.TXT.append('%s %.3f %.3f %.3f %s' % (kind, p.x, p.z, -p.y, ' '.join(str(m) for m in more)))


def tour(pts):
    """A walk a player must be able to make (the game's test hook VIBE_TEST_RESI_WALK walks it): points
    (x, y, feet's height; -1 = wherever the ground is) joined by straight lines, in the plot's frame."""
    for (x, y, z) in pts: txt('walk', x, y, z)


def turn_now():
    """How many quarter turns the frame has (for records that carry a direction)."""
    d = xn((0, -1, 0))
    return {(0, -1): 0, (1, 0): 1, (0, 1): 2, (-1, 0): 3}[(round(d.x), round(d.y))]


# ============================================================================== walls and openings
class Fr:
    """A wall's frame: u along it from a to b, w across (+ = to the right of a -> b: outside), z up."""
    def __init__(s, a, b):
        s.a = Vector((a[0], a[1])); d = Vector((b[0], b[1])) - s.a
        s.L = d.length; s.d = d / s.L; s.n = Vector((s.d.y, -s.d.x))
    def P(s, u, w, z):
        q = s.a + s.d * u + s.n * w
        return Vector((q.x, q.y, z))
    def N(s, sgn=1.0): return Vector((s.n.x * sgn, s.n.y * sgn, 0))
    def D(s, sgn=1.0): return Vector((s.d.x * sgn, s.d.y * sgn, 0))


def fbox(F, g, u0, u1, w0, w1, z0, z1, col=False):
    p, q = F.P(u0, w0, z0), F.P(u1, w1, z1)
    box(g, (p.x, p.y, p.z), (q.x, q.y, q.z), col)


def fface(F, g, u0, u1, z0, z1, w, sgn):
    opoly(g, [F.P(u0, w, z0), F.P(u1, w, z0), F.P(u1, w, z1), F.P(u0, w, z1)], F.N(sgn))


def window(F, o, t):
    u0, u1, v0, v1 = o['u0'], o['u1'], o['v0'], o['v1']
    # Every window of a design has its number, the same at every level, and by it one of four GROUPS
    # (win_a .. win_d): at night the game lights some groups of a house and not others, each in a warm
    # colour of its own (residential.h window_lit / window_colour).
    WINN[0] += 1
    grp = 'abcd'[(WINN[0] * 7 + WINN[0] // 3) % 4]
    if LOD:
        if LOD == 2 and (u1 - u0) * (v1 - v0) < 1.0: return
        fface(F, 'win_' + grp, u0, u1, v0, v1, t / 2 + 0.015, 1)
        if LOD == 1 and not o.get('bare') and u1 - u0 >= 1.2:          # curtains drawn to the sides: two strips before the pane
            cw = min(0.45, (u1 - u0) * 0.22)
            fface(F, 'curtain', u0, u0 + cw, v0, v1, t / 2 + 0.022, 1); fface(F, 'curtain', u1 - cw, u1, v0, v1, t / 2 + 0.022, 1)
        return
    wf = t / 2 - 0.10                       # the frame's inner face (it is 7 cm deep, 3 cm behind the wall's face)
    # the reveals, lined
    for (uu, sg) in ((u0, 1), (u1, -1)): opoly('trim', [F.P(uu, -t / 2, v0), F.P(uu, t / 2, v0), F.P(uu, t / 2, v1), F.P(uu, -t / 2, v1)], F.D(sg))
    opoly('trim', [F.P(u0, -t / 2, v1), F.P(u1, -t / 2, v1), F.P(u1, t / 2, v1), F.P(u0, t / 2, v1)], (0, 0, -1))
    opoly('trim', [F.P(u0, -t / 2, v0), F.P(u1, -t / 2, v0), F.P(u1, t / 2, v0), F.P(u0, t / 2, v0)], (0, 0, 1))
    fw = 0.06
    fbox(F, FR, u0, u0 + fw, wf, wf + 0.07, v0, v1); fbox(F, FR, u1 - fw, u1, wf, wf + 0.07, v0, v1)
    fbox(F, FR, u0, u1, wf, wf + 0.07, v0, v0 + fw); fbox(F, FR, u0, u1, wf, wf + 0.07, v1 - fw, v1)
    w, h = u1 - u0, v1 - v0
    nb = 0 if w < 0.9 else 1 if w < 1.9 else 2 if w < 3.0 else 3
    for i in range(nb):
        uu = u0 + w * (i + 1) / (nb + 1)
        fbox(F, FR, uu - 0.025, uu + 0.025, wf + 0.01, wf + 0.06, v0 + fw, v1 - fw)
    if o.get('bar') or (h > 1.7 and not o.get('patio')):
        vv = v0 + h * (0.5 if o.get('bar') else 0.72)
        fbox(F, FR, u0 + fw, u1 - fw, wf + 0.01, wf + 0.06, vv - 0.025, vv + 0.025)
    if o.get('patio'):
        fbox(F, 'chrome', u0 + w / (nb + 1) - 0.12, u0 + w / (nb + 1) - 0.09, wf - 0.03, wf, v0 + 0.95, v0 + 1.2)
    wg = wf + 0.035
    quad2('glass', F.P(u0 + fw, wg, v0 + fw), F.P(u1 - fw, wg, v0 + fw), F.P(u1 - fw, wg, v1 - fw), F.P(u0 + fw, wg, v1 - fw))
    if not o.get('patio'):
        fbox(F, 'sill', u0 - 0.06, u1 + 0.06, t / 2 - 0.03, t / 2 + 0.07, v0 - 0.05, v0)        # the sill outside
        fbox(F, 'trim', u0 - 0.03, u1 + 0.03, -t / 2 - 0.05, -t / 2, v0 - 0.035, v0)            # the board inside
    if o.get('surround'):                  # boards round the opening, on a clad wall
        b = 0.09
        fbox(F, 'trim', u0 - b, u0, t / 2, t / 2 + 0.025, v0, v1 + b); fbox(F, 'trim', u1, u1 + b, t / 2, t / 2 + 0.025, v0, v1 + b)
        fbox(F, 'trim', u0 - b, u1 + b, t / 2, t / 2 + 0.025, v1, v1 + b)
    if o.get('lintel'):                    # a soldier course / stone head over it, on a brick wall
        fbox(F, 'sill', u0 - 0.12, u1 + 0.12, t / 2, t / 2 + 0.018, v1, v1 + 0.16)
    if o.get('shutters'):
        for (ua, ub) in ((u0 - 0.5, u0 - 0.04), (u1 + 0.04, u1 + 0.5)):
            fbox(F, 'door', ua, ub, t / 2, t / 2 + 0.035, v0, v1)
            for k in range(1, 6): fbox(F, 'door', ua + 0.05, ub - 0.05, t / 2 + 0.035, t / 2 + 0.045, v0 + h * k / 6 - 0.03, v0 + h * k / 6 + 0.03)
    if not o.get('bare'):                  # curtains inside, drawn to the sides
        with part('i'):
            cw = min(0.45, w * 0.22)
            for (ua, ub) in ((u0 - 0.1, u0 + cw), (u1 - cw, u1 + 0.1)):
                n = 5
                for k in range(n):
                    a0, a1 = ua + (ub - ua) * k / n, ua + (ub - ua) * (k + 1) / n
                    wa, wb = -t / 2 - (0.05 if k % 2 else 0.10), -t / 2 - (0.10 if k % 2 else 0.05)
                    quad2('curtain', F.P(a0, wa, v0 - 0.15), F.P(a1, wb, v0 - 0.15), F.P(a1, wb, v1 + 0.12), F.P(a0, wa, v1 + 0.12))
            fbox(F, 'metal_d', u0 - 0.15, u1 + 0.15, -t / 2 - 0.09, -t / 2 - 0.07, v1 + 0.12, v1 + 0.14)


def put_door(design, kind, paint, hinge, d, n_open, width, height, travel, flags, secs):
    """A door of the world's (src/npc/door.h; tools/doors/make_doors.py has the leaves): the foot of its hinge edge,
    the way the shut leaf runs, the side it opens to. kind 's' swings (travel in degrees), 'r' rolls up (the share
    of its height). paint: the plot's colour it takes (residential.cpp r_scheme). Written to house_x.doors."""
    if LOD or SKIP: return
    p, dd, nn = xp(hinge), xn(d), xn(n_open)
    sign = 1.0 if dd.x * nn.y - dd.y * nn.x > 0 else -1.0
    M.DOORS.append('door %s %s %d %.3f %.3f %.3f %.2f %.3f %.3f %.3f %.2f 0 %s 0' % (design, kind, flags, p.x, p.y, p.z, math.degrees(math.atan2(dd.y, dd.x)),
                   width, height, travel * (sign if kind == 's' else 1.0), secs, paint))


def door_leaf(F, g, uh, sgn_u, wface, v0, width, height, ang, sgn_w=-1.0, glazed=False):
    """A leaf hinged at u = uh, closed along sgn_u * d, opened by `ang` toward sgn_w * n."""
    ca, sa = math.cos(ang), math.sin(ang)
    e = F.D(sgn_u) * ca + F.N(sgn_w) * sa               # along the leaf
    th = (F.N(sgn_w) * ca - F.D(sgn_u) * sa)            # through it
    o = F.P(uh, wface, v0 + 0.01)
    hexa(g, o, e * width, th * 0.045, UP * (height - 0.02))
    for side in (-0.006, 0.045):                        # two raised panels a side
        for (za, zb) in ((0.18, 0.95), (1.08, height - 0.2)):
            if glazed and za > 1.0:
                hexa('glass_f', o + e * 0.2 + th * (side - 0.001 if side < 0 else side) + UP * za, e * (width - 0.4), th * 0.007, UP * (zb - za))
            else:
                hexa(g, o + e * 0.14 + th * side + UP * za, e * (width - 0.28), th * 0.006, UP * (zb - za))
    for side in (-0.05, 0.045):                         # the handle, both sides
        hexa('chrome', o + e * (width - 0.12) + th * side + UP * 1.0, e * 0.03, th * 0.05, UP * 0.03)
        hexa('chrome', o + e * (width - 0.24) + th * (side - 0.012 if side < 0 else side + 0.04) + UP * 1.0, e * 0.14, th * 0.016, UP * 0.022)


def doorway(F, o, t, mi, ext):
    u0, u1, v0, v1, k = o['u0'], o['u1'], o['v0'], o['v1'], o['k']
    if LOD:
        if ext and LOD == 1: fface(F, 'gdoor' if k == 'gdoor' else 'door', u0, u1, v0, v1, t / 2 + 0.015, 1)
        elif ext and k == 'gdoor': fface(F, 'gdoor', u0, u1, v0, v1, t / 2 + 0.015, 1)
        return
    if k == 'gdoor':                        # a sectional garage door, shut
        # (2026-12-04: the door itself is a door of the world's - it rolls up; tools/doors, house_x.doors)
        put_door('garage', 'r', 'gdoor', F.P(u0, t / 2 - 0.095, v0), F.D(1), F.N(1), u1 - u0, v1 - v0, 0.93, 0, 3.2)
        for (uu, sg) in ((u0, 1), (u1, -1)): opoly('trim', [F.P(uu, -t / 2, v0), F.P(uu, t / 2, v0), F.P(uu, t / 2, v1), F.P(uu, -t / 2, v1)], F.D(sg))
        opoly('trim', [F.P(u0, -t / 2, v1), F.P(u1, -t / 2, v1), F.P(u1, t / 2, v1), F.P(u0, t / 2, v1)], (0, 0, -1))
        return
    lin = 'trim'
    for (uu, sg) in ((u0, 1), (u1, -1)): opoly(lin, [F.P(uu, -t / 2, v0), F.P(uu, t / 2, v0), F.P(uu, t / 2, v1), F.P(uu, -t / 2, v1)], F.D(sg))
    opoly(lin, [F.P(u0, -t / 2, v1), F.P(u1, -t / 2, v1), F.P(u1, t / 2, v1), F.P(u0, t / 2, v1)], (0, 0, -1))
    opoly('sill' if ext else 'floor_wood', [F.P(u0, -t / 2, v0 + 0.004), F.P(u1, -t / 2, v0 + 0.004), F.P(u1, t / 2, v0 + 0.004), F.P(u0, t / 2, v0 + 0.004)], (0, 0, 1))
    a = 0.07                                # the architrave, both faces
    for (w0, w1) in ((t / 2, t / 2 + 0.018), (-t / 2 - 0.018, -t / 2)):
        fbox(F, 'trim', u0 - a, u0, w0, w1, v0, v1 + a); fbox(F, 'trim', u1, u1 + a, w0, w1, v0, v1 + a); fbox(F, 'trim', u0 - a, u1 + a, w0, w1, v1, v1 + a)
    if k == 'door':
        hr = o.get('hinge', 'l') == 'r'
        ang = math.radians(o.get('ang', 96))
        # (2026-12-04: the leaf is a door of the world's - shut or open, E moves it; tools/doors, house_x.doors.
        #  A front or back door is shut and people open it; a room's door stands open as it did.)
        sw = o.get('sw', -1.0)
        hp = F.P(u1 - 0.02 if hr else u0 + 0.02, (t / 2 - 0.06) if ext else 0.0, v0 + 0.01) + F.N(sw) * 0.0225
        put_door(('front_g' if o.get('glazed', False) else 'front') if ext else 'room', 's', 'door' if ext else 'door_in', hp, F.D(-1 if hr else 1), F.N(sw),
                 (u1 - u0) - 0.04, (v1 - v0) - 0.02, math.degrees(ang), 8 if ext else 12, 0.9)


def wall(a, b, z0, z1, ops=(), t=T, mo='brick', mi='wall_in', ext=True, col=True):
    F = Fr(a, b); L = F.L
    if LOD:
        if not ext: return
        fface(F, mo, 0, L, z0, z1, t / 2, 1)
        for o in ops:
            if o['k'] == 'win': window(F, o, t)
            else: doorway(F, o, t, mi, ext)
        return
    us = sorted(set([0.0, L] + [o['u0'] for o in ops] + [o['u1'] for o in ops]))
    for i in range(len(us) - 1):
        ua, ub = us[i], us[i + 1]; um = 0.5 * (ua + ub)
        if ub - ua < 1e-4: continue
        cov = sorted([o for o in ops if o['u0'] < um < o['u1']], key=lambda o: o['v0'])
        spans = []; v = z0
        for o in cov:
            if o['v0'] > v + 1e-4: spans.append((v, o['v0']))
            v = max(v, o['v1'])
        if z1 > v + 1e-4: spans.append((v, z1))
        for (va, vb) in spans:
            fface(F, mo, ua, ub, va, vb, t / 2, 1); fface(F, mi, ua, ub, va, vb, -t / 2, -1)
        if col:
            if any(o['k'] in ('door', 'open', 'gdoor') for o in cov):
                for (va, vb) in spans:
                    p, q = F.P(ua, -t / 2, va), F.P(ub, t / 2, vb); addcol(p, q)
            else:
                p, q = F.P(ua, -t / 2, z0), F.P(ub, t / 2, z1); addcol(p, q)
    for o in ops:
        if o['k'] == 'win': window(F, o, t)
        else: doorway(F, o, t, mi, ext)


def _ops(ops, cv, z0):
    out = []
    for o in ops:
        u0, u1 = cv(o[0], o[1])
        d = dict(u0=u0, u1=u1, v0=z0 + o[2], v1=z0 + o[3], k=o[4])
        if len(o) > 5: d.update(o[5])
        out.append(d)
    return out


def W(side, R, z0, z1, ops=(), mo='brick', mi='wall_in', t=T):
    """An outer wall of the rectangle R = (x0, y0, x1, y1): 'f' front (y0), 'b' back, 'l' (x0), 'r' (x1).
    ops: (from, to along the wall's own axis in the plot's coordinates, sill, head over z0, kind[, options])."""
    x0, y0, x1, y1 = R
    if side == 'f': a, b, cv = (x0, y0 + t / 2), (x1, y0 + t / 2), (lambda c0, c1: (c0 - x0, c1 - x0))
    elif side == 'b': a, b, cv = (x1, y1 - t / 2), (x0, y1 - t / 2), (lambda c0, c1: (x1 - c1, x1 - c0))
    elif side == 'l': a, b, cv = (x0 + t / 2, y1), (x0 + t / 2, y0), (lambda c0, c1: (y1 - c1, y1 - c0))
    else: a, b, cv = (x1 - t / 2, y0), (x1 - t / 2, y1), (lambda c0, c1: (c0 - y0, c1 - y0))
    wall(a, b, z0, z1, _ops(ops, cv, z0), t, mo, mi, True)


def PX(y, x0, x1, z0, z1, ops=()):
    wall((x0, y), (x1, y), z0, z1, _ops(ops, lambda c0, c1: (c0 - x0, c1 - x0), z0), TI, 'wall_in', 'wall_in', False)


def PY(x, y0, y1, z0, z1, ops=()):
    wall((x, y0), (x, y1), z0, z1, _ops(ops, lambda c0, c1: (c0 - y0, c1 - y0), z0), TI, 'wall_in', 'wall_in', False)


def floor(R, z, g='floor_wood'):
    with detail(0): opoly(g, [(R[0], R[1], z), (R[2], R[1], z), (R[2], R[3], z), (R[0], R[3], z)], (0, 0, 1))


def ceiling(R, z, g='ceil'):
    with detail(0): opoly(g, [(R[0], R[1], z), (R[2], R[1], z), (R[2], R[3], z), (R[0], R[3], z)], (0, 0, -1))


def plinth(R, top=F0):
    x0, y0, x1, y1 = R
    with detail(2): box('conc', (x0 - 0.03, y0 - 0.03, -0.7), (x1 + 0.03, y1 + 0.03, top))
    addcol((x0, y0, -0.7), (x1, y1, top))
    rect_rec(M.NG, x0 - 0.5, y0 - 0.5, x1 + 0.5, y1 + 0.5)


def slab_with_hole(R, z, hole=None, g='floor_wood'):
    """An upper floor: its top at z, the ceiling under it at z - SLAB; a hole for the stairs."""
    x0, y0, x1, y1 = R
    pcs = [R]
    if hole:
        hx0, hy0, hx1, hy1 = hole
        pcs = [(x0, y0, x1, hy0), (x0, hy1, x1, y1), (x0, hy0, hx0, hy1), (hx1, hy0, x1, hy1)]
    for (a0, b0, a1, b1) in pcs:
        if a1 - a0 < 0.02 or b1 - b0 < 0.02: continue
        floor((a0, b0, a1, b1), z, g); ceiling((a0, b0, a1, b1), z - SLAB)
        if hole and b1 == hole[1]:
            # (the edge the stairs start under: a man on the second tread still has his back under it, and the
            #  step up lifts him 45 cm - the last 15 cm of the edge is 22 cm thin over the flight, or he stands)
            addcol((a0, b0, z - SLAB), (a1, b1 - 0.15, z)); hl, hr = max(a0, hole[0] - 0.35), min(a1, hole[2] + 0.35)      # (and 35 cm to either side: he may hug the open side of the flight)
            addcol((a0, b1 - 0.15, z - SLAB), (hl, b1, z)); addcol((hr, b1 - 0.15, z - SLAB), (a1, b1, z))
            addcol((hl, b1 - 0.15, z - 0.22), (hr, b1, z))
        else: addcol((a0, b0, z - SLAB), (a1, b1, z))
    if hole:
        with detail(0):
            for (p, q, nn) in (((hx0, hy0), (hx1, hy0), (0, 1, 0)), ((hx0, hy1), (hx1, hy1), (0, -1, 0)), ((hx0, hy0), (hx0, hy1), (1, 0, 0)), ((hx1, hy0), (hx1, hy1), (-1, 0, 0))):
                opoly('trim', [(p[0], p[1], z - SLAB), (q[0], q[1], z - SLAB), (q[0], q[1], z), (p[0], p[1], z)], nn)


# ============================================================================== roofs
def slab(pts, th, gt, gb='soffit', ge='fascia'):
    pts = [Vector(p) for p in pts]
    opoly(gt, pts, (0, 0, 1))
    with detail(0):
        lo = [p - UP * th for p in pts]
        opoly(gb, lo, (0, 0, -1))
        c = sum(pts, Vector((0, 0, 0))) / len(pts)
        for i in range(len(pts)):
            p, q = pts[i], pts[(i + 1) % len(pts)]
            mid = (p + q) * 0.5 - c; mid.z = 0
            opoly(ge, [p, q, q - UP * th, p - UP * th], mid)


def downpipe(x, y, ztop, wx, wy):
    """From the gutter at (x, y, ztop) back to the wall at (wx, wy) and down to the ground."""
    with part('p'):
        cyl('gutter', (x, y, ztop), (wx, wy, ztop - 0.55), 0.04, 6, False)
        cyl('gutter', (wx, wy, ztop - 0.55), (wx, wy, 0.12), 0.04, 6, False)
        cyl('gutter', (wx, wy, 0.12), (wx + (x - wx) * 0.5, wy + (y - wy) * 0.5, 0.04), 0.04, 6)


def gable(R, ze, pitch, axis='x', oe=0.45, og=0.35, mat='roof', gmat='render', gut=True, shelter=True):
    """A gable roof over R: eaves at ze on the walls' outer faces, the ridge along `axis`."""
    x0, y0, x1, y1 = R
    if axis == 'y':
        with xf(swap=True): gable((y0, x0, y1, x1), ze, pitch, 'x', oe, og, mat, gmat, gut, False)
        if shelter: rect_rec(M.SH, x0, y0, x1, y1, ze + 0.5 * (x1 - x0) * math.tan(math.radians(pitch)))
        return
    tp = math.tan(math.radians(pitch)); yc = 0.5 * (y0 + y1); zr = ze + (yc - y0) * tp; zl = ze - oe * tp
    for (ye, sg) in ((y0 - oe, -1), (y1 + oe, 1)):
        slab([(x0 - og, ye, zl), (x1 + og, ye, zl), (x1 + og, yc, zr), (x0 - og, yc, zr)], 0.14, mat)
        with detail(0):
            if gut:
                box('gutter', (x0 - og, min(ye, ye + sg * 0.12), zl - 0.13), (x1 + og, max(ye, ye + sg * 0.12), zl - 0.03))
                yw = y0 - 0.05 if sg < 0 else y1 + 0.05
                downpipe(x0 + 0.15 if sg < 0 else x1 - 0.15, ye + sg * 0.06, zl - 0.12, x0 + 0.15 if sg < 0 else x1 - 0.15, yw)
    for (xe, nx) in ((x0, -1), (x1, 1)):
        opoly(gmat, [(xe, y0, ze), (xe, y1, ze), (xe, yc, zr)], (nx, 0, 0))
        with detail(0):
            box('frame_d', (xe + nx * 0.0, yc - 0.22, zr - 1.0), (xe + nx * 0.03, yc + 0.22, zr - 0.6))      # the loft's vent
    with detail(0): box('ridge', (x0 - og, yc - 0.10, zr - 0.03), (x1 + og, yc + 0.10, zr + 0.05))
    if shelter: rect_rec(M.SH, x0, y0, x1, y1, zr)


def hip(R, ze, pitch, o=0.5, mat='roof'):
    x0, y0, x1, y1 = R
    if (y1 - y0) > (x1 - x0):
        with xf(swap=True): hip((y0, x0, y1, x1), ze, pitch, o, mat)
        return
    tp = math.tan(math.radians(pitch)); D = y1 - y0; yc = 0.5 * (y0 + y1); zr = ze + 0.5 * D * tp; zl = ze - o * tp
    O = [Vector((x0 - o, y0 - o, zl)), Vector((x1 + o, y0 - o, zl)), Vector((x1 + o, y1 + o, zl)), Vector((x0 - o, y1 + o, zl))]
    R0, R1 = Vector((x0 + D / 2, yc, zr)), Vector((x1 - D / 2, yc, zr))
    for pts in ([O[0], O[1], R1, R0], [O[2], O[3], R0, R1], [O[3], O[0], R0], [O[1], O[2], R1]): opoly(mat, pts, (0, 0, 1))
    with detail(0):
        I = [Vector((x0, y0, zl - 0.02)), Vector((x1, y0, zl - 0.02)), Vector((x1, y1, zl - 0.02)), Vector((x0, y1, zl - 0.02))]
        c = Vector((0.5 * (x0 + x1), yc, 0))
        for i in range(4):
            a, b = O[i], O[(i + 1) % 4]
            opoly('soffit', [a - UP * 0.02, b - UP * 0.02, I[(i + 1) % 4], I[i]], (0, 0, -1))
            mid = (a + b) * 0.5 - c; mid.z = 0
            opoly('fascia', [a + UP * 0.03, b + UP * 0.03, b - UP * 0.17, a - UP * 0.17], mid)
            m2 = mid.normalized() * 0.12
            hexa('gutter', a - UP * 0.13, b - a, m2, UP * 0.10)
        for (p, q) in ((O[0], R0), (O[3], R0), (O[1], R1), (O[2], R1), (R0, R1)):
            hexa('ridge', p + UP * 0.0, q - p, (q - p).cross(UP).normalized() * 0.09, UP * 0.05)
            hexa('ridge', p + UP * 0.0, q - p, (q - p).cross(UP).normalized() * -0.09, UP * 0.05)
        downpipe(x0 - o + 0.1, y0 - o - 0.06, zl - 0.12, x0 + 0.1, y0 - 0.05)
        downpipe(x1 + o - 0.1, y1 + o + 0.06, zl - 0.12, x1 - 0.1, y1 + 0.05)
    rect_rec(M.SH, x0, y0, x1, y1, zr)


def flat_roof(R, z, o=0.6, th=0.30, mat='roof_flat'):
    x0, y0, x1, y1 = R
    slab([(x0 - o, y0 - o, z + th), (x1 + o, y0 - o, z + th), (x1 + o, y1 + o, z + th), (x0 - o, y1 + o, z + th)], th, mat, 'soffit', 'fascia_d')
    with detail(0):
        e = 0.05
        for (a0, b0, a1, b1) in ((x0 - o - e, y0 - o - e, x1 + o + e, y0 - o), (x0 - o - e, y1 + o, x1 + o + e, y1 + o + e), (x0 - o - e, y0 - o, x0 - o, y1 + o), (x1 + o, y0 - o, x1 + o + e, y1 + o)):
            box('metal_d', (a0, b0, z + th - 0.06), (a1, b1, z + th + 0.04))
        downpipe(x1 + o - 0.1, y1 + o - 0.05, z, x1 - 0.1, y1 + 0.05)
    rect_rec(M.SH, x0, y0, x1, y1, z + th)


def chimney(x, y, w, d, zb, zt, g='brick'):
    with detail(1): box(g, (x - w / 2, y - d / 2, zb), (x + w / 2, y + d / 2, zt))
    with detail(0):
        box('conc', (x - w / 2 - 0.05, y - d / 2 - 0.05, zt), (x + w / 2 + 0.05, y + d / 2 + 0.05, zt + 0.07))
        cyl('pot', (x, y, zt + 0.07), (x, y, zt + 0.42), 0.11, 8)


def carport(R, z=2.45, posts=((0, 0), (1, 0), (0, 1), (1, 1))):
    x0, y0, x1, y1 = R
    with detail(1):
        slab([(x0 - 0.2, y0 - 0.3, z + 0.16), (x1 + 0.2, y0 - 0.3, z + 0.16), (x1 + 0.2, y1 + 0.2, z + 0.16), (x0 - 0.2, y1 + 0.2, z + 0.16)], 0.16, 'roof_flat', 'wood', 'fascia_d')
        for (i, j) in posts:
            px, py = x0 + 0.08 + (x1 - x0 - 0.16) * i, y0 + 0.1 + (y1 - y0 - 0.2) * j
            box('wood', (px - 0.06, py - 0.06, ZP), (px + 0.06, py + 0.06, z))
            addcol((px - 0.07, py - 0.07, 0), (px + 0.07, py + 0.07, z))
    with detail(0):
        for k in range(1, 6):
            yy = y0 + (y1 - y0) * k / 6
            box('wood', (x0, yy - 0.03, z - 0.14), (x1, yy + 0.03, z))
        box('lamp', (0.5 * (x0 + x1) - 0.3, 0.5 * (y0 + y1) - 0.06, z - 0.05), (0.5 * (x0 + x1) + 0.3, 0.5 * (y0 + y1) + 0.06, z - 0.01))
    light_out(0.5 * (x0 + x1), 0.5 * (y0 + y1), z - 0.4)
    rect_rec(M.SH, x0, y0, x1, y1, z + 0.16)


def drive(x0, x1, y1, g='paver', park=True):
    """A drive from the pavement (y = 0) to y1, flush with the pavement."""
    with detail(2):
        opoly(g, [(x0, 0, ZP), (x1, 0, ZP), (x1, y1, ZP), (x0, y1, ZP)], (0, 0, 1))
    with detail(0):
        for (a, b, nn) in (((x0, 0), (x0, y1), (-1, 0, 0)), ((x1, 0), (x1, y1), (1, 0, 0)), ((x0, y1), (x1, y1), (0, 1, 0))):
            opoly('kerb', [(a[0], a[1], -0.4), (b[0], b[1], -0.4), (b[0], b[1], ZP), (a[0], a[1], ZP)], nn)
    rect_rec(M.PAD, x0, 0, x1, y1, ZP, ZP); rect_rec(M.NG, x0 - 0.25, -0.1, x1 + 0.25, y1 + 0.25)
    txt('drive', 0.5 * (x0 + x1), 0, 0, '%.2f' % (x1 - x0))
    if park: txt('park', 0.5 * (x0 + x1), min(y1 - 2.9, 3.4), ZP, turn_now())


def path(x0, y0, x1, y1, z=ZP - 0.06, g='paver'):
    with detail(1): opoly(g, [(x0, y0, z), (x1, y0, z), (x1, y1, z), (x0, y1, z)], (0, 0, 1))
    with detail(0):
        for (a, b, nn) in (((x0, y0), (x1, y0), (0, -1, 0)), ((x1, y0), (x1, y1), (1, 0, 0)), ((x1, y1), (x0, y1), (0, 1, 0)), ((x0, y1), (x0, y0), (-1, 0, 0))):
            opoly('kerb', [(a[0], a[1], -0.4), (b[0], b[1], -0.4), (b[0], b[1], z), (a[0], a[1], z)], nn)
    rect_rec(M.PAD, x0, y0, x1, y1, z, z); rect_rec(M.NG, x0 - 0.2, y0 - 0.2, x1 + 0.2, y1 + 0.2)


def steps(x0, x1, y_wall, n=2, z_top=F0, g='conc'):
    """Steps up to a door in the front wall (at y_wall), coming from -y."""
    h = (z_top - (ZP - 0.06)) / (n + 1)
    for k in range(n):
        ya, yb, zt = y_wall - 0.32 * (k + 1), y_wall - 0.32 * k, z_top - (k + 1) * h
        with detail(0): box(g, (x0, ya, -0.3), (x1, yb, zt))
        addcol((x0, ya, -0.3), (x1, yb, z_top if k == 0 else zt))      # (the tread at the door stands level with the floor to the feet: a step up UNDER a lintel lifts the head into it)
    rect_rec(M.NG, x0 - 0.2, y_wall - 0.32 * n - 0.2, x1 + 0.2, y_wall)


def wall_lamp(x, y, z, ny=-1):
    with detail(0):
        box('metal_d', (x - 0.06, min(y, y + ny * 0.1), z - 0.02), (x + 0.06, max(y, y + ny * 0.1), z + 0.03))
        box('lamp', (x - 0.07, min(y + ny * 0.03, y + ny * 0.14), z - 0.2), (x + 0.07, max(y + ny * 0.03, y + ny * 0.14), z - 0.02))
    light_out(x, y + ny * 0.5, z - 0.1)


def gplant(kind, x, y, h):
    if LOD == 0: M.TXT.append('plant %s %.3f 0 %.3f %.1f out' % (kind, x, -y, h))


def hedge(x0, y0, x1, y1):
    if LOD == 0: M.TXT.append('planter %.3f %.3f %.3f %.3f 0 out hedge' % (x0, -y1, x1, -y0))


def number_plate(x, y, z):
    with detail(0): box('black', (x - 0.17, y - 0.012, z - 0.11), (x + 0.17, y, z + 0.11))
    txt('number', x, y - 0.014, z, turn_now())


# ============================================================================== furniture (set i)
# Every piece: its back on the line y = 0 of its own frame, standing toward -y, centred on x = 0.
def sofa(z, n=3, g='fab_a'):
    L = 0.72 * n + 0.36
    box('wood_d', (-L / 2 + 0.05, -0.85, z), (L / 2 - 0.05, -0.05, z + 0.1))
    box(g, (-L / 2, -0.9, z + 0.1), (L / 2, 0, z + 0.3))
    box(g, (-L / 2, -0.22, z + 0.3), (L / 2, 0, z + 0.86))
    for s in (-1, 1): box(g, (s * L / 2 - (0.18 if s > 0 else 0), -0.9, z + 0.3), (s * L / 2 + (0.18 if s < 0 else 0), -0.2, z + 0.62))
    for k in range(n):
        xa = -L / 2 + 0.18 + 0.72 * k
        box(g, (xa + 0.02, -0.88, z + 0.3), (xa + 0.70, -0.22, z + 0.46))
        hexa(g, (xa + 0.04, -0.34, z + 0.44), (0.64, 0, 0), (0, 0.10, 0.05), (0, -0.14, 0.38))
    for k in (0, n - 1):
        xa = -L / 2 + 0.3 + 0.72 * k
        hexa('fab_c', (xa, -0.42, z + 0.47), (0.4, 0, 0), (0, 0.08, 0.03), (0, -0.1, 0.34))
    addcol((-L / 2, -0.9, z), (L / 2, 0, z + 0.8))


def armchair(z, g='fab_b'):
    box(g, (-0.42, -0.85, z + 0.1), (0.42, 0, z + 0.3)); box(g, (-0.42, -0.2, z + 0.3), (0.42, 0, z + 0.85))
    for s in (-1, 1): box(g, (s * 0.42 - (0.16 if s > 0 else 0), -0.85, z + 0.3), (s * 0.42 + (0.16 if s < 0 else 0), -0.2, z + 0.6))
    box(g, (-0.26, -0.83, z + 0.3), (0.26, -0.2, z + 0.45))
    for (lx, ly) in ((-0.38, -0.8), (0.34, -0.8), (-0.38, -0.08), (0.34, -0.08)): box('wood_d', (lx, ly, z), (lx + 0.04, ly + 0.04, z + 0.1))
    addcol((-0.42, -0.85, z), (0.42, 0, z + 0.8))


def table(z, w, d, h=0.74, g='veneer', legs='wood_d', col=True):
    """Centred on the origin."""
    box(g, (-w / 2, -d / 2, z + h - 0.04), (w / 2, d / 2, z + h))
    for (sx, sy) in ((-1, -1), (1, -1), (-1, 1), (1, 1)):
        box(legs, (sx * (w / 2 - 0.08) - 0.025, sy * (d / 2 - 0.08) - 0.025, z), (sx * (w / 2 - 0.08) + 0.025, sy * (d / 2 - 0.08) + 0.025, z + h - 0.04))
    if col: addcol((-w / 2, -d / 2, z), (w / 2, d / 2, z + h))


def chair(z, g='veneer', seat='fab_b'):
    """Its back at y = 0, facing -y."""
    box(seat, (-0.21, -0.44, z + 0.43), (0.21, -0.02, z + 0.48))
    box(g, (-0.21, -0.04, z + 0.48), (0.21, 0, z + 0.92))
    for (lx, ly) in ((-0.2, -0.43), (0.165, -0.43), (-0.2, -0.04), (0.165, -0.04)): box(g, (lx, ly, z), (lx + 0.035, ly + 0.035, z + 0.43))


def dining(z, n=4, w=1.5, d=0.85, rug=None):
    table(z, w, d)
    k = n // 2
    for i in range(k):
        xx = -w / 2 + w * (i + 0.5) / k
        with at(xx, d / 2 + 0.28, 0): chair(z)
        with at(xx, -d / 2 - 0.28, 2): chair(z)
    if n % 2 or n > 4:
        with at(-w / 2 - 0.28, 0, 3): chair(z)
        with at(w / 2 + 0.28, 0, 1): chair(z)
    box('pot', (-0.12, -0.12, z + 0.74), (0.12, 0.12, z + 0.80))                      # a bowl
    for (a, b) in ((0.03, 0.02), (-0.04, -0.03), (0.0, 0.05)): ball('book_r' if a > 0 else 'plant', (a, b, z + 0.83), 0.04, 1.0, 6, 4)


def tv_unit(z, w=1.6):
    box('wood_d', (-w / 2, -0.42, z), (w / 2, 0, z + 0.45))
    for k in range(3): box('veneer', (-w / 2 + 0.03 + (w - 0.06) * k / 3, -0.425, z + 0.05), (-w / 2 + (w - 0.06) * (k + 1) / 3, -0.42, z + 0.40))
    box('black', (-0.6, -0.20, z + 0.52), (0.6, -0.16, z + 1.22)); box('screen', (-0.58, -0.202, z + 0.54), (0.58, -0.2, z + 1.2))
    box('black', (-0.18, -0.3, z + 0.45), (0.18, -0.1, z + 0.47)); box('black', (-0.03, -0.2, z + 0.47), (0.03, -0.17, z + 0.54))
    addcol((-w / 2, -0.42, z), (w / 2, 0, z + 0.5))


def bookshelf(z, w=0.9, h=1.9):
    box('veneer', (-w / 2, -0.3, z), (-w / 2 + 0.025, 0, z + h)); box('veneer', (w / 2 - 0.025, -0.3, z), (w / 2, 0, z + h))
    box('veneer', (-w / 2, -0.015, z), (w / 2, 0, z + h))
    n = int(h / 0.36)
    for k in range(n + 1):
        zz = z + 0.05 + (h - 0.08) * k / n
        box('veneer', (-w / 2, -0.3, zz), (w / 2, 0, zz + 0.025))
        if k < n:
            xx = -w / 2 + 0.04
            while xx < w / 2 - 0.1:
                bw = RNG.uniform(0.025, 0.06); bh = RNG.uniform(0.19, 0.29)
                if RNG.random() < 0.85: box(RNG.choice(('book_r', 'book_b', 'book_g', 'linen', 'wood_d')), (xx, -0.26 + RNG.uniform(0, 0.03), zz + 0.025), (xx + bw, -0.05, zz + 0.025 + bh))
                xx += bw + 0.004
    addcol((-w / 2, -0.3, z), (w / 2, 0, z + h))


def kitchen_run(z, L, sink=True, hob=True, fridge=True, wallcab=True):
    """Along a wall, from x = 0 to x = L (its back at y = 0)."""
    x = 0.0
    if fridge:
        box('white', (0, -0.65, z), (0.7, 0, z + 1.85)); box('chrome', (0.6, -0.67, z + 0.9), (0.63, -0.65, z + 1.5)); box('metal_d', (0, -0.652, z + 0.62), (0.7, -0.65, z + 0.63))
        addcol((0, -0.65, z), (0.7, 0, z + 1.85)); x = 0.72
    box('black', (x, -0.56, z), (L, -0.05, z + 0.1))
    box('kit', (x, -0.6, z + 0.1), (L, 0, z + 0.88)); box('worktop', (x - 0.01, -0.63, z + 0.88), (L + 0.01, 0, z + 0.92))
    n = max(1, int(round((L - x) / 0.6)))
    for k in range(n):
        xa, xb = x + (L - x) * k / n, x + (L - x) * (k + 1) / n
        box('kit', (xa + 0.012, -0.612, z + 0.13), (xb - 0.012, -0.6, z + 0.86)); box('chrome', (xa + 0.1, -0.63, z + 0.78), (xb - 0.1, -0.615, z + 0.795))
    if sink:
        sx = x + (L - x) * 0.3
        box('chrome', (sx - 0.3, -0.52, z + 0.921), (sx + 0.3, -0.12, z + 0.925)); box('metal_d', (sx - 0.26, -0.48, z + 0.9255), (sx + 0.26, -0.16, z + 0.927))
        cyl('chrome', (sx, -0.1, z + 0.92), (sx, -0.1, z + 1.18), 0.015, 6); cyl('chrome', (sx, -0.1, z + 1.18), (sx, -0.27, z + 1.14), 0.013, 6)
    if hob:
        hx = x + (L - x) * 0.75
        box('black', (hx - 0.29, -0.55, z + 0.92), (hx + 0.29, -0.08, z + 0.928))
        for (a, b) in ((-0.14, -0.42), (0.14, -0.42), (-0.14, -0.2), (0.14, -0.2)): cyl('metal_d', (hx + a, b, z + 0.928), (hx + a, b, z + 0.931), 0.085, 10)
        box('black', (hx - 0.29, -0.605, z + 0.28), (hx + 0.29, -0.6, z + 0.80)); box('chrome', (hx - 0.24, -0.63, z + 0.74), (hx + 0.24, -0.615, z + 0.755))
        if wallcab: box('chrome', (hx - 0.3, -0.45, z + 1.55), (hx + 0.3, 0, z + 1.63))
        ball('pot', (hx - 0.14, -0.2, z + 1.0), 0.09, 0.7, 8, 4)
    if wallcab:
        box('kit', (x, -0.34, z + 1.45), (L, 0, z + 2.15))
        for k in range(n):
            xa, xb = x + (L - x) * k / n, x + (L - x) * (k + 1) / n
            box('kit', (xa + 0.012, -0.352, z + 1.47), (xb - 0.012, -0.34, z + 2.13))
        for xx in (x + 0.25, L - 0.45): box('tile_w', (xx, -0.004, z + 0.92), (xx + 0.2, -0.002, z + 1.45))
    box('tile_w', (x, -0.006, z + 0.92), (L, -0.001, z + 1.45))
    addcol((x, -0.62, z), (L, 0, z + 0.92))
    for (bx, g) in ((x + 0.15, 'pot'), (L - 0.2, 'chrome')): cyl(g, (bx, -0.2, z + 0.92), (bx, -0.2, z + 1.12), 0.06, 8)


def bed(z, w=1.6, g='linen', cover='fab_a'):
    """Its head at y = 0."""
    box('wood_d', (-w / 2 - 0.04, -0.06, z), (w / 2 + 0.04, 0, z + 1.05))
    box('wood_d', (-w / 2 - 0.03, -2.08, z + 0.12), (w / 2 + 0.03, -0.06, z + 0.3))
    for (lx, ly) in ((-w / 2, -2.05), (w / 2 - 0.06, -2.05)): box('wood_d', (lx, ly, z), (lx + 0.06, ly + 0.06, z + 0.12))
    box(g, (-w / 2, -2.04, z + 0.3), (w / 2, -0.08, z + 0.5))
    box(cover, (-w / 2 - 0.02, -2.06, z + 0.42), (w / 2 + 0.02, -0.7, z + 0.56))
    for k in range(2 if w > 1.2 else 1):
        xa = (-w / 2 + 0.08 + (w / 2) * k) if w > 1.2 else -0.3
        hexa(g, (xa, -0.62, z + 0.5), (w / 2 - 0.16 if w > 1.2 else 0.6, 0, 0), (0, 0.42, 0.06), (0, -0.03, 0.12))
    addcol((-w / 2, -2.08, z), (w / 2, 0, z + 0.55))
    # where a player lies down (the game's sleep: vk_engine/player/sleep.cpp): the mattress's middle on its top,
    # the pillow's end, the width
    if not LOD and not SKIP:
        c, h = xp((0, -1.04, z + 0.5)), xp((0, -0.3, z + 0.5))
        M.TXT.append('bed %.3f %.3f %.3f %.3f %.3f %.3f %.2f' % (c.x, c.z, -c.y, h.x, h.z, -h.y, w))


def bedside(z, lamp=True):
    box('veneer', (-0.22, -0.4, z + 0.08), (0.22, 0, z + 0.5)); box('wood_d', (-0.2, -0.405, z + 0.3), (0.2, -0.4, z + 0.47)); box('chrome', (-0.05, -0.42, z + 0.38), (0.05, -0.405, z + 0.395))
    for (lx, ly) in ((-0.2, -0.38), (0.17, -0.38), (-0.2, -0.05), (0.17, -0.05)): box('wood_d', (lx, ly, z), (lx + 0.03, ly + 0.03, z + 0.08))
    if lamp:
        cyl('chrome', (0, -0.2, z + 0.5), (0, -0.2, z + 0.74), 0.015, 6); cyl('lamp_in', (0, -0.2, z + 0.70), (0, -0.2, z + 0.9), 0.11, 10, False)


def wardrobe(z, w=1.6, h=2.1):
    box('veneer', (-w / 2, -0.6, z), (w / 2, 0, z + h))
    n = max(2, int(round(w / 0.55)))
    for k in range(n):
        xa, xb = -w / 2 + w * k / n, -w / 2 + w * (k + 1) / n
        box('veneer', (xa + 0.01, -0.612, z + 0.06), (xb - 0.01, -0.6, z + h - 0.02))
        box('chrome', (xb - 0.07 if k % 2 == 0 else xa + 0.05, -0.63, z + 0.95), (xb - 0.05 if k % 2 == 0 else xa + 0.07, -0.612, z + 1.2))
    addcol((-w / 2, -0.6, z), (w / 2, 0, z + h))


def desk(z, w=1.3):
    box('veneer', (-w / 2, -0.62, z + 0.72), (w / 2, 0, z + 0.75))
    box('veneer', (-w / 2, -0.6, z), (-w / 2 + 0.03, -0.02, z + 0.72)); box('veneer', (w / 2 - 0.4, -0.6, z), (w / 2, -0.02, z + 0.72))
    for k in range(3): box('wood_d', (w / 2 - 0.39, -0.605, z + 0.06 + 0.22 * k), (w / 2 - 0.01, -0.6, z + 0.26 + 0.22 * k))
    box('black', (-0.28, -0.2, z + 0.84), (0.28, -0.17, z + 1.2)); box('screen', (-0.265, -0.203, z + 0.855), (0.265, -0.2, z + 1.185)); box('black', (-0.1, -0.26, z + 0.75), (0.1, -0.12, z + 0.765))
    box('black', (-0.02, -0.19, z + 0.76), (0.02, -0.17, z + 0.86)); box('black', (-0.22, -0.5, z + 0.75), (0.22, -0.36, z + 0.765))
    with at(0, -0.95, 2): chair(z, 'black', 'fab_a')
    addcol((-w / 2, -0.62, z), (w / 2, 0, z + 0.75))


def dresser(z, w=1.0):
    box('veneer', (-w / 2, -0.45, z + 0.06), (w / 2, 0, z + 0.85))
    for k in range(3):
        box('wood_d', (-w / 2 + 0.02, -0.46, z + 0.1 + 0.25 * k), (w / 2 - 0.02, -0.45, z + 0.32 + 0.25 * k)); box('chrome', (-0.08, -0.48, z + 0.2 + 0.25 * k), (0.08, -0.46, z + 0.215 + 0.25 * k))
    box('mirror', (-0.3, -0.03, z + 1.0), (0.3, -0.015, z + 1.7)); box('wood_d', (-0.33, -0.015, z + 0.97), (0.33, 0, z + 1.73))
    addcol((-w / 2, -0.45, z), (w / 2, 0, z + 0.85))


def bathtub(z, L=1.7):
    """Along the wall: x from 0 to L, its back at y = 0."""
    box('porcelain', (0, -0.75, z), (L, 0, z + 0.56))
    box('bathwater', (0.08, -0.67, z + 0.561), (L - 0.08, -0.08, z + 0.563))
    cyl('chrome', (0.15, -0.38, z + 0.56), (0.15, -0.38, z + 0.72), 0.02, 6); cyl('chrome', (0.15, -0.38, z + 0.72), (0.3, -0.38, z + 0.69), 0.016, 6)
    cyl('chrome', (0.08, -0.04, z + 0.56), (0.08, -0.04, z + 2.0), 0.012, 6); box('chrome', (0.04, -0.2, z + 1.98), (0.12, -0.02, z + 2.0))
    quad2('glass_f', (0.9, -0.76, z + 0.56), (0.9, -0.02, z + 0.56), (0.9, -0.02, z + 2.0), (0.9, -0.76, z + 2.0))
    box('tile_w', (0, -0.004, z + 0.56), (L, -0.001, z + 2.1))
    addcol((0, -0.75, z), (L, 0, z + 0.56))


def toilet(z):
    box('porcelain', (-0.19, -0.2, z + 0.42), (0.19, 0, z + 0.82)); box('chrome', (-0.04, -0.08, z + 0.82), (0.04, -0.03, z + 0.83))
    cyl('porcelain', (0, -0.42, z), (0, -0.42, z + 0.4), 0.17, 10); box('porcelain', (-0.18, -0.4, z + 0.2), (0.18, -0.18, z + 0.4))
    cyl('white', (0, -0.42, z + 0.4), (0, -0.42, z + 0.43), 0.19, 10)
    addcol((-0.2, -0.62, z), (0.2, 0, z + 0.45))


def basin(z, w=0.7):
    box('kit', (-w / 2, -0.46, z + 0.25), (w / 2, 0, z + 0.82)); box('porcelain', (-w / 2 - 0.01, -0.48, z + 0.82), (w / 2 + 0.01, 0, z + 0.87))
    box('bathwater', (-w / 2 + 0.1, -0.4, z + 0.871), (w / 2 - 0.1, -0.12, z + 0.873))
    cyl('chrome', (0, -0.07, z + 0.87), (0, -0.07, z + 1.0), 0.014, 6); cyl('chrome', (0, -0.07, z + 1.0), (0, -0.2, z + 0.97), 0.012, 6)
    box('mirror', (-w / 2 + 0.05, -0.02, z + 1.15), (w / 2 - 0.05, -0.01, z + 1.85)); box('lamp_in', (-0.2, -0.07, z + 1.9), (0.2, -0.02, z + 1.94))
    addcol((-w / 2, -0.46, z), (w / 2, 0, z + 0.85))


def radiator(z, w=1.0):
    box('white', (-w / 2, -0.09, z + 0.14), (w / 2, -0.03, z + 0.7))
    for k in range(int(w / 0.08)): box('white', (-w / 2 + 0.02 + 0.08 * k, -0.1, z + 0.16), (-w / 2 + 0.06 + 0.08 * k, -0.09, z + 0.68))
    cyl('chrome', (-w / 2 - 0.03, -0.06, z), (-w / 2 - 0.03, -0.06, z + 0.2), 0.012, 5, False)


def rug(z, w, d, g='rug_a'):
    box(g, (-w / 2, -d / 2, z + 0.005), (w / 2, d / 2, z + 0.018))
    box('linen', (-w / 2 + 0.12, -d / 2 + 0.12, z + 0.018), (w / 2 - 0.12, -d / 2 + 0.16, z + 0.02)); box('linen', (-w / 2 + 0.12, d / 2 - 0.16, z + 0.018), (w / 2 - 0.12, d / 2 - 0.12, z + 0.02))


def picture(z, w=0.7, h=0.5, g='pic_a'):
    box('wood_d', (-w / 2, -0.025, z), (w / 2, 0, z + h)); box(g, (-w / 2 + 0.04, -0.03, z + 0.04), (w / 2 - 0.04, -0.025, z + h - 0.04))


def pendant(x, y, zc, k=0.55, drop=0.45, shade='lamp_in'):
    cyl('black', (x, y, zc - drop), (x, y, zc), 0.008, 4, False)
    cyl('linen', (x, y, zc - drop - 0.2), (x, y, zc - drop), 0.17, 10, False)
    ball(shade, (x, y, zc - drop - 0.12), 0.07, 1.0, 8, 4)
    light_in(x, y, zc - drop - 0.35, k)


def ceiling_lamp(x, y, zc, k=0.55):
    cyl('lamp_in', (x, y, zc - 0.07), (x, y, zc), 0.19, 12)
    light_in(x, y, zc - 0.4, k)


def floor_lamp(z):
    cyl('black', (0, -0.2, z), (0, -0.2, z + 0.03), 0.14, 10); cyl('black', (0, -0.2, z + 0.03), (0, -0.2, z + 1.45), 0.012, 5, False)
    cyl('lamp_in', (0, -0.2, z + 1.42), (0, -0.2, z + 1.68), 0.16, 10, False)


def potplant(x, y, z, r=0.17, kind='any'):
    cyl('pot', (x, y, z), (x, y, z + 0.34), r, 10); cyl('soil', (x, y, z + 0.33), (x, y, z + 0.345), r - 0.02, 10)
    if not (LOD or SKIP):
        p = xp((x, y, z + 0.345)); M.TXT.append('pot %s %.3f %.3f %.3f %.3f in' % (kind, p.x, p.z, -p.y, r - 0.02))


def coat_rack(z):
    box('wood_d', (-0.5, -0.03, z + 1.6), (0.5, 0, z + 1.72))
    for k in range(5): cyl('chrome', (-0.4 + 0.2 * k, -0.03, z + 1.66), (-0.4 + 0.2 * k, -0.1, z + 1.69), 0.01, 5)
    for (xx, g) in ((-0.4, 'fab_a'), (-0.2, 'book_r'), (0.2, 'fab_b')): box(g, (xx - 0.11, -0.13, z + 0.9), (xx + 0.11, -0.04, z + 1.66))
    box('veneer', (-0.5, -0.3, z + 0.02), (0.5, 0, z + 0.4))
    addcol((-0.5, -0.3, z), (0.5, 0, z + 0.4))


def washer(z):
    box('white', (-0.3, -0.6, z), (0.3, 0, z + 0.85)); cyl('metal_d', (0, -0.6, z + 0.45), (0, -0.615, z + 0.45), 0.19, 12); box('black', (-0.25, -0.605, z + 0.74), (0.25, -0.6, z + 0.82))
    addcol((-0.3, -0.6, z), (0.3, 0, z + 0.85))


def stairs(x0, x1, ys, z0=F0, z1=F1, rail_x=None, n=15):
    """A straight flight rising toward +y from ys; rail_x: the open side's x."""
    r = (z1 - z0) / n; g = 0.25
    for k in range(1, n):
        ya, yb = ys + (k - 1) * g, ys + k * g
        with detail(0):
            box('floor_wood', (x0, ya - 0.02, z0 + k * r - 0.04), (x1, yb, z0 + k * r))
            box('trim', (x0, ya, z0), (x1, yb, z0 + k * r - 0.04))
        addcol((x0, ya, z0), (x1, yb, z0 + k * r))
    if rail_x is not None:
        with detail(0):
            run = (n - 1) * g
            for k in range(0, n, 2):
                yy = ys + k * g + 0.1
                box('trim', (rail_x - 0.02, yy - 0.02, z0 + min(k + 1, n - 1) * r), (rail_x + 0.02, yy + 0.02, z0 + (k + 1) * r + 0.9))
            hexa('wood_d', (rail_x - 0.03, ys, z0 + r + 0.9), (0.06, 0, 0), (0, run, (n - 1) * r), (0, 0, 0.05))


def balustrade(x0, y0, x1, y1, z, h=1.0):
    """A guard rail upstairs along the line (x0, y0) - (x1, y1)."""
    L = math.hypot(x1 - x0, y1 - y0); n = max(1, int(L / 0.14))
    with detail(0):
        for k in range(n + 1):
            px, py = x0 + (x1 - x0) * k / n, y0 + (y1 - y0) * k / n
            box('trim', (px - 0.015, py - 0.015, z), (px + 0.015, py + 0.015, z + h - 0.04))
        box('wood_d', (min(x0, x1) - 0.03, min(y0, y1) - 0.03, z + h - 0.04), (max(x0, x1) + 0.03, max(y0, y1) + 0.03, z + h))
    addcol((min(x0, x1) - 0.04, min(y0, y1) - 0.04, z), (max(x0, x1) + 0.04, max(y0, y1) + 0.04, z + h))


# ============================================================================== props on a plot (set p)
def mailbox(x):
    with part('p'):
        box('wood', (x - 0.04, 0.35, 0), (x + 0.04, 0.43, 1.05))
        box('metal_d', (x - 0.11, 0.18, 1.05), (x + 0.11, 0.6, 1.27)); box('door', (x - 0.112, 0.17, 1.07), (x + 0.112, 0.18, 1.25))
        box('chrome', (x + 0.11, 0.3, 1.2), (x + 0.12, 0.42, 1.32))
        addcol((x - 0.1, 0.2, 0), (x + 0.1, 0.6, 1.27))


def bins(x, y):
    with part('p'):
        for (k, g) in ((0, 'bin_g'), (1, 'bin_b')):
            bx = x + 0.68 * k
            box(g, (bx, y, 0.08), (bx + 0.56, y + 0.68, 0.98)); box(g, (bx - 0.02, y - 0.03, 0.98), (bx + 0.58, y + 0.7, 1.04))
            cyl('black', (bx + 0.04, y + 0.62, 0.1), (bx - 0.02, y + 0.62, 0.1), 0.1, 8); cyl('black', (bx + 0.52, y + 0.62, 0.1), (bx + 0.58, y + 0.62, 0.1), 0.1, 8)
            box('black', (bx + 0.05, y + 0.7, 0.92), (bx + 0.51, y + 0.75, 0.96))
        addcol((x, y, 0), (x + 1.24, y + 0.7, 1.04))


def patio(x0, y0, x1, y1, table_set=True, bbq=True):
    path(x0, y0, x1, y1, 0.10, 'paver')
    with part('p'):
        cx, cy = 0.5 * (x0 + x1), 0.5 * (y0 + y1)
        if table_set:
            with at(cx, cy, 0):
                table(0.10, 1.4, 0.8, 0.72, 'wood', 'wood')
                for (xx, yy, r) in ((-0.35, 0.72, 0), (0.35, 0.72, 0), (-0.35, -0.72, 2), (0.35, -0.72, 2)):
                    with at(xx, yy, r): chair(0.10, 'wood', 'wood')
                cyl('metal_d', (0, 0, 0.10), (0, 0, 2.3), 0.02, 6, False)
                for k in range(8):
                    a0, a1 = TAU * k / 8, TAU * (k + 1) / 8
                    tri('fab_c', (0, 0, 2.35), (1.25 * math.cos(a0), 1.25 * math.sin(a0), 2.0), (1.25 * math.cos(a1), 1.25 * math.sin(a1), 2.0))
                    tri('fab_c', (0, 0, 2.35), (1.25 * math.cos(a1), 1.25 * math.sin(a1), 2.0), (1.25 * math.cos(a0), 1.25 * math.sin(a0), 2.0))
        if bbq:
            bx, by = x1 - 0.5, y1 - 0.45
            for (a, b) in ((-0.2, -0.15), (0.2, -0.15), (-0.2, 0.15), (0.2, 0.15)): cyl('metal_d', (bx + a, by + b, 0.1), (bx + a * 0.8, by + b * 0.8, 0.75), 0.012, 5, False)
            ball('black', (bx, by, 0.85), 0.27, 0.75, 10, 6)
            addcol((bx - 0.27, by - 0.27, 0), (bx + 0.27, by + 0.27, 1.0))


def shed(x, y, w=2.2, d=1.8):
    with part('p'):
        with detail(0):
            box('wood', (x, y, 0.0), (x + w, y + d, 1.95))
            hexa('roof_flat', (x - 0.12, y - 0.12, 1.95), (w + 0.24, 0, 0), (0, d + 0.24, 0.22), (0, 0, 0.05))
            box('door_in', (x + 0.5, y - 0.02, 0.05), (x + 1.3, y, 1.8)); box('chrome', (x + 1.18, y - 0.04, 0.9), (x + 1.22, y - 0.02, 1.0))
        addcol((x, y, 0), (x + w, y + d, 2.0))
        rect_rec(M.NG, x - 0.2, y - 0.2, x + w + 0.2, y + d + 0.2)


def porch_posts(xs, y, z0, z1, rail_to=None):
    with detail(1):
        for px in xs:
            box('trim', (px - 0.06, y - 0.06, z0), (px + 0.06, y + 0.06, z1))
            addcol((px - 0.07, y - 0.07, z0), (px + 0.07, y + 0.07, z1))


# ============================================================================== the designs
def rooms_bungalow(B, hx0, hx1, z, open_plan, ceil_z):
    """The rooms of a one-storey house in the block B: a hall through the middle (hx0 .. hx1), living room
    (front) and kitchen (back) to the left, two bedrooms to the right, the bathroom at the hall's end."""
    x0, y0, x1, y1 = B[0] + T, B[1] + T, B[2] - T, B[3] - T
    ym = y0 + 4.4; yb = y1 - 2.3; yq = y0 + 3.8
    top = ceil_z
    # partitions
    PY(hx0 - TI / 2, y0, y1, z, top, [(y0 + 0.9, y0 + 3.0, 0, 2.15, 'open'), (ym + 0.3, ym + 1.25, 0, 2.05, 'open' if open_plan else 'door', dict(sw=1.0))])
    PY(hx1 + TI / 2, y0, y1, z, top, [(yq - 1.2, yq - 0.25, 0, 2.05, 'door', dict(hinge='r')), (yq + 0.35, yq + 1.3, 0, 2.05, 'door')])
    if not open_plan: PX(ym, x0, hx0 - TI, z, top, [(x0 + 2.9, x0 + 5.0, 0, 2.15, 'open')])
    PX(yq, hx1 + TI, x1, z, top)
    PX(yb, hx0, hx1, z, top, [(hx0 + 0.35, hx0 + 1.3, 0, 2.05, 'door', dict(sw=1.0))])
    # THE WALK (the front door at B's front wall is the caller's: it comes in at the hall's middle)
    hc = 0.5 * (hx0 + hx1)
    T2 = [(hc, y0 + 1.95, z), (hx0 - 1.6, y0 + 1.95, z), (hc, y0 + 1.95, z),                     # the living room
          (hc, ym + 0.78, z), (hx0 - 1.4, ym + 0.78, z)]                                          # the kitchen
    T2 += [(x0 + 3.95, ym + 0.78, z), (x0 + 3.95, ym - 0.9, z), (x0 + 3.95, ym + 0.78, z)]         # ... and through to the living room and back
    T2 += [(hc, ym + 0.78, z), (hc, yq - 0.72, z), (hx1 + 0.55, yq - 0.72, z), (hx1 + 0.55, y0 + 0.8, z), (hx1 + 0.55, yq - 0.72, z), (hc, yq - 0.72, z),      # bedroom 1
           (hc, yq + 0.82, z), (hx1 + 0.75, yq + 0.82, z), (hx1 + 0.75, yq + 2.2, z), (hx1 + 0.75, yq + 0.82, z), (hc, yq + 0.82, z),                        # bedroom 2
           (hx0 + 0.825, yb - 0.6, z), (hx0 + 0.825, yb + 0.7, z), (hx0 + 0.825, yb - 0.6, z), (hc, y0 + 0.6, z)]                                          # the bathroom, and back to the door
    tour(T2)
    # floors and ceilings
    floor((x0, y0, hx0, y1), z + 0.004); floor((hx0, y0, hx1, yb), z + 0.004)
    floor((hx1, y0, x1, y1), z + 0.004, 'carpet'); floor((hx0, yb, hx1, y1), z + 0.004, 'floor_tile')
    ceiling((x0, y0, x1, y1), top)
    with part('i'):
        lx = 0.5 * (x0 + hx0)
        # the living room
        with at(x0 + 2.3, y0 + 0.03, 2): sofa(z, 3, 'fab_a')
        with at(x0 + 1.5, ym - 0.06, 0): tv_unit(z, 1.7)
        with at(x0 + 2.3, y0 + 2.1, 0):
            rug(z, 2.9, 2.2, 'rug_a'); table(z, 1.1, 0.6, 0.4, 'veneer', 'black', True)
        with at(x0 + 0.02, y0 + 3.6, 1): bookshelf(z, 0.9, 1.9)
        with at(hx0 - TI - 0.02, y0 + 3.7, 3): armchair(z, 'fab_b')
        with at(x0 + 0.5, y0 + 0.1, 2): floor_lamp(z)
        potplant(hx0 - 0.45, y0 + 0.4, z, 0.18)
        pendant(lx, y0 + 2.3, top, 0.6)
        with at(hx0 - TI - 0.002, y0 + 0.45, 3): picture(z + 1.35, 0.5, 0.7, 'pic_a')
        # the kitchen and the table
        with at(x0 + 0.02, y1 - 0.02, 0): kitchen_run(z, 2.7, wallcab=False)
        with at(x0 + 0.02, ym + 0.9, 1): bookshelf(z, 1.0, 2.0)
        with at(lx + 0.6, ym + 1.75, 0): dining(z, 4, 1.5, 0.85)
        pendant(lx + 0.6, ym + 1.75, top, 0.6, 0.75)
        ceiling_lamp(x0 + 1.6, y1 - 1.2, top, 0.5)
        # the hall
        with at(hx1 - 0.0, y0 + 1.3, 3): coat_rack(z)
        ceiling_lamp(0.5 * (hx0 + hx1), y0 + 1.6, top, 0.45); ceiling_lamp(0.5 * (hx0 + hx1), yb - 1.3, top, 0.4)
        with at(0.5 * (hx0 + hx1), y0 + 2.2, 0): rug(z, 0.9, 2.2, 'rug_b')
        # bedroom 1 (front)
        bx = 0.5 * (hx1 + x1)
        with at(bx + 0.1, yq - TI / 2 - 0.01, 0): bed(z, 1.6, 'linen', 'fab_a')
        with at(bx - 0.98, yq - TI / 2 - 0.01, 0): bedside(z)
        with at(bx + 1.18, yq - TI / 2 - 0.01, 0): bedside(z, False)
        with at(x1 - 0.02, y0 + 1.1, 3): wardrobe(z, 1.6)
        ceiling_lamp(bx, y0 + 1.9, top, 0.5)
        with at(bx, y0 + 0.02, 2): radiator(z, 0.8)
        # bedroom 2 (back)
        with at(x1 - 0.02, yq + 1.5, 3): bed(z, 0.95, 'linen', 'fab_b')
        with at(bx - 0.1, y1 - 0.02, 0): desk(z, 1.25)
        with at(hx1 + TI + 0.02, y1 - 0.9, 1): bookshelf(z, 0.8, 1.5)
        ceiling_lamp(bx, 0.5 * (yq + y1), top, 0.5)
        with at(bx - 0.6, yq + TI / 2 + 0.01, 2): picture(z + 1.3, 0.6, 0.45, 'pic_b')
        # the bathroom
        with at(hx0 + 0.01, y1 - 0.01, 0): bathtub(z, hx1 - hx0 - 0.02)
        with at(hx1 - 0.01, yb + 0.55, 3): toilet(z)
        with at(hx0 + 0.01, yb + 0.6, 1): basin(z, 0.65)
        ceiling_lamp(0.5 * (hx0 + hx1), 0.5 * (yb + y1), top, 0.45)


def rooms_two_storey(B, hw, z, ys):
    """Two storeys in the block B, the hall and the stairs in a strip of width hw on the RIGHT (x1 side):
    living room (front) and kitchen (back) on the left; upstairs two bedrooms on the left, the bathroom at
    the front of the strip, the landing at its back. ys: where the flight begins."""
    x0, y0, x1, y1 = B[0] + T, B[1] + T, B[2] - T, B[3] - T
    hx = x1 - hw; sx0 = x1 - 1.0; ye = ys + 3.5; ym = y0 + 5.0
    top0 = F1 - SLAB
    # ---- the ground floor
    PY(hx - TI / 2, y0, y1, z, top0, [(y0 + 0.8, y0 + 2.8, 0, 2.15, 'open'), (ym + 0.5, ym + 1.45, 0, 2.05, 'door', dict(sw=1.0))])
    PX(ym, x0, hx - TI, z, top0, [(x0 + 1.5, x0 + 3.3, 0, 2.15, 'open')])
    floor((x0, y0, hx, y1), z + 0.004); floor((hx, y0, x1, y1), z + 0.004, 'floor_tile')
    stairs(sx0, x1, ys, z, F1, sx0)
    with part('i'):
        lx = 0.5 * (x0 + hx)
        with at(x0 + 0.02, y0 + 2.4, 1): sofa(z, 3, 'fab_a')
        with at(hx - TI - 0.02, y0 + 4.0, 3): tv_unit(z, 1.5)
        with at(x0 + 1.9, y0 + 2.4, 0):
            rug(z, 2.0, 2.8, 'rug_a'); table(z, 0.6, 1.0, 0.4, 'veneer', 'black', True)
        with at(lx + 0.8, y0 + 0.05, 2): armchair(z, 'fab_b')
        with at(x0 + 0.6, ym - TI / 2 - 0.01, 0): bookshelf(z, 0.9, 1.9)
        with at(x0 + 0.3, y0 + 0.45, 2): floor_lamp(z)
        with at(x0 + 0.002, y0 + 2.4, 1): picture(z + 1.35, 1.0, 0.6, 'pic_b')
        potplant(hx - 0.4, y0 + 0.4, z, 0.18)
        pendant(lx, y0 + 2.4, top0, 0.6)
        with at(x0 + 0.02, y1 - 0.02, 0): kitchen_run(z, 2.6, wallcab=False)
        with at(lx + 0.1, ym + 1.5, 0): dining(z, 4, 1.4, 0.8)
        pendant(lx + 0.1, ym + 1.5, top0, 0.6, 0.75)
        with at(x0 + 0.02, ym + 1.3, 1): radiator(z, 0.9)
        if ys - y0 > 3.0:                            # (not in a short hall - design e: its bench stood where one comes off the stairs)
            with at(x1 - 0.0, y0 + 0.9, 3): coat_rack(z)        # (on the outer wall: it hung across the living room's opening)
        ceiling_lamp(hx + 0.6, y0 + 1.5, top0, 0.45); ceiling_lamp(hx + 0.6, ye + 0.9, top0, 0.4)
        with at(x1 - 0.02, y1 - 0.75, 3): washer(z)
    # THE WALK: hall, living room, through to the kitchen, back into the hall by the kitchen's door, up the
    # stairs, the bathroom and both bedrooms, down again
    hp = hx + 0.57; sxm = sx0 + 0.5; ybu = min(ys - 0.15, y0 + 3.0)
    tour([(hp, y0 + 1.8, z), (hx - 1.5, y0 + 1.8, z), (x0 + 2.75, y0 + 1.8, z), (x0 + 2.75, ym + 0.5, z), (hx - 0.6, ym + 0.5, z), (hx - 0.6, ym + 0.975, z), (hp, ym + 0.975, z),
          (hp, ys - 0.55, z), (sxm, ys - 0.55, z), (sxm, ye + 0.5, F1), (hp, ye + 0.5, F1),
          (hp, ybu + 0.5, F1), (hp, ybu - 0.7, F1), (hp, ybu + 0.5, F1),
          (hp, ym - 0.825, F1), (hx - 1.2, ym - 0.825, F1), (hp, ym - 0.825, F1),
          (hp, ym + 0.825, F1), (hx - 1.2, ym + 0.825, F1), (hp, ym + 0.825, F1),
          (hp, ye + 0.5, F1), (sxm, ye + 0.5, F1), (sxm, ys - 0.55, z), (hp, ys - 0.55, z)])
    # ---- the upper floor
    top1 = F1 + 2.5
    slab_with_hole((x0 - 0.02, y0 - 0.02, x1 + 0.02, y1 + 0.02), F1, (sx0 - 0.02, ys - 0.02, x1 + 0.02, ye), 'carpet')
    yb = min(ys - 0.15, y0 + 3.0)                # the bathroom's back wall, in front of the stairwell
    PY(hx - TI / 2, y0, y1, F1, top1, [(ym - 1.3, ym - 0.35, 0, 2.05, 'door', dict(sw=1.0)), (ym + 0.35, ym + 1.3, 0, 2.05, 'door', dict(sw=1.0, hinge='r'))])
    PX(ym, x0, hx - TI, F1, top1)
    PX(yb, hx, x1, F1, top1, [(hx + 0.12, hx + 1.02, 0, 2.05, 'door', dict(sw=-1.0))])
    floor((hx, y0, x1, yb), F1 + 0.004, 'floor_tile')
    ceiling((x0, y0, x1, y1), top1)
    balustrade(sx0 - 0.03, ys + 0.0, sx0 - 0.03, ye, F1); balustrade(sx0 - 0.03, ys - 0.03, x1, ys - 0.03, F1)
    with part('i'):
        bx = 0.5 * (x0 + hx)
        with at(bx - 0.4, ym - TI / 2 - 0.01, 0): bed(F1, 1.6, 'linen', 'fab_b')
        with at(bx - 1.48, ym - TI / 2 - 0.01, 0): bedside(F1)
        with at(bx + 0.68, ym - TI / 2 - 0.01, 0): bedside(F1)
        with at(hx - TI - 0.02, y0 + 1.2, 3): wardrobe(F1, 1.8)
        with at(x0 + 0.02, y0 + 0.6, 1): dresser(F1, 1.0)
        ceiling_lamp(bx, y0 + 2.6, top1, 0.5)
        with at(x0 + 0.55, y1 - 0.02, 0): bed(F1, 0.95, 'linen', 'fab_a')
        with at(bx + 0.7, y1 - 0.02, 0): desk(F1, 1.25)
        with at(hx - TI - 0.02, ym + 2.4, 3): wardrobe(F1, 1.2)
        with at(bx, ym + 1.6, 0): rug(F1, 1.4, 1.8, 'rug_b')
        ceiling_lamp(bx, 0.5 * (ym + y1), top1, 0.5)
        if yb - y0 < 2.6:
            # (a short bathroom - design e's: the bath along its side wall ended 40 cm behind the door and nobody
            #  got in; it stands across the front wall, under the window)
            with at(hx + 0.07 + 1.7, y0 + 0.02, 2): bathtub(F1, 1.7)
            with at(x1 - 0.01, y0 + 1.15, 3): basin(F1, 0.6)
        else:
            with at(hx + TI / 2 + 0.01, y0 + 0.05, 1):
                with xf(sx=-1.0, tx=1.7): bathtub(F1, 1.7)
            with at(x1 - 0.01, y0 + 0.7, 3): basin(F1, 0.6)
        with at(x1 - 0.01, y0 + 1.75, 3): toilet(F1)
        ceiling_lamp(hx + 0.5 * hw, 0.5 * (y0 + yb), top1, 0.45)
        ceiling_lamp(hx + 0.55, ye + 0.8, top1, 0.4)
        with at(hx + 0.5, y1 - 0.02, 0): bookshelf(F1, 0.8, 0.8)


def house_a():
    """A bungalow under one long gable, a gabled porch, a garage at its side."""
    global FR
    FR = 'frame'
    B = (-7.6, 6.0, 4.0, 14.6); ze = F0 + 2.72; G = (4.0, 6.7, 7.9, 13.0)
    plinth(B); plinth(G, ZP)
    hx0, hx1 = -1.5, 0.4
    lt = dict(lintel=True)
    W('f', B, F0, ze, [(-6.6, -3.3, 0.7, 2.15, 'win', lt), (-1.05, -0.05, 0, 2.1, 'door', dict(ang=100)), (1.4, 3.1, 0.9, 2.15, 'win', lt)])
    W('b', B, F0, ze, [(-6.9, -5.3, 1.05, 2.15, 'win', lt), (-4.4, -2.3, 0.02, 2.15, 'win', dict(patio=True)), (-0.95, -0.15, 1.5, 2.1, 'win', dict(bare=True)), (1.4, 3.1, 0.9, 2.15, 'win', lt)])
    W('l', B, F0, ze, [(7.4, 8.9, 0.9, 2.15, 'win', lt), (12.0, 13.2, 1.05, 2.15, 'win', lt)])
    W('r', B, F0, ze, [(13.3, 14.1, 0.9, 2.15, 'win', lt)])
    tour([(-0.55, 0.6, -1), (-0.55, 5.2, F0 - 0.02), (-0.55, 6.9, F0)])
    rooms_bungalow(B, hx0, hx1, F0, False, F0 + 2.6)
    tour([(-0.55, 6.9, F0), (-0.55, 5.2, F0 - 0.02), (-0.55, 0.6, -1)])
    gable(B, ze, 30, 'x', 0.5, 0.4, 'roof', 'clad')
    chimney(-5.6, 10.3, 0.6, 0.9, ze + 1.2, ze + 3.5)
    # the garage: brick, its gable to the street
    gz = ZP + 2.55
    W('f', G, ZP, gz, [(4.55, 7.35, 0, 2.2, 'gdoor')], 'brick', 'conc')
    W('b', G, ZP, gz, [], 'brick', 'conc'); W('r', G, ZP, gz, [(8.6, 9.6, 1.1, 1.9, 'win', dict(bare=True))], 'brick', 'conc')
    gable(G, gz, 30, 'y', 0.35, 0.35, 'roof', 'clad')
    floor((G[0], G[1] + T, G[2] - T, G[3] - T), ZP + 0.004, 'conc'); ceiling((G[0], G[1] + T, G[2] - T, G[3] - T), gz, 'ceil')
    # the porch: a little gable on two posts
    pr = (-1.9, 4.5, 0.8, 6.0)
    with detail(1): box('conc', (pr[0], pr[1], -0.3), (pr[2], pr[3], F0 - 0.02))
    addcol((pr[0], pr[1], -0.3), (pr[2], pr[3], F0)); rect_rec(M.NG, pr[0] - 0.3, pr[1] - 0.8, pr[2] + 0.3, pr[3])
    steps(-1.3, 0.2, pr[1], 1, F0 - 0.02)
    porch_posts((pr[0] + 0.1, pr[2] - 0.1), pr[1] + 0.1, F0 - 0.02, F0 + 2.4)
    with detail(1): gable((pr[0], pr[1], pr[2], pr[3] + 0.6), F0 + 2.4, 30, 'y', 0.2, 0.25, 'roof', 'clad', False, False)
    wall_lamp(0.25, 6.0, F0 + 1.95); number_plate(-1.35, 6.0, F0 + 1.6)
    drive(4.3, 7.6, 6.7); path(-1.3, 0, 0.2, 4.16); path(0.2, 2.6, 4.3, 3.8)
    mailbox(-1.8); bins(8.0, 9.0); patio(-5.6, 14.6, -1.2, 18.0); shed(4.8, 18.6)
    gplant('tree', -5.6, 3.0, 5.5); gplant('tree', 6.8, 17.0, 6.5)
    hedge(-7.4, 5.05, -2.2, 5.75)


def house_b():
    """Two storeys, the gable to the street, a veranda across the front, a carport at the side."""
    global FR
    FR = 'frame'
    B = (-4.6, 6.2, 3.4, 15.6); ze = F1 + 2.62
    plinth(B)
    sr = dict(surround=True)
    W('f', B, F0, F1, [(-3.6, -1.2, 0.6, 2.15, 'win', sr), (1.45, 2.45, 0, 2.1, 'door', dict(ang=100, hinge='r', glazed=True))], 'clad')
    W('b', B, F0, F1, [(-3.9, -2.5, 1.05, 2.15, 'win', sr), (-1.6, 0.2, 0.02, 2.15, 'win', dict(patio=True)), (1.5, 2.4, 0, 2.1, 'door', dict(ang=95))], 'clad')
    W('l', B, F0, F1, [(7.6, 9.4, 0.9, 2.15, 'win', sr), (12.6, 13.8, 1.05, 2.15, 'win', sr)], 'clad')
    W('r', B, F0, F1, [(7.2, 8.0, 1.2, 2.1, 'win', dict(surround=True, bare=True))], 'clad')
    W('f', B, F1, ze, [(-3.4, -1.4, 0.85, 2.1, 'win', dict(surround=True, shutters=True)), (1.2, 2.4, 1.2, 2.1, 'win', dict(surround=True, bare=True))], 'clad')
    W('b', B, F1, ze, [(-3.4, -1.6, 0.85, 2.1, 'win', sr), (1.3, 2.5, 0.85, 2.1, 'win', sr)], 'clad')
    W('l', B, F1, ze, [(7.8, 9.2, 0.85, 2.1, 'win', sr), (12.4, 13.8, 0.85, 2.1, 'win', sr)], 'clad')
    W('r', B, F1, ze, [], 'clad')
    tour([(1.95, 0.6, -1), (1.95, 5.3, F0 - 0.02), (1.95, 6.9, F0)])
    rooms_two_storey(B, 2.2, F0, 9.6)
    tour([(1.75, 14.8, F0), (1.95, 14.8, F0), (1.95, 16.6, -1), (1.95, 14.8, F0), (1.75, 14.8, F0), (1.75, 7.2, F0), (1.95, 6.9, F0), (1.95, 5.3, F0 - 0.02), (1.95, 0.6, -1)])
    gable(B, ze, 40, 'y', 0.45, 0.45, 'roof', 'clad')
    chimney(-2.9, 11.4, 0.55, 0.8, ze + 1.0, ze + 4.3)
    # the veranda
    vr = (-4.6, 4.5, 3.4, 6.2)
    with detail(1): box('wood', (vr[0], vr[1], F0 - 0.14), (vr[2], vr[3], F0 - 0.02))
    with detail(0): box('conc', (vr[0] + 0.1, vr[1] + 0.1, -0.3), (vr[2] - 0.1, vr[3], F0 - 0.14))
    addcol((vr[0], vr[1], -0.3), (vr[2], vr[3], F0)); rect_rec(M.NG, vr[0] - 0.3, vr[1] - 0.9, vr[2] + 0.3, vr[3])
    steps(1.2, 2.7, vr[1], 1, F0 - 0.02, 'wood')
    xs = (-4.5, -1.9, 0.9, 3.3)
    porch_posts(xs, vr[1] + 0.08, F0 - 0.02, F0 + 2.5)
    with detail(1): slab([(vr[0] - 0.3, vr[1] - 0.35, F0 + 2.45), (vr[2] + 0.3, vr[1] - 0.35, F0 + 2.45), (vr[2] + 0.3, vr[3], F0 + 2.95), (vr[0] - 0.3, vr[3], F0 + 2.95)], 0.12, 'roof')
    with detail(0):
        for (xa, xb) in ((xs[0], xs[1]), (xs[1], xs[2])):
            box('trim', (xa, vr[1] + 0.05, F0 + 0.85), (xb, vr[1] + 0.11, F0 + 0.92)); box('trim', (xa, vr[1] + 0.06, F0 + 0.1), (xb, vr[1] + 0.10, F0 + 0.15))
            n = int((xb - xa) / 0.13)
            for k in range(1, n): box('trim', (xa + (xb - xa) * k / n - 0.015, vr[1] + 0.065, F0 + 0.15), (xa + (xb - xa) * k / n + 0.015, vr[1] + 0.095, F0 + 0.85))
        with part('p'):
            with at(-3.0, 5.95, 0): chair(F0 - 0.02, 'wood', 'fab_c')
            with at(-1.6, 5.95, 0): chair(F0 - 0.02, 'wood', 'fab_c')
            potplant(0.3, 5.7, F0 - 0.02, 0.2, 'boxball')
    addcol((xs[0], vr[1] + 0.03, F0), (xs[2], vr[1] + 0.13, F0 + 0.92))
    wall_lamp(1.1, 6.2, F0 + 1.95); number_plate(2.85, 6.2, F0 + 1.6)
    carport((3.6, 5.4, 7.0, 11.4))
    drive(3.75, 6.85, 11.4); path(1.2, 0, 2.7, 4.16)
    mailbox(0.8); bins(7.2, 12.0); patio(-3.4, 15.6, 0.6, 18.6, True, False); shed(-8.4, 19.0)
    gplant('tree', -6.4, 3.2, 6.5); gplant('tree', 5.5, 18.0, 5.0)


def house_c():
    """Two storeys under a hipped roof: brick below, render above, the garage built in."""
    global FR
    FR = 'frame_d'
    B = (-5.6, 6.4, 5.0, 14.6); ze = F1 + 2.62
    x0, y0, x1, y1 = B[0] + T, B[1] + T, B[2] - T, B[3] - T
    plinth(B)
    gx = 1.55; gy = 12.35                       # the garage: x from gx to the right wall, y from the front wall to gy
    lt = dict(lintel=True)
    W('f', B, F0, F1, [(-4.7, -1.9, 0.7, 2.15, 'win', lt), (-0.1, 0.9, 0, 2.1, 'door', dict(ang=100)), (1.95, 4.6, 0, 2.2, 'gdoor')])
    W('b', B, F0, F1, [(-4.8, -3.2, 1.05, 2.15, 'win', lt), (-2.4, -0.4, 0.02, 2.15, 'win', dict(patio=True)), (1.2, 2.6, 1.05, 2.15, 'win', lt), (3.2, 4.1, 0, 2.1, 'door', dict(ang=95))])
    W('l', B, F0, F1, [(7.6, 9.6, 0.9, 2.15, 'win', lt), (12.0, 13.4, 1.05, 2.15, 'win', lt)])
    W('r', B, F0, F1, [(13.0, 13.9, 1.05, 2.15, 'win', lt)])
    W('f', B, F1, ze, [(-4.4, -2.2, 0.85, 2.1, 'win'), (-0.25, 0.55, 1.0, 2.1, 'win', dict(bare=True)), (2.2, 4.2, 0.85, 2.1, 'win')], 'render')
    W('b', B, F1, ze, [(-4.4, -2.4, 0.85, 2.1, 'win'), (0.2, 1.0, 1.3, 2.1, 'win', dict(bare=True)), (2.4, 3.8, 1.2, 2.1, 'win', dict(bare=True))], 'render')
    W('l', B, F1, ze, [(8.0, 9.4, 0.85, 2.1, 'win'), (12.0, 13.4, 0.85, 2.1, 'win')], 'render')
    W('r', B, F1, ze, [(8.0, 9.4, 0.85, 2.1, 'win')], 'render')
    with detail(0):                              # the band between brick and render: four strips on the faces (one box lay as a lid over the whole upper floor and the stairwell)
        for (a0, b0, a1, b1) in ((B[0] - 0.02, B[1] - 0.02, B[2] + 0.02, B[1] + 0.01), (B[0] - 0.02, B[3] - 0.01, B[2] + 0.02, B[3] + 0.02), (B[0] - 0.02, B[1], B[0] + 0.01, B[3]), (B[2] - 0.01, B[1], B[2] + 0.02, B[3])):
            box('sill', (a0, b0, F1 - 0.08), (a1, b1, F1 + 0.04))
    z = F0; top0 = F1 - SLAB
    hxa, hxb = -0.6, 1.5; sx0 = 0.5; ys = 8.0; ye = ys + 3.5; ym = 10.95
    # ---- the ground floor
    PY(hxa - TI / 2, y0, gy, z, top0, [(y0 + 0.6, y0 + 2.4, 0, 2.15, 'open')])
    PY(gx - TI / 2 + 0.0, y0, gy, z, top0)                                     # the garage's wall
    PX(gy, hxa, x1, z, top0, [(hxa + 0.08, hxa + 1.0, 0, 2.05, 'door', dict(sw=-1.0))])
    PX(ym, x0, hxa - TI, z, top0, [(x0 + 1.4, x0 + 3.4, 0, 2.15, 'open')])
    floor((x0, y0, hxa, y1), z + 0.004); floor((hxa, y0, gx, gy), z + 0.004, 'floor_tile'); floor((hxa, gy, x1, y1), z + 0.004, 'floor_tile')
    floor((gx, y0, x1, gy), z + 0.006, 'conc')
    with detail(0): hexa('conc', (1.95, 6.4, ZP - 0.02), (2.65, 0, 0), (0, -0.7, 0), (0, 0.7, F0 - ZP + 0.02))
    stairs(sx0, gx - TI, ys, z, F1, sx0)
    with part('i'):
        lx = 0.5 * (x0 + hxa)
        with at(x0 + 0.02, y0 + 2.2, 1): sofa(z, 3, 'fab_b')
        with at(hxa - TI - 0.02, y0 + 3.3, 3): tv_unit(z, 1.5)
        with at(x0 + 1.9, y0 + 2.2, 0):
            rug(z, 2.0, 2.8, 'rug_b'); table(z, 0.6, 1.0, 0.4, 'veneer', 'black', True)
        with at(lx - 0.3, ym - TI / 2 - 0.01, 0): bookshelf(z, 1.0, 1.9)
        with at(lx + 0.2, y0 + 0.9, 2): armchair(z, 'fab_a')
        with at(x0 + 0.3, y0 + 0.45, 2): floor_lamp(z)
        potplant(hxa - 0.45, ym - 0.5, z, 0.18)
        pendant(lx, y0 + 2.2, top0, 0.6)
        with at(x0 + 0.002, y0 + 2.2, 1): picture(z + 1.35, 1.0, 0.6, 'pic_a')
        with at(x0 + 0.02, y1 - 0.02, 0): kitchen_run(z, 2.7, wallcab=False)
        with at(x0 + 0.02, ym + 0.75, 1): bookshelf(z, 1.0, 2.0)
        with at(hxa - 0.8, gy + 0.25, 1): dining(z, 4, 1.4, 0.8)        # (in the kitchen's end: the table stood 55 cm behind the hall's door and nobody got through it)
        pendant(hxa - 0.8, gy + 0.25, top0, 0.6, 0.75); ceiling_lamp(x0 + 1.8, y1 - 1.6, top0, 0.5); ceiling_lamp(hxa + 2.6, y1 - 1.0, top0, 0.45)
        with at(x1 - 0.02, y1 - 0.5, 3): washer(z)
        with at(hxa, 9.75, 1): coat_rack(z)                    # (on the hall's wall across from the stairs: it hung across the living room's opening, and at the stairs' foot one came down onto its bench)
        ceiling_lamp(hxa + 0.5, y0 + 1.4, top0, 0.45); ceiling_lamp(hxa + 0.5, gy - 0.6, top0, 0.4)
        # in the garage: shelves and a workbench at its back
        with at(0.5 * (gx + x1), gy - TI / 2 - 0.35, 0): table(z, 2.2, 0.6, 0.9, 'wood', 'wood')
        with at(x1 - 0.02, y0 + 2.6, 3): bookshelf(z, 1.2, 1.8)
        ceiling_lamp(0.5 * (gx + x1), 0.5 * (y0 + gy), top0, 0.5)
    # ---- the upper floor
    top1 = F1 + 2.5
    slab_with_hole((x0 - 0.02, y0 - 0.02, x1 + 0.02, y1 + 0.02), F1, (sx0 - 0.02, ys - 0.02, gx - TI + 0.02, ye), 'carpet')
    yq = 10.4
    PY(hxa - TI / 2, y0, y1, F1, top1, [(8.2, 9.15, 0, 2.05, 'door', dict(sw=1.0)), (11.7, 12.65, 0, 2.05, 'door', dict(sw=1.0, hinge='r'))])
    PX(ym, x0, hxa - TI, F1, top1)
    PY(gx - TI / 2, y0, y1, F1, top1, [(y0 + 0.12, y0 + 1.05, 0, 2.05, 'door', dict(sw=-1.0)), (12.0, 12.95, 0, 2.05, 'door', dict(sw=-1.0))])
    PX(yq, gx, x1, F1, top1)
    floor((gx, yq, x1, y1), F1 + 0.004, 'floor_tile')
    ceiling((x0, y0, x1, y1), top1)
    balustrade(sx0 - 0.03, ys, sx0 - 0.03, ye, F1); balustrade(sx0 - 0.03, ys - 0.03, gx - TI, ys - 0.03, F1)
    with part('i'):
        bx = 0.5 * (x0 + hxa)
        with at(bx - 0.2, ym - TI / 2 - 0.01, 0): bed(F1, 1.8, 'linen', 'fab_a')
        with at(bx - 1.38, ym - TI / 2 - 0.01, 0): bedside(F1)
        with at(bx + 0.98, ym - TI / 2 - 0.01, 0): bedside(F1)
        with at(x0 + 0.02, y0 + 1.3, 1): wardrobe(F1, 2.0)
        with at(bx + 0.9, y0 + 0.02, 2): dresser(F1, 1.0)
        ceiling_lamp(bx, y0 + 2.0, top1, 0.5)
        with at(x0 + 0.02, y1 - 1.2, 1): bed(F1, 0.95, 'linen', 'fab_b')
        with at(bx + 0.6, y1 - 0.02, 0): desk(F1, 1.25)
        with at(hxa - TI - 0.02, y1 - 0.8, 3): wardrobe(F1, 1.2)
        ceiling_lamp(bx, 0.5 * (ym + y1), top1, 0.5)
        ex = 0.5 * (gx + x1)
        with at(x1 - 0.02, y0 + 2.2, 3): bed(F1, 1.4, 'linen', 'fab_c')
        with at(gx + 1.6, yq - TI / 2 - 0.01, 0): wardrobe(F1, 1.6)
        with at(ex + 0.2, y0 + 0.02, 2): desk(F1, 1.2)
        ceiling_lamp(ex, y0 + 1.9, top1, 0.5)
        with at(gx + 0.02, y1 - 0.01, 0): bathtub(F1, 1.7)
        with at(x1 - 0.01, yq + 0.6, 3): toilet(F1)
        with at(x1 - 0.01, yq + 1.7, 3): basin(F1, 0.8)
        ceiling_lamp(ex, 0.5 * (yq + y1), top1, 0.45)
        ceiling_lamp(hxa + 0.5, y0 + 0.7, top1, 0.35); ceiling_lamp(hxa + 0.9, ye + 0.9, top1, 0.4)
        with at(hxa + 1.0, y1 - 0.02, 0): bookshelf(F1, 0.9, 1.2)
    # THE WALK: in, the living room, through to the kitchen, round by the back room into the hall, out at the
    # back door and in, up the stairs, the bathroom, three bedrooms, down and out
    hm = -0.05; sm = 0.9
    tour([(0.4, 0.6, -1), (0.4, 5.6, -1), (0.4, 7.1, F0), (hm, 7.55, F0), (hm, 8.3, F0), (-1.6, 8.3, F0), (-2.0, 9.1, F0), (-2.4, 11.5, F0), (-2.2, 12.0, F0), (-2.2, 13.85, F0), (hm, 13.85, F0), (hm, 13.1, F0),
          (3.65, 13.1, F0), (3.65, 13.9, F0), (3.65, 15.6, -1), (3.65, 13.9, F0), (3.65, 13.1, F0), (hm, 12.95, F0),
          (hm, 11.9, F0), (hm, 7.5, F0), (sm, 7.5, F0), (sm, 12.0, F1),
          (sm, 12.475, F1), (2.4, 12.475, F1), (sm, 12.475, F1), (hm, 12.175, F1), (-1.6, 12.175, F1), (hm, 12.175, F1),
          (hm, 8.675, F1), (-1.6, 8.675, F1), (hm, 8.675, F1), (hm, 7.225, F1), (2.2, 7.225, F1), (hm, 7.225, F1),
          (hm, 12.0, F1), (sm, 12.0, F1), (sm, 7.5, F0), (hm, 7.5, F0), (0.4, 7.1, F0), (0.4, 5.6, -1), (0.4, 0.6, -1)])
    hip(B, ze, 28, 0.55, 'roof')
    chimney(-3.6, 10.5, 0.6, 0.9, ze + 0.9, ze + 3.0, 'brick')
    # the canopy over the door, the steps
    with detail(1): slab([(-0.5, 5.5, F0 + 2.42), (1.3, 5.5, F0 + 2.42), (1.3, 6.4, F0 + 2.5), (-0.5, 6.4, F0 + 2.5)], 0.1, 'roof_flat', 'soffit', 'fascia_d')
    with detail(0):
        for px in (-0.45, 1.25): hexa('metal_d', (px - 0.015, 5.55, F0 + 2.3), (0.03, 0, 0), (0, 0.85, -0.6), (0, 0, 0.03))
    steps(-0.4, 1.2, 6.4, 2)
    wall_lamp(1.25, 6.4, F0 + 1.95); number_plate(-0.5, 6.4, F0 + 1.6)
    drive(1.9, 4.75, 6.4); path(-0.4, 0, 1.2, 5.7)
    mailbox(-0.9); bins(5.2, 9.5); patio(-4.6, 14.6, 0.2, 18.0); shed(4.4, 19.0)
    gplant('tree', -6.0, 3.0, 6.0); gplant('tree', -6.5, 18.5, 7.0)
    hedge(-5.4, 5.2, -1.2, 5.9)


def house_d():
    """One storey, modern: a flat roof with deep eaves, render and timber, large panes, a carport."""
    global FR
    FR = 'frame_d'
    B = (-7.8, 6.0, 4.0, 14.6); ze = F0 + 2.75
    plinth(B)
    hx0, hx1 = -1.4, 0.5
    W('f', B, F0, ze, [(-7.0, -3.0, 0.3, 2.3, 'win'), (-0.95, 0.05, 0, 2.15, 'door', dict(ang=100, glazed=True)), (1.5, 3.3, 0.5, 2.3, 'win', dict(bar=True))], 'render')
    W('b', B, F0, ze, [(-7.0, -5.2, 1.05, 2.3, 'win'), (-4.6, -2.0, 0.02, 2.3, 'win', dict(patio=True)), (-0.85, -0.05, 1.6, 2.2, 'win', dict(bare=True)), (1.5, 3.3, 0.5, 2.3, 'win', dict(bar=True))], 'render')
    W('l', B, F0, ze, [(6.8, 9.6, 0.3, 2.3, 'win'), (12.0, 13.4, 1.05, 2.3, 'win')], 'render')
    W('r', B, F0, ze, [(12.6, 13.8, 0.5, 2.3, 'win', dict(bar=True))], 'render')
    tour([(-0.45, 0.6, -1), (-0.45, 5.4, F0 - 0.02), (-0.45, 6.9, F0)])
    rooms_bungalow(B, hx0, hx1, F0, True, F0 + 2.6)
    tour([(-0.45, 6.9, F0), (-0.45, 5.4, F0 - 0.02), (-0.45, 0.6, -1)])
    flat_roof(B, ze, 0.75, 0.32)
    with detail(1):                      # timber panels on the front, between the openings, and a fin wall by the door
        box('wood', (-2.8, 5.965, F0 + 0.02), (-1.2, 6.0, ze)); box('wood', (0.3, 5.965, F0 + 0.02), (1.3, 6.0, ze))
        box('wood', (0.5, 5.0, 0), (0.62, 6.0, ze))
    addcol((0.5, 5.0, 0), (0.62, 6.0, ze))
    with detail(0):
        for k in range(8): box('wood_d', (-2.8 + 0.2 * k + 0.19, 5.96, F0 + 0.02), (-2.8 + 0.2 * k + 0.2, 5.966, ze))
    with detail(1): box('conc', (-1.6, 4.9, -0.3), (0.5, 6.0, F0 - 0.02))
    addcol((-1.6, 4.9, -0.3), (0.5, 6.0, F0)); steps(-1.3, 0.3, 4.9, 1, F0 - 0.02)
    rect_rec(M.NG, -1.9, 4.2, 0.9, 6.0)
    wall_lamp(-1.2, 6.0, F0 + 2.0); number_plate(0.9, 5.965, F0 + 1.6)
    carport((4.2, 5.6, 7.8, 11.6))
    with detail(1): box('wood', (4.2, 11.5, ZP), (7.8, 11.62, 2.45))          # the carport's back screen
    addcol((4.2, 11.5, 0), (7.8, 11.62, 2.45))
    drive(4.4, 7.6, 11.5, 'conc_p'); path(-1.3, 0, 0.3, 4.56, ZP - 0.06, 'conc_p')
    mailbox(-1.8); bins(8.0, 12.0); patio(-5.8, 14.6, -0.8, 18.4);
    gplant('tree', -6.2, 2.8, 5.0); gplant('boxball', 2.4, 3.0, 1.0); gplant('tree', 6.0, 18.0, 6.5)


def house_e():
    """Two storeys with a one-storey wing: the wing holds the kitchen's end and the garage."""
    global FR
    FR = 'frame'
    B = (-7.4, 6.0, 0.0, 14.6); ze = F1 + 2.62
    Wg = (0.0, 7.4, 7.6, 13.4); wz = F0 + 2.72
    plinth(B); plinth(Wg, ZP)
    lt = dict(lintel=True)
    W('f', B, F0, F1, [(-6.5, -4.0, 0.6, 2.15, 'win', lt), (-1.95, -0.95, 0, 2.1, 'door', dict(ang=100, hinge='r'))])
    W('b', B, F0, F1, [(-6.7, -5.3, 1.05, 2.15, 'win', lt), (-4.4, -2.6, 0.02, 2.15, 'win', dict(patio=True))])
    W('l', B, F0, F1, [(7.4, 9.2, 0.9, 2.15, 'win', lt), (12.2, 13.6, 1.05, 2.15, 'win', lt)])
    W('r', B, F0, F1, [(6.3, 7.1, 1.2, 2.1, 'win', dict(bare=True)), (12.2, 13.1, 0, 2.05, 'open'), (13.6, 14.3, 1.2, 2.1, 'win', dict(bare=True))])
    W('f', B, F1, ze, [(-6.3, -4.3, 0.85, 2.1, 'win', dict(shutters=True)), (-2.1, -0.9, 1.2, 2.1, 'win', dict(bare=True))], 'render')
    W('b', B, F1, ze, [(-6.3, -4.5, 0.85, 2.1, 'win'), (-2.0, -0.8, 0.85, 2.1, 'win')], 'render')
    W('l', B, F1, ze, [(7.6, 9.0, 0.85, 2.1, 'win'), (12.2, 13.6, 0.85, 2.1, 'win')], 'render')
    W('r', B, F1, ze, [(13.5, 14.3, 1.0, 2.1, 'win', dict(bare=True))], 'render')
    tour([(-1.45, 0.6, -1), (-1.45, 5.0, -1), (-1.45, 6.8, F0)])
    rooms_two_storey(B, 2.2, F0, 8.6)
    tour([(-1.87, 12.65, F0), (1.15, 12.65, ZP + 0.1), (1.15, 14.4, -1), (1.15, 12.65, ZP + 0.1), (-1.87, 12.65, F0), (-1.87, 7.0, F0), (-1.45, 6.8, F0), (-1.45, 5.0, -1), (-1.45, 0.6, -1)])
    gable(B, ze, 38, 'y', 0.45, 0.4, 'roof', 'render')
    chimney(-5.6, 11.0, 0.55, 0.8, ze + 1.0, ze + 3.9)
    # the wing: a utility room next to the house, then the garage
    ux = 2.6
    W('f', Wg, ZP, wz, [(0.6, 1.9, 1.15, 2.2, 'win', lt), (3.2, 6.9, 0, 2.2, 'gdoor')], 'brick', 'wall_in')
    W('b', Wg, ZP, wz, [(0.7, 1.6, 0.1, 2.15, 'door', dict(ang=95))], 'brick', 'wall_in')
    W('r', Wg, ZP, wz, [], 'brick', 'conc')
    gable(Wg, wz, 30, 'x', 0.45, 0.35, 'roof', 'brick')
    PY(ux, Wg[1] + T, Wg[3] - T, ZP, wz - 0.12)
    floor((0, Wg[1] + T, ux, Wg[3] - T), ZP + 0.1, 'floor_tile'); floor((ux, Wg[1] + T, Wg[2] - T, Wg[3] - T), ZP + 0.004, 'conc')
    addcol((0.6, Wg[1] + T, -0.3), (ux, Wg[3] - T, ZP + 0.1)); addcol((0, Wg[1] + T, -0.3), (0.6, Wg[3] - T, F0))      # (the strip at the house's door level with the house's floor to the feet: 2 cm up UNDER the door's lintel stopped a man coming back in)
    ceiling((0, Wg[1] + T, Wg[2] - T, Wg[3] - T), wz - 0.12)
    with part('i'):
        with at(0.02, 9.6, 1): washer(ZP + 0.1)
        with at(0.02, 10.4, 1): washer(ZP + 0.1)
        with at(ux - TI / 2 - 0.01, 10.2, 3): bookshelf(ZP + 0.1, 1.4, 1.9)
        ceiling_lamp(1.3, 10.4, wz - 0.12, 0.45)
        ceiling_lamp(5.0, 10.4, wz - 0.12, 0.5)
        with at(5.0, Wg[3] - T - 0.35, 0): table(ZP, 2.4, 0.6, 0.9, 'wood', 'wood')
    steps(-2.2, -0.7, 6.0, 2)
    with detail(1): slab([(-2.5, 5.0, F0 + 2.4), (-0.4, 5.0, F0 + 2.4), (-0.4, 6.0, F0 + 2.62), (-2.5, 6.0, F0 + 2.62)], 0.1, 'roof')
    porch_posts((-2.4, -0.5), 5.1, 0.0, F0 + 2.36)
    wall_lamp(-0.6, 6.0, F0 + 1.95); number_plate(-2.4, 6.0, F0 + 1.6)
    drive(3.3, 6.9, 7.4); path(-2.2, 0, -0.7, 5.3); path(-0.7, 2.6, 3.3, 3.8)
    mailbox(-2.7); bins(7.7, 9.0); patio(-6.4, 14.6, -1.6, 18.2); shed(3.0, 18.8)
    gplant('tree', -5.0, 2.8, 6.0); gplant('boxball', 7.0, 3.6, 1.1); gplant('tree', 6.6, 17.6, 5.5)
    hedge(-7.6, 5.1, -3.0, 5.8)


DESIGNS = {'a': house_a, 'b': house_b, 'c': house_c, 'd': house_d, 'e': house_e}


# ============================================================================== the quarter
SX, SY = 54.0, 60.0
# (front middle X, Y; quarter turns: the way the front faces - 0 south, 1 east, 2 north, 3 west; design; mirrored; colours)
PLOTS = []
PLOT_LINES = []      # (design, mirrored, colours, quarter turns, x, y, z in game space, house number): the manifest's `plot` lines
def _plots():
    seq = ['a', 'c', 'b', 'e', 'd', 'c', 'a', 'e', 'b', 'd', 'c', 'a', 'e', 'b', 'd', 'a', 'c', 'e']
    k = 0
    def put(x, y, r):
        nonlocal k
        PLOTS.append((x, y, r, seq[k % len(seq)], (k * 7 + 3) % 5 < 2, (k * 3 + k // 4) % 4)); k += 1
    for y in (19, 1, -17, -35): put(-32, y, 1)           # the west row, facing east
    for x in (-45, -27, -9, 9): put(x, 38, 0)            # the north row, facing south
    for y in (19, 1, -17, -35): put(32, y, 3)            # the east row, facing west
    for x in (-18, 0, 18): put(x, -38, 2)                # the south row, facing north (three: the rows' end plots reach round the corners - tests/test_residential.cpp)
    for x in (-11, 11): put(x, 28, 2)                    # the two on the green, facing north
_plots()

# THE CAR PARK (2026-12-07, the owner: "make the parking lot above bigger"): its aisle runs on north out of the terrace to
# PARK_END (a terrace of its own: home.places `shoreside_park`), bays both sides all the way - 32 where there were 15.
# engine/residential.h kParkLength is PARK_END - 36 (keep in step).
PARK_END = 85.0
STREETS = [(-54, 30, 30, 36), (-30, -36, -24, 36), (24, -36, 30, 36), (-30, -36, 30, -30), (24, 36, 30, PARK_END)]      # north (and the way in from the west), west, east, south, the car park's aisle
BAYS = [(30, 38, 35.2, PARK_END - 0.2), (18.8, 40.4, 24, PARK_END - 0.4)]
GREEN = (-22, -28, 22, 4)


def in_any(x, y, rs): return any(r[0] <= x <= r[2] and r[1] <= y <= r[3] for r in rs)


def street_lamp(x, y, r):
    """A lamp post at (x, y), its arm reaching toward the frame's -y."""
    with at(x, y, r):
        with detail(0):
            cyl('metal_d', (0, 0, 0), (0, 0, 5.2), 0.07, 8); cyl('metal_d', (0, 0, 5.15), (0, -1.3, 5.45), 0.04, 6)
            box('metal_d', (-0.12, -1.75, 5.40), (0.12, -1.2, 5.5))
        with detail(2): box('lamp', (-0.10, -1.72, 5.36), (0.10, -1.25, 5.40))
        addcol((-0.08, -0.08, 0), (0.08, 0.08, 5.2))
        light_out(0, -1.5, 5.1)


def fence(x0, y0, x1, y1, h=1.6):
    L = math.hypot(x1 - x0, y1 - y0); n = max(1, int(round(L / 2.4)))
    with detail(0):
        for k in range(n + 1):
            px, py = x0 + (x1 - x0) * k / n, y0 + (y1 - y0) * k / n
            box('wood_d', (px - 0.05, py - 0.05, -0.1), (px + 0.05, py + 0.05, h + 0.08))
        box('wood', (min(x0, x1) - 0.012, min(y0, y1) - 0.012, 0.08), (max(x0, x1) + 0.012, max(y0, y1) + 0.012, h))
        box('wood_d', (min(x0, x1) - 0.03, min(y0, y1) - 0.03, h), (max(x0, x1) + 0.03, max(y0, y1) + 0.03, h + 0.04))
    addcol((min(x0, x1) - 0.04, min(y0, y1) - 0.04, 0), (max(x0, x1) + 0.04, max(y0, y1) + 0.04, h))


def bench(x, y, r):
    with at(x, y, r):
        with detail(0):
            for k in range(4): box('wood', (-0.8, -0.5 + 0.11 * k, 0.42), (0.8, -0.41 + 0.11 * k, 0.45))
            for k in range(3): box('wood', (-0.8, -0.03, 0.55 + 0.11 * k), (0.8, 0, 0.64 + 0.11 * k))
            for sx in (-0.7, 0.66): box('metal_d', (sx, -0.5, 0), (sx + 0.04, 0, 0.42)); box('metal_d', (sx, -0.04, 0.42), (sx + 0.04, 0, 0.88))
        addcol((-0.8, -0.5, 0), (0.8, 0, 0.45))
        if not (LOD or SKIP):
            for sx in (-0.4, 0.4):
                p = xp((sx, -0.25, 0.45)); NAV.append('seat bench %.3f %.3f %.3f %.4f' % (p.x, p.z, -p.y, [math.pi, math.pi / 2, 0.0, -math.pi / 2][turn_now()]))


def playground(cx, cy):
    with detail(0):
        # sand under it, a timber edge
        box('sand', (cx - 6, cy - 5, 0.0), (cx + 6, cy + 5, 0.12))
        for (a0, b0, a1, b1) in ((cx - 6.1, cy - 5.1, cx + 6.1, cy - 5.0), (cx - 6.1, cy + 5.0, cx + 6.1, cy + 5.1), (cx - 6.1, cy - 5, cx - 6.0, cy + 5), (cx + 6.0, cy - 5, cx + 6.1, cy + 5)): box('wood', (a0, b0, 0), (a1, b1, 0.2))
        # the swings
        sx = cx - 3.2
        for sy in (cy - 1.9, cy + 1.9):
            for dx in (-0.9, 0.9): cyl('bin_b', (sx + dx, sy, 0.1), (sx, sy, 2.4), 0.04, 6, False)
        cyl('bin_b', (sx, cy - 1.9, 2.4), (sx, cy + 1.9, 2.4), 0.045, 6)
        for sy in (cy - 0.8, cy + 0.8):
            for dy in (-0.22, 0.22): cyl('metal_d', (sx, sy + dy, 2.4), (sx, sy + dy, 0.62), 0.008, 4, False)
            box('black', (sx - 0.1, sy - 0.24, 0.58), (sx + 0.1, sy + 0.24, 0.62))
        # the slide: a tower, a ladder, the chute
        tx, ty = cx + 2.6, cy + 1.6
        for (a, b) in ((-0.5, -0.5), (0.5, -0.5), (-0.5, 0.5), (0.5, 0.5)): box('wood', (tx + a - 0.05, ty + b - 0.05, 0.1), (tx + a + 0.05, ty + b + 0.05, 2.5))
        box('wood', (tx - 0.55, ty - 0.55, 1.4), (tx + 0.55, ty + 0.55, 1.46))
        hexa('bin_g', (tx - 0.75, ty - 0.75, 2.45), (1.5, 0, 0), (0, 0.75, 0.4), (0, 0, 0.04)); hexa('bin_g', (tx - 0.75, ty + 0.75, 2.45), (1.5, 0, 0), (0, -0.75, 0.4), (0, 0, 0.04))
        hexa('book_r', (tx - 0.3, ty - 0.55, 1.46), (0.6, 0, 0), (0, -2.6, -1.3), (0, 0, 0.04))
        for sxx in (-0.3, 0.27): hexa('book_r', (tx + sxx, ty - 0.55, 1.46), (0.03, 0, 0), (0, -2.6, -1.3), (0, 0, 0.2))
        for k in range(6): box('wood', (tx - 0.3, ty + 0.55, 0.3 + 0.2 * k), (tx + 0.3, ty + 0.6, 0.34 + 0.2 * k))
        # a springer and a seesaw
        cyl('metal_d', (cx + 2.5, cy - 2.8, 0.1), (cx + 2.5, cy - 2.8, 0.5), 0.06, 6); box('bin_g', (cx + 2.1, cy - 2.95, 0.5), (cx + 2.9, cy - 2.65, 0.62)); box('book_r', (cx + 2.2, cy - 2.83, 0.62), (cx + 2.26, cy - 2.77, 0.95))
        cyl('metal_d', (cx - 0.4, cy - 3.2, 0.1), (cx - 0.4, cy - 3.2, 0.55), 0.07, 6); hexa('book_b', (cx - 2.0, cy - 3.3, 0.3), (3.2, 0, 0.5), (0, 0.2, 0), (0, 0, 0.05))
    addcol((cx + 2.05, cy + 1.05, 0), (cx + 3.15, cy + 2.15, 2.5)); addcol((cx - 3.3, cy - 2.0, 2.2), (cx - 3.1, cy + 2.0, 2.5))
    rect_rec(M.NG, cx - 6.2, cy - 5.2, cx + 6.2, cy + 5.2)


NAV = []


def site():
    # ---- streets and pavements: cells between every edge of the paved rectangles
    PAVE = [(max(r[0] - 2, -50 if r[0] < -50 else -99), r[1] - 2, r[2] + 2, r[3] + 2) for r in STREETS[:4]] + [(22, 36, 24, 40.4)]
    A = STREETS + BAYS
    xs = sorted(set([v for r in A + PAVE for v in (r[0], r[2])])); ys = sorted(set([v for r in A + PAVE for v in (r[1], r[3])]))
    cls = {}
    for i in range(len(xs) - 1):
        for j in range(len(ys) - 1):
            cx, cy = 0.5 * (xs[i] + xs[i + 1]), 0.5 * (ys[j] + ys[j + 1])
            cls[(i, j)] = 'A' if in_any(cx, cy, A) else 'P' if in_any(cx, cy, PAVE) else None
    Z = {'A': ZA, 'P': ZP}; MAT = {'A': 'asph', 'P': 'paver'}
    for (i, j), c in cls.items():
        if not c: continue
        x0, x1, y0, y1 = xs[i], xs[i + 1], ys[j], ys[j + 1]
        with detail(2): opoly(MAT[c], [(x0, y0, Z[c]), (x1, y0, Z[c]), (x1, y1, Z[c]), (x0, y1, Z[c])], (0, 0, 1))
        rect_rec(M.PAD, x0, y0, x1, y1, Z[c], Z[c]); rect_rec(M.NG, x0 - 0.15, y0 - 0.15, x1 + 0.15, y1 + 0.15)
        for (di, dj, p, q, nn) in ((-1, 0, (x0, y0), (x0, y1), (-1, 0, 0)), (1, 0, (x1, y0), (x1, y1), (1, 0, 0)), (0, -1, (x0, y0), (x1, y0), (0, -1, 0)), (0, 1, (x0, y1), (x1, y1), (0, 1, 0))):
            o = cls.get((i + di, j + dj))
            if o == c: continue
            with detail(0):
                if c == 'P' and o == 'A':          # the kerb: a stone 15 cm wide along the pavement's edge
                    kx0, kx1 = (x0, x0 + 0.15) if di < 0 else (x1 - 0.15, x1) if di > 0 else (x0, x1)
                    ky0, ky1 = (y0, y0 + 0.15) if dj < 0 else (y1 - 0.15, y1) if dj > 0 else (y0, y1)
                    box('kerb', (kx0, ky0, ZA - 0.2), (kx1, ky1, ZP + 0.006))
                elif o is None:
                    opoly('kerb', [(p[0], p[1], -0.5), (q[0], q[1], -0.5), (q[0], q[1], Z[c]), (p[0], p[1], Z[c])], nn)
    # the car park's bay lines, the give-way dashes at the way in
    with detail(0):
        for (bx0, by0, bx1, by1) in BAYS:
            n = int(round((by1 - by0) / 2.6))
            for k in range(n + 1):
                yy = by0 + (by1 - by0) * k / n
                box('line', (bx0 + 0.15, yy - 0.05, ZA), (bx1 - 0.15, yy + 0.05, ZA + 0.006))
            if not LOD:
                for k in range(n):
                    p = ((bx0 + bx1) / 2, by0 + (by1 - by0) * (k + 0.5) / n)
                    M.TXT.append('bay %.3f %.3f %.3f %.4f 0' % (p[0], ZA, -p[1], math.pi / 2 if bx0 > 26 else -math.pi / 2))      # (x y z, the yaw a car stands at nose in, toward: place_package.h)
        for k in range(5): box('line', (-24.6, 30.3 + 1.15 * k, ZA), (-24.2, 30.9 + 1.15 * k, ZA + 0.006))
    # ---- the plots' share of the street: a dropped kerb at each drive; fences between and behind the plots
    for (px, py, r, d, mir, col) in PLOTS:
        drv = DRIVES[d]
        with at(px, py, r):
            for (dx, dw) in drv:
                xm = -dx if mir else dx
                with detail(0):
                    hexa('kerb', (xm - dw / 2, -2.02, ZA - 0.05), (dw, 0, 0), (0, -0.5, 0), (0, 0, 0.05 + 0.004))
                    opoly('kerb', [(xm - dw / 2, -2.52, ZA + 0.004), (xm + dw / 2, -2.52, ZA + 0.004), (xm + dw / 2, -1.98, ZP + 0.008), (xm - dw / 2, -1.98, ZP + 0.008)], (0, 0, 1))
                    for sx in (-1, 1): opoly('kerb', [(xm + sx * dw / 2, -2.52, ZA), (xm + sx * dw / 2, -1.98, ZA), (xm + sx * dw / 2, -1.98, ZP + 0.008)], (sx, 0, 0))
            with part('p'):
                fence(-9, 6.5, -9, 22); fence(-9, 22, 9, 22)
            rect_rec(M.MOW, -9, 0, 9, 22)             # the plot's lawn is mown: front garden and back, to its fences
        if not LOD: PLOT_LINES.append((d, 1 if mir else 0, col, r, px, 0.0, -py, 2 * (PLOTS.index((px, py, r, d, mir, col)) + 1) + (1 if r in (0, 1) else 0)))
    with part('p'):
        # the rows' open ends
        fence(-54, 28, -38.5, 28); fence(38.5, -44, 54, -44); fence(18, 44.5, 18, 60); fence(18, 60, 18, PARK_END); fence(18, PARK_END + 0.6, 37.2, PARK_END + 0.6); fence(-27, -60, -27, -44.5); fence(-20, 6, -20, 21.5)
    # ---- lamps
    for (x, y, r) in ((-31, 10, 3), (-31, -26, 3), (31, 10, 1), (31, -26, 1), (-14, 37, 0), (10, 37, 0), (-40, 37, 0), (-9, -37, 2), (9, -37, 2),
                      (-23, -8, 1), (23, -8, 3), (0, 29, 0), (23, 50, 3), (36, 44, 1), (17.2, 66, 1), (36, 61, 3), (17.2, 82, 1), (36, 77, 3)):
        with part('p'): street_lamp(x, y, r)
    # ---- the green: a playground, benches, a path across, bins
    with part('p'):
        rect_rec(M.MOW, GREEN[0], GREEN[1], GREEN[2], GREEN[3])          # the green is mown too
        playground(-9, -11)
        bench(-17, -20, 2); bench(-1, -20, 2); bench(-17, 1, 0); bench(8, -27, 2); bench(14, -3, 3)
        bench(46, -52, 3)                   # ... and one at the south-east corner, looking over the sea
        for (x, y) in ((2, -19), (20.5, -27)):
            with detail(0): cyl('bin_g', (x, y, 0), (x, y, 0.85), 0.24, 10); cyl('black', (x, y, 0.85), (x, y, 0.9), 0.26, 10)
            addcol((x - 0.24, y - 0.24, 0), (x + 0.24, y + 0.24, 0.9))
        with detail(0):                      # a notice board by the way in
            for dx in (-0.7, 0.7): box('wood_d', (-47 + dx - 0.05, 38.6, 0), (-47 + dx + 0.05, 38.7, 2.1))
            box('wood', (-47.8, 38.6, 1.0), (-46.2, 38.68, 2.0)); box('linen', (-47.6, 38.59, 1.15), (-47.0, 38.6, 1.85)); box('pic_b', (-46.9, 38.59, 1.3), (-46.4, 38.6, 1.8))
        addcol((-47.8, 38.55, 0), (-46.2, 38.75, 2.1))
    path(8.0, -28, 9.6, -4); path(8.0, -4, 21.9, -2.4); path(-22, -27.9, 8.0, -26.4)
    # ---- planting: trees on the green, along the streets and in the corners; hedges round the green
    for (x, y, h) in ((-18, -4, 8.5), (3, -2, 7.5), (16, -14, 9.0), (-2, -24, 6.5), (17, 0, 6.0), (-45, -52, 9.0), (-40, -47, 7.0), (44, -48, 8.0), (50, -56, 7.0),
                      (42, 42, 8.0), (48, 52, 9.0), (40, 56, 7.0), (-48, 33.5, 0), (15, -34.5, 0)):
        if h > 0 and not LOD: M.TXT.append('plant tree %.3f 0 %.3f %.1f out' % (x, -y, h))
    for (a0, b0, a1, b1) in ((-21.6, 4.2, 21.6, 5.0), (-21.9, -27.6, -21.2, -4), (36.2, 38.3, 37.0, 46.4), (36.2, 49.6, 37.0, PARK_END), ):
        if not LOD: M.TXT.append('planter %.3f %.3f %.3f %.3f 0 out hedge' % (a0, -b1, a1, -b0))
    # ---- the residents' ways (src/npc: World::add_site): round the pavements, across the green
    ring = [(-23, 29), (0, 29), (23, 29), (23, 0), (23, -29), (0, -29), (-23, -29), (-23, 0)]
    for k, (x, y) in enumerate(ring): NAV.append('node r%d %.3f %.3f %.3f' % (k, x, ZP, -y))
    for k in range(len(ring)): NAV.append('link r%d r%d' % (k, (k + 1) % len(ring)))
    for (nm, x, y) in (('g0', 8.8, -27.2), ('g1', 8.8, -3.2), ('g2', -15, -27.2), ('g3', 21.5, -3.2), ('w0', -40, 37), ('e0', 31, 37)):
        NAV.append('node %s %.3f %.3f %.3f' % (nm, x, ZP - 0.06, -y))
    for (a, b) in (('g0', 'r5'), ('g0', 'g1'), ('g0', 'g2'), ('g2', 'r6'), ('g1', 'g3'), ('g3', 'r3'), ('w0', 'r0'), ('e0', 'r2')): NAV.append('link %s %s' % (a, b))
    for (x, y, yaw) in ((-12, -19.5, 0.3), (-11, -18.6, 2.6), (-12.9, -18.4, -2.2), (5, -1, 1.0), (5.9, -0.2, -2.2), (4.6, 0.3, 2.9),
                        (39.0, 51.0, 1.2), (39.7, 52.0, -1.9), (38.2, 52.2, 2.4)):
        NAV.append('spot group %.3f %.3f %.3f %.4f' % (x, 0.02 if abs(x) < 22 else ZA, -y, yaw))
    for (x, y, yaw) in ((-16, -8, 1.57), (-3, -15, -1.57), (9, -12, 1.57), (-41, 37, 3.14), (44, -53, 1.57), (12, 29, 0.0), (-12, -29, 3.14), (31, 20, -1.57)):
        NAV.append('spot terrace %.3f %.3f %.3f %.4f' % (x, 0.02 if (abs(x) < 22 and abs(y) < 28) or abs(x) > 40 else ZP, -y, yaw))


def digits():
    seg = {'0': 'abcdef', '1': 'bc', '2': 'abged', '3': 'abgcd', '4': 'fgbc', '5': 'afgcd', '6': 'afgedc', '7': 'abc', '8': 'abcdefg', '9': 'abcdfg'}
    w, h, t = 0.05, 0.07, 0.014
    R = {'a': (-w, h - t, w, h), 'g': (-w, -t / 2, w, t / 2), 'd': (-w, -h, w, -h + t), 'f': (-w, 0, -w + t, h), 'b': (w - t, 0, w, h), 'e': (-w, -h, -w + t, 0), 'c': (w - t, -h, w, 0)}
    for dg, ss in seg.items():
        for s in ss:
            a0, b0, a1, b1 = R[s]
            M.G.setdefault('d' + dg, [])
            global SET
            box('X', (a0, -0.006, b0), (a1, 0, b1))
        M.G['d' + dg] = M.G.pop('s.X')


# ============================================================================== build and write
def write_mesh(path_, groups):
    with open(path_, 'w', newline='\n') as f:
        for g, v in groups:
            f.write('mesh %s %d\n' % (g, len(v) // 3))
            for p, n, uv in v:
                f.write('%.4f %.4f %.4f %.3f %.3f %.3f %.4f %.4f\n' % (p.x, p.z, -p.y, n.x, n.z, -n.y, uv[0], uv[1]))


def write_col(m, head):
    with open(os.path.join(OUT, m.name + '.col'), 'w', newline='\n') as f:
        f.write('# %s\n' % head)
        for lo, hi in m.COL: f.write('box %.3f %.3f %.3f %.3f %.3f %.3f\n' % (lo[0], lo[2], -hi[1], hi[0], hi[2], -lo[1]))
        for p in m.L: f.write('light %.3f %.3f %.3f\n' % (p[0], p[2], -p[1]))
        for p in m.LIN: f.write('lightin %.3f %.3f %.3f %.2f\n' % (p[0], p[2], -p[1], p[3]))
        for (a0, b0, a1, b1, top) in m.SH: f.write('shelter %.3f %.3f %.3f %.3f %.3f 1.5\n' % (a0, -b1, a1, -b0, top))      # (1.5: metres of paving round it kept clear of snow)
        for (a0, b0, a1, b1) in m.NG: f.write('nograss %.3f %.3f %.3f %.3f\n' % (a0, -b1, a1, -b0))
        for (a0, b0, a1, b1) in m.MOW: f.write('mown %.3f %.3f %.3f %.3f\n' % (a0, -b1, a1, -b0))
        for (a0, b0, a1, b1, h0, h1) in m.PAD: f.write('pad %.3f %.3f %.3f %.3f %.3f %.3f\n' % (a0, -b1, a1, -b0, h0, h1))
        for t in m.TXT:
            if t and not t.startswith('number '): f.write(t + '\n')      # (the numbers' figures are in the street's model: below)


def tris_of(m, pre): return sum(len(v) for g, v in m.G.items() if g.startswith(pre + '.')) // 3


MODELS = []
DRIVES = {}
report = []
for d, fn in DESIGNS.items():
    M = Model('house_' + d)
    for LOD in (0, 1, 2):
        WINN[0] = 0; RNG.seed(11)
        fn()
    LOD = 0
    DRIVES[d] = [(float(t.split()[1]), float(t.split()[4])) for t in M.TXT if t and t.startswith('drive ')]
    M.TXT = [t for t in M.TXT if t and not t.startswith('drive ')]
    write_mesh(os.path.join(OUT, M.name + '.mesh'), [(g, v) for g, v in M.G.items() if not g.startswith('i.')])
    write_mesh(os.path.join(OUT, M.name + '_in.mesh'), [(g, v) for g, v in M.G.items() if g.startswith('i.')])
    with open(os.path.join(OUT, M.name + '.doors'), 'w', newline='\n') as f:
        f.write('# house_%s: its doors (tools/residential/make_shoreside.py put_door; the format: src/engine/vk_engine/doors.cpp).\n' % d)
        f.write('# door <design> <s swing|l slide|r roll> <flags> <hinge x y z, the model\'s own frame, z up> <yaw deg> <width> <height> <travel> <seconds> <shuts itself after s> <paint> <frame 0|1>\n')
        for t in M.DOORS: f.write(t + '\n')
    write_col(M, 'house_%s: one plot in its own frame (x along the street, y up, z toward the street) - colliders, lamps, roofs, grass-free rectangles, pads, pots, the parking spot (`park`), beds, the walk of the test' % d)
    report.append('house_%s: shell %d, rooms %d, props %d, simplified %d, far %d triangles; %d colliders, %d room lamps' % (d, tris_of(M, 's'), tris_of(M, 'i'), tris_of(M, 'p'), tris_of(M, 'l1'), tris_of(M, 'l2'), len(M.COL), len(M.LIN)))
    MODELS.append(M)

M = Model('street')
for LOD in (2, 0):
    NAV = []
    site()
LOD = 0
STREET = M

# THE HOUSE NUMBERS (they were placed by the game from digits.mesh; now they are the street model's): each figure
# where its plot's plate is, facing the street. Game space from here on (x east, y up, z south).
M = Model('digits')
digits()
def game_tris(v): return [((p.x, p.z, -p.y), (n.x, n.z, -n.y), (uv[0], uv[1])) for p, n, uv in v]
def turned(v, t):
    t &= 3
    return (v[2], v[1], -v[0]) if t == 1 else (-v[0], v[1], -v[2]) if t == 2 else (-v[2], v[1], v[0]) if t == 3 else v
def to_site(pl, v):          # (engine/place_plots.h to_site: mirrored, turned, moved)
    (d, mir, col, r, x, y, z, num) = pl
    w = turned((-v[0] if mir else v[0], v[1], v[2]), r)
    return (x + w[0], y + w[1], z + w[2])
NUMBER = []
for pl in PLOT_LINES:
    (d, mir, col, r, x, y, z, num) = pl
    for t in [t for hm in MODELS if hm.name == 'house_' + d for t in hm.TXT if t and t.startswith('number ')]:
        w = t.split()
        at = to_site(pl, (float(w[1]), float(w[2]), float(w[3])))
        turns = (r + (-int(w[4]) if mir else int(w[4])) + 8) & 3
        right = turned((1.0, 0.0, 0.0), turns)
        s = str(num)
        for k, ch in enumerate(s):
            off = (k - 0.5 * (len(s) - 1)) * 0.105
            for (p, n, uv) in game_tris(M.G['d' + ch]):
                q = turned(p, turns)
                NUMBER.append(((at[0] + right[0] * off + q[0], at[1] + right[1] * off + q[1], at[2] + right[2] * off + q[2]), turned(n, turns), uv))
M = STREET

# WHAT STANDS ALONG THE STREET, IN 32 m CELLS (the game cut them when it read the model; the cells are the world's:
# the quarter stands at BASE - assets/world/home.places `shoreside` at), each cell a group of its own with its distance.
BASE = (1916.0, 48.5, 2715.0)
def cells(v, name):
    by = {}
    for i in range(0, len(v), 3):
        cx = (v[i][0][0] + v[i + 1][0][0] + v[i + 2][0][0]) / 3.0 + BASE[0]; cz = (v[i][0][2] + v[i + 1][0][2] + v[i + 2][0][2]) / 3.0 + BASE[2]
        by.setdefault((math.floor(cx / 32.0), math.floor(cz / 32.0)), []).extend(v[i:i + 3])
    return [(name, by[k]) for k in sorted(by)]
street_groups = []
for g, v in M.G.items():
    if g == 'p.lamp': street_groups.append(('lamp.lamp', game_tris(v)))
    elif g.startswith('p.'): street_groups += cells(game_tris(v), g + '@110')
    else: street_groups.append((g, game_tris(v)))
street_groups += cells(NUMBER, 'p.number@38')
with open(os.path.join(OUT, 'street.mesh'), 'w', newline='\n') as f:
    for g, v in street_groups:
        f.write('mesh %s %d\n' % (g, len(v) // 3))
        for p, n, uv in v: f.write('%.4f %.4f %.4f %.3f %.3f %.3f %.4f %.4f\n' % (p[0], p[1], p[2], n[0], n[1], n[2], uv[0], uv[1]))
write_col(M, 'street: the quarter in its own frame (x east, y up, z south; origin at its middle on the terrace) - colliders, lamps, grass-free rectangles, mown lawns, pads, planting, the car park\'s bays (bay x y z yaw toward)')
with open(os.path.join(OUT, 'shoreside.nav'), 'w', newline='\n') as f:
    f.write('# shoreside: where its residents stand, sit and walk - game space (x east, y up, z south), from the quarter\'s origin\n')
    for t in NAV: f.write(t + '\n')
report.append('street: %d, props %d in %d cells, far %d triangles; %d colliders, %d lamps, %d plots, %d triangles of house numbers' % (tris_of(M, 's'), tris_of(M, 'p'), sum(1 for g, v in street_groups if g.startswith('p.')), tris_of(M, 'l2'), len(M.COL), len(M.L), len(PLOTS), len(NUMBER) // 3))
MODELS.append(M)

# THE MANIFEST (engine/place_package.h): what is drawn at which distance, the materials, the colour sets, the plots.
PKG = '''# SHORESIDE, THE RESIDENTIAL QUARTER between the south highway and the coast - a place package (engine/place_package.h,
# format 2; a working copy: no checksums). WRITTEN BY tools/residential/make_shoreside.py: change the table PKG there.
# Its ground is assets/world/home.places `shoreside` (the beach's sand is tied to its terrace there); its road down
# from the south highway is the road network's (engine/highway.cpp). Nothing in the loader names it.
vibe-place 2
id shoreside
version 1
col street.col
nav shoreside.nav

# THE STREET: streets, pavements, the car park, fences, the playground, the house numbers - read from 3.2 km with the
# designs; its paving is fitted at the road join by the gate.
stream main street.mesh read 3200 free 3800 joins

# FIVE DESIGNS, each one plot of 18 x 22 m in its own frame: the model (sets s shell, p props, l1 plain walls, l2 a
# box under its roof), its rooms (set i, a file of their own), its sidecar, its doors.
%(designs)s
# What is drawn of ONE house, by the distance to its plot: the shell within 75 m, its bins / mailbox / patio within
# 110 m, its rooms within 28 m of its roofs (their files read within 170 m of the quarter); plain walls with window
# quads to 380 m; the box beyond.
plots read 3200 free 3800 shell s 75 88 props p 110 128 plain l1 380 430 box l2 rooms 28 36 170 260

# Within 470 m of the quarter: the street, what stands along it, the houses each at its own level, the parked cars.
# Beyond 520 m all of it is ONE far model: the houses' boxes merged by colour and the streets' two sheets.
level near in 470 out 520 draw main:s,p,lamp plots cars
level far                 draw main:l2,lamp merged

# Parked cars: in half the car park's bays (toward 0) and on three drives in four (a design's `park`: toward 1), each
# drawn within 70 m. (The bays the beach's guests use stay free: behaviour, places/residential.cpp.)
parked take 0.47 0.745 with main within 70 82
# The rooms' ceiling lamps, each fading out between 50 and 75 m.
roomlights 50 75

# WHERE EVERY PLOT STANDS: plot <design> <mirrored> <colours> <quarter turns> <x> <y> <z> <house number>
%(plots)s
# THE FOUR COLOUR SETS: what a house's own colour is of each material that differs (the roofs: clay tiles - slot 13 -
# or slate: the concrete's grain, dark blue-grey).
colour 0 brick  37 1.05 1.00 0.97
colour 1 brick  37 1.42 1.24 0.98
colour 2 brick  37 0.74 0.68 0.66
colour 3 brick  37 1.22 1.02 0.92
colour 0 render 48 0.86 0.83 0.74
colour 1 render 48 0.90 0.90 0.87
colour 2 render 48 0.70 0.74 0.76
colour 3 render 48 0.84 0.74 0.58
colour 0 clad   40 0.84 0.84 0.80
colour 1 clad   40 0.50 0.58 0.48
colour 2 clad   40 0.30 0.36 0.44
colour 3 clad   40 0.82 0.74 0.58
colour 0 roof   24 0.36 0.37 0.41
colour 1 roof   13 0.95 0.62 0.48
colour 2 roof   24 0.25 0.26 0.29
colour 3 roof   13 0.62 0.44 0.36
colour 0 door   -1 0.07 0.13 0.24
colour 1 door   -1 0.42 0.06 0.05
colour 2 door   -1 0.08 0.22 0.13
colour 3 door   -1 0.05 0.05 0.055
colour 0 gdoor  40 0.86 0.86 0.83
colour 1 gdoor  40 0.84 0.82 0.76
colour 2 gdoor  40 0.34 0.38 0.44
colour 3 gdoor  40 0.72 0.64 0.52

# MATERIALS. Slots: 13 roof tiles, 24 concrete, 26 oak, 29 fabric, 37 brick, 38 asphalt, 39 checker tile, 40 ribbed
# cladding, 41 pavers, 42 subway tile, 48 plaster, 49 ceiling tile, 50 leather, 51 painted metal, 52 veneer;
# -1 painted, -2 bare steel, -3 glass, -4 chrome.
# the street
material asph       38 0.80 0.80 0.82 tile 3.0
material paver      41 0.96 0.94 0.90 tile 1.8
material kerb       24 0.92 0.92 0.90 tile 2.0
material line       -1 0.78 0.78 0.74
material conc       24 0.90 0.90 0.88 tile 2.5
material conc_p     24 1.02 1.00 0.96 tile 1.5
material sand       24 1.60 1.36 0.96 tile 1.2
# the shell
material brick      37 1.05 1.00 0.97 tile 1.6
material clad       40 0.84 0.84 0.80 tile 1.4
material render     48 0.86 0.83 0.74 tile 2.0
material roof       13 0.62 0.60 0.60 tile 1.6
material roof_flat  -1 0.16 0.16 0.17
material ridge      -1 0.20 0.19 0.19
material fascia     -1 0.86 0.86 0.83
material fascia_d   -1 0.10 0.105 0.11
material soffit     -1 0.80 0.80 0.77
material gutter     -1 0.12 0.125 0.13
material sill       24 1.05 1.04 1.00 tile 1.5
material trim       -1 0.88 0.88 0.85
material frame      -1 0.90 0.90 0.87
material frame_d    -1 0.09 0.095 0.10
material door       -1 0.07 0.13 0.24
material door_in    -1 0.86 0.85 0.81 own 0.05 0.05 0.045
material gdoor      40 0.86 0.86 0.83 tile 0.9
material glass      -3 0.055 0.085 0.095
material glass_f    -3 0.10 0.13 0.14
# (the plain and far levels' windows: dark by day; which of the four groups a house lights at night, and in which
#  tone, is picked per plot - 2.2: a lit window's strength)
material win_a      -1 0.050 0.070 0.090 night windows 0 2.2
material win_b      -1 0.045 0.065 0.085 night windows 1 2.2
material win_c      -1 0.052 0.068 0.088 night windows 2 2.2
material win_d      -1 0.046 0.070 0.086 night windows 3 2.2
material wood       26 0.92 0.82 0.66 tile 1.2
material wood_d     26 0.50 0.38 0.27 tile 1.2
material metal_d    51 0.13 0.135 0.14
material chrome     -4 0.70 0.71 0.73
material black      -1 0.022 0.022 0.024
material lamp       -1 1.0 0.93 0.78 glow 3.4 3.0 2.3
# (a street lamp's head: by day a pale lens - half the strength every other lamp's glass has -, at night four times it)
material lamp.lamp  -1 1.0 0.93 0.78 glow 3.4 3.0 2.3 night lamp 0.5 4
material lamp_in    -1 1.0 0.95 0.84 glow 2.6 2.4 2.0 day
material pot        -1 0.42 0.20 0.12
material soil       -1 0.050 0.038 0.028
material plant      -1 0.13 0.34 0.09 own 0.004 0.010 0.003
material bin_g      -1 0.07 0.20 0.10
material bin_b      -1 0.06 0.11 0.26
# the rooms (walls, ceilings and floors carry a little light of their own: a room's surfaces are never as dark as the
# sky's share of light through its windows makes them; at night the shell's walls and ceilings show through the glass
# as the rooms' lamps would light them - a tenth of it where nobody is home)
material wall_in    48 0.80 0.78 0.73 tile 2.0 own 0.17 0.165 0.15 night room 0.95 0.66 0.32
material ceil       -1 0.86 0.86 0.84 own 0.26 0.25 0.23 night room 0.95 0.66 0.32
material floor_wood 26 0.98 0.90 0.78 tile 1.8 own 0.06 0.05 0.035
material floor_tile 39 0.86 0.86 0.84 tile 1.2 own 0.06 0.06 0.058
material carpet     29 0.52 0.50 0.46 tile 0.5 own 0.045 0.043 0.04
material tile_w     42 1.02 1.02 1.02 tile 1.2 own 0.10 0.10 0.10
material kit        -1 0.80 0.82 0.80 own 0.04 0.04 0.04
material worktop    -1 0.10 0.10 0.105
material white      -1 0.84 0.84 0.82 own 0.04 0.04 0.04
material veneer     52 0.95 0.90 0.82 tile 0.8 own 0.03 0.027 0.022
material fab_a      29 0.26 0.36 0.46 tile 0.45 own 0.012 0.016 0.02
material fab_b      29 0.50 0.20 0.14 tile 0.45 own 0.02 0.01 0.007
material fab_c      29 0.50 0.47 0.38 tile 0.45 own 0.02 0.019 0.015
material linen      29 0.90 0.88 0.82 tile 0.6 own 0.04 0.04 0.036
material curtain    29 0.74 0.70 0.60 tile 0.6 own 0.05 0.047 0.04
material rug_a      29 0.56 0.24 0.18 tile 0.7 own 0.02 0.01 0.008
material rug_b      29 0.24 0.34 0.40 tile 0.7 own 0.01 0.014 0.016
material screen     -1 0.012 0.012 0.014
material book_r     -1 0.50 0.06 0.05
material book_b     -1 0.06 0.12 0.40
material book_g     -1 0.10 0.30 0.14
material mirror     -4 0.80 0.82 0.84
material porcelain  -1 0.90 0.90 0.89 own 0.04 0.04 0.04
material bathwater  -1 0.30 0.50 0.58
material pic_a      -1 0.60 0.42 0.22 own 0.05 0.035 0.02
material pic_b      -1 0.22 0.42 0.52 own 0.02 0.035 0.045
material number     -1 0.92 0.92 0.90 own 0.10 0.10 0.09
'''
with open(os.path.join(OUT, 'place.pkg'), 'w', newline='\n') as f:
    f.write(PKG % {
        'designs': ''.join('design %s model house_%s.mesh col house_%s.col rooms house_%s_in.mesh doors house_%s.doors\n' % (d, d, d, d, d) for d in DESIGNS),
        'plots': ''.join('plot %s %d %d %d %.3f %.3f %.3f %d\n' % pl for pl in PLOT_LINES)})

# the .blend, to look at: every model beside the next, the quarter with its plots as boxes
col = bpy.data.collections.new('shoreside'); bpy.context.scene.collection.children.link(col)
for k, m in enumerate(MODELS):
    for g, v in m.G.items():
        if g.startswith('l1.') or g.startswith('l2.'): continue
        me = bpy.data.meshes.new(m.name + '_' + g)
        me.from_pydata([tuple(p) for p, _, _ in v], [], [(i, i + 1, i + 2) for i in range(0, len(v), 3)])
        me.update()
        ob = bpy.data.objects.new(m.name + '_' + g, me)
        ob.location = (0 if m.name == 'street' else 130 + 24 * k, 0, 0)
        col.objects.link(ob)
bpy.ops.wm.save_as_mainfile(filepath=os.path.join(OUT, 'shoreside.blend'))
for r in report: print('SHORESIDE', r)
