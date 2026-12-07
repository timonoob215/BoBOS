#!/bin/python3
# apt - BoBOS's own package manager. It installs real Ubuntu 24.04 programs.
#
#   apt update               download the list of packages (do this first)
#   apt search WORD          find packages
#   apt show NAME            about one package
#   apt install NAME...      download and install (and what they need)
#   apt remove NAME...       uninstall
#   apt list                 what you installed
#
# How it works (a small version of what the real apt + dpkg do):
#  1. "update" downloads Packages.xz from Ubuntu: a list of every package with
#     its version, what it needs ("Depends") and where its .deb file is.
#  2. "install" finds everything a package needs, skipping what BoBOS has.
#  3. Each .deb is an "ar" archive with 3 parts: debian-binary, control.tar
#     (info + setup scripts) and data.tar (the files). We unpack data.tar
#     into / and write down every file, so "remove" can delete them later.
#  4. The files go to /usr and /etc, which are saved on home.img (see src/init).
# Not done (real apt does): setup scripts (postinst), upgrades, signatures.
import gzip
import lzma
import os
import re
import shutil
import sys
import tarfile
import ctypes

sys.path.insert(0, "/usr/lib/bobos")
from bobface import B, D, G, N, NO, OK, Y, urlopen, need_network

# Where packages come from. To use another mirror (a closer one is faster, e.g.
# http://cl.archive.ubuntu.com/ubuntu for Chile) put its address in this file:
MIRROR_FILE = "/root/.config/bobos/apt-mirror"
try:
    MIRROR = open(MIRROR_FILE).read().strip().rstrip("/") or None
except OSError:
    MIRROR = None
MIRROR = MIRROR or "http://archive.ubuntu.com/ubuntu"
SOURCES = [("noble", "main"), ("noble", "universe"),             # Ubuntu 24.04
           ("noble-updates", "main"), ("noble-updates", "universe")]  # newer fixes
# Ubuntu's "chromium" isn't a real program any more: it only installs the "snap"
# version, and snap can't work in BoBOS. Linux Mint builds a real Chromium for
# the same Ubuntu 24.04, so Chromium comes from Mint's server instead.
# (Mint 22, 22.1, 22.2, 22.3 all use Ubuntu 24.04; the newest that answers wins.)
MINT = "http://packages.linuxmint.com"
MINT_NAMES = ["zena", "zara", "xia", "wilma"]
STATE = "/usr/share/bobos-apt"          # in /usr, so it is saved too
INDEX = STATE + "/index"                # our short copy of the package lists
INSTALLED = STATE + "/installed"        # one file per package: its file list
CACHE = "/root/.bobos-apt/cache"        # downloaded .deb files (on the disk)

# Packages BoBOS already has in its own way, or that only matter on a full
# Ubuntu (system setup tools). We never install these.
BASE = set("""libc6 libc-bin libgcc-s1 gcc-14-base debconf debconf-2.0 cdebconf
dpkg install-info init-system-helpers sensible-utils base-files lsb-base
debianutils adduser passwd login systemd systemd-sysv init ucf
python3 python3-minimal python3.12 python3.12-minimal libpython3.12-stdlib
libpython3.12-minimal libpython3-stdlib bash coreutils tar""".split())

# Parts of packages we skip to save space on home.img: manuals, docs, translations
SKIP = ("usr/share/doc/", "usr/share/man/", "usr/share/info/", "usr/share/locale/",
        "usr/share/lintian/", "usr/share/bug/")


def say(text):
    print(G + "apt " + N + text)


# ---------- 1. the package list ----------

def update():
    """Download the package lists and keep the parts we need, one line per package:
    name, version, file, size, depends, provides, description (tab between)."""
    if not need_network():
        return 1
    pkgs = {}
    for dist, comp in SOURCES:
        url = "%s/dists/%s/%s/binary-amd64/Packages.xz" % (MIRROR, dist, comp)
        say("Getting %s %s ..." % (dist, comp))
        try:
            with urlopen(url, timeout=60) as r:
                data = lzma.decompress(r.read())
        except Exception as e:
            print(NO + " Couldn't get %s: %s" % (url, e))
            continue
        pkgs.update(parse(data))
        del data
    pkgs.update(mint_chromium())
    if not pkgs:
        print(NO + " No package lists. Is the internet working? (net test)")
        return 1
    os.makedirs(STATE, exist_ok=True)
    with open(INDEX + ".new", "w") as out:
        for line in pkgs.values():
            out.write(line.replace("\n", " ") + "\n")
    os.replace(INDEX + ".new", INDEX)
    print(OK + " %d packages known. Now try: %sapt search WORD%s" % (len(pkgs), B, N))


def parse(data, base="", only=""):
    """A Packages file -> {name: our one-line summary}. base: put in front of the
    file's place (for packages that aren't on Ubuntu's server). only: keep just
    the packages whose names start with this."""
    pkgs = {}
    # the file is "stanzas" (blocks) separated by empty lines, each line "Field: value"
    for block in data.decode("utf-8", "replace").split("\n\n"):
        f = {}
        for line in block.split("\n"):
            if line[:1] in (" ", "\t"):          # continues the field above
                continue
            key, _, value = line.partition(": ")
            f[key] = value
        if "Package" in f and "Filename" in f and f["Package"].startswith(only):
            deps = ", ".join(x for x in (f.get("Pre-Depends"), f.get("Depends")) if x)
            pkgs[f["Package"]] = "\t".join([f["Package"], f.get("Version", "?"), base + f["Filename"],
                                            f.get("Size", "0"), deps, f.get("Provides", ""),
                                            f.get("Description", "")[:70]])
    return pkgs


def mint_chromium():
    """Linux Mint's real Chromium packages (see MINT above)"""
    for name in MINT_NAMES:
        for ext, unpack_list in (("xz", lzma.decompress), ("gz", gzip.decompress)):
            url = "%s/dists/%s/upstream/binary-amd64/Packages.%s" % (MINT, name, ext)
            try:
                with urlopen(url, timeout=60) as r:
                    data = unpack_list(r.read())
            except Exception:
                continue
            found = parse(data, MINT + "/", "chromium")
            if found:
                say("Chromium from Linux Mint (%s)" % name)
                return found
    print(NO + " Couldn't get Linux Mint's Chromium list (Chromium won't install).")
    return {}


def load_index():
    """Returns (packages, provides). packages[name] = dict; provides[virtual] = [names]."""
    if not os.path.exists(INDEX):
        say("No package list yet, getting it first...")
        if update():
            return None, None
    pkgs, provides = {}, {}
    for line in open(INDEX):
        p = line.rstrip("\n").split("\t")
        if len(p) < 7:
            continue
        pkgs[p[0]] = {"name": p[0], "version": p[1], "file": p[2], "size": int(p[3] or 0),
                      "depends": p[4], "desc": p[6]}
        for v in p[5].split(","):
            v = v.split("(")[0].strip()
            if v:
                provides.setdefault(v, []).append(p[0])
    return pkgs, provides


def installed():
    try:
        return sorted(f[:-5] for f in os.listdir(INSTALLED) if f.endswith(".list"))
    except OSError:
        return []


def version_of(name):
    try:
        with open(os.path.join(INSTALLED, name + ".list")) as f:
            return f.readline().strip()
    except OSError:
        return None


# ---------- 2. what does a package need? ----------

def dep_names(depends):
    """'a (>= 1), b | c:any, d' -> [['a'], ['b', 'c'], ['d']]  (| means "or")."""
    out = []
    for group in depends.split(","):
        choices = []
        for alt in group.split("|"):
            name = alt.split("(")[0].split("[")[0].strip().split(":")[0]
            if name:
                choices.append(name)
        if choices:
            out.append(choices)
    return out


def resolve(names, pkgs, provides):
    """Everything to install, in order (what's needed first). We ignore version
    numbers: Ubuntu's lists already match each other."""
    have = set(installed()) | BASE
    order, seen = [], set()

    def real(name):                      # a name, or a package that "provides" it
        if name in pkgs:
            return name
        for p in provides.get(name, []):
            if p in pkgs:
                return p
        return None

    def visit(name):
        if name in seen or name in have:
            return
        seen.add(name)
        for choices in dep_names(pkgs[name]["depends"]):
            if any(c in have or c in seen for c in choices):
                continue                 # one of the choices is already there
            for c in choices:
                r = real(c)
                if r:
                    if r not in have:
                        visit(r)
                    break
            else:
                print(D + "  (skipping %s: not in the list)" % " | ".join(choices) + N)
        order.append(name)

    for n in names:
        visit(n)
    return order


# ---------- 3. unpacking a .deb ----------

def ar_members(path):
    """A .deb is an 'ar' archive: an 8-byte signature, then for each file a
    60-byte header (name, ..., size) followed by the file itself."""
    with open(path, "rb") as f:
        if f.read(8) != b"!<arch>\n":
            raise ValueError("not a .deb file")
        while True:
            head = f.read(60)
            if len(head) < 60:
                return
            name = head[:16].decode().strip().rstrip("/")
            size = int(head[48:58])
            yield name, f.read(size)
            if size % 2:
                f.read(1)                # members start at even positions


class ZBuf(ctypes.Structure):
    _fields_ = [("data", ctypes.c_void_p), ("size", ctypes.c_size_t), ("pos", ctypes.c_size_t)]


def unzstd(data, out_path):
    """Ubuntu 24.04 packs data.tar with zstd. Python can't read zstd, so we call
    the zstd library (libzstd.so.1) directly with ctypes."""
    z = ctypes.CDLL("libzstd.so.1")
    z.ZSTD_createDStream.restype = ctypes.c_void_p
    z.ZSTD_decompressStream.restype = ctypes.c_size_t
    z.ZSTD_decompressStream.argtypes = [ctypes.c_void_p, ctypes.POINTER(ZBuf), ctypes.POINTER(ZBuf)]
    z.ZSTD_isError.argtypes = [ctypes.c_size_t]
    z.ZSTD_freeDStream.argtypes = [ctypes.c_void_p]
    ds = z.ZSTD_createDStream()
    src = ctypes.create_string_buffer(data, len(data))
    inb = ZBuf(ctypes.cast(src, ctypes.c_void_p), len(data), 0)
    chunk = ctypes.create_string_buffer(1 << 17)
    with open(out_path, "wb") as out:
        while inb.pos < inb.size:
            outb = ZBuf(ctypes.cast(chunk, ctypes.c_void_p), len(chunk), 0)
            r = z.ZSTD_decompressStream(ds, ctypes.byref(outb), ctypes.byref(inb))
            if z.ZSTD_isError(r):
                raise ValueError("broken zstd data")
            out.write(chunk.raw[:outb.pos])
        while True:                      # flush what is left inside zstd
            outb = ZBuf(ctypes.cast(chunk, ctypes.c_void_p), len(chunk), 0)
            r = z.ZSTD_decompressStream(ds, ctypes.byref(outb), ctypes.byref(inb))
            out.write(chunk.raw[:outb.pos])
            if outb.pos < len(chunk):
                break
    z.ZSTD_freeDStream(ds)


def where(member_name):
    """Where a file from the package goes. Old-style packages use /bin, /sbin:
    in BoBOS those belong in /usr/bin, /usr/sbin (which are saved)."""
    p = member_name.lstrip("./")
    for old, new in (("bin/", "usr/bin/"), ("sbin/", "usr/sbin/")):
        if p.startswith(old):
            p = new + p[len(old):]
    return p


def save_tar(member, content, path):
    if member.endswith(".zst"):
        unzstd(content, path)
    else:                                # .xz or .gz: Python reads these itself
        with open(path, "wb") as f:
            f.write(content)


def alternatives(control_tar):
    """Many packages make their command in a setup script (postinst) with
    'update-alternatives --install /usr/bin/figlet figlet /usr/bin/figlet-figlet 100'.
    We don't run setup scripts, but we do these links ourselves."""
    links = []
    try:
        with tarfile.open(control_tar) as t:
            m = next((m for m in t if m.name.lstrip("./") == "postinst"), None)
            script = t.extractfile(m).read().decode("utf-8", "replace") if m else ""
    except (tarfile.TarError, AttributeError):
        return links
    script = script.replace("\\\n", " ")       # join lines ending in a backslash
    for link, _name, target in re.findall(
            r"update-alternatives\s+--install\s+(\S+)\s+(\S+)\s+(\S+)\s+\d+", script):
        if "$" in link + target or not target.startswith("/"):
            continue                     # uses shell variables: too clever for us
        if not os.path.lexists(link) and os.path.exists(target):
            os.makedirs(os.path.dirname(link), exist_ok=True)
            os.symlink(target, link)
            links.append(link)
    return links


def unpack(deb, name, version):
    tar_path = os.path.join(CACHE, "data.tar")
    control_path = os.path.join(CACHE, "control.tar")
    data = control = None
    for member, content in ar_members(deb):
        if member.startswith("data.tar"):
            save_tar(member, content, tar_path)
            data = tar_path
        elif member.startswith("control.tar"):
            save_tar(member, content, control_path)
            control = control_path
    if not data:
        raise ValueError("no data.tar in the .deb")
    files = []
    with tarfile.open(data) as t:
        for m in t:
            rel = where(m.name)
            if not rel or rel.startswith(SKIP):
                continue
            dest = "/" + rel
            if m.isdir():
                os.makedirs(dest, exist_ok=True)
                continue
            os.makedirs(os.path.dirname(dest), exist_ok=True)
            if os.path.lexists(dest) and not os.path.isdir(dest):
                os.remove(dest)          # replace (never write into a running program)
            if m.issym():
                os.symlink(m.linkname, dest)
            elif m.islnk():
                shutil.copy2("/" + where(m.linkname), dest)
            elif m.isfile():
                with t.extractfile(m) as src, open(dest, "wb") as out:
                    shutil.copyfileobj(src, out)
                os.chmod(dest, m.mode & 0o7777)
            else:
                continue
            files.append(dest)
    os.remove(tar_path)
    if control:
        files += alternatives(control)
        os.remove(control)
    os.makedirs(INSTALLED, exist_ok=True)
    with open(os.path.join(INSTALLED, name + ".list"), "w") as f:
        f.write(version + "\n" + "\n".join(files) + "\n")
    return len(files)


# ---------- 4. the commands ----------

def install(names):
    pkgs, provides = load_index()
    if pkgs is None:
        return 1
    for n in names:
        if n not in pkgs and not provides.get(n):
            print(NO + " No package called %s. Try: %sapt search %s%s" % (n, B, n, N))
            return 1
    names = [n if n in pkgs else provides[n][0] for n in names]
    todo = resolve(names, pkgs, provides)
    if not todo:
        print(OK + " Already installed.")
        return 0
    total = sum(pkgs[n]["size"] for n in todo)
    say("Will install: " + B + " ".join(todo) + N)
    say("Download: %.1f MB" % (total / 1e6))
    free = shutil.disk_usage("/root").free
    if total * 3 > free:
        print(NO + " Not enough space on home.img (%.0f MB free)." % (free / 1e6))
        return 1
    if not need_network():
        return 1
    os.makedirs(CACHE, exist_ok=True)
    for i, n in enumerate(todo, 1):
        p = pkgs[n]
        deb = os.path.join(CACHE, os.path.basename(p["file"]))
        print("  [%d/%d] %s %s %s" % (i, len(todo), n, D + p["version"] + N, D + "(%.1f MB)" % (p["size"] / 1e6) + N))
        try:
            src = p["file"] if "://" in p["file"] else MIRROR + "/" + p["file"]   # (Mint's are full addresses)
            with urlopen(src, timeout=120) as r, open(deb, "wb") as out:
                shutil.copyfileobj(r, out)
            count = unpack(deb, n, p["version"])
        except Exception as e:
            print(NO + " %s failed: %s" % (n, e))
            return 1
        finally:
            if os.path.exists(deb):
                os.remove(deb)
        print(D + "        %d files" % count + N)
    print(OK + " Done! Installed " + B + " ".join(names) + N + ".")
    print(D + "  (BoBOS's apt doesn't run setup scripts; most simple programs don't need them)" + N)


def remove(names):
    for n in names:
        lst = os.path.join(INSTALLED, n + ".list")
        if not os.path.exists(lst):
            print(NO + " %s is not installed." % n)
            continue
        files = open(lst).read().split("\n")[1:]
        for f in files:
            if f and (os.path.islink(f) or os.path.isfile(f)):
                os.remove(f)
        for f in sorted({os.path.dirname(f) for f in files if f}, key=len, reverse=True):
            try:
                os.removedirs(f)         # only removes folders that are now empty
            except OSError:
                pass
        os.remove(lst)
        print(OK + " Removed %s." % n)
    print(D + "  (things it needed stay installed; remove them by name if you want)" + N)


def search(word):
    pkgs, _ = load_index()
    if pkgs is None:
        return 1
    word = word.lower()
    hits = [p for p in pkgs.values() if word in p["name"].lower() or word in p["desc"].lower()]
    hits.sort(key=lambda p: (word not in p["name"], len(p["name"])))   # name matches first
    for p in hits[:40]:
        mark = G + " [installed]" + N if version_of(p["name"]) else ""
        print(B + p["name"] + N + mark + " - " + p["desc"])
    if len(hits) > 40:
        print(D + "... and %d more. Use a longer word." % (len(hits) - 40) + N)
    if not hits:
        print("Nothing found.")


def show(name):
    pkgs, _ = load_index()
    if pkgs is None:
        return 1
    p = pkgs.get(name)
    if not p:
        print(NO + " No package called %s." % name)
        return 1
    print(B + p["name"] + N + "  " + p["version"])
    print(p["desc"])
    print("Download: %.1f MB" % (p["size"] / 1e6))
    print("Needs: " + (p["depends"] or "nothing"))
    v = version_of(name)
    print("Installed: " + (G + v + N if v else "no"))


def main():
    a = sys.argv[1:]
    if a[:1] == ["update"]:
        return update()
    if a[:1] == ["install"] and a[1:]:
        return install([x for x in a[1:] if not x.startswith("-")])   # -y is fine
    if a[:1] in (["remove"], ["purge"]) and a[1:]:
        return remove([x for x in a[1:] if not x.startswith("-")])
    if a[:1] == ["search"] and len(a) == 2:
        return search(a[1])
    if a[:1] == ["show"] and len(a) == 2:
        return show(a[1])
    if a[:1] == ["list"]:
        for n in installed():
            print(B + n + N + " " + D + (version_of(n) or "") + N)
        return
    print("Use: apt update | search WORD | show NAME | install NAME | remove NAME | list")
    return 1


if __name__ == "__main__":
    sys.exit(main())
