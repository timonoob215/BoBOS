#!/bin/python3
# partitions - BoB's easy way to make, delete and format disk partitions.
#
#   partitions          pick a disk, see it as a coloured bar, change it with menus
#
# A disk is split into "partitions": parts that each hold one filesystem
# (Windows, Linux, a USB-style FAT32 part...). Between them there can be free
# space. This command shows them all and asks before it erases anything.
#
# It uses the same tools as bobos-install:
#   sfdisk      reads and changes the partition table (the disk's list of parts)
#   mkfs.ext4   formats a part for Linux/BoBOS
#   mkfs.fat    formats a part as FAT32 (Windows, Mac, phones, TVs can read it)
#   mkswap      makes a "swap" part (extra memory on the disk)
#   resize2fs   makes a Linux (ext4) filesystem bigger or smaller (e2fsck checks it first)
#   ntfsresize  makes a Windows (NTFS) filesystem bigger or smaller
# The USB stick BoBOS runs from, and the disk BoBOS is installed on, are
# protected: you can look at them but not change them here.
import json
import os
import re
import subprocess
import sys
import time

sys.path.insert(0, "/usr/lib/bobos")
from bobface import B, D, G, N, NO, OK, R, Y, ask_line, show

MB = 1024 * 1024
GB = 1024 * MB

# partition types: GPT (new PCs) uses long IDs, MBR (old PCs) short numbers
TYPES = {
    # what it is            GPT type ID                               MBR number
    "linux":   ("0FC63DAF-8483-4772-8E79-3D69D8477DE4", "83"),
    "fat32":   ("EBD0A0A2-B9E5-4433-87C0-68B6B72699C7", "c"),
    "swap":    ("0657FD6D-A4AB-43C4-84E5-0933C84B4F4F", "82"),
    "efi":     ("C12A7328-F81F-11D2-BA4B-00A0C93EC93B", "ef"),
}
KIND_NAMES = {
    "C12A7328-F81F-11D2-BA4B-00A0C93EC93B": "EFI (starts the PC)",
    "21686148-6449-6E6F-744E-656564454649": "BIOS boot (GRUB)",
    "E3C9E316-0B5C-4D7F-B5B6-8E8B3B7C5BEA": "Windows reserved",
    "DE94BBA4-06D1-4D40-A16A-BFD50179D6AC": "Windows recovery",
    "0657FD6D-A4AB-43C4-84E5-0933C84B4F4F": "swap",
    "EF": "EFI (starts the PC)", "82": "swap", "5": "extended (holds more)", "F": "extended (holds more)",
}
# the bar's colours (background colours; 45 = purple is the screen's background
# in "font terminal", so it isn't used)
COLOURS = {"windows": "44", "linux": "42", "efi": "43", "swap": "46", "other": "47", "fat": "46"}


def run(cmd, data=None):
    p = subprocess.run(cmd, input=data, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    return p.returncode, p.stdout.strip()


def read(path, default=""):
    try:
        return open(path).read().strip()
    except OSError:
        return default


def size_text(nbytes):
    if nbytes >= 1000 * GB:
        return "%.1f TB" % (nbytes / 1024 / GB)
    if nbytes >= GB:
        return "%.0f GB" % (nbytes / GB) if nbytes >= 10 * GB else "%.1f GB" % (nbytes / GB)
    return "%.0f MB" % (nbytes / MB)


# ---------- what's on a partition (read straight from it) ----------
def what_is(dev):
    """("ext4"/"fat32"/"ntfs"/"swap"/"", its name) from the first bytes of the partition"""
    try:
        with open(dev, "rb") as f:
            head = f.read(4096)
    except OSError:
        return "", ""
    if len(head) >= 1136 and head[1080:1082] == b"\x53\xef":                  # ext2/3/4
        return "ext4", head[1144:1160].split(b"\0")[0].decode(errors="replace")
    if head[3:11] == b"NTFS    ":
        return "ntfs", ""
    if head[3:11] == b"-FVE-FS-":                 # Windows with BitLocker (locked)
        return "bitlocker", ""
    if head[82:87] == b"FAT32":
        return "fat32", head[71:82].decode(errors="replace").strip()
    if head[54:59] in (b"FAT16", b"FAT12"):
        return "fat32", head[43:54].decode(errors="replace").strip()
    if head[4086:4096] in (b"SWAPSPACE2", b"SWAP-SPACE"):
        return "swap", ""
    return "", ""


# ---------- disks ----------
def mounted():
    """{device: where it's mounted} (and swap parts in use)"""
    out = {}
    for line in read("/proc/mounts").splitlines():
        dev, at = line.split()[:2]
        out[dev] = at
    for line in read("/proc/swaps").splitlines()[1:]:
        out[line.split()[0]] = "[swap]"
    return out


def disk_of(dev):
    name = os.path.basename(dev)
    for disk in os.listdir("/sys/block"):
        if name == disk or os.path.exists("/sys/block/%s/%s" % (disk, name)):
            return disk
    return None


def disk_under(folder):
    """The disk a folder is on. We ask the folder itself (its device number),
    because Linux sometimes calls the start disk just "/dev/root"."""
    try:
        st = os.stat(folder)
    except OSError:
        return None
    real = os.path.realpath("/sys/dev/block/%d:%d" % (os.major(st.st_dev), os.minor(st.st_dev)))
    if not os.path.exists(real):
        return None                      # not on a disk (RAM, overlay...)
    name = os.path.basename(real)
    return disk_of("/dev/" + name)


def protected():
    """{disk: why} for disks we won't change: BoBOS's USB stick, and the disk
    BoBOS itself runs from (installed, or in QEMU)"""
    out = {}
    usb = disk_under("/mnt/usb") if os.path.ismount("/mnt/usb") else None
    if usb:
        out[usb] = "the USB stick BoBOS runs from"
    for folder in ("/", "/root", "/usr"):
        d = disk_under(folder)
        if d:
            out.setdefault(d, "the disk BoBOS runs from")
    # and any disk with a partition in use (mounted, or swap)
    for dev, at in mounted().items():
        if dev.startswith("/dev/") and dev != "/dev/root":
            d = disk_of(dev)
            if d:
                out.setdefault(d, "in use (%s is mounted at %s)" % (dev, at))
    return out


def disks():
    """[(name, bytes, model)]"""
    found = []
    for d in sorted(os.listdir("/sys/block")):
        if d.startswith(("loop", "ram", "sr", "zram", "fd", "md", "dm-")):
            continue
        try:
            nbytes = int(read("/sys/block/%s/size" % d, "0")) * 512
        except ValueError:
            continue
        if nbytes < 64 * MB:
            continue
        model = read("/sys/block/%s/device/model" % d) or read("/sys/block/%s/device/name" % d)
        if read("/sys/block/%s/removable" % d) == "1" or "usb" in os.path.realpath("/sys/block/" + d):
            model = (model + " (USB)").strip()
        found.append((d, nbytes, model))
    return found


def layout(disk):
    """The disk's partition table: {"label": "gpt"/"dos"/None, "sector": 512,
    "parts": [...], "free": [(start, sectors)], "total": sectors}"""
    sector = int(read("/sys/block/%s/queue/logical_block_size" % disk, "512") or 512)
    total = int(read("/sys/block/%s/size" % disk, "0")) * 512 // sector
    code, out = run(["sfdisk", "--json", "/dev/" + disk])
    if code != 0:                                   # no partition table yet
        return {"label": None, "sector": sector, "parts": [], "free": [], "total": total,
                "last": total - 1}
    t = json.loads(out)["partitiontable"]
    parts = sorted(t.get("partitions", []), key=lambda p: p["start"])
    first = t.get("firstlba", 2048)
    last = t.get("lastlba", total - 1)
    # free space: the gaps between partitions (at least 1 MB, starting on whole MBs)
    free, pos = [], first
    for p in parts:
        if p.get("type", "").lower() in ("5", "f", "85"):   # MBR "extended" holds others: skip
            continue
        if p["start"] > pos:
            free.append((pos, p["start"] - pos))
        pos = max(pos, p["start"] + p["size"])
    if last + 1 > pos:
        free.append((pos, last + 1 - pos))
    align = MB // sector
    nice = []
    for start, n in free:
        s = -(-start // align) * align                  # round up to a whole MB
        n -= s - start
        n = n // align * align
        if n * sector >= MB:
            nice.append((s, n))
    return {"label": t.get("label"), "sector": sector, "parts": parts, "free": nice, "total": total,
            "last": last}


def describe(p):
    """(kind for the colour, words for a person)"""
    dev = p["node"]
    fs, name = what_is(dev)
    ptype = p.get("type", "").upper()
    label = (" \"" + name + "\"") if name else ""
    if fs == "bitlocker":
        return "windows", "Windows (BitLocker, locked)"
    if fs == "ntfs" or ptype == "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7" and fs not in ("fat32", "ext4"):
        return "windows", "Windows (NTFS)" + label if fs == "ntfs" else "Windows data" + label
    if ptype in KIND_NAMES:
        k = "efi" if "EFI" in KIND_NAMES[ptype] else "swap" if ptype in ("82",) or "swap" in KIND_NAMES[ptype] \
            else "windows" if "Windows" in KIND_NAMES[ptype] else "other"
        return k, KIND_NAMES[ptype] + label
    if fs == "ext4":
        if name in ("BOBOS-ROOT",):
            return "linux", "BoBOS" + label
        return "linux", "Linux (ext4)" + label
    if fs == "fat32":
        return "fat", "FAT32" + label
    if fs == "swap":
        return "swap", "swap"
    return "other", "empty or unknown (not formatted?)"


def draw(disk, nbytes, lay):
    """The disk as one coloured bar, then a numbered list of its parts."""
    width = 60
    sector = lay["sector"]
    pieces = [(p["start"], p["size"], describe(p)[0]) for p in lay["parts"]
              if p.get("type", "").lower() not in ("5", "f", "85")]
    pieces += [(s, n, "free") for s, n in lay["free"]]
    pieces.sort()
    total = max(lay["total"], 1)
    bar = ""
    for start, n, kind in pieces:
        w = max(1, round(n / total * width))
        bar += ("\033[90m" + "░" * w + N) if kind == "free" else ("\033[%sm" % COLOURS[kind]) + " " * w + N
    print()
    print(B + "/dev/" + disk + N + "  " + size_text(nbytes) + D +
          ("  (%s partition table)" % {"gpt": "GPT", "dos": "MBR"}.get(lay["label"], "no")) + N)
    print("  " + bar)
    used = mounted()
    rows = []
    for i, p in enumerate(lay["parts"], 1):
        if p.get("type", "").lower() in ("5", "f", "85"):
            continue
        kind, words = describe(p)
        num = p["node"][len("/dev/" + disk):].lstrip("p")        # sda3 -> 3, nvme0n1p3 -> 3
        busy = used.get(p["node"])
        rows.append((p["start"], "  \033[%sm  %s  %-3s %-24s %9s  %s" % (
            COLOURS[kind], N, num, p["node"].replace("/dev/", ""), size_text(p["size"] * sector),
            words + (D + "  (in use: %s)" % busy + N if busy else ""))))
    for start, n in lay["free"]:
        rows.append((start, "  \033[90m░░" + N + "      %-24s %9s  %s" % (
            "", size_text(n * sector), D + "free space" + N)))
    for _, line in sorted(rows):
        print(line)
    if not lay["parts"] and not lay["free"]:
        fs, name = what_is("/dev/" + disk)
        if fs:                           # a filesystem on the whole disk, no partitions
            print("  " + D + "No partitions: the whole disk is one %s filesystem%s." % (
                fs, ' "%s"' % name if name else "") + N)
        else:
            print("  " + D + "This disk has no partition table yet (it's empty, or not in a format Linux knows)." + N)


# ---------- changes ----------
def confirm(what, word):
    print(Y + what + N)
    return ask_line("Type " + B + word + N + " to do it (Enter = cancel)", "").lower() == word


def parse_size(text, free_bytes):
    """"10G", "500M", "50%" or Enter (= all of it) -> bytes"""
    text = text.strip().upper().replace(" ", "").rstrip("B")
    if not text:
        return free_bytes
    try:
        if text.endswith("%"):
            return free_bytes * float(text[:-1]) / 100
        if text.endswith("T"):
            return float(text[:-1]) * 1024 * GB
        if text.endswith("G"):
            return float(text[:-1]) * GB
        if text.endswith("M"):
            return float(text[:-1]) * MB
        return float(text) * GB                   # a plain number = GB
    except ValueError:
        return None


def format_part(dev, kind, name):
    """Format a partition. True if it worked."""
    print("Formatting %s..." % dev)
    if kind == "linux":
        code, out = run(["mkfs.ext4", "-q", "-F", "-L", name[:16], dev])
    elif kind == "fat32":
        code, out = run(["mkfs.fat", "-F", "32", "-n", name.upper()[:11], dev])
    elif kind == "swap":
        code, out = run(["mkswap", "-L", name[:16], dev])
    else:
        return True
    if code != 0:
        print(NO + " " + out[-300:])
        return False
    return True


def wait_for(dev):
    for _ in range(40):                           # the new /dev/... appears in a moment
        if os.path.exists(dev):
            return True
        time.sleep(0.1)
    return False


KINDS = [("linux", "Linux / BoBOS (ext4)", "for Linux, BoBOS, your files"),
         ("fat32", "FAT32", "Windows, Mac, phones and TVs can read it"),
         ("swap", "swap", "extra memory on the disk for Linux"),
         ("efi", "EFI", "starts the PC (bobos-install makes its own)")]


def make(disk, lay):
    if lay["label"] is None:
        print(NO + " This disk has no partition table yet: choose " + B + "e" + N + " first.")
        return
    if not lay["free"]:
        print(NO + " There's no free space on this disk. Delete or shrink a partition first.")
        return
    sector = lay["sector"]
    area = lay["free"][0]
    if len(lay["free"]) > 1:
        print(B + "Which free space?" + N)
        for i, (s, n) in enumerate(lay["free"], 1):
            print("  %s%d%s  %s" % (G, i, N, size_text(n * sector)))
        c = ask_line("Number", "1")
        if not c.isdigit() or not 1 <= int(c) <= len(lay["free"]):
            return
        area = lay["free"][int(c) - 1]
    start, n = area
    free_bytes = n * sector
    print("Free: " + B + size_text(free_bytes) + N + D + "   (like 10G, 500M, 50%, or Enter = all of it)" + N)
    want = parse_size(ask_line("Size", ""), free_bytes)
    if want is None or want < MB:
        print(NO + " I didn't understand that size.")
        return
    sectors = min(n, int(want // MB) * MB // sector)
    print(B + "What is it for?" + N)
    for i, (k, title, about) in enumerate(KINDS, 1):
        print("  %s%d%s  %-22s %s" % (G, i, N, title, D + about + N))
    c = ask_line("Number", "1")
    if not c.isdigit() or not 1 <= int(c) <= len(KINDS):
        return
    kind = KINDS[int(c) - 1][0]
    name = ask_line("A name for it", {"linux": "DATA", "fat32": "SHARED", "swap": "SWAP", "efi": "EFI"}[kind])
    ptype = TYPES[kind][0 if lay["label"] == "gpt" else 1]
    line = "start=%d, size=%d, type=%s\n" % (start, sectors, ptype)
    if lay["label"] == "gpt":
        line = line.rstrip("\n") + ', name="%s"\n' % name.replace('"', "")
    code, out = run(["sfdisk", "--append", "/dev/" + disk], line)
    if code != 0:
        print(NO + " " + out[-400:])
        return
    # find the new partition (the one starting where we asked)
    new = next((p for p in layout(disk)["parts"] if p["start"] == start), None)
    if not new or not wait_for(new["node"]):
        print(NO + " Made, but Linux didn't show the new partition yet. Restart BoBOS, then format it.")
        return
    if kind == "efi":
        ok = run(["mkfs.fat", "-F", "32", "-n", name.upper()[:11], new["node"]])[0] == 0
    else:
        ok = format_part(new["node"], kind, name)
    if ok:
        print(OK + " Made %s: %s, %s." % (new["node"], dict((k, t) for k, t, _ in KINDS)[kind],
                                          size_text(sectors * sector)))
        if kind in ("linux", "fat32"):
            print(D + "  Use it:  mkdir -p /mnt/%s && mount %s /mnt/%s" % (name.lower(), new["node"],
                                                                         name.lower()) + N)


def choose_part(lay, verb):
    parts = [p for p in lay["parts"] if p.get("type", "").lower() not in ("5", "f", "85")]
    if not parts:
        print(NO + " This disk has no partitions.")
        return None
    print(B + "Which partition do you want to %s?" % verb + N)
    for i, p in enumerate(parts, 1):
        print("  %s%d%s  %-16s %9s  %s" % (G, i, N, p["node"].replace("/dev/", ""),
                                           size_text(p["size"] * lay["sector"]), describe(p)[1]))
    c = ask_line("Number (Enter = cancel)", "")
    if not c.isdigit() or not 1 <= int(c) <= len(parts):
        return None
    p = parts[int(c) - 1]
    busy = mounted().get(p["node"])
    if busy:
        print(NO + " %s is in use (%s). Stop using it first:  umount %s" % (p["node"], busy, busy))
        return None
    return p


def delete(disk, lay):
    p = choose_part(lay, "delete")
    if not p:
        return
    words = describe(p)[1]
    if not confirm("Delete %s (%s, %s)? Everything on it is lost." % (
            p["node"], words, size_text(p["size"] * lay["sector"])), "delete"):
        print("Cancelled.")
        return
    num = p["node"][len("/dev/" + disk):].lstrip("p")
    code, out = run(["sfdisk", "--delete", "/dev/" + disk, num])
    print((OK + " Deleted %s. Its space is free now." % p["node"]) if code == 0 else (NO + " " + out[-300:]))


def reformat(disk, lay):
    p = choose_part(lay, "format")
    if not p:
        return
    print(B + "Format it as?" + N)
    for i, (k, title, about) in enumerate(KINDS[:3], 1):
        print("  %s%d%s  %-22s %s" % (G, i, N, title, D + about + N))
    c = ask_line("Number", "1")
    if not c.isdigit() or not 1 <= int(c) <= 3:
        return
    kind = KINDS[int(c) - 1][0]
    name = ask_line("A name for it", {"linux": "DATA", "fat32": "SHARED", "swap": "SWAP"}[kind])
    if not confirm("Format %s (%s)? Everything on it is lost." % (p["node"], describe(p)[1]), "erase"):
        print("Cancelled.")
        return
    if format_part(p["node"], kind, name):
        # keep the partition's type matching what's on it (Windows and Linux look at it)
        num = p["node"][len("/dev/" + disk):].lstrip("p")
        run(["sfdisk", "--part-type", "/dev/" + disk, num, TYPES[kind][0 if lay["label"] == "gpt" else 1]])
        print(OK + " %s is now %s." % (p["node"], dict((k, t) for k, t, _ in KINDS)[kind]))


# ---------- resizing ----------
# A partition holds a filesystem (the part that keeps the files in order).
# Both have a size. To make it SMALLER: first shrink the filesystem (it moves
# the files out of the end), then cut the partition. To make it BIGGER: first
# make the partition bigger (only into free space right after it), then let the
# filesystem fill it. The start never moves, so the files stay where they are.
def room_after(lay, p):
    """How far the partition may grow: up to the next partition, or the disk's end
    (a "logical" MBR partition stays inside its "extended" one)."""
    end = lay["last"] + 1
    for q in lay["parts"]:
        if q["start"] > p["start"]:
            end = min(end, q["start"])
        elif q.get("type", "").lower() in ("5", "f", "85") and q["start"] < p["start"] < q["start"] + q["size"]:
            end = min(end, q["start"] + q["size"])
    return end - p["start"]                  # sectors, counting the partition itself


def smallest(dev, fs):
    """(the smallest size in bytes the filesystem can shrink to, or None; message)"""
    if fs == "ext4":
        code, out = run(["resize2fs", "-P", dev])
        m = re.search(r"minimum size of the filesystem:\s*(\d+)", out)
        if not m:
            return None, out[-300:]
        with open(dev, "rb") as f:                # the block size is in the superblock
            f.seek(1024 + 24)
            block = 1024 << int.from_bytes(f.read(4), "little")
        need = int(m.group(1)) * block
        return need + need // 10 + 100 * MB, ""   # + some room, so it isn't 100% full
    if fs == "ntfs":
        code, out = run(["ntfsresize", "--info", "--force", dev])
        m = re.search(r"resize at (\d+) bytes", out)
        if m:
            need = int(m.group(1))
            return need + need // 10 + 100 * MB, ""
        if "hibernat" in out.lower() or "unclean" in out.lower() or "dirty" in out.lower():
            return None, WINDOWS_ASLEEP
        return None, out[-300:]
    return MB, ""                                 # swap / empty: anything goes


WINDOWS_ASLEEP = ("Windows didn't really shut down (it's hibernated / \"Fast Startup\").\n"
                  "   Start Windows, then hold Shift while you click Shut down\n"
                  "   (or in Windows: Control Panel > Power Options > \"Choose what the power\n"
                  "   buttons do\" > untick \"Turn on fast startup\"). Then try again.")


def set_part_size(disk, p, sectors):
    """Change only the partition's size in the table (start stays). True if it worked."""
    num = p["node"][len("/dev/" + disk):].lstrip("p")
    code, out = run(["sfdisk", "-N", num, "/dev/" + disk], "%d,%d\n" % (p["start"], sectors))
    if code != 0:
        print(NO + " " + out[-400:])
        return False
    # sfdisk tells Linux the new size itself
    name = os.path.basename(p["node"])
    for _ in range(50):                           # wait until Linux sees the new size
        if read("/sys/class/block/%s/size" % name, "0") == str(sectors * read_sector(disk) // 512):
            break
        time.sleep(0.1)
    return True


def read_sector(disk):
    return int(read("/sys/block/%s/queue/logical_block_size" % disk, "512") or 512)


def resize(disk, lay):
    p = choose_part(lay, "resize")
    if not p:
        return
    sector = lay["sector"]
    dev = p["node"]
    fs, _ = what_is(dev)
    words = describe(p)[1]
    if fs == "bitlocker":
        print(NO + " This Windows part is locked with BitLocker (disk encryption).\n"
              "   Shrink it in Windows instead: right-click Start > Disk Management >\n"
              "   right-click the C: part > Shrink Volume. Then make BoBOS's part here.")
        return
    if fs == "fat32":
        print(NO + " FAT32 can't be resized here. Copy its files somewhere, delete it and make it again.")
        return
    if fs == "ntfs" and not shutil_which("ntfsresize"):
        print(NO + " ntfsresize is missing: on Mint run  sudo apt install ntfs-3g  then make BoBOS again.")
        return
    if fs == "ext4" and not (shutil_which("resize2fs") and shutil_which("e2fsck")):
        print(NO + " resize2fs/e2fsck are missing: make BoBOS again with the newest run.sh.")
        return
    if fs == "":
        print(Y + "  (" + words + ": only the partition's size changes)" + N)
    now = p["size"] * sector
    most = room_after(lay, p) * sector
    print("Checking %s..." % dev)
    if fs == "ext4":                              # resize2fs wants a freshly checked filesystem
        code, out = run(["e2fsck", "-f", "-y", dev])
        if code >= 4:
            print(NO + " The Linux filesystem has errors e2fsck can't fix:\n   " + out[-300:])
            return
    least, why = smallest(dev, fs)
    if least is None:
        print(NO + " Can't resize it: " + why)
        return
    least = min(max(least, MB), now)
    print()
    print(B + dev + N + "  " + words)
    print("  now:      " + B + size_text(now) + N)
    print("  smallest: " + size_text(least) + D + "   (the files need that, plus a bit of room)" + N)
    print("  biggest:  " + size_text(most) + D + ("   (it can grow into the free space after it)"
                                                  if most > now + MB else "   (no free space right after it)") + N)
    print(D + "  Type the new size, like 20G or 500M (or max = biggest). Enter = cancel." + N)
    text = ask_line("New size", "").strip().lower()
    if not text:
        print("Cancelled.")
        return
    want = most if text == "max" else parse_size(text, most)
    if want is None:
        print(NO + " I didn't understand that size.")
        return
    align = MB // sector
    sectors = int(want // sector) // align * align       # whole MBs
    if text == "max":
        sectors = most // sector // align * align
        if sectors * sector < now:                       # the old end wasn't on a whole MB
            sectors = now // sector
    new = sectors * sector
    if new < least:
        print(NO + " Too small: it must be at least %s." % size_text(least))
        return
    if new > most:
        print(NO + " Too big: it can be at most %s." % size_text(most))
        return
    if abs(new - now) < MB:
        print("That's the size it already has. Nothing changed.")
        return
    bigger = new > now
    print()
    print(Y + "Files on it stay, but make a copy of important ones first: if the power" + N)
    print(Y + "goes off in the middle, the partition can be lost." + N)
    if fs == "ntfs":
        print(D + "(Windows checks the disk once the next time it starts. That's normal.)" + N)
    if not confirm("Resize %s from %s to %s?" % (dev, size_text(now), size_text(new)), "resize"):
        print("Cancelled.")
        return
    if bigger:
        print("Making the partition bigger...")
        if not set_part_size(disk, p, sectors):
            return
        print("Making the filesystem fill it...")
        if fs == "ext4":
            code, out = run(["resize2fs", dev])
        elif fs == "ntfs":
            code, out = run(["ntfsresize", "--force", dev], "y\n")
        elif fs == "swap":
            code, out = run(["mkswap", dev])
        else:
            code, out = 0, ""
    else:
        print("Making the filesystem smaller (this can take a few minutes)...")
        if fs == "ext4":
            code, out = run(["resize2fs", dev, "%dK" % (new // 1024)])
        elif fs == "ntfs":
            code, out = run(["ntfsresize", "--force", "--size", str(new), dev], "y\n")
        else:
            code, out = 0, ""
        if code != 0:
            print(NO + " Couldn't make the filesystem smaller (nothing else changed):\n   " + out[-400:])
            return
        print("Making the partition smaller...")
        if not set_part_size(disk, p, sectors):
            return
        if fs == "swap":                          # swap holds no files: just make it again
            code, out = run(["mkswap", dev])
    if code != 0:
        print(NO + " The partition is bigger, but the filesystem couldn't fill it yet:\n   " + out[-400:])
        print("   Your files are fine. Try resizing it again to the same size.")
        return
    print(OK + " %s is now %s." % (dev, size_text(new)) +
          (D + "  The free space after it can be used with 1 (make)." + N if not bigger else ""))


def shutil_which(tool):
    return subprocess.run(["sh", "-c", "command -v " + tool], stdout=subprocess.DEVNULL).returncode == 0


def new_table(disk, nbytes):
    if not confirm("Start /dev/%s from zero? ALL its partitions and files are lost." % disk, "erase"):
        print("Cancelled.")
        return
    code, out = run(["sfdisk", "--wipe", "always", "/dev/" + disk], "label: gpt\n")
    print((OK + " /dev/%s is empty now (GPT): all %s is free space." % (disk, size_text(nbytes)))
          if code == 0 else (NO + " " + out[-300:]))


def disk_menu(disk, nbytes, model):
    while True:
        lay = layout(disk)
        draw(disk, nbytes, lay)
        locked = protected().get(disk)
        if locked:
            print(Y + "  This is %s: you can look, but not change it here." % locked + N)
            ask_line("Enter = back", "")
            return
        print()
        print("  %s1%s  make a partition (in free space)   %s2%s  delete one   %s3%s  format one" % (G, N, G, N, G, N))
        print("  %s4%s  resize one (bigger or smaller; the files on it stay)" % (G, N))
        print("  %se%s  empty the whole disk (start from zero)   %sq%s  back" % (G, N, G, N))
        try:
            c = input(B + "Choose: " + N).strip().lower()
        except EOFError:
            return
        if c == "1":
            make(disk, lay)
        elif c == "2":
            delete(disk, lay)
        elif c == "3":
            reformat(disk, lay)
        elif c == "4":
            resize(disk, lay)
        elif c == "e":
            new_table(disk, nbytes)
        elif c in ("q", ""):
            return


def main():
    if os.geteuid() != 0:
        print(NO + " partitions needs to run as root.")
        return 1
    for tool in ("sfdisk", "mkfs.ext4", "mkfs.fat"):
        if subprocess.run(["sh", "-c", "command -v " + tool], stdout=subprocess.DEVNULL).returncode:
            print(NO + " %s is missing (run.sh copies it from your Mint)." % tool)
            return 1
    while True:
        found = disks()
        if not found:
            print(NO + " No disks found.")
            return 1
        locked = protected()
        print()
        print(B + "■ Disks" + N + D + "   (pick one to see and change its partitions)" + N)
        for i, (d, nbytes, model) in enumerate(found, 1):
            why = locked.get(d)
            print("  %s%d%s  /dev/%-10s %9s  %s%s" % (G, i, N, d, size_text(nbytes), model,
                                                    (D + "  (" + why + ")" + N) if why else ""))
        print("  %sq%s  quit" % (G, N))
        try:
            c = input(B + "Choose: " + N).strip().lower()
        except EOFError:
            return 0
        if c.isdigit() and 1 <= int(c) <= len(found):
            disk_menu(*found[int(c) - 1])
        elif c in ("q", ""):
            return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        print()
        sys.exit(130)
