# Packs Kestrel Court's brand artwork into ONE atlas (2026-12-10, agent "brand"):
#   "C:\Program Files\Blender Foundation\Blender 5.3\blender.exe" -b --python tools/mall/make_brand_tex.py
# In:  tools/mall/brand_src/*.png (the generated artwork, README.txt there; sRGB, straight alpha)
# Out: assets/places/mall/tex/brand.png, 4096 x 4096, opaque (layout: tools/mall/mall_brand.py) - texture slot kTexMall + 2,
#      mip-mapped and block-compressed by the game's texture cache like every other picture (world_textures.cpp).
# Only the light-on-dark versions are packed, each composited onto the charcoal panel it stands on (the engine has no
# alpha test for a self-lit part: the texture IS the sign's light, so the panel is dark and the logo glows). Scaling is
# area-weighted in premultiplied colour, so a mark's edge does not take a fringe of the transparent pixels' colour.
import bpy, os, sys
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, '..', '..'))
sys.path.insert(0, HERE)
import mall_brand as B
SRC = os.path.join(HERE, 'brand_src')
OUT = os.path.join(ROOT, 'assets', 'places', 'mall', 'tex')


def log(*a): print('[brandtex]', *a, flush=True)


def load(name):
    """An RGBA picture, row 0 the top, sRGB values 0..1, straight alpha."""
    img = bpy.data.images.load(os.path.join(SRC, name))
    img.alpha_mode = 'STRAIGHT'
    w, h = img.size
    px = np.array(img.pixels[:], np.float32).reshape(h, w, 4)[::-1].copy()
    bpy.data.images.remove(img)
    return px


def _weights(n_in, n_out):
    """The area each output pixel takes of each input pixel (rows sum to 1)."""
    W = np.zeros((n_out, n_in), np.float32)
    s = n_in / n_out
    for o in range(n_out):
        a, b = o * s, (o + 1) * s
        i0, i1 = int(np.floor(a)), int(np.ceil(b))
        for i in range(i0, min(i1, n_in)):
            W[o, i] = min(b, i + 1) - max(a, i)
    return W / W.sum(1, keepdims=True)


def resize(px, w, h):
    """Area resampling of a straight-alpha RGBA picture, done in premultiplied colour."""
    pm = px.copy(); pm[..., :3] *= pm[..., 3:4]
    Wy, Wx = _weights(px.shape[0], h), _weights(px.shape[1], w)
    out = np.einsum('oh,hwc->owc', Wy, pm)
    out = np.einsum('pw,owc->opc', Wx, out)
    a = out[..., 3:4]
    out[..., :3] = np.where(a > 1e-5, out[..., :3] / np.maximum(a, 1e-5), 0.0)
    return out


def over(dst, x, y, px):
    """Composite a straight-alpha picture onto the opaque canvas at (x, y) (in sRGB values, as the artwork was drawn)."""
    h, w = px.shape[:2]
    a = px[..., 3:4]
    dst[y:y + h, x:x + w] = px[..., :3] * a + dst[y:y + h, x:x + w] * (1.0 - a)


def frame(dst, rect, inset, width, col):
    x, y, w, h = rect
    x0, y0, x1, y1 = x + inset, y + inset, x + w - inset, y + h - inset
    dst[y0:y0 + width, x0:x1] = col; dst[y1 - width:y1, x0:x1] = col
    dst[y0:y1, x0:x0 + width] = col; dst[y0:y1, x1 - width:x1] = col


def name_only(px):
    """The name of a wordmark without its mark: the lockup is the mark, a gap, the name - cut after the first run of
    empty columns that follows the mark, and trimmed to what is drawn."""
    col = px[..., 3].max(0) > 0.02
    n = len(col)
    x = int(np.nonzero(col)[0][0])
    while x < n:
        if col[x]: x += 1; continue
        run = 0
        while x + run < n and not col[x + run]: run += 1
        x += run
        if run >= 24: break
    rows = np.nonzero(px[:, x:, 3].max(1) > 0.02)[0]
    xe = np.nonzero(col)[0][-1] + 1
    return px[rows[0]:rows[-1] + 1, x:xe]


def main():
    C = np.empty((B.A, B.A, 3), np.float32)
    C[:] = B.CHARCOAL
    for slug, r in B.WORD.items():
        over(C, r[0], r[1], resize(load(slug + '_word_dark.png'), r[2], r[3]))
    for slug, r in B.MARK.items():
        m = 24 * r[2] // 512                                     # (a margin of panel round the mark)
        over(C, r[0] + m, r[1] + m, resize(load(slug + '_mark.png'), r[2] - 2 * m, r[3] - 2 * m))
    x, y, w, h = B.PYLON
    over(C, x, y, resize(load('kestrel_court_pylon.png'), w, h))
    for slug, (x, y, w, h) in B.BANNER.items():
        if slug == 'kestrel_court':
            over(C, x, y, resize(load('kestrel_court_banner.png'), w, h))
            continue
        # a shop's banner in the centre's likeness: the gold frame, the shop's mark, its name under it
        frame(C, (x, y, w, h), 18, 5, B.GOLD)
        over(C, x + 64, y + 240, resize(load(slug + '_mark.png'), w - 128, w - 128))
        nm = name_only(load(slug + '_word_dark.png'))
        nw = w - 80
        nh = max(1, int(round(nw * nm.shape[0] / nm.shape[1])))
        over(C, x + 40, y + 240 + (w - 128) + 90, resize(nm, nw, nh))
    img = bpy.data.images.new('brand', B.A, B.A, alpha=True)
    px = np.ones((B.A, B.A, 4), np.float32)
    px[..., :3] = np.clip(C, 0, 1)
    img.pixels.foreach_set(np.ascontiguousarray(px[::-1]).ravel())
    img.filepath_raw = os.path.join(OUT, 'brand.png'); img.file_format = 'PNG'
    img.save()
    bpy.data.images.remove(img)
    log('wrote brand.png', B.A, 'x', B.A)


main()
