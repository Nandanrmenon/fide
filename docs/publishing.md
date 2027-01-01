# Publishing Fide

Pushing a version tag to [GitHub](https://github.com/Nandanrmenon/fide) builds, tests and publishes everything:

- **[fide.blatfiron.com](https://fide.blatfiron.com):** the page with the downloads, a signed apt repository, a signed dnf repository, the downloads for Windows and macOS, and `latest.json`, which tells Fide that there is a new version and which checksums its installers have. It only has the newest version.
- **[Releases on GitHub](https://github.com/Nandanrmenon/fide/releases):** the packages of all versions with their notes and checksums.

## Publish a version

1. Set the version in `CMakeLists.txt`, in the line `project(fide VERSION …)`. Write what is new for users in [`CHANGELOG.md`](../CHANGELOG.md), below a heading with the version, such as `## 2.3.0`. Fide shows this after the update, and the release on GitHub has it too. Commit and push.
2. Wait for the *Build* workflow of this commit. Download the installer from its *Windows* artifact and try it.
3. Push a tag with the same version:

   ```bash
   git tag v2.1.0
   git push origin v2.1.0
   ```

If the tag and the version differ, or the notes or the signing key are missing, it stops before it builds anything. If publishing fails halfway, choose *Re-run failed jobs*. The website follows within an hour.

Fide for Windows and macOS updates itself from version 2.3 on. It downloads the installer from the release on GitHub and compares it with the checksum in `latest.json` on the website. So do not rename the installers, and do not replace the files of a release that is published.

## Set up the website once

GitHub cannot reach the server, so the server fetches each release from GitHub.

1. Create the subdomain with a folder of its own, and turn on HTTPS.
2. Copy [`packaging/fetch-site.sh`](../packaging/fetch-site.sh) to the server, outside the folder of the website.
3. Add a cron job that runs once an hour, with the real paths:

   ```bash
   bash /home/you/fetch-site.sh /home/you/domains/fide.blatfiron.com/public_html
   ```

The page itself is [`packaging/website/index.html`](../packaging/website/index.html). Change it there, not on the server, because each release replaces it.

The script does nothing if there is no new version. It needs `bash`, `curl` and `tar`. If the script changes in the repository, copy it again.

The address is saved on the computers of your users, so do not change it later. The server behind it can change. Old files are only removed from the folders `deb`, `rpm`, `windows` and `macos`.

## Set up GitHub once

In *Settings > Environments*, create the environment `release`. Under *Deployment branches and tags*, choose *Selected branches and tags* and add the branch `main` and the tag `v*`. Then add the **environment secret** `FIDE_SIGNING_KEY`: everything in the file of the [signing key](#the-signing-key), including the `BEGIN` and `END` lines.

To check it, open *Actions > Build > Run workflow*. The job *Ready to publish* compares it with the key that your users have, and nothing is published.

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
| *Ready to publish* says that the secret is missing | It is not in the environment `release`. |
| *Ready to publish* says that it is another key | Add the key that GitLab used. If it is lost, see [the signing key](#the-signing-key) and change `FINGERPRINT` in `build.yml`. |
| The cron job reports error 404 | There is no release on GitHub yet. |
| The website stays on the old version | Look at the output of the cron job. After a failure it tries again an hour later. |
| "CHANGELOG.md says nothing about version …" | Delete the tag, write the notes and tag again. |
| "The tag is …, but CMakeLists.txt has version …" | Delete the tag, set the version and tag again. |
| The exported key file is empty | The key was created in another terminal. Repeat all commands of step 1 in one terminal. |
| macOS blocks the app | It is not signed by an Apple developer account, which costs money every year. |
| Windows warns about an unknown publisher | The installer has no code-signing certificate. The key above is only for the Linux repositories. |
