#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#if !defined(_WIN32) && !defined(_WIN64)
#include <sys/stat.h>
#endif

#include "raven/bytecode_serializer.hpp"
#include "raven/compiler.hpp"
#include "raven/lexer.hpp"
#include "raven/native/native_compiler.hpp"
#ifdef RAVEN_LLVM_JIT
#include "raven/native/object_emitter.hpp"
#endif
#include "raven/optimizer.hpp"
#include "raven/parser.hpp"
#include "raven/platform/filesystem.hpp"
#include "raven/platform/artifact_transaction.hpp"
#include "raven/runtime/source_bundle.hpp"

namespace fs = std::filesystem;
using namespace raven;

static const char RAVEN_NATIVE_MAGIC[16] = "RAVEN_NATIVE_V1";
static const char RAVEN_NATIVE_SRC_MAGIC[16] = "RAVEN_NATIVE_S1";
static const char RAVEN_NATIVE_BUNDLE_MAGIC[16] = "RAVEN_NATIVE_S2";

class RuntimeFeatureDetector : public StmtVisitor<void> {
public:
    bool needs_full_runtime = false;

    void inspect(const std::vector<std::shared_ptr<Stmt>>& stmts) {
        for (const auto& s : stmts) {
            if (s && !needs_full_runtime) s->accept(*this);
        }
    }

    void visit(const ExpressionStmt&) override {}
    void visit(const PrintStmt&) override {}
    void visit(const VarDeclStmt&) override {}
    void visit(const DestructureStmt&) override {}
    void visit(const IfStmt& s) override {
        if (s.then_branch) s.then_branch->accept(*this);
        if (s.else_branch) s.else_branch->accept(*this);
    }
    void visit(const WhileStmt& s) override {
        if (s.body) s.body->accept(*this);
    }
    void visit(const ForInStmt& s) override {
        if (s.body) s.body->accept(*this);
    }
    void visit(const BlockStmt& s) override {
        inspect(s.statements);
    }
    void visit(const BreakStmt&) override {}
    void visit(const ContinueStmt&) override {}
    void visit(const FunctionStmt& s) override {
        inspect(s.body);
    }
    void visit(const ReturnStmt&) override {}

    // Features requiring high-fidelity runtime engine:
    void visit(const ClassStmt&) override { needs_full_runtime = true; }
    void visit(const StructStmt&) override { needs_full_runtime = true; }
    void visit(const TryCatchStmt&) override { needs_full_runtime = true; }
    void visit(const ThrowStmt&) override { needs_full_runtime = true; }
    void visit(const ImportStmt&) override { needs_full_runtime = true; }
    void visit(const UsingStmt&) override { needs_full_runtime = true; }
};

void print_usage() {
    std::cout << "Raven Bytecode & Native Compiler (ravenc)\n\n"
              << "Usage: ravenc [options] <input.rvn>\n\n"
              << "Options:\n"
              << "  -o <file>       Output compiled file (default: <input>.rvc or executable)\n"
              << "  --bundle        Package a portable interpreted .rvb file (with imports)\n"
              << "  --native        Package a standalone executable with Raven's own engine (no host C++ compiler)\n"
              << "  --emit-object   Emit a host object for text pipelines (LLVM build)\n"
              << "  --c-backend     (Optional) Compile using host C++ compiler\n"
              << "  --emit-c, --cpp Emit generated C++ native source code\n"
              << "  -O, --optimize  Enable optimizations\n"
              << "  -d, --disasm    Print bytecode disassembly to stdout\n"
              << "  -h, --help      Display this help message\n";
}

static std::string find_rvm_runtime() {
#ifdef _WIN32
    const std::string runtime_name = "rvm.exe";
#else
    const std::string runtime_name = "rvm";
#endif
    std::vector<fs::path> candidates;
    const std::string exe_dir = raven::platform::fs_executable_dir();
    if (!exe_dir.empty()) {
        fs::path exe_root(exe_dir);
        candidates.push_back(exe_root / runtime_name);
        candidates.push_back(exe_root / "build" / runtime_name);
        candidates.push_back(exe_root / "build" / "Release" / runtime_name);
        candidates.push_back(exe_root / ".." / "bin" / runtime_name);
    }
    candidates.push_back(fs::current_path() / runtime_name);
    candidates.push_back(fs::current_path() / "build" / runtime_name);
    candidates.push_back(fs::current_path() / "build" / "Release" / runtime_name);
    candidates.push_back(fs::current_path() / "bin" / runtime_name);
    if (const char* home = std::getenv("HOME")) {
        candidates.push_back(fs::path(home) / ".local" / "bin" / runtime_name);
    }
#ifndef _WIN32
    candidates.push_back(fs::path("/usr/local/bin/rvm"));
#endif

    for (const auto& path : candidates) {
        if (fs::exists(path) && !fs::is_directory(path)) {
            return path.string();
        }
    }
    return "";
}

int main(int argc, char* argv[]) {
    if (argc < 2) {
        print_usage();
        return 1;
    }

    std::string input_path;
    std::string output_path;
    bool optimize = false;
    bool disasm = false;
    bool emit_object = false;
    bool native = false;
    bool emit_c = false;
    bool c_backend = false;
    bool portable_bundle = false;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            print_usage();
            return 0;
        } else if (arg == "-O" || arg == "--optimize") {
            optimize = true;
        } else if (arg == "-d" || arg == "--disasm") {
            disasm = true;
        } else if (arg == "--native" || arg == "--standalone") {
            native = true;
        } else if (arg == "--bundle") {
            portable_bundle = true;
        } else if (arg == "--emit-object") {
            emit_object = true;
        } else if (arg == "--c-backend") {
            c_backend = true;
            native = true;
        } else if (arg == "--emit-c" || arg == "--emit-cpp" || arg == "--cpp") {
            emit_c = true;
        } else if (arg == "-o" && i + 1 < argc) {
            output_path = argv[++i];
        } else if (arg == "-o") {
            std::cerr<<"Error: -o requires an output path.\n";return 1;
        } else if (arg.empty() || arg[0] == '-') {
            std::cerr << "Unknown option: " << arg << "\n";
            return 1;
        } else {
            if(!input_path.empty()){std::cerr<<"Error: expected one input source.\n";return 1;}
            input_path = arg;
        }
    }

    if (input_path.empty()) {
        std::cerr << "Error: No input file specified.\n";
        return 1;
    }

    if (output_path.empty()) {
        auto output = fs::path(input_path);
        if (portable_bundle) output.replace_extension(".rvb");
        else if (emit_object) output.replace_extension(".o");
        else if (emit_c) output.replace_extension(".cpp");
        else if (!native) output.replace_extension(".rvc");
#ifdef _WIN32
        else output.replace_extension(".exe");
#else
        else if (output.has_extension()) output.replace_extension();
        else output += ".bin";
#endif
        output_path = output.string();
    }

    const auto runtime_template=find_rvm_runtime();
#ifdef _WIN32
    const auto wrapper_name="raven.exe";
#else
    const auto wrapper_name="raven";
#endif
    const auto wrapper=fs::path(platform::fs_executable_dir())/wrapper_name;
    if(platform::same_existing_file(input_path,output_path)||
       platform::same_existing_file(platform::fs_executable_path(),output_path)||
       platform::same_existing_file(runtime_template,output_path)||
       platform::same_existing_file(wrapper,output_path)){
        std::cerr<<"Error: output would overwrite the input or Raven tool.\n";return 1;
    }
    if(portable_bundle&&(native||emit_c||emit_object||disasm||optimize)){
        std::cerr<<"--bundle is an interpreted artifact; cannot combine with other output modes, optimization or disassembly.\n";
        return 1;
    }

    if (emit_object) {
        if (native || emit_c || disasm) {
            std::cerr << "--emit-object cannot be combined with other output modes\n";
            return 1;
        }
        std::error_code ec;
        if (fs::equivalent(input_path, output_path, ec)) {
            std::cerr << "Object output would overwrite the source file\n";
            return 1;
        }
#ifndef RAVEN_LLVM_JIT
        std::cerr << "--emit-object requires a build with RAVEN_LLVM_JIT=ON\n";
        return 1;
#endif
    }

    if(portable_bundle){
        try{
            std::error_code ec;
            if(fs::equivalent(input_path,output_path,ec)){
                std::cerr<<"Bundle output would overwrite source.\n";return 1;
            }
            const auto bundle=modules::collect_source_bundle(input_path);
            modules::save_portable_bundle(output_path,bundle);
            std::cout<<"Created portable interpreted source bundle '"<<output_path<<"' ("<<bundle.modules.size()<<" modules). Run with rvm.\n";
            return 0;
        }catch(const std::exception& e){std::cerr<<"Error: "<<e.what()<<"\n";return 1;}
    }

    std::ifstream file(input_path);
    if (!file.is_open()) {
        std::cerr << "Error: Could not open source file '" << input_path << "'\n";
        return 1;
    }

    std::ostringstream ss;
    ss << file.rdbuf();


    Lexer lexer(ss.str());
    auto tokens = lexer.tokenize();

    Parser parser(tokens);
    auto statements = parser.parse();

    if (parser.has_error()) {
        for (const auto& err : parser.errors()) {
            std::cerr << err << "\n";
        }
        return 65;
    }

#ifdef RAVEN_LLVM_JIT
    if (emit_object) return raven::native::emit_object(statements, output_path) ? 0 : 1;
#endif
    if (optimize) {
        statements = Optimizer::optimize(statements);
    }

    RuntimeFeatureDetector detector;
    detector.inspect(statements);

    if (emit_c) {
        raven::native::NativeCompilerOptions opts;
        opts.optimize = optimize;
        opts.emit_c = true;
        opts.c_output_path = output_path;
        if (!raven::native::NativeCompiler::compile_to_file(input_path, output_path, opts)) {
            return 1;
        }
        std::cout << "Successfully emitted C++ native source to '" << output_path << "'\n";
        return 0;
    }

    if (native && !c_backend) {
        const std::string& rvm_path = runtime_template;
        if (rvm_path.empty()) {
            std::cerr << "Error: Could not locate Raven runtime engine template ('rvm').\n";
            return 1;
        }

        if(platform::same_existing_file(rvm_path,output_path)){
            std::cerr<<"Error: output would overwrite the runtime template.\n";return 1;
        }
        std::ifstream rvm_in(rvm_path, std::ios::binary);
        if (!rvm_in.is_open()) {
            std::cerr << "Error: Failed to read runtime template '" << rvm_path << "'\n";
            return 1;
        }

        std::string payload;
        const char* magic = RAVEN_NATIVE_MAGIC;
        const auto package_source=[&] {
            try {
                auto bundle=modules::collect_source_bundle(input_path,ss.str());
                if(bundle.modules.size()==1&&bundle.modules[0].imports.empty()){
                    payload=std::move(bundle.modules[0].source);
                    magic=RAVEN_NATIVE_SRC_MAGIC;
                }else{
                    payload=modules::encode_source_bundle(bundle);
                    magic=RAVEN_NATIVE_BUNDLE_MAGIC;
                }
                return true;
            }catch(const std::exception& error){
                std::cerr<<"Error: "<<error.what()<<"\n";return false;
            }
        };

        if (detector.needs_full_runtime) {
            if(!package_source())return 1;
        } else {
            Chunk chunk;
            Compiler compiler(chunk);
            if (!compiler.compile(statements)) {
                // The AST runtime can execute valid language features that the
                // bytecode compiler cannot yet lower faithfully.
                std::cerr << compiler.error_message() << "; packaging source instead.\n";
                if(!package_source())return 1;
            } else {
                if (disasm) chunk.disassemble(std::cout, input_path);
                std::ostringstream payload_stream(std::ios::binary);
                if (!BytecodeSerializer::serialize(chunk, payload_stream)) {
                    std::cerr << "Error: Failed to serialize bytecode payload.\n";
                    return 1;
                }
                payload = payload_stream.str();
            }
        }

        uint64_t payload_size = static_cast<uint64_t>(payload.size());

        platform::ArtifactTransaction artifact(output_path);
        if(!artifact){std::cerr<<"Error: Cannot stage standalone output.\n";return 1;}
        std::ofstream out(artifact.file(), std::ios::binary);
        if (!out.is_open()) {
            std::cerr << "Error: Cannot open output executable '" << output_path << "' for writing.\n";
            return 1;
        }

        out << rvm_in.rdbuf();
        out.write(payload.data(), payload.size());
        out.write(magic, 16);
        out.write(reinterpret_cast<const char*>(&payload_size), sizeof(payload_size));
        out.close();
        if(!out||rvm_in.bad()){std::cerr<<"Error: Cannot write complete standalone output.\n";return 1;}
#if !defined(_WIN32) && !defined(_WIN64)
        if(chmod(artifact.file().c_str(),0755)!=0){std::cerr<<"Error: Cannot mark standalone artifact executable.\n";return 1;}
#endif
        if(!artifact.commit()){std::cerr<<"Error: Cannot publish standalone output.\n";return 1;}

        std::cout << "⚡ Successfully compiled standalone executable with Raven engine: '" << output_path << "'\n"
                  << "   Binary size: " << fs::file_size(output_path) << " bytes\n"
                  << "   No host C++ compiler required; runtime shared libraries may still be needed\n"
                  << "   Direct execution: ./" << output_path << "\n";
        return 0;
    }

    if (native && c_backend) {
        raven::native::NativeCompilerOptions opts;
        opts.optimize = optimize;
        opts.output_path = output_path;
        if (!raven::native::NativeCompiler::compile_to_file(input_path, output_path, opts)) {
            return 1;
        }

        std::cout << "⚡ Successfully compiled standalone native binary (C++ backend): '" << output_path << "'\n"
                  << "   Binary size: " << fs::file_size(output_path) << " bytes\n"
                  << "   Direct execution: ./" << output_path << "\n";
        return 0;
    }

    if (detector.needs_full_runtime) {
        std::cerr << "Error: Program uses features (e.g. classes, structs, or module imports) that require\n"
                  << "       the native runtime environment. To compile as a standalone native binary,\n"
                  << "       run with '--native' (or '--bundle' for portable interpreted output) or use 'raven build " << input_path << "'.\n";
        return 1;
    }

    Chunk chunk;
    Compiler compiler(chunk);
    if (!compiler.compile(statements)) {
        std::cerr << compiler.error_message() << "\n";
        return 1;
    }

    if (disasm) {
        chunk.disassemble(std::cout, input_path);
    }

    if (!BytecodeSerializer::save_to_file(output_path, chunk)) {
        std::cerr << "Error: Failed to write bytecode file '" << output_path << "'\n";
        return 1;
    }

    std::cout << "Successfully compiled '" << input_path << "' -> '" << output_path
              << "' (" << chunk.code.size() << " bytes bytecode, "
              << chunk.constants.size() << " constants)\n";
    return 0;
}
