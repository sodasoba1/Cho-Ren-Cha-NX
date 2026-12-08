/* xdfprep.h: builds the game folder from the v1.10 disk image on the console itself (no PC tools needed).
 * Reads an X68000 2HD .xdf (Human68k FAT12), writes its CRS68K folder to out_dir and unpacks the disk's assets.tgz
 * (XSP_DAT / PCM_DAT) into it. The image is untrusted data: all sizes, clusters and names are bounds/path checked. */
#ifndef XDFPREP_H
#define XDFPREP_H
#include <stddef.h>
/* returns 0 on success; otherwise a message is left in err. *nfiles = files written (optional). */
int xdf_prepare(const char *xdf_path, const char *out_dir, char *err, size_t errn, unsigned *nfiles);
/* xdf_prepare2: verify = 1 rewrites only files that are missing or differ from the disk image (SCORE.DAT / DEMO.REP, which the game
 * writes, only when missing or not the disk's size). Writes CRS68K/manifest.crc (CRC-32, size, path) either way. */
#define XDF_MANIFEST "manifest.crc"
#define XDF_MAX_LISTED 8
typedef struct { unsigned checked, repaired; char names[XDF_MAX_LISTED][64]; } xdf_result_t;
int xdf_prepare2(const char *xdf_path, const char *out_dir, int verify, char *err, size_t errn, xdf_result_t *res);
/* checks out_dir against its manifest; res->repaired = files missing or different (not repaired: needs the image). -1 = no manifest. */
int xdf_check_manifest(const char *out_dir, xdf_result_t *res);
/* optional: called after each file written (n = files so far), e.g. to redraw a status screen. NULL = off. */
void xdf_set_progress(void (*cb)(unsigned n, void *user), void *user);
#endif
