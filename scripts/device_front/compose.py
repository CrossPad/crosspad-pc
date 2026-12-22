"""Build the simulator's front picture and its live layers from the render.

    python3 compose.py <render.png>      (render_glb.py's output; needs Pillow)

Writes into src/stm32_emu/front/:
  front.png          the window: background, device, everything that never moves
  pad_face.png       A8 masks tinted with a pad's LED colour: the cap,
  pad_hot.png        the light's hot middle over the LED,
  pad_glow.png       and what spills onto the board around it
  knob.png           the encoder knob, turned by the simulator
  knob_light.png     the light on the knob, which does not turn with it
  cable_<jack>.png   the plug in each socket and its cable, out of the window
  ghost_*.png        A8 outline of a plug, where a socket is empty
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

# The screws: black, flat heads flush with the board, with a hex socket. No dome
# and no shadow: only the thin gap round the head and the chamfer's glint.
def screw(cx, cy, turn, strength):
    size = 40
    n = size * SS
    c, r = n / 2, 2.4 * P * SS
    pos = (whole(cx) - size // 2, whole(cy) - size // 2)

    def put(colour, mask):
        paint(front, colour, shrink(mask, (size, size)), pos)

    def hexagon(radius, dx=0.0, dy=0.0):
        m = Image.new('L', (n, n), 0)
        ImageDraw.Draw(m).regular_polygon((c + dx, c + dy, radius), 6, rotation=turn, fill=255)
        return m

    def ring(outer, inner, dx, dy):
        """The part of a ring towards (dx, dy)."""
        return ImageChops.subtract(disc(n, c, c, outer, 255), disc(n, c - dx * SS, c - dy * SS, inner, 255))

    put((10, 4, 20), disc(n, c, c, r + 0.8 * SS, 255))
    put((31, 31, 35), disc(n, c, c, r, 255))
    put((120, 121, 134), ring(r, r, -0.6, -0.7).point(lambda v: int(v * 0.55 * strength)))
    # the socket: its walls dark, the far edge catching the light
    socket = 1.28 * P * SS
    put((104, 105, 116), hexagon(socket + 0.5 * SS, 0.5 * SS, 0.6 * SS).point(lambda v: int(v * 0.6 * strength)))
    put((5, 5, 6), hexagon(socket))
    floor = ImageChops.multiply(hexagon(socket * 0.8, 0.8 * SS, 1.0 * SS), hexagon(socket))
    put((17, 17, 20), floor.filter(ImageFilter.GaussianBlur(0.8 * SS)))


# The four between the pads sit deep in the case, at the bottom of a hole in the
# front: mostly shadow, the head's far side just visible.
def sunk_screw(cx, cy, turn):
    size = 40
    n = size * SS
    c, r = n / 2, 2.4 * P * SS
    pos = (whole(cx) - size // 2, whole(cy) - size // 2)

    def put(colour, mask):
        paint(front, colour, shrink(ImageChops.multiply(mask, hole), (size, size)), pos)

    hole = disc(n, c, c, r, 255)
    rim = ImageChops.subtract(disc(n, c, c, r + 0.7 * SS, 255), disc(n, c - 0.7 * SS, c - 0.8 * SS, r, 255))
    paint(front, (122, 84, 172), shrink(rim.point(lambda v: v * 130 // 255), (size, size)), pos)
    put((5, 3, 8), hole)
    put((16, 15, 19), disc(n, c + 0.5 * SS, c + 0.6 * SS, 0.8 * r, 255))
    socket = Image.new('L', (n, n), 0)
    ImageDraw.Draw(socket).regular_polygon((c + 0.5 * SS, c + 0.6 * SS, 1.05 * P * SS), 6, rotation=turn, fill=255)
    put((3, 3, 4), socket)
    # the front's shadow down the hole, from the upper left
    shade = ImageChops.subtract(hole, disc(n, c + 0.34 * r, c + 0.42 * r, 0.86 * r, 255))
    put((3, 1, 6), shade.filter(ImageFilter.GaussianBlur(2.2 * SS)))


# The walls' screws, seen from the side: heads hardly thicker than a sheet.
def wall_screw(cx, cy, dx, dy):
    """At the wall's edge point (cx, cy), standing out towards (dx, dy)."""
    half, out, size = 13, g.WALL_SCREW_HEAD_MM * P, 40
    x0, y0 = math.floor(cx) - size // 2, math.floor(cy) - size // 2
    img = Image.new('RGBA', (size * SS, size * SS), (0, 0, 0, 0))
    px = img.load()
    for j in range(size * SS):
        for i in range(size * SS):
            x, y = x0 + (i + .5) / SS - cx, y0 + (j + .5) / SS - cy
            o, a = x * dx + y * dy, x * dy - y * dx          # out of the wall, along it
            if not 0 <= o <= out or abs(a) > half - max(0.0, o - out + 1.0) * 1.2:
                continue
            t = a / half
            k = 0.45 + 0.55 * math.sqrt(1 - t * t)           # a disc seen edge on
            c = 74 if o > out - 0.9 else 50                  # the rim's glint
            px[i, j] = (round(c * k), round(c * k), round((c + 7) * k), 255)
    pic = shrink(img, (size, size))
    front.paste(pic, (x0, y0), pic)


body_l, body_t = g.win_x(-g.BODY_W_MM / 2), g.win_y(g.BODY_H_MM / 2)
body_r, body_b = g.win_x(g.BODY_W_MM / 2), g.win_y(-g.BODY_H_MM / 2)
for s in (-1, 1):
    x, y = g.WALL_SCREW_X_MM * s, g.WALL_SCREW_Y_MM * s
    wall_screw(g.win_x(x), body_t, 0, -1)
    wall_screw(g.win_x(x), body_b, 0, 1)
    wall_screw(body_l, g.win_y(y), -1, 0)
    wall_screw(body_r, g.win_y(y), 1, 0)

for x, y, turn in g.SCREWS:
    screw(g.win_x(x), g.win_y(y), turn, 1.0)
for x, y, turn in g.PAD_SCREWS:
    sunk_screw(g.win_x(x), g.win_y(y), turn)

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
# A plain printed cylinder: 18 shallow round flutes down its side, a soft edge
# and a flat grainy top. The flutes and the grain are what shows it turn.
K = 96                                  # sprite; the knob is 89 px across
n = K * SS
c, R = n / 2, kr * SS
rng = random.Random(7)
FLUTES, FLUTE_R = 18, 0.55 * P * SS

body = disc(n, c, c, R, 255)
d = ImageDraw.Draw(body)
for i in range(FLUTES):
    a = 2 * math.pi * i / FLUTES
    x, y = c + (R + 0.25 * FLUTE_R) * math.cos(a), c + (R + 0.25 * FLUTE_R) * math.sin(a)
    d.ellipse([x - FLUTE_R, y - FLUTE_R, x + FLUTE_R, y + FLUTE_R], fill=0)

knob = Image.new('RGB', (n, n), (45, 35, 112))
# the rounded edge falls away from the top
top = R - 4.5 * SS
fall = ImageChops.invert(disc(n, c, c, top, 255)).filter(ImageFilter.GaussianBlur(2.4 * SS))
paint(knob, (27, 20, 74), fall.point(lambda v: v * 200 // 255), (0, 0))
grain = Image.new('RGBA', (n, n), (0, 0, 0, 0))
d = ImageDraw.Draw(grain)
for _ in range(2600):
    a, r = rng.random() * 2 * math.pi, math.sqrt(rng.random()) * R
    x, y, s = c + r * math.cos(a), c + r * math.sin(a), rng.uniform(0.5, 1.2) * SS
    d.ellipse([x - s, y - s, x + s, y + s],
              fill=rng.choice([(30, 22, 84), (66, 54, 146), (88, 76, 176), (36, 27, 96)]) + (rng.randint(50, 125),))
grain = grain.filter(ImageFilter.GaussianBlur(0.6 * SS))
knob.paste(grain, (0, 0), grain)
knob.putalpha(body.filter(ImageFilter.GaussianBlur(0.3 * SS)))
shrink(knob, (K, K)).save(OUT / 'knob.png', optimize=True)

light = Image.new('RGBA', (n, n), (0, 0, 0, 0))
inside = disc(n, c, c, R - 0.5 * SS, 255)
def shine(colour, mask):
    layer = Image.new('RGBA', (n, n), colour + (0,))
    layer.putalpha(ImageChops.multiply(mask, inside))
    light.alpha_composite(layer)
shine((228, 224, 255), disc(n, c - 13 * SS, c - 16 * SS, 21 * SS, 52).filter(ImageFilter.GaussianBlur(13 * SS)))
far = ImageChops.subtract(inside, disc(n, c - 6 * SS, c - 8 * SS, R, 255)).filter(ImageFilter.GaussianBlur(5 * SS))
shine((5, 0, 26), far.point(lambda v: v * 150 // 255))
near = ImageChops.subtract(disc(n, c, c, R - 2 * SS, 255), disc(n, c + 2.2 * SS, c + 2.8 * SS, R - 2 * SS, 255))
shine((196, 188, 250), near.filter(ImageFilter.GaussianBlur(1.8 * SS)).point(lambda v: v * 105 // 255))
shrink(light, (K, K)).save(OUT / 'knob_light.png', optimize=True)

# ── plugs and cables ────────────────────────────────────────────────────
# Drawn along an axis that leaves the device: u is the distance from the wall,
# t the place across, -1 .. 1. A part is (length, half width at its start, at
# its end, colour, how flat it is, highlight, length of its rounded far end).
CW = 84                                  # sprite across the cable
BLACK, RUBBER, METAL = (50, 50, 56), (40, 40, 45), (176, 178, 188)
GREY, LIGHT = (196, 197, 204), (176, 177, 185)
BLUE = (62, 132, 226)

JACK35 = ((4, 12, 12, METAL, 1, .9, 0), (3, 18, 20.5, BLACK, 1.2, .25, 0),
          (47, 20.5, 20.5, BLACK, 1.2, .25, 5), (15, 12.5, 9, RUBBER, 1, .2, 0))
MIDI35 = JACK35[:2] + ((38, 20.5, 20.5, BLACK, 1.2, .25, 0), (4, 20.5, 20.5, BLUE, 1.2, .3, 0),
                       (5, 20.5, 20.5, BLACK, 1.2, .25, 4), JACK35[3])
USBC = ((6, 28, 28, METAL, 4, .8, 0), (2, 29, 31, GREY, 4, .25, 0),
        (42, 31, 31, GREY, 4, .25, 7), (15, 13, 10, LIGHT, 1, .2, 0))


def cable(length, parts, colour, half, lean, curve, light_side):
    """The plug and its cable, the wall at the bottom, `length` px long. lean:
    how far the cable has gone sideways at the window's edge."""
    w, h = CW * SS, length * SS
    img = Image.new('RGBA', (w, h), (0, 0, 0, 0))
    px = img.load()
    plug = sum(p[0] for p in parts)
    for row in range(h):
        u = (h - row - 0.5) / SS
        cx, start = 0.0, 0.0
        for size, w0, w1, col, flat, gloss, cap in parts:
            if u < start + size:
                v = (u - start) / size
                hw = w0 + (w1 - w0) * v
                left = start + size - u
                if left < cap:           # the rounded shoulder
                    hw -= cap - math.sqrt(cap * cap - (cap - left) ** 2)
                if col in (RUBBER, LIGHT) and int((u - start) / 2.5) % 2:
                    hw -= 1.2            # the strain relief's ribs
                break
            start += size
        else:
            v = (u - plug) / (length - plug)
            cx = lean * v * v * (3 - 2 * v) + curve * math.sin(math.pi * v)
            col, hw, flat, gloss = colour, half, 1, .22
        for x in range(max(0, int((CW / 2 + cx - hw) * SS) - 1), min(w, int((CW / 2 + cx + hw) * SS) + 2)):
            t = ((x + 0.5) / SS - CW / 2 - cx) / hw
            if abs(t) >= 1:
                continue
            s = -t * light_side          # 1 on the lit side
            roll = abs(t) ** (2 * flat)
            shade = 0.98 + 0.30 * s * (1 if flat < 2 else 0.35) - 0.62 * roll * (0.6 if s > 0 else 1)
            spec = gloss * math.exp(-((s - 0.42) / 0.17) ** 2)
            px[x, row] = tuple(min(255, max(0, round(k * shade + 255 * spec * 0.5))) for k in col) + (255,)
    return img


def with_shadow(img, dx, dy):
    a = img.getchannel('A')
    sh = Image.new('L', img.size, 0)
    sh.paste(a, (dx * SS, dy * SS))
    out = Image.new('RGBA', img.size, (0, 0, 0, 0))
    out.putalpha(sh.filter(ImageFilter.GaussianBlur(4 * SS)).point(lambda v: v * 130 // 255))
    out.alpha_composite(img)
    return out


def outline(length, parts):
    """A plug's shape as a thin line, white on black."""
    flat = cable(length, parts, BLACK, 0.1, 0, 0, 1).getchannel('A')
    flat.paste(0, (0, 0, flat.width, (length - round(sum(p[0] for p in parts))) * SS))
    return ImageChops.subtract(flat, flat.filter(ImageFilter.MinFilter(2 * SS + 1)))


TOP, SIDE = whole(body_t), whole(body_l)
for name, parts, colour, half, lean, curve in (
        ('in1', JACK35, BLACK, 7.5, -13, -2), ('in2', JACK35, BLACK, 7.5, 7, 2),
        ('usb', USBC, LIGHT, 8, -5, 3), ('midi_in', MIDI35, BLACK, 7.5, 5, -3),
        ('midi_out', MIDI35, BLACK, 7.5, 14, 2)):
    pic = with_shadow(cable(TOP, parts, colour, half, lean, curve, 1), 3, 6)
    shrink(pic, (CW, TOP)).save(OUT / f'cable_{name}.png', optimize=True)
for name, lean, curve in (('out1', 3, -3), ('out2', 9, 2)):
    # drawn upright with the light from the other side, then laid to the left
    pic = cable(SIDE, JACK35, BLACK, 7.5, lean, curve, -1).transpose(Image.ROTATE_90)
    shrink(with_shadow(pic, 3, 6), (SIDE, CW)).save(OUT / f'cable_{name}.png', optimize=True)

pic = with_shadow(cable(SIDE, USBC, LIGHT, 8, -12, -2, -1).transpose(Image.ROTATE_90), 3, 6)
shrink(pic, (SIDE, CW)).save(OUT / 'cable_usb2.png', optimize=True)

G = 74
shrink(outline(G, JACK35), (CW, G)).save(OUT / 'ghost_jack.png', optimize=True)
shrink(outline(G, USBC), (CW, G)).save(OUT / 'ghost_usb.png', optimize=True)
shrink(outline(G, JACK35).transpose(Image.ROTATE_90), (G, CW)).save(OUT / 'ghost_side.png', optimize=True)
shrink(outline(G, USBC).transpose(Image.ROTATE_90), (G, CW)).save(OUT / 'ghost_usb2.png', optimize=True)
# nothing plugs into it on a computer: an outline only
I2C = ((13, 23, 23, GREY, 4, .2, 2),)
shrink(outline(G, I2C).transpose(Image.ROTATE_90), (G, CW)).save(OUT / 'ghost_i2c.png', optimize=True)

# ── where it all goes ───────────────────────────────────────────────────
def arr(values):
    return '{' + ', '.join(str(v) for v in values) + '}'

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
    f'constexpr int32_t RESET_X = {whole(g.win_x(g.RESET_X_MM))};',
    '',
    '} // namespace emu_front',
    '',
]
(OUT / 'FrontGeometry.hpp').write_text('\n'.join(lines))
for f in sorted(OUT.iterdir()):
    print(f.name, f.stat().st_size)
