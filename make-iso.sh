#!/bin/bash
# make-iso.sh: make bobos.iso, which you can write to a USB stick and boot
# on a real PC.
#
# What's on the ISO:
#   boot/vmlinuz        the Linux kernel (the same one run.sh uses)
#   boot/initrd.gz      a TINY starter system (busybox + a few drivers). Its only
#                       job: find the USB stick, then start BoBOS from it.
#   bobos/rootfs.img    BoBOS itself (made by run.sh). It stays on the USB stick:
#                       files are read from it when needed, not copied to RAM.
#   boot/grub/grub.cfg  the boot menu (GRUB works on old BIOS and new UEFI PCs)
#
# On a real PC the USB stick is read-only, so changes go to a small layer in
# RAM ("overlay") and are lost at power off. That includes /root.
# To keep BoBOS on a PC's disk: pick "Install BoBOS on this computer" in the
# USB stick's boot menu, or type bobos-install in BoBOS (src/bobos-install.py).
#
# Run:   bash ./make-iso.sh
# Write: with "USB Image Writer" in the Mint menu (or Balena Etcher)
set -e
cd "$(dirname "$(readlink -f "$0")")"

# Tools for making the ISO (the same ones BoBOS X uses)
need=""
command -v grub-mkrescue >/dev/null || need="$need grub-common grub-pc-bin grub-efi-amd64-bin"
command -v xorriso >/dev/null || need="$need xorriso"
command -v mformat >/dev/null || need="$need mtools"
[ -n "$need" ] && sudo apt install -y $need

# 1. GRUB's installer, so bobos-install can put GRUB on a PC's disk: the
#    grub-install program (+ the libraries it needs) and GRUB's pieces for old
#    PCs (i386-pc = BIOS) and new ones (x86_64-efi = UEFI), from your Mint.
G=/usr/lib/grub
for d in i386-pc x86_64-efi; do
  [ -d $G/$d ] || { sudo apt install -y grub-pc-bin grub-efi-amd64-bin; break; }
done
mkdir -p rootfs/usr/sbin rootfs/usr/lib/grub rootfs/usr/share/grub rootfs/usr/lib/x86_64-linux-gnu
cp -L "$(command -v grub-install)" rootfs/usr/sbin/grub-install
ldd "$(command -v grub-install)" | grep -o '/[^ ]*' | while read -r L; do
  [ -e "$L" ] && cp -L "$L" rootfs/usr/lib/x86_64-linux-gnu/ 2>/dev/null || true
done
for d in i386-pc x86_64-efi; do
  rm -rf rootfs/usr/lib/grub/$d
  cp -r $G/$d rootfs/usr/lib/grub/
  rm -f rootfs/usr/lib/grub/$d/*.module     # only needed to build GRUB itself
done
cp /usr/share/grub/unicode.pf2 rootfs/usr/share/grub/ 2>/dev/null || true   # GRUB's letters
# efibootmgr: adds "BoBOS" to a UEFI PC's list of things to start, when
# bobos-install puts BoBOS in a partition next to Windows (grub-install uses it)
command -v efibootmgr >/dev/null || sudo apt install -y efibootmgr
if command -v efibootmgr >/dev/null; then
  cp -L "$(command -v efibootmgr)" rootfs/usr/sbin/efibootmgr
  ldd "$(command -v efibootmgr)" | grep -o '/[^ ]*' | while read -r L; do
    [ -e "$L" ] && cp -L "$L" rootfs/usr/lib/x86_64-linux-gnu/ 2>/dev/null || true
  done
fi

# 2. Build BoBOS (rootfs.img) without starting QEMU
BUILD_ONLY=1 bash ./run.sh

# 3. The tiny starter system (initrd)
KVER=$(file -bL vmlinuz | sed -n 's/.*version \([^ ]*\).*/\1/p')
MODDIR="${MODDIR:-/lib/modules/$KVER}"
[ -d "$MODDIR" ] || { echo "No kernel modules for $KVER on this PC ($MODDIR)."; exit 1; }
I=build-iso/initrd
rm -rf build-iso
mkdir -p $I/bin $I/modules $I/proc $I/sys $I/dev $I/mnt/usb $I/mnt/stick $I/mnt/ro $I/mnt/rw $I/newroot
cp rootfs/bin/busybox $I/bin/busybox     # static: works with no libraries
ln -s busybox $I/bin/sh

# Drivers that this kernel has as separate files (modules). Others it needs
# (USB 3, SATA disks, ext4, loop) are built into the kernel already.
# add_module also adds what each one needs first (its "depends").
ORDER=$I/modules/order
: > $ORDER
add_module() {
    local name=$1 file dep
    grep -qx "$name" "$ORDER" && return 0
    # names can use - or _ (usb-storage / usb_storage): find both
    file=$(find "$MODDIR" -regex ".*/$(echo "$name" | sed 's/[-_]/[-_]/g')\.ko\(\.zst\|\.xz\)?" | head -1)
    [ -n "$file" ] || return 0               # not a module: built in (or not there)
    for dep in $(modinfo -F depends "$file" | tr ',' ' '); do add_module "$dep"; done
    case "$file" in
        *.zst) zstd -q -d -c "$file" > "$I/modules/$name.ko" ;;
        *.xz)  xz -d -c "$file" > "$I/modules/$name.ko" ;;
        *)     cp "$file" "$I/modules/$name.ko" ;;
    esac
    echo "$name" >> "$ORDER"
}
command -v zstd >/dev/null || sudo apt install -y zstd
#   usb-storage, uas   USB sticks          isofs        reading the ISO
#   nvme, ahci         SSDs / hard disks   sdhci-pci, mmc_block   SD cards
#   overlay            the RAM layer       usbhid, hid-generic    USB keyboards
#   exfat, ntfs3, nls_*   a Ventoy stick (exFAT, or NTFS) with bobos.iso as a file on it
for m in usb-storage uas isofs nvme ahci sdhci-pci mmc_block overlay usbhid hid-generic \
         exfat ntfs3 nls_utf8 nls_iso8859-1; do
    add_module $m
done
echo "Drivers in the starter system: $(tr '\n' ' ' < $ORDER)"

cat > $I/init <<'EOF'
#!/bin/sh
# Starter system: find BoBOS on the USB stick (or CD, SD card...), then start it.
export PATH=/bin
/bin/busybox --install -s /bin
mount -t proc none /proc
mount -t sysfs none /sys
mount -t devtmpfs none /dev
echo "Starting BoBOS..."
for m in $(cat /modules/order); do insmod /modules/$m.ko 2>/dev/null; done

# Installed BoBOS (started from the disk, see bobos-install): find the
# partition that has /etc/bobos-installed and start BoBOS straight from it.
if grep -q bobos.installed /proc/cmdline; then
    for try in $(seq 1 40); do
        for dev in /sys/class/block/*; do
            dev=/dev/${dev##*/}
            mount -o ro "$dev" /newroot 2>/dev/null || continue
            if [ -f /newroot/etc/bobos-installed ]; then
                mount -o remount,rw /newroot
                umount /proc /sys
                exec switch_root /newroot /init
            fi
            umount /newroot
        done
        sleep 0.5
    done
    echo "Couldn't find the installed BoBOS. Here is a shell (type: reboot -f)."
    exec sh
fi

# USB sticks can take a few seconds to show up: look for up to 20 seconds.
# We try every disk and partition and keep the one with bobos/rootfs.img:
#  - written with dd / USB Image Writer: the stick IS the ISO, bobos/ is on it
#  - a Ventoy stick: the ISO is a FILE on it (like /bobos.iso or /ISOs/bobos.iso),
#    so we look inside every .iso file there ("-o loop": a file used as a disk).
#    The stick stays mounted at /mnt/stick, the ISO at /mnt/usb.
found=""
for try in $(seq 1 40); do
    for dev in /sys/class/block/*; do
        dev=/dev/${dev##*/}
        case $dev in /dev/loop*) continue ;; esac    # (our own ISO mounts)
        mount -o ro "$dev" /mnt/stick 2>/dev/null || continue
        if [ -f /mnt/stick/bobos/rootfs.img ]; then
            mount --move /mnt/stick /mnt/usb
            found=$dev
            break 2
        fi
        for iso in /mnt/stick/*.iso /mnt/stick/*/*.iso /mnt/stick/*/*/*.iso; do
            [ -f "$iso" ] || continue
            mount -o ro,loop "$iso" /mnt/usb 2>/dev/null || continue
            if [ -f /mnt/usb/bobos/rootfs.img ]; then
                found="$dev (${iso#/mnt/stick})"
                break 3
            fi
            umount /mnt/usb
        done
        umount /mnt/stick
    done
    sleep 0.5
done
if [ -z "$found" ]; then
    echo "Couldn't find the BoBOS USB stick. Here is a shell (type: reboot -f)."
    exec sh
fi
echo "Found BoBOS on $found"

# BoBOS's disk image, read-only, plus a RAM layer on top for changes
mount -o ro,loop /mnt/usb/bobos/rootfs.img /mnt/ro
mount -t tmpfs -o size=50% none /mnt/rw
mkdir -p /mnt/rw/upper /mnt/rw/work
mount -t overlay overlay \
    -o lowerdir=/mnt/ro,upperdir=/mnt/rw/upper,workdir=/mnt/rw/work /newroot

# Keep the USB stick reachable at /mnt/usb (bobos-install copies from it),
# and a Ventoy stick itself at /mnt/ventoy (the ISO file lives there)
mkdir -p /newroot/mnt/usb
mount --move /mnt/usb /newroot/mnt/usb
if grep -q " /mnt/stick " /proc/mounts; then
    mkdir -p /newroot/mnt/ventoy
    mount --move /mnt/stick /newroot/mnt/ventoy
fi

# Start BoBOS's own /init (the same one QEMU uses)
umount /proc /sys
exec switch_root /newroot /init
EOF
chmod 755 $I/init
(cd $I && find . | cpio -o -H newc --quiet | gzip -9) > build-iso/initrd.gz

# 4. The ISO's files and boot menu
D=build-iso/iso
mkdir -p $D/boot/grub $D/bobos
cp -L vmlinuz $D/boot/vmlinuz
cp build-iso/initrd.gz $D/boot/initrd.gz
cp rootfs.img $D/bobos/rootfs.img
# Graphics mode that FITS THE SCREEN:
#   gfxmode=auto      GRUB asks the screen its best size (its "EDID") and uses it
#   gfxterm           GRUB's own menu is drawn in that graphics mode...
#   gfxpayload=keep   ...and Linux keeps the same mode, so BoBOS fills the screen
# Letters are then drawn by Linux (BoB's pixels come out square, and the
# "font" command can use any size), on old (BIOS) and new (UEFI) PCs.
cat > $D/boot/grub/grub.cfg <<'EOF'
insmod all_video
insmod gfxterm
set gfxmode=auto
if loadfont unicode; then
    terminal_output gfxterm
fi
set gfxpayload=keep
set timeout=5
set default=0
menuentry "BoBOS" {
    linux /boot/vmlinuz console=tty0 quiet
    initrd /boot/initrd.gz
}
menuentry "BoBOS (Dell / laptop keyboard fix)" {
    linux /boot/vmlinuz console=tty0 quiet i8042.reset=1 i8042.nomux=1 i8042.nopnp=1 i8042.noloop=1
    initrd /boot/initrd.gz
}
menuentry "BoBOS (text mode, if the screen stays black)" {
    set gfxpayload=text
    linux /boot/vmlinuz console=tty0 quiet
    initrd /boot/initrd.gz
}
menuentry "BoBOS (show all boot messages)" {
    linux /boot/vmlinuz console=tty0
    initrd /boot/initrd.gz
}
menuentry "Install BoBOS on this computer" {
    linux /boot/vmlinuz console=tty0 quiet bobos.setup
    initrd /boot/initrd.gz
}
EOF

# Both ISOs (this one and BoBOS X's, ~/BoBOSX/desktop/make-iso.sh) go into one
# folder, ~/ISOs (ISO_DIR=... for another one), so you find them together.
# ~/BoBOS/bobos.iso stays as a link to it.
ISO_DIR=${ISO_DIR:-$(getent passwd "${SUDO_USER:-$(id -un)}" | cut -d: -f6)/ISOs}
mkdir -p "$ISO_DIR"
ISO="$ISO_DIR/bobos.iso"

# grub-mkrescue makes an ISO that boots from a CD *and* a USB stick,
# on BIOS and UEFI PCs
grub-mkrescue -o "$ISO" $D -- -volid BOBOS 2>&1 | grep -v "^xorriso\|^Drive\|^Media\|^ISO image\|^Added\|^Writing\|^libisofs\|^$" || true
# keep the starter system: serve-update.sh shares it with an installed BoBOS
cp build-iso/initrd.gz initrd.gz
rm -rf build-iso
ln -sfn "$ISO" bobos.iso                  # the old place still works
echo
echo "Made $ISO ($(du -h "$ISO" | cut -f1))"
echo
echo "To update the BoBOS installed on another PC over WiFi:  bash ./serve-update.sh"
echo "Test it first in QEMU:  qemu-system-x86_64 -enable-kvm -m 2G -cdrom $ISO"
echo
# How to put it on a USB stick. EVERYTHING on the stick is erased.
echo "Put it on a USB stick (everything on the stick is ERASED):"
echo "  - the easy way: \"USB Image Writer\" in the Mint menu (or: mintstick -m iso)"
STICKS=$(lsblk -d -n -o NAME,TRAN 2>/dev/null | awk '$2 == "usb" {print $1}')
if [ -n "$STICKS" ]; then
  echo "  - or with this command (check the name and size: the wrong disk would be erased!):"
  for s in $STICKS; do
    echo "      sudo dd if=$ISO of=/dev/$s bs=4M status=progress conv=fsync"
    echo "      ($s = $(lsblk -d -n -o SIZE,VENDOR,MODEL /dev/$s | tr -s ' '))"
  done
else
  echo "  - or plug in the USB stick and run this script again: it then shows the command"
fi
echo
echo "Then start the PC from the stick (F12 at the start on Dells) and pick"
echo "\"Install BoBOS on this computer\" in the menu, or type  bobos-install  in BoBOS."
