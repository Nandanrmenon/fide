#!/bin/bash
# Publishes the files in dist/ as a GitLab release. Only for the "release" job of the CI,
# which provides the CI_ variables.
set -euo pipefail

cd "$(dirname "$0")/../../dist"
version=${CI_COMMIT_TAG#v}
packages="$CI_API_V4_URL/projects/$CI_PROJECT_ID/packages/generic/fide/$version"

shopt -s nullglob
installers=(*-setup.exe) debs=(*.deb) rpms=(*.rpm)
if ((${#installers[@]} != 1 || ${#debs[@]} != 2 || ${#rpms[@]} != 2)); then
  echo "Some packages are missing:"
  ls
  exit 1
fi
files=("${installers[@]}" "${debs[@]}" "${rpms[@]}")
sha256sum "${files[@]}" | tee SHA256SUMS

links='[]'
for file in "${files[@]}" SHA256SUMS; do
  echo "Uploading $file"
  curl --fail-with-body -sS --retry 3 --header "JOB-TOKEN: $CI_JOB_TOKEN" --upload-file "$file" "$packages/$file"
  echo
  links=$(jq --arg name "$file" --arg url "$packages/$file" \
    '. + [{name: $name, url: $url, direct_asset_path: ("/" + $name), link_type: "package"}]' <<< "$links")
done

jq -n --arg tag "$CI_COMMIT_TAG" --arg name "Fide $version" --argjson links "$links" \
  --rawfile description ../qt/packaging/release-notes.md \
  '{tag_name: $tag, name: $name, description: $description, assets: {links: $links}}' |
  curl --fail-with-body -sS --header "JOB-TOKEN: $CI_JOB_TOKEN" --header "Content-Type: application/json" \
    --data @- "$CI_API_V4_URL/projects/$CI_PROJECT_ID/releases"
