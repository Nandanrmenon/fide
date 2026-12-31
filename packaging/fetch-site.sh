#!/bin/bash
# Runs on the web server, once an hour, and fetches the website of the latest release:
#   bash fetch-site.sh <folder of the website>
# So GitHub needs no login for the server. See docs/publishing.md.
set -euo pipefail

site=$(cd "$1" && pwd)
from=${2:-https://github.com/Nandanrmenon/fide/releases/latest/download}
get() { curl -fsSL --retry 3 --connect-timeout 30 "$from/$1"; }

latest=$(get latest.json)
if [ -f "$site/latest.json" ] && [ "$latest" = "$(cat "$site/latest.json")" ]; then
  exit 0
fi

# Next to the website, so that a file is moved there in one step.
work=$(mktemp -d "$(dirname "$site")/.fide-XXXXXX")
trap 'rm -rf "$work"' EXIT
get site.tar.gz > "$work/site.tar.gz"
mkdir "$work/new"
tar -xzf "$work/site.tar.gz" -C "$work/new"
cd "$work/new"
[ -s latest.json ] && [ -s deb/InRelease ] && [ -s rpm/repodata/repomd.xml ]
find . -type f | sed 's|^\./||' > "$work/files"

# First the packages, then the lists that name them, and what announces the version last.
is_package='\.(deb|rpm|exe|dmg)$' is_list='^deb/(In)?Release|^rpm/repodata/repomd'
{
  grep -E "$is_package" "$work/files"
  grep -Ev "$is_package|$is_list|^latest\.json$" "$work/files"
  grep -E "$is_list" "$work/files"
  echo latest.json
} > "$work/order"
while IFS= read -r file; do
  mkdir -p "$site/$(dirname "$file")"
  chmod 644 "$file"
  mv -f "$file" "$site/$file"
done < "$work/order"

# Only the folders of the packages are tidied up, because the server may keep files of its own.
cd "$site"
mkdir -p macos # not in the first releases
find deb rpm windows macos -type f | while IFS= read -r file; do
  grep -Fxq -- "$file" "$work/files" || rm -f -- "$file"
done
echo "Updated to $(cat latest.json)"
