#!/bin/sh
# Show a text terminal on the panel.
#
# An xterm with a tiny bitmap font runs in a 128x128 virtual X screen (Xvfb) and
# shows a tmux session; ffmpeg grabs that screen and pipes it into icnd2153hw.
# The virtual screen has no keyboard, so type from another terminal:
#
#     tmux attach -t panel
#
# Everything you do there appears on the panel.
#
# Needs:  sudo apt install -y xvfb ffmpeg xterm tmux xfonts-base
#
# Usage:  ./tty.sh
#
# Settings (environment variables):
#   FONT        X bitmap font: 4x6 (32x21 characters), 5x7 (25x18),
#               5x8 (25x16, default) or 6x10 (21x12)
#   SESSION     tmux session name           (default: panel)
#   BRIGHTNESS  panel brightness 1..100     (default: 50)
#   FPS         screen grabs per second     (default: 30)
#   XDISPLAY    X display number to use     (default: :8)
#   DRIVER_OPTS further icnd2153hw options
#   KBD         keyboard input device to pass on to the virtual screen (default:
#               the first /dev/input/by-id/*-event-kbd). Needs the xkeys helper:
#               sudo apt install -y libx11-dev libxtst-dev && make xkeys
#   KBLAYOUT    keyboard layout for the virtual screen, e.g. hu (default: us;
#               needs setxkbmap from the x11-xkb-utils package)

DIR=$(cd "$(dirname "$0")" && pwd)
FONT=${FONT:-5x8}
SESSION=${SESSION:-panel}
BRIGHTNESS=${BRIGHTNESS:-50}
FPS=${FPS:-30}
XDISPLAY=${XDISPLAY:-:8}

# Characters that fit into 128x128 pixels with the chosen font.
case "$FONT" in
  4x6)  GEOMETRY=32x21 ;;
  5x7)  GEOMETRY=25x18 ;;
  5x8)  GEOMETRY=25x16 ;;
  6x10) GEOMETRY=21x12 ;;
  *) echo "unknown FONT '$FONT' (use 4x6, 5x7, 5x8 or 6x10)" >&2; exit 1 ;;
esac

if [ ! -x "$DIR/icnd2153hw" ]; then
  echo "icnd2153hw is not built yet: run make in $DIR" >&2
  exit 1
fi
for tool in Xvfb ffmpeg xterm tmux; do
  if ! command -v "$tool" >/dev/null 2>&1; then
    echo "$tool is missing: sudo apt install -y xvfb ffmpeg xterm tmux xfonts-base" >&2
    exit 1
  fi
done

Xvfb "$XDISPLAY" -screen 0 128x128x24 >/dev/null 2>&1 &
XVFB_PID=$!
XTERM_PID=
trap 'kill $XKEYS_PID $XTERM_PID $XVFB_PID 2>/dev/null' EXIT
trap 'exit 0' INT TERM
sleep 1

# No borders or scrollbar, so the text starts in the top-left pixel. The tmux
# window keeps the panel's size even when a larger terminal attaches, and the
# status line is off to save a row.
# Bold text uses the same font: with boldMode off xterm does not fake bold by
# drawing every letter twice one pixel apart, which smears such a small font.
DISPLAY=$XDISPLAY xterm -fn "$FONT" -fb "$FONT" -xrm 'XTerm*boldMode: false' \
  -geometry "$GEOMETRY+0+0" -b 0 -bw 0 +sb -bg black -fg white \
  -e tmux new-session -A -s "$SESSION" \; set-option -g window-size smallest \
  \; set-option -g status off >/tmp/tty-panel.log 2>&1 &
XTERM_PID=$!
sleep 2
if ! kill -0 "$XTERM_PID" 2>/dev/null; then
  echo "xterm did not start, see /tmp/tty-panel.log:" >&2
  cat /tmp/tty-panel.log >&2
  exit 1
fi

# Pass a real keyboard on to the virtual screen, if the helper is built.
XKEYS_PID=
KBD=${KBD:-$(ls /dev/input/by-id/*-event-kbd 2>/dev/null | head -n 1)}
if [ -x "$DIR/xkeys" ] && [ -n "$KBD" ]; then
  [ -n "$KBLAYOUT" ] && DISPLAY=$XDISPLAY setxkbmap "$KBLAYOUT" 2>/dev/null
  DISPLAY=$XDISPLAY "$DIR/xkeys" "$KBD" &
  XKEYS_PID=$!
  echo "keyboard: $KBD"
fi

echo "Terminal on the panel is running. In another terminal: tmux attach -t $SESSION"

ffmpeg -loglevel error -f x11grab -draw_mouse 0 -framerate "$FPS" \
  -video_size 128x128 -i "$XDISPLAY" -f rawvideo -pix_fmt rgb24 - |
  sudo "$DIR/icnd2153hw" -s -b "$BRIGHTNESS" $DRIVER_OPTS
