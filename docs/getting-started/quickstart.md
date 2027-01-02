# Raven Quickstart Guide

Get up and running with Raven in under 5 minutes.

---

## 1. Interactive REPL

Start the Raven interactive shell:
```bash
raven
```

```raven
🐦 Raven 1.0.0 Interactive Shell
   Type .help for commands, .quit to exit

raven> let name = "Developer";
raven> "Hello, " + name + "!"
=> Hello, Developer!

raven> fn square(n) { return n * n; }
raven> square(9)
=> 81

raven> .quit
Goodbye! 🐦
```

---

## 2. Your First Script

Create `hello.rvn`:
```raven
// hello.rvn
let greeting = "Welcome to Raven!";
print(greeting);

// Modern ergonomics
let user = nil;
let default_user = user ?? "Anonymous";
print("Logged in as: " + default_user);

// Functional pipelines
let numbers = [1, 2, 3, 4, 5];
let doubled = map(numbers, fn(x) { return x * 2; });
print("Doubled: " + str(doubled));
```

Run it immediately:
```bash
raven run hello.rvn
```

---

## 3. Formatting and Linting

Raven comes with built-in tools inspired by Go:

```bash
# Format code canonically (gofmt style)
raven fmt hello.rvn -w
raven fmt --check hello.rvn

# Static analysis and unused variable detection (go vet style)
raven vet hello.rvn
```

---

## 4. Compiling to Bytecode

Raven features a dual-engine architecture. You can compile your source to bytecode:

```bash
# Compile to .rvc binary chunk
ravenc hello.rvn -o hello.rvc

# Execute bytecode on Corvus VM
rvm hello.rvc
```

---

## 5. Interactive Debugging

Debug your script with breakpoints and variable inspection:
```bash
raven debug hello.rvn
```

Commands:
- `b 5` — Set breakpoint at line 5
- `c` — Continue execution
- `locals` — Inspect active variables
- `p expression` — Evaluate expression in context
- `q` — Quit session

`raven fmt` formats indentation around actual code delimiters while keeping raw
comments, string/interpolation content, and LF/CRLF line endings intact.
`--check` exits 1 if formatting would change the file and writes nothing; `-w`
updates the file, and the default prints the formatted source. Malformed lexical
input is left unchanged; this is not a syntax checker.

Validate source without running it with `raven check file.rvn` or
`raven vet file.rvn`. Syntax errors exit 65; definite literal/declaration
errors exit 1. Warnings do not fail unless `--strict` is supplied. This is
not a full static type checker and does not execute imports or expressions.

`raven lsp` speaks byte-framed JSON-RPC over stdio. It supports full document
updates and close notifications, syntax/lint diagnostics, UTF-16 editor
positions, completion, hover, top-level document symbols, and safe formatter
edits. It does not offer speculative code-action edits or full semantic
resolution.
