# Compares output/wff/0_* (one-kernel) with 1_* (wavefront) from
# wavefront_features.ms: mean per channel, mean |difference| and the share
# of pixels more than 16 levels apart (PNG) or 5% of the image mean (HDR).
import glob, os, sys
import numpy as np
from PIL import Image
sys.path.insert(0, os.path.join(os.path.expanduser('~'), 'bin'))

def load(p):
    if p.lower().endswith('.hdr'):
        import hdrmean
        return np.asarray(hdrmean.readhdr(p), float)
    return np.asarray(Image.open(p).convert('RGB'), float)

d = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'output', 'wff')
for a in sorted(glob.glob(os.path.join(d, '0_*'))):
    b = os.path.join(d, '1_' + os.path.basename(a)[2:])
    if not os.path.exists(b):
        print('%-26s missing wavefront image' % os.path.basename(a)[2:]); continue
    x, y = load(a), load(b)
    if x is None or y is None or x.shape != y.shape:
        print('%-26s cannot compare' % os.path.basename(a)[2:]); continue
    diff = np.abs(x - y)
    lim = 16.0 if a.endswith('.png') else 0.05 * max(x.mean(), 1e-6)
    print('%-26s means %s / %s  mean|d| %.4g  far %.3f%%' % (os.path.basename(a)[2:],
          np.round(x.mean((0, 1)), 3), np.round(y.mean((0, 1)), 3), diff.mean(), (diff.max(2) > lim).mean() * 100))
