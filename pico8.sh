#!/bin/sh
# Run PICO-8 on the panel.
#
# PICO-8 draws into a 128x128 virtual X screen (Xvfb), ffmpeg grabs that screen and
# pipes the frames into icnd2153hw.
#
# Needs:  sudo apt install -y xvfb ffmpeg libsdl2-2.0-0
#         the Raspberry Pi build of PICO-8 unpacked in ~/pico-8
#
# Usage:  ./pico8.sh                 start in splore (cartridge browser)
#         ./pico8.sh console         start at PICO-8's own command prompt
#         ./pico8.sh -run game.p8    start a cartridge
#         ./pico8.sh -run "$PWD/test.p8"   the colour and geometry test
#
# Settings (environment variables):
#   PICO8_DIR   where PICO-8 is unpacked   (default: ~/pico-8)
#   FPS         screen grabs per second    (default: 30)
#   STABLE      1 = experimental filter against grabs taken while PICO-8 is
#               redrawing: grab three times per PICO-8 frame (FPS defaults to 90)
#               and show a picture once two grabs in a row are identical
#               (default: 0)
#   BRIGHTNESS  panel brightness 1..100    (default: 50)
#   QBITS       grayscale bits to round away, the -q option of icnd2153hw
#               (default: 7, which keeps moving pictures free of flicker)
#   XDISPLAY    X display number to use    (default: :7)
#   DRIVER_OPTS further icnd2153hw options, e.g. DRIVER_OPTS="-d 6"
#   KBD         keyboard input device to pass on to the virtual screen (default:
#               the first /dev/input/by-id/*-event-kbd). Needs the xkeys helper:
#               sudo apt install -y libx11-dev libxtst-dev && make xkeys
#   KBLAYOUT    keyboard layout for the virtual screen, e.g. hu (default: us;
#               needs setxkbmap from the x11-xkb-utils package)
#
# Control is by USB gamepad, or by keyboard once the xkeys helper is built.
# Sound needs a USB audio device; without one PICO-8 runs silent.

DIR=$(cd "$(dirname "$0")" && pwd)
PICO8_DIR=${PICO8_DIR:-$HOME/pico-8}
STABLE=${STABLE:-0}
if [ "$STABLE" = 1 ]; then
  FPS=${FPS:-90}
  FILTER_OPT=-e
  # Pass every grab on exactly once; otherwise ffmpeg converts to a constant
  # frame rate and floods the pipe with duplicates.
  FFMPEG_OPT="-fps_mode passthrough"
else
  FPS=${FPS:-30}
  FILTER_OPT=
  FFMPEG_OPT=
fi
BRIGHTNESS=${BRIGHTNESS:-50}
QBITS=${QBITS:-7}
XDISPLAY=${XDISPLAY:-:7}

# The 64-bit build on a 64-bit system, otherwise the dynamically linked 32-bit one.
if [ "$(getconf LONG_BIT)" = 64 ]; then BIN=pico8_64; else BIN=pico8_dyn; fi

if [ ! -x "$PICO8_DIR/$BIN" ]; then
  echo "PICO-8 not found: $PICO8_DIR/$BIN (set PICO8_DIR or unpack it to ~/pico-8)" >&2
  exit 1
fi
if [ ! -x "$DIR/icnd2153hw" ]; then
  echo "icnd2153hw is not built yet: run make in $DIR" >&2
  exit 1
fi
for tool in Xvfb ffmpeg; do
  if ! command -v "$tool" >/dev/null 2>&1; then
    echo "$tool is missing: sudo apt install -y xvfb ffmpeg libsdl2-2.0-0" >&2
    exit 1
  fi
done

if [ $# -eq 0 ]; then
  set -- -splore
elif [ "$1" = console ]; then
  shift                                   # no -splore: PICO-8 boots to its prompt
fi

Xvfb "$XDISPLAY" -screen 0 128x128x24 >/dev/null 2>&1 &
XVFB_PID=$!
PICO_PID=
trap 'kill $XKEYS_PID $PICO_PID $XVFB_PID 2>/dev/null' EXIT
trap 'exit 0' INT TERM
sleep 1

DISPLAY=$XDISPLAY SDL_AUDIODRIVER=${SDL_AUDIODRIVER:-dummy} \
  "$PICO8_DIR/$BIN" -windowed 1 -width 128 -height 128 -draw_rect 0,0,128,128 \
  -software_blit 1 "$@" >/tmp/pico8.log 2>&1 &
PICO_PID=$!
sleep 2
if ! kill -0 "$PICO_PID" 2>/dev/null; then
  echo "PICO-8 did not start, see /tmp/pico8.log:" >&2
  cat /tmp/pico8.log >&2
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

ffmpeg -loglevel error -f x11grab -draw_mouse 0 -framerate "$FPS" \
  -video_size 128x128 -i "$XDISPLAY" $FFMPEG_OPT \
  -f rawvideo -pix_fmt rgb24 - |
  sudo "$DIR/icnd2153hw" -s $FILTER_OPT -b "$BRIGHTNESS" -q "$QBITS" $DRIVER_OPTS
