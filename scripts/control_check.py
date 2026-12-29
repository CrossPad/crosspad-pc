#!/usr/bin/env python3
"""A CrossPad operated from the computer that shows it.

As live_check.py: a simulator plays the CrossPad, another shows it (--follow),
headless and silent. Here nothing is done on the CrossPad: from the view alone
a kit is picked, a pattern made, played and stopped, and it has to be saved on
the CrossPad's card and look the same on both. Then the pads, the encoder and
the power button, drawn ones too; what only a hand on the CrossPad may answer;
its setting; firmware that takes no inputs; and a computer that goes away with
a pad held. Exits 1 when a step fails. About half a minute.

  python3 scripts/control_check.py
"""
import argparse, json, os, re, sys, tempfile, time

from pathlib import Path

from twin_check import ROOT, Sim, apart, save

FRONT = dict(re.findall(r"(\w+)(?:\[\d\])? = ([^,;{]+|{[^}]+})[,;]",
                        Path(ROOT, "src/stm32_emu/front/FrontGeometry.hpp").read_text()))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--binary", default=os.path.join(ROOT, "bin", "CrossPad" + (".exe" if os.name == "nt" else "")))
    ap.add_argument("--port", type=int, default=19904, help="three ports from here on are used")
    ap.add_argument("--out", default=None)
    a = ap.parse_args()
    out = os.path.abspath(a.out or tempfile.mkdtemp(prefix="control_check_"))
    os.makedirs(out, exist_ok=True)
    link, failed = a.port + 2, []

    def check(ok, what, detail=""):
        print(f"{'ok  ' if ok else 'FAIL'} {what}{'  ' + str(detail) if detail != '' else ''}", flush=True)
        if not ok:
            failed.append(what)
        return ok

    def within(seconds, what, name, show=lambda: ""):
        start = time.time()
        while not (ok := bool(what())) and time.time() - start < seconds:
            time.sleep(0.03)
        return check(ok, name, f"after {time.time() - start:.2f} s" if ok else show())

    def follow(look):
        sim = Sim("view", a.binary, a.port + 1, ["--follow", f"tcp:127.0.0.1:{link}", look], out)
        within(12, lambda: (t := sim("twin"))["view"] == "LIVE" and t["control"], f"the view ({look}) is live and may do things",
               lambda: sim("twin"))
        return sim

    def play(**env):
        sim = Sim("device", a.binary, a.port, ["--lcd"], out, card=True, CROSSPAD_TWIN_LISTEN=str(link), **env)
        time.sleep(1.0)                      # the song it makes on a new card
        return sim

    running = lambda sim: sim("ui_tree")["running"]
    held = lambda sim: [i for i, p in enumerate(sim("stats")["pads"]) if p["pressed"]]
    device, view = play(), None

    def tap(x, y, wait=0.35):
        view("click", x=x, y=y, space="lcd")
        time.sleep(wait)

    def tap_text(text):
        """What the view shows by that name: a user has nothing else to go by."""
        found = [n for n in view("ui_tree")["nodes"] if n["interactive"] and n["hit"] and (n["text"] or "") == text]
        if check(found, f"\"{text}\" is there to be tapped"):
            n = found[-1]
            tap(n["x"] + n["w"] // 2, n["y"] + n["h"] // 2)

    def same_picture(name):
        files = [os.path.join(out, f"{name}_{s}.png") for s in ("device", "view")]
        for _ in range(8):
            for sim, f in zip((device, view), files):
                save(sim("screenshot"), f)
            if (d := apart(*files))[0] == 0:
                break
            time.sleep(0.25)
        check(d[0] == 0, f"{name}: both show the same", "" if d[0] == 0 else f"{d} pixels apart, {out}")

    try:
        view = follow("--lcd")

        # A pattern, from nothing
        time.sleep(3)                        # who it shows, over the picture for a moment
        tap_text("Seq")
        within(3, lambda: running(device) == running(view) == "Kit selector", "no kit yet: both ask for one",
               lambda: (running(device), running(view)))
        kits = [[k["name"] for k in s("kit_list")["kits"]] for s in (device, view)]
        same_picture("kits")
        tap(200, 110)
        tap_text("LOAD")
        within(5, lambda: device("kit_status")["name"] == view("kit_status")["name"] == "Walk drums",
               "the kit under the finger is the one the CrossPad loads", lambda: (device("kit_status"), kits))
        within(3, lambda: running(device) == running(view) == "Sequencer", "the sequencer is open")
        time.sleep(0.5)
        for x in (60, 130, 200):
            tap(x, 130)
        within(3, lambda: device("live")["events"] == view("live")["events"] == 3, "three notes, on both",
               lambda: (device("live")["events"], view("live")["events"]))
        same_picture("pattern")
        file = Path(device("seq")["line"].split("file=")[1])
        saved = lambda: file.exists() and len(json.loads(file.read_text())["scenes"][0]["events"]) == 3
        within(15, saved, "it is saved on the CrossPad's card", lambda: file.exists() and file.read_text()[:300])
        tap(224, 20)
        within(2, lambda: device("live")["pattern"] and view("live")["pattern"], "it plays",
               lambda: (device("live"), view("live")))
        time.sleep(0.6)
        tap(224, 20)
        within(2, lambda: not device("live")["pattern"] and not view("live")["pattern"], "it stops")

        # The other inputs
        view("pad_press", pad=2, vel=90)
        within(1, lambda: held(device) == [2], "a pad", lambda: held(device))
        time.sleep(1.2)                      # past the time after which a silent computer is let go of
        check(held(device) == [2], "... is held as long as it is held", held(device))
        view("pad_release", pad=2)
        within(1, lambda: not held(device), "... and let go")
        focus = lambda: device("enc_group").get("focused", device("enc_group").get("focus"))
        before = focus()
        view("encoder_rotate", delta=1)
        within(2, lambda: focus() != before, "the encoder", focus)
        view("power_click")
        within(3, lambda: running(device) == running(view) != "Sequencer", "the power button goes back",
               lambda: (running(device), running(view)))
        same_picture("home")

        # A question for a hand on the CrossPad
        here = running(device)
        device("twin_ask", up=1)
        asked = device("twin_ask")["asked"]
        within(1, lambda: "waits for a hand" in view("twin")["refused"], "a question of the CrossPad's own: the view says so",
               lambda: view("twin")["refused"])
        for x, y in ((90, 170), (160, 170), (230, 170), (90, 200), (230, 200)):
            tap(x, y, 0.1)
        view("encoder_press"); view("encoder_release"); view("power_click")
        time.sleep(0.5)
        check(device("twin_ask")["asked"] == asked and running(device) == here, "... and it is not answered from here",
              (asked, device("twin_ask")["asked"], running(device)))
        no = [n for n in device("ui_tree")["nodes"] if n["interactive"] and n["text"] == "Deny"]
        device("click", x=no[0]["x"] + no[0]["w"] // 2, y=no[0]["y"] + no[0]["h"] // 2, space="lcd")
        within(2, lambda: device("twin_ask")["asked"] != asked, "a hand on the CrossPad does answer it", lambda: device("twin_ask"))

        # A computer that goes away with a pad held
        time.sleep(0.3)
        view("pad_press", pad=1, vel=90)     # on the pad map a pad opens its app
        view("pad_release", pad=1)
        within(3, lambda: running(device) == running(view) == "Sequencer", "a pad opens its app", lambda: (running(device), running(view)))
        time.sleep(0.5)
        view("pad_press", pad=5, vel=90)
        within(1, lambda: held(device) == [5], "a pad is held", lambda: (held(device), running(device), view("twin")["refused"]))
        view.proc.kill()
        view.proc.wait()
        within(1.5, lambda: not held(device), "the computer is gone: let go", lambda: held(device))

        # The whole CrossPad drawn
        view = follow("--look=device")
        px, py = (json.loads(FRONT[k].replace("{", "[").replace("}", "]")) for k in ("PAD_CX", "PAD_CY"))
        knob = int(FRONT["KNOB_CX"]), int(FRONT["KNOB_CY"])
        before = focus()
        view("drag", x1=px[1], y1=py[3], x2=px[1], y2=py[3], space="window", ms=600)
        within(1, lambda: held(device) == [1], "a drawn pad", lambda: held(device))
        within(2, lambda: not held(device), "... let go")
        view("click", x=knob[0], y=knob[1], space="window")
        time.sleep(0.5)
        check(view("twin")["refused"] == "" and view("twin")["view"] == "LIVE", "the drawn knob", view("twin")["refused"])
        view.stop()
        device.stop()

        # Switched off there; and firmware that takes nothing
        device = play(CROSSPAD_TWIN_INPUT="off")
        view = Sim("view", a.binary, a.port + 1, ["--follow", f"tcp:127.0.0.1:{link}", "--lcd"], out)
        within(12, lambda: view("twin")["view"] == "LIVE", "older firmware is shown")
        view("pad_press", pad=3, vel=90)
        time.sleep(0.3)
        check(not view("twin")["control"] and not held(device), "... and only shown", view("twin")["control"])
        for name in ("device", "view"):
            log = Path(out, name + ".log").read_text(errors="replace")
            check("=== CRASH" not in log and "AddressSanitizer" not in log, f"the {name} is well")
    finally:
        if view:
            view.stop()
        device.stop()
    print(f"{len(failed)} of the checks failed: {failed}" if failed else "all ok", out)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
