#!/usr/bin/env python3
"""Build and test a Raven archive without publishing anything.

The runtime-only archive deliberately excludes the optional host C++ SDK.
Run the exact archive smoke test outside the checkout with a reduced PATH.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path, PureWindowsPath
import platform
import re
import shutil
import socket
import time
import subprocess
import tarfile
import tempfile
import zipfile
import struct
import zlib
import gzip
import stat


def run(argv, *, cwd, env=None, expected=None):
    result = subprocess.run([str(v) for v in argv], cwd=cwd, env=env,
                            capture_output=True, encoding="utf-8", errors="replace", timeout=60)
    if result.returncode != 0:
        raise RuntimeError(f"{argv}: exit {result.returncode}\n{result.stdout}\n{result.stderr}")
    output = result.stdout.strip()
    if expected is not None and output != expected:
        raise RuntimeError(f"{argv}: expected {expected!r}, got {output!r}\n{result.stderr}")
    return output



def verify_windows_install_report(output, expected_bin, expected_stdlib):
    """Require an absolute, filesystem-identical report for both directories."""
    # PowerShell hosts may decorate redirected output with ANSI CSI sequences.
    plain = re.sub(r"\x1b\[[0-?]*[ -/]*[@-~]", "", output)
    lines = [match for line in plain.splitlines()
             if (match := re.fullmatch(
                 r"Raven installed to (.+)\. Standard library: (.+)", line.strip()))]
    if len(lines) != 1:
        raise RuntimeError(f"Expected one Windows installer directory report, got {output!r}")
    actual_paths = [PureWindowsPath(value) for value in lines[0].groups()]
    expected_paths = [expected_bin, expected_stdlib]
    for actual, expected in zip(actual_paths, expected_paths):
        if not actual.is_absolute():
            raise RuntimeError(f"Installer reported a non-absolute Windows path: {actual!s}; output={output!r}")
        try:
            # Compare the actual filesystem objects, not the spelling of a
            # path (case, short vs long names, or a provider-resolved alias).
            identical = os.path.samefile(actual, expected)
        except OSError as error:
            raise RuntimeError(f"Cannot verify installed directory {actual!s} against {expected!s}; output={output!r}") from error
        if not identical:
            raise RuntimeError(f"Installer reported the wrong directory {actual!s}; expected {expected!s}; output={output!r}")


def isolated_env(home):
    env = {k: v for k, v in os.environ.items()
           if not k.upper().startswith(("RAVEN_", "LD_", "DYLD_"))}
    env["HOME"] = str(home)
    env["USERPROFILE"] = str(home)
    if os.name == "nt":
        root = Path(env.get("SystemRoot", r"C:\Windows"))
        env["PATH"] = os.pathsep.join((str(root / "System32"), str(root)))
    else:
        env["PATH"] = "/usr/bin:/bin"
    return env


def sha256(path):
    digest = hashlib.sha256()
    with path.open("rb") as file:
        for chunk in iter(lambda: file.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()



def archive_epoch():
    """Unix timestamp for reproducible archive metadata (default: epoch zero)."""
    value = os.environ.get("SOURCE_DATE_EPOCH", "0")
    if not re.fullmatch(r"[0-9]+", value):
        raise ValueError("SOURCE_DATE_EPOCH must be a nonnegative integer timestamp")
    epoch = int(value)
    # The gzip header has a 32-bit unsigned Unix timestamp field.
    if epoch > 0xFFFFFFFF:
        raise ValueError("SOURCE_DATE_EPOCH is outside the gzip timestamp range")
    return epoch


def write_release_archive(package, archive, *, zip_format, epoch):
    """Archive an immutable staging tree with sorted paths and stable metadata.

    File executable bits are retained; other permissions are normalized to
    public release defaults. Staging copies dereference source symlinks,
    so an unexpected link or special file here is an error, not an entry
    whose extraction semantics differ between ZIP and tar.
    """
    entries = [package] + sorted(package.rglob("*"), key=lambda path: path.relative_to(package).as_posix())
    metadata = []
    for path in entries:
        status = path.lstat()
        is_directory = stat.S_ISDIR(status.st_mode)
        if not is_directory and not stat.S_ISREG(status.st_mode):
            raise RuntimeError(f"Unsupported release archive entry: {path}")
        name = package.name if path == package else package.name + "/" + path.relative_to(package).as_posix()
        mode = 0o755 if is_directory else 0o644 | (status.st_mode & 0o111)
        metadata.append((path, status, is_directory, name, mode))
    if zip_format:
        # DOS ZIP timestamps cannot represent pre-1980 dates; use UTC
        # rather than the host's timezone or the staging files' mtimes.
        stamp = time.gmtime(max(epoch, 315532800))[:6]
        with zipfile.ZipFile(archive, "w", compression=zipfile.ZIP_DEFLATED) as zf:
            for path, status, is_directory, name, mode in metadata:
                if is_directory:
                    continue  # Preserve the existing file-only ZIP layout.
                entry = zipfile.ZipInfo(name, date_time=stamp)
                entry.create_system = 3  # Stable Unix-style permissions.
                entry.external_attr = (stat.S_IFREG | mode) << 16
                entry.compress_type = zipfile.ZIP_DEFLATED
                entry.file_size = status.st_size
                with path.open("rb") as source, zf.open(entry, "w") as destination:
                    shutil.copyfileobj(source, destination)
    else:
        # Set gzip mtime and suppress filename metadata, not just tar mtimes.
        with archive.open("wb") as output:
            with gzip.GzipFile(filename="", fileobj=output, mode="wb", mtime=epoch) as compressed:
                with tarfile.open(fileobj=compressed, mode="w|", format=tarfile.PAX_FORMAT) as tf:
                    for path, status, is_directory, name, mode in metadata:
                        entry = tarfile.TarInfo(name)
                        entry.mtime = epoch
                        entry.uid = entry.gid = 0
                        entry.uname = entry.gname = ""
                        entry.mode = mode
                        if is_directory:
                            entry.type = tarfile.DIRTYPE
                            tf.addfile(entry)
                        else:
                            entry.size = status.st_size
                            with path.open("rb") as source:
                                tf.addfile(entry, source)


def loopback_smoke(bin_dir, work, env, example):
    """Exercise the installed runtime with a real, bounded local client."""
    suffix = ".exe" if os.name == "nt" else ""
    raven, ravenc, rvm = (bin_dir / (name + suffix) for name in ("raven", "ravenc", "rvm"))
    source = work / "loopback service.rvn"
    shutil.copy2(example, source)
    bytecode = work / "loopback service.rvc"
    standalone = work / ("loopback service" + suffix)
    run([ravenc, source, "-o", bytecode], cwd=work, env=env)
    run([raven, "build", source, "-o", standalone], cwd=work, env=env)
    for command in ([raven, "run", source], [rvm, bytecode], [standalone]):
        port_file = work / "loopback port.txt"
        port_file.unlink(missing_ok=True)
        service_env = dict(env, RAVEN_LOOPBACK_PORT_FILE=str(port_file))
        proc = subprocess.Popen([str(v) for v in command], cwd=work, env=service_env,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                encoding="utf-8", errors="replace")
        try:
            deadline = time.monotonic() + 10
            port = None
            while time.monotonic() < deadline and proc.poll() is None:
                if port_file.is_file():
                    try:
                        ready = port_file.read_text(encoding="utf-8")
                        if ready.startswith("PORT ") and ready.endswith("\n"):
                            port = int(ready[5:].strip())
                    except (OSError, ValueError):
                        pass
                    if port is not None and 0 < port < 65536:
                        # The newline sentinel excludes incomplete writes.
                        break
                time.sleep(0.01)
            if port is None or not 0 < port < 65536 or proc.poll() is not None:
                raise RuntimeError("Loopback service did not publish a valid port")
            for request, expected in ((b"STATUS\n", b"STATUS 0\n"),
                                      (b"WORK\n", b"WORK 5050\n"),
                                      (b"STATUS\n", b"STATUS 1\n")):
                with socket.create_connection(("127.0.0.1", port), timeout=3) as conn:
                    # Deliberately submit two pieces so the server cannot
                    # depend on the application message arriving in one recv.
                    conn.sendall(request[:2])
                    time.sleep(0.01)
                    conn.sendall(request[2:])
                    data = bytearray()
                    while len(data) <= 64:
                        piece = conn.recv(65 - len(data))
                        if not piece:
                            break
                        data.extend(piece)
                    if data != expected:
                        raise RuntimeError(f"Loopback response mismatch: {data!r}")
            stdout, stderr = proc.communicate(timeout=10)
            if proc.returncode != 0 or stdout.strip() != "closed":
                raise RuntimeError(f"Loopback shutdown failed: {stdout!r} {stderr!r}")
        finally:
            if proc.poll() is None:
                proc.kill()
            proc.communicate(timeout=5)
    print("Loopback TCP status/work/shutdown passed: AST, serialized VM and standalone.")


def smoke(bin_dir, work, env, version, loopback_example):
    suffix = ".exe" if os.name == "nt" else ""
    raven, ravenc, rvm = (bin_dir / (name + suffix) for name in ("raven", "ravenc", "rvm"))
    banner = run([raven, "--version"], cwd=work, env=env)
    if not re.match(rf"^Raven {re.escape(version)}(?:\s|$)", banner):
        raise RuntimeError(f"Archive version mismatch: {banner!r}")
    diagnostics = json.loads(run([raven, "doctor", "--json"], cwd=work, env=env))
    if diagnostics["version"] != version or diagnostics["bytecode_version"] < 2:
        raise RuntimeError("Archive diagnostics reported an unexpected version")
    resolved = Path(diagnostics["stdlib_resolution"]).resolve(strict=True)
    if not resolved.is_file() or bin_dir.parent.resolve() not in resolved.parents:
        raise RuntimeError(f"Archive diagnostics resolved stdlib outside its installation: {resolved}")
    source = work / "stdlib smoke.rvn"
    source.write_text('import "stdlib/math";\nimport "stdlib/crypto";\n'
                      'println(factorial(5));\nprintln(sha256_sum("abc"));\n', encoding="utf-8")
    run([raven, "run", source], cwd=work, env=env,
        expected="120\n" + hashlib.sha256(b"abc").hexdigest())
    collections = work / "collections smoke.rvn"
    collections.write_text('import "stdlib/collections/queue";import "stdlib/collections/deque";import "stdlib/slices";'
                           'let q=new_queue();q.enqueue(7);q.enqueue(8);let d=create_deque();d.push_front(2);d.push_back(3);'
                           'println(q.dequeue(),q.peek(),d.pop_front(),slices_chunk([1,2,3],2));', encoding="utf-8")
    run([raven, "run", collections], cwd=work, env=env, expected="7 8 2 [[1, 2], [3]]")
    collections_app = work / ("collections smoke" + suffix)
    run([raven, "build", collections, "-o", collections_app], cwd=work, env=env)
    run([collections_app], cwd=work, env=env, expected="7 8 2 [[1, 2], [3]]")
    gzip_source=work/"gzip smoke.rvn"
    raw=bytes(range(256))*16
    (work/"python.gz").write_bytes(gzip.compress(raw,mtime=0))
    gzip_source.write_text('import "stdlib/compress/gzip";if gzip_available(){let raw=read_file("python.gz");let bytes=gzip_decompress_bytes(raw,4096);'
                           'println(len(bytes),gzip_decompress_string(gzip_compress_string(bytes))==bytes,write_file("raven.gz",gzip_compress_bytes(bytes,6)));}'
                           'else{println("optional codec unavailable");}',encoding="utf-8")
    gzip_result=run([raven,"run",gzip_source],cwd=work,env=env)
    if gzip_result not in ("optional codec unavailable","4096 true true"):
        raise RuntimeError("Invalid optional gzip result")
    if gzip_result=="4096 true true" and gzip.decompress((work/"raven.gz").read_bytes())!=raw:
        raise RuntimeError("Gzip did not preserve exact bytes")
    gzip_app=work/("gzip smoke"+suffix)
    run([raven,"build",gzip_source,"-o",gzip_app],cwd=work,env=env)
    run([gzip_app],cwd=work,env=env,expected=gzip_result)
    if gzip_result=="4096 true true" and gzip.decompress((work/"raven.gz").read_bytes())!=raw:
        raise RuntimeError("Standalone gzip did not preserve exact bytes")
    renderer = work / "renderer info.rvn"
    renderer.write_text('let c=gfx_canvas(16,16);let i=gfx_renderer_info(c);println(i.window,i.available,i.accelerated);gfx_close(c);',encoding="utf-8")
    run([raven,"run",renderer],cwd=work,env=env,expected="false false false")
    accessibility = work / "accessible ui.rvn"
    accessibility.write_text('let t=gfx_ui_create(["column",0,0,0,0,0]);let f=gfx_ui_add(t,0,["leaf",0,20,0,0,0]);'
                             'gfx_ui_widget(t,f,["text","value",true,false]);gfx_ui_placeholder(t,f,"Hint");gfx_ui_layout(t,100,20);'
                             'let a=gfx_ui_accessibility(t,false);println(a[0].role,a[0].label,a[0].text_value);gfx_ui_close(t);',encoding="utf-8")
    run([raven,"run",accessibility],cwd=work,env=env,expected="textfield Hint nil")
    png_source = work / "png smoke.rvn"
    png_source.write_text('let c=gfx_canvas(2,1);gfx_pixel_rgba(c,0,0,255,0,1,17);gfx_pixel_rgba(c,1,0,10,20,30,99);'
                          'println(gfx_save_png(c,"colors.png"));gfx_close(c);',encoding="utf-8")
    run([raven,"run",png_source],cwd=work,env=env,expected="true")
    png = (work/"colors.png").read_bytes()
    if png[:8] != b"\x89PNG\r\n\x1a\n":
        raise RuntimeError("Invalid PNG signature")
    offset=8;compressed=b"";header=None
    while offset<len(png):
        n,kind=struct.unpack_from(">I4s",png,offset);end=offset+8+n
        data=png[offset+8:end];crc=struct.unpack_from(">I",png,end)[0]
        if zlib.crc32(kind+data)!=crc:raise RuntimeError("Invalid PNG CRC")
        if kind==b"IHDR":header=struct.unpack(">IIBBBBB",data)
        elif kind==b"IDAT":compressed+=data
        offset=end+4
    if header!=(2,1,8,6,0,0,0) or zlib.decompress(compressed)!=bytes([0,255,0,1,17,10,20,30,99]):
        raise RuntimeError("PNG export did not preserve exact RGBA")
    png_load = work / "png load smoke.rvn"
    png_load.write_text('if gfx_png_available(){let c=gfx_load_png("colors.png");println(gfx_get_pixel_rgba(c,0,0),gfx_get_pixel_rgba(c,1,0));gfx_close(c);}else{println("optional codec unavailable");}',encoding="utf-8")
    decoded=run([raven,"run",png_load],cwd=work,env=env)
    if decoded not in ("optional codec unavailable","[255, 0, 1, 17] [10, 20, 30, 99]"):
        raise RuntimeError("PNG decoder did not preserve RGBA")
    source = work / "plain program.rvn"
    source.write_text('println(6 * 7);\n', encoding="utf-8")
    bytecode = work / "plain program.rvc"
    run([ravenc, source, "-o", bytecode], cwd=work, env=env)
    run([rvm, bytecode], cwd=work, env=env, expected="42")
    standalone = work / ("standalone program" + suffix)
    run([raven, "build", source, "-o", standalone], cwd=work, env=env)
    run([standalone], cwd=work, env=env, expected="42")
    # Lexical closure bytecode preserves shared cells through serialization
    # and the embedded executable. No source/bytecode sidecar is needed.
    source.write_text('fn maker(){let n=0;return fn(){n+=1;return n;};}let f=maker();println(f(),f());\n', encoding="utf-8")
    run([raven, "run", source], cwd=work, env=env, expected="1 2")
    run([ravenc, source, "-o", bytecode], cwd=work, env=env)
    run([rvm, bytecode], cwd=work, env=env, expected="1 2")
    run([raven, "build", source, "-o", standalone], cwd=work, env=env)
    source.unlink()
    bytecode.unlink()
    run([standalone], cwd=work, env=env, expected="1 2")
    # Queued cyclic values must survive collection in each runtime route.
    source.write_text('let ch=chan_create(1);fn put(){let a=[];push(a,a);chan_send(ch,a);}put();gc_collect();println(len(chan_recv(ch)),chan_close(ch),chan_release(ch));\n', encoding="utf-8")
    run([raven, "run", source], cwd=work, env=env, expected="1 true true")
    run([ravenc, source, "-o", bytecode], cwd=work, env=env)
    run([rvm, bytecode], cwd=work, env=env, expected="1 true true")
    run([raven, "build", source, "-o", standalone], cwd=work, env=env)
    source.unlink()
    bytecode.unlink()
    run([standalone], cwd=work, env=env, expected="1 true true")
    # Automatic cycle collection is opt-in for the interpreter and VM.
    source.write_text('println(gc_auto(true,64));let keep=[];push(keep,keep);for i in range(0,256){let dead=[];push(dead,dead);}println(len(keep),gc_stats().auto_enabled);println(gc_auto(false,64));\n', encoding="utf-8")
    run([raven, "run", source], cwd=work, env=env, expected="false\n1 true\ntrue")
    run([ravenc, source, "-o", bytecode], cwd=work, env=env)
    run([rvm, bytecode], cwd=work, env=env, expected="false\n1 true\ntrue")
    run([raven, "build", source, "-o", standalone], cwd=work, env=env)
    source.unlink()
    bytecode.unlink()
    run([standalone], cwd=work, env=env, expected="false\n1 true\ntrue")
    # Formatting never changes raw multiline literal bytes or CRLF. CI check
    # mode does not write, while the in-place mode is idempotent.
    fmt_source = work / "format source.rvn"
    fmt_raw = b'fn f(){\r\nlet text="""one\r\n  second  \r\n""";\r\nprintln(text);\r\n}\r\nf();\r\n'
    fmt_source.write_bytes(fmt_raw)
    before_fmt = run([raven, "run", fmt_source], cwd=work, env=env)
    check = subprocess.run([str(raven), "fmt", "--check", str(fmt_source)], cwd=work, env=env, capture_output=True, timeout=30)
    if check.returncode != 1 or fmt_source.read_bytes() != fmt_raw:
        raise RuntimeError("Formatter check did not reject unformatted source without writing")
    run([raven, "fmt", "-w", fmt_source], cwd=work, env=env)
    fmt_result = fmt_source.read_bytes()
    if b'    let text="""one\r\n  second  \r\n""";' not in fmt_result:
        raise RuntimeError("Formatter changed literal content or CRLF")
    run([raven, "fmt", "--check", fmt_source], cwd=work, env=env, expected="")
    run([raven, "run", fmt_source], cwd=work, env=env, expected=before_fmt)
    # Bulk array reservation and alias/self extension are shared across runtimes.
    source.write_text('let a=[];println(arr_reserve(a,64)>=64,len(a));push(a,1);push(a,2);println(arr_extend(a,a),a);println(arr_capacity(a)>=64);\n',encoding="utf-8")
    run([raven,"run",source],cwd=work,env=env,expected="true 0\n4 [1, 2, 1, 2]\ntrue")
    run([ravenc,source,"-o",bytecode],cwd=work,env=env)
    run([rvm,bytecode],cwd=work,env=env,expected="true 0\n4 [1, 2, 1, 2]\ntrue")
    run([raven,"build",source,"-o",standalone],cwd=work,env=env)
    source.unlink();bytecode.unlink()
    run([standalone],cwd=work,env=env,expected="true 0\n4 [1, 2, 1, 2]\ntrue")
    # CLI static validation distinguishes definite errors and optional strict warnings.
    check_source=work / "static check.rvn"
    check_source.write_text('let a:Number=nil;let b:Int="allowed";println(a,b,"EXECUTED");\n',encoding="utf-8")
    result=run([raven,"check",check_source],cwd=work,env=env)
    if "EXECUTED" in result: raise RuntimeError("Static check unexpectedly executed source")
    check_source.write_text('let a:Number="bad";println(a);\n',encoding="utf-8")
    def check_exit(args,code):
        result=subprocess.run([str(raven),*map(str,args)],cwd=work,env=env,capture_output=True,timeout=30)
        if result.returncode != code: raise RuntimeError(f"Static check expected exit {code}: {result.returncode} {result.stderr}")
    check_exit(["check",check_source],1)
    check_source.write_text('let unused=1;\n',encoding="utf-8")
    check_exit(["vet",check_source],0);check_exit(["vet","--strict",check_source],1)
    check_source.write_text('let =;\n',encoding="utf-8");check_exit(["check",check_source],65)
    # JSON-RPC uses byte-counted frames, escaping, string IDs and exact UTF-16 end positions.
    uri='file:///format "😀".rvn'
    requests=[{"jsonrpc":"2.0","id":"init","method":"initialize","params":{}},
              {"jsonrpc":"2.0","method":"textDocument/didOpen","params":{"textDocument":{"uri":uri,"text":"fn f(){\nlet a=1;\n}"}}},
              {"jsonrpc":"2.0","id":"fmt","method":"textDocument/formatting","params":{"textDocument":{"uri":uri}}},
              {"jsonrpc":"2.0","id":"symbols","method":"textDocument/documentSymbol","params":{"textDocument":{"uri":uri}}},
              {"jsonrpc":"2.0","method":"textDocument/didChange","params":{"textDocument":{"uri":uri},"contentChanges":[{"text":""}]}},
              {"jsonrpc":"2.0","id":"empty","method":"textDocument/formatting","params":{"textDocument":{"uri":uri}}},
              {"jsonrpc":"2.0","id":1,"method":"shutdown"},{"jsonrpc":"2.0","method":"exit"}]
    def frame(req):
        raw=json.dumps(req,ensure_ascii=True).encode();return f"Content-Length: {len(raw)}\r\n\r\n".encode()+raw
    proc=subprocess.run([str(raven),"lsp"],cwd=work,env=env,input=b"".join(map(frame,requests)),capture_output=True,timeout=30)
    if proc.returncode!=0: raise RuntimeError("LSP exited with an error")
    replies=[];raw=proc.stdout
    while raw:
        header,body=raw.split(b"\r\n\r\n",1);n=int(header.split(b":",1)[1]);replies.append(json.loads(body[:n]));raw=body[n:]
    by_id={item.get("id"):item for item in replies if "id" in item}
    if by_id["fmt"]["result"][0]["range"]["end"]!={"line":2,"character":1} or by_id["symbols"]["result"][0]["name"]!="f" or by_id["empty"]["result"]!=[]:
        raise RuntimeError("LSP document formatting/symbol/empty-state protocol mismatch")
    # Async lexical captures are an interpreter feature.
    source.write_text('fn factory(){let a=[];push(a,a);async fn read(){return len(a);}return read;}let f=factory();gc_collect();let ch=f();println(await ch);chan_release(ch);\n', encoding="utf-8")
    run([raven, "run", source], cwd=work, env=env, expected="1")
    # The headless mixer works in isolated packages without an audio device.
    source.write_text('let h=audio_open(false);let c=audio_pcm(h,48000,1,[1000,-1000]);let v=audio_play(h,c,1000,0,false);println(audio_render(h,2));println(audio_playing(h,v));audio_close(h);\n', encoding="utf-8")
    run([raven, "run", source], cwd=work, env=env, expected="[1000, 1000, -1000, -1000]\nfalse")
    run([ravenc, source, "-o", bytecode], cwd=work, env=env)
    run([rvm, bytecode], cwd=work, env=env, expected="[1000, 1000, -1000, -1000]\nfalse")
    run([raven, "build", source, "-o", standalone], cwd=work, env=env)
    source.unlink()
    bytecode.unlink()
    run([standalone], cwd=work, env=env, expected="[1000, 1000, -1000, -1000]\nfalse")
    # A recursive scoped named declaration also uses Corvus closure cells.
    source.write_text('fn outer(){fn fact(n){if n<=1{return 1;}return n*fact(n-1);}return fact;}let f=outer();println(f(5));\n', encoding="utf-8")
    run([raven, "run", source], cwd=work, env=env, expected="120")
    run([ravenc, source, "-o", bytecode], cwd=work, env=env)
    run([rvm, bytecode], cwd=work, env=env, expected="120")
    run([raven, "build", source, "-o", standalone], cwd=work, env=env)
    source.unlink()
    bytecode.unlink()
    run([standalone], cwd=work, env=env, expected="120")
    # Destructuring and spreads serialize without an AST fallback.
    source.write_text('let [a,b,c]=[1,...[2,3]];let {x,y}={...{x:4},y:5};println(a,b,c,x,y);\n', encoding="utf-8")
    run([raven, "run", source], cwd=work, env=env, expected="1 2 3 4 5")
    run([ravenc, source, "-o", bytecode], cwd=work, env=env)
    run([rvm, bytecode], cwd=work, env=env, expected="1 2 3 4 5")
    run([raven, "build", source, "-o", standalone], cwd=work, env=env)
    source.unlink()
    bytecode.unlink()
    run([standalone], cwd=work, env=env, expected="1 2 3 4 5")
    # A separate AST fallback path should also work without the build tree.
    source.write_text('fn greet(name = "Raven") { return name; }\nprintln(greet());\n', encoding="utf-8")
    run([raven, "build", source, "-o", standalone], cwd=work, env=env)
    run([standalone], cwd=work, env=env, expected="Raven")
    # Standalone source-mode imports must work without the source tree or
    # an installed standard library next to the resulting executable.
    bundle_work = work / "standalone module smoke"
    bundle_work.mkdir(exist_ok=True)
    module = bundle_work / "helper.rvn"
    module.write_text('import "stdlib/encoding/csv";\n'
                      'fn answer() { return csv_read_all("name,42")[0][1]; }\n', encoding="utf-8")
    entry = bundle_work / "entry.rvn"
    entry.write_text('import "helper";\nprintln(answer());\n', encoding="utf-8")
    bundle_exe = work / ("standalone module program" + suffix)
    run([raven, "build", entry, "-o", bundle_exe], cwd=bundle_work, env=env)
    portable = work / "portable module program.rvb"
    run([raven, "build", "--bundle", entry, "-o", portable], cwd=bundle_work, env=env)
    module.unlink()
    entry.unlink()
    run([bundle_exe], cwd=work, env=env, expected="42")
    run([rvm, portable], cwd=work, env=env, expected="42")
    test_file = work / "isolated_test.rvn"
    test_file.write_text('import "stdlib/testing";test("archive",fn(){expect_eq(42,42);});', encoding="utf-8")
    run([raven, "test", test_file], cwd=work, env=env)
    loopback_smoke(bin_dir, work, env, loopback_example)


def text_test_environment(base):
    """Optional CI dependency staging, separate from the isolated baseline."""
    fixture = os.environ.get("RAVEN_TEST_FONT")
    shaping = os.environ.get("RAVEN_TEST_SHAPING") == "1"
    overrides = {
        "RAVEN_TEST_FREETYPE_LIBRARY": "RAVEN_FREETYPE_LIBRARY",
        "RAVEN_TEST_HARFBUZZ_LIBRARY": "RAVEN_HARFBUZZ_LIBRARY",
        "RAVEN_TEST_FRIBIDI_LIBRARY": "RAVEN_FRIBIDI_LIBRARY",
    }
    runtime_dir = os.environ.get("RAVEN_TEST_RUNTIME_DIR")
    if not fixture:
        if shaping or runtime_dir or any(os.environ.get(key) for key in overrides):
            raise RuntimeError("Optional text runtime tests require RAVEN_TEST_FONT")
        return None
    font = Path(fixture).resolve(strict=True)
    if not font.is_file():
        raise RuntimeError("RAVEN_TEST_FONT must identify a font file")
    result = dict(base, RAVEN_TEST_FONT=str(font))
    print(f"Text test fixture: {font} (SHA256 {sha256(font)})")
    if shaping:
        result["RAVEN_TEST_SHAPING"] = "1"
    for source, destination in overrides.items():
        if os.environ.get(source):
            runtime = Path(os.environ[source]).resolve(strict=True)
            if not runtime.is_file():
                raise RuntimeError(f"{source} must identify a runtime library file")
            result[destination] = str(runtime)
            print(f"Text test runtime {destination}: {runtime}")
    if runtime_dir:
        runtime = Path(runtime_dir).resolve(strict=True)
        if not runtime.is_dir():
            raise RuntimeError("RAVEN_TEST_RUNTIME_DIR must identify a directory")
        result["PATH"] = str(runtime) + os.pathsep + result["PATH"]
        print(f"Optional text-only runtime search directory: {runtime}")
    return result


def graphics_smoke(bin_dir, examples, work, env, text_env=None):
    """Exercise the packaged game/runtime APIs without a display or SDL2."""
    work.mkdir()
    suffix = ".exe" if os.name == "nt" else ""
    raven, ravenc, rvm = (bin_dir / (name + suffix) for name in ("raven", "ravenc", "rvm"))
    # Test the optional dependency's absence even on a developer machine with SDL2.
    env = dict(env, RAVEN_SDL2_LIBRARY=str(work / "nonexistent SDL2 library"))
    if text_env is not None:
        text_env = dict(text_env, RAVEN_SDL2_LIBRARY=env["RAVEN_SDL2_LIBRARY"])
    no_font = dict(env, RAVEN_FREETYPE_LIBRARY=str(work / "nonexistent FreeType library"))
    source = work / "graphics module.rvn"
    source.write_text('import "stdlib/graphics";\n'
                      'println(gfx_available());\n'
                      'println(gfx_gamepads_available());\n'
                      'println(gfx_font_available());\n'
                      'println(gfx_font_shaping_available());\n'
                      'let f=graphics_canvas(1,1);\n'
                      'graphics_clear(f,[1,2,3]);\n'
                      'println(gfx_get_pixel(f,0,0));\n'
                      'graphics_close(f);\n', encoding="utf-8")
    run([raven, "run", source], cwd=work, env=no_font, expected="false\nfalse\nfalse\nfalse\n[1, 2, 3]")
    source.write_text('import "stdlib/graphics";\nlet snapshot={pads:[[42,[-32768,32767,0,16384,32767,0],16385,1,16384]],overflow:false};\nlet pad=graphics_gamepad_find(snapshot,42);\nprintln(pad[0],graphics_gamepad_find(snapshot,99));\nprintln(graphics_gamepad_axis(pad,"left_x"),graphics_gamepad_axis(pad,"left_y"),graphics_gamepad_axis(pad,"right_x"),graphics_gamepad_axis(pad,"left_trigger"));\nprintln(graphics_gamepad_button(pad,"a"),graphics_gamepad_button(pad,"right","pressed"),graphics_gamepad_button(pad,"right","released"));\nlet source=gfx_canvas(2,1);graphics_clear_rgba(source,[250,40,20,128]);let dest=gfx_canvas(4,4);graphics_clear_rgba(dest,[0,0,0,0]);\ngraphics_draw_rotated_sprites(dest,source,[graphics_rotated_sprite([0,0,2,1],[1,1,2,1],90)]);\nprintln(gfx_get_pixel_rgba(dest,2,0));gfx_close(source);gfx_close(dest);\nlet tree=graphics_ui_grid_create(2,1,2);let child=graphics_ui_grid_add(tree,0,2,5,5,1);graphics_ui_add(tree,child,"leaf",1,1,1,0,0);graphics_ui_layout(tree,20,20);println(graphics_ui_rect(tree,child));gfx_ui_close(tree);\n', encoding="utf-8")
    run([raven, "run", source], cwd=work, env=no_font, expected='42 nil\n-1 1 0 1\ntrue false true\n[250, 40, 20, 128]\n[1, 1, 18, 18]')
    # Copy the archive's own source and external OBJ assets into a clean project.
    project = work / "graphics examples"
    shutil.copytree(examples, project / "examples" / "graphics")
    garden=project/"examples"/"graphics"/"raven_garden.rvn"
    garden_env=dict(env,RAVEN_GARDEN_SMOKE="1")
    run([raven,"run",garden],cwd=project,env=garden_env,expected="156 56 3 122 true")
    garden_image=(project/"raven-garden.png").read_bytes()
    garden_wire=project/"garden.rvc"
    run([ravenc,garden,"-o",garden_wire],cwd=project,env=garden_env)
    run([rvm,garden_wire],cwd=project,env=garden_env,expected="156 56 3 122 true")
    if (project/"raven-garden.png").read_bytes()!=garden_image:raise RuntimeError("Garden VM image differs")
    garden_app=project/("garden"+suffix)
    run([raven,"build",garden,"-o",garden_app],cwd=project,env=garden_env)
    run([garden_app],cwd=project,env=garden_env,expected="156 56 3 122 true")
    if (project/"raven-garden.png").read_bytes()!=garden_image:raise RuntimeError("Garden standalone image differs")

    focus=project/"examples"/"graphics"/"raven_focus.rvn"
    focus_file=project/"focus task data.focus"
    focus_env=dict(env,RAVEN_FOCUS_SMOKE="1",RAVEN_FOCUS_FILE=str(focus_file))
    focus_expected="3 2 666 true true\ntrue\n0"
    run([raven,"run",focus],cwd=project,env=focus_env,expected=focus_expected)
    focus_image=(project/"raven-focus.png").read_bytes()
    focus_model=focus_file.read_bytes()
    if focus_model!=b"RAVEN-FOCUS-1\n1\tPlan the day\n0\tBuild Raven\n1\tTake a break":raise RuntimeError("Focus save model differs")
    focus_app=project/("focus"+suffix)
    run([raven,"build",focus,"-o",focus_app],cwd=project,env=focus_env)
    run([focus_app],cwd=project,env=focus_env,expected=focus_expected)
    if (project/"raven-focus.png").read_bytes()!=focus_image or focus_file.read_bytes()!=focus_model:raise RuntimeError("Focus standalone image or model differs")

    source.write_text('import "stdlib/graphics";\nlet t=gfx_ui_create(["column",0,0,0,0,0]);let tabs=graphics_ui_tabs_create(t,["A","B"],0);println(graphics_ui_tabs_select(tabs,1),tabs.active,gfx_ui_shown(t,tabs.pages[0]),gfx_ui_shown(t,tabs.pages[1]));gfx_ui_close(t);\n',encoding="utf-8")
    run([raven,"run",source],cwd=work,env=no_font,expected="true 1 false true")
    source.write_text('import "stdlib/graphics";\nlet t=gfx_ui_create(["column",0,0,0,0,0]);let section=graphics_ui_disclosure_create(t,0,"Details",false);println(graphics_ui_disclosure_set(section,true),section.expanded,gfx_ui_shown(t,section.body));gfx_ui_close(t);\n',encoding="utf-8")
    run([raven,"run",source],cwd=work,env=no_font,expected="true true true")
    # Module-backed inline choice helper uses the packaged stdlib.
    # Older standalone launchers resolve imports relative to the project.
    shutil.copytree(examples.parent.parent / "stdlib", project / "stdlib")
    choice = project / "examples" / "graphics" / "ui_choice_preview.rvn"
    choice_expected = "High fidelity Hebrew false true true true"
    run([raven, "run", choice], cwd=project, env=no_font, expected=choice_expected)
    choice_image=(project/"raven-ui-choice.ppm").read_bytes()
    choice_header=b"P6\n640 390\n255\n"
    if not choice_image.startswith(choice_header) or len(choice_image)!=len(choice_header)+640*390*3:
        raise RuntimeError("Choice preview image is invalid")
    choice_app=project/("choice preview"+suffix)
    run([raven,"build",choice,"-o",choice_app],cwd=project,env=no_font)
    run([choice_app],cwd=project,env=no_font,expected=choice_expected)
    if (project/"raven-ui-choice.ppm").read_bytes()!=choice_image:
        raise RuntimeError("Choice preview standalone image differs")
    cases = (
        ("raven_fireflies", "raven-fireflies.ppm", 600, 360, "3 200 true\n0"),
        ("form_studio", "raven-form-studio.ppm", 540, 376, "5 0 5 5 true true true\n0"),
        ("ui_image_filter_preview", "raven-ui-image-filter.ppm", 752, 436, "2 true false true"),
        ("coordinate_lab4", "raven-coordinate-lab4.ppm", 784, 442, "true true\n0"),
        ("ray_cursor_studio", "raven-ray-studio.ppm", 780, 446, "true true true\n0 0"),
        ("texture_studio", "raven-texture-studio.ppm", 840, 500, "true nearest smooth true\n0 0"),
        ("smooth_batch_gallery", "raven-lighting-studio.ppm", 824, 474, "true true\n0"),
        ("raven_hypermatch", "raven-hypermatch.ppm", 760, 440, "3 1 true\n0"),
        ("rotated_atlas_preview", "raven-rotated-atlas.ppm", 620, 300, "[0, 0, 0, 0]\ntrue"),
        ("sprite_layers_preview", "raven-sprite-layers.ppm", 420, 220, "true\ntrue"),
        ("sprite_atlas_preview", "raven-sprite-atlas.ppm", 520, 240, "[0, 0, 0, 0] [76, 101, 236, 185]\ntrue"),
        ("render_demo", "raven-scene.ppm", 320, 180, "true"),
        ("orthographic_scene", "raven-orthographic.ppm", 640, 420, "true"),
        ("screen_to_world_preview", "raven-screen-to-world.ppm", 480, 320, "[0, 0, 2]\n[-3, 0, 4]\nnil\ntrue"),
        ("tesseract_section_preview", "raven-tesseract-section.ppm", 660, 300, "-1 6 8\n0 12 20\n1 6 8\ntrue"),
        ("four_dimensional_slice_preview", "raven-four-dimensional-slice.ppm", 480, 320, "16 [4, 0, 0] nil\n[3, 0, 0, 1]\ntrue"),
        ("lit_mesh4_preview", "raven-lit-mesh4.ppm", 720, 400, "16 48\ntrue"),
        ("lit_mesh_preview", "raven-lit-mesh.ppm", 720, 400, "12\ntrue"),
        ("primitive_gallery", "raven-primitive-gallery.ppm", 960, 704, "0\ntrue"),
        ("dense_mesh_culling_preview", "raven-dense-culling.ppm", 640, 360, "true true\ntrue\ntrue"),
        ("mesh_pick_preview", "raven-mesh-pick.ppm", 640, 400, "1 5\n[0, 0, 0]\ntrue\ntrue\ntrue\ntrue"),
        ("mesh_instances_preview", "raven-mesh-instances.ppm", 640, 420, "8 12\ntrue\n0"),
        ("retained_mesh_preview", "raven-retained-mesh.ppm", 640, 420, "8 12\ntrue\n0"),
        ("mesh4_instances_preview", "raven-mesh4-instances.ppm", 720, 400, "16 48 3\ntrue"),
        ("mesh4_pick_batch_preview", "raven-mesh4-pick-batch.ppm", 960, 464, "2 true 4 3 true\n0"),
        ("lit_instances_preview", "raven-lit-instances.ppm", 640, 420, "8 12\ntrue\n0"),
        ("mesh_pick_batch_preview", "raven-instance-pick.ppm", 640, 360, "2 true 3\ntrue"),
        ("wireframe_preview", "raven-wireframe.ppm", 720, 420, "12 48\ntrue"),
        ("lit4_instances_preview", "raven-lit4-instances.ppm", 720, 400, "16 48 3\ntrue"),
        ("retained_mesh4_preview", "raven-retained-mesh4.ppm", 640, 420, "16 48\ntrue\n0"),
        ("retained_texture_preview", "raven-retained-texture.ppm", 640, 420, "8 12 4 true\ntrue\n0"),
        ("tesseract4d_faces", "raven-tesseract-faces.ppm", 900, 470, "48\ntrue"),
        ("obj_textured", "raven-textured-obj.ppm", 800, 500, "12\ntrue"),
        ("physics_first_contact_preview", "raven-first-contact.ppm", 420, 220, "1 136 [-1, 0] true"),
        ("physics_broadphase_preview", "raven-broadphase.ppm", 460, 260, "[[0, 1], [4, 5], [7, 8]]\n[[0, 1]] []\ntrue"),
        ("physics_bounce", "raven-physics-bounce.ppm", 720, 440, "2\n0.5\n[0, 0, 0, -1]\ntrue"),
        ("sphere_collision_preview", "raven-sphere-collision.ppm", 480, 320, "376 208\n[-340, 0]\n0.5 [0, 0, 0, -1]\ntrue"),
        ("ui_disclosure_preview", "raven-disclosures.ppm", 560, 360, "true false true\ntrue false\n0 Raven Studio\ntrue\nRaven Studio 650\ntrue"),
        ("ui_tabs_preview", "raven-tabs.ppm", 640, 340, "true 1\nfalse true false\ntrue\ntrue\nRaven Studio true 680\ntrue"),
        ("ui_multi_damage_preview", "raven-ui-multi-damage.ppm", 400, 240, "24000 true"),
        ("ui_style_preview", "raven-ui-style.ppm", 420, 260, "4 true"),
        ("ui_wrapped_paragraph_preview", "raven-ui-wrapped-paragraph.ppm", 800, 450, "false true true"),
        ("ui_dashboard_update_preview", "raven-dashboard.ppm", 360, 206, "3 1 820 true true"),
        ("ui_responsive_transaction_preview", "raven-responsive-transaction.ppm", 460, 190, "2 true 750 true"),
        ("tilemap_preview", "raven-tilemap.ppm", 320, 200, "256 4800 true"),
        ("camera2_anchor_preview", "raven-camera2-anchor.ppm", 320, 220, "195 115 225 95 true"),
        ("world_tilemap_preview", "raven-world-tilemap.ppm", 320, 220, "true true"),
        ("world_sprite_preview", "raven-world-sprites.ppm", 320, 220, "12 true"),
        ("camera2_preview", "raven-camera2.ppm", 240, 160, "[80, 30] true"),
        ("animation_preview", "raven-animation.ppm", 280, 144, "3 0 true"),
        ("tilemap_query_preview", "raven-tilemap-query.ppm", 208, 144, "8 2 true"),
        ("ui_switch_preview", "raven-switch.ppm", 460, 240, "2 true false true\ntrue\nfalse\ntrue"),
        ("ui_spinbox_preview", "raven-spinbox.ppm", 540, 300, "17 3 20 2 650\ntrue\nfalse\ntrue"),
        ("ui_numeric_batch_preview", "raven-numeric-batch.ppm", 580, 300, "8\ntrue\n0\nfalse\n2\n100 870\ntrue\ntrue"),
        ("ui_child_alignment_preview", "raven-child-alignment.ppm", 620, 310, "[20, 68, 188, 30] [216, 80, 188, 38] [412, 101, 188, 30]\ntrue\n[412, 84, 188, 30]\ntrue"),
        ("ui_reorder_preview", "raven-reorder-toolbar.ppm", 640, 244, "true false\ntrue\n5 7\nPersistent text\ntrue"),
        ("ui_radio_preview", "raven-radio-settings.ppm", 520, 220, "false true true 1\ntrue false\n2\ntrue"),
        ("ui_grid_preview", "raven-grid-dashboard.ppm", 620, 270, "[14, 14, 190, 116] [415, 140, 191, 116]\ntrue false\ntrue"),
        ("ui_dashboard", "raven-ui-dashboard.ppm", 900, 540, "true\nfalse\n17\n1\n1\ntrue"),
        ("ui_controls_preview", "raven-ui-controls.ppm", 640, 360, "true\ntrue\nfalse\n7\ntrue"),
        ("ui_text_preview", "raven-ui-text.ppm", 480, 180, "Raven U!\ntrue\nfalse\ntrue"),
        ("ui_ordered_preview", "raven-ui-ordered.ppm", 480, 240, "First field\nSecond field\n3\ntrue\nfalse\ntrue"),
        ("ui_grapheme_preview", "raven-ui-grapheme.ppm", 480, 230, "AB\nAB\ntrue\nfalse\ntrue"),
        ("ui_range_preview", "raven-range.ppm", 480, 260, "990 640\ntrue\nfalse\ntrue"),
        ("ui_scroll_preview", "raven-scroll.ppm", 480, 260, "[0, 274]\ntrue\n[93, 274]\ntrue\ntrue"),
        ("ui_scrollbar_preview", "raven-scrollbar.ppm", 480, 260, "[0, 274]\n[101, 274]\ntrue\ntrue"),
        ("ui_reveal_preview", "raven-reveal.ppm", 480, 260, "[0, 274]\ntrue\n[160, 274]\ntrue\ntrue"),
        ("ui_focus_reveal_preview", "raven-focus-reveal.ppm", 480, 260, "[0, 274]\ntrue\n[160, 274]\ntrue\ntrue"),
        ("ui_resize_preview", "raven-resize.ppm", 480, 260, "true\n[480, 260]\n[80, 160, 190]\n[0, 0, 0]\ntrue\ntrue"),
        ("ui_alignment_preview", "raven-alignment.ppm", 480, 320, "true\nfalse\ntrue\ntrue"),
        ("ui_placeholder_preview", "raven-placeholder.ppm", 420, 240, "Raven 0\ntrue\nfalse\ntrue"),
        ("ui_programmatic_focus_preview", "raven-programmatic-focus.ppm", 420, 200, "true 4\nhello@example.org\ntrue false\ntrue"),
        ("ui_widget_state_preview", "raven-widget-state.ppm", 420, 250, "true Raven\ntrue true\ntrue false\ntrue false\ntrue"),
        ("ui_hidden_preview", "raven-hidden-panel.ppm", 420, 260, "true false\nLocal account true\n[12, 106, 396, 42]\ntrue false\ntrue"),
        ("ui_image_preview", "raven-image-widget.ppm", 480, 320, "true\ntrue false\ntrue false\ntrue"),
        ("ui_atlas_preview", "raven-atlas-ui.ppm", 480, 320, "4 2\ntrue false\ntrue"),
        ("ui_virtual_rows_preview", "raven-virtual-rows.ppm", 480, 300, "[15000005, 29999774]\n[500000, 500008]\n13 500000\ntrue false\ntrue"),
        ("ui_damage_preview", "raven-damage.ppm", 480, 180, "true\n1 33600\nfalse\ntrue"),
        ("ui_drag_preview", "raven-drag.ppm", 480, 180, "[0, 5]\ntrue\nfalse\ntrue\nCorvus graphics [6, 6]"),
        ("ui_selection_preview", "raven-selection.ppm", 480, 180, "[0, 14]\ntrue\nfalse\ntrue\nRaven desktop [13, 13]"),
        ("ui_pointer_caret_preview", "raven-pointer-caret.ppm", 480, 180, "abcXdef 4\ntrue\nfalse\ntrue"),
    )
    if text_env is not None:
        cases += (("font_preview", "raven-font-preview.ppm", 560, 340, "true\ntrue\nfalse\ntrue"),)
    fallback_images = []
    if text_env is not None and text_env.get("RAVEN_TEST_SHAPING") == "1":
        cases += (("ui_wrapped_paragraph_preview", "raven-ui-wrapped-paragraph.ppm", 800, 450, "true true true"),
                  ("bidi_preview", "raven-bidi-preview.ppm", 640, 360, "true\ntrue\nfalse\ntrue"),
                  ("ui_visual_caret_preview", "raven-visual-caret.ppm", 560, 230, "8 6 true\ntrue\nfalse\ntrue\n8"))
        shaping_probe = work / "shaping fallback.rvn"
        shaping_probe.write_text('println(gfx_font_available(),gfx_font_shaping_available());\n', encoding="utf-8")
        missing_shape = dict(text_env, RAVEN_HARFBUZZ_LIBRARY=str(work / "nonexistent shaping library"))
        run([raven, "run", shaping_probe], cwd=work, env=missing_shape, expected="true false")
        # Exercise the actual form with each optional runtime unavailable.
        # Only this text-test subprocess receives the explicitly staged DLL/dylib paths.
        missing_bidi = dict(text_env, RAVEN_FRIBIDI_LIBRARY=str(work / "nonexistent bidi library"))
        missing_font = dict(text_env, RAVEN_FREETYPE_LIBRARY=str(work / "nonexistent font library"))
        form = project / "examples" / "graphics" / "bidi_preview.rvn"
        image = project / "raven-bidi-preview.ppm"
        for fallback_env in (missing_shape, missing_bidi, missing_font):
            reference = None
            for mode in ("run", "--vm"):
                image.unlink(missing_ok=True)
                run([raven, mode, form], cwd=project, env=fallback_env, expected="false\ntrue\nfalse\ntrue")
                data = image.read_bytes()
                header = b"P6\n640 360\n255\n"
                if not data.startswith(header) or len(data) != len(header) + 640*360*3:
                    raise RuntimeError("Invalid optional shaping fallback image")
                pixels = data[len(header):]
                if pixels == pixels[:3] * (640 * 360):
                    raise RuntimeError("Optional shaping fallback rendered only a flat color")
                if reference is not None and data != reference:
                    raise RuntimeError("Fallback image differs across AST and VM")
                reference = data
            fallback_images.append(reference)
        if fallback_images[0] != fallback_images[1] or fallback_images[0] == fallback_images[2]:
            raise RuntimeError("Expected consistent basic-font fallback and distinct bitmap fallback")
        print("Shaping and font runtime absence: actual fallback images verified.")

    for name, filename, width, height, expected in cases:
        case_env = text_env if name in ("font_preview", "bidi_preview", "ui_visual_caret_preview") else env
        if name == "ui_wrapped_paragraph_preview":
            case_env = text_env if expected.startswith("true") else no_font
        if name == "raven_hypermatch":
            case_env = dict(env, RAVEN_HYPERMATCH_SMOKE="1")
        if name == "raven_fireflies":
            case_env = dict(env, RAVEN_FIREFLIES_SMOKE="1")
        source = project / "examples" / "graphics" / (name + ".rvn")
        bytecode = project / "example.rvc"
        standalone = project / ("game executable" + suffix)
        image = project / filename
        reference = None
        start_reference = None
        for mode in ("AST", "serialized VM", "standalone"):
            image.unlink(missing_ok=True)
            start_image=project/"raven-fireflies-start.ppm"
            if name=="raven_fireflies":start_image.unlink(missing_ok=True)
            if mode == "AST":
                command = [raven, "run", source]
            elif mode == "serialized VM":
                run([ravenc, source, "-o", bytecode], cwd=project, env=case_env)
                command = [rvm, bytecode]
            else:
                run([raven, "build", source, "-o", standalone], cwd=project, env=case_env)
                command = [standalone]
            run(command, cwd=project, env=case_env, expected=expected)
            data = image.read_bytes()
            header = f"P6\n{width} {height}\n255\n".encode("ascii")
            if name=="raven_fireflies":
                start_data=start_image.read_bytes()
                if not start_data.startswith(header) or len(start_data)!=len(header)+width*height*3 or start_data==data:
                    raise RuntimeError("Fireflies initial frame is missing, invalid or identical to completion")
                if start_reference is not None and start_data!=start_reference:
                    raise RuntimeError("Fireflies initial frame differs across routes")
                start_reference=start_data
            if not data.startswith(header) or len(data) != len(header) + width * height * 3:
                raise RuntimeError(f"{name} {mode}: invalid image dimensions or data")
            pixels = data[len(header):]
            if pixels == pixels[:3] * (width * height):
                raise RuntimeError(f"{name} {mode}: rendered only a flat color")
            if reference is not None and data != reference:
                raise RuntimeError(f"{name} {mode}: image differs from interpreter")
            reference = data
        if name == "bidi_preview" and reference in fallback_images:
            raise RuntimeError("Shaped output matches an unavailable-runtime fallback")
        print(f"Graphics example {name}: identical AST, serialized VM and standalone images.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--expected-version", default="")
    parser.add_argument("--include-editor", action="store_true")
    parser.add_argument("--crypto-license", type=Path, action="append", required=True)
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    build = args.build.resolve()
    output = args.out.resolve()
    output.mkdir(parents=True, exist_ok=True)
    os_name = {"Windows": "windows", "Darwin": "darwin", "Linux": "linux"}[platform.system()]
    arch = {"amd64": "x86_64", "x86_64": "x86_64", "arm64": "arm64", "aarch64": "arm64"}[
        platform.machine().lower()]
    suffix = ".exe" if os_name == "windows" else ""
    tools = [name + suffix for name in ("raven", "ravenc", "rvm", "rvndb")]
    candidates = (build / "Release", build)
    bin_source = next((p for p in candidates if all((p / tool).is_file() for tool in tools)), None)
    if bin_source is None:
        raise RuntimeError(f"All four Raven tools must be built in {build}")

    with tempfile.TemporaryDirectory(prefix="raven package verification ") as temporary:
        temp = Path(temporary)
        home, work = temp / "home", temp / "external project"
        home.mkdir()
        work.mkdir()
        env = isolated_env(home)
        text_env = text_test_environment(env)
        banner = run([bin_source / tools[0], "--version"], cwd=work, env=env)
        match = re.match(r"^Raven (\d+\.\d+\.\d+)(?:\s|$)", banner)
        if not match:
            raise RuntimeError(f"Cannot identify toolchain version: {banner!r}")
        version = match.group(1)
        if args.expected_version and args.expected_version.removeprefix("v") != version:
            raise RuntimeError(f"Release tag {args.expected_version!r} differs from binary version {version}")
        name = f"raven-v{version}-{os_name}-{arch}"
        package = temp / name
        bin_dir = package / "bin"
        bin_dir.mkdir(parents=True)
        for tool in tools:
            shutil.copy2(bin_source / tool, bin_dir / tool)
        shutil.copytree(root / "stdlib", package / "stdlib")
        shutil.copytree(root / "examples" / "graphics", package / "examples" / "graphics")
        service = package / "examples/projects/05_loopback_service.rvn"
        service.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(root / "examples/projects/05_loopback_service.rvn", service)
        (package / "docs").mkdir()
        shutil.copytree(root / "examples" / "audio", package / "examples" / "audio")
        for document in ("graphics.md", "physics.md", "ui.md", "audio.md"):
            shutil.copy2(root / "docs" / document, package / "docs" / document)
        for name_to_copy in ("README.md", "LICENSE", "install.sh", "install.ps1", "install.bat"):
            shutil.copy2(root / name_to_copy, package / name_to_copy)
        licenses = package / "licenses"
        licenses.mkdir()
        shutil.copy2(root / "licenses" / "UNICODE-LICENSE.txt", licenses / "UNICODE-LICENSE.txt")
        for index, license_file in enumerate(args.crypto_license, 1):
            shutil.copy2(license_file, licenses / f"OpenSSL-{index}-{license_file.name}.txt")
        editor = root / "editors" / "vscode"
        if args.include_editor:
            if not (editor / "out" / "extension.js").is_file():
                raise RuntimeError("Editor extension must be compiled before packaging")
            shutil.copytree(editor, package / "editors" / "vscode",
                            ignore=shutil.ignore_patterns("node_modules", "src", "tests", "*.vsix"))
            (package / "scripts").mkdir()
            for script in ("install_vscode_ext.sh", "install_vscode_ext.ps1"):
                shutil.copy2(root / "scripts" / script, package / "scripts" / script)

        # Build a real distribution archive, then smoke-test its extracted copy.
        zip_format = os_name == "windows"
        archive = output / (name + (".zip" if zip_format else ".tar.gz"))
        write_release_archive(package, archive, zip_format=zip_format, epoch=archive_epoch())
        extracted = temp / "extracted"
        extracted.mkdir()
        shutil.unpack_archive(str(archive), str(extracted))
        extracted_bin = extracted / name / "bin"
        if os_name != "windows":
            inspector = ["otool", "-L"] if os_name == "darwin" else ["ldd"]
            for tool in tools:
                libraries = run([*inspector, extracted_bin / tool], cwd=work, env=env)
                if re.search(r"lib(?:ssl|crypto)\.(?:so|[0-9.]*dylib)", libraries):
                    raise RuntimeError(f"Unexpected shared OpenSSL dependency in {tool}: {libraries}")
                if os_name == "darwin" and ("/opt/homebrew/" in libraries or "/usr/local/Cellar/" in libraries):
                    raise RuntimeError(f"Package depends on the build machine's Homebrew libraries: {libraries}")
        smoke(extracted_bin, work, env, version, extracted / name / "examples/projects/05_loopback_service.rvn")
        graphics_smoke(extracted_bin, extracted / name / "examples" / "graphics",
                       temp / "archive graphics", env, text_env)

        install_prefix = temp / "installed Raven"
        # Install through a relative prefix: the result must be independent
        # of the shell's working directory and report an absolute path.
        installer_env = dict(env, RAVEN_INSTALL_PREFIX=os.path.relpath(install_prefix, work),
                             RAVEN_NO_PATH_UPDATE="1" if os_name == "windows" else "0",
                             RAVEN_NO_EDITOR="0" if args.include_editor else "1")
        if args.include_editor:
            (home / ".vscode" / "extensions").mkdir(parents=True)
        if os_name == "windows":
            powershell = shutil.which("pwsh") or str(Path(env["SystemRoot"]) / "System32" /
                                                      "WindowsPowerShell" / "v1.0" / "powershell.exe")
            # Never change a runner's real Windows User PATH.
            install_output = run([powershell, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File",
                                  extracted / name / "install.ps1"], cwd=work, env=installer_env)
            verify_windows_install_report(install_output, install_prefix / "bin", install_prefix / "stdlib")
            # Reject a non-filesystem provider before accessing package files
            # or changing the real user environment.
            invalid_prefix_env = dict(installer_env, RAVEN_INSTALL_PREFIX="Env:RAVEN_TEST_INVALID_PREFIX")
            invalid = subprocess.run([powershell, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File",
                                      str(extracted / name / "install.ps1")], cwd=work, env=invalid_prefix_env,
                                     capture_output=True, encoding="utf-8", errors="replace", timeout=60)
            if invalid.returncode == 0 or "must be a FileSystem path" not in invalid.stderr:
                raise RuntimeError(f"Installer did not reject a non-filesystem provider: {invalid.stderr}")
        else:
            # HOME is isolated. Source its generated profile in another CWD,
            # ensuring Raven remains visible after the installing shell exits.
            (home / ".profile").touch()
            run(["/bin/bash", extracted / name / "install.sh"], cwd=work, env=installer_env)
            run(["/bin/sh", "-c", '. "$HOME/.profile"; raven --version'],
                cwd=temp, env=env, expected=banner)
            # A prefix with spaces is quoted in the profile; repeating the
            # install must recognise that quoted entry, not append duplicates.
            run(["/bin/bash", extracted / name / "install.sh"], cwd=work,
                env=dict(installer_env, RAVEN_NO_EDITOR="1"))
            if (home / ".profile").read_text().count("export PATH=") != 1:
                raise RuntimeError("Installer appended duplicate shell-profile PATH entries")
        license_dir = install_prefix / "licenses" if os_name == "windows" else install_prefix / "share" / "raven" / "licenses"
        installed_unicode = license_dir / "UNICODE-LICENSE.txt"
        if not installed_unicode.is_file() or sha256(installed_unicode) != sha256(root / "licenses" / "UNICODE-LICENSE.txt"):
            raise RuntimeError("Installed Unicode data license is missing or changed")
        smoke(install_prefix / "bin", work, env, version, extracted / name / "examples/projects/05_loopback_service.rvn")
        graphics_smoke(install_prefix / "bin", extracted / name / "examples" / "graphics",
                       temp / "installed graphics", env, text_env)
        if args.include_editor:
            installed_editor = home / ".vscode" / "extensions" / "raven-lang"
            for relative in ("package.json", "language-configuration.json", "out/extension.js", "out/lspClient.js", "out/rpcFraming.js", "out/ravenPath.js", "out/statusBar.js"):
                actual = installed_editor / relative
                expected = extracted / name / "editors" / "vscode" / relative
                if not actual.is_file() or sha256(actual) != sha256(expected):
                    raise RuntimeError(f"Packaged editor extension was not installed correctly: {relative}")
            print("Packaged VS Code extension files installed in isolated editor home (activation not tested).")
        # No archive is accepted for a different version or if the program needs
        # build-tree paths. The platform's OS/CRT dependencies still apply.
        checksum = archive.with_name(archive.name + ".sha256")
        checksum.write_text(f"{sha256(archive)}  {archive.name}\n", encoding="ascii")
        print(f"Archive and isolated CLI smoke tests passed: {archive.name}")


if __name__ == "__main__":
    main()
