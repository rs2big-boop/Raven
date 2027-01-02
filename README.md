# Raven Programming Language v1.4.0

<p align="center">
  <img src="logo.png" alt="Raven Programming Language" width="450" />
</p>

> **Raven** combines the expressiveness of **Python**, the functional pipelines of **Rust/Elixir**, and the dual-engine architecture of **Java/JVM**:
> featuring both an **AST Tree-Walk Interpreter** and the **RVM (Raven Virtual Machine)** with the **Corvus** execution engine.
>
> [![CI](https://github.com/rs2big-boop/Raven/actions/workflows/ci.yml/badge.svg)](https://github.com/rs2big-boop/Raven/actions/workflows/ci.yml)
> [![Version](https://img.shields.io/badge/version-1.4.0-blue)](#)
> [![Release](https://img.shields.io/badge/GitHub-Releases-blue?logo=github)](https://github.com/rs2big-boop/Raven/releases)
> [![Platform](https://img.shields.io/badge/platform-Linux%20%7C%20Windows%20%7C%20macOS-lightgrey)](#)
> [![Build](https://img.shields.io/badge/standalone%20build-self--contained%20binary-orange)](#)
> [![IDE](https://img.shields.io/badge/IDE-VS%20Code%20%26%20Cursor-purple)](#)
> [![License](https://img.shields.io/badge/license-MIT-green)](#)

---

## 📖 The Raven Vision
Read our project manifesto: [**RAVEN_VISION.md — Building in the Open**](RAVEN_VISION.md)  
Discover why Raven exists, the problems it solves, its unique design, and the 5-Year Roadmap (2026–2031).

---

## What Makes Raven Unique (v1.4.0 Features)

Raven was designed to provide a modern, ergonomic, and rock-solid scripting and systems language experience:

- **Native AOT Machine Code Backend (`ravenc --c-backend`)**: Compile a supported Raven program through the host C++ compiler. Supports `--emit-c` to inspect generated C++ source.
- **Standalone Executable Packaging (`raven build` / `ravenc --native`)**: Package bytecode (or source for features requiring the interpreter) with the Raven runtime, without invoking a host C++ compiler. Use `raven build --bytecode` to produce a separate `.rvc` file for RVM.
- **Native CSP Concurrency**: Real multi-threaded `spawn()` and native thread-safe channels (`chan_create()`, `chan_send()`, `chan_recv()`).
- **Default Function Parameters**: `fn greet(name = "World") { ... }` supported in functions and closures.
- **Null Coalescing Operator (`??`)**: Short-circuiting fallback operator (`let host = env("HOST") ?? "localhost"`).
- **Optional Chaining (`?.`)**: Safe navigation through nil properties and indices (`user?.address?.city`, `records?.[0]`).
- **`is` Type Operator**: Clean and readable runtime type verification (`42 is Number`, `"text" is String`, `items is Array`).
- **Spread Operator (`...`)**: Concise array and map merging (`[...items, 99]`, `{...config, "port": 8080}`).
- **`loop {}` Infinite Loop**: Ergonomic infinite loop construct with `break` and `continue`.
- **Multi-Line Strings**: Clean `""" ... """` triple-quoted syntax for templates and multiline text.
- **"Did You Mean?" Suggestions**: Automatic Levenshtein distance typo detection for undefined variables and functions.
- **Full Call Stack Traces**: Deterministic multi-frame call stacks with function names, line numbers, and columns on runtime errors.
- **Interactive Debugger (`rvndb`) & VS Code/Cursor Integration**: Full gutter breakpoints, F5 debugging, and toolbar Run/Debug buttons.
- **Interactive REPL**: Rich shell with `.help`, `.load`, `.clear`, `.version`, multi-line input, and `=>` expression previews.
- **Built-in Package Manager**: `raven pkg init`, `raven pkg install <repo>[@tag]`, `raven pkg list`, and `raven.lock`.

---

## The Raven Toolchain & Developer Tools

Raven provides a complete Go-like developer ecosystem and dual-engine runtime:

| Tool / Command | Analogous to | Description |
|---|---|---|
| **`raven build <file> [-o bin]`** | `go build` / `cargo build` | **Standalone executable**: Bundle the Raven runtime with the compiled program, without a host C++ compiler. |
| **`raven run <file>`** | `go run` / `python` | Execute Raven script with automatic module resolution and instant startup. |
| **`raven init [name]`** | `go mod init` / `cargo init` | Initialize a new structured Raven project with `raven.json` manifest and `src/main.rvn`. |
| **`raven fmt [-w\|--check] <file>`** | `gofmt` | Lexically safe indentation formatter; supports non-writing CI checks. |
| **`raven vet <file>`** | `go vet` | Static analyzer / linter detecting unused variables, shadowing, and unreachable code. |
| **`raven doc <file>`** | `godoc` | Automatic API documentation generator producing GitHub-flavored Markdown. |
| **`raven bench <file>`** | `go test -bench` | Microsecond-accurate benchmark runner for scripts and modules. |
| **`raven debug <file>`** | `dlv` / `gdb` / `pdb` | Interactive step-through debugger (`rvndb`) with breakpoints, stack inspection, variable inspection, and step over/into. |
| **`raven lsp`** | `gopls` | Official Language Server Protocol (LSP) server providing diagnostics, completions, formatting, and hover. |
| **`ravenc`** | `gcc` / `javac` | Dedicated compiler: Compiles `.rvn` into standalone executables (`--native`), native machine code via the host C++ compiler (`--c-backend`), emitted C++ (`--emit-c`), or optimized `.rvc` bytecode. |
| **`rvm`** | `java` (JVM) | High-speed Corvus Virtual Machine executing pre-compiled `.rvc` bytecode. |

---

## 🏛️ System Architecture

Raven is designed with a clean, decoupled pipeline that bridges high-level AST interpretation with low-level bytecode and standalone native execution:

```mermaid
flowchart TD
    subgraph Frontend ["1. Frontend Pipeline"]
        src["Source Code (.rvn)"] --> lex["Lexer (Scanner)"]
        lex --> tok["Token Stream"]
        tok --> parse["Parser"]
        parse --> ast["Abstract Syntax Tree (AST)"]
        ast --> sem["Semantic Analysis & Scopes"]
    end

    subgraph DualEngine ["2. Dual-Engine Execution Pipeline"]
        sem -->|"Instant Execution"| interp["Tree-Walk Interpreter\n(Zero Compilation, Call Stacks & REPL)"]
        sem -->|"Optimized Compilation"| comp["Bytecode Compiler\n(IR Builder & Optimization Passes)"]
        
        comp --> opt["Optimizer & Serializer\n(Constant Folding & Dead Code Elimination)"]
        opt --> rvc["Bytecode Chunk (.rvc)"]
        opt --> elf["Self-Contained Standalone Binary\n(Bytecode + Embedded Corvus VM)"]
        
        rvc --> vm["Corvus Virtual Machine (RVM)\n(CallFrames, OpCodes, Value Stack)"]
        elf -->|"Direct OS Execution"| vm
    end

    subgraph RuntimeSubsystem ["3. Shared Runtime Services"]
        vm & interp --- mem["Memory Subsystem\n(Reference Counting + Cycle Collector)"]
        vm & interp --- csp["Concurrency Engine\n(POSIX Threads, Channels, WaitGroups)"]
        vm & interp --- std["Standard Library\n(134+ files across 40+ packages)"]
    end
```

---

## Go-Style Build Scripts

Standard Go-style root scripts are provided for fast development:
- `./make.bash` — Fast compile and link
- `./all.bash` — Full rebuild, test execution (all tests), and stdlib tour run
- `./run.bash <file>` — Quick-run any Raven script
- `./clean.bash` — Clean build artifacts
- `./dist.bash` — Package full standalone distribution tarball with SHA-256 checksum

---

## File Formats

- **`.rvn`** — Human-readable Raven source code.
- **`.rvc`** — Raven Compiled Bytecode binary (Magic bytes `\x7fRVC`, Constant Pool, OpCode instructions). Current format is v2; [legacy v1 loading](docs/language-spec.md#file-format) requires explicit compiler provenance.

---

## Graphics and games

Raven has an early [2D/3D/4D graphics foundation](docs/graphics.md) and [retained UI layout engine](docs/ui.md) with headless drawing, SDL2 window presentation, input, depth-tested 3D triangles and projected 4D geometry, and runnable examples.

Try two complete small applications (SDL2 for visible windows):

```sh
raven run examples/graphics/raven_garden.rvn
raven run examples/graphics/raven_focus.rvn
raven build examples/graphics/raven_focus.rvn -o focus
```

**Raven Garden** shows a fixed-step game loop, sprites, tile maps, camera
and collisions. **Raven Focus** shows a retained desktop task board,
text entry, checkboxes, progress, and explicit local save/load. Both
also have deterministic headless modes for automated tests. See the
[graphics guide](docs/graphics.md) for optional dependencies, controls
and current software-rendering limitations.


## Quickstart

### 1. Compile to a Standalone Executable (No Host Compiler)
Package your Raven script with the Raven runtime into a single executable, without invoking GCC or Clang. The executable targets the host platform and still needs any shared libraries linked by the Raven runtime:
```bash
./build/raven build examples/fibonacci.rvn -o fib_app
./fib_app
```
*Output:*
```text
⚡ Successfully compiled standalone executable with Raven engine: 'fib_app'
   Binary size: 505575 bytes
   Direct execution: ./fib_app
fib(0) = 0
fib(1) = 1
fib(2) = 1
...
fib(10) = 55
```

### 2. Compile to Bytecode with `ravenc`
```bash
./build/ravenc examples/hello.rvn -o hello.rvc -O
```
*Output:*
```text
Successfully compiled 'examples/hello.rvn' -> 'hello.rvc' (31 bytes bytecode, 9 constants)
```

### 3. Execute Bytecode with `rvm` (Corvus Engine)
```bash
./build/rvm -b hello.rvc
```
*Output:*
```text
Hello, Ran
Adult

[RVM Benchmark: execution finished in 21 us (0.021 ms)]
```

### 4. Disassemble Bytecode
```bash
./build/ravenc -d examples/hello.rvn
```
*Output:*
```text
== examples/hello.rvn (Bytecode Disassembly) ==
0000    1 OP_CONSTANT        0 ('Ran')
0002    | OP_DEFINE_GLOBAL   1 ('name')
0004    | OP_CONSTANT        2 ('20')
0006    2 OP_DEFINE_GLOBAL   3 ('age')
0008    4 OP_CONSTANT        4 ('Hello, ')
0010    | OP_GET_GLOBAL      5 ('name')
0012    | OP_ADD
0013    | OP_PRINT
0014    6 OP_GET_GLOBAL      6 ('age')
0016    4 OP_CONSTANT        7 ('18')
0018    6 OP_GREATER_EQUAL
0019    | OP_JUMP_IF_FALSE   -> 29
0022    | OP_POP
0023    | OP_CONSTANT        8 ('Adult')
0025    | OP_PRINT
0026    | OP_JUMP            -> 30
0029    | OP_POP
0030    | OP_RETURN
===============================================
```

### 4. Interactive REPL
```bash
./build/raven
```

---

## Language Highlights

### Rust-Style Pattern Matching (`match`)
```raven
let status_code = 404;
let message = match (status_code) {
    200 => "OK",
    404 => "Not Found",
    500 => "Internal Server Error",
    _   => "Unknown Status"
};
print(message); // Prints: Not Found
```

### Structs and Object Construction (`struct`)
```raven
struct User { name, role, karma };

let user = User("Ran", "Lead Architect", 9000);
print(user.name);    // Ran
print(user.__type__); // User
user.karma = 9001;
```

### Python-Style String Interpolation (`f"..."`)
```raven
let name = "Raven";
let version = 2.0;
print(f"Welcome to {name} v{version}! 2 + 2 = {2 + 2}");
// Prints: Welcome to Raven v2! 2 + 2 = 4
```

### Modular Standard Library (`import`)
```raven
import "stdlib/math";
import "stdlib/collections";
import "stdlib/iter";
import "stdlib/string";

// 1. Data Structures: Stack, Queue, Set
let stack = create_stack();
stack.push("hello");
stack.push("world");
print(stack.pop()); // world

// 2. Sequence Processing
let paired = zip(["A", "B"], [1, 2]); // [["A", 1], ["B", 2]]
let chunks = chunk([1, 2, 3, 4], 2);  // [[1, 2], [3, 4]]

// 3. Math & Statistics
print("pow(2, 8) = " + pow(2, 8));           // 256
print("hypot(3, 4) = " + hypot(3, 4));       // 5
print("mean([10, 20, 30]) = " + mean([10, 20, 30])); // 20

// 4. Native JSON & File I/O
let json_str = to_json({ language: "Raven", score: 100 });
let obj = parse_json(json_str);
print(obj.language); // Raven
```

### Functional Pipelines (`|>`) and First-Class Functions
```raven
let numbers = range(1, 10);
let square = fn(x) { return x * x; };
let is_even = fn(x) { return x % 2 == 0; };

let result = numbers 
    |> fn(arr) { return filter(arr, is_even); }
    |> fn(arr) { return map(arr, square); };
```

---

## Standard Library & Native Builtins

Raven ships with an extensive, batteries-included standard library:

### Modules
- **`stdlib/math`** — `PI`, `E`, `abs`, `min`, `max`, `pow`, `factorial`, `clamp`, `deg_to_rad`, `rad_to_deg`, `hypot`, `sum`, `mean`, `variance`, `std_dev`
- **`stdlib/collections`** — `create_stack()`, `create_queue()`, `create_set()`
- **`stdlib/iter`** — `zip`, `take`, `drop`, `chunk`, `flatten`, `any`, `all`, `find`, `reversed`
- **`stdlib/sort`** — `bubble_sort(arr)`, `insertion_sort(arr)`, `min_of_arr(arr)`, `max_of_arr(arr)`
- **`stdlib/fmt`** — Go-style formatted I/O (`println`, `eprintln`, `sprint`, `sprintf`, `printf`, `errorf`)
- **`stdlib/strings`** — Complete string utilities (`str_repeat`, `str_contains`, `str_has_prefix`, `str_has_suffix`, `str_count`, `str_index`, `str_title`, `str_words`, `str_lines`, `str_reverse`)
- **`stdlib/bytes`** — Byte slices, byte-to-string conversion, and dynamic `create_buffer()` (Buffer Writer)
- **`stdlib/slices`** — Modern array manipulation (`slices_unique`, `slices_contains`, `slices_reverse`, `slices_sum`, `slices_min`, `slices_max`, `slices_take`, `slices_drop`, `slices_chunk`, `slices_flatten`, `slices_zip`)
- **`stdlib/maps`** — Map utilities (`map_keys_list`, `map_values_list`, `map_has`, `map_del`, `map_copy`, `map_invert`, `map_equal`)
- **`stdlib/strconv`** — String to number & boolean conversions (`atoi`, `itoa`, `parse_int`, `parse_float`, `parse_bool`, `format_bool`)
- **`stdlib/encoding/json`** — Go-style `marshal()` and `unmarshal()`
- **`stdlib/encoding/base64`** — `encode_to_string()` and `decode_string()`
- **`stdlib/encoding/csv`** — `csv_read_all()` and `csv_write_all()`
- **`stdlib/encoding/hex`** — `encode_to_hex()`
- **`stdlib/crypto`** & **`stdlib/hash/fnv`** — `fnv_hash()`, `sha256_sum()`, `sha512_sum()`, `sha1_hex()`, `md5_sum()`, `hmac_sha256()`, `hmac_sha512()`, `timing_safe_equal()`, `random_hex()`, `random_bytes()`, `pbkdf2()`, `hkdf()`, `aes_gcm_encrypt()`, `aes_gcm_decrypt()`, `aes_ctr_encrypt()`, `aes_ctr_decrypt()`
  - **`stdlib/crypto/sha512`** — SHA-512 & HMAC-SHA512
  - **`stdlib/crypto/random`** — CSPRNG: `random_hex()`, `random_bytes()`
  - **`stdlib/crypto/pbkdf2`** — PBKDF2-HMAC-SHA256 key derivation
  - **`stdlib/crypto/hkdf`** — HKDF-SHA256 Extract-and-Expand key derivation
  - **`stdlib/crypto/aes`** — AES-256-GCM authenticated encryption & AES-256-CTR
- **`stdlib/net/http`**, **`stdlib/net/websocket`** & **`stdlib/net/url`** — `http_get_url()`, `http_post()`, `http_post_json()`, `create_websocket_server()`, `wrap_ws_socket()`, `url_encode()`, `parse_query()`
- **`stdlib/time`** — `now_ms()`, `now_unix()`, `sleep_duration_ms()`, `since_ms()`, `format_duration()`
- **`stdlib/path`** & **`stdlib/path/filepath`** — `path_join()`, `path_base()`, `path_dir()`, `path_ext()`, `path_is_abs()`
- **`stdlib/io`** & **`stdlib/bufio`** — `read_all()`, `write_all()`, `append_all()`, `read_all_lines()`, `create_scanner()`, `create_word_scanner()`
- **`stdlib/os`** & **`stdlib/dotenv`** — `get_env()`, `set_env()`, `unset_env()`, `has_env()`, `load_env()`, `environ()`, `dotenv_load()`, `dotenv_read()`, `dotenv_parse()`, `dotenv_write()`, `dotenv_get_int()`, `dotenv_get_bool()`, `path_exists()`, `run_command()`, `current_dir()`, `make_dir()`, `remove()`, `read_dir()`, `is_directory()`
- **`stdlib/log`** — Leveled structured logger (`log_debug`, `log_info`, `log_warn`, `log_error`, `log_fatal`)
- **`stdlib/context`** — Cancellation context (`create_context()`, `cancel()`, `is_done()`, `set_deadline_ms()`)
- **`stdlib/sync`** — Concurrency primitives (`create_mutex()`, `create_once()`, `create_wait_group()`)
- **`stdlib/container/heap`**, **`container/list`**, **`container/ring`** — Min-heap priority queues, linked lists, circular rings
- **`stdlib/archive/zip`** & **`stdlib/archive/tar`** — `zip_extract()`, `zip_create()`, `tar_extract()`, `tar_create()`
- **`stdlib/compress/gzip`** — `gzip_compress_string()`, `gzip_decompress_string()`
- **`stdlib/regexp`** — Regular expression matching & replacement (`compile()`, `match_string()`, `replace_all_string()`)
- **`stdlib/reflect`** — Type reflection (`type_of()`, `is_nil()`, `is_string()`, `is_number()`, `fields()`)
- **`stdlib/flag`** — Command-line argument parsing (`flag_parse()`, `flag_string()`, `flag_bool()`, `flag_int()`)
- **`stdlib/html`** — `html_escape()`, `html_unescape()`, `html_tag()`
- **`stdlib/unicode`** — `unicode_is_digit()`, `unicode_is_alpha()`, `unicode_is_upper()`, `unicode_code_point()`
- **`stdlib/cmp`** — `compare()`, `less()`, `or_default()`
- **`stdlib/testing`** — Unit testing framework (`describe()`, `test()`, `expect_eq()`, `expect_true()`)

### Built-in Functions Reference
| Function | Description |
|----------|-------------|
| `print(v)` / `print_err(v)` | Print to stdout / stderr |
| `input()` | Read line from stdin |
| `len(v)` | Length of string, array, or map |
| `type(v)` | Type name as string |
| `str(v)` / `num(v)` / `int(v)` / `bool(v)` | Type conversions |
| `format(tmpl, ...)` | Positional string formatting |
| `abs(x)` / `min(a,b)` / `max(a,b)` / `clamp(x,lo,hi)` | Arithmetic & clamping |
| `gcd(a,b)` / `lcm(a,b)` | Greatest common divisor & least common multiple |
| `sqrt(x)` / `pow(b,e)` / `sin(x)` / `cos(x)` / `tan(x)` | Trigonometry & powers |
| `floor(x)` / `ceil(x)` / `round(x)` | Rounding |
| `log(x)` / `exp(x)` | Logarithm & exponentials |
| `rand()` / `rand_int(min, max)` | PRNG random generators |
| `range(start, end)` | Numeric sequences |
| `push(arr, v)` / `pop(arr)` | Dynamic array mutations |
| `keys(map)` / `values(map)` | Map inspections |
| `map_merge(m1, m2)` / `map_has_key(m, k)` / `map_delete(m, k)` | Map primitives |
| `sort_arr(arr)` | In-place native array sort |
| `sum(arr)` / `arr_min(arr)` / `arr_max(arr)` | Native array aggregations |
| `unique(arr)` / `flatten(arr)` / `arr_reverse(arr)` / `count_if(arr, fn)` | High-speed array operations |
| `map(arr, fn)` / `filter(arr, fn)` / `reduce(arr, fn, init)` | Functional primitives |
| `split(s, sep)` / `join(arr, sep)` | String manipulation |
| `str_repeat(s, n)` / `pad_left(s, w, ch)` / `pad_right(s, w, ch)` | String formatting |
| `str_reverse(s)` / `str_count(s, sub)` / `has_prefix(s, p)` / `has_suffix(s, suffix)` | String queries |
| `is_digit(s)` / `is_alpha(s)` / `is_space(s)` / `is_upper(s)` / `is_lower(s)` | Char predicates |
| `slice(seq, start, end)` | Slicing strings and arrays |
| `regex_match(str, pat)` / `regex_replace(str, pat, rep)` | Regex engine |
| `hash(str)` / `base64_encode(s)` / `base64_decode(s)` | Hashing & Base64 |
| `native_sha512(data)` / `native_hmac_sha512(key, data)` | SHA-512 & HMAC-SHA512 |
| `crypto_timing_safe_equal(a, b)` | Constant-time string comparison |
| `crypto_random_hex(n)` / `crypto_random_bytes(n)` | CSPRNG random generation |
| `crypto_pbkdf2(pwd, salt, iters, len)` | PBKDF2-HMAC-SHA256 key derivation |
| `crypto_hkdf(ikm, salt, info, len)` | HKDF-SHA256 key derivation |
| `crypto_aes_encrypt(key, iv, text)` / `crypto_aes_decrypt(key, iv, ct)` | AES-256-CTR encryption |
| `crypto_aes_gcm_encrypt(key, text[, aad])` / `crypto_aes_gcm_decrypt(key, iv, ct, tag[, aad])` | AES-256-GCM authenticated encryption |
| `http_get(url)` | Native HTTP client |
| `contains(container, elem)` | Universal membership check |
| `to_upper(s)` / `to_lower(s)` / `trim(s)` / `replace(s, from, to)` | String transforms |
| `char_code(s)` / `char(n)` | ASCII code & character conversions |
| `to_json(v)` / `parse_json(s)` | High-speed JSON serialization & parsing |
| `read_file(path)` / `write_file(path, data)` / `append_file(path, data)` | Direct filesystem I/O |
| `read_lines(path)` / `file_exists(path)` / `is_dir(path)` / `list_dir(path)` | Filesystem inspection |
| `mkdir(path)` / `remove_file(path)` / `get_cwd()` | Directory & process utilities |
| `time()` / `sleep(ms)` | Epoch clock & thread sleep |
| `env(var[, def])` / `set_env(k, v)` / `unset_env(k)` / `has_env(k)` | Environment variables manipulation |
| `all_env()` / `load_env([path])` / `parse_env(str)` / `format_env(map)` | Dotenv (.env) loading, parsing & formatting |
| `exec(cmd)` | Shell execution |
| `assert(cond, msg)` / `panic(msg)` | Runtime assertions & panics |

---

## Quick Installation

Install the Raven toolchain with a single command on your operating system:

### 🪟 Windows (PowerShell)
Open PowerShell and run:
```powershell
irm https://raw.githubusercontent.com/rs2big-boop/Raven/main/install.ps1 | iex
```
*Or download `the Windows x86_64 release ZIP` directly from [GitHub Releases](https://github.com/rs2big-boop/Raven/releases) and double-click `install.bat`.*

### 🐧 Linux & 🍏 macOS
Open terminal and run:
```bash
curl -fsSL https://raw.githubusercontent.com/rs2big-boop/Raven/main/install.sh | bash
```
The installer selects the latest published stable release rather than the version on the main branch. Set `RAVEN_VERSION=vX.Y.Z` to pin a release when downloading. Archives are checked against their published SHA-256 file before extraction. Local packages are installed directly. Set `RAVEN_INSTALL_PREFIX` to choose a prefix and `RAVEN_NO_PATH_UPDATE=1` / `RAVEN_NO_EDITOR=1` to skip optional integrations.

New release artifacts are built with static OpenSSL and smoke-tested both immediately after extraction and after installation into an isolated prefix, from a directory outside the checkout. Archive metadata is deterministic for identical staged files and executable permissions using the same packaging toolchain; set `SOURCE_DATE_EPOCH` to a nonnegative Unix timestamp (default zero, with ZIP dates clamped to 1980). This does not guarantee independently compiled binaries are byte-identical. On Windows, the MSVC runtime must still be available. Linux and macOS artifacts require compatible operating-system libraries. The runtime-only archives do not contain the optional host-C++ SDK; build Raven from source for that workflow. No packages are published by pull-request checks.

---

## Building from Source and Testing

Raven includes a comprehensive test suite (**273 automated tests** across Lexer, Parser, AST, Interpreter, Corvus VM, Differential Testing, Higher-Order Parity, Concurrency, Packages, IR Optimization passes, Platform Networking, RFC 6455 WebSockets, OpenSSL-backed Cryptography, Platform Environment/.env support, and AOT Native Compiler):

```bash
# Fast build and test (Runs all tests + stdlib tour)
./all.bash

# Or standard CMake:
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure

# Local Installation
./install.sh
```

## Real-World Reference Projects

Production-pattern reference projects are included under `examples/projects/`:
1. **[HTTP REST API Server](examples/projects/01_rest_api_server.rvn)**: Routing, Middleware Pipeline, JSON Serialization, and Thread-Safe Mutex Store.
2. **[Production CLI Application](examples/projects/02_cli_tool.rvn)**: Subcommands, Flags, JSON Configuration, and File System I/O.
3. **[Key-Value Database Client](examples/projects/03_kv_database_client.rvn)**: Client Session Management, CRUD, Atomic Counters, and Batch Pipeline Execution.
4. **[Concurrent Task Runner](examples/projects/04_concurrent_task_runner.rvn)**: Native POSIX Threads, WaitGroup Barrier Synchronization, and CSP Channel Queue.
5. **[Official Full-Stack Website Server](examples/serve_website.rvn)**: Production HTTP server written in Raven serving the React 19 + TypeScript web application with routing and static assets.

## VS Code & Cursor IDE Extension + Debugger

Raven comes with a full-featured extension for Visual Studio Code and Cursor (`editors/vscode`):
- **Full Debugger Integration (`rvndb`)**: Set breakpoints directly in the editor gutter, press `F5` to start debugging, step over/into (`F10`/`F11`), and inspect variables.
- **Run & Debug Toolbar Buttons**: One-click Run (`play` icon) and Debug (`debug-alt` icon) buttons directly in the editor title bar.
- **Language Server (LSP)**: Real-time diagnostics, type checking, auto-completions, hover tooltips, and document formatting on save.
- **Syntax Highlighting & Snippets**: Rich syntax colors and pre-built templates for `fn`, `struct`, `while`, `for-in`, `if-else`, `match`, and `spawn`.

To install into VS Code or Cursor:
```bash
./scripts/install_vscode_ext.sh
```

## Official Website & Interactive Playground

The official Raven web portal is built with **React 19 + TypeScript 5.8 + Vite 6 + Tailwind CSS v4** in `site/`:
- **Interactive Playground**: Write and preview Raven code in real time.
- **Full Documentation & Guides**: Complete language specifications, standard library package explorer, and architecture internals.
- **Served by Raven**: Can be hosted using Raven's own web framework via `raven examples/serve_website.rvn`.

---

## ⚡ Performance Benchmarks & Empirical Evaluation

Raven is engineered for fast startup and high bytecode execution throughput. Below is an empirical comparison across representative workloads:

### Methodology & Environment
- **Hardware**: AMD Ryzen / Intel x86_64, 16 Cores, 32GB RAM.
- **OS**: Linux 6.x (Ubuntu 24.04 LTS / Arch Linux).
- **Measurement**: Each test was executed 10 times following 3 warmup runs; figures report the arithmetic mean execution time in milliseconds (lower is better).
- **Compiler flags**: C++20 `-O3 -DNDEBUG`.

| Benchmark Workload | Description | Raven Corvus VM | Raven Tree-Walk | CPython 3.12 | Node.js v20 (V8) |
|---|---|---|---|---|---|
| **Fibonacci Recursive** (`fib(32)`) | Call frame allocation, recursion, arithmetic | **148 ms** | 710 ms | 480 ms | 42 ms |
| **Sieve of Eratosthenes** (Primes to $10^5$) | Array indexing, tight loops, mutation | **62 ms** | 290 ms | 195 ms | 28 ms |
| **Data Pipeline** ($10^4$ records) | Closures, map/filter, dynamic dispatch | **84 ms** | 420 ms | 240 ms | 38 ms |
| **Process Startup Latency** | Time to start process, execute `print(1)`, exit | **3.8 ms** | **1.9 ms** | 24 ms | 28 ms |

> **Key takeaway**: Corvus VM delivers ~3.2x to 4.8x higher throughput than the Tree-Walk engine and consistently outpaces standard CPython 3.12 on compute-bound loops, while maintaining an instantaneous sub-4ms startup time ideal for CLI utilities and microservices.

---

## 📜 Formal Language Specification

Raven provides a strictly defined and documented language specification in [**docs/language/specification.md**](docs/language/specification.md):

1. **Syntax & Grammar**: Formal EBNF definition for statements, expressions, precedence hierarchies, and literal constructs.
2. **Type System**: Dynamic runtime typing with first-class primitives (`Nil`, `Bool`, `Number` (64-bit float), `String`, `Array`, `Map`, `Struct`, `Function`, `Channel`). Clean runtime type verification using the `is` operator (`value is String`).
3. **Lexical Scoping & Closures**: Block-scoped bindings (`let`), lexical closure capture with full upward funarg resolution, and parameter default evaluation.
4. **Error Handling**: Non-local unwinding via `try/catch/finally` blocks, fatal terminations via `panic()`, and rich multi-frame stack traces with line and column diagnostics.
5. **Memory Subsystem**: Deterministic reference-counted object lifetimes coupled with a Bacon-Rajan Cycle Detection subsystem ([ADR-0007](docs/architecture/decisions/0007-cycle-collector.md)) for cyclic graphs.
6. **CSP Concurrency**: Communicating Sequential Processes backed by native POSIX threads, blocking and timeout-capable FIFO channels (`chan_recv_timeout`), and mutex barriers.
7. **Module Resolution**: Deterministic module imports with hierarchical subdirectory candidate discovery and circular dependency detection.

---

## 🌍 Platform Compatibility & Support Tiers

| Tier | Operating System & Architecture | Support Level | Capabilities |
|---|---|---|---|
| **Tier 1** | **Linux x86_64** | **Official Production Target** | Full support: standalone executable packaging (`raven build`) and AOT native backend (`ravenc --c-backend`), Corvus VM, Tree-Walk, LSP, VS Code extension, and `rvndb` debugger. Covered by the automated test suite. |
| **Tier 2** | **macOS (Apple Silicon M-series & Intel x86_64)** | **Source-Compatible** | Full support for source builds via Clang/CMake. Tree-Walk Interpreter, Corvus VM, REPL, and tools. |
| **Tier 2** | **Linux ARM64 (aarch64)** | **Source-Compatible** | Full support for Linux on ARM (Raspberry Pi, AWS Graviton). |
| **Tier 2 (validation in progress)** | **Windows 10/11 (x86_64)** | **Native source build** | Native PE executable packaging (`raven build`), MSVC/CMake builds, Corvus and interpreter. Windows CI is configured to validate functionality; not all platforms/releases are yet production-certified. |
| **Tier 3** | **WebAssembly (Wasm)** | **Roadmap (v1.1)** | Corvus VM in-browser compilation to power client-side playground execution without a backend server. |

---

### Optional host-C++ backend

`raven build` packages the runtime without a host compiler; any linked runtime shared libraries must still be available. `ravenc --c-backend` instead emits C++ and invokes an ABI-compatible host compiler. On Windows, build Raven with MSVC and run the optional backend from a matching Visual Studio Developer Command Prompt (x64 for an x64 build). On macOS/Linux, use the compiler that built Raven and its matching OpenSSL library. The backend accepts single-executable `CXX`, `RAVEN_LIB_DIR`, `RAVEN_INCLUDE_DIR`, and `RAVEN_CRYPTO_LIB` overrides when using relocated toolchains. On Unix, the optional backend reuses the configured OpenSSL library’s discovered link dependencies, including compression libraries when required by a static Crypto build. Platform CI results, not the presence of a build target, establish verified support.

The optional C++ backend can resolve unconditional top-level imports of
declaration-only modules (functions, structs, bounded constant-initialized globals and
other top-level imports) at build time. Canonical module identities are
visited once, including import cycles; declarations retain source order.
Constant initializers include nested arrays, string-keyed maps, arithmetic,
comparisons, and lazy Boolean/coalescing expressions (up to 65,536 syntax
nodes and depth 128), but not function calls or ambient variable reads. Conditional/nested imports and
modules with executable initialization
statements still require the interpreted bundle route, `raven build`.
The subset does not implement general dynamic native module loading.

## Community & Open Source

Raven is **built in the open**. We welcome developers from all backgrounds to help shape the language:
- 🌐 [**Community Guide & Hub**](COMMUNITY.md)
- 📜 [**Manifesto & 5-Year Vision**](RAVEN_VISION.md)
- 🤝 [**Contributing Guide**](CONTRIBUTING.md)
- 💖 [**Code of Conduct**](CODE_OF_CONDUCT.md)
- 🔒 [**Security Policy**](SECURITY.md)
- 🏛️ [**Architecture Specification**](docs/architecture.md) & [**Architecture Decisions (ADRs)**](docs/architecture/decisions/)
- 📋 [**Changelog**](CHANGELOG.md)

---

## License

Raven is licensed under the [MIT License](LICENSE).
Copyright (c) 2026 Ran & The Raven Language Contributors.
