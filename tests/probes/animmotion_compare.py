"""Compares the animmotion.ms renders: low-sample animation (temporal filter)
and low-sample single frames against the many-sample reference.
Usage: python animmotion_compare.py [output folder] [tag, e.g. _fast]"""
import sys, os
import numpy as np, cv2

d = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), '..', 'output')
tag = sys.argv[2] if len(sys.argv) > 2 else ''
ld = lambda m, i: cv2.imread(os.path.join(d, 'animmotion%s_%s_%04d.hdr' % (tag, m, i)), cv2.IMREAD_UNCHANGED)[..., 1].astype(np.float64)

print('frame  region        anim: mean/ref  error | single: mean/ref  error   (error = RMS difference from the reference, % of its mean)')
for i in range(6):
    ref, an, on = ld('ref', i), ld('anim', i), ld('one', i)
    h, w = ref.shape
    gy, gx = np.gradient(cv2.GaussianBlur(ref, (5, 5), 0))
    edge = np.hypot(gx, gy) > 0.15 * np.percentile(ref, 95) / 5
    # where the reference changed since the previous frame (moving shadows, dimming)
    changed = np.zeros_like(edge) if i == 0 else np.abs(ref - ld('ref', i - 1)) > 0.1 * np.maximum(ref, 1e-3)
    regions = [('whole', np.ones_like(edge)), ('left third', np.s_[:, : w // 3]), ('right third', np.s_[:, 2 * w // 3:]),
               ('edges', edge), ('changed', changed)]
    for name, m in regions:
        r, a, o = ref[m], an[m], on[m]
        if r.size == 0 or r.mean() <= 0: continue
        e = lambda x: 100 * np.sqrt(((x - r) ** 2).mean()) / r.mean()
        print('%d      %-12s  %.3f  %5.1f%%        | %.3f  %5.1f%%' % (i, name, a.mean() / r.mean(), e(a), o.mean() / r.mean(), e(o)))
    # fine-grain noise on flat, unchanged areas (what the temporal filter is for)
    dil = lambda m: cv2.dilate(m.astype(np.uint8), np.ones((5, 5))) > 0
    flat = ~dil(edge) & ~dil(changed) & (ref > 0.05 * ref.max())
    if i > 0 and flat.any():
        hp = lambda x: 100 * (x - cv2.GaussianBlur(x, (7, 7), 0))[flat].std() / ref[flat].mean()
        print('%d      fine noise    anim %.2f%%  single %.2f%%  reference %.2f%%  (flat %d%% of the image)' % (i, hp(an), hp(on), hp(ref), 100 * flat.mean()))
