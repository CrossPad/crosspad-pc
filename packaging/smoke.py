#!/usr/bin/env python3
"""Install a CrossPad package, start the installed program headless, take pictures.

    packaging/smoke.py PACKAGE OUTDIR

PACKAGE is the .zip, -Setup.exe, .dmg, .deb or .AppImage CI built; PACKAGE may
also be a directory `cmake --install --component app` filled. Fails when the
program does not answer on its control port, its screen is blank or (where there
is a Python 3) the runtime app sdk/examples/hello does not install and draw.
OUTDIR gets home.png, instructions.png, hello.png and log.txt. No sound, no
MIDI.
"""
import base64, contextlib, json, os, shutil, socket, struct, subprocess, sys
import tempfile, time, zipfile, zlib
from pathlib import Path

PORT = int(os.environ.get("CROSSPAD_REMOTE_PORT", "19877"))


def run(*cmd):
    print("+", *cmd, flush=True)
    subprocess.run([str(c) for c in cmd], check=True)


@contextlib.contextmanager
def installed(package: Path, tmp: Path):
    """Yields the installed program and the environment it needs."""
    name = package.name
    if package.is_dir():
        yield next(p for p in package.rglob("CrossPad*") if p.is_file() and p.stem == "CrossPad"), {}
    elif name.endswith(".zip"):
        zipfile.ZipFile(package).extractall(tmp / "zip")
        yield next((tmp / "zip").rglob("CrossPad.exe")), {}
    elif name.endswith(".exe"):
        app = tmp / "installed"
        run(package, "/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART", "/CURRENTUSER", f"/DIR={app}")
        link = Path(os.environ["APPDATA"], "Microsoft/Windows/Start Menu/Programs/CrossPad.lnk")
        assert link.exists(), f"no Start menu entry: {link}"
        yield app / "CrossPad.exe", {}
        run(app / "unins000.exe", "/VERYSILENT", "/SUPPRESSMSGBOXES")
        time.sleep(5)  # the uninstaller finishes in a copy of itself
        assert not (app / "CrossPad.exe").exists() and not link.exists(), "uninstall left the program"
    elif name.endswith(".dmg"):
        mount, app = tmp / "mount", tmp / "Applications" / "CrossPad.app"
        run("hdiutil", "attach", "-nobrowse", "-readonly", "-mountpoint", mount, package)
        try:
            assert (mount / "Applications").is_symlink(), "no Applications link in the DMG"
            run("ditto", mount / "CrossPad.app", app)
        finally:
            run("hdiutil", "detach", mount)
        run("codesign", "--verify", "--deep", "--strict", app)
        run("plutil", "-lint", app / "Contents/Info.plist")
        run("lipo", "-archs", app / "Contents/MacOS/CrossPad")
        yield app / "Contents/MacOS/CrossPad", {}
    elif name.endswith(".deb"):
        run("sudo", "apt-get", "install", "-y", package.resolve())
        yield Path("/usr/bin/CrossPad"), {}
        run("sudo", "apt-get", "remove", "-y", "crosspad")
    elif name.endswith(".AppImage"):
        app = tmp / name
        shutil.copy(package, app)
        app.chmod(0o755)
        yield app, {"APPIMAGE_EXTRACT_AND_RUN": "1"}  # no FUSE on a runner
    else:
        sys.exit(f"unknown package: {name}")


def request(cmd: dict) -> dict:
    with socket.create_connection(("127.0.0.1", PORT), timeout=30) as s:
        s.sendall((json.dumps(cmd) + "\n").encode())
        reply = s.makefile("rb").readline()
    return json.loads(reply)


def colours(png: bytes) -> int:
    """How many distinct pixel values an 8-bit RGB(A) PNG holds."""
    pos, idat, w, bpp = 8, b"", 0, 0
    while pos < len(png):
        n, kind = struct.unpack(">I4s", png[pos:pos + 8])
        data = png[pos + 8:pos + 8 + n]
        if kind == b"IHDR":
            w, _, _, mode = struct.unpack(">IIBB", data[:10])
            bpp = {2: 3, 6: 4}[mode]
        elif kind == b"IDAT":
            idat += data
        pos += n + 12
    raw, stride, seen = zlib.decompress(idat), w * bpp, set()
    prev = bytearray(stride)
    for at in range(0, len(raw), stride + 1):
        f, line = raw[at], bytearray(raw[at + 1:at + 1 + stride])
        for i in range(stride):
            a = line[i - bpp] if i >= bpp else 0
            b, c = prev[i], prev[i - bpp] if i >= bpp else 0
            if f == 1:
                line[i] = (line[i] + a) & 255
            elif f == 2:
                line[i] = (line[i] + b) & 255
            elif f == 3:
                line[i] = (line[i] + (a + b) // 2) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        seen.update(bytes(line[i:i + bpp]) for i in range(0, stride, bpp))
        prev = line
    return len(seen)


def shot(out: Path):
    reply = request({"cmd": "screenshot"})
    assert reply.get("ok"), reply
    png = base64.b64decode(reply["data"])
    out.write_bytes(png)
    n = colours(png)
    print(f"{out.name}: {reply['width']}x{reply['height']}, {n} colours")
    assert n > 16, f"{out.name} is blank"


HELLO = Path(__file__).resolve().parent.parent / "sdk" / "examples" / "hello"


def hello(out: Path):
    """The installed example app is up: its Python SDK came with the package."""
    assert request({"cmd": "app_start", "name": "Hello"}).get("ok")
    for _ in range(40):
        time.sleep(0.5)
        if request({"cmd": "ui_find", "text": "Press a pad"}).get("count"):
            break
    else:
        sys.exit(f"the Hello app drew nothing: {request({'cmd': 'runtime_apps'})}")
    shot(out / "hello.png")
    assert (out / "hello.png").read_bytes() != (out / "home.png").read_bytes()


def main():
    package, outdir = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
    outdir.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as t:
        tmp = Path(t)
        with installed(package, tmp) as (program, extra):
            env = dict(os.environ, **extra,
                       SDL_VIDEODRIVER="dummy", SDL_RENDER_DRIVER="software",
                       CROSSPAD_AUDIO="off", CROSSPAD_NO_MIDI="1", CROSSPAD_NO_SPLASH="1",
                       CROSSPAD_REMOTE_PORT=str(PORT), CROSSPAD_REMOTE_REQUIRED="1",
                       CROSSPAD_PROFILE_DIR=str(tmp / "profile"))
            env.pop("CROSSPAD_ASSETS", None)
            python = any(shutil.which(p) for p in ("python3", "python", "py"))
            if python:
                print("+", program, "--install-app", HELLO, flush=True)
                subprocess.run([str(program), "--install-app", str(HELLO)], cwd=tmp, env=env, check=True,
                               timeout=60)
            else:
                print("No Python 3 on this machine: the runtime app is not tried")
            log = outdir / "log.txt"
            with log.open("wb") as f:
                # cwd outside the checkout: the assets have to come from the package.
                proc = subprocess.Popen([str(program)], cwd=tmp, env=env, stdout=f, stderr=subprocess.STDOUT)
            try:
                for _ in range(120):
                    assert proc.poll() is None, f"the program ended with {proc.returncode}"
                    with contextlib.suppress(OSError, ValueError):
                        if request({"cmd": "ping"}).get("ok"):
                            break
                    time.sleep(0.5)
                else:
                    sys.exit("no answer on the control port")
                time.sleep(2)
                shot(outdir / "home.png")
                assert request({"cmd": "app_start", "name": "Instructions"}).get("ok")
                time.sleep(2)
                shot(outdir / "instructions.png")
                if python:
                    hello(outdir)
            finally:
                proc.kill()
                proc.wait()
                print(log.read_text(errors="replace")[-4000:])


if __name__ == "__main__":
    main()
