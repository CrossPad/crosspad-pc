#!/usr/bin/env python3
"""What a CrossPad says about itself, checked in its view.

As twin_check.py: a simulator plays the CrossPad, another shows it (--follow),
headless and silent. That one compares what follows from the inputs; this one
what comes over the state channel (crosspad-core live/): the kit and its
lights, the pattern playing and recording, the song and its freeze, a kit the
view's card has not got -- and that the view leaves its copy of the card
exactly as it was. Its card is not sent here, as firmware before the card channel does not; that is
card_check.py. Exits 1 when a step fails. About half a minute.

  python3 scripts/live_check.py
"""
import argparse, base64, hashlib, json, os, shutil, sys, tempfile, time

from pathlib import Path

import twin_check
from twin_check import ROOT, Sim, apart, save


def contents(folder):
    return {str(p.relative_to(folder)): hashlib.sha1(p.read_bytes()).hexdigest() if p.is_file() else "folder"
            for p in sorted(Path(folder).rglob("*"))}


class View(Sim):
    """A view with a copy of the CrossPad's card in its profile."""
    def __init__(self, binary, port, link, out, card, look="--lcd", without=()):
        profile = Path(out, "profile_view")
        shutil.rmtree(profile, ignore_errors=True)
        self.card = profile / "follow" / "card"
        shutil.copytree(card, self.card, ignore=shutil.ignore_patterns(*without))
        kept, twin_check.shutil.rmtree = twin_check.shutil.rmtree, lambda *a, **k: None
        made, os.makedirs = os.makedirs, lambda p, *a, **k: made(p, exist_ok=True)
        try:
            super().__init__("view", binary, port, ["--follow", f"tcp:127.0.0.1:{link}", look], out)
        finally:
            twin_check.shutil.rmtree, os.makedirs = kept, made
        self.before = contents(self.card)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--binary", default=os.path.join(ROOT, "bin", "CrossPad" + (".exe" if os.name == "nt" else "")))
    ap.add_argument("--port", type=int, default=19894, help="three ports from here on are used")
    ap.add_argument("--out", default=None)
    a = ap.parse_args()
    out = os.path.abspath(a.out or tempfile.mkdtemp(prefix="live_check_"))
    os.makedirs(out, exist_ok=True)
    link, failed = a.port + 2, []

    def check(ok, what, detail=""):
        print(f"{'ok  ' if ok else 'FAIL'} {what}{'  ' + str(detail) if detail != '' else ''}", flush=True)
        if not ok:
            failed.append(what)
        return ok

    def soon(what, seconds=4.0):
        """What the view shows once it agrees, or the last it showed."""
        end = time.time() + seconds
        while time.time() < end and not what():
            time.sleep(0.05)
        return what()

    device = Sim("device", a.binary, a.port, ["--lcd"], out, card=True, CROSSPAD_TWIN_LISTEN=str(link),
                 CROSSPAD_TWIN_FILES="off")
    card = Path(out, "profile_device", "card")
    view = None
    try:
        time.sleep(1.0)                      # the song it makes on a new card
        view = View(a.binary, a.port + 1, link, out, card, without=("Walk drums 2",))
        check(soon(lambda: view("twin")["view"] == "LIVE", 10), "the view is live", view("twin")["view"])

        def same_picture(name, moving=False):
            files = [os.path.join(out, f"{name}_{s}.png") for s in ("device", "view")]
            for _ in range(8):
                tick = device("twin")["tick"] + 250
                for sim in (device, view):
                    sim("shot_at", tick=tick)
                for sim, file in zip((device, view), files):
                    Sim.wait(lambda: sim("shot")["ready"], 5, file)
                    save(sim("shot"), file)
                differ, far = apart(*files)
                if (far < 40 if moving else differ == 0):
                    break
            check(far < 40 if moving else differ == 0, f"picture: {name}", f"{differ} px differ, {far} by more than a pixel")

        lights = lambda sim: sim("led_state")["strip"]
        kit = lambda sim: (sim("kit_status")["current"] >= 0) and sim("kit_status")["name"]

        for k, name in ((0, "Walk drums"), (1, "Walk keys")):
            device("kit_load", kit=k)
            check(soon(lambda: kit(device) == kit(view) == name), f"kit {name}", (kit(device), kit(view)))
        check(soon(lambda: lights(device) == lights(view)), "the pads' lights")
        device("kit_load", kit=0)
        soon(lambda: kit(device) == kit(view) == "Walk drums")
        device("app_start", name="Sampler")
        time.sleep(1.5)
        same_picture("sampler")
        device("pad_press", pad=5, velocity=100)
        time.sleep(0.3)
        check(soon(lambda: lights(device) == lights(view), 1), "a pad held: its light")
        device("pad_release", pad=5)
        check(soon(lambda: lights(device) == lights(view), 2), "... and let go")

        # the pattern: on the CrossPad only, and seen here
        device("app_start", name="Sequencer")
        time.sleep(1.5)
        device("seq", action="play", bpm=100)
        time.sleep(1.2)
        same_picture("pattern_plays", moving=True)
        at = lambda sim: sim("live")
        check(at(view)["pattern"] == 4, "the pattern runs", at(view))
        check(abs(at(view)["bpm"] - 100) < 0.1, "its tempo", at(view)["bpm"])
        device("seq", action="stop")
        check(soon(lambda: at(view)["pattern"] == 0, 2), "the pattern stops", at(view)["pattern"])
        time.sleep(0.4)
        same_picture("pattern_stopped")

        # the song: played and frozen there
        def song(action):
            check(device("live", action=action)["ok"], f"the CrossPad: {action}")
        song("demo")                         # a seq track with a pattern in it
        time.sleep(1.5)
        song("play")
        check(soon(lambda: at(view)["playing"], 2), "the song plays")
        far = [abs(at(device)["bars"] - at(view)["bars"]) for _ in range(20)]
        check(max(far) < 0.05, "its position", f"at most {max(far):.3f} bars apart")
        song("stop")
        check(soon(lambda: not at(view)["playing"], 2), "the song stops")
        song("freeze")
        check(soon(lambda: at(view)["freeze"][0] == 3, 5), "the freeze begins", at(view)["freeze"])
        check(soon(lambda: at(device)["freeze"][0] == at(view)["freeze"][0] == 1, 30), "... and is done",
              (at(device)["freeze"], at(view)["freeze"]))

        # a kit the copy of the card has not got
        device("kit_load", kit=2)
        check(soon(lambda: kit(view) == "Walk drums 2"), "a kit that is not here: its name", kit(view))
        check(soon(lambda: "Walk drums 2" in view("twin")["note"], 2), "... and the view says so", view("twin")["note"])

        # a song it has not got: empty here, under its name
        check(device("live", action="open", name="Another")["ok"], "the CrossPad opens another song")
        check(soon(lambda: at(view)["song"] == at(device)["song"] == "Another", 6), "a song that is not here: its name", at(view)["song"])
        check(soon(lambda: "Another" in view("twin")["note"], 2), "... and the view says so", view("twin")["note"])

        stats = view("twin")["live"]
        check(stats["bad"] == 0 and stats["gaps"] == 0, "no frame lost or wrong", stats)
        now = contents(view.card)
        changed = sorted(k for k in set(now) | set(view.before) if now.get(k) != view.before.get(k))
        check(not changed, "the view wrote nothing to its card", changed or f"{len(now)} files")
        device.stop()
        check(soon(lambda: view("twin")["view"] == "NOT CONNECTED", 6), "unplugged: not connected")
        check(kit(view) == "Walk drums 2", "... and the last state stays")
    finally:
        if view:
            view.stop()
        device.stop()
    print("pictures in", out)
    if failed:
        raise SystemExit("FAILED: " + ", ".join(failed))


if __name__ == "__main__":
    main()
