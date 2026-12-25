#!/usr/bin/env python3
"""Walk every screen of the simulator with the encoder and the power button.

    scripts/encoder_walk.py [--core] [--apps A,B] [--mode lcd|wide|hires|fullhires] [--jobs N]

The rule it checks is in crosspad-gui's components/nav_group.h: with nothing
but encoder_rotate, encoder_press, encoder_release and power_click, every
control on every screen is reached, the focus is always on something, on
screen, not covered, and drawn.

From each app's first screen the walk goes round the encoder's group, presses
every item, follows what opens and comes back with the power click. Each app
runs in a simulator of its own, headless, with a scratch profile and a small
card, so pressing Delete is fine. Per screen it reports:

  lost         no object of the encoder's group has the focus
  off-screen   the focused object is scrolled out or cut off
  covered      something else is drawn over the middle of it
  invisible    the picture is the same with the focus and without
  weak         the mark of the focus hardly differs from what is beside it (contrast under 3:1)
  two marks    something else on the screen stands out as if it had the focus too
  unreachable  a control a finger can use, in no group the encoder is on
  trapped      a value being edited that a press does not let go of

Exit 0 when nothing was found, 1 otherwise, 2 when a simulator died.
"""
import argparse
import base64
import collections
import concurrent.futures
import json
import math
import os
import re
import socket
import struct
import subprocess
import sys
import tempfile
import time
import wave
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MODES = {"lcd": ["--lcd"], "wide": ["--fullscreen"], "hires": ["--lcd", "--hires"],
         "fullhires": ["--fullscreen", "--hires"]}
BAR_H = 40                      # crosspad-gui's top bar, 320x240 pixels
CORE = ["home", "drawer", "Settings", "Mixer", "Sampler"]
# Pressing these ends the simulator, or reaches past it: the network, a port, a radio.
NEVER = re.compile(r"power off|quit|restart|reboot|recovery|factory|update|install|download|switch to|"
                   r"boot |start this|run tests|check now|flash|full ?screen|remove|refresh|\b(dis)?connect\b|scan", re.I)
# A field of pads is played with the pads; an item of it stands for all.
PAD_FIELD = 12
# Not in the encoder's group on purpose, with its own way to the same thing (places and sizes in 320x240 pixels).
OTHER_WAY = [
    ("Sequencer", r"^obj 0,\d+ \d+x\d+$"),          # the bar strip: POS, held, opens the scene window
    ("Sampler", r"^(obj|button) .*\d{3}x\d+"),       # the wave: FILE beside it; the editor's: START and END
    ("Arrange|Song", r"^obj \d+,\d+ \d+x(14|26)$|press a pad"),   # the ruler: POS; the strip: the rows under it
    ("Recorder|Slicer", r"^obj \d+,\d+ \d{3}x"),     # the wave: START and END, SEL and MOVE
    (".*", r"^list_(button|text)"),                 # the explorer's other pane: into a folder and back
]# What opens when the encoder is held on an item instead of clicked.
HOLD = [("home", r"^obj '\w "), ("Sequencer", r"'POS ")]

NOTE = "note"                   # said, but nothing found
Finding = collections.namedtuple("Finding", "app screen kind what")


# ── a simulator ────────────────────────────────────────────────────────────

def tone(path, hz, seconds=0.5, rate=48000):
    path.parent.mkdir(parents=True, exist_ok=True)
    with wave.open(str(path), "wb") as w:
        w.setparams((1, 2, rate, 0, "NONE", ""))
        w.writeframes(b"".join(struct.pack("<h", int(12000 * math.sin(2 * math.pi * hz * i / rate)))
                               for i in range(int(rate * seconds))))


def make_card(card):
    """A card with a drum kit, an instrument, a take and nothing of anybody's."""
    def pads(sample):
        return [{"note": i, "color": 2162448, "color_pressed": 2162448, "choke_group": 0, "volume": 20, "pan": 0,
                 "playbackMode": 1, "cycle": False, "samples": sample(i)} for i in range(16)]

    kits = card / "crosspad/kits"
    head = {"author": "walk", "description": "", "version": "", "created_at": "", "type": 0}
    for n in range(4):
        for name in ("Walk drums", "Walk drums 2"):
            tone(kits / name / f"SAMPLES/s{n}.wav", 220 * (n + 1))
    for name in ("Walk drums", "Walk drums 2"):
        (kits / name / "kit.json").write_text(json.dumps(
            {"name": name, **head, "pads": pads(lambda i: [f"SAMPLES/s{i % 4}.wav"])}))
    tone(kits / "Walk keys/z69.wav", 440, 1.0)
    (kits / "Walk keys/kit.json").write_text(json.dumps({
        "name": "Walk keys", **head, "engine": "pitched",
        "instrument": {"zones": [{"sample": "z69.wav", "root": 69, "loop_start": 0, "loop_end": 0}],
                       "pad_notes": list(range(60, 76)), "base_note": 60, "release_ms": 100, "attack_ms": 2,
                       "max_voices": 8},
        "pads": pads(lambda i: [])}))
    tone(card / "crosspad/recordings/rec_001.wav", 330, 2.0)


class Sim:
    def __init__(self, mode="lcd", binary=None, display=None, args=(), card=None, prefs=None, env=None):
        self.tmp = tempfile.TemporaryDirectory(prefix="encwalk")
        profile = Path(self.tmp.name)
        make_card(profile / "card")
        if card:
            card(profile / "card")
        (profile / "device_preferences.json").write_text(json.dumps(
            {"sdcard_path": str(profile / "card"), "pw_takeover_default": False, "fullscreen_hint_shown": True}))
        (profile / "preferences.json").write_text(json.dumps(
            {"cfg_system/usb_autoconn": 0, **(prefs or {})}))   # a real board stays alone
        with socket.socket() as s:         # one the system says is free: other walks run on the same computer
            s.bind(("127.0.0.1", 0))
            port = s.getsockname()[1]
        env = dict(os.environ, CROSSPAD_REMOTE_PORT=str(port), CROSSPAD_PROFILE_DIR=str(profile),
                   CROSSPAD_NO_MIDI="1", CROSSPAD_AUDIO="off", CROSSPAD_NO_SPLASH="1", CROSSPAD_REMOTE_REQUIRED="1",
                   SDL_VIDEODRIVER="dummy", SDL_RENDER_DRIVER="software", **(env or {}))
        if display:
            env.update(SDL_VIDEODRIVER="x11", DISPLAY=display)
        self.log = profile / "log"
        self.proc = subprocess.Popen([str(binary or ROOT / "bin/CrossPad"), *MODES[mode], *args], env=env,
                                     stdout=open(self.log, "w"), stderr=subprocess.STDOUT)
        self.port, self.sock, self.slow = port, None, 1.0
        end = time.time() + 90
        while time.time() < end:
            if self.proc.poll() is not None:
                break
            try:
                if self.cmd("ping").get("ok"):
                    return
            except OSError:
                time.sleep(0.2)
        raise RuntimeError("the simulator did not start:\n" + self.log.read_text(errors="replace")[-2000:])

    def cmd(self, verb, **kw):
        if self.sock is None:
            self.sock = socket.create_connection(("127.0.0.1", self.port), timeout=15)
            self.file = self.sock.makefile("rwb")
        self.file.write(json.dumps({"cmd": verb, **kw}).encode() + b"\n")
        self.file.flush()
        line = self.file.readline()
        if not line:
            raise RuntimeError("the simulator went away:\n" + self.log.read_text(errors="replace")[-3000:])
        return json.loads(line)

    def close(self):
        if self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(8)
            except subprocess.TimeoutExpired:
                self.proc.kill()
        self.tmp.cleanup()

    def wait(self, seconds):
        """Time for the UI, longer on a busy computer: as much as its answers take longer than on an idle one."""
        time.sleep(seconds * self.slow)

    def group(self):
        """enc_group, which the UI's own thread answers: how long it takes is how busy the UI is."""
        start = time.time()
        g = self.cmd("enc_group")
        self.slow = 0.7 * self.slow + 0.3 * min(12.0, max(1.0, (time.time() - start) / 0.015))
        return g

    def taken(self, seconds):
        """The UI has read what the encoder did, and had @p seconds to act and draw."""
        end = time.time() + 20
        while self.group().get("pending", 0) and time.time() < end:
            time.sleep(0.01)
        self.wait(seconds)

    # what a hand does
    def rotate(self, n):
        self.cmd("encoder_rotate", delta=-n)
        self.taken(0.045)

    def press(self, held=0.0):
        self.cmd("encoder_press")
        self.wait(held)
        self.cmd("encoder_release")
        self.taken(0.1)

    def back(self):
        self.cmd("power_click")
        self.wait(0.15)

    def picture(self, r):
        return base64.b64decode(self.cmd("screenshot", format="raw", x=r[0], y=r[1], w=r[2], h=r[3]).get("data", ""))


# ── a screen ───────────────────────────────────────────────────────────────

def plain(text):
    """Text without the symbols of the icon font."""
    return re.sub(r"[^\x20-\x7e]+", " ", text or "").strip()


class Screen:
    """What is on the display (ui_tree) and in the encoder's group (enc_group)."""

    def __init__(self, sim):
        t, g = sim.cmd("ui_tree"), sim.group()
        self.app, self.editing, self.nodes = t["running"], g["editing"], t["nodes"]
        self.lcd = (0, 0, t["lcd"]["w"], t["lcd"]["h"])
        self.scale = max(1, int(4 * min(self.lcd[2] / 320, self.lcd[3] / 240)) / 4) if self.lcd[2] != 480 else 1
        self.bar_h = BAR_H * self.scale + 2
        self.group = g["items"]
        self.node = {n["nav"]: n for n in self.nodes if n["nav"] >= 0}
        self.live = [o["i"] for o in self.group if not o["skipped"]]
        self.focus = g["focus"] if g["focus"] >= 0 else None

    def on_bar(self, i):
        return self.group[i]["bar"]

    def items(self):
        """The screen's own part of the group: the top bar's keys follow it."""
        return [i for i in self.live if not self.on_bar(i)]

    def ancestors(self, n):
        while n["parent"] >= 0:
            n = self.nodes[n["parent"]]
            yield n

    def visible(self, n):
        """How much of the object can be seen, 0..1 (of what fits into its containers)."""
        rect = lambda o: (o["x"], o["y"], o["x"] + o["w"], o["y"] + o["h"])
        x1, y1, x2, y2 = rect(n)
        w, h = max(1, x2 - x1), max(1, y2 - y1)
        for c in [self.lcd, *map(rect, self.ancestors(n))]:
            x1, y1, x2, y2 = max(x1, c[0]), max(y1, c[1]), min(x2, c[2]), min(y2, c[3])
            w, h = min(w, max(1, c[2] - c[0])), min(h, max(1, c[3] - c[1]))
        return max(0, x2 - x1) * max(0, y2 - y1) / (w * h)

    def words(self, n):
        """Every label in the object."""
        at = self.nodes.index(n)
        inside, out = {at}, []
        for i in range(at, len(self.nodes)):
            m = self.nodes[i]
            if i != at and m["parent"] not in inside:
                break
            inside.add(i)
            if m["cls"] in ("label", "dropdown", "textarea", "checkbox"):
                out.append(plain(m["text"]))
        return " ".join(w for w in out if w)

    def name(self, n):
        text = self.words(n)
        if text:
            return f"{n['cls']} '{text[:32]}'"
        place = "{} {},{} {}x{}".format(n["cls"], *(round(n[k] / self.scale) for k in "xywh"))
        if not n["text"]:                  # a slider, a switch: what the row beside it says
            for a in self.ancestors(n):
                if a["h"] <= self.lcd[3] / 3 and self.words(a):
                    return f"{place} of '{self.words(a)[:32]}'"
        return place

    def label(self, i):
        if i in self.node:
            return self.name(self.node[i])
        o = self.group[i]
        return f"'{plain(o['label'])[:32]}' {o['x']},{o['y']} {o['w']}x{o['h']}"

    def shape(self):
        """What makes this screen this screen: its items, whatever their values."""
        return collections.Counter((self.group[i]["w"], self.group[i]["h"],
                                    re.sub(r"[\d.+-]+", "#", plain(self.group[i]["label"]))[:16])
                                   for i in self.items())

    def field(self, n):
        """One of a grid of pads."""
        like = [m for m in self.nodes if m["acts"] and abs(m["w"] - n["w"]) < 3 and m["h"] == n["h"]]
        return len(like) >= PAD_FIELD and len({m["x"] for m in like}) >= 4

    def unreachable(self):
        """What a finger can use and the encoder cannot."""
        out = []
        for n in self.nodes:
            if not (n["acts"] and n["hit"]) or n["disabled"] or n["nav"] >= 0 or n["y"] + n["h"] <= self.bar_h:
                continue
            if any(a["nav"] >= 0 for a in self.ancestors(n)):
                continue                   # part of something the encoder presses as a whole
            if any(a is n for m in self.node.values() for a in self.ancestors(m)):
                continue                   # a box round things the encoder reaches
            if n["w"] * n["h"] > 0.5 * self.lcd[2] * self.lcd[3] or n["w"] * n["h"] <= 16 * self.scale ** 2:
                continue                   # the ground of a window, tapped to close it; a knob object, not to be seen
            if any(re.search(app, self.app) and re.search(what, self.name(n)) for app, what in OTHER_WAY):
                continue
            if self.visible(n) >= 0.5 and not self.field(n):
                out.append(n)
        return out


def alike(a, b):
    """0..1: the share of items two screens have in common."""
    if not a and not b:
        return 1.0
    return sum((a & b).values()) / max(1, sum((a | b).values()))


def differ(a, b):
    """Pixels that changed by more than a shade."""
    if len(a) != len(b):
        return 1 << 20
    if a == b:
        return 0
    return sum(1 for i in range(0, len(a), 4)
               if abs(a[i] - b[i]) + abs(a[i + 1] - b[i + 1]) + abs(a[i + 2] - b[i + 2]) > 40)


# ── the mark of the focus, on the picture ──────────────────────────────────

LIN = [(v / 255 / 12.92 if v <= 10 else ((v / 255 + 0.055) / 1.055) ** 2.4) for v in range(256)]


class Picture:
    """The whole display, BGRA."""

    def __init__(self, sim, lcd):
        self.w, self.h = lcd[2], lcd[3]
        self.px = sim.picture(lcd)

    def at(self, x, y):
        i = (y * self.w + x) * 4
        return self.px[i:i + 3]

    def crop(self, n):
        return b"".join(self.px[(y * self.w + n["x"]) * 4:(y * self.w + n["x"] + n["w"]) * 4]
                        for y in range(n["y"], n["y"] + n["h"]))


def contrast(a, b):
    """WCAG's ratio of two BGR colours, 1..21."""
    la, lb = (0.0722 * LIN[c[0]] + 0.7152 * LIN[c[1]] + 0.2126 * LIN[c[2]] for c in (a, b))
    return (max(la, lb) + 0.05) / (min(la, lb) + 0.05)


def stands_out(a, b, area):
    """Pixels of a crop that contrast with the other's by 3:1, up to @p area of them."""
    n = 0
    for i in range(0, min(len(a), len(b)), 4):
        if a[i:i + 3] != b[i:i + 3] and contrast(a[i:i + 3], b[i:i + 3]) >= 3:
            n += 1
            if n >= area:
                break
    return n


def readable(lit, plain, n, scale):
    """Whether the focus on @p n can be told: a line round it, light against dark on both of its sides, or a filled
    area that changed."""
    def line(xy):
        """Along a cut across the edge: the changed run has two light-dark steps, counting its neighbours."""
        cut = [p for p in xy if 0 <= p[0] < lit.w and 0 <= p[1] < lit.h]
        changed = [k for k, p in enumerate(cut) if lit.at(*p) != plain.at(*p)]
        if not changed:
            return False
        run = [lit.at(*p) for p in cut[max(0, changed[0] - 1):changed[-1] + 2]]
        if changed[-1] == len(cut) - 1:
            run.append(b"\0\0\0")          # the display ends there
        own = [lit.at(*cut[k]) for k in changed]
        if any(contrast(p, q) >= 7 for p, q in zip(own, own[1:])):
            return True                    # two lines, light and dark: they read on anything
        steps, last = 0, run[0]
        for c in run[1:]:
            if contrast(last, c) >= 3:
                steps, last = steps + 1, c
        return steps >= 2

    r, x1, y1, x2, y2 = int(13 * scale), n["x"], n["y"], n["x"] + n["w"] - 1, n["y"] + n["h"] - 1
    sides = [0, 0, 0, 0]
    for part in (0.25, 0.4, 0.5, 0.6, 0.75):
        x, y = x1 + int(n["w"] * part), y1 + int(n["h"] * part)
        sides[0] += line([(x, y1 + d) for d in range(min(r, n["h"] // 2), -r, -1)])
        sides[1] += line([(x, y2 - d) for d in range(min(r, n["h"] // 2), -r, -1)])
        sides[2] += line([(x1 + d, y) for d in range(min(r, n["w"] // 2), -r, -1)])
        sides[3] += line([(x2 - d, y) for d in range(min(r, n["w"] // 2), -r, -1)])
    if sum(k >= 3 for k in sides) >= 2:
        return True
    fill = n["w"] * n["h"] // 5
    return stands_out(lit.crop(n), plain.crop(n), fill) >= fill


# ── the walk ───────────────────────────────────────────────────────────────

class Walk:
    def __init__(self, sim, app, budget=1e9, verbose=False, shots=None, presses=1 << 30):
        self.sim, self.app, self.end, self.presses = sim, app, time.time() + budget, presses
        self.verbose, self.shots = verbose, shots
        self.found, self.seen, self.path, self.pressed = {}, [], [], set()
        self.checked = 0

    def note(self, kind, what):
        f = Finding(self.app, " > ".join(self.path) or "first", kind, what)
        if f not in self.found:
            self.found[f] = True
            if self.verbose:
                print("  ", *f[1:], sep=" | ", flush=True)

    def home(self):
        for _ in range(12):
            r = self.sim.cmd("power_click")
            self.sim.wait(0.1)
            if r.get("context") == "none":
                break
        self.sim.wait(0.2)

    def open(self):
        self.home()
        if self.app == "drawer":
            self.sim.cmd("drag", x1=160, y1=2, x2=160, y2=150, ms=200)   # the hold's first stop is the transport
            self.sim.wait(1.0)
        elif self.app != "home":
            self.sim.cmd("app_start", name=self.app)
            self.sim.wait(1.0)
        return Screen(self.sim)

    def run(self):
        self.sim.cmd("kit_load", kit=0)     # the pads' apps ask for a kit first
        self.sim.wait(1.0)
        for _ in range(6):                 # again when a press changed the first screen for good
            s = self.open()
            if self.app not in ("home", "drawer") and s.app == "-":
                self.sim.wait(2.0)
                s = Screen(self.sim)
                if s.app == "-":
                    self.note("lost", "the app did not open")
                    break
            if self.screen(s, []) or self.spent():
                break
        self.home()

    def spent(self):
        return self.presses <= 0 or time.time() > self.end

    def same(self, s, app, shape):
        return s.app == app and alike(s.shape(), shape) > 0.6

    def screen(self, s, route):
        """Check a screen seen for the first time, then press everything on it. False: not all of it."""
        self.seen.append((s.app, s.shape()))
        if self.verbose:
            print(f"[{self.app}] {' > '.join(self.path) or 'first'}: {len(s.items())} items", flush=True)
        if self.shots:
            name = re.sub(r"[^\w-]+", "_", "-".join([self.app, *self.path]))[:120]
            (self.shots / f"{name}.png").write_bytes(base64.b64decode(self.sim.cmd("screenshot")["data"]))
        self.sim.cmd("seq", action="stop")   # PLAY was pressed too: a running clock is a different picture each time
        for _ in range(12):                # a message over the screen goes first
            top = [k for k, n in enumerate(s.nodes) if n["parent"] == -1][1:]
            if not any(n["parent"] in top and not n["hit"] for n in s.nodes):
                break
            self.sim.wait(0.4)
            s = Screen(self.sim)
        s = self.ring(s)
        app, shape = s.app, s.shape()
        if len(self.path) >= 6:
            return True
        like = collections.defaultdict(list)
        for i in s.items():
            like[s.group[i]["w"], s.group[i]["h"]].append(i)
        pads = [i for same in like.values() for i in same[1:]
                if len(same) >= PAD_FIELD and len({s.group[k]["x"] for k in same}) >= 4]
        skip = set(pads)
        if self.app == "home" and not self.path:   # its tiles start the apps: More is a page of its own
            skip = {i for i in s.items() if "More" not in s.label(i)}
        for i in s.items():
            if i in skip:
                continue
            if self.spent():
                self.note(NOTE, "not everything was pressed")
                return False
            for held in (0, 0.7):
                if not self.press_item(app, shape, i, route, held):
                    return False
        return True

    def ring(self, s):
        """Once round the screen's items: the focus is somewhere, seen, drawn."""
        for n in s.unreachable():
            self.note("unreachable", s.name(n))
        if not s.live:
            if any(n["acts"] and n["hit"] and n["y"] + n["h"] > s.bar_h for n in s.nodes):
                self.note("lost", "nothing here for the encoder")
            return s
        if s.focus is None:
            self.note("lost", "nothing has the focus when it opens")
        elif s.on_bar(s.focus) and s.items():
            self.note("lost", "opens with the focus on the top bar")
        self.looks = []
        items = s.items()
        if items and self.go(items[0]):
            for _ in range(len(items) + 1):
                s = Screen(self.sim)
                if s.focus is None:
                    self.note("lost", "nothing has the focus on the way round")
                    self.sim.rotate(1)
                    continue
                if s.focus not in items:
                    break
                items.remove(s.focus)
                self.checked += 1
                self.check(s)              # and a step on
        for i in items:
            s = Screen(self.sim)
            if i not in s.items():
                continue
            if self.go(i):
                self.checked += 1
                self.check(Screen(self.sim))
            else:
                self.note("unreachable", s.label(i) + " (in the group, never focused)")
        s = Screen(self.sim)
        bar = [i for i in s.live if s.on_bar(i)]
        if bar and self.go(bar[0]):
            for i in bar:
                s = Screen(self.sim)
                if s.focus != i:
                    break
                self.check(s)
        self.spin()
        self.one_mark()
        return Screen(self.sim)

    def spin(self):
        """Quick turns, several steps in one read: only a text to scroll may hold the encoder unpressed."""
        for n in (3, 5, -4, 7, -9):
            self.sim.rotate(n)
            s = Screen(self.sim)
            if s.editing and s.focus is not None and (
                    s.on_bar(s.focus) or s.node.get(s.focus, {}).get("cls") == "button"):
                self.note("trapped", f"a quick turn leaves the encoder on {s.label(s.focus)}")
                self.leave_edit(s)
                return

    def look(self, s, n):
        """The display with the focus on @p n, kept for one_mark()."""
        i = s.focus
        below = lambda s: [m for m in s.nodes if m["y"] > s.bar_h]   # the bar's figures never rest
        p, still = Picture(self.sim, s.lcd), 0
        for _ in range(40):                # at rest, a list scrolling to the focus too, and the widgets of the picture
            self.sim.wait(0.04)
            now, q = Screen(self.sim), Picture(self.sim, s.lcd)
            still = still + 1 if q.px == p.px and below(now) == below(s) else 0
            s, p = now, q
            if still == 2:
                break
        shown = set()                      # what a press reaches, what is in it and the boxes it is in
        for m in s.nodes:
            if m["hit"]:
                shown.update(map(id, [m, *s.ancestors(m)]))
        def said(m):                       # what tells it from another row of the list in the same place
            round_it = next((a for a in s.ancestors(m) if s.words(a) and a["w"] * a["h"] > m["w"] * m["h"]), m)
            return s.words(m) + "|" + s.words(round_it)[:40]
        boxes = [(m["cls"], m["x"], m["y"], m["w"], m["h"], said(m)) for m in s.nodes
                 if id(m) in shown and m["w"] * m["h"] < 0.4 * s.lcd[2] * s.lcd[3] and s.visible(m) == 1]
        p.scale = s.scale
        n = s.node.get(i) if s.focus == i else None   # where it is in this picture: the list may have scrolled
        if still == 2 and n and n["w"] * n["h"] > 16 * s.scale ** 2:   # a hidden knob object has its cursor elsewhere
            self.looks.append((s.name(n), n, p, boxes))
        return p

    def one_mark(self):
        """What looks as it does only here, stands out for it, and does not have the focus."""
        crops = collections.defaultdict(list)
        for k, (_, _, p, boxes) in enumerate(self.looks):
            for b in boxes:
                crops[b].append((k, p.crop(dict(zip("cxywh", b)))))
        for (cls, x, y, w, h, words), shots in crops.items():
            usual, often = collections.Counter(c for _, c in shots).most_common(1)[0]
            if often < 2:
                continue                   # never seen at rest: nothing to say
            for k, c in shots:
                name, f, p = self.looks[k][:3]
                m = 9 * p.scale            # the ring round a neighbour reaches in
                near = f["x"] - m < x + w and x - m < f["x"] + f["w"] and f["y"] - m < y + h and y - m < f["y"] + f["h"]
                lines = stands_out(c, usual, w * h // 3) if c != usual and not near else 0
                if w + h <= lines < w * h // 3:   # more is a tab or a key lit because it is the chosen one
                    self.note("two marks", f"{cls} {x},{y} {w}x{h} '{words[:20]}' beside {name}")
                    break

    def check(self, s):
        """The focused object, then one step on: seen, not covered, and drawn as focused."""
        i = s.focus
        for late in (0, 0.35):             # a second look, after what was moving came to rest
            self.sim.wait(late)
            s = Screen(self.sim)
            if s.focus != i:
                return
            n = s.node.get(i)
            if n and s.visible(n) >= 0.85 and (n["hit"] or not n["acts"]):
                break
        else:
            if n is None:
                self.note("off-screen", s.label(i))
            elif s.visible(n) < 0.85:
                self.note("off-screen", f"{s.name(n)} ({int(100 * s.visible(n))} % to be seen)")
            else:
                self.note("covered", s.name(n))
        if n is None:
            self.sim.rotate(1)
            return
        m = int(4 * s.scale)
        r = [max(0, n["x"] - m), max(0, n["y"] - m), n["w"] + 2 * m, n["h"] + 2 * m]
        whole = self.look(s, n)
        lit = self.sim.picture(r)
        self.sim.rotate(1)
        if s.editing:
            return                         # text that scrolls or a list: the turn was its own
        after = Screen(self.sim)
        o = after.node.get(i)
        if after.focus == i or len(s.live) < 2:
            return                         # nothing to compare with
        if o and after.visible(o) > 0.99:   # there still, or a step of the list away
            r[0] += o["x"] - n["x"]
            r[1] += o["y"] - n["y"]
            moved = (o["x"], o["y"]) != (n["x"], n["y"])
            told = lambda: differ(lit, self.sim.picture(r)) >= 12 and (
                moved or readable(whole, Picture(self.sim, s.lcd), n, s.scale))
            if told():
                return
            self.sim.rotate(-1)            # once more, with time to draw: a busy computer, a window sliding in
            self.sim.wait(0.3)
            whole, seen = Picture(self.sim, s.lcd), Screen(self.sim)
            f = seen.node.get(i)
            if seen.focus != i or not f:
                return self.sim.rotate(1)
            lit = self.sim.picture([max(0, f["x"] - m), max(0, f["y"] - m), n["w"] + 2 * m, n["h"] + 2 * m])
            self.sim.rotate(1)
            self.sim.wait(0.3)
            if not told():
                self.note("invisible" if differ(lit, self.sim.picture(r)) < 12 else "weak", s.name(n))
        else:                              # the step scrolled it away: step back, and compare with its like
            self.sim.rotate(-1)
            back = Screen(self.sim)
            f = back.node.get(i)
            like = [m for k, m in back.node.items() if k != i and f and (m["cls"], m["w"], m["h"]) ==
                    (f["cls"], f["w"], f["h"]) and back.visible(m) > 0.99]
            if back.focus == i and like:
                edge = lambda m: self.sim.picture([max(0, int(m["x"] - 10 * s.scale)), m["y"],
                                                   int(14 * s.scale), m["h"]])
                if differ(edge(f), edge(like[0])) < 6:
                    self.note("invisible", s.name(n))
            self.sim.rotate(1)

    def go(self, i):
        """The focus onto this place of the group; None when it cannot get there."""
        for _ in range(4):
            s = Screen(self.sim)
            if s.focus == i:
                return s
            if s.editing and not self.leave_edit(s):
                return None
            if i not in s.live:
                return None
            if s.focus not in s.live:
                self.sim.rotate(1)
                continue
            d = s.live.index(i) - s.live.index(s.focus)
            self.sim.rotate(d if abs(d) <= len(s.live) / 2 else d - int(math.copysign(len(s.live), d)))
        for _ in range(len(s.live) + 1):   # some are passed over by the group: one by one
            s = Screen(self.sim)
            if s.focus == i:
                return s
            if s.editing:
                self.leave_edit(s)
            self.sim.rotate(1)
        return None

    def leave_edit(self, s):
        """A press ends an edit, a power click at the latest. A scrolled page is left by turning."""
        n = s.node.get(s.focus)
        if n and (n["cls"] in ("obj", "image") or n["w"] * n["h"] <= 16 * s.scale ** 2):   # or a hidden knob object
            for _ in range(30):
                self.sim.rotate(4)
                t = Screen(self.sim)
                if not t.editing or t.focus != s.focus:
                    return True
            self.sim.press(0.7)            # a list that goes round: held, the encoder lets go of it
            return not Screen(self.sim).editing   # a game is all encoder
        app, shape = s.app, s.shape()
        self.sim.press(0.5)                # held, a value lets go without a click's side effect
        t = Screen(self.sim)
        if not t.editing:
            return True
        self.sim.press()
        t = Screen(self.sim)
        if not self.same(t, app, shape):   # the press chose something: that is its use
            self.sim.back()
            t = Screen(self.sim)
        for _ in range(2):                 # a control's fine step, then the control
            if t.editing:
                self.sim.back()
                t = Screen(self.sim)
        if t.editing and self.same(t, app, shape):
            self.note("trapped", s.label(s.focus) if s.focus is not None else "?")
            return False
        return True

    def press_item(self, app, shape, i, route, held=0):
        """Press one item, look at what came of it, return to the screen. False: the screen is gone."""
        if held and not any(a == self.app for a, _ in HOLD):
            return True
        s = self.go(i)
        if s is None or not self.same(s, app, shape):
            if self.verbose:
                print("     again", i, s and s.app, app, s and alike(s.shape(), shape), flush=True)
            return self.again(app, shape, route)
        label = s.label(i)
        what = (tuple(self.path), re.sub(r"[\d.+-]+", "#", label), held)
        if NEVER.search(label) or what in self.pressed:
            return True
        if held and not any(a == self.app and re.search(like, label) for a, like in HOLD):
            return True
        self.pressed.add(what)
        self.presses -= 1
        if self.verbose:
            print("     press", label, flush=True)
        self.sim.press(held)
        t = Screen(self.sim)
        if self.same(t, app, shape):
            if t.editing:
                self.sim.rotate(1)
                t = Screen(self.sim)
                self.sim.rotate(-1)
            if t.focus is None or t.focus not in t.node or t.visible(t.node[t.focus]) < 0.5:
                self.sim.wait(0.5)            # the net's turn (nav_watch_start())
                t = Screen(self.sim)
            if t.focus is None:
                self.note("lost", f"after pressing {label}")
            elif t.focus in t.node and t.visible(t.node[t.focus]) < 0.5 or t.focus not in t.node:
                self.note("off-screen", f"{t.label(t.focus)} after pressing {label}")
            return not t.editing or self.leave_edit(t) or self.again(app, shape, route)
        self.path.append(("hold " if held else "") + re.sub(r"^\w+ ", "", label).strip("'"))
        self.sim.wait(0.3)
        t = Screen(self.sim)
        if not any(a == t.app and alike(t.shape(), old) > 0.6 for a, old in self.seen) and t.app == app:
            self.screen(t, route + [i])
        # Out again the way a person goes: power clicks, until the screen is back.
        for _ in range(4):
            u = Screen(self.sim)
            if self.same(u, app, shape):
                self.path.pop()
                if u.focus is None:
                    self.note("lost", f"back from {label}")
                elif u.on_bar(u.focus):
                    self.note("lost", f"on the top bar, back from {label}")
                return True
            self.sim.back()
        self.path.pop()
        return self.again(app, shape, route)

    def again(self, app, shape, route):
        """From the start back to a screen that a press led away from."""
        s = self.open()
        for i in route:
            if self.go(i) is None:
                break
            self.sim.press()
            self.sim.wait(0.3)
            s = Screen(self.sim)
        if self.same(s, app, shape):
            return True
        return False


def walk_app(app, args):
    sim = Sim(args.mode, args.binary, args.display)
    try:
        w = Walk(sim, app, args.budget, args.verbose, args.shots, args.presses)
        try:
            w.run()
        except RuntimeError as e:
            w.found[Finding(app, " > ".join(w.path), "died", str(e)[-1500:])] = True
        return app, len(w.seen), w.checked, list(w.found)
    finally:
        sim.close()


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("--core", action="store_true", help="the screens that share crosspad-gui's parts: " + ", ".join(CORE))
    p.add_argument("--apps", help="comma-separated names (home, drawer or an app of app_list)")
    p.add_argument("--mode", choices=MODES, default="lcd",
                   help="320x240, the 480x270 of --fullscreen, a 1280x720 --hires window, or the monitor's own pixels")
    p.add_argument("--display", help="an X display to run on instead of none (a monitor for fullhires)")
    p.add_argument("--jobs", type=int, default=4)
    p.add_argument("--budget", type=float, default=1e9, help="seconds for one app")
    p.add_argument("--presses", type=int, help="items to press in one app (12 with --core, else all)")
    p.add_argument("--binary", type=Path)
    p.add_argument("--json", type=Path, help="write the findings here too")
    p.add_argument("--shots", type=Path, help="a picture of every screen into this directory")
    p.add_argument("-v", "--verbose", action="store_true")
    args = p.parse_args()
    args.presses = args.presses or (12 if args.core else 1 << 30)
    if args.shots:
        args.shots.mkdir(parents=True, exist_ok=True)
    if args.apps:
        apps = args.apps.split(",")
    elif args.core:
        apps = CORE
    else:
        sim = Sim(binary=args.binary)
        try:
            apps = ["home", "drawer"] + sorted(a["name"] if isinstance(a, dict) else a
                                               for a in sim.cmd("app_list")["apps"])
        finally:
            sim.close()

    found, died = [], False
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        jobs = [pool.submit(walk_app, a, args) for a in apps]
        for j in concurrent.futures.as_completed(jobs):
            app, screens, items, f = j.result()
            print(f"{app}: {screens} screens, {items} items, {sum(x.kind != NOTE for x in f)} findings", flush=True)
            for x in f:
                print(f"  {x.kind:12} {x.screen}: {x.what}", flush=True)
            found += [x for x in f if x.kind != NOTE]
            died |= any(x.kind == "died" for x in f)
    if args.json:
        args.json.write_text(json.dumps([x._asdict() for x in found], indent=1))
    sys.exit(2 if died else 1 if found else 0)


if __name__ == "__main__":
    main()
