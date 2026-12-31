#include <gtest/gtest.h>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>

#include "raven/native/native_compiler.hpp"
#include "raven/interpreter.hpp"
#include "raven/lexer.hpp"
#include "raven/parser.hpp"
#include "raven/platform/filesystem.hpp"
#include "raven/platform/process.hpp"

namespace fs = std::filesystem;
using namespace raven;
using namespace raven::native;

namespace {

std::string run_with_interpreter(const std::string& source) {
    Lexer lexer(source);
    auto tokens = lexer.tokenize();
    Parser parser(tokens);
    auto stmts = parser.parse();

    std::ostringstream out;
    Interpreter interp(out);
    interp.interpret(stmts);
    return out.str();
}

std::string execute_binary(const fs::path& bin_path) {
    const auto output_path = bin_path.parent_path() / "stdout.txt";
    const auto exit_code = raven::platform::run_process(bin_path.string(), {}, output_path.string());
    if (exit_code != 0) {
        return "ERROR: process exited with code " + std::to_string(exit_code);
    }
    std::ifstream file(output_path);
    if (!file) return "ERROR: failed to capture output";
    std::ostringstream result;
    result << file.rdbuf();
    return result.str();
}

std::string run_with_native_compiler(const std::string& source) {
    raven::platform::TemporaryDirectory temp_dir;
    if (temp_dir.path().empty()) return "ERROR: Temporary directory creation failed";
    const auto project = temp_dir.path() / "native project with spaces & symbols";
    fs::create_directory(project);
    const fs::path src_path = project / "source file.rvn";
#ifdef _WIN32
    const fs::path bin_path = project / "program.exe";
#else
    const fs::path bin_path = project / "program";
#endif

    {
        std::ofstream out(src_path);
        out << source;
    }

    NativeCompilerOptions opts;
    opts.optimize = true;
    bool ok = NativeCompiler::compile_to_file(src_path.string(), bin_path.string(), opts);

    if (!ok) {
        return "ERROR: Native compilation failed";
    }

    return execute_binary(bin_path);
}

void assert_native_match(const std::string& source) {
    std::string interp_res = run_with_interpreter(source);
    std::string native_res = run_with_native_compiler(source);
    EXPECT_EQ(interp_res, native_res) << "Differential mismatch for source:\n" << source;
}

} // namespace

TEST(NativeCompilerTest, EmitCBasic) {
    std::string source = "let a = 10; print(a);\n";
    Lexer lexer(source);
    Parser parser(lexer.tokenize());
    auto stmts = parser.parse();

    std::string c_code = NativeCompiler::compile_to_c(stmts, "test");
    EXPECT_NE(c_code.find("#include \"raven/native/native_runtime.hpp\""), std::string::npos);
    EXPECT_NE(c_code.find("int main(int argc, char* argv[])"), std::string::npos);
    EXPECT_NE(c_code.find("rvn_rt::print"), std::string::npos);
}

TEST(NativeCompilerTest, ArithmeticAndPrecedence) {
    std::string source =
        "let a = 10 + 20 * 3;\n"
        "let b = (a - 5) / 5;\n"
        "let c = a > b && b < 100;\n"
        "print(a);\n"
        "print(b);\n"
        "print(c);\n";
    assert_native_match(source);
}

TEST(NativeCompilerTest, VariablesAndBlockScoping) {
    std::string source =
        "let x = \"outer\";\n"
        "{\n"
        "    let x = \"inner\";\n"
        "    let y = 42;\n"
        "    print(x);\n"
        "    print(y);\n"
        "}\n"
        "print(x);\n";
    assert_native_match(source);
}

TEST(NativeCompilerTest, IfElseAndWhileLoop) {
    std::string source =
        "let i = 0;\n"
        "let sum = 0;\n"
        "while (i < 5) {\n"
        "    if (i % 2 == 0) {\n"
        "        sum = sum + i;\n"
        "    }\n"
        "    i = i + 1;\n"
        "}\n"
        "print(sum);\n"
        "print(i);\n";
    assert_native_match(source);
}

TEST(NativeCompilerTest, FunctionsAndRecursion) {
    std::string source =
        "fn fib(n) {\n"
        "    if (n <= 1) { return n; }\n"
        "    return fib(n - 1) + fib(n - 2);\n"
        "}\n"
        "print(fib(0));\n"
        "print(fib(1));\n"
        "print(fib(5));\n"
        "print(fib(7));\n";
    assert_native_match(source);
}

TEST(NativeCompilerTest, ArraysMapsAndSlicing) {
    std::string source =
        "let arr = [10, 20, 30, 40, 50];\n"
        "print(arr[0]);\n"
        "arr[1] = 99;\n"
        "print(arr[1]);\n"
        "print(len(arr));\n"
        "push(arr, 60);\n"
        "print(len(arr));\n"
        "let last = pop(arr);\n"
        "print(last);\n"
        "let s = arr[1:3];\n"
        "print(s[0]);\n"
        "print(s[1]);\n"
        "let m = {\"key1\": 100, \"key2\": 200};\n"
        "print(m[\"key1\"]);\n"
        "print(map_has_key(m, \"key1\"));\n"
        "print(map_has_key(m, \"missing\"));\n";
    assert_native_match(source);
}

TEST(NativeCompilerTest, HigherOrderBuiltinsFilterMapReduce) {
    std::string source =
        "let nums = [1, 2, 3, 4, 5, 6, 7, 8, 9, 10];\n"
        "let evens = filter(nums, fn(x) { return x % 2 == 0; });\n"
        "let doubled = map(evens, fn(x) { return x * 2; });\n"
        "let total = reduce(doubled, fn(acc, x) { return acc + x; }, 0);\n"
        "print(total);\n";
    assert_native_match(source);
}

TEST(NativeCompilerTest, StructAndFieldAccess) {
    std::string source =
        "struct Point {\n"
        "    x, y\n"
        "}\n"
        "let p = Point(10, 20);\n"
        "print(p.x);\n"
        "print(p.y);\n"
        "p.x = 99;\n"
        "print(p.x);\n"
        "print(p is Point);\n";
    assert_native_match(source);
}

TEST(NativeCompilerTest, IterationPipelineAndDeclaredTypeParity) {
    const std::string source = R"(
        fn left() { print("L"); return 5; }
        fn twice(x) { return x * 2; }
        fn right() { print("R"); return twice; }
        println(left() |> right());
        let total: Number = 0;
        let arr = [1, 2, 3];
        for (let item in arr) {
            if (item == 2) { continue; }
            item = item + 1;
            total = total + item;
            push(arr, 9);
        }
        println(total, len(arr));
        let m = {"z": 1, "a": 2};
        for (let key in m) { println(key); m["new"] = 3; }
        fn side() { print("S"); return 11; }
        println(10, side());
    )";
    assert_native_match(source);
    EXPECT_EQ(run_with_native_compiler("let x: Number = \"bad\";"), "ERROR: process exited with code 70");
}

TEST(NativeCompilerTest, CollectionAccessBoundsAndOptionalParity) {
    const std::string source = R"(
        let arr = [10, 20, 30];
        println(arr[0:9999999999999999999999]);
        println(arr[-9999999999999999999999:2]);
        let n = nil;
        fn side() { print("unexpected"); return 0; }
        println(n?.[side()]);
        println(n?.[side():side()]);
        let m = {"name": "Raven"};
        m.name = "Corvus"; arr[-1] = 40;
        println(m.name, arr);
    )";
    assert_native_match(source);
    EXPECT_EQ(run_with_native_compiler("println([1,2][9999999999999999999999]);"),
              "ERROR: process exited with code 70");
    EXPECT_EQ(run_with_native_compiler("println([1,2][nil:]);"),
              "ERROR: process exited with code 70");
}


TEST(NativeCompilerTest, SharedFileAndTextBuiltinsMatchInterpreter) {
    raven::platform::TemporaryDirectory temp;
    ASSERT_FALSE(temp.path().empty());
    const auto input_path = fs::path(temp.path()) / "input log.bin";
    const auto output_path = fs::path(temp.path()) / "output log.bin";
    const std::string raw("API\r\nA\0B", 8);
    {
        std::ofstream file(input_path, std::ios::binary);
        file.write(raw.data(), static_cast<std::streamsize>(raw.size()));
    }
    const auto quoted = [](const fs::path& path) { return "\"" + path.generic_string() + "\""; };
    const auto in = quoted(input_path);
    const auto out = quoted(output_path);
    const std::string script =
        "let normalize = to_lower; let raw = read_file(" + in + ");"
        "let cleaned = replace(normalize(raw), \"\\r\\n\", \"\\n\");"
        "println(write_file(" + out + ", cleaned));"
        "println(append_file(" + out + ", \"!\"));"
        "println(file_exists(" + out + "));"
        "println(len(read_file(" + out + ")));"
        "println(trim(to_upper(\" ok \")));"
        "fn shadow(read_file) { return read_file(\"x\"); }"
        "println(shadow(fn(x) { return \"shadowed\"; }));";

    const auto interpreter_output = run_with_interpreter(script);
    ASSERT_EQ(interpreter_output, "true\ntrue\ntrue\n8\nOK\nshadowed\n");
    fs::remove(output_path);
    EXPECT_EQ(run_with_native_compiler(script), interpreter_output);
    std::ifstream file(output_path, std::ios::binary);
    ASSERT_TRUE(file.is_open());
    const std::string actual((std::istreambuf_iterator<char>(file)), {});
    EXPECT_EQ(actual, std::string("api\na\0b!", 8));
}

TEST(NativeCompilerTest, SharedBuiltinRejectsWrongArityAndTypes) {
    for (const auto* script : {"println(read_file());", "println(replace(1, \"a\", \"b\"));"}) {
        EXPECT_THROW(run_with_interpreter(script), RuntimeError);
        EXPECT_EQ(run_with_native_compiler(script), "ERROR: process exited with code 70");
    }
}
