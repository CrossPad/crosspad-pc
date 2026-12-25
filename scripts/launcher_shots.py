#!/usr/bin/env python3
"""The launcher firmware's home screen in the simulator: its pictures, and what it does.

    scripts/launcher_shots.py OUT_DIR [--icons DIR] [--binary FILE] [--check] [--only PREFIX]

Runs development builds with --launcher-home (src/dev/LauncherDemo.hpp), each
headless, silent, on a port and with a profile of its own, and writes the
screens as 320x240 PNGs: the list with 0 to 120 firmwares, shelf and pad map
with 0 to 60, the update line, "did not start", the menu, Settings and a
firmware's options. DIR has the
icons, <kit>.png (platform-idf's config/profiles/icons has more than ours).

--check also drives them: everything reached with the encoder alone, nothing
drawn again at rest, the countdown and what stops it, a view switched meanwhile.
Exit 1 when something is not as it should be.
"""
import argparse
import base64
import sys
import time
from pathlib import Path

import encoder_walk
import fw_icon

ROOT = Path(__file__).resolve().parent.parent
COUNTS = (0, 1, 12, 13, 60)
LIST_COUNTS = (0, 1, 3, 8, 9, 23, 60, 120)
VERSIONS = {"full": "1.2.2", "reps": "0.2.0", "acid": "0.4.1", "grain": "0.2.1", "doom": "1.0.3", "pong": "1.1.0",
            "fxpad": "0.3.2", "drift": "0.3.0", "sdr": "0.1.4", "minimal": "1.2.2", "pianotiles": "10.12.3-rc1"}
PLACES = ("Store", "Updates", "Wi-Fi", "Setup")


class Home:
    """One simulator with the home of @p words on it."""

    def __init__(self, args, words):
        self.words = words

        def card(root):
            for kit, version in VERSIONS.items():
                png = next((d / f"{kit}.png" for d in args.icons if (d / f"{kit}.png").exists()), None)
                if png:
                    pkg = root / f"crosspad/firmware/{kit}-{version}"
                    pkg.mkdir(parents=True)
                    (pkg / "icon.bin").write_bytes(fw_icon.convert(png.read_bytes()))
        self.sim = encoder_walk.Sim(binary=args.binary, args=[f"--launcher-home={words}"], card=card,
                                    prefs={"cfg_wireless/wifi": 1}, env={"CROSSPAD_FAKE_BATTERY": "57"})
        self.start = time.time()

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.sim.close()

    def picture(self, file):
        file.write_bytes(base64.b64decode(self.sim.cmd("screenshot")["data"]))

    def texts(self):
        return [n["text"] for n in self.sim.cmd("ui_tree")["nodes"] if n.get("text")]

    def said(self):
        return [l[len("[launcher] "):] for l in self.sim.log.read_text(errors="replace").splitlines()
                if l.startswith("[launcher] ")]

    def at(self, seconds):
        time.sleep(max(0.0, self.start + seconds - time.time()))

    def steps(self, n):
        """Turned one by one, slowly enough not to go by letters."""
        for _ in range(abs(n)):
            self.sim.rotate(1 if n > 0 else -1)
            time.sleep(0.17)

    def menu(self):
        self.sim.cmd("click", x=30, y=18, space="lcd")
        self.sim.wait(0.3)

    def pad(self, number, held=0.08):
        self.sim.cmd("pad_press", pad=number - 1, velocity=100)
        time.sleep(held)
        self.sim.cmd("pad_release", pad=number - 1)
        time.sleep(0.15)


def pictures(args):
    out = args.out

    def one(name, words, *do, at_once=False):
        if not name.startswith(args.only):
            return
        with Home(args, words) as h:
            h.sim.wait(0.8)                  # the icons are there
            for step in do:
                step(h)
                if not at_once:
                    h.sim.wait(0.4)
            h.picture(out / f"{name}.png")
            print(name, flush=True)

    turn = lambda n: lambda h: h.sim.rotate(n)
    steps = lambda n: lambda h: h.steps(n)
    hold = lambda h: h.sim.press(0.7)
    menu = lambda h: h.menu()
    down = lambda n: lambda h: h.steps(n)
    press = lambda h: h.sim.press()
    for n in LIST_COUNTS:
        one(f"list_{n:03}_countdown", f"{n},list,update")
        one(f"list_{n:03}_waits", f"{n},list,from-firmware,up-to-date")
    for word in ("checking", "no-wifi", "updates", "off"):
        one(f"list_line_{word}", f"23,list,from-firmware,{word}")
    one("list_after_failure", "23,list,crashed,up-to-date", lambda h: h.sim.back())
    one("list_corner", "23,list,from-firmware,up-to-date", steps(-1))
    one("list_moved", "23,list,from-firmware,up-to-date", steps(6))
    one("list_end", "120,list,from-firmware,up-to-date", turn(60))
    one("list_letter", "120,list,from-firmware,up-to-date", turn(8), at_once=True)
    one("list_names", "23,list,names,from-firmware,updates", steps(3))
    one("list_same_name", "23,list,names,from-firmware,updates", turn(20), steps(-6))
    one("list_long_name", "23,list,names,from-firmware,updates", turn(20), steps(-1))
    one("list_from_pad_12", "60,pads,from-firmware,up-to-date", lambda h: h.pad(12))
    one("list_menu", "23,list,from-firmware,updates", menu)
    one("list_menu_no_wifi", "23,list,from-firmware,no-wifi", menu)
    one("list_menu_corner", "23,list,from-firmware,updates", menu, down(-1))
    one("list_settings", "23,list,from-firmware", menu, down(3), press)
    one("list_options", "23,list,from-firmware,update", hold)
    one("list_options_card", "23,list,from-firmware", steps(1), hold)
    one("list_options_long_name", "23,list,names,from-firmware", turn(20), steps(-1), hold)
    pad = lambda n, held=0.08: lambda h: h.pad(n, held)
    for view in ("shelf", "pads"):
        for n in COUNTS:
            one(f"{view}_{n:02}_countdown", f"{n},{view},update")
            one(f"{view}_{n:02}_waits", f"{n},{view},from-firmware,up-to-date")
        for word in ("checking", "no-wifi", "updates", "off"):
            one(f"{view}_line_{word}", f"12,{view},from-firmware,{word}")
        one(f"{view}_after_failure", f"12,{view},crashed,up-to-date", lambda h: h.sim.back())
    one("shelf_moved", "60,shelf,from-firmware,up-to-date", turn(6))
    one("shelf_long_name", "12,shelf,from-firmware,up-to-date", turn(7))
    one("shelf_no_icon", "12,shelf,from-firmware,up-to-date", turn(10))
    for i, place in enumerate(PLACES):
        one(f"shelf_end_{place.lower()}", "12,shelf,from-firmware,update", turn(12 + i))
    for cause in ("crashed", "hung", "low-power", "damaged"):
        one(f"failed_{cause}", f"12,shelf,{cause}")
    one("failed_nothing_else", "1,shelf,crashed")
    one("settings", "12,shelf,from-firmware", pad(16))
    one("options", "12,pads,from-firmware,update", pad(1, 0.8))


def check(args):
    bad = []

    def expect(ok, what):
        print(("ok    " if ok else "WRONG ") + what, flush=True)
        if not ok:
            bad.append(what)

    check_list(args, expect)
    for view in ("shelf", "pads"):
        with Home(args, f"60,{view},from-firmware,update") as h:
            s = h.sim
            s.wait(1.0)
            s.cmd("lvgl_inv")
            time.sleep(5)
            n = s.cmd("lvgl_inv")["count"]
            expect(n == 0, f"{view}: at rest for 5 s, {n} areas drawn again")
            seen = set()
            if view == "shelf":
                start = time.time()
                for _ in range(64):
                    t = h.texts()
                    seen |= {x for x in t if " / 60" in x} | {x for x in t if x in PLACES}
                    s.rotate(1)
                expect(len(seen) == 64, f"shelf: {len(seen)} of 64 places by single turns, {time.time() - start:.1f} s")
                start = time.time()
                s.cmd("encoder_rotate", delta=63)
                while not any(x.startswith("1 / 60") for x in h.texts()) and time.time() < start + 5:
                    pass
                ms = 1000 * (time.time() - start)
                expect(ms < 200, f"shelf: 63 places back in one quick turn, on the screen after {ms:.0f} ms")
            else:
                for _ in range(16):
                    g = s.group()
                    f = g["items"][g["focus"]]
                    seen.add((f["x"], f["y"]))
                    s.rotate(1)
                expect(len(seen) == 16, f"pads: {len(seen)} of 16 cells by single turns")
            h.pad(16)
            expect("Home screen" in h.texts(), f"{view}: pad 16 opens Settings")
            s.press()
            other = "0" if view == "shelf" else "2"
            expect(h.said()[-1] == f"view {other}", f"{view}: the first row there switches the view ({h.said()[-1:]})")
            s.back()
            t = h.texts()
            expect("Setup" in t if view == "shelf" else "Menu" in t, f"{view}: the other view is on the screen")

    def countdown(name, words, do, want, until=11.5):
        with Home(args, words) as h:
            h.at(2)
            do(h)
            h.at(until)
            said = h.said()
            expect(said == want, f"{name}: {said}")

    nothing = lambda h: None
    for view in ("list", "shelf", "pads"):
        countdown(f"{view}: nobody touches it", f"13,{view}", nothing, ["start by itself full"])
        countdown(f"{view}: a turn", f"13,{view}", lambda h: h.sim.rotate(1), [])
        countdown(f"{view}: an empty pad", f"3,{view}", lambda h: h.pad(9), [])
        countdown(f"{view}: the power button", f"13,{view}", lambda h: h.sim.back(), [])
        countdown(f"{view}: from a firmware", f"13,{view},from-firmware", nothing, [])
        countdown(f"{view}: after a failure", f"13,{view},crashed", nothing, [])
    at = lambda y: lambda h: h.sim.cmd("click", x=160, y=y, space="lcd")
    slow = lambda h: (h.sim.cmd("drag", x1=160, y1=190, x2=160, y2=100, ms=600, rest_ms=150), h.sim.wait(1.2))
    countdown("list: the encoder's press", "13,list", lambda h: h.sim.press(), ["start full"], 4)
    countdown("list: a tap on the second row", "13,list", at(120), ["start reps"], 4)
    countdown("list: a tap on a heading", "13,list", at(44), [])
    countdown("list: a tap on the footer", "13,list", at(230), [])
    countdown("list: a finger scrolls", "13,list", slow, [])
    countdown("list: pad 2", "13,list", lambda h: h.pad(2), [])
    countdown("list: Menu", "13,list", lambda h: h.menu(), [])
    countdown("shelf: the encoder's press", "13,shelf", lambda h: h.sim.press(), ["start full"], 4)
    countdown("shelf: a tap on the icon", "13,shelf", lambda h: h.sim.cmd("click", x=160, y=90, space="lcd"), ["start full"], 4)
    countdown("shelf: a tap elsewhere", "13,shelf", lambda h: h.sim.cmd("click", x=160, y=222, space="lcd"), [])
    swipe = lambda h: (h.sim.cmd("drag", x1=220, y1=90, x2=90, y2=90, ms=150), h.sim.wait(0.5))
    countdown("shelf: a swipe", "13,shelf", swipe, [])
    countdown("shelf: a swipe, then the encoder's press", "13,shelf", lambda h: (swipe(h), h.sim.press()), ["start reps"], 5)
    countdown("shelf: pad 2", "13,shelf", lambda h: h.pad(2), [])
    countdown("pads: the encoder's press", "13,pads", lambda h: h.sim.press(), [])
    countdown("pads: pad 2", "13,pads", lambda h: h.pad(2), ["start reps"], 4)
    countdown("pads: pad 12 of 13", "13,pads", lambda h: h.pad(12), [])
    for view, lit in (("shelf", range(12, 16)), ("pads", range(16)), ("list", ())):
        with Home(args, f"13,{view},from-firmware,up-to-date") as h:
            h.sim.wait(1.0)
            on = [i for i, c in enumerate(h.sim.cmd("led_state")["colors"]) if c != "000000"]
            expect(on == list(lit), f"{view}: pads lit: {[i + 1 for i in on]}")
    return bad


def check_list(args, expect):
    """The list and the pages over it: at rest, by the encoder alone, by a finger alone."""
    with Home(args, "120,list,from-firmware,update") as h:
        s = h.sim
        s.wait(1.0)
        s.cmd("lvgl_inv")
        time.sleep(5)
        n = s.cmd("lvgl_inv")["count"]
        expect(n == 0, f"list: at rest for 5 s, {n} areas drawn again")
        start, places = time.time(), set()
        for _ in range(123):
            h.steps(1)
            places |= {x for x in h.texts() if x.endswith(" / 120")}
        expect(len(places) == 120, f"list: {len(places)} of 120 firmwares by single turns, {time.time() - start:.0f} s")
        start = time.time()
        s.cmd("encoder_rotate", delta=60)            # up: the simulator's sign
        while "120 apps" not in h.texts() and time.time() < start + 5:
            pass
        ms = 1000 * (time.time() - start)
        expect(ms < 200, f"list: from the last to the first in one quick turn, on the screen after {ms:.0f} ms")
        objects = len(s.cmd("ui_tree")["nodes"])
        expect(objects < 60, f"list: {objects} widgets on the screen for 120 firmwares")

    with Home(args, "23,list,from-firmware,update") as h:
        s = h.sim
        s.wait(0.5)
        h.steps(-1)
        s.press()
        s.wait(0.2)
        expect("Get more apps" in h.texts(), "encoder alone: the corner opens the menu")
        h.steps(3)
        s.press()
        s.wait(0.2)
        expect("Home screen" in h.texts(), "encoder alone: Settings")
        h.steps(-1)
        s.press()
        s.wait(0.2)
        expect("Get more apps" in h.texts(), "encoder alone: back in the menu")
        h.steps(-4)
        s.press()
        s.wait(0.2)
        expect("23 apps" in h.texts() or "Press: menu" in h.texts(), "encoder alone: back in the list")
        expect(h.said() == [], f"encoder alone: nothing else was chosen {h.said()}")
        h.steps(2)
        s.press(0.7)
        s.wait(0.2)
        expect(h.said() == ["options reps"], f"encoder alone: a hold opens the options {h.said()}")

    with Home(args, "23,list,from-firmware,update") as h:
        s = h.sim
        s.wait(0.5)
        tap = lambda x, y: (s.cmd("click", x=x, y=y, space="lcd"), s.wait(0.4))
        tap(30, 18)
        expect("Get more apps" in h.texts(), "finger alone: Menu")
        tap(160, 36 + 3 * 46 + 20)
        expect("Home screen" in h.texts(), "finger alone: Settings")
        tap(30, 18)
        tap(30, 18)
        expect("23 apps" in h.texts(), "finger alone: back twice")
        for _ in range(12):
            s.cmd("drag", x1=160, y1=200, x2=160, y2=60, ms=700, rest_ms=150)
            s.wait(1.1)
        expect("Velvet" in h.texts() or "Somebody's very long idea 14" in h.texts() or "Studio" not in " ".join(h.texts()),
               "finger alone: the list's end")
        expect(h.said() == [], f"finger alone: scrolling chose nothing {h.said()}")
        tap(160, 200)
        expect(len(h.said()) == 1 and h.said()[0].startswith("start "), f"finger alone: a tap starts {h.said()}")


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("out", type=Path)
    p.add_argument("--icons", type=Path, action="append", default=[], help="a directory of <kit>.png")
    p.add_argument("--binary", type=Path)
    p.add_argument("--check", action="store_true", help="drive it too")
    p.add_argument("--no-pictures", action="store_true")
    p.add_argument("--only", default="", metavar="PREFIX", help="the pictures whose names begin so")
    args = p.parse_args()
    args.icons.append(ROOT / "config/fw_kits/icons")
    args.out.mkdir(parents=True, exist_ok=True)
    if not args.no_pictures:
        pictures(args)
    sys.exit(1 if args.check and check(args) else 0)


if __name__ == "__main__":
    main()
