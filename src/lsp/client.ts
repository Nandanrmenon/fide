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
// Handles a request sent BY the server; the return value is the reply.
type RequestHandler = (params: any) => any;

const CODE_ACTION_KINDS = [
    '', 'quickfix', 'refactor', 'refactor.extract', 'refactor.inline',
    'refactor.rewrite', 'source', 'source.organizeImports', 'source.fixAll',
];

export class LspClient {
    private proc: Gio.Subprocess | null = null;
    private stdin!: Gio.OutputStream;
    private stdout!: Gio.DataInputStream;
    private nextId = 1;
    private pending = new Map<number, { resolve: (v: any) => void; reject: (e: Error) => void }>();
    private handlers = new Map<string, Handler>();
    private requestHandlers = new Map<string, RequestHandler>();
    private writeQueue: Promise<void> = Promise.resolve();
    private versions = new Map<string, number>();
    private stdinClosed = false;
    private stopping = false;
    // True once the server has answered `initialize`. Requests before then fail.
    ready = false;
    // Documents opened before the server was ready; sent as soon as it is.
    private pendingDocs = new Map<string, string>();
    private onExitCallback?: () => void;

    constructor(private argv: string[], private rootUri: string) { }

    onNotification(method: string, handler: Handler) {
        this.handlers.set(method, handler);
    }

    // Register a handler for a request the server sends to us (e.g. workspace/applyEdit).
    onRequest(method: string, handler: RequestHandler) {
        this.requestHandlers.set(method, handler);
    }

    onServerExit(cb: () => void) {
        this.onExitCallback = cb;
    }

    async start() {
        this.proc = Gio.Subprocess.new(
            this.argv,
            Gio.SubprocessFlags.STDIN_PIPE |
            Gio.SubprocessFlags.STDOUT_PIPE |
            Gio.SubprocessFlags.STDERR_PIPE);

        // Log why the process ended (exit code or signal).
        const proc = this.proc;
        proc.wait_async(null, (p, res) => {
            try {
                p!.wait_finish(res);
                const how = p!.get_if_exited()
                    ? `exit ${p!.get_exit_status()}`
                    : `signal ${p!.get_term_sig()}`;
                console.error(`[dart ls] process ended: ${how}`);
            } catch (e) {
                console.error('[dart ls] wait failed:', e);
            }
        });

        void this.drainStderr();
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
                initializationOptions: {
                    suggestFromUnimportedLibraries: true,
                },
                workspace: {
                    applyEdit: true,
                    workspaceEdit: { documentChanges: false },
                },
                textDocument: {
                    synchronization: { didSave: true },
                    publishDiagnostics: {},
                    completion: {
                        contextSupport: true,
                        completionItem: {
                            snippetSupport: true,
                            documentationFormat: ['markdown', 'plaintext'],
                            resolveSupport: {
                                properties: ['additionalTextEdits', 'documentation', 'detail'],
                            },
                        },
                    },
                    hover: { contentFormat: ['markdown', 'plaintext'] },
                    signatureHelp: {
                        signatureInformation: {
                            documentationFormat: ['markdown', 'plaintext'],
                            parameterInformation: { labelOffsetSupport: true },
                            activeParameterSupport: true,
                        },
                    },
                    definition: { linkSupport: true },
                    codeAction: {
                        dataSupport: true,
                        resolveSupport: { properties: ['edit'] },
                        codeActionLiteralSupport: {
                            codeActionKind: { valueSet: CODE_ACTION_KINDS },
                        },
                    },
                },
            },
        });
        this.notify('initialized', {});
        this.ready = true;
        for (const [uri, text] of this.pendingDocs) this.didOpen(uri, text);
        this.pendingDocs.clear();
    }

    // ---- Document sync ----
    didOpen(uri: string, text: string) {
        if (!this.ready) { this.pendingDocs.set(uri, text); return; }
        this.versions.set(uri, 1);
        this.notify('textDocument/didOpen', {
            textDocument: { uri, languageId: 'dart', version: 1, text },
        });
    }

    // Sends the full text each time. Simple and accepted by the Dart server.
    didChange(uri: string, text: string) {
        if (!this.ready) {
            if (this.pendingDocs.has(uri)) this.pendingDocs.set(uri, text);
            return;
        }
        // Never send a change for a document the server doesn't know about.
        if (!this.versions.has(uri)) return;
        const version = this.versions.get(uri)! + 1;
        this.versions.set(uri, version);
        this.notify('textDocument/didChange', {
            textDocument: { uri, version },
            contentChanges: [{ text }],
        });
    }

    didClose(uri: string) {
        if (!this.ready) { this.pendingDocs.delete(uri); return; }
        this.versions.delete(uri);
        this.notify('textDocument/didClose', { textDocument: { uri } });
    }

    async stop() {
        this.stopping = true; // an intentional stop must not trigger the restart callback
        const wasReady = this.ready;
        this.ready = false;
        if (this.proc && wasReady && !this.stdinClosed) {
            const timeout = new Promise<void>(resolve =>
                GLib.timeout_add(GLib.PRIORITY_DEFAULT, 1000, () => { resolve(); return GLib.SOURCE_REMOVE; }));
            try { await Promise.race([this.request('shutdown', undefined), timeout]); } catch { /* ignore */ }
            this.notify('exit', undefined);
        }
        this.proc?.force_exit();
        this.proc = null;
    }

    // ---- JSON-RPC plumbing ----
    request(method: string, params: any): Promise<any> {
        const id = this.nextId++;
        return new Promise((resolve, reject) => {
            if (this.stdinClosed) {
                reject(new Error('LSP connection closed'));
                return;
            }
            this.pending.set(id, { resolve, reject });
            this.send({ jsonrpc: '2.0', id, method, params });
        });
    }

    notify(method: string, params: any) {
        this.send({ jsonrpc: '2.0', method, params });
    }

    private send(obj: any) {
        if (this.stdinClosed) return;
        const body = new TextEncoder().encode(JSON.stringify(obj));
        const header = new TextEncoder().encode(`Content-Length: ${body.length}\r\n\r\n`);
        const data = new Uint8Array(header.length + body.length);
        data.set(header);
        data.set(body, header.length);
        // Serialize writes so messages never interleave.
        this.writeQueue = this.writeQueue
            .then(() => {
                if (this.stdinClosed) return;
                return this.stdin.write_all_async(data, GLib.PRIORITY_DEFAULT, null);
            })
            .then(() => { })
            .catch(e => {
                // A failed write means the pipe is gone; stop writing instead of spamming errors.
                this.stdinClosed = true;
                console.error('LSP write failed:', e);
            });
    }

    private async drainStderr() {
        const err = new Gio.DataInputStream({
            base_stream: this.proc!.get_stderr_pipe()!,
            close_base_stream: true,
        });
        try {
            for (; ;) {
                const [line] = await (err as any).read_line_async(GLib.PRIORITY_DEFAULT, null);
                if (line === null) return;
                console.error('[dart ls]', new TextDecoder().decode(line));
            }
        } catch { /* closed */ }
    }

    private async readLoop() {
        try {
            for (; ;) {
                let length = -1;
                for (; ;) {
                    const [line] = await (this.stdout as any).read_line_async(GLib.PRIORITY_DEFAULT, null);
                    if (line === null) {
                        console.error('LSP: stdout EOF (server closed its output)');
                        return;
                    }
                    const text = new TextDecoder().decode(line).trim();
                    if (text === '') break;
                    const m = /^Content-Length:\s*(\d+)/i.exec(text);
                    if (m) length = parseInt(m[1], 10);
                }
                if (length < 0) continue;
                const body = await this.readExact(length);

                // A single bad message must not kill the whole connection.
                let msg: any;
                try {
                    msg = JSON.parse(new TextDecoder().decode(body));
                } catch (e) {
                    console.error('LSP: could not parse message, skipping:', e);
                    continue;
                }
                this.dispatch(msg);
            }
        } catch (e) {
            console.error('LSP read loop ended:', e);
        } finally {
            this.ready = false;
            this.stdinClosed = true;
            for (const p of this.pending.values()) p.reject(new Error('LSP connection closed'));
            this.pending.clear();
            if (!this.stopping && this.onExitCallback) this.onExitCallback();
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
            let result: any = null;
            try {
                const custom = this.requestHandlers.get(msg.method);
                if (custom) result = custom(msg.params);
                else if (msg.method === 'workspace/configuration')
                    result = (msg.params?.items ?? []).map(() => null);
                else if (msg.method === 'workspace/applyEdit')
                    result = { applied: false };
            } catch (e) {
                console.error(`LSP request handler for ${msg.method} failed:`, e);
                if (msg.method === 'workspace/applyEdit') result = { applied: false };
            }
            this.send({ jsonrpc: '2.0', id: msg.id, result });
        } else if (msg.method !== undefined) {
            // A failing handler must never kill the read loop.
            try {
                this.handlers.get(msg.method)?.(msg.params);
            } catch (e) {
                console.error(`LSP handler for ${msg.method} failed:`, e);
            }
        } else if (msg.id !== undefined) {
            const p = this.pending.get(msg.id);
            if (!p) return;
            this.pending.delete(msg.id);
            if (msg.error) p.reject(new Error(msg.error.message));
            else p.resolve(msg.result);
        }
    }

    async codeAction(uri: string, range: { start: Position; end: Position }, diagnostics: any[] = []): Promise<any[]> {
        if (!this.ready) return [];
        try {
            const res = await this.request('textDocument/codeAction', {
                textDocument: { uri },
                range,
                context: { diagnostics, only: ['refactor', 'quickfix', 'source'] },
            });
            return Array.isArray(res) ? res : [];
        } catch (e) {
            console.debug('codeAction failed:', e);
            return [];
        }
    }

    async executeCommand(command: string, arguments_?: any[]): Promise<any> {
        return await this.request('workspace/executeCommand', {
            command,
            arguments: arguments_,
        });
    }
}