#!/bin/bash
# build-pi.sh - build BoBOS for the Raspberry Pi Zero 2 W (ARM64).
#
#   bash ~/linuxos/pi/build-pi.sh
#
# The first run downloads and compiles BusyBox, MicroPython and TinyCC
# (takes a few minutes). Later runs only rebuild your own programs from
# ~/linuxos/src, so they are fast.
#
# Result: ~/linuxos/pi/boot/  = everything that goes on the SD card.
# Test it first in QEMU with:  bash ~/linuxos/pi/run-pi.sh
#
# The big idea: your PC is x86-64, the Pi is ARM64 (aarch64). Same C code,
# but it has to be compiled into ARM machine code. aarch64-linux-gnu-gcc is
# a "cross compiler": it runs on the PC but makes programs for the Pi.
set -e
LINUXOS="${LINUXOS:-$HOME/linuxos}"
PI="$LINUXOS/pi"
SRC="$LINUXOS/src"
BUILD="$PI/build"           # downloaded sources are compiled here
R="$PI/rootfs"              # the Pi's file system (like ../rootfs for the PC)
BOOT="$PI/boot"             # files for the SD card's boot partition
CC=aarch64-linux-gnu-gcc
SYSROOT=/usr/aarch64-linux-gnu
FW=https://raw.githubusercontent.com/raspberrypi/firmware/master/boot

mkdir -p "$BUILD" "$R" "$BOOT"

# If any command fails, say where instead of stopping silently
trap 'echo; echo "build-pi.sh stopped at line $LINENO (see the message above)."' ERR

# Downloads sometimes fail halfway ("gnutls_handshake failed", timeouts...).
# So every download tries up to 5 times, waiting a bit longer each time.
download() {   # download URL FILE
    for try in 1 2 3 4 5; do
        if command -v curl >/dev/null; then
            curl -s -f -L --retry 2 -o "$2.part" "$1" && mv "$2.part" "$2" && return 0
        else
            wget -q -O "$2.part" "$1" && mv "$2.part" "$2" && return 0
        fi
        echo "   download failed (try $try of 5), trying again..."
        sleep $((try * 3))
    done
    echo "   could not download $1 - check your internet connection and run me again"
    return 1
}

clone() {      # clone URL DIR  (git clone, with retries)
    [ -d "$2/.git" ] && return 0
    for try in 1 2 3 4 5; do
        git clone -q --depth 1 "$1" "$2" && return 0
        echo "   git clone failed (try $try of 5), trying again..."
        rm -rf -- "$2"
        sleep $((try * 3))
    done
    echo "   could not download $1 - check your internet connection and run me again"
    return 1
}

# ---- 1. tools (no apt update: the Spotify repo breaks it) ----
need=""
command -v $CC >/dev/null                  || need="$need gcc-aarch64-linux-gnu"
command -v qemu-system-aarch64 >/dev/null  || need="$need qemu-system-arm"
command -v git >/dev/null                  || need="$need git"
command -v cpio >/dev/null                 || need="$need cpio"
command -v bzip2 >/dev/null                || need="$need bzip2"
command -v fdtput >/dev/null               || need="$need device-tree-compiler"
if [ -n "$need" ]; then sudo apt install -y $need; fi

# ---- 2. the Raspberry Pi kernel and boot firmware ----
echo "== Pi kernel and firmware"
for f in kernel8.img bootcode.bin start.elf fixup.dat \
         bcm2710-rpi-zero-2-w.dtb bcm2710-rpi-zero-2.dtb bcm2710-rpi-3-b.dtb; do
    [ -s "$BOOT/$f" ] || { echo "   downloading $f"; download "$FW/$f" "$BOOT/$f"; }
done

# For QEMU only: on a real Pi 3 the serial port is used by Bluetooth. QEMU has no
# Bluetooth, so we make a copy of the hardware description without it.
cp "$BOOT/bcm2710-rpi-3-b.dtb" "$PI/qemu.dtb"
fdtput -r "$PI/qemu.dtb" /soc/serial@7e201000/bluetooth 2>/dev/null || true

# ---- 3. BusyBox (ls, cat, sh, ... in one program) ----
if [ ! -x "$BUILD/busybox/busybox" ]; then
    echo "== BusyBox (compiling, ~2 min)"
    clone https://github.com/mirror/busybox.git "$BUILD/busybox"
    cd "$BUILD/busybox"
    make defconfig >/dev/null 2>&1
    sed -i -e 's/^# CONFIG_STATIC is not set/CONFIG_STATIC=y/' \
           -e 's/^CONFIG_TC=y/# CONFIG_TC is not set/' \
           -e 's/^CONFIG_SHA1_HWACCEL=y/# CONFIG_SHA1_HWACCEL is not set/' \
           -e 's/^CONFIG_SHA256_HWACCEL=y/# CONFIG_SHA256_HWACCEL is not set/' \
           -e 's/^# CONFIG_BASH_IS_ASH is not set/CONFIG_BASH_IS_ASH=y/' \
           -e 's/^CONFIG_BASH_IS_NONE=y/# CONFIG_BASH_IS_NONE is not set/' .config
    make -j"$(nproc)" CROSS_COMPILE=aarch64-linux-gnu- >"$BUILD/busybox.log" 2>&1 \
        || { echo "BusyBox failed, see $BUILD/busybox.log"; exit 1; }
fi

# ---- 4. MicroPython (a small Python 3) ----
MPY="$BUILD/micropython/ports/unix/build-standard/micropython"
if [ ! -x "$MPY" ]; then
    echo "== MicroPython (compiling, ~2 min)"
    clone https://github.com/micropython/micropython.git "$BUILD/micropython"
    cd "$BUILD/micropython"
    make -C mpy-cross -j"$(nproc)" >"$BUILD/mpy-cross.log" 2>&1
    for try in 1 2 3; do make -C ports/unix submodules >/dev/null 2>&1 && break; sleep 5; done
    make -C ports/unix -j"$(nproc)" CROSS_COMPILE=aarch64-linux-gnu- LDFLAGS_EXTRA=-static \
        MICROPY_PY_FFI=0 MICROPY_PY_BTREE=0 MICROPY_PY_SSL=0 MICROPY_SSL_MBEDTLS=0 \
        >"$BUILD/micropython.log" 2>&1 \
        || { echo "MicroPython failed, see $BUILD/micropython.log"; exit 1; }
fi

# ---- 5. TinyCC (a C compiler that runs ON the Pi) ----
if [ ! -x "$BUILD/tinycc/tcc" ] || [ ! -f "$BUILD/tinycc/libtcc1.a" ]; then
    echo "== TinyCC (compiling, ~1 min)"
    clone https://github.com/TinyCC/tinycc.git "$BUILD/tinycc"
    cd "$BUILD/tinycc"
    ./configure --cpu=aarch64 --cc=$CC --extra-ldflags=-static --triplet=aarch64-linux-gnu \
        --prefix=/usr \
        --sysincludepaths=/usr/lib/aarch64-linux-gnu/tcc/include:/usr/include:/usr/include/aarch64-linux-gnu \
        --libpaths=/usr/lib/aarch64-linux-gnu/tcc:/usr/lib/aarch64-linux-gnu \
        --crtprefix=/usr/lib/aarch64-linux-gnu \
        --elfinterp=/lib/ld-linux-aarch64.so.1 >"$BUILD/tinycc.log" 2>&1
    gcc -DC2STR conftest.c -o c2str.exe            # helper that runs on the PC
    make -j"$(nproc)" tcc >>"$BUILD/tinycc.log" 2>&1
    # its runtime library must be ARM code too, so build it with the cross compiler
    make -C lib XCC=$CC XAR=aarch64-linux-gnu-ar >>"$BUILD/tinycc.log" 2>&1 || true
    [ -f libtcc1.a ] || { echo "TinyCC failed, see $BUILD/tinycc.log"; exit 1; }
fi

# ---- 6. the file system ----
echo "== BoBOS file system"
cd "$R"
mkdir -p bin sbin dev proc sys tmp root etc usr/bin usr/lib/aarch64-linux-gnu/tcc/include usr/include
[ -e lib ] || ln -s usr/lib lib                # /lib is the same as /usr/lib

cp "$BUILD/busybox/busybox" bin/busybox
# busybox.links lists every command BusyBox has (made on the PC, no need to run ARM code)
make -C "$BUILD/busybox" busybox.links >/dev/null 2>&1
for app in $(sed 's#.*/##' "$BUILD/busybox/busybox.links"); do
    [ "$app" = busybox ] && continue           # never a link to itself (ELOOP!)
    ln -sf busybox "bin/$app"                  # relative links, not host paths
done

# your programs, compiled for ARM
for f in "$SRC"/*.c; do
    name=$(basename "$f" .c)
    rm -f "bin/$name"                          # never write through a busybox symlink
    $CC -static -O2 -Wall -o "bin/$name" "$f"
done
# ---- saving files on the SD card ----
# The SD card is FAT32 (the Pi needs that to boot), but Linux can't keep its
# own kind of files (symlinks, permissions...) on FAT32. So on the first start
# BoBOS makes one big file on the card, bobos-disk.img, and formats it as a
# Linux file system (ext2). Every start it mounts that file and runs BoBOS
# from it ("switch_root"), so EVERY folder you make or change is saved.
mkdir -p etc sbin
date +%s > etc/bobos-build          # tells the disk when a newer BoBOS arrives

# stage 1: /init in RAM. Finds the card, prepares the disk, switches to it.
cat > init <<'STAGE1'
#!/bin/busybox sh
export PATH=/bin:/sbin
mount -t proc none /proc
mount -t sysfs none /sys
mount -t devtmpfs none /dev
exec 0</dev/console 1>/dev/console 2>/dev/console

try_disk() {
    mkdir -p /mnt/sd /newroot
    # the SD card driver needs a moment to find the card: wait up to 5 seconds
    for i in 1 2 3 4 5 6 7 8 9 10; do
        [ -b /dev/mmcblk0p1 ] && break
        sleep 0.5
    done
    mount -t vfat -o noatime /dev/mmcblk0p1 /mnt/sd 2>/dev/null || return 1

    IMG=/mnt/sd/bobos-disk.img
    if [ ! -f $IMG ]; then
        free_mb=$(( $(df -k /mnt/sd | awk 'NR==2 {print $4}') / 1024 ))
        size=$(( free_mb - 64 ))                  # leave some room on the card
        [ $size -gt 512 ] && size=512
        [ $size -lt 32 ] && return 1
        echo "  First start: making BoBOS's disk on the SD card ($size MB)."
        echo "  This takes a minute or two, only this once..."
        dd if=/dev/zero of=$IMG bs=1M count=$size 2>/dev/null
        losetup /dev/loop0 $IMG && mke2fs -q /dev/loop0
        losetup -d /dev/loop0
    fi
    mount -t ext2 -o loop,noatime $IMG /newroot || return 1

    # a new BoBOS build? copy the system (programs, libraries...) onto the disk.
    # Your own folders and files are not touched.
    if ! cmp -s /etc/bobos-build /newroot/etc/bobos-build; then
        echo "  Installing BoBOS onto the disk..."
        for d in bin sbin usr etc; do cp -a /$d /newroot/; done
        [ -e /newroot/lib ] || cp -a /lib /newroot/
        sync
    fi
    mkdir -p /newroot/proc /newroot/sys /newroot/dev /newroot/tmp \
             /newroot/mnt/sd /newroot/home /newroot/root
    # "sync" mode: every save goes straight to the card (safer if the power is cut)
    mount -o remount,sync /newroot
    mount -o move /mnt/sd /newroot/mnt/sd
    mount -o move /dev /newroot/dev
    umount /proc /sys
    exec switch_root /newroot /sbin/bobos-init
}

try_disk
# no card (or something failed): run BoBOS from RAM like before
echo "  [ !! ] No SD card disk: your files are only kept in RAM"
exec /sbin/bobos-init
STAGE1
chmod +x init

# stage 2: your normal init from src/init, with a few extra lines
sed -e 's#^mount -t devtmpfs none /dev$#mount -t devtmpfs none /dev 2>/dev/null#' \
    -e '/mount -t devtmpfs/a exec 0</dev/console 1>/dev/console 2>/dev/console\nmount -t tmpfs none /tmp' \
    -e '/^setsid cttyhack/i mkdir -p /home\ncd /home' \
    -e '/^poweroff/i sync\nmount -o remount,ro / 2>/dev/null' \
    "$SRC/init" > sbin/bobos-init
chmod +x sbin/bobos-init

# Python
cp "$MPY" bin/micropython
ln -sf micropython bin/python3
ln -sf micropython bin/python

# C compiler + the C library pieces it needs to build programs on the Pi
cp "$BUILD/tinycc/tcc" usr/bin/tcc
ln -sf ../usr/bin/tcc bin/tcc
ln -sf ../usr/bin/tcc bin/cc
cp "$BUILD/tinycc/libtcc1.a" "$BUILD/tinycc"/runmain.o "$BUILD/tinycc"/bt-*.o usr/lib/aarch64-linux-gnu/tcc/ 2>/dev/null || true
cp "$BUILD/tinycc"/include/*.h usr/lib/aarch64-linux-gnu/tcc/include/
for f in crt1.o crti.o crtn.o libc.so.6 libc_nonshared.a libm.so.6 libmvec.so.1; do
    cp "$SYSROOT/lib/$f" usr/lib/aarch64-linux-gnu/
done
cp "$SYSROOT/lib/ld-linux-aarch64.so.1" usr/lib/
cp "$SYSROOT/lib/ld-linux-aarch64.so.1" usr/lib/aarch64-linux-gnu/
# "linker scripts": tell tcc which real files make up -lc and -lm on the Pi
echo 'GROUP ( /usr/lib/aarch64-linux-gnu/libc.so.6 /usr/lib/aarch64-linux-gnu/libc_nonshared.a AS_NEEDED ( /lib/ld-linux-aarch64.so.1 ) )' > usr/lib/aarch64-linux-gnu/libc.so
echo 'GROUP ( /usr/lib/aarch64-linux-gnu/libm.so.6 AS_NEEDED ( /usr/lib/aarch64-linux-gnu/libmvec.so.1 ) )' > usr/lib/aarch64-linux-gnu/libm.so
cp -r "$SYSROOT"/include/. usr/include/

# ---- 7. pack it, and write the Pi's boot settings ----
(cd "$R" && find . | cpio -o -H newc --quiet | gzip) > "$BOOT/initramfs.gz"

cat > "$BOOT/config.txt" <<'CFG'
# BoBOS on Raspberry Pi Zero 2 W
arm_64bit=1
kernel=kernel8.img
initramfs initramfs.gz followkernel
enable_uart=1
disable_overscan=1
CFG
# HDMI screen (tty1) is the main console; serial on GPIO 14/15 also works
echo "console=serial0,115200 console=tty1 quiet loglevel=3" > "$BOOT/cmdline.txt"

echo
du -sh "$R" "$BOOT/initramfs.gz"
echo "Done!  Test in QEMU:   bash $PI/run-pi.sh"
echo "       Then copy everything in $BOOT to the SD card (see README in $PI)."
