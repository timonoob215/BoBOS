#!/bin/bash
# publish-all.sh: put BoBOS, BoBOS X and BoBSH on your GitHub, so get-bob.sh
# can set up all three folders on any computer.
#
#   bash ~/BoBOS/publish-all.sh                    (first time and every update)
#   bash ~/BoBOS/publish-all.sh "what I changed"   (with your own note)
#
# What goes up:
#   - the code of each folder: GitHub repositories BoBOS, BoBOSX and BoBSH.
#     What stays here (big, or made again by the scripts) is in each .gitignore.
#   - the "base systems" (rootfs: busybox, bash, Python... put together by hand
#     at the start, so the scripts can't make them from nothing). They're too
#     big for a normal repository, so they go up as 2 files in a GitHub
#     "release" called "base" (a place for big files), in the BoBOS repository.
#     Left out: what run.sh makes again (your programs, the kernel drivers)
#     and the browsers in /opt (addchromium.sh & co. add them).
set -e
NOTE=${1:-"update"}

# 0. git and gh (GitHub's own command), first time only
if ! command -v gh >/dev/null || ! command -v git >/dev/null; then
  if command -v apt >/dev/null; then sudo apt install -y gh git
  elif command -v pacman >/dev/null; then sudo pacman -S --needed github-cli git
  else echo "Please install git and gh (GitHub CLI) first."; exit 1
  fi
fi

# 1. Log in to GitHub (opens your web browser the first time)
gh auth status >/dev/null 2>&1 || gh auth login --web --git-protocol https
gh auth setup-git
ME=$(gh api user --jq .login)
echo "GitHub user: $ME"

# 2. The code of each folder
publish() {                         # publish FOLDER "description"
  cd ~/"$1"
  echo "== $1"
  [ -d .git ] || git init -q -b main
  git config user.name "$ME"
  git config user.email "$ME@users.noreply.github.com"
  if ! git rev-parse -q --verify HEAD >/dev/null; then
    # never saved before: forget the old "to save" list (it may still have
    # big files in it), so .gitignore decides what goes up
    git rm -r -q --cached . >/dev/null 2>&1 || true
    git symbolic-ref HEAD refs/heads/main
  fi
  git add -A
  # GitHub refuses files over 100 MB: stop before uploading if there's one
  big=$(git ls-files -z | xargs -0 -r du -b 2>/dev/null | awk '$1 > 95000000 {print $2}')
  if [ -n "$big" ]; then
    echo "Too big for GitHub (add them to $1/.gitignore):"; echo "$big"; exit 1
  fi
  git commit -q -m "$NOTE" && echo "Saved: $NOTE" || echo "(nothing changed)"
  gh repo view "$ME/$1" >/dev/null 2>&1 || gh repo create "$1" --public --description "$2"
  git remote get-url origin >/dev/null 2>&1 || git remote add origin "https://github.com/$ME/$1.git"
  git push -q -u origin main
}
publish BoBOS  "BoBOS - BoB's hobby OS: a Linux kernel with my own programs"
publish BoBOSX "BoBOS X - BoB's desktop (Arch / EndeavourOS + KDE Plasma)"
publish BoBSH  "BoBSH - BoB's shell: bash dressed up like BoBOS"

# 3. The base systems, as files in BoBOS's "base" release
echo "== base systems (takes a minute)"
T=$(mktemp -d)
tar -czf "$T/BoBOS-rootfs.tar.gz"  -C ~/BoBOS  --exclude=rootfs/opt --exclude=rootfs/lib/modules rootfs
tar -czf "$T/BoBOSX-rootfs.tar.gz" -C ~/BoBOSX --exclude=rootfs/lib/modules rootfs
du -h "$T"/*.tar.gz
gh release view base --repo "$ME/BoBOS" >/dev/null 2>&1 || \
  gh release create base --repo "$ME/BoBOS" --title "Base systems" \
     --notes "BoBOS's and BoBOS X's base systems (rootfs). get-bob.sh downloads them."
gh release upload base "$T"/*.tar.gz --repo "$ME/BoBOS" --clobber
rm -rf "$T"

echo
echo "Done! https://github.com/$ME"
echo "On another computer:  bash get-bob.sh   (it's in your BoBOS folder and on GitHub)"
