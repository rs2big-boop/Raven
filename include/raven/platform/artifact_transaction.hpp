#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <system_error>
#include <string>
#include <utility>

namespace raven::platform {
namespace artifact_detail { namespace fs=std::filesystem;
inline bool destination_file(const fs::path& path){
    if(path.empty()||path.filename().empty())return false;
    std::error_code ec;const auto status=fs::symlink_status(path,ec);
    if(ec&&status.type()!=fs::file_type::not_found)return false;
    return status.type()==fs::file_type::not_found||fs::is_regular_file(status);
}
}
inline bool same_existing_file(const std::filesystem::path& a,const std::filesystem::path& b){
    std::error_code ec;
    return !a.empty()&&!b.empty()&&std::filesystem::equivalent(a,b,ec)&&!ec;
}
// Compile into an adjacent private staging directory, then rename the
// complete regular artifact. No existing destination is truncated by an
// unsuccessful serialization, host compiler or copy. Symlink/directory
// destinations are refused; concurrent independent writers are not locked.
class ArtifactTransaction {
public:
    explicit ArtifactTransaction(std::filesystem::path destination):destination_(std::move(destination)){
        namespace fs=std::filesystem;
        if(!artifact_detail::destination_file(destination_))return;
        auto parent=destination_.parent_path();if(parent.empty())parent=".";
        const auto stamp=std::chrono::steady_clock::now().time_since_epoch().count();
        static std::atomic<std::uint64_t> counter{0};
        for(unsigned i=0;i<32;++i){
            const auto candidate=parent/(".raven-output-"+std::to_string(stamp)+"-"+std::to_string(counter.fetch_add(1)));
            std::error_code ec;
            if(fs::create_directory(candidate,ec)){
                stage_=candidate;file_=stage_/destination_.filename();return;
            }
            if(ec)return;
        }
    }
    ~ArtifactTransaction(){
        if(!stage_.empty()){std::error_code ignored;std::filesystem::remove_all(stage_,ignored);}
    }
    ArtifactTransaction(const ArtifactTransaction&)=delete;
    ArtifactTransaction& operator=(const ArtifactTransaction&)=delete;
    explicit operator bool()const{return !file_.empty();}
    const std::filesystem::path& file()const{return file_;}
    bool commit(bool allow_empty=false){
        namespace fs=std::filesystem;
        if(file_.empty()||!artifact_detail::destination_file(destination_))return false;
        std::error_code ec;const auto status=fs::symlink_status(file_,ec);
        if(ec||!fs::is_regular_file(status))return false;
        const auto bytes=fs::file_size(file_,ec);if(ec||(!bytes&&!allow_empty))return false;
        fs::rename(file_,destination_,ec);return !ec;
    }
private:
    std::filesystem::path destination_,stage_,file_;
};
}
