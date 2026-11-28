"""Generates assets/icon.png: a grass block leaving a motion trail. Original artwork (PIL only)."""
from pathlib import Path
from PIL import Image, ImageDraw, ImageFilter

S = 4096  # supersampled, saved at 1024
OUT = Path(__file__).resolve().parent.parent / "assets" / "icon.png"

GRASS_TOP = (112, 196, 74)
GRASS_LEFT = (92, 166, 60)
GRASS_RIGHT = (72, 136, 48)
DIRT_LEFT = (150, 106, 70)
DIRT_RIGHT = (116, 80, 52)


def lerp(a, b, t):
    return tuple(int(a[i] + (b[i] - a[i]) * t) for i in range(len(a)))


def face_quad(origin, u_axis, v_axis, u0, u1, v0, v1):
    """Maps a rectangle in face (u, v) space to a screen polygon."""
    def p(u, v):
        return (origin[0] + u_axis[0] * u + v_axis[0] * v, origin[1] + u_axis[1] * u + v_axis[1] * v)
    return [p(u0, v0), p(u1, v0), p(u1, v1), p(u0, v1)]


# Grass overhang on the sides: a band plus a few drips, in face (u, v) space.
DRIPS = [(0.0, 0.18, 0.30), (0.18, 0.40, 0.22), (0.40, 0.55, 0.34), (0.55, 0.80, 0.22), (0.80, 1.0, 0.28)]


def block(cx, cy, size, alpha):
    layer = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    g = ImageDraw.Draw(layer)
    h, q = size / 2, size / 4
    g.polygon([(cx, cy - h), (cx + h, cy - q), (cx, cy), (cx - h, cy - q)], fill=GRASS_TOP + (alpha,))
    faces = [
        ((cx - h, cy - q), (h, q), (0, h), DIRT_LEFT, GRASS_LEFT),
        ((cx, cy), (h, -q), (0, h), DIRT_RIGHT, GRASS_RIGHT),
    ]
    for origin, u_axis, v_axis, dirt, grass in faces:
        g.polygon(face_quad(origin, u_axis, v_axis, 0, 1, 0, 1), fill=dirt + (alpha,))
        for u0, u1, v1 in DRIPS:
            g.polygon(face_quad(origin, u_axis, v_axis, u0, u1, 0, v1), fill=grass + (alpha,))
    return layer


# Background: soft daytime sky gradient.
bg = Image.new("RGBA", (S, S))
d = ImageDraw.Draw(bg)
top, bottom = (78, 140, 214, 255), (160, 206, 242, 255)
for y in range(S):
    d.line((0, y, S, y), fill=lerp(top, bottom, y / (S - 1)))

# Trail: fading, blurred copies to the left, then the sharp block.
size = 1700
cx, cy = 2400, 2150
for dx, a, blur in [(-1100, 40, 50), (-800, 75, 34), (-520, 115, 20), (-260, 165, 9)]:
    bg = Image.alpha_composite(bg, block(cx + dx, cy, size, a).filter(ImageFilter.GaussianBlur(blur)))
bg = Image.alpha_composite(bg, block(cx, cy, size, 255))

mask = Image.new("L", (S, S), 0)
ImageDraw.Draw(mask).rounded_rectangle((0, 0, S - 1, S - 1), 820, fill=255)
icon = Image.new("RGBA", (S, S), (0, 0, 0, 0))
icon.paste(bg, (0, 0), mask)
icon.resize((1024, 1024), Image.LANCZOS).save(OUT, optimize=True)
print(OUT)
