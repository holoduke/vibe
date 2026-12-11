"""MetaHuman faces (stage 4): the face shapes of a cooked MetaHuman head, from its own rig.

    <python with numpy> tools/character/mh_face_shapes.py <raw dir> <who> [<out dir>]
    <python with numpy> tools/character/mh_face_shapes.py --all <raw root> [<out dir>]      (every identity in cast.txt)
      Blender's own python will do: "C:/Program Files/Blender Foundation/Blender 5.3/5.3/python/bin/python.exe".
      make_mh_people.py calls cook() itself after it wrote a person's head files (its --no-face flag skips it).

Needs mh_face_bake (tools/character/mh_face_bake, built against OpenRigLogic; VIBE_MH_FACE_BAKE = its exe) and, next to
the raw exports, _archetype/arkit_mapping.json (the UE mapping pose's curves: which rig controls make each face unit).

What it does, per identity and game level 0 / 1 (= the head DNA's LOD 3 / 5, the levels make_mh_people.py cooks):
  1. the rig's poses: for each of the 52 face units the rig's raw controls as the mapping pose sets them (mouthClose: the
     lips together over an open jaw, less the open jaw), tongueOut and the 16 tongue weights from the rig's tongue controls;
     mh_face_bake evaluates them with RigLogic (joints, PSD correctives) and skins every mesh of that LOD;
  2. each vertex of the cooked head (mh_<who>_head_lod<n>.qchar: head skin, teeth, eyes, lashes) is found in the DNA's mesh
     of its part (the same vertices, moved into the game's axes and size: the fit is checked); the brows' cards (a groom,
     not in the DNA) take the mean move of the skin under them;
  3. per unit the position delta (and the normal turned as the cooked mesh's own triangles turn) -> the QFM1 section of engine/face_morph_data.h,
     written ALONE as mh_<who>_head_lod<n>.qfm (the .qchar is left as it is).
  4. THE MOUTH'S INSIDE (material 17, people.glsl people_in_mouth): its depth goes into the head file's normals' length
     (1 + 4c, as make_people.py mouth_cavity does for the old heads) - the one change made to the .qchar.
  Stage 5 (2026-12-08): the weak units stronger for everybody (KEY_GAIN), four pair correctives (PAIRS: weights 68 .. 71), and
  the facial-hair cards of the hair file bound to the skin they grow from (mh_beard.py -> mh_<who>_hair_lod<n>.qfb).
Licence: MetaHuman files never enter git, and nothing here is used to train or test an AI (docs/ARCHITECTURE.md).
"""
import os, sys, json, struct, subprocess, glob
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import mh_beard
REPO = os.path.normpath(os.path.join(HERE, "..", ".."))
BAKE = os.environ.get("VIBE_MH_FACE_BAKE", "C:/Users/gillis/dev/mh_project/tools/mh_face_bake_build/Release/mh_face_bake.exe")

# the game's 52 face units (engine/face_morph_data.h kKeyNames) and 16 tongue weights (engine/face_curve.h kTongueNames)
KEYS = ["eyeBlinkLeft", "eyeLookDownLeft", "eyeLookInLeft", "eyeLookOutLeft", "eyeLookUpLeft", "eyeSquintLeft", "eyeWideLeft",
        "eyeBlinkRight", "eyeLookDownRight", "eyeLookInRight", "eyeLookOutRight", "eyeLookUpRight", "eyeSquintRight", "eyeWideRight",
        "jawForward", "jawLeft", "jawRight", "jawOpen", "mouthClose", "mouthFunnel", "mouthPucker", "mouthLeft", "mouthRight",
        "mouthSmileLeft", "mouthSmileRight", "mouthFrownLeft", "mouthFrownRight", "mouthDimpleLeft", "mouthDimpleRight",
        "mouthStretchLeft", "mouthStretchRight", "mouthRollLower", "mouthRollUpper", "mouthShrugLower", "mouthShrugUpper",
        "mouthPressLeft", "mouthPressRight", "mouthLowerDownLeft", "mouthLowerDownRight", "mouthUpperUpLeft", "mouthUpperUpRight",
        "browDownLeft", "browDownRight", "browInnerUp", "browOuterUpLeft", "browOuterUpRight", "cheekPuff", "cheekSquintLeft",
        "cheekSquintRight", "noseSneerLeft", "noseSneerRight", "tongueOut"]
# the tongue weights -> the rig's tongue controls (CTRL_expressions.tongue*)
TONGUE = {"tongueTipUp": {"tongueTipUp": 1}, "tongueTipDown": {"tongueTipDown": 1}, "tongueTipLeft": {"tongueTipLeft": 1},
          "tongueTipRight": {"tongueTipRight": 1}, "tongueRollUp": {"tongueBendUp": 1}, "tongueRollDown": {"tongueBendDown": 1},
          "tongueRollLeft": {"tongueTwistLeft": 1}, "tongueRollRight": {"tongueTwistRight": 1}, "tongueUp": {"tongueUp": 1},
          "tongueDown": {"tongueDown": 1}, "tongueLeft": {"tongueLeft": 1}, "tongueRight": {"tongueRight": 1},
          "tongueIn": {"tongueIn": 1}, "tongueStretch": {"tongueOut": 0.6, "tongueNarrow": 0.5}, "tongueWide": {"tongueWide": 1},
          "tongueNarrow": {"tongueNarrow": 1}}
LIPS_TOGETHER = {f"mouthLipsTogether{s}": 1 for s in ("UL", "UR", "DL", "DR")}
# STRENGTH (stage 5, 2026-12-08). The mapping pose already sets each unit's controls to the rig's full range (1.0), and yet
# some units read mild against the old heads (tools/character/make_people.py KEY_GAIN, measured as the mean of each unit's
# largest 0.5 % of moves over all heads): smile 20 mm vs 26, frown 8.5 vs 10, brows down 7 vs 10.5, cheek squint 6 vs 11,
# lips rolled in 6.5 vs 10. The same gain for every person (the rig's position delta x gain; the normals follow the moved mesh):
KEY_GAIN = {"mouthSmileLeft": 1.3, "mouthSmileRight": 1.3, "mouthFrownLeft": 1.25, "mouthFrownRight": 1.25,
            "browDownLeft": 1.35, "browDownRight": 1.35, "cheekSquintLeft": 1.5, "cheekSquintRight": 1.5,
            "mouthRollLower": 1.3, "mouthRollUpper": 1.3, "eyeSquintLeft": 1.15, "eyeSquintRight": 1.15, "browInnerUp": 1.1}
# PAIR CORRECTIVES (stage 5): the rig's own result for two units at once, less the two alone - weights 68 .. 71 of the face,
# the product of the two units' weights at run time (engine/face_morph_data.h pair_weights). The four with the largest
# corrections in speech (measured on the man, DNA LOD 3): jawOpen + mouthPucker 17 mm, mouthFunnel + mouthPucker 13 mm,
# mouthSmile + mouthStretch 12 mm a side (jaw + smile 3 mm, smile + squint 0.2 - 2.5 mm: left out).
PAIRS = [("jawOpen", "mouthPucker"), ("mouthFunnel", "mouthPucker"), ("mouthSmileLeft", "mouthStretchLeft"),
         ("mouthSmileRight", "mouthStretchRight")]
PAIR_NAMES = ["pair_jawOpen_mouthPucker", "pair_mouthFunnel_mouthPucker", "pair_smileL_stretchL", "pair_smileR_stretchR"]   # (face_morph_data.h kPairNames: a key name is at most 31 characters)
# game level -> the head DNA's LOD (make_mh_people.py: level 0 = face FBX LOD1 = DNA LOD3, level 1 = DNA LOD5)
LEVELS = {0: 3, 1: 5}
# cooked parts (make_mh_people.py PART) -> the DNA meshes they came from
PART_MESH = {0: ("head",), 7: ("teeth",), 6: ("eyeLeft", "eyeRight"), 8: ("eyelashes",)}
BROW_PART = 5
TURN_MOST = np.radians(20.0)     # (a unit turns a skin normal by 20 degrees at most - own_normal_deltas)
# A PERSON'S OWN TUNING (2026-12-10, agent "left"; game.json "face": {...}, read by cook() from the person's game file).
# The bartender's smile read older than she is: the smile's gain (x1.3) and the cheek squint's (x1.5) pushed the cheek up
# into a deep fold beside the nose and the mouth, and the fold's vertices turned up to the 20-degree cap - a dark crease.
#   "gain":   {unit: factor}  multiplies KEY_GAIN for this person (1: as everybody);
#   "soften": passes          the units of SOFT_KEYS have their move evened out over the skin round each vertex, that many
#                             passes (vertices welded across uv seams) - the cheek rises as one soft mass instead of a crease;
#                             the largest moves (the mouth's corners, more than ~55 % of the unit's most) are kept as they are;
#   "turn_most": degrees      the normal's cap for this person's skin (own_normal_deltas).
SOFT_KEYS = ("mouthSmileLeft", "mouthSmileRight", "cheekSquintLeft", "cheekSquintRight", "eyeSquintLeft", "eyeSquintRight",
             "mouthDimpleLeft", "mouthDimpleRight", "pair_smileL_stretchL", "pair_smileR_stretchR")


def soften_deltas(tri, part, gp, keys, D, passes):
    """Each unit of SOFT_KEYS: its skin deltas evened out with their welded neighbours' (half a step a pass), weighted so the
    unit's largest moves stay. Returns how much the deepest fold (largest change of a delta) was evened, in mm."""
    if passes <= 0:
        return 0.0
    _, w = np.unique(np.column_stack([part, np.round(gp * 1e5)]).astype(np.int64), axis=0, return_inverse=True)
    w = w.reshape(-1)
    nw = int(w.max()) + 1
    tw = w[tri]
    ea = np.concatenate([tw[:, 0], tw[:, 1], tw[:, 2]]); eb = np.concatenate([tw[:, 1], tw[:, 2], tw[:, 0]])
    skin_w = np.zeros(nw, bool); skin_w[w[part == 0]] = True
    keep = skin_w[ea] & skin_w[eb]
    ea, eb = ea[keep], eb[keep]
    deg = np.bincount(ea, minlength=nw) + np.bincount(eb, minlength=nw)
    most = 0.0
    for k in SOFT_KEYS:
        if k not in keys:
            continue
        i = keys.index(k)
        dw = np.zeros((nw, 3)); np.add.at(dw, w, D[i]); dw /= np.maximum(np.bincount(w, minlength=nw), 1)[:, None]
        mag = np.linalg.norm(dw, axis=1)
        if mag.max() < 1e-6:
            continue
        rel = mag / mag.max()
        a = 0.5 * np.clip(1.0 - (rel - 0.35) / 0.20, 0.0, 1.0) * skin_w * (deg > 0)
        d0 = dw.copy()
        for _ in range(passes):
            acc = np.zeros_like(dw); np.add.at(acc, ea, dw[eb]); np.add.at(acc, eb, dw[ea])
            mean = acc / np.maximum(deg, 1)[:, None]
            dw = dw + a[:, None] * (mean - dw)
        most = max(most, float(np.linalg.norm(dw - d0, axis=1).max()))
        sk = part == 0
        D[i, sk] = dw[w[sk]]
    return most * 1000.0
EPS_P = 1e-4          # (model metres: a delta under 0.1 mm and a normal turn under ~0.6 degrees is left out: -24 % entries)
EPS_N = 1e-2


def log(*a):
    print("[mh_face]", *a, flush=True)


# ------------------------------------------------------------------ the poses
def poses_from_mapping(mapping_path):
    """[(name, {control: value}, minus)] - minus: the pose whose result is taken off (mouthClose: the open jaw)."""
    m = json.load(open(mapping_path))
    names, curves = m["pose_names"], m["curves"]
    ctrl = {k[len("ctrl_expressions_"):]: v for k, v in curves.items() if k.startswith("ctrl_expressions_")}
    out = [("neutral", {}, None)]
    for key in KEYS:
        if key == "mouthClose":
            continue
        pose = key[0].upper() + key[1:]
        if pose not in names:
            log("the mapping has no pose", pose); continue
        f = names.index(pose)
        c = {}
        for n, v in ctrl.items():
            if f < len(v) and abs(v[f] - v[0]) > 0.05 and ("tongue" not in n or key == "tongueOut"):     # (the curves' tiny leaks into the next poses are left out)
                c["CTRL_expressions_" + n] = round(v[f], 4)
        out.append((key, c, None))
    jaw = dict(next(c for n, c, _ in out if n == "jawOpen"))
    out.append(("_jawOpen", jaw, None))
    close = dict(jaw)
    close.update({"CTRL_expressions_" + k: v for k, v in LIPS_TOGETHER.items()})
    out.append(("mouthClose", close, "_jawOpen"))
    for k, c in TONGUE.items():
        out.append((k, {"CTRL_expressions_" + n: v for n, v in c.items()}, None))
    have = {n: c for n, c, _ in out}
    for (a, b), name in zip(PAIRS, PAIR_NAMES):      # (both units' controls, summed and held in the rig's range)
        c = dict(have[a])
        for k, v in have[b].items():
            c[k] = round(min(c.get(k, 0.0) + v, 1.0), 4)
        out.append((name, c, None))
    return out


def run_bake(dna, lod, poses, work):
    pf = os.path.join(work, f"poses_{lod}.txt")
    with open(pf, "w") as f:
        for n, c, _ in poses:
            f.write(n + "".join(f" {k}:{v}" for k, v in c.items()) + "\n")
    out = os.path.join(work, f"bake_{lod}.bin")
    r = subprocess.run([BAKE, dna, str(lod), pf, out], capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError(f"mh_face_bake failed: {r.stderr}")
    for line in r.stderr.splitlines():
        if "no raw control" in line or "largest change" in line:
            log(line)
    return read_bake(out)


def read_bake(path):
    b = open(path, "rb").read()
    assert b[:4] == b"MHFB", path
    o = 4

    def u(n):
        nonlocal o
        v = struct.unpack_from(f"<{n}I", b, o); o += 4 * n; return v

    def nm():
        nonlocal o
        s = b[o:o + 48].split(b"\0")[0].decode(); o += 48; return s
    ver, lod, nmesh, npose, nj = u(5)
    poses = [nm() for _ in range(npose)]
    joints = {}
    for _ in range(nj):
        n = nm(); joints[n] = np.frombuffer(b, "<f4", 3, o).astype(np.float64); o += 12
    meshes = {}
    for _ in range(nmesh):
        n = nm(); nv, nt = u(2)
        neu = np.frombuffer(b, "<f4", nv * 3, o).reshape(-1, 3).astype(np.float64); o += nv * 12
        tri = np.frombuffer(b, "<u4", nt * 3, o).reshape(-1, 3).astype(np.int64); o += nt * 12
        nl, = u(1)
        lay = np.frombuffer(b, np.dtype([("p", "<u4"), ("uv", "<f4", 2)]), nl, o).copy(); o += nl * 12
        pos = np.frombuffer(b, "<f4", npose * nv * 3, o).reshape(npose, nv, 3).astype(np.float64); o += npose * nv * 12
        meshes[n.split("_lod")[0]] = dict(neu=neu, tri=tri, pos=pos, lay=lay)
    return dict(poses=poses, joints=joints, meshes=meshes)


# ------------------------------------------------------------------ the cooked head
def read_qchar(path):
    b = open(path, "rb").read()
    magic, nb, nv, ni = struct.unpack_from("<4sIII", b, 0)
    assert magic == b"QCH1", path
    vo = 16 + nb * 60
    dt = np.dtype([("p", "<f4", 3), ("n", "<f4", 3), ("uv", "<f4", 2), ("b", "u1", 4), ("w", "u1", 4)])
    v = np.frombuffer(b, dt, nv, vo).copy()
    end = vo + nv * 40 + ni * 4
    return dict(bytes=b, nb=nb, nv=nv, ni=ni, vo=vo, v=v, tail=len(b) - end,
                idx=np.frombuffer(b, "<u4", ni, vo + nv * 40).astype(np.int64).reshape(-1, 3))


def nearest(a, b, chunk=2048):
    """for each row of a: the index of the nearest row of b and the distance"""
    idx = np.empty(len(a), np.int64); dist = np.empty(len(a))
    bb = (b * b).sum(1)
    for s in range(0, len(a), chunk):
        x = a[s:s + chunk]
        d2 = (x * x).sum(1)[:, None] - 2.0 * x @ b.T + bb[None, :]
        i = d2.argmin(1)
        idx[s:s + chunk] = i
        dist[s:s + chunk] = np.sqrt(np.maximum(d2[np.arange(len(x)), i], 0.0))
    return idx, dist


def signed_perms():
    import itertools
    for p in itertools.permutations(range(3)):
        for s in itertools.product((1, -1), repeat=3):
            R = np.zeros((3, 3))
            for r in range(3):
                R[r, p[r]] = s[r]
            yield R


def fit(dna_head, game_head):
    """DNA (cm, its axes) -> the game's model (metres, scaled to the canonical eye height): g = s R d + t"""
    gq = np.unique(np.round(game_head, 6), axis=0)
    cd, cg = dna_head.mean(0), gq.mean(0)
    s = np.sqrt(((gq - cg) ** 2).sum(1).mean() / ((dna_head - cd) ** 2).sum(1).mean())
    best = None
    sub = gq[:: max(len(gq) // 600, 1)]
    for R in signed_perms():
        x = s * (dna_head - cd) @ R.T + cg
        _, d = nearest(sub, x)
        if best is None or d.mean() < best[0]:
            best = (d.mean(), R)
    R = best[1]
    # (the centroids of two meshes of the same vertices agree; one step of least squares on the pairs tightens s and t)
    x = (dna_head - cd) @ R.T
    i, _ = nearest(gq, s * x + cg)
    A, B = x[i], gq
    s = ((A - A.mean(0)) * (B - B.mean(0))).sum() / ((A - A.mean(0)) ** 2).sum()
    t = B.mean(0) - s * A.mean(0) - s * (cd @ R.T)
    return s, R, t


def rotate_onto(n0, n1, v, most=None):
    """v turned by the smallest turn that takes n0 onto n1 (rows); most: by that many radians at most"""
    ax = np.cross(n0, n1)
    sn = np.linalg.norm(ax, axis=1, keepdims=True)
    cs = (n0 * n1).sum(1, keepdims=True)
    k = ax / np.maximum(sn, 1e-12)
    if most is not None:
        a = np.minimum(np.arctan2(sn, cs), most)
        sn2, cs = np.sin(a), np.cos(a)
    else:
        sn2 = sn
    out = v * cs + np.cross(k, v) * sn2 + k * (k * v).sum(1, keepdims=True) * (1.0 - cs)
    return np.where(sn > 1e-9, out, v)


# ------------------------------------------------------------------ the mouth's inside (normals' length)
def mouth_depth(q, dna, s, R, t):
    """0..1 a vertex: how deep in the mouth (people.glsl people_cavity). Skin: inside the lips' ring, behind the lips' front;
    teeth: behind the lips' front (front teeth from 0); everything else 0."""
    J = dna["joints"]
    g = lambda n: s * (J[n] @ R.T) + t
    fwd = s * (np.array([0.0, 0.0, 1.0]) @ R.T); fwd /= np.linalg.norm(fwd)        # (the DNA's +z is the face's front)
    up = s * (np.array([0.0, 1.0, 0.0]) @ R.T); up /= np.linalg.norm(up)
    cl, cr = g("FACIAL_L_LipCorner"), g("FACIAL_R_LipCorner")
    lips = [g(n) for n in J if n.startswith("FACIAL_") and ("LipUpper" in n or "LipLower" in n) and n.count("_") == 2]
    centre = 0.5 * (cl + cr)
    half_w = 0.5 * np.linalg.norm(cl - cr)
    front = max([float((p - centre) @ fwd) for p in lips] + [0.0])
    part = np.floor(q["v"]["uv"][:, 0] * 0.25).astype(int) - 16
    p = q["v"]["p"].astype(np.float64)
    rel = p - centre
    z = rel @ fwd                                  # (forward of the corners' middle)
    y = rel @ up
    side = np.cross(up, fwd)
    x = rel @ side
    behind = (front - z)                           # metres behind the lips' front
    c = np.zeros(len(p))
    # teeth, gums, tongue: by depth behind the lips' front - the front teeth ~0, the molars and the tongue's root 1
    tm = part == 7
    c[tm] = np.clip((behind[tm] - 0.012) / 0.035, 0.0, 1.0)
    # skin: the lips' inside and the mouth's bag - within the corners across, a band up and down, behind the corners, and
    # facing back or inward (not the lips' outside)
    n = q["v"]["n"].astype(np.float64)
    n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-9)
    nf = n @ fwd
    sm = (part == 0) & (np.abs(x) < half_w * 1.05) & (np.abs(y) < 0.022) & (z < 0.004) & (nf < 0.3)
    c[sm] = np.clip((0.004 - z[sm]) / 0.012, 0.0, 1.0)
    return c


# ------------------------------------------------------------------ one level of one person
def bake_level(q, dna, poses, tune=None):
    tune = tune or {}
    v = q["v"]
    part = np.floor(v["uv"][:, 0] * 0.25).astype(int) - 16
    gp = v["p"].astype(np.float64)
    gn = v["n"].astype(np.float64)
    nlen = np.linalg.norm(gn, axis=1)
    gnu = gn / np.maximum(nlen[:, None], 1e-9)
    M = dna["meshes"]
    s, R, t = fit(M["head"]["neu"], gp[part == 0])
    pose_i = {n: i for i, n in enumerate(dna["poses"])}
    keys = [k for k in KEYS] + list(TONGUE) + PAIR_NAMES
    nv = len(v)
    D = np.zeros((len(keys), nv, 3))
    found = np.zeros(nv, bool)
    worst = 0.0
    for pt, names in PART_MESH.items():
        sel = np.where(part == pt)[0]
        if not len(sel):
            continue
        neu = np.concatenate([M[n]["neu"] for n in names])
        pos = np.concatenate([M[n]["pos"] for n in names], axis=1)
        idx, dist = nearest(gp[sel], s * neu @ R.T + t)
        if pt == 0:
            # THE SKIN by its uv too: the build fitted the neck to the body, so near the neck ring the cooked skin lies up to
            # ~5 mm off the rig's (the same vertex). Its uv is the head tile's (make_mh_people.py skin_uv: u/2 + 64, 1 - v).
            uq = np.stack([(v["uv"][sel, 0] - 64.0) / 0.5, 1.0 - v["uv"][sel, 1]], 1).astype(np.float64)
            lay = M["head"]["lay"]
            best = None
            for flip in (False, True):
                luv = lay["uv"].astype(np.float64).copy()
                if flip:
                    luv[:, 1] = 1.0 - luv[:, 1]
                li, du = nearest(uq, luv)
                if best is None or np.median(du) < np.median(best[1]):
                    best = (li, du)
            li, du = best
            iuv = lay["p"][li].astype(np.int64)
            duv = np.linalg.norm(gp[sel] - (s * neu[iuv] @ R.T + t), axis=1)
            use = (du < 2e-3) & (duv < 0.012)
            # the fit again from the pairs that agree closely (the neck ring left out)
            good = use & (duv < 1e-3)
            A, B = neu[iuv[good]] @ R.T, gp[sel][good]
            s = ((A - A.mean(0)) * (B - B.mean(0))).sum() / ((A - A.mean(0)) ** 2).sum()
            t = B.mean(0) - s * A.mean(0)
            idx, dist = nearest(gp[sel], s * neu @ R.T + t)
            duv = np.linalg.norm(gp[sel] - (s * neu[iuv] @ R.T + t), axis=1)
            idx = np.where(use, iuv, idx)
            dist = np.where(use, duv, dist)
            log(f"  skin: {int(use.sum())} of {len(sel)} vertices found by uv, the rest by place; off by "
                f"{np.median(dist) * 1000:.3f} mm (median), {dist.max() * 1000:.2f} mm at most")
        worst = max(worst, float(dist.max()))
        ok = dist < (0.012 if pt == 0 else 5e-4)
        if (~ok).any():
            log(f"  part {pt}: {int((~ok).sum())} of {len(sel)} vertices not found in the rig's mesh (left unshaped)")
        sel, idx = sel[ok], idx[ok]
        found[sel] = True
        for ki, k in enumerate(keys):
            if k not in pose_i:
                continue
            d = pos[pose_i[k]] - neu
            base = poses_minus(k, poses)
            if k in PAIR_NAMES:          # (the pair's own move less its two units' - those keys come first)
                a, b = PAIRS[PAIR_NAMES.index(k)]
                ia, ib = pose_i[a], pose_i[b]
                D[ki, sel] = s * (d - (pos[ia] - neu) - (pos[ib] - neu))[idx] @ R.T
                continue
            if base is not None:
                d = d - (pos[pose_i[base]] - neu)
            D[ki, sel] = s * d[idx] @ R.T
    # brows' cards: the mean move of the nearest skin (4 vertices, by inverse distance)
    bsel = np.where(part == BROW_PART)[0]
    skin = np.where((part == 0) & found)[0]
    if len(bsel) and len(skin):
        sp = gp[skin]
        bb = (sp * sp).sum(1)
        for s0 in range(0, len(bsel), 1024):
            x = gp[bsel[s0:s0 + 1024]]
            d2 = (x * x).sum(1)[:, None] - 2.0 * x @ sp.T + bb[None, :]
            nn = np.argsort(d2, axis=1)[:, :4]
            w = 1.0 / (np.sqrt(np.maximum(np.take_along_axis(d2, nn, 1), 0.0)) + 1e-4)
            w /= w.sum(1, keepdims=True)
            D[:, bsel[s0:s0 + 1024]] = (D[:, skin[nn]] * w[None, :, :, None]).sum(2)
    for k, g in KEY_GAIN.items():          # (the units that read mild: stronger for everybody - KEY_GAIN; positions only)
        D[keys.index(k)] *= g
    for k, g in (tune.get("gain") or {}).items():      # (the person's own: game.json "face" "gain")
        if k in keys:
            D[keys.index(k)] *= float(g)
    if tune:
        mm = soften_deltas(q["idx"], part, gp, keys, D, int(tune.get("soften", 0)))
        log(f"  own face tuning: gains {tune.get('gain', {})}, soften {int(tune.get('soften', 0))} passes (a fold evened by up to {mm:.1f} mm), "
            f"normal cap {float(tune.get('turn_most', np.degrees(TURN_MOST))):.0f} degrees")
    DN = own_normal_deltas(q["idx"], part, gp, gnu, keys, D, poses, np.radians(float(tune.get("turn_most", np.degrees(TURN_MOST)))))
    return keys, D, DN, (s, R, t), worst, found


def own_normal_deltas(tri, part, gp, gnu, keys, D, poses, turn_most=TURN_MOST):
    """THE NORMAL DELTAS FROM THE COOKED MESH ITSELF (2026-12-08, agent facen). Before, a normal was turned the way the rig's
    coarser mesh turns there and the delta multiplied by the unit's gain (brown blots at the cheeks in a laugh).
    Now per unit: the area-weighted vertex normals of the cooked triangles with the (gained) positions moved, against those
    of the mesh before the move; the file's own normal is turned by that turn. A unit that sits on another (mouthClose on
    the open jaw, a pair on its two units) starts from that pose. Vertices at one place (uv seams) share a normal; brows'
    cards keep theirs (they ride on the skin).
    TURN_MOST: the exact normals alone did NOT take the blots away. In a smile the cheek beside the mouth's corner bulges
    over it and a dozen vertices there really face 35 - 50 degrees further down; at this mesh's spacing (~1 cm) each is a
    patch of skin that takes the light from below - a brown blot, where a real face has a fine crease. So a unit turns a
    SKIN normal by 20 degrees at most: the smile's lines shade softly (about 8 % of the skin's turns are held back - the
    mouth's corners, the lips' rolls, the lids); teeth, eyes and lashes turn in full."""
    _, w = np.unique(np.column_stack([part, np.round(gp * 1e5)]).astype(np.int64), axis=0, return_inverse=True)
    w = w.reshape(-1)
    tw = w[tri]
    area0 = None

    def normals(p):
        nonlocal area0
        pw = np.zeros((w.max() + 1, 3)); np.add.at(pw, w, p)
        pw /= np.bincount(w)[:, None]
        fn = np.cross(pw[tw[:, 1]] - pw[tw[:, 0]], pw[tw[:, 2]] - pw[tw[:, 0]])
        n = np.zeros_like(pw)
        for c in range(3):
            np.add.at(n, tw[:, c], fn)
        l = np.linalg.norm(n, axis=1, keepdims=True)
        if area0 is None:
            area0 = np.zeros(len(pw))
            for c in range(3):
                np.add.at(area0, tw[:, c], np.linalg.norm(fn, axis=1))
        ok = l[:, 0] > 0.2 * area0                 # (cards drawn from both sides, slivers: no normal of their own - no turn)
        return (n / np.maximum(l, 1e-20))[w], ok[w]
    ki = {k: i for i, k in enumerate(keys)}
    n_rest, ok_rest = normals(gp)
    DN = np.zeros_like(D)
    for i, k in enumerate(keys):
        if not np.any(D[i]):
            continue
        p0, n0, ok0 = gp, n_rest, ok_rest
        under = [ki[x] for x in PAIRS[PAIR_NAMES.index(k)]] if k in PAIR_NAMES else []
        base = poses_minus(k, poses)
        if base is not None and base.lstrip("_") in ki:
            under = [ki[base.lstrip("_")]]
        if under:
            p0 = gp + sum(D[j] for j in under)
            n0, ok0 = normals(p0)
        n1, ok1 = normals(p0 + D[i])
        dn = np.where((part == 0)[:, None], rotate_onto(n0, n1, gnu, turn_most), rotate_onto(n0, n1, gnu)) - gnu
        dn[~(ok0 & ok1) | (part == BROW_PART)] = 0.0
        DN[i] = dn
    return DN


def poses_minus(k, poses):
    for n, _, m in poses:
        if n == k:
            return m
    return None


def half_bits(a):
    return np.asarray(a, np.float16).view(np.uint16)


def write_qfm(path, keys, D, DN, nv):
    mag = np.linalg.norm(D, axis=2)
    magn = np.linalg.norm(DN, axis=2)
    keep = (mag > EPS_P) | (magn > EPS_N)                   # [key, vertex]
    entries = []
    off = [0]
    kv = np.argwhere(keep.T)                                # (vertex, key) pairs in vertex order
    rec = np.zeros(len(kv), np.dtype([("k", "u1"), ("z", "u1"), ("p", "<u2", 3), ("n", "<u2", 3)]))
    rec["k"] = kv[:, 1]
    rec["p"] = half_bits(D[kv[:, 1], kv[:, 0]])
    rec["n"] = half_bits(DN[kv[:, 1], kv[:, 0]])
    counts = np.bincount(kv[:, 0], minlength=nv)
    offsets = np.concatenate([[0], np.cumsum(counts)]).astype("<u4")
    with open(path, "wb") as f:
        f.write(b"QFM1")
        f.write(struct.pack("<I", len(keys)))
        for k in keys:
            f.write(struct.pack("<32s", k.encode()))
        f.write(struct.pack("<II", nv, len(rec)))
        f.write(offsets.tobytes())
        f.write(rec.tobytes())
    return len(rec), os.path.getsize(path)


def write_cavity(q, path, c):
    """the head file's normals at length 1 + 4c (people_cavity); nothing else in the file changes"""
    v = q["v"].copy()
    n = v["n"].astype(np.float64)
    n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-9)
    v["n"] = (n * (1.0 + 4.0 * c)[:, None]).astype(np.float32)
    if np.abs(v["n"] - q["v"]["n"]).max() < 1e-5:      # (cooked before: the file stays byte for byte)
        return
    b = bytearray(q["bytes"])
    b[q["vo"]:q["vo"] + q["nv"] * 40] = v.tobytes()
    open(path, "wb").write(bytes(b))


# ------------------------------------------------------------------ one person
def cook(raw, who, out=None, work=None, game=None, tiles=None):
    out = out or os.path.join(REPO, "assets", "people_mh")
    if game is None:                                   # (the person's game file beside the export: its "face" tuning)
        gp_ = os.path.join(raw, "game.json")
        game = json.load(open(gp_)) if os.path.exists(gp_) else {}
    tune = game.get("face") or {}
    name = os.path.basename(raw.rstrip("/\\"))
    dna_path = os.path.join(raw, "dcc", name, "head.dna")
    mapping = os.path.join(os.path.dirname(raw.rstrip("/\\")), "_archetype", "arkit_mapping.json")
    if not os.path.exists(dna_path) or not os.path.exists(mapping) or not os.path.exists(BAKE):
        log(f"{who}: no face shapes (needs {dna_path}, {mapping}, {BAKE})")
        return False
    work = work or os.path.join(os.path.dirname(raw.rstrip("/\\")), "_face", who)
    os.makedirs(work, exist_ok=True)
    poses = poses_from_mapping(mapping)
    for lvl, lod in LEVELS.items():
        qpath = os.path.join(out, f"mh_{who}_head_lod{lvl}.qchar")
        if not os.path.exists(qpath):
            continue
        q = read_qchar(qpath)
        if q["tail"]:
            log(f"{qpath}: {q['tail']} bytes after the indices - left as it is"); continue
        dna = run_bake(dna_path, lod, poses, work)
        keys, D, DN, (s, R, t), worst, found = bake_level(q, dna, poses, tune)
        c = mouth_depth(q, dna, s, R, t)
        DN *= (1.0 + 4.0 * c)[None, :, None]          # (the normal is that long in the file: people_cavity)
        write_cavity(q, qpath, c)
        n, size = write_qfm(os.path.join(out, f"mh_{who}_head_lod{lvl}.qfm"), keys, D, DN, q["nv"])
        # the facial-hair cards follow the skin they grow from (stage 5: mh_beard.py -> mh_<who>_hair_lod<n>.qfb)
        part = np.floor(q["v"]["uv"][:, 0] * 0.25).astype(int) - 16
        mh_beard.cook_level(os.path.join(out, f"mh_{who}_hair_lod{lvl}.qchar"), q, (part == 0) & found & (c < 0.05),
                            os.path.join(tiles or os.path.join(os.path.dirname(raw.rstrip("/\\")), "_tiles"), "wardrobe.json"),      # (cast3: the cook's own --tiles - a trial cook's facial hair has its tile there only)
                            os.path.join(out, f"mh_{who}_hair_lod{lvl}.qfb"), nearest, read_qchar, log)
        jaw = D[KEYS.index("jawOpen")]
        log(f"{who} level {lvl} (DNA LOD {lod}): {q['nv']} vertices, {n} deltas, {size / 1024:.0f} kB; fit scale {s:.5f}, "
            f"farthest match {worst * 1000:.3f} mm; jawOpen moves the chin {np.linalg.norm(jaw, axis=1).max() * 100:.1f} cm; "
            f"mouth inside {int((c > 0.08).sum())} vertices")
    return True


def raw_of(root, who):
    # (2026-12-08: the cook notes which export each identity was made from - <root>/_tiles/raw.json; a person made again
    #  under the same name has two exports whose names end alike, a soldier's two outfits one face)
    m = os.path.join(root, "_tiles", "raw.json")
    if os.path.exists(m):
        r = json.load(open(m)).get(who)
        if r and os.path.exists(os.path.join(root, r, "dcc")):
            return os.path.join(root, r)
    for d in sorted(glob.glob(os.path.join(root, "*"))):
        b = os.path.basename(d)
        if os.path.isdir(d) and (b == who or b.endswith("_" + who)) and os.path.exists(os.path.join(d, "dcc")):
            return d
    return None


if __name__ == "__main__":
    a = sys.argv[1:]
    if a and a[0] == "--all":
        root = a[1]
        out = a[2] if len(a) > 2 else os.path.join(REPO, "assets", "people_mh")
        for line in open(os.path.join(out, "cast.txt")):
            p = line.split()
            if len(p) >= 3 and p[0] == "mh":
                r = raw_of(root, p[2])
                if r:
                    cook(r, p[2], out)
                else:
                    log("no raw export for", p[2])
    else:
        cook(a[0], a[1], a[2] if len(a) > 2 else None)
