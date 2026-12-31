#!/bin/bash
# Whether Fide starts from the disk image, without the Qt of this computer:
#   macos-try.sh <disk image> <file for a picture of the screen>
set -euo pipefail

folder=$(mktemp -d)
hdiutil attach -nobrowse -readonly -mountpoint "$folder/image" "$1"
cp -R "$folder/image/Fide.app" "$folder/"
hdiutil detach "$folder/image"

program=$folder/Fide.app/Contents/MacOS/fide
lipo "$program" -verify_arch arm64 x86_64
mkdir -p "$folder/home" "$folder/project"
echo 'print("Hello")' > "$folder/project/main.py"
env -i HOME="$folder/home" PATH=/usr/bin:/bin "$program" "$folder/project" 2> "$folder/errors" &
fide=$!
sleep 10
screencapture -x "$2" || true
cat "$folder/errors"
kill -0 "$fide" || { echo "Fide has ended"; exit 1; }
kill "$fide"
# Nothing may be loaded from where Qt was installed for the build.
! find "$folder/Fide.app" -type f \( -name '*.dylib' -o -perm -100 \) -exec otool -L {} + |
  grep -E '^\s' | grep -vE '^\s(@|/usr/lib/|/System/)'
