"""Draws assets/icon0.png (512x512): a game controller. Needs Pillow."""
from PIL import Image, ImageChops, ImageDraw, ImageFilter
S = 2048
C, W, N = (62, 224, 200), (240, 246, 255), (24, 31, 58)


def bezier(*p):
    return [tuple(sum(c * q[i] for c, q in zip(((1-t)**3, 3*t*(1-t)**2, 3*t*t*(1-t), t**3), p)) for i in (0, 1)) for t in (k / 60 for k in range(61))]


bg = Image.new("RGB", (S, S))
d = ImageDraw.Draw(bg)
for y in range(S):
    t = y / S
    d.line([(0, y), (S, y)], fill=(int(14 + 10 * t), int(18 + 16 * t), int(34 + 44 * t)))
glow = Image.new("L", (S, S))
ImageDraw.Draw(glow).ellipse([260, 360, 1788, 1700], fill=120)
bg.paste((0, 120, 130), mask=glow.filter(ImageFilter.GaussianBlur(190)))

# left half of the outline, mirrored for the right half
half = ([(1024, 560)] + bezier((640, 560), (440, 540), (350, 680), (300, 880))
        + bezier((300, 880), (230, 1130), (190, 1330), (240, 1470)) + bezier((240, 1470), (290, 1590), (440, 1570), (520, 1440))
        + bezier((520, 1440), (590, 1320), (640, 1230), (760, 1230)) + [(1024, 1230)])
body = Image.new("L", (S, S))
ImageDraw.Draw(body).polygon(half + [(S - x, y) for x, y in reversed(half)], fill=255)
bg.paste((4, 8, 20), mask=ImageChops.offset(body, 0, 36).filter(ImageFilter.GaussianBlur(40)).point(lambda v: v * 6 // 10))
bg.paste(W, mask=body)

d = ImageDraw.Draw(bg)
d.rounded_rectangle([770, 620, 1278, 900], 60, fill=C)                      # touchpad
for box in ([455, 790, 685, 870], [530, 715, 610, 945]):                    # D-pad
    d.rounded_rectangle(box, 24, fill=N)
for x, y in ((1478, 725), (1478, 935), (1373, 830), (1583, 830)):           # buttons
    d.ellipse([x - 48, y - 48, x + 48, y + 48], fill=N)
for x in (800, 1248):                                                       # sticks
    d.ellipse([x - 118, 932, x + 118, 1168], fill=N)
    d.ellipse([x - 74, 976, x + 74, 1124], fill=C)
bg.resize((512, 512), Image.LANCZOS).save("assets/icon0.png", optimize=True)
