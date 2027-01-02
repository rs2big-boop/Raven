"""Compare fresh-process log normalization, with exact file verification."""
import argparse
import hashlib
import json
import os
from pathlib import Path
from statistics import median
import subprocess
import tempfile
from time import perf_counter_ns

SCRIPT = Path(__file__).with_name("normalize.rvn").resolve()


def bounded_int(low, high):
    def parse(text):
        try:
            value = int(text)
        except ValueError as error:
            raise argparse.ArgumentTypeError("must be an integer") from error
        if not low <= value <= high:
            raise argparse.ArgumentTypeError(f"must be in {low}..{high}")
        return value
    return parse


def trial_order(count, trial):
    # Each full cycle visits every position once; reverse neighboring
    # implementations in the next cycle to reduce directional carryover.
    order = list(range(count))
    if (trial // count) % 2:
        order.reverse()
    offset = trial % count
    return order[offset:] + order[:offset]


def cpu_affinity(parser, cpu):
    get_affinity = getattr(os, "sched_getaffinity", None)
    set_affinity = getattr(os, "sched_setaffinity", None)
    if cpu is not None:
        if get_affinity is None or set_affinity is None:
            parser.error("--cpu affinity requires Linux scheduler support")
        try:
            if cpu not in get_affinity(0):
                parser.error("--cpu is outside this process's allowed CPU set")
            # This script is a separate process; children inherit its mask.
            set_affinity(0, {cpu})
        except OSError as error:
            parser.error(f"could not set CPU affinity: {error}")
    if get_affinity is not None:
        try:
            return sorted(get_affinity(0))
        except OSError:
            pass
    return None


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runs", type=bounded_int(1, 100), default=6,
                        help="measured executions per implementation (default 6)")
    parser.add_argument("--warmup", type=bounded_int(0, 20), default=1,
                        help="warmup executions per implementation (default 1)")
    parser.add_argument("--timeout", type=bounded_int(1, 3600),
                        help="optional maximum seconds per child process (timed wait may add overhead)")
    parser.add_argument("--cpu", type=bounded_int(0, 1_000_000),
                        help="pin this script and child processes to one allowed Linux CPU")
    parser.add_argument("--json", action="store_true",
                        help="emit exact fixture hashes, run order and raw timing samples as JSON")
    parser.add_argument("executables", nargs="+", metavar="EXECUTABLE",
                        help="RVM first, then C++ and optional Rust/Go or other native binaries")
    args = parser.parse_args(argv)
    if len(args.executables) < 2:
        parser.error("supply at least RVM and one reference executable")
    affinity = cpu_affinity(parser, args.cpu)
    commands = [[str(Path(p).resolve())] for p in args.executables]
    for i, command in enumerate(commands):
        if i == 0 or Path(command[0]).name.startswith("rvm"):
            command.append(str(SCRIPT))

    raw = b"".join(
        (f"2026-01-01T12:00:{n % 60:02d}Z SERVICE={'API-GATEWAY' if n % 3 else 'WORKER'} "
         f"ROUTE=/Orders/{n % 500} STATUS={500 if n % 37 == 0 else 200} ID={n:08d}\r\n").encode()
        for n in range(16384)
    )
    expected = raw.lower().replace(b"\r\n", b"\n").replace(b"service=api-gateway", b"service=edge")
    samples = [[] for _ in commands]
    warmup_orders = [trial_order(len(commands), trial) for trial in range(args.warmup)]
    measured_orders = [trial_order(len(commands), trial) for trial in range(args.runs)]
    env = dict(os.environ, LC_ALL="C")
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        fixture = root / "events.log"
        result = root / "normalized.log"
        fixture.write_bytes(raw)
        for measured, orders in ((False, warmup_orders), (True, measured_orders)):
            for trial, order in enumerate(orders, 1):
                for i in order:
                    result.unlink(missing_ok=True)
                    context = f"{commands[i][0]} ({'run' if measured else 'warmup'} {trial})"
                    start = perf_counter_ns()
                    try:
                        # File output is the contract, not stdout. Use the
                        # same redirection for human and machine reports.
                        subprocess.run(commands[i], cwd=root, env=env, check=True,
                                       stdout=subprocess.DEVNULL, timeout=args.timeout)
                    except subprocess.TimeoutExpired:
                        raise SystemExit(f"timeout after {args.timeout}s for {context}")
                    except subprocess.CalledProcessError as error:
                        raise SystemExit(f"child exited with code {error.returncode} for {context}")
                    except OSError as error:
                        raise SystemExit(f"could not run {context}: {error}")
                    elapsed = perf_counter_ns() - start
                    # Validation is outside the timer, including warmups.
                    if not result.is_file() or result.stat().st_size != len(expected) or result.read_bytes() != expected:
                        raise SystemExit(f"output mismatch for {context}")
                    if not fixture.is_file() or fixture.stat().st_size != len(raw) or fixture.read_bytes() != raw:
                        raise SystemExit(f"input fixture modified by {context}")
                    if measured:
                        samples[i].append(elapsed / 1e6)

    if args.json:
        print(json.dumps({
            "benchmark": "log-normalization",
            "timing_scope": "fresh-process wall time in milliseconds; startup, file I/O, compilation and shutdown",
            "runs": args.runs, "warmup": args.warmup, "timeout_seconds": args.timeout,
            "input_bytes": len(raw), "output_bytes": len(expected),
            "input_sha256": hashlib.sha256(raw).hexdigest(),
            "output_sha256": hashlib.sha256(expected).hexdigest(),
            "output_verified": True, "cpu_affinity": affinity,
            "warmup_orders": warmup_orders, "measured_orders": measured_orders,
            "implementations": [
                {"command": command, "samples_ms": times, "min_ms": min(times),
                 "median_ms": median(times), "max_ms": max(times)}
                for command, times in zip(commands, samples)
            ],
        }, indent=2))
    else:
        print(f"logs: {len(raw)} bytes in, {len(expected)} bytes out")
        names = [Path(command[0]).name for command in commands]
        for command, name, times in zip(commands, names, samples):
            label = command[0] if names.count(name) > 1 else name
            print(f"{label} median ms: {median(times):.3f}")


if __name__ == "__main__":
    main()
