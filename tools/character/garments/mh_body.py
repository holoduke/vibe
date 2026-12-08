"""A MetaHuman's WHOLE body for the made garments (sew.py, make_mh_people.py "MADE GARMENTS").

The build's body FBX has the skin under the bought outfit cut away (Jorge: 10.9 k of 32.3 k vertices left). A garment of
our own covers other places, so the cloth simulation and the cook take the body from the person's body.dna
(<raw>/dcc/<name>/body.dna) through mh_body_dump (tools/character/mh_face_bake, OpenRigLogic; VIBE_MH_BODY_DUMP = its exe)
and lay it over the FBX's: same joints' names, same place (checked against the vertices the FBX kept, under a millimetre).
"""
import bpy, os, struct, subprocess, tempfile
import numpy as np
from mathutils import Vector, kdtree

DUMP = os.environ.get("VIBE_MH_BODY_DUMP", "C:/Users/gillis/dev/mh_project/tools/mh_body_dump/mh_body_dump.exe")


def dump(raw, lod):
    """body.dna level `lod` -> {"joints": [name], "P": n x 3 (cm, the DNA's axes), "lay": [(position, u, v)], "faces": [[layout]],
    "W": [[(joint, weight)]]}"""
    name = os.path.basename(raw.rstrip("/\\"))
    dna = f"{raw}/dcc/{name}/body.dna"
    out = os.path.join(tempfile.gettempdir(), f"mhbd_{name}_{lod}_{os.getpid()}.bin")
    r = subprocess.run([DUMP, dna, str(lod), out], capture_output=True, text=True)
    if r.returncode != 0 or not os.path.exists(out):
        raise RuntimeError(f"mh_body_dump failed for {dna} ({DUMP}): {r.stderr or r.stdout}")
    b = open(out, "rb").read()
    os.remove(out)
    assert b[:4] == b"MHBD"
    ver, nj, nv, nl, nf = struct.unpack_from("<5I", b, 4)
    o = 24
    joints = [b[o + 48 * j:o + 48 * j + 48].split(b"\0")[0].decode() for j in range(nj)]
    o += 48 * nj
    P = np.frombuffer(b, "<f4", nv * 3, o).reshape(nv, 3).astype(np.float64); o += nv * 12
    lay = np.frombuffer(b, np.dtype([("p", "<u4"), ("u", "<f4"), ("v", "<f4")]), nl, o); o += nl * 12
    faces = []
    for _ in range(nf):
        n = struct.unpack_from("<I", b, o)[0]
        faces.append(struct.unpack_from(f"<{n}I", b, o + 4)); o += 4 + 4 * n
    W = []
    for _ in range(nv):
        n = struct.unpack_from("<I", b, o)[0]; o += 4
        W.append([struct.unpack_from("<If", b, o + 8 * k) for k in range(n)]); o += 8 * n
    return {"joints": joints, "P": P, "lay": lay, "faces": faces, "W": W}


AXES = [np.array(m, np.float64) * 0.01 for m in (
    [[1, 0, 0], [0, 1, 0], [0, 0, 1]], [[-1, 0, 0], [0, 1, 0], [0, 0, 1]], [[1, 0, 0], [0, -1, 0], [0, 0, 1]],
    [[-1, 0, 0], [0, -1, 0], [0, 0, 1]], [[1, 0, 0], [0, 0, -1], [0, 1, 0]], [[-1, 0, 0], [0, 0, -1], [0, 1, 0]],
    [[1, 0, 0], [0, 0, 1], [0, 1, 0]], [[-1, 0, 0], [0, 0, 1], [0, 1, 0]])]


def align(d, fbx_obj):
    """The 3 x 3 (cm -> the scene's metres and axes) that lays the DNA's body on the FBX's: the one of the axis choices
    under which the FBX's vertices (those the build kept) lie on the DNA's. Returns (M, worst distance in m)."""
    mw = fbx_obj.matrix_world
    vs = fbx_obj.data.vertices
    step = max(1, len(vs) // 800)
    S = np.array([tuple(mw @ vs[i].co) for i in range(0, len(vs), step)])
    best = None
    for M in AXES:
        Q = d["P"] @ M.T
        kd = kdtree.KDTree(len(Q))
        for i, q in enumerate(Q):
            kd.insert(q, i)
        kd.balance()
        e = np.array([kd.find(s)[2] for s in S])
        if best is None or np.median(e) < best[1]:
            best = (M, float(np.median(e)), float(np.percentile(e, 98)))
    return best[0], best[2]


def build(name, d, M, material="MI_Body_Baked", groups=True):
    """The dump as a mesh object in the scene (world = its own), uv as the FBX's (v up, tile 1002), a vertex group a joint."""
    me = bpy.data.meshes.new(name)
    P = d["P"] @ M.T
    lay = d["lay"]
    faces = [[int(lay["p"][l]) for l in f] for f in d["faces"]]
    if np.linalg.det(M) < 0:                       # (a mirrored axis choice turns the faces over)
        faces = [f[::-1] for f in faces]
        order = [list(f)[::-1] for f in d["faces"]]
    else:
        order = [list(f) for f in d["faces"]]
    me.from_pydata([tuple(p) for p in P], [], faces)
    uv = me.uv_layers.new(name="UVMap")
    k = 0
    for f in order:
        for l in f:
            uv.data[k].uv = (float(lay["u"][l]), float(lay["v"][l])); k += 1
    me.update()
    ob = bpy.data.objects.new(name, me)
    bpy.context.scene.collection.objects.link(ob)
    mat = bpy.data.materials.get(material) or bpy.data.materials.new(material)
    me.materials.append(mat)
    if groups:
        vg = {}
        for v, ws in enumerate(d["W"]):
            for j, w in ws:
                if w > 1e-5:
                    g = vg.get(j)
                    if g is None:
                        g = vg[j] = ob.vertex_groups.new(name=d["joints"][j])
                    g.add([v], float(w), "REPLACE")
    for p in me.polygons:
        p.use_smooth = True
    return ob
