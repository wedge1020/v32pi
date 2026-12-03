#!/usr/bin/env python3
# Compare a full-screen macOS screenshot of the DesktopEmulator with a v32pi frame dump.
#   compare_shots.py SCREENSHOT.png frame_00259.ppm
# The screenshot is resized to 640x360 (nearest: the emulator stretches 640x360 over the whole screen) and the
# v32pi frame is converted from sRGB to Display P3, the profile macOS puts on the screenshot.
# Prints how many lit pixels differ by more than 3 levels.  Needs numpy and Pillow.
import sys
import numpy as np
from PIL import Image

def lin(c): c = c / 255.0; return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)
def enc(l): l = np.clip(l, 0, 1); return np.where(l <= 0.0031308, l * 12.92, 1.055 * l ** (1 / 2.4) - 0.055) * 255
M = np.array([[0.8225, 0.1774, 0.0], [0.0332, 0.9669, 0.0], [0.0171, 0.0724, 0.9108]])   # linear sRGB -> linear P3

def ppm(p):
    d = open(p, 'rb').read().split(b'\n', 3)
    return np.frombuffer(d[3], np.uint8).reshape(360, 640, 3)

shot = np.asarray(Image.open(sys.argv[1]).convert('RGB').resize((640, 360), Image.NEAREST)).astype(float)
mine = ppm(sys.argv[2])
d = np.abs(shot - enc(lin(mine.astype(float)) @ M.T)).max(axis=2)
lit = mine.max(axis=2) > 60
sil = ((shot.max(axis=2) > 60) != lit).sum()
print('lit pixels %d, silhouette differences %d, colour differences >3: %d (max %.1f)' % (lit.sum(), sil, (d[lit] > 3).sum(), d[lit].max()))
