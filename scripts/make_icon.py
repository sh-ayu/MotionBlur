"""Generates assets/icon.png: a white square block with a smooth motion trail on a green gradient. Original artwork."""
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

# A front-facing block: a white rounded square.
size = 1300
half = size / 2
cx, cy = 2600, 2048
radius = 150
trail = 1900
left, top, right, bottom = cx - half, cy - half, cx + half, cy + half

# Trail: the square swept to the left, fading in with a smooth horizontal ramp.
sweep = Image.new("L", (S, S), 0)
ImageDraw.Draw(sweep).rounded_rectangle((left - trail, top, right, bottom), radius, fill=255)
ramp = Image.new("L", (S, 1))
x0, x1 = left - trail, left + radius
for x in range(S):
    t = min(max((x - x0) / (x1 - x0), 0.0), 1.0)
    ramp.putpixel((x, 0), round(215 * t ** 1.8))
ramp = ramp.resize((S, S))
trail_alpha = ImageChops.multiply(sweep, ramp).filter(ImageFilter.GaussianBlur(24))
bg = Image.alpha_composite(bg, Image.merge("RGBA", (*[Image.new("L", (S, S), 255)] * 3, trail_alpha)))

# Soft shadow, then the block.
shadow = Image.new("L", (S, S), 0)
ImageDraw.Draw(shadow).rounded_rectangle((left + 30, top + 140, right + 30, bottom + 140), radius, fill=70)
bg = Image.alpha_composite(bg, Image.merge("RGBA", (*[Image.new("L", (S, S), 0)] * 3, shadow.filter(ImageFilter.GaussianBlur(140)))))
block = Image.new("RGBA", (S, S), (0, 0, 0, 0))
ImageDraw.Draw(block).rounded_rectangle((left, top, right, bottom), radius, fill=(255, 255, 255, 255))
bg = Image.alpha_composite(bg, block)

bg.resize((1024, 1024), Image.LANCZOS).save(OUT, optimize=True)
print(OUT)
