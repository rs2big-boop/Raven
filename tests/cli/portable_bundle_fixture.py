"""Portable source bundle CLI: local isolated fixture, no network."""
import os,struct,subprocess,sys,tempfile
from pathlib import Path
raven,ravenc,rvm=(str(Path(x).resolve()) for x in sys.argv[1:4])
with tempfile.TemporaryDirectory(prefix='raven portable bundle ') as temp:
    root=Path(temp);project=root/'project with spaces'
    (project/'src'/'nested').mkdir(parents=True)
    (project/'raven_modules'/'fixture').mkdir(parents=True)
    (project/'raven.json').write_text('{}')
    entry=project/'src'/'nested'/'entry file.rvn'
    entry.write_text('import "fixture";println(answer());')
    (project/'raven_modules'/'fixture'/'fixture.rvn').write_text('import "helper";fn answer(){return base()+1;}')
    (project/'raven_modules'/'fixture'/'helper.rvn').write_text('fn base(){return 41;}')
    def run(*args,ok=True):
        p=subprocess.run(list(map(str,args)),cwd=root,capture_output=True,text=True,encoding='utf-8',errors='replace')
        assert (p.returncode==0)==ok,(args,p.returncode,p.stdout,p.stderr)
        return p
    assert run(raven,entry).stdout.strip()=='42'
    run(ravenc,'--bundle',entry)
    artifact=entry.with_suffix('.rvb')
    original=artifact.read_bytes()
    assert original.startswith(b'RAVEN_BUNDLE_V1\0')
    second=root/'second artifact.rvb'
    run(raven,'build','--bundle',entry,'-o',second)
    assert second.read_bytes()==original
    run(ravenc,'--bundle',entry,'-o',second);assert second.read_bytes()==original
    assert run(rvm,second).stdout.strip()=='42'
    project.rename(root/'hidden source')
    assert run(rvm,second).stdout.strip()=='42'
    assert 'interpreter' in run(rvm,'--benchmark',second).stdout
    run(rvm,'--disasm',second,ok=False)
    run(rvm,'--legacy-v1=development',second,ok=False)
    (root/'hidden source').rename(project)
    # Protect other files and source from accidentally being overwritten.
    unrelated=root/'unrelated.rvb';unrelated.write_bytes(b'keep me')
    run(ravenc,'--bundle',entry,'-o',unrelated,ok=False)
    assert unrelated.read_bytes()==b'keep me'
    before=entry.read_bytes()
    run(ravenc,'--bundle',entry,'-o',entry,ok=False);assert entry.read_bytes()==before
    run(raven,'build','--bundle','--bytecode',entry,'-o',root/'conflict.rvb',ok=False)
    assert not (root/'conflict.rvb').exists()
    run(ravenc,'--bundle','--optimize',entry,'-o',root/'optimized.rvb',ok=False)
    assert not (root/'optimized.rvb').exists()
    entry.write_text('import "unknown-package";println(7);')
    missing=root/'missing.rvb';run(ravenc,'--bundle',entry,'-o',missing,ok=False);assert not missing.exists()
    oversized=root/'oversized source.rvn'
    with oversized.open('wb') as f:f.truncate(64*1024*1024+1)
    run(ravenc,'--bundle',oversized,'-o',missing,ok=False);assert not missing.exists()
    # Reject all truncations of a small real artifact, incorrect magic,
    # trailing bytes, and malformed unused module syntax before executing.
    damaged=root/'damaged.rvb'
    for length in range(len(original)):
        damaged.write_bytes(original[:length])
        assert not run(rvm,damaged,ok=False).stdout.strip()
    for bad in (b'X'+original[1:],original+b'garbage'):
        damaged.write_bytes(bad);assert not run(rvm,damaged,ok=False).stdout.strip()
    def u32(number):return struct.pack('<I',number)
    def field(data):return u32(len(data))+data
    def module(source,edges=()):
        return field(source)+u32(len(edges))+b''.join(field(name)+u32(target) for name,target in edges)
    magic=b'RAVEN_BUNDLE_V1\0'
    damaged.write_bytes(magic+u32(2)+module(b'println("SIDE EFFECT");')+module(b'let =;'))
    assert not run(rvm,damaged,ok=False).stdout.strip()
    damaged.write_bytes(magic+u32(1)+module(b'println("SIDE EFFECT"); import "missing";'))
    assert not run(rvm,damaged,ok=False).stdout.strip()
    # Sparse oversized artifact fails before allocating a payload.
    with damaged.open('wb') as f:f.write(magic);f.truncate(64*1024*1024+17)
    assert not run(rvm,damaged,ok=False).stdout.strip()
    print('Portable bundle: deterministic build, cross-directory module replay, mode diagnostics, 100% truncation rejection, malformed module/import rejection before execution, bounded size and output preservation PASS')
