# Fide

Fide is a simple code editor for Linux and Windows that plugins turn into an IDE for your language or framework. It is written in C++ with Qt 6.

> [!CAUTION]
> Fide was built with the help of large language models and is still experimental. Expect rough edges, and please [report](https://gitlab.com/nahnah/fide/-/issues) what you find.

![The editor with a Python project and the terminal](assets/screenshots/editor.png)

| Git changes | Plugins |
| :---: | :---: |
| ![The changes of a file](assets/screenshots/git.png) | ![The list of plugins](assets/screenshots/plugins.png) |

## Features

- **Editor:** syntax highlighting, find and replace, automatic saving, and a light and a dark theme.
- **Files and search:** a file tree, go to file, and search and replace in the whole project. Images open in a viewer.
- **Markdown:** a live preview next to the text, and buttons and shortcuts for formatting.
- **Git:** see changes, commit, pull, push, and create or switch branches.
- **Terminal:** your own shell in the project folder.
- **Code help:** completion, errors, formatting, renaming, and finding definitions and references, through language servers. Fide can install some of them for you.
- **Run:** start your project or its tasks with a button. *Project > Edit Project Commands* adds your own to a `.fide.json` file.

There is no debugger yet.

## Plugins

The base app stays small, and you add what you need in *Edit > Plugins…*. When you open a project that a plugin fits, Fide offers to install it.

- **Languages:** Python, JavaScript and TypeScript, Dart, Go, Rust, C and C++, C#, Java, Kotlin, PHP, Ruby, Swift, Zig and more.
- **Frameworks:** Flutter, React, React Native, Next.js, Vue, Svelte, Angular, Django, FastAPI, Laravel, Rails, Spring Boot and more. They come with templates for *File > New Project…*. Flutter also has devices, emulators, hot reload and hot restart.
- **Panels:** the *Built-in Browser* shows your web app or Flutter DevTools next to the code, and the *Android Emulator* does the same for virtual devices.

SDKs such as Flutter or Node.js are not part of the plugins. *Edit > Preferences…* shows which ones Fide found and lets you choose others.

A plugin is a single JSON file, so you can [write your own](docs/plugins.md).

## Install

### Debian 13, Ubuntu 26.04 or newer

Add the Fide repository once, then install it like any other package:

```bash
sudo apt install curl
sudo curl -fsSL --create-dirs -o /etc/apt/keyrings/fide.asc https://nahnah.gitlab.io/fide/fide.asc
sudo curl -fsSL -o /etc/apt/sources.list.d/fide.sources https://nahnah.gitlab.io/fide/fide.sources
sudo apt update
sudo apt install fide
```

### Fedora 44 or newer

```bash
sudo curl -fsSL -o /etc/yum.repos.d/fide.repo https://nahnah.gitlab.io/fide/fide.repo
sudo dnf install fide
```

dnf asks whether to trust the key of the repository.

On all of them, new versions come with the usual updates of your system. Start Fide from the applications menu or with `fide`.

### Windows 10 (1809) or newer

Download `fide-…-setup.exe` from the [releases page](https://gitlab.com/nahnah/fide/-/releases) and run it. It needs no administrator. To update, run the installer of the new version.

Windows may warn about an unknown publisher, because the installer is not signed. Choose *More info*, then *Run anyway*.

### Built-in browser

It is large, so it is optional: choose it in the Windows installer, or install the package `fide-browser` on Linux.

## Keyboard shortcuts

| Keys | Action |
| --- | --- |
| Ctrl+P | Go to file |
| Ctrl+Shift+F | Find in files |
| F2 | Rename symbol |
| Ctrl+/ | Toggle comment |
| Ctrl+B | Show or hide the sidebar; bold in Markdown files |
| Ctrl+I, Ctrl+K | Italic and link in Markdown files |
| Ctrl+Shift+M | Show or hide the Markdown preview |
| Ctrl+J | Show or hide the bottom panel |
| Ctrl+` | Show or hide the terminal |
| Ctrl+Shift+C, Ctrl+Shift+V | Copy and paste in the terminal |

## Build from source

You need CMake 3.21+, a C++20 compiler and Qt 6.8+ with the Svg module. Qt WebEngine is optional; without it, web pages open in your usual browser.

```bash
# Fedora
sudo dnf install cmake gcc-c++ qt6-qtbase-devel qt6-qtsvg-devel qt6-qtwebengine-devel
# Debian and Ubuntu
sudo apt install cmake g++ qt6-base-dev qt6-svg-dev qt6-webengine-dev
```

```bash
git clone https://gitlab.com/nahnah/fide.git
cd fide
cmake -S . -B build
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
./build/fide
```

The code also has macOS support, but there are no packages for it and it has not been tested there. Its CI job needs a GitLab plan with macOS runners; set the CI/CD variable `FIDE_MACOS_CI` to `1` to turn it on.

## Contributing

Issues and merge requests are welcome on [GitLab](https://gitlab.com/nahnah/fide/-/issues). Maintainers find the steps for a new version in [the publishing guide](docs/publishing.md).

The first Fide, a GTK 4 app for Flutter written in TypeScript, was replaced by this version. Its code is still in the Git history.

## License

[GNU General Public License, version 3](LICENSE)
