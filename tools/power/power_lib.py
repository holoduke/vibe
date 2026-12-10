# Shared helpers of the power station's and the power lines' model scripts (make_station.py, make_pylons.py):
# geometry into groups, a stroke font for signs, the writers of .mesh / .col. exec'd by those scripts
# (as tools/doors/door_lib.py is), so everything here lives in their globals.
#
# Script space: X east, Y north, Z up. Game space: x = X, y = Z, z = -Y.
# A group's name is "<zone>.<material>" or "<zone>.<material>@<metres>" (fine detail: drawn only within that
# many metres - the engine's loader reads the suffix). A zone is a part of the model that is culled and gets
# its levels of detail on its own (a building, a stretch of fence).
import math
from mathutils import Vector

TAU = 2.0 * math.pi
G = {}            # group -> [(p, n, uv)] three per triangle
COL = []          # (lo, hi) boxes: solid for walkers, cars, aircraft
SEE = set()      # indices into COL of see-through boxes (a fence's mesh): solid, but sight passes - the sidecar's `box .. see`
LIGHTS = []       # (x, y, z) floodlights: light the ground at night
LIGHTS_IN = []    # (x, y, z, strength) lamps under roofs / in rooms
BEACONS = []      # (x, y, z) red aviation lights
SHELTERS = []     # (x0, y0, x1, y1, top) roofs: the rain stays out
ZONE = ['site']   # the current zone (a list: set with zone('name'))


def zone(name): ZONE[0] = name


def gname(mat, show=0):
    # (a few distances only: every distance of a material in a zone is a mesh part of its own in the game)
    if show: show = 80 if show <= 100 else 200 if show <= 260 else 500 if show <= 700 else 1200
    return '%s.%s' % (ZONE[0], mat) + ('@%d' % show if show else '')


def planar_uv(p, n):
    if abs(n.z) > 0.95: t, b = Vector((1, 0, 0)), Vector((0, 1, 0))
    else:
        t = Vector((0, 0, 1)).cross(n).normalized()
        b = n.cross(t).normalized()
    return (p.dot(t), -p.dot(b))


def tri(g, a, b, c, n=None, show=0):
    a, b, c = Vector(a), Vector(b), Vector(c)
    fn = (b - a).cross(c - a)
    if fn.length < 1e-12: return
    fn.normalize()
    N = [fn, fn, fn] if n is None else [Vector(x).normalized() for x in n]
    G.setdefault(gname(g, show), []).extend([(a, N[0], planar_uv(a, fn)), (b, N[1], planar_uv(b, fn)), (c, N[2], planar_uv(c, fn))])


def quad(g, a, b, c, d, n=None, show=0):
    if n is None: tri(g, a, b, c, None, show); tri(g, a, c, d, None, show)
    else: tri(g, a, b, c, (n[0], n[1], n[2]), show); tri(g, a, c, d, (n[0], n[2], n[3]), show)


def quad2(g, a, b, c, d, show=0):
    quad(g, a, b, c, d, None, show); quad(g, d, c, b, a, None, show)


def collide(lo, hi, see=False):
    if see: SEE.add(len(COL))
    COL.append((tuple(min(a, b) for a, b in zip(lo, hi)), tuple(max(a, b) for a, b in zip(lo, hi))))


def box(g, lo, hi, col=False, bottom=False, top=True, show=0):
    x0, y0, z0 = [min(a, b) for a, b in zip(lo, hi)]; x1, y1, z1 = [max(a, b) for a, b in zip(lo, hi)]
    if top: quad(g, (x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1), None, show)
    if bottom: quad(g, (x0, y1, z0), (x1, y1, z0), (x1, y0, z0), (x0, y0, z0), None, show)
    quad(g, (x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1), None, show)
    quad(g, (x1, y1, z0), (x0, y1, z0), (x0, y1, z1), (x1, y1, z1), None, show)
    quad(g, (x1, y0, z0), (x1, y1, z0), (x1, y1, z1), (x1, y0, z1), None, show)
    quad(g, (x0, y1, z0), (x0, y0, z0), (x0, y0, z1), (x0, y1, z1), None, show)
    if col: COL.append(((x0, y0, z0), (x1, y1, z1)))


def frame(u_axis):
    ax = Vector(u_axis).normalized()
    u = ax.cross(Vector((0, 0, 1)))
    if u.length < 1e-4: u = ax.cross(Vector((1, 0, 0)))
    u.normalize()
    return ax, u, ax.cross(u).normalized()


def cyl(g, p0, p1, r, seg=12, caps=True, r1=None, show=0):
    p0, p1 = Vector(p0), Vector(p1)
    if r1 is None: r1 = r
    if (p1 - p0).length < 1e-6: return
    ax, u, v = frame(p1 - p0)
    ring = [(u * math.cos(TAU * i / seg) + v * math.sin(TAU * i / seg)) for i in range(seg)]
    for i in range(seg):
        a, b = ring[i], ring[(i + 1) % seg]
        tri(g, p0 + a * r, p0 + b * r, p1 + b * r1, (a, b, b), show); tri(g, p0 + a * r, p1 + b * r1, p1 + a * r1, (a, b, a), show)
        if caps:
            tri(g, p0, p0 + b * r, p0 + a * r, None, show); tri(g, p1, p1 + a * r1, p1 + b * r1, None, show)


def beam(g, p0, p1, w, h=None, show=0, ends=True):
    """A square-section bar from p0 to p1 (w across, h up)."""
    if h is None: h = w
    p0, p1 = Vector(p0), Vector(p1)
    if (p1 - p0).length < 1e-6: return
    ax, u, v = frame(p1 - p0)
    v = u.cross(ax).normalized()
    hw, hh = w * 0.5, h * 0.5
    c = [(-hw, -hh), (hw, -hh), (hw, hh), (-hw, hh)]
    A = [p0 + u * x + v * y for x, y in c]; B = [p1 + u * x + v * y for x, y in c]
    for i in range(4):
        j = (i + 1) % 4
        quad(g, A[i], A[j], B[j], B[i], None, show)
    if ends:
        quad(g, A[3], A[2], A[1], A[0], None, show); quad(g, B[0], B[1], B[2], B[3], None, show)


def angle_bar(g, p0, p1, w, show=0):
    """A lattice member seen from all sides at low cost: two crossed strips (an L / X section), w wide."""
    p0, p1 = Vector(p0), Vector(p1)
    if (p1 - p0).length < 1e-6: return
    ax, u, v = frame(p1 - p0)
    for d in (u, v):
        quad2(g, p0 - d * (w * 0.5), p0 + d * (w * 0.5), p1 + d * (w * 0.5), p1 - d * (w * 0.5), show)


def ball(g, c, r, seg=10, rings=6, sz=1.0, show=0):
    c = Vector(c)
    def P(i, j):
        th = math.pi * j / rings; ph = TAU * i / seg
        return Vector((r * math.sin(th) * math.cos(ph), r * math.sin(th) * math.sin(ph), r * sz * math.cos(th)))
    for j in range(rings):
        for i in range(seg):
            a, b, c2, d = P(i, j), P(i + 1, j), P(i + 1, j + 1), P(i, j + 1)
            if j > 0: tri(g, c + a, c + c2, c + b, (a, c2, b), show)
            if j < rings - 1: tri(g, c + a, c + d, c + c2, (a, d, c2), show)


def lathe(g, cx, cy, prof, seg=48, inward=False, a0=0.0, a1=TAU, show=0):
    """A surface of revolution about the vertical through (cx, cy): prof = [(radius, z)] from the bottom up."""
    n = seg
    for k in range(len(prof) - 1):
        (r0, z0), (r1, z1) = prof[k], prof[k + 1]
        dr, dz = r1 - r0, z1 - z0
        L = math.hypot(dr, dz)
        if L < 1e-9: continue
        nr, nz = dz / L, -dr / L                       # the outward normal in the (r, z) plane
        if inward: nr, nz = -nr, -nz
        for i in range(n):
            t0 = a0 + (a1 - a0) * i / n; t1 = a0 + (a1 - a0) * (i + 1) / n
            c0, s0, c1, s1 = math.cos(t0), math.sin(t0), math.cos(t1), math.sin(t1)
            A = (cx + r0 * c0, cy + r0 * s0, z0); B = (cx + r0 * c1, cy + r0 * s1, z0)
            C = (cx + r1 * c1, cy + r1 * s1, z1); D = (cx + r1 * c0, cy + r1 * s0, z1)
            n0 = (nr * c0, nr * s0, nz); n1 = (nr * c1, nr * s1, nz)
            if inward: quad(g, B, A, D, C, (n1, n0, n0, n1), show)
            else: quad(g, A, B, C, D, (n0, n1, n1, n0), show)


def disc(g, cx, cy, z, r, seg=32, r_in=0.0, down=False, show=0):
    for i in range(seg):
        t0, t1 = TAU * i / seg, TAU * (i + 1) / seg
        a = (cx + r * math.cos(t0), cy + r * math.sin(t0), z); b = (cx + r * math.cos(t1), cy + r * math.sin(t1), z)
        if r_in > 0.0:
            c = (cx + r_in * math.cos(t1), cy + r_in * math.sin(t1), z); d = (cx + r_in * math.cos(t0), cy + r_in * math.sin(t0), z)
            if down: quad(g, d, c, b, a, None, show)
            else: quad(g, a, b, c, d, None, show)
        else:
            if down: tri(g, (cx, cy, z), b, a, None, show)
            else: tri(g, (cx, cy, z), a, b, None, show)


# ------------------------------------------------------------------ a stroke font (signs): polylines on a 4 x 6 grid
FONT = {
    'A': [[(0, 0), (0, 4), (2, 6), (4, 4), (4, 0)], [(0, 2.5), (4, 2.5)]], 'B': [[(0, 0), (0, 6), (3, 6), (4, 5), (4, 4), (3, 3), (0, 3)], [(3, 3), (4, 2), (4, 1), (3, 0), (0, 0)]],
    'C': [[(4, 5), (3, 6), (1, 6), (0, 5), (0, 1), (1, 0), (3, 0), (4, 1)]], 'D': [[(0, 0), (0, 6), (3, 6), (4, 5), (4, 1), (3, 0), (0, 0)]],
    'E': [[(4, 6), (0, 6), (0, 0), (4, 0)], [(0, 3), (3, 3)]], 'F': [[(4, 6), (0, 6), (0, 0)], [(0, 3), (3, 3)]],
    'G': [[(4, 5), (3, 6), (1, 6), (0, 5), (0, 1), (1, 0), (3, 0), (4, 1), (4, 3), (2, 3)]], 'H': [[(0, 0), (0, 6)], [(4, 0), (4, 6)], [(0, 3), (4, 3)]],
    'I': [[(2, 0), (2, 6)], [(1, 0), (3, 0)], [(1, 6), (3, 6)]], 'J': [[(4, 6), (4, 1), (3, 0), (1, 0), (0, 1)]],
    'K': [[(0, 0), (0, 6)], [(4, 6), (0, 3), (4, 0)]], 'L': [[(0, 6), (0, 0), (4, 0)]], 'M': [[(0, 0), (0, 6), (2, 3), (4, 6), (4, 0)]],
    'N': [[(0, 0), (0, 6), (4, 0), (4, 6)]], 'O': [[(1, 0), (0, 1), (0, 5), (1, 6), (3, 6), (4, 5), (4, 1), (3, 0), (1, 0)]],
    'P': [[(0, 0), (0, 6), (3, 6), (4, 5), (4, 4), (3, 3), (0, 3)]], 'Q': [[(1, 0), (0, 1), (0, 5), (1, 6), (3, 6), (4, 5), (4, 1), (3, 0), (1, 0)], [(2.5, 1.5), (4, 0)]],
    'R': [[(0, 0), (0, 6), (3, 6), (4, 5), (4, 4), (3, 3), (0, 3)], [(2, 3), (4, 0)]], 'S': [[(4, 5), (3, 6), (1, 6), (0, 5), (0, 4), (1, 3), (3, 3), (4, 2), (4, 1), (3, 0), (1, 0), (0, 1)]],
    'T': [[(2, 0), (2, 6)], [(0, 6), (4, 6)]], 'U': [[(0, 6), (0, 1), (1, 0), (3, 0), (4, 1), (4, 6)]], 'V': [[(0, 6), (2, 0), (4, 6)]],
    'W': [[(0, 6), (1, 0), (2, 3), (3, 0), (4, 6)]], 'X': [[(0, 0), (4, 6)], [(0, 6), (4, 0)]], 'Y': [[(0, 6), (2, 3), (4, 6)], [(2, 3), (2, 0)]],
    'Z': [[(0, 6), (4, 6), (0, 0), (4, 0)]], '0': [[(1, 0), (0, 1), (0, 5), (1, 6), (3, 6), (4, 5), (4, 1), (3, 0), (1, 0)], [(0.5, 1), (3.5, 5)]],
    '1': [[(1, 5), (2, 6), (2, 0)], [(1, 0), (3, 0)]], '2': [[(0, 5), (1, 6), (3, 6), (4, 5), (4, 4), (0, 0), (4, 0)]],
    '3': [[(0, 5), (1, 6), (3, 6), (4, 5), (4, 4), (3, 3), (1.5, 3)], [(3, 3), (4, 2), (4, 1), (3, 0), (1, 0), (0, 1)]], '4': [[(3, 0), (3, 6), (0, 2), (4, 2)]],
    '5': [[(4, 6), (0, 6), (0, 3.5), (3, 3.5), (4, 2.5), (4, 1), (3, 0), (1, 0), (0, 1)]], '6': [[(4, 5), (3, 6), (1, 6), (0, 5), (0, 1), (1, 0), (3, 0), (4, 1), (4, 2.5), (3, 3.5), (0, 3.5)]],
    '7': [[(0, 6), (4, 6), (1.5, 0)]], '8': [[(1, 3), (0, 4), (0, 5), (1, 6), (3, 6), (4, 5), (4, 4), (3, 3), (1, 3), (0, 2), (0, 1), (1, 0), (3, 0), (4, 1), (4, 2), (3, 3)]],
    '9': [[(0, 1), (1, 0), (3, 0), (4, 1), (4, 5), (3, 6), (1, 6), (0, 5), (0, 3.5), (1, 2.5), (4, 2.5)]], '-': [[(0.5, 3), (3.5, 3)]], '.': [[(1.8, 0), (2.2, 0)]],
    '/': [[(0, 0), (4, 6)]], ' ': [],
}


def text(g, s, origin, right, up, h, show=0, weight=0.13, centre=True, out=None):
    """Flat stroke letters h high from `origin` along `right`, a hair proud of their board along `out`."""
    right, up = Vector(right).normalized(), Vector(up).normalized()
    o = Vector(origin)
    nrm = right.cross(up).normalized() if out is None else Vector(out).normalized()
    u = h / 6.0; adv = 5.4 * u; w = weight * h
    if centre: o = o - right * (adv * len(s) - 1.4 * u) * 0.5
    for ch in s.upper():
        for pl in FONT.get(ch, []):
            for (a, b) in zip(pl[:-1], pl[1:]):
                A = o + right * (a[0] * u) + up * (a[1] * u); B = o + right * (b[0] * u) + up * (b[1] * u)
                d = (B - A)
                if d.length < 1e-6: continue
                d.normalize(); s2 = nrm.cross(d).normalized() * (w * 0.5)
                A2, B2 = A - d * (w * 0.5), B + d * (w * 0.5)
                e = nrm * 0.012
                p = [A2 - s2 + e, B2 - s2 + e, B2 + s2 + e, A2 + s2 + e]
                if (p[1] - p[0]).cross(p[2] - p[0]).dot(nrm) < 0: p.reverse()
                quad(g, p[0], p[1], p[2], p[3], None, show)
        o = o + right * adv


def trefoil(g_bg, g_fg, c, right, up, r, show=0):
    """The radiation warning sign: a yellow disc r in radius, the black trefoil on it. Faces right x up."""
    c, right, up = Vector(c), Vector(right).normalized(), Vector(up).normalized()
    nrm = right.cross(up).normalized()
    def P(rad, ang, lift): return c + (right * math.cos(ang) + up * math.sin(ang)) * rad + nrm * lift
    n = 30
    for i in range(n):
        a0, a1 = TAU * i / n, TAU * (i + 1) / n
        tri(g_bg, c, P(r, a0, 0), P(r, a1, 0), None, show)
        tri(g_fg, c + nrm * 0.012, P(r * 0.15, a0, 0.012), P(r * 0.15, a1, 0.012), None, show)
    for k in range(3):
        b = math.radians(90.0 + 120.0 * k) - math.radians(30.0)
        for i in range(6):
            a0, a1 = b + math.radians(10.0 * i), b + math.radians(10.0 * (i + 1))
            quad(g_fg, P(r * 0.23, a0, 0.012), P(r * 0.78, a0, 0.012), P(r * 0.78, a1, 0.012), P(r * 0.23, a1, 0.012), None, show)


# ------------------------------------------------------------------ writers
def write_mesh(path, groups=None):
    groups = G if groups is None else groups
    tris = 0
    with open(path, 'w') as f:
        for g, v in groups.items():
            if not v: continue
            f.write('mesh %s %d\n' % (g, len(v) // 3))
            tris += len(v) // 3
            for (p, n, uv) in v:
                f.write('%.3f %.3f %.3f %.2f %.2f %.2f %.2f %.2f\n' % (p.x, p.z, -p.y, n.x, n.z, -n.y, uv[0], uv[1]))
    return tris


def yaw_of(fx, fy): return math.atan2(fx, fy)        # the game's yaw of a way of facing (0 = north, toward -z)


def col_lines(f):
    for i, (lo, hi) in enumerate(COL): f.write('box %.3f %.3f %.3f %.3f %.3f %.3f%s\n' % (lo[0], lo[2], -hi[1], hi[0], hi[2], -lo[1], ' see' if i in SEE else ''))
    for p in LIGHTS: f.write('light %.3f %.3f %.3f\n' % (p[0], p[2], -p[1]))
    for p in LIGHTS_IN: f.write('lightin %.3f %.3f %.3f %.2f\n' % (p[0], p[2], -p[1], p[3] if len(p) > 3 else 1.0))
    for p in BEACONS: f.write('beacon %.3f %.3f %.3f\n' % (p[0], p[2], -p[1]))
    for (x0, y0, x1, y1, top) in SHELTERS: f.write('shelter %.3f %.3f %.3f %.3f %.3f\n' % (min(x0, x1), -max(y0, y1), max(x0, x1), -min(y0, y1), top))


def preview(out_prefix, shots, colours, groups=None, clip=3000.0):
    """Pictures of the model with Blender's workbench, to look at before the game is run."""
    import bpy
    groups = G if groups is None else groups
    sc = bpy.context.scene
    for g, v in groups.items():
        me = bpy.data.meshes.new(g)
        me.from_pydata([tuple(p) for p, n, uv in v], [], [(i, i + 1, i + 2) for i in range(0, len(v), 3)])
        me.update()
        ob = bpy.data.objects.new(g, me)
        sc.collection.objects.link(ob)
        m = bpy.data.materials.new(g)
        mat = g.split('.')[-1].split('@')[0]
        c = colours.get(mat, (1.0, 0.0, 1.0))
        m.diffuse_color = (c[0], c[1], c[2], 1.0)
        me.materials.append(m)
    sc.render.engine = 'BLENDER_WORKBENCH'
    sh = sc.display.shading
    sh.light = 'STUDIO'; sh.color_type = 'MATERIAL'; sh.show_shadows = True; sh.shadow_intensity = 0.4; sh.show_cavity = True; sh.show_backface_culling = True
    sc.display.light_direction = (0.4, 0.5, 0.75)
    sc.render.resolution_x, sc.render.resolution_y = 1280, 720
    sc.render.image_settings.file_format = 'PNG'
    sc.world = bpy.data.worlds.new('w'); sc.world.color = (0.55, 0.65, 0.78)
    cam = bpy.data.cameras.new('c'); co = bpy.data.objects.new('c', cam); sc.collection.objects.link(co); sc.camera = co
    cam.clip_start = 0.1; cam.clip_end = clip
    for (nm, at, to, lens) in shots:
        co.location = at
        d = Vector(to) - Vector(at)
        co.rotation_euler = d.to_track_quat('-Z', 'Y').to_euler()
        cam.lens = lens
        sc.render.filepath = out_prefix + nm + '.png'
        bpy.ops.render.render(write_still=True)
