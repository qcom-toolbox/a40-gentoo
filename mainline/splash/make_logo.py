#!/usr/bin/env python3
# Build the A40 "Powered by gentoo" splash from the stock logo.jpg (param partition)
# and the Gentoo signet: python3 make_logo.py logo.jpg gentoo-signet.png out.jpg 95232 [font index] [knox text]
# With SPLASH_PNG=splash.png it also writes the lossless image for splash2c.py.
import io, sys
from PIL import Image, ImageDraw, ImageFont
src, signet_path, out, limit = sys.argv[1], sys.argv[2], sys.argv[3], int(sys.argv[4])
im = Image.open(src).convert("RGB")
W, H = im.size
# measure the original "Powered by" + "android" block (white/green pixels below y=2000)
px = im.load()
def bbox(y0, y1):
    xs, ys = [], []
    for y in range(y0, y1):
        for x in range(W):
            r, g, b = px[x, y]
            if r + g + b > 120:
                xs.append(x); ys.append(y)
    return min(xs), min(ys), max(xs), max(ys)
blk = bbox(2000, 2250)
pow_bb = bbox(2000, 2085)                       # "Powered by"
and_bb = bbox(2086, 2250)                       # "android" + robot
print("block", blk, "powered", pow_bb, "android", and_bb)
powered = im.crop((pow_bb[0] - 4, pow_bb[1] - 4, pow_bb[2] + 5, pow_bb[3] + 5))

# "Secured by Knox" -> the user's line: same right edge and baseline, starting
# at the left edge of "Galaxy"
knox_bb = bbox(1160, 1250)
knox_base = bbox(1160, 1250)[3]
xs = [x for x in range(800, W) for y in range(1160, 1250) if sum(px[x, y]) > 120]
knox_right = max(xs)
# baseline: bottom of the "K" of Knox (no descender), first lit column of the word
sx = min(x for x in range(570, 620) for y in range(1160, 1250) if sum(px[x, y]) > 120)  # "S" of Secured
knox_base = max(y for y in range(1160, 1250) for x in range(sx, sx + 18) if sum(px[x, y]) > 120)
galaxy_left = bbox(990, 1130)[0]
print("knox", knox_bb, "baseline", knox_base, "right", knox_right, "galaxy left", galaxy_left)
ImageDraw.Draw(im).rectangle((0, 1160, W, 1250), fill=(0, 0, 0))
KNOX = sys.argv[6] if len(sys.argv) > 6 else "Not secured by knox that's not a thing anymore."
ks = 10
while True:
    kf = ImageFont.truetype("/System/Library/Fonts/Avenir Next.ttc", ks + 1, index=2)  # Demi Bold, like Samsung One
    if kf.getlength(KNOX) > knox_right - galaxy_left:
        break
    ks += 1
kf = ImageFont.truetype("/System/Library/Fonts/Avenir Next.ttc", ks, index=2)
ImageDraw.Draw(im).text((knox_right, knox_base), KNOX, font=kf, fill=(255, 255, 255), anchor="rs")
print("knox text size", ks)
ImageDraw.Draw(im).rectangle((0, 2000, W, 2250), fill=(0, 0, 0))

word_h = and_bb[3] - and_bb[1]                  # height of the old wordmark row (with robot)
font = ImageFont.truetype("/System/Library/Fonts/Avenir Next.ttc", 10, index=int(sys.argv[5]) if len(sys.argv) > 5 else 5)  # Avenir Next Medium
# size the font so that the x-height row matches the old "android" letters
size = 10
while True:
    font = ImageFont.truetype("/System/Library/Fonts/Avenir Next.ttc", size, index=int(sys.argv[5]) if len(sys.argv) > 5 else 5)
    ob = font.getbbox("o", anchor="ls")
    if (ob[3] - ob[1]) >= 41:                   # x-height of Samsung's "android" lettering
        break
    size += 1
text = "gentoo"
tb = font.getbbox(text)
tw, th = tb[2] - tb[0], tb[3] - tb[1]
sig = Image.open(signet_path).convert("RGBA")
sh = word_h + 2                             # as tall as the old robot
sig = sig.resize((int(sig.width * sh / sig.height), sh), Image.LANCZOS)
gap = int(word_h * 0.35)
total = tw + gap + sig.width
x0 = (W - total) // 2
y_text = and_bb[1]
d = ImageDraw.Draw(im)
d.text((x0 - tb[0], and_bb[3]), text, font=font, fill=(255, 255, 255), anchor="ls")
im.paste(sig, (x0 + tw + gap, and_bb[3] - sh + 2), sig)
im.paste(powered, (x0 - 4, pow_bb[1] - 4))
import os
if os.environ.get("SPLASH_PNG"):
    im.save(os.environ["SPLASH_PNG"]); print("png", os.environ["SPLASH_PNG"])
orig = open(src, "rb").read()
def segments(d):
    i, out = 2, []
    while d[i] == 0xff and d[i + 1] != 0xda:
        L = int.from_bytes(d[i + 2:i + 4], "big"); out.append((d[i + 1], d[i:i + 2 + L])); i += 2 + L
    return out, i
oseg, _ = segments(orig)
app = b"".join(b for m, b in oseg if 0xe0 <= m <= 0xef)          # Exif, Ducky, XMP, Adobe
for q in range(95, 20, -1):
    buf = io.BytesIO()
    im.save(buf, "JPEG", quality=q, optimize=True, progressive=False, subsampling="4:4:4")
    d = buf.getvalue()
    nseg, start = segments(d)
    body = b"".join(b for m, b in nseg if not (0xe0 <= m <= 0xef)) + d[start:]
    jpg = b"\xff\xd8" + app + body
    if len(jpg) <= limit:
        jpg += bytes(limit - len(jpg))                               # after EOI, ignored by decoders
        open(out, "wb").write(jpg)
        print("saved", out, "quality", q, "jpeg bytes", len(jpg.rstrip(bytes(1))), "padded to", len(jpg))
        break
else:
    sys.exit("could not fit")
