import json
from pathlib import Path
import subprocess
import sys
import tempfile
raven=Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory(prefix="raven bench fixture ") as folder:
    root=Path(folder);path=root/"main program.rvn"
    (root/"helper.rvn").write_text('fn answer(){return 42;}')
    path.write_text('import "helper";println(answer());')
    def run(*args,expected=0):
        p=subprocess.run([str(raven),"bench",*map(str,args)],cwd=root,capture_output=True,text=True)
        assert p.returncode==expected,(args,p.returncode,p.stdout,p.stderr)
        return p
    p=run(path,"--runs","3","--warmup","1","--verify-output","--json")
    data=json.loads(p.stdout);assert data["engine"]=="interpreter-process" and data["runs"]==3 and data["warmup"]==1
    assert data["output_verified"] and data["min_ms"]<=data["median_ms"]<=data["max_ms"] and data["output_bytes"] in (3,4)
    p=run(path);assert "42" in p.stdout and "Benchmark Result" in p.stdout
    run(path,"--runs","0",expected=64);run(path,"--verify-output",expected=64)
    path.write_text('let n=0;if file_exists("count.txt"){n=num(read_file("count.txt"));}n+=1;write_file("count.txt",str(n));println(n);')
    p=run(path,"--runs","2","--verify-output",expected=1);assert "output differed" in p.stderr
    path.write_text("fn incomplete(");run(path,"--runs","2",expected=65)
print("Fresh-process benchmark stats, imports, exact-output mismatch, options and child errors PASS")
