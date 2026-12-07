#!/bin/bash
# addfirefox.sh - put a FULL JavaScript web browser in BoBOS:
# Firefox (your Mint's own, kept up to date by Mint's Update Manager) plus
# browsh, which shows Firefox's pages as text in BoBOS's terminal.
# "browse" uses it once it is installed.
#
#   How browsh works: Firefox runs "headless" (no window) and loads pages
#   normally, with JavaScript. A small Firefox extension sends browsh the
#   page's text and colours, and browsh draws them with text characters.
#   Your keys and clicks go back to Firefox.
#
# It's big: about 300 MB, and BoBOS needs 1 GB of RAM (run.sh's default).
# After Mint updates Firefox (security fixes), run this script again.
#
# Run once on your Linux Mint:   bash ./addfirefox.sh
# Then bash ./run.sh as usual, and in BoBOS type: browse
set -e
cd "$(dirname "$(readlink -f "$0")")"
R="${ROOTFS:-$PWD/rootfs}"
ARCH=x86_64-linux-gnu
BVER=1.8.2               # last browsh version with a ready-made Linux program
BURL=https://github.com/browsh-org/browsh/releases/download/v$BVER

# 1. Firefox: Mint's own (in /usr/lib/firefox). No apt update (Spotify repo).
FF=/usr/lib/firefox
if [ ! -x "$FF/firefox" ]; then
  sudo apt install -y firefox
fi
if [ ! -x "$FF/firefox" ]; then
  echo "Firefox isn't in $FF (is it a snap or flatpak?). Install Mint's Firefox: sudo apt install firefox"
  exit 1
fi
echo "* Firefox $("$FF/firefox" --version 2>/dev/null | grep -o '[0-9.]*' | head -1)"

# 2. browsh: download it and check it against the checksums file of the
#    same release (sha256: if one byte differs, we stop)
mkdir -p build-firefox
cd build-firefox
echo "* Downloading browsh $BVER (7 MB)..."
curl -fL --progress-bar -o browsh "$BURL/browsh_${BVER}_linux_amd64"
curl -fsL -o checksums.txt "$BURL/browsh_${BVER}_checksums.txt"
WANT=$(grep " browsh_${BVER}_linux_amd64\$" checksums.txt | cut -d' ' -f1)
GOT=$(sha256sum browsh | cut -d' ' -f1)
if [ -z "$WANT" ] || [ "$WANT" != "$GOT" ]; then
  echo "browsh doesn't match its checksum. Stopping (nothing installed)."
  exit 1
fi
echo "* browsh checked OK"
cd ..
mkdir -p "$R/usr/bin" "$R/opt" "$R/usr/lib/$ARCH"
install -m 755 build-firefox/browsh "$R/usr/bin/browsh"
rm -rf build-firefox

# 3. Copy Firefox into BoBOS (/opt/firefox), and every library it needs
echo "* Copying Firefox (about 250 MB)..."
rm -rf "$R/opt/firefox"
cp -rL "$FF" "$R/opt/firefox"
copy_libs() {
  ldd "$1" 2>/dev/null | grep -o '/[^ ]*' | while read -r lib; do
    [ -e "$lib" ] && [ ! -e "$R/usr/lib/$ARCH/$(basename "$lib")" ] && \
      cp -L "$lib" "$R/usr/lib/$ARCH/" 2>/dev/null || true
  done
}
for f in "$R/opt/firefox/firefox" "$R/opt/firefox/firefox-bin" "$R"/opt/firefox/*.so; do
  [ -e "$f" ] && copy_libs "$f"
done

# 4. Fonts: Firefox needs some to lay out pages (even without a window)
mkdir -p "$R/etc/fonts" "$R/usr/share/fonts/truetype"
cp -rL /etc/fonts/. "$R/etc/fonts/"
for d in dejavu liberation; do
  [ -d /usr/share/fonts/truetype/$d ] && cp -rL /usr/share/fonts/truetype/$d "$R/usr/share/fonts/truetype/"
done

echo "Firefox + browsh are in BoBOS ($(du -sh "$R/opt/firefox" | cut -f1))."
echo "Now run: bash ./run.sh   and in BoBOS type: browse"
