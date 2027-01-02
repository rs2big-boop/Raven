# Raven Standard Library — Module Reference

This document provides a detailed per-module reference for every package in the Raven standard library. Each module is written in Raven itself and lives under the `stdlib/` directory.

---

## `stdlib/math`

**Import:** `import "stdlib/math";`

Advanced mathematical functions and constants that build on the native math builtins.

### Constants

| Name | Value | Description |
|------|-------|-------------|
| `PI` | `3.141592653589793` | The mathematical constant π |
| `E` | `2.718281828459045` | Euler's number |

### Functions

| Function | Signature | Description |
|----------|-----------|-------------|
| `abs` | `abs(x)` | Absolute value of `x` |
| `max` | `max(a, b)` | Larger of two values |
| `min` | `min(a, b)` | Smaller of two values |
| `pow` | `pow(base, exp)` | Floating-point power; negative and fractional exponents supported |
| `factorial` | `factorial(n)` | Iterative factorial of an integer in 0..170 |
| `clamp` | `clamp(x, lo, hi)` | Clamp `x` to `[lo, hi]` |
| `deg_to_rad` | `deg_to_rad(deg)` | Convert degrees to radians |
| `rad_to_deg` | `rad_to_deg(rad)` | Convert radians to degrees |
| `hypot` | `hypot(a, b)` | Scaled hypotenuse, avoiding intermediate square overflow/underflow |
| `sum` | `sum(arr)` | Sum of all elements in an array |
| `mean` | `mean(arr)` | Arithmetic mean of an array |
| `variance` | `variance(arr)` | Population variance of an array |
| `std_dev` | `std_dev(arr)` | Standard deviation of an array |

### Example

```raven
import "stdlib/math";

print(PI);                         // 3.141592653589793
print(factorial(6));               // 720
print(clamp(150, 0, 100));         // 100
print(deg_to_rad(180));            // 3.141592653589793

let data = [2, 4, 4, 4, 5, 5, 7, 9];
print(mean(data));                 // 5
print(std_dev(data));              // approximately 2
```

---

## `stdlib/strings`

**Import:** `import "stdlib/strings";`

String manipulation utilities inspired by Go's `strings` package.

### Functions

| Function | Signature | Description |
|----------|-----------|-------------|
| `str_repeat` | `str_repeat(s, n)` | Repeat `s` exactly `n` times |
| `str_contains` | `str_contains(s, substr)` | Returns `true` if `s` contains `substr` |
| `str_has_prefix` | `str_has_prefix(s, prefix)` | Returns `true` if `s` starts with `prefix` |
| `str_has_suffix` | `str_has_suffix(s, suffix)` | Returns `true` if `s` ends with `suffix` |
| `str_count` | `str_count(s, substr)` | Count non-overlapping occurrences of `substr` in `s` |
| `str_index` | `str_index(s, substr)` | Index of first occurrence of `substr`, or `-1` |
| `str_to_lower` | `str_to_lower(s)` | Lowercase version of `s` |
| `str_to_upper` | `str_to_upper(s)` | Uppercase version of `s` |
| `str_trim` | `str_trim(s)` | Strip leading/trailing whitespace |
| `str_replace` | `str_replace(s, old, new)` | Replace first occurrence of `old` with `new` |
| `str_split` | `str_split(s, sep)` | Split `s` on separator, returns array |
| `str_join` | `str_join(arr, sep)` | Join array elements with separator |
| `str_lines` | `str_lines(s)` | Split `s` into lines (`"\n"` separator) |
| `str_words` | `str_words(s)` | Split `s` on ASCII whitespace, omit empty words |
| `str_lines_universal` | `str_lines_universal(s)` | Split CRLF, LF or CR, preserving empty and final lines |
| `str_title` | `str_title(s)` | Legacy byte title-case: capitalize first byte of space-separated words; collapse literal spaces, preserve other bytes |
| `str_pad_left` | `str_pad_left(s, width, ch)` | Left-pad `s` to `width` with character `ch` |
| `str_pad_right` | `str_pad_right(s, width, ch)` | Right-pad `s` to `width` with character `ch` |
| `str_reverse` | `str_reverse(s)` | Reverse the characters of `s` |

### Example

```raven
import "stdlib/strings";

print(str_title("hello world"));     // Hello World
print(str_repeat("ab", 3));          // ababab
print(str_pad_left("42", 6, "0"));   // 000042
print(str_words("  foo   bar  "));   // ["foo", "bar"]
print(str_reverse("raven"));         // nevar
```

---

## `stdlib/collections`

**Import:** `import "stdlib/collections";`

Classic data structure implementations: Stack, Queue, and Set — all backed by Raven arrays and maps and returned as closured objects.

### Functions

| Function | Signature | Description |
|----------|-----------|-------------|
| `create_stack` | `create_stack()` | Create a new Stack object |
| `create_queue` | `create_queue()` | Create a new Queue object |
| `create_set` | `create_set()` | Create a new Set object |

### Stack Interface

| Method | Description |
|--------|-------------|
| `.push(val)` | Push a value onto the stack |
| `.pop()` | Remove and return the top value |
| `.peek()` | Return the top value without removing |
| `.size()` | Number of elements |
| `.is_empty()` | Returns `true` if empty |
| `.to_array()` | Returns underlying array |

### Queue Interface

| Method | Description |
|--------|-------------|
| `.enqueue(val)` | Enqueue a value at the back |
| `.dequeue()` | Dequeue and return the front value |
| `.peek()` | Return the front value without removing |
| `.size()` | Number of elements |
| `.is_empty()` | Returns `true` if empty |
| `.to_array()` | Returns underlying array |

### Set Interface

| Method | Description |
|--------|-------------|
| `.add(val)` | Add a value (keys are stringified) |
| `.has(val)` | Check membership |
| `.remove(val)` | Remove a value |
| `.size()` | Number of distinct elements |
| `.to_array()` | Return all elements as an array |

### Example

```raven
import "stdlib/collections";

let s = create_stack();
s.push(10);
s.push(20);
s.push(30);
print(s.pop());    // 30
print(s.peek());   // 20

let q = create_queue();
q.enqueue("a");
q.enqueue("b");
print(q.dequeue()); // a

let set = create_set();
set.add("x");
set.add("y");
set.add("x");
print(set.size());  // 2
```

---

## `stdlib/iter`

**Import:** `import "stdlib/iter";`

Iterator and sequence utilities for working with arrays. Depends on `stdlib/math`.

### Functions

| Function | Signature | Description |
|----------|-----------|-------------|
| `zip` | `zip(a, b)` | Zip two arrays into an array of `[a[i], b[i]]` pairs |
| `take` | `take(arr, count)` | Take the first `count` elements |
| `drop` | `drop(arr, count)` | Drop the first `count` elements |
| `chunk` | `chunk(arr, size)` | Split array into chunks of `size` |
| `flatten` | `flatten(matrix)` | Flatten one level of nested arrays |
| `any` | `any(arr, pred)` | Returns `true` if any element satisfies predicate |
| `all` | `all(arr, pred)` | Returns `true` if all elements satisfy predicate |
| `find` | `find(arr, pred)` | Return first element satisfying predicate, or `nil` |
| `reversed` | `reversed(arr)` | Return a reversed copy of the array |

### Example

```raven
import "stdlib/iter";

let pairs = zip([1, 2, 3], ["a", "b", "c"]);
// [[1, "a"], [2, "b"], [3, "c"]]

let chunks = chunk([1, 2, 3, 4, 5], 2);
// [[1, 2], [3, 4], [5]]

print(any([1, 2, 3], fn(x) { return x > 2; }));  // true
print(all([2, 4, 6], fn(x) { return x % 2 == 0; }));  // true

let first_even = find([1, 3, 4, 5], fn(x) { return x % 2 == 0; });
print(first_even);  // 4
```

---

## `stdlib/sort`

**Import:** `import "stdlib/sort";`

Sorting algorithms and array aggregation utilities.

### Functions

| Function | Signature | Description |
|----------|-----------|-------------|
| `bubble_sort` | `bubble_sort(arr)` | In-place bubble sort, returns sorted array |
| `insertion_sort` | `insertion_sort(arr)` | In-place insertion sort, returns sorted array |
| `min_of_arr` | `min_of_arr(arr)` | Minimum element of an array (or `nil` if empty) |
| `max_of_arr` | `max_of_arr(arr)` | Maximum element of an array (or `nil` if empty) |

### Example

```raven
import "stdlib/sort";

let nums = [5, 2, 8, 1, 9, 3];
bubble_sort(nums);
print(nums);          // [1, 2, 3, 5, 8, 9]

print(min_of_arr([3, 1, 4, 1, 5]));   // 1
print(max_of_arr([3, 1, 4, 1, 5]));   // 5
```

---

## `stdlib/errors`

**Import:** `import "stdlib/errors";`

Error creation and manipulation utilities, inspired by Go's `errors` package. Errors are represented as maps with `"message"` and `"is_error"` keys.

### Functions

| Function | Signature | Description |
|----------|-----------|-------------|
| `new_error` | `new_error(msg)` | Create a new error map from a message |
| `error_message` | `error_message(err)` | Extract the message string from an error |
| `is_error_val` | `is_error_val(err)` | Returns `true` if the value is an error map |
| `wrap_error` | `wrap_error(err, prefix)` | Wrap an existing error with an additional context prefix |

### Example

```raven
import "stdlib/errors";

fn divide(a, b) {
    if (b == 0) {
        return new_error("division by zero");
    }
    return a / b;
}

let result = divide(10, 0);
if (is_error_val(result)) {
    print("Error: " + error_message(result));
}

let wrapped = wrap_error(result, "math operation failed");
print(error_message(wrapped));
// "math operation failed: division by zero"
```

---

## `stdlib/testing`

**Import:** `import "stdlib/testing";`

A lightweight unit testing framework with suite grouping and assertion utilities, inspired by popular test libraries.

### Functions

| Function | Signature | Description |
|----------|-----------|-------------|
| `describe` | `describe(name, fn)` | Define a test suite |
| `test` | `test(name, fn)` | Define an individual test case |
| `expect_eq` | `expect_eq(actual, expected)` | Assert `actual == expected` (throws on failure) |
| `expect_true` | `expect_true(cond)` | Assert condition is `true` |
| `expect_false` | `expect_false(cond)` | Assert condition is `false` |
| `assert_equal` | `assert_equal(expected, actual)` | Alias for `expect_eq` (testify style) |
| `assert_not_equal` | `assert_not_equal(a, b)` | Assert `a != b` |
| `assert_true` | `assert_true(cond)` | Assert truthy |
| `assert_false` | `assert_false(cond)` | Assert falsy |
| `assert_nil` | `assert_nil(val)` | Assert value is `nil` |
| `assert_not_nil` | `assert_not_nil(val)` | Assert value is not `nil` |
| `assert_contains` | `assert_contains(container, elem)` | Assert `container` contains `elem` |

### Example

```raven
import "stdlib/testing";

describe("Math tests", fn() {
    test("addition", fn() {
        expect_eq(2 + 2, 4);
    });

    test("string contains", fn() {
        assert_contains("hello world", "world");
    });

    test("nil check", fn() {
        let x = nil;
        assert_nil(x);
    });
});
```

---

## `stdlib/flag`

**Import:** `import "stdlib/flag";`

Command-line flag parsing, inspired by Go's `flag` package. Supports `--name=value`, `--name` (boolean), and `-name` (short boolean flags).

### Functions

| Function | Signature | Description |
|----------|-----------|-------------|
| `flag_parse` | `flag_parse(args_list)` | Parse an array of argument strings into `{flags, args}` |
| `flag_string` | `flag_string(parsed, name, default)` | Get a string flag value, with a default |
| `flag_bool` | `flag_bool(parsed, name, default)` | Get a boolean flag value, with a default |
| `flag_int` | `flag_int(parsed, name, default)` | Get an integer flag value, with a default |

### Example

```raven
import "stdlib/flag";

let args = ["--output=report.txt", "--verbose", "input.csv"];
let parsed = flag_parse(args);

let output  = flag_string(parsed, "output", "out.txt");   // "report.txt"
let verbose = flag_bool(parsed, "verbose", false);         // true
let port    = flag_int(parsed, "port", 8080);             // 8080
let files   = parsed["args"];                              // ["input.csv"]

print(output);   // report.txt
print(verbose);  // true
```

---

## `stdlib/log`

**Import:** `import "stdlib/log";`

Structured leveled logging, inspired by Go's `log/slog` package. Default log level is `INFO (1)`.

### Log Levels

| Level | Value | Constant |
|-------|-------|----------|
| DEBUG | 0 | Verbose diagnostics |
| INFO  | 1 | Normal operational messages (default) |
| WARN  | 2 | Warnings |
| ERROR | 3 | Errors written to stderr |

### Functions

| Function | Signature | Description |
|----------|-----------|-------------|
| `set_log_level` | `set_log_level(level)` | Set the minimum log level (0–3) |
| `log_debug` | `log_debug(msg)` | Log at DEBUG level |
| `log_info` | `log_info(msg)` | Log at INFO level |
| `log_warn` | `log_warn(msg)` | Log at WARN level |
| `log_error` | `log_error(msg)` | Log at ERROR level (stderr) |
| `log_fatal` | `log_fatal(msg)` | Log at FATAL level (stderr) then `panic` |

### Example

```raven
import "stdlib/log";

set_log_level(0);  // enable DEBUG

log_debug("starting application");
log_info("server listening on :8080");
log_warn("disk usage above 80%");
log_error("failed to open config file");
```

---

## `stdlib/time`

**Import:** `import "stdlib/time";`

Time and duration utilities, inspired by Go's `time` package.

### Functions

| Function | Signature | Description |
|----------|-----------|-------------|
| `now_ms` | `now_ms()` | Current Unix time in milliseconds |
| `now_unix` | `now_unix()` | Current Unix time in seconds |
| `sleep_duration_ms` | `sleep_duration_ms(ms)` | Sleep for `ms` milliseconds |
| `sleep_seconds` | `sleep_seconds(secs)` | Sleep for `secs` seconds |
| `since_ms` | `since_ms(start_ms)` | Elapsed epoch-clock milliseconds (uses `now_ms()`; wall-clock changes can affect it) |
| `monotonic_ms` | `monotonic_ms()` | Monotonic milliseconds with an unspecified origin; not a Unix timestamp |
| `monotonic_since_ms` | `monotonic_since_ms(start_ms)` | Elapsed milliseconds since a `monotonic_ms()` reading |
| `create_stopwatch` | `create_stopwatch()` | Start a monotonic stopwatch with pause/resume/reset |
| `create_stopwatch_with_clock` | `create_stopwatch_with_clock(clock_fn)` | Start a stopwatch with a custom clock for simulation/testing |
| `format_duration` | `format_duration(ms)` | Format milliseconds as `"Xms"`, `"Xs"`, or `"XmYs"` |

### Example

```raven
import "stdlib/time";

let start = now_ms();
sleep_seconds(1);
let elapsed = since_ms(start);
print(format_duration(elapsed));  // "1s" (approximately)

print(now_unix());  // e.g. 1730000000
```

Prefer the monotonic clock for frame timing, profiling and elapsed durations:
```raven
import "stdlib/time";

let watch = create_stopwatch();
sleep_duration_ms(20);
watch.pause();
print(watch.elapsed_ms());  // elapsed running milliseconds
watch.resume();
watch.reset();              // clear elapsed time; state remains running
```

The stopwatch starts running. `pause()` and `resume()` return true when
they change state and false if already paused/running. `elapsed_ms()`
excludes paused time, and `reset()` clears elapsed while preserving state.
`is_running()` reports that state. `monotonic_ms()` and stopwatch
durations use floating-point milliseconds; resolution depends on the host
monotonic clock, not the number of decimal digits displayed. A custom
`clock_fn` passed to `create_stopwatch_with_clock` supplies deterministic
milliseconds (finite numeric values within ±2^53−1), with
backward readings clamped to the last accepted time. Invalid readings
raise an error without advancing the stopwatch. This stopwatch is
synchronous, not a shared thread-safe timer.

---

## `stdlib/path`

**Import:** `import "stdlib/path";`

Filesystem path manipulation utilities, inspired by Go's `path/filepath` package.

### Functions

| Function | Signature | Description |
|----------|-----------|-------------|
| `path_join` | `path_join(parts)` | Join an array of path segments with `/` |
| `path_base` | `path_base(p)` | Return the last component of a path |
| `path_dir` | `path_dir(p)` | Return the directory portion of a path |
| `path_ext` | `path_ext(p)` | Return the file extension (including `.`) |
| `path_is_abs` | `path_is_abs(p)` | Returns `true` if path is absolute |

### Example

```raven
import "stdlib/path";

print(path_join(["home", "user", "file.txt"]));  // home/user/file.txt
print(path_base("/home/user/file.txt"));          // file.txt
print(path_dir("/home/user/file.txt"));           // /home/user
print(path_ext("report.pdf"));                    // .pdf
print(path_is_abs("/etc/hosts"));                 // true
print(path_is_abs("relative/path"));              // false
```

---

## `stdlib/context`

**Import:** `import "stdlib/context";`

Context objects for cancellation, deadlines, and request-scoped value propagation, inspired by Go's `context` package.

### Functions

| Function | Signature | Description |
|----------|-----------|-------------|
| `create_context` | `create_context()` | Create a new cancellable context object |

### Context Object Interface

| Method | Signature | Description |
|--------|-----------|-------------|
| `cancel` | `ctx.cancel()` | Cancel the context |
| `is_done` | `ctx.is_done()` | Returns `true` if cancelled or deadline exceeded |
| `set_deadline_ms` | `ctx.set_deadline_ms(ms)` | Set a deadline `ms` milliseconds from now |
| `set_value` | `ctx.set_value(k, v)` | Store a key-value pair in the context |
| `get_value` | `ctx.get_value(k)` | Retrieve a stored value by key |

### Example

```raven
import "stdlib/context";

let ctx = create_context();
ctx.set_value("user_id", 42);
ctx.set_deadline_ms(5000);  // 5 second timeout

// later...
if (ctx.is_done()) {
    print("context expired");
} else {
    let uid = ctx.get_value("user_id");
    print("processing request for user " + str(uid));
}

ctx.cancel();
print(ctx.is_done());  // true
```

---

## `stdlib/validate`

**Import:** `import "stdlib/validate";`

Data validation utilities for strings, numbers, and structured map schemas.

### Functions

| Function | Signature | Description |
|----------|-----------|-------------|
| `validate_string` | `validate_string(val, opts)` | Validate a string against `min_len`, `max_len`, `pattern` options |
| `validate_number` | `validate_number(val, opts)` | Validate a number against `min`, `max` options |
| `validate_schema` | `validate_schema(data, schema)` | Validate a map against a schema definition |

### Schema Format

Each key in the schema map is a field name; its value is a rule map with:

| Key | Type | Description |
|-----|------|-------------|
| `"required"` | bool | Field must be present |
| `"type"` | string | Expected type: `"string"`, `"number"`, `"bool"`, etc. |
| `"min_len"` | number | Minimum string length |
| `"max_len"` | number | Maximum string length |
| `"min"` | number | Minimum numeric value |
| `"max"` | number | Maximum numeric value |
| `"pattern"` | string | Regex pattern the string must match |

### Example

```raven
import "stdlib/validate";

let schema = {
    "name":  {"required": true, "type": "string", "min_len": 2},
    "age":   {"required": true, "type": "number", "min": 0, "max": 150},
    "email": {"required": false, "type": "string"}
};

let data = {"name": "A", "age": 25};

let errors = validate_schema(data, schema);
// ["name: string too short (min 2)"]

let str_err = validate_string("hi", {"min_len": 5});
// "string too short (min 5)"
```

---

## See Also

- [Standard Library Overview](overview.md)
- [Language Specification](../language/specification.md)
- [Architecture Overview](../architecture.md)


### Modular queue, deque and sequence bounds

The closure-based `stdlib/collections/queue` and
`stdlib/collections/deque` modules use private amortized constant-time
end operations; the deque's `to_array()` is an independent ordered
snapshot. A stored `nil` is valid; use `is_empty()` to distinguish it
from an empty pop. The older `stdlib/collections` public `items` API is
unchanged.

`slices_take`, `slices_drop`, and the corresponding `stdlib/iter`
functions accept arrays and nonnegative exact integer counts; counts over
the input length clamp to its length. `slices_chunk` and `chunk` require
a positive exact integer size and throw for zero, negative, noninteger
or out-of-range inputs rather than looping indefinitely.


`arr_unique(array)` and `slices_unique(array)` return a shallow array
of first occurrences in input order, using Raven equality instead of
display text. Numeric, string, boolean and nil values are distinct
categories; signed zeros compare equal, and NaNs/callables stay distinct
because they do not compare equal. Arrays and maps use structural equality
(including cycles); this slower path is bounded to four million top-level
comparisons. Inputs are limited to one million slots and are not mutated.

The modular `stdlib/collections/bit_set` stores sparse 32-bit words,
not one map entry per bit. `create_bit_set(initial_size=64)` accepts a
nonnegative exact integer size hint without allocating up to it. Indices
are nonnegative exact integers through 2^53-1. Counts are maintained
incrementally; `word_count()` reports allocated nonzero words, and
clearing the last bit releases its word. `to_array()` returns indices in
ascending order. Invalid indices throw rather than creating hidden keys.

The modular `create_ring_buffer(capacity)` requires an exact integer
capacity of 1..1000000. It allocates storage lazily, grows only as elements
are written, and releases storage on empty/clear. `storage_slots()`
reports currently allocated logical slots. A push into a full ring
still overwrites the oldest element and returns false. Stored nil values,
ordered snapshots, and FIFO pops retain their previous meanings.

The modular `new_set()` and `unique_make()` use typed scalar keys,
not ambiguous display text. Strings such as "1", "true", and "nil" do
not collide with their numeric, boolean, or nil counterparts. Signed
zero is one key, and exact finite numeric precision is preserved.
Mutable containers, callables and NaN are rejected as unstable hash or
interning keys; use `arr_unique` for structural array/map deduplication.
The older public `stdlib/collections` set is unchanged.

`create_lru_cache(capacity)` in `stdlib/cache` uses a map and private
recency-linked keys so normal get, update, insert, eviction and deletion
are amortized constant-time with respect to cache size. String keys are
required; capacity is an integer 0..1000000, and zero never retains values.
`has` does not affect recency, while `get` and `set` do. `keys()`
returns a new LRU-to-MRU ordered array, not the cache's mutable internals.
A stored nil is distinguishable from an absent key via `has`.

`create_ttl_cache(seconds,clock_fn=nil)` uses monotonic elapsed time by
default, in actual seconds rather than the former millisecond mismatch, and expires at the exact boundary (within clock precision).
An optional clock callback enables deterministic tests; backward clock
readings are clamped to the last observation. Expiration-ordered key
links prune only the expired prefix, replacements do not accumulate stale
records, and all get/has/set/delete/size operations prune expired entries.
The cache accepts string keys, finite TTL 0..1e9 seconds, and up to one
million live entries. A zero-second cache retains nothing; nil is a valid
stored value distinguished by has. `prune()` returns the removal count.

The modular `stdlib/collections/priority_queue` is a stable min-heap:
equal numeric priorities pop in insertion order. It uses compact
entries, supports negative and fractional finite priorities and stored
nil, rejects nonnumeric/nonfinite priorities, and bounds storage at one
million entries. The sequence resets on drain/clear. Push/pop remain
O(log n); the older public collection priority queue is unchanged.

### Synchronous event subscriptions

`stdlib/event` retains `on(event, callback)`, `emit(event, data)`,
`off(event)` and `listener_count(event)`. Both `on` and the new
`once(event, callback)` return a unique numeric subscription ID. Use
`unsubscribe(event, id)` to remove that specific registration (returns
a boolean). A once-listener is removed before invoking it, even if it
throws. Listeners run in registration order; removal takes effect
immediately, and additions are visible only to a later or nested
emission. Exceptions propagate to the emitter's caller. Inactive
callbacks are released promptly and listener storage is compacted
amortized as needed. This module is synchronous; it is not a
thread-safe asynchronous message queue.

The modular `stdlib/collections/binary_search_tree` is an AVL ordered
set with logarithmic insertion, removal, membership and bound queries even
for sorted input. It accepts homogeneous finite numeric keys or strings,
ignores duplicates, and rejects incompatible insertions. `height()`
reports the current tree height, `lower_bound(value)` finds the first
key greater than or equal to the requested value, and
`upper_bound(value)` finds the first strictly greater key (nil if no
key matches). `in_order()` returns a sorted snapshot using an iterative
traversal. `remove(value)` returns true for a present key and false for an
absent or incompatible key (without changing the tree). Removing the last
key resets the key type, as does `clear()`. Up to one million unique keys
are accepted. The older public tree in `stdlib/collections` is unchanged.

The modular `stdlib/collections/trie` is a bounded byte-string prefix
index. `prefix_count(prefix)` returns the number of stored words
below that prefix, `remove(word)` returns whether a word was removed
and prunes empty branches, and `clear()` resets the index.
`words_with_prefix(prefix,limit=100000)` returns deterministic
lexicographically ordered byte strings, including exact UTF-8 text;
use the optional limit for autocomplete. Enumeration uses an explicit
stack rather than recursive calls. Empty words are supported and
duplicates are ignored. Words/prefixes are limited to 4096 bytes,
the index to 100,000 distinct words and 262,144 nodes. Invalid input
is rejected before mutating the index. The older public trie is unchanged.

The modular `stdlib/collections/linked_list` uses compact private
doubly-linked nodes and walks from the nearest end for indexed access.
`insert_at(index,value)` returns true on a valid insertion (including
at size, false for an invalid index); `remove_at(index)` returns the
removed value or nil. Fractional, nonnumeric and out-of-range indices
are rejected consistently. End operations remain O(1), indexed
operations O(min(index,size-index)), and snapshots O(n).
Removed nodes have both links severed; `clear()` explicitly breaks
the obsolete chain rather than relying on cycle collection. The
list is bounded at one million elements. The older public linked
list is unchanged.

### Deferred synchronous callbacks

Import `stdlib/promise`. `create_deferred()` produces an object with
`promise`, `resolve(value)`, and `reject(reason)`; settlement succeeds
exactly once. `create_promise(executor)`, `promise_resolve(value)` and
`promise_reject(reason)` retain the existing entry points. Observe
fulfillment with `p.then(fn(value){...})`, rejection with
`p.on_reject(fn(reason){...})` or `p["catch"](...)` (catch is a keyword),
and either state with `p.on_settled(fn(state,value){...})`. These return
the same promise, preserving the observer API; `p.map(transform)`
returns a separate promise, mapping fulfilled values and propagating
rejections. The transform is not automatically flattened if it returns
another promise. State/value queries remain synchronous. Pending handlers
are released on settlement and invoked once in registration order;
late observers run immediately, including nested registrations. All
applicable queued observers run even if one throws, after which the
first exception propagates to the settling caller. `pending_callbacks()`
reports queued observer count (bounded at 100,000). This is not an
asynchronous event loop, a scheduler, or a thread-safe concurrency
primitive.

The Go-style `stdlib/container/list` module now reuses the modular
deque. Front/back operations are amortized O(1), `len()` remains
available, and `to_array()` returns an independent shallow snapshot
rather than exposing mutable internal storage. It also exposes the
deque's `peek_front`, `peek_back`, `is_empty` and `clear`.

`stdlib/container/ring` uses sparse slots; a ring may have up to one
million logical positions without allocating a million nil values.
`position()`, `advance(safe_integer_offset)`, `allocated_slots()`
and `clear()` supplement the original value/next/prev/len APIs. A
zero-length ring remains a no-op. Setting a slot to nil releases its
entry; invalid sizes/offsets are rejected.

The `stdlib/hash/crc32` and `stdlib/hash/adler32` modules use native
linear-time IEEE CRC32 and Adler-32 implementations on exact byte
strings (including NUL and bytes above 127). They return unsigned
32-bit numeric checksums, which fit exactly in Raven numbers.
The direct builtins are `crc32_ieee` and `adler32_bytes`. Neither
checksum is a cryptographic hash or authentication mechanism.
The `stdlib/http/router` exact registry exposes `lookup(method,path)`
and the bracket alias `router["match"](method,path)` because
`match` is a keyword. Method and path are separate keys. It performs
no I/O and is not a full HTTP server or parameter router.

The `stdlib/compress/gzip` helpers preserve their base64-encoded
gzip interface, now using an optional in-process native zlib codec
rather than shell commands or shared temporary files.
`gzip_available()` reports whether public zlib headers were present
when building Raven and the compatible runtime can be loaded.
`gzip_compress_bytes(input,level)` returns raw gzip bytes (level
-1..9); `gzip_decompress_bytes(input,limit)` accepts one gzip member
and enforces the explicit output limit (0..64 MiB). Both bound
input/output and reject invalid streams without returning partial data.
The base64 wrapper is subject to the existing 64 MiB binary codec bound.
The optional runtime follows `RAVEN_ZLIB_LIBRARY` and the native
library permission in sandboxed interpreters. No shell or file
access is needed.

`write_file_atomic(path,bytes)` (helper `stdlib/io.write_all_atomic`)
writes to an adjacent owner-only staging directory on POSIX, then
replaces a regular file with the completed data. Returns false for
failure; an unsuccessful staged write does not truncate the old
file. Supports empty and binary data up to 64 MiB, rejects symlink
destinations, and respects the filesystem-write sandbox permission.
On POSIX new files receive owner read/write mode, while replacing a
regular file preserves ordinary permission bits (not special bits).
Concurrent independent writers are not locked; the last successful
replacement wins. This is same-volume transactional replacement, not
a power-loss/fsync guarantee or a sandbox against untrusted local
changes to the parent directory.

`read_file_bounded(path,limit)` (helper `stdlib/io.read_all_bounded`)
returns exact bytes from a regular file up to the requested limit
(0..64 MiB), or nil on missing, oversized, non-regular or unreadable
input. An empty file is an empty string, distinct from nil. It rejects
symlinks at the file itself, checks the size hint before allocation,
and reads no more than the limit plus one lookahead byte. It is intended
for application-owned data, not a filesystem security sandbox against
concurrent untrusted path changes. The older `read_file` semantics are
unchanged.

### Versioned game and app save state

Run the self-checking, import-free example with either execution route:

```sh
raven run examples/projects/06_game_save.rvn
raven --vm examples/projects/06_game_save.rvn
```

It migrates a version-1 JSON document into a fresh version-2 player state,
validates field types/ranges and inventory size, then serializes and
restores it with `to_json` and `parse_json`. JSON object key order is
not canonical; compare parsed data for round-trip equality. A schema error returns nil
without replacing live state. Malformed JSON raises a runtime error; an
application using the interpreter can catch it and retain current state.
Only commit a loaded candidate after parsing and validation succeed.

For a disk round trip, set `RAVEN_SAVE_DEMO_FILE` to a **new, disposable
path in an application-owned directory** (for example, on POSIX:
`RAVEN_SAVE_DEMO_FILE="./demo-save.json" raven run examples/projects/06_game_save.rvn`).
The demo refuses an existing path, writes a valid save, atomically
replaces it, checks that an invalid candidate cannot overwrite it,
and reloads using a 4096-byte limit. It leaves the new file for
inspection; without the variable it performs no file operations.
Use a different unused path for each run. Atomic replacement is not an
exclusive-create mechanism, power-loss durability guarantee, or
concurrent-writer lock.

`arr_sorted_by(array,key_fn,descending)` (helpers
`stdlib/sort.sort_by_key` and `stdlib/slices.slices_sorted_by`, descending
defaults to false) returns a new shallow array with stable ties.
The key function is invoked exactly once per initial array slot;
keys must be finite numbers or strings, with numbers preceding strings
in ascending order. Descending reverses key order without reversing
equal-key input order. Callback exceptions and invalid keys propagate;
the original array is not sorted or locked during callbacks.
A callback may deliberately mutate the original array, but the sorting
input is its initial shallow snapshot. The operation caps inputs at
one million slots and total string-key bytes at 64 MiB.

`stdlib/slices` provides `slices_lower_bound(array,key)`,
`slices_upper_bound(array,key)`, `slices_equal_range(array,key)` and
`slices_binary_search(array,key)` on ascending homogeneous arrays of
finite numbers or strings. Bounds return insertion indices (including
array length); equal range is half-open, and binary search returns
the first matching index or -1. Empty and duplicate data are handled.
Search uses the native bound operation under one shared-array lock, including both bounds of an equal-range query. It takes O(log n) comparisons; the caller is responsible for
the array's sorted/homogeneous precondition. Encountered invalid keys
are rejected, not silently converted.

The legacy singular `stdlib/string.repeat` now uses the bounded
linear-time native repeat; its valid input/output behavior and
whole-padding-pattern semantics remain. `text_split_words(s)` and
`text_split_lines(s)` are native byte-preserving scanners (ASCII
whitespace words and universal line breaks respectively). Both cap
input at 64 MiB and output at one million parts; they preserve UTF-8
bytes but do not claim Unicode word-boundary segmentation. The older
`str_lines(s)` remains LF-only.

### Legacy collections and map helpers

`create_set()` retains historical string-coerced keys. Its
`remove(value)` now deletes the entry completely: membership,
size and enumeration agree after removal. For typed immutable scalar
keys use `stdlib/collections/set` and `new_set()`.

`stdlib/maps`'s `map_copy(map)` returns a shallow snapshot using
one native locked copy; nested values remain shared, but adding or
removing top-level entries from either map does not affect the other.
Nil-valued entries are retained and iteration order is unspecified.

`arr_zip(a,b)` creates shallow two-element pair arrays up to the
shorter length, capped at one million pairs. The two source arrays
are captured together under their container locks (including aliasing);
output pair allocations happen after releasing source locks. Each
pair is independently editable; nested referenced values remain
shared. The `zip` and `slices_zip` array routes use this native
implementation. Native `arr_flatten_one(array)` flattens one level
(with one-million-slot limit); modular flatten, reverse, contains and
index routes use native array operations, retaining nonarray fallback
behavior. The explicit name keeps module `flatten` from shadowing
its native implementation.

`arr_chunk(array,size)`, `slices_chunk` and `chunk` now capture one
coherent shallow snapshot, then split it into independently editable
arrays after releasing the source lock. Size must be a finite positive
safe integer (up to 2^53−1); the final chunk may be shorter; empty input
returns an empty array. Input is bounded to one million slots. Nested
reference values remain shared. Bulk operations poll safepoints as
output batches are allocated.

`stdlib/math` mean, population variance and standard deviation use a
coherent native numeric-array read with scale normalization and
compensated summation. Empty input yields zero statistics; nonnumeric
or nonfinite elements are rejected. The new `statistics(array)`
returns `[mean, variance, standard_deviation]` in one grouped
operation. Scaling prevents intermediate square overflow, so a finite
standard deviation can be produced even when the true variance
overflows the double range (variance then returns infinity). Very
small variance may underflow while standard deviation stays nonzero.
Results retain floating-point rounding, not arbitrary precision.

`stdlib/math` includes `lerp(a,b,t)` for linear interpolation
(or extrapolation), `inverse_lerp(a,b,x)` for the unclamped
normalized position of x, and `smoothstep(a,b,x)` for the
clamped cubic easing curve. All three require finite numbers.
Inverse interpolation and smoothstep reject equal endpoints;
reversed ranges are supported. The implementation avoids false
overflow on very large spans; a genuinely overflowing extrapolation
may still return infinity. Direct builtins have `math_` prefixes.

`stdlib/math` `quantiles(array,positions)` returns results in
requested order using linear R7 interpolation of sorted ranks;
positions must be finite numbers in [0,1]. `quantile(array,p)`
returns one result and `median(array)` is its 0.5 specialization.
One native coherent numeric snapshot is sorted once for all requested
positions; the source arrays are not modified. The limits are one
million finite samples and 4096 positions. An empty sample supplies
nil for every requested position; an empty position array returns
an empty array. Nonfinite or nonnumeric values are rejected.

### UTF-8 scalar operations

`stdlib/unicode` now provides genuine UTF-8 scalar operations:
`unicode_code_point(ch)` requires exactly one valid scalar;
`unicode_from_code(cp)` encodes a finite integer scalar from
U+0000 to U+10FFFF excluding surrogates. `unicode_is_valid(s)`
checks strict UTF-8; `unicode_length(s)` counts scalar values
(not bytes or grapheme clusters); `unicode_code_points(s)` and
`unicode_from_code_points(array)` convert whole strings with a
one-million-scalar limit. `unicode_reverse(s)` reverses scalar
order without corrupting UTF-8 (not grapheme order; cap 64 MiB).
Invalid UTF-8 throws except in the validator, which returns false.
NUL, controls and noncharacters are legitimate scalar values;
GUI single-line rules are separate. Legacy byte `char` and
`char_code`, and global byte-oriented classification/case helpers
retain their existing semantics. The module's scalar classification
uses Unicode 15.0.0 general categories: letter (L*), decimal digit
(Nd), uppercase/lowercase letter (Lu/Ll), and Unicode White_Space.
Predicates require exactly one valid scalar (other values return
false). Module `unicode_to_upper` and `unicode_to_lower` use
Unicode 15.0.0 default full mappings (including multi-scalar
expansions and contextual Greek final sigma), without locale-specific
Turkish/Lithuanian casing or normalization. Inputs must be valid
UTF-8; input/output are capped at 64 MiB. Global legacy byte
case helpers remain unchanged. Generated category and mapping
tables use the checked-in Unicode data license and are independent
of the GUI's grapheme database version.

`unicode_nfc(s)` and `unicode_nfd(s)` provide Unicode 15.0.0
canonical composition and decomposition, including stable combining
class ordering, canonical composition blocking and algorithmic
Hangul. They require valid UTF-8 and limit the decomposed sequence
to one million scalars (ASCII uses a fast path).
`unicode_nfkc(s)` and `unicode_nfkd(s)` add Unicode15.0
compatibility forms (for example fullwidth Latin, ligatures or
circled digits). The same strict UTF-8 and one-million decomposed
scalar limit apply. Compatibility normalization can lose
presentation-specific distinctions; use it explicitly.
`unicode_casefold(s)` provides default full, locale-independent
Unicode15.0 case folding for caseless comparisons (including
multi-scalar mappings, 64 MiB cap). It is not the combined
NFKC_Casefold property. None of these change ordinary byte-string
equality automatically.

`unicode_grapheme_count(s)`, `unicode_graphemes(s)` and
`unicode_grapheme_reverse(s)` reuse the Unicode 17.0 default
extended grapheme cluster scanner (UAX #29) already used by the UI.
Count scans without allocating a boundary list. Split and reverse
accept at most one million clusters; all accept ≤64 MiB strict UTF-8.
CRLF, combining marks, emoji ZWJ, regional indicators and Indic
conjuncts follow that scanner. Reverse reorders the original cluster
byte strings; their resulting concatenation can have different
cluster boundaries. Scalar count/reverse remain distinct APIs.
The grapheme database version is separate from Unicode15.0
category/case/normalization.

`unicode_grapheme_slice(s,start,end)` returns the original bytes for
a half-open range of extended grapheme clusters (Unicode 17.0).
Indices are nonnegative safe integers; endpoints beyond the cluster
count clamp to the end, and reversed ranges return an empty string.
The entire ≤64 MiB input is validated as UTF-8, even if the requested
range omits invalid bytes. The scanner keeps only two boundary offsets,
so indexing does not allocate a cluster vector; only the returned
substring allocates. This is logical cluster slicing, not visual
bidirectional reordering or canonical normalization.

`matrix_multiply_exact(a,rows,inner,b,cols)` is an opt-in alternative
with the same shape/work bounds and finite-input requirements. Each cell
accumulates the exact binary64 products and rounds once to nearest-even,
preserving cancellation even when intermediate products would overflow.
It uses a transposed right-hand snapshot and is generally slower than the
ordinary row-major kernel; use it when exact product accumulation matters.
Only a nonfinite rounded result is rejected.

`matrix_multiply(a,rows,inner,b,cols)` in `stdlib/math` multiplies
flat row-major dense matrices of shapes rows×inner and inner×cols.
For example, `matrix_multiply([1,2,3,4,5,6],2,3,[7,8,9,10,11,12],2)`
returns `[58,64,139,154]`. Dimensions must be integers 1..512 and the
work is bounded to 64 Mi scalar products. Entries must be finite
numbers, and a nonfinite output is rejected. Inputs are copied as
one coherent snapshot, including when the same array is used twice;
the returned array is independent. The native row-contiguous loop
accumulates each cell in increasing inner-index order, with a GC
safepoint poll per output row. It uses ordinary double arithmetic,
not a BLAS/GPU backend or arbitrary-precision arithmetic.

`matrix_transpose(a,rows,cols)` returns a new flat cols×rows array
using a bounded 32×32 tiled native loop. `matrix_identity(n)` returns
a new n×n row-major identity matrix. `matrix_vector_multiply(a,rows,cols,v)`
uses the same native matrix multiply with a one-column right operand.
All use dimensions 1..512, finite numeric entries and independent output.
Transpose obtains one coherent input snapshot before computing.

`vector_norm(v)` returns the Euclidean length of a finite numeric
array of up to one million elements. Empty and all-zero arrays have
length zero. It scales before squaring, and uses compensated summation
to reduce rounding error and avoid intermediate overflow/underflow.
If the final length is not finite, it reports an error.
`vector_normalize(v)` returns a new unit vector without forming the
unscaled length first, so even vectors whose length overflows double
can be normalized (provided every input is finite). Zero and empty
vectors cannot be normalized. Both capture a coherent array snapshot
and poll the GC safepoint outside the array lock.

`vector_dot(a,b)` returns the correctly rounded binary64 dot product
for equally sized finite numeric arrays (up to one million elements).
It accumulates the exact binary products, including subnormals and
cancellation of otherwise overflowing intermediate products, in bounded
integer storage and rounds once to nearest-even. Empty vectors return
zero. A nonfinite final result, nonnumeric/nonfinite input, or unequal
lengths raises a runtime error. This is a precise general numeric
operation, not a claim of SIMD/GPU speed.

`vector_distance(a,b)` computes the Euclidean distance of two equally
sized finite arrays with scaled, compensated summation and no added
difference array; differences themselves use binary64 subtraction.
`vector_cross3(a,b)` returns the three-component cross product, each
component rounded once from the exact difference of two products.
Both reject nonfinite results. The cross product requires exactly three
components; empty distance vectors return zero.


`sum_exact(values)` accumulates a coherent snapshot of up to one million
finite binary64 numbers without intermediate rounding, then rounds once
to nearest-even. This opt-in numerical helper preserves cancellation and
subnormal inputs and rejects a nonfinite rounded result. Empty arrays
return zero; it does not change legacy `sum` behavior.

`slices_filled(n,value)` constructs a shallow-filled array and `slices_resize(arr,n,value)` resizes shared array storage in place, returning the new length. Both are bounded by the core bulk array rules.

`slices_copy_into(dst,dst_start,src,src_start,count)` copies an existing range in place with overlap-safe shallow semantics and no allocation for scalar-only sources. It returns the copied count.

`slices_fill_range(arr,start,count,value)` replaces existing slots in place without changing array length/capacity. Returns count, with bounded shallow-fill semantics.

`slices_splice(arr,start,count,replacements)` replaces existing slots in place and returns a shallow array of removed values. It permits a replacement array alias and retains the destination identity within the core bulk bounds.

`slices_swap(arr,i,j)` swaps two slots. `slices_swap_remove(arr,i)` returns the removed value and moves the last slot into its place, for constant-time removal where order does not matter.

`slices_reverse_range(arr,start,count)` and `slices_rotate_range(arr,start,count,shift)` perform in-place bounded range permutations without allocating a new array. Positive shift moves right; negative moves left.

`slices_equal(a,b)` uses shared structural equality for two arrays (including cyclic graphs) and byte equality for two strings. Mixed sequence types retain element-by-element comparison.

`map_equal(a,b)` uses shared structural equality for maps, including cyclic graphs, without creating intermediate key arrays. Custom `str` / `to_string` / `to_str` hooks are selected from one map snapshot; user code executes after releasing the map lock.


Regular-expression matching (substring search) and replacement use the same
ECMAScript implementation in source, bytecode and native C++ builds.
Each runtime thread retains at most its most recent successful short
pattern; longer patterns and brace quantifiers use non-retained compilation.
Invalid patterns preserve the existing false/original-value behavior.
The cache does not change matching syntax or imply a regex execution limit.


For valid dotenv keys, `format_env` and `dotenv_format` preserve literal
dollars, carriage returns, leading single quotes/backticks and backslashes
when parsed again. Double-quoted escapes and interpolation are processed
in one pass: an escaped dollar is literal, while an escaped backslash
before a real variable reference still allows that reference to expand.
Unquoted and raw single-quoted/backtick syntax retain their existing rules.
Formatting snapshots the input map before converting values to strings.
Output key order is unspecified. The parsing and formatting builtins also
work in optimized native C++ builds.
