#!/bin/bash
# addcarbonyl.sh - put carbonyl (a real Chrome in the terminal) into BoBOS.
# "browse" uses bobweb if Chromium is in BoBOS, otherwise carbonyl.
#
# It copies the carbonyl you already have on your Mint (~/.local/bin/carbonyl),
# plus the libraries and fonts it needs. About 100 MB.
#
# Run on your Linux Mint:   bash ./addcarbonyl.sh
# Then:                     bash ./make-iso.sh   (or bash ./run.sh to try it)
set -e
cd "$(dirname "$(readlink -f "$0")")"
R="${ROOTFS:-$PWD/rootfs}"
ARCH=x86_64-linux-gnu

# 1. Find the real carbonyl program (CARBONYL=... to pick another one).
#    ~/.local/bin/carbonyl is a link; follow it to the real file.
START="${CARBONYL:-$(command -v carbonyl || echo ~/.local/bin/carbonyl)}"
EXE="$(readlink -f "$START")"
is_program() { [ -f "$1" ] && [ "$(head -c4 "$1" | tail -c3)" = "ELF" ]; }
if ! is_program "$EXE"; then
  # it's a small starter script (npm installs it like that): look nearby
  # for the real program called "carbonyl"
  EXE=""
  for f in $(find "$(dirname "$(readlink -f "$START")")/.." -name carbonyl -type f 2>/dev/null); do
    if is_program "$f"; then EXE="$(readlink -f "$f")"; break; fi
  done
fi
if [ -z "$EXE" ]; then
  echo "I can't find the carbonyl program. Is 'carbonyl' working on your Mint?"
  exit 1
fi
DIR="$(dirname "$EXE")"
echo "* carbonyl: $EXE"

# 2. Copy its whole folder (it keeps its own Chrome files next to it)
echo "* Copying carbonyl ($(du -sh "$DIR" | cut -f1))..."
rm -rf "$R/opt/carbonyl"
mkdir -p "$R/opt" "$R/usr/bin" "$R/usr/lib/$ARCH"
cp -rL "$DIR" "$R/opt/carbonyl"
NAME="$(basename "$EXE")"

# 3. Every library it needs that BoBOS doesn't have yet (ldd lists them)
copy_libs() {
  ldd "$1" 2>/dev/null | grep -o '/[^ ]*' | while read -r lib; do
    [ -e "$lib" ] && [ ! -e "$R/usr/lib/$ARCH/$(basename "$lib")" ] && \
      cp -L "$lib" "$R/usr/lib/$ARCH/" 2>/dev/null || true
  done
}
for f in "$R/opt/carbonyl/$NAME" "$R"/opt/carbonyl/*.so*; do
  [ -e "$f" ] && copy_libs "$f"
done

# 4. "carbonyl" in BoBOS's PATH (browse looks for that name)
ln -sf "/opt/carbonyl/$NAME" "$R/usr/bin/carbonyl"

# 5. Fonts: Chrome needs some to lay out pages
mkdir -p "$R/etc/fonts" "$R/usr/share/fonts/truetype"
cp -rL /etc/fonts/. "$R/etc/fonts/"
for d in dejavu liberation; do
  [ -d /usr/share/fonts/truetype/$d ] && [ ! -d "$R/usr/share/fonts/truetype/$d" ] && \
    cp -rL /usr/share/fonts/truetype/$d "$R/usr/share/fonts/truetype/"
done

echo "carbonyl is in BoBOS ($(du -sh "$R/opt/carbonyl" | cut -f1))."
echo "Now run:  bash ./make-iso.sh   (or MEM=2G bash ./run.sh to try it first)"
