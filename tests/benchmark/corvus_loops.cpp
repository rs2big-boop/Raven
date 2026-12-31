// Link against raven_core. Compile once and time VM execution only.
#include "raven/compiler.hpp"
#include "raven/lexer.hpp"
#include "raven/parser.hpp"
#include "raven/vm.hpp"
#include <algorithm>
#include <chrono>
#include <sstream>
#include <stdexcept>

static void measure(const char* name, const char* source, const char* expected) {
    raven::Lexer lexer(source);
    auto tokens = lexer.tokenize();
    raven::Parser parser(tokens);
    auto statements = parser.parse();
    raven::Chunk chunk;
    raven::Compiler compiler(chunk);
    compiler.compile(statements);
    std::vector<double> samples;
    using Clock = std::chrono::steady_clock;
    for (int trial = 0; trial < 8; ++trial) {
        std::ostringstream out;
        raven::VM vm(out);
        auto start = Clock::now();
        auto status = vm.run(chunk);
        auto elapsed = Clock::now() - start;
        if (status != raven::InterpretResult::Ok || out.str() != expected)
            throw std::runtime_error(std::string(name) + ": unexpected output " + out.str());
        if (trial) samples.push_back(std::chrono::duration<double, std::milli>(elapsed).count());
    }
    std::sort(samples.begin(), samples.end());
    std::cout << name << " median ms: " << samples[samples.size() / 2] << std::endl;
}

int main() {
    std::cout << "Value bytes: " << sizeof(raven::Value) << std::endl;
    measure("numeric", R"(
        fn count(n) {
            let total = 0;
            while (n > 0) { total = total + 2; n = n - 1; }
            return total;
        }
        print(count(1000000));
    )", "2000000");
    measure("local-pair", R"(
        fn accumulate(n, delta) {
            let total = 0;
            while (n > 0) { total = total + delta; n = n - 1; }
            return total;
        }
        print(accumulate(200000, 3));
    )", "600000");
    measure("locals", R"(
        fn sum(n) {
            let total = 0;
            while (n > 0) { total = total + n % 10; n = n - 1; }
            return total;
        }
        print(sum(200000));
    )", "900000");
    measure("globals", R"(
        let i = 0;
        let sum = 0;
        while (i < 200000) { sum = sum + i % 10; i = i + 1; }
        print(sum);
    )", "900000");
    measure("recursion", R"(
        fn fib(n) {
            if (n <= 1) { return n; }
            return fib(n - 1) + fib(n - 2);
        }
        print(fib(25));
    )", "75025");
    measure("index", R"(
        fn sum_items(items, n) {
            let total = 0;
            while (n > 0) { total = total + items[n % 4]; n = n - 1; }
            return total;
        }
        print(sum_items([1, 2, 3, 4], 200000));
    )", "500000");
    measure("calls", R"(
        fn inc(n) { return n + 1; }
        fn repeat(n) {
            let i = 0;
            while (i < n) { i = inc(i); }
            return i;
        }
        print(repeat(200000));
    )", "200000");
}
