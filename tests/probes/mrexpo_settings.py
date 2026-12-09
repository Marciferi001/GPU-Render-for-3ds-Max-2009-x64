# Compares output/mrx_<case>_mr.png with _gpu.png (mrexpo_settings.ms):
# mean colour of the image and of its corners (vignetting).
import sys, numpy as np
from PIL import Image
out = sys.argv[1] if len(sys.argv) > 1 else 'output'
for case in ['default', 'sat05', 'sat15', 'vig2', 'vig5', 'vig10', 'unitless', 'wp4000']:
    try:
        a = np.asarray(Image.open(f'{out}/mrx_{case}_mr.png').convert('RGB'), float)
        b = np.asarray(Image.open(f'{out}/mrx_{case}_gpu.png').convert('RGB'), float)
    except FileNotFoundError:
        continue
    h, w, _ = a.shape
    lo = slice(h * 2 // 3, h)
    corner = lambda x: np.concatenate([x[lo, :w // 8].reshape(-1, 3), x[lo, -w // 8:].reshape(-1, 3)]).mean(0)
    centre = lambda x: x[lo, w * 7 // 16:w * 9 // 16].reshape(-1, 3).mean(0)
    print(f'{case:9s} mean mr {a.reshape(-1,3).mean(0).round(1)} gpu {b.reshape(-1,3).mean(0).round(1)}'
          f'  corner/centre mr {(corner(a).mean()/centre(a).mean()):.3f} gpu {(corner(b).mean()/centre(b).mean()):.3f}')
