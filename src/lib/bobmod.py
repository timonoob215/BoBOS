# bobmod.py - find and load kernel drivers ("modules") for the hardware.
# Used by the "drivers" command and by /usr/lib/bobos/modprobe.
#
# How Linux knows which driver fits which hardware:
#   Every device has an ID text, its "modalias", in /sys. A WiFi chip might say
#     pci:v00008086d0000A0F0sv00008086sd00000074bc02sc80i00
#   (v = vendor 8086 = Intel, d = device A0F0, bc 02 = network...).
#   Every driver lists patterns of the IDs it handles, like
#     pci:v00008086d0000A0F0sv*sd*bc*sc*i*      (* = anything)
#   If a device's ID matches a pattern, that driver is the right one.
# run.sh wrote those patterns into /lib/modules/net/index for us.
import fnmatch
import glob
import os
import subprocess

DIR = "/lib/modules/net"


def index():
    """{name: (needs, patterns)} from the index file."""
    mods = {}
    try:
        for line in open(os.path.join(DIR, "index")):
            parts = line.rstrip("\n").split("\t")
            if len(parts) == 3:
                name, needs, aliases = parts
                mods[name] = ([d for d in needs.split(",") if d], aliases.split())
    except OSError:
        pass
    return mods


def loaded():
    """Names of the drivers already in the kernel (/proc/modules)."""
    try:
        return {line.split()[0] for line in open("/proc/modules")}
    except OSError:
        return set()


def resolve(name, mods=None):
    """A driver name, or a hardware ID / alias like "crypto-ccm" -> driver name."""
    mods = mods if mods is not None else index()
    name = name.replace("-", "_") if name.replace("-", "_") in mods else name
    if name in mods:
        return name
    for mod, (_, patterns) in mods.items():
        if any(fnmatch.fnmatchcase(name, p) for p in patterns):
            return mod
    # encryption asked for as "crypto-ccm(aes)": the ccm driver ("crypto-ccm")
    if "(" in name:
        return resolve(name.split("(")[0], mods)
    return None


def load(name, mods=None, quiet=True):
    """Load a driver and, first, the drivers it needs. True if it's in the kernel."""
    mods = mods if mods is not None else index()
    mod = resolve(name, mods)
    if not mod:
        return load_spare(name)
    for dep in mods[mod][0]:
        load(dep, mods, quiet)
    if mod in loaded():
        return True
    r = subprocess.run(["insmod", os.path.join(DIR, mod + ".ko")],
                       stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    if r.returncode != 0 and not quiet:
        print("  insmod %s: %s" % (mod, r.stderr.decode(errors="replace").strip()))
    return mod in loaded()


def load_spare(name):
    """Not in our index: maybe practice WiFi's folder has it (addwifi.sh puts the
    WiFi encryption parts there). The kernel asks for names like "crypto-ccm(aes)":
    the file is ccm.ko."""
    base = name.split("(")[0]
    if base.startswith("crypto-"):
        base = base[len("crypto-"):]
    base = base.replace("-", "_")
    path = "/lib/modules/wifi/%s.ko" % base
    if not os.path.exists(path):
        return False
    if base not in loaded():
        subprocess.run(["insmod", path], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return base in loaded()


def unload(mod):
    """Remove a driver, after first removing the drivers that use it.
    (/proc/modules lists, for each driver, who is using it.)"""
    users = {}
    try:
        for line in open("/proc/modules"):
            p = line.split()
            users[p[0]] = [u for u in p[3].split(",") if u and u != "-"]
    except OSError:
        return
    for u in users.get(mod, []):
        unload(u)
    subprocess.run(["rmmod", mod], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def devices():
    """IDs of the PCI and USB devices in this computer: [(sysfs path, modalias)]."""
    out = []
    for path in glob.glob("/sys/bus/pci/devices/*") + glob.glob("/sys/bus/usb/devices/*"):
        try:
            out.append((path, open(path + "/modalias").read().strip()))
        except OSError:
            pass
    return out


def detect(quiet=True):
    """Load a driver for every device that has one in our index.
    Returns [(device path, driver)]."""
    mods = index()
    found = []
    for path, alias in devices():
        mod = resolve(alias, mods)
        if mod:
            load(mod, mods, quiet)
            found.append((path, mod))
    return found
