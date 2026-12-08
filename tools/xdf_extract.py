#!/usr/bin/env python3
"""Extract the files of an X68000 2HD disk image (.xdf / .2HD, Human68k FAT12, 1024-byte sectors).

Usage:
  xdf_extract.py IMAGE OUTDIR     extract everything into OUTDIR (e.g. OUTDIR/CRS68K/SZ2.X)
  xdf_extract.py -l IMAGE         list the files only

The v1.10 disk keeps most of the graphics and sound (XSP_DAT, PCM_DAT) in CRS68K/assets.tgz; after extracting the
disk this script unpacks that archive into CRS68K as well (paths are checked, nothing is written outside CRS68K).
The archive itself is kept: the game opens assets.tgz at start-up and shows nothing without it.

Needs only Python 3. The game folder to copy to the Switch is OUTDIR/CRS68K.
"""
import struct, os, sys, tarfile

S = 1024                       # sector size; layout: 1 boot, 2 FAT sectors x2, 6 root-directory sectors, data from sector 11
DATA = 11 * S

def main(argv):
    lst = len(argv) == 3 and argv[1] == '-l'
    if not (lst or len(argv) == 3) or argv[1] in ('-h', '--help'):
        print(__doc__); return 2
    image = argv[2] if lst else argv[1]; out = None if lst else argv[2]
    try: d = open(image, 'rb').read()
    except OSError as e: print('cannot read image:', e); return 1
    if len(d) < DATA + S or len(d) > 2 * 1261568:
        print('unexpected image size %d (a 2HD .xdf is 1261568 bytes)' % len(d)); return 1
    fat = d[S:S + 2 * S]
    def nxt(c):
        o = c * 3 // 2; v = fat[o] | fat[o + 1] << 8
        return v >> 4 if c & 1 else v & 0xfff
    def chain(c):
        r = []
        while 2 <= c < 0xff0 and len(r) < 5000: r.append(c); c = nxt(c)
        return r
    def rd(c, size): return b''.join(d[DATA + (x - 2) * S:DATA + (x - 1) * S] for x in chain(c))[:size]
    def name(e):
        n1 = e[0:8].replace(b'\0', b''); n2 = e[21:31].split(b'\0')[0]
        n = ((n1.rstrip(b' ') if n2 else n1) + n2).rstrip(b' ').decode('cp932', 'replace')
        x = e[8:11].rstrip(b' \0').decode('cp932', 'replace')
        return (n + ('.' + x if x else '')).replace('/', '_')
    count = [0, 0]
    def walk(dd, path):
        for i in range(0, len(dd), 32):
            e = dd[i:i + 32]
            if len(e) < 32 or e[0] == 0: break
            if e[0] == 0xe5: continue
            att = e[11]; nm = name(e); cl, sz = struct.unpack('<HI', e[26:32])
            if att & 0x08 or nm in ('.', '..'): continue
            p = os.path.join(path, nm)
            if att & 0x10:
                if not lst: os.makedirs(p, exist_ok=True)
                else: print(p + '/')
                walk(rd(cl, 10 ** 7), p)
            else:
                count[0] += 1; count[1] += sz
                if lst: print('%9d  %s' % (sz, p))
                else: os.makedirs(path, exist_ok=True); open(p, 'wb').write(rd(cl, sz))
    walk(d[5 * S:11 * S], '' if lst else out)
    print('%s %d files, %d bytes' % ('listed' if lst else 'extracted', count[0], count[1]))
    if lst: return 0
    game = os.path.join(out, 'CRS68K')
    if not os.path.isfile(os.path.join(game, 'SZ2.X')):
        print('warning: CRS68K/SZ2.X not found: this is not the Cho Ren Sha 68k v1.10 disk'); return 1
    tgz = os.path.join(game, 'assets.tgz')
    if os.path.isfile(tgz):
        root = os.path.realpath(game); n = 0
        with tarfile.open(tgz, 'r:gz') as t:
            for m in t.getmembers():
                dest = os.path.realpath(os.path.join(root, m.name))
                if not (dest == root or dest.startswith(root + os.sep)) or not (m.isfile() or m.isdir()):
                    print('skipped unsafe archive entry:', m.name); continue
                if m.isdir(): os.makedirs(dest, exist_ok=True); continue
                os.makedirs(os.path.dirname(dest), exist_ok=True)
                with t.extractfile(m) as src, open(dest, 'wb') as dst: dst.write(src.read())
                n += 1
        print('unpacked assets.tgz: %d files' % n)
    else:
        print('warning: CRS68K/assets.tgz not found; XSP_DAT / PCM_DAT will be incomplete'); return 1
    for need in ('XSP_DAT/sz2_main.sp', 'PCM_DAT/p_fire1.pcm', 'BGM_DAT/SZ2_BGM.CNF', 'MCDRV068.x'):
        if not os.path.isfile(os.path.join(game, need)): print('warning: missing', need); return 1
    print('ready: copy %s to sd:/switch/chorensha/CRS68K' % game)
    return 0

if __name__ == '__main__':
    sys.exit(main(sys.argv))
