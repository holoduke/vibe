"""MetaHuman people for Vibe (stage 1, the cast of stage 3): one exported MetaHuman -> the game's character files.

    blender -b --python tools/character/make_mh_people.py -- <raw dir> <who> [<out dir>]
      raw dir  C:/Users/gillis/dev/mh_raw/<name>   (the export: fbx/build/<name>/<name>/..., dcc/<name>/Maps/..., materials.json,
               and game.json - who the person is in the game, below)
      who      the game's name for the identity (assets/people_mh/mh_<who>_*)
      out dir  default assets/people_mh (GIT-IGNORED: MetaHuman files never enter the repo - the EULA; a release ships
               the folder when it is there, tools/release/stage.sh)
    blender -b --python tools/character/make_mh_people.py -- --pack <raw root> [<out dir>]
      only the atlases and the cast list again, from the tiles every cook left in <raw root>/_tiles
    --tiles=<dir>   the atlases' pieces and their places there instead of <raw root>/_tiles (a trial cook that must not move
                    the cast's own wardrobe)
    --game=<file>   that file instead of <raw dir>/game.json (the same person in another outfit: cook it under another <who>)

<raw dir>/game.json (optional; written by hand or by the UE-side cast script, never in the repo):
    {"sex": "m"|"f", "places": "beach,civil" (engine/mh_people.h Place: beach, beachstaff, civil, office, tech),
     "hair": {"melanin": 0..1, "redness": 0..1, "grey": 0..1},
     "garments": {"<part of a material's name>": "top"|"bottom"|"third"|"own"|"shoes"|"hide", ...},
     "eye_m": <m> (optional: draw the person with the eyes this high - when the build came out shorter than asked),
     "inset" / "tuck": {"<part of a material's name>": <m>} (optional: push an inner garment in - LAYERS),
     "under": {"<part of the inner garment's material name>": ["<part of an outer one's>", ...]} (optional: leave out the
              inner garment's triangles the outer one covers - COVERED LAYERS; "mi_body": the skin itself, MADE GARMENTS),
     "under_out": {"<part of the inner material's name>": <m>} (optional: how far outside the outer garment may lie, default 0.06),
     "made": [{"blend": "<garment>_<name>.blend", "tile": "<path>/<garment>" (its _c.png / _n.png), "kind": "own"|"top"|"bottom"|
               "third", "palette": "<a PALETTES name>"}, ...] (optional: garments of our own - tools/character/garments/sew.py -
               worn instead of the build's; the body is then the WHOLE one from body.dna - MADE GARMENTS),
     "keep": ["<part of a material's name>", ...] (with "made": the build's garments still worn - the shoes)}

Writes (docs/ARCHITECTURE.md "MetaHuman people"):
  mh_<who>_body_lod{0,1,2}.qchar   the body's skin + every garment (one draw), on the canonical skeleton + MetaHuman joints
  mh_<who>_head_lod{0,1,2}.qchar   head, teeth, eyes, lashes, brows
  mh_<who>_hair_lod{0,1,2}.qchar   hair cards (rigid on the head), the far helmet
  mh_<who>_head_lod{0,1}.qfm       the face shapes of levels 0 and 1 (mh_face_shapes.py, called at the end; --no-face skips it)
  mh_<who>.rig                     the joint map (rest-frame turns of the canonical joints, the extra joints' rules) and
                                   who it is: sex, places, hair colour, girth
  mh_skin_c.png, mh_skin_n.png     THE SKIN ATLAS, all identities: a tile of 2048 x 1024 each (head | body), four to a row in
                                   the cast's order (cast.txt) - colour; normal xy (+y up) + roughness + specular
  mh_wardrobe_c.png, _n.png        THE WARDROBE ATLAS (8192; the normal one 4096): what the cast shares, each once - garments,
                                   hair and brow cards, eyes, teeth, lashes. Places are kept in <raw root>/_tiles/wardrobe.json
                                   so that every identity's files stay right when another is cooked.
  cast.txt                         "mh <identity> <who>" a line: the identities the engine loads, in the skin atlas' order

The bone table: the soldier's 62 joints in his order (soldier_fp.qchar) AT THIS PERSON'S OWN JOINTS (MetaHuman bind
pose), 4 padding rows (62..65: the palette's look block and wounds), then the MetaHuman joints the canonical skeleton
has no joint for (spine_01, spine_05, neck_02, the twist joints, the metacarpals) - their palette rows are worked out at
pose write from the canonical pose (engine/mh_people.cpp). Every other MetaHuman joint (correctives, the face's 700) is
folded into the nearest joint kept. LOD pairs whose neck rings meet exactly (stage-0 facts): game LOD0 = face FBX LOD1
(DNA head LOD3) + body LOD1, LOD1 = head LOD5 + body LOD2, LOD2 = head LOD7 + body LOD3.

Regions (u's whole part / 4; shaders/people.glsl people_mh_surface): 16 + part - 0 head skin, 1 body skin (uv: the
identity's own skin tile, 0..1), 2 garment in the look's top colour, 3 bottom colour, 12 the third, 10 own colours,
11 shoes (own colours), 4 hair cards, 5 brows, 6 eyes, 7 teeth, 8 lashes, 9 the far hair's helmet (uv: the wardrobe's).
The identity is the look block's (people_look), not the files'.
"""
import bpy, bmesh, sys, os, glob, struct, math, json, zlib, hashlib, re
import numpy as np
from mathutils import Vector, Matrix, Quaternion

argv = sys.argv[sys.argv.index("--") + 1:]
FLAGS = [a for a in argv if a.startswith("--") and a != "--pack"]
argv = [a for a in argv if a not in FLAGS]
OPT = {a.split("=", 1)[0]: a.split("=", 1)[1] for a in FLAGS if "=" in a}
HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.normpath(os.path.join(HERE, "..", ".."))
PACK_ONLY = argv[0] == "--pack"
if PACK_ONLY:
    RAW_ROOT = argv[1].rstrip("/\\")
    OUT = argv[2] if len(argv) > 2 else os.path.join(REPO, "assets", "people_mh")
else:
    RAW = argv[0].rstrip("/\\")
    WHO = argv[1]
    OUT = argv[2] if len(argv) > 2 else os.path.join(REPO, "assets", "people_mh")
    RAW_ROOT = os.path.dirname(RAW)
TILES = OPT.get("--tiles") or os.path.join(RAW_ROOT, "_tiles")      # (outside the repo, outside the release: the atlases' pieces)
os.makedirs(OUT, exist_ok=True)
os.makedirs(TILES, exist_ok=True)
LOG = []


def log(*a):
    s = " ".join(str(x) for x in a)
    LOG.append(s)
    print("[mh]", s)


# ================================================================== pictures: uint8 arrays, rows from the top
def png_write(path, px):
    """px: h x w x 4 uint8 -> an RGBA PNG (no filter; zlib level 6)."""
    h, w = px.shape[:2]
    raw = np.concatenate([np.zeros((h, 1), np.uint8), np.ascontiguousarray(px).reshape(h, w * 4)], 1).tobytes()
    def chunk(t, d):
        c = struct.pack(">I", len(d)) + t + d
        return c + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))


def load_px(path, size=None):
    """Any picture Blender reads -> float32 h x w x 4, rows from the top, raw values (sRGB stays sRGB-encoded)."""
    im = bpy.data.images.load(path, check_existing=False)
    im.colorspace_settings.name = "Non-Color"
    if size and tuple(im.size) != tuple(size):
        im.scale(size[0], size[1])
    w, h = im.size
    a = np.empty(w * h * 4, np.float32)
    im.pixels.foreach_get(a)
    bpy.data.images.remove(im)
    return a.reshape(h, w, 4)[::-1].copy()


def srgb(x):
    x = np.clip(x, 0.0, 1.0)
    return np.where(x <= 0.0031308, x * 12.92, 1.055 * np.power(x, 1.0 / 2.4) - 0.055)


def u8(x):
    return (np.clip(x, 0.0, 1.0) * 255.0 + 0.5).astype(np.uint8)


def half(a):
    """2 x 2 box down to half the size."""
    h, w = a.shape[:2]
    return a[:h // 2 * 2, :w // 2 * 2].reshape(h // 2, 2, w // 2, 2, -1).mean((1, 3))


def blur1(a, sigma, axis):
    if sigma <= 0.0:
        return a
    r = int(math.ceil(sigma * 3.0))
    k = np.exp(-0.5 * (np.arange(-r, r + 1) / sigma) ** 2); k /= k.sum()
    pad = [(0, 0)] * a.ndim; pad[axis] = (r, r)
    p = np.pad(a, pad, mode="edge")
    out = np.zeros_like(a)
    for i, kv in enumerate(k):
        sl = [slice(None)] * a.ndim; sl[axis] = slice(i, i + a.shape[axis])
        out += kv * p[tuple(sl)]
    return out


def blur(a, sx, sy):
    return blur1(blur1(a, sx, 1), sy, 0)


# ================================================================== the wardrobe's places (shared by every cook)
WAT = 8192                                         # the wardrobe atlas (colour; its normal atlas is half that)
REG_PATH = os.path.join(TILES, "wardrobe.json")
CAST_PATH = os.path.join(TILES, "cast.json")


def reg_load():
    return json.load(open(REG_PATH)) if os.path.exists(REG_PATH) else {"size": WAT, "cells": {}}


def reg_place(reg, key, w, h):
    """The tile's place (x, y, w, h) in the wardrobe atlas: kept if it has one, else the first free one (aligned to its size)."""
    if key in reg["cells"]:
        return tuple(reg["cells"][key])
    used = [tuple(v) for v in reg["cells"].values()]
    for y in range(0, WAT - h + 1, h):
        for x in range(0, WAT - w + 1, w):
            if all(x + w <= ux or ux + uw <= x or y + h <= uy or uy + uh <= y for ux, uy, uw, uh in used):
                reg["cells"][key] = [x, y, w, h]
                json.dump(reg, open(REG_PATH, "w"), indent=1)
                return (x, y, w, h)
    raise RuntimeError(f"the wardrobe atlas is full: no room for {key} ({w} x {h})")


def tile_path(key, nrm):
    return os.path.join(TILES, f"{key}_{'n' if nrm else 'c'}.npy")


def tile_save(key, c, n):
    np.save(tile_path(key, False), c)
    np.save(tile_path(key, True), n)


# ================================================================== pack: the atlases and the cast list from the tiles
def pack():
    reg = reg_load()
    C = np.zeros((WAT, WAT, 4), np.uint8)
    N = np.zeros((WAT // 2, WAT // 2, 4), np.uint8); N[..., 0] = N[..., 1] = 128; N[..., 2] = 200; N[..., 3] = 128
    for key, (x, y, w, h) in reg["cells"].items():
        if not os.path.exists(tile_path(key, False)):
            log(f"pack: tile {key} missing"); continue
        c = np.load(tile_path(key, False)); n = np.load(tile_path(key, True))
        C[y:y + h, x:x + w] = c[:h, :w]
        N[y // 2:(y + h) // 2, x // 2:(x + w) // 2] = n[:h // 2, :w // 2]
    png_write(os.path.join(OUT, "mh_wardrobe_c.png"), C)
    png_write(os.path.join(OUT, "mh_wardrobe_n.png"), N)
    cast = json.load(open(CAST_PATH)) if os.path.exists(CAST_PATH) else []
    cast = [w for w in cast if os.path.exists(os.path.join(OUT, f"mh_{w}.rig")) and os.path.exists(tile_path(f"skin_{w}", False))]
    rows = max(1, (len(cast) + 3) // 4)
    SC = np.zeros((1024 * rows, 8192, 4), np.uint8); SC[..., 3] = 255
    SN = np.zeros((1024 * rows, 8192, 4), np.uint8); SN[..., 0] = SN[..., 1] = 128; SN[..., 2] = 150; SN[..., 3] = 128
    for i, w in enumerate(cast):
        x, y = (i % 4) * 2048, (i // 4) * 1024
        SC[y:y + 1024, x:x + 2048] = np.load(tile_path(f"skin_{w}", False))
        SN[y:y + 1024, x:x + 2048] = np.load(tile_path(f"skin_{w}", True))
    png_write(os.path.join(OUT, "mh_skin_c.png"), SC)
    png_write(os.path.join(OUT, "mh_skin_n.png"), SN)
    with open(os.path.join(OUT, "cast.txt"), "w") as f:
        f.write("# the MetaHuman cast (tools/character/make_mh_people.py): mh <identity> <who> - the identity is the skin atlas' tile\n")
        for i, w in enumerate(cast):
            f.write(f"mh {i} {w}\n")
    for old in ("mh_man_c.png", "mh_man_n.png", "mh_woman_c.png", "mh_woman_n.png"):      # (stage 1's own atlases: gone)
        if os.path.exists(os.path.join(OUT, old)):
            os.remove(os.path.join(OUT, old))
    log(f"pack: {len(cast)} identities, {len(reg['cells'])} wardrobe tiles; skin atlas 8192 x {1024 * rows}")


if PACK_ONLY:
    pack()
    sys.exit(0)

# ================================================================== who this is in the game
GAME_PATH = OPT.get("--game") or f"{RAW}/game.json"
GAME = json.load(open(GAME_PATH)) if os.path.exists(GAME_PATH) else {}
MADE = {"made_" + os.path.basename(m["tile"]): m for m in GAME.get("made", [])}      # material name -> the made garment
SEX = GAME.get("sex", "f" if WHO == "woman" else "m")
PLACES = GAME.get("places", "civil")


def hair_colour(h):
    """The groom's melanin -> the game's hair colour (linear albedo). The physical model's absorption (eumelanin and
    pheomelanin, as the hair shader of the MetaHuman's engine takes them), with a gentler exponent: our hair is lit as a
    surface, not as a fibre with its scattering - melanin 0.85 a dark brown 0.06 / 0.02, 0.2 blond, 0.98 black."""
    mel = min(max(h.get("melanin", 0.8), 0.0), 0.999); red = min(max(h.get("redness", 0.2), 0.0), 1.0)
    m = -math.log(max(1.0 - mel, 1e-4))
    eu, ph = m * (1.0 - red), m * red
    a = [eu * x + ph * y for x, y in zip((0.506, 0.841, 1.653), (0.343, 0.733, 1.924))]
    c = [math.exp(-math.sqrt(v) * 3.0) for v in a]
    g = min(max(h.get("grey", 0.0), 0.0), 1.0)
    return [ci * (1.0 - g) + gi * g for ci, gi in zip(c, (0.40, 0.39, 0.37))]


HAIR_RGB = hair_colour(GAME.get("hair", {"melanin": 0.85 if SEX == "m" else 0.75, "redness": 0.2}))
SOLDIER = os.path.join(REPO, "assets", "character", "soldier_fp.qchar")
NAME = os.path.basename(RAW)
B = f"{RAW}/fbx/build/{NAME}/{NAME}"
FBXROOT = f"{RAW}/fbx"
COMMON = f"{RAW}/fbx/build/Common"
MAPS = f"{RAW}/dcc/{NAME}/Maps"
MATS = {}
if os.path.exists(f"{RAW}/materials.json"):
    for m in json.load(open(f"{RAW}/materials.json")):
        for s in m["slots"]:
            if s.get("material"):
                MATS[s["material"].split("/")[-1]] = s


def to_game(v):
    return (-v[0], v[2], v[1])


# ------------------------------------------------------------------ the soldier's skeleton (the canonical one)
def read_qchar_bones(path):
    with open(path, "rb") as f:
        magic, nb, nv, ni = struct.unpack("<4sIII", f.read(16))
        bones = []
        for _ in range(nb):
            name, parent, hx, hy, hz, tx, ty, tz = struct.unpack("<32si6f", f.read(60))
            bones.append((name.split(b"\0")[0].decode(), parent, Vector((hx, hy, hz)), Vector((tx, ty, tz))))
    return bones


CANON = read_qchar_bones(SOLDIER)
CI = {n: i for i, (n, _, _, _) in enumerate(CANON)}
assert len(CANON) == 62, "the canonical skeleton has 62 joints"
NPAD = 4                                       # rows 62..65: the look block and the wounds (state/people.h kLookRow, kWoundRow)
FIRST_EXTRA = len(CANON) + NPAD                # 66

# canonical -> MetaHuman joint
MAP = {"Hips": "pelvis", "Spine": "spine_02", "Spine1": "spine_03", "Spine2": "spine_04", "Neck": "neck_01", "Head": "head",
       "Jaw": "FACIAL_C_Jaw", "LeftEye": "FACIAL_L_Eye", "RightEye": "FACIAL_R_Eye",
       "LeftUpperLid": "FACIAL_L_EyelidUpperA", "RightUpperLid": "FACIAL_R_EyelidUpperA",
       "LeftLowerLid": "FACIAL_L_EyelidLowerA", "RightLowerLid": "FACIAL_R_EyelidLowerA"}
for side, s in (("Left", "l"), ("Right", "r")):
    MAP.update({f"{side}Shoulder": f"clavicle_{s}", f"{side}Arm": f"upperarm_{s}", f"{side}ForeArm": f"lowerarm_{s}",
                f"{side}Hand": f"hand_{s}", f"{side}UpLeg": f"thigh_{s}", f"{side}Leg": f"calf_{s}", f"{side}Foot": f"foot_{s}",
                f"{side}ToeBase": f"ball_{s}"})
    for fing, mf in (("Index", "index"), ("Middle", "middle"), ("Pinky", "pinky"), ("Ring", "ring"), ("Thumb", "thumb")):
        for k in (1, 2, 3):
            MAP[f"{side}Hand{fing}{k}"] = f"{mf}_0{k}_{s}"
# (Root: the origin; the brows: not mapped - their skin follows the head, the joint sits at the inner brow)

# the MetaHuman joints the canonical skeleton has none for: (name, kind, A, B, t)  - t filled in from the bind pose
EXTRAS = [("spine_01", "slerp", "Hips", "Spine", None), ("spine_05", "slerp", "Spine2", "Neck", 0.2), ("neck_02", "slerp", "Neck", "Head", 0.5)]
for side, s in (("Left", "l"), ("Right", "r")):
    for k in (1, 2):
        EXTRAS.append((f"upperarm_twist_0{k}_{s}", "twist_up", f"{side}Arm", f"{side}ForeArm", None))
        EXTRAS.append((f"lowerarm_twist_0{k}_{s}", "twist_lo", f"{side}ForeArm", f"{side}Hand", None))
        EXTRAS.append((f"thigh_twist_0{k}_{s}", "twist_up", f"{side}UpLeg", f"{side}Leg", None))
        EXTRAS.append((f"calf_twist_0{k}_{s}", "twist_lo", f"{side}Leg", f"{side}Foot", None))
    for mf in ("index", "middle", "ring", "pinky"):
        EXTRAS.append((f"{mf}_metacarpal_{s}", "rigid", f"{side}Hand", f"{side}Hand", 0.0))
EI = {e[0]: FIRST_EXTRA + i for i, e in enumerate(EXTRAS)}
KEEP = {mh: CI[c] for c, mh in MAP.items()}
KEEP.update(EI)                                 # MetaHuman joint name -> palette row

# ------------------------------------------------------------------ import
bpy.ops.wm.read_factory_settings(use_empty=True)


def imp(path):
    before = set(bpy.data.objects)
    bpy.ops.import_scene.fbx(filepath=path, use_anim=False, ignore_leaf_bones=False, automatic_bone_orientation=False)
    return [o for o in bpy.data.objects if o not in before]


def imp_mesh(path):
    objs = imp(path)
    return next((o for o in objs if o.type == "MESH"), objs[0])


def lods(objs):
    out = {}
    for o in objs:
        if o.type == "MESH":
            l = int(o.name.rsplit("_LOD", 1)[1][:1]) if "_LOD" in o.name else 0
            out.setdefault(l, o)
    return out


body_objs = imp(f"{B}/Body/SKM_{NAME}_BodyMesh.fbx")
face_objs = imp(f"{B}/Face/SKM_{NAME}_FaceMesh.fbx")
BODY, FACE = lods(body_objs), lods(face_objs)
body_arm = next(o for o in body_objs if o.type == "ARMATURE")
face_arm = next(o for o in face_objs if o.type == "ARMATURE")
# every garment: the build's own (fitted) clothing, and skeletal meshes of Fab items it uses (fbx/game/...)
garment_files = sorted(glob.glob(f"{B}/Clothing/**/*.fbx", recursive=True))
if not garment_files:                           # (the build fits every garment into its Clothing folder; the Fab items' own
    for p in sorted(glob.glob(f"{FBXROOT}/game/**/*.fbx", recursive=True)):      #  meshes, at their source size, only when it did not)
        garment_files.append(p)
GARMENTS = []                                   # [{lod: mesh object}, ...]
for p in garment_files:
    objs = imp(p)
    if not any(o.type == "ARMATURE" for o in objs):
        for o in objs:
            bpy.data.objects.remove(o)
        continue
    GARMENTS.append(lods(objs))
    log("garment", os.path.relpath(p, FBXROOT), "lods", sorted(GARMENTS[-1]))
# MADE GARMENTS (2026-12-08, agent cloth1; docs/ARCHITECTURE.md "Made garments"). game.json "made": garments sewn and draped on
# this body by tools/character/garments/sew.py (a .blend each: objects <garment>_LOD1/2/3, a vertex group a MetaHuman joint,
# material made_<garment>, uv = the pattern's panels in the garment's own tile). They come in beside the build's garments,
# of which only those named in "keep" are still worn (the shoes). The build's body mesh has the skin under ITS outfit cut
# away - a garment of ours covers other places - so the body is taken whole from the person's body.dna (garments/mh_body.py),
# and what our garments cover is left out by the "under" rule ("mi_body": [...]).
if MADE:
    sys.path.insert(0, os.path.join(HERE, "garments"))
    import mh_body
    for m in GAME["made"]:
        with bpy.data.libraries.load(m["blend"]) as (src, dst):
            dst.objects = [n for n in src.objects if "_LOD" in n]
        for o in dst.objects:
            bpy.context.scene.collection.objects.link(o)
        GARMENTS.append(lods(dst.objects))
        log("made garment", os.path.basename(m["blend"]), "lods", sorted(GARMENTS[-1]))
    for l in sorted(BODY):
        d = mh_body.dump(RAW, l)
        Mx, worst = mh_body.align(d, BODY[l])
        assert worst < 0.01, f"the DNA's body does not lie on the FBX's (level {l}: {worst:.4f} m)"
        whole = mh_body.build(f"whole_body_LOD{l}", d, Mx)
        log(f"whole body level {l}: {len(whole.data.vertices)} vertices (the build's: {len(BODY[l].data.vertices)})")
        BODY[l] = whole
def join_groups(objs):
    """A groom's card GROUPS of one level as one mesh. (2026-12-08, mh7: only Group0 was read - a long style keeps its
    back and sides in Group1, an updo its fringe: Celeste was bare from behind. The groups share the one card atlas.)"""
    if len(objs) > 1:
        with bpy.context.temp_override(active_object=objs[0], selected_objects=objs, selected_editable_objects=objs):
            bpy.ops.object.join()
    return objs[0]


hair_files = sorted(glob.glob(f"{B}/Grooms/Hair_*_CardsMesh_Group*_LOD*.fbx"))
HAIR = {}
HAIR_NAME = None
for p in hair_files:
    HAIR.setdefault(int(p[-5]), []).append(imp_mesh(p))
    HAIR_NAME = os.path.basename(p).split("_CardsMesh")[0]
HAIR_GROUPS = max([len(v) for v in HAIR.values()] or [0])
HAIR = {l: join_groups(v) for l, v in HAIR.items()}
helmet = sorted(glob.glob(f"{B}/Grooms/Hair_*_Helmet_LOD5.fbx") + glob.glob(f"{B}/Grooms/Hair_*_Mesh_LOD5.fbx"))
HELMET = imp_mesh(helmet[0]) if helmet else None
BROWS = {}
BROW_NAME = None
for p in sorted(glob.glob(f"{B}/Grooms/Eyebrows_*_LOD*.fbx")):
    BROWS[int(p[-5])] = imp_mesh(p)
    BROW_NAME = os.path.basename(p).split("_Card")[0]
# facial hair (beards, moustaches, goatees): cards like the hair's, each groom its own tile
FACIAL = []                                     # [(groom name, {lod: object})]
for nm in sorted({os.path.basename(p).split("_Card")[0] for kind in ("Beard", "Mustache", "Goatee")
                  for p in glob.glob(f"{B}/Grooms/{kind}_*_Card*Mesh_Group0_LOD*.fbx")}):
    d = {}
    for p in sorted(glob.glob(f"{B}/Grooms/{nm}_Card*Mesh_Group0_LOD*.fbx")):
        d[int(p[-5])] = imp_mesh(p)
    FACIAL.append((nm, d))
log("lods body", sorted(BODY), "face", sorted(FACE), "garments", len(GARMENTS), "hair", HAIR_NAME, sorted(HAIR), "brows", BROW_NAME, sorted(BROWS), "helmet", HELMET is not None)
for o in bpy.data.objects:
    for m in o.modifiers:
        if m.type == "ARMATURE":
            m.show_viewport = False
dg = bpy.context.evaluated_depsgraph_get()

# ------------------------------------------------------------------ joints in the bind pose (game axes, model units)
JW = {}                       # MetaHuman joint -> world position (Blender, m)
PARENT = {}
for arm in (face_arm, body_arm):          # (the body's own joints win for the body: the face file's lower skeleton is the archetype's)
    mw = arm.matrix_world
    for b in arm.data.bones:
        JW[b.name] = mw @ b.head_local
        PARENT[b.name] = b.parent.name if b.parent else None
eye_h = 0.5 * (JW["FACIAL_L_Eye"].z + JW["FACIAL_R_Eye"].z)
S = CANON[CI["LeftEye"]][2].y / eye_h           # this person's eyes at the soldier's (the engine scales both the same)
log(f"eye height {eye_h:.4f} m, scale to the canonical model {S:.4f}")


# ------------------------------------------------------------------ THE SHOULDER'S PIVOT ON THE ARM'S OWN LINE (2026-12-08, the
# skeleton audit). The creator places the upper arm joint by the body's skeleton proportions; on a build with broad shoulders
# and slim arms (Mateo) it stands 2.4 cm off the upper arm's centre line (out and up, in the top of the deltoid) where every
# other body's is within 0.2 - 1.1 cm: the arm turns about a point outside itself - raised, the whole arm shifts by that.
# Measured on the BARE body (sections across the upper arm at 25 .. 75 % of the bone, their centres' line carried back to the
# joint) - never on clothes: a sleeve hangs under the arm and reads as an offset the body does not have (Kelvin's T-shirt,
# Asha's top: 2.2 - 2.6 cm in the audit, their arms under the cloth are not in the export). Off by more than 1.5 cm, the
# joint is moved onto the line (at most 4 cm); the elbow stays, the skin keeps its weights (a pivot only).
def arm_line_offset(s):
    ob = BODY[min(BODY)]
    a, b = np.array(JW[f"upperarm_{s}"]), np.array(JW[f"lowerarm_{s}"])
    d = b - a
    L = float(np.linalg.norm(d))
    d /= L
    gname = {g.index: g.name for g in ob.vertex_groups}
    trunk = ("spine", "clavicle", "pelvis", "thigh", "neck", "head", "breast", "pec", "scap", "lat")
    P = []
    for v in ob.data.vertices:
        best, bw = "", 0.0
        for g in v.groups:
            if g.weight > bw:
                best, bw = gname[g.group], g.weight
        if not any(w in best for w in trunk):
            P.append(ob.matrix_world @ v.co)
    P = np.array(P)
    t = (P - a) @ d
    perp = P - a - np.outer(t, d)
    near = np.linalg.norm(perp, axis=1) < 0.10
    cs, ts = [], []
    for k in range(6):
        t0 = L * (0.25 + 0.1 * k)
        m = near & (np.abs(t - t0) < 0.012)
        if m.sum() < 8:
            continue
        q = perp[m]
        cs.append((q.max(axis=0) + q.min(axis=0)) * 0.5)
        ts.append(t0)
    if len(cs) < 4:
        return None                              # (the arm is under a garment: not in the export)
    A = np.vstack([np.array(ts), np.ones(len(ts))]).T
    return -np.linalg.lstsq(A, np.array(cs), rcond=None)[0][1]      # (the joint minus the line at the joint; across the bone)


for s in ("l", "r"):
    off = arm_line_offset(s)
    if off is None:
        log(f"shoulder {s}: the upper arm's skin is not in the body export (under a garment) - joint as made")
        continue
    n = float(np.linalg.norm(off))
    if n > 0.015 and "--no-shoulder-fix" not in FLAGS:
        move = off * (min(n, 0.04) / n)
        JW[f"upperarm_{s}"] = JW[f"upperarm_{s}"] - Vector(move)
        log(f"shoulder {s}: the joint was {n * 100:.1f} cm off the bare arm's centre line ({off[0] * 100:+.1f} {off[1] * 100:+.1f} {off[2] * 100:+.1f} cm) - moved onto it")
    else:
        log(f"shoulder {s}: {n * 100:.1f} cm off the bare arm's centre line - as made")


def jpos(name):
    return Vector(to_game(JW[name])) * S


bind = {}                                       # palette row -> bind position (game, model units)
for c, (n, p, h, t) in enumerate(CANON):
    if n in MAP:
        bind[c] = jpos(MAP[n])
bind[CI["Root"]] = Vector((0.0, 0.0, 0.0))
for side, s in (("Left", "L"), ("Right", "R")):
    bind[CI[f"{side}Brow"]] = jpos(f"FACIAL_{s}_ForeheadIn") if f"FACIAL_{s}_ForeheadIn" in JW else bind[CI["Head"]]
for name, row in EI.items():
    bind[row] = jpos(name)

# ------------------------------------------------------------------ rest-frame turns: MetaHuman bind -> the soldier's rest
# Q[i] turns the person's bone i (bind pose, A-pose, straight arms) onto the soldier's rest direction (A-pose, forearms
# forward): each joint after its parent's turn (a chain of smallest arcs: the roll follows the parent), the hand also
# rolled so the knuckles' line (index to pinky) lies as the soldier's. Spine, neck, head, face: none.
AIM = {}
for side in ("Left", "Right"):
    AIM.update({f"{side}Shoulder": f"{side}Arm", f"{side}Arm": f"{side}ForeArm", f"{side}ForeArm": f"{side}Hand",
                f"{side}Hand": f"{side}HandMiddle1", f"{side}UpLeg": f"{side}Leg", f"{side}Leg": f"{side}Foot", f"{side}Foot": f"{side}ToeBase"})
    for f in ("Index", "Middle", "Pinky", "Ring", "Thumb"):
        AIM[f"{side}Hand{f}1"] = f"{side}Hand{f}2"
        AIM[f"{side}Hand{f}2"] = f"{side}Hand{f}3"
Q = [Quaternion() for _ in CANON]


def arc(a, b):
    a, b = a.normalized(), b.normalized()
    return a.rotation_difference(b)


for i, (n, p, h, t) in enumerate(CANON):
    qp = Q[p] if p >= 0 else Quaternion()
    if n in AIM:
        j = CI[AIM[n]]
        d_mh = qp @ (bind[j] - bind[i])
        d_s = CANON[j][2] - h
        q = arc(d_mh, d_s) @ qp
        if n.endswith("Hand"):
            side = n[:-4]
            a_mh = q @ (bind[CI[side + "HandIndex1"]] - bind[CI[side + "HandPinky1"]])
            a_s = CANON[CI[side + "HandIndex1"]][2] - CANON[CI[side + "HandPinky1"]][2]
            ax = d_s.normalized()
            a_mh -= ax * a_mh.dot(ax); a_s -= ax * a_s.dot(ax)
            if a_mh.length > 1e-6 and a_s.length > 1e-6:
                q = arc(a_mh, a_s) @ q
        Q[i] = q
    elif n.endswith("3") or n.endswith("ToeBase"):
        Q[i] = Q[p]                              # (the last joint of a finger, the toes: as the joint before)
# the aligned rest (what the rest of the engine sees as this build's joints): g = g_parent + Q_parent (b - b_parent)
G = {}
for i, (n, p, h, t) in enumerate(CANON):
    G[i] = bind[i] if p < 0 else G[p] + Q[p] @ (bind[i] - bind[p])
for i in (CI["LeftArm"], CI["LeftForeArm"], CI["LeftHand"], CI["LeftUpLeg"], CI["LeftFoot"]):
    log(f"  {CANON[i][0]:12s} turn {math.degrees(Q[i].angle):5.1f} deg  aligned {tuple(round(x, 3) for x in G[i])}  soldier {tuple(round(x, 3) for x in CANON[i][2])}")

# extras: t along A -> B from the bind pose
extras_out = []
for name, kind, A, Bn, t in EXTRAS:
    a, b = bind[CI[A]], bind[CI[Bn]]
    if t is None:
        d = b - a
        t = max(0.0, min(1.0, (bind[EI[name]] - a).dot(d) / max(d.dot(d), 1e-9)))
    extras_out.append((EI[name], name, kind, CI[A], CI[Bn], t))

# per palette row: the turn, where the joint is in the bind pose and in the aligned rest (the extras ride on joint A)
ROW_Q, ROW_B, ROW_G = {}, {}, {}
for i in range(len(CANON)):
    ROW_Q[i], ROW_B[i], ROW_G[i] = Q[i], bind[i], G[i]
for row, name, kind, a, b, t in extras_out:
    ROW_Q[row], ROW_B[row], ROW_G[row] = Q[a], bind[row], G[a] + Q[a] @ (bind[row] - bind[a])


def to_rest(co, n, bones, wq):
    """A bind-pose vertex into the aligned rest pose: each of its joints' turn, blended by its weights (the turns are
    small - under 20 degrees, the hand's roll the most - so blending them twice, here and in the game, costs nothing seen)."""
    p, m = Vector((0.0, 0.0, 0.0)), Vector((0.0, 0.0, 0.0))
    for r, w in zip(bones, wq):
        if w == 0:
            continue
        f = w / 255.0
        p += f * (ROW_Q[r] @ (co - ROW_B[r]) + ROW_G[r])
        m += f * (ROW_Q[r] @ n)
    return p, m.normalized()

# ------------------------------------------------------------------ weights: every MetaHuman joint -> the joints kept
def desc(arm, n):
    out = []
    for c in arm.data.bones[n].children:
        out += [c.name] + desc(arm, c.name)
    return out


FOLD = {}
for n in ["FACIAL_C_Jaw", "FACIAL_C_LowerLipRotation"]:
    for d in desc(face_arm, n):
        FOLD[d] = [(CI["Jaw"], 1.0)]
FOLD["FACIAL_C_LowerLipRotation"] = [(CI["Jaw"], 1.0)]
for s, side in (("L", "Left"), ("R", "Right")):
    for d in desc(face_arm, f"FACIAL_{s}_Eye"):
        FOLD[d] = [(CI[side + "Eye"], 1.0)]
    for d in desc(face_arm, f"FACIAL_{s}_EyelidUpperA"):
        FOLD[d] = [(CI[side + "UpperLid"], 1.0)]
    for d in desc(face_arm, f"FACIAL_{s}_EyelidLowerA"):
        FOLD[d] = [(CI[side + "LowerLid"], 1.0)]
    for d in [x for x in JW if x.startswith(f"FACIAL_{s}_") and "LipCorner" in x]:
        FOLD[d] = [(CI["Head"], 0.6), (CI["Jaw"], 0.4)]          # (the mouth's corners: part with the jaw)


def targets(j):
    if j in KEEP:
        return [(KEEP[j], 1.0)]
    if j in FOLD:
        return FOLD[j]
    k = j
    while k is not None and k not in KEEP and k not in FOLD:
        k = PARENT.get(k)
    if k is None:
        return [(CI["Head"], 1.0)]
    return targets(k)


STATS = {"verts": 0, "over4": 0, "lost": 0.0, "lost_max": 0.0}


def vert_weights(obj, me):
    gname = {g.index: g.name for g in obj.vertex_groups}
    tcache = {}
    out = []
    for v in me.vertices:
        acc = {}
        for g in v.groups:
            if g.weight <= 1e-5:
                continue
            n = gname[g.group]
            if n not in tcache:
                tcache[n] = targets(n)
            for row, share in tcache[n]:
                acc[row] = acc.get(row, 0.0) + g.weight * share
        ws = sorted(((w, r) for r, w in acc.items()), reverse=True)
        tot = sum(w for w, _ in ws)
        if tot <= 0.0:
            ws, tot = [(1.0, CI["Head"])], 1.0
        STATS["verts"] += 1
        if len(ws) > 4:
            STATS["over4"] += 1
            lost = sum(w for w, _ in ws[4:]) / tot
            STATS["lost"] += lost
            STATS["lost_max"] = max(STATS["lost_max"], lost)
        out.append(ws[:4])
    return out


def quant(ws):
    tot = sum(w for w, _ in ws)
    q = [int(round(255.0 * w / tot)) for w, _ in ws]
    q[0] += 255 - sum(q)
    b = [r for _, r in ws]
    while len(b) < 4:
        b.append(0); q.append(0)
    return tuple(b), tuple(q)


# ================================================================== textures: this identity's skin tile, its wardrobe tiles
PART = {"head": 0, "body": 1, "top": 2, "bottom": 3, "hair": 4, "brow": 5, "eyes": 6, "teeth": 7, "lash": 8, "helmet": 9,
        "own": 10, "shoes": 11, "third": 12}
REG = reg_load()


def first(*pats):
    for p in pats:
        g = sorted(glob.glob(p, recursive=True))
        if g:
            return g[0]
    return None


def normal_rg(px):
    """UE normal maps are DirectX's (+y down the picture); the game's are +y up (people.glsl people_tangent_normal)."""
    return np.stack([px[..., 0], 1.0 - px[..., 1]], -1)


def file_hash(path):
    return hashlib.md5(open(path, "rb").read()).hexdigest()[:10]


# --- the skin tile: head (1024) | body (1024); normal xy, roughness (SRMF g), specular (SRMF r)
skin_c = np.zeros((1024, 2048, 4), np.float32); skin_c[..., 3] = 1.0
skin_n = np.zeros((1024, 2048, 4), np.float32)
for x0, base, nrm, srmf in ((0, "Head_Basecolor", "Head_Normal", "Head_SRMF"), (1024, "Body_Basecolor", "Body_Normal", "Body_SRMF")):
    skin_c[:, x0:x0 + 1024, 0:3] = load_px(f"{MAPS}/{base}.png", (1024, 1024))[..., 0:3]
    skin_n[:, x0:x0 + 1024, 0:2] = normal_rg(load_px(f"{MAPS}/{nrm}.png", (1024, 1024)))
    s = load_px(f"{MAPS}/{srmf}.png", (1024, 1024))
    skin_n[:, x0:x0 + 1024, 2] = s[..., 1]
    skin_n[:, x0:x0 + 1024, 3] = s[..., 0]


# --- THE BODY PICTURE'S SPORTS TOP (2026-12-08, agent mh6c). The MetaHuman body picture has grey underwear painted on it (a
# sports top, briefs). Where a woman's garment leaves the shoulders free - a halter top, string straps, a tank - its wide grey
# straps showed (Grace: "grey straps at the shoulders", which looked like a lining). The top's texels (grey, unsaturated,
# in the upper part of the body's uv: the briefs are lower and stay) take the skin round them, colour, normal and roughness.
def unpaint_top(x0, r0, r1):
    """x0: the tile's column (1024 the body, 0 the head - its picture reaches down over the shoulders); rows r0 .. r1 (0..1)."""
    pic = skin_c[:, x0:x0 + 1024, 0:3]
    mx, mn = pic.max(-1), pic.min(-1)
    grey = ((mx - mn) / np.maximum(mx, 1e-3) < 0.12).astype(np.float32)
    grey[:int(r0 * 1024)] = 0.0
    grey[int(r1 * 1024):] = 0.0                          # (the body's rows below 0.4: the briefs and the legs' pieces)
    grey = (blur(grey, 2.0, 2.0) > 0.02).astype(np.float32)      # (and the darker seams round it)
    if grey.mean() < 0.002:
        return 0.0
    full = 1.0 - grey
    for arr, sl in ((skin_c, slice(0, 3)), (skin_n, slice(0, 4))):
        px = arr[:, x0:x0 + 1024, sl].copy()
        f = full.copy()
        for sg in (3.0, 8.0, 20.0, 60.0):
            w = blur(f, sg, sg)
            c = blur(px * f[..., None], sg, sg) / np.maximum(w, 1e-6)[..., None]
            take = (f < 0.5) & (w > 1e-3)
            px[take] = c[take]
            f = np.maximum(f, take.astype(np.float32))
        arr[:, x0:x0 + 1024, sl] = px
    return float(grey.mean())


if SEX == "f":
    log(f"body picture: the painted sports top replaced by skin ({unpaint_top(1024, 0.0, 0.40) * 100:.1f} % of the body's texels, "
        f"{unpaint_top(0, 0.85, 1.0) * 100:.1f} % of the head's)")


# --- SHORT HAIR PAINTED ON THE SKIN (2026-12-08, agent mh4c). Grooms with no cards - a buzz cut, stubble - come out of the
# build as nothing (the engine they are made for draws them as strands). Here they are painted into the head's picture: a
# mask of where the hair grows, from the head mesh's own vertices by where they are against the eyes (a hairline round the
# head; the beard's area below the cheeks, round the mouth), drawn into the head's uv, then fine grain in the hair's colour
# over the skin, a little rougher. The groom names come from the build's asset list.
GROOMS = sorted(set(re.findall(r"/Grooms/((?:Hair|Beard|Mustache|Goatee)_[A-Za-z]+_[A-Za-z]+)\.", open(f"{RAW}/build_assets.json").read()))) if os.path.exists(f"{RAW}/build_assets.json") else []
BUZZ = HAIR_NAME is None and any(g.startswith("Hair_") and "buzz" in g.lower() for g in GROOMS)
STUBBLE = [g for g in GROOMS if not g.startswith("Hair_") and "stubble" in g.lower()]


def smooth(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def head_mask(fn):
    """fn(up, fwd01, side, ...) -> 0..1 per vertex of the head (metres from the eyes' middle; fwd01 0 at the back of the
    head, 1 at the face) -> a 1024 mask in the head picture (rows from the top), drawn triangle by triangle."""
    o = FACE[1]
    me = o.data
    mw = o.matrix_world
    E = 0.5 * (JW["FACIAL_L_Eye"] + JW["FACIAL_R_Eye"])
    P = np.array([tuple(mw @ v.co) for v in me.vertices], np.float32) - np.array(tuple(E), np.float32)
    up, fwd, side = P[:, 2], -P[:, 1], np.abs(P[:, 0])
    band = (up > 0.0) & (up < 0.08)
    f0, f1 = float(fwd[band].min()), float(fwd[band].max())
    f01 = np.clip((fwd - f0) / max(f1 - f0, 1e-3), 0.0, 1.0)
    W = float(side[(up > 0.03) & (up < 0.07)].max())
    m = fn(up, f01, side, W)
    M = np.zeros((1024, 1024), np.float32)
    Wt = np.zeros((1024, 1024), np.float32)
    uvl = me.uv_layers.active.data
    for poly in me.polygons:
        if poly.material_index != 0:
            continue
        li = list(poly.loop_indices); vi = list(poly.vertices)
        for k in range(1, len(li) - 1):
            tri = (0, k, k + 1)
            xs = [uvl[li[t]].uv[0] * 1024.0 for t in tri]; ys = [(1.0 - uvl[li[t]].uv[1]) * 1024.0 for t in tri]
            vals = [m[vi[t]] for t in tri]
            x0, x1 = max(int(min(xs)), 0), min(int(max(xs)) + 2, 1024); y0, y1 = max(int(min(ys)), 0), min(int(max(ys)) + 2, 1024)
            if x1 <= x0 or y1 <= y0:
                continue
            gx, gy = np.meshgrid(np.arange(x0, x1) + 0.5, np.arange(y0, y1) + 0.5)
            d = (ys[1] - ys[2]) * (xs[0] - xs[2]) + (xs[2] - xs[1]) * (ys[0] - ys[2])
            if abs(d) < 1e-9:
                continue
            l0 = ((ys[1] - ys[2]) * (gx - xs[2]) + (xs[2] - xs[1]) * (gy - ys[2])) / d
            l1 = ((ys[2] - ys[0]) * (gx - xs[2]) + (xs[0] - xs[2]) * (gy - ys[2])) / d
            l2 = 1.0 - l0 - l1
            ins = (l0 >= -0.02) & (l1 >= -0.02) & (l2 >= -0.02)
            M[y0:y1, x0:x1] = np.where(ins, l0 * vals[0] + l1 * vals[1] + l2 * vals[2], M[y0:y1, x0:x1])
            Wt[y0:y1, x0:x1] = np.maximum(Wt[y0:y1, x0:x1], ins)
    # (texels no triangle covers - the uv gaps - take their neighbours' value, so the mips do not pull the edge in)
    for _ in range(4):
        g = blur(M * Wt, 2.0, 2.0) / np.maximum(blur(Wt, 2.0, 2.0), 1e-4)
        M = np.where(Wt > 0, M, g); Wt = np.maximum(Wt, (blur(Wt, 2.0, 2.0) > 0.01).astype(np.float32))
    return np.clip(blur(M, 0.8, 0.8), 0.0, 1.0)


def scalp_fn(up, f, side, W):
    """The hairline round the head: the forehead's ~7 cm over the eyes, the temples, over the ears, the nape below the ears."""
    T = np.interp(f, [0.0, 0.25, 0.40, 0.50, 0.62, 0.75, 0.86, 1.0], [-0.085, -0.075, -0.03, 0.022, 0.032, 0.045, 0.068, 0.072])
    ear = (f > 0.28) & (f < 0.72) & (up < 0.04) & (side > 0.9 * W)
    return smooth(-0.008, 0.010, up - T) * (~ear)


def beard_fn(up, f, side, W):
    """Stubble: the jaw, the chin, the upper lip and the cheeks below the cheekbones, up the sideburns; not the lips."""
    mouth = MOUTH_Y_M
    top = np.interp(f, [0.50, 0.58, 0.68, 0.80, 0.90, 1.0], [0.02, 0.0, -0.035, -0.048, -0.052, -0.052])
    m = smooth(0.008, -0.008, up - top) * smooth(0.40, 0.55, f) * smooth(mouth - 0.110, mouth - 0.070, up)
    lips = (np.abs(up - mouth) < 0.011) & (side < MOUTH_W + 0.004) & (f > 0.8)
    return m * (~lips)


def paint_hair(mask, dens, grain, rough):
    """Fine grain in the hair's colour over the head picture where mask says, `dens` of the skin covered."""
    rng = np.random.default_rng(int(hashlib.md5(WHO.encode()).hexdigest()[:8], 16))
    nz = blur(rng.random((1024, 1024)).astype(np.float32), grain, grain)
    nz = (nz - nz.mean()) / max(float(nz.std()), 1e-6)
    # (2026-12-08, mh6c: the edge - a hairline, the beard's line on the cheeks - broken up by a coarser noise, so it thins out
    #  irregularly over a centimetre instead of a painted line; the grain itself a little stronger)
    nc = blur(rng.random((1024, 1024)).astype(np.float32), 4.0, 4.0)
    nc = (nc - nc.mean()) / max(float(nc.std()), 1e-6)
    m = np.clip(mask + 0.9 * nc * mask * (1.0 - mask), 0.0, 1.0)
    cover = np.clip(m * dens * (1.0 + 0.5 * nz), 0.0, 1.0)[..., None]
    skin = np.power(np.clip(skin_c[:, 0:1024, 0:3], 0.0, 1.0), 2.2)
    hair = np.array(HAIR_RGB, np.float32) * np.clip(0.75 + 0.25 * nz, 0.4, 1.4)[..., None]
    skin_c[:, 0:1024, 0:3] = np.power(skin * (1.0 - cover) + hair * cover, 1.0 / 2.2)
    skin_n[:, 0:1024, 2] = skin_n[:, 0:1024, 2] * (1.0 - cover[..., 0]) + rough * cover[..., 0]
    skin_n[:, 0:1024, 0:2] += (0.06 * nz * mask)[..., None]


LIPS_B = [JW[n] for n in JW if "LipCorner" in n and n.startswith("FACIAL_")]
_E = 0.5 * (JW["FACIAL_L_Eye"] + JW["FACIAL_R_Eye"])
MOUTH_Y_M = float(sum(p.z for p in LIPS_B) / len(LIPS_B) - _E.z) if LIPS_B else -0.075
MOUTH_W = float(max(abs(p.x - _E.x) for p in LIPS_B)) if LIPS_B else 0.025
if BUZZ:
    paint_hair(head_mask(scalp_fn), 0.92, 0.7, 0.75)
    log(f"buzz cut painted on the scalp ({[g for g in GROOMS if g.startswith('Hair_')]})")
if STUBBLE:
    paint_hair(head_mask(beard_fn), 0.55, 0.6, 0.65)
    log(f"stubble painted on the jaw ({STUBBLE}); mouth {MOUTH_Y_M:.3f} m below the eyes, half wide {MOUTH_W:.3f}")
tile_save(f"skin_{WHO}", u8(skin_c), u8(skin_n))
WARD = {}                                       # tile key -> (x, y, w, h) in the wardrobe atlas


def ward(key, c, n):
    """A wardrobe tile (c: colour, n: normal - float, h x w x 4, the same size): placed once, saved for the pack."""
    h, w = c.shape[:2]
    WARD[key] = reg_place(REG, key, w, h)
    tile_save(key, u8(c), u8(half(n)))
    return key


def flat_n(h, w, rough, spec=0.5):
    n = np.zeros((h, w, 4), np.float32); n[..., 0:2] = 0.5; n[..., 2] = rough; n[..., 3] = spec
    return n


# --- the eyes, the teeth, the lashes (each once for the cast: keyed by the picture's own bytes)
EYES_KEY = TEETH_KEY = LASH_KEY = None
if os.path.exists(f"{MAPS}/Eyes_Color.png"):
    c = load_px(f"{MAPS}/Eyes_Color.png", (512, 512)); c[..., 3] = 1.0
    n = flat_n(512, 512, 0.05)
    if os.path.exists(f"{MAPS}/Eyes_Normal.png"):
        n[..., 0:2] = normal_rg(load_px(f"{MAPS}/Eyes_Normal.png", (512, 512)))
    EYES_KEY = ward("eyes_" + file_hash(f"{MAPS}/Eyes_Color.png"), c, n)
if os.path.exists(f"{MAPS}/Teeth_Color.png"):
    c = load_px(f"{MAPS}/Teeth_Color.png", (256, 256)); c[..., 3] = 1.0
    TEETH_KEY = ward("teeth_" + file_hash(f"{MAPS}/Teeth_Color.png"), c, flat_n(256, 256, 0.25))
if os.path.exists(f"{MAPS}/Eyelashes_Color.png"):
    c = load_px(f"{MAPS}/Eyelashes_Color.png", (256, 256))
    LASH_KEY = ward("lash_" + file_hash(f"{MAPS}/Eyelashes_Color.png"), c, flat_n(256, 256, 0.6))


# --- HAIR CARDS (stage 3, the hair fix; people.glsl "HAIR"). A MetaHuman card atlas (CardsAtlas_Attribute): r the strands'
# coverage (single strands a pixel or two wide, 13 % of the texels), g and b per-strand values spread into the gaps (the
# strand's root place on the scalp - a seed per strand), a unused. There is no colour: the groom's melanin gives it. Made
# here: a = LOCK coverage - the strands spread across the card (a wide blur across, a short one along), the tips thinning
# out; rgb = the strand's shade (a strand lighter than the gap beside it, which shows strands deeper in; the root third
# darker; a little per-strand variation), normalised so the card's mean is 0.5 linear (x2 x the hair colour in the
# shader); the normal atlas' rg = the strand's direction (root to tip, x right / y down the picture) from the strands'
# own structure smoothed over its neighbours, b roughness, a the root-to-tip place.
def card_bands(cov):
    """Each texel's root-to-tip place: the card's strands run down the picture, each card a band of rows with empty
    rows round it - per column, the runs of (wide-blurred) coverage; 0 at a run's top, 1 at its bottom."""
    occ = blur(cov, 6.0, 3.0) > 0.004
    h, w = occ.shape
    t = np.zeros((h, w), np.float32)
    for x in range(w):
        col = occ[:, x]
        if not col.any():
            continue
        d = np.diff(np.concatenate([[0], col.astype(np.int8), [0]]))
        starts, ends = np.where(d == 1)[0], np.where(d == -1)[0]
        for s0, e0 in zip(starts, ends):
            n = max(e0 - s0 - 1, 1)
            t[s0:e0, x] = np.arange(e0 - s0, dtype=np.float32) / n
    return t


def strand_dir(cov):
    """The strands' direction (unit, y >= 0: root to tip) from the structure tensor of the coverage, smoothed; where
    it says little, straight down."""
    c = blur(cov, 1.0, 1.0)
    gy, gx = np.gradient(c)
    jxx, jyy, jxy = blur(gx * gx, 5.0, 5.0), blur(gy * gy, 5.0, 5.0), blur(gx * gy, 5.0, 5.0)
    # the eigenvector of the smaller eigenvalue: along the strands
    ang = 0.5 * np.arctan2(2.0 * jxy, jxx - jyy) + 0.5 * np.pi
    dx, dy = np.cos(ang), np.sin(ang)
    flip = dy < 0.0
    dx[flip] *= -1.0; dy[flip] *= -1.0
    coh = np.sqrt((jxx - jyy) ** 2 + 4.0 * jxy ** 2) / np.maximum(jxx + jyy, 1e-9)
    k = np.clip((coh - 0.15) / 0.35, 0.0, 1.0)
    dx, dy = dx * k, dy * k + (1.0 - k)
    l = np.maximum(np.sqrt(dx * dx + dy * dy), 1e-6)
    return dx / l, dy / l


def maxfilter(a, rx, ry):
    """The most of a within +-rx columns and +-ry rows (doubling steps)."""
    def ax(b, r, axis):
        out = b.copy()
        for s in range(1, r + 1, 2):
            out = np.maximum(out, np.maximum(np.roll(b, s, axis), np.roll(b, -s, axis)))
        return out
    return ax(ax(a, rx, 1), ry, 0)


def make_hair_tile(path, size, lock_w, lock_h, gain):
    a = load_px(path)                      # (2K)
    cov, seed = a[..., 0], a[..., 1]
    t = card_bands(cov)
    # (each card a whole lock, however sparse its strands are drawn: the spread coverage against the most of it near by -
    #  a card's core reaches 1, its sides and tips fall off as the spread does; the first try, a fixed gain, left the
    #  sparse cards at a third and the background showed through them: the hair read grey)
    lb = blur(cov, lock_w, lock_h)
    m = maxfilter(lb, 24, 48)
    lock = np.clip(lb / np.maximum(m, 0.03) * gain, 0.0, 1.0) ** 0.6 * np.clip(m / 0.03, 0.0, 1.0)
    lock *= 1.0 - 0.55 * np.clip((t - 0.72) / 0.28, 0.0, 1.0)          # (the tips thin out)
    alpha = np.maximum(cov, lock)
    shade = (0.72 + 0.40 * blur(cov, 0.6, 0.6)) * (0.62 + 0.38 * np.clip(t / 0.35, 0.0, 1.0)) * (0.90 + 0.20 * seed)
    m = (shade * alpha).sum() / max(alpha.sum(), 1e-6)
    shade *= 0.5 / max(m, 1e-6)
    dx, dy = strand_dir(cov)
    c = np.zeros(a.shape, np.float32)
    c[..., 0:3] = srgb(shade)[..., None]
    c[..., 3] = alpha
    n = np.zeros(a.shape, np.float32)
    n[..., 0] = 0.5 + 0.5 * dx; n[..., 1] = 0.5 + 0.5 * dy; n[..., 2] = 0.4; n[..., 3] = t
    while c.shape[0] > size:
        c, n = half(c), half(n)
    return c, n


HAIR_KEY = BROW_KEY = None
hp = first(f"{B}/Grooms/Textures/*CardsAtlas_Attribute.png")
if hp and HAIR_NAME:
    HAIR_KEY = "hair_" + HAIR_NAME
    if HAIR_KEY not in REG["cells"] or not os.path.exists(tile_path(HAIR_KEY, False)):
        c, n = make_hair_tile(hp, 1024, 3.5, 1.2, 1.4)
        ward(HAIR_KEY, c, n)
    else:
        WARD[HAIR_KEY] = tuple(REG["cells"][HAIR_KEY])
bp = None
if BROW_NAME:
    bp = first(f"{COMMON}/Optional/Grooms/GroomAssets/Eyebrows/{BROW_NAME}/*CardsAtlas_Attribute.png",
               f"{COMMON}/Optional/Grooms/GroomAssets/Eyebrows/*/*CardsAtlas_Attribute.png")
if bp:
    BROW_KEY = "brow_" + (BROW_NAME or os.path.basename(bp))
    if BROW_KEY not in REG["cells"] or not os.path.exists(tile_path(BROW_KEY, False)):
        c, n = make_hair_tile(bp, 512, 1.2, 0.6, 1.2)
        ward(BROW_KEY, c, n)
    else:
        WARD[BROW_KEY] = tuple(REG["cells"][BROW_KEY])


# --- FACIAL HAIR: its cards' tiles (as the hair's, finer locks); below the mouth they move with the jaw
FACIAL_KEYS = {}
for nm, d in FACIAL:
    p = first(f"{B}/Grooms/Textures/{nm}_CardsAtlas_Attribute.png", f"{COMMON}/Optional/Grooms/GroomAssets/*/{nm}/*CardsAtlas_Attribute.png",
              f"{FBXROOT}/**/{nm}*CardsAtlas_Attribute.png")
    if not p:
        log(f"facial hair {nm}: no card atlas - left out"); continue
    key = "fhair_" + nm
    if key in REG["cells"] and os.path.exists(tile_path(key, False)):
        WARD[key] = tuple(REG["cells"][key])
    else:
        c, n = make_hair_tile(p, 512, 1.5, 0.8, 1.3)
        ward(key, c, n)
    FACIAL_KEYS[nm] = key
LIPS = [jpos(n) for n in JW if "LipCorner" in n and n.startswith("FACIAL_")]
MOUTH_Y = sum(p.y for p in LIPS) / len(LIPS) if LIPS else bind[CI["Jaw"]].y - 0.02


def beard_weights(co):
    t = min(max((MOUTH_Y + 0.004 - co.y) / 0.025, 0.0), 1.0)
    return [(1.0 - t, CI["Head"]), (t, CI["Jaw"])] if 0.0 < t < 1.0 else [(1.0, CI["Jaw"] if t >= 1.0 else CI["Head"])]


# --- GARMENTS: per material, its kind and its tile
def tex_files(asset_path):
    """The picture(s) of a texture asset: [file], or for a UDIM texture (<name>.1001.png, .1002 ...: the Fab garments made
    of several tiles) the tiles along u in order. [] when it was not exported."""
    if not asset_path:
        return []
    rel = asset_path.replace("/Game/MHBuild/", "build/").replace("/MetaHumanCharacter/Optional/", "optional/").replace("/Game/", "game/").lstrip("/")
    for ext in (".png", ".tga"):
        if os.path.exists(f"{FBXROOT}/{rel}{ext}"):
            return [f"{FBXROOT}/{rel}{ext}"]
    out = []
    while os.path.exists(f"{FBXROOT}/{rel}.{1001 + len(out)}.png"):
        out.append(f"{FBXROOT}/{rel}.{1001 + len(out)}.png")
    return out


def find_tex(texs, words, avoid=(), with_key=False):
    """The first texture parameter whose name has one of `words` (and none of `avoid`) that was exported: its files."""
    for k, v in texs.items():
        kl = k.lower()
        if any(w in kl for w in words) and not any(a in kl for a in avoid):
            f = tex_files(v)
            if f and "placeholder" not in f[0].lower() and "t_flat_" not in f[0].lower():
                return (f, kl) if with_key else f
    return (None, None) if with_key else None


SHOE_WORDS = ("shoe", "sneaker", "boot", "flip", "loafer", "flat", "oxford", "hightop", "sandal", "heel", "footwear")
BOTTOM_WORDS = ("short", "pant", "jean", "trouser", "skirt", "legging", "bottom", "thong", "brief", "sweatpant",
                "mdf503")      # (the parametric kits name their items by number: 503 the carpenter trousers)
COLOUR_WORDS = ("basecolor", "base color", "albedo", "diffuse", "colour", "color", "_bc")
COLOUR_AVOID = ("detail", "mask", "print", "macro", "pill", "distort", "tint", "multiply")


def garment_kind(mat_name, s):
    if mat_name in MADE:
        return MADE[mat_name].get("kind", "own")
    if MADE and not any(k.lower() in mat_name.lower() for k in GAME.get("keep", [])):
        return "hide"                             # (a made outfit: of the build's garments only those kept - the shoes)
    for sub, kind in GAME.get("garments", {}).items():
        if sub.lower() in mat_name.lower():
            return kind
    if s is not None and ("M_Hide" in (s.get("parent") or "") or re.match(r"bodytype[0-9]", mat_name.lower())):
        return "hide"          # (a section the build hides: M_Hide, another body type's sections of a parametric garment)
    texs = (s or {}).get("textures", {})
    nl = mat_name.lower()
    if any(w in nl for w in SHOE_WORDS):
        return "shoes"
    if any(k.lower() == "tiling" and float(v) > 1.01 for k, v in ((s or {}).get("scalars") or {}).items()):
        return "bottom" if any(w in nl for w in BOTTOM_WORDS) else "top"      # (a tiling cloth from a material library: no picture of the garment - the person's colour)
    if find_tex(texs, COLOUR_WORDS + ("_d",), COLOUR_AVOID):
        return "own"
    return "bottom" if any(w in nl for w in BOTTOM_WORDS) else "top"


# THE PERSON'S COLOURS (2026-12-08, agent mh4c). A tinted garment's tile: rgb = the cloth's shade (grey; mean 0.5 over the
# garment) where the person's colour goes, the garment's own colour where it does not - a second panel, a print, stitching,
# a zipper, buttons; alpha = how much of the person's colour (people.glsl people_mh_surface: mix(own, shade x 2 x colour, a)).
# Where the parts are comes from the garment kits' own masks:
#   the MetaHuman garment kit (M_fabric_simpler...): "Masks" g = part B, b = part C (often metal: zipper pulls, eyelets; on some
#     garments a trim), the rest part A; colours diffuse_color_1 / B_diffuse_color_1 / C_color
#   the parametric kit (..._AssetMaster): "Masks 1 - 4" r g b a = parts M1..M4 over the grey "Base Color", tints "M<i> Tint"
# A textile part that covers much of the garment (>= 15 % of its surface, sampled on the mesh) takes the person's colour,
# a small one (a trim, a print, stitches, metal) keeps its own.
# Which colours a person's garment is drawn in: a palette per garment written into the rig ("tint top|bottom|third r g b ..."),
# picked per person by the engine (player_body.cpp people_look) - natural cloth colours for that kind of garment.
PALETTES = {      # (linear albedo; x the cloth's shade, whose mean is 1 after the shader's x 2)
    "tee":   [(0.72, 0.71, 0.68), (0.25, 0.25, 0.25), (0.022, 0.022, 0.024), (0.03, 0.05, 0.12), (0.33, 0.04, 0.04),
              (0.09, 0.13, 0.06), (0.30, 0.45, 0.60), (0.50, 0.34, 0.06), (0.04, 0.20, 0.22), (0.62, 0.34, 0.40)],
    "knit":  [(0.22, 0.22, 0.22), (0.05, 0.05, 0.055), (0.03, 0.045, 0.10), (0.20, 0.03, 0.045), (0.05, 0.11, 0.06),
              (0.58, 0.53, 0.43), (0.38, 0.26, 0.14), (0.02, 0.02, 0.022), (0.16, 0.20, 0.27)],
    "work":  [(0.34, 0.28, 0.17), (0.12, 0.13, 0.07), (0.06, 0.06, 0.065), (0.025, 0.025, 0.027), (0.42, 0.40, 0.34),
              (0.17, 0.11, 0.06), (0.05, 0.07, 0.12)],
    "sweat": [(0.022, 0.022, 0.024), (0.06, 0.06, 0.065), (0.24, 0.24, 0.24), (0.03, 0.04, 0.10), (0.14, 0.05, 0.12),
              (0.10, 0.12, 0.08)],
    "denim": [(0.06, 0.09, 0.18), (0.22, 0.30, 0.42), (0.035, 0.035, 0.04), (0.30, 0.25, 0.16), (0.55, 0.52, 0.45),
              (0.13, 0.14, 0.15)],
    "shorts": [(0.03, 0.05, 0.12), (0.30, 0.25, 0.15), (0.11, 0.12, 0.07), (0.022, 0.022, 0.024), (0.40, 0.06, 0.05),
               (0.06, 0.09, 0.18), (0.42, 0.40, 0.34), (0.04, 0.20, 0.22)],
    "swim":  [(0.02, 0.03, 0.10), (0.022, 0.022, 0.024), (0.45, 0.04, 0.05), (0.03, 0.22, 0.26), (0.70, 0.24, 0.16),
              (0.68, 0.67, 0.63), (0.38, 0.08, 0.26)],
    # (the made garments': natural linen; a summer dress; a waiter's apron)
    "linen": [(0.62, 0.58, 0.48), (0.72, 0.71, 0.67), (0.42, 0.36, 0.25), (0.05, 0.08, 0.16), (0.16, 0.20, 0.13),
              (0.48, 0.20, 0.12), (0.30, 0.42, 0.52)],
    "sundress": [(0.72, 0.52, 0.10), (0.55, 0.10, 0.10), (0.10, 0.25, 0.42), (0.62, 0.30, 0.38), (0.12, 0.34, 0.26),
                 (0.70, 0.68, 0.60), (0.40, 0.18, 0.40), (0.78, 0.36, 0.16)],
    "apron": [(0.022, 0.022, 0.024), (0.05, 0.10, 0.07), (0.20, 0.03, 0.045), (0.03, 0.045, 0.10), (0.30, 0.25, 0.17)],
}


def palette_of(mat_name, kind):
    n = mat_name.lower()
    if kind == "top":
        if any(w in n for w in ("hoodie", "sweater", "jumper", "cardigan")):
            return "knit"
        if "mdf492" in n:                      # (the long-sleeved one-piece swimsuit)
            return "swim"
        return "tee"
    if kind == "bottom":
        if any(w in n for w in ("cargo", "mdf503", "trouser", "chino")):
            return "work"
        if any(w in n for w in ("sweatpant", "yoga", "legging", "jogger")):
            return "sweat"
        if "arcj_shorts" in n or "jean" in n or "denim" in n:
            return "denim"
        return "shorts"
    return "tee"


GKIND = {}                                     # material name -> (kind, tile key)
GREY = {}                                      # tile key -> the tinted kind a grey "own" picture became
TINTS = {}                                     # "top" / "bottom" / "third" -> palette name (the rig's tint lines)
UDIM = {}                                      # tile key -> how many UDIM tiles along u it holds side by side (1: one picture)


def lin_of(v, floor=0.0):
    return np.maximum(np.array((v or [0.08, 0.08, 0.08])[:3], np.float32), floor)


def load_row(files, size, n, ch=None):
    """One picture, or a UDIM row of n tiles side by side squeezed into one square (u / n), size x size x 4."""
    if n == 1:
        px = load_px(files[0], (size, size))
    else:
        w = size // n
        px = np.zeros((size, size, 4), np.float32)
        for i in range(n):
            if i < len(files):
                px[:, i * w:(i + 1) * w] = load_px(files[i], (w, size))
        px[:, n * w:] = px[:, n * w - 1:n * w]
    return px if ch is None else px[..., ch]


def fill_empty(px):
    """A garment picture's empty texels (pure black round the uv islands) take the colour of the islands near them: some
    small pieces (a fly, a pocket bag) are mapped onto the empty part, which showed as a black patch on the shorts."""
    empty = (px.max(-1) < 0.002).astype(np.float32)
    if empty.mean() < 0.01:
        return px
    full = 1.0 - empty
    out = px.copy()
    for sg in (2.0, 6.0, 18.0, 54.0):
        w = blur(full, sg, sg)
        c = blur(px * full[..., None], sg, sg) / np.maximum(w, 1e-6)[..., None]
        take = (empty > 0) & (w > 1e-3)
        out[take] = c[take]
        full = np.maximum(full, take.astype(np.float32)); empty = 1.0 - full
        px = out
    return out


def mesh_samples(obj, slot, size, n):
    """Where the garment's surface is in its picture: per polygon of the material slot its uv centre (texel row, column)
    and its uv area - to measure how much of the garment a mask covers (the picture's empty texels do not count)."""
    me = obj.data
    uvl = me.uv_layers.active.data if me.uv_layers.active else None
    if uvl is None:
        return None
    rows, cols, wts = [], [], []
    for p in me.polygons:
        if p.material_index != slot:
            continue
        us = [uvl[l].uv[0] for l in p.loop_indices]; vs = [uvl[l].uv[1] for l in p.loop_indices]
        u, v = sum(us) / len(us), sum(vs) / len(vs)
        if n == 1:
            u -= math.floor(u)
        else:
            u = min(max(u / n, 0.0), 0.9999) * (size // n * n) / size
        a = 0.5 * abs((us[1] - us[0]) * (vs[2] - vs[0]) - (us[2] - us[0]) * (vs[1] - vs[0])) if len(us) >= 3 else 0.0
        rows.append(min(int((1.0 - min(max(v, 0.0), 0.9999)) * size), size - 1)); cols.append(min(int(u * size), size - 1)); wts.append(a + 1e-9)
    if not rows:
        return None
    return np.array(rows), np.array(cols), np.array(wts) / sum(wts)


def garment_tile(mat_name, obj=None, slot=0):
    if mat_name in GKIND:
        return GKIND[mat_name]
    if mat_name in MADE:                           # (a made garment: its tile is drawn already, in the tiles' own form - prints.py)
        m = MADE[mat_name]
        kind = m.get("kind", "own")
        key = f"made_{os.path.basename(m['tile'])}_{file_hash(m['tile'] + '_c.png')}"
        if key not in WARD:
            c = load_px(m["tile"] + "_c.png", (1024, 1024))
            if kind == "own":
                c[..., 3] = 1.0
            ward(key, c, load_px(m["tile"] + "_n.png", (1024, 1024)))
            UDIM[key] = 1
        if kind in ("top", "bottom", "third") and kind not in TINTS:
            TINTS[kind] = m.get("palette") or palette_of(mat_name, kind)
        GKIND[mat_name] = (kind, key)
        log(f"garment material {mat_name}: made, {kind}, tile {key}")
        return GKIND[mat_name]
    s = MATS.get(mat_name) or MATS.get(re.sub(r"_[0-9]+$", "", mat_name))      # (Blender numbers a name it has seen: _2, _3 ...)
    kind = garment_kind(mat_name, s)
    if kind == "hide":
        GKIND[mat_name] = ("hide", None); return GKIND[mat_name]
    texs = (s or {}).get("textures", {})
    vecs = (s or {}).get("vectors") or {}
    parent = ((s or {}).get("parent") or "").split("/")[-1]
    size = 512 if kind == "shoes" else 1024          # (shoes: small on the screen; the wardrobe atlas holds 64 garment tiles of 1024)
    col = find_tex(texs, COLOUR_WORDS, COLOUR_AVOID)
    ao, ao_k = find_tex(texs, ("ao", "occlusion"), ("pill",), with_key=True)
    nrm = find_tex(texs, ("normal",), ("detail", "pill", "micro", "bent", "wrinkle"))
    masks = find_tex(texs, ("mask",), ("custom", "stitch", "5 - 8", "05to08", "clipping", "wear"))
    if any(k.lower() == "tiling" and float(v) > 1.01 for k, v in ((s or {}).get("scalars") or {}).items()):
        col = ao = nrm = masks = None          # (tiling cloth pictures: not the garment's own layout)
    if s is None and "DG_" in mat_name:        # (stage 1's raw exports have no materials.json: the default garment's own files)
        shape = mat_name.split("DG_")[1].split("_")[0]
        key = "Shirt" if "Shirt" in mat_name else "Short"
        tex = f"{COMMON}/Optional/Clothing/DefaultGarment/ClothAssets/{shape}/Textures/DG_{shape}_{key}"
        ao = [tex + "_AO.png"] if os.path.exists(tex + "_AO.png") else None
        nrm = [tex + "_Normal.png"] if os.path.exists(tex + "_Normal.png") else None
    udim = max(len(x) for x in (col, ao, nrm, masks) if x) if any((col, ao, nrm, masks)) else 1
    if udim > 1 and vecs.get("UDIM Size"):
        udim = max(1, min(udim, int(round(vecs["UDIM Size"][0]))))      # (the tiles this size of the parametric garment uses)
    fabric = parent.startswith("M_fabric") and masks is not None
    khaos = "AssetMaster" in parent and masks is not None
    first = (col or ao or nrm)
    base = os.path.basename(first[0]).split(".")[0] if first else re.sub(r"_[0-9]+$", "", mat_name)
    # (the tile holds the garment's own colours too: one per set of them - the cast's items carry their kit's defaults)
    sig = hashlib.md5(json.dumps([kind, sorted((k, [round(x, 3) for x in v]) for k, v in vecs.items())]).encode()).hexdigest()[:6]
    key = f"g_{base}_{sig}"
    if key not in WARD:
        a = load_row(ao, size, udim, 3 if ao_k and "bent" in ao_k else 0) if ao else np.ones((size, size), np.float32)
        # (2026-12-08, mh6c: the occlusion at least 0.5 - a pocket's bag, the inside of a waistband or a lining is baked near
        #  black, and seen through a pocket's opening it was a black slit; the game shades the folds and openings itself, the
        #  people's own occlusion and capsules)
        a = np.clip(a, 0.5, 1.0)
        smp = mesh_samples(obj, slot, size, udim) if obj is not None else None
        cover = lambda m: float((m[smp[0], smp[1]] * smp[2]).sum()) if smp is not None else float(m.mean())
        own = np.zeros((size, size, 3), np.float32)      # (linear: the garment's own colour where it keeps it)
        tw = np.ones((size, size), np.float32)           # (how much of the person's colour)
        lum = np.ones((size, size), np.float32)          # (the cloth's own light and dark: a print, a weave - grey)
        note = ""
        if col:
            px = fill_empty(np.power(np.clip(load_row(col, size, udim)[..., 0:3], 0.0, 1.0), 2.2))
            sat = cover(px.max(-1) - px.min(-1)) / max(cover(px.max(-1)), 1e-4)
            if kind == "own" and sat >= 0.12:
                own, tw = px, np.zeros_like(tw)
            else:
                if kind == "own":                # (a grey picture: the garment is coloured by its material - the person's colour here)
                    kind = "bottom" if any(w in mat_name.lower() for w in BOTTOM_WORDS) else "top"
                lum = px.mean(-1)
                own = px
            note = f"picture sat {sat:.2f}"
        if fabric and kind != "own":
            m = load_row(masks, size, udim)
            pB, pC = np.clip(m[..., 1], 0, 1) * (1.0 - np.clip(m[..., 2], 0, 1)), np.clip(m[..., 2], 0, 1)
            pA = np.clip(1.0 - pB - pC, 0.0, 1.0)
            cA, cB, cC = lin_of(vecs.get("diffuse_color_1"), 0.01), lin_of(vecs.get("B_diffuse_color_1"), 0.01), lin_of(vecs.get("C_color"), 0.02)
            own = pA[..., None] * cA + pB[..., None] * cB + pC[..., None] * cC
            if kind in ("shoes",):
                tw = np.zeros_like(tw)
            else:
                fA, fB, fC = cover(pA), cover(pB), cover(pC)
                tw = pA * float(fA >= 0.15 or fA >= fB) + pB * float(fB >= 0.15 or fB > fA) + pC * float(fC >= 0.15)
            note = f"kit masks: A {cover(pA):.2f} B {cover(pB):.2f} C {cover(pC):.2f}"
        elif khaos and kind != "own":
            m = np.clip(load_row(masks, size, udim), 0.0, 1.0)
            tw = np.zeros_like(tw); keep = []
            rest = np.ones_like(tw)
            for i in range(4):
                f = cover(m[..., i])
                if i == 0 or f >= 0.15:
                    tw = np.maximum(tw, m[..., i])
                else:
                    own_i = (own if col else np.ones_like(own)) * lin_of(vecs.get(f"M{i + 1} Tint", [1, 1, 1]))
                    own = own * (1.0 - m[..., i:i + 1]) + own_i * m[..., i:i + 1]
                    rest = rest * (1.0 - m[..., i]); keep.append(f"M{i + 1} {f:.2f}")
            tw = np.clip(tw, 0.0, 1.0) * rest
            note = "kit masks: own " + (", ".join(keep) or "none")
        elif not col and kind in ("own", "shoes"):      # (no picture: its colour parameter)
            own = np.broadcast_to(lin_of(vecs.get("diffuse_color_1") or next((vv for kk, vv in vecs.items() if "color" in kk.lower() and max(vv[:3]) > 0.01), None)), own.shape).copy()
            tw = np.zeros_like(tw)
        if kind in ("own", "shoes"):
            tw = np.zeros_like(tw)
        # the tinted shade: the cloth's own lightness x its occlusion, mean 0.5 over the tinted part of the garment
        shade = lum * (0.35 + 0.65 * a)
        wsum = cover(tw)
        mean = cover(shade * tw) / wsum if wsum > 1e-4 else 1.0
        shade = np.clip(0.5 * shade / max(mean, 1e-4), 0.0, 1.0)
        rgb = tw[..., None] * shade[..., None] + (1.0 - tw[..., None]) * own * (0.4 + 0.6 * a[..., None])
        c = np.zeros((size, size, 4), np.float32)
        c[..., 0:3] = srgb(rgb)
        c[..., 3] = tw if kind not in ("own", "shoes") else 1.0
        rough = 0.55 if kind == "shoes" else 0.85
        for kk, vv in ((s or {}).get("scalars") or {}).items():
            if kk.lower() in ("roughness", "rough", "roughness_value"):
                rough = float(vv)
        n = flat_n(size, size, rough)
        if nrm:
            n[..., 0:2] = normal_rg(load_row(nrm, size, udim))
        ward(key, c, n)
        UDIM[key] = udim
        if kind not in ("own", "shoes"):
            GREY[key] = kind
        log(f"  tile {key}: {kind}, udim {udim}, person's colour on {cover(tw) * 100:.0f} % ({note})")
    kind = GREY.get(key, kind)
    if kind in ("top", "bottom", "third") and kind not in TINTS:
        TINTS[kind] = palette_of(mat_name, kind)
    GKIND[mat_name] = (kind, key)
    log(f"garment material {mat_name}: {kind}, tile {key}")
    return GKIND[mat_name]


# ================================================================== the uv each part writes
def skin_uv(tile, uv, ut=0):
    """ut: the polygon's uv tile along u. (2026-12-08, mh6c: the body meshes' uv is on UDIM 1002 - u 1.01 .. 1.99 - and was
    clamped to the tile's right edge: every body sampled one column of its picture, bands by height on all bare skin.)"""
    u = min(max(uv[0] - ut, 0.0005), 0.9995)
    v = min(max(uv[1], 0.0005), 0.9995)
    return (0.5 * u + (0.0 if tile == "head" else 0.5)) + 4.0 * (16 + PART[tile]), 1.0 - v


def ward_uv(part, key, uv, ut=0):
    """ut: the polygon's uv tile along u (a material on UDIM 1002 with a picture of its own - a zipper)."""
    x, y, w, h = WARD[key] if key else (0, 0, 64, 64)
    n = UDIM.get(key, 1)
    u = uv[0] - ut if n == 1 else min(max(uv[0] / n, 0.0), 1.0) * (w // n * n) / w      # (a UDIM row: its tiles side by side, load_row)
    u = min(max(u, 0.0005), 0.9995)
    v = min(max(uv[1], 0.0005), 0.9995)
    return (x + u * w) / WAT + 4.0 * (16 + PART[part]), (y + (1.0 - v) * h) / WAT


def place(role, uv, ut=0):
    """role: (part, wardrobe key) or a skin tile name."""
    if role in ("head", "body"):
        return skin_uv(role, uv, ut)
    return ward_uv(role[0], role[1], uv, ut)


# ================================================================== meshes
class Part:
    def __init__(self, obj, role_of_slot, rigid=None, uv_name=None, max_tris=0, others=None):
        self.obj, self.role_of_slot, self.rigid, self.uv_name, self.max_tris = obj, role_of_slot, rigid, uv_name, max_tris
        self.others = others        # (the other garments of this level: what may cover it - COVERED LAYERS)


# LAYERS (2026-12-08, agent mh4c): where the build left an inner garment poking through an outer one, game.json says which
# to push in: "inset": {"<part of the material name>": metres} - the whole garment in along its normals (a T-shirt under a
# jacket); "tuck": {"<part of the material name>": metres} - only below the top of the trousers (a blouse tucked in: its
# hem showed through the trousers as red spots), blended in over 2 cm.
WAIST = []


def waist_top():
    """The top of the trousers / shorts / skirt (model units): the highest of the bottom garments' vertices at the front."""
    if not WAIST:
        ys = []
        for g in GARMENTS:
            o = lod_of(g, 1)
            names = [s_.material.name.lower() for s_ in o.material_slots if s_.material]
            if not any(any(w in nm_ for w in BOTTOM_WORDS) for nm_ in names):
                continue
            for v in o.data.vertices:
                p = Vector(to_game(o.matrix_world @ v.co)) * S
                if abs(p.x) < 0.12:
                    ys.append(p.y)
        WAIST.append(float(np.percentile(ys, 99.5)) if ys else 1e9)
        log(f"layers: the trousers' top at {WAIST[0] / S:.3f} m")
    return WAIST[0]


def layer_push(mname):
    nl = mname.lower()
    for sub, by in (GAME.get("inset") or {}).items():
        if sub.lower() in nl:
            return lambda co, by=float(by): by
    for sub, by in (GAME.get("tuck") or {}).items():
        if sub.lower() in nl:
            top = waist_top()
            return lambda co, by=float(by), top=top: by * float(smooth(top + 0.005 * S, top - 0.015 * S, co.y))
    return None


# COVERED LAYERS (2026-12-08, agent mh6c): game.json "under": {"<part of the inner garment's material name>": ["<part of an outer
# one's>", ...]}. The build fits a garment worn under another (Dominic's T-shirt under his jacket) to the body, not to the
# outer garment: the two lie in the same place, and in the game the inner one came through the outer everywhere - its colour
# in patches, a speckle where the two surfaces fought for the pixel, a dark rim round the jacket's outline. "inset" pushing
# it in helped only where the build left it close. Now the inner garment's triangles that the outer one covers are left out:
# a vertex is covered when a ray along its normal meets the outer garment between 4 cm inside and 6 cm outside it (in model
# metres); a triangle goes when all three of its vertices are covered (so the inner garment stays where it shows - a collar
# in a V-neck, a hem below a jacket - and its edge stays one row under the outer). Fewer triangles too.
COVER_IN, COVER_OUT = 0.04, 0.06


def under_of(mname):
    """The material-name parts of the garments that cover this one (game.json "under"), or []."""
    nl = mname.lower()
    for sub, outs in (GAME.get("under") or {}).items():
        if sub.lower() in nl:
            return [o.lower() for o in ([outs] if isinstance(outs, str) else outs)]
    return []


def cover_tree(objs, words):
    """A BVH (blender metres, world) of the polygons of `objs` whose material name has one of `words`."""
    from mathutils.bvhtree import BVHTree
    vs, ps = [], []
    for o in objs:
        ev = o.evaluated_get(dg); me = ev.to_mesh(); mw = o.matrix_world
        base = len(vs)
        vs += [mw @ v.co for v in me.vertices]
        for p in me.polygons:
            ms = o.material_slots[p.material_index].material if p.material_index < len(o.material_slots) else None
            if ms is not None and any(w in ms.name.lower() for w in words):
                ps.append([base + i for i in p.vertices])
        ev.to_mesh_clear()
    return BVHTree.FromPolygons(vs, ps) if ps else None


def covered_verts(me, mw, tree, cover_out=COVER_OUT):
    """Per vertex of `me`: is the outer garment (tree) on its normal's line, within COVER_IN inside .. cover_out outside."""
    nm = mw.to_3x3().inverted().transposed()
    out = []
    for v in me.vertices:
        p = mw @ v.co
        n = (nm @ v.normal).normalized()
        hit = tree.ray_cast(p - n * COVER_IN, n, COVER_IN + cover_out)
        out.append(hit[0] is not None)
    return out


def write_qchar(fname, parts):
    out_v, out_i, vmap = [], [], {}
    for pi_, part in enumerate(parts):
        obj = part.obj
        dec = None
        tris0 = sum(len(p.vertices) - 2 for p in obj.data.polygons)
        if part.max_tris and tris0 > part.max_tris:      # (a garment without levels of its own, or too fine for this level: collapsed)
            dec = obj.modifiers.new("vibe_lod", "DECIMATE"); dec.decimate_type = "COLLAPSE"; dec.ratio = part.max_tris / tris0
            bpy.context.view_layer.update()
        ev = obj.evaluated_get(dg)
        me = ev.to_mesh()
        bm = bmesh.new(); bm.from_mesh(me)
        bmesh.ops.triangulate(bm, faces=bm.faces[:])
        bm.to_mesh(me); bm.free()
        mw = obj.matrix_world
        nm = mw.to_3x3().inverted().transposed()
        uvl = (me.uv_layers[part.uv_name] if part.uv_name and part.uv_name in me.uv_layers else me.uv_layers.active)
        uvl = uvl.data if uvl else None
        if callable(part.rigid):              # (weights by where the vertex is: a beard - the jaw below the mouth)
            vw = [quant(part.rigid(Vector(to_game(mw @ v.co)) * S)) for v in me.vertices]
        elif part.rigid is not None:
            vw = [quant([(1.0, part.rigid)]) for _ in me.vertices]
        else:
            vw = [quant(w) for w in vert_weights(obj, me)]
        cn = me.corner_normals if hasattr(me, "corner_normals") and len(me.corner_normals) else None
        kept = 0
        roles = {}
        pushes = {}
        unders = {}                 # material slot -> per vertex covered by an outer garment (COVERED LAYERS), or None
        trees = {}
        dropped = 0
        for poly in me.polygons:
            mi = poly.material_index
            if mi not in roles:
                roles[mi] = part.role_of_slot(mi)
                mname = obj.material_slots[mi].material.name.split(".")[0] if mi < len(obj.material_slots) and obj.material_slots[mi].material else ""
                pushes[mi] = layer_push(mname) if part.rigid is None else None
                words = tuple(under_of(mname)) if part.rigid is None and part.others else ()
                unders[mi] = None
                if words:
                    if words not in trees:
                        t = cover_tree(part.others, words)
                        co_ = next((float(v_) for k_, v_ in (GAME.get("under_out") or {}).items() if k_.lower() in mname.lower()), COVER_OUT)
                        trees[words] = covered_verts(me, mw, t, co_) if t is not None else None
                    unders[mi] = trees[words]
            role = roles[mi]
            if role is None:
                continue
            if unders[mi] is not None and all(unders[mi][v] for v in poly.vertices):
                dropped += 1
                continue
            kept += 1
            ut = math.floor(sum(uvl[li].uv[0] for li in poly.loop_indices) / poly.loop_total) if uvl is not None else 0
            for li, v in zip(poly.loop_indices, poly.vertices):
                co = Vector(to_game(mw @ me.vertices[v].co)) * S
                if pushes[mi] is not None:      # (an inner layer pushed in along the vertex's own normal: no crack at split normals)
                    d = pushes[mi](co)
                    if d > 0.0:
                        co = co - Vector(to_game((nm @ me.vertices[v].normal).normalized())) * (d * S)
                n = cn[li].vector if cn is not None else me.loops[li].normal
                n = Vector(to_game((nm @ n).normalized()))
                co, n = to_rest(co, n, vw[v][0], vw[v][1])
                uv = place(role, uvl[li].uv if uvl is not None else (0.5, 0.5), ut)
                # (cards: one vertex per corner of the card whatever its split normals say - the shader lights them with the head
                #  shell's normal, cube_skin.vert; the split doubled the hair's vertices)
                key = (pi_, v, round(uv[0], 5), round(uv[1], 5)) if part.rigid is not None else (pi_, v, round(uv[0], 5), round(uv[1], 5), round(n.x, 3), round(n.y, 3), round(n.z, 3))
                idx = vmap.get(key)
                if idx is None:
                    idx = len(out_v); vmap[key] = idx
                    out_v.append((tuple(co), tuple(n), uv, vw[v][0], vw[v][1]))
                out_i.append(idx)
        ev.to_mesh_clear()
        log(f"  {fname}: {obj.name} tris {kept}" + (f" ({dropped} covered by an outer garment left out)" if dropped else ""))
        if dec is not None:
            obj.modifiers.remove(dec)
    with open(os.path.join(OUT, fname), "wb") as f:
        table = []
        for i, (n, p, h, t) in enumerate(CANON):
            table.append((n, p, ROW_G[i]))
        for k in range(NPAD):
            table.append((f"_row{len(CANON) + k}", -1, Vector()))
        for row, name, kind, a, b, t in extras_out:
            table.append((name, a, ROW_G[row]))
        f.write(b"QCH1")
        f.write(struct.pack("<III", len(table), len(out_v), len(out_i)))
        for name, parent, head in table:
            f.write(struct.pack("<32s", name.encode("ascii")[:31]))
            f.write(struct.pack("<i", parent))
            f.write(struct.pack("<3f", *head))
            f.write(struct.pack("<3f", *head))
        for co, n, uv, b, w in out_v:
            f.write(struct.pack("<3f3f2f4B4B", *co, *n, *uv, *b, *w))
        f.write(struct.pack(f"<{len(out_i)}I", *out_i))
    log(f"{fname}: {len(out_v)} vertices, {len(out_i) // 3} triangles")
    return len(out_v), len(out_i) // 3


def garment_roles(obj):
    def f(si):
        m = obj.material_slots[si].material.name if si < len(obj.material_slots) and obj.material_slots[si].material else ""
        if not m:
            return None
        kind, key = garment_tile(m.split(".")[0], obj, si)
        return None if kind == "hide" else (kind, key)
    return f


def lod_of(d, want):
    """The garment's level nearest below `want` (some Fab items have fewer levels)."""
    for l in range(want, -1, -1):
        if l in d:
            return d[l]
    return d[min(d)] if d else None


# face FBX sections = DNA mesh order (stage-0 facts): LOD1 (DNA 3): head teeth eyeL eyeR eyeshell lashes eyeEdge; LOD2/3: head teeth eyeL eyeR
def face_role(r, si):
    x = r[si] if si < len(r) else None
    return None if isinstance(x, tuple) and x[1] is None else x      # (a part whose picture is missing: left out)


E, T, L = ("eyes", EYES_KEY), ("teeth", TEETH_KEY), ("lash", LASH_KEY)
FACE_ROLES = {0: ["head", T, None, E, E, None, L, None, None], 1: ["head", T, E, E, None, L, None],
              2: ["head", T, E, E], 3: ["head", T, E, E]}
# ------------------------------------------------------------------ THE OUTFIT RULE (2026-12-08, the owner): nobody is ever
# bare below the waist, and no woman bare above it. A garment for the lower body (trousers, jeans, shorts, a skirt, briefs,
# a one-piece outfit that has legs) must be among the person's garments - else the cook stops here, loudly, and writes no
# files. A long-sleeved swimsuit whose kit item has no briefs (the parametric swimsuit's top) does NOT count: it needs shorts.
LOWER_WORDS = BOTTOM_WORDS + ("jumpsuit", "overall", "dress", "everyday_casual")      # (everyday_casual: one mesh, shirt and trousers)
UPPER_WORDS = ("shirt", "top", "tee", "hoodie", "sweater", "blouse", "jacket", "swim", "mdf322", "mdf379", "mdf492", "crop", "bra",
               "bikini", "dress", "everyday_casual", "valvet", "jumpsuit", "overall")
WORN = sorted({(s.material.name.split(".")[0] if s.material else "") for g in GARMENTS for o in g.values() for s in o.material_slots} - {""})
WORN = [m for m in WORN if garment_kind(re.sub(r"_[0-9]+$", "", m), MATS.get(m) or MATS.get(re.sub(r"_[0-9]+$", "", m))) not in ("hide", "shoes")]
has_lower = any(any(w in m.lower() for w in LOWER_WORDS) for m in WORN) or any(v == "bottom" for v in GAME.get("garments", {}).values())
has_upper = any(any(w in m.lower() for w in UPPER_WORDS) for m in WORN) or any(v == "top" for v in GAME.get("garments", {}).values())
log(f"outfit: {WORN} - lower body {'covered' if has_lower else 'BARE'}, upper body {'covered' if has_upper else 'bare'}")
if not has_lower or (SEX == "f" and not has_upper):
    msg = (f"OUTFIT RULE: {WHO} has no garment for the " + ("lower body" if not has_lower else "upper body") +
           f" ({WORN}). Add trousers / shorts / a skirt (cast.json wardrobe) and export again, or name the garment in "
           f"game.json \"garments\": {{\"<part of its material name>\": \"bottom\"}} if it is one.")
    print("[mh] ERROR", msg)
    sys.stderr.write(msg + "\n")
    sys.exit(3)
if "--check-outfit" in FLAGS:      # (only the outfit rule: tools/character/make_mh_people.py -- <raw> <who> --check-outfit)
    sys.exit(0)

counts = {}
# game level: (body, face, garment, hair cards, brows) - the hair one level finer than stage 1 (cards LOD1: more layers)
for game_lod, (bl, fl, ol, hl, brl) in enumerate([(1, 1, 1, 1, 1), (2, 2, 2, 3, 4), (3, 3, 3, None, None)]):
    sfx = f"_lod{game_lod}"
    level = [lod_of(g, ol) for g in GARMENTS]
    parts = [Part(BODY[bl], lambda si: "body", others=[x for x in level if x is not None] if MADE else None)]
    for o in level:
        if o is not None:
            parts.append(Part(o, garment_roles(o), max_tris=(6000, 1500, 400)[game_lod], others=[x for x in level if x is not None and x is not o]))
    counts[f"body{sfx}"] = write_qchar(f"mh_{WHO}_body{sfx}.qchar", parts)
    roles = FACE_ROLES[fl]
    head_parts = [Part(FACE[fl], lambda si, r=roles: face_role(r, si))]
    if brl is not None and brl in BROWS and BROW_KEY:
        head_parts.append(Part(BROWS[brl], lambda si: ("brow", BROW_KEY), rigid=CI["Head"], uv_name="LightMapUV"))
    counts[f"head{sfx}"] = write_qchar(f"mh_{WHO}_head{sfx}.qchar", head_parts)
    if hl is not None and hl in HAIR and HAIR_KEY:
        # (the hair file's triangles - scalp hair, beard, moustache together - at most 20 k at level 0, 6 k at level 1: the
        #  part with the most triangles one level coarser until it fits; a groom with dense cards - cornrows: 38 k at LOD1;
        #  a curly fade with a beard and a moustache: 37 k)
        cap = 20000 if game_lod == 0 else 6000
        if HAIR_GROUPS > 1:         # (a groom in several groups, mh7: 15 % more, so the groups together stay at the card level
            cap *= 1.15             #  one alone had - the long straight hair 22.1 k / 6.7 k, the updo with its fringe 18.0 k / 6.4 k)
        tris = lambda o: sum(len(p.vertices) - 2 for p in o.data.polygons)
        lv = {None: hl}
        lv.update({nm: hl for nm, d in FACIAL if nm in FACIAL_KEYS})
        src = {None: HAIR}
        src.update({nm: d for nm, d in FACIAL})
        def part_obj(nm):
            return src[nm].get(lv[nm]) if nm is None else lod_of(src[nm], lv[nm])
        # (the scalp hair's share 60 % when there is facial hair, the beard and the moustache the rest between them)
        for group, budget in (([None], cap * (0.6 if len(lv) > 1 else 1.0)), ([nm for nm in lv if nm is not None], cap * 0.4)):
            while group and sum(tris(part_obj(nm)) for nm in group if part_obj(nm) is not None) > budget:
                can = [nm for nm in group if lv[nm] + 1 in src[nm]]
                if not can:
                    break
                big = max(can, key=lambda nm: tris(part_obj(nm)) if part_obj(nm) is not None else 0)
                lv[big] += 1
        hparts = [Part(HAIR[lv[None]], lambda si: ("hair", HAIR_KEY), rigid=CI["Head"], uv_name="UVmap_0")]
        for nm, d in FACIAL:
            o = part_obj(nm) if nm in lv else None
            if o is not None and nm in FACIAL_KEYS:
                hparts.append(Part(o, lambda si, k=FACIAL_KEYS[nm]: ("hair", k), rigid=beard_weights, uv_name="UVmap_0"))
        log(f"  hair level {game_lod}: card levels {dict((k or 'hair', v) for k, v in lv.items())}")
        counts[f"hair{sfx}"] = write_qchar(f"mh_{WHO}_hair{sfx}.qchar", hparts)
    elif HELMET is not None:
        counts[f"hair{sfx}"] = write_qchar(f"mh_{WHO}_hair{sfx}.qchar", [Part(HELMET, lambda si: ("helmet", None), rigid=CI["Head"])])
log(f"weights: {STATS['over4']} of {STATS['verts']} vertices had more than 4 influences; weight left out: mean "
    f"{STATS['lost'] / max(STATS['over4'], 1) * 100:.1f} %, max {STATS['lost_max'] * 100:.1f} % (renormalised)")

# ------------------------------------------------------------------ the face shapes of the heads just written (stage 4: mh_face_shapes.py)
if "--no-face" not in FLAGS:
    sys.path.insert(0, HERE)
    import mh_face_shapes
    mh_face_shapes.cook(RAW, WHO, OUT)

# ------------------------------------------------------------------ girth: the trunk's width at the waist against an average man's
ys = bind[CI["Spine"]].y
pts = []
for o in [BODY[3]] + [lod_of(g, 3) for g in GARMENTS]:      # (the body under the clothes is cut away: the garments too)
    if o is None:
        continue
    ev = o.evaluated_get(dg); me = ev.to_mesh(); mw = o.matrix_world
    pts += [Vector(to_game(mw @ v.co)) * S for v in me.vertices]
    ev.to_mesh_clear()
zs = [p.z for p in pts if abs(p.y - ys) < 0.05 and abs(p.x) < 0.10]      # (the trunk front to back at the waist: the arms hang beside it)
depth = (max(zs) - min(zs)) if len(zs) > 3 else 0.22
GIRTH = min(max((0.97 if SEX == "m" else 0.92) * depth / 0.28, 0.82), 1.3)      # (stage 1 measured by hand: the man 0.97, the woman 0.92 at about 0.28)
log(f"girth {GIRTH:.3f} (the waist front to back {depth:.3f} model m)")

# ------------------------------------------------------------------ the joint map and who it is
with open(os.path.join(OUT, f"mh_{WHO}.rig"), "w") as f:
    f.write("mhrig 1\n")
    # (game.json "eye_m": the height the game draws the person at, when the build came out shorter than the cast asked - the
    #  creator's body constraints are loose: Grace asked 1.67 m and came out with her eyes at 1.46; the whole person is
    #  scaled, nothing else changes)
    eye_game = float(GAME.get("eye_m", eye_h))
    if abs(eye_game - eye_h) > 1e-4:
        log(f"drawn with the eyes at {eye_game:.3f} m (made at {eye_h:.3f}: game.json eye_m)")
    f.write(f"eye_m {eye_game:.4f}\n")
    f.write(f"sex {SEX}\n")
    f.write(f"places {PLACES}\n")
    f.write(f"hair {HAIR_RGB[0]:.4f} {HAIR_RGB[1]:.4f} {HAIR_RGB[2]:.4f}\n")
    f.write(f"girth {GIRTH:.3f}\n")
    for slot in ("top", "bottom", "third"):        # (the tinted garments' colours: one is picked per person, people_look)
        if slot in TINTS:
            f.write(f"tint {slot} " + " ".join(f"{x:.3f}" for c in PALETTES[TINTS[slot]] for x in c) + f"   # {TINTS[slot]}\n")
    for i, q in enumerate(Q):
        f.write(f"turn {i} {q.x:.6f} {q.y:.6f} {q.z:.6f} {q.w:.6f}\n")
    for row, name, kind, a, b, t in extras_out:
        f.write(f"extra {row} {kind} {a} {b} {t:.4f} {name}\n")

# ------------------------------------------------------------------ the cast and the atlases
cast = json.load(open(CAST_PATH)) if os.path.exists(CAST_PATH) else []
if WHO not in cast:
    cast.append(WHO)
    json.dump(cast, open(CAST_PATH, "w"), indent=1)
log(f"identity {cast.index(WHO)} of {len(cast)}; hair {HAIR_RGB}; sex {SEX}; places {PLACES}")
with open(os.path.join(OUT, f"mh_{WHO}_cook.log"), "w") as f:
    f.write("\n".join(LOG) + "\n")
if "--no-pack" not in FLAGS:
    pack()
log("done", WHO, "->", OUT)
