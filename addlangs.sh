#!/bin/bash
# addlangs.sh - put bash, Python 3 and a C compiler (tcc) inside BoBOS.
#
# Run it once on your Linux Mint:   ~/linuxos/addlangs.sh
# Then ./run.sh as usual. Everything is copied into rootfs/, so you only
# need to run this again if you want to update the languages.
#
# Idea: these programs are "dynamically linked": they need shared libraries
# (.so files) like libc.so.6 when they run. `ldd PROGRAM` lists them, so we
# copy each program PLUS everything ldd says it needs into rootfs.
set -e
cd "$(dirname "$(readlink -f "$0")")"   # work in the folder this script is in
R="${ROOTFS:-$PWD/rootfs}"
ARCH=x86_64-linux-gnu

# 1. Install what's missing on the host (no apt update: the Spotify repo breaks it)
need=""
[ -x /bin/bash-static ] || need="$need bash-static"
command -v tcc >/dev/null || need="$need tcc"
if [ -n "$need" ]; then sudo apt install -y $need; fi

PY=$(readlink -f /usr/bin/python3)            # e.g. /usr/bin/python3.12
PYVER=$(basename "$PY")                        # e.g. python3.12

# 2. Folder layout like a normal Linux: /lib is the same as /usr/lib
mkdir -p "$R/usr/bin" "$R/usr/lib/$ARCH" "$R/usr/lib64" "$R/usr/include"
[ -e "$R/lib" ]   || ln -s usr/lib   "$R/lib"
[ -e "$R/lib64" ] || ln -s usr/lib64 "$R/lib64"

# copy FILE into rootfs at the same path (following symlinks, so we get the real file)
put() {
    local src="$1"
    local dst="$R$(echo "$src" | sed -e 's#^/lib/#/usr/lib/#' -e 's#^/lib64/#/usr/lib64/#')"
    mkdir -p "$(dirname "$dst")"
    cp -L "$src" "$dst"
}

# copy all shared libraries a program (or .so file) needs.
# They all go into /usr/lib/x86_64-linux-gnu, a folder the loader always searches.
put_libs() {
    ldd "$1" 2>/dev/null | grep -o '/[^ ]*' | while read -r lib; do
        if [ -e "$lib" ]; then cp -L "$lib" "$R/usr/lib/$ARCH/$(basename "$lib")"; fi
    done
}

# 3. bash (the static one needs no libraries at all)
echo "* bash"
cp /bin/bash-static "$R/bin/bash"

# 4. Python
echo "* python ($PYVER)"
put "$PY"
put_libs "$PY"
mkdir -p "$R/usr/lib/$PYVER"
# copy the standard library, minus big parts BoBOS doesn't need
(cd "/usr/lib/$PYVER" && tar cf - \
    --exclude='__pycache__' --exclude='./test' --exclude='./idlelib' \
    --exclude='./tkinter' --exclude='./turtledemo' --exclude='./ensurepip' \
    --exclude='./lib2to3' --exclude='./pydoc_data' --exclude='./config-*' \
    --exclude='./site-packages' --exclude='./dist-packages' --exclude='./venv' .) \
    | (cd "$R/usr/lib/$PYVER" && tar xf -)
for so in "/usr/lib/$PYVER"/lib-dynload/*.so; do put_libs "$so"; done
ln -sf "../usr/bin/$PYVER" "$R/bin/python3"
ln -sf "../usr/bin/$PYVER" "$R/bin/python"

# 5. C compiler: tcc + the C library files and headers it needs to build programs
echo "* tcc (C compiler)"
put "$(command -v tcc)"
put_libs "$(command -v tcc)"
cp -r "/usr/lib/$ARCH/tcc" "$R/usr/lib/$ARCH/"
for f in crt1.o crti.o crtn.o libc.so libc_nonshared.a libm.so libm.so.6 libmvec.so.1; do
    if [ -e "/usr/lib/$ARCH/$f" ]; then put "/usr/lib/$ARCH/$f"; fi
done
cp /usr/include/*.h "$R/usr/include/"
cp -r /usr/include/linux /usr/include/asm-generic "$R/usr/include/"
mkdir -p "$R/usr/include/$ARCH"
for d in bits sys gnu asm; do cp -r "/usr/include/$ARCH/$d" "$R/usr/include/$ARCH/"; done
ln -sf ../usr/bin/tcc "$R/bin/tcc"
ln -sf ../usr/bin/tcc "$R/bin/cc"

# the loader every dynamic program starts with (tcc also looks for it next to libc)
put /lib64/ld-linux-x86-64.so.2
put "/usr/lib/$ARCH/ld-linux-x86-64.so.2"

echo
du -sh "$R"
echo "Done! Now run ./run.sh and try:  python3   bash   tcc -run hello.c   run hello.py"
