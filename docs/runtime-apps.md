# Runtime apps

Apps you put into a CrossPad that is running, and take out again: no compiler, no rebuild, no restart.
An app is a folder with a `manifest.json`. There are two kinds:

| | process app | native app |
|---|---|---|
| what it is | a program of its own, in any language; Python has an SDK | a library in CrossPad's process, C++ |
| draws | widgets, or pixels on a canvas | anything LVGL can, as a built-in app |
| when it crashes | CrossPad says so and plays on | CrossPad crashes |
| fits | any CrossPad | the CrossPad it was built for, and one with the same headers |
| systems | Linux, macOS, Windows | Linux, macOS |

**An app is a program with your rights: it can read and delete your files. Install what you trust.**

## An app in five minutes

Make a folder `hello` with two files (or take `sdk/examples/hello`). `manifest.json`:

```json
{ "id": "hello", "name": "Hello", "entry": "main.py" }
```

`main.py`:

```python
from crosspad_app import App, label

app = App()

@app.on_start
def start(w, h):
    app.ui(label("hi", "Press a pad"))

@app.on_pad
def pad(pad, velocity):              # 0 when it is let go
    app.note(pad, velocity)          # play it on the current kit
    if velocity:
        app.set("hi", text="Pad %d, velocity %d" % (pad + 1, velocity))

app.run()
```

```bash
CrossPad --install-app hello         # a folder, or a .zip of one
CrossPad --list-apps
CrossPad --remove-app hello
```

A CrossPad that is running picks it up within a second, the next time no app is in front: on the pad map it is
under *More*. On Windows an app that is open cannot be replaced or removed: close it first. A folder copied or linked into `<profile>/apps/` by hand does the same (`~/.crosspad/apps/`; the
folder's name is the id), so while you write an app, link it there: `ln -s "$PWD/hello" ~/.crosspad/apps/hello`.
Then every start of the app runs the files as they are.

`print()` goes to CrossPad's output as `[app hello] ...`. When the app fails, its screen shows the end of that,
the traceback included, and *Start again*. Python 3 has to be installed; `CROSSPAD_PYTHON` names another one. A
package the app needs goes into its folder: `pip install --target hello numpy`.

More examples in `sdk/examples`: `pad-visualiser` (a canvas, touch), `step-seq` (timers, encoder, LEDs).

## manifest.json

| key | |
|---|---|
| `id` | 1-32 of `a-z 0-9 - _`; the folder's name once installed |
| `name` | in the launcher, up to 32 bytes, no other app has it |
| `type` | `process` (default) or `native` |
| `entry` | the file that runs: `.py` with Python 3, anything else as a program; the library of a native app |
| `icon` | optional, a PNG of at most 256x256; `recolor_icon`: true for a black one the theme colours |
| `priority` | optional, 0; higher comes earlier in the launcher |
| `version` | optional, shown by `--list-apps` |

## The screen

`app.ui(...)` puts widgets on it: `label`, `button`, `slider`, `switch`, `list_`, `bar`. Buttons stand side by
side, the others take a row each, and what does not fit scrolls. `app.set(id, text=, value=, items=)` changes one;
a new `ui` replaces all and keeps the focus on the widget with the same id. They are drawn at the display's
resolution, however big.

The encoder walks through the widgets and turns the one that was pressed. Only when there is no button, slider,
switch or list to turn to do its turns and presses come to the app (`on_encoder`, `on_button`). The power button
always leaves the app. **Everything a finger can do has to work with the encoder or the pads too**: that comes by
itself for widgets, for a canvas it is up to you.

`app.canvas(picture, x, y)` draws a PIL image, or `(width, height, rgb565 bytes)`, under the widgets. Sizes are
those `on_start` gave: 320 wide on the device's panel, wider in a wide window, and stretched to the display. With
`App(sharp=True)` they are the display's own pixels. When the window changes size the app is started again.

## The messages

Any program can be an app: it reads its stdin and writes its stdout, one JSON object a line, `t` its type. A line
that is none is a line for the log, as is stderr. The app runs in its own folder.

CrossPad to the app:

| | |
|---|---|
| `{"t":"start","api":1,"w":320,"h":200,"pw":1280,"ph":600}` | the first one; the area in design pixels and in the display's |
| `{"t":"pad","pad":0,"velocity":100}` | pad 0-15 from the bottom left; velocity 0: let go |
| `{"t":"pressure","pad":0,"value":64}` | on a held pad |
| `{"t":"encoder","step":-1}`, `{"t":"button","pressed":true}` | the encoder, without widgets |
| `{"t":"widget","id":"vol","value":70}` | a slider's value, a list's index, a switch's 0 or 1, 1 for a button |
| `{"t":"touch","x":10,"y":20,"pressed":true}` | on the canvas, in design pixels |
| the end of stdin | the app was closed. Two seconds later it is killed |

The app to CrossPad:

| | |
|---|---|
| `{"t":"ui","widgets":[{"id":"vol","type":"slider","text":"Volume","min":0,"max":100,"value":70}]}` | types `label`, `button`, `slider`, `switch`, `list` (with `items`), `bar`; at most 64 |
| `{"t":"set","id":"vol","value":50}` | also `text`, `items` |
| `{"t":"canvas","x":0,"y":0,"w":2,"h":1,"rgb565":"APgfAA=="}` | base64 of little-endian pixels; `cw`, `ch`: the size of the whole canvas the numbers mean, the start's `w` and `h` without them |
| `{"t":"leds","colors":["#ff0000",null]}` | up to 16; null: the pad's usual colour |
| `{"t":"note","pad":0,"velocity":100}` | plays a pad of the current kit or instrument; velocity 0 lets go. Notes still held when the app ends are let go |
| exit status 0 | closes the app |

Try one without CrossPad:
`echo '{"t":"start","api":1,"w":320,"h":200,"pw":320,"ph":200}' | PYTHONPATH=sdk/python python3 hello/main.py`

Limits: messages are handled every 5 ms, 64 at a time, and an app that sends faster waits; a line has at most
32 MB; an app that does not read its stdin loses messages after 64 kB. An app makes no sound of its own, it plays
CrossPad's instruments. It runs only while it is in front.

## Native apps

Written as a built-in app against crosspad-core, crosspad-gui and LVGL: `sdk/native/crosspad_plugin.h` has the
rules, `sdk/examples/hello-native` is the smallest one.

```bash
cmake -B build -DCrossPadPlugin_DIR=<CrossPad's build folder>/sdk
cmake --build build
CrossPad --install-app build/hello-native
```

Without the source tree, `cmake --install <build> --component sdk --prefix <somewhere>` puts the headers and the
CMake package there; pass `-DCMAKE_PREFIX_PATH=<somewhere>`.

The library holds a hash of the headers it was built with. A CrossPad with other ones does not load it and says so
(its output, and `runtime_apps` on the control port): build it again.

Not on Windows: there the program would have to export its functions to the library by hand, and the singletons
crosspad-core and crosspad-gui define in their headers (`AppRegistry::getInstance()`) would be second copies in it.
It takes one shared library with core, gui and LVGL that the program and the apps both link to, and those singletons
moved out of the headers.

## For tools

`--install-app` and `--remove-app` are the one way in, for a person and for a tool: they write into the profile,
which the system lets only its owner do. The control port (`CLAUDE.md`, Remote Control Server) has no verb for it,
since any user of the computer can reach it. It has `runtime_apps`: each app, why it is not usable (a name that is
taken, a library for another CrossPad) and its last 50 lines.
The code is `src/runtime/`; it stays in this repository because the device starts no processes and loads no
libraries.
