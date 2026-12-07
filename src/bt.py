#!/bin/python3
# bt - BoBOS Bluetooth settings.
#
#   bt          see Bluetooth and change settings (menu)
#   bt on/off   turn Bluetooth on or off
#   bt scan     look for Bluetooth devices nearby
#
# How it works (no extra programs needed):
#  - /sys/class/bluetooth lists Bluetooth adapters ("hci0", "hci1"...)
#  - /sys/class/rfkill is the kernel's on/off switch for radios (WiFi, Bluetooth)
#  - scanning talks to the adapter directly with an "HCI socket" (the language
#    Bluetooth chips speak), from Python.
# QEMU (the BoBOS window) has no Bluetooth, so there it says "no adapter".
import fcntl
import os
import select
import socket
import struct
import sys
import time

sys.path.insert(0, "/usr/lib/bobos")
from bobface import B, D, G, N, NO, OK, R, Y, show, menu

HCIDEVUP = 0x400448C9      # "switch adapter on"  (ioctl numbers from the Linux kernel)
HCIDEVDOWN = 0x400448CA    # "switch adapter off"


def adapters():
    try:
        return sorted(a for a in os.listdir("/sys/class/bluetooth") if a.startswith("hci") and ":" not in a)
    except OSError:
        return []


def read(path, default=""):
    try:
        return open(path).read().strip()
    except OSError:
        return default


def radio_switches():
    """The kernel's Bluetooth on/off switches: [(path, blocked by software?, blocked by a hardware switch?)]"""
    out = []
    base = "/sys/class/rfkill"
    for r in sorted(os.listdir(base)) if os.path.isdir(base) else []:
        if read(os.path.join(base, r, "type")) == "bluetooth":
            out.append((os.path.join(base, r), read(os.path.join(base, r, "soft")) == "1",
                        read(os.path.join(base, r, "hard")) == "1"))
    return out


def hci_socket(dev=0):
    if not hasattr(socket, "AF_BLUETOOTH"):
        raise OSError("this Python has no Bluetooth support")
    s = socket.socket(socket.AF_BLUETOOTH, socket.SOCK_RAW, socket.BTPROTO_HCI)
    s.bind((dev,))
    return s


def power(on):
    """Turn Bluetooth on/off: the radio switch + the adapter itself."""
    for path, soft, hard in radio_switches():
        try:
            with open(os.path.join(path, "soft"), "w") as f:
                f.write("0" if on else "1")
        except OSError:
            pass
        if on and hard:
            print(NO + " A hardware switch (or Fn key) has Bluetooth off.")
    for a in adapters():
        try:
            s = hci_socket(int(a[3:]))
            fcntl.ioctl(s.fileno(), HCIDEVUP if on else HCIDEVDOWN, int(a[3:]))
            s.close()
        except OSError as e:
            if e.errno not in (114, 77):        # 114 = already on, 77 = already off
                print(NO + " %s: %s" % (a, e.strerror or e))
    print(OK + " Bluetooth is " + ("on" if on else "off") + ".")


def status():
    found = adapters()
    if not found:
        show([B + "Bluetooth" + N,
              R + "No Bluetooth adapter found." + N,
              "QEMU (the BoBOS window) can't give",
              "BoBOS one. On a computer with",
              "Bluetooth it shows up here."], "sad", size=8)
        return False
    lines = [B + "Bluetooth" + N]
    switches = radio_switches()
    for a in found:
        addr = read("/sys/class/bluetooth/%s/address" % a, "?")
        lines.append("%s%s%s  %s" % (B, a, N, addr))
    if switches:
        blocked = any(s or h for _, s, h in switches)
        lines.append("radio: " + (R + "off" + N if blocked else G + "on" + N))
    show(lines, "happy", size=8)
    return True


def scan(seconds=10):
    """Ask the adapter to look for nearby devices (classic Bluetooth 'inquiry')."""
    found = adapters()
    if not found:
        return status()
    print("Looking for devices for %d seconds (make them visible / pairable)..." % seconds)
    try:
        s = hci_socket(int(found[0][3:]))
    except OSError as e:
        return print(NO + " Can't talk to the adapter: %s" % e)
    # only let "events" (answers from the chip) through: type mask bit 4, all events
    s.setsockopt(socket.SOL_HCI, socket.HCI_FILTER, struct.pack("<IIIH", 1 << 4, 0xFFFFFFFF, 0xFFFFFFFF, 0))
    # command "Inquiry": opcode 0x0401, general access code 9E8B33, length (x1.28 s), no limit
    length = max(1, min(48, int(seconds / 1.28)))
    s.send(bytes([0x01, 0x01, 0x04, 0x05, 0x33, 0x8B, 0x9E, length, 0x00]))
    devices = {}
    end = time.time() + seconds + 3
    while time.time() < end:
        r, _, _ = select.select([s], [], [], 0.5)
        if not r:
            continue
        pkt = s.recv(258)
        if len(pkt) < 3 or pkt[0] != 0x04:
            continue
        event, data = pkt[1], pkt[3:]
        if event == 0x01:                                  # inquiry complete
            break
        if event in (0x02, 0x22, 0x2F) and data:           # found device(s)
            n = data[0] if event != 0x2F else 1
            for i in range(n):
                raw = data[1 + 6 * i: 7 + 6 * i]
                addr = ":".join("%02X" % b for b in reversed(raw))
                name = devices.get(addr, "")
                if event == 0x2F:                          # extended answer can carry the name
                    eir = data[15:]
                    j = 0
                    while j < len(eir) and eir[j]:
                        ln, typ = eir[j], eir[j + 1] if j + 1 < len(eir) else 0
                        if typ in (0x08, 0x09):
                            name = eir[j + 2: j + 1 + ln].decode("utf-8", "replace")
                        j += ln + 1
                devices[addr] = name
                print("  " + G + "found" + N + " " + addr + ("  " + name if name else ""))
    s.close()
    if devices:
        show([G + "%d device(s) found." % len(devices) + N,
              D + "(Pairing is not in BoBOS yet.)" + N], "happy", size=8)
    else:
        show(["No devices found.", D + "Is the other device visible?" + N], "sad", size=8)


def main():
    args = sys.argv[1:]
    if args in (["on"], ["off"]):
        return power(args[0] == "on")
    if args == ["scan"]:
        return scan()
    if args:
        print("usage: bt [on|off|scan]")
        return 1
    while True:
        if not status():
            return
        choice = menu("Bluetooth settings", [
            ("1", "Turn Bluetooth on"),
            ("2", "Turn Bluetooth off"),
            ("3", "Look for devices nearby"),
            ("q", "Quit"),
        ])
        if choice == "1":
            power(True)
        elif choice == "2":
            power(False)
        elif choice == "3":
            scan()
        elif choice in ("q", "quit", ""):
            break
        print()


if __name__ == "__main__":
    sys.exit(main())
