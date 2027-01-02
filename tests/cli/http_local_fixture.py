import pathlib, socket, subprocess, sys, time, tempfile, shutil

SOURCE = 'import "stdlib/http/server";\nlet srv=create_http_server();\nsrv.request_timeout_ms=1000;\nsrv.post("/items",fn(req,res){res.send(req.body);});\nsrv.get("/ok",fn(req,res){res.send("ok");});\nsrv.get("/fail",fn(req,res){throw "internal example";});\nsrv.get("/empty",fn(req,res){});\nif (!srv.listen("127.0.0.1",0)) { throw "cannot bind test"; }\nwrite_file("port.txt",str(srv.tcp_server.port));\nlet i=0; while (i<6) { i+=1;\n    if (!srv.accept_one()) { throw "accept failed"; }\n}\nsrv.close();\nprintln("complete");\n'

APP_SOURCE = 'import "stdlib/web/app";\nlet app=create_web_app();\napp.static_files("/assets","assets");\napp.static_file("/logo.bin","assets","data.bin");\napp.get("/",fn(req,res){res.send("ready");});\napp.get("/quit",fn(req,res){res.send("bye"); app.close();});\nassert(app.start(0),"app lifecycle");\nassert(app.running && app.port>0,"app lifecycle");\nassert(!app.start(0),"app lifecycle");\nwrite_file("port.txt",str(app.port));\nwhile (app.running) { app.accept_one(); }\nassert(app.port==0,"app lifecycle");\nassert(!app.accept_one(),"app lifecycle");\nprintln("complete");\n'

def exercise(command, cwd, app=False):
    portfile=cwd/"port.txt"
    portfile.unlink(missing_ok=True)
    with subprocess.Popen(command,cwd=cwd,stdout=subprocess.PIPE,stderr=subprocess.PIPE) as p:
        try:
            deadline=time.monotonic()+8
            port=0
            while p.poll() is None and time.monotonic()<deadline:
                try:
                    candidate=int(portfile.read_text())
                    if 1<=candidate<=65535:
                        port=candidate
                        break
                except (OSError,ValueError):
                    pass
                time.sleep(.025)
            assert port, "local test listener failed to start"
            def exchange(chunks, *, halfclose=False, status=200, body=b''):
                with socket.create_connection(('127.0.0.1',port),timeout=4) as s:
                    s.settimeout(4)
                    for chunk in chunks:
                        s.sendall(chunk)
                        time.sleep(.02)
                    if halfclose: s.shutdown(socket.SHUT_WR)
                    out=b''
                    while True:
                        data=s.recv(8192)
                        if not data: break
                        out+=data
                head,actual=out.split(b'\r\n\r\n',1)
                lines=head.split(b'\r\n')
                assert int(lines[0].split()[1])==status,out
                fields=dict(line.lower().split(b': ',1) for line in lines[1:])
                assert fields[b'connection']==b'close',out
                if status in (204,304):
                    assert b'content-length' not in fields and actual==b'',out
                else:
                    assert int(fields[b'content-length'])==len(actual),out
                assert actual==body,(actual,body)
            if app:
                exchange([b'GET / HTTP/1.1\r\nHost: localhost\r\n\r\n'],body=b'ready')
                exchange([b'GET /assets/data.bin HTTP/1.1\r\nHost: localhost\r\n\r\n'],body=b'abc\x00xyz')
                exchange([b'GET /logo.bin HTTP/1.1\r\nHost: localhost\r\n\r\n'],body=b'abc\x00xyz')
                exchange([b'GET /assets/empty.txt HTTP/1.1\r\nHost: localhost\r\n\r\n'],body=b'')
                exchange([b'GET /assets/missing.txt HTTP/1.1\r\nHost: localhost\r\n\r\n'],status=404,body=b'Not Found')
                exchange([b'GET /quit HTTP/1.1\r\nHost: localhost\r\n\r\n'],body=b'bye')
            else:
                body='hello שלום 🌿'.encode()
                exchange([b'POST /items HTTP/1.1\r\nHost: localhost\r\nContent-Length: '+str(len(body)).encode()+b'\r\n\r',b'\n'+body[:2],body[2:]],body=body)
                exchange([b'GET /ok HTTP/1.1\r\nHost: localhost\r\n\r\n'],body=b'ok')
                exchange([b'POST /items HTTP/1.1\r\nHost: localhost\r\nContent-Length: 8\r\n\r\nhello'],halfclose=True,status=400,body=b'Bad Request')
                exchange([b'GET /ok HTTP/1.1\r\n'],status=400,body=b'Bad Request')
                exchange([b'GET /fail HTTP/1.1\r\nHost: localhost\r\n\r\n'],status=500,body=b'Internal Server Error')
                exchange([b'GET /empty HTTP/1.1\r\nHost: localhost\r\n\r\n'],status=204)
            stdout,stderr=p.communicate(timeout=5)
            assert p.returncode==0 and stdout.strip()==b'complete',(p.returncode,stdout,stderr)
            print('Web app lifecycle PASS' if app else 'Local loopback HTTP: fragmented UTF-8 body, GET, EOF, deadline, handler failure, empty response PASS')
        finally:
            if p.poll() is None: p.kill();p.communicate()


if __name__ == "__main__":
    raven=pathlib.Path(sys.argv[1]).resolve()
    root=pathlib.Path(sys.argv[2]).resolve()
    suffix=sys.argv[3] if len(sys.argv)>3 else ""
    with tempfile.TemporaryDirectory(prefix="raven-http-local-") as temp:
        folder=pathlib.Path(temp)
        source=folder/"src"
        source.mkdir()
        shutil.copytree(root/"stdlib",source/"stdlib")
        entry=source/"localhost_test.rvn"
        entry.write_text(SOURCE,encoding="utf-8")
        exercise([str(raven),str(entry)],source)
        exe=folder/("http-server"+suffix)
        subprocess.run([str(raven),"build",str(entry),"-o",str(exe)],cwd=source,check=True,timeout=20,capture_output=True)
        isolated=folder/"isolated"
        isolated.mkdir()
        exercise([str(exe)],isolated)
        entry.write_text(APP_SOURCE,encoding="utf-8")
        assets=source/"assets"
        assets.mkdir()
        (assets/"data.bin").write_bytes(b"abc\x00xyz")
        (assets/"empty.txt").write_bytes(b"")
        exercise([str(raven),str(entry)],source,app=True)
        app_exe=folder/("web-app"+suffix)
        subprocess.run([str(raven),"build",str(entry),"-o",str(app_exe)],cwd=source,check=True,timeout=20,capture_output=True)
        shutil.copytree(assets,isolated/"assets")
        exercise([str(app_exe)],isolated,app=True)
