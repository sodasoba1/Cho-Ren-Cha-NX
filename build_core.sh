#!/bin/sh
# PC build of the core test runner (gcc/g++ only). Objects go to a temp dir.
set -e
R="$(cd "$(dirname "$0")" && pwd)"; M="$R/third_party/musashi"
[ -f "$M/m68kops.c" ] || { (cd "$M" && gcc -O1 -o m68kmake m68kmake.c && ./m68kmake >/dev/null); }
O=$(mktemp -d); cd "$O"
gcc -O2 -w -I"$M" -I"$R/port" -c "$R/port/x68core.c" "$R/port/x68video.c" "$R/port/x68test.c" "$M/m68kcpu.c" "$M/m68kdasm.c" "$M/m68kops.c" "$M/softfloat/softfloat.c"
P="$R/third_party/portable_mdx"
g++ -O2 -w -std=c++14 -DX68_HAVE_MDX -I"$R/third_party/ymfm" -I"$P/include" -I"$R/port" -c "$R/port/x68audio.cpp" "$R/third_party/ymfm/ymfm_opm.cpp"
g++ -O2 -w -std=c++14 -I"$P/include" -c "$P"/src/mxdrv/*.cpp "$P"/src/x68sound/*.cpp
gcc -O2 -w -I"$P/include" -c "$P/src/mdx_util.c"
g++ -o "$R/x68test" *.o -lm
echo "built $R/x68test"
