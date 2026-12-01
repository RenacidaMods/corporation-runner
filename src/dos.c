// Stand-in for DOS: loads the player's EXE and answers the INT 21h services the game uses
// (files, memory, interrupt vectors, text output, exit).
#include "runner.h"
#include <time.h>
#include <sys/stat.h>
#include <io.h>

#define PSP_SEG 0x0FF0     // so the program loads at segment 1000h, the same numbering as the Ghidra listing
#define ENV_SEG 0x0FE0
#define TOP_SEG 0xA000

static char game_dir[512];
static FILE *files[32];
static char file_names[32][64];
static uint16_t dta_seg = PSP_SEG, dta_off = 0x80;
static struct _finddata_t find_data;
static intptr_t find_handle = -1;

static void ret_ok(void) { set_stack_flag(F_C, 0); }
static void ret_err(uint16_t code) { cpu.r[AX] = code; set_stack_flag(F_C, 1); }

// DOS file name at seg:off -> a path inside the game folder
static void host_path(uint16_t seg, uint16_t off, char *out, size_t n, char *dosname, size_t dn) {
  char name[128];
  int i = 0;
  for (; i < 127; i++) { char c = (char)rb(lin(seg, (uint16_t)(off + i))); if (!c) break; name[i] = c; }
  name[i] = 0;
  const char *p = name;
  if (p[0] && p[1] == ':') p += 2;
  while (*p == '\\' || *p == '/') p++;
  // the game keeps everything in one folder: drop any directory part
  const char *base = p;
  for (const char *q = p; *q; q++) if (*q == '\\' || *q == '/') base = q + 1;
  snprintf(out, n, "%s\\%s", game_dir, base);
  snprintf(dosname, dn, "%s", name);
}

// ---- memory blocks (a simple chain of DOS memory control blocks) ----
static void mcb_set(uint16_t seg, char type, uint16_t owner, uint16_t size) {
  uint32_t a = lin(seg, 0);
  mem[a] = (uint8_t)type; mem[a + 1] = (uint8_t)owner; mem[a + 2] = (uint8_t)(owner >> 8);
  mem[a + 3] = (uint8_t)size; mem[a + 4] = (uint8_t)(size >> 8);
}
static uint16_t mcb_owner(uint16_t seg) { return (uint16_t)(mem[lin(seg, 1)] | (mem[lin(seg, 2)] << 8)); }
static uint16_t mcb_size(uint16_t seg) { return (uint16_t)(mem[lin(seg, 3)] | (mem[lin(seg, 4)] << 8)); }
static char mcb_type(uint16_t seg) { return (char)mem[lin(seg, 0)]; }
#define FIRST_MCB (ENV_SEG - 1)
static void mcb_merge_free(void) {
  uint16_t s = FIRST_MCB;
  for (;;) {
    if (mcb_type(s) == 'Z') break;
    uint16_t nx = (uint16_t)(s + mcb_size(s) + 1);
    if (!mcb_owner(s) && !mcb_owner(nx)) { mcb_set(s, mcb_type(nx), 0, (uint16_t)(mcb_size(s) + mcb_size(nx) + 1)); continue; }
    s = nx;
  }
}
static int mcb_alloc(uint16_t paras, uint16_t *seg, uint16_t *largest) {
  mcb_merge_free();
  uint16_t s = FIRST_MCB;
  *largest = 0;
  for (;;) {
    uint16_t sz = mcb_size(s);
    if (!mcb_owner(s)) {
      if (sz >= paras) {
        if (sz > paras) {
          mcb_set((uint16_t)(s + paras + 1), mcb_type(s), 0, (uint16_t)(sz - paras - 1));
          mcb_set(s, 'M', PSP_SEG, paras);
        } else mcb_set(s, mcb_type(s), PSP_SEG, sz);
        *seg = (uint16_t)(s + 1);
        return 1;
      }
      if (sz > *largest) *largest = sz;
    }
    if (mcb_type(s) == 'Z') break;
    s = (uint16_t)(s + sz + 1);
  }
  return 0;
}
static int mcb_resize(uint16_t block, uint16_t paras, uint16_t *max) {
  uint16_t s = (uint16_t)(block - 1);
  mcb_merge_free();
  uint16_t sz = mcb_size(s), avail = sz;
  char type = mcb_type(s);
  if (type != 'Z') {
    uint16_t nx = (uint16_t)(s + sz + 1);
    if (!mcb_owner(nx)) { avail = (uint16_t)(sz + mcb_size(nx) + 1); type = mcb_type(nx); }
  }
  *max = avail;
  if (paras > avail) return 0;
  if (paras < avail) {
    mcb_set((uint16_t)(s + paras + 1), type, 0, (uint16_t)(avail - paras - 1));
    mcb_set(s, 'M', mcb_owner(s), paras);
  } else mcb_set(s, type, mcb_owner(s), paras);
  return 1;
}

int dos_load_exe(const char *dir, const char *exe_name) {
  char path[600];
  snprintf(game_dir, sizeof game_dir, "%s", dir);
  snprintf(path, sizeof path, "%s\\%s", dir, exe_name);
  FILE *f = fopen(path, "rb");
  if (!f) { logmsg("can't open %s", path); return 0; }
  fseek(f, 0, SEEK_END);
  long size = ftell(f);
  fseek(f, 0, SEEK_SET);
  uint8_t *d = (uint8_t *)malloc(size);
  if (fread(d, 1, size, f) != (size_t)size) { fclose(f); free(d); return 0; }
  fclose(f);
#define W(o) (uint16_t)(d[o] | (d[(o) + 1] << 8))
  if (size < 28 || W(0) != 0x5A4D) { logmsg("%s is not a DOS program", path); free(d); return 0; }
  uint32_t hdr = W(8) * 16u;
  uint32_t img = W(4) * 512u - (W(2) ? 512u - W(2) : 0) - hdr;
  if (hdr + img > (uint32_t)size) img = (uint32_t)size - hdr;
  uint16_t load = PSP_SEG + 0x10;
  if (lin(load, 0) + img > lin(TOP_SEG, 0)) { logmsg("program too big"); free(d); return 0; }
  memcpy(&mem[lin(load, 0)], d + hdr, img);
  uint16_t nrel = W(6), reloff = W(0x18);
  for (int i = 0; i < nrel; i++) {
    uint16_t off = W(reloff + i * 4), seg = W(reloff + i * 4 + 2);
    uint32_t a = lin((uint16_t)(load + seg), off);
    uint16_t v = (uint16_t)(mem[a] | (mem[a + 1] << 8));
    v += load;
    mem[a] = (uint8_t)v; mem[a + 1] = (uint8_t)(v >> 8);
  }
  // environment block, then the program segment prefix
  uint32_t e = lin(ENV_SEG, 0);
  static const char env[] = "PATH=C:\\\0COMSPEC=C:\\COMMAND.COM\0\0\1\0C:\\CORP\\CORP.EXE\0";
  memcpy(&mem[e], env, sizeof env);
  mcb_set(FIRST_MCB, 'M', PSP_SEG, 0x0F);
  mcb_set(PSP_SEG - 1, 'Z', PSP_SEG, (uint16_t)(TOP_SEG - PSP_SEG));
  uint32_t p = lin(PSP_SEG, 0);
  memset(&mem[p], 0, 256);
  mem[p] = 0xCD; mem[p + 1] = 0x20;
  mem[p + 2] = (uint8_t)TOP_SEG; mem[p + 3] = (uint8_t)(TOP_SEG >> 8);
  mem[p + 0x2C] = (uint8_t)ENV_SEG; mem[p + 0x2D] = (uint8_t)(ENV_SEG >> 8);
  mem[p + 0x80] = 0; mem[p + 0x81] = 0x0D;
  cpu.s[DS] = cpu.s[ES] = PSP_SEG;
  cpu.s[SS] = (uint16_t)(load + W(0x0E)); cpu.r[SP] = W(0x10);
  cpu.s[CS] = (uint16_t)(load + W(0x16)); cpu.ip = W(0x14);
  cpu.r[AX] = 0; cpu.r[BX] = 0; cpu.r[CX] = 0xFF; cpu.r[DX] = PSP_SEG; cpu.r[SI] = cpu.ip; cpu.r[DI] = cpu.r[SP]; cpu.r[BP] = 0x91C;
  logmsg("loaded %s: %u bytes at %04X:0000, entry %04X:%04X, stack %04X:%04X", exe_name, img, load, cpu.s[CS], cpu.ip, cpu.s[SS], cpu.r[SP]);
  free(d);
#undef W
  return 1;
}

static int new_handle(void) { for (int i = 5; i < 32; i++) if (!files[i]) return i; return -1; }

static void fill_dta(void) {
  uint32_t a = lin(dta_seg, dta_off);
  struct tm *t = localtime(&find_data.time_write);
  uint16_t tm = t ? (uint16_t)((t->tm_hour << 11) | (t->tm_min << 5) | (t->tm_sec / 2)) : 0;
  uint16_t dt = t ? (uint16_t)(((t->tm_year - 80) << 9) | ((t->tm_mon + 1) << 5) | t->tm_mday) : 0x21;
  wb(a + 0x15, (find_data.attrib & _A_SUBDIR) ? 0x10 : 0x20);
  ww(a + 0x16, tm); ww(a + 0x18, dt);
  ww(a + 0x1A, (uint16_t)find_data.size); ww(a + 0x1C, (uint16_t)(find_data.size >> 16));
  int i = 0;
  for (; i < 12 && find_data.name[i]; i++) { char c = find_data.name[i]; if (c >= 'a' && c <= 'z') c -= 32; wb(a + 0x1E + i, (uint8_t)c); }
  wb(a + 0x1E + i, 0);
}

void dos_int21(void) {
  char path[600], dname[128];
  switch (AH) {
    case 0x02: case 0x06:
      if (AH == 0x06 && DL == 0xFF) { AL = 0; set_stack_flag(F_Z, 1); break; }
      logmsg("DOS text: %c", DL); break;
    case 0x09: {
      char buf[256]; int i = 0;
      for (; i < 255; i++) { char c = (char)rb(lin(cpu.s[DS], (uint16_t)(cpu.r[DX] + i))); if (c == '$') break; buf[i] = (c == '\r' || c == '\n') ? ' ' : c; }
      buf[i] = 0;
      logmsg("DOS text: %s", buf);
      break;
    }
    case 0x0B: AL = 0; break;
    case 0x0C: AL = 0; break;
    case 0x0E: AL = 3; break;
    case 0x19: AL = 2; break;
    case 0x1A: dta_seg = cpu.s[DS]; dta_off = cpu.r[DX]; break;
    case 0x25: {
      uint32_t a = AL * 4u;
      mem[a] = (uint8_t)cpu.r[DX]; mem[a + 1] = (uint8_t)(cpu.r[DX] >> 8);
      mem[a + 2] = (uint8_t)cpu.s[DS]; mem[a + 3] = (uint8_t)(cpu.s[DS] >> 8);
      logmsg("DOS: interrupt %02Xh now handled by the game at %04X:%04X", AL, cpu.s[DS], cpu.r[DX]);
      break;
    }
    case 0x2A: cpu.r[CX] = 1991; DH = 6; DL = 1; AL = 6; break;      // a fixed date, so runs repeat exactly
    case 0x2C: {
      uint32_t t = (uint32_t)(machine_ms() / 10.0);
      CH = (uint8_t)(12 + t / 360000 % 12); CL = (uint8_t)(t / 6000 % 60); DH = (uint8_t)(t / 100 % 60); DL = (uint8_t)(t % 100);
      break;
    }
    case 0x2F: cpu.s[ES] = dta_seg; cpu.r[BX] = dta_off; break;
    case 0x30: AL = 5; AH = 0; cpu.r[BX] = 0; cpu.r[CX] = 0; break;
    case 0x33: DL = 0; break;
    case 0x35: {
      uint32_t a = AL * 4u;
      cpu.r[BX] = (uint16_t)(mem[a] | (mem[a + 1] << 8));
      cpu.s[ES] = (uint16_t)(mem[a + 2] | (mem[a + 3] << 8));
      break;
    }
    case 0x3C: case 0x5B: {
      host_path(cpu.s[DS], cpu.r[DX], path, sizeof path, dname, sizeof dname);
      int h = new_handle();
      FILE *f = h < 0 ? NULL : fopen(path, "w+b");
      logmsg("DOS: create %s -> %s", dname, f ? "ok" : "failed");
      if (!f) { ret_err(5); break; }
      files[h] = f; snprintf(file_names[h], sizeof file_names[h], "%s", dname);
      cpu.r[AX] = (uint16_t)h; ret_ok();
      break;
    }
    case 0x3D: {
      host_path(cpu.s[DS], cpu.r[DX], path, sizeof path, dname, sizeof dname);
      int h = new_handle();
      FILE *f = h < 0 ? NULL : fopen(path, (AL & 3) == 0 ? "rb" : "r+b");
      logmsg("DOS: open %s (mode %d) -> %s", dname, AL & 3, f ? "ok" : "not found");
      if (!f) { ret_err(2); break; }
      files[h] = f; snprintf(file_names[h], sizeof file_names[h], "%s", dname);
      cpu.r[AX] = (uint16_t)h; ret_ok();
      break;
    }
    case 0x3E: {
      int h = cpu.r[BX];
      if (h < 5) { ret_ok(); break; }
      if (h >= 32 || !files[h]) { ret_err(6); break; }
      fclose(files[h]); files[h] = NULL; ret_ok();
      break;
    }
    case 0x3F: {
      int h = cpu.r[BX];
      if (h < 5) { cpu.r[AX] = 0; ret_ok(); break; }
      if (h >= 32 || !files[h]) { ret_err(6); break; }
      static uint8_t buf[0x10000];
      size_t n = fread(buf, 1, cpu.r[CX], files[h]);
      for (size_t i = 0; i < n; i++) wb(lin(cpu.s[DS], (uint16_t)(cpu.r[DX] + i)), buf[i]);
      logmsg("DOS: read %s, %u bytes asked, %u read, to %04X:%04X", file_names[h], cpu.r[CX], (unsigned)n, cpu.s[DS], cpu.r[DX]);
      cpu.r[AX] = (uint16_t)n; ret_ok();
      break;
    }
    case 0x40: {
      int h = cpu.r[BX];
      if (h < 5) {
        char buf[256]; int n = cpu.r[CX] < 255 ? cpu.r[CX] : 255;
        for (int i = 0; i < n; i++) { char c = (char)rb(lin(cpu.s[DS], (uint16_t)(cpu.r[DX] + i))); buf[i] = (c == '\r' || c == '\n') ? ' ' : c; }
        buf[n] = 0;
        logmsg("DOS text: %s", buf);
        cpu.r[AX] = cpu.r[CX]; ret_ok(); break;
      }
      if (h >= 32 || !files[h]) { ret_err(6); break; }
      static uint8_t buf[0x10000];
      for (unsigned i = 0; i < cpu.r[CX]; i++) buf[i] = rb(lin(cpu.s[DS], (uint16_t)(cpu.r[DX] + i)));
      size_t n = 0;
      if (cpu.r[CX] == 0) { fflush(files[h]); _chsize(_fileno(files[h]), ftell(files[h])); }
      else { fseek(files[h], 0, SEEK_CUR); n = fwrite(buf, 1, cpu.r[CX], files[h]); fflush(files[h]); }
      logmsg("DOS: write %s, %u bytes", file_names[h], (unsigned)n);
      cpu.r[AX] = (uint16_t)n; ret_ok();
      break;
    }
    case 0x41: {
      host_path(cpu.s[DS], cpu.r[DX], path, sizeof path, dname, sizeof dname);
      logmsg("DOS: delete %s", dname);
      if (remove(path)) ret_err(2); else ret_ok();
      break;
    }
    case 0x42: {
      int h = cpu.r[BX];
      if (h >= 32 || h < 5 || !files[h]) { ret_err(6); break; }
      long off = (long)(((uint32_t)cpu.r[CX] << 16) | cpu.r[DX]);
      fseek(files[h], off, AL == 0 ? SEEK_SET : AL == 1 ? SEEK_CUR : SEEK_END);
      long pos = ftell(files[h]);
      cpu.r[AX] = (uint16_t)pos; cpu.r[DX] = (uint16_t)((uint32_t)pos >> 16); ret_ok();
      break;
    }
    case 0x43: {
      struct stat st;
      host_path(cpu.s[DS], cpu.r[DX], path, sizeof path, dname, sizeof dname);
      if (stat(path, &st)) ret_err(2); else { if (AL == 0) cpu.r[CX] = 0x20; ret_ok(); }
      break;
    }
    case 0x44:
      if (AL == 0) { cpu.r[DX] = cpu.r[BX] < 5 ? 0x80D3 : 0x0002; ret_ok(); }
      else { log_once("ioctl", "DOS: device control AL=%02X not handled", AL); ret_err(1); }
      break;
    case 0x47: wb(lin(cpu.s[DS], cpu.r[SI]), 0); ret_ok(); break;
    case 0x48: {
      uint16_t seg, largest;
      if (mcb_alloc(cpu.r[BX], &seg, &largest)) { logmsg("DOS: memory, %u paragraphs given at %04X", cpu.r[BX], seg); cpu.r[AX] = seg; ret_ok(); }
      else { logmsg("DOS: memory, %u paragraphs asked, refused (largest free %u)", cpu.r[BX], largest); cpu.r[BX] = largest; ret_err(8); }
      break;
    }
    case 0x49: {
      uint16_t s = (uint16_t)(cpu.s[ES] - 1);
      mcb_set(s, mcb_type(s), 0, mcb_size(s));
      ret_ok();
      break;
    }
    case 0x4A: {
      uint16_t max;
      if (mcb_resize(cpu.s[ES], cpu.r[BX], &max)) { logmsg("DOS: memory block %04X resized to %u paragraphs", cpu.s[ES], cpu.r[BX]); ret_ok(); }
      else { logmsg("DOS: memory block %04X can't grow to %u (largest %u)", cpu.s[ES], cpu.r[BX], max); cpu.r[BX] = max; ret_err(8); }
      break;
    }
    case 0x4C:
      cpu.running = 0; cpu.exit_code = AL;
      logmsg("program ended, exit code %d", AL);
      break;
    case 0x4D: cpu.r[AX] = 0; break;
    case 0x4E: {
      host_path(cpu.s[DS], cpu.r[DX], path, sizeof path, dname, sizeof dname);
      if (find_handle != -1) _findclose(find_handle);
      find_handle = _findfirst(path, &find_data);
      logmsg("DOS: find %s -> %s", dname, find_handle == -1 ? "none" : find_data.name);
      if (find_handle == -1) { ret_err(18); break; }
      fill_dta(); ret_ok();
      break;
    }
    case 0x4F:
      if (find_handle == -1 || _findnext(find_handle, &find_data)) { ret_err(18); break; }
      fill_dta(); ret_ok();
      break;
    case 0x51: case 0x62: cpu.r[BX] = PSP_SEG; break;
    case 0x59: cpu.r[AX] = 2; BH = 8; BL = 3; CH = 1; break;
    default:
      { char k[24]; snprintf(k, sizeof k, "dos%02X", AH); log_once(k, "DOS: service AH=%02X not handled (AX=%04X BX=%04X CX=%04X DX=%04X)", AH, cpu.r[AX], cpu.r[BX], cpu.r[CX], cpu.r[DX]); }
      ret_err(1);
      break;
  }
}
