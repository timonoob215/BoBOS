#!/bin/python3
# volume - how loud this computer is: its speakers or headphones (the sound
# card itself). bobvolume is something else: how loud BoB's own sounds are,
# on top of this.
#
#   volume              show it, and change it: ← → (or - +), m = mute, Enter/q = done,
#                       or the mouse: click on the bar, or roll the wheel
#   volume 50           set it to 50 %
#   volume up / down    10 % louder / quieter
#   volume mute         sound off (again: on)
#   volume --keys       makes the laptop's volume keys work (BoBOS starts this
#                       by itself, see src/init)
#
# It uses amixer (from Linux Mint's alsa-utils, see run.sh), which talks to the
# sound card's "mixer": its volume knobs. Most cards call the main one "Master".
import glob
import os
import re
import select
import struct
import subprocess
import sys
import termios
import tty

sys.path.insert(0, "/usr/lib/bobos")
from bobface import B, D, G, N, NO, R

KNOBS = ["Master", "Speaker", "Headphone", "PCM"]   # the main knob first


def knobs():
    """the sound card's volume knobs that we know (the ones it has)"""
    try:
        out = subprocess.run(["amixer", "scontrols"], capture_output=True, text=True).stdout
    except OSError:
        return []
    have = re.findall(r"'([^']+)'", out)
    return [k for k in KNOBS if k in have]


def get(main):
    """(volume in %, muted?) of the main knob"""
    out = subprocess.run(["amixer", "sget", main], capture_output=True, text=True).stdout
    vol = re.search(r"\[(\d+)%\]", out)
    return (int(vol.group(1)) if vol else 0), "[off]" in out


def set_volume(found, percent):
    percent = min(max(percent, 0), 100)
    # the main knob changes; Speaker and Headphone stay at full (they come after
    # Master), so the main knob alone decides how loud it is
    subprocess.run(["amixer", "-q", "sset", found[0], "%d%%" % percent, "unmute"])
    return percent


def toggle_mute(found):
    subprocess.run(["amixer", "-q", "sset", found[0], "toggle"])


def bar(found):
    vol, muted = get(found[0])
    full = vol // 5                                  # 20 blocks: 5 % each
    colour = D if muted else G
    return ("  " + B + "This computer" + N + "  " + colour + "█" * full + N + D + "░" * (20 - full) + N +
            " %3d%%" % vol + (R + "  (muted)" + N if muted else ""))


BAR_COL = 18          # the bar starts in column 18: "  This computer  " is 17 letters


def interactive(found):
    print(D + "  ← → (or - +): quieter / louder   m: mute   Enter or q: done   (or the mouse)" + N)
    old = termios.tcgetattr(0)
    try:
        tty.setcbreak(0)
        print("\033[?1000h\033[?1006h", end="")      # mouse on: clicks and the wheel
        while True:
            print("\r\033[2K" + bar(found), end="", flush=True)
            k = os.read(0, 32).decode("latin-1")
            vol = get(found[0])[0]
            mouse = re.match(r"\x1b\[<(\d+);(\d+);(\d+)M", k)    # ESC [ < button ; col ; row M
            if mouse:
                button, col = int(mouse.group(1)), int(mouse.group(2))
                if button == 64:                     # wheel up: louder
                    set_volume(found, vol + 5)
                elif button == 65:                   # wheel down: quieter
                    set_volume(found, vol - 5)
                elif button == 0 and BAR_COL <= col < BAR_COL + 20:   # a click on the bar
                    set_volume(found, (col - BAR_COL + 1) * 5)
                continue
            if k in ("\x1b[D", "-", "\x1b[B"):
                set_volume(found, vol - 5)
            elif k in ("\x1b[C", "+", "=", "\x1b[A"):
                set_volume(found, vol + 5)
            elif k.lower() == "m":
                toggle_mute(found)
            elif k in ("\n", "\r", "q", "Q", "\x1b"):
                break
    finally:
        print("\033[?1000l\033[?1006l", end="")    # mouse off again
        termios.tcsetattr(0, termios.TCSADRAIN, old)
        print()


def keys(found):
    """Watch every keyboard for the volume keys (Linux names them 113 mute,
    114 quieter, 115 louder) and change the volume. Reading the keyboards
    this way doesn't take the keys from anybody: they still go to the screen."""
    devs = []
    for path in glob.glob("/dev/input/event*"):
        try:
            devs.append(os.open(path, os.O_RDONLY))
        except OSError:
            pass
    size = struct.calcsize("llHHi")                  # one "event": time, type, code, value
    while devs:
        for fd in select.select(devs, [], [])[0]:
            try:
                data = os.read(fd, size * 64)
            except OSError:                          # (a USB keyboard unplugged)
                data = b""
            if not data:
                devs.remove(fd)
                os.close(fd)
                continue
            for i in range(0, len(data) - size + 1, size):
                _, _, kind, code, value = struct.unpack("llHHi", data[i:i + size])
                if kind != 1 or value == 0:          # 1 = a key; value 0 = let go
                    continue
                if code == 113 and value == 1:
                    toggle_mute(found)
                elif code in (114, 115):             # (held down: it repeats, value 2)
                    set_volume(found, get(found[0])[0] + (5 if code == 115 else -5))


def main():
    found = knobs()
    if not found:
        print(NO + " No sound card volume found (is there a sound card? see: drivers).")
        return 1
    a = sys.argv[1:]
    if not a:
        if sys.stdin.isatty():
            interactive(found)
        else:
            print(bar(found))
    elif a[0] == "--keys":
        keys(found)
    elif a[0] == "up":
        set_volume(found, get(found[0])[0] + 10)
        print(bar(found))
    elif a[0] == "down":
        set_volume(found, get(found[0])[0] - 10)
        print(bar(found))
    elif a[0] == "mute":
        toggle_mute(found)
        print(bar(found))
    elif a[0].rstrip("%").isdigit():
        set_volume(found, int(a[0].rstrip("%")))
        print(bar(found))
    else:
        print("Use: volume | volume 50 | volume up | volume down | volume mute")
        return 1
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        print()
