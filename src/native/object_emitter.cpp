#include "raven/native/object_emitter.hpp"
#include "raven/platform/artifact_transaction.hpp"
#include <llvm-c/Analysis.h>
#include <llvm-c/Core.h>
#include <llvm-c/Target.h>
#include <llvm-c/TargetMachine.h>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <unordered_map>

namespace raven::native {
namespace {
struct Emitter {
    LLVMContextRef context = LLVMContextCreate();
    LLVMModuleRef module = LLVMModuleCreateWithNameInContext("raven", context);
    LLVMBuilderRef builder = LLVMCreateBuilderInContext(context);
    LLVMTypeRef ptr = LLVMPointerTypeInContext(context, 0);
    LLVMTypeRef integer = LLVMInt32TypeInContext(context);
    LLVMTargetMachineRef machine = nullptr;
    std::unordered_map<std::string, LLVMValueRef> bindings;
    std::unordered_map<std::string, size_t> uses;

    ~Emitter() {
        if (machine) LLVMDisposeTargetMachine(machine);
        LLVMDisposeBuilder(builder);
        LLVMDisposeModule(module);
        LLVMContextDispose(context);
    }

    [[noreturn]] static void unsupported() {
        throw std::runtime_error("expected text bindings and write_file calls with literal paths; use rvm for general Raven programs");
    }

    // Count data references separately from calls to the fixed set of builtins.
    void count(const Expr* expr) {
        if (auto* var = dynamic_cast<const VariableExpr*>(expr)) ++uses[var->name.lexeme];
        if (auto* call = dynamic_cast<const CallExpr*>(expr))
            for (const auto& arg : call->arguments) count(arg.get());
        if (auto* group = dynamic_cast<const GroupingExpr*>(expr)) count(group->expression.get());
    }

    LLVMValueRef invoke(const char* name, LLVMTypeRef result, std::vector<LLVMValueRef> args) {
        std::vector<LLVMTypeRef> types(args.size(), ptr);
        auto type = LLVMFunctionType(result, types.data(), types.size(), false);
        auto fn = LLVMGetNamedFunction(module, name);
        if (!fn) fn = LLVMAddFunction(module, name, type);
        return LLVMBuildCall2(builder, type, fn, args.data(), args.size(), "");
    }

    LLVMValueRef literal(const Expr* expr) {
        auto* lit = dynamic_cast<const LiteralExpr*>(expr);
        if (!lit || !lit->value.is_string()) unsupported();
        const auto& str = lit->value.as_string();
        if (str.find('\0') != std::string::npos) unsupported();
        return LLVMBuildGlobalStringPtr(builder, str.c_str(), "text");
    }

    LLVMValueRef emit(const Expr* expr, bool output = false) {
        if (auto* group = dynamic_cast<const GroupingExpr*>(expr))
            return emit(group->expression.get(), output);
        if (auto* var = dynamic_cast<const VariableExpr*>(expr)) {
            const auto& key = var->name.lexeme;
            if (output || !bindings.contains(key)) unsupported();
            auto value = bindings.at(key);
            return --uses.at(key) ? invoke("raven_copy", ptr, {value}) : value;
        }
        auto* call = dynamic_cast<const CallExpr*>(expr);
        if (!call) unsupported();
        auto* callee = dynamic_cast<const VariableExpr*>(call->callee.get());
        if (!callee || bindings.contains(callee->name.lexeme)) unsupported();
        const auto& fn = callee->name.lexeme;
        const auto& args = call->arguments;
        if (output) {
            if (fn != "write_file" || args.size() != 2) unsupported();
            return invoke("raven_write", integer, {literal(args[0].get()), emit(args[1].get())});
        }
        if (fn == "read_file" && args.size() == 1)
            return invoke("raven_read", ptr, {literal(args[0].get())});
        if ((fn == "to_lower" || fn == "to_upper") && args.size() == 1)
            return invoke(fn == "to_lower" ? "raven_lower" : "raven_upper", ptr, {emit(args[0].get())});
        if (fn == "replace" && args.size() == 3)
            return invoke("raven_replace", ptr, {emit(args[0].get()), literal(args[1].get()), literal(args[2].get())});
        unsupported();
    }

    void build(const std::vector<std::shared_ptr<Stmt>>& statements) {
        for (const auto& stmt : statements) {
            if (auto* decl = dynamic_cast<VarDeclStmt*>(stmt.get())) count(decl->initializer.get());
            else if (auto* action = dynamic_cast<ExpressionStmt*>(stmt.get())) count(action->expression.get());
            else unsupported();
        }
        auto main = LLVMAddFunction(module, "main", LLVMFunctionType(integer, nullptr, 0, false));
        LLVMPositionBuilderAtEnd(builder, LLVMAppendBasicBlockInContext(context, main, "entry"));
        LLVMValueRef status = nullptr;
        for (const auto& stmt : statements) {
            if (auto* decl = dynamic_cast<VarDeclStmt*>(stmt.get())) {
                const auto& name = decl->name.lexeme;
                if (bindings.contains(name) || !uses[name] ||
                    (!decl->type_annotation.empty() && decl->type_annotation != "String")) unsupported();
                auto value = emit(decl->initializer.get());
                bindings.emplace(name, value);
            } else {
                auto action = static_cast<ExpressionStmt*>(stmt.get());
                auto code = emit(action->expression.get(), true);
                status = status ? LLVMBuildOr(builder, status, code, "") : code;
            }
        }
        if (!status) unsupported();
        LLVMBuildRet(builder, status);
    }

    void save(const std::string& path) {
        if (LLVMInitializeNativeTarget() || LLVMInitializeNativeAsmPrinter())
            throw std::runtime_error("LLVM native target unavailable");
        char* error = nullptr;
        auto failure = [&]() {
            std::string message = error ? error : "LLVM error";
            if (error) LLVMDisposeMessage(error);
            throw std::runtime_error(message);
        };
        if (LLVMVerifyModule(module, LLVMReturnStatusAction, &error)) failure();
        if (error) LLVMDisposeMessage(error);
        error = nullptr;
        char* triple = LLVMGetDefaultTargetTriple();
        LLVMTargetRef target = nullptr;
        if (LLVMGetTargetFromTriple(triple, &target, &error)) {
            LLVMDisposeMessage(triple);
            failure();
        }
        LLVMSetTarget(module, triple);
        machine = LLVMCreateTargetMachine(target, triple, "generic", "", LLVMCodeGenLevelAggressive,
                                          LLVMRelocPIC, LLVMCodeModelDefault);
        LLVMDisposeMessage(triple);
        if (!machine) throw std::runtime_error("cannot create native target machine");
        LLVMMemoryBufferRef bytes = nullptr;
        if (LLVMTargetMachineEmitToMemoryBuffer(machine, module, LLVMObjectFile, &error, &bytes)) failure();
        std::ofstream out(path, std::ios::binary);
        out.write(LLVMGetBufferStart(bytes), LLVMGetBufferSize(bytes));
        LLVMDisposeMemoryBuffer(bytes);
        out.close();
        if (!out) throw std::runtime_error("cannot write " + path);
    }
};
}

bool emit_object(const std::vector<std::shared_ptr<Stmt>>& statements, const std::string& output) {
    try {
        Emitter emitter;
        emitter.build(statements);
        platform::ArtifactTransaction artifact(output);
        if(!artifact)throw std::runtime_error("cannot stage object output");
        emitter.save(artifact.file().string());
        if(!artifact.commit())throw std::runtime_error("cannot publish object output");
        return true;
    } catch (const std::exception& e) {
        std::cerr << "ravenc --emit-object: " << e.what() << '\n';
        return false;
    }
}
}
