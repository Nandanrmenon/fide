import Gdk from 'gi://Gdk?version=4.0';
import Gtk from 'gi://Gtk?version=4.0';
import Pango from 'gi://Pango';
import type GtkSource from 'gi://GtkSource?version=5';
import type { Diagnostic } from '../lsp/client.js';

function ensureTag(buffer: Gtk.TextBuffer, name: string, color: string): Gtk.TextTag {
    const existing = buffer.get_tag_table().lookup(name);
    if (existing) return existing;
    const rgba = new Gdk.RGBA();
    rgba.parse(color);
    // GTK4 has no create_tag() in GJS; build the tag and add it to the table.
    const tag = new Gtk.TextTag({
        name,
        underline: Pango.Underline.ERROR,
        underline_rgba: rgba,
    });
    buffer.get_tag_table().add(tag);
    return tag;
}

// GTK 4.20 changed this method from returning an iter to returning [ok, iter].
// This helper works with both.
function iterAt(buffer: Gtk.TextBuffer, line: number, ch: number): Gtk.TextIter {
    const r: any = (buffer as any).get_iter_at_line_offset(line, ch);
    return Array.isArray(r) ? r[1] : r;
}

export function applyDiagnostics(buffer: GtkSource.Buffer, diagnostics: Diagnostic[]) {
    const errorTag = ensureTag(buffer, 'lsp-error', '#e01b24');
    const warnTag = ensureTag(buffer, 'lsp-warning', '#e5a50a');

    const [start, end] = buffer.get_bounds();
    buffer.remove_tag(errorTag, start, end);
    buffer.remove_tag(warnTag, start, end);

    const lines = buffer.get_line_count();
    for (const d of diagnostics) {
        if (d.range.start.line >= lines) continue;
        const s = iterAt(buffer, d.range.start.line, d.range.start.character);
        const e = d.range.end.line >= lines
            ? buffer.get_end_iter()
            : iterAt(buffer, d.range.end.line, d.range.end.character);
        if (s.equal(e)) e.forward_char(); // make zero-width ranges visible
        // Only errors get the red tag; everything else uses the warning color.
        buffer.apply_tag(d.severity === 1 || d.severity === undefined ? errorTag : warnTag, s, e);
    }
}