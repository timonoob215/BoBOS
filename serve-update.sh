#!/bin/bash
# serve-update.sh - share the newest BoBOS on your home network, so the BoBOS
# installed on another PC (your Dell) can update itself over WiFi.
#
#   1. bash ./make-iso.sh        (builds the new BoBOS, as usual)
#   2. bash ./serve-update.sh    (this: leave it running)
#   3. on the Dell, in BoBOS:    bobos-update
#   4. back here: Ctrl+C to stop sharing
#
# It packs BoBOS (the rootfs folder) into update/rootfs.tar.gz, next to the
# kernel and the starter system, with SHA256SUMS so the Dell can check that
# nothing broke on the way. Then Python's little web server shares the update/
# folder on port 8642. Only files in update/ are shared, nothing else.
#
# FIRST TIME: the Dell's BoBOS doesn't have bobos-update yet, so this shares
# it too. Type on the Dell (with your Mint's address, shown below):
#   wget -O /bin/bobos-update http://MINT-ADDRESS:8642/bobos-update
#   chmod 755 /bin/bobos-update
#   bobos-update MINT-ADDRESS
set -e
cd "$(dirname "$(readlink -f "$0")")"
PORT=8642
U=update

if [ ! -f initrd.gz ] || [ ! -d rootfs/bin ]; then
  echo "First build BoBOS:  bash ./make-iso.sh"
  exit 1
fi

echo "* Packing BoBOS (takes a minute)..."
rm -rf "$U"
mkdir -p "$U"
# --hard-dereference: hard links become normal files (simpler for the Dell)
# --owner/--group 0: every file belongs to root, like in BoBOS
tar -C rootfs --hard-dereference --owner=0 --group=0 --numeric-owner -czf "$U/rootfs.tar.gz" .
cp -L vmlinuz "$U/vmlinuz"
cp initrd.gz "$U/initrd.gz"
cp src/bobos-update.py "$U/bobos-update"
date "+%Y-%m-%d %H:%M" > "$U/version"
(cd "$U" && sha256sum rootfs.tar.gz vmlinuz initrd.gz bobos-update > SHA256SUMS)
echo "* Ready: $(du -sh "$U" | cut -f1)"

ADDR=$(hostname -I | tr ' ' '\n' | grep -E '^(192\.168|10\.|172\.)' | head -1)
echo
echo "Your Mint's address: ${ADDR:-(unknown, see: hostname -I)}"
echo "On the Dell, in BoBOS, type:  bobos-update"
echo "  (if it can't find this Mint:  bobos-update ${ADDR:-ADDRESS})"
echo "  first time only, BoBOS doesn't have bobos-update yet, so type:"
echo "    wget -O /bin/bobos-update http://${ADDR:-ADDRESS}:$PORT/bobos-update"
echo "    chmod 755 /bin/bobos-update"
echo "    bobos-update ${ADDR:-ADDRESS}"
echo
echo "Sharing... (Ctrl+C to stop)"
exec python3 -m http.server "$PORT" --directory "$U"
