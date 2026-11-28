"""Generate the shoulder patches for The Awakening's squads that Quake 4 never drew.

python tools/assets/awakening_squad_patches.py [--out DIR] [--preview FILE]

The armoured marine carries two squad patches: decal_rhino on one shoulder and
decal_rhino2, a squeezed copy laid out for the other. Quake 4 ships patches for
nine squads; The Awakening renamed its own squad from Viper to Falcon and adds
Fox and Hades, none of which has one. These are openQ4's own drawings (no
retail pixels) in the retail patches' manner: a black-edged grey rim around a
diagonally split field and a bold, flat emblem.

The materials modulate the armour at double strength, so the 128 grey around
each badge leaves the armour unchanged. Output is deterministic: rerunning
reproduces the committed files.
"""
import argparse
import math
from pathlib import Path

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "content/baseoq4/pak3/models/openq4/awakening/marine"
SIZE = 256
SS = 8  # supersampling factor
NEUTRAL = (128, 128, 128)
INK = (12, 12, 12)
RIM = (178, 178, 172)

# The second patch: the first squeezed and turned to fit the other shoulder.
# Averaged from the affine fits of Quake 4's raven, wolf and badger pairs; maps
# a point of the first patch to the second.
SECOND = ((0.414, -0.069, 0.0), (0.080, 0.616, 0.0))
SECOND_CENTRE = (127.0, 147.0)


def catmull(points, closed=True, steps=12):
    """A smooth curve through the points (centripetal enough for these shapes)."""
    pts = list(points)
    n = len(pts)
    out = []
    rng = range(n) if closed else range(n - 1)
    for i in rng:
        p0 = pts[(i - 1) % n] if closed or i > 0 else pts[0]
        p1 = pts[i]
        p2 = pts[(i + 1) % n]
        p3 = pts[(i + 2) % n] if closed or i + 2 < n else pts[-1]
        for s in range(steps):
            t = s / steps
            t2, t3 = t * t, t * t * t
            x = 0.5 * ((2 * p1[0]) + (-p0[0] + p2[0]) * t + (2 * p0[0] - 5 * p1[0] + 4 * p2[0] - p3[0]) * t2
                       + (-p0[0] + 3 * p1[0] - 3 * p2[0] + p3[0]) * t3)
            y = 0.5 * ((2 * p1[1]) + (-p0[1] + p2[1]) * t + (2 * p0[1] - 5 * p1[1] + 4 * p2[1] - p3[1]) * t2
                       + (-p0[1] + 3 * p1[1] - 3 * p2[1] + p3[1]) * t3)
            out.append((x, y))
    if not closed:
        out.append(pts[-1])
    return out


def offset_polygon(poly, d):
    """Grow (d > 0) or shrink a convex, clockwise-on-screen polygon by d."""
    n = len(poly)
    lines = []
    for i in range(n):
        (x1, y1), (x2, y2) = poly[i], poly[(i + 1) % n]
        dx, dy = x2 - x1, y2 - y1
        length = math.hypot(dx, dy)
        nx, ny = dy / length, -dx / length  # outward for screen-clockwise winding
        lines.append(((x1 + nx * d, y1 + ny * d), (x2 + nx * d, y2 + ny * d)))
    out = []
    for i in range(n):
        (a1, a2), (b1, b2) = lines[i - 1], lines[i]
        x1, y1 = a1
        x2, y2 = a2
        x3, y3 = b1
        x4, y4 = b2
        den = (x1 - x2) * (y3 - y4) - (y1 - y2) * (x3 - x4)
        if abs(den) < 1e-9:
            out.append(a2)
            continue
        px = ((x1 * y2 - y1 * x2) * (x3 - x4) - (x1 - x2) * (x3 * y4 - y3 * x4)) / den
        py = ((x1 * y2 - y1 * x2) * (y3 - y4) - (y1 - y2) * (x3 * y4 - y3 * x4)) / den
        out.append((px, py))
    return out


def mirror(points, axis=128.0):
    return [(2 * axis - x, y) for x, y in points]


class Canvas:
    def __init__(self, base=None):
        self.img = base.copy() if base is not None else Image.new("RGB", (SIZE * SS, SIZE * SS), NEUTRAL)
        self.draw = ImageDraw.Draw(self.img)

    @staticmethod
    def _s(points):
        return [(x * SS, y * SS) for x, y in points]

    def poly(self, points, fill, outline=None, width=0):
        self.draw.polygon(self._s(points), fill=fill)
        if outline is not None and width > 0:
            self.line(list(points) + [points[0]], outline, width)

    def line(self, points, fill, width):
        pts = self._s(points)
        w = int(round(width * SS))
        self.draw.line(pts, fill=fill, width=w, joint="curve")
        r = w / 2
        for x, y in pts:
            self.draw.ellipse([x - r, y - r, x + r, y + r], fill=fill)

    def circle(self, cx, cy, r, fill):
        self.draw.ellipse([(cx - r) * SS, (cy - r) * SS, (cx + r) * SS, (cy + r) * SS], fill=fill)

    def clipped(self, clip_points, paint):
        """Run paint(Canvas) on a copy and keep what it drew only inside clip_points."""
        layer = Canvas(self.img)
        paint(layer)
        mask = Image.new("L", self.img.size, 0)
        ImageDraw.Draw(mask).polygon(self._s(clip_points), fill=255)
        self.img.paste(layer.img, (0, 0), mask)
        self.draw = ImageDraw.Draw(self.img)

    def badge(self, shape, light, dark, split):
        """Black edge, grey rim, black inner edge and a field split along a line."""
        self.poly(offset_polygon(shape, 7), INK)
        self.poly(offset_polygon(shape, 4), RIM)
        self.poly(offset_polygon(shape, -6), INK)
        field = offset_polygon(shape, -9)
        (x1, y1), (x2, y2) = split

        def paint(c):
            c.poly(field, dark)
            # Everything on the left of the split line, seen from (x1, y1) to (x2, y2).
            far = 1000
            dx, dy = x2 - x1, y2 - y1
            length = math.hypot(dx, dy)
            nx, ny = dy / length, -dx / length
            half = [(x1 - dx * far, y1 - dy * far), (x2 + dx * far, y2 + dy * far),
                    (x2 + dx * far - nx * far, y2 + dy * far - ny * far),
                    (x1 - dx * far - nx * far, y1 - dy * far - ny * far)]
            c.poly(half, light)

        self.clipped(field, paint)
        return field

    def finish(self):
        return self.img.resize((SIZE, SIZE), Image.LANCZOS)


# ---------------------------------------------------------------------------
# Falcon: a peregrine's head in profile, looking left, on a chamfered plate.
# ---------------------------------------------------------------------------

def falcon():
    c = Canvas()
    shape = [(66, 34), (190, 34), (222, 66), (222, 150), (128, 230), (34, 150), (34, 66)]
    field = c.badge(shape, light=(62, 128, 186), dark=(18, 30, 62), split=((232, 30), (40, 236)))

    cream = (238, 232, 214)
    slate = (46, 52, 64)
    gold = (246, 186, 34)
    horn = (64, 72, 86)

    # Hard facets suit a falcon. Head, neck and breast are one silhouette that
    # runs off the plate's foot.
    body = [
        (104, 86), (124, 66), (156, 57), (188, 64), (204, 80), (206, 104), (207, 128),
        (213, 170), (230, 210), (232, 262), (96, 262), (98, 214), (92, 176), (94, 146),
        (100, 126),
    ]
    # The hood: crown, nape and back, with the malar stripe dropping below the
    # eye and the white cheek left open between them.
    hood = [
        (104, 86), (124, 66), (156, 57), (188, 64), (204, 80), (206, 104), (207, 128),
        (213, 170), (230, 210), (232, 262), (202, 262), (190, 206), (180, 160),
        (176, 128), (160, 116), (144, 114), (138, 128), (134, 150), (126, 172),
        (116, 160), (112, 136), (108, 118), (102, 108),
    ]
    upper = [(106, 84), (88, 81), (72, 88), (63, 101), (60, 122), (68, 115),
             (76, 111), (80, 113), (90, 109), (106, 111)]
    lower = [(106, 111), (90, 111), (80, 117), (88, 122), (106, 119)]
    cere = [(114, 81), (101, 79), (96, 90), (98, 105), (106, 111), (112, 100)]

    def paint(l):
        l.poly(body, cream)
        l.poly(hood, slate)
        # A few flecks on the breast.
        for row, y in enumerate(range(204, 250, 15)):
            for x in range(110 + (row % 2) * 11, 180, 22):
                l.line([(x, y), (x + 5, y + 4), (x + 10, y)], (112, 104, 88), 2.5)
        l.poly(lower, horn)
        l.poly(upper, horn)
        l.poly(cere, gold)
        l.line([(98, 87), (84, 88), (72, 97)], (128, 138, 154), 3)
        l.line(body + [body[0]], INK, 3.5)
        l.line(hood[12:] + [hood[0]], INK, 2.5)
        l.line(upper + [upper[0]], INK, 3)
        l.line(lower + [lower[0]], INK, 2.5)
        l.line(cere + [cere[0]], INK, 2)
        # The eye: dark, ringed in yellow.
        l.circle(128, 94, 13.5, INK)
        l.circle(128, 94, 11, gold)
        l.circle(128, 94, 7.5, INK)
        l.circle(125.5, 91.5, 2.5, (250, 250, 250))

    c.clipped(field, paint)
    return c.finish()


# ---------------------------------------------------------------------------
# Fox: a fox's mask, face on, on an octagon.
# ---------------------------------------------------------------------------

def fox():
    c = Canvas()
    shape = []
    for i in range(8):
        ang = math.radians(-90 - 22.5 + i * 45)
        shape.append((128 + math.cos(ang) * 104, 128 + math.sin(ang) * 104))
    field = c.badge(shape, light=(52, 110, 62), dark=(14, 36, 22), split=((40, 230), (220, 30)))

    orange = (232, 116, 26)
    deep = (150, 58, 14)
    white = (240, 236, 224)
    ear_l = [(72, 102), (62, 44), (110, 80)]
    ear_l_in = [(76, 92), (70, 58), (100, 82)]
    half = [  # left half of the head, from the crown down to the chin
        (128, 74), (110, 78), (90, 88), (74, 102), (60, 124), (50, 146),
        (66, 150), (84, 160), (100, 178), (114, 198), (128, 210),
    ]
    head = half + mirror(half[::-1])[1:-1]
    cheek = [(52, 146), (66, 150), (84, 160), (100, 178), (114, 198), (128, 210), (128, 168),
             (114, 156), (96, 142), (78, 134)]
    cheek_r = mirror(cheek)
    blaze = [(128, 92), (120, 112), (116, 140), (120, 162), (128, 170)]
    blaze = blaze + mirror(blaze[::-1])[1:-1]

    def paint(l):
        for ear, inner in ((ear_l, ear_l_in), (mirror(ear_l), mirror(ear_l_in))):
            l.poly(ear, orange)
            l.poly(inner, (40, 26, 20))
        l.poly(head, orange)
        l.poly(blaze, (248, 160, 70))
        l.poly(cheek, white)
        l.poly(cheek_r, white)
        # Eyes: amber almonds with slit pupils, slanting up and out.
        for side in (1, -1):
            eye = [(128 - side * 18, 132), (128 - side * 30, 122), (128 - side * 46, 120), (128 - side * 36, 132)]
            l.poly(eye, (250, 196, 40))
            l.line(eye + [eye[0]], INK, 2.5)
            l.line([(128 - side * 34, 122), (128 - side * 32, 131)], INK, 3)
        # Muzzle shading and nose.
        l.poly([(110, 182), (128, 176), (146, 182), (128, 210)], (226, 220, 206))
        l.poly([(116, 190), (140, 190), (128, 204)], INK)
        l.line([(128, 204), (128, 212)], INK, 2.5)
        l.line([(92, 112), (110, 118)], deep, 3)
        l.line([(164, 112), (146, 118)], deep, 3)
        l.line(head + [head[0]], INK, 3.5)
        for ear in (ear_l, mirror(ear_l)):
            l.line([ear[0], ear[1], ear[2]], INK, 3.5)

    c.clipped(field, paint)
    return c.finish()


# ---------------------------------------------------------------------------
# Hades: a skull before a flame, on a coffin-shaped plate.
# ---------------------------------------------------------------------------

def hades():
    c = Canvas()
    shape = [(90, 26), (166, 26), (214, 90), (178, 230), (78, 230), (42, 90)]
    field = c.badge(shape, light=(150, 28, 20), dark=(30, 10, 10), split=((30, 40), (226, 220)))

    bone = (232, 222, 194)
    shade = (176, 160, 128)
    flame_o = (246, 120, 20)
    flame_y = (252, 204, 60)

    flame = catmull([
        (128, 30), (140, 62), (158, 44), (162, 82), (184, 70), (178, 116), (190, 150),
        (66, 150), (78, 116), (72, 70), (94, 82), (98, 44), (116, 62),
    ])
    inner = catmull([
        (128, 58), (136, 84), (148, 74), (150, 104), (164, 102), (158, 140),
        (98, 140), (92, 102), (106, 104), (108, 74), (120, 84),
    ])
    cranium = catmull([
        (128, 74), (158, 80), (176, 104), (178, 136), (168, 156), (160, 168),
        (152, 182), (104, 182), (96, 168), (88, 156), (78, 136), (80, 104), (98, 80),
    ])
    jaw = catmull([(104, 176), (152, 176), (154, 196), (146, 212), (128, 218), (110, 212), (102, 196)])

    def paint(l):
        l.poly(flame, flame_o)
        l.poly(inner, flame_y)
        l.poly(jaw, shade)
        l.poly(cranium, bone)
        # Temples shaded under the brow.
        l.poly(catmull([(80, 120), (92, 112), (96, 140), (88, 156), (80, 140)]), shade)
        l.poly(catmull([(176, 120), (164, 112), (160, 140), (168, 156), (176, 140)]), shade)
        for side in (1, -1):
            socket = catmull([(128 - side * 8, 128), (128 - side * 18, 114), (128 - side * 36, 114),
                              (128 - side * 42, 128), (128 - side * 34, 146), (128 - side * 16, 146)])
            l.poly(socket, INK)
        l.poly([(128, 148), (120, 166), (136, 166)], INK)
        # Teeth along the upper and lower jaw.
        for x in range(108, 150, 8):
            l.line([(x, 176), (x, 186)], INK, 2.5)
        l.line([(104, 186), (152, 186)], INK, 2.5)
        for x in range(112, 148, 8):
            l.line([(x, 186), (x, 198)], INK, 2.5)
        l.line([(100, 96), (116, 88)], (250, 246, 230), 3)

    def outline(l):
        l.line(flame + [flame[0]], INK, 3)
        l.line(jaw + [jaw[0]], INK, 3)
        l.line(cranium + [cranium[0]], INK, 3.5)

    c.clipped(field, paint)
    c.clipped(field, outline)
    return c.finish()


def second(img: Image.Image) -> Image.Image:
    """The squeezed patch for the other shoulder."""
    (a, b, _), (d, e, _) = SECOND
    # Place the badge centre at SECOND_CENTRE: x' = A (x - 128) + centre.
    det = a * e - b * d
    ia, ib = e / det, -b / det
    id_, ie = -d / det, a / det
    cx, cy = SECOND_CENTRE
    # PIL wants the inverse map: output (u, v) -> input (x, y).
    coeffs = (ia, ib, 128 - ia * cx - ib * cy, id_, ie, 128 - id_ * cx - ie * cy)
    big = img.resize((SIZE * 4, SIZE * 4), Image.LANCZOS)
    scaled = (coeffs[0], coeffs[1], coeffs[2] * 4, coeffs[3], coeffs[4], coeffs[5] * 4)
    out = big.transform((SIZE * 4, SIZE * 4), Image.AFFINE, scaled, resample=Image.BICUBIC, fillcolor=NEUTRAL)
    return out.resize((SIZE, SIZE), Image.LANCZOS)


SQUADS = {"falcon": falcon, "fox": fox, "hades": hades}


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--out", type=Path, default=OUT)
    parser.add_argument("--preview", type=Path, help="also write a contact sheet (PNG) of every patch")
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    sheet = Image.new("RGB", (SIZE * len(SQUADS), SIZE * 2), NEUTRAL)
    for i, (name, draw) in enumerate(SQUADS.items()):
        first = draw()
        other = second(first)
        first.save(args.out / f"decal_{name}.tga", compression="tga_rle")
        other.save(args.out / f"decal_{name}2.tga", compression="tga_rle")
        sheet.paste(first, (i * SIZE, 0))
        sheet.paste(other, (i * SIZE, SIZE))
    if args.preview:
        sheet.save(args.preview)


if __name__ == "__main__":
    main()
