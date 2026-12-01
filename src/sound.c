// Sound: turns the game's writes to the AdLib chip into samples, timed by the machine's own clock.
// Before each chip write, the samples up to that moment are made, so every note starts where the game
// put it. The front end (window or test driver) collects the samples with sound_take().
#include "runner.h"
#include <math.h>

uint32_t opl_rate(void);
void opl_reset(void);
void opl_write(int reg, int value);
void opl_generate(int16_t *out, int n);

#define SND_MAX 65536
static int16_t snd_buf[SND_MAX];
static int snd_n;
static uint64_t snd_total;     // samples made since the start
static uint32_t snd_rate;
static int snd_on;
uint64_t sound_chip_writes;
FILE *sound_chip_log;          // test aid: every chip write as "milliseconds register value"

// ---- PC speaker voice. The game isn't asked to drive it: the hit cue plays the game's own PC speaker
// hit sound through it. A square wave at 1,193,182 / divisor Hz for each step, shaped like a small
// speaker (no deep bass, softened edges), so the very low notes come out as the rattle they were. ----
#define SPK_MAX 16
static struct { uint32_t samples; double half; } spk_seg[SPK_MAX];
static int spk_n, spk_i, spk_level;
static uint32_t spk_left;
static double spk_phase, spk_x1, spk_hp, spk_lp;
double sound_speaker_volume = 1.0;

static void spk_mix(int16_t *out, int n) {
  if (spk_i >= spk_n && spk_lp > -1e-4 && spk_lp < 1e-4) return;
  double ka = 1.0 / (1.0 + 6.2832 * 80.0 / snd_rate);        // high-pass at 80 Hz
  double kb = 1.0 - exp(-6.2832 * 4000.0 / snd_rate);        // low-pass at 4 kHz
  for (int i = 0; i < n; i++) {
    double x = 0;
    if (spk_i < spk_n) {
      if (spk_seg[spk_i].half > 0) {
        x = spk_level ? 1.0 : -1.0;
        if (++spk_phase >= spk_seg[spk_i].half) { spk_phase -= spk_seg[spk_i].half; spk_level ^= 1; }
      }
      if (--spk_left == 0 && ++spk_i < spk_n) spk_left = spk_seg[spk_i].samples;
    }
    spk_hp = ka * (spk_hp + x - spk_x1);
    spk_x1 = x;
    spk_lp += kb * (spk_hp - spk_lp);
    int v = out[i] + (int)(spk_lp * 5000.0 * sound_speaker_volume);
    out[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
  }
}

static void sound_sync(void);
void sound_speaker_play(const uint16_t *ticks, const uint16_t *divisor, int n) {
  if (!snd_on || n <= 0) return;
  sound_sync();                                              // the sound starts at this moment of machine time
  spk_n = n > SPK_MAX ? SPK_MAX : n;
  for (int i = 0; i < spk_n; i++) {
    spk_seg[i].samples = (uint32_t)(ticks[i] * (65536.0 / 1193182.0) * snd_rate + 0.5);   // one tick of the PC's 18.2 Hz clock
    if (!spk_seg[i].samples) spk_seg[i].samples = 1;
    spk_seg[i].half = divisor[i] ? divisor[i] * (double)snd_rate / 1193182.0 / 2.0 : 0;
  }
  spk_i = 0; spk_left = spk_seg[0].samples; spk_phase = 0; spk_level = 1;
}

void sound_init(void) {
  opl_reset();
  snd_rate = opl_rate();
  snd_total = (uint64_t)((double)cpu.cycles * snd_rate / (cycles_per_ms * 1000.0));
  snd_n = 0;
  snd_on = 1;
}
uint32_t sound_rate(void) { return snd_rate; }

static void sound_sync(void) {
  if (!snd_on) return;
  uint64_t want = (uint64_t)((double)cpu.cycles * snd_rate / (cycles_per_ms * 1000.0));
  while (snd_total < want) {
    if (snd_n == SND_MAX) snd_n = 0;                // nobody is collecting: throw the old sound away
    uint64_t n = want - snd_total;
    if (n > (uint64_t)(SND_MAX - snd_n)) n = (uint64_t)(SND_MAX - snd_n);
    opl_generate(snd_buf + snd_n, (int)n);
    spk_mix(snd_buf + snd_n, (int)n);
    snd_n += (int)n;
    snd_total += n;
  }
}

void sound_opl_write(uint8_t reg, uint8_t v) {
  if (!snd_on) return;
  sound_sync();
  opl_write(reg, v);
  sound_chip_writes++;
  if (sound_chip_log) fprintf(sound_chip_log, "%.2f %02X %02X\n", machine_ms(), reg, v);
  // note in the log when the game starts making a sound after a quiet spell (a key-on write to B0-B8)
  static double last_on = -1e9;
  if (reg >= 0xB0 && reg <= 0xB8 && (v & 0x20)) {
    if (machine_ms() - last_on > 500) logmsg("sound: the game started a sound (chip voice %d)", reg - 0xB0);
    last_on = machine_ms();
  }
}

int sound_take(int16_t *out, int max) {
  if (!snd_on) return 0;
  sound_sync();
  int n = snd_n < max ? snd_n : max;
  memcpy(out, snd_buf, (size_t)n * sizeof(int16_t));
  memmove(snd_buf, snd_buf + n, (size_t)(snd_n - n) * sizeof(int16_t));
  snd_n -= n;
  return n;
}
