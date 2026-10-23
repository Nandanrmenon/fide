var __getOwnPropNames = Object.getOwnPropertyNames;
var __esm = (fn, res, err) => function __init() {
  if (err) throw err[0];
  try {
    return fn && (res = (0, fn[__getOwnPropNames(fn)[0]])(fn = 0)), res;
  } catch (e) {
    throw err = [e], e;
  }
};
var __commonJS = (cb, mod) => function __require() {
  try {
    return mod || (0, cb[__getOwnPropNames(cb)[0]])((mod = { exports: {} }).exports, mod), mod.exports;
  } catch (e) {
    throw mod = 0, e;
  }
};

// src/lsp/client.ts
import Gio from "gi://Gio";
import GLib from "gi://GLib";
var g, LspClient;
var init_client = __esm({
  "src/lsp/client.ts"() {
    g = Gio;
    g._promisify(Gio.DataInputStream.prototype, "read_line_async", "read_line_finish");
    g._promisify(Gio.InputStream.prototype, "read_bytes_async", "read_bytes_finish");
    g._promisify(Gio.OutputStream.prototype, "write_all_async", "write_all_finish");
    LspClient = class {
      constructor(argv, rootUri) {
        this.argv = argv;
        this.rootUri = rootUri;
      }
      argv;
      rootUri;
      proc = null;
      stdin;
      stdout;
      nextId = 1;
      pending = /* @__PURE__ */ new Map();
      handlers = /* @__PURE__ */ new Map();
      writeQueue = Promise.resolve();
      versions = /* @__PURE__ */ new Map();
      onNotification(method, handler) {
        this.handlers.set(method, handler);
      }
      async start() {
        this.proc = Gio.Subprocess.new(
          this.argv,
          Gio.SubprocessFlags.STDIN_PIPE | Gio.SubprocessFlags.STDOUT_PIPE | Gio.SubprocessFlags.STDERR_SILENCE
        );
        this.stdin = this.proc.get_stdin_pipe();
        this.stdout = new Gio.DataInputStream({
          base_stream: this.proc.get_stdout_pipe(),
          close_base_stream: true
        });
        void this.readLoop();
        await this.request("initialize", {
          processId: null,
          rootUri: this.rootUri,
          workspaceFolders: [{ uri: this.rootUri, name: "project" }],
          capabilities: {
            textDocument: {
              synchronization: { didSave: true },
              publishDiagnostics: {},
              completion: { completionItem: { snippetSupport: false } },
              hover: { contentFormat: ["markdown", "plaintext"] }
            }
          }
        });
        this.notify("initialized", {});
      }
      // ---- Document sync ----
      didOpen(uri, text) {
        this.versions.set(uri, 1);
        this.notify("textDocument/didOpen", {
          textDocument: { uri, languageId: "dart", version: 1, text }
        });
      }
      // Sends the full text each time. Simple and accepted by the Dart server.
      didChange(uri, text) {
        const version = (this.versions.get(uri) ?? 1) + 1;
        this.versions.set(uri, version);
        this.notify("textDocument/didChange", {
          textDocument: { uri, version },
          contentChanges: [{ text }]
        });
      }
      didClose(uri) {
        this.versions.delete(uri);
        this.notify("textDocument/didClose", { textDocument: { uri } });
      }
      async stop() {
        try {
          await this.request("shutdown", void 0);
        } catch {
        }
        this.notify("exit", void 0);
        this.proc?.force_exit();
        this.proc = null;
      }
      // ---- JSON-RPC plumbing ----
      request(method, params) {
        const id = this.nextId++;
        return new Promise((resolve, reject) => {
          this.pending.set(id, { resolve, reject });
          this.send({ jsonrpc: "2.0", id, method, params });
        });
      }
      notify(method, params) {
        this.send({ jsonrpc: "2.0", method, params });
      }
      send(obj) {
        const body = new TextEncoder().encode(JSON.stringify(obj));
        const header = new TextEncoder().encode(`Content-Length: ${body.length}\r
\r
`);
        const data = new Uint8Array(header.length + body.length);
        data.set(header);
        data.set(body, header.length);
        this.writeQueue = this.writeQueue.then(() => this.stdin.write_all_async(data, GLib.PRIORITY_DEFAULT, null)).then(() => {
        }).catch((e) => console.error("LSP write failed:", e));
      }
      async readLoop() {
        try {
          for (; ; ) {
            let length = -1;
            for (; ; ) {
              const [line] = await this.stdout.read_line_async(GLib.PRIORITY_DEFAULT, null);
              if (line === null) return;
              const text = new TextDecoder().decode(line).trim();
              if (text === "") break;
              const m = /^Content-Length:\s*(\d+)/i.exec(text);
              if (m) length = parseInt(m[1], 10);
            }
            if (length < 0) continue;
            const body = await this.readExact(length);
            this.dispatch(JSON.parse(new TextDecoder().decode(body)));
          }
        } catch (e) {
          console.error("LSP read loop ended:", e);
        }
      }
      async readExact(n) {
        const out = new Uint8Array(n);
        let got = 0;
        while (got < n) {
          const bytes = await this.stdout.read_bytes_async(n - got, GLib.PRIORITY_DEFAULT, null);
          const chunk = bytes.toArray();
          if (chunk.length === 0) throw new Error("LSP stream closed");
          out.set(chunk, got);
          got += chunk.length;
        }
        return out;
      }
      dispatch(msg) {
        if (msg.method !== void 0 && msg.id !== void 0) {
          const result = msg.method === "workspace/configuration" ? (msg.params?.items ?? []).map(() => null) : null;
          this.send({ jsonrpc: "2.0", id: msg.id, result });
        } else if (msg.method !== void 0) {
          this.handlers.get(msg.method)?.(msg.params);
        } else if (msg.id !== void 0) {
          const p = this.pending.get(msg.id);
          if (!p) return;
          this.pending.delete(msg.id);
          if (msg.error) p.reject(new Error(msg.error.message));
          else p.resolve(msg.result);
        }
      }
    };
  }
});

// src/flutter/sdk.ts
import GLib2 from "gi://GLib";
function findDart() {
  const flutter = GLib2.find_program_in_path("flutter");
  if (flutter) {
    let p = flutter;
    try {
      p = GLib2.canonicalize_filename(GLib2.file_read_link(p), GLib2.path_get_dirname(p));
    } catch {
    }
    const root = GLib2.path_get_dirname(GLib2.path_get_dirname(p));
    const dart = GLib2.build_filenamev([root, "bin", "cache", "dart-sdk", "bin", "dart"]);
    if (GLib2.file_test(dart, GLib2.FileTest.IS_EXECUTABLE)) return dart;
  }
  return GLib2.find_program_in_path("dart") ?? "dart";
}
var init_sdk = __esm({
  "src/flutter/sdk.ts"() {
  }
});

// src/editor/diagnostics.ts
import Gdk from "gi://Gdk?version=4.0";
import Pango from "gi://Pango";
function ensureTag(buffer, name, color) {
  const existing = buffer.get_tag_table().lookup(name);
  if (existing) return existing;
  const rgba = new Gdk.RGBA();
  rgba.parse(color);
  return buffer.create_tag(name, {
    underline: Pango.Underline.ERROR,
    underline_rgba: rgba
  });
}
function iterAt(buffer, line, ch) {
  const r = buffer.get_iter_at_line_offset(line, ch);
  return Array.isArray(r) ? r[1] : r;
}
function applyDiagnostics(buffer, diagnostics) {
  const errorTag = ensureTag(buffer, "lsp-error", "#e01b24");
  const warnTag = ensureTag(buffer, "lsp-warning", "#e5a50a");
  const [start, end] = buffer.get_bounds();
  buffer.remove_tag(errorTag, start, end);
  buffer.remove_tag(warnTag, start, end);
  const lines = buffer.get_line_count();
  for (const d of diagnostics) {
    if (d.range.start.line >= lines) continue;
    const s = iterAt(buffer, d.range.start.line, d.range.start.character);
    const e = d.range.end.line >= lines ? buffer.get_end_iter() : iterAt(buffer, d.range.end.line, d.range.end.character);
    if (s.equal(e)) e.forward_char();
    buffer.apply_tag(d.severity === 1 || d.severity === void 0 ? errorTag : warnTag, s, e);
  }
}
var init_diagnostics = __esm({
  "src/editor/diagnostics.ts"() {
  }
});

// src/window.ts
import GObject from "gi://GObject";
import Gtk from "gi://Gtk?version=4.0";
import Adw from "gi://Adw?version=1";
import GtkSource from "gi://GtkSource?version=5";
import Gio2 from "gi://Gio";
import GLib3 from "gi://GLib";
function collectFiles(dir, depth = 0, out = []) {
  const children = dir.enumerate_children(
    "standard::name,standard::type",
    Gio2.FileQueryInfoFlags.NONE,
    null
  );
  const entries = [];
  let info;
  while ((info = children.next_file(null)) !== null)
    entries.push({ name: info.get_name(), type: info.get_file_type() });
  entries.sort((a, b) => a.name.localeCompare(b.name));
  for (const { name, type } of entries) {
    if (name.startsWith(".") && name !== ".gitignore") continue;
    const child = dir.get_child(name);
    if (type === Gio2.FileType.DIRECTORY) {
      if (SKIP_DIRS.has(name)) continue;
      out.push({ file: null, label: name + "/", depth });
      collectFiles(child, depth + 1, out);
    } else if (/\.(dart|yaml|md)$/.test(name)) {
      out.push({ file: child, label: name, depth });
    }
  }
  return out;
}
var SKIP_DIRS, IdeWindow;
var init_window = __esm({
  "src/window.ts"() {
    init_client();
    init_sdk();
    init_diagnostics();
    SKIP_DIRS = /* @__PURE__ */ new Set(["build", ".dart_tool", ".git", "node_modules"]);
    IdeWindow = class extends Adw.ApplicationWindow {
      static {
        GObject.registerClass(this);
      }
      _buffer;
      _list;
      _title;
      _files = /* @__PURE__ */ new Map();
      _lsp = null;
      _currentUri = null;
      _loading = false;
      _debounce = 0;
      constructor(app) {
        super({ application: app, default_width: 1200, default_height: 760, title: "Flutter IDE" });
        this._buffer = new GtkSource.Buffer();
        const langs = GtkSource.LanguageManager.get_default();
        this._buffer.set_language(langs.get_language("dart"));
        this._buffer.set_highlight_syntax(true);
        const view = new GtkSource.View({
          buffer: this._buffer,
          show_line_numbers: true,
          highlight_current_line: true,
          auto_indent: true,
          indent_width: 2,
          insert_spaces_instead_of_tabs: true,
          tab_width: 2,
          monospace: true,
          top_margin: 6,
          left_margin: 6
        });
        const editorScroll = new Gtk.ScrolledWindow({ child: view, vexpand: true, hexpand: true });
        const style = Adw.StyleManager.get_default();
        const applyScheme = () => {
          const id = style.dark ? "Adwaita-dark" : "Adwaita";
          const scheme = GtkSource.StyleSchemeManager.get_default().get_scheme(id);
          if (scheme) this._buffer.set_style_scheme(scheme);
        };
        style.connect("notify::dark", applyScheme);
        applyScheme();
        this._buffer.connect("changed", () => {
          if (this._loading || !this._currentUri) return;
          if (this._debounce) GLib3.source_remove(this._debounce);
          this._debounce = GLib3.timeout_add(GLib3.PRIORITY_DEFAULT, 300, () => {
            this._debounce = 0;
            if (this._currentUri) this._lsp?.didChange(this._currentUri, this._bufferText());
            return GLib3.SOURCE_REMOVE;
          });
        });
        this._list = new Gtk.ListBox({ selection_mode: Gtk.SelectionMode.SINGLE });
        this._list.add_css_class("navigation-sidebar");
        this._list.connect("row-activated", (_l, row) => {
          const file = this._files.get(row);
          if (file) this._openFile(file);
        });
        const sidebarScroll = new Gtk.ScrolledWindow({ child: this._list, vexpand: true });
        const sidebarHeader = new Adw.HeaderBar({ show_title: false });
        const openBtn = new Gtk.Button({
          icon_name: "folder-open-symbolic",
          tooltip_text: "Open Folder"
        });
        openBtn.connect("clicked", () => this._pickFolder());
        sidebarHeader.pack_start(openBtn);
        const sidebarView = new Adw.ToolbarView({ content: sidebarScroll });
        sidebarView.add_top_bar(sidebarHeader);
        this._title = new Adw.WindowTitle({ title: "Flutter IDE", subtitle: "No file open" });
        const contentHeader = new Adw.HeaderBar({ title_widget: this._title });
        const contentView = new Adw.ToolbarView({ content: editorScroll });
        contentView.add_top_bar(contentHeader);
        const split = new Adw.OverlaySplitView({
          sidebar: sidebarView,
          content: contentView,
          sidebar_width_fraction: 0.22,
          min_sidebar_width: 220
        });
        this.set_content(split);
        this.connect("close-request", () => {
          void this._lsp?.stop();
          return false;
        });
      }
      _bufferText() {
        const [s, e] = this._buffer.get_bounds();
        return this._buffer.get_text(s, e, false);
      }
      _pickFolder() {
        const dialog = new Gtk.FileDialog({ title: "Open Flutter Project" });
        dialog.select_folder(this, null, (d, res) => {
          try {
            const folder = d.select_folder_finish(res);
            if (folder) this._loadFolder(folder);
          } catch (e) {
            if (!(e instanceof GLib3.Error && e.matches(Gtk.DialogError, Gtk.DialogError.DISMISSED)))
              console.error(e);
          }
        });
      }
      _loadFolder(folder) {
        let row;
        while ((row = this._list.get_first_child()) !== null)
          this._list.remove(row);
        this._files.clear();
        for (const item of collectFiles(folder)) {
          const label = new Gtk.Label({
            label: item.label,
            xalign: 0,
            margin_start: 8 + item.depth * 14,
            margin_top: 4,
            margin_bottom: 4
          });
          if (!item.file) label.add_css_class("dim-label");
          const r = new Gtk.ListBoxRow({ child: label, activatable: !!item.file });
          if (item.file) this._files.set(r, item.file);
          this._list.append(r);
        }
        this._title.set_subtitle(folder.get_basename() ?? "");
        void this._lsp?.stop();
        this._currentUri = null;
        const lsp = new LspClient(
          [findDart(), "language-server", "--protocol=lsp"],
          folder.get_uri()
        );
        lsp.onNotification("textDocument/publishDiagnostics", (p) => {
          if (p.uri === this._currentUri) applyDiagnostics(this._buffer, p.diagnostics);
        });
        this._lsp = lsp;
        lsp.start().catch((e) => console.error("LSP failed to start:", e));
      }
      _openFile(file) {
        const [, bytes] = file.load_contents(null);
        const text = new TextDecoder().decode(bytes);
        if (this._currentUri) this._lsp?.didClose(this._currentUri);
        this._loading = true;
        this._buffer.set_text(text, -1);
        this._loading = false;
        const lang = GtkSource.LanguageManager.get_default().guess_language(file.get_basename(), null);
        this._buffer.set_language(lang);
        this._title.set_subtitle(file.get_basename() ?? "");
        this._currentUri = file.get_uri();
        if (/\.dart$/.test(file.get_basename() ?? ""))
          this._lsp?.didOpen(this._currentUri, text);
        else
          this._currentUri = null;
      }
    };
  }
});

// src/main.ts
import Adw2 from "gi://Adw?version=1";
import Gio3 from "gi://Gio";
import System from "system";
var require_main = __commonJS({
  "src/main.ts"() {
    init_window();
    var app = new Adw2.Application({
      application_id: "dev.example.FlutterIde",
      flags: Gio3.ApplicationFlags.DEFAULT_FLAGS
    });
    app.connect("activate", () => new IdeWindow(app).present());
    app.run([System.programInvocationName, ...System.programArgs]);
  }
});
export default require_main();
