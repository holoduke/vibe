# The bottle labels of the beach bar (2026-12-06): the table shared by make_labels.py (packs the
# pictures), tools/shop/make_goods.py (puts the packed sheet into the goods atlas) and make_beach.py
# (the bottles and their uv). exec'd, not imported. Every name and design is invented.
#
# WHERE THEY ARE: the goods atlas (assets/shop/goods.png, 4096 x 4096, texture slot kTexGoods) is a
# grid of 512 px blocks of which the mart's goods use the first 49. The labels have the other 15:
# cells of 384 x 512 px, nine in the block row at y 3072 from x 512 and ten in the row at y 3584.
# A label's picture is 368 x 496 in its cell, the 8 px round it its own edge repeated (so the small
# mip levels do not pull in the neighbour).
LABEL_ATLAS = 4096
LABEL_FIRST_BLOCK = 49                  # make_goods.py stops if the goods ever need this block
LABEL_CELL = (384, 512)
LABEL_PAD = 8
LABEL_ASPECT = (LABEL_CELL[0] - 2 * LABEL_PAD) / float(LABEL_CELL[1] - 2 * LABEL_PAD)      # width / height of the print


def label_cell(i):
    """The cell of label i in the atlas: (x0, y0), pixels from the top left."""
    return (512 + 384 * i, 3072) if i < 9 else (384 * (i - 9), 3584)


def label_uv(i):
    """The print of label i: (u0, v0, u1, v1), v = 0 at the top of the picture."""
    x, y = label_cell(i)
    A = float(LABEL_ATLAS)
    return ((x + LABEL_PAD) / A, (y + LABEL_PAD) / A, (x + LABEL_CELL[0] - LABEL_PAD) / A, (y + LABEL_CELL[1] - LABEL_PAD) / A)


# (file l<index>.png, the name on it, what it is, the paper under a picture that came with clear parts,
#  the glass it is bottled in, the cap / capsule, the bottle shapes it is sold in, what is in it - a name of LIQUIDS)
# shapes: 'wine', 'squat', 'tall', 'round' (make_beach.py bottle kinds 0..3), 'square', 'beer'
LABELS = [
    ('MARRAM GOLD',      'aged rum',          (1.00, 1.00, 1.00), 'glass_a', 'brass',   ('squat', 'round', 'square'), 'amber'),
    ('BLACK GULL',       'spiced rum',        (0.03, 0.03, 0.03), 'glass_k', 'p_black', ('squat', 'square', 'round'), 'dark'),
    ('PIER NINE',        'white rum',         (1.00, 1.00, 1.00), 'glass_c', 'p_navy',  ('tall', 'squat', 'square'), 'clear'),
    ('SHOAL',            'coastal dry gin',   (0.78, 0.90, 0.92), 'glass_b', 'chrome',  ('tall', 'square'), 'blue'),
    ('WRACKLINE',        'botanical gin',     (1.00, 1.00, 1.00), 'glass_g', 'p_black', ('squat', 'round', 'square'), 'clear'),
    ('BLUFFHEAD',        'single malt whisky', (1.00, 1.00, 1.00), 'glass_a', 'p_black', ('squat', 'tall', 'square'), 'amber'),
    ('DUNMARROW',        'blended whisky',    (0.03, 0.15, 0.08), 'glass_a', 'brass',   ('round', 'squat', 'square'), 'amber'),
    ('WINTERTIDE',       'vodka',             (1.00, 1.00, 1.00), 'glass_c', 'chrome',  ('tall', 'square'), 'clear'),
    ('CASA SALADA',      'tequila blanco',    (1.00, 1.00, 1.00), 'glass_c', 'p_teal',  ('round', 'squat', 'square'), 'clear'),
    ('SOL DE MAREA',     'tequila reposado',  (1.00, 1.00, 1.00), 'glass_a', 'p_red',   ('round', 'squat', 'square'), 'gold'),
    ('NARANJA DEL FARO', 'orange liqueur',    (1.00, 1.00, 1.00), 'glass_o', 'p_cream', ('tall', 'squat', 'square'), 'orange'),
    ('MOCHA TIDE',       'coffee liqueur',    (1.00, 1.00, 1.00), 'glass_k', 'brass',   ('squat', 'round', 'square'), 'dark'),
    ('VERDELLA',         'herbal liqueur',    (0.02, 0.20, 0.12), 'glass_g', 'brass',   ('tall', 'round'), 'green'),
    ('AMARO SCOGLIERA',  'bitter aperitivo',  (1.00, 1.00, 1.00), 'glass_r', 'p_cream', ('tall', 'squat'), 'red'),
    ('TIDELINE',         'beach lager',       (1.00, 1.00, 1.00), 'glass_a', 'p_yellow', ('beer',), 'beer'),
    ('REEF BREAK',       'pale ale',          (1.00, 1.00, 1.00), 'glass_g', 'p_red',   ('beer',), 'beer'),
    ('GULLSWEEP',        'dry white wine',    (1.00, 1.00, 1.00), 'glass_g', 'brass',   ('wine',), 'whitewine'),
    ('EMBERCOVE',        'reserve red wine',  (1.00, 1.00, 1.00), 'glass_k', 'p_red',   ('wine',), 'redwine'),
]

# WHAT IS IN THE BOTTLES AND GLASSES. Glass is drawn after the lighting, over what is behind it, so the
# drink is plain solid geometry inside the bottle - and to cost no draw of its own it is part of the
# labels' material: every drink's colour is a 64 px tile of the spare cell (number 18), read at the
# tile's middle. 'clear' (vodka, white rum, tequila blanco, the botanical gin) is only its surface: a clear drink in clear
# glass shows by its level, a solid body would be milk.
LIQUIDS = [
    ('amber',     (0.70, 0.36, 0.06)),      # whisky, aged rum
    ('gold',      (0.82, 0.55, 0.12)),      # rested tequila
    ('dark',      (0.13, 0.06, 0.03)),      # black rum, coffee liqueur
    ('clear',     (0.78, 0.85, 0.88)),      # (the surface alone)
    ('blue',      (0.55, 0.78, 0.86)),      # the coastal gin
    ('orange',    (0.93, 0.48, 0.07)),
    ('green',     (0.33, 0.60, 0.18)),
    ('red',       (0.74, 0.09, 0.07)),
    ('beer',      (0.86, 0.58, 0.10)),
    ('whitewine', (0.56, 0.50, 0.20)),
    ('redwine',   (0.28, 0.03, 0.07)),
    ('pink',      (0.92, 0.42, 0.50)),      # (cocktails)
    ('lime',      (0.70, 0.82, 0.30)),
]


def liquid_tile(name):
    """The tile of a drink's colour in the atlas: (x0, y0), 64 px a side."""
    k = [n for n, c in LIQUIDS].index(name)
    x, y = label_cell(18)
    return (x + 64 * (k % 6), y + 64 * (k // 6))


def liquid_uv(name):
    x, y = liquid_tile(name)
    return ((x + 32) / float(LABEL_ATLAS), (y + 32) / float(LABEL_ATLAS))
