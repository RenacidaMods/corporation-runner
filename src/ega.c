// The screen card: an EGA/VGA in its 16-colour planar modes (the game uses mode 0Dh, 320 x 200).
// Four bit planes, the write modes and logic functions, the latches, the palette registers and the VGA
// colour table (DAC).
#include "runner.h"

static uint8_t plane[4][0x10000];
static uint32_t latch;                 // one byte per plane
static uint8_t seq_idx, seq[8];
static uint8_t gc_idx, gc[16];
static uint8_t crtc_idx, crtc[64];
static uint8_t attr_idx, attr[32];
static int attr_ff;                    // flip-flop: next write to 3C0 is index (0) or data (1)
static uint8_t dac[256][3];
static uint8_t dac_w, dac_r, dac_wsub, dac_rsub, dac_mask = 0xFF;
static uint8_t misc_out;
static int cur_mode = 3;
static uint32_t expand4[16];
uint64_t ega_writes;

static const uint8_t ega16[16][3] = {   // the 16 standard colours, 6 bits a channel
  {0x00,0x00,0x00},{0x00,0x00,0x2A},{0x00,0x2A,0x00},{0x00,0x2A,0x2A},{0x2A,0x00,0x00},{0x2A,0x00,0x2A},{0x2A,0x15,0x00},{0x2A,0x2A,0x2A},
  {0x15,0x15,0x15},{0x15,0x15,0x3F},{0x15,0x3F,0x15},{0x15,0x3F,0x3F},{0x3F,0x15,0x15},{0x3F,0x15,0x3F},{0x3F,0x3F,0x15},{0x3F,0x3F,0x3F}
};

// The whole card, kept and put back (view.c borrows the machine to work out side views).
static struct { uint8_t plane[4][0x10000]; uint32_t latch; uint8_t seq_idx, seq[8], gc_idx, gc[16], crtc_idx, crtc[64], attr_idx, attr[32];
                int attr_ff; uint8_t dac[256][3]; uint8_t dac_w, dac_r, dac_wsub, dac_rsub, dac_mask, misc_out; int cur_mode; uint64_t writes; } keep;
void ega_snapshot(int restore) {
#define K(v) do { if (restore) memcpy(&v, &keep.v, sizeof v); else memcpy(&keep.v, &v, sizeof v); } while (0)
  K(plane); K(latch); K(seq_idx); K(seq); K(gc_idx); K(gc); K(crtc_idx); K(crtc); K(attr_idx); K(attr); K(attr_ff);
  K(dac); K(dac_w); K(dac_r); K(dac_wsub); K(dac_rsub); K(dac_mask); K(misc_out); K(cur_mode);
#undef K
  if (restore) ega_writes = keep.writes; else keep.writes = ega_writes;
}
// Only the drawing registers (not the picture, palette or start address): kept as the game begins to build its view, and
// put in place for a side view, which may borrow the machine while the game is half way through drawing something else.
static struct { uint32_t latch; uint8_t seq_idx, seq[8], gc_idx, gc[16]; } regs;
void ega_regs(int load) {
#define K(v) do { if (load) memcpy(&v, &regs.v, sizeof v); else memcpy(&regs.v, &v, sizeof v); } while (0)
  K(latch); K(seq_idx); K(seq); K(gc_idx); K(gc);
#undef K
}
int ega_mode(void) { return cur_mode; }
uint16_t ega_start(void) { return (uint16_t)((crtc[0x0C] << 8) | crtc[0x0D]); }
uint8_t ega_get_pixel(uint32_t off, int bit) {
  off &= 0xFFFF;
  return (uint8_t)(((plane[0][off] >> bit) & 1) | (((plane[1][off] >> bit) & 1) << 1) | (((plane[2][off] >> bit) & 1) << 2) | (((plane[3][off] >> bit) & 1) << 3));
}

void ega_set_dac(int idx, uint8_t r, uint8_t g, uint8_t b) {
  dac[idx & 255][0] = r & 0x3F; dac[idx & 255][1] = g & 0x3F; dac[idx & 255][2] = b & 0x3F;
  ega_writes++;
}
void ega_get_dac(int idx, uint8_t *rgb) { memcpy(rgb, dac[idx & 255], 3); }
void ega_set_palreg(int idx, uint8_t v) { attr[idx & 31] = v; ega_writes++; }
uint8_t ega_get_palreg(int idx) { return attr[idx & 31]; }
void ega_set_start(uint16_t start) {
  int flip = ega_start() != start;
  crtc[0x0C] = (uint8_t)(start >> 8); crtc[0x0D] = (uint8_t)start; ega_writes++;
  if (flip && !machine_sandbox) view_flip();
}

void ega_init(void) {
  for (int i = 0; i < 16; i++)
    expand4[i] = ((i & 1) ? 0xFFu : 0) | ((i & 2) ? 0xFF00u : 0) | ((i & 4) ? 0xFF0000u : 0) | ((i & 8) ? 0xFF000000u : 0);
  ega_set_mode(3, 1);
}

void ega_set_mode(int mode, int clear) {
  cur_mode = mode;
  view_reset();
  if (clear) memset(plane, 0, sizeof plane);
  latch = 0;
  memset(seq, 0, sizeof seq); memset(gc, 0, sizeof gc); memset(crtc, 0, sizeof crtc); memset(attr, 0, sizeof attr);
  seq[2] = 0x0F; seq[4] = 0x06;
  gc[5] = 0x00; gc[6] = 0x05; gc[7] = 0x0F; gc[8] = 0xFF;
  crtc[0x13] = 20;
  attr_ff = 0;
  // 200-line 16-colour modes: palette registers 0-7 then 10h-17h, and a colour table where bit 4 is "bright"
  for (int i = 0; i < 16; i++) attr[i] = (uint8_t)(i < 8 ? i : 0x10 + (i - 8));
  attr[0x10] = 0x01; attr[0x12] = 0x0F;
  for (int i = 0; i < 256; i++) {
    int c = (i & 7) | ((i & 0x10) ? 8 : 0);
    if (mode != 0x0D && mode != 0x0E) c = i & 15;
    memcpy(dac[i], ega16[c], 3);
  }
  ega_writes++;
}

uint8_t ega_read(uint32_t off) {
  off &= 0xFFFF;
  latch = plane[0][off] | (plane[1][off] << 8) | (plane[2][off] << 16) | ((uint32_t)plane[3][off] << 24);
  if (!(gc[5] & 0x08)) return (uint8_t)(latch >> (8 * (gc[4] & 3)));
  // read mode 1: a bit is 1 where the pixel matches the colour compare register (in the planes that count)
  uint32_t x = (latch ^ expand4[gc[2] & 15]) & expand4[gc[7] & 15];
  return (uint8_t)~((x | (x >> 8) | (x >> 16) | (x >> 24)) & 0xFF);
}

void ega_write(uint32_t off, uint8_t v) {
  off &= 0xFFFF;
  uint32_t d, bm;
  uint8_t touched = gc[8];             // the pixels of this byte the write can change
  unsigned rot = gc[3] & 7;
  switch (gc[5] & 3) {
    case 0: {
      uint8_t r = rot ? (uint8_t)((v >> rot) | (v << (8 - rot))) : v;
      uint32_t esr = expand4[gc[1] & 15];
      d = ((r * 0x01010101u) & ~esr) | (expand4[gc[0] & 15] & esr);
      bm = gc[8] * 0x01010101u;
      break;
    }
    case 1:
      d = latch; bm = 0xFFFFFFFFu; touched = 0xFF;
      goto store;
    case 2:
      d = expand4[v & 15];
      bm = gc[8] * 0x01010101u;
      break;
    default: {
      uint8_t r = rot ? (uint8_t)((v >> rot) | (v << (8 - rot))) : v;
      d = expand4[gc[0] & 15];
      bm = (uint32_t)(r & gc[8]) * 0x01010101u; touched = (uint8_t)(r & gc[8]);
      d = (d & bm) | (latch & ~bm);
      bm = 0xFFFFFFFFu;
      goto store;
    }
  }
  switch ((gc[3] >> 3) & 3) {
    case 1: d &= latch; break;
    case 2: d |= latch; break;
    case 3: d ^= latch; break;
  }
  d = (d & bm) | (latch & ~bm);
store:
  if (view_track && (seq[2] & 15)) view_note_write(off, touched);
  {
    uint8_t mm = seq[2];
    if (mm & 1) plane[0][off] = (uint8_t)d;
    if (mm & 2) plane[1][off] = (uint8_t)(d >> 8);
    if (mm & 4) plane[2][off] = (uint8_t)(d >> 16);
    if (mm & 8) plane[3][off] = (uint8_t)(d >> 24);
  }
  ega_writes++;
}

uint8_t ega_port_in(uint16_t port) {
  switch (port) {
    case 0x3C0: return attr_idx;
    case 0x3C1: return attr[attr_idx & 31];
    case 0x3C2: return 0x10;
    case 0x3C4: return seq_idx;
    case 0x3C5: return seq[seq_idx & 7];
    case 0x3C6: return dac_mask;
    case 0x3C7: return 0;
    case 0x3C8: return dac_w;
    case 0x3C9: { uint8_t v = dac[dac_r][dac_rsub]; if (++dac_rsub == 3) { dac_rsub = 0; dac_r++; } return v; }
    case 0x3CC: return misc_out;
    case 0x3CE: return gc_idx;
    case 0x3CF: return gc[gc_idx & 15];
    case 0x3D4: case 0x3B4: return crtc_idx;
    case 0x3D5: case 0x3B5: return crtc[crtc_idx & 63];
    case 0x3DA: case 0x3BA: {
      // retrace bits from the machine clock: 70 pictures a second, 449 lines each, 400 of them shown
      attr_ff = 0;
      double us = machine_ms() * 1000.0;
      double frame = 1000000.0 / 70.086;
      double pos = us - frame * (double)(uint64_t)(us / frame);
      double line = frame / 449.0;
      int ln = (int)(pos / line);
      double inl = pos - ln * line;
      uint8_t v = 0;
      if (ln >= 400) v |= 0x01;
      if (ln >= 412 && ln < 414) v |= 0x08;
      if (inl > line * 0.8) v |= 0x01;
      return v;
    }
  }
  log_once("egain", "screen card: port read not handled: %03X", port);
  return 0xFF;
}

void ega_port_out(uint16_t port, uint8_t v) {
  switch (port) {
    case 0x3C0:
      if (!attr_ff) attr_idx = v; else { attr[attr_idx & 31] = v; ega_writes++; }
      attr_ff = !attr_ff;
      return;
    case 0x3C2: misc_out = v; return;
    case 0x3C4: seq_idx = v; return;
    case 0x3C5: seq[seq_idx & 7] = v; return;
    case 0x3C6: dac_mask = v; return;
    case 0x3C7: dac_r = v; dac_rsub = 0; return;
    case 0x3C8: dac_w = v; dac_wsub = 0; return;
    case 0x3C9:
      dac[dac_w][dac_wsub] = v & 0x3F;
      if (++dac_wsub == 3) { dac_wsub = 0; dac_w++; }
      ega_writes++;
      return;
    case 0x3CE: gc_idx = v; return;
    case 0x3CF: gc[gc_idx & 15] = v; return;
    case 0x3D4: case 0x3B4: crtc_idx = v; return;
    case 0x3D5: case 0x3B5: {
      int flip = (crtc_idx == 0x0C || crtc_idx == 0x0D) && crtc[crtc_idx] != v;
      crtc[crtc_idx & 63] = v;
      ega_writes++;
      if (flip && !machine_sandbox) view_flip();
    }
      if (crtc_idx != 0x0C && crtc_idx != 0x0D && crtc_idx != 0x0E && crtc_idx != 0x0F) {
        char key[24];
        snprintf(key, sizeof key, "crtc%02X", crtc_idx);
        log_once(key, "screen card: controller register %02X set to %02X (only the start address is acted on)", crtc_idx, v);
      }
      return;
    case 0x3DA: case 0x3BA: return;
    case 0x3DF: case 0x3D8: case 0x3D9: case 0x3DE: return;   // Tandy / CGA ports: nothing there on a VGA
  }
  log_once("egaout", "screen card: port write not handled: %03X = %02X", port, v);
}

void ega_palette(uint32_t *pal) {
  for (int i = 0; i < 16; i++) {
    int idx;
    if (attr[0x10] & 0x80) idx = (attr[i] & 0x0F) | ((attr[0x14] & 0x0F) << 4);
    else idx = (attr[i] & 0x3F) | ((attr[0x14] & 0x0C) << 4);
    idx &= dac_mask;
    uint8_t *c = dac[idx];
    pal[i] = ((uint32_t)((c[0] << 2) | (c[0] >> 4)) << 16) | ((uint32_t)((c[1] << 2) | (c[1] >> 4)) << 8) | (uint32_t)((c[2] << 2) | (c[2] >> 4));
  }
}

// 320 x 200 picture, 0x00RRGGBB
void ega_render(uint32_t *out) {
  uint32_t pal[16];
  ega_palette(pal);
  if (cur_mode != 0x0D) {   // text and other modes: nothing to show yet
    for (int i = 0; i < 320 * 200; i++) out[i] = 0;
    return;
  }
  uint16_t start = (uint16_t)((crtc[0x0C] << 8) | crtc[0x0D]);
  int pitch = crtc[0x13] ? crtc[0x13] * 2 : 40;
  for (int y = 0; y < 200; y++) {
    uint16_t o = (uint16_t)(start + y * pitch);
    uint32_t *row = out + y * 320;
    for (int xb = 0; xb < 40; xb++, o++) {
      uint8_t p0 = plane[0][o], p1 = plane[1][o], p2 = plane[2][o], p3 = plane[3][o];
      for (int b = 7; b >= 0; b--)
        *row++ = pal[((p0 >> b) & 1) | (((p1 >> b) & 1) << 1) | (((p2 >> b) & 1) << 2) | (((p3 >> b) & 1) << 3)];
    }
  }
}
