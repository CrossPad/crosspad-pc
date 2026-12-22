"""Temporary: start the simulator on a runner, drive it, keep the evidence."""
import base64, json, os, socket, subprocess, sys, time

mode = sys.argv[1]
extra = sys.argv[2:]
os.makedirs("out", exist_ok=True)
env = dict(os.environ, CROSSPAD_REMOTE_PORT="19902", CROSSPAD_PROFILE_DIR=os.path.abspath("out/prof-" + mode),
           CROSSPAD_NO_MIDI="1", CROSSPAD_AUDIO="off", CROSSPAD_NO_SPLASH="1", CROSSPAD_REMOTE_REQUIRED="1")
if mode == "dummy":
    env.update(SDL_VIDEODRIVER="dummy", SDL_RENDER_DRIVER="software")
log = open(f"out/{mode}.log", "w")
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
        if mode == "cocoa":
            subprocess.run(["screencapture", "-x", "out/cocoa-screen.png"])
            time.sleep(5)
            print("still answers", cmd({"cmd": "ping"}))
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
