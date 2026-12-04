#!/bin/sh
# Recompiles one game (Turrican Flashback, Turrican Anthology Vol. I or Vol. II) from its own files:
#   tools/build_game.sh <folder with exefs/> [v2]
# main's build id names everything: generated/<id>/ (gen.py, main + sdk + subsdk0), build/obj_<id>/ and
# build/turgame_<id>.dll (the exe loads the library of the game it is started with: runtime/gamelib.c).
# "v2" also builds build/turgame_<id>_v2.dll (CPUs without AVX2). The generator runs again only when the
# generated code is missing or tools/ changed since.
set -e
cd "$(dirname "$0")/.."
export PATH="/c/msys64/clang64/bin:/c/msys64/usr/bin:$PATH"
GAME=$1
[ -f "$GAME/exefs/main" ] || { echo "$GAME/exefs/main is missing"; exit 1; }
ID=$(tools/venv/Scripts/python.exe -c "import sys; d=open(sys.argv[1],'rb').read(0x60); print(d[0x40:0x48].hex().upper())" "$GAME/exefs/main")
GEN=generated/$ID
stamp=$GEN/.gen_stamp
newest=$(ls -t tools/build_game.sh tools/gen.py tools/lifter.py tools/analyze.py tools/nso.py tools/passes.py tools/patches.py tools/simd_c.py | head -1)
if [ ! -f "$stamp" ] || [ "$newest" -nt "$stamp" ]; then
    echo "== $ID: generating C"
    (cd tools && ../tools/venv/Scripts/python.exe gen.py sdk "../$GAME/exefs/sdk" 0x701A000000 "../$GEN/sdk" --hle ../runtime/hle/hle_symbols.txt --simd c)
    # the GLSL compiler (glslc) goes in the subsdk0 slot: Flashback's subsdk0, Anthology's subsdk1 (runtime/loader.c)
    GLSLC=$(cd tools && ../tools/venv/Scripts/python.exe -c "
import sys; from nso import Nso
for k in range(10):
    try: n = Nso(sys.argv[1] + '/subsdk%d' % k)
    except OSError: continue
    if any(s[0] == 'glslcInitialize' and s[2] for s in n.syms): print('subsdk%d' % k); break
" "../$GAME/exefs")
    echo "== $ID: the GLSL compiler is $GLSLC"
    (cd tools && ../tools/venv/Scripts/python.exe gen.py subsdk0 "../$GAME/exefs/$GLSLC" 0x701B400000 "../$GEN/subsdk0" --simd c)
    (cd tools && ../tools/venv/Scripts/python.exe gen.py main "../$GAME/exefs/main" 0x7000000000 "../$GEN/main" --simd c)
    touch "$stamp"
fi
echo "== $ID: compiling"
make -j"$(nproc)" ID="$ID" "$([ -n "$2" ] && echo gamelibs || echo gamelib)"
echo "== $ID: build/turgame_$ID.dll"
