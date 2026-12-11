"""Draws assets/icon0.png (512x512). Needs Pillow."""
from PIL import Image, ImageDraw, ImageFilter
S = 1024
bg = Image.new("RGB", (S, S))
d = ImageDraw.Draw(bg)
for y in range(S):
    t = y / S
    d.line([(0, y), (S, y)], fill=(int(14 + 10 * t), int(18 + 16 * t), int(34 + 44 * t)))
glow = Image.new("RGB", (S, S))
ImageDraw.Draw(glow).ellipse([212, 212, 812, 812], fill=(0, 110, 120))
bg = Image.blend(bg, Image.composite(glow, bg, glow.convert("L").filter(ImageFilter.GaussianBlur(120))), 0.55)
d = ImageDraw.Draw(bg)
C, W = (62, 224, 200), (240, 246, 255)
# three switches: on, off, on
for i, on in enumerate((True, False, True)):
    y = 270 + i * 180
    d.rounded_rectangle([262, y, 762, y + 124], 62, fill=C if on else (46, 58, 92))
    x = 654 if on else 276
    d.ellipse([x - (0 if on else 0), y + 14, x + 96, y + 110], fill=W)
bg.resize((512, 512), Image.LANCZOS).save("assets/icon0.png", optimize=True)
