// Modern controls, built in: WASD, mouse turning while the right button is held, sidestep, and keys for
// the icons (E use, R look, Q next item, F jump, C crouch, T repair, G ID card).
//
// These are the same changes the controls patch tool (corp_controls_patch.py) writes into a CORPX.EXE,
// made here in the runner's memory after the player's own, untouched CORP.EXE is loaded: a few bytes of
// the game's code changed (each place checked first), and a small block of our own 8086 code put just
// after the game's image. Nothing on disk is changed. controls_data.h is made from the patch tool by
// tools/gen_controls.py, so the two can't drift apart.
#include "runner.h"
#include "controls_data.h"

#define LOAD_SEG 0x1000

int controls_mode = 1;   // 1 = modern (built in), 0 = the original keys
uint32_t controls_acct_lin;   // where the controls keep the mouse turning left over (0 = not known)

// Returns 1 if the modern controls are in place (put in now, or already in the program that was loaded).
int controls_apply(void) {
  if (!controls_mode) { logmsg("controls: the original keys (--controls original)"); return 0; }
  uint32_t code = lin(LOAD_SEG + CTL_CODE_PARA, 0), block = lin(LOAD_SEG + CTL_BLOCK_PARA, 0);
  int n = (int)(sizeof ctl_changes / sizeof ctl_changes[0]), same = 0, plain = 0;
  for (int i = 0; i < n; i++) {
    if (!memcmp(mem + code + ctl_changes[i].off, ctl_changes[i].old, ctl_changes[i].n)) plain++;
    else if (!memcmp(mem + code + ctl_changes[i].off, ctl_changes[i].new_, 3)) same++;   // first bytes: the rest holds a relocated segment
  }
  if (same == n) { controls_acct_lin = block + CTL_ACCT_OFF; logmsg("controls: modern, already in this program (a patched copy was loaded)"); return 1; }
  if (plain != n) {
    logmsg("controls: this isn't the version of the game the modern controls were made for (%d of %d places match), so the original keys are used", plain, n);
    return 0;
  }
  for (size_t i = 0; i < sizeof ctl_block; i++)
    if (mem[block + i]) { logmsg("controls: the space after the game isn't empty, so the original keys are used"); return 0; }
  for (int i = 0; i < n; i++) memcpy(mem + code + ctl_changes[i].off, ctl_changes[i].new_, ctl_changes[i].n);
  memcpy(mem + block, ctl_block, sizeof ctl_block);
  for (size_t i = 0; i < sizeof ctl_relocs / sizeof ctl_relocs[0]; i++) {       // what DOS does for a program on disk
    uint32_t a = lin((uint16_t)(LOAD_SEG + ctl_relocs[i].para), ctl_relocs[i].off);
    uint16_t v = (uint16_t)(mem[a] | (mem[a + 1] << 8)) + LOAD_SEG;
    mem[a] = (uint8_t)v; mem[a + 1] = (uint8_t)(v >> 8);
  }
  controls_acct_lin = block + CTL_ACCT_OFF;
  logmsg("controls: modern, built in (WASD, hold the right mouse button to turn, E R Q F C T G), %d bytes of new code at %04X:0000",
         (int)sizeof ctl_block, LOAD_SEG + CTL_BLOCK_PARA);
  return 1;
}

// ---- corrections to the game itself ----
// The cameras' sight (found 28/11/2026 from a player's report). All the security cameras look in one shared direction that sweeps
// round eight, and each looks up to 8 squares that way, stopping at a wall. The eight directions are a
// table in the game's data (DS:AB88, 8 bytes each): how far to move in the map's memory for one square
// (the map's rows are 81 bytes long), then how far in x and in z. The entry for up-and-left moves x and z
// correctly but has the map step for up-and-right (-80, the same as that direction's own entry; it should
// be -82). So a camera pointing that way tests for walls along one diagonal and looks for the player
// along the other: it sees through a wall, or misses someone in plain view. In the saved game where it was found a camera in the
// corridor sees through the corner of the lift and sets the alarm off.
// The number is put right here, in the runner's memory, after the player's own CORP.EXE is loaded, and
// only if the whole table is exactly as expected. Nothing on disk is changed. --cameras original leaves it.
int cameras_fixed = 1;       // 1 = put the camera table right, 0 = leave the game's own
void fixes_apply(void) {
  static const int16_t want[8][3] = { {-81, 0, -256}, {-80, -256, -256}, {-1, -256, 0}, {80, -256, 256}, {81, 0, 256}, {82, 256, 256}, {1, 256, 0}, {-80, 256, -256} };
  uint32_t t = lin(LOAD_SEG, 0xAB88);
  for (int i = 0; i < 8; i++)
    for (int k = 0; k < 3; k++)
      if ((int16_t)(mem[t + 8 * i + 2 * k] | (mem[t + 8 * i + 2 * k + 1] << 8)) != want[i][k]) {
        logmsg("cameras: the direction table isn't as expected in this version of the game, so it is left alone");
        return;
      }
  if (!cameras_fixed) { logmsg("cameras: the game's own sight table (--cameras original): one diagonal looks through walls"); return; }
  mem[t + 8] = (uint8_t)(-82 & 0xFF); mem[t + 9] = 0xFF;
  logmsg("cameras: sight table put right (one diagonal tested the wrong squares for walls)");
}

