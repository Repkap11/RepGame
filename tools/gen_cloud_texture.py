#!/usr/bin/env python3
"""Generate bitmaps/sky_clouds.png — the tiling noise behind the procedural
sky's 2D cloud plane (sky_glsl.hpp step 6, docs/weather.md "Clouds").

Each channel is white noise band-limited in the frequency domain, so it is
periodic over the 512x512 tile by construction (no seams to blend):

  R: large cloud shapes — fbm of a few octaves, ~4-6 blobs across the tile
  G: fine detail — fbm, ~16-24 cells across; scrolls at its own speed so
     shapes deform as they drift
  B: very low frequency "bank" field (1-2 cells) — shifts the coverage
     threshold regionally so cloud fields thicken and thin over time
  A: 255

Every channel is normalised to mean ~0.5 with a soft contrast curve; the
shader's coverage threshold (u_CloudCover) assumes that range. Run once
after editing; the output is a committed binary asset.
"""
import os
import numpy as np
from PIL import Image

ROOT = os.path.join(os.path.dirname(__file__), "..")
SEED = 20261219
N = 512


def band_noise(rng, lo, hi, slope):
    """Periodic noise with energy in integer frequencies [lo, hi] (cycles per
    tile), 1/f^slope amplitude inside the band so it reads as fbm (slope
    ~1.5+ keeps the low octaves dominant in 2D)."""
    white = rng.standard_normal((N, N))
    spec = np.fft.fft2(white)
    f = np.fft.fftfreq(N) * N
    fx, fy = np.meshgrid(f, f)
    r = np.sqrt(fx * fx + fy * fy)
    amp = np.where((r >= lo) & (r <= hi), np.maximum(r, 1.0) ** -slope, 0.0)
    # Soft band edges avoid ringing.
    amp *= np.clip((r - lo + 1.0), 0.0, 1.0) * np.clip((hi - r + 1.0), 0.0, 1.0)
    out = np.real(np.fft.ifft2(spec * amp))
    return out


def normalise(x):
    """Mean 0.5, ~3 sigma to [0, 1], then a gentle smoothstep contrast."""
    x = (x - x.mean()) / (x.std() * 6.0) + 0.5
    x = np.clip(x, 0.0, 1.0)
    return x * x * (3.0 - 2.0 * x) * 0.5 + x * 0.5


def main():
    rng = np.random.default_rng(SEED)
    shapes = band_noise(rng, 2, 16, 2.0)
    detail = band_noise(rng, 6, 36, 1.6)
    bank = band_noise(rng, 1, 2.5, 0.0)
    out = np.zeros((N, N, 4), dtype=np.uint8)
    for i, ch in enumerate((shapes, detail, bank)):
        out[..., i] = np.clip(normalise(ch) * 255.0 + 0.5, 0, 255).astype(np.uint8)
    out[..., 3] = 255
    Image.fromarray(out).save(os.path.join(ROOT, "bitmaps/sky_clouds.png"))
    rgb = out[..., :3].reshape(-1, 3)
    print("sky_clouds %dx%d mean:" % (N, N), rgb.mean(0).round(1), "std:", rgb.std(0).round(1))


main()
