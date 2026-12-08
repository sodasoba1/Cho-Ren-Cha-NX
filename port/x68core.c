#define _GNU_SOURCE
/* x68core.c: runs the original X68000 binary SZ2.X on Musashi with Human68k/IOCS/hardware emulated by the host. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <dirent.h>
#include <sys/stat.h>
#include "m68k.h"
#include "x68core.h"

#define RAM_SIZE (16*1024*1024)
#define MAINRAM  (12*1024*1024)
#define STUB_RTE 0x400u
#define FRAME_CYCLES 180000

static uint8_t ram[RAM_SIZE];
static uint64_t cyc_base, slice_start, total_frames;
static int opm_addr, opm_flags, pend_vb, pend_ras, pend_opm;
static uint8_t opm_reg[256];
static double ta_next, tb_next;
static uint32_t tog;
static int stop, prog_done, exit_code;
static uint32_t keep_size, cur_mcb, heap_ptr, heap_end, dosvec[512];
static char gamedir[512] = ".";
static FILE *fh[64];
static char fhname[64][300];                 /* name the game opened each handle with (for the MCDRV music hook) */
/* Music hook: MCDRV is called through trap #4 (d0 = 1 set data a0/d1, 2 play, 5 stop, $14 fade out). The game loads each song (.MDC)
 * with _READ, so the buffer address tells which file a play command refers to. */
static struct { uint32_t addr, len; char name[96]; } mdc[32]; static int nmdc;
static x68_bgm_cb_t bgm_cb; static void *bgm_cb_user;
void x68_set_bgm_callback(x68_bgm_cb_t cb, void *user) { bgm_cb = cb; bgm_cb_user = user; }
static unsigned pad_bits;
static x68_frame_t frame;

static uint32_t be(const uint8_t *p, int n) { uint32_t v = 0; while (n--) v = v << 8 | *p++; return v; }
static void put32(uint32_t a, uint32_t v) { ram[a] = v >> 24; ram[a+1] = v >> 16; ram[a+2] = v >> 8; ram[a+3] = v; }

/* ---------- YM2151 timing ---------- */
/* OPM clock (4 MHz) as a function of the CPU cycle count. Normally 0.4 OPM clocks per 10 MHz CPU cycle, so one 180000-cycle frame is
 * 18 ms of sound (55.56 Hz). x68_set_frame_hz() changes the ratio so that one frame is 1/hz s of sound while the CPU still gets
 * 180000 cycles per frame: at 60 Hz the game logic runs 60 frames a second and the music (OPM timers, samples) keeps its tempo and
 * pitch. The mapping is piecewise linear (base + slope), re-anchored at the change, so the OPM clock never jumps. */
static double g_ok = 0.4, g_ob; static uint64_t g_cr;
static double c2o(uint64_t c) { return g_ob + (double)(c - g_cr) * g_ok; }
static double o2c(double o) { return (double)g_cr + (o - g_ob) / g_ok; }
void x68_set_frame_hz(double hz) {
  double k = 4000000.0 / (hz * FRAME_CYCLES); if (k == g_ok) return;
  g_ob = c2o(cyc_base); g_cr = cyc_base; g_ok = k;   /* called between frames */
}
static double opm_now(void) { return c2o(slice_start + (uint64_t)m68k_cycles_run()); }
static double ta_period(void) { return 64.0 * (1024 - ((opm_reg[0x10] << 2) | (opm_reg[0x11] & 3))); }
static double tb_period(void) { return 1024.0 * (256 - opm_reg[0x12]); }
static void opm_wr(int reg, int v) {
  double now = opm_now();
  if (reg == 0x14) {
    if (v & 0x10) opm_flags &= ~1;
    if (v & 0x20) opm_flags &= ~2;
    if ((v & 1) && !(opm_reg[0x14] & 1)) ta_next = now + ta_period();
    if ((v & 2) && !(opm_reg[0x14] & 2)) tb_next = now + tb_period();
  }
  opm_reg[reg] = v; aud_opm_write(now, reg, v);
}

/* ---------- memory ---------- */
/* CRTC vertical timing: R4 total-1, R6 display start, R7 display end (raster numbers). The emulated frame starts at R7, where the
 * V-DISP signal falls and the MFP raises the vblank interrupt, as on the real machine. */
static void vtiming(unsigned *r4, unsigned *r6, unsigned *r7) {
  *r4 = ((ram[0xE80008] << 8) | ram[0xE80009]) & 0x3FF; *r6 = ((ram[0xE8000C] << 8) | ram[0xE8000D]) & 0x3FF; *r7 = ((ram[0xE8000E] << 8) | ram[0xE8000F]) & 0x3FF;
  if (!*r4 || *r7 <= *r6 || *r7 > *r4) { *r4 = 567; *r6 = 40; *r7 = 552; }   /* CRTC not programmed yet: 31 kHz 256-line defaults */
}
static unsigned rd_io(uint32_t a, int n) {
  if (n == 1 && (a == 0xE90003 || a == 0xE90001)) return opm_flags & 3;
  if (a <= RAM_SIZE - n) {
    unsigned v = 0; for (int i = 0; i < n; i++) v = v << 8 | ram[a + i];
    if (a <= 0xE88001 && a + n > 0xE88001) {   /* MFP GPIP: bit 4 V-DISP from the beam position (1 = vertical display period, CRTC R6..R7); bit 7 H-SYNC still toggles per read */
      tog++; unsigned sh = 8 * (a + n - 1 - 0xE88001);
      unsigned r4, r6, r7; vtiming(&r4, &r6, &r7);
      uint64_t pos = slice_start + (uint64_t)m68k_cycles_run() - cyc_base; unsigned line = (r7 + (unsigned)(pos * (r4 + 1) / FRAME_CYCLES)) % (r4 + 1);   /* raster number: the frame starts at the V-DISP falling edge (R7) */
      unsigned bits = ((line >= r6 && line < r7) ? 0x10u : 0) | ((tog & 1) ? 0x80u : 0);
      v = (v & ~(0x90u << sh)) | (bits << sh); }
    return v;
  }
  return 0;
}
static void wr_io(uint32_t a, unsigned v, int n) {
  if (n == 1 && a == 0xE90001) { opm_addr = v & 255; return; }
  if (n == 1 && a == 0xE90003) { opm_wr(opm_addr, v & 255); return; }
  if (n == 2 && a == 0xE90000) { opm_addr = v & 255; return; }
  if (n == 2 && a == 0xE90002) { opm_wr(opm_addr, v & 255); return; }
  if (a >= 0xE00000 && a < 0xE80000 && a + n <= 0xE80000) { /* text VRAM: R21 simultaneous plane access + R23 write mask */
    unsigned r21 = (ram[0xE8002A] << 8) | ram[0xE8002B], r23 = (ram[0xE8002E] << 8) | ram[0xE8002F];
    for (int i = 0; i < n; i++) {
      uint8_t bt = (v >> (8 * (n - 1 - i))) & 0xFF; uint32_t ad = a + i; unsigned mk = (r21 & 0x200) ? ((ad & 1) ? (r23 & 0xFF) : (r23 >> 8)) : 0;
      if ((r21 & 0x100) && ad < 0xE20000) { for (int p = 0; p < 4; p++) if (r21 & (0x10 << p)) {   /* R21 bits 7:4 = planes written (1 = selected): the game clears all four planes with R21 = $1F0 */ uint32_t q = ad + p * 0x20000; ram[q] = (ram[q] & mk) | (bt & ~mk); } }
      else ram[ad] = (ram[ad] & mk) | (bt & ~mk);
    }
    return;
  }
  if (a <= RAM_SIZE - n) { for (int i = n - 1; i >= 0; i--) { ram[a + i] = v; v >>= 8; } }
  if ((a < 0xE80014 && a + n > 0xE80012) || (a < 0xE8800A && a + n > 0xE88007) || (a < 0xE88016 && a + n > 0xE88013)) m68k_end_timeslice();   /* CRTC R9 / MFP IER-IMR changed: re-plan the raster IRQ */
  if (a <= 0xE80481 && a + n > 0xE80481) {
    unsigned op = ram[0xE80481], r21 = (ram[0xE8002A] << 8) | ram[0xE8002B], r22 = (ram[0xE8002C] << 8) | ram[0xE8002D];
    if (op & 0x08) { for (int p = 0; p < 4; p++) if (!(r21 & (1u << p))) memmove(ram + 0xE00000 + p * 0x20000 + (r22 & 0xFF) * 512, ram + 0xE00000 + p * 0x20000 + (r22 >> 8) * 512, 512); ram[0xE80481] &= ~0x08; }
    if (op & 0x02) { for (int p = 0; p < 4; p++) if (!(r21 & (1u << p))) for (uint32_t q = 0xC00000; q < 0xD00000; q += 2) { unsigned w = (ram[q] << 8) | ram[q+1]; w &= ~(0xFu << (4 * p)); ram[q] = w >> 8; ram[q+1] = w; } ram[0xE80481] &= ~0x02; }
  }
}
unsigned m68k_read_memory_8(unsigned a)  { a &= 0xFFFFFF; if (a < 0xC00000) return ram[a]; return rd_io(a, 1); }
unsigned m68k_read_memory_16(unsigned a) { a &= 0xFFFFFF; if (a < 0xBFFFFE) return (ram[a] << 8) | ram[a+1]; return rd_io(a, 2); }
unsigned m68k_read_memory_32(unsigned a) { a &= 0xFFFFFF; if (a < 0xBFFFFC) return ((unsigned)ram[a] << 24) | (ram[a+1] << 16) | (ram[a+2] << 8) | ram[a+3]; return rd_io(a, 4); }
unsigned m68k_read_disassembler_16(unsigned a) { return m68k_read_memory_16(a); }
unsigned m68k_read_disassembler_32(unsigned a) { return m68k_read_memory_32(a); }
void m68k_write_memory_8(unsigned a, unsigned v)  { a &= 0xFFFFFF; if (a < 0xC00000) { ram[a] = v; return; } wr_io(a, v, 1); }
void m68k_write_memory_16(unsigned a, unsigned v) { a &= 0xFFFFFF; if (a < 0xBFFFFE) { ram[a] = v >> 8; ram[a+1] = v; return; } wr_io(a, v, 2); }
void m68k_write_memory_32(unsigned a, unsigned v) { a &= 0xFFFFFF; if (a < 0xBFFFFC) { ram[a] = v >> 24; ram[a+1] = v >> 16; ram[a+2] = v >> 8; ram[a+3] = v; return; } wr_io(a, v, 4); }

/* ---------- Human68k file access ---------- */
static int resolve(const char *in, char *out, size_t n) {   /* case-insensitive A:\DIR\FILE -> host path */
  char tmp[300]; size_t k = 0; if (in[0] && in[1] == ':') in += 2;
  for (; *in && k < sizeof tmp - 1; in++) tmp[k++] = (*in == '\\') ? '/' : *in; tmp[k] = 0;
  snprintf(out, n, "%s", gamedir);
  char *save, *tok = strtok_r(tmp, "/", &save);
  while (tok) {
    if (strcmp(tok, ".")) {
      DIR *d = opendir(out); int hit = 0; struct dirent *e;
      if (d) { while ((e = readdir(d))) { if (!strcasecmp(e->d_name, tok)) { size_t l = strlen(out); snprintf(out + l, n - l, "/%s", e->d_name); hit = 1; break; } } closedir(d); }
      if (!hit) { size_t l = strlen(out); snprintf(out + l, n - l, "/%s", tok); return 0; }
    }
    tok = strtok_r(NULL, "/", &save);
  }
  return 1;
}
/* host path for a file that may not exist yet: the folder part is matched case-insensitively, the file name is kept as given */
static int resolve_new(const char *in, char *out, size_t n) {
  char dir[300]; snprintf(dir, sizeof dir, "%s", in); char *sl = strrchr(dir, '\\'), *sl2 = strrchr(dir, '/'); if (sl2 > sl) sl = sl2;
  if (resolve(in, out, n)) return 1;
  if (!sl) { snprintf(out, n, "%s/%s", gamedir, dir[0] && dir[1] == ':' ? dir + 2 : dir); return 1; }
  *sl = 0; char hp[600]; if (!resolve(dir, hp, sizeof hp)) return 0;
  snprintf(out, n, "%s/%s", hp, sl + 1); return 1;
}
/* [a, a+n) lies inside emulated RAM (no 32-bit wrap-around) */
static int in_ram(uint32_t a, uint32_t n) { return n <= RAM_SIZE && a <= RAM_SIZE - n; }
static const char *cstr(uint32_t a) { static char b[300]; int i = 0; for (; i < 299 && a < RAM_SIZE && ram[a]; i++, a++) b[i] = ram[a]; b[i] = 0; return b; }

/* ---------- OS emulation (called for every instruction) ---------- */
static uint8_t fl_done;
static void fline(unsigned pc, unsigned op);
static void slowpc(unsigned pc);

static void mcdrv_call(void);
void instr_hook(unsigned pc) {
  if (pc >= MAINRAM || pc < 0x600) { slowpc(pc); return; }
  if (ram[pc] == 0x4E && ram[pc+1] == 0x44) mcdrv_call();
  if ((ram[pc] & 0xF0) == 0xF0) fline(pc, (ram[pc] << 8) | ram[pc+1]);
}

static int resolve(const char *in, char *out, size_t n);
static void mcdrv_call(void) {
  if (!bgm_cb) return;
  uint32_t d0 = m68k_get_reg(NULL, M68K_REG_D0), a0 = m68k_get_reg(NULL, M68K_REG_A0) & 0xFFFFFF, d1 = m68k_get_reg(NULL, M68K_REG_D1);
  if (d0 == 2) {
    for (int i = 0; i < nmdc; i++) if (a0 >= mdc[i].addr && a0 < mdc[i].addr + mdc[i].len) {
      char nm[100], hp[600]; snprintf(nm, sizeof nm, "%s", mdc[i].name); size_t l = strlen(nm);
      if (l > 4 && !strcasecmp(nm + l - 4, ".MDC")) { nm[l - 1] = (nm[l - 1] == 'c') ? 'x' : 'X'; }   /* SZ2_S1.MDC -> SZ2_S1.MDX (same folder on the disk) */
      bgm_cb(X68_BGM_PLAY, resolve(nm, hp, sizeof hp) ? hp : NULL, mdc[i].name, bgm_cb_user); return; }
    bgm_cb(X68_BGM_PLAY, NULL, NULL, bgm_cb_user);
  }
  else if (d0 == 5) bgm_cb(X68_BGM_STOP, NULL, NULL, bgm_cb_user);
  else if (d0 == 0x14) bgm_cb(X68_BGM_FADE + (int)(d1 & 0xFF), NULL, NULL, bgm_cb_user);
}

static unsigned joyget(void) {                         /* active low, 1 = released */
  unsigned b = pad_bits, r = 0xFF;
  if (b & X68_UP) r &= ~0x01; if (b & X68_DOWN) r &= ~0x02; if (b & X68_LEFT) r &= ~0x04; if (b & X68_RIGHT) r &= ~0x08;
  if (b & X68_A) r &= ~0x20; if (b & X68_B) r &= ~0x40;
  if (b & X68_START) r &= ~0x0C;                       /* left+right */
  if (b & X68_SELECT) r &= ~0x03;                      /* up+down */
  return r;
}

static void slowpc(unsigned pc) {
  if ((pc & 0xFFFFFF00) == 0x24FF0400) pc &= 0xFFFF;   /* unused-trap default vector */
  if (pc < 2 || pc >= MAINRAM) { stop = 1; m68k_end_timeslice(); return; }
  if (pc >= 0x500 && pc < 0x600) { stop = 1; m68k_end_timeslice(); return; }   /* CPU exception: unrecoverable here */
  if (pc >= STUB_RTE && pc < STUB_RTE + 0x80 && !(pc & 1)) {
    int t = (pc - STUB_RTE) / 4;
    if (t == 15) {
      uint32_t f = m68k_get_reg(NULL, M68K_REG_D0) & 0xFF, d0 = 0;
      switch (f) {
        case 0x04: d0 = 0; break;                                   /* BITSNS: no keyboard */
        case 0x10: { int32_t md = (int32_t)m68k_get_reg(NULL, M68K_REG_D1); d0 = 16; if (md >= 0) { memset(ram + 0xE00000, 0, 0x80000); memset(ram + 0xC00000, 0, 0x200000);
                     unsigned mo = md & 0xFF, col = (mo >= 8 && mo <= 11) ? 1 : (mo >= 12 && mo <= 15) ? 3 : 0;   /* modes 8-11: 256 colours, 12-15: 65536 */
                     ram[0xE82400] = 0; ram[0xE82401] = col; ram[0xE80028] = (ram[0xE80028] & ~7) | col; } break; } /* CRTMOD (graphics colour mode only; the game programs the CRTC timing itself) */
        case 0x3B: d0 = (m68k_get_reg(NULL, M68K_REG_D1) & 0xFF) == 0 ? joyget() : 0xFF; break;   /* JOYGET */
        case 0x60: { uint32_t a1 = m68k_get_reg(NULL, M68K_REG_A1), d1 = m68k_get_reg(NULL, M68K_REG_D1), d2 = m68k_get_reg(NULL, M68K_REG_D2) & 0xFFFFFF;
                     if (a1 + d2 <= RAM_SIZE) aud_adpcm_start(ram + a1, d2, (d1 >> 8) & 7, d1 & 3); d0 = 0; break; }   /* ADPCMOUT */
        case 0x66: d0 = aud_adpcm_busy(); break;                    /* ADPCMSNS */
        case 0x90: ram[0xE82601] |= 0x0F; d0 = 0; break;                /* G_CLR_ON: graphic pages on (VC R2 GS3-0); the clear/palette part is not done */
        case 0xC1: ram[0xE82601] |= 0x40; d0 = 0; break;                /* SP_ON: VC R2 SON */
        case 0xC2: ram[0xE82601] &= ~0x40; d0 = 0; break;              /* SP_OFF */
        case 0xCA: { int32_t bg = (int32_t)m68k_get_reg(NULL, M68K_REG_D1), sel = (int32_t)m68k_get_reg(NULL, M68K_REG_D2), on = (int32_t)m68k_get_reg(NULL, M68K_REG_D3);   /* BGCTRLST: EB0808 BG0 ON bit0 / TXSEL bits2:1, BG1 ON bit3 / TXSEL bits5:4 */
                     if (bg == 0 || bg == 1) { unsigned o = bg ? 3 : 0, s = bg ? 4 : 1, v = ram[0xEB0809];
                       if (on >= 0) v = (v & ~(1u << o)) | ((on ? 1u : 0u) << o);
                       if (sel == 0 || sel == 1) v = (v & ~(3u << s)) | ((unsigned)sel << s);
                       ram[0xEB0809] = v; } d0 = 0; break; }
        case 0xCE: { uint32_t ar = m68k_get_reg(NULL, M68K_REG_D1), x = m68k_get_reg(NULL, M68K_REG_D2), y = m68k_get_reg(NULL, M68K_REG_D3);   /* BGTEXTGT: word of BG data area ar (0/1) at column x, row y (64x64) */
                     if (ar < 2 && x < 64 && y < 64) { uint32_t a = 0xEBC000 + ar * 0x2000 + (y * 64 + x) * 2; d0 = (ram[a] << 8) | ram[a + 1]; } else d0 = (uint32_t)-1; break; }
        case 0xB2: { unsigned pg = m68k_get_reg(NULL, M68K_REG_D1) & 0x0F, gm = ram[0xE82401] & 3, gs;   /* VPAGE: graphic pages shown (VC R2 GS3-0) */
                     gs = gm == 0 ? pg : gm == 1 ? ((pg & 1) ? 0x3 : 0) | ((pg & 2) ? 0xC : 0) : ((pg & 1) ? 0xF : 0);
                     ram[0xE82601] = (ram[0xE82601] & 0xF0) | gs; d0 = 0; break; }
        case 0xB3: { unsigned pg = m68k_get_reg(NULL, M68K_REG_D1) & 0x0F, gm = ram[0xE82401] & 3, x = m68k_get_reg(NULL, M68K_REG_D2) & 0x3FF, y = m68k_get_reg(NULL, M68K_REG_D3) & 0x3FF;   /* HOME: graphic scroll of the pages given as bits */
                     for (int p = 0; p < 4; p++) { int on = gm == 0 ? (pg >> p) & 1 : gm == 1 ? (pg >> (p >> 1)) & 1 : pg & 1;
                       if (on) { uint32_t r = 0xE80018 + p * 4; ram[r] = x >> 8; ram[r + 1] = x; ram[r + 2] = y >> 8; ram[r + 3] = y; } }
                     d0 = 0; break; }
        case 0x92: { int32_t v = (int32_t)m68k_get_reg(NULL, M68K_REG_D1); d0 = (ram[0xE82500] << 8) | ram[0xE82501]; if (v >= 0) { ram[0xE82500] = v >> 8; ram[0xE82501] = v; } break; }   /* VC_R1 */
        case 0x14: { uint32_t i = m68k_get_reg(NULL, M68K_REG_D1) & 0xFFFF, c = m68k_get_reg(NULL, M68K_REG_D2) & 0xFFFF; if (i < 16) { ram[0xE82200 + 2*i] = c >> 8; ram[0xE82201 + 2*i] = c; } d0 = 0; break; }  /* TPALET2 */
        case 0x7F: d0 = (uint32_t)((cyc_base + (uint64_t)m68k_cycles_run()) / 100000); m68k_set_reg(M68K_REG_D1, 0); break;   /* ONTIME, 1/100 s */
        default: d0 = 0;
      }
      m68k_set_reg(M68K_REG_D0, d0);
    } else m68k_set_reg(M68K_REG_D0, 0);
  }
}

static void fline(unsigned pc, unsigned op) {
  uint32_t sp = m68k_get_reg(NULL, M68K_REG_SP);
  if ((op & 0xFF00) == 0xFE00) {                                    /* FLOAT package: only the integer helpers + string->int */
    uint32_t a0 = m68k_get_reg(NULL, M68K_REG_A0), sr = m68k_get_reg(NULL, M68K_REG_SR); int base = 0;
    switch (op) { case 0xFE10: base = 10; break; case 0xFE12: base = 16; break; case 0xFE14: base = 8; break; case 0xFE16: base = 2; break; }
    if (base) { uint32_t v = 0; int nd = 0; for (;;) { int c = ram[a0 & 0xFFFFFF]; int dg = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : 99; if (dg >= base) break; v = v * base + dg; a0++; nd++; }
      m68k_set_reg(M68K_REG_D0, v); m68k_set_reg(M68K_REG_A0, a0); m68k_set_reg(M68K_REG_SR, nd ? (sr & ~1u) : (sr | 1u)); }
    else if ((op & 0xFF) <= 0x05) {
      uint32_t d0 = m68k_get_reg(NULL, M68K_REG_D0), d1 = m68k_get_reg(NULL, M68K_REG_D1), r = 0; int err = 0, k = op & 0xFF;
      if (k == 0) { int64_t m = (int64_t)(int32_t)d0 * (int32_t)d1; r = (uint32_t)m; err = (m != (int32_t)r); }
      else if (k == 3) { uint64_t m = (uint64_t)d0 * d1; r = (uint32_t)m; err = (m >> 32) != 0; }
      else if (k == 1 || k == 2) { if (!(int32_t)d1) err = 1; else r = (k == 1) ? (uint32_t)((int32_t)d0 / (int32_t)d1) : (uint32_t)((int32_t)d0 % (int32_t)d1); }
      else { if (!d1) err = 1; else r = (k == 4) ? d0 / d1 : d0 % d1; }
      m68k_set_reg(M68K_REG_D0, r); m68k_set_reg(M68K_REG_SR, err ? (sr | 1u) : (sr & ~1u));
    }
    m68k_set_reg(M68K_REG_PC, pc + 2); return;
  }
  uint32_t d0 = 0;
  switch (op) {
    case 0xFF20: d0 = (be(ram + sp, 4) == 0) ? 0x40000 : 0; break;                                   /* _SUPER */
    case 0xFF25: { uint32_t vec = be(ram + sp, 2), ad = be(ram + sp + 2, 4); uint32_t *slot = &dosvec[vec & 0x1ff]; d0 = (vec < 0x100) ? be(ram + vec * 4, 4) : *slot;
                   if (ad != 0xFFFFFFFF) { if (vec < 0x100) put32(vec * 4, ad); else *slot = ad; } break; }       /* _INTVCS */
    case 0xFF23: d0 = 0; break;                                                                         /* _CONCTRL */
    case 0xFF36: { uint32_t buf = be(ram + sp + 2, 4); if (buf && in_ram(buf, 8)) { ram[buf] = 0x03; ram[buf+1] = 0xE8; ram[buf+2] = 0x07; ram[buf+3] = 0xD0; ram[buf+4] = 0; ram[buf+5] = 1; ram[buf+6] = 0x04; ram[buf+7] = 0; } d0 = 0x3E8 * 1024; break; }  /* _DSKFRE */
    case 0xFF44: d0 = (be(ram + sp, 2) == 0) ? ((be(ram + sp + 2, 2) <= 2) ? 0x80C3 : 0x0001) : 0; break;    /* _IOCTRL */
    case 0xFF48: { uint32_t n = be(ram + sp, 4); if (n == 0x7FFFFFFF || n == 0xFFFFFFFF) d0 = heap_end - heap_ptr; else { n = (n + 15) & ~15u; if (heap_ptr + n > heap_end) d0 = 0x81000000; else { d0 = heap_ptr; heap_ptr += n; } } break; }  /* _MALLOC */
    case 0xFF3D: { char hp[600]; const char *nm = cstr(be(ram + sp, 4)); int md = be(ram + sp + 4, 2) & 3, found = resolve(nm, hp, sizeof hp), h = -1;   /* _OPEN: mode 0 read, 1 write, 2 read/write */
                   if (found) for (int i = 5; i < 64; i++) if (!fh[i]) { fh[i] = fopen(hp, md ? "r+b" : "rb"); if (fh[i]) { h = i; snprintf(fhname[i], sizeof fhname[i], "%s", nm); } break; }
                   d0 = (h >= 0) ? (uint32_t)h : (uint32_t)-2; break; }
    case 0xFF3C: { char hp[600]; const char *nm = cstr(be(ram + sp, 4)); int h = -1;                     /* _CREATE: new or truncated file, read/write */
                   if (resolve_new(nm, hp, sizeof hp)) for (int i = 5; i < 64; i++) if (!fh[i]) { fh[i] = fopen(hp, "w+b"); if (fh[i]) { h = i; snprintf(fhname[i], sizeof fhname[i], "%s", nm); } break; }
                   d0 = (h >= 0) ? (uint32_t)h : (uint32_t)-13; break; }
    case 0xFF41: { char hp[600]; const char *nm = cstr(be(ram + sp, 4)); d0 = (resolve(nm, hp, sizeof hp) && !remove(hp)) ? 0 : (uint32_t)-2; break; }   /* _DELETE */
    case 0xFF43: { char hp[600]; const char *nm = cstr(be(ram + sp, 4)); int at = (int16_t)be(ram + sp + 4, 2); struct stat st;   /* _CHMOD: read attributes only */
                   d0 = (resolve(nm, hp, sizeof hp) && !stat(hp, &st)) ? (at == -1 ? 0x20 : 0) : (uint32_t)-2; break; }
    case 0xFF3E: { uint32_t h = be(ram + sp, 2); if (h < 64 && fh[h]) { fclose(fh[h]); fh[h] = 0; fhname[h][0] = 0; } d0 = 0; break; }   /* _CLOSE */
    case 0xFF3F: { uint32_t h = be(ram + sp, 2), buf = be(ram + sp + 2, 4), len = be(ram + sp + 6, 4); d0 = (h < 64 && fh[h] && in_ram(buf, len)) ? (uint32_t)fread(ram + buf, 1, len, fh[h]) : 0;   /* _READ */
                   if (h < 64 && fh[h] && d0 && nmdc < 32) { size_t l = strlen(fhname[h]); if (l > 4 && !strcasecmp(fhname[h] + l - 4, ".MDC")) { mdc[nmdc].addr = buf; mdc[nmdc].len = d0; snprintf(mdc[nmdc].name, sizeof mdc[nmdc].name, "%s", fhname[h]); nmdc++; } }
                   break; }
    case 0xFF40: { uint32_t h = be(ram + sp, 2), buf = be(ram + sp + 2, 4), len = be(ram + sp + 6, 4);   /* _WRITE: files; console output is ignored */
                   d0 = (h >= 5 && h < 64 && fh[h]) ? (in_ram(buf, len) ? (uint32_t)fwrite(ram + buf, 1, len, fh[h]) : 0) : len; break; }
    case 0xFF42: { uint32_t h = be(ram + sp, 2); int32_t off = (int32_t)be(ram + sp + 2, 4); int m = be(ram + sp + 6, 2);
                   if (h < 64 && fh[h]) { fseek(fh[h], off, m == 0 ? SEEK_SET : m == 1 ? SEEK_CUR : SEEK_END); d0 = (uint32_t)ftell(fh[h]); } else d0 = (uint32_t)-6; break; }  /* _SEEK */
    case 0xFF09: d0 = 0; break;                                                                         /* _PRINT */
    case 0xFF00: prog_done = 1; keep_size = 0; m68k_end_timeslice(); break;                             /* _EXIT */
    case 0xFF4C: prog_done = 1; keep_size = 0; exit_code = be(ram + sp, 2); m68k_end_timeslice(); break;   /* _EXIT2 */
    case 0xFF31: prog_done = 1; keep_size = be(ram + sp, 4); exit_code = be(ram + sp + 4, 2); m68k_end_timeslice(); break; /* _KEEPPR */
    case 0xFF4E: { uint32_t fb = be(ram + sp, 4); char hp[600]; const char *nm = cstr(be(ram + sp + 4, 4)); struct stat st;
                   if (in_ram(fb, 53) && resolve(nm, hp, sizeof hp) && !stat(hp, &st)) { memset(ram + fb, 0, 53); ram[fb + 21] = 0x20; put32(fb + 26, (uint32_t)st.st_size); d0 = 0; } else d0 = (uint32_t)-2; break; }   /* _FILES */
    case 0xFF4F: d0 = (uint32_t)-18; break;                                                             /* _NFILES */
    case 0xFF37: d0 = 0; break;                                                                         /* _NAMECK */
    case 0xFF49: d0 = 0; break;                                                                         /* _MFREE */
    case 0xFF4A: { uint32_t m = be(ram + sp, 4) - 0x10, sz = be(ram + sp + 4, 4);                       /* _SETBLOCK */
                   if (sz == 0xffffff) { d0 = 0x81000000u | (0xA00000 - (m + 0x10)); break; }
                   if (m < MAINRAM && m + 0x10 + sz <= 0xA00000) { put32(m + 8, m + 0x10 + sz); if (m == cur_mcb) heap_end = m + 0x10 + sz; d0 = 0; } else d0 = 0x81000000u | (0xA00000 - (m + 0x10)); break; }
    default: d0 = 0; break;
  }
  m68k_set_reg(M68K_REG_D0, d0); m68k_set_reg(M68K_REG_PC, pc + 2);
}

/* ---------- program loader ---------- */
static uint32_t start_program(const char *path, const char *cmd, uint32_t mcb, const char *name) {
  FILE *f = fopen(path, "rb"); if (!f) return 0;
  static uint8_t xf[4 << 20]; size_t n = fread(xf, 1, sizeof xf, f); fclose(f);
  if (n < 64 || xf[0] != 'H' || xf[1] != 'U') return 0;
  uint32_t exec = be(xf + 8, 4), text = be(xf + 12, 4), data = be(xf + 16, 4), bss = be(xf + 20, 4), rel = be(xf + 24, 4);
  cur_mcb = mcb; uint32_t base = mcb + 0x100;
  memset(ram + mcb, 0, 0x100); memcpy(ram + base, xf + 64, text + data); memset(ram + base + text + data, 0, bss);
  const uint8_t *r = xf + 64 + text + data, *re = r + rel; uint32_t pos = 0;
  while (r < re) { uint32_t v = (r[0] << 8) | r[1]; r += 2; if (v == 1) { v = be(r, 4); r += 4; } pos += v; if (pos + 4 <= text + data) put32(base + pos, be(ram + base + pos, 4) + base); }
  uint32_t pend = base + text + data + bss; heap_ptr = (pend + 0xFFFF) & ~0xFFFFu; heap_end = 0xA00000;
  put32(mcb + 0x08, heap_end); put32(mcb + 0x10, 0x8100); put32(mcb + 0x20, 0x8000);
  put32(mcb + 0x30, base + text + data); put32(mcb + 0x34, base + text + data); put32(mcb + 0x38, heap_end);
  memcpy(ram + mcb + 0x80, "A:", 3); memcpy(ram + mcb + 0x82, "\\", 2); snprintf((char *)ram + mcb + 0xC4, 24, "%s", name);
  size_t cl = strlen(cmd); ram[0x8000] = cl; memcpy(ram + 0x8001, cmd, cl + 1);
  put32(0x8100, 4); ram[0x8104] = 0; ram[0x8105] = 0;
  m68k_set_reg(M68K_REG_SP, MAINRAM - 16);
  m68k_set_reg(M68K_REG_A0, mcb); m68k_set_reg(M68K_REG_A1, pend + 1); m68k_set_reg(M68K_REG_A2, 0x8000);
  m68k_set_reg(M68K_REG_A3, 0x8100); m68k_set_reg(M68K_REG_A4, base + exec); m68k_set_reg(M68K_REG_PC, base + exec);
  m68k_set_reg(M68K_REG_SR, 0x2000);
  return pend + 1;
}

/* ---------- interrupts and the frame scheduler ---------- */
/* MFP: a pending interrupt is only delivered while its IMR bit is set (raster = IMRA bit 6, V-DISP = IMRB bit 6, FM = IMRB bit 3); masked ones stay pending */
static void upd_irq(void) { int on = (pend_ras && (ram[0xE88013] & 0x40)) || (pend_vb && (ram[0xE88015] & 0x40)) || (pend_opm && (ram[0xE88015] & 8)); m68k_set_irq(on ? 6 : 0); }
static int int_ack(int level) {
  uint32_t h = 0;
  if (pend_ras && (ram[0xE88013] & 0x40)) { pend_ras = 0; h = be(ram + 0x138, 4); } else if (pend_vb && (ram[0xE88015] & 0x40)) { pend_vb = 0; h = be(ram + 0x118, 4); } else if (pend_opm && (ram[0xE88015] & 8)) { pend_opm = 0; h = be(ram + 0x10C, 4); }
  put32(0x78, h >= 0x400 ? h : STUB_RTE);
  upd_irq();
  return M68K_INT_ACK_AUTOVECTOR;
}

static void band_capture(x68_band_t *b) {
  memcpy(b->spr, ram + 0xEB0000, 1024); memcpy(b->crtc, ram + 0xE80000, 0x30);
  b->vc0 = (ram[0xE82400] << 8) | ram[0xE82401];
  b->vc1 = (ram[0xE82500] << 8) | ram[0xE82501]; b->vc2 = (ram[0xE82600] << 8) | ram[0xE82601]; b->bgctl = (ram[0xEB0808] << 8) | ram[0xEB0809];
  memcpy(b->gpal, ram + 0xE82000, 512); memcpy(b->tpal, ram + 0xE82200, 512);
}

static void run_frame_inner(void) {
  int cur = 0, rguard = 0;
  if ((ram[0xE88009] & 0x40) && be(ram + 0x118, 4) >= 0x400) { pend_vb = 1; upd_irq(); }
  frame.nbands = 0; frame.band[0].line_start = 0;
  while (cur < FRAME_CYCLES && !stop && !prog_done) {
    int next = FRAME_CYCLES; unsigned r9 = ((ram[0xE80012] << 8) | ram[0xE80013]) & 0x3FF; uint32_t ras = be(ram + 0x138, 4);
    unsigned r4, r6, r7; vtiming(&r4, &r6, &r7);
    int rt = r9 <= r4 ? (int)(FRAME_CYCLES * (double)((r9 + r4 + 1 - r7) % (r4 + 1)) / (r4 + 1)) : FRAME_CYCLES;   /* raster r9 counted from the frame start (R7) */
    int rasen = rguard < X68_MAXBANDS - 2 && (ram[0xE88007] & 0x40) && ras >= 0x400 && rt > cur && rt < FRAME_CYCLES;
    if (rasen && rt < next) next = rt;
    if (opm_reg[0x14] & 1) { int t = (int)(o2c(ta_next) - (double)cyc_base) + 1; if (t <= cur) t = cur + 1; if (t < next) next = t; }
    if (opm_reg[0x14] & 2) { int t = (int)(o2c(tb_next) - (double)cyc_base) + 1; if (t <= cur) t = cur + 1; if (t < next) next = t; }
    slice_start = cyc_base + cur; int r = m68k_execute(next - cur); if (r <= 0) r = 1; cur += r;
    double now = c2o(cyc_base + cur); int irq = 0;
    if ((opm_reg[0x14] & 1) && now >= ta_next) { opm_flags |= 1; ta_next += ta_period(); if (opm_reg[0x14] & 4) irq = 1; }
    if ((opm_reg[0x14] & 2) && now >= tb_next) { opm_flags |= 2; tb_next += tb_period(); if (opm_reg[0x14] & 8) irq = 1; }
    if (irq && (ram[0xE88009] & 8) && be(ram + 0x10C, 4) >= 0x400) { pend_opm = 1; } upd_irq();
    if (rasen && cur >= rt) {
      band_capture(&frame.band[frame.nbands]); frame.nbands++;
      frame.band[frame.nbands].line_start = r9;
      pend_ras = 1; upd_irq(); rguard++;
    }
  }
  band_capture(&frame.band[frame.nbands]); frame.nbands++;
  cyc_base += cur; aud_render_until(c2o(cyc_base));
}

void x68_run_frame(void) {
  if (stop || prog_done) return;
  run_frame_inner(); total_frames++;
}
int x68_alive(void) { return !stop && !prog_done; }
/* the game has called _G_CLR_ON / _SP_ON: graphics pages or sprites are on (start-up, including its unpacking of assets.tgz, is over) */
int x68_display_ready(void) { return (ram[0xE82601] & 0x4F) != 0; }
unsigned x68_frames(void) { return (unsigned)total_frames; }
void x68_set_input(unsigned b) { pad_bits = b; }
const x68_frame_t *x68_frame(void) { return &frame; }
const uint8_t *x68_mem(void) { return ram; }

static void run_until_exit(uint64_t frames) { prog_done = 0; while (frames-- && !stop && !prog_done) run_frame_inner(); }

int x68_init(const char *dir) {
  snprintf(gamedir, sizeof gamedir, "%s", dir);
  memset(ram, 0, sizeof ram);
  ram[0xE82601] = 0x20;                      /* VC R2 after boot: text on, graphics and sprites off until _G_CLR_ON / _SP_ON */
  for (int t = 0; t < 16; t++) { ram[STUB_RTE + 4*t] = 0x4E; ram[STUB_RTE + 4*t + 1] = 0x73; }
  for (int v = 0; v < 64; v++) { ram[0x500 + 4*v] = 0x4E; ram[0x500 + 4*v + 1] = 0x73; }
  for (int v = 0; v < 256; v++) put32(v * 4, 0x500 + 4 * (v & 63));
  for (int t = 0; t < 16; t++) put32((32 + t) * 4, t == 15 ? STUB_RTE + 4 * t : 0x24FF0400 + 4 * t);
  for (int t = 0; t < 16; t++) { ram[0xFF0400 + 4*t] = 0x4E; ram[0xFF0400 + 4*t + 1] = 0x73; }
  put32(0, MAINRAM - 16); put32(4, 0x10100);
  m68k_init(); m68k_set_cpu_type(M68K_CPU_TYPE_68000); m68k_pulse_reset(); m68k_set_int_ack_callback(int_ack); aud_init();
  uint32_t mcb = 0x10000; char p[640];
  snprintf(p, sizeof p, "%s/MCDRV068.x", gamedir); char hp[640]; (void)p;
  if (!resolve("MCDRV068.x", hp, sizeof hp)) return 1;
  if (!start_program(hp, "-K -B128", mcb, "MCDRV068crs.x")) return 2;
  run_until_exit(100);                       /* the sound driver installs itself and ends via KEEPPR */
  if (!prog_done) return 3;
  mcb = (mcb + keep_size + 15) & ~15u; prog_done = 0;
  if (!resolve("SZ2.X", hp, sizeof hp)) return 4;
  if (!start_program(hp, "", mcb, "SZ2.X")) return 5;
  total_frames = 0;
  return 0;
}
