/* xdfprep.c: see xdfprep.h. Port of tools/xdf_extract.py plus a gzip/tar unpacker (inflate: puff.c by Mark Adler, zlib licence). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <errno.h>
#include <strings.h>
#include <sys/stat.h>
#include "xdfprep.h"
#include "puff.h"

#define S 1024u                       /* sector = cluster; 1 boot, 2 FAT sectors (x2), 6 root-directory sectors, data from sector 11 */
#define DATA (11u * S)
#define MAX_IMG (4u << 20)
#define MAX_TOTAL (64u << 20)         /* cap on bytes written / unpacked */
#define MAX_FILES 4000
#define MAX_DEPTH 8

typedef struct { char *rel; uint8_t *data; size_t len; } outf_t;   /* a file to write, path relative to out */
typedef struct { const uint8_t *d; size_t n; char *err; size_t errn; unsigned files; uint64_t bytes; const char *out; int found;
                 outf_t *of; unsigned nof, cap; } ctx_t;

static void (*g_prog_cb)(unsigned, void *); static void *g_prog_user;
void xdf_set_progress(void (*cb)(unsigned n, void *user), void *user) { g_prog_cb = cb; g_prog_user = user; }
static void progress(const ctx_t *c) { if (g_prog_cb) g_prog_cb(c->files, g_prog_user); }

static int fail(ctx_t *c, const char *fmt, ...) {
  if (c->err && c->err[0] == 0) { va_list ap; va_start(ap, fmt); vsnprintf(c->err, c->errn, fmt, ap); va_end(ap); }
  return -1;
}

static int mkdir_p(const char *path) {
  char p[1024]; size_t n = strlen(path); if (n == 0 || n >= sizeof p) return -1; memcpy(p, path, n + 1);
  for (size_t i = 1; i <= n; i++) if (p[i] == '/' || p[i] == 0) {
    char save = p[i]; p[i] = 0;
    if (mkdir(p, 0777) != 0 && errno != EEXIST) { struct stat st; if (stat(p, &st) != 0 || !S_ISDIR(st.st_mode)) return -1; }
    p[i] = save;
  }
  return 0;
}
static int write_file(const char *path, const uint8_t *data, size_t len) {
  FILE *f = fopen(path, "wb"); if (!f) return -1;
  size_t w = len ? fwrite(data, 1, len, f) : 0; int r = fclose(f);
  return (w == len && r == 0) ? 0 : -1;
}

/* Files are collected first and written at the end, so a path that appears twice (on the disk and in assets.tgz) is decided once:
 * the later copy wins, as when the files were written in order. */
static int queue_file(ctx_t *c, const char *path, const uint8_t *data, size_t len) {
  size_t ol = strlen(c->out); const char *rel = (!strncmp(path, c->out, ol) && path[ol] == '/') ? path + ol + 1 : path;
  outf_t *f = NULL;
  for (unsigned i = 0; i < c->nof; i++) if (!strcmp(c->of[i].rel, rel)) { f = &c->of[i]; free(f->data); break; }
  if (!f) {
    if (c->nof == c->cap) { unsigned nc = c->cap ? c->cap * 2 : 256; outf_t *n = realloc(c->of, nc * sizeof *n); if (!n) return fail(c, "out of memory"); c->of = n; c->cap = nc; }
    f = &c->of[c->nof++]; f->rel = strdup(rel); if (!f->rel) { c->nof--; return fail(c, "out of memory"); }
  }
  f->data = malloc(len ? len : 1); if (!f->data) return fail(c, "out of memory");
  memcpy(f->data, data, len); f->len = len; return 0;
}
static void free_queue(ctx_t *c) { for (unsigned i = 0; i < c->nof; i++) { free(c->of[i].rel); free(c->of[i].data); } free(c->of); c->of = NULL; c->nof = c->cap = 0; }
/* the game writes these itself (high scores, SAVE DEMO.REP): kept unless missing or not the disk's size (a write cut short) */
static int user_file(const char *rel) { return !strcasecmp(rel, "ETC_DAT/SCORE.DAT") || !strcasecmp(rel, "ETC_DAT/DEMO.REP"); }
static int same_content(const char *path, const uint8_t *d, size_t len, int size_only) {
  FILE *f = fopen(path, "rb"); if (!f) return 0;
  fseek(f, 0, SEEK_END); long sz = ftell(f); int same = sz >= 0 && (size_t)sz == len;
  if (same && !size_only) { fseek(f, 0, SEEK_SET); uint8_t b[8192]; size_t pos = 0, k;
    while (same && (k = fread(b, 1, sizeof b, f)) > 0) { if (pos + k > len || memcmp(b, d + pos, k)) same = 0; pos += k; }
    if (pos != len) same = 0; }
  fclose(f); return same;
}

/* ---- FAT12 ---- */
static unsigned fat_next(const ctx_t *c, unsigned cl) {
  unsigned o = cl * 3 / 2; if (o + 1 >= 2 * S) return 0xfff;
  unsigned v = c->d[S + o] | (c->d[S + o + 1] << 8);
  return (cl & 1) ? v >> 4 : v & 0xfff;
}
/* reads a cluster chain; size 0 = whole chain. Returns malloc'd buffer (never NULL on success). */
static uint8_t *chain_read(ctx_t *c, unsigned cl, size_t size, size_t *outn) {
  size_t len = 0; unsigned x = cl;
  while (x >= 2 && x < 0xff0) { if (++len > 2000) { fail(c, "corrupt FAT chain"); return NULL; } x = fat_next(c, x); }
  size_t have = len * S, want = size ? size : have;
  if (want > have) { fail(c, "file shorter than its directory entry"); return NULL; }
  uint8_t *b = malloc(want ? want : 1); if (!b) { fail(c, "out of memory"); return NULL; }
  size_t pos = 0; x = cl;
  while (pos < want) {
    size_t off = DATA + (size_t)(x - 2) * S; size_t k = want - pos < S ? want - pos : S;
    if (x < 2 || off + k > c->n) { free(b); fail(c, "cluster outside the image"); return NULL; }
    memcpy(b + pos, c->d + off, k); pos += k; x = fat_next(c, x);
  }
  *outn = want; return b;
}

/* ---- gzip + tar ---- */
static uint32_t crc32_buf(const uint8_t *p, size_t n) {
  uint32_t c = 0xFFFFFFFFu;
  while (n--) { c ^= *p++; for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u))); }
  return ~c;
}
static uint32_t le32(const uint8_t *p) { return p[0] | (p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint8_t *gunzip(ctx_t *c, const uint8_t *g, size_t n, size_t *outn) {
  if (n < 20 || g[0] != 0x1f || g[1] != 0x8b || g[2] != 8) { fail(c, "assets.tgz is not a gzip file"); return NULL; }
  unsigned flg = g[3]; size_t pos = 10;
  if (flg & 4) { if (pos + 2 > n) goto bad; pos += 2 + (g[pos] | (g[pos + 1] << 8)); }
  if (flg & 8) { while (pos < n && g[pos]) pos++; pos++; }
  if (flg & 16) { while (pos < n && g[pos]) pos++; pos++; }
  if (flg & 2) pos += 2;
  if (pos + 8 > n) goto bad;
  uint32_t isize = le32(g + n - 4), crc = le32(g + n - 8);
  if (isize > MAX_TOTAL) { fail(c, "assets.tgz too large"); return NULL; }
  uint8_t *dst = malloc(isize ? isize : 1); if (!dst) { fail(c, "out of memory"); return NULL; }
  unsigned long dl = isize, sl = (unsigned long)(n - pos - 8);
  if (puff(dst, &dl, g + pos, &sl) != 0 || dl != isize || crc32_buf(dst, isize) != crc) { free(dst); fail(c, "assets.tgz is corrupt"); return NULL; }
  *outn = isize; return dst;
bad:
  fail(c, "assets.tgz is truncated"); return NULL;
}
/* one path component / full relative path check; returns 1 if safe */
static int safe_rel(const char *s) {
  if (!*s || s[0] == '/') return 0;
  for (const char *p = s; *p; p++) if (*p == '\\' || *p == ':' || (unsigned char)*p < 0x20) return 0;
  const char *a = s;
  while (*a) { const char *b = a; while (*b && *b != '/') b++; size_t l = (size_t)(b - a); if (l == 2 && a[0] == '.' && a[1] == '.') return 0; a = *b ? b + 1 : b; }
  return 1;
}
static int untar(ctx_t *c, const uint8_t *t, size_t n) {
  size_t pos = 0;
  while (pos + 512 <= n) {
    const uint8_t *h = t + pos; int zero = 1; for (int i = 0; i < 512; i++) if (h[i]) { zero = 0; break; }
    if (zero) break;
    char name[300]; size_t nl = strnlen((const char *)h, 100); memcpy(name, h, nl); name[nl] = 0;
    if (!memcmp(h + 257, "ustar", 5) && h[345]) { char tmp[300]; snprintf(tmp, sizeof tmp, "%.155s/%.100s", (const char *)h + 345, name); memcpy(name, tmp, strlen(tmp) + 1); }
    if (h[124] & 0x80) { fail(c, "assets.tgz: unsupported entry size"); return -1; }
    uint64_t size = 0; for (int i = 124; i < 136; i++) { if (h[i] >= '0' && h[i] <= '7') size = size * 8 + (h[i] - '0'); else if (h[i] == ' ' || h[i] == 0) { if (size) break; } else { fail(c, "assets.tgz: bad header"); return -1; } }
    char type = (char)h[156]; pos += 512;
    uint64_t padded = (size + 511) & ~(uint64_t)511;
    if (size > MAX_TOTAL || pos + size > n) { fail(c, "assets.tgz is truncated"); return -1; }
    const char *nm = name; while (nm[0] == '.' && nm[1] == '/') nm += 2;
    if (type == '0' || type == 0 || type == '5') {
      if (!safe_rel(nm)) { fail(c, "assets.tgz: unsafe path"); return -1; }
      char path[1024]; size_t l = strlen(nm); while (l > 1 && nm[l - 1] == '/') l--;
      if (snprintf(path, sizeof path, "%s/%.*s", c->out, (int)l, nm) >= (int)sizeof path) { fail(c, "path too long"); return -1; }
      if (type == '5') { if (mkdir_p(path)) { fail(c, "cannot create %s", path); return -1; } }
      else {
        if (++c->files > MAX_FILES || (c->bytes += size) > MAX_TOTAL) { fail(c, "too many files"); return -1; }
        char dir[1024]; snprintf(dir, sizeof dir, "%s", path); char *sl = strrchr(dir, '/'); if (sl) { *sl = 0; if (mkdir_p(dir)) { fail(c, "cannot create %s", dir); return -1; } }
        if (queue_file(c, path, t + pos, (size_t)size)) return -1;
      }
    }
    pos += (size_t)padded; if (pos > n) pos = n;
  }
  return 0;
}

/* ---- directory walk ---- */
static void dos_name(const uint8_t *e, char *out) {
  char n1[9], n2[11]; int a = 0, b = 0;
  for (int i = 0; i < 8; i++) if (e[i]) n1[a++] = (char)e[i];
  for (int i = 21; i < 31 && e[i]; i++) n2[b++] = (char)e[i];
  if (b) { while (a && n1[a - 1] == ' ') a--; }
  char full[32]; int k = 0; for (int i = 0; i < a && k < 18; i++) full[k++] = n1[i]; for (int i = 0; i < b && k < 18; i++) full[k++] = n2[i];
  while (k && full[k - 1] == ' ') k--;
  char ext[4]; int x = 0; for (int i = 8; i < 11; i++) if (e[i] && e[i] != ' ') ext[x++] = (char)e[i]; else if (e[i] == ' ') break;
  int o = 0; for (int i = 0; i < k; i++) out[o++] = full[i];
  if (x) { out[o++] = '.'; for (int i = 0; i < x; i++) out[o++] = ext[i]; }
  for (int i = 0; i < o; i++) { unsigned char ch = (unsigned char)out[i]; if (ch < 0x21 || ch > 0x7e || ch == '/' || ch == '\\' || ch == ':') out[i] = '_'; }   /* names are shown/stored as plain ASCII */
  out[o] = 0;
}
static int ieq(const char *a, const char *b) { for (; *a && *b; a++, b++) if ((*a | 32) != (*b | 32)) return 0; return *a == *b; }

static int walk(ctx_t *c, const uint8_t *dd, size_t len, const char *path, int depth) {
  for (size_t i = 0; i + 32 <= len; i += 32) {
    const uint8_t *e = dd + i; if (e[0] == 0) break; if (e[0] == 0xe5) continue;
    unsigned att = e[11], cl = e[26] | (e[27] << 8); uint32_t sz = le32(e + 28); char nm[64]; dos_name(e, nm);
    if ((att & 0x08) || !strcmp(nm, ".") || !strcmp(nm, "..") || !nm[0]) continue;
    if (depth == 0) { if ((att & 0x10) && ieq(nm, "CRS68K")) { c->found = 1; if (mkdir_p(c->out)) return fail(c, "cannot create %s", c->out); size_t dl; uint8_t *b = chain_read(c, cl, 0, &dl); if (!b) return -1; int r = walk(c, b, dl, c->out, 1); free(b); if (r) return r; } continue; }
    char p[1024]; if (snprintf(p, sizeof p, "%s/%s", path, nm) >= (int)sizeof p) return fail(c, "path too long");
    if (att & 0x10) {
      if (depth >= MAX_DEPTH) return fail(c, "directories nested too deep");
      if (mkdir_p(p)) return fail(c, "cannot create %s", p);
      size_t dl; uint8_t *b = chain_read(c, cl, 0, &dl); if (!b) return -1; int r = walk(c, b, dl, p, depth + 1); free(b); if (r) return r;
    } else {
      if (sz > MAX_TOTAL || ++c->files > MAX_FILES || (c->bytes += sz) > MAX_TOTAL) return fail(c, "disk contents too large");
      size_t fl; uint8_t *b = chain_read(c, cl, sz, &fl); if (!b) return -1; int r = 0;
      r = queue_file(c, p, b, fl);   /* the game itself opens assets.tgz at start-up, so it is kept as well as unpacked */
      if (!r && depth == 1 && ieq(nm, "assets.tgz")) { size_t un; uint8_t *t = gunzip(c, b, fl, &un); if (!t) r = -1; else { r = untar(c, t, un); free(t); } }
      free(b); if (r) return r;
    }
  }
  return 0;
}

/* writes the queued files (verify: only those missing or different) and the manifest (CRC-32, size, path per line) */
static int flush_queue(ctx_t *c, int verify, xdf_result_t *res) {
  char mp[1024], tp[1024]; snprintf(mp, sizeof mp, "%s/" XDF_MANIFEST, c->out); snprintf(tp, sizeof tp, "%s.tmp", mp);
  FILE *m = fopen(tp, "w"); if (!m) return fail(c, "cannot write %s", tp);
  c->files = 0;
  for (unsigned i = 0; i < c->nof; i++) {
    const outf_t *f = &c->of[i]; char p[1024]; snprintf(p, sizeof p, "%s/%s", c->out, f->rel);
    char dir[1024]; snprintf(dir, sizeof dir, "%s", p); char *sl = strrchr(dir, '/'); if (sl) { *sl = 0; if (mkdir_p(dir)) { fclose(m); return fail(c, "cannot create %s", dir); } }
    int keep = verify && same_content(p, f->data, f->len, user_file(f->rel));
    if (!keep) {
      if (write_file(p, f->data, f->len)) { fclose(m); return fail(c, "cannot write %s", p); }
      if (verify && res) { if (res->repaired < XDF_MAX_LISTED) snprintf(res->names[res->repaired], sizeof res->names[0], "%s", f->rel); res->repaired++; }
    }
    if (!user_file(f->rel)) fprintf(m, "%08x %lu %s\n", (unsigned)crc32_buf(f->data, f->len), (unsigned long)f->len, f->rel);
    c->files++; if (res) res->checked = c->files; progress(c);
  }
  if (fclose(m) != 0) return fail(c, "cannot write %s", tp);
  remove(mp); if (rename(tp, mp) != 0) return fail(c, "cannot write %s", mp);
  return 0;
}

int xdf_prepare(const char *xdf_path, const char *out_dir, char *err, size_t errn, unsigned *nfiles) {
  xdf_result_t r; int rc = xdf_prepare2(xdf_path, out_dir, 0, err, errn, &r); if (nfiles) *nfiles = r.checked; return rc;
}
int xdf_prepare2(const char *xdf_path, const char *out_dir, int verify, char *err, size_t errn, xdf_result_t *res) {
  ctx_t c; memset(&c, 0, sizeof c); c.err = err; c.errn = errn; c.out = out_dir; if (err && errn) err[0] = 0;
  if (res) memset(res, 0, sizeof *res);
  FILE *f = fopen(xdf_path, "rb"); if (!f) { fail(&c, "cannot open the disk image"); return -1; }
  fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
  if (sz < (long)(DATA + S) || sz > (long)MAX_IMG) { fclose(f); fail(&c, "unexpected image size %ld (a 2HD .xdf is 1261568 bytes)", sz); return -1; }
  uint8_t *d = malloc((size_t)sz); if (!d) { fclose(f); fail(&c, "out of memory"); return -1; }
  size_t rd = fread(d, 1, (size_t)sz, f); fclose(f);
  if (rd != (size_t)sz) { free(d); fail(&c, "cannot read the disk image"); return -1; }
  c.d = d; c.n = (size_t)sz;
  int r = walk(&c, d + 5 * S, 6 * S, "", 0);
  if (!r && !c.found) r = fail(&c, "no CRS68K folder on this disk");
  if (!r) r = flush_queue(&c, verify, res);
  free_queue(&c);
  if (!r) { char p[1024]; snprintf(p, sizeof p, "%s/SZ2.X", out_dir); struct stat st; if (stat(p, &st) != 0) r = fail(&c, "SZ2.X missing: not the v1.10 disk"); }
  if (!r) { static const char *need[] = { "XSP_DAT/sz2_main.sp", "PCM_DAT/p_fire1.pcm", "MCDRV068.x", "assets.tgz" }; for (int i = 0; i < 4 && !r; i++) { char p[1024]; struct stat st; snprintf(p, sizeof p, "%s/%s", out_dir, need[i]); if (stat(p, &st) != 0) r = fail(&c, "%s missing after extraction (assets.tgz absent?)", need[i]); } }
  free(d);
  return r ? -1 : 0;
}

/* Without the disk image: check the folder against the manifest written when it was made. */
int xdf_check_manifest(const char *out_dir, xdf_result_t *res) {
  memset(res, 0, sizeof *res);
  char mp[1024]; snprintf(mp, sizeof mp, "%s/" XDF_MANIFEST, out_dir); FILE *m = fopen(mp, "r"); if (!m) return -1;
  char line[1200]; unsigned crc; unsigned long len; char rel[1024];
  while (fgets(line, sizeof line, m)) {
    if (sscanf(line, "%8x %lu %1023[^\n]", &crc, &len, rel) != 3) continue;
    char p[2100]; snprintf(p, sizeof p, "%s/%s", out_dir, rel); res->checked++;
    FILE *f = fopen(p, "rb"); int ok = 0;
    if (f) { uint32_t c = 0xFFFFFFFFu; unsigned long n = 0; uint8_t b[8192]; size_t k;
      while ((k = fread(b, 1, sizeof b, f)) > 0) { n += k; for (size_t i = 0; i < k; i++) { c ^= b[i]; for (int j = 0; j < 8; j++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u))); } }
      fclose(f); ok = n == len && ~c == crc; }
    if (!ok) { if (res->repaired < XDF_MAX_LISTED) snprintf(res->names[res->repaired], sizeof res->names[0], "%s", rel); res->repaired++; }   /* here: bad files, not repaired */
  }
  fclose(m); return 0;
}
