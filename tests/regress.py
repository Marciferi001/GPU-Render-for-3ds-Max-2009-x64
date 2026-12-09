"""Image regression check for GPU Render's tests.

Compares every PNG in the reference folder with the image of the same name
that the tests wrote to output/, and reports what changed.

    python regress.py                    compare output/ with reference/
    python regress.py --update           accept output/ as the new references
                                         (only images already in reference/; add
                                         --all to take every PNG in output/)
    python regress.py --ref DIR --out DIR --mean 1.0 --changed 0.5 --level 16

An image passes when its mean difference is at most --mean levels (of 255)
and at most --changed percent of its pixels differ by more than --level
levels. Renders are repeatable (fixed noise seeds), so a GPU's tiny
non-determinism stays far below these limits; a real change does not.

Writes output/regress_report.md (a table, worst first) and, for each image
that fails, output/regress_diff/<name> (the difference, x8). Exit code 1 if
any image fails or is missing, else 0. Needs Python 3 with numpy and Pillow.
"""
import argparse
import os
import shutil
import sys

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))


def load(path):
    return np.asarray(Image.open(path).convert("RGB")).astype(np.float32)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--ref", default=os.path.join(HERE, "reference"))
    ap.add_argument("--out", default=os.path.join(HERE, "output"))
    ap.add_argument("--mean", type=float, default=1.0, help="largest mean difference that passes (levels)")
    ap.add_argument("--changed", type=float, default=0.5, help="largest percent of changed pixels that passes")
    ap.add_argument("--level", type=float, default=16.0, help="a pixel has changed above this difference (levels)")
    ap.add_argument("--update", action="store_true", help="copy output images over the references")
    ap.add_argument("--all", action="store_true", help="with --update: take every PNG in output/")
    a = ap.parse_args()

    if a.update:
        os.makedirs(a.ref, exist_ok=True)
        names = sorted(f for f in os.listdir(a.out) if f.lower().endswith(".png")) if a.all else \
            sorted(f for f in os.listdir(a.ref) if f.lower().endswith(".png"))
        n = 0
        for f in names:
            src = os.path.join(a.out, f)
            if os.path.exists(src):
                shutil.copy2(src, os.path.join(a.ref, f))
                n += 1
        print("%d reference image(s) updated in %s" % (n, a.ref))
        return 0

    if not os.path.isdir(a.ref):
        print("No reference folder %s - make one with --update --all after a good run." % a.ref)
        return 1
    refs = sorted(f for f in os.listdir(a.ref) if f.lower().endswith(".png"))
    diff_dir = os.path.join(a.out, "regress_diff")
    rows, failed, missing = [], 0, 0
    for f in refs:
        out_path = os.path.join(a.out, f)
        if not os.path.exists(out_path):
            rows.append((float("inf"), f, "MISSING", "", "", ""))
            missing += 1
            continue
        r, o = load(os.path.join(a.ref, f)), load(out_path)
        if r.shape != o.shape:
            rows.append((float("inf"), f, "SIZE", "%dx%d vs %dx%d" % (r.shape[1], r.shape[0], o.shape[1], o.shape[0]), "", ""))
            failed += 1
            continue
        d = np.abs(o - r)
        mean = float(d.mean())
        changed = 100.0 * float((d.max(axis=2) > a.level).mean())
        mx = int(d.max())
        ok = mean <= a.mean and changed <= a.changed
        if not ok:
            failed += 1
            os.makedirs(diff_dir, exist_ok=True)
            Image.fromarray(np.clip(d * 8, 0, 255).astype(np.uint8)).save(os.path.join(diff_dir, f))
        rows.append((mean if ok else 1e9 + mean, f, "ok" if ok else "FAIL", "%.2f" % mean, "%.2f%%" % changed, str(mx)))
    rows.sort(key=lambda t: -t[0])
    new = sorted(f for f in os.listdir(a.out) if f.lower().endswith(".png") and f not in refs)

    lines = ["# Image regression report", "",
             "References: `%s`  Output: `%s`" % (a.ref, a.out), "",
             "Pass: mean difference <= %.2f levels and <= %.2f%% of pixels changed by more than %g levels." % (a.mean, a.changed, a.level), "",
             "%d image(s): %d passed, %d failed, %d missing." % (len(refs), len(refs) - failed - missing, failed, missing), "",
             "| Image | Result | Mean diff | Pixels changed | Max diff |", "|---|---|---|---|---|"]
    for _, f, res, mean, ch, mx in rows:
        lines.append("| %s | %s | %s | %s | %s |" % (f, res, mean, ch, mx))
    if new:
        lines += ["", "Images in output/ with no reference (not checked): " + ", ".join(new)]
    report = os.path.join(a.out, "regress_report.md")
    with open(report, "w") as fh:
        fh.write("\n".join(lines) + "\n")
    print("%d image(s): %d passed, %d failed, %d missing - %s" % (len(refs), len(refs) - failed - missing, failed, missing, report))
    return 1 if failed or missing else 0


if __name__ == "__main__":
    sys.exit(main())
