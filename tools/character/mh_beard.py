"""MetaHuman facial hair on the face shapes (stage 5, 2026-12-08): which skin vertex each beard card follows.

Called by mh_face_shapes.cook() per identity and game level, after the head's face shapes are baked (the hair file is
left as it is: make_mh_people.py writes the facial-hair cards LAST in mh_<who>_hair_lod<n>.qchar, so they are one run
of vertices at its end). Writes mh_<who>_hair_lod<n>.qfb beside it (engine/face_bind_data.h):

    "QFB1", u32 hair vertices, u32 head vertices (the level's head file), u32 first (the first facial-hair vertex),
    u32 count (= hair vertices - first), count x u32 binding:
        bits  0..13 the head vertex the card vertex itself lies on (its nearest skin vertex)
        bits 14..27 the head vertex the card's ROOT lies on (the card's vertex nearest to the skin)
        bits 28..31 t (0..15 / 15): how far the vertex follows the root rather than its own skin vertex
    (0xFFFFFFFF: follows nothing - stays on its bones)

At run time (cube_skin.vert) a card vertex takes the head's face-shape delta of those two head vertices,
mix(own, root, t): a card that lies on the skin bends with it (a moustache over the upper lip, a beard along the jaw), a
card hanging free (a goatee's tip below the chin) moves as its root does. Only the skin outside the mouth is a
candidate. Licence: MetaHuman files never enter git (docs/ARCHITECTURE.md).
"""
import os, json, struct
import numpy as np

NEAR = 0.003        # (model metres: a card vertex within 3 mm of the skin follows its own skin vertex,
FAR = 0.013         #  from 13 mm on its card's root; between, a blend)


def facial_first(hair_q, wardrobe_json):
    """The first vertex of the facial-hair run at the end of the hair file (None: no facial hair)."""
    if not os.path.exists(wardrobe_json):
        return None
    W = json.load(open(wardrobe_json))
    size = float(W.get("size", 8192))
    rects = [r for k, r in W["cells"].items() if k.startswith("fhair_")]
    if not rects:
        return None
    uv = hair_q["v"]["uv"].astype(np.float64)
    part = np.floor(uv[:, 0] * 0.25) - 16
    x = (uv[:, 0] - 4.0 * (16 + part)) * size
    y = uv[:, 1] * size
    m = np.zeros(len(uv), bool)
    for r in rects:
        m |= (x >= r[0]) & (x <= r[0] + r[2]) & (y >= r[1]) & (y <= r[1] + r[3])
    if not m.any():
        return None
    i = np.where(m)[0]
    first = int(i.min())
    if not m[first:].all():          # (not one run at the end: a cook this step does not know - no binding)
        return -1
    return first


def cards(idx, first, nv):
    """the connected pieces (cards) of the facial-hair run: a label per vertex from `first`"""
    n = nv - first
    parent = np.arange(n)

    def find(a):
        while parent[a] != a:
            parent[a] = parent[parent[a]]
            a = parent[a]
        return a
    tri = idx[(idx >= first).all(1)] - first
    for a, b, c in tri:
        ra, rb, rc = find(a), find(b), find(c)
        parent[rb] = ra
        parent[find(rc)] = ra
    return np.array([find(a) for a in range(n)])


def bind(hair_q, head_q, skin_ok, first, nearest):
    """the bindings of hair vertices first .. end (uint32). skin_ok: the head vertices a card may follow."""
    nv = hair_q["nv"]
    hp = hair_q["v"]["p"][first:].astype(np.float64)
    sk = np.where(skin_ok)[0]
    si, sd = nearest(hp, head_q["v"]["p"][sk].astype(np.float64))
    own = sk[si]
    lab = cards(hair_q["idx"], first, nv)
    root = np.empty(len(hp), np.int64)
    for l in np.unique(lab):
        m = lab == l
        k = np.argmin(np.where(m, sd, np.inf))
        root[m] = own[k]
    t = np.clip((sd - NEAR) / (FAR - NEAR), 0.0, 1.0)
    tq = np.round(t * 15).astype(np.uint64)
    assert own.max() < 16384 and root.max() < 16384
    b = (own.astype(np.uint64) | (root.astype(np.uint64) << 14) | (tq << 28)).astype(np.uint32)
    return b, sd, len(np.unique(lab))


def write(path, hair_nv, head_nv, first, b):
    with open(path, "wb") as f:
        f.write(b"QFB1")
        f.write(struct.pack("<IIII", hair_nv, head_nv, first, len(b)))
        f.write(b.astype("<u4").tobytes())
    return os.path.getsize(path)


def cook_level(hair_path, head_q, skin_ok, wardrobe_json, out_path, nearest, read_qchar, log):
    """one game level: the .qfb beside the hair file, or none (removed) when the person has no facial-hair cards"""
    if not os.path.exists(hair_path):
        return
    hq = read_qchar(hair_path)
    first = facial_first(hq, wardrobe_json)
    if first is None or first < 0:
        if first is not None:
            log(f"  {os.path.basename(hair_path)}: facial hair not one run at the end - not bound (stays on the jaw)")
        if os.path.exists(out_path):
            os.remove(out_path)
        return
    b, sd, ncards = bind(hq, head_q, skin_ok, first, nearest)
    size = write(out_path, hq["nv"], head_q["nv"], first, b)
    log(f"  facial hair: {hq['nv'] - first} vertices ({ncards} cards) bound to the skin; {int((sd < NEAR).sum())} on it, "
        f"{int((sd >= FAR).sum())} hang free (follow the root); farthest {sd.max() * 1000:.0f} mm; {size / 1024:.0f} kB")
