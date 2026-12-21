"""Build the simulator's front picture and its live layers from the render.

    python3 compose.py <render.png>      (render_glb.py's output; needs Pillow)

Writes into src/stm32_emu/front/:
  front.png          the window: background, device, everything that never moves
  pad_face.png       A8 masks tinted with a pad's LED colour: the cap,
  pad_hot.png        the light's hot middle over the LED,
  pad_glow.png       and what spills onto the board around it
  knob.png           the encoder knob, turned by the simulator
  knob_light.png     the light on the knob, which does not turn with it
  FrontGeometry.hpp  where all of it sits
"""
import math, random, sys
from pathlib import Path
from PIL import Image, ImageChops, ImageDraw, ImageFilter

sys.path.insert(0, str(Path(__file__).parent))
sys.dont_write_bytecode = True
import geometry as g

OUT = Path(__file__).resolve().parents[2] / 'src' / 'stm32_emu' / 'front'
SS = 4
P = g.PPMM


def shrink(img, size):
    mode = img.mode
    if mode == 'RGBA':
        return img.convert('RGBa').resize(size, Image.LANCZOS).convert('RGBA')
    return img.resize(size, Image.LANCZOS)


def disc(size, cx, cy, r, value):
    m = Image.new('L', (size, size), 0)
    ImageDraw.Draw(m).ellipse([cx - r, cy - r, cx + r, cy + r], fill=value)
    return m


def rrect(size, half, radius, value=255):
    """A centred rounded square, antialiased."""
    m = Image.new('L', (size * SS, size * SS), 0)
    c = size * SS / 2
    ImageDraw.Draw(m).rounded_rectangle([c - half * SS, c - half * SS, c + half * SS, c + half * SS],
                                        radius * SS, fill=value)
    return shrink(m, (size, size))


def paint(canvas, colour, alpha, pos):
    canvas.paste(Image.new('RGB', alpha.size, colour), pos, alpha)


def whole(v):
    return int(math.floor(v + 0.5))


# ── the window ──────────────────────────────────────────────────────────
render = shrink(Image.open(sys.argv[1]).convert('RGBA'), (g.WIN_W, g.WIN_H))
front = Image.new('RGB', (g.WIN_W, g.WIN_H), (23, 23, 26))

shadow = render.getchannel('A').point(lambda a: a * 150 // 255)
shadow = ImageChops.offset(shadow, 3, 9).filter(ImageFilter.GaussianBlur(11))
paint(front, (0, 0, 0), shadow, (0, 0))
front.paste(render, (0, 0), render)

# The dimple over each pad's LED.
dim = Image.new('L', (g.WIN_W * 2, g.WIN_H * 2), 0)
for y in g.PAD_Y_MM:
    for x in g.PAD_X_MM:
        cx, cy, r = g.win_x(x) * 2, g.win_y(y) * 2, 2.3 * P * 2
        ImageDraw.Draw(dim).ellipse([cx - r, cy - r, cx + r, cy + r], fill=20)
dim = shrink(dim, (g.WIN_W, g.WIN_H)).filter(ImageFilter.GaussianBlur(1.6))
paint(front, (60, 60, 80), dim, (0, 0))

# The screws' cross recess and the light on the head, which the render's flat
# lighting leaves faint.
def screw(cx, cy, turn, strength):
    size = 40
    n = size * SS
    c, r = n / 2, 2.3 * P * SS
    cross = Image.new('L', (n, n), 0)
    d = ImageDraw.Draw(cross)
    for half_l, half_w in ((1.45, 0.29), (0.29, 1.45)):
        d.rounded_rectangle([c - half_l * P * SS, c - half_w * P * SS,
                             c + half_l * P * SS, c + half_w * P * SS], 0.2 * P * SS, fill=255)
    cross = cross.rotate(turn, Image.BICUBIC)
    head = disc(n, c, c, r, 255)
    pos = (whole(cx) - size // 2, whole(cy) - size // 2)
    lit = disc(n, c - 0.7 * r, c - 0.8 * r, r, int(150 * strength)).filter(ImageFilter.GaussianBlur(r / 2.2))
    paint(front, (255, 255, 255), shrink(ImageChops.multiply(lit, head), (size, size)), pos)
    dark = disc(n, c + 0.6 * r, c + 0.75 * r, r, int(120 * strength)).filter(ImageFilter.GaussianBlur(r / 2.5))
    paint(front, (20, 18, 30), shrink(ImageChops.multiply(dark, head), (size, size)), pos)
    paint(front, (34, 32, 42), shrink(cross.point(lambda v: v * 215 // 255), (size, size)), pos)


for x, y, turn in g.SCREWS:
    screw(g.win_x(x), g.win_y(y), turn, 1.0)
for x, y, turn in g.PAD_SCREWS:
    screw(g.win_x(x), g.win_y(y), turn, 0.55)

# The knob stands 11 mm above the board: its shadow stays put while it turns.
kx, ky, kr = g.win_x(g.KNOB_X_MM), g.win_y(g.KNOB_Y_MM), g.KNOB_MM / 2 * P
ks = Image.new('L', (g.WIN_W, g.WIN_H), 0)
ImageDraw.Draw(ks).ellipse([kx - kr + 7, ky - kr + 13, kx + kr + 7, ky + kr + 13], fill=100)
paint(front, (8, 0, 20), ks.filter(ImageFilter.GaussianBlur(7)), (0, 0))

OUT.mkdir(parents=True, exist_ok=True)
front.save(OUT / 'front.png', optimize=True)

# ── pads ────────────────────────────────────────────────────────────────
FACE, GLOW = 72, 128
half, rad = g.PAD_MM * P / 2, g.PAD_CORNER_MM * P

# The cap: full in the middle, a little less where the silicone meets the hole.
face = rrect(FACE, half, rad)
soft = rrect(FACE, half - 5, rad).filter(ImageFilter.GaussianBlur(4))
face = ImageChops.multiply(face, soft.point(lambda v: 196 + v * 59 // 255))
face.save(OUT / 'pad_face.png', optimize=True)

hot = Image.new('L', (FACE, FACE))
for y in range(FACE):
    for x in range(FACE):
        d = math.hypot(x + 0.5 - FACE / 2, y + 0.5 - FACE / 2)
        hot.putpixel((x, y), round(255 * math.exp(-(d / 18.0) ** 2)))
ImageChops.multiply(hot, rrect(FACE, half, rad)).save(OUT / 'pad_hot.png', optimize=True)

glow = rrect(GLOW, half + 3, rad + 3).filter(ImageFilter.GaussianBlur(10))
glow = ImageChops.multiply(glow, ImageChops.invert(rrect(GLOW, half + 0.5, rad)))
glow.save(OUT / 'pad_glow.png', optimize=True)

# ── knob ────────────────────────────────────────────────────────────────
K = 96                                  # sprite; the knob is 89 px across
n = K * SS
c, R = n / 2, kr * SS
rng = random.Random(7)
knob = Image.new('RGBA', (n, n), (0, 0, 0, 0))
d = ImageDraw.Draw(knob)
# knurled side, seen from above as a toothed rim
TEETH = 40
pts = []
for i in range(TEETH * 4):
    a = 2 * math.pi * i / (TEETH * 4)
    r = R if (i % 4) in (1, 2) else R - 1.7 * SS
    pts.append((c + r * math.cos(a), c + r * math.sin(a)))
d.polygon(pts, fill=(36, 24, 100, 255))
for i in range(TEETH):
    a = 2 * math.pi * (i + 0.375) / TEETH
    d.line([(c + (R - 7 * SS) * math.cos(a), c + (R - 7 * SS) * math.sin(a)),
            (c + (R - 0.6 * SS) * math.cos(a), c + (R - 0.6 * SS) * math.sin(a))],
           fill=(92, 76, 186, 255), width=round(2.2 * SS))
top = R - 6 * SS
d.ellipse([c - top, c - top, c + top, c + top], fill=(58, 42, 142, 255))
# the printed part's grain
for _ in range(1500):
    a, r = rng.random() * 2 * math.pi, math.sqrt(rng.random()) * (top - 2 * SS)
    x, y, s = c + r * math.cos(a), c + r * math.sin(a), rng.uniform(0.5, 1.1) * SS
    shade = rng.choice([(44, 30, 114), (72, 56, 160), (86, 70, 178), (50, 36, 126)])
    d.ellipse([x - s, y - s, x + s, y + s], fill=shade + (255,))
# the mark that shows the turn
my = c - top + 9 * SS
d.ellipse([c - 3.6 * SS, my - 3.6 * SS, c + 3.6 * SS, my + 3.6 * SS], fill=(214, 208, 250, 255))
shrink(knob, (K, K)).save(OUT / 'knob.png', optimize=True)

light = Image.new('RGBA', (n, n), (0, 0, 0, 0))
topmask = disc(n, c, c, top, 255)
hi = disc(n, c - 12 * SS, c - 15 * SS, 20 * SS, 58).filter(ImageFilter.GaussianBlur(14 * SS))
light.paste((235, 230, 255, 255), (0, 0), ImageChops.multiply(hi, disc(n, c, c, R, 255)))
lo = ImageChops.subtract(disc(n, c, c, R - SS, 120), disc(n, c - 9 * SS, c - 12 * SS, R, 255))
lo = lo.filter(ImageFilter.GaussianBlur(5 * SS))
light.alpha_composite(Image.composite(Image.new('RGBA', (n, n), (6, 0, 30, 255)),
                                      Image.new('RGBA', (n, n), (6, 0, 30, 0)),
                                      ImageChops.multiply(lo, disc(n, c, c, R - SS, 255))).convert('RGBA'))
# the chamfer round the top
rim = Image.new('RGBA', (n, n), (0, 0, 0, 0))
rd = ImageDraw.Draw(rim)
box = [c - top, c - top, c + top, c + top]
rd.arc(box, 150, 330, fill=(190, 180, 250, 130), width=round(1.6 * SS))
rd.arc(box, -30, 150, fill=(10, 4, 40, 140), width=round(1.6 * SS))
light.alpha_composite(rim.filter(ImageFilter.GaussianBlur(0.6 * SS)))
shrink(light, (K, K)).save(OUT / 'knob_light.png', optimize=True)

# ── where it all goes ───────────────────────────────────────────────────
def arr(values):
    return '{' + ', '.join(str(v) for v in values) + '}'

body_l, body_t = g.win_x(-g.BODY_W_MM / 2), g.win_y(g.BODY_H_MM / 2)
lines = [
    '// Written by scripts/device_front/compose.py from geometry.py. Window pixels.',
    '#pragma once',
    '#include <cstdint>',
    '',
    'namespace emu_front {',
    '',
    f'constexpr int32_t WIN_W = {g.WIN_W}, WIN_H = {g.WIN_H};',
    f'constexpr int32_t LCD_X = {g.LCD_X}, LCD_Y = {g.LCD_Y}, LCD_W = {g.LCD_W}, LCD_H = {g.LCD_H};',
    f'constexpr int32_t BODY_X = {whole(body_l)}, BODY_Y = {whole(body_t)};',
    f'constexpr int32_t BODY_W = {whole(g.BODY_W_MM * P)}, BODY_H = {whole(g.BODY_H_MM * P)};',
    '',
    '// pad centres: columns left to right, rows top to bottom',
    f'constexpr int32_t PAD_CX[4] = {arr(whole(g.win_x(x)) for x in g.PAD_X_MM)};',
    f'constexpr int32_t PAD_CY[4] = {arr(whole(g.win_y(y)) for y in g.PAD_Y_MM)};',
    f'constexpr int32_t PAD_SIZE = {whole(g.PAD_MM * P)}, PAD_RADIUS = {whole(g.PAD_CORNER_MM * P)};',
    '',
    f'constexpr int32_t KNOB_CX = {whole(kx)}, KNOB_CY = {whole(ky)}, KNOB_D = {whole(g.KNOB_MM * P)};',
    '',
    '// connectors: along the top edge, down the left edge, right edge, bottom edge',
    *(f'constexpr int32_t {k.upper()}_X = {whole(g.win_x(v))};' for k, v in g.JACK_TOP_X_MM.items()),
    *(f'constexpr int32_t {k.upper()}_Y = {whole(g.win_y(v))};' for k, v in g.JACK_LEFT_Y_MM.items()),
    f'constexpr int32_t POWER_Y = {whole(g.win_y(g.POWER_Y_MM))};',
    f'constexpr int32_t SDCARD_X = {whole(g.win_x(g.SDCARD_X_MM))};',
    '',
    '} // namespace emu_front',
    '',
]
(OUT / 'FrontGeometry.hpp').write_text('\n'.join(lines))
for f in sorted(OUT.iterdir()):
    print(f.name, f.stat().st_size)
