# Local TCP service readiness

Raven's `stdlib/net/tcp` (also available as `stdlib/networking/tcp`)
supports TCP listeners and clients with explicit cleanup. Bind to
`127.0.0.1` or `localhost` when a service should only be reachable on
the same machine. The IPv4 bind APIs accept numeric IPv4 addresses,
`localhost`, and the existing explicit wildcard `0.0.0.0` (or an empty
host); invalid or malformed bind addresses fail rather than falling
back to a wildcard.

```raven
import "stdlib/net/tcp";
let server = tcp_listen("127.0.0.1", 0);
assert(server != nil, "listener failed");
println(server.port); // actual OS-assigned port, not 0
if (server.poll(100)) {
    let conn = server.accept();
    if (conn != nil) {
        if (conn.poll(100)) { println(conn.read(1024)); }
        conn.close();
    }
}
server.close();
```

Port `0` asks the OS to allocate an available port. `server.port`
reports the actual listener port, and `server.poll(timeout_ms)`
lets a single-acceptor event loop wait for readiness without unbounded
blocking in `accept()`. A poll is a readiness indicator, not a guarantee
for multiple competing accepting threads. `net_tcp_local_port(fd)`
can query a live TCP resource registered by Raven, returning -1 when
not available. Port numbers and poll/connect timeout integers are
validated before native conversion.

The example `examples/projects/05_loopback_service.rvn` exercises a
bounded line protocol on an ephemeral **loopback-only** listener:
two status requests and one deterministic work request, followed by
clean shutdown. It uses direct TCP builtins for serialized Corvus
compatibility, rather than depending on import compilation. The
release-package smoke script drives it with actual local client sockets
in interpreter, serialized VM, and standalone modes, checking exact
responses and terminating the child process on timeout. It does not
measure external TCP throughput, implement a public-facing HTTP server,
or establish Android compatibility.


## Local HTTP development

The HTTP/1.x helper in `stdlib/net/http/server` (also imported by
`stdlib/http/server` and `stdlib/net/http`) handles one request per
connection. Header and body framing is independent of TCP receive
boundaries. It accepts ordinary Content-Length bodies up to 1 MiB,
headers up to 16 KiB and 128 fields, and at most 4096 reads per
request. The configurable `server.request_timeout_ms` defaults to
5000 and bounds header/body reading as a single interval; writes and
application handlers have no comparable deadline. Unreadable or
incomplete requests receive a generic error if the connection remains
writable. Handler failures receive a generic 500 rather than the
application's error text. Responses close the connection explicitly.

`server.listen("127.0.0.1", 0)` opens an ephemeral local listener;
`server.tcp_server.port` reports the assigned port. Call
`server.accept_one()` for each request and `server.close()` to release
the listener. The web framework also offers `app.start(port)`,
`app.port`, `app.accept_one()`, and `app.close()` for explicit lifecycle
management. Routes are exact method/path matches; parameterized routes,
keep-alive, pipelining, chunked bodies, TLS and HTTP/2 are not implemented
by this helper. The application framework's `app.listen(port)` defaults
to loopback; passing an explicit host changes the binding. These APIs are
intended for local development and controlled applications, not as a
production-hardened public HTTP server.

The local CLI fixture checks real loopback traffic in interpreter and
isolated standalone execution, including fragmented UTF-8 data, a
normal GET, an incomplete request, a read deadline, handler failure,
and an empty reply.


### Application asset reads

Use `app.static_files("/assets", "public")` to register a directory or
`app.static_file("/logo.png", "public", "logo.png")` for one exact URL.
These GET-only routes read ordinary files underneath the application-owned
directory with a 16 MiB size limit. The reusable `read_asset(root, name,
max_bytes)` builtin returns exact binary bytes or nil on a missing,
unreadable, oversized, or unsupported asset. Use slash-separated relative
names; symlink components are not accepted. No URL decoding is performed.
The directory tree is expected to be application-owned and stable, not
modifiable by untrusted local processes. This is an asset convenience API,
not a filesystem sandbox or a race-free security boundary.
