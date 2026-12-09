# GPU Render / mental ray (final gather) on the grey box of mrfg_view.ms.
# The box is where the mental ray render without final gather is black.
# Usage: python mrfg_compare.py <output dir> [tag ...]
import sys, numpy as np
sys.path.insert(0, __import__('os').path.dirname(__file__))
from hdr_read import read_hdr
out = sys.argv[1]
for tag in sys.argv[2:] or ['']:
    s = '_' + tag if tag else ''
    nofg = read_hdr(f'{out}/mrfg_mr_nofg{s}.hdr'); fg = read_hdr(f'{out}/mrfg_mr_fg{s}.hdr'); g = read_hdr(f'{out}/mrfg_gpu{s}.hdr')
    box = (nofg.sum(2) < 0.03) & (g.sum(2) > 0.05) & (fg.sum(2) > 0.05)
    r = g[box] / fg[box]
    lum = fg[box].sum(1)
    lo, hi = np.percentile(lum, [33, 67])
    parts = [('dark', lum < lo), ('mid', (lum >= lo) & (lum < hi)), ('bright', lum >= hi)]
    print(f'{tag or "-":8s} px {box.sum():5d}  gpu/mr median ' + ' '.join(f'{v:.3f}' for v in np.median(r, 0)) +
          '  by brightness ' + '  '.join(f'{n} {np.median(r[m].mean(1)):.3f}' for n, m in parts))
