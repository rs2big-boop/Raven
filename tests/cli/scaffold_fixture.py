import json,os,stat,subprocess,sys,tempfile
from pathlib import Path
raven=Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory(prefix='raven safe scaffold ') as d:
 root=Path(d)
 def run(*args,cwd=root,ok=True):
  p=subprocess.run([str(raven),*map(str,args)],cwd=cwd,capture_output=True,text=True,encoding='utf-8',errors='replace')
  assert (p.returncode==0)==ok,(args,p.returncode,p.stdout,p.stderr)
  return p.stdout+p.stderr
 proj=root/('quoted " project' if os.name!='nt' else 'project with spaces')
 run('init',proj)
 manifest=proj/'raven.json';source=proj/'src'/'main.rvn'
 assert json.loads(manifest.read_text())['name']==proj.name
 assert 'Hello, Raven!' in run('run',source,cwd=proj)
 assert '1 file(s) passed, 0 file(s) failed' in run('test',cwd=proj)
 source.write_text('println("keep");')
 before=manifest.read_bytes();run('init',proj,ok=False);assert source.read_text()=='println("keep");' and manifest.read_bytes()==before
 # Existing ignored paths and tests are preserved; existing source blocks scaffolding.
 p=root/'existing';(p/'src').mkdir(parents=True);(p/'tests').mkdir();(p/'.gitignore').write_text('keep ignore');(p/'tests'/'main_test.rvn').write_text('assert(true,"keep test");')
 run('init',p);assert (p/'.gitignore').read_text()=='keep ignore' and (p/'tests'/'main_test.rvn').read_text()=='assert(true,"keep test");'
 q=root/'existing-source';(q/'src').mkdir(parents=True);(q/'src'/'main.rvn').write_text('keep src')
 run('init',q,ok=False);assert not (q/'raven.json').exists() and not (q/'tests').exists() and (q/'src'/'main.rvn').read_text()=='keep src'
 outside=root/'outside';outside.mkdir();z=root/'symlink-dir';z.mkdir()
 try:(z/'src').symlink_to(outside,target_is_directory=True)
 except OSError:pass
 else:
  run('init',z,ok=False);assert not (outside/'main.rvn').exists() and not (z/'raven.json').exists()
 # Formatter in-place preserves bits/permissions and rejects alias writes.
 f=root/'format.rvn';f.write_bytes(b'fn f() {\r\nprintln(42);   \r\n}\r\n')
 original=f.read_bytes();res=subprocess.run([str(raven),'fmt',str(f)],cwd=root,capture_output=True)
 assert res.returncode==0 and res.stdout!=original,(res.stdout,res.stderr)
 if os.name!='nt':f.chmod(0o640)
 run('fmt','-w',f);assert f.read_bytes()==res.stdout
 if os.name!='nt':assert stat.S_IMODE(f.stat().st_mode)==0o640
 f.write_bytes(original);alias=root/'hard alias.rvn'
 try:os.link(f,alias)
 except OSError:pass
 else:run('fmt','-w',alias,ok=False);assert f.read_bytes()==original;alias.unlink()
 link=root/'symlink.rvn'
 try:link.symlink_to(f)
 except OSError:pass
 else:run('fmt','-w',link,ok=False);assert f.read_bytes()==original and link.is_symlink()
 # Bench executes a source file with the correct import root and propagates errors.
 bdir=root/'bench project';bdir.mkdir();(bdir/'helper.rvn').write_text('fn answer(){return 42;}')
 bench=bdir/'main.rvn';bench.write_text('import "helper";println(answer());')
 assert '42' in run('bench',bench)
 bench.write_text('let =;');run('bench',bench,ok=False)
 print('Scaffold safe JSON/paths/exclusive files, existing project/source/ignore/tests preserved, starter test works, formatter exact/permissions/alias refusal, benchmark import/error status PASS')
