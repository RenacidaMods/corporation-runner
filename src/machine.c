// The PC around the processor: I/O ports, interrupt controller, timer chip, keyboard, mouse, sound chip
// stand-ins, and the loop that runs the processor against the machine's clock.
#include "runner.h"
#include <stdarg.h>

int cycles_per_ms = 20000;   // instructions per machine millisecond (same idea as DOSBox's "cycles")
FILE *log_file;

// ---- logging ----
void logmsg(const char *fmt, ...) {
  va_list ap;
  if (!log_file) return;
  fprintf(log_file, "[%9.1f ms] ", machine_ms());
  va_start(ap, fmt);
  vfprintf(log_file, fmt, ap);
  va_end(ap);
  fputc('\n', log_file);
  fflush(log_file);
}
static char once_keys[256][24];
static int once_n;
void log_once(const char *key, const char *fmt, ...) {
  va_list ap;
  for (int i = 0; i < once_n; i++) if (!strcmp(once_keys[i], key)) return;
  if (once_n < 256) { strncpy(once_keys[once_n], key, 23); once_n++; }
  if (!log_file) return;
  fprintf(log_file, "[%9.1f ms] ", machine_ms());
  va_start(ap, fmt);
  vfprintf(log_file, fmt, ap);
  va_end(ap);
  fputc('\n', log_file);
  fflush(log_file);
}

double machine_ms(void) { return (double)cpu.cycles / cycles_per_ms; }

// ---- interrupt controller (8259, the first one only: timer and keyboard are all the game uses) ----
static uint8_t pic_irr, pic_isr, pic_imr;
void irq_raise(int irq) { pic_irr |= (uint8_t)(1 << irq); }
static int pic_pending(void) {
  uint8_t p = pic_irr & (uint8_t)~pic_imr;
  if (!p) return -1;
  for (int i = 0; i < 8; i++) {
    if (pic_isr & (1 << i)) return -1;   // an equal or higher priority interrupt is still being served
    if (p & (1 << i)) return i;
  }
  return -1;
}

// ---- timer chip (8253) ----
typedef struct {
  uint32_t reload;      // 1..65536
  uint8_t mode, access; // access: 1 low byte, 2 high byte, 3 low then high
  int wr_hi, rd_hi;
  uint16_t wr_latch;
  int latched; uint16_t latch;
  double start;         // cycle count when the current period began
} PitCh;
static PitCh pit[3];
static double next_irq0;
static double pit_period(int ch) { return pit[ch].reload * (cycles_per_ms * 1000.0 / 1193182.0); }
static uint16_t pit_count(int ch) {
  double per = pit_period(ch);
  double el = (double)cpu.cycles - pit[ch].start;
  double frac = el / per;
  frac -= (double)(uint64_t)frac;
  uint32_t c = pit[ch].reload - (uint32_t)(frac * pit[ch].reload);
  if (pit[ch].mode == 3) c &= ~1u;
  return (uint16_t)c;
}
static void pit_write(int ch, uint8_t v) {
  PitCh *p = &pit[ch];
  uint32_t val;
  if (p->access == 3) {
    if (!p->wr_hi) { p->wr_latch = v; p->wr_hi = 1; return; }
    val = p->wr_latch | (v << 8); p->wr_hi = 0;
  } else if (p->access == 2) val = v << 8;
  else val = v;
  if (!val) val = 65536;
  p->reload = val;
  p->start = (double)cpu.cycles;
  if (ch == 0) {
    next_irq0 = (double)cpu.cycles + pit_period(0);
    logmsg("timer: channel 0 reload %u (%.2f interrupts a second)", val, 1193182.0 / val);
  }
}
static uint8_t pit_read(int ch) {
  PitCh *p = &pit[ch];
  uint16_t c = p->latched ? p->latch : pit_count(ch);
  if (p->access == 3) {
    if (!p->rd_hi) { p->rd_hi = 1; return (uint8_t)c; }
    p->rd_hi = 0; p->latched = 0; return (uint8_t)(c >> 8);
  }
  p->latched = 0;
  return p->access == 2 ? (uint8_t)(c >> 8) : (uint8_t)c;
}

// ---- keyboard ----
static uint8_t kbd_queue[64];
static int kbd_head, kbd_tail;
static uint8_t kbd_data;
static double kbd_next;       // earliest cycle for the next key byte
static uint8_t port61;
void key_event(uint8_t sc, int down) {
  int n = (kbd_tail + 1) % 64;
  if (n == kbd_head) return;
  kbd_queue[kbd_tail] = down ? (sc & 0x7F) : (sc | 0x80);
  kbd_tail = n;
}
static void kbd_poll(void) {
  if (kbd_head == kbd_tail) return;
  if ((double)cpu.cycles < kbd_next) return;
  if ((pic_irr | pic_isr) & 2) return;      // the last key byte hasn't been dealt with yet
  kbd_data = kbd_queue[kbd_head];
  kbd_head = (kbd_head + 1) % 64;
  kbd_next = (double)cpu.cycles + cycles_per_ms * 2.0;
  irq_raise(1);
}

// ---- mouse (answers INT 33h; movement is in mickeys, the mouse's own units) ----
static int ms_dx, ms_dy;            // movement since the game last asked
static int ms_x = 320, ms_y = 100;  // driver's own pointer position
static int ms_buttons;
static int ms_press[2], ms_release[2];
static int ms_px[2], ms_py[2], ms_rx[2], ms_ry[2];
static int ms_minx = 0, ms_maxx = 639, ms_miny = 0, ms_maxy = 199;
void mouse_move(int dx, int dy) {
  ms_dx += dx; ms_dy += dy;
  ms_x += dx; ms_y += dy;
  if (ms_x < ms_minx) ms_x = ms_minx;
  if (ms_x > ms_maxx) ms_x = ms_maxx;
  if (ms_y < ms_miny) ms_y = ms_miny;
  if (ms_y > ms_maxy) ms_y = ms_maxy;
}
int mouse_pending_dx(void) { return ms_dx; }
int mouse_pending_dy(void) { return ms_dy; }
int mouse_right_held(void) { return (ms_buttons & 2) != 0; }
void mouse_button(int b, int down) {
  if (b < 0 || b > 1) return;
  if (down) { ms_buttons |= 1 << b; ms_press[b]++; ms_px[b] = ms_x; ms_py[b] = ms_y; }
  else { ms_buttons &= ~(1 << b); ms_release[b]++; ms_rx[b] = ms_x; ms_ry[b] = ms_y; }
}
void mouse_int33(void) {
  switch (cpu.r[AX]) {
    case 0x00: case 0x21:
      cpu.r[AX] = 0xFFFF; cpu.r[BX] = 2;
      ms_dx = ms_dy = 0; ms_x = 320; ms_y = 100;
      ms_minx = 0; ms_maxx = 639; ms_miny = 0; ms_maxy = 199;
      memset(ms_press, 0, sizeof ms_press); memset(ms_release, 0, sizeof ms_release);
      break;
    case 0x01: case 0x02: break;   // show / hide the driver's own pointer: the game draws its own
    case 0x03: cpu.r[BX] = (uint16_t)ms_buttons; cpu.r[CX] = (uint16_t)ms_x; cpu.r[DX] = (uint16_t)ms_y; break;
    case 0x04: ms_x = (int16_t)cpu.r[CX]; ms_y = (int16_t)cpu.r[DX]; break;
    case 0x05: {
      int b = cpu.r[BX] & 1;
      cpu.r[AX] = (uint16_t)ms_buttons; cpu.r[BX] = (uint16_t)ms_press[b];
      cpu.r[CX] = (uint16_t)ms_px[b]; cpu.r[DX] = (uint16_t)ms_py[b];
      ms_press[b] = 0;
      break;
    }
    case 0x06: {
      int b = cpu.r[BX] & 1;
      cpu.r[AX] = (uint16_t)ms_buttons; cpu.r[BX] = (uint16_t)ms_release[b];
      cpu.r[CX] = (uint16_t)ms_rx[b]; cpu.r[DX] = (uint16_t)ms_ry[b];
      ms_release[b] = 0;
      break;
    }
    case 0x07: ms_minx = (int16_t)cpu.r[CX]; ms_maxx = (int16_t)cpu.r[DX]; break;
    case 0x08: ms_miny = (int16_t)cpu.r[CX]; ms_maxy = (int16_t)cpu.r[DX]; break;
    case 0x0B: view_mouse_read(ms_dx, ms_buttons & 2); cpu.r[CX] = (uint16_t)ms_dx; cpu.r[DX] = (uint16_t)ms_dy; ms_dx = ms_dy = 0; break;
    case 0x0F: case 0x13: case 0x1A: case 0x1C: break;   // speed settings: ignored
    default: log_once("m33", "mouse: service AX=%04X not handled", cpu.r[AX]); break;
  }
}

// ---- AdLib (OPL2): the timer flags the game looks for when it checks the chip is there are answered
// here; the sound itself is made in sound.c ----
static uint8_t opl_idx, opl_status, opl_reg[256];
static uint64_t opl_writes;

int machine_sandbox;         // 1 while view.c borrows the machine: only the screen card may be touched; 2 = something else was tried
uint64_t sandbox_ports;
uint8_t port_in(uint16_t port) {
  if (machine_sandbox && !(port >= 0x3B0 && port <= 0x3DF)) { sandbox_ports++; return 0xFF; }
  switch (port) {
    case 0x20: return pic_irr;
    case 0x21: return pic_imr;
    case 0x40: case 0x41: case 0x42: return pit_read(port - 0x40);
    case 0x60: return kbd_data;
    case 0x61: port61 ^= 0x10; return (uint8_t)((port61 & 0x1F) | ((pit_count(2) & 0x8000) ? 0x20 : 0));
    case 0x64: return 0x14;
    case 0x201: return 0xFF;                 // no joystick
    case 0x330: case 0x331: return 0xFF;     // no MPU-401 (Roland MIDI) interface
    case 0x388: return opl_status;
    case 0x389: return 0xFF;
  }
  if (port >= 0x3B0 && port <= 0x3DF) return ega_port_in(port);
  log_once("pin", "port read not handled: %03X (first seen at %04X:%04X)", port, cpu.s[CS], cpu.ip);
  return 0xFF;
}

FILE *speaker_log;   // test aid: every write to the PC speaker's ports (42, 43, 61) as "ms port value"

void port_out(uint16_t port, uint8_t v) {
  if (machine_sandbox && !(port >= 0x3B0 && port <= 0x3DF)) { sandbox_ports++; return; }
  if (speaker_log && (port == 0x42 || port == 0x43 || port == 0x61)) fprintf(speaker_log, "%.2f %02X %02X\n", machine_ms(), port, v);
  switch (port) {
    case 0x20:
      if (v == 0x20) { for (int i = 0; i < 8; i++) if (pic_isr & (1 << i)) { pic_isr &= (uint8_t)~(1 << i); break; } }
      else if ((v & 0xF8) == 0x60) pic_isr &= (uint8_t)~(1 << (v & 7));
      return;
    case 0x21: pic_imr = v; return;
    case 0xA0: case 0xA1: return;
    case 0x40: case 0x41: case 0x42: pit_write(port - 0x40, v); return;
    case 0x43: {
      int ch = v >> 6;
      if (ch == 3) return;
      if (!(v & 0x30)) { pit[ch].latch = pit_count(ch); pit[ch].latched = 1; pit[ch].rd_hi = 0; return; }
      pit[ch].access = (v >> 4) & 3; pit[ch].mode = (v >> 1) & 7;
      if (pit[ch].mode > 5) pit[ch].mode &= 3;
      pit[ch].wr_hi = pit[ch].rd_hi = 0;
      return;
    }
    case 0x60: case 0x64: return;
    case 0x61: port61 = v; return;
    case 0x201: return;
    case 0x330: case 0x331: return;
    case 0x388: opl_idx = v; return;
    case 0x389:
      opl_reg[opl_idx] = v;
      opl_writes++;
      sound_opl_write(opl_idx, v);
      if (opl_idx == 4) {
        if (v & 0x80) opl_status = 0;                       // reset the timer flags
        else if ((v & 0x01) && !(v & 0x40)) opl_status = 0xC0;   // timer 1 started: report it as run out
        else if ((v & 0x02) && !(v & 0x20)) opl_status = 0xA0;
      }
      return;
  }
  if (port >= 0x3B0 && port <= 0x3DF) { ega_port_out(port, v); return; }
  log_once("pout", "port write not handled: %03X = %02X (first seen at %04X:%04X)", port, v, cpu.s[CS], cpu.ip);
}

// ---- the stubs at F000 that hand interrupts to the stand-in services ----
void set_stack_flag(uint16_t flag, int on) {
  uint32_t a = lin(cpu.s[SS], (uint16_t)(cpu.r[SP] + 4));
  uint16_t f = rw(a);
  if (on) f |= flag; else f &= (uint16_t)~flag;
  ww(a, f);
}

void host_int(uint8_t n) {
  if (machine_sandbox) { machine_sandbox = 2; return; }
  switch (n) {
    case 0x08: {  // default timer tick: count it in the BIOS data area
      uint32_t t = mem[0x46C] | (mem[0x46D] << 8) | (mem[0x46E] << 16) | ((uint32_t)mem[0x46F] << 24);
      t++;
      mem[0x46C] = (uint8_t)t; mem[0x46D] = (uint8_t)(t >> 8); mem[0x46E] = (uint8_t)(t >> 16); mem[0x46F] = (uint8_t)(t >> 24);
      break;
    }
    case 0x09: bios_key_from_irq(); break;
    case 0x10: bios_int10(); break;
    case 0x11: cpu.r[AX] = (uint16_t)(mem[0x410] | (mem[0x411] << 8)); break;
    case 0x12: cpu.r[AX] = 640; break;
    case 0x15: AH = 0x86; set_stack_flag(F_C, 1); break;
    case 0x16: bios_int16(); break;
    case 0x1A:
      if (AH == 0) { cpu.r[DX] = (uint16_t)(mem[0x46C] | (mem[0x46D] << 8)); cpu.r[CX] = (uint16_t)(mem[0x46E] | (mem[0x46F] << 8)); AL = 0; }
      else set_stack_flag(F_C, 1);
      break;
    case 0x1C: case 0x23: case 0x24: case 0x28: break;
    case 0x20: cpu.running = 0; cpu.exit_code = 0; logmsg("program ended (INT 20h)"); break;
    case 0x21: dos_int21(); break;
    case 0x2F: break;
    case 0x33: mouse_int33(); break;
    case 0x00: logmsg("divide error at %04X:%04X", rw(lin(cpu.s[SS], (uint16_t)(cpu.r[SP] + 2))), rw(lin(cpu.s[SS], cpu.r[SP]))); cpu_fault("divide error"); break;
    default:
      { char k[24]; snprintf(k, sizeof k, "int%02X", n); log_once(k, "interrupt %02Xh not handled (AX=%04X)", n, cpu.r[AX]); }
      break;
  }
}

static void put_stub(uint16_t off, const uint8_t *code, int len) { memcpy(&mem[0xF0000 + off], code, len); }

void machine_init(void) {
  memset(mem, 0, sizeof mem);
  // every interrupt starts out pointing at "F1 nn, IRET" in the BIOS area
  for (int n = 0; n < 256; n++) {
    uint16_t off = (uint16_t)(0x100 + n * 4);
    uint8_t stub[4] = { 0xF1, (uint8_t)n, 0xCF, 0x90 };
    put_stub(off, stub, 4);
    mem[n * 4] = (uint8_t)off; mem[n * 4 + 1] = (uint8_t)(off >> 8); mem[n * 4 + 2] = 0x00; mem[n * 4 + 3] = 0xF0;
  }
  // timer tick: count, call INT 1Ch, tell the interrupt controller it's done
  static const uint8_t int8[] = { 0xF1, 0x08, 0xCD, 0x1C, 0x50, 0xB0, 0x20, 0xE6, 0x20, 0x58, 0xCF };
  put_stub(0x600, int8, sizeof int8);
  mem[8 * 4] = 0x00; mem[8 * 4 + 1] = 0x06;
  // keyboard: read the key, tell the interrupt controller it's done
  static const uint8_t int9[] = { 0xF1, 0x09, 0x50, 0xB0, 0x20, 0xE6, 0x20, 0x58, 0xCF };
  put_stub(0x620, int9, sizeof int9);
  mem[9 * 4] = 0x20; mem[9 * 4 + 1] = 0x06;
  // BIOS data area
  mem[0x410] = 0x21; mem[0x411] = 0x00;      // equipment: EGA/VGA, one floppy
  mem[0x413] = 0x80; mem[0x414] = 0x02;      // 640 KB
  mem[0x449] = 3; mem[0x44A] = 80;
  mem[0x463] = 0xD4; mem[0x464] = 0x03;      // video controller port
  mem[0x484] = 24; mem[0x485] = 16; mem[0x487] = 0x60;
  mem[0xFFFFE] = 0xFC;                        // model byte: AT
  memcpy(&mem[0xFFFF5], "01/01/92", 8);

  pic_irr = pic_isr = 0; pic_imr = 0xB8;      // timer, keyboard and floppy open, like a plain DOS PC
  for (int i = 0; i < 3; i++) { pit[i].reload = 65536; pit[i].mode = 3; pit[i].access = 3; pit[i].start = 0; }
  next_irq0 = pit_period(0);
  kbd_head = kbd_tail = 0;
  ega_init();
}

// Where the game sits waiting for its clock tick (a two-instruction loop on a word its timer routine sets): no need to
// run those instructions one by one. When the processor is there, with interrupts on and the word still 0, the clock is
// moved straight on to the next timer interrupt. Set by view.c once it has checked the game's bytes there.
uint32_t machine_idle_lin;
uint16_t machine_idle_word;
uint64_t machine_idle_skipped;
void machine_run(uint64_t until) {
  while (cpu.running && cpu.cycles < until) {
    if ((double)cpu.cycles >= next_irq0) {
      irq_raise(0);
      next_irq0 += pit_period(0);
      if (next_irq0 < (double)cpu.cycles) next_irq0 = (double)cpu.cycles + pit_period(0);
    }
    kbd_poll();
    // run a short burst between checks of the timer and keyboard
    uint64_t burst = cpu.cycles + 64;
    if (burst > until) burst = until;
    if ((double)burst > next_irq0) burst = (uint64_t)next_irq0 + 1;
    do {
      if (cpu.int_delay) cpu.int_delay = 0;
      else if ((cpu.fl & F_I) && (pic_irr & ~pic_imr)) {
        int irq = pic_pending();
        if (irq >= 0) {
          pic_irr &= (uint8_t)~(1 << irq);
          pic_isr |= (uint8_t)(1 << irq);
          cpu_interrupt(8 + irq);
        }
      }
      if (cpu.halted) { cpu.cycles = burst; break; }
      if (machine_idle_lin && (((uint32_t)cpu.s[CS] << 4) + cpu.ip) == machine_idle_lin && (cpu.fl & F_I) && !(pic_irr & ~pic_imr) &&
          !rw(lin(cpu.s[DS], machine_idle_word))) {
        uint64_t to = (uint64_t)next_irq0 + 1;
        if (to > until) to = until;
        if (to > cpu.cycles) { machine_idle_skipped += to - cpu.cycles; cpu.cycles = to; }
        break;
      }
      cpu_step();
    } while (cpu.running && cpu.cycles < burst);
  }
}
