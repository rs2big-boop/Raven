import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
raven=Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory(prefix="raven doctor fixture ") as folder:
    root=Path(folder)
    env=os.environ.copy()
    env["CXX"]=str(root/"missing-compiler")
    p=subprocess.run([str(raven),"doctor","--json"],cwd=root,env=env,capture_output=True,text=True,encoding="utf-8")
    assert p.returncode==0,(p.stdout,p.stderr)
    data=json.loads(p.stdout)
    assert data["version"] and data["bytecode_version"]>=2
    assert data["host_compiler"]==env["CXX"] and data["host_compiler_candidate"] is False
    assert all(isinstance(data[key],bool) for key in ["native_library_candidate","native_headers_candidate","sdl2_window_api","sdl2_gamepad_api","font_api","text_shaping_api","audio_api","llvm_jit_build"])
    assert not list(root.iterdir()),"diagnostics modified the project directory"
    p=subprocess.run([str(raven),"doctor","--bad"],cwd=root,capture_output=True,text=True)
    assert p.returncode==64
print("Local doctor JSON, optional capabilities, missing compiler and nonmutation PASS")
