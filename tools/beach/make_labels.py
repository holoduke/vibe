# The beach bar's bottle labels, packed (2026-12-06): run in Blender -
#   blender -b --python tools/beach/make_labels.py -- <folder with l00.png .. l17.png> [<folder for previews>]
# The pictures are flat label artwork from an image generator (one per line of labels.py LABELS, any
# size near 3:4; too large for the repository - only the packed sheet is kept). Writes
# tools/beach/labels_sheet.png: the lower quarter of the goods atlas (4096 x 1024), every label
# scaled into its cell (labels.py). Then:
#   blender -b --python tools/shop/make_goods.py      (pastes the sheet into assets/shop/goods.png)
#   blender -b --python tools/beach/make_beach.py     (the bottles read the cells by their uv)
import bpy, os, sys
import numpy as np

_here = os.path.dirname(os.path.abspath(__file__))
exec(open(os.path.join(_here, 'labels.py')).read())
args = sys.argv[sys.argv.index('--') + 1:] if '--' in sys.argv else []
if not args: raise SystemExit('make_labels.py -- <folder with l00.png ...> [<folder for previews>]')
SRC = args[0]
PREVIEW = args[1] if len(args) > 1 else None


def load(path, paper):
    """The picture as linear RGB, row 0 = top; clear parts over the label's paper."""
    img = bpy.data.images.load(path)
    w, h = img.size
    px = np.empty(w * h * 4, np.float32)
    img.pixels.foreach_get(px)
    bpy.data.images.remove(img)
    px = px.reshape(h, w, 4)[::-1]
    a = px[:, :, 3:4]
    rgb = px[:, :, :3] * a + np.array(paper, np.float32)[None, None, :] * (1.0 - a)
    return np.power(np.clip(rgb, 0.0, 1.0), 2.2), float(a.mean())


def box_weights(n_in, n_out):
    """Area weights (n_out x n_in): each output pixel is the mean of the input it covers."""
    Wm = np.zeros((n_out, n_in), np.float32)
    s = n_in / float(n_out)
    for o in range(n_out):
        a, b = o * s, (o + 1) * s
        for i in range(int(a), min(n_in, int(np.ceil(b)))):
            Wm[o, i] = max(0.0, min(b, i + 1) - max(a, i)) / s
    return Wm


def save(arr, path):
    h, w = arr.shape[:2]
    img = bpy.data.images.new('out', width=w, height=h, alpha=False)
    rgba = np.concatenate([np.clip(arr, 0, 1), np.ones((h, w, 1), np.float32)], 2)
    img.pixels.foreach_set(np.ascontiguousarray(rgba[::-1]).reshape(-1))
    img.filepath_raw = path; img.file_format = 'PNG'; img.save()
    bpy.data.images.remove(img)


bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.context.scene.render.image_settings.color_mode = 'RGB'
bpy.context.scene.render.image_settings.compression = 100
CW, CH = LABEL_CELL
PW, PH = CW - 2 * LABEL_PAD, CH - 2 * LABEL_PAD
sheet = np.zeros((1024, LABEL_ATLAS, 3), np.float32) + np.float32(0.5)
for i, L in enumerate(LABELS):
    lin, alpha = load(os.path.join(SRC, 'l%02d.png' % i), L[2])
    h, w = lin.shape[:2]
    small = np.einsum('oh,hwc->owc', box_weights(h, PH), lin)
    small = np.einsum('pw,owc->opc', box_weights(w, PW), small)
    small = np.power(np.clip(small, 0.0, 1.0), 1.0 / 2.2)
    cell = np.pad(small, ((LABEL_PAD, LABEL_PAD), (LABEL_PAD, LABEL_PAD), (0, 0)), mode='edge')
    x, y = label_cell(i)
    sheet[y - 3072:y - 3072 + CH, x:x + CW] = cell
    print('[labels] %2d %-18s %d x %d, mean alpha %.3f -> cell %d, %d' % (i, L[0], w, h, alpha, x, y), flush=True)
for name, col in LIQUIDS:      # (the drinks' colours: labels.py)
    x, y = liquid_tile(name)
    sheet[y - 3072:y - 3072 + 64, x:x + 64] = np.array(col, np.float32)
save(sheet, os.path.join(_here, 'labels_sheet.png'))
if PREVIEW:      # (to look them over at the size they have in the game: six a picture)
    os.makedirs(PREVIEW, exist_ok=True)
    for k in range(0, len(LABELS), 6):
        row = [sheet[label_cell(i)[1] - 3072:label_cell(i)[1] - 3072 + CH, label_cell(i)[0]:label_cell(i)[0] + CW] for i in range(k, min(k + 6, len(LABELS)))]
        save(np.concatenate(row, 1), os.path.join(PREVIEW, 'labels_preview_%d.png' % (k // 6)))
