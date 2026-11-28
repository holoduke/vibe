# THE COCKPIT of the aircraft a player flies (vk_engine/pilot.cpp draws it from the pilot's eye).
#
#   "C:\Program Files\Blender Foundation\Blender 5.3\blender.exe" -b --python tools/aircraft/make_cockpit.py
#
# Writes assets/aircraft/cockpit.mesh (the game's text mesh: "mesh <group> <triangles>", then per corner
# position, normal, uv - game axes: x right, y up, z back, metres) and cockpit.blend to look at.
# THE EYE IS THE ORIGIN: the pilot sits with the eye at (0, 0, 0), looking along +y (Blender) = -z (game).
# The parts, by group (pilot.cpp gives each its material):
#   shell    the tub's walls, the floor, the consoles' sides - dark grey paint
#   panel    the instrument panel, the glare shield, the consoles' tops - matte near-black
#   screen   the three displays (self-lit; their picture is pilot.cpp's)
#   hud      the head-up display's combiner glass (faint green, self-lit)
#   frame    the canopy's bows and rails, the HUD's frame - dark metal
#   seat     the ejection seat's cushions and headrest - olive fabric
#   metal    the seat's frame, the stick's shaft, the throttle's rail - bare metal
#   grip     the stick's and the throttle's grips - black rubber
#   trim     the ejection handle and the warning stripes - yellow and black
#   knob     switches, knobs and buttons on the consoles and round the displays
import bpy, bmesh, math, os
from mathutils import Vector, Matrix

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
OUT = os.path.join(ROOT, "assets", "aircraft")
os.makedirs(OUT, exist_ok=True)

bpy.ops.wm.read_factory_settings(use_empty=True)
MATS = {}
def mat(name):
    if name not in MATS:
        m = bpy.data.materials.new(name)
        MATS[name] = m
    return MATS[name]

def obj_from_bm(bm, group, name, bevel=0.0, segs=2):
    me = bpy.data.meshes.new(name)
    bm.to_mesh(me); bm.free()
    ob = bpy.data.objects.new(name, me)
    bpy.context.scene.collection.objects.link(ob)
    ob.data.materials.append(mat(group))
    if bevel > 0.0:
        md = ob.modifiers.new("bevel", 'BEVEL'); md.width = bevel; md.segments = segs; md.limit_method = 'ANGLE'
    return ob

def box(group, c, size, rot=(0.0, 0.0, 0.0), bevel=0.01, name="box"):
    """A box of `size` (x, y, z) at centre c, turned by rot (degrees about x, y, z), its edges rounded."""
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1.0)
    S = Matrix.Diagonal((size[0], size[1], size[2], 1.0))
    R = Matrix.Rotation(math.radians(rot[2]), 4, 'Z') @ Matrix.Rotation(math.radians(rot[1]), 4, 'Y') @ Matrix.Rotation(math.radians(rot[0]), 4, 'X')
    bmesh.ops.transform(bm, matrix=Matrix.Translation(Vector(c)) @ R @ S, verts=bm.verts)
    return obj_from_bm(bm, group, name, bevel=min(bevel, 0.45 * min(size)), segs=2)

def tube(group, a, b, r, n=10, name="tube"):
    """A round bar from a to b, radius r."""
    a, b = Vector(a), Vector(b)
    d = b - a
    L = d.length
    bm = bmesh.new()
    bmesh.ops.create_cone(bm, cap_ends=True, segments=n, radius1=r, radius2=r, depth=L)
    q = Vector((0, 0, 1)).rotation_difference(d.normalized())
    bmesh.ops.transform(bm, matrix=Matrix.Translation((a + b) * 0.5) @ q.to_matrix().to_4x4(), verts=bm.verts)
    return obj_from_bm(bm, group, name)

def arc(group, pts, r, name="arc"):
    for i in range(len(pts) - 1):
        tube(group, pts[i], pts[i + 1], r, 8, "%s%d" % (name, i))
    for i, p in enumerate(pts):                     # (round joints)
        bm = bmesh.new(); bmesh.ops.create_uvsphere(bm, u_segments=8, v_segments=6, radius=r)
        bmesh.ops.translate(bm, vec=Vector(p), verts=bm.verts)
        obj_from_bm(bm, group, "%sj%d" % (name, i))

# ------------------------------------------------------------------ the tub
W = 0.50            # half the width at the shoulders
box("shell", (0.0, 0.15, -1.02), (1.0, 1.9, 0.04), bevel=0.0, name="floor")
for s in (-1, 1):
    box("shell", (s * (W + 0.02), 0.10, -0.62), (0.04, 1.9, 0.80), bevel=0.0, name="wall%d" % s)
    # the side consoles: hip height, from behind the seat to the panel
    box("shell", (s * 0.40, -0.05, -0.80), (0.18, 1.15, 0.42), bevel=0.02, name="cons%d" % s)
    box("panel", (s * 0.40, -0.05, -0.585), (0.19, 1.16, 0.02), bevel=0.005, name="ctop%d" % s)
    # switch panels on the consoles: rows of toggles and knobs
    for row in range(5):
        y = -0.45 + 0.17 * row
        box("panel", (s * 0.40, y, -0.57), (0.15, 0.13, 0.012), bevel=0.003, name="sp%d_%d" % (s, row))
        for k in range(3):
            x = s * 0.40 + (k - 1) * 0.045
            if (row + k) % 2:
                tube("knob", (x, y, -0.565), (x, y, -0.535), 0.009, 8, "tg%d_%d_%d" % (s, row, k))
                tube("knob", (x, y + 0.006, -0.535), (x, y + 0.012, -0.52), 0.004, 6, "tt%d_%d_%d" % (s, row, k))
            else:
                tube("knob", (x, y, -0.565), (x, y, -0.548), 0.015, 12, "kb%d_%d_%d" % (s, row, k))

# ------------------------------------------------------------------ the instrument panel
# the panel's face leans back 15 degrees; its top under the glare shield 0.2 m below the eye
PY, PZ = 0.80, -0.47
box("panel", (0.0, PY, PZ), (0.86, 0.06, 0.56), rot=(-15.0, 0.0, 0.0), bevel=0.015, name="panel")
# the glare shield: a hood over the panel's top, its edge 0.62 m ahead of the eye
box("panel", (0.0, 0.76, -0.17), (0.92, 0.36, 0.05), rot=(6.0, 0.0, 0.0), bevel=0.02, name="glare")
box("frame", (0.0, 0.585, -0.165), (0.80, 0.02, 0.03), bevel=0.008, name="glare_lip")
# three displays (screen) in bezels, buttons round each
fx = math.radians(-15.0)
nrm = Vector((0.0, -math.cos(fx), math.sin(fx)))          # (the panel's face, toward the pilot)
for i, x in enumerate((-0.25, 0.0, 0.25)):
    z = PZ + 0.03
    c = Vector((x, PY - 0.032, z))
    box("frame", tuple(c), (0.20, 0.012, 0.19), rot=(-15.0, 0.0, 0.0), bevel=0.006, name="bez%d" % i)
    box("screen", tuple(c - Vector((0.0, 0.008, 0.0))), (0.155, 0.004, 0.145), rot=(-15.0, 0.0, 0.0), bevel=0.0, name="mfd%d" % i)
    for k in range(5):
        for side in (-1, 1):
            p = c + Vector((side * 0.088, -0.009, (k - 2) * 0.03))
            box("knob", tuple(p), (0.012, 0.01, 0.016), rot=(-15.0, 0.0, 0.0), bevel=0.003, name="bb%d_%d_%d" % (i, k, side))
# small round gauges under the displays, the master caution
for i, x in enumerate((-0.30, -0.10, 0.10, 0.30)):
    tube("frame", (x, PY - 0.035, -0.70), (x, PY - 0.045, -0.70), 0.035, 16, "gauge%d" % i)
    tube("screen", (x, PY - 0.045, -0.70), (x, PY - 0.047, -0.70), 0.028, 16, "gface%d" % i)
box("trim", (0.0, 0.70, -0.21), (0.05, 0.02, 0.025), bevel=0.004, name="caution")

# ------------------------------------------------------------------ the head-up display
box("frame", (0.0, 0.66, -0.12), (0.20, 0.10, 0.05), bevel=0.01, name="hud_box")
for s in (-1, 1):
    tube("frame", (s * 0.085, 0.64, -0.10), (s * 0.085, 0.60, 0.05), 0.008, 8, "hud_post%d" % s)
tube("frame", (-0.085, 0.60, 0.05), (0.085, 0.60, 0.05), 0.008, 8, "hud_top")
box("hud", (0.0, 0.615, -0.025), (0.165, 0.004, 0.14), rot=(-20.0, 0.0, 0.0), bevel=0.0, name="hud_glass")

# ------------------------------------------------------------------ the stick, the throttle, the pedals
tube("metal", (0.0, 0.36, -1.0), (0.0, 0.34, -0.66), 0.016, 12, "stick")
box("grip", (0.0, 0.34, -0.60), (0.045, 0.05, 0.13), rot=(-8.0, 0.0, 0.0), bevel=0.018, name="stick_grip")
box("trim", (0.0, 0.36, -0.535), (0.02, 0.02, 0.015), bevel=0.004, name="trigger")
box("metal", (-0.40, 0.05, -0.565), (0.03, 0.42, 0.02), bevel=0.005, name="thr_rail")
tube("metal", (-0.40, 0.12, -0.56), (-0.40, 0.10, -0.47), 0.012, 10, "thr_arm")
box("grip", (-0.40, 0.10, -0.44), (0.06, 0.08, 0.07), bevel=0.02, name="thr_grip")
for s in (-1, 1):
    box("metal", (s * 0.17, 0.95, -0.92), (0.10, 0.03, 0.18), rot=(30.0, 0.0, 0.0), bevel=0.01, name="pedal%d" % s)

# ------------------------------------------------------------------ the ejection seat
box("metal", (0.0, -0.30, -0.55), (0.52, 0.10, 0.95), bevel=0.02, name="seat_frame")
box("seat", (0.0, -0.22, -0.48), (0.42, 0.08, 0.62), rot=(-8.0, 0.0, 0.0), bevel=0.04, name="seat_back")
box("seat", (0.0, -0.05, -0.90), (0.42, 0.42, 0.08), bevel=0.04, name="seat_pan")
box("seat", (0.0, -0.24, 0.02), (0.26, 0.10, 0.22), bevel=0.04, name="headrest")
box("trim", (0.0, -0.20, -0.84), (0.10, 0.03, 0.10), bevel=0.01, name="eject_handle")
for s in (-1, 1):
    tube("metal", (s * 0.24, -0.30, -0.95), (s * 0.24, -0.30, 0.20), 0.02, 10, "rail%d" % s)
    for k in range(6):                         # (warning stripes up the rails)
        z = -0.1 + k * 0.05
        box("trim", (s * 0.24, -0.27, z), (0.045, 0.012, 0.022), bevel=0.003, name="stripe%d_%d" % (s, k))

# ------------------------------------------------------------------ the canopy's frame
def bow(y, top, half, z0, n=9, name="bow"):
    pts = []
    for i in range(n + 1):
        a = math.pi * i / n
        pts.append((-half * math.cos(a), y, z0 + (top - z0) * math.sin(a)))
    arc("frame", pts, 0.022, name)
bow(0.95, 0.30, 0.48, -0.22, name="bow_front")
bow(0.20, 0.42, 0.52, -0.24, name="bow_mid")
bow(-0.55, 0.38, 0.52, -0.26, name="bow_rear")
for s in (-1, 1):
    tube("frame", (s * 0.50, -0.70, -0.25), (s * 0.48, 1.0, -0.22), 0.025, 10, "rail_c%d" % s)
# the windscreen's centre post is none (one piece): the front bow's arch only

# ------------------------------------------------------------------ write it out
bpy.context.view_layer.update()
deps = bpy.context.evaluated_depsgraph_get()
groups = {}
for ob in bpy.context.scene.objects:
    if ob.type != 'MESH': continue
    ev = ob.evaluated_get(deps)
    me = ev.to_mesh()
    me.calc_loop_triangles()
    g = ob.data.materials[0].name
    M = ob.matrix_world
    N = M.to_3x3().inverted().transposed()
    out = groups.setdefault(g, [])
    for t in me.loop_triangles:
        for li in t.loops:
            v = me.vertices[me.loops[li].vertex_index]
            p = M @ v.co
            n = (N @ (me.loops[li].normal if hasattr(me.loops[li], "normal") else v.normal)).normalized()
            # uv: the panel's and the screens' planar map (the screens show their picture by it)
            out.append((p, n, (p.x + 0.5, p.z + 1.0)))
    ev.to_mesh_clear()
with open(os.path.join(OUT, "cockpit.mesh"), "w") as f:
    for g, v in groups.items():
        f.write("mesh %s %d\n" % (g, len(v) // 3))
        for p, n, uv in v:
            # Blender (x right, y ahead, z up) -> game (x right, y up, z back)
            f.write("%.4f %.4f %.4f %.3f %.3f %.3f %.4f %.4f\n" % (p.x, p.z, -p.y, n.x, n.z, -n.y, uv[0], uv[1]))
bpy.ops.wm.save_as_mainfile(filepath=os.path.join(OUT, "cockpit.blend"))
print("cockpit: %s" % ", ".join("%s %d" % (g, len(v) // 3) for g, v in groups.items()))
