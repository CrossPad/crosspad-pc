"""Temporary: start the simulator on a runner, drive it, keep the evidence."""
import base64, json, os, socket, subprocess, sys, time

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


ok = False
try:
    for _ in range(80):
        if p.poll() is not None:
            break
        try:
            cmd({"cmd": "ping"})
            ok = True
            break
        except OSError:
            time.sleep(0.5)
    if ok:
        time.sleep(3)
        for name in ("app_list", "stats"):
            print(name, json.dumps(cmd({"cmd": name}))[:1500])
        shot = cmd({"cmd": "screenshot"})
        open(f"out/{mode}-port.png", "wb").write(base64.b64decode(shot["data"]))
        if mode == "lcd":   # F11 restarts the simulator with --fullscreen
            cmd({"cmd": "key", "keycode": 0x40000044})
            p.wait(30)
            time.sleep(6)
            print("restarted, answers", cmd({"cmd": "ping"}))
            subprocess.run(["pgrep", "-fl", "bin/CrossPad"])
            subprocess.run(["screencapture", "-x", "out/lcd-fullscreen.png"])
            subprocess.run(["pkill", "-f", "bin/CrossPad"])
        if mode == "cocoa":
            subprocess.run(["screencapture", "-x", "out/cocoa-screen.png"])
            outs, ins = cmd({"cmd": "audio_out_list"}), cmd({"cmd": "audio_in_list"})
            print("outs", outs, "\nins", ins)
            for slot_cmd, lst in (("audio_out_set", outs), ("audio_in_set", ins)):
                for i, n in enumerate(lst.get("devices", [])):
                    if "BlackHole" in n:
                        print(cmd({"cmd": slot_cmd, "slot": 0, "index": i}))
            print(cmd({"cmd": "app_start", "name": "Piano"}))
            time.sleep(2)
            midi_out.send_message([0x90, 36, 110])
            time.sleep(0.5)
            print("pad after MIDI NoteOn:", cmd({"cmd": "stats"})["pads"][0])
            print("level", cmd({"cmd": "audio_level"}), cmd({"cmd": "audio_level", "stream": 1}))
            midi_out.send_message([0x80, 36, 0])
            while midi_in.get_message():
                pass
            cmd({"cmd": "pad_press", "pad": 1})
            time.sleep(0.2)
            cmd({"cmd": "pad_release", "pad": 1})
            time.sleep(0.5)
            got = []
            while (m := midi_in.get_message()):
                got.append(m[0])
            print("MIDI out from a pad:", got[:6])
            time.sleep(3)
            print("still answers", cmd({"cmd": "ping"}))
            r = subprocess.run(["osascript", "-e", 'tell application "System Events" to keystroke "q" using command down'],
                               capture_output=True, text=True, timeout=60)
            print("Cmd+Q sent", r.returncode, r.stderr)
            try:
                p.wait(15)
                print("Cmd+Q ended it")
            except subprocess.TimeoutExpired:
                print("Cmd+Q did NOT end it")
finally:
    if p.poll() is None:
        p.terminate()
        try:
            p.wait(15)
        except subprocess.TimeoutExpired:
            print("did not end on SIGTERM; sampling")
            subprocess.run(["sample", str(p.pid), "2", "-file", f"out/{mode}-sample.txt"])
            p.kill()
    log.close()
    print("exit", p.returncode)
    print(open(f"out/{mode}.log").read()[-8000:])
    sys.exit(0 if ok else 1)
