"""The soldier's kit on a MetaHuman body (2026-12-08, agent "army"; docs/ARCHITECTURE.md "MetaHuman soldiers").

The vest with its pouches and the helmet are the ones the game's soldier has worn all along: they are read out of the game's
own files (assets/character/soldier_fp*.qchar - the vest is the region-8 part on the atlas' vest tile -, people_helmet*.qchar,
soldier_atlas.jpg), which are in the canonical rest pose every MetaHuman body file is written in too, with the canonical
joints' weights. make_mh_people.py calls this for an identity whose game.json says "uniform": true and appends the result to
the body file (one draw, as every garment).

  THE VEST: every vertex keeps the distance it had from the soldier's body. It is first moved with its joints (the person's
  rest joints less the soldier's, by its weights), then along the nearest surface's normal of THIS body (skin and garments of
  the level) until it is as far outside as it was on the soldier; the moves are smoothed over the vest's own mesh so pouches
  keep their shape; a last pass pushes out whatever is still closer than 5 mm.
  THE HELMET: scaled and moved so that the soldier's skull above the eyes lies on this person's (width, depth, height).
  DOG TAGS (game.json "dogtags": true - a soldier off duty): a ball chain round the neck's root and down the chest, two
  steel tags on the breastbone; made here by rays onto the body just written (from above for the back and the sides,
  from the front for the chest), rigid on the upper spine. About 200 triangles, in the two nearer levels only.
  HAIR: what the helmet covers is left out of the hair file (covered(): a ray from the head's middle through the hair
  vertex meets the helmet) - a bun or a pony tail below the rim stays.
"""
import os, struct
import numpy as np
from mathutils import Vector
from mathutils.bvhtree import BVHTree

VT = np.dtype([("p", "<3f4"), ("n", "<3f4"), ("uv", "<2f4"), ("b", "4u1"), ("w", "4u1")])
VEST_ROWS, HELMET_ROWS = 0.75, 0.25      # the kit's tile: the vest's picture in its top three quarters, the helmet's below, left


def read_qchar(path):
    d = open(path, "rb").read()
    _, nb, nv, ni = struct.unpack_from("<4sIII", d, 0)
    o = 16 + nb * 60
    v = np.frombuffer(d, VT, nv, o)
    idx = np.frombuffer(d, "<u4", ni, o + nv * 40).reshape(-1, 3)
    return v, idx


def submesh(v, tri, mask):
    """The vertices `mask` picks and the triangles wholly inside them."""
    tm = mask[tri].all(1)
    used = np.zeros(len(v), bool); used[tri[tm].ravel()] = True
    remap = np.cumsum(used) - 1
    return v[used], remap[tri[tm]]


def tree_of(pts, tris):
    return BVHTree.FromPolygons([Vector(p) for p in pts], [tuple(int(i) for i in t) for t in tris])


class Kit:
    def __init__(self, repo):
        self.dir = os.path.join(repo, "assets", "character")
        self.cache = {}
        hv, _ = read_qchar(os.path.join(self.dir, "people_head_0.qchar"))
        reg = np.floor(hv["uv"][:, 0] / 4).astype(int)
        self.s_head = hv["p"][reg == 1]
        self.helmet_tree = {}

    # ---- the soldier's files
    def source(self, level):
        if level not in self.cache:
            v, tri = read_qchar(os.path.join(self.dir, ("soldier_fp_lod1", "soldier_fp_lod2", "soldier_fp_lod2")[level] + ".qchar"))
            reg = np.floor(v["uv"][:, 0] / 4).astype(int)
            fu = v["uv"][:, 0] - 4 * reg
            vest = (reg == 8) & (fu >= 0.5) & (v["uv"][:, 1] >= 0.6)
            # (the soldier's body under the vest: his fine level, whatever the vest's)
            bv, btri = read_qchar(os.path.join(self.dir, "soldier_fp.qchar"))
            breg = np.floor(bv["uv"][:, 0] / 4).astype(int)
            bfu = bv["uv"][:, 0] - 4 * breg
            body = ~((breg == 8) & (bfu >= 0.5) & (bv["uv"][:, 1] >= 0.6))
            bsub, bt = submesh(bv, btri, body)
            hv, htri = read_qchar(os.path.join(self.dir, "people_helmet.qchar" if level == 0 else "people_helmet_lod1.qchar"))      # (as the game's soldier: the fine one near, the coarse one from the middle level on)
            self.cache[level] = (submesh(v, tri, vest), (bsub["p"].astype(np.float64), bt), (hv, htri))
        return self.cache[level]

    # ---- the tile: vest and helmet pictures out of the soldier's atlas (colour as stored; a flat normal, cloth / painted steel)
    def tile(self, load_px):
        a = load_px(os.path.join(self.dir, "soldier_atlas.jpg"))      # (4096 x 5120, rows from the top: make_people.py LAYOUT counts them from the bottom)
        s = a.shape[1] // 4096
        vest = a[3072 * s:5120 * s, 2048 * s:4096 * s]
        hel = a[1536 * s:2048 * s, 2048 * s:2560 * s]

        def fit(px, h, w):
            ys = np.clip((np.arange(h) + 0.5) * px.shape[0] / h, 0, px.shape[0] - 1).astype(int)
            xs = np.clip((np.arange(w) + 0.5) * px.shape[1] / w, 0, px.shape[1] - 1).astype(int)
            return px[ys][:, xs]
        c = np.zeros((1024, 1024, 4), np.float32); c[..., 0:3] = 0.08; c[..., 3] = 1.0
        vh = int(1024 * VEST_ROWS)
        c[0:vh, :, 0:3] = fit(vest, vh, 1024)[..., 0:3]
        c[vh:1024, 0:256, 0:3] = fit(hel, 1024 - vh, 256)[..., 0:3]
        n = np.zeros((1024, 1024, 4), np.float32); n[..., 0:2] = 0.5; n[..., 2] = 0.8; n[..., 3] = 0.5
        n[vh:1024, 0:256, 2] = 0.6
        c[vh:vh + 64, 256:320, 0:3] = 0.74      # (the dog tags' steel: a patch beside the helmet's picture)
        n[vh:vh + 64, 256:320, 2] = 0.35
        return c, n

    @staticmethod
    def vest_uv(uv):
        """The soldier atlas' uv (u 0.5..1 of 4096; v 0.6..1: rows 3072..5120 from the top) -> the kit tile's (u, row) in 0..1."""
        u = (uv[:, 0] - np.floor(uv[:, 0] / 4) * 4 - 0.5) * 2.0
        row = (uv[:, 1] * 5120.0 - 3072.0) / 2048.0
        return np.clip(u, 0.001, 0.999), np.clip(row, 0.001, 0.999) * VEST_ROWS

    @staticmethod
    def helmet_uv(uv):
        u = (uv[:, 0] - np.floor(uv[:, 0] / 4) * 4 - 0.5) * 8.0
        row = (uv[:, 1] * 5120.0 - 1536.0) / 512.0
        return np.clip(u, 0.002, 0.998) * 0.25, VEST_ROWS + np.clip(row, 0.002, 0.998) * HELMET_ROWS

    # ---- the vest on this body
    def vest(self, level, body_pts, body_tris, G, canon_heads, log):
        (v, tri), (sp, st), _ = self.source(level)
        P0 = v["p"].astype(np.float64)
        # one point per place (the file splits vertices at uv and normal seams: they must move together)
        key = np.round(P0 * 2e4).astype(np.int64)
        _, first, inv = np.unique(key, axis=0, return_index=True, return_inverse=True)
        inv = inv.ravel()
        W = P0[first]
        vb, vw = v["b"][first], v["w"][first].astype(np.float64) / 255.0
        dG = np.array([np.array(G[i]) - np.array(canon_heads[i]) for i in range(len(canon_heads))])
        s_tree, m_tree = tree_of(sp, st), tree_of(body_pts, body_tris)

        def signed(tree, pts, sign):
            d = np.zeros(len(pts)); nr = np.zeros((len(pts), 3))
            for i, p in enumerate(pts):
                loc, nrm, _, dist = tree.find_nearest(Vector(p))
                if loc is None:
                    d[i] = 0.02; nr[i] = (0, 0, 1); continue
                nrm = np.array(nrm) * sign
                off = p - np.array(loc)
                d[i] = dist if off @ nrm >= 0.0 else -dist
                nr[i] = nrm
            return d, nr
        # (which way the files' triangles face: the vest lies outside the soldier's body)
        d_s, _ = signed(s_tree, W, 1.0)
        sign = 1.0 if np.median(d_s) >= 0.0 else -1.0
        d_s = np.clip(d_s * sign, 0.004, 0.12)
        X = W + np.einsum("ij,ijk->ik", vw, dG[vb])
        # neighbours on the welded mesh
        wt = inv[tri]
        nb = [set() for _ in range(len(W))]
        for a, b, c in wt:
            nb[a].update((b, c)); nb[b].update((a, c)); nb[c].update((a, b))
        nb = [np.fromiter(s, int) if s else np.zeros(0, int) for s in nb]
        inside0 = 0
        for it in range(4):
            d_m, nr = signed(m_tree, X, sign)
            if it == 0:
                inside0 = int((d_m < 0.0).sum())
            move = nr * (d_s - d_m)[:, None]
            for _ in range(6 if it < 3 else 0):          # (smoothed: a pouch moves as one)
                move = np.array([0.5 * move[i] + 0.5 * move[n].mean(0) if len(n) else move[i] for i, n in enumerate(nb)])
            X = X + move * (0.8 if it < 3 else 1.0)
        # (the whole move once more smoothed: a strap's end beside the arm found the arm's surface, not the trunk's, and stood
        #  off the shoulder as a flap)
        move = X - W
        for _ in range(4):
            move = np.array([0.5 * move[i] + 0.5 * move[n].mean(0) if len(n) else move[i] for i, n in enumerate(nb)])
        X = W + move
        d_m, nr = signed(m_tree, X, sign)
        low = d_m < 0.005
        push = np.zeros_like(X); push[low] = nr[low] * (0.007 - d_m[low])[:, None]
        for _ in range(2):
            pn = np.array([push[n].mean(0) if len(n) else push[i] for i, n in enumerate(nb)])
            far = np.linalg.norm(pn, axis=1) > np.linalg.norm(push, axis=1)
            push[far] = pn[far]                           # (the ones beside a pushed one go part of the way with it)
        X = X + push
        # (a triangle pulled long - over 2.5 times and 5 cm - is a spike between two surfaces: left out)
        e0 = np.linalg.norm(W[wt] - W[np.roll(wt, 1, axis=1)], axis=2).max(1)
        e1 = np.linalg.norm(X[wt] - X[np.roll(wt, 1, axis=1)], axis=2).max(1)
        keep = ~((e1 > 2.5 * e0) & (e1 > 0.05))
        log(f"  kit: vest level {level}: {len(v)} vertices ({len(W)} places), {len(tri)} triangles ({int((~keep).sum())} stretched ones left out); inside the body "
            f"before the fit {inside0}, pushed out at the end {int(low.sum())}; moved {np.linalg.norm(X - W, axis=1).mean() * 100:.1f} cm on average")
        tri = tri[keep]
        u, row = self.vest_uv(v["uv"])
        return X[inv], v["n"], u, row, v["b"], v["w"], tri

    # ---- the helmet on this head
    def helmet(self, level, head_pts, eye_y, log):
        hv, htri = self.source(level)[2]

        def skull(pts):
            c = pts[pts[:, 1] > eye_y + 0.06]          # (above the ears)
            return np.array([0.0, eye_y, 0.5 * (c[:, 2].max() + c[:, 2].min())]), np.array([np.abs(c[:, 0]).max(), c[:, 1].max() - eye_y, 0.5 * (c[:, 2].max() - c[:, 2].min())])
        cs, es = skull(self.s_head)
        cm, em = skull(head_pts)
        sc = np.clip(em / es, 0.85, 1.25) * np.array([1.03, 1.0, 1.03])      # (a little room: hair under it)
        sc[1] = max(sc[1], 0.5 * (sc[0] + sc[2]) * 0.97)
        X = cm + (hv["p"].astype(np.float64) - cs) * sc
        X[:, 1] += (em[1] - es[1] * sc[1])                                   # (the crown's top on this crown's top)
        log(f"  kit: helmet level {level}: {len(hv)} vertices, {len(htri)} triangles; scale {sc[0]:.2f} {sc[1]:.2f} {sc[2]:.2f}")
        self.helmet_tree[level] = (tree_of(X, htri), cm + np.array([0.0, 0.05, 0.0]))
        u, row = self.helmet_uv(hv["uv"])
        return X, hv["n"], u, row, hv["b"], hv["w"], htri

    # ---- dog tags on this chest
    def dogtags(self, body_pts, body_tris, G, CI, log):
        tree = tree_of(body_pts, body_tris)
        neck, head = np.array(G[CI["Neck"]]), np.array(G[CI["Head"]])
        fs = 1.0 if G[CI["LeftEye"]][2] >= G[CI["Head"]][2] else -1.0          # (which way the face looks along z)
        front = np.array([0.0, 0.0, fs])

        # (the body file is open at the neck - the neck's skin is the head file's: the chain lies just outside that opening,
        #  on the collar and the shoulders' slope - the first place a ray from above meets the body, going outward)
        top = body_pts[body_pts[:, 1] > neck[1] - 0.01]
        mid = np.array([0.0, neck[1], 0.5 * (top[:, 2].max() + top[:, 2].min())]) if len(top) else neck

        def down(a):
            for r in np.arange(0.06, 0.15, 0.008):
                hit = tree.ray_cast(Vector((mid[0] + r * np.sin(a), neck[1] + 0.09, mid[2] + fs * r * np.cos(a))), Vector((0.0, -1.0, 0.0)), 0.16)
                if hit[0] is not None:
                    return np.array(hit[0]) + np.array([0.0, 0.004, 0.0])
            return None

        def from_front(x, y):
            o = np.array([x, y, neck[2]]) + front * 0.5
            hit = tree.ray_cast(Vector(o), Vector(-front), 0.6)
            return None if hit[0] is None else np.array(hit[0]) + front * 0.004
        path = []
        for k in range(15):                              # (round the back: from the left collarbone to the right)
            a = np.radians(65.0 + 230.0 * k / 14.0)
            p = down(a)
            if p is not None:
                path.append(p)
        tag = from_front(0.0, neck[1] - 0.165)
        if len(path) < 10 or tag is None:
            log("  kit: dog tags left out (no surface under the chain)")
            return None
        e0, e1 = path[0], path[-1]
        vee = lambda e: [q for q in (from_front(e[0] + (tag[0] - e[0]) * t, e[1] + (tag[1] - e[1]) * t) for t in (0.2, 0.4, 0.6, 0.8)) if q is not None]
        loop = [tag] + vee(e0)[::-1] + path + vee(e1)
        P, T = [], []

        def tube(a, b, r=0.0016):
            d = b - a
            L = np.linalg.norm(d)
            if L < 1e-5:
                return
            d /= L
            u = np.cross(d, [0.0, 1.0, 0.0]); u = u / np.linalg.norm(u) if np.linalg.norm(u) > 1e-4 else np.array([1.0, 0.0, 0.0])
            w = np.cross(d, u)
            base = len(P)
            for q in (a, b):
                for k in range(3):
                    an = 2.0 * np.pi * k / 3.0
                    P.append(q + r * (np.cos(an) * u + np.sin(an) * w))
            for k in range(3):
                i0, i1 = base + k, base + (k + 1) % 3
                T.extend([(i0, i1, i0 + 3), (i1, i1 + 3, i0 + 3)])
        for i in range(len(loop)):
            tube(loop[i], loop[(i + 1) % len(loop)])
        right = np.array([1.0, 0.0, 0.0])
        for k, (dx, dz, tilt) in enumerate(((-0.006, 0.0035, 0.12), (0.008, 0.006, -0.2))):      # (two tags, one half over the other)
            c = tag + np.array([dx, -0.030, 0.0]) + front * dz
            ax = right * np.cos(tilt) + np.array([0.0, 1.0, 0.0]) * np.sin(tilt)
            ay = np.cross(front, ax)
            base = len(P)
            for sz in (-0.0008, 0.0008):
                for sx, sy in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
                    P.append(c + ax * sx * 0.013 + ay * sy * 0.023 + front * sz)
            for a_, b_, c_, d_ in ((0, 1, 2, 3), (7, 6, 5, 4), (0, 4, 5, 1), (1, 5, 6, 2), (2, 6, 7, 3), (3, 7, 4, 0)):
                T.extend([(base + a_, base + b_, base + c_), (base + a_, base + c_, base + d_)])
        P = np.array(P); T = np.array(T)
        # (each triangle its own corners and its own flat normal, turned outward from the chain's / the tag's middle is not needed: both sides are drawn alike)
        X = P[T.ravel()]
        tri = np.arange(len(X)).reshape(-1, 3)
        nrm = np.cross(X[1::3] - X[0::3], X[2::3] - X[0::3])
        nrm /= np.maximum(np.linalg.norm(nrm, axis=1, keepdims=True), 1e-9)
        cen = X.reshape(-1, 3, 3).mean(1)
        flip = np.einsum("ij,ij->i", nrm, cen - np.array([0.0, neck[1] - 0.05, neck[2]])) < 0.0      # (outward from the trunk's axis)
        tri[flip] = tri[flip][:, ::-1]
        nrm[flip] *= -1.0
        N = np.repeat(nrm, 3, axis=0)
        b = np.zeros((len(X), 4), np.uint8); b[:, 0] = CI["Spine2"]
        w = np.zeros((len(X), 4), np.uint8); w[:, 0] = 255
        u = np.full(len(X), (256.0 + 32.0) / 1024.0); row = np.full(len(X), VEST_ROWS + 32.0 / 1024.0)
        log(f"  kit: dog tags: {len(tri)} triangles, the tags {neck[1] - tag[1] + 0.03:.2f} m under the neck's root")
        return X, N, u, row, b, w, tri

    def covered(self, level, p):
        """Is the point (rest space) under the helmet of this level."""
        tree, c = self.helmet_tree[level]
        d = Vector(p) - Vector(c)
        if d.length < 1e-5:
            return True
        hit = tree.ray_cast(Vector(p), d.normalized(), 0.15)
        return hit[0] is not None


# ------------------------------------------------------------------ HATS AND MARKS OF A JOB (2026-12-10, agent "kit")
# A police officer's PEAKED CAP and a pilot's EPAULETTES: small meshes made here, on the kit tile's two plain patches (the
# steel one and the tile's dark ground), appended to the outfit's body file as the vest is. No new texture: what is navy or
# gold is a tinted part (third / bottom: the outfit's "tint" lines), what is silver or black is the tile's own colour ("own").
STEEL_UV = (288.0 / 1024.0, (int(1024 * VEST_ROWS) + 32) / 1024.0)       # (the dog tags' steel patch, 0.74 grey)
DARK_UV = (640.0 / 1024.0, (int(1024 * VEST_ROWS) + 128) / 1024.0)       # (the tile's ground beside the helmet's picture, 0.08 grey)


class Soup:
    """Triangles with a way out: every face is turned to face its hint, normals smooth over a piece's own shared corners."""
    def __init__(self):
        self.P, self.T, self.H = [], [], []

    def v(self, p):
        self.P.append(np.asarray(p, np.float64))
        return len(self.P) - 1

    def tri(self, a, b, c, out):
        self.T.append((a, b, c)); self.H.append(np.asarray(out, np.float64))

    def quad(self, a, b, c, d, out):
        self.tri(a, b, c, out); self.tri(a, c, d, out)

    def done(self, flat=False):
        P = np.array(self.P); T = np.array(self.T, np.int64); H = np.array(self.H)
        n = np.cross(P[T[:, 1]] - P[T[:, 0]], P[T[:, 2]] - P[T[:, 0]])
        flip = np.einsum("ij,ij->i", n, H) < 0.0
        T[flip] = T[flip][:, ::-1]; n[flip] *= -1.0
        if flat:
            X = P[T.ravel()]
            N = np.repeat(n / np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12), 3, axis=0)
            return X, N, np.arange(len(X)).reshape(-1, 3)
        N = np.zeros_like(P)
        for k in range(3):
            np.add.at(N, T[:, k], n)
        N /= np.maximum(np.linalg.norm(N, axis=1, keepdims=True), 1e-12)
        return P, N, T


def _piece(soup, uv, bone, kind, flat=False, bw=None):
    X, N, T = soup.done(flat)
    b = np.zeros((len(X), 4), np.uint8); w = np.zeros((len(X), 4), np.uint8)
    if bw is None:
        b[:, 0] = bone; w[:, 0] = 255
    else:
        b, w = bw(X)
    return X, N.astype(np.float32), np.full(len(X), uv[0]), np.full(len(X), uv[1]), b, w, T, kind


def _kit_cap(self, level, head_pts, eye_y, G, CI, log):
    """A peaked cap on this head: a band with two rows of checks, a crown wider than the band and higher at the front, a
    peak, a badge of our own (an eight-pointed star with a round boss). Rigid on the head. Returns pieces with their part."""
    fs = 1.0 if G[CI["LeftEye"]][2] >= G[CI["Head"]][2] else -1.0
    top = head_pts[head_pts[:, 1] > eye_y + 0.035]
    top_y = float(top[:, 1].max())
    y0 = max(eye_y + 0.048, top_y - 0.082)        # (the band's lower rim: over the brows and the ears' tops)
    y1 = y0 + 0.040                               # (two rows of 2 cm)
    ring = head_pts[(head_pts[:, 1] > y0 - 0.005) & (head_pts[:, 1] < y1 + 0.01)]
    cz = 0.5 * (ring[:, 2].max() + ring[:, 2].min())
    rx = float(np.abs(ring[:, 0]).max()) + 0.009  # (room for the hair that is left under the rim)
    rz = 0.5 * float(ring[:, 2].max() - ring[:, 2].min()) + 0.009
    seg = (32, 16, 8)[level]
    ang = np.arange(seg) * 2.0 * np.pi / seg      # (0: the front)
    cs, sn = np.cos(ang), np.sin(ang)
    c0 = np.array([0.0, 0.0, cz])

    def at(k, y, grow=1.0, fwd=0.0):
        return np.array([rx * grow * sn[k % seg], y, cz + fs * (rz * grow * cs[k % seg] + fwd)])
    out_of = lambda p: np.array([p[0], 0.0, p[2] - cz])
    pieces = []
    navy, silver, dark = Soup(), Soup(), Soup()
    # the band: two rows of squares, navy and silver by turns (level 2: plain navy, one row)
    rows = 2 if level < 2 else 1
    for r in range(rows):
        ya, yb = y0 + (y1 - y0) * r / rows, y0 + (y1 - y0) * (r + 1) / rows
        for k in range(seg):
            s = silver if (level < 2 and (k + r) % 2 == 0) else navy
            a, b, c, d = s.v(at(k, ya)), s.v(at(k + 1, ya)), s.v(at(k + 1, yb)), s.v(at(k, yb))
            s.quad(a, b, c, d, out_of(0.5 * (at(k, ya) + at(k + 1, ya))))
    # the crown: out from the band's top to a wider edge - higher and further forward at the front -, then in over the top
    lift = lambda k: 0.5 * (1.0 + cs[k % seg])     # (1 at the front, 0 behind)
    edge = [at(k, y1 + 0.022 + 0.026 * lift(k), 1.16, 0.010 * lift(k)) for k in range(seg)]
    roof = [at(k, y1 + 0.030 + 0.030 * lift(k), 0.80, 0.006) for k in range(seg)]
    mid_y = max(y1 + 0.046, top_y + 0.012)
    b0 = [navy.v(at(k, y1)) for k in range(seg)]
    e0 = [navy.v(p) for p in edge]
    r0 = [navy.v(np.array([p[0], max(p[1], mid_y - 0.004), p[2]])) for p in roof]
    mid = navy.v(np.array([0.0, mid_y + 0.004, cz + fs * 0.012]))
    for k in range(seg):
        k1 = (k + 1) % seg
        navy.quad(b0[k], b0[k1], e0[k1], e0[k], out_of(edge[k]) + np.array([0.0, -0.3 * rx, 0.0]))
        navy.quad(e0[k], e0[k1], r0[k1], r0[k], np.array([0.0, 1.0, 0.0]) + 0.3 * out_of(edge[k]) / rx)
        navy.tri(r0[k], r0[k1], mid, np.array([0.0, 1.0, 0.0]))
    # ... and its lower rim closed in to the head (seen from below the band is not a hollow ring)
    i0 = [navy.v(at(k, y0)) for k in range(seg)]
    i1 = [navy.v(at(k, y0 + 0.004, 0.90)) for k in range(seg)]
    for k in range(seg):
        k1 = (k + 1) % seg
        navy.quad(i0[k], i0[k1], i1[k1], i1[k], np.array([0.0, -1.0, 0.0]))
    # the peak: a crescent out of the band's front, drooping; black above and below
    half = max(2, seg // 5)                        # (segments to each side of the front)
    for side, up in ((0.0, 1.0), (-0.003, -1.0)):
        rim, tip = [], []
        for k in range(-half, half + 1):
            t = 1.0 - (abs(k) / float(half)) ** 2          # (1 in the middle, 0 at the ends)
            p = at(k, y0 + 0.002 + side, 0.985)
            q = at(k, y0 + 0.002 + side - 0.020 * t, 1.0, 0.0) + np.array([0.0, 0.0, fs * 0.062 * t])
            q[0] *= 1.0 + 0.10 * t
            rim.append(dark.v(p)); tip.append(dark.v(q))
        for j in range(len(rim) - 1):
            dark.quad(rim[j], rim[j + 1], tip[j + 1], tip[j], np.array([0.0, up, 0.25 * fs * up]))
    # the badge on the crown's front, over the band: a star of eight points, silver, a navy boss in its middle
    if level < 2:
        bc = 0.5 * (at(0, y1) + edge[0]) + np.array([0.0, 0.002, 0.0])
        slope = edge[0] - at(0, y1); slope /= np.linalg.norm(slope)
        bx = np.array([1.0, 0.0, 0.0]); bn = np.cross(bx, slope) * 1.0
        if bn[2] * fs < 0.0:
            bn = -bn
        bc = bc + bn * 0.004
        star = Soup()
        pts = 16 if level == 0 else 8
        hub = star.v(bc + bn * 0.003)
        rim = [star.v(bc + (bx * np.sin(a) + slope * np.cos(a)) * ((0.021 if i % 2 == 0 else 0.011) if level == 0 else 0.017))
               for i, a in enumerate(np.arange(pts) * 2.0 * np.pi / pts)]
        for i in range(pts):
            star.tri(hub, rim[i], rim[(i + 1) % pts], bn)
        pieces.append(_piece(star, STEEL_UV, CI["Head"], "own", flat=True))
        boss = Soup()
        hub = boss.v(bc + bn * 0.0065)
        rim = [boss.v(bc + bn * 0.0035 + (bx * np.sin(a) + slope * np.cos(a)) * 0.0065) for a in np.arange(8) * 2.0 * np.pi / 8]
        for i in range(8):
            boss.tri(hub, rim[i], rim[(i + 1) % 8], bn)
        pieces.append(_piece(boss, STEEL_UV, CI["Head"], "third"))
    pieces.append(_piece(navy, STEEL_UV, CI["Head"], "third"))
    if silver.T:
        pieces.append(_piece(silver, STEEL_UV, CI["Head"], "own", flat=True))
    pieces.append(_piece(dark, DARK_UV, CI["Head"], "own"))
    # what the cap covers (the hair under it is left out: covered()): the band and the crown
    X, _, T = navy.done()
    self.helmet_tree[level] = (tree_of(X, T), np.array([0.0, y0 + 0.015, cz]))
    log(f"  kit: cap level {level}: {sum(len(p[6]) for p in pieces)} triangles; band {y0 - eye_y:.3f} .. {y1 - eye_y:.3f} m over the eyes, "
        f"{2 * rx * 100:.1f} x {2 * rz * 100:.1f} cm, crown top {mid_y - top_y:+.3f} m over the skull's")
    return pieces


def _kit_epaulettes(self, level, body_pts, body_tris, body_b, body_w, G, CI, log):
    """A pilot's shoulder boards: a dark board on each shoulder, lying on the shirt just written (rays from above), three
    gold bars across its outer half. Each vertex takes the weights of the nearest vertex of the cloth under it."""
    from mathutils.kdtree import KDTree
    tree = tree_of(body_pts, body_tris)
    kd = KDTree(len(body_pts))
    for i, p in enumerate(body_pts):
        kd.insert(Vector(p), i)
    kd.balance()

    def bw(X):
        idx = np.array([kd.find(Vector(p))[1] for p in X])
        return body_b[idx], body_w[idx]
    board, bars = Soup(), Soup()
    made = 0
    for side in ("Left", "Right"):
        a, b = np.array(G[CI[side + "Shoulder"]]), np.array(G[CI[side + "Arm"]])
        d = b - a; d[1] = 0.0
        L = float(np.linalg.norm(d))
        if L < 0.05:
            continue
        d /= L
        z = np.array([-d[2], 0.0, d[0]])           # (across the board, level)
        zc = float(a[2] + (b[2] - a[2]) * 0.7)

        def on(t, s, lift):
            o = a + d * (L * t) + z * s
            hit = tree.ray_cast(Vector((o[0], b[1] + 0.20, zc + (o[2] - (a[2] + d[2] * L * t)))), Vector((0.0, -1.0, 0.0)), 0.40)
            return None if hit[0] is None else np.array(hit[0]) + np.array([0.0, lift, 0.0])
        ts = np.linspace(0.45, 0.85, 6 if level == 0 else 3)      # (clear of the collar, short of the shoulder's round)
        ss = (-0.024, 0.0, 0.024)
        grid = [[on(t, s, 0.005) for s in ss] for t in ts]
        foot = [[on(t, s * 1.12, 0.0005) for s in ss] for t in ts]
        if any(p is None for row in grid + foot for p in row):
            log(f"  kit: {side.lower()} epaulette left out (no cloth under it)")
            continue
        gi = [[board.v(p) for p in row] for row in grid]
        fi = [[board.v(p) for p in row] for row in foot]
        up = np.array([0.0, 1.0, 0.0])
        for i in range(len(ts) - 1):
            for j in range(2):
                board.quad(gi[i][j], gi[i + 1][j], gi[i + 1][j + 1], gi[i][j + 1], up)
            for j, o in ((0, -z), (2, z)):         # (the long sides down to the cloth)
                board.quad(gi[i][j], gi[i + 1][j], fi[i + 1][j], fi[i][j], o + 0.3 * up)
        for i, o in ((0, -d), (len(ts) - 1, d)):   # (the two ends)
            for j in range(2):
                board.quad(gi[i][j], gi[i][j + 1], fi[i][j + 1], fi[i][j], o + 0.3 * up)
        if level < 2:
            for k in range(3):                     # (three bars, 7 mm wide, 5 mm apart, on the outer half)
                t0 = 0.85 - (0.010 + k * 0.012 + 0.007) / L
                t1 = t0 + 0.007 / L
                q = [[on(t, s, 0.0062) for s in (-0.0225, 0.0, 0.0225)] for t in (t0, t1)]
                if any(p is None for row in q for p in row):
                    continue
                qi = [[bars.v(p) for p in row] for row in q]
                for j in range(2):
                    bars.quad(qi[0][j], qi[1][j], qi[1][j + 1], qi[0][j + 1], up)
        made += 1
    if not made:
        return []
    pieces = [_piece(board, STEEL_UV, 0, "bottom", bw=bw)]
    if bars.T:
        pieces.append(_piece(bars, STEEL_UV, 0, "third", flat=True, bw=bw))
    log(f"  kit: epaulettes level {level}: {made} boards, {sum(len(p[6]) for p in pieces)} triangles")
    return pieces


def hat_hair(self, level, src, dst, log):
    """THE HAIR UNDER A HAT, FOR ANY OUTFIT (2026-12-10, agent "kit"): the identity's hair file with the triangles the hat of
    this level covers left out - the SAME vertices in the same order (the beard's bindings, the spring bones and the scalp
    hair's uv all hold), only fewer indices. No hair file: none written. Returns (triangles before, after)."""
    if os.path.exists(dst):
        os.remove(dst)
    if not os.path.exists(src) or level not in self.helmet_tree:
        return 0, 0
    d = open(src, "rb").read()
    _, nb, nv, ni = struct.unpack_from("<4sIII", d, 0)
    o = 16 + nb * 60
    v = np.frombuffer(d, VT, nv, o)
    tri = np.frombuffer(d, "<u4", ni, o + nv * 40).reshape(-1, 3)
    # (under it: on a line from the hat's middle that meets the hat - inside it or standing out through it; a triangle with
    #  one such corner goes, so nothing pokes up past the rim from below)
    tree, c = self.helmet_tree[level]
    def under(p):
        dv = Vector(p) - Vector(c)
        return dv.length < 1e-5 or tree.ray_cast(Vector(c), dv.normalized(), 0.6)[0] is not None
    cov = np.array([under(p) for p in v["p"].astype(np.float64)])
    keep = ~cov[tri].any(1)
    out = tri[keep]
    if len(out) == 0:                 # (wholly under it: the engine draws no hair for this outfit - the .outfits line says "hat")
        log(f"  hat: {os.path.basename(dst)}: all {len(tri)} hair triangles are under it - no file")
        return len(tri), 0
    with open(dst, "wb") as f:
        f.write(d[:8]); f.write(struct.pack("<II", nv, out.size)); f.write(d[16:o + nv * 40]); f.write(out.astype("<u4").tobytes())
    log(f"  hat: {os.path.basename(dst)}: {len(out)} of {len(tri)} hair triangles left (the rest is under the hat)")
    return len(tri), len(out)


Kit.cap = _kit_cap
Kit.epaulettes = _kit_epaulettes
Kit.hat_hair = hat_hair
