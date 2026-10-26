import GObject from 'gi://GObject';
import Gtk from 'gi://Gtk?version=4.0';
import Adw from 'gi://Adw?version=1';
import GtkSource from 'gi://GtkSource?version=5';
import Gdk from 'gi://Gdk?version=4.0';
import Gio from 'gi://Gio';
import Pango from 'gi://Pango';
import GLib from 'gi://GLib';
import Vte from 'gi://Vte?version=3.91';

import { LspClient } from './lsp/client.js';
import { findDart, findFlutter, flutterFromSdk, loadConfiguredFlutter, saveConfiguredFlutter } from './flutter/sdk.js';
import { applyDiagnostics } from './editor/diagnostics.js';
import { Intellisense, iterAtLsp } from './editor/intellisense.js';
import { IndentGuideView } from './editor/indent-guides.js';

// Ignore heavy intermediate directories completely
const SKIP_DIRS = new Set(['.dart_tool', '.git', 'node_modules', 'build']);

// Simple one-shot project tasks: action name -> `flutter ...` command.
const PROJECT_TASKS: Record<string, { title: string; args: string[] }> = {
    'pub-get': { title: 'flutter pub get', args: ['pub', 'get'] },
    'pub-upgrade': { title: 'flutter pub upgrade', args: ['pub', 'upgrade'] },
    'pub-upgrade-major': { title: 'flutter pub upgrade --major-versions', args: ['pub', 'upgrade', '--major-versions'] },
    'pub-outdated': { title: 'flutter pub outdated', args: ['pub', 'outdated'] },
    'analyze': { title: 'flutter analyze', args: ['analyze'] },
    'run-tests': { title: 'flutter test', args: ['test'] },
    'clean': { title: 'flutter clean', args: ['clean'] },
    'doctor': { title: 'flutter doctor', args: ['doctor'] },
};
const PROJECT_ACTIONS = [...Object.keys(PROJECT_TASKS), 'pub-add', 'build-debug', 'build-release'];

interface TreeItem {
    file: Gio.File;
    label: string;
    depth: number;
    directory: boolean;
    path: string;
}

interface SearchHit {
    file: Gio.File;
    line: number;
    col: number;   // UTF-16 column
    len: number;
    text: string;
}

// GTK 4.20 changed some iter getters from returning an iter to [ok, iter].
const iterOf = (r: any): Gtk.TextIter => (Array.isArray(r) ? r[1] : r);

interface EditorTab {
    file: Gio.File;
    buffer: GtkSource.Buffer;
    view: GtkSource.View;
    page: Adw.TabPage;
    modified: boolean;
    debounce: number;
    intellisense: Intellisense | null;
}

let cssLoaded = false;
function ensureCss() {
    if (cssLoaded) return;
    cssLoaded = true;
    const css = `
        button.run-start {
            background-color: @success_bg_color;
            color: @success_fg_color;
        }
        button.run-start:hover { background-color: shade(@success_bg_color, 1.08); }
        button.run-start:active { background-color: shade(@success_bg_color, 0.92); }
        button.project-title-btn {
            font-weight: bold;
            padding: 4px 8px;
        }
        gtksourceview .space-drawing {
            color: alpha(currentColor, 0.15);
        }
        .git-modified {
            color: @warning_color;
            font-weight: bold;
        }
        .git-untracked {
            color: @success_color;
            font-weight: bold;
        }
    `;
    const provider = new Gtk.CssProvider();
    if ((provider as any).load_from_string) (provider as any).load_from_string(css);
    else (provider as any).load_from_data(css, -1);
    const display = Gdk.Display.get_default();
    if (display)
        Gtk.StyleContext.add_provider_for_display(display, provider, Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION);
}

const HISTORY_FILE = GLib.build_filenamev([GLib.get_user_config_dir(), 'fide', 'recent-projects.json']);
const MODIFIED_ICON = Gio.ThemedIcon.new('media-record-symbolic');
const STATE_FILE = GLib.build_filenamev([GLib.get_user_config_dir(), 'fide', 'workspace-states.json']);
const CONFIG_FILE = GLib.build_filenamev([GLib.get_user_config_dir(), 'fide', 'config.json']);

interface AppConfig {
    autoSave?: boolean;
    chromePath?: string;
}

function loadConfig(): AppConfig {
    try {
        const [, bytes] = GLib.file_get_contents(CONFIG_FILE);
        const data = JSON.parse(new TextDecoder().decode(bytes));
        return data && typeof data === 'object' ? data : {};
    } catch {
        return {};
    }
}

function saveConfig(config: AppConfig) {
    try {
        GLib.mkdir_with_parents(GLib.path_get_dirname(CONFIG_FILE), 0o755);
        GLib.file_set_contents(CONFIG_FILE, JSON.stringify(config));
    } catch (e) {
        console.error('Could not save configuration:', e);
    }
}

interface WorkspaceState {
    openFiles: string[]; // file URIs
    activeUri?: string;
    expandedFolders: string[]; // relative paths or folder names
    cursors: Record<string, { line: number; character: number }>;
    lastIndexed?: string;
}

function loadAllStates(): Record<string, WorkspaceState> {
    try {
        const [, bytes] = GLib.file_get_contents(STATE_FILE);
        const data = JSON.parse(new TextDecoder().decode(bytes));
        return data && typeof data === 'object' ? data : {};
    } catch {
        return {};
    }
}

function saveWorkspaceState(projectPath: string, state: WorkspaceState) {
    try {
        const all = loadAllStates();
        all[projectPath] = state;
        GLib.mkdir_with_parents(GLib.path_get_dirname(STATE_FILE), 0o755);
        GLib.file_set_contents(STATE_FILE, JSON.stringify(all));
    } catch (e) {
        console.error('Could not save workspace state:', e);
    }
}

const isDart = (file: Gio.File) => /\.dart$/.test(file.get_basename() ?? '');

function loadHistory(): string[] {
    try {
        const [, bytes] = GLib.file_get_contents(HISTORY_FILE);
        const paths = JSON.parse(new TextDecoder().decode(bytes));
        return Array.isArray(paths) ? paths.filter((p): p is string => typeof p === 'string') : [];
    } catch {
        return [];
    }
}

function saveHistory(paths: string[]) {
    try {
        GLib.mkdir_with_parents(GLib.path_get_dirname(HISTORY_FILE), 0o755);
        GLib.file_set_contents(HISTORY_FILE, JSON.stringify(paths));
    } catch (e) {
        console.error('Could not save recent projects:', e);
    }
}

function extensionOf(name: string): string {
    const i = name.lastIndexOf('.');
    return i > 0 ? name.slice(i + 1).toLowerCase() : '';
}

// LAZY-LOADING TREE BUILDER: Safely scans immediate children and recurses into expanded directories
function buildVisibleTree(dir: Gio.File, showHidden: boolean, expandedFolders: Set<string>, depth = 0, out: TreeItem[] = []): TreeItem[] {
    let children: Gio.FileEnumerator | null = null;
    try {
        children = dir.enumerate_children(
            'standard::name,standard::type', Gio.FileQueryInfoFlags.NOFOLLOW_SYMLINKS, null);
        const entries: { name: string; type: Gio.FileType }[] = [];
        let info: Gio.FileInfo | null;
        while ((info = children.next_file(null)) !== null)
            entries.push({ name: info.get_name(), type: info.get_file_type() });

        children.close(null);
        children = null;

        entries.sort((a, b) => {
            const aDir = a.type === Gio.FileType.DIRECTORY;
            const bDir = b.type === Gio.FileType.DIRECTORY;
            if (aDir !== bDir) return aDir ? -1 : 1;
            if (!aDir) {
                const kind = extensionOf(a.name).localeCompare(extensionOf(b.name));
                if (kind !== 0) return kind;
            }
            return a.name.localeCompare(b.name, undefined, { numeric: true, sensitivity: 'base' });
        });

        for (const { name, type } of entries) {
            const hidden = name.startsWith('.');
            if (hidden && !showHidden) continue;
            const child = dir.get_child(name);
            const childUri = child.get_uri();

            if (type === Gio.FileType.DIRECTORY) {
                if (SKIP_DIRS.has(name)) continue;

                out.push({ file: child, label: name, depth, directory: true, path: childUri });

                if (expandedFolders.has(childUri)) {
                    buildVisibleTree(child, showHidden, expandedFolders, depth + 1, out);
                }
            } else if (type === Gio.FileType.REGULAR || type === Gio.FileType.SYMBOLIC_LINK) {
                if (hidden || /\.(dart|yaml|md|json|lock|gitignore|properties|xml)$/.test(name)) {
                    out.push({ file: child, label: name, depth, directory: false, path: childUri });
                }
            }
        }
    } catch (e) {
        if (children) {
            try { children.close(null); } catch { }
        }
        console.error(`Skipping unreadable directory:`, e);
    }
    return out;
}

// Safe collector used exclusively for sidebar file search filtering
function collectProjectFilesSafe(dir: Gio.File, showHidden: boolean, depth = 0, out: TreeItem[] = []): TreeItem[] {
    let children: Gio.FileEnumerator | null = null;
    try {
        children = dir.enumerate_children(
            'standard::name,standard::type', Gio.FileQueryInfoFlags.NOFOLLOW_SYMLINKS, null);
        const entries: { name: string; type: Gio.FileType }[] = [];
        let info: Gio.FileInfo | null;
        while ((info = children.next_file(null)) !== null)
            entries.push({ name: info.get_name(), type: info.get_file_type() });

        children.close(null);
        children = null;

        for (const { name, type } of entries) {
            const hidden = name.startsWith('.');
            if (hidden && !showHidden) continue;
            const child = dir.get_child(name);
            if (type === Gio.FileType.DIRECTORY) {
                if (SKIP_DIRS.has(name)) continue;
                out.push({ file: child, label: name, depth, directory: true, path: child.get_uri() });
                collectProjectFilesSafe(child, showHidden, depth + 1, out);
            } else if (type === Gio.FileType.REGULAR || type === Gio.FileType.SYMBOLIC_LINK) {
                if (hidden || /\.(dart|yaml|md|json|lock|gitignore|properties|xml)$/.test(name)) {
                    out.push({ file: child, label: name, depth, directory: false, path: child.get_uri() });
                }
            }
        }
    } catch (e) {
        if (children) {
            try { children.close(null); } catch { }
        }
    }
    return out;
}

export class WelcomeWindow extends Adw.ApplicationWindow {
    static {
        GObject.registerClass(this);
    }

    constructor(app: Adw.Application) {
        super({ application: app, default_width: 500, default_height: 650, title: 'Fide' });
        ensureCss();

        const dashboard = this._createDashboard();
        this.set_content(dashboard);
    }

    private _pickFolder() {
        const dialog = new Gtk.FileDialog({ title: 'Open Flutter Project' });
        dialog.select_folder(this, null, (d, res) => {
            try {
                const folder = (d as Gtk.FileDialog).select_folder_finish(res);
                if (folder) {
                    const ideWin = new IdeWindow(this.get_application() as Adw.Application);
                    ideWin._loadFolder(folder);
                    ideWin.present();
                    this.close();
                }
            } catch (e) {
                if (!(e instanceof GLib.Error && e.matches(Gtk.DialogError, Gtk.DialogError.DISMISSED)))
                    console.error(e);
            }
        });
    }

    private _createDashboard(): Gtk.Widget {
        const list = new Gtk.ListBox({ selection_mode: Gtk.SelectionMode.NONE });
        list.add_css_class('boxed-list');
        const paths = loadHistory();
        for (const path of paths) {
            const row = new Gtk.ListBoxRow();
            const box = new Gtk.Box({ orientation: Gtk.Orientation.HORIZONTAL, spacing: 12, margin_top: 8, margin_bottom: 8, margin_start: 12, margin_end: 12 });

            const textBox = new Gtk.Box({ orientation: Gtk.Orientation.VERTICAL, spacing: 2, hexpand: true, valign: Gtk.Align.CENTER });
            const folderName = Gio.File.new_for_path(path).get_basename() ?? path;

            const titleLabel = new Gtk.Label({ label: folderName, xalign: 0, ellipsize: Pango.EllipsizeMode.MIDDLE });
            titleLabel.add_css_class('heading');

            const subLabel = new Gtk.Label({ label: path, xalign: 0, ellipsize: Pango.EllipsizeMode.MIDDLE });
            subLabel.add_css_class('dim-label');
            subLabel.add_css_class('caption');

            textBox.append(titleLabel);
            textBox.append(subLabel);

            const remove = new Gtk.Button({ icon_name: 'user-trash-symbolic', tooltip_text: 'Remove from recent projects', valign: Gtk.Align.CENTER });
            remove.add_css_class('flat');
            remove.connect('clicked', () => {
                const remaining = loadHistory().filter(item => item !== path);
                saveHistory(remaining);
                list.remove(row);
            });

            box.append(textBox);
            box.append(remove);
            row.set_child(box);
            list.append(row);
        }

        list.connect('row-activated', (_l, row: Gtk.ListBoxRow) => {
            const index = row.get_index();
            const targetPath = paths[index];
            if (targetPath) {
                const folder = Gio.File.new_for_path(targetPath);
                if (folder.query_exists(null)) {
                    const ideWin = new IdeWindow(this.get_application() as Adw.Application);
                    ideWin._loadFolder(folder);
                    ideWin.present();
                    this.close();
                }
            }
        });

        const empty = new Gtk.Label({ label: paths.length ? '' : 'No recent projects', margin_top: 4 });
        empty.add_css_class('dim-label');

        const newProjContent = new Gtk.Box({ orientation: Gtk.Orientation.HORIZONTAL, spacing: 6, halign: Gtk.Align.CENTER });
        newProjContent.append(new Gtk.Image({ icon_name: 'folder-new-symbolic' }));
        newProjContent.append(new Gtk.Label({ label: 'New Project' }));

        const newProjButton = new Gtk.Button({ child: newProjContent, hexpand: true });
        newProjButton.add_css_class('pill');
        newProjButton.add_css_class('suggested-action');
        newProjButton.connect('clicked', () => {
            const ideWin = new IdeWindow(this.get_application() as Adw.Application);
            ideWin._promptNewProject();
            ideWin.present();
            this.close();
        });

        const openContent = new Gtk.Box({ orientation: Gtk.Orientation.HORIZONTAL, spacing: 6, halign: Gtk.Align.CENTER });
        openContent.append(new Gtk.Image({ icon_name: 'folder-open-symbolic' }));
        openContent.append(new Gtk.Label({ label: 'Open Folder' }));

        const openButton = new Gtk.Button({ child: openContent, hexpand: true });
        openButton.add_css_class('pill');
        openButton.connect('clicked', () => this._pickFolder());

        const btnBox = new Gtk.Box({ orientation: Gtk.Orientation.HORIZONTAL, spacing: 8, hexpand: true });
        btnBox.append(newProjButton);
        btnBox.append(openButton);

        const listContainer = new Gtk.Box({ orientation: Gtk.Orientation.VERTICAL, spacing: 2, width_request: 360 });

        const heading = new Gtk.Label({ label: 'Recent Projects', xalign: 0 });
        heading.add_css_class('heading');
        listContainer.append(heading);

        listContainer.append(empty);
        if (paths.length > 0) listContainer.append(list);

        const body = new Gtk.Box({
            orientation: Gtk.Orientation.VERTICAL,
            spacing: 16,
            halign: Gtk.Align.CENTER,
            valign: Gtk.Align.CENTER,
            vexpand: true,
            hexpand: true,
            width_request: 380,
        });

        let iconPath = '';
        const possiblePaths = [
            '/usr/share/fide/assets/fide.svg',
            GLib.build_filenamev([GLib.get_current_dir(), 'assets', 'fide.svg']),
            GLib.build_filenamev([GLib.get_current_dir(), '..', 'assets', 'fide.svg']),
        ];

        for (const p of possiblePaths) {
            if (Gio.File.new_for_path(p).query_exists(null)) {
                iconPath = p;
                break;
            }
        }

        const appIcon = iconPath ? Gtk.Image.new_from_file(iconPath) : new Gtk.Image({ icon_name: 'applications-development-symbolic' });
        appIcon.set_pixel_size(128);
        appIcon.set_halign(Gtk.Align.CENTER);
        appIcon.set_margin_bottom(2);

        const titleLabel = new Gtk.Label({ label: 'Fide', css_classes: ['title-1'] });
        titleLabel.set_halign(Gtk.Align.CENTER);

        const subtitleLabel = new Gtk.Label({ label: 'IDE for Flutter', css_classes: ['dim-label'] });
        subtitleLabel.set_halign(Gtk.Align.CENTER);
        subtitleLabel.set_margin_bottom(4);

        body.append(appIcon);
        body.append(titleLabel);
        body.append(subtitleLabel);
        body.append(btnBox);
        body.append(new Gtk.Separator({ margin_top: 4, margin_bottom: 4 }));
        body.append(listContainer);

        const view = new Adw.ToolbarView({ content: new Gtk.ScrolledWindow({ child: body }) });
        const header = new Adw.HeaderBar({ title_widget: new Adw.WindowTitle({ title: '', subtitle: '' }) });
        header.pack_end(this._createMenuButton());
        view.add_top_bar(header);
        return view;
    }

    private _createMenuButton(): Gtk.MenuButton {
        const section = (items: [string, string][]) => {
            const m = new Gio.Menu();
            for (const [label, action] of items) m.append(label, action);
            return m;
        };
        const menu = new Gio.Menu();
        menu.append_section(null, section([
            ['Open Folder…', 'win.open-folder'],
            ['New Flutter Project…', 'win.new-project'],
            ['Preferences', 'win.preferences'],
            ['Quit', 'win.quit'],
        ]));
        return new Gtk.MenuButton({
            icon_name: 'open-menu-symbolic',
            menu_model: menu,
            tooltip_text: 'Main menu',
        });
    }
}

export class IdeWindow extends Adw.ApplicationWindow {
    static {
        GObject.registerClass(this);
    }

    private _tabView: Adw.TabView;
    private _tabBar: Adw.TabBar;
    private _stack: Gtk.Stack;
    private _split: Adw.OverlaySplitView;
    private _rightSplit: Adw.OverlaySplitView;
    private _profileMenuBtn!: Gtk.MenuButton;
    private _selectedProfile = 'Debug';
    private _paned: Gtk.Paned;
    private _panelBox: Gtk.Box;
    private _panelStack: Adw.ViewStack;
    private _panelToggles = new Map<string, Gtk.ToggleButton>();
    private _problemsContent!: Adw.ButtonContent;
    private _problemsList!: Gtk.ListBox;
    private _problemsMap = new Map<Gtk.ListBoxRow, { uri: string; line: number; character: number }>();
    private _activePanel: string | null = null;
    private _showHidden = true;
    private _lastPanel = 'debug';
    private _syncingPanel = false;
    private _actions = new Map<string, Gio.SimpleAction>();
    private _tabs = new Map<string, EditorTab>();          // by file URI
    private _pageTabs = new Map<Adw.TabPage, EditorTab>(); // by page
    private _currentTab: EditorTab | null = null;
    private _list: Gtk.ListBox;
    private _projectTitleBtn!: Gtk.MenuButton;
    private _selectedItem: TreeItem | null = null;
    private _items = new Map<Gtk.ListBoxRow, TreeItem>();
    private _treeItems: TreeItem[] = [];
    private _expandedFolders = new Set<string>();
    private _fileSearchEntry!: Gtk.SearchEntry;
    private _fileSearchQuery = '';
    private _runButton: Gtk.Button;
    private _deviceMenuBtn!: Gtk.MenuButton;
    private _devices: string[] = [];
    private _deviceEntries: Array<{ id: string; name: string; running: boolean; isEmulator: boolean }> = [];
    private _selectedDeviceIndex = 0;
    private _flutter: string | null = loadConfiguredFlutter() ?? findFlutter();
    private _project: Gio.File | null = null;
    private _runProject: Gio.File | null = null;
    private _runProcess: Gio.Subprocess | null = null;
    private _runStdin: Gio.OutputStream | null = null;
    private _terminalWidget: Vte.Terminal | null = null;
    private _gitStatuses = new Map<string, string>();
    private _autoSaveEnabled = loadConfig().autoSave ?? false;
    private _autoSaveTimer = 0;
    private _findSettings = new GtkSource.SearchSettings({ wrap_around: true });
    private _findContext: GtkSource.SearchContext | null = null;
    private _findTab: EditorTab | null = null;
    private _findRevealer!: Gtk.Revealer;
    private _findEntry!: Gtk.SearchEntry;
    private _findCount!: Gtk.Label;
    private _replaceRow!: Gtk.Box;
    private _editReplaceEntry!: Gtk.Entry;
    private _searchEntry!: Gtk.SearchEntry;
    private _searchReplaceEntry!: Gtk.Entry;
    private _searchCase!: Gtk.ToggleButton;
    private _searchWord!: Gtk.ToggleButton;
    private _searchRegex!: Gtk.ToggleButton;
    private _searchStatus!: Gtk.Label;
    private _searchList!: Gtk.ListBox;
    private _replaceAllButton!: Gtk.Button;
    private _searchHits = new Map<Gtk.ListBoxRow, SearchHit>();
    private _hitFiles = new Map<string, Gio.File>();
    private _hitTotal = 0;
    private _searchToken = 0;
    private _taskProcess: Gio.Subprocess | null = null;
    private _taskSpinner!: Gtk.Spinner;
    private _statusMenuBtn!: Gtk.MenuButton;
    private _lastIndexedTime: string = 'Never';
    private _liveControls: Gtk.Box;
    private _reloadButton: Gtk.Button;
    private _restartButton: Gtk.Button;
    private _appReady = false;
    private _stopping = false;
    private _reloadTimer = 0;
    private _panelScrollers = new Map<string, () => void>();
    private _panelBuffers = new Map<string, Gtk.TextBuffer>();

    private _lsp: LspClient | null = null;
    private _currentUri: string | null = null;
    private _fileDiagnostics = new Map<string, any[]>();
    private _activeContextMenuPopover: Gtk.Popover | null = null;

    constructor(app: Adw.Application) {
        super({ application: app, default_width: 1400, default_height: 900, title: 'Fide' });
        ensureCss();

        if (this._autoSaveEnabled) {
            this._startAutoSaveTimer();
        }

        this._tabView = new Adw.TabView({ vexpand: true, hexpand: true });
        this._tabBar = new Adw.TabBar({ view: this._tabView, autohide: false, expand_tabs: false, visible: false });
        this._tabView.connect('notify::selected-page', () => this._syncSelection());
        this._tabView.connect('notify::n-pages', () => this._syncSelection());
        this._tabView.connect('close-page', (view: Adw.TabView, page: Adw.TabPage) => {
            const tab = this._pageTabs.get(page);
            if (tab) this._forgetTab(tab);
            view.close_page_finish(page, true);
            return true;
        });

        const loadingBox = new Adw.StatusPage({
            icon_name: 'content-loading-symbolic',
            title: 'Loading Project…',
            description: 'Preparing workspace…',
            vexpand: true,
            hexpand: true,
        });

        this._stack = new Gtk.Stack({ vexpand: true, hexpand: true });
        this._stack.add_named(loadingBox, 'loading');

        const editorBox = new Gtk.Box({ orientation: Gtk.Orientation.VERTICAL });
        editorBox.append(this._buildFindBar());
        editorBox.append(this._tabView);
        this._stack.add_named(editorBox, 'editor');
        this._stack.set_visible_child_name('editor');

        const PANELS: [string, string, string][] = [
            ['debug', 'Debug Console', 'applications-engineering-symbolic'],
            ['problems', 'Problems', 'dialog-warning-symbolic'],
            ['output', 'Output', 'view-list-symbolic'],
            ['terminal', 'Terminal', 'utilities-terminal-symbolic'],
        ];
        this._panelStack = new Adw.ViewStack({ height_request: 220, vexpand: true });
        const footer = new Gtk.ActionBar();
        for (const [name, title, icon] of PANELS) {
            if (name === 'terminal') {
                this._terminalWidget = new Vte.Terminal({ vexpand: true, hexpand: true });
                this._panelStack.add_titled_with_icon(
                    new Gtk.ScrolledWindow({ child: this._terminalWidget }), name, title, icon);
            } else if (name === 'problems') {
                this._problemsList = new Gtk.ListBox({ selection_mode: Gtk.SelectionMode.SINGLE });
                this._problemsList.add_css_class('navigation-sidebar');
                this._problemsList.connect('row-activated', (_l, row: Gtk.ListBoxRow) => {
                    const loc = this._problemsMap.get(row);
                    if (loc) {
                        this._openLocation(loc.uri, loc.line, loc.character);
                    }
                });
                const problemsScroll = new Gtk.ScrolledWindow({ child: this._problemsList, vexpand: true, hexpand: true });
                this._panelStack.add_titled_with_icon(problemsScroll, name, title, icon);
            } else {
                const buffer = new Gtk.TextBuffer();
                const panelView = new Gtk.TextView({
                    buffer, editable: false, monospace: true, wrap_mode: Gtk.WrapMode.WORD_CHAR,
                    top_margin: 6, bottom_margin: 6, left_margin: 10, right_margin: 10,
                });
                this._panelStack.add_titled_with_icon(
                    new Gtk.ScrolledWindow({ child: panelView }), name, title, icon);
                this._panelBuffers.set(name, buffer);
                const endMark = buffer.create_mark(null, buffer.get_end_iter(), false);
                this._panelScrollers.set(name, () => panelView.scroll_to_mark(endMark, 0, false, 0, 0));
            }

            const content = new Adw.ButtonContent({ icon_name: icon, label: title });
            const toggle = new Gtk.ToggleButton({ child: content, tooltip_text: `${title} (Ctrl+J)` });
            toggle.add_css_class('flat');
            toggle.connect('toggled', () => {
                if (!this._syncingPanel) this._showPanel(toggle.get_active() ? name : null);
            });
            footer.pack_start(toggle);
            this._panelToggles.set(name, toggle);
            if (name === 'problems') this._problemsContent = content;
        }

        this._statusMenuBtn = new Gtk.MenuButton({
            label: 'Indexed',
            visible: false,
            valign: Gtk.Align.CENTER,
            has_frame: false,
            margin_end: 8
        });
        this._statusMenuBtn.add_css_class('dim-label');
        this._statusMenuBtn.add_css_class('caption');
        this._updateStatusPopover();
        footer.pack_end(this._statusMenuBtn);

        this._panelBox = new Gtk.Box({ orientation: Gtk.Orientation.VERTICAL, visible: false });
        this._panelBox.append(new Gtk.Separator());
        this._panelBox.append(this._panelStack);

        this._paned = new Gtk.Paned({
            orientation: Gtk.Orientation.VERTICAL,
            wide_handle: true,
            vexpand: true,
            hexpand: true,
        });
        this._paned.set_start_child(this._stack);
        this._paned.set_end_child(this._panelBox);
        this._paned.set_position(520);

        Adw.StyleManager.get_default().connect('notify::dark', () => {
            for (const tab of this._tabs.values()) this._applyScheme(tab.buffer);
        });

        this._list = new Gtk.ListBox({ selection_mode: Gtk.SelectionMode.SINGLE });
        this._list.add_css_class('navigation-sidebar');

        this._list.connect('row-selected', (_l, row) => {
            if (!row) return;
            const item = this._items.get(row);
            if (item) {
                this._selectedItem = item;
            }
        });

        this._list.connect('row-activated', (_l, row: Gtk.ListBoxRow) => {
            const item = this._items.get(row);
            if (!item) return;
            this._selectedItem = item;
            if (item.directory) {
                if (this._expandedFolders.has(item.path)) {
                    this._expandedFolders.delete(item.path);
                } else {
                    this._expandedFolders.add(item.path);
                }
                this._renderTree();
            } else {
                this._openFile(item.file);
            }
        });

        const sidebarScroll = new Gtk.ScrolledWindow({
            child: this._list,
            vexpand: true,
            hscrollbar_policy: Gtk.PolicyType.NEVER,
        });

        this._fileSearchEntry = new Gtk.SearchEntry({
            placeholder_text: 'Filter files…',
            margin_start: 8, margin_end: 8, margin_top: 6, margin_bottom: 6,
        });
        this._fileSearchEntry.connect('search-changed', () => {
            this._fileSearchQuery = this._fileSearchEntry.get_text().trim().toLowerCase();
            this._renderTree();
        });

        const filesBox = new Gtk.Box({ orientation: Gtk.Orientation.VERTICAL, vexpand: true });
        filesBox.append(this._fileSearchEntry);
        filesBox.append(sidebarScroll);

        this._projectTitleBtn = new Gtk.MenuButton({
            label: 'Fide',
            tooltip_text: 'Project & Recent Projects',
            has_frame: false,
        });
        this._projectTitleBtn.add_css_class('project-title-btn');

        const sidebarHeader = new Adw.HeaderBar({ title_widget: this._projectTitleBtn });
        sidebarHeader.pack_start(this._createNewItemMenuButton());
        sidebarHeader.pack_end(this._createMenuButton());

        const leftSidebarStack = new Adw.ViewStack();
        leftSidebarStack.add_titled_with_icon(filesBox, 'files', 'Files', 'folder-symbolic');
        leftSidebarStack.add_titled_with_icon(this._buildGitPanel(), 'git', 'Source Control', 'git-branch-symbolic');

        const viewSwitcher = new Adw.ViewSwitcher({
            stack: leftSidebarStack,
            policy: Adw.ViewSwitcherPolicy.WIDE,
            hexpand: true,
        });

        const switcherTopBar = new Gtk.Box({
            orientation: Gtk.Orientation.HORIZONTAL,
            halign: Gtk.Align.FILL,
            margin_top: 4,
            margin_bottom: 4,
            margin_start: 8,
            margin_end: 8,
        });
        switcherTopBar.append(viewSwitcher);

        const sidebarView = new Adw.ToolbarView({ content: leftSidebarStack });
        sidebarView.add_top_bar(sidebarHeader);
        sidebarView.add_top_bar(switcherTopBar);

        const sidebarToggle = new Gtk.ToggleButton({
            icon_name: 'sidebar-show-symbolic',
            tooltip_text: 'Show or hide sidebar (Ctrl+B)',
        });

        this._profileMenuBtn = new Gtk.MenuButton({
            label: 'Debug',
            tooltip_text: 'Run profile',
            valign: Gtk.Align.CENTER,
        });
        this._updateProfileMenu();

        this._deviceMenuBtn = new Gtk.MenuButton({
            child: new Adw.ButtonContent({
                icon_name: 'phone-symbolic',
                label: 'No devices found',
                use_underline: false
            }),
            tooltip_text: 'Select device or start emulator',
            valign: Gtk.Align.CENTER,
        });
        this._updateDeviceMenu();

        this._runButton = new Gtk.Button({
            icon_name: 'media-playback-start-symbolic',
            tooltip_text: 'Run Flutter application (F5)',
        });
        this._runButton.add_css_class('run-start');
        this._runButton.connect('clicked', () => this._runApp());

        const primaryControls = new Gtk.Box({ orientation: Gtk.Orientation.HORIZONTAL, spacing: 0 });
        primaryControls.add_css_class('linked');
        primaryControls.append(this._profileMenuBtn);
        primaryControls.append(this._deviceMenuBtn);
        primaryControls.append(this._createProjectMenuButton());

        const runControlsBox = new Gtk.Box({ orientation: Gtk.Orientation.HORIZONTAL });
        runControlsBox.add_css_class('linked');
        runControlsBox.append(this._runButton);

        this._reloadButton = new Gtk.Button({
            icon_name: 'view-refresh-symbolic',
            tooltip_text: 'Hot reload (Ctrl+F5)',
            sensitive: false,
        });
        this._reloadButton.connect('clicked', () => this._hotReload());
        this._restartButton = new Gtk.Button({
            icon_name: 'system-reboot-symbolic',
            tooltip_text: 'Hot restart (Ctrl+Shift+F5)',
            sensitive: false,
        });
        this._restartButton.connect('clicked', () => this._hotRestart());
        this._liveControls = new Gtk.Box({ orientation: Gtk.Orientation.HORIZONTAL, visible: false });
        this._liveControls.add_css_class('linked');
        this._liveControls.append(this._reloadButton);
        this._liveControls.append(this._restartButton);

        const headerCentre = new Gtk.Box({ orientation: Gtk.Orientation.HORIZONTAL, spacing: 12 });
        headerCentre.append(primaryControls);
        headerCentre.append(runControlsBox);
        headerCentre.append(this._liveControls);

        const contentHeader = new Adw.HeaderBar({ title_widget: headerCentre });
        contentHeader.pack_start(sidebarToggle);

        const searchToggle = new Gtk.ToggleButton({
            icon_name: 'sidebar-show-right-symbolic',
            tooltip_text: 'Toggle Search Sidebar (Ctrl+Shift+F)',
        });
        contentHeader.pack_end(searchToggle);

        this._taskSpinner = new Gtk.Spinner({ visible: false, tooltip_text: 'A project task is running' });
        contentHeader.pack_end(this._taskSpinner);

        const editorContent = new Gtk.Box({ orientation: Gtk.Orientation.VERTICAL });
        editorContent.append(this._paned);
        const contentView = new Adw.ToolbarView({ content: editorContent });
        contentView.add_top_bar(contentHeader);
        contentView.add_top_bar(this._tabBar);
        contentView.add_bottom_bar(footer);

        const searchHeader = new Adw.HeaderBar({
            title_widget: new Gtk.Label({ label: 'Search' })
        });
        const searchSidebarView = new Adw.ToolbarView({ content: this._buildSearchPanel() });
        searchSidebarView.add_top_bar(searchHeader);

        this._rightSplit = new Adw.OverlaySplitView({
            sidebar: searchSidebarView,
            content: contentView,
            sidebar_position: Gtk.PackType.END,
            sidebar_width_fraction: 0.25,
            min_sidebar_width: 240,
            show_sidebar: false,
        });
        this._rightSplit.bind_property('show-sidebar', searchToggle, 'active',
            GObject.BindingFlags.BIDIRECTIONAL | GObject.BindingFlags.SYNC_CREATE);

        this._split = new Adw.OverlaySplitView({
            sidebar: sidebarView,
            content: this._rightSplit,
            sidebar_width_fraction: 0.22,
            min_sidebar_width: 220,
        });
        this._split.bind_property('show-sidebar', sidebarToggle, 'active',
            GObject.BindingFlags.BIDIRECTIONAL | GObject.BindingFlags.SYNC_CREATE);

        this.set_content(this._split);
        this._setupActions(app);

        this.connect('close-request', () => {
            this._closeProject();
            return false;
        });
    }

    private _updateStatusPopover() {
        const box = new Gtk.Box({
            orientation: Gtk.Orientation.VERTICAL,
            spacing: 12,
            margin_top: 12, margin_bottom: 12, margin_start: 12, margin_end: 12,
        });

        const titleLabel = new Gtk.Label({ label: 'Project Indexing', xalign: 0 });
        titleLabel.add_css_class('heading');
        box.append(titleLabel);

        const isIndexing = this._statusMenuBtn.get_label() === 'Indexing…';
        
        const statusRow = new Gtk.Box({
            orientation: Gtk.Orientation.HORIZONTAL,
            spacing: 10,
            halign: Gtk.Align.START,
        });

        const spinner = new Gtk.Spinner({
            spinning: isIndexing,
            visible: isIndexing,
            width_request: 18,
            height_request: 18,
        });

        const statusTextLabel = new Gtk.Label({
            label: isIndexing ? 'Analyzing project files...' : '✓ Project is fully indexed and ready',
            xalign: 0,
        });
        if (!isIndexing) {
            statusTextLabel.add_css_class('success');
        }

        statusRow.append(spinner);
        statusRow.append(statusTextLabel);
        box.append(statusRow);

        const timeLabel = new Gtk.Label({ label: `Last indexed: ${this._lastIndexedTime}`, xalign: 0 });
        timeLabel.add_css_class('dim-label');
        box.append(timeLabel);

        const reindexBtn = new Gtk.Button({ label: 'Re-index Project' });
        reindexBtn.add_css_class('pill');
        reindexBtn.connect('clicked', () => {
            const popover = this._statusMenuBtn.get_popover();
            popover?.popdown();
            this._reindexProject();
        });
        box.append(reindexBtn);

        const popover = new Gtk.Popover();
        popover.set_child(box);
        this._statusMenuBtn.set_popover(popover);
    }

    private _reindexProject() {
        if (!this._project) return;
        this._statusMenuBtn.set_label('Indexing…');
        this._statusMenuBtn.set_visible(true);
        this._updateStatusPopover();

        if (this._lsp) {
            void this._lsp.stop();
            this._lsp = null;
        }

        const folder = this._project;
        const dartPath = findDart();
        if (!dartPath) {
            this._statusMenuBtn.set_label('SDK Error');
            this._updateStatusPopover();
            return;
        }

        const lsp = new LspClient(
            [dartPath, 'language-server', '--protocol=lsp'], folder.get_uri());

        lsp.onServerExit(() => {
            console.warn('Dart LSP process exited unexpectedly.');
            if (this._statusMenuBtn.get_label() === 'Indexing…') {
                this._statusMenuBtn.set_label('LSP Error');
                this._updateStatusPopover();
            }
        });

        let firstDiagnosticReceived = false;
        lsp.onNotification('textDocument/publishDiagnostics', p => {
            if (!firstDiagnosticReceived) {
                firstDiagnosticReceived = true;
                this._statusMenuBtn.set_label('Indexed');
                this._lastIndexedTime = new Date().toLocaleString();
                this._updateStatusPopover();
            }

            this._fileDiagnostics.set(p.uri, p.diagnostics);
            const tab = this._tabs.get(p.uri);
            if (tab) {
                applyDiagnostics(tab.buffer, p.diagnostics);
            }
            this._updateProblemsPanel();
        });

        this._lsp = lsp;
        lsp.start().catch(e => {
            console.error('LSP failed to start:', e);
            this._statusMenuBtn.set_label('LSP Error');
            this._updateStatusPopover();
        });
    }

    private _updateProfileMenu() {
        const popoverBox = new Gtk.Box({
            orientation: Gtk.Orientation.VERTICAL,
            spacing: 4,
            margin_top: 6, margin_bottom: 6, margin_start: 6, margin_end: 6
        });

        const profiles = ['Debug', 'Profile', 'Release'];
        const popover = this._profileMenuBtn.get_popover();

        for (const profile of profiles) {
            const isSelected = profile === this._selectedProfile;
            const rowContent = new Gtk.Box({ orientation: Gtk.Orientation.HORIZONTAL, spacing: 6 });
            const checkIcon = new Gtk.Image({
                icon_name: 'object-select-symbolic',
                visible: isSelected
            });

            const label = new Gtk.Label({ label: profile, xalign: 0, hexpand: true });

            rowContent.append(checkIcon);
            rowContent.append(label);

            const btn = new Gtk.Button({
                child: rowContent,
                hexpand: true,
                halign: Gtk.Align.FILL
            });
            btn.add_css_class('flat');

            btn.connect('clicked', () => {
                this._selectedProfile = profile;
                this._profileMenuBtn.set_label(profile);
                popover?.popdown();
                this._updateProfileMenu();
            });
            popoverBox.append(btn);
        }

        const newPopover = new Gtk.Popover();
        newPopover.set_child(popoverBox);
        this._profileMenuBtn.set_popover(newPopover);
    }

    private _updateProblemsPanel() {
        if (!this._problemsList) return;

        let child: Gtk.Widget | null;
        while ((child = this._problemsList.get_first_child()) !== null) {
            this._problemsList.remove(child);
        }
        this._problemsMap.clear();

        let totalCount = 0;

        for (const [uri, diagnostics] of this._fileDiagnostics.entries()) {
            const file = Gio.File.new_for_uri(uri);
            const relPath = this._project ? (this._project.get_relative_path(file) ?? file.get_basename()) : file.get_basename();

            for (const d of diagnostics) {
                totalCount++;
                const line = d.range?.start?.line ?? 0;
                const character = d.range?.start?.character ?? 0;
                const displayLine = line + 1;

                const rowBox = new Gtk.Box({
                    orientation: Gtk.Orientation.HORIZONTAL,
                    spacing: 8,
                    margin_top: 4, margin_bottom: 4, margin_start: 8, margin_end: 8
                });

                const iconName = d.severity === 1 ? 'dialog-error-symbolic' : d.severity === 2 ? 'dialog-warning-symbolic' : 'dialog-information-symbolic';
                const icon = new Gtk.Image({ icon_name: iconName });

                const labelBox = new Gtk.Box({
                    orientation: Gtk.Orientation.VERTICAL,
                    spacing: 2,
                    hexpand: true
                });

                const topRow = new Gtk.Box({ orientation: Gtk.Orientation.HORIZONTAL, spacing: 6 });
                const msgLabel = new Gtk.Label({ label: d.message, xalign: 0, ellipsize: Pango.EllipsizeMode.END, hexpand: true });
                topRow.append(msgLabel);

                const locLabel = new Gtk.Label({ label: `${relPath}:${displayLine}` });
                locLabel.add_css_class('dim-label');
                locLabel.add_css_class('caption');
                topRow.append(locLabel);

                labelBox.append(topRow);

                rowBox.append(icon);
                rowBox.append(labelBox);

                const row = new Gtk.ListBoxRow({ child: rowBox });
                this._problemsMap.set(row, { uri, line, character });
                this._problemsList.append(row);
            }
        }

        this._problemsContent.set_label(totalCount > 0 ? `Problems (${totalCount})` : 'Problems');
    }

    private _refreshGitStatuses() {
        if (!this._project || !this._project.get_path()) return;
        try {
            this._gitStatuses.clear();
            const [, stdout] = GLib.spawn_command_line_sync(`git -C "${this._project.get_path()}" status --porcelain`);
            if (stdout) {
                const text = new TextDecoder().decode(stdout);
                const lines = text.split('\n');
                for (const line of lines) {
                    if (line.length < 3) continue;
                    const status = line.slice(0, 2).trim();
                    const filePath = line.slice(3).trim();
                    this._gitStatuses.set(filePath, status);
                }
            }
        } catch (e) {
            console.error('Failed to update git status:', e);
        }
    }

    private _buildGitPanel(): Gtk.Widget {
        const commitEntry = new Gtk.Entry({ placeholder_text: 'Commit message' });
        commitEntry.connect('activate', () => this._gitCommit(commitEntry.get_text()));

        const commitBtn = new Gtk.Button({ label: 'Commit', hexpand: true });
        commitBtn.add_css_class('suggested-action');
        commitBtn.connect('clicked', () => this._gitCommit(commitEntry.get_text()));

        const pullBtn = new Gtk.Button({ label: 'Pull', hexpand: true });
        pullBtn.connect('clicked', () => this._runTask('git pull', ['pull']));

        const pushBtn = new Gtk.Button({ label: 'Push', hexpand: true });
        pushBtn.connect('clicked', () => this._runTask('git push', ['push']));

        const actionsBox = new Gtk.Box({ orientation: Gtk.Orientation.HORIZONTAL, spacing: 6 });
        actionsBox.append(pullBtn);
        actionsBox.append(pushBtn);

        const gitStatusList = new Gtk.ListBox({ selection_mode: Gtk.SelectionMode.NONE });
        gitStatusList.add_css_class('navigation-sidebar');
        const scroll = new Gtk.ScrolledWindow({ child: gitStatusList, vexpand: true, hscrollbar_policy: Gtk.PolicyType.NEVER });

        const headingLabel = new Gtk.Label({ label: 'Source Control', xalign: 0 });
        headingLabel.add_css_class('heading');

        const box = new Gtk.Box({
            orientation: Gtk.Orientation.VERTICAL, spacing: 8,
            margin_top: 8, margin_start: 8, margin_end: 8, margin_bottom: 8,
        });
        box.append(headingLabel);
        box.append(commitEntry);
        box.append(commitBtn);
        box.append(actionsBox);
        box.append(new Gtk.Separator({ margin_top: 4, margin_bottom: 4 }));
        box.append(scroll);
        return box;
    }

    private _gitCommit(message: string) {
        if (!message.trim()) return;
        this._runTask(`git commit -am "${message}"`, ['commit', '-am', message]);
        GLib.timeout_add(GLib.PRIORITY_DEFAULT, 1000, () => {
            this._refreshGitStatuses();
            this._renderTree();
            return GLib.SOURCE_REMOVE;
        });
    }

    private _createNewItemMenuButton(): Gtk.MenuButton {
        const menu = new Gio.Menu();
        menu.append('New File…', 'win.new-file');
        menu.append('New Folder…', 'win.new-folder');

        return new Gtk.MenuButton({
            icon_name: 'document-new-symbolic',
            menu_model: menu,
            tooltip_text: 'New File or Folder',
        });
    }

    private _clearAllPanels() {
        for (const [name, buffer] of this._panelBuffers) {
            buffer.set_text('', -1);
        }
        if (this._problemsList) {
            let child: Gtk.Widget | null;
            while ((child = this._problemsList.get_first_child()) !== null) {
                this._problemsList.remove(child);
            }
            this._problemsMap.clear();
        }
        this._problemsContent.set_label('Problems');
    }

    private _closeProject() {
        if (this._activeContextMenuPopover) {
            this._activeContextMenuPopover.popdown();
            this._activeContextMenuPopover = null;
        }

        if (this._project && this._project.get_path()) {
            const projectPath = this._project.get_path()!;
            const openFiles = [...this._tabs.keys()];
            const activeUri = this._currentTab ? this._currentTab.file.get_uri() : undefined;

            const expandedFolders: string[] = [];
            for (const uri of this._expandedFolders) {
                const folderFile = Gio.File.new_for_uri(uri);
                const rel = this._project.get_relative_path(folderFile);
                if (rel) expandedFolders.push(rel);
            }

            const cursors: Record<string, { line: number; character: number }> = {};
            for (const [uri, tab] of this._tabs.entries()) {
                const cursorIter = iterOf(tab.buffer.get_iter_at_mark(tab.buffer.get_insert()));
                cursors[uri] = { line: cursorIter.get_line(), character: cursorIter.get_line_offset() };
            }

            saveWorkspaceState(projectPath, { openFiles, activeUri, expandedFolders, cursors, lastIndexed: this._lastIndexedTime });
        }

        void this._lsp?.stop();
        this._lsp = null;
        this._runProcess?.force_exit();
        this._taskProcess?.force_exit();
        this._runProcess = null;
        this._taskProcess = null;
        this._project = null;
        this._runProject = null;
        this._selectedItem = null;
        this._currentTab = null;
        this._currentUri = null;
        this._fileDiagnostics.clear();

        for (const tab of [...this._tabs.values()]) {
            this._forgetTab(tab);
            this._tabView.close_page(tab.page);
        }
        this._tabs.clear();
        this._pageTabs.clear();
        this._clearAllPanels();

        const app = this.get_application() as Adw.Application;
        
        const existingWindows = app.get_windows();
        let welcomeWin: WelcomeWindow | null = null;
        for (const win of existingWindows) {
            if (win instanceof WelcomeWindow) {
                welcomeWin = win;
                break;
            }
        }

        if (!welcomeWin) {
            welcomeWin = new WelcomeWindow(app);
        }
        
        welcomeWin.present();
        this.close();
    }

    private _toggleAutoSave() {
        this._autoSaveEnabled = !this._autoSaveEnabled;
        saveConfig({ autoSave: this._autoSaveEnabled });

        if (this._autoSaveEnabled) {
            this._startAutoSaveTimer();
        } else {
            if (this._autoSaveTimer) {
                GLib.source_remove(this._autoSaveTimer);
                this._autoSaveTimer = 0;
            }
        }
        this._updateProjectTitleMenu();
    }

    private _startAutoSaveTimer() {
        if (this._autoSaveTimer) return;
        this._autoSaveTimer = GLib.timeout_add_seconds(GLib.PRIORITY_DEFAULT, 5, () => {
            if (!this._autoSaveEnabled) return GLib.SOURCE_REMOVE;
            for (const tab of this._tabs.values()) {
                if (tab.modified) this._saveTab(tab, false);
            }
            return GLib.SOURCE_CONTINUE;
        });
    }

    private _updateProjectTitleMenu() {
        const menu = new Gio.Menu();

        const openSection = new Gio.Menu();
        openSection.append('Open Folder…', 'win.open-folder');
        openSection.append('New Flutter Project…', 'win.new-project');
        openSection.append(this._autoSaveEnabled ? '✓ Auto-Save: On' : 'Auto-Save: Off', 'win.toggle-autosave');
        openSection.append('Close Project', 'win.close-project');
        menu.append_section(null, openSection);

        const paths = loadHistory().filter(p => p !== this._project?.get_path());
        if (paths.length > 0) {
            const recentSubmenu = new Gio.Menu();
            for (let i = 0; i < paths.length; i++) {
                const p = paths[i];
                const basename = Gio.File.new_for_path(p).get_basename() ?? p;

                const projectSubmenu = new Gio.Menu();
                projectSubmenu.append('Open in Same Window', `win.open-recent("${p}")`);

                const actionNewName = `open-recent-new-${i}`;
                if (!this._actions.has(actionNewName)) {
                    const act = new Gio.SimpleAction({ name: actionNewName });
                    act.connect('activate', () => {
                        const newWin = new IdeWindow(this.get_application() as Adw.Application);
                        newWin._loadFolder(Gio.File.new_for_path(p));
                        newWin.present();
                    });
                    this.add_action(act);
                    this._actions.set(actionNewName, act);
                }
                projectSubmenu.append('Open in New Window', `win.${actionNewName}`);

                recentSubmenu.append_submenu(basename, projectSubmenu);
            }
            menu.append_section('Recent Projects', recentSubmenu);
        }

        this._projectTitleBtn.set_menu_model(menu);
    }

    private _setupActions(app: Adw.Application) {
        const add = (name: string, accel: string, handler: () => void) => {
            const action = new Gio.SimpleAction({ name });
            action.connect('activate', handler);
            this.add_action(action);
            this._actions.set(name, action);
            if (accel) app.set_accels_for_action(`win.${name}`, [accel]);
        };
        add('open-folder', '<Primary>o', () => {
            const dialog = new Gtk.FileDialog({ title: 'Open Flutter Project' });
            dialog.select_folder(this, null, (d, res) => {
                try {
                    const folder = (d as Gtk.FileDialog).select_folder_finish(res);
                    if (folder) this._loadFolder(folder);
                } catch (e) {
                    if (!(e instanceof GLib.Error && e.matches(Gtk.DialogError, Gtk.DialogError.DISMISSED)))
                        console.error(e);
                }
            });
        });
        add('new-project', '', () => this._promptNewProject());
        add('close-project', '', () => this._closeProject());
        add('toggle-autosave', '', () => this._toggleAutoSave());
        add('new-file', '', () => this._promptCreateItem(false));
        add('new-folder', '', () => this._promptCreateItem(true));
        add('delete-item', '', () => {
            if (this._selectedItem) this._promptDeleteItem(this._selectedItem);
        });
        add('rename-item', '', () => {
            if (this._selectedItem) this._promptRenameItem(this._selectedItem);
        });
        add('save', '<Primary>s', () => {
            if (this._currentTab) this._saveTab(this._currentTab, true);
        });
        add('save-all', '<Primary><Shift>s', () => {
            for (const tab of this._tabs.values()) {
                if (tab.modified) this._saveTab(tab, true);
            }
        });
        add('close-tab', '<Primary>w', () => {
            if (this._currentTab) this._tabView.close_page(this._currentTab.page);
        });
        add('trigger-completion', '<Primary>space', () => {
            this._currentTab?.intellisense?.triggerCompletion();
        });
        add('go-to-definition', 'F12', () => void this._currentTab?.intellisense?.goToDefinition());
        add('find', '<Primary>f', () => this._openFind(false));
        add('replace', '<Primary>h', () => this._openFind(true));
        add('find-next', 'F3', () => this._findStep(1));
        add('find-previous', '<Shift>F3', () => this._findStep(-1));
        add('find-in-files', '<Primary><Shift>f', () => this._openSearchPanel());
        for (const [name, task] of Object.entries(PROJECT_TASKS))
            add(name, '', () => this._runTask(task.title, task.args));
        add('pub-add', '', () => this._promptAddPackage());
        add('build-debug', '', () => this._promptBuild('debug'));
        add('build-release', '', () => this._promptBuild('release'));
        add('cancel-task', '', () => this._cancelTask());
        add('run', 'F5', () => this._runApp());
        add('stop', '<Shift>F5', () => { if (this._runProcess) this._stopApp(); });
        add('hot-reload', '<Primary>F5', () => this._hotReload());
        add('hot-restart', '<Primary><Shift>F5', () => this._hotRestart());
        add('toggle-sidebar', '<Primary>b', () =>
            this._split.set_show_sidebar(!this._split.get_show_sidebar()));
        add('toggle-panel', '<Primary>j', () =>
            this._showPanel(this._activePanel ? null : this._lastPanel));
        add('preferences', '<Primary>comma', () => this._showPreferences());
        add('quit', '<Primary>q', () => this.close());

        const openRecentAction = new Gio.SimpleAction({
            name: 'open-recent',
            parameter_type: new GLib.VariantType('s'),
        });
        openRecentAction.connect('activate', (_action, parameter) => {
            if (!parameter) return;
            const [path] = parameter.get_string();
            if (path) {
                const folder = Gio.File.new_for_path(path);
                if (folder.query_exists(null)) this._loadFolder(folder);
            }
        });
        this.add_action(openRecentAction);

        const hasTab = this._currentTab !== null;
        this._actions.get('close-tab')?.set_enabled(hasTab);
        this._actions.get('trigger-completion')?.set_enabled(false);
        this._actions.get('go-to-definition')?.set_enabled(false);
        for (const name of ['stop', 'hot-reload', 'hot-restart', 'find', 'replace', 'find-next', 'find-previous', 'cancel-task'])
            this._actions.get(name)?.set_enabled(false);
        this._setProjectActions(true);
    }

    _promptNewProject() {
        if (!this._flutter) {
            this._pickFlutterSdk();
            return;
        }

        const nameEntry = new Gtk.Entry({ placeholder_text: 'my_flutter_app', activates_default: true });
        const orgEntry = new Gtk.Entry({ text: 'com.example', activates_default: true });

        const box = new Gtk.Box({ orientation: Gtk.Orientation.VERTICAL, spacing: 8 });
        box.append(new Gtk.Label({ label: 'Project Name (snake_case):', xalign: 0 }));
        box.append(nameEntry);
        box.append(new Gtk.Label({ label: 'Organization / Namespace (e.g. com.example):', xalign: 0 }));
        box.append(orgEntry);

        const dialog = new Adw.AlertDialog({
            heading: 'New Flutter Project (1/3): Details',
            body: 'Enter your project name and organization identifier.',
        });
        dialog.set_extra_child(box);
        dialog.add_response('cancel', 'Cancel');
        dialog.add_response('next', 'Next');
        dialog.set_response_appearance('next', Adw.ResponseAppearance.SUGGESTED);
        dialog.set_default_response('next');
        dialog.set_close_response('cancel');

        dialog.connect('response', (_d: Adw.AlertDialog, id: string) => {
            if (id !== 'next') return;
            const projectName = nameEntry.get_text().trim();
            const projectOrg = orgEntry.get_text().trim() || 'com.example';
            if (!projectName) return;

            this._promptNewProjectTemplate(projectName, projectOrg);
        });
        dialog.present(this);
        nameEntry.grab_focus();
    }

    private _promptNewProjectTemplate(name: string, org: string) {
        const templateDropdown = new Gtk.DropDown({
            model: new Gtk.StringList({ strings: ['Application (app)', 'Package (package)', 'Plugin (plugin)', 'Skeleton App (skeleton)'] })
        });
        const templateValues = ['app', 'package', 'plugin', 'skeleton'];

        const box = new Gtk.Box({ orientation: Gtk.Orientation.VERTICAL, spacing: 8 });
        box.append(new Gtk.Label({ label: 'Select Project Template:', xalign: 0 }));
        box.append(templateDropdown);

        const dialog = new Adw.AlertDialog({
            heading: 'New Flutter Project (2/3): Template',
            body: `Configuring "${name}" (${org})`,
        });
        dialog.set_extra_child(box);
        dialog.add_response('cancel', 'Cancel');
        dialog.add_response('next', 'Next');
        dialog.set_response_appearance('next', Adw.ResponseAppearance.SUGGESTED);
        dialog.set_default_response('next');
        dialog.set_close_response('cancel');

        dialog.connect('response', (_d: Adw.AlertDialog, id: string) => {
            if (id !== 'next') return;
            const template = templateValues[templateDropdown.get_selected()] || 'app';
            this._promptNewProjectPlatforms(name, org, template);
        });
        dialog.present(this);
    }

    private _promptNewProjectPlatforms(name: string, org: string, template: string) {
        const isPackage = template === 'package';

        const platformChecks: Record<string, Gtk.CheckButton> = {
            android: new Gtk.CheckButton({ label: 'Android', active: true }),
            ios: new Gtk.CheckButton({ label: 'iOS', active: true }),
            linux: new Gtk.CheckButton({ label: 'Linux', active: true }),
            macos: new Gtk.CheckButton({ label: 'macOS', active: false }),
            windows: new Gtk.CheckButton({ label: 'Windows', active: false }),
            web: new Gtk.CheckButton({ label: 'Web', active: true }),
        };

        const platformsBox = new Gtk.Box({ orientation: Gtk.Orientation.VERTICAL, spacing: 4 });
        platformsBox.append(new Gtk.Label({
            label: isPackage ? 'Packages are pure Dart and do not target specific platforms.' : 'Target Platforms:',
            xalign: 0
        }));

        const grid = new Gtk.Grid({ column_spacing: 16, row_spacing: 4 });
        if (!isPackage) {
            let i = 0;
            for (const [key, cb] of Object.entries(platformChecks)) {
                grid.attach(cb, i % 2, Math.floor(i / 2), 1, 1);
                i++;
            }
            platformsBox.append(grid);
        }

        const dialog = new Adw.AlertDialog({
            heading: 'New Flutter Project (3/3): Platforms',
            body: isPackage ? 'Click Create Project to generate your package.' : 'Choose target platforms for your project.',
        });
        dialog.set_extra_child(platformsBox);
        dialog.add_response('cancel', 'Cancel');
        dialog.add_response('create', 'Create Project');
        dialog.set_response_appearance('create', Adw.ResponseAppearance.SUGGESTED);
        dialog.set_default_response('create');
        dialog.set_close_response('cancel');

        dialog.connect('response', (_d: Adw.AlertDialog, id: string) => {
            if (id !== 'create') return;
            const selectedPlatforms = Object.entries(platformChecks)
                .filter(([_, cb]) => cb.get_active())
                .map(([key]) => key);

            const fileDialog = new Gtk.FileDialog({ title: 'Select Parent Directory' });
            fileDialog.select_folder(this, null, (fd, res) => {
                try {
                    const parentFolder = (fd as Gtk.FileDialog).select_folder_finish(res);
                    if (!parentFolder || !parentFolder.get_path()) return;
                    const parentPath = parentFolder.get_path();

                    this._showPanel('output');
                    this._appendPanel('output', `Creating Flutter project "${name}" (org: ${org}, template: ${template})...`);

                    const args = ['create', `--org=${org}`, `--template=${template}`];
                    if (!isPackage && selectedPlatforms.length > 0) {
                        args.push(`--platforms=${selectedPlatforms.join(',')}`);
                    }
                    args.push(name);

                    const launcher = new Gio.SubprocessLauncher({
                        flags: Gio.SubprocessFlags.STDOUT_PIPE | Gio.SubprocessFlags.STDERR_MERGE,
                    });
                    launcher.set_cwd(parentPath);
                    const proc = launcher.spawnv([this._flutter!, ...args]);
                    this._taskProcess = proc;
                    this._setTaskRunning(true);
                    this._pipeLines(proc.get_stdout_pipe()!, 'output');

                    proc.wait_async(null, (_p: Gio.Subprocess | null, r: Gio.AsyncResult) => {
                        try {
                            proc.wait_finish(r);
                            if (proc.get_successful()) {
                                const newProjFolder = parentFolder.get_child(name);
                                GLib.idle_add(GLib.PRIORITY_DEFAULT, () => {
                                    this._loadFolder(newProjFolder);
                                    return GLib.SOURCE_REMOVE;
                                });
                            }
                        } catch (e) {
                            console.error('Project creation failed:', e);
                        }
                        this._taskProcess = null;
                        this._setTaskRunning(false);
                    });
                } catch (e) {
                    console.error('Folder selection failed:', e);
                }
            });
        });
        dialog.present(this);
    }

    private _createMenuButton(): Gtk.MenuButton {
        const section = (items: [string, string][]) => {
            const m = new Gio.Menu();
            for (const [label, action] of items) m.append(label, action);
            return m;
        };
        const menu = new Gio.Menu();
        menu.append_section(null, section([
            ['Open Folder…', 'win.open-folder'],
            ['New Flutter Project…', 'win.new-project'],
            ['Save', 'win.save'],
            ['Save All', 'win.save-all'],
            ['Close Tab', 'win.close-tab'],
        ]));
        menu.append_section(null, section([
            ['Find…', 'win.find'],
            ['Find and Replace…', 'win.replace'],
            ['Find Next', 'win.find-next'],
            ['Find Previous', 'win.find-previous'],
            ['Find in Files…', 'win.find-in-files'],
        ]));
        menu.append_section(null, section([
            ['Trigger Completion', 'win.trigger-completion'],
            ['Go to Definition', 'win.go-to-definition'],
        ]));
        menu.append_section(null, section([
            ['Run / Stop', 'win.run'],
            ['Stop', 'win.stop'],
            ['Hot Reload', 'win.hot-reload'],
            ['Hot Restart', 'win.hot-restart'],
        ]));
        menu.append_section(null, section([
            ['Toggle Sidebar', 'win.toggle-sidebar'],
            ['Toggle Bottom Panel', 'win.toggle-panel'],
        ]));
        menu.append_section(null, section([
            ['Preferences', 'win.preferences'],
            ['Quit', 'win.quit'],
        ]));
        return new Gtk.MenuButton({
            icon_name: 'open-menu-symbolic',
            menu_model: menu,
            tooltip_text: 'Main menu',
        });
    }

    private _showPanel(name: string | null) {
        this._activePanel = name;
        if (name) {
            this._lastPanel = name;
            this._panelStack.set_visible_child_name(name);
            this._panelBox.set_visible(true);
            if (this._paned.get_position() >= this._paned.get_allocated_height() - 30) {
                this._paned.set_position(Math.max(200, this._paned.get_allocated_height() - 250));
            }
        } else {
            this._panelBox.set_visible(false);
        }
        this._syncingPanel = true;
        for (const [n, toggle] of this._panelToggles) toggle.set_active(n === name);
        this._syncingPanel = false;
    }

    private _appendPanel(name: string, text: string) {
        const buffer = this._panelBuffers.get(name);
        if (!buffer) return;
        const end = buffer.get_end_iter();
        buffer.insert(end, text.endsWith('\n') ? text : `${text}\n`, -1);
        this._panelScrollers.get(name)?.();
    }

    private _showPreferences() {
        const prefWin = new Adw.PreferencesWindow({
            title: 'Preferences',
            modal: true,
            transient_for: this,
            default_width: 800,
            default_height: 600,
        });

        const appearancePage = new Adw.PreferencesPage({
            title: 'Appearance',
            icon_name: 'preferences-desktop-appearance-symbolic'
        });

        const themeGroup = new Adw.PreferencesGroup({ title: 'Theme and Style' });
        const colorSchemeRow = new Adw.ActionRow({ title: 'Color Scheme' });

        const styleManager = Adw.StyleManager.get_default();
        const colorSchemeDropdown = new Gtk.DropDown({
            model: new Gtk.StringList({ strings: ['System Default', 'Force Light', 'Force Dark'] }),
            valign: Gtk.Align.CENTER,
            selected: (() => {
                const scheme = styleManager.get_color_scheme();
                if (scheme === Adw.ColorScheme.FORCE_LIGHT) return 1;
                if (scheme === Adw.ColorScheme.FORCE_DARK) return 2;
                return 0;
            })(),
        });

        colorSchemeDropdown.connect('notify::selected', () => {
            const sel = colorSchemeDropdown.get_selected();
            if (sel === 0) styleManager.set_color_scheme(Adw.ColorScheme.DEFAULT);
            else if (sel === 1) styleManager.set_color_scheme(Adw.ColorScheme.FORCE_LIGHT);
            else if (sel === 2) styleManager.set_color_scheme(Adw.ColorScheme.FORCE_DARK);
        });

        colorSchemeRow.add_suffix(colorSchemeDropdown);
        themeGroup.add(colorSchemeRow);
        appearancePage.add(themeGroup);

        const fontGroup = new Adw.PreferencesGroup({ title: 'Typography' });
        const fontRow = new Adw.ActionRow({ title: 'Editor Font Family', subtitle: 'Monospace (Default)' });
        fontGroup.add(fontRow);
        appearancePage.add(fontGroup);

        prefWin.add(appearancePage);

        const flutterPage = new Adw.PreferencesPage({
            title: 'Flutter and SDK',
            icon_name: 'applications-development-symbolic'
        });

        const sdkGroup = new Adw.PreferencesGroup({ title: 'SDK Paths' });
        const sdkRow = new Adw.ActionRow({
            title: 'Flutter SDK Path',
            subtitle: this._flutter ?? 'Not configured'
        });
        const chooseSdk = new Gtk.Button({ label: 'Browse…', valign: Gtk.Align.CENTER });
        chooseSdk.connect('clicked', () => {
            prefWin.close();
            this._pickFlutterSdk();
        });
        sdkRow.add_suffix(chooseSdk);
        sdkGroup.add(sdkRow);
        flutterPage.add(sdkGroup);

        const browserGroup = new Adw.PreferencesGroup({ title: 'Web and Browser Support' });
        const chromePathRow = new Adw.ActionRow({
            title: 'Chrome Executable Path',
            subtitle: loadConfig().chromePath ?? 'Default (System PATH / Flatpak wrapper)'
        });

        const chromeEntryBox = new Gtk.Box({ orientation: Gtk.Orientation.HORIZONTAL, spacing: 6, valign: Gtk.Align.CENTER });
        const chromeEntry = new Gtk.Entry({
            text: loadConfig().chromePath ?? '',
            placeholder_text: 'e.g. flatpak run com.google.Chrome or /usr/bin/chrome',
            hexpand: true,
            width_chars: 28
        });
        const saveChromeBtn = new Gtk.Button({ label: 'Save' });
        saveChromeBtn.connect('clicked', () => {
            const p = chromeEntry.get_text().trim();
            const cfg = loadConfig();
            cfg.chromePath = p || undefined;
            saveConfig(cfg);
            chromePathRow.set_subtitle(cfg.chromePath ?? 'Default (System PATH / Flatpak wrapper)');

            if (cfg.chromePath) {
                GLib.setenv('CHROME_EXECUTABLE', cfg.chromePath, true);
            } else {
                GLib.unsetenv('CHROME_EXECUTABLE');
            }
            void this._refreshDevices();
        });

        chromeEntryBox.append(chromeEntry);
        chromeEntryBox.append(saveChromeBtn);
        chromePathRow.add_suffix(chromeEntryBox);
        browserGroup.add(chromePathRow);
        flutterPage.add(browserGroup);

        const flutterBehaviorGroup = new Adw.PreferencesGroup({ title: 'Workflow and Automation' });
        const autoPubGetRow = new Adw.SwitchRow({
            title: 'Auto Run Pub Get',
            subtitle: 'Automatically run pub get when pubspec.yaml is modified or saved'
        });
        autoPubGetRow.set_active(true);
        flutterBehaviorGroup.add(autoPubGetRow);
        flutterPage.add(flutterBehaviorGroup);

        prefWin.add(flutterPage);

        const editorPage = new Adw.PreferencesPage({
            title: 'Editor',
            icon_name: 'text-x-generic-symbolic'
        });

        const displayGroup = new Adw.PreferencesGroup({ title: 'Display and Navigation' });
        const lineNumsRow = new Adw.SwitchRow({ title: 'Show Line Numbers', active: true });
        const highlightLineRow = new Adw.SwitchRow({ title: 'Highlight Current Line', active: true });
        const autoIndentRow = new Adw.SwitchRow({ title: 'Auto Indentation', active: true });

        displayGroup.add(lineNumsRow);
        displayGroup.add(highlightLineRow);
        displayGroup.add(autoIndentRow);
        editorPage.add(displayGroup);

        const formattingGroup = new Adw.PreferencesGroup({ title: 'Indentation and Spacing' });
        const spacesRow = new Adw.SwitchRow({ title: 'Insert Spaces Instead of Tabs', active: true });

        const tabWidthRow = new Adw.ActionRow({ title: 'Tab Width' });
        const tabWidthDropdown = new Gtk.DropDown({
            model: new Gtk.StringList({ strings: ['2 spaces', '4 spaces', '8 spaces'] }),
            valign: Gtk.Align.CENTER,
            selected: 0,
        });
        tabWidthRow.add_suffix(tabWidthDropdown);

        formattingGroup.add(spacesRow);
        formattingGroup.add(tabWidthRow);
        editorPage.add(formattingGroup);

        prefWin.add(editorPage);

        const workspacePage = new Adw.PreferencesPage({
            title: 'Workspace',
            icon_name: 'folder-symbolic'
        });

        const saveGroup = new Adw.PreferencesGroup({ title: 'Saving and Backups' });
        const autoSavePrefRow = new Adw.SwitchRow({
            title: 'Background Auto-Save',
            subtitle: 'Automatically save modified files every 5 seconds'
        });
        autoSavePrefRow.set_active(this._autoSaveEnabled);
        autoSavePrefRow.connect('notify::active', () => {
            if (autoSavePrefRow.get_active() !== this._autoSaveEnabled) {
                this._toggleAutoSave();
            }
        });
        saveGroup.add(autoSavePrefRow);
        workspacePage.add(saveGroup);

        prefWin.add(workspacePage);

        prefWin.present();
    }

    private _promptCreateItem(isDirectory: boolean) {
        if (!this._project) return;

        let targetDir = this._project;
        if (this._selectedItem) {
            targetDir = this._selectedItem.directory
                ? this._selectedItem.file
                : (this._selectedItem.file.get_parent() ?? this._project);
        }

        const entry = new Gtk.Entry({
            placeholder_text: isDirectory ? 'folder_name' : 'file_name.dart',
            activates_default: true,
        });

        const relPath = this._project.get_relative_path(targetDir) || '.';
        const dialog = new Adw.AlertDialog({
            heading: isDirectory ? 'New Folder' : 'New File',
            body: `Enter name for the new ${isDirectory ? 'folder' : 'file'} under: ${relPath}`,
        });
        dialog.set_extra_child(entry);
        dialog.add_response('cancel', 'Cancel');
        dialog.add_response('create', 'Create');
        dialog.set_response_appearance('create', Adw.ResponseAppearance.SUGGESTED);
        dialog.set_default_response('create');
        dialog.set_close_response('cancel');

        dialog.connect('response', (_d: Adw.AlertDialog, id: string) => {
            if (id !== 'create') return;
            const name = entry.get_text().trim();
            if (!name) return;
            try {
                const newFile = targetDir.get_child(name);
                if (isDirectory) {
                    newFile.make_directory_with_parents(null);
                    this._expandedFolders.add(newFile.get_uri());
                } else {
                    const parent = newFile.get_parent();
                    if (parent && !parent.query_exists(null)) {
                        parent.make_directory_with_parents(null);
                    }
                    const stream = newFile.replace(null, false, Gio.FileCreateFlags.REPLACE_DESTINATION, null);
                    stream.close(null);
                    this._openFile(newFile);
                }
                this._refreshGitStatuses();
                this._refreshTree();
            } catch (e) {
                console.error(`Could not create ${isDirectory ? 'folder' : 'file'}:`, e);
            }
        });
        dialog.present(this);
        entry.grab_focus();
    }

    private _promptDeleteItem(item: TreeItem) {
        const dialog = new Adw.AlertDialog({
            heading: `Delete ${item.directory ? 'Folder' : 'File'}?`,
            body: `Are you sure you want to delete "${item.label}"? This action cannot be undone.`,
        });
        dialog.add_response('cancel', 'Cancel');
        dialog.add_response('delete', 'Delete');
        dialog.set_response_appearance('delete', Adw.ResponseAppearance.DESTRUCTIVE);
        dialog.set_default_response('cancel');
        dialog.set_close_response('cancel');

        dialog.connect('response', (_d: Adw.AlertDialog, id: string) => {
            if (id !== 'delete') return;
            try {
                const tab = this._tabs.get(item.file.get_uri());
                if (tab) {
                    this._tabView.close_page(tab.page);
                }

                if (item.directory) {
                    this._deleteRecursively(item.file);
                } else {
                    item.file.delete(null);
                }
                this._selectedItem = null;
                this._refreshGitStatuses();
                this._refreshTree();
            } catch (e) {
                console.error(`Could not delete item:`, e);
            }
        });
        dialog.present(this);
    }

    private _deleteRecursively(dir: Gio.File) {
        const children = dir.enumerate_children('standard::name,standard::type', Gio.FileQueryInfoFlags.NONE, null);
        let info: Gio.FileInfo | null;
        while ((info = children.next_file(null)) !== null) {
            const child = dir.get_child(info.get_name());
            if (info.get_file_type() === Gio.FileType.DIRECTORY) {
                this._deleteRecursively(child);
            } else {
                const tab = this._tabs.get(child.get_uri());
                if (tab) this._tabView.close_page(tab.page);
                child.delete(null);
            }
        }
        dir.delete(null);
    }

    private _promptRenameItem(item: TreeItem) {
        const oldName = item.file.get_basename() ?? '';
        const entry = new Gtk.Entry({
            text: oldName,
            activates_default: true,
        });

        const dialog = new Adw.AlertDialog({
            heading: `Rename ${item.directory ? 'Folder' : 'File'}`,
            body: `Enter new name for "${oldName}":`,
        });
        dialog.set_extra_child(entry);
        dialog.add_response('cancel', 'Cancel');
        dialog.add_response('rename', 'Rename');
        dialog.set_response_appearance('rename', Adw.ResponseAppearance.SUGGESTED);
        dialog.set_default_response('rename');
        dialog.set_close_response('cancel');

        dialog.connect('response', (_d: Adw.AlertDialog, id: string) => {
            if (id !== 'rename') return;
            const newName = entry.get_text().trim();
            if (!newName || newName === oldName) return;

            try {
                const parent = item.file.get_parent();
                if (!parent) return;
                const newFile = parent.get_child(newName);

                const oldUri = item.file.get_uri();
                const tab = this._tabs.get(oldUri);

                if (tab) {
                    this._tabView.close_page(tab.page);
                }

                item.file.move(newFile, Gio.FileCopyFlags.NONE, null, null);

                if (tab) {
                    this._openFile(newFile);
                }

                this._selectedItem = null;
                this._refreshGitStatuses();
                this._refreshTree();
            } catch (e) {
                console.error('Could not rename item:', e);
            }
        });
        dialog.present(this);
        entry.grab_focus();
        
        const dotIdx = oldName.lastIndexOf('.');
        entry.select_region(0, dotIdx > 0 ? dotIdx : oldName.length);
    }

    private _applyScheme(buffer: GtkSource.Buffer) {
        const id = Adw.StyleManager.get_default().dark ? 'Adwaita-dark' : 'Adwaita';
        const scheme = GtkSource.StyleSchemeManager.get_default().get_scheme(id);
        if (scheme) buffer.set_style_scheme(scheme);
    }

    private _bufferText(buffer: GtkSource.Buffer): string {
        const [s, e] = buffer.get_bounds();
        return buffer.get_text(s, e, false);
    }

    private _scheduleDidChange(tab: EditorTab) {
        if (tab.debounce) GLib.source_remove(tab.debounce);
        tab.debounce = GLib.timeout_add(GLib.PRIORITY_DEFAULT, 300, () => {
            tab.debounce = 0;
            if (isDart(tab.file)) this._lsp?.didChange(tab.file.get_uri(), this._bufferText(tab.buffer));
            return GLib.SOURCE_REMOVE;
        });
    }

    private _setModified(tab: EditorTab, modified: boolean) {
        tab.modified = modified;
        tab.page.set_indicator_icon(modified ? MODIFIED_ICON : null);
    }

    private _createTab(file: Gio.File, text: string): EditorTab {
        const buffer = new GtkSource.Buffer();
        const lang = GtkSource.LanguageManager.get_default()
            .guess_language(file.get_basename(), null);
        buffer.set_language(lang);
        buffer.set_highlight_syntax(true);
        this._applyScheme(buffer);
        buffer.begin_irreversible_action();
        buffer.set_text(text, -1);
        buffer.end_irreversible_action();

        const view = new IndentGuideView({
            buffer,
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
        const spaceDrawer = view.get_space_drawer();
        spaceDrawer.set_enable_matrix(false);

        const scroll = new Gtk.ScrolledWindow({ child: view, vexpand: true, hexpand: true });

        const page = this._tabView.append(scroll);
        page.set_title(file.get_basename() ?? '');
        page.set_tooltip(file.get_path() ?? '');

        const tab: EditorTab = { file, buffer, view, page, modified: false, debounce: 0, intellisense: null };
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
                openLocation: (u, line, ch) => this._openLocation(u, line, ch),
                applyWorkspaceEdit: (edit) => this.applyWorkspaceEdit(edit),
            });
        }
        this._syncSelection();

        buffer.connect('changed', () => {
            if (!tab.modified) this._setModified(tab, true);
            this._scheduleDidChange(tab);
        });
        return tab;
    }

    private _forgetTab(tab: EditorTab) {
        if (tab.debounce) GLib.source_remove(tab.debounce);
        tab.debounce = 0;
        tab.intellisense?.dispose();
        tab.intellisense = null;
        if (isDart(tab.file)) this._lsp?.didClose(tab.file.get_uri());
        this._tabs.delete(tab.file.get_uri());
        this._pageTabs.delete(tab.page);
    }

    applyWorkspaceEdit(edit: any) {
        if (!edit) return;
        if (edit.changes) {
            for (const [uri, edits] of Object.entries(edit.changes)) {
                const file = Gio.File.new_for_uri(uri);
                const tab = this._tabs.get(uri);
                if (tab) {
                    this._applyEditsToTab(tab, edits as any[]);
                } else {
                    try {
                        this._openFile(file);
                        const openedTab = this._tabs.get(uri);
                        if (openedTab) {
                            this._applyEditsToTab(openedTab, edits as any[]);
                        }
                    } catch (e) {
                        console.error('Failed to apply workspace edit to file:', e);
                    }
                }
            }
        }
        if (edit.documentChanges) {
            for (const change of edit.documentChanges) {
                if ('textDocument' in change && 'edits' in change) {
                    const uri = change.textDocument.uri;
                    const tab = this._tabs.get(uri);
                    if (tab) {
                        this._applyEditsToTab(tab, change.edits);
                    }
                }
            }
        }
    }

    private _applyEditsToTab(tab: EditorTab, edits: any[]) {
        const sorted = [...edits].sort((a, b) =>
            b.range.start.line - a.range.start.line ||
            b.range.start.character - a.range.start.character);
        tab.buffer.begin_user_action();
        try {
            for (const edit of sorted) {
                const s = iterAtLsp(tab.buffer, edit.range.start);
                const e = iterAtLsp(tab.buffer, edit.range.end);
                tab.buffer.delete(s, e);
                tab.buffer.insert(s, edit.newText, -1);
            }
        } finally {
            tab.buffer.end_user_action();
        }
    }

    private _syncSelection() {
        const page = this._tabView.get_selected_page();
        const tab = (page ? this._pageTabs.get(page) : null) ?? null;
        this._currentTab = tab;
        this._currentUri = tab && isDart(tab.file) ? tab.file.get_uri() : null;
        this._stack.set_visible_child_name(tab ? 'editor' : 'editor');
        this._tabBar.set_visible(this._tabView.get_n_pages() > 0);
        this._actions.get('close-tab')?.set_enabled(tab !== null);
        this._actions.get('trigger-completion')?.set_enabled(tab?.intellisense != null);
        this._actions.get('go-to-definition')?.set_enabled(tab?.intellisense != null);
        for (const name of ['find', 'replace', 'find-next', 'find-previous'])
            this._actions.get(name)?.set_enabled(tab !== null);
        this._attachFindContext(tab);
        this.set_title(tab ? `${tab.file.get_basename() ?? ''} — Fide` : 'Fide');
        if (tab) tab.view.grab_focus();
    }

    private _flushDidChange(tab: EditorTab) {
        if (!tab.debounce) return;
        GLib.source_remove(tab.debounce);
        tab.debounce = 0;
        if (isDart(tab.file)) this._lsp?.didChange(tab.file.get_uri(), this._bufferText(tab.buffer));
    }

    private _openLocation(uri: string, line: number, character: number) {
        try {
            const file = Gio.File.new_for_uri(uri);
            if (!file.query_exists(null)) return;
            this._openFile(file);
            const tab = this._tabs.get(file.get_uri());
            if (!tab) return;
            tab.buffer.place_cursor(iterAtLsp(tab.buffer, { line, character }));
            tab.view.scroll_to_mark(tab.buffer.get_insert(), 0.1, true, 0, 0.3);
            tab.view.grab_focus();
        } catch (e) {
            console.error('Could not open location:', e);
        }
    }

    private _selectTab(tab: EditorTab) {
        this._tabView.set_selected_page(tab.page);
    }

    _loadFolder(folder: Gio.File) {
        this._project = folder;
        this._setProjectActions(true);

        const basename = folder.get_basename() ?? 'Fide';
        this._projectTitleBtn.set_label(basename);
        this._updateProjectTitleMenu();

        const path = folder.get_path();
        if (path) {
            const history = loadHistory().filter(p => p !== path);
            history.unshift(path);
            saveHistory(history.slice(0, 20));
        }

        this._expandedFolders.clear();
        this._treeItems = buildVisibleTree(folder, this._showHidden, this._expandedFolders);
        this._refreshGitStatuses();

        if (path) {
            const allStates = loadAllStates();
            const state = allStates[path];
            if (state) {
                if (state.lastIndexed) {
                    this._lastIndexedTime = state.lastIndexed;
                    this._updateStatusPopover();
                }
                if (Array.isArray(state.expandedFolders)) {
                    for (const rel of state.expandedFolders) {
                        const folderFile = folder.get_child(rel);
                        if (folderFile.query_exists(null)) {
                            this._expandedFolders.add(folderFile.get_uri());
                        }
                    }
                }
            }
        }

        this._renderTree();
        this._syncSelection();

        if (path) {
            const allStates = loadAllStates();
            const state = allStates[path];
            if (state && Array.isArray(state.openFiles)) {
                let activeTabToSelect: EditorTab | null = null;
                for (const uri of state.openFiles) {
                    try {
                        const file = Gio.File.new_for_uri(uri);
                        if (file.query_exists(null)) {
                            this._openFile(file);
                            const tab = this._tabs.get(uri);
                            if (tab && state.cursors && state.cursors[uri]) {
                                const pos = state.cursors[uri];
                                const iter = iterAtLsp(tab.buffer, { line: pos.line, character: pos.character });
                                tab.buffer.place_cursor(iter);
                                tab.view.scroll_to_mark(tab.buffer.get_insert(), 0.1, true, 0, 0.3);
                            }
                            if (uri === state.activeUri) {
                                activeTabToSelect = tab ?? null;
                            }
                        }
                    } catch (e) {
                        console.error('Could not restore file:', uri, e);
                    }
                }
                if (activeTabToSelect) {
                    this._selectTab(activeTabToSelect);
                }
            }
        }

        GLib.idle_add(GLib.PRIORITY_DEFAULT_IDLE, () => {
            if (this._project !== folder) return GLib.SOURCE_REMOVE;

            let runFolder = folder;
            try {
                const examplePubspec = folder.get_child('example').get_child('pubspec.yaml');
                if (examplePubspec.query_exists(null)) {
                    runFolder = folder.get_child('example');
                }
            } catch (e) {
                console.error('Could not detect example subfolder:', e);
            }
            this._runProject = runFolder;

            if (this._terminalWidget && path) {
                try {
                    const shell = GLib.getenv('SHELL') || 'bash';
                    (this._terminalWidget as any).spawn_sync(
                        Vte.PtyFlags.DEFAULT,
                        this._runProject?.get_path() ?? path,
                        [shell],
                        [],
                        GLib.SpawnFlags.SEARCH_PATH,
                        null,
                        null
                    );
                } catch (e) {
                    console.error('Could not start terminal shell:', e);
                }
            }

            this._treeItems = buildVisibleTree(folder, this._showHidden, this._expandedFolders);
            this._refreshGitStatuses();
            this._renderTree();
            this._syncSelection();

            this._statusMenuBtn.set_label('Indexing…');
            this._statusMenuBtn.set_visible(true);
            this._updateStatusPopover();

            const dartPath = findDart();
            if (!dartPath) {
                console.error('ERROR: Could not find Dart SDK executable!');
                this._statusMenuBtn.set_label('SDK Error');
                this._updateStatusPopover();
                return GLib.SOURCE_REMOVE;
            }

            const lsp = new LspClient(
                [dartPath, 'language-server', '--protocol=lsp'], folder.get_uri());

            lsp.onServerExit(() => {
                console.warn('Dart LSP process exited unexpectedly.');
                if (this._statusMenuBtn.get_label() === 'Indexing…') {
                    this._statusMenuBtn.set_label('LSP Error');
                    this._updateStatusPopover();
                }
            });

            let firstDiagnosticReceived = false;
            lsp.onNotification('textDocument/publishDiagnostics', p => {
                if (!firstDiagnosticReceived) {
                    firstDiagnosticReceived = true;
                    this._statusMenuBtn.set_label('Indexed');
                    this._lastIndexedTime = new Date().toLocaleString();
                    this._updateStatusPopover();
                }

                this._fileDiagnostics.set(p.uri, p.diagnostics);
                const tab = this._tabs.get(p.uri);
                if (tab) {
                    applyDiagnostics(tab.buffer, p.diagnostics);
                }
                this._updateProblemsPanel();
            });

            this._lsp = lsp;
            lsp.start().catch(e => {
                console.error('LSP failed to start:', e);
                this._statusMenuBtn.set_label('LSP Error');
                this._updateStatusPopover();
            });
            void this._refreshDevices();

            return GLib.SOURCE_REMOVE;
        });
    }

    private _buildFindBar(): Gtk.Widget {
        this._findEntry = new Gtk.SearchEntry({ hexpand: true, placeholder_text: 'Find' });
        this._findEntry.connect('search-changed', () => {
            this._findSettings.set_search_text(this._findEntry.get_text() || null);
            this._findStep(1, true);
        });
        this._findEntry.connect('activate', () => this._findStep(1));
        this._findEntry.connect('next-match', () => this._findStep(1));
        this._findEntry.connect('previous-match', () => this._findStep(-1));
        this._findEntry.connect('stop-search', () => this._closeFind());

        const linked = (...widgets: Gtk.Widget[]) => {
            const box = new Gtk.Box({ orientation: Gtk.Orientation.HORIZONTAL });
            box.add_css_class('linked');
            for (const w of widgets) box.append(w);
            return box;
        };
        const prev = new Gtk.Button({ icon_name: 'go-up-symbolic', tooltip_text: 'Previous match (Shift+F3)' });
        prev.connect('clicked', () => this._findStep(-1));
        const next = new Gtk.Button({ icon_name: 'go-down-symbolic', tooltip_text: 'Next match (F3)' });
        next.connect('clicked', () => this._findStep(1));

        const toggle = (label: string, tip: string, apply: (on: boolean) => void) => {
            const b = new Gtk.ToggleButton({ label, tooltip_text: tip });
            b.connect('toggled', () => {
                apply(b.get_active());
                this._findStep(1, true);
            });
            return b;
        };
        const options = linked(
            toggle('Aa', 'Match case', on => this._findSettings.set_case_sensitive(on)),
            toggle('ab', 'Whole word', on => this._findSettings.set_at_word_boundaries(on)),
            toggle('.*', 'Regular expression', on => this._findSettings.set_regex_enabled(on)),
        );

        this._findCount = new Gtk.Label({ width_chars: 10, xalign: 1 });
        this._findCount.add_css_class('dim-label');
        const close = new Gtk.Button({ icon_name: 'window-close-symbolic', tooltip_text: 'Close (Esc)' });
        close.add_css_class('flat');
        close.connect('clicked', () => this._closeFind());

        const row1 = new Gtk.Box({ orientation: Gtk.Orientation.HORIZONTAL, spacing: 6 });
        row1.append(this._findEntry);
        row1.append(this._findCount);
        row1.append(linked(prev, next));
        row1.append(options);
        row1.append(close);

        this._editReplaceEntry = new Gtk.Entry({ hexpand: true, placeholder_text: 'Replace' });
        this._editReplaceEntry.connect('activate', () => this._replaceCurrent());
        const replaceBtn = new Gtk.Button({ label: 'Replace' });
        replaceBtn.connect('clicked', () => this._replaceCurrent());
        const replaceAllBtn = new Gtk.Button({ label: 'Replace All' });
        replaceAllBtn.connect('clicked', () => this._replaceAllInEditor());
        this._replaceRow = new Gtk.Box({ orientation: Gtk.Orientation.HORIZONTAL, spacing: 6, visible: false });
        this._replaceRow.append(this._editReplaceEntry);
        this._replaceRow.append(replaceBtn);
        this._replaceRow.append(replaceAllBtn);

        const bar = new Gtk.Box({
            orientation: Gtk.Orientation.VERTICAL, spacing: 6,
            margin_top: 6, margin_bottom: 6, margin_start: 8, margin_end: 8,
        });
        bar.append(row1);
        bar.append(this._replaceRow);
        const outer = new Gtk.Box({ orientation: Gtk.Orientation.VERTICAL });
        outer.append(bar);
        outer.append(new Gtk.Separator());

        this._findRevealer = new Gtk.Revealer({
            transition_type: Gtk.RevealerTransitionType.SLIDE_DOWN,
            reveal_child: false,
            child: outer,
        });
        return this._findRevealer;
    }

    private _attachFindContext(tab: EditorTab | null) {
        if (tab === this._findTab) return;
        this._findContext?.set_highlight(false);
        this._findContext = null;
        this._findTab = tab;
        if (!tab) return;
        const ctx = new GtkSource.SearchContext({ buffer: tab.buffer, settings: this._findSettings });
        ctx.set_highlight(this._findRevealer.get_reveal_child());
        ctx.connect('notify::occurrences-count', () => this._updateFindCount());
        this._findContext = ctx;
        this._updateFindCount();
    }

    private _openFind(replace: boolean) {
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

    private _closeFind() {
        this._findRevealer.set_reveal_child(false);
        this._findContext?.set_highlight(false);
        this._currentTab?.view.grab_focus();
    }

    private _searchFrom(ctx: GtkSource.SearchContext, iter: Gtk.TextIter, dir: 1 | -1): [Gtk.TextIter, Gtk.TextIter] | null {
        const c = ctx as any;
        const fn = dir > 0 ? (c.forward2 ?? c.forward) : (c.backward2 ?? c.backward);
        const r = fn.call(c, iter);
        return Array.isArray(r) && r[0] ? [r[1], r[2]] : null;
    }

    private _findStep(dir: 1 | -1, keep = false) {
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
        let from: Gtk.TextIter;
        if (dir > 0) from = has ? (keep ? selStart : selEnd) : cursor;
        else from = has ? selStart : cursor;

        const m = this._searchFrom(ctx, from, dir);
        if (m) {
            buf.select_range(m[1], m[0]);
            tab.view.scroll_to_mark(buf.get_insert(), 0.15, true, 0.5, 0.5);
        }
        this._updateFindCount();
    }

    private _updateFindCount() {
        const ctx = this._findContext;
        const tab = this._currentTab;
        if (!ctx || !tab || !this._findSettings.get_search_text()) {
            this._findCount.set_label('');
            this._findEntry.remove_css_class('error');
            return;
        }
        if (ctx.get_regex_error()) {
            this._findEntry.add_css_class('error');
            this._findCount.set_label('Invalid regex');
            return;
        }
        this._findEntry.remove_css_class('error');
        const total = ctx.get_occurrences_count();
        if (total < 0) {
            this._findCount.set_label('…');
        } else if (total === 0) {
            this._findCount.set_label('No results');
            this._findEntry.add_css_class('error');
        } else {
            const [has, s, e] = tab.buffer.get_selection_bounds();
            const pos = has ? ctx.get_occurrence_position(s, e) : -1;
            this._findCount.set_label(pos > 0 ? `${pos} of ${total}` : `${total} found`);
        }
    }

    private _replaceCurrent() {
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
            console.error('Replace failed:', e);
            return;
        }
        this._findStep(1);
    }

    private _replaceAllInEditor() {
        const ctx = this._findContext;
        if (!ctx || !this._findSettings.get_search_text()) return;
        try {
            const n = ctx.replace_all(this._editReplaceEntry.get_text(), -1);
            this._findCount.set_label(`${n} replaced`);
        } catch (e) {
            console.error('Replace all failed:', e);
        }
    }

    private _openSearchPanel() {
        if (!this._project) return;
        const currentShow = this._rightSplit.get_show_sidebar();
        this._rightSplit.set_show_sidebar(!currentShow);

        if (!currentShow) {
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
    }

    private _buildSearchPanel(): Gtk.Widget {
        this._searchEntry = new Gtk.SearchEntry({ hexpand: true, placeholder_text: 'Search in files' });
        this._searchEntry.connect('search-changed', () => this._runSearch());
        this._searchEntry.connect('activate', () => this._runSearch());

        const toggle = (label: string, tip: string) => {
            const b = new Gtk.ToggleButton({ label, tooltip_text: tip });
            b.connect('toggled', () => this._runSearch());
            return b;
        };
        this._searchCase = toggle('Aa', 'Match case');
        this._searchWord = toggle('ab', 'Whole word');
        this._searchRegex = toggle('.*', 'Regular expression');
        const options = new Gtk.Box({ orientation: Gtk.Orientation.HORIZONTAL, halign: Gtk.Align.START });
        options.add_css_class('linked');
        options.append(this._searchCase);
        options.append(this._searchWord);
        options.append(this._searchRegex);

        this._searchReplaceEntry = new Gtk.Entry({ hexpand: true, placeholder_text: 'Replace with' });
        this._replaceAllButton = new Gtk.Button({
            icon_name: 'edit-find-replace-symbolic',
            tooltip_text: 'Replace all in files',
            sensitive: false,
        });
        this._replaceAllButton.connect('clicked', () => this._confirmReplaceInFiles());
        const replaceRow = new Gtk.Box({ orientation: Gtk.Orientation.HORIZONTAL, spacing: 6 });
        replaceRow.append(this._searchReplaceEntry);
        replaceRow.append(this._replaceAllButton);

        this._searchStatus = new Gtk.Label({ xalign: 0, ellipsize: Pango.EllipsizeMode.END });
        this._searchStatus.add_css_class('dim-label');
        this._searchStatus.add_css_class('caption');

        this._searchList = new Gtk.ListBox({ selection_mode: Gtk.SelectionMode.SINGLE });
        this._searchList.add_css_class('navigation-sidebar');
        this._searchList.connect('row-activated', (_l, row: Gtk.ListBoxRow) => {
            const hit = this._searchHits.get(row);
            if (hit) this._openMatch(hit);
        });
        const results = new Gtk.ScrolledWindow({
            child: this._searchList,
            vexpand: true,
            hscrollbar_policy: Gtk.PolicyType.NEVER,
        });

        const box = new Gtk.Box({
            orientation: Gtk.Orientation.VERTICAL, spacing: 6,
            margin_top: 8, margin_start: 8, margin_end: 8,
        });
        box.append(this._searchEntry);
        box.append(options);
        box.append(replaceRow);
        box.append(this._searchStatus);
        box.append(results);
        return box;
    }

    private _searchRegExp(forReplace: boolean): RegExp | null {
        const query = this._searchEntry.get_text();
        if (!query) return null;
        let src = this._searchRegex.get_active() ? query : query.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
        if (this._searchWord.get_active()) src = `\\b(?:${src})\\b`;
        try {
            return new RegExp(src, 'g' + (this._searchCase.get_active() ? '' : 'i') + (forReplace ? 'm' : ''));
        } catch {
            return null;
        }
    }

    private _readText(file: Gio.File): string | null {
        const open = this._tabs.get(file.get_uri());
        if (open) return this._bufferText(open.buffer);
        try {
            const info = file.query_info('standard::size', Gio.FileQueryInfoFlags.NONE, null);
            if (info.get_size() > 2_000_000) return null;
            const [, bytes] = file.load_contents(null);
            const text = new TextDecoder().decode(bytes);
            return text.includes('\0') ? null : text;
        } catch {
            return null;
        }
    }

    private _clearSearchResults() {
        let child: Gtk.Widget | null;
        while ((child = this._searchList.get_first_child()) !== null) this._searchList.remove(child);
        this._searchHits.clear();
        this._hitFiles.clear();
        this._hitTotal = 0;
        this._replaceAllButton.set_sensitive(false);
    }

    private _runSearch() {
        const token = ++this._searchToken;
        this._clearSearchResults();
        this._searchEntry.remove_css_class('error');
        if (!this._project || !this._searchEntry.get_text()) {
            this._searchStatus.set_label('');
            return;
        }
        const re = this._searchRegExp(false);
        if (!re) {
            this._searchEntry.add_css_class('error');
            this._searchStatus.set_label('Invalid regular expression');
            return;
        }

        const LIMIT = 2000;
        const allFilesList = collectProjectFilesSafe(this._project, this._showHidden);
        const files = allFilesList.filter(i => !i.directory).map(i => i.file);
        let index = 0;
        let filesWithHits = 0;
        const status = (done: boolean) => {
            const where = `${filesWithHits} file${filesWithHits === 1 ? '' : 's'}`;
            const suffix = this._hitTotal >= LIMIT ? ' (limit reached)' : (done ? '' : '…');
            this._searchStatus.set_label(
                this._hitTotal === 0 && done ? 'No results'
                    : `${this._hitTotal} result${this._hitTotal === 1 ? '' : 's'} in ${where}${suffix}`);
        };

        GLib.idle_add(GLib.PRIORITY_DEFAULT_IDLE, () => {
            if (token !== this._searchToken) return GLib.SOURCE_REMOVE;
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
                return GLib.SOURCE_REMOVE;
            }
            return GLib.SOURCE_CONTINUE;
        });
    }

    private _searchFile(file: Gio.File, re: RegExp): SearchHit[] {
        const text = this._readText(file);
        if (text === null) return [];
        const hits: SearchHit[] = [];
        const lines = text.split(/\r?\n/);
        for (let i = 0; i < lines.length && hits.length < 200; i++) {
            re.lastIndex = 0;
            let m: RegExpExecArray | null;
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

    private _appendHits(file: Gio.File, hits: SearchHit[]) {
        this._hitFiles.set(file.get_uri(), file);
        this._hitTotal += hits.length;

        const path = this._project?.get_relative_path(file) ?? file.get_basename() ?? '';
        const header = new Gtk.Box({ spacing: 6, margin_top: 4, margin_bottom: 2, margin_start: 6, margin_end: 6 });
        header.append(new Gtk.Image({ icon_name: 'text-x-generic-symbolic' }));
        const name = new Gtk.Label({
            label: path, tooltip_text: path, xalign: 0, hexpand: true,
            ellipsize: Pango.EllipsizeMode.MIDDLE,
        });
        name.add_css_class('heading');
        header.append(name);
        const count = new Gtk.Label({ label: String(hits.length) });
        count.add_css_class('dim-label');
        header.append(count);
        this._searchList.append(new Gtk.ListBoxRow({ child: header, activatable: false, selectable: false }));

        for (const hit of hits) {
            const box = new Gtk.Box({ spacing: 8, margin_top: 2, margin_bottom: 2, margin_start: 16, margin_end: 6 });
            const num = new Gtk.Label({ label: String(hit.line + 1), width_chars: 4, xalign: 1 });
            num.add_css_class('dim-label');
            num.add_css_class('monospace');
            box.append(num);
            box.append(new Gtk.Label({
                use_markup: true, label: this._hitMarkup(hit), xalign: 0, hexpand: true,
                ellipsize: Pango.EllipsizeMode.END,
            }));
            const row = new Gtk.ListBoxRow({ child: box });
            this._searchHits.set(row, hit);
            this._searchList.append(row);
        }
    }

    private _hitMarkup(hit: SearchHit): string {
        const esc = (t: string) => GLib.markup_escape_text(t, -1);
        const lead = hit.text.length - hit.text.trimStart().length;
        const start = Math.max(lead, hit.col - 24);
        const before = hit.text.slice(start, hit.col);
        const match = hit.text.slice(hit.col, hit.col + hit.len);
        const after = hit.text.slice(hit.col + hit.len, hit.col + hit.len + 120);
        return `${start > lead ? '…' : ''}${esc(before)}<b>${esc(match)}</b>${esc(after)}`;
    }

    private _openMatch(hit: SearchHit) {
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
            console.error('Could not open match:', e);
        }
    }

    private _confirmReplaceInFiles() {
        if (this._hitTotal === 0 || !this._searchRegExp(true)) return;
        const files = this._hitFiles.size;
        const dialog = new Adw.AlertDialog({
            heading: 'Replace in Files?',
            body: `Replace ${this._hitTotal} match${this._hitTotal === 1 ? '' : 'es'} in ` +
                `${files} file${files === 1 ? '' : 's'}. Open files stay unsaved so you can undo; ` +
                `files that are not open are changed on disk.`,
        });
        dialog.add_response('cancel', 'Cancel');
        dialog.add_response('replace', 'Replace All');
        dialog.set_response_appearance('replace', Adw.ResponseAppearance.DESTRUCTIVE);
        dialog.set_default_response('cancel');
        dialog.set_close_response('cancel');
        dialog.connect('response', (_d: Adw.AlertDialog, id: string) => {
            if (id === 'replace') this._replaceInFiles();
        });
        dialog.present(this);
    }

    private _replaceInFiles() {
        const re = this._searchRegExp(true);
        if (!re) return;
        const replacement = this._searchReplaceEntry.get_text();
        const regexMode = this._searchRegex.get_active();
        const apply = (text: string) =>
            text.replace(re, regexMode ? replacement : () => replacement);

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
                    const stream = file.replace(null, false, Gio.FileCreateFlags.REPLACE_DESTINATION, null);
                    const encoder = new TextEncoder().encode(after);
                    stream.write_all(encoder, null);
                    stream.close(null);
                }
            } catch (e) {
                console.error(`Could not replace in ${file.get_path()}:`, e);
            }
        }
        this._runSearch();
    }

    private _refreshTree() {
        if (!this._project) return;
        this._treeItems = buildVisibleTree(this._project, this._showHidden, this._expandedFolders);
        this._refreshGitStatuses();
        this._renderTree();
    }

    private _renderTree() {
        if (!this._project) return;

        if (this._activeContextMenuPopover) {
            this._activeContextMenuPopover.popdown();
            this._activeContextMenuPopover = null;
        }

        if (!this._fileSearchQuery) {
            this._treeItems = buildVisibleTree(this._project, this._showHidden, this._expandedFolders);
        }

        let row: Gtk.Widget | null;
        while ((row = this._list.get_first_child()) !== null) this._list.remove(row);
        this._items.clear();

        const query = this._fileSearchQuery;
        let visible: TreeItem[] = [];

        if (query) {
            const allFilesList = collectProjectFilesSafe(this._project, this._showHidden);
            const matchingUris = new Set<string>();
            const ancestorUris = new Set<string>();

            for (const item of allFilesList) {
                if (item.label.toLowerCase().includes(query)) {
                    matchingUris.add(item.path);
                    let parentFile = item.file.get_parent();
                    while (parentFile && this._project && parentFile.has_prefix(this._project)) {
                        ancestorUris.add(parentFile.get_uri());
                        parentFile = parentFile.get_parent();
                    }
                }
            }

            for (const item of allFilesList) {
                if (matchingUris.has(item.path) || ancestorUris.has(item.path)) {
                    visible.push(item);
                }
            }
        } else {
            visible = this._treeItems;
        }

        let selectedRowToSet: Gtk.ListBoxRow | null = null;

        for (const item of visible) {
            let iconName = 'document-open-recent-symbolic';
            let arrowIconName: string | null = null;

            if (item.directory) {
                const isExpanded = query ? true : this._expandedFolders.has(item.path);
                iconName = isExpanded ? 'folder-open-symbolic' : 'folder-symbolic';
                arrowIconName = isExpanded ? 'pan-down-symbolic' : 'pan-end-symbolic';
            } else {
                iconName = this._fileIcon(item);
            }

            const themedIcon = Gio.ThemedIcon.new_from_names([
                iconName,
                'text-x-generic-symbolic',
                'document-open-symbolic',
            ]);

            const icon = Gtk.Image.new_from_gicon(themedIcon);

            const label = new Gtk.Label({
                label: item.label,
                tooltip_text: item.label,
                ellipsize: Pango.EllipsizeMode.END,
                xalign: 0,
                hexpand: true,
                margin_top: 4,
                margin_bottom: 4,
            });

            const relPath = this._project ? this._project.get_relative_path(item.file) : null;
            const gitStatus = relPath ? this._gitStatuses.get(relPath) : null;
            let statusBadgeLabel: string | null = null;
            let badgeCssClass = '';

            if (gitStatus) {
                if (gitStatus.includes('M')) {
                    statusBadgeLabel = 'M';
                    badgeCssClass = 'git-modified';
                } else if (gitStatus.includes('A') || gitStatus.includes('?')) {
                    statusBadgeLabel = 'U';
                    badgeCssClass = 'git-untracked';
                } else if (gitStatus.includes('D')) {
                    statusBadgeLabel = 'D';
                    badgeCssClass = 'git-modified';
                }
            }

            const content = new Gtk.Box({
                spacing: 7,
                margin_start: 8 + item.depth * 14,
                margin_end: 8,
            });

            if (item.directory && arrowIconName) {
                content.append(new Gtk.Image({ icon_name: arrowIconName }));
            } else {
                const spacer = new Gtk.Box({ width_request: 16 });
                content.append(spacer);
            }

            content.append(icon);
            content.append(label);

            if (statusBadgeLabel) {
                const badge = new Gtk.Label({ label: statusBadgeLabel });
                if (badgeCssClass) badge.add_css_class(badgeCssClass);
                content.append(badge);
            }

            const listRow = new Gtk.ListBoxRow({ child: content, activatable: true, selectable: true });

            const clickGesture = new Gtk.GestureClick({ button: 3 });
            clickGesture.connect('pressed', (_gesture, _nPress, x, y) => {
                this._list.select_row(listRow);
                this._selectedItem = item;
                this._showContextMenu(listRow, x, y, item);
            });
            listRow.add_controller(clickGesture);

            this._items.set(listRow, item);
            this._list.append(listRow);

            if (this._selectedItem && this._selectedItem.path === item.path) {
                selectedRowToSet = listRow;
            }
        }

        if (selectedRowToSet) {
            this._list.select_row(selectedRowToSet);
        }
    }

    private _showContextMenu(row: Gtk.ListBoxRow, x: number, y: number, _item: TreeItem) {
        if (this._activeContextMenuPopover) {
            this._activeContextMenuPopover.popdown();
            this._activeContextMenuPopover = null;
        }

        const menu = new Gio.Menu();
        menu.append('New File…', 'win.new-file');
        menu.append('New Folder…', 'win.new-folder');
        menu.append('Rename…', 'win.rename-item');
        menu.append('Delete…', 'win.delete-item');

        const popover = new Gtk.PopoverMenu({ menu_model: menu });
        popover.set_parent(row);
        this._activeContextMenuPopover = popover;

        popover.connect('closed', () => {
            if (this._activeContextMenuPopover === popover) {
                this._activeContextMenuPopover = null;
            }
        });

        const rect = new Gdk.Rectangle({ x: Math.floor(x), y: Math.floor(y), width: 1, height: 1 });
        popover.set_pointing_to(rect);
        popover.popup();
    }

    private _fileIcon(item: TreeItem): string {
        if (item.directory) {
            const name = item.label.toLowerCase();
            switch (name) {
                case 'lib': return 'folder-development-symbolic';
                case 'test': return 'test-tube-symbolic';
                case 'assets':
                case 'images': return 'folder-images-symbolic';
                case 'android': return 'android-symbolic';
                case 'ios': return 'phone-symbolic';
                case 'linux':
                case 'windows':
                case 'macos': return 'computer-symbolic';
                case 'web': return 'text-html-symbolic';
                default: return 'folder-symbolic';
            }
        }

        const ext = extensionOf(item.label);
        switch (ext) {
            case 'dart': return 'text-x-script-symbolic';
            case 'js':
            case 'ts':
            case 'mjs': return 'text-x-javascript-symbolic';
            case 'json': return 'application-x-addon-symbolic';
            case 'yaml':
            case 'yml': return 'text-x-generic-template-symbolic';
            case 'md': return 'text-markdown-symbolic';
            case 'png':
            case 'jpg':
            case 'jpeg':
            case 'svg':
            case 'webp': return 'image-x-generic-symbolic';
            case 'lock': return 'changes-prevent-symbolic';
            default: return 'text-x-generic-symbolic';
        }
    }

    private _openFile(file: Gio.File) {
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

    private _saveFile() {
        if (this._currentTab) this._saveTab(this._currentTab);
    }

    private _saveAll() {
        for (const tab of this._tabs.values())
            if (tab.modified) this._saveTab(tab);
    }

    private _saveTab(tab: EditorTab, isManual = false) {
        try {
            const stream = tab.file.replace(null, false, Gio.FileCreateFlags.REPLACE_DESTINATION, null);
            const bytes = new TextEncoder().encode(this._bufferText(tab.buffer));
            stream.write_all(bytes, null);
            stream.close(null);
            this._setModified(tab, false);
            this._refreshGitStatuses();
            this._renderTree();

            if (isDart(tab.file) && isManual) {
                this._reloadAfterSave();
            }
        } catch (e) {
            console.error('Could not save file:', e);
        }
    }

    private _pickFlutterSdk() {
        const dialog = new Gtk.FileDialog({ title: 'Choose Flutter SDK folder' });
        dialog.select_folder(this, null, (d, res) => {
            try {
                const folder = (d as Gtk.FileDialog).select_folder_finish(res);
                if (!folder) return;
                const flutter = flutterFromSdk(folder.get_path() ?? '');
                if (!flutter) {
                    console.error('Selected folder does not contain an executable Flutter SDK.');
                    return;
                }
                this._flutter = flutter;
                saveConfiguredFlutter(flutter);
                void this._refreshDevices();
            } catch (e) {
                if (!(e instanceof GLib.Error && e.matches(Gtk.DialogError, Gtk.DialogError.DISMISSED)))
                    console.error('Could not choose Flutter SDK:', e);
            }
        });
    }

    private async _refreshDevices() {
        if (!this._flutter) {
            this._pickFlutterSdk();
            return;
        }
        const config = loadConfig();
        if (config.chromePath) {
            if (config.chromePath.includes('.') && !config.chromePath.startsWith('/')) {
                GLib.setenv('CHROME_EXECUTABLE', 'flatpak', true);
            } else {
                GLib.setenv('CHROME_EXECUTABLE', config.chromePath, true);
            }
        } else {
            GLib.unsetenv('CHROME_EXECUTABLE');
        }
        try {
            const activeRunningIds = new Set<string>();
            const map = new Map<string, { id: string; name: string; running: boolean; isEmulator: boolean }>();

            try {
                const [, devStdout] = GLib.spawn_command_line_sync(`${this._flutter} devices --machine`);
                if (devStdout) {
                    const text = new TextDecoder().decode(devStdout);
                    const connectedDevices = JSON.parse(text || '[]') as Array<{ id: string; name: string; category?: string; platformType?: string }>;
                    for (const d of connectedDevices) {
                        activeRunningIds.add(d.id);
                        const name = d.name || d.id;
                        map.set(d.id, {
                            id: d.id,
                            name: name,
                            running: true,
                            isEmulator: d.category === 'mobile' || d.platformType?.includes('android') || d.id.includes('emulator') || d.id.includes('sdk') || d.id.includes('gphone')
                        });
                    }
                }
            } catch (e) {
                console.error('Failed to fetch running devices:', e);
            }

            try {
                const [, emuStdout] = GLib.spawn_command_line_sync(`${this._flutter} emulators`);
                if (emuStdout) {
                    const text = new TextDecoder().decode(emuStdout);
                    const lines = text.split('\n');
                    for (const line of lines) {
                        if (!line.includes('•') || line.includes('available emulator')) continue;
                        const parts = line.split('•').map(p => p.trim());
                        if (parts.length >= 2 && parts[0] && parts[1]) {
                            const id = parts[0];
                            const name = parts[1];

                            if (id === 'Id' || name === 'Name' || parts.includes('Manufacturer')) continue;

                            let matchingRunningKey = Array.from(activeRunningIds).find(runningId => {
                                const runningIdLower = runningId.toLowerCase();
                                const idLower = id.toLowerCase();
                                return runningIdLower.includes(idLower) || idLower.includes(runningIdLower) ||
                                    runningIdLower.includes('emulator') || runningIdLower.includes('sdk') || runningIdLower.includes('gphone');
                            });

                            const isRunning = !!matchingRunningKey;

                            if (isRunning && matchingRunningKey) {
                                const runningDevice = map.get(matchingRunningKey);
                                const displayName = runningDevice ? runningDevice.name : `${name} (${id})`;
                                map.delete(matchingRunningKey);
                                map.set(id, {
                                    id,
                                    name: displayName,
                                    running: true,
                                    isEmulator: true
                                });
                            } else {
                                map.set(id, {
                                    id,
                                    name,
                                    running: false,
                                    isEmulator: true
                                });
                            }
                        }
                    }
                }
            } catch (e) {
                console.error('Failed to fetch emulators:', e);
            }

            this._deviceEntries = Array.from(map.values());
            this._devices = this._deviceEntries.map(e => e.id);
            this._updateDeviceMenu();
        } catch (e) {
            console.error('Could not list Flutter devices/emulators:', e);
            this._deviceEntries = [];
            this._devices = [];
            this._updateDeviceMenu();
        }
    }

    private _updateDeviceMenu() {
        const popoverBox = new Gtk.Box({
            orientation: Gtk.Orientation.VERTICAL,
            spacing: 4,
            margin_top: 6, margin_bottom: 6, margin_start: 6, margin_end: 6
        });

        const btnContent = this._deviceMenuBtn.get_child() as Adw.ButtonContent;

        if (this._deviceEntries.length === 0) {
            if (btnContent) {
                btnContent.set_label('No devices found');
                btnContent.set_icon_name('phone-symbolic');
            }
            popoverBox.append(new Gtk.Label({ label: 'No devices or emulators found', margin_start: 12, margin_end: 12 }));
        } else {
            if (this._selectedDeviceIndex >= this._deviceEntries.length) {
                this._selectedDeviceIndex = 0;
            }
            const current = this._deviceEntries[this._selectedDeviceIndex] ?? this._deviceEntries[0];
            
            const devIconName = current.isEmulator || current.id.includes('android') || current.id.includes('ios') || current.id.includes('gphone')
                ? 'phone-symbolic'
                : (current.id === 'chrome' ? 'web-browser-symbolic' : 'computer-symbolic');

            if (current && btnContent) {
                btnContent.set_label(current.name);
                btnContent.set_icon_name(devIconName);
            }

            for (let i = 0; i < this._deviceEntries.length; i++) {
                const entry = this._deviceEntries[i];
                const isSelected = i === this._selectedDeviceIndex;
                const rowBox = new Gtk.Box({ orientation: Gtk.Orientation.HORIZONTAL, spacing: 8 });

                const checkIcon = new Gtk.Image({
                    icon_name: 'object-select-symbolic',
                    visible: isSelected,
                    valign: Gtk.Align.CENTER,
                    margin_start: 4
                });

                const itemContentBox = new Gtk.Box({ orientation: Gtk.Orientation.VERTICAL, spacing: 2, hexpand: true });

                const titleRow = new Gtk.Box({ orientation: Gtk.Orientation.HORIZONTAL, spacing: 6 });
                const itemDevIcon = entry.isEmulator || entry.id.includes('android') || entry.id.includes('ios') || entry.id.includes('gphone')
                    ? 'phone-symbolic'
                    : (entry.id === 'chrome' ? 'web-browser-symbolic' : 'computer-symbolic');

                titleRow.append(new Gtk.Image({ icon_name: itemDevIcon }));
                titleRow.append(new Gtk.Label({ label: entry.name, xalign: 0 }));

                const statusIconName = entry.running ? 'media-record-symbolic' : 'action-unavailable-symbolic';
                const statusText = entry.running ? 'online' : 'offline';

                const detailRow = new Gtk.Box({ orientation: Gtk.Orientation.HORIZONTAL, spacing: 4 });
                const statusImage = new Gtk.Image({ icon_name: statusIconName, pixel_size: 10 });
                const detailLabel = new Gtk.Label({
                    label: `ID: ${entry.id} • `,
                    xalign: 0
                });
                detailLabel.add_css_class('dim-label');
                detailLabel.add_css_class('caption');

                const statusTextLabel = new Gtk.Label({ label: statusText, xalign: 0 });
                statusTextLabel.add_css_class('dim-label');
                statusTextLabel.add_css_class('caption');

                detailRow.append(detailLabel);
                detailRow.append(statusImage);
                detailRow.append(statusTextLabel);

                itemContentBox.append(titleRow);
                itemContentBox.append(detailRow);

                const selectBtn = new Gtk.Button({
                    child: itemContentBox,
                    hexpand: true,
                    halign: Gtk.Align.FILL
                });
                selectBtn.add_css_class('flat');

                const popover = this._deviceMenuBtn.get_popover();

                selectBtn.connect('clicked', () => {
                    this._selectedDeviceIndex = i;
                    if (btnContent) {
                        btnContent.set_label(entry.name);
                        btnContent.set_icon_name(itemDevIcon);
                    }
                    popover?.popdown();
                    this._updateDeviceMenu();
                });

                rowBox.append(checkIcon);
                rowBox.append(selectBtn);

                if (entry.isEmulator && !entry.running) {
                    const playBtn = new Gtk.Button({
                        icon_name: 'media-playback-start-symbolic',
                        tooltip_text: `Start emulator ${entry.name}`,
                        valign: Gtk.Align.CENTER,
                        width_request: 36,
                        height_request: 36,
                    });
                    playBtn.add_css_class('suggested-action');
                    playBtn.connect('clicked', () => {
                        popover?.popdown();
                        this._showPanel('output');
                        this._appendPanel('output', `Starting emulator "${entry.id}"...`);
                        this._runTask(`flutter emulators --launch ${entry.id}`, ['emulators', '--launch', entry.id]);

                        let checks = 0;
                        const pollInterval = GLib.timeout_add_seconds(GLib.PRIORITY_DEFAULT, 3, () => {
                            checks++;
                            void this._refreshDevices();
                            if (checks >= 4) {
                                return GLib.SOURCE_REMOVE;
                            }
                            return GLib.SOURCE_CONTINUE;
                        });
                    });
                    rowBox.append(playBtn);
                }

                popoverBox.append(rowBox);
            }
        }

        const popover = new Gtk.Popover();
        popover.set_child(popoverBox);
        this._deviceMenuBtn.set_popover(popover);
    }

    private _setRunning(running: boolean) {
        this._runButton.set_icon_name(running ? 'media-playback-stop-symbolic' : 'media-playback-start-symbolic');
        this._runButton.set_tooltip_text(running ? 'Stop Flutter application (F5)' : 'Run Flutter application (F5)');
        if (running) {
            this._runButton.remove_css_class('run-start');
            this._runButton.add_css_class('destructive-action');
        } else {
            this._runButton.remove_css_class('destructive-action');
            this._runButton.add_css_class('run-start');
        }
        this._runButton.set_sensitive(true);
        this._liveControls.set_visible(running);
        if (!running) this._appReady = false;
        this._updateLive();
        this._profileMenuBtn.set_sensitive(!running);
        this._deviceMenuBtn.set_sensitive(!running);
    }

    private _createProjectMenuButton(): Gtk.MenuButton {
        const section = (items: [string, string][]) => {
            const m = new Gio.Menu();
            for (const [label, action] of items) m.append(label, action);
            return m;
        };
        const menu = new Gio.Menu();
        menu.append_section('Dependencies', section([
            ['Pub Get', 'win.pub-get'],
            ['Pub Upgrade', 'win.pub-upgrade'],
            ['Pub Upgrade (Major Versions)', 'win.pub-upgrade-major'],
            ['Pub Outdated', 'win.pub-outdated'],
            ['Add Package…', 'win.pub-add'],
        ]));
        menu.append_section('Build', section([
            ['Build Debug…', 'win.build-debug'],
            ['Build Release…', 'win.build-release'],
        ]));
        menu.append_section('Tools', section([
            ['Analyze', 'win.analyze'],
            ['Run Tests', 'win.run-tests'],
            ['Clean', 'win.clean'],
            ['Flutter Doctor', 'win.doctor'],
        ]));
        menu.append_section(null, section([
            ['Cancel Running Task', 'win.cancel-task'],
        ]));
        return new Gtk.MenuButton({
            icon_name: 'system-run-symbolic',
            menu_model: menu,
            tooltip_text: 'Project Tasks & Build Actions',
            valign: Gtk.Align.CENTER,
        });
    }

    private _setProjectActions(enabled: boolean) {
        for (const name of PROJECT_ACTIONS) this._actions.get(name)?.set_enabled(enabled);
    }

    private _setTaskRunning(running: boolean) {
        this._taskSpinner.set_visible(running);
        this._taskSpinner.set_spinning(running);
        this._actions.get('cancel-task')?.set_enabled(running);
    }

    private _cancelTask() {
        this._taskProcess?.force_exit();
    }

    private _runTask(title: string, args: string[]) {
        if (!this._project) return;
        if (!this._flutter) {
            this._pickFlutterSdk();
            return;
        }
        this._showPanel('output');
        if (this._taskProcess) {
            this._appendPanel('output', 'Another task is still running. Cancel it from the Project menu first.');
            return;
        }
        const launcher = new Gio.SubprocessLauncher({
            flags: Gio.SubprocessFlags.STDOUT_PIPE | Gio.SubprocessFlags.STDERR_MERGE,
        });
        launcher.set_cwd(this._runProject?.get_path() ?? this._project.get_path() ?? '');
        let proc: Gio.Subprocess;
        try {
            proc = launcher.spawnv([this._flutter, ...args]);
        } catch (e) {
            this._appendPanel('output', `Could not start ${title}: ${e}`);
            return;
        }
        this._taskProcess = proc;
        this._setTaskRunning(true);
        this._appendPanel('output', `\n$ ${title}`);
        this._pipeLines(proc.get_stdout_pipe()!, 'output');

        proc.wait_async(null, (_p: Gio.Subprocess | null, res: Gio.AsyncResult) => {
            let message = `${title} finished.`;
            try {
                proc.wait_finish(res);
                message = !proc.get_if_exited() ? `${title} was cancelled.`
                    : proc.get_exit_status() === 0 ? `✓ ${title} finished.`
                        : `✗ ${title} failed (exit code ${proc.get_exit_status()}).`;
            } catch (e) {
                console.error('Waiting for task failed:', e);
            }
            GLib.timeout_add(GLib.PRIORITY_DEFAULT, 150, () => {
                this._appendPanel('output', message);
                return GLib.SOURCE_REMOVE;
            });
            if (this._taskProcess === proc) {
                this._taskProcess = null;
                this._setTaskRunning(false);
                this._refreshGitStatuses();
                this._renderTree();
            }
        });
    }

    private _promptBuild(mode: 'debug' | 'release') {
        const root = this._runProject ?? this._project;
        if (!root) return;
        const has = (dir: string) => root.get_child(dir).query_exists(null);
        const onMac = GLib.file_test('/System/Library/CoreServices', GLib.FileTest.IS_DIR);

        const options: { label: string; target: string }[] = [];
        if (has('android')) {
            options.push({ label: 'Android APK', target: 'apk' });
            options.push({ label: 'Android App Bundle', target: 'appbundle' });
        }
        if (has('linux')) options.push({ label: 'Linux', target: 'linux' });
        if (has('web') && mode === 'release') options.push({ label: 'Web', target: 'web' });
        if (has('ios') && onMac) options.push({ label: 'iOS', target: 'ios' });
        if (has('macos') && onMac) options.push({ label: 'macOS', target: 'macos' });

        if (options.length === 0) {
            this._showPanel('output');
            this._appendPanel('output', `\nNo platform that can be built in ${mode} mode was found in this project.`);
            return;
        }

        const dropdown = new Gtk.DropDown({ model: new Gtk.StringList({ strings: options.map(o => o.label) }) });
        const title = mode === 'debug' ? 'Build Debug' : 'Build Release';
        const dialog = new Adw.AlertDialog({ heading: title, body: 'Choose the platform to build for.' });
        dialog.set_extra_child(dropdown);
        dialog.add_response('cancel', 'Cancel');
        dialog.add_response('build', 'Build');
        dialog.set_response_appearance('build', Adw.ResponseAppearance.SUGGESTED);
        dialog.set_default_response('build');
        dialog.set_close_response('cancel');
        dialog.connect('response', (_d: Adw.AlertDialog, id: string) => {
            if (id !== 'build') return;
            const choice = options[dropdown.get_selected()];
            if (choice) this._runTask(`flutter build ${choice.target} --${mode}`, ['build', choice.target, `--${mode}`]);
        });
        dialog.present(this);
    }

    private _promptAddPackage() {
        const entry = new Gtk.Entry({
            placeholder_text: 'e.g. http   or   provider:^6.0.0',
            activates_default: true,
        });
        const dialog = new Adw.AlertDialog({
            heading: 'Add Package',
            body: 'Package name(s) to add with `flutter pub add`. Separate several with spaces.',
        });
        dialog.set_extra_child(entry);
        dialog.add_response('cancel', 'Cancel');
        dialog.add_response('add', 'Add');
        dialog.set_response_appearance('add', Adw.ResponseAppearance.SUGGESTED);
        dialog.set_default_response('add');
        dialog.set_close_response('cancel');
        dialog.connect('response', (_d: Adw.AlertDialog, id: string) => {
            if (id !== 'add') return;
            const names = entry.get_text().trim().split(/\s+/).filter(Boolean);
            if (names.length) this._runTask(`flutter pub add ${names.join(' ')}`, ['pub', 'add', ...names]);
        });
        dialog.present(this);
        entry.grab_focus();
    }

    private _pipeLines(stream: Gio.InputStream, panel: string, onLine?: (line: string) => void) {
        const input = new Gio.DataInputStream({ base_stream: stream, close_base_stream: true });
        const next = () => {
            (input as any).read_line_async(GLib.PRIORITY_DEFAULT, null, (_s: unknown, res: Gio.AsyncResult) => {
                try {
                    const [line] = (input as any).read_line_finish_utf8(res);
                    if (line === null) return;
                    const text = String(line).split('\r').filter(Boolean).pop() ?? '';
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

    private _runApp() {
        if (!this._project) return;
        if (!this._flutter) {
            this._pickFlutterSdk();
            return;
        }
        if (this._runProcess) {
            this._stopApp();
            return;
        }
        const selectedIndex = this._selectedDeviceIndex;
        const entry = this._deviceEntries[selectedIndex];
        if (!entry) {
            console.error('Select a connected device or emulator before running.');
            return;
        }

        if (entry.isEmulator && !entry.running) {
            this._showPanel('output');
            this._appendPanel('output', `Starting emulator "${entry.name}"...`);
            this._runTask(`flutter emulators --launch ${entry.id}`, ['emulators', '--launch', entry.id]);

            GLib.timeout_add_seconds(GLib.PRIORITY_DEFAULT, 4, () => {
                void this._refreshDevices().then(() => {
                    const found = this._deviceEntries.find(d => d.id === entry.id && d.running);
                    if (found) {
                        GLib.idle_add(GLib.PRIORITY_DEFAULT, () => {
                            this._runApp();
                            return GLib.SOURCE_REMOVE;
                        });
                    }
                });
                return GLib.SOURCE_REMOVE;
            });
            return;
        }

        const device = entry.id;
        const mode = this._selectedProfile.toLowerCase();
        const launcher = new Gio.SubprocessLauncher({
            flags: Gio.SubprocessFlags.STDIN_PIPE |
                Gio.SubprocessFlags.STDOUT_PIPE |
                Gio.SubprocessFlags.STDERR_PIPE,
        });
        launcher.set_cwd(this._runProject?.get_path() ?? this._project.get_path() ?? '');

        let proc: Gio.Subprocess;
        try {
            proc = launcher.spawnv([this._flutter, 'run', `--${mode}`, '-d', device]);
        } catch (e) {
            this._showPanel('debug');
            this._appendPanel('debug', `Could not start Flutter: ${e}`);
            return;
        }
        this._runProcess = proc;
        this._runStdin = proc.get_stdin_pipe();
        this._setRunning(true);
        this._showPanel('debug');
        this._appendPanel('debug', `Starting Flutter (${mode}) on ${device}...`);
        this._appendPanel('terminal', `$ flutter run --${mode} -d ${device}`);

        this._pipeLines(proc.get_stdout_pipe()!, 'debug', line => {
            if (!this._appReady && line.includes('Flutter run key commands')) {
                this._appReady = true;
                this._updateLive();
            }
        });
        this._pipeLines(proc.get_stderr_pipe()!, 'output');

        proc.wait_async(null, (_p: Gio.Subprocess | null, res: Gio.AsyncResult) => {
            let message = 'Process finished.';
            try {
                proc.wait_finish(res);
                message = proc.get_if_exited()
                    ? `Process exited with code ${proc.get_exit_status()}.`
                    : 'Process terminated.';
            } catch (e) {
                console.error('Waiting for Flutter failed:', e);
            }
            this._appendPanel('debug', message);
            if (this._runProcess === proc) {
                this._runProcess = null;
                this._runStdin = null;
                this._stopping = false;
                this._setRunning(false);
            }
        });
    }

    private _sendKey(key: string): boolean {
        if (!this._runProcess || !this._runStdin) return false;
        try {
            this._runStdin.write_all(new TextEncoder().encode(key), null);
            return true;
        } catch (e) {
            console.error(`Could not send "${key}" to Flutter:`, e);
            return false;
        }
    }

    private _hotReload() {
        if (this._appReady && !this._stopping) this._sendKey('r');
    }

    private _hotRestart() {
        if (this._appReady && !this._stopping) this._sendKey('R');
    }

    private _reloadAfterSave() {
        if (!this._appReady || this._stopping) return;
        if (this._reloadTimer) GLib.source_remove(this._reloadTimer);
        this._reloadTimer = GLib.timeout_add(GLib.PRIORITY_DEFAULT, 150, () => {
            this._reloadTimer = 0;
            this._hotReload();
            return GLib.SOURCE_REMOVE;
        });
    }

    private _updateLive() {
        const live = this._runProcess !== null && this._appReady && !this._stopping;
        this._reloadButton.set_sensitive(live);
        this._restartButton.set_sensitive(live);
        this._actions.get('hot-reload')?.set_enabled(live);
        this._actions.get('hot-restart')?.set_enabled(live);
        this._actions.get('stop')?.set_enabled(this._runProcess !== null && !this._stopping);
    }

    private _stopApp() {
        const proc = this._runProcess;
        if (!proc || this._stopping) return;
        this._stopping = true;
        this._updateLive();
        this._runButton.set_sensitive(false);
        this._runButton.set_tooltip_text('Stopping…');
        this._appendPanel('debug', 'Stopping…');
        proc.force_exit();
    }
}