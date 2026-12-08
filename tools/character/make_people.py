# Builds everybody the game draws as a person - the player's soldier and the variety of people
# the NPC engine shows (docs/ARCHITECTURE.md "People who look like people") - and writes them
# for the game in one go, all on the soldier's skeleton and into one texture atlas.
#
#   blender -b <out_dir>/soldier.blend --python tools/character/make_people.py -- <mh_assets_dir> <game_assets_dir>/character
#
# soldier.blend is what make_soldier.py writes (the soldier, rigged; the canonical skeleton).
# Writes into <game_assets_dir>/character:
#   soldier_fp*.qchar, soldier_head*.qchar   the player's soldier, as before (three levels each)
#   people_body_<outfit>*.qchar             the other outfits, on the soldier's own body
#   people_head_<n>*.qchar                  faces: other builds, ages and origins, no headgear
#   people_hair_<n>*.qchar                  a head's longer hair (cards; only where it has some)
#   people_helmet*.qchar, people_cap*.qchar the headgear, apart
#   soldier_atlas.jpg + soldier_atlas_alpha.png   colour, and the coverage of hair cards / the iris
#   people_atlas_n.png                      the atlas' normal maps (garments' own, skin), half size (2026-12-07)
#   people_face.jpg + people_face_n.jpg     the faces at the skin pictures' full resolution, teeth, tongue,
#                                           eyelashes; their relief, roughness, cavity (section 4b)
# (export_fp.py did the first two before 2026-11-27; it is replaced by this file.)
#
# HOW A FILE KNOWS WHAT IT IS. Each vertex's texture coordinate u carries a REGION in its whole
# part: u = region * 4 + u_atlas (cube.frag "People": the shading of each). Regions:
#   0 plain (as the atlas has it)   1 skin   2 camouflage (x the unit's shade)   3 top garment
#   4 bottom garment   5 hair card   6 brow card   7 eye   8 gear (x the unit's shade)   9 shoes
#   10 in the face texture (people_face.jpg): teeth, tongue, eyelashes (2026-12-07)
# Skin, garments to be tinted, hair and the iris are stored NORMALISED: a linear value of 0.5 is
# the tile's mean, the colour is the person's (the look block, player_body.cpp people_look).
#
# A FACE OF ANOTHER PERSON ON THE SAME SKELETON. Every MakeHuman base mesh has the same vertices.
# A face is made as a whole other human (MPFB: age, origin, build, face targets), and its head
# is put on the soldier: the vertices that follow the head take the other's places, those of the
# neck keep the soldier's (blended between), so every head fits every body at the collar. The
# weights are the soldier's, vertex for vertex. Eyes, brows and hair are fitted to that face.
import bpy
import bmesh
import math
import numpy as np
import os
import struct
import sys
from mathutils import Quaternion, Vector
from mathutils.kdtree import KDTree

argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
ASSETS = os.path.abspath(argv[0])
OUT = os.path.abspath(argv[1])
ONLY = argv[2] if len(argv) > 2 else ""          # (tests: "atlas" = the soldier's files only)
# ("faces": only the full-detail heads people_head_<n>.qchar, with their FACE SHAPES - the QFM1 section at the file's end,
#  52 face units + tongue as sparse deltas, section "4c. FACE SHAPES"; no textures. LOD 1 / 2 come out the same as before:
#  copy only the LOD 0 files over. The engine side: engine/face_morph_data.h, vk_engine/people/face_morph.cpp.)
# ("beach": only the beach outfits' files - people_body_{swim,swimtee,bar,bikini,swimsuit}_b<k>* - are written, into
#  <out>; no other file and no atlas: they use tiles the atlas has. Copy them to assets/character.)
BEACH_OUTFITS = ("swim", "swimtee", "bar", "bikini", "swimsuit")
# ("bodies" [<outfit>,<outfit>...]: only the bodies' files - people_body_<outfit>*, every build - are written, into <out>;
#  no head, hair, face shape, face texture or atlas: the heads and their shapes belong to the face work and stay as they
#  are (2026-12-07, round two of people's light). With a list, only those outfits (e.g. "tee"). Copy them over.)
BODY_PICK = tuple(argv[3].split(",")) if ONLY == "bodies" and len(argv) > 3 and argv[3] else ()
os.makedirs(OUT, exist_ok=True)

if "bl_ext.blender_org.mpfb" not in bpy.context.preferences.addons:
    bpy.ops.preferences.addon_enable(module="bl_ext.blender_org.mpfb")
from bl_ext.blender_org.mpfb.services.humanservice import HumanService
from bl_ext.blender_org.mpfb.services.targetservice import TargetService


def log(*a):
    print("[people]", *a, flush=True)


def asset(*parts):
    p = os.path.join(ASSETS, *parts)
    if not os.path.exists(p):
        raise IOError("missing asset: " + p)
    return p


def to_game(v):
    return (-v[0], v[2], v[1])


# =====================================================================================
# The canonical skeleton (the soldier's), in the order the game reads it
# =====================================================================================
RIG = next(o for o in bpy.data.objects if o.type == "ARMATURE")
BASE = bpy.data.objects["Human"]
bones = []


def _walk(b):
    bones.append(b)
    for c in b.children:
        _walk(c)


for b in RIG.data.bones:
    if b.parent is None:
        _walk(b)
BONE_INDEX = {b.name: i for i, b in enumerate(bones)}


def game_name(n):
    face = {"jaw": "Jaw", "eye": "Eye", "orbicularis03": "UpperLid", "orbicularis04": "LowerLid", "oculi01": "Brow"}
    fside = "Left" if n.endswith(".L") else "Right" if n.endswith(".R") else ""
    fcore = n[:-2] if fside else n
    if fcore in face:
        return fside + face[fcore]
    side = "Left" if n.endswith("_l") else "Right" if n.endswith("_r") else ""
    core = n[:-2] if side else n
    fixed = {"Root": "Root", "pelvis": "Hips", "spine_01": "Spine", "spine_02": "Spine1", "spine_03": "Spine2",
             "neck_01": "Neck", "head": "Head", "clavicle": "Shoulder", "upperarm": "Arm", "lowerarm": "ForeArm",
             "hand": "Hand", "thigh": "UpLeg", "calf": "Leg", "foot": "Foot", "ball": "ToeBase"}
    if core in fixed:
        return side + fixed[core]
    for finger in ("index", "middle", "ring", "pinky", "thumb"):
        if core.startswith(finger + "_0"):
            return side + "Hand" + finger.capitalize() + core[-1]
    return n.split(":")[-1]


OUT_NAME = [game_name(b.name) for b in bones]
BONE_TABLE = []
for b in bones:
    mw = RIG.matrix_world
    BONE_TABLE.append((OUT_NAME[BONE_INDEX[b.name]], BONE_INDEX[b.parent.name] if b.parent else -1,
                       to_game(mw @ b.head_local), to_game(mw @ b.tail_local)))
HEAD_BONES = {i for i, n in enumerate(OUT_NAME) if n == "Head" or n == "Jaw" or n.endswith(("Eye", "Lid", "Brow"))}
NECK_BONES = {i for i, n in enumerate(OUT_NAME) if n == "Neck"}
HAND_BONES = {i for i, n in enumerate(OUT_NAME) if "Hand" in n}
ARM_BONES = {i for i, n in enumerate(OUT_NAME) if n.endswith(("Arm", "ForeArm", "Shoulder"))} | HAND_BONES
TORSO_BONES = {i for i, n in enumerate(OUT_NAME) if n.startswith("Spine") or n in ("Neck",)} | ARM_BONES
LEG_BONES = {i for i, n in enumerate(OUT_NAME) if n.endswith(("UpLeg", "Leg", "Foot", "ToeBase")) or n in ("Hips", "Root")}
FACE_BONE_NAMES = ("head", "jaw", "eye.L", "eye.R", "orbicularis03.L", "orbicularis03.R", "orbicularis04.L",
                   "orbicularis04.R", "oculi01.L", "oculi01.R")
log("skeleton", len(bones), "bones")

# =====================================================================================
# The atlas (4096 x 5120): a fixed layout. Top half: what the player's own view fills.
# (2026-11-30: a fifth row of 1024 for the women - their skin, their clothes, two more hair
#  styles; shaders/people.glsl kAtlas is this size)
# =====================================================================================
ATLAS = 4096                   # its width
ATLAS_H = 5120
atlas = np.zeros((ATLAS_H, ATLAS, 3), np.float32)
alpha = np.ones((ATLAS_H, ATLAS), np.float32)
LAYOUT = {
    "skin_female": (0, 4096, 1024), "fblouse": (1024, 4096, 1024), "fjeans": (2048, 4096, 1024),
    "fshorts": (3072, 4096, 512), "fshoes": (3584, 4096, 512), "hair_f": (3072, 4608, 512), "hair_g": (3584, 4608, 512),
    "suit": (0, 0, 2048), "vest": (2048, 0, 2048),
    "skin_young": (0, 2048, 1024), "skin_old": (1024, 2048, 1024), "tee04": (2048, 2048, 1024), "work": (3072, 2048, 1024),
    "suit_plain": (0, 3072, 1024),
    "boots": (1024, 3072, 512), "gloves": (1536, 3072, 512), "helmet": (2048, 3072, 512), "eyes": (2560, 3072, 512),
    "shoes": (3072, 3072, 512), "tee06": (3584, 3072, 512),
    "hair_a": (1024, 3584, 512), "hair_b": (1536, 3584, 512), "mask": (2048, 3584, 512),
    "brow_a": (2560, 3584, 256), "brow_b": (2816, 3584, 256), "brow_c": (2560, 3840, 256),
    # (2026-11-29, the women's hair: two tiles under the flat colours' first row - the flats use 2 of their 128 places -
    #  and one in the fourth brow tile, which nothing used)
    "hair_c": (3072, 3648, 448), "hair_d": (3520, 3648, 448), "hair_e": (2816, 3840, 256),
}
FLAT0 = (3072, 3584)           # 64 px flat colours from here: 16 a row, 8 rows
flat_tiles = {}
filled = set()


def srgb_encode(c):
    c = np.clip(c, 0.0, 1.0)
    return np.where(c <= 0.0031308, c * 12.92, 1.055 * np.power(c, 1.0 / 2.4) - 0.055)


def srgb_decode(c):
    c = np.clip(c, 0.0, 1.0)
    return np.where(c <= 0.04045, c / 12.92, np.power((c + 0.055) / 1.055, 2.4))


INSET = {}                     # key -> texels of gutter round the picture (put_tile gutter)


def tile_uv(key):
    x, y, s = LAYOUT[key]
    g = INSET.get(key, 0)
    return ((x + g) / ATLAS, (y + g) / ATLAS_H, (s - 2 * g) / ATLAS, (s - 2 * g) / ATLAS_H)


def box_blur(a, r):
    """A box blur of radius r (texels) over the first two axes, edges held (two passes = a soft tent)."""
    for ax in (0, 1):
        pad = [(r + 1, r) if i == ax else (0, 0) for i in range(a.ndim)]
        c = np.cumsum(np.pad(a, pad, mode="edge"), axis=ax)
        a = (np.take(c, range(2 * r + 1, c.shape[ax]), axis=ax) - np.take(c, range(0, c.shape[ax] - 2 * r - 1), axis=ax)) / (2 * r + 1)
    return a


def soft_blur(a, r):
    return box_blur(box_blur(a, r), r)


# THE NORMAL ATLAS (2026-12-07, "clothes look like crumpled plastic"): the same layout as the colour atlas at half
# its size (uv for uv), each garment's own MakeHuman normal map in its tile (tangent space of the garment's uv,
# +y = up the picture); skin tiles a gentle relief from the skin picture's fine detail; the rest flat. Before
# this the relief was guessed at run time from the painted colour (darker = deeper, x3) - folds painted into a
# shirt became deep creases. shaders/people.glsl people_cloth_normal reads it (u_normal[kTexPeople]).
NATLAS = np.zeros((ATLAS_H // 2, ATLAS // 2, 3), np.float32)
NATLAS[...] = (0.5, 0.5, 1.0)


def put_normal(key, path):
    x, y, s = LAYOUT[key]
    img = load_image(path)
    img.colorspace_settings.name = "sRGB"        # (image_pixels decodes any other space as display values: the stored bytes are wanted here)
    px = image_pixels(img, s // 2)
    NATLAS[y // 2:(y + s) // 2, x // 2:(x + s) // 2] = px[..., :3]
    log("normal tile", key, os.path.basename(path))


def relief_normal(h, k):
    """A tangent-space normal (0..1 encoded, +x right, +y up the picture) from a height field h (rows bottom first)."""
    gx = np.zeros_like(h); gy = np.zeros_like(h)
    gx[:, 1:-1] = (h[:, 2:] - h[:, :-2]) * 0.5
    gy[1:-1, :] = (h[2:, :] - h[:-2, :]) * 0.5
    n = np.stack([-gx * k, -gy * k, np.ones_like(h)], axis=2)
    n /= np.linalg.norm(n, axis=2, keepdims=True)
    return n * 0.5 + 0.5


def skin_relief(key):
    """A skin tile's normal: the fine detail of its own picture (pores, creases) as a shallow relief."""
    x, y, s = LAYOUT[key]
    lum = srgb_decode(atlas[y:y + s, x:x + s]) @ np.array([0.2126, 0.7152, 0.0722], np.float32)
    lum = lum / max(float(lum.mean()), 1e-3)
    h = lum - soft_blur(lum, 3)
    n = relief_normal(box_blur(h, 1)[::2, ::2], 1.6)
    NATLAS[y // 2:(y + s) // 2, x // 2:(x + s) // 2] = n


def image_pixels(img, size):
    """The image as linear RGBA float, size x size (rows bottom first, as Blender keeps them)."""
    cp = img.copy()
    cp.scale(size, size)
    px = np.empty(size * size * 4, np.float32)
    cp.pixels.foreach_get(px)
    bpy.data.images.remove(cp)
    px = px.reshape(size, size, 4)
    if img.colorspace_settings.name != "sRGB":
        px[..., :3] = srgb_decode(px[..., :3])          # (stored as data: they are display values)
    return px


def load_image(path):
    img = bpy.data.images.load(path, check_existing=True)
    return img


def put_tile(key, img, mode="color", alpha_mode="one", gutter=0):
    """mode: color (as it is), norm (linear / its mean x 0.5, per channel - skin), grey (luminance / mean x 0.5),
    strands (hair: grey, without the picture's painted highlights - only the strands' own light and dark);
    alpha_mode: one, image (the image's own alpha), iris (where the eye is coloured);
    gutter: texels round the picture that hold its edge (hair and brow cards: a coarse mip read
    the neighbouring tile into the hair - 2026-12-07)."""
    if key in filled:
        return tile_uv(key)
    x0, y0, s0 = LAYOUT[key]
    if gutter:
        INSET[key] = gutter
    x, y, s = x0 + gutter, y0 + gutter, s0 - 2 * gutter
    px = image_pixels(img, s)
    rgb = px[..., :3]
    a = np.ones((s, s), np.float32)
    if alpha_mode == "image":
        a = px[..., 3].copy()
    if mode == "norm":
        w = (px[..., 3] > 0.5) if alpha_mode == "image" else np.ones((s, s), bool)
        mean = rgb[w].mean(axis=0) if w.any() else np.array([0.5, 0.5, 0.5])
        log("tile", key, "mean colour (linear)", tuple(round(float(c), 4) for c in mean))
        rgb = rgb / np.maximum(mean, 1e-3) * 0.5
    elif mode == "detail":
        # (only the cloth's own shading - folds, seams, weave - relative to its local average: a printed
        # pattern goes, so the person's colour is the colour)
        # (2026-11-30: the average is a smooth one over the CLOTH only - it was over 16 px blocks
        #  with the image's empty background in them, and every edge of a piece of cloth came out
        #  as dark and light steps: a T-shirt's hem was a saw. The background is the corner's colour.)
        lum = rgb[..., 0] * 0.2126 + rgb[..., 1] * 0.7152 + rgb[..., 2] * 0.0722
        bg = rgb[2, 2]
        cloth = (np.abs(rgb - bg).max(axis=2) > 0.03).astype(np.float32)
        r = max(4, s // 96)

        def box(a):
            for ax in (0, 1):
                c = np.cumsum(np.pad(a, [(r + 1, r) if i == ax else (0, 0) for i in range(2)], mode="edge"), axis=ax)
                a = (np.take(c, range(2 * r + 1, c.shape[ax]), axis=ax) - np.take(c, range(0, c.shape[ax] - 2 * r - 1), axis=ax)) / (2 * r + 1)
            return a
        local = box(lum * cloth) / np.maximum(box(cloth), 1e-3)
        d = np.where(cloth > 0.5, np.clip(lum / np.maximum(local, 0.02), 0.5, 1.6) * 0.5, 0.5)
        rgb = np.repeat(d.astype(np.float32)[..., None], 3, axis=2)
    elif mode == "grey":
        lum = rgb[..., 0] * 0.2126 + rgb[..., 1] * 0.7152 + rgb[..., 2] * 0.0722
        w = (px[..., 3] > 0.5) if alpha_mode == "image" else np.ones((s, s), bool)
        mean = float(lum[w].mean()) if w.any() else 0.5
        rgb = np.repeat((lum / max(mean, 1e-3) * 0.5)[..., None], 3, axis=2)
    elif mode == "ao":
        # (2026-12-07) a plain garment from its ambient-occlusion picture: the cloth darker in its folds, at the
        # collar and the seams, and nothing else. The field jacket's own picture is a camouflage print, and
        # "detail" of it kept the print's blots as dark stains on every plain jacket.
        lum = rgb[..., 0] * 0.2126 + rgb[..., 1] * 0.7152 + rgb[..., 2] * 0.0722
        a = 0.72 + 0.28 * np.clip(lum, 0.0, 1.0)
        rgb = np.repeat((a / float(a[lum > 0.05].mean() if (lum > 0.05).any() else 1.0) * 0.5).astype(np.float32)[..., None], 3, axis=2)
    elif mode == "strands":
        # (2026-12-07) MakeHuman's hair pictures carry a painted sheen - a bright band across the crown, light
        # roots - which the shader's own highlight came on top of; read small on the screen the band was
        # blotches. Kept: the strands' light and dark against their own surroundings (over the hair only).
        lum = rgb[..., 0] * 0.2126 + rgb[..., 1] * 0.7152 + rgb[..., 2] * 0.0722
        cov = np.clip(px[..., 3], 0.0, 1.0)
        r = max(4, s // 40)
        local = soft_blur(lum * cov, r) / np.maximum(soft_blur(cov, r), 1e-3)
        d = np.clip(lum / np.maximum(local, 0.01), 0.35, 1.8) * 0.5
        # (and the whole tile's darker tips and deeper layers a little: the strands' packing)
        d *= np.clip(local / max(float(local[cov > 0.5].mean()) if (cov > 0.5).any() else 0.5, 1e-3), 0.75, 1.15) ** 0.5
        rgb = np.repeat(d.astype(np.float32)[..., None], 3, axis=2)
    if alpha_mode == "iris":
        sat = rgb.max(axis=2) - rgb.min(axis=2)
        lum = rgb[..., 0] * 0.2126 + rgb[..., 1] * 0.7152 + rgb[..., 2] * 0.0722
        a = np.clip((sat - 0.05) / 0.10, 0.0, 1.0)
        a = np.maximum(a, np.clip((0.06 - lum) / 0.04, 0.0, 1.0) * (sat > 0.0))      # (the pupil is iris too: it stays dark)
        # the iris goes grey (its colour is the person's)
        g = lum / 0.25 * 0.5
        rgb = rgb * (1.0 - a[..., None]) + np.repeat(g[..., None], 3, axis=2) * a[..., None]
    # Blender's rows are bottom first; the atlas is written top first at the end (flipped there).
    atlas[y:y + s, x:x + s] = srgb_encode(rgb)
    alpha[y:y + s, x:x + s] = np.clip(a, 0.0, 1.0)
    if gutter:
        # the gutter: the picture's edge carried out, and no coverage (nothing of a neighbour can come in)
        g = gutter
        blk = np.pad(srgb_encode(rgb), ((g, g), (g, g), (0, 0)), mode="edge")
        atlas[y0:y0 + s0, x0:x0 + s0] = blk
        alpha[y0:y0 + s0, x0:x0 + s0] = np.pad(np.clip(a, 0.0, 1.0), ((g, g), (g, g)), mode="constant")
    filled.add(key)
    log("tile", key, img.name, mode, alpha_mode, s)
    return tile_uv(key)


def flat(color, linear=True):
    key = "%.3f,%.3f,%.3f" % tuple(color)
    if key in flat_tiles:
        return flat_tiles[key]
    i = len(flat_tiles)
    if i >= 16:
        raise RuntimeError("more than 16 flat colours: the rows under the first are the women's hair tiles (LAYOUT hair_c, hair_d)")
    x, y = FLAT0[0] + 64 * (i % 16), FLAT0[1] + 64 * (i // 16)
    c = np.array(color, np.float32)
    atlas[y:y + 64, x:x + 64] = srgb_encode(c) if linear else c
    flat_tiles[key] = ((x + 32) / ATLAS, (y + 32) / ATLAS_H, 0.0, 0.0)
    return flat_tiles[key]


def base_color_image(obj):
    for slot in obj.material_slots:
        mat = slot.material
        if not mat or not mat.use_nodes:
            continue
        for node in mat.node_tree.nodes:
            if node.type == "BSDF_PRINCIPLED":
                inp = node.inputs["Base Color"]
                seen, stack = set(), [l.from_node for l in inp.links]
                while stack:
                    n = stack.pop()
                    if n in seen:
                        continue
                    seen.add(n)
                    if n.type == "TEX_IMAGE" and n.image:
                        return n.image
                    for i in n.inputs:
                        for l in i.links:
                            stack.append(l.from_node)
    return None


# Regions (cube.frag "People")
R_PLAIN, R_SKIN, R_CAMO, R_TOP, R_BOTTOM, R_HAIR, R_BROW, R_EYE, R_GEAR, R_SHOE = range(10)
GLOVE = flat((0.016, 0.017, 0.016))
SKIN_FLAT = flat((0.5, 0.5, 0.5))           # a normalised skin tile's mean: the neck's cap

# =====================================================================================
# Writing a file
# =====================================================================================
dg = bpy.context.evaluated_depsgraph_get()


class Part:
    """One object in a file. tile: (u0, v0, du, dv) or a function(material index) -> one;
    region: int or function(dominant bone, all bones of the face) -> int;
    keep: function(dominant bones of the face) -> bool (None: every face);
    weights: None (the object's vertex groups) or function(world position) -> [(bone index, w)]."""
    def __init__(self, obj, tile, region, keep=None, ratio=1.0, weld=0.0, weights=None):
        self.obj, self.tile, self.region, self.keep, self.ratio, self.weld, self.weights = obj, tile, region, keep, ratio, weld, weights
        self.masks = None
        self.morph = None             # (face shapes: (K, vertices of obj, 3) world deltas - section 4c; LOD 0 heads only)
        self.cavity = None            # (inside the mouth: function(world position) -> 0..1, written as the normal's length 1 + 4c - mouth_cavity)
        self.split = None             # (function(world position) -> bool: a face whose corners differ is left out - the teeth's gums between the rows)


def write_file(fname, parts, neck_cap=False, table=None):
    """table: the bone table written (a build's own joints - BUILDS below); None = the soldier's."""
    if ONLY == "beach" and not any(("_body_" + w + "_") in fname for w in BEACH_OUTFITS):
        return 0                      # (the beach outfits only: nothing else is written again)
    if ONLY == "faces" and not fname.startswith("people_head_"):
        return 0                      # (the heads only, with their face shapes: section 4c)
    if ONLY == "bodies" and (not fname.startswith("people_body_") or
                             (BODY_PICK and not any(fname.startswith("people_body_" + w + s) for w in BODY_PICK for s in ("_b", ".", "_lod")))):
        return 0                      # (the bodies only - none of the heads' files)
    out_v, out_i, vmap = [], [], {}
    out_src = []                      # (per vertex written: (part, vertex of the part's object) for the face shapes, or None)
    for pi_, part in enumerate(parts):
        obj = part.obj
        src_kd = None
        if part.morph is not None:
            src_kd = KDTree(len(obj.data.vertices))
            for v in obj.data.vertices:
                src_kd.insert(obj.matrix_world @ v.co, v.index)
            src_kd.balance()
        for m in obj.modifiers:
            if m.type == "ARMATURE":
                m.show_viewport = False
            # (the skin under clothes is cut away by MPFB's masks: only those of what this outfit wears)
            if m.type == "MASK" and part.masks is not None and m.name.startswith("Delete."):
                m.show_viewport = m.name[7:] in part.masks
        added = []
        if part.weld > 0.0:
            w = obj.modifiers.new("export_weld", "WELD")
            w.merge_threshold = part.weld
            added.append(w)
        if part.ratio < 0.999:
            d = obj.modifiers.new("export_decimate", "DECIMATE")
            d.decimate_type = "COLLAPSE"
            d.ratio = part.ratio
            d.use_collapse_triangulate = True
            added.append(d)
        dg.update()
        ev = obj.evaluated_get(dg)
        me = ev.to_mesh()
        bm = bmesh.new()
        bm.from_mesh(me)
        bmesh.ops.triangulate(bm, faces=bm.faces[:])
        bm.to_mesh(me)
        bm.free()
        mw = obj.matrix_world
        nm = mw.to_3x3().inverted().transposed()
        groups = {g.index: BONE_INDEX[g.name] for g in obj.vertex_groups if g.name in BONE_INDEX}
        uvl = me.uv_layers.active.data if me.uv_layers.active else None
        vw = []
        for v in me.vertices:
            if part.weights:
                ws = part.weights(mw @ v.co)
            else:
                ws = sorted(((g.weight, groups[g.group]) for g in v.groups if g.group in groups and g.weight > 1e-4), reverse=True)[:4]
                ws = [(b, w) for w, b in ws]
            if not ws:
                ws = [(BONE_INDEX["head"], 1.0)]
            tot = sum(w for _, w in ws)
            q = [int(round(255.0 * w / tot)) for _, w in ws]
            q[0] += 255 - sum(q)
            bi = [b for b, _ in ws]
            while len(bi) < 4:
                bi.append(0)
                q.append(0)
            vw.append((tuple(bi), tuple(q)))
        kept = 0
        island_region = None
        if part.region is by_island:
            # (2026-11-30) a garment of two pieces in one mesh - a T-shirt and jeans, a blouse and
            # a skirt: each connected piece is top or bottom as a whole, by the bones most of it
            # follows. Face by face, the faces round the hips went one way and the next, and the
            # hem was a saw of the shirt's colour and the jeans'.
            par = list(range(len(me.vertices)))

            def find(a):
                while par[a] != a:
                    par[a] = par[par[a]]
                    a = par[a]
                return a
            for poly in me.polygons:
                vs = list(poly.vertices)
                for v in vs[1:]:
                    ra, rb = find(vs[0]), find(v)
                    if ra != rb:
                        par[rb] = ra
            votes = {}
            for poly in me.polygons:
                dom = [vw[v][0][0] for v in poly.vertices]
                legs = sum(1 for d in dom if d in LEG_BONES)
                c = votes.setdefault(find(poly.vertices[0]), [0, 0])
                c[0] += legs; c[1] += len(dom) - legs
            island_region = {k: (R_BOTTOM if c[0] > c[1] else R_TOP) for k, c in votes.items()}
            log(fname, obj.name, "pieces", len(votes), "bottom", sum(1 for x in island_region.values() if x == R_BOTTOM))
            if len(set(island_region.values())) < 2:
                island_region = None              # (one piece, or all one way: face by face after all)
        for poly in me.polygons:
            vs = list(poly.vertices)
            dom = [vw[v][0][0] for v in vs]
            if part.keep and not part.keep(dom):
                continue
            if part.split is not None:
                # (2026-12-07 "voice": the gums of both rows are one piece and the decimation joins them more; a face
                #  with corners on the jaw and off it stretched into a white sheet down the open mouth's middle)
                sp = [part.split(mw @ me.vertices[v].co) for v in vs]
                if any(sp) and not all(sp):
                    continue
            tile = part.tile(poly.material_index, dom) if callable(part.tile) else part.tile
            if island_region is not None:
                region = island_region[find(vs[0])]
            else:
                region = (by_bones if part.region is by_island else part.region)(dom) if callable(part.region) else part.region
            for li, v in zip(poly.loop_indices, vs):
                co = mw @ me.vertices[v].co
                n = me.corner_normals[li].vector if hasattr(me, "corner_normals") and len(me.corner_normals) else me.loops[li].normal
                n = (nm @ n).normalized()
                if part.cavity is not None:
                    n = n * (1.0 + 4.0 * part.cavity(co))          # (cube_skin.vert reads it back: the mouth's cavity, people.glsl)
                if uvl is not None and tile[2] > 0.0:
                    uv = uvl[li].uv
                    uu = uv[0] % 1.0 if not 0.0 <= uv[0] <= 1.0 else uv[0]
                    vv = uv[1] % 1.0 if not 0.0 <= uv[1] <= 1.0 else uv[1]
                    u, w = tile[0] + min(uu, 0.9995) * tile[2], tile[1] + min(vv, 0.9995) * tile[3]
                else:
                    u, w = tile[0], tile[1]
                key = (obj.name, v, round(u, 5), round(w, 5), region, round(n[0], 3), round(n[1], 3), round(n[2], 3))
                idx = vmap.get(key)
                if idx is None:
                    idx = len(out_v)
                    vmap[key] = idx
                    # (v = 0 at the top of the image in the game; the region rides in u's whole part)
                    out_v.append((to_game(co), to_game(n), (u + 4.0 * region, 1.0 - w), vw[v][0], vw[v][1]))
                    out_src.append((pi_, src_kd.find(co)[1]) if src_kd is not None else None)
                out_i.append(idx)
            kept += 1
        ev.to_mesh_clear()
        for m in added:
            obj.modifiers.remove(m)
        log(fname, obj.name, "ratio %.2f" % part.ratio, "tris", kept)
    if neck_cap:
        # (the base of the neck inside the collar, for the player's own view: see export_fp.py's history.
        #  2026-12-06: INSIDE the neck's own section there - 18.4 x 11 cm about z -0.043. At 16.4 x 19.6 cm about the
        #  joint it stood 7 cm out behind the neck, a pale shelf in the collar. Only the soldier's own body has it.)
        ni = next(iter(NECK_BONES))
        c = to_game(RIG.matrix_world @ bones[ni].head_local)
        cy = c[1] - 0.012
        rx, rz, segs = 0.085, 0.050, 20
        zc = c[2] - 0.028
        base = len(out_v)
        uvc = (SKIN_FLAT[0] + 4.0 * R_SKIN, 1.0 - SKIN_FLAT[1])
        w = ((ni, 0, 0, 0), (255, 0, 0, 0))
        out_v.append(((c[0], cy + 0.018, zc), (0.0, 1.0, 0.0), uvc, w[0], w[1]))
        for k in range(segs):
            a = 2.0 * math.pi * k / segs
            out_v.append(((c[0] + rx * math.cos(a), cy, zc + rz * math.sin(a)), (0.0, 1.0, 0.0), uvc, w[0], w[1]))
        for k in range(segs):
            out_i.extend((base, base + 1 + (k + 1) % segs, base + 1 + k))
    path = os.path.join(OUT, fname)
    with open(path, "wb") as f:
        f.write(b"QCH1")
        f.write(struct.pack("<III", len(BONE_TABLE), len(out_v), len(out_i)))
        for name, parent, head, tail in (table or BONE_TABLE):
            f.write(struct.pack("<32s", name.encode("ascii", "replace")[:31]))
            f.write(struct.pack("<i", parent))
            f.write(struct.pack("<3f", *head))
            f.write(struct.pack("<3f", *tail))
        for p, n, uv, bi, bw in out_v:
            f.write(struct.pack("<3f3f2f4B4B", *p, *n, *uv, *bi, *bw))
        f.write(np.asarray(out_i, np.uint32).tobytes())
        if any(p.morph is not None for p in parts):
            f.write(face_shape_section(parts, out_src, len(out_v)))
    log("wrote", fname, "vertices", len(out_v), "triangles", len(out_i) // 3, "bytes", os.path.getsize(path))
    return os.path.getsize(path)


def on_head(dom):
    return any(d in HEAD_BONES for d in dom) or all(d in NECK_BONES for d in dom)


def by_bones(dom):
    """Top or bottom of a garment that is one piece: by the bones its face follows."""
    legs = sum(1 for d in dom if d in LEG_BONES)
    return R_BOTTOM if legs * 2 > len(dom) else R_TOP


def by_island(dom):
    """Top or bottom of a garment of separate pieces (a shirt and trousers in one mesh): each
    piece as a whole (write_file works it out; this is only the marker)."""
    return R_TOP


SIZES = {}

# =====================================================================================
# Tiles every file shares
# =====================================================================================
SKIN_Y = put_tile("skin_young", load_image(asset("skins", "textures", "young_lightskinned_male_diffuse.png")), "norm")
SKIN_O = put_tile("skin_old", load_image(asset("skins", "textures", "old_lightskinned_male_diffuse.png")), "norm")
# (a woman's skin: same layout - every file points at the young tile, people.glsl swaps it for hers)
SKIN_F = put_tile("skin_female", load_image(asset("skins", "textures", "young_lightskinned_female_diffuse.png")), "norm")
EYES = put_tile("eyes", load_image(asset("eyes", "materials", "lightblue_eye.png")), "color", "iris")
for _k in ("skin_young", "skin_old", "skin_female"):
    skin_relief(_k)

objs = {o.name: o for o in bpy.data.objects if o.type == "MESH"}
SUIT, VEST, BOOTS = objs["Human.male_casualsuit05"], objs["Human.mindfront_tactical_vest_male"], objs["Human.culturalibre_male_boots"]
GLOVES, HELMET, EYES_OBJ, BROWS_OBJ = objs["Human.toigo_gloves_short"], objs["Human.mrgreaterthan_m1_helmet"], objs["Human.low-poly"], objs["Human.eyebrow001"]
T_SUIT = put_tile("suit", base_color_image(SUIT), "color")
T_VEST = put_tile("vest", base_color_image(VEST), "color")
T_BOOTS = put_tile("boots", base_color_image(BOOTS), "color")
T_GLOVES = put_tile("gloves", base_color_image(GLOVES), "color")
T_HELMET = put_tile("helmet", base_color_image(HELMET), "color")
put_normal("suit", asset("clothes", "male_casualsuit05", "male_casualsuit05_normal.png"))
put_normal("vest", asset("clothes", "mindfront_tactical_vest_male", "Tactical_Vest_NRM.png"))
T_BROW = put_tile("brow_a", load_image(asset("eyebrows", "eyebrow001", "eyebrow001.png")), "grey", "image", gutter=4)


def body_skin_part(ratio, gloved, head, masks=(), only=None, human=None):
    """The base mesh: the body below the head (head=False) or the head (True). gloved: the hands
    are the gloves' colour (the gloves are short; the hand under them is painted). human: a
    build's base mesh (BUILDS below); None = the soldier's."""
    def keep(dom):
        # (only: the bones whose skin can be seen at all in this outfit - the far levels of detail
        #  drop the rest: a garment thinned to a tenth of its triangles no longer covers the body
        #  under it, and skin came through the uniform in patches from a few metres off)
        if only is not None and not any(d in only for d in dom):
            return False
        return on_head(dom) == head

    def tile(mi, dom):
        if gloved and all(d in HAND_BONES for d in dom):
            return GLOVE
        return SKIN_Y

    def region(dom):
        if gloved and all(d in HAND_BONES for d in dom):
            return R_PLAIN
        return R_SKIN
    p = Part(human or BASE, tile, region, keep, ratio)
    p.masks = set(masks)
    return p


NECK_B = {i for i, n in enumerate(OUT_NAME) if n == "Neck"}
FOREARM_B = {i for i, n in enumerate(OUT_NAME) if n.endswith("ForeArm")}
SEEN_SLEEVED = HAND_BONES | NECK_B                       # a long-sleeved outfit
SEEN_ROLLED = HAND_BONES | FOREARM_B | NECK_B           # sleeves rolled to the elbow
SEEN_TEE = ARM_BONES | NECK_B                           # short sleeves
def far(r, seen):
    """`seen` for the far levels of detail (a body ratio under 1), None for the near one."""
    return seen if r("body") < 0.99 else None


# =====================================================================================
# 1. The player's soldier (soldier_fp*, soldier_head*): as export_fp.py had them, with regions
# =====================================================================================
def soldier_body(ratio_of):
    return [Part(SUIT, T_SUIT, R_CAMO, ratio=ratio_of("suit")), Part(VEST, T_VEST, R_GEAR, ratio=ratio_of("vest")),
            Part(BOOTS, T_BOOTS, R_GEAR, ratio=ratio_of("boots")), Part(GLOVES, T_GLOVES, R_PLAIN, ratio=ratio_of("gloves")),
            body_skin_part(ratio_of("body"), True, False, ("male_casualsuit05", "culturalibre_male_boots", "toigo_gloves_short"))]


SIZES["soldier_fp"] = write_file("soldier_fp.qchar", soldier_body(lambda k: 0.45 if k == "boots" else 0.55 if k == "vest" else 1.0), neck_cap=True)
SIZES["soldier_fp_lod1"] = write_file("soldier_fp_lod1.qchar", soldier_body(lambda k: 0.30), neck_cap=True)
SIZES["soldier_fp_lod2"] = write_file("soldier_fp_lod2.qchar", soldier_body(lambda k: 0.09), neck_cap=True)


def eye_weights(p):
    return [(BONE_INDEX["eye.L" if p.x > 0.0 else "eye.R"], 1.0)]


def head_only(p):
    return [(BONE_INDEX["head"], 1.0)]


def soldier_head(r_skin, r_helmet, weld, brows=True):
    parts = [body_skin_part(r_skin, True, True, ("mrgreaterthan_m1_helmet",) if r_helmet > 0.0 else ()), Part(EYES_OBJ, EYES, R_EYE, ratio=1.0)]
    if brows:
        parts.append(Part(BROWS_OBJ, T_BROW, R_BROW, weights=head_only))
    if r_helmet > 0.0:
        parts.append(Part(HELMET, T_HELMET, R_GEAR, ratio=r_helmet, weld=weld))
    return parts


SIZES["soldier_head"] = write_file("soldier_head.qchar", soldier_head(1.0, 0.30, 0.0))
SIZES["soldier_head_lod1"] = write_file("soldier_head_lod1.qchar", soldier_head(0.35, 0.08, 0.004))
SIZES["soldier_head_lod2"] = write_file("soldier_head_lod2.qchar", soldier_head(0.12, 0.08, 0.004, brows=False))
# the helmet alone, and the soldier's own face without it (people_head_0)
SIZES["people_helmet"] = write_file("people_helmet.qchar", [Part(HELMET, T_HELMET, R_GEAR, ratio=0.30)])
SIZES["people_helmet_lod1"] = write_file("people_helmet_lod1.qchar", [Part(HELMET, T_HELMET, R_GEAR, ratio=0.08, weld=0.004)])
SIZES["people_head_0"] = write_file("people_head_0.qchar", soldier_head(1.0, 0.0, 0.0))
SIZES["people_head_0_lod1"] = write_file("people_head_0_lod1.qchar", soldier_head(0.35, 0.0, 0.0))
SIZES["people_head_0_lod2"] = write_file("people_head_0_lod2.qchar", soldier_head(0.12, 0.0, 0.0, brows=False))


# =====================================================================================
# 2. A cap: a crown and a peak, in the uniform's camouflage, on the head bone
# =====================================================================================
def make_cap(hv=None):
    """A baseball cap fitted to ONE head (hv: that head's vertices in the world; None = the
    soldier's). Until 2026-11-29 there was one cap, fitted to the soldier's skull and worn by
    every face: the rounder and the heavier heads came out through it. The crown follows the
    skull's own outline at each height (its widest point in each of 28 directions, 9 mm out),
    has an inside (so it is whole seen from below and from behind) and a peak with thickness."""
    hb = RIG.data.bones["head"]
    hd = RIG.matrix_world @ hb.head_local
    if hv is None:
        hv = [BASE.matrix_world @ v.co for v in BASE.data.vertices if v.co.z > hd.z + 0.05]
    hv = [Vector(p) for p in hv]
    zt = max(p.z for p in hv)
    top = [p for p in hv if p.z > zt - 0.09]
    cx = sum(p.x for p in top) / len(top)
    cy = sum(p.y for p in top) / len(top)
    mesh = bpy.data.meshes.new("cap")
    bm = bmesh.new()
    rings, segs = 7, 28
    z0 = zt - 0.085                                   # the band: 8.5 cm under the crown of the head
    GAP = 0.009

    def reach(th, z):
        """How far the skull reaches from the axis in direction th, at height z and above."""
        dx, dy = math.sin(th), math.cos(th)
        r = 0.0
        for p in hv:
            if p.z < z - 0.012:
                continue
            ox, oy = p.x - cx, p.y - cy
            d = ox * dx + oy * dy
            if d > r and abs(ox * dy - oy * dx) < 0.022:
                r = d
        return r

    # The crown is a smooth dome over the band's outline (the skull's outline there, evened out
    # round the head), made as much larger as it takes to clear the skull everywhere above it -
    # following the skull point by point gave a lumpy crown.
    band = [reach(2.0 * math.pi * sg / segs, z0) + GAP for sg in range(segs)]
    for _ in range(3):
        band = [0.25 * band[(sg - 1) % segs] + 0.5 * band[sg] + 0.25 * band[(sg + 1) % segs] for sg in range(segs)]
    band = [b + 0.003 for b in band]
    def prof(t): return max(math.cos(t * math.pi * 0.5), 0.0) ** 0.72
    def zof(t): return z0 + (zt + GAP + 0.004 - z0) * math.sin(t * math.pi * 0.5)
    grow = 1.0
    for r in range(1, rings):
        t = r / rings
        for sg in range(segs):
            need = reach(2.0 * math.pi * sg / segs, zof(t)) + 0.005
            grow = max(grow, need / max(band[sg] * prof(t), 1e-4))
    grow = min(grow, 1.12)
    verts = []; inner = []
    for r in range(rings + 1):
        t = r / rings
        z = zof(t)
        row = []; rin = []
        for sg in range(segs):
            th = 2.0 * math.pi * sg / segs
            rr = band[sg] * (prof(t) * (1.0 + (grow - 1.0) * math.sin(t * math.pi))) if r < rings else 0.012
            rr = max(rr, 0.012)
            row.append(bm.verts.new((cx + rr * math.sin(th), cy + rr * math.cos(th), z)))
            rin.append(bm.verts.new((cx + (rr - 0.003) * math.sin(th), cy + (rr - 0.003) * math.cos(th), z - 0.002 * t)))
        verts.append(row); inner.append(rin)
    for r in range(rings):
        for sg in range(segs):
            a, b, c, d = verts[r][sg], verts[r][(sg + 1) % segs], verts[r + 1][(sg + 1) % segs], verts[r + 1][sg]
            bm.faces.new((a, b, c, d))
            a, b, c, d = inner[r][sg], inner[r][(sg + 1) % segs], inner[r + 1][(sg + 1) % segs], inner[r + 1][sg]
            bm.faces.new((d, c, b, a))                 # the inside
    # the button on top
    bt = [bm.verts.new((cx + 0.011 * math.sin(2.0 * math.pi * k / 8), cy + 0.011 * math.cos(2.0 * math.pi * k / 8), zt + GAP + 0.004)) for k in range(8)]
    bc = bm.verts.new((cx, cy, zt + GAP + 0.010))
    for k in range(8):
        bm.faces.new((bt[k], bt[(k + 1) % 8], bc))
    # the peak, out over the brow (forward is -y): 7.5 cm, curved down at its sides, 4 mm thick
    peak = []
    for k in range(11):
        u = (k - 5) / 5.0
        th = math.pi + u * 1.10
        r0 = band[int(round(th / (2.0 * math.pi) * segs)) % segs]
        droop = 0.012 * u * u
        p0 = (cx + r0 * math.sin(th), cy + r0 * math.cos(th), z0 + 0.006 - droop * 0.3)
        out = 0.075 * (1.0 - 0.55 * u * u)
        p1 = (cx + (r0 + out) * math.sin(th) * (1.0 - 0.10 * abs(u)), cy + (r0 + out) * math.cos(th), z0 - 0.006 - droop)
        peak.append((bm.verts.new(p0), bm.verts.new(p1), bm.verts.new((p0[0], p0[1], p0[2] - 0.004)), bm.verts.new((p1[0], p1[1], p1[2] - 0.004))))
    for k in range(10):
        bm.faces.new((peak[k][0], peak[k + 1][0], peak[k + 1][1], peak[k][1]))
        bm.faces.new((peak[k][3], peak[k + 1][3], peak[k + 1][2], peak[k][2]))     # (the underside)
        bm.faces.new((peak[k][1], peak[k + 1][1], peak[k + 1][3], peak[k][3]))     # (its edge)
    uvl = bm.loops.layers.uv.new()
    for f in bm.faces:
        for l in f.loops:
            co = l.vert.co
            l[uvl].uv = ((co.x - cx) * 3.0 + 0.5, (co.y - cy) * 3.0 + co.z * 2.0)
    bm.to_mesh(mesh)
    bm.free()
    obj = bpy.data.objects.new("cap", mesh)
    bpy.context.scene.collection.objects.link(obj)
    for p in mesh.polygons:
        p.use_smooth = True
    return obj


CAP = make_cap()
SIZES["people_cap"] = write_file("people_cap.qchar", [Part(CAP, T_SUIT, R_CAMO, weights=head_only)])
SIZES["people_cap_0"] = write_file("people_cap_0.qchar", [Part(CAP, T_SUIT, R_CAMO, weights=head_only)])

if ONLY == "atlas":
    log("only the soldier: stopping before the outfits")


# =====================================================================================
# 3. Outfits on the soldier's body (people_body_<name>)
# =====================================================================================
def add_clothes(*parts):
    obj = HumanService.add_mhclo_asset(asset(*parts), BASE, asset_type="Clothes", subdiv_levels=0, material_type="GAMEENGINE")
    log("added", parts[-1], "->", obj.name if obj else None)
    return obj


def cut_faces(obj, drop):
    """Removes the faces for which drop(list of world positions, dominant bone indices) is true."""
    groups = {g.index: BONE_INDEX.get(g.name, -1) for g in obj.vertex_groups}
    dom = []
    for v in obj.data.vertices:
        best = max(((g.weight, groups.get(g.group, -1)) for g in v.groups), default=(0.0, -1))
        dom.append(best[1])
    bm = bmesh.new()
    bm.from_mesh(obj.data)
    mw = obj.matrix_world
    kill = [f for f in bm.faces if drop([mw @ v.co for v in f.verts], [dom[v.index] for v in f.verts])]
    bmesh.ops.delete(bm, geom=kill, context="FACES")
    bm.to_mesh(obj.data)
    bm.free()
    obj.data.update()
    log("cut", obj.name, len(kill), "faces")


def garment_copy(src, name, drop):
    ob = src.copy(); ob.data = src.data.copy(); ob.name = name
    bpy.context.scene.collection.objects.link(ob)
    cut_faces(ob, drop)
    return ob


def lift_band(ob, top, bottom, d, axis=None):
    """A garment's band from `top` down to `bottom` (heights) is moved out along its normals, 0 at `top` growing to `d`
    metres at `bottom` and beyond it (either way up; d < 0: in): the part that lies OVER another garment lies over it (2026-12-07, the T-shirt's
    hem over the board shorts' waistband: the two cloths lay at the same depth and the shorts showed through in dark
    notches along the hem). axis: (x, y) of an upright line to move away from, level (a hem folded inside has normals of its own: moved
    along them it cracked open); None: along the normals."""
    mw = ob.matrix_world
    nm = mw.to_3x3()
    inv = mw.inverted()
    for v in ob.data.vertices:
        p = mw @ v.co
        t = min(max((p.z - top) / (bottom - top), 0.0), 1.0)
        k = t * t * (3.0 - 2.0 * t)
        if k <= 0.0:
            continue
        n = (nm @ v.normal).normalized() if axis is None else Vector((p.x - axis[0], p.y - axis[1], 0.0)).normalized()
        v.co = inv @ (p + n * (d * k))
    ob.data.update()


def tee_over_trousers(tee_top, trousers, hips):
    """THE "TEE" OUTFIT: THE T-SHIRT OVER THE TROUSERS (2026-12-07, round two of people's light). The shirt's hem (hips - 3
    cm) and the camouflage trousers' waistband (up to hips + 7 cm) lay at the same depth: the waistband, its belt loops and
    the pockets' tops stood through the shirt in dark notches (the same fault the swim T-shirt had, beach_men). A copy of
    the shirt (the beach shirt is made from the uncut one) with its lower band 1.6 cm out; the trousers end 5 cm over the
    hips, their band under the shirt 2.5 cm in (from the hem's height up), both moved away from an upright line through the
    hips, level."""
    tee = garment_copy(tee_top, tee_top.name + ".over", lambda ps, dom: False)
    lift_band(tee, hips.z + 0.12, hips.z + 0.03, 0.016, (hips.x, hips.y))
    # (a first try - the band 1.5 cm in, the trousers up to hips + 7 cm - still showed camouflage notches over the hem when
    #  a dancer's hips turned: the trousers follow the thighs, the shirt the spine. They end 5 cm over the hips now, 2.5 cm in)
    cut_faces(trousers, lambda ps, dom: min(p.z for p in ps) > hips.z + 0.05)
    lift_band(trousers, hips.z - 0.03, hips.z + 0.0, -0.025, (hips.x, hips.y))      # (all of it under the shirt's hem)
    return tee


def bone_pos(name, tail=False):
    b = RIG.data.bones[name]
    return RIG.matrix_world @ (b.tail_local if tail else b.head_local)


ELBOW_L, ELBOW_R = bone_pos("lowerarm_l"), bone_pos("lowerarm_r")
WRIST_L, WRIST_R = bone_pos("hand_l"), bone_pos("hand_r")
HIPS = bone_pos("pelvis")
FOREARM = {BONE_INDEX["lowerarm_l"]: (ELBOW_L, WRIST_L), BONE_INDEX["lowerarm_r"]: (ELBOW_R, WRIST_R)}


def rolled_sleeves(obj, forearm=None):
    """Sleeves rolled up to just below the elbow: the rest of each sleeve goes, the rolled cuff is
    a band of the sleeve's own cloth pushed out a little. forearm: a build's (elbow, wrist) by bone."""
    FOREARM_ = forearm or FOREARM

    def along(p, b):
        e, w = FOREARM_[b]
        d = (w - e)
        return (p - e).dot(d) / d.length_squared
    def drop(ps, dom):
        if any(d in HAND_BONES for d in dom):
            return True
        fs = [(p, d) for p, d in zip(ps, dom) if d in FOREARM_]
        return len(fs) == len(ps) and all(along(p, d) > 0.22 for p, d in fs)
    cut_faces(obj, drop)
    # the cuff: a copy of the band 0.10 .. 0.22 of the forearm, pushed out 7 mm
    bpy.ops.object.select_all(action="DESELECT")
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    bpy.ops.object.duplicate()
    cuff = bpy.context.view_layer.objects.active
    cuff.name = obj.name + ".cuff"
    cut_faces(cuff, lambda ps, dom: not (all(d in FOREARM_ for d in dom) and all(0.08 < along(p, d) <= 0.23 for p, d in zip(ps, dom))))
    for v in cuff.data.vertices:
        v.co = v.co + v.normal * 0.007
    cuff.data.update()
    return cuff


def tint_none(obj):
    return obj


OUTFITS = []      # (name, [Part factories with a ratio function])


def outfit_files(name, parts_of):
    for lod, rat in ((0, lambda k: 0.45 if k == "boots" else 0.55 if k == "vest" else 1.0), (1, lambda k: 0.30), (2, lambda k: 0.09)):
        fname = "people_body_%s%s.qchar" % (name, "" if lod == 0 else "_lod%d" % lod)
        SIZES[fname[:-6]] = write_file(fname, parts_of(rat), neck_cap=False)      # (2026-12-06: the head closes the neck; the disc stood out of a bare neck as a plate - strip_neck_cap.pl)


if ONLY != "atlas":
    # -- fatigues: the camouflage jacket, sleeves rolled, no vest, no gloves
    fat = SUIT.copy()
    fat.data = SUIT.data.copy()
    fat.name = "Human.fatigues"
    bpy.context.scene.collection.objects.link(fat)
    cuff = rolled_sleeves(fat)
    outfit_files("fatigues", lambda r: [Part(fat, T_SUIT, R_CAMO, ratio=r("suit")), Part(cuff, T_SUIT, R_CAMO, ratio=r("suit")),
                                        Part(BOOTS, T_BOOTS, R_GEAR, ratio=r("boots")), body_skin_part(r("body"), False, False, ("culturalibre_male_boots",), far(r, SEEN_ROLLED))])

    # -- a T-shirt over the camouflage trousers (the jacket off)
    tee6 = add_clothes("clothes", "male_casualsuit06", "male_casualsuit06.mhclo")
    T_TEE6 = put_tile("tee06", base_color_image(tee6), "grey")
    put_normal("tee06", asset("clothes", "male_casualsuit06", "male_casualsuit06_normal.png"))
    tee6_top = tee6.copy(); tee6_top.data = tee6.data.copy(); tee6_top.name = "Human.tee6top"
    bpy.context.scene.collection.objects.link(tee6_top)
    cut_faces(tee6_top, lambda ps, dom: max(p.z for p in ps) < HIPS.z - 0.03)          # (a straight hem over the belt)
    trousers = SUIT.copy(); trousers.data = SUIT.data.copy(); trousers.name = "Human.trousers"
    bpy.context.scene.collection.objects.link(trousers)
    cut_faces(trousers, lambda ps, dom: min(p.z for p in ps) > HIPS.z + 0.07 or any(d in ARM_BONES for d in dom))
    tee_over = tee_over_trousers(tee6_top, trousers, HIPS)
    outfit_files("tee", lambda r: [Part(tee_over, T_TEE6, R_TOP, ratio=r("suit")), Part(trousers, T_SUIT, R_CAMO, ratio=r("suit")),
                                   Part(BOOTS, T_BOOTS, R_GEAR, ratio=r("boots")), body_skin_part(r("body"), False, False, ("culturalibre_male_boots", "male_casualsuit06"), far(r, SEEN_TEE))])

    # -- civilian: T-shirt and jeans, shoes
    tee4 = add_clothes("clothes", "male_casualsuit04", "male_casualsuit04.mhclo")
    T_TEE4 = put_tile("tee04", base_color_image(tee4), "grey")
    put_normal("tee04", asset("clothes", "male_casualsuit04", "male_casualsuit04_normal.png"))
    shoes = add_clothes("clothes", "shoes01", "shoes01.mhclo")
    T_SHOES = put_tile("shoes", base_color_image(shoes), "grey")
    put_normal("shoes", asset("clothes", "shoes01", "shoes01_normal.png"))
    outfit_files("civil", lambda r: [Part(tee4, T_TEE4, by_island, ratio=r("suit")), Part(shoes, T_SHOES, R_SHOE, ratio=r("boots")),
                                     body_skin_part(r("body"), False, False, ("male_casualsuit04", "shoes01"), far(r, SEEN_TEE))])

    # -- overalls over a T-shirt (the launch pad's crew, a mechanic)
    work = add_clothes("clothes", "male_worksuit01", "male_worksuit01.mhclo")
    T_WORK = put_tile("work", base_color_image(work), "grey")
    put_normal("work", asset("clothes", "male_worksuit01", "male_worksuit01_normal.png"))
    outfit_files("work", lambda r: [Part(work, T_WORK, lambda dom: R_BOTTOM, ratio=r("suit")), Part(BOOTS, T_BOOTS, R_GEAR, ratio=r("boots")),
                                    body_skin_part(r("body"), False, False, ("male_worksuit01", "culturalibre_male_boots"), far(r, SEEN_TEE))])

    # -- civilian: the field jacket in its own colours (any colour: the person's), shoes
    T_SUITP = put_tile("suit_plain", load_image(asset("clothes", "male_casualsuit05", "male_casualsuit05_ao.png")), "ao")
    put_normal("suit_plain", asset("clothes", "male_casualsuit05", "male_casualsuit05_normal.png"))
    outfit_files("jacket", lambda r: [Part(SUIT, T_SUITP, by_island, ratio=r("suit")), Part(shoes, T_SHOES, R_SHOE, ratio=r("boots")),
                                      body_skin_part(r("body"), False, False, ("male_casualsuit05", "shoes01"), far(r, SEEN_SLEEVED))])

# =====================================================================================
# 3b. BUILDS (people_body_<outfit>_b<k>): other bodies, each on joints of its own
#
# (2026-11-30, the owner: "make some builds"; until then everybody had the soldier's body and a
#  woman was that body reshaped in cube_skin.vert.) A build is a whole MakeHuman human - gender,
#  build, proportions, bust - with MPFB's game-engine rig fitted to it: the joints are where
#  that body's own are. Its file's bone table carries them; the game puts the soldier's pose on
#  them (player_body.cpp body_push_pose: each bone keeps its turn, the joints their own places).
#  Every MakeHuman base mesh has the same vertices: the weights are the soldier's, vertex for
#  vertex, and every garment is fitted to the build by MPFB itself.
#
#  THE NECK IS SHARED. Every head (section 5) must fit every body of its sex at the collar. So a
#  build is scaled (as a whole, from the feet) until its neck is at the soldier's height, its
#  neck and head joints ARE the soldier's, and the vertices of its neck take the neck of its
#  family - the soldier's for a man, the first woman's for a woman - blending into its own body
#  at the base of the neck. How tall somebody is, the game says (people_look height).
# =====================================================================================
TARGETS = os.path.join(os.path.dirname(TargetService.target_full_path("head-square") or ""), "..")
CANON = np.array([tuple(BASE.matrix_world @ v.co) for v in BASE.data.vertices], np.float32)
_gn = {g.index: g.name for g in BASE.vertex_groups}
CANON_GROUPS = [[(_gn[g.group], g.weight) for g in v.groups if _gn[g.group] in BONE_INDEX and g.weight > 1e-4] for v in BASE.data.vertices]
HEADW = np.array([sum(w for n, w in gs if n in FACE_BONE_NAMES) for gs in CANON_GROUPS], np.float32)
NECKW = np.array([sum(w for n, w in gs if n == "neck_01") for gs in CANON_GROUPS], np.float32)
NECK_RING = NECKW > 0.6
log("faces: %d vertices follow the head, %d the neck" % (int((HEADW > 0.5).sum()), int(NECK_RING.sum())))
CANON_F = None                    # the women's neck (the first woman's build, as made below)
HEADGROUP = {"neck_01", "head"} | set(FACE_BONE_NAMES)


def smoothstep(a, b, x):
    t = np.clip((x - a) / (b - a), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


# (macro: MakeHuman's; 1 slim .. 2 heavy are men, 3 .. 5 women - player_body.cpp kBuild* in step)
BUILDS = [
    (1, False, dict(gender=1.0, age=0.48, muscle=0.55, weight=0.30, proportions=0.75)),               # a slim man
    (2, False, dict(gender=1.0, age=0.64, muscle=0.45, weight=0.90, proportions=0.45)),               # a heavy man
    (3, True,  dict(gender=0.0, age=0.48, muscle=0.50, weight=0.46, proportions=0.90, cupsize=0.62, firmness=0.70)),   # a woman (the women's neck)
    (4, True,  dict(gender=0.0, age=0.45, muscle=0.48, weight=0.34, proportions=1.00, cupsize=0.52, firmness=0.78)),   # slender
    (5, True,  dict(gender=0.0, age=0.52, muscle=0.45, weight=0.64, proportions=0.85, cupsize=0.80, firmness=0.62)),   # curvy
    # an average man (2026-11-30, the owner: "some people have shoulders wider than the terminator" -
    # the soldier's own body, muscle 0.78, was half the civilians and most of the soldiers)
    (6, False, dict(gender=1.0, age=0.50, muscle=0.50, weight=0.50, proportions=0.62)),
]
BUILD_LODS = ((0, lambda k: 0.45 if k == "boots" else 0.55 if k == "vest" else 1.0), (1, lambda k: 0.30), (2, lambda k: 0.09))
SEEN_SKIRT = HAND_BONES | NECK_B | {i for i, n in enumerate(OUT_NAME) if n.endswith("Leg") and not n.endswith("UpLeg")}
SEEN_SHORTS = ARM_BONES | NECK_B | {i for i, n in enumerate(OUT_NAME) if n.endswith(("UpLeg", "Leg"))}


# ---- THE BEACH (2026-12-06; Shoreside's beach, npc::Dress::Beach - player_body.cpp people_look) -------------
# No swimwear exists among the assets, so it is made from what there is, in tiles the atlas already has:
#   men    swim      bare chest, board shorts (the suit's trousers cut above the knee), barefoot
#          swimtee   the T-shirt over the same shorts, barefoot
#          bar       the bartender: shirt and trousers with a short bib apron (the garment's own front faces,
#                    pushed out, in the gloves' black), shoes
#   women  bikini    a bandeau (the sports top without sleeves and shoulders) and briefs
#          swimsuit  one piece
# Briefs and the one-piece are PAINTED ON: the body's own faces, pushed out 3 mm, coloured as a garment - and
# the same faces cut from the skin, so nothing can show through in any pose. The skin under the cut garments
# is a copy of the body with the covered faces cut (MPFB's mask of the whole garment would take the shins).
BODY_VERTS = 13380            # (MakeHuman's base mesh: the body's own vertices come first, helpers and joints after)
SPINE_B = {i for i, n in enumerate(OUT_NAME) if n in ("Hips", "Spine", "Spine1", "Spine2")}
THIGH_B = SPINE_B | {i for i, n in enumerate(OUT_NAME) if n.endswith("UpLeg")}


def body_piece(hm, name, pred, keep, push=0.0, hems=(), hide=None):
    """A copy of a build's base mesh: only the body's faces for which pred(centre, dominant bones) is true
    (keep) or all but those (not keep); push: metres along the normals (a painted-on garment); hems: heights at
    which the piece ends in a level line - the vertices of its edge within 4 cm below one are raised to it (a
    hem along the faces' own edges is a saw)."""
    ob = hm.copy(); ob.data = hm.data.copy(); ob.name = hm.name + "." + name
    bpy.context.scene.collection.objects.link(ob)
    groups = {g.index: BONE_INDEX[g.name] for g in ob.vertex_groups if g.name in BONE_INDEX}
    dom = [max(((g.weight, groups[g.group]) for g in v.groups if g.group in groups), default=(0.0, -1))[1] for v in ob.data.vertices]
    bm = bmesh.new()
    bm.from_mesh(ob.data)
    mw = ob.matrix_world
    kill = []
    for f in bm.faces:
        body = all(v.index < BODY_VERTS for v in f.verts)
        hit = body and (bool(pred(mw @ f.calc_center_median(), [dom[v.index] for v in f.verts])) or
                        (hide is not None and all(v.index in hide for v in f.verts)))      # (hide: vertices a garment's mask hides)
        if hit != keep and (body or keep):
            kill.append(f)
    bmesh.ops.delete(bm, geom=kill, context="FACES")
    if hems:
        inv = mw.inverted()
        for v in {v for e in bm.edges if len(e.link_faces) == 1 for v in e.verts}:
            p = mw @ v.co
            for h in hems:
                if h - 0.04 < p.z < h + 0.03:
                    p.z = h
                    v.co = inv @ p
    bm.to_mesh(ob.data)
    bm.free()
    ob.data.update()
    if push:
        for v in ob.data.vertices:
            v.co = v.co + v.normal * push
        ob.data.update()
    log("piece", ob.name, "faces left", len(ob.data.polygons))
    return ob


def piece_part(ob, tile, region, ratio):
    p = Part(ob, tile, region, lambda dom: not on_head(dom), ratio)
    p.masks = set()
    return p


def level_hem(ob, below, to):
    """The vertices of a garment's open edge under `below` are put at the height `to`: a straight hem."""
    bm = bmesh.new()
    bm.from_mesh(ob.data)
    mw = ob.matrix_world
    inv = mw.inverted()
    for v in {v for e in bm.edges if len(e.link_faces) == 1 for v in e.verts}:
        p = mw @ v.co
        if p.z < below:
            p.z = to
            v.co = inv @ p
    bm.to_mesh(ob.data)
    bm.free()
    ob.data.update()


def mask_verts(hm, garment, bones):
    """The body's vertices that MPFB's mask for `garment` hides and whose dominant bone is one of `bones` (vertex indices)."""
    group = None
    for m in hm.modifiers:
        if m.type == "MASK" and m.name == "Delete." + garment:
            group = hm.vertex_groups.get(m.vertex_group)
    if group is None:
        log("no mask for", garment, "on", hm.name)
        return set()
    bidx = {g.index: BONE_INDEX[g.name] for g in hm.vertex_groups if g.name in BONE_INDEX}
    out = set()
    for v in hm.data.vertices:
        inm = any(g.group == group.index and g.weight > 0.5 for g in v.groups)
        if not inm:
            continue
        dom = max(((g.weight, bidx[g.group]) for g in v.groups if g.group in bidx), default=(0.0, -1))[1]
        if dom in bones:
            out.add(v.index)
    log("mask", garment, ":", len(out), "vertices on the bones asked")
    return out


def beach_men(hm, J, files, suit, tee6_top, tee4, shoes, hips):
    knee, neck = J["calf_l"].z, J["neck_01"].z
    shorts = garment_copy(suit, hm.name + ".boardshorts", lambda ps, dom: min(p.z for p in ps) > hips.z + 0.07 or any(d in ARM_BONES for d in dom) or max(p.z for p in ps) < knee + 0.05)
    under_shorts = lambda c, dom: knee + 0.13 < c.z < hips.z + 0.02 and all(d in THIGH_B for d in dom)
    under_tee = lambda c, dom: hips.z - 0.02 <= c.z < neck - 0.11 and all(d in SPINE_B for d in dom)
    # THE T-SHIRT OVER THE SHORTS (2026-12-07). It ended just under the shorts' waistband (hips + 4.5 cm, raised to a level
    # line - the raised edge turned some of its faces over: holes); the waistband and its belt loops stood out through it
    # in dark notches. Now it hangs over them as a T-shirt does (its own hem, hips - 3 cm), its lower band moved out
    # 1.2 cm (lift_band), and the shorts under it end a centimetre over its hem, their band under the shirt 2.5 cm in (the waistband, its loops and the side
    # pockets stood out through the shirt).
    tee = garment_copy(tee6_top, hm.name + ".beachtee", lambda ps, dom: False)
    lift_band(tee, hips.z + 0.11, hips.z + 0.03, 0.012, (hips.x, hips.y))
    shorts_t = garment_copy(suit, hm.name + ".boardshorts_t", lambda ps, dom: min(p.z for p in ps) > hips.z - 0.02 or any(d in ARM_BONES for d in dom) or max(p.z for p in ps) < knee + 0.05)
    lift_band(shorts_t, hips.z - 0.10, hips.z - 0.05, -0.025, (hips.x, hips.y))
    # (the upper arm's skin under the sleeves goes too - it came through the sleeve as the arm swung up: MPFB's mask)
    sleeves = mask_verts(hm, "male_casualsuit06", ARM_BONES - HAND_BONES)
    skin_a = body_piece(hm, "skin_swim", under_shorts, False)
    skin_b = body_piece(hm, "skin_swimtee", lambda c, dom: under_shorts(c, dom) or under_tee(c, dom), False, hide=sleeves)
    files("swim", lambda r: [Part(shorts, T_SUITP, R_BOTTOM, ratio=r("suit")), piece_part(skin_a, SKIN_Y, R_SKIN, r("body"))])
    files("swimtee", lambda r: [Part(tee, T_TEE6, R_TOP, ratio=r("suit")), Part(shorts_t, T_SUITP, R_BOTTOM, ratio=r("suit")),
                                piece_part(skin_b, SKIN_Y, R_SKIN, r("body"))])
    # the bartender's apron: the front of his shirt and trousers from the chest to the top of the thighs
    cx = hips.x

    def not_apron(ps, dom):
        c = sum(ps, Vector()) / len(ps)
        n = (ps[1] - ps[0]).cross(ps[2] - ps[0])
        if n.length < 1e-9 or n.normalized().y > -0.35 or any(d in ARM_BONES for d in dom):
            return True
        half = 0.12 if c.z > hips.z + 0.16 else 0.17
        return not (hips.z - 0.16 < c.z < neck - 0.24 and abs(c.x - cx) < half)
    apron = garment_copy(tee4, hm.name + ".apron", not_apron)
    for v in apron.data.vertices:
        v.co = v.co + v.normal * 0.007
    apron.data.update()
    files("bar", lambda r: [Part(tee4, T_TEE4, by_island, ratio=r("suit")), Part(apron, GLOVE, R_PLAIN, ratio=r("suit")), Part(shoes, T_SHOES, R_SHOE, ratio=r("boots")),
                            body_skin_part(r("body"), False, False, ("male_casualsuit04", "shoes01"), far(r, SEEN_TEE), human=hm)])


def beach_women(hm, J, files, hips):
    cx, shoulder = hips.x, J["upperarm_l"].z
    mw = hm.matrix_world
    mid = [(mw @ v.co).z for v in hm.data.vertices[:BODY_VERTS] if abs((mw @ v.co).x - cx) < 0.012 and (mw @ v.co).z > 0.5 * hips.z]
    crotch = min(mid)
    log("beach: crotch %.3f, hips %.3f, shoulder %.3f" % (crotch, hips.z, shoulder))
    leg_line = lambda c: c.z > crotch - 0.03 + 0.95 * max(0.0, abs(c.x - cx) - 0.035)        # (cut high on the hip)
    briefs = lambda c, dom: leg_line(c) and c.z < hips.z + 0.045 and not any(d in ARM_BONES for d in dom)
    one = lambda c, dom: leg_line(c) and c.z < shoulder - 0.095 and not any(d in ARM_BONES for d in dom)
    sport = add_clothes_on(hm, "clothes", "female_sportsuit01", "female_sportsuit01.mhclo")
    bandeau = garment_copy(sport, hm.name + ".bandeau", lambda ps, dom: any(d in ARM_BONES for d in dom) or max(p.z for p in ps) > shoulder - 0.075
                           or sum(1 for d in dom if d in LEG_BONES) * 2 > len(dom) or max(p.z for p in ps) < hips.z + 0.10)
    g_briefs, s_briefs = body_piece(hm, "briefs", briefs, True, 0.003, (hips.z + 0.045,)), body_piece(hm, "skin_bikini", briefs, False)
    g_one, s_one = body_piece(hm, "onepiece", one, True, 0.003, (shoulder - 0.095,)), body_piece(hm, "skin_swimsuit", one, False)
    files("bikini", lambda r: [Part(bandeau, SKIN_FLAT, R_TOP, ratio=r("suit")), piece_part(g_briefs, SKIN_FLAT, R_BOTTOM, r("suit")), piece_part(s_briefs, SKIN_Y, R_SKIN, r("body"))])
    files("swimsuit", lambda r: [piece_part(g_one, SKIN_FLAT, R_TOP, r("suit")), piece_part(s_one, SKIN_Y, R_SKIN, r("body"))])


def add_clothes_on(hm, *parts):
    obj = HumanService.add_mhclo_asset(asset(*parts), hm, asset_type="Clothes", subdiv_levels=0, material_type="GAMEENGINE")
    log("added", parts[-1], "to", hm.name, "->", obj.name if obj else None)
    return obj


def make_build(k, female, mac):
    global CANON_F
    macro = TargetService.get_default_macro_info_dict()
    macro.update({"proportions": 0.62, "height": 0.62})
    macro.update(mac)
    macro["race"] = {"asian": 0.0, "caucasian": 1.0, "african": 0.0}
    hm = HumanService.create_human(mask_helpers=True, detailed_helpers=True, extra_vertex_groups=True, feet_on_ground=True,
                                   scale=0.1, macro_detail_dict=macro)
    TargetService.bake_targets(hm)
    if len(hm.data.vertices) != len(CANON):
        raise RuntimeError("build %d: %d vertices, the soldier has %d" % (k, len(hm.data.vertices), len(CANON)))
    mw = hm.matrix_world
    var = np.array([tuple(mw @ v.co) for v in hm.data.vertices], np.float32)
    # the neck at the soldier's height (scaled from the feet), and over the same spot
    ring_s, ring_b = CANON[NECK_RING].mean(axis=0), var[NECK_RING].mean(axis=0)
    s = float(ring_s[2] / ring_b[2])
    var = var * s
    off = ring_s - var[NECK_RING].mean(axis=0)
    off[2] = 0.0
    var = var + off
    family = CANON if not female else (CANON_F if CANON_F is not None else var)
    m = smoothstep(0.05, 0.35, NECKW + HEADW)[:, None]
    final = var * (1.0 - m) + family * m
    if female and CANON_F is None:
        CANON_F = final.copy()
    inv = mw.inverted()
    for i, v in enumerate(hm.data.vertices):
        v.co = inv @ Vector(final[i].tolist())
    hm.data.update()
    # its joints: MPFB's game-engine rig fitted to it (the soldier's rig is that rig and 9 face bones)
    rig = HumanService.add_builtin_rig(hm, "game_engine", import_weights=True)
    rmw = rig.matrix_world
    J, table = {}, []
    for b in bones:
        own = b.name in rig.data.bones and b.name not in HEADGROUP
        src, smw = (rig.data.bones[b.name], rmw) if own else (b, RIG.matrix_world)
        h, t = smw @ src.head_local, smw @ src.tail_local
        J[b.name] = h
        table.append((OUT_NAME[BONE_INDEX[b.name]], BONE_INDEX[b.parent.name] if b.parent else -1, to_game(h), to_game(t)))
    log("build %d (%s): scale %.3f, hips %.3f, shoulders %.3f apart, knees %.3f" % (
        k, "woman" if female else "man", s, J["pelvis"].z, (J["upperarm_l"] - J["upperarm_r"]).length, J["calf_l"].z))
    # THE ARMS ON THE SOLDIER'S LINES (2026-12-08, the skeleton audit). The game puts the soldier's pose on a build by
    # turning each bone as the clip turns the soldier's: a bone that points elsewhere at rest ends elsewhere, and the
    # elbow's hinge (the clip's) is no longer square to the arm. The women's arms hang 5 degrees off his (elbow bent 40
    # degrees at rest, his 46; the hinge 7 degrees off the bones' plane, 13 - 19 off the skin's crease). So the build's
    # upper arm and forearm are turned onto the soldier's directions here, at their own lengths (smallest arcs down the
    # chain, the hand and fingers carried by the forearm's turn; the clavicle and so the shoulder stay where the body
    # has them), and the skin goes with its bones by the weights - before any garment is fitted, so the clothes are
    # fitted to the body as written. Only a build that is off by more than 3 degrees (the men are within 2).
    SJ = {b.name: RIG.matrix_world @ b.head_local for b in bones}
    aim = {"upperarm_l": "lowerarm_l", "lowerarm_l": "hand_l", "upperarm_r": "lowerarm_r", "lowerarm_r": "hand_r"}
    Qr, Gr = {}, {}
    for b in bones:
        p = b.parent.name if b.parent else None
        qp = Qr[p] if p else Quaternion()
        if b.name in aim:
            d_b, d_s = qp @ (J[aim[b.name]] - J[b.name]), SJ[aim[b.name]] - SJ[b.name]
            Qr[b.name] = d_b.normalized().rotation_difference(d_s.normalized()) @ qp
        else:
            Qr[b.name] = qp if p and (p in aim or Qr[p].angle > 1e-6) and b.name not in HEADGROUP else Quaternion()
        Gr[b.name] = J[b.name].copy() if not p else Gr[p] + Qr[p] @ (J[b.name] - J[p])
    worst = max(math.degrees(Qr[n].angle) for n in aim)
    if worst > 3.0 and "noarms" not in argv:
        P = np.array([tuple(mw @ v.co) for v in hm.data.vertices], np.float64)
        moved = 0
        for vi, gs in enumerate(CANON_GROUPS):
            if not any(Qr[n].angle > 1e-6 for n, _ in gs):
                continue
            tot = sum(w for _, w in gs)
            co, acc = Vector(P[vi].tolist()), Vector((0.0, 0.0, 0.0))
            for n, w in gs:
                acc += (w / tot) * (Qr[n] @ (co - J[n]) + Gr[n])
            hm.data.vertices[vi].co = inv @ acc
            moved += 1
        hm.data.update()
        for i, b in enumerate(bones):
            if Qr[b.name].angle > 1e-6 or (b.parent and Qr[b.parent.name].angle > 1e-6):
                h0 = J[b.name]
                t0 = Vector((table[i][3][0] * -1.0, table[i][3][2], table[i][3][1]))          # (to_game's inverse)
                table[i] = (table[i][0], table[i][1], to_game(Gr[b.name]), to_game(Gr[b.name] + Qr[b.name] @ (t0 - h0)))
        log("build %d: arms turned onto the soldier's lines - upper arm %.1f / %.1f deg, forearm %.1f / %.1f deg; %d vertices moved" % (
            k, math.degrees(Qr["upperarm_l"].angle), math.degrees(Qr["upperarm_r"].angle),
            math.degrees((Qr["lowerarm_l"] @ Qr["upperarm_l"].inverted()).angle), math.degrees((Qr["lowerarm_r"] @ Qr["upperarm_r"].inverted()).angle), moved))
        J = {n: Gr[n] for n in J}
    else:
        log("build %d: arms within %.1f deg of the soldier's lines - as made" % (k, worst))
    # THE WOMEN'S EYES (the skeleton audit): the builds keep the soldier's head joints, and his eye joints stand 0.6 cm
    # behind the cornea of the women's heads (people_head_8..12; 2.0 behind his own) - in front of the eyeball's centre,
    # so a turning eye slid across its socket. Theirs go to the eyeball's centre: 0.6 cm back (Blender +y).
    if female:
        for i, b in enumerate(bones):
            if b.name in ("eye.L", "eye.R"):
                back = Vector((0.0, 0.006, 0.0))
                J[b.name] = J[b.name] + back
                h, t = table[i][2], table[i][3]
                table[i] = (table[i][0], table[i][1], (h[0], h[1], h[2] + 0.006), (t[0], t[1], t[2] + 0.006))
    # the soldier's weights, vertex for vertex (the garments take theirs from these)
    for g in list(hm.vertex_groups):
        if g.name in BONE_INDEX:
            hm.vertex_groups.remove(g)
    made = {}
    for vi, gs in enumerate(CANON_GROUPS):
        for n, w in gs:
            if n not in made:
                made[n] = hm.vertex_groups.new(name=n)
            made[n].add([vi], w, "REPLACE")
    return hm, J, table


def build_outfits(k, female, hm, J, table):
    tag = "_b%d" % k
    forearm = {BONE_INDEX["lowerarm_l"]: (J["lowerarm_l"], J["hand_l"]), BONE_INDEX["lowerarm_r"]: (J["lowerarm_r"], J["hand_r"])}
    hips = J["pelvis"]

    def files(name, parts_of):
        for lod, rat in BUILD_LODS:
            fname = "people_body_%s%s%s.qchar" % (name, tag, "" if lod == 0 else "_lod%d" % lod)
            SIZES[fname[:-6]] = write_file(fname, parts_of(rat), neck_cap=False, table=table)      # (as above: no disc)

    def skin(r, masks, seen, gloved=False):
        return body_skin_part(r("body"), gloved, False, masks, far(r, seen), human=hm)

    suit = add_clothes_on(hm, "clothes", "male_casualsuit05", "male_casualsuit05.mhclo")
    boots = add_clothes_on(hm, "clothes", "culturalibre_male_boots", "culturalibre_male_boots.mhclo")
    shoes = add_clothes_on(hm, "clothes", "shoes01", "shoes01.mhclo")
    work = add_clothes_on(hm, "clothes", "male_worksuit01", "male_worksuit01.mhclo")
    tee6 = add_clothes_on(hm, "clothes", "male_casualsuit06", "male_casualsuit06.mhclo")
    tee6_top = tee6.copy(); tee6_top.data = tee6.data.copy(); tee6_top.name = hm.name + ".tee6top"
    bpy.context.scene.collection.objects.link(tee6_top)
    cut_faces(tee6_top, lambda ps, dom: max(p.z for p in ps) < hips.z - 0.03)
    trousers = suit.copy(); trousers.data = suit.data.copy(); trousers.name = hm.name + ".trousers"
    bpy.context.scene.collection.objects.link(trousers)
    cut_faces(trousers, lambda ps, dom: min(p.z for p in ps) > hips.z + 0.07 or any(d in ARM_BONES for d in dom))
    tee_over = tee_over_trousers(tee6_top, trousers, hips)
    files("tee", lambda r: [Part(tee_over, T_TEE6, R_TOP, ratio=r("suit")), Part(trousers, T_SUIT, R_CAMO, ratio=r("suit")),
                            Part(boots, T_BOOTS, R_GEAR, ratio=r("boots")), skin(r, ("culturalibre_male_boots", "male_casualsuit06"), SEEN_TEE)])
    files("work", lambda r: [Part(work, T_WORK, lambda dom: R_BOTTOM, ratio=r("suit")), Part(boots, T_BOOTS, R_GEAR, ratio=r("boots")),
                             skin(r, ("male_worksuit01", "culturalibre_male_boots"), SEEN_TEE)])
    if not female:
        fat = suit.copy(); fat.data = suit.data.copy(); fat.name = hm.name + ".fatigues"
        bpy.context.scene.collection.objects.link(fat)
        cuff = rolled_sleeves(fat, forearm)
        files("fatigues", lambda r: [Part(fat, T_SUIT, R_CAMO, ratio=r("suit")), Part(cuff, T_SUIT, R_CAMO, ratio=r("suit")),
                                     Part(boots, T_BOOTS, R_GEAR, ratio=r("boots")), skin(r, ("culturalibre_male_boots",), SEEN_ROLLED)])
        tee4 = add_clothes_on(hm, "clothes", "male_casualsuit04", "male_casualsuit04.mhclo")
        files("civil", lambda r: [Part(tee4, T_TEE4, by_island, ratio=r("suit")), Part(shoes, T_SHOES, R_SHOE, ratio=r("boots")),
                                  skin(r, ("male_casualsuit04", "shoes01"), SEEN_TEE)])
        files("jacket", lambda r: [Part(suit, T_SUITP, by_island, ratio=r("suit")), Part(shoes, T_SHOES, R_SHOE, ratio=r("boots")),
                                   skin(r, ("male_casualsuit05", "shoes01"), SEEN_SLEEVED)])
        beach_men(hm, J, files, suit, tee6_top, tee4, shoes, hips)
        return
    # A WOMAN: the soldier's kit on her, and her own clothes - a blouse and a skirt (the offices),
    # a T-shirt and jeans, a T-shirt and shorts (the diner, the road)
    vest = add_clothes_on(hm, "clothes", "mindfront_tactical_vest_male", "mindfront_tactical_vest_male.mhclo")
    gloves = add_clothes_on(hm, "clothes", "toigo_gloves_short", "toigo_gloves_short.mhclo")
    files("kit", lambda r: [Part(suit, T_SUIT, R_CAMO, ratio=r("suit")), Part(vest, T_VEST, R_GEAR, ratio=r("vest")),
                            Part(boots, T_BOOTS, R_GEAR, ratio=r("boots")), Part(gloves, T_GLOVES, R_PLAIN, ratio=r("gloves")),
                            skin(r, ("male_casualsuit05", "culturalibre_male_boots", "toigo_gloves_short"), SEEN_SLEEVED, gloved=True)])
    blouse = add_clothes_on(hm, "clothes", "female_elegantsuit01", "female_elegantsuit01.mhclo")
    jeans = add_clothes_on(hm, "clothes", "female_casualsuit01", "female_casualsuit01.mhclo")
    shorts = add_clothes_on(hm, "clothes", "female_casualsuit02", "female_casualsuit02.mhclo")
    dress_shoes = add_clothes_on(hm, "clothes", "shoes03", "shoes03.mhclo")
    t_blouse = put_tile("fblouse", base_color_image(blouse), "grey")          # (the stripes stay, in her colours)
    t_jeans = put_tile("fjeans", base_color_image(jeans), "detail")           # (the print goes)
    t_shorts = put_tile("fshorts", base_color_image(shorts), "detail")
    t_fshoes = put_tile("fshoes", base_color_image(dress_shoes), "grey")
    put_normal("fblouse", asset("clothes", "female_elegantsuit01", "female_elegantsuit01_normal.png"))
    put_normal("fjeans", asset("clothes", "female_casualsuit01", "female_casualsuit01_normal.png"))
    put_normal("fshorts", asset("clothes", "female_casualsuit02", "female_casualsuit02_normal.png"))
    files("blouse", lambda r: [Part(blouse, t_blouse, by_island, ratio=r("suit")), Part(dress_shoes, t_fshoes, R_SHOE, ratio=r("boots")),
                               skin(r, ("female_elegantsuit01", "shoes03"), SEEN_SKIRT)])
    files("jeans", lambda r: [Part(jeans, t_jeans, by_island, ratio=r("suit")), Part(shoes, T_SHOES, R_SHOE, ratio=r("boots")),
                              skin(r, ("female_casualsuit01", "shoes01"), SEEN_TEE)])
    files("shorts", lambda r: [Part(shorts, t_shorts, by_island, ratio=r("suit")), Part(shoes, T_SHOES, R_SHOE, ratio=r("boots")),
                               skin(r, ("female_casualsuit02", "shoes01"), SEEN_SHORTS)])
    beach_women(hm, J, files, hips)


if ONLY != "atlas":
    for k, female, mac in BUILDS:
        hm, J, table = make_build(k, female, mac)
        build_outfits(k, female, hm, J, table)
        for o in set([hm] + list(hm.children) + ([hm.parent] if hm.parent else []) + (list(hm.parent.children) if hm.parent else [])):
            o.hide_set(True)


# =====================================================================================
# 4. Where hair and beard grow: a mask in the skin's own texture space (people_head_*)
#    R scalp hair, G beard, B moustache - from the soldier's head, made for every face
# =====================================================================================
def build_mask():
    x, y, s = LAYOUT["mask"]
    mask = np.zeros((s, s, 3), np.float32)
    me = BASE.data
    uvl = me.uv_layers.active.data
    mw = BASE.matrix_world
    gname = {g.index: g.name for g in BASE.vertex_groups}
    W = np.zeros(len(me.vertices), np.float32)
    J = np.zeros(len(me.vertices), np.float32)
    for v in me.vertices:
        for g in v.groups:
            n = gname.get(g.group, "")
            if n in FACE_BONE_NAMES:
                W[v.index] += g.weight
            if n == "jaw":
                J[v.index] += g.weight
    P = np.array([tuple(mw @ v.co) for v in me.vertices], np.float32)
    eyeL, eyeR = bone_pos("eye.L"), bone_pos("eye.R")
    eye_z = 0.5 * (eyeL.z + eyeR.z)
    hd = bone_pos("head")
    head = W > 0.5
    cx = float(P[head, 0].mean())
    mid = head & (np.abs(P[:, 0] - cx) < 0.012)
    front_y = float(P[mid, 1].min())                       # the nose's tip (forward is -y)
    nose_z = float(P[mid & (P[:, 1] < front_y + 0.004), 2].mean())
    chin_z = float(P[mid & (J > 0.5), 2].min())
    mouth_z = nose_z - 0.42 * (nose_z - chin_z)
    back_y = float(P[head, 1].max())
    cy = 0.5 * (front_y + back_y)
    log("mask: eyes %.3f nose %.3f mouth %.3f chin %.3f, front %.3f back %.3f" % (eye_z, nose_z, mouth_z, chin_z, front_y, back_y))

    def value(p, w, j):
        dx, dy, dz = p[0] - cx, p[1] - cy, p[2]
        ang = math.atan2(abs(dx), -(dy))                  # 0 in front, pi behind
        f = ang / math.pi
        # SCALP: above a hairline that is high in front, at the temples over the ear, low at the nape
        line = eye_z + 0.060 * (1.0 - f) ** 0.6 * (1.0 if f < 0.55 else 1.0) - 0.04 * max(0.0, f - 0.5) * 2.0
        line = eye_z + (0.058 if f < 0.30 else 0.058 - (f - 0.30) / 0.25 * 0.050 if f < 0.55 else 0.008 - (f - 0.55) / 0.45 * 0.115)
        scalp = min(max((dz - line) / 0.012, 0.0), 1.0) * min(max((w - 0.35) / 0.3, 0.0), 1.0)
        # (not the ear: what stands out at the side below the top of the ear)
        if 0.35 < f < 0.75 and dz < eye_z + 0.03 and abs(dx) > 0.068:
            scalp *= max(0.0, 1.0 - (abs(dx) - 0.068) / 0.006)
        # BEARD: the lower face - below the cheekbones, in front of the ear, down under the jaw
        cheek = nose_z - 0.006 + 0.020 * min(abs(dx) / 0.06, 1.0)
        beard = 0.0
        if f < 0.52 and dz < cheek and dz > chin_z - 0.045:
            beard = min((cheek - dz) / 0.014, 1.0)
            beard *= min(max((0.52 - f) / 0.06, 0.0), 1.0)
            if dz < chin_z - 0.005:                           # under the jaw: fades on the throat
                beard *= max(0.0, 1.0 - (chin_z - 0.005 - dz) / 0.035) if f < 0.3 or j > 0.2 else 0.0
            # the lips are not beard
            if abs(dx) < 0.028 and abs(dz - mouth_z) < 0.010 and f < 0.2:
                beard = 0.0
        # MOUSTACHE: between the nose and the upper lip
        mous = 0.0
        if f < 0.18 and abs(dx) < 0.030 and mouth_z + 0.007 < dz < nose_z - 0.006:
            mous = min((dz - mouth_z - 0.007) / 0.004, 1.0) * min((0.030 - abs(dx)) / 0.008, 1.0)
        return scalp, beard, mous

    vals = np.array([value(P[i], W[i], J[i]) for i in range(len(me.vertices))], np.float32)
    # raster: each face of the head, in the skin's texture space (bottom-first rows, as the tiles)
    for poly in me.polygons:
        vi = list(poly.vertices)
        if max(W[i] for i in vi) < 0.2:
            continue
        uv = [uvl[li].uv for li in poly.loop_indices]
        for k in range(1, len(vi) - 1):
            tri = (0, k, k + 1)
            U = np.array([[uv[t][0] * s, uv[t][1] * s] for t in tri], np.float32)
            V = np.array([vals[vi[t]] for t in tri], np.float32)
            x0, y0 = int(max(0, math.floor(U[:, 0].min()))), int(max(0, math.floor(U[:, 1].min())))
            x1, y1 = int(min(s - 1, math.ceil(U[:, 0].max()))), int(min(s - 1, math.ceil(U[:, 1].max())))
            if x1 < x0 or y1 < y0:
                continue
            gx, gy = np.meshgrid(np.arange(x0, x1 + 1) + 0.5, np.arange(y0, y1 + 1) + 0.5)
            (ax, ay), (bx, by), (qx, qy) = U
            den = (by - qy) * (ax - qx) + (qx - bx) * (ay - qy)
            if abs(den) < 1e-9:
                continue
            l0 = ((by - qy) * (gx - qx) + (qx - bx) * (gy - qy)) / den
            l1 = ((qy - ay) * (gx - qx) + (ax - qx) * (gy - qy)) / den
            l2 = 1.0 - l0 - l1
            inside = (l0 >= -0.02) & (l1 >= -0.02) & (l2 >= -0.02)
            if not inside.any():
                continue
            val = l0[..., None] * V[0] + l1[..., None] * V[1] + l2[..., None] * V[2]
            sub = mask[y0:y1 + 1, x0:x1 + 1]
            sub[inside] = np.maximum(sub[inside], np.clip(val[inside], 0.0, 1.0))
    atlas[y:y + s, x:x + s] = mask          # (data, not colour: read as it is - cube.frag undoes the sRGB)
    filled.add("mask")
    log("mask: scalp %.0f%% beard %.0f%% moustache %.0f%% of the tile" % tuple(100.0 * float((mask[..., c] > 0.5).mean()) for c in range(3)))


build_mask()


# =====================================================================================
# 4b. THE FACES' OWN TEXTURES (2026-12-07, "faces far too low resolution"): people_face.jpg + people_face_n.jpg
#
# In the atlas the whole body's skin is one 1024 tile: a face had some 250 texels across - blurred, blotchy,
# and its relief was guessed from the colour at run time. MakeHuman's skin pictures are 2048: the head's
# island of them (FACE_RECT, the same place in every skin) is cut out at its full resolution and set
# 1024 x 2048 per skin - the young, the older and the women's - side by side; the fourth column holds the
# teeth, the tongue and the eyelashes (region 10, R_FACEX). Normalised as the atlas' skin tiles (by the
# whole picture's mean), so a face meets its neck in the same colour.
# people_face_n.jpg, the same layout: r, g the normal (tangent space of the skin's uv, +y up the picture) -
# the picture's own fine detail and pores laid over it, fewer on the lips and lids; b the roughness (an oily
# forehead and nose, wet lips, drier cheeks); a the cavity (pores and creases a little darker) - and in the
# fourth column the eyelashes' coverage. shaders/people.glsl people_face reads both (slot kTexPeople).
# =====================================================================================
FACE_RECT = (0.625, 0.125, 0.375, 0.75)      # u0, v0 (v up), du, dv of the head's island in the skin's uv - people.glsl kFaceRect
FW, FH = 4096, 2048
FACEX = {"teeth": (3072, 1024, 1024), "tongue": (3072, 512, 512), "lash": (3584, 512, 512)}   # people.glsl kFaceX*
R_FACEX = 10


def np_resize(a, w, h):
    """Resizes an (H, W, C) float picture with Blender (rows bottom first, as everything here)."""
    H, W, C = a.shape
    im = bpy.data.images.new("rs", W, H, alpha=True, float_buffer=True)
    im.colorspace_settings.name = "Non-Color"
    rgba = np.ones((H, W, 4), np.float32)
    rgba[..., :C] = a
    im.pixels.foreach_set(rgba.ravel())
    im.scale(w, h)
    out = np.empty(w * h * 4, np.float32)
    im.pixels.foreach_get(out)
    bpy.data.images.remove(im)
    return out.reshape(h, w, 4)[..., :C]


def head_landmarks():
    me = BASE.data
    mw = BASE.matrix_world
    gname = {g.index: g.name for g in BASE.vertex_groups}
    W = np.zeros(len(me.vertices), np.float32); J = np.zeros(len(me.vertices), np.float32)
    for v in me.vertices:
        for g in v.groups:
            n = gname.get(g.group, "")
            if n in FACE_BONE_NAMES:
                W[v.index] += g.weight
            if n == "jaw":
                J[v.index] += g.weight
    P = np.array([tuple(mw @ v.co) for v in me.vertices], np.float32)
    head = W > 0.5
    cx = float(P[head, 0].mean())
    mid = head & (np.abs(P[:, 0] - cx) < 0.012)
    front_y = float(P[mid, 1].min())
    nose_z = float(P[mid & (P[:, 1] < front_y + 0.004), 2].mean())
    chin_z = float(P[mid & (J > 0.5), 2].min())
    eyeL, eyeR = bone_pos("eye.L"), bone_pos("eye.R")
    return dict(W=W, P=P, cx=cx, front_y=front_y, back_y=float(P[head, 1].max()), nose_z=nose_z, chin_z=chin_z,
                mouth_z=nose_z - 0.42 * (nose_z - chin_z), eye_z=0.5 * (eyeL.z + eyeR.z), eyes=(eyeL, eyeR))


def raster_rect(vals, w, h, rect, base):
    """Per-vertex values (N, C) of the soldier's head laid into a w x h picture of the uv rectangle rect
    (u0, v0, du, dv; rows bottom first); texels no face covers keep `base`."""
    me = BASE.data
    uvl = me.uv_layers.active.data
    C = vals.shape[1]
    out = np.zeros((h, w, C), np.float32); out[...] = base
    got = np.zeros((h, w), bool)
    W = LM["W"]
    u0, v0, du, dv = rect
    for poly in me.polygons:
        vi = list(poly.vertices)
        if max(vi) >= BODY_VERTS or max(W[i] for i in vi) < 0.2:
            continue
        uv = [uvl[li].uv for li in poly.loop_indices]
        for k in range(1, len(vi) - 1):
            tri = (0, k, k + 1)
            U = np.array([[(uv[t][0] - u0) / du * w, (uv[t][1] - v0) / dv * h] for t in tri], np.float32)
            V = np.array([vals[vi[t]] for t in tri], np.float32)
            x0, y0 = int(max(0, math.floor(U[:, 0].min()))), int(max(0, math.floor(U[:, 1].min())))
            x1, y1 = int(min(w - 1, math.ceil(U[:, 0].max()))), int(min(h - 1, math.ceil(U[:, 1].max())))
            if x1 < x0 or y1 < y0:
                continue
            gx, gy = np.meshgrid(np.arange(x0, x1 + 1) + 0.5, np.arange(y0, y1 + 1) + 0.5)
            (ax, ay), (bx, by), (qx, qy) = U
            den = (by - qy) * (ax - qx) + (qx - bx) * (ay - qy)
            if abs(den) < 1e-9:
                continue
            l0 = ((by - qy) * (gx - qx) + (qx - bx) * (gy - qy)) / den
            l1 = ((qy - ay) * (gx - qx) + (ax - qx) * (gy - qy)) / den
            l2 = 1.0 - l0 - l1
            inside = (l0 >= -0.02) & (l1 >= -0.02) & (l2 >= -0.02)
            if not inside.any():
                continue
            val = l0[..., None] * V[0] + l1[..., None] * V[1] + l2[..., None] * V[2]
            out[y0:y1 + 1, x0:x1 + 1][inside] = val[inside]
            got[y0:y1 + 1, x0:x1 + 1][inside] = True
    return out, got


def face_vertex_values():
    """Per vertex of the head: (roughness, pores) - an oily T-zone, wet lips, moist lids, drier cheeks."""
    P, cx, fy, by = LM["P"], LM["cx"], LM["front_y"], LM["back_y"]
    eye_z, nose_z, mouth_z, chin_z = LM["eye_z"], LM["nose_z"], LM["mouth_z"], LM["chin_z"]
    cy = 0.5 * (fy + by)
    out = np.zeros((len(P), 2), np.float32)
    for i, p in enumerate(P):
        dx, dz = p[0] - cx, p[2]
        f = math.atan2(abs(dx), -(p[1] - cy)) / math.pi            # 0 in front, 1 behind
        rough, pores = 0.56, 0.55
        if f < 0.55 and dz > eye_z + 0.075:
            pores = 0.4                                             # (the scalp, under any hair)
        if f < 0.22 and eye_z + 0.012 < dz < eye_z + 0.075 and abs(dx) < 0.038:
            rough, pores = 0.42, 0.75                               # the forehead's middle
        if f < 0.16 and abs(dx) < 0.022 and mouth_z + 0.012 < dz < eye_z + 0.008:
            rough, pores = 0.36, 1.0                                # the nose
        if f < 0.40 and abs(dx) > 0.022 and mouth_z - 0.01 < dz < eye_z - 0.02:
            pores = 0.85                                            # the cheeks
        if f < 0.16 and abs(dx) < 0.012 and chin_z - 0.005 < dz < mouth_z - 0.012:
            rough = 0.48                                            # the chin's point
        for e in LM["eyes"]:
            d = math.sqrt((p[0] - e.x) ** 2 + (p[2] - e.z) ** 2)
            if d < 0.022 and p[1] < e.y + 0.01:
                t = d / 0.022
                rough, pores = rough * t + 0.40 * (1.0 - t), pores * t + 0.15 * (1.0 - t)   # the lids
        if f < 0.22 and abs(dx) < 0.027 and abs(dz - mouth_z) < 0.0095:
            rough, pores = 0.30, 0.05                               # the lips
        out[i] = (rough, pores)
    return out


def make_face_textures():
    col = np.zeros((FH, FW, 3), np.float32)
    nrm = np.zeros((FH, FW, 4), np.float32); nrm[...] = (0.5, 0.5, 0.6, 1.0)
    vals = face_vertex_values()
    rv, got = raster_rect(vals, 256, 512, FACE_RECT, (0.6, 0.35))
    rv = np_resize(soft_blur(rv, 3), 1024, 2048)                   # (soft edges between the zones)
    u0, v0, du, dv = FACE_RECT
    rng = np.random.default_rng(1207)
    for k, name in enumerate(("young_lightskinned_male_diffuse.png", "old_lightskinned_male_diffuse.png", "young_lightskinned_female_diffuse.png")):
        src = image_pixels(load_image(asset("skins", "textures", name)), 2048)[..., :3]
        mean = image_pixels(load_image(asset("skins", "textures", name)), 1024)[..., :3].reshape(-1, 3).mean(axis=0)   # (the atlas tile's own mean: the same colour)
        crop = src[int(v0 * 2048):int((v0 + dv) * 2048), int(u0 * 2048):int((u0 + du) * 2048)]
        crop = np_resize(crop, 1024, 2048)
        lin = crop / np.maximum(mean, 1e-3) * 0.5
        col[:, k * 1024:(k + 1) * 1024] = srgb_encode(lin)
        # the relief: the picture's own fine detail (creases, pores it shows) and pores laid over it
        lum = (crop @ np.array([0.2126, 0.7152, 0.0722], np.float32)) / max(float(mean @ np.array([0.2126, 0.7152, 0.0722], np.float32)), 1e-3)
        hp = lum - soft_blur(lum, 5)
        hp = np.clip(hp / max(float(hp.std()), 1e-4), -3.0, 3.0)
        imp = (rng.random((2048, 1024)) < 1.0 / 26.0).astype(np.float32) * rng.uniform(0.5, 1.0, (2048, 1024)).astype(np.float32)
        pores = -box_blur(imp, 1) * 3.0
        fine = soft_blur(rng.standard_normal((2048, 1024)).astype(np.float32), 1)      # (the skin's fine grain)
        h = 0.35 * hp + rv[..., 1] * (0.55 * pores + 0.25 * fine)
        n = relief_normal(h, 0.9)
        cav = np.clip(1.0 + 0.10 * np.minimum(h, 0.0), 0.7, 1.0)
        nrm[:, k * 1024:(k + 1) * 1024, 0:2] = n[..., 0:2]
        nrm[:, k * 1024:(k + 1) * 1024, 2] = np.clip(rv[..., 0] + 0.04 * np.maximum(-h, 0.0), 0.2, 0.9)
        nrm[:, k * 1024:(k + 1) * 1024, 3] = cav
        log("face texture", k, name, "mean", tuple(round(float(c), 4) for c in mean))
    # the fourth column: teeth, tongue, eyelashes (as painted; the lashes' coverage in the normal picture's alpha)
    for key, path, rough in (("teeth", asset("teeth", "materials", "teeth.png"), 0.22), ("tongue", asset("tongue", "tongue01", "tongue01_diffuse.png"), 0.34),
                             ("lash", asset("eyelashes", "eyelashes01", "eyelashes01.png"), 0.5)):
        x, y, s = FACEX[key]
        px = image_pixels(load_image(path), s)
        col[y:y + s, x:x + s] = srgb_encode(px[..., :3])
        nrm[y:y + s, x:x + s] = (0.5, 0.5, rough, 1.0)
        if key == "lash":                   # (the lashes' colour is the person's: their tile holds the coverage, as data)
            col[y:y + s, x:x + s] = np.repeat(np.clip(px[..., 3:4], 0.0, 1.0), 3, axis=2)
    img = bpy.data.images.new("people_face", FW, FH, alpha=False)
    img.colorspace_settings.name = "Non-Color"
    img.pixels.foreach_set(np.concatenate([col, np.ones((FH, FW, 1), np.float32)], axis=2).ravel())
    img.file_format = "JPEG"
    img.filepath_raw = os.path.join(OUT, "people_face.jpg")
    bpy.context.scene.render.image_settings.quality = 94
    img.save()
    # (as JPEG too: the pores are noise, which a PNG cannot pack - 14 MB; the cavity is folded into the colour)
    col[:, :3 * 1024] = srgb_encode(srgb_decode(col[:, :3 * 1024]) * nrm[:, :3 * 1024, 3:4])
    img.pixels.foreach_set(np.concatenate([col, np.ones((FH, FW, 1), np.float32)], axis=2).ravel())
    img.save()
    nimg = bpy.data.images.new("people_face_n", FW, FH, alpha=False)
    nimg.colorspace_settings.name = "Non-Color"
    nrm[..., 3] = 1.0
    nimg.pixels.foreach_set(nrm.ravel())
    nimg.file_format = "JPEG"
    nimg.filepath_raw = os.path.join(OUT, "people_face_n.jpg")
    nimg.save()
    SIZES["people_face.jpg"] = os.path.getsize(img.filepath_raw)
    SIZES["people_face_n.jpg"] = os.path.getsize(nimg.filepath_raw)
    log("wrote people_face.jpg %d, people_face_n.jpg %d bytes" % (SIZES["people_face.jpg"], SIZES["people_face_n.jpg"]))


# ---- teeth, tongue and eyelashes in every head (2026-12-07: an open mouth was a dark red hole, no lashes) ----
from bl_ext.blender_org.mpfb.entities.clothes.mhclo import Mhclo
from mathutils.kdtree import KDTree
TEETH_VERTS = 800                      # (the teeth's ~800 vertices are seen only in a close-up; the tongue keeps its 226)


def nearest_weights(obj, per_vertex):
    """weights(p) for write_file: those of obj's vertex nearest p (decimation moves vertices a little)."""
    mw = obj.matrix_world
    kd = KDTree(len(obj.data.vertices))
    for v in obj.data.vertices:
        kd.insert(mw @ v.co, v.index)
    kd.balance()
    return lambda p: per_vertex[kd.find(p)[1]]


def lash_weights(obj, mhclo_path):
    """The lashes follow the lids: each vertex takes the weights of the skin it is fitted to (its .mhclo)."""
    m = Mhclo()
    m.load(mhclo_path)
    per = []
    for i in range(len(obj.data.vertices)):
        acc = {}
        e = m.verts.get(i) if isinstance(m.verts, dict) else (m.verts[i] if i < len(m.verts) else None)
        if e:
            for bv, bw in zip(e["verts"], e["weights"]):
                if bv < len(CANON_GROUPS):
                    for n, w in CANON_GROUPS[bv]:
                        acc[BONE_INDEX[n]] = acc.get(BONE_INDEX[n], 0.0) + w * bw
        ws = sorted(acc.items(), key=lambda t: -t[1])[:4]
        per.append(ws if ws and sum(w for _, w in ws) > 1e-4 else [(BONE_INDEX["head"], 1.0)])
    return nearest_weights(obj, per)


def jaw_pieces(obj, all_jaw):
    """Per vertex: on the jaw? Teeth: the lower row, each connected piece (a tooth, a gum) as a whole, split at the widest
    gap between the pieces' heights (the bite); the tongue (all_jaw) wholly."""
    mw = obj.matrix_world
    zs = [(mw @ v.co).z for v in obj.data.vertices]
    par = list(range(len(zs)))

    def find(a):
        while par[a] != a:
            par[a] = par[par[a]]
            a = par[a]
        return a
    for e in obj.data.edges:
        ra, rb = find(e.vertices[0]), find(e.vertices[1])
        if ra != rb:
            par[rb] = ra
    isl = {}
    for i, z in enumerate(zs):
        isl.setdefault(find(i), []).append(z)
    # (the bite: two rows by two-means over the pieces' mean heights, weighted by their vertices - "the widest gap
    #  between the pieces' heights" put 504 or 2860 of 3868 vertices on the jaw, head by head; 2026-12-07)
    #  The gums of both rows are ONE piece (1852 of teeth_base's 3868 vertices): the bite comes from the teeth (the
    #  small pieces), and a piece that spans it is split vertex by vertex.)
    small = [v for v in isl.values() if len(v) * 8 < len(zs)] or list(isl.values())
    pm = [(sum(v) / len(v), len(v)) for v in small]
    lo, hi = min(m for m, _ in pm), max(m for m, _ in pm)
    for _ in range(50):
        mid = 0.5 * (lo + hi)
        a = [(m, c) for m, c in pm if m < mid]
        b = [(m, c) for m, c in pm if m >= mid]
        if not a or not b:
            break
        lo2 = sum(m * c for m, c in a) / sum(c for _, c in a)
        hi2 = sum(m * c for m, c in b) / sum(c for _, c in b)
        if abs(lo2 - lo) < 1e-7 and abs(hi2 - hi) < 1e-7:
            break
        lo, hi = lo2, hi2
    bite = 0.5 * (lo + hi) if len(pm) > 1 else 0.5 * (min(zs) + max(zs))
    mean_of = {r: sum(v) / len(v) for r, v in isl.items()}
    big = {r for r, v in isl.items() if len(v) * 8 >= len(zs)}
    on = [bool(all_jaw or ((zs[i] if find(i) in big else mean_of[find(i)]) < bite)) for i in range(len(zs))]
    log(obj.name, "%d pieces, the bite at %.4f: %d of %d vertices on the jaw" % (len(isl), bite, sum(on), len(on)))
    return on


def mouth_weights(obj, all_jaw):
    """Teeth: the lower row follows the jaw, the upper the head (jaw_pieces); the tongue lies on the jaw."""
    jaw, head = [(BONE_INDEX["jaw"], 1.0)], [(BONE_INDEX["head"], 1.0)]
    per = [jaw if o else head for o in jaw_pieces(obj, all_jaw)]
    log(obj.name, "on the jaw: %d of %d vertices" % (sum(1 for p in per if p is jaw), len(per)))
    return nearest_weights(obj, per)


def mouth_parts(hm, lod, have=None):
    """Lashes, teeth and tongue fitted to the human hm (have: objects already fitted - the soldier's file).
    Returns (Part list, objects made)."""
    have = dict(have or {})
    made = []
    specs = (("lash", "Eyelashes", ("eyelashes", "eyelashes01", "eyelashes01.mhclo")),
             ("teeth", "Teeth", ("teeth", "teeth_base", "teeth_base.mhclo")),
             ("tongue", "Tongue", ("tongue", "tongue01", "tongue01.mhclo")))
    for key, kind, parts in specs:
        if key not in have:
            o = HumanService.add_mhclo_asset(asset(*parts), hm, asset_type=kind, subdiv_levels=0, material_type="GAMEENGINE")
            for mm in list(o.modifiers):
                o.modifiers.remove(mm)
            have[key] = o
            made.append(o)
    return have, made


def mouth_part_list(have, lod):
    if lod >= 2:
        return []
    x, y, s = FACEX["lash"]
    t = lambda k: (FACEX[k][0] / FW, FACEX[k][1] / FH, FACEX[k][2] / FW, FACEX[k][2] / FH)
    nt = len(have["teeth"].data.vertices)
    tr = min(1.0, TEETH_VERTS / max(nt, 1)) * (1.0 if lod == 0 else 0.45)
    teeth = Part(have["teeth"], t("teeth"), R_FACEX, ratio=tr, weights=have["teeth_w"])
    teeth.split = have.get("teeth_on")
    return [Part(have["lash"], t("lash"), R_FACEX, weights=have["lash_w"]),
            teeth,
            Part(have["tongue"], t("tongue"), R_FACEX, ratio=1.0 if lod == 0 else 0.5, weights=have["tongue_w"])]


def mouth_weigh(have):
    have["lash_w"] = lash_weights(have["lash"], asset("eyelashes", "eyelashes01", "eyelashes01.mhclo"))
    have["teeth_w"] = mouth_weights(have["teeth"], False)
    have["teeth_on"] = nearest_weights(have["teeth"], jaw_pieces(have["teeth"], False))
    have["tongue_w"] = mouth_weights(have["tongue"], True)


# =====================================================================================
# 4c. FACE SHAPES (2026-12-07, cinematic talk): the 52 standard face units (the face trackers' set) of MakeHuman's CC0 pack
# "faceunits01" (<face_packs>/faceunits01/targets/faceunits/<name>.target; VIBE_FACE_PACKS, default the
# folder face_assets beside <mh_assets>) as sparse per-vertex deltas in each FULL-DETAIL head file
# (people_head_<n>.qchar, LOD 0): a section after the indices, "QFM1" (docs/ARCHITECTURE.md "Face shapes";
# the game's reader is src/engine/face_morph_data.h). The other levels keep the bones and the shader's pushes.
# The keys are the pack's, made stronger where the test (face_shapes_test.py) found them weak - tune_face_keys:
# a smile lifts the cheeks and the lower lids and folds the skin from the nose's wing to past the mouth's
# corner; a frown pulls the corners and the chin down; the brows gather and lower, or lift the forehead;
# rolling the lower lip in (f / v) takes it up under the upper teeth. Brows, lashes, teeth and tongue get
# the face's deltas through their .mhclo (as fitted); the eyeballs stay on their bones.
# =====================================================================================
FACE_UNIT_NAMES = ["eyeBlinkLeft", "eyeLookDownLeft", "eyeLookInLeft", "eyeLookOutLeft", "eyeLookUpLeft", "eyeSquintLeft", "eyeWideLeft",
         "eyeBlinkRight", "eyeLookDownRight", "eyeLookInRight", "eyeLookOutRight", "eyeLookUpRight", "eyeSquintRight", "eyeWideRight",
         "jawForward", "jawLeft", "jawRight", "jawOpen", "mouthClose", "mouthFunnel", "mouthPucker", "mouthLeft", "mouthRight",
         "mouthSmileLeft", "mouthSmileRight", "mouthFrownLeft", "mouthFrownRight", "mouthDimpleLeft", "mouthDimpleRight",
         "mouthStretchLeft", "mouthStretchRight", "mouthRollLower", "mouthRollUpper", "mouthShrugLower", "mouthShrugUpper",
         "mouthPressLeft", "mouthPressRight", "mouthLowerDownLeft", "mouthLowerDownRight", "mouthUpperUpLeft", "mouthUpperUpRight",
         "browDownLeft", "browDownRight", "browInnerUp", "browOuterUpLeft", "browOuterUpRight", "cheekPuff", "cheekSquintLeft",
         "cheekSquintRight", "noseSneerLeft", "noseSneerRight", "tongueOut"]
AK = {n: i for i, n in enumerate(FACE_UNIT_NAMES)}
FACE_PACKS = os.environ.get("VIBE_FACE_PACKS") or os.path.join(os.path.dirname(ASSETS), "face_assets")
FACE_UNITS = os.path.join(FACE_PACKS, "faceunits01", "targets", "faceunits")
# (per key: the pack's delta times this - the test's weak ones up)
KEY_GAIN = {"mouthSmileLeft": 1.45, "mouthSmileRight": 1.45, "mouthFrownLeft": 1.35, "mouthFrownRight": 1.35, "browDownLeft": 1.25,
            "browDownRight": 1.25, "browInnerUp": 1.2, "browOuterUpLeft": 1.2, "browOuterUpRight": 1.2, "cheekSquintLeft": 1.3,
            "cheekSquintRight": 1.3}


def face_unit_deltas(hm):
    """(K, vertices, 3) world deltas of the face units on the human hm as it is now; the keys are removed again."""
    if not os.path.isdir(FACE_UNITS):
        log("NO face units at", FACE_UNITS, "- heads without face shapes")
        return None
    had = set(hm.data.shape_keys.key_blocks.keys()) if hm.data.shape_keys else None
    for n in FACE_UNIT_NAMES:
        p = os.path.join(FACE_UNITS, n + ".target")
        if os.path.exists(p):
            TargetService.load_target(hm, p, weight=0.0, name=n)
    kb = hm.data.shape_keys.key_blocks
    nv = len(hm.data.vertices)
    base = np.empty(nv * 3, np.float32)
    kb[0].data.foreach_get("co", base)
    base = base.reshape(-1, 3)
    M = np.array(hm.matrix_world.to_3x3(), np.float32)
    D = np.zeros((len(FACE_UNIT_NAMES), nv, 3), np.float32)
    got = 0
    for k, n in enumerate(FACE_UNIT_NAMES):
        if n in kb and (had is None or n not in had):
            co = np.empty(nv * 3, np.float32)
            kb[n].data.foreach_get("co", co)
            D[k] = (co.reshape(-1, 3) - base) @ M.T
            got += 1
    for k in [k for k in kb if had is None or k.name not in had][::-1]:
        if had is None and k == kb[0]:
            continue
        hm.shape_key_remove(k)
    if had is None and hm.data.shape_keys:
        hm.shape_key_remove(hm.data.shape_keys.key_blocks[0])
    log(hm.name, "face units:", got, "of", len(FACE_UNIT_NAMES))
    return D


def front_near(P, ok, x, z, r=0.006):
    """The front-most vertex (least y: the face looks toward -y) within r of (x, z) seen from the front."""
    sel = ok & (np.abs(P[:, 0] - x) < r) & (np.abs(P[:, 2] - z) < r)
    if not sel.any():
        sel = ok & (np.abs(P[:, 0] - x) < 2.5 * r) & (np.abs(P[:, 2] - z) < 2.5 * r)
    i = np.nonzero(sel)[0]
    return P[i[np.argmin(P[i, 1])]]


def gauss(P, c, r):
    d = P - np.asarray(c, np.float32)
    return np.exp(-(d * d).sum(axis=1) / (r * r))


def tune_face_keys(D, P, W, J, eyes):
    """The weak keys of the pack made stronger, and the corrective parts added (world metres; x across, -y forward, z up).
    P: the face's vertices; W: how much each follows the head's bones; J: the jaw; eyes: the eyeballs' centres (L, R)."""
    ok = (W > 0.5) & (np.arange(len(P)) < BODY_VERTS)
    head = W > 0.5
    cx = float(P[head, 0].mean())
    mid = ok & (np.abs(P[:, 0] - cx) < 0.012)
    front_y = float(P[mid, 1].min())
    nose_z = float(P[mid & (P[:, 1] < front_y + 0.004), 2].mean())
    chin_z = float(P[mid & (J > 0.5), 2].min())
    mouth_z = nose_z - 0.42 * (nose_z - chin_z)
    eye_z = 0.5 * (eyes[0][2] + eyes[1][2])
    face = ok & (P[:, 1] < front_y + 0.06)
    for n, g in KEY_GAIN.items():
        D[AK[n]] *= g
    m = face[:, None].astype(np.float32)

    def side_of(k):
        a = np.linalg.norm(D[k], axis=1) * ok
        return 1.0 if P[int(np.argmax(a)), 0] > cx else -1.0
    for sd in ("Left", "Right"):
        ks = AK["mouthSmile" + sd]
        s = side_of(ks)
        a = np.linalg.norm(D[ks], axis=1) * ok
        C = P[int(np.argmax(a))]                                        # the mouth's corner (it moves most)
        E = eyes[0] if (eyes[0][0] - cx) * s > 0 else eyes[1]
        # the cheek's ball up and a little forward
        A = front_near(P, face, E[0] + s * 0.006, E[2] - 0.030)
        D[ks] += (gauss(P, A, 0.021)[:, None] * np.array((0.0, -0.0018, 0.0056), np.float32)) * m
        # the lower lid pushed up from below
        L = front_near(P, face, E[0], E[2] - 0.015)
        g = gauss(P, L, 0.010) * (P[:, 2] < E[2] - 0.004)
        D[ks] += g[:, None] * np.array((0.0, -0.0004, 0.0019), np.float32) * m
        # the fold from the nose's wing down past the mouth's corner: the cheek bulges out over a crease
        Nw = front_near(P, face, cx + s * 0.019, nose_z + 0.004)
        Ce = C + np.array((s * 0.009, 0.0, -0.006), np.float32)
        ax = np.array((Ce[0] - Nw[0], Ce[2] - Nw[2]), np.float32)
        Lx = float(np.linalg.norm(ax))
        ax /= max(Lx, 1e-6)
        out = np.array((ax[1], -ax[0]), np.float32)
        if out[0] * s < 0.0:
            out = -out                                                   # (away from the mouth)
        q = np.stack((P[:, 0] - Nw[0], P[:, 2] - Nw[2]), axis=1)
        t = np.clip((q @ ax) / Lx, 0.0, 1.0)
        sd_ = q @ out
        along = np.sin(np.pi * np.clip((q @ ax) / Lx * 0.9 + 0.05, 0.0, 1.0)) ** 0.6
        bulge = 0.0042 * np.exp(-((sd_ - 0.0075) / 0.0070) ** 2) - 0.0014 * np.exp(-(sd_ / 0.0028) ** 2)
        near = (np.abs(P[:, 1] - (Nw[1] + t * (Ce[1] - Nw[1]))) < 0.02)
        D[ks][:, 1] -= bulge * along * near * face
        # the corner's own pull a little further up and out
    for sd in ("Left", "Right"):
        kf = AK["mouthFrown" + sd]
        a = np.linalg.norm(D[kf], axis=1) * ok
        C = P[int(np.argmax(a))]
        B = front_near(P, face, C[0], C[2] - 0.013)
        D[kf] += gauss(P, B, 0.012)[:, None] * np.array((0.0, -0.0004, -0.0022), np.float32) * m
        # the chin's ball up a little (the pout of a frown), half from each side
        Ch = front_near(P, face, cx, chin_z + 0.012)
        D[kf] += 0.5 * gauss(P, Ch, 0.012)[:, None] * np.array((0.0, -0.0010, 0.0016), np.float32) * m
    for sd in ("Left", "Right"):
        kb_ = AK["browDown" + sd]
        s = side_of(kb_)
        Ib = front_near(P, face, cx + s * 0.016, eye_z + 0.024, 0.008)
        D[kb_] += gauss(P, Ib, 0.014)[:, None] * np.array((-s * 0.0026, -0.0006, -0.0018), np.float32) * m
        G = front_near(P, face, cx, eye_z + 0.016)
        D[kb_] += 0.5 * gauss(P, G, 0.008)[:, None] * np.array((0.0, -0.0012, 0.0004), np.float32) * m
    F = front_near(P, face, cx, eye_z + 0.050, 0.010)
    D[AK["browInnerUp"]] += gauss(P, F, 0.030)[:, None] * np.array((0.0, 0.0, 0.0016), np.float32) * m
    # f / v: the lower lip rolls in AND up, under the upper teeth's edge (the pack only takes it back)
    Bl = front_near(P, face, cx, mouth_z - 0.007)
    g = gauss(P, Bl, 0.013) * (P[:, 2] < mouth_z + 0.001) * (np.abs(P[:, 0] - cx) < 0.032)
    D[AK["mouthRollLower"]] += g[:, None] * np.array((0.0, 0.0026, 0.0040), np.float32) * m
    # (2026-12-07 "voice") THE LOWER LIP'S INSIDE WITH THE JAW: in the pack's jawOpen the skin behind the lower lip's front
    # stays up while the lip comes down - at full open it stretched into a grey sheet over the mouth's floor and hid the
    # lower teeth. That skin turns with the jaw as the teeth do (the turn fitted to the jaw's own vertices, as
    # rigid_jaw_deltas), more the deeper behind the lip's front it lies.
    j = AK["jawOpen"]
    d = D[j]
    okj = ((W > 0.5) | (J > 0.5)) & (np.arange(len(P)) < BODY_VERTS)          # (the face and the jaw: W is the head bone's share only)
    sel = (J > 0.95) & (np.linalg.norm(d, axis=1) > 0.002)          # (the jaw's own: helpers inside the mouth - no skin is wholly on it)
    if sel.sum() >= 8:
        y, z = P[sel, 1], P[sel, 2]
        A = np.zeros((2 * len(y), 4), np.float64)
        A[0::2] = np.stack([y, -z, -np.ones_like(y), np.zeros_like(y)], 1)
        A[1::2] = np.stack([z, y, np.zeros_like(y), -np.ones_like(y)], 1)
        rhs = np.empty(2 * len(y), np.float64)
        rhs[0::2] = d[sel, 1]; rhs[1::2] = d[sel, 2]
        a, b, e, f = np.linalg.lstsq(A, rhs, rcond=None)[0]
        t = math.atan2(b, 1.0 + a)
        cy, cz = np.linalg.solve(np.array([[a, -b], [b, a]]), np.array([e, f]))
        c_, s_ = math.cos(t), math.sin(t)
        ry, rz = P[:, 1] - cy, P[:, 2] - cz
        R = np.stack([np.zeros(len(P)), c_ * ry - s_ * rz - ry, s_ * ry + c_ * rz - rz], 1).astype(np.float32)
        box = okj & (J > 0.3) & (np.abs(P[:, 0] - cx) < 0.030) & (P[:, 2] < mouth_z + 0.002) & (P[:, 2] > mouth_z - 0.016)
        kd = KDTree(int(okj.sum()))
        for i in np.nonzero(okj)[0]:
            kd.insert((float(P[i, 0]), 0.0, float(P[i, 2])), int(i))
        kd.balance()
        wl = np.zeros(len(P), np.float32)
        for i in np.nonzero(box)[0]:
            fy = min(float(P[k, 1]) for _, k, _ in kd.find_range((float(P[i, 0]), 0.0, float(P[i, 2])), 0.003))
            dep = float(P[i, 1]) - fy
            wl[i] = min(max((dep - 0.0015) / 0.0045, 0.0), 1.0)
        wl = wl * wl * (3.0 - 2.0 * wl)
        D[j] = D[j] * (1.0 - wl[:, None]) + R * wl[:, None]
        log("jawOpen: the lower lip's inside turns with the jaw (%.1f degrees): %d vertices, %d wholly" % (math.degrees(t), int((wl > 0.05).sum()), int((wl > 0.95).sum())))
    log("face landmarks: nose tip z %.3f, mouth z %.3f, chin z %.3f, eyes z %.3f" % (nose_z, mouth_z, chin_z, eye_z))
    return D


def carry_deltas(child, mhclo_path, D):
    """The face's deltas on a part fitted to it (its .mhclo: each vertex rides on three of the face's)."""
    m = Mhclo()
    m.load(mhclo_path)
    nc = len(child.data.vertices)
    out = np.zeros((D.shape[0], nc, 3), np.float32)
    idx = [i for i in sorted(m.verts) if i < nc]
    if not idx:
        return out
    vv = np.array([m.verts[i]["verts"] for i in idx], np.int64)
    ww = np.array([m.verts[i]["weights"] for i in idx], np.float32)
    out[:, idx] = (D[:, vv] * ww[None, ..., None]).sum(axis=2)
    return out


def vertex_normals(P, tri):
    fn = np.cross(P[tri[:, 1]] - P[tri[:, 0]], P[tri[:, 2]] - P[tri[:, 0]])
    N = np.zeros_like(P)
    for c in range(3):
        np.add.at(N, tri[:, c], fn)
    return N / np.maximum(np.linalg.norm(N, axis=1, keepdims=True), 1e-12)


FM_ENTRY = np.dtype([("k", "u1"), ("pad", "u1"), ("dp", "<f2", (3,)), ("dn", "<f2", (3,))])


def face_shape_section(parts, out_src, nv):
    """The QFM1 section: key names, then per vertex written its (key, position delta, normal delta) list (game axes,
    the model's metres, half floats); offsets[nv + 1] into the entries, which are sorted by vertex, then key."""
    ev, ek, edp, edn = [], [], [], []
    for pi_, part in enumerate(parts):
        if part.morph is None:
            continue
        D = part.morph
        obj = part.obj
        n = len(obj.data.vertices)
        co = np.empty(n * 3, np.float32)
        obj.data.vertices.foreach_get("co", co)
        M = np.array(obj.matrix_world, np.float32)
        P = co.reshape(-1, 3) @ M[:3, :3].T + M[:3, 3]
        obj.data.calc_loop_triangles()
        tri = np.empty(len(obj.data.loop_triangles) * 3, np.int32)
        obj.data.loop_triangles.foreach_get("vertices", tri)
        tri = tri.reshape(-1, 3)
        N0 = vertex_normals(P, tri)
        # (the triangles' winding decides which way these point: turned to Blender's own normals - an inward set made every
        #  normal delta the wrong way round, and a shaped mouth lit as if dented)
        bn = np.empty(n * 3, np.float32)
        obj.data.vertices.foreach_get("normal", bn)
        sgn = 1.0 if float(np.sum(N0 * (bn.reshape(-1, 3) @ M[:3, :3].T))) >= 0.0 else -1.0
        if sgn < 0.0:
            log(obj.name, "face shapes: its triangles wind inward - normals turned")
        N0 = N0 * sgn
        rows = [(o, s[1]) for o, s in enumerate(out_src) if s is not None and s[0] == pi_]
        if not rows:
            continue
        O = np.array([r[0] for r in rows], np.int64)
        S = np.array([r[1] for r in rows], np.int64)
        for k in range(D.shape[0]):
            d = D[k]
            mv = np.linalg.norm(d[S], axis=1) > 1e-5
            if not mv.any():
                continue
            dn = vertex_normals(P + d, tri) * sgn - N0
            sel = np.nonzero(mv)[0]
            ev.append(O[sel]); ek.append(np.full(len(sel), k, np.int64)); edp.append(d[S[sel]]); edn.append(dn[S[sel]])
    if ev:
        v = np.concatenate(ev); k = np.concatenate(ek); dp = np.concatenate(edp); dn = np.concatenate(edn)
    else:
        v = np.zeros(0, np.int64); k = np.zeros(0, np.int64); dp = np.zeros((0, 3), np.float32); dn = np.zeros((0, 3), np.float32)
    order = np.lexsort((k, v))
    v, k, dp, dn = v[order], k[order], dp[order], dn[order]
    g = np.array((-1.0, 1.0, 1.0), np.float32)
    ent = np.zeros(len(v), FM_ENTRY)
    ent["k"] = k
    ent["dp"] = (dp[:, [0, 2, 1]] * g).astype(np.float16)          # (to_game: -x, z, y)
    ent["dn"] = (dn[:, [0, 2, 1]] * g).astype(np.float16)
    off = np.zeros(nv + 1, np.uint32)
    off[1:] = np.cumsum(np.bincount(v, minlength=nv)).astype(np.uint32)
    b = bytearray(b"QFM1")
    b += struct.pack("<I", len(FACE_UNIT_NAMES))
    for n in FACE_UNIT_NAMES:
        b += struct.pack("<32s", n.encode("ascii"))
    b += struct.pack("<II", nv, len(v))
    b += off.tobytes()
    b += ent.tobytes()
    log("face shapes: %d keys, %d entries over %d of %d vertices, %d bytes" % (len(set(k.tolist())), len(v), int((np.diff(off) > 0).sum()), nv, len(b)))
    return bytes(b)


def mouth_cavity(hm, W, J, mouth):
    """THE MOUTH'S INSIDE (2026-12-07, the owner: "the mouth is bright from the inside"): per part a function(world
    position) -> 0..1, how deep in the mouth - the game darkens it, takes the skin's light through it away and its sky
    glare (people.glsl). The skin: a vertex with the face's own surface in front of it (within 3 mm across) lies inside
    the lips; its depth behind that surface, in a box round the mouth, unless it faces the front (the crease under the lip). Teeth and tongue: their depth behind the lips'
    front - the front teeth a little, the molars and the tongue's back much."""
    mw = hm.matrix_world
    P = np.array([tuple(mw @ v.co) for v in hm.data.vertices], np.float32)
    m3 = mw.to_3x3()
    NY = np.array([(m3 @ v.normal).normalized().y for v in hm.data.vertices], np.float32)
    n = min(len(P), len(W))
    ok = np.zeros(len(P), bool); ok[:n] = (W[:n] > 0.5)
    ok &= np.arange(len(P)) < BODY_VERTS
    cx = float(P[ok, 0].mean())
    mid = ok & (np.abs(P[:, 0] - cx) < 0.012)
    front_y = float(P[mid, 1].min())
    nose_z = float(P[mid & (P[:, 1] < front_y + 0.004), 2].mean())
    jj = np.zeros(len(P), bool); jj[:n] = J[:n] > 0.5
    chin_z = float(P[mid & jj, 2].min())
    mouth_z = nose_z - 0.42 * (nose_z - chin_z)
    lips = mid & (np.abs(P[:, 2] - mouth_z) < 0.010)
    lip_y = float(P[lips, 1].min()) if lips.any() else front_y + 0.02
    kd = KDTree(int(ok.sum()))
    for i in np.nonzero(ok)[0]:
        kd.insert((float(P[i, 0]), 0.0, float(P[i, 2])), int(i))
    kd.balance()
    cav = np.zeros(len(P), np.float32)

    def ss(a, b, x):
        t = min(max((x - a) / (b - a), 0.0), 1.0)
        return t * t * (3.0 - 2.0 * t)
    for i in np.nonzero(ok)[0]:
        x, y, z = (float(c) for c in P[i])
        box = (1.0 - ss(0.026, 0.036, abs(x - cx))) * ss(mouth_z - 0.030, mouth_z - 0.020, z) * (1.0 - ss(mouth_z + 0.012, mouth_z + 0.020, z))
        if box <= 0.0:
            continue
        fy = min(float(P[j, 1]) for _, j, _ in kd.find_range((x, 0.0, z), 0.003))
        # (a surface facing the front is outside even with the lip over it: the crease under the lower lip was
        #  marked and showed as a dark dot on a shut mouth. The inside faces back, up or down.)
        cav[i] = box * ss(0.002, 0.010, y - fy) * (1.0 - ss(0.35, 0.6, -float(NY[i])))
    log(hm.name, "mouth: lips' front y %.3f at z %.3f, %d skin vertices inside" % (lip_y, mouth_z, int((cav > 0.05).sum())))
    skd = KDTree(len(P))
    for i, p in enumerate(P):
        skd.insert(tuple(p), i)
    skd.balance()
    out = {"skin": lambda co: float(cav[skd.find(co)[1]])}
    # (2026-12-07 "voice": the front teeth from 0 - at 0.12 they were grey in an open mouth; the tongue's tip a little
    #  less deep so it is just seen)
    out["teeth"] = lambda co: ss(0.004, 0.042, co.y - lip_y)
    out["tongue"] = lambda co: 0.30 + 0.70 * ss(0.010, 0.045, co.y - lip_y)
    out["obj"] = {"skin": hm, "teeth": mouth.get("teeth"), "tongue": mouth.get("tongue")}
    return out


def with_cavity(parts, C):
    for p in parts:
        for k, o in C["obj"].items():
            if o is not None and p.obj == o:
                p.cavity = C[k]
    return parts


def rigid_jaw_deltas(hm, D, obj, all_jaw):
    K = D.shape[0]
    mw = obj.matrix_world
    Q = np.array([tuple(mw @ v.co) for v in obj.data.vertices], np.float32)
    on = np.array(jaw_pieces(obj, all_jaw), bool)
    out = np.zeros((K, len(Q), 3), np.float32)
    P = np.array([tuple(hm.matrix_world @ v.co) for v in hm.data.vertices], np.float32)
    jw = JAW_W[:len(P)] if len(JAW_W) >= len(P) else np.zeros(len(P), np.float32)
    # jawOpen: a turn about an axis along x through (cy, cz) - d_y = a y - b z - e, d_z = b y + a z - f with a = cos t - 1,
    # b = sin t: linear least squares over the face's vertices wholly on the jaw that move
    j = AK["jawOpen"]
    d = D[j]
    sel = (jw > 0.95) & (np.linalg.norm(d, axis=1) > 0.002)
    if sel.sum() >= 8:
        y, z = P[sel, 1], P[sel, 2]
        A = np.zeros((2 * len(y), 4), np.float64)
        A[0::2] = np.stack([y, -z, -np.ones_like(y), np.zeros_like(y)], 1)
        A[1::2] = np.stack([z, y, np.zeros_like(y), -np.ones_like(y)], 1)
        rhs = np.empty(2 * len(y), np.float64)
        rhs[0::2] = d[sel, 1]; rhs[1::2] = d[sel, 2]
        a, b, e, f = np.linalg.lstsq(A, rhs, rcond=None)[0]
        t = math.atan2(b, 1.0 + a)
        cy, cz = np.linalg.solve(np.array([[a, -b], [b, a]]), np.array([e, f]))
        c, s_ = math.cos(t), math.sin(t)
        ry, rz = Q[:, 1] - cy, Q[:, 2] - cz
        rot = np.stack([np.zeros(len(Q)), c * ry - s_ * rz - ry, s_ * ry + c * rz - rz], 1).astype(np.float32)
        out[j][on] = rot[on]
        log(obj.name, "rigid with the jaw: %d of %d vertices, jawOpen turns %.1f degrees about y %.3f z %.3f" % (on.sum(), len(Q), math.degrees(t), cy, cz))
    else:
        log(obj.name, "rigid with the jaw: no jawOpen fit (%d vertices)" % int(sel.sum()))
    for n in ("jawForward", "jawLeft", "jawRight"):
        k = AK[n]
        m = (jw > 0.95) & (np.linalg.norm(D[k], axis=1) > 1e-4)
        if m.any():
            out[k][on] = D[k][m].mean(axis=0)
    return out


def face_part_deltas(hm, D, brow_obj, brow_name, mouth):
    """Face shapes for the parts that ride on the face: brows, lashes, teeth, tongue (not the eyeballs)."""
    out = {"brow": carry_deltas(brow_obj, asset("eyebrows", brow_name, brow_name + ".mhclo"), D)}
    for key, parts in (("lash", ("eyelashes", "eyelashes01", "eyelashes01.mhclo")), ("teeth", ("teeth", "teeth_base", "teeth_base.mhclo")),
                       ("tongue", ("tongue", "tongue01", "tongue01.mhclo"))):
        out[key] = carry_deltas(mouth[key], asset(*parts), D)
    # (teeth and tongue are NOT skin: carried from the lips through their .mhclo the lower teeth and gums came out in
    #  front of the lower lip at jawOpen, and every lip shape bent them. They are rigid: the lower teeth and the tongue
    #  turn with the jaw - the hinge and the angle fitted to the face's own jawOpen - and shift with jawForward / Left /
    #  Right; the upper teeth never move.)
    for key in ("teeth", "tongue"):
        out[key] = rigid_jaw_deltas(hm, D, mouth[key], key == "tongue")
    j = AK["jawOpen"]
    log("jawOpen: face moves up to %.1f mm, teeth %.1f mm, tongue %.1f mm" % (
        1000 * np.linalg.norm(D[j], axis=1).max(), 1000 * np.linalg.norm(out["teeth"][j], axis=1).max(), 1000 * np.linalg.norm(out["tongue"][j], axis=1).max()))
    return out


def eye_centres(eyes_obj):
    P = np.array([tuple(eyes_obj.matrix_world @ v.co) for v in eyes_obj.data.vertices], np.float32)
    cx = P[:, 0].mean()
    return (P[P[:, 0] > cx].mean(axis=0), P[P[:, 0] <= cx].mean(axis=0))


JAW_W = np.array([sum(w for n, w in gs if n == "jaw") for gs in CANON_GROUPS], np.float32)


LM = head_landmarks()
if ONLY not in ("beach", "faces", "bodies"):
    make_face_textures()
# the soldier's own heads again, now with lashes, teeth and tongue (section 1 wrote them before these existed)
if ONLY not in ("beach", "bodies"):
    SOLDIER_MOUTH, _ = mouth_parts(BASE, 0, {"lash": objs["Human.eyelashes01"], "teeth": objs["Human.teeth_base"]})
    mouth_weigh(SOLDIER_MOUTH)
    # (the soldier's own face, people_head_0: its face shapes too - 4c; the player's soldier_head files have none)
    _P0 = np.array([tuple(BASE.matrix_world @ v.co) for v in BASE.data.vertices], np.float32)
    _D0 = face_unit_deltas(BASE)
    if _D0 is not None:
        _D0 = tune_face_keys(_D0, _P0, HEADW, JAW_W, eye_centres(EYES_OBJ))
        _M0 = face_part_deltas(BASE, _D0, BROWS_OBJ, "eyebrow001", SOLDIER_MOUTH)

    _C0 = mouth_cavity(BASE, HEADW, JAW_W, SOLDIER_MOUTH)

    def _with_shapes(parts, name):
        if name.startswith("people_head_0"):
            with_cavity(parts, _C0)
        if _D0 is None or name != "people_head_0":
            return parts
        for p in parts:
            p.morph = _D0 if p.obj == BASE else _M0["brow"] if p.obj == BROWS_OBJ else next(
                (_M0[k] for k in ("lash", "teeth", "tongue") if SOLDIER_MOUTH[k] == p.obj), None)
        return parts
    for _n, _args, _lod in (("soldier_head", (1.0, 0.30, 0.0), 0), ("soldier_head_lod1", (0.35, 0.08, 0.004), 1), ("soldier_head_lod2", (0.12, 0.08, 0.004, False), 2),
                            ("people_head_0", (1.0, 0.0, 0.0), 0), ("people_head_0_lod1", (0.35, 0.0, 0.0), 1), ("people_head_0_lod2", (0.12, 0.0, 0.0, False), 2)):
        SIZES[_n] = write_file(_n + ".qchar", _with_shapes(soldier_head(*_args) + mouth_part_list(SOLDIER_MOUTH, _lod), _n))


# =====================================================================================
# 5. Faces (people_head_<n>): other people's heads on the soldier
# =====================================================================================

# (age 0.5 = 25 years, 1.0 = 90; race weights; targets: file under MPFB's targets -> weight)
FACES = [
    # 1: a young man of African origin, broad face
    dict(age=0.47, muscle=0.75, weight=0.55, race=(0.0, 0.05, 0.95), brow="eyebrow006", hair=None,
         targets={"head/head-square": 0.35, "nose/nose-scale-horiz-incr": 0.3, "mouth/mouth-scale-horiz-incr": 0.25}),
    # 2: a man in his forties, heavier, fair
    dict(age=0.70, muscle=0.55, weight=0.72, race=(0.0, 1.0, 0.0), brow="eyebrow001", hair="short02",
         targets={"head/head-round": 0.5, "chin/chin-width-incr": 0.4, "neck/neck-scale-horiz-incr": 0.3}),
    # 3: a young man of East Asian origin, lean
    dict(age=0.44, muscle=0.6, weight=0.42, race=(1.0, 0.0, 0.0), brow="eyebrow009", hair="short04",
         targets={"head/head-oval": 0.5, "chin/chin-prominent-decr": 0.3}),
    # 4: an older man, near sixty, narrow face
    dict(age=0.86, muscle=0.45, weight=0.5, race=(0.0, 0.9, 0.1), brow="eyebrow001", hair=None,
         targets={"head/head-rectangular": 0.5, "nose/nose-scale-vert-incr": 0.4, "cheek/l-cheek-volume-decr": 0.4, "cheek/r-cheek-volume-decr": 0.4}),
    # 5: mixed origin, in his thirties, strong jaw
    dict(age=0.60, muscle=0.8, weight=0.58, race=(0.1, 0.45, 0.45), brow="eyebrow006", hair="short02",
         targets={"chin/chin-width-incr": 0.5, "chin/chin-prominent-incr": 0.4, "head/head-square": 0.4}),
    # 6: a very young man, thin face
    dict(age=0.38, muscle=0.5, weight=0.38, race=(0.0, 1.0, 0.0), brow="eyebrow009", hair=None,
         targets={"head/head-invertedtriangular": 0.5, "nose/nose-scale-horiz-decr": 0.3}),
    # 7: South Asian / Middle Eastern features, forties
    dict(age=0.66, muscle=0.62, weight=0.6, race=(0.25, 0.6, 0.15), brow="eyebrow006", hair="short04",
         targets={"nose/nose-scale-vert-incr": 0.5, "nose/nose-hump-incr": 0.5, "head/head-oval": 0.3}),
    # WOMEN (2026-11-29, the owner: "i dont see females. add females"): heads 8 .. 10, made as
    # MakeHuman women (gender 0) and put on the same neck. Their bodies are the outfits' own,
    # reshaped where they are drawn (cube_skin.vert: narrower shoulders and waist, wider hips, a
    # bust) and drawn smaller (player_body.cpp people_look) - one skeleton, one set of clips.
    # (2026-11-30, "beautiful women in the offices and restaurants": the women's faces finer - BEAUTY,
    #  below: larger eyes, fuller lips, a narrower nose and chin, higher cheekbones - and two more,
    #  with long hair and a braid. Their neck is the women's builds' (section 3b).)
    # 8: a young woman, fair, a bob
    dict(gender=0.0, age=0.46, muscle=0.45, weight=0.42, race=(0.0, 1.0, 0.0), brow="eyebrow009", hair="bob01",
         targets={"head/head-oval": 0.5, "BEAUTY": 1.0}),
    # 9: a woman of African origin, in her thirties, hair tied back
    dict(gender=0.0, age=0.54, muscle=0.5, weight=0.45, race=(0.0, 0.05, 0.95), brow="eyebrow006", hair="ponytail01",
         targets={"head/head-oval": 0.3, "BEAUTY": 0.8}),
    # 10: a woman of East Asian origin, young, a longer bob
    dict(gender=0.0, age=0.44, muscle=0.42, weight=0.40, race=(1.0, 0.0, 0.0), brow="eyebrow009", hair="bob02",
         targets={"head/head-oval": 0.5, "BEAUTY": 0.9}),
    # 11: a young woman, fair, long hair
    dict(gender=0.0, age=0.45, muscle=0.45, weight=0.40, race=(0.0, 0.95, 0.05), brow="eyebrow009", hair="long01",
         targets={"head/head-invertedtriangular": 0.35, "head/head-oval": 0.3, "BEAUTY": 1.0}),
    # 12: a woman of mixed origin, late twenties, a braid
    dict(gender=0.0, age=0.50, muscle=0.48, weight=0.42, race=(0.15, 0.5, 0.35), brow="eyebrow006", hair="braid01",
         targets={"head/head-oval": 0.45, "BEAUTY": 0.9}),
]
# (both sides of each; weight x the face's BEAUTY)
BEAUTY = {"eyes/%s-eye-scale-incr": 0.35, "eyes/%s-eye-corner2-up": 0.25, "mouth/mouth-upperlip-volume-incr": 0.35,
          "mouth/mouth-lowerlip-volume-incr": 0.40, "mouth/mouth-cupidsbow-incr": 0.30, "nose/nose-scale-horiz-decr": 0.30,
          "nose/nose-point-width-decr": 0.35, "nose/nose-scale-vert-decr": 0.15, "chin/chin-width-decr": 0.30,
          "chin/chin-prominent-decr": 0.15, "cheek/%s-cheek-bones-incr": 0.35, "cheek/%s-cheek-volume-decr": 0.20,
          "head/head-fat-decr": 0.25}
BROW_TILES = {
"eyebrow001": "brow_a", "eyebrow006": "brow_b", "eyebrow009": "brow_c"}
HAIR_TILES = {"short02": "hair_a", "short04": "hair_b", "bob01": "hair_c", "ponytail01": "hair_d", "bob02": "hair_e",
              "long01": "hair_f", "braid01": "hair_g"}


def smoothstep(a, b, x):
    t = np.clip((x - a) / (b - a), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def make_face(i, spec):
    macro = TargetService.get_default_macro_info_dict()
    macro.update({"gender": spec.get("gender", 1.0), "age": spec["age"], "muscle": spec["muscle"], "weight": spec["weight"], "proportions": 0.62, "height": 0.62})
    macro["race"] = {"asian": spec["race"][0], "caucasian": spec["race"][1], "african": spec["race"][2]}
    hm = HumanService.create_human(mask_helpers=True, detailed_helpers=True, extra_vertex_groups=True, feet_on_ground=True,
                                   scale=0.1, macro_detail_dict=macro)
    targets = {}
    for t, w in spec["targets"].items():
        if t == "BEAUTY":
            for bt, bw in BEAUTY.items():
                for side in (("l", "r") if "%s" in bt else ("",)):
                    n = bt % side if side else bt
                    targets[n] = targets.get(n, 0.0) + bw * w
        else:
            targets[t] = targets.get(t, 0.0) + w
    for t, w in targets.items():
        p = os.path.join(TARGETS, t + ".target.gz")
        if os.path.exists(p):
            TargetService.load_target(hm, p, weight=w)
        else:
            log("face", i, "no target", t)
    TargetService.bake_targets(hm)
    if len(hm.data.vertices) != len(CANON):
        raise RuntimeError("face %d: %d vertices, the soldier has %d" % (i, len(hm.data.vertices), len(CANON)))
    var = np.array([tuple(hm.matrix_world @ v.co) for v in hm.data.vertices], np.float32)
    # (a woman's head goes on the women's neck: the builds' - section 3b)
    neck = CANON_F if spec.get("gender", 1.0) < 0.5 and CANON_F is not None else CANON
    off = neck[NECK_RING].mean(axis=0) - var[NECK_RING].mean(axis=0)
    mask = smoothstep(0.30, 0.85, HEADW)
    # the face shapes (4c), on the face as made; where the head blends into the soldier's neck, as much as it does
    D = face_unit_deltas(hm)
    final = var + off
    final = final * mask[:, None] + neck * (1.0 - mask[:, None])
    # eyes, brows and hair fitted to the face as it was made, then moved as the head was
    eyes = HumanService.add_mhclo_asset(asset("eyes", "low-poly", "low-poly.mhclo"), hm, asset_type="Eyes", subdiv_levels=0, material_type="GAMEENGINE")
    brow = HumanService.add_mhclo_asset(asset("eyebrows", spec["brow"], spec["brow"] + ".mhclo"), hm, asset_type="Eyebrows", subdiv_levels=0, material_type="GAMEENGINE")
    hair = None
    if spec["hair"]:
        hair = HumanService.add_mhclo_asset(asset("hair", spec["hair"], spec["hair"] + ".mhclo"), hm, asset_type="Hair", subdiv_levels=0, material_type="GAMEENGINE")
    mouth, mouth_objs = mouth_parts(hm, 0)
    MD = None
    if D is not None:
        D = tune_face_keys(D, var, HEADW, JAW_W, eye_centres(eyes)) * mask[None, :, None]
        MD = face_part_deltas(hm, D, brow, spec["brow"], mouth)
    inv = hm.matrix_world.inverted()
    for k, v in enumerate(hm.data.vertices):
        v.co = inv @ Vector(final[k].tolist())
    hm.data.update()
    for o in [eyes, brow, hair] + mouth_objs:
        if o is None:
            continue
        for m in list(o.modifiers):
            o.modifiers.remove(m)
        oi = o.matrix_world.inverted()
        for v in o.data.vertices:
            v.co = oi @ (o.matrix_world @ v.co + Vector(off.tolist()))
        o.data.update()
    # the soldier's weights, vertex for vertex
    for g in list(hm.vertex_groups):          # (the helpers' groups stay: the masks that hide them read them)
        if g.name in BONE_INDEX:
            hm.vertex_groups.remove(g)
    made = {}
    for k, gs in enumerate(CANON_GROUPS):
        for n, w in gs:
            if n not in made:
                made[n] = hm.vertex_groups.new(name=n)
            made[n].add([k], w, "REPLACE")
    for m in list(hm.modifiers):
        if m.type != "MASK":
            hm.modifiers.remove(m)
    bt = put_tile(BROW_TILES[spec["brow"]], load_image(asset("eyebrows", spec["brow"], spec["brow"] + ".png")), "grey", "image", gutter=4)
    ht = None
    if hair:
        ht = put_tile(HAIR_TILES[spec["hair"]], load_image(asset("hair", spec["hair"], spec["hair"] + "_diffuse.png")), "strands", "image",
                      gutter=LAYOUT[HAIR_TILES[spec["hair"]]][2] // 48)

    mouth_weigh(mouth)                       # (after the move: the weights look the vertices up where they are now)
    CAV = mouth_cavity(hm, HEADW, JAW_W, mouth)
    def skin(ratio):
        return Part(hm, SKIN_Y, R_SKIN, lambda dom: on_head(dom), ratio)
    for lod, (rs, brows) in enumerate(((1.0, True), (0.35, True), (0.12, False))):
        parts = [skin(rs), Part(eyes, EYES, R_EYE, weights=eye_weights)] + mouth_part_list(mouth, lod)
        with_cavity(parts, CAV)
        if brows:
            parts.append(Part(brow, bt, R_BROW, weights=head_only))
        if lod == 0 and D is not None:
            for p in parts:
                p.morph = D if p.obj == hm else MD["brow"] if p.obj == brow else next(
                    (MD[k] for k in ("lash", "teeth", "tongue") if mouth[k] == p.obj), None)
        fname = "people_head_%d%s.qchar" % (i, "" if lod == 0 else "_lod%d" % lod)
        SIZES[fname[:-6]] = write_file(fname, parts)
    if hair:
        for lod, r in enumerate((1.0, 0.4)):
            fname = "people_hair_%d%s.qchar" % (i, "" if lod == 0 else "_lod%d" % lod)
            SIZES[fname[:-6]] = write_file(fname, [Part(hair, ht, R_HAIR, ratio=r, weights=head_only)])
    # this head's own cap (make_cap): fitted to the skull as it is now
    cap = make_cap([hm.matrix_world @ v.co for k, v in enumerate(hm.data.vertices) if HEADW[k] > 0.5 and (hm.matrix_world @ v.co).z > (RIG.matrix_world @ RIG.data.bones["head"].head_local).z + 0.05])
    SIZES["people_cap_%d" % i] = write_file("people_cap_%d.qchar" % i, [Part(cap, T_SUIT, R_CAMO, weights=head_only)])
    cap.hide_set(True)
    # (out of the way of the next one)
    for o in [hm, eyes, brow, hair] + mouth_objs:
        if o is not None:
            o.hide_set(True)
            o.location.x += 3.0 * (i + 1)
    log("face", i, "done: offset to the neck", tuple(round(float(c), 3) for c in off))


if ONLY not in ("atlas", "beach", "bodies"):
    for i, spec in enumerate(FACES):
        make_face(i + 1, spec)

# =====================================================================================
# The atlas: colour as JPEG, coverage (hair, brows, iris) as PNG
# =====================================================================================
if ONLY == "faces":
    log("heads with face shapes: %d files, %.1f MB (no atlas written)" % (sum(1 for v in SIZES.values() if v), sum(SIZES.values()) / 1048576.0))
    raise SystemExit(0)
if ONLY == "bodies":
    log("bodies: %d files, %.1f MB (no head, hair or atlas written)" % (sum(1 for v in SIZES.values() if v), sum(SIZES.values()) / 1048576.0))
    raise SystemExit(0)
if ONLY == "beach":
    log("beach outfits: %d files, %.1f MB (no atlas written)" % (sum(1 for v in SIZES.values() if v), sum(SIZES.values()) / 1048576.0))
    raise SystemExit(0)
img = bpy.data.images.new("people_atlas", ATLAS, ATLAS_H, alpha=True)
img.colorspace_settings.name = "Non-Color"
rgba = np.concatenate([atlas, np.ones((ATLAS_H, ATLAS, 1), np.float32)], axis=2)
img.pixels.foreach_set(rgba.ravel())
img.file_format = "JPEG"
img.filepath_raw = os.path.join(OUT, "soldier_atlas.jpg")
bpy.context.scene.render.image_settings.quality = 92
img.save()
log("wrote soldier_atlas.jpg", os.path.getsize(img.filepath_raw))
aimg = bpy.data.images.new("people_alpha", ATLAS, ATLAS_H, alpha=False)
aimg.colorspace_settings.name = "Non-Color"
a3 = np.repeat(alpha[..., None], 3, axis=2)
aimg.pixels.foreach_set(np.concatenate([a3, np.ones((ATLAS_H, ATLAS, 1), np.float32)], axis=2).ravel())
aimg.file_format = "PNG"
aimg.filepath_raw = os.path.join(OUT, "soldier_atlas_alpha.png")
bpy.context.scene.render.image_settings.color_mode = "BW"
bpy.context.scene.render.image_settings.compression = 90
aimg.save()
log("wrote soldier_atlas_alpha.png", os.path.getsize(aimg.filepath_raw))
nimg = bpy.data.images.new("people_atlas_n", ATLAS // 2, ATLAS_H // 2, alpha=False)
nimg.colorspace_settings.name = "Non-Color"
nimg.pixels.foreach_set(np.concatenate([NATLAS, np.ones((ATLAS_H // 2, ATLAS // 2, 1), np.float32)], axis=2).ravel())
nimg.file_format = "PNG"
nimg.filepath_raw = os.path.join(OUT, "people_atlas_n.png")
bpy.context.scene.render.image_settings.color_mode = "RGB"
nimg.save()
SIZES["people_atlas_n.png"] = os.path.getsize(nimg.filepath_raw)
log("wrote people_atlas_n.png", SIZES["people_atlas_n.png"])
total = sum(SIZES.values()) + os.path.getsize(img.filepath_raw) + os.path.getsize(aimg.filepath_raw)
log("all files: %d, %.1f MB" % (len(SIZES) + 2, total / 1048576.0))
