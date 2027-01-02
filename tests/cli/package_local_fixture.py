from pathlib import Path
import tempfile,subprocess,json,os,sys
raven=str(Path(sys.argv[1]).resolve()) if len(sys.argv)>1 else str(Path(__file__).parent/'raven')
compiler=str(Path(sys.argv[2]).resolve()) if len(sys.argv)>2 else None
vm=str(Path(sys.argv[3]).resolve()) if len(sys.argv)>3 else None
exe_suffix=sys.argv[4] if len(sys.argv)>4 else ('.exe' if os.name=='nt' else '')
with tempfile.TemporaryDirectory(prefix='raven package fixture ') as d:
 root=Path(d);repo=root/'example-pkg';repo.mkdir();project=root/'project';project.mkdir()
 def git(*args):
  r=subprocess.run(['git','-C',str(repo),*args],capture_output=True,text=True,encoding="utf-8",errors="replace");assert not r.returncode,(r.stdout,r.stderr);return r.stdout.strip()
 def run(*args,ok=True,cwd=project):
  r=subprocess.run([raven,'pkg',*args],cwd=cwd,capture_output=True,text=True,encoding="utf-8",errors="replace");assert (r.returncode==0)==ok,(args,r.returncode,r.stdout,r.stderr);return r.stdout+r.stderr
 git('init','-b','main');git('config','user.name','Local Fixture');git('config','user.email','fixture@example.invalid');git('config','commit.gpgsign','false');git('config','tag.gpgsign','false')
 (repo/'.gitignore').write_text('ignored.txt\n')
 (repo/'example-pkg.rvn').write_text('fn answer(){return 41;}')
 git('add','.');git('commit','-m','first');one=git('rev-parse','HEAD');git('tag','v1')
 (repo/'example-pkg.rvn').write_text('fn answer(){return 42;}')
 git('add','.');git('commit','-m','second');two=git('rev-parse','HEAD')
 run('install',str(repo),'not-a-ref',ok=False)
 assert not (project/'raven_modules'/'example-pkg').exists() and not (project/'raven.lock').exists()
 run('install',str(repo),'v1')
 lock=(project/'raven.lock').read_bytes();assert ('git:'+one).encode() in lock and two.encode() not in lock
 dest=project/'raven_modules'/'example-pkg';assert (dest/'example-pkg.rvn').read_text().endswith('41;}')
 run('install',str(repo),'v1');assert (project/'raven.lock').read_bytes()==lock
 assert '1 of 1 locked package(s) verified' in run('verify')
 index=(dest/'.git'/'index').read_bytes();assert (project/'raven.lock').read_bytes()==lock
 assert '1 of 1 locked package(s) verified' in run('verify');assert (dest/'.git'/'index').read_bytes()==index
 (dest/'verify-local.txt').write_text('preserve');assert 'local files' in run('verify',ok=False);assert (dest/'verify-local.txt').read_text()=='preserve';(dest/'verify-local.txt').unlink()
 unmanaged=project/'raven_modules'/'unmanaged';unmanaged.mkdir();assert 'not lock-managed' in run('verify',ok=False);unmanaged.rmdir()

 assert 'pinned' in run('update','example-pkg');assert (project/'raven.lock').read_bytes()==lock
 (dest/'changed.txt').write_text('keep me');run('uninstall','example-pkg',ok=False);assert (dest/'changed.txt').read_text()=='keep me'
 (dest/'changed.txt').unlink()
 (dest/'ignored.txt').write_text('ignored user data');run('uninstall','example-pkg',ok=False);assert (dest/'ignored.txt').read_text()=='ignored user data';(dest/'ignored.txt').unlink()
 run('install',str(repo),'main',ok=False);assert (project/'raven.lock').read_bytes()==lock
 run('uninstall','example-pkg');assert not dest.exists()
 run('init','myapp');run('add','example-pkg',str(repo));assert 'missing lock entry' in run('verify',ok=False);run('install')
 assert ('git:'+two).encode() in (project/'raven.lock').read_bytes()
 first=(project/'raven.lock').read_bytes();run('install');assert first==(project/'raven.lock').read_bytes()
 manifest=project/'raven.json';saved_manifest=manifest.read_bytes();assert 'verified' in run('verify')
 changed=json.loads(saved_manifest);changed['dependencies']['example-pkg']='other';manifest.write_text(json.dumps(changed))
 assert 'manifest differs from lock' in run('verify',ok=False);manifest.write_bytes(saved_manifest)
 assert first==(project/'raven.lock').read_bytes()
 # Fresh project contains only a manifest and lock; reproduces committed HEAD.
 fresh=root/'fresh project';fresh.mkdir()
 (fresh/'raven.json').write_bytes((project/'raven.json').read_bytes());(fresh/'raven.lock').write_bytes(first)
 (repo/'example-pkg.rvn').write_text('fn answer(){return 43;}');git('add','.');git('commit','-m','third')
 run('install',cwd=fresh);assert (fresh/'raven_modules'/'example-pkg'/'example-pkg.rvn').read_text().endswith('42;}')
 assert first==(fresh/'raven.lock').read_bytes()
 # A verified existing checkout remains usable when a local source disappears.
 moved=root/'temporarily offline source';repo.rename(moved)
 run('install',cwd=fresh);assert first==(fresh/'raven.lock').read_bytes();assert '1 of 1 locked package(s) verified' in run('verify',cwd=fresh)
 moved.rename(repo)
 assert 'locked' in run('list')
 assert 'not a live or verified registry' in run('search')
 assert 'unverified' in run('info','raven-router')
 run('info','nonexistent-example-xyz',ok=False)
 if compiler and vm:
  source=fresh/'src'/'nested'/'entry source.rvn';source.parent.mkdir(parents=True);source.write_text('import "example-pkg";println(answer());')
  def cmd(*args,cwd=fresh):
   r=subprocess.run(list(map(str,args)),cwd=cwd,capture_output=True,text=True,encoding="utf-8",errors="replace");assert not r.returncode,(args,r.stdout,r.stderr);return r.stdout.strip()
  assert cmd(raven,source,cwd=root)=='42'
  code=fresh/'package program.rvc'
  rejected=subprocess.run([compiler,str(source),'-o',str(code)],cwd=fresh,capture_output=True,text=True,encoding="utf-8",errors="replace")
  assert rejected.returncode!=0 and 'module imports' in rejected.stderr and not code.exists(),(rejected.stdout,rejected.stderr)
  standalone=fresh/('package program'+exe_suffix);cmd(raven,'build',source,'-o',standalone,cwd=root);assert cmd(standalone)=='42'
  # Run the bundled output from another directory after temporarily moving the checkout.
  installed=fresh/'raven_modules';hidden=fresh/'not-installed';installed.rename(hidden)
  assert cmd(standalone,cwd=root)=='42'
  hidden.rename(installed)
 third=git('rev-parse','HEAD')
 (dest/'changed.txt').write_text('keep');run('update','example-pkg',ok=False);assert (dest/'changed.txt').read_text()=='keep';(dest/'changed.txt').unlink()
 assert 'advanced' in run('update','example-pkg')
 updated=(project/'raven.lock').read_bytes()
 assert ('git:'+third).encode() in updated and (dest/'example-pkg.rvn').read_text().endswith('43;}')
 assert 'already current' in run('update')
 # A non-fast-forward upstream cannot overwrite the user's pinned worktree.
 git('reset','--hard',one);run('update','example-pkg',ok=False);assert updated==(project/'raven.lock').read_bytes()
 assert (dest/'example-pkg.rvn').read_text().endswith('43;}')
 guard=project/'.raven-package-lock';guard.mkdir()
 run('install',ok=False);run('update',ok=False);run('add','held','1.0',ok=False)
 assert guard.is_dir() and updated==(project/'raven.lock').read_bytes()
 guard.rmdir()
 print('Local fixture: exact tagged and HEAD Git commit locks, missing reference failure, existing clean no-op, dirty uninstall refusal, pinned reinstall after source advanced, fast-forward update, history rewind and project lock refusal PASS')
