#!/bin/bash
# Makes the website: a signed apt and a signed dnf repository, the downloads for
# Windows and macOS, and latest.json, which Fide reads to find new versions:
#   repository.sh <folder with the packages> <output folder> <its address> <file with the private key>
# Runs on Debian with apt-utils, createrepo-c, gnupg and rpm.
set -euo pipefail

source=$(dirname "$(realpath "$0")")
packages=$(realpath "$1") output=$2 url=${3%/} key=$(realpath "$4")
mkdir -p "$output/deb" "$output/rpm"
cd "$output"

GNUPGHOME=$(mktemp -d)
export GNUPGHOME
trap 'gpgconf --kill gpg-agent; rm -rf "$GNUPGHOME"' EXIT
gpg --batch --quiet --import "$key"
id=$(gpg --batch --list-secret-keys --with-colons | awk -F: '$1 == "fpr" {print $10; exit}')
sign() { gpg --batch --yes --local-user "$id" --digest-algo SHA256 "$@"; }
gpg --batch --armor --export "$id" > fide.asc

cp "$packages"/*.deb deb/
(
  cd deb
  apt-ftparchive packages . > Packages
  gzip -9 -k Packages
  apt-ftparchive -o APT::FTPArchive::Release::Origin=Fide -o APT::FTPArchive::Release::Label=Fide \
    -o APT::FTPArchive::Release::Architectures=amd64 release . > ../Release
  mv ../Release Release
  sign --clearsign -o InRelease Release
  sign --armor --detach-sign -o Release.gpg Release
)
cat > fide.sources <<END
Types: deb
URIs: $url/deb
Suites: ./
Architectures: amd64
Signed-By: /etc/apt/keyrings/fide.asc
END

cp "$packages"/*.rpm rpm/
rpmsign --define "_gpg_name $id" --addsign rpm/*.rpm
createrepo_c --quiet rpm
sign --armor --detach-sign -o rpm/repodata/repomd.xml.asc rpm/repodata/repomd.xml
cat > fide.repo <<END
[fide]
name=Fide
baseurl=$url/rpm
enabled=1
gpgcheck=1
repo_gpgcheck=1
gpgkey=$url/fide.asc
metadata_expire=6h
END

mkdir windows macos
cp "$packages"/*-setup.exe windows/
cp "$packages"/*.dmg macos/
image=$(basename macos/*.dmg)
installer=$(basename windows/*-setup.exe)
version=${installer#fide-} version=${version%-windows-*}
sum() { sha256sum "$1" | cut -d ' ' -f 1; }
# Fide gets the installer from GitHub and only takes it if it has this checksum.
echo "{\"version\": \"$version\", \"sha256\": {\"windows\": \"$(sum "windows/$installer")\", \"macos\": \"$(sum "macos/$image")\"}}" > latest.json

cp "$source"/website/*.webp "$source/../assets/fide.svg" .
sed -e "s|@VERSION@|$version|g" -e "s|@INSTALLER@|$installer|g" -e "s|@IMAGE@|$image|g" -e "s|@URL@|$url|g" "$source/website/index.html" > index.html
