"use strict";
var __createBinding = (this && this.__createBinding) || (Object.create ? (function(o, m, k, k2) {
    if (k2 === undefined) k2 = k;
    var desc = Object.getOwnPropertyDescriptor(m, k);
    if (!desc || ("get" in desc ? !m.__esModule : desc.writable || desc.configurable)) {
      desc = { enumerable: true, get: function() { return m[k]; } };
    }
    Object.defineProperty(o, k2, desc);
}) : (function(o, m, k, k2) {
    if (k2 === undefined) k2 = k;
    o[k2] = m[k];
}));
var __setModuleDefault = (this && this.__setModuleDefault) || (Object.create ? (function(o, v) {
    Object.defineProperty(o, "default", { enumerable: true, value: v });
}) : function(o, v) {
    o["default"] = v;
});
var __importStar = (this && this.__importStar) || (function () {
    var ownKeys = function(o) {
        ownKeys = Object.getOwnPropertyNames || function (o) {
            var ar = [];
            for (var k in o) if (Object.prototype.hasOwnProperty.call(o, k)) ar[ar.length] = k;
            return ar;
        };
        return ownKeys(o);
    };
    return function (mod) {
        if (mod && mod.__esModule) return mod;
        var result = {};
        if (mod != null) for (var k = ownKeys(mod), i = 0; i < k.length; i++) if (k[i] !== "default") __createBinding(result, mod, k[i]);
        __setModuleDefault(result, mod);
        return result;
    };
})();
Object.defineProperty(exports, "__esModule", { value: true });
exports.RavenLanguageClient = void 0;
const child_process_1 = require("child_process");
const vscode = __importStar(require("vscode"));
const rpcFraming_1 = require("./rpcFraming");
/**
 * Minimal stdio JSON-RPC client for `raven lsp`.
 * Mirrors the cpptools pattern: one language engine process + editor glue.
 */
class RavenLanguageClient {
    constructor(output) {
        this.output = output;
        this.process = null;
        this.nextId = 1;
        this.pending = new Map();
        this.decoder = new rpcFraming_1.RpcFrameDecoder();
        this.changes = new Map();
        this.ready = false;
        this.generation = 0;
        this.onStatus = null;
        this.diagnostics = vscode.languages.createDiagnosticCollection('raven');
    }
    setStatusHandler(handler) {
        this.onStatus = handler;
    }
    isReady() {
        return this.ready;
    }
    async start(command, args = ['lsp']) {
        this.stop();
        const generation = this.generation;
        this.setStatus('starting', 'Starting Raven Language Server…');
        let child;
        try {
            child = (0, child_process_1.spawn)(command, args, { stdio: ['pipe', 'pipe', 'pipe'] });
        }
        catch (err) {
            this.setStatus('error', String(err));
            throw err;
        }
        this.process = child;
        child.stdout.on('data', (chunk) => {
            if (this.process !== child) {
                return;
            }
            try {
                for (const message of this.decoder.push(chunk))
                    this.handleMessage(message);
            }
            catch (err) {
                this.fail(child, new Error(`Invalid LSP frame: ${String(err)}`));
            }
        });
        child.stderr.on('data', (chunk) => { if (this.process === child)
            this.output.appendLine(`[lsp stderr] ${chunk.toString()}`); });
        child.on('error', (err) => this.fail(child, err));
        child.stdin.on('error', (err) => this.fail(child, err));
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
                workspaceFolders: (vscode.workspace.workspaceFolders ?? []).map(folder => ({ uri: folder.uri.toString(), name: folder.name }))
            });
        }
        catch (err) {
            // Another restart may already own the client. Its pending
            // requests, decoder and process must never be cleared here.
            if (this.generation !== generation)
                return false;
            if (this.process === child)
                this.fail(child, err instanceof Error ? err : new Error(String(err)));
            throw err;
        }
        if (this.process !== child)
            return false;
        this.notify('initialized', {});
        this.ready = true;
        this.setStatus('ready', 'IntelliSense ready');
        this.output.appendLine('Raven Language Server initialized.');
        return true;
    }
    clearPending(reason) {
        for (const pending of this.pending.values()) {
            clearTimeout(pending.timer);
            pending.reject(reason);
        }
        this.pending.clear();
        for (const change of this.changes.values())
            clearTimeout(change.timer);
        this.changes.clear();
        this.decoder.reset();
        this.diagnostics.clear();
    }
    fail(child, err) {
        if (this.process !== child)
            return;
        this.process = null;
        this.ready = false;
        this.clearPending(err);
        this.output.appendLine(err.message);
        this.setStatus('error', err.message);
        try {
            child.kill();
        }
        catch { /* exited */ }
    }
    stop() {
        ++this.generation;
        const child = this.process;
        this.process = null;
        this.ready = false;
        this.clearPending(new Error('Language client stopped'));
        if (child) {
            try {
                child.kill();
            }
            catch { /* exited */ }
        }
        this.setStatus('stopped', 'Language server stopped');
    }
    dispose() {
        this.stop();
        this.diagnostics.dispose();
    }
    didOpen(document) {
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
    didChange(document) {
        if (!this.ready || document.languageId !== 'raven')
            return;
        const uri = document.uri.toString();
        const previous = this.changes.get(uri);
        if (previous)
            clearTimeout(previous.timer);
        const timer = setTimeout(() => this.flushDocument(document), 80);
        this.changes.set(uri, { document, timer });
    }
    flushDocument(document) {
        const uri = document.uri.toString(), pending = this.changes.get(uri);
        if (!pending)
            return;
        clearTimeout(pending.timer);
        this.changes.delete(uri);
        if (this.ready)
            this.notify('textDocument/didChange', { textDocument: { uri, version: document.version }, contentChanges: [{ text: document.getText() }] });
    }
    didClose(document) {
        if (!this.ready || document.languageId !== 'raven') {
            return;
        }
        const pending = this.changes.get(document.uri.toString());
        if (pending) {
            clearTimeout(pending.timer);
            this.changes.delete(document.uri.toString());
        }
        this.notify('textDocument/didClose', {
            textDocument: { uri: document.uri.toString() }
        });
        this.diagnostics.delete(document.uri);
    }
    async completion(document, position) {
        if (!this.ready) {
            return [];
        }
        this.flushDocument(document);
        const result = await this.request('textDocument/completion', {
            textDocument: { uri: document.uri.toString() },
            position: { line: position.line, character: position.character }
        });
        const items = Array.isArray(result)
            ? result
            : ((result?.items) ?? []);
        return items.map((item) => {
            const completion = new vscode.CompletionItem(item.label, this.completionKind(item.kind));
            completion.detail = item.detail;
            if (item.documentation) {
                completion.documentation = item.documentation;
            }
            return completion;
        });
    }
    async hover(document, position) {
        if (!this.ready) {
            return null;
        }
        this.flushDocument(document);
        const result = await this.request('textDocument/hover', {
            textDocument: { uri: document.uri.toString() },
            position: { line: position.line, character: position.character }
        });
        if (!result?.contents) {
            return null;
        }
        const contents = result.contents;
        let value = '';
        if (typeof contents === 'string') {
            value = contents;
        }
        else if (Array.isArray(contents)) {
            const first = contents[0];
            value = typeof first === 'string' ? first : (first?.value ?? '');
        }
        else if (typeof contents === 'object' && contents !== null && 'value' in contents) {
            value = String(contents.value);
        }
        return new vscode.Hover(new vscode.MarkdownString(value));
    }
    async formatting(document, options = { tabSize: 4, insertSpaces: true }) {
        if (!this.ready) {
            return [];
        }
        this.flushDocument(document);
        const version = document.version;
        const result = await this.request('textDocument/formatting', {
            textDocument: { uri: document.uri.toString() },
            options: { tabSize: options.tabSize, insertSpaces: options.insertSpaces }
        });
        if (!Array.isArray(result) || document.version !== version) {
            return [];
        }
        return result.map((edit) => {
            const range = new vscode.Range(edit.range.start.line, edit.range.start.character, edit.range.end.line, edit.range.end.character);
            return vscode.TextEdit.replace(range, edit.newText);
        });
    }
    async symbols(document) {
        if (!this.ready)
            return [];
        this.flushDocument(document);
        const result = await this.request('textDocument/documentSymbol', { textDocument: { uri: document.uri.toString() } });
        if (!Array.isArray(result))
            return [];
        return result.filter(item => item.location?.uri === document.uri.toString() && typeof item.name === 'string' && Number.isInteger(item.kind) && item.kind >= 1 && item.kind <= 26).map(item => {
            const r = item.location.range;
            const range = new vscode.Range(r.start.line, r.start.character, r.end.line, r.end.character);
            return new vscode.SymbolInformation(item.name, (item.kind - 1), '', new vscode.Location(document.uri, range));
        });
    }
    setSquigglesEnabled(enabled) {
        if (!enabled) {
            this.diagnostics.clear();
        }
    }
    setStatus(state, detail) {
        this.onStatus?.(state, detail);
    }
    request(method, params) {
        if (!this.process?.stdin.writable) {
            return Promise.reject(new Error('Language server is not running'));
        }
        const id = this.nextId++;
        const message = { jsonrpc: '2.0', id, method, params };
        return new Promise((resolve, reject) => {
            const timer = setTimeout(() => { if (this.pending.delete(id))
                reject(new Error(`LSP request timed out: ${method}`)); }, 15000);
            this.pending.set(id, { resolve, reject, timer });
            try {
                this.send(message);
            }
            catch (err) {
                clearTimeout(timer);
                this.pending.delete(id);
                reject(err);
            }
        });
    }
    notify(method, params) {
        if (!this.process?.stdin.writable) {
            return;
        }
        try {
            this.send({ jsonrpc: '2.0', method, params });
        }
        catch (err) {
            this.output.appendLine(`LSP notification skipped: ${String(err)}`);
        }
    }
    send(message) {
        if (!this.process?.stdin.writable)
            throw new Error('Language server is not running');
        this.process.stdin.write((0, rpcFraming_1.encodeRpcFrame)(message));
    }
    handleMessage(raw) {
        if (typeof raw !== 'object' || raw === null || Array.isArray(raw))
            return;
        const message = raw;
        if (message.jsonrpc !== '2.0')
            return;
        if (Object.prototype.hasOwnProperty.call(message, 'id') &&
            (Object.prototype.hasOwnProperty.call(message, 'result') ||
                Object.prototype.hasOwnProperty.call(message, 'error'))) {
            if (typeof message.id !== 'number' || !Number.isSafeInteger(message.id))
                return;
            const id = message.id;
            const pending = this.pending.get(id);
            if (!pending) {
                return;
            }
            this.pending.delete(id);
            clearTimeout(pending.timer);
            if (message.error) {
                const error = message.error;
                pending.reject(new Error(error.message || 'LSP error'));
            }
            else {
                pending.resolve(message.result);
            }
            return;
        }
        if (message.method === 'textDocument/publishDiagnostics') {
            this.publishDiagnostics(message.params);
        }
    }
    publishDiagnostics(params) {
        if (!params?.uri) {
            return;
        }
        const config = vscode.workspace.getConfiguration('raven');
        if (config.get('errorSquiggles') === 'disabled') {
            this.diagnostics.delete(vscode.Uri.parse(params.uri));
            return;
        }
        const diagnostics = (params.diagnostics ?? []).map((diagnostic) => {
            const range = new vscode.Range(diagnostic.range.start.line, diagnostic.range.start.character, diagnostic.range.end.line, diagnostic.range.end.character);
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
    completionKind(kind) {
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
exports.RavenLanguageClient = RavenLanguageClient;
//# sourceMappingURL=lspClient.js.map