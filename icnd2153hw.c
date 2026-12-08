// icnd2153hw.c - minimal driver for one ICND2153 panel. The panel's grayscale clock
// (GCLK, the OE pin) and the row switching come from hardware, so Linux interrupts
// cannot disturb them.
//
// Setup (fixed): Raspberry Pi 3B+, Active-3 style adapter with "regular" pinout,
// 128x128 panel, ICND2153AP column drivers, shift-register row driver, 1/32 scan,
// two HUB75 inputs (TOP = chain 0, MIDDLE = chain 1).
//
// How it works:
//   - GPIO18 (OE) is the Pi's hardware PWM output. In serializer mode the PWM unit
//     shifts out 32-bit words; the word 0xAAAAAAAA is 16 clock pulses.
//   - A DMA channel feeds the PWM unit from an endless chain of control blocks:
//     138 pulses per row, then a gap of empty words. In the gap the same chain
//     writes the GPIO set/clear registers to give the row-shift pulse (A, plus C on
//     the wrap to row 0). No CPU is involved, so the timing is exact.
//   - The program only shifts the picture data in (CLK, LAT, RGB pins); that is not
//     timing critical. VSYNC is done by the DMA chain too: a second copy of the
//     chain has VSYNC in its wrap gap, and the program routes the scan through that
//     copy once after each upload pass.
//
// Protocol sources: the FM6353 profile of this repository (init sequence, register
// values, row pulses, upload order, VSYNC), board707's
// DMD_STM32 and n0cturnality's ESP32-ICND2153-Panel (14-bit values with the two top
// bits 0, two upload passes each ending with VSYNC). The PWM/DMA/mailbox setup
// follows the method used by rpi_ws281x and pigpio.
//
// Build:  make
// Run:    sudo ./icnd2153hw -p 0 -c 255,0,0 -t 20
//
// Options:
//   -s        show pictures from standard input instead of a test pattern: raw
//             128x128 RGB frames, 3 bytes per pixel, 49152 bytes per frame. After
//             the input ends the last picture stays until Ctrl-C. Frames equal to
//             the one already shown are not uploaded again. Examples:
//             (each example is one command line)
//               ffmpeg -loglevel error -i pic.png -vf scale=128:128
//                 -f rawvideo -pix_fmt rgb24 - | sudo ./icnd2153hw -s
//               ffmpeg -loglevel error -re -stream_loop -1 -i anim.gif
//                 -vf scale=128:128 -f rawvideo -pix_fmt rgb24 - | sudo ./icnd2153hw -s
//   -e        with -s: show a frame only after it has arrived twice in a row. For
//             sources that are sampled, such as a screen grab: a grab taken while
//             the screen is being redrawn is seen only once and is dropped. The
//             source must then deliver every picture at least twice (grab at 3x
//             the frame rate of what is being shown).
//   -g N      chip register set, numbered as the FM6353 profiles in the catalog of
//             kingdo9/rpi-rgb-led-matrix_pwm_experiment (1..8 and 11, the ones for
//             1/32 scan). Default 2: on this panel it shows far less ghosting
//             beside lit pixels than 1, the fork's built-in set. The sets differ
//             in LED current and in per-colour settings.
//   -p N      pattern: 0 solid colour, 1 colour ramps, 2 moving bar,
//             3 row-alignment test (single-pixel lines along the panel's scan rows:
//             they must be sharp, with black between them, when -L is right),
//             4 ghost test (a few small white and coloured blocks on black)
//   -c R,G,B  colour for pattern 0 (default 255,0,0)
//   -b N      brightness 1..100 (default 50)
//   -q N      round away the lowest N of the 14 grayscale bits (default 0). The chip
//             spreads the low 7 bits over the 128 passes of its cycle, and every
//             picture update restarts that cycle, so with moving pictures the low
//             bits make dim areas flicker. Try 4..7; 7 uses only what every pass
//             shows identically.
//   -L N      how many words the GPIO row pulses are delayed in the chain to line up
//             with the clock coming out of the PWM FIFO (default 3; try 0..7)
//   -G N      empty words in the gap between rows (default 4, range 4..16)
//   -D N      PWM clock divider; clock pulses run at 250/N MHz (default 32 = 7.8 MHz)
//   -f N      clock pulses in the first burst after VSYNC (default 138 = a full row;
//             the fork's 78 left faint trails on pictures that keep changing)
//   -d N      upload timing: GPIO writes of data setup time before each clock edge
//             and of clock high time (default 3; larger is slower and safer)
//   -i        re-send the registers before every upload pass
//   -u N      upload passes per picture, each ending with VSYNC (default 2; 1 is a
//             test: half as many VSYNCs, picture may not be taken over fully)
//   -F N      frames per second for pattern 2 (default 30)
//   -M N      DMA channel (default 10)
//   -t N      stop after N seconds (default: run until Ctrl-C)
//   -v        print each setup step (to see where a crash happens)
//
// Written without access to the hardware and tuned from the owner's reports on the
// real panel; the findings are collected in TAPASZTALATOK.md.

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define BIT(n) (1u << (n))

// ---- pins ("regular" mapping) --------------------------------------------------
enum {
  OE = BIT(18), CLK = BIT(17), LAT = BIT(4),
  RA = BIT(22), RB = BIT(23), RC = BIT(24), RD = BIT(25), RE = BIT(15),
  ROWPINS = RA | RB | RC | RD | RE
};
static const uint32_t RGB[2][6] = {         // per chain: R1 G1 B1 R2 G2 B2
  {BIT(11), BIT(27), BIT(7), BIT(8), BIT(9), BIT(10)},
  {BIT(12), BIT(5), BIT(6), BIT(19), BIT(13), BIT(20)},
};
static uint32_t DATA;

enum {
  W = 128, H = 128, CHIPS = 8, SCAN = 32, BURST = 138,
  UPLOAD_CLKS = SCAN * 16 * CHIPS * 16
};
// Register sets, copied from lib/spwm/registertest/data/fm6353.profiles of the fork
// (entries tagged Scan_32 only). Five registers, each with a word for the red,
// green and blue driver chips; LAT lengths 2,4,6,8,10 select the register.
struct regset { int id; uint16_t w[5][3]; };
static const struct regset REGSETS[] = {
  {1,  {{0x0008,0x0008,0x0008},{0x1f70,0x1f70,0x1f70},{0x6707,0x6707,0x6707},{0x40f7,0x40f7,0x40f7},{0x0040,0x0040,0x0040}}},
  {2,  {{0x0008,0x0008,0x0008},{0x5ff0,0x5ff0,0x5ff0},{0x5fcd,0x5bcd,0x57cd},{0x6846,0x6846,0x6846},{0x4a00,0x4a30,0x4a30}}},
  {3,  {{0x0008,0x0008,0x0008},{0x1fb8,0x1fb8,0x1fb8},{0x639c,0x4b9c,0x439c},{0x40f7,0x40f7,0x40f7},{0x0070,0x0070,0x0070}}},
  {4,  {{0x0008,0x0008,0x0008},{0x1ff8,0x1ff8,0x1ff8},{0x679a,0x4b9a,0x439a},{0x40f7,0x40f7,0x40f7},{0x0040,0x0040,0x0040}}},
  {5,  {{0x0008,0x0008,0x0008},{0x5ff8,0x5ff8,0x5ff8},{0x539c,0x5b9c,0x5f9c},{0x40f7,0x4007,0x4007},{0x0040,0x4040,0x4040}}},
  {6,  {{0x0008,0x0008,0x0008},{0x1f70,0x1f70,0x1f70},{0x5f9c,0x539c,0x579c},{0x40f7,0x40f7,0x40f7},{0x0040,0x0040,0x0040}}},
  {7,  {{0x0008,0x0008,0x0008},{0x5f70,0x5f70,0x5f70},{0x7f9c,0x679c,0x5f9c},{0x40f7,0x40f7,0x40f7},{0x0040,0x0040,0x0040}}},
  {8,  {{0x0008,0x0008,0x0008},{0x1f70,0x1f70,0x1f70},{0x7f9c,0x679c,0x5f9c},{0x40f7,0x40f7,0x40f7},{0x0040,0x0040,0x0040}}},
  {11, {{0x0008,0x0008,0x0008},{0x1ff8,0x1ff8,0x1ff8},{0x7f9c,0x679c,0x5f9c},{0x40f7,0x40f7,0x40f7},{0x0040,0x0040,0x0040}}},
};
static const struct regset *regs = &REGSETS[1];
static uint32_t COLOUR_PINS[3];             // red, green and blue data pins

// ---- peripherals (BCM2837, Pi 3) -----------------------------------------------
#define PERI_PHYS 0x3F000000u
#define PERI_BUS  0x7E000000u
#define GPIO_OFF  0x200000u
#define PWM_OFF   0x20C000u
#define CM_OFF    0x101000u
#define DMA_OFF   0x007000u

static volatile uint32_t *gpio, *pwm, *cm, *dma_all, *dma;
#define GPSET gpio[7]
#define GPCLR gpio[10]

// PWM registers (word index) and bits.
enum { PWM_CTL = 0, PWM_STA = 1, PWM_DMAC = 2, PWM_RNG1 = 4, PWM_FIF1 = 6 };
enum { PWEN1 = BIT(0), MODE1 = BIT(1), USEF1 = BIT(5), CLRF1 = BIT(6) };
// Clock manager: PWM clock control/divider.
enum { CM_PWMCTL = 40, CM_PWMDIV = 41 };
#define CM_PASSWD 0x5A000000u
enum { CM_SRC_PLLD = 6, CM_ENAB = BIT(4), CM_KILL = BIT(5), CM_BUSY = BIT(7) };
// DMA channel registers (word index) and bits.
enum { DMA_CS = 0, DMA_CONBLK = 1, DMA_DEBUG = 8 };
enum { DMA_ACTIVE = BIT(0), DMA_END = BIT(1), DMA_INT = BIT(2) };
#define DMA_RESET 0x80000000u
enum { TI_WAIT_RESP = BIT(3), TI_DEST_DREQ = BIT(6), TI_NO_WIDE = BIT(26) };
#define TI_PERMAP_PWM (5u << 16)

struct cb { uint32_t ti, src, dst, len, stride, next, pad[2]; };

// ---- DMA-visible memory (from the VideoCore mailbox, mapped uncached) -----------
enum { MEM_SIZE = 256 * 1024, POOL_OFF = MEM_SIZE - 4096, POOL_MAX = 1024 };
static int mbox_fd = -1;
static uint32_t mem_handle, mem_bus;
static void *mem_virt;
static volatile struct cb *cbs;
static volatile uint32_t *pool;
static int ncb, npool;

// One property-tag call to the firmware; returns the first value word.
static uint32_t mbox_call(uint32_t tag, uint32_t a, uint32_t b, uint32_t c, int nargs) {
  uint32_t p[16];
  int i = 0;
  p[i++] = 0; p[i++] = 0;
  p[i++] = tag; p[i++] = nargs * 4; p[i++] = nargs * 4;
  p[i++] = a;
  if (nargs > 1) p[i++] = b;
  if (nargs > 2) p[i++] = c;
  p[i++] = 0;
  p[0] = i * 4;
  if (ioctl(mbox_fd, _IOWR(100, 0, char *), p) < 0) { perror("mailbox ioctl"); exit(1); }
  return p[5];
}

static uint32_t cb_bus(int i) { return mem_bus + (uint32_t)i * sizeof(struct cb); }

// Bus address of a constant word the DMA can read (each value is stored once).
static uint32_t pool_word(uint32_t v) {
  for (int i = 0; i < npool; i++)
    if (pool[i] == v) return mem_bus + POOL_OFF + i * 4;
  if (npool >= POOL_MAX) { fprintf(stderr, "constant pool full\n"); exit(1); }
  pool[npool] = v;
  return mem_bus + POOL_OFF + (npool++) * 4;
}

// Append a control block that writes one word to dst; `paced` blocks wait for the
// PWM FIFO, the others run immediately.
static void add_cb(uint32_t value, uint32_t dst_bus, int paced) {
  if ((ncb + 1) * (int)sizeof(struct cb) > POOL_OFF) {
    fprintf(stderr, "control block area full\n"); exit(1);
  }
  volatile struct cb *c = &cbs[ncb];
  c->ti = TI_NO_WIDE | TI_WAIT_RESP | (paced ? (TI_DEST_DREQ | TI_PERMAP_PWM) : 0);
  c->src = pool_word(value);
  c->dst = dst_bus;
  c->len = 4;
  c->stride = 0;
  c->next = cb_bus(ncb + 1);
  c->pad[0] = c->pad[1] = 0;
  ncb++;
}

// ---- scan chains ----------------------------------------------------------------
static int lat_words = 3, gap_words = 4, first_burst = BURST;

struct ev { int m, set; uint32_t mask; };   // GPIO write at the start of output word m
enum { MAX_WORDS = 2048, MAX_EV = 512 };
static uint32_t words[MAX_WORDS];
static struct ev evs[MAX_EV];
static int nwords, nev;

static void add_ev(int m, int set, uint32_t mask) {
  evs[nev].m = m; evs[nev].set = set; evs[nev].mask = mask; nev++;
}

// n clock pulses as PWM words: "10" bit pairs, MSB first.
static void add_burst(int n) {
  for (; n >= 16; n -= 16) words[nwords++] = 0xAAAAAAAAu;
  if (n > 0) words[nwords++] = 0xAAAAAAAAu & ~((1u << (32 - 2 * n)) - 1);
}

// Add the same GPIO write twice, so the level is held for two control blocks.
static void add_ev2(int m, int set, uint32_t mask) {
  add_ev(m, set, mask);
  add_ev(m, set, mask);
}

// Gap between rows: empty words, with the row-shift pulse on A during the second
// one (C together with A on the wrap). With VSYNC: a quiet zone of twelve more
// empty words, and in the middle of it LAT held high for three clocks, followed
// by one spacer clock as the fork does. The quiet zone keeps VSYNC clear of the
// clock bursts even if the FIFO delay is off by a few words.
static void add_gap(int wrap, int with_vsync) {
  int base = nwords;
  for (int g = 0; g < gap_words; g++) words[nwords++] = 0;
  add_ev(base + 1, 1, wrap ? (RA | RC) : RA);
  add_ev(base + 2, 0, RA | RC);
  if (wrap && with_vsync) {
    for (int g = 0; g < 12; g++) words[nwords++] = 0;
    int m = base + gap_words + 5;
    add_ev2(m, 1, LAT);
    for (int i = 0; i < 3; i++) { add_ev2(m, 1, CLK); add_ev2(m, 0, CLK); }
    add_ev2(m, 0, LAT);
    add_ev2(m, 1, CLK);
    add_ev2(m, 0, CLK);
  }
}

// Build one full pass (wrap gap, row 0, gap, row 1, ... row 31) as control blocks.
// An event meant for the start of output word m is placed after the block that
// queues word m + lat_words, because the PWM FIFO delays the clock by that much.
static void build_chain(int with_vsync, int *first, int *last) {
  nwords = nev = 0;
  for (int r = 0; r < SCAN; r++) {
    add_gap(r == 0, with_vsync);
    add_burst((r == 0 && with_vsync) ? first_burst : BURST);
  }
  *first = ncb;
  for (int j = 0; j < nwords; j++) {
    for (int e = 0; e < nev; e++)
      if (evs[e].m == j - 1 - lat_words)
        add_cb(evs[e].mask, PERI_BUS + GPIO_OFF + (evs[e].set ? 0x1C : 0x28), 0);
    add_cb(words[j], PERI_BUS + PWM_OFF + 0x18, 1);
  }
  *last = ncb - 1;
}

static int a_first, a_last, b_first, b_last, a_nwords;

// Route the scan through the VSYNC copy of the chain exactly once: point the end
// of the normal loop at copy B. B's first control block points it back at the
// normal loop, so B runs once no matter how long this program is kept waiting.
static int request_vsync(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  double limit = ts.tv_sec + ts.tv_nsec * 1e-9 + 0.5;
  cbs[a_last].next = cb_bus(b_first);
  for (;;) {
    uint32_t cur = dma[DMA_CONBLK];
    int in_b = cur >= cb_bus(b_first) && cur <= cb_bus(b_last);
    if (cbs[a_last].next == cb_bus(a_first) && !in_b) break;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    if (ts.tv_sec + ts.tv_nsec * 1e-9 > limit) {
      cbs[a_last].next = cb_bus(a_first);
      return 0;
    }
  }
  usleep(200);                              // let the FIFO delay pass as well
  return 1;
}

// ---- CPU side: commands, registers, picture data ---------------------------------
static int dly = 3, verbose = 0;
static volatile sig_atomic_t stop_flag;

// Progress line for -v, written unbuffered so it survives a crash.
static void step(const char *what) {
  if (verbose) fprintf(stderr, "step: %s\n", what);
}

static inline void pause_writes(int n) { for (int i = 0; i < n; i++) GPSET = 0; }

static inline void slow_clock(void) {
  GPSET = CLK; pause_writes(dly + 4);
  GPCLR = CLK; pause_writes(dly + 4);
}

static void lat_pulses(int n) {
  GPCLR = DATA | LAT | CLK;
  GPSET = LAT;
  for (int i = 0; i < n; i++) slow_clock();
  GPCLR = LAT;
  slow_clock();
}

// One register write: the same 16-bit word to every chip of a colour, with the
// red, green and blue data lines carrying their own words.
static void send_reg(const uint16_t word[3], int lat_n) {
  int remaining = CHIPS * 16;
  GPCLR = DATA | LAT | CLK;
  for (int chip = 0; chip < CHIPS; chip++)
    for (int bit = 15; bit >= 0; bit--) {
      uint32_t high = 0;
      for (int c = 0; c < 3; c++)
        if (word[c] & (1u << bit)) high |= COLOUR_PINS[c];
      if (remaining == lat_n) GPSET = LAT;
      GPCLR = DATA & ~high;
      GPSET = high;
      pause_writes(dly + 4);                // data setup time before the clock edge
      slow_clock();
      remaining--;
    }
  GPCLR = LAT;
  GPCLR = DATA;
}

// Pre-activate, enable outputs, optional VSYNC, then the five registers.
static void init_seq(int with_vsync) {
  lat_pulses(14);
  lat_pulses(12);
  if (with_vsync) lat_pulses(3);
  for (int i = 0; i < 5; i++) {
    lat_pulses(14);
    send_reg(regs->w[i], 2 * (i + 1));
  }
}

static uint16_t lut[256];
static uint8_t img[H][W][3];
static uint32_t *stream;

static void make_lut(int brightness, int drop_bits) {
  for (int c = 0; c < 256; c++) {
    double v = c * brightness / 255.0;
    double l = (v <= 8) ? v / 902.3 : pow((v + 16) / 116.0, 3);
    long out = lround(l * 16383.0);
    long step = 1L << drop_bits;
    out = (out + step / 2) / step * step;   // round to the remaining bits
    if (out > 16383) out = 16383 / step * step;
    lut[c] = (uint16_t)out;
  }
}

// Picture -> 65536 per-clock pin words. Mounting as Remap:128,128|64,0w|0,0w.
// Wire order: scan row, output channel 0..15, chip 0..7, value MSB first; LAT on
// the last bit of the last chip is the data latch.
static void build_stream(uint32_t *s) {
  static uint16_t v[2][64][128][3];
  for (int vy = 0; vy < H; vy++)
    for (int vx = 0; vx < W; vx++) {
      int chain = (vx >= 64) ? 0 : 1, y = vx & 63, x = 127 - vy;
      for (int c = 0; c < 3; c++) v[chain][y][x][c] = lut[img[vy][vx][c]];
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

static int reinit_each_pass = 0, upload_passes = 2;

// Show the picture in `stream`: upload passes (two by default), each followed by VSYNC.
static void update(void) {
  for (int pass = 0; pass < upload_passes; pass++) {
    if (reinit_each_pass) init_seq(0);
    for (int i = 0; i < UPLOAD_CLKS; i++) {
      // Data (and LAT) are put on the pins first and get a setup time before the
      // rising clock edge; they change again only after the clock has gone low.
      uint32_t bits = stream[i];
      GPCLR = DATA & ~bits;
      GPSET = bits;
      pause_writes(dly);
      GPSET = CLK;
      pause_writes(dly);
      GPCLR = CLK | LAT;
    }
    // A few more clocks with LAT low. In the fork and in the ESP32 driver CLK keeps
    // running after the last data latch; without them the final words may not be
    // taken over by the chips (seen as missing pixels in a corner).
    GPCLR = DATA;
    for (int i = 0; i < 32; i++) slow_clock();
    if (!request_vsync()) fprintf(stderr, "VSYNC not seen: is the DMA chain running?\n");
  }
}

// ---- test patterns ---------------------------------------------------------------
static int pattern = 0, fps = 30, solid[3] = {255, 0, 0};

static void draw(int t) {
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      uint8_t *px = img[y][x];
      if (pattern == 0) {
        px[0] = solid[0]; px[1] = solid[1]; px[2] = solid[2];
      } else if (pattern == 1) {
        int band = y / 32, lvl = x * 2;
        px[0] = (band == 0 || band == 3) ? lvl : 0;
        px[1] = (band == 1 || band == 3) ? lvl : 0;
        px[2] = (band == 2 || band == 3) ? lvl : 0;
      } else if (pattern == 2) {
        int bar = ((x - t * 2) & 127) < 8;
        px[0] = px[1] = px[2] = bar ? 255 : 40;
      } else if (pattern == 4) {
        // Small blocks on black: any ghost shows up as a faint copy beside them.
        static const uint8_t col[4][3] = {{255,255,255},{255,0,0},{0,255,0},{0,0,255}};
        int k = y / 32, in = (x >= 10 && x < 16 && (y % 32) >= 8 && (y % 32) < 18);
        px[0] = in ? col[k][0] : 0;
        px[1] = in ? col[k][1] : 0;
        px[2] = in ? col[k][2] : 0;
      } else {
        // Scan rows run along the picture's vertical direction (the panel is
        // mounted rotated), so vertical lines exercise single scan rows: every
        // second column in the upper half, every eighth in the lower half.
        int on = (y < 64) ? ((x & 1) == 0) : ((x & 7) == 0);
        px[0] = px[1] = px[2] = on ? 255 : 0;
      }
    }
}

// Read one whole frame from standard input into img. Returns 1 on success, 0 at
// end of input or when the program is being stopped.
static int read_frame(void) {
  size_t have = 0;
  while (have < sizeof(img)) {
    if (stop_flag) return 0;
    ssize_t r = read(0, (uint8_t *)img + have, sizeof(img) - have);
    if (r > 0) have += (size_t)r;
    else if (r == 0) return 0;
    else if (errno != EINTR) { perror("read"); return 0; }
  }
  return 1;
}

static double now_s(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec + ts.tv_nsec * 1e-9;
}

// ---- setup / teardown --------------------------------------------------------------
static void on_signal(int s) { (void)s; stop_flag = 1; }

static void gpio_function(int pin, uint32_t fn) {
  volatile uint32_t *fsel = &gpio[pin / 10];
  int shift = (pin % 10) * 3;
  *fsel = (*fsel & ~(7u << shift)) | (fn << shift);
}

static volatile uint32_t *map_peri(int fd, uint32_t off) {
  void *p = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, PERI_PHYS + off);
  if (p == MAP_FAILED) { perror("mmap peripheral"); exit(1); }
  return p;
}

// Stop the hardware clock and give the memory back to the firmware.
static void shutdown_hw(void) {
  if (dma) { dma[DMA_CS] = DMA_RESET; usleep(100); }
  if (pwm) { pwm[PWM_CTL] = 0; usleep(100); }
  if (gpio) {
    gpio_function(18, 1);
    GPCLR = DATA | OE | CLK | LAT | ROWPINS;
  }
  if (mem_handle) {
    mbox_call(0x3000e, mem_handle, 0, 0, 1);
    mbox_call(0x3000f, mem_handle, 0, 0, 1);
    mem_handle = 0;
  }
}

int main(int argc, char **argv) {
  int brightness = 50, drop_bits = 0, seconds = 0, divider = 32, dma_chan = 10, opt;
  int from_stdin = 0, updates = 0, stable_only = 0;
  double update_s = 0;
  int regset_id = 2;
  while ((opt = getopt(argc, argv, "p:c:b:q:g:L:G:D:f:d:F:M:t:u:ivse")) != -1) {
    switch (opt) {
      case 'p': pattern = atoi(optarg); break;
      case 'c': sscanf(optarg, "%d,%d,%d", &solid[0], &solid[1], &solid[2]); break;
      case 'b': brightness = atoi(optarg); break;
      case 'q': drop_bits = atoi(optarg); break;
      case 'g': regset_id = atoi(optarg); break;
      case 'L': lat_words = atoi(optarg); break;
      case 'G': gap_words = atoi(optarg); break;
      case 'D': divider = atoi(optarg); break;
      case 'f': first_burst = atoi(optarg); break;
      case 'd': dly = atoi(optarg); break;
      case 'F': fps = atoi(optarg); break;
      case 'M': dma_chan = atoi(optarg); break;
      case 't': seconds = atoi(optarg); break;
      case 'i': reinit_each_pass = 1; break;
      case 'u': upload_passes = atoi(optarg); break;
      case 'v': verbose = 1; break;
      case 's': from_stdin = 1; break;
      case 'e': stable_only = 1; break;
      default:
        fprintf(stderr, "see the comment at the top of icnd2153hw.c for options\n");
        return 1;
    }
  }
  if (brightness < 1 || brightness > 100 || drop_bits < 0 || drop_bits > 13 ||
      lat_words < 0 || lat_words > 7 || gap_words < 4 || gap_words > 16 ||
      divider < 2 || divider > 4095 || first_burst < 1 || first_burst > BURST ||
      dly < 0 || fps < 1 || pattern < 0 || pattern > 4 || dma_chan < 0 ||
      dma_chan > 14 || upload_passes < 1 || upload_passes > 4) {
    fprintf(stderr, "option out of range\n");
    return 1;
  }

  step("map peripherals");
  regs = NULL;
  for (unsigned i = 0; i < sizeof(REGSETS) / sizeof(REGSETS[0]); i++)
    if (REGSETS[i].id == regset_id) regs = &REGSETS[i];
  if (!regs) { fprintf(stderr, "unknown register set (use 1..8 or 11)\n"); return 1; }

  int fd = open("/dev/mem", O_RDWR | O_SYNC);
  if (fd < 0) { perror("/dev/mem (run with sudo)"); return 1; }
  gpio = map_peri(fd, GPIO_OFF);
  pwm = map_peri(fd, PWM_OFF);
  cm = map_peri(fd, CM_OFF);
  dma_all = map_peri(fd, DMA_OFF);

  step("allocate DMA memory");
  mbox_fd = open("/dev/vcio", 0);
  if (mbox_fd < 0) { perror("/dev/vcio"); return 1; }
  mem_handle = mbox_call(0x3000c, MEM_SIZE, 4096, 0xC, 3);
  if (!mem_handle) { fprintf(stderr, "firmware memory allocation failed\n"); return 1; }
  mem_bus = mbox_call(0x3000d, mem_handle, 0, 0, 1);
  mem_virt = mmap(NULL, MEM_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd,
                  mem_bus & ~0xC0000000u);
  if (mem_virt == MAP_FAILED) { perror("mmap DMA memory"); shutdown_hw(); return 1; }
  cbs = mem_virt;
  pool = (uint32_t *)((char *)mem_virt + POOL_OFF);
  if (verbose)
    fprintf(stderr, "step: memory handle %u, bus %08x, mapped at %p\n",
            (unsigned)mem_handle, (unsigned)mem_bus, mem_virt);

  signal(SIGINT, on_signal);
  signal(SIGTERM, on_signal);
  signal(SIGHUP, on_signal);
  signal(SIGALRM, on_signal);

  step("set up pins");
  // Pins: everything a plain output and low for now (OE too).
  static const int pins[] = {18, 17, 4, 22, 23, 24, 25, 15,
                             11, 27, 7, 8, 9, 10, 12, 5, 6, 19, 13, 20};
  for (int p = 0; p < 2; p++)
    for (int c = 0; c < 6; c++) {
      DATA |= RGB[p][c];
      COLOUR_PINS[c % 3] |= RGB[p][c];
    }
  GPCLR = DATA | OE | CLK | LAT | ROWPINS;
  for (unsigned i = 0; i < sizeof(pins) / sizeof(pins[0]); i++) gpio_function(pins[i], 1);

  step("build scan chains");
  // Two copies of the scan: A is the normal endless loop, B has VSYNC and returns
  // to A.
  build_chain(0, &a_first, &a_last);
  a_nwords = nwords;
  // B starts with a block that writes "next = start of A" into A's last block.
  b_first = ncb;
  add_cb(cb_bus(a_first), cb_bus(a_last) + offsetof(struct cb, next), 0);
  int b_body;
  build_chain(1, &b_body, &b_last);
  cbs[a_last].next = cb_bus(a_first);
  cbs[b_last].next = cb_bus(a_first);

  stream = malloc(UPLOAD_CLKS * sizeof(uint32_t));
  if (!stream) { perror("malloc"); shutdown_hw(); return 1; }
  make_lut(brightness, drop_bits);

  // Chip setup while the clock is still stopped.
  step("send chip setup");
  init_seq(1);

  // PWM clock from PLLD (500 MHz), PWM channel 1 as a 32-bit serializer fed by DMA.
  step("stop PWM");
  pwm[PWM_CTL] = 0;
  usleep(100);
  step("set PWM clock");
  cm[CM_PWMCTL] = CM_PASSWD | CM_KILL;
  usleep(100);
  while (cm[CM_PWMCTL] & CM_BUSY) ;
  cm[CM_PWMDIV] = CM_PASSWD | ((uint32_t)divider << 12);
  cm[CM_PWMCTL] = CM_PASSWD | CM_SRC_PLLD;
  cm[CM_PWMCTL] = CM_PASSWD | CM_SRC_PLLD | CM_ENAB;
  usleep(100);
  while (!(cm[CM_PWMCTL] & CM_BUSY)) ;
  step("configure PWM");
  pwm[PWM_RNG1] = 32;
  usleep(100);
  pwm[PWM_CTL] = CLRF1;
  usleep(100);
  pwm[PWM_DMAC] = BIT(31) | (7u << 8) | 3u;
  usleep(100);
  pwm[PWM_CTL] = USEF1 | MODE1;
  usleep(100);
  pwm[PWM_CTL] = USEF1 | MODE1 | PWEN1;
  gpio_function(18, 2);                     // ALT5 = PWM0

  // Start the DMA in the VSYNC copy, so the scan begins with a clean row 0.
  step("start DMA");
  dma = dma_all + dma_chan * 0x100 / 4;
  dma_all[0xFF0 / 4] |= BIT(dma_chan);
  dma[DMA_CS] = DMA_RESET;
  usleep(100);
  dma[DMA_CS] = DMA_INT | DMA_END;
  dma[DMA_CONBLK] = cb_bus(b_first);
  dma[DMA_DEBUG] = 7;
  dma[DMA_CS] = BIT(28) | (15u << 20) | (15u << 16) | DMA_ACTIVE;

  step("running");
  usleep(50000);
  uint32_t c1 = dma[DMA_CONBLK];
  usleep(1000);
  uint32_t c2 = dma[DMA_CONBLK];
  double bit_mhz = 500.0 / divider;
  double pass_us = a_nwords * 32 / bit_mhz;
  printf("hardware scan: clock %.2f MHz, row %.1f us, pass %.0f us = %.0f passes/s, "
         "full 14-bit cycle %.0f ms\n",
         bit_mhz / 2, pass_us / SCAN, pass_us, 1e6 / pass_us, pass_us * 128 / 1000);
  printf("register set %d; chain: %d control blocks, L=%d, gap %d words, first burst %d; DMA %s "
         "(cs %08x, debug %08x), PWM status %08x\n",
         regs->id, ncb, lat_words, gap_words, first_burst,
         (c1 != c2 && c1 != 0) ? "running" : "NOT RUNNING",
         (unsigned)dma[DMA_CS], (unsigned)dma[DMA_DEBUG], (unsigned)pwm[PWM_STA]);
  pwm[PWM_STA] = 0x1FC;                     // clear the error flags for the exit report
  fflush(stdout);

  if (seconds > 0) alarm(seconds);

  if (from_stdin) {
    // Each frame is shown as soon as it has been read; the scan itself is in
    // hardware, so waiting for input does not disturb the picture.
    // A frame identical to the one on the panel is not uploaded again: the chip
    // keeps the picture, and every upload briefly disturbs the display.
    static uint8_t shown[H][W][3], last[H][W][3];
    int have_shown = 0, have_last = 0, skipped = 0, dropped = 0;
    while (!stop_flag && read_frame()) {
      if (stable_only) {
        // Wait until the same frame has come twice; a frame seen once is either
        // new (its repeat follows) or a half-drawn grab (it never repeats).
        int repeat = have_last && memcmp(last, img, sizeof(img)) == 0;
        memcpy(last, img, sizeof(img));
        have_last = 1;
        if (!repeat) { dropped++; continue; }
      }
      if (have_shown && memcmp(shown, img, sizeof(img)) == 0) { skipped++; continue; }
      double t0 = now_s();
      build_stream(stream);
      update();
      update_s += now_s() - t0;
      updates++;
      memcpy(shown, img, sizeof(img));
      have_shown = 1;
    }
    if (skipped) printf("unchanged frames skipped: %d\n", skipped);
    if (dropped) printf("frames seen only once (waited for the repeat): %d\n", dropped);
    while (!stop_flag) usleep(100000);
  } else {
    draw(0);
    build_stream(stream);
    update();
    for (int t = 1; !stop_flag; t++) {
      if (pattern == 2) {
        double t0 = now_s();
        draw(t);
        build_stream(stream);
        update();
        update_s += now_s() - t0;
        updates++;
        usleep(1000000 / fps);
      } else {
        usleep(100000);
      }
    }
  }
  if (updates)
    printf("pictures shown: %d, %.1f ms each on average\n", updates,
           update_s / updates * 1000);

  uint32_t sta = pwm[PWM_STA];
  printf("exit: PWM status %08x%s%s, DMA debug %08x\n", (unsigned)sta,
         (sta & BIT(4)) ? " (clock had gaps)" : "",
         (sta & BIT(8)) ? " (bus error)" : "", (unsigned)dma[DMA_DEBUG]);
  memset(img, 0, sizeof(img));
  build_stream(stream);
  update();
  usleep(5000);
  shutdown_hw();
  return 0;
}
