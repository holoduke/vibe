"""MetaHuman people for Vibe (stage 1, the cast of stage 3): one exported MetaHuman -> the game's character files.

    blender -b --python tools/character/make_mh_people.py -- <raw dir> <who> [<out dir>]
      raw dir  C:/Users/gillis/dev/mh_raw/<name>   (the export: fbx/build/<name>/<name>/..., dcc/<name>/Maps/..., materials.json,
               and game.json - who the person is in the game, below)
      who      the game's name for the identity (assets/people_mh/mh_<who>_*)
      out dir  default assets/people_mh (GIT-IGNORED: MetaHuman files never enter the repo - the EULA; a release ships
               the folder when it is there, tools/release/stage.sh)
    blender -b --python tools/character/make_mh_people.py -- --pack <raw root> [<out dir>]
      only the atlases and the cast list again, from the tiles every cook left in <raw root>/_tiles

<raw dir>/game.json (optional; written by hand or by the UE-side cast script, never in the repo):
    {"sex": "m"|"f", "places": "beach,civil" (engine/mh_people.h Place: beach, beachstaff, civil, office, tech),
     "hair": {"melanin": 0..1, "redness": 0..1, "grey": 0..1},
     "garments": {"<part of a material's name>": "top"|"bottom"|"third"|"own"|"shoes"|"hide", ...}}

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
TILES = os.path.join(RAW_ROOT, "_tiles")          # (outside the repo, outside the release: the atlases' pieces)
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
GAME = json.load(open(f"{RAW}/game.json")) if os.path.exists(f"{RAW}/game.json") else {}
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
hair_files = sorted(glob.glob(f"{B}/Grooms/Hair_*_CardsMesh_Group0_LOD*.fbx"))
HAIR = {}
HAIR_NAME = None
for p in hair_files:
    HAIR[int(p[-5])] = imp_mesh(p)
    HAIR_NAME = os.path.basename(p).split("_CardsMesh")[0]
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
def tex_file(asset_path):
    if not asset_path:
        return None
    rel = asset_path.replace("/Game/MHBuild/", "build/").replace("/MetaHumanCharacter/Optional/", "optional/").replace("/Game/", "game/").lstrip("/")
    for ext in (".png", ".tga"):
        if os.path.exists(f"{FBXROOT}/{rel}{ext}"):
            return f"{FBXROOT}/{rel}{ext}"
    return None


def find_tex(texs, words, avoid=()):
    for k, v in texs.items():
        kl = k.lower()
        if any(w in kl for w in words) and not any(a in kl for a in avoid):
            f = tex_file(v)
            if f and "placeholder" not in f.lower() and "t_flat_" not in f.lower():
                return f
    return None


SHOE_WORDS = ("shoe", "sneaker", "boot", "flip", "loafer", "flat", "oxford", "hightop", "sandal", "heel", "footwear")
BOTTOM_WORDS = ("short", "pant", "jean", "trouser", "skirt", "legging", "bottom", "thong", "brief", "sweatpant",
                "mdf503")      # (the parametric kits name their items by number: 503 the carpenter trousers)


def garment_kind(mat_name, s):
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
    if find_tex(texs, ("basecolor", "base color", "albedo", "diffuse", "_d", "colour", "color"), ("detail", "mask", "print", "macro", "pill", "distort")):
        return "own"
    return "bottom" if any(w in nl for w in BOTTOM_WORDS) else "top"


GKIND = {}                                     # material name -> (kind, tile key)
GREY = {}                                      # tile key -> the tinted kind a grey "own" picture became


def garment_tile(mat_name):
    if mat_name in GKIND:
        return GKIND[mat_name]
    s = MATS.get(mat_name) or MATS.get(re.sub(r"_[0-9]+$", "", mat_name))      # (Blender numbers a name it has seen: _2, _3 ...)
    kind = garment_kind(mat_name, s)
    if kind == "hide":
        GKIND[mat_name] = ("hide", None); return GKIND[mat_name]
    texs = (s or {}).get("textures", {})
    size = 512 if kind == "shoes" else 1024          # (shoes: small on the screen; the wardrobe atlas holds 64 garment tiles of 1024)
    col = find_tex(texs, ("basecolor", "base color", "albedo", "diffuse", "colour", "color"), ("detail", "mask", "print", "macro", "pill", "distort")) if kind in ("own", "shoes") else None
    ao = find_tex(texs, ("ao", "occlusion"), ("pill",))
    nrm = find_tex(texs, ("normal",), ("detail", "pill", "micro"))
    if any(k.lower() == "tiling" and float(v) > 1.01 for k, v in ((s or {}).get("scalars") or {}).items()):
        col = ao = nrm = None                  # (tiling cloth pictures: not the garment's own layout)
    if s is None and "DG_" in mat_name:        # (stage 1's raw exports have no materials.json: the default garment's own files)
        shape = mat_name.split("DG_")[1].split("_")[0]
        key = "Shirt" if "Shirt" in mat_name else "Short"
        tex = f"{COMMON}/Optional/Clothing/DefaultGarment/ClothAssets/{shape}/Textures/DG_{shape}_{key}"
        ao = tex + "_AO.png" if os.path.exists(tex + "_AO.png") else None
        nrm = tex + "_Normal.png" if os.path.exists(tex + "_Normal.png") else None
    key = "g_" + (os.path.basename(col or ao or nrm).rsplit(".", 1)[0] if (col or ao or nrm) else re.sub(r"_[0-9]+$", "", mat_name))      # (no picture: one tile for all its levels' materials)
    if key not in WARD:
        c = np.zeros((size, size, 4), np.float32); c[..., 3] = 1.0
        a = load_px(ao, (size, size))[..., 0:1] if ao else np.ones((size, size, 1), np.float32)
        if col:
            px = load_px(col, (size, size))[..., 0:3]
            lin = np.power(np.clip(px, 0.0, 1.0), 2.2)
            sat = float(np.mean(lin.max(-1) - lin.min(-1)) / max(float(np.mean(lin.max(-1))), 1e-4))
            if kind == "own" and sat < 0.12:     # (a grey picture: the garment is coloured by its material - the person's colour here)
                kind = "bottom" if any(w in mat_name.lower() for w in BOTTOM_WORDS) else "top"
                lum = lin.mean(-1, keepdims=True) * a
                c[..., 0:3] = srgb(0.5 * lum / max(float(lum.mean()), 1e-4))
                GREY[key] = kind
            else:
                c[..., 0:3] = px * (0.4 + 0.6 * a) ** (1 / 2.2)      # (sRGB colour, darkened in the folds)
        elif kind in ("own", "shoes"):         # (no picture: its colour parameter, over its occlusion)
            vecs = (s or {}).get("vectors") or {}
            v = vecs.get("diffuse_color_1") or next((vv for kk, vv in vecs.items() if "color" in kk.lower() and max(vv[:3]) > 0.01), [0.08, 0.08, 0.08, 1])      # (the primary colour of the garment kits)
            c[..., 0:3] = srgb(np.array(v[:3], np.float32) * a)
        else:
            c[..., 0:3] = srgb(0.5 * a)        # (tinted by the person's colour: its occlusion, normalised to a mean of 0.5)
        rough = 0.55 if kind == "shoes" else 0.85
        for kk, vv in ((s or {}).get("scalars") or {}).items():
            if kk.lower() in ("roughness", "rough", "roughness_value"):
                rough = float(vv)
        n = flat_n(size, size, rough)
        if nrm:
            n[..., 0:2] = normal_rg(load_px(nrm, (size, size)))
        ward(key, c, n)
    kind = GREY.get(key, kind)
    GKIND[mat_name] = (kind, key)
    log(f"garment material {mat_name}: {kind}, tile {key}")
    return GKIND[mat_name]


# ================================================================== the uv each part writes
def skin_uv(tile, uv):
    u = min(max(uv[0], 0.0005), 0.9995)
    v = min(max(uv[1], 0.0005), 0.9995)
    return (0.5 * u + (0.0 if tile == "head" else 0.5)) + 4.0 * (16 + PART[tile]), 1.0 - v


def ward_uv(part, key, uv):
    x, y, w, h = WARD[key] if key else (0, 0, 64, 64)
    u = min(max(uv[0], 0.0005), 0.9995)
    v = min(max(uv[1], 0.0005), 0.9995)
    return (x + u * w) / WAT + 4.0 * (16 + PART[part]), (y + (1.0 - v) * h) / WAT


def place(role, uv):
    """role: (part, wardrobe key) or a skin tile name."""
    if role in ("head", "body"):
        return skin_uv(role, uv)
    return ward_uv(role[0], role[1], uv)


# ================================================================== meshes
class Part:
    def __init__(self, obj, role_of_slot, rigid=None, uv_name=None, max_tris=0):
        self.obj, self.role_of_slot, self.rigid, self.uv_name, self.max_tris = obj, role_of_slot, rigid, uv_name, max_tris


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
        for poly in me.polygons:
            mi = poly.material_index
            if mi not in roles:
                roles[mi] = part.role_of_slot(mi)
            role = roles[mi]
            if role is None:
                continue
            kept += 1
            for li, v in zip(poly.loop_indices, poly.vertices):
                co = Vector(to_game(mw @ me.vertices[v].co)) * S
                n = cn[li].vector if cn is not None else me.loops[li].normal
                n = Vector(to_game((nm @ n).normalized()))
                co, n = to_rest(co, n, vw[v][0], vw[v][1])
                uv = place(role, uvl[li].uv if uvl is not None else (0.5, 0.5))
                # (cards: one vertex per corner of the card whatever its split normals say - the shader lights them with the head
                #  shell's normal, cube_skin.vert; the split doubled the hair's vertices)
                key = (pi_, v, round(uv[0], 5), round(uv[1], 5)) if part.rigid is not None else (pi_, v, round(uv[0], 5), round(uv[1], 5), round(n.x, 3), round(n.y, 3), round(n.z, 3))
                idx = vmap.get(key)
                if idx is None:
                    idx = len(out_v); vmap[key] = idx
                    out_v.append((tuple(co), tuple(n), uv, vw[v][0], vw[v][1]))
                out_i.append(idx)
        ev.to_mesh_clear()
        log(f"  {fname}: {obj.name} tris {kept}")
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
        kind, key = garment_tile(m.split(".")[0])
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
    parts = [Part(BODY[bl], lambda si: "body")]
    for g in GARMENTS:
        o = lod_of(g, ol)
        if o is not None:
            parts.append(Part(o, garment_roles(o), max_tris=(6000, 1500, 400)[game_lod]))
    counts[f"body{sfx}"] = write_qchar(f"mh_{WHO}_body{sfx}.qchar", parts)
    roles = FACE_ROLES[fl]
    head_parts = [Part(FACE[fl], lambda si, r=roles: face_role(r, si))]
    if brl is not None and brl in BROWS and BROW_KEY:
        head_parts.append(Part(BROWS[brl], lambda si: ("brow", BROW_KEY), rigid=CI["Head"], uv_name="LightMapUV"))
    counts[f"head{sfx}"] = write_qchar(f"mh_{WHO}_head{sfx}.qchar", head_parts)
    if hl is not None and hl in HAIR and HAIR_KEY:
        cap = 20000 if game_lod == 0 else 6000           # (a groom with dense cards - cornrows: 38 k at LOD1 - one level coarser)
        while hl + 1 in HAIR and sum(len(p.vertices) - 2 for p in HAIR[hl].data.polygons) > cap:
            hl += 1
        hparts = [Part(HAIR[hl], lambda si: ("hair", HAIR_KEY), rigid=CI["Head"], uv_name="UVmap_0")]
        for nm, d in FACIAL:
            o = lod_of(d, hl)
            if o is not None and nm in FACIAL_KEYS:
                hparts.append(Part(o, lambda si, k=FACIAL_KEYS[nm]: ("hair", k), rigid=beard_weights, uv_name="UVmap_0"))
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
    f.write(f"eye_m {eye_h:.4f}\n")
    f.write(f"sex {SEX}\n")
    f.write(f"places {PLACES}\n")
    f.write(f"hair {HAIR_RGB[0]:.4f} {HAIR_RGB[1]:.4f} {HAIR_RGB[2]:.4f}\n")
    f.write(f"girth {GIRTH:.3f}\n")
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
