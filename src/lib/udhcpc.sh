#!/bin/sh
# udhcpc.sh - BusyBox's DHCP client (udhcpc) runs this when the network gives
# BoBOS an address. It sets: the address ($ip/$subnet), the way out to the
# internet ($router) and the name servers ($dns: names -> addresses).
case "$1" in
    deconfig)
        ip addr flush dev "$interface"
        ip link set "$interface" up
        ;;
    bound|renew)
        ifconfig "$interface" "$ip" netmask "${subnet:-255.255.255.0}" up
        while ip route del default dev "$interface" 2>/dev/null; do :; done
        for r in $router; do ip route add default via "$r" dev "$interface"; break; done
        if [ -n "$dns" ]; then          # (practice WiFi gives no DNS: keep the old ones)
            : > /etc/resolv.conf
            for d in $dns; do echo "nameserver $d" >> /etc/resolv.conf; done
        fi
        ;;
esac
exit 0
