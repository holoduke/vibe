# KESTREL COURT'S BRAND ATLAS (2026-12-10, agent "brand") - the layout of assets/places/mall/tex/brand.png (texture slot
# kTexMall + 2, world_textures.cpp), shared by make_brand_tex.py (which packs it) and make_mall.py / mall_inside.py /
# mall_shops.py / mall_roads.py (which map the signs' uv onto it). Keep the three in step by importing this file.
#
# The artwork (generated; all names invented) is tools/mall/brand_src/ - per unit <slug>_mark.png (1024^2), _mark_light,
# _word_dark (2048 x 512), _word_light, and the centre's opaque pylon (512 x 1536) and banner (512 x 1280) panels. Only
# the LIGHT-ON-DARK versions are packed: every sign of the centre is self-lit, letters lit on a dark panel - the texture
# is the light (cube.frag, a self-lit textured part), so the charcoal panel stays dark at night and the logo glows.
# The engine draws mesh parts opaque (no alpha test on a self-lit part), so each picture is composited here onto the
# panel it sits on (charcoal #1E1E20, the pylon's and banner's own ground) and every cell is opaque.
A = 4096
CHARCOAL = (0x1E / 255.0, 0x1E / 255.0, 0x20 / 255.0)
GOLD = (0xD9 / 255.0, 0xA8 / 255.0, 0x5C / 255.0)

# slug -> the name on it (for the scripts' notes; the sign shows the artwork)
UNITS = {
    'kestrel_court': 'KESTREL COURT', 'fernley_rook': 'Fernley & Rook', 'bigbarn': 'Bigbarn Foods', 'pello': 'Pello Shoes',
    'miru': 'Miru Books', 'tandem': 'Tandem Sport', 'saltline': 'Saltline Surf', 'lumo': 'Lumo Optic', 'dapple': 'Dapple Kids',
    'quill_ink': 'Quill & Ink', 'nookery': 'Nookery Home', 'voltworks': 'Voltworks', 'sorrel': 'Sorrel Pharmacy',
    'copper_kettle': 'Copper Kettle', 'lantern_noodles': 'Lantern Noodles', 'ember_bun': 'Ember & Bun', 'hearth_crumb': 'Hearth & Crumb',
}
ORDER = list(UNITS)

# THE CELLS, in pixels, v = 0 the TOP row (as the game loads it).
# Wordmarks (mark + name, 4 : 1): the centre and the two anchors at full size, 2048 x 512 (the porch, the anchors' fronts
# and side walls are 6 - 16 m wide); the shops at 1024 x 256.
WORD = {'kestrel_court': (0, 0, 2048, 512), 'bigbarn': (2048, 0, 2048, 512), 'fernley_rook': (0, 512, 2048, 512)}
_small = [(2048, 512), (3072, 512), (2048, 768), (3072, 768)] + [(x, y) for y in (1024, 1280, 1536, 1792) for x in (0, 1024, 2048, 3072)]
for _k, _s in enumerate([s for s in ORDER if s not in WORD]):
    WORD[_s] = (_small[_k][0], _small[_k][1], 1024, 256)
# Marks (1 : 1, 512): the blade signs into the galleria, the banners' alternates, the direction boards' small mark.
_marks = [(x, y) for y in (2048, 2560, 3072) for x in (2048, 2560, 3072, 3584)] + [(x, 3584) for x in range(0, 4096, 512)]
MARK = {s: (_marks[k][0], _marks[k][1], 512, 512) for k, s in enumerate(ORDER)}
# The centre's own panels as drawn (gold frame on charcoal), and two shop banners made here in their likeness.
PYLON = (0, 2048, 512, 1536)
BANNER = {'kestrel_court': (512, 2048, 512, 1280), 'saltline': (1024, 2048, 512, 1280), 'dapple': (1536, 2048, 512, 1280)}
# (free: 512 .. 2048 x 3328 .. 3584)


def uv(rect, u, v, inset=2.0):
    """A point (u, v in 0..1 over the rect, v = 0 at its top) -> the atlas' uv (the same rule as mall_atlas.uv)."""
    x, y, w, h = rect
    return ((x + inset + u * (w - 2 * inset)) / A, (y + inset + v * (h - 2 * inset)) / A)


def aspect(rect): return rect[2] / rect[3]
