#include "raven/runtime/source_bundle.hpp"
#include <array>
#include <atomic>
#include <chrono>
#include <set>

#include <fstream>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include "raven/lexer.hpp"
#include "raven/parser.hpp"
#include "raven/platform/filesystem.hpp"

namespace raven::modules {
namespace fs=std::filesystem;
namespace {
[[noreturn]] void fail(const std::string& reason){throw std::runtime_error("source bundle: "+reason);}
void append(std::string& out,std::string_view text){
    if(text.size()>max_bundle_bytes-out.size())fail("payload exceeds 64 MiB");
    out.append(text);
}
void write_u32(std::string& out,std::uint32_t number){
    char bytes[4];
    for(unsigned i=0;i<4;++i)bytes[i]=static_cast<char>((number>>(i*8))&0xff);
    append(out,std::string_view(bytes,4));
}
void write_text(std::string& out,std::string_view text){
    if(text.size()>max_bundle_bytes)fail("source exceeds 64 MiB");
    write_u32(out,static_cast<std::uint32_t>(text.size()));append(out,text);
}
class Reader {
public:
    explicit Reader(std::string_view bytes):bytes_(bytes){
        if(bytes.size()>max_bundle_bytes)fail("payload exceeds 64 MiB");
    }
    std::uint32_t u32(){
        if(bytes_.size()-pos_<4)fail("truncated length");
        std::uint32_t value=0;
        for(unsigned i=0;i<4;++i)value|=std::uint32_t(static_cast<unsigned char>(bytes_[pos_++]))<<(8*i);
        return value;
    }
    std::string text(std::size_t limit=max_bundle_bytes){
        const auto n=u32();
        if(n>limit||n>bytes_.size()-pos_)fail("invalid source or import length");
        std::string value(bytes_.substr(pos_,n));pos_+=n;return value;
    }
    bool done() const {return pos_==bytes_.size();}
private:
    std::string_view bytes_;std::size_t pos_=0;
};
std::string read_source(const fs::path& path,std::size_t budget){
    std::ifstream input(path,std::ios::binary|std::ios::ate);
    if(!input)fail("cannot read module "+path.string());
    const auto end=input.tellg();
    if(end<0||static_cast<std::uint64_t>(end)>budget)fail("module data exceeds 64 MiB");
    std::string text(static_cast<std::size_t>(end),'\0');
    input.seekg(0);
    if(!input.read(text.data(),static_cast<std::streamsize>(text.size())))fail("cannot read module "+path.string());
    return text;
}
} // namespace

fs::path resolve_import(std::string_view request,const fs::path& source_dir,const fs::path& root_dir){
    if(request.empty()||request.find('\0')!=std::string_view::npos)return {};
    const std::string path(request);
    auto base=path;
    if(const auto slash=path.find_last_of("/\\");slash!=std::string::npos)base=path.substr(slash+1);
    auto rel=path;
    if(rel.rfind("stdlib/",0)==0)rel=rel.substr(7);
    std::vector<fs::path> candidates;
    const auto add_source=[&](const fs::path& dir){
        if(dir.empty())return;
        candidates.push_back(dir/(path+".rvn"));
        candidates.push_back(dir/(path+"/"+base+".rvn"));
        candidates.push_back(dir/path);
    };
    add_source(source_dir);
    if(root_dir!=source_dir)add_source(root_dir);
    // Resolve installed packages relative to the entry project's nearest
    // manifest/modules root, not merely the invoking process's CWD. A
    // repository conventional entry is <package>/<package>.rvn; explicit
    // submodule paths and exact filenames are supported too.
    const fs::path requested(path);
    bool module_relative=!requested.is_absolute()&&!requested.has_root_name()&&path.rfind("stdlib/",0)!=0;
    for(const auto& part:requested)if(part==".."||part==".")module_relative=false;
    auto add_packages=[&](const fs::path& dir){
        if(!module_relative||dir.empty())return;
        const auto modules=dir/"raven_modules";
        candidates.push_back(modules/(path+".rvn"));
        candidates.push_back(modules/path/(base+".rvn"));
        candidates.push_back(modules/path);
    };
    if(module_relative&&!root_dir.empty()){
        std::error_code project_ec;
        auto dir=fs::absolute(root_dir,project_ec);
        if(!project_ec){
            for(;;){
                project_ec.clear();
                const bool manifest=fs::is_regular_file(dir/"raven.json",project_ec);
                project_ec.clear();
                const bool packages=fs::is_directory(dir/"raven_modules",project_ec);
                if(manifest||packages){add_packages(dir);break;}
                const auto parent=dir.parent_path();
                if(parent.empty()||parent==dir)break;
                dir=parent;
            }
        }
    }
    candidates.emplace_back(path+".rvn");
    candidates.emplace_back(path+"/"+base+".rvn");
    candidates.emplace_back("stdlib/"+rel+".rvn");
    candidates.emplace_back("stdlib/"+rel+"/"+base+".rvn");
    candidates.emplace_back("../stdlib/"+rel+".rvn");
    candidates.emplace_back("../stdlib/"+rel+"/"+base+".rvn");
    add_packages(".");
    candidates.emplace_back(path);
    candidates.emplace_back("stdlib/"+rel);
    std::error_code ec;
    const auto cwd=fs::current_path(ec);
    if(!ec){
        candidates.push_back(cwd/"stdlib"/(rel+".rvn"));
        candidates.push_back(cwd/"stdlib"/rel);
        add_packages(cwd);
    }
    const auto exe_path=raven::platform::fs_executable_path();
    if(!exe_path.empty()){
        const auto exe_dir=fs::path(exe_path).parent_path();
        candidates.push_back(exe_dir/"stdlib"/(rel+".rvn"));
        candidates.push_back(exe_dir/"stdlib"/rel);
        candidates.push_back(exe_dir.parent_path()/"stdlib"/(rel+".rvn"));
        candidates.push_back(exe_dir.parent_path()/"share"/"raven"/"stdlib"/(rel+".rvn"));
    }
    for(const auto& candidate:candidates){
        ec.clear();
        if(!fs::is_regular_file(candidate,ec))continue;
        auto canonical=fs::canonical(candidate,ec);
        if(!ec)return canonical;
    }
    return {};
}

static SourceBundle collect_impl(const fs::path& entry,std::string source,std::vector<fs::path>* resolved){
    if(source.size()>max_bundle_bytes)fail("entry source exceeds 64 MiB");
    std::error_code ec;
    const auto canonical=fs::canonical(entry,ec);
    if(ec)fail("cannot resolve entry source "+entry.string());
    const auto root_dir=canonical.parent_path();
    SourceBundle bundle;
    bundle.modules.push_back({std::move(source),{}});
    std::size_t source_bytes=bundle.modules[0].source.size(),import_count=0;
    std::vector<fs::path> paths{canonical};
    std::map<fs::path,std::uint32_t> identities{{canonical,0}};
    for(std::size_t i=0;i<bundle.modules.size();++i){
        // Parser validation also avoids treating a token sequence in invalid
        // source as a genuine dependency. The lexer recognizes imports in
        // nested blocks, methods and lambda bodies, but not in comments.
        Lexer lexer(bundle.modules[i].source);
        auto tokens=lexer.tokenize();
        Parser parser(tokens);parser.parse();
        if(parser.has_error())fail("invalid source in "+paths[i].string()+": "+parser.errors().front());
        for(std::size_t j=0;j+1<tokens.size();++j){
            if(tokens[j].type!=TokenType::Import)continue;
            const auto& name=tokens[j+1].lexeme;
            if(tokens[j+1].type!=TokenType::String&&tokens[j+1].type!=TokenType::Identifier)
                fail("invalid import in "+paths[i].string());
            if(name.empty()||name.size()>max_import_name)fail("invalid import name length");
            if(bundle.modules[i].imports.contains(name))continue;
            if(import_count==max_imports)fail("too many imports");
            const auto path=resolve_import(name,paths[i].parent_path(),root_dir);
            if(path.empty())fail("cannot resolve import '"+name+"' in "+paths[i].string());
            std::uint32_t target=0;
            if(auto it=identities.find(path);it!=identities.end())target=it->second;
            else {
                if(bundle.modules.size()==max_modules)fail("too many modules");
                auto text=read_source(path,max_bundle_bytes-source_bytes);
                source_bytes+=text.size();target=static_cast<std::uint32_t>(bundle.modules.size());
                identities.emplace(path,target);paths.push_back(path);
                bundle.modules.push_back({std::move(text),{}});
            }
            bundle.modules[i].imports.emplace(name,target);++import_count;
        }
    }
    if(resolved)*resolved=std::move(paths);
    return bundle;
}
SourceBundle collect_source_bundle(const fs::path& entry,std::string source){
    return collect_impl(entry,std::move(source),nullptr);
}
SourceBundle collect_source_bundle(const fs::path& entry){
    return collect_impl(entry,read_source(entry,max_bundle_bytes),nullptr);
}
SourceBundle collect_source_bundle(const fs::path& entry,std::vector<fs::path>& resolved_paths){
    return collect_impl(entry,read_source(entry,max_bundle_bytes),&resolved_paths);
}

std::string encode_source_bundle(const SourceBundle& bundle){
    if(bundle.modules.empty()||bundle.modules.size()>max_modules)fail("invalid module count");
    std::string out;
    write_u32(out,static_cast<std::uint32_t>(bundle.modules.size()));
    std::size_t imports=0;
    for(const auto& module:bundle.modules){
        write_text(out,module.source);
        if(module.imports.size()>max_imports-imports)fail("too many imports");
        imports+=module.imports.size();
        write_u32(out,static_cast<std::uint32_t>(module.imports.size()));
        for(const auto& [name,target]:module.imports){
            if(name.empty()||name.size()>max_import_name||target>=bundle.modules.size())fail("invalid import entry");
            write_text(out,name);write_u32(out,target);
        }
    }
    return out;
}
SourceBundle decode_source_bundle(std::string_view bytes){
    Reader r(bytes);SourceBundle bundle;
    const auto count=r.u32();
    if(count==0||count>max_modules)fail("invalid module count");
    bundle.modules.reserve(count);
    std::size_t imports=0;
    for(std::uint32_t i=0;i<count;++i){
        SourceModule module;
        module.source=r.text();
        const auto n=r.u32();
        if(n>max_imports-imports)fail("too many imports");
        imports+=n;
        for(std::uint32_t j=0;j<n;++j){
            auto name=r.text(max_import_name);const auto target=r.u32();
            if(name.empty()||target>=count||!module.imports.emplace(std::move(name),target).second)
                fail("invalid or duplicate import entry");
        }
        bundle.modules.push_back(std::move(module));
    }
    if(!r.done())fail("unexpected trailing data");
    return bundle;
}
namespace {
constexpr std::array<char,16> portable_magic{'R','A','V','E','N','_','B','U','N','D','L','E','_','V','1','\0'};
bool portable_header(std::istream& in){
    std::array<char,portable_magic.size()> data{};
    return static_cast<bool>(in.read(data.data(),data.size()))&&data==portable_magic;
}
}
void save_portable_bundle(const fs::path& path,const SourceBundle& bundle){
    if(path.extension()!=".rvb")fail("portable output requires the .rvb extension");
    const auto payload=encode_source_bundle(bundle);
    std::error_code ec;
    const auto status=fs::symlink_status(path,ec);
    if(ec&&status.type()!=fs::file_type::not_found)fail("cannot inspect bundle output");
    if(fs::exists(status)||fs::is_symlink(status)){
        if(!fs::is_regular_file(status)||fs::is_symlink(status))fail("bundle output is not a regular file");
        std::ifstream existing(path,std::ios::binary);
        if(!portable_header(existing))fail("refusing to overwrite a non-bundle file");
    }
    // Stage adjacent to output, so a write failure does not truncate an
    // existing valid artifact and the final rename cannot cross volumes.
    static std::atomic<std::uint64_t> counter{0};
    const auto stamp=std::chrono::steady_clock::now().time_since_epoch().count();
    const auto parent=path.parent_path().empty()?fs::path("."):path.parent_path();
    fs::path stage;
    for(unsigned i=0;i<32;++i){
        auto candidate=parent/(".raven-bundle-"+std::to_string(stamp)+"-"+std::to_string(counter.fetch_add(1)));
        ec.clear();if(fs::create_directory(candidate,ec)){stage=std::move(candidate);break;}
        if(ec)fail("cannot stage bundle output");
    }
    if(stage.empty())fail("cannot stage bundle output");
    struct Cleanup{fs::path p;~Cleanup(){std::error_code ignored;fs::remove_all(p,ignored);}} cleanup{stage};
    const auto temporary=stage/"bundle";
    std::ofstream out(temporary,std::ios::binary);
    if(!out)fail("cannot open staged bundle");
    out.write(portable_magic.data(),portable_magic.size());
    out.write(payload.data(),static_cast<std::streamsize>(payload.size()));
    out.close();
    if(!out)fail("cannot write staged bundle");
    ec.clear();fs::rename(temporary,path,ec);
    if(ec)fail("cannot replace bundle output");
}
SourceBundle load_portable_bundle(const fs::path& path){
    std::ifstream in(path,std::ios::binary|std::ios::ate);
    if(!in)fail("cannot open portable bundle");
    const auto size=in.tellg();
    constexpr auto header=static_cast<std::streamoff>(portable_magic.size());
    if(size<header||size>header+static_cast<std::streamoff>(max_bundle_bytes))
        fail("invalid portable bundle size");
    in.seekg(0);
    if(!portable_header(in))fail("invalid portable bundle magic or version");
    std::string payload(static_cast<std::size_t>(size-header),'\0');
    if(!in.read(payload.data(),static_cast<std::streamsize>(payload.size())))fail("truncated portable bundle");
    if(in.peek()!=std::char_traits<char>::eof()||in.bad())fail("unexpected trailing data");
    auto bundle=decode_source_bundle(payload);
    // Parse every included module before allowing execution. Verify that the
    // literal names in its source match its module edge table exactly.
    for(std::size_t i=0;i<bundle.modules.size();++i){
        const auto& module=bundle.modules[i];
        Lexer lexer(module.source);auto tokens=lexer.tokenize();Parser parser(tokens,static_cast<std::uint32_t>(i));
        parser.parse();
        if(parser.has_error())fail("invalid source in portable bundle module "+std::to_string(i));
        std::set<std::string> imports;
        for(std::size_t j=0;j+1<tokens.size();++j)if(tokens[j].type==TokenType::Import)
            imports.insert(tokens[j+1].lexeme);
        if(imports.size()!=module.imports.size())fail("portable bundle import table mismatch");
        for(const auto& name:imports)if(!module.imports.contains(name))fail("portable bundle import table mismatch");
    }
    return bundle;
}
} // namespace raven::modules
