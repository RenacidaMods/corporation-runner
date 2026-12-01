// Corporation runner, the playable program: the machine in a window, in real time, with the PC's own
// keyboard and mouse.
//   corporation --game DIR [--exe NAME] [--fullscreen] [--cycles 20000] [--mouse-speed 1.0] [--log FILE]
//               [--volume 1.0] [--mute] [--hit-cue both|sound|flash|off] [--hit-volume 1.0] [--aspect square|4:3]
//               [--controls modern|original] [--view sharp|original] [--scale fit|whole] [--smooth on|delayed|off]
//               [--cameras fixed|original]
// Smooth movement: the walls are drawn again from viewpoints between the game's 18 frames a second, at the
// screen's own rate (view.c). on: walking and key turning slide, one tick behind, and mouse turning comes
// straight from the mouse with no delay. delayed: mouse turning slides one tick behind too. off: each of the
// game's frames as it is. F11 steps through the three while playing (on, delayed, off).
// The pointer is drawn by the runner for every picture, where the mouse has it right now (view.c).
// Picture size: as big as fits the window, keeping square pixels (3456 x 2160 on a 3840 x 2160 screen). When
// that isn't a whole number of screen pixels per game pixel (10.8 there), the game's picture is first
// enlarged by the next whole number with no smoothing and then brought down the last little bit smoothly,
// so every game pixel looks the same size. --scale whole keeps to whole numbers (3200 x 2000 there).
// 3D view: the walls, edges, ceiling and floor are drawn at the screen's full size from the list the game
// itself works out each frame (view.c), with everything else laid on top as the game drew it. Square
// pixels only. --view original shows the game's own chunky view.
// Controls: the modern controls are put into the player's own CORP.EXE in memory (controls.c), so no
// patched copy is needed. --controls original leaves the game's 1991 keys.
// Picture shape: the game's art was drawn for square pixels (its round pointer is 15 by 15), so by default
// every game pixel is shown as an even square block, as many whole screen pixels as fit (10 x 10 on a
// 3840 x 2160 screen: 3200 x 2000). --aspect 4:3 fills a 4:3 picture instead, 20% taller, as a PC monitor
// of the time showed it.
// Keys kept by the runner itself: Alt+Enter window/fullscreen, Ctrl+F10 frees the mouse, F11 steps through
// the ways of moving (smooth, smooth with delayed mouse turning, as the game).
// Test options: --test-seconds N (hidden window, stop after N real seconds), --test-shot FILE (save the
// last picture), --test-hit-shot FILE (save the picture at the first hit flash), --test-visible (a small shown window that doesn't take the focus), --test-keys "t:Key[:hold],..." (timed key presses, as in the test driver).
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include "runner.h"

#define SRC_W 320
#define SRC_H 200
#define UP_X 5          // 320 x 5 = 1600
#define UP_Y 6          // 200 x 6 = 1200: a 4:3 picture, as the game was drawn for (tall pixels)
#define BIG_W (SRC_W * UP_X)
#define BIG_H (SRC_H * UP_Y)

static const struct { SDL_Scancode s; uint8_t pc; uint8_t ext; } keymap[] = {
  {SDL_SCANCODE_ESCAPE, 0x01, 0}, {SDL_SCANCODE_1, 0x02, 0}, {SDL_SCANCODE_2, 0x03, 0}, {SDL_SCANCODE_3, 0x04, 0},
  {SDL_SCANCODE_4, 0x05, 0}, {SDL_SCANCODE_5, 0x06, 0}, {SDL_SCANCODE_6, 0x07, 0}, {SDL_SCANCODE_7, 0x08, 0},
  {SDL_SCANCODE_8, 0x09, 0}, {SDL_SCANCODE_9, 0x0A, 0}, {SDL_SCANCODE_0, 0x0B, 0}, {SDL_SCANCODE_MINUS, 0x0C, 0},
  {SDL_SCANCODE_EQUALS, 0x0D, 0}, {SDL_SCANCODE_BACKSPACE, 0x0E, 0}, {SDL_SCANCODE_TAB, 0x0F, 0},
  {SDL_SCANCODE_Q, 0x10, 0}, {SDL_SCANCODE_W, 0x11, 0}, {SDL_SCANCODE_E, 0x12, 0}, {SDL_SCANCODE_R, 0x13, 0},
  {SDL_SCANCODE_T, 0x14, 0}, {SDL_SCANCODE_Y, 0x15, 0}, {SDL_SCANCODE_U, 0x16, 0}, {SDL_SCANCODE_I, 0x17, 0},
  {SDL_SCANCODE_O, 0x18, 0}, {SDL_SCANCODE_P, 0x19, 0}, {SDL_SCANCODE_LEFTBRACKET, 0x1A, 0}, {SDL_SCANCODE_RIGHTBRACKET, 0x1B, 0},
  {SDL_SCANCODE_RETURN, 0x1C, 0}, {SDL_SCANCODE_LCTRL, 0x1D, 0},
  {SDL_SCANCODE_A, 0x1E, 0}, {SDL_SCANCODE_S, 0x1F, 0}, {SDL_SCANCODE_D, 0x20, 0}, {SDL_SCANCODE_F, 0x21, 0},
  {SDL_SCANCODE_G, 0x22, 0}, {SDL_SCANCODE_H, 0x23, 0}, {SDL_SCANCODE_J, 0x24, 0}, {SDL_SCANCODE_K, 0x25, 0},
  {SDL_SCANCODE_L, 0x26, 0}, {SDL_SCANCODE_SEMICOLON, 0x27, 0}, {SDL_SCANCODE_APOSTROPHE, 0x28, 0}, {SDL_SCANCODE_GRAVE, 0x29, 0},
  {SDL_SCANCODE_LSHIFT, 0x2A, 0}, {SDL_SCANCODE_BACKSLASH, 0x2B, 0}, {SDL_SCANCODE_NONUSHASH, 0x2B, 0}, {SDL_SCANCODE_NONUSBACKSLASH, 0x56, 0},
  {SDL_SCANCODE_Z, 0x2C, 0}, {SDL_SCANCODE_X, 0x2D, 0}, {SDL_SCANCODE_C, 0x2E, 0}, {SDL_SCANCODE_V, 0x2F, 0},
  {SDL_SCANCODE_B, 0x30, 0}, {SDL_SCANCODE_N, 0x31, 0}, {SDL_SCANCODE_M, 0x32, 0}, {SDL_SCANCODE_COMMA, 0x33, 0},
  {SDL_SCANCODE_PERIOD, 0x34, 0}, {SDL_SCANCODE_SLASH, 0x35, 0}, {SDL_SCANCODE_RSHIFT, 0x36, 0}, {SDL_SCANCODE_KP_MULTIPLY, 0x37, 0},
  {SDL_SCANCODE_LALT, 0x38, 0}, {SDL_SCANCODE_SPACE, 0x39, 0}, {SDL_SCANCODE_CAPSLOCK, 0x3A, 0},
  {SDL_SCANCODE_F1, 0x3B, 0}, {SDL_SCANCODE_F2, 0x3C, 0}, {SDL_SCANCODE_F3, 0x3D, 0}, {SDL_SCANCODE_F4, 0x3E, 0},
  {SDL_SCANCODE_F5, 0x3F, 0}, {SDL_SCANCODE_F6, 0x40, 0}, {SDL_SCANCODE_F7, 0x41, 0}, {SDL_SCANCODE_F8, 0x42, 0},
  {SDL_SCANCODE_F9, 0x43, 0}, {SDL_SCANCODE_F10, 0x44, 0}, {SDL_SCANCODE_F11, 0x57, 0}, {SDL_SCANCODE_F12, 0x58, 0},
  {SDL_SCANCODE_KP_7, 0x47, 0}, {SDL_SCANCODE_KP_8, 0x48, 0}, {SDL_SCANCODE_KP_9, 0x49, 0}, {SDL_SCANCODE_KP_MINUS, 0x4A, 0},
  {SDL_SCANCODE_KP_4, 0x4B, 0}, {SDL_SCANCODE_KP_5, 0x4C, 0}, {SDL_SCANCODE_KP_6, 0x4D, 0}, {SDL_SCANCODE_KP_PLUS, 0x4E, 0},
  {SDL_SCANCODE_KP_1, 0x4F, 0}, {SDL_SCANCODE_KP_2, 0x50, 0}, {SDL_SCANCODE_KP_3, 0x51, 0}, {SDL_SCANCODE_KP_0, 0x52, 0},
  {SDL_SCANCODE_KP_PERIOD, 0x53, 0},
  {SDL_SCANCODE_RCTRL, 0x1D, 1}, {SDL_SCANCODE_RALT, 0x38, 1}, {SDL_SCANCODE_UP, 0x48, 1}, {SDL_SCANCODE_DOWN, 0x50, 1},
  {SDL_SCANCODE_LEFT, 0x4B, 1}, {SDL_SCANCODE_RIGHT, 0x4D, 1}, {SDL_SCANCODE_HOME, 0x47, 1}, {SDL_SCANCODE_END, 0x4F, 1},
  {SDL_SCANCODE_PAGEUP, 0x49, 1}, {SDL_SCANCODE_PAGEDOWN, 0x51, 1}, {SDL_SCANCODE_INSERT, 0x52, 1}, {SDL_SCANCODE_DELETE, 0x53, 1},
  {SDL_SCANCODE_KP_ENTER, 0x1C, 1}, {SDL_SCANCODE_KP_DIVIDE, 0x35, 1},
};

typedef struct { double t, hold; SDL_Scancode sc; int down, done; } TestKey;
static TestKey tkeys[64]; static int ntkeys;

static int bigmap_on;                 // Tab: the game's own map made large, while the game is showing it (view.c)
static unsigned long long bigmap_shown;
static void pc_key(SDL_Scancode s, int down) {
  if (s == SDL_SCANCODE_TAB) {         // kept by the runner, not passed to the game
    if (down) { bigmap_on = !bigmap_on; logmsg("big map: %s (Tab)", bigmap_on ? "on" : "off"); }
    return;
  }
  for (size_t i = 0; i < sizeof keymap / sizeof keymap[0]; i++)
    if (keymap[i].s == s) { key_event(keymap[i].pc, down); return; }
}

static FILE *pose_log;
static uint32_t small[SRC_W * SRC_H];

// The sharp 3D view: the frame's cleared rows, then its wall slabs and edges in the game's own order (far
// to near), drawn by the graphics card. k = screen pixels per game pixel; ox, oy = where the 320 x 200
// picture's corner is on screen. The view is 192 x 138 game pixels at 64, 6.
// Smooth edges: it is drawn at twice the size into a texture of its own, which is then shown at half
// size, so every screen pixel is the average of four.
// Corners come from view.c with their fractions (where the game's own sums really put them), so walls
// are straight and two slabs of one wall meet exactly.
#define SS 2
// Creature and object pictures: each one caught at its full size becomes a small texture, kept and found
// again by its contents, and is drawn enlarged with no smoothing, so every one of its pixels is the same
// size (the game's own enlarging doubles some columns and rows and not others).
#define SPR_KEEP 96
static struct { uint32_t hash; int w, h; SDL_Texture *t; uint64_t used; } spr_keep[SPR_KEEP];
static uint64_t spr_tick;
static SDL_Texture *picture_texture(SDL_Renderer *ren, const uint8_t *pix, int w, int h, const uint32_t *pal) {
  static uint32_t argb[65536];
  if (w < 1 || h < 1 || w * h > 65536) return NULL;
  uint32_t hash = 2166136261u ^ (uint32_t)(w * 4099 + h);
  for (int i = 0; i < w * h; i++) {
    argb[i] = pix[i] ? (0xFF000000u | pal[pix[i] & 15]) : 0;
    hash = (hash ^ argb[i]) * 16777619u;
  }
  int old = 0;
  for (int i = 0; i < SPR_KEEP; i++) {
    if (spr_keep[i].t && spr_keep[i].hash == hash && spr_keep[i].w == w && spr_keep[i].h == h) { spr_keep[i].used = ++spr_tick; return spr_keep[i].t; }
    if (spr_keep[i].used < spr_keep[old].used) old = i;
  }
  if (spr_keep[old].t) SDL_DestroyTexture(spr_keep[old].t);
  SDL_Texture *t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, w, h);
  spr_keep[old].t = t; spr_keep[old].hash = hash; spr_keep[old].w = w; spr_keep[old].h = h; spr_keep[old].used = ++spr_tick;
  if (!t) return NULL;
  SDL_UpdateTexture(t, NULL, argb, w * (int)sizeof(uint32_t));
  SDL_SetTextureScaleMode(t, SDL_SCALEMODE_NEAREST);
  SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
  return t;
}
static SDL_Texture *view_tex;
static int view_tw, view_th;
static void draw_sharp_view(SDL_Renderer *ren, const ViewFrame *f, float ox, float oy, float k) {
  static SDL_Vertex vtx[2048 * 4];
  static int idx[2048 * 6];
  uint32_t pal[16];
  ega_palette(pal);
  // the whole screen pixels the view touches
  int x0 = (int)SDL_floorf(ox + 64 * k), y0 = (int)SDL_floorf(oy + 6 * k);
  int x1 = (int)SDL_ceilf(ox + 256 * k), y1 = (int)SDL_ceilf(oy + 144 * k);
  int tw = (x1 - x0) * SS, th = (y1 - y0) * SS;
  if (!view_tex || tw != view_tw || th != view_th) {
    if (view_tex) SDL_DestroyTexture(view_tex);
    view_tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, tw, th);
    view_tw = tw; view_th = th;
    if (!view_tex) return;
    SDL_SetTextureScaleMode(view_tex, SDL_SCALEMODE_LINEAR);
    SDL_SetTextureBlendMode(view_tex, SDL_BLENDMODE_NONE);
  }
  float ks = k * SS, vx = (ox + 64 * k - x0) * SS, vy = (oy + 6 * k - y0) * SS;
  int nv = 0, ni = 0;
  SDL_SetRenderTarget(ren, view_tex);
  SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
  SDL_RenderClear(ren);
#define QUAD(xa, ya, xb, yb, xc, yc, xd, yd, col) do { \
    SDL_FColor fc = { ((col >> 16) & 255) / 255.0f, ((col >> 8) & 255) / 255.0f, (col & 255) / 255.0f, 1.0f }; \
    float qx[4] = { xa, xb, xc, xd }, qy[4] = { ya, yb, yc, yd }; \
    for (int q = 0; q < 4; q++) { vtx[nv + q].position.x = vx + qx[q] * ks; vtx[nv + q].position.y = vy + qy[q] * ks; vtx[nv + q].color = fc; vtx[nv + q].tex_coord.x = vtx[nv + q].tex_coord.y = 0; } \
    idx[ni++] = nv; idx[ni++] = nv + 1; idx[ni++] = nv + 2; idx[ni++] = nv; idx[ni++] = nv + 2; idx[ni++] = nv + 3; nv += 4; } while (0)
  // The hand-held map (view.c): the game dims the view behind it and draws its marks on top. The same is done
  // here with the sharp view: a second round draws the scene again inside the map's square in the dimmed colours.
  static uint8_t map_pix[32 * 32];
  int map_x = 0, map_y = 0, map_keep = 15;
  int has_map = view_map(map_pix, &map_x, &map_y, &map_keep);
  uint32_t pal_dim[16];
  for (int i = 0; i < 16; i++) pal_dim[i] = pal[i & map_keep];
  SDL_Rect map_clip = { (int)(vx + map_x * ks + 0.5f), (int)(vy + map_y * ks + 0.5f), 0, 0 };
  map_clip.w = (int)(vx + (map_x + 32) * ks + 0.5f) - map_clip.x; map_clip.h = (int)(vy + (map_y + 32) * ks + 0.5f) - map_clip.y;
  for (int round = 0; round < (has_map ? 2 : 1); round++) {
  const uint32_t *upal = round ? pal_dim : pal;
  const SDL_Rect *base_clip = round ? &map_clip : NULL;
  SDL_SetRenderClipRect(ren, base_clip);
  for (int y = 0; y < 138; ) {                    // ceiling and floor: runs of rows of one colour
    int ye = y + 1;
    while (ye < 138 && f->row[ye] == f->row[y]) ye++;
    uint32_t c = upal[f->row[y] & 15];
    QUAD(-1, (float)y, 193, (float)y, 193, (float)ye, -1, (float)ye, c);
    y = ye;
  }
  float lw = (float)(int)(k * 0.3f + 0.5f);       // edge lines: thin, in whole screen pixels
  if (lw < 1) lw = 1;
  lw /= k;
#define FLUSH() do { if (ni) { SDL_RenderGeometry(ren, NULL, vtx, nv, idx, ni); nv = ni = 0; } } while (0)
#define WALL(it, g) do {     uint32_t wc = upal[(it)->colour & 15];     if (nv + 4 > (int)(sizeof vtx / sizeof vtx[0])) FLUSH();     if ((it)->kind == 0) QUAD(g[0], g[2], g[1], g[3], g[1], g[5], g[0], g[4], wc);     else { float ex = g[0] - lw / 2; QUAD(ex, g[1], ex + lw, g[1], ex + lw, g[2], ex, g[2], wc); } } while (0)
  // The frame's own list and its side views (view.c), furthest first, each drawn only inside its own wedge of
  // the world, all from the viewpoint for this very moment (smooth movement, mouse turning).
  ViewPass pass[1 + VIEW_SIDES];
  int npass = view_passes(f, pass);
  for (int pi = 0; pi < npass; pi++) {
    const ViewFrame *lf = pass[pi].f;
    const ViewPose *pose = &pass[pi].pose;
    for (int i = 0; i < lf->n; i++) {
      const ViewItem *it = &lf->it[i];
      float g[6];
      if (!view_place(pose, it, g)) continue;
      if (it->kind != 2) { WALL(it, g); continue; }
      // a creature or object: after everything drawn so far
      const ViewSprite *sp = &lf->spr[it->v[4]];
      SDL_Texture *t = picture_texture(ren, lf->pool + sp->off, sp->w, sp->h, upal);
      if (!t) continue;
      FLUSH();
      // known in the world: the whole picture where it stands from this viewpoint, as far as the list's wedge goes
      float slide = 0, cl = g[4], cr = g[5], ct = -100000, cb = 100000;
      if (!it->solid) {
        // not known in the game's space: when the view turns it is slid across by the same turn, as a point
        // straight ahead of where it is drawn, and only the part the game drew is shown
        float mid = it->v[0] + it->v[2] * 0.5f - 96;
        if (pose->da != 0) {
          float rad = pose->da * 6.2831853f / 512, cs = SDL_cosf(rad), sn = SDL_sinf(rad);
          float z = mid * sn + 256 * cs;
          if (z > 16) slide = 256 * (mid * cs - 256 * sn) / z - mid;
        }
        cl = it->v[0] + slide; cr = cl + it->v[2]; ct = it->v[1]; cb = ct + it->v[3];
      }
      if (cl < -1) cl = -1;
      if (cr > 193) cr = 193;
      if (ct < -1) ct = -1;
      if (cb > 139) cb = 139;
      SDL_FRect r = { vx + (g[0] + slide) * ks, vy + g[1] * ks, g[2] * ks, g[3] * ks };
      int cx0 = (int)(vx + cl * ks + 0.5f), cy0 = (int)(vy + ct * ks + 0.5f), cx1 = (int)(vx + cr * ks + 0.5f), cy1 = (int)(vy + cb * ks + 0.5f);
      SDL_Rect clip = { cx0, cy0, cx1 - cx0, cy1 - cy0 };
      if (clip.w <= 0 || clip.h <= 0) continue;
      if (base_clip && !SDL_GetRectIntersection(&clip, base_clip, &clip)) continue;
      SDL_SetRenderClipRect(ren, &clip);
      SDL_RenderTexture(ren, t, NULL, &r);
      SDL_SetRenderClipRect(ren, base_clip);
    }
  }
  FLUSH();
  }                                               // the round
  SDL_SetRenderClipRect(ren, NULL);
  if (has_map) {
    SDL_Texture *mt = picture_texture(ren, map_pix, 32, 32, pal);
    SDL_FRect mr = { vx + map_x * ks, vy + map_y * ks, 32 * ks, 32 * ks };
    if (mt) SDL_RenderTexture(ren, mt, NULL, &mr);
  }
#undef WALL
#undef QUAD
  FLUSH();
#undef FLUSH
  SDL_SetRenderClipRect(ren, NULL);
  SDL_SetRenderTarget(ren, NULL);
  SDL_FRect r = { (float)x0, (float)y0, (float)(x1 - x0), (float)(y1 - y0) };
  SDL_RenderTexture(ren, view_tex, NULL, &r);
}
static uint32_t big[BIG_W * BIG_H];
static void upscale(void) {
  for (int y = 0; y < SRC_H; y++) {
    uint32_t *row = big + (size_t)y * UP_Y * BIG_W, *p = row;
    const uint32_t *s = small + y * SRC_W;
    for (int x = 0; x < SRC_W; x++) { uint32_t c = s[x] | 0xFF000000u; p[0] = c; p[1] = c; p[2] = c; p[3] = c; p[4] = c; p += UP_X; }
    for (int k = 1; k < UP_Y; k++) memcpy(row + (size_t)k * BIG_W, row, BIG_W * sizeof(uint32_t));
  }
}
static void save_bmp(const char *path, const uint32_t *pix, int w, int h) {
  FILE *f = fopen(path, "wb");
  if (!f) return;
  uint8_t hd[54] = { 'B', 'M' };
  uint32_t size = 54 + (uint32_t)w * h * 3;
  hd[2] = (uint8_t)size; hd[3] = (uint8_t)(size >> 8); hd[4] = (uint8_t)(size >> 16); hd[5] = (uint8_t)(size >> 24);
  hd[10] = 54; hd[14] = 40; hd[18] = (uint8_t)w; hd[19] = (uint8_t)(w >> 8); hd[22] = (uint8_t)h; hd[23] = (uint8_t)(h >> 8); hd[26] = 1; hd[28] = 24;
  fwrite(hd, 1, 54, f);
  for (int y = h - 1; y >= 0; y--)
    for (int x = 0; x < w; x++) { uint32_t c = pix[y * w + x]; fputc(c & 255, f); fputc((c >> 8) & 255, f); fputc((c >> 16) & 255, f); }
  fclose(f);
}

int main(int argc, char **argv) {
  const char *game = NULL, *exe = NULL, *logpath = NULL, *test_shot = NULL, *test_hit_shot = NULL;
  int fullscreen = 0, test_visible = 0;
  double mouse_speed = 1.0, test_seconds = 0, volume = 1.0;
  int mute = 0;
  const char *test_screen = NULL;
  const char *journal = NULL;           // the floors-visited list (journal.c): a file, or "off"
  double poke_t[8]; unsigned poke_off[8], poke_val[8]; int npoke = 0, poke_done = 0;   // test aid: write a word into the game's data at a time
  double test_screen_at = 1e9;
  int test_screen_hit = 0;              // save the screen at the first hit flash instead of at a time
  int tall = 0, test_w = 0, test_h = 0;
  double tm_t = 1e9, tm_dur = 1, tm_sent = 0;
  int tm_dx = 0, tm_dy = 0;
  const char *ser_prefix = NULL; double ser_t = 1e9, ser_step = 0.05; int ser_n = 0, ser_i = 0; char serbuf[600];
  int whole = 0;                        // 1: only whole numbers of screen pixels per game pixel   // tall: 4:3 picture (tall pixels) instead of square pixels
  // Settings: corporation.ini beside the program. One setting a line, the options' own names without the
  // dashes: "fullscreen", "window", "game=C:\\GAMES\\CORP", "mouse-speed=1.5", "journal=FILE" ... Lines starting
  // with ; or # are notes. Options on the command line come after and win. Test runs read it only when told
  // to (--ini FILE), so a test never picks up the player's own settings.
  static char ini_text[8192];
  static char *args[200];
  int nargs = 0, windowed = 0, is_test = 0;
  const char *ini_path = NULL;
  char ini_buf[700];
  for (int i = 1; i < argc; i++) {
    if (!strncmp(argv[i], "--test-", 7)) is_test = 1;
    if (!strcmp(argv[i], "--ini") && i + 1 < argc) ini_path = argv[i + 1];
  }
  if (!ini_path && !is_test) { const char *b0 = SDL_GetBasePath(); snprintf(ini_buf, sizeof ini_buf, "%scorporation.ini", b0 ? b0 : ""); ini_path = ini_buf; }
  args[nargs++] = argv[0];
  if (ini_path) {
    FILE *fi = fopen(ini_path, "r");
    if (fi) {
      size_t used = 0;
      char line[700];
      while (fgets(line, sizeof line, fi) && nargs < 150) {
        size_t n = strlen(line);
        while (n && (line[n - 1] == 10 || line[n - 1] == 13 || line[n - 1] == ' ')) line[--n] = 0;
        char *q = line;
        while (*q == ' ') q++;
        if (!*q || *q == ';' || *q == '#') continue;
        char *eq = strchr(q, '=');
        if (eq) *eq = 0;
        size_t need = strlen(q) + 3 + (eq ? strlen(eq + 1) + 1 : 0);
        if (used + need > sizeof ini_text) break;
        args[nargs++] = ini_text + used; used += (size_t)snprintf(ini_text + used, sizeof ini_text - used, "--%s", q) + 1;
        if (eq) { args[nargs++] = ini_text + used; used += (size_t)snprintf(ini_text + used, sizeof ini_text - used, "%s", eq + 1) + 1; }
      }
      fclose(fi);
    }
  }
  for (int i = 1; i < argc && nargs < 199; i++) args[nargs++] = argv[i];
  argc = nargs; argv = args;
  for (int i = 1; i < argc; i++) {
    const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : "";
    if (!strcmp(a, "--game")) { game = v; i++; }
    else if (!strcmp(a, "--exe")) { exe = v; i++; }
    else if (!strcmp(a, "--log")) { logpath = v; i++; }
    else if (!strcmp(a, "--fullscreen")) { fullscreen = 1; windowed = 0; }
    else if (!strcmp(a, "--window")) { windowed = 1; fullscreen = 0; }
    else if (!strcmp(a, "--ini")) i++;
    else if (!strcmp(a, "--cycles")) { cycles_per_ms = atoi(v); i++; }
    else if (!strcmp(a, "--mouse-speed")) { mouse_speed = atof(v); i++; }
    else if (!strcmp(a, "--volume")) { volume = atof(v); i++; }
    else if (!strcmp(a, "--mute")) mute = 1;
    else if (!strcmp(a, "--hit-cue")) { hit_cue_mode = !strcmp(v, "off") ? 0 : !strcmp(v, "sound") ? 1 : !strcmp(v, "flash") ? 2 : 3; i++; }
    else if (!strcmp(a, "--hit-volume")) { sound_speaker_volume = atof(v); i++; }
    else if (!strcmp(a, "--test-seconds")) { test_seconds = atof(v); i++; }
    else if (!strcmp(a, "--smooth")) { view_smooth = !strcmp(v, "off") ? 0 : !strcmp(v, "delayed") ? 1 : 2; i++; }
    else if (!strcmp(a, "--test-turn")) { view_test_turn = (float)atof(v); i++; }
    else if (!strcmp(a, "--test-pose-log")) { pose_log = fopen(v, "w"); i++; }       // test aid: the viewpoint drawn from, every picture
    else if (!strcmp(a, "--test-mouse")) { sscanf(v, "%lf:%d:%lf:%d", &tm_t, &tm_dx, &tm_dur, &tm_dy); i++; }   // test aid: move the mouse dx units from t for dur seconds
    else if (!strcmp(a, "--test-view-log")) { view_log = fopen(v, "w"); i++; }   // test aid: every frame's list as text
    else if (!strcmp(a, "--test-series")) {   // test aid: PREFIX,START,STEP,COUNT: save the screen COUNT times from START, STEP seconds apart
      snprintf(serbuf, sizeof serbuf, "%s", v); i++;
      char *c1 = strchr(serbuf, ',');
      if (c1) { *c1 = 0; sscanf(c1 + 1, "%lf,%lf,%d", &ser_t, &ser_step, &ser_n); ser_prefix = serbuf; }
    }
    else if (!strcmp(a, "--scale")) { whole = !strcmp(v, "whole"); i++; }
    else if (!strcmp(a, "--view")) { view_sharp = !strcmp(v, "sharp"); i++; }
    else if (!strcmp(a, "--test-screen")) { test_screen = v; i++; }          // save what is really on screen (and the game's own picture beside it)
    else if (!strcmp(a, "--test-screen-at")) { if (!strcmp(v, "hit")) test_screen_hit = 1; else if (!strcmp(v, "creature")) test_screen_hit = 2; else test_screen_at = atof(v); i++; }
    else if (!strcmp(a, "--controls")) { controls_mode = !strcmp(v, "modern"); i++; }
    else if (!strcmp(a, "--journal")) { journal = v; i++; }
    else if (!strcmp(a, "--test-poke")) { if (npoke < 8 && sscanf(v, "%lf:%x:%x", &poke_t[npoke], &poke_off[npoke], &poke_val[npoke]) == 3) npoke++; i++; }   // test aid: T:OFFSET:VALUE (hex), in time order
    else if (!strcmp(a, "--cameras")) { cameras_fixed = strcmp(v, "original") != 0; i++; }
    else if (!strcmp(a, "--aspect")) { tall = !strcmp(v, "4:3"); i++; }
    else if (!strcmp(a, "--test-size")) { sscanf(v, "%dx%d", &test_w, &test_h); i++; }
    else if (!strcmp(a, "--test-shot")) { test_shot = v; i++; }
    else if (!strcmp(a, "--test-hit-shot")) { test_hit_shot = v; i++; }
    else if (!strcmp(a, "--test-visible")) test_visible = 1;
    else if (!strcmp(a, "--test-keys")) {
      char buf[1024]; snprintf(buf, sizeof buf, "%s", v); i++;
      for (char *tok = strtok(buf, ","); tok && ntkeys < 64; tok = strtok(NULL, ",")) {
        char name[32] = ""; double t = 0, hold = 0.12;
        sscanf(tok, "%lf:%31[^:]:%lf", &t, name, &hold);
        tkeys[ntkeys].t = t; tkeys[ntkeys].hold = hold; tkeys[ntkeys].sc = SDL_GetScancodeFromName(name); ntkeys++;
      }
    }
  }
  char logbuf[700], gamebuf[700];
  const char *base = SDL_GetBasePath();
  if (!logpath) { snprintf(logbuf, sizeof logbuf, "%scorporation.log", base ? base : ""); logpath = logbuf; }
  log_file = fopen(logpath, "w");
  logmsg("Corporation runner %s (RenacidaMods)", RUNNER_VERSION);
  if (!game) {
    // the player's game folder: the program's own folder (the release is unpacked into the game), or a CORP
    // folder beside or above it
    static const char *where[] = { "", "CORP\\", "..\\CORP\\", "..\\" };
    snprintf(gamebuf, sizeof gamebuf, "%s", base ? base : "");
    for (int w = 0; w < 4; w++) {
      char probe[800], dir[700];
      snprintf(dir, sizeof dir, "%s%s", base ? base : "", where[w]);
      snprintf(probe, sizeof probe, "%sCORP.EXE", dir);
      FILE *f = fopen(probe, "rb");
      if (!f) { snprintf(probe, sizeof probe, "%sCORPX.EXE", dir); f = fopen(probe, "rb"); }
      if (f) { fclose(f); snprintf(gamebuf, sizeof gamebuf, "%s", dir); break; }
    }
    size_t gl = strlen(gamebuf);
    if (gl > 3 && gamebuf[gl - 1] == 92) gamebuf[gl - 1] = 0;
    game = gamebuf;
  }
  logmsg("game folder: %s", game);
  if (!exe) {
    // the player's own CORP.EXE (the modern controls are put in by the runner); a patched CORPX.EXE only
    // if that is all there is
    char p[800]; snprintf(p, sizeof p, "%s%cCORP.EXE", game, 92);
    FILE *f = fopen(p, "rb");
    if (f) { fclose(f); exe = "CORP.EXE"; } else exe = "CORPX.EXE";
  }

  cpu_init();
  machine_init();
  if (!dos_load_exe(game, exe)) {
    char msg[900];
    snprintf(msg, sizeof msg, "Can't find the game.\n\nLooked for %s in:\n%s\n\nThe runner needs your own copy of Corporation (the PC version, 1991). "
             "Put corporation.exe and the files that came with it into the folder that holds CORP.EXE, or write a line game=FOLDER in corporation.ini.", exe, game);
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Corporation", msg, NULL);
    return 1;
  }

  controls_apply();
  fixes_apply();
  sound_init();
  hit_cue_init();
  char jbuf[700];
  if (!journal && test_seconds <= 0) { snprintf(jbuf, sizeof jbuf, "%sFloors visited.txt", base ? base : ""); journal = jbuf; }   // test runs keep no list unless asked
  if (journal && strcmp(journal, "off")) journal_init(journal);
  if (tall) view_sharp = 0;             // the sharp view is drawn for square pixels only
  view_init();
  SDL_SetHint(SDL_HINT_RENDER_DRIVER, "direct3d11");
  if (!SDL_Init(SDL_INIT_VIDEO)) { logmsg("SDL: %s", SDL_GetError()); return 1; }
  // sound: the chip's samples go to Windows through an SDL stream, which also converts the sample rate.
  // In test runs the stream is opened but silent, so the whole path is exercised without a noise.
  SDL_AudioStream *audio = NULL;
  uint32_t srate = sound_rate();
  if (!mute && SDL_InitSubSystem(SDL_INIT_AUDIO)) {
    SDL_AudioSpec spec = { SDL_AUDIO_S16, 1, (int)srate };
    audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    if (audio) {
      SDL_SetAudioStreamGain(audio, test_seconds > 0 ? 0.0f : (float)volume);
      SDL_ResumeAudioStreamDevice(audio);
    }
  }
  if (!audio) logmsg("sound: off (%s)", mute ? "--mute" : SDL_GetError());
  uint64_t snd_put = 0, snd_dropped = 0, snd_refills = 0;
  int snd_maxq = 0, snd_trim = 0;
  float snd_ratio = 1.0f;
  uint64_t snd_qsum = 0, snd_qn = 0;
  SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE;
  if (test_seconds > 0 && !test_visible) flags |= SDL_WINDOW_HIDDEN;
  else if (test_seconds > 0) SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, "0");   // a small window that never takes the focus
  else if (fullscreen || (!windowed && !is_test)) { fullscreen = 1; flags |= SDL_WINDOW_FULLSCREEN; }
  SDL_Window *win = test_w ? SDL_CreateWindow("Corporation", test_w, test_h, flags)
                  : test_visible ? SDL_CreateWindow("Corporation", 640, tall ? 480 : 400, flags)
                  : SDL_CreateWindow("Corporation", 1280, tall ? 960 : 800, flags);
  SDL_Renderer *ren = win ? SDL_CreateRenderer(win, NULL) : NULL;
  if (!ren) { logmsg("SDL: %s", SDL_GetError()); return 1; }
  SDL_SetRenderVSync(ren, 1);
  SDL_Texture *tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, BIG_W, BIG_H);
  if (!tex) { logmsg("SDL: %s", SDL_GetError()); return 1; }
  SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
  // square pixels: the 320 x 200 picture itself, enlarged by a whole number with no smoothing
  SDL_Texture *tex1 = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, SRC_W, SRC_H);
  if (!tex1) { logmsg("SDL: %s", SDL_GetError()); return 1; }
  SDL_SetTextureScaleMode(tex1, SDL_SCALEMODE_NEAREST);
  SDL_SetTextureBlendMode(tex1, SDL_BLENDMODE_BLEND);   // clear pixels let the sharp view show through
  int shown_w = 0, shown_h = 0, shown_ow = 0, shown_oh = 0;
  SDL_Texture *up = NULL;               // the game's picture enlarged by a whole number, for sizes in between
  int up_k = 0, up_stale = 1;
  logmsg("window: renderer %s, game folder %s, program %s", SDL_GetRendererName(ren), game, exe);

  int captured = 0, quit = 0;
  double frac_x = 0, frac_y = 0;
  uint64_t t0 = SDL_GetTicksNS(), base_cycles = cpu.cycles, last_writes = ~0ull, frames = 0, drawn = 0;
  double last_flash = 0;
  uint64_t side_ns = 0, side_n = 0, side_max = 0;
  if (test_seconds <= 0) { SDL_SetWindowRelativeMouseMode(win, true); captured = 1; }

  while (!quit && cpu.running) {
    uint64_t loop_start = SDL_GetTicksNS();
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
      switch (e.type) {
        case SDL_EVENT_QUIT: quit = 1; break;
        case SDL_EVENT_KEY_DOWN:
          if (e.key.repeat) break;
          if (e.key.scancode == SDL_SCANCODE_RETURN && (e.key.mod & SDL_KMOD_ALT)) {
            fullscreen = !fullscreen; SDL_SetWindowFullscreen(win, fullscreen); break;
          }
          if (e.key.scancode == SDL_SCANCODE_F10 && (e.key.mod & SDL_KMOD_CTRL)) {
            captured = !captured; SDL_SetWindowRelativeMouseMode(win, captured); break;
          }
          if (e.key.scancode == SDL_SCANCODE_F11) {        // step through the ways of moving: smooth, instant, as the game
            view_smooth = view_smooth == 2 ? 1 : view_smooth == 1 ? 0 : 2;
            logmsg("movement: %s (F11)", view_smooth == 2 ? "smooth, mouse turning straight from the mouse" : view_smooth ? "smooth, everything one tick behind" : "as the game, 18 frames a second");
            break;
          }
          pc_key(e.key.scancode, 1);
          break;
        case SDL_EVENT_KEY_UP: pc_key(e.key.scancode, 0); break;
        case SDL_EVENT_MOUSE_MOTION:
          if (captured) {
            frac_x += e.motion.xrel * mouse_speed; frac_y += e.motion.yrel * mouse_speed;
            int dx = (int)frac_x, dy = (int)frac_y;
            frac_x -= dx; frac_y -= dy;
            if (dx || dy) mouse_move(dx, dy);
          }
          break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
          if (!captured) { captured = 1; SDL_SetWindowRelativeMouseMode(win, true); break; }   // first click takes the mouse
          if (e.button.button == SDL_BUTTON_LEFT) mouse_button(0, 1);
          else if (e.button.button == SDL_BUTTON_RIGHT) mouse_button(1, 1);
          break;
        case SDL_EVENT_MOUSE_BUTTON_UP:
          if (e.button.button == SDL_BUTTON_LEFT) mouse_button(0, 0);
          else if (e.button.button == SDL_BUTTON_RIGHT) mouse_button(1, 0);
          break;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
          if (captured) { captured = 0; SDL_SetWindowRelativeMouseMode(win, false); }
          mouse_button(0, 0); mouse_button(1, 0);
          break;
      }
    }

    uint64_t now = SDL_GetTicksNS();
    double real_s = (now - t0) / 1e9;
    if ((tm_dx || tm_dy) && real_s >= tm_t && tm_sent < 1) {       // test mouse movement, spread evenly over its time
      double fr = tm_dur > 0 ? (real_s - tm_t) / tm_dur : 1;
      if (fr > 1) fr = 1;
      int step = (int)(tm_dx * fr) - (int)(tm_dx * tm_sent);
      int step_y = (int)(tm_dy * fr) - (int)(tm_dy * tm_sent);
      tm_sent = fr;
      if (step || step_y) mouse_move(step, step_y);
    }
    for (int k = 0; k < ntkeys; k++) {
      if (!tkeys[k].down && real_s >= tkeys[k].t) { if (tkeys[k].sc == SDL_SCANCODE_UNKNOWN) mouse_button(1, 1); else pc_key(tkeys[k].sc, 1); tkeys[k].down = 1; }
      if (tkeys[k].down && !tkeys[k].done && real_s >= tkeys[k].t + tkeys[k].hold) { if (tkeys[k].sc == SDL_SCANCODE_UNKNOWN) mouse_button(1, 0); else pc_key(tkeys[k].sc, 0); tkeys[k].done = 1; }
    }
    uint64_t target = base_cycles + (uint64_t)((now - t0) / 1e6 * cycles_per_ms);
    if (target > cpu.cycles + 100ull * cycles_per_ms) {
      // fell more than a tenth of a second behind (window dragged, PC busy): don't race to catch up
      t0 = now; base_cycles = cpu.cycles; target = cpu.cycles + 10ull * cycles_per_ms;
    }
    machine_run(target);
    while (poke_done < npoke && machine_ms() >= poke_t[poke_done] * 1000) { ww(lin(0x1000, (uint16_t)poke_off[poke_done]), (uint16_t)poke_val[poke_done]); poke_done++; }
    journal_tick();
    // side views (view.c): one each time round while the game waits for its clock, more if there is time to spare
    for (int built = 0; view_side_due() && (!built || SDL_GetTicksNS() - loop_start < 4000000ull); built++) {
      uint64_t a = SDL_GetTicksNS();
      view_side_build();
      uint64_t took = SDL_GetTicksNS() - a;
      side_ns += took; side_n++;
      if (took > side_max) side_max = took;
    }

    if (audio) {
      static int16_t sbuf[8192], silence[4096];
      int n = sound_take(sbuf, 8192);
      int queued = SDL_GetAudioStreamQueued(audio) / 2;          // samples waiting to be played
      if (queued > snd_maxq) snd_maxq = queued;
      if (queued < (int)srate / 100) {                           // nearly dry: put a cushion of 40 ms back
        SDL_PutAudioStreamData(audio, silence, (int)(srate / 25) * 2);
        snd_refills++;
      }
      snd_qsum += queued; snd_qn++;
      // Keep about 45 ms waiting. The sound card's clock and the PC's clock never agree exactly, so play
      // half a percent faster or slower when the wait drifts (far too small to hear), 2% when it's well over. Only if it still
      // gets past 120 ms (PC stalled) skip slices until it's back down.
      int target = (int)srate * 45 / 1000, band = (int)srate / 100;
      float ratio = queued > target + 3 * band ? 1.02f : queued > target + band ? 1.005f : queued < target - band ? 0.995f : 1.0f;
      if (ratio != snd_ratio) { snd_ratio = ratio; SDL_SetAudioStreamFrequencyRatio(audio, ratio); }
      if (queued > (int)srate * 120 / 1000) snd_trim = 1;
      else if (queued < target) snd_trim = 0;
      if (snd_trim) snd_dropped += n;
      else if (n > 0) { SDL_PutAudioStreamData(audio, sbuf, n * 2); snd_put += n; }
    }

    double flash = hit_cue_flash();                 // the red flash when the player is hurt: redraw while it shows
    if (ega_writes != last_writes || flash != last_flash) {
      last_writes = ega_writes;
      last_flash = flash;
      ega_render(small);
      view_pointer_take(small);     // the runner draws the pointer itself, below
      if (!tall) view_alpha(small);
      hit_cue_overlay(small, flash, !tall);
      if (tall) {
        upscale();
        SDL_UpdateTexture(tex, NULL, big, BIG_W * (int)sizeof(uint32_t));
      } else { SDL_UpdateTexture(tex1, NULL, small, SRC_W * (int)sizeof(uint32_t)); up_stale = 1; }
      if (test_hit_shot && flash >= 1.0) {
        if (tall) save_bmp(test_hit_shot, big, BIG_W, BIG_H); else save_bmp(test_hit_shot, small, SRC_W, SRC_H);
        test_hit_shot = NULL;
      }
      drawn++;
    }
    int ow = 0, oh = 0;
    SDL_GetRenderOutputSize(ren, &ow, &oh);
    SDL_FRect dst;
    if (tall) {
      float s = (ow / 4.0f < oh / 3.0f) ? ow / 4.0f : oh / 3.0f;
      dst = (SDL_FRect){ (ow - 4 * s) / 2, (oh - 3 * s) / 2, 4 * s, 3 * s };
    } else {
      float k = (float)ow / SRC_W < (float)oh / SRC_H ? (float)ow / SRC_W : (float)oh / SRC_H;   // screen pixels per game pixel
      if (whole || k < 1) k = (float)(int)k;
      if (k < 1) k = 1;
      int pw = (int)(SRC_W * k + 0.5f), ph = (int)(SRC_H * k + 0.5f);
      dst = (SDL_FRect){ (float)((ow - pw) / 2), (float)((oh - ph) / 2), (float)pw, (float)ph };
    }
    if ((int)dst.w != shown_w || (int)dst.h != shown_h || ow != shown_ow || oh != shown_oh) {
      shown_w = (int)dst.w; shown_h = (int)dst.h; shown_ow = ow; shown_oh = oh;
      if (tall) logmsg("picture: %d x %d (4:3, smoothed) in a %d x %d window", shown_w, shown_h, ow, oh);
      else logmsg("picture: %d x %d (square pixels, %.2f screen pixels each) in a %d x %d window", shown_w, shown_h, (double)shown_w / SRC_W, ow, oh);
    }
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren);
    const ViewFrame *vfr = tall ? NULL : view_frame();
    if (vfr) draw_sharp_view(ren, vfr, dst.x, dst.y, dst.w / SRC_W);
    if (vfr && pose_log) {
      ViewPass ps[1 + VIEW_SIDES];
      int np = view_passes(vfr, ps), ci = 0;
      for (int i = 0; i < np; i++) if (!ps[i].pose.side) ci = i;
      const ViewPose *pp = &ps[ci].pose;
      const ViewFrame *cf = ps[ci].f;
      static uint8_t lpic[24 * 16];
      float g[6], ox = -999, oy = -999, ow = 0, wx = -999, lx = -1, ly = -1;      // the first picture known in the world, the first wall slab, the pointer
      for (int i = 0; i < cf->n && ox == -999; i++) if (cf->it[i].kind == 2 && cf->it[i].solid && view_place(pp, &cf->it[i], g)) { ox = g[0]; oy = g[1]; ow = g[2]; }
      for (int i = 0; i < cf->n && wx == -999; i++) if (cf->it[i].kind == 0 && cf->it[i].solid == 1 && view_place(pp, &cf->it[i], g)) wx = g[0];
      view_pointer(&lx, &ly, lpic);
      fprintf(pose_log, "%.2f %llu %.3f %.2f %.2f %.3f %.3f %.3f %.3f %.3f %d %llu %.2f %.2f%c", machine_ms(), (unsigned long long)vfr->serial, pp->angle, pp->cx, pp->cz, pp->t, ox, oy, ow, wx,
              np, (unsigned long long)cf->serial, lx, ly, 10);
    }
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    if (tall) SDL_RenderTexture(ren, tex, NULL, &dst);
    else if ((int)dst.w % SRC_W == 0) SDL_RenderTexture(ren, tex1, NULL, &dst);       // a whole number: as it is
    else {
      int ki = (int)dst.w / SRC_W + 1;
      if (!up || up_k != ki) {
        if (up) SDL_DestroyTexture(up);
        up = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, SRC_W * ki, SRC_H * ki);
        up_k = ki; up_stale = 1;
        if (up) { SDL_SetTextureScaleMode(up, SDL_SCALEMODE_LINEAR); SDL_SetTextureBlendMode(up, SDL_BLENDMODE_BLEND); }
      }
      if (up && up_stale) {
        SDL_SetRenderTarget(ren, up);
        SDL_SetTextureBlendMode(tex1, SDL_BLENDMODE_NONE);      // copy the clear pixels as clear
        SDL_RenderTexture(ren, tex1, NULL, NULL);
        SDL_SetTextureBlendMode(tex1, SDL_BLENDMODE_BLEND);
        SDL_SetRenderTarget(ren, NULL);
        up_stale = 0;
      }
      SDL_RenderTexture(ren, up ? up : tex1, NULL, &dst);
    }
    if (bigmap_on) {
      // the big map (Tab): the game's own hand-held map made large, over the picture. Only while the game
      // is showing its own, and with the same marks (view.c). The game carries on underneath.
      static uint8_t walls[80 * 50];
      float mx, mz, ma;
      if (view_bigmap(walls, &mx, &mz, &ma)) {
        float sq = dst.w / 80.0f;
        SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 190);
        SDL_RenderFillRect(ren, &dst);
        SDL_SetRenderDrawColor(ren, 176, 176, 176, 255);
        for (int r = 0; r < 50; r++)
          for (int c = 0; c < 80; ) {
            if (!walls[r * 80 + c]) { c++; continue; }
            int c0 = c;
            while (c < 80 && walls[r * 80 + c]) c++;
            SDL_FRect wr = { dst.x + c0 * sq, dst.y + r * sq, (c - c0) * sq, sq };
            SDL_RenderFillRect(ren, &wr);
          }
        // the player: a dot that blinks, and three small marks the way they face
        float cx = dst.x + mx * sq, cy = dst.y + mz * sq, th = ma * 6.2831853f / 512.0f;
        float fx = -SDL_cosf(th), fz = -SDL_sinf(th);
        int blink = (int)((SDL_GetTicks() / 250) & 1);
        SDL_SetRenderDrawColor(ren, 255, blink ? 255 : 70, blink ? 255 : 40, 255);
        SDL_FRect me = { cx - sq * 0.45f, cy - sq * 0.45f, sq * 0.9f, sq * 0.9f };
        SDL_RenderFillRect(ren, &me);
        SDL_SetRenderDrawColor(ren, 255, 200, 0, 255);
        for (int i = 1; i <= 3; i++) {
          SDL_FRect t = { cx + fx * sq * 0.7f * i - sq * 0.17f, cy + fz * sq * 0.7f * i - sq * 0.17f, sq * 0.34f, sq * 0.34f };
          SDL_RenderFillRect(ren, &t);
        }
        SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_NONE);
        bigmap_shown++;
      }
    }
    {
      // the pointer, where the mouse has it right now (the game only moves it 18 times a second)
      static uint8_t ppic[24 * 16];
      float px, py;
      if (view_pointer(&px, &py, ppic)) {
        uint32_t ppal[16];
        ega_palette(ppal);
        SDL_Texture *pt = picture_texture(ren, ppic, 24, 16, ppal);
        if (pt) {
          SDL_Rect pclip = { (int)dst.x, (int)dst.y, (int)dst.w, (int)dst.h };
          SDL_FRect pr = { dst.x + px * dst.w / SRC_W, dst.y + py * dst.h / SRC_H, 24 * dst.w / SRC_W, 16 * dst.h / SRC_H };
          SDL_SetRenderClipRect(ren, &pclip);
          SDL_RenderTexture(ren, pt, NULL, &pr);
          SDL_SetRenderClipRect(ren, NULL);
        }
      }
    }
    if (test_screen && (real_s >= test_screen_at || (test_screen_hit == 1 && hit_cue_flash() >= 1.0) || (test_screen_hit == 2 && vfr && vfr->nspr >= 2 && real_s > 12))) {
      SDL_Surface *shot = SDL_RenderReadPixels(ren, NULL);
      if (shot) { SDL_SaveBMP(shot, test_screen); SDL_DestroySurface(shot); }
      static uint32_t own[SRC_W * SRC_H];
      char p2[800]; snprintf(p2, sizeof p2, "%s.game.bmp", test_screen);
      ega_render(own); save_bmp(p2, own, SRC_W, SRC_H);            // the game's own picture of the same moment
      logmsg("test: screen saved at %.2f s, sharp view %s", real_s, vfr ? "on" : "off");
      test_screen = NULL;
    }
    if (ser_prefix && ser_i < ser_n && real_s >= ser_t + ser_i * ser_step) {
      char p3[800];
      SDL_Surface *shot = SDL_RenderReadPixels(ren, NULL);
      snprintf(p3, sizeof p3, "%s%02d.bmp", ser_prefix, ser_i);
      if (shot) { SDL_SaveBMP(shot, p3); SDL_DestroySurface(shot); }
      static uint32_t own2[SRC_W * SRC_H];
      snprintf(p3, sizeof p3, "%s%02d.game.bmp", ser_prefix, ser_i);
      ega_render(own2); save_bmp(p3, own2, SRC_W, SRC_H);
      snprintf(p3, sizeof p3, "%s%02d.txt", ser_prefix, ser_i);
      view_dump(p3);
      ser_i++;
    }
    SDL_RenderPresent(ren);
    frames++;
    if (SDL_GetTicksNS() - loop_start < 1000000ull) SDL_Delay(1);   // no vsync (hidden window): don't spin

    if (test_seconds > 0 && real_s >= test_seconds) break;
  }

  double real_s = (SDL_GetTicksNS() - t0) / 1e9;
  logmsg("window closed: %.1f real seconds, %.1f machine seconds, %llu loops (%.0f a second), %llu pictures drawn", real_s,
         machine_ms() / 1000.0, (unsigned long long)frames, frames / (real_s > 0 ? real_s : 1), (unsigned long long)drawn);
  if (side_n) logmsg("side views: %llu worked out by the window, %.2f ms each on average, %.2f ms the longest", (unsigned long long)side_n, side_ns / 1e6 / side_n, side_max / 1e6);
  if (audio) {
    logmsg("sound: %llu samples played (%.1f s), %llu skipped (%.0f ms), cushion refilled %llu times, waiting to play: %d ms on average, %d ms at most, %llu chip writes",
           (unsigned long long)snd_put, snd_put / (double)srate, (unsigned long long)snd_dropped, snd_dropped * 1000.0 / srate,
           (unsigned long long)snd_refills, (int)(snd_qn ? snd_qsum / snd_qn * 1000 / srate : 0), (int)(snd_maxq * 1000ll / srate),
           (unsigned long long)sound_chip_writes);
    SDL_DestroyAudioStream(audio);
  }
  if (hit_cue_mode) logmsg("hit cue: %llu hits", (unsigned long long)hit_cue_count);
  view_report();
  journal_report();
  if (bigmap_shown) logmsg("big map: drawn on %llu pictures", bigmap_shown);
  if (test_shot) {
    ega_render(small); hit_cue_overlay(small, hit_cue_flash(), 0);
    if (tall) { upscale(); save_bmp(test_shot, big, BIG_W, BIG_H); } else save_bmp(test_shot, small, SRC_W, SRC_H);
  }
  SDL_DestroyTexture(tex1);
  SDL_DestroyTexture(tex);
  SDL_DestroyRenderer(ren);
  SDL_DestroyWindow(win);
  SDL_Quit();
  if (log_file) fclose(log_file);
  return 0;
}
