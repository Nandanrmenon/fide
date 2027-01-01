# Writing a Fide plugin

A plugin is one JSON file that describes a language, framework or tool. It contains no code, so the same file works on Linux, Windows and macOS. The plugins that come with Fide are in [`plugins/`](../plugins/) and are good starting points; `make.json` is short, `flutter.json` uses nearly everything.

Install your own with **Edit > Plugins… > Add from File…**. Fide copies the file to the `plugins` folder of its configuration (`~/.config/fide/plugins` on Linux). A plugin with the id of an official one replaces it. After changing your file, add it again.

> A plugin chooses which programs Fide runs, and language servers start by themselves. Only add plugins from people you trust.

## Example

```json
{
  "id": "hugo",
  "name": "Hugo",
  "version": "1.0.0",
  "description": "Hugo websites",
  "category": "Frameworks",
  "projects": [
    {
      "name": "Hugo",
      "when": {"files": ["hugo.toml", "hugo.yaml"]},
      "run": [{"name": "hugo server", "command": "hugo server -D"}],
      "tasks": [
        {"name": "Build", "command": "hugo --minify"},
        {"name": "New Page…", "command": "hugo new ${path}", "ask": [{"id": "path", "name": "Path, such as posts/first.md:"}]}
      ]
    }
  ],
  "templates": [{"name": "Hugo site", "command": "hugo new site ${name}"}]
}
```

## Top level

| Key | Meaning |
| --- | --- |
| `id` | Required. Lower case letters, digits and dashes. |
| `name`, `description`, `category`, `version` | Shown to the user. `name` is required; `version` is only informative. |
| `requires` | Ids of plugins this one builds on. They are installed along with it. |
| `suggestFor` | A [condition](#conditions). Fide offers the plugin in projects that it holds for, as it does for those in `projects`. |
| `languages`, `servers` | File types and their language servers. |
| `debuggers` | Debuggers for languages. |
| `tests` | How to find single tests in a file and run them. |
| `projects` | How to recognise a project, and what can be run in it. |
| `templates` | Entries for **New Project…**. |
| `panels` | Tabs next to the editor. |
| `tools`, `paths` | Where to find programs that are not on the PATH. |
| `environment`, `settings` | Environment variables for the programs Fide starts. |

## Languages and servers

```json
"languages": [{"id": "lua", "name": "Lua", "suffixes": ["lua"], "lineComment": "--",
               "blockComment": ["--[[", "]]"], "keywords": "and break do", "server": "lua", "interpreter": "lua"}],
"servers": [{"id": "lua", "name": "Lua", "commands": ["lua-language-server"], "install": "Install lua-language-server"}]
```

- `id` of a language is its [LSP language id](https://microsoft.github.io/language-server-protocol/specifications/lsp/3.17/specification/#textDocumentItem).
- `fileNames` matches whole names, such as `Dockerfile`. `interpreter` runs the current file. With `"preview": true`, running a file shows it in the browser instead.
- `grammar` picks the highlighter: `generic` (the default, which uses the keys below), `dart`, `xml`, `json`, `yaml`, `markdown` or `plain`.
- For `generic`: `keywords`, `lineComment`, `blockComment`, `multilineQuotes` (quote characters whose strings may span lines), and the switches `tripleSingleQuotes`, `ignoreCase` (write the keywords in upper case), `lifetimes` (as in Rust) and `commentAfterSpace` (as in shells).
- `commands` of a server are tried in order until one works. `install` tells the user how to get it.
- `options` are sent to the server when it starts, as its `initializationOptions`. The server's documentation lists them.
- `checks` names programs that may be there without being a language server, with a pattern for what their `--version` prints, such as `{"tsc": "^Version ([7-9]|[1-9]\\d)"}`. **Preferences > Languages** then offers to install the server if none fits.

### Installing a server

With `managed`, **Preferences > Languages** has an **Install** button for the server. Fide installs it into a folder of its own, which **Remove** deletes, and uses it if the user has no other. There are three ways:

```json
"managed": {"needs": ["npm"], "commands": ["npm install --prefix \"${dir}\" --ignore-scripts bash-language-server@latest"]}
"managed": {"github": "LuaLS/lua-language-server", "files": {"linux-x86_64": "lua-language-server-*-linux-x64.tar.gz"}}
"managed": {"files": {"any": {"url": "https://example.com/server-1.0.tar.gz", "sha256": "…"}}}
```

- `commands` run one after the other in the folder, which is `${dir}`. There is no shell. They may use programs that an earlier one installed. `needs` lists programs that have to be there first; also list them in `tools`, with a `hint`.
- `files` has a file for each system: `linux`, `macos` or `windows`, then `-x86_64` or `-arm64`; or `any`. With `github` it is a pattern for a file of the newest release, whose checksum GitHub gives. Otherwise `sha256` is required. A file with another checksum is not installed.
- A file is an archive (`.zip`, `.tar.gz`, `.tar.xz`) or a single program (`.gz`), which gets the name of the server's first command.
- Fide looks for the program in the folder itself, `bin`, `Scripts`, `node_modules/.bin`, and in the folders in it and their `bin`.
- `environment` is set for the commands and for the server. Servers with the same `folder` share one installation; without it, the name is the server's `id`.

## Debuggers

Fide works with every debugger that speaks the [Debug Adapter Protocol](https://microsoft.github.io/debug-adapter-protocol/implementors/adapters/).

```json
"debuggers": [{
  "id": "debugpy", "name": "Python debugger", "languages": ["python"],
  "commands": ["debugpy-adapter"], "install": "pip install debugpy",
  "launch": {"type": "python", "python": "${tool:python}", "cwd": "${folder}", "console": "internalConsole"},
  "file": {"program": "${file}"}
}]
```

- `commands`, `install` and `managed` are the same as for a server. No server and debugger may have the same `id`.
- A command that contains `${port}` is a debugger that listens on that port of 127.0.0.1. Others use their input and output.
- A command may name a file that Fide installed, as in `node "${dir}/server.js"`.
- `languages` are those that can have breakpoints.
- `launch` is sent to the debugger when it starts something. What belongs in it is up to the debugger. Add `"request": "attach"` to attach instead.
- `file` is added to that for the current file. It may be a list of entries, each with its own `languages`.
- `"programs": true` makes *Debug > Debug a Program…* use it.

A `run` command of a project can be debugged if it has `debug`, which is added to `launch` too:

```json
{"name": "cargo run", "command": "cargo run",
 "debug": {"with": "rust-native", "before": "cargo build", "program": "${folder}/target/debug/${crate}${exe}"}}
```

- `with` is the id of the debugger, which may be in another plugin. `arguments` are added to the debugger's own command.
- `before` is a command, or a list of them, to run first.
- `controls` has the `reload` and `restart` requests to send, the `ready` event after which the debugger accepts them, and `reloadOnSave`.
- Placeholders are those of the command, and `${folder}`, `${file}` (the current one), `${exe}` (`.exe` on Windows), `${out}` (a place for a program that is built only for this) and `${tool:name}` (the full path of a program).

To see what Fide and a debugger say to each other, start Fide with `QT_LOGGING_RULES=fide.debugger=true`.

## Tests

```json
"tests": [{
  "languages": ["python"], "files": "(^|/)test_[^/]*\\.py$",
  "pattern": "^\\s*def (?<name>test\\w*)", "group": "^class (?<name>\\w+)", "separator": "::",
  "command": "python -m pytest \"${file}::${id}\"",
  "debug": {"with": "debugpy", "module": "pytest", "args": ["${file}::${id}"]}
}]
```

- The first entry that fits is used: `files` is a regular expression for the path in the project, and `when` a condition as below.
- `pattern` finds the tests and `group` what they can be grouped in, both with the name in the group `name`. A match has to start at the start of its line. The indentation tells which tests are in a group.
- `command` runs a test or a group in `folder`, or else in the project. A test passed if the exit code is 0. `debug` is the same as for a `run` command.
- Placeholders: `${name}`, `${id}` (the names of the groups and the test, joined with `separator`, or else a space), `${pattern}` (the id as a regular expression), `${file}`, `${dir}` (its folder) and `${module}` (its path in the project with dots, without the suffix).

## Projects

Every entry whose `when` holds in the project folder adds its commands. `startServer` names a language server to start with the project instead of with the first file.

A command has a `name` and a `command`, and optionally:

- `folder`: where to run it, relative to the project.
- `when`: a condition, as below.
- `each`: repeats the command, with `${item}` standing for each `{"files": ["main.py"]}` that exists, each folder in `{"folders": "cmd"}`, each key in `{"file": "package.json", "keys": "scripts"}`, or the first group of each match in `{"file": "Makefile", "lines": "^(\\w+):"}`. `matching` and `excluding` filter the items.
- `before` (run): a command, or a list of them, to run first, such as a build.
- `debug` (run): how to debug it, see [Debuggers](#debuggers).
- `ask` (tasks): questions whose answers replace `${id}`. Add `choices` for a list, and `split` if the answer is several arguments.
- `options` (run): lists next to the Run button, such as a build mode. The choice replaces `${id}`.
- `devices` (run): a `list` command that prints a JSON array, and the names of its `id`, `name`, `supported` and `emulator` fields. Instead of JSON, `pattern` can be a regular expression that matches each device, with the groups `id`, `name` and `emulator` (not empty for an emulator). The device replaces `${device}`. `emulators`, `emulatorPattern` (a regular expression with groups `id` and `name`) and `startEmulator` add emulators that can be started. `extra` lists more devices, each with an `id`, a `name` and an optional `when`. `hint` is shown if there is no device.
- `preview` (run): a regular expression that finds the address of the running web app in the output. Without it, Fide uses the first local address the program prints.
- `controls` (run): the keys to send for `reload` and `restart`, the `ready` text the program prints once it accepts them, and `reloadOnSave` with file suffixes.

`variables` defines more placeholders. The first entry whose `when` holds is used:

```json
"variables": {"manager": [{"value": "yarn", "when": {"files": ["yarn.lock"]}}, {"value": "npm"}]}
```

Instead of a `value`, an entry can have `from`, which takes the first item of an `each`, such as `{"from": {"file": "pubspec.yaml", "lines": "^name:\\s*(\\w+)"}}`. `${cores}` is always there: how many compilers this computer has the cores and the memory for.

Commands do not go through a shell, so pipes, `&&` and `$HOME` do not work in them. A value always stays one argument, whatever characters it contains.

### Conditions

All parts of a condition must hold. A list of conditions holds if any of them does.

| Part | Holds if |
| --- | --- |
| `"files": ["*.csproj", "a.sln"]` | any of them exists |
| `"contains": {"files": ["pom.xml"], "pattern": "spring-boot"}` | any of the files matches the regular expression |
| `"jsonKey": {"file": "package.json", "in": ["dependencies"], "key": "react"}` | the key is in one of those objects |
| `"os": "windows"` | Fide runs on `windows`, `macos` or `linux` |
| `"plugin": "browser"` | that plugin is installed |
| `"not": {…}` | the condition inside does not hold |

## Panels

```json
"panels": [
  {"id": "docs", "name": "Docs", "type": "web", "url": "https://docs.flutter.dev"},
  {"id": "inspector", "name": "Inspector", "type": "web", "openFrom": "inspector is at (\\S+)"},
  {"id": "my-panel", "name": "My Panel", "type": "web", "command": "node /path/to/server.js"}
]
```

A panel of the type `web` shows a page:

- `url`: always the same one.
- `openFrom`: an address the user's program prints. The regular expression's last group is the address. The toolbar then has a button to open it.
- `command`: a program that serves the panel. Fide starts it in the project folder, opens the first local address it prints (or what `openFrom` finds), and ends it with the panel. This is how a plugin can have any user interface it likes, written in any language. Let it listen on 127.0.0.1 only.

`when` limits a panel to certain projects. Panels appear in **View > Side Panel**. They need the Built-in Browser plugin; add `"requires": ["browser"]` if yours makes no sense without it. Otherwise `url` and `openFrom` pages open in the user's own browser.

The type `android-emulator` shows Android virtual devices. If it is installed, emulators started from the device list appear there.

## Templates

There are two kinds. With `files`, Fide writes the files itself, and then runs `command` in the new folder if there is one:

```json
{"name": "Script", "description": "Shown next to the form.",
 "files": {"main.py": ["print('Hello from ${name}')"], "README.md": "# ${name}\n"}}
```

A file is text or a list of lines, and `${name}` is replaced in names and contents. Without `files`, `command` creates a folder called `${name}`. `namePattern` and `nameHint` restrict the name. `options` adds fields: text (`value` is the default, `pattern` and `hint` check it), `choices` or `flags`. Each contributes its `argument` (or a list of them), with `${value}` filled in, at `${options}`. `unless` turns an option off for a value of another one.

## Programs

```json
"tools": [{"name": "python", "aliases": ["python3"], "projectFolders": [".venv/bin", ".venv/Scripts"]},
          {"name": "dart", "inside": "flutter", "folders": ["cache/dart-sdk/bin"]}],
"paths": ["~/.cargo/bin", "~/.nvm/versions/node/*/bin"],
"environment": {"PYTHONUNBUFFERED": "1"},
"settings": [{"key": "androidSdk", "name": "Android SDK", "environment": "ANDROID_HOME",
              "folders": ["~/Android/Sdk", "/opt/android-sdk"], "has": ["platform-tools", "platforms"]}]
```

List every program your commands start in `tools`, unless a required plugin already does; a name is enough. They appear in **Preferences > Programs**, where the user can choose another copy. The folder of a chosen program comes first on the PATH. `folders` and `paths` are searched after the PATH; `/*/` stands for the newest version. `projectFolders` are inside the project. `inside` looks next to another tool. A tool's `hint` tells the user how to get it if it is missing.

`settings` adds a field whose value becomes an environment variable. With `folders`, it is a folder: the first of them that contains something from `has` is used until the user chooses another one. `unlessFound` leaves the variable alone if that program is on the PATH. Tools can be inside it: `"folders": ["${androidSdk}/platform-tools"]`.
