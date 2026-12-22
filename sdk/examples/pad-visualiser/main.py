"""Sixteen discs on a canvas, one a pad: the harder the press, the bigger.
Sharp at any size of the window, and a finger or the mouse plays them too."""
from crosspad_app import App

app = App(sharp=True)
cell = left = 0
held = [0] * 16      # the velocities
finger = None        # the pad under it


def disc(pad, level):
    """Draws one pad's square: its disc at level 0-127."""
    size = cell
    middle, r = size / 2, size * (0.12 + 0.35 * level / 127)
    ink = (0x07FF if level else 0x3186).to_bytes(2, "little")
    rows = []
    for y in range(size):
        d = r * r - (y + 0.5 - middle) ** 2
        half = int(d ** 0.5) if d > 0 else 0
        side = bytes(2 * int(middle - half))
        row = side + ink * (2 * half)
        rows.append(row + bytes(2 * size - len(row)))
    # Pad 1 is at the bottom left.
    app.canvas((size, size, b"".join(rows)), left + pad % 4 * size, (3 - pad // 4) * size)


@app.on_start
def start(w, h):
    global cell, left
    cell = min(w, h) // 4
    left = (w - 4 * cell) // 2
    for pad in range(16):
        disc(pad, 0)
    app.leds(["#000000"] * 16)


@app.on_pad
def pad(pad, velocity):
    app.note(pad, velocity)
    disc(pad, velocity)
    held[pad] = velocity
    app.leds([(0, v, 2 * v) for v in held])



@app.on_touch
def touch(x, y, pressed):
    global finger
    column, row = (x - left) // cell, y // cell
    over = (3 - row) * 4 + column if pressed and 0 <= column < 4 and 0 <= row < 4 else None
    if over != finger:
        if finger is not None:
            pad(finger, 0)
        if over is not None:
            pad(over, 100)
        finger = over


app.run()
