"""SampleCloud Player app icon: a dark chassis (the Night theme's blue-grey) with a sample's
waveform in the editor's accent over a few piano keys, one of them played.

Usage: python tools/make_icon.py resources/icon [preview.png]  (needs Pillow)
Writes player.ico (Windows), player.icns (macOS) and player_1024.png. Same family as
SampleCloud Beats' icon (samplecloud-beats/tools/make_icon.py)."""
import math, sys
from PIL import Image, ImageDraw, ImageFilter, ImageChops

OUT = sys.argv[1]

ACCENT = 0x38BDF8   # Night: accent
ACCENT_HI = 0xBAE6FD


def hexc(h, a=255):
    return ((h >> 16) & 255, (h >> 8) & 255, h & 255, a)


def vgrad(w, h, top, bottom):
    g = Image.new("RGBA", (1, h))
    for y in range(h):
        t = y / max(1, h - 1)
        g.putpixel((0, y), tuple(int(top[i] + (bottom[i] - top[i]) * t) for i in range(4)))
    return g.resize((w, h))


def rmask(size, box, r):
    m = Image.new("L", size, 0)
    ImageDraw.Draw(m).rounded_rectangle(box, r, fill=255)
    return m


def paste_grad(img, box, r, top, bottom):
    x0, y0, x1, y1 = [int(round(v)) for v in box]
    g = vgrad(x1 - x0, y1 - y0, top, bottom)
    m = rmask((x1 - x0, y1 - y0), (0, 0, x1 - x0 - 1, y1 - y0 - 1), r)
    img.paste(g, (x0, y0), m)


def layer(W):
    return Image.new("RGBA", (W, W), (0, 0, 0, 0))


def render(S, small=False):
    """The icon drawn at 4x and taken down to S."""
    k = 4
    W = S * k
    img = layer(W)
    # the chassis: a rounded square with a margin and its own shadow (none at the smallest sizes)
    m = W * (0.0 if small else 0.085)
    r = (W - 2 * m) * 0.225
    if not small:
        sh = layer(W)
        ImageDraw.Draw(sh).rounded_rectangle((m, m + W * 0.012, W - m, W - m + W * 0.012), r, fill=(0, 0, 0, 150))
        img = Image.alpha_composite(img, sh.filter(ImageFilter.GaussianBlur(W * 0.018)))
    paste_grad(img, (m, m, W - m, W - m), r, hexc(0x2B313D), hexc(0x0D1015))
    rim = layer(W)
    ImageDraw.Draw(rim).rounded_rectangle((m, m, W - m, W - m), r, outline=(255, 255, 255, 34), width=max(1, int(W * 0.004)))
    fade = vgrad(W, W, (255, 255, 255, 255), (255, 255, 255, 0)).split()[3]
    rim.putalpha(ImageChops.multiply(rim.split()[3], fade))
    img = Image.alpha_composite(img, rim)

    inner = W - 2 * m
    side = inner * (0.15 if not small else 0.11)
    x0, x1 = m + side, W - m - side

    # the sample: a struck sound's waveform, loud at the start and dying away, with a glow
    wy = m + inner * (0.33 if not small else 0.30)
    amp_max = inner * (0.17 if not small else 0.19)
    n = 15 if S >= 64 else (9 if S >= 32 else 6)
    wave = layer(W)
    wd = ImageDraw.Draw(wave)
    bw = (x1 - x0) / (n * 1.75)
    for i in range(n):
        t = i / (n - 1)
        amp = amp_max * math.exp(-t * 2.2) * (0.62 + 0.38 * abs(math.sin(i * 1.9 + 0.4)))
        amp = max(amp, inner * 0.018)
        bx = x0 + (x1 - x0 - bw) * t
        wd.rounded_rectangle((bx, wy - amp, bx + bw, wy + amp), bw / 2, fill=hexc(ACCENT))
    glow = wave.filter(ImageFilter.GaussianBlur(W * 0.03))
    glow.putalpha(glow.split()[3].point(lambda a: a * 0.8))
    img = Image.alpha_composite(img, glow)
    img = Image.alpha_composite(img, wave)

    # the keys: five white ones (C to G) with their three black ones; E is played
    ky0 = m + inner * (0.56 if not small else 0.55)
    ky1 = W - m - inner * (0.12 if not small else 0.09)
    whites = 5
    gap = max(W * 0.008, inner * 0.012)
    ww = (x1 - x0 - gap * (whites - 1)) / whites
    kr = ww * 0.16
    lit = 2  # E
    for i in range(whites):
        kx = x0 + i * (ww + gap)
        box = (kx, ky0, kx + ww, ky1)
        if i == lit:
            g = layer(W)
            ImageDraw.Draw(g).rounded_rectangle(box, kr, fill=hexc(ACCENT, 200))
            img = Image.alpha_composite(img, g.filter(ImageFilter.GaussianBlur(W * 0.035)))
            paste_grad(img, box, kr, hexc(ACCENT_HI), hexc(ACCENT))
        else:
            paste_grad(img, box, kr, hexc(0xF4F6FA), hexc(0xC9CFD9))
    # the black keys over the gaps C-D, D-E, F-G
    bwk = ww * 0.58
    bh = (ky1 - ky0) * 0.58
    for i in (0, 1, 3):
        cx = x0 + (i + 1) * (ww + gap) - gap / 2
        box = (cx - bwk / 2, ky0 - (W * 0.002), cx + bwk / 2, ky0 + bh)
        edge = layer(W)
        ImageDraw.Draw(edge).rounded_rectangle((box[0] - gap * 0.9, box[1], box[2] + gap * 0.9, box[3] + gap * 0.9), kr, fill=hexc(0x0D1015))
        img = Image.alpha_composite(img, edge)
        paste_grad(img, box, kr * 0.8, hexc(0x3A4150), hexc(0x161A22))
    return img.resize((S, S), Image.LANCZOS)


big = {s: render(s, small=s <= 32) for s in (16, 24, 32, 48, 64, 128, 256, 512, 1024)}
big[1024].save(OUT + "/player_1024.png")
# Windows: the 256 one holds the rest
big[256].save(OUT + "/player.ico", sizes=[(s, s) for s in (16, 24, 32, 48, 64, 128, 256)],
              append_images=[big[s] for s in (16, 24, 32, 48, 64, 128)])
big[1024].save(OUT + "/player.icns", append_images=[big[s] for s in (16, 32, 64, 128, 256, 512)])
if len(sys.argv) < 3:
    print("ok")
    sys.exit(0)
# a preview: the sizes side by side on a dark and a light background
sizes = (16, 24, 32, 48, 64, 128, 256)
wsum = sum(sizes) + 10 * (len(sizes) + 1)
sheet = Image.new("RGBA", (wsum, 2 * 270), (30, 30, 30, 255))
ImageDraw.Draw(sheet).rectangle((0, 270, wsum, 540), fill=(236, 238, 242, 255))
for row in range(2):
    x = 10
    for s in sizes:
        sheet.alpha_composite(big[s], (x, row * 270 + 135 - s // 2))
        x += s + 10
sheet.save(sys.argv[2])
print("ok")
