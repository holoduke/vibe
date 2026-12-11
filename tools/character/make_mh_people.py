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
    --paint-mask=<file.npy>   the head picture's hair paint as a 1024 x 1024 map (THE PAINT RULE: 1 painted, 2 painted outside
                    the zones hair grows in, +4 a zone) - for a sheet of the cast's heads
    --game=<file>   that file instead of <raw dir>/game.json (the same person in another outfit: cook it under another <who>)
    --outfit=<name> ANOTHER OUTFIT OF THE SAME IDENTITY (2026-12-09, agent cloth2; with --game=<the outfit's file>): only the body
                    files are written - mh_<who>_body_<name>_lod{0,1,2}.qchar - and the outfit is entered in mh_<who>.outfits
                    ("outfit <name> <weight>" + its "tint" lines; "own <weight>": the identity's first outfit). The head, the
                    hair, the rig, the skin tile and the cast list are not touched. game.json "weight" / "own_weight": how
                    often it is worn (engine/mh_people.h pick_outfit).
    --body-only     only the body files of the first outfit (and its .sway): a cook change that touches bodies alone
                    (tools/character/recook_bodies.sh; 2026-12-10, agent clip)
    --no-clip-fix   SKIN UNDER CLOTHES off (the cook as before it, to compare); --no-clip-check: THE CLIP RULE off

<raw dir>/game.json (optional; written by hand or by the UE-side cast script, never in the repo):
    {"sex": "m"|"f", "places": "beach,civil" (engine/mh_people.h Place: beach, beachstaff, civil, office, tech),
     "hair": {"melanin": 0..1, "redness": 0..1, "grey": 0..1},
     "garments": {"<part of a material's name>": "top"|"bottom"|"third"|"own"|"shoes"|"hide", ...},
     "eye_m": <m> (optional: draw the person with the eyes this high - when the build came out shorter than asked),
     "inset" / "tuck": {"<part of a material's name>": <m>} (optional: push an inner garment in - LAYERS),
     "under": {"<part of the inner garment's material name>": ["<part of an outer one's>", ...]} (optional: leave out the
              inner garment's triangles the outer one covers - COVERED LAYERS; "mi_body": the skin itself, MADE GARMENTS),
     "under_out": {"<part of the inner material's name>": <m>} (optional: how far outside the outer garment may lie, default 0.06),
     "made": [{"blend": "<garment>_<name>.blend", "tile": "<path>/<garment>[.<print>]" (its _c.png / _n.png), "kind": "own"|"top"|
               "bottom"|"third", "palette": "<a PALETTES name>", "size": 1024|512 (the tile's side in the atlas)}, ...] (optional: garments of our own - tools/character/garments/sew.py -
               worn instead of the build's; the body is then the WHOLE one from body.dna - MADE GARMENTS),
     "keep": ["<part of a material's name>", ...] (with "made": the build's garments still worn - the shoes),
     "skin_of": "<who>" (optional: this identity is that person in another outfit - it has no tile of its own in the skin
               atlas, cast.txt gives it the other's: a soldier off duty and in uniform),
     "palette": {"top"|"bottom"|"third": "<a PALETTES name>"} (optional: the colours a tinted garment comes in, instead of
               the garment's usual ones - an off-duty soldier's T-shirt in olive, tan, grey),
     "paint": {"<part of a material's name>": "camo"} (optional: that garment in woodland camouflage over its own folds),
     "uniform": true (optional: the soldier's vest and helmet on this body - mh_kit.py; the hair under the helmet left out),
     "dogtags": true (optional: a chain with two tags round the neck - mh_kit.py),
     "hardhat": true / "cap": true (optional: a worker's hard hat / a police officer's peaked cap on the head - mh_kit.py; with
               --outfit the hair under it is left out of mh_<who>_hair_<outfit>_lod*.qchar and the .outfits line says "hat 1"),
     "epaulettes": true (optional: a pilot's shoulder boards with three bars on the top garment - mh_kit.py),
     "belt": true (optional, with --outfit: the .outfits line says "belt 1" - the game draws a web belt round the waist on
               whatever is worn there: people.glsl, look row 3 a -4; 2026-12-11, agent uniform),
     "stubble": <0..1> (optional: how much of the jaw's skin a painted stubble covers, default 0.55; under 0.4 a light, even one),
     "scalp": <0..1> / "brow_paint": <0..1> (optional: how much of the skin under the hair cards / the brow cards is painted
               in the hair's colour, default 0.85 / 0.5; 0: not - THE SCALP UNDER THE HAIR),
     "tail": {"y": <m>, "z": <m>, "k": <times>, "lean": <m per m>} (optional: a pony tail made longer - the cards behind y
               and below z, the export's own metres, z up and +y the back, hang k times as far below z and lean back)}
    --pack --prune  also drops the wardrobe tiles nobody of the cast uses any more (every identity must have been cooked
                    since 2026-12-08: <tiles>/used_<who>.json)

Writes (docs/ARCHITECTURE.md "MetaHuman people"):
  mh_<who>_body_lod{0,1,2}.qchar   the body's skin + every garment (one draw), on the canonical skeleton + MetaHuman joints
  mh_<who>_head_lod{0,1,2}.qchar   head, teeth, eyes, lashes, brows
  mh_<who>_hair_lod{0,1,2}.qchar   hair cards (rigid on the head), the far helmet
  mh_<who>_body[_<outfit>].sway    the spring-bone chains of the outfit's loose cloth, mh_<who>_hair.sway the long hair's (SWAY, below;
                                   only for who has any; --no-sway: none, everything rigid; game.json "sway" / "hair_sway")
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
WAT = 8192                                         # the wardrobe atlas' width (colour; its normal atlas is half that) - and the unit of a file's wardrobe u AND v
# THE WARDROBE'S SECOND PAGE (2026-12-09, agent cast2): the atlas grows DOWNWARD past its first 8192 square, up to WAT_H rows, in
# steps of 1024 as tiles need them. A file's v stays in units of WAT (y / 8192: 1.0 at the first square's foot, more below it);
# shaders/people.glsl scales v by width / height - so nobody's files are cooked again when the atlas grows.
WAT_H = 12288
REG_PATH = os.path.join(TILES, "wardrobe.json")
CAST_PATH = os.path.join(TILES, "cast.json")
SKIN_OF_PATH = os.path.join(TILES, "skin_of.json")


def reg_load():
    return json.load(open(REG_PATH)) if os.path.exists(REG_PATH) else {"size": WAT, "cells": {}}


def reg_place(reg, key, w, h):
    """The tile's place (x, y, w, h) in the wardrobe atlas: kept if it has one, else the first free one (aligned to its size)."""
    if key in reg["cells"]:
        return tuple(reg["cells"][key])
    used = [tuple(v) for v in reg["cells"].values()]
    for y in range(0, WAT_H - h + 1, h):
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
    cast = json.load(open(CAST_PATH)) if os.path.exists(CAST_PATH) else []
    cast = [w for w in cast if os.path.exists(os.path.join(OUT, f"mh_{w}.rig"))]
    if "--prune" in FLAGS:      # (the tiles of people who left the cast: a place is free again when nobody's files point at it)
        used, known = set(), True
        for w in cast:
            up = os.path.join(TILES, f"used_{w}.json")
            if not os.path.exists(up):
                log(f"pack: no used_{w}.json - nothing pruned"); known = False; break
            used.update(json.load(open(up)))
            for up2 in glob.glob(os.path.join(TILES, f"used_{w}@*.json")):      # (its further outfits' tiles: --outfit)
                used.update(json.load(open(up2)))
        if known:
            gone = [k for k in reg["cells"] if k not in used]
            for k in gone:
                del reg["cells"][k]
            json.dump(reg, open(REG_PATH, "w"), indent=1)
            log(f"pack: pruned {len(gone)} wardrobe tiles nobody wears: {gone}")
    HH = max([WAT] + [-(-(y + h) // 1024) * 1024 for (x, y, w, h, *_) in reg["cells"].values()])      # (the atlas' height: the first square, or more - THE SECOND PAGE)
    C = np.zeros((HH, WAT, 4), np.uint8)
    N = np.zeros((HH // 2, WAT // 2, 4), np.uint8); N[..., 0] = N[..., 1] = 128; N[..., 2] = 200; N[..., 3] = 128
    for key, (x, y, w, h) in reg["cells"].items():
        if not os.path.exists(tile_path(key, False)):
            log(f"pack: tile {key} missing"); continue
        c = np.load(tile_path(key, False)); n = np.load(tile_path(key, True))
        C[y:y + h, x:x + w] = c[:h, :w]
        N[y // 2:(y + h) // 2, x // 2:(x + w) // 2] = n[:h // 2, :w // 2]
    png_write(os.path.join(OUT, "mh_wardrobe_c.png"), C)
    png_write(os.path.join(OUT, "mh_wardrobe_n.png"), N)
    # (2026-12-08: an identity with "skin_of" is somebody of the cast in another outfit - the skin tile is the other's)
    skin_of = json.load(open(SKIN_OF_PATH)) if os.path.exists(SKIN_OF_PATH) else {}
    owner = lambda w: skin_of[w] if skin_of.get(w) in cast else w
    cast = [w for w in cast if os.path.exists(tile_path(f"skin_{owner(w)}", False))]
    tiles = [w for w in cast if owner(w) == w]
    rows = max(1, (len(tiles) + 3) // 4)
    SC = np.zeros((1024 * rows, 8192, 4), np.uint8); SC[..., 3] = 255
    SN = np.zeros((1024 * rows, 8192, 4), np.uint8); SN[..., 0] = SN[..., 1] = 128; SN[..., 2] = 150; SN[..., 3] = 128
    for i, w in enumerate(tiles):
        x, y = (i % 4) * 2048, (i // 4) * 1024
        SC[y:y + 1024, x:x + 2048] = np.load(tile_path(f"skin_{w}", False))
        SN[y:y + 1024, x:x + 2048] = np.load(tile_path(f"skin_{w}", True))
    png_write(os.path.join(OUT, "mh_skin_c.png"), SC)
    png_write(os.path.join(OUT, "mh_skin_n.png"), SN)
    with open(os.path.join(OUT, "cast.txt"), "w") as f:
        f.write("# the MetaHuman cast (tools/character/make_mh_people.py): mh <identity> <who> <tile> - the tile is the person's place in the skin atlas\n")
        for i, w in enumerate(cast):
            f.write(f"mh {i} {w} {tiles.index(owner(w))}\n")
    for old in ("mh_man_c.png", "mh_man_n.png", "mh_woman_c.png", "mh_woman_n.png"):      # (stage 1's own atlases: gone)
        if os.path.exists(os.path.join(OUT, old)):
            os.remove(os.path.join(OUT, old))
    texels = sum(w * h for _, _, w, h in reg["cells"].values())
    if "skin_micro" in reg["cells"]:
        x, y, w, h = reg["cells"]["skin_micro"]
        log(f"pack: the skin's micro normal tile at kMhMicroRect = vec4({x / WAT:.6f}, {y / WAT:.6f}, {w / WAT:.6f}, {h / WAT:.6f}) of the wardrobe normal atlas")
    log(f"pack: {len(cast)} identities on {len(tiles)} skin tiles, {len(reg['cells'])} wardrobe tiles ({texels / 1e6:.1f} of {WAT * WAT_H / 1e6:.1f} M texels; the atlas 8192 x {HH}); skin atlas 8192 x {1024 * rows}")


if PACK_ONLY:
    pack()
    sys.exit(0)

# ================================================================== who this is in the game
GAME_PATH = OPT.get("--game") or f"{RAW}/game.json"
GAME = json.load(open(GAME_PATH)) if os.path.exists(GAME_PATH) else {}
MADE = {"made_" + os.path.basename(m["tile"]).split(".")[0]: m for m in GAME.get("made", [])}      # material name -> the made garment (the tile: <garment>[.<print>])
OUTFIT = OPT.get("--outfit")                   # (another outfit of this identity: only its body files - docs "Outfits")
SEX = GAME.get("sex", "f" if WHO == "woman" else "m")
PLACES = GAME.get("places", "civil")
SKIN_OF = GAME.get("skin_of")                  # (the same person in another outfit: no skin tile of its own)
UNIFORM = bool(GAME.get("uniform"))            # (the soldier's vest and helmet: mh_kit.py)
DOGTAGS = bool(GAME.get("dogtags"))            # (a soldier off duty: a chain and two tags on the chest - mh_kit.py)
HARDHAT = bool(GAME.get("hardhat"))            # (2026-12-09, agent cast2: a worker's hard hat - the kit's helmet in the THIRD colour, a plain patch of the kit's tile)
CAP = bool(GAME.get("cap"))                    # (2026-12-10, agent kit: a police officer's peaked cap - mh_kit.py cap; navy in the THIRD colour, checks and badge the tile's steel)
EPAULETTES = bool(GAME.get("epaulettes"))      # (2026-12-10, agent kit: a pilot's shoulder boards - mh_kit.py epaulettes; the board in the BOTTOM colour, the bars in the THIRD)
BELT = bool(GAME.get("belt"))                  # (2026-12-11, agent uniform: a field uniform's web belt - drawn by the game, ".outfits" "belt 1")
HAT = HARDHAT or CAP                           # (an outfit with a hat: the hair under it is left out of a hair file of the outfit's own - mh_kit.py hat_hair)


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
        # (2026-12-10, agent cast3: the body's level 2 (the game's middle level) of a slim build - finn, Fat -0.5 - lies 1.4 cm off at its 98th percentile:
        #  the coarser levels are reduced differently in the DNA and the build. 2 cm there, 1 cm for the near ones.)
        assert worst < (0.01 if l < 2 else 0.02), f"the DNA's body does not lie on the FBX's (level {l}: {worst:.4f} m)"
        whole = mh_body.build(f"whole_body_LOD{l}", d, Mx)
        log(f"whole body level {l}: {len(whole.data.vertices)} vertices (the build's: {len(BODY[l].data.vertices)})")
        BODY[l] = whole
# SKIN UNDER CLOTHES (2026-12-10, agent clip; below): the build's garments take their weights from the skin under them - the
# WHOLE body (the build's body has that skin cut away). With made garments the body is the whole one already.
CLIP_FIX = "--no-clip-fix" not in FLAGS
WHOLE = {}
if MADE:
    WHOLE = dict(BODY)
elif CLIP_FIX and GARMENTS:
    sys.path.insert(0, os.path.join(HERE, "garments"))
    import mh_body
    for l in (1, 2, 3):
        if l not in BODY:
            continue
        d = mh_body.dump(RAW, l)
        Mx, worst = mh_body.align(d, BODY[l])
        if worst > (0.01 if l < 2 else 0.02):
            log(f"skin under clothes: the DNA's body level {l} does not lie on the FBX's ({worst:.4f} m) - the garments keep the build's weights")
            continue
        WHOLE[l] = mh_body.build(f"whole_src_LOD{l}", d, Mx)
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


# A LONGER PONY TAIL (2026-12-09, agent nadia2; game.json "tail"). The low pony tail groom ends at the neck; the bartender is
# to have long hair. What hangs behind y and below z (the tie, in the export's metres) is stretched down from the tie, k
# times as long, and leans back with the drop so it lies over the upper back, not in it. Every level, the far helmet too.
def longer_tail(o, t):
    mw = o.matrix_world
    inv = mw.inverted()
    n = 0
    for v in o.data.vertices:
        w = mw @ v.co
        drop = t["z"] - w.z
        if drop <= 0.0 or w.y < t["y"] - 0.01:
            continue
        g = min(drop / 0.03, 1.0) * min((w.y - (t["y"] - 0.01)) / 0.03, 1.0)
        more = g * (t.get("k", 1.5) - 1.0) * drop
        w.z -= more
        w.y += more * t.get("lean", 0.3)
        v.co = inv @ w
        n += 1
    return n


if GAME.get("tail"):
    for _l, _o in list(HAIR.items()) + ([("helmet", HELMET)] if HELMET is not None else []):
        log(f"pony tail longer (level {_l}): {longer_tail(_o, GAME['tail'])} vertices")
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
    # (2026-12-09: alpha = specular as people.glsl reads it - 0.5 a normal skin highlight, F0 = 0.056 x a. The export's
    #  specular (SRMF r) has its mean at 0.6 on every identity: x 0.5 / 0.6, its own variation kept. The export has no
    #  cavity map of the person - SRMF b is empty, a is a mask with the eyes and lips cut out.)
    skin_n[:, x0:x0 + 1024, 3] = np.clip(s[..., 0] * (0.5 / 0.6), 0.0, 1.0)
# YOUNGER SKIN (2026-12-10, agent "left"; game.json "skin_smooth": 0..1, the face's picture only): the export's normal map
# carries the preset's own lines and pores at its age, and its roughness map dry and oily patches. A share k of the fine
# relief is taken out (the normal toward flat, blurred detail kept: the face's forms stay) and the roughness evened toward
# its own mean - the bartender's cheeks and the lines beside her nose read twenty-something, not forty, in a smile.
SKIN_SMOOTH = float(GAME.get("skin_smooth", 0.0))
if SKIN_SMOOTH > 0.0:
    _n = skin_n[:, 0:1024, 0:2] - 0.5
    _coarse = np.stack([blur(_n[..., 0], 3.0, 3.0), blur(_n[..., 1], 3.0, 3.0)], -1)
    skin_n[:, 0:1024, 0:2] = 0.5 + _coarse + (_n - _coarse) * (1.0 - SKIN_SMOOTH)
    _r = skin_n[:, 0:1024, 2]
    _rm = float(_r[_r > 0.05].mean()) if (_r > 0.05).any() else 0.5
    skin_n[:, 0:1024, 2] = _rm + (_r - _rm) * (1.0 - 0.5 * SKIN_SMOOTH)
    log(f"skin_smooth {SKIN_SMOOTH:.2f}: the face's fine relief x{1.0 - SKIN_SMOOTH:.2f}, its roughness evened toward {_rm:.2f}")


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
# (2026-12-10, agent cast3) A RECEDING, BALDING CUT: Hair_S_BaldingStubble has no cards either (strands only) - it was drawn as
# nothing, a bald head without even a shadow of hair. Painted as stubble round the sides and the back (a horseshoe): the scalp
# zone without the crown and with the forehead's corners receded.
BALDING = HAIR_NAME is None and not BUZZ and any(g.startswith("Hair_") and ("balding" in g.lower() or "stubble" in g.lower()) for g in GROOMS)
STUBBLE = [g for g in GROOMS if not g.startswith("Hair_") and "stubble" in g.lower()]


def smooth(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def head_frame():
    """The head's vertices against the eyes' middle (metres): P (x side, -y forward, z up), up, fwd01 (0 at the back of
    the head, 1 at the face), |side|, W the head's half width over the ears, (f0, f1) fwd01's ends in metres."""
    o = FACE[1]
    mw = o.matrix_world
    E = 0.5 * (JW["FACIAL_L_Eye"] + JW["FACIAL_R_Eye"])
    P = np.array([tuple(mw @ v.co) for v in o.data.vertices], np.float32) - np.array(tuple(E), np.float32)
    up, fwd, side = P[:, 2], -P[:, 1], np.abs(P[:, 0])
    band = (up > 0.0) & (up < 0.08)
    f0, f1 = float(fwd[band].min()), float(fwd[band].max())
    f01 = np.clip((fwd - f0) / max(f1 - f0, 1e-3), 0.0, 1.0)
    W = float(side[(up > 0.03) & (up < 0.07)].max())
    return P, up, f01, side, W, (f0, f1)


def head_draw(vals):
    """Per-vertex values of the head (n x k) -> the head picture (1024 x 1024 x k, rows from the top), drawn triangle by
    triangle, and the texels a triangle covers."""
    me = FACE[1].data
    M = np.zeros((1024, 1024, vals.shape[1]), np.float32)
    Wt = np.zeros((1024, 1024), np.float32)
    uvl = me.uv_layers.active.data
    for poly in me.polygons:
        if poly.material_index != 0:
            continue
        li = list(poly.loop_indices); vi = list(poly.vertices)
        for k in range(1, len(li) - 1):
            tri = (0, k, k + 1)
            xs = [uvl[li[t]].uv[0] * 1024.0 for t in tri]; ys = [(1.0 - uvl[li[t]].uv[1]) * 1024.0 for t in tri]
            v0, v1, v2 = (vals[vi[t]] for t in tri)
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
            M[y0:y1, x0:x1] = np.where(ins[..., None], l0[..., None] * v0 + l1[..., None] * v1 + l2[..., None] * v2, M[y0:y1, x0:x1])
            Wt[y0:y1, x0:x1] = np.maximum(Wt[y0:y1, x0:x1], ins)
    return M, Wt


def head_mask(fn):
    """fn(up, fwd01, side, ...) -> 0..1 per vertex of the head (metres from the eyes' middle; fwd01 0 at the back of the
    head, 1 at the face) -> a 1024 mask in the head picture (rows from the top), drawn triangle by triangle."""
    _P, up, f01, side, W, _f = head_frame()
    M, Wt = head_draw(np.asarray(fn(up, f01, side, W), np.float32)[:, None])
    M = M[..., 0]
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


def paint_hair(mask, dens, grain, rough, tone=1.0, speckle=1.0, edge=0.9, col_grain=1.0):
    """Fine grain in the hair's colour over the head picture where mask says, `dens` of the skin covered (edge: how much the
    coarse noise breaks the mask's edge; col_grain: how much the fine noise varies the colour - a person's own brows)."""
    rng = np.random.default_rng(int(hashlib.md5(WHO.encode()).hexdigest()[:8], 16))
    nz = blur(rng.random((1024, 1024)).astype(np.float32), grain, grain)
    nz = (nz - nz.mean()) / max(float(nz.std()), 1e-6)
    # (2026-12-08, mh6c: the edge - a hairline, the beard's line on the cheeks - broken up by a coarser noise, so it thins out
    #  irregularly over a centimetre instead of a painted line; the grain itself a little stronger)
    nc = blur(rng.random((1024, 1024)).astype(np.float32), 4.0, 4.0)
    nc = (nc - nc.mean()) / max(float(nc.std()), 1e-6)
    m = np.clip(mask + edge * nc * mask * (1.0 - mask), 0.0, 1.0)
    cover = np.clip(m * dens * (1.0 + 0.5 * speckle * nz), 0.0, 1.0)[..., None]      # (speckle < 1: an even shade - the brows)
    skin = np.power(np.clip(skin_c[:, 0:1024, 0:3], 0.0, 1.0), 2.2)
    hair = np.array(HAIR_RGB, np.float32) * tone * np.clip(1.0 + col_grain * (0.25 * nz - 0.25), 0.4, 1.4)[..., None]
    skin_c[:, 0:1024, 0:3] = np.power(skin * (1.0 - cover) + hair * cover, 1.0 / 2.2)
    skin_n[:, 0:1024, 2] = skin_n[:, 0:1024, 2] * (1.0 - cover[..., 0]) + rough * cover[..., 0]
    skin_n[:, 0:1024, 0:2] += (0.06 * nz * mask)[..., None]


LIPS_B = [JW[n] for n in JW if "LipCorner" in n and n.startswith("FACIAL_")]
_E = 0.5 * (JW["FACIAL_L_Eye"] + JW["FACIAL_R_Eye"])
MOUTH_Y_M = float(sum(p.z for p in LIPS_B) / len(LIPS_B) - _E.z) if LIPS_B else -0.075
MOUTH_W = float(max(abs(p.x - _E.x) for p in LIPS_B)) if LIPS_B else 0.025
_SKIN_UNPAINTED = skin_c[:, 0:1024, 0:3].copy()
PAINT_ZONES = []                                # (where hair may be painted, per kind: THE PAINT RULE below)
if BUZZ:
    PAINT_ZONES.append(head_mask(scalp_fn))
    paint_hair(PAINT_ZONES[-1], 0.92, 0.7, 0.75)
    log(f"buzz cut painted on the scalp ({[g for g in GROOMS if g.startswith('Hair_')]})")
if BALDING:
    def balding_fn(up, f, side, W):
        """The horseshoe of a balding head: the scalp zone below the crown (6 - 8 cm over the eyes), the front receded."""
        front = smooth(0.50, 0.62, f) * smooth(0.0, 0.025, up)          # (the forehead and the temples over the eyes: bare)
        return scalp_fn(up, f, side, W) * smooth(0.085, 0.060, up) * (1.0 - front)
    PAINT_ZONES.append(head_mask(balding_fn))
    paint_hair(PAINT_ZONES[-1], 0.7, 0.6, 0.7)
    log(f"a balding cut painted round the sides and the back ({[g for g in GROOMS if g.startswith('Hair_')]})")
if STUBBLE:
    PAINT_ZONES.append(head_mask(beard_fn))
    # (2026-12-10, agent castfix: game.json "stubble": <0..1> - how much of the skin the stubble covers, default 0.55. At 0.55
    #  with its full speckle a short stubble read as a dark, blotchy beard in a close-up in the shade - the player's own face in
    #  the bar talk. A value under 0.4 is a light stubble: its speckle evened as well.)
    STUBBLE_DENS = float(GAME.get("stubble", 0.55))
    paint_hair(PAINT_ZONES[-1], STUBBLE_DENS, 0.6, 0.65, speckle=1.0 if STUBBLE_DENS >= 0.4 else 0.6)
    log(f"stubble painted on the jaw ({STUBBLE}, {STUBBLE_DENS:.2f} of the skin); mouth {MOUTH_Y_M:.3f} m below the eyes, half wide {MOUTH_W:.3f}")


# --- THE SCALP UNDER THE HAIR (2026-12-09, agent nadia2; made again the same day, agent hairfix). The engine the grooms are
# made for draws strands over the cards and shades the scalp under them; here the cards stand alone on bare skin: the
# hairline was a hard edge of cards on a pale forehead, and where a short cut's cards are thin (the sides over the ears)
# the skin showed through as a bald patch. So the head picture is painted in the hair's colour WHERE HAIR GROWS:
#   - near a card's ROOT (its first SCALP_ROOT from the root end, by the card's own uv: card_roots) - full within 6 mm of a
#     root vertex, none past 14. A card's LENGTH does not count: a bob's lock hanging along the cheek, a fringe lying on
#     the forehead, long hair on the neck lie within a centimetre of skin that grows no hair (the first version took every
#     card vertex: paint down the side of the neck and the jaw's corner under each bob, a band under a fringe);
#   - under cards at all (within SCALP_REACH of any card vertex: full within 4 mm, none past 13);
#   - inside the hairline's zone of the head (scalp_zone: anatomy, not the groom - never the face, the ears, the neck);
# holes smaller than ~2.5 cm closed (thin cards), then the hair's colour, a little darker, over the skin - thinning out with
# the same broken edge as a buzz cut's. game.json "scalp": 0 turns it off, a number is the share of the skin covered.
SCALP_REACH = 0.010
SCALP_ROOT = 0.30
SCALP_ROOT_REACH = (0.006, 0.014)
SCALP_DENS = float(GAME.get("scalp", 0.85))


def card_roots(cards):
    """Each card vertex's root-to-tip place (0 the root): a card is its own piece of the mesh and its strands run down
    the atlas (card_bands), so the place is the vertex's v within its piece's. Pieces by flooding the edges."""
    me = cards.data
    n = len(me.vertices)
    ed = np.zeros(len(me.edges) * 2, np.int32); me.edges.foreach_get("vertices", ed); ed = ed.reshape(-1, 2)
    lab = np.arange(n)
    while True:
        new = lab.copy()
        np.minimum.at(new, ed[:, 0], lab[ed[:, 1]]); np.minimum.at(new, ed[:, 1], lab[ed[:, 0]])
        new = new[new]
        if (new == lab).all():
            break
        lab = new
    uvl = me.uv_layers.get("UVmap_0") or me.uv_layers.active
    uv = np.zeros(len(me.loops) * 2, np.float32); uvl.data.foreach_get("uv", uv)
    lv = np.zeros(len(me.loops), np.int32); me.loops.foreach_get("vertex_index", lv)
    v = np.zeros(n, np.float32); v[lv] = uv[1::2]
    hi = np.full(n, -1e9, np.float32); lo = np.full(n, 1e9, np.float32)
    np.maximum.at(hi, lab, v); np.minimum.at(lo, lab, v)
    return (hi[lab] - v) / np.maximum(hi[lab] - lo[lab], 1e-5), len(np.unique(lab))


def scalp_zone(up, f, side, W):
    """Where a head grows hair at all: the buzz cut's line (scalp_fn) widened by 2 cm at the forehead and the temples
    (grooms' hairlines differ; the roots draw the real one), by 1 cm at the nape and behind the ears (below that is neck).
    Not the ears."""
    T = np.interp(f, [0.0, 0.25, 0.40, 0.50, 0.62, 0.75, 0.86, 1.0], [-0.095, -0.085, -0.04, 0.002, 0.012, 0.025, 0.048, 0.052])
    ear = (f > 0.28) & (f < 0.72) & (up < 0.04) & (side > 0.9 * W)
    return smooth(-0.008, 0.010, up - T) * (~ear)


def scalp_under_cards(cards, reach=SCALP_REACH):
    from mathutils import kdtree
    cw = cards.matrix_world
    C = [cw @ v.co for v in cards.data.vertices]
    t, pieces = card_roots(cards)
    o = FACE[1]
    P = [o.matrix_world @ v.co for v in o.data.vertices]
    hk = kdtree.KDTree(len(P))
    for i, p in enumerate(P):
        hk.insert(p, i)
    hk.balance()
    # (the check that the uv's top IS the root: the roots stand on the scalp, the tips mostly do not)
    dc = np.array([hk.find(c)[2] for c in C], np.float32)
    d_root, d_tip = float(dc[t < SCALP_ROOT].mean()), float(dc[t > 0.7].mean())
    if d_root > d_tip + 0.004:
        log(f"WARNING scalp: the cards' uv tops are not their roots ({d_root * 1000:.1f} mm from the head against the tips' "
            f"{d_tip * 1000:.1f}) - the other end taken")
        t = 1.0 - t
    def near(idx):
        kd = kdtree.KDTree(len(idx))
        for i in idx:
            kd.insert(C[i], i)
        kd.balance()
        return np.array([kd.find(p)[2] for p in P], np.float32)
    d = near(range(len(C)))
    dr = near(np.nonzero(t < SCALP_ROOT)[0])
    cov = smooth(reach + 0.003, reach - 0.006, d)
    rooted = smooth(SCALP_ROOT_REACH[1], SCALP_ROOT_REACH[0], dr)
    nb = [[j for _, j, _ in hk.find_range(p, 0.025)] for p in P]
    def close(c):                   # (holes closed: a vertex most of whose neighbourhood is under hair is under hair)
        for _ in range(2):
            mean = np.array([c[n].mean() if n else 0.0 for n in nb], np.float32)
            c = np.maximum(c, smooth(0.55, 0.8, mean))
        return c
    cov, rooted = close(cov), close(rooted)
    m = head_mask(lambda up, f, side, W: cov * rooted * scalp_zone(up, f, side, W))
    return m, {"cards": float((d < reach).mean()), "rooted": float(((d < reach) & (dr < SCALP_ROOT_REACH[1])).mean()),
               "pieces": pieces, "d_root": d_root, "d_tip": d_tip}


# THE BROWS likewise (2026-12-09, nadia2): a brow's cards are a few dozen single hairs; dithered at a talk's distance they
# were a scribbled outline round bare skin. The skin under them takes the brow's colour (the shader draws brow cards at 0.6
# of the hair's), half covered, soft-edged: a filled brow with the cards' hairs over it. It moves with the skin, as the
# cards do (mh_face_shapes.py binds them to it). game.json "brow_paint": 0 turns it off.
# (hairfix: the shade is worked out per TEXEL of the head picture now - each texel's own place on the head against the
#  cards' triangles - and only in the brows' zone of the face. Per vertex of the head, as the scalp is, it spread over the
#  head's coarse triangles: onto the upper lids, and across the nose's bridge into one brow.)
BROW_GROOM_D, BROW_TAPER_D = 0.75, [0.55, 0.6]         # (the cast's rule since 2026-12-10, agent "brows"; "brow_groom": 0 = the old shade)
BROW_DENS = float(GAME.get("brow_paint", 0.5))
BROW_REACH = float(GAME.get("brow_reach", 0.0025))
# (2026-12-10, agent "left": a person's own brows. "brow_reach" (m) how far round the cards the shade goes, "brow_tone" its
#  darkness against the hair's colour (0.6 = the cards' own: the shader draws MetaHuman brow cards at 0.6 of the hair).
#  The brow groom's cards are single hairs, thinner than a pixel at a talk's distance: their coverage is dithered to dots
#  whatever the tile does (tried: fuller locks, a two-valued coverage - 28 % -> 10 % of a card's texels in the dither's
#  band at the tile's size, the same dots from the second mip on). What makes them a scribble is the CONTRAST of those dots
#  with the half-covered shade under them; with the shade dense and in the cards' colour the dots sink into it and the
#  brow reads as one soft shape with a few hairs.)
BROW_TONE = float(GAME.get("brow_tone", 0.8))
#  The shade itself was what read as a scribble close up (left_nadia_brow_paint_*.png): a grainy fill (the scalp's noise in
#  cover and colour) with a ragged outline (the coarse edge noise). A person's own: "brow_blur" (texels) softens the
#  shade's edge, "brow_edge" (0.9 as the scalp) how much its outline is broken, "brow_grain" (1 as the scalp) how much the
#  colour varies - a filled, soft-edged brow in one colour with the cards' hairs over it.
BROW_BLUR = float(GAME.get("brow_blur", 1.0))
BROW_EDGE = float(GAME.get("brow_edge", 0.4))
BROW_GRAIN = float(GAME.get("brow_grain", 0.5))
# (2026-12-10, agent "brows": the shade stood 2.5 mm round EVERY point of every card, tips included - a brow's hairs lie over
#  each other and their tips fan out past the brow's body, so the shade was a filled bar half again as high as the brow
#  with the cards' ragged outline (the whole cast, build/trshot/brows_cast_sheet_before.png). "brow_groom" (0: as before;
#  0.3 .. 1): the shade is a GROOMED shape made from the cards - along the brow (24 steps from the nose out) the middle
#  `brow_groom` share of the cards' points in height, both brows' cards taken together (mirrored: one shape for both), the
#  two lines evened along the brow, a soft edge of BROW_SOFT round it. So the shade is the brow's body, its arch the
#  groom's own, and the cards' tips lie over bare skin. "brow_taper" [from, to]: the shade thins toward the tail - full up
#  to `from` of the brow's length from the nose, `to` of it at the tip. (Tried and dropped: only the root half of each
#  card - a brow card's uv does not say which end the root is; the old shape smoothed and cut at a level - where the two
#  brows' cards differ the cut makes the brows differ more.))
BROW_GROOM = float(GAME.get("brow_groom", BROW_GROOM_D))
BROW_SOFT = 0.0012
BROW_TAPER = GAME.get("brow_taper", BROW_TAPER_D)


def brow_zone(up, f, side):
    """Where brows are, on the face's front: from 3 mm off the face's middle line to 7.5 cm out, up to 5 cm above the
    eyes' middle, and not on the upper lid - above 6 - 8 mm over the eyes' middle as far as the eye goes, coming down to
    the eyes' height at the temple, where a brow's tail ends (the cast's brow cards: -0.2 .. 30.5 mm up, 0 .. 67.5 out)."""
    low = np.interp(side, [0.0, 0.012, 0.045, 0.060, 0.075], [0.006, 0.008, 0.008, 0.0, -0.004])
    return (up > low) & (up < 0.050) & (side > 0.003) & (side < 0.075) & (f > 0.70)


_HEAD_POS = None


def head_pos():
    """Each head texel's place on the head (metres from the eyes' middle), the texels a triangle covers, its up / fwd01 / side."""
    global _HEAD_POS
    if _HEAD_POS is None:
        P, _up, _f01, _side, _W, (f0, f1) = head_frame()
        pos, wt = head_draw(P)
        _HEAD_POS = (pos, wt > 0, pos[..., 2], np.clip((-pos[..., 1] - f0) / max(f1 - f0, 1e-3), 0.0, 1.0), np.abs(pos[..., 0]))
    return _HEAD_POS


def brow_lines(A, share, steps=24):
    """Along the brow (steps from the nose out; x: metres from the middle line) the lower and the upper line (metres over
    the eyes' middle) that hold the middle `share` of the cards' points - both brows' cards together, evened along the brow."""
    cs, cu = np.abs(A[:, 0]), A[:, 2]
    s0, s1 = float(cs.min()), float(cs.max())
    k = np.clip(((cs - s0) / max(s1 - s0, 1e-4) * steps).astype(np.int32), 0, steps - 1)
    lo, hi = np.zeros(steps, np.float32), np.zeros(steps, np.float32)
    for i in range(steps):
        u = cu[np.abs(k - i) <= 1]
        if len(u) < 4:
            u = cu
        lo[i], hi[i] = np.percentile(u, 50.0 - 50.0 * share), np.percentile(u, 50.0 + 50.0 * share)
    for _ in range(3):
        lo = np.convolve(np.pad(lo, 1, mode="edge"), [0.25, 0.5, 0.25], mode="valid")
        hi = np.convolve(np.pad(hi, 1, mode="edge"), [0.25, 0.5, 0.25], mode="valid")
    return (np.arange(steps) + 0.5) / steps * (s1 - s0) + s0, lo, hi, s0, s1


def brow_groomed(A, up, side):
    """The brow's body as a clean band (BROW_GROOM), soft-edged."""
    x, lo, hi, s0, s1 = brow_lines(A, BROW_GROOM)
    d = np.maximum(np.maximum(np.interp(side, x, lo) - up, up - np.interp(side, x, hi)), np.maximum(s0 - side, side - s1))
    return smooth(BROW_SOFT, -BROW_SOFT, d).astype(np.float32)


def brow_cards_thin(objs, k, k_tail):
    """A THINNER BROW ("brow_cards": [k, k at the tail]): every level's cards drawn toward the brow's middle line - their
    height over it x k, going to k_tail over the outer 60 % of the brow. After the shade is painted (it is made from the
    groom as exported)."""
    E = 0.5 * (JW["FACIAL_L_Eye"] + JW["FACIAL_R_Eye"])
    cw = objs[1].matrix_world
    A = np.array([tuple(cw @ v.co - E) for v in objs[1].data.vertices], np.float32)
    x, lo, hi, s0, s1 = brow_lines(A, 0.5)
    most = 0.0
    for o in objs.values():
        w, wi = o.matrix_world, o.matrix_world.inverted()
        for v in o.data.vertices:
            p = w @ v.co
            s = abs(p.x - E.x)
            mid = float(np.interp(s, x, 0.5 * (lo + hi)))
            kk = float(np.interp((s - s0) / max(s1 - s0, 1e-4), [0.4, 1.0], [k, k_tail]))
            z = E.z + mid + kk * (p.z - E.z - mid)
            most = max(most, abs(z - p.z))
            p.z = z
            v.co = wi @ p
        o.data.update()
        o.data.update_tag()
    dg.update()                                 # (the writer reads the evaluated meshes)
    return most


def brow_under_cards(cards, reach=BROW_REACH):
    from mathutils import kdtree
    E = 0.5 * (JW["FACIAL_L_Eye"] + JW["FACIAL_R_Eye"])
    cw = cards.matrix_world
    me = cards.data
    pts = [cw @ v.co - E for v in me.vertices] + [cw @ p.center - E for p in me.polygons]
    for e in me.edges:
        pts.append(0.5 * (pts[e.vertices[0]] + pts[e.vertices[1]]))
    kd = kdtree.KDTree(len(pts))
    for i, p in enumerate(pts):
        kd.insert(p, i)
    kd.balance()
    pos, drawn, up, f, side = head_pos()
    zone = drawn & brow_zone(up, f, side)
    A = np.array([tuple(p) for p in pts], np.float32)
    inside = float(brow_zone(A[:, 2], np.ones(len(A)), np.abs(A[:, 0])).mean())
    log(f"  brow cards: up {A[:, 2].min() * 1000:.1f} .. {A[:, 2].max() * 1000:.1f} mm over the eyes' middle, "
        f"{np.abs(A[:, 0]).min() * 1000:.1f} .. {np.abs(A[:, 0]).max() * 1000:.1f} mm from the middle line")
    box = np.all((pos > A.min(0) - 0.006) & (pos < A.max(0) + 0.006), axis=2)
    ys, xs = np.nonzero(zone & box)
    d = np.array([kd.find(pos[y, x])[2] for y, x in zip(ys, xs)], np.float32)
    m = np.zeros((1024, 1024), np.float32)
    m[ys, xs] = smooth(reach + 0.0012, reach - 0.0012, d)
    if BROW_GROOM > 0.0:
        m = brow_groomed(A, up, side) * (m > 0.0)        # (never beyond the old shade: the cards' own reach)
    if BROW_TAPER:
        s0, s1 = float(np.abs(A[:, 0]).min()), float(np.abs(A[:, 0]).max())
        m *= np.interp((side - s0) / max(s1 - s0, 1e-4), [BROW_TAPER[0], 1.0], [1.0, BROW_TAPER[1]]).astype(np.float32)
    return np.clip(blur(m, 0.8, 0.8), 0.0, 1.0) * zone, inside


if HAIR_NAME and 1 in HAIR and SCALP_DENS > 0.0:
    _m, _s = scalp_under_cards(HAIR[1])
    PAINT_ZONES.append(head_mask(scalp_zone))
    paint_hair(_m, SCALP_DENS, 0.7, 0.72)
    log(f"scalp under the hair painted ({HAIR_NAME}, {_s['pieces']} cards: {_s['cards'] * 100:.0f} % of the head's vertices within "
        f"{SCALP_REACH * 100:.1f} cm of a card, {_s['rooted'] * 100:.0f} % also near a root - roots {_s['d_root'] * 1000:.1f} mm off the "
        f"head, tips {_s['d_tip'] * 1000:.1f}; {float(_m.mean()) * 100:.1f} % of the head picture)")
if BROW_NAME and 1 in BROWS and BROW_DENS > 0.0:
    _m, _in = brow_under_cards(BROWS[1])
    PAINT_ZONES.append(head_pos()[1] & brow_zone(*head_pos()[2:5]))
    if BROW_BLUR > 0.0:
        _m = np.clip(blur(_m, BROW_BLUR, BROW_BLUR), 0.0, 1.0) * (head_pos()[1] & brow_zone(*head_pos()[2:5]))
    paint_hair(_m, BROW_DENS, 0.7, 0.7, tone=BROW_TONE, speckle=0.3, edge=BROW_EDGE, col_grain=BROW_GRAIN)
    log(f"brows painted under their cards ({BROW_NAME}: {float(_m.mean()) * 100:.2f} % of the head picture; {_in * 100:.0f} % of "
        f"the cards inside the brows' zone)")
    if _in < 0.85:
        log(f"WARNING brows: {100 - _in * 100:.0f} % of the brow cards lie outside the brows' zone of the face (brow_zone) - not shaded there")
    if GAME.get("brow_cards"):
        log(f"brow cards drawn to the brow's middle line x {GAME['brow_cards'][0]} (x {GAME['brow_cards'][1]} at the tail): "
            f"a card vertex moved {brow_cards_thin(BROWS, *GAME['brow_cards']) * 1000:.1f} mm at most")


# ------------------------------------------------------------------ THE PAINT RULE (2026-12-09, agent hairfix): hair is
# painted on the skin only where that kind of hair grows - the scalp's zone, the brows' zone, a buzz cut's and a stubble's
# own masks (PAINT_ZONES; anatomy of the head, nothing of the groom's cards in them). After all the painting the head
# picture is compared with what it was before: a texel of the head's triangles that changed outside every zone in use
# (2 texels of slack for the masks' blur) is paint where it must not be - a smear on a cheek, a jaw, a neck, an ear. The
# cook stops, loudly, and writes no files. The count of such texels is 0 for everybody of the cast.
if PAINT_ZONES:
    _ok = np.zeros((1024, 1024), np.float32)
    for _z in PAINT_ZONES:
        _ok = np.maximum(_ok, (np.asarray(_z, np.float32) > 0.002).astype(np.float32))
    _ok = blur(_ok, 1.0, 1.0) > 0.02
    _ch = np.abs(skin_c[:, 0:1024, 0:3] - _SKIN_UNPAINTED).max(2) > 2.5 / 255.0
    _bad = _ch & head_pos()[1] & ~_ok
    log(f"paint rule: {int(_ch.sum())} texels of the head picture painted, {int(_bad.sum())} outside the zones hair grows in")
    if "--paint-mask" in OPT:       # (--paint-mask=<file.npy>: 0 not painted, 1 painted, 2 painted outside the zones, +4 a zone)
        np.save(OPT["--paint-mask"], (_ch.astype(np.uint8) + _bad.astype(np.uint8) + 4 * _ok.astype(np.uint8)))
    if _bad.any():
        msg = (f"PAINT RULE: {WHO} has {int(_bad.sum())} texels of hair paint outside the scalp, the brows and the beard "
               f"(scalp_zone, brow_zone, beard_fn in make_mh_people.py; game.json \"scalp\": 0 / \"brow_paint\": 0 leave a paint out).")
        print("[mh] ERROR", msg)
        sys.stderr.write(msg + "\n")
        sys.exit(4)
if not SKIN_OF and not OUTFIT:
    tile_save(f"skin_{WHO}", u8(skin_c), u8(skin_n))
_so = json.load(open(SKIN_OF_PATH)) if os.path.exists(SKIN_OF_PATH) else {}
if _so.get(WHO) != SKIN_OF and not OUTFIT:
    if SKIN_OF:
        _so[WHO] = SKIN_OF
    else:
        _so.pop(WHO, None)
    json.dump(_so, open(SKIN_OF_PATH, "w"), indent=1)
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


# --- THE SKIN'S MICRO DETAIL (2026-12-09; people.glsl people_mh_micro, kMhMicroRect): the kit's tiling micro normal - pores
# and fine lines - once for the cast, a 512 tile (256 in the normal atlas), rg = normal (+y up). Its rect is in the pack's log.
MICRO_KEY = None
_mp = first(f"{COMMON}/Lookdev_UHM/Skin/Textures/T_SkinMicro3_N.png", f"{FBXROOT}/**/T_SkinMicro3_N.png")
if "skin_micro" in REG["cells"] and os.path.exists(tile_path("skin_micro", False)):
    MICRO_KEY = "skin_micro"; WARD[MICRO_KEY] = tuple(REG["cells"][MICRO_KEY])
elif _mp:
    _n = flat_n(512, 512, 0.5)
    _n[..., 0:2] = normal_rg(load_px(_mp, (512, 512)))
    _c = np.zeros((512, 512, 4), np.float32); _c[..., 0:3] = 0.5; _c[..., 3] = 1.0
    MICRO_KEY = ward("skin_micro", _c, _n)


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


HAIR_DIR_OWN = 0.5      # (how much of a wisp's own direction the hair's tangent keeps; the rest is the card's axis)


def make_hair_tile(path, size, lock_w, lock_h, gain, root_fade=0.0):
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
    # (2026-12-09, nadia2 - "a harsh hairline": a card began at full coverage at its root, a row of card tops on the bare
    #  forehead. The root's first sixth now thins out toward the scalp, which is painted in the hair's colour under the
    #  cards - THE SCALP UNDER THE HAIR - so the hairline is the paint's broken edge with thin roots over it.)
    if root_fade > 0.0:             # (the scalp's hair only: brows and beards keep their roots)
        alpha *= (1.0 - root_fade) + root_fade * np.clip(t / 0.16, 0.0, 1.0) ** 1.5
    shade = (0.72 + 0.40 * blur(cov, 0.6, 0.6)) * (0.62 + 0.38 * np.clip(t / 0.35, 0.0, 1.0)) * (0.90 + 0.20 * seed)
    m = (shade * alpha).sum() / max(alpha.sum(), 1e-6)
    shade *= 0.5 / max(m, 1e-6)
    dx, dy = strand_dir(cov)
    # (2026-12-09, nadia2 - "glossy, wet hair": each wisp of a card had its own direction, up to 45 degrees off its
    #  neighbour's, and the strand highlight is a narrow band about that direction: pixel by pixel a wisp caught the lamp
    #  or did not - glitter, which reads as wet. Half way to the card's own axis (root to tip, straight down the picture)
    #  and smoothed across the wisps: the highlight is one soft band along the lock.)
    dx, dy = blur(dx, 6.0, 6.0) * HAIR_DIR_OWN, blur(dy, 6.0, 6.0) * HAIR_DIR_OWN + (1.0 - HAIR_DIR_OWN)
    _l = np.maximum(np.sqrt(dx * dx + dy * dy), 1e-6)
    dx, dy = dx / _l, dy / _l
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
        c, n = make_hair_tile(hp, 1024, 3.5, 1.2, 1.4, root_fade=0.7)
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
    # (round 2, the fitted shirt: shirtings; a bar's white and black; what a soldier wears off duty)
    "shirt": [(0.70, 0.70, 0.67), (0.36, 0.50, 0.66), (0.62, 0.38, 0.42), (0.60, 0.55, 0.40), (0.30, 0.42, 0.32), (0.05, 0.08, 0.17),
              (0.45, 0.10, 0.10), (0.22, 0.36, 0.42), (0.66, 0.48, 0.20)],
    "bar_shirt": [(0.72, 0.72, 0.70), (0.70, 0.69, 0.64)],
    "bar_apron": [(0.022, 0.022, 0.024), (0.035, 0.03, 0.03)],
    "bar_shorts": [(0.03, 0.03, 0.035), (0.22, 0.19, 0.13)],
    "mil_shirt": [(0.30, 0.27, 0.17), (0.13, 0.15, 0.08), (0.42, 0.38, 0.28), (0.20, 0.22, 0.20)],
    # (a soldier off duty: issue T-shirts - olive, tan, grey, black, sand)
    "mil_tee": [(0.10, 0.12, 0.06), (0.34, 0.28, 0.18), (0.20, 0.20, 0.20), (0.025, 0.025, 0.027), (0.07, 0.09, 0.05), (0.42, 0.38, 0.28)],
    # (2026-12-09, agent cast2 - UNIFORMS, the outfits "for" a job: the paramedic's high-vis yellow-green and dark green, the
    #  worker's high-vis orange and dark navy with a white or yellow hard hat, the police's light blue shirt and navy trousers;
    #  the MakeHuman uniforms' colours, player_body.cpp people_look)
    "hivis_medic": [(0.50, 0.66, 0.03), (0.47, 0.62, 0.03)],
    "medic_trousers": [(0.035, 0.11, 0.05), (0.03, 0.09, 0.045)],
    "hivis_orange": [(0.88, 0.30, 0.02), (0.82, 0.26, 0.02)],
    "work_trousers": [(0.03, 0.04, 0.07), (0.05, 0.06, 0.10), (0.025, 0.025, 0.03)],
    "hardhat": [(0.80, 0.80, 0.78), (0.82, 0.62, 0.04)],
    "police_shirt": [(0.035, 0.045, 0.100), (0.030, 0.040, 0.085)],
    "police_trousers": [(0.02, 0.025, 0.05), (0.025, 0.028, 0.045)],
    # (2026-12-10, agent kit: the police cap's cloth; a pilot's white shirt, dark trousers and the gold of the bars)
    "police_cap": [(0.030, 0.040, 0.085)],
    "pilot_shirt": [(0.74, 0.74, 0.72), (0.72, 0.73, 0.74)],
    "pilot_trousers": [(0.020, 0.024, 0.040), (0.025, 0.025, 0.030)],
    "pilot_gold": [(0.78, 0.56, 0.12)],
}


# CAMOUFLAGE (2026-12-08, agent army; game.json "paint": {"<material part>": "camo"}): the woodland pattern the game's soldier
# wears (make_soldier.py woodland_camo: the same four colours and blob sizes), drawn in the garment's own uv over its folds.
def smooth_noise(n, cells, seed):
    rng = np.random.default_rng(seed)
    g = rng.random((cells, cells)).astype(np.float32)
    idx = np.arange(n, dtype=np.float32) * cells / n
    i0 = np.floor(idx).astype(int) % cells
    i1 = (i0 + 1) % cells
    t = idx - np.floor(idx)
    t = t * t * (3.0 - 2.0 * t)
    rows = g[i0][:, i0] * (1 - t)[None, :] + g[i0][:, i1] * t[None, :]
    rows1 = g[i1][:, i0] * (1 - t)[None, :] + g[i1][:, i1] * t[None, :]
    return rows * (1 - t)[:, None] + rows1 * t[:, None]


def woodland_camo(n, seed):
    a = smooth_noise(n, 26, seed) * 0.6 + smooth_noise(n, 61, seed + 1) * 0.3 + smooth_noise(n, 140, seed + 2) * 0.1
    b = smooth_noise(n, 31, seed + 5) * 0.6 + smooth_noise(n, 73, seed + 6) * 0.3 + smooth_noise(n, 150, seed + 7) * 0.1
    out = np.empty((n, n, 3), np.float32)
    out[:] = (0.105, 0.125, 0.060)
    out[a > 0.56] = (0.185, 0.150, 0.085)
    out[b > 0.60] = (0.060, 0.045, 0.030)
    out[(a < 0.36) & (b < 0.50)] = (0.022, 0.026, 0.020)
    return out


def paint_of(mat_name):
    v = next((v for k, v in (GAME.get("paint") or {}).items() if k.lower() in mat_name.lower()), None)      # (the first that fits; "none": as made)
    return None if v == "none" else v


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
            sz = int(m.get("size", 1024))       # (a small garment - an apron - in a tile of 512)
            c = load_px(m["tile"] + "_c.png", (sz, sz))
            if kind == "own":
                c[..., 3] = 1.0
            ward(key, c, load_px(m["tile"] + "_n.png", (sz, sz)))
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
    # (2026-12-08, army: one tile for a garment whatever the body it was fitted to - the kits name a picture by the body's
    #  type, "f_med_nrw_...", "m_ovw_...", or by the size, "..._Size12_..."; the uv layout is the same - measured: the islands
    #  of two types cover the same texels within 1 %, the sizes' exactly. The wardrobe atlas was full of the same top three times.)
    base = re.sub(r"^[mf]_(?:(?:srt|med|tal)_)?(?:(?:unw|nrw|ovw)_)?", "", re.sub(r"_Size[0-9]+", "", base))
    paint = paint_of(mat_name)
    key = f"g_{base}_{sig}" + (f"_{paint}" if paint else "")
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
            if kind == "own" and sat >= 0.12 and not paint:
                own, tw = px, np.zeros_like(tw)
            else:
                if kind == "own":                # (a grey picture: the garment is coloured by its material - the person's colour here)
                    kind = "bottom" if any(w in mat_name.lower() for w in BOTTOM_WORDS) else "top"
                lum = px.mean(-1)
                if paint:                        # (a coloured picture painted over: only its folds and seams, not its panels' colours)
                    lum = np.clip(lum / np.maximum(blur(lum, 12.0, 12.0), 0.02), 0.45, 1.6)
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
        if paint == "camo":          # (the pattern where the person's colour would go, over the cloth's own light and dark; trims stay)
            cam = woodland_camo(size, 7 if kind == "bottom" else 11)
            rgb = tw[..., None] * cam * np.clip(shade * 2.0, 0.0, 1.6)[..., None] + (1.0 - tw[..., None]) * own * (0.4 + 0.6 * a[..., None])
            kind = "own"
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
    kind = "own" if paint else GREY.get(key, kind)
    if kind in ("top", "bottom", "third") and kind not in TINTS:
        TINTS[kind] = (GAME.get("palette") or {}).get(kind) or palette_of(mat_name, kind)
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
    def __init__(self, obj, role_of_slot, rigid=None, uv_name=None, max_tris=0, others=None, cut=None, sway=None, fit=None, field=None):
        self.obj, self.role_of_slot, self.rigid, self.uv_name, self.max_tris = obj, role_of_slot, rigid, uv_name, max_tris
        self.others = others        # (the other garments of this level: what may cover it - COVERED LAYERS)
        self.cut = cut              # (cut(rest position) -> True: a triangle whose three corners are cut is left out - hair under a helmet)
        self.sway = sway            # (("body", n) a garment, ("hair", 0) the hair: what of it hangs free is skinned to spring bones - SWAY)
        self.fit = fit              # (the body: (garments of the level, the head, game level) - SKIN UNDER CLOTHES cut + push)
        self.field = field          # (a build garment: the whole body whose skin weights it takes - SKIN UNDER CLOTHES field)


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


# GARMENT FOLDS (2026-12-08, agent facen). The build fits a tight top to the body, and under a woman's bust it tucks the
# cloth in: a ledge of a few triangles that face the ground (Nadia's tank top: 56 triangles, normals 40 - 50 degrees below
# level). All the light comes from above, so each ledge was a dark crescent on a white top - where real cloth hangs
# straight from the bust. The geometry stays (the ledge is 1 - 2 cm deep); the NORMALS of such a patch - vertices facing
# down more than FOLD_DOWN, the patch under FOLD_HIGH tall, so not a sleeve's or a skirt's underside - are filled in from
# the cloth round it. Not the shoes (their soles).
FOLD_DOWN, FOLD_HIGH = -0.45, 0.05


def soften_folds(me, mw, nm):
    """{vertex: world normal} for the vertices of small ground-facing patches of a garment (GARMENT FOLDS)."""
    N = [(nm @ v.normal).normalized() for v in me.vertices]
    down = [to_game(n)[1] < FOLD_DOWN for n in N]
    nb = [[] for _ in me.vertices]
    for e in me.edges:
        a, b = e.vertices
        nb[a].append(b); nb[b].append(a)
    out, seen = {}, set()
    for v0 in range(len(N)):
        if not down[v0] or v0 in seen:
            continue
        comp, todo = [], [v0]
        seen.add(v0)
        while todo:
            v = todo.pop(); comp.append(v)
            for o in nb[v]:
                if down[o] and o not in seen:
                    seen.add(o); todo.append(o)
        ys = [to_game(mw @ me.vertices[v].co)[1] for v in comp]
        if max(ys) - min(ys) > FOLD_HIGH:
            continue
        cur = {v: Vector((0.0, 0.0, 0.0)) for v in comp}
        for _ in range(12):
            nxt = {}
            for v in comp:
                acc = Vector((0.0, 0.0, 0.0))
                for o in nb[v]:
                    acc += cur[o] if o in cur else N[o]
                nxt[v] = acc.normalized() if acc.length > 1e-9 else cur[v]
            cur = nxt
        out.update({v: n for v, n in cur.items() if n.length > 0.5})
    return out


# ================================================================== SKIN UNDER CLOTHES (2026-12-10, agent clip; docs/ARCHITECTURE.md
# "Skin through clothes"). The owner: "skin of NPCs is sometimes coming through the clothing". Three causes, measured with
# tools/character/clip_check.py (the cooked files posed through moments of the game's clips):
#   (a) skin left under a garment - the build cuts the skin under ITS outfit with a margin of its own, the made garments'
#       "under" key only where named, and never at the coarser levels as they are drawn;
#   (b) the build's garments carry weights of their own - not those of the skin under them: in a shrug, a bend, a raised arm
#       the skin and the cloth over it turn differently and the skin comes out (shoulders, armpits, elbows);
#   (c) the body's and the garments' levels are simplified apart - a coarse body's flat triangles stand out through a finer
#       garment's curve.
# So, for EVERY person and level, automatically (no keys):
#   CUT    a body vertex is UNDER a garment of the same level (as drawn: decimated to the file's cap) when that garment is on
#          its normal's line from FIT_IN inside to FIT_OUT outside (or, where that ray slips through a seam, the garment's
#          nearest point within FIT_NEAR has the skin on its inner side); it is cut when it is also FIT_MARGIN or more along the
#          skin from any vertex that is not under one (so an opening - a cuff, a hem, a neckline - shows skin into it, never
#          the void) and not near the head (the neck ring: FIT_HEAD); a triangle goes when its three vertices are cut.
#   PUSH   the skin under a garment that stays (the margin) lies at least FIT_CLEAR[level] under it: moved in along its
#          normal, at most FIT_PUSH_MAX, from FIT_EDGE of it at the edge of the covered skin to all of it over FIT_FADE, evened out.
#   FIELD  a build garment's vertex takes the skin weights of the body under it as a FIELD (made garments round 3): the
#          mean of the FIELD_K nearest vertices of the whole body of the same level, each by how little farther it is than
#          the nearest - the same four joints (and twists) as the skin it lies on. Made garments keep sew.py's (the same
#          field, with its collar and armpit rules) - but toward the head (HEAD_FIELD) the field takes over: the head mesh
#          reaches down over the neck's base and the shoulders' tops, and its skin is in the field too.
#   HEAD GUARD (head_guard, in the file's rest frame): garments set clear of the head's skin of the same level.
# THE CLIP RULE: after the body files are written the cook poses them (clip_check.py) and stops, loudly, when skin comes
# through in any test pose at any level more than clip_check.limit(skin vertices); the files stay in OUT/_clip_stage. --no-clip-fix:
# none of this (the cook as before, for a comparison); --no-clip-check: no check.
FIT_IN, FIT_OUT, FIT_MARGIN, FIT_HEAD, FIT_NEAR = 0.02, 0.05, 0.02, 0.02, 0.025
FIT_CLEAR = (0.004, 0.006, 0.009)
FIT_PUSH_MAX, FIT_FADE, FIT_EDGE = 0.02, 0.012, 0.8      # (FIT_EDGE: the share of the push the covered skin right at a hem gets - the hem hides the step)
FIELD_K, FIT_RIDE_K = 24, 8
HEAD_FIELD, HEAD_CLEAR, HEAD_GUARD_REACH = (0.03, 0.07), 0.004, 0.025
OUT_I_NOW = []
FIT_ISLAND = 0.10
BODY_LEVEL_OF = {0: 1, 1: 2, 2: 3}      # (game level -> the body FBX level drawn at it)


def cover_tree_all(objs):
    """A BVH (blender metres, world) of every drawn polygon of the garments `objs` (not the sections the build hides), as
    evaluated - with a level's Decimate on, as written."""
    from mathutils.bvhtree import BVHTree
    vs, ps = [], []
    for o in objs:
        roles = garment_roles(o)
        rs = {}
        ev = o.evaluated_get(dg); me = ev.to_mesh(); mw = o.matrix_world
        base = len(vs)
        vs += [mw @ v.co for v in me.vertices]
        for p in me.polygons:
            if p.material_index not in rs:
                rs[p.material_index] = roles(p.material_index)
            if rs[p.material_index] is not None:
                ps.append([base + i for i in p.vertices])
        ev.to_mesh_clear()
    return BVHTree.FromPolygons(vs, ps) if ps else None


def body_fit(obj, garments, head, game_lod):
    """(cut: per vertex True = cut, move: {vertex: world offset}) for a body mesh under the garments of its level (CUT, PUSH)."""
    import heapq
    from mathutils import kdtree
    tree = cover_tree_all(garments)
    me = obj.data
    n = len(me.vertices)
    if tree is None or not n:
        return None, {}, {}
    mw = obj.matrix_world
    nm = mw.to_3x3().inverted().transposed()
    P = [mw @ v.co for v in me.vertices]
    N = [(nm @ v.normal).normalized() for v in me.vertices]
    t = np.full(n, np.nan)                      # (how far out along the normal the garment is; < 0: the skin is outside it)
    for i in range(n):
        hit = tree.ray_cast(P[i] - N[i] * FIT_IN, N[i], FIT_IN + FIT_OUT)
        if hit[0] is not None:
            t[i] = hit[3] - FIT_IN
        else:                                   # (the ray slipped through a seam's gap or past a fold: the cloth's nearest point, with the skin on its inner side)
            loc, nrm, _, d = tree.find_nearest(P[i], FIT_NEAR)
            if loc is not None and (P[i] - loc).dot(nrm) < 0.002:
                t[i] = -(P[i] - loc).dot(nrm)
    under = ~np.isnan(t)
    dh = np.full(n, 1.0)
    if head is not None:
        hm = head.evaluated_get(dg).to_mesh(); hw = head.matrix_world
        kd = kdtree.KDTree(len(hm.vertices))
        for i, v in enumerate(hm.vertices):
            kd.insert(hw @ v.co, i)
        kd.balance()
        head.evaluated_get(dg).to_mesh_clear()
        ring = [i for i, p in enumerate(P) if kd.find(p)[2] < 0.001]      # (the neck ring the head meets - the head mesh itself reaches over the shoulders)
        if ring:
            kr = kdtree.KDTree(len(ring))
            for k, i in enumerate(ring):
                kr.insert(P[i], k)
            kr.balance()
            dh = np.array([kr.find(p)[2] for p in P])
    nb = [[] for _ in range(n)]
    for e in me.edges:
        a, b = e.vertices
        l_ = (P[a] - P[b]).length
        nb[a].append((b, l_)); nb[b].append((a, l_))
    # ISLANDS: a patch of skin not under a garment that is all inside one - smaller across than FIT_ISLAND and away from the
    # neck ring (an armpit's hollow the sleeve stands off, a fold of the cloth) - counts as under it: a margin round such a
    # hole kept the skin about it, and it came through the shoulders in a shrug.
    seen = under.copy()
    islands = 0
    for s0 in range(n):
        if seen[s0]:
            continue
        comp, todo = [], [s0]
        seen[s0] = True
        while todo:
            i = todo.pop(); comp.append(i)
            for j, _ in nb[i]:
                if not seen[j]:
                    seen[j] = True; todo.append(j)
        cp = np.array([tuple(P[i]) for i in comp])
        if float(np.linalg.norm(cp.max(0) - cp.min(0))) < FIT_ISLAND and float(dh[comp].min()) > 0.002:
            under[comp] = True
            t[comp] = FIT_CLEAR[game_lod]
            islands += 1
    # (along the skin, how far each vertex is from the nearest one NOT under a garment - Dijkstra over the edges)
    dist = np.full(n, np.inf)
    heap = []
    for i in np.where(~under | (dh < FIT_HEAD))[0]:
        dist[i] = 0.0; heap.append((0.0, int(i)))
    heapq.heapify(heap)
    while heap:
        d0, i = heapq.heappop(heap)
        if d0 > dist[i] or d0 > FIT_MARGIN + FIT_FADE:
            continue
        for j, l_ in nb[i]:
            if d0 + l_ < dist[j]:
                dist[j] = d0 + l_; heapq.heappush(heap, (d0 + l_, j))
    cut = under & (dist >= FIT_MARGIN)
    if os.environ.get("VIBE_FIT_DEBUG"):
        for i in range(n):
            g_ = Vector(to_game(P[i])) * S
            if (g_ - Vector([float(x) for x in os.environ["VIBE_FIT_DEBUG"].split(",")])).length < 0.02:
                log(f"  fitdbg {i} file {g_.x:.3f} {g_.y:.3f} {g_.z:.3f} under {under[i]} cut {cut[i]} t {t[i]:.3f} dist {dist[i]:.3f} dh {dh[i]:.3f}")
    hf = np.clip((dh - 0.004) / (FIT_HEAD - 0.004), 0.0, 1.0)
    drawn = np.zeros(n, bool)                   # (a vertex of a triangle that stays - a cut vertex too, at the edge of the cut)
    for p in me.polygons:
        if not all(cut[v] for v in p.vertices):
            drawn[list(p.vertices)] = True
    push = np.where(under & drawn, np.clip(FIT_CLEAR[game_lod] - np.nan_to_num(t, nan=1.0), 0.0, FIT_PUSH_MAX), 0.0)
    push *= (FIT_EDGE + (1.0 - FIT_EDGE) * np.clip(dist / FIT_FADE, 0.0, 1.0)) * hf
    for _ in range(4):                          # (evened out among the vertices under cloth: no dents)
        nxt = push.copy()
        for i in np.where(push > 0.0)[0]:
            js = [j for j, _ in nb[i] if under[j]]
            if js:
                nxt[i] = max(push[i], 0.5 * push[i] + 0.5 * float(np.mean(push[js])))
        push = nxt * hf
    move = {int(i): -N[i] * float(push[i]) for i in np.where(push > 1e-5)[0]}
    # RIDE: the skin that stays under a garment moves as the cloth over it does - its weights go over to the garment's (the
    # mean of the FIT_RIDE_K garment vertices nearest it, as the garment is written), from none at the edge of the covered
    # skin to all of it FIT_FADE in. (Made garments carry sew.py's weights - the twist folded into the main bones -, the skin
    # its own twists: with the arm raised and turned the two parted by centimetres at the shoulder.)
    ride = {}
    st_ = dict(STATS)
    band = np.where(under & drawn)[0]
    if len(band):
        gp, gw = [], []
        for o in garments:
            ev = o.evaluated_get(dg); gm = ev.to_mesh(); gmw = o.matrix_world
            src = skin_sources(BODY_LEVEL_OF.get(game_lod), game_lod)
            ws = vert_weights(o, gm) if src is None else field_weights(gm, gmw, src, None if not is_made(o) else vert_weights(o, gm))
            gp += [gmw @ v.co for v in gm.vertices]
            gw += [quant(w) for w in ws]
            ev.to_mesh_clear()
        kd = kdtree.KDTree(len(gp))
        for i, p in enumerate(gp):
            kd.insert(p, i)
        kd.balance()
        own = vert_weights(obj, me)
        STATS.update(st_)
        for i in band:
            s = (FIT_EDGE + (1.0 - FIT_EDGE) * float(np.clip(dist[i] / FIT_FADE, 0.0, 1.0))) * float(hf[i])
            if s <= 0.0:
                continue
            near = kd.find_n(P[i], FIT_RIDE_K)
            ds = np.array([x[2] for x in near]); g = np.exp(-((ds - ds.min()) / (0.01 + 0.5 * float(ds.min()))) ** 2)
            acc = {}
            for (_, k_, _), gk in zip(near, g):
                b_, w_ = gw[k_]
                for bb, ww in zip(b_, w_):
                    acc[bb] = acc.get(bb, 0.0) + s * gk / g.sum() * ww / 255.0
            tot = sum(w for w, _ in own[i]) or 1.0
            for w, r in own[i]:
                acc[r] = acc.get(r, 0.0) + (1.0 - s) * w / tot
            ride[int(i)] = sorted(((w, r) for r, w in acc.items() if w > 1e-4), reverse=True)[:4]
    log(f"  skin under clothes, level {game_lod}: {int(under.sum())} of {n} body vertices under a garment, {int(cut.sum())} cut ({islands} islands), "
        f"{len(move)} moved in (most {1000.0 * float(push.max() if n else 0.0):.1f} mm), {len(ride)} ride with the cloth")
    return cut.tolist(), move, ride


_FIELD = {}


def skin_sources(bl, game_lod):
    """What a garment of this level takes its weights from: the whole body and the head's skin of the same level (or None)."""
    fl = BODY_LEVEL_OF.get(game_lod)
    if bl not in WHOLE:
        return None
    return [(WHOLE[bl], None)] + ([(FACE[fl], fl)] if fl in FACE else [])


def head_skin_ids(head, fl):
    """The vertices of the head mesh's skin (its "head" slot: not the teeth, eyes, lashes)."""
    roles = FACE_ROLES.get(fl, ["head"])
    ids = set()
    for p in head.data.polygons:
        if p.material_index < len(roles) and roles[p.material_index] == "head":
            ids.update(p.vertices)
    return sorted(ids)


def field_source(objs):
    """(KD tree of the skin's vertices - the body's and the head's skin -, their weights as written (the four joints a vertex,
    dense by palette row), KD tree of the head's skin alone or None)."""
    from mathutils import kdtree
    key = tuple((o.name, fl) for o, fl in objs)
    if key not in _FIELD:
        P, W, HP = [], [], []
        for o, fl in objs:
            me = o.data; mw = o.matrix_world
            st = dict(STATS)
            ws = [quant(w) for w in vert_weights(o, me)]
            STATS.update(st)
            ids = range(len(me.vertices)) if fl is None else head_skin_ids(o, fl)
            for i in ids:
                P.append(mw @ me.vertices[i].co); W.append(ws[i])
                if fl is not None:
                    HP.append(P[-1])
        R = max(max(b) for b, _ in W) + 1
        Wd = np.zeros((len(W), R))
        for i, (b, w) in enumerate(W):
            for b_, w_ in zip(b, w):
                Wd[i, b_] += w_ / 255.0
        kd = kdtree.KDTree(len(P))
        for i, p in enumerate(P):
            kd.insert(p, i)
        kd.balance()
        kh = None
        if HP:
            kh = kdtree.KDTree(len(HP))
            for i, p in enumerate(HP):
                kh.insert(p, i)
            kh.balance()
        _FIELD[key] = (kd, Wd, kh)
    return _FIELD[key]


def field_weights(me, mw, src, own=None):
    """Per vertex of a garment: the [(weight, row)] of the skin under it (FIELD) - the body's and, at the neck, the head's.
    own (a made garment's weights): kept, but toward the head's skin the field takes over (HEAD_FIELD)."""
    kd, Wd, kh = field_source(src)
    out = []
    for i, v in enumerate(me.vertices):
        p = mw @ v.co
        s = 1.0
        if own is not None:
            dh = kh.find(p)[2] if kh is not None else 1.0
            s = float(np.clip(1.0 - (dh - HEAD_FIELD[0]) / (HEAD_FIELD[1] - HEAD_FIELD[0]), 0.0, 1.0))
            if s <= 0.0:
                out.append(own[i]); continue
        near = kd.find_n(p, FIELD_K)
        ids = np.array([x[1] for x in near]); ds = np.array([x[2] for x in near])
        sg = 0.012 + 0.6 * float(ds.min())
        g = np.exp(-((ds - ds.min()) / sg) ** 2)
        w = s * (g[:, None] * Wd[ids]).sum(0) / g.sum()
        if s < 1.0:
            tot = sum(x for x, _ in own[i]) or 1.0
            for x, r in own[i]:
                if r >= len(w):
                    w = np.concatenate([w, np.zeros(r + 1 - len(w))])
                w[r] += (1.0 - s) * x / tot
        top = np.argsort(-w)[:4]
        out.append([(float(w[r]), int(r)) for r in top if w[r] > 1e-4])
    return out


def head_guard(out_v, head_file):
    """HEAD GUARD, in the file's own rest frame (the frame clip_check.py and the game pose): the head mesh reaches down over
    the neck's base and the shoulders' tops, under a collar or a yoke. (1) a garment vertex less than HEAD_CLEAR outside the
    head's skin is set out to it; (2) a head-skin vertex outside the garment (the garment's triangles are wider than the
    head's: the skin bulges through between their corners) lifts the garment's vertices round it, within HEAD_GUARD_REACH,
    out by as much and HEAD_CLEAR more, falling off. Returns how many garment vertices moved and the most (file metres)."""
    import clip_check
    from mathutils.bvhtree import BVHTree
    from mathutils import kdtree
    if not head_file or not os.path.exists(head_file):
        return 0, 0.0
    hq = clip_check.read_qchar(head_file)
    hs = hq["part"] == clip_check.HEAD_PART
    ht = [t_ for t_ in hq["i"].tolist() if hs[t_[0]] and hs[t_[1]] and hs[t_[2]]]
    if not ht:
        return 0, 0.0
    hb = BVHTree.FromPolygons([Vector(p) for p in hq["p"]], ht)
    reg = lambda uv: int(math.floor(uv[0] / 4.0)) - 16
    gv = [i for i, v_ in enumerate(out_v) if reg(v_[2]) in clip_check.GARMENT_PARTS]
    if not gv:
        return 0, 0.0
    lim = HEAD_GUARD_REACH * S
    lift = {}
    for i in gv:
        p = Vector(out_v[i][0])
        loc, nrm, _, d = hb.find_nearest(p, lim)
        if loc is not None:
            sd = (p - loc).dot(nrm)
            if sd < HEAD_CLEAR * S:
                lift[i] = nrm * (HEAD_CLEAR * S - sd)
    # (2): the garment's surface as written
    gi = {i: k for k, i in enumerate(gv)}
    tris = []
    for k in range(0, len(OUT_I_NOW), 3):
        a, b, c = OUT_I_NOW[k:k + 3]
        if a in gi and b in gi and c in gi:
            tris.append([gi[a], gi[b], gi[c]])
    gp = [Vector(out_v[i][0]) for i in gv]
    gt = BVHTree.FromPolygons(gp, tris) if tris else None
    kg = kdtree.KDTree(len(gp))
    for k, p in enumerate(gp):
        kg.insert(p, k)
    kg.balance()
    for h in np.where(hs)[0]:
        if gt is None:
            break
        p, n = Vector(hq["p"][h]), Vector(hq["n"][h]).normalized()
        hit = gt.ray_cast(p, -n, 0.02 * S)
        if hit[0] is None or hit[1].dot(n) < 0.2:
            continue
        need = hit[3] + HEAD_CLEAR * S
        for q_, k, d in kg.find_range(p, lim):
            f = (1.0 - d / lim) ** 2
            l_ = n * (need * f)
            i = gv[k]
            if i not in lift or l_.length > lift[i].length:
                lift[i] = l_
    most = 0.0
    for i, l_ in lift.items():
        co, n_, uv, b_, w_ = out_v[i]
        out_v[i] = (tuple(Vector(co) + l_), n_, uv, b_, w_)
        most = max(most, l_.length)
    return len(lift), most / S


# ================================================================== SWAY (2026-12-09, agent sway; docs/ARCHITECTURE.md "Sway";
# engine/sway.h). Loose cloth and long hair are carried by SPRING BONES: chains of joints the engine simulates for the people
# near the eye and lays on the body's own skinning for everybody else. The cook finds what hangs free, lays the chains down
# it and skins its vertices to them:
#   - A SKIRT (a dress, a skirt, an apron with its ties): a garment with cloth BETWEEN the legs - vertices under the crotch
#     that are one piece from leg to leg (trousers' legs are two). Free from just above the hip joints down, more with every
#     centimetre of the first SWAY band; chains every 36 degrees round the hips where there is cloth, a joint every ~13 cm.
#   - A HEM (a T-shirt, a shirt worn out, a hoodie): a top whose lower edge hangs over the trousers AND stands off what is
#     under it (median gap over 1.2 cm in its lowest 6 cm) or hangs 10 cm and more over them (a long T-shirt); a fitted top
#     stays rigid. One or two short bones per chain.
#   - HAIR: the cards (and the far helmet) below the head joint - what lies on the neck, the shoulders and the back; a pony
#     tail is the chain(s) at the back. Short hair has nothing there and gets no chains.
#   game.json "sway": {"<part of a material's name>": "skirt" | "hem" | "off"} overrules the garment's kind; "hair_sway": false.
# A chain joint remembers the joints the cloth there rode on (the mean of its vertices' weights): that is its TARGET, where
# the rigid skinning had it. A free vertex is skinned to the bones of the two chains it lies between (by its angle round
# the body) and to the two along it, times its free weight; what is left stays on its old joints; the four largest kept.
# Rows 96 .. 127 are an outfit's chain bones, 128 .. 151 the hair's (kSkinBones 152); a file's bone table is only made
# longer when its vertices use them - every other file comes out byte for byte as before. The chains themselves:
# mh_<who>_body[_<outfit>].sway, mh_<who>_hair.sway (text). --no-sway: nothing of this.
SWAY_OFF = "--no-sway" in FLAGS
SWAY_FIRST = {"body": 96, "hair": 128}
SWAY_ROOM = {"body": 32, "hair": 24}
SWAY_KIND = {  # sectors round the axis, a bone's length, bones at most, the band the free weight rises over (model m); the engine's numbers
    "skirt": dict(sectors=10, seg=0.13, levels=3, band=0.07, stiff=38.0, zeta=0.30, wind=0.7, limit=0.22, radius=0.030, caps=61441),   # hips, thighs, shins
    "hem":   dict(sectors=8, seg=0.10, levels=2, band=0.05, stiff=55.0, zeta=0.35, wind=0.6, limit=0.09, radius=0.010, caps=12291),    # hips, belly, thighs
    "hair":  dict(sectors=8, seg=0.09, levels=3, band=0.05, min_len=0.07, stiff=28.0, zeta=0.26, wind=0.8, limit=0.20, radius=0.015, caps=60),       # chest, shoulders, neck, head
}
SWAY_STIFF_WORDS = ("sweater", "hoodie", "jacket", "vest", "valvet")      # (tops whose hem is a ribbed band or stiff cloth: never a free hem)
SWAY_CHAINS = {"body": [], "hair": []}          # what goes into the .sway files
SWAY_SPECS = {}                                 # part key -> its chains and how its vertices are bound (made at the first level), or False
_LEG = [set(), set()]
_ARM = set()
for _n, _r in list(CI.items()) + list(EI.items()):
    _l = _n.lower()
    for _k, _side in enumerate((("left", "_l"), ("right", "_r"))):
        if (_l.startswith(_side[0]) or _l.endswith(_side[1])) and any(w in _l for w in ("upleg", "leg", "foot", "toe", "thigh", "calf")):
            _LEG[_k].add(_r)
    if any(w in _l for w in ("arm", "hand", "metacarpal")) and "shoulder" not in _l:
        _ARM.add(_r)


def _wsum(bw, rows):
    return sum(w for b, w in zip(bw[0], bw[1]) if b in rows) / 255.0


def sway_kind(obj, me, mw, P, vw, others):
    """What of a garment hangs free: ("skirt" | "hem", the height it is held at), or None."""
    names = " ".join(s.material.name.lower() for s in obj.material_slots if s.material)
    forced = next((v for k, v in (GAME.get("sway") or {}).items() if k.lower() in names), None)
    if forced == "off" or any(w in names for w in SHOE_WORDS):
        return None
    hip = G[CI["LeftUpLeg"]].y
    crotch = hip - 0.085
    trunk = [i for i in range(len(P)) if _wsum(vw[i], _ARM) < 0.3]
    if len(trunk) < 30:
        return None
    ys = np.array([P[i].y for i in trunk])
    low, top = float(np.percentile(ys, 2)), float(np.percentile(ys, 99))
    # cloth BETWEEN the legs: under the crotch a skirt is one piece that reaches from one leg to the other; trousers' and
    # shorts' legs are two pieces there (cut at that height, by the mesh's own edges)
    cut = {i for i in trunk if P[i].y < crotch - 0.06}
    root = {i: i for i in cut}
    def find(i):
        while root[i] != i:
            root[i] = root[root[i]]; i = root[i]
        return i
    for e in me.edges:
        a, b = e.vertices
        if a in cut and b in cut:
            root[find(a)] = find(b)
    comp = {}
    for i in cut:
        comp.setdefault(find(i), []).append(P[i].x - G[CI["Hips"]].x)
    both = max((len(xs) for xs in comp.values() if min(xs) < -0.04 and max(xs) > 0.04), default=0)
    if forced == "skirt" or (forced is None and both >= 6):
        hold = min(hip + 0.03, top - 0.03)
        log(f"  sway: {obj.name} is a skirt ({both} vertices in one piece under the crotch, from leg to leg): free below {hold / S:.3f} m, down to {low / S:.3f} m")
        return ("skirt", hold) if hold - low > 0.06 else None
    if forced != "hem" and (any(w in names for w in BOTTOM_WORDS) or both or low < crotch - 0.10 or top < G[CI["Spine1"]].y):
        log(f"  sway: {obj.name}: trousers / shorts ({low / S:.3f} .. {top / S:.3f} m, crotch {crotch / S:.3f}) - rigid")
        return None                             # (trousers, shorts; anything that is not a top)
    if forced != "hem" and any(w in names for w in SWAY_STIFF_WORDS):
        log(f"  sway: {obj.name}: a ribbed or stiff hem (sweater, hoodie, jacket, vest) - rigid")
        return None
    tucked = any(k.lower() in names for k in (GAME.get("tuck") or {})) or any(
        k.lower() in names and any(b in w.lower() for w in ws for b in BOTTOM_WORDS) for k, ws in (GAME.get("under") or {}).items())
    if forced != "hem" and tucked:
        log(f"  sway: {obj.name}: a top tucked into the trousers (game.json tuck / under) - rigid")
        return None
    wt = waist_top()
    if forced != "hem" and (wt > 1e8 or low > wt - 0.04):
        log(f"  sway: {obj.name}: a top tucked in or ending above the trousers - rigid")
        return None                             # (tucked in, or cropped above the trousers)
    # its lowest 6 cm against what is under it (the other garments and the body, blender metres)
    from mathutils.bvhtree import BVHTree
    vs, ps = [], []
    for o in list(others or []) + [BODY[1]]:
        if o is obj:
            continue
        ev = o.evaluated_get(dg); m2 = ev.to_mesh(); w2 = o.matrix_world
        base = len(vs)
        vs += [w2 @ v.co for v in m2.vertices]
        ps += [[base + i for i in p.vertices] for p in m2.polygons]
        ev.to_mesh_clear()
    tree = BVHTree.FromPolygons(vs, ps) if ps else None
    over_tree = cover_tree([o for o in (others or []) if o is not obj], BOTTOM_WORDS)      # (the trousers / shorts / skirt alone: is the hem INSIDE them)
    gaps, under, band_n = [], 0, 0
    nm_ = mw.to_3x3().inverted().transposed()
    for i in trunk:
        if P[i].y < low + 0.06 and tree is not None:
            pw = mw @ me.vertices[i].co
            hit = tree.find_nearest(pw)
            if hit[0] is not None:
                gaps.append(hit[3])
            n_ = (nm_ @ me.vertices[i].normal).normalized()
            band_n += 1
            under += over_tree is not None and over_tree.ray_cast(pw + n_ * 0.002, n_, 0.20)[0] is not None
    if forced != "hem" and band_n and under > 0.6 * band_n:
        log(f"  sway: {obj.name}: a top whose lower edge is worn INSIDE the trousers ({under} of {band_n} hem vertices covered) - rigid")
        return None
    gap = float(np.median(gaps)) if gaps else 0.0
    hold = min(max(low + 0.14, hip + 0.03), (wt if wt < 1e8 else low + 0.14) + 0.02)      # (a long one: from the hips down)
    loose = forced == "hem" or gap >= 0.012 or wt - low >= 0.10 * S      # (a long T-shirt - 10 cm and more over the shorts - is cut loose whatever the build's fit says: a "T-shirt dress")
    log(f"  sway: {obj.name} is a top with its hem {(wt - low) / S * 100:.0f} cm over the trousers, {gap * 100:.1f} cm off what is under it: " + ("a free hem" if loose else "fitted - rigid"))
    return ("hem", hold) if loose and hold - low > 0.05 else None


def sway_build(key, kind, hold, P, vw, axis, free_ok):
    """The chains of one part (at its first level). P: rest positions, vw: (bones, weights) per vertex; axis: (x, z) the
    sectors turn about; free_ok(i): may vertex i hang free. Returns the spec sway_bind reads, or False."""
    K = SWAY_KIND[kind]
    room = SWAY_ROOM[key[0]] - sum(c["bones"] for c in SWAY_CHAINS[key[0]])
    idx = [i for i in range(len(P)) if free_ok(i) and P[i].y < hold + 0.03]
    if len(idx) < 12 or room < 1:
        return False
    for sectors, levels in [(K["sectors"], l) for l in range(K["levels"], 0, -1)] + [(K["sectors"] // 2, 1)]:
        width = 2.0 * math.pi / sectors
        ang = {i: math.atan2(P[i].x - axis[0], P[i].z - axis[1]) % (2.0 * math.pi) for i in idx}
        chains = []
        for s in range(sectors):
            mid = (s + 0.5) * width
            mine = [i for i in idx if abs((ang[i] - mid + math.pi) % (2.0 * math.pi) - math.pi) <= width * 0.5]
            below = [i for i in mine if P[i].y < hold - 0.01]
            if len(below) < 5:
                continue
            low = float(np.percentile([P[i].y for i in below], 3))
            length = hold - low
            if length < K.get("min_len", 0.045):
                continue
            n = max(1, min(levels, int(round(length / K["seg"]))))
            pts = []
            for k in range(n + 1):
                y = hold - length * k / n
                half = max(length / n * 0.5, 0.02)
                near = [i for i in mine if abs(P[i].y - y) <= half] or sorted(mine, key=lambda i: abs(P[i].y - y))[:6]
                c = sum((P[i] for i in near), Vector()) / len(near)
                c.y = y
                acc = {}
                for i in near:
                    for b, w in zip(*vw[i]):
                        if w:
                            acc[b] = acc.get(b, 0.0) + w
                ws = sorted(((w, b) for b, w in acc.items()), reverse=True)[:4]
                tot = sum(w for w, _ in ws)
                pts.append((c, [(b, w / tot) for w, b in ws]))
            chains.append(dict(mid=mid, hold=hold, length=length, bones=n, pts=pts, kind=kind))
        if chains and sum(c["bones"] for c in chains) <= room:
            break
    else:
        return False
    row = SWAY_FIRST[key[0]] + sum(c["bones"] for c in SWAY_CHAINS[key[0]])
    for c in chains:
        c["row"] = row
        row += c["bones"]
    SWAY_CHAINS[key[0]] += chains
    log(f"  sway: {key[0]} {kind}: {len(chains)} chains, {sum(c['bones'] for c in chains)} bones (rows {chains[0]['row']} .. {row - 1}), "
        f"{sum(1 for i in idx if P[i].y < hold)} free vertices at the first level, the longest {max(c['length'] for c in chains) / S * 100:.0f} cm")
    return dict(kind=kind, hold=hold, axis=axis, chains=chains, width=2.0 * math.pi / sectors, band=K["band"])


def sway_bind(spec, p, bw):
    """A vertex's (bones, weights) with its share of the chains' bones; None when it does not hang free."""
    d = spec["hold"] - p.y
    if d <= 0.0:
        return None
    f = min(d / spec["band"], 1.0)
    f = f * f * (3.0 - 2.0 * f)
    a = math.atan2(p.x - spec["axis"][0], p.z - spec["axis"][1]) % (2.0 * math.pi)
    near = sorted(((abs((a - c["mid"] + math.pi) % (2.0 * math.pi) - math.pi), k) for k, c in enumerate(spec["chains"])))[:2]
    near = [(dist, k) for dist, k in near if dist < spec["width"] * 1.5]
    if not near:
        return None
    if len(near) == 2 and near[0][0] + near[1][0] > 1e-6:
        share = [(near[1][0] / (near[0][0] + near[1][0]), near[0][1]), (near[0][0] / (near[0][0] + near[1][0]), near[1][1])]
        if near[0][0] + near[1][0] > spec["width"] * 1.25:      # (not between them: beside the last chain of an open row - an apron's edge)
            share = [(1.0, near[0][1])]
    else:
        share = [(1.0, near[0][1])]
    acc = {}
    for b, w in zip(*bw):
        if w:
            acc[b] = acc.get(b, 0.0) + (1.0 - f) * w / 255.0
    for sc, k in share:
        c = spec["chains"][k]
        u = min(max(d / c["length"], 0.0), 1.0) * c["bones"]
        j = min(int(u), c["bones"] - 1)
        t = u - j
        if t < 0.5 and j > 0:
            parts = [(j - 1, 0.5 - t), (j, 0.5 + t)]
        elif t >= 0.5 and j < c["bones"] - 1:
            parts = [(j, 1.5 - t), (j + 1, t - 0.5)]
        else:
            parts = [(j, 1.0)]
        for jb, wb in parts:
            acc[c["row"] + jb] = acc.get(c["row"] + jb, 0.0) + f * sc * wb
    ws = sorted(((w, b) for b, w in acc.items() if w > 1e-4), reverse=True)[:4]
    return quant(ws)


def sway_part(part, obj, me, mw, vw):
    """The (bones, weights) of every vertex of a part that sways (None: as it was), or None for a part that does not."""
    if SWAY_OFF or part.sway is None:
        return None
    if part.sway[0] == "body" and all(part.role_of_slot(si) is None for si in range(max(len(obj.material_slots), 1))):
        return None                             # (a garment of the build that is not worn - MADE GARMENTS "keep")
    P = [to_rest(Vector(to_game(mw @ v.co)) * S, Vector((0.0, 1.0, 0.0)), vw[i][0], vw[i][1])[0] for i, v in enumerate(me.vertices)]
    key = part.sway
    if key not in SWAY_SPECS:
        if key[0] == "hair":
            if GAME.get("hair_sway") is False:
                SWAY_SPECS[key] = False
            else:
                h = G[CI["Head"]]
                SWAY_SPECS[key] = sway_build(key, "hair", h.y + SWAY_HAIR_HOLD, P, vw, (h.x, h.z), lambda i: True)
        else:
            k = sway_kind(obj, me, mw, P, vw, part.others)
            hp = G[CI["Hips"]]
            SWAY_SPECS[key] = sway_build(key, k[0], k[1], P, vw, (hp.x, hp.z), lambda i: _wsum(vw[i], _ARM) < 0.3) if k else False
    spec = SWAY_SPECS[key]
    if not spec:
        return None
    arm_free = key[0] == "hair"
    return [sway_bind(spec, P[i], vw[i]) if arm_free or _wsum(vw[i], _ARM) < 0.3 else None for i in range(len(P))]


SWAY_HAIR_HOLD = 0.0        # (from the head joint - the skull's base: what is below hangs on the neck and the back)


def sway_write(key, fname, out_dir=None):
    path = os.path.join(out_dir or OUT, fname)
    chains = SWAY_CHAINS[key]
    if not chains:
        if os.path.exists(path):
            os.remove(path)
        return
    with open(path, "w") as f:
        f.write("sway 1\n# chain <first row> <bones> <stiff> <zeta> <wind> <limit> <radius> <capsules>; p <rest x y z> <joint weight> x 4 (engine/sway.h)\n")
        for c in chains:
            K = SWAY_KIND[c["kind"]]
            f.write(f"chain {c['row']} {c['bones']} {K['stiff']:.1f} {K['zeta']:.2f} {K['wind']:.2f} {K['limit']:.3f} {K['radius']:.3f} {K['caps']}\n")
            for p, ws in c["pts"]:
                ws = ws + [(0, 0.0)] * (4 - len(ws))
                f.write(f"p {p.x:.5f} {p.y:.5f} {p.z:.5f} " + " ".join(f"{b} {w:.4f}" for b, w in ws) + "\n")
    log(f"{fname}: {len(chains)} chains, {sum(c['bones'] for c in chains)} bones")


def write_qchar(fname, parts, kit_level=None, out_dir=None, head_file=None):
    out_v, out_i, vmap = [], [], {}
    decs = {}
    for part in parts:                  # (every part at this level's size first: the body's fit is against the garments as written)
        obj = part.obj
        tris0 = sum(len(p.vertices) - 2 for p in obj.data.polygons)
        if part.max_tris and tris0 > part.max_tris and obj.name not in decs:      # (a garment without levels of its own, or too fine for this level: collapsed)
            dec = obj.modifiers.new("vibe_lod", "DECIMATE"); dec.decimate_type = "COLLAPSE"; dec.ratio = part.max_tris / tris0
            decs[obj.name] = (obj, dec)
    if decs:
        bpy.context.view_layer.update()
    for pi_, part in enumerate(parts):
        obj = part.obj
        drop, move, ride = None, {}, {}
        if part.fit is not None:
            drop, move, ride = body_fit(obj, *part.fit)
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
        elif part.field is not None:          # (SKIN UNDER CLOTHES: the skin's weights under the garment - a made one's only toward the head)
            vw = [quant(w) for w in field_weights(me, mw, part.field[0], vert_weights(obj, me) if part.field[1] else None)]
        else:
            vw = [quant(w) for w in vert_weights(obj, me)]
        for v, w in ride.items():               # (SKIN UNDER CLOTHES: the skin under cloth rides with it)
            vw[v] = quant(w)
        sw = sway_part(part, obj, me, mw, vw)
        cn = me.corner_normals if hasattr(me, "corner_normals") and len(me.corner_normals) else None
        folds = soften_folds(me, mw, nm) if part.rigid is None and part.others is not None else {}      # (garments, and the skin among them)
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
            if drop is not None:                # (SKIN UNDER CLOTHES: the body's cut replaces its "under" key)
                if all(drop[v] for v in poly.vertices):
                    dropped += 1
                    continue
            elif unders[mi] is not None and all(unders[mi][v] for v in poly.vertices):
                dropped += 1
                continue
            if part.cut is not None and all(part.cut(to_rest(Vector(to_game(mw @ me.vertices[v].co)) * S, Vector((0.0, 1.0, 0.0)), vw[v][0], vw[v][1])[0]) for v in poly.vertices):
                dropped += 1
                continue
            kept += 1
            ut = math.floor(sum(uvl[li].uv[0] for li in poly.loop_indices) / poly.loop_total) if uvl is not None else 0
            for li, v in zip(poly.loop_indices, poly.vertices):
                co = Vector(to_game(mw @ me.vertices[v].co + move[v] if v in move else mw @ me.vertices[v].co)) * S
                if pushes[mi] is not None:      # (an inner layer pushed in along the vertex's own normal: no crack at split normals)
                    d = pushes[mi](co)
                    if d > 0.0:
                        co = co - Vector(to_game((nm @ me.vertices[v].normal).normalized())) * (d * S)
                n = cn[li].vector if cn is not None else me.loops[li].normal
                n = Vector(to_game(folds[v] if v in folds and isinstance(role, tuple) and role[0] != "shoes" else (nm @ n).normalized()))
                co, n = to_rest(co, n, vw[v][0], vw[v][1])
                uv = place(role, uvl[li].uv if uvl is not None else (0.5, 0.5), ut)
                # (cards: one vertex per corner of the card whatever its split normals say - the shader lights them with the head
                #  shell's normal, cube_skin.vert; the split doubled the hair's vertices)
                key = (pi_, v, round(uv[0], 5), round(uv[1], 5)) if part.rigid is not None else (pi_, v, round(uv[0], 5), round(uv[1], 5), round(n.x, 3), round(n.y, 3), round(n.z, 3))
                idx = vmap.get(key)
                if idx is None:
                    idx = len(out_v); vmap[key] = idx
                    bw_ = sw[v] if sw is not None and sw[v] is not None else vw[v]
                    out_v.append((tuple(co), tuple(n), uv, bw_[0], bw_[1]))
                out_i.append(idx)
        ev.to_mesh_clear()
        log(f"  {fname}: {obj.name} tris {kept}" + (f" ({dropped} covered by an outer garment left out)" if dropped else "")
            + (f" ({len(folds)} vertices of ground-facing folds take the normals round them)" if folds and isinstance(part.role_of_slot(0), tuple) and part.role_of_slot(0)[0] != "shoes" else ""))
    for obj, dec in decs.values():
        obj.modifiers.remove(dec)
    if head_file:                   # (HEAD GUARD: the garments clear of the head's skin, in the file's frame)
        OUT_I_NOW[:] = out_i
        sys.path.insert(0, HERE)
        n_, most_ = head_guard(out_v, head_file)
        log(f"  head guard: {n_} garment vertices set out over the head's skin (most {most_ * 1000.0:.1f} mm)")
    if kit_level is not None:       # (THE SOLDIER'S KIT, mh_kit.py: the vest fitted on what was just written - skin and garments -, the helmet on the head; off duty the dog tags)
        bp = np.array([v_[0] for v_ in out_v], np.float64)
        bt = np.array(out_i, np.int64).reshape(-1, 3)
        x, y, w, h = WARD[KIT_KEY]
        pieces = []
        if UNIFORM:
            pieces += [KIT.vest(kit_level, bp, bt, G, [c_[2] for c_ in CANON], log), KIT.helmet(kit_level, HEAD_REST, CANON[CI["LeftEye"]][2].y, log)]
        if DOGTAGS and kit_level < 2:
            pieces.append(KIT.dogtags(bp, bt, G, CI, log))
        pieces = [p_ + ("own",) for p_ in pieces if p_ is not None]
        if HARDHAT:       # (the helmet's shape as a hard hat: every vertex on the steel patch of the tile, flat grey - tinted by the third colour)
            X, N_, u, row, b_, w_, tri = KIT.helmet(kit_level, HEAD_REST, CANON[CI["LeftEye"]][2].y, log)
            pieces.append((X, N_, np.full(len(X), 288.0 / 1024.0), np.full(len(X), (int(1024 * mh_kit.VEST_ROWS) + 32) / 1024.0), b_, w_, tri, "third"))
        if CAP:           # (a peaked cap, rigid on the head: mh_kit.py cap)
            pieces += KIT.cap(kit_level, HEAD_REST, CANON[CI["LeftEye"]][2].y, G, CI, log)
        if EPAULETTES:    # (shoulder boards on the cloth just written)
            pieces += KIT.epaulettes(kit_level, bp, bt, np.array([v_[3] for v_ in out_v], np.uint8), np.array([v_[4] for v_ in out_v], np.uint8), G, CI, log)
        for X, N_, u, row, b_, w_, tri, kpart in pieces:
            base = len(out_v)
            for i in range(len(X)):
                out_v.append((tuple(float(c_) for c_ in X[i]), tuple(float(c_) for c_ in N_[i]),
                              ((x + float(u[i]) * w) / WAT + 4.0 * (16 + PART[kpart]), (y + float(row[i]) * h) / WAT),
                              tuple(int(c_) for c_ in b_[i]), tuple(int(c_) for c_ in w_[i])))
            out_i += [base + int(i) for i in tri.ravel()]
    od = out_dir or OUT
    if not out_i:                   # (nothing left - hair wholly under a helmet: no file)
        if os.path.exists(os.path.join(od, fname)):
            os.remove(os.path.join(od, fname))
        log(f"{fname}: nothing to write")
        return 0, 0
    with open(os.path.join(od, fname), "wb") as f:
        table = []
        for i, (n, p, h, t) in enumerate(CANON):
            table.append((n, p, ROW_G[i]))
        for k in range(NPAD):
            table.append((f"_row{len(CANON) + k}", -1, Vector()))
        for row, name, kind, a, b, t in extras_out:
            table.append((name, a, ROW_G[row]))
        top_row = max((b_ for v_ in out_v for b_, w_ in zip(v_[3], v_[4]) if w_), default=0)
        while top_row >= len(table):               # (SWAY: the chain bones this file's vertices ride on - rows the engine works out, engine/sway.h)
            table.append((f"_sway{len(table)}", -1, Vector()))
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

# THE SOLDIER'S KIT (2026-12-08, agent army; game.json "uniform": true): the game's own vest and helmet, fitted - mh_kit.py
KIT = KIT_KEY = HEAD_REST = None
if UNIFORM or DOGTAGS or HARDHAT or CAP or EPAULETTES:
    sys.path.insert(0, HERE)
    import mh_kit
    KIT = mh_kit.Kit(REPO)
    KIT_KEY = "kit2_" + file_hash(os.path.join(REPO, "assets", "character", "soldier_atlas.jpg"))
    if KIT_KEY in REG["cells"] and os.path.exists(tile_path(KIT_KEY, False)):
        WARD[KIT_KEY] = tuple(REG["cells"][KIT_KEY])
    else:
        ward(KIT_KEY, *KIT.tile(load_px))
    _stats = dict(STATS)
    _ev = FACE[1].evaluated_get(dg); _me = _ev.to_mesh()
    _vw = [quant(w_) for w_ in vert_weights(FACE[1], _me)]
    HEAD_REST = np.array([to_rest(Vector(to_game(FACE[1].matrix_world @ v_.co)) * S, Vector((0.0, 1.0, 0.0)), _vw[i][0], _vw[i][1])[0]
                          for i, v_ in enumerate(_me.vertices)], np.float64)
    _ev.to_mesh_clear()
    STATS.update(_stats)

counts = {}
HAT_HAIR = {}
# THE BODY FOR ITS OWN EYES (2026-12-10, agent "kit"; the owner: the hero's "sweater cuff still covers the wrist"):
# --fp-cuff=<m> writes ONE more body file, mh_<who>_body_fp_lod0.qchar - the first outfit with each sleeve's end pulled back
# from the wrist by that much (the last 9 cm of the sleeve pressed together along the forearm, the cuff keeps its shape). The
# skin rules below run against the sleeve as moved: the skin under it stays 2 cm in (FIT_MARGIN), so the wrist shows skin,
# never the void. The engine draws that file for the player's own view only (player_body.cpp); nothing else is written.
FP_CUFF = float(OPT.get("--fp-cuff", 0.0))
BODY_ONLY = "--body-only" in FLAGS or FP_CUFF > 0.0      # (only the body files of the first outfit: SKIN UNDER CLOTHES is a body change)
BODY_NAME = f"mh_{WHO}_body{'_' + OUTFIT if OUTFIT else ''}" + ("_fp" if FP_CUFF > 0.0 else "")
if FP_CUFF > 0.0:
    for g in GARMENTS:
        o = lod_of(g, 1)
        if o is None:
            continue
        mw = o.matrix_world; mwi = mw.inverted()
        moved = 0
        for side in ("Left", "Right"):
            e, w_ = bind[CI[side + "ForeArm"]], bind[CI[side + "Hand"]]
            ax = (w_ - e); L = ax.length; ax = ax / L
            near = []
            for v_ in o.data.vertices:
                p_ = Vector(to_game(mw @ v_.co)) * S
                t_ = (p_ - e).dot(ax)
                if 0.3 * L < t_ < L + 0.06 and ((p_ - e) - ax * t_).length < 0.075:
                    near.append((v_, p_, L - t_))             # (how far up the forearm from the wrist)
            if not near:
                continue
            end = min(d_ for _, _, d_ in near)                # (the sleeve's end)
            span = 0.09
            for v_, p_, d_ in near:
                if d_ < end + span:
                    nd = end + FP_CUFF + (d_ - end) * (span - FP_CUFF) / span
                    q_ = (p_ - ax * (nd - d_)) / S
                    v_.co = mwi @ Vector((-q_[0], q_[2], q_[1]))
                    moved += 1
        if moved:
            log(f"fp cuff: {o.name}: {moved} sleeve vertices pulled back, the ends by {FP_CUFF * 100:.1f} cm")
STAGE = os.path.join(OUT, "_clip_stage", BODY_NAME)          # (the body files are written here first, then checked: THE CLIP RULE)
os.makedirs(STAGE, exist_ok=True)


def is_made(o):
    return any(s_.material is not None and s_.material.name.startswith("made_") for s_ in o.material_slots)


def worn(o):
    r_ = garment_roles(o)
    return any(r_(si) is not None for si in range(max(len(o.material_slots), 1)))


# game level: (body, face, garment, hair cards, brows) - the hair one level finer than stage 1 (cards LOD1: more layers)
for game_lod, (bl, fl, ol, hl, brl) in enumerate([(1, 1, 1, 1, 1), (2, 2, 2, 3, 4), (3, 3, 3, None, None)]):
    if FP_CUFF > 0.0 and game_lod > 0:         # (the own view's body: the nearest level only)
        break
    sfx = f"_lod{game_lod}"
    level = [lod_of(g, ol) for g in GARMENTS]
    worn_lv = [x for x in level if x is not None and worn(x)]
    parts = [Part(BODY[bl], lambda si: "body", others=[x for x in level if x is not None] if MADE else None,
                  fit=(worn_lv, FACE.get(fl), game_lod) if CLIP_FIX and worn_lv else None)]
    for gi_, o in enumerate(level):
        if o is not None:
            parts.append(Part(o, garment_roles(o), max_tris=(6000, 1500, 400)[game_lod], others=[x for x in level if x is not None and x is not o], sway=("body", gi_),
                              field=(skin_sources(bl, game_lod), is_made(o)) if CLIP_FIX and worn(o) and skin_sources(bl, game_lod) else None))
    if not (OUTFIT or BODY_ONLY):              # (the head first: the body's garments are set clear of it - HEAD GUARD)
        roles = FACE_ROLES[fl]
        head_parts = [Part(FACE[fl], lambda si, r=roles: face_role(r, si))]
        if brl is not None and brl in BROWS and BROW_KEY:
            head_parts.append(Part(BROWS[brl], lambda si: ("brow", BROW_KEY), rigid=CI["Head"], uv_name="LightMapUV"))
        counts[f"head{sfx}"] = write_qchar(f"mh_{WHO}_head{sfx}.qchar", head_parts)
    counts[f"body{sfx}"] = write_qchar(f"{BODY_NAME}{sfx}.qchar", parts, kit_level=game_lod if (UNIFORM or DOGTAGS or HARDHAT or CAP or EPAULETTES) else None, out_dir=STAGE,
                                       head_file=os.path.join(OUT, f"mh_{WHO}_head{sfx}.qchar") if CLIP_FIX else None)
    if OUTFIT and HAT:                         # (THE HAIR UNDER A HAT, for any outfit - 2026-12-10, agent kit: the identity's hair file less what this outfit's hat covers)
        HAT_HAIR[game_lod] = KIT.hat_hair(game_lod, os.path.join(OUT, f"mh_{WHO}_hair{sfx}.qchar"), os.path.join(OUT, f"mh_{WHO}_hair_{OUTFIT}{sfx}.qchar"), log)
    if OUTFIT or BODY_ONLY:                    # (another outfit: the body files only)
        continue
    hcut = (lambda p_, l_=game_lod: KIT.covered(l_, p_)) if UNIFORM else None
    # (2026-12-10, agent cast3: FACIAL HAIR WITHOUT SCALP CARDS - a full beard under a painted or balding cut was left out with
    #  the hair file; now the hair file is the facial hair alone, and the far level takes its coarsest cards)
    beard_only = not HAIR and bool(FACIAL_KEYS)          # (scalp cards there: as before - the far level is the helmet)
    if beard_only:
        hl_f = hl if hl is not None else 4
        cap_f = (20000, 6000, 1500)[game_lod] * 0.4
        lvf = {nm: hl_f for nm, d in FACIAL if nm in FACIAL_KEYS}
        tris = lambda o: sum(len(p.vertices) - 2 for p in o.data.polygons)
        objf = lambda nm: lod_of(dict(FACIAL)[nm], lvf[nm])
        while sum(tris(objf(nm)) for nm in lvf if objf(nm) is not None) > cap_f:
            can = [nm for nm in lvf if lvf[nm] + 1 in dict(FACIAL)[nm]]
            if not can:
                break
            lvf[max(can, key=lambda nm: tris(objf(nm)) if objf(nm) is not None else 0)] += 1
        hparts = [Part(objf(nm), lambda si, k=FACIAL_KEYS[nm]: ("hair", k), rigid=beard_weights, uv_name="UVmap_0") for nm in lvf if objf(nm) is not None]
        if hparts:
            log(f"  hair level {game_lod}: facial hair only, card levels {lvf}")
            counts[f"hair{sfx}"] = write_qchar(f"mh_{WHO}_hair{sfx}.qchar", hparts)
    elif hl is not None and hl in HAIR and HAIR_KEY:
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
        hparts = [Part(HAIR[lv[None]], lambda si: ("hair", HAIR_KEY), rigid=CI["Head"], uv_name="UVmap_0", cut=hcut, sway=("hair", 0))]
        for nm, d in FACIAL:
            o = part_obj(nm) if nm in lv else None
            if o is not None and nm in FACIAL_KEYS:
                hparts.append(Part(o, lambda si, k=FACIAL_KEYS[nm]: ("hair", k), rigid=beard_weights, uv_name="UVmap_0"))
        log(f"  hair level {game_lod}: card levels {dict((k or 'hair', v) for k, v in lv.items())}")
        counts[f"hair{sfx}"] = write_qchar(f"mh_{WHO}_hair{sfx}.qchar", hparts)
    elif HELMET is not None:
        counts[f"hair{sfx}"] = write_qchar(f"mh_{WHO}_hair{sfx}.qchar", [Part(HELMET, lambda si: ("helmet", None), rigid=CI["Head"], cut=hcut, sway=("hair", 0))])
sway_write("body", f"{BODY_NAME}.sway", out_dir=STAGE)
if not OUTFIT and not BODY_ONLY:
    sway_write("hair", f"mh_{WHO}_hair.sway")
log(f"weights: {STATS['over4']} of {STATS['verts']} vertices had more than 4 influences; weight left out: mean "
    f"{STATS['lost'] / max(STATS['over4'], 1) * 100:.1f} %, max {STATS['lost_max'] * 100:.1f} % (renormalised)")

# ------------------------------------------------------------------ THE CLIP RULE (2026-12-10, agent clip): the body files just
# written, posed through the test poses of the game's clips (clip_check.py, the rig's extra joints as written below - the
# rig is written later, so its extras are handed over here): skin in front of a garment in any pose, at any level, more
# than clip_check.limit(its skin vertices) stops the cook - the files stay in OUT/_clip_stage/<file>, the old ones in OUT.
_body_files = [f"{BODY_NAME}_lod{l}.qchar" for l in range(3)]
if "--no-clip-check" not in FLAGS and GARMENTS:
    sys.path.insert(0, HERE)
    import clip_check
    _rig = os.path.join(STAGE, f"mh_{WHO}.rig")      # (only the extra joints: what clip_check reads)
    with open(_rig, "w") as f:
        for row, name, kind, a, b, t in extras_out:
            f.write(f"extra {row} {kind} {a} {b} {t:.4f} {name}\n")
    _bad = []
    for l, fn in enumerate(_body_files):
        if not os.path.exists(os.path.join(STAGE, fn)):
            continue
        r_ = clip_check.check_body(os.path.join(STAGE, fn), _rig, os.path.join(STAGE, f"{BODY_NAME}.sway"), head=os.path.join(OUT, f"mh_{WHO}_head_lod{l}.qchar"))
        log(f"clip rule: {fn}: {r_['through']} of {r_['skin']} skin vertices in front of a garment in some test pose, {r_['ring']} more on the neck ring, {r_['head']} of the head's skin (worst: {r_['worst'][0]} in {r_['worst'][1] or '-'})")
        if r_["through"] + r_["head"] > clip_check.limit(r_["skin"]):
            _bad.append(f"{fn} {r_['through']} + head {r_['head']} (worst {r_['worst'][0]} in {r_['worst'][1]})")
    if _bad:
        msg = (f"CLIP RULE: {WHO}{'@' + OUTFIT if OUTFIT else ''}: skin comes through the clothes in the test poses: " + "; ".join(_bad) +
               f". The new files are in {STAGE}; picture: blender -b --python tools/character/clip_check.py -- {STAGE} ... --picture=<png> --pose=<clip>")
        print("[mh] ERROR", msg)
        sys.stderr.write(msg + "\n")
        with open(os.path.join(STAGE, "cook.log"), "w") as f:
            f.write("\n".join(LOG) + "\n")
        sys.exit(5)
for fn in _body_files + [f"{BODY_NAME}.sway"]:
    if os.path.exists(os.path.join(STAGE, fn)):
        os.replace(os.path.join(STAGE, fn), os.path.join(OUT, fn))
    elif fn.endswith(".sway") and os.path.exists(os.path.join(OUT, fn)):
        os.remove(os.path.join(OUT, fn))
import shutil
shutil.rmtree(STAGE, ignore_errors=True)
if not os.listdir(os.path.join(OUT, "_clip_stage")):
    os.rmdir(os.path.join(OUT, "_clip_stage"))
if BODY_ONLY:
    with open(os.path.join(OUT, f"mh_{WHO}{'_fp' if FP_CUFF > 0.0 else ''}_cook.log"), "w") as f:
        f.write("\n".join(LOG) + "\n")
    log("done (body files only)", WHO, "->", OUT)
    sys.exit(0)

# ------------------------------------------------------------------ OUTFITS (2026-12-09, agent cloth2; docs/ARCHITECTURE.md "Outfits
# as their own axis"). An identity's further outfits are body files of their own beside its first: mh_<who>_body_<outfit>_lod*.
# The list the engine reads is mh_<who>.outfits (engine/mh_people.h parse_outfits):
#     mhoutfits 1
#     own <weight>                          how often the identity's first outfit is worn (0: never - a uniform replaced)
#     outfit <name> <weight> [for <job>] [at <scene>] [hat 1] [belt 1]   then that outfit's own "tint top|bottom|third r g b ..." lines
#                                           ("hat 1": the outfit has a hat - its hair is mh_<who>_hair_<outfit>_lod*, none where no such file)
# Each cook with --outfit=<name> puts its entry in (the others stay).
if HARDHAT and "third" not in TINTS:          # (the hard hat is drawn in the third colour: white or yellow)
    TINTS["third"] = (GAME.get("palette") or {}).get("third") or "hardhat"
if CAP and "third" not in TINTS:              # (the cap's cloth: navy)
    TINTS["third"] = (GAME.get("palette") or {}).get("third") or "police_cap"
if EPAULETTES and "third" not in TINTS:       # (the bars on the shoulder boards: gold)
    TINTS["third"] = (GAME.get("palette") or {}).get("third") or "pilot_gold"
if OUTFIT:
    op = os.path.join(OUT, f"mh_{WHO}.outfits")
    own_w, ents = 1.0, {}
    if os.path.exists(op):
        cur = None
        for ln in open(op):
            w = ln.split()
            if w[:1] == ["own"]:
                own_w = float(w[1])
            elif w[:1] == ["outfit"]:
                cur = w[1]; ents[cur] = [ln.rstrip("\n")]
            elif w[:1] == ["tint"] and cur:
                ents[cur].append(ln.rstrip("\n"))
    own_w = float(GAME.get("own_weight", own_w))
    # (2026-12-09, agent cast2: game.json "for": a uniform - "medic", "worker", "police" -, worn only by who has that job; "at": a
    #  scene - "day", "bar" -, worn only there: engine/mh_people.h Outfit places / at)
    ents[OUTFIT] = [f"outfit {OUTFIT} {float(GAME.get('weight', 1.0)):.3f}" + (f" for {GAME['for']}" if GAME.get("for") else "") + (f" at {GAME['at']}" if GAME.get("at") else "") + (" hat 1" if HAT else "") + (" belt 1" if BELT else "")]
    for slot in ("top", "bottom", "third"):
        if slot in TINTS:
            ents[OUTFIT].append(f"tint {slot} " + " ".join(f"{x:.3f}" for c in PALETTES[TINTS[slot]] for x in c) + f"   # {TINTS[slot]}")
    with open(op, "w") as f:
        f.write(f"mhoutfits 1\nown {own_w:.3f}\n" + "".join("\n".join(v) + "\n" for v in ents.values()))
    json.dump(sorted(WARD), open(os.path.join(TILES, f"used_{WHO}@{OUTFIT}.json"), "w"), indent=1)
    log(f"outfit {OUTFIT} of {WHO}: " + ", ".join(f"level {k[-1]} {v[0]} vertices {v[1]} triangles" for k, v in counts.items()) + f"; {len(ents)} outfits beside its own (own weight {own_w})")
    with open(os.path.join(OUT, f"mh_{WHO}_body_{OUTFIT}_cook.log"), "w") as f:
        f.write("\n".join(LOG) + "\n")
    if "--no-pack" not in FLAGS:
        pack()
    log("done", WHO, OUTFIT, "->", OUT)
    sys.exit(0)

# ------------------------------------------------------------------ the face shapes of the heads just written (stage 4: mh_face_shapes.py)
if "--no-face" not in FLAGS:
    sys.path.insert(0, HERE)
    import mh_face_shapes
    mh_face_shapes.cook(RAW, WHO, OUT, game=GAME, tiles=TILES)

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
json.dump(sorted(WARD), open(os.path.join(TILES, f"used_{WHO}.json"), "w"), indent=1)      # (the wardrobe tiles this identity's files point at: pack --prune)
_raw = json.load(open(os.path.join(TILES, "raw.json"))) if os.path.exists(os.path.join(TILES, "raw.json")) else {}
_raw[WHO] = NAME                                # (which export this identity is made from: mh_face_shapes.py --all)
json.dump(_raw, open(os.path.join(TILES, "raw.json"), "w"), indent=1)
with open(os.path.join(OUT, f"mh_{WHO}_cook.log"), "w") as f:
    f.write("\n".join(LOG) + "\n")
if "--no-pack" not in FLAGS:
    pack()
log("done", WHO, "->", OUT)
