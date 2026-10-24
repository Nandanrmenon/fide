import Gdk from 'gi://Gdk?version=4.0';
import Gtk from 'gi://Gtk?version=4.0';
import GLib from 'gi://GLib';
import Pango from 'gi://Pango';
import type GtkSource from 'gi://GtkSource?version=5';
import type { LspClient } from '../lsp/client.js';

// ---------------------------------------------------------------------------
// Types (just the parts of the LSP we use)
// ---------------------------------------------------------------------------

export interface LspPosition { line: number; character: number }
interface LspRange { start: LspPosition; end: LspPosition }
interface TextEdit { range: LspRange; newText: string }

interface CompletionItem {
    label: string;
    kind?: number;
    detail?: string;
    sortText?: string;
    filterText?: string;
    insertText?: string;
    insertTextFormat?: number; // 1 plain, 2 snippet
    textEdit?: TextEdit | { newText: string; insert: LspRange; replace: LspRange };
    additionalTextEdits?: TextEdit[];
    data?: unknown;
}

interface Session {
    line: number;
    startChar: number; // UTF-16 column where the word being completed starts
    items: CompletionItem[];
    incomplete: boolean;
}

export interface IntellisenseHost {
    lsp(): LspClient | null;
    /** Send any pending edit to the language server before we query it. */
    flush(): void;
    openLocation(uri: string, line: number, character: number): void;
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

const WORD = /[A-Za-z0-9_$]/;
const WORD_END = /[A-Za-z0-9_$]*$/;

// GTK 4.20 changed some iter getters from returning an iter to [ok, iter].
function unwrapIter(r: any): Gtk.TextIter {
    return Array.isArray(r) ? r[1] : r;
}

// LSP columns are UTF-16 code units; GTK offsets are Unicode characters.
export function iterAtLsp(buffer: Gtk.TextBuffer, pos: LspPosition): Gtk.TextIter {
    if (pos.line >= buffer.get_line_count()) return buffer.get_end_iter();
    const start = unwrapIter((buffer as any).get_iter_at_line(pos.line)) as Gtk.TextIter;
    const lineEnd = start.copy();
    if (!lineEnd.ends_line()) lineEnd.forward_to_line_end();
    const text = buffer.get_text(start, lineEnd, false);
    const chars = [...text.slice(0, pos.character)].length;
    const it = start.copy();
    it.forward_chars(Math.min(chars, [...text].length));
    return it;
}

const esc = (t: string) => GLib.markup_escape_text(t, -1);

function inlineMarkdown(t: string): string {
    return esc(t)
        .replace(/^#{1,6}\s+(.*)$/gm, '<b>$1</b>')
        .replace(/\[([^\]]+)\]\([^)]*\)/g, '$1')
        .replace(/`([^`]+)`/g, '<tt>$1</tt>')
        .replace(/\*\*([^*]+)\*\*/g, '<b>$1</b>');
}

// Tiny markdown -> Pango markup: code fences, `code`, **bold**, headings, links.
function markdownToPango(md: string): string {
    const parts = md.split(/```[A-Za-z]*\n?/);
    const out: string[] = [];
    parts.forEach((part, i) => {
        if (i % 2 === 1) {
            const code = part.trimEnd();
            if (code) out.push(`<tt>${esc(code)}</tt>`);
        } else {
            const text = part.trim();
            if (text) out.push(inlineMarkdown(text));
        }
    });
    return out.join('\n\n');
}

function hoverText(c: any): string {
    if (!c) return '';
    if (typeof c === 'string') return c;
    if (Array.isArray(c)) return c.map(hoverText).filter(Boolean).join('\n\n');
    if (typeof c.value === 'string')
        return c.language ? '```' + c.language + '\n' + c.value + '\n```' : c.value;
    return '';
}

const KINDS: Record<number, [string, string]> = {
    1: ['t', '#9a9996'], 2: ['m', '#62a0ea'], 3: ['ƒ', '#62a0ea'], 4: ['c', '#62a0ea'],
    5: ['f', '#57e389'], 6: ['v', '#57e389'], 7: ['C', '#f8e45c'], 8: ['I', '#f8e45c'],
    9: ['M', '#9a9996'], 10: ['p', '#57e389'], 11: ['u', '#9a9996'], 12: ['·', '#9a9996'],
    13: ['E', '#ffa348'], 14: ['k', '#c061cb'], 15: ['s', '#9a9996'], 16: ['#', '#ff7b63'],
    17: ['f', '#9a9996'], 18: ['r', '#9a9996'], 19: ['d', '#9a9996'], 20: ['e', '#ffa348'],
    21: ['K', '#57e389'], 22: ['S', '#f8e45c'], 23: ['!', '#9a9996'], 24: ['o', '#9a9996'],
    25: ['T', '#f8e45c'],
};

function kindBadge(kind?: number): string {
    const [ch, color] = KINDS[kind ?? 1] ?? KINDS[1];
    return `<span foreground="${color}" weight="bold" font_family="monospace">${esc(ch)}</span>`;
}

// 0 = exact-case prefix, 1 = prefix, 2 = subsequence (e.g. "ss" -> setState), -1 = no match
function matchScore(query: string, text: string): number {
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

let cssLoaded = false;
function ensureCss() {
    if (cssLoaded) return;
    cssLoaded = true;
    const css = `
        popover.fide-popup > contents { padding: 0; }
        popover.fide-popup list,
        popover.fide-popup scrolledwindow { background: transparent; }
        popover.fide-popup row { border-radius: 6px; margin: 2px 4px; }
    `;
    const provider = new Gtk.CssProvider();
    if ((provider as any).load_from_string) (provider as any).load_from_string(css);
    else (provider as any).load_from_data(css, -1);
    const display = Gdk.Display.get_default();
    if (display)
        Gtk.StyleContext.add_provider_for_display(display, provider, Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION);
}

// ---------------------------------------------------------------------------
// Intellisense: completion, signature help, hover and go-to-definition for one
// editor view.
// ---------------------------------------------------------------------------

export class Intellisense {
    private buffer: Gtk.TextBuffer;
    private disposed = false;
    private suppress = false; // true while we edit the buffer ourselves

    // completion
    private completion!: Gtk.Popover;
    private scroller!: Gtk.ScrolledWindow;
    private list!: Gtk.ListBox;
    private rows: Gtk.ListBoxRow[] = [];
    private rowItems = new Map<Gtk.ListBoxRow, CompletionItem>();
    private session: Session | null = null;
    private completionSeq = 0;
    private completionShown = false;
    private updateTimer = 0;

    // signature help
    private signature!: Gtk.Popover;
    private signatureLabel!: Gtk.Label;
    private signatureSeq = 0;
    private signatureShown = false;

    // hover
    private hover!: Gtk.Popover;
    private hoverLabel!: Gtk.Label;
    private hoverSeq = 0;
    private hoverTimer = 0;
    private hoverOrigin = { x: -100, y: -100 };

    constructor(
        private view: GtkSource.View,
        private uri: string,
        private host: IntellisenseHost,
    ) {
        ensureCss();
        this.buffer = view.get_buffer();
        this.buildCompletionUi();
        this.buildSignatureUi();
        this.buildHoverUi();

        this.buffer.connect('changed', () => {
            if (!this.suppress) this.scheduleUpdate();
        });
        this.buffer.connect('notify::cursor-position', () => this.onCursorMoved());

        const keys = new Gtk.EventControllerKey();
        keys.set_propagation_phase(Gtk.PropagationPhase.CAPTURE);
        keys.connect('key-pressed', (_c, keyval: number, _code: number, state: number) =>
            this.onKey(keyval, state));
        view.add_controller(keys);

        const motion = new Gtk.EventControllerMotion();
        motion.connect('motion', (_c, x: number, y: number) => this.onMotion(x, y));
        motion.connect('leave', () => this.hideHover());
        view.add_controller(motion);

        const click = new Gtk.GestureClick({ button: 1 });
        click.set_propagation_phase(Gtk.PropagationPhase.CAPTURE);
        click.connect('pressed', (g, _n: number, x: number, y: number) => {
            this.hideAll();
            const state = g.get_current_event_state();
            if (state & Gdk.ModifierType.CONTROL_MASK) {
                const iter = this.iterAtPoint(x, y);
                if (iter) void this.goToDefinition(iter);
            }
        });
        view.add_controller(click);

        const focus = new Gtk.EventControllerFocus();
        focus.connect('leave', () => this.hideAll());
        view.add_controller(focus);
    }

    dispose() {
        this.disposed = true;
        if (this.updateTimer) GLib.source_remove(this.updateTimer);
        if (this.hoverTimer) GLib.source_remove(this.hoverTimer);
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

    async goToDefinition(at?: Gtk.TextIter) {
        const lsp = this.host.lsp();
        if (!lsp?.ready) return;
        const iter = at ?? this.cursorIter();
        this.host.flush();
        try {
            const res: any = await lsp.request('textDocument/definition', {
                textDocument: { uri: this.uri },
                position: this.positionOf(iter),
            });
            const loc = Array.isArray(res) ? res[0] : res;
            if (!loc) return;
            const uri: string = loc.targetUri ?? loc.uri;
            const range: LspRange | undefined = loc.targetSelectionRange ?? loc.range ?? loc.targetRange;
            if (uri && range && !this.disposed)
                this.host.openLocation(uri, range.start.line, range.start.character);
        } catch (e) {
            console.debug('definition failed:', e);
        }
    }

    // ---- Small utilities ----

    private cursorIter(): Gtk.TextIter {
        return unwrapIter(this.buffer.get_iter_at_mark(this.buffer.get_insert()));
    }

    private lineBefore(iter: Gtk.TextIter): string {
        const start = iter.copy();
        start.set_line_offset(0);
        return this.buffer.get_text(start, iter, false);
    }

    private positionOf(iter: Gtk.TextIter): LspPosition {
        return { line: iter.get_line(), character: this.lineBefore(iter).length };
    }

    private pointAt(popover: Gtk.Popover, iter: Gtk.TextIter) {
        const r = this.view.get_iter_location(iter);
        const [wx, wy] = this.view.buffer_to_window_coords(Gtk.TextWindowType.WIDGET, r.x, r.y);
        popover.set_pointing_to(new Gdk.Rectangle({ x: wx, y: wy, width: 1, height: r.height }));
    }

    // The word under a widget-relative point, or null (whitespace, punctuation, past line end).
    private iterAtPoint(x: number, y: number): Gtk.TextIter | null {
        const [bx, by] = this.view.window_to_buffer_coords(
            Gtk.TextWindowType.WIDGET, Math.round(x), Math.round(y));
        const iter = unwrapIter((this.view as any).get_iter_at_location(bx, by)) as Gtk.TextIter;
        if (iter.ends_line()) return null;
        const r = this.view.get_iter_location(iter);
        if (bx < r.x || bx > r.x + r.width || by < r.y || by > r.y + r.height) return null;
        if (!WORD.test(String.fromCodePoint(iter.get_char()))) return null;
        return iter;
    }

    private hideAll() {
        this.hideCompletion();
        this.closeSignaturePopup();
        this.signatureSeq++;
        this.hideHover();
    }

    // ---- Update loop (typing) ----

    private scheduleUpdate() {
        if (this.updateTimer) GLib.source_remove(this.updateTimer);
        this.updateTimer = GLib.timeout_add(GLib.PRIORITY_DEFAULT, 90, () => {
            this.updateTimer = 0;
            this.update(false);
            return GLib.SOURCE_REMOVE;
        });
    }

    private update(manual: boolean) {
        if (this.disposed) return;
        const lsp = this.host.lsp();
        if (!lsp?.ready) return;
        if (!manual && !(this.view as any).has_focus) return;

        const cur = this.cursorIter();
        const before = this.lineBefore(cur);
        const prefix = WORD_END.exec(before)![0];
        const startChar = before.length - prefix.length;
        const afterDot = before.slice(0, startChar).endsWith('.');
        const last = before.slice(-1);

        if (last === '(' || last === ',' || this.signatureShown)
            void this.requestSignature(cur, before, last);

        if (!manual && (/^[0-9]/.test(prefix) || (prefix === '' && !afterDot))) {
            this.hideCompletion();
            return;
        }

        const pos = { line: cur.get_line(), character: before.length };
        const s = this.session;
        if (s && s.line === pos.line && s.startChar === startChar && !s.incomplete) {
            this.showFiltered(); // same word: filter what we already have
            return;
        }
        const dotTrigger = afterDot && prefix === '';
        void this.requestCompletion(pos, startChar, dotTrigger ? 2 : 1, dotTrigger ? '.' : undefined);
    }

    private onCursorMoved() {
        if (this.suppress || !this.session || !this.completionShown) return;
        const cur = this.cursorIter();
        const before = this.lineBefore(cur);
        const start = before.length - WORD_END.exec(before)![0].length;
        if (cur.get_line() !== this.session.line || start !== this.session.startChar)
            this.hideCompletion();
    }

    // ---- Completion ----

    private buildCompletionUi() {
        this.list = new Gtk.ListBox({
            selection_mode: Gtk.SelectionMode.SINGLE,
            can_focus: false,
            focusable: false,
        });
        this.list.connect('row-activated', (_l, row: Gtk.ListBoxRow) => {
            const item = this.rowItems.get(row);
            if (item) this.accept(item);
        });
        this.scroller = new Gtk.ScrolledWindow({
            child: this.list,
            hscrollbar_policy: Gtk.PolicyType.NEVER,
            width_request: 460,
            min_content_width: 460,
            max_content_height: 260,
            propagate_natural_height: true,
            can_focus: false,
            focusable: false,
        });
        this.completion = new Gtk.Popover({
            child: this.scroller,
            autohide: false,
            has_arrow: false,
            can_focus: false,
            halign: Gtk.Align.START,
            position: Gtk.PositionType.BOTTOM,
        });
        this.completion.add_css_class('fide-popup');
        this.completion.set_parent(this.view);
    }

    private async requestCompletion(
        pos: LspPosition, startChar: number, triggerKind: number, triggerCharacter?: string,
    ) {
        const lsp = this.host.lsp();
        if (!lsp?.ready) return;
        this.host.flush();
        const id = ++this.completionSeq;
        try {
            const res: any = await lsp.request('textDocument/completion', {
                textDocument: { uri: this.uri },
                position: pos,
                context: triggerCharacter ? { triggerKind, triggerCharacter } : { triggerKind },
            });
            if (this.disposed || id !== this.completionSeq) return; // stale
            const items: CompletionItem[] = Array.isArray(res) ? res : (res?.items ?? []);
            this.session = { line: pos.line, startChar, items, incomplete: !!res?.isIncomplete };
            this.showFiltered();
        } catch (e) {
            if (!this.disposed) console.debug('completion failed:', e);
        }
    }

    private showFiltered() {
        const s = this.session;
        if (!s) return;
        const cur = this.cursorIter();
        const before = this.lineBefore(cur);
        const prefix = WORD_END.exec(before)![0];
        if (cur.get_line() !== s.line || before.length - prefix.length !== s.startChar) {
            this.hideCompletion();
            return;
        }

        const ranked: { item: CompletionItem; score: number }[] = [];
        for (const item of s.items) {
            const score = matchScore(prefix, item.filterText ?? item.label);
            if (score >= 0) ranked.push({ item, score });
        }
        ranked.sort((a, b) =>
            a.score - b.score ||
            (a.item.sortText ?? a.item.label).localeCompare(b.item.sortText ?? b.item.label));
        const shown = ranked.slice(0, 80).map(r => r.item);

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

    private populate(items: CompletionItem[]) {
        let child: Gtk.Widget | null;
        while ((child = this.list.get_first_child()) !== null) this.list.remove(child);
        this.rows = [];
        this.rowItems.clear();

        for (const item of items) {
            const box = new Gtk.Box({
                spacing: 8, margin_start: 6, margin_end: 6, margin_top: 3, margin_bottom: 3,
            });
            box.append(new Gtk.Label({ use_markup: true, label: kindBadge(item.kind), width_chars: 2 }));
            box.append(new Gtk.Label({
                label: item.label, xalign: 0, hexpand: true,
                ellipsize: Pango.EllipsizeMode.END, max_width_chars: 40,
            }));
            if (item.detail) {
                const detail = new Gtk.Label({
                    label: item.detail, xalign: 1,
                    ellipsize: Pango.EllipsizeMode.END, max_width_chars: 28,
                });
                detail.add_css_class('dim-label');
                box.append(detail);
            }
            const row = new Gtk.ListBoxRow({ child: box, can_focus: false, focusable: false });
            this.rows.push(row);
            this.rowItems.set(row, item);
            this.list.append(row);
        }
        this.list.select_row(this.rows[0]);
        this.scroller.get_vadjustment().set_value(0);
    }

    private completionVisible(): boolean {
        return this.completionShown && this.rows.length > 0;
    }

    private closeCompletionPopup() {
        this.completionShown = false;
        this.completion.popdown();
    }

    private closeSignaturePopup() {
        this.signatureShown = false;
        this.signature.popdown();
    }

    private hideCompletion() {
        this.completionSeq++; // cancel anything in flight
        this.closeCompletionPopup();
        this.session = null;
    }

    private moveSelection(delta: number) {
        const n = this.rows.length;
        if (n === 0) return;
        const current = this.list.get_selected_row();
        const idx = current ? this.rows.indexOf(current) : -1;
        const next = this.rows[(idx + delta + n) % n];
        this.list.select_row(next);
        this.ensureVisible(next);
    }

    private ensureVisible(row: Gtk.ListBoxRow) {
        const adj = this.scroller.get_vadjustment();
        const [ok, rect] = (row as any).compute_bounds(this.list);
        if (!ok) return;
        const top: number = rect.get_y();
        const bottom: number = top + rect.get_height();
        if (top < adj.get_value()) adj.set_value(top);
        else if (bottom > adj.get_value() + adj.get_page_size())
            adj.set_value(bottom - adj.get_page_size());
    }

    private accept(item: CompletionItem) {
        const cur = this.cursorIter();
        const cursorPos = this.positionOf(cur);
        const startChar = this.session?.startChar ?? cursorPos.character;

        let range: LspRange;
        let newText: string;
        const te = item.textEdit;
        if (te) {
            newText = te.newText;
            range = 'range' in te ? te.range : te.replace;
        } else {
            newText = item.insertText ?? item.label;
            range = { start: { line: cursorPos.line, character: startChar }, end: cursorPos };
        }
        if (item.insertTextFormat === 2)
            newText = newText.replace(/\$\{\d+:([^}]*)\}/g, '$1').replace(/\$\d+/g, '');
        // The user may have typed more since the server computed the range.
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

        // Auto-imports etc. come as additional edits (often only after resolve).
        if (item.additionalTextEdits?.length) {
            this.applyEdits(item.additionalTextEdits);
        } else if (item.data !== undefined) {
            this.host.lsp()?.request('completionItem/resolve', item)
                .then((r: any) => {
                    if (!this.disposed && r?.additionalTextEdits?.length)
                        this.applyEdits(r.additionalTextEdits);
                })
                .catch(() => { /* optional */ });
        }
    }

    private applyEdits(edits: TextEdit[]) {
        const sorted = [...edits].sort((a, b) =>
            b.range.start.line - a.range.start.line ||
            b.range.start.character - a.range.start.character);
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

    private onKey(keyval: number, state: number): boolean {
        this.hideHover();
        const modified = (state & (Gdk.ModifierType.CONTROL_MASK | Gdk.ModifierType.ALT_MASK)) !== 0;

        if ((state & Gdk.ModifierType.CONTROL_MASK) && keyval === Gdk.KEY_space) {
            this.update(true);
            return true;
        }

        if (keyval === Gdk.KEY_Escape) {
            const had = this.completionShown || this.signatureShown;
            this.hideCompletion();
            this.closeSignaturePopup();
            this.signatureSeq++;
            return had;
        }
        if (!this.completionVisible() || modified) return false;

        switch (keyval) {
            case Gdk.KEY_Down: this.moveSelection(1); return true;
            case Gdk.KEY_Up: this.moveSelection(-1); return true;
            case Gdk.KEY_Return:
            case Gdk.KEY_KP_Enter:
            case Gdk.KEY_Tab: {
                const row = this.list.get_selected_row();
                const item = row ? this.rowItems.get(row) : undefined;
                if (item) {
                    this.accept(item);
                    return true;
                }
                return false;
            }
            default: return false;
        }
    }

    // ---- Signature help ----

    private buildSignatureUi() {
        this.signatureLabel = new Gtk.Label({
            use_markup: true, wrap: true, wrap_mode: Pango.WrapMode.WORD_CHAR,
            max_width_chars: 90, xalign: 0,
            margin_top: 6, margin_bottom: 6, margin_start: 10, margin_end: 10,
        });
        this.signature = new Gtk.Popover({
            child: this.signatureLabel,
            autohide: false,
            has_arrow: false,
            can_focus: false,
            can_target: false,
            halign: Gtk.Align.START,
            position: Gtk.PositionType.TOP,
        });
        this.signature.add_css_class('fide-popup');
        this.signature.set_parent(this.view);
    }

    private async requestSignature(cur: Gtk.TextIter, before: string, last: string) {
        const lsp = this.host.lsp();
        if (!lsp?.ready) return;
        this.host.flush();
        const id = ++this.signatureSeq;
        const isTrigger = last === '(' || last === ',';
        try {
            const help: any = await lsp.request('textDocument/signatureHelp', {
                textDocument: { uri: this.uri },
                position: { line: cur.get_line(), character: before.length },
                context: {
                    triggerKind: isTrigger ? 2 : 3,
                    ...(isTrigger ? { triggerCharacter: last } : {}),
                    isRetrigger: this.signatureShown,
                },
            });
            if (this.disposed || id !== this.signatureSeq) return;
            if (!help?.signatures?.length) {
                this.closeSignaturePopup();
                return;
            }
            const sig = help.signatures[help.activeSignature ?? 0] ?? help.signatures[0];
            const label: string = sig.label;
            const activeIndex: number = sig.activeParameter ?? help.activeParameter ?? -1;
            const param = sig.parameters?.[activeIndex];
            let hs = -1;
            let he = -1;
            if (param) {
                if (Array.isArray(param.label)) {
                    [hs, he] = param.label;
                } else if (typeof param.label === 'string') {
                    const i = label.indexOf(param.label);
                    if (i >= 0) { hs = i; he = i + param.label.length; }
                }
            }
            this.signatureLabel.set_markup(hs >= 0
                ? `${esc(label.slice(0, hs))}<b><u>${esc(label.slice(hs, he))}</u></b>${esc(label.slice(he))}`
                : esc(label));

            // Anchor at the call's opening parenthesis so it doesn't jitter while typing.
            const col = this.openParenColumn(before);
            const anchor = iterAtLsp(this.buffer, {
                line: cur.get_line(),
                character: col >= 0 ? col : before.length,
            });
            this.pointAt(this.signature, anchor);
            this.signatureShown = true;
            this.signature.popup();
        } catch (e) {
            if (!this.disposed) console.debug('signature help failed:', e);
        }
    }

    private openParenColumn(before: string): number {
        let depth = 0;
        for (let i = before.length - 1; i >= 0; i--) {
            const c = before[i];
            if (c === ')') depth++;
            else if (c === '(') {
                if (depth === 0) return i;
                depth--;
            }
        }
        return -1;
    }

    // ---- Hover ----

    private buildHoverUi() {
        this.hoverLabel = new Gtk.Label({
            use_markup: true, wrap: true, wrap_mode: Pango.WrapMode.WORD_CHAR,
            max_width_chars: 80, xalign: 0,
            margin_top: 8, margin_bottom: 8, margin_start: 10, margin_end: 10,
        });
        this.hover = new Gtk.Popover({
            child: this.hoverLabel,
            autohide: false,
            has_arrow: false,
            can_focus: false,
            can_target: false,
            halign: Gtk.Align.START,
            position: Gtk.PositionType.BOTTOM,
        });
        this.hover.add_css_class('fide-popup');
        this.hover.set_parent(this.view);
    }

    private hideHover() {
        if (this.hoverTimer) GLib.source_remove(this.hoverTimer);
        this.hoverTimer = 0;
        this.hoverSeq++;
        if (this.hover.get_visible()) this.hover.popdown();
    }

    private onMotion(x: number, y: number) {
        if (this.hover.get_visible() &&
            Math.abs(x - this.hoverOrigin.x) < 8 && Math.abs(y - this.hoverOrigin.y) < 8)
            return;
        this.hideHover();
        if (this.completionShown) return;
        this.hoverTimer = GLib.timeout_add(GLib.PRIORITY_DEFAULT, 450, () => {
            this.hoverTimer = 0;
            void this.requestHover(x, y);
            return GLib.SOURCE_REMOVE;
        });
    }

    private async requestHover(x: number, y: number) {
        const lsp = this.host.lsp();
        if (!lsp?.ready || this.disposed) return;
        const iter = this.iterAtPoint(x, y);
        if (!iter) return;
        this.host.flush();
        const id = ++this.hoverSeq;
        try {
            const res: any = await lsp.request('textDocument/hover', {
                textDocument: { uri: this.uri },
                position: this.positionOf(iter),
            });
            if (this.disposed || id !== this.hoverSeq) return;
            const text = hoverText(res?.contents).trim().slice(0, 2000);
            if (!text) return;
            this.hoverLabel.set_markup(markdownToPango(text));
            this.hoverOrigin = { x, y };
            this.pointAt(this.hover, iter);
            this.hover.popup();
        } catch (e) {
            if (!this.disposed) console.debug('hover failed:', e);
        }
    }
}