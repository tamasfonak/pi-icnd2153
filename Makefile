icnd2153hw: icnd2153hw.c
	gcc -O3 -Wall -o $@ $< -lm

# Keyboard helper for pico8.sh / tty.sh; needs libx11-dev and libxtst-dev.
xkeys: xkeys.c
	gcc -O2 -Wall -o $@ $< -lX11 -lXtst

clean:
	rm -f icnd2153hw xkeys

.PHONY: clean
