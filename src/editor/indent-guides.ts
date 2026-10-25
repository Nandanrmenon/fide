import GObject from 'gi://GObject';
import Gtk from 'gi://Gtk?version=4.0';
import GtkSource from 'gi://GtkSource?version=5';
import Graphene from 'gi://Graphene?version=1.0';
import Pango from 'gi://Pango';

const GUIDE_ALPHA = 0.14;

// Returns the indentation width in columns, or -1 for blank/whitespace-only lines.
function leadingColumns(text: string, tabWidth: number): number {
    let cols = 0;
    for (const ch of text) {
        if (ch === ' ') cols++;
        else if (ch === '\t') cols += tabWidth - (cols % tabWidth);
        else return cols;
    }
    return -1;
}

export class IndentGuideView extends GtkSource.View {
    static {
        GObject.registerClass(this);
    }

    vfunc_snapshot_layer(layer: Gtk.TextViewLayer, snapshot: Gtk.Snapshot) {
        // Let GtkSourceView draw current-line highlight, margins, etc. first.
        super.vfunc_snapshot_layer(layer, snapshot);
        if (layer === Gtk.TextViewLayer.BELOW_TEXT) this._drawGuides(snapshot);
    }

    private _drawGuides(snapshot: Gtk.Snapshot) {
        const tabWidth = this.get_tab_width();
        const indent = this.get_indent_width() > 0 ? this.get_indent_width() : tabWidth;

        const layout = this.create_pango_layout('0');
        const charW = layout.get_size()[0] / Pango.SCALE;
        if (charW <= 0) return;

        const visible = this.get_visible_rect();
        const bottom = visible.y + visible.height;
        const [first] = this.get_line_at_y(visible.y);
        const originX = this.get_iter_location(first).x;

        // Collect visible lines with their indentation.
        const buffer = this.get_buffer();
        const lines: { y: number; h: number; cols: number }[] = [];
        const cur = first.copy();
        for (;;) {
            const [y, h] = this.get_line_yrange(cur);
            if (y > bottom) break;
            const end = cur.copy();
            if (!end.ends_line()) end.forward_to_line_end();
            lines.push({ y, h, cols: leadingColumns(buffer.get_text(cur, end, false), tabWidth) });
            if (!cur.forward_line()) break;
        }

        // Blank lines inherit the smaller of the neighbouring indents, so guides don't break up.
        const prev: number[] = [];
        let last = 0;
        lines.forEach((l, i) => { if (l.cols >= 0) last = l.cols; prev[i] = last; });
        const next: number[] = [];
        last = 0;
        for (let i = lines.length - 1; i >= 0; i--) {
            if (lines[i].cols >= 0) last = lines[i].cols;
            next[i] = last;
        }

        const color = (this as any).get_color();
        color.alpha = GUIDE_ALPHA;

        lines.forEach((l, i) => {
            const cols = l.cols >= 0 ? l.cols : Math.min(prev[i], next[i]);
            for (let level = 0; level * indent < cols; level++) {
                const x = Math.round(originX + level * indent * charW);
                snapshot.append_color(color, new Graphene.Rect().init(x, l.y, 1, l.h));
            }
        });
    }
}