#include "raven/packages/package_manager.hpp"
#include <fstream>
#include <filesystem>
#include <iostream>
#include <algorithm>
#include "file_transaction.hpp"
#include "raven/platform/process.hpp"
#include "raven/runtime/json_codec.hpp"
#include "raven/runtime/memory/cycle_collector.hpp"

namespace fs = std::filesystem;

namespace raven::packages {

namespace {
// Bounded, complete JSON documents, not string-matching inside quoted values.
struct ManifestMutator {
    ManifestMutator(){ SafepointManager::instance().register_thread(); }
    ~ManifestMutator(){ SafepointManager::instance().unregister_thread(); }
    ManifestMutator(const ManifestMutator&)=delete;
    ManifestMutator& operator=(const ManifestMutator&)=delete;
};
constexpr std::size_t manifest_limit = 4u * 1024u * 1024u;
bool read_manifest(const fs::path& path, Value& result) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::string content;
    char chunk[8192];
    while (in.read(chunk, sizeof(chunk)) || in.gcount() > 0) {
        const auto n = static_cast<std::size_t>(in.gcount());
        if (n > manifest_limit - content.size()) return false;
        content.append(chunk, n);
    }
    if (in.bad() || !in.eof()) return false;
    result = json::decode(content);
    return result.is_map();
}
Value new_manifest(const std::string& name) {
    return Value(std::make_shared<std::unordered_map<std::string, Value>>(
        std::initializer_list<std::pair<const std::string, Value>>{
            {"name", Value(name)}, {"version", Value("0.1.0")},
            {"description", Value("Raven package created by raven pkg init")},
            {"entry", Value("src/main.rvn")},
            {"dependencies", Value(std::make_shared<std::unordered_map<std::string, Value>>())}
        }));
}
MapPtr dependency_map(const Value& manifest) {
    if (!manifest.is_map()) return {};
    const auto root = manifest.as_map();
    const auto it = root->find("dependencies");
    if (it == root->end() || !it->second.is_map()) return {};
    const auto deps = it->second.as_map();
    for (const auto& item : *deps) if (!item.second.is_string()) return {};
    return deps;
}
// Stage beside the destination so rename never crosses volumes. Unique
// directories prevent overwrites of another process's staging file. Failed
// encodes/writes/renames leave the prior manifest untouched.
bool write_manifest(const fs::path& path, const Value& manifest, bool create_only=false) {
    auto content = json::encode(manifest);
    if (content.size() >= manifest_limit) return false;
    content.push_back('\n');
    return detail::write_file(path,content,create_only);
}

bool nonempty_string(const MapPtr& map, const std::string& key) {
    const auto it=map->find(key);
    return it!=map->end() && it->second.is_string() && !it->second.as_string().empty();
}
}

bool PackageManager::init_manifest(const std::string& package_name, const std::string& manifest_path) {
    if (package_name.empty()) return false;
    try {
        detail::ProjectGuard guard(fs::absolute(manifest_path).parent_path());if(!guard)return false;
        ManifestMutator mutator;
        Value manifest = new_manifest(package_name);
        gc::ScopedRoot root(manifest);
        return write_manifest(manifest_path, manifest, true);
    } catch (const std::exception&) { return false; }
}

bool PackageManager::init_project(const std::string& path,const std::string& name){
    namespace fs=std::filesystem;
    if(name.empty()||name.size()>256)return false;
    std::vector<fs::path> created_dirs;
    struct Cleanup{
        std::vector<fs::path>& dirs;bool committed=false;
        ~Cleanup(){if(!committed)for(auto it=dirs.rbegin();it!=dirs.rend();++it){std::error_code ec;fs::remove(*it,ec);}}
    } cleanup{created_dirs};
    auto status=[&](const fs::path& p){
        std::error_code ec;auto st=fs::symlink_status(p,ec);
        if(ec&&st.type()!=fs::file_type::not_found)throw fs::filesystem_error("inspect project",p,ec);
        return st;
    };
    auto directory=[&](const fs::path& p){
        auto st=status(p);if(fs::is_directory(st))return true;
        if(st.type()!=fs::file_type::not_found)return false;
        std::error_code ec;
        if(!fs::create_directory(p,ec)||ec)return false;
        created_dirs.push_back(p);return true;
    };
    try{
        const auto root=fs::absolute(path).lexically_normal();
        // Only create the requested project directory and known immediate
        // child directories. A missing ancestor is an explicit error.
        if(!directory(root))return false;
        detail::ProjectGuard guard(root);if(!guard)return false;
        const auto src=root/"src",tests=root/"tests";
        auto src_status=status(src),test_status=status(tests);
        if((src_status.type()!=fs::file_type::not_found&&!fs::is_directory(src_status))||
           (test_status.type()!=fs::file_type::not_found&&!fs::is_directory(test_status)))return false;
        const auto manifest=root/"raven.json",entry=src/"main.rvn",ignore=root/".gitignore",sample=tests/"main_test.rvn";
        if(status(manifest).type()!=fs::file_type::not_found||status(entry).type()!=fs::file_type::not_found)return false;
        const auto ignore_status=status(ignore),sample_status=status(sample);
        if((ignore_status.type()!=fs::file_type::not_found&&!fs::is_regular_file(ignore_status))||
           (sample_status.type()!=fs::file_type::not_found&&!fs::is_regular_file(sample_status)))return false;
        if(!directory(src)||!directory(tests))return false;
        detail::StagingDirectory stage(root);if(stage.path().empty())return false;
        std::string manifest_content;
        {
            ManifestMutator mutator;
            Value value=new_manifest(name);gc::ScopedRoot root_value(value);
            (*value.as_map())["version"]=Value("1.0.0");
            (*value.as_map())["description"]=Value("Raven project");
            manifest_content=json::encode(value)+"\n";
        }
        const std::string source="fn main() {\n    println(\"Hello, Raven!\");\n}\n\nmain();\n";
        const std::string test="assert(2 + 2 == 4, \"starter test\");\n";
        const std::string ignores="build/\n*.rvc\n*.rvb\nraven_modules/\n.raven_cache/\n.raven-package-lock/\n.raven-stage-*/\n.raven-output-*/\n";
        std::vector<std::pair<fs::path,fs::path>> pending;
        auto stage_file=[&](const fs::path& target,std::string_view bytes){
            const auto temporary=stage.path()/std::to_string(pending.size());
            std::ofstream out(temporary,std::ios::binary);
            if(!out)return false;
            out.write(bytes.data(),static_cast<std::streamsize>(bytes.size()));out.close();if(!out)return false;
            pending.emplace_back(temporary,target);return true;
        };
        // An existing regular ignore or starter test is intentionally
        // preserved. No essential project file is ever replaced.
        if(!stage_file(manifest,manifest_content)||!stage_file(entry,source))return false;
        if(ignore_status.type()==fs::file_type::not_found&&!stage_file(ignore,ignores))return false;
        if(sample_status.type()==fs::file_type::not_found&&!stage_file(sample,test))return false;
        std::size_t published=0;
        struct Rollback{
            const std::vector<std::pair<fs::path,fs::path>>& pending;std::size_t& count;bool committed=false;
            ~Rollback(){if(!committed)while(count){const auto& [from,to]=pending[--count];std::error_code ec;if(fs::equivalent(from,to,ec)&&!ec)fs::remove(to,ec);}}
        } rollback{pending,published};
        // Exclusive hard links on the same volume never clobber existing
        // entries, even if another writer created one after preflight.
        for(const auto& [from,to]:pending){
            std::error_code ec;fs::create_hard_link(from,to,ec);if(ec)return false;++published;
        }
        rollback.committed=true;cleanup.committed=true;return true;
    }catch(const std::exception&){return false;}
}

namespace {
bool valid_package_name(const std::string& name){
    if(name.empty()||name.size()>120||name.front()=='.'||name.front()=='-'||name.back()=='.')return false;
    for(unsigned char c:name)if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='-'||c=='.'))return false;
    std::string lower=name.substr(0,name.find('.'));
    for(auto& c:lower)if(c>='A'&&c<='Z')c=static_cast<char>(c-'A'+'a');
    if(lower=="con"||lower=="prn"||lower=="aux"||lower=="nul")return false;
    if(lower.size()==4&&(lower.substr(0,3)=="com"||lower.substr(0,3)=="lpt")&&lower[3]>='1'&&lower[3]<='9')return false;
    return true;
}
bool field_text(const std::string& s){
    return !s.empty()&&s.front()!=' '&&s.back()!=' '&&std::none_of(s.begin(),s.end(),[](unsigned char c){return c<32||c==127;});
}
bool commit_id(const std::string& s){
    return (s.size()==40||s.size()==64)&&std::all_of(s.begin(),s.end(),[](char c){return (c>='0'&&c<='9')||(c>='a'&&c<='f');});
}
std::string read_line(const fs::path& path){
    std::ifstream in(path,std::ios::binary);
    std::string s;
    std::getline(in,s);
    if(!s.empty()&&s.back()=='\r')s.pop_back();
    return s;
}
int git(const std::vector<std::string>& args,const fs::path& out={}){
    return platform::run_process("git",args,out.string());
}
std::string source_path(const std::string& source,bool allow_missing_absolute=false){
    if(!field_text(source))return {};
    if(source.rfind("https://",0)==0)return source;
    // A local repository is an explicit source, not a shell command.
    std::error_code ec;
    if(!fs::is_directory(source,ec)){
        const fs::path path(source);
        if(allow_missing_absolute&&path.is_absolute()&&!fs::exists(path))return path.lexically_normal().string();
        return {};
    }
    auto canonical=fs::canonical(source,ec);
    return ec?std::string{}:canonical.string();
}
std::string package_name_for(const std::string& source){
    std::string name=source;
    if(auto i=name.find_last_of("/\\");i!=std::string::npos)name=name.substr(i+1);
    if(name.size()>4&&name.ends_with(".git"))name.resize(name.size()-4);
    return valid_package_name(name)?name:std::string{};
}
bool read_lock(const fs::path& lock,std::vector<LockedPackage>& entries){
    std::error_code ec;
    const auto status=fs::symlink_status(lock,ec);
    if(ec&&status.type()!=fs::file_type::not_found)return false;
    if(fs::is_symlink(status))return false;
    const bool exists=fs::exists(status);
    if(!exists){entries.clear();return true;}
    return Lockfile::read_checked(lock.string(),entries);
}
bool clean_checkout(const fs::path& dir,const std::string& expected,const fs::path& capture){
    // Never mistake a directory inside an ancestor Git project for its own checkout.
    if(!fs::is_directory(dir/".git")||fs::is_symlink(dir/".git"))return false;
    if(git({"--no-optional-locks","-C",dir.string(),"rev-parse","--verify","HEAD"},capture)!=0||read_line(capture)!=expected)return false;
    if(git({"--no-optional-locks","-c","core.fsmonitor=false","-c","core.untrackedCache=false","-C",dir.string(),"status","--porcelain","--untracked-files=all","--ignored=matching"},capture)!=0)return false;
    std::error_code ec;
    return fs::file_size(capture,ec)==0&&!ec;
}
bool install_one(const fs::path& root,const std::string& name,const std::string& source,
                 const std::string& version,const std::string& checkout_ref={}){
    if(!valid_package_name(name)||source.empty()||!field_text(version)||version.front()=='-')return false;
    const auto modules=root/"raven_modules", lock=root/"raven.lock",dest=modules/name;
    std::vector<LockedPackage> entries;
    if(!read_lock(lock,entries))return false;
    const auto existing=std::find_if(entries.begin(),entries.end(),[&](const auto& p){return p.name==name;});
    std::string pinned;
    if(existing!=entries.end()){
        if(existing->source!=source||existing->version!=version)return false;
        if(existing->hash.rfind("git:",0)==0){
            pinned=existing->hash.substr(4);
            if(!commit_id(pinned))return false;
        }else if(!existing->hash.empty())return false;
    }
    std::error_code ec;
    fs::create_directories(modules,ec);
    if(ec||fs::is_symlink(modules,ec)||ec)return false;
    detail::StagingDirectory stage(modules);
    if(stage.path().empty())return false;
    const auto capture=stage.path()/"capture", clone=stage.path()/"checkout";
    // An existing working tree is never overwritten or silently changed.
    const auto status=fs::symlink_status(dest,ec);
    if(ec&&status.type()!=fs::file_type::not_found)return false;
    ec.clear();
    if(fs::exists(status)||fs::is_symlink(status)){
        return !pinned.empty()&&fs::is_directory(status)&&clean_checkout(dest,pinned,capture);
    }
    if(git({"-c","protocol.allow=never","-c","protocol.file.allow=always","-c","protocol.https.allow=always",
            "clone","--no-local","--no-checkout","--",source,clone.string()})!=0)return false;
    std::string hash=pinned;
    if(hash.empty()){
        const auto& requested=checkout_ref.empty()?version:checkout_ref;
        std::vector<std::string> refs;
        if(requested=="latest"||requested=="HEAD")refs={"HEAD"};
        else if(commit_id(requested))refs={requested};
        else refs={"refs/tags/"+requested,"refs/remotes/origin/"+requested};
        for(const auto& ref:refs){
            if(git({"-C",clone.string(),"rev-parse","--verify",ref+"^{commit}"},capture)==0){
                hash=read_line(capture);break;
            }
        }
    }
    if(!commit_id(hash)||git({"-C",clone.string(),"checkout","--detach",hash})!=0||
       !clean_checkout(clone,hash,capture))return false;
    const LockedPackage entry{name,version,source,"git:"+hash};
    if(existing==entries.end())entries.push_back(entry);else *existing=entry;
    fs::rename(clone,dest,ec);
    if(ec)return false;
    if(Lockfile::write(lock.string(),entries))return true;
    // Roll back the directory we just created; never modify a preexisting checkout.
    fs::rename(dest,clone,ec);
    return false;
}
}

bool PackageManager::install_package(const std::string& repo_url,const std::string& version){
    try {
        const auto root=fs::current_path();
        detail::ProjectGuard guard(root);if(!guard)return false;
        const auto source=source_path(repo_url,true);
        return install_one(root,package_name_for(source),source,version);
    } catch(const std::exception&){return false;}
}

bool PackageManager::install_from_manifest(const std::string& manifest_path){
    try {
        // Inspect JSON only while registered as an active mutator; release
        // it before running Git child processes.
        std::vector<std::pair<std::string,std::string>> deps;
        const auto manifest_file=fs::absolute(manifest_path);
        {
            ManifestMutator mutator;
            Value manifest;
            gc::ScopedRoot root(manifest);
            if(!read_manifest(manifest_file,manifest))return false;
            const auto map=dependency_map(manifest);
            if(!map)return false;
            for(const auto& [name,value]:*map){
                if(!valid_package_name(name)||!field_text(value.as_string()))return false;
                deps.emplace_back(name,value.as_string());
            }
        }
        std::sort(deps.begin(),deps.end());
        const auto root=manifest_file.parent_path();
        detail::ProjectGuard guard(root);if(!guard)return false;
        std::vector<LockedPackage> entries;
        if(!read_lock(root/"raven.lock",entries))return false;
        struct Plan{std::string name,source,version,reference;};
        std::vector<Plan> plans;
        for(const auto& [name,version]:deps){
            auto found=std::find_if(entries.begin(),entries.end(),[&](const auto& p){return p.name==name&&p.version==version;});
            if(found!=entries.end()){
                auto source=source_path(found->source,true);
                if(source.empty())return false;
                plans.push_back({name,source,version,{}});continue;
            }
            // Explicit local paths (relative to the project) or HTTPS URLs
            // may also be used as manifest values, requesting their HEAD.
            auto candidate=version.rfind("https://",0)==0?version:(root/fs::path(version)).string();
            auto source=source_path(candidate);
            if(!source.empty()){plans.push_back({name,source,version,"latest"});continue;}
            // A registry version with no verified catalog source cannot be
            // resolved locally. Do not pretend it is installed.
            return false;
        }
        for(const auto& p:plans){
            if(!install_one(root,p.name,p.source,p.version,p.reference))return false;
        }
        return true;
    } catch(const std::exception&){return false;}
}

bool PackageManager::verify_packages(std::string& report,const std::string& project_path){
    report.clear();
    try{
        const auto root=fs::absolute(project_path);
        detail::ProjectGuard guard(root);
        if(!guard){report="Package project is unavailable or another package operation is active.\n";return false;}
        const auto manifest=root/"raven.json",lock=root/"raven.lock",modules=root/"raven_modules";
        std::vector<std::pair<std::string,std::string>> deps;
        std::error_code ec;
        const auto manifest_status=fs::symlink_status(manifest,ec);
        if(ec&&manifest_status.type()!=fs::file_type::not_found){report="Cannot inspect manifest.\n";return false;}
        if(fs::exists(manifest_status)){
            if(!fs::is_regular_file(manifest_status)){report="Manifest must be a regular file.\n";return false;}
            ManifestMutator mutator;Value value;gc::ScopedRoot root_value(value);
            if(!read_manifest(manifest,value)){report="Invalid project manifest.\n";return false;}
            const auto map=dependency_map(value);
            if(!map){report="Invalid manifest dependencies.\n";return false;}
            for(const auto& [name,version]:*map){
                if(!valid_package_name(name)||!field_text(version.as_string())){report="Invalid manifest dependency entry.\n";return false;}
                deps.emplace_back(name,version.as_string());
            }
        }
        std::vector<LockedPackage> entries;
        if(!read_lock(lock,entries)){report="Invalid package lockfile.\n";return false;}
        std::sort(deps.begin(),deps.end());std::sort(entries.begin(),entries.end(),[](const auto& a,const auto& b){return a.name<b.name;});
        const auto find_entry=[&](const std::string& name){return std::lower_bound(entries.begin(),entries.end(),name,[](const auto& p,const auto& key){return p.name<key;});};
        bool okay=true;
        for(const auto& [name,version]:deps){
            const auto found=find_entry(name);
            if(found==entries.end()||found->name!=name){report+=name+": missing lock entry.\n";okay=false;}
            else if(found->version!=version){report+=name+": manifest differs from lock.\n";okay=false;}
        }
        ec.clear();
        const auto module_status=fs::symlink_status(modules,ec);
        if(ec&&module_status.type()!=fs::file_type::not_found){report+="Cannot inspect package modules.\n";return false;}
        if(fs::exists(module_status)&&!fs::is_directory(module_status)){report+="Package modules must be an ordinary directory.\n";return false;}
        detail::StagingDirectory stage(fs::temp_directory_path());
        if(stage.path().empty()){report+="Cannot create temporary verification capture.\n";return false;}
        const auto capture=stage.path()/"capture";
        std::size_t verified=0;
        for(const auto& entry:entries){
            if(!valid_package_name(entry.name)||entry.hash.rfind("git:",0)!=0||!commit_id(entry.hash.substr(4))){
                report+="Invalid or unsupported lock entry.\n";okay=false;continue;
            }
            const auto dest=modules/entry.name;
            ec.clear();const auto status=fs::symlink_status(dest,ec);
            if(ec||!fs::is_directory(status)){
                report+=entry.name+": missing ordinary checkout.\n";okay=false;continue;
            }
            if(!clean_checkout(dest,entry.hash.substr(4),capture)){
                report+=entry.name+": checkout differs from locked revision or contains local files.\n";okay=false;continue;
            }
            report+=entry.name+": verified "+entry.hash+"\n";++verified;
        }
        if(fs::is_directory(module_status)){
            for(const auto& name:list_installed(modules.string())){
                const auto found=find_entry(name);
                if(found==entries.end()||found->name!=name){report+=name+": not lock-managed.\n";okay=false;}
            }
        }
        report+=std::to_string(verified)+" of "+std::to_string(entries.size())+" locked package(s) verified.\n";
        return okay;
    }catch(const std::exception&){report+="Package verification failed.\n";return false;}
}

std::vector<std::string> PackageManager::list_installed(const std::string& modules_dir) {
    std::vector<std::string> pkgs;
    if (!fs::exists(modules_dir)) return pkgs;

    for (const auto& entry : fs::directory_iterator(modules_dir)) {
        if (entry.is_directory() && !entry.is_symlink() && valid_package_name(entry.path().filename().string())) {
            pkgs.push_back(entry.path().filename().string());
        }
    }
    std::sort(pkgs.begin(),pkgs.end());
    return pkgs;
}

std::vector<PackageMetadata> PackageManager::get_curated_registry() {
    return {
        {
            "raven-router", "1.2.0",
            "High-throughput HTTP trie router with middleware pipelining and parameter extraction",
            "raven-core", "github.com/raven-ecosystem/raven-router",
            {"web", "routing", "http"}, 14200, 342
        },
        {
            "raven-jwt", "0.9.4",
            "HMAC-SHA256 and RSA JWT token encoder, decoder, and claims validator",
            "security-team", "github.com/raven-ecosystem/raven-jwt",
            {"auth", "jwt", "crypto"}, 9800, 215
        },
        {
            "raven-pg", "1.0.1",
            "Native PostgreSQL wire protocol driver with connection pooling and async queries",
            "db-guild", "github.com/raven-ecosystem/raven-pg",
            {"database", "sql", "postgres"}, 8400, 198
        },
        {
            "raven-redis", "0.8.2",
            "RESP3 compliant Redis client with Pub/Sub, pipelining, and connection healthcheck",
            "caching-team", "github.com/raven-ecosystem/raven-redis",
            {"cache", "redis", "kv"}, 7650, 184
        },
        {
            "raven-cli-ui", "0.5.0",
            "Beautiful terminal progress bars, spinners, ANSI color styling, and interactive prompts",
            "cli-wizards", "github.com/raven-ecosystem/raven-cli-ui",
            {"cli", "terminal", "ui"}, 11200, 289
        },
        {
            "raven-validator", "1.1.0",
            "Schema and data contract validation with declarative rules and typed errors",
            "ran-sh", "github.com/raven-ecosystem/raven-validator",
            {"validation", "schema", "data"}, 6500, 142
        },
        {
            "raven-worker-pool", "1.0.0",
            "Dynamic CSP worker pool with backpressure, load shedding, and metrics",
            "concurrency-devs", "github.com/raven-ecosystem/raven-worker-pool",
            {"concurrency", "worker-pool", "csp"}, 8900, 256
        },
        {
            "raven-yaml", "0.4.1",
            "YAML 1.2 parser and emitter with anchor expansion and map decoding",
            "infra-tools", "github.com/raven-ecosystem/raven-yaml",
            {"yaml", "parser", "serialization"}, 5100, 118
        }
    };
}

std::vector<PackageMetadata> PackageManager::search_registry(const std::string& query) {
    auto registry = get_curated_registry();
    if (query.empty()) return registry;

    std::string lower_query = query;
    for (char& c : lower_query) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

    std::vector<PackageMetadata> results;
    for (const auto& pkg : registry) {
        std::string lower_name = pkg.name;
        for (char& c : lower_name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

        std::string lower_desc = pkg.description;
        for (char& c : lower_desc) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

        bool matched = (lower_name.find(lower_query) != std::string::npos) ||
                       (lower_desc.find(lower_query) != std::string::npos);

        if (!matched) {
            for (const auto& tag : pkg.tags) {
                std::string lower_tag = tag;
                for (char& c : lower_tag) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if (lower_tag.find(lower_query) != std::string::npos) {
                    matched = true;
                    break;
                }
            }
        }

        if (matched) {
            results.push_back(pkg);
        }
    }
    return results;
}

PackageMetadata PackageManager::get_package_info(const std::string& pkg_name) {
    for (const auto& pkg : get_curated_registry()) {
        if (pkg.name == pkg_name) {
            return pkg;
        }
    }
    return PackageMetadata{pkg_name, "", "", "", "", {}};
}

bool PackageManager::add_dependency(const std::string& pkg_name, const std::string& version, const std::string& manifest_path) {
    if (pkg_name.empty() || version.empty()) return false;
    try {
        detail::ProjectGuard guard(fs::absolute(manifest_path).parent_path());if(!guard)return false;
        ManifestMutator mutator;
        Value manifest;
        gc::ScopedRoot root(manifest);
        const bool existing = fs::exists(manifest_path);
        if (existing) {
            if (!read_manifest(manifest_path, manifest)) return false;
        } else manifest = new_manifest("app");
        const auto deps = dependency_map(manifest);
        if (!deps) return false;
        const auto it=deps->find(pkg_name);
        if (it!=deps->end() && it->second.as_string()==version) return true;
        (*deps)[pkg_name] = Value(version);
        return write_manifest(manifest_path, manifest, !existing);
    } catch (const std::exception&) { return false; }
}

bool PackageManager::remove_dependency(const std::string& pkg_name, const std::string& manifest_path) {
    try {
        detail::ProjectGuard guard(fs::absolute(manifest_path).parent_path());if(!guard)return false;
        ManifestMutator mutator;
        Value manifest;
        gc::ScopedRoot root(manifest);
        if (!read_manifest(manifest_path, manifest)) return false;
        const auto deps=dependency_map(manifest);
        if (!deps || !deps->erase(pkg_name)) return false;
        return write_manifest(manifest_path, manifest);
    } catch (const std::exception&) { return false; }
}

bool PackageManager::uninstall_package(const std::string& pkg_name,const std::string& modules_dir){
    if(!valid_package_name(pkg_name))return false;
    try {
        const auto modules=fs::absolute(modules_dir),lock=modules.parent_path()/"raven.lock",dest=modules/pkg_name;
        detail::ProjectGuard guard(modules.parent_path());if(!guard)return false;
        std::vector<LockedPackage> entries;
        if(!read_lock(lock,entries))return false;
        const auto found=std::find_if(entries.begin(),entries.end(),[&](const auto& p){return p.name==pkg_name;});
        if(found==entries.end()||found->hash.rfind("git:",0)!=0||!commit_id(found->hash.substr(4)))return false;
        if(!fs::is_directory(modules)||fs::is_symlink(modules)||fs::is_symlink(dest)||!fs::is_directory(dest))return false;
        detail::StagingDirectory stage(modules);
        if(stage.path().empty()||!clean_checkout(dest,found->hash.substr(4),stage.path()/"capture"))return false;
        const auto trash=stage.path()/"checkout";
        std::error_code ec;
        fs::rename(dest,trash,ec);
        if(ec)return false;
        entries.erase(found);
        if(Lockfile::write(lock.string(),entries))return true;
        fs::rename(trash,dest,ec);
        // If rollback itself fails, do not let the staging destructor delete
        // the checkout. A recovery path must remain available.
        if(ec)stage.preserve();
        return false;
    }catch(const std::exception&){return false;}
}

bool PackageManager::update_packages(const std::string& name,std::string& message){
    message.clear();
    try {
        const auto root=fs::current_path(),modules=root/"raven_modules",lock=root/"raven.lock";
        detail::ProjectGuard guard(root);
        if(!guard){message="Another package operation holds the project lock.";return false;}
        std::vector<LockedPackage> entries;
        if(!read_lock(lock,entries)){message="Invalid package lockfile.";return false;}
        if(!name.empty()&&!valid_package_name(name)){message="Invalid package name.";return false;}
        bool found=name.empty(),success=true;
        for(auto& entry:entries){
            if(!name.empty()&&entry.name!=name)continue;
            found=true;
            const auto source=source_path(entry.source,true);
            const auto direct=entry.version.rfind("https://",0)==0?entry.version:(root/fs::path(entry.version)).string();
            // Exact tags, branches and commit requests remain pinned. Only an
            // explicit HEAD/latest request or direct manifest source tracks HEAD.
            if(entry.version!="latest"&&entry.version!="HEAD"&&
               (source.empty()||source_path(direct,true)!=source)){
                message+=entry.name+": pinned reference, unchanged.\n";continue;
            }
            const auto old=entry.hash.rfind("git:",0)==0?entry.hash.substr(4):std::string{};
            const auto dest=modules/entry.name;
            if(!valid_package_name(entry.name)||!commit_id(old)||source.empty()||
               !fs::is_directory(modules)||fs::is_symlink(modules)||!fs::is_directory(dest)||fs::is_symlink(dest)){
                message+=entry.name+": no verified managed checkout.\n";success=false;continue;
            }
            detail::StagingDirectory stage(modules);
            if(stage.path().empty()){message+=entry.name+": cannot stage update.\n";success=false;continue;}
            const auto capture=stage.path()/"capture";
            if(!clean_checkout(dest,old,capture)){
                message+=entry.name+": checkout is changed or contains local files; unchanged.\n";success=false;continue;
            }
            if(git({"-C",dest.string(),"-c","protocol.allow=never","-c","protocol.file.allow=always",
                    "-c","protocol.https.allow=always","fetch","--no-tags","--",source,"HEAD"})!=0||
               git({"-C",dest.string(),"rev-parse","--verify","FETCH_HEAD^{commit}"},capture)!=0){
                message+=entry.name+": could not fetch the source HEAD.\n";success=false;continue;
            }
            const auto next=read_line(capture);
            if(!commit_id(next)){message+=entry.name+": invalid fetched commit.\n";success=false;continue;}
            if(next==old){message+=entry.name+": already current.\n";continue;}
            if(git({"-C",dest.string(),"merge-base","--is-ancestor",old,next})!=0){
                message+=entry.name+": source history is not a fast-forward; unchanged.\n";success=false;continue;
            }
            if(!clean_checkout(dest,old,capture)||git({"-C",dest.string(),"checkout","--detach",next})!=0||
               !clean_checkout(dest,next,capture)){
                message+=entry.name+": checkout could not be updated; inspect the working tree.\n";success=false;continue;
            }
            entry.hash="git:"+next;
            if(!Lockfile::write(lock.string(),entries)){
                entry.hash="git:"+old;
                if(git({"-C",dest.string(),"checkout","--detach",old})==0&&clean_checkout(dest,old,capture))
                    message+=entry.name+": lock write failed; checkout restored.\n";
                else message+=entry.name+": lock write and checkout restore failed; inspect the working tree.\n";
                success=false;continue;
            }
            message+=entry.name+": advanced to "+next+".\n";
        }
        if(!found){message="No such locked package.";return false;}
        if(message.empty())message="No locked packages to update.";
        return success;
    }catch(const std::exception&){message+="Package update could not complete.\n";return false;}
}

bool PackageManager::publish_package(const std::string& manifest_path, std::string& out_message) {
    try {
        ManifestMutator mutator;
        Value manifest;
        gc::ScopedRoot root(manifest);
        if (!read_manifest(manifest_path, manifest)) {
            out_message = "Validation Error: Manifest must be a readable JSON object.";
            return false;
        }
        const auto map=manifest.as_map();
        if (!nonempty_string(map, "name") || !nonempty_string(map, "version")) {
            out_message = "Validation Error: Manifest requires nonempty string name and version fields.";
            return false;
        }
        if (!dependency_map(manifest)) {
            out_message = "Validation Error: Dependencies must be an object of strings.";
            return false;
        }
        out_message = "Package successfully validated locally; no registry publication performed.";
        return true;
    } catch (const std::exception&) {
        out_message = "Validation Error: Invalid JSON manifest.";
        return false;
    }
}

} // namespace raven::packages
