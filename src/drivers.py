#!/bin/python3
# drivers - find your network hardware and get what it needs to work.
#
#   drivers          show the network hardware and whether it works
#   drivers get      download missing firmware (needs internet: plug in an
#                    Ethernet cable, or your phone by USB with "USB tethering" on)
#   drivers clean    (installed BoBOS only) delete the WiFi drivers and
#                    firmware this PC doesn't use. Done by itself once, about a
#                    minute after start, when all network chips work.
#
# Two things make a WiFi chip work:
#   1. its DRIVER: part of the Linux kernel. BoBOS has the drivers for the
#      common chips (Intel, Realtek, Atheros/Qualcomm, MediaTek, Broadcom) and
#      loads the right one at start (src/init runs "drivers --boot").
#   2. its FIRMWARE: a small program that runs INSIDE the chip. The chip maker
#      writes it; Linux keeps them all in the "linux-firmware" collection.
#      They are big together, so BoBOS downloads just the one your chip asks for.
# How we know which file: when the driver starts and the file is missing, the
# kernel writes "Direct firmware load for NAME failed" in its log (dmesg).
import os
import re
import subprocess
import sys
import time
import urllib.error

sys.path.insert(0, "/usr/lib/bobos")
import bobmod
from bobface import B, D, G, N, NO, OK, Y, show, urlopen, need_network

FIRMWARE_DIR = "/lib/firmware"
INSTALLED = "/etc/bobos-installed"      # written by bobos-install
CLEANED = "/etc/bobos-cleaned"          # written after "drivers clean"
FIRMWARE_URL = os.environ.get("BOBOS_FIRMWARE_URL") or (
    "https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/plain/")
MISSING = re.compile(r"(\S+) (\S+): Direct firmware load for (\S+) failed")


def kernel_log(clear=False):
    """The kernel's messages. clear=True also empties the log, so next time we
    only see new messages."""
    r = subprocess.run(["dmesg", "-c"] if clear else ["dmesg"],
                       stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
    return r.stdout.decode(errors="replace")


def have_firmware(name):
    """Is it in /lib/firmware? (maybe packed: .zst or .xz)"""
    return any(os.path.exists(os.path.join(FIRMWARE_DIR, name + ext)) for ext in ("", ".zst", ".xz"))


def missing_firmware(log):
    """{driver: [firmware names it tried and couldn't find]}
    Drivers that work anyway are left out: Intel's tries the newest versions
    first and logs a "failed" for each one it doesn't find."""
    working = {driver for _, _, driver in network_cards()}
    out = {}
    for line in log.splitlines():
        m = MISSING.search(line)
        if m:
            driver, name = m.group(1), m.group(3)
            if driver not in working and not have_firmware(name):
                out.setdefault(driver, [])
                if name not in out[driver]:
                    out[driver].append(name)
    return out


def network_cards():
    """[(name, kind, driver)] from /sys/class/net."""
    out = []
    for name in sorted(os.listdir("/sys/class/net")):
        if name == "lo" or name.startswith("hwsim"):
            continue
        base = "/sys/class/net/" + name
        wifi = os.path.exists(base + "/wireless") or os.path.exists(base + "/phy80211")
        kind = "WiFi" if wifi else ("phone/USB" if "usb" in os.path.realpath(base) else "cable")
        try:
            driver = os.path.basename(os.readlink(base + "/device/driver"))
        except OSError:
            driver = "?"
        out.append((name, kind, driver))
    return out


def network_chips_without_driver():
    """PCI network chips (class 02) that no driver took: unknown to BoBOS."""
    out = []
    for path, alias in bobmod.devices():
        if "/pci/" in path and re.search(r"bc02", alias) and not os.path.exists(path + "/driver"):
            out.append(alias)
    return out


_links = None


def links():
    """The collection's index file, WHENCE, lists files that moved or have a
    second name, as lines like
        Link: iwlwifi-so-a0-gf-a0-89.ucode -> intel/iwlwifi/iwlwifi-so-a0-gf-a0-89.ucode
    (the right side is relative to the folder of the left side).
    Returns {name: real path}. Downloaded once."""
    global _links
    if _links is None:
        _links = {}
        try:
            with urlopen(FIRMWARE_URL + "WHENCE", timeout=60) as r:
                text = r.read().decode("utf-8", "replace")
        except Exception:
            text = ""
        for m in re.finditer(r"^Link:\s*(\S+)\s*->\s*(\S+)", text, re.M):
            name, target = m.group(1), m.group(2)
            _links[name] = os.path.normpath(os.path.join(os.path.dirname(name), target))
    return _links


def download(name):
    """Download one firmware file into /lib/firmware. True if it worked.
    If WHENCE says the file lives somewhere else, we fetch it from there.
    Some files in the collection are also just a pointer to another file (a
    "symlink"): then the download is a short path, and we follow it."""
    path = name
    for _ in range(3):                  # a link can point to another link
        if path not in links():
            break
        path = links()[path]
    for _ in range(3):
        try:
            with urlopen(FIRMWARE_URL + path, timeout=60) as r:
                data = r.read()
        except urllib.error.HTTPError:
            return False                    # 404: the collection doesn't have it
        if len(data) < 200 and b"\0" not in data and data.strip().endswith(
                (b".bin", b".ucode", b".fw", b".pnvm", b".db", b".sig")):
            target = data.decode().strip()  # a pointer: relative to the folder
            path = os.path.normpath(os.path.join(os.path.dirname(path), target))
            continue
        dest = os.path.join(FIRMWARE_DIR, name)
        os.makedirs(os.path.dirname(dest), exist_ok=True)
        with open(dest + ".part", "wb") as f:
            f.write(data)
        os.replace(dest + ".part", dest)
        return True
    return False


def boot():
    """At start: tell the kernel to use our modprobe, then load the drivers
    for the hardware we find. On an installed BoBOS that hasn't cleaned up
    yet, start "drivers --clean-later" in the background."""
    try:
        with open("/proc/sys/kernel/modprobe", "w") as f:
            f.write("/usr/lib/bobos/modprobe\n")
    except OSError:
        pass
    bobmod.detect()
    # the encryption for WiFi passwords (WPA2, WPA3, old WPA). The WiFi driver
    # asks for these itself when it joins a network, but load them now anyway:
    # they're tiny, and then WiFi never depends on that request working.
    for crypto in ("ccm", "cmac", "michael_mic"):
        bobmod.load(crypto)
    if os.path.exists(INSTALLED) and not os.path.exists(CLEANED):
        subprocess.Popen([sys.executable, os.path.abspath(sys.argv[0]), "--clean-later"],
                         stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                         stderr=subprocess.DEVNULL, start_new_session=True)


def size_of(paths):
    return sum(os.path.getsize(p) for p in paths if os.path.isfile(p))


def clean(auto=False):
    """Delete WiFi drivers and firmware that this PC doesn't use.
    Only when every network chip has a working driver and none is waiting
    for firmware: then we know which ones this PC needs (the loaded ones).
    Ethernet and phone (USB) drivers are small and need no firmware: they
    stay, so a cable or a phone still works later."""
    say = (lambda *a: None) if auto else print
    if not os.path.exists(INSTALLED):
        say("Only on an installed BoBOS (the USB stick can't be changed).")
        return 1
    if network_chips_without_driver() or missing_firmware(kernel_log()) or not network_cards():
        say(NO + " Not yet: first make all network hardware work (type drivers).")
        return 1
    loaded = bobmod.loaded()
    mods = bobmod.index()

    # WiFi drivers = the ones that need cfg80211 (Linux's WiFi part), directly or not
    def wifi(name, seen=()):
        if name in ("cfg80211", "mac80211"):
            return True
        return any(wifi(d, seen + (name,)) for d in mods.get(name, ([], []))[0] if d not in seen)
    remove = [m for m in mods if m not in loaded and wifi(m)]
    files = [os.path.join(bobmod.DIR, m + ".ko") for m in remove]

    # firmware: "owners" says which drivers use each file
    owners_path = os.path.join(FIRMWARE_DIR, "owners")
    keep_lines, fw_files = [], []
    try:
        for line in open(owners_path):
            rel, users = line.rstrip("\n").split("\t")
            if any(u in loaded for u in users.split(",")):
                keep_lines.append(line)
            else:
                fw_files.append(os.path.join(FIRMWARE_DIR, rel))
    except (OSError, ValueError):
        pass

    # graphics drivers (/lib/modules/gpu, see run.sh) that aren't loaded
    gpu_dir = "/lib/modules/gpu"
    try:
        gpu = open(gpu_dir + "/order").read().split()
    except OSError:
        gpu = []
    gpu_remove = [g for g in gpu if g.replace("-", "_") not in loaded]
    files += [os.path.join(gpu_dir, g + ".ko") for g in gpu_remove]

    freed = size_of(files + fw_files)
    for f in files + fw_files:
        try:
            os.remove(f)
        except OSError:
            pass
    # write the lists again without the deleted ones
    with open(os.path.join(bobmod.DIR, "index")) as f:
        lines = [l for l in f if l.split("\t")[0] not in remove]
    with open(os.path.join(bobmod.DIR, "index"), "w") as f:
        f.writelines(lines)
    if gpu:
        with open(gpu_dir + "/order", "w") as f:
            f.write("".join(g + "\n" for g in gpu if g not in gpu_remove))
    with open(owners_path, "w") as f:
        f.writelines(keep_lines)
    kept = sorted(m for m in mods if m in loaded)
    with open(CLEANED, "w") as f:
        f.write("Cleaned %s: removed %d drivers and %d firmware files (%.0f MB). Kept: %s\n"
                % (time.strftime("%Y-%m-%d"), len(remove) + len(gpu_remove), len(fw_files),
                   freed / 1e6, " ".join(kept)))
    say(OK + " Removed %d drivers and %d firmware files this PC doesn't use (%.0f MB)."
        % (len(remove) + len(gpu_remove), len(fw_files), freed / 1e6))
    return 0


def get():
    """Download missing firmware, restart those drivers, and repeat (a driver
    sometimes asks for a second file once the first one works)."""
    log = kernel_log()
    todo = missing_firmware(log)
    if not todo:
        print(OK + " No missing firmware. " + D + "(type drivers to see your hardware)" + N)
        return 0
    if not need_network():
        print("   Plug in an Ethernet cable, or your phone by USB and turn on")
        print("   " + B + "USB tethering" + N + " (phone Settings > Hotspot), then type " + B + "net auto" + N + ".")
        return 1
    tried = set()
    for round_ in range(3):
        todo = {d: n for d, n in todo.items() if d not in tried}
        if not todo:
            break
        for driver, names in todo.items():
            tried.add(driver)
            print(B + driver + N + " needs firmware. Looking for it...")
            got = [n for n in names if download(n)]
            if got:
                print(OK + " Downloaded " + ", ".join(got))
            else:
                print(NO + " None of these are in linux-firmware: " + ", ".join(names))
                continue
            tried.discard(driver)           # it may ask for one more file
            kernel_log(clear=True)          # forget old messages
            print("   Restarting " + driver + "...")
            bobmod.unload(driver)
            time.sleep(1)
            bobmod.detect()
            time.sleep(3)                   # let the driver start and ask again
        todo = missing_firmware(kernel_log())
    show_status()
    if any(k == "WiFi" for _, k, _ in network_cards()):
        print("\nYour WiFi works now! Type " + B + "net" + N + " to pick a network.")


def show_status():
    cards = network_cards()
    print(B + "Network hardware" + N)
    for name, kind, driver in cards:
        print("  " + G + name.ljust(16) + N + kind.ljust(11) + D + "driver " + driver + N)
    if not cards:
        print("  (none working yet)")
    for driver, names in missing_firmware(kernel_log()).items():
        print("  " + Y + driver + N + " is waiting for firmware: " + D + names[0] +
              (" (or %d others)" % (len(names) - 1) if len(names) > 1 else "") + N)
        print("     Get it with " + B + "drivers get" + N + " (needs internet for a moment)")
    for alias in network_chips_without_driver():
        print("  " + NO + " A network chip BoBOS has no driver for: " + D + alias[:40] + N)
    if os.path.exists(CLEANED):
        print(D + "  " + open(CLEANED).read().strip() + N)


def main():
    a = sys.argv[1:]
    if a == ["--boot"]:
        boot()
        return 0
    if a == ["get"]:
        return get()
    if a == ["clean"]:
        return clean()
    if a == ["--clean-later"]:
        time.sleep(60)                  # let WiFi start and load its firmware
        return clean(auto=True)
    if a:
        print("Use: drivers | drivers get | drivers clean")
        return 1
    show_status()


if __name__ == "__main__":
    sys.exit(main())
