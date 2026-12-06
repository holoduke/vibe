# Helpers of the beach's models (2026-12-06). Not run by itself: exec'd by tools/beach/make_beach.py.
# Blender space: X east (toward the sea), Y north, Z up; the origin is the foot of the stairway, the
# top of the sand (engine/beach.h kOrigin). Game space: x = X, y = Z, z = -Y (as every model here).
#
# Everything is plain triangles with normals and uv IN METRES (the game divides by a material's
# tile): G[group] = [(p, n, uv), ...]. A group is `<zone>.<material>`; a zone `d<metres>_<name>` is
# fine detail, drawn within that distance only (places/beach.cpp, as rocket.cpp dress()).
# A place is set with `at(x, y, z, turn)`: what is made inside is turned about Z and moved there -
# also its colliders, nav nodes, seats and lamps (BOX, NODE, SEAT, SPOT, LIGHT).
import bpy, math, os, random
from mathutils import Vector, Matrix

TAU = 2.0 * math.pi
G = {}
ZONE = ['misc']
XF = [Matrix.Identity(4)]
BOXES, LIGHTS, SHELTERS, PLANTS = [], [], [], []
DECKS = []
NODES, LINKS, SEATS, SPOTS = {}, [], [], []


class at:
    """with at(x, y, z, turn_degrees): ... - a local frame."""
    def __init__(self, x=0.0, y=0.0, z=0.0, turn=0.0):
        self.m = Matrix.Translation((x, y, z)) @ Matrix.Rotation(math.radians(turn), 4, 'Z')
    def __enter__(self): XF.append(XF[-1] @ self.m)
    def __exit__(self, *a): XF.pop()


class zone:
    def __init__(self, name): self.n = name
    def __enter__(self): ZONE.append(self.n)
    def __exit__(self, *a): ZONE.pop()


def W(p): return XF[-1] @ Vector(p)
def Wn(n): return (XF[-1].to_3x3() @ Vector(n)).normalized()


def planar_uv(p, n):
    if abs(n.z) > 0.95: t, b = Vector((1, 0, 0)), Vector((0, 1, 0))
    else:
        t = Vector((0, 0, 1)).cross(n).normalized()
        b = n.cross(t).normalized()
    return (p.dot(t), -p.dot(b))


def tri(g, a, b, c, n=None, uv=None, along=None):
    """along: the direction (local) the texture's u runs in - the grain of a plank."""
    a, b, c = Vector(a), Vector(b), Vector(c)
    fn = (b - a).cross(c - a)
    if fn.length < 1e-12: return
    fn.normalize()
    N = [fn, fn, fn] if n is None else [Vector(x).normalized() for x in n]
    if uv is None:
        if along is not None:
            u = Vector(along).normalized()
            v = fn.cross(u)
            if v.length < 1e-4: uv = [planar_uv(p, fn) for p in (a, b, c)]
            else:
                v.normalize()
                uv = [(p.dot(u), p.dot(v)) for p in (a, b, c)]
        else: uv = [planar_uv(p, fn) for p in (a, b, c)]
    G.setdefault(ZONE[-1] + '.' + g, []).extend([(W(a), Wn(N[0]), uv[0]), (W(b), Wn(N[1]), uv[1]), (W(c), Wn(N[2]), uv[2])])


def quad(g, a, b, c, d, along=None, n=None):
    if n is None: tri(g, a, b, c, along=along); tri(g, a, c, d, along=along)
    else: tri(g, a, b, c, (n[0], n[1], n[2]), along=along); tri(g, a, c, d, (n[0], n[2], n[3]), along=along)
def quad2(g, a, b, c, d, along=None): quad(g, a, b, c, d, along); quad(g, d, c, b, a, along)


def _long_axis(lo, hi):
    d = [abs(hi[i] - lo[i]) for i in range(3)]
    k = d.index(max(d))
    return tuple(1.0 if i == k else 0.0 for i in range(3))


def box(g, lo, hi, along=None):
    x0, y0, z0 = [min(a, b) for a, b in zip(lo, hi)]; x1, y1, z1 = [max(a, b) for a, b in zip(lo, hi)]
    al = along or _long_axis(lo, hi)
    quad(g, (x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1), al); quad(g, (x0, y1, z0), (x1, y1, z0), (x1, y0, z0), (x0, y0, z0), al)
    quad(g, (x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1), al); quad(g, (x1, y1, z0), (x0, y1, z0), (x0, y1, z1), (x1, y1, z1), al)
    quad(g, (x1, y0, z0), (x1, y1, z0), (x1, y1, z1), (x1, y0, z1), al); quad(g, (x0, y1, z0), (x0, y0, z0), (x0, y0, z1), (x0, y1, z1), al)


SOFT_R = 0.0061          # cbox: an edge break up to this is modelled along the long edges only
SLAT_R = 0.0041          # ... and up to this not at all (shaded)


def cbox(g, lo, hi, r=0.012, along=None):
    """A box with its edges broken (one chamfer, shaded round): what a sawn, sanded or moulded thing has."""
    x0, y0, z0 = [min(a, b) for a, b in zip(lo, hi)]; x1, y1, z1 = [max(a, b) for a, b in zip(lo, hi)]
    r = min(r, 0.3 * min(x1 - x0, y1 - y0, z1 - z0))
    if r < 0.0015: return box(g, lo, hi, along)
    al = along or _long_axis(lo, hi)
    c = Vector(((x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2)); h = Vector(((x1 - x0) / 2, (y1 - y0) / 2, (z1 - z0) / 2))
    if r <= SOFT_R:
        # A break of 6 mm or less (planks, slats, small trim: two thirds of the model's boxes) is modelled
        # only along the box's LONG edges - an eight-sided bar with flat ends, 28 triangles for 44. The four
        # long breaks and all the normals are the chamfered box's; what goes are the breaks round the two
        # small end faces and the eight corner triangles (sizes round, 2026-12-06: the model was 357 000
        # triangles / 62 MB of text). A break of SLAT_R or less (the sunbeds' slats) is not modelled at all:
        # the six faces with the chamfered box's corner normals, 12 triangles.
        if r <= SLAT_R:
            for ax in range(3):
                u, v = (ax + 1) % 3, (ax + 2) % 3
                for s in (-1, 1):
                    q, nn = [], []
                    for (su, sv) in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
                        t = [0, 0, 0]; t[ax] = s; t[u] = su; t[v] = sv
                        q.append(c + Vector((t[0] * h.x, t[1] * h.y, t[2] * h.z)))
                        nv = [t[0] * 0.35, t[1] * 0.35, t[2] * 0.35]; nv[ax] = s
                        nn.append(Vector(nv))
                    if (q[1] - q[0]).cross(q[2] - q[0]).dot(q[0] - c) < 0: q.reverse(); nn.reverse()
                    quad(g, *q, along=al, n=nn)
            return
        L = max(range(3), key=lambda i: h[i])           # the long axis
        u, v = (L + 1) % 3, (L + 2) % 3
        def PR(su, sv, sl, ax):      # the ring's corner (su, sv) on the side face of axis ax, at the end sl
            p = [0.0, 0.0, 0.0]
            p[u] = su * (h[u] - r); p[v] = sv * (h[v] - r); p[ax] = (su if ax == u else sv) * h[ax]; p[L] = sl * h[L]
            return c + Vector(p)
        def NR(su, sv, sl, ax):
            n = [0.0, 0.0, 0.0]
            n[u] = su * 0.35; n[v] = sv * 0.35; n[L] = sl * 0.35; n[ax] = (su if ax == u else sv)
            return Vector(n)
        def put(q, nn):
            q = list(q); nn = list(nn)
            cen = sum(q, Vector((0, 0, 0))) / len(q)
            if (q[1] - q[0]).cross(q[2] - q[0]).dot(cen - c) < 0: q.reverse(); nn.reverse()
            quad(g, *q, along=al, n=nn)
        for ax, o in ((u, v), (v, u)):                  # the four sides
            for s in (-1, 1):
                def cs(so, sl): return (s, so, sl) if ax == u else (so, s, sl)
                k = [cs(-1, -1), cs(1, -1), cs(1, 1), cs(-1, 1)]
                put([PR(*x, ax) for x in k], [NR(*x, ax) for x in k])
        for su in (-1, 1):                              # the four long breaks
            for sv in (-1, 1):
                put([PR(su, sv, -1, u), PR(su, sv, 1, u), PR(su, sv, 1, v), PR(su, sv, -1, v)],
                    [NR(su, sv, -1, u), NR(su, sv, 1, u), NR(su, sv, 1, v), NR(su, sv, -1, v)])
        for sl in (-1, 1):                              # the two ends: eight-sided, flat
            ring = []
            for (su, sv, ax) in ((1, -1, u), (1, 1, u), (1, 1, v), (-1, 1, v), (-1, 1, u), (-1, -1, u), (-1, -1, v), (1, -1, v)):
                ring.append(PR(su, sv, sl, ax))
            nl = [0.0, 0.0, 0.0]; nl[L] = sl; nl = Vector(nl)
            for i in range(1, 7):
                a3, b3, c3 = ring[0], ring[i], ring[i + 1]
                if (b3 - a3).cross(c3 - a3).dot(nl) < 0: b3, c3 = c3, b3
                tri(g, a3, b3, c3, (nl, nl, nl), along=al)
        return
    def P(sx, sy, sz, ax):      # the corner (sx, sy, sz), on the face of axis ax
        v = [sx * (h.x - r), sy * (h.y - r), sz * (h.z - r)]
        v[ax] = (sx, sy, sz)[ax] * h[ax]
        return c + Vector(v)
    def Nn(sx, sy, sz, ax):
        v = [sx * 0.35, sy * 0.35, sz * 0.35]; v[ax] = (sx, sy, sz)[ax]
        return Vector(v)
    def emit(q, nn):          # (wound so that it looks out of the box)
        q = [Vector(p) for p in q]; nn = list(nn)
        cen = sum(q, Vector((0, 0, 0))) / len(q)
        if (q[1] - q[0]).cross(q[2] - q[0]).dot(cen - c) < 0: q.reverse(); nn.reverse()
        if len(q) == 4: quad(g, *q, along=al, n=nn)
        else: tri(g, *q, nn, along=al)
    S = (-1, 1)
    for ax in range(3):
        u, v = (ax + 1) % 3, (ax + 2) % 3
        for s in S:
            def mk(su, sv):
                t = [0, 0, 0]; t[ax] = s; t[u] = su; t[v] = sv
                return t
            cs = [mk(-1, -1), mk(1, -1), mk(1, 1), mk(-1, 1)]
            emit([P(*q, ax) for q in cs], [Nn(*q, ax) for q in cs])
    for ax in range(3):         # the edges that run along `ax`
        u, v = (ax + 1) % 3, (ax + 2) % 3
        for su in S:
            for sv in S:
                def mk(sa):
                    t = [0, 0, 0]; t[ax] = sa; t[u] = su; t[v] = sv
                    return t
                a0, a1 = mk(-1), mk(1)
                q = [P(*a0, u), P(*a1, u), P(*a1, v), P(*a0, v)]
                nn = [Nn(*a0, u), Nn(*a1, u), Nn(*a1, v), Nn(*a0, v)]
                emit(q, nn)
    for sx in S:
        for sy in S:
            for sz in S:
                q = [P(sx, sy, sz, 0), P(sx, sy, sz, 1), P(sx, sy, sz, 2)]
                nn = [Nn(sx, sy, sz, 0), Nn(sx, sy, sz, 1), Nn(sx, sy, sz, 2)]
                emit(q, nn)


def _frame(ax):
    u = ax.cross(Vector((0, 0, 1)))
    if u.length < 1e-4: u = ax.cross(Vector((1, 0, 0)))
    u.normalize()
    return u, ax.cross(u).normalized()


def beam(g, p0, p1, w, h, r=0.008):
    """A sawn timber from p0 to p1: w wide (level), h deep. Its grain runs along it."""
    p0, p1 = Vector(p0), Vector(p1)
    ax = (p1 - p0); L = ax.length; ax.normalize()
    u, v = _frame(ax)
    if abs(v.z) < abs(u.z): u, v = v, -u          # (v: the deep side, nearest to up)
    if v.z < 0: u, v = -u, -v
    if u.cross(v).dot(ax) < 0: u = -u
    M = Matrix(((u.x, v.x, ax.x, p0.x), (u.y, v.y, ax.y, p0.y), (u.z, v.z, ax.z, p0.z), (0, 0, 0, 1)))
    XF.append(XF[-1] @ M)
    cbox(g, (-w / 2, -h / 2, 0.0), (w / 2, h / 2, L), r, along=(0, 0, 1))
    XF.pop()


def tube(g, p0, p1, r0, r1=None, seg=12, caps=True, along_len=True):
    """A round bar or a cone's frustum from p0 (radius r0) to p1 (radius r1)."""
    if r1 is None: r1 = r0
    p0, p1 = Vector(p0), Vector(p1)
    ax = (p1 - p0); L = ax.length
    if L < 1e-6: return
    ax.normalize()
    u, v = _frame(ax)
    sl = (r0 - r1) / L
    ring = [(u * math.cos(TAU * i / seg) + v * math.sin(TAU * i / seg)) for i in range(seg + 1)]
    for i in range(seg):
        a, b = ring[i], ring[i + 1]
        na, nb = (a + ax * sl), (b + ax * sl)
        ua, ub = r0 * TAU * i / seg, r0 * TAU * (i + 1) / seg
        tri(g, p0 + a * r0, p0 + b * r0, p1 + b * r1, (na, nb, nb), uv=[(0, ua), (0, ub), (L, ub)])
        tri(g, p0 + a * r0, p1 + b * r1, p1 + a * r1, (na, nb, na), uv=[(0, ua), (L, ub), (L, ua)])
        if caps:
            if r0 > 1e-4: tri(g, p0, p0 + b * r0, p0 + a * r0, (-ax, -ax, -ax))
            if r1 > 1e-4: tri(g, p1, p1 + a * r1, p1 + b * r1, (ax, ax, ax))


def lathe(g, c, prof, seg=10, cap0=True, cap1=True):
    """A turned shape about the vertical through c: prof = [(radius, height), ...] from the bottom up."""
    c = Vector(c)
    for k in range(len(prof) - 1):
        (r0, z0), (r1, z1) = prof[k], prof[k + 1]
        dz, dr = z1 - z0, r1 - r0
        for i in range(seg):
            a0, a1 = TAU * i / seg, TAU * (i + 1) / seg
            d0, d1 = Vector((math.cos(a0), math.sin(a0), 0)), Vector((math.cos(a1), math.sin(a1), 0))
            n0, n1 = (d0 * dz - Vector((0, 0, dr))), (d1 * dz - Vector((0, 0, dr)))
            if n0.length < 1e-6: n0 = n1 = Vector((0, 0, -1 if dr > 0 else 1))
            p00, p01, p10, p11 = c + d0 * r0 + Vector((0, 0, z0)), c + d1 * r0 + Vector((0, 0, z0)), c + d0 * r1 + Vector((0, 0, z1)), c + d1 * r1 + Vector((0, 0, z1))
            tri(g, p00, p01, p11, (n0, n1, n1)); tri(g, p00, p11, p10, (n0, n1, n0))
    for cap, (r, z), s in ((cap0, prof[0], -1), (cap1, prof[-1], 1)):
        if not cap or r < 1e-4: continue
        for i in range(seg):
            a0, a1 = TAU * i / seg, TAU * (i + 1) / seg
            p0 = c + Vector((math.cos(a0) * r, math.sin(a0) * r, z)); p1 = c + Vector((math.cos(a1) * r, math.sin(a1) * r, z))
            if s > 0: tri(g, c + Vector((0, 0, z)), p0, p1)
            else: tri(g, c + Vector((0, 0, z)), p1, p0)


def ball(g, c, r, seg=10, rings=6, sz=1.0):
    prof = [(r * math.sin(math.pi * k / rings), -r * sz * math.cos(math.pi * k / rings)) for k in range(rings + 1)]
    lathe(g, c, prof, seg, False, False)


def blob(g, c, rx, ry, rz, seed, seg=12, rings=7, rough=0.22, bottom=-0.45):
    """A boulder / a heap: a ball pushed about by a few lumps, cut off below `bottom` (of rz)."""
    rnd = random.Random(seed)
    lumps = [(Vector((rnd.uniform(-1, 1), rnd.uniform(-1, 1), rnd.uniform(-0.6, 1))).normalized(), rnd.uniform(-rough, rough), rnd.uniform(1.5, 4.0)) for _ in range(9)]
    c = Vector(c)
    def P(i, k):
        th = math.pi * k / rings; ph = TAU * i / seg
        d = Vector((math.sin(th) * math.cos(ph), math.sin(th) * math.sin(ph), math.cos(th)))
        s = 1.0
        for (ld, la, lp) in lumps: s += la * max(0.0, d.dot(ld)) ** lp
        p = Vector((d.x * rx * s, d.y * ry * s, max(d.z * rz * s, bottom * rz)))
        return c + p
    pts = [[P(i, k) for i in range(seg)] for k in range(rings + 1)]
    def Nm(i, k):
        i %= seg
        a = pts[k][(i + 1) % seg] - pts[k][(i - 1) % seg]
        b = pts[min(k + 1, rings)][i] - pts[max(k - 1, 0)][i]
        n = b.cross(a)
        return n if n.length > 1e-8 else (pts[k][i] - c)
    for k in range(rings):
        for i in range(seg):
            j = (i + 1) % seg
            q = [pts[k + 1][i], pts[k + 1][j], pts[k][j], pts[k][i]]
            nn = [Nm(i, k + 1), Nm(j, k + 1), Nm(j, k), Nm(i, k)]
            tri(g, q[0], q[1], q[2], (nn[0], nn[1], nn[2])); tri(g, q[0], q[2], q[3], (nn[0], nn[2], nn[3]))


def sheet(g, pts, two_sided=True, along=None, sway=None):
    """A cloth: pts[j][i] a grid of points; smooth normals. sway(j, i) -> (weight, phase) puts the wind's
    weight in the uv (a `sway_*` material: cube.vert)."""
    nj, ni = len(pts), len(pts[0])
    P = [[Vector(p) for p in row] for row in pts]
    def Nm(j, i):
        a = P[j][min(i + 1, ni - 1)] - P[j][max(i - 1, 0)]
        b = P[min(j + 1, nj - 1)][i] - P[max(j - 1, 0)][i]
        n = a.cross(b)
        return n if n.length > 1e-9 else Vector((0, 0, 1))
    for j in range(nj - 1):
        for i in range(ni - 1):
            idx = [(j, i), (j, i + 1), (j + 1, i + 1), (j + 1, i)]
            q = [P[a][b] for a, b in idx]; nn = [Nm(a, b) for a, b in idx]
            uvs = [sway(a, b) for a, b in idx] if sway else None
            for (i0, i1, i2) in ((0, 1, 2), (0, 2, 3)):
                tri(g, q[i0], q[i1], q[i2], (nn[i0], nn[i1], nn[i2]), uv=[uvs[i0], uvs[i1], uvs[i2]] if uvs else None, along=along)
                if two_sided: tri(g, q[i2], q[i1], q[i0], (-nn[i2], -nn[i1], -nn[i0]), uv=[uvs[i2], uvs[i1], uvs[i0]] if uvs else None, along=along)


def rope(g, pts, r=0.012, seg=6):
    for a, b in zip(pts[:-1], pts[1:]): tube(g, a, b, r, r, seg, caps=False)


def sag(p0, p1, drop, n=8):
    """Points of a rope / a string of lamps hanging between two points."""
    p0, p1 = Vector(p0), Vector(p1)
    return [p0.lerp(p1, k / n) - Vector((0, 0, drop * 4.0 * (k / n) * (1.0 - k / n))) for k in range(n + 1)]


# ---------------------------------------------------------------- what the game reads beside the mesh
def tri2(g, a, b, c): tri(g, a, b, c); tri(g, c, b, a)


def BOX(lo, hi):
    """A collider (an axis-aligned box in the game: the box round the turned one). One longer than 8 m is
    cut up: a box goes to the physics cell of its middle, and a body asks only for the cells near it."""
    for ax in (0, 1):
        L = abs(hi[ax] - lo[ax])
        if L > 8.0:
            n = int(math.ceil(L / 6.0))
            for k in range(n):
                a, b = list(lo), list(hi)
                a[ax] = lo[ax] + (hi[ax] - lo[ax]) * k / n; b[ax] = lo[ax] + (hi[ax] - lo[ax]) * (k + 1) / n
                BOX(a, b)
            return
    cs = [W((x, y, z)) for x in (lo[0], hi[0]) for y in (lo[1], hi[1]) for z in (lo[2], hi[2])]
    BOXES.append((min(c.x for c in cs), min(c.y for c in cs), min(c.z for c in cs), max(c.x for c in cs), max(c.y for c in cs), max(c.z for c in cs)))


def DECK(x0, y0, x1, y1):
    """A FOOTPRINT: something laid on the ground to be walked on (planks, treads, a deck) covers this rectangle of
    the local frame - no grass, flowers or litter grow on it or within half a metre (src/engine/ground_cover.h).
    Called by whatever lays a walk, so a walk that is modelled is declared. Written to the .col as
    `deck <x0> <z0> <x1> <z1> <width>`: the strip's middle line (along its longer side) and its width, game space."""
    if abs(x1 - x0) >= abs(y1 - y0): a, b, w = (x0, 0.5 * (y0 + y1), 0.0), (x1, 0.5 * (y0 + y1), 0.0), abs(y1 - y0)
    else:                            a, b, w = (0.5 * (x0 + x1), y0, 0.0), (0.5 * (x0 + x1), y1, 0.0), abs(x1 - x0)
    a, b = W(a), W(b)
    DECKS.append((a.x, -a.y, b.x, -b.y, w))


def LIGHT(p, kind=0):
    """kind: 0 a lantern on a post, 1 a hanging lamp under the roof, 2 the string lights' pool, 3 a table's lantern (places/beach.cpp)."""
    LIGHTS.append(tuple(W(p)) + (kind,))


def _yaw(d):
    d = XF[-1].to_3x3() @ Vector((d[0], d[1], 0.0))
    return math.atan2(d.x, d.y)                 # (game: forward = (sin yaw, -cos yaw) in (x, z), z = -Y)


def NODE(name, p, *links):
    NODES[name] = tuple(W(p))
    for l in links: LINKS.append((name, l))
    return name


def SEAT(kind, p, face, aim=None): SEATS.append((kind, tuple(W(p)), _yaw(face), tuple(W(aim)) if aim else None))
def SPOT(kind, p, face, aim=None): SPOTS.append((kind, tuple(W(p)), _yaw(face), tuple(W(aim)) if aim else None))


def write_mesh(path):
    import sys
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(path))), '..', 'tools', 'mesh'))
    from mesh_parts import MeshParts      # (a model over 40 MB of text is written in parts: tools/mesh/mesh_parts.py)
    n = 0
    with MeshParts(path) as f:
        for g in sorted(G):
            v = G[g]
            f.group(g, len(v) // 3)
            for p, nn, uv in v:
                f.write('%.4f %.4f %.4f %.3f %.3f %.3f %.4f %.4f\n' % (p.x, p.z, -p.y, nn.x, nn.z, -nn.y, uv[0], uv[1]))
            n += len(v) // 3
    return n


def to_blend(col_name):
    col = bpy.data.collections.new(col_name); bpy.context.scene.collection.children.link(col)
    for g, v in G.items():
        me = bpy.data.meshes.new(g)
        me.from_pydata([tuple(p) for p, _, _ in v], [], [(i, i + 1, i + 2) for i in range(0, len(v), 3)]); me.update()
        col.objects.link(bpy.data.objects.new(g, me))
