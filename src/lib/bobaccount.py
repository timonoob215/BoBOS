# bobaccount.py - the user name, computer name and sudo password of BoBOS.
# Used by the "account" and "sudo" commands.
#
# Saved on home.img (so they survive a reboot):
#   /root/.config/bobos/system   BOBOS_USER=...  and  BOBOS_HOST=...
#                                (src/init reads this file when BoBOS starts)
#   /root/.config/bobos/sudo     the password, but NOT the password itself:
#                                only a "hash" of it (see below)
#
# Why a hash? A hash is a one-way scramble: from the password you can make
# the hash, but from the hash you can't get the password back. To check a
# password we hash what you type and compare. We add a random "salt" so two
# people with the same password get different hashes, and repeat the hash
# 200000 times (PBKDF2) so guessing passwords is slow.
import hashlib
import hmac
import os
import re
import socket
import time

DIR = "/root/.config/bobos"
SYSTEM = DIR + "/system"
SUDO = DIR + "/sudo"
TICKET = "/run/bobos/sudo-ok"      # "you typed the password recently" (RAM only)
TICKET_SECONDS = 5 * 60            # like Linux Mint: sudo remembers for 5 minutes
ROUNDS = 200000

# allowed names: like Linux. Users: small letters, numbers, - and _ (start
# with a letter). Computers: letters, numbers and - (no spaces).
USER_RE = re.compile(r"^[a-z_][a-z0-9_-]{0,31}$")
HOST_RE = re.compile(r"^[A-Za-z0-9]([A-Za-z0-9-]{0,61}[A-Za-z0-9])?$")


def load():
    """Returns {"BOBOS_USER": ..., "BOBOS_HOST": ...}."""
    cfg = {"BOBOS_USER": "root", "BOBOS_HOST": "bobos"}
    try:
        for line in open(SYSTEM):
            key, _, value = line.strip().partition("=")
            if key in cfg and value:
                cfg[key] = value
    except OSError:
        pass
    return cfg


def save(cfg):
    os.makedirs(DIR, exist_ok=True)
    with open(SYSTEM, "w") as f:
        for key in ("BOBOS_USER", "BOBOS_HOST"):
            f.write("%s=%s\n" % (key, cfg[key]))


def set_user(name):
    cfg = load()
    cfg["BOBOS_USER"] = name
    save(cfg)
    os.makedirs("/run/bobos", exist_ok=True)
    with open("/run/bobos/user", "w") as f:    # the prompt changes right away
        f.write(name + "\n")


def set_host(name):
    cfg = load()
    cfg["BOBOS_HOST"] = name
    save(cfg)
    socket.sethostname(name)                     # the kernel's name, right away


# ---- the sudo password ----

def has_password():
    return os.path.exists(SUDO)


def _hash(password, salt):
    return hashlib.pbkdf2_hmac("sha256", password.encode(), salt, ROUNDS)


def set_password(password):
    """password "" removes it (sudo then doesn't ask)."""
    os.makedirs(DIR, exist_ok=True)
    if not password:
        if has_password():
            os.remove(SUDO)
        return
    salt = os.urandom(16)
    # only the owner may read it (mode 600)
    fd = os.open(SUDO, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(fd, "w") as f:
        f.write("pbkdf2-sha256$%d$%s$%s\n" % (ROUNDS, salt.hex(), _hash(password, salt).hex()))


def check_password(password):
    try:
        _, rounds, salt, want = open(SUDO).read().strip().split("$")
        got = hashlib.pbkdf2_hmac("sha256", password.encode(), bytes.fromhex(salt), int(rounds))
    except (OSError, ValueError):
        return False
    # compare_digest takes the same time for right and wrong answers,
    # so nobody can guess the hash by timing how long the check takes
    return hmac.compare_digest(got.hex(), want)


def ticket_ok():
    try:
        return time.time() - os.path.getmtime(TICKET) < TICKET_SECONDS
    except OSError:
        return False


def give_ticket():
    os.makedirs("/run/bobos", exist_ok=True)
    open(TICKET, "w").close()


def drop_ticket():
    try:
        os.remove(TICKET)
    except OSError:
        pass
