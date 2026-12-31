# Publishing Fide

Pushing a version tag to [GitHub](https://github.com/Nandanrmenon/fide) builds, tests and publishes everything:

- **[fide.blatfiron.com](https://fide.blatfiron.com):** the page with the downloads, a signed apt repository, a signed dnf repository, the Windows installer and `latest.json`, which tells Fide that there is a new version. It only has the newest version.
- **[Releases on GitHub](https://github.com/Nandanrmenon/fide/releases):** the packages of all versions and their checksums.

## Publish a version

1. Set the version in `CMakeLists.txt`, in the line `project(fide VERSION …)`. Commit and push.
2. Wait for the *Build* workflow of this commit. Download the installer from its *Windows* artifact and try it.
3. Push a tag with the same version:

   ```bash
   git tag v2.1.0
   git push origin v2.1.0
   ```

If the tag and the version differ, or the login of the website does not work, it stops before it builds anything. If publishing fails halfway, choose *Re-run failed jobs*.

## Set up the website once

1. Create the subdomain with a folder of its own, and turn on HTTPS.
2. Create an SFTP account that can only reach this folder.

The address is saved on the computers of your users, so do not change it later. The server behind it can change. Uploading removes old files only from the folders `deb`, `rpm` and `windows`.

## Set up GitHub once

In *Settings > Environments*, create the environment `release`. Under *Deployment branches and tags*, choose *Selected branches and tags* and add the branch `main` and the tag `v*`. Then add these **environment secrets**:

| Secret | Value |
| --- | --- |
| `SFTP_HOST` | The name of the server |
| `SFTP_PORT` | Only if it is not 22 |
| `SFTP_USER` | The name of the account |
| `SFTP_PASSWORD` or `SFTP_KEY` | Its password, or a private key without a passphrase |
| `SFTP_PATH` | The folder of the website as the account sees it, `.` if it starts there |
| `SFTP_KNOWN_HOSTS` | Everything that `ssh-keyscan -p 22 <server>` prints. Compare it with what your hosting says: it proves that the upload goes to your server. |
| `FIDE_SIGNING_KEY` | Everything in the file of the [signing key](#the-signing-key), including the `BEGIN` and `END` lines |

To try the login, open *Actions > Build > Run workflow*. The job *Ready to publish* does it and publishes nothing.

In *Settings > Rules > Rulesets*, protect the tags `v*`, so that only you can create, change or delete them. Everyone who may create them can publish packages signed with your key.

## The signing key

apt and dnf use this key to check that packages really come from you. Always use the same one, or the updates of your users stop.

### 1. Create the key

Run all of this in one terminal:

```bash
export GNUPGHOME=$(mktemp -d)
gpg --batch --passphrase '' --quick-gen-key "Fide packages" rsa4096 sign never
gpg --armor --export-secret-keys > ~/fide-signing-key.asc
chmod 600 ~/fide-signing-key.asc
unset GNUPGHOME
```

The empty passphrase is intended: nobody is there to type one when CI signs the packages.

### 2. Keep a backup

Store the key somewhere private, such as a password manager, and never in the repository. If you lose it, users have to add a new key before they get updates. If someone else gets it, they can sign packages in your name, so create a new key and tell your users.

For a copy with a passphrase:

```bash
gpg --symmetric ~/fide-signing-key.asc
```

This creates `~/fide-signing-key.asc.gpg`. Once the key is on GitHub and you have checked the copy, delete the original.

## The old address

Fide 2.0 came from GitLab, and computers that installed it ask `https://nahnah.gitlab.io/fide` for updates. After the first release on the website, open *Build > Pipelines > New pipeline* in the GitLab project and run it once. From then on, the old address leads to the new one. Keep the GitLab project and its Pages public for that.

## If something goes wrong

| Problem | Cause |
| --- | --- |
| *Ready to publish* says that a secret is missing | It is not in the environment `release`. |
| "Host key verification failed" | `SFTP_KNOWN_HOSTS` does not fit the server or the port. |
| "Access failed: No such file" | `SFTP_PATH` is wrong. |
| "The tag is …, but CMakeLists.txt has version …" | Delete the tag, set the version and tag again. |
| The exported key file is empty | The key was created in another terminal. Repeat all commands of step 1 in one terminal. |
| Windows warns about an unknown publisher | The installer has no code-signing certificate. The key above is only for the Linux repositories. |
