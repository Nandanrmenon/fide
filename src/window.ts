import GObject from 'gi://GObject';
import Gtk from 'gi://Gtk?version=4.0';
import Adw from 'gi://Adw?version=1';
import GtkSource from 'gi://GtkSource?version=5';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';

import { LspClient } from './lsp/client.js';
import { findDart } from './flutter/sdk.js';
import { applyDiagnostics } from './editor/diagnostics.js';

const SKIP_DIRS = new Set(['build', '.dart_tool', '.git', 'node_modules']);

interface TreeItem {
    file: Gio.File | null;
    label: string;
    depth: number;
}

// Recursively collect project files for the sidebar.
function collectFiles(dir: Gio.File, depth = 0, out: TreeItem[] = []): TreeItem[] {
    const children = dir.enumerate_children(
        'standard::name,standard::type', Gio.FileQueryInfoFlags.NONE, null);
    const entries: { name: string; type: Gio.FileType }[] = [];
    let info: Gio.FileInfo | null;
    while ((info = children.next_file(null)) !== null)
        entries.push({ name: info.get_name(), type: info.get_file_type() });
    entries.sort((a, b) => a.name.localeCompare(b.name));

    for (const { name, type } of entries) {
        if (name.startsWith('.') && name !== '.gitignore') continue;
        const child = dir.get_child(name);
        if (type === Gio.FileType.DIRECTORY) {
            if (SKIP_DIRS.has(name)) continue;
            out.push({ file: null, label: name + '/', depth });
            collectFiles(child, depth + 1, out);
        } else if (/\.(dart|yaml|md)$/.test(name)) {
            out.push({ file: child, label: name, depth });
        }
    }
    return out;
}

export class IdeWindow extends Adw.ApplicationWindow {
    static {
        GObject.registerClass(this);
    }

    private _buffer: GtkSource.Buffer;
    private _list: Gtk.ListBox;
    private _title: Adw.WindowTitle;
    private _files = new Map<Gtk.ListBoxRow, Gio.File>();

    private _lsp: LspClient | null = null;
    private _currentUri: string | null = null;
    private _loading = false;
    private _debounce = 0;

    constructor(app: Adw.Application) {
        super({ application: app, default_width: 1200, default_height: 760, title: 'Flutter IDE' });

        // --- Editor ---
        this._buffer = new GtkSource.Buffer();
        const langs = GtkSource.LanguageManager.get_default();
        this._buffer.set_language(langs.get_language('dart'));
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
            left_margin: 6,
        });
        const editorScroll = new Gtk.ScrolledWindow({ child: view, vexpand: true, hexpand: true });

        // Follow system dark/light.
        const style = Adw.StyleManager.get_default();
        const applyScheme = () => {
            const id = style.dark ? 'Adwaita-dark' : 'Adwaita';
            const scheme = GtkSource.StyleSchemeManager.get_default().get_scheme(id);
            if (scheme) this._buffer.set_style_scheme(scheme);
        };
        style.connect('notify::dark', applyScheme);
        applyScheme();

        // Debounced didChange to the language server.
        this._buffer.connect('changed', () => {
            if (this._loading || !this._currentUri) return;
            if (this._debounce) GLib.source_remove(this._debounce);
            this._debounce = GLib.timeout_add(GLib.PRIORITY_DEFAULT, 300, () => {
                this._debounce = 0;
                if (this._currentUri) this._lsp?.didChange(this._currentUri, this._bufferText());
                return GLib.SOURCE_REMOVE;
            });
        });

        // --- Sidebar ---
        this._list = new Gtk.ListBox({ selection_mode: Gtk.SelectionMode.SINGLE });
        this._list.add_css_class('navigation-sidebar');
        this._list.connect('row-activated', (_l, row) => {
            const file = this._files.get(row);
            if (file) this._openFile(file);
        });
        const sidebarScroll = new Gtk.ScrolledWindow({ child: this._list, vexpand: true });

        const sidebarHeader = new Adw.HeaderBar({ show_title: false });
        const openBtn = new Gtk.Button({
            icon_name: 'folder-open-symbolic',
            tooltip_text: 'Open Folder',
        });
        openBtn.connect('clicked', () => this._pickFolder());
        sidebarHeader.pack_start(openBtn);

        const sidebarView = new Adw.ToolbarView({ content: sidebarScroll });
        sidebarView.add_top_bar(sidebarHeader);

        // --- Content ---
        this._title = new Adw.WindowTitle({ title: 'Flutter IDE', subtitle: 'No file open' });
        const contentHeader = new Adw.HeaderBar({ title_widget: this._title });
        const contentView = new Adw.ToolbarView({ content: editorScroll });
        contentView.add_top_bar(contentHeader);

        // --- Layout ---
        const split = new Adw.OverlaySplitView({
            sidebar: sidebarView,
            content: contentView,
            sidebar_width_fraction: 0.22,
            min_sidebar_width: 220,
        });
        this.set_content(split);

        this.connect('close-request', () => {
            void this._lsp?.stop();
            return false;
        });
    }

    private _bufferText(): string {
        const [s, e] = this._buffer.get_bounds();
        return this._buffer.get_text(s, e, false);
    }

    private _pickFolder() {
        const dialog = new Gtk.FileDialog({ title: 'Open Flutter Project' });
        dialog.select_folder(this, null, (d, res) => {
            try {
                const folder = (d as Gtk.FileDialog).select_folder_finish(res);
                if (folder) this._loadFolder(folder);
            } catch (e) {
                // Dismissing the dialog throws; ignore that case.
                if (!(e instanceof GLib.Error && e.matches(Gtk.DialogError, Gtk.DialogError.DISMISSED)))
                    console.error(e);
            }
        });
    }

    private _loadFolder(folder: Gio.File) {
        let row: Gtk.Widget | null;
        while ((row = this._list.get_first_child()) !== null)
            this._list.remove(row);
        this._files.clear();

        for (const item of collectFiles(folder)) {
            const label = new Gtk.Label({
                label: item.label,
                xalign: 0,
                margin_start: 8 + item.depth * 14,
                margin_top: 4,
                margin_bottom: 4,
            });
            if (!item.file) label.add_css_class('dim-label');
            const r = new Gtk.ListBoxRow({ child: label, activatable: !!item.file });
            if (item.file) this._files.set(r, item.file);
            this._list.append(r);
        }
        this._title.set_subtitle(folder.get_basename() ?? '');

        // (Re)start the Dart language server for this project.
        void this._lsp?.stop();
        this._currentUri = null;
        const lsp = new LspClient(
            [findDart(), 'language-server', '--protocol=lsp'], folder.get_uri());
        lsp.onNotification('textDocument/publishDiagnostics', p => {
            if (p.uri === this._currentUri) applyDiagnostics(this._buffer, p.diagnostics);
        });
        this._lsp = lsp;
        lsp.start().catch(e => console.error('LSP failed to start:', e));
    }

    private _openFile(file: Gio.File) {
        const [, bytes] = file.load_contents(null);
        const text = new TextDecoder().decode(bytes);

        if (this._currentUri) this._lsp?.didClose(this._currentUri);

        this._loading = true;
        this._buffer.set_text(text, -1);
        this._loading = false;

        const lang = GtkSource.LanguageManager.get_default()
            .guess_language(file.get_basename(), null);
        this._buffer.set_language(lang);
        this._title.set_subtitle(file.get_basename() ?? '');

        this._currentUri = file.get_uri();
        if (/\.dart$/.test(file.get_basename() ?? ''))
            this._lsp?.didOpen(this._currentUri, text);
        else
            this._currentUri = null; // only Dart files go to the analyzer
    }
}
