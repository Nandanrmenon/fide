# Publishing Fide

Pushing a version tag makes GitLab CI build, test and publish everything:

- **Releases page:** the Windows installer, the `.deb` and `.rpm` packages and their checksums. The files are stored in the project's package registry.
- **GitLab Pages:** a signed apt repository and a signed dnf repository, with a page that tells users how to add them. This needs the [signing key](#set-up-the-signing-key-once).

The GitLab project and its Pages have to be public, or nobody else can download anything.

## Publish a version

1. Set the version in `CMakeLists.txt`, in the line `project(fide VERSION …)`. Commit and push.
2. Wait for the *Build* workflow of this commit on [GitHub](https://github.com/Nandanrmenon/fide/actions). Download the installer from its *Windows* artifact and try it. GitLab only builds tags, because its minutes are limited; one release takes about 35.
3. Push a tag with the same version:

   ```bash
   git tag v2.0.0
   git push origin v2.0.0
   ```

If the tag and the version differ, the pipeline stops before it builds anything.

## Set up the signing key once

apt and dnf use this key to check that packages really come from you. Without it, the releases page still works, but the `pages` job does not run and there are no repositories.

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

### 2. Add it to GitLab

In *Settings > CI/CD > Variables*, add a variable:

| Field | Value |
| --- | --- |
| Type | File |
| Visibility | Visible |
| Protect variable | On |
| Expand variable reference | Off |
| Key | `FIDE_SIGNING_KEY` |
| Value | Everything that `cat ~/fide-signing-key.asc` prints, including the `BEGIN` and `END` lines |

*Masked* does not work, because GitLab cannot mask a value with line breaks. *Visible* does not make the key public: maintainers can see it in the settings.

### 3. Protect the version tags

In *Settings > Repository > Protected tags*, add the wildcard `v*` and allow **Maintainers** to create them. A protected variable is only available to protected branches and tags, so without this step the `pages` job does not run.

Everyone who may create these tags can publish packages signed with your key.

### 4. Set the address of the repositories

In *Deploy > Pages*, turn off *Use unique domain*, so that the address is `https://nahnah.gitlab.io/fide`. The README and the release notes use it, and it is saved on the computers of your users, so do not change it later. GitLab may only show this setting after the first `pages` job; turn it off then and run that job again, because the address is written into the files.

### 5. Keep a backup

Store the key somewhere private, such as a password manager, and never in the repository. If you lose it, users have to add a new key before they get updates. If someone else gets it, they can sign packages in your name, so create a new key and tell your users.

For a copy with a passphrase:

```bash
gpg --symmetric ~/fide-signing-key.asc
```

This creates `~/fide-signing-key.asc.gpg`. Once the key is in GitLab and you have checked the copy, delete the original.

## If something goes wrong

| Problem | Cause |
| --- | --- |
| "Unable to create masked variable" | Set the visibility to *Visible*. |
| The exported key file is empty | The key was created in another terminal. Repeat all commands of step 1 in one terminal. |
| `apt install fide` does not find the package | The `pages` job did not run, Pages is not public, or the user has not added the repository. |
| There is no `pages` job | `FIDE_SIGNING_KEY` is missing, or the tag is not protected. |
| The `version` job fails | The tag does not match the version in `CMakeLists.txt`. |
| Windows warns about an unknown publisher | The installer has no code-signing certificate. The key above is only for the Linux repositories. |
