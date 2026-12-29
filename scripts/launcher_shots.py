#!/usr/bin/env python3
"""The launcher firmware's home screen in the simulator: its pictures, and what it does.

    scripts/launcher_shots.py OUT_DIR [--icons DIR] [--binary FILE] [--check] [--jobs N] [--only PREFIX]

Runs development builds with --launcher-home (src/dev/LauncherDemo.hpp), each
headless, silent, on a port and with a profile of its own, and writes the
screens as 320x240 PNGs: the list with 0 to 120 firmwares, shelf and pad map
with 0 to 60, the update line, "did not start", the menu, Settings, a
firmware's options, Wi-Fi with a password's keyboard, Updates. DIR has the
icons, <kit>.png (platform-idf's config/profiles/icons has more than ours).

--check also drives them: everything reached with the encoder alone, nothing
drawn again at rest, the countdown and what stops it, a view switched meanwhile.
Exit 1 when something is not as it should be.
"""
import argparse
import base64
import concurrent.futures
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
PASSWORD = "groove123"       # the demo's networks have no other
KEYS = ("1234567890", "qwertyuiop", "asdfghjkl", "\x01zxcvbnm\x02", " \n")    # \x01 the next set, \x02 Del, \n Connect
KEYS_TOP = 240 - 20 - 5 * 30 - 2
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

    def tap(self, x, y):
        self.sim.cmd("click", x=x, y=y, space="lcd")
        self.sim.wait(0.3)

    def key(self, sign):
        """A key of the password's keyboard, by a finger."""
        row = next(i for i, keys in enumerate(KEYS) if sign in keys)
        wide = [8 if k in "\x01\x02" else 5 for k in KEYS[row]]
        at = KEYS[row].index(sign)
        self.tap(4 + 312 * (sum(wide[:at]) + wide[at] / 2) / sum(wide), KEYS_TOP + 30 * row + 16)

    def turn_to(self, sign, now):
        """The same with the encoder, from the key at @p now; the place it is at then."""
        to = "".join(KEYS).index(sign)
        self.steps(to - now)
        self.sim.press()
        return to

    def areas(self, seconds):
        """How many LVGL was told to draw again on a screen nobody touches."""
        self.sim.wait(0.6)
        self.sim.cmd("lvgl_inv")
        time.sleep(seconds)
        return self.sim.cmd("lvgl_inv")["count"]

    def pad(self, number, held=0.08):
        self.sim.cmd("pad_press", pad=number - 1, velocity=100)
        time.sleep(held)
        self.sim.cmd("pad_release", pad=number - 1)
        time.sleep(0.15)


class Jobs:
    """Several simulators at a time; one that fails does not stop the others."""

    def __init__(self, n):
        self.pool = concurrent.futures.ThreadPoolExecutor(n)
        self.all = []

    def add(self, what, *args, **kw):
        self.all.append(self.pool.submit(what, *args, **kw))

    def wait(self):
        """What went wrong, as text."""
        failed = [str(f.exception()) for f in self.all if f.exception()]
        for text in failed:
            print("WRONG " + text, flush=True)
        self.pool.shutdown()
        return failed


def pictures(args):
    out = args.out
    jobs = Jobs(args.jobs)

    def one(name, words, *do, at_once=False):
        if name.startswith(args.only):
            jobs.add(take, name, words, do, at_once)

    def take(name, words, do, at_once):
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
    one("list_store", "23,list,from-firmware,updates", menu, press)
    one("list_store_end", "23,list,from-firmware,updates", menu, press, steps(6))
    one("list_settings", "23,list,from-firmware", menu, down(3), press)
    one("list_options", "23,list,from-firmware,update", hold)
    one("list_options_card", "23,list,from-firmware", steps(1), hold)
    one("list_options_long_name", "23,list,names,from-firmware", turn(20), steps(-1), hold)
    row = lambda n: lambda h: h.tap(100, 36 + 46 * n + 20)
    keys = lambda text: lambda h: [h.key(c) for c in text]
    wait = lambda s: lambda h: h.sim.wait(s)
    wifi = (menu, row(2))
    one("net_wifi", "23,list,from-firmware,up-to-date", *wifi)
    one("net_wifi_end", "23,list,from-firmware,up-to-date", *wifi, steps(12))
    one("net_wifi_off", "23,list,from-firmware,up-to-date", *wifi, row(0))
    one("net_wifi_scanning", "23,list,from-firmware,up-to-date", *wifi, steps(12), press)
    one("net_wifi_connecting", "23,list,from-firmware,no-wifi", *wifi, steps(1), press)
    one("net_connected", "23,list,from-firmware,up-to-date", *wifi, steps(1), press)
    one("net_password", "23,list,from-firmware,no-wifi", *wifi, steps(2), press)
    one("net_password_typed", "23,list,from-firmware,no-wifi", *wifi, steps(2), press, keys(PASSWORD))
    one("net_password_signs", "23,list,from-firmware,no-wifi", *wifi, steps(2), press, keys("groove\x01\x01"))
    one("net_password_long", "23,list,from-firmware,no-wifi", *wifi, steps(5), press, keys("the band plays at midnight but the door is locked 123"))
    one("net_password_connecting", "23,list,from-firmware,no-wifi", *wifi, steps(2), press, keys(PASSWORD + "\n"))
    one("net_password_wrong", "23,list,from-firmware,no-wifi", *wifi, steps(2), press, keys("groove12\n"), wait(1.5))
    for word in ("updates", "up-to-date", "checking", "no-wifi"):
        one(f"net_updates_{word}", f"23,list,from-firmware,{word}", menu, row(1))
    one("net_updates_end", "23,list,from-firmware,updates", menu, row(1), steps(9))
    for word in ("connecting", "loading", "checking", "saving", "done", "failed", "loading-noted", "done-noted"):
        one(f"net_download_{word}", f"23,list,from-firmware,updates,download-{word}")
    one("net_download_stopping", "23,list,from-firmware,updates,download-loading", press)
    one("net_download_failed_back", "23,list,from-firmware,updates,download-failed", steps(1))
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
    return jobs.wait()


def check(args):
    bad = []
    jobs = Jobs(args.jobs)

    def expect(ok, what):
        print(("ok    " if ok else "WRONG ") + what, flush=True)
        if not ok:
            bad.append(what)

    for part in (check_list, check_list_encoder, check_list_finger, check_wifi_encoder, check_updates_encoder, check_net_finger, check_rows_finger,
                 check_download_encoder, check_download_finger, check_download_rest):
        jobs.add(part, args, expect)

    def check_view(view):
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

    for view in ("shelf", "pads"):
        jobs.add(check_view, view)

    def countdown(*what):
        jobs.add(count, *what)

    def count(name, words, do, want, until=11.5):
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
    def leds(view, lit):
        with Home(args, f"13,{view},from-firmware,up-to-date") as h:
            h.sim.wait(1.0)
            on = [i for i, c in enumerate(h.sim.cmd("led_state")["colors"]) if c != "000000"]
            expect(on == list(lit), f"{view}: pads lit: {[i + 1 for i in on]}")
    for view, lit in (("shelf", range(12, 16)), ("pads", range(16)), ("list", ())):
        jobs.add(leds, view, lit)
    return jobs.wait() + bad


def check_list(args, expect):
    """The list: at rest, from end to end, what it is made of."""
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


def check_list_encoder(args, expect):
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


def check_list_finger(args, expect):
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


def still(h, expect, what):
    n = h.areas(3)
    expect(n == 0, f"{what}: at rest for 3 s, {n} areas drawn again")


def check_wifi_encoder(args, expect):
    """Wi-Fi, a password and the connected network by the encoder alone, and each at rest."""
    with Home(args, "23,list,from-firmware,no-wifi") as h:
        s = h.sim
        s.wait(0.5)
        press = lambda held=0.08: (s.press(held), s.wait(0.3))
        h.steps(-1)
        press()
        h.steps(2)
        press()
        expect("Rehearsal room" in h.texts(), "encoder alone: Wi-Fi")
        still(h, expect, "Wi-Fi")
        seen = set(h.texts())
        for _ in range(8):
            h.steps(1)
            seen |= set(h.texts())
        expect("Scan again" in seen and "Cafe" in seen, "encoder alone: every network, then Scan again")
        press()
        expect(h.said()[-1:] == ["scan"], f"encoder alone: scans {h.said()}")
        s.wait(1.6)
        h.steps(-5)
        press()
        expect("8+ characters" in h.texts(), "encoder alone: a network's password")
        still(h, expect, "password")
        place = 0
        for c in "groove12":
            place = h.turn_to(c, place)
        place = h.turn_to("\n", place)
        s.wait(1.8)
        t = h.texts()
        expect("Wrong password" in t and "groove12" in t, "encoder alone: a wrong password, the text is still there")
        s.press(0.7)
        s.wait(0.2)
        left = next((t for t in h.texts() if t and PASSWORD.startswith(t)), "")
        expect(0 < len(left) < 8, f"encoder alone: a hold deletes, the longer the more ({8 - len(left)})")
        for c in PASSWORD[len(left):] + "\n":
            place = h.turn_to(c, place)
        s.wait(1.8)
        t = h.texts()
        expect("connected" in t and "Scan again" not in t[:3] and "8+ characters" not in t, "encoder alone: right, and back at the networks")
        expect(h.said()[-1:] == ["join Rehearsal room, a new password"], f"encoder alone: joined {h.said()[-1:]}")
        press()
        expect("Disconnect" in h.texts(), "encoder alone: the connected network's page")
        still(h, expect, "network")
        h.steps(1)
        press()
        expect(h.said()[-1:] == ["forget Rehearsal room"], f"encoder alone: forgets it {h.said()[-1:]}")
        s.wait(0.3)
        h.steps(-9)
        press()
        expect("Get more apps" in h.texts(), "encoder alone: back in the menu")
        expect("groove" not in s.log.read_text(errors="replace"), "no password in the log")


def check_updates_encoder(args, expect):
    with Home(args, "23,list,from-firmware,updates") as h:
        s = h.sim
        s.wait(0.5)
        press = lambda: (s.press(), s.wait(0.3))
        h.steps(-1)
        press()
        h.steps(1)
        press()
        still(h, expect, "updates")
        expect("CrossPad Studio" in h.texts(), "encoder alone: Updates, the new versions")
        h.steps(2)
        for want in ("check", "automatic 0", "beta 1"):
            h.steps(1)
            press()
            expect(h.said()[-1:] == [want], f"encoder alone: {want} {h.said()[-1:]}")
        h.steps(-9)
        press()
        expect("Get more apps" in h.texts(), "encoder alone: back in the menu")


def check_net_finger(args, expect):
    with Home(args, "23,list,from-firmware,no-wifi") as h:
        s = h.sim
        s.wait(0.5)
        row = lambda n: h.tap(100, 36 + 46 * n + 20)
        h.menu()
        row(1)
        expect("Connect to Wi-Fi" in h.texts(), "finger alone: Updates without Wi-Fi")
        row(0)
        expect("Rehearsal room" in h.texts(), "finger alone: leads to Wi-Fi")
        h.tap(100, 36 + 18 + 2 * 46 + 20)
        if "8+ characters" not in h.texts():
            expect(False, f"finger alone: a password's page {h.texts()}")
            return
        name = h.texts()[0]
        for c in "groovee":
            h.key(c)
        h.key("\x02")
        for c in "123\n":
            h.key(c)
        s.wait(1.8)
        expect("connected" in h.texts(), f"finger alone: typed, one deleted, joined ({name})")
        h.tap(30, 18)
        expect("Connect to Wi-Fi" not in h.texts() and "Check now" in h.texts(), "finger alone: back in Updates, now with Wi-Fi")
        h.tap(30, 18)
        h.tap(30, 18)
        expect("23 apps" in h.texts(), "finger alone: back in the list")


def check_rows_finger(args, expect):
    """Every row of Wi-Fi, of the connected network and of Updates the other check does not press."""
    with Home(args, "23,list,from-firmware,up-to-date") as h:
        h.sim.wait(0.5)
        row = lambda n, down=0: h.tap(100, 36 + down + 46 * n + 20)
        said = lambda want, what: expect(h.said()[-1:] == [want], f"finger alone: {what} {h.said()[-1:]}")
        h.menu()
        row(2)
        row(1, 18)
        expect("Disconnect" in h.texts(), "finger alone: the connected network's page")
        row(0)
        said("disconnect Studio-Net", "disconnects")
        row(1, 18)
        h.sim.wait(1.8)
        row(1, 18)
        row(1)
        said("forget Studio-Net", "joins it again, and forgets it")
        for _ in range(4):
            h.sim.cmd("drag", x1=160, y1=200, x2=160, y2=60, ms=600, rest_ms=150)
            h.sim.wait(1.0)
        h.tap(100, 200)
        said("scan", "scrolls to Scan again")
        for _ in range(4):
            h.sim.cmd("drag", x1=160, y1=60, x2=160, y2=200, ms=600, rest_ms=150)
            h.sim.wait(1.0)
        row(0)
        said("wifi off", "the switch")
        row(0)
        expect("wifi on" in h.said()[-2:], f"finger alone: and back {h.said()[-2:]}")
        h.tap(30, 18)
        row(1)
        row(2)
        said("automatic 0", "Check automatically")
        row(3)
        said("beta 1", "Beta versions")


def until(h, text, seconds=12):
    """Whether @p text comes to the screen."""
    end = time.time() + seconds
    while time.time() < end:
        if text in h.texts():
            return True
        time.sleep(0.05)
    return False


def check_download(args, expect, who, press, go_back):
    """@p press(h, x, y): the encoder's press, or a finger at x, y."""
    with Home(args, "23,list,from-firmware,updates") as h:
        h.sim.wait(0.5)
        go_back(h, "menu")
        press(h, 100, 36 + 46 + 20, 1)
        press(h, 100, 36 + 20, 0)
        expect(until(h, "Press or touch: cancel") and h.said() == ["update full"], f"{who}: a download runs {h.said()}")
        expect(until(h, "10 %"), f"{who}: and gets on")
        press(h, 160, 120, 0)
        expect("Stopping..." in h.texts() and h.said()[-1] == "cancel full", f"{who}: cancelled {h.said()[-1:]}")
        expect(until(h, "Check now", 3), f"{who}: back in Updates")
        press(h, 100, 36 + 46 + 20, 1)                       # REPS, whose download fails once
        expect(until(h, "Not installed"), f"{who}: the other one failed, and says why")
        press(h, 80, 208, 0)
        expect(h.said()[-1] == "retry reps", f"{who}: tries again {h.said()[-1:]}")
        expect(until(h, "Do not turn it off"), f"{who}: downloaded")
        press(h, 160, 120, 0)
        h.sim.back()
        expect(h.said()[-1] == "retry reps", f"{who}: the slot's writing is not stopped")
        expect(until(h, "Installed"), f"{who}: installed")
        expect(until(h, "Check now", 4), f"{who}: back in Updates by itself")
        expect(h.said()[-1] == "installed reps" and "0.2.0 to 0.2.3" not in h.texts(), f"{who}: and no new version there any more")


def check_download_encoder(args, expect):
    def press(h, x, y, steps):
        h.steps(steps)
        h.sim.press()
        h.sim.wait(0.2)

    def menu(h, _):
        h.steps(-1)
        h.sim.press()
        h.sim.wait(0.2)
    check_download(args, expect, "encoder alone", press, menu)


def check_download_finger(args, expect):
    check_download(args, expect, "finger alone", lambda h, x, y, _: h.tap(x, y), lambda h, _: h.menu())


def check_download_rest(args, expect):
    for word in ("loading", "saving", "failed"):
        with Home(args, f"23,list,from-firmware,updates,download-{word}") as h:
            still(h, expect, f"download, {word}")


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("out", type=Path)
    p.add_argument("--icons", type=Path, action="append", default=[], help="a directory of <kit>.png")
    p.add_argument("--binary", type=Path)
    p.add_argument("--check", action="store_true", help="drive it too")
    p.add_argument("--no-pictures", action="store_true")
    p.add_argument("--jobs", type=int, default=5, help="how many simulators at a time")
    p.add_argument("--only", default="", metavar="PREFIX", help="the pictures whose names begin so")
    args = p.parse_args()
    args.icons.append(ROOT / "config/fw_kits/icons")
    args.out.mkdir(parents=True, exist_ok=True)
    bad = [] if args.no_pictures else pictures(args)
    if args.check:
        bad += check(args)
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
