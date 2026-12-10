"""The service pistol "P-11" (2026-12-10, agent "kit"): an invented, generic striker-fired pistol for Item::Pistol - no real
make, no markings. Written by this script, nothing sculpted by hand.

    blender -b --python tools/weapons/make_pistol.py -- <out dir>        (assets/)
        -> pistol.glb (about 4 k triangles), pistol_lod1.glb (about 1.2 k), one primitive a colour

The model as the game's guns are (props.cpp load_gun): the barrel along glTF -X, up +Y, plain base colours, no textures.
Here (Blender): muzzle toward -X, up +Z, the shooter's right +Y. Metres. The bore's axis is z = 0.026; the grip's middle -
where the firing hand's palm centre goes - is printed at the end, from the box's centre, with the muzzle and the rear
sight: props.cpp's `place` for it is measured from those.
"""
import bpy, bmesh, sys, os, math
from mathutils import Vector, Matrix

OUT = sys.argv[sys.argv.index("--") + 1] if "--" in sys.argv else "."
bpy.ops.wm.read_factory_settings(use_empty=True)
COL = {
    "slide":   (0.045, 0.047, 0.052), "frame": (0.020, 0.020, 0.022), "grip": (0.034, 0.032, 0.030), "steel": (0.30, 0.30, 0.31),
    "control": (0.060, 0.060, 0.066), "dot":   (0.85, 0.85, 0.80),    "bore": (0.004, 0.004, 0.004),
}
MAT = {}
for i, (k, c) in enumerate(COL.items()):
    m = bpy.data.materials.new("P11_" + k)
    m.use_nodes = True
    b = m.node_tree.nodes["Principled BSDF"]
    b.inputs["Base Color"].default_value = (*c, 1.0)
    b.inputs["Metallic"].default_value = 1.0 if k in ("slide", "steel", "control") else 0.0
    b.inputs["Roughness"].default_value = 0.38 if k in ("slide", "steel") else 0.62
    MAT[k] = m
ORDER = list(COL)
bm = bmesh.new()


def paint(faces, mat):
    for f in faces:
        f.material_index = ORDER.index(mat); f.smooth = True


def prism(profile, y0, y1, mat, bevel=0.0012, seg=2):
    """A side profile (x, z) pulled from y0 to y1, its edges rounded."""
    part = bmesh.new()
    vs = [part.verts.new((x, y0, z)) for x, z in profile]
    f = part.faces.new(vs)
    r = bmesh.ops.extrude_face_region(part, geom=[f])
    bmesh.ops.translate(part, vec=(0.0, y1 - y0, 0.0), verts=[e for e in r["geom"] if isinstance(e, bmesh.types.BMVert)])
    bmesh.ops.recalc_face_normals(part, faces=part.faces)
    if bevel > 0.0:
        bmesh.ops.bevel(part, geom=list(part.edges), offset=bevel, segments=seg, profile=0.5, affect="EDGES")
    paint(part.faces, mat)
    me = bpy.data.meshes.new("t"); part.to_mesh(me); part.free()
    bm.from_mesh(me); bpy.data.meshes.remove(me)


def box(lo, hi, mat, bevel=0.0006, seg=1, shear=0.0):
    """shear: x moved by shear x (z - lo.z) - a slanted rib."""
    p = [(lo[0], lo[2]), (hi[0], lo[2]), (hi[0] + shear * (hi[2] - lo[2]), hi[2]), (lo[0] + shear * (hi[2] - lo[2]), hi[2])]
    prism(p, lo[1], hi[1], mat, bevel, seg)


def tube(c, axis, r, length, mat, n=16, cap=True, cone=1.0):
    part = bmesh.new()
    bmesh.ops.create_cone(part, cap_ends=cap, cap_tris=False, segments=n, radius1=r, radius2=r * cone, depth=length)
    a = Vector(axis).normalized()
    bmesh.ops.transform(part, matrix=Matrix.Translation(Vector(c)) @ Vector((0, 0, 1)).rotation_difference(a).to_matrix().to_4x4(), verts=part.verts)
    paint(part.faces, mat)
    me = bpy.data.meshes.new("t"); part.to_mesh(me); part.free()
    bm.from_mesh(me); bpy.data.meshes.remove(me)


def strip(path, half_w, thick, mat, bevel=0.0008):
    """A band along a path in the xz plane (the trigger guard, the trigger): thick across the path, 2 half_w wide."""
    outer, inner = [], []
    for i, p in enumerate(path):
        a, b = Vector(path[max(i - 1, 0)]), Vector(path[min(i + 1, len(path) - 1)])
        t = (b - a).normalized()
        n = Vector((-t.y, t.x))
        outer.append((p[0] + n.x * thick * 0.5, p[1] + n.y * thick * 0.5)); inner.append((p[0] - n.x * thick * 0.5, p[1] - n.y * thick * 0.5))
    prism(outer + inner[::-1], -half_w, half_w, mat, bevel, 1)


W = 0.0135                       # half the slide's width
BORE = 0.026
# ---- the slide: flat sides, a chamfered top, the front cut back under the muzzle
prism([(-0.118, 0.0125), (0.068, 0.0125), (0.068, 0.0365), (0.064, 0.0395), (-0.114, 0.0395), (-0.118, 0.0365)], -W, W, "slide", 0.0018, 2)
box((0.0675, -W * 0.82, 0.014), (0.0690, W * 0.82, 0.037), "control", 0.0005)                  # the slide's back plate
for s in (-1, 1):                # serrations: seven slanted ribs behind, four in front, on both sides
    for k in range(7):
        x = 0.030 + k * 0.0048
        box((x, s * W - 0.0004 if s > 0 else s * W - 0.0006, 0.016), (x + 0.0022, s * W + 0.0006 if s > 0 else s * W + 0.0004, 0.037), "slide", 0.0003, 1, shear=0.22)
    for k in range(4):
        x = -0.104 + k * 0.0048
        box((x, s * W - 0.0004 if s > 0 else s * W - 0.0006, 0.016), (x + 0.0022, s * W + 0.0006 if s > 0 else s * W + 0.0004, 0.037), "slide", 0.0003, 1, shear=0.22)
# the ejection port: the barrel's hood seen in it - on the top and down the right side
box((-0.030, -0.0040, 0.0390), (0.012, W + 0.0003, 0.0401), "steel", 0.0004)
box((-0.030, W - 0.0006, 0.0270), (0.012, W + 0.0004, 0.0395), "steel", 0.0004)
box((-0.006, W + 0.0002, 0.0235), (0.012, W + 0.0009, 0.0262), "control", 0.0003)               # the extractor
# ---- the barrel's end, its bore, the guide rod's plug
tube((-0.1195, 0.0, BORE), (1, 0, 0), 0.0068, 0.005, "steel", 20)
tube((-0.1222, 0.0, BORE), (1, 0, 0), 0.0046, 0.0006, "bore", 14)
tube((-0.1175, 0.0, 0.0165), (1, 0, 0), 0.0036, 0.0030, "control", 12)
# ---- the sights: a rear notch between two posts, a front post; three dots toward the eye
for s in (-1, 1):
    box((0.050, s * 0.0085 - 0.0030, 0.0393), (0.062, s * 0.0085 + 0.0030, 0.0452), "control", 0.0006)
    tube((0.0622, s * 0.0085, 0.0428), (1, 0, 0), 0.0012, 0.0004, "dot", 8)
box((0.050, -0.0100, 0.0393), (0.062, 0.0100, 0.0418), "control", 0.0005)
prism([(-0.110, 0.0393), (-0.101, 0.0393), (-0.101, 0.0450), (-0.105, 0.0450)], -0.0022, 0.0022, "control", 0.0004, 1)
tube((-0.1008, 0.0, 0.0428), (1, 0, 0), 0.0012, 0.0004, "dot", 8)
# ---- the frame: the dust cover with a rail of three slots, the trigger's housing, the beavertail
prism([(-0.108, 0.0128), (0.064, 0.0128), (0.072, 0.0090), (0.074, 0.0030), (0.066, -0.0040), (-0.040, -0.0040), (-0.046, 0.0010), (-0.104, 0.0010), (-0.108, 0.0040)],
      -W * 0.98, W * 0.98, "frame", 0.0014, 2)
for k in range(3):
    x = -0.098 + k * 0.014
    box((x, -W * 1.04, -0.0012), (x + 0.0085, W * 1.04, 0.0030), "frame", 0.0005)
# ---- the grip: raked back, a swell at the palm, finger grooves hinted at the front strap; a flared magazine well
GH = 0.094
rake = 0.30                      # x per metre down
def gx(x, z):
    return x + rake * (-0.004 - z)
front = [(0.014, -0.004), (0.011, -0.022), (0.0135, -0.040), (0.011, -0.058), (0.0135, -0.076), (0.012, -GH)]
back = [(0.062, -GH), (0.066, -0.072), (0.0675, -0.046), (0.064, -0.022), (0.066, -0.004)]
prism([(gx(x, z), z) for x, z in front + back], -0.0142, 0.0142, "frame", 0.0042, 3)
for s in (-1, 1):                # the grip's side panels, a little proud
    pan = [(0.021, -0.016), (0.057, -0.016), (0.060, -0.046), (0.057, -0.084), (0.021, -0.084)]
    prism([(gx(x, z), z) for x, z in pan], s * 0.0142 - 0.0006, s * 0.0142 + 0.0008, "grip", 0.0005, 1)
    for k in range(6):           # ... with six ribs across each
        z = -0.026 - k * 0.010
        box((gx(0.025, z), s * 0.0150 - 0.0004, z), (gx(0.055, z), s * 0.0150 + 0.0005, z + 0.0032), "grip", 0.0003)
prism([(gx(x, z), z) for x, z in ((0.009, -GH + 0.002), (0.065, -GH + 0.002), (0.067, -GH - 0.004), (0.007, -GH - 0.004))], -0.0155, 0.0155, "control", 0.0012, 2)   # the magazine's floor plate
# ---- the trigger guard and the trigger
strip([(-0.040, -0.004), (-0.044, -0.012), (-0.043, -0.026), (-0.036, -0.0355), (-0.022, -0.039), (-0.006, -0.039), (0.008, -0.036), (gx(0.013, -0.030), -0.030)],
      0.0062, 0.0042, "frame", 0.0010)
strip([(-0.012, -0.003), (-0.0155, -0.012), (-0.0165, -0.021), (-0.0135, -0.029)], 0.0036, 0.0050, "control", 0.0008)
# ---- the controls on the left: the slide stop, the take-down tab, the magazine release
prism([(-0.024, 0.0075), (0.012, 0.0075), (0.016, 0.0100), (0.012, 0.0122), (-0.024, 0.0112)], -W - 0.0016, -W + 0.0004, "control", 0.0005, 1)
box((-0.046, -W - 0.0012, 0.0040), (-0.036, -W + 0.0004, 0.0080), "control", 0.0004)
tube((0.006, -0.0150, -0.0125), (0, 1, 0), 0.0042, 0.0026, "control", 12)
box((-0.046, W - 0.0004, 0.0040), (-0.036, W + 0.0012, 0.0080), "control", 0.0004)

bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=1e-6)
me = bpy.data.meshes.new("P11")
bm.to_mesh(me); bm.free()
for k in ORDER:
    me.materials.append(MAT[k])
ob = bpy.data.objects.new("P11", me)
bpy.context.scene.collection.objects.link(ob)
bpy.context.view_layer.objects.active = ob; ob.select_set(True)
es = ob.modifiers.new("split", "EDGE_SPLIT"); es.split_angle = math.radians(38.0)


def tris(o):
    dg = bpy.context.evaluated_depsgraph_get()
    m = o.evaluated_get(dg).to_mesh()
    n = sum(len(p.vertices) - 2 for p in m.polygons)
    o.evaluated_get(dg).to_mesh_clear()
    return n


def export(name):
    bpy.ops.export_scene.gltf(filepath=os.path.join(OUT, name), export_format="GLB", export_apply=True, export_yup=True, use_selection=True,
                              export_animations=False, export_materials="EXPORT")
    print(f"[pistol] {name}: {tris(ob)} triangles")


export("pistol.glb")
dec = ob.modifiers.new("dec", "DECIMATE"); dec.ratio = 0.30
bpy.ops.object.modifier_move_to_index(modifier="dec", index=0)
export("pistol_lod1.glb")
ob.modifiers.remove(dec)
lo = Vector((min(v.co[i] for v in me.vertices) for i in range(3))); hi = Vector((max(v.co[i] for v in me.vertices) for i in range(3)))
c = (lo + hi) / 2
rel = lambda p: tuple(round(x, 4) for x in (Vector(p) - c))
print(f"[pistol] box {tuple(round(x, 4) for x in lo)} .. {tuple(round(x, 4) for x in hi)}; longest side {max(hi - lo):.4f} m")
print(f"[pistol] from the box's centre (x back, y right, z up): grip middle {rel((gx(0.039, -0.050), 0.0, -0.050))}, muzzle {rel((-0.122, 0.0, BORE))}, "
      f"rear sight {rel((0.062, 0.0, 0.0445))}, trigger {rel((-0.016, 0.0, -0.018))}, slide's rear {rel((0.069, 0.0, BORE))}")
if "--picture" in sys.argv:      # (a look at it: three views, workbench)
    sc = bpy.context.scene
    for k, m in MAT.items():
        m.diffuse_color = (*[x ** (1 / 2.2) * 1.6 + 0.02 for x in COL[k]], 1.0)
    sc.render.engine = "BLENDER_WORKBENCH"; sc.display.shading.light = "STUDIO"; sc.display.shading.color_type = "MATERIAL"
    sc.display.shading.show_cavity = True
    sc.world = bpy.data.worlds.new("w"); sc.world.color = (0.55, 0.56, 0.58)
    cam = bpy.data.objects.new("c", bpy.data.cameras.new("c")); sc.collection.objects.link(cam); sc.camera = cam
    cam.data.type = "ORTHO"; cam.data.ortho_scale = 0.26
    sc.render.resolution_x, sc.render.resolution_y = 900, 640
    pic = sys.argv[sys.argv.index("--picture") + 1]
    for i, (az, el) in enumerate(((180, 0), (0, 0), (215, 25), (305, 20), (90, 10))):
        a, e = math.radians(az), math.radians(el)
        d = Vector((math.sin(a) * math.cos(e), -math.cos(a) * math.cos(e), math.sin(e)))
        cam.location = c + d * 2.0
        cam.rotation_euler = d.to_track_quat("Z", "Y").to_euler()
        sc.render.filepath = pic.replace(".png", f"_{i}.png")
        bpy.ops.render.render(write_still=True)
