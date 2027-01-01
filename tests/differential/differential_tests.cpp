#include "raven/runtime/memory/cycle_collector.hpp"
#ifdef RAVEN_LLVM_JIT
#include "raven/vm/loop_jit.hpp"
#endif
#include <chrono>
#include <bit>
#include <limits>
#include <random>
#include "raven/runtime/collection_access.hpp"
#include <gtest/gtest.h>
#include <sstream>
#include <string>
#include <thread>

#include "raven/compiler.hpp"
#include "raven/bytecode_serializer.hpp"
#include "raven/bytecode_verifier.hpp"
#include "raven/concurrency/spawn_registry.hpp"
#include "raven/interpreter.hpp"
#include "raven/lexer.hpp"
#include "raven/parser.hpp"
#include "raven/vm.hpp"

using namespace raven;

namespace {

std::string run_with_interpreter(const std::string& source) {
    Lexer lexer(source);
    auto tokens = lexer.tokenize();
    Parser parser(tokens);
    auto stmts = parser.parse();
    EXPECT_FALSE(parser.has_error());

    std::ostringstream out;
    Interpreter interp(out);
    interp.interpret(stmts);
    return out.str();
}

std::string run_with_vm(const std::string& source) {
    Lexer lexer(source);
    auto tokens = lexer.tokenize();
    Parser parser(tokens);
    auto stmts = parser.parse();
    if (parser.has_error()) {
        ADD_FAILURE() << "Parser rejected test source: " << source;
        return {};
    }
    Chunk chunk;
    Compiler compiler(chunk);
    if (!compiler.compile(stmts)) {
        ADD_FAILURE() << compiler.error_message() << "\n" << source;
        return {};
    }

    std::ostringstream out;
    VM vm(out);
    vm.run(chunk);
    return out.str();
}

void assert_differential_match(const std::string& source) {
    std::string interp_res = run_with_interpreter(source);
    std::string vm_res = run_with_vm(source);
    EXPECT_EQ(interp_res, vm_res) << "Differential mismatch for source:\n" << source;
}

} // namespace

TEST(DifferentialTest, ArithmeticAndLogicPrecedence) {
    std::string source =
        "let a = 10 + 20 * 3;\n"
        "let b = (a - 5) / 5;\n"
        "let c = a > b && b < 100;\n"
        "print(a);\n"
        "print(b);\n"
        "print(c);\n";
    assert_differential_match(source);
}

TEST(DifferentialTest, VariablesAndBlockScoping) {
    std::string source =
        "let x = \"outer\";\n"
        "{\n"
        "    let x = \"inner\";\n"
        "    let y = 42;\n"
        "    print(x);\n"
        "    print(y);\n"
        "}\n"
        "print(x);\n";
    assert_differential_match(source);
}

TEST(DifferentialTest, IfElseBranches) {
    std::string source =
        "let x = 15;\n"
        "if (x > 10) {\n"
        "    print(\"Greater\");\n"
        "} else {\n"
        "    print(\"Smaller\");\n"
        "}\n"
        "if (x == 20) {\n"
        "    print(\"Twenty\");\n"
        "} else {\n"
        "    print(\"Not Twenty\");\n"
        "}\n";
    assert_differential_match(source);
}

TEST(DifferentialTest, WhileLoopAccumulation) {
    std::string source =
        "let i = 0;\n"
        "let sum = 0;\n"
        "while (i < 5) {\n"
        "    sum = sum + i;\n"
        "    i = i + 1;\n"
        "}\n"
        "print(sum);\n"
        "print(i);\n";
    assert_differential_match(source);
}

TEST(DifferentialTest, UserDefinedFunctionsAndRecursion) {
    std::string source =
        "fn fib(n) {\n"
        "    if (n <= 1) { return n; }\n"
        "    return fib(n - 1) + fib(n - 2);\n"
        "}\n"
        "print(fib(0));\n"
        "print(fib(1));\n"
        "print(fib(5));\n"
        "print(fib(7));\n";
    assert_differential_match(source);
}

TEST(DifferentialTest, ArrayAccessAndMutation) {
    std::string source =
        "let arr = [10, 20, 30];\n"
        "print(arr[0]);\n"
        "print(arr[1]);\n"
        "print(arr[2]);\n"
        "arr[1] = 99;\n"
        "print(arr[1]);\n"
        "print(len(arr));\n";
    assert_differential_match(source);
}

TEST(DifferentialTest, ArrayBuiltinsPushPop) {
    std::string source =
        "let arr = [10, 20, 30];\n"
        "print(len(arr));\n"
        "push(arr, 40);\n"
        "print(len(arr));\n"
        "let last = pop(arr);\n"
        "print(last);\n"
        "print(len(arr));\n";
    assert_differential_match(source);
}

TEST(DifferentialTest, MapBuiltins) {
    std::string source =
        "let m = {\"a\": 1, \"b\": 2};\n"
        "print(len(m));\n"
        "let ks = keys(m);\n"
        "print(len(ks));\n"
        "print(map_has_key(m, \"a\"));\n"
        "print(map_has_key(m, \"z\"));\n";
    assert_differential_match(source);
}

TEST(DifferentialTest, TypeConversions) {
    std::string source =
        "print(type(42));\n"
        "print(type(\"hello\"));\n"
        "print(type(true));\n"
        "print(type([1,2]));\n"
        "print(str(100));\n"
        "print(num(\"3.14\"));\n";
    assert_differential_match(source);
}

TEST(DifferentialTest, ArraySlicing) {
    std::string source =
        "let arr = [10, 20, 30, 40, 50];\n"
        "let s = arr[1:3];\n"
        "print(s[0]);\n"
        "print(s[1]);\n"
        "print(len(s));\n";
    assert_differential_match(source);
}

TEST(DifferentialTest, StringSlicing) {
    std::string source =
        "let s = \"Hello, World!\";\n"
        "let sub = s[0:5];\n"
        "print(sub);\n"
        "print(len(sub));\n";
    assert_differential_match(source);
}

TEST(DifferentialTest, NestedLoops) {
    std::string source =
        "let sum = 0;\n"
        "let i = 0;\n"
        "while (i < 5) {\n"
        "    let j = 0;\n"
        "    while (j < 3) {\n"
        "        sum = sum + 1;\n"
        "        j = j + 1;\n"
        "    }\n"
        "    i = i + 1;\n"
        "}\n"
        "print(sum);\n";
    assert_differential_match(source);
}

TEST(DifferentialTest, LargeConstantPoolBeyond256) {
    // Generates 300 distinct variables, exceeding the old 256 uint8_t limit
    std::string source = "let sum = 0;\n";
    for (int i = 0; i < 300; ++i) {
        source += "let v" + std::to_string(i) + " = " + std::to_string(i) + ";\n";
    }
    source += "print(v0);\n";
    source += "print(v255);\n";
    source += "print(v256);\n";
    source += "print(v299);\n";
    assert_differential_match(source);
}

TEST(DifferentialTest, VMStackUnderflowSafety) {
    // Manually craft a chunk with OpCode::Pop on an empty stack
    raven::Chunk chunk;
    chunk.write_op(raven::OpCode::Pop, 1);
    chunk.write_op(raven::OpCode::Return, 1);

    std::ostringstream out;
    raven::VM vm(out);
    auto res = vm.run(chunk);
    // Must return RuntimeError and NOT crash or segfault
    EXPECT_EQ(res, raven::InterpretResult::RuntimeError);
    EXPECT_NE(out.str().find("underflow"), std::string::npos);
}

TEST(DifferentialTest, SpawnRegistryJoinTimeout) {
    auto& reg = raven::concurrency::SpawnRegistry::instance();
    auto start = std::chrono::steady_clock::now();
    reg.add(std::thread([]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(600));
    }));
    // Join with 50ms timeout - should return in ~50ms, NOT wait 600ms!
    reg.join_all(50);
    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start).count();
    EXPECT_LT(elapsed, 350);
}

TEST(DifferentialTest, SpawnRegistryQuickExitNoTerminateCrash) {
    // Regression test for Critical Bug: thread finishes BEFORE timeout expires.
    // In this case pthread_timedjoin_np succeeds, but std::thread still holds joinable() state
    // unless detached. threads_.clear() must NOT invoke std::terminate().
    auto& reg = raven::concurrency::SpawnRegistry::instance();
    reg.add(std::thread([]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }));
    // Timeout is generous (100ms), thread finishes in 5ms.
    // Must successfully join and clear threads without aborting/terminating.
    EXPECT_NO_THROW({
        reg.join_all(100);
    });
}

TEST(DifferentialTest, HigherOrderBuiltinsFilterMapReduce) {
    std::string source =
        "let nums = [1, 2, 3, 4, 5, 6, 7, 8, 9, 10];\n"
        "let evens = filter(nums, fn(x) { return x % 2 == 0; });\n"
        "let doubled = map(evens, fn(x) { return x * 2; });\n"
        "let total = reduce(doubled, fn(acc, x) { return acc + x; }, 0);\n"
        "print(total);\n";
    assert_differential_match(source);
}

TEST(DifferentialTest, CorvusBinaryOperations) {
    assert_differential_match(R"(
        fn calc(a, b) {
            print(a + b); print(a - b); print(a * b);
            print(a / b); print(a % b);
            print(a == b); print(a != b); print(a < b);
            print(a <= b); print(a > b); print(a >= b);
        }
        calc(17, 4);
        calc(-2, -2);
        print("value=" + 42);
        let items = [1, 2];
        print(items + items);
        print(items);
    )");
}

TEST(DifferentialTest, CorvusBinaryErrors) {
    EXPECT_EQ(run_with_vm("let n = 0; print(3 / n);"), "Runtime error: division by zero.\n");
    EXPECT_EQ(run_with_vm("let n = 0; print(3 % n);"), "Runtime error: modulo by zero.\n");
    EXPECT_EQ(run_with_vm("let b = true; print(b + 1);"),
              "Runtime error: operands must be numbers or strings.\n");

    Chunk chunk;
    chunk.write_op(OpCode::True, 1);
    chunk.write_op(OpCode::Add, 1);
    std::ostringstream out;
    VM vm(out);
    EXPECT_EQ(vm.run(chunk), InterpretResult::RuntimeError);
    EXPECT_EQ(out.str(), "Runtime error: stack underflow\n");
}

TEST(DifferentialTest, NumericLoadWithConstant) {
    assert_differential_match(R"(
        fn check(n) {
            print(n + 2); print(n - 2); print(n * 2); print(n / 2); print(n % 2);
            print(n == 2); print(n != 2); print(n < 2); print(n <= 2);
            print(n > 2); print(n >= 2);
        }
        check(2); check(-3.5);
        let x = 7;
        print(x + 2 * x);
        print(x + "!");
        x = "hello";
        print(x + 2);
    )");
}

TEST(DifferentialTest, NumericLoadZeroDivisor) {
    EXPECT_EQ(run_with_vm("let x = 5; print(x / 0);"), "Runtime error: division by zero.\n");
    EXPECT_EQ(run_with_vm("let x = 5; print(x % 0);"), "Runtime error: modulo by zero.\n");
}

TEST(DifferentialTest, LocalLoadAtEndOfChunk) {
    Chunk chunk;
    chunk.write_op(OpCode::Constant, 1);
    chunk.write(chunk.add_constant(Value(42)), 1);
    chunk.write_op(OpCode::GetLocal, 1);
    chunk.write(0, 1);
    VM vm;
    EXPECT_EQ(vm.run(chunk), InterpretResult::Ok);
    EXPECT_EQ(vm.pop().as_number(), 42);
    EXPECT_EQ(vm.pop().as_number(), 42);
}

TEST(DifferentialTest, AssignmentResultAndDiscard) {
    assert_differential_match(R"(
        let label = "first";
        label = "a string longer than the small string buffer";
        print(label);
        fn update(n) {
            let copy = n;
            copy = copy + 3;
            return copy = copy * 2;
        }
        print(update(5));
    )");
}

TEST(DifferentialTest, GlobalCacheTracksWritesAndCollisions) {
    Chunk chunk;
    chunk.add_constant(Value("first"));
    for (int i = 1; i < 320; ++i) chunk.add_constant(Value(i));
    chunk.add_constant(Value("second"));
    auto short_op = [&](OpCode op, uint8_t index) {
        chunk.write_op(op, 1);
        chunk.write(index, 1);
    };
    auto long_op = [&](OpCode op) {
        chunk.write_op(op, 1);
        chunk.write(0, 1);
        chunk.write(1, 1);
        chunk.write(64, 1); // index 320 shares a cache slot with 0
    };
    short_op(OpCode::Constant, 1);
    short_op(OpCode::DefineGlobal, 0);
    short_op(OpCode::Constant, 2);
    long_op(OpCode::DefineGlobalLong);
    short_op(OpCode::GetGlobal, 0);
    chunk.write_op(OpCode::Print, 1);
    long_op(OpCode::GetGlobalLong);
    chunk.write_op(OpCode::Print, 1);
    short_op(OpCode::Constant, 3);
    long_op(OpCode::SetGlobalLong);
    chunk.write_op(OpCode::Pop, 1);
    long_op(OpCode::GetGlobalLong);
    chunk.write_op(OpCode::Print, 1);
    short_op(OpCode::GetGlobal, 0);
    chunk.write_op(OpCode::Print, 1);
    std::ostringstream out;
    VM vm(out);
    EXPECT_EQ(vm.run(chunk), InterpretResult::Ok);
    EXPECT_EQ(out.str(), "1231");
}

TEST(DifferentialTest, MutableGlobalAccessDuringExecution) {
    struct ErasingBuffer : std::stringbuf {
        VM* vm = nullptr;
        int sync() override {
            vm->globals().erase("x");
            return 0;
        }
    } buffer;
    std::ostream out(&buffer);
    VM vm(out);
    buffer.vm = &vm;
    Chunk chunk;
    chunk.add_constant(Value("x"));
    chunk.write_op(OpCode::True, 1);
    chunk.write_op(OpCode::DefineGlobal, 1);
    chunk.write(0, 1);
    chunk.write_op(OpCode::GetGlobal, 1);
    chunk.write(0, 1);
    chunk.write_op(OpCode::Print, 1); // flush exposes the globals map and erases x
    chunk.write_op(OpCode::GetGlobal, 1);
    chunk.write(0, 1);
    EXPECT_EQ(vm.run(chunk), InterpretResult::RuntimeError);
    EXPECT_NE(buffer.str().find("undefined variable 'x'"), std::string::npos);
}

TEST(DifferentialTest, IndexTemporaryContainers) {
    assert_differential_match(R"(
        print(["a", "longer than the small string buffer"][-1]);
        print("abc"[-2]);
        let table = {"text": "hello", "nested": [3, 4]};
        print(table["text"]);
        print(table["nested"][0]);
    )");
}

TEST(DifferentialTest, NumericConditionAndLocalDestinations) {
    assert_differential_match(R"(
        fn count(n) {
            let result = 0;
            let changed = "text";
            changed = n + 1;
            while (n > 0) {
                if (n > 2 && n < 5) { result = result + 2; }
                n = n - 1;
            }
            print(n > 1 && n < 5);
            print(changed);
            return result;
        }
        print(count(6));
        print(count(0));
    )");
}

TEST(DifferentialTest, ReturnValuesOutliveLocalSlots) {
    assert_differential_match(R"(
        fn make(n) {
            let items = [n, "a longer string retained after the call"];
            return items;
        }
        fn nested(n) {
            let a = make(n);
            let b = make(n + 1);
            return [a, b];
        }
        let result = nested(12);
        print(result[0][1]);
        print(result[1][0]);
        print(make(99)[0]);
    )");
}

TEST(DifferentialTest, HotNumericLoopAndFallback) {
    assert_differential_match(R"(
        fn sum(n) {
            let a = 1;
            let b = 0;
            while (n > 0) {
                b = b + a * 2;
                a = a + 1;
                n = n - 1;
            }
            return b;
        }
        print(sum(5000));
        print(sum(3));
    )");
    assert_differential_match(R"(
        fn other(n) {
            let total = 0;
            while (n > 0) { total = total + n % 3; n = n - 1; }
            return total;
        }
        print(other(5000));
    )");
}

TEST(DifferentialTest, SharedStringAndMoveDiagnostics) {
    Value text("longer than the small string representation");
    Value copy = text;
    text = Value(1);
    EXPECT_EQ(copy.as_string(), "longer than the small string representation");
    Value moved = Value::make_moved("example");
    Value alias = moved;
    moved = Value();
    EXPECT_EQ(alias.as_moved().var_name, "example");
    EXPECT_EQ(alias.to_string(), "<moved:example>");
}

TEST(DifferentialTest, ExpiredTrackingIsPrunedWithoutCollection) {
    auto& registry = gc::GCRegistry::instance();
    const auto before = registry.stats();
    auto live = std::make_shared<std::vector<Value>>();
    live->push_back(Value(42));
    Value retained(live);
    for (int i = 0; i < 10000; ++i) {
        Value a(std::make_shared<std::vector<Value>>());
        Value m(std::make_shared<std::unordered_map<std::string, Value>>());
    }
    const auto after = registry.stats();
    EXPECT_EQ(before.total_collections, after.total_collections);
    EXPECT_LT(after.tracked_arrays, before.tracked_arrays + 2048);
    EXPECT_LT(after.tracked_maps, before.tracked_maps + 2048);
    EXPECT_EQ(retained.as_array()->at(0).as_number(), 42);
}

#ifdef RAVEN_LLVM_JIT
TEST(DifferentialTest, JitCompilesAndGuardsLocalTypes) {
    Chunk chunk;
    chunk.add_constant(Value(0));
    chunk.add_constant(Value(1));
    auto emit = [&](OpCode op) { chunk.write_op(op, 1); };
    auto arg = [&](uint8_t byte) { chunk.write(byte, 1); };
    emit(OpCode::GetLocal); arg(0);
    emit(OpCode::Constant); arg(0);
    emit(OpCode::Greater);
    emit(OpCode::JumpIfFalse); arg(0); arg(12);
    emit(OpCode::Pop);
    emit(OpCode::GetLocal); arg(0);
    emit(OpCode::Constant); arg(1);
    emit(OpCode::Subtract);
    emit(OpCode::SetLocal); arg(0);
    emit(OpCode::Pop);
    auto end = chunk.code.size();
    emit(OpCode::Loop); arg(0); arg(20);
    emit(OpCode::Pop);
    LoopJit jit;
    std::vector<Value> stack{Value(5)};
    for (int i = 0; i < 4096; ++i) jit.backedge(chunk, 0, end, stack, 0);
    EXPECT_EQ(jit.compiled(), true);
    EXPECT_EQ(stack[0].as_number(), 0);
    stack[0] = Value("changed");
    jit.backedge(chunk, 0, end, stack, 0);
    EXPECT_EQ(stack[0].as_string(), "changed");
}
#endif

TEST(DifferentialTest, LocalPairSpecializationKeepsDynamicSemantics) {
    assert_differential_match(R"(
        fn combine(x, y) {
            let saved = x + y;
            print(saved);
            print(x == y);
        }
        combine(2, 4);
        combine("ab", 4);
        combine([1], [2]);
        combine(7, 7);
    )");
    EXPECT_EQ(run_with_vm("fn ratio(x, y) { return x / y; } print(ratio(1, 0));"),
              "Runtime error: division by zero.\n");
}

TEST(DifferentialTest, CountedReductionsAndAliasing) {
    assert_differential_match(R"(
        fn sum(n, step) {
            let x = 0;
            while (n > 0) { x = x + n; n = n - step; }
            print(n);
            return x;
        }
        print(sum(64, 1));
        print(sum(65, 1));
        print(sum(130.25, 0.5));
        let total = 0;
        let i = 0;
        while (i < 201) { total = total + i % 7; i = i + 1; }
        print(total);
        print(i);
        let limit = 200;
        let j = 0;
        while (j < limit) { limit = limit + 0.5; j = j + 1; }
        print(j);
        print(limit);
    )");
}

TEST(DifferentialTest, ArrayReductionCanResumeWithMixedValues) {
    assert_differential_match(R"(
        fn mixed(values, limit) {
            let i = 0;
            let total = 0;
            while (i < limit) { total = total + values[i]; i = i + 1; }
            return total;
        }
        let values = [];
        let k = 0;
        while (k < 80) { push(values, 2); k = k + 1; }
        push(values, " end");
        print(mixed(values, 81));
        print(mixed(values, 80));
    )");
}

TEST(DifferentialTest, StackGrowsWhileFramesAreLive) {
    assert_differential_match(R"(
        fn deep(n) {
            let label = "retained local string";
            if (n <= 0) { return 0; }
            let value = deep(n - 1);
            return value + 1;
        }
        print(deep(100));
    )");
}

TEST(DifferentialTest, ModularReductionsPreserveRoundingAndDirection) {
    assert_differential_match(R"(
        fn down(n, stride, divisor) {
            let sum = 0.25;
            while (n > 0) { sum = sum + n % divisor; n = n - stride; }
            print(n);
            print(sum);
        }
        down(5001, 13, 7);
        down(2001, 10, 5);
        down(500.5, 0.25, 3.5);
        down(500, 1, -3);
        let total = 0;
        let i = 1;
        while (i < 4000) { total = total + i % 7; i = i + 13; }
        print(total);
        print(i);
    )");
}

TEST(DifferentialTest, CaseConversionAndReplacement) {
    assert_differential_match(R"(
        print(replace("aaaaa", "aa", "b"));
        print(replace("aaa", "a", "aa"));
        print(replace("abc", "", "-"));
        print(replace("a,b,c", ",", ""));
        print(to_upper("aBc-123"));
    )");
    const std::string block(4097, 'A');
    EXPECT_EQ(run_with_vm("print(to_lower(\"" + block + "\"));"), std::string(block.size(), 'a'));
}

TEST(DifferentialTest, NestedReturningBranchesAndFallthrough) {
    assert_differential_match(R"(
        fn choose(a, b) {
            if (a) {
                if (b) { return 1; } else { return 2; }
            } else { print(3); }
            return 4;
        }
        print(choose(true, true));
        print(choose(true, false));
        print(choose(false, true));
    )");
}

TEST(DifferentialTest, MatureRootProtectsYoungCycle) {
    auto& gc = raven::gc::GCRegistry::instance();
    Value root(std::make_shared<std::vector<Value>>());
    raven::gc::ScopedRoot guard(root);
    for (int i = 0; i < 2048; ++i) {
        Value tmp(std::make_shared<std::vector<Value>>());
    }
    Value child(std::make_shared<std::unordered_map<std::string, Value>>());
    root.as_array()->push_back(child);
    (*child.as_map())["self"] = child;
    gc.collect();
    EXPECT_EQ(child.as_map()->size(), 1u);
    root.as_array()->clear();
    gc.collect();
    EXPECT_EQ(child.as_map()->size(), 0u);
}

TEST(DifferentialTest, LoopLocalBoundAndMultipleWrites) {
    assert_differential_match(R"(
        fn process(limit) {
            let x = 1;
            let i = 0;
            while (i < limit) {
                x = x + 1;
                x = x * 0.5;
                i = i + 1;
            }
            return x + i;
        }
        print(process(6000));
    )");
}

TEST(DifferentialTest, MatchExpressionsBalanceStackAndRoundTrip) {
    const std::string source = R"(
        fn add(a, b) { return a + b; }
        let x = 1 + match (2) { 1 => 20, 2 => 40, _ => 0 };
        println(x);
        { let y = match (3) { 3 => 7, _ => 0 }; let z = 8; println(y, z); }
        println(add(5, match (1) { 1 => match (2) { 2 => 6 }, _ => 0 }));
        println(match (9) { 1 => 0 });
        let count = 0;
        fn tick() { count = count + 1; return count; }
        println(match (tick()) { 1 => 11, tick() => 22, _ => 0 });
        println(count);
    )";
    const std::string expected = "41\n7 8\n11\nnil\n11\n1\n";
    EXPECT_EQ(run_with_interpreter(source), expected);
    EXPECT_EQ(run_with_vm(source), expected);
    Lexer lexer(source);
    Parser parser(lexer.tokenize());
    auto statements = parser.parse();
    ASSERT_FALSE(parser.has_error());
    Chunk chunk;
    Compiler compiler(chunk);
    ASSERT_TRUE(compiler.compile(statements)) << compiler.error_message();
    ASSERT_TRUE(BytecodeVerifier::verify(chunk).is_valid);
    std::stringstream bytes(std::ios::in | std::ios::out | std::ios::binary);
    ASSERT_TRUE(BytecodeSerializer::serialize(chunk, bytes));
    Chunk loaded;
    ASSERT_TRUE(BytecodeSerializer::deserialize(bytes, loaded));
    std::ostringstream out;
    VM vm(out);
    EXPECT_EQ(vm.run(loaded), InterpretResult::Ok);
    EXPECT_EQ(out.str(), expected);
}

TEST(DifferentialTest, ForContinueBreakAndSnapshot) {
    const std::string source = R"(
        let total = 0;
        let repeated = 0;
        let items = [1, 2, 3];
        for (let item in items) {
            if (item == 2) {
                repeated = repeated + 1;
                if (repeated > 1) { break; }
                continue;
            }
            total = total + item;
            push(items, 9);
        }
        println(total, repeated, len(items));
        let m = {"z": 1, "a": 2};
        for (let key in m) { println(key); m["new"] = 3; }
        let outer = 0;
        for (let x in [1, 2]) {
            for (let y in [3, 4]) { if (y == 3) { continue; } outer = outer + x + y; }
        }
        println(outer);
    )";
    const std::string expected = "4 1 5\na\nz\n11\n";
    EXPECT_EQ(run_with_interpreter(source), expected);
    EXPECT_EQ(run_with_vm(source), expected);
    EXPECT_NE(run_with_vm("for (let x in 123) { println(x); }").find("Can only iterate"), std::string::npos);
}

TEST(DifferentialTest, PipelineAndPrintEvaluateInOrder) {
    const std::string source = R"(
        fn left() { print("L"); return 5; }
        fn twice(x) { return x * 2; }
        fn right() { print("R"); return twice; }
        println(left() |> right());
        println();
        print(1, 2, 3);
        println();
    )";
    const std::string expected = "LR10\n\n1 2 3\n";
    EXPECT_EQ(run_with_interpreter(source), expected);
    EXPECT_EQ(run_with_vm(source), expected);
}

TEST(DifferentialTest, CorvusMoveInvalidatesAndReassignmentRevives) {
    assert_differential_match(R"(
        let x = [1, 2]; let y = move x; println(y); x = 9; println(x);
        fn f() { let a = "ok"; let b = move a; a = "new"; println(b, a); }
        f();
    )");
    EXPECT_NE(run_with_vm("let x = 1; let y = move x; println(x);").find("Use of moved value"), std::string::npos);
    EXPECT_NE(run_with_vm("fn f() { let x = 1; let y = move x; let z = move x; } f();").find("Use of moved value"), std::string::npos);
}

TEST(DifferentialTest, CompilerRejectsUnsupportedSemanticsInsteadOfMiscompiling) {
    for (const std::string source : {
        "using x = nil { println(x); }",
        "fn outer(x) { return fn(y) { return x + y; }; }",
        "fn outer() { fn inner() { return 1; } return inner(); }",
        "let x = 1; let y = await x;"
    }) {
        Lexer lexer(source);
        Parser parser(lexer.tokenize());
        auto statements = parser.parse();
        ASSERT_FALSE(parser.has_error()) << source;
        Chunk chunk;
        Compiler compiler(chunk);
        EXPECT_FALSE(compiler.compile(statements)) << source;
        EXPECT_TRUE(chunk.code.empty());
        EXPECT_NE(compiler.error_message().find("interpreter"), std::string::npos);
    }
}

TEST(DifferentialTest, CorvusDeclaredTypesMatchInterpreter) {
    const std::string source = R"(
        let n: Number = 3;
        let s: String = "x";
        let b: Bool = true;
        let arr: Array = [1, 2];
        let m: Map = {"a": 1};
        let optional: String = nil;
        fn f() { let inner: Number = 2; return inner; }
        let callable: Function = f;
        println(n, s, b, len(arr), len(m), optional, callable());
    )";
    const std::string expected = "3 x true 2 1 nil 2\n";
    EXPECT_EQ(run_with_interpreter(source), expected);
    EXPECT_EQ(run_with_vm(source), expected);
    const std::string bad = "let wrong: Number = \"not a number\";";
    EXPECT_THROW(run_with_interpreter(bad), RuntimeError);
    EXPECT_NE(run_with_vm(bad).find("Type error: variable 'wrong' of declared type Number"), std::string::npos);
}

TEST(DifferentialTest, CorvusCollectionAccessEdges) {
    const std::string source = R"(
        let arr = [10, 20, 30];
        println(arr[-1.9], arr[-3], arr[1.9]);
        println(arr[0:9999999999999999999999]);
        println(arr[-9999999999999999999999:2]);
        println(arr[9999999999999999999999:]);
        println("abc"[-1], "abc"[-9999999999999999999999:2]);
        let n = nil;
        fn side() { print("unexpected"); return 0; }
        println(n?.[side()]);
        println(n?.[side():side()]);
        println(1?.name);
        let m = {"name": "Raven"};
        println(m.name, m.missing);
        m.name = "Corvus"; arr[-1] = 40;
        println(m.name, arr);
    )";
    const std::string expected = "30 10 20\n[10, 20, 30]\n[10, 20]\n[]\nc ab\nnil\nnil\nnil\nRaven nil\nCorvus [10, 20, 40]\n";
    EXPECT_EQ(run_with_interpreter(source), expected);
    EXPECT_EQ(run_with_vm(source), expected);

    for (const std::string source : {
        "println([1,2][999999999999999999999999]);",
        "println([1,2][-999999999999999999999999]);",
        "println([1,2][num(\"nan\")]);",
        "println([1,2][num(\"inf\")]);",
        "let a=[1,2]; a[99]=5; println(a);",
        "println(1[0]);",
        "println([1,2][nil:]);",
        "println([1,2][:nil]);",
        "println([1,2][num(\"inf\"):]);",
        "println(1.name);",
        "let x=1; x.name=2;"
    }) {
        EXPECT_THROW(run_with_interpreter(source), RuntimeError) << source;
        EXPECT_NE(run_with_vm(source).find("Runtime error:"), std::string::npos) << source;
    }
    EXPECT_EQ(Value(9223372036854775808.0).to_string(), "9223372036854775808");
    EXPECT_EQ(Value(-9223372036854775808.0).to_string(), "-9223372036854775808");
}

TEST(DifferentialTest, CheckedSliceOperandsRejectMalformedBytecode) {
    Chunk bad;
    bad.write_op(OpCode::SliceChecked, 1);
    EXPECT_FALSE(BytecodeVerifier::verify(bad).is_valid);
    bad.write(4, 1);
    EXPECT_FALSE(BytecodeVerifier::verify(bad).is_valid);
    Chunk empty;
    empty.write_op(OpCode::SliceChecked, 1);
    empty.write(0, 1);
    empty.write_op(OpCode::Return, 1);
    std::ostringstream out;
    VM vm(out);
    EXPECT_EQ(vm.run(empty), InterpretResult::RuntimeError);
}

TEST(DifferentialTest, NumericIndexConversionsAreBoundedForRandomDoubleBits) {
    std::mt19937_64 random(0x524156454Eull);
    constexpr size_t sizes[] = {0, 1, 3, 4096, std::numeric_limits<size_t>::max()};
    for (int trial = 0; trial < 4096; ++trial) {
        const double number = std::bit_cast<double>(random());
        const Value value(number);
        EXPECT_FALSE(value.to_string().empty());
        for (const size_t size : sizes) {
            try {
                const auto pos = checked_index(value, size, "invalid index");
                EXPECT_TRUE(std::isfinite(number));
                EXPECT_LT(pos, size);
            } catch (const std::runtime_error&) {}
            try {
                const auto pos = slice_bound(value, size, "invalid bound");
                EXPECT_TRUE(std::isfinite(number));
                EXPECT_LE(pos, size);
            } catch (const std::runtime_error&) {
                EXPECT_FALSE(std::isfinite(number));
            }
        }
    }
}

TEST(DifferentialTest, HotDivisionRemainderAndNegation) {
    assert_differential_match(R"(
        fn transform(n) {
            let x = 1;
            while (n != 0) {
                x = -x / 2 + n % 11;
                n = n - 1;
            }
            return x;
        }
        print(transform(6000));
    )");
    EXPECT_EQ(run_with_vm(R"(
        fn divide(n) {
            let total = 0;
            while (n > 0) {
                n = n - 1;
                total = total + 1 / n;
            }
            return total;
        }
        print(divide(5000));
    )"), "Runtime error: division by zero.\n");
}

TEST(DifferentialTest, SplitJoinPreservesEmptyAndMixedFields) {
    const std::string line(1500, ',');
    EXPECT_EQ(run_with_vm("print(join(split(\"" + line + "\", \",\"), \"|\"));"),
              std::string(line.size(), '|'));
    assert_differential_match(R"(
        print(join(split("ab", ""), ":"));
        print(join(["text", 42, true], "-"));
        print(join([], ","));
        print(join(split("::a::::b::", "::"), "/"));
    )");
}

TEST(DifferentialTest, LargeStringsShareBytesAndKeepValueSemantics) {
    for (size_t size : {4095u, 4096u, 4097u}) {
        std::string data(size, 'A');
        data[size / 2] = '\0';
        Value original(data);
        Value copy = original;
        EXPECT_TRUE(copy.is_string());
        EXPECT_EQ(copy, Value(data));
        EXPECT_EQ(copy.as_string(), data);
        if (size >= 4096) EXPECT_EQ(copy.as_string().data(), original.as_string().data());
        original = Value("changed");
        EXPECT_EQ(copy.as_string(), data);
    }
    const std::string large(8192, 'A');
    const auto script = "let x = \"" + large + "\"; let y = x; x = to_lower(x); print(x == y); print(y);";
    EXPECT_EQ(run_with_vm(script), "false" + large);
    assert_differential_match(script);
}

#ifdef RAVEN_LLVM_JIT
TEST(DifferentialTest, JitReplaysEntireIterationForZeroDivisor) {
    // while (n != 0) { n = n - 1; x = -x / n % 3; }
    Chunk chunk;
    for (int n : {0, 1, 3}) chunk.add_constant(Value(n));
    auto emit = [&](OpCode op) { chunk.write_op(op, 1); };
    auto arg = [&](uint8_t byte) { chunk.write(byte, 1); };
    emit(OpCode::GetLocal); arg(0);
    emit(OpCode::Constant); arg(0);
    emit(OpCode::NotEqual);
    emit(OpCode::JumpIfFalse); arg(0); arg(24);
    emit(OpCode::Pop);
    emit(OpCode::GetLocal); arg(0);
    emit(OpCode::Constant); arg(1);
    emit(OpCode::Subtract);
    emit(OpCode::SetLocal); arg(0);
    emit(OpCode::Pop);
    emit(OpCode::GetLocal); arg(1);
    emit(OpCode::Negate);
    emit(OpCode::GetLocal); arg(0);
    emit(OpCode::Divide);
    emit(OpCode::Constant); arg(2);
    emit(OpCode::Modulo);
    emit(OpCode::SetLocal); arg(1);
    emit(OpCode::Pop);
    auto end = chunk.code.size();
    emit(OpCode::Loop); arg(0); arg(32);
    emit(OpCode::Pop);
    LoopJit jit;
    std::vector<Value> stack{Value(3), Value(10)};
    for (int i = 0; i < 4096; ++i) jit.backedge(chunk, 0, end, stack, 0);
    ASSERT_TRUE(jit.compiled());
    EXPECT_EQ(stack[0].as_number(), 1);
    EXPECT_EQ(stack[1].as_number(), 2);
}
#endif

TEST(DifferentialTest, HigherOrderCallbackErrorsStopExecution) {
    for (const std::string& source : {
        std::string("fn bad(x) { return 1 / (x - 1); } println(map([1, 2], bad));"),
        std::string("fn bad(x) { return 1 / (x - 1); } println(filter([1, 2], bad));"),
        std::string("fn bad(a, x) { return 1 / (x - 1); } println(reduce([1, 2], bad, 0));"),
        std::string("fn bad(x) { return 1 / (x - 1); } fn outer(x) { return map([x], bad); } println(map([1, 2], outer));")
    }) {
        const std::string script = source + "\nprintln(\"unreachable\");";
        EXPECT_THROW(run_with_interpreter(script), RuntimeError);
        Lexer lexer(script);
        Parser parser(lexer.tokenize());
        auto stmts = parser.parse();
        ASSERT_FALSE(parser.has_error()) << script;
        Chunk chunk;
        Compiler compiler(chunk);
        ASSERT_TRUE(compiler.compile(stmts)) << compiler.error_message();
        std::ostringstream out;
        VM vm(out);
        EXPECT_EQ(vm.run(chunk), InterpretResult::RuntimeError) << script;
        EXPECT_EQ(out.str(), "Runtime error: division by zero.\n") << script;

        // The same VM can execute a new chunk without stale callback frames.
        Chunk next;
        next.write_op(OpCode::Constant, 1);
        next.write(next.add_constant(Value(42)), 1);
        next.write_op(OpCode::Println, 1);
        next.write_op(OpCode::Return, 1);
        out.str("");
        out.clear();
        EXPECT_EQ(vm.run(next), InterpretResult::Ok);
        EXPECT_EQ(out.str(), "42\n");
    }
}

TEST(DifferentialTest, NestedHigherOrderCallbacksPreserveCallerFrames) {
    assert_differential_match(R"(
        fn double_it(x) { return x * 2; }
        fn outer(x) {
            let result = map([x, x + 1], double_it);
            return result[0] + result[1] + x;
        }
        fn caller(x) {
            let result = map([x, x + 1], outer);
            return result[0] + result[1] + x;
        }
        println(caller(10));
    )");
}

TEST(DifferentialTest, HigherOrderCallbacksValidateArityAndSnapshotArrays) {
    for (const auto* script : {
        "fn f(x, y) { return x; } println(map([1], f));",
        "println(filter([1], push));",
        "fn f(x) { return x; } println(reduce([], f, 0));"
    }) {
        EXPECT_THROW(run_with_interpreter(script), RuntimeError);
        EXPECT_NE(run_with_vm(script).find("callback cannot accept"), std::string::npos);
    }
    const std::string source = R"(
        let items = [1, 2, 3];
        fn grow(x) { push(items, 9); return x * 2; }
        println(map(items, grow));
        println(len(items));
        items = [1, 2, 3];
        fn shrink(x) { pop(items); return x > 1; }
        println(filter(items, shrink));
        println(len(items));
        items = [1, 2, 3];
        fn sum(a, x) { push(items, 9); return a + x; }
        println(reduce(items, sum, 0));
        println(len(items));
    )";
    const std::string expected = run_with_interpreter(source);
    EXPECT_EQ(run_with_vm(source), expected);
    EXPECT_NE(expected.find("[2, 4, 6]"), std::string::npos);
    EXPECT_NE(expected.find("[2, 3]"), std::string::npos);
}
