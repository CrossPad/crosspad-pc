"""Apps for CrossPad in Python: docs/runtime-apps.md has the whole story.

    from crosspad_app import App, label

    app = App()

    @app.on_start
    def start(w, h):
        app.ui(label("hi", "Press a pad"))

    @app.on_pad
    def pad(pad, velocity):             # velocity 0: let go
        app.set("hi", text="Pad %d" % (pad + 1))
        app.note(pad, velocity)

    app.run()

CrossPad runs the file as a process of its own and talks to it over stdin and
stdout, one JSON object a line. Handlers run one after another on the thread
that called run(). print() goes to CrossPad's log. An exception ends the app;
CrossPad shows it.
"""
import base64
import json
import os
import queue
import sys
import threading
import time

__all__ = ["App", "label", "button", "slider", "switch", "list_", "bar", "rgb565"]


def label(id, text):
    return {"id": id, "type": "label", "text": text}


def button(id, text):
    return {"id": id, "type": "button", "text": text}


def slider(id, text="", min=0, max=100, value=0):
    return {"id": id, "type": "slider", "text": text, "min": min, "max": max, "value": value}


def switch(id, text="", value=False):
    return {"id": id, "type": "switch", "text": text, "value": int(value)}


def list_(id, items, text="", value=0):
    return {"id": id, "type": "list", "text": text, "items": list(items), "value": value}


def bar(id, text="", min=0, max=100, value=0):
    return {"id": id, "type": "bar", "text": text, "min": min, "max": max, "value": value}


def rgb565(rgb):
    """Bytes of R, G, B, one each, as the canvas's 16-bit pixels."""
    out = bytearray(len(rgb) // 3 * 2)
    out[0::2] = bytes((g << 3 & 0xE0) | b >> 3 for g, b in zip(rgb[1::3], rgb[2::3]))
    out[1::2] = bytes((r & 0xF8) | g >> 5 for r, g in zip(rgb[0::3], rgb[1::3]))
    return bytes(out)


class App:
    """sharp: sizes and positions are in the display's own pixels, for a
    canvas as sharp as the screen when CrossPad runs with --hires. Otherwise
    they are the 320 pixels wide ones of the device, whatever the display."""

    def __init__(self, sharp=False):
        # The real stdout is CrossPad's; print() must not write into it.
        self._out = os.fdopen(os.dup(1), "wb")
        sys.stdout = sys.stderr
        self._handlers = {}
        self._timers = []       # [interval, due, function]
        self._events = queue.Queue()
        self._running = False
        self._sharp = sharp
        self._scale = 1.0
        self.width = self.height = 0

    # ---- What happens: each takes a function and returns it, a decorator ----

    def _on(self, event):
        def keep(f):
            self._handlers[event] = f
            return f
        return keep

    on_start = property(lambda self: self._on("start"))         # f(width, height)
    on_stop = property(lambda self: self._on("stop"))           # f(): two seconds to tidy up
    on_pad = property(lambda self: self._on("pad"))             # f(pad 0-15, velocity 1-127, 0 let go)
    on_pressure = property(lambda self: self._on("pressure"))   # f(pad, 0-127)
    on_encoder = property(lambda self: self._on("encoder"))     # f(-1 or 1), without widgets to turn to
    on_button = property(lambda self: self._on("button"))       # f(pressed), the encoder's, likewise
    on_widget = property(lambda self: self._on("widget"))       # f(id, value)
    on_touch = property(lambda self: self._on("touch"))         # f(x, y, pressed) on the canvas

    def every(self, seconds):
        """Decorator: f() every so many seconds."""
        def keep(f):
            self._timers.append([seconds, time.monotonic() + seconds, f])
            return f
        return keep

    # ---- What the app does ----

    def _send(self, type, **fields):
        fields["t"] = type
        # On a line of its own whatever a library printed before it.
        try:
            self._out.write(b"\n" + json.dumps(fields, separators=(",", ":")).encode() + b"\n")
            self._out.flush()
        except OSError:         # CrossPad has gone, the end of stdin follows
            pass

    def ui(self, *widgets):
        """The widgets on the screen, in place of those there were."""
        self._send("ui", widgets=widgets)

    def set(self, id, **changes):
        """Change text=, value= or items= of one widget."""
        self._send("set", id=id, **changes)

    def canvas(self, picture, x=0, y=0):
        """Draw a PIL image, or (width, height, rgb565 bytes), under the widgets."""
        if not isinstance(picture, tuple):
            picture = picture.size + (rgb565(picture.convert("RGB").tobytes()),)
        w, h, data = picture
        self._send("canvas", x=x, y=y, w=w, h=h, cw=self.width, ch=self.height,
                   rgb565=base64.b64encode(data).decode())

    def leds(self, colors):
        """Up to 16 pad colours, "#rrggbb" or (r, g, b); None: CrossPad's own."""
        self._send("leds", colors=[c if c is None or isinstance(c, str) else "#%02x%02x%02x" % tuple(c)
                                   for c in colors])

    def note(self, pad, velocity=100):
        """Play a pad of the current kit or instrument; velocity 0 lets go."""
        self._send("note", pad=pad, velocity=velocity)

    def quit(self):
        """Back to the launcher, once the handler returns."""
        self._running = False

    # ---- The loop ----

    def _read(self):
        rest = b""
        while True:
            data = os.read(0, 65536)
            if not data:
                self._events.put(None)
                return
            *lines, rest = (rest + data).split(b"\n")
            for line in lines:
                self._events.put(json.loads(line))

    def _dispatch(self, m):
        t = m["t"]
        if t == "start":
            size = ("pw", "ph") if self._sharp else ("w", "h")
            self.width, self.height = m[size[0]], m[size[1]]
            self._scale = self.width / m["w"]
            args = (self.width, self.height)
        elif t == "touch":
            args = (int(m["x"] * self._scale), int(m["y"] * self._scale), m["pressed"])
        else:
            args = {"pad": ("pad", "velocity"), "pressure": ("pad", "value"), "encoder": ("step",),
                    "button": ("pressed",), "widget": ("id", "value")}.get(t)
            if args is None:
                return
            args = [m[k] for k in args]
        if t in self._handlers:
            self._handlers[t](*args)

    def run(self):
        """Until CrossPad closes the app or quit()."""
        self._running = True
        threading.Thread(target=self._read, daemon=True).start()
        while self._running:
            due = min((t[1] for t in self._timers), default=None)
            try:
                m = self._events.get(timeout=None if due is None else max(0, due - time.monotonic()))
                if m is None:
                    break
                self._dispatch(m)
            except queue.Empty:
                pass
            now = time.monotonic()
            for t in self._timers:
                if self._running and now >= t[1]:
                    t[1] = max(t[1] + t[0], now)    # ticks missed are gone
                    t[2]()
        if "stop" in self._handlers:
            self._handlers["stop"]()
