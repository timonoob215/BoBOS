# BoBOS for Raspberry Pi Zero 2 W

The same BoBOS (myshell, edit, games, draw, bob, ...) built for the Pi's
64-bit ARM processor, with MicroPython (`python`) and TinyCC (`tcc`, `run`).

## 1. Build (on your Linux Mint)

    bash ~/linuxos/pi/build-pi.sh

The first time it downloads and compiles BusyBox, MicroPython and TinyCC
(a few minutes). After that it only recompiles your programs from
`~/linuxos/src`, so run it again whenever you change your code.

## 2. Test in QEMU

    bash ~/linuxos/pi/run-pi.sh

QEMU pretends to be a Raspberry Pi 3, which has almost the same chip.
Booting is slower than the PC version (QEMU has to translate ARM code).
Exit with `exit`, or Ctrl+A then X.

## 3. Put it on an SD card

1. Insert the SD card. In the **Disks** app, format it with one partition,
   type **FAT32** (all data on the card is erased).
2. Copy everything from `~/linuxos/pi/boot/` onto the card:

       cp ~/linuxos/pi/boot/* /media/$USER/<the card's name>/

3. Eject the card, put it in the Pi Zero 2 W and power it on.

## Screen and keyboard

* **HDMI** (mini-HDMI adapter) shows BoBOS.
* **Keyboard**: USB keyboard on the port marked **USB** (not PWR), with a
  micro-USB OTG adapter.
* **Serial** (optional): a USB-serial cable on GPIO 14/15 (pins 8 and 10)
  at 115200 baud also gets a console.

## Differences from the PC version

* `python` is **MicroPython**: normal Python 3 syntax and many modules
  (`math`, `json`, `random`, `time`, `os` ...), but not all of the big
  standard library.
* `bash` is BusyBox's shell in bash mode: scripts work, a few rare bash
  features don't.
* The Pi has 512 MB RAM.

## Everything is saved on the SD card

On the first start, BoBOS makes a big file on the card, `bobos-disk.img`
(up to 512 MB), and formats it as a Linux disk. This takes a minute or two,
only once. After that, BoBOS runs from that disk, so **every folder and file
you make anywhere is saved**: `mkdir /projects`, your code, your drawings...

* BoBOS starts in `/home`, but you can use any folder.
* Only `/tmp` is in RAM (it is emptied at every start), as on normal Linux.
* Type `exit` before unplugging the Pi. BoBOS also writes every save straight
  to the card, so a sudden power cut usually loses nothing.
* Updating BoBOS (copying new files from ~/linuxos/pi/boot/ to the card)
  only updates the programs: your folders and files stay.
* To start over completely, delete `bobos-disk.img` from the card on your PC.
* The card's own files (kernel8.img, config.txt...) are in `/mnt/sd`.
* `run-pi.sh` uses a pretend card, `~/linuxos/pi/sd-card.img`. Its first boot
  is slow (QEMU has to make the disk file). Delete it to start fresh.
