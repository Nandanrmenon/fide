#!/bin/bash
# Checks before a release that FIDE_SIGNING_KEY is the private key with this FINGERPRINT.
set -euo pipefail

[ -n "${FIDE_SIGNING_KEY:-}" ] || { echo "The secret FIDE_SIGNING_KEY is missing."; exit 1; }
found=$(gpg --batch --show-keys --with-colons <<< "$FIDE_SIGNING_KEY" 2> /dev/null |
  awk -F: '$1 == "sec" {secret = 1} $1 == "fpr" && secret {print $10; exit}') || true
[ -n "$found" ] || { echo "FIDE_SIGNING_KEY is not a private key."; exit 1; }
[ "$found" = "$FINGERPRINT" ] || { echo "FIDE_SIGNING_KEY is another key: $found"; exit 1; }
echo "The signing key is the right one."
