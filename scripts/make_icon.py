"""Generates assets/icon.png: a white block with a smooth motion trail on a green gradient. Original artwork."""
from pathlib import Path
from PIL import Image, ImageChops, ImageDraw, ImageFilter

S = 4096  # supersampled, saved at 1024
OUT = Path(__file__).resolve().parent.parent / "assets" / "icon.png"


def lerp(a, b, t):
    return tuple(round(a[i] + (b[i] - a[i]) * t) for i in range(len(a)))


# Background: diagonal gradient, bright mint (top left) to deep emerald (bottom right), with a soft centre glow.
c0, c1 = (40, 200, 132), (5, 88, 62)
N = 256
small = Image.new("RGB", (N, N))
small.putdata([lerp(c0, c1, (x + y) / (2 * (N - 1))) for y in range(N) for x in range(N)])
bg = small.resize((S, S), Image.BICUBIC).convert("RGBA")
glow = Image.new("L", (S, S), 0)
ImageDraw.Draw(glow).ellipse((900, 900, S - 900, S - 900), fill=70)
bg = Image.alpha_composite(bg, Image.merge("RGBA", (*[Image.new("L", (S, S), 255)] * 3, glow.filter(ImageFilter.GaussianBlur(500)))))

size = 1500
h, q = size / 2, size / 4
cx, cy = 2560, 2048
trail = 1900

# Trail: the cube's silhouette swept to the left, fading in with a smooth horizontal ramp.
sweep = Image.new("L", (S, S), 0)
ImageDraw.Draw(sweep).polygon([(cx - trail - h, cy - q), (cx - trail, cy - h), (cx, cy - h), (cx + h, cy - q),
                               (cx + h, cy + q), (cx, cy + h), (cx - trail, cy + h), (cx - trail - h, cy + q)], fill=255)
ramp = Image.new("L", (S, 1))
x0, x1 = cx - trail - h, cx
for x in range(S):
    t = min(max((x - x0) / (x1 - x0), 0.0), 1.0)
    ramp.putpixel((x, 0), round(215 * t ** 1.8))
ramp = ramp.resize((S, S))
trail_alpha = ImageChops.multiply(sweep, ramp).filter(ImageFilter.GaussianBlur(24))
bg = Image.alpha_composite(bg, Image.merge("RGBA", (*[Image.new("L", (S, S), 255)] * 3, trail_alpha)))

# Soft shadow under the cube, then the cube with gently shaded faces.
shadow = Image.new("L", (S, S), 0)
hexagon = [(cx, cy - h), (cx + h, cy - q), (cx + h, cy + q), (cx, cy + h), (cx - h, cy + q), (cx - h, cy - q)]
ImageDraw.Draw(shadow).polygon([(x + 30, y + 140) for x, y in hexagon], fill=70)
bg = Image.alpha_composite(bg, Image.merge("RGBA", (*[Image.new("L", (S, S), 0)] * 3, shadow.filter(ImageFilter.GaussianBlur(140)))))

cube = Image.new("RGBA", (S, S), (0, 0, 0, 0))
d = ImageDraw.Draw(cube)
d.polygon([(cx, cy - h), (cx + h, cy - q), (cx, cy), (cx - h, cy - q)], fill=(255, 255, 255, 255))
d.polygon([(cx - h, cy - q), (cx, cy), (cx, cy + h), (cx - h, cy + q)], fill=(226, 246, 236, 255))
d.polygon([(cx + h, cy - q), (cx, cy), (cx, cy + h), (cx + h, cy + q)], fill=(190, 228, 210, 255))
bg = Image.alpha_composite(bg, cube)

bg.resize((1024, 1024), Image.LANCZOS).save(OUT, optimize=True)
print(OUT)
