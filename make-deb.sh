#!/bin/bash
# make-deb.sh: turn BoBOS into a .deb package, the kind of file apt installs.
#
# A .deb is just an archive with two parts:
#   DEBIAN/control   a small text file: name, version, what it needs (Depends)
#   everything else  files copied to the same place on the PC that installs it
#
# Ours puts:
#   /usr/lib/bobos/vmlinuz, rootfs.img     the kernel and BoBOS itself (a disk image)
#   /usr/bin/bobos                         the command that starts it
#   /usr/share/applications/bobos.desktop  a menu entry
#
# Run:      bash ./make-deb.sh
# Install:  sudo apt install ./bobos_1.0_amd64.deb
# Start:    bobos          (remove with: sudo apt remove bobos)
set -e
cd "$(dirname "$(readlink -f "$0")")"

VERSION=${VERSION:-1.0}
PKG=build-deb/bobos                 # the folder we fill, then pack

# 1. Build BoBOS like run.sh does, but stop before starting QEMU
BUILD_ONLY=1 bash ./run.sh

# 2. Lay out the files exactly where they go on the installing PC
rm -rf build-deb
mkdir -p $PKG/DEBIAN $PKG/usr/lib/bobos $PKG/usr/bin $PKG/usr/share/applications
cp -L vmlinuz      $PKG/usr/lib/bobos/vmlinuz     # -L: copy the real file, not a link
cp rootfs.img      $PKG/usr/lib/bobos/rootfs.img
chmod 644 $PKG/usr/lib/bobos/*

# 3. The "bobos" command. Each user gets their own saved /root disk
#    in ~/.local/share/bobos/home.img (the same idea as home.img in run.sh).
cat > $PKG/usr/bin/bobos <<'EOF'
#!/bin/bash
# Start BoBOS. Ctrl-A then X quits QEMU if BoBOS hangs.
set -e
LIB=/usr/lib/bobos
DATA=${XDG_DATA_HOME:-$HOME/.local/share}/bobos
mkdir -p "$DATA"
if [ ! -f "$DATA/home.img" ]; then
  truncate -s 256M "$DATA/home.img"
  /sbin/mkfs.ext4 -q -F -L bobos-home "$DATA/home.img"
  echo "Made $DATA/home.img (your saved BoBOS /root folder)"
fi
# KVM lets QEMU use the CPU directly: much faster, if this PC allows it
KVM=""
[ -w /dev/kvm ] && KVM="-enable-kvm"
# rootfs.img is shared by everyone and read-only: snapshot=on keeps BoBOS's
# changes in a temporary file that is thrown away when it stops
# A pretend sound card that plays on this PC's speakers (like run.sh)
AUDIO=""
KNOWN=$(qemu-system-x86_64 -audiodev help 2>/dev/null)
for B in pipewire pa alsa; do
  if echo "$KNOWN" | grep -qx "$B"; then
    AUDIO="-audiodev $B,id=snd0 -device intel-hda -device hda-duplex,audiodev=snd0"
    break
  fi
done
exec qemu-system-x86_64 $KVM -smp 2 -kernel $LIB/vmlinuz \
  -append "root=/dev/vda rw init=/init console=ttyS0 quiet TERM=xterm-256color" -nographic -m "${MEM:-1G}" \
  -nic user,model=e1000 $AUDIO \
  -drive file=$LIB/rootfs.img,format=raw,if=virtio,snapshot=on \
  -drive file="$DATA/home.img",format=raw,if=virtio
EOF
chmod 755 $PKG/usr/bin/bobos

# 4. Menu entry: opens a terminal running bobos
cat > $PKG/usr/share/applications/bobos.desktop <<'EOF'
[Desktop Entry]
Type=Application
Name=BoBOS
Comment=Start the BoBOS mini operating system
Exec=bobos
Terminal=true
Icon=utilities-terminal
Categories=System;Emulator;
EOF

# 5. The control file. "Depends" makes apt install QEMU and mkfs for you.
SIZE=$(du -sk $PKG | cut -f1)
cat > $PKG/DEBIAN/control <<EOF
Package: bobos
Version: $VERSION
Architecture: amd64
Maintainer: timoac2015 <timoac2015@localhost>
Depends: qemu-system-x86, e2fsprogs
Installed-Size: $SIZE
Section: misc
Priority: optional
Description: BoBOS, a tiny hobby operating system with BoB
 A Linux kernel with its own small userspace (BoB's shell, BoB, net, ask,
 web, browse, games...), run inside QEMU. Start it with the command: bobos
EOF

# 6. Pack it. --root-owner-group: files belong to root, as installed files should
dpkg-deb --root-owner-group --build $PKG "bobos_${VERSION}_amd64.deb"
rm -rf build-deb
echo
echo "Made bobos_${VERSION}_amd64.deb"
echo "Install it with:  sudo apt install ./bobos_${VERSION}_amd64.deb"
echo "Then start it with:  bobos"
