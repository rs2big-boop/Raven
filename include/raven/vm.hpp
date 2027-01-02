#pragma once

#include <array>
#include <iostream>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "raven/bytecode.hpp"
#include "raven/runtime/builtin_kind.hpp"
#include "raven/value.hpp"

namespace raven {

// Forward declaration to avoid circular header dependency.
// The full Interpreter is included in vm.cpp.
class Interpreter;

enum class InterpretResult {
    Ok,
    CompileError,
    RuntimeError
};

struct CallFrame {
    size_t return_ip;
    size_t slots;
    const BytecodeFunction* function=nullptr; // live for the complete frame (stack or callback owner)
};

class VM {
public:
    explicit VM(std::ostream& out = std::cout);
    ~VM();  // Defined in vm.cpp where Interpreter is fully known

    InterpretResult run(const Chunk& chunk);
    Value execute_function(const BytecodeFunction& fn, const std::vector<Value>& args);

    void push(Value value);
    Value pop();
    Value peek(int distance = 0) const;

    std::unordered_map<std::string, Value>& globals() {
        // A caller can retain this reference and erase entries at any time.
        globals_exposed_ = true;
        return globals_;
    }

private:
    InterpretResult run_chunk(const Chunk& chunk, size_t initial_ip, bool propagate_errors);

    std::ostream& out_;
    std::vector<Value> stack_;
    std::unordered_map<std::string, Value> globals_;
    // Retain original identities, even if Raven code replaces a global.
    std::array<std::shared_ptr<Callable>,core_builtin_count> original_core_builtins_{};
    std::vector<CallFrame> frames_;
    // Lazily-created interpreter bridge used to execute native/builtin callables.
    // Reused across native calls within a single run() invocation.
    std::unique_ptr<Interpreter> native_interp_;
    bool globals_exposed_ = false;
};

} // namespace raven
