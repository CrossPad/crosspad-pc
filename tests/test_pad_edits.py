#!/usr/bin/env python3
"""A pad's edit, saved and discarded on the way out of the Sampler: what the kit's file and the editor say after.
An instrument's note too, discarded."""
import json
import pathlib
import sys
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "scripts"))
from encoder_walk import Sim   # noqa: E402

PAD, UP = 4, 5


def focus(sim, what):
    """Turns the encoder to the item whose label begins with @p what."""
    for _ in range(40):
        g = sim.group()
        label = g["items"][g["focus"]]["label"].strip() if g["focus"] >= 0 else ""
        if label.startswith(what):
            return label
        sim.rotate(1)
    raise AssertionError(f"no '{what}' in {[o['label'] for o in g['items']]}")


def until(sim, verb, key, want):
    for _ in range(100):
        if sim.cmd(verb).get(key) == want:
            return
        time.sleep(0.05)
    raise AssertionError(f"{verb}: {key} is not {want!r}: {sim.cmd(verb)}")


def editor(sim):
    sim.cmd("app_start", name="Sampler")
    until(sim, "app_list", "running", "Sampler")
    focus(sim, "EDIT")
    sim.press()
    sim.wait(0.3)
    sim.cmd("pad_press", pad=PAD, velocity=100)
    sim.wait(0.1)
    sim.cmd("pad_release", pad=PAD)
    sim.wait(0.3)
    return focus(sim, "PITCH ")


def edit_and(sim, answer):
    """One edit up, out, and @p answer to the question."""
    editor(sim)
    sim.press()
    sim.rotate(UP)
    sim.press()
    sim.back()              # the editor
    sim.wait(0.3)
    sim.back()              # the Sampler
    sim.wait(0.3)
    focus(sim, answer)
    sim.press()
    until(sim, "app_list", "running", "-")


def load(sim, name):
    kit = next(k["id"] for k in sim.cmd("kit_list")["kits"] if k["name"] == name)
    sim.cmd("kit_load", kit=kit)
    until(sim, "kit_status", "current", kit)
    until(sim, "kit_status", "loading", False)


def instrument(sim):
    """The pitched editor, on the first pad's note."""
    sim.cmd("app_start", name="Sampler")
    until(sim, "app_list", "running", "Sampler")
    focus(sim, "EDIT")
    sim.press()
    sim.wait(0.3)
    return int(focus(sim, "0"))


def main():
    sim = Sim(binary=sys.argv[1] if len(sys.argv) > 1 else None)
    try:
        load(sim, "Walk drums")
        saved = lambda: json.loads(next(pathlib.Path(sim.tmp.name).glob(
            "card/crosspad/kits/Walk drums/kit.json")).read_text())["pads"][PAD].get("pitch", 0)
        for answer, want in (("Discard", 0), ("Save", UP), ("Discard", UP)):
            edit_and(sim, answer)
            assert saved() == want, f"{answer}: the file has {saved()}, not {want}"
            shown = editor(sim)
            assert int(shown.split()[1]) == want, f"{answer}: the editor shows {shown}, not {want}"
            sim.back()
            sim.wait(0.3)
            sim.back()
            until(sim, "app_list", "running", "-")
            print(f"{answer}: {want}")

        load(sim, "Walk keys")
        note = instrument(sim)
        sim.press()
        sim.rotate(UP)
        sim.press()
        assert int(focus(sim, "0")) == note + UP, "the note did not change"
        sim.back()
        sim.wait(0.3)
        focus(sim, "Discard")
        sim.press()
        sim.wait(0.5)
        sim.back()
        until(sim, "app_list", "running", "-")
        assert instrument(sim) == note, "Discard: the note stayed"
        print(f"Discard: note {note}")
    finally:
        sim.close()


if __name__ == "__main__":
    main()
