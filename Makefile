icnd2153hw: icnd2153hw.c
	gcc -O3 -Wall -o $@ $< -lm

clean:
	rm -f icnd2153hw

.PHONY: clean
