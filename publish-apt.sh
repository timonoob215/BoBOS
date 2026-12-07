#!/bin/bash
# publish-apt.sh: upload apt-repo/ to GitHub Pages, so anyone can
# "apt install bobos" from https://YOURNAME.github.io/bobos-apt
#
# It uses "gh", GitHub's own command, to log in, make the repository and
# turn on Pages. First time only:  sudo apt install -y gh git
# Run:  bash ./publish-apt.sh   (run it again after every make-apt-repo.sh)
set -e
cd "$(dirname "$(readlink -f "$0")")"
REPO=bobos-apt

[ -f apt-repo/dists/stable/Release ] || bash ./make-apt-repo.sh

# 1. Log in to GitHub (opens your web browser the first time)
gh auth status >/dev/null 2>&1 || gh auth login --web --git-protocol https
gh auth setup-git                         # lets git push with that login
ME=$(gh api user --jq .login)
echo "GitHub user: $ME"

# 2. apt-repo/ is its own small git repository (separate from BoBOS's)
cd apt-repo
[ -d .git ] || git init -q -b main
git config user.name "$ME"
git config user.email "$ME@users.noreply.github.com"
git add -A
git commit -q -m "BoBOS apt repository update" || echo "(nothing changed)"

# 3. Make the GitHub repository the first time, then upload
if ! gh repo view "$ME/$REPO" >/dev/null 2>&1; then
  gh repo create "$REPO" --public --description "apt repository for BoBOS"
fi
git remote get-url origin >/dev/null 2>&1 || \
  git remote add origin "https://github.com/$ME/$REPO.git"
git push -u origin main

# 4. Turn on GitHub Pages (serves the main branch as a website)
gh api -X POST "repos/$ME/$REPO/pages" -f "source[branch]=main" -f "source[path]=/" \
  >/dev/null 2>&1 && echo "GitHub Pages turned on" || true

URL="https://$ME.github.io/$REPO"
echo
echo "Done! In 1-2 minutes it's online at: $URL"
echo "Anyone can install BoBOS with:"
echo "  echo \"deb [trusted=yes] $URL stable main\" | sudo tee /etc/apt/sources.list.d/bobos.list"
echo "  sudo apt update"
echo "  sudo apt install bobos"
