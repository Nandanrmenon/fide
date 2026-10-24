import GObject from 'gi://GObject';
import Gtk from 'gi://Gtk?version=4.0';
import Adw from 'gi://Adw?version=1';
import GtkSource from 'gi://GtkSource?version=5';
import Gdk from 'gi://Gdk?version=4.0';
import Gio from 'gi://Gio';
import Pango from 'gi://Pango';
import GLib from 'gi://GLib';

import { LspClient } from './lsp/client.js';
import { findDart, findFlutter, flutterFromSdk, loadConfiguredFlutter, saveConfiguredFlutter } from './flutter/sdk.js';
import { applyDiagnostics } from './editor/diagnostics.js';
import { Intellisense, iterAtLsp } from './editor/intellisense.js';

const SKIP_DIRS = new Set(['build', '.dart_tool', '.git', 'node_modules']);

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

// Collect the complete tree once; rendering filters it by expanded folders.
// Sorted by kind (folders first, then files grouped by extension), then by name.
function collectFiles(dir: Gio.File, showHidden: boolean, depth = 0, out: TreeItem[] = []): TreeItem[] {
    const children = dir.enumerate_children(
        'standard::name,standard::type', Gio.FileQueryInfoFlags.NONE, null);
    const entries: { name: string; type: Gio.FileType }[] = [];
    let info: Gio.FileInfo | null;
    while ((info = children.next_file(null)) !== null)
        entries.push({ name: info.get_name(), type: info.get_file_type() });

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
        if (type === Gio.FileType.DIRECTORY) {
            if (SKIP_DIRS.has(name)) continue;
            out.push({ file: child, label: name, depth, directory: true, path: child.get_uri() });
            collectFiles(child, showHidden, depth + 1, out);
        } else if (hidden || /\.(dart|yaml|md)$/.test(name)) {
            out.push({ file: child, label: name, depth, directory: false, path: child.get_uri() });
        }
    }
    return out;
}

export class IdeWindow extends Adw.ApplicationWindow {
    static {
        GObject.registerClass(this);
    }

    private _tabView: Adw.TabView;
    private _tabBar: Adw.TabBar;
    private _stack: Gtk.Stack;
    private _split: Adw.OverlaySplitView;
    private _profileDropdown: Gtk.DropDown;
    private _panelRevealer: Gtk.Revealer;
    private _panelStack: Adw.ViewStack;
    private _panelToggles = new Map<string, Gtk.ToggleButton>();
    private _problemsContent!: Adw.ButtonContent;
    private _activePanel: string | null = null;
    private _showHidden = true;
    private _lastPanel = 'debug';
    private _syncingPanel = false;
    private _actions = new Map<string, Gio.SimpleAction>();
    private _tabs = new Map<string, EditorTab>();          // by file URI
    private _pageTabs = new Map<Adw.TabPage, EditorTab>(); // by page
    private _currentTab: EditorTab | null = null;
    private _list: Gtk.ListBox;
    private _title: Adw.WindowTitle;
    private _items = new Map<Gtk.ListBoxRow, TreeItem>();
    private _treeItems: TreeItem[] = [];
    private _expandedFolders = new Set<string>();
    private _saveButton: Gtk.Button;
    private _runButton: Gtk.Button;
    private _deviceDropdown: Gtk.DropDown;
    private _deviceModel: Gtk.StringList;
    private _devices: string[] = [];
    private _flutter: string | null = loadConfiguredFlutter() ?? findFlutter();
    private _project: Gio.File | null = null;
    private _runProcess: Gio.Subprocess | null = null;
    private _runStdin: Gio.OutputStream | null = null;
    // editor find / replace
    private _findSettings = new GtkSource.SearchSettings({ wrap_around: true });
    private _findContext: GtkSource.SearchContext | null = null;
    private _findTab: EditorTab | null = null;
    private _findRevealer!: Gtk.Revealer;
    private _findEntry!: Gtk.SearchEntry;
    private _findCount!: Gtk.Label;
    private _replaceRow!: Gtk.Box;
    private _editReplaceEntry!: Gtk.Entry;
    // sidebar search
    private _sidebarStack!: Adw.ViewStack;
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
    private _liveControls: Gtk.Box;
    private _reloadButton: Gtk.Button;
    private _restartButton: Gtk.Button;
    private _appReady = false;   // `flutter run` is up and accepts r / R
    private _stopping = false;
    private _reloadTimer = 0;
    private _panelScrollers = new Map<string, () => void>();
    private _panelBuffers = new Map<string, Gtk.TextBuffer>();
    private _dashboard: Gtk.Widget;
    private _ide: Gtk.Widget;

    private _lsp: LspClient | null = null;
    private _currentUri: string | null = null;

    constructor(app: Adw.Application) {
        super({ application: app, default_width: 1200, default_height: 760, title: 'Flutter IDE' });
        ensureCss();

        // --- Tabs (libadwaita) ---
        this._tabView = new Adw.TabView({ vexpand: true, hexpand: true });
        this._tabBar = new Adw.TabBar({ view: this._tabView, autohide: false, expand_tabs: false, visible: false });
        this._tabView.connect('notify::selected-page', () => this._syncSelection());
        this._tabView.connect('notify::n-pages', () => this._syncSelection());
        this._tabView.connect('close-page', (view: Adw.TabView, page: Adw.TabPage) => {
            const tab = this._pageTabs.get(page);
            if (tab) this._forgetTab(tab);
            view.close_page_finish(page, true);
            return true; // we handled it
        });

        // --- Welcome page / editor stack ---
        const openFolderButton = new Gtk.Button({ label: 'Open Folder', halign: Gtk.Align.CENTER });
        openFolderButton.add_css_class('pill');
        openFolderButton.add_css_class('suggested-action');
        openFolderButton.connect('clicked', () => this._pickFolder());
        const welcome = new Adw.StatusPage({
            icon_name: 'document-open-symbolic',
            title: 'No File Open',
            description: 'Select a file from the sidebar to start editing.',
            child: openFolderButton,
            vexpand: true,
            hexpand: true,
        });
        this._stack = new Gtk.Stack({ vexpand: true, hexpand: true });
        this._stack.add_named(welcome, 'welcome');
        const editorBox = new Gtk.Box({ orientation: Gtk.Orientation.VERTICAL });
        editorBox.append(this._buildFindBar());
        editorBox.append(this._tabView);
        this._stack.add_named(editorBox, 'editor');
        this._stack.set_visible_child_name('welcome');

        // --- Bottom panel (stack + revealer) and footer action bar ---
        const PANELS: [string, string, string][] = [
            ['debug', 'Debug Console', 'bug-symbolic'],
            ['problems', 'Problems', 'dialog-warning-symbolic'],
            ['output', 'Output', 'view-list-symbolic'],
            ['terminal', 'Terminal', 'utilities-terminal-symbolic'],
        ];
        this._panelStack = new Adw.ViewStack({ height_request: 220 });
        const footer = new Gtk.ActionBar();
        for (const [name, title, icon] of PANELS) {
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
        const panelBox = new Gtk.Box({ orientation: Gtk.Orientation.VERTICAL });
        panelBox.append(new Gtk.Separator());
        panelBox.append(this._panelStack);
        this._panelRevealer = new Gtk.Revealer({
            transition_type: Gtk.RevealerTransitionType.SLIDE_UP,
            reveal_child: false,
            child: panelBox,
        });

        // Follow system dark/light for every open buffer.
        Adw.StyleManager.get_default().connect('notify::dark', () => {
            for (const tab of this._tabs.values()) this._applyScheme(tab.buffer);
        });

        // --- Sidebar ---
        this._list = new Gtk.ListBox({ selection_mode: Gtk.SelectionMode.SINGLE });
        this._list.add_css_class('navigation-sidebar');
        this._list.connect('row-activated', (_l, row) => {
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
        const sidebarScroll = new Gtk.ScrolledWindow({
            child: this._list,
            vexpand: true,
            hscrollbar_policy: Gtk.PolicyType.NEVER,
        });

        this._title = new Adw.WindowTitle({ title: 'Flutter IDE', subtitle: '' });
        const sidebarHeader = new Adw.HeaderBar({ title_widget: this._title });
        const openBtn = new Gtk.Button({
            icon_name: 'folder-open-symbolic',
            tooltip_text: 'Open Folder (Ctrl+O)',
        });
        openBtn.connect('clicked', () => this._pickFolder());
        sidebarHeader.pack_start(openBtn);
        sidebarHeader.pack_end(this._createMenuButton());

        this._sidebarStack = new Adw.ViewStack();
        this._sidebarStack.add_titled_with_icon(sidebarScroll, 'files', 'Files', 'folder-symbolic');
        this._sidebarStack.add_titled_with_icon(this._buildSearchPanel(), 'search', 'Search', 'system-search-symbolic');
        const sidebarView = new Adw.ToolbarView({ content: this._sidebarStack });
        sidebarView.add_top_bar(sidebarHeader);
        sidebarView.add_bottom_bar(new Adw.ViewSwitcherBar({ stack: this._sidebarStack, reveal: true }));

        // --- Content ---
        // Left: sidebar toggle (bound to the split view once it exists, below).
        const sidebarToggle = new Gtk.ToggleButton({
            icon_name: 'sidebar-show-symbolic',
            tooltip_text: 'Show or hide sidebar (Ctrl+B)',
        });

        // Centre: run profile, device and start/stop, as one linked group.
        this._profileDropdown = new Gtk.DropDown({
            model: new Gtk.StringList({ strings: ['Debug', 'Profile', 'Release'] }),
            tooltip_text: 'Run profile',
        });
        this._deviceModel = new Gtk.StringList({ strings: ['No devices found'] });
        this._deviceDropdown = new Gtk.DropDown({
            model: this._deviceModel,
            tooltip_text: 'Device to run on',
        });
        this._deviceDropdown.set_enable_search(true);
        this._runButton = new Gtk.Button({
            icon_name: 'media-playback-start-symbolic',
            tooltip_text: 'Run Flutter application (F5)',
        });
        this._runButton.add_css_class('run-start');
        this._runButton.connect('clicked', () => this._runApp());
        const runControls = new Gtk.Box({ orientation: Gtk.Orientation.HORIZONTAL });
        runControls.add_css_class('linked');
        runControls.append(this._profileDropdown);
        runControls.append(this._deviceDropdown);
        runControls.append(this._runButton);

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

        const headerCentre = new Gtk.Box({ orientation: Gtk.Orientation.HORIZONTAL, spacing: 8 });
        headerCentre.append(runControls);
        headerCentre.append(this._liveControls);
        const contentHeader = new Adw.HeaderBar({ title_widget: headerCentre });
        contentHeader.pack_start(sidebarToggle);

        // Right: save.
        this._saveButton = new Gtk.Button({
            icon_name: 'document-save-symbolic',
            tooltip_text: 'Save file (Ctrl+S)',
            sensitive: false,
        });
        this._saveButton.connect('clicked', () => this._saveFile());
        contentHeader.pack_end(this._saveButton);
        this._taskSpinner = new Gtk.Spinner({ visible: false, tooltip_text: 'A project task is running' });
        contentHeader.pack_end(this._createProjectMenuButton());
        contentHeader.pack_end(this._taskSpinner);

        const editorContent = new Gtk.Box({ orientation: Gtk.Orientation.VERTICAL });
        editorContent.append(this._stack);
        editorContent.append(this._panelRevealer);
        const contentView = new Adw.ToolbarView({ content: editorContent });
        contentView.add_top_bar(contentHeader);
        contentView.add_top_bar(this._tabBar);
        contentView.add_bottom_bar(footer);

        // --- Layout ---
        this._split = new Adw.OverlaySplitView({
            sidebar: sidebarView,
            content: contentView,
            sidebar_width_fraction: 0.22,
            min_sidebar_width: 220,
        });
        this._split.bind_property('show-sidebar', sidebarToggle, 'active',
            GObject.BindingFlags.BIDIRECTIONAL | GObject.BindingFlags.SYNC_CREATE);
        this._dashboard = this._createDashboard();
        this._ide = this._split;
        this.set_content(this._dashboard);

        this._setupActions(app);

        this.connect('close-request', () => {
            void this._lsp?.stop();
            this._runProcess?.force_exit();
            this._taskProcess?.force_exit();
            return false;
        });
    }

    // ---- Actions, shortcuts and menu ----

    // Window actions with their keyboard accelerators. GTK shows the accelerator
    // next to each menu item automatically for actions that have one.
    private _setupActions(app: Adw.Application) {
        const add = (name: string, accel: string, handler: () => void) => {
            const action = new Gio.SimpleAction({ name });
            action.connect('activate', handler);
            this.add_action(action);
            this._actions.set(name, action);
            if (accel) app.set_accels_for_action(`win.${name}`, [accel]);
        };
        add('open-folder', '<Primary>o', () => this._pickFolder());
        add('save', '<Primary>s', () => this._saveFile());
        add('save-all', '<Primary><Shift>s', () => this._saveAll());
        add('close-tab', '<Primary>w', () => {
            if (this._currentTab) this._tabView.close_page(this._currentTab.page);
        });
        add('trigger-completion', '<Primary>space', () => this._currentTab?.intellisense?.triggerCompletion());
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

        // Stateful toggle: the menu shows a check mark next to it.
        const hiddenAction = Gio.SimpleAction.new_stateful(
            'show-hidden', null, GLib.Variant.new_boolean(this._showHidden));
        hiddenAction.connect('change-state', (action: Gio.SimpleAction, value: GLib.Variant | null) => {
            if (!value) return;
            this._showHidden = value.get_boolean();
            action.set_state(value);
            this._refreshTree();
        });
        this.add_action(hiddenAction);
        app.set_accels_for_action('win.show-hidden', ['<Primary><Shift>h']);
        add('quit', '<Primary>q', () => this.close());

        const hasTab = this._currentTab !== null;
        this._actions.get('save')?.set_enabled(hasTab);
        this._actions.get('close-tab')?.set_enabled(hasTab);
        this._actions.get('trigger-completion')?.set_enabled(false);
        this._actions.get('go-to-definition')?.set_enabled(false);
        for (const name of ['stop', 'hot-reload', 'hot-restart', 'find', 'replace', 'find-next', 'find-previous', 'cancel-task'])
            this._actions.get(name)?.set_enabled(false);
        this._setProjectActions(false);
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
            ['Show Hidden Files', 'win.show-hidden'],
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

    private _createDashboard(): Gtk.Widget {
        const list = new Gtk.ListBox({ selection_mode: Gtk.SelectionMode.NONE });
        list.add_css_class('boxed-list');
        const paths = loadHistory();
        for (const path of paths) {
            const row = new Gtk.ListBoxRow();
            const box = new Gtk.Box({ spacing: 12, margin_top: 8, margin_bottom: 8, margin_start: 12, margin_end: 12 });
            const label = new Gtk.Label({ label: path, xalign: 0, hexpand: true });
            const open = new Gtk.Button({ label: 'Open' });
            const remove = new Gtk.Button({ icon_name: 'user-trash-symbolic', tooltip_text: 'Remove from recent projects' });
            open.connect('clicked', () => {
                const folder = Gio.File.new_for_path(path);
                if (folder.query_exists(null)) this._loadFolder(folder);
                else console.error(`Recent project no longer exists: ${path}`);
            });
            remove.connect('clicked', () => {
                const remaining = loadHistory().filter(item => item !== path);
                saveHistory(remaining);
                list.remove(row);
            });
            box.append(label);
            box.append(open);
            box.append(remove);
            row.set_child(box);
            list.append(row);
        }
        const empty = new Gtk.Label({ label: paths.length ? '' : 'No recently opened projects', margin_top: 28 });
        const openButton = new Gtk.Button({ label: 'Open Flutter Project', halign: Gtk.Align.CENTER });
        openButton.add_css_class('suggested-action');
        openButton.connect('clicked', () => this._pickFolder());
        const body = new Gtk.Box({ orientation: Gtk.Orientation.VERTICAL, spacing: 16, margin_top: 40, margin_start: 48, margin_end: 48 });
        body.append(new Gtk.Label({ label: 'Welcome to Flutter IDE', css_classes: ['title-1'] }));
        body.append(new Gtk.Label({ label: 'Open a project to start editing and running your app.' }));
        body.append(empty);
        body.append(list);
        body.append(openButton);
        const view = new Adw.ToolbarView({ content: new Gtk.ScrolledWindow({ child: body }) });
        const header = new Adw.HeaderBar({ title_widget: new Adw.WindowTitle({ title: 'Flutter IDE', subtitle: 'Dashboard' }) });
        header.pack_end(this._createMenuButton());
        view.add_top_bar(header);
        return view;
    }

    // Open one of the bottom panels (or close them with null).
    private _showPanel(name: string | null) {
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

    private _appendPanel(name: string, text: string) {
        const buffer = this._panelBuffers.get(name);
        if (!buffer) return;
        const end = buffer.get_end_iter();
        buffer.insert(end, text.endsWith('\n') ? text : `${text}\n`, -1);
        this._panelScrollers.get(name)?.();
    }

    private _showPreferences() {
        const dialog = new Adw.PreferencesDialog({ title: 'Preferences' });
        const page = new Adw.PreferencesPage({ title: 'General', icon_name: 'preferences-system-symbolic' });
        const group = new Adw.PreferencesGroup({ title: 'Flutter' });
        const row = new Adw.ActionRow({ title: 'Flutter SDK', subtitle: this._flutter ?? 'Not configured' });
        const choose = new Gtk.Button({ label: 'Choose…', valign: Gtk.Align.CENTER });
        choose.connect('clicked', () => {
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
            left_margin: 6,
        });
        const scroll = new Gtk.ScrolledWindow({ child: view, vexpand: true, hexpand: true });

        const page = this._tabView.append(scroll);
        page.set_title(file.get_basename() ?? '');
        page.set_tooltip(file.get_path() ?? '');

        const tab: EditorTab = { file, buffer, view, page, modified: false, debounce: 0, intellisense: null };
        this._tabs.set(file.get_uri(), tab);
        this._pageTabs.set(page, tab);
        // Appending the first page auto-selects it, which fired selected-page
        // before the page was registered above. Re-sync now that it is.
        if (isDart(file)) {
            const uri = file.get_uri();
            tab.intellisense = new Intellisense(view, uri, {
                lsp: () => this._lsp,
                flush: () => {
                    const t = this._tabs.get(uri);
                    if (t) this._flushDidChange(t);
                },
                openLocation: (u, line, ch) => this._openLocation(u, line, ch),
            });
        }
        this._syncSelection();

        buffer.connect('changed', () => {
            if (!tab.modified) this._setModified(tab, true);
            this._scheduleDidChange(tab);
        });
        return tab;
    }

    // Called from the 'close-page' handler: drop all state for a tab.
    private _forgetTab(tab: EditorTab) {
        if (tab.debounce) GLib.source_remove(tab.debounce);
        tab.debounce = 0;
        tab.intellisense?.dispose();
        tab.intellisense = null;
        if (isDart(tab.file)) this._lsp?.didClose(tab.file.get_uri());
        this._tabs.delete(tab.file.get_uri());
        this._pageTabs.delete(tab.page);
    }

    // Keep window state in step with the selected tab (or lack of one).
    private _syncSelection() {
        const page = this._tabView.get_selected_page();
        const tab = (page ? this._pageTabs.get(page) : null) ?? null;
        this._currentTab = tab;
        this._currentUri = tab && isDart(tab.file) ? tab.file.get_uri() : null;
        this._stack.set_visible_child_name(tab ? 'editor' : 'welcome');
        this._tabBar.set_visible(this._tabView.get_n_pages() > 0);
        this._saveButton.set_sensitive(tab !== null);
        this._actions.get('save')?.set_enabled(tab !== null);
        this._actions.get('close-tab')?.set_enabled(tab !== null);
        this._actions.get('trigger-completion')?.set_enabled(tab?.intellisense != null);
        this._actions.get('go-to-definition')?.set_enabled(tab?.intellisense != null);
        for (const name of ['find', 'replace', 'find-next', 'find-previous'])
            this._actions.get(name)?.set_enabled(tab !== null);
        this._attachFindContext(tab);
        this.set_title(tab ? `${tab.file.get_basename() ?? ''} — Flutter IDE` : 'Flutter IDE');
        if (tab) tab.view.grab_focus();
    }

    // Push any pending edit to the language server now (before querying it).
    private _flushDidChange(tab: EditorTab) {
        if (!tab.debounce) return;
        GLib.source_remove(tab.debounce);
        tab.debounce = 0;
        if (isDart(tab.file)) this._lsp?.didChange(tab.file.get_uri(), this._bufferText(tab.buffer));
    }

    // Used by go-to-definition: open the file (SDK files too) and jump to the position.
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
        this._project = folder;
        this._setProjectActions(true);
        this.set_content(this._ide);
        const path = folder.get_path();
        if (path) {
            const history = [path, ...loadHistory().filter(item => item !== path)].slice(0, 12);
            saveHistory(history);
        }

        // Close every open tab (the close-page handler cleans up state).
        for (const tab of [...this._tabs.values()]) this._tabView.close_page(tab.page);

        this._title.set_title(folder.get_basename() ?? 'Flutter IDE');
        this._expandedFolders.clear();
        this._treeItems = collectFiles(folder, this._showHidden);
        console.log(`[tree] ${this._treeItems.length} items, ` +
            `${this._treeItems.filter(i => i.label.startsWith('.')).length} hidden, showHidden=${this._showHidden}`);
        this._renderTree();
        this._syncSelection();

        // (Re)start the Dart language server for this project.
        void this._lsp?.stop();
        this._currentUri = null;
        const lsp = new LspClient(
            [findDart(), 'language-server', '--protocol=lsp'], folder.get_uri());
        lsp.onNotification('textDocument/publishDiagnostics', p => {
            const tab = this._tabs.get(p.uri);
            if (!tab) return;
            applyDiagnostics(tab.buffer, p.diagnostics);
            if (p.uri === this._currentUri) {
                const lines = p.diagnostics.map((d: { severity?: number; message: string }) =>
                    `${d.severity === 1 ? 'Error' : 'Warning'}: ${d.message}`);
                this._panelBuffers.get('problems')?.set_text(lines.join('\n'), -1);
                this._problemsContent.set_label(lines.length ? `Problems (${lines.length})` : 'Problems');
            }
        });
        this._lsp = lsp;
        lsp.start().catch(e => console.error('LSP failed to start:', e));
        void this._refreshDevices();
    }

    // ---- Find / replace in the editor ----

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

    // One search context per visible buffer; it draws the match highlights.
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
        // GtkSourceView 5 has forward/backward; older builds name them forward2/backward2.
        const c = ctx as any;
        const fn = dir > 0 ? (c.forward2 ?? c.forward) : (c.backward2 ?? c.backward);
        const r = fn.call(c, iter);
        return Array.isArray(r) && r[0] ? [r[1], r[2]] : null;
    }

    // Select the next/previous match. `keep` re-selects the current match while typing.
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

    // ---- Search in files (sidebar) ----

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

    private _openSearchPanel() {
        if (!this._project) return;
        this._split.set_show_sidebar(true);
        this._sidebarStack.set_visible_child_name('search');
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

    // Text of a file as the editor sees it: open tabs win over what is on disk.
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
        const files = this._treeItems.filter(i => !i.directory).map(i => i.file);
        let index = 0;
        let filesWithHits = 0;
        const status = (done: boolean) => {
            const where = `${filesWithHits} file${filesWithHits === 1 ? '' : 's'}`;
            const suffix = this._hitTotal >= LIMIT ? ' (limit reached)' : (done ? '' : '…');
            this._searchStatus.set_label(
                this._hitTotal === 0 && done ? 'No results'
                    : `${this._hitTotal} result${this._hitTotal === 1 ? '' : 's'} in ${where}${suffix}`);
        };

        // Scan a few files per idle tick so the UI stays responsive.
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
        const start = Math.max(lead, hit.col - 24); // keep a little context before the match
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
                    file.replace_contents(
                        new TextEncoder().encode(after), null, false,
                        Gio.FileCreateFlags.REPLACE_DESTINATION, null);
                }
            } catch (e) {
                console.error(`Could not replace in ${file.get_path()}:`, e);
            }
        }
        this._runSearch();
    }

    // Rebuild the sidebar tree (keeps folders expanded).
    private _refreshTree() {
        if (!this._project) return;
        this._treeItems = collectFiles(this._project, this._showHidden);
        this._renderTree();
    }

    private _renderTree() {
        let row: Gtk.Widget | null;
        while ((row = this._list.get_first_child()) !== null) this._list.remove(row);
        this._items.clear();

        const visible: TreeItem[] = [];
        const ancestors: string[] = [];
        for (const item of this._treeItems) {
            ancestors.length = item.depth;
            const parentVisible = ancestors.every(path => this._expandedFolders.has(path));
            if (!parentVisible) continue;
            visible.push(item);
            ancestors[item.depth] = item.path;
        }

        for (const item of visible) {
            const icon = new Gtk.Image({
                icon_name: item.directory
                    ? (this._expandedFolders.has(item.path) ? 'folder-open-symbolic' : 'folder-symbolic')
                    : this._fileIcon(item.label),
            });
            const label = new Gtk.Label({
                label: item.label,
                tooltip_text: item.label,
                ellipsize: Pango.EllipsizeMode.END,
                xalign: 0,
                hexpand: true,
                margin_top: 4,
                margin_bottom: 4,
            });
            const content = new Gtk.Box({
                spacing: 7,
                margin_start: 8 + item.depth * 14,
                margin_end: 8,
            });
            content.append(icon);
            content.append(label);
            const listRow = new Gtk.ListBoxRow({ child: content, activatable: true });
            this._items.set(listRow, item);
            this._list.append(listRow);
        }
    }

    private _fileIcon(name: string): string {
        if (name.endsWith('.dart')) return 'text-x-script-symbolic';
        if (name.endsWith('.yaml')) return 'text-x-generic-symbolic';
        if (name.endsWith('.md')) return 'text-x-markdown-symbolic';
        return 'text-x-generic-symbolic';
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

    private _saveTab(tab: EditorTab) {
        try {
            const bytes = new TextEncoder().encode(this._bufferText(tab.buffer));
            tab.file.replace_contents(
                bytes,
                null,
                false,
                Gio.FileCreateFlags.REPLACE_DESTINATION,
                null,
            );
            this._setModified(tab, false);
            if (isDart(tab.file)) this._reloadAfterSave();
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
        try {
            const process = Gio.Subprocess.new(
                [this._flutter, 'devices', '--machine'],
                Gio.SubprocessFlags.STDOUT_PIPE | Gio.SubprocessFlags.STDERR_PIPE,
            );
            const [, stdout, stderr] = await new Promise<[boolean, string, string]>((resolve, reject) => {
                (process as any).communicate_utf8_async(null, null, (_p: Gio.Subprocess, result: Gio.AsyncResult) => {
                    try { resolve((process as any).communicate_utf8_finish(result)); }
                    catch (e) { reject(e); }
                });
            });
            if (!process.get_successful()) throw new Error(stderr || 'flutter devices failed');
            const devices = JSON.parse(stdout) as Array<{ id: string; name: string }>;
            this._devices = devices.map(d => d.id);
            this._deviceModel.splice(0, this._deviceModel.get_n_items(), devices.map(d => d.name || d.id));
            if (devices.length === 0) this._deviceModel.append('No devices found');
        } catch (e) {
            console.error('Could not list Flutter devices:', e);
            this._devices = [];
            this._deviceModel.splice(0, this._deviceModel.get_n_items(), ['No devices found']);
        }
    }

    // Start/stop button: green play when idle, red stop while running.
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
        this._profileDropdown.set_sensitive(!running);
        this._deviceDropdown.set_sensitive(!running);
    }

    // ---- Project menu and tasks ----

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
            child: new Adw.ButtonContent({ icon_name: 'package-x-generic-symbolic', label: 'Project' }),
            menu_model: menu,
            tooltip_text: 'Project tasks',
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

    // Run `flutter <args>` in the project and stream its output to the Output panel.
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
        launcher.set_cwd(this._project.get_path() ?? '');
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
            // Let the last lines of output arrive first.
            GLib.timeout_add(GLib.PRIORITY_DEFAULT, 150, () => {
                this._appendPanel('output', message);
                return GLib.SOURCE_REMOVE;
            });
            if (this._taskProcess === proc) {
                this._taskProcess = null;
                this._setTaskRunning(false);
            }
        });
    }

    // Ask which platform to build for, then run `flutter build <platform> --<mode>`.
    private _promptBuild(mode: 'debug' | 'release') {
        const root = this._project;
        if (!root) return;
        const has = (dir: string) => root.get_child(dir).query_exists(null);
        const onMac = GLib.file_test('/System/Library/CoreServices', GLib.FileTest.IS_DIR);

        const options: { label: string; target: string }[] = [];
        if (has('android')) {
            options.push({ label: 'Android APK', target: 'apk' });
            options.push({ label: 'Android App Bundle', target: 'appbundle' });
        }
        if (has('linux')) options.push({ label: 'Linux', target: 'linux' });
        if (has('web') && mode === 'release') options.push({ label: 'Web', target: 'web' }); // web has no debug build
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

    // Read a process pipe line by line and append each line to a panel as it arrives.
    private _pipeLines(stream: Gio.InputStream, panel: string, onLine?: (line: string) => void) {
        const input = new Gio.DataInputStream({ base_stream: stream, close_base_stream: true });
        const next = () => {
            (input as any).read_line_async(GLib.PRIORITY_DEFAULT, null, (_s: unknown, res: Gio.AsyncResult) => {
                try {
                    const [line] = (input as any).read_line_finish_utf8(res);
                    if (line === null) return; // EOF
                    // Progress lines redraw themselves with \r; keep only the final state.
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
        const device = this._devices[this._deviceDropdown.get_selected()];
        if (!device) {
            console.error('Select a connected device before running.');
            return;
        }
        const mode = ['debug', 'profile', 'release'][this._profileDropdown.get_selected()] ?? 'debug';
        const launcher = new Gio.SubprocessLauncher({
            flags: Gio.SubprocessFlags.STDIN_PIPE |
                Gio.SubprocessFlags.STDOUT_PIPE |
                Gio.SubprocessFlags.STDERR_PIPE,
        });
        launcher.set_cwd(this._project.get_path() ?? '');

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

        // Stream output live instead of waiting for the process to exit.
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

    // Hot reload / restart / stop are single-key commands on flutter run's stdin.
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

    // Saving a Dart file hot-reloads the running app (coalesced for Save All).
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

    // Ask `flutter run` to quit ('q') so it also closes the app it launched;
    // force-kill only if it hasn't exited after a few seconds.
    private _stopApp() {
        const proc = this._runProcess;
        if (!proc || this._stopping) return;
        this._stopping = true;
        this._updateLive();
        this._runButton.set_sensitive(false);
        this._runButton.set_tooltip_text('Stopping…');
        this._appendPanel('debug', 'Stopping…');
        if (!this._sendKey('q')) {
            proc.force_exit();
            return;
        }
        GLib.timeout_add(GLib.PRIORITY_DEFAULT, 4000, () => {
            if (this._runProcess === proc) proc.force_exit();
            return GLib.SOURCE_REMOVE;
        });
    }
}