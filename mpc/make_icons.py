#!/usr/bin/env python3.11
"""Draw Live Remote's icons into a C header of 8-bit alpha masks (40 x 40, drawn at 4x and scaled down).

usage: make_icons.py OUT.h
Simple line icons in one style: 12 px strokes at 160 px, rounded ends. The C side tints and scales them.
"""
import math
import sys
from PIL import Image, ImageDraw

S, OUT = 160, 40
W = 12   # stroke


def canvas():
    img = Image.new("L", (S, S), 0)
    return img, ImageDraw.Draw(img)


def line(d, pts, w=W):
    d.line(pts, fill=255, width=w, joint="curve")
    for p in (pts[0], pts[-1]):
        d.ellipse((p[0] - w / 2, p[1] - w / 2, p[0] + w / 2, p[1] + w / 2), fill=255)


def rrect(d, box, r=14, w=W, fill=False):
    d.rounded_rectangle(box, r, outline=255, width=w, fill=255 if fill else None)


def arrange():
    img, d = canvas()
    for i, (a, b) in enumerate(((20, 90), (60, 140), (30, 120))):
        y = 30 + i * 40
        rrect(d, (a, y, b, y + 24), 6, fill=True)
    return img


def track():
    img, d = canvas()
    rrect(d, (14, 40, 146, 120), 10)
    rrect(d, (40, 58, 110, 102), 6, fill=True)
    return img


def piano():
    img, d = canvas()
    rrect(d, (20, 24, 140, 136), 10)
    for x in (50, 80, 110):
        d.line((x, 24, x, 136), fill=255, width=8)
    for x in (50, 80, 110):
        d.rectangle((x - 11, 24, x + 11, 90), fill=255)
    return img


def wave():
    img, d = canvas()
    pts = [(14 + i * 4, 80 + math.sin(i / 3.0) * (12 + 40 * math.sin(i / 33.0 * math.pi))) for i in range(34)]
    line(d, pts, 10)
    return img


def mixer():
    img, d = canvas()
    for x, k in ((40, 100), (80, 55), (120, 85)):
        d.line((x, 24, x, 136), fill=255, width=8)
        rrect(d, (x - 18, k - 12, x + 18, k + 12), 6, fill=True)
    return img


def device():
    img, d = canvas()
    rrect(d, (14, 50, 64, 110), 8)
    rrect(d, (96, 50, 146, 110), 8)
    line(d, [(64, 80), (96, 80)], 10)
    return img


def browser():
    img, d = canvas()
    d.ellipse((24, 24, 104, 104), outline=255, width=W)
    line(d, [(96, 96), (136, 136)], 16)
    return img


def session():
    img, d = canvas()
    for r in range(3):
        for c in range(3):
            x, y = 22 + c * 42, 22 + r * 42
            rrect(d, (x, y, x + 32, y + 32), 6, fill=(r + c) % 2 == 0)
    return img


def settings():
    img, d = canvas()
    cx = cy = 80
    for k in range(8):   # teeth
        a = k * math.pi / 4
        x0, y0 = cx + math.cos(a) * 40, cy + math.sin(a) * 40
        x1, y1 = cx + math.cos(a) * 68, cy + math.sin(a) * 68
        d.line((x0, y0, x1, y1), fill=255, width=24)
    d.ellipse((cx - 48, cy - 48, cx + 48, cy + 48), fill=255)
    d.ellipse((cx - 22, cy - 22, cx + 22, cy + 22), fill=0)
    return img


def help_():
    img, d = canvas()
    d.ellipse((16, 16, 144, 144), outline=255, width=W)
    d.arc((52, 36, 108, 92), 200, 90, fill=255, width=W)
    line(d, [(80, 92), (80, 104)])
    d.ellipse((72, 116, 88, 132), fill=255)
    return img


def exit_():
    img, d = canvas()
    d.arc((24, 30, 136, 142), 300, 240, fill=255, width=W)
    line(d, [(80, 18), (80, 80)])
    return img


def tempo():
    img, d = canvas()
    d.polygon([(50, 140), (110, 140), (92, 24), (68, 24)], outline=255, width=W)
    line(d, [(80, 120), (116, 48)])
    return img


def add():
    img, d = canvas()
    line(d, [(80, 24), (80, 136)], 16)
    line(d, [(24, 80), (136, 80)], 16)
    return img


def color():
    img, d = canvas()
    d.ellipse((16, 16, 144, 144), fill=255)
    for x, y in ((56, 52), (98, 48), (114, 88)):
        d.ellipse((x - 13, y - 13, x + 13, y + 13), fill=0)
    d.ellipse((40, 92, 80, 132), fill=0)
    return img


def delete():
    img, d = canvas()
    line(d, [(24, 44), (136, 44)])
    rrect(d, (60, 18, 100, 44), 6)
    d.polygon([(38, 54), (122, 54), (112, 142), (48, 142)], outline=255, width=W)
    for x in (66, 94):
        d.line((x, 70, x, 126), fill=255, width=8)
    return img


def loop():
    img, d = canvas()
    d.arc((20, 36, 140, 124), 200, 340, fill=255, width=W)
    d.arc((20, 36, 140, 124), 20, 160, fill=255, width=W)
    d.polygon([(132, 50), (148, 82), (116, 82)], fill=255)
    d.polygon([(28, 110), (12, 78), (44, 78)], fill=255)
    return img


def automation():
    img, d = canvas()
    pts = [(16, 120), (56, 52), (96, 100), (144, 36)]
    line(d, pts, 10)
    for x, y in pts:
        d.ellipse((x - 14, y - 14, x + 14, y + 14), fill=255)
    return img


def duplicate():
    img, d = canvas()
    rrect(d, (16, 16, 104, 104), 12)
    rrect(d, (56, 56, 144, 144), 12, fill=True)
    return img


def save():
    img, d = canvas()
    d.polygon([(20, 20), (116, 20), (140, 44), (140, 140), (20, 140)], outline=255, width=W)
    rrect(d, (44, 20, 104, 58), 4)
    rrect(d, (44, 88, 116, 140), 4, fill=True)
    return img


def split():
    img, d = canvas()
    rrect(d, (10, 50, 70, 110), 8, fill=True)
    rrect(d, (90, 50, 150, 110), 8, fill=True)
    for y in range(18, 150, 26):
        d.line((80, y, 80, y + 14), fill=255, width=8)
    return img


def quantize():
    img, d = canvas()
    for x in (30, 70, 110, 150):
        d.line((x - 10, 20, x - 10, 140), fill=255, width=4)
    for x, y in ((20, 40), (60, 76), (100, 112)):
        rrect(d, (x, y, x + 36, y + 22), 4, fill=True)
    return img


def crop():
    img, d = canvas()
    line(d, [(44, 14), (44, 116), (146, 116)])
    line(d, [(14, 44), (116, 44), (116, 146)])
    return img


def locator():
    img, d = canvas()
    d.polygon([(40, 20), (128, 20), (128, 64), (84, 84), (40, 64)], fill=255)
    line(d, [(84, 84), (84, 146)])
    return img


def freeze():
    img, d = canvas()
    for k in range(3):
        a = k * math.pi / 3
        dx, dy = math.cos(a) * 66, math.sin(a) * 66
        line(d, [(80 - dx, 80 - dy), (80 + dx, 80 + dy)])
    return img


def select():
    img, d = canvas()
    d.polygon([(40, 20), (40, 130), (68, 104), (88, 146), (108, 136), (88, 96), (124, 96)], fill=255)
    return img


def move():
    img, d = canvas()
    line(d, [(80, 18), (80, 142)], 12)
    line(d, [(18, 80), (142, 80)], 12)
    for (x, y, a) in ((80, 14, 0), (80, 146, 180), (14, 80, 270), (146, 80, 90)):
        r = math.radians(a)
        pts = [(x + math.sin(r) * 0 - math.cos(r) * 0, y)]
        tri = [(-22, 22), (22, 22), (0, 0)]
        pts = [(x + px * math.cos(r) - py * math.sin(r), y + px * math.sin(r) + py * math.cos(r)) for px, py in tri]
        d.polygon(pts, fill=255)
    return img


def trim():
    img, d = canvas()
    line(d, [(30, 30), (30, 130)])
    line(d, [(130, 30), (130, 130)])
    line(d, [(48, 80), (112, 80)], 10)
    d.polygon([(46, 80), (66, 64), (66, 96)], fill=255)
    d.polygon([(114, 80), (94, 64), (94, 96)], fill=255)
    return img


def draw_():
    img, d = canvas()
    d.polygon([(110, 22), (138, 50), (58, 130), (30, 130), (30, 102)], fill=255)
    d.line((96, 36, 124, 64), fill=0, width=8)
    return img


def length():
    img, d = canvas()
    rrect(d, (20, 60, 140, 100), 8, fill=True)
    line(d, [(20, 30), (20, 130)], 8)
    line(d, [(140, 30), (140, 130)], 8)
    return img


def velocity():
    img, d = canvas()
    for i, h in enumerate((40, 70, 100, 130)):
        x = 22 + i * 32
        rrect(d, (x, 146 - h, x + 20, 146), 4, fill=True)
    return img


def mute():
    img, d = canvas()
    d.polygon([(20, 60), (50, 60), (84, 28), (84, 132), (50, 100), (20, 100)], fill=255)
    line(d, [(104, 56), (144, 104)], 10)
    line(d, [(144, 56), (104, 104)], 10)
    return img


def paste():
    img, d = canvas()
    rrect(d, (30, 30, 130, 146), 12)
    rrect(d, (56, 14, 104, 44), 8, fill=True)
    for y in (76, 104):
        d.line((54, y, 106, y), fill=255, width=8)
    return img


def nav():
    img, d = canvas()
    rrect(d, (14, 60, 146, 100), 8)
    d.polygon([(80, 10), (104, 44), (56, 44)], fill=255)
    d.polygon([(80, 150), (104, 116), (56, 116)], fill=255)
    return img


def copy_():
    img, d = canvas()
    rrect(d, (16, 16, 100, 100), 12)
    rrect(d, (60, 60, 144, 144), 12)
    return img


def group():
    img, d = canvas()
    for x in (40, 80, 120):
        rrect(d, (x - 9, 24, x + 9, 136), 6, fill=True)
    return img


def rack():   # parallel chains: a bracket on the left, two rows of devices
    img, d = canvas()
    line(d, [(30, 30), (16, 30), (16, 130), (30, 130)], 10)
    for y in (34, 92):
        rrect(d, (42, y, 84, y + 34), 7, 10)
        rrect(d, (104, y, 146, y + 34), 7, 10)
    return img


def warp():   # a warp marker: a line with a tab on top
    img, d = canvas()
    d.polygon([(52, 20), (108, 20), (80, 56)], fill=255)
    line(d, [(80, 40), (80, 140)])
    return img


def power():
    img, d = canvas()
    d.arc((26, 30, 134, 138), -60, 240, fill=255, width=W)
    line(d, [(80, 18), (80, 76)])
    return img


ICONS = [("ARRANGE", arrange), ("TRACK", track), ("PIANO", piano), ("WAVE", wave), ("MIXER", mixer),
         ("DEVICE", device), ("BROWSER", browser), ("SESSION", session), ("SETTINGS", settings), ("HELP", help_),
         ("EXIT", exit_), ("TEMPO", tempo), ("ADD", add), ("COLOR", color), ("DELETE", delete), ("LOOP", loop),
         ("AUTOMATION", automation), ("DUPLICATE", duplicate), ("SAVE", save), ("SPLIT", split),
         ("QUANTIZE", quantize), ("CROP", crop), ("LOCATOR", locator), ("FREEZE", freeze),
         ("SELECT", select), ("MOVE", move), ("TRIM", trim), ("DRAW", draw_), ("LENGTH", length), ("VELOCITY", velocity),
         ("MUTE", mute), ("PASTE", paste), ("NAV", nav), ("GROUP", group), ("COPY", copy_),
         ("RACK", rack), ("POWER", power), ("WARP", warp)]

with open(sys.argv[1], "w") as f:
    f.write("/* generated by make_icons.py: %d x %d alpha masks */\n" % (OUT, OUT))
    f.write("#define ICON_SIZE %d\n" % OUT)
    f.write("enum { %s, ICON_COUNT };\n" % ", ".join("ICON_" + n for n, _ in ICONS))
    f.write("static const unsigned char icon_px[ICON_COUNT][%d] = {\n" % (OUT * OUT))
    for name, fn in ICONS:
        px = fn().resize((OUT, OUT), Image.LANCZOS).tobytes()
        f.write("  { /* %s */ %s },\n" % (name, ",".join(str(b) for b in px)))
    f.write("};\n")
