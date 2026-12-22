#!/usr/bin/env python3
"""Runtime apps from outside: installs, opens, drives, kills and removes the
examples of sdk/examples in a simulator of its own, over the control port.

    tests/test_runtime_apps.py bin/CrossPad [--shots DIR] [--native DIR] [simulator arguments]

--native: a folder with a built native app (sdk/examples/hello-native).
Exit status 0 when everything was seen.
"""
import argparse
import base64
import json
import os
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

EXAMPLES = Path(__file__).resolve().parent.parent / "sdk" / "examples"
with socket.create_server(("127.0.0.1", 0)) as free:
    PORT = free.getsockname()[1]


class Simulator:
    def __init__(self, binary, args, profile, shots):
        self.binary, self.profile, self.shots, self.shot_count = binary, profile, shots, 0
        self.env = dict(os.environ, CROSSPAD_REMOTE_PORT=str(PORT), CROSSPAD_PROFILE_DIR=str(profile),
                        CROSSPAD_AUDIO="off", CROSSPAD_NO_MIDI="1", CROSSPAD_NO_SPLASH="1",
                        CROSSPAD_REMOTE_REQUIRED="1")
        self.env.setdefault("SDL_VIDEODRIVER", "dummy")
        self.env.setdefault("SDL_RENDER_DRIVER", "software")
        self.log = open(profile / "simulator.log", "w+")
        self.process = subprocess.Popen([binary, *args], env=self.env, stdout=self.log, stderr=subprocess.STDOUT)
        self.wait("a control port", self.alive, 60)

    def alive(self):
        assert self.process.poll() is None, "the simulator ended: %s" % self.process.returncode
        try:
            return self.do("ping")["ok"]
        except OSError:
            return False

    def do(self, cmd, **fields):
        with socket.create_connection(("127.0.0.1", PORT), timeout=15) as s:
            s.sendall(json.dumps(dict(fields, cmd=cmd)).encode() + b"\n")
            return json.loads(s.makefile().readline())

    def run(self, *args):
        return subprocess.run([self.binary, *args], env=self.env, capture_output=True, text=True)

    def install(self, path, name):
        """By the command line, and waits for the launcher of the running one."""
        self.command("--install-app", path)
        self.wait("in the launcher: " + name, lambda: name in self.apps()["apps"])

    def command(self, option, value, works=True):
        done = self.run(option, str(value))
        check("%s %s: %s" % (option, Path(value).name, (done.stdout or done.stderr).strip()[-120:]),
              (done.returncode == 0) == works)

    def leave(self):
        self.do("power_click")
        self.in_front("-")

    def wait(self, what, seen, seconds=10):
        end = time.monotonic() + seconds
        while not (got := seen()):
            assert time.monotonic() < end, "not seen: " + what
            time.sleep(0.05)
        print("ok  ", what, flush=True)
        return got

    def wait_text(self, text):
        self.wait("on the screen: " + text, lambda: self.do("ui_find", text=text)["count"])

    def apps(self):
        return self.do("app_list")

    def in_front(self, name):
        self.wait("in front: " + name, lambda: self.apps()["running"] == name)

    def state(self, id):
        return next((a for a in self.do("runtime_apps").get("apps") or [] if a["id"] == id), None)

    def shot(self, name):
        time.sleep(0.2)
        data = base64.b64decode(self.do("screenshot", region="lcd")["data"])
        if self.shots:
            self.shot_count += 1
            (self.shots / ("%02d-%s.png" % (self.shot_count, name))).write_bytes(data)
        return data

    def turn(self, steps):
        self.do("encoder_rotate", delta=steps)

    def press(self):
        self.do("encoder_press")
        time.sleep(0.1)
        self.do("encoder_release")


def check(what, ok):
    assert ok, "wrong: " + what
    print("ok  ", what, flush=True)


def hello(sim, work):
    # The same app, only it says who it is: the test has to kill it.
    folder = work / "hello"
    shutil.copytree(EXAMPLES / "hello", folder)
    main = folder / "main.py"
    main.write_text(main.read_text()
                    .replace("app = App()", "app = App(sharp=True)\nimport os\nprint('pid', os.getpid())")
                    .replace("def start(w, h):", "def start(w, h):\n    print('width', w)"))

    sim.install(folder, "Hello")
    check("--list-apps", "Hello" in sim.run("--list-apps").stdout)
    apps = sim.profile / "apps"
    check("the apps are the owner's alone", os.name == "nt" or apps.stat().st_mode & 0o777 == 0o700)

    sim.do("app_start", name="hello")
    sim.wait_text("Press a pad")
    check("it is as wide as the display", "width %d" % sim.do("screenshot", region="lcd")["width"]
          in sim.state("hello")["log"])
    before = sim.shot("hello")
    sim.do("pad_press", pad=5, velocity=100)
    sim.wait_text("Pad 6, velocity 100")
    check("the screenshot changed", sim.shot("hello-pad") != before)
    check("the pad is lit", sim.do("led_state")["colors"][5].lower().strip("#") == "00a0ff")
    sim.do("pad_release", pad=5)

    log = sim.wait("print() in the log", lambda: [l for l in sim.state("hello")["log"] if l.startswith("pid ")])
    os.kill(int(log[-1].split()[1]), getattr(signal, "SIGKILL", signal.SIGTERM))
    sim.wait_text("Hello stopped")
    sim.shot("hello-killed")
    sim.press()
    sim.wait_text("Press a pad")
    sim.press()         # Bye: the app ends itself
    sim.in_front("-")

    sim.do("app_start", name="Hello")
    sim.wait_text("Press a pad")
    sim.leave()

    sim.do("app_start", name="Hello")
    sim.wait_text("Press a pad")
    if os.name == "nt":     # its process is in the folder: refused, and nothing is lost
        sim.command("--remove-app", "hello", works=False)
        check("it is all there", (apps / "hello" / "main.py").exists())
        sim.leave()
        sim.wait("removed once it is closed", lambda: sim.run("--remove-app", "hello").returncode == 0)
    else:
        sim.command("--remove-app", "hello")
        sim.leave()
    sim.wait("it has gone", lambda: "Hello" not in sim.apps()["apps"])
    check("its folder too", not (apps / "hello").exists())
    sim.command("--remove-app", "hello", works=False)
    check("the port installs nothing", not sim.do("app_install", path=str(folder))["ok"])


def crash(sim, work):
    folder = work / "broken"
    folder.mkdir()
    (folder / "manifest.json").write_text('{"id": "broken", "name": "Broken", "entry": "main.py"}')
    (folder / "main.py").write_text("print('no line end', end='')\nraise RuntimeError('on purpose')\n")
    sim.install(folder, "Broken")
    sim.do("app_start", name="Broken")
    sim.wait_text("on purpose")
    sim.shot("broken")
    sim.leave()
    (folder / "manifest.json").write_text('{"id": "broken", "name": "Mixer", "entry": "main.py"}')
    sim.command("--install-app", folder)
    sim.wait("a name that is taken", lambda: "Mixer already" in sim.state("broken")["error"])
    # An app that does not go when it is told to
    (folder / "manifest.json").write_text('{"id": "broken", "name": "Broken", "entry": "main.py"}')
    (folder / "main.py").write_text("import os, time\nprint('deaf', os.getpid())\nwhile True: time.sleep(1)\n")
    sim.install(folder, "Broken")
    sim.do("app_start", name="Broken")
    line = sim.wait("it runs", lambda: [l for l in sim.state("broken")["log"] if l.startswith("deaf ")])
    sim.leave()

    def killed():
        if os.name == "nt":     # it holds the folder as long as it lives
            return sim.run("--remove-app", "broken").returncode == 0
        try:
            os.kill(int(line[-1].split()[1]), 0)
        except ProcessLookupError:
            return True

    sim.wait("an app that does not go is killed", killed)
    if os.name != "nt":
        sim.command("--remove-app", "broken")


def step_seq(sim, work):
    archive = shutil.make_archive(str(work / "step-seq"), "zip", EXAMPLES, "step-seq")
    sim.install(archive, "Step Seq")
    sim.do("app_start", name="Step Seq")
    sim.wait_text("Tempo 120")
    for pad in (0, 4, 8, 12):
        sim.do("pad_press", pad=pad, velocity=100)
        sim.do("pad_release", pad=pad)
    sim.wait("a step's colour", lambda: "0030FF" in [c.upper().strip("#") for c in sim.do("led_state")["colors"]])
    if sys.platform == "darwin":
        # Homebrew's SDL2 is sdl2-compat, which hands an event pushed by the
        # control port on with wheel.y = 0. A real wheel has it.
        print("SKIP the encoder's turns: encoder_rotate does nothing on this SDL", flush=True)
    else:
        sim.turn(5)
        sim.wait("the encoder's turns reach the app", lambda: not sim.do("ui_find", text="Tempo 120")["count"])
    sim.shot("step-seq")
    sim.leave()


def visualiser(sim):
    sim.install(EXAMPLES / "pad-visualiser", "Pad Visualiser")
    sim.do("app_start", name="Pad Visualiser")
    sim.in_front("Pad Visualiser")
    sim.wait("the app says so", lambda: sim.do("ui_find", text="starts ...")["count"] == 0)
    before = sim.shot("visualiser")
    for pad, velocity in ((0, 20), (5, 60), (10, 90), (15, 127)):
        sim.do("pad_press", pad=pad, velocity=velocity)
    check("the canvas changed", sim.shot("visualiser-pads") != before)
    for pad in (0, 5, 10, 15):
        sim.do("pad_release", pad=pad)
    panel = sim.do("screenshot", region="lcd")
    x, y = panel["width"] // 2 + 10, panel["height"] // 2       # on the disc of pad 7 or 11
    sim.do("drag", x1=x, y1=y, x2=x, y2=y, ms=50, rest_ms=700)
    sim.wait("a finger on the canvas plays a pad",
             lambda: {"0064C8"} & {c.upper().strip("#") for c in sim.do("led_state")["colors"]})
    sim.leave()


def web_page(sim, work):
    body = json.dumps({"cmd": "app_start", "name": "Mixer"}) + "\n"
    with socket.create_connection(("127.0.0.1", PORT), timeout=5) as s:
        s.sendall(("POST / HTTP/1.1\r\nHost: x\r\nContent-Length: %d\r\n\r\n%s" % (len(body), body)).encode())
        try:
            answer = s.recv(100)
        except OSError:
            answer = b""
    check("a web page's request does nothing", not answer and sim.apps()["running"] == "-")


def native(sim, folder):
    sim.install(folder, "Hello Native")
    for again in (False, True):
        sim.do("app_start", name="Hello Native")
        sim.wait_text("Hello from a library, one of %d apps" % (len(sim.apps()["apps"])))
        check("its pad is lit", sim.do("led_state")["colors"][0].lower().strip("#") == "00ff00")
        if not again:
            sim.shot("native")
            sim.command("--install-app", folder)        # over the one that runs
            sim.leave()
            time.sleep(1.5)                             # the launcher's next look at the folder
        else:
            sim.command("--remove-app", "hello-native")
            sim.leave()
            sim.wait("it has gone", lambda: "Hello Native" not in sim.apps()["apps"])


def sdk():
    sys.path.insert(0, str(EXAMPLES.parent / "python"))
    from crosspad_app import rgb565
    check("rgb565()", rgb565(bytes([255, 0, 0, 0, 255, 0, 0, 0, 255])) == bytes([0, 0xF8, 0xE0, 7, 0x1F, 0]))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("binary")
    parser.add_argument("--shots", type=Path)
    parser.add_argument("--native")
    options, args = parser.parse_known_args()
    if options.shots:
        options.shots.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="crosspad-apps-"))
    (work / "profile").mkdir()
    sim = None
    try:
        sdk()
        sim = Simulator(os.path.abspath(options.binary), args, work / "profile", options.shots)
        hello(sim, work)
        crash(sim, work)
        web_page(sim, work)
        step_seq(sim, work)
        visualiser(sim)
        if options.native:
            native(sim, options.native)
        check("the simulator still answers", sim.alive())
        check("every picture was found", "unknown driver letter" not in
              (work / "profile" / "simulator.log").read_text(errors="replace"))
    except AssertionError as e:
        print("FAILED", e)
        if sim:
            sim.shot("failed") if sim.process.poll() is None else None
            print((work / "profile" / "simulator.log").read_text(errors="replace")[-6000:])
        return 1
    finally:
        if sim:
            sim.process.terminate()
            try:
                sim.process.wait(10)
            except subprocess.TimeoutExpired:
                sim.process.kill()
                sim.process.wait()
            sim.log.close()
        shutil.rmtree(work, ignore_errors=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
