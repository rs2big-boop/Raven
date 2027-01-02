"""Artifact staging and source preservation tests in an isolated directory."""
from pathlib import Path
import os,shutil,subprocess,sys,tempfile
raven,ravenc,rvm=(Path(a).resolve() for a in sys.argv[1:4])
with tempfile.TemporaryDirectory(prefix="raven artifact transaction ") as d:
    root=Path(d);src=root/"entry source.rvn";source=b"println(42);\n";src.write_bytes(source)
    env=os.environ.copy()
    env["PATH"]=str(raven.parent)+os.pathsep+env.get("PATH","")
    def run(*args,ok=True,environment=env):
        p=subprocess.run([str(a) for a in args],cwd=root,env=environment,capture_output=True,text=True,encoding="utf-8",errors="replace")
        assert (p.returncode==0)==ok,(args,p.returncode,p.stdout,p.stderr)
        return p
    # Protect original source for every output mode, including aliases.
    for mode in ([],["--native"],["--emit-c"],["--c-backend"],["--bundle"]):
        run(ravenc,*mode,src,"-o",src,ok=False);assert src.read_bytes()==source
    hard=root/"source alias.rvc"
    try:os.link(src,hard)
    except OSError:pass
    else:
        run(ravenc,src,"-o",hard,ok=False);assert src.read_bytes()==source and hard.read_bytes()==source
    symlink=root/"source symlink.rvc"
    try:symlink.symlink_to(src)
    except OSError:pass
    else:
        run(ravenc,src,"-o",symlink,ok=False);assert src.read_bytes()==source and symlink.is_symlink()
    # Tool collision tests use copies, never the actual installed binaries.
    tools=root/"private tools";tools.mkdir()
    private=[tools/p.name for p in (raven,ravenc,rvm)]
    for original,copy in zip((raven,ravenc,rvm),private):shutil.copy2(original,copy)
    for target in private:
        before=target.read_bytes()
        run(private[1],src,"-o",target,ok=False)
        assert target.read_bytes()==before
    run(private[0],"build",src,"-o",private[0],ok=False)
    # Successful replacement and a failed parse preserve existing artifacts.
    bc=root/"program with spaces.rvc";bc.write_bytes(b"old")
    run(ravenc,src,"-o",bc);assert run(rvm,bc).stdout.strip()=="42"
    first=bc.read_bytes();run(ravenc,src,"-o",bc);assert bc.read_bytes()==first
    exe=root/("native program"+(".exe" if os.name=="nt" else ""));exe.write_bytes(b"old")
    run(raven,"build",src,"-o",exe);assert run(exe).stdout.strip()=="42"
    executable=exe.read_bytes()
    src.write_text("let =;")
    run(ravenc,src,"-o",bc,ok=False);run(raven,"build",src,"-o",exe,ok=False)
    assert bc.read_bytes()==first and exe.read_bytes()==executable
    src.write_bytes(source)
    cpp=root/"generated source.cpp";cpp.write_bytes(b"old");run(ravenc,"--emit-c",src,"-o",cpp);assert cpp.read_bytes()!=b"old"
    # Host compiler unavailable or falsely successful must not clobber target.
    failed=root/("failed aot"+(".exe" if os.name=="nt" else ""));failed.write_bytes(b"keep")
    bad=env.copy();bad["CXX"]=str(root/"no such compiler")
    run(ravenc,"--c-backend",src,"-o",failed,ok=False,environment=bad);assert failed.read_bytes()==b"keep"
    if os.name!="nt" and Path("/bin/true").exists():
        bad["CXX"]="/bin/true"
        run(ravenc,"--c-backend",src,"-o",failed,ok=False,environment=bad);assert failed.read_bytes()==b"keep"
    run(ravenc,"--c-backend",src,"-o",failed)
    assert run(failed).stdout.strip()=="42"
    run(ravenc,src,"-o",root,ok=False);assert root.is_dir()
    run(ravenc,src,"-o",ok=False)
    run(ravenc,src,src,ok=False)
    run(raven,"build",src,"--unknown",ok=False)
    run(raven,"build",src,"-o",ok=False)
    run(raven,"build",src,"--bundle","--optimize",ok=False)
    assert not list(root.glob(".raven-output-*"))
    print("Artifact staging: source/tool/alias preserved, bytecode/standalone/AOT/C++ replacement, failed parse and missing/false host compiler preserve output, invalid arguments/targets refused PASS")
