Fide is a simple code editor that grows with plugins.

**Windows 10 (1809) or newer:** download and run the `setup.exe`. It needs no administrator. Windows may warn about an unknown publisher, because the installer is not signed: choose *More info*, then *Run anyway*.

**Debian 13, Ubuntu 26.04 or newer:** install it from the Fide repository, which also brings updates:

```bash
sudo apt install curl
sudo curl -fsSL --create-dirs -o /etc/apt/keyrings/fide.asc https://nahnah.gitlab.io/fide/fide.asc
sudo curl -fsSL -o /etc/apt/sources.list.d/fide.sources https://nahnah.gitlab.io/fide/fide.sources
sudo apt update
sudo apt install fide
```

**Fedora 44 or newer:**

```bash
sudo curl -fsSL -o /etc/yum.repos.d/fide.repo https://nahnah.gitlab.io/fide/fide.repo
sudo dnf install fide
```

The built-in browser is optional and large. On Linux it is the package `fide-browser`; on Windows, choose it in the installer.
