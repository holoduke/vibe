# THE BEACH BAR'S THATCHED ROOF (2026-12-06; the owner: "the roof ... make it of high quality straw / grass").
# Not run by itself: exec'd by tools/beach/make_beach.py after beach_lib.py; bar() calls bar_roof(), and
# write_bar_roof() takes the roof's groups out of the model and writes them as assets/places/beach/bar_roof.mesh
# (a file of its own, so the roof can be made again without touching the rest; places/beach.cpp reads both).
#
# What it is made of, from the inside out:
#   - round RAFTERS up every slope and four hip rafters, BAMBOO PURLINS across them every half metre,
#     a rope LASHING where they cross (zone d14_: only from close by), the bamboo's nodes
#   - the thatch's UNDERSIDE (`straw_u`), closed, on the purlins
#   - the THATCH in COURSES, 0.4 m apart up the slope, each lying over the one below and standing 12 cm
#     proud of it at its lower edge. A course is cut into BUNDLES 7 - 15 cm wide: each has its own
#     length, lift, tone and rounded back, and ends in two or three points
#   - the EAVE: 28 cm of packed straw seen end-on (`straw_end`), in three layers that stand out unevenly
#   - LOOSE STALKS lying on the courses (zone d45_) and the FRINGE hanging from the eave (zone d40_,
#     `sway_straw`: it moves in the wind - cube.vert's sway, the weight in uv.x, the stalk's own key in uv.y)
#   - a bound ROLL along the ridge and down every hip, rope ties, crossed poles over the ridge
# uv of the thatch: u across the stalks, v along them, in metres (shaders/thatch_finish.glsl draws the
# stalks from it). Seeds are fixed: the same roof every run.

ROOF_STATS = {}


def bar_roof(z, ex0, ex1, ey0, ey1, ez, cx, ry0, ry1, zr):
    rnd = random.Random(4711)
    U = rnd.uniform
    up = Vector((0.0, 0.0, 1.0))
    EXT = 0.10                     # the courses run this far past the hip's line (the hip's roll lies over the joint)
    TH, DROP, STEP, LAP = 0.25, 0.15, 0.40, 1.25      # a course's height over the rafters' plane at its lower edge; how far it sinks to its top; courses apart; a course's length in steps (short: what lies hidden under the next one only costs the ray tracing)

    class Face: pass
    faces = []
    def mk(O, eu, inw, L, run, hu, name):
        F = Face(); F.O = Vector(O); F.eu = Vector(eu); H = zr - ez
        F.S = math.hypot(run, H); F.es = (Vector(inw) * run + up * H) / F.S
        F.n = F.eu.cross(F.es).normalized(); F.L = L; F.hu = hu; F.name = name
        F.out = -Vector(inw); F.uo = 17.3 * len(faces)
        faces.append(F)
    mk((ex1, ey0, ez), (0, 1, 0), (-1, 0, 0), ey1 - ey0, ex1 - cx, ry0 - ey0, 'e')
    mk((ex0, ey1, ez), (0, -1, 0), (1, 0, 0), ey1 - ey0, cx - ex0, ey1 - ry1, 'w')
    mk((ex0, ey0, ez), (1, 0, 0), (0, 1, 0), ex1 - ex0, ry0 - ey0, cx - ex0, 's')
    mk((ex1, ey1, ez), (-1, 0, 0), (0, -1, 0), ex1 - ex0, ey1 - ry1, ex1 - cx, 'n')

    def P(F, u, s, h): return F.O + F.eu * u + F.es * s + F.n * h
    def V(F, u, s, h, uv=None):
        """A corner on face F (u along the eave, s up the slope, h off the rafters' plane), kept inside the hips."""
        a = F.hu * s / F.S
        u = min(max(u, a - EXT), F.L - a + EXT)
        return (P(F, u, s, h), uv if uv is not None else (u + F.uo, s))
    def put(g, vs, want, nn=None):
        (a, ta), (b, tb), (c, tc) = vs
        if g == 'straw_d':           # what lies in the dark under an edge: the courses' part, its v deep in a cell (fewer parts: each is one more structure a ray goes through)
            g = 'straw'; ta, tb, tc = [(x, 114.6 + min(max(y, -0.3), 0.6)) for (x, y) in (ta, tb, tc)]
        fn = (b - a).cross(c - a)
        if fn.length < 1e-9: return
        if fn.dot(want) < 0.0:
            b, c, tb, tc = c, b, tc, tb
            if nn is not None: nn = [nn[0], nn[2], nn[1]]
        tri(g, a, b, c, n=nn, uv=[ta, tb, tc])
        ROOF_STATS[ZONE[-1] + '.' + g] = ROOF_STATS.get(ZONE[-1] + '.' + g, 0) + 1
    def putq(g, q, want, nn=None):
        put(g, [q[0], q[1], q[2]], want, None if nn is None else [nn[0], nn[1], nn[2]])
        put(g, [q[0], q[2], q[3]], want, None if nn is None else [nn[0], nn[2], nn[3]])
    def pick():
        return 'straw'          # (one part: every bundle's own tone is the shader's, from the cell of its v - thatch_finish.glsl -33)

    # ------------------------------------------------------------------ one course of thatch
    def course(F, s_e, s_t, h_e, h_t, wmin, wmax, eave=False):
        a = F.hu * s_e / F.S
        u, u_end = a - EXT, F.L - a + EXT
        prev = None
        while u < u_end - 0.02:
            w = U(wmin, wmax)
            if u_end - (u + w) < 0.04: w = u_end - u
            ds = U(-0.06, 0.035) if rnd.random() > 0.10 else U(-0.15, -0.07)      # (one bundle in eight hangs well below its row)
            se, he = s_e + ds, h_e + U(0.0, 0.035)
            g = pick()
            t0 = U(-0.12, 0.12)
            nl = (F.n + F.eu * (t0 - 0.22) - F.es * 0.22).normalized(); nr = (F.n + F.eu * (t0 + 0.22) - F.es * 0.22).normalized()
            ntl = (F.n + F.eu * (t0 - 0.14)).normalized(); ntr = (F.n + F.eu * (t0 + 0.14)).normalized()
            vo = 2.0 + 16.0 * rnd.randrange(40)     # (v: metres above the bundle's lower edge + 2, in a 16 m cell of its own - thatch_finish.glsl -33 shades by it)
            def T(uu, ss, hh, se=se, vo=vo): return V(F, uu, ss, hh, (uu + F.uo, ss - se + vo))
            sl, sr = (se, se) if eave else (se + U(-0.035, 0.035), se + U(-0.035, 0.035))      # (its lower edge is not cut square)
            def E(uu): return sl + (sr - sl) * (uu - u) / w
            putq(g, [T(u, sl, he), T(u + w, sr, he), T(u + w, s_t, h_t), T(u, s_t, h_t)], F.n, [nl, nr, ntr, ntl])
            # the bundle's points
            nt = 2 if w < 0.1 else 3
            for i in range(nt):
                ua, ub = u + w * i / nt, u + w * (i + 1) / nt
                tip = T(U(ua, ub) + U(-0.02, 0.02), E(0.5 * (ua + ub)) - U(0.04, 0.16), he - U(0.0, 0.05))
                nm = (F.n + F.eu * (t0 + 0.6 * ((i + 0.5) / nt - 0.5)) - F.es * 0.3).normalized()
                put(g, [T(ua, E(ua), he), T(ub, E(ub), he), tip], F.n, [nm, nm, nm])
                if eave: put('straw_d', [T(ua, se, he), T(ub, se, he), tip], -F.n)
            if not eave:
                # the cut end under the bundle's edge, a little undercut; and its flank where the neighbour is shorter
                putq('straw_d', [V(F, u, sl, he, (u, he)), V(F, u + w, sr, he, (u + w, he)), V(F, u + w, sr + 0.03, he - 0.12, (u + w, he - 0.12)), V(F, u, sl + 0.03, he - 0.12, (u, he - 0.12))], -F.es)
                if prev is not None and abs(sl - prev[0]) > 0.035:
                    pse, phe = prev
                    s0, s1 = min(sl, pse), max(sl, pse)
                    ht = he if sl < pse else phe
                    putq('straw_d', [V(F, u, s0, ht, (s0, ht)), V(F, u, s1, ht, (s1, ht)), V(F, u, s1, ht - 0.11, (s1, ht - 0.11)), V(F, u, s0, ht - 0.11, (s0, ht - 0.11))], -F.eu if sl < pse else F.eu)
                prev = (sr, he)
            else:
                # THE EAVE: three layers of packed straw seen end-on, each standing out by its own amount
                hs = [he, he - 0.09, he - 0.18, -0.03]
                ss = [se, s_e + U(-0.05, 0.06), s_e + U(-0.02, 0.09)]
                for j in range(3):
                    putq('straw_end', [V(F, u, ss[j], hs[j], (u, hs[j])), V(F, u + w, ss[j], hs[j], (u + w, hs[j])), V(F, u + w, ss[j], hs[j + 1], (u + w, hs[j + 1])), V(F, u, ss[j], hs[j + 1], (u, hs[j + 1]))], -F.es)
                for j in range(2):
                    sa, sb = ss[j], ss[j + 1]
                    if sb < sa: putq(g, [T(u, sb, hs[j + 1]), T(u + w, sb, hs[j + 1]), T(u + w, sa, hs[j + 1]), T(u, sa, hs[j + 1])], F.n)
                    else: putq('straw_u', [T(u, sa, hs[j + 1]), T(u + w, sa, hs[j + 1]), T(u + w, sb, hs[j + 1]), T(u, sb, hs[j + 1])], -F.n)
                putq('straw_u', [T(u, ss[2], -0.03), T(u + w, ss[2], -0.03), T(u + w, 0.16, -0.03), T(u, 0.16, -0.03)], -F.n)
                if prev is not None:
                    for j in range(3):
                        s0, s1 = min(ss[j], prev[0][j]), max(ss[j], prev[0][j])
                        ht = max(hs[j], prev[1][j]) if j == 0 else hs[j]
                        putq('straw_d', [V(F, u, s0, ht, (s0, ht)), V(F, u, s1, ht, (s1, ht)), V(F, u, s1, hs[j + 1], (s1, hs[j + 1])), V(F, u, s0, hs[j + 1], (s0, hs[j + 1]))], -F.eu if ss[j] < prev[0][j] else F.eu)
                prev = (ss, hs)
                # THE FRINGE: single stalks hanging out of the eave's face, in the wind
                ZONE.append('d40_roof_f')
                long_ = rnd.random() < 0.14
                for _ in range(int(w * 36.0 + rnd.random())):
                    j = rnd.randrange(3)
                    u0 = U(u, u + w)
                    a0 = F.hu * ss[j] / F.S
                    if u0 < a0 - EXT or u0 > F.L - a0 + EXT: continue
                    root = P(F, u0, ss[j] + 0.012, U(hs[j + 1] + 0.008, hs[j] - 0.008))
                    d0 = (-F.es + F.eu * U(-0.28, 0.28) + F.n * U(-0.15, 0.28)).normalized()
                    ln = (0.07 + 0.30 * rnd.random() ** 2) * (1.9 if long_ else 1.0)
                    mid = root + d0 * (ln * 0.45)
                    d1 = (d0 * 0.45 - up * 0.8 + F.eu * U(-0.15, 0.15)).normalized()
                    tip = mid + d1 * (ln * 0.55)
                    sd = (F.eu + F.n * U(-0.8, 0.8)).normalized() * U(0.0045, 0.0085)
                    wt = min(0.45, ln * 1.05); key = U(0.0, 64.0)
                    fn = (sd).cross(mid - root)
                    if fn.length < 1e-9: continue
                    fn.normalize()
                    if fn.dot(F.out) < 0.0: fn = -fn
                    nf = (fn * 0.6 + F.out * 0.5 + up * 0.3).normalized()
                    A, B, C, D, E = (root - sd, (0.0, key)), (root + sd, (0.0, key)), (mid + sd * 0.7, (wt * 0.45, key)), (mid - sd * 0.7, (wt * 0.45, key)), (tip, (wt, key))
                    for (t3) in ((A, B, C), (A, C, D), (D, C, E)):
                        put('sway_straw', list(t3), fn, [nf, nf, nf]); put('sway_straw', list(t3), -fn, [-nf, -nf, -nf])
                # THE SKIRT: broader blades of palm grass laid over the eave's edge, hanging down before its face
                for _ in range(1 + (rnd.random() < 0.75)):
                    u0 = U(u, u + w); hw = U(0.004, 0.012)
                    a0 = F.hu * se / F.S
                    if u0 < a0 - EXT + 0.02 or u0 > F.L - a0 + EXT - 0.02: continue
                    top = P(F, u0, se + 0.012, he + 0.004)
                    ln = U(0.14, 0.46) if rnd.random() > 0.4 else U(0.06, 0.18)
                    tip = top - F.es * U(0.02, 0.09) - up * ln + F.eu * U(-0.05, 0.05)
                    mid = top.lerp(tip, U(0.4, 0.6)) + F.out * U(0.005, 0.03) + F.eu * U(-0.015, 0.015)
                    sd = (F.eu + F.out * U(-0.5, 0.5)).normalized() * hw
                    wt = min(0.5, ln); key = U(0.0, 64.0)
                    fn = sd.cross(tip - top).normalized()
                    if fn.dot(F.out) < 0.0: fn = -fn
                    nf = (fn * 0.6 + F.out * 0.5 + up * 0.3).normalized()
                    A, B, C, D, E5 = (top - sd, (0.0, key)), (top + sd, (0.0, key)), (mid + sd * 0.8, (wt * 0.5, key)), (mid - sd * 0.8, (wt * 0.5, key)), (tip, (wt, key))
                    for (t3) in ((A, B, C), (A, C, D), (D, C, E5)):
                        put('sway_straw', list(t3), fn, [nf, nf, nf]); put('sway_straw', list(t3), -fn, [-nf, -nf, -nf])
                ZONE.pop()
            # LOOSE STALKS lying on the course, some over its edge, a few across
            ZONE.append('d45_roof_s')
            for _ in range(int(w * 10.0 + rnd.random())):
                u0, s0 = U(u, u + w), se + U(0.02, 0.30)
                ang = U(-0.4, 0.4) if rnd.random() > 0.1 else U(-1.5, 1.5)
                ln = U(0.14, 0.42)
                u1, s1 = u0 + math.sin(ang) * ln, s0 - math.cos(ang) * ln
                def surf(sx): return he + (h_t - he) * min(max((sx - se) / max(s_t - se, 1e-3), 0.0), 1.0)
                h0 = surf(s0) + 0.012
                h1 = surf(s1) + U(0.008, 0.05) if s1 > se else he - U(-0.03, 0.07)
                hw = U(0.004, 0.011)
                cu, cs = math.cos(ang) * hw, math.sin(ang) * hw
                gs = 'straw_s'; kv = U(0.0, 64.0)
                q = [V(F, u0 - cu, s0 - cs, h0, (0.0, kv)), V(F, u0 + cu, s0 + cs, h0, (0.0, kv)), V(F, u1 + cu * 0.3, s1 + cs * 0.3, h1, (0.3, kv)), V(F, u1 - cu * 0.3, s1 - cs * 0.3, h1, (0.3, kv))]
                putq(gs, q, F.n, [F.n] * 4)
                if s1 < se: putq(gs, q, -F.n, [-F.n] * 4)
            ZONE.pop()
            u += w

    # ------------------------------------------------------------------ a bound roll of straw (the ridge, the hips)
    def roll(p0, p1, r, ties, seed, seg=10):
        """Sheaves bound one over the other from p1 down to p0: each is tied at its upper end and flares out over the one below."""
        rr = random.Random(seed)
        p0, p1 = Vector(p0), Vector(p1)
        ax = p1 - p0; L = ax.length; ax.normalize()
        a, b = _frame(ax)
        def ring_dir(i): return a * math.cos(TAU * i / seg) + b * math.sin(TAU * i / seg)
        # a core that closes what the sheaves leave open, its two cut ends
        for i in range(seg):
            d0, d1 = ring_dir(i), ring_dir(i + 1)
            putq('straw_d', [(p0 + d0 * (r * 0.7), (r * i, 0.0)), (p0 + d1 * (r * 0.7), (r * (i + 1), 0.0)), (p1 + d1 * (r * 0.7), (r * (i + 1), L)), (p1 + d0 * (r * 0.7), (r * i, L))], d0 + d1, [d0, d1, d1, d0])
            for c, sgn in ((p0, -1.0), (p1, 1.0)):
                put('straw_end', [(c + ax * (0.02 * sgn), (0.0, 0.0)), (c + d0 * (r * 0.7), (r * math.cos(TAU * i / seg), r * math.sin(TAU * i / seg))), (c + d1 * (r * 0.7), (r * math.cos(TAU * (i + 1) / seg), r * math.sin(TAU * (i + 1) / seg)))], ax * sgn)
        n = max(1, int(round(L / ties)))
        for k in range(n):
            t_hi = L * (k + 1) / n; t_lo = L * k / n - (0.14 if k > 0 else 0.0)
            c_hi, c_lo = p0 + ax * t_hi, p0 + ax * t_lo
            g = pick(); vo = 2.0 + 16.0 * rr.randrange(40)
            rl = [r * rr.uniform(1.0, 1.22) for _ in range(seg)]; dl = [rr.uniform(-0.05, 0.05) for _ in range(seg)]
            for i in range(seg):
                j = (i + 1) % seg
                d0, d1 = ring_dir(i), ring_dir(i + 1)
                lo0, lo1 = c_lo + ax * dl[i] + d0 * rl[i], c_lo + ax * dl[j] + d1 * rl[j]
                q = [(lo0, (r * i, vo)), (lo1, (r * (i + 1), vo)), (c_hi + d1 * (r * 0.74), (r * (i + 1), vo + t_hi - t_lo)), (c_hi + d0 * (r * 0.74), (r * i, vo + t_hi - t_lo))]
                putq(g, q, d0 + d1, [d0, d1, d1, d0])
                tip = 0.5 * (lo0 + lo1) - ax * rr.uniform(0.04, 0.13) + (d0 + d1) * rr.uniform(0.0, 0.02)
                put(g, [q[0], q[1], (tip, (r * (i + 0.5), vo - 0.08))], d0 + d1, [d0, d1, d0 + d1])
                if rr.random() < 0.6:          # a stalk standing out of the sheaf
                    ZONE.append('d45_roof_s')
                    dd = (d0 * rr.uniform(0.3, 0.9) - ax * rr.uniform(0.2, 1.0)).normalized(); ln = rr.uniform(0.08, 0.26); hw = rr.uniform(0.004, 0.008)
                    p = lo0.lerp(q[3][0], rr.uniform(0.0, 0.7)); sd = dd.cross(d0).normalized() * hw
                    kv = rr.uniform(0.0, 64.0)
                    for sg in (1.0, -1.0): put('straw_s', [(p - sd, (0.0, kv)), (p + sd, (0.0, kv)), (p + dd * ln, (0.3, kv))], dd.cross(sd) * sg, [d0 * sg] * 3)
                    ZONE.pop()
            for o in (-0.012, 0.012): tube('rope', c_hi + ax * (o - 0.033), c_hi + ax * (o - 0.019), r * 0.80, r * 0.80, seg, caps=False)

    with zone('roof'):
        # ---- the frame under it: rafters, hip rafters, purlins
        lash = []
        for F in faces:
            raf = []
            nr = max(2, int(round(F.L / 0.85)))
            for i in range(nr + 1):
                u = F.L * i / nr
                smax = F.S * min(1.0, min(u, F.L - u) / F.hu) - 0.08
                if smax < 0.7: continue
                tube(DARK, P(F, u, -0.07, -0.14), P(F, u, smax, -0.14), 0.055, 0.048, 8)
                raf.append((u, smax))
            s = 0.28; purl = []
            while s < F.S - 0.2:
                purl.append(s)
                a = F.hu * s / F.S + 0.05
                if F.L - 2 * a > 0.5:
                    tube('bamboo', P(F, a, s, -0.05), P(F, F.L - a, s, -0.05), 0.034, 0.034, 6)
                    for (u, smax) in raf:
                        if a + 0.05 < u < F.L - a - 0.05 and s < smax - 0.04: lash.append((F, u, s))
                    un = a + U(0.1, 0.6)
                    while un < F.L - a - 0.05:          # the bamboo's nodes
                        tube('bamboo', P(F, un - 0.008, s, -0.05), P(F, un + 0.008, s, -0.05), 0.039, 0.039, 6, caps=False)
                        un += U(0.8, 1.3)
                s += 0.5
            # the thatch's underside, closed; the small riser where the eave's packed edge begins
            a0 = F.hu * 0.16 / F.S
            rows = [0.16] + purl + [F.S]
            und = random.Random(900 + len(lash))
            for ri in range(len(rows) - 1):
                sa, sb = rows[ri], rows[ri + 1]; sm = 0.5 * (sa + sb)
                ua, ub = F.hu * sm / F.S, F.L - F.hu * sm / F.S
                nc = max(1, int((ub - ua) / 0.3))
                hm = [0.025 + 0.025 * und.random() for _ in range(nc + 1)]
                for ci in range(nc):
                    u0, u1 = ua + (ub - ua) * ci / nc, ua + (ub - ua) * (ci + 1) / nc
                    if ci == 0: u0 = -9.0
                    if ci == nc - 1: u1 = 99.0
                    def UV(uu, ss, hh):          # (V clips to the hips; no overlap past them on the inside)
                        a_ = F.hu * ss / F.S; uu = min(max(uu, a_), F.L - a_)
                        return (P(F, uu, ss, hh), (uu + F.uo, ss))
                    k0, k1 = (-F.n - F.eu * (hm[ci + 1] - hm[max(ci - 1, 0)]) * 1.5), (-F.n - F.eu * (hm[min(ci + 2, nc)] - hm[ci]) * 1.5)
                    putq('straw_u', [UV(u0, sa, 0.012), UV(u1, sa, 0.012), UV(u1, sm, hm[ci + 1]), UV(u0, sm, hm[ci])], -F.n, [-F.n + F.es * 0.12, -F.n + F.es * 0.12, k1, k0])
                    putq('straw_u', [UV(u0, sm, hm[ci]), UV(u1, sm, hm[ci + 1]), UV(u1, sb, 0.012), UV(u0, sb, 0.012)], -F.n, [k0, k1, -F.n - F.es * 0.12, -F.n - F.es * 0.12])
            putq('straw_u', [V(F, a0, 0.16, -0.03), V(F, F.L - a0, 0.16, -0.03), V(F, F.L - a0, 0.16, 0.02), V(F, a0, 0.16, 0.02)], F.es)
        for (ex, ey, ry) in ((ex0, ey0, ry0), (ex1, ey0, ry0), (ex0, ey1, ry1), (ex1, ey1, ry1)):
            tube(DARK, (ex, ey, ez - 0.17), (cx, ry, zr - 0.17), 0.06, 0.055, 8)
        with zone('d14_roof_l'):
            for k, (F, u, s) in enumerate(lash):          # a rope lashing: a turn about rafter and purlin, slanting one way and the other by turns
                cm = P(F, u, s, -0.092)
                for sg in ((1.0,) if k % 2 else (-1.0,)):
                    dg = (F.eu + F.es * sg).normalized()
                    pts = [cm + F.n * (0.118 * math.cos(TAU * i / 4)) + dg * (0.072 * math.sin(TAU * i / 4)) for i in range(5)]
                    rope('rope', pts, 0.01, 3)
        # ---- the thatch
        for F in faces:
            course(F, -0.12, 1.6 * STEP - 0.12, TH + 0.03, TH - DROP, 0.05, 0.12, eave=True)
            k = 1
            while k * STEP < F.S - 0.45:
                s_e = k * STEP
                course(F, s_e, min(s_e + LAP * STEP, F.S + 0.02), TH, TH - DROP * min(1.0, (F.S + 0.02 - s_e) / (LAP * STEP)), 0.08, 0.17)
                k += 1
            if F.name in 'ew': course(F, F.S - 0.52, F.S + 0.02, 0.34, 0.33, 0.07, 0.15)       # the ridge's own cap course
        # ---- the ridge and the hips: bound rolls; crossed poles over the ridge
        ym = 0.5 * (ry0 + ry1)
        roll((cx, ry0 - 0.42, zr + 0.33), (cx, ym + 0.07, zr + 0.33), 0.2, 0.5, 5, seg=12); roll((cx, ry1 + 0.42, zr + 0.33), (cx, ym - 0.07, zr + 0.33), 0.2, 0.5, 6, seg=12)
        for i, (ex, ey, ry) in enumerate(((ex0, ey0, ry0), (ex1, ey0, ry0), (ex0, ey1, ry1), (ex1, ey1, ry1))):
            c, rp = Vector((ex, ey, ez)), Vector((cx, ry, zr))
            dn = (rp - c).normalized()
            roll(c - dn * 0.16 + up * 0.30, rp + up * 0.31, 0.125, 0.46, 20 + i)
        y = ry0 + 0.35
        c35, s35 = math.cos(math.radians(35.0)), math.sin(math.radians(35.0))
        while y < ry1 - 0.2:
            top = Vector((cx, y, zr + 0.33 + 0.21 + 0.03))
            for sg, oy in ((1.0, -0.035), (-1.0, 0.035)):
                d = Vector((sg * c35, 0.0, s35))
                tube(DARK, top + Vector((0, oy, 0)) - d * 1.22, top + Vector((0, oy, 0)) + d * U(0.5, 0.68), 0.03, 0.022, 7)
            y += 1.4


def _is_roof(g):
    zn = g.split('.', 1)[0]
    if zn.startswith('roof'): return True
    return zn[:1] == 'd' and '_' in zn and zn.split('_', 1)[1].startswith('roof')


def write_bar_roof(path):
    """Takes the roof's groups out of G, writes them as their own model, returns (triangles, {group: triangles})."""
    global G
    mine = {g: G.pop(g) for g in list(G) if _is_roof(g)}
    rest, G = G, mine
    n = write_mesh(path)
    G = rest
    ROOF_KEEP.update(mine)
    return n, {g: len(v) // 3 for g, v in mine.items()}


ROOF_KEEP = {}
