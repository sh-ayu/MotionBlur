"""Generates assets/icon.png: a block leaving a fading motion trail. Original artwork (PIL only)."""
from pathlib import Path
from PIL import Image, ImageDraw, ImageFilter

S = 4096  # supersampled, saved at 1024
OUT = Path(__file__).resolve().parent.parent / "assets" / "icon.png"


def lerp(a, b, t):
    return tuple(int(a[i] + (b[i] - a[i]) * t) for i in range(len(a)))


def rounded_mask(size, radius):
    m = Image.new("L", (size, size), 0)
    ImageDraw.Draw(m).rounded_rectangle((0, 0, size - 1, size - 1), radius, fill=255)
    return m


# Background: vertical gradient, deep night blue to violet.
bg = Image.new("RGBA", (S, S))
top, bottom = (24, 28, 62, 255), (66, 34, 104, 255)
d = ImageDraw.Draw(bg)
for y in range(S):
    d.line((0, y, S, y), fill=lerp(top, bottom, y / (S - 1)))

# Speed lines behind the block.
lines = Image.new("RGBA", (S, S), (0, 0, 0, 0))
ld = ImageDraw.Draw(lines)
for y, x0, x1, a in [(1380, 420, 1900, 70), (1850, 300, 1750, 95), (2350, 380, 1800, 95), (2800, 520, 1950, 70)]:
    ld.rounded_rectangle((x0, y - 45, x1, y + 45), 45, fill=(170, 200, 255, a))
lines = lines.filter(ImageFilter.GaussianBlur(30))
bg = Image.alpha_composite(bg, lines)


def block(cx, cy, size, alpha):
    """Isometric grass-like cube centred at (cx, cy)."""
    layer = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    g = ImageDraw.Draw(layer)
    h = size / 2
    q = size / 4
    top_face = [(cx, cy - h), (cx + h, cy - q), (cx, cy), (cx - h, cy - q)]
    left = [(cx - h, cy - q), (cx, cy), (cx, cy + h), (cx - h, cy + q)]
    right = [(cx + h, cy - q), (cx, cy), (cx, cy + h), (cx + h, cy + q)]
    g.polygon(top_face, fill=(126, 226, 140, alpha))
    g.polygon(left, fill=(78, 168, 230, alpha))
    g.polygon(right, fill=(46, 112, 196, alpha))
    return layer


# Trail: fading, blurred copies to the left, then the sharp block.
size = 1500
cx, cy = 2450, 2150
for i, (dx, a, blur) in enumerate([(-1050, 45, 60), (-760, 80, 40), (-480, 125, 22), (-230, 175, 10)]):
    bg = Image.alpha_composite(bg, block(cx + dx, cy, size, a).filter(ImageFilter.GaussianBlur(blur)))
bg = Image.alpha_composite(bg, block(cx, cy, size, 255))

# Soft edge highlight on the sharp block.
hl = Image.new("RGBA", (S, S), (0, 0, 0, 0))
ImageDraw.Draw(hl).line([(cx - size / 2, cy - size / 4), (cx, cy - size / 2), (cx + size / 2, cy - size / 4)],
                         fill=(230, 255, 230, 200), width=36, joint="curve")
bg = Image.alpha_composite(bg, hl)

icon = Image.new("RGBA", (S, S), (0, 0, 0, 0))
icon.paste(bg, (0, 0), rounded_mask(S, 820))
icon.resize((1024, 1024), Image.LANCZOS).save(OUT, optimize=True)
print(OUT)
