import Gio from 'gi://Gio';
import GLib from 'gi://GLib';

// Turn the callback-style async methods we use into Promises.
const g = Gio as any;
g._promisify(Gio.DataInputStream.prototype, 'read_line_async', 'read_line_finish');
g._promisify(Gio.InputStream.prototype, 'read_bytes_async', 'read_bytes_finish');
g._promisify(Gio.OutputStream.prototype, 'write_all_async', 'write_all_finish');

export interface Position { line: number; character: number }
export interface Diagnostic {
    range: { start: Position; end: Position };
    severity?: number; // 1 error, 2 warning, 3 info, 4 hint
    message: string;
    source?: string;
    code?: string | number;
}

type Handler = (params: any) => void;

export class LspClient {
    private proc: Gio.Subprocess | null = null;
    private stdin!: Gio.OutputStream;
    private stdout!: Gio.DataInputStream;
    private nextId = 1;
    private pending = new Map<number, { resolve: (v: any) => void; reject: (e: Error) => void }>();
    private handlers = new Map<string, Handler>();
    private writeQueue: Promise<void> = Promise.resolve();
    private versions = new Map<string, number>();

    constructor(private argv: string[], private rootUri: string) {}

    onNotification(method: string, handler: Handler) {
        this.handlers.set(method, handler);
    }

    async start() {
        this.proc = Gio.Subprocess.new(
            this.argv,
            Gio.SubprocessFlags.STDIN_PIPE |
            Gio.SubprocessFlags.STDOUT_PIPE |
            Gio.SubprocessFlags.STDERR_SILENCE);
        this.stdin = this.proc.get_stdin_pipe()!;
        this.stdout = new Gio.DataInputStream({
            base_stream: this.proc.get_stdout_pipe()!,
            close_base_stream: true,
        });

        void this.readLoop();

        await this.request('initialize', {
            processId: null,
            rootUri: this.rootUri,
            workspaceFolders: [{ uri: this.rootUri, name: 'project' }],
            capabilities: {
                textDocument: {
                    synchronization: { didSave: true },
                    publishDiagnostics: {},
                    completion: { completionItem: { snippetSupport: false } },
                    hover: { contentFormat: ['markdown', 'plaintext'] },
                },
            },
        });
        this.notify('initialized', {});
    }

    // ---- Document sync ----
    didOpen(uri: string, text: string) {
        this.versions.set(uri, 1);
        this.notify('textDocument/didOpen', {
            textDocument: { uri, languageId: 'dart', version: 1, text },
        });
    }

    // Sends the full text each time. Simple and accepted by the Dart server.
    didChange(uri: string, text: string) {
        const version = (this.versions.get(uri) ?? 1) + 1;
        this.versions.set(uri, version);
        this.notify('textDocument/didChange', {
            textDocument: { uri, version },
            contentChanges: [{ text }],
        });
    }

    didClose(uri: string) {
        this.versions.delete(uri);
        this.notify('textDocument/didClose', { textDocument: { uri } });
    }

    async stop() {
        try { await this.request('shutdown', undefined); } catch { /* ignore */ }
        this.notify('exit', undefined);
        this.proc?.force_exit();
        this.proc = null;
    }

    // ---- JSON-RPC plumbing ----
    request(method: string, params: any): Promise<any> {
        const id = this.nextId++;
        return new Promise((resolve, reject) => {
            this.pending.set(id, { resolve, reject });
            this.send({ jsonrpc: '2.0', id, method, params });
        });
    }

    notify(method: string, params: any) {
        this.send({ jsonrpc: '2.0', method, params });
    }

    private send(obj: any) {
        const body = new TextEncoder().encode(JSON.stringify(obj));
        const header = new TextEncoder().encode(`Content-Length: ${body.length}\r\n\r\n`);
        const data = new Uint8Array(header.length + body.length);
        data.set(header);
        data.set(body, header.length);
        // Serialize writes so messages never interleave.
        this.writeQueue = this.writeQueue
            .then(() => this.stdin.write_all_async(data, GLib.PRIORITY_DEFAULT, null))
            .then(() => {})
            .catch(e => console.error('LSP write failed:', e));
    }

    private async readLoop() {
        try {
            for (;;) {
                let length = -1;
                for (;;) {
                    const [line] = await (this.stdout as any).read_line_async(GLib.PRIORITY_DEFAULT, null);
                    if (line === null) return; // EOF
                    const text = new TextDecoder().decode(line).trim();
                    if (text === '') break;
                    const m = /^Content-Length:\s*(\d+)/i.exec(text);
                    if (m) length = parseInt(m[1], 10);
                }
                if (length < 0) continue;
                const body = await this.readExact(length);
                this.dispatch(JSON.parse(new TextDecoder().decode(body)));
            }
        } catch (e) {
            console.error('LSP read loop ended:', e);
        }
    }

    private async readExact(n: number): Promise<Uint8Array> {
        const out = new Uint8Array(n);
        let got = 0;
        while (got < n) {
            const bytes: GLib.Bytes = await (this.stdout as any)
                .read_bytes_async(n - got, GLib.PRIORITY_DEFAULT, null);
            const chunk = bytes.toArray();
            if (chunk.length === 0) throw new Error('LSP stream closed');
            out.set(chunk, got);
            got += chunk.length;
        }
        return out;
    }

    private dispatch(msg: any) {
        if (msg.method !== undefined && msg.id !== undefined) {
            // Request from the server: answer it or the server may stall.
            const result = msg.method === 'workspace/configuration'
                ? (msg.params?.items ?? []).map(() => null)
                : null;
            this.send({ jsonrpc: '2.0', id: msg.id, result });
        } else if (msg.method !== undefined) {
            this.handlers.get(msg.method)?.(msg.params);
        } else if (msg.id !== undefined) {
            const p = this.pending.get(msg.id);
            if (!p) return;
            this.pending.delete(msg.id);
            if (msg.error) p.reject(new Error(msg.error.message));
            else p.resolve(msg.result);
        }
    }
}
