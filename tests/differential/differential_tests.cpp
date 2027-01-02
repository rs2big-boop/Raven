#include "raven/platform/env.hpp"
#include "raven/runtime/memory/cycle_collector.hpp"
#ifdef RAVEN_LLVM_JIT
#include "raven/vm/loop_jit.hpp"
#endif
#include <algorithm>
#include <atomic>
#include <chrono>
#include <future>
#include <bit>
#include <limits>
#include <random>
#include "raven/runtime/collection_access.hpp"
#include "raven/runtime/collection_builtins.hpp"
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
#include "raven/optimizer.hpp"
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

TEST(DifferentialTest, OrderedComparisonsSupportHomogeneousNumbersAndByteLexicographicStrings) {
    const std::string source=R"(
        let a="a";let ab="ab";let z="z";
        let accent=utf8_from_codepoint(233);
        let hebrew=utf8_from_codepoints([1513,1500,1493,1501]);
        println(a<ab,ab>a,a<=a,ab>=ab);
        println(z<accent,accent>z,accent<hebrew,hebrew>=accent);
        let nul_a="a"+char(0);let nul_b="a"+char(0)+"b";
        println(""<a,a<nul_a,nul_a<nul_b,nul_b>=nul_a);
        println("same"<"same","same">"same","same"<="same","same">="same");
        if a<z {println("ordered");} else {println("wrong");}
        let i=0;while i<5 {i+=1;}
        println(i,1<2,3>=3,1.5>1,2<= -1,-0.0<=0);
        let n=num("nan");println(n<0,n>0,n<=0,n>=0);
    )";
    const std::string expected=
        "true true true true\n"
        "true true true true\n"
        "true true true true\n"
        "false false true true\n"
        "ordered\n"
        "5 true true true false true\n"
        "false false false false\n";
    EXPECT_EQ(run_with_interpreter(source),expected);
    EXPECT_EQ(run_with_vm(source),expected);

    // Verify an optimized chunk round-trips with unchanged opcode format.
    Lexer lexer(source);
    Parser parser(lexer.tokenize());
    auto stmts=parser.parse();
    ASSERT_FALSE(parser.has_error());
    auto optimized=Optimizer::optimize(stmts);
    Chunk chunk;
    Compiler compiler(chunk);
    ASSERT_TRUE(compiler.compile(optimized))<<compiler.error_message();
    ASSERT_TRUE(BytecodeVerifier::verify(chunk).is_valid);
    std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);
    ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));
    bytes.seekg(0);
    Chunk loaded;
    ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;
    VM vm(out);
    EXPECT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(out.str(),expected);
}

TEST(DifferentialTest, OrderedComparisonsRejectMixedOrUnsupportedOperands) {
    for(const std::string source:{
        "println(1<\"2\");println(\"continued\");",
        "println(\"a\">=nil);println(\"continued\");",
        "println(false>true);println(\"continued\");",
        "println([1]<=[2]);println(\"continued\");"
    }){
        try{
            (void)run_with_interpreter(source);
            ADD_FAILURE()<<"Expected ordinary ordering error: "<<source;
        }catch(const RuntimeError& error){
            EXPECT_STREQ(error.what(),"Operands must be two numbers or two strings.");
        }
        EXPECT_EQ(run_with_vm(source),"Runtime error: Operands must be two numbers or two strings.\n");
    }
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

TEST(DifferentialTest, PipelineRejectsWrongArityAfterEvaluatingBothOperands) {
    const auto check=[](const std::string& declaration,const std::string& expected){
        const std::string source=declaration+R"(
            fn left(){print("L");return 5;}
            fn right(){print("R");return target;}
            println(left() |> right());
            println("continued");
        )";
        Lexer lexer(source);
        Parser parser(lexer.tokenize());
        auto stmts=parser.parse();
        ASSERT_FALSE(parser.has_error());
        std::ostringstream out;
        Interpreter interpreter(out);
        try{
            interpreter.interpret(stmts);
            ADD_FAILURE()<<"Expected pipeline arity failure";
        }catch(const RuntimeError& error){
            EXPECT_EQ(error.what(),"Expected "+expected);
        }
        EXPECT_EQ(out.str(),"LR");

        Chunk chunk;
        Compiler compiler(chunk);
        ASSERT_TRUE(compiler.compile(stmts))<<compiler.error_message();
        std::ostringstream vm_out;
        VM vm(vm_out);
        ASSERT_EQ(vm.run(chunk),InterpretResult::RuntimeError);
        EXPECT_EQ(vm_out.str(),"LRRuntime error: expected "+expected+"\n");
    };
    check("fn target(){print(\"body executed\");return 7;}","0 arguments but got 1.");
    check("fn target(a,b){print(\"body executed\");return b;}","2 arguments but got 1.");
}

TEST(DifferentialTest, PipelineKeepsTemporaryArgumentAndCallableCapturesAlive) {
    const std::string source=R"(
        fn make_cycle(){let a=[];push(a,a);return a;}
        fn inspect(a){gc_collect();return len(a);}
        fn select(){gc_collect();return inspect;}
        println(make_cycle() |> select());
        fn make_closure(){
            let captured=[];push(captured,captured);
            return fn(arg){gc_collect();return len(arg)+len(captured);};
        }
        println(make_cycle() |> make_closure());
    )";
    EXPECT_EQ(run_with_interpreter(source),"1\n2\n");
    EXPECT_EQ(run_with_vm(source),"1\n2\n");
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
        "fn outer() { let f = fn() { return later; }; let later = 1; return f; }",
        "fn outer() { let x = 1; { let f = fn() { return x; }; let x = 2; return f; } }",
        "fn outer() { fn inner() { return later(); } fn later() { return 1; } return inner(); }",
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


TEST(DifferentialTest, GarbageCollectionKeepsCallArgumentsAndHigherOrderSnapshotsAlive) {
    // Cyclic values held only in C++ temporaries used to be cleared during
    // a callback or when a later call argument explicitly triggered GC.
    const std::string source = R"(
        fn cycle() { let a = []; push(a, a); return a; }
        fn probe(x) { gc_collect(); return len(x); }
        println(map([cycle(), cycle()], probe));

        fn take(a, b) { return len(a); }
        fn collect_now() { gc_collect(); return 0; }
        println(take(cycle(), collect_now()));

        let constructed = [cycle(), collect_now()];
        println(len(constructed[0]));
        let constructed_map = {"x": cycle(), "y": collect_now()};
        println(len(constructed_map["x"]));

        fn produce(x) { gc_collect(); return cycle(); }
        let mapped = map([1, 2], produce);
        println(len(mapped[0]), len(mapped[1]));

        let items = [cycle(), cycle()];
        fn pick(x) { pop(items); gc_collect(); return true; }
        let selected = filter(items, pick);
        println(len(selected[0]), len(selected[1]));
    )";
    const std::string expected = "[1, 1]\n1\n1\n1\n1 1\n1 1\n";
    EXPECT_EQ(run_with_interpreter(source), expected);
    EXPECT_EQ(run_with_vm(source), expected);
}


TEST(DifferentialTest, GarbageCollectionKeepsTemporaryExpressionsAndIterationAlive) {
    const std::string source = R"(
        fn cycle() { let a = []; push(a, a); return a; }
        fn index_now() { gc_collect(); return 0; }
        println(len(cycle()[index_now()]));
        fn collect_array() { gc_collect(); return []; }
        println(len(cycle() + collect_array()));
        for (let item in [cycle(), cycle()]) {
            gc_collect();
            println(len(item));
        }
    )";
    const std::string expected = "1\n1\n1\n1\n";
    EXPECT_EQ(run_with_interpreter(source), expected);
    EXPECT_EQ(run_with_vm(source), expected);
}

TEST(DifferentialTest, VMCallbackParksBeforeChangingStackDuringCollection) {
    // A native call may release the VM's safepoint while it blocks. If it
    // re-enters bytecode, re-register before touching any VM roots.
    struct Probe final : Callable {
        std::atomic<bool>& entered;
        std::atomic<bool>& proceed;
        Probe(std::atomic<bool>& e,std::atomic<bool>& p):entered(e),proceed(p){}
        int arity() const override { return 1; }
        std::string to_string() const override { return "<callback probe>"; }
        Value call(Interpreter& interpreter,const std::vector<Value>& args) override {
            entered.store(true,std::memory_order_release);
            while(!proceed.load(std::memory_order_acquire)) std::this_thread::yield();
            return args[0].as_callable()->call(interpreter,{Value(41)});
        }
    };
    Lexer lexer("fn cb(x) { println(x + 1); return x + 1; } probe(cb);");
    Parser parser(lexer.tokenize());
    auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    Chunk chunk;Compiler compiler(chunk);
    ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream out;
    VM vm(out);
    std::atomic<bool> entered=false,proceed=false;
    vm.globals()["probe"]=Value(std::make_shared<Probe>(entered,proceed));
    InterpretResult result=InterpretResult::RuntimeError;
    std::thread worker([&]{result=vm.run(chunk);});
    auto& sm=SafepointManager::instance();
    const auto wait=[&](auto condition){
        auto until=std::chrono::steady_clock::now()+std::chrono::seconds(2);
        while(!condition()&&std::chrono::steady_clock::now()<until)std::this_thread::yield();
        return condition();
    };
    if(wait([&]{return entered.load(std::memory_order_acquire);})) {
        bool paused=false;
        try {sm.request_safepoint(std::chrono::seconds(2));paused=true;}
        catch(const std::exception& ex){ADD_FAILURE()<<ex.what();}
        if(paused){
            proceed.store(true,std::memory_order_release);
            if(wait([&]{return sm.get_thread_state(worker.get_id())==MutatorState::AtSafepoint;})){
                // No callback operands may become visible until the collector resumes.
                EXPECT_THROW(vm.peek(),std::runtime_error);
            }else ADD_FAILURE()<<"Callback did not park before the deadline";
            sm.resume_mutators();
        }
    }else ADD_FAILURE()<<"Native callback probe was not entered";
    proceed.store(true,std::memory_order_release);
    worker.join();
    EXPECT_EQ(result,InterpretResult::Ok);
    EXPECT_EQ(out.str(),"42\n");
}

TEST(DifferentialTest, CountIfSnapshotsMutationAndLiveTemporaryValues) {
    const std::string source=R"(
        let items=[1,2,3];
        fn predicate(x) { push(items,x+10); return x<4; }
        println(count_if(items,predicate));
        println(items);
        fn cycle() { let a=[]; push(a,a); return a; }
        fn live(x) { gc_collect(); return len(x)==1; }
        println(count_if([cycle(),cycle()],live));
    )";
    const std::string expected="3\n[1, 2, 3, 11, 12, 13]\n2\n";
    EXPECT_EQ(run_with_interpreter(source),expected);
    EXPECT_EQ(run_with_vm(source),expected);
}

TEST(DifferentialTest, NativeHigherOrderTraversalRemainsAnActiveMutator) {
    struct StateProbe final : Callable {
        int arity() const override { return -1; }
        std::string to_string() const override { return "<state probe>"; }
        Value call(Interpreter&,const std::vector<Value>&) override {
            return Value(SafepointManager::instance().get_thread_state(std::this_thread::get_id())
                         == MutatorState::Running);
        }
    };
    Lexer lexer(R"(
        println(map([1],probe));
        println(filter([1],probe));
        println(reduce([1],probe,0));
        println(count_if([1],probe));
    )");
    Parser parser(lexer.tokenize());
    auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    Chunk chunk;Compiler compiler(chunk);
    ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream out;VM vm(out);
    vm.globals()["probe"]=Value(std::make_shared<StateProbe>());
    EXPECT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(out.str(),"[true]\n[1]\ntrue\n1\n");
}

TEST(DifferentialTest, GCDeepRootedCycleBuiltin) {
    const std::string source = R"RVN(
        let head = [];
        let tail = head;
        let i = 0;
        while (i < 20000) {
            let next = [];
            push(tail, next);
            tail = next;
            i += 1;
        }
        push(tail, head);
        let before = gc_stats()["total_collections"];
        gc_collect();
        print(gc_stats()["total_collections"] - before);
        print("|");
        let cursor = head;
        i = 0;
        while (i < 20001) {
            let next = cursor[0];
            cursor[0] = nil;
            cursor = next;
            i += 1;
        }
        print(i);
    )RVN";
    // Break each edge explicitly to isolate collection traversal from
    // recursive shared_ptr destruction at interpreter/VM shutdown.
    EXPECT_EQ(run_with_interpreter(source), "1|20001");
    EXPECT_EQ(run_with_vm(source), "1|20001");
}

TEST(DifferentialTest, IntConversionHandlesBoundariesWithoutUndefinedCast) {
    const auto valid=R"(
        println(int(-2.9),int(2.9),int(-0.25));
        println(int("123.45"),int("invalid"),int("nan"),int("inf"));
        println(int("9223372036854775808"));
        println(int(-9223372036854775808)==-9223372036854775808);
    )";
    const std::string expected="-2 2 0\n123 0 0 0\n0\ntrue\n";
    EXPECT_EQ(run_with_interpreter(valid),expected);
    EXPECT_EQ(run_with_vm(valid),expected);
    for(const auto* bad:{"println(int(9223372036854775808));",
                         "println(int(-999999999999999999999));",
                         "println(int(float(\"nan\")));",
                         "println(int(float(\"inf\")));"}){
        EXPECT_THROW(run_with_interpreter(bad),RuntimeError);
        EXPECT_NE(run_with_vm(bad).find("int() expects a finite signed 64-bit value"),std::string::npos);
    }
}

TEST(DifferentialTest, GcdLcmBoundedMagnitudeAndOverflowParity) {
    const auto valid=R"(
        println(gcd(-24.9,18.7),lcm(-24.9,18.7));
        println(gcd(0,0),lcm(0,8));
        println(gcd(-9223372036854775808,0)==9223372036854775808);
        println(gcd(-9223372036854775808,4611686018427387904)==4611686018427387904);
        println(lcm(-9223372036854775808,2)==9223372036854775808);
        println(gcd(-0.9,2),lcm(-0.9,2));
    )";
    const auto expected="6 72\n0 0\ntrue\ntrue\ntrue\n2 0\n";
    EXPECT_EQ(run_with_interpreter(valid),expected);
    EXPECT_EQ(run_with_vm(valid),expected);
    for(const auto* bad:{"gcd(9223372036854775808,0);","gcd(float(\"nan\"),1);",
                         "lcm(1,float(\"inf\"));","lcm(-999999999999999999999,0);","gcd(\"2\",4);"}){
        EXPECT_THROW(run_with_interpreter(bad),RuntimeError);
        EXPECT_NE(run_with_vm(bad).find("expects finite signed 64-bit numbers"),std::string::npos);
    }
    for(const auto* bad:{"lcm(4000000000,4000000001);","lcm(-9223372036854775808,3);"}){
        EXPECT_THROW(run_with_interpreter(bad),RuntimeError);
        EXPECT_NE(run_with_vm(bad).find("result exceeds the supported integer magnitude"),std::string::npos);
    }
}

TEST(DifferentialTest, JsonUnicodeNumericAndErrorsAstVmParity) {
    const auto valid=R"RVN(
        let json=parse_json("{\"name\":\"\\u05e9\\u05dc\\u05d5\\u05dd\",\"escaped\\u0022\":1,\"n\":9223372036854775808,\"f\":0.12345678901234567}");
        println(json.name,len(json.name),json["escaped\""]);
        let round=parse_json(to_json(json));
        println(round.n==json.n,round.f==json.f,round.name==json.name);
        println(parse_json(to_json([true,nil,1]))[0]);
    )RVN";
    const std::string expected="\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d 8 1\ntrue true true\ntrue\n";
    EXPECT_EQ(run_with_interpreter(valid),expected);
    EXPECT_EQ(run_with_vm(valid),expected);
    for(const auto* bad:{"parse_json(\"[1,]\");","parse_json(\"true false\");",
                         "parse_json(\"1e309\");","to_json(float(\"nan\"));"}){
        EXPECT_THROW(run_with_interpreter(bad),RuntimeError);
        const auto got=run_with_vm(bad);
        EXPECT_TRUE(got.find("parse_json():")!=std::string::npos||got.find("to_json():")!=std::string::npos);
    }
}

TEST(DifferentialTest, CsvQuotedRecordsMatchInterpreterAndVM) {
    assert_differential_match(R"(
        let rows=parse_csv("a,\"b,c\"\r\n\"line1\nline2\",\"say \"\"hello\"\"\"");
        println(rows[0][1],rows[1][1]);println(to_csv(rows));
        println(len(parse_csv("\"\"")),len(parse_csv("")));
    )");
}

TEST(DifferentialTest, CheckedNumericHelpersMatchInterpreterAndVM) {
    assert_differential_match(R"(
        let seq=range;println(seq(1.5,4),seq(4,1));
        println(char_code(char(255)),rand_int(5,5));
        sleep(0);println("done");
    )");
}

TEST(DifferentialTest, SharedBinaryEncodingPreservesBytesAcrossInterpreterAndVM) {
    assert_differential_match(R"(
        let data=char(0)+char(255)+"Raven";
        println(hex_encode(data),base64_encode(data));
        println(hex_decode("00FF526176656E")==data,base64_decode("AP9SYXZlbg")==data);
    )");
}

TEST(DifferentialTest, ScientificDecimalLiteralBitPatternsMatchInterpreterAndVM) {
    assert_differential_match(R"(
        println(1e3==1000,1.25E-2==0.0125,1_000.25==1000.25);
        println(to_json(5e-324),to_json(-1e-9999),to_json(0.12345678901234567));
    )");
}

TEST(DifferentialTest, NumberDisplayAndConversionMatchInterpreterAndVM) {
    const std::string source=R"(
        let f=num;println(num(true),f(true),num(false),float(true),num(nil));
        println(num(str(5e-324))==5e-324,num(str(1e-100))==1e-100);
        println(num(" +1_000.25e-2 "),num("123junk"),num("1"+char(0)+"x"),int("1e3"));
        let m={};m[1.0000001]="one";m[1.0000002]="two";println(len(m),m[1.0000001],m[1.0000002]);
    )";
    EXPECT_EQ(run_with_interpreter(source),"1 1 0 1 0\ntrue true\n10.0025 0 0 1000\n2 one two\n");
    assert_differential_match(source);
}

TEST(DifferentialTest, CyclicContainerDisplayAndEqualityMatchInterpreterAndVM) {
    const std::string source=R"(
        let stringify=str;let a=[];push(a,a);let b=[];push(b,b);
        println(stringify(a),a==b);push(a,1);push(b,2);println(a==b);b[1]=1;println(a==b);
        let m={};m.self=m;let n={};n.self=n;println(str(m),m==n);
        let shared=[7];println([shared,shared]);let z=[];push(z,m);m.self=z;println(str(m));
        a[0]=nil;b[0]=nil;m.self=nil;n.self=nil;z[0]=nil;
    )";
    EXPECT_EQ(run_with_interpreter(source),"[<cycle>] true\nfalse\ntrue\n{\"self\": <cycle>} true\n[[7], [7]]\n{\"self\": [<cycle>]}\n");
    assert_differential_match(source);
}

TEST(DifferentialTest, DeepGraphDisplayEqualityAndCompositeLimit) {
    constexpr std::size_t depth=10000;
    std::vector<ArrayPtr> left,right;left.reserve(depth);right.reserve(depth);
    for(std::size_t i=0;i<depth;++i){
        left.push_back(std::make_shared<std::vector<Value>>());right.push_back(std::make_shared<std::vector<Value>>());
        if(i){left[i-1]->emplace_back(left[i]);right[i-1]->emplace_back(right[i]);}
    }
    left.back()->emplace_back(42);right.back()->emplace_back(42);
    Value a(left.front()),b(right.front());
    EXPECT_EQ(a.to_string(),std::string(depth,'[')+"42"+std::string(depth,']'));EXPECT_EQ(a,b);
    right.back()->back()=Value(43);EXPECT_NE(a,b);
    for(auto& item:left)item->clear();for(auto& item:right)item->clear();
    auto big=std::make_shared<std::vector<Value>>();big->emplace_back(std::string(64u*1024u*1024u,'x'));
    EXPECT_THROW((void)Value(big).to_string(),RuntimeError);
    big->clear();
}

TEST(DifferentialTest, BuiltinCallsRespectActualBindingsAndReturnValues) {
    const std::string source=R"(
        let a=[];let p=push;println(push(a,7),p(a,8),pop(a),a);
        fn use(num){return num(5);}fn from_global(){return num(5);}fn plus30(x){return x+30;}
        println(use(fn(x){return x+10;}));let old=num;
        let num=fn(x){return x+20;};println(num(5),from_global(),old("6.5"));
        {let num=plus30;println(num(5));}println(num(5));
        num=old;println(num(num=fn(x){return 99;}));println(num(0));
        let m={toString:fn(){return "custom";}};println(str(m));
        println(len([1,2]),arr_reverse([1,2]),map_has_key({x:1},"x"));
        let global_lambda=fn(){return future;};{let future=99;}let future=42;println(global_lambda());
    )";
    EXPECT_EQ(run_with_interpreter(source),"7 8 8 [7]\n15\n25 25 6.5\n35\n25\n0\n99\ncustom\n2 [2, 1] true\n42\n");
    assert_differential_match(source);
}

TEST(DifferentialTest, CoreBuiltinWrongTypesAreErrorsAndLegacyPushReturnsValue) {
    for(const auto* source:{"len(1);","push(1,2);","pop(1);","keys(1);","values(1);"}){
        EXPECT_THROW(run_with_interpreter(source),RuntimeError)<<source;
        EXPECT_NE(run_with_vm(source).find("Runtime error:"),std::string::npos)<<source;
    }
    Chunk chunk;chunk.constants={Value(std::make_shared<std::vector<Value>>()),Value(7)};
    chunk.write_op(OpCode::Constant,1);chunk.write(0,1);chunk.write_op(OpCode::Constant,1);chunk.write(1,1);chunk.write_op(OpCode::ArrayPush,1);chunk.write_op(OpCode::Println,1);chunk.write_op(OpCode::Return,1);
    std::ostringstream out;VM vm(out);EXPECT_EQ(vm.run(chunk),InterpretResult::Ok);EXPECT_EQ(out.str(),"7\n");
}


TEST(DifferentialTest, LexicalCaptureIgnoresUnrelatedScopesAndRejectsForwardShadow) {
    const std::string source=R"(
        let outer=fn(x){
            {let y=7;}
            let f=fn(){return x;};
            {let x=42;println(f());}
            {let g=fn(){return x;};println(g());}
            return f;
        };
        println(outer(8)());
        let list=[];
        fn make(){let x=90;for i in [fn(){return x;}] {push(list,i);}return list[0];}
        println(make()());
    )";
    EXPECT_EQ(run_with_interpreter(source),"8\n8\n8\n90\n");
    assert_differential_match(source);
    const std::string shadow="fn outer(){let x=1;{let f=fn(){return x;};let x=2;println(f());}}outer();";
    EXPECT_EQ(run_with_interpreter(shadow),"2\n");
    Lexer lexer(shadow);Parser parser(lexer.tokenize());auto stmts=parser.parse();ASSERT_FALSE(parser.has_error());
    Chunk chunk;Compiler compiler(chunk);EXPECT_FALSE(compiler.compile(stmts));EXPECT_TRUE(chunk.code.empty());
    EXPECT_NE(compiler.error_message().find("forward or ambiguous local capture"),std::string::npos);
}

TEST(DifferentialTest, SpawnRegistryReapsCompletedWorkersAndJoinsNestedLaunches) {
    auto& registry=raven::concurrency::SpawnRegistry::instance();
    registry.join_all(-1);
    std::atomic<int> complete=0;
    registry.launch([&]{registry.launch([&]{++complete;});++complete;});
    registry.join_all(-1);EXPECT_EQ(complete.load(),2);EXPECT_EQ(registry.pending_count(),0u);
    for(int i=0;i<100;++i){
        auto done=std::make_shared<std::promise<void>>();auto future=done->get_future();
        registry.launch([&,done]{++complete;done->set_value();});future.wait();
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(1);
        while(registry.pending_count()>2&&std::chrono::steady_clock::now()<deadline){
            registry.reap_finished();std::this_thread::yield();
        }
        EXPECT_LE(registry.pending_count(),2u);
    }
    registry.join_all(-1);EXPECT_EQ(complete.load(),102);EXPECT_EQ(registry.pending_count(),0u);
}

TEST(DifferentialTest, BulkArrayCapacityAndExtendPreserveAliasAndCycles){
    const std::string src=R"RVN(
        let a=[];println(arr_reserve(a,64)>=64,len(a));let alias=a;push(a,1);push(a,2);
        println(arr_extend(a,alias),a);println(arr_extend(alias,[3,4]),a);println(arr_reserve(a,0)>=64,arr_capacity(a)>=64);
        let cyc=[];push(cyc,cyc);arr_extend(cyc,cyc);gc_collect();println(len(cyc),len(cyc[0]),len(cyc[1]));
    )RVN";
    const std::string expected="true 0\n4 [1, 2, 1, 2]\n6 [1, 2, 1, 2, 3, 4]\ntrue true\n2 2 2\n";
    EXPECT_EQ(run_with_interpreter(src),expected);EXPECT_EQ(run_with_vm(src),expected);
    Lexer l(src);Parser p(l.tokenize());auto statements=p.parse();ASSERT_FALSE(p.has_error());Chunk c;Compiler compiler(c);ASSERT_TRUE(compiler.compile(statements));
    std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(c,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(out.str(),expected);
}

TEST(DifferentialTest, MapMergeDeleteSnapshotsAndRetainsCyclicValues){
    const std::string source=R"RVN(
        let a={"left":1,"shared":3};let b={"right":2,"shared":9};let c=map_merge(a,b);
        println(c.left,c.right,c.shared,a.shared,len(a),len(b));
        let d=map_merge(c,c);map_delete(d,"shared");println(map_has_key(c,"shared"),map_has_key(d,"shared"),d.left);
        println(len(map_merge(nil,a)),len(map_merge(nil,7)),map_delete(7,"x"));
        let cycle=[];push(cycle,cycle);let original={"value":cycle};let copied=map_merge(nil,original);map_delete(original,"value");cycle=nil;gc_collect();println(len(copied.value),len(copied.value[0]));copied.value[0]=nil;
    )RVN";
    const std::string expected="1 2 9 3 2 2\ntrue false 1\n2 0 7\n1 1\n";
    EXPECT_EQ(run_with_interpreter(source),expected);EXPECT_EQ(run_with_vm(source),expected);
}

TEST(DifferentialTest, MixedArraySortingIsTotalAndCompoundKeysRemainUsable){
    const std::string source=R"RVN(
        let values=[2,"15",10,"2",1,"a",false,nil];let sort=sort_arr;sort(values);println(values);
        let cycle=[];push(cycle,cycle);push(cycle,2);push(cycle,"a");sort_arr(cycle);println(cycle);cycle[1]=nil;
        let m={};let key=["key"];m[key]=7;println(m[key]);let self={};let old=str(self);self[self]=5;println(self[old]);
    )RVN";
    const std::string expected="[1, 2, 10, \"15\", \"2\", \"a\", false, nil]\n[2, <cycle>, \"a\"]\n7\n5\n";
    EXPECT_EQ(run_with_interpreter(source),expected);EXPECT_EQ(run_with_vm(source),expected);
}
TEST(DifferentialTest, NumericSortNaNsAndConcurrentDisplaySnapshots){
    const auto nan=std::numeric_limits<double>::quiet_NaN();
    Value nums(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{Value(4),Value(nan),Value(-1),Value(2),Value(nan)}));
    builtin::array_sort(nums);const auto& items=*nums.as_array();
    EXPECT_EQ(items[0].as_number(),-1);EXPECT_EQ(items[1].as_number(),2);EXPECT_EQ(items[2].as_number(),4);EXPECT_TRUE(std::isnan(items[3].as_number()));EXPECT_TRUE(std::isnan(items[4].as_number()));
    Value shared(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{Value(1),Value("a")}));
    Value nested(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{shared}));
    std::jthread writer([&]{for(int i=0;i<2000;i++){builtin::array_push(shared,Value(i));(void)builtin::array_pop(shared);}});
    std::jthread reader([&]{for(int i=0;i<1000;i++){const auto text=nested.to_string();EXPECT_FALSE(text.empty());EXPECT_EQ(text.front(),'[');EXPECT_EQ(text.back(),']');}});
    writer.join();reader.join();
    EXPECT_EQ(builtin::length(shared).as_number(),2);
}

TEST(DifferentialTest, ContainerEqualitySnapshotsConcurrentWritersAndTruthiness){
    Value array(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{Value(1)}));
    Value map(std::make_shared<std::unordered_map<std::string,Value>>());
    collection_index_set(map,Value("nested"),array);EXPECT_TRUE(map.is_truthy());
    std::atomic<bool> valid{true};
    std::jthread writer([&]{for(int i=0;i<3000;i++){builtin::array_push(array,Value(i));(void)builtin::array_pop(array);collection_index_set(map,Value("number"),Value(i));}});
    std::jthread reader([&]{for(int i=0;i<3000;i++){if(array!=array||map!=map||!array.is_truthy()||!map.is_truthy())valid=false;}});
    writer.join();reader.join();EXPECT_TRUE(valid.load());
    Value nan_array(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{Value(std::numeric_limits<double>::quiet_NaN())}));EXPECT_NE(nan_array,nan_array);
    Value other(std::make_shared<std::unordered_map<std::string,Value>>());collection_index_set(other,Value("nested"),array);collection_index_set(other,Value("number"),Value(2999));EXPECT_EQ(map,other);
    collection_index_set(other,Value("number"),Value(3000));EXPECT_NE(map,other);
}

TEST(DifferentialTest, SharedSplitJoinAndSearchOnMixedNestedContainers){
    const std::string source=R"RVN(
        let data="a"+char(0)+"b::c::";let words=split(data,"::");
        let glue=join;println(len(words),len(glue(words,"::")),glue(words,"::")==data);
        let mixed=[["x"],"x",17];println(contains(mixed,["x"]),index_of(mixed,["x"]),index_of(mixed,"x"));
        println(contains({name:"ray"},"name"),contains({name:"ray"},17));
        let cyc=[];push(cyc,cyc);println(contains(cyc,cyc),index_of(cyc,cyc),join(cyc,"|"));
    )RVN";
    assert_differential_match(source);
}
TEST(DifferentialTest, JoinAndSearchKeepOuterArrayReadsCoherent){
    using namespace raven;
    auto vec=std::make_shared<std::vector<Value>>(std::initializer_list<Value>{Value("A"),Value("B")});
    Value array(vec);std::atomic<bool> wrong=false;
    std::thread writer([&]{for(int i=0;i<10000;++i){builtin::array_push(array,Value("C"));builtin::array_pop(array);}});
    std::thread reader([&]{for(int i=0;i<10000;++i){const auto s=builtin::string_join(array,Value("")).as_string();
        if((s!="AB"&&s!="ABC")||builtin::sequence_index(array,Value("B"))!=1||!builtin::sequence_contains(array,Value("A")))wrong=true;
    }});
    writer.join();reader.join();EXPECT_FALSE(wrong);
}

TEST(DifferentialTest, ByteArrayAndLinearTextBuiltinsPreserveExactBytes){
    const std::string source=R"RVN(
        let data="a"+char(0)+char(255);let bytes=string_to_bytes(data);
        println(bytes,string_from_bytes(bytes)==data,bytes_append_text(bytes,data),len(string_from_bytes(bytes)));
        let repeat=text_repeat;println(len(repeat(data,7)),repeat(data,2)==data+data);
        println(pad_left("ab",5,"x"),pad_right("ab",5,"y"),str_reverse("Raven"));
        println(str_repeat("ab",3),text_reverse(data)==char(255)+char(0)+"a");
    )RVN";
    assert_differential_match(source);
}

TEST(DifferentialTest, CollectionAggregateDisplayOrderAndOneLevelCyclicFlatten){
    const std::string source=R"RVN(
        let a=[1,"1",2,2,"x"];println(unique(a),arr_contains(a,"2"),sum(a));
        let b=[[1,2],3,[4]];println(flatten(b));println(arr_min([2,7,-3]),arr_max([2,7,-3]),arr_min([])==nil);
        let cyc=[];push(cyc,cyc);println(len(flatten(cyc)),len(unique(cyc)),arr_contains(cyc,cyc));
    )RVN";
    assert_differential_match(source);
}
TEST(DifferentialTest, CollectionAggregateReadsCoherentOuterArray){
    auto data=std::make_shared<std::vector<Value>>(std::initializer_list<Value>{Value(2),Value(7)});Value a(data);
    std::atomic<bool> wrong=false;
    std::thread writer([&]{for(int i=0;i<10000;++i){builtin::array_push(a,Value(9));builtin::array_pop(a);}});
    std::thread reader([&]{for(int i=0;i<10000;++i){
        const auto sum=builtin::sum_numbers(a).as_number();
        const auto hi=builtin::extreme_number(a,false).as_number();
        const auto count=builtin::unique_display(a).as_array()->size();
        if((sum!=9&&sum!=18)||(hi!=7&&hi!=9)||(count!=2&&count!=3)||builtin::extreme_number(a,true).as_number()!=2)wrong=true;
    }});
    writer.join();reader.join();EXPECT_FALSE(wrong);
}

TEST(DifferentialTest, MixedContainerEqualitySnapshotsOnlyNestedPairs){
    auto a=std::make_shared<std::vector<Value>>(8192,Value(std::string(96,'x')));
    auto b=std::make_shared<std::vector<Value>>(*a);
    auto child_a=std::make_shared<std::vector<Value>>(std::initializer_list<Value>{Value(7)});
    auto child_b=std::make_shared<std::vector<Value>>(std::initializer_list<Value>{Value(7)});
    (*a)[0]=Value(child_a);(*b)[0]=Value(child_b);
    (*a)[4000]=Value(child_a);(*b)[4000]=Value(child_b);
    Value left(a),right(b);EXPECT_EQ(left,right);
    (*child_b)[0]=Value(8);EXPECT_NE(left,right);(*child_b)[0]=Value(7);
    (*b)[8191]=Value("different");EXPECT_NE(left,right);(*b)[8191]=(*a)[8191];
    child_a->push_back(left);child_b->push_back(right);EXPECT_EQ(left,right);
    (*b)[500]=Value(std::numeric_limits<double>::quiet_NaN());(*a)[500]=(*b)[500];
    EXPECT_NE(left,right);EXPECT_NE(left,left);(*a)[500]=(*b)[500]=Value(1);EXPECT_EQ(left,right);
    auto ma=std::make_shared<std::unordered_map<std::string,Value>>(),mb=std::make_shared<std::unordered_map<std::string,Value>>();
    (*ma)["nested"]=left;(*mb)["nested"]=right;
    for(int i=0;i<2048;++i){auto k=std::to_string(i);(*ma)[k]=Value(i);(*mb)[k]=Value(i);}
    EXPECT_EQ(Value(ma),Value(mb));(*mb)["1024"]=Value(0);EXPECT_NE(Value(ma),Value(mb));
    child_a->pop_back();child_b->pop_back();
}

TEST(DifferentialTest, TypeChecksPreserveCustomCaseSupersAndDynamicRhs){
    const std::string source=R"RVN(
        let w={"__type__":"Widget","__supers__":["Base","Root"]};
        println(w is Widget,w is widget,w is Base,w is base,w is Root,w is Map);
        println(9 is NUMBER,"x" is Str,nil is null);
        let calls=0;fn name(){calls+=1;return "Widget";}
        println(w is (name()),calls,w is "Base",w is ("Ro"+"ot"));
        w.__type__=17;println(w is "17",w is Widget);
    )RVN";
    const std::string expected="true false true false true true\ntrue true true\ntrue 1 true true\ntrue false\n";
    EXPECT_EQ(run_with_interpreter(source),expected);EXPECT_EQ(run_with_vm(source),expected);
}

TEST(DifferentialTest, DynamicTypeOpcodeRoundTripAndLegacyRejection){
    Lexer l("let x={\"__type__\":\"Widget\"};println(x is \"Widget\");");Parser p(l.tokenize());auto statements=p.parse();ASSERT_FALSE(p.has_error());
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    EXPECT_TRUE(BytecodeVerifier::verify(chunk).is_valid);EXPECT_FALSE(BytecodeVerifier::verify(chunk,false).is_valid);
    std::stringstream data(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,data));data.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(data,loaded));
    EXPECT_EQ(chunk.code,loaded.code);std::ostringstream out;VM vm(out);EXPECT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(out.str(),"true\n");
    Chunk empty;empty.write_op(OpCode::CheckTypeValue,1);empty.write_op(OpCode::Return,1);
    std::ostringstream bad;VM bad_vm(bad);EXPECT_EQ(bad_vm.run(empty),InterpretResult::RuntimeError);
}

TEST(DifferentialTest, ArrayConcatAndCollectionConversionsPreserveAliasesAndCycles){
    const std::string source=R"RVN(
        let child=[7];let a=[1,child];let b=[2,child];let c=a+b;let d=a+a;
        child[0]=8;println(c,d,a,b);println(([]+a)==a);
        let cycle=[];push(cycle,cycle);let joined=cycle+cycle;println(len(joined),len(joined[0]));cycle[0]=nil;
        let m={only:child};let pairs=array(m);let restored=dict(pairs);child[0]=9;
        println(pairs[0][0],pairs[0][1],restored.only);println(array("a"+char(0)+"b")==["a",char(0),"b"]);
        println(dict([["x",1],["x",3],["skip"]]).x,list(7),array(a)==a);
    )RVN";
    const std::string expected="[1, [8], 2, [8]] [1, [8], 1, [8]] [1, [8]] [2, [8]]\ntrue\n2 1\nonly [9] [9]\ntrue\n3 [7] true\n";
    EXPECT_EQ(run_with_interpreter(source),expected);EXPECT_EQ(run_with_vm(source),expected);
}

TEST(DifferentialTest, CollectionConversionsReadCoherentSharedInputs){
    std::ostringstream out;Interpreter interp(out);
    const auto invoke=[&](const char* name,const Value& arg){return interp.globals()->get(Token{TokenType::Identifier,name,0,0}).as_callable()->call(interp,{arg});};
    auto map=std::make_shared<std::unordered_map<std::string,Value>>();
    for(int j=0;j<32;++j)(*map)[std::to_string(j)]=Value(0);
    auto pair=std::make_shared<std::vector<Value>>(std::initializer_list<Value>{Value("0"),Value(0)});
    Value outer(std::make_shared<std::vector<Value>>(1,Value(pair))),m(map);
    std::atomic<bool> wrong=false;
    std::jthread writer([&]{for(int i=1;i<=4000;++i){
        {std::lock_guard lock(raven::concurrency::ContainerLock::get_mutex(map.get()));for(auto& [_,v]:*map)v=Value(i);}
        {std::lock_guard lock(raven::concurrency::ContainerLock::get_mutex(pair.get()));(*pair)[0]=Value(std::to_string(i));(*pair)[1]=Value(i);}
    }});
    for(int i=0;i<1000;++i){
        auto rows=invoke("array",m).as_array();if(rows->size()!=32){wrong=true;continue;}
        const auto generation=(*(*rows)[0].as_array())[1].as_number();
        for(const auto& row:*rows)if((*row.as_array())[1].as_number()!=generation)wrong=true;
        auto result=invoke("dict",outer).as_map();if(result->size()!=1){wrong=true;continue;}
        const auto& entry=*result->begin();if(entry.first!=std::to_string(static_cast<int>(entry.second.as_number())))wrong=true;
    }
    writer.join();EXPECT_FALSE(wrong);
}

TEST(DifferentialTest, StructuralEqualityDenseUniqueAndRepeatedAliases){
    auto a=std::make_shared<std::vector<Value>>(),b=std::make_shared<std::vector<Value>>();
    for(int i=0;i<4096;++i){
        a->emplace_back(std::make_shared<std::vector<Value>>(1,Value(i)));
        b->emplace_back(std::make_shared<std::vector<Value>>(1,Value(i)));
    }
    EXPECT_EQ(Value(a),Value(b));(*(*b)[3000].as_array())[0]=Value(-1);EXPECT_NE(Value(a),Value(b));
    auto x=std::make_shared<std::vector<Value>>(1,Value(12)),y=std::make_shared<std::vector<Value>>(1,Value(12));
    auto ra=std::make_shared<std::vector<Value>>(10000,Value(x)),rb=std::make_shared<std::vector<Value>>(10000,Value(y));
    (*ra)[100]=Value(3);(*rb)[100]=Value(3);EXPECT_EQ(Value(ra),Value(rb));
    (*rb)[100]=Value(4);EXPECT_NE(Value(ra),Value(rb));(*rb)[100]=Value(3);(*y)[0]=Value(13);EXPECT_NE(Value(ra),Value(rb));
}

TEST(DifferentialTest, CoherentLiteralSpreadAndMethodBindingParity){
    const std::string source=R"RVN(
        let child=[1];let a=[2,child];let b=[0,...a,...("x"+char(0)),...7];child[0]=8;
        println(len(b),b[0],b[1],b[2],b[3],string_to_bytes(b[4]),b[5]);
        let m={a:1,child:child};let n={a:0,...m,a:3,...7};println(n.a,n.child,len(n));
        let cyc=[];push(cyc,cyc);let c=[...cyc];println(len(c),len(c[0]));cyc[0]=nil;
        let x={n:5,method:fn(){return 5;}};println(x.method(),x["method"]());
    )RVN";
    const std::string expected="6 0 2 [8] x [0] 7\n3 [8] 2\n1 1\n5 5\n";
    EXPECT_EQ(run_with_interpreter(source),expected);EXPECT_EQ(run_with_vm(source),expected);
}

TEST(DifferentialTest, RegexCacheRetainsLegacyResults){
    const std::string source=R"RVN(
let s="ab12 ab34";let pat="([a-z]+)([0-9]+)";
println(regex_match(s,pat),regex_replace(s,pat,"$2:$1"));
println(regex_match("abc","["),regex_replace("abc","[","x"));
println(regex_match(42,pat),regex_replace(42,pat,"x"));
println(regex_match("zab","a."),regex_match("zab","^a"));
let binary="A"+char(0)+"B";
println(regex_match(binary,char(0)),string_to_bytes(regex_replace(binary,char(0),"Z")));
let n=0;let i=0;while(i<200){if(regex_match(s,pat)){n=n+1;}i=i+1;}
println(n,regex_replace("aaaa","a{2}","X"));
)RVN";
    const std::string expected="true 12:ab 34:ab\nfalse abc\nfalse 42\ntrue false\ntrue [65, 90, 66]\n200 XX\n";
    EXPECT_EQ(run_with_interpreter(source),expected);EXPECT_EQ(run_with_vm(source),expected);
}

TEST(DifferentialTest, DotenvLiteralRoundtripAndEscapedDollar){
    const std::string source=R"RVN(
let slash=char(92);let dollar=char(36);let input={DOLLAR:dollar+"RAVEN_TEST_CONFIG",TRAIL_CR:"a"+char(13),LEADING_QUOTE:"'hello",LEADING_TICK:"`hello",BACKSLASH:slash+dollar+"RAVEN_TEST_CONFIG",MIX:"x"+slash+char(10)+char(9)+dollar+"{RAVEN_TEST_CONFIG}"};
let parsed=parse_env(format_env(input));
println(parsed==input,string_to_bytes(parsed.TRAIL_CR),parsed.LEADING_QUOTE,parsed.LEADING_TICK);
println(parsed.DOLLAR==input.DOLLAR,parsed.BACKSLASH==input.BACKSLASH,parsed.MIX==input.MIX);
let prefix="RAVEN_TEST_CONFIG=synthetic"+char(10);
let quoted=prefix+"A="+char(34)+slash+dollar+"RAVEN_TEST_CONFIG"+char(34)+char(10)+"B="+char(34)+slash+slash+dollar+"RAVEN_TEST_CONFIG"+char(34);
let p=native_parse_env(quoted);
println(p.A==dollar+"RAVEN_TEST_CONFIG",p.B==slash+"synthetic");
)RVN";
    const std::string expected=R"OUT(true [97, 13] 'hello `hello
true true true
true true
)OUT";
    EXPECT_EQ(run_with_interpreter(source),expected);EXPECT_EQ(run_with_vm(source),expected);
}

TEST(DifferentialTest, DotenvFormatSnapshotsBeforeStringification){
    std::ostringstream out;Interpreter interp(out);
    const auto format=interp.globals()->get(Token{TokenType::Identifier,"format_env",0,0}).as_callable();
    auto map=std::make_shared<std::unordered_map<std::string,Value>>();
    for(int i=0;i<24;++i)(*map)["K"+std::to_string(i)]=Value(0);
    Value input(map);std::atomic<bool> wrong=false;
    std::jthread writer([&]{for(int i=1;i<=6000;++i){
        std::lock_guard lock(raven::concurrency::ContainerLock::get_mutex(map.get()));
        for(auto& [_,value]:*map)value=Value(i);
    }});
    for(int i=0;i<1000;++i){
        auto result=format->call(interp,{input});
        auto parsed=platform::parse_env_string(result.as_string());
        if(parsed.size()!=24){wrong=true;continue;}
        const auto expected=parsed.begin()->second;
        for(const auto& [_,v]:parsed)if(v!=expected)wrong=true;
    }
    writer.join();EXPECT_FALSE(wrong);
    auto loop=std::make_shared<std::unordered_map<std::string,Value>>();
    (*loop)["self"]=Value(loop);auto formatted=format->call(interp,{Value(loop)});
    EXPECT_FALSE(formatted.as_string().empty());loop->clear();
}

TEST(DifferentialTest, RepeatedGlobalNamesShareBytecodeIndexWithoutChangingBindings) {
    std::string source = R"(
        let score = 10;
        fn increase(amount) { score = score + amount; return score; }
        fn shadow(score) {
            fn step() { score = score + 1; return score; }
            return step();
        }
        println(increase(2), shadow(40), score);
    )";
    // Force several genuine 24-bit global operands; those names must remain
    // distinct while all earlier score accesses keep their original index.
    for (int i = 0; i < 300; ++i)
        source += "let unique_global_" + std::to_string(i) + " = " + std::to_string(i) + ";\n";
    source += R"(
        unique_global_299 = unique_global_299 + 4;
        println(unique_global_299);
        let score = 50;
        println(increase(8), score, shadow(90));
    )";

    const std::string expected = "12 41 12\n303\n58 58 91\n";
    EXPECT_EQ(run_with_interpreter(source), expected);
    EXPECT_EQ(run_with_vm(source), expected);
    Lexer lexer(source);
    Parser parser(lexer.tokenize());
    auto statements = parser.parse();
    ASSERT_FALSE(parser.has_error());
    auto compile_and_serialize = [&](Chunk& chunk, std::stringstream& bytes) {
        Compiler compiler(chunk);
        ASSERT_TRUE(compiler.compile(statements)) << compiler.error_message();
        ASSERT_TRUE(BytecodeVerifier::verify(chunk).is_valid);
        ASSERT_TRUE(BytecodeSerializer::serialize(chunk, bytes));
    };
    Chunk first, second;
    std::stringstream bytes(std::ios::in | std::ios::out | std::ios::binary);
    std::stringstream again(std::ios::in | std::ios::out | std::ios::binary);
    compile_and_serialize(first, bytes);
    compile_and_serialize(second, again);
    EXPECT_EQ(bytes.str(), again.str());

    auto name_count = [&](const std::string& name) {
        return std::count_if(first.constants.begin(), first.constants.end(),
            [&](const Value& value) { return value.is_string() && value.as_string() == name; });
    };
    EXPECT_EQ(name_count("score"), 1);
    EXPECT_EQ(name_count("increase"), 1);
    EXPECT_EQ(name_count("shadow"), 1);
    EXPECT_EQ(name_count("unique_global_299"), 1);
    for (int i = 0; i < 300; ++i)
        EXPECT_EQ(name_count("unique_global_" + std::to_string(i)), 1);
    ASSERT_GT(first.constants.size(), 256u);

    bytes.seekg(0);
    Chunk loaded;
    ASSERT_TRUE(BytecodeSerializer::deserialize(bytes, loaded));
    std::ostringstream out;
    VM vm(out);
    EXPECT_EQ(vm.run(loaded), InterpretResult::Ok);
    EXPECT_EQ(out.str(), expected);
}

TEST(DifferentialTest, GlobalNameIndexDoesNotSurviveFailedCompilation) {
    Lexer bad_lexer("let value = 7; throw 42;");
    Parser bad_parser(bad_lexer.tokenize());
    auto bad = bad_parser.parse();
    ASSERT_FALSE(bad_parser.has_error());
    Chunk chunk;
    Compiler compiler(chunk);
    EXPECT_FALSE(compiler.compile(bad));
    EXPECT_TRUE(chunk.constants.empty());
    EXPECT_TRUE(chunk.code.empty());

    Lexer good_lexer("let value = 2; value = value + 3; println(value);");
    Parser good_parser(good_lexer.tokenize());
    auto good = good_parser.parse();
    ASSERT_FALSE(good_parser.has_error());
    ASSERT_TRUE(compiler.compile(good)) << compiler.error_message();
    ASSERT_TRUE(BytecodeVerifier::verify(chunk).is_valid);
    std::ostringstream out;
    VM vm(out);
    EXPECT_EQ(vm.run(chunk), InterpretResult::Ok);
    EXPECT_EQ(out.str(), "5\n");
}
