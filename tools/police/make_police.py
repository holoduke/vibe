# Builds the POLICE CAR (2026-12-10, the owner: police cars were military green - "they must look like police"): the
# saloon of tools/saloon/make_saloon.py (its hull, cabin, running gear and car.json are made by that script's own code,
# run here with its output folder set to assets/police) dressed as a patrol car to go with the officers' navy uniform and
# its yellow-and-blue check band (people.glsl):
#   - a white body (the engine paints s_paint white for a police car: jeep.cpp npc_paint_of),
#   - a check band of yellow and navy blocks, two rows, along both flanks (broken over the wheel arches),
#   - POLICE in navy on both flanks over the band, on the bonnet (read from in front) and on the boot lid,
#   - a navy line along the sills.
# The light bar on the roof is the engine's own (jeep.cpp "THE MILITARY POLICE": its lamps flash blue and red while the
# siren is on and light the ground round the car at night - render/lights.cpp). No force's name or crest anywhere.
#   "C:\Program Files\Blender Foundation\Blender 5.3\blender.exe" -b --python tools/police/make_police.py
# (POLICE_PREVIEW=1: also assets/police/preview_*.png, as SALOON_PREVIEW; SALOON_VIEWS limits the views)
# Output (assets/police/): body.mesh, wheel.mesh, steering.mesh, car.json - the saloon's files and numbers, the body
# with the livery's groups s_yellow and s_navy (jeep.cpp kSMats).
import os

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
src = open(os.path.join(ROOT, 'tools', 'saloon', 'make_saloon.py')).read()


def swap(a, b):
    global src
    assert src.count(a) == 1, 'make_saloon.py changed: %r found %d times' % (a, src.count(a))
    src = src.replace(a, b)


swap("OUT = os.path.join(ROOT, 'assets', 'saloon')", "OUT = os.path.join(ROOT, 'assets', 'police')")
swap("'s_light_lens', 's_light_drl', 's_light_brake', 's_light_rev']",
     "'s_light_lens', 's_light_drl', 's_light_brake', 's_light_rev', 's_yellow', 's_navy']")
swap("HULL = build_body(); BODY = take()", "HULL = build_body(); police_kit(); BODY = take()")
swap("if os.environ.get('SALOON_PREVIEW') == '1':", "if os.environ.get('POLICE_PREVIEW') == '1':")
swap("    if os.environ.get('SALOON_COLOR'):", "    COLS.update({'s_paint': (0.86, 0.86, 0.84), 's_yellow': (0.86, 0.66, 0.04), 's_navy': (0.012, 0.022, 0.075)})\n    if os.environ.get('SALOON_COLOR'):")

KIT = r'''
# ================================================================== the police car's livery (tools/police/make_police.py)
def letters(g, body, size, place, normal):
    """Flat letters (Blender's own font, bold if there is one), laid on the body: `place(u, v)` takes a point of the
    text's plane (u along the line, centred; v up from the baseline) to the body's surface; `normal(p)` is the
    outward normal there."""
    try:
        cu = bpy.data.curves.new('t', 'FONT')
        cu.body = body; cu.size = size; cu.extrude = 0.0; cu.align_x = 'CENTER'
        try:
            cu.font = bpy.data.fonts.load('C:/Windows/Fonts/arialbd.ttf')
        except Exception:
            pass
        ob = bpy.data.objects.new('t', cu)
        bpy.context.scene.collection.objects.link(ob)
        dg = bpy.context.evaluated_depsgraph_get()
        me = bpy.data.meshes.new_from_object(ob.evaluated_get(dg))
        me.calc_loop_triangles()
        for t in me.loop_triangles:
            P = [place(me.vertices[i].co.x, me.vertices[i].co.y) for i in t.vertices]
            n = normal((P[0] + P[1] + P[2]) / 3.0)
            tri(g, P, [n, n, n])
        bpy.data.objects.remove(ob)
    except Exception as e:
        print('CAR text "%s" skipped (%s)' % (body, e))


def on_flank(y, z, off=0.004):
    return Vector((side_x(y, z) + off, y, z))


def flank_n(y, z):
    a, b = on_flank(y - 0.02, z, 0.0), on_flank(y + 0.02, z, 0.0)
    c, d = on_flank(y, z - 0.02, 0.0), on_flank(y, z + 0.02, 0.0)
    n = (b - a).cross(d - c)
    if n.x < 0.0: n = -n
    return n.normalized()


def in_arch(y, z, pad=0.03):
    return any(math.hypot(y - ay, z - WR) < ARCH + pad for ay in (AXF, AXR))


def police_kit():
    """The livery on the right flank, then mirrored (MIR) onto the left; the bonnet's and the boot's words once."""
    Z0, ZM, Z1 = 0.52, 0.64, 0.76                     # the band's two rows (under the shoulder, over the sill)
    Y0, Y1, CELL = -2.22, 2.18, 0.20                  # nose to tail, blocks 20 cm long
    n = int(round((Y1 - Y0) / CELL))
    for m in (IDN, MIR):
        with xf(m):
            for i in range(n):
                ya, yb = Y0 + CELL * i, Y0 + CELL * (i + 1)
                for r, (za, zb) in enumerate(((Z0, ZM), (ZM, Z1))):
                    if in_arch(ya, za) or in_arch(yb, za) or in_arch(ya, zb) or in_arch(yb, zb): continue
                    g = 's_yellow' if (i + r) % 2 == 0 else 's_navy'
                    try: P = [on_flank(ya, za), on_flank(yb, za), on_flank(yb, zb), on_flank(ya, zb)]
                    except AssertionError: continue      # (over the nose's fall: no flank there)
                    quad_out(g, P[0], P[1], P[2], P[3], (0.0, 0.5 * (ya + yb), 0.6))
            # a navy line along the sill, between the arches
            for (ya, yb) in ((AXR + ARCH + 0.06, AXF - ARCH - 0.06),):
                k = int((yb - ya) / 0.10)
                for j in range(k):
                    y0, y1 = ya + (yb - ya) * j / k, ya + (yb - ya) * (j + 1) / k
                    quad_out('s_navy', on_flank(y0, 0.31), on_flank(y1, 0.31), on_flank(y1, 0.36), on_flank(y0, 0.36), (0.0, 0.5 * (y0 + y1), 0.6))
    # POLICE over the band on the doors, read from the side: toward the nose on the right flank, toward the tail on the
    # left (not mirrored - laid on each flank by itself)
    yc, zb = 0.40, Z1 + 0.035
    letters('s_navy', 'POLICE', 0.19, lambda u, v: on_flank(yc + u, zb + v, 0.005), lambda p: flank_n(p.y, p.z))
    def left(p): return Vector((-p.x, p.y, p.z))
    letters('s_navy', 'POLICE', 0.19, lambda u, v: left(on_flank(yc - u, zb + v, 0.005)), lambda p: left(flank_n(p.y, p.z)))
    # the bonnet: POLICE read by somebody in front of the car (u runs toward -x, up the bonnet toward the screen)
    letters('s_navy', 'POLICE', 0.26, lambda u, v: Vector((-u, 1.92 - v, top_z(-u, 1.92 - v) + 0.005)), lambda p: Vector((0.0, 0.15, 1.0)).normalized())
    # the boot lid: read from behind (u runs toward +x, up the lid toward the rear screen)
    letters('s_navy', 'POLICE', 0.17, lambda u, v: Vector((u, -2.30 + v, top_z(u, -2.30 + v) + 0.005)), lambda p: Vector((0.0, -0.1, 1.0)).normalized())
'''
swap("# ================================================================== build, check, write\n", KIT + "\n\n# ================================================================== build, check, write\n")
os.makedirs(os.path.join(ROOT, 'assets', 'police'), exist_ok=True)
__file__ = os.path.join(ROOT, 'tools', 'saloon', 'make_saloon.py')      # (ROOT in the saloon's code is found from its own path)
exec(compile(src, __file__, 'exec'))
