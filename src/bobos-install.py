#!/bin/python3
# bobos-install - install BoBOS on a PC (start BoBOS from the USB stick first).
#
#   bobos-install          install BoBOS: on a whole disk (ERASES all of it),
#                          or in one partition (only that one is erased: Windows
#                          or Mint on the other partitions stay)
#   bobos-install grub     repair the boot menu of an installed BoBOS (for
#                          example after Windows or another Linux replaced it)
#
# WHOLE DISK:
#   1. Makes three "partitions" (parts of the disk) with sfdisk, GPT style:
#        1. BIOS-BOOT (1 MB): where GRUB lives on old PCs (BIOS / "Legacy")
#        2. EFI  (512 MB, FAT32): what new PCs (UEFI) start: GRUB's EFI program
#        3. BOBOS-ROOT (the rest, ext4): BoBOS itself, the kernel, your files
#   2. Formats them, copies BoBOS from the USB stick onto BOBOS-ROOT.
#   3. Installs GRUB (the boot menu) TWICE: for BIOS PCs and for UEFI PCs, so
#      the disk starts either way. GRUB's EFI program goes in EFI/BOOT/BOOTX64.EFI,
#      the file every UEFI PC starts by itself.
#
# ONE PARTITION (make one first with "partitions", 4 GB or more):
#   1. Formats only that partition (ext4, named BOBOS-ROOT) and copies BoBOS there.
#   2. New PCs (UEFI): uses the disk's EFI partition (the one Windows uses too):
#      GRUB goes in EFI/BoBOS/ (next to EFI/Microsoft/, nothing of Windows is
#      changed), and efibootmgr adds "BoBOS" to the PC's list of things to start
#      (its "NVRAM"), first. Old PCs (BIOS): GRUB goes in the disk's first sector.
#   3. GRUB's menu also has Windows and Linux Mint/Ubuntu if they're on this PC.
#
# GRUB's menu (boot/grub/grub.cfg) starts the kernel with "bobos.installed":
# the starter system (initrd) then finds the partition that has
# /etc/bobos-installed and starts BoBOS from it.
# Everything you do is then saved, like on a normal computer.
import json
import os
import subprocess
import sys
import time

sys.path.insert(0, "/usr/lib/bobos")
from bobface import B, D, G, N, NO, OK, R, Y, show, ask_line

USB = "/mnt/usb"            # the USB stick (the starter system puts it here)
TARGET = "/mnt/target"      # where we mount the new BoBOS partition
EFI = "/mnt/efi"            # and the EFI partition
SKIP = {"proc", "sys", "dev", "run", "tmp", "mnt"}   # made empty on the disk
BIOS_BOOT = "21686148-6449-6E6F-744E-656564454649"  # the "BIOS boot" partition type
ESP = "C12A7328-F81F-11D2-BA4B-00A0C93EC93B"        # the "EFI system partition" type
LINUX = "0FC63DAF-8483-4772-8E79-3D69D8477DE4"      # a Linux partition
MIN_GB = 4                                          # the smallest partition BoBOS fits in


def run(cmd, **kw):
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, **kw)
    if r.returncode != 0:
        raise RuntimeError("%s failed: %s" % (cmd[0], r.stdout.decode(errors="replace").strip()))
    return r.stdout.decode(errors="replace")


def mounted_at(where):
    """the device mounted at a folder (or None)"""
    for line in open("/proc/mounts"):
        dev, at = line.split()[:2]
        if at == where:
            return dev
    return None


def mounted_devs():
    out = set()
    for line in open("/proc/mounts"):
        out.add(line.split()[0])
    try:
        for line in open("/proc/swaps").readlines()[1:]:
            out.add(line.split()[0])
    except OSError:
        pass
    return out


def disk_of(dev):
    """/dev/sda3 -> sda, /dev/nvme0n1p3 -> nvme0n1 (the whole disk a partition is on)"""
    name = os.path.basename(dev)
    for disk in os.listdir("/sys/block"):
        if name == disk or (name.startswith(disk) and os.path.exists("/sys/block/%s/%s" % (disk, name))):
            return disk
    return None


def uefi():
    """Did this PC start in UEFI mode (new PCs) or BIOS mode (old PCs, "Legacy")?"""
    return os.path.isdir("/sys/firmware/efi")


def size_text(nbytes):
    return ("%.0f GB" % (nbytes / 1e9)) if nbytes >= 1e9 else ("%.0f MB" % (nbytes / 1e6))


def disks():
    """[(name, size in GB, model)] of disks we could install to."""
    out = []
    # never offer to erase the USB stick. On a Ventoy stick, /mnt/usb is the
    # ISO file (a "loop" disk) and the stick itself is at /mnt/ventoy.
    skip = set()
    for where in (USB, "/mnt/ventoy"):
        dev = mounted_at(where)
        if dev and disk_of(dev):
            skip.add(disk_of(dev))
    for d in sorted(os.listdir("/sys/block")):
        if d.startswith(("loop", "ram", "sr", "zram", "fd")) or d in skip:
            continue
        try:
            size = int(open("/sys/block/%s/size" % d).read()) * 512 / 1e9
        except (OSError, ValueError):
            continue
        if size < 2:
            continue
        model = ""
        for f in ("device/model", "device/name"):
            try:
                model = open("/sys/block/%s/%s" % (d, f)).read().strip()
                break
            except OSError:
                pass
        out.append((d, size, model))
    return out


def table(disk):
    """the disk's partitions (sfdisk --json): {"label": "gpt"/"dos", "partitions": [...]}"""
    r = subprocess.run(["sfdisk", "--json", "/dev/" + disk], stdout=subprocess.PIPE,
                       stderr=subprocess.DEVNULL, text=True)
    if r.returncode != 0:
        return {"label": None, "partitions": []}
    return json.loads(r.stdout)["partitiontable"]


def part(disk, n):
    """Name of partition n: sda -> sda1, nvme0n1 -> nvme0n1p1, mmcblk0 -> mmcblk0p1."""
    return "/dev/%s%s%d" % (disk, "p" if disk[-1].isdigit() else "", n)


def part_number(dev, disk):
    return dev[len("/dev/" + disk):].lstrip("p")


def probe(dev):
    """A partition's name ("label"), unique number (UUID) and kind, read straight
    from the disk (no extra program needed): {"LABEL": ..., "UUID": ..., "TYPE": ...}"""
    try:
        with open(dev, "rb") as f:
            head = f.read(4096)
    except OSError:
        return {}
    # ext4: its "superblock" starts at byte 1024; 0xEF53 at +56 says "I'm ext2/3/4"
    sb = head[1024:2048]
    if len(sb) >= 136 and sb[56:58] == b"\x53\xef":
        u = sb[104:120].hex()
        return {"TYPE": "ext4", "LABEL": sb[120:136].split(b"\0")[0].decode(errors="replace"),
                "UUID": "%s-%s-%s-%s-%s" % (u[:8], u[8:12], u[12:16], u[16:20], u[20:])}
    # FAT32: "FAT32" at byte 82, the name at byte 71 (11 letters, space-padded)
    if head[82:87] == b"FAT32":
        return {"TYPE": "vfat", "LABEL": head[71:82].decode(errors="replace").strip()}
    if head[3:11] == b"NTFS    ":
        return {"TYPE": "ntfs", "LABEL": ""}
    if head[4086:4096] in (b"SWAPSPACE2", b"SWAP-SPACE"):
        return {"TYPE": "swap", "LABEL": ""}
    return {}


def blkid():
    """{device: probe(device)} for every partition of every disk"""
    found = {}
    for name in sorted(os.listdir("/sys/class/block")):
        if os.path.exists("/sys/class/block/%s/partition" % name):
            found["/dev/" + name] = probe("/dev/" + name)
    return found


def words(p):
    """a partition, for a person: "Windows (NTFS)", "Linux (ext4) "DATA""..."""
    info = probe(p["node"])
    t = p.get("type", "").upper()
    name = (' "%s"' % info["LABEL"]) if info.get("LABEL") else ""
    if t in (ESP, "EF"):
        return "EFI (starts the PC)" + name
    if t == BIOS_BOOT:
        return "BIOS boot (GRUB)"
    if info.get("TYPE") == "ntfs":
        return "Windows (NTFS)"
    if info.get("TYPE") == "ext4":
        return ("BoBOS" if info.get("LABEL") == "BOBOS-ROOT" else "Linux (ext4)") + name
    if info.get("TYPE") == "vfat":
        return "FAT32" + name
    if info.get("TYPE") == "swap":
        return "swap"
    return "empty / unknown"


def find_esp(disk):
    """the disk's EFI partition (by its type), or None"""
    for p in table(disk).get("partitions", []):
        if p.get("type", "").upper() in (ESP, "EF"):
            return p["node"]
    return None


# ---------- GRUB ----------
def grub_menu(root_uuid):
    """GRUB's menu: it finds BoBOS's partition by its UUID (its unique number).
    The Windows, Mint, EndeavourOS and BoBOS X entries only appear if GRUB finds
    them when it starts."""
    entry = '''menuentry "%s" {
    %slinux /boot/vmlinuz bobos.installed console=tty0 quiet%s
    initrd /boot/initrd.gz
}
'''
    others = '''
# Other systems on this PC (GRUB looks for them each time it starts)
insmod fat
insmod ntfs
insmod chain
if [ "$grub_platform" = "efi" ]; then
    if search --no-floppy --file --set=winesp /EFI/Microsoft/Boot/bootmgfw.efi; then
        menuentry "Windows" {
            search --no-floppy --file --set=root /EFI/Microsoft/Boot/bootmgfw.efi
            chainloader /EFI/Microsoft/Boot/bootmgfw.efi
        }
    fi
    if search --no-floppy --file --set=mintesp /EFI/ubuntu/shimx64.efi; then
        menuentry "Linux Mint / Ubuntu" {
            search --no-floppy --file --set=root /EFI/ubuntu/shimx64.efi
            chainloader /EFI/ubuntu/shimx64.efi
        }
    elif search --no-floppy --file --set=mintesp /EFI/ubuntu/grubx64.efi; then
        menuentry "Linux Mint / Ubuntu" {
            search --no-floppy --file --set=root /EFI/ubuntu/grubx64.efi
            chainloader /EFI/ubuntu/grubx64.efi
        }
    fi
    # EndeavourOS (or Arch): with its own GRUB, or with systemd-boot (EndeavourOS's
    # usual boot menu; its kernels are on the EFI partition, GRUB can't start them itself)
    if search --no-floppy --file --set=eosesp /EFI/endeavouros/grubx64.efi; then
        menuentry "EndeavourOS" {
            search --no-floppy --file --set=root /EFI/endeavouros/grubx64.efi
            chainloader /EFI/endeavouros/grubx64.efi
        }
    fi
    if search --no-floppy --file --set=sdbesp /EFI/systemd/systemd-bootx64.efi; then
        menuentry "EndeavourOS / Arch (systemd-boot)" {
            search --no-floppy --file --set=root /EFI/systemd/systemd-bootx64.efi
            chainloader /EFI/systemd/systemd-bootx64.efi
        }
    fi
    # BoBOS X (its installer calls its boot menu "BoBOS-X")
    if search --no-floppy --file --set=bxesp /EFI/BoBOS-X/grubx64.efi; then
        menuentry "BoBOS X" {
            search --no-floppy --file --set=root /EFI/BoBOS-X/grubx64.efi
            chainloader /EFI/BoBOS-X/grubx64.efi
        }
    fi
else
    insmod ntldr
    if search --no-floppy --file --set=winroot /bootmgr; then
        menuentry "Windows" {
            search --no-floppy --file --set=root /bootmgr
            ntldr /bootmgr
        }
    fi
fi
'''
    return ('''# BoBOS's boot menu (written by bobos-install; "bobos-install grub" writes it again)
insmod part_gpt
insmod part_msdos
insmod ext2
insmod all_video
insmod gfxterm
search --no-floppy --fs-uuid %s --set=root
# the screen's best size (it asks the screen), kept for BoBOS
set gfxmode=auto
if loadfont unicode; then
    terminal_output gfxterm
fi
set gfxpayload=keep
set timeout=5
set default=0
''' % root_uuid
            + entry % ("BoBOS", "", "")
            + entry % ("BoBOS (Dell / laptop keyboard fix)", "",
                       " i8042.reset=1 i8042.nomux=1 i8042.nopnp=1 i8042.noloop=1")
            + entry % ("BoBOS (text mode, if the screen stays black)", "set gfxpayload=text\n    ", "")
            + others)


def mount_efivars():
    """the PC's boot list (NVRAM) is in /sys/firmware/efi/efivars (efibootmgr
    and grub-install read and write it there)"""
    v = "/sys/firmware/efi/efivars"
    if os.path.isdir(v) and not os.listdir(v):
        subprocess.run(["mount", "-t", "efivarfs", "efivarfs", v], stderr=subprocess.DEVNULL)


def install_grub(disk, root_dev, efi_dev, target, whole):
    """Install GRUB and write its menu. whole = BoBOS has the disk to itself:
    then GRUB goes in for BIOS AND UEFI, at the "removable" place. In a
    partition next to other systems: only the mode this PC uses, in its own
    folder (EFI/BoBOS), added to the PC's boot list. Returns what worked."""
    worked = []
    boot = target + "/boot"
    if efi_dev and (whole or uefi()):
        os.makedirs(EFI, exist_ok=True)
        # FAT's usual character set (iso8859-1) is a separate driver; cp437 is built in
        run(["mount", "-t", "vfat", "-o", "iocharset=cp437", efi_dev, EFI])
        try:
            if whole:
                # EFI/BOOT/BOOTX64.EFI: the file every UEFI PC starts by itself
                run(["grub-install", "--target=x86_64-efi", "--efi-directory=" + EFI,
                     "--boot-directory=" + boot, "--removable", "--no-nvram"])
                worked.append("UEFI")
            else:
                mount_efivars()
                # Mint's grub-install also copies itself over EFI/BOOT/BOOTX64.EFI
                # (Windows' spare start file); next to other systems, leave that alone
                extra = []
                if "no-extra-removable" in run(["grub-install", "--help"]):
                    extra = ["--no-extra-removable"]
                try:            # EFI/BoBOS/grubx64.efi + "BoBOS" first in the PC's boot list
                    run(["grub-install", "--target=x86_64-efi", "--efi-directory=" + EFI,
                         "--boot-directory=" + boot, "--bootloader-id=BoBOS"] + extra)
                    worked.append("UEFI")
                except RuntimeError as e:
                    # no efibootmgr, or the PC refuses: put it there anyway; the PC's
                    # boot menu (F12) can start it from the file
                    run(["grub-install", "--target=x86_64-efi", "--efi-directory=" + EFI,
                         "--boot-directory=" + boot, "--bootloader-id=BoBOS", "--no-nvram"] + extra)
                    worked.append("UEFI (not in the PC's boot list: " + str(e)[:80] + ")")
        except RuntimeError as e:
            print(Y + "  (UEFI part didn't work: " + str(e)[:200] + ")" + N)
        finally:
            run(["umount", EFI])
    if whole or not uefi():
        # BIOS: GRUB's first piece goes in the disk's first sector, the rest in
        # BIOS-BOOT (GPT) or the empty space before the first partition (MBR)
        try:
            run(["grub-install", "--target=i386-pc", "--boot-directory=" + boot, "/dev/" + disk])
            worked.append("BIOS")
        except RuntimeError as e:
            print(Y + "  (BIOS part didn't work: " + str(e)[:200] + ")" + N)
    uuid = probe(root_dev).get("UUID")
    if not uuid:
        raise RuntimeError("can't read the UUID of " + root_dev)
    os.makedirs(boot + "/grub", exist_ok=True)
    with open(boot + "/grub/grub.cfg", "w") as f:
        f.write(grub_menu(uuid))
    return worked


# ---------- installing ----------
def copy_bobos(root_dev):
    """BoBOS from the USB stick onto root_dev (already formatted), mounted at TARGET"""
    for entry in sorted(os.listdir("/")):
        if entry in SKIP:
            os.makedirs(os.path.join(TARGET, entry), exist_ok=True)
        else:                           # cp -a keeps links and permissions
            run(["cp", "-a", "/" + entry, TARGET + "/"])
    # the kernel and the starter system, from the USB stick, in /boot
    os.makedirs(TARGET + "/boot", exist_ok=True)
    run(["cp", USB + "/boot/vmlinuz", USB + "/boot/initrd.gz", TARGET + "/boot/"])
    with open(TARGET + "/etc/bobos-installed", "w") as f:
        f.write("BoBOS installed on %s\n" % time.strftime("%Y-%m-%d %H:%M"))


def install_disk(disk):
    """BoBOS gets the whole disk"""
    p1, p2, p3 = part(disk, 1), part(disk, 2), part(disk, 3)
    print(B + "1/5" + N + " Making partitions on /dev/" + disk)
    layout = ('label: gpt\n'
              'size=1M, type=%s, name="BIOS-BOOT"\n'
              'size=512M, type=U, name="EFI"\n'
              'type=L, name="BOBOS-ROOT"\n' % BIOS_BOOT)
    run(["sfdisk", "-q", "--wipe", "always", "/dev/" + disk], input=layout.encode())
    for _ in range(50):                     # wait for /dev/...1, 2 and 3 to appear
        if all(os.path.exists(p) for p in (p1, p2, p3)):
            break
        time.sleep(0.2)
    print(B + "2/5" + N + " Formatting")
    run(["mkfs.fat", "-F", "32", "-n", "BOBOS-EFI", p2])
    run(["mkfs.ext4", "-q", "-F", "-L", "BOBOS-ROOT", p3])
    finish(disk, p3, p2, whole=True)


def install_part(disk, dev):
    """BoBOS goes in one partition; the rest of the disk stays as it is"""
    efi = find_esp(disk)
    if uefi() and not efi:
        raise RuntimeError("this disk has no EFI partition, and this PC starts in UEFI mode. "
                           "Make one with  partitions  (EFI, 300 MB) or install on the whole disk.")
    print(B + "1/5" + N + " This disk keeps its other partitions")
    print(B + "2/5" + N + " Formatting " + dev)
    run(["mkfs.ext4", "-q", "-F", "-L", "BOBOS-ROOT", dev])
    t = table(disk)
    if t.get("label") == "gpt":                 # say it's a Linux partition now
        subprocess.run(["sfdisk", "--part-type", "/dev/" + disk, part_number(dev, disk), LINUX],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    elif t.get("label") == "dos":
        subprocess.run(["sfdisk", "--part-type", "/dev/" + disk, part_number(dev, disk), "83"],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    finish(disk, dev, efi, whole=False)


def finish(disk, root_dev, efi_dev, whole):
    print(B + "3/5" + N + " Copying BoBOS (a minute or two)")
    os.makedirs(TARGET, exist_ok=True)
    run(["mount", root_dev, TARGET])
    try:
        copy_bobos(root_dev)
        print(B + "4/5" + N + " Installing the boot menu (GRUB)")
        worked = install_grub(disk, root_dev, efi_dev, TARGET, whole)
        if not worked:
            raise RuntimeError("GRUB couldn't be installed")
        print("  " + OK + " GRUB installed for: " + " and ".join(worked))
        print(B + "5/5" + N + " Finishing")
        run(["sync"])
    finally:
        subprocess.run(["umount", TARGET], stderr=subprocess.DEVNULL)


def repair():
    """bobos-install grub: find the installed BoBOS and install GRUB again"""
    parts = blkid()
    root = next((d for d, i in parts.items() if i.get("LABEL") == "BOBOS-ROOT"), None)
    if not root:
        print(NO + " I can't find an installed BoBOS (a partition called BOBOS-ROOT).")
        return 1
    disk = disk_of(root)
    # BoBOS alone on the disk (it has BOBOS-EFI), or next to other systems
    efi = next((d for d, i in parts.items() if i.get("LABEL") == "BOBOS-EFI" and disk_of(d) == disk), None)
    whole = efi is not None
    efi = efi or find_esp(disk)
    if uefi() and not efi:
        print(NO + " There's no EFI partition on /dev/%s." % disk)
        return 1
    print(B + "Repairing the boot menu" + N + " (BoBOS on %s, disk /dev/%s)" % (root, disk))
    here = mounted_at("/") == root          # running the installed BoBOS itself?
    target = "/" if here else TARGET
    if not here:
        os.makedirs(TARGET, exist_ok=True)
        run(["mount", root, TARGET])
    try:
        if not os.path.exists(target + "/boot/vmlinuz") and os.path.exists(USB + "/boot/vmlinuz"):
            # installed by an older bobos-install (kernel on the EFI partition): copy it
            os.makedirs(target + "/boot", exist_ok=True)
            run(["cp", USB + "/boot/vmlinuz", USB + "/boot/initrd.gz", target + "/boot/"])
        worked = install_grub(disk, root, efi, target.rstrip("/") or "", whole)
    finally:
        if not here:
            subprocess.run(["umount", TARGET], stderr=subprocess.DEVNULL)
    if not worked:
        print(NO + " GRUB couldn't be installed.")
        return 1
    print(OK + " Boot menu repaired (" + " and ".join(worked) + "). Turn the PC off and on again.")
    return 0


def choices():
    """[(kind, disk, device or None, label)] for the menu: each disk, then its partitions"""
    out = []
    busy = mounted_devs()
    for d, size, model in disks():
        out.append(("disk", d, None, "/dev/%-12s %8s  %s  %s" % (
            d, "%.0f GB" % size, R + "whole disk, ERASES all" + N, D + model[:20] + N)))
        t = table(d)
        for p in t.get("partitions", []):
            nbytes = p["size"] * t.get("sectorsize", 512)
            what = words(p)[:24]          # short, so a line fits 80 columns
            note = ""
            if p["node"] in busy:
                note = "in use"
            elif p.get("type", "").upper() in (ESP, "EF", BIOS_BOOT):
                note = "PC needs it"
            elif nbytes < MIN_GB * 1e9:
                note = "too small, < %d GB" % MIN_GB
            label = "  %-15s %8s  %s" % (p["node"].replace("/dev/", ""), size_text(nbytes), what)
            if note:
                out.append(("no", d, p["node"], D + label + "  (" + note + ")" + N))
            else:
                out.append(("part", d, p["node"], label + D + "  (erases only this)" + N))
    return out


def main():
    for tool in ("sfdisk", "mkfs.fat", "mkfs.ext4", "grub-install"):
        if subprocess.run(["sh", "-c", "command -v " + tool], stdout=subprocess.DEVNULL).returncode:
            print(NO + " %s is missing: make the USB stick with the newest make-iso.sh." % tool)
            return 1
    if sys.argv[1:2] == ["grub"]:
        return repair()
    if not os.path.exists(USB + "/boot/vmlinuz"):
        print(NO + " Start BoBOS from the USB stick (made with make-iso.sh) to install it.")
        return 1
    found = choices()
    if not found:
        print(NO + " No disk found to install on.")
        return 1
    show([B + "Install BoBOS" + N,
          "Choose a WHOLE disk (everything on it",
          "is erased), or ONE partition (only that",
          "one is erased: Windows or Mint on the",
          "others stay, and GRUB lets you choose).",
          D + "Make room first with:  partitions" + N], "happy", size=8)
    print(D + "  (this PC starts in %s mode)" % ("UEFI" if uefi() else "BIOS / Legacy") + N)
    numbered = []
    for kind, disk, dev, label in found:
        if kind == "no":
            print("      " + label)
        else:
            numbered.append((kind, disk, dev))
            print("  " + G + str(len(numbered)).rjust(2) + N + "  " + label)
    choice = ask_line("Where should BoBOS go? (number, Enter = cancel)", "")
    if not choice.isdigit() or not 1 <= int(choice) <= len(numbered):
        print("Cancelled. Nothing changed.")
        return 0
    kind, disk, dev = numbered[int(choice) - 1]
    if kind == "disk":
        print(Y + "ALL DATA on /dev/%s will be erased (every partition on it)." % disk + N)
    else:
        what = words(next(p for p in table(disk)["partitions"] if p["node"] == dev))
        print(Y + "%s (%s) will be erased. The other partitions stay." % (dev, what) + N)
    if ask_line("Type " + B + "erase" + N + " to go on", "") != "erase":
        print("Cancelled. Nothing changed.")
        return 0
    try:
        if kind == "disk":
            install_disk(disk)
        else:
            install_part(disk, dev)
    except Exception as e:
        print(NO + " " + str(e))
        print("   It may be half-installed. You can run bobos-install again.")
        return 1
    show([OK + " BoBOS is installed!",
          "Type " + B + "exit" + N + " (BoBOS turns off), take out",
          "the USB stick, and turn the PC on again.",
          "GRUB's menu lets you pick BoBOS" + (" or Windows." if kind == "part" else "."),
          D + "(If it doesn't start: press F12 at the start" + N,
          D + "and pick BoBOS. Secure Boot must be off.)" + N], "happy", size=8)
    return 0


if __name__ == "__main__":
    sys.exit(main())
