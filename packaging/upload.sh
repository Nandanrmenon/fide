#!/bin/bash
# Sends the website to the server over SFTP:
#   upload.sh <folder>   or   upload.sh --check   to only try the login
# Variables: SFTP_HOST, SFTP_USER, SFTP_PATH, SFTP_KNOWN_HOSTS (what ssh-keyscan prints),
# SFTP_PASSWORD or SFTP_KEY (a private key), and SFTP_PORT if it is not 22.
set -euo pipefail

for name in SFTP_HOST SFTP_USER SFTP_PATH SFTP_KNOWN_HOSTS; do
  [ -n "${!name:-}" ] || { echo "The secret $name is missing."; exit 1; }
done
[ -n "${SFTP_PASSWORD:-}${SFTP_KEY:-}" ] || { echo "The secret SFTP_PASSWORD or SFTP_KEY is missing."; exit 1; }

private=$(mktemp -d)
trap 'rm -rf "$private"' EXIT
printf '%s\n' "$SFTP_KNOWN_HOSTS" > "$private/hosts"
ssh="ssh -a -x -o StrictHostKeyChecking=yes -o UserKnownHostsFile=$private/hosts"
if [ -n "${SFTP_KEY:-}" ]; then
  (umask 077 && printf '%s\n' "$SFTP_KEY" > "$private/key")
  ssh+=" -o BatchMode=yes -o IdentitiesOnly=yes -i $private/key"
fi
export LFTP_PASSWORD=${SFTP_PASSWORD:-none}

send() {
  lftp -f /dev/stdin <<END
set cmd:fail-exit yes
set net:max-retries 3
set net:timeout 30
set sftp:connect-program "$ssh"
open --env-password -p ${SFTP_PORT:-22} --user "$SFTP_USER" "sftp://$SFTP_HOST"
cd "$SFTP_PATH"
$1
END
}

if [ "$1" = --check ]; then
  send 'cls -1 > /dev/null'
  echo "The login works."
  exit
fi

# First the packages, then the lists that name them, and what announces the version last. Only
# the folders of the packages are tidied up, because the server may keep files of its own.
cd "$1"
lists='-x ^deb/(In)?Release -x ^rpm/repodata/repomd -x ^latest\.json$'
send "
mirror -R --verbose --no-perms --transfer-all -I *.deb -I *.rpm -I *.exe . .
mirror -R --verbose --no-perms --transfer-all -X *.deb -X *.rpm -X *.exe $lists . .
mirror -R --verbose --no-perms --transfer-all -X *.deb deb deb
mirror -R --verbose --no-perms --transfer-all rpm/repodata rpm/repodata
mirror -R --verbose --no-perms --delete deb deb
mirror -R --verbose --no-perms --delete rpm rpm
mirror -R --verbose --no-perms --delete windows windows
put latest.json"
