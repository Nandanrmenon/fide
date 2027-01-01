#!/bin/bash
# Publishes the files in dist/ as a GitHub release, with the website that the server fetches from
# there, see fetch-site.sh. Only for the "publish" job of .github/workflows/build.yml, which
# provides the variables.
set -euo pipefail

cd "$(dirname "$0")/.."
tag=$GITHUB_REF_NAME

shopt -s nullglob
installers=(dist/*-setup.exe) debs=(dist/*.deb) rpms=(dist/*.rpm) images=(dist/*.dmg)
if ((${#installers[@]} != 1 || ${#debs[@]} != 2 || ${#rpms[@]} != 2 || ${#images[@]} != 1)); then
  echo "Some packages are missing:"
  ls dist
  exit 1
fi
(cd dist && sha256sum -- *.exe *.dmg *.deb *.rpm | tee SHA256SUMS)

key=$(mktemp)
notes=$(mktemp)
trap 'rm -f "$key" "$notes"' EXIT
printf '%s\n' "$FIDE_SIGNING_KEY" > "$key"
bash packaging/repository.sh dist site https://fide.blatfiron.com "$key"
cp dist/SHA256SUMS site/
tar -czf dist/site.tar.gz -C site .

{
  bash packaging/notes.sh "${tag#v}"
  printf '\n## Install\n\n'
  cat packaging/release-notes.md
} > "$notes"

# A job that failed halfway can be run again.
gh release view "$tag" > /dev/null 2>&1 ||
  gh release create "$tag" --verify-tag --draft --title "Fide ${tag#v}" --notes-file "$notes"
gh release upload "$tag" --clobber "${installers[@]}" "${images[@]}" "${debs[@]}" "${rpms[@]}" dist/SHA256SUMS \
  dist/site.tar.gz site/latest.json
gh release edit "$tag" --draft=false
