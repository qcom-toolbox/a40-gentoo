#!/usr/bin/env python3
"""Turn a frame from a40-cam-raw.py into a PNG (run on any machine with numpy + Pillow).

The CSIS VC0 DMA stores the S5K2P6's RAW10 unpacked as 16-bit little-endian,
Bayer order GRBG, black level 64. This does the simplest possible processing:
black level, 2x2 Bayer cell -> one RGB pixel (half resolution), grey-world
white balance, and a 2.2 gamma.

Usage: a40-cam-raw2png.py frame.raw out.png [width height]
"""
import sys
import numpy as np
from PIL import Image

src, dst = sys.argv[1], sys.argv[2]
W, H = (int(sys.argv[3]), int(sys.argv[4])) if len(sys.argv) > 4 else (1152, 864)
raw = np.fromfile(src, dtype="<u2")[:W * H].reshape(H, W).astype(np.float32)
raw = np.clip(raw - 64, 0, None)                      # black level
G1, R, B, G2 = raw[0::2, 0::2], raw[0::2, 1::2], raw[1::2, 0::2], raw[1::2, 1::2]   # GRBG
G = (G1 + G2) / 2
R *= G.mean() / max(R.mean(), 1e-6)                   # grey-world white balance
B *= G.mean() / max(B.mean(), 1e-6)
rgb = np.dstack([R, G, B])
rgb = np.clip(rgb / max(np.percentile(rgb, 99.5), 1e-6), 0, 1) ** (1 / 2.2)
Image.fromarray((rgb * 255).astype(np.uint8)).save(dst)
print("%s: %dx%d RGB" % (dst, W // 2, H // 2))
