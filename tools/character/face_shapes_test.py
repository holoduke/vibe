# Face shapes GO/NO-GO test (2026-12-07): one of our NPC heads, as make_people.py makes it (an MPFB human
# with a FACES entry's age / origin / build / face targets; the low-poly eyes the game uses), with the
# 52 ARKit-style face units of MakeHuman's "faceunits01" pack and the 15 visemes of "visemes02" loaded as
# shape keys, teeth and tongue fitted, rendered close up. Nothing here is written for the game.
#
#   blender -b --python tools/character/face_shapes_test.py -- <mh_assets> <face_packs> <out_dir> [face_index]
#
# <face_packs>: the unpacked packs (https://files.makehumancommunity.org/functional/<pack>.zip):
#   <face_packs>/faceunits01/targets/faceunits/*.target, <face_packs>/visemes02/targets/visemes/*.target
# Writes <out_dir>/face_shapes_sheet.png (the labelled sheet), face_mesh_detail.png (the mesh as the
# game has it against a subdivided one, with wires) and face_shape_<name>.png per tile.
import bpy
import math
import os
import sys
import numpy as np
from mathutils import Vector

argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
ASSETS, PACKS, OUT = (os.path.abspath(a) for a in argv[:3])
FACE = int(argv[3]) if len(argv) > 3 else 5
os.makedirs(OUT, exist_ok=True)

if "bl_ext.blender_org.mpfb" not in bpy.context.preferences.addons:
    bpy.ops.preferences.addon_enable(module="bl_ext.blender_org.mpfb")
from bl_ext.blender_org.mpfb.services.humanservice import HumanService
from bl_ext.blender_org.mpfb.services.targetservice import TargetService
from bl_ext.blender_org.mpfb.services.faceservice import FaceService
from bl_ext.blender_org.mpfb.services.locationservice import LocationService


def log(*a):
    print("[face]", *a, flush=True)


def asset(*parts):
    p = os.path.join(ASSETS, *parts)
    if not os.path.exists(p):
        raise IOError("missing asset: " + p)
    return p


# the same people as make_people.py FACES (5: mixed origin, thirties, strong jaw; 8: a young woman)
FACES = {
    5: dict(age=0.60, muscle=0.8, weight=0.58, race=(0.1, 0.45, 0.45), brow="eyebrow006",
            skin="young_caucasian_male", targets={"chin/chin-width-incr": 0.5, "chin/chin-prominent-incr": 0.4, "head/head-square": 0.4}),
    8: dict(gender=0.0, age=0.46, muscle=0.45, weight=0.42, race=(0.0, 1.0, 0.0), brow="eyebrow009",
            skin="young_caucasian_female", targets={"head/head-oval": 0.5}),
}
spec = FACES[FACE]
TARGETS = LocationService.get_mpfb_data("targets")

bpy.ops.wm.read_factory_settings(use_empty=True)
macro = TargetService.get_default_macro_info_dict()
macro.update({"gender": spec.get("gender", 1.0), "age": spec["age"], "muscle": spec["muscle"], "weight": spec["weight"],
              "proportions": 0.62, "height": 0.62})
macro["race"] = {"asian": spec["race"][0], "caucasian": spec["race"][1], "african": spec["race"][2]}
hm = HumanService.create_human(mask_helpers=True, detailed_helpers=True, extra_vertex_groups=True, feet_on_ground=True,
                               scale=0.1, macro_detail_dict=macro)
for t, w in spec["targets"].items():
    TargetService.load_target(hm, os.path.join(TARGETS, t + ".target.gz"), weight=w)
TargetService.bake_targets(hm)
log("basemesh", len(hm.data.vertices), "vertices,", len(hm.data.polygons), "faces")

# skin: MakeHuman's own texture (2048 for the whole body), MPFB's SSS material - a better skin than the game's
HumanService.set_character_skin(asset("skins", spec["skin"], spec["skin"] + ".mhmat"), hm, skin_type="ENHANCED_SSS",
                                material_instances=False)


def add(kind, *parts, mat="MAKESKIN"):
    o = HumanService.add_mhclo_asset(asset(*parts), hm, asset_type=kind, subdiv_levels=0, material_type=mat)
    log("added", kind, parts[-1], "->", o.name if o else None, len(o.data.vertices) if o else 0, "vertices")
    return o


eyes = add("Eyes", "eyes", "low-poly", "low-poly.mhclo")
brow = add("Eyebrows", "eyebrows", spec["brow"], spec["brow"] + ".mhclo")
lash = add("Eyelashes", "eyelashes", "eyelashes01", "eyelashes01.mhclo")
teeth = add("Teeth", "teeth", "teeth_base", "teeth_base.mhclo")
tongue = add("Tongue", "tongue", "tongue01", "tongue01.mhclo")

# ---- the face shape packs as shape keys on the base mesh, then carried to eyes, lashes, teeth, tongue ----
names = []
for pack, sub in (("faceunits01", "faceunits"), ("visemes02", "visemes")):
    d = os.path.join(PACKS, pack, "targets", sub)
    if not os.path.isdir(d):
        log("MISSING pack", d)
        continue
    for f in sorted(os.listdir(d)):
        if f.endswith(".target"):
            n = f[:-7]
            TargetService.load_target(hm, os.path.join(d, f), weight=0.0, name=n)
            names.append(n)
log("loaded", len(names), "face shape keys")
# (FaceService.interpolate_targets finds a child's .mhclo through MPFB's asset roots, which do not hold
#  our asset folder: the same interpolation here, with the paths we know)
from bl_ext.blender_org.mpfb.entities.clothes.mhclo import Mhclo
MHCLO = {}


def carry_keys(child, mhclo_path):
    m = Mhclo()
    m.load(mhclo_path)
    kb0 = hm.data.shape_keys.key_blocks
    base = np.empty(len(hm.data.vertices) * 3, np.float32)
    kb0[0].data.foreach_get("co", base)
    base = base.reshape(-1, 3)
    idx = sorted(i for i in m.verts if i < len(child.data.vertices))
    vv = np.array([m.verts[i]["verts"] for i in idx], np.int64)
    ww = np.array([m.verts[i]["weights"] for i in idx], np.float32)
    if not child.data.shape_keys:
        child.shape_key_add(name="Basis", from_mix=False)
    cb = np.empty(len(child.data.vertices) * 3, np.float32)
    child.data.shape_keys.key_blocks[0].data.foreach_get("co", cb)
    cb = cb.reshape(-1, 3)
    made = 0
    for n in names:
        co = np.empty(len(hm.data.vertices) * 3, np.float32)
        kb0[n].data.foreach_get("co", co)
        d = co.reshape(-1, 3) - base
        off = (d[vv] * ww[..., None]).sum(axis=1)
        if np.abs(off).max() < 1e-5:
            continue
        k = child.shape_key_add(name=n, from_mix=False)
        out = cb.copy()
        out[idx] += off
        k.data.foreach_set("co", out.ravel())
        made += 1
    log(child.name, "carries", made, "face keys")


for o, p in ((eyes, ("eyes", "low-poly", "low-poly.mhclo")), (brow, ("eyebrows", spec["brow"], spec["brow"] + ".mhclo")),
             (lash, ("eyelashes", "eyelashes01", "eyelashes01.mhclo")), (teeth, ("teeth", "teeth_base", "teeth_base.mhclo")),
             (tongue, ("tongue", "tongue01", "tongue01.mhclo"))):
    if o:
        carry_keys(o, asset(*p))
for o in (eyes, brow, lash, teeth, tongue):
    if o and o.data.shape_keys:
        log(o.name, "got", len(o.data.shape_keys.key_blocks) - 1, "shape keys")

# how many vertices each key moves (data size for the game)
kb = hm.data.shape_keys.key_blocks
basis = np.empty(len(hm.data.vertices) * 3, np.float32)
kb[0].data.foreach_get("co", basis)
moved_any = np.zeros(len(hm.data.vertices), bool)
total = 0
for n in names:
    co = np.empty_like(basis)
    kb[n].data.foreach_get("co", co)
    d = np.linalg.norm((co - basis).reshape(-1, 3), axis=1) > 1e-5
    moved_any |= d
    total += int(d.sum())
log("face keys move %d distinct vertices; %d (key, vertex) deltas in all" % (int(moved_any.sum()), total))
head_g = hm.vertex_groups.get("head")

# ---- the stage: camera on the face, three lights, grey backdrop ----
sc = bpy.context.scene
try:
    sc.render.engine = "BLENDER_EEVEE_NEXT"
except TypeError:
    sc.render.engine = "BLENDER_EEVEE"
sc.render.resolution_x = sc.render.resolution_y = 560
sc.render.film_transparent = False
sc.view_settings.view_transform = "AgX"
world = bpy.data.worlds.new("w")
sc.world = world
world.use_nodes = True
world.node_tree.nodes["Background"].inputs[0].default_value = (0.16, 0.17, 0.19, 1.0)
world.node_tree.nodes["Background"].inputs[1].default_value = 0.6

ew = [eyes.matrix_world @ v.co for v in eyes.data.vertices]
eye_c = sum(ew, Vector()) / len(ew)
face_c = eye_c + Vector((0.0, -0.01, -0.035))       # between the eyes and the mouth
log("eyes at", tuple(round(c, 3) for c in eye_c))


def look_at(obj, target):
    d = target - obj.location
    obj.rotation_euler = d.to_track_quat("-Z", "Y").to_euler()


cam_data = bpy.data.cameras.new("cam")
cam_data.lens = 85
cam = bpy.data.objects.new("cam", cam_data)
sc.collection.objects.link(cam)
sc.camera = cam
cam.location = face_c + Vector((0.07, -0.47, 0.02))       # MakeHuman faces -y
look_at(cam, face_c)
cam_data.dof.use_dof = False


def light(name, kind, loc, energy, size, col=(1, 1, 1)):
    ld = bpy.data.lights.new(name, kind)
    ld.energy = energy
    ld.color = col
    if kind == "AREA":
        ld.size = size
    o = bpy.data.objects.new(name, ld)
    sc.collection.objects.link(o)
    o.location = face_c + Vector(loc)
    look_at(o, face_c)
    return o


light("key", "AREA", (-0.55, -0.65, 0.35), 60.0, 0.6, (1.0, 0.95, 0.88))
light("fill", "AREA", (0.7, -0.6, 0.0), 14.0, 0.9, (0.85, 0.9, 1.0))
light("rim", "AREA", (0.3, 0.6, 0.4), 40.0, 0.4)

# a label in the picture's bottom edge (a text object just in front of the camera)
tmat = bpy.data.materials.new("label")
tmat.use_nodes = True
nt = tmat.node_tree
nt.nodes.clear()
em = nt.nodes.new("ShaderNodeEmission")
em.inputs[0].default_value = (1, 1, 1, 1)
em.inputs[1].default_value = 3.0
outn = nt.nodes.new("ShaderNodeOutputMaterial")
nt.links.new(em.outputs[0], outn.inputs[0])
td = bpy.data.curves.new("label", "FONT")
td.size = 0.0036
td.align_x = "CENTER"
label = bpy.data.objects.new("label", td)
label.data.materials.append(tmat)
sc.collection.objects.link(label)
label.parent = cam
label.location = (0.0, -0.0292, -0.15)
# (a black strip under it: readable over skin)
bmat = bpy.data.materials.new("strip")
bmat.use_nodes = True
bmat.node_tree.nodes.clear()
be = bmat.node_tree.nodes.new("ShaderNodeEmission")
be.inputs[0].default_value = (0.0, 0.0, 0.0, 1)
bo = bmat.node_tree.nodes.new("ShaderNodeOutputMaterial")
bmat.node_tree.links.new(be.outputs[0], bo.inputs[0])
bpy.ops.mesh.primitive_plane_add(size=1.0)
strip = bpy.context.active_object
strip.data.materials.append(bmat)
strip.parent = cam
strip.location = (0.0, -0.0285, -0.1502)
strip.scale = (0.08, 0.0068, 1.0)

# keys
def set_keys(w):
    for k in kb[1:]:
        k.value = 0.0
    for o in (eyes, brow, lash, teeth, tongue):
        if o and o.data.shape_keys:
            for k in o.data.shape_keys.key_blocks[1:]:
                k.value = 0.0
    for n, v in w.items():
        for o in (hm, eyes, brow, lash, teeth, tongue):
            if o and o.data.shape_keys and n in o.data.shape_keys.key_blocks:
                o.data.shape_keys.key_blocks[n].value = v


def both(stem, v):
    return {stem + "Left": v, stem + "Right": v}


SHAPES = [
    ("neutral", {}),
    ("jawOpen", {"jawOpen": 0.8}),
    ("ah", {"jawOpen": 0.55, "mouthLowerDownLeft": 0.35, "mouthLowerDownRight": 0.35, "mouthUpperUpLeft": 0.15, "mouthUpperUpRight": 0.15}),
    ("oo (funnel+pucker)", {"mouthFunnel": 0.65, "mouthPucker": 0.55, "jawOpen": 0.12}),
    ("ee (stretch+smile)", dict(both("mouthStretch", 0.8), **both("mouthSmile", 0.45), jawOpen=0.1)),
    ("mm (close+press)", dict(both("mouthPress", 0.6), mouthClose=0.15, jawOpen=0.15)),
    ("f/v (roll lower)", dict(mouthRollLower=0.75, **both("mouthUpperUp", 0.25), jawOpen=0.08)),
    ("smile", dict(both("mouthSmile", 1.0), **both("cheekSquint", 0.6), **both("eyeSquint", 0.2))),
    ("frown", dict(both("mouthFrown", 0.8), **both("browDown", 0.6), mouthShrugLower=0.3)),
    ("brows up", dict(browInnerUp=0.9, **both("browOuterUp", 0.8), **both("eyeWide", 0.3))),
    ("blink", both("eyeBlink", 1.0)),
    ("jawOpen, no teeth (game now)", {"jawOpen": 0.8}),
    ("viseme aa", {"viseme_aa": 1.0}),
    ("viseme O", {"viseme_O": 1.0}),
    ("viseme U", {"viseme_U": 1.0}),
    ("viseme E", {"viseme_E": 1.0}),
    ("viseme PP", {"viseme_PP": 1.0}),
    ("viseme FF", {"viseme_FF": 1.0}),
]

tiles = []
for name, w in SHAPES:
    set_keys(w)
    no_mouth = "no teeth" in name
    for o in (teeth, tongue):
        if o:
            o.hide_render = no_mouth
    td.body = name
    fn = os.path.join(OUT, "face_shape_%s.png" % "".join(c if c.isalnum() else "_" for c in name)[:40])
    sc.render.filepath = fn
    bpy.ops.render.render(write_still=True)
    tiles.append(fn)
    log("rendered", name)
for o in (teeth, tongue):
    if o:
        o.hide_render = False


def sheet(files, cols, path):
    imgs = []
    for f in files:
        im = bpy.data.images.load(f)
        w, h = im.size
        px = np.empty(w * h * 4, np.float32)
        im.pixels.foreach_get(px)
        imgs.append(px.reshape(h, w, 4))
        bpy.data.images.remove(im)
    h, w = imgs[0].shape[:2]
    rows = (len(imgs) + cols - 1) // cols
    big = np.ones((rows * h, cols * w, 4), np.float32)
    for i, px in enumerate(imgs):
        r, c = i // cols, i % cols
        big[(rows - 1 - r) * h:(rows - r) * h, c * w:(c + 1) * w] = px       # (Blender's rows are bottom first)
    out = bpy.data.images.new("sheet", cols * w, rows * h, alpha=True)
    out.pixels.foreach_set(big.ravel())
    out.filepath_raw = path
    out.file_format = "PNG"
    out.save()
    log("wrote", path)


sheet(tiles, 6, os.path.join(OUT, "face_shapes_sheet.png"))

# ---- mesh detail: the game's mesh (wires) against a subdivided face, at "ah" and "oo" ----
wmat = bpy.data.materials.new("wire")
wmat.use_nodes = True
wmat.node_tree.nodes.clear()
e2 = wmat.node_tree.nodes.new("ShaderNodeEmission")
e2.inputs[0].default_value = (0.02, 0.02, 0.02, 1)
o2 = wmat.node_tree.nodes.new("ShaderNodeOutputMaterial")
wmat.node_tree.links.new(e2.outputs[0], o2.inputs[0])
wire = hm.modifiers.new("wire", "WIREFRAME")
wire.thickness = 0.00035
wire.use_replace = False
wire.use_even_offset = False
hm.data.materials.append(wmat)
wire.material_offset = len(hm.data.materials) - 1
cam.location = face_c + Vector((0.05, -0.30, -0.03))
look_at(cam, face_c + Vector((0, 0, -0.02)))
detail = []
# rows: the game's mesh with its wires / the game's mesh shaded / subdivided twice (the option), shaded
for row in ("wires", "game", "sub2"):
    wire.show_render = row == "wires"
    sm = None
    if row == "sub2":
        sm = hm.modifiers.new("sub", "SUBSURF")
        sm.levels = sm.render_levels = 2
    for name, w in (("ah", SHAPES[2][1]), ("oo", SHAPES[3][1]), ("smile", SHAPES[7][1])):
        set_keys(w)
        td.body = "%s - %s" % (name, {"wires": "game mesh, wires", "game": "game mesh", "sub2": "subdivided x2"}[row])
        fn = os.path.join(OUT, "face_detail_%s_%s.png" % (row, name))
        sc.render.filepath = fn
        bpy.ops.render.render(write_still=True)
        detail.append(fn)
    if sm:
        hm.modifiers.remove(sm)
sheet(detail, 3, os.path.join(OUT, "face_mesh_detail.png"))
# vertices in the face region (the mesh between brows and chin, in front of the ears): the size of a face-only subdivision
fv = [v for v in hm.data.vertices if (hm.matrix_world @ v.co).z > eye_c.z - 0.14 and (hm.matrix_world @ v.co).y < eye_c.y + 0.06]
log("face-front vertices of the base mesh (helpers included):", len(fv))
# (the head's share of the base mesh: what a game file for the face carries)
if head_g:
    gi = head_g.index
    nhead = sum(1 for v in hm.data.vertices if any(g.group == gi and g.weight > 0.5 for g in v.groups))
    log("vertices following the head bone (w > 0.5):", nhead)
bpy.ops.wm.save_as_mainfile(filepath=os.path.join(OUT, "face_shapes_test.blend"))
log("done")
