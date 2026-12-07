#!/bin/bash
# addchromium.sh - put Chromium in BoBOS, for bobweb (BoB's real browser in the
# terminal: pictures, modern sites, the mouse). "browse" uses bobweb when it's there.
#
#   How bobweb works: Chromium runs "headless" (with no window) and bobweb
#   remote-controls it, drawing its pictures of the page with coloured blocks.
#   See src/bobweb.py.
#
# It's big: about 300 MB, and bobweb wants 2 GB of RAM:  MEM=2G ./run.sh
# Chromium comes from your Mint (Mint's Update Manager keeps it safe): after
# Mint updates it, run this script again to copy the fixed version.
#
# Run once on your Linux Mint:   bash ./addchromium.sh
# Then bash ./run.sh as usual, and in BoBOS type: bobweb   (or browse)
set -e
cd "$(dirname "$(readlink -f "$0")")"
R="${ROOTFS:-$PWD/rootfs}"
ARCH=x86_64-linux-gnu

# 1. Find Chromium's folder on your Mint (CHROMIUM_DIR=... to pick another one).
#    Mint's chromium package keeps it in /usr/lib/chromium; Google Chrome in
#    /opt/google/chrome. (No apt update: the Spotify repo breaks it.)
DIR="${CHROMIUM_DIR:-}"
if [ -z "$DIR" ]; then
  for d in /usr/lib/chromium /usr/lib/chromium-browser /opt/google/chrome; do
    [ -d "$d" ] && { DIR=$d; break; }
  done
fi
if [ -z "$DIR" ]; then
  sudo apt install -y chromium
  DIR=/usr/lib/chromium
fi
# the program itself, inside that folder
EXE=""
for n in chromium chrome chromium-browser; do
  if [ -x "$DIR/$n" ] && [ -f "$DIR/$n" ]; then EXE=$n; break; fi
done
if [ -z "$EXE" ]; then
  echo "I can't find the Chromium program in $DIR (is it a snap or flatpak?)."
  echo "Install Mint's Chromium:  sudo apt install chromium"
  exit 1
fi
echo "* Chromium: $DIR/$EXE ($("$DIR/$EXE" --version 2>/dev/null | head -1))"

# 2. Copy it into BoBOS (/opt/chromium), and every library it needs
#    (ldd lists them, like addfirefox.sh does for Firefox)
echo "* Copying Chromium (about 300 MB)..."
rm -rf "$R/opt/chromium"
mkdir -p "$R/opt" "$R/usr/bin" "$R/usr/lib/$ARCH"
cp -rL "$DIR" "$R/opt/chromium"
copy_libs() {
  ldd "$1" 2>/dev/null | grep -o '/[^ ]*' | while read -r lib; do
    [ -e "$lib" ] && [ ! -e "$R/usr/lib/$ARCH/$(basename "$lib")" ] && \
      cp -L "$lib" "$R/usr/lib/$ARCH/" 2>/dev/null || true
  done
}
for f in "$R/opt/chromium/$EXE" "$R"/opt/chromium/*.so "$R"/opt/chromium/chrome_crashpad_handler; do
  [ -e "$f" ] && copy_libs "$f"
done
# "chromium" in BoBOS's PATH (bobweb looks for that name)
ln -sf "/opt/chromium/$EXE" "$R/usr/bin/chromium"

# 3. Fonts: Chromium needs some to lay out pages (even without a window)
mkdir -p "$R/etc/fonts" "$R/usr/share/fonts/truetype"
cp -rL /etc/fonts/. "$R/etc/fonts/"
for d in dejavu liberation; do
  [ -d /usr/share/fonts/truetype/$d ] && [ ! -d "$R/usr/share/fonts/truetype/$d" ] && \
    cp -rL /usr/share/fonts/truetype/$d "$R/usr/share/fonts/truetype/"
done

echo "Chromium is in BoBOS ($(du -sh "$R/opt/chromium" | cut -f1))."
echo "Now run:  MEM=2G bash ./run.sh   and in BoBOS type: bobweb wikipedia.org"
