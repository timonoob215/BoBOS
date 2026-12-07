#!/bin/bash
# addbrowser.sh - put the ELinks web browser inside BoBOS ("browse" uses it).
#
# ELinks is a small text browser (about 10 MB with its libraries): tabs,
# forms, cookies (so simple sites can log you in), downloads, bookmarks.
# It has no JavaScript, so sites that need it (Gmail, Groq's console...)
# won't work; but it also means much less for a bad website to attack.
# It comes from Ubuntu, so your Mint gets its security fixes: run this script
# again after updating Mint to copy the fixed version into BoBOS.
#
# Run once on your Linux Mint:   bash ./addbrowser.sh
# Then bash ./run.sh as usual, and in BoBOS type: browse
set -e
cd "$(dirname "$(readlink -f "$0")")"
R="${ROOTFS:-$PWD/rootfs}"
ARCH=x86_64-linux-gnu

# 1. ELinks on your Mint (no apt update: the Spotify repo breaks it)
command -v elinks >/dev/null || sudo apt install -y elinks

# 2. The program and every library it needs (ldd lists them),
#    like addlangs.sh does for Python
mkdir -p "$R/usr/bin" "$R/usr/lib/$ARCH"
cp -L "$(command -v elinks)" "$R/usr/bin/elinks"
ldd "$(command -v elinks)" | grep -o '/[^ ]*' | while read -r lib; do
  [ -e "$lib" ] && cp -L "$lib" "$R/usr/lib/$ARCH/" 2>/dev/null || true
done

# 3. Terminal descriptions ("terminfo"): how to draw on each kind of terminal
for t in x/xterm x/xterm-256color l/linux v/vt100; do
  for d in /usr/share/terminfo /lib/terminfo; do
    if [ -e "$d/$t" ]; then
      mkdir -p "$R/usr/share/terminfo/$(dirname $t)"
      cp -L "$d/$t" "$R/usr/share/terminfo/$t"
      break
    fi
  done
done

# 4. Safer settings (ELinks reads /etc/elinks/elinks.conf)
mkdir -p "$R/etc/elinks"
cat > "$R/etc/elinks/elinks.conf" <<'EOF'
# BoBOS's ELinks settings (made by addbrowser.sh)

# Check every secure (https) site's certificate against the list of trusted
# authorities. ELinks doesn't do this by itself: without it, a fake site
# could pretend to be your bank. Here a fake one is refused.
set connection.ssl.cert_verify = 1
set connection.ssl.trusted_ca_file = "/etc/ssl/certs/ca-certificates.crt"

# When you type an address without http:// or https://, use https
set connection.ssl.https_by_default = 1

# Don't tell sites which page you came from (the "Referer")
set protocol.http.referer.policy = 0

# Send forms (like a login box) without an extra "are you sure?" question
set document.browse.forms.confirm_submit = 0

# Remember logins (cookies) between visits, saved in /root/.elinks
set cookies.accept_policy = 2
set cookies.save = 1

# Colours and mouse
set terminal.xterm-256color.colors = 3
set terminal.xterm-256color.utf_8_io = 1
set terminal.linux.utf_8_io = 1
set ui.mouse_disable = 0
set ui.language = "System"
EOF
echo "ELinks is in BoBOS ($(du -sh "$R/usr/bin/elinks" | cut -f1) program)."
echo "Now run: bash ./run.sh   and in BoBOS type: browse"
