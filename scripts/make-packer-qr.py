#!/usr/bin/env python3
"""Makes launcher/ui/qr-packer.png from packerSite in src/native_launcher/release.h.

usage: make-packer-qr.py EMBLEM_PNG   (needs segno and Pillow)
Run it again when that address changes. The address is also written into the
picture as text, so the launcher tests notice a code that was not made again.
"""
import pathlib
import re
import sys

import segno
from PIL import Image, ImageDraw
from PIL.PngImagePlugin import PngInfo

ROOT = pathlib.Path(__file__).resolve().parent.parent
WINE = (94, 6, 17)        # darkest emblem tone: dark modules
RUBY = (196, 18, 44)      # finder rings
PAPER = (255, 255, 255)
S = 24                    # pixels per module (supersampled, scaled down at the end)
QUIET = 3                 # modules of white border


def build(url, emblem):
    qr = segno.make(url, error='h', boost_error=False)
    n = qr.symbol_size(border=0)[0]
    m = [[bool(v) for v in row] for row in qr.matrix]
    size = (n + 2 * QUIET) * S
    img = Image.new('RGB', (size, size), PAPER)

    # Emblem behind the code, lightened so it reads as a tint: modules on top
    # keep their contrast. Covers the middle ~70% of the code.
    em = Image.open(emblem).convert('RGBA')
    ew = int(n * S * 0.80)
    em = em.resize((ew, int(ew * em.height / em.width)), Image.LANCZOS)
    tint = Image.new('RGBA', em.size, (255, 255, 255, 0))
    lighter = Image.blend(em, Image.new('RGBA', em.size, (255, 255, 255, 255)), 0.30)
    lighter.putalpha(em.getchannel('A'))
    tint.alpha_composite(lighter)
    ox = (size - em.width) // 2
    oy = (size - em.height) // 2
    img.paste(tint, (ox, oy), tint)
    alpha = Image.new('L', img.size, 0)
    alpha.paste(em.getchannel('A'), (ox, oy))

    d = ImageDraw.Draw(img)
    finder = lambda r, c: (r < 7 and c < 7) or (r < 7 and c >= n - 7) or (r >= n - 7 and c < 7)
    for r in range(n):
        for c in range(n):
            if finder(r, c):
                continue
            x0, y0 = (c + QUIET) * S, (r + QUIET) * S
            cx, cy = x0 + S / 2, y0 + S / 2
            inside = alpha.getpixel((int(cx), int(cy))) > 128
            if m[r][c]:
                # Dark module: full round dot outside the emblem, slightly
                # smaller over it so the artwork shows between dots.
                rad = S * (0.36 if inside else 0.46)
                col = WINE
                d.ellipse((cx - rad, cy - rad, cx + rad, cy + rad), fill=col)
            elif inside:
                # Light module over the emblem: a white centre keeps it light
                # for the scanner.
                rad = S * 0.26
                d.ellipse((cx - rad, cy - rad, cx + rad, cy + rad), fill=PAPER)

    # Finder eyes: rounded ruby ring, wine centre.
    for (r, c) in ((0, 0), (0, n - 7), (n - 7, 0)):
        x0, y0 = (c + QUIET) * S, (r + QUIET) * S
        d.rounded_rectangle((x0, y0, x0 + 7 * S - 1, y0 + 7 * S - 1), radius=int(S * 2.2), fill=RUBY)
        d.rounded_rectangle((x0 + S, y0 + S, x0 + 6 * S - 1, y0 + 6 * S - 1), radius=int(S * 1.6), fill=PAPER)
        d.rounded_rectangle((x0 + 2 * S, y0 + 2 * S, x0 + 5 * S - 1, y0 + 5 * S - 1), radius=int(S * 1.0), fill=WINE)

    # Rounded card corners (transparent outside) so it sits on dark UI.
    mask = Image.new('L', img.size, 0)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, size - 1, size - 1), radius=int(S * 2.5), fill=255)
    out = img.convert('RGBA')
    out.putalpha(mask)
    return out


if __name__ == '__main__':
    url = re.search(r'packerSite = "([^"]+)"', (ROOT / 'src/native_launcher/release.h').read_text()).group(1)
    text = PngInfo()
    text.add_text('url', url)
    build(url, sys.argv[1]).resize((172, 172), Image.LANCZOS).save(ROOT / 'launcher/ui/qr-packer.png', pnginfo=text)
    print(url)
