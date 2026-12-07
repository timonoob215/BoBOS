#!/bin/bash
set -e
cd "$(dirname "$(readlink -f "$0")")"   # work in the folder this script is in

# Build every program in src/ into rootfs/bin (name = filename without .c)
for f in src/*.c; do
  name=$(basename "$f" .c)
  rm -f "rootfs/bin/$name"        # never write through a busybox symlink
  gcc -static -O2 -Wall -o "rootfs/bin/$name" "$f"
done

# Python commands: src/NAME.py becomes the command NAME (like the .c files).
# Their shared helpers (src/lib) go to /usr/lib/bobos, and face.h too, so the
# Python commands draw the same BoB as the C ones.
for f in src/*.py; do
  [ -e "$f" ] || continue
  name=$(basename "$f" .py)
  rm -f "rootfs/bin/$name"
  install -m 755 "$f" "rootfs/bin/$name"
done
mkdir -p rootfs/usr/lib/bobos rootfs/usr/share/bobos
cp src/lib/* rootfs/usr/lib/bobos/
chmod 755 rootfs/usr/lib/bobos/*.sh rootfs/usr/lib/bobos/modprobe
cp src/face.h rootfs/usr/share/bobos/face.h

# Install my init
cp src/init rootfs/init
chmod +x rootfs/init

# Kernel "modules" are pieces of the kernel in their own files. They must come
# from the SAME kernel version as vmlinuz, so we copy them once from your
# Linux Mint (just like BoBOS X does):
#   e1000     the network card's driver
#   overlay   lets apt save programs on home.img (see src/init)
KVER=$(file -bL vmlinuz | sed -n 's/.*version \([^ ]*\).*/\1/p')
mkdir -p rootfs/lib/modules
for MOD in e1000 overlay; do
  [ -f rootfs/lib/modules/$MOD.ko ] && continue
  SRCMOD=$(find /lib/modules/"$KVER"/kernel -name "$MOD.ko*" 2>/dev/null | head -1)
  case "$SRCMOD" in
    "")    echo "Note: kernel module $MOD not found for kernel $KVER" ;;
    *.zst) command -v zstd >/dev/null || sudo apt install -y zstd
           zstd -q -d -c "$SRCMOD" > rootfs/lib/modules/$MOD.ko ;;
    *.xz)  xz -d -c "$SRCMOD" > rootfs/lib/modules/$MOD.ko ;;
    *)     cp "$SRCMOD" rootfs/lib/modules/$MOD.ko ;;
  esac
done

# Graphics drivers, so the screen FITS automatically: a driver talks to the
# graphics chip, asks the screen its real size (its "EDID") and switches to it,
# like Ubuntu does. src/init loads them in the order written in "order"
# (each one after the modules it needs, from "modinfo -F depends").
#   i915         Intel graphics (most laptops, like Dells)
#   bochs        QEMU's standard screen (testing the ISO in QEMU)
#   virtio-gpu   QEMU's other screen type
# (AMD and NVIDIA chips need big firmware files: not included.)
G=rootfs/lib/modules/gpu
if [ ! -f $G/order ]; then
  mkdir -p $G
  : > $G/order
  add_gpu() {
    local name=$1 file dep
    grep -qx "$name" $G/order && return 0
    file=$(find /lib/modules/"$KVER"/kernel -regex ".*/$(echo "$name" | sed 's/[-_]/[-_]/g')\.ko\(\.zst\|\.xz\)?" | head -1)
    [ -n "$file" ] || return 0          # built into the kernel (or not there)
    for dep in $(modinfo -F depends "$file" | tr ',' ' '); do add_gpu "$dep"; done
    case "$file" in
      *.zst) zstd -q -d -c "$file" > $G/$name.ko ;;
      *.xz)  xz -d -c "$file" > $G/$name.ko ;;
      *)     cp "$file" $G/$name.ko ;;
    esac
    echo "$name" >> $G/order
  }
  for m in i915 bochs virtio-gpu; do add_gpu $m; done
  echo "Graphics drivers: $(tr '\n' ' ' < $G/order)"
fi

# Network drivers for real PCs (WiFi chips, Ethernet ports, USB WiFi sticks,
# phones plugged in by USB) and Bluetooth. At start, the "drivers" command
# looks at the hardware and loads the right ones (src/drivers.py).
# (Added more? Delete rootfs/lib/modules/net and rootfs/lib/firmware, then
# run.sh copies them all again.) For each driver we write one line in "index":
#   name <TAB> drivers it needs first <TAB> the hardware it is for ("aliases")
# Most WiFi chips also need a "firmware" file; "drivers get" downloads it.
N=rootfs/lib/modules/net
mkdir -p $N
K=/lib/modules/"$KVER"/kernel
add_net() {                         # add one driver file (and what it needs)
    local file=$1 name dep
    name=$(basename "$file"); name=${name%%.ko*}; name=${name//-/_}
    grep -q "^$name	" $N/index 2>/dev/null && return 0
    for dep in $(modinfo -F depends "$file" | tr ',' ' '); do
      local f=$(find $K -regex ".*/$(echo "$dep" | sed 's/[-_]/[-_]/g')\.ko\(\.zst\|\.xz\)?" | head -1)
      [ -n "$f" ] && add_net "$f"
    done
    case "$file" in
      *.zst) zstd -q -d -c "$file" > $N/$name.ko ;;
      *.xz)  xz -d -c "$file" > $N/$name.ko ;;
      *)     cp "$file" $N/$name.ko ;;
    esac
    printf '%s\t%s\t%s\n' "$name" "$(modinfo -F depends "$file" | tr '-' '_')" \
      "$(modinfo -F alias "$file" | tr '\n' ' ')" >> $N/index
}
if [ ! -f $N/index ]; then
  : > $N/index
  echo "Copying network drivers (once, takes a minute)..."
  #   WiFi:      Intel, Realtek, Atheros/Qualcomm, MediaTek, Broadcom, and
  #              Ralink/Marvell/ZyDAS/Intersil (lots of USB WiFi sticks)
  #   Ethernet:  Intel, Realtek, Broadcom, Atheros, Marvell, NVIDIA, AMD,
  #              Aquantia (fast ones), JMicron: the ones PCs and laptops have
  #              (not the big server cards)
  #   usb:       USB Ethernet adapters and phones ("USB tethering")
  #   virtio_net: the network card of other virtual machines (VirtualBox, KVM...;
  #              Ubuntu's kernel has it built in, then there's no file to copy)
  for d in wireless/intel/iwlwifi wireless/realtek wireless/ath/ath9k \
           wireless/ath/ath10k wireless/ath/ath11k wireless/ath/ath12k wireless/ath/carl9170 \
           wireless/mediatek/mt76 wireless/mediatek/mt7601u wireless/broadcom \
           wireless/ralink wireless/marvell wireless/zydas wireless/intersil \
           ethernet/intel/e1000 ethernet/intel/igb ethernet/intel/igc ethernet/realtek \
           ethernet/broadcom/tg3.ko ethernet/broadcom/b44.ko ethernet/atheros \
           ethernet/marvell/sky2.ko ethernet/marvell/skge.ko ethernet/nvidia \
           ethernet/amd/pcnet32.ko ethernet/aquantia ethernet/jme.ko \
           usb virtio_net; do
    for f in $(find $K/drivers/net/$d* -name "*.ko*" 2>/dev/null); do add_net "$f"; done
  done
  # Bluetooth chips (the "bt" command uses them): btusb + the chip makers' parts
  for f in $(find $K/drivers/bluetooth -name "*.ko*" 2>/dev/null); do add_net "$f"; done
  echo "Network drivers: $(wc -l < $N/index) files, $(du -sh $N | cut -f1)"
fi
# The encryption WiFi passwords use: ccm (WPA2), cmac (WPA3, protected
# management frames), michael_mic (old WPA/TKIP routers). The WiFi driver asks
# for them when it joins a network with a password ("crypto-ccm"), and our
# modprobe finds them here. (Before, they were only in lib/modules/wifi for
# practice WiFi, so real WiFi only worked after starting practice WiFi.)
for c in ccm cmac michael_mic; do
  for f in $(find $K/crypto -name "$c.ko*" 2>/dev/null); do add_net "$f"; done
done

# Firmware for those drivers, so WiFi works offline. Each driver lists the
# firmware files it may ask for ("modinfo -F firmware"); we copy those from
# your Mint's /lib/firmware. Intel keeps many old versions of each file: we
# take only the newest one the driver accepts. "owners" says which driver
# uses each file, so an installed BoBOS can delete the ones it doesn't need.
FW=rootfs/lib/firmware
if [ ! -f $FW/owners ]; then
  mkdir -p $FW
  cp /lib/firmware/regulatory.db* $FW/ 2>/dev/null || true   # WiFi radio rules per country
  python3 - "${FWSRC:-/lib/firmware}" $FW $N <<'EOF'
import glob, os, re, shutil, subprocess, sys
src, out, mods = sys.argv[1:4]
owners = {}                                   # file -> drivers that use it
for ko in sorted(glob.glob(mods + "/*.ko")):
    mod = os.path.basename(ko)[:-3]
    names = subprocess.run(["modinfo", "-F", "firmware", ko], capture_output=True,
                           text=True).stdout.split()
    for name in names:
        hits = []
        for ext in ("", ".zst", ".xz"):          # Ubuntu packs them with zstd
            hits += glob.glob(os.path.join(src, name + ext))
        m = re.match(r"(.*-)(\d+)(\.ucode)$", name)
        if not hits and m:                       # newest version <= the one asked for
            best = None
            for f in glob.glob(os.path.join(src, m.group(1) + "*" + m.group(3) + "*")):
                n = re.match(re.escape(os.path.join(src, m.group(1))) + r"(\d+)", f)
                if n and int(n.group(1)) <= int(m.group(2)) and (not best or int(n.group(1)) > best[0]):
                    best = (int(n.group(1)), f)
            hits = [best[1]] if best else []
            hits += glob.glob(os.path.join(src, m.group(1)[:-1] + ".pnvm*"))
        for f in hits:
            if os.path.isfile(f):
                rel = os.path.relpath(f, src)
                owners.setdefault(rel, set()).add(mod)
for rel in owners:
    dst = os.path.join(out, rel)
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copyfile(os.path.join(src, rel), dst)   # follows links: a real file
with open(os.path.join(out, "owners"), "w") as f:
    for rel in sorted(owners):
        f.write(rel + "\t" + ",".join(sorted(owners[rel])) + "\n")
size = sum(os.path.getsize(os.path.join(out, r)) for r in owners)
print("Firmware: %d files, %.0f MB" % (len(owners), size / 1e6))
EOF
fi

# Sound: the drivers for sound cards, plus aplay (plays sounds) and amixer
# (volume), which come with Linux Mint. BoB's sounds and music (bobsound,
# bobmusic, the games) use aplay. src/init loads the drivers in "order"
# (each one after the ones it needs) and turns the volume up.
#   snd-hda-codec-*   the sound chips of almost every PC (Realtek...), HDMI sound
#   snd-hda-intel     the part that talks to them (also QEMU's pretend card)
#   snd-usb-audio     USB headsets and speakers
# (Delete rootfs/lib/modules/sound to copy them again after a kernel change.)
S=rootfs/lib/modules/sound
if [ ! -f $S/order ]; then
  mkdir -p $S
  : > $S/order
  add_snd() {
    local name=$1 file dep
    name=${name//-/_}
    grep -qx "$name" $S/order && return 0
    file=$(find /lib/modules/"$KVER"/kernel -regex ".*/$(echo "$name" | sed 's/[-_]/[-_]/g')\.ko\(\.zst\|\.xz\)?" | head -1)
    [ -n "$file" ] || return 0          # built into the kernel (or not there)
    for dep in $(modinfo -F depends "$file" | tr ',' ' '); do add_snd "$dep"; done
    case "$file" in
      *.zst) zstd -q -d -c "$file" > $S/$name.ko ;;
      *.xz)  xz -d -c "$file" > $S/$name.ko ;;
      *)     cp "$file" $S/$name.ko ;;
    esac
    echo "$name" >> $S/order
  }
  # the chip drivers first, so they're ready when snd-hda-intel looks for chips
  for m in snd-hda-codec-generic snd-hda-codec-realtek snd-hda-codec-hdmi \
           snd-hda-codec-conexant snd-hda-codec-idt snd-hda-codec-cirrus \
           snd-usb-audio snd-hda-intel; do add_snd $m; done
  echo "Sound drivers: $(wc -l < $S/order) files"
fi
# Mouse and touchpad: so bobweb can show a mouse pointer on BoBOS's screen
# (it reads /dev/input/mice). src/init loads them in "order", like sound.
#   mousedev            makes /dev/input/mice (all mice and touchpads together)
#   psmouse             touchpads and mice of most laptops (PS/2 style)
#   i2c-hid-acpi        newer laptops' touchpads (newer Dells too), which talk
#     + hid-multitouch  over "I2C"; intel-lpss-pci and i2c-designware-* are
#     + intel-lpss...   the I2C parts of the PC they're connected to
#   usbhid, hid-generic USB mice
#   evdev               makes /dev/input/eventN, where bobweb reads them
# Checked every time (quick): drivers already in "order" are skipped.
# (Delete rootfs/lib/modules/mouse to copy them again after a kernel change.)
MO=rootfs/lib/modules/mouse
mkdir -p $MO
touch $MO/order
add_mouse() {
  local name=$1 file dep
  name=${name//-/_}
  grep -qx "$name" $MO/order && return 0
  file=$(find /lib/modules/"$KVER"/kernel -regex ".*/$(echo "$name" | sed 's/[-_]/[-_]/g')\.ko\(\.zst\|\.xz\)?" | head -1)
  [ -n "$file" ] || return 0          # built into the kernel (or not there)
  for dep in $(modinfo -F depends "$file" | tr ',' ' '); do add_mouse "$dep"; done
  case "$file" in
    *.zst) zstd -q -d -c "$file" > $MO/$name.ko ;;
    *.xz)  xz -d -c "$file" > $MO/$name.ko ;;
    *)     cp "$file" $MO/$name.ko ;;
  esac
  echo "$name" >> $MO/order
}
# the PC's I2C parts first (Intel and AMD), then the touchpad drivers that use them
for f in $(find /lib/modules/"$KVER"/kernel/drivers/pinctrl/intel \
                /lib/modules/"$KVER"/kernel/drivers/pinctrl/pinctrl-amd* -name "*.ko*" 2>/dev/null); do
  n=$(basename "$f"); add_mouse "${n%%.ko*}"
done
#   idma64: Intel's I2C helper; i2c-i801 + rmi-smbus: "SMBus" Synaptics touchpads
for m in evdev idma64 intel-lpss-pci intel-lpss-acpi i2c-designware-platform i2c-designware-pci \
         i2c-i801 rmi-core rmi-smbus mousedev psmouse usbhid hid-generic hid-multitouch \
         i2c-hid i2c-hid-acpi; do
  add_mouse $m
done
echo "Mouse drivers: $(wc -l < $MO/order) files"

for T in /usr/bin/aplay /usr/bin/amixer; do
  [ -e "$T" ] || { echo "Note: $T missing (sudo apt install alsa-utils): no sound"; continue; }
  [ -e rootfs$T ] && continue
  mkdir -p rootfs/usr/bin rootfs/usr/lib/x86_64-linux-gnu
  cp -L "$T" rootfs$T
  ldd "$T" | grep -o '/[^ ]*' | while read -r L; do
    [ -e "$L" ] && cp -L "$L" rootfs/usr/lib/x86_64-linux-gnu/ 2>/dev/null
  done
done
# ALSA's settings (how to reach each kind of card). Only the basic ones: Mint's
# extra ones send sound to PipeWire/PulseAudio, which BoBOS doesn't have.
if [ ! -f rootfs/usr/share/alsa/ctl/default.conf ] && [ -f /usr/share/alsa/alsa.conf ]; then
  mkdir -p rootfs/usr/share/alsa
  cp /usr/share/alsa/alsa.conf rootfs/usr/share/alsa/
  for d in cards ctl pcm; do
    [ -d /usr/share/alsa/$d ] && cp -r /usr/share/alsa/$d rootfs/usr/share/alsa/
  done
fi

# ALSA mixes sounds together (bobmusic + a game's effects at once) through
# shared memory that belongs to the group "audio": BoBOS needs that group
mkdir -p rootfs/etc
grep -q '^audio:' rootfs/etc/group 2>/dev/null || echo 'audio:x:29:root' >> rootfs/etc/group

# Disk tools for bobos-install and partitions (they come with Linux Mint):
# sfdisk makes the partitions, mkfs.fat and mkfs.ext4 format them, e2fsck +
# resize2fs resize Linux (ext4) partitions, ntfsresize resizes Windows ones
# (package ntfs-3g). They need their libraries (ldd lists them), like the
# WiFi tools in addwifi.sh.
mkdir -p rootfs/usr/sbin rootfs/usr/lib/x86_64-linux-gnu
for T in sfdisk mkfs.fat mkfs.ext4 e2fsck resize2fs ntfsresize; do
  SRC=$(PATH=/usr/sbin:/sbin:/usr/bin:/bin command -v $T)   # where Mint keeps it
  if [ -z "$SRC" ]; then
    case $T in
      ntfsresize) echo "Note: ntfsresize missing (partitions can't resize Windows): sudo apt install ntfs-3g" ;;
      *) echo "Note: $T missing (bobos-install / partitions need it)" ;;
    esac
    continue
  fi
  [ -e rootfs/usr/sbin/$T ] && continue
  cp -L "$SRC" rootfs/usr/sbin/$T
  ldd "$SRC" | grep -o '/[^ ]*' | while read -r L; do
    [ -e "$L" ] && cp -L "$L" rootfs/usr/lib/x86_64-linux-gnu/ 2>/dev/null
  done
done

# tmux: on a real screen BoBOS's shell runs inside it, so you can scroll back
# with Shift+PgUp (Linux's own screen forgets what scrolls off the top; see
# src/lib/tmux.conf and src/init). It comes from Mint (sudo apt install tmux),
# with its libraries and its "terminfo" files: descriptions of terminals, so it
# knows how to talk to the screen (linux) and what it pretends to be (tmux-256color).
command -v tmux >/dev/null || sudo apt install -y tmux
if command -v tmux >/dev/null; then
  cp -L "$(command -v tmux)" rootfs/usr/bin/tmux
  ldd "$(command -v tmux)" | grep -o '/[^ ]*' | while read -r L; do
    [ -e "$L" ] && cp -L "$L" rootfs/usr/lib/x86_64-linux-gnu/ 2>/dev/null
  done
  # tmux also wants a UTF-8 "locale" (language settings): C.UTF-8 is the tiny
  # one that comes with Mint (letters only, no translations)
  if [ -d /usr/lib/locale/C.utf8 ]; then
    mkdir -p rootfs/usr/lib/locale
    cp -r /usr/lib/locale/C.utf8 rootfs/usr/lib/locale/
  fi
  for t in l/linux t/tmux t/tmux-256color s/screen s/screen-256color x/xterm x/xterm-256color; do
    for d in /usr/share/terminfo /lib/terminfo /etc/terminfo; do
      if [ -e "$d/$t" ]; then
        mkdir -p "rootfs/usr/share/terminfo/${t%/*}"
        cp -L "$d/$t" "rootfs/usr/share/terminfo/$t"
        break
      fi
    done
  done
else
  echo "Note: tmux missing (no scrolling back on a real screen): sudo apt install tmux"
fi

# Screen fonts for the "font" command (only used on a real screen, like the
# USB stick). They come with Linux Mint (package console-setup-linux).
mkdir -p rootfs/usr/share/consolefonts
for F in Terminus16 TerminusBold16 VGA16 Fixed16 VGA8 Terminus12x6 Terminus24x12 Terminus32x16; do
  cp /usr/share/consolefonts/FullGreek-$F.psf.gz rootfs/usr/share/consolefonts/ 2>/dev/null || \
    echo "Note: font FullGreek-$F not found (sudo apt install console-setup-linux)"
done

# YOUR terminal's font and colours for BoBOS's own screen (USB stick /
# installed): make-font.py asks Mint which font your terminal uses and turns it
# into console fonts (BoBOS-Terminal16/24/32). Made every time, so if you
# change your terminal's font, BoBOS follows. ("font" in BoBOS to pick another.)
python3 -c "import PIL" 2>/dev/null || sudo apt install -y python3-pil
python3 make-font.py rootfs/usr/share/consolefonts || echo "Note: couldn't make your terminal's font (BoBOS uses its normal one)"

# apt (src/apt.py) unpacks Ubuntu packages with the zstd library
cp -L /usr/lib/x86_64-linux-gnu/libzstd.so.1 rootfs/usr/lib/x86_64-linux-gnu/ 2>/dev/null || true

# Secure websites (https) are checked against your PC's list of trusted
# certificate authorities: ask, web and wget need it
mkdir -p rootfs/etc/ssl/certs
cp /etc/ssl/certs/ca-certificates.crt rootfs/etc/ssl/certs/ 2>/dev/null || true

# home.img: a small disk for /root, so your files and settings (like the
# BoB AI key) are still there after you turn BoBOS off. Made once.
if [ ! -f home.img ]; then
  truncate -s 256M home.img
  /sbin/mkfs.ext4 -q -F -L bobos-home home.img
  echo "Made home.img (your saved /root folder)"
fi

# Pack the root filesystem and boot it
#   -smp 2                  2 processor cores (CPUS=4 ./run.sh for more)
#   -nic user,model=e1000   a network card that uses your PC's internet
#   -drive ... rootfs.img   BoBOS itself, as a disk (/dev/vda). Files are read
#                           from it only when needed, so they don't fill the RAM.
#                           snapshot=on: changes made while BoBOS runs are thrown
#                           away at power off, so rootfs.img stays clean.
#   -drive ... home.img     the saved /root folder (BoBOS sees it as /dev/vdb)
#   root=/dev/vda           tells the kernel to start from that disk (no initramfs)
#   TERM=xterm-256color     BoBOS shows up in your Mint terminal, which has all
#                           the colours (on a real screen it's "linux", fewer)
# mkfs.ext4 -d copies the rootfs folder into a new disk image (no sudo needed).
# Size: what the files need plus 25% and 32 MB of free space.
SIZE_MB=$(( $(du -sm rootfs | cut -f1) * 5 / 4 + 32 ))
rm -f rootfs.img
truncate -s ${SIZE_MB}M rootfs.img
/sbin/mkfs.ext4 -q -F -L bobos-root -d rootfs rootfs.img
rm -f initramfs.gz                       # the old way (everything in RAM)
[ "$BUILD_ONLY" = 1 ] && exit 0          # make-deb.sh only needs the files, not QEMU

# A pretend sound card for BoBOS (an Intel HDA, the most common kind) that
# plays on your Mint's speakers. We use the first sound system this QEMU
# knows: PipeWire (Mint's), PulseAudio, or ALSA. SOUND=0 ./run.sh = no sound.
AUDIO=""
if [ "${SOUND:-1}" != 0 ]; then
  KNOWN=$(qemu-system-x86_64 -audiodev help 2>/dev/null)
  for B in pipewire pa alsa; do
    if echo "$KNOWN" | grep -qx "$B"; then
      AUDIO="-audiodev $B,id=snd0 -device intel-hda -device hda-duplex,audiodev=snd0"
      break
    fi
  done
  [ -n "$AUDIO" ] || echo "Note: this QEMU can't play sound (no PipeWire/PulseAudio/ALSA)"
fi

# Speed: with KVM, QEMU runs BoBOS directly on your processor (many times
# faster than pretending to be one). Mint allows it when /dev/kvm is yours to
# use; if not, it still works, just slower. (To allow it:
#   sudo usermod -aG kvm $USER   then log out and in.)
ACCEL=""
if [ -w /dev/kvm ]; then
  ACCEL="-enable-kvm -cpu host"
else
  echo "Note: no KVM (/dev/kvm), so BoBOS runs slower. Fix: sudo usermod -aG kvm \$USER, then log out and in"
fi

qemu-system-x86_64 -kernel vmlinuz \
  -append "root=/dev/vda rw init=/init console=ttyS0 quiet TERM=xterm-256color" -nographic -m "${MEM:-1G}" \
  $ACCEL -smp "${CPUS:-2}" \
  -nic user,model=e1000 $AUDIO \
  -drive file=rootfs.img,format=raw,if=virtio,snapshot=on \
  -drive file=home.img,format=raw,if=virtio
