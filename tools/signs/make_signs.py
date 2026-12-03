# The road sign kit (2026-12-03): run in Blender -  blender -b --python tools/signs/make_signs.py
# Writes assets/signs/kit.mesh and kit.blend.
#
# The kit is FLAT PARTS, not finished signs: the game puts a sign together from them when the
# stretch of road it stands on is streamed in (src/engine/vk_engine/sign_kit.h), because what a
# sign says is worked out there - names from the places registry, distances along the centre
# lines (src/engine/road_signs.h, assets/world/home.signs).
#   c.<code>   a character: its outline filled with triangles, capital height 1, the pen at (0, 0)
#   a.<code>   its advance: one triangle (0,0) (advance,0) (0,1)
#   p.<name>   a plate or a pictogram, about 1 across, its middle at (0, 0); one colour each -
#              the game stacks them (a red triangle, the same smaller in white, a black picture)
# In the file a part lies in the plane z = 0 seen from +z: x to the reader's right, y up.
import bpy, math, os

_here = os.path.dirname(os.path.abspath(__file__))
exec(open(os.path.join(_here, 'sign_lib.py')).read())
OUT = os.path.join(os.path.dirname(os.path.dirname(_here)), 'assets', 'signs')
os.makedirs(OUT, exist_ok=True)
bpy.ops.wm.read_factory_settings(use_empty=True)

PARTS = {}
CHARS = ''.join(chr(c) for c in range(32, 127))
for ch in CHARS:
    tris, adv = glyph(ch)
    if tris: PARTS['c.%d' % ord(ch)] = tris
    PARTS['a.%d' % ord(ch)] = [[(0.0, 0.0), (adv, 0.0), (0.0, 1.0)]]

PARTS['p.tri'] = ngon(0.0, 0.0, 1.0 / math.sqrt(3.0), 3, math.radians(90.0), 0.055, 5)      # a warning triangle, side 1, point up
PARTS['p.disc'] = disc(0.0, 0.0, 0.5, 40)
PARTS['p.oct'] = ngon(0.0, 0.0, 0.5 / math.cos(math.pi / 8.0), 8, math.radians(22.5))        # 1 across the flats
PARTS['p.arrow'] = pic_arrow()
PARTS['p.bend'] = pic_bend()
PARTS['p.rocks'] = pic_rocks()
PARTS['p.plane'] = pic_plane()
PARTS['p.excl'] = pic_excl()
PARTS['p.barrier'] = pic_barrier()
PARTS['p.barrier_s'] = pic_barrier_stripes()
PARTS['p.fuel'] = pic_fuel()
PARTS['p.fuel_w'] = pic_fuel_window()
PARTS['p.food'] = pic_food()
PARTS['p.bus'] = pic_bus()
PARTS['p.bus_w'] = pic_bus_windows()
PARTS['p.dead_stem'] = pic_deadend_stem()
PARTS['p.dead_bar'] = pic_deadend_bar()

n = 0
with open(os.path.join(OUT, 'kit.mesh'), 'w') as f:
    for name, tris in PARTS.items():
        f.write('mesh %s %d\n' % (name, len(tris)))
        for t in tris:
            for x, y in t: f.write('%.4f %.4f 0.0000 0.000 0.000 1.000 %.4f %.4f\n' % (x, y, x, y))
        n += len(tris)
print('kit.mesh: %d parts, %d triangles' % (len(PARTS), n))

# (the .blend: every part as an object, the characters laid out in rows)
col = bpy.data.collections.new('kit'); bpy.context.scene.collection.children.link(col)
i = 0
for name, tris in PARTS.items():
    if name.startswith('a.'): continue
    me = bpy.data.meshes.new(name)
    me.from_pydata([(x, y, 0.0) for t in tris for x, y in t], [], [(k, k + 1, k + 2) for k in range(0, 3 * len(tris), 3)]); me.update()
    ob = bpy.data.objects.new(name, me); ob.location = (1.4 * (i % 16), -1.6 * (i // 16), 0.0); col.objects.link(ob)
    i += 1
bpy.ops.wm.save_as_mainfile(filepath=os.path.join(OUT, 'kit.blend'))
