#!/bin/python3
# net - BoBOS network settings.
#
#   net            see the network and change settings (menu)
#   net wifi       choose a WiFi network (asks for the password if it has one)
#   net status     just show the network
#   net auto       connect automatically (DHCP, remembered WiFi) - done at start
#   net test       is the internet working?
#
# WiFi needs addwifi.sh (run once on your PC). QEMU has no real WiFi, so the
# menu can also make "practice WiFi": pretend networks, to try it in QEMU.
#
# WiFi can be switched off two ways ("RF-kill"): by software (BoBOS switches it
# back on by itself) or by the laptop (airplane key / WiFi switch: only you can).
#
# Words: "DHCP" = the network gives BoBOS an address by itself.
# "Gateway" = the way out to the internet. "DNS" = turns names (google.com)
# into addresses (142.250.0.1).
import getpass
import os
import socket
import subprocess
import sys
import time

sys.path.insert(0, "/usr/lib/bobos")
from bobface import B, D, G, N, NO, OK, R, Y, show, menu, ask_line

DHCP_SCRIPT = "/usr/lib/bobos/udhcpc.sh"
WPA_CTRL = "/run/wpa_supplicant"                     # where wpa_cli talks to wpa_supplicant
WIFI_CONF = "/root/.config/bobos/wifi.conf"         # remembered networks (saved in home.img)
PRACTICE = "/run/bobos-practice"                    # practice WiFi's files


def run(cmd):
    """Run a command, return (exit code, output)."""
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    return p.returncode, p.stdout.strip()


def practice_aps():
    """The pretend radios that are being practice networks (not for you to use)."""
    return read(PRACTICE + "/aps").split()


def cards():
    """Network cards, from /sys/class/net (lo = the computer talking to itself)."""
    try:
        return sorted(n for n in os.listdir("/sys/class/net")
                      if n != "lo" and not n.startswith("hwsim") and n not in practice_aps())
    except OSError:
        return []


def wifi_cards():
    return [c for c in cards() if kind(c) == "WiFi"]


def radio_on():
    """Switch WiFi on if software switched it off. Linux lists every radio
    (WiFi, Bluetooth...) in /sys/class/rfkill: "soft" 1 = off by software (we
    write 0 = on), "hard" 1 = off by the laptop itself (airplane key, a switch,
    or the BIOS), which software can't change.
    Returns True if WiFi is still switched off by the laptop."""
    hard = False
    for r in sorted(os.listdir("/sys/class/rfkill")) if os.path.isdir("/sys/class/rfkill") else []:
        base = "/sys/class/rfkill/" + r
        if read(base + "/type") not in ("wlan", "all"):
            continue
        if read(base + "/soft") == "1":
            try:
                with open(base + "/soft", "w") as f:
                    f.write("0")
            except OSError:
                pass
        if read(base + "/hard") == "1":
            hard = True
    return hard


AIRPLANE = ["WiFi is switched off by the laptop itself.",
            "Press the key with an " + B + "airplane" + N + " or " + B + "radio tower" + N + " picture",
            "(Dells: often PrtScr, Home or F12, maybe with Fn),",
            "or the WiFi switch on its side, then try again.",
            D + "Key does nothing? Turn airplane mode off in Mint" + N,
            D + "or Windows on this laptop, then restart into BoBOS." + N]


def missing_firmware():
    """Firmware files the WiFi chip asked for and didn't get (from the kernel's log)."""
    import re
    code, log = run(["dmesg"])
    return sorted(set(re.findall(r"Direct firmware load for (\S+) failed", log)))


def read(path, default=""):
    try:
        return open(path).read().strip()
    except OSError:
        return default


def is_on(card):
    """Is the card switched on? (bit 1 of its "flags" = UP). Not the same as
    "operstate": a WiFi card that's on but hasn't joined a network, or a cable
    port with no cable, is on but not "up" yet."""
    try:
        return int(read("/sys/class/net/%s/flags" % card, "0"), 16) & 1 == 1
    except ValueError:
        return False


def address(card):
    code, out = run(["ip", "-4", "-o", "addr", "show", "dev", card])
    for word in out.split():
        if "/" in word and word[0].isdigit():
            return word
    return ""


def gateway():
    code, out = run(["ip", "route"])
    for line in out.splitlines():
        parts = line.split()
        if parts[:1] == ["default"] and "via" in parts:
            return parts[parts.index("via") + 1]
    return ""


def dns_servers():
    return [l.split()[1] for l in read("/etc/resolv.conf").splitlines()
            if l.startswith("nameserver") and len(l.split()) > 1]


def kind(card):
    if os.path.isdir("/sys/class/net/%s/wireless" % card):
        return "WiFi"
    return "cable"


def status():
    lines = [B + "Network" + N]
    found = cards()
    if not found:
        lines += [R + "No network card found." + N,
                  "The driver (e1000) may be missing:",
                  "run ./run.sh again on your PC."]
        show(lines, "sad", size=8)
        return
    for c in found:
        up = read("/sys/class/net/%s/operstate" % c) == "up"
        ip = address(c)
        if not is_on(c):
            state = R + "off" + N
        elif up and ip:
            state = G + "connected" + N
        elif kind(c) == "WiFi" and wifi_status(c).get("wpa_state") != "COMPLETED":
            state = Y + "on, not connected: " + B + "net wifi" + N
        elif up:
            state = Y + "no address" + N
        else:
            state = Y + "on, no cable plugged in" + N
        lines.append("%s%s%s (%s): %s" % (B, c, N, kind(c), state))
        if kind(c) == "WiFi":
            net = wifi_status(c).get("ssid")
            lines.append("  WiFi: " + (G + net + N if net else "not connected"))
        lines.append("  address: " + (ip or "-"))
        lines.append("  card id: " + read("/sys/class/net/%s/address" % c, "-"))
    lines.append("gateway: " + (gateway() or "-"))
    lines.append("DNS: " + (", ".join(dns_servers()) or "-"))
    if not any(kind(c) == "WiFi" for c in found):
        lines.append(D + "No WiFi card working. On a real PC type" + N)
        lines.append(D + "drivers (in QEMU: try Practice WiFi)." + N)
    elif radio_on():
        lines.append(Y + "WiFi is off: press the airplane key" + N)
    show(lines, "happy" if gateway() else "sad", size=8)


def auto(card=None, quiet=False):
    """DHCP: ask the network for an address. WiFi cards first join a remembered network."""
    ok = False
    for c in ([card] if card else cards()):
        wifi = kind(c) == "WiFi"
        if wifi and wifi_status(c).get("wpa_state") != "COMPLETED":
            # a WiFi card must first JOIN a network (name + password), or
            # nobody answers: join a remembered one, or say how to choose one
            if not remembered() or not start_wifi(c) or not wait_wifi(c, 15):
                if card and not quiet:
                    print(NO + " %s isn't connected to a WiFi network yet: choose one with  %snet wifi%s"
                          % (c, B, N))
                continue
        run(["ip", "link", "set", c, "up"])
        if not quiet:
            print("Asking the network for an address on %s..." % c)
        # WiFi routers can take longer to answer than a cable: wait up to ~30 s
        tries, gap = ("10", "3") if wifi else ("5", "2")
        code, out = run(["udhcpc", "-i", c, "-n", "-q", "-t", tries, "-T", gap, "-s", DHCP_SCRIPT])
        if code == 0 and address(c):
            ok = True
            if not quiet:
                print(OK + " %s got %s" % (c, address(c)))
        elif not quiet:
            print(NO + " %s: no answer from the network." % c)
            if wifi:
                print(D + "  Joined the WiFi, but the router gave no address. Try  net wifi  again;" + N)
                print(D + "  if it keeps happening, the router may block new devices (MAC filter)." + N)
    return ok


# ---------------- WiFi ----------------
# wpa_supplicant runs in the background and does the WiFi work; we talk to it
# with wpa_cli ("scan", "add_network", ...). It saves networks in WIFI_CONF.

def wpa(card, *args):
    return run(["wpa_cli", "-p", WPA_CTRL, "-i", card] + list(args))


def remembered():
    return "network={" in read(WIFI_CONF)


def start_wifi(card):
    """Start wpa_supplicant for this card (if it isn't running yet)."""
    if os.path.exists(os.path.join(WPA_CTRL, card)):
        return True
    if not os.path.exists("/usr/sbin/wpa_supplicant"):
        print(NO + " WiFi programs missing: run  bash addwifi.sh  on your PC, then ./run.sh")
        return False
    os.makedirs(os.path.dirname(WIFI_CONF), exist_ok=True)
    if not os.path.exists(WIFI_CONF):
        with open(WIFI_CONF, "w") as f:
            f.write("ctrl_interface=%s\nupdate_config=1\n" % WPA_CTRL)
        os.chmod(WIFI_CONF, 0o600)               # it holds WiFi passwords
    if radio_on():                                # off by the laptop: tell how to switch it on
        show([R + "WiFi is off" + N] + AIRPLANE, "sad", size=8)
        return False
    code, out = run(["ip", "link", "set", card, "up"])
    if code != 0:                                 # the card won't turn on
        if "RF-kill" in out or "rfkill" in out.lower():
            show([R + "WiFi is off" + N] + AIRPLANE, "sad", size=8)
        else:
            lines = [R + "The WiFi card won't turn on." + N, D + out[-80:] + N]
            if missing_firmware():
                lines += ["It needs its firmware. Connect a cable, or your",
                          "phone by USB (USB tethering on), then type",
                          B + "drivers get" + N + " and " + B + "net wifi" + N + " again."]
            show(lines, "sad", size=8)
        return False
    code, out = run(["wpa_supplicant", "-B", "-i", card, "-c", WIFI_CONF, "-D", "nl80211"])
    for _ in range(20):
        if os.path.exists(os.path.join(WPA_CTRL, card)):
            return True
        time.sleep(0.25)
    print(NO + " WiFi didn't start: " + out[-200:])
    return False


def wifi_status(card):
    if not os.path.exists(os.path.join(WPA_CTRL, card)):
        return {}
    code, out = wpa(card, "status")
    return dict(l.split("=", 1) for l in out.splitlines() if "=" in l)


def wait_wifi(card, seconds):
    end = time.time() + seconds
    while time.time() < end:
        if wifi_status(card).get("wpa_state") == "COMPLETED":
            return True
        time.sleep(0.5)
    return False


def bars(level):
    """Signal strength (dBm: closer to 0 = stronger) as bars."""
    level = int(level)
    n = 4 if level >= -55 else 3 if level >= -67 else 2 if level >= -75 else 1
    return G + "▂▄▆█"[:n] + N + D + "▂▄▆█"[n:] + N


def scan(card):
    """Look for WiFi networks: [(name, signal, has a password?)] strongest first."""
    wpa(card, "scan")
    found = {}
    for _ in range(12):                      # results come in over a few seconds
        time.sleep(0.5)
        code, out = wpa(card, "scan_results")
        for line in out.splitlines()[1:]:
            parts = line.split("\t")
            if len(parts) < 5 or not parts[4]:
                continue                     # no name = hidden network
            name, level, flags = parts[4], int(parts[2]), parts[3]
            secured = any(k in flags for k in ("WPA", "RSN", "SAE", "WEP"))
            if name not in found or level > found[name][0]:
                found[name] = (level, secured, "WEP" in flags)
    return sorted(((n,) + v for n, v in found.items()), key=lambda x: -x[1])


def join(card, name, secured, wep=False):
    """Connect to a network; asks for the password if it needs one."""
    if wep:
        return print(NO + " %s uses WEP, an old broken kind of password. BoBOS doesn't do WEP." % name)
    password = ""
    if secured:
        while True:
            try:
                password = getpass.getpass("Password for %s (hidden while you type): " % name)
            except (EOFError, KeyboardInterrupt):
                print()
                return
            if 8 <= len(password) <= 63:
                break
            print(NO + " WiFi passwords have 8 to 63 characters.")
    # forget an older entry for the same network, then add it again
    code, out = wpa(card, "list_networks")
    for line in out.splitlines()[1:]:
        parts = line.split("\t")
        if len(parts) > 1 and parts[1] == name:
            wpa(card, "remove_network", parts[0])
    code, nid = wpa(card, "add_network")
    nid = nid.splitlines()[-1].strip()
    wpa(card, "set_network", nid, "ssid", '"%s"' % name)
    if secured:
        code, out = wpa(card, "set_network", nid, "psk", '"%s"' % password)
        if "FAIL" in out:
            wpa(card, "remove_network", nid)
            return print(NO + " That password can't be used.")
    else:
        wpa(card, "set_network", nid, "key_mgmt", "NONE")
    wpa(card, "select_network", nid)
    print("Connecting to %s..." % name)
    if not wait_wifi(card, 25):
        wpa(card, "remove_network", nid)
        wpa(card, "save_config")
        show([R + "Couldn't connect to " + name + "." + N,
              "Wrong password, or the network is",
              "too far away. Try again?"], "sad", size=8)
        return
    wpa(card, "enable_network", "all")       # remembered networks may join later too
    wpa(card, "save_config")
    print(OK + " Joined %s. Asking for an address..." % name)
    auto(card)


def wifi_menu():
    found = wifi_cards()
    if not found:
        fw = missing_firmware()
        if fw:                                    # the chip is there, its firmware isn't
            show([B + "WiFi" + N, R + "Your WiFi chip needs its firmware" + N,
                  D + "(" + fw[0][:40] + ")" + N,
                  "Connect a cable, or your phone by USB",
                  "(USB tethering on), then type " + B + "drivers get" + N,
                  "and " + B + "net wifi" + N + " again."], "sad", size=8)
        else:
            show([B + "WiFi" + N, R + "No WiFi card working." + N,
                  "On a real PC, type " + B + "drivers" + N + ": it finds",
                  "your WiFi chip and gets what it needs.",
                  "In QEMU, choose " + B + "Practice WiFi" + N + " instead."], "sad", size=8)
        return
    card = found[0]
    if not start_wifi(card):
        return
    while True:
        print("Looking for WiFi networks...")
        nets = scan(card)
        now = wifi_status(card).get("ssid")
        print()
        print(B + "WiFi networks" + N + D + "   (🔒 = needs a password)" + N)
        if not nets:
            print("  none found")
        for i, (name, level, secured, wep) in enumerate(nets, 1):
            mark = G + "  <- connected" + N if name == now else ""
            print("  %s%2d%s  %s  %s %s%s" % (G, i, N, bars(level), "🔒" if secured else "  ", name, mark))
        print("  %s r%s  search again    %s q%s  back" % (G, N, G, N))
        try:
            choice = input(B + "Choose a network: " + N).strip().lower()
        except EOFError:
            return
        if choice == "r":
            continue
        if choice.isdigit() and 1 <= int(choice) <= len(nets):
            name, level, secured, wep = nets[int(choice) - 1]
            return join(card, name, secured, wep)
        return


def practice_wifi():
    """Make pretend WiFi networks with Linux's pretend radio (mac80211_hwsim):
    BoB-Home (password: bobisgreen) and BoB-Cafe (no password). They have no
    internet; they are for trying WiFi in QEMU."""
    if practice_aps():
        return print(OK + " Practice WiFi is already on. Choose WiFi in the menu.")
    order = read("/lib/modules/wifi/order").split()
    if not order or not os.path.exists("/usr/sbin/hostapd"):
        return print(NO + " Needs addwifi.sh: run  bash addwifi.sh  on your PC, then ./run.sh")
    before = set(cards())
    for m in order:
        args = ["insmod", "/lib/modules/wifi/%s.ko" % m]
        if m == "mac80211_hwsim":
            args.append("radios=3")              # 3 pretend radios: 1 for you, 2 networks
        run(args)
    time.sleep(1)
    new = sorted(c for c in set(cards()) - before if kind(c) == "WiFi")
    if len(new) < 3:
        return print(NO + " The pretend radios didn't appear.")
    you, home, cafe = new[0], new[1], new[2]
    os.makedirs(PRACTICE, exist_ok=True)
    nets = [(home, "BoB-Home", 1, "192.168.50", "bobisgreen"), (cafe, "BoB-Cafe", 6, "192.168.60", None)]
    for card, name, channel, prefix, password in nets:
        conf = "interface=%s\ndriver=nl80211\nssid=%s\nhw_mode=g\nchannel=%d\n" % (card, name, channel)
        if password:
            conf += "wpa=2\nwpa_passphrase=%s\nwpa_key_mgmt=WPA-PSK\nrsn_pairwise=CCMP\n" % password
        with open("%s/%s.conf" % (PRACTICE, card), "w") as f:
            f.write(conf)
        run(["hostapd", "-B", "%s/%s.conf" % (PRACTICE, card)])
        run(["ip", "addr", "add", prefix + ".1/24", "dev", card])
        # a tiny DHCP server, so joining it gives an address (no internet, no DNS)
        with open("%s/%s.dhcp" % (PRACTICE, card), "w") as f:
            f.write("start %s.100\nend %s.150\ninterface %s\nopt subnet 255.255.255.0\n"
                    "lease_file %s/%s.leases\n" % (prefix, prefix, card, PRACTICE, card))
        open("%s/%s.leases" % (PRACTICE, card), "a").close()
        run(["udhcpd", "%s/%s.dhcp" % (PRACTICE, card)])
    with open(PRACTICE + "/aps", "w") as f:
        f.write(home + " " + cafe)
    show([G + "Practice WiFi is on!" + N,
          "Your pretend WiFi card: " + you,
          "Networks: " + B + "BoB-Home" + N + " (password: bobisgreen)",
          "          " + B + "BoB-Cafe" + N + " (no password)",
          D + "They have no internet: your cable" + N,
          D + "still does that." + N], "happy", size=8)


def fixed():
    found = cards()
    if not found:
        return print(NO + " No network card.")
    card = found[0] if len(found) == 1 else ask_line("Card", found[0])
    print(D + "In QEMU: address 10.0.2.15/24, gateway 10.0.2.2, DNS 10.0.2.3" + N)
    ip = ask_line("Address (like 192.168.1.50/24)", address(card) or "10.0.2.15/24")
    gw = ask_line("Gateway", gateway() or "10.0.2.2")
    if "/" not in ip:
        ip += "/24"
    run(["ip", "addr", "flush", "dev", card])
    run(["ip", "link", "set", card, "up"])
    code, out = run(["ip", "addr", "add", ip, "dev", card])
    if code != 0:
        return print(NO + " " + out)
    while run(["ip", "route", "del", "default"])[0] == 0:
        pass
    code, out = run(["ip", "route", "add", "default", "via", gw, "dev", card])
    print((OK + " Done.") if code == 0 else (NO + " Gateway: " + out))


def set_dns():
    now = " ".join(dns_servers()) or "10.0.2.3"
    print(D + "Examples: 1.1.1.1 (Cloudflare), 8.8.8.8 (Google), 10.0.2.3 (QEMU)" + N)
    servers = ask_line("DNS servers, with spaces between", now).split()
    with open("/etc/resolv.conf", "w") as f:
        for s in servers:
            f.write("nameserver %s\n" % s)
    print(OK + " DNS set to " + ", ".join(servers))


def test():
    print(B + "Testing the internet..." + N)
    good = True
    gw = gateway()
    if gw:
        print(OK + " gateway " + gw)
    else:
        print(NO + " no gateway (no way out). Try: net auto")
        good = False
    try:
        t = time.time()
        addr = socket.gethostbyname("google.com")
        print(OK + " names work: google.com = %s (%d ms)" % (addr, (time.time() - t) * 1000))
    except OSError:
        print(NO + " names don't work (DNS). Try a DNS server like 1.1.1.1")
        good = False
    try:
        t = time.time()
        socket.create_connection(("1.1.1.1", 443), timeout=5).close()
        print(OK + " the internet answers (%d ms)" % ((time.time() - t) * 1000))
    except OSError:
        print(NO + " no answer from the internet")
        good = False
    show([G + "Internet works!" + N] if good else [R + "Something is missing." + N],
         "happy" if good else "sad", size=8)


def card_on_off():
    found = cards()
    if not found:
        return print(NO + " No network card.")
    card = found[0] if len(found) == 1 else ask_line("Card", found[0])
    if is_on(card):
        run(["ip", "link", "set", card, "down"])
        print(OK + " %s is off." % card)
    else:
        auto(card)


def main():
    args = sys.argv[1:]
    if args == ["auto"]:
        return 0 if auto(quiet=True) else 1
    if args == ["status"]:
        return status()
    if args == ["test"]:
        return test()
    if args == ["wifi"]:
        return wifi_menu()
    if args:
        print("usage: net [wifi|status|auto|test]")
        return 1
    while True:
        status()
        choice = menu("Network settings", [
            ("1", "Connect automatically (DHCP)"),
            ("2", "Set a fixed address"),
            ("3", "Change DNS servers"),
            ("4", "Test the internet"),
            ("5", "Turn the card off / on"),
            ("6", "WiFi: choose a network"),
            ("7", "Practice WiFi (pretend networks, to try WiFi in QEMU)"),
            ("q", "Quit"),
        ])
        if choice == "1":
            auto()
        elif choice == "2":
            fixed()
        elif choice == "3":
            set_dns()
        elif choice == "4":
            test()
        elif choice == "5":
            card_on_off()
        elif choice == "6":
            wifi_menu()
        elif choice == "7":
            practice_wifi()
        elif choice in ("q", "quit", ""):
            break
        print()


if __name__ == "__main__":
    sys.exit(main())
