#!/bin/python3
# bobos-update - update the BoBOS installed on this PC, over WiFi, from your Mint.
#
#   On your Mint:     bash ./make-iso.sh      (builds the new BoBOS)
#                     bash ./serve-update.sh  (shares it on your home network)
#   In BoBOS (Dell):  bobos-update            (finds your Mint by itself)
#                     bobos-update 192.168.1.20   (or tell it your Mint's address)
#
# What it does:
#  1. Finds your Mint: it knocks on port 8642 of every computer on your home
#     network (serve-update.sh listens there). The address is remembered.
#  2. Downloads the new BoBOS (rootfs.tar.gz, about 400 MB), the kernel
#     (vmlinuz) and the starter system (initrd.gz) into /root/.bobos-update,
#     and checks them with SHA256SUMS: a broken download is never used.
#  3. Puts the new files in place. Each file is first written next to the old
#     one, then swapped in one step (os.replace), so programs that are running
#     right now (like this shell) keep working until you restart.
#
# What it KEEPS: everything in /root (your files, WiFi passwords, settings),
# programs you installed with apt, and a few of the PC's own files (KEEP below).
# It never deletes anything; it only adds and replaces BoBOS's own files.
import hashlib
import os
import socket
import sys
import tarfile
import threading

sys.path.insert(0, "/usr/lib/bobos")
from bobface import B, D, G, N, NO, OK, Y, urlopen, need_network, ask_line

PORT = 8642
SERVER_FILE = "/root/.config/bobos/update-server"   # the Mint's address, remembered
WORK = "/root/.bobos-update"                         # downloads go here (on the disk)
SKIP = {"proc", "sys", "dev", "run", "tmp", "mnt", "root", "home", "boot", "lost+found"}
KEEP = {"etc/passwd", "etc/shadow", "etc/group", "etc/hostname", "etc/fstab",
        "etc/resolv.conf", "etc/bobos-installed"}


# ---------- finding the Mint ----------
def my_address():
    """This PC's address on the home network (like 192.168.1.34)"""
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect(("1.1.1.1", 80))          # (no data is sent: it just picks the route)
        return s.getsockname()[0]
    except OSError:
        return None
    finally:
        s.close()


def answers(ip):
    """True if serve-update.sh is running at ip"""
    try:
        with urlopen("http://%s:%d/SHA256SUMS" % (ip, PORT), timeout=2) as r:
            return r.status == 200
    except Exception:
        return False


def find_server():
    try:
        last = open(SERVER_FILE).read().strip()
        if last and answers(last):
            return last
    except OSError:
        pass
    me = my_address()
    if not me:
        return None
    base = me.rsplit(".", 1)[0]
    print("Looking for your Mint on %s.* ..." % base)
    found = []

    def knock(n):                       # is anybody listening on port 8642?
        ip = "%s.%d" % (base, n)
        if ip == me:
            return
        s = socket.socket()
        s.settimeout(0.7)
        try:
            if s.connect_ex((ip, PORT)) == 0:
                found.append(ip)
        finally:
            s.close()
    threads = [threading.Thread(target=knock, args=(n,)) for n in range(1, 255)]
    for t in threads:                   # all 254 at once: takes about a second
        t.start()
    for t in threads:
        t.join()
    for ip in found:
        if answers(ip):
            return ip
    return None


# ---------- downloading ----------
def download(url, path, size_hint=0):
    h = hashlib.sha256()
    got = 0
    with urlopen(url, timeout=60) as r, open(path, "wb") as out:
        total = int(r.headers.get("Content-Length") or size_hint or 0)
        while True:
            chunk = r.read(1 << 20)
            if not chunk:
                break
            out.write(chunk)
            h.update(chunk)
            got += len(chunk)
            if total:
                print("\r  %s %3d%%  (%d of %d MB)" % (os.path.basename(path), got * 100 // total,
                                                     got >> 20, total >> 20), end="", flush=True)
    print()
    return h.hexdigest()


# ---------- putting the new files in place ----------
def swap_in(member, tar, dest):
    """write the new version next to dest, then replace dest with it in one step"""
    tmp = dest + ".bobnew"
    if os.path.lexists(tmp):
        os.remove(tmp)
    if member.issym():
        os.symlink(member.linkname, tmp)
    else:
        src = tar.extractfile(member)
        with open(tmp, "wb") as out:
            while True:
                chunk = src.read(1 << 20)
                if not chunk:
                    break
                out.write(chunk)
        os.chmod(tmp, member.mode & 0o7777)
    os.replace(tmp, dest)


def apply(tar_path):
    done = kept = odd = 0
    with tarfile.open(tar_path, "r:gz") as tar:
        for m in tar:
            name = m.name[2:] if m.name.startswith("./") else m.name.lstrip("/")
            if not name or name == ".":
                continue
            if ".." in name.split("/"):           # (never write outside /)
                continue
            if name.split("/")[0] in SKIP or name in KEEP:
                kept += 1
                continue
            dest = "/" + name
            try:
                if m.isdir():
                    if os.path.islink(dest) or (os.path.lexists(dest) and not os.path.isdir(dest)):
                        odd += 1                  # something else is there: leave it
                    else:
                        os.makedirs(dest, exist_ok=True)
                        os.chmod(dest, m.mode & 0o7777)
                elif m.isfile() or m.issym():
                    if os.path.isdir(dest) and not os.path.islink(dest):
                        odd += 1                  # a folder is there: leave it
                        continue
                    swap_in(m, tar, dest)
                    done += 1
                else:
                    odd += 1                      # (special files: not needed)
            except OSError as e:
                print(NO + " %s: %s" % (dest, e))
                odd += 1
            if done and done % 500 == 0:
                print("\r  %d files updated" % done, end="", flush=True)
    print("\r  %d files updated, %d kept as they were, %d skipped" % (done, kept, odd))


def replace_file(src, dest):
    tmp = dest + ".bobnew"
    with open(src, "rb") as a, open(tmp, "wb") as b:
        while True:
            chunk = a.read(1 << 20)
            if not chunk:
                break
            b.write(chunk)
    os.replace(tmp, dest)


def main():
    if not os.path.exists("/etc/bobos-installed"):
        print(NO + " This is the USB stick, not an installed BoBOS: nothing to update.")
        print("  (Make a new stick with make-iso.sh on your Mint instead.)")
        return 1
    if os.geteuid() != 0:
        print(NO + " bobos-update needs to run as root (try: sudo bobos-update).")
        return 1
    if not need_network():
        return 1
    server = sys.argv[1] if sys.argv[1:] else find_server()
    if not server:
        print(NO + " I can't find your Mint. On the Mint, run:  " + B + "bash ./serve-update.sh" + N)
        print("  It shows the Mint's address; then type here:  " + B + "bobos-update ADDRESS" + N)
        return 1
    url = "http://%s:%d/" % (server, PORT)
    try:
        sums = {}
        with urlopen(url + "SHA256SUMS", timeout=10) as r:
            for line in r.read().decode().splitlines():
                h, _, f = line.partition("  ")
                sums[f.strip()] = h
        with urlopen(url + "version", timeout=10) as r:
            version = r.read().decode().strip()
    except Exception as e:
        print(NO + " %s didn't answer: %s" % (server, e))
        return 1
    os.makedirs(os.path.dirname(SERVER_FILE), exist_ok=True)
    with open(SERVER_FILE, "w") as f:
        f.write(server + "\n")
    print(G + "BoBOS update" + N + " from " + B + server + N + ": made " + version)
    try:
        old = open("/etc/bobos-version").read().strip()
        print(D + "  (this BoBOS was made " + old + ")" + N)
    except OSError:
        pass
    if ask_line("Update now? (y/n)", "y").lower()[:1] != "y":
        return 0

    # enough room? (the download, plus room for the new files while swapping)
    os.makedirs(WORK, exist_ok=True)
    free = os.statvfs(WORK)
    free = free.f_bavail * free.f_frsize
    if free < 1.5e9:
        print(NO + " Only %d MB free on the disk; the update needs about 1500 MB." % (free >> 20))
        return 1

    for f in ("rootfs.tar.gz", "vmlinuz", "initrd.gz"):
        if f not in sums:
            print(NO + " The Mint doesn't offer %s (run serve-update.sh again)." % f)
            return 1
        print(B + "Downloading" + N + " " + f)
        try:
            got = download(url + f, os.path.join(WORK, f))
        except Exception as e:
            print(NO + " Download failed: %s. Nothing was changed; try again." % e)
            return 1
        if got != sums[f]:
            print(NO + " %s arrived broken. Nothing was changed; try again." % f)
            return 1

    print(B + "Installing" + N + " the new BoBOS")
    apply(os.path.join(WORK, "rootfs.tar.gz"))
    os.makedirs("/boot", exist_ok=True)
    replace_file(os.path.join(WORK, "vmlinuz"), "/boot/vmlinuz")
    replace_file(os.path.join(WORK, "initrd.gz"), "/boot/initrd.gz")
    with open("/etc/bobos-version", "w") as f:
        f.write(version + "\n")
    for f in os.listdir(WORK):                 # downloads aren't needed any more
        os.remove(os.path.join(WORK, f))
    os.sync()
    print(OK + " BoBOS is updated! Restart to use it:  " + B + "reboot" + N)
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        print()
        sys.exit(1)
