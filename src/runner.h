// Corporation runner: shared declarations.
// A small 8086 machine that runs the player's own CORP.EXE and stands in for DOS, the BIOS and the PC's
// hardware (EGA/VGA card, timer, keyboard, mouse). No game code or data lives in this source.
#ifndef RUNNER_H
#define RUNNER_H
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define RUNNER_VERSION "0.1"

// ---- processor ----
typedef struct CPU {
  uint16_t r[8];   // AX CX DX BX SP BP SI DI
  uint16_t s[4];   // ES CS SS DS
  uint16_t ip, fl;
  int halted;      // HLT: waiting for an interrupt
  int int_delay;   // interrupts held off for one instruction (after STI, MOV SS, POP SS)
  int running;     // 0 once the program has ended or faulted
  int exit_code;
  uint64_t cycles; // instructions run so far: the machine's clock
} CPU;
enum { AX, CX, DX, BX, SP, BP, SI, DI };
enum { ES, CS, SS, DS };
#define F_C 0x001
#define F_P 0x004
#define F_A 0x010
#define F_Z 0x040
#define F_S 0x080
#define F_T 0x100
#define F_I 0x200
#define F_D 0x400
#define F_O 0x800

extern CPU cpu;
extern uint8_t mem[0x110000];
void cpu_init(void);
void cpu_step(void);
extern uint16_t cpu_watch_seg, cpu_watch_skip_ip;
extern uint32_t cpu_watch_lin;
void cpu_add_hook(uint32_t lin_addr, void (*fn)(void));   // call fn each time the program reaches this address

extern FILE *speaker_log;
void cpu_interrupt(int n);
void cpu_fault(const char *why);
void cpu_dump_trace(FILE *f);

// byte registers AL CL DL BL AH CH DH BH
static inline uint8_t *reg8(int i) { return ((uint8_t *)&cpu.r[i & 3]) + (i >> 2); }
#define AL (*reg8(0))
#define CL (*reg8(1))
#define DL (*reg8(2))
#define BL (*reg8(3))
#define AH (*reg8(4))
#define CH (*reg8(5))
#define DH (*reg8(6))
#define BH (*reg8(7))

// ---- memory (video memory at A000 goes through the EGA card) ----
uint8_t ega_read(uint32_t off);
void ega_write(uint32_t off, uint8_t v);
static inline uint8_t rb(uint32_t a) {
  if ((a - 0xA0000u) < 0x10000u) return ega_read(a - 0xA0000u);
  return mem[a];
}
extern int prof_on, prof_call_flag;
extern uint32_t prof_range_lo, prof_range_hi;           // test aid (profile.c)
void prof_start(uint32_t lo, uint32_t hi);
void prof_step(uint32_t here);
void prof_write(uint32_t a);
void prof_stop(const char *path);
static inline void wb(uint32_t a, uint8_t v) {
  if (prof_on) prof_write(a);
  if (a >= 0xA0000u) {
    if (a < 0xB0000u) ega_write(a - 0xA0000u, v);
    else if (a < 0xF0000u || a >= 0x100000u) mem[a] = v;  // the BIOS stubs at F000 are read-only
    return;
  }
  mem[a] = v;
}
static inline uint32_t lin(uint16_t seg, uint16_t off) { return ((uint32_t)seg << 4) + off; }
static inline uint16_t rw(uint32_t a) { return (uint16_t)(rb(a) | (rb(a + 1) << 8)); }
static inline void ww(uint32_t a, uint16_t v) { wb(a, (uint8_t)v); wb(a + 1, (uint8_t)(v >> 8)); }

// ---- machine: ports, interrupt controller, timer, keyboard, mouse ----
extern int cycles_per_ms;
void machine_init(void);
uint8_t port_in(uint16_t port);
void port_out(uint16_t port, uint8_t v);
void machine_run(uint64_t until_cycle);       // run the processor up to this cycle count
void irq_raise(int irq);
void key_event(uint8_t scancode, int down);   // PC set 1 scancode
void mouse_move(int dx, int dy);              // in mickeys
void mouse_button(int button, int down);      // 0 left, 1 right
void host_int(uint8_t n);                     // BIOS/DOS services, called from the stubs at F000
double machine_ms(void);                      // machine time in milliseconds

// ---- EGA/VGA card ----
void ega_init(void);
void ega_set_mode(int mode, int clear);
uint8_t ega_port_in(uint16_t port);
void ega_port_out(uint16_t port, uint8_t v);
void ega_render(uint32_t *out);               // 320 x 200, 0x00RRGGBB
void ega_set_dac(int idx, uint8_t r, uint8_t g, uint8_t b);
void ega_set_palreg(int idx, uint8_t v);
uint8_t ega_get_palreg(int idx);
void ega_get_dac(int idx, uint8_t *rgb);
void ega_set_start(uint16_t start);
int ega_mode(void);
uint16_t ega_start(void);                     // where in the card's memory the shown picture starts
uint8_t ega_get_pixel(uint32_t off, int bit); // one pixel's colour number: byte offset in a plane, bit 7 = leftmost
void ega_palette(uint32_t *pal16);            // the 16 colours now, 0x00RRGGBB
extern uint64_t ega_writes;                   // counts writes to video memory (to see if a frame changed)

// ---- sound (the AdLib chip) ----
void sound_init(void);
uint32_t sound_rate(void);                    // samples a second (49,716, the chip's own rate)
void sound_opl_write(uint8_t reg, uint8_t v);
void sound_speaker_play(const uint16_t *ticks, const uint16_t *divisor, int n);   // a PC speaker tune: (18.2 Hz ticks, timer divisor) pairs
extern double sound_speaker_volume;

// ---- the sharp 3D view (view.c) ----
#define VIEW_MAX 1200
typedef struct { uint8_t kind, colour, solid; int16_t v[6]; float f[6]; float w[8]; } ViewItem;
  // kind 0: wall slab (x1, x2, top1, top2, bottom1, bottom2); 1: upright edge (x, top, bottom); 2: a picture (creature, object)
  // v: the whole game pixels the game drew with; f: where to draw, in game pixels with fractions
  // solid: w holds the item in the game's own space, so it can be drawn again from another viewpoint. 1 = known, 2 = known, and
  //   a corner is behind the player (there f holds the made-up numbers the game itself draws with).
  //   slab, edge: for each corner: across, away, top and bottom heights, all measured from the player.
  //   picture: v = x, y, columns, rows the game drew, and which picture (v[4]); f = the whole picture's place (x, y, width, height),
  //   then where its middle point falls (f[4], f[5]); w = the middle point (across, away, height), how far it moved in the world
  //   since the frame before (w[3] x, w[4] z, w[5] height; w[7] = 1 when known), and its distance for the frame's own viewpoint (w[6]).
#define VIEW_SPRITES 48
#define VIEW_POOL 400000
typedef struct { int w, h, off, step;         // a creature or object picture: w x h colour numbers at pool[off], 0 = clear; step: the game's scale (256 = full size)
                 int known; uint16_t id; float wx, wz, wh; } ViewSprite;   // which of the game's objects it is and where that stands in the world
typedef struct { int valid; uint64_t serial; uint8_t row[138]; int n; ViewItem it[VIEW_MAX];   // row: the cleared view's colour, row by row
                 int nspr, pool_used; ViewSprite spr[VIEW_SPRITES]; uint8_t pool[VIEW_POOL];
                 // where the player stood and looked for this frame and the one before, for smooth movement
                 int posed, has_prev; float cam_x, cam_z, angle, eye, p_cam_x, p_cam_z, p_angle, p_eye, mouse_steps, mouse_rem; double shown_ms;
                 // side views: off = how far round from the frame's own facing this list looks (steps), ready = worked out and usable;
                 // on the frame's own list: sides_done = its side views are finished (or given up), at ready_ms; walked = the game drew its walls
                 float off; int ready, sides_done, walked; double ready_ms; } ViewFrame;
// a viewpoint to draw one list from: turn (t1, t2 from the game's table), shifts from the list's own eye, the turn in steps from
// the frame's own, how far its moving things have got (t), whether it is a side view's list, and the wedge of the world the
// list is drawn for: up to two upright planes through the frame's eye, a point (dx, dz) being inside when ca * dx + cb * dz >= 0
typedef struct { float t1, t2, cx, cz, eye, da, angle, t; int side, nclip; float ca[2], cb[2]; } ViewPose;
#define VIEW_SIDES 4
typedef struct { const ViewFrame *f; ViewPose pose; } ViewPass;
extern float view_test_turn;
extern int view_smooth;                       // 0 = each game frame as it is, 1 = smooth, 2 = instant mouse turning (see view.c)
void view_pose(const ViewFrame *f, ViewPose *p);                    // the viewpoint for this moment
int view_place(const ViewPose *p, const ViewItem *it, float *out);  // an item's numbers (as f) from that viewpoint; 0 = nothing to draw. A picture: x, y, width, height, then the leftmost and rightmost x it may show at
int view_passes(const ViewFrame *shown, ViewPass *out);             // the lists to draw now (the frame's own and its side views), furthest first, each with its viewpoint; how many
int view_side_due(void);                      // a side view is waiting to be worked out
void view_side_build(void);                   // work one out (the game's own code, run on a copy of the machine that is then put back)
int view_pointer(float *x, float *y, uint8_t *pic);   // the game's pointer, where the mouse has it right now: 24 x 16 colour numbers (0 = clear); 0 = the game isn't showing one
int view_map(uint8_t *pix, int *x, int *y, int *keep);   // the hand-held map, when the game is showing it: its marks as 32 x 32 colour numbers (0 = clear), where it goes in the view, and which colour planes the view keeps behind it
int view_bigmap(uint8_t *walls, float *px, float *pz, float *angle);   // the whole floor as the game's own map marks it (80 x 50), the player's square and facing; 0 = the game isn't showing its map
void view_pointer_take(uint32_t *pix);        // take the game's own pointer out of a rendered 320 x 200 picture
int mouse_pending_dy(void);
extern uint32_t machine_idle_lin;             // where the game waits for its clock tick (0 = not known), and the word it waits on
extern uint16_t machine_idle_word;
extern uint64_t machine_idle_skipped;
extern int machine_sandbox;                   // 1 while a side view is being worked out: nothing outside the screen card may be touched
void ega_regs(int load);                      // keep (0) or put in place (1) the card's drawing registers only
void ega_snapshot(int restore);               // keep (0) or put back (1) the whole screen card
void view_flip(void);                         // the screen card began showing the other page
void view_mouse_read(int dx, int turning);    // the game took the mouse movement (turning: the right button was held)
int mouse_pending_dx(void);                   // mouse movement the game hasn't taken yet
int mouse_right_held(void);
                                              // item kind 2: a picture, v = x, y, width and height as the game drew it, and its number in spr
extern int view_sharp, view_track;
extern FILE *view_log;                        // test aid: every frame's list as text
void view_init(void);                         // after the game is loaded
void view_reset(void);
void view_note_write(uint32_t off, uint8_t bits);
const ViewFrame *view_frame(void);            // the frame to draw sharp now, or NULL
void view_alpha(uint32_t *pix);               // make a rendered picture ready to lay over the sharp view
void view_report(void);
void view_dump(const char *path);

// ---- modern controls (controls.c): the controls patch, made in memory ----
extern uint32_t controls_acct_lin;            // where the controls keep the mouse turning left over (0 = not known)
extern int controls_mode;                     // 1 = modern (built in), 0 = the original keys
extern int cameras_fixed;                     // 1 = put the game's camera sight table right (the default), 0 = leave it
void fixes_apply(void);                       // after the game is loaded: corrections to the game itself, made in memory
int controls_apply(void);                     // after the game is loaded; 1 if the modern controls are in place

// ---- the floors-visited list (journal.c): a text file of where the player has been, kept as they play ----
void journal_init(const char *file);          // after the game is loaded; the file's log part is read and carried on
void journal_tick(void);                      // each time round the window's loop
void journal_report(void);

// ---- hit cue (hitcue.c): a sound and a red flash when the player is hurt ----
extern int hit_cue_mode;                      // 1 = sound, 2 = red flash, 3 = both, 0 = off
extern uint64_t hit_cue_count;
void hit_cue_init(void);                      // after the game is loaded
double hit_cue_flash(void);                   // 0 to 1: how strongly the flash shows now
void hit_cue_overlay(uint32_t *pix, double strength, int has_alpha);   // draw it on a 320 x 200 picture (has_alpha: clear pixels get a red glow of their own)
int sound_take(int16_t *out, int max);        // collect the mono samples made since the last call
extern uint64_t sound_chip_writes;
extern FILE *sound_chip_log;

// ---- DOS ----
int dos_load_exe(const char *game_dir, const char *exe_name);
void dos_int21(void);
void bios_int10(void);
void bios_int16(void);
void mouse_int33(void);
void set_stack_flag(uint16_t flag, int on);   // change a flag in the FLAGS word the INT pushed
void bios_key_from_irq(void);                 // default INT 9: feed the BIOS key buffer

// ---- logging ----
extern FILE *log_file;
void logmsg(const char *fmt, ...);
void log_once(const char *key, const char *fmt, ...);
#endif
