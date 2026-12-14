"""Draws the XMB cover (ICON0.PNG, 320x176) for the Lazarus app. Original artwork, no third-party image.
Fonts: Lato (SIL OFL) from the system, used only to rasterise text. usage: make_icon.py <out.png>"""
import sys
from PIL import Image, ImageDraw, ImageFont

S = 4                                   # supersampling
W, H = 320, 176
BG, BG2 = (14, 18, 26), (24, 32, 46)
GOLD, BROWN, DARK = (236, 170, 58), (160, 92, 28), (60, 34, 12)
INK, DIM, AMBER = (240, 243, 248), (150, 163, 180), (242, 169, 59)
FONT = "/usr/share/fonts/truetype/lato/Lato-%s.ttf"


def sc(p):
    return [(x * S, y * S) for x, y in p]


img = Image.new("RGB", (W * S, H * S), BG)
d = ImageDraw.Draw(img)
for y in range(H * S):                  # soft vertical gradient
    t = y / (H * S)
    d.line([(0, y), (W * S, y)], fill=tuple(int(BG[i] + (BG2[i] - BG[i]) * (1 - abs(t - .55) * 1.6)) for i in range(3)))
d.ellipse([c * S for c in (-10, 20, 150, 190)], fill=(30, 44, 64))        # glow behind the giraffe
d.ellipse([c * S for c in (6, 36, 134, 170)], fill=(36, 52, 76))

neck = [(26, 176), (58, 62), (64, 43), (84, 36), (100, 40), (113, 50), (117, 60), (107, 69), (89, 71), (83, 76), (74, 176)]
mask = Image.new("L", img.size, 0)
ImageDraw.Draw(mask).polygon(sc(neck), fill=255)
body = Image.new("RGB", img.size, GOLD)
bd = ImageDraw.Draw(body)
spots = [(48, 150, 9, 6), (66, 128, 8, 7), (52, 112, 7, 6), (70, 104, 7, 8), (60, 90, 6, 6), (74, 86, 5, 5),
         (40, 168, 8, 5), (62, 164, 7, 5), (78, 148, 4, 5), (72, 68, 5, 4), (90, 56, 4, 4), (96, 47, 3, 3)]
for x, y, rx, ry in spots:
    bd.ellipse([(x - rx) * S, (y - ry) * S, (x + rx) * S, (y + ry) * S], fill=BROWN)
bd.line(sc([(58, 62), (26, 176)]), fill=DARK, width=5 * S)                 # mane
img.paste(body, (0, 0), mask)
d = ImageDraw.Draw(img)
d.polygon(sc([(60, 54), (44, 44), (47, 60)]), fill=BROWN)                    # ear
for x0, y0, x1, y1 in ((70, 40, 68, 25), (80, 37, 82, 22)):                  # ossicones
    d.line(sc([(x0, y0), (x1, y1)]), fill=DARK, width=3 * S)
    d.ellipse([(x1 - 3) * S, (y1 - 3) * S, (x1 + 3) * S, (y1 + 3) * S], fill=DARK)
d.ellipse([c * S for c in (83.5, 47.5, 89.5, 53.5)], fill=DARK)               # eye
d.ellipse([c * S for c in (86, 48.5, 88, 50.5)], fill=INK)
d.ellipse([c * S for c in (108, 56.5, 111, 59.5)], fill=DARK)                 # nostril
d.rectangle([0, 0, W * S, 3 * S], fill=AMBER)                                 # accent bars
d.rectangle([0, (H - 3) * S, W * S, H * S], fill=AMBER)

f_big = ImageFont.truetype(FONT % "Black", 40 * S)
f_mid = ImageFont.truetype(FONT % "Bold", 19 * S)
f_sm = ImageFont.truetype(FONT % "Regular", 11 * S)
d.text((134 * S, 44 * S), "LAZARUS", font=f_big, fill=INK)
d.line(sc([(136, 97), (300, 97)]), fill=AMBER, width=2 * S)
d.text((136 * S, 102 * S), "Disc Recovery", font=f_mid, fill=AMBER)
d.text((136 * S, 130 * S), "Playable backups", font=f_sm, fill=DIM)
d.text((136 * S, 144 * S), "of your own discs", font=f_sm, fill=DIM)
img.resize((W, H), Image.LANCZOS).save(sys.argv[1], optimize=True)
