"""Tiles on the GPU against Scanline (tiles_gpu.ms images): share of pixels
that differ by more than 3/255 and the mean difference, per case and view.
Usage: python tiles_compare.py [output folder] [gpu image folder] [case ...]"""
import sys, os
import numpy as np
from PIL import Image
d = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), '..', 'output')
g = sys.argv[2] if len(sys.argv) > 2 else d
for case in sys.argv[3:] or ('default', 'rand', 'fine', 'rowedit', 'rough', 'tiling'):
    out = []
    for view in ('full', 'close'):
        try:
            s = np.asarray(Image.open(os.path.join(d, 'tilesgpu_scan_%s_%s.tga' % (case, view))).convert('RGB')).astype(float)
            q = np.asarray(Image.open(os.path.join(g, 'tilesgpu_gpu_%s_%s.tga' % (case, view))).convert('RGB')).astype(float)
        except OSError:
            out.append('%s: missing' % view); continue
        diff = np.abs(s - q).max(2)
        out.append('%s: %5.2f%% of pixels differ, mean %.2f' % (view, 100 * (diff > 3).mean(), np.abs(s - q).mean()))
    print('%-8s %s' % (case, ' | '.join(out)))
