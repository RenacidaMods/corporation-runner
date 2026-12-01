// Corporation runner: the floors-visited list.
// The game keeps no record of where the player has been (a saved game holds the one floor the player is on),
// so the runner keeps one: a plain text file, written again whenever something changes, with a line for
// every floor and a dated log underneath.
// Everything in it is read from the running game's own memory:
//   DS:1945  the floor the player is on, 0 to 15 (the lift counts through the floors between on its way)
//   DS:2A38  the security clearance, 0 to 7 (raised by one at a terminal, 2CAD:A510)
//   DS:3586  a byte for each floor: not 0 once that floor's terminal has raised the clearance (2CAD:A4F0)
//   DS:BCE8  two characters for each floor: what the lift's display calls it (2CAD:B1E2). The first is
//            0 or 0Ch, shown as "0" and "L"; the second is a digit. Floors 5, 6 and 7 are all "00".
//   DS:BD50  16 bytes for each clearance: 0 where the lift will take the player to that floor (2CAD:B0DA)
// The main loop's frame (2CAD:009C) is the sign that a game is being played.
#include "runner.h"
#include <time.h>

#define DSEG 0x1000
#define FLOORS 16
#define LOG_MAX 4000

static char path[800];
static int on, started;
static uint64_t beats, beats_seen;
static char name[FLOORS][10];
static char *logline[LOG_MAX];
static int nlog;
static int seen_level = -1, seen_clear = -1, pending = -1;
static double pending_ms;
static uint8_t seen_term[FLOORS];
static uint64_t lines_added;

static void on_beat(void) { if (!machine_sandbox) beats++; }      // 2CAD:009C, once a frame of play

static void stamp(char *out, size_t n) {
  time_t t = time(NULL);
  struct tm *lt = localtime(&t);
  if (lt) strftime(out, n, "%d/%m/%Y %H:%M", lt); else snprintf(out, n, "??/??/???? ??:??");
}

static void add(const char *text) {
  char when[24], buf[300];
  stamp(when, sizeof when);
  snprintf(buf, sizeof buf, "%s  %s", when, text);
  if (nlog == LOG_MAX) { free(logline[0]); memmove(logline, logline + 1, (LOG_MAX - 1) * sizeof logline[0]); nlog--; }
  size_t len = strlen(buf) + 1;
  logline[nlog] = (char *)malloc(len);
  if (!logline[nlog]) return;
  memcpy(logline[nlog], buf, len);
  nlog++; lines_added++;
}

// the log part of the file as it is now (so the list carries on from one day's play to the next)
static void read_file(void) {
  FILE *f = fopen(path, "rb");
  if (!f) return;
  char buf[400];
  int in_log = 0;
  while (fgets(buf, sizeof buf, f)) {
    size_t n = strlen(buf);
    while (n && (buf[n - 1] == 10 || buf[n - 1] == 13 || buf[n - 1] == ' ')) buf[--n] = 0;
    if (!in_log) { if (!strcmp(buf, "Log")) in_log = 1; continue; }
    if (!n || nlog == LOG_MAX) continue;
    logline[nlog] = (char *)malloc(n + 1);
    if (!logline[nlog]) break;
    memcpy(logline[nlog], buf, n + 1);
    nlog++;
  }
  fclose(f);
}

// which floor a log line names (" on floor NAME"), or -1
static int line_floor(const char *s) {
  const char *p = strstr(s, " on floor ");
  if (!p) return -1;
  p += 10;
  for (int i = 0; i < FLOORS; i++) {
    size_t n = strlen(name[i]);
    if (!strncmp(p, name[i], n) && (p[n] == 0 || p[n] == ',' || p[n] == ' ' || p[n] == '.')) return i;
  }
  return -1;
}

static void write_file(void) {
  char tmp[820];
  snprintf(tmp, sizeof tmp, "%s.new", path);
  FILE *f = fopen(tmp, "wb");
  if (!f) { log_once("journal-write", "floors list: can't write %s", path); return; }
  const char *nl = "\r\n";
  char when[24], last[FLOORS][12];
  stamp(when, sizeof when);
  memset(last, 0, sizeof last);
  for (int i = 0; i < nlog; i++) {
    int fl = line_floor(logline[i]);
    if (fl < 0) continue;
    const char *s = logline[i];
    if (strlen(s) >= 10 && s[2] == '/' && s[5] == '/') { memcpy(last[fl], s, 10); last[fl][10] = 0; } else strcpy(last[fl], "?");
  }
  uint32_t d = lin(DSEG, 0);
  fprintf(f, "Corporation: floors visited%s", nl);
  fprintf(f, "Kept up to date by the runner while you play. Last change: %s.%s%s", when, nl, nl);
  fprintf(f, "Now on floor %s. Security clearance %d (7 is the highest).%s%s", name[seen_level], seen_clear, nl, nl);
  fprintf(f, "%-7s%-30s%-16s%s%s", "Floor", "Been there", "Terminal used", "Lift", nl);
  char todo[200] = "";
  for (int i = 0; i < FLOORS; i++) {
    char been[40], lift[40];
    if (last[i][0] && last[i][0] != '?') snprintf(been, sizeof been, "yes, last on %s", last[i]);
    else if (last[i][0]) snprintf(been, sizeof been, "yes");
    else if (seen_term[i]) snprintf(been, sizeof been, "yes (before this list began)");
    else snprintf(been, sizeof been, "no record yet");
    int need = -1;
    for (int c = 0; c < 8 && need < 0; c++) if (mem[d + 0xBD50 + c * 16 + i] == 0) need = c;
    if (need < 0) snprintf(lift, sizeof lift, "no lift button (walk there)");
    else if (need <= seen_clear) snprintf(lift, sizeof lift, "open to you");
    else snprintf(lift, sizeof lift, "needs clearance %d", need);
    fprintf(f, "%-7s%-30s%-16s%s%s", name[i], been, seen_term[i] ? "yes" : "no", lift, nl);
    if (!last[i][0] && !seen_term[i] && need >= 0 && need <= seen_clear && strlen(todo) + 12 < sizeof todo) {
      if (todo[0]) strcat(todo, ", ");
      strcat(todo, name[i]);
    }
  }
  fprintf(f, "%sOpen to you by lift, with no record yet: %s.%s", nl, todo[0] ? todo : "none", nl);
  fprintf(f, "%s\"No record yet\" means not since this list began, and no terminal used there.%s", nl, nl);
  fprintf(f, "\"Terminal used\" is the game's own memory of where you raised your clearance.%s%s", nl, nl);
  fprintf(f, "Log%s", nl);
  for (int i = 0; i < nlog; i++) fprintf(f, "%s%s", logline[i], nl);
  int bad = ferror(f);
  if (fclose(f) || bad) { remove(tmp); log_once("journal-write", "floors list: can't write %s", path); return; }
  remove(path);
  if (rename(tmp, path)) log_once("journal-write", "floors list: can't write %s", path);
}

void journal_init(const char *file) {
  on = 0;
  if (!file || !file[0]) return;
  uint32_t d = lin(DSEG, 0), beat = lin(0x2CAD, 0x009C);
  if (mem[beat] != 0xA1 || mem[beat + 1] != 0x47 || mem[beat + 2] != 0x19) { logmsg("floors list: off (this game's main loop isn't the one known)"); return; }
  // the floors' names as the lift shows them; the three parts of the ground floor get a letter each
  int same[FLOORS];
  for (int i = 0; i < FLOORS; i++) {
    uint8_t a = mem[d + 0xBCE8 + i * 2], b = mem[d + 0xBCE8 + i * 2 + 1];
    if ((a != 0 && a != 0x0C) || b > 9) { logmsg("floors list: off (the lift's floor names aren't as known)"); return; }
    snprintf(name[i], sizeof name[i], "%c%d", a ? 'L' : '0', b);
  }
  for (int i = 0; i < FLOORS; i++) { same[i] = 0; for (int j = 0; j < FLOORS; j++) if (j != i && !strcmp(name[i], name[j])) same[i] = 1; }
  for (int i = 0; i < FLOORS; i++) {
    if (!same[i]) continue;
    int nth = 0;
    for (int j = 0; j < i; j++) if (same[j] && !strncmp(name[i], name[j], 2)) nth++;
    size_t n = strlen(name[i]);
    name[i][n] = ' '; name[i][n + 1] = (char)('A' + nth); name[i][n + 2] = 0;
  }
  snprintf(path, sizeof path, "%s", file);
  read_file();
  cpu_add_hook(beat, on_beat);
  on = 1;
  logmsg("floors list: %s (%d lines so far)", path, nlog);
}

// each time round the window's loop
void journal_tick(void) {
  if (!on || beats == beats_seen) return;
  beats_seen = beats;
  if (beats < 10) return;
  uint32_t d = lin(DSEG, 0);
  int level = rw(d + 0x1945), clr = rw(d + 0x2A38);
  if (level < 0 || level >= FLOORS || clr < 0 || clr > 7) return;
  double now = machine_ms();
  char buf[160];
  int changed = 0;
  if (!started) {
    started = 1; seen_level = level; seen_clear = clr;
    memcpy(seen_term, mem + d + 0x3586, FLOORS);
    snprintf(buf, sizeof buf, "playing on floor %s, clearance %d", name[level], clr);
    add(buf); changed = 1;
  } else {
    if (level != seen_level) {
      // the lift counts through the floors between: only a floor the player stays on counts
      if (pending != level) { pending = level; pending_ms = now; }
      else if (now - pending_ms >= 1500) {
        seen_level = level; pending = -1;
        snprintf(buf, sizeof buf, "arrived on floor %s", name[level]);
        add(buf); changed = 1;
      }
    } else pending = -1;
    if (clr != seen_clear) {
      if (clr > seen_clear) snprintf(buf, sizeof buf, "clearance raised to %d at a terminal on floor %s", clr, name[level]);
      else snprintf(buf, sizeof buf, "clearance is now %d (another game)", clr);
      seen_clear = clr; add(buf); changed = 1;
    }
    if (memcmp(seen_term, mem + d + 0x3586, FLOORS)) { memcpy(seen_term, mem + d + 0x3586, FLOORS); changed = 1; }
  }
  if (changed) write_file();
}

void journal_report(void) {
  if (on) logmsg("floors list: %llu lines added this time", (unsigned long long)lines_added);
}
