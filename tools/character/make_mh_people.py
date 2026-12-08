"""MetaHuman people for Vibe (stage 1): one exported MetaHuman -> the game's character files.

    blender -b --python tools/character/make_mh_people.py -- <raw dir> <who> [<out dir>]
      raw dir  C:/Users/gillis/dev/mh_raw/<name>   (the stage-0 export: fbx/build/<name>/<name>/..., dcc/<name>/Maps/...)
      who      the game's name for the identity: man, woman (assets/people_mh/mh_<who>_*)
      out dir  default assets/people_mh (GIT-IGNORED: MetaHuman files never enter the repo - the EULA; a release ships
               the folder when it is there, tools/release/stage.sh)

Writes (docs/ARCHITECTURE.md "MetaHuman people"):
  mh_<who>_body_lod{0,1,2}.qchar   the body's skin + the outfit (one draw), on the canonical skeleton + MetaHuman joints
  mh_<who>_head_lod{0,1,2}.qchar   head, teeth, eyes, lashes, brows
  mh_<who>_hair_lod{0,1,2}.qchar   hair cards (rigid on the head), the far helmet
  mh_<who>.rig                     the joint map: rest-frame turns of the canonical joints, the extra joints' rules
  mh_<who>_c.png, mh_<who>_n.png   the identity's texture atlas: colour (+ coverage in a), normal xy + roughness

The bone table: the soldier's 62 joints in his order (soldier_fp.qchar) AT THIS PERSON'S OWN JOINTS (MetaHuman bind
pose), 4 padding rows (62..65: the palette's look block and wounds), then the MetaHuman joints the canonical skeleton
has no joint for (spine_01, spine_05, neck_02, the twist joints, the metacarpals) - their palette rows are worked out at
pose write from the canonical pose (player_body.cpp mh_push_rows). Every other MetaHuman joint (correctives, the face's
700) is folded into the nearest joint kept. LOD pairs whose neck rings meet exactly (stage-0 facts): game LOD0 = face
FBX LOD1 (DNA head LOD3) + body LOD1, LOD1 = head LOD5 + body LOD2, LOD2 = head LOD7 + body LOD3.
"""
import bpy, bmesh, sys, os, glob, struct, math, json
import numpy as np
from mathutils import Vector, Matrix, Quaternion

argv = sys.argv[sys.argv.index("--") + 1:]
RAW = argv[0].rstrip("/\\")
WHO = argv[1]
HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.normpath(os.path.join(HERE, "..", ".."))
OUT = argv[2] if len(argv) > 2 else os.path.join(REPO, "assets", "people_mh")
SOLDIER = os.path.join(REPO, "assets", "character", "soldier_fp.qchar")
NAME = os.path.basename(RAW)
B = f"{RAW}/fbx/build/{NAME}/{NAME}"
COMMON = f"{RAW}/fbx/build/Common"
MAPS = f"{RAW}/dcc/{NAME}/Maps"
os.makedirs(OUT, exist_ok=True)
LOG = []


def log(*a):
    s = " ".join(str(x) for x in a)
    LOG.append(s)
    print("[mh]", s)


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


def lods(objs):
    out = {}
    for o in objs:
        if o.type == "MESH" and "_LOD" in o.name:
            out[int(o.name.rsplit("_LOD", 1)[1][:1])] = o
    return out


body_objs = imp(f"{B}/Body/SKM_{NAME}_BodyMesh.fbx")
face_objs = imp(f"{B}/Face/SKM_{NAME}_FaceMesh.fbx")
outfit_objs = imp(glob.glob(f"{B}/Clothing/*.fbx")[0])
BODY, FACE, OUTFIT = lods(body_objs), lods(face_objs), lods(outfit_objs)
body_arm = next(o for o in body_objs if o.type == "ARMATURE")
face_arm = next(o for o in face_objs if o.type == "ARMATURE")
hair_files = sorted(glob.glob(f"{B}/Grooms/Hair_*_CardsMesh_Group0_LOD*.fbx"))
HAIR = {}
for p in hair_files:
    HAIR[int(p[-5])] = imp(p)[0]
helmet = sorted(glob.glob(f"{B}/Grooms/Hair_*_Helmet_LOD5.fbx"))
HELMET = imp(helmet[0])[0] if helmet else None
BROWS = {}
for p in sorted(glob.glob(f"{B}/Grooms/Eyebrows_*_LOD*.fbx")):
    BROWS[int(p[-5])] = imp(p)[0]
log("lods body", sorted(BODY), "face", sorted(FACE), "outfit", sorted(OUTFIT), "hair", sorted(HAIR), "brows", sorted(BROWS), "helmet", HELMET is not None)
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
JAW_KIDS = set()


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


# ------------------------------------------------------------------ atlas (4096 x 4096, game v down: tile (x, y, w, h) in pixels from the top-left)
AT = 4096
TILES = {"head": (0, 0, 2048, 2048), "body": (2048, 0, 2048, 2048), "shirt": (0, 2048, 1024, 1024), "short": (1024, 2048, 1024, 1024),
         "hair": (2048, 2048, 1024, 1024), "brow": (3072, 2048, 1024, 512), "eyes": (0, 3072, 1024, 1024), "teeth": (1024, 3072, 512, 512),
         "lash": (1536, 3072, 512, 512), "solid": (3072, 2560, 64, 64)}
# the shader's parts (shaders/people.glsl people_mh_surface): region = 16 + 8 * slot + part
PART = {"head": 0, "body": 1, "shirt": 2, "short": 3, "hair": 4, "brow": 5, "eyes": 6, "teeth": 7, "lash": 7, "solid": 7}
SLOT = {"man": 0, "woman": 1}.get(WHO, 0)


def region_of(tile):
    return 16 + 8 * SLOT + PART[tile]


def atlas_uv(tile, uv):
    x, y, w, h = TILES[tile]
    u = min(max(uv[0], 0.0005), 0.9995)
    v = min(max(uv[1], 0.0005), 0.9995)
    return (x + u * w) / AT + 4.0 * region_of(tile), (y + (1.0 - v) * h) / AT


# ------------------------------------------------------------------ meshes
class Part:
    def __init__(self, obj, tile_of_slot, rigid=None, uv_name=None):
        self.obj, self.tile_of_slot, self.rigid, self.uv_name = obj, tile_of_slot, rigid, uv_name


def write_qchar(fname, parts):
    out_v, out_i, vmap = [], [], {}
    for pi_, part in enumerate(parts):
        obj = part.obj
        ev = obj.evaluated_get(dg)
        me = ev.to_mesh()
        bm = bmesh.new(); bm.from_mesh(me)
        bmesh.ops.triangulate(bm, faces=bm.faces[:])
        bm.to_mesh(me); bm.free()
        mw = obj.matrix_world
        nm = mw.to_3x3().inverted().transposed()
        uvl = (me.uv_layers[part.uv_name] if part.uv_name and part.uv_name in me.uv_layers else me.uv_layers.active)
        uvl = uvl.data if uvl else None
        vw = [quant([(1.0, part.rigid)]) for _ in me.vertices] if part.rigid is not None else [quant(w) for w in vert_weights(obj, me)]
        cn = me.corner_normals if hasattr(me, "corner_normals") and len(me.corner_normals) else None
        kept = 0
        for poly in me.polygons:
            tile = part.tile_of_slot(poly.material_index)
            if tile is None:
                continue
            kept += 1
            for li, v in zip(poly.loop_indices, poly.vertices):
                co = Vector(to_game(mw @ me.vertices[v].co)) * S
                n = cn[li].vector if cn is not None else me.loops[li].normal
                n = Vector(to_game((nm @ n).normalized()))
                co, n = to_rest(co, n, vw[v][0], vw[v][1])
                uv = atlas_uv(tile, uvl[li].uv if uvl is not None else (0.5, 0.5))
                key = (pi_, v, round(uv[0], 5), round(uv[1], 5), round(n.x, 3), round(n.y, 3), round(n.z, 3))
                idx = vmap.get(key)
                if idx is None:
                    idx = len(out_v); vmap[key] = idx
                    out_v.append((tuple(co), tuple(n), uv, vw[v][0], vw[v][1]))
                out_i.append(idx)
        ev.to_mesh_clear()
        log(f"  {fname}: {obj.name} tris {kept}")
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


def outfit_tile(obj):
    def f(si):
        m = obj.material_slots[si].material.name if si < len(obj.material_slots) and obj.material_slots[si].material else ""
        return "shirt" if "Shirt" in m else "short" if "Short" in m else None
    return f


# face FBX sections = DNA mesh order (stage-0 facts): LOD1 (DNA 3): head teeth eyeL eyeR eyeshell lashes eyeEdge; LOD2/3: head teeth eyeL eyeR
FACE_ROLES = {0: ["head", "teeth", None, "eyes", "eyes", None, "lash", None, None], 1: ["head", "teeth", "eyes", "eyes", None, "lash", None],
              2: ["head", "teeth", "eyes", "eyes"], 3: ["head", "teeth", "eyes", "eyes"]}
counts = {}
for game_lod, (bl, fl, ol, hl, brl) in enumerate([(1, 1, 1, 2, 2), (2, 2, 2, 4, 4), (3, 3, 3, None, None)]):
    sfx = f"_lod{game_lod}"
    counts[f"body{sfx}"] = write_qchar(f"mh_{WHO}_body{sfx}.qchar",
                                       [Part(BODY[bl], lambda si: "body"), Part(OUTFIT[ol], outfit_tile(OUTFIT[ol]))])
    roles = FACE_ROLES[fl]
    head_parts = [Part(FACE[fl], lambda si, r=roles: r[si] if si < len(r) else None)]
    if brl is not None and brl in BROWS:
        head_parts.append(Part(BROWS[brl], lambda si: "brow", rigid=CI["Head"], uv_name="LightMapUV"))
    counts[f"head{sfx}"] = write_qchar(f"mh_{WHO}_head{sfx}.qchar", head_parts)
    if hl is not None and hl in HAIR:
        counts[f"hair{sfx}"] = write_qchar(f"mh_{WHO}_hair{sfx}.qchar", [Part(HAIR[hl], lambda si: "hair", rigid=CI["Head"], uv_name="UVmap_0")])
    elif HELMET is not None:
        counts[f"hair{sfx}"] = write_qchar(f"mh_{WHO}_hair{sfx}.qchar", [Part(HELMET, lambda si: "solid", rigid=CI["Head"])])
log(f"weights: {STATS['over4']} of {STATS['verts']} vertices had more than 4 influences; weight left out: mean "
    f"{STATS['lost'] / max(STATS['over4'], 1) * 100:.1f} %, max {STATS['lost_max'] * 100:.1f} % (renormalised)")

# ------------------------------------------------------------------ the joint map
with open(os.path.join(OUT, f"mh_{WHO}.rig"), "w") as f:
    f.write("mhrig 1\n")
    f.write(f"eye_m {eye_h:.4f}\n")
    for i, q in enumerate(Q):
        f.write(f"turn {i} {q.x:.6f} {q.y:.6f} {q.z:.6f} {q.w:.6f}\n")
    for row, name, kind, a, b, t in extras_out:
        f.write(f"extra {row} {kind} {a} {b} {t:.4f} {name}\n")

# ------------------------------------------------------------------ textures
def load_px(path, size=None, color=True):
    im = bpy.data.images.load(path, check_existing=False)
    im.colorspace_settings.name = "Non-Color"           # (raw values: sRGB stays sRGB-encoded)
    if size and tuple(im.size) != tuple(size):
        im.scale(size[0], size[1])
    w, h = im.size
    a = np.empty(w * h * 4, np.float32)
    im.pixels.foreach_get(a)
    bpy.data.images.remove(im)
    return a.reshape(h, w, 4)[::-1]                     # (rows from the top)


def srgb(x):
    x = np.clip(x, 0.0, 1.0)
    return np.where(x <= 0.0031308, x * 12.92, 1.055 * np.power(x, 1.0 / 2.4) - 0.055)


C = np.zeros((AT, AT, 4), np.float32); C[..., 3] = 1.0
N = np.zeros((AT, AT, 4), np.float32); N[..., 0] = 0.5; N[..., 1] = 0.5; N[..., 2] = 0.8; N[..., 3] = 1.0


def put(img, tile, chans=slice(0, 4)):
    x, y, w, h = TILES[tile]
    img[y:y + h, x:x + w, chans] = 0
    return img[y:y + h, x:x + w]


def first(*pats):
    for p in pats:
        g = sorted(glob.glob(p))
        if g:
            return g[0]
    return None


def normal_rg(px):
    """UE normal maps are DirectX's (+y down the picture); the game's are +y up (people.glsl people_tangent_normal)."""
    return np.stack([px[..., 0], 1.0 - px[..., 1]], -1)


for tile, base, nrm, srmf in (("head", "Head_Basecolor", "Head_Normal", "Head_SRMF"), ("body", "Body_Basecolor", "Body_Normal", "Body_SRMF")):
    w, h = TILES[tile][2:]
    t = put(C, tile); t[...] = load_px(f"{MAPS}/{base}.png", (w, h)); t[..., 3] = 1.0
    n = put(N, tile)
    n[..., 0:2] = normal_rg(load_px(f"{MAPS}/{nrm}.png", (w, h)))
    s = load_px(f"{MAPS}/{srmf}.png", (w, h))
    n[..., 2] = s[..., 1]                                 # roughness (SRMF: specular, roughness, metal, flush)
    n[..., 3] = s[..., 0]                                 # specular
# the outfit: its occlusion (the colour is the person's: people.glsl), its normal map
for tile, key in (("shirt", "Shirt"), ("short", "Short")):
    w, h = TILES[tile][2:]
    mat = next((s.material.name for o in OUTFIT.values() for s in o.material_slots if s.material and key in s.material.name), "")
    shape = mat.split("DG_")[1].split("_")[0] if "DG_" in mat else "bodyShapeA"
    tex = f"{COMMON}/Optional/Clothing/DefaultGarment/ClothAssets/{shape}/Textures/DG_{shape}_{key}"
    ao = load_px(tex + "_AO.png", (w, h)) if os.path.exists(tex + "_AO.png") else np.ones((h, w, 4), np.float32)
    t = put(C, tile)
    t[..., 0:3] = srgb(0.5 * ao[..., 0:1])
    t[..., 3] = 1.0
    n = put(N, tile)
    if os.path.exists(tex + "_Normal.png"):
        n[..., 0:2] = normal_rg(load_px(tex + "_Normal.png", (w, h)))
    else:
        n[..., 0:2] = 0.5
    n[..., 2] = 0.85; n[..., 3] = 0.5
    log(f"outfit {key}: {shape}")
# hair cards: coverage (a), a shade per strand (rgb, 0.5 = the mean)
hp = first(f"{B}/Grooms/Textures/*CardsAtlas_Attribute.png")
if hp:
    w, h = TILES["hair"][2:]
    a = load_px(hp, (w, h))
    t = put(C, "hair"); t[..., 0:3] = srgb(0.5 * (0.75 + 0.5 * a[..., 1:2])); t[..., 3] = a[..., 0]
    n = put(N, "hair"); n[..., 0:2] = 0.5; n[..., 2] = 0.4; n[..., 3] = a[..., 2]
bp = first(f"{COMMON}/Optional/Grooms/GroomAssets/Eyebrows/*/*CardsAtlas_Attribute.png")
if bp:
    w, h = TILES["brow"][2:]
    a = load_px(bp, (w, h))
    t = put(C, "brow"); t[..., 0:3] = srgb(0.25); t[..., 3] = a[..., 0]
    n = put(N, "brow"); n[..., 0:2] = 0.5; n[..., 2] = 0.6; n[..., 3] = 0.5
for tile, base, nrm, rough in (("eyes", "Eyes_Color", "Eyes_Normal", 0.05), ("teeth", "Teeth_Color", "Teeth_Normal", 0.25)):
    w, h = TILES[tile][2:]
    t = put(C, tile); t[...] = load_px(f"{MAPS}/{base}.png", (w, h)); t[..., 3] = 1.0
    n = put(N, tile); n[..., 0:2] = normal_rg(load_px(f"{MAPS}/{nrm}.png", (w, h))) if os.path.exists(f"{MAPS}/{nrm}.png") else 0.5
    n[..., 2] = rough; n[..., 3] = 0.5
lp = f"{MAPS}/Eyelashes_Color.png"
if os.path.exists(lp):
    w, h = TILES["lash"][2:]
    a = load_px(lp, (w, h))
    t = put(C, "lash"); t[..., 0:3] = a[..., 0:3]; t[..., 3] = a[..., 3]
    n = put(N, "lash"); n[..., 0:2] = 0.5; n[..., 2] = 0.6; n[..., 3] = 0.5
t = put(C, "solid"); t[..., 0:3] = srgb(0.5); t[..., 3] = 1.0
n = put(N, "solid"); n[..., 0:2] = 0.5; n[..., 2] = 0.55; n[..., 3] = 0.5


def save_png(px, path):
    im = bpy.data.images.new(os.path.basename(path), AT, AT, alpha=True)
    im.colorspace_settings.name = "Non-Color"
    im.pixels.foreach_set(np.ascontiguousarray(px[::-1]).ravel())
    im.filepath_raw = path
    im.file_format = "PNG"
    im.save()
    bpy.data.images.remove(im)


save_png(C, os.path.join(OUT, f"mh_{WHO}_c.png"))
save_png(N, os.path.join(OUT, f"mh_{WHO}_n.png"))
with open(os.path.join(OUT, f"mh_{WHO}_cook.log"), "w") as f:
    f.write("\n".join(LOG) + "\n")
log("done", WHO, "->", OUT)
