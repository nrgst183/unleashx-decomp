#!/usr/bin/env python3
"""Upscales the original UnleashX splash (UXSplash.jpg, 640x480) to a clean
1920x1080 PNG: the logo cropped out, the JPEG blocking smoothed, Lanczos
scaled, sharpened, and set on pure black.

  python tools/upscale_logo.py <UXSplash.jpg> [out.png] [--size 1920x1080]
"""
import argparse
import os

import numpy as np
from PIL import Image, ImageFilter

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# The logo in the 640x480 original, with a little black around it.
CROP = (44, 118, 598, 350)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('source')
    ap.add_argument('out', nargs='?',
                    default=os.path.join(ROOT, 'assets', 'logo', 'unleashx_logo_1920x1080.png'))
    ap.add_argument('--size', default='1920x1080')
    args = ap.parse_args()
    width, height = (int(v) for v in args.size.lower().split('x'))

    logo = Image.open(args.source).convert('RGB').crop(CROP)
    # The JPEG's 8x8 blocking, softened before it's magnified.
    logo = logo.filter(ImageFilter.GaussianBlur(0.55))
    # As tall, in the picture, as in the original (232 of 480 lines).
    scale = height * (CROP[3] - CROP[1]) / 480.0 / (CROP[3] - CROP[1])
    scale = min(scale, width * 0.95 / (CROP[2] - CROP[0]))
    big = logo.resize((round((CROP[2] - CROP[0]) * scale), round((CROP[3] - CROP[1]) * scale)), Image.LANCZOS)
    big = big.filter(ImageFilter.UnsharpMask(radius=2.2, percent=90, threshold=2))

    # The JPEG noise in the black: near-black goes to black, with a soft
    # ramp so the panels' dark edges stay.
    a = np.asarray(big).astype(np.float32)
    lum = a.max(axis=2)
    keep = np.clip((lum - 6.0) / 10.0, 0.0, 1.0)[..., None]
    a = a * keep
    big = Image.fromarray(np.clip(a, 0, 255).astype(np.uint8), 'RGB')

    canvas = Image.new('RGB', (width, height), (0, 0, 0))
    canvas.paste(big, ((width - big.width) // 2, (height - big.height) // 2))
    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    canvas.save(args.out, optimize=True)
    print('wrote', args.out, canvas.size, 'logo', big.size)


if __name__ == '__main__':
    main()
