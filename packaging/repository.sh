#!/bin/bash
# Makes a signed apt and a signed dnf repository from the packages:
#   repository.sh <folder with the packages> <output folder> <its address> <file with the private key>
# Runs on Debian with apt-utils, createrepo-c, gnupg and rpm.
set -euo pipefail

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

cat > index.html <<END
<!DOCTYPE html>
<html lang="en">
<meta charset="utf-8">
<meta name="viewport" content="width=device-width">
<title>Install Fide</title>
<style>body { font: 16px/1.5 system-ui, sans-serif; max-width: 46rem; margin: 3rem auto; padding: 0 1rem; color-scheme: light dark } pre { overflow: auto; padding: 1rem; border: 1px solid #8886; border-radius: 6px }</style>
<h1>Install Fide</h1>
<h2>Debian 13, Ubuntu 26.04 or newer</h2>
<pre>sudo apt install curl
sudo curl -fsSL --create-dirs -o /etc/apt/keyrings/fide.asc $url/fide.asc
sudo curl -fsSL -o /etc/apt/sources.list.d/fide.sources $url/fide.sources
sudo apt update
sudo apt install fide</pre>
<h2>Fedora 44 or newer</h2>
<pre>sudo curl -fsSL -o /etc/yum.repos.d/fide.repo $url/fide.repo
sudo dnf install fide</pre>
<p>Start it with <code>fide</code> or from the applications menu. New versions come with the usual updates of your system.</p>
<p>The package <code>fide-browser</code> adds the optional built-in browser.</p>
<p>Other downloads, such as the one for Windows, are on the <a href="https://gitlab.com/nahnah/fide/-/releases">releases page</a>.</p>
</html>
END
