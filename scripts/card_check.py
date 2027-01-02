#!/usr/bin/env python3
"""What a CrossPad writes to its card, seen in its view.

As live_check.py: a simulator plays the CrossPad, another shows it (--follow),
headless and silent. The view starts with nothing of the card, while the
CrossPad has a kit with edits that are not saved: those have to be there, then
the card file by file, then what is made on the CrossPad meanwhile -- a kit, a
sample, a song, a pattern -- by itself, each within its time. Exits 1 when a
step fails. About half a minute.

  python3 scripts/card_check.py
"""
import argparse, json, os, shutil, sys, tempfile, time

from pathlib import Path

from encoder_walk import tone
from live_check import contents
from twin_check import ROOT, Sim


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--binary", default=os.path.join(ROOT, "bin", "CrossPad" + (".exe" if os.name == "nt" else "")))
    ap.add_argument("--port", type=int, default=19898, help="three ports from here on are used")
    ap.add_argument("--out", default=None)
    a = ap.parse_args()
    out = os.path.abspath(a.out or tempfile.mkdtemp(prefix="card_check_"))
    os.makedirs(out, exist_ok=True)
    link, failed = a.port + 2, []

    def check(ok, what, detail=""):
        print(f"{'ok  ' if ok else 'FAIL'} {what}{'  ' + str(detail) if detail != '' else ''}", flush=True)
        if not ok:
            failed.append(what)
        return ok

    def within(seconds, what, name, show=lambda: ""):
        """Checks that it comes, and says when."""
        start = time.time()
        while not (ok := bool(what())) and time.time() - start < seconds:
            time.sleep(0.03)
        return check(ok, name, f"after {time.time() - start:.2f} s {show()}" if ok else show())

    device = Sim("device", a.binary, a.port, ["--lcd"], out, card=True, CROSSPAD_TWIN_LISTEN=str(link))
    card = Path(out, "profile_device", "card")
    kits = card / "crosspad" / "kits"
    view = None
    follow = ["--follow", f"tcp:127.0.0.1:{link}", "--lcd"]
    try:
        kit = lambda sim: (sim("kit_status")["current"] >= 0) and sim("kit_status")["name"]
        names = lambda sim: sorted(k["name"] for k in sim("kit_list")["kits"])
        at = lambda sim, **k: sim("live", **k)
        copied = lambda: view("twin").get("card", {})
        device("kit_load", kit=0)
        Sim.wait(lambda: kit(device) == "Walk drums", 10, "the kit")
        time.sleep(1.0)
        at(device, action="edit_kit", volume=37)

        view = Sim("view", a.binary, a.port + 1, follow, out)
        within(10, lambda: view("twin")["view"] == "LIVE", "the view is live")
        within(6, lambda: at(view).get("volume") == 37 and at(view)["edited"], "edits not saved, made before it was there",
               lambda: (at(view).get("volume"), at(view)["edited"]))
        within(20, lambda: copied()["listed"] and not copied()["missing"], "the whole card is here", copied)
        folder = Path(copied()["folder"])
        ours = lambda: {k: v for k, v in contents(folder).items() if v != "folder" and "/" in k and k != "crosspad/help.md"}   # the firmware's, not the card's
        theirs = lambda: {k: v for k, v in contents(card).items()
                          if v != "folder" and k.split("/")[0] in ("SONGS", "crosspad") and ".bak" not in k and ".tmp" not in k
                          and "/firmware/" not in k and "/.freeze/" not in k and "/.bake/" not in k}
        def odd():
            x, y = ours(), theirs()
            return sorted(k for k in set(x) | set(y) if x.get(k) != y.get(k))
        within(4, lambda: not odd(), "... and the same", odd)
        check(names(device) == names(view), "the kits", names(view))

        check(at(device, action="save_kit")["ok"], "the CrossPad saves the kit")
        within(3, lambda: not at(view)["edited"] and at(view).get("volume") == 37, "saved here too")

        # a kit made there
        shutil.copytree(kits / "Walk drums", kits / "Made just now")
        (kits / "Made just now" / "kit.json").write_text((kits / "Walk drums" / "kit.json").read_text().replace("Walk drums", "Made just now"))
        within(3, lambda: "Made just now" in names(view), "a new kit is in the list", lambda: names(view))
        # ... and a sample of half a megabyte in the kit that is open
        spec = json.loads((kits / "Walk drums" / "kit.json").read_text())
        tone(kits / "Walk drums/SAMPLES/new.wav", 300, 5.0)
        (kits / "Walk drums" / "kit.json").write_text(json.dumps(spec).replace("s0.wav", "new.wav", 1))
        new = folder / "crosspad/kits/Walk drums/SAMPLES/new.wav"
        size = (kits / "Walk drums/SAMPLES/new.wav").stat().st_size
        within(5, lambda: new.exists() and new.stat().st_size == size, f"a new sample is here ({size // 1000} kB)")
        within(3, lambda: "new.wav" in (folder / "crosspad/kits/Walk drums/kit.json").read_text(), "... and in the kit")
        shutil.rmtree(kits / "Made just now")
        within(3, lambda: "Made just now" not in names(view), "a kit removed there is gone here", lambda: names(view))

        # the song and its pattern, changed there by something that is no input here
        clips = at(view)["clips"]
        check(at(device, action="demo")["ok"], "the CrossPad's song changes")
        within(8, lambda: at(view)["clips"] == at(device)["clips"] > clips, "the song's new clip", lambda: (at(view)["clips"], at(device)["clips"]))
        for i in range(3):
            at(device, action="hit", ticks=48 * i, pad=i + 3)
        within(8, lambda: at(view)["events"] == at(device)["events"] >= 3, "the pattern's new hits", lambda: (at(view)["events"], at(device)["events"]))
        songs = at(view)["songs"]
        shutil.copytree(card / "SONGS" / at(device)["song"], card / "SONGS" / "Copied")
        within(4, lambda: "Copied" in [p.name for p in (folder / "SONGS").iterdir()], "a new song's folder")

        within(4, lambda: not odd(), "the copy is the same as the card", odd)
        stats = view("twin")["live"]
        check(stats["bad"] == 0 and stats["gaps"] == 0, "no state frame lost", stats)
        check(copied()["failed"] == 0, "no file given up", copied()["failed"])

        # gone and back: nothing is sent again
        before = copied()["bytes"]
        view.stop()
        view.log.close()
        # the home folder's link in the card's root, as a run that followed nothing leaves it (POSIX alone)
        home, stale = Path(out, "home"), folder / "Computer"
        home.mkdir()
        (home / "mine.txt").write_text("mine")
        if os.name != "nt":
            stale.symlink_to(home, target_is_directory=True)
        kept, shutil.rmtree = shutil.rmtree, lambda *x, **k: None       # its profile stays
        made, os.makedirs = os.makedirs, lambda p, *x, **k: made(p, exist_ok=True)
        try:
            view = Sim("view", a.binary, a.port + 1, follow, out)
        finally:
            shutil.rmtree, os.makedirs = kept, made
        within(10, lambda: copied().get("listed") and not copied()["missing"], "back again: the card is here", copied)
        check(not os.path.lexists(stale), "a link out of the card is gone")
        check((home / "mine.txt").read_text() == "mine", "... and what it led to is not")
        check(copied()["bytes"] < 1000, "... without sending it", f"{copied()['bytes']} bytes, {before} before")
        within(4, lambda: kit(view) == "Walk drums" and at(view)["events"] == at(device)["events"], "... and what is open is shown")
    finally:
        if view:
            view.stop()
        device.stop()
    print("logs in", out)
    if failed:
        raise SystemExit("FAILED: " + ", ".join(failed))


if __name__ == "__main__":
    main()
