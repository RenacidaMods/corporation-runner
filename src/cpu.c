// The processor: an 8086/80186 instruction interpreter (real mode only).
// Behaviour follows a 386 in real mode where the chips differ (shift counts masked to 5 bits, PUSH SP
// pushes the old value), because DOSBox is the reference the runner is checked against.
#include "runner.h"

CPU cpu;
uint8_t mem[0x110000];

static int seg_ovr;      // segment override for this instruction, or -1
static int rep_mode;     // 0 none, 1 REP/REPE (F3), 2 REPNE (F2)
static uint8_t partab[256];
static int m_mod, m_reg, m_rm;
static int ea_seg;
static uint16_t ea_off;

#define TRACE_N 64
static uint32_t trace_buf[TRACE_N];
static unsigned trace_pos;

static inline uint8_t mr8(int seg, uint16_t off) { return rb(((uint32_t)cpu.s[seg] << 4) + off); }
static inline uint16_t mr16(int seg, uint16_t off) { return (uint16_t)(mr8(seg, off) | (mr8(seg, (uint16_t)(off + 1)) << 8)); }
static inline void mw8(int seg, uint16_t off, uint8_t v) { wb(((uint32_t)cpu.s[seg] << 4) + off, v); }
static inline void mw16(int seg, uint16_t off, uint16_t v) { mw8(seg, off, (uint8_t)v); mw8(seg, (uint16_t)(off + 1), (uint8_t)(v >> 8)); }
static inline uint8_t f8(void) { return mem[((uint32_t)cpu.s[CS] << 4) + cpu.ip++]; }
static inline uint16_t f16(void) { uint16_t lo = f8(); return (uint16_t)(lo | (f8() << 8)); }
static inline void push(uint16_t v) { cpu.r[SP] -= 2; mw16(SS, cpu.r[SP], v); }
static inline uint16_t pop(void) { uint16_t v = mr16(SS, cpu.r[SP]); cpu.r[SP] += 2; return v; }

#define SETF(f, c) do { if (c) cpu.fl |= (f); else cpu.fl &= (uint16_t)~(f); } while (0)
static inline void szp8(uint8_t r) {
  cpu.fl &= (uint16_t)~(F_S | F_Z | F_P);
  if (!r) cpu.fl |= F_Z;
  if (r & 0x80) cpu.fl |= F_S;
  if (partab[r]) cpu.fl |= F_P;
}
static inline void szp16(uint16_t r) {
  cpu.fl &= (uint16_t)~(F_S | F_Z | F_P);
  if (!r) cpu.fl |= F_Z;
  if (r & 0x8000) cpu.fl |= F_S;
  if (partab[r & 0xFF]) cpu.fl |= F_P;
}

void cpu_init(void) {
  memset(&cpu, 0, sizeof cpu);
  for (int i = 0; i < 256; i++) {
    int n = 0;
    for (int b = 0; b < 8; b++) n += (i >> b) & 1;
    partab[i] = (uint8_t)!(n & 1);
  }
  cpu.fl = 0x0002 | F_I;
  cpu.running = 1;
}

void cpu_dump_trace(FILE *f) {
  fprintf(f, "last instructions (oldest first):");
  for (unsigned i = 0; i < TRACE_N; i++) {
    uint32_t t = trace_buf[(trace_pos + i) % TRACE_N];
    if (i % 8 == 0) fprintf(f, "\n ");
    fprintf(f, " %04X:%04X", t >> 16, t & 0xFFFF);
  }
  fprintf(f, "\nAX=%04X BX=%04X CX=%04X DX=%04X SI=%04X DI=%04X BP=%04X SP=%04X\n", cpu.r[AX], cpu.r[BX], cpu.r[CX],
          cpu.r[DX], cpu.r[SI], cpu.r[DI], cpu.r[BP], cpu.r[SP]);
  fprintf(f, "DS=%04X ES=%04X SS=%04X CS=%04X IP=%04X FL=%04X cycles=%llu\n", cpu.s[DS], cpu.s[ES], cpu.s[SS], cpu.s[CS],
          cpu.ip, cpu.fl, (unsigned long long)cpu.cycles);
}

void cpu_fault(const char *why) {
  uint32_t t = trace_buf[(trace_pos + TRACE_N - 1) % TRACE_N];
  uint32_t a = ((t >> 16) << 4) + (t & 0xFFFF);
  logmsg("FAULT: %s at %04X:%04X, bytes %02X %02X %02X %02X %02X %02X", why, t >> 16, t & 0xFFFF, mem[a], mem[a + 1],
         mem[a + 2], mem[a + 3], mem[a + 4], mem[a + 5]);
  if (log_file) cpu_dump_trace(log_file);
  cpu.running = 0;
  cpu.exit_code = 255;
}

void cpu_interrupt(int n) {
  push(cpu.fl);
  push(cpu.s[CS]);
  push(cpu.ip);
  cpu.fl &= (uint16_t)~(F_I | F_T);
  cpu.ip = (uint16_t)(mem[n * 4] | (mem[n * 4 + 1] << 8));
  cpu.s[CS] = (uint16_t)(mem[n * 4 + 2] | (mem[n * 4 + 3] << 8));
  cpu.halted = 0;
}

static void decode_modrm(void) {
  uint8_t m = f8();
  m_mod = m >> 6;
  m_reg = (m >> 3) & 7;
  m_rm = m & 7;
  if (m_mod == 3) return;
  uint16_t off = 0;
  int defseg = DS;
  switch (m_rm) {
    case 0: off = cpu.r[BX] + cpu.r[SI]; break;
    case 1: off = cpu.r[BX] + cpu.r[DI]; break;
    case 2: off = cpu.r[BP] + cpu.r[SI]; defseg = SS; break;
    case 3: off = cpu.r[BP] + cpu.r[DI]; defseg = SS; break;
    case 4: off = cpu.r[SI]; break;
    case 5: off = cpu.r[DI]; break;
    case 6: if (m_mod == 0) off = f16(); else { off = cpu.r[BP]; defseg = SS; } break;
    case 7: off = cpu.r[BX]; break;
  }
  if (m_mod == 1) off += (uint16_t)(int16_t)(int8_t)f8();
  else if (m_mod == 2) off += f16();
  ea_off = off;
  ea_seg = seg_ovr >= 0 ? seg_ovr : defseg;
}
static inline uint8_t rm8r(void) { return m_mod == 3 ? *reg8(m_rm) : mr8(ea_seg, ea_off); }
static inline void rm8w(uint8_t v) { if (m_mod == 3) *reg8(m_rm) = v; else mw8(ea_seg, ea_off, v); }
static inline uint16_t rm16r(void) { return m_mod == 3 ? cpu.r[m_rm] : mr16(ea_seg, ea_off); }
static inline void rm16w(uint16_t v) { if (m_mod == 3) cpu.r[m_rm] = v; else mw16(ea_seg, ea_off, v); }

// ---- arithmetic ----
static uint8_t alu8(int op, uint8_t a, uint8_t b) {
  unsigned r;
  switch (op) {
    case 0: r = a + b; goto addf;
    case 2: r = a + b + (cpu.fl & 1);
    addf:
      SETF(F_C, r > 0xFF); SETF(F_A, (a ^ b ^ r) & 0x10); SETF(F_O, (~(a ^ b)) & (a ^ r) & 0x80);
      szp8((uint8_t)r); return (uint8_t)r;
    case 3: r = a - b - (cpu.fl & 1); goto subf;
    case 5: case 7: r = a - b;
    subf:
      SETF(F_C, r & 0x100); SETF(F_A, (a ^ b ^ r) & 0x10); SETF(F_O, (a ^ b) & (a ^ r) & 0x80);
      szp8((uint8_t)r); return (uint8_t)r;
    case 1: r = a | b; break;
    case 4: r = a & b; break;
    default: r = a ^ b; break;
  }
  cpu.fl &= (uint16_t)~(F_C | F_O | F_A);
  szp8((uint8_t)r);
  return (uint8_t)r;
}
static uint16_t alu16(int op, uint16_t a, uint16_t b) {
  unsigned r;
  switch (op) {
    case 0: r = a + b; goto addf;
    case 2: r = a + b + (cpu.fl & 1);
    addf:
      SETF(F_C, r > 0xFFFF); SETF(F_A, (a ^ b ^ r) & 0x10); SETF(F_O, (~(a ^ b)) & (a ^ r) & 0x8000);
      szp16((uint16_t)r); return (uint16_t)r;
    case 3: r = a - b - (cpu.fl & 1); goto subf;
    case 5: case 7: r = a - b;
    subf:
      SETF(F_C, r & 0x10000); SETF(F_A, (a ^ b ^ r) & 0x10); SETF(F_O, (a ^ b) & (a ^ r) & 0x8000);
      szp16((uint16_t)r); return (uint16_t)r;
    case 1: r = a | b; break;
    case 4: r = a & b; break;
    default: r = a ^ b; break;
  }
  cpu.fl &= (uint16_t)~(F_C | F_O | F_A);
  szp16((uint16_t)r);
  return (uint16_t)r;
}
static uint8_t inc8(uint8_t a) { uint8_t r = a + 1; SETF(F_A, (a ^ r) & 0x10); SETF(F_O, r == 0x80); szp8(r); return r; }
static uint8_t dec8(uint8_t a) { uint8_t r = a - 1; SETF(F_A, (a ^ r) & 0x10); SETF(F_O, r == 0x7F); szp8(r); return r; }
static uint16_t inc16(uint16_t a) { uint16_t r = a + 1; SETF(F_A, (a ^ r) & 0x10); SETF(F_O, r == 0x8000); szp16(r); return r; }
static uint16_t dec16(uint16_t a) { uint16_t r = a - 1; SETF(F_A, (a ^ r) & 0x10); SETF(F_O, r == 0x7FFF); szp16(r); return r; }

static uint8_t shift8(int op, uint8_t v, unsigned cnt) {
  cnt &= 0x1F;
  if (!cnt) return v;
  unsigned c, r = v;
  int cf = cpu.fl & 1;
  switch (op) {
    case 0: c = cnt & 7; r = (uint8_t)((v << c) | (v >> (8 - c))); cf = r & 1;
      SETF(F_C, cf); SETF(F_O, ((r >> 7) & 1) ^ cf); return (uint8_t)r;
    case 1: c = cnt & 7; r = (uint8_t)((v >> c) | (v << (8 - c))); cf = (r >> 7) & 1;
      SETF(F_C, cf); SETF(F_O, ((r >> 7) ^ (r >> 6)) & 1); return (uint8_t)r;
    case 2: c = cnt % 9;
      for (unsigned i = 0; i < c; i++) { int nc = (r >> 7) & 1; r = ((r << 1) | cf) & 0xFF; cf = nc; }
      SETF(F_C, cf); SETF(F_O, ((r >> 7) & 1) ^ cf); return (uint8_t)r;
    case 3: c = cnt % 9;
      for (unsigned i = 0; i < c; i++) { int nc = r & 1; r = (r >> 1) | (cf << 7); cf = nc; }
      SETF(F_C, cf); SETF(F_O, ((r >> 7) ^ (r >> 6)) & 1); return (uint8_t)r;
    case 4: case 6:
      if (cnt > 8) { r = 0; cf = 0; } else { cf = (v >> (8 - cnt)) & 1; r = (v << cnt) & 0xFF; }
      SETF(F_C, cf); SETF(F_O, ((r >> 7) & 1) ^ cf); szp8((uint8_t)r); return (uint8_t)r;
    case 5:
      if (cnt > 8) { r = 0; cf = 0; } else { cf = (v >> (cnt - 1)) & 1; r = v >> cnt; }
      SETF(F_C, cf); SETF(F_O, cnt == 1 && (v & 0x80)); szp8((uint8_t)r); return (uint8_t)r;
    default:
      if (cnt >= 8) { r = (v & 0x80) ? 0xFF : 0; cf = (v >> 7) & 1; }
      else { cf = (v >> (cnt - 1)) & 1; r = (uint8_t)((int8_t)v >> cnt); }
      SETF(F_C, cf); SETF(F_O, 0); szp8((uint8_t)r); return (uint8_t)r;
  }
}
static uint16_t shift16(int op, uint16_t v, unsigned cnt) {
  cnt &= 0x1F;
  if (!cnt) return v;
  unsigned c, r = v;
  int cf = cpu.fl & 1;
  switch (op) {
    case 0: c = cnt & 15; r = (uint16_t)((v << c) | (v >> (16 - c))); cf = r & 1;
      SETF(F_C, cf); SETF(F_O, ((r >> 15) & 1) ^ cf); return (uint16_t)r;
    case 1: c = cnt & 15; r = (uint16_t)((v >> c) | (v << (16 - c))); cf = (r >> 15) & 1;
      SETF(F_C, cf); SETF(F_O, ((r >> 15) ^ (r >> 14)) & 1); return (uint16_t)r;
    case 2: c = cnt % 17;
      for (unsigned i = 0; i < c; i++) { int nc = (r >> 15) & 1; r = ((r << 1) | cf) & 0xFFFF; cf = nc; }
      SETF(F_C, cf); SETF(F_O, ((r >> 15) & 1) ^ cf); return (uint16_t)r;
    case 3: c = cnt % 17;
      for (unsigned i = 0; i < c; i++) { int nc = r & 1; r = (r >> 1) | (cf << 15); cf = nc; }
      SETF(F_C, cf); SETF(F_O, ((r >> 15) ^ (r >> 14)) & 1); return (uint16_t)r;
    case 4: case 6:
      if (cnt > 16) { r = 0; cf = 0; } else { cf = (v >> (16 - cnt)) & 1; r = ((unsigned)v << cnt) & 0xFFFF; }
      SETF(F_C, cf); SETF(F_O, ((r >> 15) & 1) ^ cf); szp16((uint16_t)r); return (uint16_t)r;
    case 5:
      if (cnt > 16) { r = 0; cf = 0; } else { cf = (v >> (cnt - 1)) & 1; r = v >> cnt; }
      SETF(F_C, cf); SETF(F_O, cnt == 1 && (v & 0x8000)); szp16((uint16_t)r); return (uint16_t)r;
    default:
      if (cnt >= 16) { r = (v & 0x8000) ? 0xFFFF : 0; cf = (v >> 15) & 1; }
      else { cf = (v >> (cnt - 1)) & 1; r = (uint16_t)((int16_t)v >> cnt); }
      SETF(F_C, cf); SETF(F_O, 0); szp16((uint16_t)r); return (uint16_t)r;
  }
}

static int cond(int c) {
  int f = cpu.fl, r;
  switch (c >> 1) {
    case 0: r = f & F_O; break;
    case 1: r = f & F_C; break;
    case 2: r = f & F_Z; break;
    case 3: r = f & (F_C | F_Z); break;
    case 4: r = f & F_S; break;
    case 5: r = f & F_P; break;
    case 6: r = !(f & F_S) != !(f & F_O); break;
    default: r = (f & F_Z) || (!(f & F_S) != !(f & F_O)); break;
  }
  return (c & 1) ? !r : !!r;
}

static void div_fault(uint16_t start_ip) { cpu.ip = start_ip; cpu_interrupt(0); }

static void grp3_8(uint16_t start_ip) {
  uint8_t v = rm8r();
  switch (m_reg) {
    case 0: case 1: alu8(4, v, f8()); break;
    case 2: rm8w((uint8_t)~v); break;
    case 3: rm8w(alu8(5, 0, v)); SETF(F_C, v != 0); break;
    case 4: { unsigned r = (unsigned)AL * v; cpu.r[AX] = (uint16_t)r; SETF(F_C | F_O, r & 0xFF00); break; }
    case 5: { int r = (int8_t)AL * (int8_t)v; cpu.r[AX] = (uint16_t)r; SETF(F_C | F_O, r != (int8_t)r); break; }
    case 6: {
      if (!v) { div_fault(start_ip); break; }
      unsigned q = cpu.r[AX] / v, rem = cpu.r[AX] % v;
      if (q > 0xFF) { div_fault(start_ip); break; }
      AL = (uint8_t)q; AH = (uint8_t)rem; break;
    }
    default: {
      if (!v) { div_fault(start_ip); break; }
      int n = (int16_t)cpu.r[AX], d = (int8_t)v, q = n / d, rem = n % d;
      if (q > 127 || q < -128) { div_fault(start_ip); break; }
      AL = (uint8_t)q; AH = (uint8_t)rem; break;
    }
  }
}
static void grp3_16(uint16_t start_ip) {
  uint16_t v = rm16r();
  switch (m_reg) {
    case 0: case 1: alu16(4, v, f16()); break;
    case 2: rm16w((uint16_t)~v); break;
    case 3: rm16w(alu16(5, 0, v)); SETF(F_C, v != 0); break;
    case 4: { uint32_t r = (uint32_t)cpu.r[AX] * v; cpu.r[AX] = (uint16_t)r; cpu.r[DX] = (uint16_t)(r >> 16); SETF(F_C | F_O, cpu.r[DX]); break; }
    case 5: { int32_t r = (int16_t)cpu.r[AX] * (int16_t)v; cpu.r[AX] = (uint16_t)r; cpu.r[DX] = (uint16_t)((uint32_t)r >> 16); SETF(F_C | F_O, r != (int16_t)r); break; }
    case 6: {
      if (!v) { div_fault(start_ip); break; }
      uint32_t n = ((uint32_t)cpu.r[DX] << 16) | cpu.r[AX], q = n / v, rem = n % v;
      if (q > 0xFFFF) { div_fault(start_ip); break; }
      cpu.r[AX] = (uint16_t)q; cpu.r[DX] = (uint16_t)rem; break;
    }
    default: {
      if (!v) { div_fault(start_ip); break; }
      int32_t n = (int32_t)(((uint32_t)cpu.r[DX] << 16) | cpu.r[AX]), d = (int16_t)v;
      if (n == INT32_MIN && d == -1) { div_fault(start_ip); break; }
      int32_t q = n / d, rem = n % d;
      if (q > 32767 || q < -32768) { div_fault(start_ip); break; }
      cpu.r[AX] = (uint16_t)q; cpu.r[DX] = (uint16_t)rem; break;
    }
  }
}

static inline int src_seg(void) { return seg_ovr >= 0 ? seg_ovr : DS; }

// string instructions, one step each; flags hold the compare results
static void str_op(uint8_t opc) {
  int d = (cpu.fl & F_D) ? -1 : 1;
  switch (opc) {
    case 0xA4: mw8(ES, cpu.r[DI], mr8(src_seg(), cpu.r[SI])); cpu.r[SI] += d; cpu.r[DI] += d; break;
    case 0xA5: mw16(ES, cpu.r[DI], mr16(src_seg(), cpu.r[SI])); cpu.r[SI] += 2 * d; cpu.r[DI] += 2 * d; break;
    case 0xA6: alu8(7, mr8(src_seg(), cpu.r[SI]), mr8(ES, cpu.r[DI])); cpu.r[SI] += d; cpu.r[DI] += d; break;
    case 0xA7: alu16(7, mr16(src_seg(), cpu.r[SI]), mr16(ES, cpu.r[DI])); cpu.r[SI] += 2 * d; cpu.r[DI] += 2 * d; break;
    case 0xAA: mw8(ES, cpu.r[DI], AL); cpu.r[DI] += d; break;
    case 0xAB: mw16(ES, cpu.r[DI], cpu.r[AX]); cpu.r[DI] += 2 * d; break;
    case 0xAC: AL = mr8(src_seg(), cpu.r[SI]); cpu.r[SI] += d; break;
    case 0xAD: cpu.r[AX] = mr16(src_seg(), cpu.r[SI]); cpu.r[SI] += 2 * d; break;
    case 0xAE: alu8(7, AL, mr8(ES, cpu.r[DI])); cpu.r[DI] += d; break;
    case 0xAF: alu16(7, cpu.r[AX], mr16(ES, cpu.r[DI])); cpu.r[DI] += 2 * d; break;
    case 0x6E: port_out(cpu.r[DX], mr8(src_seg(), cpu.r[SI])); cpu.r[SI] += d; break;
    case 0x6F: { uint16_t v = mr16(src_seg(), cpu.r[SI]); port_out(cpu.r[DX], (uint8_t)v); port_out(cpu.r[DX] + 1, (uint8_t)(v >> 8)); cpu.r[SI] += 2 * d; break; }
    case 0x6C: mw8(ES, cpu.r[DI], port_in(cpu.r[DX])); cpu.r[DI] += d; break;
    case 0x6D: mw8(ES, cpu.r[DI], port_in(cpu.r[DX])); mw8(ES, cpu.r[DI] + 1, port_in(cpu.r[DX] + 1)); cpu.r[DI] += 2 * d; break;
  }
}
static void string_instr(uint8_t opc) {
  if (!rep_mode) { str_op(opc); return; }
  int compares = (opc == 0xA6 || opc == 0xA7 || opc == 0xAE || opc == 0xAF);
  while (cpu.r[CX]) {
    str_op(opc);
    cpu.r[CX]--;
    cpu.cycles++;
    if (compares) {
      if (rep_mode == 1 && !(cpu.fl & F_Z)) break;
      if (rep_mode == 2 && (cpu.fl & F_Z)) break;
    }
  }
}

// Test aid: log every time the program moves into one segment from outside it (for example the game
// calling its sound driver), with the registers and where it came from.
uint16_t cpu_watch_seg = 0, cpu_watch_skip_ip = 0xFFFF;
// A place in the program the runner wants to know about (the hit cue uses it for the damage routine),
// as a linear address, and a second one that is only logged (test aid).
// Places in the program the runner wants to be told about (the hit cue's damage routine, the view's
// drawing routines): a byte for every address says which hook, if any, belongs there.
uint32_t cpu_watch_lin = 0xFFFFFFFF;
static uint8_t hook_at[0x100000];
static void (*hook_fn[200])(void);
static int hook_n;
void cpu_add_hook(uint32_t lin_addr, void (*fn)(void)) {
  if (lin_addr >= 0x100000 || hook_at[lin_addr] || hook_n >= 199) return;
  hook_fn[++hook_n] = fn;
  hook_at[lin_addr] = (uint8_t)hook_n;
}
static uint16_t watch_last_cs, watch_last_ip;

void cpu_step(void) {
  uint32_t here = ((uint32_t)cpu.s[CS] << 4) + cpu.ip;
  if (prof_on) prof_step(here);
  if (hook_at[here & 0xFFFFF]) hook_fn[hook_at[here & 0xFFFFF]]();
  if (here == cpu_watch_lin)
    logmsg("watch: reached %04X:%04X at %.0f ms  AX=%04X BX=%04X CX=%04X DX=%04X DS=%04X", cpu.s[CS], cpu.ip, machine_ms(),
           cpu.r[0], cpu.r[3], cpu.r[1], cpu.r[2], cpu.s[DS]);
  if (cpu_watch_seg) {
    if (cpu.s[CS] == cpu_watch_seg && watch_last_cs != cpu_watch_seg && cpu.ip != cpu_watch_skip_ip)
      logmsg("watch: %04X:%04X entered from %04X:%04X at %.0f ms  AX=%04X BX=%04X CX=%04X DX=%04X SI=%04X DI=%04X DS=%04X ES=%04X",
             cpu.s[CS], cpu.ip, watch_last_cs, watch_last_ip, machine_ms(),
             cpu.r[0], cpu.r[3], cpu.r[1], cpu.r[2], cpu.r[6], cpu.r[7], cpu.s[DS], cpu.s[ES]);
    watch_last_cs = cpu.s[CS]; watch_last_ip = cpu.ip;
  }
  seg_ovr = -1;
  rep_mode = 0;
  uint16_t start_ip = cpu.ip;
  trace_buf[trace_pos++ % TRACE_N] = ((uint32_t)cpu.s[CS] << 16) | cpu.ip;
  if (trace_pos >= TRACE_N * 2) trace_pos -= TRACE_N;
  cpu.cycles++;
  uint8_t opc;
  for (;;) {
    opc = f8();
    if (opc == 0x26) { seg_ovr = ES; continue; }
    if (opc == 0x2E) { seg_ovr = CS; continue; }
    if (opc == 0x36) { seg_ovr = SS; continue; }
    if (opc == 0x3E) { seg_ovr = DS; continue; }
    if (opc == 0xF0) continue;
    if (opc == 0xF2) { rep_mode = 2; continue; }
    if (opc == 0xF3) { rep_mode = 1; continue; }
    break;
  }

  if (opc < 0x40 && (opc & 7) < 6) {
    int op = opc >> 3;
    switch (opc & 7) {
      case 0: { decode_modrm(); uint8_t r = alu8(op, rm8r(), *reg8(m_reg)); if (op != 7) rm8w(r); break; }
      case 1: { decode_modrm(); uint16_t r = alu16(op, rm16r(), cpu.r[m_reg]); if (op != 7) rm16w(r); break; }
      case 2: { decode_modrm(); uint8_t r = alu8(op, *reg8(m_reg), rm8r()); if (op != 7) *reg8(m_reg) = r; break; }
      case 3: { decode_modrm(); uint16_t r = alu16(op, cpu.r[m_reg], rm16r()); if (op != 7) cpu.r[m_reg] = r; break; }
      case 4: { uint8_t r = alu8(op, AL, f8()); if (op != 7) AL = r; break; }
      default: { uint16_t r = alu16(op, cpu.r[AX], f16()); if (op != 7) cpu.r[AX] = r; break; }
    }
    return;
  }

  switch (opc) {
    case 0x06: push(cpu.s[ES]); break;
    case 0x07: cpu.s[ES] = pop(); break;
    case 0x0E: push(cpu.s[CS]); break;
    case 0x16: push(cpu.s[SS]); break;
    case 0x17: cpu.s[SS] = pop(); cpu.int_delay = 1; break;
    case 0x1E: push(cpu.s[DS]); break;
    case 0x1F: cpu.s[DS] = pop(); break;
    case 0x27: {  // DAA
      uint8_t al = AL; int cf = cpu.fl & 1;
      if ((al & 0x0F) > 9 || (cpu.fl & F_A)) { AL += 6; cpu.fl |= F_A; } else cpu.fl &= (uint16_t)~F_A;
      if (al > 0x99 || cf) { AL += 0x60; cpu.fl |= F_C; } else cpu.fl &= (uint16_t)~F_C;
      szp8(AL); break;
    }
    case 0x2F: {  // DAS
      uint8_t al = AL; int cf = cpu.fl & 1;
      if ((al & 0x0F) > 9 || (cpu.fl & F_A)) { AL -= 6; cpu.fl |= F_A; } else cpu.fl &= (uint16_t)~F_A;
      if (al > 0x99 || cf) { AL -= 0x60; cpu.fl |= F_C; } else cpu.fl &= (uint16_t)~F_C;
      szp8(AL); break;
    }
    case 0x37:  // AAA
      if ((AL & 0x0F) > 9 || (cpu.fl & F_A)) { cpu.r[AX] += 0x106; cpu.fl |= F_A | F_C; } else cpu.fl &= (uint16_t)~(F_A | F_C);
      AL &= 0x0F; break;
    case 0x3F:  // AAS
      if ((AL & 0x0F) > 9 || (cpu.fl & F_A)) { cpu.r[AX] -= 6; AH -= 1; cpu.fl |= F_A | F_C; } else cpu.fl &= (uint16_t)~(F_A | F_C);
      AL &= 0x0F; break;

    case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
      cpu.r[opc & 7] = inc16(cpu.r[opc & 7]); break;
    case 0x48: case 0x49: case 0x4A: case 0x4B: case 0x4C: case 0x4D: case 0x4E: case 0x4F:
      cpu.r[opc & 7] = dec16(cpu.r[opc & 7]); break;
    case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57:
      push(cpu.r[opc & 7]); break;
    case 0x58: case 0x59: case 0x5A: case 0x5B: case 0x5C: case 0x5D: case 0x5E: case 0x5F:
      cpu.r[opc & 7] = pop(); break;
    case 0x60: {  // PUSHA
      uint16_t sp = cpu.r[SP];
      push(cpu.r[AX]); push(cpu.r[CX]); push(cpu.r[DX]); push(cpu.r[BX]); push(sp); push(cpu.r[BP]); push(cpu.r[SI]); push(cpu.r[DI]);
      break;
    }
    case 0x61:  // POPA
      cpu.r[DI] = pop(); cpu.r[SI] = pop(); cpu.r[BP] = pop(); (void)pop(); cpu.r[BX] = pop(); cpu.r[DX] = pop(); cpu.r[CX] = pop(); cpu.r[AX] = pop();
      break;
    case 0x68: push(f16()); break;
    case 0x6A: push((uint16_t)(int16_t)(int8_t)f8()); break;
    case 0x69: case 0x6B: {
      decode_modrm();
      int32_t a = (int16_t)rm16r();
      int32_t b = (opc == 0x69) ? (int16_t)f16() : (int8_t)f8();
      int32_t r = a * b;
      cpu.r[m_reg] = (uint16_t)r;
      SETF(F_C | F_O, r != (int16_t)r);
      break;
    }
    case 0x6C: case 0x6D: case 0x6E: case 0x6F: string_instr(opc); break;

    case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76: case 0x77:
    case 0x78: case 0x79: case 0x7A: case 0x7B: case 0x7C: case 0x7D: case 0x7E: case 0x7F: {
      int8_t d = (int8_t)f8();
      if (cond(opc & 15)) cpu.ip += d;
      break;
    }
    case 0x80: case 0x82: { decode_modrm(); uint8_t a = rm8r(); uint8_t r = alu8(m_reg, a, f8()); if (m_reg != 7) rm8w(r); break; }
    case 0x81: { decode_modrm(); uint16_t a = rm16r(); uint16_t r = alu16(m_reg, a, f16()); if (m_reg != 7) rm16w(r); break; }
    case 0x83: { decode_modrm(); uint16_t a = rm16r(); uint16_t r = alu16(m_reg, a, (uint16_t)(int16_t)(int8_t)f8()); if (m_reg != 7) rm16w(r); break; }
    case 0x84: decode_modrm(); alu8(4, rm8r(), *reg8(m_reg)); break;
    case 0x85: decode_modrm(); alu16(4, rm16r(), cpu.r[m_reg]); break;
    case 0x86: { decode_modrm(); uint8_t t = rm8r(); rm8w(*reg8(m_reg)); *reg8(m_reg) = t; break; }
    case 0x87: { decode_modrm(); uint16_t t = rm16r(); rm16w(cpu.r[m_reg]); cpu.r[m_reg] = t; break; }
    case 0x88: decode_modrm(); rm8w(*reg8(m_reg)); break;
    case 0x89: decode_modrm(); rm16w(cpu.r[m_reg]); break;
    case 0x8A: decode_modrm(); *reg8(m_reg) = rm8r(); break;
    case 0x8B: decode_modrm(); cpu.r[m_reg] = rm16r(); break;
    case 0x8C: decode_modrm(); rm16w(cpu.s[m_reg & 3]); break;
    case 0x8D: decode_modrm(); cpu.r[m_reg] = ea_off; break;
    case 0x8E: decode_modrm(); cpu.s[m_reg & 3] = rm16r(); if ((m_reg & 3) == SS) cpu.int_delay = 1; break;
    case 0x8F: { uint16_t v = pop(); decode_modrm(); rm16w(v); break; }
    case 0x90: break;
    case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97: {
      uint16_t t = cpu.r[AX]; cpu.r[AX] = cpu.r[opc & 7]; cpu.r[opc & 7] = t; break;
    }
    case 0x98: cpu.r[AX] = (uint16_t)(int16_t)(int8_t)AL; break;
    case 0x99: cpu.r[DX] = (cpu.r[AX] & 0x8000) ? 0xFFFF : 0; break;
    case 0x9A: { uint16_t off = f16(), seg = f16(); push(cpu.s[CS]); push(cpu.ip); cpu.s[CS] = seg; cpu.ip = off; prof_call_flag = 1; break; }
    case 0x9B: break;
    case 0x9C: push((uint16_t)(cpu.fl | 2)); break;
    case 0x9D: { int was = cpu.fl & F_I; cpu.fl = (uint16_t)((pop() & 0x7FD5) | 2); if (!was && (cpu.fl & F_I)) cpu.int_delay = 1; break; }
    case 0x9E: cpu.fl = (uint16_t)((cpu.fl & 0xFF00) | (AH & 0xD5) | 2); break;
    case 0x9F: AH = (uint8_t)(cpu.fl | 2); break;
    case 0xA0: AL = mr8(src_seg(), f16()); break;
    case 0xA1: cpu.r[AX] = mr16(src_seg(), f16()); break;
    case 0xA2: mw8(src_seg(), f16(), AL); break;
    case 0xA3: mw16(src_seg(), f16(), cpu.r[AX]); break;
    case 0xA4: case 0xA5: case 0xA6: case 0xA7: case 0xAA: case 0xAB: case 0xAC: case 0xAD: case 0xAE: case 0xAF:
      string_instr(opc); break;
    case 0xA8: alu8(4, AL, f8()); break;
    case 0xA9: alu16(4, cpu.r[AX], f16()); break;
    case 0xB0: case 0xB1: case 0xB2: case 0xB3: case 0xB4: case 0xB5: case 0xB6: case 0xB7:
      *reg8(opc & 7) = f8(); break;
    case 0xB8: case 0xB9: case 0xBA: case 0xBB: case 0xBC: case 0xBD: case 0xBE: case 0xBF:
      cpu.r[opc & 7] = f16(); break;
    case 0xC0: { decode_modrm(); uint8_t v = rm8r(); rm8w(shift8(m_reg, v, f8())); break; }
    case 0xC1: { decode_modrm(); uint16_t v = rm16r(); rm16w(shift16(m_reg, v, f8())); break; }
    case 0xC2: { uint16_t n = f16(); cpu.ip = pop(); cpu.r[SP] += n; break; }
    case 0xC3: cpu.ip = pop(); break;
    case 0xC4: case 0xC5: {
      decode_modrm();
      if (m_mod == 3) { cpu_fault("LES/LDS with a register"); break; }
      uint16_t off = mr16(ea_seg, ea_off), seg = mr16(ea_seg, (uint16_t)(ea_off + 2));
      cpu.r[m_reg] = off;
      cpu.s[opc == 0xC4 ? ES : DS] = seg;
      break;
    }
    case 0xC6: decode_modrm(); rm8w(f8()); break;
    case 0xC7: decode_modrm(); rm16w(f16()); break;
    case 0xC8: {  // ENTER
      uint16_t size = f16(); int level = f8() & 0x1F;
      push(cpu.r[BP]);
      uint16_t frame = cpu.r[SP];
      for (int i = 1; i < level; i++) { cpu.r[BP] -= 2; push(mr16(SS, cpu.r[BP])); }
      if (level) push(frame);
      cpu.r[BP] = frame;
      cpu.r[SP] -= size;
      break;
    }
    case 0xC9: cpu.r[SP] = cpu.r[BP]; cpu.r[BP] = pop(); break;
    case 0xCA: { uint16_t n = f16(); cpu.ip = pop(); cpu.s[CS] = pop(); cpu.r[SP] += n; break; }
    case 0xCB: cpu.ip = pop(); cpu.s[CS] = pop(); break;
    case 0xCC: cpu_interrupt(3); break;
    case 0xCD: cpu_interrupt(f8()); break;
    case 0xCE: if (cpu.fl & F_O) cpu_interrupt(4); break;
    case 0xCF: cpu.ip = pop(); cpu.s[CS] = pop(); cpu.fl = (uint16_t)((pop() & 0x7FD5) | 2); break;
    case 0xD0: decode_modrm(); rm8w(shift8(m_reg, rm8r(), 1)); break;
    case 0xD1: decode_modrm(); rm16w(shift16(m_reg, rm16r(), 1)); break;
    case 0xD2: decode_modrm(); rm8w(shift8(m_reg, rm8r(), CL)); break;
    case 0xD3: decode_modrm(); rm16w(shift16(m_reg, rm16r(), CL)); break;
    case 0xD4: { uint8_t b = f8(); if (!b) { div_fault(start_ip); break; } AH = AL / b; AL = AL % b; szp8(AL); break; }
    case 0xD5: { uint8_t b = f8(); AL = (uint8_t)(AL + AH * b); AH = 0; szp8(AL); break; }
    case 0xD6: AL = (cpu.fl & F_C) ? 0xFF : 0; break;
    case 0xD7: AL = mr8(src_seg(), (uint16_t)(cpu.r[BX] + AL)); break;
    case 0xD8: case 0xD9: case 0xDA: case 0xDB: case 0xDC: case 0xDD: case 0xDE: case 0xDF:
      decode_modrm(); log_once("fpu", "maths chip instruction ignored (no FPU fitted)"); break;
    case 0xE0: { int8_t d = (int8_t)f8(); if (--cpu.r[CX] && !(cpu.fl & F_Z)) cpu.ip += d; break; }
    case 0xE1: { int8_t d = (int8_t)f8(); if (--cpu.r[CX] && (cpu.fl & F_Z)) cpu.ip += d; break; }
    case 0xE2: { int8_t d = (int8_t)f8(); if (--cpu.r[CX]) cpu.ip += d; break; }
    case 0xE3: { int8_t d = (int8_t)f8(); if (!cpu.r[CX]) cpu.ip += d; break; }
    case 0xE4: AL = port_in(f8()); break;
    case 0xE5: { uint8_t p = f8(); uint8_t lo = port_in(p); cpu.r[AX] = (uint16_t)(lo | (port_in(p + 1) << 8)); break; }
    case 0xE6: port_out(f8(), AL); break;
    case 0xE7: { uint8_t p = f8(); port_out(p, AL); port_out(p + 1, AH); break; }
    case 0xE8: { uint16_t d = f16(); push(cpu.ip); cpu.ip += d; prof_call_flag = 1; break; }
    case 0xE9: { uint16_t d = f16(); cpu.ip += d; break; }
    case 0xEA: { uint16_t off = f16(), seg = f16(); cpu.s[CS] = seg; cpu.ip = off; break; }
    case 0xEB: { int8_t d = (int8_t)f8(); cpu.ip += d; break; }
    case 0xEC: AL = port_in(cpu.r[DX]); break;
    case 0xED: { uint8_t lo = port_in(cpu.r[DX]); cpu.r[AX] = (uint16_t)(lo | (port_in(cpu.r[DX] + 1) << 8)); break; }
    case 0xEE: port_out(cpu.r[DX], AL); break;
    case 0xEF: port_out(cpu.r[DX], AL); port_out(cpu.r[DX] + 1, AH); break;
    case 0xF1: host_int(f8()); break;   // the runner's own "call the stand-in service" instruction
    case 0xF4: cpu.halted = 1; break;
    case 0xF5: cpu.fl ^= F_C; break;
    case 0xF6: decode_modrm(); grp3_8(start_ip); break;
    case 0xF7: decode_modrm(); grp3_16(start_ip); break;
    case 0xF8: cpu.fl &= (uint16_t)~F_C; break;
    case 0xF9: cpu.fl |= F_C; break;
    case 0xFA: cpu.fl &= (uint16_t)~F_I; break;
    case 0xFB: if (!(cpu.fl & F_I)) { cpu.fl |= F_I; cpu.int_delay = 1; } break;
    case 0xFC: cpu.fl &= (uint16_t)~F_D; break;
    case 0xFD: cpu.fl |= F_D; break;
    case 0xFE:
      decode_modrm();
      if (m_reg == 0) rm8w(inc8(rm8r()));
      else if (m_reg == 1) rm8w(dec8(rm8r()));
      else cpu_fault("bad FE instruction");
      break;
    case 0xFF:
      decode_modrm();
      switch (m_reg) {
        case 0: rm16w(inc16(rm16r())); break;
        case 1: rm16w(dec16(rm16r())); break;
        case 2: { uint16_t t = rm16r(); push(cpu.ip); cpu.ip = t; prof_call_flag = 1; break; }
        case 3: { uint16_t off = mr16(ea_seg, ea_off), seg = mr16(ea_seg, (uint16_t)(ea_off + 2)); push(cpu.s[CS]); push(cpu.ip); cpu.s[CS] = seg; cpu.ip = off; prof_call_flag = 1; break; }
        case 4: cpu.ip = rm16r(); break;
        case 5: { uint16_t off = mr16(ea_seg, ea_off), seg = mr16(ea_seg, (uint16_t)(ea_off + 2)); cpu.s[CS] = seg; cpu.ip = off; break; }
        case 6: push(rm16r()); break;
        default: cpu_fault("bad FF instruction"); break;
      }
      break;
    default:
      cpu_fault("instruction not known to the runner");
      break;
  }
}
