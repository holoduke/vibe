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
from mathutils.kdtree import KDTree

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
       "shoulder": 45.0, "bicep": 30.0, "uparm": 30.0, "forearm": 26.0, "z_hps": 156.0, "z_sh": 153.0, "z_armpit": 139.0, "z_chest": 134.0,
       "z_waist": 118.0, "z_belt": 104.0, "z_hip": 92.0, "z_crotch": 84.0, "z_knee": 51.0, "z_neck": 156.0, "nk_half": 7.0,
       "nk_back": 4.0, "nk_front": 9.0, "nk_y": 0.5, "nk_w": 8.0, "z_nk": 157.0, "front_extra": 9.0, "back_extra": 6.0, "female": 0.0, "underbust": 96.0}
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
    M["forearm"] = float(np.linalg.norm(np.array(J["hand_l"]) - b)) * 100.0 if "hand_l" in J else 0.86 * M["uparm"]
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


def draft(pat, M, ref=None):
    """The pattern drafted for the measurements M: [Panel] (outline polylines per edge, cm) and the namespace. ref: the
    reference draft (panels, namespace) - what is placed by the TILE's own drawing (buttons) is put where the tile has it."""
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
    # BUTTONS AS GEOMETRY ("button_geo": {"overlay": <name of a list in "overlays">, "uv_of": <the panel they are drawn on>, "on":
    # [host panels], "lift": cm, "sides": 8, "rim": cm}; round 3): every button of that list becomes a small disc - a patch
    # of its own on the hosts' draped cloth, its rim folded down, the nearest level only (farther off the tile's drawn
    # button does). Its uv is its place in the panel the buttons are DRAWN on, so the drawn button lies on the disc; and
    # as the tile is drawn for the reference body, the disc is put at the same share of that panel's box as there.
    bg = pat.get("button_geo")
    if bg and bg.get("uv_of") in panels:
        host = panels[bg["uv_of"]]
        hb = panel_box(host)
        rb, rev_ = hb, ev
        if ref is not None:
            rb = panel_box(next(p_ for p_ in ref[0] if p_.name == bg["uv_of"]))
            rev_ = lambda x, _n=ref[1]: float(eval(x, {"__builtins__": {}}, _n)) if isinstance(x, str) else float(x)
        nside = int(bg.get("sides", 8))
        for k, o in enumerate([o for o in pat.get("overlays", {}).get(bg["overlay"], []) if o.get("type") == "button"]):
            fx, fy = (rev_(o["at"][0]) - rb[0]) / rb[2], (rev_(o["at"][1]) - rb[1]) / rb[3]
            cx, cy_ = hb[0] + fx * hb[2], hb[1] + fy * hb[3]
            rx, ry = rev_(o.get("r", 0.55)) * hb[2] / rb[2] * 0.95, rev_(o.get("r", 0.55)) * hb[3] / rb[3] * 0.95
            P = Panel()
            P.name = f"button{k}"
            P.j = {"name": P.name, "on": list(bg["on"]), "lift": bg.get("lift", 0.45), "uv_of": bg["uv_of"], "seg1": True, "level0": True}
            P.edges, P.order, P.flags, P.on, P.place, P.mirror = {}, [], {}, list(bg["on"]), {}, False
            ring = [(cx + rx * math.cos(2 * math.pi * i / nside), cy_ + ry * math.sin(2 * math.pi * i / nside)) for i in range(nside)]
            for i in range(nside):
                P.edges[f"e{i}"] = np.array([ring[i], ring[(i + 1) % nside]], np.float64); P.order.append(f"e{i}"); P.flags[f"e{i}"] = {"hem": float(bg.get("rim", 0.12))}
            panels[P.name] = P; out.append(P)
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
            nseg[(p.name, e)] = max(1 if p.j.get("seg1") else 2, int(round(poly_len(p.edges[e]) / res)))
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
        k = float(p.j.get("uv_scale", 1.0))      # ("uv_scale": a panel given k times the texels a cm - a name tape's letters; 2026-12-11)
        boxes.append((p.name, (q[:, 0].max() - q[:, 0].min()) * k + 2 * pad, (q[:, 1].max() - q[:, 1].min()) * k + 2 * pad))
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
    refp_all, refns = draft(pat, REF)
    refp = [p_ for p_ in refp_all if not p_.j.get("uv_of")]      # (a panel that takes its uv from another - a button - has no cell of its own)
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
    FORE = {s_: set(below(f"lowerarm_{s_}")) for s_ in ("l", "r")}      # (the forearm and the hand: "straighten" below)
    PAR = {b.name: (b.parent.name if b.parent else None) for b in arm_o.data.bones}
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
    # THE ELBOW STRAIGHTENED FOR THE DRAPE ("straighten": degrees of bend left at the elbow; 2026-12-10, agent "left"). The
    # cast's arms are made bent ~35 degrees at the elbow: a long sleeve laid round the arm's two lines and sewn closed under
    # it was pulled across the inside of the bend by its seam and closed OVER the forearm between the elbow and the cuff.
    # With the forearm turned straight (about the elbow, in the plane of the bend, by the body's own weights) the sleeve is a
    # tube round a straight arm; at the end the garment is taken back to the made pose by ITS weights, the bend included -
    # as the game bends it.
    ELB = {}
    if pat.get("straighten") is not None:
        for s_ in ("l", "r"):
            a, b = np.array(J[f"upperarm_{s_}"]), np.array(J[f"lowerarm_{s_}"])
            if f"hand_{s_}" not in J:
                continue
            h = np.array(J[f"hand_{s_}"])
            u1, u2 = (b - a) / np.linalg.norm(b - a), (h - b) / np.linalg.norm(h - b)
            ax = np.cross(u2, u1)
            bend = math.atan2(float(np.linalg.norm(ax)), float(u1 @ u2))
            ang = bend - math.radians(float(pat["straighten"]))
            if ang <= 1e-3 or np.linalg.norm(ax) < 1e-6:
                continue
            k = ax / np.linalg.norm(ax)
            Kx = np.array([[0.0, -k[2], k[1]], [k[2], 0.0, -k[0]], [-k[1], k[0], 0.0]])
            ELB[s_] = (b, np.eye(3) + math.sin(ang) * Kx + (1.0 - math.cos(ang)) * (Kx @ Kx))
            log(f"drape: elbow {s_} straightened from {math.degrees(bend):.0f} to {float(pat['straighten']):.0f} degrees")
    ELB_ON = [True]
    def arm_w(names, W):
        out = {s_: W[:, [i for i, n_ in enumerate(names) if n_ in ARMS[s_]]].sum(1) for s_ in ("l", "r")}
        out.update({s_ + "f": W[:, [i for i, n_ in enumerate(names) if n_ in FORE[s_]]].sum(1) for s_ in ("l", "r")})
        return out
    def pose(P, w, back=False):
        """Linear blend of the turn about each shoulder (w: {side: weight per point}) and, for the forearm's weights, of
        the elbow's turn before it (ELB); back: the made pose again."""
        P = P.copy()
        for s_ in ("l", "r"):
            c_, R = POSE[s_]
            ws = np.clip(w[s_], 0.0, 1.0)[:, None, None]
            t = (c_ - R @ c_)[None, :]
            Mm = (1.0 - ws) * np.eye(3) + ws * R
            tt = ws[:, :, 0] * t
            if s_ in ELB and ELB_ON[0] and (s_ + "f") in w:
                ce, Re = ELB[s_]
                wf = np.minimum(np.clip(w[s_ + "f"], 0.0, 1.0), ws[:, 0, 0])[:, None, None]
                RRe, tRe = R @ Re, R @ (ce - Re @ ce) + (c_ - R @ c_)
                Mm = Mm + wf * (RRe - R)
                tt = tt + wf[:, :, 0] * (tRe - t)
            m = (ws[:, 0, 0] > 1e-6)
            if back:
                P[m] = np.einsum("nij,nj->ni", np.linalg.inv(Mm[m]), P[m] - tt[m])
            else:
                P[m] = np.einsum("nij,nj->ni", Mm[m], P[m]) + tt[m]
        return P
    aw_ = arm_w(d["joints"], BW)
    M = measure(BP, is_arm, J, np.array([tuple(v.co) for v in head.data.vertices]), aw_["l"] + aw_["r"])
    BP_made = BP.copy()
    BP = pose(BP, aw_)
    body.data.vertices.foreach_set("co", BP.ravel()); body.data.update()
    for s_ in ("l", "r"):
        c_, R = POSE[s_]
        if s_ in ELB:
            ce, Re = ELB[s_]
            for n_ in FORE[s_]:
                J[n_] = tuple(Re @ (np.array(J[n_]) - ce) + ce)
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
    def skin_sd(q, trees, maxd):
        """The nearest point of several surfaces together, its normal, and how far q lies outside it. (One surface at a time
        is wrong at the neck: the head's skin goes on under the body's - a point just outside the body is "inside" that
        buried rim and was set onto it, under the skin.)"""
        best = (None, None, 0.0, 1e9)
        for tr_ in trees:
            loc, nrm, _, dist = tr_.find_nearest(Vector(q), maxd)
            if loc is not None and dist < best[3]:
                best = (np.array(loc), np.array(nrm), float((Vector(q) - loc).dot(nrm)), dist)
        return best[:3]
    ov_verts, ov_tris = list(bverts), [t for t in btris if not (is_arm[t[0]] and is_arm[t[1]] and is_arm[t[2]])]
    nb0 = len(ov_verts)
    ov_verts += [v.co.copy() for v in head.data.vertices]
    ov_tris += [[nb0 + i for i in p_.vertices] for p_ in head.data.polygons]
    tree_body_torso = tree_torso
    tree_head = BVHTree.FromPolygons([v.co.copy() for v in head.data.vertices], [list(p_.vertices) for p_ in head.data.polygons])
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
    def top_at(xw):
        best = None
        for y in np.arange(-0.14, 0.16, 0.004):
            h_ = tree_torso.ray_cast(Vector((xw, y, J["head"][2] - 0.07)), Vector((0.0, 0.0, -1.0)), 0.5)
            if h_[0] is not None and (best is None or h_[0].z > best.z):
                best = h_[0]
        return None if best is None else np.array(best) + np.array([0.0, 0.0, 0.006])
    nkj = [np.array(J[n_]) for n_ in ("spine_05", "neck_01", "neck_02", "head") if n_ in J]
    def neck_centre(z):
        zs_ = [q_[2] for q_ in nkj]
        return np.array([float(np.interp(z, zs_, [q_[0] for q_ in nkj])), float(np.interp(z, zs_, [q_[1] for q_ in nkj])), z])
    RING_OFF = [float(x) / 1000.0 for x in pat.get("ring_off_mm", [6.0, 6.0, 6.0])]      # (mm off the skin: at the shoulder, the centre front, the nape)
    def ring_curve(A, front, zE, n=48):
        """A ring round the neck's base from A (a shoulder's high point) to the centre front or the nape at height zE: n + 1
        points off the skin. Rays from a point inside the neck, 4 cm over A's height, through the body's skin: their slope
        goes evenly from the one that meets A to the one that meets the centre line at zE - a cone through those points.
        (A level or tilted PLANE through the shoulder points does not do: the collar bones and the shoulder's slope lie
        nearly in it, and its cut ran 12 cm wide of the neck; level rays from the neck's axis run inside the shoulder.)"""
        cy = 0.5 * (BP[~is_arm][:, 1].min() + BP[~is_arm][:, 1].max())
        E = np.array([0.0, cy, zE])
        h_ = tree_torso.ray_cast(Vector((0.0, cy + (-0.6 if front else 0.6), E[2])), Vector((0.0, 1.0 if front else -1.0, 0.0)), 0.6)
        if h_[0] is not None:
            E[1] = h_[0].y
        apex = neck_centre(A[2] + 0.04)
        def ang(q):
            r = q - apex
            return math.atan2(r[0], -r[1]), math.atan2(-r[2], math.hypot(r[0], r[1])), float(np.linalg.norm(r))
        phi0, el0, r0 = ang(A)
        phi1, el1, r1 = ang(E)
        phi1 = 0.0 if front else math.copysign(math.pi, phi0)
        pts = []
        for u in np.linspace(0.0, 1.0, n + 1):
            phi = phi0 + (phi1 - phi0) * u
            k_ = u if front else u * u * (3.0 - 2.0 * u)      # (the front goes down evenly from the shoulder to the pit of the throat)
            el = el0 + (el1 - el0) * k_
            d_ = np.array([math.sin(phi) * math.cos(el), -math.cos(phi) * math.cos(el), -math.sin(el)])
            h_ = tree_torso.ray_cast(Vector(apex), Vector(d_), 0.4)
            pts.append(apex + d_ * (h_[3] if h_[0] is not None else r0 + (r1 - r0) * k_))
        pts = np.array(pts)
        u = np.linspace(0.0, 1.0, n + 1)[:, None]
        pts = pts + (1.0 - u) ** 3 * (A - np.array([0.0, 0.0, 0.006]) - pts[0]) + u ** 3 * (E - pts[-1])
        for _ in range(3):
            pts[1:-1] = 0.25 * pts[:-2] + 0.5 * pts[1:-1] + 0.25 * pts[2:]
        out_ = pts - apex; out_[:, 2] = 0.0; out_ /= np.maximum(np.linalg.norm(out_, axis=1, keepdims=True), 1e-9)
        k_ = (u * u * (3.0 - 2.0 * u))
        off = (RING_OFF[0] + (RING_OFF[1 if front else 2] - RING_OFF[0]) * k_)      # (off the skin: out and up)
        pts = pts + off * (0.7 * out_ + np.array([0.0, 0.0, 0.7]))
        pts[-1][0] = 0.0
        return pts
    # (for a pattern with a neck ring: `nk_w` - the neckline's half width at the shoulder seam, 1 cm outside the neck's - and
    #  `z_nk`, the height of the shoulder's high point there: the ring's own start)
    M["nk_w"] = M["nk_half"] + 1.0
    M["z_nk"] = float(top_at(M["nk_w"] / 100.0)[2]) * 100.0 - 0.6
    log(f"{who}: " + ", ".join(f"{k} {v:.1f}" for k, v in M.items()))
    panels, ns = draft(pat, M, ref=(refp_all, refns))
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
        # (a long sleeve: past the elbow the arm has another line - a sleeve laid round the upper arm's line all the way had
        #  the forearm outside it and never got round it)
        if f"hand_{s}" in J:
            frames[f"arm_{s}"].Lu = float(np.linalg.norm(a - b))
            frames[f"arm_{s}"].lower = Frame(b, b - np.array(J[f"hand_{s}"]), (0, 0, 1))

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
            # ("taper": true - a sleeve that narrows to the wrist: every row on a circle of its OWN width, a cone. On one
            #  cylinder as wide as the sleeve's top the wrist's row spans half the circle; the seam closing under the arm
            #  from that far went through the thin forearm, and the arm hung outside its sleeve)
            Rrow = None
            if limb and pl.get("taper"):
                yb = np.round(V2[idx, 1]).astype(int)
                ys_ = np.unique(yb)
                wd_ = np.array([float(V2[idx[yb == y_], 0].max() - V2[idx[yb == y_], 0].min()) for y_ in ys_]) / 100.0
                for _ in range(2):
                    wd_[1:-1] = np.maximum(wd_[1:-1], 0.5 * (wd_[:-2] + wd_[2:]))
                Rrow = lambda y_: max(float(np.interp(y_, ys_, wd_)) / (2.0 * math.pi) * 1.04, 0.042)
            for v, h in zip(idx, hh):
                x = float(V2[v, 0])
                inw = 0.0
                if Rrow is not None:               # (below the underarm line only: the cap's rows narrow to its top and belong on the wide circle)
                    Rbig = max(Rn, float(renv.max()) + margin)
                    kt_ = min(max(-(float(V2[v, 1]) - y0 + ev(pl.get("taper_from", 0.0))) / 6.0, 0.0), 1.0)
                    Rp = Rbig + kt_ * (min(Rrow(float(V2[v, 1])), Rbig) - Rbig)
                if fold is not None and not (fold[0] <= x <= fold[1]):
                    xc = min(max(x, fold[0]), fold[1])
                    inw = abs(x - xc) / 100.0; x = xc
                phi = centre + (x - x0) / 100.0 / Rp
                r = Rp - inw
                if inw > 0.0:                    # (not into the body: but never two vertices in one place - a spring of no length
                    r = max(r, table_at(tab, h, phi) + 0.015 - 0.3 * inw)      #  stops the simulation)
                if limb and hasattr(fr, "lower") and h < -fr.Lu:
                    P3[v] = fr.lower.O + fr.lower.u * (h + fr.Lu) + fr.lower.dir(phi) * r
                else:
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
            near = idx[np.linalg.norm(V2[idx] - V2[v0], axis=1) < ev(p.flags[e].get("anchor_cm", 1.6))]
            for v in near:
                xw, z = sgn * V2[v, 0] / 100.0, V2[v, 1] / 100.0
                hit = None
                if kind == "limb":                 # (a sleeve's hem: on the arm, the sleeve as far up as it will sit - "anchor_up" cm)
                    fr = p.frame
                    if hasattr(fr, "lower") and float((P3[v] - fr.O) @ fr.u) < -fr.Lu:
                        fr = fr.lower
                    rel = P3[v] - fr.O
                    h_ = float(rel @ fr.u) + ev(p.flags[e].get("anchor_up", 5.0)) / 100.0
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
    # THE NECK RING ("ring": "front" | "back" on a neckline edge; round 3). Two anchored corners left the neckline to the
    # simulation: it hung in a swag between them, the fronts pleated under it and a collar laid on it was as uneven (its
    # back edge ragged). Now the WHOLE neckline is led to a ring round the base of the neck (ring_curve) and stays there:
    # from the shoulder's high point to the centre front / the nape AT THE PATTERN'S HEIGHTS, every vertex at its pattern's
    # share of the way. The pattern draws its neck in true heights from `z_nk`, half width `nk_w`.
    # The neck's base is a saddle: no flat pattern has both the ring's length and its heights (tried: drafted to the ring's
    # LENGTH the front is pulled up into a dent under the top button and the back into a tent between the shoulder blades;
    # drafted WIDER to make up the length it hangs in a cowl; a ring only set after the drape leaves the pleats). With true
    # heights the edge is 25 - 60 % shorter than the ring and stretched along it - under the collar - and the cloth round it
    # is pulled onto the skin: "ROUND THE NECK" below evens that out.
    ring_t = {}
    for pi, p in enumerate(panels):
        sgn = -1.0 if p.place.get("plane") == "back" else 1.0
        for e in p.order:
            kind = p.flags[e].get("ring")
            if not kind:
                continue
            ch_ = [c_ for c_ in chains[(p.name, e)]]
            v2 = V2[ch_]
            arc = np.concatenate([[0.0], np.cumsum(np.linalg.norm(np.diff(v2, axis=0), axis=1))]) / 100.0
            want = float(arc[-1])
            if kind == "front":                    # (from the shoulder to the centre front; the chain may run either way)
                if abs(v2[0, 0]) < abs(v2[-1, 0]):
                    ch_ = ch_[::-1]; arc = arc[-1] - arc[::-1]
                A = top_at(sgn * V2[ch_[0], 0] / 100.0)
                c = ring_curve(A, True, V2[ch_[-1], 1] / 100.0)
            else:                                  # (the back: from one shoulder over the nape to the other)
                A0, A1 = top_at(sgn * V2[ch_[0], 0] / 100.0), top_at(sgn * V2[ch_[-1], 0] / 100.0)
                zn_ = float(V2[ch_[len(ch_) // 2], 1]) / 100.0
                c = np.concatenate([ring_curve(A0, False, zn_), ring_curve(A1, False, zn_)[::-1][1:]])
            s3 = np.concatenate([[0.0], np.cumsum(np.linalg.norm(np.diff(c, axis=0), axis=1))])
            for v, a_ in zip(ch_, arc):
                k_ = a_ / max(want, 1e-6) * s3[-1]
                ring_t[int(v)] = np.array([np.interp(k_, s3, c[:, i]) for i in range(3)])
                target[v] = ring_t[int(v)]; pin[v] = 1.0; n_anchor += 1
            log(f"  neck ring {p.name}.{e}: pattern {want * 100:.1f} cm, the ring {s3[-1] * 100:.1f} cm; from {np.round(c[0] * 100, 1).tolist()} to {np.round(c[-1] * 100, 1).tolist()}")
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
    # (SEW_CACHE=<file.npy>: the simulated cloth is kept there and taken from there the next time - for work on the finish)
    cache_ = os.environ.get("SEW_CACHE")
    if cache_ and os.path.exists(cache_) and np.load(cache_).shape == X.shape:
        X = np.load(cache_); nfr_run = 0
        log(f"the simulated cloth from {cache_}")
    else:
        nfr_run = nfr
    for f in range(1, nfr_run + 1):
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
    if cache_ and nfr_run:
        np.save(cache_, X)
    # (a seam the simulation left open - a shoulder seam 2 - 3 cm, where the ring draws the neckline out - is closed HERE, both
    #  sides to their middle, as the weld will: what is laid on the cloth after this - a collar - must be laid on the cloth as
    #  it will be; laid on the open seam, the weld then took the cloth up through the collar's fall)
    for a_, b_ in sew_pairs:
        if vm[a_] and vm[b_]:
            X[a_] = X[b_] = 0.5 * (X[a_] + X[b_])
    # ROUND THE NECK ("neck_smooth": cm, with a neck ring; round 3): the cloth within that way of the ring is evened out
    # between the ring and the cloth farther off - how far it stands off the body, not where it lies along it (whole
    # within the range, fading over its last 6 cm; anchors hold, a seam's two sides stay together) - and set off the body. Without it the cloth round the
    # ring, pulled along the ring, lies on the skin and lets go in a shelf across the chest and a bump under the nape.
    neck_v = sorted(ring_t)
    if neck_v and float(pat.get("neck_smooth", 0.0)) > 0.0:
        rs_ = float(pat["neck_smooth"]) / 100.0
        rk = KDTree(len(neck_v))
        for i_, v in enumerate(neck_v):
            rk.insert(Vector(X[v]), i_)
        rk.balance()
        wgt = np.zeros(nv)
        for v in vi:
            k_ = min(max((rs_ - rk.find(Vector(X[v]))[2]) / 0.06, 0.0), 1.0)
            wgt[v] = 0.0 if pin[v] > 0 else k_ * k_ * (3.0 - 2.0 * k_) * 1.4
        log(f"round the neck: {int((wgt > 0).sum())} vertices within {rs_ * 100:.0f} cm of the ring evened out")
        nrm_b = np.zeros((nv, 3))
        for v in np.where(wgt > 0.0)[0]:
            best = (None, 1e9)
            for tr_ in (tree_all, tree_torso):
                loc, nrm, _, dist = tr_.find_nearest(Vector(X[v]), 0.15)
                if loc is not None and dist < best[1]:
                    best = (np.array(nrm), dist)
            nrm_b[v] = best[0] if best[0] is not None else (0.0, 0.0, 0.0)
        unf_ = [int(x) for x in pat.get("neck_unfold", [12, 90])]      # (free passes: in front - where the buttons are -, at the back)
        unf_n = np.where(X[:, 1] < M["nk_y"] / 100.0, unf_[0], unf_[1])
        sa = np.array([t for t in st_]); ea_ = np.concatenate([sa[:, 0], sa[:, 1], sa[:, 2]]); eb_ = np.concatenate([sa[:, 1], sa[:, 2], sa[:, 0]])
        spa = np.array(sp) if sp else np.zeros((0, 2), int)
        for it in range(int(pat.get("neck_smooth_n", 150))):
            acc = np.zeros((nv, 3)); cn_ = np.zeros(nv)
            np.add.at(acc, ea_, X[eb_]); np.add.at(acc, eb_, X[ea_]); np.add.at(cn_, ea_, 1.0); np.add.at(cn_, eb_, 1.0)
            if len(spa):                           # (a seam's two sides are one vertex: each hears the other's neighbours)
                a2_, c2_ = acc.copy(), cn_.copy()
                np.add.at(acc, spa[:, 0], a2_[spa[:, 1]]); np.add.at(acc, spa[:, 1], a2_[spa[:, 0]])
                np.add.at(cn_, spa[:, 0], c2_[spa[:, 1]]); np.add.at(cn_, spa[:, 1], c2_[spa[:, 0]])
            avg = acc / np.maximum(cn_, 1.0)[:, None]
            # (only toward and away from the body: a vertex that also slid ALONG the cloth took the print with it - the top
            #  button was drawn 3 x as tall. The first `neck_unfold` passes move it freely: that is what takes a fold out -
            #  few in front, many at the back, where the back's short neck edge is drawn out round the neck and tents.)
            free_ = it < unf_n
            stp_ = np.where(free_[:, None], (0.5 * np.minimum(wgt, 1.0))[:, None] * (avg - X),
                            (0.6 * wgt)[:, None] * np.einsum("ij,ij->i", avg - X, nrm_b)[:, None] * nrm_b)
            X += stp_
            if it % 3 == 2 or it == int(pat.get("neck_smooth_n", 150)) - 1:
                for v in np.where(wgt > 0.0)[0]:
                    loc, nrm, sd = skin_sd(X[v], (tree_all, tree_head), 0.06)
                    if loc is not None and sd < 0.006:
                        X[v] = loc + nrm * 0.006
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
            if p.j.get("lay") == "path":
                # A STRAP ("lay": "path", "from" / "to": edges whose first points are its two ends, "lift": cm; round 3): a strip
                # from the one end over the shoulder beside the neck, round the back of the neck and down to the other end,
                # laid over the cloth of this garment, the body and what is worn under it (a bib apron's neck strap over
                # the shirt and its collar). The pattern's x is the way along it, y across it.
                lvo = [Vector(x) for x in X[dm_]] + [Vector(v_) for v_ in ov_verts]
                lto = [[int(rm_[i]) for i in t] for t in tris if dm_[t[0]] and dm_[t[1]] and dm_[t[2]]] + [[int(dm_.sum()) + i for i in t] for t in ov_tris]
                so_ = BVHTree.FromPolygons(lvo, lto)
                lift = float(p.j.get("lift", 0.4)) / 100.0
                e0, e1 = X[chain(p.j["from"])[0]].copy(), X[chain(p.j["to"])[0]].copy()
                cL, cR = (e0, e1) if e0[0] > e1[0] else (e1, e0)
                def shoulder(sg_):
                    best = None
                    for y in np.arange(-0.10, 0.12, 0.004):
                        h_ = so_.ray_cast(Vector((sg_ * (M["nk_half"] + 2.6) / 100.0, y, J["head"][2] - 0.05)), Vector((0.0, 0.0, -1.0)), 0.5)
                        if h_[0] is not None and (best is None or h_[0].z > best.z):
                            best = h_[0]
                    return np.array(best)
                SL, SR = shoulder(1.0), shoulder(-1.0)
                line = [cL + (SL - cL) * u for u in np.linspace(0.0, 1.0, 14)]
                zc_ = 0.5 * (SL[2] + SR[2])
                def ph(q):
                    c_ = neck_centre(q[2]); return math.atan2(q[0] - c_[0], -(q[1] - c_[1]))
                pL, pR = ph(SL), ph(SR)
                if pL < 0: pL += 2 * math.pi
                if pR > 0: pR -= 2 * math.pi
                for phi in list(np.linspace(pL, math.pi, 9)[1:]) + list(np.linspace(-math.pi, pR, 9)[1:-1]):
                    z = zc_ + 0.012 * (1.0 - abs(abs(phi) - math.pi) / (math.pi / 2))
                    d_ = np.array([math.sin(phi), -math.cos(phi), 0.0]); c_ = neck_centre(z)
                    h_ = so_.ray_cast(Vector(c_ + d_ * 0.25), Vector(-d_), 0.25)
                    line.append(np.array(h_[0]) if h_[0] is not None else c_ + d_ * 0.07)
                line += [SR + (cR - SR) * u for u in np.linspace(0.0, 1.0, 14)]
                line = np.array(line)
                def off(q):
                    loc, nrm, _, dist = so_.find_nearest(Vector(q), 0.3)
                    return (np.array(loc + nrm * lift), np.array(nrm)) if loc is not None else (np.array(q), np.array([0.0, -1.0, 0.0]))
                for _ in range(4):
                    line = np.array([off(q)[0] for q in line])
                    line[1:-1] = 0.25 * line[:-2] + 0.5 * line[1:-1] + 0.25 * line[2:]
                line = np.array([off(q)[0] for q in line])
                s3 = np.concatenate([[0.0], np.cumsum(np.linalg.norm(np.diff(line, axis=0), axis=1))])
                x0_, x1_ = float(V2[idx, 0].min()), float(V2[idx, 0].max())
                ym_ = 0.5 * float(V2[idx, 1].min() + V2[idx, 1].max())
                for v in idx:
                    k_ = (V2[v, 0] - x0_) / max(x1_ - x0_, 1e-6) * s3[-1]
                    c_ = np.array([np.interp(k_, s3, line[:, i]) for i in range(3)])
                    t_ = np.array([np.interp(min(k_ + 0.01, s3[-1]), s3, line[:, i]) - np.interp(max(k_ - 0.01, 0.0), s3, line[:, i]) for i in range(3)])
                    n_ = off(c_)[1]
                    w_ = np.cross(t_, n_); w_ /= max(np.linalg.norm(w_), 1e-9)
                    q = c_ + w_ * (V2[v, 1] - ym_) / 100.0
                    loc, nrm, _, dist = so_.find_nearest(Vector(q), 0.3)
                    X[v] = np.array(loc + nrm * lift) if loc is not None and (Vector(q) - loc).dot(nrm) < lift else q
                for ti in np.where(VP[tris[:, 0]] == pi)[0]:
                    a_, b_, c_ = X[tris[ti, 0]], X[tris[ti, 1]], X[tris[ti, 2]]
                    if np.cross(b_ - a_, c_ - a_) @ off((a_ + b_ + c_) / 3.0)[1] < 0.0:
                        tris[ti] = tris[ti][[0, 2, 1]]
                log(f"  strap {p.name}: {s3[-1] * 100:.1f} cm from {np.round(cL * 100, 1).tolist()} over {np.round(SL * 100, 1).tolist()} round the neck to {np.round(cR * 100, 1).tolist()}")
                continue
            if p.j.get("lay") == "stand":
                # A SHIRT COLLAR ("lay": "stand", "stand": cm; built by rule, round 3). The pattern's y is the way from the sewn
                # edge: up the neck (the STAND: from the neckline in to 7 mm off the neck), then over the fold and down outside
                # (the FALL). Round 2 set every vertex by its own nearest point of the cloth: the back edge came out ragged. Now
                # the collar is a GRID over (the way along the neckline, the way from it): a column per 4 mm of neckline - its
                # seam point, its direction away from the neck, its stand, then the fall marched down in that column's plane, off
                # the cloth and the body - then the grid is evened out ALONG the neckline, and a vertex takes its place from it.
                # The stand is full at the back and the sides and goes down to `stand_front` of it at the centre front (an
                # open collar lies down on the fronts there, its points on the chest).
                sh = float(ev(p.j.get("stand", 3.0))) / 100.0
                sfr = float(p.j.get("stand_front", 0.4))
                clr = float(p.j.get("fall_off_mm", 5.0)) / 1000.0
                centre = neck_centre
                def neck_r(z, d_):
                    c_ = centre(z)
                    h_ = tree_torso.ray_cast(Vector(c_), Vector(d_), 0.25)
                    return (h_[3] if h_[0] is not None else 0.06)
                order = ev_[np.argsort(V2[ev_, 0])]
                sx_ = V2[order, 0]
                SQ = np.array([X[partner[k]] for k in order])
                for _ in range(2):
                    SQ[1:-1] = 0.25 * SQ[:-2] + 0.5 * SQ[1:-1] + 0.25 * SQ[2:]
                xs = np.linspace(sx_[0], sx_[-1], max(8, int((sx_[-1] - sx_[0]) / 0.4)) + 1)
                Q0 = np.stack([np.interp(xs, sx_, SQ[:, i]) for i in range(3)], 1)
                D = Q0 - np.array([centre(z) for z in Q0[:, 2]]); D[:, 2] = 0.0
                for _ in range(6):
                    D[1:-1] = 0.25 * D[:-2] + 0.5 * D[1:-1] + 0.25 * D[2:]
                R0 = np.linalg.norm(D, axis=1); D /= np.maximum(R0, 1e-6)[:, None]
                xb = float(ev(p.j.get("back_half", "Lb / 2")))
                fr_ = np.clip((np.abs(xs) - xb) / max(float(np.abs(xs).max()) - xb, 1e-6), 0.0, 1.0)
                k_ = np.clip((fr_ - 0.25) / 0.75, 0.0, 1.0); k_ = k_ * k_ * (3.0 - 2.0 * k_)
                Hs = sh * (1.0 - (1.0 - sfr) * k_)
                # (the stand's TOP is an even line whatever the neckline under it does - it hangs in a swag between its anchors:
                #  the top's height is the seam's plus the stand's, evened out far along the neckline; where the seam hangs
                #  lower the stand is that much taller)
                Zt = Q0[:, 2] + Hs
                for _ in range(int(p.j.get("even_top", 6))):
                    Zt[1:-1] = 0.25 * Zt[:-2] + 0.5 * Zt[1:-1] + 0.25 * Zt[2:]
                Zt = np.maximum(Zt, Q0[:, 2] + 0.4 * Hs)
                ymax = float(V2[idx, 1].max()) / 100.0
                ys = np.arange(0.0, ymax + 0.0026, 0.0025)
                G = np.zeros((len(xs), len(ys), 3))
                for i in range(len(xs)):
                    q0, d_, r0, h = Q0[i], D[i], float(np.linalg.norm((Q0[i] - centre(Q0[i][2]))[:2])), float(Hs[i])
                    def stand_pt(t):
                        z = q0[2] + t / max(h, 1e-6) * (Zt[i] - q0[2])
                        kk = min(t / 0.012, 1.0); kk = kk * kk * (3.0 - 2.0 * kk)
                        nr = neck_r(z, d_)
                        r = max((1.0 - kk) * r0 + kk * (nr + 0.007), nr + 0.005)
                        r = min(r, r0 + 0.004)        # (never out past the neckline: a stand leans to the neck)
                        return centre(z) + d_ * max(r, nr + 0.005)
                    top = stand_pt(h)
                    # (down, a little out - and at the front ends out to the side: a collar's points lie apart on the fronts)
                    sp_k = float(np.clip((fr_[i] - 0.45) / 0.45, 0.0, 1.0)) * float(p.j.get("spread", 0.6))
                    dn = np.array([0.0, 0.0, -1.0]) + 0.28 * d_ + np.array([math.copysign(sp_k, xs[i]), 0.0, 0.0]); dn /= np.linalg.norm(dn)
                    q, s_done, last = top.copy(), 0.0, None
                    for j, t in enumerate(ys):
                        if t <= h:
                            G[i, j] = stand_pt(t); continue
                        s_ = t - h
                        while s_done < s_ - 1e-9:      # (the fall: over the fold - out by the cloth's own thickness and a little - then down)
                            st_ = min(0.0025, s_ - s_done)
                            roll = min(s_done / 0.006, 1.0)
                            dir_ = (1.0 - roll) * (d_ + np.array([0.0, 0.0, 0.3])) + roll * dn
                            dir_ /= np.linalg.norm(dir_)
                            qn = q + dir_ * st_
                            loc, nrm, _, dist = surf.find_nearest(Vector(qn), 0.2)
                            if loc is not None and (Vector(qn) - loc).dot(nrm) < clr:
                                # (on the cloth: the step goes ALONG it - down the surface - and then off it by the clearance;
                                #  set off it first and the step made whole again, a column stalled where the chest slopes forward)
                                n_ = np.array(nrm)
                                dt_ = dir_ - (dir_ @ n_) * n_
                                if np.linalg.norm(dt_) > 0.2:
                                    qn = q + dt_ / np.linalg.norm(dt_) * st_
                                loc, nrm, _, dist = surf.find_nearest(Vector(qn), 0.2)
                                if loc is not None and (Vector(qn) - loc).dot(nrm) < clr:
                                    qn = np.array(loc + nrm * clr)
                            rr = qn - centre(qn[2]); rr[2] = 0.0   # (and never in through the stand: outside it at its own height)
                            if q0[2] - 0.004 < qn[2] < top[2] + 0.004:
                                ts_ = min(max((qn[2] - q0[2]) / max(top[2] - q0[2], 1e-6), 0.0), 1.0) * h
                                sp_ = stand_pt(ts_)
                                rmin = float(np.linalg.norm((sp_ - centre(sp_[2]))[:2])) + 0.005 * roll
                                if np.linalg.norm(rr) < rmin:
                                    qn[:2] = (centre(qn[2]) + rr / max(np.linalg.norm(rr), 1e-6) * rmin)[:2]
                            q = qn; s_done += st_
                        G[i, j] = q
                # (evened out along the neckline - the seam row stays - the more the farther down the fall; then every point is
                #  moved out along its column's direction until it is clear of the cloth and the body, and THAT move is taken
                #  as an envelope: the most of the columns round it, evened out - the fall rides on the cloth's folds, it does
                #  not follow them)
                fall_m = ys[None, :] > Hs[:, None] + 0.004
                kx_ = (1.0 - 0.9 * np.clip((fr_ - 0.15) / 0.5, 0.0, 1.0))[:, None, None]
                for it in range(int(p.j.get("even", 24))):
                    k2 = np.clip((ys - 0.5 * sh) / max(sh, 1e-6), 0.15, 1.0)[None, :, None] if it >= 4 else 1.0
                    Gn = G.copy()
                    Gn[1:-1, 1:] = 0.25 * G[:-2, 1:] + 0.5 * G[1:-1, 1:] + 0.25 * G[2:, 1:]
                    G = G + k2 * kx_ * (Gn - G)   # (less toward the front ends: there the columns fan out to the points - evened, they shrink)
                for rnd in range(3):
                    Dv = np.zeros_like(G)
                    for i in range(len(xs)):
                        for j in range(1, len(ys)):
                            if fall_m[i, j]:
                                loc, nrm, _, dist = surf.find_nearest(Vector(G[i, j]), 0.2)
                                if loc is not None and (Vector(G[i, j]) - loc).dot(nrm) < clr:
                                    Dv[i, j] = np.array(loc + nrm * clr) - G[i, j]
                    if rnd < 2:                        # (the envelope: a point moves at least as far as the mean of the columns round it)
                        Ds = Dv.copy()
                        for _ in range(6):
                            Ds[1:-1] = 0.25 * Ds[:-2] + 0.5 * Ds[1:-1] + 0.25 * Ds[2:]
                        big = (np.linalg.norm(Ds, axis=2) > np.linalg.norm(Dv, axis=2))[:, :, None]
                        Dv = np.where(big, Ds * 1.3, Dv) * fall_m[:, :, None]
                    G = G + Dv
                for v in idx:
                    fi = float(np.interp(V2[v, 0], xs, np.arange(len(xs))))
                    fj = min(max(V2[v, 1] / 100.0 / 0.0025, 0.0), len(ys) - 1.0)
                    i0_, j0_ = min(int(fi), len(xs) - 2), min(int(fj), len(ys) - 2)
                    a_, b_ = fi - i0_, fj - j0_
                    X[v] = ((1 - a_) * (1 - b_) * G[i0_, j0_] + a_ * (1 - b_) * G[i0_ + 1, j0_] + (1 - a_) * b_ * G[i0_, j0_ + 1] + a_ * b_ * G[i0_ + 1, j0_ + 1])
                for k in ev_:
                    X[k] = X[partner[k]]
                # (every face of it looks away from the neck: the stand's outside, the fall's upper side)
                for ti in np.where(VP[tris[:, 0]] == pi)[0]:
                    a_, b_, c_ = X[tris[ti, 0]], X[tris[ti, 1]], X[tris[ti, 2]]
                    cen_ = (a_ + b_ + c_) / 3.0
                    d_ = cen_ - centre(cen_[2]); d_[2] = 0.0; d_ = d_ / max(np.linalg.norm(d_), 1e-6) + np.array([0.0, 0.0, 0.4])
                    if np.cross(b_ - a_, c_ - a_) @ d_ < 0.0:
                        tris[ti] = tris[ti][[0, 2, 1]]
                if os.environ.get("SEW_DEBUG"):
                    sd_ = []
                    for v in idx:
                        if V2[v, 1] / 100.0 > sh + 0.01:
                            loc, nrm, _, dist = surf.find_nearest(Vector(X[v]), 0.2)
                            sd_.append((Vector(X[v]) - loc).dot(nrm))
                    sd_ = np.array(sd_)
                    log(f"  collar fall off the surface: min {sd_.min() * 1000:.1f} mm, median {np.median(sd_) * 1000:.1f}, max {sd_.max() * 1000:.1f}; back centre column: " + " ".join(str(np.round(q_ * 100, 1).tolist()) for q_ in G[len(xs) // 2][::4]))
                    log("  fall's last row, every 4th column (x, z cm; out from the neck's axis cm): " + " ".join(f"{G[i__, -1][0] * 100:.0f},{G[i__, -1][2] * 100:.0f};{np.linalg.norm((G[i__, -1] - centre(G[i__, -1][2]))[:2]) * 100:.0f}" for i__ in range(0, len(xs), 4)))
                    ee_ = sorted([(float(V2[v, 0]), float(V2[v, 1]), X[v]) for v in idx if V2[v, 1] > float(V2[idx, 1].max()) - 1.6 and abs(V2[v, 0]) < 9.0])
                    log("  fall's edge vertices at the back (pattern x y -> x y z cm): " + " ".join(f"{a_:.1f} {b_:.1f}->{c_[0] * 100:.1f},{c_[1] * 100:.1f},{c_[2] * 100:.1f};" for a_, b_, c_ in ee_))
                    log("  stand's top row: " + " ".join(f"{Zt[i__] * 100:.0f}" for i__ in range(0, len(xs), 4)) + "; seam: " + " ".join(f"{Q0[i__][2] * 100:.0f}" for i__ in range(0, len(xs), 4)))
                    i_ = int(np.argmin(np.abs(xs - (xs[-1] - float(os.environ.get("SEW_COL", "6"))))))
                    log(f"  column 6 cm from the front end: stand {Hs[i_] * 100:.1f} cm, top {Zt[i_] * 100:.1f}, rows to {ys[-1] * 100:.1f} cm: " + " ".join(str(np.round(q_ * 100, 1).tolist()) for q_ in G[i_][::4]))
                p.col_seam = {int(v): int(partner[ev_[int(np.argmin(np.abs(V2[ev_, 0] - V2[v, 0])))]]) for v in idx}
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
    # (2026-12-09, agent cast2: a garment that is pinned whole - a bandeau, a swimsuit's band - has nothing to simulate)
    assert pin[vi].all() or np.abs(X[vi] - P3[vi]).max() > 1e-6, "the simulation did not run (two vertices in one place?)"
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
        bx = panel_box(byname[p.j["uv_of"]] if p.j.get("uv_of") else p)
        cu, cv, cw, ch = cells[p.j.get("uv_of", p.name)]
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

    def dbg_fall(tag):
        if not os.environ.get("SEW_DEBUG"):
            return
        for pi_, p_ in enumerate(panels):
            if p_.j.get("lay") == "stand":
                low = [t for t in ftri[~laid[VP[ptri[:, 0]]]]]
                tr_ = BVHTree.FromPolygons([Vector(q_) for q_ in W3], [[int(i) for i in t] for t in low])
                sd_ = []
                for v in np.where(VP == pi_)[0]:
                    if V2[v, 1] > 4.5:
                        loc, nrm, _, dist = tr_.find_nearest(Vector(W3[inv[v]]), 0.2)
                        sd_.append((Vector(W3[inv[v]]) - loc).dot(nrm))
                sd_ = np.array(sd_)
                log(f"  [{tag}] collar fall off the cloth: min {sd_.min() * 1000:.1f} mm, median {np.median(sd_) * 1000:.1f}, under it {int((sd_ < 0).sum())} of {len(sd_)}")
    dbg_fall("welded")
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
                # (the body and the head together: the body's mesh ends in a rim under the neck's skin - against the body
                #  alone a collar's vertex was "inside" that rim and set onto it; round 2's ragged collar)
                loc, nrm, sd = skin_sd(W3[v], (tr, tree_head) if tr is tree_all else (tr,), 0.06)
                if loc is None:
                    continue
                if sd < gp_:
                    W3[v] = loc + nrm * gp_; moved_n += 1 if it == 0 else 0
    # OUTSIDE WHAT IS WORN UNDER IT: a vertex of the trunk's panels that has the under garment farther out on its line from the
    # body's axis (within 6 cm) is set 6 mm outside it - the nearest-point rule above misses a hem that hangs free of the
    # body (a shirt's over shorts: the apron lay inside it in patches).
    def outside_over(W3, say=True):
        if tree_over_only is None:
            return W3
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
        if say:
            log(f"finish: {out_n} vertices set outside the garments under it")
        return W3
    W3 = outside_over(W3)
    log(f"finish: {moved_n} of {len(W3)} vertices pushed out to {gap * 1000:.0f} mm off the skin")
    dbg_fall("gap")
    # CRUMPLES ("uncrumple": false to leave them): where an edge lies shorter than 0.4 of its pattern length the cloth is folded
    # on itself (an eased seam, a sleeve's cap in its armhole); its vertices and the ones beside them are evened out until
    # none is left - a crumple unfolds at the first move of the body and reads as a triangle stretched many times.
    if pat.get("uncrumple", True):
        ea_ = np.concatenate([ftri[:, 0], ftri[:, 1], ftri[:, 2]]); eb_ = np.concatenate([ftri[:, 1], ftri[:, 2], ftri[:, 0]])
        pa_ = np.concatenate([ptri[:, 0], ptri[:, 1], ptri[:, 2]]); pb_ = np.concatenate([ptri[:, 1], ptri[:, 2], ptri[:, 0]])
        l2 = np.linalg.norm(V2[pa_] - V2[pb_], axis=1) / 100.0
        sim_e = ~laid[VP[pa_]]
        dg_n = np.zeros(len(W3)); np.add.at(dg_n, ea_, 1.0); np.add.at(dg_n, eb_, 1.0)
        laid_w = np.zeros(len(W3), bool); laid_w[inv[np.where(laid[VP])[0]]] = True
        laid_w[inv[np.where(~laid[VP])[0]]] = False      # (a welded seam's vertex is the cloth's)
        n_cr = 0
        for it in range(12):
            l3 = np.linalg.norm(W3[ea_] - W3[eb_], axis=1)
            bad_e = sim_e & (l3 < 0.4 * l2)
            if not bad_e.any():
                break
            k_ = np.zeros(len(W3)); k_[ea_[bad_e]] = 0.6; k_[eb_[bad_e]] = 0.6
            nb2 = np.zeros(len(W3)); np.maximum.at(nb2, ea_, k_[eb_]); np.maximum.at(nb2, eb_, k_[ea_])
            k_ = np.maximum(k_, 0.5 * nb2)
            k_[laid_w] = 0.0                       # (a collar, a strap, a patch stay as they were laid)
            n_cr = max(n_cr, int(bad_e.sum()) // 2)
            for _ in range(3):
                acc = np.zeros_like(W3)
                np.add.at(acc, ea_, W3[eb_]); np.add.at(acc, eb_, W3[ea_])
                W3 = W3 + k_[:, None] * (acc / np.maximum(dg_n, 1.0)[:, None] - W3)
            for v in np.where(k_ > 0.0)[0]:
                loc, nrm, sd = skin_sd(W3[v], (tree_all, tree_head), 0.06)
                if loc is not None and sd < gap:
                    W3[v] = loc + nrm * gap
        l3 = np.linalg.norm(W3[ea_] - W3[eb_], axis=1)
        log(f"finish: {n_cr} crumpled edges (under 0.4 of their length) evened out, {int((sim_e & (l3 < 0.4 * l2)).sum()) // 2} left")
    dbg_fall("uncrumple")
    # (round the underarm points - "armpits" - the cloth itself is evened out first: the sleeve's cap eased into the armhole
    #  crumples there, edges of 13 mm lie 2 mm long, and any move of the arm unfolds them - "stretched 15 x")
    for en in pat.get("armpits", []):
        pn_, e_ = en.split(".")
        if (pn_, e_) not in chains:
            continue
        c0 = W3[inv[chains[(pn_, e_)][0]]].copy()
        rr_ = float(pat.get("armpit_cm", 9.0)) / 100.0
        k_ = np.clip(1.0 - np.linalg.norm(W3 - c0, axis=1) / rr_, 0.0, 1.0); k_ = (k_ * k_ * (3.0 - 2.0 * k_))[:, None] * 0.6
        ea_ = np.concatenate([ftri[:, 0], ftri[:, 1], ftri[:, 2]]); eb_ = np.concatenate([ftri[:, 1], ftri[:, 2], ftri[:, 0]])
        dg_n = np.zeros(len(W3)); np.add.at(dg_n, ea_, 1.0); np.add.at(dg_n, eb_, 1.0)
        for it in range(int(pat.get("armpit_even", 16))):
            acc = np.zeros_like(W3)
            np.add.at(acc, ea_, W3[eb_]); np.add.at(acc, eb_, W3[ea_])
            W3 = (1.0 - k_) * W3 + k_ * acc / np.maximum(dg_n, 1.0)[:, None]
            if it % 4 == 3:
                for v in np.where(k_[:, 0] > 0.0)[0]:
                    loc, nrm, sd = skin_sd(W3[v], (tree_all, tree_head), 0.06)
                    if loc is not None and sd < gap:
                        W3[v] = loc + nrm * gap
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

    W3 = outside_over(W3, False)                   # (again: the evening-out above took a hem back in under the shorts' band)
    # ---- skin weights from the body: the nearest point's (the torso's only for panels round the torso), smoothed
    bw_tri = np.array(btris)
    Wg = np.zeros((len(W3), nj), np.float32)
    limb_v = np.zeros(len(W3), bool)
    for pi, p in enumerate(panels):
        if (byname[p.on[0]] if p.on else p).place.get("wrap", "torso") != "torso":
            limb_v[inv[np.where(VP == pi)[0]]] = True
    tt = np.array(torso_tris)
    # THE BODY'S WEIGHTS AS A FIELD (round 3). Round 2 took the ONE nearest point's weights: under the arm a sleeve's vertex
    # that hung nearer the ribs took the trunk's and its neighbour the arm's - with the arm up those triangles stretched 10 -
    # 30 x. Now a vertex takes the mean of the body's vertices round it, each by how little farther it is than the nearest
    # (a wider mean the farther the cloth hangs off the body): one smooth field through the armpit. A trunk panel still
    # hears only the trunk's vertices, a sleeve the whole body's.
    kd_all, kd_tr = KDTree(len(bverts)), KDTree(int((~is_arm).sum()))
    tr_ids = np.where(~is_arm)[0]
    for i_, v_ in enumerate(bverts):
        kd_all.insert(v_, i_)
    for i_, v_ in enumerate(tr_ids):
        kd_tr.insert(bverts[v_], i_)
    kd_all.balance(); kd_tr.balance()
    for v in range(len(W3)):
        near_ = (kd_all if limb_v[v] else kd_tr).find_n(Vector(W3[v]), 24)
        ids = np.array([n_[1] for n_ in near_]); ds = np.array([n_[2] for n_ in near_])
        if not limb_v[v]:
            ids = tr_ids[ids]
        sg = 0.012 + 0.6 * float(ds.min())
        g_ = np.exp(-((ds - ds.min()) / sg) ** 2)
        Wg[v] = (g_[:, None] * BW[ids]).sum(0) / g_.sum()
    # FEWER JOINTS (round 3): the body's skin hangs on twist and corrective joints too (an upper arm: itself, two twists, the
    # correctives). The game keeps four joints a vertex; a cloth vertex between the trunk and the arm that is spread over
    # seven keeps another four than its neighbour, and that edge tears. Cloth does not need the twist: every joint is
    # folded into the nearest of the main chain above it (spine, neck, clavicle, upper arm, forearm, hand, thigh, calf, foot).
    import re as _re
    main_j = _re.compile(r"^(pelvis|spine_0[1-5]|neck_0[12]|head|(clavicle|upperarm|lowerarm|hand|thigh|calf|foot|ball)_[lr])$")
    jn_ = list(d["joints"]); ji_ = {n_: i_ for i_, n_ in enumerate(jn_)}
    for j_, n_ in enumerate(jn_):
        k_ = n_
        while k_ is not None and not main_j.match(k_):
            k_ = PAR.get(k_)
        if k_ is not None and k_ != n_ and k_ in ji_:
            Wg[:, ji_[k_]] += Wg[:, j_]; Wg[:, j_] = 0.0
    ea = np.concatenate([ftri[:, 0], ftri[:, 1], ftri[:, 2]]); eb = np.concatenate([ftri[:, 1], ftri[:, 2], ftri[:, 0]])
    deg = np.zeros(len(W3)); np.add.at(deg, ea, 1.0); np.add.at(deg, eb, 1.0)
    # (how free the cloth hangs: its distance to the body - close cloth keeps the body's own weights, free cloth is smoothed)
    free = np.array([min((tree_all.find_nearest(Vector(W3[v]), 0.2)[3] or 0.2) / 0.05, 1.0) for v in range(len(W3))])
    amt = np.clip(float(pat.get("weight_smooth_base", 0.25)) + free, 0.0, 1.0)[:, None] * 0.6
    for _ in range(int(pat.get("weight_smooth", 12))):
        acc = np.zeros_like(Wg)
        np.add.at(acc, ea, Wg[eb]); np.add.at(acc, eb, Wg[ea])
        Wg = (1.0 - amt) * Wg + amt * acc / np.maximum(deg, 1.0)[:, None]
    # THE ARMPITS ("armpits": [edges that begin at an underarm point], "armpit_cm", "armpit_smooth"; round 3): with the arm
    # 105 degrees up from where the garment was made, an edge between a vertex that goes with the arm and one that stays with
    # the trunk grows by 1.6 x its distance from the shoulder joint - 10 x and more in one triangle. Round the underarm point
    # the weights are evened out much further than elsewhere, so the turn is shared by the cloth 8 - 10 cm round it.
    for en in pat.get("armpits", []):
        pn_, e_ = en.split(".")
        if (pn_, e_) not in chains:
            continue
        c0 = W3[inv[chains[(pn_, e_)][0]]]
        dd_ = np.linalg.norm(W3 - c0, axis=1)
        rr_ = float(pat.get("armpit_cm", 9.0)) / 100.0
        k_ = np.clip(1.0 - dd_ / rr_, 0.0, 1.0); k_ = (k_ * k_ * (3.0 - 2.0 * k_))[:, None] * 0.7
        for _ in range(int(pat.get("armpit_smooth", 30))):
            acc = np.zeros_like(Wg)
            np.add.at(acc, ea, Wg[eb]); np.add.at(acc, eb, Wg[ea])
            Wg = (1.0 - k_) * Wg + k_ * acc / np.maximum(deg, 1.0)[:, None]
    # (a collar on a stand moves as ONE with its neckline: every vertex takes the weights of the seam point it stands over -
    #  nearest points gave the fall a clavicle here and the spine there, and its edge tore when a shoulder moved)
    for pi, p in enumerate(panels):
        cs_ = getattr(p, "col_seam", None)
        if cs_:
            src = Wg.copy()
            for v, k in cs_.items():
                Wg[inv[v]] = src[inv[k]]
            ci = np.unique(inv[np.array(list(cs_))])
            cm_ = np.zeros(len(W3), bool); cm_[ci] = True
            ce = cm_[ea] & cm_[eb]
            for _ in range(10):
                acc = np.zeros_like(Wg); dg2 = np.zeros(len(W3))
                np.add.at(acc, ea[ce], Wg[eb[ce]]); np.add.at(acc, eb[ce], Wg[ea[ce]])
                np.add.at(dg2, ea[ce], 1.0); np.add.at(dg2, eb[ce], 1.0)
                Wg[ci] = 0.5 * Wg[ci] + 0.5 * acc[ci] / np.maximum(dg2[ci], 1.0)[:, None]
    top = np.argsort(-Wg, axis=1)[:, :4]
    Wt = np.take_along_axis(Wg, top, 1); Wt /= Wt.sum(1, keepdims=True)

    # ---- back to the made pose (the arms out), by the garment's own weights
    Wfull = np.zeros((len(W3), nj), np.float32)
    np.put_along_axis(Wfull, top, Wt, 1)
    gaw = arm_w(d["joints"], Wfull)
    W3_posed = W3.copy()
    laid_all = np.zeros(len(W3), bool); laid_all[inv[np.where(laid[VP])[0]]] = True
    laid_all[inv[np.where(~laid[VP])[0]]] = False      # (a welded seam's vertex is the cloth's)
    W3 = pose(W3, gaw, back=True)
    # ARMS HANGING ("hang_fix": degrees from the vertical, round 3). The garment is draped with the arms out; with the arms
    # hanging a sleeve's underside turned with the arm into the ribs (95 - 172 vertices, 2 - 3.5 cm deep). So the garment and
    # the body are taken to that pose by their own weights, what is in the body there is set `gap` outside it (the move
    # evened out over the cloth round it), and the garment is taken back: the made shape now fits with the arms down.
    if pat.get("hang_fix") is not None:
        HP = {}
        for s_ in ("l", "r"):
            a_, b_ = np.array(J[f"upperarm_{s_}"]), np.array(J[f"lowerarm_{s_}"])
            now = math.atan2(abs(b_[0] - a_[0]), a_[2] - b_[2])
            ang = max(now - math.radians(float(pat["hang_fix"])), 0.0) * (-1.0 if s_ == "l" else 1.0)
            ca, sa = math.cos(ang), math.sin(ang)
            HP[s_] = (a_, np.array([[ca, 0.0, -sa], [0.0, 1.0, 0.0], [sa, 0.0, ca]]))
        keep_pose = dict(POSE); POSE.update(HP); ELB_ON[0] = False      # (from the made pose: the shoulders' turn only)
        bh_ = pose(BP_made, aw_)
        th_ = BVHTree.FromPolygons([Vector(q_) for q_ in bh_], btris)
        G3 = pose(W3, gaw)
        n_in0 = None
        for it in range(4):
            mv = np.zeros_like(G3); hit_ = np.zeros(len(G3), bool)
            for v in range(len(G3)):
                loc, nrm, sd = skin_sd(G3[v], (th_, tree_head), 0.05)
                if loc is not None and sd < gap:
                    mv[v] = loc + nrm * gap - G3[v]; hit_[v] = True
            if n_in0 is None:
                n_in0 = int(hit_.sum())
            sm_ = mv.copy()
            for _ in range(2):                     # (the cloth round a moved vertex goes a part of the way with it)
                acc = np.zeros_like(mv)
                np.add.at(acc, ea, sm_[eb]); np.add.at(acc, eb, sm_[ea])
                sm_ = np.where(hit_[:, None], mv, 0.5 * acc / np.maximum(deg, 1.0)[:, None])
            sm_[laid_all & ~hit_] = 0.0           # (a collar, a strap, a patch stay as they were laid)
            G3 += sm_
        W3 = pose(G3, gaw, back=True)
        POSE.clear(); POSE.update(keep_pose); ELB_ON[0] = True
        if all(abs(POSE[s_][1][0, 2]) < 1e-9 for s_ in ("l", "r")):      # (draped as made: what is worn under it lies where it was)
            W3 = outside_over(W3, False)
        log(f"finish: arms hanging at {float(pat['hang_fix']):.0f} degrees: {n_in0} vertices were closer than {gap * 1000:.0f} mm to the body there, set outside it")

    dbg_fall("hang")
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
    l0g = go.vertex_groups.new(name="_l0")         # (the nearest level's own: buttons)
    for pi, p in enumerate(panels):
        if p.j.get("level0"):
            l0g.add([int(i) for i in inv[np.where(VP == pi)[0]]], 1.0, "REPLACE")
    bpy.context.view_layer.objects.active = go
    if os.environ.get("SEW_RAW"):                  # (SEW_RAW=1: the preview shows the cloth as simulated - no smoothing, no levels)
        raw_o = go.copy(); raw_o.data = go.data.copy(); raw_o.name = name + "_rawview"; scene.collection.objects.link(raw_o)
    if int(fab.get("smooth", 1)):
        sm = go.modifiers.new("sm", "CORRECTIVE_SMOOTH"); sm.iterations = int(fab.get("smooth", 1)); sm.factor = 0.5; sm.use_only_smooth = True
        if go.vertex_groups.get("_dec") and (laid & ~is_patch).any():
            sm.vertex_group = "_dec"               # (the simulated cloth only: smoothing drew a collar's fall into the cloth under it)
        bpy.ops.object.modifier_apply(modifier="sm")
        # (and clear of the skin again as made: the smoothing takes cloth over a ridge - the shoulder beside the neck - into it)
        tm_ = BVHTree.FromPolygons([Vector(q_) for q_ in BP_made], btris)
        co_ = np.array([tuple(v.co) for v in go.data.vertices])
        n_cl = 0
        for v in range(len(co_)):
            loc, nrm, sd = skin_sd(co_[v], (tm_, tree_head), 0.04)
            if loc is not None and sd < 0.003:
                co_[v] = loc + nrm * 0.004; n_cl += 1
        go.data.vertices.foreach_set("co", co_.ravel()); go.data.update()
        log(f"finish: {n_cl} vertices set clear of the skin after the smoothing")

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
        l0_ = o.vertex_groups.get("_l0")
        if l0_ is not None and lod >= 1:
            bm_ = bmesh.new(); bm_.from_mesh(o.data)
            dl_ = bm_.verts.layers.deform.active
            bmesh.ops.delete(bm_, geom=[v for v in bm_.verts if dl_ and l0_.index in v[dl_]], context="VERTS")
            bm_.to_mesh(o.data); bm_.free()
        if l0_ is not None:
            o.vertex_groups.remove(l0_)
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
