// The sharp 3D view (stage 3 of the plan) and smooth movement (stage 4).
//
// How the game draws its view each frame (worked out with the profiler, 23/11/2026):
//   1. 2CAD:53A6 clears the view to horizontal bands of colour (ceiling and floor).
//   2. 2CAD:80A0 builds a list of things to draw, sorted far to near (2CAD:8251 puts each one in), and
//      2CAD:8084 walks it. Walls are drawn as slabs with upright sides by 2CAD:4CBD: left and right x, and
//      the top and bottom y at each side, taken from six words at CS:4CA9, colour in CH. Wall edges are
//      upright lines drawn by 2CAD:4086: AX = x, BX and CX = top and bottom y, DL = colour.
//   3. Objects and distant creatures are pictures drawn at any size by 2CAD:69BF; walking creatures are
//      drawn by 2CAD:6B9C; other routines add the pointer, the close-up attack picture and so on.
// The view is 192 x 138 game pixels at 64, 6 on the 320 x 200 screen. The game draws on two pages of the
// screen card's memory (offsets 0 and 2000h) and shows one while it draws the other.
//
// What this file does: it is told each time the game reaches those routines, and keeps, for each page,
// the list of slabs, edges and pictures of the frame drawn there, each with its place in the game's own
// space. The window then draws that list at the screen's full size, from any viewpoint near the frame's
// own. Everything else the game draws inside the view (pointer, close-up attack picture) is noticed as it
// is written to the screen and laid on top as the game drew it. The game itself is not changed and still
// draws its own picture as always.
#include "runner.h"
#include <math.h>

#define PAGE1 0x2000
#define VX 64
#define VY 6
#define VW 192
#define VH 138
#define NEAR_Z 12.0f                   // nothing nearer the eye than this is drawn (the player can't get this close to a wall)

int view_sharp = 1;                    // 1 = draw the view sharp, 0 = leave the game's own picture
int view_track;                        // set once the game's drawing routines have been found
FILE *view_log;                        // test aid: every frame's list as text
static ViewFrame vf[2];
static uint8_t other[2][8000];         // for each page, the pixels (one bit each) last drawn by something else
static int busy, busy_clear, busy_page;
static uint64_t frames, dropped;
static ViewFrame *tgt_frame;           // while a side view is being worked out: the list being filled
static int in_side;
static ViewFrame *frame_of(int page) { return tgt_frame ? tgt_frame : &vf[page]; }

static void pose_at(float angle, ViewPose *p);
static int place(const ViewPose *p, const ViewItem *it, float *out, int *cut);

// ---- exact corners ----
// The game works out where each wall corner falls on screen and then drops the fraction, which is why
// walls drawn from its whole numbers look slightly bent and jump about. Its sums (2CAD:991C turns a point
// round the player, 2CAD:9981 and 2CAD:9A0F divide by the distance) are repeated here with the fractions
// kept, from the same inputs and the game's own sine table:
//   x' = (dx * T1 - dz * T2) / 32768,  z' = (dx * T2 + dz * T1) / 32768
//   screen x = 96 + 256 * x' / z',     screen y = 69 + 256 * height / z'
// Each corner is remembered by the whole numbers the game got, so a slab can look its corners up.
//
// A corner behind the player has no place on the screen. The game gives it made-up numbers (16128 pixels
// off to one side, up or down) and draws the wall to there, which bends the nearest piece of a wall the
// player stands beside. Here such a corner keeps its true place in the game's space, and the wall is cut
// where it passes the eye (place()), so that piece is straight too.
//
// Which corner belongs to which wall: every thing the game puts in its list (2CAD:8251) is numbered, and a
// corner carries the number of the thing being worked out when it was turned. When that thing is drawn, its
// corners are looked for among its own first.
#define MAXC 2048
#define MAXREC 700
typedef struct { int xi, zi, ny, yi[4], known, front, owner; float xf, zf, yf[4], dx, dz, h[4]; } Corner;
static Corner corner[MAXC];
static int ncorner;
static struct { int ok, xi, zi; float xf, zf, dx, dz; } rot;
static ViewFrame *cur;                 // the frame being drawn by the game
static uint16_t game_ds = 0x1000;
static uint16_t rec_of[MAXREC];        // the game's record for each numbered thing of this frame
static int open_id;                    // the number of the thing being worked out now
static uint16_t cur_rec;               // the record being drawn now (0 = none)
static int cur_id = -1, slab_no, edge_no;
static uint64_t place_checked, place_wrong, grid_all, grid_on;
static uint64_t corners_exact, corners_all, corners_behind;

static int mul15(int a, int t) { return (int)(((long long)a * t) >> 15); }       // as the game: product doubled, top half kept
static int div24(int v, int z) {                                                   // as the game: 256 * v / z, fraction dropped, capped
  if (z <= 0) return v < 0 ? -0x3F00 : 0x3F00;
  long q = ((long)(v < 0 ? -v : v) << 8) / z;
  if (q > 0x3F00) q = 0x3F00;
  return v < 0 ? -(int)q : (int)q;
}
static void on_turn(void) {            // 2CAD:991C: AX, DX = a point's offset from the player
  int dx = (int16_t)cpu.r[AX], dz = (int16_t)cpu.r[DX];
  uint16_t a = rw(lin(cpu.s[DS], 0xAB44));
  int t1 = (int16_t)rw(lin(cpu.s[DS], (uint16_t)(0x4430 + 2 * (a & 0x1FF)))), t2 = (int16_t)rw(lin(cpu.s[DS], (uint16_t)(0x4330 + 2 * a)));
  rot.xi = (int16_t)(mul15(dx, t1) - mul15(dz, t2));
  rot.zi = (int16_t)(mul15(dx, t2) + mul15(dz, t1));
  rot.dx = (float)dx; rot.dz = (float)dz;
  game_ds = cpu.s[DS];
  if (cur && !cur->posed) {            // the first point of the frame: where the player stands and looks
    cur->posed = 1;
    cur->angle = (float)(a & 0x1FF);
    // the point the walls are worked out from (DS:AB46, AB48): the player's place (DS:2A1A, 2A1E) with a few
    // units of sway added while walking
    cur->cam_x = (float)rw(lin(cpu.s[DS], 0xAB46)); cur->cam_z = (float)rw(lin(cpu.s[DS], 0xAB48));
    cur->eye = (float)(int16_t)rw(lin(cpu.s[DS], 0xAB4A));
    if (view_log) fprintf(view_log, "C pos %04X %04X facing %d view angle %d eye %d first point %d %d view from %04X %04X\n", rw(lin(cpu.s[DS], 0x2A1A)), rw(lin(cpu.s[DS], 0x2A1E)),
                          rw(lin(cpu.s[DS], 0x2A2C)), a, (int16_t)rw(lin(cpu.s[DS], 0xAB4A)), dx, dz, rw(lin(cpu.s[DS], 0xAB46)), rw(lin(cpu.s[DS], 0xAB48)));
  }
  if (cur) { grid_all++; if (!(((int)cur->cam_x + dx) & 0xFF) && !(((int)cur->cam_z - dz) & 0xFF)) grid_on++; }
  rot.xf = (float)(((double)dx * t1 - (double)dz * t2) / 32768.0);
  rot.zf = (float)(((double)dx * t2 + (double)dz * t1) / 32768.0);
  rot.ok = 1;
}
static void on_across(void) {          // 2CAD:9981: AX = x', DX = z'; the game then adds 96
  int x = (int16_t)cpu.r[AX], z = (int16_t)cpu.r[DX];
  if (ncorner >= MAXC) return;
  Corner *c = &corner[ncorner++];
  c->xi = div24(x, z) + 0x60; c->zi = z; c->ny = 0;
  c->known = c->front = 0; c->owner = open_id;
  if (rot.ok && rot.xi == x && rot.zi == z) {
    c->known = 1; c->dx = rot.dx; c->dz = rot.dz; c->zf = rot.zf;
    if (rot.zf >= 4) { c->front = 1; c->xf = 96 + 256 * rot.xf / rot.zf; } else c->xf = c->xi + 0.5f;
  }
  else if (z >= 4) { c->front = 1; c->zf = (float)z; c->xf = 96 + 256.0f * x / z; }
  else { c->zf = 0; c->xf = c->xi + 0.5f; }
}
static void on_down(void) {            // 2CAD:9A0F: BX = height from the eye, DX = z'; the game then adds 69
  int h = (int16_t)cpu.r[BX], z = (int16_t)cpu.r[DX];
  if (!ncorner) return;
  Corner *c = &corner[ncorner - 1];
  if (c->zi != z || c->ny >= 4) return;
  c->yi[c->ny] = div24(h, z) + 0x45;
  c->yf[c->ny] = c->front ? 69 + 256.0f * h / c->zf : (float)c->yi[c->ny];
  c->h[c->ny] = (float)h;
  c->ny++;
}
static int rows_of(const Corner *c, int t, int b, int *jt, int *jb) {
  *jt = *jb = -1;
  for (int j = 0; j < c->ny; j++) { if (c->yi[j] == t && *jt < 0) *jt = j; if (c->yi[j] == b) *jb = j; }
  return *jt >= 0 && *jb >= 0;
}
// A corner the game drew at whole pixels x, top t, bottom b, for the thing numbered owner (its slab number
// which): where it really is. Without a match, the middle of the pixel across and the whole of the pixel
// rows down. Returns 0 when the corner isn't known in the game's own space; otherwise fills w (across,
// away, top height, bottom height, from the player) and returns 1, or 2 for a corner behind the player.
// Corners behind the player all get the same made-up numbers, so among the thing's own corners the outer
// slab takes the tallest and an inner one (a doorway) the shortest, the first of equals.
static int corner_at(int owner, int which, int x, int t, int b, float *xf, float *tf, float *bf, float *w) {
  int best = -1, bjt = 0, bjb = 0, jt, jb;
  float bspan = 0;
  corners_all++;
  if (owner >= 0)
    for (int i = 0; i < ncorner; i++) {
      const Corner *c = &corner[i];
      if (c->owner != owner || c->xi != x || !rows_of(c, t, b, &jt, &jb)) continue;
      float span = c->h[jb] - c->h[jt];
      if (c->front) { best = i; bjt = jt; bjb = jb; break; }
      if (best < 0 || (which == 0 ? span > bspan : span < bspan)) { best = i; bjt = jt; bjb = jb; bspan = span; }
    }
  if (best < 0)                        // any corner of the frame in front of the player, newest first
    for (int i = ncorner - 1; i >= 0; i--) {
      const Corner *c = &corner[i];
      if (!c->front || c->xi != x || !rows_of(c, t, b, &jt, &jb)) continue;
      best = i; bjt = jt; bjb = jb;
      break;
    }
  *xf = x + 0.5f; *tf = (float)t; *bf = b + 1.0f;
  if (best < 0) return 0;
  const Corner *c = &corner[best];
  corners_exact++;
  if (c->front) { *xf = c->xf; *tf = c->yf[bjt]; *bf = c->yf[bjb]; }
  if (!c->known) return 0;
  w[0] = c->dx; w[1] = c->dz; w[2] = c->h[bjt]; w[3] = c->h[bjb];
  if (!c->front) corners_behind++;
  return c->front ? 1 : 2;
}

// ---- smooth movement ----
// The game moves the player 18.2 times a second. Each frame's walls are kept in the game's own space, so
// between two of the game's frames they can be drawn again from viewpoints in between, at the screen's
// own rate. Two ways:
//   smooth (1): position, eye height and turning all slide from the frame before to this one, so the
//     picture runs one tick (55 ms) behind the game's own. The game only works out the walls that fall
//     inside its own view, so the walls of the frame before are drawn underneath for the strip at the
//     edge that this frame has none for.
//   instant (2): the same, but turning with the mouse is taken straight from the mouse: the frame's angle
//     plus the mouse movement the game has taken but not yet shown, plus what it hasn't taken yet (the
//     controls turn the player a quarter of a step per mouse unit and carry the remainder). No delay, but
//     while turning fast a strip at the leading edge has no walls yet and shows bare ceiling and floor.
int view_smooth = 2;                   // 0 = off, 1 = everything slides, one tick behind, 2 = the same but mouse turning straight from the mouse (the default)
float view_test_turn;                  // test aid: extra turn in steps, to see what lies beyond the game's own view
static float last_read_steps;          // turn (in whole steps) from the mouse movement the game took most recently
static float last_read_rem;            // and the part of a step left over, which the game carries to its next frame
static float mouse_next, mouse_wait;   // mouse units taken since the last page flip / taken before it but not yet shown

void view_mouse_read(int dx, int turning) {
  // the controls add the movement to what was left over, turn by the whole quarters and keep the rest
  int rem = controls_acct_lin ? (mem[controls_acct_lin] & 3) : 0, sum = rem + dx;
  last_read_steps = turning ? (float)(sum >> 2) : 0;
  last_read_rem = turning ? (sum & 3) / 4.0f : 0;
  if (turning) mouse_next += dx;
}
void view_flip(void) {
  if (in_side) return;
  mouse_wait = mouse_next; mouse_next = 0;
  vf[ega_start() >= PAGE1].shown_ms = machine_ms();
}
static float table_at(int base, float a) {       // the game's sine table at a fractional angle
  int i = (int)a;
  float fr = a - i;
  float v0 = (float)(int16_t)rw(lin(game_ds, (uint16_t)(base + 2 * (i & 0x1FF))));
  float v1 = (float)(int16_t)rw(lin(game_ds, (uint16_t)(base + 2 * ((i + 1) & 0x1FF))));
  return (v0 + (v1 - v0) * fr) / 32768.0f;
}
static void pose_at(float angle, ViewPose *p) {
  while (angle < 0) angle += 512;
  while (angle >= 512) angle -= 512;
  p->t1 = table_at(0x4430, angle); p->t2 = table_at(0x4330, angle);
  p->cx = p->cz = p->eye = p->da = 0; p->angle = angle; p->t = 1; p->side = p->nclip = 0;
}
// How the player moved from the frame before to this one, and how far back towards the frame before the
// picture should be drawn right now (1 at the page flip, 0 one tick later).
typedef struct { int joined; float back, turn, sx, sz, se; } Motion;
static void motion(const ViewFrame *f, Motion *m) {
  m->joined = 0; m->back = m->turn = m->sx = m->sz = m->se = 0;
  if (!view_smooth || !f->posed || !f->has_prev) return;
  m->back = 1.0f - (float)((machine_ms() - f->shown_ms) / 54.925);
  if (m->back < 0) m->back = 0;
  if (m->back > 1) m->back = 1;
  m->turn = f->angle - f->p_angle;
  if (m->turn > 256) m->turn -= 512;
  if (m->turn < -256) m->turn += 512;
  m->sx = f->cam_x - f->p_cam_x; m->sz = f->cam_z - f->p_cam_z; m->se = f->eye - f->p_eye;
  m->joined = 1;
  // a jump (a lift, a new game, a save loaded): don't slide, and the frame before is somewhere else
  if (m->turn > 60 || m->turn < -60) { m->turn = 0; m->joined = 0; }
  if (m->sx > 96 || m->sx < -96 || m->sz > 96 || m->sz < -96) { m->sx = m->sz = 0; m->joined = 0; }
  if (m->se > 96 || m->se < -96) { m->se = 0; m->joined = 0; }
}
// Where to draw from at this very moment, in the world's own numbers.
typedef struct { float angle, x, z, eye; int joined; } Target;
static void target_now(const ViewFrame *f, Target *g) {
  g->angle = f->angle + view_test_turn; g->x = f->cam_x; g->z = f->cam_z; g->eye = f->eye; g->joined = 0;
  if (!view_smooth || !f->posed) return;
  Motion m;
  motion(f, &m);
  float turn = m.turn;
  if (view_smooth == 2) turn -= f->mouse_steps;  // mouse turning straight from the mouse: less the mouse's share, leaving the keyboard's
  if (turn > 60 || turn < -60) turn = 0;
  float mouse = 0;
  if (view_smooth == 2) mouse = (mouse_wait + mouse_next + (mouse_right_held() ? mouse_pending_dx() : 0)) / 4.0f + f->mouse_rem;
  g->angle = f->angle - m.back * turn + mouse + view_test_turn;
  g->x = f->cam_x - m.back * m.sx; g->z = f->cam_z - m.back * m.sz; g->eye = f->eye - m.back * m.se;
  g->joined = m.joined;
}
static float wrap512(float a) { while (a > 256) a -= 512; while (a < -256) a += 512; return a; }
// That viewpoint as seen from frame c's own (c's lists hold everything measured from c's eye).
// A point's offset from the eye is (its x - the eye's x, the eye's z - its z): the z axis runs the other way.
static void pose_from(const ViewFrame *c, const Target *g, float t, ViewPose *p) {
  pose_at(c->posed ? g->angle : c->angle, p);
  if (!c->posed) return;
  p->cx = c->cam_x - g->x; p->cz = -(c->cam_z - g->z); p->eye = g->eye - c->eye;
  p->da = wrap512(g->angle - c->angle); p->t = t;
}
void view_pose(const ViewFrame *f, ViewPose *p) {
  Target g;
  target_now(f, &g);
  pose_from(f, &g, 1, p);
}
// An item's numbers from a viewpoint. Slab: x1, x2, top1, top2, bottom1, bottom2. Edge: x, top, bottom.
// Picture: x, y, width, height of the whole picture, then the leftmost and rightmost x it may show at.
// 0 = nothing to draw (behind the viewpoint, or outside the wedge this list is drawn for). cut: a slab was
// cut where it passes the eye.
static int place(const ViewPose *p, const ViewItem *it, float *out, int *cut) {
  *cut = 0;
  if (it->kind == 2) {
    for (int i = 0; i < 4; i++) out[i] = it->f[i];
    out[4] = -100000; out[5] = 100000;
    if (!it->solid) return !p->side;
    // its middle point, moved on by its own movement since the frame before as far as the picture is
    float back = 1 - p->t, dx = it->w[0] + p->cx, dz = it->w[1] + p->cz, h = it->w[2] + p->eye;
    if (it->w[7] != 0) { dx -= back * it->w[3]; dz += back * it->w[4]; h -= back * it->w[5]; }
    float x = dx * p->t1 - dz * p->t2, z = dx * p->t2 + dz * p->t1;
    if (z < 16) return 0;
    float s = it->w[6] / z, ax = 96 + 256 * x / z, ay = 69 + 256 * h / z;
    out[0] = ax + (it->f[0] - it->f[4]) * s; out[1] = ay + (it->f[1] - it->f[5]) * s;
    out[2] = it->f[2] * s; out[3] = it->f[3] * s;
    // A picture stands flat towards the viewer at one distance, where the edge of this list's wedge is an
    // upright line on the screen: only the part on the wedge's side of it is shown (the next list shows the rest).
    for (int i = 0; i < p->nclip; i++) {
      float d0 = p->cb[i], d1 = -p->ca[i];                       // along the edge, from the frame's eye
      float den = d0 * p->t2 + d1 * p->t1;
      if (den < 0.05f && den > -0.05f) { if (p->ca[i] * (dx - p->cx) + p->cb[i] * (dz - p->cz) < 0) return 0; continue; }
      float sd = (z - (p->cx * p->t2 + p->cz * p->t1)) / den;
      float xb = 96 + 256 * (sd * (d0 * p->t1 - d1 * p->t2) + (p->cx * p->t1 - p->cz * p->t2)) / z;
      if (p->ca[i] * p->t1 - p->cb[i] * p->t2 > 0) { if (xb > out[4]) out[4] = xb; }
      else if (xb < out[5]) out[5] = xb;
    }
    if (out[4] >= out[0] + out[2] || out[5] <= out[0] || out[4] >= out[5]) return 0;
    return 1;
  }
  if (!it->solid) { if (p->side) return 0; for (int i = 0; i < 6; i++) out[i] = it->f[i]; return 1; }
  float wx[2], wz[2], ht[2], hb[2], x[2], z[2];
  int n = it->kind == 0 ? 2 : 1;
  for (int k = 0; k < n; k++) { const float *w = it->w + 4 * k; wx[k] = w[0]; wz[k] = w[1]; ht[k] = w[2] + p->eye; hb[k] = w[3] + p->eye; }
  for (int i = 0; i < p->nclip; i++) {                           // the part inside this list's wedge
    float s0 = p->ca[i] * wx[0] + p->cb[i] * wz[0];
    if (n == 1) { if (s0 < 0) return 0; continue; }
    float s1 = p->ca[i] * wx[1] + p->cb[i] * wz[1];
    if (s0 < 0 && s1 < 0) return 0;
    if (s0 >= 0 && s1 >= 0) continue;
    int k = s0 < 0 ? 0 : 1, o = 1 - k;
    float t = (k ? s1 : s0) / ((k ? s1 : s0) - (k ? s0 : s1));
    wx[k] += (wx[o] - wx[k]) * t; wz[k] += (wz[o] - wz[k]) * t; ht[k] += (ht[o] - ht[k]) * t; hb[k] += (hb[o] - hb[k]) * t;
  }
  for (int k = 0; k < n; k++) {
    float dx = wx[k] + p->cx, dz = wz[k] + p->cz;
    x[k] = dx * p->t1 - dz * p->t2; z[k] = dx * p->t2 + dz * p->t1;
  }
  if (n == 1) {
    if (z[0] < NEAR_Z) return 0;
    out[0] = 96 + 256 * x[0] / z[0]; out[1] = 69 + 256 * ht[0] / z[0]; out[2] = 69 + 256 * hb[0] / z[0];
    return 1;
  }
  if (z[0] < NEAR_Z && z[1] < NEAR_Z) return 0;
  for (int k = 0; k < 2; k++)
    if (z[k] < NEAR_Z) {               // cut the wall where it passes the eye
      int o = 1 - k;
      float t = (NEAR_Z - z[k]) / (z[o] - z[k]);
      x[k] += (x[o] - x[k]) * t; ht[k] += (ht[o] - ht[k]) * t; hb[k] += (hb[o] - hb[k]) * t; z[k] = NEAR_Z;
      *cut = 1;
    }
  for (int k = 0; k < 2; k++) { out[k] = 96 + 256 * x[k] / z[k]; out[2 + k] = 69 + 256 * ht[k] / z[k]; out[4 + k] = 69 + 256 * hb[k] / z[k]; }
  return 1;
}
int view_place(const ViewPose *p, const ViewItem *it, float *out) { int cut; return place(p, it, out, &cut); }

// ---- side views ----
// The game only works out the walls that fall inside its own view, 41 degrees wide. Drawn from any other
// viewpoint (turned on by the mouse, or a moment back along a sidestep) that leaves a strip with nothing
// in it. So after the game has built and drawn a frame, its own list-building and drawing code is run
// again for the same moment, looking 58 and 116 steps (41 and 82 degrees) to the left and to the right,
// on a copy of the machine that is put back afterwards: memory, registers and the screen card. That gives
// five lists for one frame, which together cover 204 degrees.
//
// Drawing the lists so that near things hide far things: the world is divided into wedges by upright
// planes through the frame's eye, half way between neighbouring views, and each list is drawn only inside
// its own wedge (walls are cut at the planes). From any viewpoint, a line of sight passes through the
// wedges in order round the eye, starting from the one the viewpoint is in, so the lists are drawn
// furthest round first. Inside a list the game's own far-to-near order holds.
//
// A side view takes the game's code about 140,000 instructions, so they are worked out one at a time by
// the window's loop while the game waits for its next clock tick, not all at once. Until a frame's side
// views are ready (the nearer pair is enough to start), the frame before, complete and in the same world,
// is drawn from the same viewpoint.
static const float side_off[VIEW_SIDES] = { -58, 58, -116, 116 };   // the nearer pair first
static ViewFrame side[2][VIEW_SIDES];  // for each page, the frame's side views
static CPU build_regs;                 // the registers as the game called its list builder
static int have_build_regs, c_walked, window_open, window_page, side_next, side_hooks;
static uint64_t window_serial, sides_built, sides_failed, sets_short, sets_whole, stale_draws;
extern uint64_t sandbox_ports;

int view_passes(const ViewFrame *shown, ViewPass *out) {
  Target g;
  target_now(shown, &g);
  const ViewFrame *c = shown;
  int page = shown == &vf[1];
  float t = 1;
  if (view_smooth && shown->posed) {
    const ViewFrame *o = &vf[!page];
    if (!shown->sides_done && g.joined && o->valid && o->posed && o->sides_done && o->serial + 1 == shown->serial) { c = o; page = !page; stale_draws++; }
    t = (float)((machine_ms() - (c->sides_done ? c->ready_ms : c->shown_ms)) / 54.925);
    if (t < 0) t = 0;
    if (t > 1) t = 1;
  }
  ViewPose base;
  pose_from(c, &g, t, &base);
  const ViewFrame *list[1 + VIEW_SIDES];
  float off[1 + VIEW_SIDES], key[1 + VIEW_SIDES];
  int n = 0;
  list[n] = c; off[n++] = 0;
  if (view_smooth && c->posed)
    for (int k = 0; k < VIEW_SIDES; k++) {
      const ViewFrame *sv = &side[page][k];
      if (!sv->valid || !sv->ready || sv->serial != c->serial) continue;
      int at = n++;
      while (at > 0 && off[at - 1] > sv->off) { list[at] = list[at - 1]; off[at] = off[at - 1]; at--; }
      list[at] = sv; off[at] = sv->off;
    }
  // where the viewpoint is, seen from the frame's eye (0 = straight ahead, or not moved)
  float phi = 0;
  if (c->posed) {
    ViewPose own;
    pose_at(c->angle, &own);
    float ex = -base.cx, ez = -base.cz, xc = ex * own.t1 - ez * own.t2, zc = ex * own.t2 + ez * own.t1;
    if (xc * xc + zc * zc > 0.01f) phi = (float)atan2(xc, zc) * (512 / 6.2831853f);
  }
  for (int i = 0; i < n; i++) {
    ViewPose *p = &out[i].pose;
    out[i].f = list[i];
    *p = base; p->side = list[i] != c; p->nclip = 0;
    if (i > 0) {                       // the plane on its left: inside is to the right of it
      ViewPose b; pose_at(c->angle + (off[i - 1] + off[i]) / 2, &b);
      p->ca[p->nclip] = b.t1; p->cb[p->nclip] = -b.t2; p->nclip++;
    }
    if (i < n - 1) {                   // the plane on its right
      ViewPose b; pose_at(c->angle + (off[i] + off[i + 1]) / 2, &b);
      p->ca[p->nclip] = -b.t1; p->cb[p->nclip] = b.t2; p->nclip++;
    }
    key[i] = wrap512(off[i] - phi);
    if (key[i] < 0) key[i] = -key[i];
  }
  for (int i = 1; i < n; i++)          // furthest round from the viewpoint first
    for (int k = i; k > 0 && key[k] > key[k - 1]; k--) {
      ViewPass tp = out[k]; out[k] = out[k - 1]; out[k - 1] = tp;
      float tk = key[k]; key[k] = key[k - 1]; key[k - 1] = tk;
    }
  return n;
}

static int page_now(void) { return rw(lin(cpu.s[DS], 0x3C65)) >= PAGE1; }

static void picture_done(void);
static void capture_done(void);
static int cap_on;
static void on_return(void) {
  if (busy_clear) {
    // the cleared view: one colour per row, read back from the page itself
    ViewFrame *f = &vf[busy_page];
    for (int y = 0; y < VH; y++) f->row[y] = ega_get_pixel((uint32_t)(busy_page ? PAGE1 : 0) + (uint32_t)(VY + y) * 40 + VX / 8, 7);
    if (view_log) {
      fprintf(view_log, "F %llu %.1f page %d rows", (unsigned long long)frames, machine_ms(), busy_page);
      for (int y = 0; y < VH; y++) if (!y || f->row[y] != f->row[y - 1]) fprintf(view_log, " %d:%d", y, f->row[y]);
      fprintf(view_log, "\n");
    }
  }
  picture_done();
  if (cap_on) capture_done();
  busy = busy_clear = 0;
}
static void enter(void) {              // one of the view's own routines begins: note where it will return to
  cpu_add_hook(lin(cpu.s[CS], rw(lin(cpu.s[SS], cpu.r[SP]))), on_return);
  busy = 1;
}

// ---- creatures and objects ----
// 2CAD:69BF draws a picture at any size. In: ES = the picture's segment, SI = where its pixels start, CX =
// a table of column starts (0, L, 2L...: L bytes a column), BP = the scale as a step through the picture
// (256 = full size, 512 = half), AX, BX = where it goes in the view, [ES:100h] and [ES:102h] = how many
// columns and rows to draw. Pixels are kept in columns, two to a byte (even rows the top half of the byte,
// through a table at ES:0; odd rows the bottom half), 0 = clear. Column i on screen takes picture column
// ((i + 1) * BP) / 256, and the same down the rows. Here the whole picture is read out at its full size.
//
// Where a picture stands in the world: the game turns its middle point round the player like a wall corner
// (2CAD:991C), then works out its size from the distance (the step is the distance / 4) and puts its middle
// at the point's place on screen. 2CAD:85F7 is where that work starts for an object (DI = its record, ES:SI
// = the picture, with its width and height in the two bytes before the pixels, BX = its height from the
// eye); 2CAD:848C the same for a walking creature (DI = the creature, its record at DI + 26h). Each is
// remembered by its record, and found again when the record is drawn.
// The game measures a picture's point from the player's place but the walls from the swaying view point,
// so its objects shift a few units against the walls as the player walks. Here both are measured from the
// view point (wdx, wdz), which keeps an object still against the walls.
//
// Walking creatures are drawn by a routine of their own (2CAD:6B9C, two pictures laid together). What it
// writes to the screen is caught as it is written and kept as a picture, at the size the game drew it.
typedef struct { uint16_t rec, seg, hdr; int has_hdr; float dx, dz, h, wdx, wdz; } SprW;
static SprW sprw[96];
static int nsprw;
static struct { int on, page, x, y, w, h, step, c0, r0, sw, sh; const uint8_t *pix; } spr_check;
static uint64_t spr_seen, spr_caught, spr_checked_px, spr_wrong_px, spr_world, spr_whole, spr_mid_checked, spr_mid_off, cre_seen, cre_caught, spr_glide;
static uint8_t cap_mask[8000];
static int cap_page;
static uint16_t cap_rec;

static void from_view_point(SprW *s) {
  uint32_t d = lin(cpu.s[DS], 0);
  s->wdx = s->dx + (float)(int16_t)(rw(d + 0x2A1A) - rw(d + 0xAB46));
  s->wdz = s->dz + (float)(int16_t)(rw(d + 0xAB48) - rw(d + 0x2A1E));
}
static void on_object_build(void) {    // 2CAD:85F7
  if (!rot.ok || rot.xi != (int16_t)cpu.r[AX] || rot.zi != (int16_t)cpu.r[DX] || nsprw >= 96) return;
  SprW *s = &sprw[nsprw++];
  s->rec = cpu.r[DI]; s->seg = cpu.s[ES]; s->hdr = cpu.r[SI]; s->has_hdr = 1;
  s->dx = rot.dx; s->dz = rot.dz; s->h = (float)(int16_t)cpu.r[BX];
  from_view_point(s);
}
static void on_creature_build(void) {  // 2CAD:848C
  if (!rot.ok || rot.xi != (int16_t)cpu.r[AX] || rot.zi != (int16_t)cpu.r[DX] || nsprw >= 96) return;
  SprW *s = &sprw[nsprw++];
  s->rec = (uint16_t)(cpu.r[DI] + 0x26); s->seg = cpu.s[ES]; s->hdr = 0; s->has_hdr = 0;
  s->dx = rot.dx; s->dz = rot.dz;
  s->h = (float)(0x100 - (int16_t)rw(lin(cpu.s[DS], (uint16_t)(cpu.r[DI] + 4))) + (int16_t)rw(lin(cpu.s[DS], 0xAB4A)));
  from_view_point(s);
}
static const SprW *sprw_find(uint16_t rec) {
  if (rec) for (int i = nsprw - 1; i >= 0; i--) if (sprw[i].rec == rec) return &sprw[i];
  return NULL;
}
static const ViewSprite *before_sprite(int page, uint64_t serial, uint16_t rec) {
  const ViewFrame *o = &vf[!page];
  if (!rec || !o->valid || o->serial + 1 != serial) return NULL;
  for (int i = 0; i < o->nspr; i++) if (o->spr[i].known && o->spr[i].id == rec) return &o->spr[i];
  for (int k = 0; k < VIEW_SIDES; k++) {
    const ViewFrame *sv = &side[!page][k];
    if (!sv->valid || !sv->ready || sv->serial != o->serial) continue;
    for (int i = 0; i < sv->nspr; i++) if (sv->spr[i].known && sv->spr[i].id == rec) return &sv->spr[i];
  }
  return NULL;
}
// Put a caught picture in the frame's list. page: the page of the frame it belongs to. x, y, w, h: what the game drew; rx, ry, rw_, rh: where the
// whole kept picture goes. s: where it stands in the world, when known.
static void add_picture(ViewFrame *f, int page, int x, int y, int w, int h, float rx, float ry, float rw_, float rh, const SprW *s, uint16_t rec) {
  ViewSprite *sp = &f->spr[f->nspr];
  ViewItem *it = &f->it[f->n++];
  memset(it, 0, sizeof *it);
  it->kind = 2;
  it->v[0] = (int16_t)x; it->v[1] = (int16_t)y; it->v[2] = (int16_t)w; it->v[3] = (int16_t)h; it->v[4] = (int16_t)f->nspr++;
  it->f[0] = rx; it->f[1] = ry; it->f[2] = rw_; it->f[3] = rh;
  sp->known = 0; sp->id = rec;
  if (!s || !f->posed) return;
  ViewPose q;
  pose_at(f->angle, &q);
  float xr = s->dx * q.t1 - s->dz * q.t2, zr = s->dx * q.t2 + s->dz * q.t1;
  if (zr < 16) return;
  it->solid = 1;
  it->w[0] = s->wdx; it->w[1] = s->wdz; it->w[2] = s->h; it->w[6] = zr;
  it->f[4] = 96 + 256 * xr / zr; it->f[5] = 69 + 256 * s->h / zr;
  sp->known = 1; sp->wx = f->cam_x + s->wdx; sp->wz = f->cam_z - s->wdz; sp->wh = s->h - f->eye;
  spr_world++;
  // the same object in the frame before (in its own list or a side view's): how far it has moved by itself since then
  const ViewSprite *q2 = before_sprite(page, f->serial, rec);
  if (!q2) return;
  float mx = sp->wx - q2->wx, mz = sp->wz - q2->wz, mh = sp->wh - q2->wh;
  if (mx > 96 || mx < -96 || mz > 96 || mz < -96 || mh > 96 || mh < -96) return;
  it->w[3] = mx; it->w[4] = mz; it->w[5] = mh; it->w[7] = 1;
  if (mx != 0 || mz != 0) spr_glide++;
}

static void on_picture(void) {
  int step = cpu.r[BP];
  if (!step) return;
  spr_seen++;
  int page = page_now();
  ViewFrame *f = frame_of(page);
  uint32_t sb = lin(cpu.s[ES], 0);
  int w = rw(sb + 0x100), h = rw(sb + 0x102), x = (int16_t)cpu.r[AX], y = (int16_t)cpu.r[BX];
  uint16_t tab = cpu.r[CX], si = cpu.r[SI];
  int col = rw(sb + (uint16_t)(tab + 2));                 // bytes in one column of the picture
  int sw = ((w * step) >> 8) + 1, sh = ((h * step) >> 8) + 1;
  if (view_log) fprintf(view_log, "S x %d y %d w %d h %d step %d picture %d x %d column %d table %d %d %d\n", x, y, w, h, step, sw, sh, col,
                        rw(sb + tab), col, rw(sb + (uint16_t)(tab + 4)));
  if (!f->valid || w < 1 || w > 192 || h < 1 || h > 200 || col < 1 || rw(sb + tab) != 0 || rw(sb + (uint16_t)(tab + 4)) != 2 * col) return;
  // the whole picture, when its start is known: the game begins further in when it is cut off at the view's edge
  const SprW *s = sprw_find(cur_rec);
  int c0 = 0, r0 = 0, pw = sw, ph = sh, whole = 0;
  uint16_t base = si;
  if (s && s->has_hdr && s->seg == cpu.s[ES]) {
    int W = mem[sb + s->hdr], H = mem[sb + (uint16_t)(s->hdr + 1)], off = (uint16_t)(si - (uint16_t)(s->hdr + 2));
    if (W >= 1 && H >= 1 && H <= 2 * col && off / col < W && 2 * (off % col) < H) {
      c0 = off / col; r0 = 2 * (off % col); pw = W; ph = H; base = (uint16_t)(s->hdr + 2);
      spr_whole++; whole = 1;
    }
  }
  if (pw > 512 || ph > 2 * col + 1 || f->nspr >= VIEW_SPRITES || f->n >= VIEW_MAX || f->pool_used + pw * ph > VIEW_POOL) return;
  ViewSprite *sp = &f->spr[f->nspr];
  sp->w = pw; sp->h = ph; sp->off = f->pool_used; sp->step = step;
  uint8_t *out = f->pool + sp->off;
  for (int r = 0; r < ph; r++)
    for (int c = 0; c < pw; c++) {
      uint8_t b = mem[sb + (uint16_t)(base + c * col + (r >> 1))];
      out[r * pw + c] = (r & 1) ? (b & 15) : (mem[sb + b] & 15);
    }
  f->pool_used += pw * ph;
  // the game shows picture column ((i + 1) * step) / 256 at view column x + i: taking the middle of each
  // view pixel, picture column c starts at x + c * 256 / step - 0.5
  float g = 256.0f / step;
  add_picture(f, in_side ? window_page : page, x, y, w, h, x - c0 * g - 0.5f, y - r0 * g - 0.5f, pw * g, ph * g, s, cur_rec);
  ViewItem *it = &f->it[f->n - 1];
  if (it->solid && whole) {             // the whole picture, and its place in the world, are known
    if (c0 == 0 && r0 == 0 && x > 0 && y > 0 && x + w < VW && y + h < VH) {   // check: the picture's middle is where the game put it
      float mx = it->f[0] + it->f[2] / 2 - it->f[4], my = it->f[1] + it->f[3] / 2 - it->f[5];
      spr_mid_checked++;
      if (mx > 2 || mx < -2 || my > 2 || my < -2) spr_mid_off++;
    }
    // The game puts the picture on whole pixels and sizes it in whole steps, which makes it twitch by up to
    // a pixel from frame to frame. Its exact place: its middle on its point, its size straight from the distance.
    float ge = 1024.0f / it->w[6];
    it->f[2] = pw * ge; it->f[3] = ph * ge;
    it->f[0] = it->f[4] - it->f[2] / 2; it->f[1] = it->f[5] - it->f[3] / 2;
  }
  spr_caught++;
  spr_check.on = 1; spr_check.page = page; spr_check.x = x; spr_check.y = y; spr_check.w = w; spr_check.h = h; spr_check.step = step;
  spr_check.c0 = c0; spr_check.r0 = r0; spr_check.sw = pw; spr_check.sh = ph; spr_check.pix = out;
  enter();
}
// After the game has drawn the picture: every solid pixel read out above must be what is now on the page.
static void check_picture(void) {
  spr_check.on = 0;
  for (int j = 0; j < spr_check.h; j++)
    for (int i = 0; i < spr_check.w; i++) {
      int c = spr_check.c0 + (((i + 1) * spr_check.step) >> 8), r = spr_check.r0 + (((j + 1) * spr_check.step) >> 8), px = spr_check.x + i, py = spr_check.y + j;
      if (c >= spr_check.sw || r >= spr_check.sh || px < 0 || px >= VW || py < 0 || py >= VH) continue;
      uint8_t want = spr_check.pix[r * spr_check.sw + c];
      if (!want) continue;
      spr_checked_px++;
      if (ega_get_pixel((uint32_t)(spr_check.page ? PAGE1 : 0) + (uint32_t)(VY + py) * 40 + (uint32_t)((VX + px) >> 3), 7 - ((VX + px) & 7)) != want) spr_wrong_px++;
    }
}
static void picture_done(void) { if (spr_check.on) check_picture(); }

static void on_creature(void) {        // 2CAD:6B9C: a walking creature is about to be drawn
  cre_seen++;
  if (cap_on || busy || !frame_of(page_now())->valid) return;
  cap_on = 1; cap_page = page_now(); cap_rec = cur_rec;
  memset(cap_mask, 0, sizeof cap_mask);
  enter();
}
static void capture_done(void) {       // it has been drawn: keep what it wrote inside the view as a picture
  cap_on = 0;
  ViewFrame *f = frame_of(cap_page);
  uint32_t pg = cap_page ? PAGE1 : 0;
  int x0 = VW, x1 = -1, y0 = VH, y1 = -1;
  for (int y = 0; y < VH; y++)
    for (int x = 0; x < VW; x++)
      if (cap_mask[(VY + y) * 40 + ((VX + x) >> 3)] & (0x80 >> ((VX + x) & 7))) {
        if (x < x0) x0 = x;
        if (x > x1) x1 = x;
        if (y < y0) y0 = y;
        if (y > y1) y1 = y;
      }
  if (x1 < 0) return;
  int w = x1 - x0 + 1, h = y1 - y0 + 1;
  if (!f->valid || f->nspr >= VIEW_SPRITES || f->n >= VIEW_MAX || f->pool_used + w * h > VIEW_POOL) {
    if (!in_side) for (int i = 0; i < 8000; i++) other[cap_page][i] |= cap_mask[i];       // no room: leave the game's own pixels on show
    return;
  }
  ViewSprite *sp = &f->spr[f->nspr];
  sp->w = w; sp->h = h; sp->off = f->pool_used; sp->step = 256;
  uint8_t *out = f->pool + sp->off;
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++) {
      int px = VX + x0 + x, py = VY + y0 + y;
      uint32_t o = (uint32_t)py * 40 + (uint32_t)(px >> 3);
      out[y * w + x] = (cap_mask[o] & (0x80 >> (px & 7))) ? (uint8_t)(0x10 | ega_get_pixel(pg + o, 7 - (px & 7))) : 0;
    }
  f->pool_used += w * h;
  add_picture(f, in_side ? window_page : cap_page, x0, y0, w, h, (float)x0, (float)y0, (float)w, (float)h, sprw_find(cap_rec), cap_rec);
  cre_caught++;
}

static void map_gone(int page);
static void on_clear(void) {
  busy_page = page_now();
  ViewFrame *f = &vf[busy_page];
  ViewFrame *o = &vf[!busy_page];
  // the frame about to be wiped goes with its side views
  for (int k = 0; k < VIEW_SIDES; k++) side[busy_page][k].valid = 0;
  if (window_open && window_page == busy_page) window_open = 0;
  f->sides_done = 0; f->ready_ms = 0; f->walked = 0;
  map_gone(busy_page);
  f->n = 0; f->valid = 1; f->serial = ++frames;
  f->nspr = 0; f->pool_used = 0;
  // where the player was for the frame before (it is on the other page, drawn one tick ago)
  f->has_prev = o->valid && o->posed && o->serial + 1 == f->serial;
  f->p_cam_x = o->cam_x; f->p_cam_z = o->cam_z; f->p_angle = o->angle; f->p_eye = o->eye;
  f->posed = 0; f->mouse_steps = last_read_steps; f->mouse_rem = last_read_rem;
  cur = f;
  ncorner = 0; rot.ok = 0;
  open_id = 0; cur_rec = 0; cur_id = -1; nsprw = 0;
  extern void view_cull_reset(void);
  view_cull_reset();
  for (int y = VY; y < VY + VH; y++) memset(other[busy_page] + y * 40 + VX / 8, 0, VW / 8);
  enter();
  busy_clear = 1;
}
// Fill an item from the whole numbers the game draws with. 0 = not a plain colour (let the game's own pixels show).
static int fill(ViewItem *it, const ViewFrame *f, int kind, int owner, int which, int a, int b, int c, int d, int e, int g, int colour) {
  if (colour > 15) return 0;
  memset(it, 0, sizeof *it);
  it->kind = (uint8_t)kind; it->colour = (uint8_t)colour;
  it->v[0] = (int16_t)a; it->v[1] = (int16_t)b; it->v[2] = (int16_t)c; it->v[3] = (int16_t)d; it->v[4] = (int16_t)e; it->v[5] = (int16_t)g;
  if (kind == 0) {
    int s1 = corner_at(owner, which, a, c, e, &it->f[0], &it->f[2], &it->f[4], it->w);
    int s2 = corner_at(owner, which, b, d, g, &it->f[1], &it->f[3], &it->f[5], it->w + 4);
    it->solid = (uint8_t)(!s1 || !s2 ? 0 : s1 == 2 || s2 == 2 ? 2 : 1);
  } else it->solid = (uint8_t)corner_at(owner, which, a, b, c, &it->f[0], &it->f[1], &it->f[2], it->w);
  if (it->solid == 1 && f->posed) {    // check: placed again from the frame's own viewpoint, it must land where it was
    ViewPose p; float o[6]; int cut;
    pose_at(f->angle, &p);
    if (place(&p, it, o, &cut) && !cut) {
      place_checked++;
      for (int i = 0; i < (kind == 0 ? 6 : 3); i++) if (o[i] - it->f[i] > 0.05f || it->f[i] - o[i] > 0.05f) { place_wrong++; break; }
    }
  }
  return 1;
}
static void add(int kind, int which, int a, int b, int c, int d, int e, int g, int colour) {
  ViewFrame *f = frame_of(page_now());
  if (colour > 15 || !f->valid) return;          // not a plain colour: let the game's own pixels show
  if (f->n >= VIEW_MAX) { dropped++; return; }
  fill(&f->it[f->n++], f, kind, cur_id, which, a, b, c, d, e, g, colour);
  enter();
}
static void on_slab(void) {
  uint32_t p = lin(cpu.s[CS], 0x4CA9);
  int c = cpu.r[CX] >> 8;
  if (view_log) fprintf(view_log, "T %d %d %d %d %d %d %d\n", (int16_t)rw(p), (int16_t)rw(p + 2), (int16_t)rw(p + 4), (int16_t)rw(p + 6),
                        (int16_t)rw(p + 8), (int16_t)rw(p + 10), c);
  add(0, slab_no++, (int16_t)rw(p), (int16_t)rw(p + 2), (int16_t)rw(p + 4), (int16_t)rw(p + 6), (int16_t)rw(p + 8), (int16_t)rw(p + 10), c);
}
static void on_edge(void) {
  if (view_log) fprintf(view_log, "L %d %d %d %d\n", (int16_t)cpu.r[AX], (int16_t)cpu.r[BX], (int16_t)cpu.r[CX], cpu.r[DX] & 255);
  add(1, 0, (int16_t)cpu.r[AX], (int16_t)cpu.r[BX], (int16_t)cpu.r[CX], 0, 0, 0, cpu.r[DX] & 255);
  edge_no++;
}

// ---- walls the game leaves out ----
// When the game puts a wall in its list (2CAD:8251) it leaves out any wall whose whole pixels across fall
// inside those of a nearer wall, as hidden. With whole pixels that is true. With the fractions kept it
// isn't quite: looking along a wall, its far pieces are each less than a pixel wide and the game drops
// some of them, which shows as hairline gaps. So the walls it drops are kept here (the one being put in,
// dropped at 2CAD:82C3; one already in the list, taken out at 2CAD:8288) and put back at their place in
// the order when the list is walked: before the first thing that is no further away.
// A plain wall's record: +0 distance (the order), +2 its drawing routine (82E9), +8 how many faces (1 or 2),
// +A colour, +C x1, +E x2, +10 top1, +12 top2, +14 bottom1, +16 bottom2, and for a second face +18 x, +1C
// top, +20 bottom (drawn from corner 1 to there).
#define CULL_MAX 400
static struct { int key, first, n, done; } cull[CULL_MAX];
static ViewItem cull_it[CULL_MAX * 5];
static int ncull, ncull_it;
static uint64_t culled_walls, culled_shown;

void view_cull_reset(void) { ncull = ncull_it = 0; }
static int id_of(uint16_t rec) {
  int n = open_id < MAXREC ? open_id : MAXREC;
  for (int i = n - 1; i >= 0; i--) if (rec_of[i] == rec) return i;
  return -1;
}
static void keep_culled(uint16_t rec) {
  if (!cur || !cur->valid || ncull >= CULL_MAX) return;
  uint32_t r = lin(cpu.s[DS], rec);
  int faces = rw(r + 8), colour = mem[r + 0xA];
  if (rw(r + 2) != 0x82E9 || faces < 1 || faces > 2 || colour > 15) return;
  int id = id_of(rec), first = ncull_it;
#define W(o) ((int16_t)rw(r + (o)))
  if (fill(&cull_it[ncull_it], cur, 0, id, 0, W(0xC), W(0xE), W(0x10), W(0x12), W(0x14), W(0x16), colour)) ncull_it++;
  if (faces == 2 && fill(&cull_it[ncull_it], cur, 0, id, 1, W(0xC), W(0x18), W(0x10), W(0x1C), W(0x14), W(0x20), colour)) ncull_it++;
  if (rw(lin(cpu.s[DS], 0xAD02))) {    // edge lines are on: one shade darker, as the game picks it
    int ec = colour - 1;
    if (ec == 1) ec = 0;
    if (ec >= 0) {
      if (fill(&cull_it[ncull_it], cur, 1, id, 0, W(0xC), W(0x10), W(0x14), 0, 0, 0, ec)) ncull_it++;
      if (fill(&cull_it[ncull_it], cur, 1, id, 0, W(0xE), W(0x12), W(0x16), 0, 0, 0, ec)) ncull_it++;
      if (faces == 2 && fill(&cull_it[ncull_it], cur, 1, id, 0, W(0x18), W(0x1C), W(0x20), 0, 0, 0, ec)) ncull_it++;
    }
  }
  cull[ncull].key = W(0); cull[ncull].first = first; cull[ncull].n = ncull_it - first; cull[ncull].done = 0;
#undef W
  ncull++;
  culled_walls++;
}
static void emit_culled(int min_key) { // put back the dropped walls that are at least this far away, furthest first
  for (;;) {
    int best = -1;
    for (int i = 0; i < ncull; i++) if (!cull[i].done && cull[i].key >= min_key && (best < 0 || cull[i].key > cull[best].key)) best = i;
    if (best < 0) return;
    cull[best].done = 1;
    for (int i = 0; i < cull[best].n; i++) {
      if (cur->n >= VIEW_MAX) { dropped++; continue; }
      cur->it[cur->n++] = cull_it[cull[best].first + i];
    }
    culled_shown++;
  }
}
// ---- wall faces too thin for the game ----
// The plain wall builder (2CAD:928E, one call for each wall square) works out the square's nearest corner
// and then, for each of its two faces that isn't against another wall square, the face's far corner. It
// keeps a face only if the far corner's whole pixel is on the right side of the near corner's; one of the
// two tests in each of its four versions is a strict one, so a face that faces the player but is less than
// a pixel wide is left out, and with no face left the whole wall is (2CAD:96F9). Looking along a wall
// from close by, that leaves slits between its far pieces with the ceiling and floor showing through.
// Here such a face is made from its two corners, which the game did work out: kept like a wall the game
// dropped as hidden and put back in the order by the square's distance. Top and bottom are the builder's
// own (256 above and below the eye line, plus DS:AB4A), the colour is the builder's (the table at DS:AB4E
// by the square's distance / 512).
static uint16_t plain_rec;             // the record the plain wall builder is filling (0 = not in it)
static int plain_first;                // the first corner it worked out
static float plain_mx, plain_mz;       // the middle of its square, from the eye
static uint64_t thin_faces;
static void on_plain_wall(void) {      // 2CAD:928E
  plain_rec = 0;
  if (!cur || !cur->valid || !rot.ok) return;
  plain_rec = cpu.r[DI]; plain_first = ncorner; plain_mx = rot.dx; plain_mz = rot.dz;
}
static void on_plain_done(void) {      // 2CAD:96F9
  uint16_t rec = plain_rec;
  plain_rec = 0;
  if (!rec || rec != cpu.r[DI] || !cur || !cur->valid || plain_first >= ncorner) return;
  const Corner *a = &corner[plain_first];
  if (!a->known || !a->front || a->ny < 2) return;
  uint32_t d = lin(cpu.s[DS], 0), r = d + rec;
  int colour = mem[d + (uint16_t)(0xAB4E + (((int8_t)mem[r + 1] >> 1) & 15))];
  if (colour > 15) return;
  float eye = (float)(int16_t)rw(d + 0xAB4A), ht = eye - 256, hb = eye + 256;
  for (int i = plain_first + 1; i < ncorner && ncull < CULL_MAX; i++) {
    const Corner *b = &corner[i];
    if (b->ny || !b->known || !b->front || b->xi != a->xi) continue;       // a far corner the game gave up on, on the same whole pixel
    // it faces the player when the eye and the square's middle are on opposite sides of it
    float ex = b->dx - a->dx, ez = b->dz - a->dz;
    float se = ex * (0 - a->dz) - ez * (0 - a->dx), sm = ex * (plain_mz - a->dz) - ez * (plain_mx - a->dx);
    if (!(se * sm < 0)) continue;
    int first = ncull_it;
    for (int k = 0; k < 3; k++) {
      if (k && !rw(d + 0xAD02)) break;                                     // edge lines are off
      ViewItem *it = &cull_it[ncull_it++];
      memset(it, 0, sizeof *it);
      it->solid = 1;
      if (k == 0) {
        it->kind = 0; it->colour = (uint8_t)colour;
        it->v[0] = (int16_t)a->xi; it->v[1] = (int16_t)b->xi; it->v[2] = it->v[3] = (int16_t)a->yi[0]; it->v[4] = it->v[5] = (int16_t)a->yi[1];
        it->f[0] = a->xf; it->f[1] = b->xf; it->f[2] = 69 + 256 * ht / a->zf; it->f[3] = 69 + 256 * ht / b->zf; it->f[4] = 69 + 256 * hb / a->zf; it->f[5] = 69 + 256 * hb / b->zf;
        it->w[0] = a->dx; it->w[1] = a->dz; it->w[2] = ht; it->w[3] = hb; it->w[4] = b->dx; it->w[5] = b->dz; it->w[6] = ht; it->w[7] = hb;
      } else {
        const Corner *c = k == 1 ? a : b;
        int ec = colour - 1;
        if (ec == 1) ec = 0;
        if (ec < 0) { ncull_it--; break; }
        it->kind = 1; it->colour = (uint8_t)ec;
        it->v[0] = (int16_t)c->xi; it->v[1] = (int16_t)a->yi[0]; it->v[2] = (int16_t)a->yi[1];
        it->f[0] = c->xf; it->f[1] = 69 + 256 * ht / c->zf; it->f[2] = 69 + 256 * hb / c->zf;
        it->w[0] = c->dx; it->w[1] = c->dz; it->w[2] = ht; it->w[3] = hb;
      }
    }
    cull[ncull].key = (int16_t)rw(r); cull[ncull].first = first; cull[ncull].n = ncull_it - first; cull[ncull].done = 0;
    ncull++;
    thin_faces++;
  }
}

static void on_insert(void) {          // 2CAD:8251: DI = the record going into the list
  if (open_id < MAXREC) rec_of[open_id] = cpu.r[DI];
  open_id++;
}
static void on_drop_new(void) { keep_culled(cpu.r[DI]); }      // 2CAD:82C3
static void on_drop_old(void) { keep_culled(cpu.r[BX]); }      // 2CAD:8288
static void on_walk(void) {            // 2CAD:8092: SI = the record about to be drawn
  cur_rec = cpu.r[SI]; cur_id = id_of(cur_rec); slab_no = edge_no = 0;
  if (cur && cur->valid && ncull) emit_culled((int16_t)rw(lin(cpu.s[DS], cur_rec)));
}
static void on_walk_end(void) {        // 2CAD:809D
  if (cur && cur->valid && ncull) emit_culled(-32768);
  if (!in_side) c_walked = 1;
  cur_rec = 0; cur_id = -1;
}

// ---- side views: borrowing the machine ----
// Everything the drawing hooks keep while a list is being built, kept and put back round a side view.
static uint8_t keepbuf[520000];
static size_t keep_all(int mode) {     // 0 = keep, 1 = put back, 2 = only say how big
  size_t at = 0;
#define K(v) do { if (mode == 0) memcpy(keepbuf + at, &v, sizeof v); else if (mode == 1) memcpy(&v, keepbuf + at, sizeof v); at += sizeof v; } while (0)
  K(corner); K(ncorner); K(rot); K(cur); K(game_ds); K(rec_of); K(open_id); K(cur_rec); K(cur_id); K(slab_no); K(edge_no);
  K(sprw); K(nsprw); K(cull); K(cull_it); K(ncull); K(ncull_it); K(busy); K(busy_clear); K(busy_page); K(spr_check);
  K(cap_on); K(cap_page); K(cap_rec); K(cap_mask);
#undef K
  return at;
}
static struct { CPU cpu; uint8_t mem[0x110000]; } snap;
static int run_until(uint16_t ip, uint16_t sp, long limit) {
  while (limit-- > 0) {
    if (cpu.s[CS] == 0x2CAD && cpu.ip == ip && cpu.r[SP] == sp) return 1;
    if (!cpu.running || machine_sandbox != 1) return 0;
    cpu_step();
  }
  return 0;
}
// Work out side view k of the frame on page window_page: the game's list builder (2CAD:80A0) and list
// walk (2CAD:8084), called as the game's main loop calls them, with the view angle turned.
static void side_run(int k) {
  ViewFrame *c = &vf[window_page], *sv = &side[window_page][k];
  uint32_t d = lin(build_regs.s[DS], 0);
  snap.cpu = cpu; memcpy(snap.mem, mem, sizeof snap.mem); ega_snapshot(0); keep_all(0);
  machine_sandbox = 1; in_side = 1; tgt_frame = sv;
  sv->valid = 1; sv->serial = c->serial; sv->n = 0; sv->nspr = 0; sv->pool_used = 0; sv->posed = 0; sv->has_prev = 0;
  sv->off = side_off[k]; sv->ready = 0;
  cur = sv; ncorner = 0; rot.ok = 0; open_id = 0; cur_rec = 0; cur_id = -1; nsprw = 0; ncull = ncull_it = 0;
  busy = busy_clear = 0; cap_on = 0; spr_check.on = 0;
  cpu = build_regs; cpu.halted = 0; cpu.int_delay = 0;
  ega_regs(1);
  ww(d + 0xAB44, (uint16_t)(((int)c->angle + (int)side_off[k]) & 0x1FF));
  uint16_t sp0 = cpu.r[SP];
  int ok = 0;
  cpu.r[SP] = (uint16_t)(sp0 - 2); ww(lin(cpu.s[SS], cpu.r[SP]), 0x01F8); cpu.s[CS] = 0x2CAD; cpu.ip = 0x80A0;
  if (run_until(0x01F8, sp0, 2000000)) {
    cpu.r[SP] = (uint16_t)(sp0 - 2); ww(lin(cpu.s[SS], cpu.r[SP]), 0x01FB); cpu.ip = 0x8084;
    ok = run_until(0x01FB, sp0, 2000000);
  }
  if (machine_sandbox != 1 || !sv->posed) ok = 0;
  cpu = snap.cpu; memcpy(mem, snap.mem, sizeof snap.mem); ega_snapshot(1); keep_all(1);
  machine_sandbox = 0; in_side = 0; tgt_frame = NULL;
  sv->ready = ok;
  if (ok) sides_built++; else { sv->valid = 0; sides_failed++; }
}
static void on_build(void) {           // 2CAD:01F5: the game's main loop calls its list builder
  if (in_side) return;
  if (busy) on_return();               // this is also where the view's clearing routine comes back to (one hook to an address)
  build_regs = cpu; have_build_regs = 1; c_walked = 0;
  ega_regs(0);
}
static void on_built(void) {           // 2CAD:01FB: the frame's own walls have been built and drawn
  if (in_side) return;
  int page = page_now();
  ViewFrame *c = &vf[page];
  window_open = 0;
  if (!c->valid || cur != c) return;
  c->walked = c_walked;
  if (!view_smooth || !have_build_regs || !c->posed || !c_walked) { c->sides_done = 1; c->ready_ms = machine_ms(); return; }
  window_open = 1; window_page = page; window_serial = c->serial; side_next = 0;
}
static void on_logic(void) {           // 2CAD:00DA: the clock has ticked (the game waits for it at 00D3) and the game starts on its next frame
  if (in_side || !window_open) return;
  window_open = 0;
  ViewFrame *c = &vf[window_page];
  if (c->valid && c->serial == window_serial && !c->sides_done) { c->sides_done = 1; c->ready_ms = machine_ms(); }
  sets_short++;
}
int view_side_due(void) { return window_open && side_next < VIEW_SIDES; }
void view_side_build(void) {
  if (!view_side_due()) return;
  ViewFrame *c = &vf[window_page];
  uint32_t d = lin(build_regs.s[DS], 0);
  // only while the game still stands where the frame was drawn from
  int ok = c->valid && c->serial == window_serial && view_smooth && (rw(d + 0xAB44) & 0x1FF) == (int)c->angle &&
           rw(d + 0xAB46) == (uint16_t)c->cam_x && rw(d + 0xAB48) == (uint16_t)c->cam_z;
  if (ok) side_run(side_next);
  side_next++;
  // with the nearer pair the frame can be drawn; the outer pair joins it as it comes
  if ((!ok || side_next == 2) && c->valid && c->serial == window_serial && !c->sides_done) { c->sides_done = 1; c->ready_ms = machine_ms(); }
  if (ok && side_next < VIEW_SIDES) return;
  window_open = 0;
  if (ok) sets_whole++; else sets_short++;
}

// ---- the pointer ----
// The game draws its pointer once a frame (2CAD:6791; the VGA version starts at 2CAD:6810), so it moves 18
// times a second. Here the runner draws it instead, for every picture, where the mouse has it right now:
// the game's own place for it (DS:4279, 427B) plus the mouse movement the game hasn't taken yet (the
// controls move it a quarter of a pixel per mouse unit and carry the remainder).
// The game's routine first copies what is under the pointer (16 rows of 3 bytes) to spare screen memory
// at 1F50h, then draws one of three pictures (DS:6820 in the 3D view, 7720 elsewhere, 6FA0 while carrying
// something on the right), each kept ready-shifted eight ways: 16 rows of 3 screen bytes, each byte as a
// mask and four colour planes. What was under it is used to take the game's own pointer out of its picture.
typedef struct { int valid, x, y; uint32_t base; uint16_t pic; uint8_t under[16][24]; } PtrState;
static PtrState ptr[2];
static int ptr_busy, ptr_page, ptr_hooks;
static double ptr_last_ms = -1e9;
static uint16_t ptr_last_pic;
static uint64_t ptr_drawn;
static void on_pointer_done(void) {
  if (!ptr_busy) return;
  ptr_busy = 0;
  PtrState *q = &ptr[ptr_page];
  for (int r = 0; r < 16; r++)
    for (int c = 0; c < 24; c++) q->under[r][c] = ega_get_pixel((uint32_t)(0x1F50 + r * 3 + (c >> 3)), 7 - (c & 7));
  q->valid = 1;
  ptr_last_ms = machine_ms(); ptr_last_pic = q->pic;
  ptr_drawn++;
}
static void on_pointer(void) {         // 2CAD:6810
  if (in_side) return;
  uint32_t d = lin(cpu.s[DS], 0);
  ptr_page = page_now();
  PtrState *q = &ptr[ptr_page];
  q->valid = 0; q->x = rw(d + 0x4279); q->y = rw(d + 0x427B); q->pic = rw(d + 0x4277);
  q->base = (uint32_t)(q->y * 40 + (q->x >> 3));
  ptr_busy = 1;
  cpu_add_hook(lin(cpu.s[CS], rw(lin(cpu.s[SS], cpu.r[SP]))), on_pointer_done);
}
static uint16_t pointer_picture(uint32_t d, int x, int y) {       // as the game chooses it
  int carrying = rw(d + 0xB2C8) != 0;
  if (rw(d + 0x37B7)) return carrying ? 0x6FA0 : 0x7720;
  if (x < 0x30) return 0x7720;
  if (x >= 0x100) return carrying ? 0x6FA0 : 0x7720;
  if (y >= 0x90 || mem[d + 0xB2E6]) return 0x7720;
  return 0x6820;
}
int view_pointer(float *x, float *y, uint8_t *pic) {
  if (!ptr_hooks || ega_mode() != 0x0D || machine_ms() - ptr_last_ms > 150) return 0;
  uint32_t d = lin(game_ds, 0);
  int gx = (int16_t)rw(d + 0x4279), gy = (int16_t)rw(d + 0x427B);
  float fx, fy;
  if (controls_acct_lin && mouse_right_held() && !mem[d + 0xB2E6] && view_frame()) { fx = 0xA0; fy = 0x66; }   // turning: the controls keep it in the middle of the view
  else {
    int ax = controls_acct_lin ? (int16_t)rw(controls_acct_lin - 4) : 0, ay = controls_acct_lin ? (int16_t)rw(controls_acct_lin - 2) : 0;
    fx = gx + (ax + mouse_pending_dx()) / 4.0f; fy = gy + (ay + mouse_pending_dy()) / 4.0f;
  }
  if (fx < 0) fx = 0;
  if (fx > 311) fx = 311;
  if (fy < 0) fy = 0;
  if (fy > 196) fy = 196;
  *x = fx; *y = fy;
  // which picture: the game's own choice for where it last drew it, when that is understood, then the same rule for where it is now
  uint16_t at = ptr_last_pic;
  const PtrState *q = &ptr[ptr_page];
  if (pointer_picture(d, q->x, q->y) == q->pic) at = pointer_picture(d, (int)fx, (int)fy);
  uint32_t src = d + (uint16_t)(at + rw(d + 0x427D));
  for (int r = 0; r < 16; r++)
    for (int b = 0; b < 3; b++) {
      const uint8_t *e = mem + src + r * 15 + b * 5;
      for (int bit = 7; bit >= 0; bit--)
        pic[r * 24 + b * 8 + 7 - bit] = (e[0] >> bit) & 1 ? (uint8_t)(0x10 | ((e[1] >> bit) & 1) | (((e[2] >> bit) & 1) << 1) | (((e[3] >> bit) & 1) << 2) | (((e[4] >> bit) & 1) << 3)) : 0;
    }
  return 1;
}
void view_pointer_take(uint32_t *pix) {
  if (!ptr_hooks || ega_mode() != 0x0D) return;
  const PtrState *q = &ptr[ega_start() >= PAGE1];
  if (!q->valid) return;
  uint32_t pal[16];
  ega_palette(pal);
  for (int r = 0; r < 16; r++)
    for (int c = 0; c < 24; c++) {
      int x = (q->x & ~7) + c, y = q->y + r;
      if (x >= 0 && x < 320 && y >= 0 && y < 200) pix[y * 320 + x] = (pix[y * 320 + x] & 0xFF000000u) | pal[q->under[r][c] & 15];
    }
}

// ---- the hand-held map ----
// With the map item out, the game draws a 32 x 32 map into the view's bottom left corner every frame
// (2CAD:5EE2; the VGA version from 2CAD:5F13, at screen offset 10E9h: view x 8, y 102). First it dims what
// is there by clearing colour planes 0 and 1 of the whole square (all four planes when DS:3C4A is 0, which
// makes it black), then it draws its marks: four moving dots in colour 8, a pixel in colour 7 for every
// wall square round the player, and the player's own blinking dot.
// Left to itself that square shows the game's own chunky view (dimmed), which doesn't line up with the
// sharp one. So the routine's writes are not counted as "something else drew here": the marks are kept as a
// picture, and the window dims its own sharp view inside the square the same way and lays the marks on top.
#define MAP_OFF 0x10E9
typedef struct { int valid, keep; uint8_t mask[32][4]; uint8_t pix[32 * 32]; } MapState;
static MapState maps[2];
static int map_busy, map_page, map_hooks;
static uint64_t maps_drawn;
static void map_gone(int page) { maps[page].valid = 0; }
// The big map (window.c, the Tab key): the game's own hand-held map made large. It is offered only while
// the game is drawing its own, which it does when the map computer is on the player's back (DS:2BB6 is
// 0Eh) and has power (DS:198F), and it holds what the game's own shows: a mark for every map square with
// bit 80h set, and the player. walls: 80 x 50, 1 = marked. The player's place in squares, and the way
// they face as an angle of 512 steps a turn: 0 is towards lower x, 128 towards lower z (measured by
// turning and walking in a copy of a saved game).
static double map_seen_ms = -1e9;
int view_bigmap(uint8_t *walls, float *px, float *pz, float *angle) {
  if (!map_hooks || ega_mode() != 0x0D || machine_ms() - map_seen_ms > 300) return 0;
  uint32_t d = lin(0x1000, 0);
  for (int r = 0; r < 50; r++) {
    uint32_t row = d + rw(d + 0x1993 + r * 2);
    for (int c = 0; c < 80; c++) walls[r * 80 + c] = mem[row + c] >> 7;
  }
  *px = rw(d + 0x2A1A) / 256.0f; *pz = rw(d + 0x2A1E) / 256.0f; *angle = (float)(rw(d + 0xAB44) & 0x1FF);
  return 1;
}

static void on_map(void) {             // 2CAD:5F13
  if (in_side) return;
  map_seen_ms = machine_ms();
  map_page = page_now(); map_busy = 1;
  MapState *m = &maps[map_page];
  m->valid = 0; memset(m->mask, 0, sizeof m->mask);
  m->keep = rw(lin(cpu.s[DS], 0x3C4A)) ? 0x0C : 0;
}
static void on_map_done(void) {        // 2CAD:60B8, the routine's only way out
  if (!map_busy) return;
  map_busy = 0;
  MapState *m = &maps[map_page];
  uint32_t pg = map_page ? PAGE1 : 0;
  for (int r = 0; r < 32; r++)
    for (int c = 0; c < 32; c++)
      m->pix[r * 32 + c] = (m->mask[r][c >> 3] & (0x80 >> (c & 7))) ? (uint8_t)(0x10 | ega_get_pixel(pg + MAP_OFF + (uint32_t)(r * 40 + (c >> 3)), 7 - (c & 7))) : 0;
  m->valid = 1;
  maps_drawn++;
}
int view_map(uint8_t *pix, int *x, int *y, int *keep) {
  if (!map_hooks || ega_mode() != 0x0D) return 0;
  const MapState *m = &maps[ega_start() >= PAGE1];
  if (!m->valid) return 0;
  memcpy(pix, m->pix, sizeof m->pix);
  *x = 8; *y = 102; *keep = m->keep;
  return 1;
}

// Called by the screen card for every write to its memory: which pixels of which byte were written.
void view_note_write(uint32_t off, uint8_t bits) {
  int page = off >= PAGE1;
  uint32_t o = off - (page ? PAGE1 : 0);
  if (o >= 8000) return;
  if (cap_on && page == cap_page) cap_mask[o] |= bits;
  if (in_side || ptr_busy) return;     // a side view's drawing is thrown away; the pointer is drawn by the runner
  if (map_busy) {                      // the hand-held map: its marks are kept (not the dimming, written first), and drawn by the window
    uint32_t rel = o - MAP_OFF;
    if (page == map_page && rel < 32 * 40 && rel % 40 < 4 && cpu.ip > 0x5F4A) maps[page].mask[rel / 40][rel % 40] |= bits;
    return;
  }
  if (ptr[page].valid) {               // something else drew where the game's pointer was: it is no longer there
    uint32_t rel = o - ptr[page].base;
    if (rel < 16 * 40 && rel % 40 < 3) ptr[page].valid = 0;
  }
  if (busy) other[page][o] &= (uint8_t)~bits; else other[page][o] |= bits;
}

void view_reset(void) {                // the screen mode was set: nothing caught is true any more
  vf[0].valid = vf[1].valid = 0;
  cur = NULL;
  memset(other, 0xFF, sizeof other);
  busy = busy_clear = cap_on = 0;
  for (int i = 0; i < 2; i++) { ptr[i].valid = 0; for (int k = 0; k < VIEW_SIDES; k++) side[i][k].valid = 0; }
  ptr_busy = 0; window_open = 0; have_build_regs = 0;
  maps[0].valid = maps[1].valid = 0; map_busy = 0;
}

// The frame to draw sharp for the page now on show, or NULL when the game's own picture should be shown.
const ViewFrame *view_frame(void) {
  if (!view_sharp || !view_track || ega_mode() != 0x0D) return NULL;
  const ViewFrame *f = &vf[ega_start() >= PAGE1];
  return f->valid ? f : NULL;
}

// Make a rendered 320 x 200 picture (0x00RRGGBB) ready to lay over the sharp view: every pixel solid,
// except the view's pixels that only the caught slabs, edges, pictures and background drew, which become clear.
void view_alpha(uint32_t *pix) {
  for (int i = 0; i < 320 * 200; i++) pix[i] |= 0xFF000000u;
  if (!view_frame()) return;
  const uint8_t *m = other[ega_start() >= PAGE1];
  for (int y = VY; y < VY + VH; y++)
    for (int x = VX; x < VX + VW; x++)
      if (!(m[y * 40 + (x >> 3)] & (0x80 >> (x & 7)))) pix[y * 320 + x] &= 0x00FFFFFFu;   // clear, but keeping its colour, so smoothed edges don't darken
}

static int bytes_match(uint32_t at, const char *hex) {
  for (; hex[0] && hex[1]; hex += 2, at++) { unsigned v = 0; sscanf(hex, "%2x", &v); if (mem[at] != v) return 0; }
  return 1;
}

void view_init(void) {
  view_reset();
  if (!view_sharp && !view_log) { logmsg("3D view: the game's own picture (--view original)"); return; }
  // the three routines, by their first bytes (the VGA versions of this release)
  uint32_t clear = lin(0x2CAD, 0x53A6), slab = lin(0x2CAD, 0x4CBD), edge = lin(0x2CAD, 0x4086);
  if (!bytes_match(clear + 3, "BFF800033E653CBE673C") || !bytes_match(slab, "2EFF36A94C2EFF36AD4C") || !bytes_match(edge, "0BC0")) {
    logmsg("3D view: the game's drawing routines aren't where expected, so the game's own picture is shown");
    return;
  }
  cpu_add_hook(clear, on_clear);
  cpu_add_hook(slab, on_slab);
  cpu_add_hook(edge, on_edge);
  if (bytes_match(lin(0x2CAD, 0x69BF), "0BED7509909090A1403C8EC0C3")) cpu_add_hook(lin(0x2CAD, 0x69BF), on_picture);
  // the three sums, by their first bytes: without them the corners stay on whole pixels
  int sums = 0, list = 0, things = 0;
  if (bytes_match(lin(0x2CAD, 0x991C), "5653505252") && bytes_match(lin(0x2CAD, 0x9981), "0BD27808") && bytes_match(lin(0x2CAD, 0x9A0F), "0BD27808")) {
    cpu_add_hook(lin(0x2CAD, 0x991C), on_turn);
    cpu_add_hook(lin(0x2CAD, 0x9981), on_across);
    cpu_add_hook(lin(0x2CAD, 0x9A0F), on_down);
    sums = 1;
  }
  // the list: putting in, the two places a hidden wall is dropped, and the walk
  if (sums && bytes_match(lin(0x2CAD, 0x8251), "BE44878BD68B058B1C0B") && bytes_match(lin(0x2CAD, 0x8288), "8B4C028BF2894C02") &&
      bytes_match(lin(0x2CAD, 0x82C3), "5EC38B7402") && bytes_match(lin(0x2CAD, 0x8092), "FF54025F8B7D02") && bytes_match(lin(0x2CAD, 0x809D), "C3")) {
    cpu_add_hook(lin(0x2CAD, 0x8251), on_insert);
    cpu_add_hook(lin(0x2CAD, 0x8288), on_drop_old);
    cpu_add_hook(lin(0x2CAD, 0x82C3), on_drop_new);
    cpu_add_hook(lin(0x2CAD, 0x8092), on_walk);
    cpu_add_hook(lin(0x2CAD, 0x809D), on_walk_end);
    if (bytes_match(lin(0x2CAD, 0x928E), "C7450800008BF3") && bytes_match(lin(0x2CAD, 0x96F9), "837D0800")) {
      cpu_add_hook(lin(0x2CAD, 0x928E), on_plain_wall);
      cpu_add_hook(lin(0x2CAD, 0x96F9), on_plain_done);
    }
    list = 1;
  }
  // where objects and creatures stand, and the walking creatures' own drawing routine
  if (list && bytes_match(lin(0x2CAD, 0x85F7), "57C74502E383") && bytes_match(lin(0x2CAD, 0x848C), "895526C745289C6B") && bytes_match(lin(0x2CAD, 0x6B9C), "833E0000007403E9")) {
    cpu_add_hook(lin(0x2CAD, 0x85F7), on_object_build);
    cpu_add_hook(lin(0x2CAD, 0x848C), on_creature_build);
    cpu_add_hook(lin(0x2CAD, 0x6B9C), on_creature);
    things = 1;
  }
  // side views: the game's main loop calls its list builder at 01F5 and its list walk at 01F8, and waits for the clock tick at 00D3 before starting on the next frame at 00DA
  if (list && things && mem[lin(0x2CAD, 0x01F5)] == 0xE8 && (uint16_t)(0x01F8 + rw(lin(0x2CAD, 0x01F6))) == 0x80A0 &&
      mem[lin(0x2CAD, 0x01F8)] == 0xE8 && (uint16_t)(0x01FB + rw(lin(0x2CAD, 0x01F9))) == 0x8040 && bytes_match(lin(0x2CAD, 0x00D3), "833E443C0172F9C706443C0000") &&
      bytes_match(lin(0x2CAD, 0x8084), "BF44878B35") && keep_all(2) <= sizeof keepbuf) {
    cpu_add_hook(lin(0x2CAD, 0x01F5), on_build);
    cpu_add_hook(lin(0x2CAD, 0x01FB), on_built);
    cpu_add_hook(lin(0x2CAD, 0x00DA), on_logic);
    machine_idle_lin = lin(0x2CAD, 0x00D3); machine_idle_word = 0x3C44;   // the wait itself: CMP word [3C44],1 / JC back
    side_hooks = 1;
  }
  if (bytes_match(lin(0x2CAD, 0x5F13), "8B3E653C81C7E910") && bytes_match(lin(0x2CAD, 0x60B8), "C3")) {
    cpu_add_hook(lin(0x2CAD, 0x5F13), on_map); cpu_add_hook(lin(0x2CAD, 0x60B8), on_map_done); map_hooks = 1;
  }
  if (bytes_match(lin(0x2CAD, 0x6810), "BACE03B80501")) { cpu_add_hook(lin(0x2CAD, 0x6810), on_pointer); ptr_hooks = 1; }
  view_track = 1;
  logmsg("3D view: %s", view_sharp ? "sharp (walls, edges, ceiling and floor drawn at the screen's full size)" : "the game's own picture, listening only");
  if (!side_hooks) logmsg("3D view: side views not possible with this version of the game (the edges of the view can be bare while turning)");
  if (!ptr_hooks) logmsg("pointer: the game's own (its drawing routine isn't where expected)");
  if (!sums || !list || !things) logmsg("3D view: not found in this version of the game:%s%s%s", sums ? "" : " exact corners", list ? "" : " the drawing list", things ? "" : " objects' places");
}

void view_report(void) {
  if (!view_track) return;
  logmsg("3D view: side views: %llu worked out, %llu failed; frames with all of them %llu, cut short by the next tick %llu; %llu pictures drawn from the frame before while waiting; %llu port uses ignored",
         (unsigned long long)sides_built, (unsigned long long)sides_failed, (unsigned long long)sets_whole, (unsigned long long)sets_short, (unsigned long long)stale_draws, (unsigned long long)sandbox_ports);
  logmsg("machine: %.0f%% of its time was the game waiting for its clock tick, passed over without running it", cpu.cycles ? machine_idle_skipped * 100.0 / cpu.cycles : 0.0);
  if (maps_drawn) logmsg("hand-held map: caught %llu times and drawn over the sharp view", (unsigned long long)maps_drawn);
  logmsg("pointer: %llu of the game's own caught and drawn by the runner instead", (unsigned long long)ptr_drawn);
  logmsg("3D view: %llu frames caught, %llu shapes left out (list full), %llu of %llu corners placed exactly, %llu of them behind the player", (unsigned long long)frames,
         (unsigned long long)dropped, (unsigned long long)corners_exact, (unsigned long long)corners_all, (unsigned long long)corners_behind);
  logmsg("3D view: movement %s; check: %llu of %llu shapes land wrong when placed again; %llu of %llu points on the map's grid",
         view_smooth == 2 ? "smooth, mouse turning straight from the mouse" : view_smooth ? "smooth, everything one tick behind" : "as the game", (unsigned long long)place_wrong, (unsigned long long)place_checked, (unsigned long long)grid_on, (unsigned long long)grid_all);
  logmsg("3D view: %llu walls the game left out as hidden were kept, %llu wall faces it left out as too thin were made, %llu put back in the order", (unsigned long long)culled_walls, (unsigned long long)thin_faces, (unsigned long long)culled_shown);
  logmsg("3D view: %llu pictures (objects) drawn by the game, %llu caught, %llu whole; check: %llu of %llu pixels wrong",
         (unsigned long long)spr_seen, (unsigned long long)spr_caught, (unsigned long long)spr_whole, (unsigned long long)spr_wrong_px, (unsigned long long)spr_checked_px);
  logmsg("3D view: %llu walking creatures drawn by the game, %llu caught; %llu pictures placed in the world (check: %llu of %llu middles off), %llu moving by themselves",
         (unsigned long long)cre_seen, (unsigned long long)cre_caught, (unsigned long long)spr_world, (unsigned long long)spr_mid_off, (unsigned long long)spr_mid_checked, (unsigned long long)spr_glide);
}

// Test aid: the map round the player and the shapes of the frame on show, as text.
void view_dump(const char *path) {
  FILE *o = fopen(path, "w");
  if (!o) return;
  uint32_t d = lin(game_ds, 0);
  int px = rw(d + 0x2A1A), pz = rw(d + 0x2A1E), a46 = rw(d + 0xAB46), a48 = rw(d + 0xAB48);
  fprintf(o, "pos %04X %04X facing %d view angle %d ab46 %04X ab48 %04X eye %d level %d\n", px, pz, rw(d + 0x2A2C), rw(d + 0xAB44), a46, a48, (int16_t)rw(d + 0xAB4A), rw(d + 0x1945));
  int col = a46 >> 8, row = a48 >> 8;
  for (int r = row - 12; r <= row + 12; r++) {
    fprintf(o, "%3d ", r);
    for (int c = col - 12; c <= col + 12; c++) {
      if (r < 0 || r >= 0x32 || c < 0 || c >= 0x50) { fprintf(o, " .."); continue; }
      uint8_t b = mem[d + (uint16_t)(rw(d + (uint16_t)(0x1993 + 2 * r)) + c)];
      fprintf(o, r == row && c == col ? "[%02X" : " %02X", b);
    }
    fprintf(o, "\n");
  }
  fprintf(o, "handlers");
  for (int i = 0; i < 64; i++) fprintf(o, " %02X:%04X", i, rw(d + (uint16_t)(0xAC40 + 2 * i)));
  fprintf(o, "%c", 10);
  const ViewFrame *f = &vf[ega_start() >= PAGE1];
  fprintf(o, "frame %llu items %d angle %.0f cam %.0f %.0f\n", (unsigned long long)f->serial, f->n, f->angle, f->cam_x, f->cam_z);
  for (int i = 0; i < f->n; i++) {
    const ViewItem *it = &f->it[i];
    fprintf(o, "%d c%d s%d v %d %d %d %d %d %d f %.1f %.1f %.1f %.1f %.1f %.1f w %.0f %.0f %.0f %.0f | %.0f %.0f %.0f %.0f\n", it->kind, it->colour, it->solid, it->v[0], it->v[1], it->v[2], it->v[3], it->v[4], it->v[5],
            it->f[0], it->f[1], it->f[2], it->f[3], it->f[4], it->f[5], it->w[0], it->w[1], it->w[2], it->w[3], it->w[4], it->w[5], it->w[6], it->w[7]);
  }
  {
    const uint8_t *m = other[ega_start() >= PAGE1];
    int cnt = 0, xmin = 999, xmax = -1;
    for (int y = VY; y < VY + VH; y++) for (int x = VX; x < VX + VW; x++) if (m[y * 40 + (x >> 3)] & (0x80 >> (x & 7))) { cnt++; if (x - VX < xmin) xmin = x - VX; if (x - VX > xmax) xmax = x - VX; }
    fprintf(o, "OTHER pixels %d x %d to %d; rows", cnt, xmin, xmax);
    for (int y = 0; y < VH; y++) if (!y || f->row[y] != f->row[y - 1]) fprintf(o, " %d:%d", y, f->row[y]);
    fprintf(o, " ptr_busy %d busy %d%c", ptr_busy, busy, 10);
  }
  {                                    // what is drawn right now: each list in drawing order, each item as placed
    ViewPass ps[1 + VIEW_SIDES];
    int np = view_passes(f, ps);
    for (int k = 0; k < np; k++) {
      const ViewFrame *lf = ps[k].f;
      const ViewPose *pp = &ps[k].pose;
      fprintf(o, "PASS %d off %.0f frame %llu items %d side %d clips %d pose angle %.2f cx %.1f cz %.1f t %.2f%c", k, lf->off, (unsigned long long)lf->serial, lf->n, pp->side, pp->nclip, pp->angle, pp->cx, pp->cz, pp->t, 10);
      for (int i = 0; i < lf->n; i++) {
        float g[6];
        const ViewItem *it = &lf->it[i];
        if (!view_place(pp, it, g)) continue;
        fprintf(o, "  %d c%d s%d at %.1f %.1f %.1f %.1f %.1f %.1f w %.0f %.0f ; %.0f %.0f%c", it->kind, it->colour, it->solid, g[0], g[1], g[2], g[3], g[4], g[5], it->w[0], it->w[1], it->w[4], it->w[5], 10);
      }
    }
  }
  fclose(o);
}
