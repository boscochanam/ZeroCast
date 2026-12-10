"""Generates res/app.ico and res/icon.png: "echo offset" waveform, rounded hand-off, hot pink.
Each bar is one pill in two tones: the solid input (white) and its echo trailing a hair behind (tint).
Run:  uv run --with pillow tools/make_icon.py
"""
from pathlib import Path
from PIL import Image, ImageChops, ImageDraw, ImageFilter

S = 1024
C = S // 2
TOP, BOT = (0xFF, 0x4F, 0x8B), (0xE0, 0x24, 0x5E)
GRAD = 0.7                      # gradient strength (0 = flat mid colour)
SHADOW, SHADOW_OP = (0x7A, 0x0C, 0x30), 0.3
HAIR = 0.15                     # inner top highlight opacity
RADIUS, INSET = 225, 24
HEIGHTS = (240, 440, 620, 440, 240)
BAR_W, GAP, ECHO_OFF, ECHO_OP = 58, 30, 0.6, 0.5

root = Path(__file__).resolve().parent.parent / "res"


def mix(a, b, t):
    return tuple(round(a[i] * (1 - t) + b[i] * t) for i in range(3))


def solid(rgb, alpha):
    return Image.merge("RGBA", (*[Image.new("L", (S, S), c) for c in rgb], alpha))


def render():
    mid = mix(TOP, BOT, 0.5)
    top, bot = mix(mid, TOP, GRAD), mix(mid, BOT, GRAD)
    grad = Image.new("RGB", (1, S))
    for y in range(S):
        grad.putpixel((0, y), mix(top, bot, y / (S - 1)))
    tile_mask = Image.new("L", (S, S), 0)
    ImageDraw.Draw(tile_mask).rounded_rectangle([INSET, INSET, S - INSET, S - INSET], RADIUS, fill=255)
    img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    img.paste(grad.resize((S, S)), (0, 0), tile_mask)

    # Glyph alpha: tint pills at ECHO_OP, white pills on top at full.
    glyph = Image.new("L", (S, S), 0)
    d = ImageDraw.Draw(glyph)
    w, dx = BAR_W, BAR_W * ECHO_OFF
    pw = w + dx
    x = C - (len(HEIGHTS) * pw + (len(HEIGHTS) - 1) * GAP) / 2
    for h in HEIGHTS:
        y0, y1 = C - h / 2, C + h / 2
        d.rounded_rectangle([x, y0, x + pw, y1], pw / 2, fill=round(255 * ECHO_OP))
        d.rounded_rectangle([x, y0, x + w, y1], w / 2, fill=255)
        x += pw + GAP

    shadow = ImageChops.offset(glyph.filter(ImageFilter.GaussianBlur(16)), 0, 14)
    shadow = ImageChops.multiply(shadow.point(lambda v: round(v * SHADOW_OP)), tile_mask)
    img = Image.alpha_composite(img, solid(SHADOW, shadow))
    img = Image.alpha_composite(img, solid((255, 255, 255), ImageChops.multiply(glyph, tile_mask)))

    ring = Image.new("L", (S, S), 0)
    ImageDraw.Draw(ring).rounded_rectangle([INSET + 3, INSET + 3, S - INSET - 3, S - INSET - 3], RADIUS - 3, outline=255, width=6)
    fade = Image.linear_gradient("L").resize((S, S)).point(lambda v: round(255 * HAIR * (1 - 0.65 * v / 255)))
    return Image.alpha_composite(img, solid((255, 255, 255), ImageChops.multiply(ring, fade)))


img = render()
root.mkdir(exist_ok=True)
img.resize((256, 256), Image.LANCZOS).save(root / "icon.png")
img.save(root / "app.ico", sizes=[(s, s) for s in (16, 20, 24, 32, 40, 48, 64, 128, 256)])
print("wrote", root / "app.ico")
