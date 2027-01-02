#pragma once
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace raven::packages::detail {
namespace fs=std::filesystem;
class StagingDirectory {
public:
    explicit StagingDirectory(fs::path parent){
        if(parent.empty())parent=".";
        static std::atomic<unsigned long long> counter{0};
        const auto stamp=std::chrono::steady_clock::now().time_since_epoch().count();
        std::error_code ec;
        for(unsigned i=0;i<32;++i){
            auto candidate=parent/(".raven-stage-"+std::to_string(stamp)+"-"+std::to_string(counter.fetch_add(1)));
            if(fs::create_directory(candidate,ec)){path_=std::move(candidate);return;}
            if(ec)return;
        }
    }
    ~StagingDirectory(){if(!path_.empty()){std::error_code ec;fs::remove_all(path_,ec);}}
    StagingDirectory(const StagingDirectory&)=delete;
    StagingDirectory& operator=(const StagingDirectory&)=delete;
    const fs::path& path()const{return path_;}
    void preserve(){path_.clear();}
private:
    fs::path path_;
};
// Serialize package operations within one project. A crash may leave this
// empty lock directory behind; never remove an existing lock automatically.
class ProjectGuard {
public:
    explicit ProjectGuard(fs::path root){
        if(root.empty())root=".";
        auto candidate=root/".raven-package-lock";
        std::error_code ec;
        if(fs::create_directory(candidate,ec))path_=std::move(candidate);
    }
    ~ProjectGuard(){if(!path_.empty()){std::error_code ec;fs::remove(path_,ec);}}
    ProjectGuard(const ProjectGuard&)=delete;
    ProjectGuard& operator=(const ProjectGuard&)=delete;
    explicit operator bool()const{return !path_.empty();}
private:
    fs::path path_;
};
inline bool write_file(const fs::path& destination,std::string_view bytes,bool exclusive=false){
    StagingDirectory stage(destination.parent_path());
    if(stage.path().empty())return false;
    const auto temporary=stage.path()/"file";
    std::ofstream out(temporary,std::ios::binary);
    if(!out)return false;
    out.write(bytes.data(),static_cast<std::streamsize>(bytes.size()));
    out.close();
    if(!out)return false;
    std::error_code ec;
    if(exclusive)fs::create_hard_link(temporary,destination,ec);
    else fs::rename(temporary,destination,ec);
    return !ec;
}
}
