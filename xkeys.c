// xkeys.c - pass a real keyboard on to an X display that has no input devices.
//
// Xvfb, the virtual screen used by pico8.sh and tty.sh, has no keyboard. This helper
// reads key presses from a Linux input device and replays them on the X display
// named by $DISPLAY through the XTEST extension.
//
// Build:  sudo apt install -y libx11-dev libxtst-dev && make xkeys
// Run:    DISPLAY=:7 ./xkeys /dev/input/by-id/usb-...-event-kbd
//
// While it runs it holds the keyboard exclusively, so the keys do not also end up
// on the Pi's own text console.
//
// Not hardware-tested by its author.

#include <X11/Xlib.h>
#include <X11/extensions/XTest.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <unistd.h>

int main(int argc, char **argv) {
  if (argc != 2) {
    fprintf(stderr, "usage: DISPLAY=:N %s /dev/input/by-id/...-event-kbd\n", argv[0]);
    return 1;
  }
  Display *dpy = XOpenDisplay(NULL);
  if (!dpy) { fprintf(stderr, "xkeys: cannot open X display\n"); return 1; }
  int fd = open(argv[1], O_RDONLY);
  if (fd < 0) { perror(argv[1]); return 1; }
  if (ioctl(fd, EVIOCGRAB, 1) < 0) perror("xkeys: could not grab the keyboard");

  struct input_event ev;
  while (read(fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
    // value 1 = press, 0 = release; 2 is the kernel's auto-repeat, which the X
    // server produces by itself. X key codes are the kernel's codes plus 8.
    if (ev.type != EV_KEY || ev.value == 2 || ev.code > 247) continue;
    XTestFakeKeyEvent(dpy, ev.code + 8, ev.value == 1, CurrentTime);
    XFlush(dpy);
  }
  return 0;
}
