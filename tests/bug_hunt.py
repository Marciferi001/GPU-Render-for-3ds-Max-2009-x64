"""Checks the images of probes/bug_hunt.ms: python bug_hunt.py [folder]
Prints, for every case, the time, log warnings, mean brightness, how many pixels are
black or stand out from all their neighbours, and the difference from Scanline
(<case>_scan.png) or from the case it should match. Makes contact sheets sheet_N.jpg."""
import os, sys
import numpy as np
from PIL import Image, ImageDraw

d = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "output", "bh")
load = lambda n: Image.open(os.path.join(d, n + ".png")).convert("RGB") if os.path.exists(os.path.join(d, n + ".png")) else None
cases, cur = [], None
for l in open(os.path.join(d, "bug_hunt.txt"), encoding="latin-1"):
    l = l.rstrip()
    if l.startswith("> "):
        n, c = l[2:].split(" | ") if " | " in l else (l[2:].rstrip(" |"), "")
        cur = [n, c.strip(), []]; cases.append(cur)
    elif cur and l.strip():
        cur[2].append(l.strip())
tiles = []
for n, c, notes in cases:
    im = load(n)
    s = "%-24s" % n
    if im is None:
        s += " NO IMAGE"
    else:
        a = np.asarray(im).astype(int)
        s += " mean %5.1f" % a.mean()
        if min(a.shape[:2]) > 4:
            g = a.max(2); p = np.pad(g, 1, mode="edge")
            nb = [p[1 + y:p.shape[0] - 1 + y, 1 + x:p.shape[1] - 1 + x] for y in (-1, 0, 1) for x in (-1, 0, 1) if x or y]
            hot = (g > np.max(nb, 0) + 60).sum(); cold = (g < np.min(nb, 0) - 60).sum()
            if hot + cold: s += " lone bright %d dark %d" % (hot, cold)
        ref = load(n + "_scan") if c == "scan" else (load(c) if c else None)
        if c and ref is None: s += " (nothing to compare: %s)" % c
        if ref is not None and ref.size == im.size:
            e = np.abs(a - np.asarray(ref).astype(int)).max(2)
            s += " | vs %s: mean %+.1f, diff %.1f, >16: %.1f%%" % (c, a.mean() - np.asarray(ref).mean(), e.mean(), 100 * (e > 16).mean())
        tiles.append((n, im, ref))
    print(s, "|", "; ".join(notes)[:260])
W, H, per = 240, 180, 20
for k in range(0, len(tiles), per):
    sh = Image.new("RGB", (W * 8, (H + 14) * ((min(per, len(tiles) - k) + 3) // 4)))
    dr = ImageDraw.Draw(sh)
    for i, (n, im, ref) in enumerate(tiles[k:k + per]):
        x, y = (i % 4) * W * 2, (i // 4) * (H + 14)
        for j, q in enumerate((im, ref)):
            if q is not None:
                q = q.copy(); q.thumbnail((W, H)); sh.paste(q, (x + j * W, y + 14))
        dr.text((x + 2, y + 1), n, fill=(255, 255, 0))
    sh.save(os.path.join(d, "sheet_%d.jpg" % (k // per)), quality=88)
