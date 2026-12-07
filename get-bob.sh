#!/bin/bash
# get-bob.sh: puts my BoBOS, BoBOS X and BoBSH folders on this computer
# (in your home folder), with the tools they need, and installs BoBSH.
# Run:  bash get-bob.sh        (again later = update the folders)
# Building BoBOS works best on Linux Mint / Ubuntu (it copies their programs).
set -e
U=https://github.com/timonoob215

# 1. The tools: git, a C compiler, Python, QEMU, ISO makers, tmux...
if command -v apt >/dev/null; then
  sudo apt install -y git gcc python3 python3-pil qemu-system-x86 xorriso mtools \
    grub-common grub-pc-bin grub-efi-amd64-bin tmux zstd file curl
elif command -v pacman >/dev/null; then
  sudo pacman -S --needed git gcc python python-pillow qemu-desktop libisoburn \
    mtools grub tmux zstd file curl
elif command -v dnf >/dev/null; then
  sudo dnf install -y git gcc glibc-static python3 python3-pillow qemu-system-x86 \
    xorriso mtools grub2-tools tmux zstd file curl
fi

# 2. The three folders from GitHub (already there: get what's new)
for r in BoBOS BoBOSX BoBSH; do
  if [ -d ~/$r/.git ]; then git -C ~/$r pull -q; else git clone -q $U/$r ~/$r; fi
  echo "~/$r ready"
done

# 3. BoBOS's and BoBOS X's base systems (big, so they're a separate download),
#    and this computer's own Linux kernel for them
for r in BoBOS BoBOSX; do
  [ -d ~/$r/rootfs/bin ] || curl -fL $U/BoBOS/releases/download/base/$r-rootfs.tar.gz | tar -xz -C ~/$r
  if [ ! -f ~/$r/vmlinuz ]; then
    K=/boot/vmlinuz-$(uname -r); [ -f "$K" ] || K=/boot/vmlinuz-linux
    sudo install -m 644 -o "$USER" "$K" ~/$r/vmlinuz
  fi
done

# 4. BoBSH, BoB's shell
cd ~/BoBSH && bash ./install.sh

echo
echo "All done! Try:  cd ~/BoBOS && bash ./run.sh        (BoBOS in QEMU)"
echo "                cd ~/BoBOSX/desktop && bash ./make-bobos-x.sh   (BoBOS X ISO)"
echo "                bobsh                              (BoB's shell)"
