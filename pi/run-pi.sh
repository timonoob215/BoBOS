#!/bin/bash
# run-pi.sh - test the Pi version of BoBOS in QEMU before writing an SD card.
#
# QEMU's "raspi3b" machine has almost the same chip as the Pi Zero 2 W
# (both are Cortex-A53, 64-bit ARM), so if it boots here it should boot there.
# To exit: Ctrl+A then X, or type `exit` in the BoBOS shell.
set -e
PI="${LINUXOS:-$HOME/linuxos}/pi"
BOOT="$PI/boot"
[ -f "$BOOT/initramfs.gz" ] || { echo "run build-pi.sh first"; exit 1; }

# A pretend SD card (a 256 MB file), so you can test that files survive a reboot.
# Like your real card: one FAT32 partition. Made only the first time.
# (The first boot is slow: BoBOS makes its disk file on the card.)
SD="$PI/sd-card.img"
if [ ! -f "$SD" ]; then
    echo "Making a pretend SD card: $SD"
    truncate -s 256M "$SD"                                  # QEMU wants a power-of-2 size
    echo 'start=2048, type=c' | /sbin/sfdisk -q "$SD"         # one FAT32 partition
    /sbin/mkfs.vfat -F 32 -n BOBOS --offset=2048 "$SD" $(( (256*1024*1024/512 - 2048) / 2 )) >/dev/null
fi

qemu-system-aarch64 -M raspi3b \
    -kernel "$BOOT/kernel8.img" \
    -dtb "$PI/qemu.dtb" \
    -initrd "$BOOT/initramfs.gz" \
    -append "console=ttyAMA1,115200 quiet loglevel=3" \
    -drive file="$SD",if=sd,format=raw \
    -nographic
