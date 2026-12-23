#!/usr/bin/env python3
"""A view of a CrossPad (--follow) against a CrossPad that sends rubbish.

Records what a simulator that plays the CrossPad sends while REPS runs, then is
the CrossPad itself: some thousand messages, each a genuine one that was cut
off, had bytes changed or was given extreme values, inside the packed state of
REPS, the state sections (SysEx 1F 0C) and the card channel (1F 0E) too, and
the answers to the view's own questions likewise. The view has to stay alive, to
show the genuine state right after, and to write nothing outside its copy of the
card. The same seed every time;
what it finds needs a build with -DASAN=ON to be seen at once.

  python3 tests/test_twin_fuzz.py bin/CrossPad [messages] [seed]
"""
import json, os, random, socket, struct, subprocess, sys, tempfile, threading, time, zlib

BINARY = os.path.abspath(sys.argv[1])
MESSAGES = int(sys.argv[2]) if len(sys.argv) > 2 else 4000
SEED = int(sys.argv[3]) if len(sys.argv) > 3 else 20261222
PORT = 19894   # control ports; +2 the CrossPad's
HEAD = bytes([0xF0, 0x7D, 0x1F])
rnd = random.Random(SEED)


def command(port, cmd, **args):
    with socket.create_connection(("127.0.0.1", port), timeout=12) as s:
        s.sendall((json.dumps(dict(args, cmd=cmd)) + "\n").encode())
        return json.loads(s.makefile().readline())


def wait(what, seconds, name):
    end = time.time() + seconds
    while time.time() < end:
        try:
            r = what()
            if r:
                return r
        except (OSError, ValueError):
            pass
        time.sleep(0.05)
    raise SystemExit("timed out waiting for " + name)


def start(out, name, port, *args, **env):
    env = dict(os.environ, CROSSPAD_REMOTE_PORT=str(port), CROSSPAD_PROFILE_DIR=os.path.join(out, name),
               CROSSPAD_AUDIO="off", CROSSPAD_NO_MIDI="1", CROSSPAD_NO_SPLASH="1", SDL_VIDEODRIVER="dummy",
               SDL_RENDER_DRIVER="software", **env)
    os.makedirs(env["CROSSPAD_PROFILE_DIR"], exist_ok=True)
    p = subprocess.Popen([BINARY, *args], env=env, stdout=open(os.path.join(out, name + ".log"), "w"),
                         stderr=subprocess.STDOUT)
    wait(lambda: command(port, "ping"), 60, name + " to start")
    return p


def messages(sock):
    buf = b""
    while True:
        d = sock.recv(4096)
        if not d:
            return
        buf += d
        while b"\xf7" in buf:
            m, buf = buf.split(b"\xf7", 1)
            yield m + b"\xf7"


def record(out):
    """Genuine messages: {kind: [message, ...]} of the lockstep frames, the replies, and
    {section: [its bytes, ...]} of the state frames."""
    card = os.path.join(out, "card")
    os.makedirs(card)
    os.makedirs(os.path.join(out, "device"))
    with open(os.path.join(out, "device", "device_preferences.json"), "w") as f:
        json.dump({"sdcard_path": card}, f)
    p = start(out, "device", PORT, "--lcd", CROSSPAD_TWIN_LISTEN=str(PORT + 2))
    frames, replies, sections = {}, {}, {}
    try:
        with socket.create_connection(("127.0.0.1", PORT + 2)) as s:
            def read():
                text = b""
                for m in messages(s):
                    if m[3] == 0x09:
                        frames.setdefault(m[4], []).append(m)
                    elif m[3] == 0x0C:
                        sections.setdefault(m[4], []).append(unpack(m[11:-1]))
                    elif m[3] in (0x02, 0x03):
                        text += m[4:-1]
                        if m[3] == 0x03:
                            replies[text.split(b" ")[0].decode()] = text
                            text = b""
            threading.Thread(target=read, daemon=True).start()
            ask = lambda verb: s.sendall(HEAD + b"\x01" + verb + b"\xf7")
            keep = lambda: s.sendall(HEAD + b"\x04TWIN 1\xf7")
            tap = lambda x, y: (command(PORT, "click", x=x, y=y, space="lcd"), keep(), time.sleep(0.8))
            keep()
            command(PORT, "app_start", name="Reps")
            time.sleep(1)
            tap(280, 100)
            tap(160, 221)
            for _ in range(8):
                command(PORT, "pad_press", pad=0, vel=100)
                time.sleep(0.03)   # the simulated CrossPad looks at its pads once a millisecond
                command(PORT, "pad_release", pad=0)
                keep()
                time.sleep(0.75)
            command(PORT, "encoder_rotate", delta=1)
            # Rubbish for inputs: it has to take what is one, and be there after.
            for n in range(MESSAGES):
                kind = rnd.choice([0, 1, 1, 2, 3, 4, 5, 6, rnd.randrange(128)])
                s.sendall(HEAD + bytes([0x0D, kind]) + bytes(rnd.choice([0, 1, 2, rnd.randrange(128)]) if i == 0 else rnd.randrange(128)
                                                             for i in range(rnd.choice([5, 5, 5, 5, 5, 4, 0, 12]))) + b"\xf7")
                if n % 50 == 0:
                    keep()
                    time.sleep(0.02)
            time.sleep(0.7)                  # let go of, with nothing from the computer
            assert not [q for q in command(PORT, "stats")["pads"] if q["pressed"]], "a pad is still held"
            for verb in (b"TWIN_HELLO", b"TWIN_STATE", b"TWIN_SETTINGS 0"):
                ask(verb)
                time.sleep(0.4)
    finally:
        p.terminate()
        p.wait(timeout=20)
    assert {0, 2, 5, 8, 9} <= set(frames) and len(replies) == 3, (sorted(frames), sorted(replies))
    assert set(sections) == set(range(1, 10)), sorted(sections)
    return frames, replies, sections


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


CARD = {"/SONGS/a/song.json": b"{}", "/crosspad/kits/k/kit.json": b'{"name":"k","pads":[]}',
        "/crosspad/kits/k/s.wav": bytes(rnd.randrange(256) for _ in range(90000))}
TIME = 1750000000


def card_answers(message, body):
    """What a CrossPad with CARD says to a question of the card channel: [(message, payload), ...]."""
    if message == 1:                                             # List: a folder, its files
        folder, entries, n = body.decode(), b"", 0
        for path, data in CARD.items():
            if folder and not path.startswith(folder + "/"):
                continue
            at, name = path.rsplit("/", 1)
            entries += bytes([0, len(at)]) + at.encode()
            entries += b"\x01" + struct.pack("<II", len(data), TIME) + bytes([len(name)]) + name.encode()
            n += 1
        return [(0x11, entries), (0x13, struct.pack("<BIII", 0, n, 0, 0))]
    start, length = struct.unpack("<II", body[:8]) if message == 2 else (0, 1 << 30)
    data = CARD.get(body[8 if message == 2 else 0:].decode())
    if data is None:
        return [(0x13, struct.pack("<BIII", 1, 0, 0, 0))]
    part = data[start:start + length]
    done = (0x13, struct.pack("<BIII", 0, len(data), TIME, zlib.crc32(part)))
    if message == 3:
        return [done]
    return [(0x12, struct.pack("<I", start + i) + part[i:i + 206]) for i in range(0, len(part), 206)] + [done]


def spoil(b, limit=256):
    """b cut off, with changed bytes, or with an extreme number somewhere."""
    b = bytearray(b)
    if not b:
        return bytes(b)
    how = rnd.randrange(5)
    if how == 0:
        del b[rnd.randrange(len(b)):]
    elif how == 1:
        b += bytes(rnd.randrange(limit) for _ in range(rnd.randrange(1, 60)))
    elif how == 2:
        at = rnd.randrange(len(b))
        v = rnd.choice([b"\xff\xff\xff\xff", b"\xff\xff\xff\x7f", b"\x00\x00\x00\x80", b"\x00\x00\x80\x7f",
                        b"\x00\x00\xc0\x7f", b"\x00\x00\x00\x00", b"\x09\x00\x00\x00", b"\xff", b"\x10"])
        b[at:at + len(v)] = bytes(x % limit for x in v)
    else:
        for _ in range(rnd.randrange(1, 6)):
            b[rnd.randrange(len(b))] = rnd.randrange(limit)
    return bytes(b)


def spoil_text(t):
    """A reply with its numbers and names changed."""
    if rnd.random() < 0.3:
        return spoil(t, 128)
    words = t.split(b" ")
    for _ in range(rnd.randrange(1, 4)):
        i = rnd.randrange(1, len(words))
        key, eq, _ = words[i].partition(b"=")
        words[i] = key + eq + rnd.choice([
            b"", b"-1", b"99999999999999999999", b"r" + b".9" * 60, b"r1.0:2147483647:-2147483648,o9:nan:inf,::", b"%",
            b"%2", b"..%2F..%2Fetc", b"L9T999Q7P999", b"Reps", b"Settings", b"Power", b"x" * 900, b"%n%s%s%n"])
    return b" ".join(words)


def crafted(play):
    """States of REPS (src/RepsUi.cpp feed()) that are right but for one index, each with whether it
    is one: the first of each pair is good. @p play is a recorded run."""
    head = play[:5 + 21]                                    # name, kind, id, tick, time, scroll
    common = lambda scr, full: struct.pack("<BiiiifBBdB", scr, 0, 0, 0, 20000, 0.0, 0, full, -1.0, 0)
    results = lambda stars: head + common(5, 0) + struct.pack("<fiB4f3HI", .9, stars, 1, .9, .8, .7, .6, 9, 2, 1, 0)
    at = 5 + 21 + len(common(4, 1))
    game = bytearray(play[at:])
    lane = 9                                                # mode, four flags, the asked tempo
    lane += 1 + game[lane] * 16 + 5 * 4                     # tempo segments, five numbers
    lane += 4 + struct.unpack_from("<i", game, lane)[0] * 5 # the last reps
    now = struct.unpack_from("<d", play, 5 + 9)[0]

    def hit(n):                                             # just now, PERFECT, on lane n, in the ALL 16 view
        g = bytearray(game)
        struct.pack_into("<Bddi", g, lane, 1, 0.0, now, n)
        return head + common(4, 1) + bytes(g)
    return [(True, results(2)), (True, hit(0))] + [
        (False, make(n)) for make in (results, hit) for n in (4, 1000000, -5, -1000000, 0x7FFFFFFF, -0x80000000)]


def main():
    out = tempfile.mkdtemp(prefix="twin_fuzz_")
    frames, replies, sections = record(out)
    server = socket.create_server(("127.0.0.1", PORT + 2))
    view = start(out, "view", PORT + 1, "--follow", f"tcp:127.0.0.1:{PORT + 2}")
    try:
        server.settimeout(20)
        s, _ = server.accept()
        lock, honest = threading.Lock(), threading.Event()
        honest.set()

        def send(m):
            with lock:
                s.sendall(m)

        def answer():
            for m in messages(s):
                if m[3] == 0x0E:
                    for message, body in card_answers(m[4], unpack(m[7:-1])):
                        if not honest.is_set() and rnd.random() < 0.2:
                            body = spoil(body)[:210]
                        send(HEAD + bytes([0x0E, message]) + m[5:7] + pack(body) + b"\xf7")
                if m[3] != 0x01:
                    continue
                verb = m[4:-1].split(b" ")
                t = replies.get(verb[0].decode(), b"ERR")
                if verb[0] == b"TWIN_SETTINGS" and verb[1:] != [b"0"]:
                    t = b" ".join([verb[0], t.split(b" ")[1], verb[1], b""])
                if not honest.is_set():
                    t = spoil_text(t)
                body = bytes(c for c in t if c < 0x80)
                for i in range(0, max(len(body), 1), 200):
                    send(HEAD + bytes([3 if i + 200 >= len(body) else 2]) + body[i:i + 200] + b"\xf7")
        threading.Thread(target=answer, daemon=True).start()

        t0 = time.time()
        tick = lambda: 100000 + int((time.time() - t0) * 1000)
        t7 = lambda t: bytes(t >> sh & 0x7F for sh in (21, 14, 7, 0))
        frame = lambda kind, body: HEAD + bytes([0x09, kind]) + t7(tick()) + body + b"\xf7"
        clock = lambda: send(frame(5, b""))

        # REPS' feeds, put together from their pieces: b"Reps\0" and the state or the progress
        feeds, parts = [], b""
        for m in frames[9]:
            parts += unpack(m[10:-1])
            if m[9] == 0:
                feeds.append(parts)
                parts = b""
        states = [f for f in feeds if f.startswith(b"Reps\0S")]
        assert states and any(f.startswith(b"Reps\0P") for f in feeds), "no state of REPS recorded"

        def feed(data):
            pieces = [data[i:i + 240] for i in range(0, max(len(data), 1), 240)]
            for i, p in enumerate(pieces):
                send(frame(9, bytes([len(pieces) - 1 - i]) + pack(p)))

        seq = [0]

        def section(kind, data):
            """A state frame, numbered on from the last."""
            t = tick()
            send(HEAD + bytes([0x0C, kind, seq[0] >> 7 & 0x7F, seq[0] & 0x7F]) + t7(t) + pack(data) + b"\xf7")
            seq[0] = (seq[0] + 1) % (1 << 14)

        def genuine_sections(what):
            """Every section as it was recorded is taken, none counted as bad."""
            live = lambda: command(PORT + 1, "twin")["live"]
            before = live()
            for kind, all_ in sections.items():
                section(kind, all_[-1])
            wait(lambda: live()["frames"] >= before["frames"] + len(sections), 10, "the state sections after " + what)
            assert live()["bad"] == before["bad"], (before, live())

        def genuine(what):
            """The view takes a good state, whatever came before."""
            before = command(PORT + 1, "twin")["stats"]["feeds"]

            def shown():
                clock()
                feed(states[-1])
                return command(PORT + 1, "twin")["stats"]["feeds"] >= before + 3
            wait(shown, 30, "a genuine state after " + what)

        def genuine_card(what):
            """The card is taken whole. What the rubbish named is not on it: the card is told to be listed anew."""
            def here():
                send(HEAD + bytes([0x0E, 0x14, 0, 0]) + pack(b"\x03\0\0\0\0") + b"\xf7")
                time.sleep(0.3)
                c = command(PORT + 1, "twin").get("card", {})
                return c.get("listed") and c["files"] == len(CARD) and not c["missing"] and all(
                    open(c["folder"] + p, "rb").read() == data for p, data in CARD.items())
            wait(here, 40, "the card after " + what)

        genuine("the start")
        genuine_sections("the start")
        genuine_card("the start")
        picture = lambda: command(PORT + 1, "screenshot")["data"]
        play = [f for f in states if f[5 + 21] == 4 and f[5 + 21 + 1 + 16 + 4 + 2 + 8] == 0]
        assert play, "no run of REPS recorded"
        for good, state in crafted(play[-1]):
            if view.poll() is not None:
                break
            genuine("a crafted state")
            before = picture()
            feed(state)
            clock()
            time.sleep(0.15)                                 # drawn
            if view.poll() is None and good:
                assert picture() != before, "a good state was refused: does crafted() match feed()?"
        kinds = [k for k in frames if k != 5]
        for n in range(MESSAGES):
            if view.poll() is not None:
                break
            honest.clear()
            what = rnd.random()
            if what < 0.55:                                      # inside REPS' own bytes, the kind kept
                f = rnd.choice(feeds)
                keep = rnd.choice([5, 10, 10, 10])               # the name; or the id too
                feed(f[:keep] + spoil(f[keep:]))
            elif what < 0.65:                                    # pieces out of order
                send(frame(9, bytes([rnd.randrange(128)]) + pack(spoil(rnd.choice(feeds))[:240])))
            elif what < 0.80:                                    # a state section, its version kept
                kind = rnd.choice(list(sections))
                data = rnd.choice(sections[kind])
                keep = rnd.choice([0, 1, 1, 1])
                section(kind if rnd.random() < 0.9 else rnd.randrange(128), data[:keep] + spoil(data[keep:]))
                if rnd.random() < 0.1:
                    seq[0] = rnd.randrange(1 << 14)
            elif what < 0.95:                                    # any other frame
                kind = rnd.choice(kinds)
                m = rnd.choice(frames[kind])
                send(frame(kind, spoil(m[9:-1], 128)))
            elif what < 0.97:                                    # the card: a file that is not there, or anything
                names = [p.encode() for p in CARD] + [b"/SONGS/../../x", b"/SONGS/b/\xff", b"/etc/x", b"/SONGS", b"/crosspad/new.wav"]
                body = bytes([rnd.randrange(5)]) + struct.pack("<I", rnd.choice([0, 5, 90000, 0xFFFFFFFF])) + rnd.choice(names)
                send(HEAD + bytes([0x0E, rnd.choice([0x11, 0x12, 0x13, 0x14, 0x14, 0x14]), 0, rnd.randrange(128)]) +
                     pack(body if rnd.random() < 0.7 else spoil(body)) + b"\xf7")
            elif what < 0.975:                                   # an input's answer, or an input
                send(HEAD + bytes([0x0D, rnd.choice([0x11, 0x11, rnd.randrange(128)])]) +
                     bytes(rnd.randrange(128) for _ in range(rnd.choice([5, 5, 5, 0, 9]))) + b"\xf7")
            elif what < 0.99:                                    # a USB host's message, 8 bits a byte
                send(frame(4, pack(bytes([rnd.choice([0x90, 0x80, 0xA0, 0xB0, 0xC0, 0xE0, 0xF0])]) +
                                   bytes(rnd.randrange(256) for _ in range(rnd.randrange(12))))))
            else:                                                # not even a message
                send(bytes(rnd.randrange(256) for _ in range(rnd.randrange(3000))) + b"\xf7")
            if n % 8 == 0:
                clock()
                time.sleep(0.01)
            if n % 500 == 499:
                honest.set()
                genuine(f"{n + 1} messages")
                genuine_sections(f"{n + 1} messages")
        # Without REPS' state the safety net acts on what the CrossPad says of itself; a status
        # frame makes the view ask at once.
        checks = command(PORT + 1, "twin")["stats"]["checks"]
        end = time.time() + 14
        while time.time() < end and view.poll() is None:
            honest.clear()
            send(frame(8, rnd.choice(frames[8])[9:-1]))
            if rnd.random() < 0.3:
                send(frame(rnd.choice([0, 1, 2, 3, 6]), bytes(rnd.randrange(128) for _ in range(5))))
            clock()
            time.sleep(0.02)
        honest.set()
        if view.poll() is None:
            stats = command(PORT + 1, "twin")["stats"]
            assert stats["checks"] > checks + 20 and stats["same"] < stats["checks"], stats
            genuine("all of them")
            genuine_sections("all of them")
            genuine_card("all of them")
            copies = os.listdir(os.path.join(out, "view", "boards"))      # one for every card id it was told
            assert len(copies) < 12 and all(len(c) == 8 and int(c, 16) >= 0 for c in copies), copies
            for c in copies:
                inside = set(os.listdir(os.path.join(out, "view", "boards", c)))
                assert inside <= {"SONGS", "crosspad", "mirror-of-a-crosspad.txt"}, inside
            print("view:", json.dumps(command(PORT + 1, "twin")["stats"]))
    except (BrokenPipeError, ConnectionResetError):
        pass
    finally:
        time.sleep(0.5)
        died = view.poll()
        if died is None:
            view.terminate()
            view.wait(timeout=20)
    log = open(os.path.join(out, "view.log"), errors="replace").read()
    bad = died is not None or "AddressSanitizer" in log or "runtime error" in log or "=== CRASH" in log
    if bad:
        print(log[-6000:])
        raise SystemExit(f"the view died (exit {died}) or a sanitizer spoke; seed {SEED}, logs in {out}")
    print(f"ok: {MESSAGES} messages, seed {SEED}")


if __name__ == "__main__":
    main()
