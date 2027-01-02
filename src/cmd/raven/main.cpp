#include <streambuf>
#include <charconv>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <cstdio>
#else
#include <csignal>
#endif

#include "raven/compiler.hpp"
#include "raven/interpreter.hpp"
#include "raven/lexer.hpp"
#include "raven/parser.hpp"
#include "raven/vm.hpp"
#include "raven/bytecode_serializer.hpp"
#include "raven/bytecode_verifier.hpp"
#include "raven/runtime/source_bundle.hpp"
#include "raven/linter.hpp"
#include "raven/formatter.hpp"
#include "raven/doc_generator.hpp"
#include "raven/lsp.hpp"
#include "raven/dap.hpp"
#include "raven/debugger.hpp"
#include "raven/packages/package_manager.hpp"
#include "raven/platform/filesystem.hpp"
#include "raven/platform/env.hpp"
#include "raven/platform/process.hpp"
#include "raven/platform/artifact_transaction.hpp"
#include "raven/platform/system_info.hpp"
#include "raven/native/native_compiler.hpp"
#include "raven/graphics/engine.hpp"
#include "raven/graphics/font.hpp"
#include "raven/audio/device.hpp"
#include "raven/runtime/json_codec.hpp"
#include <cstdlib>

namespace raven {

static int run_disasm(const std::string& source, const std::string& name) {
    Lexer lexer(source);
    auto tokens = lexer.tokenize();

    Parser parser(tokens);
    auto statements = parser.parse();

    if (parser.has_error()) {
        for (const auto& err : parser.errors()) {
            std::cerr << err << "\n";
        }
        return 65;
    }

    Chunk chunk;
    Compiler compiler(chunk);
    if (!compiler.compile(statements)) {
        std::cerr << compiler.error_message() << "\n";
        return 65;
    }

    chunk.disassemble(std::cout, name);
    return 0;
}

static int run_vm(const std::string& source) {
    Lexer lexer(source);
    auto tokens = lexer.tokenize();

    Parser parser(tokens);
    auto statements = parser.parse();

    if (parser.has_error()) {
        for (const auto& err : parser.errors()) {
            std::cerr << err << "\n";
        }
        return 65;
    }

    Chunk chunk;
    Compiler compiler(chunk);
    if (!compiler.compile(statements)) {
        std::cerr << compiler.error_message() << "\n";
        return 65;
    }

    VM vm(std::cout);
    auto result = vm.run(chunk);
    return result == InterpretResult::Ok ? 0 : 70;
}

static int run(const std::string& source, Interpreter& interpreter,std::uint32_t module=modules::no_module) {
    Lexer lexer(source);
    auto tokens = lexer.tokenize();

    const auto source_dir=interpreter.has_source_dir()?interpreter.current_source_dir():std::string{};
    Parser parser(std::move(tokens),module,source_dir,source_dir);
    auto statements = parser.parse();

    if (parser.has_error()) {
        for (const auto& err : parser.errors()) {
            std::cerr << err << "\n";
        }
        return 65;
    }

    try {
        interpreter.interpret(statements);
    } catch (const RuntimeError& error) {
        std::cerr << "[line " << error.token().line << ", col "
                  << error.token().column << "] Runtime Error: "
                  << error.what() << "\n";
        for (auto it = error.stack_trace().rbegin(); it != error.stack_trace().rend(); ++it) {
            std::cerr << "    at " << it->function_name << " (line " << it->line << ", col " << it->column << ")\n";
        }
        return 70;
    }

    return 0;
}

static int run_file(const std::string& path, bool use_vm = false, bool disasm = false) {
    const auto extension=std::filesystem::path(path).extension();
    if(extension==".rvb"){
        if(use_vm||disasm){std::cerr<<"Error: .rvb is an interpreted source bundle, not bytecode.\n";return 1;}
        try{
            auto bundle=std::make_shared<const modules::SourceBundle>(modules::load_portable_bundle(path));
            Interpreter interpreter;interpreter.set_source_bundle(bundle);
            return run(bundle->modules.front().source,interpreter,0);
        }catch(const std::exception& error){std::cerr<<"Error: "<<error.what()<<"\n";return 1;}
    }
    if(extension==".rvc"){
        Chunk chunk;std::string error;
        if(!BytecodeSerializer::load_from_file(path,chunk,LegacyBytecodeDialect::Reject,&error)){
            std::cerr<<"Error: "<<error<<"\n";return 1;
        }
        const auto verified=BytecodeVerifier::verify(chunk);
        if(!verified.is_valid){std::cerr<<"Bytecode verification error: "<<verified.error_message<<"\n";return 70;}
        if(disasm){chunk.disassemble(std::cout,path);return 0;}
        VM vm(std::cout);return vm.run(chunk)==InterpretResult::Ok?0:70;
    }
    std::ifstream file(path);
    if (!file.is_open()) {
        std::cerr << "Error: Could not open file '" << path << "'\n";
        return 1;
    }

    std::ostringstream ss;
    ss << file.rdbuf();

    if (disasm) {
        return run_disasm(ss.str(), path);
    }
    if (use_vm) {
        return run_vm(ss.str());
    }

    Interpreter interpreter;
    interpreter.push_source_file(path);
    return run(ss.str(), interpreter);
}

// The test launcher runs every test source in a fresh process and
// checks the shared stdlib testing counters even when case failures are caught.
static int run_test_file(const std::string& path){
    std::ifstream file(path,std::ios::binary);
    if(!file){std::cerr<<"Cannot open test file: "<<path<<"\n";return 1;}
    std::ostringstream ss;ss<<file.rdbuf();
    if(file.bad()){std::cerr<<"Cannot read test file: "<<path<<"\n";return 1;}
    Interpreter interpreter;interpreter.push_source_file(path);
    const int result=run(ss.str(),interpreter);
    if(result!=0)return result;
    const auto failed=interpreter.globals()->find_local("_test_failed_count");
    if(failed){
        if(!failed->is_number()||!std::isfinite(failed->as_number())||failed->as_number()<0||
           std::floor(failed->as_number())!=failed->as_number()){
            std::cerr<<"Invalid testing failure counter.\n";return 1;
        }
        if(failed->as_number()>0){
            std::cerr<<"Testing framework recorded "<<failed->as_number()<<" failure(s).\n";return 1;
        }
    }
    return 0;
}

static int run_tests(int argc,char* argv[]){
    namespace fs=std::filesystem;
    // Explicit escape hatch for compiler contributors; arguments are passed
    // directly, no shell and no encoded POSIX wait status.
    if(argc>=3&&std::string(argv[2])=="--ctest"){
        std::vector<std::string> args;
        if(argc==3)args={"--test-dir","build","--output-on-failure"};
        else for(int i=3;i<argc;++i)args.emplace_back(argv[i]);
        return platform::run_process("ctest",args);
    }
    if(argc==4&&std::string(argv[2])=="--single")return run_test_file(argv[3]);
    const auto usage=[](std::ostream& out){
        out<<"Usage: raven test [file.rvn|directory] [--list] [--filter text] [--fail-fast]\n"
           <<"       raven test --ctest [arguments]   Run the native compiler CTest suite.\n"
           <<"Filter matches a literal substring of the selected relative test path.\n";
    };
    if(argc==3&&std::string(argv[2])=="--help"){usage(std::cout);return 0;}
    std::string path,filter;
    bool explicit_path=false,listing=false,fail_fast=false,options=true;
    for(int i=2;i<argc;++i){
        const std::string arg=argv[i];
        if(options&&arg=="--"){options=false;continue;}
        if(options&&arg=="--list"&&!listing){listing=true;continue;}
        if(options&&arg=="--fail-fast"&&!fail_fast){fail_fast=true;continue;}
        if(options&&arg=="--filter"&&filter.empty()&&i+1<argc){
            filter=argv[++i];
            if(!filter.empty())continue;
        }
        if((options&&arg.starts_with("-"))||explicit_path||arg.empty()){
            usage(std::cerr);return 1;
        }
        explicit_path=true;path=arg;
    }
    if(listing&&fail_fast){usage(std::cerr);return 1;}
    const fs::path root=explicit_path?fs::path(path):fs::path("tests");
    std::vector<fs::path> files;std::error_code ec;
    const auto status=fs::symlink_status(root,ec);
    if(ec&&status.type()!=fs::file_type::not_found){std::cerr<<"Cannot inspect test path.\n";return 1;}
    if(fs::is_regular_file(status)){
        if(root.extension()!=".rvn"){std::cerr<<"Test file must have .rvn extension.\n";return 1;}
        files.push_back(root);
    }else if(fs::is_directory(status)){
        fs::recursive_directory_iterator it(root,ec),end;std::size_t visited=0;
        if(ec){std::cerr<<"Cannot enumerate test directory.\n";return 1;}
        while(it!=end){
            if(++visited>100000||it.depth()>64){std::cerr<<"Test directory exceeds discovery limits.\n";return 1;}
            const auto st=it->symlink_status(ec);
            if(ec){std::cerr<<"Cannot inspect test entry.\n";return 1;}
            if(fs::is_symlink(st))it.disable_recursion_pending();
            else if(fs::is_regular_file(st)){
                const auto name=it->path().filename().string();
                if(name.ends_with("_test.rvn")||(name.starts_with("test_")&&name.ends_with(".rvn"))){
                    if(files.size()==4096){std::cerr<<"Too many test files.\n";return 1;}files.push_back(it->path());
                }
            }
            it.increment(ec);
            if(ec){std::cerr<<"Cannot enumerate test directory.\n";return 1;}
        }
    }else if(explicit_path){std::cerr<<"Test path must be a regular file or directory.\n";return 1;}
    if(files.empty()){
        if(argc==2&&fs::is_regular_file("build/CTestTestfile.cmake"))
            return platform::run_process("ctest",{"--test-dir","build","--output-on-failure"});
        std::cerr<<"No Raven test files found. Use *_test.rvn or test_*.rvn.\n";return 1;
    }
    std::sort(files.begin(),files.end());
    if(!filter.empty()){
        const bool directory=fs::is_directory(status);
        const auto absent=[&](const fs::path& file){
            const auto name=(directory?file.lexically_relative(root):file.filename()).generic_string();
            return name.find(filter)==std::string::npos;
        };
        files.erase(std::remove_if(files.begin(),files.end(),absent),files.end());
        if(files.empty()){std::cerr<<"No Raven test files matched the filter.\n";return 1;}
    }
    if(listing){
        for(const auto& file:files)std::cout<<file.generic_string()<<"\n";
        std::cout<<files.size()<<" file(s) selected.\n";return 0;
    }
    const auto executable=platform::fs_executable_path();
    if(executable.empty()){std::cerr<<"Cannot locate Raven test subprocess.\n";return 1;}
    std::size_t passed=0,executed=0;
    for(const auto& file:files){
        std::cout<<"[TEST] "<<file.generic_string()<<"\n"<<std::flush;
        const int result=platform::run_process(executable,{"test","--single",file.string()});
        ++executed;
        if(result==0){++passed;std::cout<<"[PASS] ";}
        else std::cout<<"[FAIL "<<result<<"] ";
        std::cout<<file.generic_string()<<"\n"<<std::flush;
        if(result!=0&&fail_fast)break;
    }
    std::cout<<passed<<" file(s) passed, "<<executed-passed<<" file(s) failed.\n";
    if(executed<files.size())std::cout<<files.size()-executed<<" file(s) skipped.\n";
    return passed==files.size()?0:1;
}

static int run_doctor(int argc,char* argv[]){
    namespace fs=std::filesystem;
    if(argc>3||(argc==3&&std::string(argv[2])!="--json")){
        std::cerr<<"Usage: raven doctor [--json]\n";return 64;
    }
    const bool machine=argc==3;
    const auto regular=[](const fs::path& p){std::error_code ec;return !p.empty()&&fs::is_regular_file(p,ec)&&!ec;};
    const auto executable=[&](const fs::path& p){
        if(!regular(p))return false;
#ifndef _WIN32
        std::error_code ec;const auto permission=fs::status(p,ec).permissions();
        return !ec&&(permission&(fs::perms::owner_exec|fs::perms::group_exec|fs::perms::others_exec))!=fs::perms::none;
#else
        return true;
#endif
    };
    const auto find_program=[&](const std::string& name){
        fs::path path(name);
        if(name.empty())return false;
        if(path.has_parent_path()||path.has_root_path())return executable(path);
#ifdef _WIN32
        constexpr char delimiter=';';
#else
        constexpr char delimiter=':';
#endif
        const char* env=std::getenv("PATH");if(!env)return false;
        const std::string paths(env);std::size_t start=0;
        for(;;){
            const auto end=paths.find(delimiter,start);
            auto entry=paths.substr(start,end==std::string::npos?end:end-start);
#ifdef _WIN32
            if(entry.size()>1&&entry.front()=='"'&&entry.back()=='"')entry=entry.substr(1,entry.size()-2);
#endif
            if(!entry.empty()){
                const auto candidate=fs::path(entry)/path;
                if(executable(candidate))return true;
#ifdef _WIN32
                if(path.extension().empty()&&executable(candidate.string()+".exe"))return true;
#endif
            }
            if(end==std::string::npos)break;
            start=end+1;
        }
        return false;
    };
    const auto host=native::NativeCompiler::find_host_compiler();
    const auto library=native::NativeCompiler::find_raven_lib();
    const auto headers=native::NativeCompiler::find_raven_include_dir();
    std::error_code ec;
    auto cwd=fs::current_path(ec);if(ec)cwd.clear();
    std::string stdlib;
    try{stdlib=modules::resolve_import("stdlib/strings",cwd,cwd).string();}catch(const std::exception&){}
    const auto optional=[](auto probe){try{return probe();}catch(const std::exception&){return false;}};
    const std::vector<std::pair<std::string,Value>> fields{
        {"version",Value(RAVEN_PROJECT_VERSION)},
        {"bytecode_version",Value(static_cast<double>(BytecodeSerializer::VERSION))},
        {"os",Value(platform::os_name())},{"architecture",Value(platform::os_arch())},
        {"logical_cpus",Value(platform::cpu_cores())},{"executable",Value(platform::fs_executable_path())},
        {"stdlib_resolution",Value(stdlib)},{"host_compiler",Value(host)},
        {"host_compiler_candidate",Value(find_program(host))},
        {"native_library_candidate",Value(regular(library))},
        {"native_headers_candidate",Value(!headers.empty()&&regular(fs::path(headers)/"raven"/"value.hpp"))},
        {"sdl2_window_api",Value(optional([]{return graphics::window_available();}))},
        {"sdl2_gamepad_api",Value(optional([]{return graphics::gamepads_available();}))},
        {"font_api",Value(optional([]{return graphics::font::available();}))},
        {"text_shaping_api",Value(optional([]{return graphics::font::shaping_available();}))},
        {"audio_api",Value(optional([]{return audio::device_available();}))},
#ifdef RAVEN_LLVM_JIT
        {"llvm_jit_build",Value(true)}
#else
        {"llvm_jit_build",Value(false)}
#endif
    };
    if(machine){
        std::cout<<"{";
        for(std::size_t i=0;i<fields.size();++i){
            if(i)std::cout<<",";
            std::cout<<json::encode(Value(fields[i].first))<<":"<<json::encode(fields[i].second);
        }
        std::cout<<"}\n";
    }else{
        std::cout<<"Raven environment diagnostics (candidate/API availability, not execution or hardware tests)\n";
        for(const auto& [key,value]:fields)std::cout<<key<<": "<<value.to_string()<<"\n";
    }
    return std::cout?0:1;
}

static int run_benchmark(int argc,char* argv[]){
    const auto usage=[]{
        std::cerr<<"Usage: raven bench <file.rvn> [--runs N] [--warmup N] [--verify-output] [--json]\n";
        return 64;
    };
    int runs=1,warmups=0;bool explicit_runs=false,explicit_warmups=false,verify=false,machine=false,options=true;
    std::string path;
    const auto number=[](std::string_view text,int lo,int hi,int& out){
        int value=0;
        auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
        if(parsed.ec!=std::errc{}||parsed.ptr!=text.data()+text.size()||value<lo||value>hi)return false;
        out=value;return true;
    };
    for(int i=2;i<argc;++i){
        const std::string arg=argv[i];
        if(options&&arg=="--"){options=false;continue;}
        if(options&&arg=="--runs"&&!explicit_runs){
            if(i+1==argc||!number(argv[++i],1,100,runs))return usage();
            explicit_runs=true;continue;
        }
        if(options&&arg=="--warmup"&&!explicit_warmups){
            if(i+1==argc||!number(argv[++i],0,20,warmups))return usage();
            explicit_warmups=true;continue;
        }
        if(options&&arg=="--verify-output"&&!verify){verify=true;continue;}
        if(options&&arg=="--json"&&!machine){machine=true;continue;}
        if(!path.empty()||arg.empty()||(options&&arg.front()=='-'))return usage();
        path=arg;
    }
    if(path.empty()||(verify&&runs<2))return usage();
    namespace fs=std::filesystem;
    std::error_code ec;
    if(fs::path(path).extension()!=".rvn"||!fs::is_regular_file(path,ec)||ec){
        std::cerr<<"Benchmark requires a readable .rvn source file.\n";return 1;
    }
    const auto executable=platform::fs_executable_path();
    platform::TemporaryDirectory temporary;
    if(executable.empty()||temporary.path().empty()){std::cerr<<"Cannot create benchmark execution workspace.\n";return 1;}
    const auto capture=temporary.path()/"stdout.bin";
    constexpr std::uint64_t max_output=16u*1024u*1024u;
    if(!machine)std::cout<<"Benchmarking "<<path<<" (fresh interpreter process; "<<runs<<" run(s), "<<warmups<<" warmup(s))\n"<<std::flush;
    std::vector<double> samples;samples.reserve(runs);
    std::string reference;
    for(int i=0;i<warmups+runs;++i){
        const auto start=std::chrono::steady_clock::now();
        const int result=platform::run_process(executable,{"run",path},capture.string());
        const auto elapsed=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        if(result!=0)return result;
        ec.clear();const auto size=fs::file_size(capture,ec);
        if(ec||size>max_output){std::cerr<<"Benchmark output missing or exceeds 16 MiB per run.\n";return 1;}
        if(i<warmups)continue;
        std::ifstream output(capture,std::ios::binary);
        if(!output){std::cerr<<"Cannot read benchmark output.\n";return 1;}
        std::string bytes(static_cast<std::size_t>(size),'\0');
        output.read(bytes.data(),static_cast<std::streamsize>(bytes.size()));
        if(output.gcount()!=static_cast<std::streamsize>(bytes.size())||output.bad()){
            std::cerr<<"Cannot read complete benchmark output.\n";return 1;
        }
        if(samples.empty())reference=std::move(bytes);
        else if(verify&&bytes!=reference){
            std::cerr<<"Benchmark output differed on measured run "<<(samples.size()+1)<<".\n";return 1;
        }
        samples.push_back(elapsed);
    }
    std::sort(samples.begin(),samples.end());
    const auto n=samples.size();
    const auto median=n%2?samples[n/2]:(samples[n/2-1]+samples[n/2])/2;
    if(machine){
        std::cout<<"{\"engine\":\"interpreter-process\",\"runs\":"<<runs<<",\"warmup\":"<<warmups
                 <<",\"min_ms\":"<<json::encode(Value(samples.front()))<<",\"median_ms\":"<<json::encode(Value(median))
                 <<",\"max_ms\":"<<json::encode(Value(samples.back()))<<",\"output_verified\":"<<(verify?"true":"false")
                 <<",\"output_bytes\":"<<reference.size()<<"}\n";
    }else{
        std::cout.write(reference.data(),static_cast<std::streamsize>(reference.size()));
        std::cout<<"\n[Benchmark Result] Elapsed Time: "<<median<<" ms (median; min "<<samples.front()
                 <<" ms, max "<<samples.back()<<" ms; "<<n<<" run(s))\n";
        if(verify)std::cout<<"Exact output matched across all measured runs.\n";
    }
    return std::cout?0:1;
}

static void run_prompt() {
    std::cout << "🐦 Raven " RAVEN_PROJECT_VERSION " Interactive Shell (AninextCrew)\n";
    std::cout << "   Type .help for commands, .quit to exit\n\n";

    Interpreter interpreter;
    std::string line;
    std::string accumulated;
    int brace_depth = 0;

    while (true) {
        std::string prompt = (accumulated.empty()) ? "raven> " : "   ... ";
        std::cout << prompt;
        std::cout.flush();

        if (!std::getline(std::cin, line)) {
            std::cout << "\n";
            break;
        }

        if (accumulated.empty()) {
            std::string trimmed = line;
            while (!trimmed.empty() && (trimmed.front() == ' ' || trimmed.front() == '\t')) trimmed.erase(0, 1);
            while (!trimmed.empty() && (trimmed.back() == ' ' || trimmed.back() == '\t')) trimmed.pop_back();

            if (trimmed == ".quit" || trimmed == ".exit" || trimmed == "exit" || trimmed == "quit") {
                std::cout << "Goodbye! 🐦\n";
                break;
            }
            if (trimmed == ".help") {
                std::cout << "Raven REPL Commands:\n"
                          << "  .help              Show this help\n"
                          << "  .quit / .exit      Exit the REPL\n"
                          << "  .load <file>       Load and execute a .rvn file\n"
                          << "  .env [file]        Load environment variables from .env file\n"
                          << "  .clear             Clear the screen\n"
                          << "  .version           Show Raven version\n\n"
                          << "Keyboard shortcuts:\n"
                          << "  Ctrl+C             Interrupt current input\n"
                          << "  Ctrl+D             Exit REPL\n\n"
                          << "Examples:\n"
                          << "  let x = 42;\n"
                          << "  fn add(a, b = 10) { return a + b; }\n"
                          << "  add(3);\n";
                continue;
            }
            if (trimmed == ".clear") {
                std::cout << "\033[2J\033[H";
                continue;
            }
            if (trimmed == ".version") {
                std::cout << "Raven " RAVEN_PROJECT_VERSION " (AninextCrew, Corvus Engine)\n";
                continue;
            }
            if (trimmed.rfind(".load ", 0) == 0) {
                std::string path = trimmed.substr(6);
                while (!path.empty() && path.front() == ' ') path.erase(0, 1);
                std::ifstream f(path);
                if (!f.is_open()) {
                    std::cerr << "Error: Could not open '" << path << "'\n";
                } else {
                    std::ostringstream ss;
                    ss << f.rdbuf();
                    run(ss.str(), interpreter);
                }
                continue;
            }
            if (trimmed == ".env" || trimmed.rfind(".env ", 0) == 0) {
                std::string path = ".env";
                if (trimmed.size() > 4) {
                    path = trimmed.substr(5);
                    while (!path.empty() && path.front() == ' ') path.erase(0, 1);
                    if (path.empty()) path = ".env";
                }
                auto loaded = raven::platform::load_env_file(path, true);
                if (loaded.empty()) {
                    std::cout << "⚠ No environment variables loaded from '" << path << "'\n";
                } else {
                    std::cout << "✓ Loaded " << loaded.size() << " environment variables from " << path << "\n";
                }
                continue;
            }
        }

        accumulated += line + "\n";

        for (char ch : line) {
            if (ch == '{' || ch == '(' || ch == '[') { brace_depth++; }
            else if (ch == '}' || ch == ')' || ch == ']') { brace_depth = std::max(0, brace_depth - 1); }
        }

        if (brace_depth > 0) continue;

        std::string code = accumulated;
        accumulated.clear();
        brace_depth = 0;

        if (code.find_first_not_of(" \t\n\r") == std::string::npos) continue;

        std::string test_code = code;
        while (!test_code.empty() && (test_code.back() == '\n' || test_code.back() == '\r' || test_code.back() == ' ' || test_code.back() == '\t')) {
            test_code.pop_back();
        }
        if (!test_code.empty() && test_code.back() != ';' && test_code.back() != '}') {
            code = test_code + ";\n";
        }

        Lexer lexer(code);
        auto tokens = lexer.tokenize();
        Parser parser(tokens);
        auto stmts = parser.parse();

        if (parser.has_error()) {
            for (const auto& err : parser.errors()) {
                std::cerr << err << "\n";
            }
            continue;
        }

        try {
            if (stmts.size() == 1) {
                auto* expr_stmt = dynamic_cast<ExpressionStmt*>(stmts[0].get());
                if (expr_stmt) {
                    Value result = interpreter.evaluate(*expr_stmt->expression);
                    if (!result.is_nil()) {
                        std::cout << "=> " << result.to_string() << "\n";
                    }
                    continue;
                }
            }
            interpreter.interpret(stmts);
        } catch (const RuntimeError& error) {
            std::cerr << "[line " << error.token().line << "] Error: " << error.what() << "\n";
            for (auto it = error.stack_trace().rbegin(); it != error.stack_trace().rend(); ++it) {
                std::cerr << "    at " << it->function_name << " (line " << it->line << ")\n";
            }
        } catch (const std::exception& e) {
            std::cerr << "Error: " << e.what() << "\n";
        }
    }
}

} // namespace raven

int main(int argc, char* argv[]) {
#ifndef _WIN32
    std::signal(SIGPIPE, SIG_IGN);
#endif
    std::string env_file_path;
    bool load_default_env = false;
    std::vector<char*> filtered_argv;
    filtered_argv.push_back(argv[0]);

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if ((arg == "-o" || arg == "-e" || arg == "-c" ||
             arg == "--vm" || arg == "--disasm" ||
             arg == "-b" || arg == "--break") &&
            i + 1 < argc) {
            filtered_argv.push_back(argv[i]);
            filtered_argv.push_back(argv[++i]);
        } else if (arg == "--env") {
            load_default_env = true;
        } else if (arg.rfind("--env-file=", 0) == 0) {
            env_file_path = arg.substr(11);
            if (env_file_path.empty()) {
                std::cerr << "Error: --env-file requires a nonempty path.\n";
                return 2;
            }
        } else if (arg == "--env-file") {
            if (i + 1 >= argc || std::string(argv[i + 1]).empty() ||
                std::string(argv[i + 1]).starts_with("-")) {
                std::cerr << "Error: --env-file requires a nonempty path.\n";
                return 2;
            }
            env_file_path = argv[++i];
        } else {
            filtered_argv.push_back(argv[i]);
        }
    }

    if (!env_file_path.empty()) {
        raven::platform::load_env_file(env_file_path, true);
    } else if (load_default_env) {
        auto found = raven::platform::find_env_file(std::filesystem::current_path().string());
        if (found) {
            raven::platform::load_env_file(*found, true);
        }
    }

    argc = static_cast<int>(filtered_argv.size());
    argv = filtered_argv.data();

    if (argc > 1) {
        std::string first_arg = argv[1];

        if (first_arg == "--help" || first_arg == "-h") {
            std::cout << "Raven Programming Language (C++20)\n\n"
                      << "Usage: raven [command|options] [arguments]\n\n"
                      << "Commands:\n"
                      << "  build <file> [-o bin]   Compile to standalone; --bundle creates portable interpreted .rvb\n"
                      << "  init [name]             Initialize a new Raven project with raven.json\n"
                      << "  run <file>              Execute source (.rvn), bytecode (.rvc) or source bundle (.rvb)\n"
                      << "  fmt [-w|--check] <file.rvn>  Indent Raven source safely\n"
                      << "  vet [--strict] <file.rvn>  Static lint (strict fails on warnings)\n"
                      << "  check <file.rvn>         Parse and check known literal types without running\n"
                      << "  doc <file.rvn>          Generate Markdown documentation (like godoc)\n"
                      << "  bench <file.rvn>        Benchmark interpreter time; --runs, --warmup, --verify-output, --json\n"
                      << "  lsp                     Start the Language Server Protocol (LSP) server\n"
                      << "  doctor [--json]         Inspect local runtime and optional API availability\n"
                      << "  test [file|dir]         Run Raven test sources; --ctest runs compiler tests\n"
                      << "  pkg, pip                Package manager (search, install, uninstall, update, list)\n"
                      << "  upgrade, self-update    Automatically update Raven to the latest version\n\n"
                      << "Options:\n"
                      << "  -e, -c <code>           Execute inline Raven code\n"
                      << "  --vm <file.rvn|.rvc>    Execute using the Raven Bytecode Virtual Machine (Corvus)\n"
                      << "  --disasm <file.rvn>     Compile and display the Bytecode disassembly\n"
                      << "  --env                   Automatically load .env from current directory or parent\n"
                      << "  --env-file <path>       Load environment variables from specified file\n"
                      << "  --version, -v           Print Raven version\n"
                      << "  --help, -h              Show this help message\n";
            return 0;
        }

        if (first_arg == "build" && argc > 2) {
            std::string input_file;
            std::string output_file;
            bool native = true;
            bool emit_c = false;
            bool bundle = false,bytecode_explicit=false,native_explicit=false,optimize=false;

            for (int i = 2; i < argc; ++i) {
                std::string arg = argv[i];
                if (arg == "-o" && i + 1 < argc) {
                    output_file = argv[++i];
                } else if (arg == "-o") {
                    std::cerr<<"Error: -o requires an output path.\n";return 1;
                } else if (arg == "-O" || arg == "--optimize") {
                    optimize=true;
                } else if (arg == "--bytecode") {
                    native = false;bytecode_explicit=true;
                } else if (arg == "--bundle") {
                    bundle=true;
                } else if (arg == "--emit-c" || arg == "--emit-cpp") {
                    emit_c = true;
                } else if (arg == "--native" || arg == "--standalone") {
                    native = true;native_explicit=true;
                } else if (!arg.empty() && arg[0] != '-') {
                    if(!input_file.empty()){std::cerr<<"Error: expected one input source.\n";return 1;}
                    input_file = arg;
                } else {
                    std::cerr<<"Unknown build option: "<<arg<<"\n";return 1;
                }
            }

            if((bundle&&(emit_c||bytecode_explicit||native_explicit||optimize))||
               (native_explicit&&bytecode_explicit)||(emit_c&&(bytecode_explicit||native_explicit))){
                std::cerr<<"Conflicting build output modes.\n";return 1;
            }
            if (input_file.empty()) {
                std::cerr << "Error: No input file specified for 'raven build'.\n";
                return 1;
            }

            if (output_file.empty()) {
                auto output = std::filesystem::path(input_file);
                if (bundle) output.replace_extension(".rvb");
                else if (emit_c) output.replace_extension(".cpp");
                else if (!native) output.replace_extension(".rvc");
#ifdef _WIN32
                else output.replace_extension(".exe");
#else
                else if (output.has_extension()) output.replace_extension();
                else output += ".bin";
#endif
                output_file = output.string();
            }

            if(raven::platform::same_existing_file(raven::platform::fs_executable_path(),output_file)){
                std::cerr<<"Error: output would overwrite the Raven launcher.\n";return 1;
            }
#ifdef _WIN32
            const std::string compiler_name = "ravenc.exe";
#else
            const std::string compiler_name = "ravenc";
#endif
            std::string ravenc_bin = compiler_name;
            std::vector<std::filesystem::path> candidates;
            const std::string self_dir = raven::platform::fs_executable_dir();
            if (!self_dir.empty()) {
                candidates.push_back(std::filesystem::path(self_dir) / compiler_name);
                candidates.push_back(std::filesystem::path(self_dir) / "build" / compiler_name);
                candidates.push_back(std::filesystem::path(self_dir) / "build" / "Release" / compiler_name);
            }
            candidates.push_back(std::filesystem::current_path() / compiler_name);
            candidates.push_back(std::filesystem::current_path() / "build" / compiler_name);
            candidates.push_back(std::filesystem::current_path() / "build" / "Release" / compiler_name);

            for (const auto& candidate : candidates) {
                if (std::filesystem::is_regular_file(candidate)) {
                    ravenc_bin = candidate.string();
                    break;
                }
            }

            std::vector<std::string> args;
            if (bundle) args.push_back("--bundle");
            else if (emit_c) args.push_back("--emit-c");
            else if (native) args.push_back("--native");
            if(optimize)args.push_back("--optimize");
            args.insert(args.end(), {input_file, "-o", output_file});
            return raven::platform::run_process(ravenc_bin, args);
        }

        if (first_arg == "lsp") {
#ifdef _WIN32
            // JSON-RPC/debug frames count raw bytes and use explicit CRLF.
            if(_setmode(_fileno(stdin),_O_BINARY)==-1||_setmode(_fileno(stdout),_O_BINARY)==-1){
                std::cerr<<"Error: Could not set binary protocol streams\n";return 1;
            }
#endif
            raven::LanguageServer::run(std::cin, std::cout);
            return 0;
        }

        if (first_arg == "dap") {
#ifdef _WIN32
            // JSON-RPC/debug frames count raw bytes and use explicit CRLF.
            if(_setmode(_fileno(stdin),_O_BINARY)==-1||_setmode(_fileno(stdout),_O_BINARY)==-1){
                std::cerr<<"Error: Could not set binary protocol streams\n";return 1;
            }
#endif
            std::string path = (argc > 2) ? argv[2] : "";
            raven::run_dap_server(path, std::cin, std::cout);
            return 0;
        }

        if(first_arg=="init"){
            if(argc>3|| (argc==3&&std::string(argv[2])=="--help")){
                std::cout<<"Usage: raven init [project-directory]\n";return argc>3?64:0;
            }
            const auto root=argc==3?std::filesystem::path(argv[2]):std::filesystem::path(".");
            auto name=argc==3?root.lexically_normal().filename().string():std::string("raven_app");
            if(name.empty()||name==".")name=std::filesystem::absolute(root).lexically_normal().parent_path().filename().string();
            if(name.empty()||name=="."||name=="..")name="raven_app";
            if(!raven::packages::PackageManager::init_project(root.string(),name)){
                std::cerr<<"Could not initialize project (existing files, directory or write failure). Existing files were not overwritten.\n";
                return 1;
            }
            std::cout<<"Initialized Raven project at "<<root.string()<<"\n"
                     <<"Run from the project directory: raven run src/main.rvn; raven test\n";
            return 0;
        }

        if (first_arg == "fmt") {
            std::string path;bool in_place=false,check=false,options=true;
            for(int i=2;i<argc;++i){
                const std::string arg=argv[i];
                if(options&&arg=="--"){options=false;continue;}
                if(options&&arg=="-w"&&!in_place){in_place=true;continue;}
                if(options&&arg=="--check"&&!check){check=true;continue;}
                if(path.empty()&&(!options||arg.empty()||arg[0]!='-')){path=arg;continue;}
                std::cerr<<"Usage: raven fmt [-w|--check] <file.rvn>\n";return 64;
            }
            if(path.empty()||(in_place&&check)){
                std::cerr<<"Usage: raven fmt [-w|--check] <file.rvn>\n";return 64;
            }
            std::ifstream file(path,std::ios::binary);
            if(!file){std::cerr<<"Error: Could not open file: "<<path<<"\n";return 1;}
            std::stringstream buf;buf<<file.rdbuf();
            if(file.bad()||buf.bad()){std::cerr<<"Error: Could not read file: "<<path<<"\n";return 1;}
            file.close();const auto source=buf.str();const auto formatted=raven::Formatter::format(source);
            if(check){if(formatted!=source){std::cerr<<"Needs formatting: "<<path<<"\n";return 1;}return 0;}
            if(in_place){
                if(formatted!=source){
                    std::error_code ec;const auto st=std::filesystem::symlink_status(path,ec);
                    if(ec||!std::filesystem::is_regular_file(st)||std::filesystem::hard_link_count(path,ec)!=1||ec){
                        std::cerr<<"Error: in-place formatting requires a regular, single-link file.\n";return 1;
                    }
                    raven::platform::ArtifactTransaction artifact(path);
                    if(!artifact){std::cerr<<"Error: Could not stage formatted file: "<<path<<"\n";return 1;}
                    std::ofstream out(artifact.file(),std::ios::binary);
                    if(!out){std::cerr<<"Error: Could not write staged file: "<<path<<"\n";return 1;}
                    out.write(formatted.data(),static_cast<std::streamsize>(formatted.size()));out.close();
                    if(!out){std::cerr<<"Error: Could not finish formatted file: "<<path<<"\n";return 1;}
                    std::filesystem::permissions(artifact.file(),st.permissions(),std::filesystem::perm_options::replace,ec);
                    if(ec||!artifact.commit(true)){std::cerr<<"Error: Could not publish formatted file: "<<path<<"\n";return 1;}
                }
                std::cout<<"Formatted "<<path<<"\n";
            }else{
#ifdef _WIN32
                // The formatter retains input line endings. Avoid double CR
                // translation when writing preserved CRLF to redirected stdout.
                if(_setmode(_fileno(stdout),_O_BINARY)==-1){std::cerr<<"Error: Could not set binary stdout\n";return 1;}
#endif
                std::cout.write(formatted.data(),static_cast<std::streamsize>(formatted.size()));
                if(!std::cout)return 1;
            }
            return 0;
        }

        if (first_arg == "vet" || first_arg == "lint" || first_arg == "check") {
            bool strict=false,options=true,imports=false;std::string path;
            const auto usage=[&]{std::cerr<<"Usage: raven "<<first_arg<<" [--strict] [--imports] <file.rvn>\n";};
            for(int i=2;i<argc;++i){
                const std::string arg=argv[i];
                if(options&&arg=="--"){options=false;continue;}
                if(options&&arg=="--strict"&&!strict){strict=true;continue;}
                if(options&&arg=="--imports"&&!imports){imports=true;continue;}
                if(path.empty()&&(!options||arg.empty()||arg[0]!='-')){path=arg;continue;}
                usage();return 64;
            }
            if(path.empty()){usage();return 64;}
            bool failed=false;std::size_t issue_count=0;
            auto lint=[&](std::string_view source,const std::string& name){
                raven::Lexer lexer{std::string(source)};raven::Parser parser(lexer.tokenize());auto statements=parser.parse();
                if(parser.has_error()){
                    for(const auto& err:parser.errors())std::cerr<<name<<": "<<err<<"\n";
                    return 65;
                }
                raven::Linter linter;const auto issues=linter.analyze(statements);issue_count+=issues.size();
                for(const auto& issue:issues){
                    if(issue.severity==raven::LintSeverity::Error||(strict&&issue.severity==raven::LintSeverity::Warning))failed=true;
                    if(imports)std::cout<<name<<": ";
                    std::cout<<issue.to_string()<<"\n";
                }
                return 0;
            };
            if(imports){
                try{
                    std::vector<std::filesystem::path> paths;
                    const auto bundle=raven::modules::collect_source_bundle(path,paths);
                    for(std::size_t i=0;i<bundle.modules.size();++i){
                        const int code=lint(bundle.modules[i].source,paths[i].string());if(code)return code;
                    }
                    std::cout<<"Checked "<<bundle.modules.size()<<" source module(s), "<<issue_count<<" lint issue(s).\n";
                }catch(const std::exception& e){std::cerr<<"Error: "<<e.what()<<"\n";return 1;}
            }else{
                std::ifstream file(path,std::ios::binary);
                if(!file){std::cerr<<"Error: Could not open file: "<<path<<"\n";return 1;}
                std::stringstream buf;buf<<file.rdbuf();
                if(file.bad()||buf.bad()){std::cerr<<"Error: Could not read file: "<<path<<"\n";return 1;}
                const auto code=lint(buf.str(),path);if(code)return code;
                if(issue_count==0)std::cout<<"No lint issues found in "<<path<<".\n";
            }
            return failed?1:0;
        }

        if (first_arg == "doc") {
            if(argc!=3){std::cerr<<"Usage: raven doc <file.rvn>\n";return 64;}
            const std::string path=argv[2];
            std::ifstream file(path,std::ios::binary);
            if(!file){std::cerr<<"Error: Could not open file: "<<path<<"\n";return 1;}
            std::stringstream buf;buf<<file.rdbuf();
            if(file.bad()||buf.bad()){std::cerr<<"Error: Could not read file: "<<path<<"\n";return 1;}
            try{
                const auto items=raven::DocGenerator::extract(buf.str());
                std::cout<<raven::DocGenerator::to_markdown(path,items);
                return std::cout?0:1;
            }catch(const std::exception& error){
                std::cerr<<path<<": "<<error.what()<<"\n";return 65;
            }
        }

        if (first_arg == "bench") return raven::run_benchmark(argc,argv);

        if (first_arg == "doctor") return raven::run_doctor(argc,argv);

        if (first_arg == "--version" || first_arg == "-v") {
            std::cout << "Raven " RAVEN_PROJECT_VERSION " (AninextCrew, Corvus Engine, Dual AST/VM Toolchain)\n";
            return 0;
        }

        if ((first_arg == "-e" || first_arg == "-c") && argc > 2) {
            std::string code = argv[2];
            raven::Interpreter interpreter;
            return raven::run(code, interpreter);
        }

        if (first_arg == "run" && argc > 2) {
            return raven::run_file(argv[2]);
        }

        if (first_arg == "pkg" || first_arg == "pip") {
            std::string subcmd = (argc > 2) ? argv[2] : "help";
            if(subcmd=="list"){
                const auto names=raven::packages::PackageManager::list_installed();
                std::vector<raven::packages::LockedPackage> entries;
                if(std::filesystem::exists("raven.lock")&&!raven::packages::Lockfile::read_checked("raven.lock",entries)){
                    std::cerr<<"Invalid lockfile; installed versions could not be verified.\n";return 1;
                }
                for(const auto& name:names){
                    const auto p=std::find_if(entries.begin(),entries.end(),[&](const auto& e){return e.name==name;});
                    std::cout<<name;
                    if(p!=entries.end())std::cout<<" (locked "<<p->version<<", "<<p->hash<<")";
                    else std::cout<<" (not lock-managed)";
                    std::cout<<"\n";
                }
                if(names.empty())std::cout<<"No packages installed.\n";
                return 0;
            }

            if(subcmd=="verify"){
                if(argc!=3){std::cerr<<"Usage: raven pkg verify\n";return 1;}
                std::string report;const bool okay=raven::packages::PackageManager::verify_packages(report);
                std::cout<<report;return okay?0:1;
            }

            if(subcmd=="search"){
                std::string query=(argc>3)?argv[3]:"";
                std::cout<<"Bundled example catalog (not a live or verified registry):\n";
                const auto results=raven::packages::PackageManager::search_registry(query);
                for(const auto& pkg:results)std::cout<<"  "<<pkg.name<<" - "<<pkg.description<<"\n";
                if(results.empty())std::cout<<"No matching catalog entries.\n";
                return 0;
            }

            if (subcmd == "add") {
                if (argc < 4) {
                    std::cerr << "Usage: raven pkg add <package-name> [version]\n";
                    return 1;
                }
                std::string pkg_name = argv[3];
                std::string version = (argc > 4) ? argv[4] : "latest";

                std::cout << "📦 Adding dependency '" << pkg_name << "@" << version << "' to raven.json...\n";
                if (raven::packages::PackageManager::add_dependency(pkg_name, version, "raven.json")) {
                    std::cout << "✅ Successfully added '" << pkg_name << "' to raven.json\n"
                              << "   Install resolves an explicit source or matching lock entry.\n";
                    return 0;
                } else {
                    std::cerr << "❌ Failed to update raven.json manifest.\n";
                    return 1;
                }
            }

            if(subcmd=="info"){
                if(argc!=4){std::cerr<<"Usage: raven pkg info <package-name>\n";return 1;}
                const auto pkg=raven::packages::PackageManager::get_package_info(argv[3]);
                if(pkg.version.empty()){std::cerr<<"No matching bundled catalog entry.\n";return 1;}
                std::cout<<"Example catalog entry (unverified): "<<pkg.name<<" "<<pkg.version<<"\n"
                         <<pkg.description<<"\n";
                return 0;
            }

            if (subcmd == "publish") {
                std::cout << "🚀 Validating package metadata locally...\n";
                std::string msg;
                if (raven::packages::PackageManager::publish_package("raven.json", msg)) {
                    std::cout << "✅ " << msg << "\n";
                    return 0;
                } else {
                    std::cerr << "❌ " << msg << "\n";
                    return 1;
                }
            }

            if (subcmd == "init") {
                std::string pkg_name = (argc > 3) ? argv[3] : "my_package";
                if (!raven::packages::PackageManager::init_manifest(pkg_name)) {
                    std::cerr << "Could not create raven.json (already exists or write failed).\n";
                    return 1;
                }
                std::cout << "Created raven.json manifest for '" << pkg_name << "'\n";
                return 0;
            }

            if (subcmd == "install") {
                bool success=false;
                if(argc<=3){
                    success=raven::packages::PackageManager::install_from_manifest();
                }else if(argc<=5){
                    std::string target=argv[3];
                    std::string version=argc==5?argv[4]:"latest";
                    // Existing local paths (including '@') are literal. An
                    // optional suffix is supported for explicit HTTPS sources.
                    if(argc==4&&target.rfind("https://",0)==0){
                        auto at=target.rfind('@');
                        if(at!=std::string::npos&&at>target.find_last_of('/')){
                            version=target.substr(at+1);target.resize(at);
                        }
                    }
                    success=raven::packages::PackageManager::install_package(target,version);
                }
                if(!success){
                    std::cerr<<"Package installation failed. Supply an explicit local Git repository or HTTPS URL; use an existing lockfile for pinned manifest dependencies. Existing checkouts are not overwritten.\n";
                    return 1;
                }
                std::cout<<"Package checkout and exact commit lock verified.\n";
                return 0;
            }

            if(subcmd=="uninstall"||subcmd=="remove"){
                if(argc!=4){std::cerr<<"Usage: raven pkg uninstall <package-name>\n";return 1;}
                const std::string name=argv[3];
                if(!raven::packages::PackageManager::uninstall_package(name)){
                    std::cerr<<"Uninstall failed: a clean, managed checkout is required.\n";return 1;
                }
                if(std::filesystem::exists("raven.json")&&!raven::packages::PackageManager::remove_dependency(name)){
                    std::cerr<<"Checkout removed. Manifest entry absent or not changed; inspect raven.json.\n";
                }
                std::cout<<"Managed package checkout removed.\n";return 0;
            }

            if(subcmd=="update"||subcmd=="upgrade"){
                if(argc>4){std::cerr<<"Usage: raven pkg update [name]\n";return 1;}
                std::string message;
                const bool ok=raven::packages::PackageManager::update_packages(argc==4?argv[3]:"",message);
                (ok?std::cout:std::cerr)<<message<<'\n';return ok?0:1;
            }

            std::cout << "Raven Package Manager & Ecosystem Hub (raven pkg / pip):\n"
                      << "  raven pkg search [query]          Search bundled example catalog\n"
                      << "  raven pkg install <repo>     Install package (local Git repository or HTTPS URL)\n"
                      << "  raven pkg uninstall <name>        Remove package from project\n"
                      << "  raven pkg update [name]           Fast-forward HEAD-tracking packages\n"
                      << "  raven pkg add <name> [version]    Add dependency to raven.json\n"
                      << "  raven pkg info <name>             Display bundled example metadata\n"
                      << "  raven pkg publish                 Validate package metadata locally\n"
                      << "  raven pkg list                    List all installed packages\n"
                      << "  raven pkg verify                  Check local lock and checkout consistency\n";
            return 0;
        }

        if (first_arg == "debug" && argc > 2) {
            std::string path = argv[2];
            std::vector<size_t> initial_breakpoints;
            bool stop_on_entry = true;
            for (int i = 3; i < argc; ++i) {
                std::string arg = argv[i];
                if ((arg == "-b" || arg == "--break") && i + 1 < argc) {
                    try {
                        initial_breakpoints.push_back(std::stoul(argv[++i]));
                    } catch (...) {}
                } else if (arg == "--no-stop-on-entry") {
                    stop_on_entry = false;
                }
            }
            std::ifstream file(path);
            if (!file.is_open()) {
                std::cerr << "Error: Could not open file '" << path << "' for debugging.\n";
                return 1;
            }
            std::ostringstream ss;
            ss << file.rdbuf();
            raven::Debugger dbg(path, ss.str());
            for (size_t bp : initial_breakpoints) {
                dbg.add_breakpoint(bp);
            }
            dbg.set_stop_on_entry(stop_on_entry);
            return dbg.start_interactive();
        }

        if (first_arg == "test") return raven::run_tests(argc,argv);

        if (first_arg == "upgrade" || first_arg == "self-update") {
            std::cout << "🐦 Checking for Raven updates from GitHub...\n";
            std::cout << "Current version: Raven v" RAVEN_PROJECT_VERSION " (Corvus Engine)\n";
            std::string cmd = "curl -fsSL https://raw.githubusercontent.com/rs2big-boop/Raven/main/install.sh | bash";
            int ret = std::system(cmd.c_str());
            if (ret == 0) {
                std::cout << "✨ Raven has been successfully updated to the latest version!\n";
            } else {
                std::cerr << "❌ Update failed. Please run manually: curl -fsSL https://raw.githubusercontent.com/rs2big-boop/Raven/main/install.sh | bash\n";
            }
            return ret;
        }

        if (first_arg == "--disasm" && argc > 2) {
            return raven::run_file(argv[2], false, true);
        }

        if (first_arg == "--vm" && argc > 2) {
            return raven::run_file(argv[2], true, false);
        }

        return raven::run_file(first_arg);
    }

    raven::run_prompt();
    return 0;
}
