"""Made garments for the MetaHuman cast: a sewing pattern -> a garment draped on one person's body (Blender, headless).

    blender -b --python tools/character/garments/sew.py -- <pattern.json> <raw dir> <out dir> [--over a.blend,b.blend]
                                                           [--preview] [--frames N] [--lint]
      pattern.json  tools/character/garments/patterns/<garment>.json (the format: docs/ARCHITECTURE.md "Made garments")
      raw dir       C:/Users/gillis/dev/mh_raw/<name> (the person's export: the body's joints from the FBX, the WHOLE body
                    from body.dna - mh_body.py)
      out dir       <garment>_<name>.blend (objects <garment>_LOD1/2/3 - the cook's garment levels for the game's 0/1/2: uv = the panels, a vertex group a MetaHuman joint,
                    material made_<garment>), <garment>_c.png / _n.png (the garment's tile: the print, made here - the same
                    for every body), <garment>_<name>.log, with --preview <garment>_<name>.png
      --over        garments this one is worn over (already draped on this body): the cloth collides with them
      --lint        only the pattern: every seam's two lengths, the panels' sizes - no body, no simulation

What happens (all from the pattern file; nothing is modelled by hand):
  1. MEASURE   the body: chest, waist, belly, hip, thigh, neck, shoulder, heights (cm) - the pattern's expressions use them,
               so one pattern is drafted to measure for every body.
  2. PANELS    2D outlines (cm; straight edges and curves) -> triangles (constrained Delaunay, `res` cm); edges that are
               sewn together get the same number of vertices.
  3. PLACE     each panel WITHOUT stretching it and clear of the body: a plane before or behind it, a round cylinder about
               the trunk or an arm, or (a panel pinned as a whole: a waistband) round the body's own outline.
  4. SEW+DRAPE Blender's cloth: the seams are sewing springs (gentle at first, firm at the end), the laid panels the cloth's
               rest shape, the body (and the garments under it) collide, anchors lead the points a garment hangs from to
               their place on the body; first without gravity (the seams close), then with.
  5. FINISH    the seams welded, nothing closer to the skin than `gap`, laid panels (a collar) put on, hems folded back
               (thickness at the edges), levels of detail, skin weights from the body (smoothed where the cloth hangs free),
               the tile's print.
Debugging: SEW_DEBUG=1 (where every corner, edge and gauge went), SEW_TRACK=<panel.edge,...>, SEW_SKIP=<panel,...>, SEW_RAW=1.
"arm_deg" in a pattern drapes with the arms lowered to that angle and takes the garment back to the made pose by its own
weights - it works, but the cloth tangles in the armpit below about 25 degrees: off unless a pattern asks.
"""
import bpy, bmesh, sys, os, json, math, time, struct, zlib
import numpy as np
from mathutils import Vector, geometry, kdtree
from mathutils.bvhtree import BVHTree

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import mh_body

T0 = time.time()
LOG = []


def log(*a):
    s = " ".join(str(x) for x in a)
    LOG.append(s)
    print("[sew]", s, flush=True)


# ================================================================== the reference body (the uv layout and the print)
# An average man, cm. The tile's layout and print are drawn for this body; a graded panel is fitted into its cell.
REF = {"chest": 100.0, "waist": 82.0, "belly": 92.0, "hip": 99.0, "belt": 90.0, "thigh": 55.0, "knee": 38.0, "neck": 40.0,
       "shoulder": 45.0, "bicep": 30.0, "uparm": 30.0, "z_hps": 156.0, "z_sh": 153.0, "z_armpit": 139.0, "z_chest": 134.0,
       "z_waist": 118.0, "z_belt": 104.0, "z_hip": 92.0, "z_crotch": 84.0, "z_knee": 51.0, "z_neck": 156.0, "nk_half": 7.0,
       "nk_back": 4.0, "nk_front": 9.0, "nk_y": 0.5, "front_extra": 9.0, "back_extra": 6.0, "female": 0.0, "underbust": 96.0}
ARM_WORDS = ("upperarm", "lowerarm", "hand", "index", "middle", "ring", "pinky", "thumb", "wrist", "elbow", "palm")


def hull_len(pts):
    """The tape round a slice: the convex hull's perimeter (2D points)."""
    pts = sorted(set((round(float(x), 5), round(float(y), 5)) for x, y in pts))
    if len(pts) < 3:
        return 0.0
    def half(seq):
        h = []
        for p in seq:
            while len(h) >= 2 and (h[-1][0] - h[-2][0]) * (p[1] - h[-2][1]) - (h[-1][1] - h[-2][1]) * (p[0] - h[-2][0]) <= 0:
                h.pop()
            h.append(p)
        return h
    h = half(pts)[:-1] + half(pts[::-1])[:-1]
    return sum(math.dist(h[i], h[(i + 1) % len(h)]) for i in range(len(h)))


def measure(P, arm, J, H, armw):
    """P: the body's vertices (m, z up, the person looks along -y; the arms as made), arm: per vertex is it the arm's, J: joint ->
    position, H: the head mesh's vertices (the neck and the collar bones are the head's), armw: per vertex its arms' weight."""
    T = P[~arm]
    sx = abs(J["upperarm_l"][0])
    def girth(z, pts=T, dz=0.008, xmax=None):
        m = (np.abs(pts[:, 2] - z) < dz) & (np.abs(pts[:, 0]) < (xmax or sx + 0.07))
        return hull_len(pts[m][:, :2]) * 100.0
    def best(z0, z1, fn, pick):
        zs = np.arange(z0, z1, 0.01)
        g = [fn(z) for z in zs]
        i = int(pick(g))
        return g[i], float(zs[i])
    M = {}
    pel, s4, up = J["pelvis"][2], J["spine_04"][2], J["upperarm_l"][2]
    mid = T[(np.abs(T[:, 0]) < 0.012) & (T[:, 2] > 0.4) & (T[:, 2] < pel + 0.05)]
    M["z_crotch"] = float(mid[:, 2].min()) * 100.0
    # the armpit: the lowest point of the line where the arm's weights take over from the trunk's
    seam = P[(armw > 0.3) & (armw < 0.7) & (P[:, 2] < up) & (P[:, 2] > s4 - 0.05)]
    M["z_armpit"] = float(np.percentile(seam[:, 2], 2)) * 100.0 if len(seam) > 10 else (up - 0.095) * 100.0
    M["chest"], zc = best(s4 - 0.02, M["z_armpit"] / 100.0, lambda z: girth(z, xmax=sx + 0.005), np.argmax)
    M["z_chest"] = zc * 100.0
    M["underbust"] = min(girth(zc - 0.07, xmax=sx + 0.005), girth(zc - 0.09, xmax=sx + 0.005))      # (under a bust: what a dart takes in)
    M["waist"], zw = best(pel + 0.06, s4 - 0.03, girth, np.argmin)
    M["z_waist"] = zw * 100.0
    M["belly"], _ = best(pel + 0.04, s4 - 0.03, girth, np.argmax)
    M["hip"], zh = best(M["z_crotch"] / 100.0 + 0.02, pel + 0.04, girth, np.argmax)
    M["z_hip"] = zh * 100.0
    M["z_belt"] = (pel + 0.075) * 100.0
    M["belt"] = girth(pel + 0.075)
    leg = T[T[:, 0] > 0.004]
    M["thigh"] = girth(M["z_crotch"] / 100.0 - 0.03, leg)
    M["z_knee"] = J["calf_l"][2] * 100.0
    M["knee"] = girth(J["calf_l"][2], leg)
    M["shoulder"] = 2.0 * sx * 100.0 + 7.0
    # the shoulder line and the neck, on the trunk and the head together: from the shoulder inward the top rises gently,
    # then steeply - there the neck begins (the high point of the shoulder, where a shoulder seam ends)
    A = np.concatenate([T, H])
    A = A[(A[:, 2] > s4) & (A[:, 2] < J["head"][2])]
    def top(x):
        c = A[np.abs(np.abs(A[:, 0]) - x) < 0.005]
        i = int(np.argmax(c[:, 2]))
        return float(c[i, 2]), float(c[i, 1])
    M["z_sh"] = top(sx)[0] * 100.0
    a, b = np.array(J["upperarm_l"]), np.array(J["lowerarm_l"])
    M["uparm"] = float(np.linalg.norm(b - a)) * 100.0
    u = (b - a) / np.linalg.norm(b - a)
    Aa = P[arm & (P[:, 0] > 0)]
    t = (Aa - a) @ u
    sl = Aa[np.abs(t - 0.45 * M["uparm"] / 100.0) < 0.01]
    e1 = np.cross(u, [0.0, 1.0, 0.0]); e1 /= np.linalg.norm(e1); e2 = np.cross(u, e1)
    M["bicep"] = hull_len(np.stack([(sl - a) @ e1, (sl - a) @ e2], 1)) * 100.0
    return M


def measure_neck(M, tree, J):
    """The neck (rays against the trunk and the head together): its ring a little over the shoulders, its half width, the
    high point of the shoulder beside it, and how far the nape lies behind the shoulder's ridge and the throat before it
    (a garment hangs from that ridge: these say how deep the back and the front neck must be cut, or it slides back)."""
    zn = J["neck_01"][2] + 0.02
    cy = J["neck_01"][1]
    ring = []
    for a in np.radians(np.arange(0.0, 360.0, 5.0)):
        dx, dy = math.sin(a), -math.cos(a)
        hit = tree.ray_cast(Vector((dx * 0.3, cy + dy * 0.3, zn)), Vector((-dx, -dy, 0.0)), 0.3)
        if hit[0] is not None:
            ring.append((hit[0].x, hit[0].y))
    ring = np.array(ring)
    M["neck"] = hull_len(ring) * 100.0
    hx = float(np.abs(ring[:, 0]).max())
    M["nk_half"] = hx * 100.0
    def top(x):
        best = (-1.0, 0.0)
        for y in np.arange(-0.12, 0.14, 0.004):
            hit = tree.ray_cast(Vector((x, y, zn + 0.01)), Vector((0.0, 0.0, -1.0)), 0.3)
            if hit[0] is not None and hit[0].z > best[0]:
                best = (hit[0].z, y)
        return best
    M["z_hps"] = top(hx + 0.025)[0] * 100.0      # (2.5 cm beside the neck: where a shoulder seam ends)
    sx = abs(J["upperarm_l"][0])
    ridge = top(0.5 * (hx + sx))[1]
    M["z_sh"] = max(top(sx)[0], top(sx - 0.02)[0]) * 100.0
    M["nk_back"] = (float(ring[:, 1].max()) - ridge) * 100.0
    M["nk_front"] = (ridge - float(ring[:, 1].min())) * 100.0
    M["z_neck"] = zn * 100.0
    M["nk_y"] = 0.5 * float(ring[:, 1].max() + ring[:, 1].min()) * 100.0
    # THE CLOTH'S WAY. From the shoulder's ridge a garment runs forward over the collar bone and the chest (and back over the
    # shoulder blade) before it hangs: a taut tape from the ridge down to the crotch's height is that much longer than the
    # plain height. A pattern drawn in heights only comes out that much too short in front (the hem rides up, the neck opening
    # is pulled shut) - so patterns add `front_extra` / `back_extra` (cm; near the centre line).
    def way(front):
        x = 0.04                                   # (near the centre line: where a front hangs from the neck's side over the chest)
        zt, yr = top(hx + 0.025)
        sgn = -1.0 if front else 1.0
        pts = [(0.0, zt)]
        z = zt - 0.01
        while z > M["z_crotch"] / 100.0:
            hit = tree.ray_cast(Vector((x, yr + sgn * 0.6, z)), Vector((0.0, -sgn, 0.0)), 0.6)
            if hit[0] is not None:
                pts.append((max((hit[0].y - yr) * sgn, 0.0), z))
            z -= 0.01
        h = []
        for q in pts:                              # (the taut tape: the outer hull, going down)
            while len(h) >= 2 and (h[-1][0] - h[-2][0]) * (q[1] - h[-2][1]) - (h[-1][1] - h[-2][1]) * (q[0] - h[-2][0]) >= 0:
                h.pop()
            h.append(q)
        return sum(math.dist(h[i], h[i + 1]) for i in range(len(h) - 1)) * 100.0 - (zt - h[-1][1]) * 100.0
    M["front_extra"], M["back_extra"] = way(True), way(False)


# ================================================================== the pattern: expressions, outlines, seams
FUNCS = {k: getattr(math, k) for k in ("sqrt", "sin", "cos", "tan", "pi", "atan2", "radians", "degrees", "hypot")}
FUNCS.update({"min": min, "max": max, "abs": abs})


def bez(p0, c, p1, n=24):
    t = np.linspace(0.0, 1.0, n + 1)[:, None]
    return (1 - t) ** 2 * np.array(p0) + 2 * t * (1 - t) * np.array(c) + t ** 2 * np.array(p1)


def poly_len(q):
    return float(np.linalg.norm(np.diff(q, axis=0), axis=1).sum())


def resample(q, n):
    """A polyline in n segments of equal length (n + 1 points)."""
    d = np.concatenate([[0.0], np.cumsum(np.linalg.norm(np.diff(q, axis=0), axis=1))])
    s = np.linspace(0.0, d[-1], n + 1)
    return np.stack([np.interp(s, d, q[:, 0]), np.interp(s, d, q[:, 1])], 1)


class Panel:
    pass


def draft(pat, M):
    """The pattern drafted for the measurements M: [Panel] (outline polylines per edge, cm) and the namespace."""
    ns = dict(FUNCS); ns.update(M)
    panels = {}
    def L(name):                                  # (the length of an edge already drafted: "panel.edge")
        p, e = name.split(".")
        return poly_len(panels[p].edges[e])
    ns["L"] = L
    ev = lambda x: float(eval(x, {"__builtins__": {}}, ns)) if isinstance(x, str) else float(x)
    for k, v in pat.get("vars", []):
        ns[k] = ev(v)
    out = []
    for pj in pat["panels"]:
        for k, v in pj.get("vars", []):
            ns[k] = ev(v)
        if "if" in pj and ev(pj["if"]) <= 0.0:    # (a panel only some bodies get: a man's chest pocket)
            continue
        ol = [o for o in pj["outline"] if "if" not in o or ev(o["if"]) > 0.0]      # ("if": a point only some bodies get - a bust dart)
        pts = [(ev(o["p"][0]), ev(o["p"][1])) for o in ol]
        P = Panel()
        P.name, P.j, P.edges, P.order, P.flags = pj["name"], pj, {}, [], {}
        P.on = list(pj.get("on", []))
        for i, o in enumerate(ol):
            a, b = pts[i], pts[(i + 1) % len(pts)]
            q = bez(a, (ev(o["c"][0]), ev(o["c"][1])), b) if "c" in o else np.array([a, b], np.float64)
            en = o.get("edge", f"e{i}")
            P.edges[en] = q; P.order.append(en); P.flags[en] = o
        P.place = {k: (v if k in ("wrap", "attach", "circ", "env", "fold", "plane", "flat") else (ev(v) if isinstance(v, (str, int, float)) and not isinstance(v, bool) else v))
                   for k, v in pj.get("place", {}).items()}
        P.mirror = False
        panels[P.name] = P; out.append(P)
        if pj.get("mirror"):                      # (the other side: x -> -x, the same edge names)
            Q = Panel()
            Q.name, Q.j, Q.order, Q.flags, Q.mirror = pj["mirror"], pj, P.order, P.flags, True
            Q.edges = {k: v * np.array([-1.0, 1.0]) for k, v in P.edges.items()}
            Q.place = dict(P.place)
            Q.on = [(n[:-2] + ("_r" if n.endswith("_l") else "_l")) if n[-2:] in ("_l", "_r") and len(P.on) == 1 else n for n in P.on]
            for k in ("centre", "x0"):
                if k in Q.place:
                    Q.place[k] = -Q.place[k]
            if "fold" in Q.place:
                Q.place["fold"] = [f"-({Q.place['fold'][1]})", f"-({Q.place['fold'][0]})"]
            if Q.place.get("wrap", "").endswith("_l"):
                Q.place["wrap"] = Q.place["wrap"][:-2] + "_r"
            panels[Q.name] = Q; out.append(Q)
    ns["_seams"] = [s for s in pat["seams"] if len(s) < 4 or ev(s[3]) > 0.0]      # (a seam's 4th entry: a condition, as a point's "if")
    return out, ns


def lint(pat, panels):
    worst = 0.0
    for s in pat["seams"]:
        la = poly_len(panels[s[0].split(".")[0]].edges[s[0].split(".")[1]])
        lb = poly_len(panels[s[1].split(".")[0]].edges[s[1].split(".")[1]])
        r = max(la, lb) / max(min(la, lb), 1e-6)
        worst = max(worst, r if not (len(s) > 2 and "g" in s[2]) else 1.0)
        log(f"  seam {s[0]:24s} {la:6.1f} cm  -  {s[1]:24s} {lb:6.1f} cm" + ("   (gathered)" if len(s) > 2 and "g" in s[2] else f"   {100 * (r - 1):4.1f} %"))
    for p in panels.values():
        q = np.concatenate([p.edges[e] for e in p.order])
        log(f"  panel {p.name:12s} {q[:, 0].max() - q[:, 0].min():6.1f} x {q[:, 1].max() - q[:, 1].min():6.1f} cm")
    return worst


def inside(poly, pts):
    """Which of pts (n x 2) lie inside the polygon (m x 2)."""
    x, y = pts[:, 0], pts[:, 1]
    c = np.zeros(len(pts), bool)
    for i in range(len(poly)):
        x0, y0 = poly[i]; x1, y1 = poly[(i + 1) % len(poly)]
        hit = ((y0 > y) != (y1 > y)) & (x < (x1 - x0) * (y - y0) / (y1 - y0 + 1e-12) + x0)
        c ^= hit
    return c


def seg_dist(poly, pts):
    """Each point's distance to the polygon's outline."""
    d = np.full(len(pts), 1e9)
    for i in range(len(poly)):
        a, b = poly[i], poly[(i + 1) % len(poly)]
        ab = b - a
        t = np.clip(((pts - a) @ ab) / max(float(ab @ ab), 1e-12), 0.0, 1.0)
        d = np.minimum(d, np.linalg.norm(pts - (a + t[:, None] * ab), axis=1))
    return d


def mesh_panels(pat, panels, res):
    """Every panel triangulated. Returns the garment's arrays: V2 (pattern cm), VP (panel index), tris, per panel per edge
    the chain of vertex indices, and the sewing pairs."""
    byname = {p.name: p for p in panels}
    # segments per edge: sewn edges agree (the longer one decides)
    nseg = {}
    for p in panels:
        for e in p.order:
            nseg[(p.name, e)] = max(2, int(round(poly_len(p.edges[e]) / res)))
    for _ in range(4):
        for s in pat["seams"]:
            a, b = tuple(s[0].split(".")), tuple(s[1].split("."))
            n = max(nseg[a], nseg[b]); nseg[a] = nseg[b] = n
    V2, VP, tris, chains = [], [], [], {}
    for pi, p in enumerate(panels):
        base = len(V2)
        ring = []
        for e in p.order:
            q = resample(p.edges[e], nseg[(p.name, e)])
            start = len(ring)
            ring += [tuple(x) for x in q[:-1]]
            chains[(p.name, e)] = [base + start + k for k in range(len(q) - 1)] + [None]
        n = len(ring)
        for k, e in enumerate(p.order):           # (an edge's last vertex is the next edge's first)
            nxt = chains[(p.name, p.order[(k + 1) % len(p.order)])][0]
            chains[(p.name, e)][-1] = nxt
        poly = np.array(ring)
        lo, hi = poly.min(0), poly.max(0)
        gx = np.arange(lo[0], hi[0], res)
        gy = np.arange(lo[1], hi[1], res * 0.866)
        G = np.array([(x + (0.5 * res if j % 2 else 0.0), y) for j, y in enumerate(gy) for x in gx])
        if len(G):
            G = G[inside(poly, G)]
            G = G[seg_dist(poly, G) > 0.55 * res] if len(G) else G
        pts = [Vector(x) for x in ring] + [Vector(x) for x in G]
        r = geometry.delaunay_2d_cdt(pts, [(i, (i + 1) % n) for i in range(n)], [list(range(n))], 1, 1e-6)
        oc, of, ov = r[0], r[2], r[3]
        remap = {}
        for i, src in enumerate(ov):
            remap[i] = src[0] if src else None
        assert all(v is not None for v in remap.values()) and len(oc) == len(pts), f"panel {p.name}: its outline crosses itself"
        area2 = sum(ring[i][0] * ring[(i + 1) % n][1] - ring[(i + 1) % n][0] * ring[i][1] for i in range(n))
        for f in of:
            a, b, c = (base + remap[i] for i in f)
            A, B, C = pts[remap[f[0]]], pts[remap[f[1]]], pts[remap[f[2]]]
            ccw = (B.x - A.x) * (C.y - A.y) - (B.y - A.y) * (C.x - A.x) > 0
            tris.append((a, b, c) if ccw else (a, c, b))
        V2 += [tuple(x) for x in pts]; VP += [pi] * len(pts)
        p.ccw = area2 > 0
    return np.array(V2), np.array(VP), np.array(tris), chains


# ================================================================== the body's frames and outline
class Frame:
    """A cylinder's frame: O + u * h + r * (cos(phi) F + sin(phi) S). torso: u up, phi 0 the front, 90 the person's left."""
    def __init__(self, O, u, F):
        self.O, self.u = np.array(O, np.float64), np.array(u, np.float64) / np.linalg.norm(u)
        F = np.array(F, np.float64); F = F - self.u * (F @ self.u)
        self.F = F / np.linalg.norm(F)
        self.S = np.cross(self.u, self.F)

    def dir(self, phi):
        return math.cos(phi) * self.F + math.sin(phi) * self.S


def outline_table(fr, tree, h0, h1, inside_out, rmax):
    """The body's radius round the frame's axis: a table over (h every cm, phi every 5 degrees), holes filled, never
    under the true surface near by (a running maximum), then smoothed."""
    hs = np.arange(h0 - 0.03, h1 + 0.03, 0.01)
    ph = np.radians(np.arange(0.0, 360.0, 5.0))
    R = np.full((len(hs), len(ph)), np.nan)
    for i, h in enumerate(hs):
        c = fr.O + fr.u * h
        for j, a in enumerate(ph):
            d = fr.dir(a)
            if inside_out:
                hit = tree.ray_cast(Vector(c), Vector(d), rmax)
                if hit[0] is not None:
                    R[i, j] = hit[3]
            else:
                hit = tree.ray_cast(Vector(c + d * rmax), Vector(-d), rmax)
                if hit[0] is not None:
                    R[i, j] = rmax - hit[3]
    if np.isnan(R).all():
        R[:] = 0.05
    for i in range(len(hs)):                      # (holes: round the ring from the neighbours, then from the rows near by)
        row = R[i]
        if np.isnan(row).all():
            continue
        idx = np.where(~np.isnan(row))[0]
        R[i] = np.interp(np.arange(len(ph)), np.concatenate([idx - len(ph), idx, idx + len(ph)]), np.tile(row[idx], 3))
    ok = np.where(~np.isnan(R[:, 0]))[0]
    for i in range(len(hs)):
        if np.isnan(R[i, 0]):
            R[i] = R[ok[np.argmin(np.abs(ok - i))]]
    mx = R.copy()
    for di in (-1, 0, 1):
        for dj in (-1, 0, 1):
            mx = np.maximum(mx, np.roll(np.roll(R, di, 0) if 0 <= di + 1 <= 2 else R, dj, 1))
    k = np.array([1.0, 2.0, 3.0, 2.0, 1.0]); k /= k.sum()
    sm = sum(kv * np.roll(mx, s - 2, 1) for s, kv in enumerate(k))
    pad = np.pad(sm, ((2, 2), (0, 0)), mode="edge")
    sm = sum(kv * pad[s:s + len(hs)] for s, kv in enumerate(k))
    return hs, ph, np.maximum(sm, R)


def table_at(tab, h, phi):
    hs, ph, R = tab
    i = min(max((h - hs[0]) / 0.01, 0.0), len(hs) - 1.001)
    j = (math.degrees(phi) % 360.0) / 5.0
    i0, j0 = int(i), int(j)
    fi, fj = i - i0, j - j0
    j1 = (j0 + 1) % len(ph)
    return ((1 - fi) * (1 - fj) * R[i0, j0] + (1 - fi) * fj * R[i0, j1] + fi * (1 - fj) * R[i0 + 1, j0] + fi * fj * R[i0 + 1, j1])


# ================================================================== pictures (the tile, the preview)
def png_write(path, px):
    h, w = px.shape[:2]
    raw = np.concatenate([np.zeros((h, 1), np.uint8), np.ascontiguousarray(px).reshape(h, w * 4)], 1).tobytes()
    def chunk(t, d):
        c = struct.pack(">I", len(d)) + t + d
        return c + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))


def layout(panels, pad=1.2):
    """The tile's layout from the reference draft: per panel a cell (u0, v0, w, h in uv) - shelves by height, one scale for
    all (so the print has one size on the whole garment). Returns ({panel: cell}, cm per uv unit)."""
    boxes = []
    for p in panels:
        q = np.concatenate([p.edges[e] for e in p.order])
        boxes.append((p.name, q[:, 0].max() - q[:, 0].min() + 2 * pad, q[:, 1].max() - q[:, 1].min() + 2 * pad))
    boxes.sort(key=lambda b: -b[2])
    def pack(size):
        cells, x, y, row = {}, 0.0, 0.0, 0.0
        for n, w, h in boxes:
            if w > size:
                return None
            if x + w > size:
                x, y, row = 0.0, y + row, 0.0
            if y + h > size:
                return None
            cells[n] = (x, y, w, h); x += w; row = max(row, h)
        return cells
    lo, hi = 10.0, 2000.0
    for _ in range(40):
        mid = 0.5 * (lo + hi)
        if pack(mid) is None:
            lo = mid
        else:
            hi = mid
    cells = pack(hi)
    return {n: ((x + pad) / hi, (y + pad) / hi, (w - 2 * pad) / hi, (h - 2 * pad) / hi) for n, (x, y, w, h) in cells.items()}, hi


def panel_box(p):
    q = np.concatenate([p.edges[e] for e in p.order])
    return q[:, 0].min(), q[:, 1].min(), q[:, 0].max() - q[:, 0].min(), q[:, 1].max() - q[:, 1].min()


# ================================================================== main
def main():
    argv = sys.argv[sys.argv.index("--") + 1:]
    flags = [a for a in argv if a.startswith("--")]
    pos = []
    opt = {}
    i = 0
    while i < len(argv):
        if argv[i] in ("--over", "--frames", "--variant"):
            opt[argv[i]] = argv[i + 1]; i += 2; continue
        if not argv[i].startswith("--"):
            pos.append(argv[i])
        i += 1
    pat = json.load(open(pos[0]))
    for sk in [x for x in os.environ.get("SEW_SKIP", "").split(",") if x]:      # (SEW_SKIP=<panel>,...: drafted without them - to find which panel upsets a drape)
        pat["panels"] = [p for p in pat["panels"] if p["name"] != sk]
        gone = {sk} | {p["mirror"] for p in json.load(open(pos[0]))["panels"] if p["name"] == sk and p.get("mirror")}
        pat["seams"] = [s_ for s_ in pat["seams"] if s_[0].split(".")[0] not in gone and s_[1].split(".")[0] not in gone]
    # VARIANTS ("variants": {"<name>": {"vars": {"<var>": "<expression>"}, <any other key of the pattern>: ...}}, --variant <name>):
    # the same pattern cut another way - a long sleeve, a shorter hem. The garment is then <pattern>_<variant>.
    if opt.get("--variant"):
        var = pat["variants"][opt["--variant"]]
        vv = dict(var.get("vars", {}))
        pat["vars"] = [[k, vv.pop(k, v)] for k, v in pat.get("vars", [])] + [[k, v] for k, v in vv.items()]
        pat.update({k: v for k, v in var.items() if k != "vars"})
        pat["name"] = pat["name"] + "_" + opt["--variant"]
    name = pat["name"]
    import prints
    refp, refns = draft(pat, REF)
    cells, tile_cm = layout(refp)
    if "--lint" in flags:
        log(f"pattern {name} at the reference body: tile {tile_cm:.0f} cm wide ({1024 / tile_cm:.1f} texels a cm)")
        w = lint(dict(pat, seams=refns["_seams"]), {p.name: p for p in refp})
        for fem in (1.0,):                         # (and as a woman of the same size: the points and seams only she gets)
            rp, rn = draft(pat, dict(REF, female=fem, chest=REF["chest"] + 6.0, underbust=REF["underbust"] - 10.0, waist=REF["waist"] - 8.0))
            log("  as a woman:")
            w = max(w, lint(dict(pat, seams=rn["_seams"]), {p.name: p for p in rp}))
        sys.exit(0 if w < 1.06 else 2)
    raw, out = pos[1].rstrip("/\\"), os.path.abspath(pos[2])
    who = os.path.basename(raw)
    os.makedirs(out, exist_ok=True)
    fab = pat.get("fabric", {})
    res = float(fab.get("res", 1.5))

    # ---- the tile (the same for every body)
    # PRINTS ("prints": {"<name>": {a print, optionally its own "kind"}}): the same garment in other cloth - each a tile
    # <garment>.<print>_c.png / _n.png for the same mesh; "print" alone: <garment>_c.png. A tile is drawn once (the
    # pattern file's and prints.py's time decide).
    newest = max(os.path.getmtime(pos[0]), os.path.getmtime(prints.__file__), os.path.getmtime(__file__))
    for pn, pr in ([("", pat["print"])] if "print" in pat else []) + list(pat.get("prints", {}).items()):
        tp = os.path.join(out, name + ("." + pn if pn else ""))
        if os.path.exists(tp + "_c.png") and os.path.getmtime(tp + "_c.png") > newest and not os.environ.get("SEW_TILES"):
            continue
        c, n = prints.make_tile(dict(pat, print=pr, kind=pr.get("as", pat.get("kind", "own"))), refp, refns, cells, tile_cm)
        png_write(tp + "_c.png", c)
        png_write(tp + "_n.png", n)
    first_tile = os.path.join(out, name + ("" if "print" in pat else "." + next(iter(pat["prints"]))) + "_c.png")
    if "--tiles-only" in flags:
        sys.exit(0)

    # ---- the body
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    bpy.ops.import_scene.fbx(filepath=f"{raw}/fbx/build/{who}/{who}/Body/SKM_{who}_BodyMesh.fbx", use_anim=False)
    arm_o = next(o for o in bpy.data.objects if o.type == "ARMATURE")
    fbx0 = next(o for o in bpy.data.objects if o.type == "MESH" and "LOD0" in o.name)
    J = {b.name: tuple(arm_o.matrix_world @ b.head_local) for b in arm_o.data.bones}
    def below(n):
        out = [n]
        for c_ in arm_o.data.bones[n].children:
            out += below(c_.name)
        return out
    ARMS = {s_: set(below(f"upperarm_{s_}")) for s_ in ("l", "r")}
    d = mh_body.dump(raw, 0)
    Mx, worst = mh_body.align(d, fbx0)
    assert worst < 0.01, f"the DNA's body does not lie on the FBX's ({worst:.4f} m)"
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o)
    body = mh_body.build("body", d, Mx, groups=False)
    # the head and the neck (the body's mesh ends at the neck's base): a collar lies on them - the face file's coarsest level
    bpy.ops.import_scene.fbx(filepath=f"{raw}/fbx/build/{who}/{who}/Face/SKM_{who}_FaceMesh.fbx", use_anim=False)
    hv, ht = [], []
    hm = [o for o in bpy.data.objects if o.type == "MESH" and o is not body]
    lodn = max(int(o.name.rsplit("_LOD", 1)[1][:1]) if "_LOD" in o.name else 0 for o in hm)
    for o in hm:
        if (int(o.name.rsplit("_LOD", 1)[1][:1]) if "_LOD" in o.name else 0) == lodn:
            b0 = len(hv)
            hv += [o.matrix_world @ v.co for v in o.data.vertices]
            for p_ in o.data.polygons:
                if p_.material_index == 0:
                    vs = [b0 + i for i in p_.vertices]
                    ht += [[vs[0], vs[k], vs[k + 1]] for k in range(1, len(vs) - 1)]
    for o in [o for o in bpy.data.objects if o is not body]:
        bpy.data.objects.remove(o)
    hme = bpy.data.meshes.new("head"); hme.from_pydata([tuple(v) for v in hv], [], ht); hme.update()
    head = bpy.data.objects.new("head", hme); scene.collection.objects.link(head)
    BP = d["P"] @ Mx.T
    nj = len(d["joints"])
    armj = np.array([any(w in jn for w in ARM_WORDS) for jn in d["joints"]])
    BW = np.zeros((len(BP), nj), np.float32)
    for v, ws in enumerate(d["W"]):
        for j, w in ws:
            BW[v, j] = w
    is_arm = BW[:, armj].sum(1) > 0.5
    # ARMS DOWN. The body is made with its arms 35 degrees out; a shirt draped on that is lifted by the arms (the hem 8 cm up,
    # the neck slack). The body is posed with the arms hanging (`arm_deg` from the vertical: its own skin weights, a turn
    # about each shoulder), the garment draped on that, and at the end taken back to the made pose with ITS weights - so in
    # the game it hangs as draped when the arms hang, and follows them up.
    POSE = {}
    for s_ in ("l", "r"):
        a, b = np.array(J[f"upperarm_{s_}"]), np.array(J[f"lowerarm_{s_}"])
        now = math.atan2(abs(b[0] - a[0]), a[2] - b[2])
        ang = max(now - math.radians(float(pat.get("arm_deg", 90.0))), 0.0) * (-1.0 if s_ == "l" else 1.0)
        ca, sa = math.cos(ang), math.sin(ang)
        POSE[s_] = (a, np.array([[ca, 0.0, -sa], [0.0, 1.0, 0.0], [sa, 0.0, ca]]))
    def arm_w(names, W):
        return {s_: W[:, [i for i, n_ in enumerate(names) if n_ in ARMS[s_]]].sum(1) for s_ in ("l", "r")}
    def pose(P, w, back=False):
        """Linear blend of the turn about each shoulder (w: {side: weight per point}); back: the made pose again."""
        P = P.copy()
        for s_ in ("l", "r"):
            c_, R = POSE[s_]
            ws = np.clip(w[s_], 0.0, 1.0)[:, None, None]
            Mm = (1.0 - ws) * np.eye(3) + ws * R
            t = ws[:, :, 0] * (c_ - R @ c_)
            m = ws[:, 0, 0] > 1e-6
            if back:
                P[m] = np.einsum("nij,nj->ni", np.linalg.inv(Mm[m]), P[m] - t[m])
            else:
                P[m] = np.einsum("nij,nj->ni", Mm[m], P[m]) + t[m]
        return P
    aw_ = arm_w(d["joints"], BW)
    M = measure(BP, is_arm, J, np.array([tuple(v.co) for v in head.data.vertices]), aw_["l"] + aw_["r"])
    BP = pose(BP, aw_)
    body.data.vertices.foreach_set("co", BP.ravel()); body.data.update()
    for s_ in ("l", "r"):
        c_, R = POSE[s_]
        for n_ in ARMS[s_]:
            J[n_] = tuple(R @ (np.array(J[n_]) - c_) + c_)
    # ---- what the cloth collides with: the body, the garments under this one
    bm = bmesh.new(); bm.from_mesh(body.data); bmesh.ops.triangulate(bm, faces=bm.faces[:])
    bverts = [v.co.copy() for v in bm.verts]
    btris = [[v.index for v in f.verts] for f in bm.faces]
    bm.free()
    tree_all = BVHTree.FromPolygons(bverts, btris)
    tree_torso = BVHTree.FromPolygons(bverts, [t for t in btris if not (is_arm[t[0]] and is_arm[t[1]] and is_arm[t[2]])])
    torso_tris = [t for t in btris if not (is_arm[t[0]] or is_arm[t[1]] or is_arm[t[2]])]
    tree_torso_w = BVHTree.FromPolygons(bverts, torso_tris)
    over = []
    for path in [p for p in opt.get("--over", "").split(",") if p]:
        if path.startswith("kit:"):               # ("kit:<word>": the build's own garment whose material names have that word - the
            got = []                               #  trousers a made shirt hangs over)
            for fp in sorted(__import__("glob").glob(f"{raw}/fbx/build/{who}/{who}/Clothing/**/*.fbx", recursive=True)):
                before = set(bpy.data.objects)
                bpy.ops.import_scene.fbx(filepath=fp, use_anim=False)
                new = [o for o in bpy.data.objects if o not in before]
                ms = [o for o in new if o.type == "MESH"]
                hit = [o for o in ms if any(path[4:].lower() in (s_.material.name.lower() if s_.material else "") for s_ in o.material_slots)]
                lod_ = lambda o: int(o.name.rsplit("_LOD", 1)[1][:1]) if "_LOD" in o.name else 0
                keep_ = [o for o in hit if lod_(o) == min(lod_(x) for x in hit)][:1]
                for o in keep_:
                    mw_ = o.matrix_world.copy(); o.parent = None; o.matrix_world = mw_
                    for m_ in list(o.modifiers):
                        o.modifiers.remove(m_)
                    o.data.transform(mw_); o.matrix_world.identity()
                    # (only the sections worn: not the ones the build hides - other body types' of a parametric garment)
                    bm_ = bmesh.new(); bm_.from_mesh(o.data)
                    bad = [f for f in bm_.faces if f.material_index < len(o.material_slots) and o.material_slots[f.material_index].material
                           and __import__("re").match(r"bodytype[0-9]|m_hide", o.material_slots[f.material_index].material.name.lower())]
                    bmesh.ops.delete(bm_, geom=bad, context="FACES"); bm_.to_mesh(o.data); bm_.free()
                    got.append(o)
                for o in new:
                    if o not in keep_:
                        bpy.data.objects.remove(o)
            assert got, f"--over {path}: no garment of the build has that word in a material name"
            dst_objects = got
        else:
            with bpy.data.libraries.load(path) as (src, dst):
                dst.objects = [n_ for n_ in src.objects if n_.endswith("_LOD1")]
            dst_objects = dst.objects
            for o in dst_objects:
                scene.collection.objects.link(o)
        for o in dst_objects:
            over.append(o)
            gw = np.zeros((len(o.data.vertices), len(o.vertex_groups)), np.float32)
            for v in o.data.vertices:
                for g_ in v.groups:
                    gw[v.index, g_.group] = g_.weight
            co = pose(np.array([tuple(v.co) for v in o.data.vertices]), arm_w([g_.name for g_ in o.vertex_groups], gw))
            o.data.vertices.foreach_set("co", co.ravel()); o.data.update()
    ov_verts, ov_tris = list(bverts), [t for t in btris if not (is_arm[t[0]] and is_arm[t[1]] and is_arm[t[2]])]
    nb0 = len(ov_verts)
    ov_verts += [v.co.copy() for v in head.data.vertices]
    ov_tris += [[nb0 + i for i in p_.vertices] for p_ in head.data.polygons]
    tree_body_torso = tree_torso
    tree_torso = BVHTree.FromPolygons(ov_verts, ov_tris)      # (the outline the panels are laid round: torso, legs, neck and head)
    nhead = len(ov_verts)
    for o in over:
        b0 = len(ov_verts)
        ov_verts += [o.matrix_world @ v.co for v in o.data.vertices]
        for p in o.data.polygons:
            vs = [b0 + i for i in p.vertices]
            ov_tris += [[vs[0], vs[k], vs[k + 1]] for k in range(1, len(vs) - 1)]
    tree_over = BVHTree.FromPolygons(ov_verts, ov_tris) if over else tree_torso
    tree_over_only = None
    if over:
        tree_over_only = BVHTree.FromPolygons(ov_verts, [t for t in ov_tris if t[0] >= nhead])

    game = json.load(open(f"{raw}/game.json")) if os.path.exists(f"{raw}/game.json") else {}
    M["female"] = 1.0 if game.get("sex") == "f" else 0.0
    measure_neck(M, tree_torso, J)
    log(f"{who}: " + ", ".join(f"{k} {v:.1f}" for k, v in M.items()))
    panels, ns = draft(pat, M)
    pat = dict(pat, seams=ns["_seams"])
    byname = {p.name: p for p in panels}
    lint(pat, byname)
    V2, VP, tris, chains = mesh_panels(pat, panels, res)
    nv = len(V2)
    log(f"mesh: {len(panels)} panels, {nv} vertices, {len(tris)} triangles at {res} cm")

    # ---- frames
    cy = 0.5 * (BP[~is_arm][:, 1].min() + BP[~is_arm][:, 1].max())
    frames = {"torso": Frame((0.0, cy, 0.0), (0, 0, 1), (0, -1, 0))}
    for s in ("l", "r"):
        a, b = np.array(J[f"upperarm_{s}"]), np.array(J[f"lowerarm_{s}"])
        frames[f"arm_{s}"] = Frame(a, a - b, (0, 0, 1))

    # ---- place: every panel WITHOUT stretching it (the cloth's rest shape is the flat pattern: a panel laid stretched or
    # squeezed springs back in one step, through the body) and clear of the body:
    #   "plane": "front" | "back"   a plane before / behind the body, bent back a little at its sides ("bend" cm)
    #   "wrap": "torso" | "arm_l"   a round cylinder about the trunk or an arm, wide enough to clear it; "fold": [x0, x1] - the
    #                               pattern's x outside that range turns in toward the axis (a crotch's extensions)
    #   "flat": [x, y, z]           lying level at that place (cm), the pattern's own origin there (a collar: a ring round the neck)
    #   a panel pinned as a whole ("pin": true: a waistband) hugs the body's outline instead - it never moves
    P3 = np.zeros((nv, 3))
    pin = np.zeros(nv, np.float32)
    ENV = np.array([tuple(v) for v in ov_verts])
    ENV = ENV[np.concatenate([~is_arm, np.ones(len(ENV) - len(bverts), bool)])]
    def chain(ref):
        p, e = ref.split(".")
        return chains[(p, e)]
    ev = lambda x: float(eval(str(x), {"__builtins__": {}}, ns))
    for pi, p in enumerate(panels):
        pl = p.place
        idx = np.where(VP == pi)[0]
        x0, y0, z0 = pl.get("x0", 0.0), pl.get("y0", 0.0), pl.get("z0", 0.0)
        margin = float(pl.get("margin", 3.0)) / 100.0
        p.frame = frames["torso"]
        p.up = False
        if p.on:                                   # (a patch: laid on its host panel at the end - until then out of the way)
            for v in idx:
                P3[v] = (2.0 + 0.3 * pi + V2[v, 0] / 100.0, 3.0, V2[v, 1] / 100.0)
            continue
        if "flat" in pl:
            c = [ev(v) / 100.0 for v in pl["flat"]]
            sx_ = -1.0 if p.mirror else 1.0
            for v in idx:
                P3[v] = (c[0] + V2[v, 0] / 100.0, c[1] - V2[v, 1] / 100.0, c[2])
            p.up = True
        elif "plane" in pl:
            front = pl["plane"] == "front"
            zz = (V2[idx, 1] - y0 + z0) / 100.0
            xm = float(np.abs(V2[idx, 0] - x0).max()) / 100.0
            m = (ENV[:, 2] > zz.min() - 0.02) & (ENV[:, 2] < zz.max() + 0.02) & (np.abs(ENV[:, 0]) < xm + 0.02)
            D = float((cy - ENV[m][:, 1]).max() if front else (ENV[m][:, 1] - cy).max()) + margin
            a = float(pl.get("bend", 0.0)) / 100.0 / max(xm, 1e-3) ** 2
            xs = np.linspace(0.0, xm * 1.2, 200)
            arc = np.concatenate([[0.0], np.cumsum(np.hypot(np.diff(xs), np.diff(a * xs * xs)))])
            for v, z in zip(idx, zz):
                s_ = (V2[v, 0] - x0) / 100.0
                xw = math.copysign(float(np.interp(abs(s_), arc, xs)), s_)
                d_ = D - a * xw * xw
                P3[v] = (xw, cy - d_, z) if front else (-xw, cy + d_, z)
        elif p.j.get("pin"):                      # (pinned: round the body's outline, a margin off)
            fr = frames[pl.get("wrap", "torso")]
            circ = compile(str(pl.get("circ", "chest")), "circ", "eval")
            hh = (V2[idx, 1] - y0 + z0) / 100.0
            tree = tree_over if pl.get("env", "over") == "over" else tree_body_torso
            tab = outline_table(fr, tree, float(hh.min()), float(hh.max()), False, 0.8)
            centre = math.radians(pl.get("centre", 0.0))
            for v, h in zip(idx, hh):
                ns["y"] = float(V2[v, 1])
                Rn = float(eval(circ, {"__builtins__": {}}, ns)) / (2.0 * math.pi) / 100.0
                phi = centre + (V2[v, 0] - x0) / 100.0 / Rn
                P3[v] = fr.O + fr.u * h + fr.dir(phi) * (table_at(tab, h, phi) + margin)
            pin[idx] = 1.0
        else:
            fr = frames[pl.get("wrap", "torso")]
            limb = pl.get("wrap", "torso") != "torso"
            centre = math.radians(pl.get("centre", 0.0))
            hh = (V2[idx, 1] - y0 + z0) / 100.0
            tree = tree_all if limb else (tree_over if pl.get("env", "over") == "over" else tree_body_torso)
            tab = outline_table(fr, tree, float(hh.min()), float(hh.max()), limb, 0.25 if limb else 0.8)
            rows = (tab[0] >= hh.min() - 0.005) & (tab[0] <= hh.max() + 0.005)
            renv = tab[2][rows]
            if limb:                               # (an arm: its own thickness, not the trunk the rays meet near the shoulder)
                renv = np.minimum(renv, 0.06)
            Rn = ev(pl.get("circ", "chest")) / (2.0 * math.pi) / 100.0
            Rp = max(Rn, float(renv.max()) + margin)
            fold = [ev(a_) for a_ in pl["fold"]] if "fold" in pl else None
            side = 1.0 if math.sin(centre) >= 0 else -1.0
            for v, h in zip(idx, hh):
                x = float(V2[v, 0])
                inw = 0.0
                if fold is not None and not (fold[0] <= x <= fold[1]):
                    xc = min(max(x, fold[0]), fold[1])
                    inw = abs(x - xc) / 100.0; x = xc
                phi = centre + (x - x0) / 100.0 / Rp
                r = Rp - inw
                if inw > 0.0:                    # (not into the body: but never two vertices in one place - a spring of no length
                    r = max(r, table_at(tab, h, phi) + 0.015 - 0.3 * inw)      #  stops the simulation)
                P3[v] = fr.O + fr.u * h + fr.dir(phi) * r + (fr.S * side * 0.004 if inw > 0.0 else 0.0)
            p.frame = fr
            if os.environ.get("SEW_DEBUG"):
                log(f"  {p.name}: on a cylinder of {Rp * 100:.1f} cm (the pattern's own {Rn * 100:.1f}, the body's widest {renv.max() * 100:.1f})")
    placed = np.ones(nv, bool)
    # seams -> pairs (the direction: the one that lies closer in space, or forced "s" same / "r" reversed)
    def pair_up(s, final):
        a, b = chain(s[0]), chain(s[1])
        f = s[2] if len(s) > 2 else ""
        if "r" in f:
            b = b[::-1]
        elif "s" not in f:
            d0 = np.linalg.norm(P3[a] - P3[b], axis=1).sum(); d1 = np.linalg.norm(P3[a] - P3[b[::-1]], axis=1).sum()
            if d1 < d0:
                b = b[::-1]
        return list(zip(a, b))
    seam_of, sew_pairs = [], []
    for s in pat["seams"]:
        pr = pair_up(s, True)
        seam_of += [f"{s[0]} - {s[1]}" for a, b in pr if a != b]
        sew_pairs += [(int(a), int(b)) for a, b in pr if a != b]
    # outward faces: a panel whose triangles look at the axis is turned over
    for pi, p in enumerate(panels):
        ti = np.where(VP[tris[:, 0]] == pi)[0]
        a, b, c = P3[tris[ti, 0]], P3[tris[ti, 1]], P3[tris[ti, 2]]
        nrm = np.cross(b - a, c - a)
        cen = (a + b + c) / 3.0
        rad = cen - p.frame.O; rad = rad - np.outer(rad @ p.frame.u, p.frame.u)
        if p.up:
            rad = np.tile([0.0, 0.0, 1.0], (len(cen), 1))
        if (np.einsum("ij,ij->i", nrm, rad) < 0).mean() > 0.5:
            tris[ti] = tris[ti][:, [0, 2, 1]]
    gaps0 = np.array([np.linalg.norm(P3[a] - P3[b]) for a, b in sew_pairs]) if sew_pairs else np.zeros(1)
    log(f"placed: seams to close {len(sew_pairs)} pairs, mean {gaps0.mean() * 100:.1f} cm, max {gaps0.max() * 100:.1f} cm; pinned {int(pin.sum())}")

    # ---- ANCHORS: the outline points a garment hangs from ("anchor": "top" - on the shoulder's ridge at that distance from the
    # centre line; "back" / "front" - on the body's back / front at that height). They are led from where the panel was laid to
    # that place while the seams close and stay there: the garment cannot slide off a shoulder or through the body, whatever
    # the cloth collisions miss.
    target = P3.copy()
    n_anchor = 0
    for pi, p in enumerate(panels):
        idx = np.where(VP == pi)[0]
        sgn = -1.0 if p.place.get("plane") == "back" else 1.0
        for e in p.order:
            kind = p.flags[e].get("anchor")
            if not kind:
                continue
            v0 = chains[(p.name, e)][0]
            near = idx[np.linalg.norm(V2[idx] - V2[v0], axis=1) < float(p.flags[e].get("anchor_cm", 1.6))]
            for v in near:
                xw, z = sgn * V2[v, 0] / 100.0, V2[v, 1] / 100.0
                hit = None
                if kind == "limb":                 # (a sleeve's hem: on the arm, the sleeve as far up as it will sit - "anchor_up" cm)
                    fr = p.frame
                    rel = P3[v] - fr.O
                    h_ = float(rel @ fr.u) + float(p.flags[e].get("anchor_up", 5.0)) / 100.0
                    rad = rel - fr.u * float(rel @ fr.u); rad /= max(np.linalg.norm(rad), 1e-6)
                    c_ = fr.O + fr.u * h_
                    hh_ = tree_all.ray_cast(Vector(c_), Vector(rad), 0.12)
                    hit = c_ + rad * ((hh_[3] if hh_[0] is not None else 0.05) + 0.012)
                elif kind == "top":
                    best = None
                    for y in np.arange(-0.14, 0.16, 0.004):
                        h_ = tree_torso.ray_cast(Vector((xw, y, J["head"][2] - 0.07)), Vector((0.0, 0.0, -1.0)), 0.5)
                        if h_[0] is not None and (best is None or h_[0].z > best.z):
                            best = h_[0]
                    hit = None if best is None else np.array(best) + np.array([0.0, 0.0, 0.006])
                else:
                    d_ = 1.0 if kind == "back" else -1.0
                    h_ = tree_torso.ray_cast(Vector((xw, cy + d_ * 0.6, z)), Vector((0.0, -d_, 0.0)), 0.6)
                    hit = None if h_[0] is None else np.array(h_[0]) + np.array([0.0, d_ * 0.006, 0.0])
                if hit is not None:
                    target[v] = hit; pin[v] = 1.0; n_anchor += 1
    # ---- sew and drape. The cloth's rest shape is the panels as they were laid (flat, or round a cylinder: laid without
    # stretch, so the pattern's own lengths).
    body.modifiers.new("col", "COLLISION")
    body.collision.thickness_outer = float(fab.get("skin_mm", 4.0)) / 1000.0
    body.collision.thickness_inner = 0.03
    body.collision.cloth_friction = float(fab.get("friction", 6.0))
    body.collision.damping = 0.5
    head.modifiers.new("col", "COLLISION")
    head.collision.thickness_outer = 0.004; head.collision.thickness_inner = 0.02; head.collision.cloth_friction = 6.0
    # (the garments under this one collide with it unless the pattern says "collide_over": false - a shirt's hem catches on
    #  a gathered waistband and bunches there; it is draped as on the body and set outside the shorts afterwards, below)
    for o in over if pat.get("collide_over", True) else []:
        o.modifiers.new("col", "COLLISION")
        o.collision.thickness_outer = 0.003; o.collision.thickness_inner = 0.004; o.collision.cloth_friction = 6.0
    laid = np.array([bool(p.j.get("lay")) or bool(p.on) for p in panels])
    vm = ~laid[VP]
    vi = np.where(vm)[0]
    remap = -np.ones(nv, int); remap[vi] = np.arange(len(vi))
    st_ = [t for t in tris if vm[t[0]] and vm[t[1]] and vm[t[2]]]
    # (a seam between two pinned vertices - a waistband's own closing seam - is no spring: neither end moves; the weld closes it)
    sp = [(a, b) for a, b in sew_pairs if vm[a] and vm[b] and not (pin[a] > 0 and pin[b] > 0)]
    me = bpy.data.meshes.new("cloth")
    me.from_pydata([tuple(P3[v]) for v in vi], [(int(remap[a]), int(remap[b])) for a, b in sp], [tuple(int(remap[i]) for i in t) for t in st_])
    me.update()
    ob = bpy.data.objects.new("cloth", me)
    scene.collection.objects.link(ob)
    nsew = int(fab.get("sew_frames", 60))
    ndrape = int(opt.get("--frames", fab.get("frames", 60)))
    nfr = nsew + ndrape
    ob.shape_key_add(name="Basis")
    anch = ob.shape_key_add(name="anchors")
    for j, v in enumerate(vi):
        anch.data[j].co = tuple(target[v])
    anch.value = 0.0
    anch.keyframe_insert("value", frame=1)
    anch.value = 1.0
    anch.keyframe_insert("value", frame=max(2, int(nsew * 0.6)))
    ob.active_shape_key_index = 0
    g = ob.vertex_groups.new(name="pin")
    for j, v in enumerate(vi):
        if pin[v] > 0:
            g.add([j], 1.0, "REPLACE")
    md = ob.modifiers.new("cloth", "CLOTH")
    cs, cc = md.settings, md.collision_settings
    cs.quality = int(fab.get("quality", 12))
    cs.mass = float(fab.get("mass", 0.3))
    cs.tension_stiffness = float(fab.get("tension", 60.0))
    cs.compression_stiffness = float(fab.get("compression", 0.25 * float(fab.get("tension", 60.0))))
    cs.shear_stiffness = float(fab.get("shear", 5.0))
    cs.bending_stiffness = float(fab.get("bending", 0.5))
    cs.tension_damping = cs.compression_damping = cs.shear_damping = 5.0
    cs.bending_damping = 0.5
    cs.air_damping = float(fab.get("air", 2.0))
    cs.use_sewing_springs = True
    if pin[vi].sum() > 0:
        cs.vertex_group_mass = "pin"
        cs.pin_stiffness = 1.0
    cc.use_collision = True
    cc.distance_min = float(fab.get("skin_mm", 4.0)) / 1000.0
    cc.collision_quality = int(fab.get("collision_quality", 6))
    cc.use_self_collision = bool(fab.get("self", False))
    cc.self_distance_min = 0.003
    cc.self_friction = 5.0
    scene.frame_start, scene.frame_end = 1, nfr + 2
    md.point_cache.frame_start, md.point_cache.frame_end = 1, nfr + 2
    # first the seams close without gravity (`sew_frames`: gently at first - a panel 20 cm from its seam must not be flung at the
    # body - and firmly at the end), then the cloth hangs for `frames`. (Gravity is keyframed: a value set on the scene between
    # frames does not reach a background run's simulation.)
    f0, f1 = float(fab.get("sew_force", 2.0)), float(fab.get("sew_force_end", 150.0))
    for fr_, val in ((1, f0), (int(nsew * 0.5), f0 * 2.0), (int(nsew * 0.8), f0 * 8.0), (nsew, f1)):
        cs.sewing_force_max = val
        cs.keyframe_insert("sewing_force_max", frame=fr_)
    scene.gravity = (0.0, 0.0, 0.0)
    scene.keyframe_insert("gravity", frame=1)
    scene.keyframe_insert("gravity", frame=nsew)
    scene.gravity = (0.0, 0.0, -9.81)
    scene.keyframe_insert("gravity", frame=nsew + 10)
    log(f"sewing: {len(sp)} seam pairs, {n_anchor} anchored vertices, {int(pin[vi].sum())} pinned in all")
    X = P3.copy()
    t_sim = time.time()
    for f in range(1, nfr + 1):
        scene.frame_set(f)
        if f % 10 == 0 or f == nfr:
            ev_ = ob.evaluated_get(bpy.context.evaluated_depsgraph_get())
            X[vi] = np.array([tuple(v.co) for v in ev_.data.vertices])
            gp = np.array([np.linalg.norm(X[a] - X[b]) for a, b in sp]) if sp else np.zeros(1)
            if f % 30 == 0 or f == nfr or os.environ.get("SEW_DEBUG"):
                log(f"  frame {f:3d}: seams open mean {gp.mean() * 1000:.1f} mm max {gp.max() * 1000:.1f} mm; lowest point {X[vi][:, 2].min():.3f} m" + ("   (gravity on)" if f > nsew else ""))
            if os.environ.get("SEW_DEBUG"):
                for tn in os.environ.get("SEW_TRACK", "").split(","):
                    if tn:
                        log(f"    {tn}: {np.round(X[chain(tn)[0]], 3).tolist()}")
    assert np.isfinite(X).all(), "the simulation blew up"
    # ---- LAID panels ("lay": true - a collar that lies flat): not simulated. Its sewn edge takes the draped seam's place, the
    # rest is laid outward from there over the draped cloth and the body, a step at a time, 5 mm off the surface.
    is_patch = np.array([bool(p.on) for p in panels])
    stage_of = np.where(laid, 99, 0)
    if (laid & ~is_patch).any():
        dm_ = stage_of[VP] < 99
        lv, lt_ = [Vector(x) for x in X[dm_]], []
        rm_ = -np.ones(nv, int); rm_[np.where(dm_)[0]] = np.arange(int(dm_.sum()))
        lt_ = [[int(rm_[i]) for i in t] for t in tris if dm_[t[0]] and dm_[t[1]] and dm_[t[2]]]
        nb_ = len(lv)
        lv += list(ov_verts[:nhead]); lt_ += [[nb_ + i for i in t] for t in ov_tris if max(t) < nhead]
        surf = BVHTree.FromPolygons(lv, lt_)
        fr = frames["torso"]
        axis = np.array([0.0, M["nk_y"] / 100.0, 0.0])
        for pi, p in enumerate(panels):
            if stage_of[pi] != 99 or p.on:
                continue
            idx = np.where(VP == pi)[0]
            partner = {}
            for a, b in sew_pairs:
                if VP[a] == pi and VP[b] != pi:
                    partner[a] = b
                elif VP[b] == pi and VP[a] != pi:
                    partner[b] = a
            ev_ = np.array(sorted(partner))
            if p.j.get("lay") == "stand":
                # A SHIRT COLLAR ("lay": "stand", "stand": cm): the pattern's y is the way from the sewn edge - first up the
                # neck (the stand: from the neckline in to 7 mm off the neck), then folded over and down outside it (the fall),
                # onto the shoulders and the chest where it is longer than the stand.
                sh = float(ev(p.j.get("stand", 3.0))) / 100.0
                nk = [np.array(J[n_]) for n_ in ("neck_01", "neck_02", "head") if n_ in J]
                def centre(z):
                    zs_ = [q_[2] for q_ in nk]
                    return np.array([float(np.interp(z, zs_, [q_[0] for q_ in nk])), float(np.interp(z, zs_, [q_[1] for q_ in nk])), z])
                def neck_r(z, d_):
                    c_ = centre(z)
                    h_ = tree_torso.ray_cast(Vector(c_), Vector(d_), 0.25)
                    return (h_[3] if h_[0] is not None else 0.06)
                def stand_at(q0, t):
                    """The stand's point t up from the seam point q0, and its outward direction."""
                    d_ = q0 - centre(q0[2]); d_[2] = 0.0
                    r0 = float(np.linalg.norm(d_)); d_ /= max(r0, 1e-6)
                    z = q0[2] + t
                    k_ = min(t / 0.012, 1.0); k_ = k_ * k_ * (3.0 - 2.0 * k_)
                    r = max((1.0 - k_) * r0 + k_ * (neck_r(z, d_) + 0.007), neck_r(z, d_) + 0.005)
                    return centre(z) + d_ * r, d_
                for v in idx:
                    dd = np.abs(V2[ev_, 0] - V2[v, 0])
                    k = ev_[int(np.argmin(dd))]
                    t = float(V2[v, 1] - V2[k, 1]) / 100.0
                    q0 = X[partner[k]].copy()
                    if t <= sh:
                        X[v] = stand_at(q0, max(t, 0.0))[0]
                    else:
                        s_ = t - sh
                        q, d_ = stand_at(q0, max(sh - 0.92 * s_, -0.0))
                        q = q + d_ * (0.006 + 0.22 * s_) + np.array([0.0, 0.0, min(sh - 0.92 * s_, 0.0)])
                        loc, nrm, _, dist = surf.find_nearest(Vector(q), 0.2)
                        if loc is not None and (Vector(q) - loc).dot(nrm) < 0.006:
                            q = np.array(loc + nrm * 0.006)
                        X[v] = q
                    if t < 1e-5:
                        X[v] = q0
                # (the fall evened out along itself - each point was set by its own; then clear of the cloth again)
                pt = np.array([t_ for t_ in tris if VP[t_[0]] == pi])
                fv = np.array([v for v in idx if V2[v, 1] / 100.0 > sh + 0.008])
                for _ in range(4):
                    acc = np.zeros((nv, 3)); cnt_ = np.zeros(nv)
                    for a_, b_ in ((0, 1), (1, 2), (2, 0)):
                        np.add.at(acc, pt[:, a_], X[pt[:, b_]]); np.add.at(acc, pt[:, b_], X[pt[:, a_]])
                        np.add.at(cnt_, pt[:, a_], 1.0); np.add.at(cnt_, pt[:, b_], 1.0)
                    X[fv] = 0.5 * X[fv] + 0.5 * acc[fv] / np.maximum(cnt_[fv], 1.0)[:, None]
                for v in fv:
                    loc, nrm, _, dist = surf.find_nearest(Vector(X[v]), 0.2)
                    if loc is not None and (Vector(X[v]) - loc).dot(nrm) < 0.006:
                        X[v] = np.array(loc + nrm * 0.006)
                # (every face of it looks away from the neck: the stand's outside, the fall's upper side)
                for ti in np.where(VP[tris[:, 0]] == pi)[0]:
                    a_, b_, c_ = X[tris[ti, 0]], X[tris[ti, 1]], X[tris[ti, 2]]
                    cen_ = (a_ + b_ + c_) / 3.0
                    d_ = cen_ - centre(cen_[2]); d_[2] = 0.0; d_ = d_ / max(np.linalg.norm(d_), 1e-6) + np.array([0.0, 0.0, 0.4])
                    if np.cross(b_ - a_, c_ - a_) @ d_ < 0.0:
                        tris[ti] = tris[ti][[0, 2, 1]]
                continue
            for v in idx:
                dd = np.linalg.norm(V2[ev_] - V2[v], axis=1)
                k = ev_[int(np.argmin(dd))]; t = float(dd.min()) / 100.0
                q = X[partner[k]].copy()
                if t > 1e-4:
                    d_ = q - axis; d_[2] = 0.0; d_ /= max(np.linalg.norm(d_), 1e-6)
                    n_ = max(1, int(math.ceil(t / 0.008)))
                    for _ in range(n_):
                        q = q + d_ * (t / n_) + np.array([0.0, 0.0, -0.3 * t / n_])
                        loc, nrm, _, dist = surf.find_nearest(Vector(q), 0.2)
                        if loc is not None:
                            q = np.array(loc + nrm * (0.005 + 0.004 * min(t / 0.02, 1.0)))
                X[v] = q
            # (smoothed over the panel's own triangles, its sewn edge held, then set off the surface again)
            pt = np.array([t for t in tris if VP[t[0]] == pi])
            fixed = np.zeros(nv, bool); fixed[ev_] = True
            for _ in range(12):
                acc = np.zeros((nv, 3)); cnt_ = np.zeros(nv)
                for a_, b_ in ((0, 1), (1, 2), (2, 0)):
                    np.add.at(acc, pt[:, a_], X[pt[:, b_]]); np.add.at(acc, pt[:, b_], X[pt[:, a_]])
                    np.add.at(cnt_, pt[:, a_], 1.0); np.add.at(cnt_, pt[:, b_], 1.0)
                mv = idx[~fixed[idx]]
                X[mv] = 0.5 * X[mv] + 0.5 * acc[mv] / np.maximum(cnt_[mv], 1.0)[:, None]
            for v in idx:
                if not fixed[v]:
                    loc, nrm, _, dist = surf.find_nearest(Vector(X[v]), 0.2)
                    if loc is not None:
                        X[v] = np.array(loc + nrm * 0.008)
    if os.environ.get("SEW_DEBUG"):               # (SEW_DEBUG=1: where every corner of every panel went)
        for p in panels:
            for e in p.order:
                v = chains[(p.name, e)][0]
                log(f"  corner {p.name}.{e}: pattern {np.round(V2[v], 1).tolist()} placed {np.round(P3[v], 3).tolist()} draped {np.round(X[v], 3).tolist()}")
        for p in panels:
            for e in p.order:
                c_ = chains[(p.name, e)]
                l2 = np.linalg.norm(np.diff(V2[c_], axis=0), axis=1).sum()
                l3 = np.linalg.norm(np.diff(X[c_], axis=0), axis=1).sum() * 100
                log(f"  edge {p.name}.{e}: pattern {l2:.1f} cm, draped along {l3:.1f}, end to end {np.linalg.norm(X[c_[0]] - X[c_[-1]]) * 100:.1f}; xyz {np.round(X[c_][::max(1, len(c_) // 8)], 2).tolist()}")
        for pi, p in enumerate(panels):          # (gauges: pairs of pattern points 30 cm apart up and down, 15 across)
            idx = np.where(VP == pi)[0]
            c2 = V2[idx].mean(0)
            def near(q):
                return idx[int(np.argmin(np.linalg.norm(V2[idx] - np.array(q), axis=1)))]
            for dx, dy in ((0, 15), (8, 0)):
                a_, b_ = near((c2[0] - dx, c2[1] - dy)), near((c2[0] + dx, c2[1] + dy))
                log(f"  gauge {p.name} {'up' if dy else 'across'}: pattern {np.linalg.norm(V2[a_] - V2[b_]):.1f} cm, draped {np.linalg.norm(X[a_] - X[b_]) * 100:.1f} ({np.round(X[a_], 2).tolist()} - {np.round(X[b_], 2).tolist()})")
        for z in (0.95, 1.0, 1.1, 1.2, 1.3, 1.4, 1.45, 1.5):      # (rings: the cloth against the body, front / left / back / right)
            def ring_of(P_):
                m = np.abs(P_[:, 2] - z) < 0.012
                Q_ = P_[m]
                if len(Q_) < 4:
                    return "-"
                return f"x {Q_[:, 0].min() * 100:.0f}..{Q_[:, 0].max() * 100:.0f} y {Q_[:, 1].min() * 100:.0f}..{Q_[:, 1].max() * 100:.0f} round {hull_len(Q_[:, :2]) * 100:.0f}"
            log(f"  ring z {z}: cloth {ring_of(X)}; body {ring_of(BP[~is_arm])}; all body {ring_of(BP)}")
        for x in ():
            col = BP[np.abs(BP[:, 0] - x) < 0.006]
            log(f"  body top at x {x:.2f}: {col[:, 2].max():.3f}" if len(col) else "")
    worst_seam = {}
    for (a, b), sn in zip(sew_pairs, seam_of):
        worst_seam[sn] = max(worst_seam.get(sn, 0.0), float(np.linalg.norm(X[a] - X[b])))
    for sn, g_ in worst_seam.items():
        if g_ > 0.01:
            k = max((i for i in range(len(sew_pairs)) if seam_of[i] == sn), key=lambda i: np.linalg.norm(X[sew_pairs[i][0]] - X[sew_pairs[i][1]]))
            a, b = sew_pairs[k]
            log(f"  SEAM NOT CLOSED: {sn}: {g_ * 100:.1f} cm open at {np.round(X[a], 3).tolist()} - {np.round(X[b], 3).tolist()} (placed {np.round(P3[a], 3).tolist()} - {np.round(P3[b], 3).tolist()})")
    assert np.isfinite(X).all(), "the simulation blew up"
    assert np.abs(X[vi] - P3[vi]).max() > 1e-6, "the simulation did not run (two vertices in one place?)"
    t_sim = time.time() - t_sim

    # ---- finish: weld the seams
    parent = list(range(nv))
    def find(a):
        while parent[a] != a:
            parent[a] = parent[parent[a]]; a = parent[a]
        return a
    for a, b in sew_pairs:
        ra, rb = find(a), find(b)
        if ra != rb:
            parent[rb] = ra
    root = np.array([find(v) for v in range(nv)])
    uniq, inv = np.unique(root, return_inverse=True)
    W3 = np.zeros((len(uniq), 3)); cnt = np.zeros(len(uniq))
    np.add.at(W3, inv, X); np.add.at(cnt, inv, 1.0)
    W3 /= cnt[:, None]
    ftri = inv[tris]
    keep = (ftri[:, 0] != ftri[:, 1]) & (ftri[:, 1] != ftri[:, 2]) & (ftri[:, 0] != ftri[:, 2])
    ftri, ptri = ftri[keep], tris[keep]
    # the uv: each panel fitted into its cell of the reference layout
    UV = np.zeros((nv, 2))
    for pi, p in enumerate(panels):
        idx = np.where(VP == pi)[0]
        bx = panel_box(p)
        cu, cv, cw, ch = cells[p.name]
        UV[idx, 0] = cu + (V2[idx, 0] - bx[0]) / bx[2] * cw
        UV[idx, 1] = 1.0 - (cv + (1.0 - (V2[idx, 1] - bx[1]) / bx[3]) * ch)
    # stretch: how far the draped cloth is from the pattern's lengths
    e2 = np.linalg.norm(V2[ptri[:, 0]] - V2[ptri[:, 1]], axis=1) / 100.0
    e3 = np.linalg.norm(W3[ftri[:, 0]] - W3[ftri[:, 1]], axis=1)
    st = e3 / np.maximum(e2, 1e-6)
    if os.environ.get("SEW_DEBUG"):
        for pi, p in enumerate(panels):
            m = VP[ptri[:, 0]] == pi
            # how the placed panel compares too (a panel laid badly starts stretched or inside the body)
            ti = np.where(VP[tris[:, 0]] == pi)[0]
            p2 = np.linalg.norm(V2[tris[ti, 0]] - V2[tris[ti, 1]], axis=1) / 100.0
            p3 = np.linalg.norm(P3[tris[ti, 0]] - P3[tris[ti, 1]], axis=1) / np.maximum(p2, 1e-6)
            inside_n = 0
            for v in np.where(VP == pi)[0][::3]:
                loc, nrm, _, dist = tree_all.find_nearest(Vector(P3[v]), 0.1)
                if loc is not None and (Vector(P3[v]) - loc).dot(nrm) < 0.0:
                    inside_n += 1
            log(f"  panel {p.name}: draped stretch median {np.median(st[m]):.2f} 98 % {np.percentile(st[m], 98):.2f}; placed stretch median {np.median(p3):.2f} 98 % {np.percentile(p3, 98):.2f}; placed inside the body: {inside_n} of {len(np.where(VP == pi)[0][::3])}")
    log(f"draped in {t_sim:.0f} s: cloth lengths against the pattern: median {np.median(st):.3f}, 2 % {np.percentile(st, 2):.2f}, 98 % {np.percentile(st, 98):.2f}")

    # nothing closer to the skin (and to the garments under it) than the gap; a little smoothing of what was moved
    gap = float(fab.get("gap_mm", 5.0)) / 1000.0
    nb_ = [[] for _ in range(len(W3))]
    for a, b, c_ in ftri:
        nb_[a] += [b, c_]; nb_[b] += [a, c_]; nb_[c_] += [a, b]
    moved_n = 0
    for it in range(3):
        for tr, gp_ in ((tree_all, gap), (tree_over_only, 0.006)):
            if tr is None:
                continue
            for v in range(len(W3)):
                loc, nrm, _, dist = tr.find_nearest(Vector(W3[v]), 0.06)
                if loc is None:
                    continue
                sd = (Vector(W3[v]) - loc).dot(nrm)
                if sd < gp_:
                    W3[v] = np.array(loc + nrm * gp_); moved_n += 1 if it == 0 else 0
    # OUTSIDE WHAT IS WORN UNDER IT: a vertex of the trunk's panels that has the under garment farther out on its line from the
    # body's axis (within 6 cm) is set 6 mm outside it - the nearest-point rule above misses a hem that hangs free of the
    # body (a shirt's over shorts: the apron lay inside it in patches).
    if tree_over_only is not None:
        trunk_v = np.zeros(len(W3), bool)
        for pi, p in enumerate(panels):
            if not p.on and p.place.get("wrap", "torso") == "torso":
                trunk_v[inv[np.where(VP == pi)[0]]] = True
        out_n = 0
        over_gap = float(fab.get("over_mm", 6.0)) / 1000.0
        for v in np.where(trunk_v)[0]:
            d_ = np.array([W3[v][0], W3[v][1] - cy, 0.0]); d_ /= max(np.linalg.norm(d_), 1e-6)
            for _ in range(3):
                h_ = tree_over_only.ray_cast(Vector(W3[v]), Vector(d_), 0.06)
                if h_[0] is None:
                    break
                W3[v] = np.array(h_[0]) + d_ * over_gap; out_n += 1
        for _ in range(2):                         # (and evened out a little where it was moved: no single vertex stands out)
            acc = np.zeros_like(W3); cnt_ = np.zeros(len(W3))
            for a_, b_ in ((0, 1), (1, 2), (2, 0)):
                np.add.at(acc, ftri[:, a_], W3[ftri[:, b_]]); np.add.at(cnt_, ftri[:, a_], 1.0)
                np.add.at(acc, ftri[:, b_], W3[ftri[:, a_]]); np.add.at(cnt_, ftri[:, b_], 1.0)
            avg = acc / np.maximum(cnt_, 1.0)[:, None]
            for v in np.where(trunk_v)[0]:
                d_ = np.array([W3[v][0], W3[v][1] - cy, 0.0]); d_ /= max(np.linalg.norm(d_), 1e-6)
                q = 0.5 * W3[v] + 0.5 * avg[v]
                if tree_over_only.ray_cast(Vector(q), Vector(d_), 0.06)[0] is None and (q - W3[v]) @ d_ > 0.0:
                    W3[v] = q
        log(f"finish: {out_n} vertices set outside the garments under it")
    log(f"finish: {moved_n} of {len(W3)} vertices pushed out to {gap * 1000:.0f} mm off the skin")
    # PATCHES ("on": [host panels], "lift": cm): a panel drawn in its host's pattern coordinates and laid on the host's draped
    # cloth, a little off it - a button placket, a pocket, a cuff, a bow. Not simulated, not sewn: it rides on the host.
    if is_patch.any():
        vn = np.zeros((len(W3), 3))
        tn = np.cross(W3[ftri[:, 1]] - W3[ftri[:, 0]], W3[ftri[:, 2]] - W3[ftri[:, 0]])
        for k in range(3):
            np.add.at(vn, ftri[:, k], tn)
        vn /= np.maximum(np.linalg.norm(vn, axis=1, keepdims=True), 1e-12)
        pidx = {p.name: i for i, p in enumerate(panels)}
        for pi, p in enumerate(panels):
            if not p.on:
                continue
            hosts = [pidx[h] for h in p.on]
            hm = np.isin(VP[ptri[:, 0]], hosts)
            ht, hf = ptri[hm], ftri[hm]
            A, B, C = V2[ht[:, 0]], V2[ht[:, 1]], V2[ht[:, 2]]
            den = (B[:, 1] - C[:, 1]) * (A[:, 0] - C[:, 0]) + (C[:, 0] - B[:, 0]) * (A[:, 1] - C[:, 1])
            den = np.where(np.abs(den) < 1e-12, 1e-12, den)
            lift = float(p.j.get("lift", 0.3)) / 100.0
            for v in np.where(VP == pi)[0]:
                x, y = V2[v]
                l0 = ((B[:, 1] - C[:, 1]) * (x - C[:, 0]) + (C[:, 0] - B[:, 0]) * (y - C[:, 1])) / den
                l1 = ((C[:, 1] - A[:, 1]) * (x - C[:, 0]) + (A[:, 0] - C[:, 0]) * (y - C[:, 1])) / den
                l2 = 1.0 - l0 - l1
                # (the triangle the point is in; outside the host: the nearest one's plane goes on)
                cen = (A + B + C) / 3.0
                score = np.minimum(np.minimum(l0, l1), l2)
                score = np.where(score >= -1e-6, 1e6, 0.0) - np.hypot(cen[:, 0] - x, cen[:, 1] - y)
                i = int(np.argmax(score))
                b_ = np.clip(np.array([l0[i], l1[i], l2[i]]), -1.5, 2.5)
                pos = b_[0] * W3[hf[i, 0]] + b_[1] * W3[hf[i, 1]] + b_[2] * W3[hf[i, 2]]
                bn = np.clip(b_, 0.0, 1.0); bn /= bn.sum()
                n_ = bn[0] * vn[hf[i, 0]] + bn[1] * vn[hf[i, 1]] + bn[2] * vn[hf[i, 2]]
                W3[inv[v]] = pos + n_ / max(np.linalg.norm(n_), 1e-9) * lift
            # (its faces look the way the host's do)
            pm = np.where(VP[ptri[:, 0]] == pi)[0]
            fn = np.cross(W3[ftri[pm, 1]] - W3[ftri[pm, 0]], W3[ftri[pm, 2]] - W3[ftri[pm, 0]])
            if (np.einsum("ij,ij->i", fn, vn[ftri[pm, 0]]) < 0).mean() > 0.5:
                ftri[pm] = ftri[pm][:, [0, 2, 1]]; ptri[pm] = ptri[pm][:, [0, 2, 1]]
    # a panel that lies ON the garment (a collar: "layer": 1) stays outside the panels under it
    top_v = np.zeros(len(W3), bool)
    for pi, p in enumerate(panels):
        if p.j.get("layer"):
            top_v[inv[np.where(VP == pi)[0]]] = True
    if top_v.any():
        seamv = np.zeros(len(W3), bool)
        lower_t = [t for t in ftri if not (top_v[t[0]] and top_v[t[1]] and top_v[t[2]])]
        for t in lower_t:
            seamv[list(t)] = True
        lt = BVHTree.FromPolygons([Vector(p) for p in W3], [[int(i) for i in t] for t in lower_t])
        for v in np.where(top_v & ~seamv)[0]:
            loc, nrm, _, dist = lt.find_nearest(Vector(W3[v]), 0.05)
            if loc is not None and (Vector(W3[v]) - loc).dot(nrm) < 0.004:
                W3[v] = np.array(loc + nrm * 0.004)

    # ---- skin weights from the body: the nearest point's (the torso's only for panels round the torso), smoothed
    bw_tri = np.array(btris)
    Wg = np.zeros((len(W3), nj), np.float32)
    limb_v = np.zeros(len(W3), bool)
    for pi, p in enumerate(panels):
        if (byname[p.on[0]] if p.on else p).place.get("wrap", "torso") != "torso":
            limb_v[inv[np.where(VP == pi)[0]]] = True
    tt = np.array(torso_tris)
    for v in range(len(W3)):
        tr, tl = (tree_all, bw_tri) if limb_v[v] else (tree_torso_w, tt)
        loc, nrm, fi, dist = tr.find_nearest(Vector(W3[v]))
        t3 = tl[fi]
        w = np.array(geometry.barycentric_transform(loc, bverts[t3[0]], bverts[t3[1]], bverts[t3[2]], Vector((1, 0, 0)), Vector((0, 1, 0)), Vector((0, 0, 1))))
        w = np.clip(w, 0.0, 1.0); w /= w.sum()
        Wg[v] = w[0] * BW[t3[0]] + w[1] * BW[t3[1]] + w[2] * BW[t3[2]]
    ea = np.concatenate([ftri[:, 0], ftri[:, 1], ftri[:, 2]]); eb = np.concatenate([ftri[:, 1], ftri[:, 2], ftri[:, 0]])
    deg = np.zeros(len(W3)); np.add.at(deg, ea, 1.0); np.add.at(deg, eb, 1.0)
    # (how free the cloth hangs: its distance to the body - close cloth keeps the body's own weights, free cloth is smoothed)
    free = np.array([min((tree_all.find_nearest(Vector(W3[v]), 0.2)[3] or 0.2) / 0.05, 1.0) for v in range(len(W3))])
    amt = np.clip(float(pat.get("weight_smooth_base", 0.25)) + free, 0.0, 1.0)[:, None] * 0.6
    for _ in range(int(pat.get("weight_smooth", 12))):
        acc = np.zeros_like(Wg)
        np.add.at(acc, ea, Wg[eb]); np.add.at(acc, eb, Wg[ea])
        Wg = (1.0 - amt) * Wg + amt * acc / np.maximum(deg, 1.0)[:, None]
    top = np.argsort(-Wg, axis=1)[:, :4]
    Wt = np.take_along_axis(Wg, top, 1); Wt /= Wt.sum(1, keepdims=True)

    # ---- back to the made pose (the arms out), by the garment's own weights
    Wfull = np.zeros((len(W3), nj), np.float32)
    np.put_along_axis(Wfull, top, Wt, 1)
    gaw = arm_w(d["joints"], Wfull)
    W3_posed = W3.copy()
    W3 = pose(W3, gaw, back=True)

    # ---- the garment's mesh: welded positions, the panels' own uv
    gme = bpy.data.meshes.new(name)
    gme.from_pydata([tuple(p) for p in W3], [], [tuple(int(i) for i in t) for t in ftri])
    gme.update()
    uvl = gme.uv_layers.new(name="UVMap")
    for li, l in enumerate(gme.loops):
        pass
    for fi, poly in enumerate(gme.polygons):
        for k, li in enumerate(poly.loop_indices):
            uvl.data[li].uv = tuple(UV[ptri[fi][k]])
    for p_ in gme.polygons:
        p_.use_smooth = True
    go = bpy.data.objects.new(name + "_full", gme)
    scene.collection.objects.link(go)
    mat = bpy.data.materials.new("made_" + name)
    gme.materials.append(mat)
    for j in sorted(set(top.flatten().tolist())):
        g = go.vertex_groups.new(name=d["joints"][j])
        vs, ks = np.where(top == j)
        for v, k in zip(vs, ks):
            if Wt[v, k] > 1e-4:
                g.add([int(v)], float(Wt[v, k]), "REPLACE")
    # hems: the free edges that fold back (their vertices carry the width in a group)
    hem = go.vertex_groups.new(name="_hem")
    for p in panels:
        for e in p.order:
            wcm = p.flags[e].get("hem")
            if wcm:
                for v in chains[(p.name, e)]:
                    hem.add([int(inv[v])], min(float(wcm) / 10.0, 1.0), "REPLACE")
    dg_ = go.vertex_groups.new(name="_dec")        # (where the levels are thinned: the simulated cloth, not a collar or a patch)
    for pi, p in enumerate(panels):
        if not laid[pi]:
            dg_.add([int(i) for i in inv[np.where(VP == pi)[0]]], 1.0, "REPLACE")
    pg = go.vertex_groups.new(name="_patch")       # (the patches: left out of the coarsest level)
    for pi, p in enumerate(panels):
        if p.on:
            pg.add([int(i) for i in inv[np.where(VP == pi)[0]]], 1.0, "REPLACE")
    bpy.context.view_layer.objects.active = go
    if os.environ.get("SEW_RAW"):                  # (SEW_RAW=1: the preview shows the cloth as simulated - no smoothing, no levels)
        raw_o = go.copy(); raw_o.data = go.data.copy(); raw_o.name = name + "_rawview"; scene.collection.objects.link(raw_o)
    if int(fab.get("smooth", 1)):
        sm = go.modifiers.new("sm", "CORRECTIVE_SMOOTH"); sm.iterations = int(fab.get("smooth", 1)); sm.factor = 0.5; sm.use_only_smooth = True
        bpy.ops.object.modifier_apply(modifier="sm")

    def make_lod(lod, max_tris, lips):
        o = go.copy(); o.data = go.data.copy(); o.name = f"{name}_LOD{lod + 1}"      # (the cook takes garment level 1 for the game's level 0, as the build's)
        scene.collection.objects.link(o)
        bpy.context.view_layer.objects.active = o
        pg_ = o.vertex_groups.get("_patch")
        if pg_ is not None and lod == 2:
            bm_ = bmesh.new(); bm_.from_mesh(o.data)
            dl_ = bm_.verts.layers.deform.active
            bmesh.ops.delete(bm_, geom=[v for v in bm_.verts if dl_ and pg_.index in v[dl_]], context="VERTS")
            bm_.to_mesh(o.data); bm_.free()
        if pg_ is not None:
            o.vertex_groups.remove(pg_)
        nt = len(o.data.polygons)
        budget = max_tris
        if lips:
            budget = int(max_tris * 0.86)
        if nt > budget:
            dm = o.modifiers.new("dec", "DECIMATE"); dm.ratio = budget / nt
            if lod == 0 and o.vertex_groups.get("_dec"):
                dm.vertex_group = "_dec"; dm.vertex_group_factor = 4.0
            dm.ratio = budget / nt; dm.delimit = {"UV"} if hasattr(dm, "delimit") else set()
            bpy.ops.object.modifier_apply(modifier="dec")
        if lips:
            fold_hems(o, float(fab.get("thick_mm", 2.5)) / 1000.0)
        for gn in ("_hem", "_dec"):
            hg = o.vertex_groups.get(gn)
            if hg:
                o.vertex_groups.remove(hg)
        return o

    caps = pat.get("lods", [5000, 1300, 380])
    lods = [make_lod(0, caps[0], True), make_lod(1, caps[1], False), make_lod(2, caps[2], False)]
    for o in lods:
        log(f"  {o.name}: {len(o.data.vertices)} vertices, {len(o.data.polygons)} triangles")
    blend = os.path.join(out, f"{name}_{who}.blend")
    bpy.data.libraries.write(blend, set(lods), fake_user=True)
    if "--preview" in flags:
        # (the look with the arms hanging: the first level posed again by its own weights, as the game will)
        o = lods[0]
        gw = np.zeros((len(o.data.vertices), len(o.vertex_groups)), np.float32)
        for v in o.data.vertices:
            for g_ in v.groups:
                gw[v.index, g_.group] = g_.weight
        gw /= np.maximum(gw.sum(1, keepdims=True), 1e-6)
        made = np.array([tuple(v.co) for v in o.data.vertices])
        o.data.vertices.foreach_set("co", pose(made, arm_w([g_.name for g_ in o.vertex_groups], gw)).ravel()); o.data.update()
        if os.environ.get("SEW_RAW"):
            o.hide_render = True; o = bpy.data.objects[name + "_rawview"]
        preview(scene, body, o, over, os.path.join(out, f"{name}_{who}.png"), first_tile)
    log(f"{name} on {who}: {time.time() - T0:.0f} s in all (simulation {t_sim:.0f} s) -> {blend}")
    with open(os.path.join(out, f"{name}_{who}.log"), "w") as f:
        f.write("\n".join(LOG) + "\n")


def attached_order(lst):
    return lst


def fold_hems(o, thick):
    """Thickness at the free edges: every boundary edge whose two vertices are a hem's gets a strip folded back under the
    cloth (the hem's width, `thick` under the surface, facing the body), its uv the cloth's own a hem's width in."""
    me = o.data
    hg = o.vertex_groups.get("_hem")
    if hg is None:
        return
    bm = bmesh.new(); bm.from_mesh(me)
    bm.verts.ensure_lookup_table()
    dl = bm.verts.layers.deform.active
    uvl = bm.loops.layers.uv.active
    width = {}
    for v in bm.verts:
        w = v[dl].get(hg.index, 0.0) if dl else 0.0
        if w > 0.0:
            width[v.index] = w * 0.10
    edges = [e for e in bm.edges if e.is_boundary and e.verts[0].index in width and e.verts[1].index in width]
    inward, uvof, cnt = {}, {}, {}
    for e in edges:
        f = e.link_faces[0]
        a, b = e.verts
        ed = (b.co - a.co).normalized()
        din = f.normal.cross(ed)
        cen = f.calc_center_median()
        if din.dot(cen - a.co) < 0:
            din = -din
        # the face's uv gradient along `din` (per metre)
        ls = list(f.loops)
        p0, p1, p2 = ls[0].vert.co, ls[1].vert.co, ls[2].vert.co
        u0, u1, u2 = ls[0][uvl].uv, ls[1][uvl].uv, ls[2][uvl].uv
        e1, e2 = p1 - p0, p2 - p0
        d11, d12, d22 = e1.dot(e1), e1.dot(e2), e2.dot(e2)
        det = d11 * d22 - d12 * d12
        if abs(det) < 1e-18:
            continue
        b1, b2 = din.dot(e1), din.dot(e2)
        s = (d22 * b1 - d12 * b2) / det; t = (d11 * b2 - d12 * b1) / det
        duv = (u1 - u0) * s + (u2 - u0) * t
        for l in f.loops:
            if l.vert in (a, b):
                k = l.vert.index
                inward[k] = inward.get(k, Vector()) + din
                uvof[k] = (l[uvl].uv.copy(), uvof.get(k, (None, Vector((0.0, 0.0))))[1] + duv)
                cnt[k] = cnt.get(k, 0) + 1
    new = {}
    old = {v.index: v for v in bm.verts}
    for k, din in inward.items():
        v = old[k]
        din = din.normalized()
        nv = bm.verts.new(v.co + din * width[k] - v.normal * thick)
        if dl:
            for g, w in v[dl].items():
                nv[dl][g] = w
        new[k] = (nv, uvof[k][0] + uvof[k][1] / cnt[k] * width[k])
    for e in edges:
        a, b = e.verts
        if a.index not in new or b.index not in new:
            continue
        f = e.link_faces[0]
        la = next(l for l in f.loops if l.vert == a)
        if la.link_loop_next.vert != b:            # (the cloth's face runs b -> a: its neighbour across the edge runs a -> b)
            a, b = b, a
        ua = next(l for l in f.loops if l.vert == a)[uvl].uv.copy(); ub = next(l for l in f.loops if l.vert == b)[uvl].uv.copy()
        e.smooth = False
        for tri, uvs in (((b, a, new[a.index][0]), (ub, ua, new[a.index][1])), ((b, new[a.index][0], new[b.index][0]), (ub, new[a.index][1], new[b.index][1]))):
            try:
                nf = bm.faces.new(tri)
            except ValueError:
                continue
            nf.smooth = True
            for l, uv in zip(nf.loops, uvs):
                l[uvl].uv = uv
    bm.to_mesh(me); bm.free()
    me.update()


def preview(scene, body, garment, over, path, tile, pzc=1.1):
    """A quick look without the game: front, back and a side (workbench, the tile as the colour)."""
    for o in list(bpy.data.objects):
        if o.name == "cloth" or o.name.endswith("_full") or (o.name.endswith("_LOD2") or o.name.endswith("_LOD3")):
            o.hide_render = True
    for m in list(body.modifiers):
        body.modifiers.remove(m)
    skin = bpy.data.materials.new("skin_prev"); skin.diffuse_color = (0.62, 0.45, 0.36, 1.0)
    body.data.materials.clear(); body.data.materials.append(skin)
    hd = bpy.data.objects.get("head")
    if hd:
        for m in list(hd.modifiers):
            hd.modifiers.remove(m)
        hd.data.materials.append(skin)
    img = bpy.data.images.load(tile)
    mat = garment.data.materials[0]
    mat.use_nodes = True
    nt = mat.node_tree
    tex = nt.nodes.new("ShaderNodeTexImage"); tex.image = img
    bsdf = next(n for n in nt.nodes if n.type == "BSDF_PRINCIPLED")
    nt.links.new(tex.outputs["Color"], bsdf.inputs["Base Color"])
    nt.nodes.active = tex
    scene.render.engine = "BLENDER_WORKBENCH"
    scene.display.shading.light = "STUDIO"
    scene.display.shading.color_type = "TEXTURE"
    scene.display.shading.show_cavity = True
    scene.display.shading.show_specular_highlight = False
    scene.view_settings.view_transform = "Standard"
    scene.render.resolution_x, scene.render.resolution_y = 560, 900
    scene.render.film_transparent = False
    cam = bpy.data.objects.new("cam", bpy.data.cameras.new("cam"))
    scene.collection.objects.link(cam); scene.camera = cam
    cam.data.type = "ORTHO"; cam.data.ortho_scale = 1.25
    shots = []
    for k, ang in enumerate((0.0, 180.0, 90.0, 35.0)):
        a = math.radians(ang)
        cam.location = (math.sin(a) * 4.0, -math.cos(a) * 4.0, float(pzc))
        cam.rotation_euler = (math.radians(90.0), 0.0, a)
        scene.render.filepath = path[:-4] + f"_{k}.png"
        bpy.ops.render.render(write_still=True)
        shots.append(scene.render.filepath)
    ims = []
    for s in shots:
        im = bpy.data.images.load(s)
        a = np.empty(im.size[0] * im.size[1] * 4, np.float32); im.pixels.foreach_get(a)
        ims.append(a.reshape(im.size[1], im.size[0], 4)[::-1]); os.remove(s)
    sheet = np.concatenate(ims, 1)
    png_write(path, (np.clip(sheet, 0, 1) * 255 + 0.5).astype(np.uint8))


if __name__ == "__main__":
    main()
