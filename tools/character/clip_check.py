"""SKIN THROUGH CLOTHES: the MetaHuman cast's cooked body files posed through moments of the game's own clips, and the skin
that comes out in front of a garment counted (2026-12-10, agent "clip"; docs/ARCHITECTURE.md "Skin through clothes").

    blender -b --python tools/character/clip_check.py -- <cooked dir> [<who>[@<outfit>] ...] [--lods=0,1,2] [--detail]
                                                         [--picture=<out.png> --pose=<clip>[:<n>]]
      cooked dir  assets/people_mh or a copy (cast.txt, mh_<who>.rig, mh_<who>[.outfits], mh_<who>_body[_<outfit>]_lod<n>.qchar,
                  the .sway files)
      who         identities (default: every one of cast.txt), @<outfit> one outfit ("own" = the first)
      --detail    every pose's count
      --picture   the person in that pose, skin that comes through in red (with --pose)
    make_mh_people.py imports this file and runs check_body() on the body files it has just written (THE CLIP RULE).

Everything comes from the cooked files - exactly what the game draws: the vertices, their four joints, the rig's extra
joints (twists, the spine's and neck's between; engine/mh_people.cpp extra_rows, ported here), the spring bones of loose
cloth in their rigid mode (engine/sway.cpp targets / write_rows). The poses are tools/character/clip_poses.txt (written by
`vibe_animbench <asset> poses <out>`: the canonical skeleton's model turns and places at moments of walking, running,
sitting, the counter, arms up, bowing, talking, shrugging). A pose is put on the person's joints as body_push_pose does
(each joint carried by its parent's turn along the person's own bone); build_fit's corrections (feet, held hands, the arm
round the trunk) are left out - they move skin and cloth alike.

THROUGH: a body-skin vertex (region 17) within REACH of a garment at rest, which in a pose has no garment over it (a ray
out along its normal, OUT_RAY) but has one BEHIND it (a ray in, IN_RAY, more than TOL deep) facing the same way, and that
garment's triangle lay within NEAR of the vertex at rest (not another limb's sleeve the arm went into). Counted per pose;
the file's number is the vertices that come through in ANY pose (and the worst single pose); the vertices of the neck ring the
head meets (they can neither move nor go) are counted apart, "+n".
"""
import sys, os, struct, math
import numpy as np
from mathutils import Vector
from mathutils.bvhtree import BVHTree

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.normpath(os.path.join(HERE, "..", ".."))
POSES = os.path.join(HERE, "clip_poses.txt")
REACH, OUT_RAY, IN_RAY, TOL, NEAR, FACING = 0.04, 0.03, 0.015, 0.0005, 0.08, 0.2
HEAD_PART = 0
SKIN_PART, GARMENT_PARTS = 1, (2, 3, 10, 12)      # (not the shoes, 11: a sole stands ON a sandal's footbed)
# THE CLIP RULE: a body file with more skin vertices through (in any pose) than LIMIT_MIN + LIMIT_SHARE x its skin vertices
# stops the cook (VIBE_CLIP_LIMIT=<min>,<share> to try other numbers)
LIMIT_MIN, LIMIT_SHARE = [float(x) for x in os.environ.get("VIBE_CLIP_LIMIT", "40,0.02").split(",")]


def limit(skin):
    return LIMIT_MIN + LIMIT_SHARE * skin


def read_qchar(path):
    b = open(path, "rb").read()
    assert b[:4] == b"QCH1", path
    nb, nv, ni = struct.unpack_from("<III", b, 4)
    names, parents, heads = [], [], []
    for i in range(nb):
        o = 16 + i * 60
        names.append(b[o:o + 32].split(b"\0")[0].decode("ascii", "replace"))
        parents.append(struct.unpack_from("<i", b, o + 32)[0])
        heads.append(struct.unpack_from("<3f", b, o + 36))
    at = 16 + nb * 60
    V = np.frombuffer(b, dtype=np.dtype([("p", "<f4", 3), ("n", "<f4", 3), ("uv", "<f4", 2), ("b", "u1", 4), ("w", "u1", 4)]), count=nv, offset=at)
    I = np.frombuffer(b, dtype="<u4", count=ni, offset=at + nv * 40).reshape(-1, 3)
    return {"names": names, "parents": parents, "heads": np.array(heads, np.float64), "p": V["p"].astype(np.float64), "n": V["n"].astype(np.float64),
            "part": np.floor(V["uv"][:, 0] / 4.0).astype(np.int64) - 16, "b": V["b"].astype(np.int64), "w": V["w"].astype(np.float64) / 255.0, "i": I.astype(np.int64)}


def read_rig(path):
    ex = []
    for ln in open(path):
        w = ln.split()
        if w[:1] == ["extra"]:
            ex.append((int(w[1]), w[2], int(w[3]), int(w[4]), float(w[5])))
    return ex


def read_sway(path):
    """[(first palette row, [particles (rest, [(row, w)])])] - engine/sway.cpp parse."""
    if not os.path.exists(path):
        return []
    chains = []
    for ln in open(path):
        w = ln.split()
        if not w or w[0].startswith("#"):
            continue
        if w[0] == "chain":
            chains.append((int(w[1]), int(w[2]), []))
        elif w[0] == "p":
            js = [(int(w[4 + 2 * k]), max(float(w[5 + 2 * k]), 0.0)) for k in range(4)]
            s = sum(x for _, x in js) or 1.0
            chains[-1][2].append((np.array([float(w[1]), float(w[2]), float(w[3])]), [(r, x / s) for r, x in js]))
    return chains


_POSES = []


def poses():
    """[(label, R (J,3,3), P (J,3))], rest (J,3), parents - in the pose file's units (the animator's)."""
    if _POSES:
        return _POSES[0]
    lines = open(POSES).read().splitlines()
    assert lines[0].split() == ["clippose", "1"], POSES
    J = int(lines[1].split()[1])
    parents, rest = [], []
    for ln in lines[2:2 + J]:
        w = ln.split()
        parents.append(int(w[2])); rest.append([float(x) for x in w[3:6]])
    out, k = [], 2 + J
    while k < len(lines):
        w = lines[k].split()
        assert w[0] == "pose", lines[k]
        a = np.array([[float(x) for x in l.split()] for l in lines[k + 1:k + 1 + J]])
        x, y, z, s = a[:, 0], a[:, 1], a[:, 2], a[:, 3]
        R = np.stack([np.stack([1 - 2 * (y * y + z * z), 2 * (x * y - z * s), 2 * (x * z + y * s)], -1),
                      np.stack([2 * (x * y + z * s), 1 - 2 * (x * x + z * z), 2 * (y * z - x * s)], -1),
                      np.stack([2 * (x * z - y * s), 2 * (y * z + x * s), 1 - 2 * (x * x + y * y)], -1)], 1)
        out.append((f"{w[1]}@{float(w[2]):.2f}", R, a[:, 4:7]))
        k += 1 + J
    _POSES.append((out, np.array(rest), parents))
    return _POSES[0]


# ---------------------------------------------------------------- quaternions (w, x, y, z), as glm
def q_of(M):
    t = M[0, 0] + M[1, 1] + M[2, 2]
    if t > 0:
        s = math.sqrt(t + 1.0) * 2
        q = np.array([0.25 * s, (M[2, 1] - M[1, 2]) / s, (M[0, 2] - M[2, 0]) / s, (M[1, 0] - M[0, 1]) / s])
    elif M[0, 0] > M[1, 1] and M[0, 0] > M[2, 2]:
        s = math.sqrt(1.0 + M[0, 0] - M[1, 1] - M[2, 2]) * 2
        q = np.array([(M[2, 1] - M[1, 2]) / s, 0.25 * s, (M[0, 1] + M[1, 0]) / s, (M[0, 2] + M[2, 0]) / s])
    elif M[1, 1] > M[2, 2]:
        s = math.sqrt(1.0 + M[1, 1] - M[0, 0] - M[2, 2]) * 2
        q = np.array([(M[0, 2] - M[2, 0]) / s, (M[0, 1] + M[1, 0]) / s, 0.25 * s, (M[1, 2] + M[2, 1]) / s])
    else:
        s = math.sqrt(1.0 + M[2, 2] - M[0, 0] - M[1, 1]) * 2
        q = np.array([(M[1, 0] - M[0, 1]) / s, (M[0, 2] + M[2, 0]) / s, (M[1, 2] + M[2, 1]) / s, 0.25 * s])
    return q / np.linalg.norm(q)


def m_of(q):
    w, x, y, z = q
    return np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                     [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                     [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])


def q_inv(q):
    return np.array([q[0], -q[1], -q[2], -q[3]])


def slerp(a, b, t):
    c = float(np.dot(a, b))
    if c > 0.9995:
        r = a + t * (b - a)
        return r / np.linalg.norm(r)
    c = max(min(c, 1.0), -1.0)
    th = math.acos(c)
    return (math.sin((1 - t) * th) * a + math.sin(t * th) * b) / math.sin(th)


def twist_about(q, axis):
    p = axis * float(np.dot(q[1:], axis))
    t = np.array([q[0], p[0], p[1], p[2]])
    n = math.sqrt(t[0] * t[0] + float(np.dot(p, p)))
    if n < 1e-6:
        return np.array([1.0, 0.0, 0.0, 0.0])
    t /= n
    return -t if t[0] < 0 else t


def qpow(q, s):
    return slerp(np.array([1.0, 0.0, 0.0, 0.0]), q, s)


def arc(a, b):
    """The smallest turn taking unit a to unit b (a matrix)."""
    v = np.cross(a, b); c = float(np.dot(a, b))
    if c < -0.999999:
        ax = np.cross(a, [1.0, 0.0, 0.0])
        if np.linalg.norm(ax) < 1e-6:
            ax = np.cross(a, [0.0, 1.0, 0.0])
        ax /= np.linalg.norm(ax)
        return 2.0 * np.outer(ax, ax) - np.eye(3)
    K = np.array([[0, -v[2], v[1]], [v[2], 0, -v[0]], [-v[1], v[0], 0]])
    return np.eye(3) + K + K @ K / (1.0 + c)


# ---------------------------------------------------------------- the palette of a pose on this person (engine's rules)
KROOT = 0.25


def palette(R, P, rest, parents, g, extras, chains, nrows):
    """rows (nrows, 3, 4): canonical rows by body_push_pose's rule, then mhp::extra_rows, then the spring bones rigid."""
    J = len(parents)
    Pb = np.zeros((J, 3))
    for j in range(J):
        p = parents[j]
        if p < 0:
            Pb[j] = P[j] + R[j] @ (g[j] - rest[j])
        else:
            Pb[j] = Pb[p] + R[p] @ (g[j] - g[p]) + (P[j] - P[p] - R[p] @ (rest[j] - rest[p]))
    rows = np.zeros((nrows, 3, 4))
    rows[:, :, :3] = np.eye(3)
    for j in range(J):
        rows[j, :, :3] = R[j]
        rows[j, :, 3] = Pb[j] - R[j] @ g[j]
    Rt = [R[j] for j in range(J)]
    kind_of = {}
    for row, kind, a, b, t in extras:
        if a < J and b < J and kind in ("twist_up", "twist_lo"):
            kind_of[a] = 1 if kind == "twist_up" else 2
    for a, k in kind_of.items():
        p = parents[a]
        child = next(b for row, kind, a_, b, t in extras if a_ == a and kind in ("twist_up", "twist_lo"))
        d = g[child] - g[a]
        if p < 0 or float(np.dot(d, d)) < 1e-10:
            continue
        tw = twist_about(q_of(R[p].T @ R[a]), d / np.linalg.norm(d))
        Rt[a] = R[a] @ m_of(q_inv(qpow(tw, 1.0 - KROOT if k == 1 else 1.0)))
        rows[a, :, :3] = Rt[a]
        rows[a, :, 3] = Pb[a] - Rt[a] @ g[a]
    for row, kind, a, b, t in extras:
        if a >= J or b >= J or row >= nrows:
            continue
        er = g[row]
        Ra = R[a]; Re = Ra
        Pe = Pb[a] + Ra @ (er - g[a])
        d = g[b] - g[a]
        axis = d / np.linalg.norm(d) if float(np.dot(d, d)) > 1e-10 else np.array([0.0, 1.0, 0.0])
        if kind == "slerp":
            qa, qb = q_of(Ra), q_of(R[b])
            if np.dot(qa, qb) < 0:
                qb = -qb
            Re = m_of(slerp(qa, qb, t))
            Pe = Pe * (1 - t) + (Pb[b] + R[b] @ (er - g[b])) * t
        elif kind == "twist_up":
            p = parents[a]
            Rp = R[p] if p >= 0 else np.eye(3)
            Re = Ra @ m_of(q_inv(qpow(twist_about(q_of(Rp.T @ Ra), axis), 1.0 - (KROOT + (1.0 - KROOT) * t))))
        elif kind == "twist_lo":
            Ra0 = Rt[a]
            Re = Ra0 @ m_of(qpow(twist_about(q_of(Ra0.T @ R[b]), axis), t))
        rows[row, :, :3] = Re
        rows[row, :, 3] = Pe - Re @ er
    for first, bones, ps in chains:          # (the spring bones on their targets: sway's rigid mode)
        pos = [sum(w * (rows[r, :, :3] @ rp + rows[r, :, 3]) for r, w in js) for rp, js in ps]
        for j in range(bones):
            if first + j >= nrows:
                continue
            lo = ps[j + 1][1]
            best = max(range(4), key=lambda q: lo[q][1])
            Rr = rows[lo[best][0], :, :3].copy()
            seg = ps[j + 1][0] - ps[j][0]; now = pos[j + 1] - pos[j]
            fr = Rr @ seg
            if np.linalg.norm(fr) > 1e-6 and np.linalg.norm(now) > 1e-6:
                Rr = arc(fr / np.linalg.norm(fr), now / np.linalg.norm(now)) @ Rr
            rows[first + j, :, :3] = Rr
            rows[first + j, :, 3] = pos[j] - Rr @ ps[j][0]
    return rows


def skin(q, rows):
    M = rows[q["b"]]                                    # (N, 4, 3, 4)
    w = q["w"][:, :, None]
    p = (np.einsum("nkij,nj->nki", M[..., :3], q["p"]) + M[..., 3]) * w
    n = np.einsum("nkij,nj->nki", M[..., :3], q["n"]) * w
    n = n.sum(1)
    return p.sum(1), n / np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-9)


_SOLDIER_HIPS = []


def units():
    """pose file units per file unit (the bench's scale: rest hips height over the soldier file's)."""
    if not _SOLDIER_HIPS:
        s = read_qchar(os.path.join(REPO, "assets", "character", "soldier_fp.qchar"))
        _SOLDIER_HIPS.append(s["heads"][s["names"].index("Hips")][1])
    pl, rest, parents = poses()
    names = [l.split()[1] for l in open(POSES).read().splitlines()[2:2 + len(parents)]]
    return rest[names.index("Hips")][1] / _SOLDIER_HIPS[0]


def check_body(qchar, rig, sway=None, detail=False, keep_pose=None, head=None):
    """{"skin": n, "through": n (any pose), "ring": n, "worst": (n, pose), "per": [(pose, n)]} for one body file. head: the head file
    of the same level - the skin vertices on the neck ring it meets are counted apart ("ring": they cannot move or go)."""
    q = read_qchar(qchar)
    extras = read_rig(rig)
    chains = read_sway(sway) if sway else []
    pl, rest, parents = poses()
    k = units()
    J = len(parents)
    assert q["names"][:J] and len(q["heads"]) >= J
    g = q["heads"]
    nrows = max(len(g), int(q["b"].max()) + 1)
    if nrows > len(g):
        g = np.vstack([g, np.zeros((nrows - len(g), 3))])
    # (a sway file's particles and chains in rows; particle indices are its own)
    ch = []
    for row, bones, ps in chains:
        ch.append((row, bones, ps))
    tri = q["i"]
    tpart = q["part"][tri[:, 0]]
    gt = tri[np.isin(tpart, GARMENT_PARTS)]
    skin_v = np.where(q["part"] == SKIN_PART)[0]
    res = {"skin": int(len(skin_v)), "through": 0, "ring": 0, "head": 0, "worst": (0, ""), "per": []}
    ring = np.zeros(len(q["p"]), bool)
    hq = read_qchar(head) if head and os.path.exists(head) else None
    if hq is not None:
        from mathutils import kdtree
        hp = hq["p"]
        kd = kdtree.KDTree(len(hp))
        for i, p in enumerate(hp):
            kd.insert(Vector(p), i)
        kd.balance()
        for v in skin_v:
            ring[v] = kd.find(Vector(q["p"][v]))[2] < 0.001
    if not len(gt) or not len(skin_v):
        return res
    rest_tree = BVHTree.FromPolygons([Vector(p) for p in q["p"]], gt.tolist())
    cand = [v for v in skin_v if rest_tree.find_nearest(Vector(q["p"][v]), REACH)[0] is not None]
    hcand = [v for v in np.where(hq["part"] == HEAD_PART)[0] if rest_tree.find_nearest(Vector(hq["p"][v]), REACH)[0] is not None] if hq is not None else []
    hit_head = np.zeros(len(hq["p"]) if hq is not None else 0, bool)
    if hq is not None and int(hq["b"].max()) + 1 > nrows:
        hq = None; hcand = []
    rc = q["p"][gt].mean(1)
    hit_any = np.zeros(len(q["p"]), bool)
    plist = [("rest", np.tile(np.eye(3), (J, 1, 1)), rest)] + [(l, R, P) for l, R, P in pl]
    for label, R, P in plist:
        if keep_pose and keep_pose not in label:
            continue
        rows = palette(R, P / k, rest / k, parents, g, extras, ch, nrows)
        X, N = skin(q, rows)
        tree = BVHTree.FromPolygons([Vector(p) for p in X], gt.tolist())
        n = 0
        HX, HN = skin(hq, rows) if hcand else (None, None)
        for src, v in [(0, v) for v in cand] + [(1, v) for v in hcand]:
            p, nv = (Vector(X[v]), Vector(N[v])) if src == 0 else (Vector(HX[v]), Vector(HN[v]))
            r0 = q["p"][v] if src == 0 else hq["p"][v]
            if tree.ray_cast(p + nv * 1e-4, nv, OUT_RAY)[0] is not None:
                continue
            loc, fn, fi, d = tree.ray_cast(p, -nv, IN_RAY)
            if loc is None or d < TOL or fn.dot(nv) < FACING:
                continue
            if float(np.linalg.norm(rc[fi] - r0)) > NEAR:
                continue
            if src == 1:
                hit_head[v] = True; n += 1
                continue
            hit_any[v] = True
            n += 0 if ring[v] else 1
        res["per"].append((label, n))
        if n > res["worst"][0]:
            res["worst"] = (n, label)
        if keep_pose:
            res["X"], res["hit"], res["q"] = X, hit_any.copy(), q
            res["HX"], res["hhit"], res["hq"] = HX, hit_head.copy(), hq
    res["through"] = int((hit_any & ~ring).sum())
    res["ring"] = int((hit_any & ring).sum())
    res["head"] = int(hit_head.sum())
    return res


def files_of(d, who, outfit):
    sfx = "" if outfit in (None, "own") else "_" + outfit
    return ([os.path.join(d, f"mh_{who}_body{sfx}_lod{l}.qchar") for l in range(3)], os.path.join(d, f"mh_{who}.rig"),
            os.path.join(d, f"mh_{who}_body{sfx}.sway"), [os.path.join(d, f"mh_{who}_head_lod{l}.qchar") for l in range(3)])


def outfits_of(d, who):
    p = os.path.join(d, f"mh_{who}.outfits")
    out = ["own"]
    if os.path.exists(p):
        out += [ln.split()[1] for ln in open(p) if ln.startswith("outfit ")]
    return out


def picture(res, out):
    """The posed body: skin, cloth, skin that comes through in red - three views (Blender's workbench)."""
    import bpy
    q, X, hit = res["q"], res["X"], res["hit"]
    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene
    me = bpy.data.meshes.new("b")
    P = [(x[0], -x[2], x[1]) for x in X]
    me.from_pydata(P, [], q["i"].tolist())
    col = me.color_attributes.new("c", "BYTE_COLOR", "POINT")
    for v in range(len(P)):
        part = q["part"][v]
        c = (0.9, 0.05, 0.05, 1) if hit[v] else (0.72, 0.55, 0.45, 1) if part == SKIN_PART else (0.35, 0.42, 0.55, 1)
        col.data[v].color = c
    o = bpy.data.objects.new("b", me); sc.collection.objects.link(o)
    sc.render.engine = "BLENDER_WORKBENCH"; sc.display.shading.light = "STUDIO"; sc.display.shading.color_type = "VERTEX"
    sc.world = bpy.data.worlds.new("w"); sc.world.color = (0.16, 0.17, 0.19)
    cam = bpy.data.objects.new("c", bpy.data.cameras.new("c")); sc.collection.objects.link(cam); sc.camera = cam
    cam.data.type = "ORTHO"
    lo, hi = np.min(P, 0), np.max(P, 0); c = (lo + hi) / 2
    cam.data.ortho_scale = float(max(hi[2] - lo[2], 0.5)) * 1.05
    sc.render.resolution_x, sc.render.resolution_y = 360, 560
    shots = []
    for ang in (0.0, 90.0, 180.0):
        a = math.radians(ang)
        cam.location = (c[0] + math.sin(a) * 4.0, c[1] - math.cos(a) * 4.0, c[2])
        cam.rotation_euler = (math.radians(90.0), 0.0, a)
        sc.render.filepath = out[:-4] + f"_{len(shots)}.png"
        bpy.ops.render.render(write_still=True)
        im = bpy.data.images.load(sc.render.filepath)
        px = np.empty(360 * 560 * 4, np.float32); im.pixels.foreach_get(px)
        shots.append(px.reshape(560, 360, 4)); os.remove(sc.render.filepath); bpy.data.images.remove(im)
    img = bpy.data.images.new("sheet", 360 * 3, 560)
    img.pixels.foreach_set(np.concatenate(shots, 1).ravel())
    img.filepath_raw = out; img.file_format = "PNG"; img.save()


if __name__ == "__main__":
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else sys.argv[1:]
    flags = {a.split("=", 1)[0]: (a.split("=", 1)[1] if "=" in a else "1") for a in argv if a.startswith("--")}
    pos = [a for a in argv if not a.startswith("--")]
    d = pos[0]
    lods = [int(x) for x in flags.get("--lods", "0,1,2").split(",")]
    whos = pos[1:] or [ln.split()[2] for ln in open(os.path.join(d, "cast.txt")) if ln.startswith("mh ")]
    tot = {}
    print(f"[clip] {len(poses()[0]) + 1} poses (rest + {POSES}); through = skin vertices in front of a garment in any pose")
    for wo in whos:
        who, outfit = (wo.split("@") + [None])[:2]
        for of in ([outfit] if outfit else outfits_of(d, who)):
            files, rig, sway, heads = files_of(d, who, of)
            row = []
            for l in lods:
                if not os.path.exists(files[l]):
                    continue
                r = check_body(files[l], rig, sway, keep_pose=flags.get("--pose"), head=heads[l])
                if "--picture" in flags and "X" in r:
                    picture(r, flags["--picture"].replace(".png", f"_lod{l}.png"))
                row.append(f"lod{l} {r['through']:4d} ring {r['ring']:2d} head {r['head']:3d} /{r['skin']:5d} (worst {r['worst'][0]} {r['worst'][1]})")
                tot[l] = tot.get(l, 0) + r["through"]
                if "--detail" in flags:
                    print("    " + " ".join(f"{a}:{b}" for a, b in r["per"] if b))
            print(f"[clip] {who}@{of}: " + "  ".join(row), flush=True)
    print("[clip] total " + "  ".join(f"lod{l} {n}" for l, n in sorted(tot.items())))
