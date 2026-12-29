#!/usr/bin/env python3
"""Every page of the apps, on a CrossPad and in its view.

As live_check.py: a simulator plays the CrossPad, another shows it (--follow),
headless and silent. For each app, everything on its first screen that can be
touched is touched on the CrossPad, and the two pictures are compared: first in
a view that saw it all (replay), then in one that comes only then (join), which
no input told how the app got there. Exits 1 when a picture differs. The apps
are walked side by side, about two minutes in all.

  python3 scripts/view_walk.py [--apps Sampler Mixer] [--only replay|join] [--out DIR]
"""
import argparse, json, os, sys, tempfile, time

from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from PIL import Image

from twin_check import ROOT, Sim, apart, save

APPS = ["-", "Sampler", "KitSelector", "Sequencer", "Song", "Arrange", "Mixer", "PadMixer", "Recorder", "Slicer", "PitchPlay",
        "DawControl", "Instructions", "Settings"]
# One app, one firmware kit: walked on that kit's own simulator (-DCROSSPAD_FW_KIT=<kit>), which has no home screen.
KITS = {"Acid": "acid", "Grain": "grain", "Drift": "drift", "FxPad": "fxpad", "Reps": "reps"}
SAME = 384          # of 76800 pixels: the design's 0.5 %
# The sound itself is not sent: the scope draws this computer's own.
SCOPE = {"Sampler": (142, 104, 296, 180)}


class Walk:
    def __init__(self, a, app, port):
        self.a, self.app, self.port, self.failed, self.lines = a, app, port, [], []
        self.out = os.path.join(a.out, app.replace(" ", "_").replace("-", "home"))
        os.makedirs(self.out, exist_ok=True)
        self.device = self.view = None

    def follow(self):
        self.view = Sim("view", self.a.binary, self.port + 1, ["--follow", f"tcp:127.0.0.1:{self.port + 2}", self.a.look], self.out)
        def there():
            t = self.view("twin")
            card = t.get("card", {})
            # While the CrossPad records, large files wait: what the screen needs is enough then.
            left = card.get("wanted_missing" if time.time() - began > 5 else "missing", 1)
            return t["view"] == "LIVE" and card.get("listed") and not left and not t["said"]
        began = time.time()
        Sim.wait(there, 20, "the view")

    def start(self):
        """The app from its first screen, as far as it does not remember another; the view with it: a verb that
        opens an app is no input, the view goes there by the state it asks for once a second."""
        where = lambda sim: sim("ui_tree")["running"]
        if self.app in KITS:            # no way home: started again, or walked on from where it is
            if not self.view:
                self.device.stop()
                self.device = self.crosspad()
            return
        d = self.device
        for _ in range(8):
            if where(d) == "-":
                break
            d("power_click")
            time.sleep(0.25)
        if self.app != "-":
            if self.view:
                Sim.wait(lambda: where(self.view) == "-", 4, "the view's home screen")
            d("app_start", name=self.app)
            Sim.wait(lambda: where(d) == self.app, 4, "the app")
        if self.view:
            Sim.wait(lambda: where(self.view) == where(d), 4, "the view's app")
        time.sleep(0.5)

    def crosspad(self):
        binary = self.a.binary
        if self.app in KITS:
            binary = os.path.join(os.path.dirname(binary), "CrossPad-" + KITS[self.app] + (".exe" if os.name == "nt" else ""))
            if not os.path.exists(binary):
                raise SystemExit(f"no {binary}: cmake -B build-{KITS[self.app]} -DCROSSPAD_FW_KIT={KITS[self.app]}")
        sim = Sim("device", binary, self.port, ["--lcd"], self.out, card=True, CROSSPAD_TWIN_LISTEN=str(self.port + 2))
        time.sleep(1)
        return sim

    def leave_view(self):
        self.view.stop()
        self.view = None

    def places(self):
        t = self.device("ui_tree")
        seen, out, alike = set(), [], {}
        for n in t["nodes"]:
            box = n["x"], n["y"], n["w"], n["h"]
            if n["interactive"] and n["hit"] and n["y"] >= (0 if self.app in KITS else 40) and n["y"] + n["h"] // 2 < 238 and n["w"] < 318 and box not in seen:
                seen.add(box)
                alike[n["w"], n["h"], n["cls"]] = alike.get((n["w"], n["h"], n["cls"]), 0) + 1
                if alike[n["w"], n["h"], n["cls"]] > 3 and not self.a.all:      # a grid of the same
                    continue
                out.append((*box, (n["text"] or n["cls"]).replace("\n", " ")))
        return t["running"], out

    def masked(self, f):
        if self.app not in SCOPE:
            return f
        im = Image.open(f).convert("RGB")
        x1, y1, x2, y2 = SCOPE[self.app]
        dark = im.crop(SCOPE[self.app]).getdata()
        if sum(max(p) < 40 for p in dark) < len(dark) * 0.6:       # a picture of the sample, not the scope
            return f
        im.paste((0, 0, 0), SCOPE[self.app])
        im.save(f[:-4] + "_m.png")
        return f[:-4] + "_m.png"

    def pictures(self, name):
        files = [os.path.join(self.out, f"{name}_{s}.png") for s in ("device", "view")]
        for _ in range(4):
            tick = self.device("twin")["tick"] + 120
            for sim in (self.device, self.view):
                sim("shot_at", tick=tick)
            for sim, f in zip((self.device, self.view), files):
                Sim.wait(lambda: sim("shot")["ready"], 5, f)
                save(sim("shot"), f)
            d = apart(*(self.masked(f) for f in files))[0]
            if d <= SAME:
                break
            time.sleep(0.3)
        return d

    def compare(self, name, what):
        d = self.pictures(name)
        here = [s("ui_tree")["running"] for s in (self.device, self.view)]
        # Firmware is the CrossPad's own business: the view says so instead of showing it.
        ok = d <= SAME or here == ["Firmware", "Firmware"]
        self.lines.append(f"{'ok  ' if ok else 'FAIL'} {self.app:10} {name:12} {d:6} px  {'/'.join(here):24} {what}")
        if not ok:
            self.failed.append(name)
        return ok

    def tap(self, p):
        x, y, w, h, _ = p
        self.device("click", x=x + w // 2, y=y + h // 2, space="lcd", hold_ms=60)
        time.sleep(0.7)

    def run(self):
        try:
            self.device = self.crosspad()
            if self.app not in KITS:    # a synth has no kits
                self.device("kit_load", kit=0)
                Sim.wait(lambda: self.device("kit_status")["current"] == 0, 10, "the kit")
            time.sleep(0.5)
            self.start()
            running, places = self.places()
            if self.a.only != "join":
                self.follow()
                self.compare("r_first", "the app's first screen")
                for i, p in enumerate(places):
                    self.start()
                    self.tap(p)
                    self.compare(f"r{i:02}", p[4])
                self.leave_view()
            if self.a.only != "replay":
                self.start()
                first = os.path.join(self.out, "first.png")
                save(self.device("screenshot"), first)
                self.follow(); self.compare("j_first", "the app's first screen"); self.leave_view()
                for i, p in enumerate(places):
                    self.start()
                    self.tap(p)
                    now = os.path.join(self.out, "now.png")
                    save(self.device("screenshot"), now)
                    if apart(first, now)[0] <= 60:        # nothing opened
                        continue
                    self.follow()
                    self.compare(f"j{i:02}", p[4])
                    self.leave_view()
        except (SystemExit, Exception) as e:
            self.lines.append(f"FAIL {self.app}: {type(e).__name__} {e}")
            self.failed.append("the walk")
        finally:
            for sim in (self.view, self.device):
                if sim:
                    sim.stop()
        return self

    def sheet(self):
        """What differs, the CrossPad's picture left."""
        rows = [n for n in self.failed if os.path.exists(os.path.join(self.out, n + "_view.png"))]
        if not rows:
            return
        cols = 3
        o = Image.new("RGB", (cols * 650, 246 * ((len(rows) + cols - 1) // cols)), (90, 0, 90))
        for i, n in enumerate(rows):
            for j, s in enumerate(("device", "view")):
                im = Image.open(os.path.join(self.out, f"{n}_{s}.png")).convert("RGB").resize((320, 240))
                o.paste(im, (i % cols * 650 + j * 322, i // cols * 246))
        o.save(os.path.join(self.out, "sheet.png"))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--binary", default=os.path.join(ROOT, "bin", "CrossPad" + (".exe" if os.name == "nt" else "")))
    ap.add_argument("--port", type=int, default=20100, help="three ports an app from here on are used")
    ap.add_argument("--apps", nargs="*", default=APPS)
    ap.add_argument("--only", choices=("replay", "join"))
    ap.add_argument("--all", action="store_true", help="every one of many alike too (16 pads)")
    ap.add_argument("--look", default="--lcd")
    ap.add_argument("--jobs", type=int, default=5)
    ap.add_argument("--out", default=None)
    a = ap.parse_args()
    a.out = os.path.abspath(a.out or tempfile.mkdtemp(prefix="view_walk_"))
    failed = 0
    with ThreadPoolExecutor(a.jobs) as pool:
        for w in pool.map(lambda x: Walk(a, x[1], a.port + 3 * x[0]).run(), enumerate(a.apps)):
            w.sheet()
            print("\n".join(w.lines), flush=True)
            failed += len(w.failed)
    print(f"{failed} differ" if failed else "all the same", a.out)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
