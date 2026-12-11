"""The made garments' tiles: prints and cloth drawn by formula (nothing bought, nothing photographed) - sew.py calls this.

A tile (1024 x 1024, rows from the top; the layout is sew.py's: every panel of the reference draft in its cell, one scale):
  colour  rgb sRGB, a = how much of the person's colour (make_mh_people.py "THE PERSON'S COLOURS": where a is 1 the rgb is
          the cloth's grey shade, mean 0.5 linear; where 0 the garment's own colour - a print, buttons, stitching)
  normal  rg the normal (+y up), b roughness, a specular

pattern.json "print": {"kind": "tropical" | "linen" | "ditsy" | "canvas" | "camo", "seed": n, colours ...,
                       "overlays": [{"panel": p, "type": "button" | "band" | "box" | "text", ...}]}   (cm of the reference draft)
  camo  the soldiers' woodland camouflage, blobs "camo_cm" across (2026-12-11)
  text  {"text": "RITLER", "at": [x, y], "h": cm, "colour": [r, g, b]}: embroidered capitals (the stroke font GLYPHS)
"""
import math
import numpy as np

N = 1024


def srgb(x):
    x = np.clip(x, 0.0, 1.0)
    return np.where(x <= 0.0031308, x * 12.92, 1.055 * np.power(x, 1.0 / 2.4) - 0.055)


def blur(a, s):
    if s <= 0:
        return a
    r = int(math.ceil(s * 3))
    k = np.exp(-0.5 * (np.arange(-r, r + 1) / s) ** 2); k /= k.sum()
    for ax in (0, 1):
        p = np.pad(a, [(r, r) if i == ax else (0, 0) for i in range(a.ndim)], mode="wrap")
        a = sum(kv * np.take(p, np.arange(i, i + a.shape[ax]), axis=ax) for i, kv in enumerate(k))
    return a


def noise(rng, s):
    n = blur(rng.random((N, N)).astype(np.float32), s)
    return (n - n.mean()) / max(float(n.std()), 1e-6)


def stamp(img, cx, cy, r, fn):
    """fn(dx, dy) (texels from the centre) -> (coverage, rgb or None) drawn into img's window (wraps at the tile's edge)."""
    x0, x1, y0, y1 = int(cx - r), int(cx + r) + 1, int(cy - r), int(cy + r) + 1
    xs, ys = np.arange(x0, x1), np.arange(y0, y1)
    dx, dy = np.meshgrid(xs - cx, ys - cy)
    return (ys % N)[:, None], (xs % N)[None, :], dx, dy


def tropical(rng, ppc, P):
    """Big leaves and hibiscus flowers on a dark ground."""
    base = np.array(P.get("ground", [0.012, 0.045, 0.075]), np.float32)
    rgb = np.broadcast_to(base, (N, N, 3)).copy() * (1.0 + 0.05 * noise(rng, 6.0))[..., None]
    leaves = [np.array(c, np.float32) for c in P.get("leaves", [[0.03, 0.22, 0.10], [0.05, 0.30, 0.16], [0.10, 0.36, 0.12], [0.015, 0.14, 0.11]])]
    flowers = [np.array(c, np.float32) for c in P.get("flowers", [[0.80, 0.16, 0.10], [0.85, 0.42, 0.10], [0.82, 0.72, 0.55]])]
    step = P.get("spacing", 6.5) * ppc
    pts = [(x + rng.uniform(-0.35, 0.35) * step, y + rng.uniform(-0.35, 0.35) * step) for y in np.arange(0, N, step) for x in np.arange(0, N, step)]
    rng.shuffle(pts)
    for i, (cx, cy) in enumerate(pts):            # leaves first: fronds, a midrib
        for k in range(3):
            L = rng.uniform(3.5, 6.0) * ppc; Wd = L * rng.uniform(0.22, 0.34); a = rng.uniform(0, 2 * math.pi)
            col = leaves[rng.integers(len(leaves))] * rng.uniform(0.8, 1.2)
            iy, ix, dx, dy = stamp(rgb, cx, cy, L + 2, None)
            u = dx * math.cos(a) + dy * math.sin(a); v = -dx * math.sin(a) + dy * math.cos(a)
            t = np.clip(u / L, 0.0, 1.0)
            half = Wd * np.sin(t * math.pi) ** 0.8 * (1.0 + 0.25 * np.sin(u / ppc * 7.0))
            cov = np.clip(half - np.abs(v), 0.0, 1.0) * (u > 0) * (u < L)
            rib = np.clip(1.0 - np.abs(v) / (0.05 * ppc + 0.5), 0.0, 1.0) * 0.5
            c = col[None, None, :] * (1.0 - 0.35 * np.abs(v) / max(Wd, 1e-3))[..., None] * (1.0 + rib[..., None])
            rgb[iy, ix] = rgb[iy, ix] * (1.0 - cov[..., None]) + c * cov[..., None]
    for i, (cx, cy) in enumerate(pts[::2]):       # flowers: five petals, a darker throat, a stamen
        R = rng.uniform(2.2, 3.4) * ppc; a0 = rng.uniform(0, 2 * math.pi)
        col = flowers[rng.integers(len(flowers))] * rng.uniform(0.9, 1.1)
        cx += rng.uniform(-1, 1) * ppc * 2; cy += rng.uniform(-1, 1) * ppc * 2
        iy, ix, dx, dy = stamp(rgb, cx, cy, R + 2, None)
        rr = np.hypot(dx, dy); th = np.arctan2(dy, dx) + a0
        edge = R * (0.62 + 0.38 * np.abs(np.cos(2.5 * th)) ** 0.7)
        cov = np.clip(edge - rr, 0.0, 1.0)
        shade = 0.55 + 0.45 * np.clip(rr / R, 0.0, 1.0) - 0.12 * (np.abs(np.sin(2.5 * th)) < 0.12)
        c = col[None, None, :] * shade[..., None]
        st = np.clip(0.22 * R - rr, 0.0, 1.0)
        c = c * (1.0 - st[..., None]) + np.array([0.85, 0.62, 0.08], np.float32) * st[..., None]
        rgb[iy, ix] = rgb[iy, ix] * (1.0 - cov[..., None]) + c * cov[..., None]
    return rgb, np.zeros((N, N), np.float32), np.ones((N, N), np.float32)


def weave(rng, ppc, slub, twill=False):
    """A cloth's light and dark (mean 1) and its height: threads too fine for the tile, so their irregularity - slubs
    along both directions (linen), a diagonal rib (canvas / twill)."""
    yy, xx = np.mgrid[0:N, 0:N].astype(np.float32)
    a = blur(rng.random((N, 1)).astype(np.float32), 0.7) * np.ones((1, N), np.float32)
    b = blur(rng.random((1, N)).astype(np.float32).T, 0.7).T * np.ones((N, 1), np.float32)
    a = (a - a.mean()) / a.std(); b = (b - b.mean()) / b.std()
    thread = 0.5 * np.sin(xx * 2.2) * np.sin(yy * 2.2)
    if twill:
        thread = 0.6 * np.sin((xx + yy) * 1.9)
    h = thread + slub * (a * (0.6 + 0.4 * noise(rng, 9.0)) + b * (0.6 + 0.4 * noise(rng, 9.0)))
    lum = 1.0 + 0.045 * slub * (a + b) + 0.03 * noise(rng, 1.0) + 0.04 * noise(rng, 30.0)
    return lum.astype(np.float32), h.astype(np.float32)


def ditsy(rng, ppc, P):
    """Small flowers (their own colours) scattered on the person's colour."""
    own = np.zeros((N, N, 3), np.float32); tw = np.ones((N, N), np.float32)
    petal = np.array(P.get("petal", [0.82, 0.80, 0.74]), np.float32); eye = np.array(P.get("eye", [0.80, 0.52, 0.06]), np.float32)
    leaf = np.array(P.get("leaf", [0.10, 0.25, 0.10]), np.float32)
    step = P.get("spacing", 3.2) * ppc
    for y in np.arange(0, N, step):
        for x in np.arange(0, N, step):
            cx, cy = x + rng.uniform(-0.4, 0.4) * step, y + rng.uniform(-0.4, 0.4) * step
            R = rng.uniform(0.55, 0.95) * ppc; a0 = rng.uniform(0, 6.28)
            iy, ix, dx, dy = stamp(own, cx, cy, R * 2.4 + 2, None)
            rr = np.hypot(dx, dy); th = np.arctan2(dy, dx) + a0
            la = a0 + rng.uniform(1.5, 4.5)
            u = dx * math.cos(la) + dy * math.sin(la); v = -dx * math.sin(la) + dy * math.cos(la)
            lc = np.clip(0.33 * R * np.sin(np.clip(u / (2.2 * R), 0, 1) * math.pi) - np.abs(v), 0.0, 1.0) * (u > 0)
            cov = np.clip(R * (0.6 + 0.4 * np.abs(np.cos(2.5 * th))) - rr, 0.0, 1.0)
            ce = np.clip(0.3 * R - rr, 0.0, 1.0)
            c = petal[None, None, :] * (0.8 + 0.2 * np.clip(rr / R, 0, 1))[..., None]
            c = c * (1.0 - ce[..., None]) + eye * ce[..., None]
            o, t = own[iy, ix], tw[iy, ix]
            o = o * (1.0 - lc[..., None]) + leaf * lc[..., None]; t = t * (1.0 - lc)
            o = o * (1.0 - cov[..., None]) + c * cov[..., None]; t = t * (1.0 - cov)
            own[iy, ix], tw[iy, ix] = o, t
    return own, tw, np.ones((N, N), np.float32)


def smooth_noise(cells, seed):
    """Value noise on a cells x cells lattice that wraps, smoothstep between its points, N x N."""
    rng = np.random.default_rng(seed)
    g = rng.random((cells, cells)).astype(np.float32)
    idx = np.arange(N, dtype=np.float32) * cells / N
    i0 = np.floor(idx).astype(int) % cells
    i1 = (i0 + 1) % cells
    t = idx - np.floor(idx)
    t = t * t * (3.0 - 2.0 * t)
    rows = g[i0][:, i0] * (1 - t)[None, :] + g[i0][:, i1] * t[None, :]
    rows1 = g[i1][:, i0] * (1 - t)[None, :] + g[i1][:, i1] * t[None, :]
    return rows * (1 - t)[:, None] + rows1 * t[:, None]


def woodland(seed, tile_cm, blob_cm):
    """The soldiers' woodland camouflage (make_mh_people.py woodland_camo: the same four colours and thresholds), its blobs
    `blob_cm` across on the cloth whatever the tile's scale. Linear rgb."""
    c = max(4, int(round(tile_cm / blob_cm)))
    a = smooth_noise(c, seed) * 0.6 + smooth_noise(int(c * 2.35), seed + 1) * 0.3 + smooth_noise(int(c * 5.4), seed + 2) * 0.1
    b = smooth_noise(int(c * 1.2), seed + 5) * 0.6 + smooth_noise(int(c * 2.8), seed + 6) * 0.3 + smooth_noise(int(c * 5.8), seed + 7) * 0.1
    out = np.empty((N, N, 3), np.float32)
    out[:] = (0.105, 0.125, 0.060)
    out[a > 0.56] = (0.185, 0.150, 0.085)
    out[b > 0.60] = (0.060, 0.045, 0.030)
    out[(a < 0.36) & (b < 0.50)] = (0.022, 0.026, 0.020)
    return out


# THE NAME TAPE'S LETTERS (2026-12-11, agent uniform): a stroke font of our own - block capitals as a name tape's embroidery
# reads, each letter polylines on a grid 4 wide and 6 high (y up), drawn as strokes `STROKE` thick with round ends.
STROKE = 1.35
GLYPHS = {
    "A": [[(0, 0), (2, 6), (4, 0)], [(0.8, 2.3), (3.2, 2.3)]],
    "B": [[(0, 0), (0, 6), (2.8, 6), (3.6, 5.2), (3.6, 3.8), (2.8, 3), (0, 3)], [(2.8, 3), (3.9, 2.1), (3.9, 0.9), (3, 0), (0, 0)]],
    "C": [[(4, 5), (3, 6), (1, 6), (0, 5), (0, 1), (1, 0), (3, 0), (4, 1)]],
    "D": [[(0, 0), (0, 6), (2.5, 6), (4, 4.5), (4, 1.5), (2.5, 0), (0, 0)]],
    "E": [[(4, 6), (0, 6), (0, 0), (4, 0)], [(0, 3), (3, 3)]],
    "F": [[(4, 6), (0, 6), (0, 0)], [(0, 3), (3, 3)]],
    "G": [[(4, 5), (3, 6), (1, 6), (0, 5), (0, 1), (1, 0), (3, 0), (4, 1), (4, 2.8), (2.2, 2.8)]],
    "H": [[(0, 0), (0, 6)], [(4, 0), (4, 6)], [(0, 3), (4, 3)]],
    "I": [[(2, 0), (2, 6)], [(0.8, 6), (3.2, 6)], [(0.8, 0), (3.2, 0)]],
    "J": [[(4, 6), (4, 1), (3, 0), (1, 0), (0, 1)]],
    "K": [[(0, 0), (0, 6)], [(4, 6), (0, 2.2)], [(1.3, 3.4), (4, 0)]],
    "L": [[(0, 6), (0, 0), (4, 0)]],
    "M": [[(0, 0), (0, 6), (2, 2.5), (4, 6), (4, 0)]],
    "N": [[(0, 0), (0, 6), (4, 0), (4, 6)]],
    "O": [[(1, 0), (0, 1), (0, 5), (1, 6), (3, 6), (4, 5), (4, 1), (3, 0), (1, 0)]],
    "P": [[(0, 0), (0, 6), (3, 6), (4, 5), (4, 4), (3, 3), (0, 3)]],
    "Q": [[(1, 0), (0, 1), (0, 5), (1, 6), (3, 6), (4, 5), (4, 1), (3, 0), (1, 0)], [(2.6, 1.4), (4.1, -0.3)]],
    "R": [[(0, 0), (0, 6), (3, 6), (4, 5), (4, 4), (3, 3), (0, 3)], [(2, 3), (4, 0)]],
    "S": [[(4, 5), (3, 6), (1, 6), (0, 5), (0, 4), (1, 3), (3, 3), (4, 2), (4, 1), (3, 0), (1, 0), (0, 1)]],
    "T": [[(0, 6), (4, 6)], [(2, 6), (2, 0)]],
    "U": [[(0, 6), (0, 1), (1, 0), (3, 0), (4, 1), (4, 6)]],
    "V": [[(0, 6), (2, 0), (4, 6)]],
    "W": [[(0, 6), (1, 0), (2, 4), (3, 0), (4, 6)]],
    "X": [[(0, 0), (4, 6)], [(0, 6), (4, 0)]],
    "Y": [[(0, 6), (2, 3), (4, 6)], [(2, 3), (2, 0)]],
    "Z": [[(0, 6), (4, 6), (0, 0), (4, 0)]],
    "0": [[(1, 0), (0, 1), (0, 5), (1, 6), (3, 6), (4, 5), (4, 1), (3, 0), (1, 0)], [(0.6, 0.8), (3.4, 5.2)]],
    "1": [[(1, 5), (2, 6), (2, 0)], [(1, 0), (3, 0)]],
    "2": [[(0, 5), (1, 6), (3, 6), (4, 5), (4, 4), (0, 0), (4, 0)]],
    "3": [[(0, 5), (1, 6), (3, 6), (4, 5), (4, 4), (3, 3), (1.5, 3)], [(3, 3), (4, 2), (4, 1), (3, 0), (1, 0), (0, 1)]],
    "4": [[(3, 0), (3, 6), (0, 2), (4, 2)]],
    "5": [[(4, 6), (0, 6), (0, 3.4), (3, 3.4), (4, 2.4), (4, 1), (3, 0), (1, 0), (0, 1)]],
    "6": [[(4, 5), (3, 6), (1, 6), (0, 5), (0, 1), (1, 0), (3, 0), (4, 1), (4, 2.4), (3, 3.4), (0, 3.4)]],
    "7": [[(0, 6), (4, 6), (1.5, 0)]],
    "8": [[(1, 3), (0, 4), (0, 5), (1, 6), (3, 6), (4, 5), (4, 4), (3, 3), (1, 3), (0, 2), (0, 1), (1, 0), (3, 0), (4, 1), (4, 2), (3, 3)]],
    "9": [[(0, 1), (1, 0), (3, 0), (4, 1), (4, 5), (3, 6), (1, 6), (0, 5), (0, 3.6), (1, 2.6), (4, 2.6)]],
    "-": [[(0.8, 3), (3.2, 3)]],
    ".": [[(1.9, 0.2), (2.1, 0.2)]],
}
GAP = 1.5                                         # (between letters, grid units)


def text_strokes(text, cx, cy, h):
    """The segments ((x0, y0), (x1, y1)) of `text` (pattern cm) centred on (cx, cy), capitals h cm high; and the strokes'
    half width (cm). Unknown characters are spaces."""
    s = h / 6.0
    adv = [4.0 if c.upper() in GLYPHS else 3.0 for c in text]
    width = sum(adv) + GAP * max(len(text) - 1, 0)
    x = cx - 0.5 * width * s
    segs = []
    for c, a in zip(text, adv):
        for line in GLYPHS.get(c.upper(), []):
            for (x0, y0), (x1, y1) in zip(line[:-1], line[1:]):
                segs.append(((x + x0 * s, cy + (y0 - 3.0) * s), (x + x1 * s, cy + (y1 - 3.0) * s)))
        x += (a + GAP) * s
    return segs, 0.5 * STROKE * s


def make_tile(pat, panels, ns, cells, tile_cm):
    P = pat.get("print", {})
    rng = np.random.default_rng(int(P.get("seed", 7)))
    ppc = N / tile_cm                              # texels a cm
    kind = P.get("kind", "linen")
    rough = float(P.get("rough", 0.85))
    if kind == "tropical":
        own, tw, lum = tropical(rng, ppc, P)
        _, h = weave(rng, ppc, 0.3)
    elif kind == "ditsy":
        own, tw, _ = ditsy(rng, ppc, P)
        lum, h = weave(rng, ppc, 0.4)
    elif kind == "camo":                          # (2026-12-11, agent uniform: the soldiers' woodland pattern, a twill under it)
        lum, h = weave(rng, ppc, float(P.get("slub", 0.35)), twill=True)
        own = woodland(int(P.get("seed", 7)), tile_cm, float(P.get("camo_cm", 9.0))) * np.clip(lum, 0.7, 1.3)[..., None]
        tw = np.zeros((N, N), np.float32)
    else:
        lum, h = weave(rng, ppc, float(P.get("slub", 1.0)), twill=(kind == "canvas"))
        own, tw = np.zeros((N, N, 3), np.float32), np.ones((N, N), np.float32)
    if pat.get("kind", "own") in ("own", "shoes"):
        tw = np.zeros((N, N), np.float32)
    yy, xx = np.mgrid[0:N, 0:N].astype(np.float32) + 0.5
    if kind in ("stripe", "check"):               # (woven patterns: the person's colour and white - along each panel's grain, the tile's columns)
        white = np.array(P.get("white", [0.78, 0.77, 0.73]), np.float32)
        def bars(t, on, off):
            ph = np.mod(t, on + off)
            return np.clip(np.minimum(ph, on - ph) + 0.5, 0.0, 1.0)
        if kind == "stripe":
            tw = bars(xx, float(P.get("stripe_cm", 0.7)) * ppc, float(P.get("gap_cm", 0.7)) * ppc)
        else:
            c_ = float(P.get("check_cm", 1.0)) * ppc
            tw = 0.5 * (bars(xx, c_, c_) + bars(yy, c_, c_))
        tw = tw.astype(np.float32)
        own = np.broadcast_to(white, (N, N, 3)).copy()
    ev = lambda x: float(eval(x, {"__builtins__": {}}, ns)) if isinstance(x, str) else float(x)
    trim = np.array(P.get("trim", [0.75, 0.72, 0.64]), np.float32)
    # every panel: a seam line a little inside its outline (stitching: the cloth a shade darker, pressed in)
    geo = {}
    for p in panels:
        q = np.concatenate([p.edges[e][:-1] for e in p.order])
        bx0, by0 = q[:, 0].min(), q[:, 1].min(); bw, bh = q[:, 0].max() - bx0, q[:, 1].max() - by0
        cu, cv, cw, ch = cells[p.name]
        to_px = lambda x, y, a=(bx0, by0, bw, bh, cu, cv, cw, ch): ((a[4] + (x - a[0]) / a[2] * a[6]) * N, (a[5] + (1.0 - (y - a[1]) / a[3]) * a[7]) * N)
        geo[p.name] = to_px
        px = np.array([to_px(x, y) for x, y in q])
        x0, x1 = max(int(px[:, 0].min()) - 3, 0), min(int(px[:, 0].max()) + 4, N)
        y0, y1 = max(int(px[:, 1].min()) - 3, 0), min(int(px[:, 1].max()) + 4, N)
        gx, gy = xx[y0:y1, x0:x1], yy[y0:y1, x0:x1]
        pts = np.stack([gx.ravel(), gy.ravel()], 1)
        dist = np.full(len(pts), 1e9, np.float32)
        for i in range(len(px)):
            a, b = px[i], px[(i + 1) % len(px)]
            ab = b - a
            t = np.clip(((pts - a) @ ab) / max(float(ab @ ab), 1e-9), 0.0, 1.0)
            dist = np.minimum(dist, np.hypot(pts[:, 0] - (a[0] + t * ab[0]), pts[:, 1] - (a[1] + t * ab[1])))
        dist = dist.reshape(gx.shape) / ppc       # (cm from the outline)
        line = np.clip(1.0 - np.abs(dist - 0.7) / (0.9 / ppc), 0.0, 1.0)
        lum[y0:y1, x0:x1] *= 1.0 - 0.22 * line
        own[y0:y1, x0:x1] *= (1.0 - 0.3 * line)[..., None]
        h[y0:y1, x0:x1] -= 1.2 * line
    ovl = P.get("overlays", [])
    if isinstance(ovl, str):                       # ("@<name>": the pattern's shared list - "overlays": {"<name>": [...]})
        ovl = pat.get("overlays", {}).get(ovl.lstrip("@"), [])
    for o in ovl:
        to_px = geo[o["panel"]]
        col = np.array(o.get("colour", trim), np.float32)
        if o["type"] == "button":
            cx, cy = to_px(ev(o["at"][0]), ev(o["at"][1])); R = float(o.get("r", 0.6)) * ppc
            x0, x1, y0, y1 = int(cx - R - 3), int(cx + R + 4), int(cy - R - 3), int(cy + R + 4)
            rr = np.hypot(xx[y0:y1, x0:x1] - cx, yy[y0:y1, x0:x1] - cy)
            cov = np.clip(R - rr + 0.5, 0.0, 1.0)
            holes = np.clip(0.22 * R - np.minimum(np.hypot(xx[y0:y1, x0:x1] - cx - 0.3 * R, yy[y0:y1, x0:x1] - cy), np.hypot(xx[y0:y1, x0:x1] - cx + 0.3 * R, yy[y0:y1, x0:x1] - cy)) + 0.5, 0.0, 1.0)
            c = col[None, None, :] * (0.75 + 0.25 * np.clip(rr / R, 0, 1))[..., None] * (1.0 - 0.7 * holes[..., None])
            own[y0:y1, x0:x1] = own[y0:y1, x0:x1] * (1.0 - cov[..., None]) + c * cov[..., None]
            tw[y0:y1, x0:x1] *= 1.0 - cov
            h[y0:y1, x0:x1] += 4.0 * cov * (1.0 - 0.5 * np.clip(1.0 - rr / R, 0, 1)) + 1.5 * np.clip(R + 2 - rr, 0, 1)
        elif o["type"] in ("band", "box"):        # a stitched strip (a placket, a waistband) or a stitched outline (a pocket)
            ax, ay = to_px(ev(o["from"][0]), ev(o["from"][1])); bx, by = to_px(ev(o["to"][0]), ev(o["to"][1]))
            x0, x1, y0, y1 = int(min(ax, bx)), int(max(ax, bx)) + 1, int(min(ay, by)), int(max(ay, by)) + 1
            gx, gy = xx[y0:y1, x0:x1], yy[y0:y1, x0:x1]
            dd = np.minimum(np.minimum(gx - x0, x1 - gx), np.minimum(gy - y0, y1 - gy)) / ppc
            if o["type"] == "box" and o.get("open_top", True):
                dd = np.minimum(np.minimum(gx - x0, x1 - gx), y1 - gy) / ppc
            line = np.clip(1.0 - np.abs(dd - 0.3) / (0.9 / ppc), 0.0, 1.0)
            lum[y0:y1, x0:x1] *= (1.0 - 0.25 * line) * float(o.get("shade", 0.96))
            own[y0:y1, x0:x1] *= ((1.0 - 0.3 * line) * float(o.get("shade", 0.96)))[..., None]
            h[y0:y1, x0:x1] += 1.0 - 1.5 * line
            if "fill" in o:                       # (a strip in its own colour: a drawstring, a trim)
                f = np.array(o["fill"], np.float32)
                own[y0:y1, x0:x1] = f * lum[y0:y1, x0:x1, None]; tw[y0:y1, x0:x1] = 0.0
        elif o["type"] == "text":                 # (letters embroidered: a name tape - text_strokes, the stroke font above)
            segs, hw_cm = text_strokes(o["text"], ev(o["at"][0]), ev(o["at"][1]), ev(o.get("h", 1.3)))
            px_segs = [(to_px(*a), to_px(*b)) for a, b in segs]
            ax_, ay_ = to_px(ev(o["at"][0]), ev(o["at"][1])); bx_, by_ = to_px(ev(o["at"][0]) + 1.0, ev(o["at"][1]))
            hw = hw_cm * math.hypot(bx_ - ax_, by_ - ay_)       # (the panel's own texels a cm: a tape may have more - sew.py "uv_scale")
            allp = np.array([p for s_ in px_segs for p in s_])
            x0, x1 = max(int(allp[:, 0].min() - hw) - 3, 0), min(int(allp[:, 0].max() + hw) + 4, N)
            y0, y1 = max(int(allp[:, 1].min() - hw) - 3, 0), min(int(allp[:, 1].max() + hw) + 4, N)
            gx, gy = xx[y0:y1, x0:x1], yy[y0:y1, x0:x1]
            d = np.full(gx.shape, 1e9, np.float32)
            for (ax, ay), (bx, by) in px_segs:
                abx, aby = bx - ax, by - ay
                t = np.clip(((gx - ax) * abx + (gy - ay) * aby) / max(abx * abx + aby * aby, 1e-9), 0.0, 1.0)
                d = np.minimum(d, np.hypot(gx - (ax + t * abx), gy - (ay + t * aby)))
            cov = np.clip(hw - d + 0.5, 0.0, 1.0)
            # (the thread: a little light along each stroke's middle, darker at its edge - satin stitches catch the light)
            c = col[None, None, :] * (0.8 + 0.4 * np.clip(1.0 - d / max(hw, 1e-3), 0.0, 1.0))[..., None]
            own[y0:y1, x0:x1] = own[y0:y1, x0:x1] * (1.0 - cov[..., None]) + c * cov[..., None]
            tw[y0:y1, x0:x1] *= 1.0 - cov
            h[y0:y1, x0:x1] += 2.0 * cov
    # the tile: the person's colour over the cloth's shade (mean 0.5), the garment's own colours elsewhere
    shade = lum * 0.5 / max(float((lum * tw).sum() / max(float(tw.sum()), 1e-6)), 1e-6) if tw.sum() > 0 else lum * 0.5
    own = own * np.clip(lum, 0.6, 1.3)[..., None] if kind in ("tropical",) else own
    rgb = tw[..., None] * np.clip(shade, 0.0, 1.0)[..., None] + (1.0 - tw[..., None]) * own
    c = np.zeros((N, N, 4), np.float32)
    c[..., 0:3] = srgb(rgb)
    c[..., 3] = tw if pat.get("kind", "own") not in ("own", "shoes") else 1.0
    k = float(P.get("bump", 0.10))
    gx = (np.roll(h, -1, 1) - np.roll(h, 1, 1)) * k; gy = (np.roll(h, -1, 0) - np.roll(h, 1, 0)) * k
    inv = 1.0 / np.sqrt(gx * gx + gy * gy + 1.0)
    n = np.zeros((N, N, 4), np.float32)
    n[..., 0] = 0.5 - 0.5 * gx * inv
    n[..., 1] = 0.5 + 0.5 * gy * inv
    n[..., 2] = rough
    n[..., 3] = 0.5
    u8 = lambda x: (np.clip(x, 0.0, 1.0) * 255.0 + 0.5).astype(np.uint8)
    return u8(c), u8(n)
