#include "raven/runtime/gzip_codec.hpp"
#include <algorithm>
#include <bit>
#include <cerrno>
#include <cfenv>
#include <iomanip>
#include "raven/runtime/decimal_parse.hpp"
#include <locale>
#include "raven/runtime/json_codec.hpp"
#include "raven/runtime/csv_codec.hpp"
#include "raven/runtime/binary_codec.hpp"
#include "raven/runtime/source_bundle.hpp"
#include <filesystem>
#include <cstring>
#include <gtest/gtest.h>
#include <sstream>
#include <fstream>
#include <chrono>
#include <future>
#include <limits>
#include <random>
#include <thread>
#include "raven/platform/filesystem.hpp"

#include "raven/bytecode_serializer.hpp"
#include "raven/bytecode_verifier.hpp"
#include "raven/compiler.hpp"
#include "raven/interpreter.hpp"
#include "raven/runtime/collection_builtins.hpp"
#include "raven/lexer.hpp"
#include "raven/optimizer.hpp"
#include "raven/parser.hpp"
#include "raven/vm.hpp"
#include "raven/debugger.hpp"
#include "raven/runtime/memory/memory_manager.hpp"
#include "raven/runtime/memory/root_registry.hpp"
#include "raven/runtime/memory/managed_heap.hpp"
#include "raven/semantic/resolver.hpp"
#include "raven/semantic/analyzer.hpp"
#include "raven/concurrency/channel.hpp"
#include "raven/concurrency/spawn_registry.hpp"
#include "raven/concurrency/wait_group.hpp"
#include "raven/concurrency/mutex.hpp"

using namespace raven;

static std::string run_code(const std::string& source) {
    Lexer lexer(source);
    auto tokens = lexer.tokenize();

    Parser parser(tokens);
    auto statements = parser.parse();

    std::ostringstream out;
    Interpreter interpreter(out);
    interpreter.interpret(statements);

    return out.str();
}

static std::string run_vm_code(const std::string& source) {
    Lexer lexer(source);
    auto tokens = lexer.tokenize();

    Parser parser(tokens);
    auto statements = parser.parse();

    Chunk chunk;
    Compiler compiler(chunk);
    compiler.compile(statements);

    std::ostringstream out;
    VM vm(out);
    vm.run(chunk);

    return out.str();
}

TEST(InterpreterTest, UserTargetScript) {
    std::string source =
        "let name = \"Ran\";\n"
        "let age = 20;\n"
        "\n"
        "println(\"Hello, \" + name);\n"
        "\n"
        "if (age >= 18) {\n"
        "    println(\"Adult\");\n"
        "}\n";

    EXPECT_EQ(run_code(source), "Hello, Ran\nAdult\n");
}

TEST(InterpreterTest, PrintVsPrintlnSemantics) {
    // print does not emit a newline, println does
    std::string print_code =
        "print(\"Hello, \");\n"
        "print(\"AninextCrew!\");\n";
    EXPECT_EQ(run_code(print_code), "Hello, AninextCrew!");

    std::string println_code =
        "println(\"Hello, \");\n"
        "println(\"AninextCrew!\");\n";
    EXPECT_EQ(run_code(println_code), "Hello, \nAninextCrew!\n");

    std::string mixed_code =
        "print(\"Score: \");\n"
        "println(100);\n";
    EXPECT_EQ(run_code(mixed_code), "Score: 100\n");

    // Also test bytecode VM
    EXPECT_EQ(run_vm_code(print_code), "Hello, AninextCrew!");
    EXPECT_EQ(run_vm_code(println_code), "Hello, \nAninextCrew!\n");
    EXPECT_EQ(run_vm_code(mixed_code), "Score: 100\n");
}

TEST(InterpreterTest, ArithmeticAndPrecedence) {
    std::string source =
        "println(2 + 3 * 4);\n"
        "println((2 + 3) * 4);\n"
        "println(10 - 4 / 2);\n";

    EXPECT_EQ(run_code(source), "14\n20\n8\n");
}

TEST(InterpreterTest, VariablesAndScopes) {
    std::string source =
        "let x = 10;\n"
        "{\n"
        "    let x = 20;\n"
        "    println(x);\n"
        "}\n"
        "println(x);\n";

    EXPECT_EQ(run_code(source), "20\n10\n");
}

TEST(InterpreterTest, WhileLoop) {
    std::string source =
        "let sum = 0;\n"
        "let i = 1;\n"
        "while (i <= 5) {\n"
        "    sum = sum + i;\n"
        "    i = i + 1;\n"
        "}\n"
        "println(sum);\n";

    EXPECT_EQ(run_code(source), "15\n");
}

TEST(InterpreterTest, FunctionsAndRecursion) {
    std::string valid_source =
        "fn fib(n) {\n"
        "    if (n <= 1) {\n"
        "        return n;\n"
        "    }\n"
        "    return fib(n - 1) + fib(n - 2);\n"
        "}\n"
        "println(fib(7));\n";

    EXPECT_EQ(run_code(valid_source), "13\n");
}

TEST(InterpreterTest, DynamicArrays) {
    std::string source =
        "let arr = [10, 20, 30];\n"
        "push(arr, 40);\n"
        "println(len(arr));\n"
        "println(arr[0]);\n"
        "println(arr[-1]);\n"
        "arr[1] = 99;\n"
        "println(arr);\n";

    EXPECT_EQ(run_code(source), "4\n10\n40\n[10, 99, 30, 40]\n");
}

TEST(InterpreterTest, HashMapsAndObjects) {
    std::string source =
        "let user = {\"name\": \"Ran\", \"score\": 100};\n"
        "println(user.name);\n"
        "user.score = 150;\n"
        "println(user[\"score\"]);\n";

    EXPECT_EQ(run_code(source), "Ran\n150\n");
}

TEST(InterpreterTest, FunctionalPipelineAndLambdas) {
    std::string source =
        "let nums = [1, 2, 3, 4, 5];\n"
        "let double_val = fn(x) { return x * 2; };\n"
        "let is_even = fn(x) { return x % 2 == 0; };\n"
        "let evens = filter(nums, is_even);\n"
        "let doubled = map(evens, double_val);\n"
        "println(doubled);\n";

    EXPECT_EQ(run_code(source), "[4, 8]\n");
}

TEST(InterpreterTest, PipelineOperator) {
    std::string source =
        "let inc = fn(x) { return x + 10; };\n"
        "let res = 5 |> inc;\n"
        "println(res);\n";

    EXPECT_EQ(run_code(source), "15\n");
}

TEST(InterpreterTest, PipelineUsesOrdinaryCallableArityRanges) {
    EXPECT_EQ(run_code(R"(
        fn defaults(x,y=x+1){return x+y;}
        fn collect(first,...rest){return first+len(rest);}
        println(5 |> defaults,5 |> collect);
        class Box { Box(x){this.value=x;} }
        let box=7 |> Box;
        println(box.value);
        fn factory(x){return fn(y){return x+y;};}
        println(3 |> factory(4));
    )"),"11 5\n7\n7\n");
    EXPECT_THROW(run_code("fn f(x,y,z=3){return x;} 1 |> f;"),RuntimeError);
    EXPECT_THROW(run_code("fn f(x,y,...rest){return x;} 1 |> f;"),RuntimeError);
    EXPECT_THROW(run_code("class Pair { Pair(x,y){this.x=x;} } 1 |> Pair;"),RuntimeError);
    EXPECT_THROW(run_code("1 |> 2;"),RuntimeError);
}

TEST(InterpreterTest, ForInLoop) {
    std::string source =
        "let sum = 0;\n"
        "for (let x in [10, 20, 30]) {\n"
        "    sum = sum + x;\n"
        "}\n"
        "println(sum);\n";

    EXPECT_EQ(run_code(source), "60\n");
}

TEST(InterpreterTest, TryCatchAndThrow) {
    std::string source =
        "try {\n"
        "    throw \"Custom failure\";\n"
        "} catch (err) {\n"
        "    println(\"Caught: \" + err);\n"
        "}\n";

    EXPECT_EQ(run_code(source), "Caught: Custom failure\n");
}

TEST(InterpreterTest, BytecodeVMExecution) {
    std::string source =
        "let a = 15;\n"
        "let b = 25;\n"
        "println(a + b);\n"
        "let arr = [1, 2, 3];\n"
        "println(arr[0] + arr[1]);\n";

    EXPECT_EQ(run_vm_code(source), "40\n3\n");
}

TEST(InterpreterTest, BytecodeSerializationRoundtrip) {
    std::string source =
        "let msg = \"Bytecode Binary Serializer\";\n"
        "println(msg);\n";

    Lexer lexer(source);
    Parser parser(lexer.tokenize());
    auto stmts = parser.parse();

    Chunk original_chunk;
    Compiler compiler(original_chunk);
    compiler.compile(stmts);

    std::stringstream stream(std::ios::in | std::ios::out | std::ios::binary);
    ASSERT_TRUE(BytecodeSerializer::serialize(original_chunk, stream));

    Chunk loaded_chunk;
    ASSERT_TRUE(BytecodeSerializer::deserialize(stream, loaded_chunk));

    std::ostringstream out;
    VM vm(out);
    vm.run(loaded_chunk);
    EXPECT_EQ(out.str(), "Bytecode Binary Serializer\n");
}

TEST(InterpreterTest, OptimizerConstantFolding) {
    std::string source = "let x = 10 + 20 * 3;\n";
    Lexer lexer(source);
    Parser parser(lexer.tokenize());
    auto stmts = parser.parse();

    auto optimized = Optimizer::optimize(stmts);
    ASSERT_EQ(optimized.size(), 1);

    auto* var = dynamic_cast<VarDeclStmt*>(optimized[0].get());
    ASSERT_NE(var, nullptr);

    auto* lit = dynamic_cast<LiteralExpr*>(var->initializer.get());
    ASSERT_NE(lit, nullptr);
    EXPECT_EQ(lit->value.as_number(), 70); // 10 + (20 * 3) = 70 pre-computed!
}

TEST(InterpreterTest, RuntimeErrorDivisionByZero) {
    std::string source = "let x = 10 / 0;\n";
    Lexer lexer(source);
    Parser parser(lexer.tokenize());
    auto stmts = parser.parse();

    std::ostringstream out;
    Interpreter interpreter(out);
    EXPECT_THROW(interpreter.interpret(stmts), RuntimeError);
}

TEST(InterpreterTest, RuntimeErrorUndefinedVariable) {
    std::string source = "println(notDefined);\n";
    Lexer lexer(source);
    Parser parser(lexer.tokenize());
    auto stmts = parser.parse();

    std::ostringstream out;
    Interpreter interpreter(out);
    EXPECT_THROW(interpreter.interpret(stmts), RuntimeError);
}

TEST(InterpreterTest, PatternMatching) {
    std::string source =
        "let code = 404;\n"
        "let msg = match (code) {\n"
        "    200 => \"Success\",\n"
        "    404 => \"Not Found\",\n"
        "    _ => \"Unknown\"\n"
        "};\n"
        "println(msg);\n";

    Lexer lexer(source);
    Parser parser(lexer.tokenize());
    auto stmts = parser.parse();

    std::ostringstream out;
    Interpreter interpreter(out);
    interpreter.interpret(stmts);
    EXPECT_EQ(out.str(), "Not Found\n");
}

TEST(InterpreterTest, ImportStandardLibraryMath) {
    std::string source =
        "import \"stdlib/math\";\n"
        "let m = max(10, 42);\n"
        "let p = pow(2, 5);\n"
        "let f = factorial(5);\n"
        "println(m);\n"
        "println(p);\n"
        "println(f);\n";

    Lexer lexer(source);
    Parser parser(lexer.tokenize());
    auto stmts = parser.parse();

    std::ostringstream out;
    Interpreter interpreter(out);
    interpreter.interpret(stmts);
    EXPECT_EQ(out.str(), "42\n32\n120\n");
}

TEST(InterpreterTest, ImportStandardLibraryString) {
    std::string source =
        "import \"stdlib/string\";\n"
        "let rep = repeat(\"ha\", 3);\n"
        "let pad = pad_left(\"7\", 4, \"0\");\n"
        "println(rep);\n"
        "println(pad);\n";

    Lexer lexer(source);
    Parser parser(lexer.tokenize());
    auto stmts = parser.parse();

    std::ostringstream out;
    Interpreter interpreter(out);
    interpreter.interpret(stmts);
    EXPECT_EQ(out.str(), "hahaha\n0007\n");
}

TEST(InterpreterTest, NativeMathAndStringBuiltins) {
    std::string source =
        "let s = sqrt(49);\n"
        "let r = round(4.8);\n"
        "let words = split(\"alpha,beta,gamma\", \",\");\n"
        "let upper = to_upper(words[0]);\n"
        "let joined = join(words, \":\");\n"
        "let s_num = to_string(123);\n"
        "let t_now = now();\n"
        "println(s);\n"
        "println(r);\n"
        "println(upper);\n"
        "println(joined);\n"
        "println(s_num);\n"
        "println(t_now > 0);\n";

    Lexer lexer(source);
    Parser parser(lexer.tokenize());
    auto stmts = parser.parse();

    std::ostringstream out;
    Interpreter interpreter(out);
    interpreter.interpret(stmts);
    EXPECT_EQ(out.str(), "7\n5\nALPHA\nalpha:beta:gamma\n123\ntrue\n");
}

TEST(InterpreterTest, NativeJsonSerializationAndParsing) {
    std::string source =
        "let data = {\"name\": \"Raven\", \"version\": 2, \"active\": true};\n"
        "let json_str = to_json(data);\n"
        "let parsed = parse_json(json_str);\n"
        "println(parsed.name);\n"
        "println(parsed.version);\n"
        "println(parsed.active);\n";

    Lexer lexer(source);
    Parser parser(lexer.tokenize());
    auto stmts = parser.parse();

    std::ostringstream out;
    Interpreter interpreter(out);
    interpreter.interpret(stmts);
    EXPECT_EQ(out.str(), "Raven\n2\ntrue\n");
}

TEST(InterpreterTest, StandardLibraryCollections) {
    std::string source =
        "import \"stdlib/collections\";\n"
        "let stack = create_stack();\n"
        "stack.push(\"first\");\n"
        "stack.push(\"second\");\n"
        "println(stack.pop());\n"
        "println(stack.peek());\n"
        "let q = create_queue();\n"
        "q.enqueue(\"A\");\n"
        "q.enqueue(\"B\");\n"
        "println(q.dequeue());\n"
        "let set = create_set();\n"
        "set.add(\"x\");\n"
        "set.add(\"x\");\n"
        "println(set.size());\n";

    Lexer lexer(source);
    Parser parser(lexer.tokenize());
    auto stmts = parser.parse();

    std::ostringstream out;
    Interpreter interpreter(out);
    interpreter.interpret(stmts);
    EXPECT_EQ(out.str(), "second\nfirst\nA\n1\n");
}

TEST(InterpreterTest, StandardLibraryIterators) {
    std::string source =
        "import \"stdlib/iter\";\n"
        "let paired = zip([1, 2], [\"a\", \"b\"]);\n"
        "println(paired[0][0] + \":\" + paired[0][1]);\n"
        "let chunks = chunk([1, 2, 3, 4], 2);\n"
        "println(len(chunks));\n"
        "let flat = flatten([[10, 20], [30]]);\n"
        "println(len(flat));\n";

    Lexer lexer(source);
    Parser parser(lexer.tokenize());
    auto stmts = parser.parse();

    std::ostringstream out;
    Interpreter interpreter(out);
    interpreter.interpret(stmts);
    EXPECT_EQ(out.str(), "1:a\n2\n3\n");
}

TEST(InterpreterTest, NativeAbsAndSortBuiltins) {
    EXPECT_EQ(run_code("println(abs(-5));\n"), "5\n");
    EXPECT_EQ(run_code("println(abs(3.14));\n"), "3.14\n");
    EXPECT_EQ(run_code(
        "let arr = [3, 1, 4, 1, 5, 9, 2, 6];\n"
        "sort_arr(arr);\n"
        "println(arr[0]);\n"
        "println(arr[7]);\n"
    ), "1\n9\n");
}

TEST(InterpreterTest, NativeCharBuiltins) {
    EXPECT_EQ(run_code("println(char_code(\"A\"));\n"), "65\n");
    EXPECT_EQ(run_code("println(char(65));\n"), "A\n");
}

TEST(InterpreterTest, StandardLibrarySortAndStringUtils) {
    std::string source =
        "import \"stdlib/sort\";\n"
        "import \"stdlib/string_utils\";\n"
        "let sorted = bubble_sort([5, 2, 8, 1]);\n"
        "println(sorted[0]);\n"
        "println(sorted[3]);\n"
        "println(min_of_arr(sorted));\n"
        "println(max_of_arr(sorted));\n"
        "println(starts_with(\"raven-lang\", \"raven\"));\n"
        "println(ends_with(\"code.rvn\", \".rvn\"));\n"
        "println(count_occurrences(\"banana\", \"an\"));\n";

    EXPECT_EQ(run_code(source), "1\n8\n1\n8\ntrue\ntrue\n2\n");
}

TEST(InterpreterTest, StringInterpolation) {
    std::string source =
        "let name = \"Raven\";\n"
        "let ver = 2;\n"
        "let msg = f\"Welcome to {name} v{ver + 0.5}!\";\n"
        "println(msg);\n";
    EXPECT_EQ(run_code(source), "Welcome to Raven v2.5!\n");
}

TEST(InterpreterTest, StructDeclarationAndAccess) {
    std::string source =
        "struct Vector2D { x, y };\n"
        "let v = Vector2D(3, 4);\n"
        "println(v.__type__);\n"
        "println(v.x);\n"
        "println(v.y);\n"
        "v.x = 100;\n"
        "println(v.x);\n";
    EXPECT_EQ(run_code(source), "Vector2D\n3\n4\n100\n");
}

TEST(InterpreterTest, BreakAndContinue) {
    std::string source =
        "let i = 0;\n"
        "let sum = 0;\n"
        "while (i < 10) {\n"
        "    i += 1;\n"
        "    if (i == 3) { continue; }\n"
        "    if (i > 5) { break; }\n"
        "    sum += i;\n"
        "}\n"
        "println(sum);\n";
    // i=1 (sum=1), i=2 (sum=3), i=3 (skip), i=4 (sum=7), i=5 (sum=12), i=6 (break)
    EXPECT_EQ(run_code(source), "12\n");
}

TEST(InterpreterTest, CompoundAssignmentOperators) {
    std::string source =
        "let x = 10;\n"
        "x += 5;\n"
        "x -= 3;\n"
        "x *= 2;\n"
        "x /= 4;\n"
        "println(x);\n";
    // 10 + 5 = 15; 15 - 3 = 12; 12 * 2 = 24; 24 / 4 = 6
    EXPECT_EQ(run_code(source), "6\n");
}

TEST(InterpreterTest, NativeRegexAndSliceAndHash) {
    std::string source =
        "let matched = regex_match(\"user@example.com\", \".*@.*\\\\.com\");\n"
        "println(matched);\n"
        "let s = slice(\"Hello, World\", 0, 5);\n"
        "println(s);\n"
        "let arr_s = slice([10, 20, 30, 40], 1, 3);\n"
        "println(arr_s[0]);\n"
        "println(arr_s[1]);\n"
        "let b64 = base64_encode(\"Raven\");\n"
        "println(b64);\n"
        "println(base64_decode(b64));\n";
    EXPECT_EQ(run_code(source), "true\nHello\n20\n30\nUmF2ZW4=\nRaven\n");
}

TEST(InterpreterTest, NewStringAndArrayBuiltins) {
    std::string source =
        "println(str_repeat(\"ab\", 3));\n"
        "println(pad_left(\"42\", 5, \"0\"));\n"
        "println(is_digit(\"7\"));\n"
        "println(is_alpha(\"k\"));\n"
        "println(has_prefix(\"golang\", \"go\"));\n"
        "println(has_suffix(\"golang\", \"lang\"));\n"
        "let a = [3, 1, 4, 1, 5];\n"
        "println(sum(a));\n"
        "println(arr_min(a));\n"
        "println(arr_max(a));\n"
        "println(len(unique(a)));\n"
        "println(format(\"Raven v{} is {}\", 2, \"modern\"));\n";
    EXPECT_EQ(run_code(source), "ababab\n00042\ntrue\ntrue\ntrue\ntrue\n14\n1\n5\n4\nRaven v2 is modern\n");
}

TEST(InterpreterTest, GoInspiredStandardLibraryModules) {
    std::string source =
        "import \"stdlib/fmt\";\n"
        "import \"stdlib/strings\";\n"
        "import \"stdlib/slices\";\n"
        "import \"stdlib/maps\";\n"
        "import \"stdlib/strconv\";\n"
        "import \"stdlib/encoding/json\";\n"
        "import \"stdlib/cmp\";\n"
        "import \"stdlib/container/heap\";\n"
        "println(\"Testing Go-like stdlib\");\n"
        "println(str_title(\"hello world raven\"));\n"
        "println(atoi(\"42\") + 8);\n"
        "println(slices_sum([10, 20, 30]));\n"
        "let m1 = {\"a\": 1};\n"
        "let m2 = {\"b\": 2};\n"
        "let m = map_merge(m1, m2);\n"
        "println(m[\"a\"] + m[\"b\"]);\n"
        "println(compare(5, 10));\n"
        "let h = create_min_heap();\n"
        "h.push(40);\n"
        "h.push(10);\n"
        "h.push(20);\n"
        "println(h.pop());\n"
        "println(h.pop());\n";
    EXPECT_EQ(run_code(source),
        "Testing Go-like stdlib\n"
        "Hello World Raven\n"
        "50\n"
        "60\n"
        "3\n"
        "-1\n"
        "10\n"
        "20\n");
}

TEST(InterpreterTest, GoEcosystemModules) {
    std::string source =
        "import \"stdlib/uuid\";\n"
        "import \"stdlib/xid\";\n"
        "import \"stdlib/encoding/yaml\";\n"
        "import \"stdlib/encoding/ini\";\n"
        "import \"stdlib/mime\";\n"
        "import \"stdlib/text/template\";\n"
        "import \"stdlib/sync/atomic\";\n"
        "import \"stdlib/arena\";\n"
        "import \"stdlib/unique\";\n"
        "import \"stdlib/embed\";\n"
        "\n"
        "let u = uuid_v4();\n"
        "println(len(u));\n"
        "let x = xid_new();\n"
        "println(len(x));\n"
        "let y = yaml_parse(\"name: Raven\\nversion: 3\\nready: true\\n\");\n"
        "println(y[\"name\"]);\n"
        "println(y[\"ready\"]);\n"
        "let cfg = ini_parse(\"[server]\\nhost = 127.0.0.1\\nport = 8080\\n\");\n"
        "println(cfg[\"server\"][\"host\"]);\n"
        "println(type_by_extension(\".json\"));\n"
        "let rendered = template_render(\"Hello {{name}}!\", {\"name\": \"Gopher\"});\n"
        "println(rendered);\n"
        "let atom = create_atomic_int(10);\n"
        "atom.add(5);\n"
        "println(atom.load());\n"
        "let ar = create_arena();\n"
        "let p1 = ar.allocate(\"item\");\n"
        "println(ar.count());\n"
        "println(unique_make(\"test_val\"));\n"
        "embed_file(\"/virtual/config.txt\", \"data\");\n"
        "println(embed_read(\"/virtual/config.txt\"));\n";

    EXPECT_EQ(run_code(source),
        "36\n"
        "20\n"
        "Raven\n"
        "true\n"
        "127.0.0.1\n"
        "application/json\n"
        "Hello Gopher!\n"
        "15\n"
        "1\n"
        "test_val\n"
        "data\n");
}

TEST(InterpreterTest, NativeConcurrencyAndChannels) {
    std::string source =
        "let ch = chan_create(2);\n"
        "chan_send(ch, 100);\n"
        "chan_send(ch, 200);\n"
        "println(chan_len(ch));\n"
        "println(chan_recv(ch));\n"
        "println(chan_recv(ch));\n"
        "chan_close(ch);\n"
        "\n"
        "import \"stdlib/sync\";\n"
        "let sc = create_channel(1);\n"
        "go(fn() { sc.send(\"from_go\"); });\n"
        "println(sc.recv());\n"
        "\n"
        "let wg = create_wait_group();\n"
        "wg.add(2);\n"
        "go(fn() { wg.done(); });\n"
        "go(fn() { wg.done(); });\n"
        "wg.wait();\n"
        "println(\"wg_ok\");\n";

    EXPECT_EQ(run_code(source),
        "2\n"
        "100\n"
        "200\n"
        "from_go\n"
        "wg_ok\n");
}

TEST(InterpreterTest, CallStackTraceVerification) {
    std::string source =
        "fn func_c() { return 10 / 0; }\n"
        "fn func_b() { func_c(); }\n"
        "fn func_a() { func_b(); }\n"
        "func_a();\n";

    Lexer lexer(source);
    auto tokens = lexer.tokenize();
    Parser parser(tokens);
    auto stmts = parser.parse();
    Interpreter interp;

    try {
        interp.interpret(stmts);
        FAIL() << "Expected RuntimeError";
    } catch (const RuntimeError& err) {
        EXPECT_EQ(err.what(), std::string("Division by zero."));
        EXPECT_GE(err.stack_trace().size(), 3UL);
        EXPECT_EQ(err.stack_trace().back().function_name, "func_c");
    }
}

TEST(InterpreterTest, DefaultParameters) {
    EXPECT_EQ(run_code("fn greet(name = \"World\") { return \"Hello, \" + name + \"!\"; }\n"
                       "println(greet());\n"
                       "println(greet(\"Raven\"));\n"), "Hello, World!\nHello, Raven!\n");
}

TEST(InterpreterTest, NullCoalescing) {
    EXPECT_EQ(run_code("let x = nil;\n"
                       "let y = x ?? \"default\";\n"
                       "println(y);\n"
                       "let z = 42 ?? \"default\";\n"
                       "println(z);\n"), "default\n42\n");
}

TEST(InterpreterTest, IsTypeOperator) {
    EXPECT_EQ(run_code("println(42 is Number);\n"
                       "println(\"hi\" is String);\n"
                       "println(true is Bool);\n"
                       "println([1,2] is Array);\n"
                       "println(nil is Nil);\n"), "true\ntrue\ntrue\ntrue\ntrue\n");
}

TEST(InterpreterTest, OptionalChaining) {
    EXPECT_EQ(run_code("let obj = nil;\n"
                       "println(obj?.name);\n"
                       "println(obj?.[0]);\n"
                       "let person = {\"name\": \"Alice\"};\n"
                       "println(person?.name);\n"), "nil\nnil\nAlice\n");
}

TEST(InterpreterTest, SpreadOperator) {
    EXPECT_EQ(run_code("let a = [1, 2, 3];\n"
                       "let b = [...a, 4, 5];\n"
                       "println(len(b));\n"
                       "println(b[3]);\n"
                       "let m1 = {\"x\": 10};\n"
                       "let m2 = {...m1, \"y\": 20};\n"
                       "println(m2[\"x\"] + m2[\"y\"]);\n"), "5\n4\n30\n");
}

TEST(InterpreterTest, LoopKeyword) {
    EXPECT_EQ(run_code("let i = 0;\n"
                       "loop {\n"
                       "    i += 1;\n"
                       "    if (i >= 3) { break; }\n"
                       "}\n"
                       "println(i);\n"), "3\n");
}

TEST(InterpreterTest, MultiLineStrings) {
    std::string source =
        "let msg = \"\"\"line 1\n"
        "line 2\"\"\";\n"
        "println(msg);\n";
    EXPECT_EQ(run_code(source), "line 1\nline 2\n");
}

TEST(InterpreterTest, DidYouMeanSuggestion) {
    std::string source =
        "let message = \"hello\";\n"
        "mesage;\n";
    Lexer lexer(source);
    auto tokens = lexer.tokenize();
    Parser parser(tokens);
    auto stmts = parser.parse();
    Interpreter interp;
    try {
        interp.interpret(stmts);
        FAIL() << "Expected RuntimeError";
    } catch (const RuntimeError& err) {
        std::string msg = err.what();
        EXPECT_NE(msg.find("Did you mean 'message'?"), std::string::npos);
    }
}

TEST(InterpreterTest, NewStdlibModules) {
    std::string source =
        "import \"stdlib/event\";\n"
        "import \"stdlib/cache\";\n"
        "import \"stdlib/validate\";\n"
        "\n"
        "let em = create_emitter();\n"
        "let received = nil;\n"
        "em.on(\"data\", fn(d) { received = d; });\n"
        "em.emit(\"data\", 42);\n"
        "println(received);\n"
        "\n"
        "let cache = create_lru_cache(2);\n"
        "cache.set(\"a\", 1);\n"
        "cache.set(\"b\", 2);\n"
        "println(cache.get(\"a\"));\n"
        "println(cache.size());\n"
        "\n"
        "let errs = validate_schema({\"name\": \"Ran\", \"age\": 25}, {\n"
        "    \"name\": {\"required\": true, \"type\": \"string\"},\n"
        "    \"age\": {\"required\": true, \"type\": \"number\"}\n"
        "});\n"
        "println(len(errs));\n";

    EXPECT_EQ(run_code(source), "42\n1\n2\n0\n");
}

TEST(InterpreterTest, BytecodeVerifierValidChunk) {
    std::string source =
        "let x = 100;\n"
        "let y = 200;\n"
        "println(x + y);\n";

    Lexer lexer(source);
    Parser parser(lexer.tokenize());
    auto stmts = parser.parse();

    Chunk chunk;
    Compiler compiler(chunk);
    ASSERT_TRUE(compiler.compile(stmts));

    auto res = BytecodeVerifier::verify(chunk);
    EXPECT_TRUE(res.is_valid);
    EXPECT_TRUE(res.error_message.empty());
}

TEST(InterpreterTest, BytecodeVerifierDetectsInvalidOpcode) {
    Chunk chunk;
    chunk.write(254, 1); // Invalid opcode
    auto res = BytecodeVerifier::verify(chunk);
    EXPECT_FALSE(res.is_valid);
    EXPECT_NE(res.error_message.find("Invalid opcode byte"), std::string::npos);
}

TEST(InterpreterTest, BytecodeVerifierDetectsOutOfBoundsConstant) {
    Chunk chunk;
    chunk.write_op(OpCode::Constant, 1);
    chunk.write(99, 1); // Out of bounds constant pool index (pool is empty)
    auto res = BytecodeVerifier::verify(chunk);
    EXPECT_FALSE(res.is_valid);
    EXPECT_NE(res.error_message.find("out of bounds"), std::string::npos);
}

TEST(InterpreterTest, BytecodeVerifierDetectsOutOfBoundsJump) {
    Chunk chunk;
    chunk.write_op(OpCode::Jump, 1);
    chunk.write(0xFF, 1);
    chunk.write(0xFF, 1); // Jump +65535 exceeds chunk bounds
    auto res = BytecodeVerifier::verify(chunk);
    EXPECT_FALSE(res.is_valid);
    EXPECT_NE(res.error_message.find("exceeds code bounds"), std::string::npos);
}

TEST(InterpreterTest, BytecodeVerifierLongInstructionsBeyond256Constants) {
    // Generate 300 variables to force emission of ConstantLong, DefineGlobalLong, GetGlobalLong
    std::string source;
    for (int i = 0; i < 300; ++i) {
        source += "let v_" + std::to_string(i) + " = " + std::to_string(i) + ";\n";
    }
    source += "println(v_299);\n";

    Lexer lexer(source);
    Parser parser(lexer.tokenize());
    auto stmts = parser.parse();

    Chunk chunk;
    Compiler compiler(chunk);
    ASSERT_TRUE(compiler.compile(stmts));

    // BytecodeVerifier must properly handle ConstantLong/DefineGlobalLong/GetGlobalLong
    // without misinterpreting 24-bit operand bytes as invalid opcodes or bad jumps.
    auto res = BytecodeVerifier::verify(chunk);
    EXPECT_TRUE(res.is_valid);
    EXPECT_TRUE(res.error_message.empty());

    // VM must also execute it correctly
    std::ostringstream out;
    VM vm(out);
    auto run_res = vm.run(chunk);
    EXPECT_EQ(run_res, InterpretResult::Ok);
    EXPECT_EQ(out.str(), "299\n");
}

TEST(InterpreterTest, DualEngineDifferentialParityArithmetic) {
    std::string source =
        "let a = 12 * 8 + 4;\n"
        "let b = (a - 10) / 2;\n"
        "println(a);\n"
        "println(b);\n"
        "println(a > b);\n"
        "println(a == b);\n";

    std::string interp_out = run_code(source);
    std::string vm_out = run_vm_code(source);
    EXPECT_EQ(interp_out, vm_out);
    EXPECT_EQ(interp_out, "100\n45\ntrue\nfalse\n");
}

TEST(InterpreterTest, DualEngineDifferentialParityArraysAndLoops) {
    std::string source =
        "let arr = [10, 20, 30];\n"
        "let sum = 0;\n"
        "let i = 0;\n"
        "while (i < 3) {\n"
        "    sum = sum + arr[i];\n"
        "    i = i + 1;\n"
        "}\n"
        "println(sum);\n";

    std::string interp_out = run_code(source);
    std::string vm_out = run_vm_code(source);
    EXPECT_EQ(interp_out, vm_out);
    EXPECT_EQ(interp_out, "60\n");
}

TEST(InterpreterTest, DualEngineDifferentialParityNullCoalescingAndTypeCheck) {
    std::string source =
        "let a = nil;\n"
        "let b = a ?? 100;\n"
        "let c = 42 ?? 200;\n"
        "println(b);\n"
        "println(c);\n"
        "println(b is Number);\n"
        "println(\"hello\" is String);\n"
        "println(nil is Nil);\n";

    std::string interp_out = run_code(source);
    std::string vm_out = run_vm_code(source);
    EXPECT_EQ(interp_out, vm_out);
    EXPECT_EQ(interp_out, "100\n42\ntrue\ntrue\ntrue\n");
}

TEST(InterpreterTest, ChannelRecvTimeout) {
    std::string source =
        "import \"stdlib/sync\";\n"
        "let ch = create_channel(1);\n"
        "// 1. Channel is empty, expect timeout -> nil\n"
        "let res1 = ch.recv_timeout(20);\n"
        "println(res1 == nil);\n"
        "// 2. Send value, expect immediate recv with timeout\n"
        "ch.send(\"hello\");\n"
        "let res2 = ch.recv_timeout(100);\n"
        "println(res2);\n";

    EXPECT_EQ(run_code(source), "true\nhello\n");
}

TEST(InterpreterTest, InteractiveDebuggerBasics) {
    std::string source =
        "let x = 10;\n"
        "let y = 20;\n"
        "let z = x + y;\n";

    Debugger dbg("test.rvn", source);
    dbg.add_breakpoint(2);
    dbg.add_breakpoint(3);
    EXPECT_EQ(dbg.breakpoints().size(), 2);
    EXPECT_TRUE(dbg.breakpoints().count(2));
    EXPECT_TRUE(dbg.breakpoints().count(3));

    dbg.remove_breakpoint(2);
    EXPECT_EQ(dbg.breakpoints().size(), 1);
    EXPECT_FALSE(dbg.breakpoints().count(2));
    EXPECT_TRUE(dbg.breakpoints().count(3));
}

TEST(InterpreterTest, GarbageCollectorBasics) {
    std::string source =
        "let initial_stats = gc_stats();\n"
        "let broken = gc_collect();\n"
        "println(broken);\n"
        "let after_stats = gc_stats();\n"
        "println(after_stats[\"total_collections\"] > initial_stats[\"total_collections\"]);\n";

    EXPECT_EQ(run_code(source), "0\ntrue\n");
}

TEST(InterpreterTest, DualEngineDifferentialParityMapsAndMatch) {
    std::string source =
        "let user = {\"name\": \"Alice\", \"age\": 30};\n"
        "println(user[\"name\"]);\n"
        "println(user.age);\n"
        "user.age = 31;\n"
        "println(user.age);\n"
        "let status = match (user.age) {\n"
        "    20 => \"junior\",\n"
        "    31 => \"senior\",\n"
        "    _ => \"unknown\"\n"
        "};\n"
        "println(status);\n";

    std::string interp_out = run_code(source);
    std::string vm_out = run_vm_code(source);
    EXPECT_EQ(interp_out, vm_out);
    EXPECT_EQ(interp_out, "Alice\n30\n31\nsenior\n");
}

TEST(InterpreterTest, ForeignFunctionInterfaceBasics) {
    const auto fixture = std::filesystem::path(platform::fs_executable_dir()) /
                         RAVEN_FFI_FIXTURE_NAME;
    ASSERT_TRUE(std::filesystem::exists(fixture));
    const std::string source = R"(
        import "stdlib/ffi";
        let lib = open_lib(ffi_fixture_path);
        println(lib.call("raven_test_strlen", "int", ["string"], ["Raven Language"]));
        println(lib.call("raven_test_constant", "int", [], []));
        println(lib.call("raven_test_multiply", "double", ["double", "double"], [2.5, 4]));
        lib.close();
    )";
    Lexer lexer(source);
    Parser parser(lexer.tokenize());
    auto statements = parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream out;
    Interpreter interpreter(out);
    interpreter.globals()->define("ffi_fixture_path", Value(fixture.string()));
    interpreter.interpret(statements);
    EXPECT_EQ(out.str(), "14\n42\n10\n");
}

static Value invoke_ffi(Interpreter& interp, const std::string& name, std::vector<Value> args) {
    return interp.globals()->get(Token{TokenType::Identifier, name, 1, 1}).as_callable()->call(interp, args);
}

static Value ffi_array(std::initializer_list<Value> items) {
    return Value(std::make_shared<std::vector<Value>>(items));
}

TEST(InterpreterTest, ForeignFunctionInterfaceRejectsInvalidCalls) {
    const auto fixture = std::filesystem::path(platform::fs_executable_dir()) / RAVEN_FFI_FIXTURE_NAME;
    std::ostringstream out;
    Interpreter interp(out);
    const auto handle = invoke_ffi(interp, "ffi_open", {Value(fixture.string())});
    const auto call = [&](const char* symbol, const char* result, Value types, Value values) {
        return invoke_ffi(interp, "ffi_call", {handle, Value(symbol), Value(result), types, values});
    };
    EXPECT_THROW(call("raven_test_strlen", "int", ffi_array({}), ffi_array({"x"})), RuntimeError);
    EXPECT_THROW(call("raven_test_strlen", "int", ffi_array({"ptr"}), ffi_array({"x"})), RuntimeError);
    EXPECT_THROW(call("raven_test_strlen", "double", ffi_array({"string"}), ffi_array({"x"})), RuntimeError);
    EXPECT_THROW(call("raven_test_strlen", "int", ffi_array({"int"}), ffi_array({1.5})), RuntimeError);
    EXPECT_THROW(call("raven_test_constant", "ptr", ffi_array({}), ffi_array({})), RuntimeError);
    EXPECT_THROW(call("raven_test_multiply", "int", ffi_array({"double", "double"}), ffi_array({2, 3})), RuntimeError);
    EXPECT_THROW(invoke_ffi(interp, "ffi_close", {Value(std::numeric_limits<double>::infinity())}), RuntimeError);
    SandboxConfig sandbox;
    sandbox.enabled = true;
    sandbox.allow_ffi = false;
    interp.set_sandbox(sandbox);
    EXPECT_THROW(call("raven_test_constant", "int", ffi_array({}), ffi_array({})), RuntimeError);
    sandbox.enabled = false;
    interp.set_sandbox(sandbox);
    EXPECT_EQ(call("raven_test_constant", "int", ffi_array({}), ffi_array({})).as_number(), 42);
    EXPECT_TRUE(invoke_ffi(interp, "ffi_close", {handle}).as_bool());
    EXPECT_FALSE(invoke_ffi(interp, "ffi_close", {handle}).as_bool());
    EXPECT_THROW(call("raven_test_constant", "int", ffi_array({}), ffi_array({})), RuntimeError);
}

TEST(InterpreterTest, ForeignFunctionInterfaceCloseDuringActiveCall) {
    const auto fixture = std::filesystem::path(platform::fs_executable_dir()) / RAVEN_FFI_FIXTURE_NAME;
    platform::TemporaryDirectory dir;
    ASSERT_FALSE(dir.path().empty());
    std::ostringstream out;
    Interpreter interp(out);
    const auto handle = invoke_ffi(interp, "ffi_open", {Value(fixture.string())});
    auto worker = std::async(std::launch::async, [handle, path = dir.path().string()]() {
        std::ostringstream worker_out;
        Interpreter worker_interp(worker_out);
        return invoke_ffi(worker_interp, "ffi_call", {handle, "raven_test_block", "int",
            ffi_array({"string"}), ffi_array({Value(path)})}).as_number();
    });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!std::filesystem::exists(dir.path() / "started") &&
           std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    EXPECT_TRUE(std::filesystem::exists(dir.path() / "started"));
    EXPECT_TRUE(invoke_ffi(interp, "ffi_close", {handle}).as_bool());
    { std::ofstream release(dir.path() / "release"); }
    EXPECT_EQ(worker.get(), 42);
}

TEST(InterpreterTest, DualEngineDifferentialParityForInLoops) {
    std::string source =
        "let items = [10, 20, 30];\n"
        "let total = 0;\n"
        "for (let x in items) {\n"
        "    total = total + x;\n"
        "}\n"
        "println(total);\n";

    std::string interp_out = run_code(source);
    std::string vm_out = run_vm_code(source);
    EXPECT_EQ(interp_out, vm_out);
    EXPECT_EQ(interp_out, "60\n");
}

TEST(InterpreterTest, DualEngineDifferentialParityBreakAndContinue) {
    std::string source =
        "let i = 0;\n"
        "let sum = 0;\n"
        "while (i < 10) {\n"
        "    i = i + 1;\n"
        "    if (i == 2) { continue; }\n"
        "    if (i == 5) { break; }\n"
        "    sum = sum + i;\n"
        "}\n"
        "println(sum);\n";

    std::string interp_out = run_code(source);
    std::string vm_out = run_vm_code(source);
    EXPECT_EQ(interp_out, vm_out);
    EXPECT_EQ(interp_out, "8\n"); // 1 + 3 + 4 = 8
}

TEST(InterpreterTest, DualEngineDifferentialParityLambdas) {
    std::string source =
        "let square = fn(x) { return x * x; };\n"
        "println(square(5));\n"
        "let apply = fn(f, val) { return f(val); };\n"
        "println(apply(square, 6));\n";

    std::string interp_out = run_code(source);
    std::string vm_out = run_vm_code(source);
    EXPECT_EQ(interp_out, vm_out);
    EXPECT_EQ(interp_out, "25\n36\n");
}

TEST(InterpreterTest, MemoryManagerModularSubsystem) {
    auto& mm = memory::MemoryManager::instance();
    size_t broken = mm.collect_cycles();
    EXPECT_EQ(broken, 0);

    auto stats = mm.statistics();
    EXPECT_GE(stats.total_collections, 1);
}

TEST(InterpreterTest, ConcurrencyModularSubsystem) {
    auto& cm = ::raven::concurrency::ChannelManager::instance();
    int64_t ch_id = cm.create_channel(2);
    auto ch = cm.get_channel(ch_id);
    EXPECT_NE(ch, nullptr);
    EXPECT_EQ(ch->capacity, 2);
    EXPECT_TRUE(cm.close_channel(ch_id));
    EXPECT_TRUE(ch->closed);

    auto& wgm = ::raven::concurrency::WaitGroupManager::instance();
    int64_t wg_id = wgm.create();
    EXPECT_TRUE(wgm.add(wg_id, 1));
    EXPECT_TRUE(wgm.done(wg_id));
    EXPECT_TRUE(wgm.wait(wg_id));
    // Calling done() when counter is already 0 must throw negative counter exception
    EXPECT_THROW(wgm.done(wg_id), std::runtime_error);

    auto& mm = ::raven::concurrency::MutexManager::instance();
    int64_t m_id = mm.create();
    EXPECT_TRUE(mm.lock(m_id));
    EXPECT_TRUE(mm.unlock(m_id));
}

TEST(InterpreterTest, ManagedHeapAndRootRegistry) {
    raven::runtime::memory::HeapStats stats{};
    EXPECT_EQ(stats.total_objects, 0u);
    EXPECT_EQ(stats.total_alloc_ops, 0u);

    auto& reg = raven::runtime::memory::RootRegistry::instance();
    size_t initial_roots = reg.root_count();
    EXPECT_GE(initial_roots, 0u);

    auto& heap = raven::runtime::memory::ManagedHeap::instance();
    auto hstats = heap.stats();
    EXPECT_GE(hstats.total_alloc_ops, 0u);

    EXPECT_EQ(run_code("let x = [1, 2, 3]; println(len(x));\n"), "3\n");
}

TEST(InterpreterTest, SemanticResolver) {
    raven::semantic::Resolver resolver;

    Lexer lexer("let x = 42; fn foo(a) { return a + x; }");
    auto tokens = lexer.tokenize();
    Parser parser(tokens);
    auto stmts = parser.parse();

    bool ok = resolver.resolve(stmts);
    EXPECT_TRUE(ok);
    EXPECT_FALSE(resolver.has_errors());

    EXPECT_EQ(run_code("let x = 10; println(x);\n"), "10\n");
}

TEST(InterpreterTest, NativeCryptographySHA256AndMD5) {
    EXPECT_EQ(run_code("println(native_sha256(\"hello\"));\n"),
              "2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824\n");
    EXPECT_EQ(run_code("println(native_md5(\"hello\"));\n"),
              "5d41402abc4b2a76b9719d911017c592\n");
    EXPECT_EQ(run_code("import \"stdlib/crypto\"; println(sha256_sum(\"hello\"));\n"),
              "2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824\n");
}

TEST(InterpreterTest, ModularNetHttpPackage) {
    // Verify HTTP modular structures compile and execute in Raven
    std::string code =
        "import \"stdlib/net/http/status\";\n"
        "import \"stdlib/net/http/headers\";\n"
        "import \"stdlib/net/http/response\";\n"
        "println(status_text(STATUS_OK));\n"
        "let h = new_headers();\n"
        "header_set(h, \"Authorization\", \"Bearer test-token\");\n"
        "println(header_get(h, \"authorization\", \"none\"));\n";

    EXPECT_EQ(run_code(code), "OK\nBearer test-token\n");
}

TEST(InterpreterTest, NativeSocketsUDPDatagrams) {
    std::string code =
        "import \"stdlib/net/udp\";\n"
        "let sock = udp_listen(\"127.0.0.1\", 28123);\n"
        "println(sock != nil);\n"
        "let sent = sock.send_to(\"127.0.0.1\", 28123, \"ping-udp\");\n"
        "println(sent > 0);\n"
        "let pkt = sock.recv_from(1024);\n"
        "println(pkt[\"data\"]);\n"
        "println(pkt[\"sender_ip\"]);\n"
        "sock.close();\n";
    EXPECT_EQ(run_code(code), "true\ntrue\nping-udp\n127.0.0.1\n");
}

TEST(InterpreterTest, NativeSocketsTCPCommunication) {
    std::string code =
        "import \"stdlib/net/tcp\";\n"
        "let srv = tcp_listen(\"127.0.0.1\", 0);\n"
        "println(srv != nil);\n"
        "spawn(fn() {\n"
        "    if (!srv.poll(2000)) { return; }\n"
        "    let conn = srv.accept();\n"
        "    if (conn != nil) {\n"
        "        let msg = conn.read(1024);\n"
        "        conn.write(\"pong:\" + msg);\n"
        "        conn.close();\n"
        "    }\n"
        "});\n"
        "let cli = tcp_dial(\"127.0.0.1\", srv.port, 2000);\n"
        "println(cli != nil);\n"
        "cli.write(\"hello\");\n"
        "let resp = cli.read(1024);\n"
        "println(resp);\n"
        "cli.close();\n"
        "srv.close();\n"
        "println(net_tcp_local_port(srv.fd));\n";
    EXPECT_EQ(run_code(code), "true\ntrue\npong:hello\n-1\n");
}

TEST(InterpreterTest, NetHttpCookiesAndErrors) {
    std::string code =
        "import \"stdlib/net/http/cookies\";\n"
        "import \"stdlib/net/http/errors\";\n"
        "let c = parse_cookies(\"session=xyz123; user=alice\");\n"
        "println(cookie_get(c, \"session\", \"\"));\n"
        "println(cookie_get(c, \"user\", \"\"));\n"
        "let formatted = format_cookie(\"token\", \"secret\", {\"path\": \"/api\", \"http_only\": true});\n"
        "println(formatted);\n"
        "let err = not_found_error(\"User missing\");\n"
        "println(err[\"status\"]);\n"
        "println(err[\"message\"]);\n";
    EXPECT_EQ(run_code(code),
              "xyz123\n"
              "alice\n"
              "token=secret; Path=/api; HttpOnly\n"
              "404\n"
              "User missing\n");
}

TEST(InterpreterTest, NetHttpServerRequestParsing) {
    std::string code =
        "import \"stdlib/net/http/server\";\n"
        "let raw = \"POST /items?sort=desc HTTP/1.1\\r\\n\" +\n"
        "          \"Host: localhost:8080\\r\\n\" +\n"
        "          \"Content-Type: application/json\\r\\n\" +\n"
        "          \"Cookie: sid=123\\r\\n\" +\n"
        "          \"\\r\\n\" +\n"
        "          \"{\\\"name\\\": \\\"raven\\\"}\";\n"
        "let req = parse_http_request(raw);\n"
        "println(req[\"method\"]);\n"
        "println(req[\"path\"]);\n"
        "println(req[\"query\"]);\n"
        "println(req[\"cookies\"][\"sid\"]);\n"
        "println(req[\"json\"][\"name\"]);\n";
    EXPECT_EQ(run_code(code), "POST\n/items\nsort=desc\n123\nraven\n");
}

TEST(InterpreterTest, StdlibCoreResultAndOption) {
    std::string code =
        "import \"stdlib/core/result\";\n"
        "import \"stdlib/core/option\";\n"
        "let r1 = Ok(100);\n"
        "println(r1.is_ok());\n"
        "println(r1.unwrap());\n"
        "let r2 = Err(\"failed\");\n"
        "println(r2.is_err());\n"
        "println(r2.unwrap_or(42));\n"
        "let o1 = Some(\"raven\");\n"
        "println(o1.is_some());\n"
        "println(o1.unwrap());\n"
        "let o2 = None();\n"
        "println(o2.is_none());\n"
        "println(o2.unwrap_or(\"fallback\"));\n";
    EXPECT_EQ(run_code(code),
              "true\n"
              "100\n"
              "true\n"
              "42\n"
              "true\n"
              "raven\n"
              "true\n"
              "fallback\n");
}

TEST(InterpreterTest, StdlibModularCollections) {
    std::string code =
        "import \"stdlib/collections/stack\";\n"
        "import \"stdlib/collections/queue\";\n"
        "import \"stdlib/collections/set\";\n"
        "let st = new_stack();\n"
        "st.push(10);\n"
        "st.push(20);\n"
        "println(st.pop());\n"
        "println(st.peek());\n"
        "let q = new_queue();\n"
        "q.enqueue(\"first\");\n"
        "q.enqueue(\"second\");\n"
        "println(q.dequeue());\n"
        "println(q.peek());\n"
        "let s = new_set();\n"
        "s.add(\"alpha\");\n"
        "s.add(\"beta\");\n"
        "println(s.has(\"alpha\"));\n"
        "println(s.size());\n";
    EXPECT_EQ(run_code(code),
              "20\n"
              "10\n"
              "first\n"
              "second\n"
              "true\n"
              "2\n");
}

TEST(InterpreterTest, ArrayAndMapDestructuring) {
    std::string code =
        "let [x, y, z] = [10, 20, 30];\n"
        "println(x);\n"
        "println(y);\n"
        "println(z);\n"
        "let {name, role} = {\"name\": \"Raven\", \"role\": \"Compiler\"};\n"
        "println(name);\n"
        "println(role);\n";
    EXPECT_EQ(run_code(code), "10\n20\n30\nRaven\nCompiler\n");
}

TEST(InterpreterTest, VariadicFunctionsAndLambdas) {
    std::string code =
        "fn collect_all(...items) {\n"
        "    return items;\n"
        "}\n"
        "let res1 = collect_all(1, 2, 3);\n"
        "println(len(res1));\n"
        "println(res1[0] + res1[1] + res1[2]);\n"
        "fn prefix_log(prefix, ...words) {\n"
        "    return prefix + \": \" + join(words, \" \");\n"
        "}\n"
        "println(prefix_log(\"INFO\", \"System\", \"online\", \"and\", \"ready\"));\n"
        "let lam = fn(first, ...rest) {\n"
        "    return first + len(rest);\n"
        "};\n"
        "println(lam(10, 1, 2, 3));\n";
    EXPECT_EQ(run_code(code), "3\n6\nINFO: System online and ready\n13\n");
}

TEST(InterpreterTest, StdlibConfigEnvParsing) {
    std::string code =
        "import \"stdlib/config\";\n"
        "let env_str = \"# database config\\nPORT=8080\\nDEBUG=true\\nNAME=\\\"Raven Server\\\"\\n\";\n"
        "let parsed = parse_env_content(env_str);\n"
        "println(parsed[\"PORT\"]);\n"
        "println(parsed[\"DEBUG\"]);\n"
        "println(parsed[\"NAME\"]);\n";
    EXPECT_EQ(run_code(code), "8080\ntrue\nRaven Server\n");
}

TEST(InterpreterTest, AdvancedCollectionsDequeAndPriorityQueue) {
    std::string code =
        "import \"stdlib/collections\";\n"
        "let dq = create_deque();\n"
        "dq.push_back(10);\n"
        "dq.push_front(5);\n"
        "dq.push_back(20);\n"
        "println(dq.pop_front());\n"
        "println(dq.pop_back());\n"
        "println(dq.size());\n"
        "let pq = create_priority_queue();\n"
        "pq.push(\"low\", 10);\n"
        "pq.push(\"critical\", 1);\n"
        "pq.push(\"medium\", 5);\n"
        "println(pq.pop());\n"
        "println(pq.pop());\n";
    EXPECT_EQ(run_code(code), "5\n20\n1\ncritical\nmedium\n");
}

TEST(InterpreterTest, AdvancedCollectionsLinkedListAndBST) {
    std::string code =
        "import \"stdlib/collections\";\n"
        "let ll = create_linked_list();\n"
        "ll.push_back(\"a\");\n"
        "ll.push_front(\"z\");\n"
        "ll.push_back(\"b\");\n"
        "println(ll.get(0));\n"
        "println(ll.get(1));\n"
        "println(ll.size());\n"
        "let bst = create_bst();\n"
        "bst.insert(50);\n"
        "bst.insert(20);\n"
        "bst.insert(80);\n"
        "bst.insert(10);\n"
        "println(bst.contains(20));\n"
        "println(bst.contains(99));\n"
        "println(bst.min());\n"
        "println(bst.max());\n";
    EXPECT_EQ(run_code(code), "z\na\n3\ntrue\nfalse\n10\n80\n");
}

TEST(InterpreterTest, AdvancedCollectionsTrieAndRingBuffer) {
    std::string code =
        "import \"stdlib/collections\";\n"
        "let trie = create_trie();\n"
        "trie.insert(\"raven\");\n"
        "trie.insert(\"ravine\");\n"
        "trie.insert(\"rapid\");\n"
        "println(trie.contains(\"raven\"));\n"
        "println(trie.starts_with(\"rav\"));\n"
        "let rb = create_ring_buffer(3);\n"
        "rb.push(1);\n"
        "rb.push(2);\n"
        "rb.push(3);\n"
        "rb.push(4);\n"
        "println(rb.size());\n"
        "println(rb.pop());\n"
        "println(rb.pop());\n";
    EXPECT_EQ(run_code(code), "true\ntrue\n3\n2\n3\n");
}

TEST(InterpreterTest, NativeHMACSHA256StandardVector) {
    std::string code =
        "import \"stdlib/crypto\";\n"
        "let sig = hmac_sha256(\"secret_key\", \"The quick brown fox jumps over the lazy dog\");\n"
        "println(sig);\n";
    EXPECT_EQ(run_code(code), "31fd15fa0f61fd40dc09d919d4aa5b4141a0b27c1d51e74a6789a890aaaa187c\n");
}

TEST(InterpreterTest, ModernCleanSyntaxOptionalSemicolonsAndParens) {
    std::string code =
        "let a = 10\n"
        "let b = 20\n"
        "let sum = a + b\n"
        "if sum > 25 {\n"
        "    println(\"Sum is\", sum)\n"
        "}\n"
        "let items = [1, 2, 3]\n"
        "for x in items {\n"
        "    if x == 2 {\n"
        "        println(\"found\", x)\n"
        "    }\n"
        "}\n";
    EXPECT_EQ(run_code(code), "Sum is 30\nfound 2\n");
}

TEST(InterpreterTest, VariadicPrintWithMultipleArguments) {
    std::string code =
        "println(\"Alpha\", 42, true, [1, 2]);\n"
        "println();\n"
        "println(\"End\");\n";
    EXPECT_EQ(run_code(code), "Alpha 42 true [1, 2]\n\nEnd\n");
}

TEST(InterpreterTest, NativeSliceSyntaxArraysAndStrings) {
    std::string code =
        "let arr = [10, 20, 30, 40, 50];\n"
        "let sub = arr[1:4];\n"
        "println(sub[0]);\n"
        "println(sub[2]);\n"
        "let front = arr[:2];\n"
        "println(len(front));\n"
        "let back = arr[3:];\n"
        "println(back[0]);\n"
        "let s = \"HelloRaven\";\n"
        "println(s[0:5]);\n"
        "println(s[5:]);\n";
    EXPECT_EQ(run_code(code), "20\n40\n2\n40\nHello\nRaven\n");
}

TEST(InterpreterTest, TypeAnnotationsGradualTyping) {
    std::string valid_code =
        "let n: Number = 100;\n"
        "let s: String = \"TypeSafe\";\n"
        "let b: Bool = true;\n"
        "let arr: Array = [1, 2];\n"
        "fn mult(x: Number, y: Number): Number {\n"
        "    return x * y;\n"
        "}\n"
        "println(n, s, b, len(arr), mult(3, 4));\n";
    EXPECT_EQ(run_code(valid_code), "100 TypeSafe true 2 12\n");

    std::string invalid_code = "let x: Number = \"bad\";\n";
    EXPECT_THROW(run_code(invalid_code), RuntimeError);
}

TEST(InterpreterTest, NativeWebFrameworkAndDSL) {
    std::string code =
        "import \"stdlib/web/html\";\n"
        "import \"stdlib/web/template\";\n"
        "let el = div_el({\"class\": \"card\"}, [h1_el({}, \"Title\"), p_el({}, \"Body\")]);\n"
        "println(el);\n"
        "let tmpl = render_template(\"Hello {{ user }}!\", {\"user\": \"World\"});\n"
        "println(tmpl);\n";
    EXPECT_EQ(run_code(code), "<div class=\"card\"><h1>Title</h1><p>Body</p></div>\nHello World!\n");
}

TEST(InterpreterTest, ResultAndOptionMonadTypes) {
    std::string code =
        "import \"stdlib/result\";\n"
        "import \"stdlib/option\";\n"
        "let ok_res = Ok(100);\n"
        "let err_res = Err(\"failed\");\n"
        "println(is_ok(ok_res));\n"
        "println(is_err(err_res));\n"
        "println(unwrap(ok_res));\n"
        "println(unwrap_or(err_res, 0));\n"
        "let opt_some = Some(\"Raven\");\n"
        "let opt_none = None();\n"
        "println(is_some(opt_some));\n"
        "println(is_none(opt_none));\n"
        "println(option_unwrap(opt_some));\n"
        "println(option_unwrap_or(opt_none, \"fallback\"));\n";
    EXPECT_EQ(run_code(code), "true\ntrue\n100\n0\ntrue\ntrue\nRaven\nfallback\n");
}

TEST(InterpreterTest, UnquotedMapKeysAndShorthand) {
    std::string source =
        "let data = 1;\n"
        "let next = 2;\n"
        "let node = { data, next };\n"
        "println(node.data);\n"
        "println(node.next);\n"
        "let named = { data: 10, next: 20 };\n"
        "println(named.data);\n"
        "println(named.next);\n"
        "let quoted = { \"data\": 7 };\n"
        "println(quoted.data);\n";
    EXPECT_EQ(run_code(source), "1\n2\n10\n20\n7\n");
}

TEST(InterpreterTest, ThisInObjectMethods) {
    std::string source =
        "fn make_box(value) {\n"
        "    return {\n"
        "        data: value,\n"
        "        get: fn() { return this.data; },\n"
        "        set: fn(v) { this.data = v; }\n"
        "    };\n"
        "}\n"
        "let box = make_box(42);\n"
        "println(box.get());\n"
        "box.set(99);\n"
        "println(box.data);\n"
        "println(box.get());\n";
    EXPECT_EQ(run_code(source), "42\n99\n99\n");
}

TEST(InterpreterTest, JavaStyleClass) {
    std::string source =
        "class IntNode {\n"
        "    data\n"
        "    next\n"
        "    IntNode(data) {\n"
        "        this.data = data\n"
        "        this.next = nil\n"
        "    }\n"
        "    IntNode(data, next) {\n"
        "        this.data = data\n"
        "        this.next = next\n"
        "    }\n"
        "    setNext(next) { this.next = next }\n"
        "    getNext() { return this.next }\n"
        "    getData() { return this.data }\n"
        "    setData(data) { this.data = data }\n"
        "    toString() {\n"
        "        return \"Node{data=\" + str(this.data) + \", next=\" + str(this.next) + \"}\"\n"
        "    }\n"
        "}\n"
        "let tail = IntNode(2)\n"
        "let head = IntNode(1, tail)\n"
        "println(head.getData())\n"
        "println(head.getNext().getData())\n"
        "head.setData(9)\n"
        "println(head.getData())\n"
        "println(head is IntNode)\n"
        "println(head.toString())\n";
    EXPECT_EQ(run_code(source), "1\n2\n9\ntrue\nNode{data=9, next=Node{data=2, next=nil}}\n");
}

TEST(InterpreterTest, ArrowFunctionsAndMethodShorthand) {
    std::string source =
        "let double = x => x * 2;\n"
        "println(double(21));\n"
        "let add = (a, b) => a + b;\n"
        "println(add(2, 3));\n"
        "let box = {\n"
        "    data: 1,\n"
        "    get() { return this.data; },\n"
        "    set(v) { this.data = v; }\n"
        "};\n"
        "println(box.get());\n"
        "box.set(9);\n"
        "println(box.get());\n"
        "let evens = filter([1, 2, 3, 4], x => x % 2 == 0);\n"
        "println(evens[0]);\n"
        "println(evens[1]);\n";
    EXPECT_EQ(run_code(source), "42\n5\n1\n9\n2\n4\n");
}

TEST(InterpreterTest, DotAccessInsteadOfBrackets) {
    std::string source =
        "let node = { val: 5, left: nil, right: nil };\n"
        "println(node.val);\n"
        "node.val = 8;\n"
        "println(node.val);\n";
    EXPECT_EQ(run_code(source), "5\n8\n");
}

TEST(InterpreterTest, ClassInheritanceBasic) {
    std::string source =
        "class Animal {\n"
        "    fn speak() { return this.name + \" makes a sound\"; }\n"
        "    Animal(name) { this.name = name; }\n"
        "}\n"
        "class Dog extends Animal {\n"
        "    fn speak() { return this.name + \" barks!\"; }\n"
        "    Dog(name) { super(name); }\n"
        "}\n"
        "let a = Animal(\"Cat\");\n"
        "println(a.speak());\n"
        "let d = Dog(\"Rex\");\n"
        "println(d.speak());\n"
        "println(d.name);\n";
    EXPECT_EQ(run_code(source), "Cat makes a sound\nRex barks!\nRex\n");
}

TEST(InterpreterTest, ClassInheritanceMultiLevel) {
    std::string source =
        "class A {\n"
        "    A(x) { this.x = x; }\n"
        "    fn val() { return this.x; }\n"
        "}\n"
        "class B extends A {\n"
        "    B(x, y) { super(x); this.y = y; }\n"
        "    fn val() { return this.x + this.y; }\n"
        "}\n"
        "class C extends B {\n"
        "    C(x, y, z) { super(x, y); this.z = z; }\n"
        "    fn val() { return this.x + this.y + this.z; }\n"
        "}\n"
        "let c = C(1, 2, 3);\n"
        "println(c.val());\n"
        "println(c.x);\n"
        "println(c.y);\n"
        "println(c.z);\n";
    EXPECT_EQ(run_code(source), "6\n1\n2\n3\n");
}

TEST(InterpreterTest, ClassStaticMethods) {
    std::string source =
        "class MathHelper {\n"
        "    static fn square(x) { return x * x; }\n"
        "    static fn cube(x) { return x * x * x; }\n"
        "    static fn add(a, b) { return a + b; }\n"
        "}\n"
        "println(MathHelper.square(5));\n"
        "println(MathHelper.cube(3));\n"
        "println(MathHelper.add(10, 20));\n";
    EXPECT_EQ(run_code(source), "25\n27\n30\n");
}

TEST(InterpreterTest, SuperMethodCall) {
    std::string source =
        "class Shape {\n"
        "    Shape(color) { this.color = color; }\n"
        "    fn describe() { return \"A \" + this.color + \" shape\"; }\n"
        "}\n"
        "class Circle extends Shape {\n"
        "    Circle(color, radius) { super(color); this.radius = radius; }\n"
        "    fn describe() { return super.describe() + \" (circle)\"; }\n"
        "}\n"
        "let c = Circle(\"red\", 5);\n"
        "println(c.describe());\n"
        "println(c.color);\n"
        "println(c.radius);\n";
    EXPECT_EQ(run_code(source), "A red shape (circle)\nred\n5\n");
}

TEST(InterpreterTest, InputPromptAndIntParsing) {
    std::string source =
        "let n = int(\"42\");\n"
        "println(n * 2);\n"
        "let f = int(\"123.45\");\n"
        "println(f);\n";
    EXPECT_EQ(run_code(source), "84\n123\n");
}

TEST(InterpreterTest, TypeConversionsPythonStyle) {
    std::string source =
        "let f = float(\"3.14\");\n"
        "println(f);\n"
        "let b1 = bool(\"true\");\n"
        "let b2 = bool(\"false\");\n"
        "println(b1);\n"
        "println(b2);\n"
        "let a = array(\"cat\");\n"
        "println(len(a));\n"
        "println(a[0]);\n"
        "let d = dict([[\"x\", 10], [\"y\", 20]]);\n"
        "println(d.x + d.y);\n";
    EXPECT_EQ(run_code(source), "3.14\ntrue\nfalse\n3\nc\n30\n");
}

TEST(InterpreterTest, AsyncAwaitBasic) {
    EXPECT_EQ(run_code(
        "async fn compute(x) {\n"
        "    return x * 2;\n"
        "}\n"
        "let ch = compute(21);\n"
        "let result = await ch;\n"
        "println(result);\n"
    ), "42\n");
}

TEST(InterpreterTest, AsyncFnReturnsString) {
    EXPECT_EQ(run_code(
        "async fn greet(name) {\n"
        "    return \"Hello, \" + name + \"!\";\n"
        "}\n"
        "let ch = greet(\"Raven\");\n"
        "println(await ch);\n"
    ), "Hello, Raven!\n");
}

TEST(InterpreterTest, MultipleAsyncCalls) {
    EXPECT_EQ(run_code(
        "async fn double(x) {\n"
        "    return x * 2;\n"
        "}\n"
        "let a = double(10);\n"
        "let b = double(20);\n"
        "println(await a + await b);\n"
    ), "60\n");
}

TEST(InterpreterTest, UsingNormalExit) {
    std::string source =
        "let closed = false;\n"
        "let res = {\n"
        "    \"close\": fn() { closed = true; }\n"
        "};\n"
        "using r = res {\n"
        "    println(\"inside\");\n"
        "}\n"
        "println(closed);\n";
    EXPECT_EQ(run_code(source), "inside\ntrue\n");
}

TEST(InterpreterTest, UsingEarlyReturn) {
    std::string source =
        "let closed = false;\n"
        "let res = {\n"
        "    \"close\": fn() { closed = true; }\n"
        "};\n"
        "fn test_ret() {\n"
        "    using r = res {\n"
        "        return \"early\";\n"
        "    }\n"
        "}\n"
        "let res_val = test_ret();\n"
        "println(res_val);\n"
        "println(closed);\n";
    EXPECT_EQ(run_code(source), "early\ntrue\n");
}

TEST(InterpreterTest, UsingExceptionUnwinding) {
    std::string source =
        "let closed = false;\n"
        "let res = {\n"
        "    \"close\": fn() { closed = true; }\n"
        "};\n"
        "try {\n"
        "    using r = res {\n"
        "        throw \"something failed\";\n"
        "    }\n"
        "} catch (e) {\n"
        "    println(e);\n"
        "}\n"
        "println(closed);\n";
    EXPECT_EQ(run_code(source), "something failed\ntrue\n");
}

TEST(InterpreterTest, UsingNestedMultiCleanupContinuesOnFailure) {
    std::string source =
        "let log = [];\n"
        "let res1 = { \"close\": fn() { push(log, \"closed 1\"); } };\n"
        "let res2 = { \"close\": fn() { push(log, \"closed 2\"); throw \"fail 2\"; } };\n"
        "try {\n"
        "    using r1 = res1 {\n"
        "        using r2 = res2 {\n"
        "            push(log, \"inside\");\n"
        "        }\n"
        "    }\n"
        "} catch (e) {\n"
        "    push(log, \"caught: \" + str(e));\n"
        "}\n"
        "println(len(log));\n"
        "println(log[0]);\n"
        "println(log[1]);\n"
        "println(log[2]);\n"
        "println(log[3]);\n";
    EXPECT_EQ(run_code(source), "4\ninside\nclosed 2\nclosed 1\ncaught: fail 2\n");
}

TEST(InterpreterTest, UsingLoopBreakAndContinue) {
    std::string source =
        "let close_count = 0;\n"
        "fn make_res() {\n"
        "    return { \"close\": fn() { close_count += 1; } };\n"
        "}\n"
        "let i = 0;\n"
        "while (i < 3) {\n"
        "    i += 1;\n"
        "    using r = make_res() {\n"
        "        if (i == 1) { continue; }\n"
        "        if (i == 2) { break; }\n"
        "    }\n"
        "}\n"
        "println(close_count);\n";
    EXPECT_EQ(run_code(source), "2\n");
}

TEST(InterpreterTest, UsingMultipleCleanupBothFailPreservesPrimaryAndRunsAll) {
    std::string source =
        "let log = [];\n"
        "let res1 = { \"close\": fn() { push(log, \"res1 close attempt\"); throw \"err 1\"; } };\n"
        "let res2 = { \"close\": fn() { push(log, \"res2 close attempt\"); throw \"err 2\"; } };\n"
        "try {\n"
        "    using r1 = res1 {\n"
        "        using r2 = res2 {\n"
        "            push(log, \"work done\");\n"
        "        }\n"
        "    }\n"
        "} catch (e) {\n"
        "    push(log, \"primary: \" + str(e));\n"
        "}\n"
        "println(len(log));\n"
        "println(log[0]);\n"
        "println(log[1]);\n"
        "println(log[2]);\n"
        "println(log[3]);\n";
    EXPECT_EQ(run_code(source), "4\nwork done\nres2 close attempt\nres1 close attempt\nprimary: err 2\n");
}

TEST(InterpreterTest, MoveTransfersValueAndInvalidatesSource) {
    std::string source =
        "let a = \"hello\";\n"
        "let b = move a;\n"
        "println(b);\n";
    EXPECT_EQ(run_code(source), "hello\n");
}

TEST(InterpreterTest, MoveUseAfterMoveThrowsRuntimeError) {
    std::string source =
        "let a = 123;\n"
        "let b = move a;\n"
        "println(a);\n";
    EXPECT_THROW(run_code(source), RuntimeError);
}

TEST(InterpreterTest, DoubleMoveThrowsRuntimeError) {
    std::string source =
        "let a = 123;\n"
        "let b = move a;\n"
        "let c = move a;\n";
    EXPECT_THROW(run_code(source), RuntimeError);
}

TEST(InterpreterTest, MoveReassignmentRevivesVariable) {
    std::string source =
        "let a = 10;\n"
        "let b = move a;\n"
        "a = 20;\n"
        "println(a + b);\n";
    EXPECT_EQ(run_code(source), "30\n");
}

TEST(InterpreterTest, MoveInsideUsingSuppressesRAIICleanup) {
    std::string source =
        "let closed = false;\n"
        "let res = { \"close\": fn() { closed = true; } };\n"
        "fn take_res() {\n"
        "    using r = res {\n"
        "        return move r;\n"
        "    }\n"
        "}\n"
        "let r2 = take_res();\n"
        "println(closed);\n"
        "r2.close();\n"
        "println(closed);\n";
    EXPECT_EQ(run_code(source), "false\ntrue\n");
}




// A large constant pool used to silently truncate the type-name index to 8 bits.
TEST(InterpreterTest, BytecodeTypeChecksBeyond256Constants) {
    std::string source;
    for (int i = 0; i < 300; ++i)
        source += "let unique_" + std::to_string(i) + " = " + std::to_string(i) + ";\n";
    source += "println(42 is Number);\nprintln(\"x\" is Number);\nprintln(\"x\" is String);\n";
    EXPECT_EQ(run_code(source), "true\nfalse\ntrue\n");
    EXPECT_EQ(run_vm_code(source), "true\nfalse\ntrue\n");

    Lexer lexer(source);
    Parser parser(lexer.tokenize());
    Chunk original;
    Compiler compiler(original);
    ASSERT_TRUE(compiler.compile(parser.parse()));
    ASSERT_TRUE(BytecodeVerifier::verify(original).is_valid);
    std::stringstream bytes(std::ios::in | std::ios::out | std::ios::binary);
    ASSERT_TRUE(BytecodeSerializer::serialize(original, bytes));
    Chunk loaded;
    ASSERT_TRUE(BytecodeSerializer::deserialize(bytes, loaded));
    ASSERT_TRUE(BytecodeVerifier::verify(loaded).is_valid);
    std::ostringstream out;
    VM vm(out);
    EXPECT_EQ(vm.run(loaded), InterpretResult::Ok);
    EXPECT_EQ(out.str(), "true\nfalse\ntrue\n");
}

TEST(InterpreterTest, BytecodeVerifierRejectsBranchIntoOperand) {
    Chunk chunk;
    chunk.add_constant(Value(1.0));
    chunk.write_op(OpCode::Jump, 1);
    chunk.write(0, 1);
    chunk.write(1, 1);
    chunk.write_op(OpCode::Constant, 1);
    chunk.write(0, 1);
    chunk.write_op(OpCode::Return, 1);
    EXPECT_FALSE(BytecodeVerifier::verify(chunk).is_valid);
    std::ostringstream out;
    VM vm(out);
    EXPECT_EQ(vm.run(chunk), InterpretResult::RuntimeError);
}

TEST(InterpreterTest, BytecodeVerifierRejectsLoopIntoOperand) {
    Chunk chunk;
    chunk.add_constant(Value(1.0));
    chunk.write_op(OpCode::Constant, 1);
    chunk.write(0, 1);
    chunk.write_op(OpCode::Loop, 1);
    chunk.write(0, 1);
    chunk.write(4, 1);
    EXPECT_FALSE(BytecodeVerifier::verify(chunk).is_valid);
}

TEST(InterpreterTest, BytecodeVerifierRejectsInvalidFunctionEntryAndArity) {
    Chunk chunk;
    chunk.write_op(OpCode::Return, 1);
    chunk.add_constant(Value(std::make_shared<BytecodeFunction>("bad", 0, 1)));
    EXPECT_FALSE(BytecodeVerifier::verify(chunk).is_valid);
    chunk.constants.clear();
    chunk.add_constant(Value(std::make_shared<BytecodeFunction>("bad", 256, 0)));
    EXPECT_FALSE(BytecodeVerifier::verify(chunk).is_valid);
}

TEST(InterpreterTest, BytecodeVerifierRejectsInvalidLineTableAndGlobalName) {
    Chunk chunk;
    chunk.code.push_back(static_cast<uint8_t>(OpCode::Return));
    EXPECT_FALSE(BytecodeVerifier::verify(chunk).is_valid);
    chunk.code.clear();
    chunk.add_constant(Value(123.0));
    chunk.write_op(OpCode::GetGlobal, 1);
    chunk.write(0, 1);
    EXPECT_FALSE(BytecodeVerifier::verify(chunk).is_valid);
}

TEST(InterpreterTest, BytecodeVMRejectsInvalidLocalSlot) {
    Chunk chunk;
    chunk.write_op(OpCode::GetLocal, 1);
    chunk.write(255, 1);
    chunk.write_op(OpCode::Return, 1);
    std::ostringstream out;
    VM vm(out);
    EXPECT_EQ(vm.run(chunk), InterpretResult::RuntimeError);
}

TEST(InterpreterTest, BytecodeDeserializerRejectsMalformedLengthsAndTypes) {
    const auto reject = [](std::string suffix, uint32_t count) {
        std::stringstream bytes(std::ios::in | std::ios::out | std::ios::binary);
        const uint32_t magic = BytecodeSerializer::MAGIC;
        const uint32_t version = BytecodeSerializer::VERSION;
        bytes.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
        bytes.write(reinterpret_cast<const char*>(&version), sizeof(version));
        bytes.write(reinterpret_cast<const char*>(&count), sizeof(count));
        bytes << suffix;
        Chunk existing;
        existing.write_op(OpCode::Return, 9);
        EXPECT_FALSE(BytecodeSerializer::deserialize(bytes, existing));
        ASSERT_EQ(existing.code.size(), 1u);
        EXPECT_EQ(existing.lines[0], 9);
    };
    reject(std::string(1, static_cast<char>(255)), 1);
    reject(std::string("\x01\x02", 2), 1);
    const uint32_t huge = 0xffffffffu;
    const std::string length(reinterpret_cast<const char*>(&huge), sizeof(huge));
    reject(std::string(1, '\x03') + length, 1); // truncated string
    reject(length, 0); // truncated bytecode
    reject("", huge); // out-of-range constant count
}

TEST(InterpreterTest, BytecodeLargeCollectionLiteralsAndDuplicateMapKeys) {
    std::string source = "let values = [";
    for (int i = 0; i < 300; ++i) {
        if (i != 0) source += ",";
        source += std::to_string(i);
    }
    source += "];\nlet mapping = {";
    for (int i = 0; i < 300; ++i) {
        if (i != 0) source += ",";
        source += "\"key" + std::to_string(i) + "\":" + std::to_string(i);
    }
    source += ", \"key0\": 999};\n";
    source += "println(len(values));\nprintln(values[299]);\nprintln(len(mapping));\n"
              "println(mapping[\"key299\"]);\nprintln(mapping[\"key0\"]);\n"
              "println({\"k\": 1, \"k\": 2}[\"k\"]);\n";
    const std::string expected = "300\n299\n300\n299\n999\n2\n";
    EXPECT_EQ(run_code(source), expected);
    EXPECT_EQ(run_vm_code(source), expected);
}

TEST(InterpreterTest, BytecodeRejectsTruncatedOrOversizedCollectionOperand) {
    Chunk chunk;
    chunk.write_op(OpCode::BuildArrayLong, 1);
    chunk.write(255, 1);
    EXPECT_FALSE(BytecodeVerifier::verify(chunk).is_valid);
    chunk.write(255, 1);
    chunk.write(255, 1);
    chunk.write_op(OpCode::Return, 1);
    ASSERT_TRUE(BytecodeVerifier::verify(chunk).is_valid);
    std::ostringstream out;
    VM vm(out);
    EXPECT_EQ(vm.run(chunk), InterpretResult::RuntimeError);
}

TEST(InterpreterTest, BytecodeCompilerRejectsUnsupportedFeaturesWithoutPartialOutput) {
    const std::vector<std::string> sources = {
        "fn greet(name = \"world\") { return name; }\nprintln(greet());",
        "fn outer(){fn inner(x=1){return x;}return inner;}println(outer()());",
        "try { throw \"oops\"; } catch (err) { println(err); }",
    };
    for (const auto& source : sources) {
        Lexer lexer(source);
        Parser parser(lexer.tokenize());
        auto statements = parser.parse();
        ASSERT_FALSE(parser.has_error()) << source;
        Chunk chunk;
        Compiler compiler(chunk);
        EXPECT_FALSE(compiler.compile(statements)) << source;
        EXPECT_NE(compiler.error_message().find("interpreter"), std::string::npos);
        EXPECT_TRUE(chunk.code.empty());
    }
}

TEST(InterpreterTest, BytecodeCompilerRejectsOversizedJumpInsteadOfTruncating) {
    std::string source = "if (true) {\n";
    for (int i = 0; i < 17000; ++i) source += "println(1);\n";
    source += "}\n";
    Lexer lexer(source);
    Parser parser(lexer.tokenize());
    auto statements = parser.parse();
    ASSERT_FALSE(parser.has_error());
    Chunk chunk;
    Compiler compiler(chunk);
    EXPECT_FALSE(compiler.compile(statements));
    EXPECT_NE(compiler.error_message().find("branch"), std::string::npos);
    EXPECT_TRUE(chunk.code.empty());
}


TEST(InterpreterTest, FileIOPreservesBytesAndReportsFailure) {
    raven::platform::TemporaryDirectory temp;
    ASSERT_FALSE(temp.path().empty());
    const auto file = (temp.path() / "binary file with spaces").string();
    const std::string bytes("a\r\nb\0c\x1a", 7);
    const std::string tail("\n\r\0", 3);
    std::ostringstream out;
    Interpreter interpreter(out);
    auto invoke = [&](const std::string& name, std::vector<Value> arguments) {
        const auto method = interpreter.globals()->get(Token{TokenType::Identifier, name, 1, 1});
        return method.as_callable()->call(interpreter, arguments);
    };
    EXPECT_TRUE(invoke("write_file", {Value(file), Value(bytes)}).as_bool());
    EXPECT_TRUE(invoke("append_file", {Value(file), Value(tail)}).as_bool());
    const auto read = invoke("read_file", {Value(file)});
    ASSERT_TRUE(read.is_string());
    EXPECT_EQ(read.as_string(), bytes + tail);
    std::ifstream raw(file, std::ios::binary);
    std::ostringstream contents;
    contents << raw.rdbuf();
    EXPECT_EQ(contents.str(), bytes + tail);
    EXPECT_TRUE(invoke("read_file", {Value(file + ".missing")}).is_nil());
    const auto missing = (temp.path() / "missing" / "file").string();
    EXPECT_FALSE(invoke("write_file", {Value(missing), Value(bytes)}).as_bool());
    EXPECT_FALSE(invoke("append_file", {Value(missing), Value(bytes)}).as_bool());
}


namespace {
// Recreate the original serializer's layout independent of the VM's current
// opcode enum. The old compiler used the same host-endian header and pool.
std::string legacy_fixture(uint32_t version, const Chunk& chunk) {
    std::ostringstream stream(std::ios::binary);
    EXPECT_TRUE(BytecodeSerializer::serialize(chunk, stream));
    std::string bytes = stream.str();
    bytes.replace(sizeof(uint32_t), sizeof(version),
                  reinterpret_cast<const char*>(&version), sizeof(version));
    return bytes;
}
} // namespace

TEST(InterpreterTest, BytecodeV2RejectsAmbiguousV1AndUnknownVersions) {
    Chunk current;
    current.write_op(OpCode::Return, 1);
    std::ostringstream stream(std::ios::binary);
    ASSERT_TRUE(BytecodeSerializer::serialize(current, stream));
    const auto data = stream.str();
    uint32_t version = 0;
    std::memcpy(&version, data.data() + sizeof(uint32_t), sizeof(version));
    EXPECT_EQ(version, 2u);

    for (const uint32_t old_version : {1u, 3u, 0xffffffffu}) {
        std::istringstream input(legacy_fixture(old_version, current), std::ios::binary);
        Chunk existing;
        existing.write_op(OpCode::Return, 9);
        std::string error;
        EXPECT_FALSE(BytecodeSerializer::deserialize(input, existing, LegacyBytecodeDialect::Reject, &error));
        EXPECT_NE(error.find(old_version == 1 ? "Ambiguous" : "Unsupported"), std::string::npos);
        ASSERT_EQ(existing.lines.size(), 1u);
        EXPECT_EQ(existing.lines[0], 9);
    }

    std::istringstream v2(data, std::ios::binary);
    Chunk loaded;
    std::string error;
    EXPECT_FALSE(BytecodeSerializer::deserialize(v2, loaded, LegacyBytecodeDialect::Release120, &error));
    EXPECT_NE(error.find("only valid"), std::string::npos);
}

TEST(InterpreterTest, ExplicitRelease120TranslationPreservesOperandsAndJumpTargets) {
    // Old raw opcode IDs, independent of the current enum:
    // Constant 19, DefineGlobal 18, GetGlobal 18, Print (newline),
    // Jump +2, Nil, Pop, Return.
    Chunk old;
    for (int i = 0; i < 18; ++i) old.add_constant(Value());
    old.add_constant(Value("answer"));
    old.add_constant(Value(42.0));
    for (uint8_t byte : {0, 19, 20, 18, 22, 18, 18, 30, 0, 2, 2, 19, 49}) old.write(byte, 1);
    std::istringstream input(legacy_fixture(1, old), std::ios::binary);
    Chunk loaded;
    std::string error;
    ASSERT_TRUE(BytecodeSerializer::deserialize(input, loaded, LegacyBytecodeDialect::Release120, &error)) << error;
    EXPECT_EQ(loaded.code.size(), old.code.size());
    EXPECT_EQ(loaded.code[1], 19);
    EXPECT_EQ(loaded.code[3], 18);
    EXPECT_EQ(loaded.code[5], 18);
    EXPECT_EQ(loaded.code[9], 2);
    std::ostringstream out;
    VM vm(out);
    EXPECT_EQ(vm.run(loaded), InterpretResult::Ok);
    EXPECT_EQ(out.str(), "42\n");

    // Truncated operands and a post-release opcode are invalid in this dialect.
    for (const uint8_t code : {static_cast<uint8_t>(1), static_cast<uint8_t>(50)}) {
        Chunk bad;
        bad.write(code, 1);
        std::istringstream malformed(legacy_fixture(1, bad), std::ios::binary);
        EXPECT_FALSE(BytecodeSerializer::deserialize(malformed, loaded, LegacyBytecodeDialect::Release120));
    }
}

TEST(InterpreterTest, ExplicitDevelopmentV1KeepsNewerOpcodes) {
    Lexer lexer("let x = [1, 2, 3]; println(x[1:]);");
    Parser parser(lexer.tokenize());
    auto statements = parser.parse();
    ASSERT_FALSE(parser.has_error());
    Chunk current;
    Compiler compiler(current);
    ASSERT_TRUE(compiler.compile(statements));
    ASSERT_NE(std::find(current.code.begin(), current.code.end(), static_cast<uint8_t>(OpCode::SliceChecked)), current.code.end());
    std::istringstream input(legacy_fixture(1, current), std::ios::binary);
    Chunk loaded;
    ASSERT_TRUE(BytecodeSerializer::deserialize(input, loaded, LegacyBytecodeDialect::Development));
    EXPECT_EQ(loaded.code, current.code);
    std::ostringstream out;
    VM vm(out);
    EXPECT_EQ(vm.run(loaded), InterpretResult::Ok);
    EXPECT_EQ(out.str(), "[2, 3]\n");
}


TEST(InterpreterTest, V1LayoutCannotBeInferredFromValidInstructions) {
    // Both parsers recognize this instruction sequence, but Print's semantics
    // changed: old Print includes a newline; development Print does not.
    Chunk ambiguous;
    ambiguous.add_constant(Value("legacy"));
    for (uint8_t byte : {0, 0, 18}) ambiguous.write(byte, 1);
    const auto bytes = legacy_fixture(1, ambiguous);
    for (const auto dialect : {LegacyBytecodeDialect::Release120, LegacyBytecodeDialect::Development}) {
        std::istringstream input(bytes, std::ios::binary);
        Chunk loaded;
        ASSERT_TRUE(BytecodeSerializer::deserialize(input, loaded, dialect));
        std::ostringstream out;
        VM vm(out);
        EXPECT_EQ(vm.run(loaded), InterpretResult::Ok);
        EXPECT_EQ(out.str(), dialect == LegacyBytecodeDialect::Release120 ? "legacy\n" : "legacy");
    }
    std::istringstream input(bytes, std::ios::binary);
    Chunk loaded;
    EXPECT_FALSE(BytecodeSerializer::deserialize(input, loaded));
}


TEST(InterpreterTest, MutatedBytecodePreservesDecoderAndVerifierInvariants) {
    // Fixed, reproducible seeds cover all supported format/layout modes.
    Chunk old;
    old.add_constant(Value("legacy"));
    for (uint8_t byte : {0, 0, 18, 49}) old.write(byte, 1);

    Lexer lexer("fn twice(x) { return x * 2; } let values = [1, 2]; "
                "println(twice(values[0])); println({\"ok\": true}[\"ok\"]);");
    Parser parser(lexer.tokenize());
    auto statements = parser.parse();
    ASSERT_FALSE(parser.has_error());
    Chunk modern;
    Compiler compiler(modern);
    ASSERT_TRUE(compiler.compile(statements));
    const std::string seeds[] = {
        legacy_fixture(1, old),
        legacy_fixture(1, modern),
        legacy_fixture(BytecodeSerializer::VERSION, modern)
    };
    const LegacyBytecodeDialect modes[] = {
        LegacyBytecodeDialect::Release120,
        LegacyBytecodeDialect::Development,
        LegacyBytecodeDialect::Reject
    };

    std::mt19937_64 random(0x524156454eULL);
    for (size_t mode = 0; mode < 3; ++mode) {
        size_t accepted = 0;
        size_t rejected = 0;
        for (size_t sample = 0; sample < 3000; ++sample) {
            auto payload = seeds[mode];
            if (sample == 0) {
                // Preserve one valid control case for every mode.
            } else if (sample <= payload.size()) {
                payload.resize(sample - 1);
            } else {
                switch (random() % 4) {
                    case 0:
                        for (unsigned n = 1 + random() % 8; n > 0; --n) {
                            payload[random() % payload.size()] = static_cast<char>(random());
                        }
                        break;
                    case 1:
                        payload.erase(random() % payload.size(), 1 + random() % 16);
                        break;
                    case 2:
                        payload.insert(random() % (payload.size() + 1),
                                       1 + random() % 16, static_cast<char>(random()));
                        break;
                    case 3:
                        payload.resize(random() % 512);
                        for (char& byte : payload) byte = static_cast<char>(random());
                        if (payload.size() >= 8 && (random() & 1)) {
                            payload.replace(0, 8, seeds[mode], 0, 8);
                        }
                        break;
                }
            }

            SCOPED_TRACE(::testing::Message() << "layout=" << mode << " sample=" << sample);
            Chunk decoded;
            decoded.add_constant(Value("sentinel"));
            decoded.write_op(OpCode::Return, 77);
            std::istringstream in(payload, std::ios::binary);
            std::string error;
            if (!BytecodeSerializer::deserialize(in, decoded, modes[mode], &error)) {
                ++rejected;
                ASSERT_EQ(decoded.code.size(), 1u);
                ASSERT_EQ(decoded.lines.size(), 1u);
                ASSERT_EQ(decoded.constants.size(), 1u);
                EXPECT_EQ(decoded.code[0], static_cast<uint8_t>(OpCode::Return));
                EXPECT_EQ(decoded.lines[0], 77);
                EXPECT_EQ(decoded.constants[0].as_string(), "sentinel");
                EXPECT_FALSE(error.empty());
                continue;
            }
            ++accepted;
            EXPECT_TRUE(error.empty());
            EXPECT_EQ(decoded.code.size(), decoded.lines.size());
            const auto verified = BytecodeVerifier::verify(decoded);
            if (mode != 2) ASSERT_TRUE(verified.is_valid);
            if (!verified.is_valid) continue;

            // Structural verification is not a sandbox. Never execute mutated
            // programs here; only check the lossless decode/encode round trip.
            std::ostringstream out(std::ios::binary);
            ASSERT_TRUE(BytecodeSerializer::serialize(decoded, out));
            std::istringstream encoded(out.str(), std::ios::binary);
            Chunk roundtrip;
            ASSERT_TRUE(BytecodeSerializer::deserialize(encoded, roundtrip));
            EXPECT_TRUE(BytecodeVerifier::verify(roundtrip).is_valid);
            EXPECT_EQ(decoded.code, roundtrip.code);
            EXPECT_EQ(decoded.lines, roundtrip.lines);
            EXPECT_EQ(decoded.constants.size(), roundtrip.constants.size());
        }
        EXPECT_GT(accepted, 0u);
        EXPECT_GT(rejected, 0u);
    }
}


TEST(InterpreterTest, GcTracesLiveClosureEnvironmentsAndBoundReceivers) {
    const std::string source = R"(
        fn cycle() { let a = []; push(a, a); return a; }
        fn maker() {
            let a = cycle();
            fn inner() { return len(a); }
            return inner;
        }
        let f = maker();
        gc_collect();
        println(f());
        let callbacks = [maker(), maker()];
        gc_collect();
        println(callbacks[0](), callbacks[1]());

        fn make_box() {
            let box = {};
            box.self = box;
            box.look = fn() { return len(keys(this)); };
            return box.look;
        }
        let method = make_box();
        gc_collect();
        println(method());
    )";
    EXPECT_EQ(run_code(source), "1\n1 1\n2\n");
}

TEST(InterpreterTest, GcRootsDefaultValuesAndTemporaryCallableDuringArgumentEvaluation) {
    const std::string source = R"(
        fn cycle() { let a = []; push(a, a); return a; }
        fn collect_now() { gc_collect(); return 0; }
        fn test(a = cycle(), b = collect_now()) { return len(a); }
        println(test());

        fn maker() {
            let a = cycle();
            return fn(ignored) { return len(a); };
        }
        println(maker()(collect_now()));
    )";
    EXPECT_EQ(run_code(source), "1\n1\n");
}

TEST(InterpreterTest, TcpListenPortAndHostValidation) {
    EXPECT_THROW(run_code("net_tcp_listen(\"127.0.0.1\", 65536);"),RuntimeError);
    EXPECT_THROW(run_code("net_tcp_listen(\"127.0.0.1\", 1.5);"),RuntimeError);
    EXPECT_THROW(run_code("net_tcp_connect(\"127.0.0.1\", 0, 0);"),RuntimeError);
    EXPECT_EQ(run_code("println(net_tcp_listen(\"not-an-ip\", 0)); println(net_udp_bind(\"not-an-ip\",0)); println(net_tcp_local_port(-1));"), "-1\n-1\n-1\n");
}

TEST(InterpreterTest, JsonCodecExactNumericRoundTripsAndLocale) {
    struct CommaPunctuation : std::numpunct<char>{
        char do_decimal_point()const override{return ',';}
    };
    struct RestoreLocale{std::locale old;~RestoreLocale(){std::locale::global(old);}};
    RestoreLocale restore{std::locale()};
    std::locale::global(std::locale(std::locale::classic(),new CommaPunctuation));
    EXPECT_EQ(json::encode(Value(1.25)),"1.25");
    EXPECT_EQ(json::decode("1.25").as_number(),1.25);
    std::mt19937_64 rng(18273);
    const auto compare=[](double value){
        const auto result=json::decode(json::encode(Value(value))).as_number();
        EXPECT_EQ(std::bit_cast<std::uint64_t>(result),std::bit_cast<std::uint64_t>(value));
    };
    for(double value:{-0.0,0.0,1.0,-1.0,0.12345678901234567,9223372036854775808.0,
                      std::numeric_limits<double>::denorm_min(),std::numeric_limits<double>::min(),
                      std::numeric_limits<double>::max(),-std::numeric_limits<double>::max()})compare(value);
    for(int i=0;i<5000;++i){
        const auto value=std::bit_cast<double>(rng());
        if(std::isfinite(value))compare(value);
    }
    // Decimal boundaries and signed underflow exercise both charconv's
    // finite path and the range fallback.
    EXPECT_EQ(std::bit_cast<std::uint64_t>(json::decode("-1e-9999").as_number()),
        std::bit_cast<std::uint64_t>(-0.0));
    EXPECT_EQ(std::bit_cast<std::uint64_t>(json::decode("1e-9999").as_number()),
        std::bit_cast<std::uint64_t>(0.0));
    EXPECT_EQ(json::decode("5e-324").as_number(),std::numeric_limits<double>::denorm_min());
    EXPECT_EQ(json::decode("1.7976931348623157e308").as_number(),
        std::numeric_limits<double>::max());
    EXPECT_THROW(json::decode("1.7976931348623159e308"),std::runtime_error);
    EXPECT_THROW(json::decode("-1e9999"),std::runtime_error);
    EXPECT_THROW(json::encode(Value(std::numeric_limits<double>::infinity())),std::runtime_error);
    EXPECT_THROW(json::encode(Value(std::numeric_limits<double>::quiet_NaN())),std::runtime_error);
}

TEST(InterpreterTest, JsonCodecEscapesUnicodeAndObjectNames) {
    const auto doc=json::decode(R"JSON({"a\u0000\"\\":"\u05e9\u05dc\u05d5\u05dd \ud83d\ude00\b\f\n\t\r\/", "duplicate":1, "duplicate":2})JSON");
    ASSERT_TRUE(doc.is_map());
    const std::string key("a\0\"\\",4);
    const std::string expected="\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d \xf0\x9f\x98\x80\b\f\n\t\r/";
    ASSERT_EQ(doc.as_map()->at(key).as_string(),expected);
    EXPECT_EQ(doc.as_map()->at("duplicate").as_number(),2);
    const auto encoded=json::encode(doc);
    EXPECT_NE(encoded.find("a\\u0000\\\"\\\\"),std::string::npos);
    EXPECT_EQ(json::decode(encoded).as_map()->at(key).as_string(),expected);
    EXPECT_EQ(json::encode(Value(std::string("\0\x01\x1f",3))),"\"\\u0000\\u0001\\u001f\"");
    EXPECT_EQ(json::decode("\"\\u0000\\u0001\\u001f\"").as_string(),std::string("\0\x01\x1f",3));
    EXPECT_THROW(json::encode(Value(std::string("\xff",1))),std::runtime_error);
}

TEST(InterpreterTest, JsonCodecRejectsInvalidDocumentsAndBoundsNesting) {
    for(const std::string invalid:{"", "true false", "[1,]", "{\"a\" 1}", "01", "1.",
                                   "1e", "1e309", "\"\\uD800\"", "\"\\uDC00\"",
                                   "\"unfinished", "\"\\q\"", "{\"a\":1,}", "[1 2]"}){
        EXPECT_THROW(json::decode(invalid),std::runtime_error)<<invalid;
    }
    const auto nested=[](std::size_t depth){
        return std::string(depth,'[')+"0"+std::string(depth,']');
    };
    EXPECT_EQ(json::encode(json::decode(nested(json::max_nesting))),nested(json::max_nesting));
    EXPECT_THROW(json::decode(nested(json::max_nesting+1)),std::runtime_error);
    const auto shared=std::make_shared<std::vector<Value>>();
    shared->push_back(Value(7));
    const Value child(shared);
    const Value dag(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{child,child}));
    EXPECT_EQ(json::encode(dag),"[[7], [7]]");
    shared->push_back(child);
    EXPECT_THROW(json::encode(child),std::runtime_error);
    shared->pop_back();
}

TEST(InterpreterTest, BuiltinSliceClipsFiniteBoundsLikeSliceSyntax) {
    const auto source=R"(
        let a=[1,2,3,4];
        println(slice(a,-100000000000000000000000000000000000000,100000000000000000000000000000000000000));
        println(slice("Raven",0,100000000000000000000000000000000000000));
        println(slice(a,-2.9,4),slice(a,3,1),slice("Raven",1.9,-1));
    )";
    EXPECT_EQ(run_code(source),"[1, 2, 3, 4]\nRaven\n[3, 4] [] ave\n");
    EXPECT_THROW(run_code("slice([1,2],\"0\",1);"),RuntimeError);
    EXPECT_THROW(run_code("slice(1,0,1);"),RuntimeError);
}

TEST(InterpreterTest, CsvCodecPreservesQuotesWhitespaceAndMultilineFields) {
    const auto doc=csv::decode("  a  ,,\"b,c\",\"line1\r\nline2\",\"say \"\"hello\"\"\"\r\n\r\n\"\",last\n\"\"\r");
    const auto& rows=*doc.as_array();
    ASSERT_EQ(rows.size(),3u);
    const auto& first=*rows[0].as_array();ASSERT_EQ(first.size(),5u);
    EXPECT_EQ(first[0].as_string(),"  a  ");EXPECT_EQ(first[1].as_string(),"");
    EXPECT_EQ(first[2].as_string(),"b,c");EXPECT_EQ(first[3].as_string(),"line1\r\nline2");
    EXPECT_EQ(first[4].as_string(),"say \"hello\"");
    EXPECT_EQ((*rows[1].as_array())[0].as_string(),"");EXPECT_EQ((*rows[1].as_array())[1].as_string(),"last");
    EXPECT_EQ((*rows[2].as_array())[0].as_string(),"");
    EXPECT_EQ(csv::encode(doc),"  a  ,,\"b,c\",\"line1\r\nline2\",\"say \"\"hello\"\"\"\n,last\n\"\"");
    EXPECT_EQ(csv::decode("").as_array()->size(),0u);
    EXPECT_EQ(csv::decode("a,").as_array()->at(0).as_array()->size(),2u);
    EXPECT_EQ(csv::decode(",").as_array()->at(0).as_array()->size(),2u);
    EXPECT_EQ(csv::decode("\"\"").as_array()->at(0).as_array()->size(),1u);
}

TEST(InterpreterTest, CsvCodecRejectsInvalidDataAndExcessFields) {
    for(const auto* text:{"\"unclosed","no\"quote","\"closed\"trailing","\"x\" \",y"})
        EXPECT_THROW(csv::decode(text),std::runtime_error);
    EXPECT_THROW(csv::decode(std::string(csv::max_fields,',')),std::runtime_error);
    EXPECT_THROW(csv::encode(Value(3)),std::runtime_error);
    auto rows=std::make_shared<std::vector<Value>>();
    auto fields=std::make_shared<std::vector<Value>>();
    rows->emplace_back(fields);
    EXPECT_THROW(csv::encode(Value(rows)),std::runtime_error);
    fields->emplace_back(std::numeric_limits<double>::infinity());
    EXPECT_THROW(csv::encode(Value(rows)),std::runtime_error);
    (*fields)[0]=Value(std::make_shared<std::vector<Value>>());
    EXPECT_THROW(csv::encode(Value(rows)),std::runtime_error);
}

TEST(InterpreterTest, CsvWrappersUseSharedCodec) {
    EXPECT_EQ(run_code(R"(
        import "stdlib/encoding/csv";
        let rows=csv_read_all("a,\"b,c\"\r\n\"\",d");
        println(rows[0][1],len(rows[1][0]));
        println(csv_write_all(rows));
        println(to_csv([[1,true,nil,0.12345678901234567]]));
    )"),"b,c 0\na,\"b,c\"\n,d\n1,true,nil,0.12345678901234566\n");
}

TEST(InterpreterTest, SourceBundlePreservesTransitiveAliasesAndNestedImports) {
    namespace fs=std::filesystem;
    raven::platform::TemporaryDirectory temp;
    ASSERT_FALSE(temp.path().empty());
    const fs::path root(temp.path());
    fs::create_directories(root/"dir");
    const std::string entry=R"(let loads=0; import "dir/a"; import "dir/./a"; println(answer(),loads);)";
    const std::string a=R"(loads+=1; import "../entry"; import "b"; fn answer(){ import "c"; return helper()+extra(); })";
    const std::string b=R"(import "a"; fn helper(){ return 20; })";
    const std::string c=R"(fn extra(){ return 22; })";
    std::ofstream(root/"entry.rvn")<<entry;
    std::ofstream(root/"dir/a.rvn")<<a;
    std::ofstream(root/"dir/b.rvn")<<b;
    std::ofstream(root/"dir/c.rvn")<<c;
    {
        Lexer raw_lexer(entry);
        Parser raw_parser(raw_lexer.tokenize(),modules::no_module,root.string(),root.string());
        auto raw_statements=raw_parser.parse();ASSERT_FALSE(raw_parser.has_error());
        std::ostringstream raw_out;Interpreter raw(raw_out);
        raw.push_source_file((root/"entry.rvn").string());
        raw.interpret(raw_statements);
        EXPECT_EQ(raw_out.str(),"42 1\n");
    }
    auto bundle=modules::collect_source_bundle(root/"entry.rvn",entry);
    ASSERT_EQ(bundle.modules.size(),4u);
    EXPECT_EQ(bundle.modules[0].imports.at("dir/a"),bundle.modules[0].imports.at("dir/./a"));
    const auto encoded=modules::encode_source_bundle(bundle);
    auto decoded=std::make_shared<const modules::SourceBundle>(modules::decode_source_bundle(encoded));
    EXPECT_EQ(modules::encode_source_bundle(*decoded),encoded);
    fs::remove(root/"entry.rvn");fs::remove_all(root/"dir");
    Lexer lexer(decoded->modules[0].source);Parser parser(lexer.tokenize(),0);
    auto statements=parser.parse();ASSERT_FALSE(parser.has_error());
    std::ostringstream out;Interpreter interpreter(out);interpreter.set_source_bundle(decoded);
    interpreter.interpret(statements);EXPECT_EQ(out.str(),"42 1\n");
}

TEST(InterpreterTest, SourceBundleValidatesCountsLengthsAndReferences) {
    modules::SourceBundle bundle;bundle.modules.push_back({"println(1);",{{"self",0}}});
    const auto bytes=modules::encode_source_bundle(bundle);
    for(std::size_t i=0;i<bytes.size();++i)
        EXPECT_THROW(modules::decode_source_bundle(std::string_view(bytes).substr(0,i)),std::runtime_error);
    EXPECT_THROW(modules::decode_source_bundle(bytes+"x"),std::runtime_error);
    bundle.modules[0].imports["self"]=1;
    EXPECT_THROW(modules::encode_source_bundle(bundle),std::runtime_error);
    std::string invalid=bytes;invalid.back()=1;
    EXPECT_THROW(modules::decode_source_bundle(invalid),std::runtime_error);
}

TEST(InterpreterTest, CheckedRangeAndNumericConversionBuiltins) {
    EXPECT_EQ(run_code(R"(
        println(range(1.5,4),range(3,1));
        println(char_code(char(255)),char_code(char(65.9)));
        println(rand_int(5,5),rand_int(1.9,1.1));
        println(rand()>=0 && rand()<1);
        sleep(0);println("done");
    )"),"[1.5, 2.5, 3.5] []\n255 65\n5 1\ntrue\ndone\n");
    for(const auto* source:{"range(0,1000001);","range(9007199254740992,9007199254740994);",
        "range(float(\"nan\"),4);","char(-1);","char(256);","char(float(\"nan\"));",
        "rand_int(0,9007199254740994);","rand_int(0,float(\"inf\"));",
        "sleep(-1);","sleep(86400001);","sleep(float(\"inf\"));"})
        EXPECT_THROW(run_code(source),RuntimeError);
}

TEST(InterpreterTest, BinaryEncodingPreservesEveryByteAndKnownVectors) {
    using namespace raven::encoding;
    EXPECT_EQ(base64_encode(""),"");
    EXPECT_EQ(base64_encode("f"),"Zg==");EXPECT_EQ(base64_encode("fo"),"Zm8=");
    EXPECT_EQ(base64_encode("foo"),"Zm9v");EXPECT_EQ(base64_encode("foobar"),"Zm9vYmFy");
    EXPECT_EQ(base64_decode(" Zm9v\r\nYmFy\t"),"foobar");
    EXPECT_EQ(base64_decode(" Zg "), "f");EXPECT_EQ(base64_decode("Zm8"),"fo");
    std::string all;
    for(unsigned i=0;i<256;++i)all.push_back(static_cast<char>(i));
    EXPECT_EQ(base64_decode(base64_encode(all)),all);
    EXPECT_EQ(hex_decode(hex_encode(all)),all);
    EXPECT_EQ(hex_encode(std::string("\0\x01\xff",3)),"0001ff");
    EXPECT_EQ(hex_decode("0001FF"),std::string("\0\x01\xff",3));
    EXPECT_EQ(hex_decode(""),"");
}

TEST(InterpreterTest, BinaryEncodingRejectsMalformedOrExcessData) {
    using namespace raven::encoding;
    for(const auto* input:{"A","===","QQ=","QQ===","QQ==x","Q=Q=","QR==","QUJ=","QQ#","QQ== QQ","="})
        EXPECT_THROW(base64_decode(input),std::runtime_error);
    for(const auto* input:{"a","0g","-1","00 1"})
        EXPECT_THROW(hex_decode(input),std::runtime_error);
    EXPECT_THROW(hex_encode(std::string(max_binary_bytes/2+1,'x')),std::runtime_error);
    EXPECT_THROW(run_code("base64_encode(12);"),RuntimeError);
    EXPECT_THROW(run_code("base64_decode(\"SGVsbG8=oops\");"),RuntimeError);
    EXPECT_THROW(run_code("hex_decode(\"0g\");"),RuntimeError);
}

TEST(InterpreterTest, HexAndBase64WrappersUseSharedBinaryCodecs) {
    EXPECT_EQ(run_code(R"(
        import "stdlib/encoding/hex";
        import "stdlib/encoding/base64";
        let data=char(0)+char(255)+"Raven";
        println(encode_to_hex(data),encode_to_string(data));
        println(decode_from_hex("00FF526176656E")==data,decode_string(encode_to_string(data))==data);
    )"),"00ff526176656e AP9SYXZlbg==\ntrue true\n");
}

TEST(InterpreterTest, DecimalFallbackPreservesFiniteRoundingAndStrictGrammar) {
    // Exercise the compatibility path directly even when the standard
    // library has a working floating-point from_chars implementation.
    struct CommaPunctuation:std::numpunct<char>{char do_decimal_point()const override{return ',';}};
    struct RestoreLocale{std::locale old;~RestoreLocale(){std::locale::global(old);}};
    RestoreLocale restore{std::locale()};
    std::locale::global(std::locale(std::locale::classic(),new CommaPunctuation));
    const auto compare=[](std::string_view text,double expected){
        const int old_errno=errno;
        errno=EDOM;
        const auto actual=detail::parse_decimal_fallback(text);
        const int after=errno;
        errno=old_errno;
#if defined(_WIN32) || defined(__APPLE__) || defined(__linux__)
        EXPECT_EQ(after,EDOM)<<text;
#else
        (void)after;
#endif
        ASSERT_TRUE(actual.has_value())<<text;
        EXPECT_EQ(std::bit_cast<std::uint64_t>(*actual),std::bit_cast<std::uint64_t>(expected))<<text;
    };
    const double tiny=std::numeric_limits<double>::denorm_min();
    compare("5e-324",tiny);
    compare("-5e-324",-tiny);
    compare("2e-324",0.0);
    compare("-2e-324",-0.0);
    compare("3e-324",tiny);
    compare("1e-323",tiny*2);
    compare("1e-9999",0.0);
    compare("-1e-9999",-0.0);
    compare("-0.0",-0.0);
    compare("+0.0",0.0);
    compare("+.5",0.5);
    compare("1.",1.0);
    compare("1.25E-2",0.0125);
    compare("0.12345678901234567",0.12345678901234567);
    compare("1.7976931348623157e308",std::numeric_limits<double>::max());
    for(const auto* invalid:{""," "," .5",".5 ","\t1","1\n","+","-",".","1e","1e+",
                            "1e+-2","--1","+-1","1_2","1,25","1junk","0x1p0","nan",
                            "inf","-Infinity","1.7976931348623159e308","-1e9999"})
        EXPECT_FALSE(detail::parse_decimal_fallback(invalid).has_value())<<invalid;
    EXPECT_FALSE(detail::parse_decimal_fallback(std::string_view("1\0junk",6)).has_value());

    std::mt19937_64 rng(18273);
    std::ostringstream text;
    text.imbue(std::locale::classic());
    text<<std::setprecision(std::numeric_limits<double>::max_digits10);
    for(int i=0;i<2000;++i){
        const auto value=std::bit_cast<double>(rng());
        if(!std::isfinite(value))continue;
        text.str("");
        text.clear();
        text<<value;
        compare(text.str(),value);
    }
#if defined(FE_TOWARDZERO)
    struct RestoreRounding{int old=std::fegetround();~RestoreRounding(){if(old!=-1)std::fesetround(old);}};
    RestoreRounding rounding;
    if(rounding.old!=-1&&std::fesetround(FE_TOWARDZERO)==0){
        EXPECT_FALSE(detail::parse_decimal_fallback("1e9999").has_value());
        EXPECT_FALSE(detail::parse_decimal_fallback("-1e9999").has_value());
        compare("1e-9999",0.0);
        compare("-1e-9999",-0.0);
    }
#endif
}

TEST(InterpreterTest, DecimalLiteralsArePreciseFiniteAndLocaleIndependent) {
    struct CommaPunctuation:std::numpunct<char>{char do_decimal_point()const override{return ',';}};
    struct RestoreLocale{std::locale old;~RestoreLocale(){std::locale::global(old);}};
    RestoreLocale restore{std::locale()};
    std::locale::global(std::locale(std::locale::classic(),new CommaPunctuation));
    EXPECT_EQ(run_code(R"(
        println(1e3==1000,1.25E-2==0.0125,1_000.25==1000.25,1e+2==100);
        println(6.02e2_3==602000000000000000000000);
        println(to_json(5e-324),to_json(-1e-9999));
        println(to_json(0.12345678901234567));
    )"),"true true true true\ntrue\n4.9406564584124654e-324 -0.0\n0.12345678901234566\n");
}

TEST(InterpreterTest, NumberDisplayAndCompleteParsingPreservePrecision) {
    struct CommaPunctuation:std::numpunct<char>{char do_decimal_point()const override{return ',';}};
    struct RestoreLocale{std::locale old;~RestoreLocale(){std::locale::global(old);}};
    RestoreLocale restore{std::locale()};
    std::locale::global(std::locale(std::locale::classic(),new CommaPunctuation));
    EXPECT_EQ(run_code(R"(
        println(str(0.1),str(1e-100),str(1.2345678901234567));
        println(num(str(1e-100))==1e-100,num(str(5e-324))==5e-324,num(str(1.2345678901234567))==1.2345678901234567);
        let m={}; m[1.0000001]="one";m[1.0000002]="two";
        println(len(m),m[1.0000001],m[1.0000002]);
        let convert=num;
        println(num(true),convert(true),float(false),num(nil));
        println(num(" +1_000.25e-2 "),float(".5"),num("1."));
        println(num("123junk"),num("1__2"),num("1e_2"),num("1"+char(0)+"x"),num("1e999"),num("+-1"));
        println(int("1e3"),int("-12.7"),int("  +1_000 "),int("-9223372036854775809"));
        println(str(num("NaN")),str(float("-Infinity")),str(-0.0));
        println(str(9223372036854775808),str(-9223372036854777856));
    )"),"0.1 1e-100 1.2345678901234567\ntrue true true\n2 one two\n1 1 0 0\n10.0025 0.5 1\n0 0 0 0 0 0\n1000 -12 1000 0\nnan -inf 0\n9223372036854775808 -9223372036854777856\n");
}

TEST(InterpreterTest, CyclicContainersDisplayAndCompareWithoutRecursion) {
    EXPECT_EQ(run_code(R"(
        let stringify=str;let a=[];push(a,a);let b=[];push(b,b);
        println(stringify(a),a==b);
        push(a,1);push(b,2);println(a==b);b[1]=1;println(a==b);
        let m={};m.self=m;let n={};n.self=n;println(str(m),m==n);
        let shared=[7];println([shared,shared]);
        let z=[];push(z,m);m.self=z;println(str(m));
        println([1,"x",[2]]==[1,"x",[2]],[1,2]==[1,3]);
        a[0]=nil;b[0]=nil;m.self=nil;n.self=nil;z[0]=nil;
    )"),"[<cycle>] true\nfalse\ntrue\n{\"self\": <cycle>} true\n[[7], [7]]\n{\"self\": [<cycle>]}\ntrue false\n");
}

TEST(InterpreterTest, GuardedCoreBytecodeV2RoundTripAndLegacyRejection) {
    Lexer lexer("let a=[1];println(len(a),num(\"3\"));");Parser parser(lexer.tokenize());auto statements=parser.parse();ASSERT_FALSE(parser.has_error());
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));ASSERT_TRUE(BytecodeVerifier::verify(chunk).is_valid);
    std::ostringstream dis;chunk.disassemble(dis,"guarded");EXPECT_NE(dis.str().find("OP_CALL_CORE len"),std::string::npos);EXPECT_NE(dis.str().find("OP_CALL_CORE num"),std::string::npos);
    std::ostringstream bytes(std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));
    std::istringstream input(bytes.str(),std::ios::binary);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(input,loaded));
    std::ostringstream out;VM vm(out);EXPECT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(out.str(),"1 3\n");
    std::istringstream old(legacy_fixture(1,chunk),std::ios::binary);std::string error;
    EXPECT_FALSE(BytecodeSerializer::deserialize(old,loaded,LegacyBytecodeDialect::Development,&error));EXPECT_NE(error.find("Invalid legacy bytecode"),std::string::npos);
}

TEST(InterpreterTest, GuardedCoreVerifierRejectsMalformedOperandAndBranch) {
    Chunk truncated;truncated.write_op(OpCode::CallCore,1);EXPECT_FALSE(BytecodeVerifier::verify(truncated).is_valid);
    for(unsigned kind=static_cast<unsigned>(CoreBuiltin::Count);kind<=255;++kind){
        Chunk bad;bad.write_op(OpCode::CallCore,1);bad.write(static_cast<uint8_t>(kind),1);bad.write_op(OpCode::Return,1);EXPECT_FALSE(BytecodeVerifier::verify(bad).is_valid);
    }
    Chunk branch;branch.write_op(OpCode::Jump,1);branch.write(0,1);branch.write(1,1);branch.write_op(OpCode::CallCore,1);branch.write(static_cast<uint8_t>(CoreBuiltin::Len),1);branch.write_op(OpCode::Return,1);
    EXPECT_FALSE(BytecodeVerifier::verify(branch).is_valid);
    Chunk underflow;underflow.write_op(OpCode::CallCore,1);underflow.write(static_cast<uint8_t>(CoreBuiltin::Len),1);underflow.write_op(OpCode::Return,1);
    ASSERT_TRUE(BytecodeVerifier::verify(underflow).is_valid);std::ostringstream out;VM vm(out);EXPECT_EQ(vm.run(underflow),InterpretResult::RuntimeError);
}

TEST(InterpreterTest, GCReclaimsContainerCyclesThroughClosures) {
    const std::string source=R"(
        gc_collect();
        fn dead_array(){let a=[];push(a,fn(){return a;});}
        fn dead_map(){let m={};m.self=fn(){return m;};}
        dead_array();dead_map();
        println(gc_collect()>=2);
        fn live_array(){let a=[];push(a,fn(){return a;});return a;}
        let a=live_array();gc_collect();println(len(a));
        a=nil;println(gc_collect()>=1);
    )";
    EXPECT_EQ(run_code(source),"true\n1\ntrue\n");
}

TEST(InterpreterTest, VMSerializedLexicalClosuresShareCellsAndSurviveCollection) {
    const std::string source=R"(
        fn counter(){let n=0;let inc=fn(){n+=1;return n;};let read=fn(){return n;};return [inc,read];}
        let p=counter();let q=counter();println(p[0](),p[1](),p[0](),p[1](),q[1](),q[0]());
        fn nested(){let x=10;return fn(){return fn(){x+=1;return x;};};}
        let middle=nested();let inner=middle();let other=middle();println(inner(),other(),inner());
        fn shadow(){let x=2;let a=fn(){return x;};{let x=9;let b=fn(){return x;};println(b());}x=7;return a;}
        println(shadow()());
        fn escaped(){let a=[];push(a,a);return fn(){gc_collect();return len(a);};}
        let live=escaped();gc_collect();println(live());
        fn callback(){let x=7;return map([1,2],fn(v){x+=v;return x;});}
        println(callback());
        fn make(){let out=[];for(let i in [1,2,3,4]){
            if i==2 {continue;}let x=i+10;push(out,fn(){return i+x;});if i==3 {break;}}
            return out;}
        let f=make();println(f[0](),f[1]());
        fn same(){let x=1;let f=fn(){return x;};let x=5;return f();}println(same());
        fn moved(){let a=[7];let take=fn(){return move a;};let y=take();a=[8];return [y,take()];}println(moved());
    )";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();ASSERT_FALSE(parser.has_error());
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements))<<compiler.error_message();
    ASSERT_NE(std::find(chunk.code.begin(),chunk.code.end(),static_cast<uint8_t>(OpCode::MakeClosure)),chunk.code.end());
    std::ostringstream bytes(std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));
    std::istringstream input(bytes.str(),std::ios::binary);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(input,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok)<<out.str();
    EXPECT_EQ(out.str(),run_code(source));
    EXPECT_EQ(out.str(),"1 1 2 2 0 1\n11 12 13\n9\n7\n1\n[8, 10]\n12 16\n5\n[[7], [8]]\n");
}

TEST(InterpreterTest, VMClosureForwardCaptureAndCrossThreadInvocationFailExplicitly) {
    const std::string forward="fn make(){let f=fn(){return x;};let x=2;return f;}println(make()());";
    Lexer lex(forward);Parser parser(lex.tokenize());auto statements=parser.parse();
    Chunk rejected;Compiler compiler(rejected);EXPECT_FALSE(compiler.compile(statements));
    EXPECT_NE(compiler.error_message().find("forward or ambiguous local capture"),std::string::npos);
    EXPECT_EQ(run_code(forward),"2\n");
    Lexer good("fn make(){let x=1;return fn(){x+=1;return x;};}let f=make();println(f());");
    Parser gp(good.tokenize());auto gs=gp.parse();Chunk chunk;Compiler gc(chunk);ASSERT_TRUE(gc.compile(gs));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);EXPECT_EQ(out.str(),"2\n");
    auto f=vm.globals().at("f").as_callable();
    auto result=std::async(std::launch::async,[f]{
        std::ostringstream sink;Interpreter interpreter(sink);
        try{f->call(interpreter,{});}catch(const std::exception& e){return std::string(e.what());}
        return std::string("unexpected success");
    });
    EXPECT_NE(result.get().find("thread-confined"),std::string::npos);
}

TEST(InterpreterTest, VMClosureDescriptorsAreVerifiedAndNeverSerializeLiveCells) {
    auto make=[&](const std::string& descriptor){
        Chunk c;c.constants.emplace_back(std::make_shared<BytecodeFunction>("f",0,7));
        c.constants.emplace_back(descriptor);
        c.write_op(OpCode::MakeClosure,1);
        for(uint8_t b:std::array<uint8_t,6>{0,0,0,0,0,1})c.write(b,1);
        c.write_op(OpCode::Return,1);return c;
    };
    auto valid=make(std::string("\0\0",2));EXPECT_TRUE(BytecodeVerifier::verify(valid).is_valid);
    EXPECT_FALSE(BytecodeVerifier::verify(valid,false).is_valid); // legacy cannot use appended opcodes
    auto odd=make(std::string("\0",1));EXPECT_FALSE(BytecodeVerifier::verify(odd).is_valid);
    auto source=make(std::string("\2\0",2));EXPECT_FALSE(BytecodeVerifier::verify(source).is_valid);
    auto wrong=valid;wrong.constants[0]=Value(17);EXPECT_FALSE(BytecodeVerifier::verify(wrong).is_valid);
    auto truncated=valid;truncated.code.resize(5);truncated.lines.resize(5);EXPECT_FALSE(BytecodeVerifier::verify(truncated).is_valid);
    auto underflow=valid;std::ostringstream out;VM vm(out);EXPECT_EQ(vm.run(underflow),InterpretResult::RuntimeError);
    Chunk live;live.constants.emplace_back(std::make_shared<BytecodeFunction>("live",0,0,nullptr,
        std::vector<std::shared_ptr<BytecodeCell>>{std::make_shared<BytecodeCell>(Value(1))}));
    std::ostringstream bytes;EXPECT_FALSE(BytecodeSerializer::serialize(live,bytes));EXPECT_TRUE(bytes.str().empty());
}

TEST(InterpreterTest, LegacyCollectionOpcodesReleasePoppedValuesInBothDispatchModes) {
    std::weak_ptr<std::vector<Value>> weak_array,weak_item;
    std::weak_ptr<std::unordered_map<std::string,Value>> weak_map;
    {
        auto arr=std::make_shared<std::vector<Value>>();
        auto item=std::make_shared<std::vector<Value>>();
        auto map=std::make_shared<std::unordered_map<std::string,Value>>();
        weak_array=arr;weak_item=item;weak_map=map;
        Chunk chunk;chunk.constants={Value(arr),Value(item),Value(map),Value(std::string(1024,'k'))};
        auto constant=[&](uint8_t i){chunk.write_op(OpCode::Constant,1);chunk.write(i,1);};
        constant(0);constant(1);chunk.write_op(OpCode::ArrayPush,1);chunk.write_op(OpCode::Pop,1);
        constant(2);constant(3);chunk.write_op(OpCode::MapHasKey,1);chunk.write_op(OpCode::Pop,1);
        chunk.write_op(OpCode::Return,1);
        std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    }
    EXPECT_TRUE(weak_array.expired());
    EXPECT_TRUE(weak_item.expired());
    EXPECT_TRUE(weak_map.expired());
}

TEST(InterpreterTest, VMSerializedSpreadsPreserveLeftToRightExpansionAndDynamicKeys) {
    const std::string source=R"(
        let a=[1,2];let b=[0,...a,..."hi",...9,push(a,3)];println(b,a);
        let m={x:10,z:3};let n={...m,x:20,y:30};println(n.x,n.y,n.z,len(n));
        let q={...5,k:9};println(q.k,len(q));
        let key=[1];let dynamic={(key):push(key,2),y:push(key,3)};
        println(map_has_key(dynamic,"[1, 2]"),map_has_key(dynamic,"[1, 2, 3]"));
        fn cycle(){let a=[];push(a,a);return a;}
        fn collect(){gc_collect();return 0;}
        let arr=[... [cycle()],collect()];println(len(arr[0]));
        let map={...{x:cycle()},y:collect()};println(len(map.x));
    )";
    Lexer lex(source);Parser parser(lex.tokenize());auto statements=parser.parse();ASSERT_FALSE(parser.has_error());
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements))<<compiler.error_message();
    std::ostringstream bytes(std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));
    std::istringstream input(bytes.str(),std::ios::binary);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(input,loaded));
    std::ostringstream vm_out;VM vm(vm_out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok)<<vm_out.str();
    EXPECT_EQ(vm_out.str(),run_code(source));
    EXPECT_EQ(vm_out.str(),"[0, 1, 2, \"h\", \"i\", 9, 3] [1, 2, 3]\n20 30 3 3\n9 1\ntrue false\n1\n1\n");
}

TEST(InterpreterTest, VMSpreadRejectsInvalidInternalStackOperands) {
    for(auto op:{OpCode::ArrayAppend,OpCode::ArraySpread,OpCode::MapInsert,OpCode::MapSpread}){
        Chunk empty;empty.write_op(op,1);empty.write_op(OpCode::Return,1);
        ASSERT_TRUE(BytecodeVerifier::verify(empty).is_valid);
        std::ostringstream out;VM vm(out);EXPECT_EQ(vm.run(empty),InterpretResult::RuntimeError);
        EXPECT_FALSE(BytecodeVerifier::verify(empty,false).is_valid);
    }
}

TEST(InterpreterTest, DestructuringMatchesSerializedVMIncludingCapturedRedeclarations) {
    const std::string source=R"RVN(
        let count=0;fn once(){count+=1;return [10,20];}
        let [a,b,c]=once();println(a,b,c,count);
        let [x,y,z]="hi";println(x,y,z);
        let [p,q]=5;println(p,q);
        let {foo,missing}={foo:3};println(foo,missing);
        let {z}=[1];println(z);
        let [dup,dup]=[1,2];println(dup);
        let []=once();let {}=once();println(count);
        fn local(){let a=5;let f=fn(){return a;};let [b,a,c,b]=[10,20,30,40];println(a,b,c,f());return f;}
        println(local()());
        fn root(){let [a,b]=[[1],nil];gc_collect();return a;}println(root());
        fn build_funcs(){let result=[];for i in [1,2,3]{let [x,y]=[i,i+10];push(result,fn(){return x+y;});}return result;}
        let funcs=build_funcs();println(funcs[0](),funcs[1](),funcs[2]());
        let [byte1,byte2]="é";println(hex_encode(byte1),hex_encode(byte2));
        let {method}={method:fn(x){return x+1;}};println(method(9));
    )RVN";
    const std::string expected="10 20 nil 1\nh i nil\nnil nil\n3 nil\nnil\n2\n3\n20 40 30 20\n20\n[1]\n12 14 16\nc3 a9\n10\n";
    EXPECT_EQ(run_code(source),expected);
    Lexer lex(source);Parser parser(lex.tokenize());auto statements=parser.parse();ASSERT_FALSE(parser.has_error());
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements))<<compiler.error_message();
    std::stringstream encoded(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,encoded));
    Chunk loaded;encoded.seekg(0);ASSERT_TRUE(BytecodeSerializer::deserialize(encoded,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(out.str(),expected);
    const std::string forward="fn outer(){let x=1;{let f=fn(){return x;};let [x]=[2];println(f());}}outer();";
    EXPECT_EQ(run_code(forward),"2\n");
    Lexer forward_lex(forward);Parser forward_parser(forward_lex.tokenize());auto f=forward_parser.parse();ASSERT_FALSE(forward_parser.has_error());
    Chunk rejected;Compiler forward_compiler(rejected);EXPECT_FALSE(forward_compiler.compile(f));EXPECT_TRUE(rejected.code.empty());
}

TEST(InterpreterTest, DestructuringOpcodesValidateOperandTypesAndLegacyFormat) {
    for(const auto op:{OpCode::DestructureArrayGet,OpCode::DestructureMapGet}){
        Chunk empty;empty.write_op(op,1);empty.write_op(OpCode::Return,1);
        EXPECT_TRUE(BytecodeVerifier::verify(empty).is_valid);EXPECT_FALSE(BytecodeVerifier::verify(empty,false).is_valid);
        std::ostringstream out;VM vm(out);EXPECT_EQ(vm.run(empty),InterpretResult::RuntimeError);
    }
    for(auto key:{Value(-1),Value(0.5),Value(std::numeric_limits<double>::infinity()),Value(std::string("bad"))}){
        Chunk c;c.constants={Value(),key};c.write_op(OpCode::Constant,1);c.write(0,1);c.write_op(OpCode::Constant,1);c.write(1,1);
        c.write_op(OpCode::DestructureArrayGet,1);c.write_op(OpCode::Return,1);
        std::ostringstream out;VM vm(out);EXPECT_EQ(vm.run(c),InterpretResult::RuntimeError);
    }
    Chunk map;map.constants={Value(),Value(1)};map.write_op(OpCode::Constant,1);map.write(0,1);map.write_op(OpCode::Constant,1);map.write(1,1);
    map.write_op(OpCode::DestructureMapGet,1);map.write_op(OpCode::Return,1);
    std::ostringstream out;VM vm(out);EXPECT_EQ(vm.run(map),InterpretResult::RuntimeError);
}

TEST(InterpreterTest, NestedNamedBytecodeRecursionAndClosureOnlyCycles) {
    const std::string source=R"RVN(
        fn factory(){
            let offset=3;
            fn fact(n){if n<=1{return 1;}return n*fact(n-1);}
            fn add(n){return fact(n)+offset;}
            return add;
        }
        let f=factory();println(f(5));
        fn cycle(){let a=nil;let b=nil;a=fn(){return b;};b=fn(){return a;};return a;}
        let g=cycle();println(type(g()()));
        fn loopfunctions(){let result=[];for i in [1,2,3]{fn value(){return i;}push(result,value);}return result;}
        let funcs=loopfunctions();println(funcs[0](),funcs[1](),funcs[2]());
    )RVN";
    Lexer lex(source);Parser parser(lex.tokenize());auto statements=parser.parse();ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;{Interpreter interp(ast);interp.interpret(statements);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements))<<compiler.error_message();
    std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));
    Chunk loaded;bytes.seekg(0);ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(out.str(),"123\nfunction\n1 2 3\n");EXPECT_EQ(ast.str(),out.str());
    std::weak_ptr<Callable> wf,wg,recursive;
    std::weak_ptr<BytecodeCell> cf,cg;
    {
        auto f=std::dynamic_pointer_cast<BytecodeFunction>(vm.globals().at("f").as_callable());
        auto g=std::dynamic_pointer_cast<BytecodeFunction>(vm.globals().at("g").as_callable());
        ASSERT_TRUE(f&&g);ASSERT_FALSE(f->captures().empty());ASSERT_FALSE(g->captures().empty());
        wf=f;wg=g;cf=f->captures().front();cg=g->captures().front();
        for(const auto& cell:f->captures())if(cell->value().is_callable()){
            auto candidate=std::dynamic_pointer_cast<BytecodeFunction>(cell->value().as_callable());
            if(candidate&&candidate->name()=="fact")recursive=candidate;
        }
        ASSERT_FALSE(recursive.expired());
    }
    gc::GCRegistry::instance().collect();
    EXPECT_FALSE(wf.expired());EXPECT_FALSE(cf.expired());EXPECT_FALSE(wg.expired());EXPECT_FALSE(cg.expired());EXPECT_FALSE(recursive.expired());
    vm.globals()["f"]=Value();vm.globals()["g"]=Value();gc::GCRegistry::instance().collect();
    EXPECT_TRUE(wf.expired());EXPECT_TRUE(cf.expired());EXPECT_TRUE(wg.expired());EXPECT_TRUE(cg.expired());EXPECT_TRUE(recursive.expired());
}

TEST(InterpreterTest, LexicalDefaultParametersUseCalleeAndEarlierBindings) {
    EXPECT_EQ(run_code(R"RVN(
        let x=7;fn f(a=x,b=a+1){return a+b;}
        fn shadow(){let x=100;return f();}
        println(shadow(),f(3),f(3,9));
        fn defaults(){let n=4;fn add(x=n,y=x+1){return x+y;}return add;}
        let d=defaults();println(d(),d(5),d(2,3));
    )RVN"),"15 7 12\n9 11 5\n");
}
TEST(InterpreterTest, GcPreservesSuspendedCallerAndCleanupPayloads) {
    EXPECT_EQ(run_code(R"RVN(
        fn collect(){gc_collect();}
        fn outer(){let a=[];push(a,a);collect();println(len(a));}outer();
        fn cycle(){let a=[];push(a,a);return a;}
        fn keep(a=cycle(),b=collect()){return len(a);}println(keep());
        fn need_caller(){let a=cycle();let f=fn(){collect();return 1;};f();println(len(a));}need_caller();
        fn cleanup(){let r={close:fn(){gc_collect();}};using a=r {let v=cycle();return v;}}
        println(len(cleanup()));
        fn thrown(){using a={close:fn(){gc_collect();}}{throw cycle();}}
        try{thrown();}catch(e){println(len(e));}
    )RVN"),"1\n1\n1\n1\n1\n");
}

TEST(InterpreterTest, ChannelQueuesRootCyclicPayloadsAndReleaseOnlyClosedDrainedHandles) {
    const std::string source=R"RVN(
        let ch=chan_create(1);
        fn put(){let a=[];push(a,a);chan_send(ch,a);}
        put();gc_collect();println(len(chan_recv(ch)));
        println(chan_release(ch),chan_close(ch),chan_release(ch),chan_release(ch));
        let other=chan_create(2);chan_send(other,1);chan_send(other,2);chan_close(other);
        println(chan_release(other),chan_recv(other),chan_recv(other),chan_recv(other),chan_release(other));
        let empty=chan_create(1);println(chan_recv_timeout(empty,0));chan_close(empty);chan_release(empty);
    )RVN";
    const auto expected="1\nfalse true true false\nfalse 1 2 nil true\nnil\n";
    EXPECT_EQ(run_code(source),expected);
    Lexer l(source);Parser p(l.tokenize());auto statements=p.parse();ASSERT_FALSE(p.has_error());
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements))<<compiler.error_message();
    std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));
    bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(out.str(),expected);
    for(const char* code:{"chan_create(-1);","chan_create(0.5);","chan_create(1e100);","chan_recv(1e100);","chan_send(-1,2);","chan_recv_timeout(1,1e100);"}) {
        EXPECT_THROW(run_code(code),RuntimeError);
    }
}

TEST(InterpreterTest, ChannelBlockedMutatorsPermitCollectionAndPreserveQueuedAndPendingValues) {
    using raven::concurrency::ChannelManager;
    struct Registration{
        Registration(){SafepointManager::instance().register_thread();}
        ~Registration(){SafepointManager::instance().unregister_thread();}
    };
    const auto wait_blocked=[](std::thread::id id){
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
        while(std::chrono::steady_clock::now()<deadline){
            if(SafepointManager::instance().get_thread_state(id)==MutatorState::InNativeBlocked)return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }return false;
    };
    auto& mgr=ChannelManager::instance();
    for(int repeat=0;repeat<4;++repeat){
        const auto id=mgr.create_channel(1);
        const auto ids=std::to_string(id);
        std::promise<std::string> received;auto receive=received.get_future();
        std::thread receiver([&]{
            Registration registration;
            try{received.set_value((repeat%2?run_vm_code:run_code)("println(len(chan_recv("+ids+")));"));}
            catch(...){received.set_exception(std::current_exception());}
        });
        const bool blocked=wait_blocked(receiver.get_id());
        if(!blocked){mgr.close_channel(id);receiver.join();mgr.release_channel(id);FAIL()<<"Receiver did not enter native wait";}
        auto before=gc::GCRegistry::instance().stats().total_collections;
        gc::GCRegistry::instance().collect();
        EXPECT_EQ(gc::GCRegistry::instance().stats().total_collections,before+1);
        EXPECT_EQ(run_code("fn put(){let a=[];push(a,a);chan_send("+ids+",a);}put();"),"");
        receiver.join();EXPECT_EQ(receive.get(),"1\n");EXPECT_TRUE(mgr.close_channel(id));EXPECT_TRUE(mgr.release_channel(id));
        const auto sid=mgr.create_channel(1);const auto sids=std::to_string(sid);
        run_code("fn put(){let a=[];push(a,a);chan_send("+sids+",a);}put();");
        std::promise<std::string> sent;auto send=sent.get_future();
        std::thread sender([&]{
            Registration registration;
            try{sent.set_value((repeat%2?run_vm_code:run_code)("let a=[];push(a,a);println(chan_send("+sids+",a));"));}
            catch(...){sent.set_exception(std::current_exception());}
        });
        if(!wait_blocked(sender.get_id())){mgr.close_channel(sid);sender.join();FAIL()<<"Sender did not enter native wait";}
        before=gc::GCRegistry::instance().stats().total_collections;gc::GCRegistry::instance().collect();
        EXPECT_EQ(gc::GCRegistry::instance().stats().total_collections,before+1);
        EXPECT_EQ(run_code("println(len(chan_recv("+sids+")));"),"1\n");
        sender.join();EXPECT_EQ(send.get(),"true\n");
        gc::GCRegistry::instance().collect();EXPECT_EQ(run_code("println(len(chan_recv("+sids+")));"),"1\n");
        EXPECT_TRUE(mgr.close_channel(sid));EXPECT_TRUE(mgr.release_channel(sid));
    }
}

TEST(InterpreterTest, AsyncWrapperAndThreadHandoffsRootCapturedArgumentsAndResults) {
    const std::string source=R"RVN(
        fn factory(){let a=[];push(a,a);async fn read(){return len(a);}return read;}
        let f=factory();gc_collect();let result=f();println(await result);chan_release(result);
        async fn inspect(a){sleep(1);gc_collect();return len(a);}
        fn begin(){let a=[];push(a,a);return inspect(a);}
        for i in range(0,10){let c=begin();gc_collect();if await c != 1{panic("async arg lost");}chan_release(c);}
        println("args");
        fn send_later(ch){let a=[];push(a,a);spawn(fn(){sleep(1);gc_collect();chan_send(ch,len(a));});}
        for i in range(0,10){let ch=chan_create(1);send_later(ch);gc_collect();if chan_recv(ch)!=1{panic("spawn capture lost");}chan_close(ch);chan_release(ch);}
        println("spawn");
        async fn make(){let a=[];push(a,a);return a;}
        for i in range(0,10){let c=make();while chan_len(c)==0{sleep(1);}gc_collect();if len(await c)!=1{panic("async result lost");}chan_release(c);}
        println("results");
        async fn defaulted(x=4){return x;}let d=defaulted();println(await d);chan_release(d);
        async fn rest(x,...args){return x+len(args);}let v=rest(3,1,2);println(await v);chan_release(v);
    )RVN";
    EXPECT_EQ(run_code(source),"1\nargs\nspawn\nresults\n4\n5\n");
    EXPECT_THROW(run_code("async fn require(x){return x;}require();"),RuntimeError);
    EXPECT_THROW(run_code("async fn require(x,...rest){return x;}require();"),RuntimeError);
}
TEST(InterpreterTest, SpawningCorvusFunctionsRejectsUnownedCrossThreadVM) {
    Lexer l("fn work(){return 1;}spawn(work);");Parser p(l.tokenize());auto statements=p.parse();ASSERT_FALSE(p.has_error());
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements))<<compiler.error_message();
    std::ostringstream out;VM vm(out);EXPECT_EQ(vm.run(chunk),InterpretResult::RuntimeError);
}

TEST(InterpreterTest, GcReclaimsInterpretedClosureOnlyRecursiveMutualAndAsyncCycles) {
    std::ostringstream out;Interpreter interp(out);
    const auto run=[&](const std::string& source){
        Lexer lex(source);Parser parser(lex.tokenize());auto statements=parser.parse();ASSERT_FALSE(parser.has_error());
        interp.interpret(statements);
    };
    const auto weak=[&](const char* name){return std::weak_ptr<Callable>(
        interp.globals()->get(Token{TokenType::Identifier,name,0,0}).as_callable());};
    run(R"RVN(
        fn factory(){fn local(n){if n<=1{return 1;}return n*local(n-1);}return local;}
        let f=factory();
        fn mutual(){let a=nil;let b=nil;a=fn(){return b;};b=fn(){return a;};return a;}
        let g=mutual();
        fn async_factory(){let a=[];push(a,a);async fn read(){return len(a);}return read;}
        let h=async_factory();
        fn acyclic(){return fn(){return 14;};}let only=acyclic();
        fn class_factory(){class Local { value(){return 42;} }return Local;}let klass=class_factory();
    )RVN");
    auto f=weak("f"),g=weak("g"),h=weak("h"),only=weak("only"),klass=weak("klass");
    gc::GCRegistry::instance().collect();
    EXPECT_FALSE(f.expired());EXPECT_FALSE(g.expired());EXPECT_FALSE(h.expired());EXPECT_FALSE(only.expired());EXPECT_FALSE(klass.expired());
    run("println(f(5));println(type(g()()));let result=h();println(await result);chan_release(result);println(only());println(klass().value());");
    raven::concurrency::SpawnRegistry::instance().join_all(-1);
    EXPECT_EQ(out.str(),"120\nfunction\n1\n14\n42\n");
    run("f=nil;g=nil;h=nil;only=nil;klass=nil;");
    gc::GCRegistry::instance().collect();
    EXPECT_TRUE(f.expired());EXPECT_TRUE(g.expired());EXPECT_TRUE(h.expired());EXPECT_TRUE(only.expired());EXPECT_TRUE(klass.expired());
    const auto before=gc::GCRegistry::instance().tracked_lexical_functions();
    run("let temp=nil;for i in range(0,1000){temp=factory();}temp=nil;gc_collect();");
    gc::GCRegistry::instance().collect();
    EXPECT_LE(gc::GCRegistry::instance().tracked_lexical_functions(),before+4);
}

TEST(InterpreterTest, AutomaticCycleCollectionAtAstAndVmSafepointsIsOptIn) {
    auto& registry=gc::GCRegistry::instance();
    struct Reset{~Reset(){gc::GCRegistry::instance().configure_automatic(false,4096);}} reset;
    registry.configure_automatic(false,4096);
    EXPECT_FALSE(registry.automatic_stats().enabled);EXPECT_FALSE(registry.automatic_stats().pending);
    const std::string source=R"RVN(
        println(gc_auto(true,64));
        fn factory(){let a=[];push(a,a);fn inner(){return len(a);}return inner;}
        let retained=factory();
        fn work(){let a=[];push(a,a);return a;}let saved=work();
        for i in range(0,1200){let dead=work();let fn_dead=factory();}
        println(retained(),len(saved),gc_stats().auto_enabled,gc_stats().auto_threshold);
        println(gc_auto(false,64),gc_stats().auto_enabled);
    )RVN";
    auto before=registry.stats().total_collections;
    EXPECT_EQ(run_code(source),"false\n1 1 true 64\ntrue false\n");
    EXPECT_GT(registry.stats().total_collections,before+10);
    registry.collect();before=registry.stats().total_collections;
    Lexer l(source);Parser p(l.tokenize());auto statements=p.parse();ASSERT_FALSE(p.has_error());
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements))<<compiler.error_message();
    std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);
    Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;{VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);}
    EXPECT_EQ(out.str(),"false\n1 1 true 64\ntrue false\n");EXPECT_GT(registry.stats().total_collections,before+10);
    EXPECT_FALSE(registry.automatic_stats().enabled);EXPECT_FALSE(registry.automatic_stats().pending);
    for(auto source:{"gc_auto(true,63);","gc_auto(true,64.5);","gc_auto(1,64);","gc_auto(true,1e20);"}){
        EXPECT_THROW(run_code(source),RuntimeError);
    }
}
TEST(InterpreterTest, AutomaticCollectionReclaimsWeakUnreachableClosureAndArrayAndKeepsAsyncResults) {
    auto& registry=gc::GCRegistry::instance();
    struct Reset{~Reset(){gc::GCRegistry::instance().configure_automatic(false,4096);}} reset;
    registry.configure_automatic(false,4096);
    std::ostringstream out;Interpreter interp(out);
    const auto run=[&](const std::string& src){Lexer l(src);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());interp.interpret(stmts);};
    run("fn make(){fn self(){return self;}return self;}let f=make();let a=[];push(a,a);");
    std::weak_ptr<Callable> f=interp.globals()->get(Token{TokenType::Identifier,"f",0,0}).as_callable();
    std::weak_ptr<std::vector<Value>> a=interp.globals()->get(Token{TokenType::Identifier,"a",0,0}).as_array();
    run("gc_auto(true,64);f=nil;a=nil;for i in range(0,256){let x=[];push(x,x);}gc_auto(false,64);");
    EXPECT_TRUE(f.expired());EXPECT_TRUE(a.expired());
    const auto before=registry.stats().total_collections;
    run(R"RVN(
        gc_auto(true,64);
        async fn make_async(n){let saved=[];push(saved,saved);for i in range(0,n){let a=[];push(a,a);}return len(saved);}
        let a=make_async(512);let b=make_async(512);println(await a,await b);
        chan_release(a);chan_release(b);gc_auto(false,64);
    )RVN");
    raven::concurrency::SpawnRegistry::instance().join_all(-1);
    EXPECT_EQ(out.str(),"1 1\n");EXPECT_GT(registry.stats().total_collections,before+5);
}

TEST(InterpreterTest, BackgroundWorkersLeaseOwnedGlobalEnvironmentUntilLastTaskExits) {
    using raven::concurrency::ChannelManager;using raven::concurrency::SpawnRegistry;
    auto& manager=ChannelManager::instance();auto& registry=gc::GCRegistry::instance();
    const auto read=[](Interpreter& interp,const char* name){return interp.globals()->get(Token{TokenType::Identifier,name,0,0});};
    auto receive=[&](int64_t id){auto channel=manager.get_channel(id);if(!channel)return Value();
        std::unique_lock lock(channel->mtx);if(!channel->cv_recv.wait_for(lock,std::chrono::seconds(3),[&]{return !channel->queue.empty();}))return Value();
        auto result=channel->queue.front();channel->queue.pop_front();return result;};
    for(int round=0;round<10;++round){
        int64_t gate=0,first=0,second=0,spawned=0;std::weak_ptr<Environment> session;
        std::weak_ptr<Callable> function;std::weak_ptr<std::vector<Value>> payload;
        {
            std::ostringstream out;Interpreter interp(out);
            Lexer lexer(R"RVN(
                let gate=chan_create(2);let spawned=chan_create(1);let data=[];push(data,data);
                fn read_global(){return len(data)+41;}
                fn nested(){chan_send(spawned,read_global());}
                fn outer(){spawn(nested);}
                async fn work(){chan_recv(gate);return read_global();}
                async fn dispatch(){chan_recv(gate);spawn(outer);return read_global();}
                let first=work();let second=dispatch();
            )RVN");Parser parser(lexer.tokenize());auto statements=parser.parse();ASSERT_FALSE(parser.has_error());interp.interpret(statements);
            gate=read(interp,"gate").as_number();first=read(interp,"first").as_number();second=read(interp,"second").as_number();spawned=read(interp,"spawned").as_number();
            session=interp.globals();function=read(interp,"read_global").as_callable();payload=read(interp,"data").as_array();
        }
        EXPECT_FALSE(session.expired());registry.collect();EXPECT_FALSE(function.expired());EXPECT_FALSE(payload.expired());
        auto channel=manager.get_channel(gate);ASSERT_TRUE(channel);{
            std::lock_guard lock(channel->mtx);channel->queue.push_back(Value(true));channel->queue.push_back(Value(true));channel->cv_recv.notify_all();
        }
        for(auto id:{first,second,spawned}){
            auto value=receive(id);EXPECT_TRUE(value.is_number());if(value.is_number())EXPECT_EQ(value.as_number(),42);
        }
        SpawnRegistry::instance().join_all(-1);registry.collect();
        EXPECT_TRUE(function.expired());EXPECT_TRUE(payload.expired());EXPECT_TRUE(session.expired());
        for(auto id:{gate,first,second,spawned})manager.release_channel(id);
    }
    // Public externally provided environments remain caller-owned.
    auto external=std::make_shared<Environment>();external->define("original",Value(19.0));
    {std::ostringstream out;Interpreter interp(external,out);Lexer lexer("let other=original+1;");Parser parser(lexer.tokenize());interp.interpret(parser.parse());}
    EXPECT_EQ(external->get(Token{TokenType::Identifier,"other",0,0}).as_number(),20);
}

TEST(InterpreterTest, BulkArrayReserveAndExtendValidateAndLockSharedStorage){
    using namespace raven::builtin;
    Value a(std::make_shared<std::vector<Value>>()),b(std::make_shared<std::vector<Value>>());EXPECT_GE(array_reserve(a,Value(2000)).as_number(),2000);EXPECT_EQ(length(a).as_number(),0);
    array_push(a,Value(1));array_push(a,Value(2));auto alias=a;EXPECT_EQ(array_extend(a,alias).as_number(),4);EXPECT_EQ(a.as_array(),alias.as_array());EXPECT_EQ((*a.as_array())[2].as_number(),1);
    array_push(b,Value(3));EXPECT_EQ(array_extend(a,b).as_number(),5);const auto capacity=array_capacity(a).as_number();EXPECT_EQ(array_reserve(a,Value(0)).as_number(),capacity);
    for(auto bad:{Value(-1),Value(1.5),Value(1000001),Value(std::numeric_limits<double>::infinity()),Value(std::numeric_limits<double>::quiet_NaN()),Value("5")}){EXPECT_THROW(array_reserve(a,bad),RuntimeError);EXPECT_EQ(length(a).as_number(),5);}
    EXPECT_THROW(array_extend(a,Value(2)),RuntimeError);
    EXPECT_THROW(array_capacity(Value(2)),RuntimeError);
    Value big(std::make_shared<std::vector<Value>>(1000000,Value(1)));EXPECT_THROW(array_extend(big,b),RuntimeError);EXPECT_EQ(length(big).as_number(),1000000);
    auto shared=Value(std::make_shared<std::vector<Value>>()),chunk=Value(std::make_shared<std::vector<Value>>(100,Value(7)));std::vector<std::thread> threads;
    for(int i=0;i<4;++i)threads.emplace_back([&]{for(int j=0;j<100;++j)array_extend(shared,chunk);});for(auto& t:threads)t.join();EXPECT_EQ(length(shared).as_number(),40000);for(const auto& v:*shared.as_array())ASSERT_EQ(v.as_number(),7);
    std::vector<Value> holders;Value x(std::make_shared<std::vector<Value>>());auto* mutex=&raven::concurrency::ContainerLock::get_mutex(x.as_array().get());for(int i=0;i<10000;i++){holders.emplace_back(std::make_shared<std::vector<Value>>());if(&raven::concurrency::ContainerLock::get_mutex(holders.back().as_array().get())==mutex){array_push(holders.back(),Value(42));EXPECT_EQ(array_extend(x,holders.back()).as_number(),1);break;}}EXPECT_EQ(length(x).as_number(),1);
}

TEST(InterpreterTest, SourceBundleFindsInstalledPackageFromNestedEntry) {
    raven::platform::TemporaryDirectory temp;
    ASSERT_FALSE(temp.path().empty());
    namespace fs=std::filesystem;
    const auto root=temp.path()/"project with spaces";
    fs::create_directories(root/"src"/"nested");
    fs::create_directories(root/"raven_modules"/"example");
    std::ofstream(root/"raven.json")<<"{}";
    std::ofstream(root/"raven_modules"/"example"/"example.rvn")<<"import \"helper\";fn answer(){return base()+1;}";
    std::ofstream(root/"raven_modules"/"example"/"helper.rvn")<<"fn base(){return 41;}";
    const auto entry=root/"src"/"nested"/"main.rvn";
    const std::string source="import \"example\";println(answer());";
    std::ofstream(entry)<<source;
    EXPECT_EQ(modules::resolve_import("example",entry.parent_path(),entry.parent_path()),
              fs::canonical(root/"raven_modules"/"example"/"example.rvn"));
    EXPECT_EQ(modules::resolve_import("example/helper",entry.parent_path(),entry.parent_path()),
              fs::canonical(root/"raven_modules"/"example"/"helper.rvn"));
    {
        Lexer lexer(source);Parser parser(lexer.tokenize(),modules::no_module,entry.parent_path().string(),entry.parent_path().string());
        auto statements=parser.parse();ASSERT_FALSE(parser.has_error());
        std::ostringstream raw_out;Interpreter raw(raw_out);raw.push_source_file(entry.string());raw.interpret(statements);
        EXPECT_EQ(raw_out.str(),"42\n");
    }
    const auto bundle=modules::collect_source_bundle(entry,source);
    ASSERT_EQ(bundle.modules.size(),3u);
    std::ostringstream output;Interpreter interpreter(output);
    interpreter.set_source_bundle(std::make_shared<const modules::SourceBundle>(bundle));
    Lexer lexer(source);Parser parser(lexer.tokenize(),0);auto statements=parser.parse();ASSERT_FALSE(parser.has_error());interpreter.interpret(statements);
    EXPECT_EQ(output.str(),"42\n");
    fs::remove(root/"raven.json"); // direct install without a manifest
    EXPECT_EQ(modules::resolve_import("example",entry.parent_path(),entry.parent_path()),
              fs::canonical(root/"raven_modules"/"example"/"example.rvn"));
}

TEST(InterpreterTest, PortableSourceBundleRoundtripAndRejectsMalformedArtifacts) {
    raven::platform::TemporaryDirectory temp;ASSERT_FALSE(temp.path().empty());
    const auto f=temp.path()/"program.rvb";
    const modules::SourceBundle bundle{{{"import \"dep\";println(answer());",{{"dep",1}}},{"fn answer(){return 42;}",{}}}};
    modules::save_portable_bundle(f,bundle);
    const auto decoded=modules::load_portable_bundle(f);
    EXPECT_EQ(modules::encode_source_bundle(decoded),modules::encode_source_bundle(bundle));
    const auto read=[&]{std::ifstream in(f,std::ios::binary);return std::string(std::istreambuf_iterator<char>(in),{});};
    const auto data=read();
    modules::save_portable_bundle(f,bundle);EXPECT_EQ(read(),data);
    auto reject=[&](std::string_view bytes){std::ofstream out(f,std::ios::binary);out.write(bytes.data(),bytes.size());out.close();EXPECT_THROW(modules::load_portable_bundle(f),std::runtime_error);};
    for(std::size_t n=0;n<data.size();++n)reject(std::string_view(data).substr(0,n));
    reject(data+"trailing");
    auto invalid=bundle;invalid.modules[1].source="let =;";
    reject(data.substr(0,16)+modules::encode_source_bundle(invalid));
    auto missing=bundle;missing.modules[0].imports.clear();
    reject(data.substr(0,16)+modules::encode_source_bundle(missing));
    reject("not a bundle");EXPECT_THROW(modules::save_portable_bundle(f,bundle),std::runtime_error);EXPECT_EQ(read(),"not a bundle");
    auto executable=temp.path()/"wrong.txt";EXPECT_THROW(modules::save_portable_bundle(executable,bundle),std::runtime_error);
    EXPECT_FALSE(std::filesystem::exists(executable));
}

TEST(InterpreterTest, BytecodeSerializationRejectsUnrepresentableValuesBeforeReplacingOutput) {
    raven::platform::TemporaryDirectory temp;ASSERT_FALSE(temp.path().empty());
    const auto path=temp.path()/"existing.rvc";
    {std::ofstream out(path,std::ios::binary);out<<"previous";}
    auto read=[&]{std::ifstream in(path,std::ios::binary);return std::string(std::istreambuf_iterator<char>(in),{});};
    Chunk bad;bad.write_op(OpCode::Return,1);
    bad.add_constant(Value(std::make_shared<std::vector<Value>>()));
    std::ostringstream bytes;EXPECT_FALSE(BytecodeSerializer::serialize(bad,bytes));EXPECT_TRUE(bytes.str().empty());
    EXPECT_FALSE(BytecodeSerializer::save_to_file(path.string(),bad));EXPECT_EQ(read(),"previous");
    bad.constants.clear();bad.lines.clear();
    EXPECT_FALSE(BytecodeSerializer::save_to_file(path.string(),bad));EXPECT_EQ(read(),"previous");
    Chunk good;good.write_op(OpCode::Return,1);
    ASSERT_TRUE(BytecodeSerializer::save_to_file(path.string(),good));
    const auto saved=read();EXPECT_NE(saved,"previous");Chunk loaded;ASSERT_TRUE(BytecodeSerializer::load_from_file(path.string(),loaded));EXPECT_EQ(good.code,loaded.code);
    EXPECT_FALSE(BytecodeSerializer::save_to_file(temp.path().string(),good));EXPECT_EQ(read(),saved);
    const auto link=temp.path()/"link.rvc";std::error_code ec;std::filesystem::create_symlink(path,link,ec);
    if(!ec){EXPECT_FALSE(BytecodeSerializer::save_to_file(link.string(),good));EXPECT_EQ(read(),saved);}
}

TEST(InterpreterTest, BytecodeCanonicalLittleEndianAndBulkLineRoundtrip){
    Chunk c;c.add_constant(Value(true));c.add_constant(Value(1.5));c.add_constant(Value(std::string("A\0B",3)));c.write_op(OpCode::Return,-2);
    const unsigned char expected[]{0x7f,0x52,0x56,0x43,2,0,0,0,3,0,0,0,
        1,1,2,0,0,0,0,0,0,0xf8,0x3f,3,3,0,0,0,'A',0,'B',
        1,0,0,0,static_cast<unsigned char>(OpCode::Return),1,0,0,0,0xfe,0xff,0xff,0xff};
    const std::string canonical(reinterpret_cast<const char*>(expected),sizeof(expected));
    std::ostringstream os(std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(c,os));EXPECT_EQ(os.str(),canonical);
    Chunk decoded;std::istringstream in(canonical,std::ios::binary);ASSERT_TRUE(BytecodeSerializer::deserialize(in,decoded));
    EXPECT_EQ(decoded.code,c.code);EXPECT_EQ(decoded.lines,c.lines);
    for(std::size_t n=0;n<canonical.size();++n){std::istringstream bad(canonical.substr(0,n));EXPECT_FALSE(BytecodeSerializer::deserialize(bad,decoded));EXPECT_EQ(decoded.code,c.code);EXPECT_EQ(decoded.lines,c.lines);}
    std::istringstream trailing(canonical+"junk");std::string error;EXPECT_FALSE(BytecodeSerializer::deserialize(trailing,decoded,LegacyBytecodeDialect::Reject,&error));EXPECT_NE(error.find("trailing"),std::string::npos);EXPECT_EQ(decoded.lines,c.lines);
    Chunk large;for(int i=0;i<200000;++i)large.write_op(OpCode::Nil,i-100000);
    std::ostringstream out(std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(large,out));std::istringstream big(out.str(),std::ios::binary);
    ASSERT_TRUE(BytecodeSerializer::deserialize(big,decoded));EXPECT_EQ(decoded.code,large.code);EXPECT_EQ(decoded.lines,large.lines);
}

TEST(InterpreterTest, BoundedNameDistanceMatchesExactAndKeepsDeterministicScopeTies){
    std::mt19937 gen(131);
    for(int i=0;i<12000;++i){
        std::string a,b;
        for(unsigned j=gen()%40;j;--j)a.push_back(char('a'+gen()%6));
        for(unsigned j=gen()%40;j;--j)b.push_back(char('a'+gen()%6));
        if(i%2==0){b=a;for(unsigned j=gen()%5;j&&!b.empty();--j){const auto k=gen()%b.size();if(gen()%2)b[k]='z';else b.erase(k,1);}}
        const int exact=levenshtein_distance(a,b);
        for(int limit=0;limit<=3;++limit)ASSERT_EQ(bounded_name_distance(a,b,limit),std::min(exact,limit+1));
    }
    const std::string large(1000000,'x');auto almost=large;almost[500000]='y';
    EXPECT_EQ(bounded_name_distance(large,almost),1);EXPECT_EQ(bounded_name_distance(large,"short"),4);
    auto outer=std::make_shared<Environment>();outer->define("boat",Value(1));outer->define("coat",Value(2));
    auto inner=std::make_shared<Environment>(outer);inner->define("goat",Value(3));inner->define("foat",Value(4));
    EXPECT_EQ(inner->find_closest_name("toat"),"foat");
    EXPECT_EQ(inner->find_closest_name("cat"),"coat");
    EXPECT_TRUE(inner->find_closest_name("completelydifferent").empty());
}

TEST(InterpreterTest, SourceBundleLocalDiagnosticProvenanceIsCanonicalAndTransactional){
    namespace fs=std::filesystem;
    raven::platform::TemporaryDirectory temp;ASSERT_FALSE(temp.path().empty());
    auto root=temp.path(),entry=root/"main.rvn",dep=root/"dep.rvn";
    std::ofstream(entry)<<"import \"dep\";import \"./dep.rvn\";println(x);";
    std::ofstream(dep)<<"let x=42;";
    std::vector<fs::path> paths{root/"sentinel"};const auto bundle=modules::collect_source_bundle(entry,paths);
    ASSERT_EQ(bundle.modules.size(),2u);ASSERT_EQ(paths.size(),2u);
    EXPECT_EQ(paths[0],fs::canonical(entry));EXPECT_EQ(paths[1],fs::canonical(dep));
    EXPECT_EQ(bundle.modules[0].imports.at("dep"),bundle.modules[0].imports.at("./dep.rvn"));
    EXPECT_EQ(modules::encode_source_bundle(bundle).find(root.string()),std::string::npos);
    const auto old=paths;fs::remove(dep);EXPECT_THROW(modules::collect_source_bundle(entry,paths),std::runtime_error);
    EXPECT_EQ(paths,old);
}

TEST(InterpreterTest, LinearByteAndTextStdlibBoundsAndBinaryRoundtrip){
    EXPECT_EQ(run_code(R"RVN(
        import "stdlib/bytes";
        import "stdlib/strings";
        let data="a"+char(0)+char(255);
        let bytes=bytes_from_string(data);
        assert(bytes_to_string(bytes)==data,"byte roundtrip");
        let buf=create_buffer();buf.write_string(data);buf.write_string(data);assert(buf.string()==data+data,"buffer append");
        assert(str_repeat(data,3)==data+data+data,"repeat");
        assert(str_reverse(data)==char(255)+char(0)+"a","reverse");
        assert(str_pad_left("ab",5,"x")=="xxxab","pad left");
        assert(str_pad_right("ab",5,"y")=="abyyy","pad right");
        let bad=0;
        try{string_from_bytes([256]);}catch(e){bad+=1;}
        try{str_repeat("x",1.5);}catch(e){bad+=1;}
        try{str_repeat("xx",67108864);}catch(e){bad+=1;}
        println(bad);
    )RVN"),"3\n");
}

TEST(InterpreterTest, NumericCollectionExtremaReportRavenErrorOnNonNumericValues){
    EXPECT_EQ(run_code(R"RVN(
        let errors=0;
        try{arr_min([1,"x"]);}catch(e){errors+=1;}
        try{arr_max(["x",1]);}catch(e){errors+=1;}
        println(errors,sum([1,"x",2]),arr_min([])==nil);
    )RVN"),"2 3 true\n");
}

TEST(InterpreterTest, StringModuleCountingAndPatternPaddingDoNotLoopOrLoseBytes){
    EXPECT_EQ(run_code(R"RVN(
        import "stdlib/strings";
        import "stdlib/string_utils";
        import "stdlib/strings/padding";
        println(str_count("aaaa","aa"),count_occurrences("aaaa","aa"),starts_with("abc","ab"),ends_with("abc","bc"));
        println(pad_start("x",4,"ab"),pad_end("x",4,"ab"),pad_start("x",4,""));
        let errors=0;try{pad_start("x",67108864,"123456789");}catch(e){errors+=1;}
        println(errors);
    )RVN"),"2 3 true true\nababx xabab    x\n1\n");
}

TEST(InterpreterTest, LazyScannersAndStringBuildersPreserveTokenBytesAndLength){
    EXPECT_EQ(run_code(R"RVN(
        import "stdlib/bufio";
        import "stdlib/strings/builder";
        import "stdlib/bytes";
        let scan=create_scanner("a\r\n\nlast\n");let lines=[];
        while scan.scan(){push(lines,scan.text());}
        assert(lines==["a\r","","last",""] && scan.text()=="","lines");
        let empty=create_scanner("");assert(empty.scan() && empty.text()=="" && !empty.scan(),"empty source");
        let words=create_word_scanner("  one  \ttwo\t three ");let tokens=[];
        while words.scan(){push(tokens,words.text());}
        assert(tokens==["one","two","three"] && words.text()=="three","tokens");
        let builder=create_string_builder();builder.write("a"+char(0));builder.write_line("b");builder.write("");
        assert(builder.len()==4 && builder.to_string()=="a"+char(0)+"b\n","builder");
        builder.clear();assert(builder.len()==0 && builder.to_string()=="","clear");
        let buf=create_buffer();buf.write_byte(255);buf.write_string("x");assert(buf.string()==char(255)+"x","bytes");
        let errors=0;try{buf.write_byte(256);}catch(e){errors+=1;}try{text_index_from("x","x",-1);}catch(e){errors+=1;}
        try{_create_token_scanner("x","");}catch(e){errors+=1;}
        println(errors,buf.len(),text_index_from("a"+char(0)+"b",char(0),1),text_index_from("a","",2));
    )RVN"),"3 2 1 -1\n");
}

TEST(InterpreterTest, ModularQueueDequeAndChunkBounds){
    const std::string code=R"RVN(
        import "stdlib/collections/queue";
        import "stdlib/collections/deque";
        import "stdlib/slices";
        import "stdlib/iter";
        let q=new_queue();let d=create_deque();let i=0;
        while i<513 { q.enqueue(i);d.push_back(i);i+=1; }
        i=0;while i<257 { assert(q.dequeue()==i,"queue");assert(d.pop_front()==i,"front");i+=1; }
        d.push_front(nil);d.push_back(513);assert(d.pop_front()==nil && d.pop_back()==513,"ends");
        let snapshot=d.to_array();assert(len(snapshot)==256 && snapshot[0]==257 && snapshot[255]==512,"snapshot");
        i=512;while i>=257 { assert(d.pop_back()==i,"back");i-=1; }
        i=257;while i<513 { assert(q.peek()==i && q.dequeue()==i,"fifo");i+=1; }
        assert(d.is_empty() && q.is_empty(),"empty");
        assert(slices_chunk([1,2,3,4,5],2)==[[1,2],[3,4],[5]],"slice chunk");
        assert(chunk([1,2,3,4,5],2)==[[1,2],[3,4],[5]],"iterator chunk");
        assert(slices_take([1,2],999)==[1,2] && slices_drop([1,2],999)==[],"clamp");
        let errors=0;for let n in [0,-1,1.5,"bad",9007199254740992] {
            try{slices_chunk([1],n);}catch(e){errors+=1;}try{chunk([1],n);}catch(e){errors+=1;}
        }
        println(errors,d.size(),q.size());
    )RVN";
    EXPECT_EQ(run_code(code),"10 0 0\n");
}


TEST(InterpreterTest, StableUniqueUsesTypedAndStructuralEquality){
    EXPECT_EQ(run_code(R"RVN(
    let a=[];push(a,a);let b=[];push(b,b);
    let result=arr_unique([1,"1",true,"true",nil,"nil",-0,0,1,"1",[1],[1],{"x":1,"y":2},{"y":2,"x":1},a,b]);
    println(len(result),type(result[0]),type(result[1]),type(result[2]),type(result[4]),type(result[7]),type(result[8]),type(result[9]));
    let errors=0;try{arr_unique("bad");}catch(e){errors+=1;}println(errors);
    )RVN"),"10 number string bool nil array map array\n1\n");
    EXPECT_EQ(run_code(R"RVN(
        import "stdlib/slices";let input=[1,"1",1,2,"2",2];let output=slices_unique(input);println(output,input);
    )RVN"),"[1, \"1\", 2, \"2\"] [1, \"1\", 1, 2, \"2\", 2]\n");
}

TEST(InterpreterTest, SparsePackedBitSetCountsAndReleasesWords){
    EXPECT_EQ(run_code(R"RVN(
        import "stdlib/collections/bit_set";let b=create_bit_set(0);let i=0;
        while i<1024 {b.set(i);i+=1;}println(b.count(),b.word_count());
        i=0;while i<1024 {b.clear_bit(i);i+=1;}println(b.count(),b.word_count());
        b.set(9007199254740991);b.set(32);b.set(0);b.set(0);println(b.to_array());
        b.toggle(9007199254740991);b.toggle(32);println(b.count(),b.word_count(),b.get(0));
        let errors=0;for let x in [-1,1.5,"x",9007199254740992]{try{b.get(x);}catch(e){errors+=1;}}println(errors);
    )RVN"),"1024 32\n0 0\n[0, 32, 9007199254740991]\n1 1 true\n4\n");
}

TEST(InterpreterTest, LazyRingBufferPreservesOverwriteAndReleasesStorage){
    EXPECT_EQ(run_code(R"RVN(
        import "stdlib/collections/ring_buffer";let b=create_ring_buffer(1000000);println(b.capacity(),b.storage_slots());b.push(nil);b.push(5);println(b.storage_slots(),b.to_array());b.pop();b.pop();println(b.storage_slots());
        let small=create_ring_buffer(3);println(small.push(1),small.push(2),small.push(3),small.push(4));println(small.to_array());println(small.pop(),small.pop(),small.pop(),small.storage_slots());
        let errors=0;for let cap in [0,-1,1.5,"x",1000001]{try{create_ring_buffer(cap);}catch(e){errors+=1;}}println(errors);
    )RVN"),"1000000 0\n2 [nil, 5]\n0\ntrue true true false\n[2, 3, 4]\n2 3 4 0\n5\n");
}

TEST(InterpreterTest, ScalarSetAndInterningKeepTypedKeysDistinct){
    EXPECT_EQ(run_code(R"RVN(
        import "stdlib/collections/set";import "stdlib/unique";
        let s=new_set();let values=[1,"1",true,"true",nil,"nil",0,-0,1.0000000000000002,1.0000000000000004];
        for let v in values {s.add(v);assert(unique_make(v)==v,"typed");}
        println(s.size(),unique_size());s.remove("1");s.remove(nil);println(s.has(1),s.has("1"),s.has("nil"),s.has(nil));
        let errors=0;for let v in [[1],{"a":1},fn(){return 1;}] {try{s.add(v);}catch(e){errors+=1;}try{unique_make(v);}catch(e){errors+=1;}}
        println(errors,s.size(),unique_size());
    )RVN"),"9 9\ntrue false true false\n6 7 9\n");
}

TEST(InterpreterTest, LruCacheConstantTimeRecencyAndIndependentKeys){
    EXPECT_EQ(run_code(R"RVN(
        import "stdlib/cache";let c=create_lru_cache(3);c.set("a",1);c.set("b",nil);c.set("c",3);
        println(c.keys(),c.has("b"),c.get("a"));c.set("d",4);println(c.keys(),c.has("b"));
        let copy=c.keys();push(copy,"bad");println(c.keys());c.delete("a");c.set("c",30);println(c.keys(),c.get("c"),c.size());
        let zero=create_lru_cache(0);zero.set("a",1);println(zero.size(),zero.get("a"),zero.keys());
        let errors=0;for let n in [-1,1.5,"bad",1000001]{try{create_lru_cache(n);}catch(e){errors+=1;}}try{c.set(1,"wrong");}catch(e){errors+=1;}println(errors);
    )RVN"),"[\"a\", \"b\", \"c\"] true 1\n[\"c\", \"a\", \"d\"] false\n[\"c\", \"a\", \"d\"]\n[\"d\", \"c\"] 30 2\n0 nil []\n5\n");
}

TEST(InterpreterTest, TtlCacheMonotonicExpiryAndPruning){
    EXPECT_EQ(run_code(R"RVN(
        import "stdlib/cache";let t=0;let now=fn(){return t;};let c=create_ttl_cache(5,now);
        c.set("a",nil);t=1;c.set("b",2);t=3;c.set("a",10);t=6;println(c.prune(),c.has("a"),c.has("b"),c.get("a"));
        t=2;println(c.size());t=8;println(c.prune(),c.size());let z=create_ttl_cache(0,now);z.set("x",1);println(z.size());
        let regular=create_ttl_cache(10);regular.set("x",1);sleep(25);println(regular.has("x"));
    )RVN"),"1 true false 10\n1\n1 0\n0\ntrue\n");
}

TEST(InterpreterTest, ModularPriorityQueueStableTiesAndFinitePriorities){
    EXPECT_EQ(run_code(R"RVN(
        import "stdlib/collections/priority_queue";let q=create_priority_queue();
        q.push("a",2);q.push("first",-1);q.push("second",-1);q.push(nil,0.5);q.push("b",2);
        println(q.peek_priority(),q.pop(),q.pop(),q.pop(),q.pop(),q.pop(),q.is_empty());
        let errors=0;for let v in ["bad",nil,true]{try{q.push(1,v);}catch(e){errors+=1;}}
        println(errors,q.size());
    )RVN"),"-1 first second nil a b true\n3 0\n");
}

TEST(InterpreterTest, EventEmitterReentrantSubscriptionsAndOnceSemantics){
    EXPECT_EQ(run_code(R"RVN(
import "stdlib/event";
let e=create_emitter();let calls=[];let victim=nil;
let first=e.on("x",fn(n){push(calls,"a"+str(n));if n==1 {e.unsubscribe("x",victim);e.on("x",fn(v){push(calls,"c"+str(v));});}});
victim=e.on("x",fn(n){push(calls,"b"+str(n));});
e.once("x",fn(n){push(calls,"o"+str(n));e.emit("x",2);});
e.emit("x",1);e.emit("x",3);
assert(calls==["a1","o1","a2","c2","a3","c3"],"event fixture");
assert(!e.unsubscribe("x",first+0.25),"fractional ID");assert(e.listener_count("x")==2,"event fixture");assert(!e.unsubscribe("x",victim),"event fixture");assert(e.unsubscribe("x",first),"event fixture");
e.off("x");assert(e.listener_count("x")==0,"event fixture");e.emit("x",9);
let r=create_emitter();let log=[];r.on("z",fn(n){push(log,"old");r.off("z");r.on("z",fn(v){push(log,"new");});});
r.on("z",fn(n){push(log,"removed");});r.emit("z",0);r.emit("z",0);assert(log==["old","new"],"event fixture");
let q=create_emitter();let count=0;let i=0;while i<100{q.once("burst",fn(v){count+=v;});i+=1;}
q.emit("burst",2);q.emit("burst",2);assert(count==200,"event fixture");assert(q.listener_count("burst")==0,"event fixture");
let p=create_emitter();let failures=0;p.once("x",fn(v){panic("callback");});try{p.emit("x",nil);}catch(ex){failures+=1;}
assert(p.listener_count("x")==0,"event fixture");try{p.on("x",nil);}catch(ex){failures+=1;}
assert(failures==2,"event fixture");println("event PASS",len(calls),count,failures);

    )RVN"),"event PASS 6 200 2\n");
}

TEST(InterpreterTest, ModularBalancedTreeSortedAndPermutedInsertions){
    EXPECT_EQ(run_code(R"RVN(
        import "stdlib/collections/binary_search_tree";let t=create_bst();let i=0;
        while i<512{t.insert(i);i+=1;}t.insert(200);
        println(t.size(),t.height(),t.min(),t.max(),t.lower_bound(200.5),t.upper_bound(511));
        let a=t.in_order();println(a[200],a[511],t.contains(500),t.contains("500"));
        let errors=0;try{t.insert("bad");}catch(e){errors+=1;}t.clear();
        for let s in ["z","a","m"]{t.insert(s);}
        println(t.in_order(),t.lower_bound("b"),t.upper_bound("m"),errors);
    )RVN"),"512 10 0 511 201 nil\n200 511 true false\n[\"a\", \"m\", \"z\"] m z 1\n");
}

TEST(InterpreterTest, ModularTrieBoundedSortedPrefixRemovalAndUtf8){
    EXPECT_EQ(run_code(R"RVN(
        import "stdlib/collections/trie";
        let t=create_trie();for let w in ["","raven","ra","rapid","ravine","שלום","שלג","של","raven"]{t.insert(w);}
        println(t.size(),t.prefix_count("ra"),t.prefix_count("של"));
        println(t.words_with_prefix("ra",2),t.words_with_prefix("של"));
        println(t.remove("ra"),t.contains("ra"),t.starts_with("ra"),t.prefix_count("ra"));
        let word=text_repeat("x",4096);t.insert(word);println(t.words_with_prefix("x",1)==[word],t.remove(word),t.starts_with("x"));
        let errors=0;try{t.insert(5);}catch(e){errors+=1;}try{t.words_with_prefix("",-1);}catch(e){errors+=1;}
        println(errors,t.remove(""),t.contains(""),t.starts_with(""));
    )RVN"),"8 4 3\n[\"ra\", \"rapid\"] [\"של\", \"שלג\", \"שלום\"]\ntrue false true 3\ntrue true false\n2 true false true\n");
}

TEST(InterpreterTest, ModularLinkedListIndexedEditsAndTailTraversal){
    EXPECT_EQ(run_code(R"RVN(
        import "stdlib/collections/linked_list";let l=create_linked_list();
        l.push_back(20);l.push_front(10);l.push_back(40);
        println(l.insert_at(2,30),l.insert_at(4,nil),l.get(3),l.size());
        println(l.remove_at(4),l.remove_at(1),l.to_array());
        println(l.get(1.5),l.remove_at(-1),l.insert_at("1",0),l.pop_front(),l.pop_back(),l.peek_front());
        l.clear();l.insert_at(0,99);println(l.size(),l.peek_back(),l.is_empty());
    )RVN"),"true true 40 5\nnil 20 [10, 30, 40]\nnil nil false 10 40 30\n1 99 false\n");
}

TEST(InterpreterTest, DeferredPromiseSettlesOnceReleasesCallbacksAndMaps){
    EXPECT_EQ(run_code(R"RVN(
        import "stdlib/promise";let d=create_deferred();let p=d.promise;let log=[];
        p.then(fn(v){push(log,"a"+str(v));p.then(fn(x){push(log,"nested"+str(x));});});
        p["catch"](fn(v){push(log,"bad");});p.on_settled(fn(state,v){push(log,state);});
        p.then(fn(v){throw "callback";});p.then(fn(v){push(log,"last");});
        let m=p.map(fn(v){return v*2;});let errors=0;try{d.resolve(5);}catch(e){errors+=1;}
        println(log,p.state(),p.value(),m.value(),p.pending_callbacks(),errors,d.reject("late"));
        let rejected=promise_reject("reason").map(fn(v){return 10;});
        let got=nil;rejected.on_reject(fn(v){got=v;});println(rejected.state(),got);
        let invalid=promise_resolve(1).map(fn(v){throw "transform";});println(invalid.state());
    )RVN"),"[\"a5\", \"nested5\", \"fulfilled\", \"last\"] fulfilled 5 10 0 1 false\nrejected reason\nrejected\n");
}

TEST(InterpreterTest, ContainerListAndSparseRingReuseBoundedCollections){
    EXPECT_EQ(run_code(R"RVN(
        import "stdlib/container/list";import "stdlib/container/ring";
        let l=create_list();l.push_back(1);l.push_front(2);let snap=l.to_array();snap[0]=99;
        println(l.len(),l.pop_front(),l.pop_back(),l.is_empty());
        let r=create_ring(1000000);println(r.allocated_slots(),r.value());r.set_value("first");r.prev();r.set_value("last");
        println(r.position(),r.value(),r.advance(1),r.value(),r.allocated_slots());
        r.set_value(nil);println(r.allocated_slots());r.clear();println(r.position(),r.allocated_slots(),r.len());
        let e=create_ring(0);println(e.advance(-8),e.value());
        let faults=0;try{create_ring(1.5);}catch(e){faults+=1;}try{e.advance("1");}catch(e){faults+=1;}println(faults);
    )RVN"),"2 2 1 true\n0 nil\n999999 last 0 first 2\n1\n0 0 1000000\n0 nil\n2\n");
}

TEST(InterpreterTest, ChecksumsAndExactRouteRegistryModulesParseAndRun){
    EXPECT_EQ(run_code(R"RVN(
        import "stdlib/hash/crc32";import "stdlib/hash/adler32";import "stdlib/http/router";
        let r=create_router();r.add("GET","/","home");r.add("POST","/","post");r.add("A B","C",1);r.add("A","B C",2);
        println(r.lookup("GET","/"),r["match"]("POST","/"),r.lookup("A B","C"),r.lookup("A","B C"),r.lookup("GET","/missing"));
        let data=string_from_bytes(range(0,256));println(crc32_checksum(""),adler32_checksum(""),crc32_checksum("123456789"),adler32_checksum("123456789"));
        println(crc32_checksum(data),adler32_checksum(data));
        let errors=0;try{crc32_ieee(1);}catch(e){errors+=1;}try{adler32_bytes(nil);}catch(e){errors+=1;}println(errors);
    )RVN"),"home post 1 2 nil\n0 1 3421780262 152961502\n688229491 2918612865\n2\n");
}

TEST(InterpreterTest, OptionalGzipByteRoundTripAndBoundedDecode){
    if(!raven::gzip::available()) GTEST_SKIP()<<"Optional gzip codec unavailable";
    EXPECT_EQ(run_code(R"RVN(
        import "stdlib/compress/gzip";
        let raw=string_from_bytes(range(0,256))+text_repeat("Raven",2000);
        let packed=gzip_compress_bytes(raw,6);println(gzip_available(),gzip_decompress_bytes(packed,len(raw))==raw,gzip_decompress_string(gzip_compress_string(raw))==raw);
        let errors=0;try{gzip_decompress_bytes(packed,len(raw)-1);}catch(e){errors+=1;}
        try{gzip_decompress_bytes(packed+"x",len(raw));}catch(e){errors+=1;}try{gzip_compress_bytes(raw,1.5);}catch(e){errors+=1;}
        println(gzip_decompress_bytes(gzip_compress_bytes("",6),0)=="",errors);
    )RVN"),"true true true\ntrue 3\n");
}

TEST(InterpreterTest, OptionalGzipNativePermissionHonoredBeforeLoading){
    std::ostringstream out;Interpreter interp(out);SandboxConfig sandbox;sandbox.enabled=true;sandbox.allow_ffi=false;interp.set_sandbox(sandbox);
    const auto call=[&](const char* name,std::vector<Value> args){
        return interp.globals()->get(Token{TokenType::Identifier,name,1,1}).as_callable()->call(interp,args);
    };
    EXPECT_THROW(call("gzip_available",{}),RuntimeError);
    EXPECT_THROW(call("gzip_compress_bytes",{Value("x"),Value(6.0)}),RuntimeError);
    EXPECT_THROW(call("gzip_decompress_bytes",{Value("x"),Value(100.0)}),RuntimeError);
}

TEST(InterpreterTest, AtomicFileReplacementPreservesBytesAndRejectsInvalidDestination){
    platform::TemporaryDirectory dir;ASSERT_FALSE(dir.path().empty());const auto path=dir.path()/"atomic data bytes";
    std::ostringstream out;Interpreter interp(out);
    const auto call=[&](const char* name,std::vector<Value> args){
        return interp.globals()->get(Token{TokenType::Identifier,name,1,1}).as_callable()->call(interp,args);
    };
    const std::string data{"a\0\xff",3};
    EXPECT_TRUE(call("write_file_atomic",{Value(path.string()),Value("old")}).as_bool());
    EXPECT_TRUE(call("write_file_atomic",{Value(path.string()),Value(data)}).as_bool());
    EXPECT_EQ(call("read_file",{Value(path.string())}).as_string(),data);
    EXPECT_FALSE(call("write_file_atomic",{Value(dir.path().string()),Value("bad")}).as_bool());
    SandboxConfig sandbox;sandbox.enabled=true;sandbox.allow_fs_write=false;interp.set_sandbox(sandbox);
    EXPECT_THROW(call("write_file_atomic",{Value(path.string()),Value("bad")}),RuntimeError);
    sandbox.enabled=false;interp.set_sandbox(sandbox);
    EXPECT_EQ(call("read_file",{Value(path.string())}).as_string(),data);
    EXPECT_TRUE(call("write_file_atomic",{Value(path.string()),Value("")}).as_bool());
    EXPECT_EQ(call("read_file",{Value(path.string())}).as_string(),"");
}

TEST(InterpreterTest, BoundedReadPreservesBytesAndReportsOversizeOrMissing){
    platform::TemporaryDirectory dir;ASSERT_FALSE(dir.path().empty());const auto path=dir.path()/"bounded data";
    std::ostringstream out;Interpreter interp(out);
    const auto call=[&](const char* name,std::vector<Value> args){
        return interp.globals()->get(Token{TokenType::Identifier,name,1,1}).as_callable()->call(interp,args);
    };
    const std::string raw{"a\0\xff",3};
    ASSERT_TRUE(call("write_file",{Value(path.string()),Value(raw)}).as_bool());
    EXPECT_EQ(call("read_file_bounded",{Value(path.string()),Value(3.0)}).as_string(),raw);
    EXPECT_TRUE(call("read_file_bounded",{Value(path.string()),Value(2.0)}).is_nil());
    EXPECT_TRUE(call("read_file_bounded",{Value(dir.path().string()),Value(10.0)}).is_nil());
    EXPECT_THROW(call("read_file_bounded",{Value(path.string()),Value(2.5)}),RuntimeError);
    ASSERT_TRUE(call("write_file",{Value(path.string()),Value("")}).as_bool());
    EXPECT_EQ(call("read_file_bounded",{Value(path.string()),Value(0.0)}).as_string(),"");
}

TEST(InterpreterTest, StableSortedByCallsOnceAndSnapshotsSource){
    EXPECT_EQ(run_code(R"RVN(
        let records=[{id:"a",k:2},{id:"b",k:1},{id:"c",k:2},{id:"d",k:1}];let calls=0;
        let ordered=arr_sorted_by(records,fn(x){calls+=1;return x.k;},false);
        println(map(ordered,fn(x){return x.id;}),calls,records[0].id);
        println(map(arr_sorted_by(records,fn(x){return x.k;},true),fn(x){return x.id;}));
        let a=[3,1,2];let n=0;
        let b=arr_sorted_by(a,fn(x){n+=1;if n==1{push(a,9);gc_collect();}return x;},false);
        println(a,b,n);
        let errors=0;try{arr_sorted_by([1],fn(x){return nil;},false);}catch(e){errors+=1;}
        try{arr_sorted_by([1],fn(x){throw "callback";},false);}catch(e){errors+=1;}
        println(errors,arr_sorted_by(["z",2,"a",1],fn(x){return x;},false));
    )RVN"),R"OUT(["b", "d", "a", "c"] 4 a
["a", "c", "b", "d"]
[3, 1, 2, 9] [1, 2, 3] 3
2 [1, 2, "a", "z"]
)OUT");
}

TEST(InterpreterTest, ModularSliceBinaryBoundsFindFirstDuplicateAndInsertionPoint){
    EXPECT_EQ(run_code(R"RVN(
        import "stdlib/slices";let a=[1,2,2,2,4];
        println(slices_equal_range(a,2),slices_binary_search(a,2),slices_equal_range(a,3),slices_binary_search(a,3));
        println(slices_equal_range(a,0),slices_equal_range(a,5),slices_binary_search([],1));
        println(slices_equal_range(["a","b","b","c"],"b"));
        let errors=0;try{slices_lower_bound([1,"x"],2);}catch(e){errors+=1;}println(errors);
    )RVN"),"[1, 4] 1 [4, 4] -1\n[0, 0] [5, 5] -1\n[1, 3]\n1\n");
}

TEST(InterpreterTest, NativeWordAndUniversalLineScannersPreserveBytes){
    EXPECT_EQ(run_code(R"RVN(
        import "stdlib/strings";import "stdlib/string";
        println(str_words(" a\tb\r\nc  "+char(11)+"d"+char(12)+"e "));
        println(str_lines_universal("a\r\nb\rc\n"),str_lines_universal(""),str_lines("x\ny"));
        let raw="A"+char(0)+char(255);println(str_words(raw)[0]==raw,str_lines_universal(raw)[0]==raw,len(repeat(raw,1000)));
    )RVN"),R"OUT(["a", "b", "c", "d", "e"]
["a", "b", "c", ""] [""] ["x", "y"]
true true 3000
)OUT");
}

TEST(InterpreterTest, LegacySetRemovalAndMapShallowSnapshot){
    EXPECT_EQ(run_code(R"RVN(
      import "stdlib/collections";import "stdlib/maps";
      let s=create_set();s.add(1);s.add("1");s.add("x");s.remove(1);
      assert(!s.has("1") && s.size()==1 && s.to_array()==["x"],"remove");
      s.remove("missing");s.add(1);assert(s.size()==2 && s.has("1"),"re-add");
      s.clear();assert(s.size()==0 && !s.has("x"),"clear");
      let nested=[1];let src={"nested":nested,"nil":nil,"keep":44};
      let cp=map_copy(src);assert(map_has_key(cp,"nil") && cp["nil"]==nil,"nil retained");
      map_delete(src,"keep");cp["new"]=1;push(nested,2);
      assert(cp["keep"]==44 && !map_has_key(src,"new") && cp["nested"]==[1,2],"shallow snapshot");
      let errors=0;try{map_copy([]);}catch(e){errors+=1;}
      let large={};let i=0;while i<4000 {large[str(i)]=i;i+=1;}
      let copy=map_copy(large);assert(len(copy)==4000 && copy["3999"]==3999,"large copy");
      println(errors,s.size(),len(copy));
    )RVN"),"1 0 4000\n");
}

TEST(InterpreterTest, NativeZipAndModularSequenceFastPaths){
    EXPECT_EQ(run_code(R"RVN(
      import "stdlib/slices";import "stdlib/iter";
      let nested=[2];let a=[1,nested,3];let b=["x","y"];let pairs=arr_zip(a,b);
      assert(pairs==[[1,"x"],[[2],"y"]],"zip");
      pairs[0][0]=99;push(nested,4);gc_collect();assert(a[0]==1 && pairs[1][0]==[2,4],"shallow");
      assert(arr_zip(a,a)==[[1,1],[[2,4],[2,4]],[3,3]],"alias");
      assert(zip(a,[])==[] && slices_zip([1,2],[3])==[[1,3]],"module");
      assert(slices_index([1,"1",[2]],"1")==1 && slices_contains([[2]],[2]),"typed");
      assert(slices_reverse(a)==[3,[2,4],1] && reversed([1,2])==[2,1],"reverse");
      assert(flatten([1,[2,[3]]])==[1,2,[3]] && slices_flatten([[1],2])==[1,2],"flatten");
      assert(zip("ab",[3,4,5])==[["a",3],["b",4]],"legacy fallback");
      let errors=0;try{arr_zip(1,[]);}catch(e){errors+=1;}try{arr_flatten_one(1);}catch(e){errors+=1;}
      println(errors,len(pairs));
    )RVN"),"2 2\n");
}

TEST(InterpreterTest, NativeChunkShallowSnapshotBoundsAndGC){
    EXPECT_EQ(run_code(R"RVN(
      import "stdlib/slices";import "stdlib/iter";
      let n=[1];let a=[n,nil,3,4,5];let c=arr_chunk(a,2);
      assert(c==[[[1],nil],[3,4],[5]],"chunks");
      c[1][0]=9;push(n,2);gc_collect();
      assert(a[2]==3 && c[0][0]==[1,2],"shallow");
      assert(chunk([],1)==[] && slices_chunk(a,9007199254740991)==[a],"clamp");
      let errors=0;for let v in [0,-1,1.5,"bad",9007199254740992] {try{arr_chunk(a,v);}catch(e){errors+=1;}}
      try{arr_chunk("not array",1);}catch(e){errors+=1;}
      let small=chunk(range(0,10000),1);assert(len(small)==10000 && small[9999]==[9999],"many chunks");
      println(errors,len(c),len(small));
    )RVN"),"6 3 10000\n");
}

TEST(InterpreterTest, NativePowerHypotAndBoundedFactorial){
    EXPECT_EQ(run_code(R"RVN(
      assert(pow(2,-3)==0.125 && pow(9,0.5)==3 && pow(1,1000000000000000)==1,"native power");
      import "stdlib/math";
      assert(pow(2,-3)==0.125 && pow(9,0.5)==3 && pow(-2,3)==-8 && pow(0,0)==1,"module power");
      let large=hypot(1e300,1e300)/1e300;let small=hypot(1e-300,1e-300)/1e-300;
      assert(large>1.414 && large<1.415 && small>1.414 && small<1.415,"scaled hypot");
      assert(factorial(0)==1 && factorial(6)==720 && factorial(170)>1e306,"factorial");
      let errors=0;for let n in [-1,1.5,171,"bad"] {try{factorial(n);}catch(e){errors+=1;}}
      try{math_pow("x",2);}catch(e){errors+=1;}try{math_hypot(1,nil);}catch(e){errors+=1;}
      println(errors,pow(4,0.5),hypot(3,4),factorial(5));
    )RVN"),"6 2 5 120\n");
}

TEST(InterpreterTest, NativeStatisticsScaledExtremeAndCancellation){
    EXPECT_EQ(run_code(R"RVN(
      import "stdlib/math";
      let s=statistics([2,4,4,4,5,5,7,9]);
      assert(abs(s[0]-5)<1e-12 && abs(s[1]-4)<1e-12 && abs(s[2]-2)<1e-12,"ordinary");
      assert(mean([1e308,1e308])==1e308 && variance([1e308,1e308])==0,"large identical");
      assert(mean([1e308,-1e308])==0 && std_dev([1e308,-1e308])==1e308,"large opposite");
      assert(std_dev([1e-300,-1e-300])==1e-300 && variance([1e-300,-1e-300])==0,"small");
      assert(abs(std_dev([10000000000000000,10000000000000002])-1)<1e-12,"nearby large");
      assert(statistics([])==[0,0,0] && statistics([4])==[4,0,0],"empty/single");
      let e=0;try{mean([1,"x"]);}catch(err){e+=1;}try{statistics([sqrt(-1)]);}catch(err){e+=1;}
      println(e,mean([2,4]),std_dev([1,3]));
    )RVN"),"2 3 1\n");
}

TEST(InterpreterTest, NativeInterpolationFiniteExtremeAndReverse){
    EXPECT_EQ(run_code(R"RVN(
      import "stdlib/math";
      assert(lerp(-1e308,1e308,0.5)==0 && lerp(4,8,2)==12,"lerp");
      assert(inverse_lerp(-1e308,1e308,0)==0.5 && inverse_lerp(10,0,2)==0.8,"inverse");
      assert(inverse_lerp(-1e308,0,1e308)==2,"overflowing numerator");
      assert(smoothstep(0,10,-1)==0 && smoothstep(10,0,-1)==1 && smoothstep(0,10,5)==0.5,"ease");
      let errors=0;try{inverse_lerp(1,1,1);}catch(e){errors+=1;}try{lerp(0,1,sqrt(-1));}catch(e){errors+=1;}
      try{smoothstep(1,1,2);}catch(e){errors+=1;}
      println(errors,lerp(10,20,0.25),smoothstep(0,4,2));
    )RVN"),"3 12.5 0.5\n");
}

TEST(InterpreterTest, NativeQuantilesStableRequestOrderAndBounds){
    EXPECT_EQ(run_code(R"RVN(
      import "stdlib/math";
      let a=[40,0,20,10,30];let q=quantiles(a,[1,0.25,0,0.5,0.75,0.5]);
      assert(q==[40,10,0,20,30,20] && a==[40,0,20,10,30],"order");
      assert(median([1,2,3,4])==2.5 && quantile([-1e308,1e308],0.5)==0,"interpolation");
      assert(quantiles([], [0,1])==[nil,nil] && median([])==nil && quantiles([1],[])==[],"empty");
      assert(quantiles([0,1],[0,1])==[0,1],"endpoints");
      let same=[0,0.5,1];assert(quantiles(same,same)==same,"aliased snapshots");
      let errors=0;try{quantile([1],-0.1);}catch(e){errors+=1;}try{quantile([1],1.1);}catch(e){errors+=1;}
      try{median([1,"x"]);}catch(e){errors+=1;}try{median([sqrt(-1)]);}catch(e){errors+=1;}
      try{math_quantiles([1],range(0,4097));}catch(e){errors+=1;}
      println(errors,median(a),quantile([0,10],0.25));
    )RVN"),"5 20 2.5\n");
}

TEST(InterpreterTest, UnicodeScalarRoundtripStrictAndByteCompatibility){
    EXPECT_EQ(run_code(R"RVN(
      import "stdlib/unicode";
      let s="שלום😀"+char(0);let values=unicode_code_points(s);
      assert(values==[1513,1500,1493,1501,128512,0] && unicode_length(s)==6,"scalar values");
      assert(unicode_from_code_points(values)==s && unicode_code_point("😀")==128512,"roundtrip");
      assert(unicode_from_code(255)=="ÿ" && char_code(char(255))==255,"byte distinction");
      assert(unicode_reverse(s)==char(0)+"😀םולש" && unicode_is_valid(s),"reverse");
      assert(!unicode_is_valid(char(192)+char(128)) && !unicode_is_valid(char(237)+char(160)+char(128)),"invalid");
      let e=0;try{unicode_code_point("ab");}catch(err){e+=1;}try{unicode_from_code(55296);}catch(err){e+=1;}
      try{unicode_from_code(1.5);}catch(err){e+=1;}try{unicode_length(char(255));}catch(err){e+=1;}
      try{unicode_reverse(char(128));}catch(err){e+=1;}println(e,len(s),unicode_length(s));
    )RVN"),"5 13 6\n");
}

TEST(InterpreterTest, UnicodeCategoryPredicatesHebrewArabicAndInvalid){
    EXPECT_EQ(run_code(R"RVN(
      import "stdlib/unicode";
      assert(unicode_is_alpha("ש") && unicode_is_alpha("א") && unicode_is_alpha("字"),"letters");
      assert(unicode_is_digit("٣") && unicode_is_digit("９") && !unicode_is_digit("²"),"decimal");
      assert(unicode_is_space(unicode_from_code(160)) && unicode_is_space(unicode_from_code(8232)) && !unicode_is_space(unicode_from_code(28)),"whitespace");
      assert(unicode_is_upper("Ω") && unicode_is_lower("ω") && !unicode_is_upper("ש"),"case category");
      assert(!unicode_is_alpha("😀") && !unicode_is_alpha("ab") && !unicode_is_alpha(char(255)) && !unicode_is_alpha(5),"invalid");
      println(unicode_is_alpha("ש"),unicode_is_digit("٣"),unicode_is_space(unicode_from_code(160)));
    )RVN"),"true true true\n");
}

TEST(InterpreterTest, UnicodeFullDefaultCasingAndFinalSigma){
    EXPECT_EQ(run_code(R"RVN(
      import "stdlib/unicode";
      assert(unicode_to_upper("straße")=="STRASSE" && unicode_to_upper("éω")=="ÉΩ","upper");
      assert(unicode_to_lower("ΟΣ")=="ος" && unicode_to_lower("ΟΣΑ")=="οσα" && unicode_to_lower("Σ")=="σ","sigma");
      assert(unicode_to_lower("İ")=="i"+unicode_from_code(775),"expansion");
      assert(unicode_to_upper("שלום😀"+char(0))=="שלום😀"+char(0),"uncased");
      let errors=0;try{unicode_to_lower(char(255));}catch(e){errors+=1;}
      println(errors,unicode_to_upper("straße"),unicode_to_lower("ΟΣ"));
    )RVN"),"1 STRASSE ος\n");
}

TEST(InterpreterTest, UnicodeCanonicalNormalizationAndHangul){
    EXPECT_EQ(run_code(R"RVN(
      import "stdlib/unicode";
      let acute=unicode_from_code(769);let below=unicode_from_code(803);
      assert(unicode_nfc("e"+acute)=="é" && unicode_nfd("é")=="e"+acute,"accent");
      assert(unicode_nfd("a"+acute+below)=="a"+below+acute,"reorder");
      assert(unicode_nfd("각")==unicode_from_code(4352)+unicode_from_code(4449)+unicode_from_code(4520),"Hangul");
      assert(unicode_nfc(unicode_nfd("각"))=="각","compose");
      assert(unicode_nfc("ﬁ")=="ﬁ" && unicode_nfc("שלום😀"+char(0))=="שלום😀"+char(0),"canonical only");
      let errors=0;try{unicode_nfc(char(255));}catch(e){errors+=1;}
      println(errors,unicode_nfc("e"+acute),unicode_length(unicode_nfd("각")));
    )RVN"),"1 é 3\n");
}

TEST(InterpreterTest, UnicodeCompatibilityNormalizationAndCasefold){
    EXPECT_EQ(run_code(R"RVN(
      import "stdlib/unicode";
      assert(unicode_nfkc("ＡＢ①ﬁ")=="AB1fi" && unicode_nfc("ﬁ")=="ﬁ","compatibility");
      assert(unicode_nfkd("é①")=="e"+unicode_from_code(769)+"1","decomposition");
      assert(unicode_casefold("Straße")=="strasse" && unicode_casefold("ΟΣ")=="οσ","casefold");
      assert(unicode_nfkc("각")=="각" && unicode_casefold("שלום😀"+char(0))=="שלום😀"+char(0),"preservation");
      let errors=0;try{unicode_nfkc(char(255));}catch(e){errors+=1;}try{unicode_casefold(char(255));}catch(e){errors+=1;}
      println(errors,unicode_nfkc("Ａ①"),unicode_casefold("Straße"));
    )RVN"),"2 A1 strasse\n");
}

TEST(InterpreterTest, UnicodeGraphemeOperationsPreserveCombiningAndEmoji){
    EXPECT_EQ(run_code(R"RVN(
      import "stdlib/unicode";let a="שָ";let b="👩‍👩‍👧‍👦";let c="🇮🇱";let d=char(13)+char(10);let e="e"+unicode_from_code(769);
      let s=a+b+c+d+e;assert(unicode_grapheme_count(s)==5 && unicode_graphemes(s)==[a,b,c,d,e],"clusters");
      assert(unicode_grapheme_reverse(s)==e+d+c+b+a,"reverse");
      assert(unicode_grapheme_count("")==0 && unicode_graphemes("")==[] && unicode_grapheme_reverse("")=="","empty");
      let errors=0;try{unicode_graphemes(char(255));}catch(err){errors+=1;}try{unicode_grapheme_count(char(128));}catch(err){errors+=1;}
      println(errors,unicode_grapheme_count(s),unicode_length(a));
    )RVN"),"2 5 2\n");
}

TEST(InterpreterTest, UnicodeGraphemeSliceClampsAndValidatesSuffix){
    EXPECT_EQ(run_code(R"RVN(
      import "stdlib/unicode";let a="שָ";let b="👩‍👩‍👧‍👦";let c="🇮🇱";let s=a+b+c;
      assert(unicode_grapheme_slice(s,1,2)==b,"middle");assert(unicode_grapheme_slice(s,2,9007199254740991)==c,"clamp");
      assert(unicode_grapheme_slice(s,2,1)=="" && unicode_grapheme_slice(s,99,100)=="" && unicode_grapheme_slice("",0,3)=="","empty");
      let errors=0;try{unicode_grapheme_slice(s,-1,2);}catch(e){errors+=1;}try{unicode_grapheme_slice(s,0,0.5);}catch(e){errors+=1;}
      try{unicode_grapheme_slice(s+char(255),0,1);}catch(e){errors+=1;}
      println(errors,unicode_grapheme_slice(s,0,2)==a+b);
    )RVN"),"3 true\n");
}

TEST(InterpreterTest, NativeDenseMatrixMultiplyShapesAndBounds){
    EXPECT_EQ(run_code(R"RVN(
      import "stdlib/math";let a=[1,2,3,4,5,6];let b=[7,8,9,10,11,12];
      assert(matrix_multiply(a,2,3,b,2)==[58,64,139,154],"rectangular");
      let m=[1,2,3,4];let square=matrix_multiply(m,2,2,m,2);
      assert(square==[7,10,15,22] && m==[1,2,3,4],"same snapshot");
      let errors=0;try{matrix_multiply(a,1,3,b,2);}catch(e){errors+=1;}
      try{matrix_multiply(a,0,3,b,2);}catch(e){errors+=1;}
      try{matrix_multiply([1e308],1,1,[2],1);}catch(e){errors+=1;}
      try{matrix_multiply([nil],1,1,[2],1);}catch(e){errors+=1;}
      try{matrix_multiply([],512,512,[],512);}catch(e){errors+=1;}
      println(errors,square[3]);
    )RVN"),"5 22\n");
}

TEST(InterpreterTest, NativeMatrixTransposeIdentityAndVector){
    EXPECT_EQ(run_code(R"RVN(
      import "stdlib/math";let a=[1,2,3,4,5,6];let t=matrix_transpose(a,2,3);
      assert(t==[1,4,2,5,3,6] && matrix_transpose(t,3,2)==a,"transpose");
      let id=matrix_identity(3);
      assert(id==[1,0,0,0,1,0,0,0,1] && matrix_multiply(a,2,3,id,3)==a,"identity");
      assert(matrix_vector_multiply(a,2,3,[1,2,3])==[14,32],"vector");
      let errors=0;try{matrix_transpose(a,3,3);}catch(e){errors+=1;}
      try{matrix_identity(513);}catch(e){errors+=1;}
      try{matrix_transpose([nil],1,1);}catch(e){errors+=1;}
      println(errors,t[5]);
    )RVN"),"3 6\n");
}

TEST(InterpreterTest, NativeVectorNormAndNormalizeExtremeScales){
    EXPECT_EQ(run_code(R"RVN(
      import "stdlib/math";let a=[3,4];let n=vector_normalize(a);
      assert(vector_norm(a)==5 && n==[0.6,0.8] && a==[3,4],"simple");
      let huge=vector_normalize([1.7e308,1.7e308]);assert(abs(vector_norm(huge)-1)<1e-12,"huge");
      let tiny=vector_normalize([1e-300,-1e-300]);assert(abs(vector_norm(tiny)-1)<1e-12,"tiny");
      assert(vector_norm([])==0 && vector_norm([0,0])==0,"zero");
      let errors=0;try{vector_normalize([0,0]);}catch(e){errors+=1;}
      try{vector_norm([1.7e308,1.7e308]);}catch(e){errors+=1;}
      try{vector_norm([nil]);}catch(e){errors+=1;}
      println(errors,vector_norm(a));
    )RVN"),"3 5\n");
}

TEST(InterpreterTest, NativeBuiltinDomainErrorsAreCatchableAndKeepUserPayload){
    EXPECT_EQ(run_code(R"RVN(
let t=gfx_ui_create(["column",0,0,0,0,0]);
gfx_ui_scrollable(t,0,true);gfx_ui_virtual_rows(t,0,500,20);
let a=gfx_ui_add(t,0,["leaf",0,20,0,0,0]);let b=gfx_ui_add(t,0,["leaf",0,20,0,0,0]);
try{gfx_ui_reorder(t,b,a);}catch(e){println(type(e),e);}
let c=gfx_canvas(2,2);
try{gfx_get_pixel(c,200,200);}catch(e){println(type(e),e);}
try{map([1],fn(x){throw {"item":x};});}catch(e){println(type(e),e.item);}
println("still alive");gfx_close(c);gfx_ui_close(t);

    )RVN"),"string Cannot reorder direct virtual row slots.\nstring Pixel is outside canvas.\nmap 1\nstill alive\n");
}

TEST(InterpreterTest, ExactVectorDotRoundsOnceAndPreservesAliasedInput){
    EXPECT_EQ(run_code(R"RVN(
let a=[3,4];println(math_vector_dot(a,a),math_vector_dot([1,2,3],[4,5,6]),math_vector_dot([],[]));
println(math_vector_dot([1e308,1e308,1],[1e308,-1e308,1]));
let errors=0;try{math_vector_dot([1],[1,2]);}catch(e){errors+=1;}
try{math_vector_dot([1.7e308],[2]);}catch(e){errors+=1;}
try{math_vector_dot([nil],[1]);}catch(e){errors+=1;}
println(errors,a);

    )RVN"),"25 32 0\n1\n3 [3, 4]\n");
}

TEST(InterpreterTest, VectorDistanceAndCrossProductHandleExtremeInputs){
    EXPECT_EQ(run_code(R"RVN(
let a=[3,4];let b=[0,0];println(math_vector_distance(a,b),math_vector_distance(a,a));
println(math_vector_cross3([1,0,0],[0,1,0]),math_vector_cross3([0,1e308,1e308],[0,1e308,1e308]));
let errors=0;try{math_vector_distance([1],[1,2]);}catch(e){errors+=1;}
try{math_vector_distance([1e308],[-1e308]);}catch(e){errors+=1;}
try{math_vector_cross3([1,2],[3,4]);}catch(e){errors+=1;}
println(errors,a,b);

    )RVN"),"5 0\n[0, 0, 1] [0, 0, 0]\n3 [3, 4] [0, 0]\n");
}

TEST(InterpreterTest, ExactMatrixProductPreservesCancellationAndAlias){
    EXPECT_EQ(run_code(R"RVN(
let a=[1,2,3,4,5,6];let b=[7,8,9,10,11,12];
println(math_matmul_exact(a,2,3,b,2),math_matmul(a,2,3,b,2));
println(math_matmul_exact([1e308,1e308,1],1,3,[1e308,-1e308,1],1));
println(math_matmul_exact([1e16,1,-1e16],1,3,[1,1,1],1));
let q=[1,2,3,4];println(math_matmul_exact(q,2,2,q,2),q);
let errors=0;try{math_matmul_exact([1],2,1,[1],1);}catch(e){errors+=1;}
try{math_matmul_exact([1e308],1,1,[2],1);}catch(e){errors+=1;}
println(errors);

    )RVN"),"[58, 64, 139, 154] [58, 64, 139, 154]\n[1]\n[1]\n[7, 10, 15, 22] [1, 2, 3, 4]\n2\n");
}

TEST(InterpreterTest, ExactSumHandlesCancellationAndInvalidInput){
    EXPECT_EQ(run_code(R"RVN(
println(math_sum_exact([1e308,1e308,-1e308,-1e308,1]),math_sum_exact([1e16,1,-1e16]),math_sum_exact([]));
let a=[1,2,3,4];println(math_sum_exact(a),a);
let errors=0;try{math_sum_exact([1e308,1e308]);}catch(e){errors+=1;}
try{math_sum_exact([1,"x"]);}catch(e){errors+=1;}println(errors);

    )RVN"),"1 1 0\n10 [1, 2, 3, 4]\n2\n");
}

TEST(InterpreterTest, BulkArrayFilledResizeIdentityAndCycles){
    EXPECT_EQ(run_code(R"RVN(
let a=arr_filled(4,0);let alias=a;
println(a,arr_resize(a,6,7),alias);
println(arr_resize(alias,2,nil),a,arr_resize(a,2,99));
let v=[1];let b=arr_filled(3,v);v[0]=9;println(b);
let c=[];arr_resize(c,3,c);gc_collect();println(len(c),len(c[0]),len(c[2]));arr_resize(c,0,nil);println(len(c));
let errors=0;try{arr_filled(-1,0);}catch(e){errors+=1;}
try{arr_resize(a,1000001,2);}catch(e){errors+=1;}
try{arr_resize(a,1.2,0);}catch(e){errors+=1;}println(errors,a);

    )RVN"),"[0, 0, 0, 0] 6 [0, 0, 0, 0, 7, 7]\n2 [0, 0] 2\n[[9], [9], [9]]\n3 3 3\n0\n3 [0, 0]\n");
}

TEST(InterpreterTest, BulkArrayFilledResizeBoundedStringAndCapacity){
    using namespace raven::builtin;
    auto a=array_filled(Value(1000000),Value(7));auto alias=a;
    EXPECT_EQ(length(a).as_number(),1000000);
    const auto cap=array_capacity(a).as_number();
    EXPECT_EQ(array_resize(a,Value(0),Value()).as_number(),0);
    EXPECT_EQ(array_capacity(a).as_number(),cap);
    EXPECT_EQ(array_resize(alias,Value(3),Value(4)).as_number(),3);
    EXPECT_EQ(a.as_array(),alias.as_array());EXPECT_EQ((*a.as_array())[2].as_number(),4);
    EXPECT_THROW(array_resize(a,Value(1000000),Value(std::string(128,'x'))),RuntimeError);
    EXPECT_THROW(array_filled(Value(1000000),Value(std::string(128,'x'))),RuntimeError);
    EXPECT_EQ(length(a).as_number(),3);EXPECT_EQ((*a.as_array())[2].as_number(),4);
    for(const auto& invalid:{Value(-1),Value(1.5),Value(1000001),Value("1"),Value(std::numeric_limits<double>::infinity())}){
        EXPECT_THROW(array_resize(a,invalid,Value()),RuntimeError);
        EXPECT_THROW(array_filled(invalid,Value()),RuntimeError);
        EXPECT_EQ(length(a).as_number(),3);
    }
}

TEST(InterpreterTest, BulkArrayCopyIntoSupportsOverlapAndAliasedValues){
    EXPECT_EQ(run_code(R"RVN(
let a=[1,2,3,4,5];println(arr_copy_into(a,1,a,0,4),a);println(arr_copy_into(a,0,a,1,4),a);
let b=[["raven"],"text",true,nil];let d=arr_filled(4,0);println(arr_copy_into(d,0,b,0,4),d);
b[0][0]="shared";println(d);
let c=[];arr_resize(c,2,c);let e=arr_filled(2,nil);arr_copy_into(e,0,c,0,2);gc_collect();println(len(e[0]),len(e[1]));arr_resize(c,0,nil);println(len(e[0]));
let errors=0;try{arr_copy_into(a,4,b,0,2);}catch(e){errors+=1;}
try{arr_copy_into(a,0,b,0,-1);}catch(e){errors+=1;}println(errors,a);

    )RVN"),"4 [1, 1, 2, 3, 4]\n4 [1, 2, 3, 4, 4]\n4 [[\"raven\"], \"text\", true, nil]\n[[\"shared\"], \"text\", true, nil]\n2 2\n0\n2 [1, 2, 3, 4, 4]\n");
}

TEST(InterpreterTest, BulkArrayFillRangePreservesCapacityAndSharedValues){
    EXPECT_EQ(run_code(R"RVN(
let a=arr_filled(8,0);println(arr_fill_range(a,2,4,7),a);println(arr_fill_range(a,4,0,99),a);
let b=[1];println(arr_fill_range(a,1,3,b));b[0]=9;println(a);
let c=arr_filled(2,nil);arr_fill_range(c,0,2,c);gc_collect();println(len(c[0]),len(c[1]));arr_fill_range(c,0,2,nil);println(c);
let errors=0;try{arr_fill_range(a,7,2,0);}catch(e){errors+=1;}
try{arr_fill_range(a,0,-1,0);}catch(e){errors+=1;}println(errors,len(a));

    )RVN"),"4 [0, 0, 7, 7, 7, 7, 0, 0]\n0 [0, 0, 7, 7, 7, 7, 0, 0]\n3\n[0, [9], [9], [9], 7, 7, 0, 0]\n2 2\n[nil, nil]\n2 8\n");
}

TEST(InterpreterTest, BulkArraySplicePreservesIdentityAndRemovedValues){
    EXPECT_EQ(run_code(R"RVN(
let a=[1,2,3,4];let alias=a;println(arr_splice(a,1,2,[7,8,9]),a,alias);
println(arr_splice(a,0,0,[0]),a);println(arr_splice(a,5,1,[]),a);
let b=[1,2,3];println(arr_splice(b,1,1,b),b);
let v=[9];let c=[v,2];let removed=arr_splice(c,0,1,[v]);v[0]=10;println(c,removed);
let empty=arr_splice(c,2,0,[]);println(len(empty),len(c));
let errors=0;try{arr_splice(a,99,0,[]);}catch(e){errors+=1;}
try{arr_splice(a,0,-1,[]);}catch(e){errors+=1;}println(errors,a);

    )RVN"),"[2, 3] [1, 7, 8, 9, 4] [1, 7, 8, 9, 4]\n[] [0, 1, 7, 8, 9, 4]\n[4] [0, 1, 7, 8, 9]\n[2] [1, 1, 2, 3, 3]\n[[10], 2] [[10]]\n0 2\n2 [0, 1, 7, 8, 9]\n");
}

TEST(InterpreterTest, BulkArraySpliceReturnedCyclesSurviveCollection){
    EXPECT_EQ(run_code(R"RVN(
let c=[];arr_resize(c,2,c);let removed=arr_splice(c,0,1,[c]);gc_collect();
println(len(c[0]),len(removed[0]));arr_resize(c,0,nil);gc_collect();println(len(removed[0]));

    )RVN"),"2 2\n0\n");
}

TEST(InterpreterTest, BulkArraySwapRemovePreservesAliasesAndCycles){
    EXPECT_EQ(run_code(R"RVN(
let a=[10,20,30,40];let alias=a;
println(arr_swap(a,0,3),a,arr_swap(a,1,1));println(arr_swap_remove(a,1),a,alias);
println(arr_swap_remove(a,len(a)-1),a);
let v=[1];let b=[v,2];let old=arr_swap_remove(b,0);v[0]=9;println(old,b);
let cyc=[];arr_resize(cyc,2,cyc);let removed=arr_swap_remove(cyc,0);gc_collect();println(len(removed),len(cyc[0]));arr_resize(cyc,0,nil);println(len(removed));
let errors=0;try{arr_swap(a,0,99);}catch(e){errors+=1;}
try{arr_swap_remove([],0);}catch(e){errors+=1;}println(errors,a);

    )RVN"),"true [40, 20, 30, 10] false\n20 [40, 10, 30] [40, 10, 30]\n30 [40, 10]\n[9] [2]\n1 1\n0\n2 [40, 10]\n");
}

TEST(InterpreterTest, NativeSliceSearchBoundsPreserveDuplicateAndUnicodeKeys){
    EXPECT_EQ(run_code(R"RVN(
let a=[1,2,2,2,4];println(arr_search_bounds(a,2,"lower"),arr_search_bounds(a,2,"upper"),arr_search_bounds(a,2,"first"),arr_search_bounds(a,2,"range"));
println(arr_search_bounds(a,3,"range"),arr_search_bounds(a,3,"first"),arr_search_bounds(a,0,"range"),arr_search_bounds(a,9,"range"));
let s=["a","b","b","é","שלום"];println(arr_search_bounds(s,"b","range"),arr_search_bounds(s,"é","first"),arr_search_bounds([],"n","range"));
let errors=0;try{arr_search_bounds([1,"x"],2,"lower");}catch(e){errors+=1;}try{arr_search_bounds(a,2,"wrong");}catch(e){errors+=1;}try{arr_search_bounds(a,nil,"first");}catch(e){errors+=1;}println(errors);

    )RVN"),"1 4 1 [1, 4]\n[4, 4] -1 [0, 0] [5, 5]\n[1, 3] 3 [0, 0]\n3\n");
}

TEST(InterpreterTest, NativeSearchBoundsRejectsInvalidKeysAndModes){
    using namespace raven::builtin;
    auto a=Value(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{Value(1),Value(2),Value(2),Value(3)}));
    for(const auto& bad:{Value(std::numeric_limits<double>::infinity()),Value(std::numeric_limits<double>::quiet_NaN()),Value(),Value(true)})
        EXPECT_THROW(array_search_bounds(a,bad,Value("range")),RuntimeError);
    EXPECT_THROW(array_search_bounds(a,Value(2),Value("invalid")),RuntimeError);
    EXPECT_THROW(array_search_bounds(a,Value(2),Value(1)),RuntimeError);
    EXPECT_EQ(array_search_bounds(a,Value(2),Value("first")).as_number(),1);
    auto r=array_search_bounds(a,Value(2),Value("range"));
    EXPECT_EQ((*r.as_array())[0].as_number(),1);EXPECT_EQ((*r.as_array())[1].as_number(),3);
    EXPECT_EQ(length(a).as_number(),4);
}

TEST(InterpreterTest, BulkArrayRangePermutationPreservesAliases){
    EXPECT_EQ(run_code(R"RVN(
let a=[0,1,2,3,4,5];let alias=a;let cap=arr_capacity(a);
println(arr_reverse_range(a,1,4),alias,arr_capacity(a)==cap);
println(arr_rotate_range(a,1,4,1),a);
println(arr_rotate_range(a,1,4,-2),a);
println(arr_rotate_range(a,1,4,400),arr_reverse_range(a,6,0),a);
let child=[9];let b=[child,2,3];arr_rotate_range(b,0,3,-1);child[0]=8;println(b);
let bad=0;try { arr_reverse_range(a,5,2); } catch(e) { bad+=1; } try { arr_rotate_range(a,0,4,1.5); } catch(e) { bad+=1; } println(bad,a);

    )RVN"),"true [0, 4, 3, 2, 1, 5] true\ntrue [0, 1, 4, 3, 2, 5]\ntrue [0, 3, 2, 1, 4, 5]\nfalse false [0, 3, 2, 1, 4, 5]\n[2, 3, [8]]\n2 [0, 3, 2, 1, 4, 5]\n");
}

TEST(InterpreterTest, SpaceByteTitleAndSliceEqualityPreserveLegacySemantics){
    EXPECT_EQ(run_code(R"RVN(
        import "stdlib/strings";import "stdlib/slices";
        println(str_title("  hello  wORLD "),"|",str_title("a\tb c\nd"),"|",str_title(""));
        let data=char(0)+"a "+char(255)+"z hello";let title=str_title(data);
        println(string_to_bytes(title),len(title)==len(data));
        let a=[1,[2]];let b=[1,[2]];push(a,a);push(b,b);
        println(slices_equal(a,b));b[1][0]=3;println(slices_equal(a,b));a[2]=nil;b[2]=nil;
        println(slices_equal("abc","abc"),slices_equal("abc","abd"),slices_equal(["a","b"],"ab"));
    )RVN"),"Hello WORLD | A\tb C\nd | \n[0, 97, 32, 255, 122, 32, 72, 101, 108, 108, 111] true\ntrue\nfalse\ntrue false true\n");
}

TEST(InterpreterTest, CustomStringHookCanMutateReceiverAndKeepCapturedState){
    EXPECT_EQ(run_code(R"RVN(
        import "stdlib/maps";
        let m={n:1};let cap=[7];m.toString=fn(){map_delete(m,"toString");gc_collect();m.n=2;return "hook"+str(cap[0]);};
        println(str(m),m.n,map_has_key(m,"toString"));
        m.to_string=fn(){return "fallback";};println(to_string(m),to_str(m));
        m.toString=0;println(str(m)=="fallback");map_delete(m,"toString");println(str(m));
        let a={n:1};let b={n:1};a.self=a;b.self=b;println(map_equal(a,b));b.n=2;println(map_equal(a,b));a.self=nil;b.self=nil;
    )RVN"),"hook7 2 false\nfallback fallback\nfalse\nfallback\ntrue\nfalse\n");
}
