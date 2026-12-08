// icnd2153.c - minimal test driver for ONE setup only:
//   Raspberry Pi 3B+  ->  Active-3 style adapter, "regular" pinout
//   128x128 panel, ICND2153AP column drivers, shift-register row driver,
//   1/32 scan, two HUB75 inputs (TOP = chain 0, MIDDLE = chain 1).
//
// Where the protocol comes from (nothing here is invented):
//   - kingdo9/rpi-rgb-led-matrix_pwm_experiment, FM6353 profile with
//     --led-spwm-row-addr-type=1: row cadence (138 GCLK + 74 blank clocks, A pulse on
//     blank clocks 36..37, C added on the wrap to row 0), init sequence, register
//     values, first GCLK burst of 78 after VSYNC, upload order. This is what already
//     draws a correct picture on this panel.
//   - board707/DMD_STM32 (FM6353 class) and n0cturnality/ESP32-ICND2153-Panel:
//     14-bit grayscale with the two top bits of each 16-bit word left 0, the LAT
//     command lengths, registers written once, an update being two upload passes that
//     each END with VSYNC, and "GCLK must not have gaps".
//
// What is different from the big library:
//   - the scan never stops: no sleeps, no frame limiter, same cadence during upload;
//   - the picture is uploaded only when it changes (the chip keeps it in its memory).
//
// Build:  make            (or: gcc -O3 -Wall -o icnd2153 icnd2153.c -lpthread -lm)
// Run:    sudo ./icnd2153 -p 0 -c 255,0,0 -t 20
//
// Options:
//   -p N      pattern: 0 solid colour, 1 colour ramps, 2 moving bar (tests updates)
//   -c R,G,B  colour for pattern 0 (default 255,0,0)
//   -b N      brightness 1..100 (default 50)
//   -q N      zero the lowest N of the 14 grayscale bits (default 0; try 4 or 7)
//   -d N      extra GPIO writes per clock edge, i.e. slowdown (default 3)
//   -f N      GCLK pulses in the first burst after VSYNC (default 78, as the fork)
//   -i        re-send the whole init sequence with VSYNC before every upload pass,
//             exactly like the big library (fallback if the picture does not appear)
//   -F N      frames per second for pattern 2 (default 30)
//   -C N      CPU core for the scan loop (default 3)
//   -r        real-time priority for the scan loop (also disables RT throttling)
//   -j        measure how often the scan loop gets stalled (printed at exit)
//   -t N      stop after N seconds (default: run until Ctrl-C)
//
// Not hardware-tested by its author: written from the sources above, to be tried
// on the panel.

#define _GNU_SOURCE
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define BIT(n) (1u << (n))

// "regular" GPIO mapping of rpi-rgb-led-matrix.
enum {
  OE = BIT(18), CLK = BIT(17), LAT = BIT(4),
  RA = BIT(22), RB = BIT(23), RC = BIT(24), RD = BIT(25), RE = BIT(15),
  ROWPINS = RA | RB | RC | RD | RE
};
// Per chain: R1 G1 B1 R2 G2 B2.
static const uint32_t RGB[2][6] = {
  {BIT(11), BIT(27), BIT(7), BIT(8), BIT(9), BIT(10)},
  {BIT(12), BIT(5), BIT(6), BIT(19), BIT(13), BIT(20)},
};
static uint32_t DATA;                       // all twelve RGB pins

enum {
  W = 128, H = 128,                         // visible picture
  CHIPS = 8,                                // 128 columns / 16 outputs per chip
  SCAN = 32,                                // scan rows per HUB75 input
  BURST = 138,                              // GCLK pulses per row
  ROW_CLKS = 212,                           // clocks per row period (138 + 74 blank)
  A_ON = 174, A_OFF = 176,                  // row-shift pulse inside the blank part
  UPLOAD_CLKS = SCAN * 16 * CHIPS * 16      // 65536 clocks per upload pass
};

// Register words and their LAT lengths (2,4,6,8,10), as in the fork / DMD_STM32.
static const uint16_t REG[5] = {0x0008, 0x1f70, 0x6707, 0x40f7, 0x0040};

static volatile uint32_t *gpio;
#define GPSET gpio[7]
#define GPCLR gpio[10]

static int dly = 3, first_burst = 78, reinit_each_pass = 0;
static int phase, row, wrapped;             // scan position
static volatile sig_atomic_t stop_flag;

// Small busy delay: writing 0 to the set register changes nothing but takes bus time.
static inline void pause_writes(int n) { for (int i = 0; i < n; i++) GPSET = 0; }

// One clock of the endless scan. `bits` are the RGB pins (and LAT) for this clock;
// 0 while nothing is being uploaded. Phases 0..137 also pulse OE (= GCLK); phases
// 138..211 are blank and carry the row-shift pulse.
static inline void slot(uint32_t bits) {
  uint32_t pulse = CLK;
  if (phase < BURST) {
    pulse |= OE;
  } else if (phase == BURST) {
    if (++row == SCAN) { row = 0; wrapped = 1; } else { wrapped = 0; }
  } else if (phase == A_ON) {
    GPSET = wrapped ? (RA | RC) : RA;
  } else if (phase == A_OFF) {
    GPCLR = RA | RC;
  }
  GPCLR = DATA & ~bits;
  GPSET = bits;
  GPSET = pulse;
  pause_writes(dly);
  GPCLR = pulse | LAT;
  pause_writes(dly);
  if (++phase == ROW_CLKS) phase = 0;
}

// Keep scanning until the row driver has just been reset to row 0.
static void sync_to_wrap(void) {
  while (!(phase == A_OFF && wrapped)) slot(0);
  GPCLR = RA | RC;
}

// The chip restarts at row 0 after VSYNC; the fork then gives a shortened first burst.
static void after_vsync(void) { phase = BURST - first_burst; row = 0; wrapped = 0; }

static inline void slow_clock(void) {
  GPSET = CLK; pause_writes(dly + 4);
  GPCLR = CLK; pause_writes(dly + 4);
}

// Command: LAT held high for n clocks, then one spacer clock (as the fork does).
static void lat_pulses(int n) {
  GPCLR = DATA | LAT | CLK | OE;
  GPSET = LAT;
  for (int i = 0; i < n; i++) slow_clock();
  GPCLR = LAT;
  slow_clock();
  GPCLR = ROWPINS;
}

// One 16-bit register word to every chip on every data line; LAT high for the last
// lat_n clocks selects which register is written.
static void send_reg(uint16_t word, int lat_n) {
  int remaining = CHIPS * 16;
  GPCLR = DATA | LAT | CLK;
  for (int chip = 0; chip < CHIPS; chip++) {
    for (int bit = 15; bit >= 0; bit--) {
      if (remaining == lat_n) GPSET = LAT;
      if (word & (1u << bit)) GPSET = DATA; else GPCLR = DATA;
      slow_clock();
      remaining--;
    }
  }
  GPCLR = LAT;
  GPCLR = DATA;
}

static void vsync(void) { lat_pulses(3); }

// Pre-activate, enable outputs, optional VSYNC, then the five registers.
static void init_seq(int with_vsync) {
  lat_pulses(14);
  lat_pulses(12);
  if (with_vsync) lat_pulses(3);
  for (int i = 0; i < 5; i++) {
    lat_pulses(14);
    send_reg(REG[i], 2 * (i + 1));
  }
}

// ---- picture -> upload stream ------------------------------------------------

static uint16_t lut[256];                   // 8-bit colour -> 14-bit grayscale
static uint8_t img[H][W][3];                // visible picture
static uint32_t *next_stream, *black_stream;
static atomic_int ready;                    // next_stream holds a new picture

// CIE1931 curve as in rpi-rgb-led-matrix, scaled to the chip's 14 bits.
static void make_lut(int brightness, int drop_bits) {
  for (int c = 0; c < 256; c++) {
    double v = c * brightness / 255.0;
    double l = (v <= 8) ? v / 902.3 : pow((v + 16) / 116.0, 3);
    long out = lround(l * 16383.0);
    if (out > 16383) out = 16383;
    lut[c] = (uint16_t)(out & ~((1L << drop_bits) - 1));
  }
}

// Turn a visible picture into the 65536 per-clock pin words of one upload pass.
// Mounting is the same as Remap:128,128|64,0w|0,0w in the big library.
// Order on the wire: scan row, then output channel 0..15, then chip 0..7,
// each value MSB first; LAT on the last bit of the last chip (data latch).
static void build_stream(uint32_t *s, uint8_t (*im)[W][3]) {
  static uint16_t v[2][64][128][3];         // [chain][panel row][column][rgb]
  for (int vy = 0; vy < H; vy++)
    for (int vx = 0; vx < W; vx++) {
      int chain = (vx >= 64) ? 0 : 1, y = vx & 63, x = 127 - vy;
      for (int c = 0; c < 3; c++) v[chain][y][x][c] = lut[im[vy][vx][c]];
    }
  int n = 0;
  for (int r = 0; r < SCAN; r++)
    for (int ch = 0; ch < 16; ch++)
      for (int chip = 0; chip < CHIPS; chip++) {
        int x = chip * 16 + ch;
        for (int bit = 15; bit >= 0; bit--) {
          uint32_t w = 0;
          for (int p = 0; p < 2; p++)
            for (int c = 0; c < 3; c++) {
              if ((v[p][r][x][c] >> bit) & 1) w |= RGB[p][c];
              if ((v[p][r + SCAN][x][c] >> bit) & 1) w |= RGB[p][3 + c];
            }
          if (chip == CHIPS - 1 && bit == 0) w |= LAT;
          s[n++] = w;
        }
      }
}

// Show a new picture: two upload passes woven into the running scan.
static void update(const uint32_t *s, int first_ever) {
  for (int pass = 0; pass < 2; pass++) {
    sync_to_wrap();
    if (reinit_each_pass || (first_ever && pass == 0)) {
      init_seq(1);
      after_vsync();
    } else {
      init_seq(0);
    }
    for (int i = 0; i < UPLOAD_CLKS; i++) slot(s[i]);
    if (!reinit_each_pass) {
      sync_to_wrap();
      vsync();
      after_vsync();
    }
  }
  if (reinit_each_pass) {
    sync_to_wrap();
    init_seq(1);
    after_vsync();
  }
}

// ---- test patterns -----------------------------------------------------------

static int pattern = 0, fps = 30, solid[3] = {255, 0, 0};

// Fill img with the selected pattern; t is the animation frame number.
static void draw(int t) {
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      uint8_t *px = img[y][x];
      if (pattern == 0) {
        px[0] = solid[0]; px[1] = solid[1]; px[2] = solid[2];
      } else if (pattern == 1) {            // four bands: red, green, blue, white ramps
        int band = y / 32, lvl = x * 2;
        px[0] = (band == 0 || band == 3) ? lvl : 0;
        px[1] = (band == 1 || band == 3) ? lvl : 0;
        px[2] = (band == 2 || band == 3) ? lvl : 0;
      } else {                              // grey background, bright bar moving right
        int bar = ((x - t * 2) & 127) < 8;
        px[0] = px[1] = px[2] = bar ? 255 : 40;
      }
    }
}

// Animation thread: prepares the next picture while the scan thread keeps running.
static void *animate(void *arg) {
  (void)arg;
  for (int t = 1; !stop_flag; t++) {
    while (atomic_load(&ready) && !stop_flag) usleep(500);
    draw(t);
    build_stream(next_stream, img);
    atomic_store(&ready, 1);
    usleep(1000000 / fps);
  }
  return NULL;
}

// ---- stall measurement (-j) ---------------------------------------------------

// Every row period should take the same time. Anything longer means the scan loop
// was held up (interrupt, scheduler), and the LEDs lit at that moment stayed on.
static uint64_t jit_rows, jit_over[5], jit_max_ns, jit_min_ns = ~0ull, jit_last_ns;
static const uint64_t JIT_LIMIT_NS[5] = {1000, 3000, 10000, 30000, 100000};

static inline uint64_t now_ns(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

// Called once per row period, in the blank part. Discards the first sample after a
// restart (last = 0) and compares each row time with the shortest one seen so far.
static inline void jitter_sample(void) {
  uint64_t t = now_ns();
  if (jit_last_ns) {
    uint64_t d = t - jit_last_ns;
    if (d < jit_min_ns) jit_min_ns = d;
    uint64_t extra = d - jit_min_ns;
    for (int i = 0; i < 5; i++) if (extra > JIT_LIMIT_NS[i]) jit_over[i]++;
    if (extra > jit_max_ns) jit_max_ns = extra;
    jit_rows++;
  }
  jit_last_ns = t;
}

static void jitter_report(double run_s) {
  if (!jit_rows || run_s <= 0) return;
  printf("stall report: %llu rows in %.1f s, normal row %.2f us\n",
         (unsigned long long)jit_rows, run_s, jit_min_ns / 1000.0);
  for (int i = 0; i < 5; i++)
    printf("  rows more than %3llu us late: %8llu  (%.1f per second)\n",
           (unsigned long long)(JIT_LIMIT_NS[i] / 1000),
           (unsigned long long)jit_over[i], jit_over[i] / run_s);
  printf("  longest stall: %.1f us\n", jit_max_ns / 1000.0);
}

// ---- setup -------------------------------------------------------------------

static void on_signal(int s) { (void)s; stop_flag = 1; }

static void gpio_output(int pin) {
  volatile uint32_t *fsel = &gpio[pin / 10];
  int shift = (pin % 10) * 3;
  *fsel = (*fsel & ~(7u << shift)) | (1u << shift);
}

static double now_s(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec + ts.tv_nsec * 1e-9;
}

int main(int argc, char **argv) {
  int brightness = 50, drop_bits = 0, core = 3, realtime = 0, seconds = 0, opt;
  int jitter = 0;
  while ((opt = getopt(argc, argv, "p:c:b:q:d:f:F:C:t:irj")) != -1) {
    switch (opt) {
      case 'p': pattern = atoi(optarg); break;
      case 'c': sscanf(optarg, "%d,%d,%d", &solid[0], &solid[1], &solid[2]); break;
      case 'b': brightness = atoi(optarg); break;
      case 'q': drop_bits = atoi(optarg); break;
      case 'd': dly = atoi(optarg); break;
      case 'f': first_burst = atoi(optarg); break;
      case 'F': fps = atoi(optarg); break;
      case 'C': core = atoi(optarg); break;
      case 't': seconds = atoi(optarg); break;
      case 'i': reinit_each_pass = 1; break;
      case 'r': realtime = 1; break;
      case 'j': jitter = 1; break;
      default:
        fprintf(stderr, "see the comment at the top of icnd2153.c for options\n");
        return 1;
    }
  }
  if (brightness < 1 || brightness > 100 || drop_bits < 0 || drop_bits > 13 ||
      dly < 0 || first_burst < 1 || first_burst > BURST || fps < 1 || pattern < 0 ||
      pattern > 2) {
    fprintf(stderr, "option out of range\n");
    return 1;
  }

  int fd = open("/dev/gpiomem", O_RDWR | O_SYNC);
  if (fd < 0) { perror("/dev/gpiomem"); return 1; }
  gpio = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (gpio == MAP_FAILED) { perror("mmap"); return 1; }

  static const int pins[] = {18, 17, 4, 22, 23, 24, 25, 15,
                             11, 27, 7, 8, 9, 10, 12, 5, 6, 19, 13, 20};
  for (int p = 0; p < 2; p++)
    for (int c = 0; c < 6; c++) DATA |= RGB[p][c];
  GPCLR = DATA | OE | CLK | LAT | ROWPINS;
  for (unsigned i = 0; i < sizeof(pins) / sizeof(pins[0]); i++) gpio_output(pins[i]);

  next_stream = malloc(UPLOAD_CLKS * sizeof(uint32_t));
  black_stream = malloc(UPLOAD_CLKS * sizeof(uint32_t));
  if (!next_stream || !black_stream) { perror("malloc"); return 1; }
  make_lut(brightness, drop_bits);
  memset(img, 0, sizeof(img));
  build_stream(black_stream, img);
  draw(0);
  build_stream(next_stream, img);
  atomic_store(&ready, 1);

  signal(SIGINT, on_signal);
  signal(SIGTERM, on_signal);
  signal(SIGALRM, on_signal);

  // The animation thread stays on the ordinary cores; the scan loop gets its own.
  pthread_t anim;
  int have_anim = 0;
  if (pattern == 2) {
    cpu_set_t others;
    CPU_ZERO(&others);
    for (int c = 0; c < 4; c++) if (c != core && c != 2) CPU_SET(c, &others);
    if (pthread_create(&anim, NULL, animate, NULL) == 0) {
      have_anim = 1;
      pthread_setaffinity_np(anim, sizeof(others), &others);
    }
  }

  cpu_set_t mine;
  CPU_ZERO(&mine);
  CPU_SET(core, &mine);
  if (sched_setaffinity(0, sizeof(mine), &mine) != 0) perror("sched_setaffinity");
  if (realtime) {
    FILE *f = fopen("/proc/sys/kernel/sched_rt_runtime_us", "w");
    if (f) { fputs("-1\n", f); fclose(f); }
    struct sched_param sp = {.sched_priority = 99};
    if (sched_setscheduler(0, SCHED_FIFO, &sp) != 0) perror("sched_setscheduler");
  }
  mlockall(MCL_CURRENT | MCL_FUTURE);

  // Measure the scan speed once, before anything is shown.
  after_vsync();
  double t0 = now_s();
  for (int i = 0; i < 50 * SCAN * ROW_CLKS; i++) slot(0);
  double pass_s = (now_s() - t0) / 50;
  printf("pass (32 rows): %.0f us = %.0f passes/s, GCLK %.1f MHz, "
         "full 14-bit cycle %.0f ms\n",
         pass_s * 1e6, 1 / pass_s, BURST * SCAN / pass_s / 1e6, pass_s * 128 * 1e3);
  printf("pattern %d, brightness %d, drop bits %d, delay %d, first burst %d, %s\n",
         pattern, brightness, drop_bits, dly, first_burst,
         reinit_each_pass ? "init before every pass" : "upload + VSYNC");
  fflush(stdout);

  if (seconds > 0) alarm(seconds);

  int first = 1;
  double run_start = now_s();
  while (!stop_flag) {
    if (atomic_load(&ready)) {
      update(next_stream, first);
      first = 0;
      atomic_store(&ready, 0);
      jit_last_ns = 0;
    }
    // Line the loop up with the blank part of the row, so the time stamp below is
    // taken while the LEDs are off.
    while (phase != BURST + 2) slot(0);
    for (int r = 0; r < SCAN; r++) {
      for (int i = 0; i < ROW_CLKS; i++) slot(0);
      if (jitter) jitter_sample();
    }
  }
  double run_s = now_s() - run_start;

  if (have_anim) pthread_join(anim, NULL);
  update(black_stream, first);
  sync_to_wrap();
  GPCLR = DATA | OE | CLK | LAT | ROWPINS;
  if (jitter) jitter_report(run_s);
  return 0;
}
