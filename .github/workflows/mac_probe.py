"""Temporary: start the simulator on a runner, drive it, keep the evidence."""
import base64, json, os, socket, subprocess, sys, time, traceback

mode = sys.argv[1]
extra = sys.argv[2:]
os.makedirs("out", exist_ok=True)
env = dict(os.environ, CROSSPAD_REMOTE_PORT="19902", CROSSPAD_PROFILE_DIR=os.path.abspath("out/prof-" + mode),
           CROSSPAD_NO_MIDI="1", CROSSPAD_AUDIO="off", CROSSPAD_NO_SPLASH="1", CROSSPAD_REMOTE_REQUIRED="1")
if mode == "dummy":
    env.update(SDL_VIDEODRIVER="dummy", SDL_RENDER_DRIVER="software")
midi_in = midi_out = None
if mode == "cocoa":   # the whole thing, on the runner's (virtual) sound and MIDI
    import rtmidi
    midi_out = rtmidi.MidiOut(); midi_out.open_virtual_port("CrossPad probe")
    midi_in = rtmidi.MidiIn(); midi_in.open_virtual_port("CrossPad probe")
    env.update(CROSSPAD_AUDIO="on")
    del env["CROSSPAD_NO_MIDI"]
log = open(f"out/{mode}.log", "w")
if mode == "lcd":
    extra = ["--lcd"]
if mode == "hires":
    extra = ["--lcd", "--hires"]
p = subprocess.Popen(["bin/CrossPad", *extra], env=env, stdout=log, stderr=subprocess.STDOUT)


def cmd(d):
    with socket.create_connection(("127.0.0.1", 19902), timeout=5) as s:
        s.settimeout(15)
        s.sendall((json.dumps(d) + "\n").encode())
        buf = b""
        while b"\n" not in buf:
            chunk = s.recv(65536)
            if not chunk:
                break
            buf += chunk
    return json.loads(buf)




def wait_up(seconds):
    end = time.time() + seconds
    while time.time() < end:
        try:
            cmd({"cmd": "ping"})
            return True
        except (OSError, ValueError):
            time.sleep(0.5)
    return False


def pids():
    return [int(x) for x in subprocess.run(["pgrep", "-f", "bin/CrossPad"], capture_output=True, text=True).stdout.split()]


def front(pid):
    r = subprocess.run(["osascript", "-e", 'tell application "System Events" to set frontmost of (first process whose unix id is %d) to true' % pid,
                        "-e", 'delay 1', "-e", 'tell application "System Events" to name of first process whose frontmost is true'],
                       capture_output=True, text=True, timeout=60)
    print("frontmost:", r.stdout.strip(), r.stderr.strip())


def key_cmd(ch):
    r = subprocess.run(["osascript", "-e", 'tell application "System Events" to keystroke "%s" using command down' % ch],
                       capture_output=True, text=True, timeout=60)
    print("Cmd+" + ch, "sent", r.returncode, r.stderr.strip())


def ended(seconds, what):
    try:
        p.wait(seconds)
        print(what, "ended it, exit", p.returncode)
    except subprocess.TimeoutExpired:
        print(what, "did NOT end it")


def window(pid):
    r = subprocess.run(["osascript", "-e", 'tell application "System Events" to tell (first process whose unix id is %d) to get {position, size} of window 1' % pid],
                       capture_output=True, text=True, timeout=60)
    print("window x, y, w, h:", r.stdout.strip(), r.stderr.strip())
    return [int(v) for v in r.stdout.split(",")]


def real_click(label):
    """A real pointer click on a label of the pad map: the display's pixels to the screen's points."""
    front(p.pid)
    item = cmd({"cmd": "ui_find", "text": label})["items"][0]
    shot = cmd({"cmd": "screenshot"})
    wx, wy, ww, wh = window(p.pid)
    ratio = shot["width"] / ww
    global ratio_seen
    ratio_seen = round(ratio)
    bar = wh - shot["height"] / ratio
    x = wx + (item["x"] + item["w"] / 2) / ratio
    y = wy + bar + (item["y"] + item["h"] / 2) / ratio
    print("display", shot["width"], shot["height"], "ratio", ratio, "click", label, "at", int(x), int(y))
    subprocess.run(["cliclick", "c:%d,%d" % (x, y)])
    time.sleep(2)
    print("running after the real click:", cmd({"cmd": "app_list"})["running"])


def sound():
    import numpy, sounddevice
    hole = next(i for i, d in enumerate(sounddevice.query_devices()) if "BlackHole" in d["name"])
    print(cmd({"cmd": "app_start", "name": "MLPiano"}))
    time.sleep(2)
    rec = sounddevice.rec(int(2 * 48000), samplerate=48000, channels=2, device=hole)
    time.sleep(0.4)
    cmd({"cmd": "pad_press", "pad": 4})
    time.sleep(0.6)
    print("level while held:", cmd({"cmd": "audio_level"}))
    cmd({"cmd": "pad_release", "pad": 4})
    sounddevice.wait()
    print("recorded back from BlackHole: peak", float(numpy.abs(rec).max()), "rms", float(numpy.sqrt((rec ** 2).mean())))


def midi_out_from_pads():
    for app in ("DawControl", "Settings", "MLPiano", "Sampler"):
        cmd({"cmd": "app_start", "name": app})
        time.sleep(1.5)
        while midi_in.get_message():
            pass
        cmd({"cmd": "pad_press", "pad": 1})
        time.sleep(0.2)
        cmd({"cmd": "pad_release", "pad": 1})
        time.sleep(0.5)
        got = []
        while (m := midi_in.get_message()):
            got.append(m[0])
        print("MIDI out from a pad in", app, got[:6])


ok = False
try:
    ok = wait_up(40)
    if ok:
        time.sleep(3)
        shot = cmd({"cmd": "screenshot"})
        open(f"out/{mode}-port.png", "wb").write(base64.b64decode(shot["data"]))
        if mode == "cocoa":
            front(p.pid)
            subprocess.run(["screencapture", "-x", "out/cocoa-screen.png"])
            outs, ins = cmd({"cmd": "audio_out_list"}), cmd({"cmd": "audio_in_list"})
            print("outs", outs, "\nins", ins)
            for i, n in enumerate(outs.get("devices", [])):
                if "BlackHole" in n:
                    print(cmd({"cmd": "audio_out_set", "slot": 0, "index": i}))
            midi_out.send_message([0x90, 36, 110])
            time.sleep(0.5)
            print("pad after MIDI NoteOn:", cmd({"cmd": "stats"})["pads"][0])
            midi_out.send_message([0x80, 36, 0])
            for step in (sound, midi_out_from_pads):
                try:
                    step()
                except Exception as e:
                    print(step.__name__, "failed:", repr(e))
            front(p.pid)
            key_cmd("q")
            ended(15, "Cmd+Q")
        if mode == "hires":
            subprocess.run(["screencapture", "-x", "out/hires.png"])
            real_click("Help")
            subprocess.run(["screencapture", "-x", "out/hires-help.png"])
            cmd({"cmd": "key", "keycode": 27})
            time.sleep(1)
            try:
                cmd({"cmd": "key", "keycode": 0x40000044})   # F11: the whole screen
            except (OSError, ValueError):
                pass
            time.sleep(6)
            s = cmd({"cmd": "screenshot"})
            print("fullscreen display", s["width"], s["height"])
            subprocess.run(["screencapture", "-x", "out/hires-full.png"])
            front(p.pid)
            item = cmd({"cmd": "ui_find", "text": "Help"})["items"][0]
            x, y = item["x"] + item["w"] // 2, item["y"] + item["h"] // 2
            ratio = ratio_seen
            subprocess.run(["cliclick", "c:%d,%d" % (x // ratio, y // ratio)])
            time.sleep(2)
            print("fullscreen: running after the real click:", cmd({"cmd": "app_list"})["running"])

            def port_click(what):
                cmd({"cmd": "key", "keycode": 27})
                time.sleep(1.5)
                print(what, "before:", cmd({"cmd": "app_list"})["running"])
                it = cmd({"cmd": "ui_find", "text": "Help"})["items"][0]
                print(what, "port click:", cmd({"cmd": "click", "space": "lcd", "x": it["x"] + it["w"] // 2, "y": it["y"] + it["h"] // 2}))
                time.sleep(1.5)
                print(what, "running after it:", cmd({"cmd": "app_list"})["running"])
            port_click("fullscreen")
            cmd({"cmd": "key", "keycode": 0x40000044})   # F11 back to a window
            time.sleep(4)
            front(p.pid)
            subprocess.run(["osascript", "-e", 'tell application "System Events" to tell (first process whose unix id is %d) to set size of window 1 to {900, 600}' % p.pid])
            time.sleep(4)
            window(p.pid)
            s = cmd({"cmd": "screenshot"})
            print("resized display", s["width"], s["height"])
            port_click("resized")
            cmd({"cmd": "key", "keycode": 27})
            time.sleep(1.5)
            cmd({"cmd": "drag", "x1": 200, "y1": 3, "x2": 200, "y2": 400, "ms": 200})
            time.sleep(1.5)
            t = cmd({"cmd": "top_bar"})
            print("port drag down: drawer open", t["drawer_open"])
            cmd({"cmd": "power_hold"})
            time.sleep(1)
            before = cmd({"cmd": "enc_group"})
            cmd({"cmd": "encoder_rotate", "delta": 2})
            time.sleep(1)
            print("pushed wheel reaches the encoder:", before != cmd({"cmd": "enc_group"}), cmd({"cmd": "top_bar"})["focus_at"])
            cmd({"cmd": "power_hold"})
            cmd({"cmd": "key", "keycode": 27})
            time.sleep(1.5)
            real_click("Help")
            subprocess.run(["screencapture", "-x", "out/hires-resized.png"])
        if mode == "lcd":
            # F11 restarts the simulator with the other flag, both ways
            for turn in ("to fullscreen", "back"):
                before = pids()
                try:
                    cmd({"cmd": "key", "keycode": 0x40000044})
                except (OSError, ValueError):
                    pass   # it may be gone before it answers
                end = time.time() + 30
                while time.time() < end and any(x in pids() for x in before):
                    time.sleep(0.3)
                up = wait_up(40)
                print("F11", turn, "old", before, "now", pids(), "answers", up)
                subprocess.run(["ps", "-o", "pid,stat,command", "-p", ",".join(map(str, pids() or [1]))])
                if not up:
                    for x in pids():
                        subprocess.run(["sample", str(x), "3", "-file", f"out/restart-{x}-sample.txt"])
                    ok = False
                    break
                time.sleep(3)
                subprocess.run(["screencapture", "-x", f"out/lcd-{turn[0]}.png"])
            if ok and pids():
                front(pids()[0])
                key_cmd("w")
                time.sleep(5)
                print("after Cmd+W alive:", pids())
except Exception:
    traceback.print_exc()
    ok = False
finally:
    if p.poll() is None:
        p.terminate()
        try:
            p.wait(15)
        except subprocess.TimeoutExpired:
            print("did not end on SIGTERM; sampling")
            subprocess.run(["sample", str(p.pid), "2", "-file", f"out/{mode}-sample.txt"])
            p.kill()
    subprocess.run(["pkill", "-f", "bin/CrossPad"])
    log.close()
    print("exit", p.returncode)
    print(open(f"out/{mode}.log").read()[-8000:])
    sys.exit(0 if ok else 1)
