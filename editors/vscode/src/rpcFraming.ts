import { TextDecoder } from 'util';

export const maxRpcBody = 16 * 1024 * 1024;
const maxRpcHeader = 8192;
const utf8 = new TextDecoder('utf-8', { fatal: true });

export function encodeRpcFrame(value: unknown): Buffer {
    const json = JSON.stringify(value);
    if (json === undefined) { throw new Error('Missing JSON-RPC body'); }
    const body = Buffer.from(json, 'utf8');
    if (body.length > maxRpcBody) { throw new Error('JSON-RPC body exceeds 16 MiB'); }
    return Buffer.concat([Buffer.from(`Content-Length: ${body.length}\r\n\r\n`, 'ascii'), body]);
}

/** Byte-counted incremental stdio framing. Only the small bounded header is
 * scanned byte by byte; each body is allocated once and filled by chunks. */
export class RpcFrameDecoder {
    private readonly header = Buffer.alloc(maxRpcHeader);
    private headerUsed = 0;
    private body: Buffer | undefined;
    private bodyUsed = 0;

    reset(): void { this.headerUsed = this.bodyUsed = 0; this.body = undefined; }

    push(chunk: Buffer): unknown[] {
        const result: unknown[] = [];
        let offset = 0;
        while (offset < chunk.length) {
            if (this.body) {
                const n = Math.min(chunk.length - offset, this.body.length - this.bodyUsed);
                chunk.copy(this.body, this.bodyUsed, offset, offset + n);
                this.bodyUsed += n; offset += n;
                if (this.bodyUsed === this.body.length) {
                    const message = JSON.parse(utf8.decode(this.body));
                    this.body = undefined; this.bodyUsed = 0;
                    result.push(message);
                }
                continue;
            }
            if (this.headerUsed === this.header.length) { throw new Error('JSON-RPC header exceeds 8 KiB'); }
            this.header[this.headerUsed++] = chunk[offset++];
            const n = this.headerUsed;
            if (n < 4 || this.header[n-4] !== 13 || this.header[n-3] !== 10 || this.header[n-2] !== 13 || this.header[n-1] !== 10) { continue; }
            const lines = this.header.subarray(0, n-4).toString('ascii').split('\r\n');
            let length: number | undefined;
            for (const line of lines) {
                const colon = line.indexOf(':');
                if (colon <= 0) { throw new Error('Malformed JSON-RPC header'); }
                if (line.slice(0, colon).trim().toLowerCase() !== 'content-length') { continue; }
                const value = line.slice(colon + 1).trim();
                if (length !== undefined || !/^\d+$/.test(value)) { throw new Error('Invalid or duplicate Content-Length'); }
                length = Number(value);
            }
            if (length === undefined || !Number.isSafeInteger(length) || length <= 0 || length > maxRpcBody) { throw new Error('Invalid JSON-RPC body length'); }
            this.headerUsed = 0;
            this.body = Buffer.allocUnsafe(length);
        }
        return result;
    }
}
