// Test aid: a profile of what the game's code does over a stretch of time, to map its drawing code.
// For every routine (a place some CALL went to) it adds up the instructions run inside it, the bytes it
// wrote to the screen and to one watched range of memory, how often it was called and from where.
//   corprun ... --prof FILE --prof-from 12 --prof-to 13 [--prof-watch 5D140-6CB50]
#include "runner.h"
#include <stdlib.h>

int prof_on;
uint32_t prof_range_lo, prof_range_hi;   // optional: list the stretches of code run inside this range
int prof_call_flag;                 // set by the CPU's call instructions
static uint32_t prof_cur, prof_prev;
static uint32_t *p_exec, *p_vid, *p_buf, *p_calls;
static uint16_t *p_vmin, *p_vmax;
static uint32_t watch_lo = 1, watch_hi = 0;
#define NPAIR 16384
static struct { uint32_t from, to, n; } pair[NPAIR];

void prof_start(uint32_t lo, uint32_t hi) {
  p_exec = calloc(0x100000, 4); p_vid = calloc(0x100000, 4); p_buf = calloc(0x100000, 4); p_calls = calloc(0x100000, 4);
  p_vmin = malloc(0x100000 * 2); p_vmax = calloc(0x100000, 2);
  memset(p_vmin, 0xFF, 0x100000 * 2);
  watch_lo = lo; watch_hi = hi;
  prof_on = 1;
}

void prof_step(uint32_t here) {
  here &= 0xFFFFF;
  if (prof_call_flag) {
    prof_call_flag = 0;
    p_calls[here]++;
    uint32_t h = (prof_cur * 2654435761u ^ here * 40503u) % NPAIR;
    for (int i = 0; i < 64; i++, h = (h + 1) % NPAIR) {
      if (pair[h].n == 0) { pair[h].from = prof_cur; pair[h].to = here; pair[h].n = 1; break; }
      if (pair[h].from == prof_cur && pair[h].to == here) { pair[h].n++; break; }
    }
  }
  prof_prev = prof_cur; prof_cur = here;
  p_exec[here]++;
}

void prof_write(uint32_t a) {
  if (a >= 0xA0000 && a < 0xB0000) {
    p_vid[prof_cur]++;
    uint16_t o = (uint16_t)(a - 0xA0000);
    if (o < p_vmin[prof_cur]) p_vmin[prof_cur] = o;
    if (o > p_vmax[prof_cur]) p_vmax[prof_cur] = o;
  } else if (a >= watch_lo && a <= watch_hi) p_buf[prof_cur]++;
}

static void addr(char *out, uint32_t a) {      // as the game's code segment where it fits, else linear
  if (a >= 0x2CAD0 && a < 0x3CAD0) sprintf(out, "2CAD:%04X", a - 0x2CAD0); else sprintf(out, "lin %05X", a);
}

void prof_stop(const char *path) {
  prof_on = 0;
  FILE *f = fopen(path, "w");
  if (!f) return;
  fprintf(f, "routine      calls   instructions  screen bytes (offsets)        watched bytes  callers\n");
  uint32_t start = 0;
  for (uint32_t a = 0; a <= 0x100000; a++) {
    if (a < 0x100000 && !p_calls[a]) continue;
    // the stretch [start, a) is one routine
    uint64_t ex = 0, vd = 0, bf = 0; uint16_t lo = 0xFFFF, hi = 0;
    for (uint32_t i = start; i < a; i++) {
      ex += p_exec[i]; vd += p_vid[i]; bf += p_buf[i];
      if (p_vid[i]) { if (p_vmin[i] < lo) lo = p_vmin[i]; if (p_vmax[i] > hi) hi = p_vmax[i]; }
    }
    if (ex) {
      char s[32]; addr(s, start);
      fprintf(f, "%-10s %7u %14llu %10llu", s, start ? p_calls[start] : 0, (unsigned long long)ex, (unsigned long long)vd);
      if (vd) fprintf(f, " (%04X-%04X)", lo, hi); else fprintf(f, "            ");
      fprintf(f, " %12llu ", (unsigned long long)bf);
      int shown = 0;
      for (int k = 0; k < NPAIR && shown < 6; k++)
        if (pair[k].n && pair[k].to == start) { char c[32]; addr(c, pair[k].from); fprintf(f, " %s x%u", c, pair[k].n); shown++; }
      fprintf(f, "\n");
    }
    start = a;
  }
  // every stretch of code inside the asked range that ran, with what it wrote to the screen
  if (prof_range_hi > prof_range_lo) {
    fprintf(f, "\nstretches run inside %05X-%05X: first-last instruction, instructions, screen bytes\n", prof_range_lo, prof_range_hi);
    uint32_t st = 0; uint64_t ex = 0, vd = 0; uint32_t last = 0;
    for (uint32_t a = prof_range_lo; a <= prof_range_hi + 1; a++) {
      int on = a <= prof_range_hi && p_exec[a];
      if (on) { if (!ex) st = a; ex += p_exec[a]; vd += p_vid[a]; last = a; }
      else if (ex && (a > prof_range_hi || a - last > 24)) {
        char s1[32], s2[32]; addr(s1, st); addr(s2, last);
        fprintf(f, "%s - %s %12llu %10llu\n", s1, s2, (unsigned long long)ex, (unsigned long long)vd);
        ex = vd = 0;
      }
    }
  }
  fclose(f);
}
