import subprocess,sys,tempfile
from pathlib import Path
raven=Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory(prefix="raven static import check ") as tmp:
 root=Path(tmp);project=root/'project';project.mkdir();src=project/'src';src.mkdir()
 (project/'raven.json').write_text('{}')
 entry=src/'main.rvn';dep=src/'helper.rvn';marker=root/'executed'
 entry.write_text('import "helper";println(answer());')
 dep.write_text('write_file("executed","no");fn answer(){return 42;}')
 def run(*args,ok=True):
  r=subprocess.run([str(raven),*map(str,args)],cwd=root,capture_output=True,text=True,encoding="utf-8",errors="replace")
  assert (r.returncode==0)==ok,(args,r.returncode,r.stdout,r.stderr);return r.stdout+r.stderr
 out=run('check','--imports',entry);assert 'Checked 2 source module(s)' in out and not marker.exists()
 # Imported type errors are source-located, without evaluating the module.
 dep.write_text('let bad:Number="wrong";fn answer(){return 42;}')
 out=run('check','--imports',entry,ok=False);assert 'helper.rvn' in out and 'Error:' in out and not marker.exists()
 dep.write_text('let =;');out=run('check','--imports',entry,ok=False);assert 'helper.rvn' in out
 dep.unlink();out=run('check','--imports',entry,ok=False);assert 'cannot resolve import' in out and 'helper' in out
 # Default root-only lint remains compatible.
 run('check',entry)
 dep.write_text('let unused=1;fn answer(){return 42;}')
 out=run('vet','--imports','--strict',entry,ok=False);assert 'helper.rvn' in out and 'Warning:' in out
 print('Transitive static import check resolves outside CWD, source-located lint/parser/missing import failures and strict warnings, no execution PASS')
