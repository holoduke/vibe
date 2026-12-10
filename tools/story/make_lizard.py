# The intro's lizard and its stone (2026-12-10, story mode): run in Blender -
#   blender -b --python tools/story/make_lizard.py
# Writes assets/story/lizard/<part>.mesh (one file per moving part, each about its own joint) and stone.mesh,
# plus lizard.blend to look at. The parts are posed in code every frame (vk_engine/story/story_props.cpp):
#   body      origin on the ground under the middle of the trunk; the trunk, the neck
#   head      origin at the neck joint; the head, the eyes, the jaw line
#   tongue    origin at the snout's tip; 2.6 cm long, forked (the code scales it along its length to flick it)
#   tail1..3  origin at each segment's root (tail1 at the hips)
#   leg_fl, leg_fr, leg_bl, leg_br   origin at the shoulder / hip; upper limb out, lower limb down, a five-toed foot
# A sand lizard of 29 cm: snout to vent 11 cm, the tail 15 cm. It looks along +Y (game -z: yaw 0 = forward).
# Game coordinates: x = X, y = Z, z = -Y (as every model here). Materials (rocket.cpp kMats): l_back, l_back2
# (darker bands over the back), l_side, l_belly, l_eye, l_mouth, l_tongue, l_stone, l_stone2.
import bpy, bmesh, math, os
from mathutils import Vector, Matrix

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, 'assets', 'story', 'lizard')
os.makedirs(OUT, exist_ok=True)
TAU = 2.0 * math.pi
G = {}

# The joints (Blender coordinates, metres). Keep in step with story_props.cpp kLizJoint.
NECK = Vector((0.0, 0.060, 0.016))
SNOUT = Vector((0.0, 0.094, 0.0125))
HIP_Y, SHO_Y = -0.036, 0.040
TAIL = [Vector((0.0, -0.048, 0.013)), Vector((0.0, -0.095, 0.0125)), Vector((0.0, -0.142, 0.012))]
TAIL_END = Vector((0.0, -0.195, 0.0115))
LEG = {'fl': Vector((-0.012, SHO_Y, 0.014)), 'fr': Vector((0.012, SHO_Y, 0.014)),
       'bl': Vector((-0.013, HIP_Y, 0.013)), 'br': Vector((0.013, HIP_Y, 0.013))}


def planar_uv(p, n):
    if abs(n.z) > 0.95: t, b = Vector((1, 0, 0)), Vector((0, 1, 0))
    else:
        t = Vector((0, 0, 1)).cross(n).normalized()
        b = n.cross(t).normalized()
    return (p.dot(t) * 8.0, -p.dot(b) * 8.0)


def tri(g, a, b, c, n=None):
    a, b, c = Vector(a), Vector(b), Vector(c)
    fn = (b - a).cross(c - a)
    if fn.length < 1e-14: return
    fn.normalize()
    N = [fn, fn, fn] if n is None else [Vector(x).normalized() for x in n]
    G.setdefault(g, []).extend([(a, N[0], planar_uv(a, fn)), (b, N[1], planar_uv(b, fn)), (c, N[2], planar_uv(c, fn))])


def resample(S, step=0.0032):
    """Sections every `step` metres (linear between the given ones): the back's bands then follow whole rings."""
    out = []
    for k in range(len(S) - 1):
        a, b = S[k], S[k + 1]
        n = max(1, int(math.ceil((b[0] - a[0]).length / step)))
        for i in range(n):
            t = i / n
            out.append((a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t, a[3] + (b[3] - a[3]) * t))
    out.append(S[-1])
    return out


def loft(sections, ring=16, mat=None, close0=True, close1=True, origin=Vector((0, 0, 0))):
    """A smooth tube through cross-sections. sections: (centre Vector, half-width, half-height, flat-bottom 0..1).
    The ring's points: an ellipse, its lower half pressed flat by `flat` (a belly). mat(p, n, k, i) -> group.
    The tube runs along the line of the centres; the ring is level (x across, z up) - fine for a lizard."""
    sections = resample(sections)
    rings = []
    for k, (c, hw, hh, flat) in enumerate(sections):
        nxt = sections[min(k + 1, len(sections) - 1)][0]; prv = sections[max(k - 1, 0)][0]
        ax = (nxt - prv); ax = ax.normalized() if ax.length > 1e-9 else Vector((0, 1, 0))
        side = ax.cross(Vector((0, 0, 1))).normalized()
        up = side.cross(ax).normalized()
        pts = []
        for i in range(ring):
            a = TAU * i / ring
            s, cz = math.cos(a), math.sin(a)
            z = cz * hh
            if cz < 0: z *= (1.0 - 0.55 * flat)
            pts.append(c + side * (s * hw) + up * z)
        rings.append(pts)
    bm = bmesh.new()
    V = [[bm.verts.new(p - origin) for p in r] for r in rings]
    for k in range(len(V) - 1):
        for i in range(ring):
            j = (i + 1) % ring
            bm.faces.new((V[k][i], V[k][j], V[k + 1][j], V[k + 1][i]))
    if close0 and sections[0][1] > 1e-5:
        c = bm.verts.new(sections[0][0] - origin + (sections[0][0] - sections[1][0]).normalized() * 0.15 * sections[0][1])
        for i in range(ring): bm.faces.new((V[0][(i + 1) % ring], V[0][i], c))
    if close1 and sections[-1][1] > 1e-5:
        c = bm.verts.new(sections[-1][0] - origin + (sections[-1][0] - sections[-2][0]).normalized() * 0.15 * sections[-1][1])
        for i in range(ring): bm.faces.new((V[-1][i], V[-1][(i + 1) % ring], c))
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    emit(bm, mat)


def emit(bm, mat, subdiv=0):
    me = bpy.data.meshes.new('t'); bm.to_mesh(me); bm.free()
    for p in me.polygons: p.use_smooth = True
    ob = bpy.data.objects.new('t', me); bpy.context.scene.collection.objects.link(ob)
    if subdiv:
        md = ob.modifiers.new('sub', 'SUBSURF'); md.levels = subdiv; md.render_levels = subdiv
    ev = ob.evaluated_get(bpy.context.evaluated_depsgraph_get()); em = ev.to_mesh(); em.calc_loop_triangles()
    Vv = em.vertices
    for t in em.loop_triangles:
        i0, i1, i2 = t.vertices
        p = [Vv[i].co.copy() for i in (i0, i1, i2)]
        n = [Vv[i].normal.copy() for i in (i0, i1, i2)]
        cen = (p[0] + p[1] + p[2]) / 3.0
        fn = (p[1] - p[0]).cross(p[2] - p[0])
        fn = fn.normalized() if fn.length > 1e-14 else Vector((0, 0, 1))
        tri(mat(cen, fn) if callable(mat) else mat, p[0], p[1], p[2], n)
    ev.to_mesh_clear(); bpy.data.objects.remove(ob); bpy.data.meshes.remove(me)


def sphere(g, c, r, seg=10):
    bm = bmesh.new()
    bmesh.ops.create_uvsphere(bm, u_segments=seg, v_segments=seg // 2 + 1, radius=r)
    for v in bm.verts: v.co += c
    emit(bm, g)


def capsule(g, p0, p1, r0, r1, seg=8):
    """A limb: a tapered tube with round ends."""
    p0, p1 = Vector(p0), Vector(p1)
    d = (p1 - p0)
    secs = []
    for k in range(6):
        t = k / 5.0
        secs.append((p0 + d * t, r0 + (r1 - r0) * t, r0 + (r1 - r0) * t, 0.0))
    loft(secs, seg, g)
    sphere(g, p0, r0, seg); sphere(g, p1, r1, seg)


def skin(spine_y_dark):
    """The skin's colour by where a face is: the back (banded), the flanks, the belly."""
    def f(cen, n):
        if n.z < -0.45: return 'l_belly'
        if n.z > 0.35:
            # bands across the back: dark saddles every 1.6 cm, a pale stripe either side of the spine
            band = math.fmod(cen.y * 62.0 + 100.0, 1.0)
            if abs(cen.x) < 0.0035 + 0.0 * band: return 'l_back'
            return 'l_back2' if band < 0.38 else 'l_back'
        if n.z > -0.05:
            band = math.fmod(cen.y * 62.0 + 100.3, 1.0)
            return 'l_back2' if band < 0.22 else 'l_side'
        return 'l_side'
    return f


def write(name):
    with open(os.path.join(OUT, name), 'w', newline='\n') as f:
        for g, v in G.items():
            f.write('mesh %s %d\n' % (g, len(v) // 3))
            for p, n, uv in v:
                f.write('%.5f %.5f %.5f %.3f %.3f %.3f %.4f %.4f\n' % (p.x, p.z, -p.y, n.x, n.z, -n.y, uv[0], uv[1]))
    n = sum(len(v) for v in G.values()) // 3
    print('%-14s %6d triangles' % (name, n))
    return n


def to_blend(col_name, off):
    col = bpy.data.collections.new(col_name); bpy.context.scene.collection.children.link(col)
    for g, v in G.items():
        me = bpy.data.meshes.new(col_name + '_' + g)
        me.from_pydata([tuple(p + off) for p, _, _ in v], [], [(i, i + 1, i + 2) for i in range(0, len(v), 3)]); me.update()
        col.objects.link(bpy.data.objects.new(col_name + '_' + g, me))


def part(name, build, off):
    G.clear(); build(); write(name + '.mesh'); to_blend(name, off)


# ---- the parts ---------------------------------------------------------------------------------------------------
def body():
    # trunk: neck joint (+Y) to the hips; wide and flat in the middle, a little hump over the shoulders
    S = []
    for y, hw, hh, z in ((0.066, 0.0072, 0.0068, 0.0200), (0.056, 0.0085, 0.0078, 0.0200), (0.046, 0.0105, 0.0088, 0.0198),
                         (0.034, 0.0128, 0.0094, 0.0194), (0.018, 0.0145, 0.0096, 0.0188), (0.002, 0.0152, 0.0094, 0.0184),
                         (-0.014, 0.0148, 0.0090, 0.0180), (-0.028, 0.0128, 0.0084, 0.0174), (-0.040, 0.0104, 0.0078, 0.0168),
                         (-0.050, 0.0086, 0.0072, 0.0162)):
        S.append((Vector((0.0, y, z - 0.004)), hw, hh, 0.7))
    loft(S, 20, skin(True))


def head():
    o = NECK
    S = []
    for y, hw, hh, z in ((0.058, 0.0074, 0.0070, 0.0200), (0.066, 0.0080, 0.0068, 0.0198), (0.074, 0.0078, 0.0060, 0.0190),
                         (0.082, 0.0062, 0.0048, 0.0180), (0.088, 0.0044, 0.0036, 0.0172), (0.092, 0.0026, 0.0024, 0.0166),
                         (0.0945, 0.0010, 0.0010, 0.0164)):
        S.append((Vector((0.0, y, z - 0.004)), hw, hh, 0.35))
    def f(cen, n):
        # the jaw line: a thin dark seam along the sides at mouth height
        if abs(cen.z - 0.0123) < 0.0007 and abs(n.z) < 0.6 and cen.y > 0.07: return 'l_mouth'
        if n.z < -0.45: return 'l_belly'
        if n.z > 0.35: return 'l_back'
        return 'l_side'
    loft(S, 18, f, origin=o)
    for sx in (-1, 1):          # the eyes: dark beads with a pale lid ring, set high on the sides
        c = Vector((sx * 0.0058, 0.0745, 0.0182)) - o
        sphere('l_side', c - Vector((sx * 0.0009, 0, 0.0002)), 0.0021, 12)
        sphere('l_eye', c + Vector((sx * 0.0001, 0.0002, 0.0001)), 0.0015, 12)
        sphere('l_back2', Vector((sx * 0.0072, 0.0665, 0.0156)) - o, 0.0012, 8)      # the ear opening, a dark dot


def tongue():
    o = SNOUT
    S = [(Vector((0, 0.090, 0.0125)), 0.0011, 0.0005, 0.0), (Vector((0, 0.104, 0.0125)), 0.0009, 0.0004, 0.0),
         (Vector((0, 0.112, 0.0125)), 0.0008, 0.0004, 0.0)]
    loft(S, 8, 'l_tongue', origin=o)
    for sx in (-1, 1):
        loft([(Vector((0, 0.112, 0.0125)), 0.0005, 0.0003, 0.0), (Vector((sx * 0.0018, 0.1185, 0.0126)), 0.0003, 0.0002, 0.0)],
             6, 'l_tongue', origin=o)


def tail_seg(k):
    a = TAIL[k]; b = TAIL[k + 1] if k + 1 < len(TAIL) else TAIL_END
    r = [0.0086, 0.0056, 0.0034, 0.0008]
    S = []
    n = 6
    for i in range(n + 1):
        t = i / n
        c = a + (b - a) * t
        rr = r[k] + (r[k + 1] - r[k]) * t
        S.append((c, rr, rr * 0.84, 0.4))
    if k + 1 < len(TAIL):         # (overlap the next segment's root a little: no gap when it bends)
        S.append((b + (b - a).normalized() * 0.003, r[k + 1] * 0.96, r[k + 1] * 0.8, 0.4))
    loft(S, 14, skin(True), close0=True, close1=(k + 1 == len(TAIL)), origin=a)



def stone():
    """A flat, weathered field stone, 38 x 30 x 11 cm; its top a little dished where the lizard sits (origin on the
    ground under its middle; the lizard stands at its top, y = TOP)."""
    bm = bmesh.new()
    bmesh.ops.create_icosphere(bm, subdivisions=3, radius=1.0)
    import random
    rnd = random.Random(7)
    for v in bm.verts:
        p = v.co
        # flattened, slab-like, faceted a little
        bump = 1.0 + 0.10 * math.sin(p.x * 5.1 + 1.0) * math.cos(p.y * 4.3) + 0.05 * math.sin(p.x * 13.0 + p.y * 9.0 + p.z * 7.0)
        bump += rnd.uniform(-0.025, 0.025)
        x, y, z = p.x * 0.19 * bump, p.y * 0.15 * bump, p.z * 0.075 * bump
        if z > 0: z *= 0.70 + 0.30 * (abs(p.x) + abs(p.y))      # (a flatter top)
        v.co = Vector((x, y, z + 0.035))                         # (sunk a few cm into the ground)
    def f(cen, n):
        k = math.sin(cen.x * 61.0 + cen.y * 47.0) * math.sin(cen.y * 53.0 - cen.z * 31.0)
        return 'l_stone2' if k > 0.35 else 'l_stone'
    emit(bm, f, subdiv=1)


# ---- write -------------------------------------------------------------------------------------------------------
for ob in list(bpy.data.objects): bpy.data.objects.remove(ob)

part('body', body, Vector((0, 0, 0)))
part('head', head, NECK)
part('tongue', tongue, SNOUT)
for k in range(3):
    part('tail%d' % (k + 1), lambda k=k: tail_seg(k), TAIL[k])


for key in ('fl', 'fr', 'bl', 'br'):
    G.clear()
    o = LEG[key]
    # limb pieces in world space
    sx = -1.0 if key[1] == 'l' else 1.0
    front = key[0] == 'f'
    knee = o + Vector((sx * (0.019 if front else 0.022), (-0.003 if front else 0.006), -0.001))
    foot = knee + Vector((sx * 0.006, (0.004 if front else -0.003), -0.0075))
    capsule('l_back', o - o, knee - o, 0.0038 if front else 0.0048, 0.0029, 10)
    capsule('l_side', knee - o, foot + Vector((0, 0, 0.0015)) - o, 0.0027, 0.0019, 10)
    base = foot + Vector((0, 0, 0.0012)) - o
    for ang, ln in ((-75, 0.0040), (-38, 0.0060), (-5, 0.0075), (28, 0.0090 if not front else 0.0070), (70, 0.0055)):
        a = math.radians(ang) * sx
        d = Vector((math.sin(a), math.cos(a) * (1.0 if front else 0.6) - (0.0 if front else 0.5), 0.0)).normalized()
        tip = base + d * (ln * (1.3 if not front else 1.0)) + Vector((0, 0, -0.0010))
        loft([(base, 0.0009, 0.0007, 0.0), (base + (tip - base) * 0.5, 0.0007, 0.0006, 0.0), (tip, 0.00035, 0.0003, 0.0)], 6, 'l_side')
    sphere('l_side', base, 0.0017, 8)
    write('leg_%s.mesh' % key); to_blend('leg_' + key, o)

part('stone', stone, Vector((0.3, 0, 0)))
bpy.ops.wm.save_as_mainfile(filepath=os.path.join(OUT, 'lizard.blend'))
