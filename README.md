# icnd2153hw

Minimális meghajtó egyetlen felálláshoz:

- Raspberry Pi 3B+, Active-3 típusú adapter (pl. Acme HAT-A3), `regular` lábkiosztás
- 128×128-as panel ICND2153AP oszlopmeghajtókkal és shift-regiszteres sormeghajtóval,
  1/32-es pásztázás, két HUB75 bemenet (TOP és MIDDLE)

A panel órajelét (GCLK, az OE láb) és a sorváltást a Pi hardvere adja ki (PWM + DMA),
ezért a Linux megszakításai nem okoznak villódzást. A program csak a képadatot tölti fel.

## Előfeltétel

A beépített hangnak kikapcsolva kell lennie, mert ugyanazt a PWM egységet használná:
`dtparam=audio=off` a `/boot/firmware/config.txt`-ben.

## Fordítás

    make

## Használat

    sudo ./icnd2153hw -p 1 -t 10          # színátmenetes tesztkép 10 másodpercig
    sudo ./icnd2153hw -p 0 -c 255,0,0     # teli piros

Kép, GIF vagy videó (`sudo apt install -y ffmpeg`):

    ffmpeg -loglevel error -i kep.png -vf scale=128:128 -f rawvideo -pix_fmt rgb24 - | sudo ./icnd2153hw -s
    ffmpeg -loglevel error -re -stream_loop -1 -i anim.gif -vf scale=128:128 -f rawvideo -pix_fmt rgb24 - | sudo ./icnd2153hw -s

A `-s` kapcsolóval a program nyers 128×128-as RGB képkockákat olvas a bemenetéről
(képkockánként 49152 bájt), így bármilyen program ráköthető.

PICO-8:

    sudo apt install -y xvfb ffmpeg libsdl2-2.0-0
    ./pico8.sh
    ./pico8.sh -run "$PWD/test.p8"    # tesztábra: a 16 szín, szélek, sarkok, mozgás
    ./pico8.sh -run "$PWD/demo.p8"    # látványdemó: plazma, csillagmező, alagút, terminál

A demó indítása bekapcsoláskor (a `panel-demo.service` fájl elején van a leírás):

    sudo cp panel-demo.service /etc/systemd/system/
    sudo systemctl daemon-reload
    sudo systemctl enable --now panel-demo
    sudo systemctl stop panel-demo    # kézi futtatás előtt le kell állítani

Szöveges terminál a panelen (25×16 karakter az alap 5x8-as betűvel):

    sudo apt install -y xvfb ffmpeg xterm tmux xfonts-base
    ./tty.sh
    tmux attach -t panel        # egy másik terminálban: amit itt gépelsz, a panelen látszik

USB-billentyűzet a PICO-8-hoz és a terminálhoz (a virtuális képernyőnek nincs saját
billentyűzete, ezt egy kis segédprogram pótolja):

    sudo apt install -y libx11-dev libxtst-dev x11-xkb-utils
    make xkeys
    KBLAYOUT=hu ./pico8.sh console     # a PICO-8 saját parancssora
    KBLAYOUT=hu ./tty.sh

A kapcsolók teljes listája az `icnd2153hw.c` elején található.

## Ismert korlát

A chip a fényerő legfinomabb lépcsőit 128 pásztázási menetre osztja szét, ezért:

- álló képnél 30-as fényerő alatt a halvány részek enyhén villognak;
- mozgó képnél minden képváltás újraindítja ezt a ciklust, ami a halvány felületeken
  villogást okoz. Erre való a `-q` kapcsoló: `-q 7` csak azokat a fényerőszinteket
  használja, amelyeket a chip minden menetben egyformán mutat. A `pico8.sh` alapból
  ezt használja (`QBITS=7`), cserébe színenként 128 szint marad.

A chip beállító regiszterei a fork katalógusának 2-es készletéből valók (`-g 2`, ez
az alap), mert ezen a panelen ezzel a legkisebb a világító pixelek melletti szellemkép.
A többi készlet a `-g` kapcsolóval próbálható ki.

## Források

A protokoll a következő projektekből származik:

- kingdo9/rpi-rgb-led-matrix_pwm_experiment (FM6353 profil), a hzeller/rpi-rgb-led-matrix forkja
- board707/DMD_STM32
- n0cturnality/ESP32-ICND2153-Panel

A PWM/DMA beállítás az rpi_ws281x és a pigpio módszerét követi.

Licenc: GPL v2, lásd `COPYING`.
