"""Run on Linux. Supply RVM, C++ and optionally Rust/Go executable paths."""
import os
from pathlib import Path
from statistics import median
import subprocess
import sys
import tempfile
from time import perf_counter_ns

script = Path(__file__).with_name("normalize.rvn").resolve()
if len(sys.argv) < 3:
    raise SystemExit("usage: compare.py RVM CPP [RUST GO ...]")
commands = [[str(Path(p).resolve())] for p in sys.argv[1:]]
for cmd in commands:
    if Path(cmd[0]).name.startswith("rvm"):
        cmd.append(str(script))
commands[0] = [commands[0][0], str(script)]
raw = b"".join(
    (f"2026-01-01T12:00:{n % 60:02d}Z SERVICE={'API-GATEWAY' if n % 3 else 'WORKER'} "
     f"ROUTE=/Orders/{n % 500} STATUS={500 if n % 37 == 0 else 200} ID={n:08d}\r\n").encode()
    for n in range(16384)
)
expected = raw.lower().replace(b"\r\n", b"\n").replace(b"service=api-gateway", b"service=edge")
samples = [[] for _ in commands]
with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    (root / "events.log").write_bytes(raw)
    result = root / "normalized.log"
    for trial in range(7):
        order = range(len(commands)) if trial % 2 == 0 else reversed(range(len(commands)))
        for i in order:
            result.unlink(missing_ok=True)
            start = perf_counter_ns()
            subprocess.run(commands[i], cwd=root, env=dict(os.environ, LC_ALL="C"), check=True)
            elapsed = perf_counter_ns() - start
            if result.read_bytes() != expected:
                raise SystemExit(f"output mismatch for {commands[i]}")
            if trial:
                samples[i].append(elapsed / 1e6)
print(f"logs: {len(raw)} bytes in, {len(expected)} bytes out")
for command, times in zip(commands, samples):
    print(f"{Path(command[0]).name} median ms: {median(times):.3f}")
