# Portraits for the award posters in the airfield's operations corridor (make_award_posters.ps1
# turns each into a poster; make_poster_atlas.ps1 packs them under the station's posters).
#
#   "C:\Program Files\Blender Foundation\Blender 5.3\blender.exe" -b --python tools/airfield/make_award_portraits.py -- C:\Users\gillis\dev\mh_assets
#
# Writes tools/airfield/award/portrait_NN.png (720 x 760): twelve people of the base - men and
# women, young and older, of several origins - in a dark dress uniform with a white shirt, head
# and shoulders, lit as a studio portrait (a soft key from the front left, a fill, a rim from
# behind) against a dark blue backdrop. All invented people; deterministic (no random numbers).
import bpy
import math
import os
import sys
from mathutils import Vector

argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
ASSETS = os.path.abspath(argv[0]) if argv else r"C:\Users\gillis\dev\mh_assets"
ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
OUT = os.path.join(ROOT, "tools", "airfield", "award")
ONLY = [int(a) for a in argv[1].split(",")] if len(argv) > 1 else None
os.makedirs(OUT, exist_ok=True)

if "bl_ext.blender_org.mpfb" not in bpy.context.preferences.addons:
    bpy.ops.preferences.addon_enable(module="bl_ext.blender_org.mpfb")
from bl_ext.blender_org.mpfb.services.humanservice import HumanService
from bl_ext.blender_org.mpfb.services.targetservice import TargetService


def log(*a):
    print("[award]", *a, flush=True)


def asset(*parts):
    p = os.path.join(ASSETS, *parts)
    if not os.path.exists(p):
        raise IOError("missing asset: " + p)
    return p


# gender 1 man / 0 woman, age (0.5 ~ 25, 1 ~ 90), origin (asian, caucasian, african), hair, brow, skin
PEOPLE = [
    dict(g=1.0, age=0.52, race=(0.0, 1.0, 0.0), hair="short02", brow="eyebrow001", skin="young_caucasian_male"),
    dict(g=0.0, age=0.50, race=(0.0, 0.1, 0.9), hair="ponytail01", brow="eyebrow009", skin="young_african_female"),
    dict(g=1.0, age=0.72, race=(0.0, 0.9, 0.1), hair="short04", brow="eyebrow006", skin="middleage_caucasian_male"),
    dict(g=0.0, age=0.56, race=(1.0, 0.0, 0.0), hair="ponytail01", brow="eyebrow006", skin="young_asian_female"),
    dict(g=1.0, age=0.46, race=(0.0, 0.05, 0.95), hair="short01", brow="eyebrow006", skin="young_african_male"),
    dict(g=0.0, age=0.68, race=(0.0, 1.0, 0.0), hair="ponytail01", brow="eyebrow001", skin="middleage_caucasian_female"),
    dict(g=1.0, age=0.60, race=(0.9, 0.1, 0.0), hair="short03", brow="eyebrow009", skin="middleage_asian_male"),
    dict(g=0.0, age=0.47, race=(0.0, 0.9, 0.1), hair="bob02", brow="eyebrow009", skin="young_caucasian_female"),
    dict(g=1.0, age=0.84, race=(0.0, 0.85, 0.15), hair=None, brow="eyebrow001", skin="old_caucasian_male"),
    dict(g=0.0, age=0.62, race=(0.1, 0.3, 0.6), hair="braid01", brow="eyebrow006", skin="middleage_african_female"),
    dict(g=1.0, age=0.55, race=(0.25, 0.6, 0.15), hair="short02", brow="eyebrow006", skin="middleage_caucasian_male"),
    dict(g=0.0, age=0.52, race=(0.0, 0.95, 0.05), hair="long01", brow="eyebrow001", skin="young_caucasian_female"),
]


def material(name, rgb, rough=0.5, metal=0.0):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    b = m.node_tree.nodes.get("Principled BSDF")
    b.inputs["Base Color"].default_value = (*rgb, 1.0)
    b.inputs["Roughness"].default_value = rough
    b.inputs["Metallic"].default_value = metal
    return m


def make_person(i, p):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    macro = TargetService.get_default_macro_info_dict()
    macro.update({"gender": p["g"], "age": p["age"], "muscle": 0.55, "weight": 0.5, "proportions": 0.62, "height": 0.55})
    macro["race"] = {"asian": p["race"][0], "caucasian": p["race"][1], "african": p["race"][2]}
    hm = HumanService.create_human(mask_helpers=True, detailed_helpers=True, extra_vertex_groups=True, feet_on_ground=True,
                                   scale=0.1, macro_detail_dict=macro)
    HumanService.set_character_skin(asset("skins", p["skin"], p["skin"] + ".mhmat"), hm, skin_type="GAMEENGINE", material_instances=False)

    def add(kind, *parts):
        return HumanService.add_mhclo_asset(asset(*parts), hm, asset_type=kind, subdiv_levels=0, material_type="GAMEENGINE")
    global EYES
    EYES = add("Eyes", "eyes", "low-poly", "low-poly.mhclo")
    add("Eyebrows", "eyebrows", p["brow"], p["brow"] + ".mhclo")
    add("Eyelashes", "eyelashes", "eyelashes01", "eyelashes01.mhclo")
    hair = add("Hair", "hair", p["hair"], p["hair"] + ".mhclo") if p["hair"] else None
    # (hair, brows and lashes are cards: their texture's alpha is the strand - dithered, so the
    #  cards' empty parts are not drawn; without it they rendered as white streaks)
    for o in bpy.data.objects:
        for m in (o.data.materials if o.type == "MESH" else []):
            if m is None or o == hm: continue
            try: m.surface_render_method = "DITHERED"
            except Exception: pass
            try: m.blend_method = "HASHED"
            except Exception: pass
    suit = add("Clothes", "clothes", "male_casualsuit05", "male_casualsuit05.mhclo")
    # the dress uniform: a dark navy jacket over a white shirt (the suit's own textures replaced by
    # two plain materials, the shirt where the suit's texture was light)
    if suit is not None:
        navy = material("uniform", (0.006, 0.010, 0.032), 0.7)
        suit.data.materials.clear()
        suit.data.materials.append(navy)
    return hm


def frame_and_render(i, hm):
    scene = bpy.context.scene
    # (framed by the eyes - the object MPFB made for them: exact for everybody)
    ez = [(EYES.matrix_world @ v.co).z for v in EYES.data.vertices]
    eye_z = sum(ez) / len(ez)
    top = eye_z + 0.12
    target = Vector((0.0, 0.0, top - 0.27))
    cam = bpy.data.objects.new("cam", bpy.data.cameras.new("cam"))
    scene.collection.objects.link(cam)
    cam.location = Vector((0.18, -1.50, top - 0.12))
    d = target - cam.location
    cam.rotation_euler = d.to_track_quat("-Z", "Y").to_euler()
    cam.data.lens = 85
    scene.camera = cam

    def area(name, loc, energy, size, color=(1.0, 1.0, 1.0)):
        l = bpy.data.lights.new(name, "AREA")
        l.energy = energy; l.size = size; l.color = color
        o = bpy.data.objects.new(name, l)
        o.location = loc
        o.rotation_euler = (Vector((0.0, 0.0, eye_z)) - Vector(loc)).to_track_quat("-Z", "Y").to_euler()
        scene.collection.objects.link(o)
    area("key", (-1.1, -1.3, eye_z + 0.7), 70.0, 1.2, (1.0, 0.95, 0.88))
    area("fill", (1.3, -1.2, eye_z + 0.1), 18.0, 1.5, (0.85, 0.9, 1.0))
    area("rim", (0.6, 1.2, eye_z + 0.6), 55.0, 0.8, (0.8, 0.88, 1.0))
    # the backdrop: a dark blue, lighter behind the head
    bg = bpy.data.objects.new("bg", bpy.data.meshes.new("bg"))
    bg.data.from_pydata([(-3, 1.2, eye_z - 2), (3, 1.2, eye_z - 2), (3, 1.2, eye_z + 2), (-3, 1.2, eye_z + 2)], [], [(0, 1, 2, 3)])
    bg.data.materials.append(material("backdrop", (0.02, 0.035, 0.08), 0.9))
    scene.collection.objects.link(bg)
    area("bglight", (0.0, 0.6, eye_z + 0.2), 22.0, 0.9, (0.55, 0.7, 1.0))
    world = bpy.data.worlds.new("w"); world.use_nodes = True
    world.node_tree.nodes["Background"].inputs[0].default_value = (0.02, 0.025, 0.04, 1.0)
    scene.world = world
    for eng in ("BLENDER_EEVEE_NEXT", "BLENDER_EEVEE", "CYCLES"):
        try:
            scene.render.engine = eng
            break
        except Exception:
            continue
    scene.render.resolution_x = 720
    scene.render.resolution_y = 760
    scene.render.film_transparent = False
    scene.view_settings.view_transform = "AgX" if "AgX" in [t.identifier for t in scene.view_settings.bl_rna.properties["view_transform"].enum_items] else "Filmic"
    scene.render.filepath = os.path.join(OUT, "portrait_%02d.png" % i)
    bpy.ops.render.render(write_still=True)
    log("portrait", i, "->", scene.render.filepath)


for i, p in enumerate(PEOPLE):
    if ONLY is not None and i not in ONLY:
        continue
    hm = make_person(i, p)
    frame_and_render(i, hm)
log("done")
