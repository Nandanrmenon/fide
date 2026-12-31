#!/bin/bash
# Makes the disk image for macOS:   macos.sh <build folder> <output folder>
set -euo pipefail

version=$(sed -n 's/^project(fide VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)
stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT
app=$stage/Fide.app
cp -R "$1/fide.app" "$app"
macdeployqt "$app"
# Without an Apple developer account. Macs with an Apple chip do not start programs without any
# signature, and macdeployqt has changed the files since they got theirs.
codesign --force --deep --sign - "$app"
codesign --verify --deep --strict "$app"
ln -s /Applications "$stage/Applications"

mkdir -p "$2"
image=$2/fide-$version-macos.dmg
for try in 1 2 3 4; do # it is sometimes "busy"
  hdiutil create -volname Fide -srcfolder "$stage" -format UDZO -ov "$image" && exit
  sleep 5
done
exit 1
