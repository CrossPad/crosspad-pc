#!/usr/bin/env python3
"""How long CrossPad takes from a note to the sound server, and whether the
sound is whole. Linux with PipeWire; silent: it runs in a sandbox with a sound
server of its own and no sound card.

Per row a simulator plays into tests/latency/probe.cpp, which is the sink and
reads the server's clock:

  synth   a note to the synth from the control port: the way of the audio alone
  pad     a pad of a kit pressed: the way of a note from MIDI too
  tone    a sine held; breaks and silent samples in it
  beat    a pattern plays between the metronome's clicks: the most that a hit
          is off its place between two of them, in samples of 48000 a second

--busy: meanwhile the UI's thread opens one screen after another, sharp ones.

--changes: instead, the outputs are taken away and given back while the sine
plays, and what is heard a second later has to be whole; also with PulseAudio's
interface alone (no PipeWire of the simulator's own).

The ms are to the cycle in which the sink takes the sample; a sound card plays
it a block or two later. A note waits as long as the unluckiest one has to, a
block of the server's and what the engine's own do not fit into it, so that all
wait the same: p95-p5 is what is left of the difference.

  python3 scripts/audio_latency.py                    # the usual cases
  python3 scripts/audio_latency.py --route default --frames 128 --quantum 64
"""
import argparse, concurrent.futures, itertools, json, math, os, shutil, socket, struct, subprocess, sys, tempfile, threading, time, wave
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
INSIDE = "CROSSPAD_LATENCY_SANDBOX"


def in_sandbox(case, args):
    """This script for one row, where there is no sound card and nobody's sound server."""
    run = f"/run/user/{os.getuid()}"
    own = tempfile.mkdtemp(prefix="cplat")
    mask = ["--tmpfs", "/dev/snd", "--tmpfs", run]
    if os.path.exists("/run/dbus/system_bus_socket"):
        mask += ["--ro-bind", "/dev/null", "/run/dbus/system_bus_socket"]
    for tty in Path("/dev").glob("tty[AU][CS][MB]*"):
        mask += ["--ro-bind", "/dev/null", str(tty)]
    out = subprocess.run(["bwrap", "--dev-bind", "/", "/", *mask, "--unshare-pid", "--proc", "/proc", "--die-with-parent",
                            "--unsetenv", "DBUS_SESSION_BUS_ADDRESS", "--setenv", INSIDE, own,
                            "--setenv", "XDG_RUNTIME_DIR", own, "--setenv", "XDG_STATE_HOME", own,
                            "--setenv", "PIPEWIRE_RUNTIME_DIR", own, "--setenv", "PULSE_SERVER", f"unix:{own}/pulse/native",
                            sys.executable, __file__, *args, "--case", json.dumps(case)], capture_output=True, text=True)
    shutil.rmtree(own, ignore_errors=True)
    if out.returncode:
        raise SystemExit(f"{case}: {out.stderr}")
    return json.loads(out.stdout.splitlines()[-1])


class Server:
    def __init__(self, own):
        self.own = own
        self.log = open(Path(own, "server.log"), "w")
        self.start("pipewire")
        self.until(lambda: Path(own, "pipewire-0").exists(), "PipeWire")
        self.start("dbus-run-session", "--", "wireplumber")
        self.start("pipewire-pulse")
        self.until(lambda: self.pactl("info"), "its Pulse server")

    def start(self, *cmd):
        subprocess.Popen(cmd, stdout=self.log, stderr=self.log)

    @staticmethod
    def pactl(*cmd):
        return subprocess.run(["pactl", *cmd], capture_output=True).returncode == 0

    @staticmethod
    def until(what, name):
        for _ in range(100):
            if what():
                return
            time.sleep(0.1)
        raise SystemExit(name + " did not start")

    @staticmethod
    def quantum(frames):
        """What the server hands out at most and at least; 0: as it comes (32 to 2048, asked for by its clients)."""
        subprocess.run(["pw-metadata", "-n", "settings", "0", "clock.force-quantum", str(frames)], capture_output=True)


TONE_HZ = 480
RATES, FRAMES = (44100, 48000, 96000), (32, 48, 64, 128, 256, 512)   # core's AudioEngineSettings


def make_kit(card, rate):
    """Pad 1: 20 ms that begin at full level. Pad 2: half a minute of a sine."""
    kit = card / "crosspad/kits/Latency"
    (kit / "SAMPLES").mkdir(parents=True)
    for name, level in (("click", lambda i: 0.5 if i < rate // 50 else 0),
                        ("tone", lambda i: 0.5 * math.sin(2 * math.pi * TONE_HZ * i / rate))):
        with wave.open(str(kit / f"SAMPLES/{name}.wav"), "wb") as w:
            w.setparams((1, 2, rate, 0, "NONE", ""))
            w.writeframes(b"".join(struct.pack("<h", int(32767 * level(i)))
                                   for i in range(rate // 10 if name == "click" else rate * 30)))
    (kit / "kit.json").write_text(json.dumps({
        "name": "Latency", "author": "", "description": "", "version": "", "created_at": "", "type": 0,
        "pads": [{"note": i, "color": 1, "color_pressed": 1, "choke_group": 0, "volume": 100, "pan": 0, "playbackMode": 0,
                  "cycle": False, "samples": [["SAMPLES/click.wav"], ["SAMPLES/tone.wav"]][i] if i < 2 else []}
                 for i in range(16)]}))


def make_pattern(card):
    """Pad 1 on every eighth the click leaves free, at 120 bpm."""
    (card / "crosspad/sequences.json").write_text(json.dumps({
        "version": 1, "ppq": 96, "bpm": 120, "active": 0,
        "scenes": [{"bars": 1, "events": [[48 + 96 * i, 0, 127] for i in range(4)]}]}))


def off_the_grid(at):
    """Onsets ought to be a quarter of a second apart: the most two neighbours are off that."""
    return max((abs(b - a - 12000) for a, b in zip(at, at[1:])), default="nothing heard")


class Sim:
    def __init__(self, a, port, route, sink, rate, frames, work):
        self.port = port
        profile = Path(tempfile.mkdtemp(dir=work))
        make_kit(profile / "card", rate)
        make_pattern(profile / "card")
        prefs = {"sdcard_path": str(profile / "card"), "pw_takeover_default": False}
        if route == "sink":
            prefs.update(audio_out1=sink, audio_out1_pa=sink)
        (profile / "device_preferences.json").write_text(json.dumps(prefs))
        (profile / "preferences.json").write_text(json.dumps(
            {"cfg_audio_eng/sr_idx": RATES.index(rate), "cfg_audio_eng/fc_idx": FRAMES.index(frames), "cfg_system/usb_autoconn": 0}))
        self.log = profile / "log"
        self.proc = subprocess.Popen(
            [a.binary, "--lcd", *(["--hires"] if a.busy else [])], stdout=open(self.log, "w"), stderr=subprocess.STDOUT,
            env=dict(os.environ, CROSSPAD_REMOTE_PORT=str(self.port), CROSSPAD_PROFILE_DIR=str(profile),
                     CROSSPAD_ASSETS=str(ROOT / "bin/assets"), CROSSPAD_AUDIO="isolated", CROSSPAD_NO_MIDI="1", CROSSPAD_NO_SPLASH="1",
                     SDL_VIDEODRIVER="dummy", SDL_RENDER_DRIVER="software"))
        for _ in range(200):
            try:
                self("ping")
                break
            except OSError:
                time.sleep(0.1)
        else:
            raise SystemExit("the simulator did not start:\n" + self.log.read_text()[-1500:])
        self("kit_load", kit=0)
        for _ in range(100):
            if self("kit_status")["current"] == 0:
                break
            time.sleep(0.1)
        self("app_start", name="Sampler")
        time.sleep(1.5)

    def __call__(self, cmd, **args):
        with socket.create_connection(("127.0.0.1", self.port), timeout=10) as s:
            s.sendall((json.dumps(dict(args, cmd=cmd)) + "\n").encode())
            return json.loads(s.makefile().readline())

    def keep_busy(self):
        def screens():
            for name in itertools.cycle(("Mixer", "Settings")):
                try:
                    self("app_start", name=name)
                except (OSError, ValueError):
                    return   # it has ended
        threading.Thread(target=screens, daemon=True).start()

    def stop(self):
        self.proc.terminate()
        self.proc.wait(timeout=10)


class Probe:
    """The sink, a process."""
    def __init__(self, binary, port):
        self.proc = subprocess.Popen([binary, str(port)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self.proc.stdout.readline()

    def __call__(self, *args):
        self.proc.stdin.write(" ".join(map(str, args)) + "\n")
        self.proc.stdin.flush()
        return json.loads(self.proc.stdout.readline() or sys.exit("the probe is gone"))

    def stop(self):
        self.proc.kill()
        self.proc.wait()


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def changes(a, route, rate, frames, quantum):
    """[(what was done, whether it was all right, what was heard)]"""
    own = os.environ[INSIDE]
    server = Server(own)
    port = free_port()
    sink = Probe(a.probe, port)
    server.until(lambda: server.pactl("set-default-sink", "latency_probe"), "the probe's sink")
    if route == "pulse":
        os.environ["PIPEWIRE_REMOTE"] = "none"
    sim = Sim(a, port, "sink", "latency_probe", rate, frames, own)
    os.environ.pop("PIPEWIRE_REMOTE", None)      # the simulator's alone
    rows = []

    def output(slot, name):
        names = sim("audio_out_list")["devices"]
        got = sim("audio_out_set", slot=slot, index=next(i for i, n in enumerate(names) if name in n))
        assert got["connected"] == (name != "(None)"), got

    def step(what, heard=True, settle=1.0):
        sim("pad_release", pad=1)
        sim("pad_press", pad=1, velocity=127)
        time.sleep(settle)
        blocks, began = sim("stats")["audio"]["blocks"], time.time()
        tone = sink("tone", 1.5, TONE_HZ)
        pace = (sim("stats")["audio"]["blocks"] - blocks) * frames / rate / (time.time() - began)
        ok = abs(pace - 1) < 0.05 and (not heard or (not tone["breaks"] and not tone["silent"] and tone["peak"] > 0.3))
        rows.append((what, ok, f"{tone['breaks']} breaks, {tone['silent']} silent, peak {tone['peak']}, engine at {pace:.3f}"))

    try:
        step("as it starts")
        output(1, "(None)"); step("OUT 3/4 closed")
        output(1, "Latency probe"); step("OUT 3/4 opened")
        output(0, "(None)"); step("OUT 1/2 closed", heard=False)
        output(1, "(None)"); step("no output at all", heard=False)
        output(0, "Latency probe"); step("OUT 1/2 opened")
        sink.stop(); time.sleep(3)
        blocks = sim("stats")["audio"]["blocks"]
        time.sleep(1)
        ran = (sim("stats")["audio"]["blocks"] - blocks) * frames / rate
        rows.append(("its sink gone", ran > 0.8, f"{ran:.2f} s rendered in a second"))
        sink = Probe(a.probe, port)
        server.until(lambda: server.pactl("set-default-sink", "latency_probe"), "the probe's sink")
        time.sleep(5)
        step("the sink back")
    finally:
        sim.stop()
        sink.stop()
        if a.keep_log:
            with open(a.keep_log, "a") as f:
                f.write(f"\n=== changes {route} {rate}\n" + sim.log.read_text())
    return rows


def measure(a, route, rate, frames, quantum):
    own = os.environ[INSIDE]
    server = Server(own)
    server.quantum(quantum)
    port = free_port()
    probe = Probe(a.probe, port)
    server.until(lambda: server.pactl("set-default-sink", "latency_probe"), "the probe's sink")
    sim = Sim(a, port, route, "latency_probe", rate, frames, own)

    try:
        if a.busy:
            sim.keep_busy()
        pad = probe("notes", a.notes, '{"cmd":"pad_press","pad":0,"velocity":127}\t{"cmd":"pad_release","pad":0}')
        synth = probe("notes", a.notes, '{"cmd":"midi_note_on","note":60,"velocity":127}\t{"cmd":"midi_note_off","note":60}')
        time.sleep(1.5)
        sim("seq", action="play")
        time.sleep(1)
        beat = probe("onsets", 4)["at"]
        sim("seq", action="stop")
        time.sleep(0.3)
        sim("pad_press", pad=1, velocity=127)
        time.sleep(0.5)
        tone = probe("tone", a.seconds, TONE_HZ)
        stats = sim("stats")["audio"]
    finally:
        sim.stop()
        if a.keep_log:
            with open(a.keep_log, "a") as f:
                f.write(f"\n=== {route} {rate} {frames} {quantum}\n" + sim.log.read_text())
    return dict(route=route, rate=rate, frames=frames, asked=quantum, synth=synth, pad=pad, tone=tone, beat=beat, stats=stats)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--binary", default=str(ROOT / "bin/CrossPad"))
    ap.add_argument("--probe", default=str(ROOT / "bin/audio_probe"))
    ap.add_argument("--route", nargs="*", default=["sink", "default"], help="a sink by name, the system's default")
    ap.add_argument("--rate", nargs="*", type=int, default=[44100, 48000], help="the engine's")
    ap.add_argument("--frames", nargs="*", type=int, default=[128], help="the engine's block")
    ap.add_argument("--quantum", nargs="*", type=int, default=[0], help="the sound server's block; 0: its own choice")
    ap.add_argument("--notes", type=int, default=20)
    ap.add_argument("--seconds", type=float, default=8, help="of the sine")
    ap.add_argument("--json", help="the rows, into this file")
    ap.add_argument("--keep-log", help="the simulators' logs, into this file")
    ap.add_argument("--busy", action="store_true")
    ap.add_argument("--changes", action="store_true")
    ap.add_argument("--way", nargs="*", default=["pipewire", "pulse"], help="of --changes")
    ap.add_argument("--jobs", type=int, default=4)
    ap.add_argument("--case", help=argparse.SUPPRESS)
    a = ap.parse_args()
    if a.case:
        print(json.dumps((changes if a.changes else measure)(a, *json.loads(a.case))))
        return
    if not shutil.which("bwrap") or not shutil.which("pipewire"):
        raise SystemExit("needs bubblewrap and PipeWire")
    if a.changes:
        bad = 0
        with concurrent.futures.ThreadPoolExecutor(a.jobs) as pool:
            cases = [(way, rate, 128, 0) for way, rate in (("pipewire", 44100), ("pipewire", 48000), ("pulse", 48000))
                     if way in a.way]
            for case, rows in zip(cases, pool.map(lambda case: in_sandbox(case, sys.argv[1:]), cases)):
                print(case[0], case[1])
                for what, ok, heard in rows:
                    bad += not ok
                    print(f"  {'ok  ' if ok else 'FAIL'} {what:18} {heard}")
        raise SystemExit(bad)
    ms = lambda r: f"{r['median']:.1f} {r['p95']:.1f} {r['p95'] - r['p5']:.2f}" + (f" ({r['lost']} lost)" if r["lost"] else "")
    print(f"{'route':8}{'engine':>12}{'server':>8}{'synth ms (median, p95, p95-p5)':>34}{'pad ms':>20}{'beat':>6}   tone")
    rows = []
    with concurrent.futures.ThreadPoolExecutor(a.jobs) as pool:
        for r in pool.map(lambda case: in_sandbox(case, sys.argv[1:]),
                          itertools.product(a.route, a.rate, a.frames, a.quantum)):
            rows.append(r)
            print(f"{r['route']:8}{str(r['frames']) + '/' + str(r['rate']):>12}{r['tone']['quantum']:>8}{ms(r['synth']):>34}"
                  f"{ms(r['pad']):>20}{off_the_grid(r['beat']):>6}   {r['tone']['breaks']} breaks ({r['tone']['skipped']} the server's), {r['tone']['silent']} silent, "
                  f"peak {r['tone']['peak']}; missed {r['stats']['missed']}, late notes {r['stats'].get('late_notes', '?')}", flush=True)
    if a.json:
        Path(a.json).write_text(json.dumps(rows, indent=1))


if __name__ == "__main__":
    main()
