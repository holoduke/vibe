# KESTREL COURT'S SHOPS (2026-12-10, agent mall2) - read by make_mall.py into its own namespace after mall_inside.py
# (whose writers and templates it uses): every shop's room and dressing, the two anchors, the food court, the cafe,
# and `inside()` that puts all of the inside together. See mall_inside.py's head for the design.


# ------------------------------------------------------------------ the shops
def shop_common(zone, x0, y0, x1, y1, open_side, floor, kind_lights='grid', aisle=0.0):
    """Every shop: its room, its ceiling lights, its lamps (light_in), the nav: a node at the door, a path inside
    (`aisle`: how far from the middle the shop's walk runs - the layouts keep it clear). A shop south of the galleria
    has its car park window at its back: a WALL stands 1.6 m in from the glass, floor to ceiling (2026-12-10, agent
    "mall3": it was a partition 2.6 m high - over it the shop looked out at trees and sky through the window's head) -
    the window's display before it (inside()), the shop's back wall behind it.
    Returns (middle x, door y, middle y, back y, front y)."""
    shop_room(x0, y0, x1, y1, floor, open_side, glass_side=('S' if open_side == 'N' else None))
    xm = (x0 + x1) / 2
    if open_side == 'N':
        with part('s'):                                  # (the shell's: it carries the room's light at night, on both faces)
            fN('wall_w', x0, x1, FL, SH_C, y0 + 1.62)
        collide((x0, y0 + 1.5, 0), (x1, y0 + 1.62, SH_C))
        y0 = y0 + 1.62
    with part(zone):
        if kind_lights == 'grid': light_grid(x0 + 0.6, y0 + 0.6, x1 - 0.6, y1 - 0.6, SH_C - 0.001, 2.4, 2.6, 0.075)
        else:
            for j in range(int((y1 - y0) / 3.0)):
                yy = y0 + 1.5 + j * 3.0
                panel_light(xm - 2.4, yy - 0.3, xm + 2.4, yy + 0.3, SH_C - 0.001)
        # track lights along the side walls (accent on the walls' goods)
        for (xw, aim) in ((x0 + 1.0, -1), (x1 - 1.0, 1)):
            # (`lampcan`: the track and its cans are a self-lit black - place.pkg - so they are not in the ray-tracing
            #  structure: each can threw a dark smudge on the wall beside it in the room lamp's light)
            box('lampcan@60', (xw - 0.02, y0 + 0.8, SH_C - 0.04), (xw + 0.02, y1 - 0.8, SH_C), bottom=True)
            can, lit = t_track_spot()
            n = max(2, int((y1 - y0) / 1.6))
            for k in range(n):
                yy = y0 + 0.8 + (y1 - y0 - 1.6) * (k + 0.5) / n
                put_at('lampcan@40', can, xw, yy, SH_C - 0.04, -math.pi / 2 if aim < 0 else math.pi / 2)
                put_at('lamp_spot@60', lit, xw, yy, SH_C - 0.04, -math.pi / 2 if aim < 0 else math.pi / 2)
    # THE ROOM'S LAMPS hang 1.3 m under the ceiling (2026-12-10, agent "mall3": at 0.5 m each made a burnt disc on the
    # ceiling over it - the blotches - and a hard white glint on a polished floor under it)
    d = y1 - y0
    if d > 14:
        for k in range(2): light_in(xm, y0 + d * (0.3 + 0.4 * k), SH_C - 1.3, 0.9)
    else: light_in(xm, (y0 + y1) / 2, SH_C - 1.3, 0.9)
    door_y = y1 - 0.7 if open_side == 'N' else y0 + 0.7
    mid_y = (y0 + y1) / 2
    sg = 1 if open_side == 'N' else -1
    node(zone + '_d', xm, door_y); node(zone + '_a', xm + aisle, door_y - sg * 0.8); node(zone + '_m', xm + aisle, mid_y)
    link(zone + '_d', zone + '_a'); link(zone + '_a', zone + '_m')
    far_y = y0 + 4.8 if open_side == 'N' else y1 - 4.8
    node(zone + '_f', xm + aisle, far_y); link(zone + '_m', zone + '_f')
    back = y0 if open_side == 'N' else y1
    front = y1 if open_side == 'N' else y0
    return xm, door_y, mid_y, back, front


def wall_shelves_y(zone, x, y0, y1, face, kind, h=2.1, levels=5, d=0.4, wood='oak_l'):
    """Wall shelving along y at x: uprights, boards, the goods' lines; open toward face ('E' / 'W')."""
    sg = 1 if face == 'E' else -1
    with part(zone):
        box('wall_w@80', (min(x, x + sg * 0.02), y0, FL), (max(x, x + sg * 0.02), y1, FL + h))
        bays = max(1, int((y1 - y0) / 1.0))
        up = rbox(Mesh(), (-0.015, -0.015, 0.0), (0.015, 0.015, h), 0.005, 1)
        for k in range(bays + 1):
            put_at('steel_b@50', up, x + sg * 0.03, y0 + (y1 - y0) * k / bays, FL)
        for j in range(levels):
            z = FL + 0.25 + j * (h - 0.35) / (levels - 1) if levels > 1 else FL + 0.9
            bd = Mesh(); rbox(bd, (min(x + sg * 0.03, x + sg * d), y0 + 0.02, z - 0.03), (max(x + sg * 0.03, x + sg * d), y1 - 0.02, z), 0.006, 1)
            put(wood + '@60', bd)
            clear = (h - 0.35) / (levels - 1) - 0.04 if j < levels - 1 else 0.4
            shelf(kind, (x + sg * (d - 0.01), y0 + 0.05, z), (x + sg * (d - 0.01), y1 - 0.05, z), (sg, 0), d - 0.03, clear)
    collide((min(x, x + sg * d), y0, 0), (max(x, x + sg * d), y1, FL + h))


def wall_shelves_x(zone, x0, x1, y, face, kind, h=2.1, levels=5, d=0.4, wood='oak_l'):
    sg = 1 if face == 'N' else -1
    with part(zone):
        box('wall_w@80', (x0, min(y, y + sg * 0.02), FL), (x1, max(y, y + sg * 0.02), FL + h))
        bays = max(1, int((x1 - x0) / 1.0))
        up = rbox(Mesh(), (-0.015, -0.015, 0.0), (0.015, 0.015, h), 0.005, 1)
        for k in range(bays + 1):
            put_at('steel_b@50', up, x0 + (x1 - x0) * k / bays, y + sg * 0.03, FL)
        for j in range(levels):
            z = FL + 0.25 + j * (h - 0.35) / (levels - 1) if levels > 1 else FL + 0.9
            bd = Mesh(); rbox(bd, (x0 + 0.02, min(y + sg * 0.03, y + sg * d), z - 0.03), (x1 - 0.02, max(y + sg * 0.03, y + sg * d), z), 0.006, 1)
            put(wood + '@60', bd)
            clear = (h - 0.35) / (levels - 1) - 0.04 if j < levels - 1 else 0.4
            shelf(kind, (x0 + 0.05, y + sg * (d - 0.01), z), (x1 - 0.05, y + sg * (d - 0.01), z), (0, sg), d - 0.03, clear)
    collide((x0, min(y, y + sg * d), 0), (x1, max(y, y + sg * d), FL + h))


def browse(zone, x, y, ax, ay, az=1.2):
    spot('browse', x, y, ax, ay, az)


def fitting_rooms(zone, x0, x1, y, face, n=3):
    """Cubicles along x at the wall y, open toward `face` ('N' / 'S'): partitions, curtains on rails, a mirror and a stool each."""
    sg = 1 if face == 'N' else -1
    w = (x1 - x0) / n
    with part(zone):
        for k in range(n + 1):
            xx = x0 + k * w
            p = Mesh(); rbox(p, (xx - 0.03, min(y, y + sg * 1.4), FL + 0.15), (xx + 0.03, max(y, y + sg * 1.4), FL + 2.2), 0.01, 1)
            put('veneer@60', p)
            collide((xx - 0.03, min(y, y + sg * 1.4), 0), (xx + 0.03, max(y, y + sg * 1.4), FL + 2.2))
        for k in range(n):
            cx = x0 + (k + 0.5) * w
            put_at('fab_d@50', t_curtain(w - 0.1, 2.05), cx, y + sg * 1.4, FL)
            tube_put('chrome@50', [(cx - w / 2 + 0.05, y + sg * 1.4, FL + 2.08), (cx + w / 2 - 0.05, y + sg * 1.4, FL + 2.08)], 0.01, 6)
            box('mirror@40', (cx - 0.3, min(y + sg * 0.01, y + sg * 0.03), FL + 0.4), (cx + 0.3, max(y + sg * 0.01, y + sg * 0.03), FL + 2.0))
            st = Mesh(); lathe(st, [(0.0, 0.0), (0.16, 0.0), (0.17, 0.44), (0.0, 0.45)], 16); put_at('fab_b@40', st, cx + w / 2 - 0.35, y + sg * 0.4, FL)


def mirror_at(zone, x, y, face, h=1.9, w=0.7):
    with part(zone):
        f = Mesh(); rbox(f, (-w / 2, -0.03, 0.0), (w / 2, 0.03, h), 0.015, 2)
        put_at('bronze@50', f, x, y, FL + 0.05, 0.0 if face in ('N', 'S') else math.pi / 2)
        d = FACE_D[face]
        if face in ('N', 'S'): box('mirror@50', (x - w / 2 + 0.04, y + d[1] * 0.031 - 0.001, FL + 0.09), (x + w / 2 - 0.04, y + d[1] * 0.031 + 0.001, FL + h + 0.01))
        else: box('mirror@50', (x + d[0] * 0.031 - 0.001, y - w / 2 + 0.04, FL + 0.09), (x + d[0] * 0.031 + 0.001, y + w / 2 - 0.04, FL + h + 0.01))


def shop_fashion(zone, x0, y0, x1, y1, open_side, cloths, posters=(0, 1), surf=False):
    """Clothing: mannequins by the front, rails of garments, tables of folded tops, fitting rooms at the back, a cash desk."""
    xm, dy, my, back, front = shop_common(zone, x0, y0, x1, y1, open_side, 'oak_floor')
    sg = 1 if open_side == 'N' else -1                    # +1: the front is +y
    bf = 'N' if open_side == 'N' else 'S'                 # the way the back wall looks
    L = abs(front - back)
    with part(zone):
        for i, xx in enumerate((x0 + 1.8, x1 - 1.8, xm - 1.0)):
            mannequin_at(xx, front - sg * 1.4, math.pi / 2 * sg, cloths[i % len(cloths)], i % 2, 0.25 if i < 2 else 0.0)
            if i < 2:
                pl = Mesh(); rbox(pl, (-0.45, -0.45, 0.0), (0.45, 0.45, 0.25), 0.02, 2); put_at('oak@60', pl, xx, front - sg * 1.4, FL)
        poster_at('atlas@60', xm + 0.6, back + sg * 0.012, FL + 1.0, 1.4, bf, posters[0])
        if surf:
            for k in range(4):
                sb = t_surfboard(2.2 - 0.15 * k, 0.55)
                m = Mesh()
                for (p, n, t) in sb.c: m.c.append(((p[2], p[1], p[0]), (n[2], n[1], n[0]), t))     # stood on end against the wall
                put_at(['fab_c', 'fab_a', 'paint_y', 'paint_r'][k] + '@60', m, x1 - 0.1, back + sg * (5.0 + k * 0.75), FL + 1.2)
    for k in range(int((L - 7.0) / 2.6)):
        yy = front - sg * (3.6 + k * 2.6)
        for xx in (xm - 2.0, xm + 2.0):
            rail_at(xx, yy, 0.0, 1.9, 'rail' if k % 2 == 0 else 'rail_short')
            browse(zone, xx + 0.2, yy - sg * 0.75, xx, yy, 1.2)
    for k in range(int((L - 8.0) / 2.2)):
        yy = front - sg * (4.0 + k * 2.2)
        rail_at(x0 + 0.6, yy, math.pi / 2, 1.9, 'rail_coat' if k % 2 else 'rail', 1.7)
        if not surf or k < 1: rail_at(x1 - 0.6, yy, math.pi / 2, 1.9, 'rail', 1.7)
    for yy in (front - sg * 2.2, front - sg * (3.6 + 2.6 * 3.5)):
        table_display(xm + 2.0, yy, 1.6, 0.85, 'folds', 0.78, 'oak', 'bronze')
        browse(zone, xm + 0.9, yy, xm + 2.0, yy, 0.9)
    fitting_rooms(zone, x0 + 0.4, x0 + 0.4 + min(4.2, (x1 - x0) * 0.4), back, bf, 3)
    counter_at(zone, x1 - 2.2, back + sg * 2.4, open_side, 2.4, 0.7)
    mirror_at(zone, xm - 1.4, back + sg * 0.05, bf)
    browse(zone, xm - 2.6, my, x0 + 0.6, my)


def shop_shoes(zone, x0, y0, x1, y1, open_side):
    xm, dy, my, back, front = shop_common(zone, x0, y0, x1, y1, open_side, 'oak_floor')
    sg = 1 if open_side == 'N' else -1
    bf = 'N' if open_side == 'N' else 'S'
    for (x, f) in ((x0, 'E'), (x1, 'W')):
        wall_shelves_y(zone, x, min(front - sg * 1.5, back + sg * 4.0), max(front - sg * 1.5, back + sg * 4.0), f, 'shoes', 2.2, 7, 0.32, 'wall_w')
    wall_shelves_x(zone, x0 + 1.0, x1 - 1.0, back, bf, 'shoebox', 2.4, 7, 0.38, 'oak_l')
    with part(zone):
        for k in range(3):
            yy = front - sg * (4.5 + k * 3.8)
            bx = xm + 2.2
            bn = Mesh(); rbox(bn, (-0.9, -0.28, 0.0), (0.9, 0.28, 0.44), 0.08, 3); put_at('leather@60', bn, bx, yy, FL)
            collide((bx - 0.9, yy - 0.28, 0), (bx + 0.9, yy + 0.28, FL + 0.44))
            for sx in (-0.45, 0.45): rec(NAV, 'seat bench %.3f %.3f %.3f %.4f' % (bx + sx, FL + 0.44, -yy, gyaw(0, sg)))
            mf = Mesh(); rbox(mf, (-0.25, -0.02, 0.0), (0.25, 0.02, 0.45), 0.01, 1)
            put_at('mirror@40', mf, bx, yy + sg * 1.0, FL + 0.02)
        for xx in (xm - 2.5, xm + 2.5):
            yy = front - sg * 2.0
            pl = Mesh(); lathe(pl, [(0.0, 0.0), (0.45, 0.0), (0.45, 0.6), (0.0, 0.6)], 28, cap1=True); put_at('marble@60', pl, xx, yy, FL)
            collide((xx - 0.45, yy - 0.45, 0), (xx + 0.45, yy + 0.45, FL + 0.6))
            shelf('shoes', (xx - 0.25, yy, FL + 0.6), (xx + 0.25, yy, FL + 0.6), (0, sg), 0.3, 0.3)
        poster_at('atlas@60', xm, back + sg * 0.42, FL + 2.75, 0.55, bf, 1, False)
    counter_at(zone, xm - 2.8, back + sg * 2.0, open_side, 2.0, 0.7)
    for k in range(3): browse(zone, x0 + 1.2, front - sg * (3.0 + k * 4.0), x0, front - sg * (3.0 + k * 4.0))
    browse(zone, x1 - 1.2, front - sg * 6.0, x1, front - sg * 6.0)


def shop_books(zone, x0, y0, x1, y1, open_side, stationery=False):
    xm, dy, my, back, front = shop_common(zone, x0, y0, x1, y1, open_side, 'oak_floor', 'panels')
    sg = 1 if open_side == 'N' else -1
    bf = 'N' if open_side == 'N' else 'S'
    L = abs(front - back)
    kind = 'stationery' if stationery else 'books'
    wood = 'oak_l' if stationery else 'walnut'
    for (x, f) in ((x0, 'E'), (x1, 'W')):
        bookcase_run_y(min(front - sg * 1.2, back + sg * 0.6), max(front - sg * 1.2, back + sg * 0.6), x, f, kind, 2.4, 0.36, 7, wood)
    bookcase_run(x0 + 0.6, x1 - 0.6, back, bf, kind, 2.4, 0.36, 7, wood)
    for k in range(int((L - 8.0) / 3.2)):
        yy = front - sg * (6.5 + k * 3.2)
        for (a, b) in ((xm - 4.1, xm - 1.1), (xm + 1.1, xm + 4.1)):
            bookcase_run(a, b, yy, 'S', kind, 1.6, 0.3, 4, wood)
            bookcase_run(a, b, yy, 'N', kind, 1.6, 0.3, 4, wood)
        browse(zone, xm + 2.4, yy - 0.9, xm + 2.6, yy); browse(zone, xm - 2.8, yy + 0.9, xm - 2.6, yy)
    for xx in (xm - 1.9, xm + 1.9):
        yy = front - sg * 2.6
        table_display(xx, yy, 1.5, 0.9, 'stationery' if stationery else 'covers', 0.76, wood, 'steel_b')
        browse(zone, xx, yy + sg * 0.9, xx, yy, 0.9)
    with part(zone):
        fab, legs = t_armchair()
        ax, ay = x1 - 1.4, back + sg * 2.0
        put_at('fab_g@60', fab, ax, ay, FL, -math.pi / 2 if sg > 0 else math.pi / 2); put_at('walnut@60', legs, ax, ay, FL)
        collide((ax - 0.45, ay - 0.45, 0), (ax + 0.45, ay + 0.45, FL + 0.95))
        rec(NAV, 'seat chair %.3f %.3f %.3f %.4f' % (ax, FL + 0.45, -ay, gyaw(0, sg)))
        pole, shade, ins = t_floor_lamp()
        put_at('bronze@60', pole, ax - 0.7, ay, FL); put_at('fab_c@60', shade, ax - 0.7, ay, FL); put_at('lamp_in@60', ins, ax - 0.7, ay, FL)
    counter_at(zone, x0 + 2.2, back + sg * 2.4, open_side, 2.2, 0.7)


def shop_optic(zone, x0, y0, x1, y1, open_side):
    xm, dy, my, back, front = shop_common(zone, x0, y0, x1, y1, open_side, 'tile_w_f', 'panels')
    sg = 1 if open_side == 'N' else -1
    bf = 'N' if open_side == 'N' else 'S'
    for (x, f) in ((x0, 'E'), (x1, 'W')):
        wall_shelves_y(zone, x, min(front - sg * 1.5, back + sg * 6.0), max(front - sg * 1.5, back + sg * 6.0), f, 'glasses', 2.0, 8, 0.16, 'glass_i')
    with part(zone):
        for k in range(2):
            yy = front - sg * (4.5 + k * 3.5)
            dx = xm + 2.4
            tp, lg = t_table_rect(1.4, 0.7, 0.76)
            put_at('marble@60', tp, dx, yy, FL); put_at('bronze@60', lg, dx, yy, FL)
            collide((dx - 0.7, yy - 0.35, 0), (dx + 0.7, yy + 0.35, FL + 0.76))
            mf = Mesh(); rbox(mf, (-0.18, -0.02, 0.0), (0.18, 0.02, 0.4), 0.02, 2); put_at('mirror@40', mf, dx, yy, FL + 0.76)
            st = Mesh(); lathe(st, [(0.0, 0.0), (0.2, 0.0), (0.03, 0.03), (0.025, 0.45), (0.18, 0.46), (0.18, 0.5), (0.0, 0.5)], 18)
            for sy in (-1, 1):
                put_at('fab_c@50', st, dx, yy + sy * 0.75, FL)
                rec(NAV, 'seat chair %.3f %.3f %.3f %.4f' % (dx, FL + 0.5, -(yy + sy * 0.75), gyaw(0, -sy)))
        px = xm - 1.2
        tr_y = back + sg * 4.0
        box('wall_w@80', (x0, min(tr_y, tr_y + sg * 0.1), FL), (px, max(tr_y, tr_y + sg * 0.1), SH_C))
        collide((x0, min(tr_y, tr_y + sg * 0.1), 0), (px, max(tr_y, tr_y + sg * 0.1), SH_C))
        ch = Mesh(); lathe(ch, [(0.0, 0.0), (0.3, 0.0), (0.06, 0.05), (0.05, 0.4), (0.0, 0.4)], 18)
        rbox(ch, (-0.3, -0.28, 0.4), (0.3, 0.3, 0.55), 0.05, 3); rbox(ch, (-0.3, 0.2, 0.55), (0.3, 0.3, 1.2), 0.05, 3)
        cx_, cy_ = x0 + 1.4, back + sg * 2.0
        put_at('leather@60', ch, cx_, cy_, FL, 0.0 if sg < 0 else math.pi)
        phor = Mesh(); tube(phor, [(0, 0, 0), (0, 0, 1.25)], 0.03, 8, caps=True); tube(phor, [(0, 0, 1.25), (-0.5, 0, 1.25)], 0.025, 8, caps=True)
        rbox(phor, (-0.75, -0.18, 1.05), (-0.5, 0.18, 1.3), 0.04, 2)
        put_at('steel_w@50', phor, cx_ + 0.6, cy_, FL)
        picture_face('atlas_lit@40', px - 0.6, tr_y + sg * 0.11, FL + 1.1, 0.55, 0.55, 'N' if sg > 0 else 'S', MA.LENS[0], 0.0)
        for k in range(1, 4): picture_face('atlas@40', x1 - 0.6 - (k - 1) * 0.8, back + sg * 0.02, FL + 1.4, 0.6, 0.6, bf, MA.LENS[k], 0.0)
        poster_at('atlas@60', xm + 1.4, back + sg * 0.015, FL + 1.0, 1.2, bf, 3)
    counter_at(zone, x1 - 2.0, back + sg * 1.6, open_side, 2.0, 0.7)
    for k in range(2): browse(zone, x0 + 1.0, front - sg * (3.0 + k * 3.0), x0, front - sg * (3.0 + k * 3.0), 1.4)
    browse(zone, x1 - 1.0, front - sg * 4.5, x1, front - sg * 4.5, 1.4)


def shop_kids(zone, x0, y0, x1, y1, open_side):
    xm, dy, my, back, front = shop_common(zone, x0, y0, x1, y1, open_side, 'vinyl_k')
    sg = 1 if open_side == 'N' else -1
    bf = 'N' if open_side == 'N' else 'S'
    L = abs(front - back)
    for (x, f) in ((x0, 'E'), (x1, 'W')):
        wall_shelves_y(zone, x, min(front - sg * 1.5, back + sg * 1.0), max(front - sg * 1.5, back + sg * 1.0), f, 'toys', 2.0, 5, 0.42, 'paint_y')
    for k in range(int((L - 8.0) / 3.0)):
        yy = front - sg * (5.0 + k * 3.0)
        # (three levels, not four: a toy box is 30 cm high and a shelf with 28 cm clear stayed empty - only the top one was filled)
        for gx in (xm - 2.5, xm + 2.5): gondola_at(gx, yy, 2.4, 'toys', 'toys', 1.5, 3)
        browse(zone, xm + 2.2, yy - 1.0, xm + 2.5, yy, 0.9); browse(zone, xm - 2.2, yy + 1.0, xm - 2.5, yy, 0.9)
    with part(zone):
        tp, lg = t_table_rect(1.2, 0.8, 0.5)
        tx, ty = xm - 3.0, front - sg * 2.6
        put_at('paint_r@60', tp, tx, ty, FL); put_at('paint_y@60', lg, tx, ty, FL)
        collide((tx - 0.6, ty - 0.4, 0), (tx + 0.6, ty + 0.4, FL + 0.5))
        st = Mesh(); lathe(st, [(0.0, 0.0), (0.15, 0.0), (0.15, 0.3), (0.0, 0.3)], 16, cap1=True)
        for i, (sx, sy) in enumerate(((-0.8, 0), (0.8, 0), (0, -0.6), (0, 0.6))):
            put_at(['paint_b', 'paint_g', 'paint_y', 'paint_r'][i] + '@50', st, tx + sx, ty + sy, FL)
        put_at('fab_t@60', t_teddy_big(), xm + 3.0, front - sg * 2.0, FL, -sg * math.pi / 2)
        collide((xm + 2.6, front - sg * 2.0 - 0.4, 0), (xm + 3.4, front - sg * 2.0 + 0.4, FL + 1.1))
        poster_at('atlas@60', xm, back + sg * 0.015, FL + 1.2, 1.3, bf, 2)
    counter_at(zone, xm + 2.6, back + sg * 2.2, open_side, 2.0, 0.7)


def shop_home(zone, x0, y0, x1, y1, open_side):
    xm, dy, my, back, front = shop_common(zone, x0, y0, x1, y1, open_side, 'oak_floor', 'panels', 1.3)
    sg = 1 if open_side == 'N' else -1
    rx, ry = xm - 2.9, front - sg * 5.5
    dx_, dy_ = xm - 3.5, back + sg * 4.0
    with part(zone):
        fU('fab_c@60', rx - 2.0, ry - 1.4, rx + 2.0, ry + 1.4, FL + 0.012)
        fab, legs = t_sofa(2.2)
        put_at('fab_g@60', fab, rx, ry - sg * 1.0, FL, 0.0 if sg < 0 else math.pi); put_at('walnut@60', legs, rx, ry - sg * 1.0, FL, 0.0 if sg < 0 else math.pi)
        collide((rx - 1.1, ry - sg * 1.0 - 0.45, 0), (rx + 1.1, ry - sg * 1.0 + 0.45, FL + 0.9))
        for sx in (-0.5, 0.5): rec(NAV, 'seat chair %.3f %.3f %.3f %.4f' % (rx + sx, FL + 0.53, -(ry - sg * 1.0), gyaw(0, sg)))
        af, al = t_armchair()
        for sx in (-1, 1):
            put_at('fab_o@60', af, rx + sx * 1.9, ry + sg * 0.3, FL, math.pi if sx > 0 else 0.0); put_at('walnut@60', al, rx + sx * 1.9, ry + sg * 0.3, FL)
            collide((rx + sx * 1.9 - 0.45, ry + sg * 0.3 - 0.45, 0), (rx + sx * 1.9 + 0.45, ry + sg * 0.3 + 0.45, FL + 0.95))
        tp, lg = t_table_rect(1.2, 0.6, 0.4)
        put_at('walnut@60', tp, rx, ry + sg * 0.2, FL); put_at('bronze@60', lg, rx, ry + sg * 0.2, FL)
        for k in range(3): put_at(['ceramic_w', 'ceramic_g', 'ceramic_b'][k] + '@30', t_vase(k), rx - 0.35 + k * 0.35, ry + sg * 0.2, FL + 0.4)
        pole, shade, ins = t_floor_lamp()
        put_at('bronze@60', pole, rx + 2.6, ry - sg * 1.0, FL); put_at('fab_c@60', shade, rx + 2.6, ry - sg * 1.0, FL); put_at('lamp_in@60', ins, rx + 2.6, ry - sg * 1.0, FL)
        tp, lg = t_table_rect(1.8, 0.9, 0.75)
        put_at('oak@60', tp, dx_, dy_, FL); put_at('steel_b@60', lg, dx_, dy_, FL)
        collide((dx_ - 0.9, dy_ - 0.45, 0), (dx_ + 0.9, dy_ + 0.45, FL + 0.75))
        for k in range(2): pendant(dx_ - 0.45 + k * 0.9, dy_, SH_C, 0.18, 1.6)
    for sx in (-0.5, 0.5):
        for sy in (-1, 1): chair_at(zone, dx_ + sx, dy_ + sy * 0.75, 0, -sy, seat=False)
    for (x, f) in ((x0, 'E'), (x1, 'W')):
        wall_shelves_y(zone, x, min(front - sg * 1.5, back + sg * 1.0), max(front - sg * 1.5, back + sg * 1.0), f, 'household' if f == 'E' else 'stationery', 2.2, 5, 0.4, 'walnut')
    counter_at(zone, xm + 4.0, back + sg * 2.0, open_side, 2.2, 0.7)
    browse(zone, rx + 1.0, ry + sg * 1.6, rx, ry, 0.6); browse(zone, dx_ + 1.4, dy_, dx_, dy_, 0.8)


def shop_electronics(zone, x0, y0, x1, y1, open_side):
    # (a honed concrete floor, not the polished one: the room lamp's mirror image was a burnt-out white blob on it)
    xm, dy, my, back, front = shop_common(zone, x0, y0, x1, y1, open_side, 'conc_mat', 'panels')
    sg = 1 if open_side == 'N' else -1
    bf = 'N' if open_side == 'N' else 'S'
    L = abs(front - back)
    with part(zone):
        tv_wall(xm, back, bf, 4, 2, 1.5, 1.2)
        frame, h = t_tv(1.2)
        for (x, f) in ((x0, 'E'), (x1, 'W')):
            for k in range(3):
                yy = back + sg * (3.5 + k * 1.6)
                put_at('black@50', frame, x + (0.0 if f == 'E' else 0.0), yy, FL + 1.6, -math.pi / 2 if f == 'E' else math.pi / 2)
                picture_face('atlas_lit@60', x + (0.052 if f == 'E' else -0.052), yy, FL + 1.615, 1.2, 0.675, f, MA.SCREEN[k % 3], 0.0)
    for (x, f) in ((x0, 'E'), (x1, 'W')):
        wall_shelves_y(zone, x, min(front - sg * 1.5, back + sg * 9.0), max(front - sg * 1.5, back + sg * 9.0), f, 'devices', 1.9, 4, 0.36, 'wall_w')
    for k in range(int((L - 7.0) / 3.0)):
        yy = front - sg * (3.0 + k * 3.0)
        for xx in (xm - 2.6, xm + 2.6):
            table_display(xx, yy, 2.4, 1.0, 'devices', 0.9, 'oak_l', 'steel_w')
            browse(zone, xx + 0.3, yy - 0.85, xx, yy, 0.95); browse(zone, xx - 0.4, yy + 0.85, xx, yy, 0.95)
    counter_at(zone, xm - 4.4, back + sg * 4.4, open_side, 3.0, 0.8)


def shop_pharmacy(zone, x0, y0, x1, y1, open_side):
    xm, dy, my, back, front = shop_common(zone, x0, y0, x1, y1, open_side, 'tile_w_f', 'panels', 0.2)
    sg = 1 if open_side == 'N' else -1
    bf = 'N' if open_side == 'N' else 'S'
    L = abs(front - back)
    for (x, f) in ((x0, 'E'), (x1, 'W')):
        wall_shelves_y(zone, x, min(front - sg * 1.5, back + sg * 4.5), max(front - sg * 1.5, back + sg * 4.5), f, 'pharma', 2.0, 6, 0.36, 'wall_w')
    for k in range(int((L - 9.0) / 2.8)):
        yy = front - sg * (3.4 + k * 2.8)
        gondola_at(xm - 2.2, yy, 3.2, 'pharma', 'pharma', 1.6, 5); gondola_at(xm + 2.6, yy, 3.2, 'pharma', 'pharma', 1.6, 5)
        browse(zone, xm - 2.0, yy - 1.0, xm - 2.2, yy, 1.0); browse(zone, xm + 2.8, yy + 1.0, xm + 2.6, yy, 1.0)
    cy_ = back + sg * 3.0
    with part(zone):
        body, top, kick = t_counter(6.0, 0.7)
        put_at('wall_w@70', body, xm, cy_, FL); put_at('marble@70', top, xm, cy_, FL); put_at('bronze@60', kick, xm, cy_, FL)
        for sx in (-1.8, 1.8):
            dark, screen = t_till(); put_at('black@40', dark, xm + sx, cy_, FL + 1.03, 0.0 if sg > 0 else math.pi); put_at('screen_lit@40', screen, xm + sx, cy_, FL + 1.03, 0.0 if sg > 0 else math.pi)
        dw = Mesh()
        for i in range(10):
            for j in range(6):
                rbox(dw, (-3.0 + i * 0.6 + 0.01, -0.02, 0.1 + j * 0.3 + 0.01), (-3.0 + (i + 1) * 0.6 - 0.01, 0.0, 0.1 + (j + 1) * 0.3 - 0.01), 0.008, 1)
        put_at('wall_w@50', dw, xm, back + sg * 0.42, FL, 0.0 if sg > 0 else math.pi)
        box('wall_w@60', (xm - 3.0, min(back, back + sg * 0.4), FL), (xm + 3.0, max(back, back + sg * 0.4), FL + 2.0))
        picture_face('atlas_lit@120', xm, back + sg * 0.03, FL + 2.5, 1.6, 0.8, bf, MA.SIGN[6], 0.0)
        poster_at('atlas@60', x1 - 1.3, back + sg * 0.015, FL + 0.9, 1.0, bf, 4)
        box('wall_w@60', (x0, min(back + sg * 2.2, back + sg * 2.3), FL), (x0 + 2.6, max(back + sg * 2.2, back + sg * 2.3), FL + 2.2))
    collide((xm - 3.05, cy_ - 0.38, 0), (xm + 3.05, cy_ + 0.38, FL + 1.03))
    collide((xm - 3.0, min(back, back + sg * 0.4), 0), (xm + 3.0, max(back, back + sg * 0.4), FL + 2.0))
    collide((x0, min(back + sg * 2.2, back + sg * 2.3), 0), (x0 + 2.6, max(back + sg * 2.2, back + sg * 2.3), FL + 2.2))
    for sx in (-1.8, 1.8):
        spot('clerk', xm + sx, cy_ - sg * 0.85, xm + sx, cy_, 1.05)
        spot('queue', xm + sx, cy_ + sg * 1.0, xm + sx, cy_, 1.1); spot('queue', xm + sx, cy_ + sg * 1.9, xm + sx, cy_, 1.1)


# ------------------------------------------------------------------ the anchors
GONDOLA_S, GONDOLA_N = [], []


def supermarket():
    zone = 'iW'
    x0, x1, y0, y1 = BX0 + 0.4, -CX - 0.3, BY0 + 0.4, BY1 - 0.4
    with part('s'):
        fU('floor_sm', x0, y0, x1, y1, FL + 0.005); fD('ceil_w', x0, y0, x1, y1, 5.0)
        fE('wall_w', y0, y1, FL, 5.0, x0); fN('wall_w', x0, x1, FL, 5.0, y0); fS('wall_w', x0, x1, FL, 5.0, y1)
    with part(zone): _supermarket(zone, x0, x1, y0, y1)


def _supermarket(zone, x0, x1, y0, y1):
    collide((x0, y1, 0), (x1, y1 + 0.2, 5.0))
    with part(zone):
        for k in range(int((y1 - y0) / 2.4)):
            yy = y0 + 1.2 + k * 2.4
            box('steel_w@90', (x0 + 1.0, yy - 0.08, 4.9), (x1 - 1.0, yy + 0.08, 5.0), bottom=True, top=False)
            fD('lamp_in@120', x0 + 1.05, yy - 0.05, x1 - 1.05, yy + 0.05, 4.899)
    for yy in (16.0, 30.0, 47.0, 62.0): light_in((x0 + x1) / 2, yy, 4.4, 1.1)
    with part(zone):                                    # ITS BIG SIGN INSIDE (2026-12-10, agent "brand"): the wordmark on the back wall, seen from the doors
        fE('panel_k@200', 30.6, 39.4, 2.55, 4.75, x0 + 0.01)
        brand_face('brand_d@200', x0 + 0.02, 35.0, 2.6, 2.1, 'E', MB.WORD['bigbarn'])
    frame, glass, lit, shelves = t_fridge_bay()
    for (ya, yb) in ((y0 + 1.0, 28.6), (48.6, y1 - 1.0)):
        n = int((yb - ya) / 1.25)
        for k in range(n):
            yy = ya + (k + 0.5) * 1.25
            with part(zone):
                put_at('steel_w@80', frame, x0 + 0.02, yy, FL, math.pi / 2); put_at('glass_i@60', glass, x0 + 0.02, yy, FL, math.pi / 2)
                put_at('lamp_in@60', lit, x0 + 0.02, yy, FL, math.pi / 2); put_at('glass_i@40', shelves, x0 + 0.02, yy, FL, math.pi / 2)
            for j in range(5):
                z = FL + 0.3 + j * 0.36
                shelf('drinks' if (k + j) % 3 else 'fridge', (x0 + 0.08, yy - 0.58, z), (x0 + 0.08, yy + 0.58, z), (1, 0), 0.6, 0.33)
        collide((x0, ya, 0), (x0 + 0.78, yb, FL + 2.3))
    kinds = [('grocery', 'snacks'), ('household', 'grocery'), ('snacks', 'drinks'), ('grocery', 'household')]
    aisle = 0
    GONDOLA_S.clear(); GONDOLA_N.clear()
    for (ya, yb) in ((y0 + 2.2, 27.0), (50.2, y1 - 2.2)):
        yy = ya
        while yy <= yb:
            (GONDOLA_S if yy < 30 else GONDOLA_N).append(yy)
            a, b = kinds[aisle % 4]
            gondola_at(-54.2, yy, 6.6, a, b, 1.9, 5)
            with part(zone):
                ec = Mesh(); rbox(ec, (-0.25, -0.5, 0.0), (0.25, 0.5, 1.5), 0.01, 1)
                put_at('steel_w@60', ec, -50.6, yy, FL)
                box('panel_k@90', (-50.4, yy - 0.5, 2.75), (-50.36, yy + 0.5, 3.45))
                text('sign_w_d', str(aisle + 1), 0.4, (-50.35, yy, 2.9), 'E', 0.02)
            for z in (0.35, 0.8, 1.25):
                shelf('endcap', (-50.33, yy - 0.45, FL + z), (-50.33, yy + 0.45, FL + z), (1, 0), 0.45, 0.42)
            collide((-50.85, yy - 0.5, 0), (-50.35, yy + 0.5, FL + 1.5))
            browse(zone, -55.0, yy - 1.15, -55.0, yy - 0.5, 1.2); browse(zone, -53.0, yy + 1.15, -53.0, yy + 0.5, 1.2)
            yy += 2.7; aisle += 1
    wall_shelves_y(zone, x1, y0 + 1.0, 28.0, 'W', 'snacks', 2.0, 5, 0.45, 'steel_w')
    wall_shelves_y(zone, x1, 51.0, y1 - 1.0, 'W', 'household', 2.0, 5, 0.45, 'steel_w')
    with part(zone):
        cr = Mesh(); rbox(cr, (-0.38, -0.55, 0.0), (0.38, 0.55, 0.18), 0.01, 1)
        for k, yy in enumerate((31.6, 35.0, 38.4)):
            st = Mesh(); rbox(st, (-1.6, -0.6, 0.0), (1.6, 0.6, 0.75), 0.02, 2); put_at('oak@70', st, -54.5, yy, FL)
            for i in range(4):
                cx = -55.7 + i * 0.8
                put_at('wood@50', cr, cx, yy, FL + 0.75)
                fr = Mesh()
                for a in range(5):
                    for b in range(7):
                        GE.ellip(fr, (-0.3 + a * 0.15, -0.45 + b * 0.15, 0.2 + 0.03 * ((a * 7 + b) % 3)), 0.065, 0.065, 0.06, 8, 5)
                put_at(['fruit_r', 'fruit_o', 'fruit_y', 'fruit_g'][(i + k) % 4] + '@25', fr, cx, yy, FL + 0.75)
            browse(zone, -52.4, yy, -54.5, yy, 0.9)
    for yy in (31.6, 35.0, 38.4): collide((-56.1, yy - 0.6, 0), (-52.9, yy + 0.6, FL + 0.95))
    body, belt, top, kit = t_checkout()
    for k, yy in enumerate((42.5, 45.3, 48.1)):
        cx = -49.0
        with part(zone):
            put_at('veneer@80', body, cx, yy, FL); put_at('rubber@60', belt, cx, yy, FL); put_at('steel_w@60', top, cx, yy, FL); put_at('black@40', kit, cx, yy, FL)
        collide((cx - 1.6, yy - 0.5, 0), (cx + 2.3, yy + 0.75, FL + 0.9))
        spot('clerk', cx + 0.9, yy + 1.15, cx + 0.8, yy + 0.3, 0.9)
        spot('queue', cx - 0.9, yy - 0.85, cx, yy, 1.0); spot('queue', cx - 2.2, yy - 0.85, cx, yy, 1.0)
        shelf('rack', (cx - 1.55, yy - 0.5, FL + 0.9), (cx - 0.6, yy - 0.5, FL + 0.9), (0, -1), 0.05, 0.3)
    tr = t_trolley()
    with part(zone):
        for row in range(2):
            for k in range(6):
                put_at('chrome@50', tr, -46.0 - k * 0.28, 25.5 + row * 0.8, FL, 0.0)
    collide((-47.9, 25.1, 0), (-45.4, 26.7, FL + 1.1))
    # the walk: from the door along the store's spine (east of the gondolas' end caps), a node in every aisle; round the
    # checkouts' east end to the north half; a column west of the checkouts for their queues
    node('sm_door', -45.6, 35.0); node('sm_c0', -49.4, 35.0); link('sm_door', 'sm_c0'); link('sm_door', 'c3')
    prev = 'sm_c0'
    for i, gy in enumerate(reversed(GONDOLA_S)):
        nm = 'sm_s%d' % i; node(nm, -49.4, gy + 1.35); link(prev, nm); prev = nm
    node('sm_s_end', -49.4, GONDOLA_S[0] - 1.35); link(prev, 'sm_s_end')
    node('sm_e0', -45.9, 39.5); node('sm_e1', -45.9, 49.3); link('sm_c0', 'sm_e0'); link('sm_e0', 'sm_e1')
    prev = 'sm_e1'
    for i, gy in enumerate(GONDOLA_N):
        nm = 'sm_n%d' % i; node(nm, -49.4, gy - 1.35); link(prev, nm); prev = nm
    node('sm_n_end', -49.4, GONDOLA_N[-1] + 1.35); link(prev, 'sm_n_end')
    node('sm_k0', -51.4, 41.3); node('sm_k1', -51.4, 44.1); node('sm_k2', -51.4, 46.9); link('sm_c0', 'sm_k0'); link('sm_k0', 'sm_k1'); link('sm_k1', 'sm_k2')
    node('sm_pr', -51.9, 33.3); link('sm_pr', 'sm_c0'); node('sm_pr2', -51.9, 36.7); link('sm_pr2', 'sm_c0')


def department_store():
    zone = 'iE'
    x0, x1, y0, y1 = CX + 0.3, BX1 - 0.4, BY0 + 0.4, BY1 - 0.4
    with part('s'):
        fU('oak_floor', x0, y0, x1, y1, FL + 0.005); fD('ceil_w', x0, y0, x1, y1, 5.0)
        fU('granite', x0 + 0.5, 31.0, x1 - 0.5, 39.0, FL + 0.008)
        fW('wall_w', y0, y1, FL, 5.0, x1); fN('wall_w', x0, x1, FL, 5.0, y0); fS('wall_w', x0, x1, FL, 5.0, y1)
    with part(zone): _department_store(zone, x0, x1, y0, y1)


def _department_store(zone, x0, x1, y0, y1):
    collide((x0, y1, 0), (x1, y1 + 0.2, 5.0))
    with part(zone):
        light_grid(x0 + 0.8, y0 + 0.8, x1 - 0.8, y1 - 0.8, 4.999, 2.6, 2.6, 0.08)
    for yy in (16.0, 30.0, 47.0, 62.0): light_in((x0 + x1) / 2, yy, 4.4, 1.1)
    xm = (x0 + x1) / 2
    with part(zone):
        c = Mesh(); rbox(c, (-1.2, -0.3, 0.0), (1.2, 0.3, 0.75), 0.02, 2)
        g = Mesh(); quad2_m(g, (-1.15, -0.28, 0.75), (1.15, -0.28, 0.75), (1.15, -0.28, 1.05), (-1.15, -0.28, 1.05)); quad2_m(g, (-1.15, -0.28, 1.05), (1.15, -0.28, 1.05), (1.15, 0.28, 1.05), (-1.15, 0.28, 1.05))
        for yy in (32.2, 37.8):
            put_at('marble@70', c, xm + 2.6, yy, FL); put_at('glass_i@50', g, xm + 2.6, yy, FL)
            mirror_at(zone, xm + 4.2, yy, 'W', 0.5, 0.35)
        pl = Mesh(); lathe(pl, [(0.0, 0.0), (0.55, 0.0), (0.55, 0.3), (0.0, 0.3)], 28, cap1=True)
        for k, yy in enumerate((22.0, 26.0, 44.0, 48.0)):
            put_at('marble@60', pl, xm + 4.0, yy, FL)
            mannequin_at(xm + 4.0, yy, math.pi if k % 2 else 0.0, ['fab_a', 'fab_b', 'fab_c', 'fab_d'][k], k % 2, 0.3)
        poster_at('atlas@60', x1 - 0.015, 35.0, FL + 1.2, 1.4, 'W', 0)
    for yy in (32.2, 37.8):
        collide((xm + 1.4, yy - 0.3, 0), (xm + 3.8, yy + 0.3, FL + 1.05))
        shelf('beauty', (xm + 1.5, yy - 0.25, FL + 0.76), (xm + 3.7, yy - 0.25, FL + 0.76), (0, -1), 0.4, 0.26)
    spot('clerk', xm + 2.6, 35.0, xm + 2.6, 32.2, 1.0)
    browse(zone, xm + 2.6, 31.3, xm + 2.6, 32.2, 1.0)
    for (ya, yb) in ((y0 + 2.0, 19.0), (51.0, y1 - 7.0)):
        yy = ya
        while yy <= yb:
            for xx in (x0 + 2.6, x0 + 6.3, x0 + 10.0):
                rail_at(xx, yy, 0.0, 2.6, 'rail' if int(yy) % 2 else 'rail_coat')
                browse(zone, xx + 0.4, yy - 0.75, xx, yy)
            yy += 2.6
    for (xx, yy) in ((x0 + 4.4, 23.5), (x0 + 9.4, 23.5), (x0 + 4.4, 46.5), (x0 + 9.4, 46.5)):
        table_display(xx, yy, 1.8, 0.9, 'folds', 0.8, 'oak', 'bronze')
    wall_shelves_y(zone, x1, y0 + 1.0, 28.0, 'W', 'folds', 2.2, 5, 0.45, 'oak_l')
    wall_shelves_y(zone, x1, 42.0, 64.0, 'W', 'shoes', 2.2, 7, 0.32, 'wall_w')
    fitting_rooms(zone, x0 + 0.5, x0 + 7.5, y1, 'S', 5)
    counter_at(zone, x1 - 3.0, y1 - 3.0, 'S', 2.6, 0.7)
    node('ds_door', 45.6, 35.0); node('ds_c0', 52.0, 35.0); node('ds_c1', 52.0, 22.0); node('ds_c2', 52.0, 11.0); node('ds_c3', 52.0, 48.0); node('ds_c4', 52.0, 60.0); node('ds_c5', 54.0, 67.5)
    for (a, b) in (('ds_door', 'ds_c0'), ('ds_c0', 'ds_c1'), ('ds_c1', 'ds_c2'), ('ds_c0', 'ds_c3'), ('ds_c3', 'ds_c4'), ('ds_c4', 'ds_c5')): link(a, b)
    link('ds_door', 'c6')


# ------------------------------------------------------------------ the food court and the cafe
def food_court():
    zone = 'iF'
    fx0, fx1, fy0, fy1 = -12.0, 12.0, CY1, 58.0
    with part('s'):
        fU('terrazzo', fx0, fy0, fx1, fy1, FL + 0.003); fD('ceil_w', fx0, fy0, fx1, fy1, 5.6)
        fS('wall_w', fx0, fx1, 5.6, CEIL, CY1 + 0.02)
        fE('wall_w', fy0, fy1, FL, 5.6, fx0); fW('wall_w', fy0, fy1, FL, 5.6, fx1); fS('tile_w', fx0, fx1, FL, 5.6, fy1)
    collide((fx0, CY1 - 0.1, 5.6), (fx1, CY1 + 0.1, CEIL))
    with part(zone): _food_court(zone, fx0, fx1, fy0, fy1)


def _food_court(zone, fx0, fx1, fy0, fy1):
    collide((fx0 - 0.3, fy0 + 0.3, 0), (fx0, fy1, 5.6)); collide((fx1, fy0 + 0.3, 0), (fx1 + 0.3, fy1, 5.6)); collide((fx0, fy1, 0), (fx1, fy1 + 0.3, 5.6))
    with part(zone):
        x = fx0 + 0.3
        while x < fx1 - 0.2:
            box('oak_l@80', (x - 0.03, fy0 + 0.6, 5.0), (x + 0.03, fy1 - 4.0, 5.6), bottom=True)
            x += 0.3
        text('sign_w_d', 'FOOD COURT', 0.75, (0, CY1 - 0.2, 5.95), 'S', 0.03)
    # (2026-12-10, agent "brand": the counters are LANTERN NOODLES, EMBER & BUN and HEARTH & CRUMB, a bakery - each one's
    #  wordmark from the brand atlas over its menu board; the boards' headers carry the same names: make_mall_tex.py)
    for k, (nm, slug) in enumerate((('LANTERN NOODLES', 'lantern_noodles'), ('EMBER & BUN', 'ember_bun'), ('HEARTH & CRUMB', 'hearth_crumb'))):
        x0 = -11.0 + k * 7.5
        xm = x0 + 3.25
        with part(zone):
            body, top, kick = t_counter(6.5, 0.8)
            put_at('veneer@80', body, xm, 55.0, FL); put_at('marble@80', top, xm, 55.0, FL); put_at('bronze@60', kick, xm, 55.0, FL)
            base, glass, shelf_, lit = t_case_curved(2.4)
            put_at('veneer@70', base, xm + 1.6, 54.25, FL + 0.0, 0.0) if False else None
            put_at('glass_i@50', glass, xm + 1.6, 55.0, FL + 0.1); put_at('lamp_in@60', lit, xm + 1.6, 55.0, FL + 0.1)
            fr = Mesh()
            for i in range(8):
                for j in range(2):
                    fr.extend(placed(t_pastry((i + j + k) % 4), (-1.0 + i * 0.28, -0.15 + j * 0.25, 0.0), 0.3 * i))
            put_at(['food_br', 'food_c', 'food_k'][k] + '@25', fr, xm + 1.6, 55.0, FL + 1.04)
            for xx in (xm - 2.2, xm - 1.0):
                dark, screen = t_till(); put_at('black@40', dark, xx, 55.0, FL + 1.03, math.pi); put_at('screen_lit@40', screen, xx, 55.0, FL + 1.03, math.pi)
            wk = Mesh(); rbox(wk, (-3.0, -0.35, 0.0), (3.0, 0.35, 0.92), 0.01, 1); put_at('brushed@60', wk, xm, 57.55, FL)
            hood = Mesh(); rbox(hood, (-2.0, -0.55, 0.0), (2.0, 0.0, 0.5), 0.02, 2); put_at('brushed@60', hood, xm, 57.95, FL + 2.3)
            if k == 0:
                pan = GE.lathe(Mesh(), [(0.0, 0.0), (0.18, 0.0), (0.2, 0.1), (0.0, 0.1)], 16, cap1=True)
                for i in range(3): put_at('black@40', pan, xm - 1.2 + i * 1.2, 57.5, FL + 0.93)
            elif k == 1:
                gr = Mesh(); rbox(gr, (-0.8, -0.3, 0.0), (0.8, 0.3, 0.06), 0.005, 1); put_at('black@40', gr, xm - 0.8, 57.5, FL + 0.93)
                fy = Mesh(); rbox(fy, (-0.25, -0.3, 0.0), (0.25, 0.3, 0.3), 0.01, 1); put_at('brushed@40', fy, xm + 1.2, 57.5, FL + 0.93)
            else:                                               # (the bakery: loaves on the counter, where the gelato tubs were)
                loaf = Mesh(); GE.ellip(loaf, (0.0, 0.0, 0.05), 0.15, 0.08, 0.06, 10, 5)
                for i in range(8):
                    put_at(['food_br', 'food_c', 'food_br', 'food_k'][i % 4] + '@25', loaf, xm - 1.3 + (i % 4) * 0.36, 54.85 + (i // 4) * 0.28 - 0.14, FL + 1.0, 0.3 * i)
            steel, black, litm = t_espresso()
            put_at('chrome@40', steel, xm + 2.4, 57.55, FL + 0.92, math.pi); put_at('black@40', black, xm + 2.4, 57.55, FL + 0.92, math.pi); put_at('lamp_in@30', litm, xm + 2.4, 57.55, FL + 0.92, math.pi)
            fS('panel_k@90', x0, x0 + 6.5, 4.5, 5.3, 57.98); brand_face('brand_d@120', xm, 57.975, 4.53, 0.74, 'S', MB.WORD[slug])
            picture_face('atlas_lit@90', xm, 57.965, 3.08, 2.31, 1.3, 'S', MA.MENU[k], 0.0)
            box('black@80', (xm - 1.2, 57.97, 3.03), (xm + 1.2, 58.0, 4.43))
            for i in range(3): pendant(xm - 2.0 + i * 2.0, 55.0, 5.0, 0.14, 1.6)
        collide((x0, 54.6, 0), (x0 + 6.5, 55.4, FL + 1.03)); collide((x0 + 0.2, 57.2, 0), (x0 + 6.3, 57.95, FL + 0.95))
        spot('clerk', xm - 1.6, 55.9, xm - 1.6, 55.0, 1.05)
        spot('queue', xm - 1.6, 53.9, xm - 1.6, 55.0, 1.1); spot('queue', xm - 1.6, 52.8, xm - 1.6, 55.0, 1.1)
    for i in range(4):
        for j in range(3):
            tx, ty = -8.4 + i * 5.6, 43.0 + j * 3.6
            with part(zone):
                table_round_at(tx, ty, 'marble@70' if (i + j) % 2 else 'oak@70', 0.45)
                pendant(tx, ty, 5.6, 0.3, 3.2)
                if (i * 3 + j) % 3 == 0:
                    tray = Mesh(); rbox(tray, (-0.22, -0.16, 0.0), (0.22, 0.16, 0.02), 0.01, 1); put_at('paint_r@25', tray, tx + 0.1, ty, FL + 0.74)
                    cup = Mesh(); lathe(cup, [(0.0, 0.0), (0.035, 0.0), (0.045, 0.11), (0.0, 0.11)], 12); put_at('ceramic_w@25', cup, tx - 0.15, ty + 0.1, FL + 0.74)
            for (dx, dy) in ((0.85, 0), (-0.85, 0), (0, 0.85), (0, -0.85)):
                with part(zone): chair_at(zone, tx + dx, ty + dy, -dx, -dy)
    with part(zone):
        ts = Mesh(); rbox(ts, (-0.5, -0.75, 0.0), (0.5, 0.75, 1.2), 0.02, 2)
        for sx in (-10.8, 10.8): put_at('veneer@60', ts, sx, 51.25, FL)
    for sx in (-10.8, 10.8): collide((sx - 0.5, 50.5, 0), (sx + 0.5, 52.0, FL + 1.2))
    for (lx, ly) in ((-6, 46), (6, 46), (-6, 51), (6, 51)): light_in(lx, ly, 4.8, 0.9)
    node('f0', 0, 44.8); node('f1', 0, 51.6); node('f2', -7.5, 52.4); node('f3', 7.5, 52.4)
    for (a, b) in (('c0', 'f0'), ('f0', 'f1'), ('f1', 'f2'), ('f1', 'f3')): link(a, b)


def cafe():
    zone = 'ia'
    kx, ky = -5.2, 14.5
    with part(zone):
        body, top, kick = t_counter(4.4, 0.6)
        for sy in (-1.2, 1.2):
            put_at('oak@90', body, kx, ky + sy, FL); put_at('marble@90', top, kx, ky + sy, FL); put_at('bronze@60', kick, kx, ky + sy, FL)
        side = t_counter(1.8, 0.6)
        put_at('oak@90', side[0], kx - 1.9, ky, FL, math.pi / 2); put_at('marble@90', side[1], kx - 1.9, ky, FL, math.pi / 2)
        steel, black, litm = t_espresso()
        put_at('chrome@60', steel, kx - 0.8, ky + 1.2, FL + 1.03, math.pi); put_at('black@60', black, kx - 0.8, ky + 1.2, FL + 1.03, math.pi); put_at('lamp_in@30', litm, kx - 0.8, ky + 1.2, FL + 1.03, math.pi)
        g2 = Mesh(); quad2_m(g2, (-0.7, -0.25, 0.0), (0.7, -0.25, 0.0), (0.7, -0.25, 0.4), (-0.7, -0.25, 0.4)); quad2_m(g2, (-0.7, -0.25, 0.4), (0.7, -0.25, 0.4), (0.7, 0.25, 0.4), (-0.7, 0.25, 0.4))
        put_at('glass_i@50', g2, kx + 1.1, ky - 1.2, FL + 1.03)
        fr = Mesh()
        for i in range(6): fr.extend(placed(t_pastry(i % 4), (-0.55 + i * 0.22, 0.0, 0.0), 0.5 * i))
        put_at('food_br@25', fr, kx + 1.1, ky - 1.2, FL + 1.03)
        dark, screen = t_till(); put_at('black@40', dark, kx - 1.0, ky - 1.2, FL + 1.03, math.pi); put_at('screen_lit@40', screen, kx - 1.0, ky - 1.2, FL + 1.03, math.pi)
        for sx in (-2.15, 2.15): tube_put('bronze@90', [(kx + sx, ky - 1.45, FL + 1.03), (kx + sx, ky - 1.45, 3.4)], 0.03, 8)
        box('bronze@90', (kx - 2.25, ky - 1.5, 3.4), (kx + 2.25, ky - 1.4, 3.5))
        picture_face('atlas_lit@90', kx, ky - 1.51, 2.1, 2.2, 1.24, 'S', MA.MENU[3], 0.0)
        box('panel_k@90', (kx - 1.3, ky - 1.49, 3.5), (kx + 1.3, ky - 1.43, 4.18), bottom=True)      # (its wordmark over the bar: 2026-12-10, agent "brand")
        brand_face('brand_d@120', kx, ky - 1.495, 3.53, 0.62, 'S', MB.WORD['copper_kettle'])
        for i in range(3): pendant(kx - 1.4 + i * 1.4, ky, HALL_C, 0.16, 3.3)
    collide((kx - 2.2, ky - 1.5, 0), (kx + 2.2, ky - 0.9, FL + 1.03)); collide((kx - 2.2, ky + 0.9, 0), (kx + 2.2, ky + 1.5, FL + 1.03)); collide((kx - 2.2, ky - 1.5, 0), (kx - 1.6, ky + 1.5, FL + 1.03))
    spot('clerk', kx - 0.6, ky - 0.4, kx - 0.6, ky - 1.2, 1.05)
    spot('queue', kx - 0.6, ky - 2.3, kx - 0.6, ky - 1.2, 1.1); spot('queue', kx - 0.6, ky - 3.3, kx - 0.6, ky - 1.2, 1.1)
    light_in(kx, ky, 3.2, 0.8)
    for k in range(4):
        tx, ty = 3.6 + (k % 2) * 2.6, 11.0 + (k // 2) * 3.2
        with part(zone): table_round_at(tx, ty, 'marble@70', 0.36)
        for dx in (-0.72, 0.72):
            with part(zone): chair_at(zone, tx + dx, ty, -dx, 0)


# ------------------------------------------------------------------ all of it
def nearest_c(x):
    """The galleria's node nearest a shop's door (on a tie the one nearer the middle)."""
    cs = [('c3', -42.0), ('c2', -30.0), ('c1', -15.0), ('c0', 0.0), ('c4', 15.0), ('c5', 30.0), ('c6', 42.0)]
    return min(cs, key=lambda c: (abs(c[1] - x), abs(c[1])))[0]


def inside():
    granite_floor()
    galleria()
    atrium()
    concourse_furniture()
    shop_front_y(-CX, 'E', 'BIGBARN FOODS', 'k', 'sign_y', 'iW', 'bigbarn'); shop_front_y(CX, 'W', 'FERNLEY & ROOK', 'k', 'sign_w', 'iE', 'fernley_rook')
    themes_s = ['shoes', 'books', 'sport', 'optic', 'kids', 'stationery']
    themes_n = ['home', 'electronics', 'surf', 'pharmacy']
    for i, (x0, x1) in enumerate(UNITS_S):
        n, pc, sg, slug = NAMES_S[i]
        z = 'iS%d' % i
        shop_front(x0, x1, CY0, 'N', n, pc, sg, z, slug)
        rx0, rx1, ry0, ry1 = x0 + 0.3, x1 - 0.3, BY0 + 0.25, CY0 - 0.12
        t = themes_s[i]
        with part(z):
            if t == 'shoes': shop_shoes(z, rx0, ry0, rx1, ry1, 'N')
            elif t == 'books': shop_books(z, rx0, ry0, rx1, ry1, 'N')
            elif t == 'sport': shop_fashion(z, rx0, ry0, rx1, ry1, 'N', ['fab_s', 'fab_a', 'fab_d'], (1, 0))
            elif t == 'optic': shop_optic(z, rx0, ry0, rx1, ry1, 'N')
            elif t == 'kids': shop_kids(z, rx0, ry0, rx1, ry1, 'N')
            else: shop_books(z, rx0, ry0, rx1, ry1, 'N', stationery=True)
        xm = (x0 + x1) / 2
        node(z + '_o', xm, 32.2); link(z + '_o', z + '_d'); link(z + '_o', nearest_c(xm))
        # ITS WINDOW ON THE CAR PARK, DRESSED (2026-12-10, agent "mall3": from the plaza the windows were blank grey - a
        # white partition with two small posters). A display box 1.5 m deep behind the glass: its back wall in the
        # shop's own colour (the shell's, lit at night), three lit posters 1.3 m wide, a low oak plinth with the shop's
        # GOODS on it (shelf lines: the game instances them - shop_goods.cpp) and stepped risers, the sport shop's mannequins.
        with part('s'): fS('disp_' + pc, rx0, rx1, FL, SH_C, ry0 + 1.497)
        with part(z):
            pl = Mesh(); rbox(pl, (rx0 + 0.6, ry0 + 0.15, 0.0), (rx1 - 0.6, ry0 + 1.3, 0.3), 0.02, 2); put_at('oak@90', pl, 0, 0, FL)
            for (k, dx) in enumerate((-3.6, 0.0, 3.6)):
                poster_at('atlas_lit@150', xm + dx, ry0 + 1.488, FL + 0.75, 1.3, 'S', ([1, 5, 2, 3, 2, 5][i], [0, 4, 1, 3, 2, 5][i], [0, 5, 0, 3, 2, 5][i])[k])
            kind = {'shoes': 'shoes', 'books': 'covers', 'sport': 'folds', 'optic': 'glasses', 'kids': 'toys', 'stationery': 'stationery'}[t]
            for (xa, xb) in ((rx0 + 0.9, xm - 2.2), (xm + 2.2, rx1 - 0.9)):
                shelf(kind, (xa, ry0 + 0.22, FL + 0.3), (xb, ry0 + 0.22, FL + 0.3), (0, -1), 0.45, 0.5)
                rs = Mesh(); rbox(rs, (xa, ry0 + 0.72, 0.3), (xb, ry0 + 1.25, 0.62), 0.015, 2); put_at('oak_l@90', rs, 0, 0, FL)
                shelf(kind, (xa, ry0 + 0.74, FL + 0.62), (xb, ry0 + 0.74, FL + 0.62), (0, -1), 0.45, 0.5)
            if t in ('sport', 'shoes', 'kids'):
                for dx in (-0.9, 0.9): mannequin_at(xm + dx, ry0 + 0.75, -math.pi / 2, ['fab_s', 'fab_a'][int(dx > 0)], int(dx > 0), 0.3)
            else:
                cube = Mesh(); rbox(cube, (-0.35, -0.35, 0.3), (0.35, 0.35, 0.95), 0.02, 2)
                for dx in (-0.9, 0.9): put_at('marble@90', cube, xm + dx, ry0 + 0.75, FL)
                for dx in (-0.9, 0.9): shelf(kind, (xm + dx - 0.3, ry0 + 0.5, FL + 0.95), (xm + dx + 0.3, ry0 + 0.5, FL + 0.95), (0, -1), 0.5, 0.5)
        collide((rx0 + 0.6, ry0 + 0.15, 0), (rx1 - 0.6, ry0 + 1.3, FL + 0.3))
    for i, (x0, x1) in enumerate(UNITS_N):
        n, pc, sg, slug = NAMES_N[i]
        z = 'iN%d' % i
        shop_front(x0, x1, CY1, 'S', n, pc, sg, z, slug)
        rx0, rx1, ry0, ry1 = x0 + 0.3, x1 - 0.3, CY1 + 0.12, 57.8
        t = themes_n[i]
        with part(z):
            if t == 'home': shop_home(z, rx0, ry0, rx1, ry1, 'S')
            elif t == 'electronics': shop_electronics(z, rx0, ry0, rx1, ry1, 'S')
            elif t == 'surf': shop_fashion(z, rx0, ry0, rx1, ry1, 'S', ['fab_c', 'fab_s', 'fab_a'], (0, 1), surf=True)
            else: shop_pharmacy(z, rx0, ry0, rx1, ry1, 'S')
        xm = (x0 + x1) / 2
        node(z + '_o', xm, 37.8); link(z + '_o', z + '_d'); link(z + '_o', nearest_c(xm))
    supermarket()
    department_store()
    food_court()
    with part('ia'): cafe()
    # (round the pool: its ring bench reaches 3.12 m from (0, 23); the cafe stands west of the walk in, its tables east)
    nodes = [('h0', 0, BY0 - 10), ('h1', 0, BY0 - 2), ('h2', 1.5, 17.5), ('h5', 4.6, 23.0), ('h4', 3.5, 28.6), ('h7', -2.0, 18.2), ('h6', -4.6, 23.0), ('h3', -3.5, 28.6),
             ('c0', 0, 35), ('c1', -15, 35), ('c2', -30, 35), ('c3', -42, 35), ('c4', 15, 35), ('c5', 30, 35), ('c6', 42, 35)]
    for (nm, x, y) in nodes: node(nm, x, y)
    for (a, b) in (('h0', 'h1'), ('h1', 'h2'), ('h2', 'h5'), ('h5', 'h4'), ('h4', 'c0'), ('h2', 'h7'), ('h7', 'h6'), ('h6', 'h3'), ('h3', 'c0'),
                   ('c0', 'c1'), ('c1', 'c2'), ('c2', 'c3'), ('c0', 'c4'), ('c4', 'c5'), ('c5', 'c6')): link(a, b)
    for (x, y, yaw) in ((-24.0, 32.0, 0.4), (-23.2, 31.2, -2.3), (-24.6, 31.0, 2.6), (25.0, 38.0, 1.2), (25.8, 38.8, -1.9), (3.0, BY0 - 9.0, 0.5), (3.8, BY0 - 9.8, -2.4), (5.0, 25.0, 0.0), (5.8, 25.6, -2.0)):
        rec(NAV, 'spot group %.3f %.3f %.3f %.4f' % (x, FL, -y, yaw + math.pi))
    rec(NAV, 'shoppers 28')
