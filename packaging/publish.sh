#!/bin/bash
# Publishes the files in dist/ on the website and as a GitHub release. Only for the "publish"
# job of .github/workflows/build.yml, which provides the variables.
set -euo pipefail

cd "$(dirname "$0")/.."
tag=$GITHUB_REF_NAME

shopt -s nullglob
installers=(dist/*-setup.exe) debs=(dist/*.deb) rpms=(dist/*.rpm)
if ((${#installers[@]} != 1 || ${#debs[@]} != 2 || ${#rpms[@]} != 2)); then
  echo "Some packages are missing:"
  ls dist
  exit 1
fi
(cd dist && sha256sum -- *.exe *.deb *.rpm | tee SHA256SUMS)

key=$(mktemp)
trap 'rm -f "$key"' EXIT
printf '%s\n' "$FIDE_SIGNING_KEY" > "$key"
bash packaging/repository.sh dist site https://fide.blatfiron.com "$key"
cp dist/SHA256SUMS site/

# A job that failed halfway can be run again.
gh release view "$tag" > /dev/null 2>&1 ||
  gh release create "$tag" --verify-tag --draft --title "Fide ${tag#v}" --notes-file packaging/release-notes.md
gh release upload "$tag" --clobber "${installers[@]}" "${debs[@]}" "${rpms[@]}" dist/SHA256SUMS
bash packaging/upload.sh site
gh release edit "$tag" --draft=false
