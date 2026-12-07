#!/bin/bash
# addwifi.sh - put WiFi into BoBOS (like addlangs.sh puts in Python).
#
# Run it once on your Linux Mint:   bash ~/BoBOS/addwifi.sh
# Then ./run.sh as usual, and in BoBOS:  net  ->  WiFi
#
# What it copies into rootfs/:
#  - wpa_supplicant + wpa_cli: the program that joins WiFi networks (Linux Mint
#    uses the same one), plus the shared libraries (.so files) they need
#  - hostapd: the program that MAKES a WiFi network. BoBOS uses it for
#    "practice WiFi": pretend networks to try WiFi in QEMU
#  - kernel modules for WiFi (cfg80211, mac80211, the ccm/cmac encryption for
#    WiFi passwords) and mac80211_hwsim, a pretend WiFi radio built into Linux.
#    They must match vmlinuz's version.
set -e
cd "$(dirname "$(readlink -f "$0")")"   # work in the folder this script is in
R="${ROOTFS:-$PWD/rootfs}"
ARCH=x86_64-linux-gnu

# 1. Install what's missing on your PC (no apt update: the Spotify repo breaks it)
need=""
command -v wpa_supplicant >/dev/null || [ -x /usr/sbin/wpa_supplicant ] || need="$need wpasupplicant"
command -v hostapd >/dev/null || [ -x /usr/sbin/hostapd ] || need="$need hostapd"
command -v modinfo >/dev/null || [ -x /usr/sbin/modinfo ] || need="$need kmod"
if [ -n "$need" ]; then sudo apt install -y $need; fi
export PATH="$PATH:/usr/sbin:/sbin"

mkdir -p "$R/usr/sbin" "$R/usr/lib/$ARCH" "$R/lib/modules/wifi"
put_libs() {   # copy every shared library a program needs (same idea as addlangs.sh)
    ldd "$1" 2>/dev/null | grep -o '/[^ ]*' | while read -r lib; do
        if [ -e "$lib" ]; then cp -L "$lib" "$R/usr/lib/$ARCH/$(basename "$lib")"; fi
    done
}

# 2. The WiFi programs
for prog in wpa_supplicant wpa_cli hostapd; do
    src=$(command -v $prog)
    echo "* $prog"
    cp -L "$src" "$R/usr/sbin/$prog"
    put_libs "$src"
    ln -sf ../usr/sbin/$prog "$R/bin/$prog"
done

# 3. The kernel parts, for the same kernel version as vmlinuz.
#    A module can need other modules first ("depends"), so we follow that list
#    and write the order to load them in: lib/modules/wifi/order
KVER=$(file -bL vmlinuz | sed -n 's/.*version \([^ ]*\).*/\1/p')
MODDIR="${MODDIR:-/lib/modules/$KVER}"
[ -d "$MODDIR" ] || { echo "No kernel modules for $KVER on this PC ($MODDIR)."; exit 1; }
ORDER="$R/lib/modules/wifi/order"
: > "$ORDER"
add_module() {
    local name=$1 file dep
    grep -qx "$name" "$ORDER" && return 0
    file=$(find "$MODDIR" -name "$name.ko*" | head -1)
    [ -n "$file" ] || { echo "Note: kernel module $name not found for $KVER"; return 0; }
    for dep in $(modinfo -F depends "$file" | tr ',' ' '); do add_module "$dep"; done
    case "$file" in
        *.zst) zstd -q -d -c "$file" > "$R/lib/modules/wifi/$name.ko" ;;
        *.xz)  xz -d -c "$file" > "$R/lib/modules/wifi/$name.ko" ;;
        *)     cp "$file" "$R/lib/modules/wifi/$name.ko" ;;
    esac
    echo "$name" >> "$ORDER"
}
command -v zstd >/dev/null || sudo apt install -y zstd
echo "* WiFi kernel parts for $KVER"
# encryption for WiFi passwords (WPA2 uses "CCMP", newer WiFi "CMAC"): a normal Linux
# loads these by itself when needed, BoBOS has no loader for that, so we take them along
add_module ccm
add_module cmac
add_module mac80211_hwsim
echo "   load order: $(tr '\n' ' ' < "$ORDER")"

echo
du -sh "$R"
echo "Done! Now run ./run.sh, then in BoBOS type:  net"
