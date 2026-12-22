"""Sixteen steps, a pad each; every step plays its own pad. The encoder is the
tempo: with no widget to turn to, its turns come here."""
import time

from crosspad_app import App, bar, label

app = App()
steps = [False] * 16
bpm = 120
at = -1             # the step that sounds
sounding = False
next_step = 0.0


def show():
    app.leds(["#ffffff" if i == at else "#0030ff" if on else "#000000" for i, on in enumerate(steps)])


def show_tempo():
    app.set("bpm", text="Tempo %d" % bpm, value=bpm)


@app.on_start
def start(w, h):
    app.ui(label("help", "Pads: steps on and off. Encoder: tempo."), bar("bpm", "Tempo %d" % bpm, 40, 240, bpm))
    show()


@app.on_pad
def pad(pad, velocity):
    if velocity:
        steps[pad] = not steps[pad]
        show()


@app.on_encoder
def encoder(step):
    global bpm
    bpm = max(40, min(240, bpm + step))
    show_tempo()


@app.every(0.005)
def tick():
    global at, sounding, next_step
    now = time.monotonic()
    length = 60 / bpm / 4
    if sounding and now >= next_step - length / 2:
        app.note(at, 0)
        sounding = False
    if now < next_step:
        return
    next_step = max(next_step + length, now)
    at = (at + 1) % 16
    if steps[at]:
        app.note(at, 100)
        sounding = True
    show()


app.run()
