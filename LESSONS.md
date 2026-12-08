# Lessons learned

What we learned while getting a 128×128 ICND2153 panel to run cleanly from a
Raspberry Pi 3B+. The findings are based on what was seen on the real panel; where
something is only an assumption, it is marked as such.

## The setup

- Panel: `P1.875(1515)128X128-32S-F1.0`, two HUB75 inputs, each a 128×64 half with
  1/32 scan.
- Column driver: ICND2153AP (S-PWM with its own picture memory; a member of the
  FM6353 / ICN2053 family). Row driver: MV5566P, shift-register type.
- Raspberry Pi 3B+, 64-bit Raspberry Pi OS (Bookworm), Acme Systems HAT-A3
  (Active-3) adapter with the `regular` pinout. TOP = chain 0, MIDDLE = chain 1.
- Power: Mean Well 5 V / 4 A, shared by the Pi and the panel, short ribbon cables.
- The mounting corresponds to the fork's `Remap:128,128|64,0w|0,0w` mapping: the
  visible point (vx, vy) is on chain `vx >= 64 ? 0 : 1`, panel row `vx & 63`,
  column `127 - vy`. The visible horizontal direction is therefore the direction of
  the panel's scan rows.

## How the chip is spoken to

- The grayscale clock (GCLK) goes to the OE pin. Each row needs 138 pulses: 128 for
  the PWM and 10 for the row change.
- Brightness is 14 bits in 16-bit words, most significant bit first. **The top two
  bits must be 0.**
- Commands are selected by the number of CLK pulses during which LAT is high:
  1 = data latch, 2/4/6/8/10 = registers 1–5, 3 = VSYNC (picture change),
  12 = enable outputs, 14 = pre-activate.
- Upload order: scan row → channel 0..15 → chip 0..7.
- The chip spreads the low 7 bits of the brightness over 128 scan passes; VSYNC
  restarts that cycle.

## The faults and their causes

| Symptom | Cause | Fix |
|---|---|---|
| Stray dots above about 78 % brightness | The fork left-aligned the brightness value, so data ended up in the forbidden top two bits | Value right-aligned, top two bits always 0 |
| Flicker, flashing stripes (worst at low brightness) | The GCLK generated in software was stalled by Linux interrupts (about 2500 stalls per second even on an isolated core: USB controller about 2300, timer 250). The row that is lit at that moment stays on longer | GCLK and the row change come from the Pi's hardware (PWM + DMA), without the CPU |
| Ghosting beside lit pixels | The fork's default register set (1) does not suit this panel | Set 2 from the fork's catalog (`-g 2`, the default) |
| Flicker of dim areas on moving pictures | Every picture change (VSYNC) restarts the chip's 128-pass cycle, so the low 7 bits are shown unevenly | `-q 7`: only the levels that every pass shows identically (128 levels per colour remain) |
| Faint trails beside thin text, only on pictures that keep changing and have a dark background | The first row after VSYNC, with the 78 pulses taken over from the fork, was shorter than the others | The first row is a full 138 pulses too (`-f 138`, the default). 110 and 128 were not good |
| Rare flash under PICO-8 | The screen grab sometimes catches a half-drawn picture | Not solved; does not occur on a still picture |
| Two missing pixels in one corner | Physically damaged LEDs | Not a software fault |

## The hardware clock

- GPIO18 (OE) is the Pi's PWM0 output in serializer mode: it shifts out 32-bit
  words, and the word `0xAAAAAAAA` is 16 pulses. The source is PLLD (500 MHz); a
  divider of 32 gives a 7.81 MHz GCLK.
- The PWM unit is fed by DMA channel 10 from a circular chain of control blocks.
  The same chain writes the GPIO registers for the row-shift pulse (pin A, and A
  together with C on the wrap to row 0), so the row change is exactly timed as well.
- For VSYNC the chain has a second copy in which LAT is high for three CLK pulses
  during the wrap gap. After an upload the program routes the scan through this
  copy once; the copy's first block restores the normal chain by itself, so it is
  certain to run only once.
- The DMA memory has to be requested from the VideoCore (`/dev/vcio`) and mapped
  uncached. The first version stopped with a "Bus error" until the pointers were
  made `volatile`.
- The PWM unit's FIFO delays the clock relative to the GPIO writes; the `-L` option
  compensates for this. Up to brightness 60 all values 0..7 gave an equally good
  picture; the default is 3. Not checked separately at brightness 100.
- Result: 26.6 µs per row, 852 µs for a full scan (1174 passes per second).
- The built-in audio must be switched off (`dtparam=audio=off`), because it would
  use the same PWM unit.

## What did not help

- Isolating a CPU core and steering interrupts away with boot parameters
  (`isolcpus`, `nohz_full`, `rcu_nocbs`, `irqaffinity`, `idle=poll`): the Pi's
  kernel still hands the USB interrupts to every core. With the hardware clock
  these are not needed and can be removed from `cmdline.txt`.
- Changing the USB controller driver (`dtoverlay=dwc2`): the number of stalls did
  not drop noticeably. This can be removed too.
- Limiting the refresh rate and repeating rows in the fork: the picture became
  slower, the flicker stayed.
- Power supply, cabling: not the fault.
- A "colour correction" for PICO-8's background: built on a wrong assumption, the
  panel showed the colour correctly. Reverted.
- Grabbing the screen more often (90 frames/s) with a "show only a picture seen
  twice" filter against the flashes: as a default it broke the picture (ffmpeg
  flooded the pipe with duplicates), so it was removed from the script. The
  driver's `-e` option is still there.
- A keyboard forwarding helper (`xkeys`): while typing, dots flashed and the
  picture shifted by a few pixels. The cause was not found; the program was removed
  from the repository (it is still in the git history).
- Fewer uploads per picture (`-u 1`) and less frequent updates (`FPS=5`): no change
  to the trails.

## Settings that worked

| For | Value |
|---|---|
| Register set | 2 (1 and 5 were good as well) |
| First row after VSYNC | 138 pulses |
| Moving pictures (PICO-8) | `-q 7` |
| Brightness | Perfect on still pictures above 30; 50 is the default. At higher brightness the remaining trails are more visible |
| Terminal font | 5x8 (25×16 characters) with bold drawing switched off, otherwise it smears |

## Still open

- On pictures that keep changing and have a dark background, a little trailing
  remains beside thin text, and a faint line of dots sometimes shows at the border
  between the two panel halves. Neither appears on a still picture. Assumption:
  during the gap around VSYNC a row is lit for a short time with the wrong data.
- Below brightness 30, dim areas flicker slightly even on still pictures. This
  follows from how the chip works; the ESP32 driver uses the lower LED current
  range in that case, which was not tried here.
- The rare flash under PICO-8 (see above).
- A keyboard for the programs running on the panel, sound, a real PICO-8 terminal.

## Way of working

The driver was written by someone without access to the hardware: every version
was based on what was seen on the panel (text descriptions, photos, videos). What
follows from that:

- Change one thing at a time, and as an option, not as a default. Only what has
  already been seen to work on the panel should become a default.
- The driver's own test patterns (`-p 0..4`) and the small test cartridges
  (`test.p8`, `text.p8`) quickly separate whether a fault is in the driver, in the
  picture source or in the picture content.
- Slow-motion video and photos help a lot, but the camera distorts colours and
  faint ghosting; what the naked eye sees is what counts.

## Sources

- kingdo9/rpi-rgb-led-matrix_pwm_experiment (FM6353 profile, register catalog), a
  fork of hzeller/rpi-rgb-led-matrix
- board707/DMD_STM32
- n0cturnality/ESP32-ICND2153-Panel
- rpi_ws281x and pigpio (the PWM + DMA method)
