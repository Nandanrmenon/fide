# Fide - Flutter IDE for Linux
Fide is a lightweigth, native GTK4 & libadwaita IDE designed specifically for Flutter developement on Linux. Built with performance and GNOME HIG (Human Interface Guidelines) in mind, Fide provides a clean, distraction-free environment with an Xcode-inspired dashboard, multi-step project creation wizards, and deep desktop integration.

> [!CAUTION]
> Project Status & Disclaimer.
> This project was built with the assistance of Large Language Models (LLMs) as a way to explore native app development. It’s an experimental release—while it works well for my use cases, you may encounter edge cases or unexpected bugs.

## Screenshots

| | |
| :---: | :---: |
| ![Screenshot 1](assets/s1.png) | ![Screenshot 2](assets/s2.png) |
| ![Screenshot 3](assets/s3.png) | ![Screenshot 4](assets/s4.png) |
| ![Screenshot 5](assets/s5.png) | ![Screenshot 6](assets/s6.png) |
| ![Screenshot 7](assets/s7.png) | ![Screenshot 8](assets/s8.png) |
| ![Screenshot 9](assets/s9.png) | ![Screenshot 10](assets/s10.png) |

## Key Features

- Interactive Project Creation Wizard: A guided multi-step flow to bootstrap new Flutter projects:
    - Project naming (`snake_case`) and organization namespace/domain (e.g., `com.example`).
    - Template selection (`app`, `package`, `plugin`, `skeleton`), complete with smart handling for pure Dart packages (automatically bypassing incompatible platform flags).
    - Target platform configuration checkboxes (`Android`, `iOS`, `Linux`, `macOS`, `Windows`, `Web`).
- Advanced Tabbed Interface
    - Seamlessly manage multiple open files with GNOME's native tab bar.
    - Fast switching, clean layout, and quick file closure handling.
- Language Server Protocol (LSP) Integration:
    - Real-time code diagnostics, autocomplete suggestions, and code navigation powered directly by the Dart/Flutter language server.
- Integrated Terminal & Task Output:
    - Dedicated build, run, and task output panels with real-time subprocess pipe streaming.
    - Instantly track compilation logs, error output, and package installation progress without leaving the IDE.
- Granular Editor Customization:
    - Toggle Line Numbers and Current Line Highlighting for optimal readability.
    - Configure Auto-Indentation and choose between tabs or spaces with custom Tab Widths (2, 4, or 8 spaces).
- Background Auto-Save:
    - Optional non-blocking background auto-save timer ensuring your modifications are preserved automatically every 5 seconds.

## Tech Stack
- Language: TypeScript (compiled via GJS / GNOME JavaScript)
- UI Toolkit: GTK 4 & Libadwaita (`Adw`)
- Core Tooling: Flutter SDK, Gio, GLib

## Getting Started
### Prerequisites
Ensure you have the following packages installed on your Linux system (Arch Linux example):
- `gjs`
- `gtk4`
- `libadwaita`
- `nodejs` & `npm` (for building)
- `flutter` (Flutter SDK installed and available in your PATH)

### Development Setup

1. Clone the repository
```bash
git clone https://github.com/yourusername/fide.git
cd fide
```
2. Install dependencies and build
```bash
npm install
npm run build
```
3. Run the application
```bash
npm start
```

### Qt version (in progress)

A cross-platform port to C++ and Qt 6 lives in [`qt/`](qt/). The base app is a simple editor with a file tree, search and replace, Git, and your own run commands. Everything else is a plugin:

- **Install what you need:** *Edit > Plugins…* has Flutter, React, Next.js, Vue, Svelte, Angular, Django, FastAPI, Laravel, Rails, Spring Boot, Rust, Go, C++, .NET and more. When you open a project or file that a plugin fits, Fide offers to install it.
- **What a plugin adds:** highlighting, language servers, run commands, tasks and project templates. The Flutter plugin also adds devices, emulators, hot reload and hot restart.
- **Panels:** the *Built-in Browser* plugin shows your web app, and Flutter DevTools with its widget inspector, next to the code. The *Android Emulator* plugin does the same for Android virtual devices. Both are optional.
- **New projects:** *File > New Project…* has templates from all plugins and installs the plugin you need.
- **Write your own:** a plugin is a single JSON file. See [the plugin guide](qt/docs/plugins.md).
- **Language servers and SDKs** are installed separately. *Preferences > Languages* and *Preferences > Programs* show what was found.
- **Your own commands:** *Project > Edit Project Commands* creates a `.fide.json` with extra `run` and `tasks` entries.

The Terminal tab at the bottom (Ctrl+`) runs your own shell in the project folder.
Copy with Ctrl+Shift+C and paste with Ctrl+Shift+V. There is no debugger yet.

It needs CMake 3.21+, a C++20 compiler and Qt 6.8+ with the Svg module (Fedora: `sudo dnf install qt6-qtbase-devel qt6-qtsvg-devel`). The built-in browser is only built if Qt WebEngine is there too (Fedora: `qt6-qtwebengine-devel`); otherwise web pages open in your usual browser.

```bash
cmake -S qt -B qt/build
cmake --build qt/build --parallel
ctest --test-dir qt/build --output-on-failure
./qt/build/fide
```

GitLab CI builds, tests and packages it: an installer for Windows, `.deb` for Debian 13 and Ubuntu 26.04 or newer, and `.rpm` for Fedora 44 or newer. The macOS job needs a GitLab plan with macOS runners; set the CI/CD variable `FIDE_MACOS_CI` to `1` to turn it on.

#### Publishing a version

1. Set the version in `qt/CMakeLists.txt`, commit and push.
2. Push a tag with the same version: `git tag v2.0.0 && git push origin v2.0.0`.

The packages then appear on the [releases page](https://gitlab.com/nahnah/fide/-/releases). If the CI/CD variable `FIDE_SIGNING_KEY` is set, GitLab Pages also gets an apt and a dnf repository, with a page that says how to add them. To set it up once:

```bash
export GNUPGHOME=$(mktemp -d)
gpg --batch --passphrase '' --quick-gen-key "Fide packages" rsa4096 sign never
gpg --armor --export-secret-keys > ~/fide-signing-key.asc
unset GNUPGHOME
```

In *Settings > CI/CD > Variables*, add `FIDE_SIGNING_KEY` with the type *File*, the content of that file, and *Protect variable* on. Protect the tags `v*` in *Settings > Repository > Protected tags*, or the job does not see the key. Keep the file somewhere safe and private: users trust this key, and updates have to be signed with the same one.

### Packaging & Installation (Arch Linux)
Fide includes support for packaging via an Arch Linux `PKGBUILD`.

Build and install the package locally using makepkg:

```bash
makepkg -si
```

## Contributing

Contributions, issues, and feature requests are welcome! Feel free to check the [issues page.](https://gitlab.com/nahnah/fide/issues)