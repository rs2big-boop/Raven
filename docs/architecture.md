# Raven Architecture Specification v1.3.0

> **Document Version**: 1.3.0  
> **Status**: APPROVED & ACTIVE  
> **Audience**: Core Engine Developers, Toolchain Contributors, Systems Architects  
> **Repository**: [https://github.com/raven-lang/raven](file:///home/ran/Raven)

---

## Component Status Legend
Throughout this document, every architectural component is categorized according to its maturity:
- `[IMPLEMENTED]`: Fully implemented, verified by test suite (174/174 passing), and production ready.
- `[PARTIAL]`: Core functional implementation exists; advanced edge-case or performance optimizations ongoing.
- `[PLANNED]`: Architectural design specified; scheduled on the development roadmap.
- `[EXPERIMENTAL]`: Available for testing and evaluation; API subject to refinement before stabilization.

---

## Table of Contents
1. [System Architecture Overview](#1-system-architecture-overview)
2. [Design Principles & Language Philosophy](#2-design-principles--language-philosophy)
3. [Source Code Lifecycle](#3-source-code-lifecycle)
4. [Frontend Architecture](#4-frontend-architecture)
5. [AST & Intermediate Representation](#5-ast--intermediate-representation)
6. [Type System & Semantic Analysis](#6-type-system--semantic-analysis)
7. [Tree-Walk Interpreter](#7-tree-walk-interpreter)
8. [Compiler Architecture](#8-compiler-architecture)
9. [Optimization Pipeline](#9-optimization-pipeline)
10. [Corvus Virtual Machine](#10-corvus-virtual-machine)
11. [Memory Management & Object Model](#11-memory-management--object-model)
12. [Runtime & Object Model](#12-runtime--object-model)
13. [Concurrency & Threading Model](#13-concurrency--threading-model)
14. [Async / Await / Promise / Future](#14-async--await--promise--future)
15. [Error Handling & Diagnostics](#15-error-handling--diagnostics)
16. [Module & Package System](#16-module--package-system)
17. [Standard Library Architecture](#17-standard-library-architecture)
18. [Bytecode & Binary Format](#18-bytecode--binary-format)
19. [Foreign Function Interface (FFI)](#19-foreign-function-interface-ffi)
20. [Security & Sandboxing](#20-security--sandboxing)
21. [Developer Toolchain](#21-developer-toolchain)
22. [LSP & Editor Integration](#22-lsp--editor-integration)
23. [Testing & Quality Assurance](#23-testing--quality-assurance)
24. [Performance & Benchmarking](#24-performance--benchmarking)
25. [Build System & Distribution](#25-build-system--distribution)
26. [Cross-Platform Support](#26-cross-platform-support)
27. [Compatibility & Versioning](#27-compatibility--versioning)
28. [Debugging & Profiling](#28-debugging--profiling)
29. [Documentation Architecture](#29-documentation-architecture)
30. [Future Architecture / Roadmap](#30-future-architecture--roadmap)

---

## 1. System Architecture Overview `[IMPLEMENTED]`

Raven is engineered as a **Dual-Engine Language System** with a unified Frontend:

```
                            ┌────────────────────────┐
                            │   Raven Source (.rvn)   │
                            └───────────┬────────────┘
                                        │
                         ┌──────────────▼─────────────┐
                         │   Lexer & Tokenizer        │ [IMPLEMENTED]
                         └──────────────┬─────────────┘
                                        │ Token Stream
                         ┌──────────────▼─────────────┐
                         │  Recursive Descent Parser  │ [IMPLEMENTED]
                         └──────────────┬─────────────┘
                                        │ Abstract Syntax Tree (AST)
                 ┌──────────────────────┴──────────────────────┐
                 │                                             │
      ┌──────────▼──────────┐                       ┌──────────▼──────────┐
      │ Tree-Walk Engine    │ [IMPLEMENTED]         │ Bytecode Compiler   │ [IMPLEMENTED]
      │ (Expr/Stmt Visitor) │                       │ (Chunk Codegen)     │
      └──────────┬──────────┘                       └──────────┬──────────┘
                 │                                             │ .rvc binary
                 │ Immediate Eval                              │
      ┌──────────▼──────────┐                       ┌──────────▼──────────┐
      │ Interactive REPL,   │                       │ Corvus Bytecode VM  │ [IMPLEMENTED]
      │ Developer Tools     │                       │ (Stack Interpreter) │
      │ (fmt, vet, lsp)     │                       │ (rvm)               │
      └─────────────────────┘                       └─────────────────────┘
```

Both engines access the same **Standard Library**, runtime **Value system**, and native **CSP Concurrency** primitives.

---

## 2. Design Principles & Language Philosophy `[IMPLEMENTED]`

1. **Productivity Without Ceremony**: Dynamic typing, pattern matching, default parameters, optional chaining `?.`, and null coalescing `??` minimize boilerplate.
2. **First-Class Concurrency**: Native CSP threads and channels are built directly into the runtime rather than relegated to third-party packages.
3. **Batteries Included Toolchain**: The single `raven` executable provides formatting, linting, docs generation, package management, benchmarking, and Language Server Protocol.
4. **Determinism and Transparency**: Explicit error messages with Levenshtein-based suggestions, full multi-frame call stacks, and reproducible builds via lockfiles.

---

## 3. Source Code Lifecycle `[IMPLEMENTED]`

```
Source (.rvn) ──> Lexer ──> Parser ──> AST ──┬──> Interpreter ──> Result
                                              └──> Compiler ──> .rvc ──> RVM ──> Result
```

1. **Ingestion**: Source read into memory via UTF-8 buffer.
2. **Lexical Scanning**: Scanned into discrete tokens with line/column coordinates.
3. **Syntactic Parsing**: Formed into a type-safe AST via recursive descent.
4. **Execution Route**:
   - Route A (`raven run <file>`): AST evaluated immediately by `Interpreter`.
   - Route B (`ravenc <file> -o out.rvc`): AST compiled into serialized bytecode.
   - Route C (`rvm out.rvc`): Bytecode loaded, validated, and executed by Corvus VM.

---

## 4. Frontend Architecture `[IMPLEMENTED]`

### Lexer (`src/frontend/lexer.cpp`)
- **Token Model**: Tagged tokens (`TokenType`) with exact source location (`line`, `column`).
- **Literal Scanning**:
  - Numbers: Integer and IEEE-754 double precision floating point literals.
  - Single-line Strings: Double-quoted strings with escape processing (`\n`, `\t`, `\r`, `\"`, `\\`).
  - Multi-line Strings: Triple-quoted strings `""" ... """` preserving internal formatting and newlines.
  - Format Strings: Interpolated `f"Hello {name}"` strings desugared into string concatenation tokens.
- **Operators**: Multi-character operator resolution: `??` (`QuestionQuestion`), `?.` (`QuestionDot`), `...` (`DotDotDot`), `=>` (`Arrow`), `|>` (`PipeGreater`), compound assignments (`+=`, `-=`, `*=`, `/=`, `%=`).

### Parser (`src/frontend/parser.cpp`)
- **Technique**: Predictive Recursive Descent with Pratt-style precedence stratification.
- **Precedence Hierarchy (Lowest to Highest)**:
  1. Assignment (`=`, `+=`, `-=`, etc.)
  2. Pipeline (`|>`)
  3. Null Coalescing (`??`)
  4. Logical OR (`||`)
  5. Logical AND (`&&`)
  6. Equality (`==`, `!=`)
  7. Comparison (`<`, `<=`, `>`, `>=`, `is`)
  8. Term (`+`, `-`)
  9. Factor (`*`, `/`, `%`)
  10. Unary (`!`, `-`, `...`)
  11. Call / Index / Property (`()`, `[]`, `.`, `?.`)
  12. Primary (literals, variables, groupings, arrays, maps, lambdas, match)
- **Error Recovery**: Panic mode synchronization discarding tokens until statement boundaries (semicolon or statement-starting keywords).

---

## 5. AST & Intermediate Representation `[IMPLEMENTED / PLANNED]`

### Current AST Hierarchy (`include/raven/ast.hpp`) `[IMPLEMENTED]`
- **Expressions (`Expr`)**:
  - `BinaryExpr`: Arithmetic, logical, comparison, `??`, and `is`.
  - `UnaryExpr`: Negation, boolean not, and spread `...`.
  - `LiteralExpr`: Embedded tagged `Value`.
  - `VariableExpr`: Identifier binding lookup.
  - `AssignExpr`: Variable update.
  - `CallExpr`: Function invocation with argument vector.
  - `ArrayExpr`: List literals with inline spread.
  - `MapExpr`: Key-value dictionaries with inline spread.
  - `IndexExpr`: Array/map/string access with optional `?.` flag.
  - `PropertyExpr`: Member access with optional `?.` flag.
  - `LambdaExpr`: Anonymous closure definitions with default parameters.
  - `PipelineExpr`: Functional `value |> function` pipelining.
  - `MatchExpr`: Pattern matching with wildcard `_` fallback arms.
- **Statements (`Stmt`)**:
  - `ExpressionStmt`, `PrintStmt`, `VarDeclStmt`, `BlockStmt`, `IfStmt`, `WhileStmt` (and desugared `LoopStmt`), `ForInStmt`, `TryCatchStmt`, `ThrowStmt`, `ImportStmt`, `StructStmt`, `BreakStmt`, `ContinueStmt`, `FunctionStmt`, `ReturnStmt`.

### Planned Raven IR (RIR) `[PLANNED for v1.2.0]`
A linear three-address code (TAC) Intermediate Representation to enable shared optimization passes across both the Corvus VM and future LLVM/Native backends.

---

## 6. Type System & Semantic Analysis `[IMPLEMENTED / PARTIAL]`

### Dynamic Tagged Value System `[IMPLEMENTED]`
Raven is dynamically typed with first-class type introspection:
- Primitive types: `Number`, `String`, `Bool`, `Nil`.
- Composite types: `Array`, `Map`, `Struct Instance`.
- Executable types: `Function`, `NativeFunction`, `BytecodeFunction`.

### Introspection Operator (`is`) `[IMPLEMENTED]`
```raven
if (val is Number) { ... }
if (val is String) { ... }
if (val is Array)  { ... }
```

### Static Semantic Analyzer `[PARTIAL via linter.cpp]`
- Variable resolution checking.
- Unused variable detection.
- Variable shadowing detection.
- Unreachable code detection after `return` or `throw`.

---

## 7. Tree-Walk Interpreter `[IMPLEMENTED]`

### Execution Model (`src/runtime/interpreter.cpp`)
- Implements `ExprVisitor<Value>` and `StmtVisitor<void>`.
- **Environment Chain**: Lexical scoping managed through linked `Environment` instances.
- **Closures**: `UserFunction` captures a `shared_ptr<Environment>` creating a lexical closure.
- **Stack Trace Tracking**: `CallStackGuard` RAII structures record function entry and exit, producing detailed multi-frame stack traces on exceptions:
```
[line 12, col 5] Runtime Error: Division by zero.
    at calculate_ratio (line 12, col 5)
    at process_data (line 34, col 10)
    at main (line 50, col 1)
```

---

## 8. Compiler Architecture `[IMPLEMENTED]`

### Pipeline (`src/compiler/compiler.cpp`)
The `Compiler` translates AST statements into linear bytecode instructions:
1. Emits opcodes and operands into a `Chunk`.
2. Encodes constant values into the chunk's `constant_pool`.
3. Emits back-patched jump offsets for `if`, `while`, `break`, and `continue`.
4. Emits local variable stack slot bindings.

---

## 9. Optimization Pipeline `[IMPLEMENTED / PARTIAL]`

### AST Constant Folding (`src/compiler/optimizer.cpp`) `[IMPLEMENTED]`
Pre-computes deterministic literal expressions at compile time:
- Arithmetic: `2 + 3 * 4` ──> `14`
- String concatenation: `"hello " + "world"` ──> `"hello world"`
- Logic: `true && false` ──> `false`

### Bytecode Peephole Optimization `[PARTIAL]`
- Removes redundant stack push/pop sequences (`OP_Pop` immediately following push).
- Folds jumps targeting unconditional jumps.

---

## 10. Corvus Virtual Machine `[IMPLEMENTED]`

### VM Architecture (`src/runtime/vm.cpp`)
The Corvus VM is an efficient stack-based execution engine:

```
Corvus VM Engine
├── Value Stack: vector<Value> (Operand evaluation stack)
├── Call Frame Stack: vector<CallFrame> (Max depth: 1000)
│   └── CallFrame: { return_ip, slots_base_index }
├── Instruction Pointer (IP): const uint8_t*
└── Global Storage: unordered_map<string, Value>
```

### Supported Opcodes
- Literals: `Constant`, `Nil`, `True`, `False`
- Arithmetic: `Add`, `Subtract`, `Multiply`, `Divide`, `Modulo`, `Negate`
- Comparison: `Equal`, `Greater`, `Less`, `Not`
- Variables: `GetGlobal`, `SetGlobal`, `DefineGlobal`, `GetLocal`, `SetLocal`
- Control Flow: `Jump`, `JumpIfFalse`, `Loop`, `Break`
- Functions: `Call`, `Return`
- Data Structures: `BuildArray`, `BuildMap`, `GetIndex`, `SetIndex`
- Builtins: `Print`, `Halt`

---

## 11. Memory Management Architecture `[IMPLEMENTED / PLANNED]`

Raven uses a **Hybrid Memory Management Model** designed to balance predictable object lifetimes, developer ergonomics, and runtime flexibility. (See also [ADR 0007](file:///home/ran/Raven/docs/architecture/decisions/0007-hybrid-memory-management.md)).

### Core Strategy
- **Reference Counting:** Manages the lifetime of heap-allocated Raven objects through explicit reference tracking.
- **Tracing Cycle Collector:** Detects and reclaims unreachable reference cycles that ordinary reference counting cannot release.
- **RAII:** Manages native C++ resources, including file handles, sockets, locks, and other system-level resources.
- **Thread-Safe Ownership:** Defines explicit rules for sharing, transferring, and accessing managed objects across concurrent tasks.

### Managed Heap Architecture
All GC-managed Raven objects are allocated through a centralized runtime memory management interface. Each object maintains metadata describing its type, lifetime, and reference relationships:

```
Raven Runtime
│
├── Managed Heap
│   ├── Object Header
│   ├── Reference Count
│   ├── Object Type
│   └── Object Metadata
│
├── Memory Manager
│   ├── Allocate
│   ├── Retain
│   ├── Release
│   └── Collect Cycles
│
├── Root Registry
│   ├── Global Variables
│   ├── Interpreter Stack
│   ├── VM Stack
│   ├── Closures
│   └── Active Tasks
│
└── Cycle Collector
    ├── Root Tracing
    ├── Reachability Analysis
    └── Unreachable Cycle Cleanup
```

### Phased Evolution
1. **Phase 1 — Deterministic Reference Counting `[IMPLEMENTED]`**:
   - Scalars (`double`, `bool`, `nil`) stored inline by-value on execution stack.
   - Heap objects (`Array`, `Map`, `Callable`, `Environment`) tracked via reference counting.
   - C++ RAII deterministically closes native handles (files, channels, POSIX thread handles, mutexes) immediately upon scope exit.
2. **Phase 2 — Root Registry & Cycle Detection `[RESEARCH & PROTOTYPE]`**:
   - Register active roots from Global scope, Interpreter evaluation stack, VM operand stack, and active task closures.
   - Detect unreachable cycles through tri-color marking across candidate containers.
   - Isolate cycle collection passes so that ordinary reference counting handles 99% of deallocations without pause.
3. **Phase 3 — Thread-Safe Boundaries `[IN PROGRESS]`**:
   - Disentangle reference-count synchronization (atomic increments/decrements) from object mutation safety (channel immutability / mutex locks).
   - Establish explicit cross-thread ownership rules for values transferred across CSP channels.

### Root Tracking
The runtime identifies live objects through registered roots, including global environments, interpreter stacks, VM stacks, closures, and active task contexts.

### Concurrency Considerations
Memory management must remain safe when multiple OS threads access shared runtime objects. Reference-count synchronization, object mutation safety, collector coordination, and runtime shutdown are treated as separate concerns.

### Design Goal
Provide automatic memory management without requiring developers to manually manage ordinary object lifetimes, while preserving explicit control over native resources and cross-thread ownership.

---

## 12. Runtime & Object Model `[IMPLEMENTED]`

### Object Hierarchy
```
Value (std::variant)
├── Nil
├── Boolean (bool)
├── Number (double)
├── String (std::string)
├── Callable (std::shared_ptr<Callable>)
│   ├── BuiltinFunction (Native C++ lambda)
│   ├── UserFunction (Raven AST closure)
│   ├── BytecodeFunction (Corvus VM entry)
│   └── StructInstance (Dynamic struct constructor)
├── Array (std::shared_ptr<std::vector<Value>>)
└── Map (std::shared_ptr<std::unordered_map<std::string, Value>>)
```

---

## 13. Concurrency & Threading Model `[IMPLEMENTED]`

### CSP Model (See [ADR 0003](file:///home/ran/Raven/docs/architecture/decisions/0003-csp-concurrency.md))
- **OS Threads**: `spawn(fn)` executes tasks on native POSIX threads.
- **Channels**: Thread-safe synchronized message queues (`NativeChannel`) with condition variables for blocking `.send()` and `.recv()`.
- **Synchronization Primitives**:
  - `create_wait_group()`: Barrier synchronization.
  - `create_mutex()`: Mutex locking for shared resources.
  - `create_once()`: Guaranteed single execution.

---

## 14. Async / Await / Promise / Future `[IMPLEMENTED]`

- **Native `async`/`await` Syntax `[IMPLEMENTED]`**: First-class language keywords (`async fn`, `await expr`). Asynchronous functions automatically execute via concurrent CSP worker threads and return a channel ID. `await` blocks on the channel or resolves immediately for standard values.
- **Promise Abstraction (`stdlib/promise.rvn`) `[IMPLEMENTED]`**: Composable `.then()`, `.catch()`, `resolve()`, and `reject()` constructs.
- **Context Management (`stdlib/context.rvn`) `[IMPLEMENTED]`**: Deadline, timeout, and cancellation propagation.

---

## 15. Error Handling & Diagnostics `[IMPLEMENTED]`

### Typo Suggestions ("Did You Mean?")
When an undefined variable is referenced, `Environment::get()` calculates Levenshtein distances against all declared identifiers in lexical scope and suggests the closest match (distance <= 3):
```
Undefined variable 'prnt'. Did you mean 'print'?
```

### Diagnostic Output
- Precise source line and column numbers.
- Uncaught exceptions propagate with complete multi-frame call stacks.

---

## 16. Module & Package System `[IMPLEMENTED]`

### Package Tooling (`raven pkg` / `raven pip`)
Raven features an integrated package management hub designed with Python-pip/NPM-like ergonomics and Go-like simplicity:
- `raven init [name]`: Scaffolds new projects with `raven.json`.
- `raven pkg search [query]` (alias `raven pip search`): Searches the bundled example catalog (not a live registry; entries and statistics are not verified).
- `raven pkg add <name> [version]`: Records an explicit local Git repository path, HTTPS URL, or version matching an existing lock in `raven.json`; it does not query a registry. Manifest edits parse the entire JSON document, update an existing key rather than append duplicates, and preserve other JSON values (formatting and key order may change). Invalid manifests are not overwritten. `pkg init` refuses to replace an existing manifest. The graph ordering API is deterministic, iterative, and returns no partial order on cycles; it does not solve version constraints.
- `raven pkg install`: Installs explicit local-path/HTTPS dependencies and replays exact Git commit locks from `raven.lock`. Fails if a dependency has no known source; a multi-package install can retain earlier successful packages when a later one fails.
- `raven pkg install <name|git-url>[@tag]`: Clones an explicit local Git repository or HTTPS URL into `raven_modules/`, checks the requested tag, branch, or commit (default HEAD), and records the exact commit in `raven.lock`. Existing checkouts are never overwritten.
- `raven pkg uninstall <name>` (alias `raven pip uninstall`): Removes a clean, lock-managed checkout and updates the lockfile; the CLI also attempts to remove its manifest entry.
- `raven pkg update` (alias `raven pip update`): Fast-forwards clean HEAD-tracking packages only; explicit tag, branch or commit requests stay pinned. A dirty or ignored-file checkout and non-fast-forward history are refused. A multi-package update may preserve an earlier completed update if a later one fails.
- `raven pkg list`: Displays installed directories and their recorded lock version/commit, or marks an unmanaged directory.
- `raven pkg publish`: Validates the local JSON manifest; no central registry publication or signing is performed.

Package operations use an exclusive project lock directory (`.raven-package-lock`). Do not run simultaneous edits; after an interrupted process, remove this empty directory only after confirming no package operation is still running. Installed package imports resolve relative to the entry project (nearest manifest or modules directory) even if invoked from elsewhere. A conventional package entry is `raven_modules/name/name.rvn`, imported with `import "name";`; explicit submodules also work. Standalone builds bundle transitive modules. Ordinary bytecode compilation does not yet support module imports and reports an error instead of silently emitting an incomplete program.

---

## 17. Self-Update & Continuous Delivery `[IMPLEMENTED]`
- `raven upgrade` (alias `raven self-update`): Zero-friction auto-updater that queries the latest GitHub Releases, pulls the updated binary distribution for the current OS/architecture, and replaces the running installation seamlessly without manual rebuilds.

---

## 17. Standard Library Architecture `[IMPLEMENTED]`

Structured in two layers:
1. **Native Builtins Core**: 50+ high-performance C++ primitives (`sin`, `cos`, `regex_match`, `base64_encode`, `time`, `sleep`, `chan_*`, `slice`).
2. **Raven Standard Library Modules**:
   - `stdlib/sync`, `stdlib/event`, `stdlib/cache`, `stdlib/validate`, `stdlib/cli`, `stdlib/promise`
   - `stdlib/math`, `stdlib/strings`, `stdlib/slices`, `stdlib/maps`, `stdlib/encoding/*`, `stdlib/net/http`, `stdlib/crypto`, `stdlib/log`, `stdlib/testing`

---

## 18. Bytecode & Binary Format `[IMPLEMENTED]`

### File Structure (`.rvc`)
| Field | Type | Description |
|---|---|---|
| Magic Bytes | `uint32_t` | `0x52564E43` ("RVNC") |
| Version | `uint32_t` | Format version (1) |
| Constant Pool Size | `uint32_t` | Count of constants |
| Constant Entries | Dynamic | Tagged literal values |
| Bytecode Size | `uint32_t` | Byte length of code |
| Bytecode Instructions | `uint8_t[]` | Stream of opcodes and operands |
| Line Table Size | `uint32_t` | Count of debug line entries |
| Line Entries | `uint32_t[]` | Source line map |

---

## 19. Foreign Function Interface (FFI) `[IMPLEMENTED]`
- Direct C ABI dynamic library loading (`dlopen`/`dlsym`, or `LoadLibrary`/`GetProcAddress` on Windows) via `ffi_open`, `ffi_close`, and `ffi_call`. Prefer explicit library paths; a nil path refers to the process image (platform-dependent exports).
- High-level stdlib wrapper (`stdlib/ffi.rvn`) providing `open_lib()`, `ffi_library()`, `lib.call()`, and type constants (`FFI_VOID`, `FFI_INT`, `FFI_DOUBLE`, `FFI_STRING`, `FFI_PTR`).
- Limited C ABI signatures with up to two parameters: signed 64-bit integer (`int`), C double (`double`/`number`), C string (`string`), and explicit void returns. Not every argument/return combination is supported; raw pointers are not implemented. Integer values are represented by Raven numbers and may lose precision beyond 2^53. Only call trusted libraries with exact ABI signatures; the runtime cannot validate the actual native function signature.

---

## 20. Security & Sandboxing `[PLANNED]`
- Configurable resource limits: execution timeout, stack depth, and maximum memory allocation.
- Sandboxed filesystem and network access permissions for untrusted scripts.

---

## 21. Developer Toolchain `[IMPLEMENTED]`
- `raven build <file> [-o bin] [--standalone]`: Direct compilation to standalone native executables with embedded bytecode.
- `raven run <file>`: Direct AST script execution.
- `raven fmt [-w|--check] <file>`: Lexically safe source indentation; optional non-writing CI check.
- `raven vet <file>`: Static analysis and linting.
- `raven doc <file>`: Automated Markdown documentation generation.
- `raven bench <file>`: Microsecond execution benchmark runner.
- `raven lsp`: Language Server Protocol server.
- `raven pkg`, `raven pip`: Pip-style package manager.
- `raven upgrade`, `raven self-update`: One-command GitHub updater.

---

## 22. LSP & Editor Integration `[IMPLEMENTED]`
- **Protocol**: Standard JSON-RPC over stdin/stdout.
- **Features**: Diagnostic reporting, keyword and builtin autocompletion, hover documentation, and document symbol extraction.
- **VS Code Extension**: Full syntax grammar, snippets, formatting provider, and automated LSP client at `~/.vscode/extensions/raven-lang/`.

---

## 23. Testing & Quality Assurance `[IMPLEMENTED]`

### Test Suite
- **174 Automated Tests** covering all language features (100% pass rate).
- **Differential Testing**: Comparing results of Tree-Walk Interpreter against Corvus VM.
- Continuous verification script: `./all.bash`.

---

## 24. Performance & Benchmarking `[IMPLEMENTED]`
- Microsecond timing built into `raven bench`.
- Dual-engine benchmarking comparing AST evaluation vs. VM bytecode execution.

---

## 25. Build System & Distribution `[IMPLEMENTED]`
- **CMake Build**: Multi-target CMake build generating `raven`, `ravenc`, `rvm`, and test binaries.
- **Go-Style Root Scripts**: `make.bash`, `all.bash`, `run.bash`, `clean.bash`.
- **Distribution Script (`dist.bash`)**: Compiles, runs tests, packages self-contained `raven-v1.3.0-linux-x86_64.tar.gz` and calculates SHA-256 checksums.

---

## 26. Cross-Platform Support `[IMPLEMENTED / PARTIAL]`
- **Linux x86_64 / ARM64**: Full native support `[IMPLEMENTED]`.
- **macOS (Apple Silicon & Intel)**: POSIX-compliant build `[IMPLEMENTED]`.
- **Windows (MSVC / MinGW)**: Standard C++20 abstractions `[PARTIAL]`.

---

## 27. Compatibility & Versioning `[IMPLEMENTED]`
- **Semantic Versioning 2.0.0**: Strict SemVer guarantees for v1.x.
- **Stability Guarantee**: Syntax and standard library APIs documented in `docs/language-spec.md` remain backward-compatible across all v1.x releases.

---

## 28. Debugging & Profiling `[IMPLEMENTED]`
- Multi-frame stack traces on exceptions `[IMPLEMENTED]`.
- VM disassembly dump via `raven --disasm <file>` `[IMPLEMENTED]`.
- Interactive breakpoint debugger via `raven debug <file>` (`rvndb`) with stepping, stack inspection, breakpoints, and VS Code F5 integration `[IMPLEMENTED]`.

---

## 29. Documentation Architecture `[IMPLEMENTED]`
- `README.md`: Ecosystem overview and quickstart with official logo.
- `docs/language-spec.md`: Complete v1.3.0 syntax and standard library specification.
- `docs/architecture.md`: Comprehensive 30-section engineering specification.
- `docs/architecture/decisions/`: Architecture Decision Records (ADRs 0001–0006).
- `CHANGELOG.md`: Chronological release history.

---

## 30. Future Architecture / Roadmap `[ACTIVE]`

```
v1.0.0                  v1.2.0                  v1.3.0 (Current)        v2.0.0
Dual-Engine Core    ──> Full OOP (extends)  ──> Async/Await Syntax  ──> AOT LLVM Backend
Native CSP Primitives   super() & static        Native C FFI Wrapper    JIT Execution
77 Core Tests           Package Manager (pip)   Standalone Executables  Register Bytecode VM
LSP & VS Code Ext       Autoupdater (upgrade)   Web Framework           WebAssembly Target
                        169 Tests Passing       174/174 Tests Passing
```

### Next Major Milestones
1. **v1.4.0**: Configurable runtime sandbox boundaries (CPU limits, RAM budgets, permitted directory roots for security).
2. **v1.5.0**: Central package registry client & repository index.
3. **v2.0.0**: LLVM JIT/AOT code generation producing bare-metal native binaries directly from Raven IR (RIR).


`raven pkg verify` checks the current project without fetching packages or
changing managed checkout contents. It reports manifest dependency values
that disagree with or lack a lock entry, missing/dirty checked-out commits
(including ignored and untracked files), and ordinary installed directories
not managed by the lock. It returns nonzero when any check fails.
A package source may be unavailable: verification uses only the existing
local checkout. It uses the existing ephemeral project-operation guard
and a temporary capture directory. Verification is consistency with your
local lock, not a signature, authenticity guarantee, or security audit.


### Environment diagnostics

`raven doctor` and `raven doctor --json` report the running version and
bytecode format, OS/architecture, logical CPU count, executable and
standard-library resolution, native compiler/header/library candidates,
optional SDL2/font/shaping/audio APIs, and the compiled LLVM backend flag.
The command performs no network operations, opens no window or audio
device, and does not launch the configured compiler. Candidate and API
availability are not execution or physical-hardware tests; missing
optional components do not make the report fail.
