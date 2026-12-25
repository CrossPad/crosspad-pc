#!/usr/bin/env python3
"""A CrossPad and its view, compared picture by picture.

Starts a simulator that plays the CrossPad (CROSSPAD_TWIN_LISTEN, the firmware's
own twin_mirror) and a view of it (--follow), headless and silent, joined by a
local socket in place of USB. Drives the CrossPad through its apps and a REPS
run, and at each step has both draw the same moment of the CrossPad's clock
(control verb shot_at) and compares: at 320x240 a screen at rest must be equal
to the pixel, moving notes within a pixel. The wall clock at the two drawings gives
the view's delay, too high by up to 20 ms: for this picture it waits until the
CrossPad has vouched for time beyond the moment. Exits 1 when a step fails; pictures are in --out.

  python3 scripts/twin_check.py                       # bin/CrossPad on both sides
  python3 scripts/twin_check.py --device bin/CrossPad-reps   # the kit's firmware as the CrossPad
"""
import argparse, base64, json, os, shutil, socket, statistics, subprocess, sys, tempfile, time

from pathlib import Path

from PIL import Image, ImageChops, ImageFilter

from encoder_walk import make_card

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


class Sim:
    def __init__(self, name, binary, port, args, out, card=False, **env):
        self.port, self.log = port, open(os.path.join(out, name + ".log"), "w")
        profile = os.path.join(out, "profile_" + name)
        shutil.rmtree(profile, ignore_errors=True)
        os.makedirs(profile)
        if card:
            make_card(Path(profile, "card"))
            Path(profile, "device_preferences.json").write_text(json.dumps({"sdcard_path": os.path.join(profile, "card")}))
        Path(profile, "preferences.json").write_text('{"cfg_system/usb_autoconn": 0}')   # a real board stays alone
        env = dict(os.environ, CROSSPAD_REMOTE_PORT=str(port), CROSSPAD_PROFILE_DIR=profile, CROSSPAD_AUDIO="off",
                   CROSSPAD_NO_MIDI="1", CROSSPAD_NO_SPLASH="1", SDL_VIDEODRIVER="dummy", SDL_RENDER_DRIVER="software",
                   CROSSPAD_ASSETS=os.path.join(ROOT, "bin", "assets"), CROSSPAD_FAKE_BATTERY="57", **env)
        self.proc = subprocess.Popen([binary, *args], env=env, stdout=self.log, stderr=subprocess.STDOUT)
        self.wait(lambda: self("ping"), 20, name + " to start")

    def __call__(self, cmd, **args):
        with socket.create_connection(("127.0.0.1", self.port), timeout=12) as s:
            s.sendall((json.dumps(dict(args, cmd=cmd)) + "\n").encode())
            return json.loads(s.makefile().readline())

    @staticmethod
    def wait(what, seconds, name):
        end = time.time() + seconds
        while time.time() < end:
            try:
                if what():
                    return
            except (OSError, ValueError):
                pass
            time.sleep(0.05)
        raise SystemExit("timed out waiting for " + name)

    def stop(self):
        if self.proc.poll() is None:
            self.proc.terminate()
        self.proc.wait(timeout=10)


# How far apart, in ms of the CrossPad's clock, the two pictures of something moving may be: the notes
# go at 112 px/s at most here, so that this is half a pixel and shows as one at the most.
SAME_MOMENT = 5
METERS = (276, 0, 320, 28)   # the top bar's CPU and voices: the CrossPad's own, not sent


def apart(a, b, meters=False):
    """Pixels that differ, and those that do so from every pixel around (more than a pixel away)."""
    a, b = (Image.open(p).convert("RGB") for p in (a, b))
    if not meters:
        for im in (a, b):
            im.paste((0, 0, 0), METERS)
    diff = lambda x, y: ImageChops.difference(x, y).convert("L").point(lambda v: 255 if v else 0)
    # b's darkest and brightest 3x3 neighbours bound what one pixel of motion can show
    low, high = b.filter(ImageFilter.MinFilter(3)), b.filter(ImageFilter.MaxFilter(3))
    outside = ImageChops.lighter(ImageChops.subtract(low, a), ImageChops.subtract(a, high))
    count = lambda im: sum(im.convert("L").point(lambda v: 1 if v > 24 else 0).getdata())
    return count(diff(a, b)), count(outside)


def studio(device, tap, compare):
    """From the pad map: Settings by touch and encoder, the Mixer. Not the Sampler:
    what a card (or none) makes it say is no input."""
    def back():
        device("power_click")
        time.sleep(1.5)
    compare("map")
    tap(280, 60, 1.2); compare("settings")
    device("drag", x1=160, y1=200, x2=160, y2=80, ms=300); time.sleep(3); compare("settings_scrolled")
    tap(160, 120, 1.2); compare("settings_page")
    back()
    for _ in range(3):
        device("encoder_rotate", delta=1)
        time.sleep(0.3)
    compare("settings_encoder")
    back(); back()
    tap(200, 130, 1.2); compare("mixer")
    device("drag", x1=60, y1=120, x2=60, y2=90, ms=400, rest_ms=200); time.sleep(1.5); compare("mixer_fader")
    back()


def kit_apps(device, view, failed):
    """Apps that need a kit, with one loaded on the CrossPad and none here: the view is in the app too,
    not in a list of kits."""
    if not device("kit_load", kit=0)["ok"]:
        raise SystemExit("no kit on the card")
    Sim.wait(lambda: device("kit_status")["current"] == 0, 10, "the kit")
    in_app = lambda sim: sim("twin")["state"].split("app=")[1].split()[0]
    for app in ("Sampler", "Sequencer"):
        device("app_start", name=app)
        time.sleep(4)
        there, here = in_app(device), in_app(view)
        ok = there == here == app
        print(f"{'ok  ' if ok else 'FAIL'} {app:14} the CrossPad is in {there}, the view in {here}")
        if not ok:
            failed.append(app)


def save(reply, file):
    with open(file, "wb") as f:
        f.write(base64.b64decode(reply["data"]))
    return reply


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    binary = os.path.join(ROOT, "bin", "CrossPad" + (".exe" if os.name == "nt" else ""))
    ap.add_argument("--device", default=binary, help="the simulator that plays the CrossPad")
    ap.add_argument("--view", default=binary)
    ap.add_argument("--port", type=int, default=19890, help="four ports from here on are used")
    ap.add_argument("--out", default=None)
    a = ap.parse_args()
    out = os.path.abspath(a.out or tempfile.mkdtemp(prefix="twin_check_"))
    os.makedirs(out, exist_ok=True)

    link = a.port + 2
    device = Sim("device", os.path.abspath(a.device), a.port, ["--lcd"], out, CROSSPAD_TWIN_LISTEN=str(link))
    view = Sim("view", os.path.abspath(a.view), a.port + 1, ["--follow", f"tcp:127.0.0.1:{link}", "--lcd"], out)
    failed, delays = [], []

    def shoot(files):
        tick = device("twin")["tick"] + 250
        for sim in (device, view):
            sim("shot_at", tick=tick)
        meta = []
        for sim, file in zip((device, view), files):
            Sim.wait(lambda: sim("shot")["ready"], 5, file)
            meta.append(save(sim("shot"), file))
        return meta

    def compare(name, moving=False, meters=True):
        files = [os.path.join(out, f"{name}_{side}.png") for side in ("device", "view")]
        for _ in range(10 if moving else 1):
            meta = shoot(files)
            # A busy computer draws the device's picture late, of another moment: take the next one.
            apart_ms = abs(meta[0]["tick"] - meta[1]["tick"])
            if apart_ms <= SAME_MOMENT:
                break
        differ, far = apart(*files, meters)
        delay = (meta[1]["us"] - meta[0]["us"]) / 1000
        delays.append(delay)
        # A note crossing the playhead (fewer than 150 pixels) dims on one side first.
        ok = apart_ms <= SAME_MOMENT and far < 150 if moving else differ == 0
        if not ok:
            failed.append(name)
        print(f"{'ok  ' if ok else 'FAIL'} {name:14} ticks {meta[0]['tick']}/{meta[1]['tick']}  {differ} px differ, "
              f"{far} by more than a pixel's move  view {delay:+.1f} ms")

    def tap(x, y, rest=0.7):
        device("click", x=x, y=y, space="lcd")
        time.sleep(rest)

    def pad(n, hold=0.05):
        device("pad_press", pad=n, vel=100)
        time.sleep(hold)
        device("pad_release", pad=n)

    try:
        Sim.wait(lambda: view("twin")["stats"]["lock"], 15, "the view to lock on")
        Sim.wait(lambda: not view("twin")["said"], 10, "the CrossPad's name to leave the picture")
        reps_kit = "Reps" in device("twin")["state"]
        if not reps_kit:                         # the studio: its apps follow from their inputs alone
            studio(device, tap, lambda name: compare(name, meters=False))
            stats = view("twin")["stats"]
            if stats["dHash"] or stats["fixApp"]:
                failed.append("the safety net had to put an app right")
            device("app_start", name="Reps")
        Sim.wait(lambda: view("twin")["stats"]["feeds"] > 2, 10, "REPS' state in the view")
        time.sleep(1)
        compare("home")
        tap(80, 221); compare("courses")
        tap(160, 45); compare("lessons")
        tap(160, 45); compare("intro")
        tap(160, 221); compare("practice_idle")
        pad(0); time.sleep(0.4); compare("count_in", moving=True)
        # LESSON 1 at 80 BPM, one kick a beat: a bar of count-in, then hits a little off the beat
        time.sleep(1.2)
        for i in range(14):
            pad(0); time.sleep(0.72)
            if i in (3, 7, 11):
                compare(f"run_{i}", moving=True)
        tap(224, 221, 0.2); compare("all_16", moving=True)
        tap(255, 226, 0.2); tap(286, 221); compare("intro_again")

        # a view that comes in the middle of a run
        view.stop()
        tap(160, 221); pad(0); time.sleep(2)
        view = Sim("view", os.path.abspath(a.view), a.port + 1, ["--follow", f"tcp:127.0.0.1:{link}", "--lcd"], out)
        Sim.wait(lambda: view("twin")["stats"]["feeds"] > 2, 15, "REPS' state in the new view")
        time.sleep(3.5)
        compare("joined_late", moving=True)

        # the CrossPad unplugged, restarted and back
        device.stop()
        Sim.wait(lambda: "gone" in view("twin")["said"], 5, "the view to say that the CrossPad is gone")
        save(view("screenshot"), os.path.join(out, "gone.png"))
        device = Sim("device", os.path.abspath(a.device), a.port, ["--lcd"], out, CROSSPAD_TWIN_LISTEN=str(link))
        Sim.wait(lambda: view("twin")["stats"]["lock"], 15, "the view to lock on again")
        time.sleep(2.5)
        if not reps_kit:
            device("app_start", name="Reps")
        time.sleep(4)
        compare("back_again")

        if not reps_kit:
            device.stop()
            device = Sim("device", os.path.abspath(a.device), a.port, ["--lcd"], out, card=True,
                         CROSSPAD_TWIN_LISTEN=str(link))
            Sim.wait(lambda: view("twin")["stats"]["lock"], 15, "the view to lock on to a CrossPad with a card")
            kit_apps(device, view, failed)
    finally:
        stats = view("twin") if view.proc.poll() is None else {}
        view.stop()
        device.stop()
    print("view:", json.dumps(stats.get("stats")))
    print(f"delay of the view: median {statistics.median(delays):.1f} ms, worst {max(delays):.1f} ms; pictures in {out}")
    if failed:
        raise SystemExit("FAILED: " + ", ".join(failed))


if __name__ == "__main__":
    main()
