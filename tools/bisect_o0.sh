#!/bin/sh
# Bisection helper (the Turrican 1 freezes): the main module's files <list> at -O0, the rest as built (-O1), linked
# into build/turgame_bisect.dll and run through the Turrican 1 walk; prints the image stills after frame 4300.
#   tools/bisect_o0.sh main_000 main_001 ...      (build/obj_o0/main/*.o must exist: -O0 objects of every file)
cd "$(dirname "$0")/.."
export PATH="/c/msys64/clang64/bin:/c/msys64/usr/bin:$PATH"
OBJS=""
for f in generated/main/*.c; do
    b=$(basename "$f" .c)
    o=build/obj/main/$b.o
    for want in "$@"; do [ "$want" = "$b" ] && o=build/obj_o0/main/$b.o; done
    OBJS="$OBJS $o"
done
for m in sdk subsdk0; do for f in generated/$m/*.c; do OBJS="$OBJS build/obj/$m/$(basename "$f" .c).o"; done; done
clang -shared -fuse-ld=lld -o build/turgame_bisect.dll $OBJS build/obj/tools/gamelib_entry.o build/turrican.dll.a || exit 1
B="600:A:8,1000:A:8,1500:A:8,1800:MINUS:8,3000:A:8,3600:A:8,4200:A:8,4400:STICK_RIGHT:1200"
LARECOMP_GAME_LIB="$(cygpath -m "$PWD/build/turgame_bisect.dll")" LARECOMP_RENDERER=opengl LARECOMP_NO_BUILD=1 LARECOMP_INPUT="$B" \
    tools/run_test.sh ${SECS:-100} > /dev/null 2>&1
echo "$*: $(grep 'stood still' work/run/stdout.log | sed 's/.*for \([0-9]*\) frames (frames \([0-9]*\)-.*/\2:\1/' | awk -F: '$1>4300' | tr '\n' ' ')"
