"""Makes GPU Render's own test textures, so the tests need no third-party files.

Everything here is generated from scratch by this script and dedicated to
the public domain (CC0 1.0): https://creativecommons.org/publicdomain/zero/1.0/

    python make_assets.py            writes, next to this script:
      brick01.jpg    1024 x 1024 brick wall colour (staggered bricks, mortar, colour variation)
      brick01n.jpg   its tangent-space normal map (bricks raised, mortar recessed, rough faces)
      brick01b.jpg   its height map (white = high), for bump
      sky.hdr        2048 x 1024 equirectangular HDR sky (Radiance RGBE): blue gradient,
                     soft clouds, a sun about 40 degrees up (peak about 2000 x the sky)

The tests point GR_TEX_DIR at this folder and GR_HDR_FILE at sky.hdr (see
tests/config.example.ms). The same seed always gives the same files.
"""
import os
import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
rng = np.random.default_rng(20261204)


def value_noise(h, w, cell, octaves=4):
    """Tileable fractal value noise in [0, 1]."""
    out = np.zeros((h, w))
    amp, total = 1.0, 0.0
    for o in range(octaves):
        c = max(1, cell >> o)
        gh, gw = h // c, w // c
        grid = rng.random((gh, gw))
        y = np.arange(h) / c
        x = np.arange(w) / c
        y0 = np.floor(y).astype(int) % gh
        x0 = np.floor(x).astype(int) % gw
        y1, x1 = (y0 + 1) % gh, (x0 + 1) % gw
        fy = (y - np.floor(y))[:, None]
        fx = (x - np.floor(x))[None, :]
        fy = fy * fy * (3 - 2 * fy)
        fx = fx * fx * (3 - 2 * fx)
        a = grid[y0][:, x0]
        b = grid[y0][:, x1]
        c_ = grid[y1][:, x0]
        d = grid[y1][:, x1]
        out += amp * ((a * (1 - fx) + b * fx) * (1 - fy) + (c_ * (1 - fx) + d * fx) * fy)
        total += amp
        amp *= 0.5
    return out / total


def bricks(size=1024, rows=16, cols=8, mortar=0.06):
    """Height (0 mortar .. 1 brick face) and a per-brick id, tileable."""
    y = (np.arange(size) + 0.5) / size * rows
    x = (np.arange(size) + 0.5) / size * cols
    Y, X = np.meshgrid(y, x, indexing="ij")
    row = np.floor(Y).astype(int)
    Xs = X + 0.5 * (row % 2)                      # staggered rows
    col = np.floor(Xs).astype(int) % cols
    fy = Y - np.floor(Y)
    fx = Xs - np.floor(Xs)
    m = mortar * rows / cols                       # same mortar width in both directions
    edge = np.minimum(np.minimum(fx, 1 - fx) / m, np.minimum(fy, 1 - fy) / mortar)
    height = np.clip((edge - 0.5) * 2.0, 0, 1)
    height = height * height * (3 - 2 * height)   # rounded brick edges
    return height, row * cols + col


def make_bricks():
    size = 1024
    height, bid = bricks(size)
    n_bricks = bid.max() + 1
    tint = rng.normal(0, 1, (n_bricks, 3))
    base = np.array([0.55, 0.24, 0.16])
    brick_col = base[None, None, :] * (1 + 0.12 * tint[bid])
    grain = value_noise(size, size, 64, 5)
    fine = value_noise(size, size, 8, 3)
    brick_col *= (0.8 + 0.4 * grain)[..., None] * (0.9 + 0.2 * fine)[..., None]
    mortar_col = np.array([0.62, 0.60, 0.56])[None, None, :] * (0.85 + 0.3 * fine)[..., None]
    w = height[..., None]
    col = brick_col * w + mortar_col * (1 - w)
    srgb = np.clip(col, 0, 1) ** (1 / 2.2)
    Image.fromarray((srgb * 255 + 0.5).astype(np.uint8)).save(os.path.join(HERE, "brick01.jpg"), quality=92)

    h = 0.75 * height + 0.15 * grain * height + 0.1 * fine
    Image.fromarray((np.clip(h, 0, 1) * 255 + 0.5).astype(np.uint8)).save(os.path.join(HERE, "brick01b.jpg"), quality=95)
    # Normal map (tangent space, +Y up as in Max / OpenGL): from the height's slopes.
    strength = 6.0
    dx = (np.roll(h, -1, axis=1) - np.roll(h, 1, axis=1)) * 0.5 * strength
    dy = (np.roll(h, -1, axis=0) - np.roll(h, 1, axis=0)) * 0.5 * strength
    n = np.stack([-dx, dy, np.ones_like(h)], axis=-1)
    n /= np.linalg.norm(n, axis=-1, keepdims=True)
    Image.fromarray(((n * 0.5 + 0.5) * 255 + 0.5).astype(np.uint8)).save(os.path.join(HERE, "brick01n.jpg"), quality=95)


def write_hdr(path, rgb):
    """Radiance RGBE, flat (uncompressed) scanlines."""
    h, w, _ = rgb.shape
    m = rgb.max(axis=-1)
    e = np.zeros(m.shape, dtype=np.int32)
    mant = np.zeros(m.shape)
    nz = m > 1e-32
    mant[nz], e[nz] = np.frexp(m[nz])
    scale = np.zeros(m.shape)
    scale[nz] = mant[nz] * 256.0 / m[nz]
    rgbe = np.zeros((h, w, 4), dtype=np.uint8)
    rgbe[..., :3] = np.clip(rgb * scale[..., None], 0, 255).astype(np.uint8)
    rgbe[..., 3] = np.where(nz, e + 128, 0).astype(np.uint8)
    with open(path, "wb") as f:
        f.write(b"#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n")
        f.write(("-Y %d +X %d\n" % (h, w)).encode())
        f.write(rgbe.tobytes())


def make_sky():
    w, h = 2048, 1024
    v = (np.arange(h) + 0.5) / h                     # 0 = top
    u = (np.arange(w) + 0.5) / w
    elev = (0.5 - v) * np.pi                          # +pi/2 up
    azim = u * 2 * np.pi
    E, A = np.meshgrid(elev, azim, indexing="ij")
    up = np.clip(np.sin(E), 0, 1)
    zenith = np.array([0.18, 0.32, 0.75])
    horizon = np.array([0.75, 0.82, 0.95])
    t = up[..., None] ** 0.5
    sky = horizon * (1 - t) + zenith * t
    ground = np.array([0.20, 0.18, 0.15])
    sky = np.where((E < 0)[..., None], ground * (0.6 + 0.4 * np.exp(E * 4))[..., None], sky)
    clouds = value_noise(h, w, 128, 5)
    cover = np.clip((clouds - 0.55) * 4, 0, 1) * (E > 0.03)
    sky = sky * (1 - cover[..., None] * 0.8) + 1.1 * cover[..., None]
    # Sun: 40 degrees up, azimuth 135 degrees; a disc and a glow.
    se, sa = np.radians(40), np.radians(135)
    sd = np.array([np.cos(se) * np.cos(sa), np.cos(se) * np.sin(sa), np.sin(se)])
    d = np.stack([np.cos(E) * np.cos(A), np.cos(E) * np.sin(A), np.sin(E)], axis=-1)
    cosang = np.clip(d @ sd, -1, 1)
    ang = np.arccos(cosang)
    sun = 2000.0 * (ang < np.radians(0.6)) + 8.0 * np.exp(-ang / np.radians(4))
    sky = sky + sun[..., None] * np.array([1.0, 0.95, 0.85])
    write_hdr(os.path.join(HERE, "sky.hdr"), sky.astype(np.float64))


if __name__ == "__main__":
    make_bricks()
    make_sky()
    print("written to", HERE)
