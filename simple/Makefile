all: icnd2153 icnd2153hw

icnd2153: icnd2153.c
	gcc -O3 -Wall -o $@ $< -lpthread -lm

icnd2153hw: icnd2153hw.c
	gcc -O3 -Wall -o $@ $< -lm

clean:
	rm -f icnd2153 icnd2153hw

.PHONY: all clean
