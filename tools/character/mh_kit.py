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
