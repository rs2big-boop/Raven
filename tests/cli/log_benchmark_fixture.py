"""Exercise the real log benchmark driver with small stand-in executables."""
import json
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

driver = Path(__file__).resolve().parents[1] / "benchmark" / "logs" / "compare.py"
with tempfile.TemporaryDirectory(prefix="raven log benchmark fixture ") as folder:
    # Exercise macOS-style aliased temporary directories on every UNIX
    # runner: the driver intentionally reports canonical executable paths.
    real_root = Path(folder) / "real"
    real_root.mkdir()
    root = Path(folder) / "alias"
    root.symlink_to(real_root, target_is_directory=True)
    helper = root / "implementation.py"
    trace = root / "trace.log"
    helper.write_text(
        "import os, pathlib, sys, time\n"
        "label = sys.argv[1]\n"
        "with open(os.environ['RAVEN_BENCH_TRACE'], 'a') as trace: trace.write(label + '\\n')\n"
        "if label == 'slow': time.sleep(5)\n"
        "raw = pathlib.Path('events.log').read_bytes()\n"
        "out = raw.lower().replace(b'\\r\\n', b'\\n').replace(b'service=api-gateway', b'service=edge')\n"
        "if label != 'missing': pathlib.Path('normalized.log').write_bytes(b'bad' if label == 'wrong' else out)\n"
        "if label == 'mutate': pathlib.Path('events.log').write_bytes(b'bad')\n"
        "print('child stdout must not corrupt JSON')\n"
    )

    def launcher(label):
        # Identical executable basenames test disambiguation by full paths.
        directory = root / label
        directory.mkdir()
        path = directory / "benchmark binary"
        path.write_text("#!/bin/sh\nexec " + " ".join(map(shlex.quote, (sys.executable, str(helper), label))) + ' "$@"\n')
        path.chmod(0o755)
        return path

    bins = [launcher(label) for label in ("vm", "cpp", "rust", "wrong", "missing", "mutate", "slow")]

    def run(*args, success=True):
        proc = subprocess.run([sys.executable, str(driver), *map(str, args)],
                              cwd=root, env=dict(os.environ, RAVEN_BENCH_TRACE=str(trace)),
                              capture_output=True, text=True, timeout=30)
        assert (proc.returncode == 0) == success, (proc.returncode, proc.stdout, proc.stderr)
        return proc

    output = run("--warmup", 2, "--runs", 6, "--json", *bins[:3])
    report = json.loads(output.stdout)
    assert report["runs"] == 6 and report["warmup"] == 2 and report["output_verified"]
    assert report["warmup_orders"] == [[0, 1, 2], [1, 2, 0]]
    orders = report["measured_orders"]
    assert len(orders) == 6
    for position in range(3):
        assert sorted(order[position] for order in orders) == [0, 0, 1, 1, 2, 2]
    labels = ("vm", "cpp", "rust")
    assert trace.read_text().splitlines() == [
        labels[i] for order in report["warmup_orders"] + orders for i in order]
    assert report["input_bytes"] == 1328932 and report["output_bytes"] == 1236094
    assert report["output_sha256"] == "dee4fece70a44b3c3690016f236cbfafb50fc88711186cfcb41cd3bf3513a897"
    for path, implementation in zip(bins[:3], report["implementations"]):
        assert Path(implementation["command"][0]) == path.resolve()
        assert len(implementation["samples_ms"]) == 6
        assert implementation["min_ms"] <= implementation["median_ms"] <= implementation["max_ms"]

    plain = run("--warmup", 0, "--runs", 1, *bins[:2])
    assert str(bins[0].resolve()) in plain.stdout and str(bins[1].resolve()) in plain.stdout
    for i, diagnostic in ((3, "output mismatch"), (4, "output mismatch"), (5, "input fixture modified")):
        failure = run("--warmup", 0, "--runs", 1, bins[0], bins[i], success=False)
        assert diagnostic in failure.stderr
    failure = run("--warmup", 0, "--runs", 1, "--timeout", 1, bins[0], bins[6], success=False)
    assert "timeout after 1s" in failure.stderr
    failure = run("--runs", 0, *bins[:2], success=False)
    assert "1..100" in failure.stderr

    if hasattr(os, "sched_getaffinity") and hasattr(os, "sched_setaffinity"):
        cpu = min(os.sched_getaffinity(0))
        pinned = json.loads(run("--cpu", cpu, "--warmup", 0, "--runs", 1, "--json", *bins[:2]).stdout)
        assert pinned["cpu_affinity"] == [cpu]
print("Balanced repetitions, exact fixture hashes, raw timing report, controlled failures and optional Linux CPU affinity PASS")
