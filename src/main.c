// Corporation runner, test driver: runs the game with no window, against the machine's own clock, with
// timed key presses and mouse moves, and saves pictures of the screen. The same run always gives the
// same pictures, so they can be compared with DOSBox and between builds.
//   corprun --game DIR [--exe CORP.EXE] [--seconds 40] [--every 1] [--keys "4:Space,8:W:1.5"]
//           [--moves "t:dx:dy:seconds"] [--out DIR] [--tag run] [--cycles 20000] [--log FILE]
//           [--wav FILE]   (the game's sound, saved as a WAV file)
//           [--chip-log FILE]   (every write to the sound chip, to compare with a DOSBox capture)
// Keys: time in seconds, key name, optional hold time. LMB and RMB are the mouse buttons.
#include "runner.h"

typedef struct { double t, hold; int code; int down, done; } KeyPlan;
typedef struct { double t, dur; int dx, dy; double sent; } MovePlan;
static KeyPlan keys[128]; static int nkeys;
static MovePlan moves[64]; static int nmoves;

static int key_code(const char *n) {
  static const struct { const char *name; int sc; } tab[] = {
    {"Escape", 0x01}, {"Return", 0x1C}, {"Space", 0x39}, {"Up", 0x48}, {"Down", 0x50}, {"Left", 0x4B}, {"Right", 0x4D},
    {"LCtrl", 0x1D}, {"LShift", 0x2A}, {"LAlt", 0x38}, {"Tab", 0x0F}, {"Backspace", 0x0E},
    {"F1", 0x3B}, {"F2", 0x3C}, {"F3", 0x3D}, {"F4", 0x3E}, {"F5", 0x3F}, {"F6", 0x40}, {"F7", 0x41}, {"F8", 0x42}, {"F9", 0x43}, {"F10", 0x44},
    {"LMB", -1}, {"RMB", -2}, {NULL, 0}};
  static const char row1[] = "1234567890", row2[] = "QWERTYUIOP", row3[] = "ASDFGHJKL", row4[] = "ZXCVBNM";
  for (int i = 0; tab[i].name; i++) if (!_stricmp(tab[i].name, n)) return tab[i].sc;
  if (strlen(n) == 1) {
    char c = n[0]; if (c >= 'a' && c <= 'z') c -= 32;
    const char *p;
    if ((p = strchr(row1, c)) != NULL) return 0x02 + (int)(p - row1);
    if ((p = strchr(row2, c)) != NULL) return 0x10 + (int)(p - row2);
    if ((p = strchr(row3, c)) != NULL) return 0x1E + (int)(p - row3);
    if ((p = strchr(row4, c)) != NULL) return 0x2C + (int)(p - row4);
  }
  fprintf(stderr, "unknown key %s\n", n);
  exit(2);
}
static void send_key(int code, int down) {
  if (code == -1) mouse_button(0, down);
  else if (code == -2) mouse_button(1, down);
  else key_event((uint8_t)code, down);
}

static void save_bmp(const char *path, const uint32_t *pix) {
  FILE *f = fopen(path, "wb");
  if (!f) return;
  uint8_t h[54] = { 'B', 'M' };
  uint32_t size = 54 + 320 * 200 * 3;
  h[2] = (uint8_t)size; h[3] = (uint8_t)(size >> 8); h[4] = (uint8_t)(size >> 16);
  h[10] = 54; h[14] = 40; h[18] = 320 & 255; h[19] = 320 >> 8; h[22] = 200; h[26] = 1; h[28] = 24;
  fwrite(h, 1, 54, f);
  for (int y = 199; y >= 0; y--)
    for (int x = 0; x < 320; x++) { uint32_t c = pix[y * 320 + x]; fputc(c & 255, f); fputc((c >> 8) & 255, f); fputc((c >> 16) & 255, f); }
  fclose(f);
}

static unsigned peek_seg = 0xFFFFF, peek_off;
static const char *dump_mem, *prof_path, *view_path;
  const char *dump_floors = NULL;
static double prof_from = 0, prof_to = 1e9;
static unsigned prof_lo = 1, prof_hi = 0;

int main(int argc, char **argv) {
  controls_mode = 0;   // the test driver keeps the original keys unless --controls modern
  const char *game = NULL, *exe = "CORP.EXE", *out = ".", *tag = "run", *logpath = NULL, *wavpath = NULL;
  double seconds = 40, every = 1;
  for (int i = 1; i < argc; i++) {
    const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : "";
    if (!strcmp(a, "--game")) { game = v; i++; }
    else if (!strcmp(a, "--exe")) { exe = v; i++; }
    else if (!strcmp(a, "--seconds")) { seconds = atof(v); i++; }
    else if (!strcmp(a, "--every")) { every = atof(v); i++; }
    else if (!strcmp(a, "--out")) { out = v; i++; }
    else if (!strcmp(a, "--tag")) { tag = v; i++; }
    else if (!strcmp(a, "--log")) { logpath = v; i++; }
    else if (!strcmp(a, "--wav")) { wavpath = v; i++; }
    else if (!strcmp(a, "--chip-log")) { sound_chip_log = fopen(v, "w"); i++; }
    else if (!strcmp(a, "--cycles")) { cycles_per_ms = atoi(v); i++; }
    else if (!strcmp(a, "--speaker-log")) { speaker_log = fopen(v, "w"); i++; }                        // test aid, see machine.c
    else if (!strcmp(a, "--prof")) { prof_path = v; i++; }                                               // test aid, see profile.c
    else if (!strcmp(a, "--prof-range")) { sscanf(v, "%x-%x", &prof_range_lo, &prof_range_hi); i++; }
    else if (!strcmp(a, "--prof-from")) { prof_from = atof(v); i++; }
    else if (!strcmp(a, "--prof-to")) { prof_to = atof(v); i++; }
    else if (!strcmp(a, "--prof-watch")) { sscanf(v, "%x-%x", &prof_lo, &prof_hi); i++; }
    else if (!strcmp(a, "--view-log")) { view_path = v; i++; }                                           // test aid, see view.c
    else if (!strcmp(a, "--controls")) { controls_mode = !strcmp(v, "modern"); i++; }
    else if (!strcmp(a, "--cameras")) { cameras_fixed = strcmp(v, "original") != 0; i++; }
    else if (!strcmp(a, "--dump-floors")) { dump_floors = v; i++; }                                     // test aid: every floor's data, see below
    else if (!strcmp(a, "--dump-mem")) { dump_mem = v; i++; }                                           // test aid: the loaded program's memory, before it runs
    else if (!strcmp(a, "--hit-cue")) { hit_cue_mode = !strcmp(v, "off") ? 0 : !strcmp(v, "sound") ? 1 : !strcmp(v, "flash") ? 2 : 3; i++; }
    else if (!strcmp(a, "--hit-volume")) { sound_speaker_volume = atof(v); i++; }
    else if (!strcmp(a, "--watch-addr")) { unsigned s = 0, o = 0; sscanf(v, "%x:%x", &s, &o); cpu_watch_lin = (s << 4) + o; i++; }   // test aid, see cpu.c
    else if (!strcmp(a, "--peek")) { sscanf(v, "%x:%x", &peek_seg, &peek_off); i++; }                  // test aid: 16 bytes of memory at the end
    else if (!strcmp(a, "--watch-seg")) { cpu_watch_seg = (uint16_t)strtoul(v, NULL, 16); i++; }       // test aid, see cpu.c
    else if (!strcmp(a, "--watch-skip")) { cpu_watch_skip_ip = (uint16_t)strtoul(v, NULL, 16); i++; }
    else if (!strcmp(a, "--keys")) {
      char buf[2048]; snprintf(buf, sizeof buf, "%s", v); i++;
      for (char *tok = strtok(buf, ","); tok && nkeys < 128; tok = strtok(NULL, ",")) {
        char name[32] = ""; double t = 0, hold = 0.12;
        sscanf(tok, "%lf:%31[^:]:%lf", &t, name, &hold);
        keys[nkeys].t = t; keys[nkeys].hold = hold; keys[nkeys].code = key_code(name); nkeys++;
      }
    } else if (!strcmp(a, "--moves")) {
      char buf[2048]; snprintf(buf, sizeof buf, "%s", v); i++;
      for (char *tok = strtok(buf, ","); tok && nmoves < 64; tok = strtok(NULL, ",")) {
        sscanf(tok, "%lf:%d:%d:%lf", &moves[nmoves].t, &moves[nmoves].dx, &moves[nmoves].dy, &moves[nmoves].dur);
        nmoves++;
      }
    } else { fprintf(stderr, "unknown option %s\n", a); return 2; }
  }
  if (!game) { fprintf(stderr, "need --game DIR (the folder with the player's own copy of the game)\n"); return 2; }
  log_file = logpath ? fopen(logpath, "w") : stdout;
  cpu_init();
  machine_init();
  if (!dos_load_exe(game, exe)) return 1;
  controls_apply();
  fixes_apply();
  if (dump_mem) { FILE *f = fopen(dump_mem, "wb"); if (f) { fwrite(mem + 0x10000, 1, 0x90000, f); fclose(f); } }
  sound_init();
  hit_cue_init();
  view_sharp = 0;                       // the test driver saves the game's own picture
  if (view_path) { view_log = fopen(view_path, "w"); view_init(); }
  FILE *wav = wavpath ? fopen(wavpath, "wb") : NULL;
  uint32_t wav_samples = 0;
  if (wav) { uint8_t zero[44] = {0}; fwrite(zero, 1, 44, wav); }

  static uint32_t pix[320 * 200];
  double next_shot = 0;
  int shots = 0;
  uint64_t total_ms = (uint64_t)(seconds * 1000);
  for (uint64_t ms = 0; ms <= total_ms && cpu.running; ms++) {
    double t = ms / 1000.0;
    if (prof_path && !prof_on && t >= prof_from && t < prof_to) prof_start(prof_lo, prof_hi);
    if (prof_path && prof_on && t >= prof_to) { prof_stop(prof_path); prof_path = NULL; }
    for (int k = 0; k < nkeys; k++) {
      if (!keys[k].down && t >= keys[k].t) { send_key(keys[k].code, 1); keys[k].down = 1; }
      if (keys[k].down && !keys[k].done && t >= keys[k].t + keys[k].hold) { send_key(keys[k].code, 0); keys[k].done = 1; }
    }
    for (int m = 0; m < nmoves; m++) {
      if (t >= moves[m].t && moves[m].sent < 1) {
        double f = moves[m].dur > 0 ? (t - moves[m].t) / moves[m].dur : 1;
        if (f > 1) f = 1;
        int dx = (int)(moves[m].dx * f) - (int)(moves[m].dx * moves[m].sent), dy = (int)(moves[m].dy * f) - (int)(moves[m].dy * moves[m].sent);
        moves[m].sent = f;
        if (dx || dy) mouse_move(dx, dy);
      }
    }
    if (every > 0 && t >= next_shot) {
      char path[700];
      ega_render(pix);
      hit_cue_overlay(pix, hit_cue_flash(), 0);
      if (every < 1) snprintf(path, sizeof path, "%s\\%s-%06d.bmp", out, tag, (int)(next_shot * 1000 + 0.5));
      else snprintf(path, sizeof path, "%s\\%s-%03d.bmp", out, tag, (int)(next_shot + 0.5));
      save_bmp(path, pix);
      shots++;
      next_shot += every;
    }
    machine_run((ms + 1) * (uint64_t)cycles_per_ms);
    if (wav) {
      static int16_t sbuf[4096];
      int n;
      while ((n = sound_take(sbuf, 4096)) > 0) { fwrite(sbuf, 2, n, wav); wav_samples += n; }
    }
  }
  if (wav) {
    uint32_t rate = sound_rate(), bytes = wav_samples * 2, v;
    uint8_t h[44];
    memcpy(h, "RIFF", 4); v = 36 + bytes; memcpy(h + 4, &v, 4); memcpy(h + 8, "WAVEfmt ", 8);
    v = 16; memcpy(h + 16, &v, 4); h[20] = 1; h[21] = 0; h[22] = 1; h[23] = 0;
    memcpy(h + 24, &rate, 4); v = rate * 2; memcpy(h + 28, &v, 4); h[32] = 2; h[33] = 0; h[34] = 16; h[35] = 0;
    memcpy(h + 36, "data", 4); memcpy(h + 40, &bytes, 4);
    fseek(wav, 0, SEEK_SET); fwrite(h, 1, 44, wav); fclose(wav);
    logmsg("sound: %u samples saved, %llu chip writes", wav_samples, (unsigned long long)sound_chip_writes);
  }
  if (dump_floors) {
    // test aid: have the game's own floor loader (2CAD:0640, the routine the lift calls) set up each of the
    // 16 floors in turn, and save the game's data segment after each. Called from the main loop's tick wait
    // (2CAD:00D3), where the game is between frames, and it returns there.
    uint32_t d = lin(0x1000, 0);
    for (int n = 0; n < 16 && cpu.running; n++) {
      int at_wait = 0;
      for (long i = 0; i < 60000000 && cpu.running && !at_wait; i++) {
        if (cpu.s[CS] == 0x2CAD && cpu.ip == 0x00D3) at_wait = 1; else machine_run(cpu.cycles + 1);
      }
      if (!at_wait) { logmsg("floors: the game never reached its tick wait"); break; }
      uint16_t sp0 = cpu.r[SP];
      ww(d + 0x1945, (uint16_t)n);
      cpu.r[SP] -= 2; ww(lin(cpu.s[SS], cpu.r[SP]), 0x00D3);
      cpu.ip = 0x0640;
      int back = 0;
      for (long i = 0; i < 400000000 && cpu.running && !back; i++) {
        machine_run(cpu.cycles + 1);
        if (cpu.s[CS] == 0x2CAD && cpu.ip == 0x00D3 && cpu.r[SP] == sp0) back = 1;
      }
      char p[700]; snprintf(p, sizeof p, "%s%cfloor-%02d.bin", dump_floors, 92, n);
      FILE *f = fopen(p, "wb");
      if (f) { fwrite(mem + d, 1, 0x10000, f); fclose(f); }
      logmsg("floors: floor %d %s, the game's floor number now %d", n, back ? "set up" : "NOT finished", rw(d + 0x1945));
    }
  }
  if (peek_seg != 0xFFFFF) {
    char line[80]; int n = 0;
    for (int i = 0; i < 16; i++) n += snprintf(line + n, sizeof line - n, " %02X", mem[((peek_seg << 4) + peek_off + i) & 0xFFFFF]);
    logmsg("peek %04X:%04X:%s", peek_seg, peek_off, line);
  }
  if (hit_cue_mode) logmsg("hit cue: %llu hits", (unsigned long long)hit_cue_count);
  view_report();
  logmsg("stopped at %04X:%04X after %.1f s of machine time, %d pictures saved, screen mode %02Xh, %s", cpu.s[CS], cpu.ip,
         machine_ms() / 1000.0, shots, ega_mode(), cpu.running ? "still running" : "program ended");
  return cpu.running ? 0 : cpu.exit_code;
}
