import pathlib
import subprocess
import sys
import tempfile

raven = pathlib.Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory(prefix="raven doc project ") as folder:
    path=pathlib.Path(folder)/"source file.rvn"
    path.write_text('''// Test docs.
fn add(x: Number=1, y=[1,2]): Number { return x; }
println("DO NOT EXECUTE");
''',encoding="utf-8")
    result=subprocess.run([raven,"doc",path],capture_output=True,text=True,encoding="utf-8")
    assert result.returncode==0 and "DO NOT EXECUTE" not in result.stdout, (result.returncode,result.stdout,result.stderr)
    assert "fn add(x: Number=1, y=[1,2]): Number" in result.stdout and "Test docs." in result.stdout
    path.write_text("fn invalid(",encoding="utf-8")
    result=subprocess.run([raven,"doc",path],capture_output=True,text=True,encoding="utf-8")
    assert result.returncode==65 and not result.stdout and "Cannot document" in result.stderr,(result.returncode,result.stdout,result.stderr)
print("Parsed signature, comments, no execution and invalid-source exit status PASS")
