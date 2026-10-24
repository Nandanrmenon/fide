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
      // True once the server has answered `initialize`. Requests before then fail.
      ready = false;
      // Documents opened before the server was ready; sent as soon as it is.
      pendingDocs = /* @__PURE__ */ new Map();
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
              completion: {
                contextSupport: true,
                completionItem: {
                  snippetSupport: false,
                  documentationFormat: ["markdown", "plaintext"],
                  resolveSupport: {
                    properties: ["additionalTextEdits", "documentation", "detail"]
                  }
                }
              },
              hover: { contentFormat: ["markdown", "plaintext"] },
              signatureHelp: {
                signatureInformation: {
                  documentationFormat: ["markdown", "plaintext"],
                  parameterInformation: { labelOffsetSupport: true },
                  activeParameterSupport: true
                }
              },
              definition: { linkSupport: true }
            }
          }
        });
        this.notify("initialized", {});
        this.ready = true;
        for (const [uri, text] of this.pendingDocs) this.didOpen(uri, text);
        this.pendingDocs.clear();
      }
      // ---- Document sync ----
      didOpen(uri, text) {
        if (!this.ready) {
          this.pendingDocs.set(uri, text);
          return;
        }
        this.versions.set(uri, 1);
        this.notify("textDocument/didOpen", {
          textDocument: { uri, languageId: "dart", version: 1, text }
        });
      }
      // Sends the full text each time. Simple and accepted by the Dart server.
      didChange(uri, text) {
        if (!this.ready) {
          if (this.pendingDocs.has(uri)) this.pendingDocs.set(uri, text);
          return;
        }
        const version = (this.versions.get(uri) ?? 1) + 1;
        this.versions.set(uri, version);
        this.notify("textDocument/didChange", {
          textDocument: { uri, version },
          contentChanges: [{ text }]
        });
      }
      didClose(uri) {
        if (!this.ready) {
          this.pendingDocs.delete(uri);
          return;
        }
        this.versions.delete(uri);
        this.notify("textDocument/didClose", { textDocument: { uri } });
      }
      async stop() {
        this.ready = false;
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
          try {
            this.handlers.get(msg.method)?.(msg.params);
          } catch (e) {
            console.error(`LSP handler for ${msg.method} failed:`, e);
          }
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
function loadConfiguredFlutter() {
  try {
    const [, bytes] = GLib2.file_get_contents(SDK_FILE);
    const path = new TextDecoder().decode(bytes).trim();
    return path && GLib2.file_test(path, GLib2.FileTest.IS_EXECUTABLE) ? path : null;
  } catch {
    return null;
  }
}
function saveConfiguredFlutter(path) {
  try {
    GLib2.mkdir_with_parents(GLib2.path_get_dirname(SDK_FILE), 493);
    GLib2.file_set_contents(SDK_FILE, path);
  } catch (e) {
    console.error("Could not save Flutter SDK preference:", e);
  }
}
function flutterFromSdk(sdk) {
  const executable = GLib2.build_filenamev([sdk, "bin", "flutter"]);
  return GLib2.file_test(executable, GLib2.FileTest.IS_EXECUTABLE) ? executable : null;
}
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
function findFlutter() {
  return GLib2.find_program_in_path("flutter");
}
var SDK_FILE;
var init_sdk = __esm({
  "src/flutter/sdk.ts"() {
    SDK_FILE = GLib2.build_filenamev([GLib2.get_user_config_dir(), "fide", "flutter-sdk"]);
  }
});

// src/editor/diagnostics.ts
import Gdk from "gi://Gdk?version=4.0";
import Gtk from "gi://Gtk?version=4.0";
import Pango from "gi://Pango";
function ensureTag(buffer, name, color) {
  const existing = buffer.get_tag_table().lookup(name);
  if (existing) return existing;
  const rgba = new Gdk.RGBA();
  rgba.parse(color);
  const tag = new Gtk.TextTag({
    name,
    underline: Pango.Underline.ERROR,
    underline_rgba: rgba
  });
  buffer.get_tag_table().add(tag);
  return tag;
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

// src/editor/intellisense.ts
import Gdk2 from "gi://Gdk?version=4.0";
import Gtk2 from "gi://Gtk?version=4.0";
import GLib3 from "gi://GLib";
import Pango2 from "gi://Pango";
function unwrapIter(r) {
  return Array.isArray(r) ? r[1] : r;
}
function iterAtLsp(buffer, pos) {
  if (pos.line >= buffer.get_line_count()) return buffer.get_end_iter();
  const start = unwrapIter(buffer.get_iter_at_line(pos.line));
  const lineEnd = start.copy();
  if (!lineEnd.ends_line()) lineEnd.forward_to_line_end();
  const text = buffer.get_text(start, lineEnd, false);
  const chars = [...text.slice(0, pos.character)].length;
  const it = start.copy();
  it.forward_chars(Math.min(chars, [...text].length));
  return it;
}
function inlineMarkdown(t) {
  return esc(t).replace(/^#{1,6}\s+(.*)$/gm, "<b>$1</b>").replace(/\[([^\]]+)\]\([^)]*\)/g, "$1").replace(/`([^`]+)`/g, "<tt>$1</tt>").replace(/\*\*([^*]+)\*\*/g, "<b>$1</b>");
}
function markdownToPango(md) {
  const parts = md.split(/```[A-Za-z]*\n?/);
  const out = [];
  parts.forEach((part, i) => {
    if (i % 2 === 1) {
      const code = part.trimEnd();
      if (code) out.push(`<tt>${esc(code)}</tt>`);
    } else {
      const text = part.trim();
      if (text) out.push(inlineMarkdown(text));
    }
  });
  return out.join("\n\n");
}
function hoverText(c) {
  if (!c) return "";
  if (typeof c === "string") return c;
  if (Array.isArray(c)) return c.map(hoverText).filter(Boolean).join("\n\n");
  if (typeof c.value === "string")
    return c.language ? "```" + c.language + "\n" + c.value + "\n```" : c.value;
  return "";
}
function kindBadge(kind) {
  const [ch, color] = KINDS[kind ?? 1] ?? KINDS[1];
  return `<span foreground="${color}" weight="bold" font_family="monospace">${esc(ch)}</span>`;
}
function matchScore(query, text) {
  if (!query) return 0;
  if (text.startsWith(query)) return 0;
  const q = query.toLowerCase();
  const t = text.toLowerCase();
  if (t.startsWith(q)) return 1;
  if (t[0] !== q[0]) return -1;
  let ti = 0;
  for (const ch of q) {
    ti = t.indexOf(ch, ti);
    if (ti < 0) return -1;
    ti++;
  }
  return 2;
}
function ensureCss() {
  if (cssLoaded) return;
  cssLoaded = true;
  const css = `
        popover.fide-popup > contents { padding: 0; }
        popover.fide-popup list,
        popover.fide-popup scrolledwindow { background: transparent; }
        popover.fide-popup row { border-radius: 6px; margin: 2px 4px; }
    `;
  const provider = new Gtk2.CssProvider();
  if (provider.load_from_string) provider.load_from_string(css);
  else provider.load_from_data(css, -1);
  const display = Gdk2.Display.get_default();
  if (display)
    Gtk2.StyleContext.add_provider_for_display(display, provider, Gtk2.STYLE_PROVIDER_PRIORITY_APPLICATION);
}
var WORD, WORD_END, esc, KINDS, cssLoaded, Intellisense;
var init_intellisense = __esm({
  "src/editor/intellisense.ts"() {
    WORD = /[A-Za-z0-9_$]/;
    WORD_END = /[A-Za-z0-9_$]*$/;
    esc = (t) => GLib3.markup_escape_text(t, -1);
    KINDS = {
      1: ["t", "#9a9996"],
      2: ["m", "#62a0ea"],
      3: ["\u0192", "#62a0ea"],
      4: ["c", "#62a0ea"],
      5: ["f", "#57e389"],
      6: ["v", "#57e389"],
      7: ["C", "#f8e45c"],
      8: ["I", "#f8e45c"],
      9: ["M", "#9a9996"],
      10: ["p", "#57e389"],
      11: ["u", "#9a9996"],
      12: ["\xB7", "#9a9996"],
      13: ["E", "#ffa348"],
      14: ["k", "#c061cb"],
      15: ["s", "#9a9996"],
      16: ["#", "#ff7b63"],
      17: ["f", "#9a9996"],
      18: ["r", "#9a9996"],
      19: ["d", "#9a9996"],
      20: ["e", "#ffa348"],
      21: ["K", "#57e389"],
      22: ["S", "#f8e45c"],
      23: ["!", "#9a9996"],
      24: ["o", "#9a9996"],
      25: ["T", "#f8e45c"]
    };
    cssLoaded = false;
    Intellisense = class {
      constructor(view, uri, host) {
        this.view = view;
        this.uri = uri;
        this.host = host;
        ensureCss();
        this.buffer = view.get_buffer();
        this.buildCompletionUi();
        this.buildSignatureUi();
        this.buildHoverUi();
        this.buffer.connect("changed", () => {
          if (!this.suppress) this.scheduleUpdate();
        });
        this.buffer.connect("notify::cursor-position", () => this.onCursorMoved());
        const keys = new Gtk2.EventControllerKey();
        keys.set_propagation_phase(Gtk2.PropagationPhase.CAPTURE);
        keys.connect("key-pressed", (_c, keyval, _code, state) => this.onKey(keyval, state));
        view.add_controller(keys);
        const motion = new Gtk2.EventControllerMotion();
        motion.connect("motion", (_c, x, y) => this.onMotion(x, y));
        motion.connect("leave", () => this.hideHover());
        view.add_controller(motion);
        const click = new Gtk2.GestureClick({ button: 1 });
        click.set_propagation_phase(Gtk2.PropagationPhase.CAPTURE);
        click.connect("pressed", (g2, _n, x, y) => {
          this.hideAll();
          const state = g2.get_current_event_state();
          if (state & Gdk2.ModifierType.CONTROL_MASK) {
            const iter = this.iterAtPoint(x, y);
            if (iter) void this.goToDefinition(iter);
          }
        });
        view.add_controller(click);
        const focus = new Gtk2.EventControllerFocus();
        focus.connect("leave", () => this.hideAll());
        view.add_controller(focus);
      }
      view;
      uri;
      host;
      buffer;
      disposed = false;
      suppress = false;
      // true while we edit the buffer ourselves
      // completion
      completion;
      scroller;
      list;
      rows = [];
      rowItems = /* @__PURE__ */ new Map();
      session = null;
      completionSeq = 0;
      completionShown = false;
      updateTimer = 0;
      // signature help
      signature;
      signatureLabel;
      signatureSeq = 0;
      signatureShown = false;
      // hover
      hover;
      hoverLabel;
      hoverSeq = 0;
      hoverTimer = 0;
      hoverOrigin = { x: -100, y: -100 };
      dispose() {
        this.disposed = true;
        if (this.updateTimer) GLib3.source_remove(this.updateTimer);
        if (this.hoverTimer) GLib3.source_remove(this.hoverTimer);
        this.updateTimer = 0;
        this.hoverTimer = 0;
        for (const p of [this.completion, this.signature, this.hover]) {
          p.popdown();
          p.unparent();
        }
      }
      // ---- Public actions ----
      triggerCompletion() {
        this.update(true);
      }
      async goToDefinition(at) {
        const lsp = this.host.lsp();
        if (!lsp?.ready) return;
        const iter = at ?? this.cursorIter();
        this.host.flush();
        try {
          const res = await lsp.request("textDocument/definition", {
            textDocument: { uri: this.uri },
            position: this.positionOf(iter)
          });
          const loc = Array.isArray(res) ? res[0] : res;
          if (!loc) return;
          const uri = loc.targetUri ?? loc.uri;
          const range = loc.targetSelectionRange ?? loc.range ?? loc.targetRange;
          if (uri && range && !this.disposed)
            this.host.openLocation(uri, range.start.line, range.start.character);
        } catch (e) {
          console.debug("definition failed:", e);
        }
      }
      // ---- Small utilities ----
      cursorIter() {
        return unwrapIter(this.buffer.get_iter_at_mark(this.buffer.get_insert()));
      }
      lineBefore(iter) {
        const start = iter.copy();
        start.set_line_offset(0);
        return this.buffer.get_text(start, iter, false);
      }
      positionOf(iter) {
        return { line: iter.get_line(), character: this.lineBefore(iter).length };
      }
      pointAt(popover, iter) {
        const r = this.view.get_iter_location(iter);
        const [wx, wy] = this.view.buffer_to_window_coords(Gtk2.TextWindowType.WIDGET, r.x, r.y);
        popover.set_pointing_to(new Gdk2.Rectangle({ x: wx, y: wy, width: 1, height: r.height }));
      }
      // The word under a widget-relative point, or null (whitespace, punctuation, past line end).
      iterAtPoint(x, y) {
        const [bx, by] = this.view.window_to_buffer_coords(
          Gtk2.TextWindowType.WIDGET,
          Math.round(x),
          Math.round(y)
        );
        const iter = unwrapIter(this.view.get_iter_at_location(bx, by));
        if (iter.ends_line()) return null;
        const r = this.view.get_iter_location(iter);
        if (bx < r.x || bx > r.x + r.width || by < r.y || by > r.y + r.height) return null;
        if (!WORD.test(String.fromCodePoint(iter.get_char()))) return null;
        return iter;
      }
      hideAll() {
        this.hideCompletion();
        this.closeSignaturePopup();
        this.signatureSeq++;
        this.hideHover();
      }
      // ---- Update loop (typing) ----
      scheduleUpdate() {
        if (this.updateTimer) GLib3.source_remove(this.updateTimer);
        this.updateTimer = GLib3.timeout_add(GLib3.PRIORITY_DEFAULT, 90, () => {
          this.updateTimer = 0;
          this.update(false);
          return GLib3.SOURCE_REMOVE;
        });
      }
      update(manual) {
        if (this.disposed) return;
        const lsp = this.host.lsp();
        if (!lsp?.ready) return;
        if (!manual && !this.view.has_focus) return;
        const cur = this.cursorIter();
        const before = this.lineBefore(cur);
        const prefix = WORD_END.exec(before)[0];
        const startChar = before.length - prefix.length;
        const afterDot = before.slice(0, startChar).endsWith(".");
        const last = before.slice(-1);
        if (last === "(" || last === "," || this.signatureShown)
          void this.requestSignature(cur, before, last);
        if (!manual && (/^[0-9]/.test(prefix) || prefix === "" && !afterDot)) {
          this.hideCompletion();
          return;
        }
        const pos = { line: cur.get_line(), character: before.length };
        const s = this.session;
        if (s && s.line === pos.line && s.startChar === startChar && !s.incomplete) {
          this.showFiltered();
          return;
        }
        const dotTrigger = afterDot && prefix === "";
        void this.requestCompletion(pos, startChar, dotTrigger ? 2 : 1, dotTrigger ? "." : void 0);
      }
      onCursorMoved() {
        if (this.suppress || !this.session || !this.completionShown) return;
        const cur = this.cursorIter();
        const before = this.lineBefore(cur);
        const start = before.length - WORD_END.exec(before)[0].length;
        if (cur.get_line() !== this.session.line || start !== this.session.startChar)
          this.hideCompletion();
      }
      // ---- Completion ----
      buildCompletionUi() {
        this.list = new Gtk2.ListBox({
          selection_mode: Gtk2.SelectionMode.SINGLE,
          can_focus: false,
          focusable: false
        });
        this.list.connect("row-activated", (_l, row) => {
          const item = this.rowItems.get(row);
          if (item) this.accept(item);
        });
        this.scroller = new Gtk2.ScrolledWindow({
          child: this.list,
          hscrollbar_policy: Gtk2.PolicyType.NEVER,
          width_request: 460,
          min_content_width: 460,
          max_content_height: 260,
          propagate_natural_height: true,
          can_focus: false,
          focusable: false
        });
        this.completion = new Gtk2.Popover({
          child: this.scroller,
          autohide: false,
          has_arrow: false,
          can_focus: false,
          halign: Gtk2.Align.START,
          position: Gtk2.PositionType.BOTTOM
        });
        this.completion.add_css_class("fide-popup");
        this.completion.set_parent(this.view);
      }
      async requestCompletion(pos, startChar, triggerKind, triggerCharacter) {
        const lsp = this.host.lsp();
        if (!lsp?.ready) return;
        this.host.flush();
        const id = ++this.completionSeq;
        try {
          const res = await lsp.request("textDocument/completion", {
            textDocument: { uri: this.uri },
            position: pos,
            context: triggerCharacter ? { triggerKind, triggerCharacter } : { triggerKind }
          });
          if (this.disposed || id !== this.completionSeq) return;
          const items = Array.isArray(res) ? res : res?.items ?? [];
          this.session = { line: pos.line, startChar, items, incomplete: !!res?.isIncomplete };
          this.showFiltered();
        } catch (e) {
          if (!this.disposed) console.debug("completion failed:", e);
        }
      }
      showFiltered() {
        const s = this.session;
        if (!s) return;
        const cur = this.cursorIter();
        const before = this.lineBefore(cur);
        const prefix = WORD_END.exec(before)[0];
        if (cur.get_line() !== s.line || before.length - prefix.length !== s.startChar) {
          this.hideCompletion();
          return;
        }
        const ranked = [];
        for (const item of s.items) {
          const score = matchScore(prefix, item.filterText ?? item.label);
          if (score >= 0) ranked.push({ item, score });
        }
        ranked.sort((a, b) => a.score - b.score || (a.item.sortText ?? a.item.label).localeCompare(b.item.sortText ?? b.item.label));
        const shown = ranked.slice(0, 80).map((r) => r.item);
        if (shown.length === 0) {
          this.closeCompletionPopup();
          return;
        }
        this.populate(shown);
        this.hideHover();
        this.pointAt(this.completion, iterAtLsp(this.buffer, { line: s.line, character: s.startChar }));
        this.completionShown = true;
        this.completion.popup();
      }
      populate(items) {
        let child;
        while ((child = this.list.get_first_child()) !== null) this.list.remove(child);
        this.rows = [];
        this.rowItems.clear();
        for (const item of items) {
          const box = new Gtk2.Box({
            spacing: 8,
            margin_start: 6,
            margin_end: 6,
            margin_top: 3,
            margin_bottom: 3
          });
          box.append(new Gtk2.Label({ use_markup: true, label: kindBadge(item.kind), width_chars: 2 }));
          box.append(new Gtk2.Label({
            label: item.label,
            xalign: 0,
            hexpand: true,
            ellipsize: Pango2.EllipsizeMode.END,
            max_width_chars: 40
          }));
          if (item.detail) {
            const detail = new Gtk2.Label({
              label: item.detail,
              xalign: 1,
              ellipsize: Pango2.EllipsizeMode.END,
              max_width_chars: 28
            });
            detail.add_css_class("dim-label");
            box.append(detail);
          }
          const row = new Gtk2.ListBoxRow({ child: box, can_focus: false, focusable: false });
          this.rows.push(row);
          this.rowItems.set(row, item);
          this.list.append(row);
        }
        this.list.select_row(this.rows[0]);
        this.scroller.get_vadjustment().set_value(0);
      }
      completionVisible() {
        return this.completionShown && this.rows.length > 0;
      }
      closeCompletionPopup() {
        this.completionShown = false;
        this.completion.popdown();
      }
      closeSignaturePopup() {
        this.signatureShown = false;
        this.signature.popdown();
      }
      hideCompletion() {
        this.completionSeq++;
        this.closeCompletionPopup();
        this.session = null;
      }
      moveSelection(delta) {
        const n = this.rows.length;
        if (n === 0) return;
        const current = this.list.get_selected_row();
        const idx = current ? this.rows.indexOf(current) : -1;
        const next = this.rows[(idx + delta + n) % n];
        this.list.select_row(next);
        this.ensureVisible(next);
      }
      ensureVisible(row) {
        const adj = this.scroller.get_vadjustment();
        const [ok, rect] = row.compute_bounds(this.list);
        if (!ok) return;
        const top = rect.get_y();
        const bottom = top + rect.get_height();
        if (top < adj.get_value()) adj.set_value(top);
        else if (bottom > adj.get_value() + adj.get_page_size())
          adj.set_value(bottom - adj.get_page_size());
      }
      accept(item) {
        const cur = this.cursorIter();
        const cursorPos = this.positionOf(cur);
        const startChar = this.session?.startChar ?? cursorPos.character;
        let range;
        let newText;
        const te = item.textEdit;
        if (te) {
          newText = te.newText;
          range = "range" in te ? te.range : te.replace;
        } else {
          newText = item.insertText ?? item.label;
          range = { start: { line: cursorPos.line, character: startChar }, end: cursorPos };
        }
        if (item.insertTextFormat === 2)
          newText = newText.replace(/\$\{\d+:([^}]*)\}/g, "$1").replace(/\$\d+/g, "");
        if (range.end.line === cursorPos.line && range.end.character < cursorPos.character)
          range = { start: range.start, end: cursorPos };
        this.hideCompletion();
        this.suppress = true;
        this.buffer.begin_user_action();
        try {
          const s = iterAtLsp(this.buffer, range.start);
          const e = iterAtLsp(this.buffer, range.end);
          this.buffer.delete(s, e);
          this.buffer.insert(s, newText, -1);
          this.buffer.place_cursor(s);
        } finally {
          this.buffer.end_user_action();
          this.suppress = false;
        }
        if (item.additionalTextEdits?.length) {
          this.applyEdits(item.additionalTextEdits);
        } else if (item.data !== void 0) {
          this.host.lsp()?.request("completionItem/resolve", item).then((r) => {
            if (!this.disposed && r?.additionalTextEdits?.length)
              this.applyEdits(r.additionalTextEdits);
          }).catch(() => {
          });
        }
      }
      applyEdits(edits) {
        const sorted = [...edits].sort((a, b) => b.range.start.line - a.range.start.line || b.range.start.character - a.range.start.character);
        this.suppress = true;
        this.buffer.begin_user_action();
        try {
          for (const edit of sorted) {
            const s = iterAtLsp(this.buffer, edit.range.start);
            const e = iterAtLsp(this.buffer, edit.range.end);
            this.buffer.delete(s, e);
            this.buffer.insert(s, edit.newText, -1);
          }
        } finally {
          this.buffer.end_user_action();
          this.suppress = false;
        }
      }
      // ---- Keyboard ----
      onKey(keyval, state) {
        this.hideHover();
        const modified = (state & (Gdk2.ModifierType.CONTROL_MASK | Gdk2.ModifierType.ALT_MASK)) !== 0;
        if (state & Gdk2.ModifierType.CONTROL_MASK && keyval === Gdk2.KEY_space) {
          this.update(true);
          return true;
        }
        if (keyval === Gdk2.KEY_Escape) {
          const had = this.completionShown || this.signatureShown;
          this.hideCompletion();
          this.closeSignaturePopup();
          this.signatureSeq++;
          return had;
        }
        if (!this.completionVisible() || modified) return false;
        switch (keyval) {
          case Gdk2.KEY_Down:
            this.moveSelection(1);
            return true;
          case Gdk2.KEY_Up:
            this.moveSelection(-1);
            return true;
          case Gdk2.KEY_Return:
          case Gdk2.KEY_KP_Enter:
          case Gdk2.KEY_Tab: {
            const row = this.list.get_selected_row();
            const item = row ? this.rowItems.get(row) : void 0;
            if (item) {
              this.accept(item);
              return true;
            }
            return false;
          }
          default:
            return false;
        }
      }
      // ---- Signature help ----
      buildSignatureUi() {
        this.signatureLabel = new Gtk2.Label({
          use_markup: true,
          wrap: true,
          wrap_mode: Pango2.WrapMode.WORD_CHAR,
          max_width_chars: 90,
          xalign: 0,
          margin_top: 6,
          margin_bottom: 6,
          margin_start: 10,
          margin_end: 10
        });
        this.signature = new Gtk2.Popover({
          child: this.signatureLabel,
          autohide: false,
          has_arrow: false,
          can_focus: false,
          can_target: false,
          halign: Gtk2.Align.START,
          position: Gtk2.PositionType.TOP
        });
        this.signature.add_css_class("fide-popup");
        this.signature.set_parent(this.view);
      }
      async requestSignature(cur, before, last) {
        const lsp = this.host.lsp();
        if (!lsp?.ready) return;
        this.host.flush();
        const id = ++this.signatureSeq;
        const isTrigger = last === "(" || last === ",";
        try {
          const help = await lsp.request("textDocument/signatureHelp", {
            textDocument: { uri: this.uri },
            position: { line: cur.get_line(), character: before.length },
            context: {
              triggerKind: isTrigger ? 2 : 3,
              ...isTrigger ? { triggerCharacter: last } : {},
              isRetrigger: this.signatureShown
            }
          });
          if (this.disposed || id !== this.signatureSeq) return;
          if (!help?.signatures?.length) {
            this.closeSignaturePopup();
            return;
          }
          const sig = help.signatures[help.activeSignature ?? 0] ?? help.signatures[0];
          const label = sig.label;
          const activeIndex = sig.activeParameter ?? help.activeParameter ?? -1;
          const param = sig.parameters?.[activeIndex];
          let hs = -1;
          let he = -1;
          if (param) {
            if (Array.isArray(param.label)) {
              [hs, he] = param.label;
            } else if (typeof param.label === "string") {
              const i = label.indexOf(param.label);
              if (i >= 0) {
                hs = i;
                he = i + param.label.length;
              }
            }
          }
          this.signatureLabel.set_markup(hs >= 0 ? `${esc(label.slice(0, hs))}<b><u>${esc(label.slice(hs, he))}</u></b>${esc(label.slice(he))}` : esc(label));
          const col = this.openParenColumn(before);
          const anchor = iterAtLsp(this.buffer, {
            line: cur.get_line(),
            character: col >= 0 ? col : before.length
          });
          this.pointAt(this.signature, anchor);
          this.signatureShown = true;
          this.signature.popup();
        } catch (e) {
          if (!this.disposed) console.debug("signature help failed:", e);
        }
      }
      openParenColumn(before) {
        let depth = 0;
        for (let i = before.length - 1; i >= 0; i--) {
          const c = before[i];
          if (c === ")") depth++;
          else if (c === "(") {
            if (depth === 0) return i;
            depth--;
          }
        }
        return -1;
      }
      // ---- Hover ----
      buildHoverUi() {
        this.hoverLabel = new Gtk2.Label({
          use_markup: true,
          wrap: true,
          wrap_mode: Pango2.WrapMode.WORD_CHAR,
          max_width_chars: 80,
          xalign: 0,
          margin_top: 8,
          margin_bottom: 8,
          margin_start: 10,
          margin_end: 10
        });
        this.hover = new Gtk2.Popover({
          child: this.hoverLabel,
          autohide: false,
          has_arrow: false,
          can_focus: false,
          can_target: false,
          halign: Gtk2.Align.START,
          position: Gtk2.PositionType.BOTTOM
        });
        this.hover.add_css_class("fide-popup");
        this.hover.set_parent(this.view);
      }
      hideHover() {
        if (this.hoverTimer) GLib3.source_remove(this.hoverTimer);
        this.hoverTimer = 0;
        this.hoverSeq++;
        if (this.hover.get_visible()) this.hover.popdown();
      }
      onMotion(x, y) {
        if (this.hover.get_visible() && Math.abs(x - this.hoverOrigin.x) < 8 && Math.abs(y - this.hoverOrigin.y) < 8)
          return;
        this.hideHover();
        if (this.completionShown) return;
        this.hoverTimer = GLib3.timeout_add(GLib3.PRIORITY_DEFAULT, 450, () => {
          this.hoverTimer = 0;
          void this.requestHover(x, y);
          return GLib3.SOURCE_REMOVE;
        });
      }
      async requestHover(x, y) {
        const lsp = this.host.lsp();
        if (!lsp?.ready || this.disposed) return;
        const iter = this.iterAtPoint(x, y);
        if (!iter) return;
        this.host.flush();
        const id = ++this.hoverSeq;
        try {
          const res = await lsp.request("textDocument/hover", {
            textDocument: { uri: this.uri },
            position: this.positionOf(iter)
          });
          if (this.disposed || id !== this.hoverSeq) return;
          const text = hoverText(res?.contents).trim().slice(0, 2e3);
          if (!text) return;
          this.hoverLabel.set_markup(markdownToPango(text));
          this.hoverOrigin = { x, y };
          this.pointAt(this.hover, iter);
          this.hover.popup();
        } catch (e) {
          if (!this.disposed) console.debug("hover failed:", e);
        }
      }
    };
  }
});

// src/window.ts
import GObject from "gi://GObject";
import Gtk3 from "gi://Gtk?version=4.0";
import Adw from "gi://Adw?version=1";
import GtkSource from "gi://GtkSource?version=5";
import Gdk3 from "gi://Gdk?version=4.0";
import Gio2 from "gi://Gio";
import Pango3 from "gi://Pango";
import GLib4 from "gi://GLib";
function ensureCss2() {
  if (cssLoaded2) return;
  cssLoaded2 = true;
  const css = `
        button.run-start {
            background-color: @success_bg_color;
            color: @success_fg_color;
        }
        button.run-start:hover { background-color: shade(@success_bg_color, 1.08); }
        button.run-start:active { background-color: shade(@success_bg_color, 0.92); }
    `;
  const provider = new Gtk3.CssProvider();
  if (provider.load_from_string) provider.load_from_string(css);
  else provider.load_from_data(css, -1);
  const display = Gdk3.Display.get_default();
  if (display)
    Gtk3.StyleContext.add_provider_for_display(display, provider, Gtk3.STYLE_PROVIDER_PRIORITY_APPLICATION);
}
function loadHistory() {
  try {
    const [, bytes] = GLib4.file_get_contents(HISTORY_FILE);
    const paths = JSON.parse(new TextDecoder().decode(bytes));
    return Array.isArray(paths) ? paths.filter((p) => typeof p === "string") : [];
  } catch {
    return [];
  }
}
function saveHistory(paths) {
  try {
    GLib4.mkdir_with_parents(GLib4.path_get_dirname(HISTORY_FILE), 493);
    GLib4.file_set_contents(HISTORY_FILE, JSON.stringify(paths));
  } catch (e) {
    console.error("Could not save recent projects:", e);
  }
}
function extensionOf(name) {
  const i = name.lastIndexOf(".");
  return i > 0 ? name.slice(i + 1).toLowerCase() : "";
}
function collectFiles(dir, showHidden, depth = 0, out = []) {
  const children = dir.enumerate_children(
    "standard::name,standard::type",
    Gio2.FileQueryInfoFlags.NONE,
    null
  );
  const entries = [];
  let info;
  while ((info = children.next_file(null)) !== null)
    entries.push({ name: info.get_name(), type: info.get_file_type() });
  entries.sort((a, b) => {
    const aDir = a.type === Gio2.FileType.DIRECTORY;
    const bDir = b.type === Gio2.FileType.DIRECTORY;
    if (aDir !== bDir) return aDir ? -1 : 1;
    if (!aDir) {
      const kind = extensionOf(a.name).localeCompare(extensionOf(b.name));
      if (kind !== 0) return kind;
    }
    return a.name.localeCompare(b.name, void 0, { numeric: true, sensitivity: "base" });
  });
  for (const { name, type } of entries) {
    const hidden = name.startsWith(".");
    if (hidden && !showHidden) continue;
    const child = dir.get_child(name);
    if (type === Gio2.FileType.DIRECTORY) {
      if (SKIP_DIRS.has(name)) continue;
      out.push({ file: child, label: name, depth, directory: true, path: child.get_uri() });
      collectFiles(child, showHidden, depth + 1, out);
    } else if (hidden || /\.(dart|yaml|md)$/.test(name)) {
      out.push({ file: child, label: name, depth, directory: false, path: child.get_uri() });
    }
  }
  return out;
}
var SKIP_DIRS, PROJECT_TASKS, PROJECT_ACTIONS, iterOf, cssLoaded2, HISTORY_FILE, MODIFIED_ICON, isDart, IdeWindow;
var init_window = __esm({
  "src/window.ts"() {
    init_client();
    init_sdk();
    init_diagnostics();
    init_intellisense();
    SKIP_DIRS = /* @__PURE__ */ new Set(["build", ".dart_tool", ".git", "node_modules"]);
    PROJECT_TASKS = {
      "pub-get": { title: "flutter pub get", args: ["pub", "get"] },
      "pub-upgrade": { title: "flutter pub upgrade", args: ["pub", "upgrade"] },
      "pub-upgrade-major": { title: "flutter pub upgrade --major-versions", args: ["pub", "upgrade", "--major-versions"] },
      "pub-outdated": { title: "flutter pub outdated", args: ["pub", "outdated"] },
      "analyze": { title: "flutter analyze", args: ["analyze"] },
      "run-tests": { title: "flutter test", args: ["test"] },
      "clean": { title: "flutter clean", args: ["clean"] },
      "doctor": { title: "flutter doctor", args: ["doctor"] }
    };
    PROJECT_ACTIONS = [...Object.keys(PROJECT_TASKS), "pub-add", "build-debug", "build-release"];
    iterOf = (r) => Array.isArray(r) ? r[1] : r;
    cssLoaded2 = false;
    HISTORY_FILE = GLib4.build_filenamev([GLib4.get_user_config_dir(), "fide", "recent-projects.json"]);
    MODIFIED_ICON = Gio2.ThemedIcon.new("media-record-symbolic");
    isDart = (file) => /\.dart$/.test(file.get_basename() ?? "");
    IdeWindow = class extends Adw.ApplicationWindow {
      static {
        GObject.registerClass(this);
      }
      _tabView;
      _tabBar;
      _stack;
      _split;
      _profileDropdown;
      _panelRevealer;
      _panelStack;
      _panelToggles = /* @__PURE__ */ new Map();
      _problemsContent;
      _activePanel = null;
      _showHidden = true;
      _lastPanel = "debug";
      _syncingPanel = false;
      _actions = /* @__PURE__ */ new Map();
      _tabs = /* @__PURE__ */ new Map();
      // by file URI
      _pageTabs = /* @__PURE__ */ new Map();
      // by page
      _currentTab = null;
      _list;
      _title;
      _items = /* @__PURE__ */ new Map();
      _treeItems = [];
      _expandedFolders = /* @__PURE__ */ new Set();
      _saveButton;
      _runButton;
      _deviceDropdown;
      _deviceModel;
      _devices = [];
      _flutter = loadConfiguredFlutter() ?? findFlutter();
      _project = null;
      _runProcess = null;
      _runStdin = null;
      // editor find / replace
      _findSettings = new GtkSource.SearchSettings({ wrap_around: true });
      _findContext = null;
      _findTab = null;
      _findRevealer;
      _findEntry;
      _findCount;
      _replaceRow;
      _editReplaceEntry;
      // sidebar search
      _sidebarStack;
      _searchEntry;
      _searchReplaceEntry;
      _searchCase;
      _searchWord;
      _searchRegex;
      _searchStatus;
      _searchList;
      _replaceAllButton;
      _searchHits = /* @__PURE__ */ new Map();
      _hitFiles = /* @__PURE__ */ new Map();
      _hitTotal = 0;
      _searchToken = 0;
      _taskProcess = null;
      _taskSpinner;
      _liveControls;
      _reloadButton;
      _restartButton;
      _appReady = false;
      // `flutter run` is up and accepts r / R
      _stopping = false;
      _reloadTimer = 0;
      _panelScrollers = /* @__PURE__ */ new Map();
      _panelBuffers = /* @__PURE__ */ new Map();
      _dashboard;
      _ide;
      _lsp = null;
      _currentUri = null;
      constructor(app) {
        super({ application: app, default_width: 1200, default_height: 760, title: "Flutter IDE" });
        ensureCss2();
        this._tabView = new Adw.TabView({ vexpand: true, hexpand: true });
        this._tabBar = new Adw.TabBar({ view: this._tabView, autohide: false, expand_tabs: false, visible: false });
        this._tabView.connect("notify::selected-page", () => this._syncSelection());
        this._tabView.connect("notify::n-pages", () => this._syncSelection());
        this._tabView.connect("close-page", (view, page) => {
          const tab = this._pageTabs.get(page);
          if (tab) this._forgetTab(tab);
          view.close_page_finish(page, true);
          return true;
        });
        const openFolderButton = new Gtk3.Button({ label: "Open Folder", halign: Gtk3.Align.CENTER });
        openFolderButton.add_css_class("pill");
        openFolderButton.add_css_class("suggested-action");
        openFolderButton.connect("clicked", () => this._pickFolder());
        const welcome = new Adw.StatusPage({
          icon_name: "document-open-symbolic",
          title: "No File Open",
          description: "Select a file from the sidebar to start editing.",
          child: openFolderButton,
          vexpand: true,
          hexpand: true
        });
        this._stack = new Gtk3.Stack({ vexpand: true, hexpand: true });
        this._stack.add_named(welcome, "welcome");
        const editorBox = new Gtk3.Box({ orientation: Gtk3.Orientation.VERTICAL });
        editorBox.append(this._buildFindBar());
        editorBox.append(this._tabView);
        this._stack.add_named(editorBox, "editor");
        this._stack.set_visible_child_name("welcome");
        const PANELS = [
          ["debug", "Debug Console", "bug-symbolic"],
          ["problems", "Problems", "dialog-warning-symbolic"],
          ["output", "Output", "view-list-symbolic"],
          ["terminal", "Terminal", "utilities-terminal-symbolic"]
        ];
        this._panelStack = new Adw.ViewStack({ height_request: 220 });
        const footer = new Gtk3.ActionBar();
        for (const [name, title, icon] of PANELS) {
          const buffer = new Gtk3.TextBuffer();
          const panelView = new Gtk3.TextView({
            buffer,
            editable: false,
            monospace: true,
            wrap_mode: Gtk3.WrapMode.WORD_CHAR,
            top_margin: 6,
            bottom_margin: 6,
            left_margin: 10,
            right_margin: 10
          });
          this._panelStack.add_titled_with_icon(
            new Gtk3.ScrolledWindow({ child: panelView }),
            name,
            title,
            icon
          );
          this._panelBuffers.set(name, buffer);
          const endMark = buffer.create_mark(null, buffer.get_end_iter(), false);
          this._panelScrollers.set(name, () => panelView.scroll_to_mark(endMark, 0, false, 0, 0));
          const content = new Adw.ButtonContent({ icon_name: icon, label: title });
          const toggle = new Gtk3.ToggleButton({ child: content, tooltip_text: `${title} (Ctrl+J)` });
          toggle.add_css_class("flat");
          toggle.connect("toggled", () => {
            if (!this._syncingPanel) this._showPanel(toggle.get_active() ? name : null);
          });
          footer.pack_start(toggle);
          this._panelToggles.set(name, toggle);
          if (name === "problems") this._problemsContent = content;
        }
        const panelBox = new Gtk3.Box({ orientation: Gtk3.Orientation.VERTICAL });
        panelBox.append(new Gtk3.Separator());
        panelBox.append(this._panelStack);
        this._panelRevealer = new Gtk3.Revealer({
          transition_type: Gtk3.RevealerTransitionType.SLIDE_UP,
          reveal_child: false,
          child: panelBox
        });
        Adw.StyleManager.get_default().connect("notify::dark", () => {
          for (const tab of this._tabs.values()) this._applyScheme(tab.buffer);
        });
        this._list = new Gtk3.ListBox({ selection_mode: Gtk3.SelectionMode.SINGLE });
        this._list.add_css_class("navigation-sidebar");
        this._list.connect("row-activated", (_l, row) => {
          const item = this._items.get(row);
          if (!item) return;
          if (item.directory) {
            if (this._expandedFolders.has(item.path)) this._expandedFolders.delete(item.path);
            else this._expandedFolders.add(item.path);
            this._renderTree();
          } else {
            this._openFile(item.file);
          }
        });
        const sidebarScroll = new Gtk3.ScrolledWindow({
          child: this._list,
          vexpand: true,
          hscrollbar_policy: Gtk3.PolicyType.NEVER
        });
        this._title = new Adw.WindowTitle({ title: "Flutter IDE", subtitle: "" });
        const sidebarHeader = new Adw.HeaderBar({ title_widget: this._title });
        const openBtn = new Gtk3.Button({
          icon_name: "folder-open-symbolic",
          tooltip_text: "Open Folder (Ctrl+O)"
        });
        openBtn.connect("clicked", () => this._pickFolder());
        sidebarHeader.pack_start(openBtn);
        sidebarHeader.pack_end(this._createMenuButton());
        this._sidebarStack = new Adw.ViewStack();
        this._sidebarStack.add_titled_with_icon(sidebarScroll, "files", "Files", "folder-symbolic");
        this._sidebarStack.add_titled_with_icon(this._buildSearchPanel(), "search", "Search", "system-search-symbolic");
        const sidebarView = new Adw.ToolbarView({ content: this._sidebarStack });
        sidebarView.add_top_bar(sidebarHeader);
        sidebarView.add_bottom_bar(new Adw.ViewSwitcherBar({ stack: this._sidebarStack, reveal: true }));
        const sidebarToggle = new Gtk3.ToggleButton({
          icon_name: "sidebar-show-symbolic",
          tooltip_text: "Show or hide sidebar (Ctrl+B)"
        });
        this._profileDropdown = new Gtk3.DropDown({
          model: new Gtk3.StringList({ strings: ["Debug", "Profile", "Release"] }),
          tooltip_text: "Run profile"
        });
        this._deviceModel = new Gtk3.StringList({ strings: ["No devices found"] });
        this._deviceDropdown = new Gtk3.DropDown({
          model: this._deviceModel,
          tooltip_text: "Device to run on"
        });
        this._deviceDropdown.set_enable_search(true);
        this._runButton = new Gtk3.Button({
          icon_name: "media-playback-start-symbolic",
          tooltip_text: "Run Flutter application (F5)"
        });
        this._runButton.add_css_class("run-start");
        this._runButton.connect("clicked", () => this._runApp());
        const runControls = new Gtk3.Box({ orientation: Gtk3.Orientation.HORIZONTAL });
        runControls.add_css_class("linked");
        runControls.append(this._profileDropdown);
        runControls.append(this._deviceDropdown);
        runControls.append(this._runButton);
        this._reloadButton = new Gtk3.Button({
          icon_name: "view-refresh-symbolic",
          tooltip_text: "Hot reload (Ctrl+F5)",
          sensitive: false
        });
        this._reloadButton.connect("clicked", () => this._hotReload());
        this._restartButton = new Gtk3.Button({
          icon_name: "system-reboot-symbolic",
          tooltip_text: "Hot restart (Ctrl+Shift+F5)",
          sensitive: false
        });
        this._restartButton.connect("clicked", () => this._hotRestart());
        this._liveControls = new Gtk3.Box({ orientation: Gtk3.Orientation.HORIZONTAL, visible: false });
        this._liveControls.add_css_class("linked");
        this._liveControls.append(this._reloadButton);
        this._liveControls.append(this._restartButton);
        const headerCentre = new Gtk3.Box({ orientation: Gtk3.Orientation.HORIZONTAL, spacing: 8 });
        headerCentre.append(runControls);
        headerCentre.append(this._liveControls);
        const contentHeader = new Adw.HeaderBar({ title_widget: headerCentre });
        contentHeader.pack_start(sidebarToggle);
        this._saveButton = new Gtk3.Button({
          icon_name: "document-save-symbolic",
          tooltip_text: "Save file (Ctrl+S)",
          sensitive: false
        });
        this._saveButton.connect("clicked", () => this._saveFile());
        contentHeader.pack_end(this._saveButton);
        this._taskSpinner = new Gtk3.Spinner({ visible: false, tooltip_text: "A project task is running" });
        contentHeader.pack_end(this._createProjectMenuButton());
        contentHeader.pack_end(this._taskSpinner);
        const editorContent = new Gtk3.Box({ orientation: Gtk3.Orientation.VERTICAL });
        editorContent.append(this._stack);
        editorContent.append(this._panelRevealer);
        const contentView = new Adw.ToolbarView({ content: editorContent });
        contentView.add_top_bar(contentHeader);
        contentView.add_top_bar(this._tabBar);
        contentView.add_bottom_bar(footer);
        this._split = new Adw.OverlaySplitView({
          sidebar: sidebarView,
          content: contentView,
          sidebar_width_fraction: 0.22,
          min_sidebar_width: 220
        });
        this._split.bind_property(
          "show-sidebar",
          sidebarToggle,
          "active",
          GObject.BindingFlags.BIDIRECTIONAL | GObject.BindingFlags.SYNC_CREATE
        );
        this._dashboard = this._createDashboard();
        this._ide = this._split;
        this.set_content(this._dashboard);
        this._setupActions(app);
        this.connect("close-request", () => {
          void this._lsp?.stop();
          this._runProcess?.force_exit();
          this._taskProcess?.force_exit();
          return false;
        });
      }
      // ---- Actions, shortcuts and menu ----
      // Window actions with their keyboard accelerators. GTK shows the accelerator
      // next to each menu item automatically for actions that have one.
      _setupActions(app) {
        const add = (name, accel, handler) => {
          const action = new Gio2.SimpleAction({ name });
          action.connect("activate", handler);
          this.add_action(action);
          this._actions.set(name, action);
          if (accel) app.set_accels_for_action(`win.${name}`, [accel]);
        };
        add("open-folder", "<Primary>o", () => this._pickFolder());
        add("save", "<Primary>s", () => this._saveFile());
        add("save-all", "<Primary><Shift>s", () => this._saveAll());
        add("close-tab", "<Primary>w", () => {
          if (this._currentTab) this._tabView.close_page(this._currentTab.page);
        });
        add("trigger-completion", "<Primary>space", () => this._currentTab?.intellisense?.triggerCompletion());
        add("go-to-definition", "F12", () => void this._currentTab?.intellisense?.goToDefinition());
        add("find", "<Primary>f", () => this._openFind(false));
        add("replace", "<Primary>h", () => this._openFind(true));
        add("find-next", "F3", () => this._findStep(1));
        add("find-previous", "<Shift>F3", () => this._findStep(-1));
        add("find-in-files", "<Primary><Shift>f", () => this._openSearchPanel());
        for (const [name, task] of Object.entries(PROJECT_TASKS))
          add(name, "", () => this._runTask(task.title, task.args));
        add("pub-add", "", () => this._promptAddPackage());
        add("build-debug", "", () => this._promptBuild("debug"));
        add("build-release", "", () => this._promptBuild("release"));
        add("cancel-task", "", () => this._cancelTask());
        add("run", "F5", () => this._runApp());
        add("stop", "<Shift>F5", () => {
          if (this._runProcess) this._stopApp();
        });
        add("hot-reload", "<Primary>F5", () => this._hotReload());
        add("hot-restart", "<Primary><Shift>F5", () => this._hotRestart());
        add("toggle-sidebar", "<Primary>b", () => this._split.set_show_sidebar(!this._split.get_show_sidebar()));
        add("toggle-panel", "<Primary>j", () => this._showPanel(this._activePanel ? null : this._lastPanel));
        add("preferences", "<Primary>comma", () => this._showPreferences());
        const hiddenAction = Gio2.SimpleAction.new_stateful(
          "show-hidden",
          null,
          GLib4.Variant.new_boolean(this._showHidden)
        );
        hiddenAction.connect("change-state", (action, value) => {
          if (!value) return;
          this._showHidden = value.get_boolean();
          action.set_state(value);
          this._refreshTree();
        });
        this.add_action(hiddenAction);
        app.set_accels_for_action("win.show-hidden", ["<Primary><Shift>h"]);
        add("quit", "<Primary>q", () => this.close());
        const hasTab = this._currentTab !== null;
        this._actions.get("save")?.set_enabled(hasTab);
        this._actions.get("close-tab")?.set_enabled(hasTab);
        this._actions.get("trigger-completion")?.set_enabled(false);
        this._actions.get("go-to-definition")?.set_enabled(false);
        for (const name of ["stop", "hot-reload", "hot-restart", "find", "replace", "find-next", "find-previous", "cancel-task"])
          this._actions.get(name)?.set_enabled(false);
        this._setProjectActions(false);
      }
      _createMenuButton() {
        const section = (items) => {
          const m = new Gio2.Menu();
          for (const [label, action] of items) m.append(label, action);
          return m;
        };
        const menu = new Gio2.Menu();
        menu.append_section(null, section([
          ["Open Folder\u2026", "win.open-folder"],
          ["Save", "win.save"],
          ["Save All", "win.save-all"],
          ["Close Tab", "win.close-tab"]
        ]));
        menu.append_section(null, section([
          ["Find\u2026", "win.find"],
          ["Find and Replace\u2026", "win.replace"],
          ["Find Next", "win.find-next"],
          ["Find Previous", "win.find-previous"],
          ["Find in Files\u2026", "win.find-in-files"]
        ]));
        menu.append_section(null, section([
          ["Trigger Completion", "win.trigger-completion"],
          ["Go to Definition", "win.go-to-definition"]
        ]));
        menu.append_section(null, section([
          ["Run / Stop", "win.run"],
          ["Stop", "win.stop"],
          ["Hot Reload", "win.hot-reload"],
          ["Hot Restart", "win.hot-restart"]
        ]));
        menu.append_section(null, section([
          ["Toggle Sidebar", "win.toggle-sidebar"],
          ["Toggle Bottom Panel", "win.toggle-panel"],
          ["Show Hidden Files", "win.show-hidden"]
        ]));
        menu.append_section(null, section([
          ["Preferences", "win.preferences"],
          ["Quit", "win.quit"]
        ]));
        return new Gtk3.MenuButton({
          icon_name: "open-menu-symbolic",
          menu_model: menu,
          tooltip_text: "Main menu"
        });
      }
      _createDashboard() {
        const list = new Gtk3.ListBox({ selection_mode: Gtk3.SelectionMode.NONE });
        list.add_css_class("boxed-list");
        const paths = loadHistory();
        for (const path of paths) {
          const row = new Gtk3.ListBoxRow();
          const box = new Gtk3.Box({ spacing: 12, margin_top: 8, margin_bottom: 8, margin_start: 12, margin_end: 12 });
          const label = new Gtk3.Label({ label: path, xalign: 0, hexpand: true });
          const open = new Gtk3.Button({ label: "Open" });
          const remove = new Gtk3.Button({ icon_name: "user-trash-symbolic", tooltip_text: "Remove from recent projects" });
          open.connect("clicked", () => {
            const folder = Gio2.File.new_for_path(path);
            if (folder.query_exists(null)) this._loadFolder(folder);
            else console.error(`Recent project no longer exists: ${path}`);
          });
          remove.connect("clicked", () => {
            const remaining = loadHistory().filter((item) => item !== path);
            saveHistory(remaining);
            list.remove(row);
          });
          box.append(label);
          box.append(open);
          box.append(remove);
          row.set_child(box);
          list.append(row);
        }
        const empty = new Gtk3.Label({ label: paths.length ? "" : "No recently opened projects", margin_top: 28 });
        const openButton = new Gtk3.Button({ label: "Open Flutter Project", halign: Gtk3.Align.CENTER });
        openButton.add_css_class("suggested-action");
        openButton.connect("clicked", () => this._pickFolder());
        const body = new Gtk3.Box({ orientation: Gtk3.Orientation.VERTICAL, spacing: 16, margin_top: 40, margin_start: 48, margin_end: 48 });
        body.append(new Gtk3.Label({ label: "Welcome to Flutter IDE", css_classes: ["title-1"] }));
        body.append(new Gtk3.Label({ label: "Open a project to start editing and running your app." }));
        body.append(empty);
        body.append(list);
        body.append(openButton);
        const view = new Adw.ToolbarView({ content: new Gtk3.ScrolledWindow({ child: body }) });
        const header = new Adw.HeaderBar({ title_widget: new Adw.WindowTitle({ title: "Flutter IDE", subtitle: "Dashboard" }) });
        header.pack_end(this._createMenuButton());
        view.add_top_bar(header);
        return view;
      }
      // Open one of the bottom panels (or close them with null).
      _showPanel(name) {
        this._activePanel = name;
        if (name) {
          this._lastPanel = name;
          this._panelStack.set_visible_child_name(name);
        }
        this._panelRevealer.set_reveal_child(name !== null);
        this._syncingPanel = true;
        for (const [n, toggle] of this._panelToggles) toggle.set_active(n === name);
        this._syncingPanel = false;
      }
      _appendPanel(name, text) {
        const buffer = this._panelBuffers.get(name);
        if (!buffer) return;
        const end = buffer.get_end_iter();
        buffer.insert(end, text.endsWith("\n") ? text : `${text}
`, -1);
        this._panelScrollers.get(name)?.();
      }
      _showPreferences() {
        const dialog = new Adw.PreferencesDialog({ title: "Preferences" });
        const page = new Adw.PreferencesPage({ title: "General", icon_name: "preferences-system-symbolic" });
        const group = new Adw.PreferencesGroup({ title: "Flutter" });
        const row = new Adw.ActionRow({ title: "Flutter SDK", subtitle: this._flutter ?? "Not configured" });
        const choose = new Gtk3.Button({ label: "Choose\u2026", valign: Gtk3.Align.CENTER });
        choose.connect("clicked", () => {
          dialog.close();
          this._pickFlutterSdk();
        });
        row.add_suffix(choose);
        group.add(row);
        page.add(group);
        dialog.add(page);
        dialog.present(this);
      }
      // ---- Editor / tabs ----
      // Every buffer needs its own scheme; new buffers don't inherit one, which is
      // what made the editor render white in dark mode.
      _applyScheme(buffer) {
        const id = Adw.StyleManager.get_default().dark ? "Adwaita-dark" : "Adwaita";
        const scheme = GtkSource.StyleSchemeManager.get_default().get_scheme(id);
        if (scheme) buffer.set_style_scheme(scheme);
      }
      _bufferText(buffer) {
        const [s, e] = buffer.get_bounds();
        return buffer.get_text(s, e, false);
      }
      _scheduleDidChange(tab) {
        if (tab.debounce) GLib4.source_remove(tab.debounce);
        tab.debounce = GLib4.timeout_add(GLib4.PRIORITY_DEFAULT, 300, () => {
          tab.debounce = 0;
          if (isDart(tab.file)) this._lsp?.didChange(tab.file.get_uri(), this._bufferText(tab.buffer));
          return GLib4.SOURCE_REMOVE;
        });
      }
      _setModified(tab, modified) {
        tab.modified = modified;
        tab.page.set_indicator_icon(modified ? MODIFIED_ICON : null);
      }
      _createTab(file, text) {
        const buffer = new GtkSource.Buffer();
        const lang = GtkSource.LanguageManager.get_default().guess_language(file.get_basename(), null);
        buffer.set_language(lang);
        buffer.set_highlight_syntax(true);
        this._applyScheme(buffer);
        buffer.begin_irreversible_action();
        buffer.set_text(text, -1);
        buffer.end_irreversible_action();
        const view = new GtkSource.View({
          buffer,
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
        const scroll = new Gtk3.ScrolledWindow({ child: view, vexpand: true, hexpand: true });
        const page = this._tabView.append(scroll);
        page.set_title(file.get_basename() ?? "");
        page.set_tooltip(file.get_path() ?? "");
        const tab = { file, buffer, view, page, modified: false, debounce: 0, intellisense: null };
        this._tabs.set(file.get_uri(), tab);
        this._pageTabs.set(page, tab);
        if (isDart(file)) {
          const uri = file.get_uri();
          tab.intellisense = new Intellisense(view, uri, {
            lsp: () => this._lsp,
            flush: () => {
              const t = this._tabs.get(uri);
              if (t) this._flushDidChange(t);
            },
            openLocation: (u, line, ch) => this._openLocation(u, line, ch)
          });
        }
        this._syncSelection();
        buffer.connect("changed", () => {
          if (!tab.modified) this._setModified(tab, true);
          this._scheduleDidChange(tab);
        });
        return tab;
      }
      // Called from the 'close-page' handler: drop all state for a tab.
      _forgetTab(tab) {
        if (tab.debounce) GLib4.source_remove(tab.debounce);
        tab.debounce = 0;
        tab.intellisense?.dispose();
        tab.intellisense = null;
        if (isDart(tab.file)) this._lsp?.didClose(tab.file.get_uri());
        this._tabs.delete(tab.file.get_uri());
        this._pageTabs.delete(tab.page);
      }
      // Keep window state in step with the selected tab (or lack of one).
      _syncSelection() {
        const page = this._tabView.get_selected_page();
        const tab = (page ? this._pageTabs.get(page) : null) ?? null;
        this._currentTab = tab;
        this._currentUri = tab && isDart(tab.file) ? tab.file.get_uri() : null;
        this._stack.set_visible_child_name(tab ? "editor" : "welcome");
        this._tabBar.set_visible(this._tabView.get_n_pages() > 0);
        this._saveButton.set_sensitive(tab !== null);
        this._actions.get("save")?.set_enabled(tab !== null);
        this._actions.get("close-tab")?.set_enabled(tab !== null);
        this._actions.get("trigger-completion")?.set_enabled(tab?.intellisense != null);
        this._actions.get("go-to-definition")?.set_enabled(tab?.intellisense != null);
        for (const name of ["find", "replace", "find-next", "find-previous"])
          this._actions.get(name)?.set_enabled(tab !== null);
        this._attachFindContext(tab);
        this.set_title(tab ? `${tab.file.get_basename() ?? ""} \u2014 Flutter IDE` : "Flutter IDE");
        if (tab) tab.view.grab_focus();
      }
      // Push any pending edit to the language server now (before querying it).
      _flushDidChange(tab) {
        if (!tab.debounce) return;
        GLib4.source_remove(tab.debounce);
        tab.debounce = 0;
        if (isDart(tab.file)) this._lsp?.didChange(tab.file.get_uri(), this._bufferText(tab.buffer));
      }
      // Used by go-to-definition: open the file (SDK files too) and jump to the position.
      _openLocation(uri, line, character) {
        try {
          const file = Gio2.File.new_for_uri(uri);
          if (!file.query_exists(null)) return;
          this._openFile(file);
          const tab = this._tabs.get(file.get_uri());
          if (!tab) return;
          tab.buffer.place_cursor(iterAtLsp(tab.buffer, { line, character }));
          tab.view.scroll_to_mark(tab.buffer.get_insert(), 0.1, true, 0, 0.3);
          tab.view.grab_focus();
        } catch (e) {
          console.error("Could not open location:", e);
        }
      }
      _selectTab(tab) {
        this._tabView.set_selected_page(tab.page);
      }
      _pickFolder() {
        const dialog = new Gtk3.FileDialog({ title: "Open Flutter Project" });
        dialog.select_folder(this, null, (d, res) => {
          try {
            const folder = d.select_folder_finish(res);
            if (folder) this._loadFolder(folder);
          } catch (e) {
            if (!(e instanceof GLib4.Error && e.matches(Gtk3.DialogError, Gtk3.DialogError.DISMISSED)))
              console.error(e);
          }
        });
      }
      _loadFolder(folder) {
        this._project = folder;
        this._setProjectActions(true);
        this.set_content(this._ide);
        const path = folder.get_path();
        if (path) {
          const history = [path, ...loadHistory().filter((item) => item !== path)].slice(0, 12);
          saveHistory(history);
        }
        for (const tab of [...this._tabs.values()]) this._tabView.close_page(tab.page);
        this._title.set_title(folder.get_basename() ?? "Flutter IDE");
        this._expandedFolders.clear();
        this._treeItems = collectFiles(folder, this._showHidden);
        console.log(`[tree] ${this._treeItems.length} items, ${this._treeItems.filter((i) => i.label.startsWith(".")).length} hidden, showHidden=${this._showHidden}`);
        this._renderTree();
        this._syncSelection();
        void this._lsp?.stop();
        this._currentUri = null;
        const lsp = new LspClient(
          [findDart(), "language-server", "--protocol=lsp"],
          folder.get_uri()
        );
        lsp.onNotification("textDocument/publishDiagnostics", (p) => {
          const tab = this._tabs.get(p.uri);
          if (!tab) return;
          applyDiagnostics(tab.buffer, p.diagnostics);
          if (p.uri === this._currentUri) {
            const lines = p.diagnostics.map((d) => `${d.severity === 1 ? "Error" : "Warning"}: ${d.message}`);
            this._panelBuffers.get("problems")?.set_text(lines.join("\n"), -1);
            this._problemsContent.set_label(lines.length ? `Problems (${lines.length})` : "Problems");
          }
        });
        this._lsp = lsp;
        lsp.start().catch((e) => console.error("LSP failed to start:", e));
        void this._refreshDevices();
      }
      // ---- Find / replace in the editor ----
      _buildFindBar() {
        this._findEntry = new Gtk3.SearchEntry({ hexpand: true, placeholder_text: "Find" });
        this._findEntry.connect("search-changed", () => {
          this._findSettings.set_search_text(this._findEntry.get_text() || null);
          this._findStep(1, true);
        });
        this._findEntry.connect("activate", () => this._findStep(1));
        this._findEntry.connect("next-match", () => this._findStep(1));
        this._findEntry.connect("previous-match", () => this._findStep(-1));
        this._findEntry.connect("stop-search", () => this._closeFind());
        const linked = (...widgets) => {
          const box = new Gtk3.Box({ orientation: Gtk3.Orientation.HORIZONTAL });
          box.add_css_class("linked");
          for (const w of widgets) box.append(w);
          return box;
        };
        const prev = new Gtk3.Button({ icon_name: "go-up-symbolic", tooltip_text: "Previous match (Shift+F3)" });
        prev.connect("clicked", () => this._findStep(-1));
        const next = new Gtk3.Button({ icon_name: "go-down-symbolic", tooltip_text: "Next match (F3)" });
        next.connect("clicked", () => this._findStep(1));
        const toggle = (label, tip, apply) => {
          const b = new Gtk3.ToggleButton({ label, tooltip_text: tip });
          b.connect("toggled", () => {
            apply(b.get_active());
            this._findStep(1, true);
          });
          return b;
        };
        const options = linked(
          toggle("Aa", "Match case", (on) => this._findSettings.set_case_sensitive(on)),
          toggle("ab", "Whole word", (on) => this._findSettings.set_at_word_boundaries(on)),
          toggle(".*", "Regular expression", (on) => this._findSettings.set_regex_enabled(on))
        );
        this._findCount = new Gtk3.Label({ width_chars: 10, xalign: 1 });
        this._findCount.add_css_class("dim-label");
        const close = new Gtk3.Button({ icon_name: "window-close-symbolic", tooltip_text: "Close (Esc)" });
        close.add_css_class("flat");
        close.connect("clicked", () => this._closeFind());
        const row1 = new Gtk3.Box({ orientation: Gtk3.Orientation.HORIZONTAL, spacing: 6 });
        row1.append(this._findEntry);
        row1.append(this._findCount);
        row1.append(linked(prev, next));
        row1.append(options);
        row1.append(close);
        this._editReplaceEntry = new Gtk3.Entry({ hexpand: true, placeholder_text: "Replace" });
        this._editReplaceEntry.connect("activate", () => this._replaceCurrent());
        const replaceBtn = new Gtk3.Button({ label: "Replace" });
        replaceBtn.connect("clicked", () => this._replaceCurrent());
        const replaceAllBtn = new Gtk3.Button({ label: "Replace All" });
        replaceAllBtn.connect("clicked", () => this._replaceAllInEditor());
        this._replaceRow = new Gtk3.Box({ orientation: Gtk3.Orientation.HORIZONTAL, spacing: 6, visible: false });
        this._replaceRow.append(this._editReplaceEntry);
        this._replaceRow.append(replaceBtn);
        this._replaceRow.append(replaceAllBtn);
        const bar = new Gtk3.Box({
          orientation: Gtk3.Orientation.VERTICAL,
          spacing: 6,
          margin_top: 6,
          margin_bottom: 6,
          margin_start: 8,
          margin_end: 8
        });
        bar.append(row1);
        bar.append(this._replaceRow);
        const outer = new Gtk3.Box({ orientation: Gtk3.Orientation.VERTICAL });
        outer.append(bar);
        outer.append(new Gtk3.Separator());
        this._findRevealer = new Gtk3.Revealer({
          transition_type: Gtk3.RevealerTransitionType.SLIDE_DOWN,
          reveal_child: false,
          child: outer
        });
        return this._findRevealer;
      }
      // One search context per visible buffer; it draws the match highlights.
      _attachFindContext(tab) {
        if (tab === this._findTab) return;
        this._findContext?.set_highlight(false);
        this._findContext = null;
        this._findTab = tab;
        if (!tab) return;
        const ctx = new GtkSource.SearchContext({ buffer: tab.buffer, settings: this._findSettings });
        ctx.set_highlight(this._findRevealer.get_reveal_child());
        ctx.connect("notify::occurrences-count", () => this._updateFindCount());
        this._findContext = ctx;
        this._updateFindCount();
      }
      _openFind(replace) {
        const tab = this._currentTab;
        if (!tab) return;
        const [has, s, e] = tab.buffer.get_selection_bounds();
        if (has && s.get_line() === e.get_line()) {
          const text = tab.buffer.get_text(s, e, false);
          if (text.length < 200) this._findEntry.set_text(text);
        }
        this._findRevealer.set_reveal_child(true);
        this._replaceRow.set_visible(replace);
        this._findContext?.set_highlight(true);
        this._findEntry.grab_focus();
        this._findEntry.select_region(0, -1);
      }
      _closeFind() {
        this._findRevealer.set_reveal_child(false);
        this._findContext?.set_highlight(false);
        this._currentTab?.view.grab_focus();
      }
      _searchFrom(ctx, iter, dir) {
        const c = ctx;
        const fn = dir > 0 ? c.forward2 ?? c.forward : c.backward2 ?? c.backward;
        const r = fn.call(c, iter);
        return Array.isArray(r) && r[0] ? [r[1], r[2]] : null;
      }
      // Select the next/previous match. `keep` re-selects the current match while typing.
      _findStep(dir, keep = false) {
        const tab = this._currentTab;
        const ctx = this._findContext;
        if (!tab || !ctx) return;
        if (!this._findSettings.get_search_text()) {
          this._updateFindCount();
          return;
        }
        const buf = tab.buffer;
        const [has, selStart, selEnd] = buf.get_selection_bounds();
        const cursor = iterOf(buf.get_iter_at_mark(buf.get_insert()));
        let from;
        if (dir > 0) from = has ? keep ? selStart : selEnd : cursor;
        else from = has ? selStart : cursor;
        const m = this._searchFrom(ctx, from, dir);
        if (m) {
          buf.select_range(m[1], m[0]);
          tab.view.scroll_to_mark(buf.get_insert(), 0.15, true, 0.5, 0.5);
        }
        this._updateFindCount();
      }
      _updateFindCount() {
        const ctx = this._findContext;
        const tab = this._currentTab;
        if (!ctx || !tab || !this._findSettings.get_search_text()) {
          this._findCount.set_label("");
          this._findEntry.remove_css_class("error");
          return;
        }
        if (ctx.get_regex_error()) {
          this._findEntry.add_css_class("error");
          this._findCount.set_label("Invalid regex");
          return;
        }
        this._findEntry.remove_css_class("error");
        const total = ctx.get_occurrences_count();
        if (total < 0) {
          this._findCount.set_label("\u2026");
        } else if (total === 0) {
          this._findCount.set_label("No results");
          this._findEntry.add_css_class("error");
        } else {
          const [has, s, e] = tab.buffer.get_selection_bounds();
          const pos = has ? ctx.get_occurrence_position(s, e) : -1;
          this._findCount.set_label(pos > 0 ? `${pos} of ${total}` : `${total} found`);
        }
      }
      _replaceCurrent() {
        const tab = this._currentTab;
        const ctx = this._findContext;
        if (!tab || !ctx || !this._findSettings.get_search_text()) return;
        const buf = tab.buffer;
        const [has, selStart] = buf.get_selection_bounds();
        const from = has ? selStart : iterOf(buf.get_iter_at_mark(buf.get_insert()));
        const m = this._searchFrom(ctx, from, 1);
        if (!m) return;
        try {
          ctx.replace(m[0], m[1], this._editReplaceEntry.get_text(), -1);
        } catch (e) {
          console.error("Replace failed:", e);
          return;
        }
        this._findStep(1);
      }
      _replaceAllInEditor() {
        const ctx = this._findContext;
        if (!ctx || !this._findSettings.get_search_text()) return;
        try {
          const n = ctx.replace_all(this._editReplaceEntry.get_text(), -1);
          this._findCount.set_label(`${n} replaced`);
        } catch (e) {
          console.error("Replace all failed:", e);
        }
      }
      // ---- Search in files (sidebar) ----
      _buildSearchPanel() {
        this._searchEntry = new Gtk3.SearchEntry({ hexpand: true, placeholder_text: "Search in files" });
        this._searchEntry.connect("search-changed", () => this._runSearch());
        this._searchEntry.connect("activate", () => this._runSearch());
        const toggle = (label, tip) => {
          const b = new Gtk3.ToggleButton({ label, tooltip_text: tip });
          b.connect("toggled", () => this._runSearch());
          return b;
        };
        this._searchCase = toggle("Aa", "Match case");
        this._searchWord = toggle("ab", "Whole word");
        this._searchRegex = toggle(".*", "Regular expression");
        const options = new Gtk3.Box({ orientation: Gtk3.Orientation.HORIZONTAL, halign: Gtk3.Align.START });
        options.add_css_class("linked");
        options.append(this._searchCase);
        options.append(this._searchWord);
        options.append(this._searchRegex);
        this._searchReplaceEntry = new Gtk3.Entry({ hexpand: true, placeholder_text: "Replace with" });
        this._replaceAllButton = new Gtk3.Button({
          icon_name: "edit-find-replace-symbolic",
          tooltip_text: "Replace all in files",
          sensitive: false
        });
        this._replaceAllButton.connect("clicked", () => this._confirmReplaceInFiles());
        const replaceRow = new Gtk3.Box({ orientation: Gtk3.Orientation.HORIZONTAL, spacing: 6 });
        replaceRow.append(this._searchReplaceEntry);
        replaceRow.append(this._replaceAllButton);
        this._searchStatus = new Gtk3.Label({ xalign: 0, ellipsize: Pango3.EllipsizeMode.END });
        this._searchStatus.add_css_class("dim-label");
        this._searchStatus.add_css_class("caption");
        this._searchList = new Gtk3.ListBox({ selection_mode: Gtk3.SelectionMode.SINGLE });
        this._searchList.add_css_class("navigation-sidebar");
        this._searchList.connect("row-activated", (_l, row) => {
          const hit = this._searchHits.get(row);
          if (hit) this._openMatch(hit);
        });
        const results = new Gtk3.ScrolledWindow({
          child: this._searchList,
          vexpand: true,
          hscrollbar_policy: Gtk3.PolicyType.NEVER
        });
        const box = new Gtk3.Box({
          orientation: Gtk3.Orientation.VERTICAL,
          spacing: 6,
          margin_top: 8,
          margin_start: 8,
          margin_end: 8
        });
        box.append(this._searchEntry);
        box.append(options);
        box.append(replaceRow);
        box.append(this._searchStatus);
        box.append(results);
        return box;
      }
      _openSearchPanel() {
        if (!this._project) return;
        this._split.set_show_sidebar(true);
        this._sidebarStack.set_visible_child_name("search");
        const tab = this._currentTab;
        if (tab) {
          const [has, s, e] = tab.buffer.get_selection_bounds();
          if (has && s.get_line() === e.get_line()) {
            const text = tab.buffer.get_text(s, e, false);
            if (text.length < 200) this._searchEntry.set_text(text);
          }
        }
        this._searchEntry.grab_focus();
        this._searchEntry.select_region(0, -1);
      }
      _searchRegExp(forReplace) {
        const query = this._searchEntry.get_text();
        if (!query) return null;
        let src = this._searchRegex.get_active() ? query : query.replace(/[.*+?^${}()|[\]\\]/g, "\\$&");
        if (this._searchWord.get_active()) src = `\\b(?:${src})\\b`;
        try {
          return new RegExp(src, "g" + (this._searchCase.get_active() ? "" : "i") + (forReplace ? "m" : ""));
        } catch {
          return null;
        }
      }
      // Text of a file as the editor sees it: open tabs win over what is on disk.
      _readText(file) {
        const open = this._tabs.get(file.get_uri());
        if (open) return this._bufferText(open.buffer);
        try {
          const info = file.query_info("standard::size", Gio2.FileQueryInfoFlags.NONE, null);
          if (info.get_size() > 2e6) return null;
          const [, bytes] = file.load_contents(null);
          const text = new TextDecoder().decode(bytes);
          return text.includes("\0") ? null : text;
        } catch {
          return null;
        }
      }
      _clearSearchResults() {
        let child;
        while ((child = this._searchList.get_first_child()) !== null) this._searchList.remove(child);
        this._searchHits.clear();
        this._hitFiles.clear();
        this._hitTotal = 0;
        this._replaceAllButton.set_sensitive(false);
      }
      _runSearch() {
        const token = ++this._searchToken;
        this._clearSearchResults();
        this._searchEntry.remove_css_class("error");
        if (!this._project || !this._searchEntry.get_text()) {
          this._searchStatus.set_label("");
          return;
        }
        const re = this._searchRegExp(false);
        if (!re) {
          this._searchEntry.add_css_class("error");
          this._searchStatus.set_label("Invalid regular expression");
          return;
        }
        const LIMIT = 2e3;
        const files = this._treeItems.filter((i) => !i.directory).map((i) => i.file);
        let index = 0;
        let filesWithHits = 0;
        const status = (done) => {
          const where = `${filesWithHits} file${filesWithHits === 1 ? "" : "s"}`;
          const suffix = this._hitTotal >= LIMIT ? " (limit reached)" : done ? "" : "\u2026";
          this._searchStatus.set_label(
            this._hitTotal === 0 && done ? "No results" : `${this._hitTotal} result${this._hitTotal === 1 ? "" : "s"} in ${where}${suffix}`
          );
        };
        GLib4.idle_add(GLib4.PRIORITY_DEFAULT_IDLE, () => {
          if (token !== this._searchToken) return GLib4.SOURCE_REMOVE;
          const stop = Math.min(index + 15, files.length);
          for (; index < stop && this._hitTotal < LIMIT; index++) {
            const hits = this._searchFile(files[index], re);
            if (hits.length === 0) continue;
            filesWithHits++;
            this._appendHits(files[index], hits);
          }
          const done = index >= files.length || this._hitTotal >= LIMIT;
          status(done);
          if (done) {
            this._replaceAllButton.set_sensitive(this._hitTotal > 0);
            return GLib4.SOURCE_REMOVE;
          }
          return GLib4.SOURCE_CONTINUE;
        });
      }
      _searchFile(file, re) {
        const text = this._readText(file);
        if (text === null) return [];
        const hits = [];
        const lines = text.split(/\r?\n/);
        for (let i = 0; i < lines.length && hits.length < 200; i++) {
          re.lastIndex = 0;
          let m;
          while ((m = re.exec(lines[i])) !== null) {
            if (m[0].length === 0) {
              re.lastIndex++;
              continue;
            }
            hits.push({ file, line: i, col: m.index, len: m[0].length, text: lines[i] });
          }
        }
        return hits;
      }
      _appendHits(file, hits) {
        this._hitFiles.set(file.get_uri(), file);
        this._hitTotal += hits.length;
        const path = this._project?.get_relative_path(file) ?? file.get_basename() ?? "";
        const header = new Gtk3.Box({ spacing: 6, margin_top: 4, margin_bottom: 2, margin_start: 6, margin_end: 6 });
        header.append(new Gtk3.Image({ icon_name: "text-x-generic-symbolic" }));
        const name = new Gtk3.Label({
          label: path,
          tooltip_text: path,
          xalign: 0,
          hexpand: true,
          ellipsize: Pango3.EllipsizeMode.MIDDLE
        });
        name.add_css_class("heading");
        header.append(name);
        const count = new Gtk3.Label({ label: String(hits.length) });
        count.add_css_class("dim-label");
        header.append(count);
        this._searchList.append(new Gtk3.ListBoxRow({ child: header, activatable: false, selectable: false }));
        for (const hit of hits) {
          const box = new Gtk3.Box({ spacing: 8, margin_top: 2, margin_bottom: 2, margin_start: 16, margin_end: 6 });
          const num = new Gtk3.Label({ label: String(hit.line + 1), width_chars: 4, xalign: 1 });
          num.add_css_class("dim-label");
          num.add_css_class("monospace");
          box.append(num);
          box.append(new Gtk3.Label({
            use_markup: true,
            label: this._hitMarkup(hit),
            xalign: 0,
            hexpand: true,
            ellipsize: Pango3.EllipsizeMode.END
          }));
          const row = new Gtk3.ListBoxRow({ child: box });
          this._searchHits.set(row, hit);
          this._searchList.append(row);
        }
      }
      _hitMarkup(hit) {
        const esc2 = (t) => GLib4.markup_escape_text(t, -1);
        const lead = hit.text.length - hit.text.trimStart().length;
        const start = Math.max(lead, hit.col - 24);
        const before = hit.text.slice(start, hit.col);
        const match = hit.text.slice(hit.col, hit.col + hit.len);
        const after = hit.text.slice(hit.col + hit.len, hit.col + hit.len + 120);
        return `${start > lead ? "\u2026" : ""}${esc2(before)}<b>${esc2(match)}</b>${esc2(after)}`;
      }
      _openMatch(hit) {
        try {
          this._openFile(hit.file);
          const tab = this._tabs.get(hit.file.get_uri());
          if (!tab) return;
          const start = iterAtLsp(tab.buffer, { line: hit.line, character: hit.col });
          const end = iterAtLsp(tab.buffer, { line: hit.line, character: hit.col + hit.len });
          tab.buffer.select_range(end, start);
          tab.view.scroll_to_mark(tab.buffer.get_insert(), 0.1, true, 0, 0.3);
          tab.view.grab_focus();
        } catch (e) {
          console.error("Could not open match:", e);
        }
      }
      _confirmReplaceInFiles() {
        if (this._hitTotal === 0 || !this._searchRegExp(true)) return;
        const files = this._hitFiles.size;
        const dialog = new Adw.AlertDialog({
          heading: "Replace in Files?",
          body: `Replace ${this._hitTotal} match${this._hitTotal === 1 ? "" : "es"} in ${files} file${files === 1 ? "" : "s"}. Open files stay unsaved so you can undo; files that are not open are changed on disk.`
        });
        dialog.add_response("cancel", "Cancel");
        dialog.add_response("replace", "Replace All");
        dialog.set_response_appearance("replace", Adw.ResponseAppearance.DESTRUCTIVE);
        dialog.set_default_response("cancel");
        dialog.set_close_response("cancel");
        dialog.connect("response", (_d, id) => {
          if (id === "replace") this._replaceInFiles();
        });
        dialog.present(this);
      }
      _replaceInFiles() {
        const re = this._searchRegExp(true);
        if (!re) return;
        const replacement = this._searchReplaceEntry.get_text();
        const regexMode = this._searchRegex.get_active();
        const apply = (text) => text.replace(re, regexMode ? replacement : () => replacement);
        for (const file of this._hitFiles.values()) {
          const tab = this._tabs.get(file.get_uri());
          try {
            if (tab) {
              const before = this._bufferText(tab.buffer);
              const after = apply(before);
              if (after === before) continue;
              tab.buffer.begin_user_action();
              tab.buffer.set_text(after, -1);
              tab.buffer.end_user_action();
            } else {
              const [, bytes] = file.load_contents(null);
              const before = new TextDecoder().decode(bytes);
              const after = apply(before);
              if (after === before) continue;
              file.replace_contents(
                new TextEncoder().encode(after),
                null,
                false,
                Gio2.FileCreateFlags.REPLACE_DESTINATION,
                null
              );
            }
          } catch (e) {
            console.error(`Could not replace in ${file.get_path()}:`, e);
          }
        }
        this._runSearch();
      }
      // Rebuild the sidebar tree (keeps folders expanded).
      _refreshTree() {
        if (!this._project) return;
        this._treeItems = collectFiles(this._project, this._showHidden);
        this._renderTree();
      }
      _renderTree() {
        let row;
        while ((row = this._list.get_first_child()) !== null) this._list.remove(row);
        this._items.clear();
        const visible = [];
        const ancestors = [];
        for (const item of this._treeItems) {
          ancestors.length = item.depth;
          const parentVisible = ancestors.every((path) => this._expandedFolders.has(path));
          if (!parentVisible) continue;
          visible.push(item);
          ancestors[item.depth] = item.path;
        }
        for (const item of visible) {
          const icon = new Gtk3.Image({
            icon_name: item.directory ? this._expandedFolders.has(item.path) ? "folder-open-symbolic" : "folder-symbolic" : this._fileIcon(item.label)
          });
          const label = new Gtk3.Label({
            label: item.label,
            tooltip_text: item.label,
            ellipsize: Pango3.EllipsizeMode.END,
            xalign: 0,
            hexpand: true,
            margin_top: 4,
            margin_bottom: 4
          });
          const content = new Gtk3.Box({
            spacing: 7,
            margin_start: 8 + item.depth * 14,
            margin_end: 8
          });
          content.append(icon);
          content.append(label);
          const listRow = new Gtk3.ListBoxRow({ child: content, activatable: true });
          this._items.set(listRow, item);
          this._list.append(listRow);
        }
      }
      _fileIcon(name) {
        if (name.endsWith(".dart")) return "text-x-script-symbolic";
        if (name.endsWith(".yaml")) return "text-x-generic-symbolic";
        if (name.endsWith(".md")) return "text-x-markdown-symbolic";
        return "text-x-generic-symbolic";
      }
      _openFile(file) {
        const uri = file.get_uri();
        const existing = this._tabs.get(uri);
        if (existing) {
          this._selectTab(existing);
          return;
        }
        const [, bytes] = file.load_contents(null);
        const text = new TextDecoder().decode(bytes);
        const tab = this._createTab(file, text);
        this._selectTab(tab);
        if (isDart(file)) this._lsp?.didOpen(uri, text);
      }
      _saveFile() {
        if (this._currentTab) this._saveTab(this._currentTab);
      }
      _saveAll() {
        for (const tab of this._tabs.values())
          if (tab.modified) this._saveTab(tab);
      }
      _saveTab(tab) {
        try {
          const bytes = new TextEncoder().encode(this._bufferText(tab.buffer));
          tab.file.replace_contents(
            bytes,
            null,
            false,
            Gio2.FileCreateFlags.REPLACE_DESTINATION,
            null
          );
          this._setModified(tab, false);
          if (isDart(tab.file)) this._reloadAfterSave();
        } catch (e) {
          console.error("Could not save file:", e);
        }
      }
      _pickFlutterSdk() {
        const dialog = new Gtk3.FileDialog({ title: "Choose Flutter SDK folder" });
        dialog.select_folder(this, null, (d, res) => {
          try {
            const folder = d.select_folder_finish(res);
            if (!folder) return;
            const flutter = flutterFromSdk(folder.get_path() ?? "");
            if (!flutter) {
              console.error("Selected folder does not contain an executable Flutter SDK.");
              return;
            }
            this._flutter = flutter;
            saveConfiguredFlutter(flutter);
            void this._refreshDevices();
          } catch (e) {
            if (!(e instanceof GLib4.Error && e.matches(Gtk3.DialogError, Gtk3.DialogError.DISMISSED)))
              console.error("Could not choose Flutter SDK:", e);
          }
        });
      }
      async _refreshDevices() {
        if (!this._flutter) {
          this._pickFlutterSdk();
          return;
        }
        try {
          const process = Gio2.Subprocess.new(
            [this._flutter, "devices", "--machine"],
            Gio2.SubprocessFlags.STDOUT_PIPE | Gio2.SubprocessFlags.STDERR_PIPE
          );
          const [, stdout, stderr] = await new Promise((resolve, reject) => {
            process.communicate_utf8_async(null, null, (_p, result) => {
              try {
                resolve(process.communicate_utf8_finish(result));
              } catch (e) {
                reject(e);
              }
            });
          });
          if (!process.get_successful()) throw new Error(stderr || "flutter devices failed");
          const devices = JSON.parse(stdout);
          this._devices = devices.map((d) => d.id);
          this._deviceModel.splice(0, this._deviceModel.get_n_items(), devices.map((d) => d.name || d.id));
          if (devices.length === 0) this._deviceModel.append("No devices found");
        } catch (e) {
          console.error("Could not list Flutter devices:", e);
          this._devices = [];
          this._deviceModel.splice(0, this._deviceModel.get_n_items(), ["No devices found"]);
        }
      }
      // Start/stop button: green play when idle, red stop while running.
      _setRunning(running) {
        this._runButton.set_icon_name(running ? "media-playback-stop-symbolic" : "media-playback-start-symbolic");
        this._runButton.set_tooltip_text(running ? "Stop Flutter application (F5)" : "Run Flutter application (F5)");
        if (running) {
          this._runButton.remove_css_class("run-start");
          this._runButton.add_css_class("destructive-action");
        } else {
          this._runButton.remove_css_class("destructive-action");
          this._runButton.add_css_class("run-start");
        }
        this._runButton.set_sensitive(true);
        this._liveControls.set_visible(running);
        if (!running) this._appReady = false;
        this._updateLive();
        this._profileDropdown.set_sensitive(!running);
        this._deviceDropdown.set_sensitive(!running);
      }
      // ---- Project menu and tasks ----
      _createProjectMenuButton() {
        const section = (items) => {
          const m = new Gio2.Menu();
          for (const [label, action] of items) m.append(label, action);
          return m;
        };
        const menu = new Gio2.Menu();
        menu.append_section("Dependencies", section([
          ["Pub Get", "win.pub-get"],
          ["Pub Upgrade", "win.pub-upgrade"],
          ["Pub Upgrade (Major Versions)", "win.pub-upgrade-major"],
          ["Pub Outdated", "win.pub-outdated"],
          ["Add Package\u2026", "win.pub-add"]
        ]));
        menu.append_section("Build", section([
          ["Build Debug\u2026", "win.build-debug"],
          ["Build Release\u2026", "win.build-release"]
        ]));
        menu.append_section("Tools", section([
          ["Analyze", "win.analyze"],
          ["Run Tests", "win.run-tests"],
          ["Clean", "win.clean"],
          ["Flutter Doctor", "win.doctor"]
        ]));
        menu.append_section(null, section([
          ["Cancel Running Task", "win.cancel-task"]
        ]));
        return new Gtk3.MenuButton({
          child: new Adw.ButtonContent({ icon_name: "package-x-generic-symbolic", label: "Project" }),
          menu_model: menu,
          tooltip_text: "Project tasks"
        });
      }
      _setProjectActions(enabled) {
        for (const name of PROJECT_ACTIONS) this._actions.get(name)?.set_enabled(enabled);
      }
      _setTaskRunning(running) {
        this._taskSpinner.set_visible(running);
        this._taskSpinner.set_spinning(running);
        this._actions.get("cancel-task")?.set_enabled(running);
      }
      _cancelTask() {
        this._taskProcess?.force_exit();
      }
      // Run `flutter <args>` in the project and stream its output to the Output panel.
      _runTask(title, args) {
        if (!this._project) return;
        if (!this._flutter) {
          this._pickFlutterSdk();
          return;
        }
        this._showPanel("output");
        if (this._taskProcess) {
          this._appendPanel("output", "Another task is still running. Cancel it from the Project menu first.");
          return;
        }
        const launcher = new Gio2.SubprocessLauncher({
          flags: Gio2.SubprocessFlags.STDOUT_PIPE | Gio2.SubprocessFlags.STDERR_MERGE
        });
        launcher.set_cwd(this._project.get_path() ?? "");
        let proc;
        try {
          proc = launcher.spawnv([this._flutter, ...args]);
        } catch (e) {
          this._appendPanel("output", `Could not start ${title}: ${e}`);
          return;
        }
        this._taskProcess = proc;
        this._setTaskRunning(true);
        this._appendPanel("output", `
$ ${title}`);
        this._pipeLines(proc.get_stdout_pipe(), "output");
        proc.wait_async(null, (_p, res) => {
          let message = `${title} finished.`;
          try {
            proc.wait_finish(res);
            message = !proc.get_if_exited() ? `${title} was cancelled.` : proc.get_exit_status() === 0 ? `\u2713 ${title} finished.` : `\u2717 ${title} failed (exit code ${proc.get_exit_status()}).`;
          } catch (e) {
            console.error("Waiting for task failed:", e);
          }
          GLib4.timeout_add(GLib4.PRIORITY_DEFAULT, 150, () => {
            this._appendPanel("output", message);
            return GLib4.SOURCE_REMOVE;
          });
          if (this._taskProcess === proc) {
            this._taskProcess = null;
            this._setTaskRunning(false);
          }
        });
      }
      // Ask which platform to build for, then run `flutter build <platform> --<mode>`.
      _promptBuild(mode) {
        const root = this._project;
        if (!root) return;
        const has = (dir) => root.get_child(dir).query_exists(null);
        const onMac = GLib4.file_test("/System/Library/CoreServices", GLib4.FileTest.IS_DIR);
        const options = [];
        if (has("android")) {
          options.push({ label: "Android APK", target: "apk" });
          options.push({ label: "Android App Bundle", target: "appbundle" });
        }
        if (has("linux")) options.push({ label: "Linux", target: "linux" });
        if (has("web") && mode === "release") options.push({ label: "Web", target: "web" });
        if (has("ios") && onMac) options.push({ label: "iOS", target: "ios" });
        if (has("macos") && onMac) options.push({ label: "macOS", target: "macos" });
        if (options.length === 0) {
          this._showPanel("output");
          this._appendPanel("output", `
No platform that can be built in ${mode} mode was found in this project.`);
          return;
        }
        const dropdown = new Gtk3.DropDown({ model: new Gtk3.StringList({ strings: options.map((o) => o.label) }) });
        const title = mode === "debug" ? "Build Debug" : "Build Release";
        const dialog = new Adw.AlertDialog({ heading: title, body: "Choose the platform to build for." });
        dialog.set_extra_child(dropdown);
        dialog.add_response("cancel", "Cancel");
        dialog.add_response("build", "Build");
        dialog.set_response_appearance("build", Adw.ResponseAppearance.SUGGESTED);
        dialog.set_default_response("build");
        dialog.set_close_response("cancel");
        dialog.connect("response", (_d, id) => {
          if (id !== "build") return;
          const choice = options[dropdown.get_selected()];
          if (choice) this._runTask(`flutter build ${choice.target} --${mode}`, ["build", choice.target, `--${mode}`]);
        });
        dialog.present(this);
      }
      _promptAddPackage() {
        const entry = new Gtk3.Entry({
          placeholder_text: "e.g. http   or   provider:^6.0.0",
          activates_default: true
        });
        const dialog = new Adw.AlertDialog({
          heading: "Add Package",
          body: "Package name(s) to add with `flutter pub add`. Separate several with spaces."
        });
        dialog.set_extra_child(entry);
        dialog.add_response("cancel", "Cancel");
        dialog.add_response("add", "Add");
        dialog.set_response_appearance("add", Adw.ResponseAppearance.SUGGESTED);
        dialog.set_default_response("add");
        dialog.set_close_response("cancel");
        dialog.connect("response", (_d, id) => {
          if (id !== "add") return;
          const names = entry.get_text().trim().split(/\s+/).filter(Boolean);
          if (names.length) this._runTask(`flutter pub add ${names.join(" ")}`, ["pub", "add", ...names]);
        });
        dialog.present(this);
        entry.grab_focus();
      }
      // Read a process pipe line by line and append each line to a panel as it arrives.
      _pipeLines(stream, panel, onLine) {
        const input = new Gio2.DataInputStream({ base_stream: stream, close_base_stream: true });
        const next = () => {
          input.read_line_async(GLib4.PRIORITY_DEFAULT, null, (_s, res) => {
            try {
              const [line] = input.read_line_finish_utf8(res);
              if (line === null) return;
              const text = String(line).split("\r").filter(Boolean).pop() ?? "";
              this._appendPanel(panel, text);
              onLine?.(text);
              next();
            } catch (e) {
              console.error(`Reading ${panel} output failed:`, e);
            }
          });
        };
        next();
      }
      _runApp() {
        if (!this._project) return;
        if (!this._flutter) {
          this._pickFlutterSdk();
          return;
        }
        if (this._runProcess) {
          this._stopApp();
          return;
        }
        const device = this._devices[this._deviceDropdown.get_selected()];
        if (!device) {
          console.error("Select a connected device before running.");
          return;
        }
        const mode = ["debug", "profile", "release"][this._profileDropdown.get_selected()] ?? "debug";
        const launcher = new Gio2.SubprocessLauncher({
          flags: Gio2.SubprocessFlags.STDIN_PIPE | Gio2.SubprocessFlags.STDOUT_PIPE | Gio2.SubprocessFlags.STDERR_PIPE
        });
        launcher.set_cwd(this._project.get_path() ?? "");
        let proc;
        try {
          proc = launcher.spawnv([this._flutter, "run", `--${mode}`, "-d", device]);
        } catch (e) {
          this._showPanel("debug");
          this._appendPanel("debug", `Could not start Flutter: ${e}`);
          return;
        }
        this._runProcess = proc;
        this._runStdin = proc.get_stdin_pipe();
        this._setRunning(true);
        this._showPanel("debug");
        this._appendPanel("debug", `Starting Flutter (${mode}) on ${device}...`);
        this._appendPanel("terminal", `$ flutter run --${mode} -d ${device}`);
        this._pipeLines(proc.get_stdout_pipe(), "debug", (line) => {
          if (!this._appReady && line.includes("Flutter run key commands")) {
            this._appReady = true;
            this._updateLive();
          }
        });
        this._pipeLines(proc.get_stderr_pipe(), "output");
        proc.wait_async(null, (_p, res) => {
          let message = "Process finished.";
          try {
            proc.wait_finish(res);
            message = proc.get_if_exited() ? `Process exited with code ${proc.get_exit_status()}.` : "Process terminated.";
          } catch (e) {
            console.error("Waiting for Flutter failed:", e);
          }
          this._appendPanel("debug", message);
          if (this._runProcess === proc) {
            this._runProcess = null;
            this._runStdin = null;
            this._stopping = false;
            this._setRunning(false);
          }
        });
      }
      // Hot reload / restart / stop are single-key commands on flutter run's stdin.
      _sendKey(key) {
        if (!this._runProcess || !this._runStdin) return false;
        try {
          this._runStdin.write_all(new TextEncoder().encode(key), null);
          return true;
        } catch (e) {
          console.error(`Could not send "${key}" to Flutter:`, e);
          return false;
        }
      }
      _hotReload() {
        if (this._appReady && !this._stopping) this._sendKey("r");
      }
      _hotRestart() {
        if (this._appReady && !this._stopping) this._sendKey("R");
      }
      // Saving a Dart file hot-reloads the running app (coalesced for Save All).
      _reloadAfterSave() {
        if (!this._appReady || this._stopping) return;
        if (this._reloadTimer) GLib4.source_remove(this._reloadTimer);
        this._reloadTimer = GLib4.timeout_add(GLib4.PRIORITY_DEFAULT, 150, () => {
          this._reloadTimer = 0;
          this._hotReload();
          return GLib4.SOURCE_REMOVE;
        });
      }
      _updateLive() {
        const live = this._runProcess !== null && this._appReady && !this._stopping;
        this._reloadButton.set_sensitive(live);
        this._restartButton.set_sensitive(live);
        this._actions.get("hot-reload")?.set_enabled(live);
        this._actions.get("hot-restart")?.set_enabled(live);
        this._actions.get("stop")?.set_enabled(this._runProcess !== null && !this._stopping);
      }
      // Ask `flutter run` to quit ('q') so it also closes the app it launched;
      // force-kill only if it hasn't exited after a few seconds.
      _stopApp() {
        const proc = this._runProcess;
        if (!proc || this._stopping) return;
        this._stopping = true;
        this._updateLive();
        this._runButton.set_sensitive(false);
        this._runButton.set_tooltip_text("Stopping\u2026");
        this._appendPanel("debug", "Stopping\u2026");
        if (!this._sendKey("q")) {
          proc.force_exit();
          return;
        }
        GLib4.timeout_add(GLib4.PRIORITY_DEFAULT, 4e3, () => {
          if (this._runProcess === proc) proc.force_exit();
          return GLib4.SOURCE_REMOVE;
        });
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
      application_id: "io.github.nahnah.Fide",
      flags: Gio3.ApplicationFlags.DEFAULT_FLAGS
    });
    app.connect("activate", () => new IdeWindow(app).present());
    app.run([System.programInvocationName, ...System.programArgs]);
  }
});
export default require_main();
