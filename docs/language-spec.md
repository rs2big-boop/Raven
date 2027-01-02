# Raven Language Specification v1.0.0

> **Raven** is a modern, dynamically-typed, multi-paradigm programming language designed for expressiveness, performance, and developer ergonomics. It compiles to efficient bytecode and runs on the Corvus virtual machine, while also supporting direct tree-walk interpretation for rapid development.

---

## Table of Contents

1. [File Format](#file-format)
2. [Formal Grammar (EBNF)](#formal-grammar-ebnf)
3. [Lexical Structure](#lexical-structure)
4. [Data Types](#data-types)
5. [Variables & Scope](#variables--scope)
6. [Operators](#operators)
7. [Control Flow](#control-flow)
8. [Functions](#functions)
9. [Closures & Lambdas](#closures--lambdas)
10. [Pattern Matching](#pattern-matching)
11. [Structs](#structs)
12. [Error Handling](#error-handling)
13. [Modules & Imports](#modules--imports)
14. [Concurrency](#concurrency)
15. [String Interpolation](#string-interpolation)
16. [Built-in Functions](#built-in-functions)
17. [Standard Library](#standard-library)

---

## File Format

Raven source files use the `.rvn` extension (e.g., `main.rvn`).
Portable interpreted source bundles use the `.rvb` extension. Build with `ravenc --bundle main.rvn` or `raven build --bundle main.rvn`; run with `rvm main.rvb`. They carry a versioned, bounded module/import table and source, including transitive modules, rather than bytecode. They are reusable across systems that support this bundle version, require Raven's runtime, and cannot be disassembled as bytecode. Loading validates the format, all module syntax and import table before execution. Source is visible in the artifact; it is not encryption or a sandbox.

Compiler output is staged beside its destination and replaces a regular artifact only after successful serialization or native compilation. A source file, compiler or standalone runtime template cannot be selected as its own output; symlink/directory outputs are refused. A failed compilation preserves an existing regular output. Concurrent independent writers to the same path are not serialized.

The launcher accepts `raven run file.rvn`, `raven run file.rvc` (verified bytecode), and `raven run file.rvb` (portable interpreted source bundle), also without the `run` subcommand. The `--vm` and `--disasm` modes do not treat interpreted bundles as bytecode.

Compiled bytecode uses the `.rvc` extension (Raven Compiled Bytecode, magic bytes `\x7fRVC`). RVC multibyte scalars (including IEEE-754 number bits and line numbers) use canonical little-endian encoding. A file contains exactly one chunk; trailing bytes and nonrepresentable constant types are rejected. Known legacy v1 dialects are little-endian; unknown historical layouts are not inferred.
Current compilers write format version 2 (check with `rvm --bytecode-version`); older version 1 readers reject it instead of interpreting unknown instructions. Version 1 was emitted with at least two incompatible opcode layouts, so the current VM rejects it by default. Prefer recompiling the original `.rvn` source. If the compiler's provenance is known, use:

- `rvm --legacy-v1=release-1.2.0 old.rvc` for the v1.2.0 release layout (old newline Print and shifted opcode IDs).
- `rvm --legacy-v1=development old.rvc` for development builds containing separate Print and Println opcodes.

Do not guess the layout: a file can be structurally valid under both tables yet execute differently. Older release layouts are not guaranteed compatible. The compiler and runtime must agree on the bytecode format used for newly packaged standalone programs.
Current v2 compilers may emit appended opcode 64 (`CallCore`), a guarded core-builtin call with one stable builtin ID operand and implicit fixed arity. The actual resolved callable is checked against the original builtin identity; a shadowed or reassigned name falls back to normal call semantics. Earlier v2 runtimes reject this unknown instruction rather than execute it incorrectly. Version 1 dialects do not support it.

---

## Formal Grammar (EBNF)

```ebnf
program        -> declaration* EOF ;

declaration    -> funDecl
                | structDecl
                | varDecl
                | importStmt
                | statement ;

funDecl        -> "fn" IDENTIFIER "(" parameters? ")" block ;
structDecl     -> "struct" IDENTIFIER "{" IDENTIFIER ("," IDENTIFIER)* "}" ";" ;
parameters     -> IDENTIFIER ( "," IDENTIFIER )* ;

varDecl        -> "let" IDENTIFIER ( "=" expression )? ";" ;
importStmt     -> "import" STRING ";" ;

statement      -> exprStmt
                | ifStmt
                | whileStmt
                | forInStmt
                | breakStmt
                | continueStmt
                | tryCatchStmt
                | throwStmt
                | returnStmt
                | block ;

exprStmt       -> expression ";" ;
ifStmt         -> "if" "(" expression ")" statement ( "else" statement )? ;
whileStmt      -> "while" "(" expression ")" statement ;
forInStmt      -> "for" "(" "let"? IDENTIFIER "in" expression ")" statement ;
breakStmt      -> "break" ";" ;
continueStmt   -> "continue" ";" ;
tryCatchStmt   -> "try" statement "catch" "(" IDENTIFIER ")" statement ;
throwStmt      -> "throw" expression ";" ;
returnStmt     -> "return" expression? ";" ;
block          -> "{" declaration* "}" ;

expression     -> assignment ;
assignment     -> ( IDENTIFIER | indexExpr | propertyExpr ) ( "=" | "+=" | "-=" | "*=" | "/=" | "%=" ) assignment
                | pipeline ;
pipeline       -> logic_or ( "|>" logic_or )* ;
logic_or       -> logic_and ( "||" logic_and )* ;
logic_and      -> equality ( "&&" equality )* ;
equality       -> comparison ( ( "!=" | "==" ) comparison )* ;
comparison     -> term ( ( ">" | ">=" | "<" | "<=" ) term )* ;
term           -> factor ( ( "-" | "+" ) factor )* ;
factor         -> unary ( ( "/" | "*" | "%" ) unary )* ;
unary          -> ( "!" | "-" ) unary
                | call_or_index ;
call_or_index  -> primary ( "(" arguments? ")" | "[" expression "]" | "." IDENTIFIER )* ;
arguments      -> expression ( "," expression )* ;

primary        -> NUMBER | STRING | "true" | "false" | "nil" | "null"
                | IDENTIFIER
                | "[" ( expression ( "," expression )* )? "]"
                | "{" ( STRING ":" expression ( "," STRING ":" expression )* )? "}"
                | "fn" "(" parameters? ")" block
                | "match" "("? expression ")"? "{" matchArm* "}"
                | "(" expression ")" ;

matchArm       -> ( expression | "_" ) "=>" expression ( "," | ";" )? ;
```

---

## Lexical Structure

### Numeric literals

Decimal literals support integer and fractional digits, an optional
scientific exponent (`e`/`E` followed by optional sign and digits),
and underscores strictly between digits. Examples: `1_000`,
`3.141_592`, `6.02e23`, `1e-9`. The leading minus is the
unary operator, not part of a literal. Literal conversion is
locale-independent and rounds to the nearest finite double; overflow
reports a parser error, and sufficiently tiny values round to zero.
Underscores at either end of a digit group or repeated without digits
are invalid.

Numeric display (`str`, printing, interpolation, numeric map keys) uses
round-trip decimal text, including scientific notation when appropriate.
Ordinary integer spelling is retained for magnitudes below 2^64; positive
and negative zero both display as `0`. The `num`/`float` string conversion accepts surrounding
ASCII whitespace, optional signs, decimal and scientific notation, and digit
separators; it accepts `nan`, `inf`, and `infinity` case-insensitively. It
rejects partial strings, malformed separators, and overflow instead of silently
accepting a prefix. `int` applies the same complete-string rule and truncates
scientific/fractional input toward zero within signed-64-bit bounds.

Container display (`str`, printing and interpolation) expands arrays and maps
iteratively. A reference to a container already on the current display path
is represented by `<cycle>` instead of recursing indefinitely; a shared
non-cyclic child is displayed at each occurrence. Composite display is bounded
to 64 MiB and reports a runtime error if it exceeds that limit. Structural
equality of arrays and maps also handles recursive references: revisiting the
same pair of containers continues the comparison, while unequal sizes, keys
or scalar payloads make the values unequal. Scalar equality is unchanged.
As with ordinary container traversal, synchronize simultaneous mutations.
Build `value_graph_bench` for isolated flat display/equality and deep display
measurements.


### Keywords

```
let  fn  if  else  while  for  in  return  break  continue
match  struct  import  try  catch  throw  true  false  nil  null
```

### Operators

| Operator | Meaning |
|---|---|
| `+`, `-`, `*`, `/`, `%` | Arithmetic |
| `==`, `!=`, `<`, `<=`, `>`, `>=` | Comparison |
| `&&`, `\|\|`, `!` | Logical |
| `=` | Assignment |
| `+=`, `-=`, `*=`, `/=`, `%=` | Compound Assignment |
| `\|>` | Pipeline operator |
| `.` | Property access |
| `[]` | Index access |

### Literals

- **Number**: `42`, `3.14`, `-7`, `0.001`
- **String**: `"Hello, World!"`, `"escape: \n \t \\"` 
- **String interpolation**: `"Hello, ${name}!"` — expressions inside `${}` are evaluated
- **Boolean**: `true`, `false`
- **Nil**: `nil`, `null`
- **Array**: `[1, 2, 3]`, `[]`
- **Map**: `{"key": "value"}`, `{}`

### Comments

```raven
// Single-line comment
/* Multi-line
   comment */
```

---

## Data Types

| Type | Examples | Description |
|---|---|---|
| `Number` | `0`, `42`, `3.14`, `-0.5` | IEEE 754 64-bit double-precision floating point |
| `String` | `"Raven"`, `"Hello\nWorld"` | UTF-8 string literals with full escape sequence support |
| `Boolean` | `true`, `false` | Logical Boolean values |
| `Array` | `[1, 2, "three", [4]]` | Dynamic mutable arrays with O(1) index, O(1) push/pop |
| `Map` | `{"name": "Ran", "age": 20}` | Hash map dictionaries; access via `.prop` or `["key"]` |
| `Nil` | `nil`, `null` | Absence of value |
| `Function` | `fn foo(x) { ... }` | First-class functions with full closures |
| `Struct` | `Point { x, y }` | Named value types with field access via `.field` |

---

## Variables & Scope

```raven
let x = 10;
let name = "Raven";
let items = [1, 2, 3];
let unset;           // nil by default

x = 20;             // reassignment
x += 5;             // compound assignment: 25
```

Variables are **lexically scoped** with closures capturing their enclosing environment. Block `{}` creates a new scope.

---

## Operators

### Pipeline Operator

The `|>` operator passes the left value as the sole argument to the right function:

```raven
let result = [3, 1, 2] |> sort_arr |> to_json;
print(result);  // "[1, 2, 3]"
```

### Compound Assignment

```raven
let n = 10;
n += 5;   // 15
n -= 3;   // 12
n *= 2;   // 24
n /= 4;   // 6
n %= 4;   // 2
```

---

## Control Flow

### If / Else

```raven
if (score >= 90) {
    print("A");
} else if (score >= 80) {
    print("B");
} else {
    print("C");
}
```

### While

```raven
let i = 0;
while (i < 5) {
    print(i);
    i += 1;
}
```

### Indexing and slicing

Array and string indices must be finite numbers. Fractional indices truncate toward zero; negative indices count backward from the end. Out-of-range reads and writes are runtime errors. Slice endpoints are clamped to the collection bounds; omitted endpoints use the start/end of the collection, whereas an explicit `nil` is invalid. Map lookup of a missing key returns `nil`. Optional access `obj?.[index]` and `obj?.[start:end]` does not evaluate the index or endpoints when the receiver is `nil`.

### For-In

```raven
let fruits = ["apple", "banana", "cherry"];
for (let fruit in fruits) {
    print(fruit);
}

for (let i in range(0, 10)) {
    print(i);
}
```

`range(start,end)` creates an ascending unit-step array, with an exclusive end, finite bounds and at most one million elements. It rejects a magnitude where adding one no longer advances the number. Use a loop for larger sequences without allocating an array.

The iterable expression is evaluated once. The loop snapshots array elements (in array order) or map keys (in byte-lexicographic order) before executing the body. Mutating the original collection in the body does not change the number or order of iterations; mutations to referenced objects remain visible. Other iterable types are runtime errors.

### Break & Continue

```raven
let i = 0;
while (i < 10) {
    if (i == 5) { break; }
    if (i % 2 == 0) { i += 1; continue; }
    print(i);
    i += 1;
}
```

---

## Functions

```raven
fn greet(name) {
    return "Hello, " + name + "!";
}

fn factorial(n) {
    if (n <= 1) { return 1; }
    return n * factorial(n - 1);
}
```

Functions are **first-class values** — stored in variables, passed as arguments, returned from other functions.
Default arguments are evaluated when omitted, in the callee's lexical
environment, after earlier parameters have been bound. They do not read
a caller's shadowing local variables. Explicit arguments are evaluated in
the caller as usual.

---

## Closures & Lambdas

```raven
fn make_counter(start) {
    let count = start;
    return fn() {
        count += 1;
        return count;
    };
}

let counter = make_counter(0);
print(counter());  // 1
print(counter());  // 2

let doubled = map([1, 2, 3], fn(x) { return x * 2; });  // [2, 4, 6]
```

`map`, `filter`, and `count_if` pass one argument to the callback; `reduce` passes two. They traverse a snapshot of the input array, so changes to its length or entries during a callback do not change the remaining iteration.

---

## Pattern Matching

The target is evaluated once and patterns are evaluated in source order until the first match. Only the selected arm's body is evaluated; if no arm matches, the expression returns `nil`. This also applies to matches nested inside other expressions.

```raven
let desc = match (val) {
    0    => "zero",
    42   => "the answer",
    _    => "something else"
};

match (status) {
    "ok"    => print("All good"),
    "error" => print("Something failed"),
    _       => print("Unknown status")
}
```

---

## Structs

```raven
struct Point { x, y };

let p = Point { x: 10, y: 20 };
print(p.x);  // 10
p.x = 99;
print(p.x);  // 99
```

---

## Error Handling

```raven
try {
    let result = risky_operation();
} catch (err) {
    print("Caught: " + str(err));
}

fn validate(n) {
    if (n < 0) { throw "negative not allowed"; }
    return n;
}
```

**Stack traces** are automatically captured and printed for uncaught runtime errors:

```
[line 12, col 5] Runtime Error: Division by zero.
    at divide (line 3, col 14)
    at calculate (line 7, col 8)
    at main (line 12, col 5)
```

---

## Modules & Imports

```raven
import "stdlib/fmt";
import "stdlib/strings";
import "utils";       // local utils.rvn
```

Imports resolve relative to the current module and entry script first,
then CWD, standard library, packages and executable-relative standard
library locations. Literal imports keep their defining module's directory
and entry-root context, even if a function imports a module later. Canonical
paths identify ordinary imported modules, including the entry script, to
avoid duplicate execution through aliases or cycles.
For the standalone source runtime (`raven build` / `ravenc --native`),
literal imports in every source are resolved and packaged at build time,
including transitive dependencies and imports inside functions. Missing
modules are build errors, even in branches not executed. The runtime
uses module identities in the bundle rather than searching the deployment
filesystem, preventing a changed working directory from replacing an import.
Bundles support up to 4096 modules, 65,536 import entries and a 64 MiB
payload. Imported source is stored in the executable; non-source assets
must still be distributed separately. Bytecode-only imports remain unsupported.

---

## Concurrency

### Async / Await

Raven natively supports `async fn` and `await`:

```raven
async fn compute(x) {
    return x * 2;
}

let future = compute(21);
let result = await future;
print(result); // 42
```

### Channels & Goroutines

```raven
import "stdlib/sync";

let ch = create_channel(1);

go(fn() {
    ch.send(expensive_computation());
});

print(ch.recv());
```

### WaitGroups

```raven
import "stdlib/sync";

let wg = create_wait_group();
wg.add(2);
go(fn() { do_work_1(); wg.done(); });
go(fn() { do_work_2(); wg.done(); });
wg.wait();
print("done");
```

---

## String Interpolation

```raven
let name = "Raven";
let version = 1;
print("Welcome to ${name} v${version}.0!");  // Welcome to Raven v1.0!
print("${5} squared is ${5 * 5}");           // 5 squared is 25
```

---

## Built-in Functions

### I/O
| Function | Description |
|---|---|
| `print(v)` | Print to stdout |
| `print_err(v)` | Print to stderr |
| `input()` | Read line from stdin |

### Type Conversion
| Function | Description |
|---|---|
| `str(v)` | To string; finite numbers round-trip without losing precision |
| `num(v)` / `float(v)` | Convert numbers, booleans (1/0), or complete trimmed decimal strings; invalid input returns 0 |
| `int(v)` | Truncate a number or complete decimal string toward zero; invalid strings return 0 |
| `bool(v)` | To boolean |
| `type(v)` | Runtime type name |

### Math
| Function | Description |
|---|---|
| `abs(x)` | Absolute value |
| `min(a,b)` / `max(a,b)` | Min/max |
| `clamp(v, lo, hi)` | Clamp to range |
| `sqrt(x)` / `pow(b,e)` | Square root / power |
| `floor(x)` / `ceil(x)` / `round(x)` | Rounding |
| `sin(x)` / `cos(x)` / `tan(x)` | Trig (radians) |
| `log(x)` / `exp(x)` | Log / exponential |
| `gcd(a,b)` / `lcm(a,b)` | GCD / LCM; finite numeric inputs in signed 64-bit range, truncated toward zero. Nonnegative result, magnitude at most 2^63 (LCM overflow raises an error), returned as Raven number. |
| `rand()` / `rand_int(lo,hi)` | Thread-local random generator; finite exact integer bounds within ±2^53 |

### Strings
| Function | Description |
|---|---|
| `len(s)`, `slice(s,a,b)`, `split(s,sep)`, `join(arr,sep)` | Core |
| `contains(s,sub)`, `index_of(s,sub)` | Search |
| `to_upper(s)`, `to_lower(s)`, `trim(s)`, `replace(s,a,b)` | Transform |
| `str_repeat(s,n)`, `str_reverse(s)`, `str_count(s,sub)` | Extras |
| `has_prefix(s,p)`, `has_suffix(s,s)` | Checks |
| `pad_left(s,w,ch)`, `pad_right(s,w,ch)` | Padding |
| `format(tmpl, ...)` | Positional `{}` formatting |
| `char_code(s)`, `char(n)` | First-byte code / one-byte string (0–255) |
| `crc32_ieee(s)`, `adler32_bytes(s)` | Noncryptographic 32-bit checksums of exact byte strings |
| `gzip_available()`, `gzip_compress_bytes(s,level)`, `gzip_decompress_bytes(s,limit)` | Optional bounded single-member gzip byte codec |
| `is_digit(c)`, `is_alpha(c)`, `is_space(c)`, `is_upper(c)`, `is_lower(c)` | Char class |

### Arrays
| Function | Description |
|---|---|
| `push(arr,v)`, `pop(arr)`, `sort_arr(arr)` | Mutation |
| `arr_reserve(arr,n)`, `arr_capacity(arr)`, `arr_extend(arr,other)` | Capacity and bulk append |
| `arr_reverse(arr)`, `flatten(arr)`, `unique(arr)` | Transformation |
| `sum(arr)`, `arr_min(arr)`, `arr_max(arr)` | Aggregation |
| `arr_contains(arr,v)`, `count_if(arr,fn)` | Query |
| `map(arr,fn)`, `filter(arr,fn)`, `reduce(arr,fn,init)` | Functional |

`arr_reserve(arr,n)` ensures capacity for at least n elements (0..1,000,000),
returns actual allocated capacity, and never resizes or shrinks the array.
`arr_capacity(arr)` returns the implementation-dependent current capacity.
`arr_extend(arr,other)` appends the current values of other in order, returns
the new length, and permits self-extension or shared nested values. The
resulting array may have at most one million elements for this bulk operation.
Both mutations preserve array identity, so aliases observe the same storage.
`arr_filled(n,value)` creates an independent array of n shallow copies of
value; `arr_resize(arr,n,value)` returns the new length, preserves shared
array identity, removes trailing slots when shrinking, and fills only
new slots when growing. Both accept integer sizes 0..1,000,000 and limit
the logical repeated string payload of newly filled slots to 64 MiB.
Nested arrays and maps are shared, not deep-cloned. Shrinking retains
allocated capacity, allowing efficient repeated reuse of scratch lists.

They use the shared container locks, without a callback or one lock per Value.


`arr_copy_into(dst,dst_start,src,src_start,count)` copies an existing
zero-based range in place, without resizing either array, and returns
count. Indices and count must be integers 0..1,000,000; both complete
ranges must exist. Overlap is handled as if the source were captured first.
Scalar numbers, booleans and nil copy without a temporary buffer;
general values use a shallow snapshot, including sharing nested objects.
Logical copied string payload is limited to 64 MiB. Validation and
snapshot allocation complete before writing destination values.


`arr_fill_range(arr,start,count,value)` replaces an existing zero-based
range in place without resizing or changing capacity; returns count.
Start and count must be integers 0..1,000,000 and the whole range must
exist. Numeric, boolean and nil fills require no temporary buffer;
general values are shallow-copied before committing, subject to the
64 MiB logical repeated string limit. Nested values retain identity.


`arr_splice(arr,start,count,replacements)` replaces an existing zero-based
range with the elements of another array and returns a new array containing
the removed shallow values. Start/count must be integers 0..1,000,000 and
the range must exist. Result length is limited to one million elements;
the logical string payload copied for removed and inserted slots is
limited to 64 MiB. The original array identity is retained, and the
replacement may alias it. Validation and copies/reservation precede
mutation; any surviving tail moves at most once.


`arr_swap(arr,i,j)` swaps two valid existing zero-based slots in place
and returns true for distinct indices (false for the same index).
`arr_swap_remove(arr,i)` removes the indexed value, returns it, and
moves the last element into that position unless the removed element
was already last. It is constant-time unordered removal, appropriate
for dense game/entity lists where order is not significant. Both
validate integer indices within 0..1,000,000 and actual array bounds
before mutation, retain array identity and capacity, and move values
without deep copies or temporary buffers.


`arr_search_bounds(arr,key,mode)` searches an ascending homogeneous
array of finite numbers or strings with O(log n) comparisons under one
container lock. Modes `"lower"` and `"upper"` return insertion indices;
`"first"` returns the first matching index or -1; `"range"` returns the
half-open duplicate range. The caller owns the sorted/homogeneous
precondition. Invalid encountered keys are rejected, but the operation
does not scan the whole input.


`arr_reverse_range(arr,start,count)` reverses an existing range in place;
`arr_rotate_range(arr,start,count,shift)` rotates the range right by a
positive shift or left by a negative shift. Both retain array identity,
capacity, and nested values with a single coherent container lock.
Indices/count are integers in 0..1,000,000; shift is an integer in
-1,000,000..1,000,000. The range must fit the array before any mutation.
Returns false for a range shorter than two or a rotation equivalent to
zero, otherwise true (whether or not equal-valued slots change visibly).
Both require O(count) work and constant auxiliary storage.

### Maps
| Function | Description |
|---|---|
| `keys(m)`, `values(m)`, `map_has_key(m,k)` | Inspection |
| `map_merge(m1,m2)`, `map_delete(m,k)` | Modification |

### JSON & Encoding
| Function | Description |
|---|---|
| `to_json(v)`, `parse_json(s)` | Strict JSON data; finite double round trips, UTF-8 and Unicode escapes, 64 MiB / 256 nested container limit; invalid data raises an error. |
| `to_csv(rows)`, `parse_csv(s)` | CSV scalar records and byte-preserving string fields; quoted delimiters and line endings; 64 MiB / one million fields; malformed records raise an error. |
| `base64_encode(s)`, `base64_decode(s)`, `hex_encode(s)`, `hex_decode(s)` | Byte-preserving Base64 and hexadecimal; invalid encodings raise errors; 64 MiB input/output limit. |
| `base64_encode(s)`, `base64_decode(s)` | Base64 |
| `hash(s)` | FNV-1a 64-bit hash |
| `regex_match(s,p)`, `regex_replace(s,p,r)` | Regex |

### Filesystem
| Function | Description |
|---|---|
| `read_file(p)`, `write_file(p,c)`, `append_file(p,c)` | File I/O |
| `read_lines(p)`, `file_exists(p)`, `is_dir(p)`, `list_dir(p)` | Inspection |
| `mkdir(p)`, `remove_file(p)`, `get_cwd()` | Management |

### System
| Function | Description |
|---|---|
| `time()`, `sleep(ms)` | Clock / finite sleep 0–86,400,000 ms |
| `env(name)`, `exec(cmd)` | OS interface |
| `http_get(url)` | HTTP GET |

### Concurrency
| Function | Description |
|---|---|
| `spawn(fn)` | Run fn in new OS thread (detached) |
| `chan_create(cap)` | Create buffered channel |
| `chan_send(id, v)`, `chan_recv(id)` | Channel I/O |
| `chan_recv_timeout(id, ms)` | Channel receive with millisecond timeout (returns nil on timeout) |
| `chan_close(id)`, `chan_len(id)` | Close for sends, inspect queued messages |
| `chan_release(id)` | Release a closed, drained channel (returns false otherwise) |

### Assertions
| Function | Description |
|---|---|
| `assert(cond, msg?)` | Assert truthy |
| `panic(msg)` | Unrecoverable abort with message |

---

## Standard Library

| Module | Key Exports |
|---|---|
| `stdlib/fmt` | `println`, `sprintf1`, `eprintln` |
| `stdlib/strings` | `str_title`, `str_words`, `str_lines`, `str_pad_left/right` |
| `stdlib/strconv` | `atoi`, `itoa`, `parse_float`, `format_bool` |
| `stdlib/errors` | `new_error`, `is_error`, `wrap_error`, `error_msg` |
| `stdlib/slices` | `slices_unique`, `slices_chunk`, `slices_zip`, `slices_index_of` |
| `stdlib/maps` | `map_invert`, `map_size` |
| `stdlib/math` | `PI`, `E`, `factorial`, `mean`, `variance`, `std_dev`, `clamp` |
| `stdlib/sort` | `bubble_sort`, `insertion_sort`, `min_of_arr`, `max_of_arr` |
| `stdlib/io` | `read_all`, `write_all`, `append_all`, `read_all_lines`, `write_all_atomic`, `read_all_bounded` |
| `stdlib/bufio` | `bufio_read_lines`, `bufio_scan_words` |
| `stdlib/path` | `basename`, `dirname`, `extname`, `path_join`, `is_abs` |
| `stdlib/log` | `log_debug`, `log_info`, `log_warn`, `log_error`, `log_fatal`, `set_log_level` |
| `stdlib/flag` | `flag_parse`, `flag_get`, `flag_bool`, `flag_string`, `flag_int` |
| `stdlib/time` | `now_ms`, `now_unix`, `since_ms`, `monotonic_ms`, `monotonic_since_ms`, `create_stopwatch`, `create_stopwatch_with_clock`, `format_duration`, `sleep_seconds`, `sleep_duration_ms` |
| `stdlib/os` | `get_env`, `path_exists`, `run_command` |
| `stdlib/context` | `ctx_new`, `ctx_cancel`, `ctx_with_timeout`, `ctx_is_done` |
| `stdlib/sync` | `go`, `create_channel`, `create_wait_group`, `create_mutex`, `create_once` |
| `stdlib/encoding/json` | `marshal`, `unmarshal` |
| `stdlib/encoding/base64` | `encode`, `decode` |
| `stdlib/encoding/csv` | `csv_parse`, `csv_stringify`, `csv_headers` |
| `stdlib/net/http` | `http_get_url`, `http_post`, `http_post_json`, `url_encode` |
| `stdlib/html` | `html_escape`, `html_unescape`, `html_tag`, `html_attr` |
| `stdlib/unicode` | `unicode_is_upper/lower/digit/alpha`, `unicode_to_upper/lower` |
| `stdlib/crypto` | `crypto_hash`, `crypto_sha256`, `crypto_base64_encode` |
| `stdlib/regexp` | `compile(pattern)`, `.match(s)`, `.test(s)`, `.replace(s, r)` |
| `stdlib/container/heap` | `create_min_heap` with `.push/.pop/.peek/.len` |
| `stdlib/container/list` | `create_list` with `.push_back/.pop_front/.len` |
| `stdlib/container/ring` | `create_ring(size)` |
| `stdlib/collections` | `create_stack`, `create_queue`, `create_set` |
| `stdlib/iter` | `zip`, `take`, `drop`, `chunk`, `flatten`, `any`, `all`, `find`, `reversed` |
| `stdlib/testing` | `describe`, `test`, `expect_eq`, `expect_true`, `expect_false` |
| `stdlib/reflect` | `type_of`, `is_nil`, `is_string`, `fields` |
| `stdlib/uuid` | `uuid_v4` (RFC 4122) |
| `stdlib/embed` | `embed_file`, `embed_read` |
| `stdlib/arena` | `create_arena` with `.allocate/.reset/.count` |
| `stdlib/unique` | `unique_make` (interned values) |
| `stdlib/strconv` | `atoi`, `itoa`, `parse_int`, `parse_float`, `format_int` |
| `stdlib/event` | `create_emitter` with `.on`, `.emit`, `.off`, `.listener_count` |
| `stdlib/cache` | `create_lru_cache`, `create_ttl_cache` |
| `stdlib/validate` | `validate_schema`, `validate_string`, `validate_number` |
| `stdlib/promise` | `create_promise`, `promise_resolve`, `promise_reject` |
| `stdlib/cli` | `create_cli` with `.command`, `.flag`, `.run` |

---

## Raven v1.0.0 — What's New

- **Native CSP Concurrency**: `spawn()` creates real OS threads; `chan_*` builtins provide typed, thread-safe channels; `stdlib/sync` wraps them into `go()`, `create_channel()`, `create_wait_group()`.
- **Default Function Parameters**: `fn greet(name = "World") { ... }` with default argument binding for functions and lambdas.
- **Null Coalescing Operator (`??`)**: `x ?? fallback` short-circuiting operator.
- **Optional Chaining (`?.`)**: Safe navigation `obj?.prop` and `arr?.[index]` without throwing when targeting `nil`.
- **`is` Type Checking Operator**: Type verification: `val is Number`, `val is String`, `val is Array`, etc.
- **Spread Operator (`...`)**: Modern inline expansion: `[...prefix, 4, 5]` and `{...m1, "k": v}`.
- **`loop {}` Infinite Loop**: Ergonomic infinite loop construct with `break` and `continue`.
- **Multi-line Triple-Quoted Strings**: `""" ... """` strings with preserved newlines.
- **"Did You Mean?" Suggestions**: Levenshtein distance error hints for undefined variables.
- **Full Call Stack Traces**: Runtime errors now include the full chain of function calls with name, line and column.
- **Package Manager**: `raven pkg install <git-url>[@tag]` clones packages into `raven_modules/` and produces a `raven.lock` file for reproducible builds. `raven pkg list` inspects installed packages.
- **Release Distributions**: `dist.bash` builds, tests, assembles, and SHA-256-checksums a `raven-v1.0.0-linux-x86_64.tar.gz` archive ready for upload.
- **74/74 Tests Passing**: Full test coverage across lexer, parser, interpreter, bytecode VM, stdlib, concurrency, differential parity, and toolchain integration.

Core builtins are ordinary bindings: local parameters, aliases and global
reassignment are resolved before arguments are evaluated. The runtime selects
its fast builtin implementation only for the original callable identity.
`time()` and `now()` report epoch milliseconds; `clock()` reports monotonic
seconds for measuring elapsed time. The C++ AOT backend shares these units and
the environment conversion/default and collection argument rules.

The C++ AOT backend uses stable global slots with explicit declaration state.
Top-level variables, destructuring bindings, functions and struct constructors
become defined in source order. Functions read and modify the current global
binding; aliases retain their original callable. Calls check required/defaulted
and variadic argument counts before invocation. Generated global slots are GC
roots for the active program lifetime. Local mutable closure capture and all
native temporary-root cases remain separate implementation work.

Native calls to a statically named function or constructor use fixed-size
argument storage only when the resolved callable matches the retained
declaration and its argument count is valid. Rebound, shadowed and aliased
callables keep dynamic dispatch; arguments remain evaluated left to right
after resolving the callee.

The native backend evaluates binary operands left to right and snapshots the
left value before evaluating the right; `??` evaluates its fallback only for
`nil`. Slice validation does not evaluate a later endpoint after an invalid
start or receiver. Moving out of a native binding marks it as moved; subsequent
reads and repeated moves fail until assignment supplies a new value. Temporary
container operands used by binary and index expressions are rooted across
later operand evaluation.

Scalar literal operands and side-effect-free binding reads have allocation-free
native operand dispatch: a scalar constant cannot observe argument evaluation
order, while two potentially failing reads are explicitly sequenced. Expressions
that may mutate a binding or run garbage collection retain the full snapshot
and temporary-root path.

Native call arguments are held in fixed-size, individually rooted storage
while later arguments execute and the call runs. Dynamic callees are rooted
unless their identity is the original noncapturing static declaration or
shared builtin. Array and map literals with effectful entries are constructed
incrementally with a live temporary root; spreads preserve the interpreter's
array/string and map behavior.

Native stack bindings remain inline until captured and register their
traceable values as GC roots only while the relevant scope is active.
Capturing a local binding promotes it to a shared cell, so sibling and
nested closures see assignment and move state through the same binding.
Escaped callable tracers retain the actually captured cells; unused locals
are not captured. Iteration uses a rooted snapshot with independent binding
cells for each iteration. Native promoted cells are weakly tracked for
cycle collection, including closure-only self/mutual cycles; active
stack-owned cells cannot be cleared. Native named lexical functions use
the same cell promotion as lambdas and reserve a local binding before
constructing the callable, so direct recursion and same-scope redeclaration
preserve the shared binding. Captures of a later shadowing declaration are
explicitly rejected, including transitive and forward mutual recursion;
unrelated inner blocks do not affect capture resolution.

Native `using` retains the original resource, invokes callable
`close` (or `dispose`) on scope exit unless the binding has been moved,
and follows the tree-walk interpreter's cleanup ordering. Return values
remain rooted during cleanup, including cyclic containers. A cleanup
failure cancels a pending return, break or continue; while an existing
user or runtime exception is unwinding, later cleanup failures do not
replace it. Every enclosing cleanup is still attempted. This does not
expose a structured suppressed-exception chain.

Cycle candidate traversal follows explicit callable captures and lexical
environment references as well as array/map edges. Registered roots retain
live cycles, including temporarily suspended interpreter call scopes,
method receivers, and values pending return or rethrow during cleanup; an unreachable array or map containing a closure that refers
back to that container can be cleared to release the cycle. Promoted VM
and native lexical cells are also weakly tracked: an unreachable cell
with a return path to itself can have its Value edge cleared, so cycles
made solely from those cells and closures no longer require a container.
Interpreted lexical functions are also weakly tracked. A stopped, inactive
function can have its Environment edge released only if it is unreachable
from registered roots and following its Environment's values and enclosing
chain proves a return path to that same function. This includes self- and
mutually recursive AST closures, method/class and traced async-wrapper cycles.
Opaque host captures still require the documented rooting contract.
`gc_stats().tracked_lexical_cells` and `tracked_lexical_functions` count
weak tracker entries, including entries pending pruning.
An experimental process-wide opt-in `gc_auto(true, threshold)` requests
cycle collection after 64..1,000,000 tracked allocations and services it
only at registered AST statement or Corvus call/back-edge safepoints.
Allocating a Value does not initiate collection before the new value is
rooted. `gc_auto(false, threshold)` disables it and clears a pending
request. It is disabled by default; native C++ automatic safepoints are
not provided yet. Explicit `gc_collect()` remains available.

The VM also roots a dynamically returned callable during native invocation
after its stack slot is removed, so its traced captures survive collection
inside the call.

Corvus bytecode supports nested synchronous fixed-arity lambdas and named
functions that capture previously declared lexical bindings. A scoped
named function reserves its own local binding before closure construction,
allowing self-recursion and same-scope reassignment. A capture promotes only the selected
local into a shared cell; sibling/nested closures share assignment and move
state, and captured iteration variables receive a fresh cell each iteration.
Bytecode v2 appends MakeClosure, GetUpvalue, SetUpvalue and RebindLocal
instructions. Capture descriptors are validated binary constants, and
runtime cells are not serialized. Older readers reject the new opcodes.
Forward or ambiguous local captures (including forward mutual recursion),
default/variadic parameters, async functions, and cross-thread invocation
of capturing VM closures remain interpreter-only or explicitly rejected. Spawning a Corvus function is rejected
before creating a worker until an independently owned VM and bytecode chunk
can be transferred. AST async functions and spawn retain their callable and
arguments as explicit GC roots from submission to worker completion;
async wrappers trace their lexical closure, and queued results stay rooted.
Interpreter statement/call boundaries poll safepoints, and channel waits,
sleep, wait-group waits, and mutex acquisition park registered mutators
while blocked.
Native C++ supports named and anonymous lexical closures with default and
variadic arguments. Native forward/ambiguous lexical captures, async
functions, classes and nested structs are explicitly rejected rather than
silently lowered with different semantics.

Corvus supports array spreads (arrays, byte-wise strings, and a scalar as
one element) and map spreads (non-map operands add nothing). Spreads are
expanded in source order, preserving a snapshot before later side effects.
Dynamic map keys convert to strings after their own value evaluation, not
after later entries. The partially built collection stays on the VM stack
as a GC root. Bytecode v2 appends four zero-operand collection-builder
instructions; simple literals retain their existing compact build opcodes.


Destructuring declarations now share the same behavior in AST, Corvus and
C++ AOT. The initializer is evaluated exactly once (including for an empty
pattern), array patterns read items or individual string bytes, map patterns
read raw named entries without receiver binding, and missing items or
nonmatching source kinds bind `nil`. Bindings occur left to right; multiple
occurrences of one name update the same variable, including an existing
captured lexical cell. The VM keeps the original source rooted only during
binding and does not allocate a separate hidden local. Before creating a
capturing lambda, a later destructuring declaration that could shadow a
referenced name is rejected in bytecode rather than silently misbound.

#### Synchronized collection snapshots

`map_merge(left,right)` makes a shallow, independent map snapshot with
right-hand keys overriding duplicates; non-map operands contribute no
entries. `map_delete(map,key)` removes the stringified key in place and
returns the original map (or its non-map argument unchanged). Both share
the same striped container locks as indexing, with one lock for aliased
stripes. The standard `map`, `filter`, `reduce` and `count_if` callbacks
copy the initial array while holding its lock, then release it before
invoking any callback. These are synchronized individual operations,
not transactions over arbitrary user code or deep copies of values.

#### Sort ordering and container display

`sort_arr(array)` sorts a mutable array in place and returns that array.
Numbers precede other values and compare numerically, with NaNs last
among numbers. Other values compare by their string display; mixed
values with identical sort keys retain their relative order. This
defines an order even when mixing numbers and strings, unlike a
comparison that alternates numeric and lexical ordering.
Homogeneous numeric and string arrays sort directly under their
container lock. Mixed sorts snapshot the top-level entries, compute
each display key once, and reject a conflicting top-level change before
committing. Display keys are bounded to a combined 64 MiB. Nested
container display takes one locked snapshot at a time, preserving
cycle detection and using at most 1,048,576 entries in active nested
snapshots. This is not a transaction across a graph of mutable objects.

Array/map truthiness uses the same container lock as mutation. Structural
array/map equality compares flat containers under deadlock-safe paired
locks, and visits nested pairs through per-container snapshots, releasing
locks before descending. A cycle is checked by identity pair, retaining
the established equality rules for NaN, callable values and cyclic
graphs. The traversal retains at most one million distinct identity
pairs and one million active element pairs; it does not provide a
transaction spanning simultaneous mutations of a complete graph.


## Running project tests

`raven test file.rvn` runs an explicit test source in a fresh Raven process. `raven test directory` discovers `*_test.rvn` and `test_*.rvn` files recursively in deterministic path order (no symlink traversal); no argument selects `tests/`. The runner reports file results and returns nonzero if any child fails, including failures caught by the standard testing adapters (`testing`, `testing/test`, and `testing/suite` share per-interpreter counters). An empty or invalid test selection is an error. A plain test script can use `assert(condition,"message")` or throw. Use `test_finish()` when running standard testing adapters outside the runner, to print the totals and fail the process on any recorded failure. For compiler contributors, `raven test --ctest [arguments]` invokes CTest with direct arguments and its actual exit status; no-argument `raven test` falls back to a configured native build if no Raven test files are found.


## Static dependency checks

`raven check file.rvn` checks the entry source without executing it. Add `--imports` to use the normal bounded import resolver, validate all transitive modules, and lint each source with its canonical local filename in diagnostics. Cyclic imports and aliases are deduplicated by the same resolver used for portable/standalone bundles. No paths are added to the serialized bundle; filename provenance exists only in the local check. Missing or invalid imported modules produce a nonzero exit status. `raven vet --imports --strict file.rvn` also treats warnings in imported modules as failures. These are parsing and static lint checks, not full proof of runtime correctness.


### Focused test runs

`raven test --list` lists discovered files in deterministic order without
executing them. Add `--filter text` to list or execute only test files
whose path relative to the selected directory (or explicit filename)
contains that literal, case-sensitive substring. An empty match is an
error. `raven test --fail-fast` stops after the first failing child and
reports remaining files as skipped; it still returns nonzero. The plain,
no-option command alone retains the fallback to an existing native CTest
build when no Raven test source is found.


### Source documentation

`raven doc file.rvn` parses the source without running it and prints a
Markdown index for top-level functions, structs, and classes. Function
signatures retain default expressions (including nested calls, arrays,
and strings), typed parameters, variadic parameters, async markers, and
return type annotations. Consecutive standalone line comments immediately
before a declaration provide its documentation. Nested declarations and
text within comments or literals are not indexed. Invalid source produces
a nonzero status instead of misleading partial documentation.


### Sequence search and joining

`split`, `join`, `contains` and `index_of` preserve byte strings (including
embedded NULs) across the interpreter, VM and native backend. String
search reports byte offsets. Array search compares values structurally;
map containment checks string keys. Primitive array search/join reads
while holding the container lock, without allocating a full copy. Nested
array comparisons and display formatting release the outer lock after
taking a shallow snapshot, avoiding recursively locking the same
container. This provides a coherent outer sequence read; it does not
freeze mutable descendants or establish a global transaction.


### Linear byte and text operations

`string_to_bytes(text)` returns integer byte values 0..255.
`string_from_bytes(array)` requires those exact integers and returns
the original binary string; `bytes_append_text(array,text)` appends
the bytes directly and returns the new array length. Both conversions
and append are limited to one million elements, and the standard
`stdlib/bytes` helpers use these shared implementations. They preserve
embedded NUL, high bytes and UTF-8 bytes without decoding.

`str_repeat(text,n)` and `str_reverse(text)` (also available as
`text_repeat` and `text_reverse`) and `pad_left/pad_right` use linear
byte operations rather than repeated script concatenation. Repetition and
padding accept integer counts/widths in 0..67108864 and reject generated
text larger than 64 MiB. Reversal is byte reversal, not Unicode grapheme
reversal. Padding uses the first byte of the pad string, or a space
if empty, consistent with the existing byte-oriented behavior.


### Collection aggregation

`arr_contains` and `unique` retain the older display-string comparison
semantics (for example, the number 1 and the string "1" are duplicates);
`contains` and `index_of` use structural equality instead. Unique preserves
first-occurrence order and uses a hash set of display keys. It accepts up
to one million entries and at most 64 MiB of distinct display keys.
`flatten` copies one level, not recursively, and limits the resulting
array to one million elements. `sum` adds numeric elements, ignoring
others. `arr_min` and `arr_max` return nil for an empty array and
raise a Raven error for non-numeric elements. These operations synchronize
outer array reads; nested formatting or comparisons do not hold the
outer lock while recursing into child containers.


### Matching and whole-pattern padding

`str_count` counts non-overlapping byte-string matches consistently
whether or not the strings module is imported. `count_occurrences` in
string_utils retains overlapping matches. The shared
`text_count_occurrences(text,needle,overlap)` explicitly selects either
mode. Empty needles produce zero. Prefix and suffix helpers compare
bytes without copying strings. `pad_start` and `pad_end` repeat the full
pad pattern until the requested minimum width is met (the final result
may exceed width by a partial pattern); an empty pattern uses a space.
They use the same bounded linear allocation as other text builders.


### Byte-offset search, buffered text and builders

`text_index_from(text,needle,offset)` searches without copying the
remaining substring and reports a byte offset or -1. Offsets must be
nonnegative exact integers; an offset beyond the source length is an
absent match. `bytes_append_byte(array,value)` validates an integer byte
and observes the one-million-cell bound before appending.

The standard `bufio` line and word scanners now retain the original
string and one current token rather than splitting the entire source.
Line scanners preserve empty lines, trailing empty lines, and the
previous CRLF byte semantics. The word scanner remains space-delimited
with trimmed empty tokens skipped. Scanners retain their last token
after EOF. The standard string builder tracks byte length in constant
time, limits output to 64 MiB / one million chunks, and joins on demand.
Builders are ordinary caller-owned objects; they do not allocate native
handles or require explicit closure.


### Repeated interpreter benchmarks

`raven bench file.rvn --runs N --warmup N --verify-output` measures
monotonic wall time of a fresh interpreter subprocess, including startup,
source reading, parsing, execution, output I/O and shutdown. No memory
measurement is implied. Runs range from 1 to 100, warmups 0 to 20.
`--verify-output` requires at least two measured runs and compares exact
output bytes, failing on a mismatch. The report rejects output larger than 16 MiB per run before reading
its temporary capture file. The normal report prints the first measured output with
min/median/max timings; `--json` reports those values and the output byte
count without mixing program output into the JSON. The program is actually
executed once per warmup and run, so benchmark only repeatable workloads.

Native numeric `pow(base, exponent)` and `hypot(a,b)` accept two
numbers, including fractional/negative exponents and scaled
hypotenuse for very large/small values. They follow host IEEE-style
floating-point math for domain and range results (e.g. NaN/infinity),
not an arbitrary-precision integer operation. The `stdlib/math`
`factorial(n)` accepts only finite integers 0..170; invalid input
throws, and evaluation is iterative and bounded.


The `is` operator treats a bare name as a type spelling and evaluates
other right-hand expressions once to obtain the type name. Primitive
aliases are case-insensitive; declared map/class metadata names and their
superclass spellings are case-sensitive. Source, VM and native backends
share the comparison and read mutable metadata through coherent snapshots.
Bytecode v2 appends the no-operand dynamic type-check opcode 75; all
previous opcode values are unchanged. Legacy v1 rejects this new opcode.


Array concatenation with `+` produces a new shallow array from a
coherent read of both operands (including self-concatenation), without
changing either original. Conversion `array`/`list` from a map snapshots
its key/value pairs before creating separate pair arrays; `dict` from
an array snapshots its outer entries and reads each pair together.
Compound key formatting happens after releasing input container locks.
Nested references remain shared and duplicate converted keys retain the
last value, as before.


Array and map literal spreads copy their input entries shallowly from a
coherent source/target lock pair, preserving left-to-right order for
arrays and last-key-wins behavior for maps. String spread still yields
one byte string per character; non-map map spreads remain ignored.
Property lookup copies the selected callable while locked, then binds
the method after releasing the map lock, as with indexed lookup.
