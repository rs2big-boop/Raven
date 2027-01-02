import subprocess,sys,tempfile
from pathlib import Path
raven,ravenc=map(lambda x:str(Path(x).resolve()),sys.argv[1:3])
with tempfile.TemporaryDirectory(prefix='raven launch artifact ') as d:
 root=Path(d);src=root/'entry.rvn';helper=root/'helper.rvn'
 def call(*args,ok=True):
  r=subprocess.run([str(x) for x in args],cwd=root,capture_output=True,text=True,encoding='utf-8',errors='replace')
  assert (r.returncode==0)==ok,(args,r.returncode,r.stdout,r.stderr)
  return r.stdout.strip()
 src.write_text('import "helper";println(answer());');helper.write_text('fn answer(){return 42;}')
 bundle=root/'entry.rvb';call(ravenc,'--bundle',src,'-o',bundle)
 src.unlink();helper.unlink()
 assert call(raven,'run',bundle)==call(raven,bundle)=='42'
 call(raven,'--vm',bundle,ok=False);call(raven,'--disasm',bundle,ok=False)
 src.write_text('println(42);');bc=root/'entry.rvc';call(ravenc,src,'-o',bc);src.unlink()
 assert call(raven,'run',bc)==call(raven,'--vm',bc)==call(raven,bc)=='42'
 assert 'OP_' in call(raven,'--disasm',bc)
 bc.write_bytes(bc.read_bytes()+b'junk')
 call(raven,'run',bc,ok=False);call(raven,'--disasm',bc,ok=False)
 print('Launcher recognizes source bundle and bytecode, precise mode rejection, verified disassembly, trailing data refusal PASS')
