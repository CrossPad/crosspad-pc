#!/usr/bin/env python3
"""A view (--follow) told wrong places by its CrossPad.

A simulator plays the CrossPad, another shows it, and between them this script changes what the first says about
where its app is (crosspad-gui twin/place.h): bytes changed, numbers at their limits, cut off. Each app is opened
in turn and touched, so that the places come from all over it. The view has to stay alive and to be where the
CrossPad is right after. The same seed every time; best in a build with -DASAN=ON.

  python3 tests/test_place_fuzz.py bin/CrossPad [places an app] [seed] [app ...]
"""
import os, random, socket, sys, tempfile, threading, time

from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
from twin_check import Sim  # noqa: E402

BINARY = os.path.abspath(sys.argv[1])
PLACES = int(sys.argv[2]) if len(sys.argv) > 2 else 40
SEED = int(sys.argv[3]) if len(sys.argv) > 3 else 20261223
APPS = sys.argv[4:] or ["Sampler", "Sequencer", "Song", "Arrange", "Mixer", "PadMixer", "Recorder", "Slicer", "PitchPlay",
                        "Instructions", "Settings", "Firmware"]
PORT = 25000          # four an app
PLACE = 8


def unpack(b):
    out = bytearray()
    for i in range(0, len(b), 8):
        out += bytes(v | ((b[i] >> k & 1) << 7) for k, v in enumerate(b[i + 1:i + 8]))
    return bytes(out)


def pack(b):
    out = bytearray()
    for i in range(0, len(b), 7):
        part = b[i:i + 7]
        out.append(sum((v >> 7) << k for k, v in enumerate(part)))
        out += bytes(v & 0x7F for v in part)
    return bytes(out)


class Between:
    """Carries both ways; the state frames are numbered here, so that one more is no gap."""
    def __init__(self, listen, to):
        self.server = socket.create_server(("127.0.0.1", listen))
        self.to, self.seq, self.place, self.places = to, 0, None, []
        self.lock, self.view = threading.Lock(), None
        threading.Thread(target=self.run, daemon=True).start()

    def run(self):
        self.view, _ = self.server.accept()
        board = socket.create_connection(("127.0.0.1", self.to))
        threading.Thread(target=self.up, args=(board,), daemon=True).start()
        buf = b""
        while d := board.recv(4096):
            buf += d
            while b"\xf7" in buf:
                m, buf = buf.split(b"\xf7", 1)
                self.down(m + b"\xf7")

    def up(self, board):
        try:
            while d := self.view.recv(4096):
                board.sendall(d)
        except OSError:
            pass

    def down(self, m):
        with self.lock:
            if m[:4] == b"\xf0\x7d\x1f\x0c":
                if m[4] == PLACE:
                    self.place = m
                    self.places.append(unpack(m[11:-1]))
                m = m[:5] + bytes([self.seq >> 7 & 0x7F, self.seq & 0x7F]) + m[7:]
                self.seq = (self.seq + 1) % (1 << 14)
            try:
                self.view.sendall(m)
            except OSError:
                pass

    def say(self, body):
        """A place of our own, at the moment of the last genuine one."""
        m = self.place[:11] + pack(body) + b"\xf7"
        with self.lock:
            m = m[:5] + bytes([self.seq >> 7 & 0x7F, self.seq & 0x7F]) + m[7:]
            self.seq = (self.seq + 1) % (1 << 14)
            self.view.sendall(m)


def spoilt(rnd, body):
    """The app and the top bar stay: only the app's own bytes are wrong."""
    at = 1 + body[0]
    at += 1 + body[at] + 1                       # the names, the bar's page
    own = bytearray(body[at + 1:])
    if not own:                                  # an app that says nothing, the home screen
        return None
    how = rnd.randrange(6)
    if how == 0:
        del own[rnd.randrange(len(own)):]
    elif how == 1:
        i = rnd.randrange(len(own))
        own[i:i + 1] = rnd.choice([b"\xff\xff\xff\xff\x07", b"\xff\xff\xff\xff\x0f", b"\xff\x7f", b"\x7f", b"\x80\x80\x04"])
    elif how == 2:
        own[rnd.randrange(len(own))] ^= 1 << rnd.randrange(8)
    else:
        for _ in range(rnd.randrange(1, 5)):
            own[rnd.randrange(len(own))] = rnd.choice([rnd.randrange(8), rnd.randrange(16), rnd.randrange(256)])
    own = own[:170]
    return body[:at] + bytes([len(own)]) + bytes(own)


def fuzz(n, app):
    rnd = random.Random(f"{SEED}{app}")
    port, out = PORT + 4 * n, tempfile.mkdtemp(prefix=f"place_fuzz_{app}_")
    device = Sim("device", BINARY, port, ["--lcd"], out, card=True, CROSSPAD_TWIN_LISTEN=str(port + 2))
    between = Between(port + 3, port + 2)
    view = Sim("view", BINARY, port + 1, ["--follow", f"tcp:127.0.0.1:{port + 3}", "--lcd"], out)
    said = 0
    try:
        Sim.wait(lambda: view("twin")["view"] == "LIVE" and view("twin").get("card", {}).get("listed")
                 and not view("twin")["card"]["missing"], 60, "the view")
        device("kit_load", kit=0)
        time.sleep(1)
        device("app_start", name=app)
        Sim.wait(lambda: view("ui_tree")["running"] == app, 20, app)
        while said < PLACES and view.proc.poll() is None:
            if said % 8 == 0:                    # somewhere else in the app
                if rnd.random() < 0.3:
                    device("power_click")
                    time.sleep(0.2)
                    device("app_start", name=app)
                device("click", x=rnd.randrange(10, 310), y=rnd.randrange(50, 235), space="lcd", hold_ms=60)
                time.sleep(0.5)
            body = spoilt(rnd, rnd.choice(between.places[-6:]))
            said += 1
            if body is None:
                continue
            between.say(body)
            time.sleep(rnd.choice([0.3, 0.35, 0.6]))        # it is gone to once it has lasted
        time.sleep(0.5)
        if view.proc.poll() is None:             # and back
            device("power_click"); time.sleep(0.3)
            device("app_start", name="Settings" if app != "Settings" else "Mixer"); time.sleep(0.5)
            device("app_start", name=app)
            where = lambda s: s("ui_tree")["running"]
            Sim.wait(lambda: where(view) == where(device), 20, "the view to be where the CrossPad is")
        bad = view.proc.poll() is not None
        why = "died"
    except (OSError, ValueError, SystemExit) as e:
        bad, why = True, f"{type(e).__name__} {e}"
    finally:
        died = view.proc.poll()
        for sim in (view, device):
            sim.stop()
    log = open(os.path.join(out, "view.log"), errors="replace").read()
    bad = bad or "AddressSanitizer" in log or "runtime error" in log or "=== CRASH" in log
    print(f"{'FAIL' if bad else 'ok  '} {app:12} {said} places" + (f"  {why} (exit {died}); {out}" if bad else ""), flush=True)
    if bad:
        i = max(log.find("ERROR: AddressSanitizer"), log.find("=== CRASH"), 0)
        print(log[i - 400 if i > 400 else 0:][:2500] if i else log[-1200:])
    return bad


if __name__ == "__main__":
    with ThreadPoolExecutor(6) as pool:
        sys.exit(1 if any(list(pool.map(lambda x: fuzz(*x), enumerate(APPS)))) else 0)
