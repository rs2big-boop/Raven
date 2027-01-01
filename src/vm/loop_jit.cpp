#include "raven/vm/loop_jit.hpp"
#include "raven/runtime/safepoint_manager.hpp"
#include <llvm-c/Analysis.h>
#include <llvm-c/Core.h>
#include <llvm-c/ExecutionEngine.h>
#include <llvm-c/IRReader.h>
#include <llvm-c/Target.h>
#include <array>
#include <bit>
#include <charconv>
#include <string>

namespace raven {
namespace {
bool initialize_backend() {
    LLVMLinkInMCJIT();
    return !LLVMInitializeNativeTarget() && !LLVMInitializeNativeAsmPrinter();
}

// LLVM hexadecimal floating-point literals preserve the exact binary64 bits.
std::string literal(double number) {
    char hex[16];
    const auto result = std::to_chars(hex, hex + 16, std::bit_cast<uint64_t>(number), 16);
    return "0x" + std::string(hex + 16 - result.ptr, '0') + std::string(hex, result.ptr);
}
}

struct LoopJit::Trace {
    using Step = int (*)(double*);
    LLVMContextRef context = nullptr;
    LLVMExecutionEngineRef engine = nullptr;
    Step step = nullptr;
    size_t start = 0;
    size_t end = 0;
    std::vector<uint8_t> locals;

    ~Trace() {
        if (engine) LLVMDisposeExecutionEngine(engine);
        if (context) LLVMContextDispose(context);
    }

    // Only accept a straight-line loop with a local/constant comparison and
    // balanced numeric assignments. Source text never enters the generated IR.
    bool compile(const Chunk& chunk, size_t begin, size_t stop) {
        const auto& code = chunk.code;
        if (stop > code.size() || begin >= stop || stop - begin < 9 || stop - begin > 256)
            return false;
        start = begin;
        end = stop;
        auto op = [&](size_t i) { return static_cast<OpCode>(code[i]); };
        if (op(begin) != OpCode::GetLocal || (op(begin+2) != OpCode::Constant && op(begin+2) != OpCode::GetLocal) ||
            op(begin+5) != OpCode::JumpIfFalse || op(begin+8) != OpCode::Pop)
            return false;
        const char* predicate = nullptr;
        switch (op(begin+4)) {
            case OpCode::Equal: predicate = "oeq"; break;
            case OpCode::NotEqual: predicate = "une"; break;
            case OpCode::Less: predicate = "olt"; break;
            case OpCode::LessEqual: predicate = "ole"; break;
            case OpCode::Greater: predicate = "ogt"; break;
            case OpCode::GreaterEqual: predicate = "oge"; break;
            default: return false;
        }
        const auto limit = code[begin+3];
        if (op(begin+2) == OpCode::Constant &&
            (limit >= chunk.constants.size() || !chunk.constants[limit].is_number())) return false;
        std::string ir = "define i32 @step(ptr %slots) {\n";
        int next = 0;
        auto emit = [&](const std::string& expr) {
            auto name = "%v" + std::to_string(next++);
            ir += name + " = " + expr + "\n";
            return name;
        };
        // Keep the latest SSA value for each local. LLVM allocates registers
        // for the live ranges. Materialize only the final writes at the exit.
        std::array<std::string, 256> addresses, current;
        std::array<bool, 256> dirty{};
        auto address = [&](uint8_t slot) -> const std::string& {
            if (addresses[slot].empty()) {
                locals.push_back(slot);
                addresses[slot] = emit("getelementptr double, ptr %slots, i32 " + std::to_string(slot));
            }
            return addresses[slot];
        };
        auto read = [&](uint8_t slot) {
            if (current[slot].empty()) current[slot] = emit("load double, ptr " + address(slot));
            return current[slot];
        };
        auto counter = read(code[begin+1]);
        auto bound = op(begin+2) == OpCode::GetLocal ? read(limit)
            : literal(chunk.constants[limit].as_number());
        auto test = emit(std::string("fcmp ") + predicate + " double " + counter + ", " + bound);
        ir += "br i1 " + test + ", label %body, label %exit\nexit:\nret i32 0\nbody:\n";
        std::vector<std::string> operands;
        for (size_t i = begin + 9; i < stop;) {
            const auto instruction = op(i++);
            if (instruction == OpCode::GetLocal || instruction == OpCode::Constant) {
                if (i == stop) return false;
                auto index = code[i++];
                if (instruction == OpCode::GetLocal) {
                    operands.push_back(read(index));
                } else {
                    if (index >= chunk.constants.size() || !chunk.constants[index].is_number())
                        return false;
                    operands.push_back(literal(chunk.constants[index].as_number()));
                }
            } else if (instruction == OpCode::Negate) {
                if (operands.empty()) return false;
                operands.back() = emit("fneg double " + operands.back());
            } else if (instruction == OpCode::SetLocal) {
                if (stop - i < 2 || op(i+1) != OpCode::Pop || operands.size() != 1)
                    return false;
                const auto slot = code[i];
                i += 2;
                address(slot);
                current[slot] = operands.back();
                dirty[slot] = true;
                operands.clear();
            } else {
                if (operands.size() < 2) return false;
                const char* operation = nullptr;
                switch (instruction) {
                    case OpCode::Add: operation = "fadd"; break;
                    case OpCode::Subtract: operation = "fsub"; break;
                    case OpCode::Multiply: operation = "fmul"; break;
                    case OpCode::Divide:
                    case OpCode::Modulo: {
                        // No stores have been emitted yet. On either signed zero
                        // replay this iteration in the VM for its normal diagnostic.
                        auto zero = emit("fcmp oeq double " + operands.back() + ", 0.0");
                        auto label = "nonzero" + std::to_string(next);
                        ir += "br i1 " + zero + ", label %exit, label %" + label + "\n" + label + ":\n";
                        operation = instruction == OpCode::Divide ? "fdiv" : "frem";
                        break;
                    }
                    default: return false;
                }
                const auto rhs = operands.back();
                operands.pop_back();
                operands.back() = emit(std::string(operation) + " double " + operands.back() + ", " + rhs);
            }
        }
        if (!operands.empty()) return false;
        for (auto slot : locals) {
            if (dirty[slot]) ir += "store double " + current[slot] + ", ptr " + addresses[slot] + "\n";
        }
        ir += "ret i32 1\n}\n";
        static const bool ready = initialize_backend();
        if (!ready) return false;
        context = LLVMContextCreate();
        auto buffer = LLVMCreateMemoryBufferWithMemoryRangeCopy(ir.data(), ir.size(), "corvus");
        LLVMModuleRef module = nullptr;
        char* error = nullptr;
        if (LLVMParseIRInContext(context, buffer, &module, &error)) {
            LLVMDisposeMessage(error);
            return false;
        }
        if (LLVMVerifyModule(module, LLVMReturnStatusAction, nullptr)) {
            LLVMDisposeModule(module);
            return false;
        }
        if (LLVMCreateExecutionEngineForModule(&engine, module, &error)) {
            LLVMDisposeMessage(error);
            return false;
        }
        step = reinterpret_cast<Step>(LLVMGetFunctionAddress(engine, "step"));
        return step != nullptr;
    }
};

LoopJit::LoopJit() = default;
LoopJit::~LoopJit() = default;
bool LoopJit::compiled() const { return trace_ != nullptr; }

void LoopJit::backedge(const Chunk& chunk, size_t start, size_t end,
                       std::vector<Value>& stack, size_t base) {
    if (!attempted_) {
        if (candidate_ != start) { candidate_ = start; hits_ = 0; }
        if (++hits_ < 4096) return;
        attempted_ = true;
        auto trace = std::make_unique<Trace>();
        if (!trace->compile(chunk, start, end)) return;
        trace_ = std::move(trace);
    }
    if (!trace_ || trace_->start != start || trace_->end != end || base > stack.size()) return;
    std::array<double, 256> values;
    for (auto slot : trace_->locals) {
        if (slot >= stack.size() - base || !stack[base + slot].is_number()) return;
        values[slot] = stack[base + slot].as_number();
    }
    // Only numeric locals are shadowed. Poll at every original backedge and
    // return to the VM at the condition so normal exit handling still runs.
    while (trace_->step(values.data())) SafepointManager::instance().poll_safepoint();
    for (auto slot : trace_->locals) stack[base + slot] = Value(values[slot]);
}
}
