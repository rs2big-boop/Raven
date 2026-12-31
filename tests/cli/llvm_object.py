"""Compile, link and run a text pipeline. Usage: llvm_object.py ravenc library c++."""
from pathlib import Path
import subprocess
import sys
import tempfile

compiler, runtime = (str(Path(p).resolve()) for p in sys.argv[1:3])
linker = sys.argv[3]
with tempfile.TemporaryDirectory(prefix="raven object ") as directory:
    root = Path(directory)
    src = root / "pipeline.rvn"
    obj = root / "pipeline.o"
    exe = root / "pipeline"
    data = b"aAA\r\nBaNaNa\x00\xffend\n"
    (root / "input").write_bytes(data)
    src.write_text('''
        let source = read_file("input");
        let lowered = to_lower(source);
        write_file("lower", replace(lowered, "aa", "b"));
        write_file("upper", replace(to_upper(source), "A", "ABC"));
        write_file("original", source);
    ''')
    compile_cmd = [compiler, "--emit-object", str(src), "-o", str(obj)]
    subprocess.run(compile_cmd, check=True)
    subprocess.run([linker, str(obj), runtime, "-o", str(exe)], check=True)
    subprocess.run([exe], cwd=root, check=True)
    outputs = {"original": data, "lower": data.lower().replace(b"aa", b"b"),
               "upper": data.upper().replace(b"A", b"ABC")}
    for name, expected in outputs.items():
        if (root / name).read_bytes() != expected:
            raise SystemExit(f"incorrect {name} output")
    (root / "input").unlink()
    if subprocess.run([exe], cwd=root).returncode == 0:
        raise SystemExit("missing input must cause a nonzero exit")
    previous = obj.read_bytes()
    for invalid in ['print(42);', 'let a = read_file("input");',
                    'let a = read_file("input"); write_file("out", missing);']:
        src.write_text(invalid)
        if subprocess.run(compile_cmd).returncode == 0 or obj.read_bytes() != previous:
            raise SystemExit("unsupported program must leave prior output intact")
    src.write_text('write_file("out", read_file("input"));')
    if subprocess.run([compiler, "--emit-object", src, "-o", src]).returncode == 0:
        raise SystemExit("source and object must be distinct")
