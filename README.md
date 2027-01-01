# Fide

Fide is a simple code editor for Linux, Windows and macOS that plugins turn into an IDE for your language or framework. It is written in C++ with Qt 6.

> [!CAUTION]
> Fide was built with the help of large language models and is still experimental. Expect rough edges, and please [report](https://github.com/Nandanrmenon/fide/issues) what you find.

![The editor with a Python project and the terminal](assets/screenshots/editor.png)

| Git changes | Plugins |
| :---: | :---: |
| ![The changes of a file](assets/screenshots/git.png) | ![The list of plugins](assets/screenshots/plugins.png) |

## Features

- **Editor:** syntax highlighting, several cursors, folding, find and replace, two files side by side, and a light and a dark theme. It follows [`.editorconfig`](https://editorconfig.org) files.
- **Commands:** press Ctrl+Shift+P and type a part of its name to run any command of the menus.
- **Snippets:** a short word and Tab give you a longer text to fill in. Write your own in *Edit > Preferences… > Snippets*.
- **Files and search:** a file tree, an outline of the current file, go to file or symbol, and search and replace in the whole project. Images open in a viewer.
- **Nothing gets lost:** Fide keeps a copy of unsaved text and offers it after a crash.
- **Markdown:** a live preview next to the text, and buttons and shortcuts for formatting.
- **Git:** clone a repository from the welcome window: search your own and others on GitHub and GitLab, or paste an address. See changes next to the code, choose files and commit, pull, push, discard, merge branches, make tags and solve conflicts. Push a new project to GitHub, GitLab or another server: Fide can create the repository for you. Stash all changes or only some files, and bring them back later. Search the history, and see who changed a line.
- **GitHub and GitLab** (plugins): see pull requests, issues and builds in the Git panel, and open a file or commit on the website. Sign in with a code on the website, or use the program `gh` or `glab` if you have it. Push and pull can use the same sign-in. Fide keeps it in the password store of your system.
- **Chat with an agent** (plugin): let Claude Code, Claude, GitHub Copilot, Codex, Gemini, OpenCode or another agent of the [Agent Client Protocol](https://agentclientprotocol.com) explain and change your project. See [below](#agents).
- **Terminal:** your own shell in the project folder.
- **Code help:** completion, errors, formatting, renaming, finding definitions and references, and types and parameter names shown in the code, through language servers. The other places of the name at the cursor are marked. Fide can install some of them for you.
- **Run:** start your project or its tasks with a button. *Project > Edit Project Commands* adds your own to a `.fide.json` file.
- **Debugger:** breakpoints with conditions or messages, stepping, the call stack, variables and watches, for Python, JavaScript and TypeScript in Node.js, Dart and Flutter, Go, Rust, C and C++.
- **Tests:** run or debug a single test with the mark next to it.

### Debugging

Click left of a line number to set a breakpoint, or right-click there for a condition. Then choose what to run next to the Run button and press the bug button.

| Language | Debugger |
| --- | --- |
| Python, Node.js, Go | *Edit > Preferences… > Languages* installs it. |
| Dart, Flutter | Part of the SDK. |
| C, C++, Rust | Install gdb 14 or newer, or `lldb-dap` from LLVM. |

A program does not get what you type in the Console while it is debugged. Instead, you can enter expressions there while it is paused. Code that runs in a web browser cannot be debugged yet; use the browser's own tools for it.

### Agents

Install the plugin *AI Agents*, press Ctrl+Alt+I, choose an agent and write what you want. The agent sees which file is open and which lines are selected. Every change it makes is a row that shows the difference when you click it. The mode below the text says what the agent may do without asking you.

- You need an account or an API key of the company behind the agent. Fide keeps keys in the password store of your system.
- You need [Node.js](https://nodejs.org), unless the program of the agent is installed already. Fide asks before it downloads an agent.
- An agent sends parts of your project to its company and runs with your rights. Use it with projects you trust.
- **Claude** works in the chat with an API key or a Claude Console account. With a Claude subscription, choose *Claude Code* in the menu of agents: the program of Anthropic then runs in the same panel, and a button names the open file or the selected lines in your text. Continue your last session or choose an older one with a click.

## Plugins

The base app stays small, and you add what you need in *Edit > Plugins…*. When you open a project that a plugin fits, Fide offers to install it.

- **Languages:** Python, JavaScript and TypeScript, Dart, Go, Rust, C and C++, C#, Java, Kotlin, PHP, Ruby, Swift, Zig and more.
- **Frameworks:** Flutter, React, React Native, Next.js, Vue, Svelte, Angular, Django, FastAPI, Laravel, Rails, Spring Boot and more. They come with templates for *File > New Project…*. Flutter also has devices, emulators, hot reload and hot restart.
- **Services:** *GitHub*, *GitLab* and *AI Agents*. Fide has these features only if you install them.
- **Panels:** the *Built-in Browser* shows your web app or Flutter DevTools next to the code, and the *Android Emulator* does the same for virtual devices.

SDKs such as Flutter or Node.js are not part of the plugins. *Edit > Preferences…* shows which ones Fide found and lets you choose others.

A plugin is a single JSON file, so you can [write your own](docs/plugins.md).

## Install

### Debian 13, Ubuntu 26.04 or newer

Add the Fide repository once, then install it like any other package:

```bash
sudo apt install curl
sudo curl -fsSL --create-dirs -o /etc/apt/keyrings/fide.asc https://fide.blatfiron.com/fide.asc
sudo curl -fsSL -o /etc/apt/sources.list.d/fide.sources https://fide.blatfiron.com/fide.sources
sudo apt update
sudo apt install fide
```

### Fedora 44 or newer

```bash
sudo curl -fsSL -o /etc/yum.repos.d/fide.repo https://fide.blatfiron.com/fide.repo
sudo dnf install fide
```

dnf asks whether to trust the key of the repository.

On all of them, new versions come with the usual updates of your system. Start Fide from the applications menu or with `fide`.

### Windows 10 (1809) or newer

Download `fide-…-setup.exe` from the [download page](https://fide.blatfiron.com) and run it. It needs no administrator. Fide looks for a new version once a day and installs it if you want. You can turn this off in *Edit > Preferences…*.

Windows may warn about an unknown publisher, because the installer is not signed. Choose *More info*, then *Run anyway*.

### macOS 13 or newer

Download the `.dmg` from the [download page](https://fide.blatfiron.com), open it and drag Fide to *Applications*. It works on Macs with an Apple chip and with an Intel one.

Apple has not checked Fide, so macOS blocks it the first time. After you have tried to open it, go to *System Settings > Privacy & Security* and choose *Open Anyway*.

Fide looks for a new version once a day and installs it if you want, as on Windows.

### Built-in browser

It is large, so it is optional: choose it in the Windows installer, or install the package `fide-browser` on Linux. The version for macOS does not have it.

## Keyboard shortcuts

*Edit > Preferences… > Shortcuts* lists all of them and lets you change them. The most useful ones are:

| Keys | Action |
| --- | --- |
| Ctrl+P | Go to file |
| Ctrl+Shift+P | Find and run a command |
| Ctrl+Shift+O, Ctrl+T | Go to a symbol in the file or in the project |
| Alt+Left, Alt+Right | Go back and forward |
| Ctrl+Shift+F | Find in files |
| F2 | Rename symbol |
| Ctrl+/ | Toggle comment |
| Ctrl+D | Select the next match too |
| Alt+Up, Alt+Down | Move lines |
| Ctrl+Shift+D, Ctrl+Shift+K | Duplicate or delete lines |
| Ctrl+\ | Move the file to the other side |
| F5, Shift+F5 | Run and stop |
| F6 | Debug, or go on after a pause |
| F9 | Set or remove a breakpoint |
| F10, F11, Shift+F11 | Step over, into and out |
| Alt+F5, Alt+F6 | Run or debug the test at the cursor |
| F7, Shift+F7 | Next and previous change |
| Ctrl+B | Show or hide the left panel; bold in Markdown files |
| Ctrl+Alt+I | Chat with an agent |
| Ctrl+Alt+B | Show or hide the right panel, with the outline |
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
sudo apt install cmake g++ qt6-base-dev qt6-svg-dev qt6-svg-plugins qt6-webengine-dev
```

```bash
git clone https://github.com/Nandanrmenon/fide.git
cd fide
cmake -S . -B build
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
./build/fide
```

## Contributing

Issues and pull requests are welcome on [GitHub](https://github.com/Nandanrmenon/fide/issues). Maintainers find the steps for a new version in [the publishing guide](docs/publishing.md).

The first Fide, a GTK 4 app for Flutter written in TypeScript, was replaced by this version. Its code is still in the Git history.

## License

[GNU General Public License, version 3](LICENSE)
