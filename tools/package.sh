#!/bin/sh
# Copies the built game into one folder that runs on another Windows PC without MSYS2 or Python
# (default "dist/Turrican Collection"):
#   Turrican Collection.exe  the launcher (launcher/turrican_launcher.pyw, PyInstaller) and its _internal\
#   bin\    turrican.exe (a GUI program here: no console window), each game's library turgame_<build id>.dll
#           (AVX2 CPUs) and turgame_<build id>_v2.dll (older CPUs, when built: tools/build_game.sh <game> v2),
#           the MSYS2 DLLs they need, vulkan-1.dll (the Vulkan loader, for PCs that have none), lavapipe\
#           (Mesa's Vulkan on the CPU: the exe switches to it when there is no Vulkan 1.3 GPU), fonts, icon.png
#   game\Flashback, game\Anthology_I, game\Anthology_II: the default game folders (the player's own exefs\ and
#           romfs\ go here, or anywhere, chosen in the launcher)
#   user\<game>\   each game's settings (larecomp.ini), saves and logs
# Nothing from the game is copied.
#   tools/package.sh [out dir]          (NO_LAUNCHER=1: bin\ only)
set -e
cd "$(dirname "$0")/.."
OUT=${1:-"dist/Turrican Collection"}
BIN=/c/msys64/clang64/bin
[ -f build/turrican.exe ] || { echo "build/turrican.exe is missing: run make first"; exit 1; }
libs=$(ls build/turgame_[0-9A-F]*.dll 2>/dev/null | grep -E 'turgame_[0-9A-F]{16}(_v2)?\.dll$' || true)
[ -n "$libs" ] || { echo "no game library: tools/build_game.sh <game folder> first"; exit 1; }
# every library made with the generator the exe expects (an older one is refused at start: "built for another version")
want=$(make -s gamelib-id)
for l in $libs; do
    have=$(cut -d- -f1 "$l.id" 2>/dev/null)
    [ "$have" = "$want" ] || { echo "$l is out of date ($have, the exe wants $want): tools/build_game.sh <its game folder>$(case $l in *_v2.dll) echo ' v2';; esac)"; exit 1; }
done
B="$OUT/bin"
mkdir -p "$B/lavapipe" "$OUT/game/Flashback" "$OUT/game/Anthology_I" "$OUT/game/Anthology_II" "$OUT/user"
cp -f build/turrican.exe "$B/"
rm -f "$B"/turgame*.dll "$B"/turgame*.dll.id  # (only the libraries of this build: an older one would not load)
for l in $libs; do cp -f "$l" "$l.id" "$B/"; done
py -I tools/pe_gui.py "$B/turrican.exe"
cp -f launcher/turrican_port.png "$B/icon.png"  # the game window's icon (runtime/paths.c rt_window_icon)
# the menus' and the system font's fallbacks (runtime/paths.c rt_resource: next to the exe), with their licences
for f in DejaVu/DejaVuSans.ttf Baloo2/Baloo2-SemiBold.ttf BIZUDPGothic/BIZUDPGothic-Regular.ttf; do
    [ -f "third_party/fonts/$f" ] && cp -f "third_party/fonts/$f" "$B/"
done
mkdir -p "$OUT/licenses"
cp -f LICENSE "$OUT/licenses/LICENSE.txt"
for d in third_party/fonts/*/; do
    for l in "$d"LICENSE* "$d"OFL*; do [ -f "$l" ] && cp -f "$l" "$OUT/licenses/$(basename "$d")-$(basename "$l")"; done
done

# every DLL from MSYS2 the exe, the game code and lavapipe load (the system's own stay out)
#   (ldd prints /clang64/bin/x.dll or /c/msys64/clang64/bin/x.dll depending on the shell: taken from $BIN by name)
deps() { ldd "$@" | awk '{print $3}' | grep -iE '^(/c/msys64)?/clang64/bin/' | sed 's|.*/||' | sort -u | sed "s|^|$BIN/|"; }
for d in $(deps build/turrican.exe $(echo "$libs" | head -1) "$BIN/vulkan_lvp.dll") "$BIN/vulkan-1.dll" "$BIN/vulkan_lvp.dll"; do
    cp -f "$d" "$B/"
done
# The loader resolves library_path against the json's folder; the DLL sits with the others next to the exe, where
# Windows also finds its own dependencies (LLVM, ...).
cat > "$B/lavapipe/lvp_icd.json" <<'EOF'
{
    "ICD": {
        "api_version": "1.3.0",
        "library_arch": "64",
        "library_path": "..\\vulkan_lvp.dll"
    },
    "file_format_version": "1.0.1"
}
EOF

rm -f "$OUT/game/IDE_JON_A_JATEK.txt"
cat > "$OUT/game/IDE_JONNEK_A_JATEKOK.txt" <<'EOF'
Ide masold a sajat, Switch-rol kimentett jatekaid fajljait (mindegyikbol az exefs es a romfs mappat,
a frissitessel osszefesulve):
  game\Flashback\exefs\, game\Flashback\romfs\         Turrican Flashback
  game\Anthology_I\exefs\, game\Anthology_I\romfs\     Turrican Anthology Vol. I
  game\Anthology_II\exefs\, game\Anthology_II\romfs\   Turrican Anthology Vol. II
Vagy a launcherben (Turrican Collection.exe, Jatek ful, Tallozas) valaszd ki a mappat, ahol vannak.
A port semmit nem ir a jatekok mappajaba; a mentesek es a beallitasok a user mappaba kerulnek.
EOF
sed -i 's/$/\r/' "$OUT/game/IDE_JONNEK_A_JATEKOK.txt"

if [ -z "$NO_LAUNCHER" ]; then
    # The launcher: one exe with Python inside (PyInstaller, onedir: _internal\ next to it). Its venv: work\pyenv-launcher
    venv=work/pyenv-launcher
    # (an MSYS2 shell drops USERPROFILE, and Python then finds no home folder: PyInstaller stops)
    [ -n "$USERPROFILE" ] || export USERPROFILE="$(powershell -NoProfile -Command "[Environment]::GetFolderPath('UserProfile')" | tr -d '\r')"
    [ -x "$venv/Scripts/python.exe" ] || py -m venv "$venv"
    "$venv/Scripts/python.exe" -m pip install -q --disable-pip-version-check pyinstaller pillow
    rm -rf work/pyi-launcher
    "$venv/Scripts/python.exe" -m PyInstaller --noconfirm --clean --log-level WARN --windowed \
        --name "Turrican Collection" --icon "$(cygpath -w "$PWD/launcher/turrican_port.ico")" \
        --distpath work/pyi-launcher/dist --workpath work/pyi-launcher/build --specpath work/pyi-launcher \
        launcher/turrican_launcher.pyw
    rm -rf "$OUT/_internal" "$OUT/Turrican Flashback.exe"
    cp -rf "work/pyi-launcher/dist/Turrican Collection/." "$OUT/"
fi
rm -f "$OUT/Turrican.bat"
echo "packaged into $OUT ($(du -sh "$OUT" | cut -f1))"
