"""Create the bundled PNG materials once. The C++ application loads these files.

Optional regeneration: Python + numpy + Pillow. No Python is needed to run the lab.
All patterns are original and periodic, so VK_SAMPLER_ADDRESS_MODE_REPEAT is seamless.
"""
from pathlib import Path
import numpy as np
from PIL import Image

OUT = Path(__file__).resolve().parents[1] / "assets"
OUT.mkdir(exist_ok=True)
N = 512
y, x = np.mgrid[:N, :N]
u, v = x / N, y / N
rng = np.random.default_rng(12)


def save(name, rgb):
    data = np.clip(rgb, 0, 255).astype(np.uint8)
    if data.ndim == 2:
        data = np.repeat(data[..., None], 3, axis=2)
    Image.fromarray(data, "RGB").save(OUT / name)


def perlin(cells, seed):
    """Periodic gradient Perlin noise, with quintic interpolation."""
    angles = np.random.default_rng(seed).uniform(0, 2 * np.pi, (cells, cells))
    gradients = np.stack((np.cos(angles), np.sin(angles)), axis=-1)
    px, py = u * cells, v * cells
    ix, iy = np.floor(px).astype(int), np.floor(py).astype(int)
    fx, fy = px - ix, py - iy
    fade = lambda t: t**3 * (t * (t * 6 - 15) + 10)
    dot = lambda dx, dy: (gradients[(iy + dy) % cells, (ix + dx) % cells]
                         * np.stack((fx - dx, fy - dy), axis=-1)).sum(axis=-1)
    a = dot(0, 0) * (1 - fade(fx)) + dot(1, 0) * fade(fx)
    b = dot(0, 1) * (1 - fade(fx)) + dot(1, 1) * fade(fx)
    return a * (1 - fade(fy)) + b * fade(fy)


# Metal panels: bright cyan traces, patterned specular mask and emissive traces.
gx, gy = x % 128, y % 128
seam = (gx < 5) | (gy < 5)
trace = ((abs(gx - 32) < 3) & (gy > 18) & (gy < 98)) | \
        ((abs(gy - 96) < 3) & (gx > 30) & (gx < 110))
pad = ((gx - 32)**2 + (gy - 24)**2 < 8**2) | \
      ((gx - 104)**2 + (gy - 96)**2 < 8**2)
glow = trace | pad
metal = np.zeros((N, N, 3)) + [48, 67, 85]
metal += (4 * np.sin(x * 1.7) + rng.uniform(-2, 2, (N, N)))[..., None]
metal[seam] = [10, 17, 23]
metal[glow] = [15, 150, 175]
save("circuit_albedo.png", metal)
save("circuit_specular.png", np.where(seam | glow, 0, 220))
save("circuit_emissive.png", glow[..., None] * np.array([5, 205, 255]))

# Glazed terracotta: specular tiles separated by matte grout; no emissive map.
grout = (x % 128 < 9) | (y % 128 < 9)
tile = ((x // 128 + y // 128) % 2)[..., None]
ceramic = np.array([188, 105, 63]) + tile * np.array([33, 23, 17])
ceramic = ceramic + (2.5 * np.sin(x * .13) * np.cos(y * .17))[..., None]
ceramic[grout] = [44, 38, 34]
save("ceramic_albedo.png", ceramic)
save("ceramic_specular.png", np.where(grout, 0, 200))

# Fabric deliberately has neither specular nor emissive map: black fallback demo.
checks = ((x // 64 + y // 64) % 2)[..., None]
weave = (np.sin(x * np.pi / 2) + np.cos(y * np.pi / 2))[..., None] * 6
save("fabric_albedo.png", np.array([38, 102, 117]) + checks * np.array([85, 64, 30]) + weave)

# Lava: a periodic multi-octave Perlin field drives the glowing veins.
noise = sum(perlin(c, 100 + c) / (2**i) for i, c in enumerate((4, 8, 16, 32)))
veins = np.clip((.10 - np.abs(noise)) / .10, 0, 1)**2
rock = 30 + 16 * noise
lava = np.repeat(rock[..., None], 3, axis=2) + veins[..., None] * np.array([145, 30, 4])
save("lava_albedo.png", lava)
save("lava_emissive.png", veins[..., None] * np.array([255, 92, 8]))
Image.new("RGBA", (1, 1), (0, 0, 0, 255)).save(OUT / "black.png")
print(f"Created {len(list(OUT.glob('*.png')))} PNG files in {OUT}")
