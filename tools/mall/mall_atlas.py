# The shopping centre's atlas (texture slot kTexMall + 1, assets/places/mall/tex/atlas.png, 4096 x 4096): where each
# picture is - in pixels, v = 0 the TOP row (as the game loads it). Read by make_mall_tex.py (which paints it) and by
# make_mall.py (which maps the model's uv onto it). Keep the two in step by importing this file in both.
A = 4096

MENU = [(i * 1024, 0, 1024, 576) for i in range(4)]            # the food court's three menu boards, the cafe's
SCREEN = [(i * 1024, 576, 1024, 576) for i in range(4)]        # televisions: a landscape, a headphones advert, a sale, the centre's directory
POSTER = [(i * 682, 1152, 682, 1024) for i in range(6)]        # 2:3 posters: fashion, sport, toys, optician, pharmacy, books
PRINT = [(i * 256, 2176, 256, 256) for i in range(16)]         # garment cloth: plains, stripes, checks, denim, knit, florals ...
SPINE_Y, SPINE_H, SPINE_W, SPINES = 2432, 256, 32, 128         # book spines side by side
SHOEBOX = [(i * 256, 2688, 256, 256) for i in range(8)]        # shoe box ends
TOYBOX = [(2048 + i * 256, 2688, 256, 256) for i in range(8)]  # toy box fronts
SIGN = [(i * 512, 2944, 512, 256) for i in range(8)]           # signs: TOILETS, EXIT, FOOD COURT, INFORMATION, SALE, NEW IN, PHARMACY, CHECKOUT
DEVICE = [(i * 256, 3200, 256, 256) for i in range(8)]         # small screens: phones, tablets, laptops on display
PACK = [(2048 + i * 256, 3200, 256, 256) for i in range(8)]    # medicine and cosmetics boxes (a front each)
COVER = [(i * 256, 3456, 256, 256) for i in range(16)]         # book covers face up on the tables
LENS = [(i * 256, 3712, 256, 256) for i in range(4)]           # the optician's eye chart, frame cards
# The oak slat walls as a picture (2026-12-10, agent "mallfix"; mall_inside.py slat_panel): SLAT_N slats across (64 px a
# slat and its gap: the slat the middle 28), SLAT_M metres up. Periodic both ways and painted on over the whole free
# corner round it (x 2048 .. 4096, y 3712 .. 4096), so a wall is laid with pieces of the cell and its mips never meet a
# neighbour's picture.
SLATS = (2560, 3776, 1024, 256)
SLAT_N, SLAT_M = 16, 2.4
SIGNS = ['TOILETS', 'EXIT', 'FOOD COURT', 'INFORMATION', 'SALE', 'NEW IN', 'PHARMACY', 'CHECKOUT']


def uv(rect, u, v, inset=2.0):
    """A point (u, v in 0..1 over the rect, v = 0 at its top) -> the atlas' uv."""
    x, y, w, h = rect
    return ((x + inset + u * (w - 2 * inset)) / A, (y + inset + v * (h - 2 * inset)) / A)


def spine(k):
    return (SPINE_W * (k % SPINES), SPINE_Y, SPINE_W, SPINE_H)


# Solid swatches (64 x 64) for the parts of products that are one colour: a hanger, pages, a frame, a cap.
SWATCH_COLS = {'black': (0.03, 0.03, 0.035), 'white': (0.95, 0.95, 0.94), 'cream': (0.93, 0.89, 0.80), 'grey': (0.45, 0.45, 0.47),
               'silver': (0.78, 0.79, 0.81), 'wood': (0.55, 0.38, 0.22), 'tortoise': (0.30, 0.16, 0.07), 'gold': (0.80, 0.62, 0.30),
               'red': (0.70, 0.08, 0.08), 'blue': (0.10, 0.25, 0.60), 'green': (0.12, 0.45, 0.25), 'yellow': (0.92, 0.75, 0.15),
               'pink': (0.92, 0.60, 0.68), 'tan': (0.75, 0.60, 0.42), 'navy': (0.07, 0.09, 0.20), 'glass': (0.80, 0.88, 0.90)}
SWATCH = {k: (1024 + 64 * i, 3712, 64, 64) for i, k in enumerate(SWATCH_COLS)}


def swatch_uv(name):
    x, y, w, h = SWATCH[name]
    return ((x + w / 2) / A, (y + h / 2) / A)
