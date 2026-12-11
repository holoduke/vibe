"""The wardrobe: made outfits fitted to the people who wear them, and cooked as further outfits of their identities.

    blender -b --python tools/character/garments/wardrobe.py -- sew|cook|sheet|all [<who> ...]
      sew    every garment of every wearer's outfit drafted to that body, sewn and draped (sew.py) - kept in
             $MADE/<outfit>/<garment>_<raw>.blend and made again only when its pattern (or sew.py) is newer
      cook   each wearer's outfit into $OUT as mh_<who>_body_<outfit>_lod*.qchar + mh_<who>.outfits
             (make_mh_people.py --outfit), then the atlases once
      sheet  $MADE/<outfit>/sheet_<raw>.png: the outfit in a few poses and what goes through what (pose_sheet.py)
    wardrobe.json (beside this file) says what an outfit is and who wears it. Environment, as make_outfits.sh:
      RAW   the cast's exports (C:/Users/gillis/dev/mh_raw)      MADE  where the draped garments go ($RAW/_made)
      OUT   the cooked folder (assets/people_mh)                  TILES the atlases' pieces ($RAW/_tiles)
"""
import bpy, sys, os, json, subprocess

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
argv = sys.argv[sys.argv.index("--") + 1:]
step, only = argv[0], set(argv[1:])
RAW = os.environ.get("RAW", "C:/Users/gillis/dev/mh_raw")
MADE = os.environ.get("MADE", RAW + "/_made")
OUT = os.environ.get("OUT", os.path.join(REPO, "assets", "people_mh"))
TILES = os.environ.get("TILES", RAW + "/_tiles")
B = bpy.app.binary_path
W = json.load(open(os.path.join(HERE, "wardrobe.json")))


def run(args, keep):
    r = subprocess.run([B, "-b", "--python"] + args, capture_output=True, text=True, errors="replace")
    lines = [l for l in (r.stdout + r.stderr).splitlines() if any(k in l for k in keep + ("Error", "Traceback", "assert", "ERROR"))]
    print("\n".join("    " + l[:220] for l in lines), flush=True)
    return r.returncode


def outfit_of(w):
    """The wearer's outfit with its $names filled in."""
    t = json.dumps(W["outfits"][w["outfit"]])
    for k, v in (w.get("set") or {}).items():
        t = t.replace("$" + k, str(v))
    return json.loads(t)


bad = 0
for w in W["wear"]:
    if only and w["who"] not in only and f"{w['who']}@{w['outfit']}" not in only:      # (<who> or <who>@<outfit>)
        continue
    o, raw = outfit_of(w), f"{RAW}/{w['raw']}"
    made = f"{MADE}/{w['outfit']}"
    os.makedirs(made, exist_ok=True)
    gname = lambda g: g["pattern"] + ("_" + g["variant"] if g.get("variant") else "")      # (a variant of a pattern is a garment of its own: fitted_shirt_long)
    blend = lambda g: f"{made}/{gname(g)}_{w['raw']}.blend"
    pat = lambda g: os.path.join(HERE, "patterns", g["pattern"] + ".json")
    if step in ("sew", "all"):
        for g in o["garments"]:
            new = max(os.path.getmtime(pat(g)), os.path.getmtime(os.path.join(HERE, "sew.py")))
            if os.path.exists(blend(g)) and os.path.getmtime(blend(g)) > new:
                continue
            over = [x if x.startswith("kit:") else f"{made}/{x}_{w['raw']}.blend" for x in g.get("over", [])]
            print(f"[wardrobe] sew {gname(g)} on {w['raw']} ({w['outfit']})", flush=True)
            bad += run([os.path.join(HERE, "sew.py"), "--", pat(g), raw, made] + (["--over", ",".join(over)] if over else [])
                       + (["--variant", g["variant"]] if g.get("variant") else []), ("SEAM", "in all", "LOD")) != 0
    if step in ("sheet", "all"):
        specs = [gname(g) + ":" + g.get("print", "") + ":" + g.get("tint", (w.get("set") or {}).get("tint", "0.45,0.50,0.55")) for g in o["garments"]]
        print(f"[wardrobe] sheet {w['who']}", flush=True)
        run([os.path.join(HERE, "pose_sheet.py"), "--", raw, made, f"{made}/sheet_{w['raw']}.png"] + specs + ["--close", "collar,armpit,ties" if len(specs) > 1 else "collar,armpit"], ("[pose]",))
    if step in ("cook", "all"):
        game = json.load(open(f"{raw}/game.json")) if os.path.exists(f"{raw}/game.json") else {}
        game.update({k: o[k] for k in ("keep", "under", "under_out", "weight", "own_weight", "for", "at", "paint", "palette", "hardhat", "cap", "epaulettes", "belt") if k in o})
        game["made"] = [dict({"blend": blend(g), "tile": f"{made}/{gname(g)}" + ("." + g["print"] if g.get("print") else ""), "kind": g.get("kind", "own")},
                             **{k: g[k] for k in ("palette", "size") if k in g}) for g in o["garments"]]
        gp = f"{made}/{w['who']}.json"
        json.dump(game, open(gp, "w"), indent=1)
        print(f"[wardrobe] cook {w['who']} outfit {w['outfit']}", flush=True)
        bad += run([os.path.join(REPO, "tools", "character", "make_mh_people.py"), "--", raw, w["who"], OUT, "--no-pack", f"--tiles={TILES}", f"--game={gp}",
                    f"--outfit={w['outfit']}"], ("OUTFIT", "outfit ", "covered", "made garment")) != 0
if step in ("cook", "all"):
    run([os.path.join(REPO, "tools", "character", "make_mh_people.py"), "--", "--pack", RAW, OUT, f"--tiles={TILES}"], ("pack",))
print(f"[wardrobe] {step}: " + ("done" if not bad else f"{bad} step(s) FAILED"), flush=True)
sys.exit(1 if bad else 0)
