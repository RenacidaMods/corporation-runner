// The hit cue: tells the player when they've been hurt.
//
// The original game asks for a "you've been hit" sound every time its damage routine runs, but only its
// PC speaker sound set has that sound: with an AdLib or Roland card the slot is silence, and nothing on
// screen moves except the small damage boxes. So a creature can take you apart without a sign.
//
// The runner watches for the game reaching its damage routine and then
//   - plays the game's own PC speaker hit sound (read from the player's copy, played as the PC's beeper
//     would have), mixed in with the AdLib sound, and
//   - flashes the frame round the 3D view red for a moment.
// Nothing in the game's memory is changed: the sound is added to the runner's output and the flash is
// drawn on the runner's copy of the picture.
#include "runner.h"

int hit_cue_mode = 3;                 // 1 = sound, 2 = red flash, 3 = both, 0 = off
uint64_t hit_cue_count;
static double hit_last_ms = -1e9;
static uint16_t spk_table;            // where the game keeps its PC speaker sounds (offset in its data segment), 0 = not found
static int hit_effect = 13;           // the effect number the damage routine asks for

static uint32_t find_bytes(const char *pat, uint32_t from, uint32_t to) {   // pat: hex pairs, "??" matches anything
  uint8_t b[64], m[64];
  int n = 0;
  for (const char *p = pat; p[0] && p[1] && n < 64; p += 2) {
    while (*p == ' ') p++;
    if (!p[0] || !p[1]) break;
    if (p[0] == '?') { b[n] = 0; m[n] = 0; }
    else { unsigned v = 0; sscanf(p, "%2x", &v); b[n] = (uint8_t)v; m[n] = 0xFF; }
    n++;
  }
  for (uint32_t a = from; a + n <= to; a++) {
    int i = 0;
    while (i < n && (mem[a + i] & m[i]) == b[i]) i++;
    if (i == n) return a;
  }
  return 0;
}

static void hit_cue_hit(void) {
  hit_cue_count++;
  hit_last_ms = machine_ms();
  if (hit_cue_count == 1) logmsg("hit cue: the player was hit for the first time");
  if (!(hit_cue_mode & 1) || !spk_table) return;
  // the game's PC speaker sound for this effect: pairs of (ticks, timer divisor), ending with ticks = 0
  uint16_t ds = cpu.s[DS], p = rw(lin(ds, (uint16_t)(spk_table + hit_effect * 2)));
  uint16_t ticks[16], divisor[16];
  int n = 0;
  while (n < 16) {
    uint16_t t = rw(lin(ds, p));
    if (!t) break;
    if (t > 40) { n = 0; break; }       // doesn't look like a sound list: leave it
    ticks[n] = t; divisor[n] = rw(lin(ds, (uint16_t)(p + 2))); n++; p += 4;
  }
  if (n) sound_speaker_play(ticks, divisor, n);
  else log_once("hitspk", "hit cue: the game's PC speaker hit sound wasn't where expected, so hits flash but make no sound");
}

// Called once the game is loaded: find the damage routine and the PC speaker sound table by the shape of
// their code, so it doesn't depend on fixed addresses.
void hit_cue_init(void) {
  if (!hit_cue_mode) { logmsg("hit cue: off"); return; }
  // push dx / mov ax, effect / call play_effect / pop dx / mov al,[armour] / sub dl,al
  uint32_t dmg = find_bytes("52 B8 ?? 00 E8 ?? ?? 5A A0 ?? ?? 2A D0", 0x10000, 0xA0000);
  if (!dmg) { logmsg("hit cue: the game's damage routine wasn't found, so there's no hit cue"); return; }
  hit_effect = mem[dmg + 2];
  // push ax / push bx / mov bx,ax / add bx,bx / mov ax,[bx+table] / mov [cur],ax / mov word [count],1 / pop bx / pop ax / ret
  uint32_t spk = find_bytes("50 53 8B D8 03 DB 8B 87 ?? ?? A3 ?? ?? C7 06 ?? ?? 01 00 5B 58 C3", 0x10000, 0xA0000);
  spk_table = spk ? (uint16_t)(mem[spk + 8] | (mem[spk + 9] << 8)) : 0;
  cpu_add_hook(dmg, hit_cue_hit);
  logmsg("hit cue: on (%s%s%s), damage routine at linear %05X, effect %d, PC speaker sounds %s",
         (hit_cue_mode & 1) ? "sound" : "", hit_cue_mode == 3 ? " and " : "", (hit_cue_mode & 2) ? "red flash" : "",
         dmg, hit_effect, spk_table ? "found" : "not found");
}

// How strongly the red flash shows right now: 1 at the hit, fading to 0 over 0.3 s. 0 when there's none.
double hit_cue_flash(void) {
  if (!(hit_cue_mode & 2)) return 0;
  double age = machine_ms() - hit_last_ms;
  if (age < 0 || age >= 300) return 0;
  return age < 90 ? 1.0 : (300 - age) / 210.0;
}

// Draw the flash on a 320 x 200 picture (0x00RRGGBB): the frame round the 3D view turns red, with a red
// glow reaching a little way into the view. The view is at x 64 to 255, y 6 to 143; its frame is 6 wide.
// has_alpha: the picture has clear pixels where the sharp view shows through; those get a red glow of their own.
void hit_cue_overlay(uint32_t *pix, double strength, int has_alpha) {
  if (strength <= 0 || ega_mode() != 0x0D) return;
  const int fx0 = 58, fy0 = 0, fx1 = 261, fy1 = 149, band = 6, glow = 10;
  for (int y = fy0; y <= fy1; y++) {
    for (int x = fx0; x <= fx1; x++) {
      int d = x - fx0;                                   // distance in from the frame's outer edge
      if (fx1 - x < d) d = fx1 - x;
      if (y - fy0 < d) d = y - fy0;
      if (fy1 - y < d) d = fy1 - y;
      double a;
      if (d < band) a = 0.85;
      else if (d < band + glow) a = 0.5 * (band + glow - d) / glow;
      else continue;
      a *= strength;
      uint32_t c = pix[y * 320 + x];
      if (has_alpha && !(c >> 24)) { pix[y * 320 + x] = ((uint32_t)(a * 255) << 24) | 0xFF1818u; continue; }
      int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
      r += (int)((255 - r) * a); g += (int)((24 - g) * a); b += (int)((24 - b) * a);
      pix[y * 320 + x] = (c & 0xFF000000u) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
    }
  }
}
