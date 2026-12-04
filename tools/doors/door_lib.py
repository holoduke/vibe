# Doors for a building's script (2026-12-04). A building's script says WHERE a door hangs and names a design
# of the kit (tools/doors/make_doors.py -> assets/doors/kit.mesh); the engine hangs the leaf and moves it
# (src/npc/door.h, src/engine/vk_engine/doors.cpp - the line's format is at the top of that file).
#
#   exec(open(os.path.join(ROOT, 'tools', 'doors', 'door_lib.py')).read())
#   put_door('steel', 's', 0, (x, y, z), 90.0, 1.0, 2.1, 100.0, 1.0, 4.0, 'steel')
#   ...
#   write_doors(os.path.join(OUT, 'x.doors'), 'the x: its doors (tools/x/make_x.py)')
#
# The owner's rule: "all doors in the game should be open or closed. and with 'e' we can open doors. not doors
# without something behind it." So: no leaf modelled in a building's own mesh, no door painted on a wall, no
# bare gap where a door belongs; behind every door a room (door_room below builds a small one out of the
# script's own box / collide), or - a cupboard, a hatch - the door LOCKED.
#
# Coordinates: the building's Blender frame (X east, Y north, Z up). yaw: the way the shut leaf runs from its
# hinge, degrees from +X counter-clockwise (0 = toward +X, 90 = toward +Y). travel of a swing: degrees, + =
# counter-clockwise seen from above.
LOCKED, AUTO, OPEN, NPC = 1, 2, 4, 8
DOORS = []


def put_door(design, kind, flags, hinge, yaw, width, height, travel, secs, after, paint, frame=0):
    """A leaf of the kit: design, how it opens ('s' swings, 'l' slides, 'r' rolls up), flags, the foot of its
    hinge edge, the way the shut leaf runs, its size, its travel (degrees / metres / share of its height), the
    seconds it takes, the seconds after which it shuts itself (0: stays), its paint, 1 = the kit's frame too."""
    DOORS.append('door %s %s %d %.3f %.3f %.3f %.2f %.3f %.3f %.3f %.2f %.1f %s %d' % (design, kind, flags, hinge[0], hinge[1], hinge[2], yaw, width, height, travel, secs, after, paint, frame))


def put_pair(design, kind, flags, mid, along, width, height, travel, secs, after, paint, frame=0):
    """Two leaves that meet at `mid` (x, y, z), the doorway running along `along` degrees; `width` each.
    Swing: travel degrees for the first leaf (the second mirrors it). Slide: each slides `travel` m away."""
    import math as _m
    c, s = _m.cos(_m.radians(along)), _m.sin(_m.radians(along))
    a = (mid[0] - c * width, mid[1] - s * width, mid[2])
    b = (mid[0] + c * width, mid[1] + s * width, mid[2])
    if kind == 's':
        put_door(design, kind, flags, a, along, width, height, travel, secs, after, paint, frame)
        put_door(design, kind, flags, b, along + 180.0, width, height, -travel, secs, after, paint, frame)
    else:
        # (a sliding leaf's "hinge" is the edge away from where it slides to: both leaves start at the middle)
        put_door(design, kind, flags, mid, along + 180.0, width, height, travel, secs, after, paint, frame)
        put_door(design, kind, flags, mid, along, width, height, travel, secs, after, paint, frame)


def write_doors(path, title):
    with open(path, 'w') as f:
        f.write('# %s; the format: src/engine/vk_engine/doors.cpp\n' % title)
        for t in DOORS: f.write(t + '\n')
    print('DOORS', len(DOORS), '->', path)


def door_room(box, collide, lo, hi, door_side, d0, d1, dh=2.1, wall='g_wall', floor='g_conc', ceil='g_white', t=0.15,
              light=None, lights=None, lamp='g_light', shell=True):
    """A small real room behind a door: floor, ceiling, four walls of thickness t INSIDE lo..hi (x0, y0, z0) ..
    (x1, y1, z1), an opening d0..d1 (along the wall) x dh in the wall on `door_side` ('S' -Y, 'N' +Y, 'W' -X,
    'E' +X). box(g, lo, hi), collide(lo, hi): the script's own. shell: the walls are solid for the walker (the
    building's own collider must leave lo..hi free). light: a lamp strip under the ceiling and a point for the
    engine's lights list `lights`."""
    x0, y0, z0 = lo; x1, y1, z1 = hi
    box(floor, (x0, y0, z0 - 0.05), (x1, y1, z0))
    box(ceil, (x0, y0, z1), (x1, y1, z1 + 0.05))
    def wall_x(y, a, b, side):
        ya, yb = (y, y + t) if side == 'S' else (y - t, y)
        segs = [(a, b, z0, z1)]
        if side == door_side: segs = [(a, d0, z0, z1), (d1, b, z0, z1), (d0, d1, z0 + dh, z1)]
        for (p, q, za, zb) in segs:
            if q - p < 0.005 or zb - za < 0.005: continue
            box(wall, (p, ya, za), (q, yb, zb))
            if shell: collide((p, ya, za), (q, yb, zb))
    def wall_y(x, a, b, side):
        xa, xb = (x, x + t) if side == 'W' else (x - t, x)
        segs = [(a, b, z0, z1)]
        if side == door_side: segs = [(a, d0, z0, z1), (d1, b, z0, z1), (d0, d1, z0 + dh, z1)]
        for (p, q, za, zb) in segs:
            if q - p < 0.005 or zb - za < 0.005: continue
            box(wall, (xa, p, za), (xb, q, zb))
            if shell: collide((xa, p, za), (xb, q, zb))
    wall_x(y0, x0, x1, 'S'); wall_x(y1, x0, x1, 'N')
    wall_y(x0, y0 + t, y1 - t, 'W'); wall_y(x1, y0 + t, y1 - t, 'E')
    if shell:
        collide((x0, y0, z0 - 0.3), (x1, y1, z0)); collide((x0, y0, z1), (x1, y1, z1 + 0.2))
    if light is not False:
        mx, my = 0.5 * (x0 + x1), 0.5 * (y0 + y1)
        box(lamp, (mx - 0.45, my - 0.08, z1 - 0.04), (mx + 0.45, my + 0.08, z1))
        if lights is not None: lights.append((mx, my, z1 - 0.45))


def solid_but(box, collide, lo, hi, hole_lo, hole_hi, g=None):
    """The box lo..hi with the box hole_lo..hole_hi left out, in up to six pieces: as colliders, or - with a
    material g - as drawn boxes that are solid too (a room inside a block that was one solid)."""
    (x0, y0, z0), (x1, y1, z1) = lo, hi
    (a0, b0, c0), (a1, b1, c1) = hole_lo, hole_hi
    a0, b0, c0, a1, b1, c1 = max(a0, x0), max(b0, y0), max(c0, z0), min(a1, x1), min(b1, y1), min(c1, z1)
    parts = [((x0, y0, z0), (a0, y1, z1)), ((a1, y0, z0), (x1, y1, z1)), ((a0, y0, z0), (a1, b0, z1)), ((a0, b1, z0), (a1, y1, z1)),
             ((a0, b0, z0), (a1, b1, c0)), ((a0, b0, c1), (a1, b1, z1))]
    for (p, q) in parts:
        if q[0] - p[0] < 0.01 or q[1] - p[1] < 0.01 or q[2] - p[2] < 0.01: continue
        if g: box(g, p, q); collide(p, q)
        else: collide(p, q)
