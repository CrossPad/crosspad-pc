#!/bin/sh
# Puts CrossPad into the desktop's application list (Linux): CrossPad.desktop
# pointing at this checkout's binary, and its icon, under
# ${XDG_DATA_HOME:-~/.local/share}. The window's class is CrossPad, so a running
# simulator is that entry in the dock.
#
#   scripts/install_desktop.sh [BINARY]     # default: bin/CrossPad
#   scripts/install_desktop.sh --remove
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
data=${XDG_DATA_HOME:-$HOME/.local/share}
desktop=$data/applications/CrossPad.desktop
icon=$data/icons/hicolor/256x256/apps/CrossPad.png

if [ "${1:-}" = "--remove" ]; then
    rm -f "$desktop" "$icon"
    exit 0
fi

bin=${1:-$root/bin/CrossPad}
[ -x "$bin" ] || { echo "no binary at $bin: build first" >&2; exit 1; }
bin=$(cd "$(dirname "$bin")" && pwd)/$(basename "$bin")

mkdir -p "$(dirname "$desktop")" "$(dirname "$icon")"
cp "$root/scripts/linux/CrossPad.png" "$icon"
# Exec= takes a quoted path: a checkout may sit in a folder with spaces.
# --auto (in the entry): the connected CrossPad, or the simulator without one.
sed -e "s|^Exec=CrossPad|Exec=\"$bin\"|" "$root/CrossPad.desktop" > "$desktop"
echo "installed $desktop"
