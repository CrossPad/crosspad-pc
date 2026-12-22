"""Says which pad was pressed, and plays it."""
from crosspad_app import App, button, label

app = App()


@app.on_start
def start(w, h):
    app.ui(label("hi", "Hello! Press a pad."), button("bye", "Bye"))


@app.on_pad
def pad(pad, velocity):
    app.note(pad, velocity)
    app.leds(["#00a0ff" if velocity and i == pad else "#101010" for i in range(16)])
    if velocity:
        app.set("hi", text="Pad %d, velocity %d" % (pad + 1, velocity))


@app.on_widget
def widget(id, value):
    app.quit()


app.run()
