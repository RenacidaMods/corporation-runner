// Stand-ins for the PC BIOS services the game calls: INT 10h (screen) and INT 16h (keyboard).
#include "runner.h"

// ---- INT 10h: screen ----
void bios_int10(void) {
  switch (AH) {
    case 0x00: {
      int mode = AL & 0x7F;
      logmsg("screen: mode %02Xh set", mode);
      ega_set_mode(mode, !(AL & 0x80));
      mem[0x449] = (uint8_t)mode;
      mem[0x44A] = (mode == 0x0D || mode <= 1 || mode == 4 || mode == 5 || mode == 0x13) ? 40 : 80;
      mem[0x462] = 0;
      break;
    }
    case 0x01: case 0x02: break;                       // text cursor shape / position
    case 0x03: cpu.r[DX] = 0; cpu.r[CX] = 0x0607; break;
    case 0x05:                                          // show page AL (8000 bytes a page in mode 0Dh)
      mem[0x462] = AL;
      ega_set_start((uint16_t)(AL * 0x2000));
      break;
    case 0x0B: break;
    case 0x0F: AL = mem[0x449]; AH = mem[0x44A]; BH = mem[0x462]; break;
    case 0x10:
      switch (AL) {
        case 0x00: ega_set_palreg(BL, BH); break;
        case 0x01: ega_set_palreg(0x11, BH); break;
        case 0x02:
          for (int i = 0; i < 16; i++) ega_set_palreg(i, rb(lin(cpu.s[ES], (uint16_t)(cpu.r[DX] + i))));
          ega_set_palreg(0x11, rb(lin(cpu.s[ES], (uint16_t)(cpu.r[DX] + 16))));
          break;
        case 0x03: break;
        case 0x07: BH = ega_get_palreg(BL); break;
        case 0x09:
          for (int i = 0; i < 16; i++) wb(lin(cpu.s[ES], (uint16_t)(cpu.r[DX] + i)), ega_get_palreg(i));
          wb(lin(cpu.s[ES], (uint16_t)(cpu.r[DX] + 16)), ega_get_palreg(0x11));
          break;
        case 0x10: ega_set_dac(cpu.r[BX], DH, CH, CL); break;
        case 0x12:
          for (unsigned i = 0; i < cpu.r[CX]; i++) {
            uint32_t a = lin(cpu.s[ES], (uint16_t)(cpu.r[DX] + i * 3));
            ega_set_dac(cpu.r[BX] + i, rb(a), rb(a + 1), rb(a + 2));
          }
          break;
        case 0x15: { uint8_t c[3]; ega_get_dac(cpu.r[BX], c); DH = c[0]; CH = c[1]; CL = c[2]; break; }
        case 0x17:
          for (unsigned i = 0; i < cpu.r[CX]; i++) {
            uint8_t c[3]; uint32_t a = lin(cpu.s[ES], (uint16_t)(cpu.r[DX] + i * 3));
            ega_get_dac(cpu.r[BX] + i, c); wb(a, c[0]); wb(a + 1, c[1]); wb(a + 2, c[2]);
          }
          break;
        default: { char k[24]; snprintf(k, sizeof k, "i10-10%02X", AL); log_once(k, "screen: palette service AX=%04X not handled", cpu.r[AX]); break; }
      }
      break;
    case 0x12:
      if (BL == 0x10) { BH = 0; BL = 3; cpu.r[CX] = 0x0009; }
      else if (BL == 0x30 || BL == 0x31 || BL == 0x32 || BL == 0x33 || BL == 0x34 || BL == 0x36) AL = 0x12;
      break;
    case 0x1A:
      if (AL == 0) { AL = 0x1A; BL = 0x08; BH = 0x00; }   // VGA with a colour monitor
      break;
    case 0x0E: case 0x09: case 0x0A:
      log_once("i10text", "screen: the game printed text through the BIOS (not drawn)"); break;
    default: { char k[24]; snprintf(k, sizeof k, "i10-%02X", AH); log_once(k, "screen: service AH=%02X not handled (AX=%04X BX=%04X)", AH, cpu.r[AX], cpu.r[BX]); break; }
  }
}

// ---- INT 16h: keyboard, fed by the default INT 9 while the game hasn't taken the keyboard over ----
static uint16_t keybuf[16];
static int kb_head, kb_tail;
static const char unshifted[] = "\0\0331234567890-=\b\tqwertyuiop[]\r\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";

void bios_key_from_irq(void) {
  uint8_t sc = port_in(0x60);
  if (sc & 0x80) return;
  uint8_t ascii = sc < sizeof unshifted - 1 ? (uint8_t)unshifted[sc] : 0;
  int n = (kb_tail + 1) % 16;
  if (n == kb_head) return;
  keybuf[kb_tail] = (uint16_t)((sc << 8) | ascii);
  kb_tail = n;
}

void bios_int16(void) {
  switch (AH) {
    case 0x00: case 0x10:
      if (kb_head == kb_tail) {
        // nothing typed yet: let interrupts in and come back to this same service
        cpu.ip -= 2;
        cpu.fl |= F_I;
        cpu.cycles += 200;
        return;
      }
      cpu.r[AX] = keybuf[kb_head];
      kb_head = (kb_head + 1) % 16;
      break;
    case 0x01: case 0x11:
      if (kb_head == kb_tail) set_stack_flag(F_Z, 1);
      else { cpu.r[AX] = keybuf[kb_head]; set_stack_flag(F_Z, 0); }
      break;
    case 0x02: case 0x12: AL = 0; break;
    default: log_once("i16", "keyboard: service AH=%02X not handled", AH); break;
  }
}
