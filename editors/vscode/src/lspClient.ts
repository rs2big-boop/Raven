import { ChildProcessWithoutNullStreams, spawn } from 'child_process';
import * as vscode from 'vscode';
import { RpcFrameDecoder, encodeRpcFrame } from './rpcFraming';

export type LspStatus = 'stopped' | 'starting' | 'ready' | 'error';

interface PendingRequest {
    resolve: (value: unknown) => void;
    reject: (reason?: unknown) => void;
    timer: ReturnType<typeof setTimeout>;
}

interface LspDiagnostic {
    range: {
        start: { line: number; character: number };
        end: { line: number; character: number };
    };
    severity?: number;
    message: string;
}

interface LspCompletionItem {
    label: string;
    kind?: number;
    detail?: string;
    documentation?: string;
}

/**
 * Minimal stdio JSON-RPC client for `raven lsp`.
 * Mirrors the cpptools pattern: one language engine process + editor glue.
 */
export class RavenLanguageClient implements vscode.Disposable {
    private process: ChildProcessWithoutNullStreams | null = null;
    private nextId = 1;
    private readonly pending = new Map<number, PendingRequest>();
    private readonly decoder = new RpcFrameDecoder();
    private readonly changes = new Map<string, { document: vscode.TextDocument; timer: ReturnType<typeof setTimeout> }>();
    private readonly diagnostics: vscode.DiagnosticCollection;
    private ready = false;
    private generation = 0;
    private onStatus: ((state: LspStatus, detail: string) => void) | null = null;

    constructor(private readonly output: vscode.OutputChannel) {
        this.diagnostics = vscode.languages.createDiagnosticCollection('raven');
    }

    setStatusHandler(handler: (state: LspStatus, detail: string) => void): void {
        this.onStatus = handler;
    }

    isReady(): boolean {
        return this.ready;
    }

    async start(command: string, args: string[] = ['lsp']): Promise<boolean> {
        this.stop();const generation=this.generation;
        this.setStatus('starting', 'Starting Raven Language Server…');
        let child: ChildProcessWithoutNullStreams;
        try { child = spawn(command, args, { stdio: ['pipe', 'pipe', 'pipe'] }); }
        catch (err) { this.setStatus('error', String(err)); throw err; }
        this.process = child;
        child.stdout.on('data', (chunk: Buffer) => {
            if (this.process !== child) { return; }
            try { for (const message of this.decoder.push(chunk)) this.handleMessage(message); }
            catch (err) { this.fail(child, new Error(`Invalid LSP frame: ${String(err)}`)); }
        });
        child.stderr.on('data', (chunk: Buffer) => { if (this.process === child) this.output.appendLine(`[lsp stderr] ${chunk.toString()}`); });
        child.on('error', (err: Error) => this.fail(child, err));
        child.stdin.on('error', (err: Error) => this.fail(child, err));
        child.on('exit', (code, signal) => this.fail(child, new Error(`LSP exited (code=${code}, signal=${signal})`)));
        try {
            await this.request('initialize', {
                processId: process.pid,
                clientInfo: { name: 'raven-vscode' },
                capabilities: {
                    general: { positionEncodings: ['utf-16'] },
                    textDocument: {
                        synchronization: { dynamicRegistration: false, didSave: false },
                        completion: { completionItem: { snippetSupport: true } },
                        hover: { contentFormat: ['markdown', 'plaintext'] },
                        formatting: { dynamicRegistration: false }, documentSymbol: { hierarchicalDocumentSymbolSupport: false }
                    },
                    workspace: { workspaceFolders: true }
                },
                rootUri: vscode.workspace.workspaceFolders?.[0]?.uri.toString() ?? null,
                workspaceFolders: (vscode.workspace.workspaceFolders ?? []).map(folder => ({uri: folder.uri.toString(),name: folder.name}))
            });
        } catch (err) {
            // Another restart may already own the client. Its pending
            // requests, decoder and process must never be cleared here.
            if(this.generation!==generation)return false;
            if (this.process === child) this.fail(child, err instanceof Error ? err : new Error(String(err)));
            throw err;
        }
        if (this.process !== child) return false;
        this.notify('initialized', {});this.ready = true;
        this.setStatus('ready', 'IntelliSense ready');this.output.appendLine('Raven Language Server initialized.');
        return true;
    }

    private clearPending(reason: Error): void {
        for (const pending of this.pending.values()) { clearTimeout(pending.timer);pending.reject(reason); }
        this.pending.clear();
        for (const change of this.changes.values()) clearTimeout(change.timer);
        this.changes.clear();this.decoder.reset();this.diagnostics.clear();
    }
    private fail(child: ChildProcessWithoutNullStreams, err: Error): void {
        if (this.process !== child) return;
        this.process = null;this.ready = false;this.clearPending(err);
        this.output.appendLine(err.message);this.setStatus('error',err.message);
        try {child.kill();} catch { /* exited */ }
    }
    stop(): void {
        ++this.generation;const child=this.process;this.process=null;this.ready=false;
        this.clearPending(new Error('Language client stopped'));
        if (child){try {child.kill();}catch { /* exited */ }}
        this.setStatus('stopped','Language server stopped');
    }

    dispose(): void {
        this.stop();
        this.diagnostics.dispose();
    }

    didOpen(document: vscode.TextDocument): void {
        if (!this.ready || document.languageId !== 'raven') {
            return;
        }
        this.notify('textDocument/didOpen', {
            textDocument: {
                uri: document.uri.toString(),
                languageId: 'raven',
                version: document.version,
                text: document.getText()
            }
        });
    }

    didChange(document: vscode.TextDocument): void {
        if (!this.ready || document.languageId !== 'raven') return;
        const uri=document.uri.toString();const previous=this.changes.get(uri);if(previous)clearTimeout(previous.timer);
        const timer=setTimeout(()=>this.flushDocument(document),80);
        this.changes.set(uri,{document,timer});
    }
    private flushDocument(document: vscode.TextDocument): void {
        const uri=document.uri.toString(),pending=this.changes.get(uri);
        if(!pending)return;
        clearTimeout(pending.timer);this.changes.delete(uri);
        if(this.ready)this.notify('textDocument/didChange',{textDocument:{uri,version:document.version},contentChanges:[{text:document.getText()}]});
    }

    didClose(document: vscode.TextDocument): void {
        if (!this.ready || document.languageId !== 'raven') {
            return;
        }
        const pending=this.changes.get(document.uri.toString());if(pending){clearTimeout(pending.timer);this.changes.delete(document.uri.toString());}
        this.notify('textDocument/didClose', {
            textDocument: { uri: document.uri.toString() }
        });
        this.diagnostics.delete(document.uri);
    }

    async completion(
        document: vscode.TextDocument,
        position: vscode.Position
    ): Promise<vscode.CompletionItem[]> {
        if (!this.ready) {
            return [];
        }

        this.flushDocument(document);
        const result = await this.request('textDocument/completion', {
            textDocument: { uri: document.uri.toString() },
            position: { line: position.line, character: position.character }
        });

        const items = Array.isArray(result)
            ? (result as LspCompletionItem[])
            : (((result as { items?: LspCompletionItem[] } | null)?.items) ?? []);

        return items.map((item) => {
            const completion = new vscode.CompletionItem(item.label, this.completionKind(item.kind));
            completion.detail = item.detail;
            if (item.documentation) {
                completion.documentation = item.documentation;
            }
            return completion;
        });
    }

    async hover(
        document: vscode.TextDocument,
        position: vscode.Position
    ): Promise<vscode.Hover | null> {
        if (!this.ready) {
            return null;
        }

        this.flushDocument(document);
        const result = await this.request('textDocument/hover', {
            textDocument: { uri: document.uri.toString() },
            position: { line: position.line, character: position.character }
        }) as { contents?: unknown } | null;

        if (!result?.contents) {
            return null;
        }

        const contents = result.contents;
        let value = '';
        if (typeof contents === 'string') {
            value = contents;
        } else if (Array.isArray(contents)) {
            const first = contents[0] as { value?: string } | string | undefined;
            value = typeof first === 'string' ? first : (first?.value ?? '');
        } else if (typeof contents === 'object' && contents !== null && 'value' in contents) {
            value = String((contents as { value: unknown }).value);
        }

        return new vscode.Hover(new vscode.MarkdownString(value));
    }

    async formatting(document: vscode.TextDocument, options: vscode.FormattingOptions = { tabSize: 4, insertSpaces: true }): Promise<vscode.TextEdit[]> {
        if (!this.ready) {
            return [];
        }

        this.flushDocument(document);const version=document.version;
        const result = await this.request('textDocument/formatting', {
            textDocument: { uri: document.uri.toString() },
            options: { tabSize: options.tabSize, insertSpaces: options.insertSpaces }
        });

        if (!Array.isArray(result)||document.version!==version) {
            return [];
        }

        return (result as Array<{
            range: {
                start: { line: number; character: number };
                end: { line: number; character: number };
            };
            newText: string;
        }>).map((edit) => {
            const range = new vscode.Range(
                edit.range.start.line,
                edit.range.start.character,
                edit.range.end.line,
                edit.range.end.character
            );
            return vscode.TextEdit.replace(range, edit.newText);
        });
    }

    async symbols(document: vscode.TextDocument): Promise<vscode.SymbolInformation[]> {
        if(!this.ready)return [];
        this.flushDocument(document);
        const result=await this.request('textDocument/documentSymbol',{textDocument:{uri:document.uri.toString()}});
        if(!Array.isArray(result))return [];
        return (result as Array<{name:string;kind:number;location:{uri:string;range:LspDiagnostic['range']}}>).filter(item=>item.location?.uri===document.uri.toString()&&typeof item.name==='string'&&Number.isInteger(item.kind)&&item.kind>=1&&item.kind<=26).map(item=>{
            const r=item.location.range;const range=new vscode.Range(r.start.line,r.start.character,r.end.line,r.end.character);
            return new vscode.SymbolInformation(item.name,(item.kind-1) as vscode.SymbolKind,'',new vscode.Location(document.uri,range));
        });
    }

    setSquigglesEnabled(enabled: boolean): void {
        if (!enabled) {
            this.diagnostics.clear();
        }
    }

    private setStatus(state: LspStatus, detail: string): void {
        this.onStatus?.(state, detail);
    }

    private request(method: string, params: unknown): Promise<unknown> {
        if (!this.process?.stdin.writable) {
            return Promise.reject(new Error('Language server is not running'));
        }

        const id = this.nextId++;
        const message = { jsonrpc: '2.0', id, method, params };

        return new Promise((resolve,reject)=>{
            const timer=setTimeout(()=>{if(this.pending.delete(id))reject(new Error(`LSP request timed out: ${method}`));},15000);
            this.pending.set(id,{resolve,reject,timer});
            try {this.send(message);}catch(err){clearTimeout(timer);this.pending.delete(id);reject(err);}
        });
    }

    private notify(method: string, params: unknown): void {
        if (!this.process?.stdin.writable) {
            return;
        }
        try { this.send({ jsonrpc: '2.0', method, params }); } catch(err) { this.output.appendLine(`LSP notification skipped: ${String(err)}`); }
    }

    private send(message: unknown): void {
        if(!this.process?.stdin.writable)throw new Error('Language server is not running');
        this.process.stdin.write(encodeRpcFrame(message));
    }

    private handleMessage(raw: unknown): void {
        if(typeof raw!=='object'||raw===null||Array.isArray(raw))return;
        const message=raw as Record<string,unknown>;if(message.jsonrpc!=='2.0')return;
        if (Object.prototype.hasOwnProperty.call(message, 'id') &&
            (Object.prototype.hasOwnProperty.call(message, 'result') ||
             Object.prototype.hasOwnProperty.call(message, 'error'))) {
            if(typeof message.id!=='number'||!Number.isSafeInteger(message.id))return;
            const id = message.id;
            const pending = this.pending.get(id);
            if (!pending) {
                return;
            }
            this.pending.delete(id);clearTimeout(pending.timer);
            if (message.error) {
                const error = message.error as { message?: string };
                pending.reject(new Error(error.message || 'LSP error'));
            } else {
                pending.resolve(message.result);
            }
            return;
        }

        if (message.method === 'textDocument/publishDiagnostics') {
            this.publishDiagnostics(message.params as {
                uri?: string;
                diagnostics?: LspDiagnostic[];
            });
        }
    }

    private publishDiagnostics(params: { uri?: string; diagnostics?: LspDiagnostic[] }): void {
        if (!params?.uri) {
            return;
        }

        const config = vscode.workspace.getConfiguration('raven');
        if (config.get<string>('errorSquiggles') === 'disabled') {
            this.diagnostics.delete(vscode.Uri.parse(params.uri));
            return;
        }

        const diagnostics = (params.diagnostics ?? []).map((diagnostic) => {
            const range = new vscode.Range(
                diagnostic.range.start.line,
                diagnostic.range.start.character,
                diagnostic.range.end.line,
                diagnostic.range.end.character
            );
            const severity = diagnostic.severity === 1
                ? vscode.DiagnosticSeverity.Error
                : diagnostic.severity === 2
                    ? vscode.DiagnosticSeverity.Warning
                    : vscode.DiagnosticSeverity.Information;
            const item = new vscode.Diagnostic(range, diagnostic.message, severity);
            item.source = 'raven';
            return item;
        });

        this.diagnostics.set(vscode.Uri.parse(params.uri), diagnostics);
    }

    private completionKind(kind?: number): vscode.CompletionItemKind {
        switch (kind) {
            case 3:
                return vscode.CompletionItemKind.Function;
            case 6:
                return vscode.CompletionItemKind.Variable;
            case 7:
                return vscode.CompletionItemKind.Class;
            case 14:
                return vscode.CompletionItemKind.Keyword;
            default:
                return vscode.CompletionItemKind.Text;
        }
    }
}
