# pi-icnd2153

A minimal driver for one specific setup:

- Raspberry Pi 3B+, Active-3 style adapter (e.g. Acme HAT-A3), `regular` pinout
- 128×128 panel with ICND2153AP column drivers and a shift-register row driver,
  1/32 scan, two HUB75 inputs (TOP and MIDDLE)

The panel's clock (GCLK, the OE pin) and the row switching come from the Pi's
hardware (PWM + DMA), so Linux interrupts cause no flicker. The program only uploads
the picture data.

## Prerequisite

The built-in audio must be switched off, because it would use the same PWM unit:
`dtparam=audio=off` in `/boot/firmware/config.txt`.

## Build

    make

## Usage

    sudo ./icnd2153hw -p 1 -t 10          # colour ramp test picture for 10 seconds
    sudo ./icnd2153hw -p 0 -c 255,0,0     # solid red

A picture, GIF or video (`sudo apt install -y ffmpeg`):

    ffmpeg -loglevel error -i pic.png -vf scale=128:128 -f rawvideo -pix_fmt rgb24 - | sudo ./icnd2153hw -s
    ffmpeg -loglevel error -re -stream_loop -1 -i anim.gif -vf scale=128:128 -f rawvideo -pix_fmt rgb24 - | sudo ./icnd2153hw -s

With `-s` the program reads raw 128×128 RGB frames from its standard input (49152
bytes per frame), so any program can be connected to it.

PICO-8:

    sudo apt install -y xvfb ffmpeg libsdl2-2.0-0
    ./pico8.sh
    ./pico8.sh -run "$PWD/test.p8"    # test picture: the 16 colours, edges, corners, motion
    ./pico8.sh -run "$PWD/text.p8"    # ghosting test: thin text in six colours, nothing moves
    ./pico8.sh -run "$PWD/demo.p8"    # demo: plasma, starfield, tunnel, terminal

Starting the demo at boot (see the top of `panel-demo.service`):

    sudo cp panel-demo.service /etc/systemd/system/
    sudo systemctl daemon-reload
    sudo systemctl enable --now panel-demo
    sudo systemctl stop panel-demo    # stop it before running anything by hand

A text terminal on the panel (25×16 characters with the default 5x8 font):

    sudo apt install -y xvfb ffmpeg xterm tmux xfonts-base
    ./tty.sh
    tmux attach -t panel        # in another terminal: what you type here shows on the panel

PICO-8 is controlled with a USB gamepad; the terminal is typed into from the
`tmux attach` window.

The full list of options is at the top of `icnd2153hw.c`. Why things are set the way
they are, and what did not work, is described in `LESSONS.md`.

## Known limits

The chip spreads the finest brightness steps over 128 scan passes, therefore:

- on still pictures, dim areas flicker slightly below brightness 30;
- on moving pictures every picture change restarts that cycle, which makes dim
  areas flicker. The `-q` option is for this: `-q 7` uses only the brightness levels
  that the chip shows identically in every pass. `pico8.sh` uses it by default
  (`QBITS=7`), leaving 128 levels per colour.

The chip's setup registers come from set 2 of the fork's catalog (`-g 2`, the
default), because on this panel it gives the least ghosting beside lit pixels. The
other sets can be tried with `-g`.

## Sources

The protocol comes from these projects:

- kingdo9/rpi-rgb-led-matrix_pwm_experiment (FM6353 profile), a fork of hzeller/rpi-rgb-led-matrix
- board707/DMD_STM32
- n0cturnality/ESP32-ICND2153-Panel

The PWM/DMA setup follows the method of rpi_ws281x and pigpio.

License: GPL v2, see `COPYING`.
