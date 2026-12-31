# Corvus runtime options

The normal build uses the portable value layout and bytecode engine. The
compiler emits the same bytecode for all configurations. Rebuild all C++
embedders and libraries with the same options, especially when changing
the layout of `Value`. CMake consumers linking `raven_core` inherit its
compile definitions.

## Default behavior

A numeric load can combine with another local load and a binary operator.
Corvus checks both types on every execution. Mixed operands, zero divisors
and unsupported operations use the existing handlers.

Stacks start with room for 256 values and 32 call frames, growing as needed.
Every 64th backedge, the VM checks for a counted summation loop with two
assignments. Eligible loops add a constant, an invariant variable, the
counter, its remainder or an indexed array element, then update the counter.
The VM checks slot identity and types before entering the fast path.
It preserves binary64 addition order and safepoint checks. A mixed or
out-of-range element resumes bytecode at the current iteration. For
nonnegative integral inputs in the uint32 range, a scalar remainder can
advance by the stride modulo the divisor without calling fmod each time.

The collector groups weak registrations by age. A nursery sweep every
1,024 new registrations of each container type discards expired entries and
promotes live entries. Mature metadata is pruned on a separate allocation
budget proportional to its size, even when no new objects survive.
These minor passes never break references or assume that old objects cannot
point to young ones. Explicit collection still handles cycles. A timeout while parking
mutators skips the collection instead of inspecting concurrently changing
containers. The counters `tracked_arrays` and `tracked_maps` include expired
registrations pending pruning.

## Optional configurations

Use separate build directories to compare options.

```sh
cmake -S . -B build/base -DCMAKE_BUILD_TYPE=Release
cmake -S . -B build/compact -DCMAKE_BUILD_TYPE=Release -DRAVEN_COMPACT_VALUES=ON
cmake -S . -B build/jit -DCMAKE_BUILD_TYPE=Release -DRAVEN_LLVM_JIT=ON
cmake -S . -B build/both -DCMAKE_BUILD_TYPE=Release -DRAVEN_COMPACT_VALUES=ON -DRAVEN_LLVM_JIT=ON
```

The compact layout shares immutable strings and move diagnostics. With
GCC 14 and libstdc++ on x86-64 a slot occupied 24 bytes versus 40 in the
default configuration. This excludes string payloads. Constructing many
distinct short strings can cost more because they now require heap storage.

The experimental JIT requires LLVM development headers, a shared LLVM
library and matching `llvm-config` (17–19). Testing used LLVM 17 on Linux
x86-64. Supply `-DRAVEN_LLVM_CONFIG=/path/to/llvm-config` if necessary.
Use the regular build on systems that disallow executable memory.

Loops handled by the default numeric path do not require LLVM.
After 4,096 consecutive visits to the same loop header, a VM invocation
attempts one compilation. Eligible loops compare a numeric local to another
local or a short numeric constant with an ordered comparison and use straight-line
numeric assignments with addition, subtraction or multiplication. The JIT forwards the last SSA value of a local through
the body and writes back only the last assignment. LLVM handles physical
register allocation. The trace is limited to 256 bytecode bytes. It uses native double operations
without fast-math, checks local types on entry, and polls for GC after each
iteration. The final condition runs again in the VM to preserve normal
branch and stack behavior. Unsupported shapes and failed type guards
stay in bytecode. Calls, nested branches and container operations are
outside the native subset. No native code is persisted. Compilation cost
can outweigh savings for short loops.

## Reproduce measurements

For each configuration set `dir` to the corresponding directory.

```sh
dir=build/base
cmake --build "$dir" --target corvus_loops gc_churn -j 4
"$dir/corvus_loops"
/usr/bin/time -v "$dir/gc_churn"
```

The loop benchmark checks each output and reports the median of seven
timed executions after one warmup. Each execution creates a fresh VM.
Timing includes JIT compilation and excludes parsing, bytecode generation
and VM construction. The churn benchmark creates 500,000 temporary arrays
and 500,000 temporary maps. Compare maximum resident set size on the same
host. For the differential tests install GoogleTest before configuring,
then build the `differential_tests` target and run
`ctest --test-dir "$dir" -R DifferentialTest --output-on-failure`.

## Compare numeric kernels

Build the same Release configuration on one machine. With Rust 1.66 or
later available, the optional third command builds a Rust reference.

```sh
cmake --build build/base --target corvus_loops native_loops
build/base/corvus_loops
rustc -O tests/benchmark/native_loops.rs -o build/base/rust_loops
build/base/native_loops
build/base/rust_loops
```

Compare the labels `numeric`, `local-pair` and `locals`. The inputs, binary64
arithmetic, iteration counts, expected totals and warmup policy match.
The native kernels time arithmetic and a result barrier. Corvus times
bytecode execution including function setup and formatting one result.
No start-up, parsing or ahead-of-time compilation cost is included.
Run the binaries several times in alternating order. Shared runners are
noisy and these cases do not establish a language-wide speed ranking.

## End-to-end log normalization

The benchmark creates 16,384 synthetic service events, starts a new CLI
process, lowercases the ASCII log, normalizes line endings and rewrites a
service label. Each implementation reads and writes real files. A Python
driver checks every output byte against an independent reference after
each execution. Timing includes process startup, file I/O, Raven source
compilation and shutdown. Fixture creation and validation are outside the
timer. It reports six timed runs per implementation after a warmup. The
filesystem cache is not flushed.

```sh
cmake --build build/base --target rvm
g++ -std=c++20 -O3 tests/benchmark/logs/normalize.cpp -o build/base/cpp-logs
rustc -O tests/benchmark/logs/normalize.rs -o build/base/rust-logs
python3 tests/benchmark/logs/compare.py build/base/rvm build/base/cpp-logs build/base/rust-logs
```

Use Linux for these measurements. Omit the Rust argument if unavailable.
The shared Raven builtins use SSE2 on supported targets for case conversion
of long strings only when the current locale maps all 256 bytes as expected.
Other inputs use the scalar implementation. Replacement scans the original
input from left to right without revisiting inserted text.
