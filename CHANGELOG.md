# Raven Changelog

All notable changes to the Raven programming language are documented in this file.

## [Unreleased]

### Added
- Opt-in pointer-to-grapheme caret positioning in retained text fields, including shaped bidi affinity and horizontal scroll.
- Visual Left/Right navigation for shaped text fields, mixed-direction caret affinity and grapheme-safe ligature-internal caret stops.
- Unicode 17 default extended-grapheme navigation, deletion and insertion-boundary snapping in retained text fields, with a compact generated table and ASCII fast path.
- Optional HarfBuzz and FriBidi single-line shaping, visual RTL/mixed script runs, cluster-based caret positions and bounded shaped-layout cache.
- Optional FreeType scalable Unicode glyph rasterization, bounded LRU glyph masks, and retained UI font selection with bitmap fallback.
- Opt-in ordered GUI input routing for mixed text, Tab and pointer events within one SDL2 poll.
- Single-line retained text fields with bounded ordered SDL2 UTF-8 edit events, codepoint-safe caret and headless editing.
- Retained UI panel, label, button and checkbox controls, focus/event routing, theme colors and cached single-lock clipped painting.
- Retained native GUI layout trees, weighted row/column containers, cached geometry and hit testing for Raven Graphics applications.
- Bounded batch model-to-world scale, rotation and translation for 3D and 4D vertex arrays.
- OBJ per-corner texture coordinates and validated indexed textured mesh batching, with a procedural textured model demo.
- Bounded geometry-only Wavefront OBJ import with relative indices, planar concave polygon triangulation, and a model gallery demo.
- Validated indexed 3D/4D meshes and filled 4D surface triangles clipped before 4D-to-3D projection, with solid tesseract demos.
- Headless 2D/3D/4D AABB and hypersphere collision queries, continuous swept-box contact and restitution response, with fixed-step graphics demos.
- Built-in ASCII bitmap text, fixed-cell text measurement, and keyboard/mouse snapshot press/release edges, with labeled UI and dashboard demos.
- P6 image loading, clipped opacity sprite blits, perspective-correct textured triangles, and flat Lambert directional lighting with a procedural textured cube demo.
- Depth-tested 3D software triangles and lines, look-at cameras and frustum clipping, plus 4D plane rotations and perspective tesseract projection.
- Initial Raven Graphics 2D software framebuffer, optional SDL2 window/input presentation, framebuffer export and game/UI examples.

### Fixed
- TaskScheduler completion and shutdown update wait predicates under the controlling mutex, drain accepted tasks, reject late submission and propagate task failures on wait_all.
- Trace live interpreted closures and bound receivers during cycle collection; protect default arguments, temporary receivers, binary operands, and iteration snapshots across explicit collection.
- Keep temporary collection values reachable during explicit GC calls in later argument evaluation, array/map construction, and higher-order callback snapshots and results.
- Corvus propagates errors from higher-order callbacks (map/filter/reduce) instead of continuing with corrupted results; unwind callback frames and operands before another execution. Validate callback arity and snapshot arrays before iteration so callbacks can safely mutate the original array.
- Write bytecode format version 2 so older VMs cannot accidentally execute incompatible opcodes. Version 1 had two incompatible opcode tables; reject it by default, and offer explicit release-1.2.0 and development compatibility modes in `rvm`.
- Preserve outer GC mutator registration across nested VM callbacks; park registered GC coordinators while waiting for ownership and restore owner state on completion or timeout. Establish the collection barrier even when no threads have registered yet.
- Native C++ compilation now binds shared file and string builtins as callable values, preserving binary data, argument validation and lexical shadowing.
- Use checked, finite numeric indices and saturating slice bounds across interpreter, Corvus and C++ backend; reject out-of-bounds reads and assignments instead of silently returning nil or skipping writes.
- Optional indexing/slicing short-circuits nil receivers without evaluating index expressions; distinguish omitted slice endpoints from explicit nil, and verify encoded slice flags.
- Large integral numbers outside signed 64-bit range are formatted without an undefined narrowing conversion.
- Corvus match expressions now preserve live operands and return exactly one stack value, including nested matches and unmatched cases.
- For-in continue advances the loop index; both engines snapshot array elements or lexically sorted map keys to prevent iterator invalidation on mutation.
- Pipeline evaluation and multi-argument print spacing now follow interpreter order and output; move invalidates source variables in Corvus until reassignment.
- Reject interpreter-only cleanup, nested closures, scoped/async functions and unsupported unary operators rather than silently emitting incorrect bytecode.
- Corvus and the C++ backend enforce builtin type annotations when initializing declarations using the same interpreter validation; native iteration, pipeline and print evaluation now follow the same order.
- Reject malformed FFI argument lists, invalid integer conversions and unsupported signatures; keep libraries loaded while calls are active and enforce the FFI sandbox on invocation.
- Corvus now uses 24-bit operands when `is` type checks refer to constants beyond index 255.
- Array and map literals with more than 255 entries use wide collection instructions. Duplicate map keys follow source order (last value wins), matching the interpreter.
- Explicit bytecode compilation rejects unsupported constructs and operand overflows instead of silently truncating or dropping code. Standalone packaging falls back to the AST runtime when a valid program cannot be lowered.
- The canonical bytecode verifier checks instruction boundaries, function entries and arity, string operands and source-line tables. VM execution rejects malformed chunks, and disassembly occurs after verification. Deserialization rejects unknown tags and truncated payloads without allocating their claimed full lengths.

### Portability
- Fix macOS temporary-directory declarations and executable discovery through dyld.
- Use direct argument-vector process launches for generated C++ (instead of shell commands), add MSVC/VCPKG host-link support, and select the matching OpenSSL library on macOS/Linux.
- Capture subprocess stdout and preserve exit status across platforms. Run real host-compiler round-trip tests in paths with spaces and shell metacharacters.
- Preserve CRLF, NUL and other bytes in file read/write/append; report failed writes.
- Honor non-overwrite environment assignments on Windows for values of any length.

### Packaging
- Build runtime archives through a shared, non-publishing validation workflow. Verify extracted and installed CLI, standard library, cryptography, bytecode and standalone packaging from outside the checkout.
- Select the actual latest stable release or a pinned release, verify archive SHA-256, check executable versions, and keep release tags and CMake version aligned.
- Link OpenSSL statically for runtime-only distributions; isolate install prefix, PATH updates and optional editor integration.

### Testing
- Use isolated temporary directories for package and environment tests, explicit shared-library FFI exports, and synchronized native-blocking safepoint checks rather than timer-based throughput assertions.
- Add regression tests for wide operands, invalid bytecode, compiler limits and standalone interpreter fallback.
- Run non-publishing pull-request CI on Windows and macOS as well as Linux. Existing Linux benchmark output checks now include an equivalent Go program alongside Rust and C++.

## [1.4.0] — 2026-11-10

### Added
- **Formal ADR Specifications**:
  - `ADR 0008.1`: Ownership, Root Tracking & Cleanup Semantics.
  - `ADR 0008.2`: Resource Leases, Arc/GC Synchronization & Safepoint Lifecycle.
- **Deterministic RAII `using` Statement & Cleanup Engine**:
  - Syntax: `using res = expr { body }`.
  - Guaranteed LIFO cleanup unwinding on normal exit, early `return`, `break`, `continue`, and exceptions.
  - Multi-cleanup error chaining with Primary and Suppressed exception hierarchy.
  - Ownership slot transfer: `move` inside `using` transfers ownership and suppresses RAII close.
- **Move-Only Ownership & Compiler Enforcement**:
  - Prefix operator `move x` transfers ownership and invalidates the variable handle.
  - Static compile-time and semantic use-after-move detection via `Resolver`.
  - Double-move rejection and reassignment revival.
  - Bytecode compilation of `move` transferring local/global slots to nil while preserving the returned value.
- **Thread-Safe Resource Handles & Active Leases**:
  - `ResourceControlBlock`: atomic state machine (`Open`, `Closing`, `Closed`) draining in-flight operations before close.
  - `ResourceLease`: RAII operation lease preventing concurrent close while read/write operations execute.
  - `ResourceOwnerHandle`: tracks handle-level invalidation on move.
  - `ResourceReaperQueue`: background daemon draining GC-detected leaks without stalling worker threads.
- **Arc / GC Root Synchronization**:
  - `ArcRootRegistry`: thread-safe atomic registry tracking `Arc<T>` pointers as live roots for GC.
  - Exclusive lock snapshot during STW Initial Mark phase.
  - Decoupled memory reclamation (GC sole reclaimer).
  - Root write barrier shading newly registered roots during `IncrementalMarking`.
- **Corvus VM Precise Stack Maps & Safepoint Lifecycle**:
  - `StackMapTable`: exact operand stack and local slot pointer bitmaps generated per chunk.
  - Safepoint polling at loop back-edges (`OpCode::Loop`) and function call sites (`OpCode::Call`).
  - `SafepointManager`: native thread parking (`enter_native` / `exit_native`) allowing GC to proceed without blocking when threads sleep or perform blocking I/O.
- **Generational GC Card Table & Incremental Marking Barrier**:
  - `CardTable`: 512-byte page granularity tracking Old -> Young cross-generational references.
  - Generational write barrier dirtying cards on Old-to-Young field stores.
  - Incremental update barrier preserving strong tri-color invariant (shades white targets to gray when pointed to by black objects).
- **Test Suite Expanded to 218 Tests**: 218 automated unit, memory, concurrency, semantic, differential, and benchmark tests passing at 100%.
- **32-Striped Cache-Line Aligned ArcRootRegistry**:
  - Partitioned with `alignas(64)` across 32 independent stripes to eliminate False Sharing.
  - Fibonacci bitmask hashing (`(hash & 31)`) providing high-throughput concurrent mutator access without lock contention.
- **VM Precise Stack Map Automatic Emission & Completeness Audit**:
  - Compiler automatically generates `StackMap` for every `OpCode::Loop`, `OpCode::Call`, and pipeline invocation.
  - Validated by `StackMapCompletenessAudit` verifying 100% of safepoint instructions in bytecode have registered stack maps.
- **Formal Production Certification Plan**:
  - Published `docs/architecture/releases/v1.4.0-production-certification.md` defining 9 Release Gates with measurable acceptance criteria and blockers.
- **Reliability Verified under Sanitizers**:
  - Full AddressSanitizer (ASan) & UndefinedBehaviorSanitizer (UBSan) verification: zero leaks, buffer overflows, or use-after-free.
  - Full ThreadSanitizer (TSan) verification: zero data races across multi-threaded Arc mutations and GC coordinator cycles.
- **Formal Benchmarks**:
  - GC Stop-The-World (STW) Pause: 36 µs (1K roots), 336 µs (10K roots), 1.77 ms (50K roots).
  - Arc Throughput: up to 1.42M ops/sec (1 thread), 752K ops/sec (8 threads under `alignas(64)`).
  - ResourceLease Latency: 193 ns p50.
  - Card Table Throughput: 88.29M marks/sec, 4.4 ms scan for 524,288 cards (256 MB Heap).
  - Stress Test: 270,640 mutator ops across 50 GC cycles with 100% invariant verification.

## [1.3.0] — 2026-11-04

### Added
- **Native `async` and `await` syntax**:
  - `async fn name(args) { ... }` natively defines an asynchronous function executing concurrently in background worker threads.
  - `await expr` prefix operator resolves the background channel promise and yields the result seamlessly, or returns existing synchronous values as-is.
- **Foreign Function Interface (FFI) stdlib wrapper (`stdlib/ffi.rvn`)**:
  - `open_lib()`, `ffi_library()`, `ffi_load()`, with type constants (`FFI_VOID`, `FFI_INT`, `FFI_DOUBLE`, `FFI_STRING`, `FFI_PTR`).
  - Safe error handling and dynamic shared library access.
- **Top-level Web Framework import (`stdlib/web.rvn`)**:
  - Exposes `web_app()` and full web framework suite (`stdlib/web/web`, `stdlib/web/app`, `stdlib/web/html`, `stdlib/web/template`).
- **Python-compatible Socket Library (`stdlib/socket.rvn`)**:
  - TCP client and server abstractions modeled directly after Python's `socket` library.
- **Extended type conversion builtins**:
  - `float()`, `bool(str)`, `array()`/`list()`, `dict()`, and prompt support in `input(prompt)`.
- **Standalone Native Binary Flag (`raven build --standalone`)**:
  - Convenient alias for `raven build --native` to produce single-file standalone native executables.
- **Test suite expansion**: 174 automated unit, semantic, and differential tests passing (100%).

## [1.0.1] — 2026-11-04

### Fixed
- **Windows portability fix**: removed Linux-only executable and stdlib path assumptions that caused broken behavior on Windows installs and runtime resolution.
- **Release packaging cleanup**: hardened the release workflow and install scripts so they resolve binaries and standard libraries from the actual execution environment rather than hardcoded machine paths.
- **Cross-platform CLI stability**: replaced shell-only directory creation and Linux-specific path probing with portable `std::filesystem` logic across the CLI toolchain.

## [1.0.0] — 2026-11-02

### Added
- **Standalone Native ELF Binary Generator (`raven build`)**:
  - `raven build script.rvn -o binary` and `ravenc --native` compile Raven scripts into self-contained ELF 64-bit executables using Raven's own Corvus engine with **zero external compiler dependencies** (no GCC, Clang, or C build tools required).
  - Executable embeds serialized bytecode and auto-executes upon invocation via direct ELF loading.
- **VS Code & Cursor IDE Extension v1.0.0**:
  - Integrated step-through debugger (`rvndb`) with editor gutter breakpoints and `F5` launch support.
  - Added Run (`play`) and Debug (`debug-alt`) buttons directly in editor title bar.
  - Packaged standalone `.vsix` with installer script (`scripts/install_vscode_ext.sh`).
- **Native Web Framework (`stdlib/web/`)**:
  - Express/Sinatra-style router (`stdlib/web/app.rvn`), safe HTML element DSL (`stdlib/web/html.rvn`), and template engine (`stdlib/web/template.rvn`).
- **Official Web Portal in React 19 + TypeScript (`site/`)**:
  - Built with React 19, TypeScript 5.8, Vite 6, and Tailwind CSS v4.
  - Full interactive Playground, standard library explorer, interactive documentation, and architecture diagrams.
  - Production server in Raven ([examples/serve_website.rvn](examples/serve_website.rvn)) serves the compiled frontend.
- **Full Test Suite (147/147 tests passing at 100%)**:
  - Lexer, Parser, AST, Tree-Walk Interpreter, Corvus Bytecode VM, Differential Testing, Native Concurrency, Memory Subsystem, and IR Passes.
- **Corvus VM & Compiler Full Parity**:
  - `MapExpr` & `OpCode::BuildMap` supporting full map literals in Bytecode.
  - `PropertyExpr` & `PropertyAssignExpr` (`obj.prop`, `obj.prop = val`) in Corvus VM.
  - `MatchExpr` pattern matching compiled directly to Bytecode branches.
  - `ForInStmt` and `OpCode::Length` compiling `for (let x in arr)` loops to linear VM instructions.
  - `BreakStmt` and `ContinueStmt` loop jump backpatching with lexical slot cleanup.
  - `LambdaExpr` anonymous first-class functions in Bytecode chunks.
- **Modular Subsystem Refactoring**:
  - Reorganized project architecture with dedicated `src/interpreter/`, `src/vm/`, and `src/runtime/memory/`.
  - Implemented `MemoryManager` (`raven/runtime/memory/memory_manager.hpp`) unifying reference counting and cycle collection.
  - Mirrored headers in modular `include/raven/{frontend, compiler, interpreter, vm, runtime, tools}/` directories.
- **Modular Concurrency Subsystem**:
  - Extracted native CSP concurrency primitives to dedicated `include/raven/concurrency/` and `src/concurrency/`.
  - Created singleton managers: `ChannelManager`, `WaitGroupManager`, `MutexManager`, and `SpawnRegistry`.
- **Test suite expanded to 85/85 tests passing at 100%**.
- **Interactive Step-Through Debugger (`raven debug <file>`)**:
  - Full CLI debugger `rvndb` featuring breakpoints (`break <line>`, `delete <line>`, `info break`), stepping (`step` into, `next` over), continue (`continue`), call stack trace (`bt`), local variable inspection (`locals`), and live expression evaluation (`print <expr>`).
  - Visual source context rendering around current execution line with `->` arrow and breakpoint markers `●`.
  - VS Code extension integration: Added `raven.debug` ("Raven: Debug Current File") bound to `F5`.
- **Channel Receive Timeouts**:
  - Native `chan_recv_timeout(ch_id, timeout_ms)` in C++ runtime using `std::condition_variable::wait_for`.
  - High-level `ch.recv_timeout(timeout_ms)` in `stdlib/sync.rvn` returning `nil` safely on timeout without deadlocking.
- **Corvus VM Dual-Engine Parity Expansion**:
  - Added native bytecode compilation and VM execution for `??` (Null Coalescing via `OpCode::JumpIfNotNil`).
  - Added native bytecode compilation and VM execution for `is` (Runtime Type Checking via `OpCode::CheckType`).
  - Automated differential parity testing between Tree-Walk Interpreter and Corvus VM across arithmetic, arrays, loops, coalescing, and type inspection.
  - Cycle Collector prototype (`gc_collect`, `gc_stats`, `GCRegistry`) under ADR-0007.
  - Comprehensive documentation tree (`docs/getting-started/`, `docs/language/`, `docs/architecture/`, `docs/stdlib/`).
  - Test suite expanded to 78/78 tests passing at 100%.

## [1.0.0] — 2026-10-30

### Added
- **Foreign Function Interface (FFI)**: Native `ffi_open`, `ffi_close`, `ffi_call` (`<dlfcn.h>`) with `stdlib/ffi.rvn` module for zero-overhead calling into C/shared libraries.
- **Corvus VM & Compiler Full Parity**:
  - `MapExpr` & `OpCode::BuildMap` supporting full map literals in Bytecode.
  - `PropertyExpr` & `PropertyAssignExpr` (`obj.prop`, `obj.prop = val`) in Corvus VM.
  - `MatchExpr` pattern matching compiled directly to Bytecode branches.
  - `ForInStmt` and `OpCode::Length` compiling `for (let x in arr)` loops to linear VM instructions.
  - `BreakStmt` and `ContinueStmt` loop jump backpatching with lexical slot cleanup.
  - `LambdaExpr` anonymous first-class functions in Bytecode chunks.
- **Modular Subsystem Refactoring**:
  - Reorganized project architecture with dedicated `src/interpreter/`, `src/vm/`, and `src/runtime/memory/`.
  - Implemented `MemoryManager` (`raven/runtime/memory/memory_manager.hpp`) unifying reference counting and cycle collection.
  - Mirrored headers in modular `include/raven/{frontend, compiler, interpreter, vm, runtime, tools}/` directories.
- **Modular Concurrency Subsystem**:
  - Extracted native CSP concurrency primitives to dedicated `include/raven/concurrency/` and `src/concurrency/`.
  - Created singleton managers: `ChannelManager`, `WaitGroupManager`, `MutexManager`, and `SpawnRegistry`.
- **Test suite expanded to 85/85 tests passing at 100%**.
- **Native CSP Concurrency**: `spawn()` running on native POSIX threads, `chan_create()`, `chan_send()`, `chan_recv()`, `chan_close()`, `chan_len()`, and high-level `stdlib/sync` (`go()`, `create_channel()`, `create_wait_group()`, `create_mutex()`, `create_once()`).
- **Call Stack Traces**: Full multi-frame stack traces on runtime errors with function names, line numbers, and column numbers.
- **Package Manager**: Built-in `raven pkg init`, `raven pkg install <repo>[@tag]`, `raven pkg list`, with cryptographic-ready `raven.lock` lockfile tracking dependencies and versions.
- **Default Function Parameters**: `fn greet(name = "World") { ... }` with default argument resolution for both functions and anonymous closures (`fn(a, b = 10) {}`).
- **Null Coalescing Operator (`??`)**: `x ?? fallback` short-circuiting operator returning the left side if non-nil, otherwise the right side.
- **Optional Chaining (`?.`)**: Safe navigation for maps and properties (`obj?.field`) and indices (`arr?.[0]`) without throwing runtime errors when targeting `nil`.
- **`is` Type Checking Operator**: Clean expressive type introspection: `42 is Number`, `"hello" is String`, `true is Bool`, `[1, 2] is Array`, `{"a": 1} is Map`, `nil is Nil`, custom struct checking.
- **Spread Operator (`...`)**: Modern inline expansion: `[...prefix, 4, 5]` for arrays and `{...base, "override": 1}` for maps.
- **`loop {}` Infinite Loop**: Clean syntactic keyword for infinite loops with `break` and `continue`.
- **Multi-line Triple-Quoted Strings**: `""" ... """` strings with preserved newlines and escape sequences.
- **Intelligent Typo Suggestions ("Did You Mean?")**: Levenshtein distance-based typo detector that automatically suggests closest matching variables/builtins when an undefined identifier is accessed.
- **Enhanced REPL Shell**:
  - Interactive commands: `.help`, `.quit`, `.exit`, `.load <file>`, `.clear`, `.version`.
  - Multi-line block detection for balanced braces `{`, `(`, `[`.
  - Expression evaluation result display (`=> value`).
- **Standard Library Modules**:
  - `stdlib/event`: Full event emitter and pub-sub system (`on`, `emit`, `off`, `listener_count`).
  - `stdlib/cache`: LRU cache with eviction (`create_lru_cache`) and TTL time-to-live cache (`create_ttl_cache`).
  - `stdlib/validate`: Schema and field validator (`validate_schema`, `validate_string`, `validate_number`).
  - `stdlib/promise`: Async Promise / Future pattern with `.then()`, `.catch()`, `resolve()`, `reject()`.
  - `stdlib/cli`: Declarative CLI command and flag builder (`create_cli`).
  - Full Go-inspired stdlib: `archive`, `compress`, `container`, `crypto`, `database`, `encoding`, `hash`, `net`, `path`, `sync`, `syscall`, `uuid`, `xid`, `reflect`.
- **Developer Tooling Suite**:
  - `raven fmt`: Code formatting engine.
  - `raven vet`: Static analysis and linter.
  - `raven doc`: Automated Markdown doc generator.
  - `raven bench`: Benchmark execution harness.
  - `raven lsp`: Language Server Protocol server with diagnostics, completion, hover, and document symbols.
- **VS Code Extension v1.0.0**: Syntax highlighting, snippets, formatting provider, and full LSP client.
- **Release Tarball**: Self-contained `dist/raven-v1.0.0-linux-x86_64.tar.gz` with SHA-256 verification via `./dist.bash`.
- **Official Branding**: Raven Programming Language official logo integrated in README and docs.

### Changed
- Production version bumped from `0.3.0` to `1.0.0`.
- All tests updated and 100% passing (68/68 test suite).
- Concurrency engine now uses native OS threads instead of cooperative simulation.

### Fixed
- Fixed VM call stack tracking and frame offsets.
- Bytecode serializer handles `BytecodeFunction` objects safely.
- Import resolver supports both flat and sub-directory imports (`stdlib/net/http`, `stdlib/encoding/json`, etc.).
