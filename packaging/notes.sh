#!/bin/bash
# Prints the notes of one version from CHANGELOG.md, and fails if there are none:   notes.sh <version>
set -euo pipefail

notes=$(awk -v version="$1" '/^## / {wanted = ($2 == version); next} wanted' "$(dirname "$0")/../CHANGELOG.md")
if [ -z "${notes//[[:space:]]/}" ]; then
  echo "CHANGELOG.md says nothing about version $1." >&2
  exit 1
fi
printf '%s\n' "$notes" | sed '/./,$!d'
