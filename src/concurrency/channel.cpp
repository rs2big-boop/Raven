#include "raven/concurrency/channel.hpp"
#include "raven/runtime/memory/cycle_collector.hpp"
#include <stdexcept>

namespace raven {
namespace concurrency {

ChannelManager& ChannelManager::instance(){
    // Construct the registry first so channel destruction can unregister
    // the scanner before the GC registry itself is destroyed.
    (void)gc::GCRegistry::instance();
    static ChannelManager manager;return manager;
}
ChannelManager::ChannelManager(){
    gc::GCRegistry::instance().register_root_scanner(this,[this](auto trace){scan_roots(trace);});
}
ChannelManager::~ChannelManager(){gc::GCRegistry::instance().unregister_root_scanner(this);}
void ChannelManager::scan_roots(const std::function<void(const Value&)>& trace){
    std::vector<std::shared_ptr<NativeChannel>> channels;
    {
        std::lock_guard lock(mutex_);channels.reserve(channels_.size());
        for(const auto& [_,channel]:channels_)channels.push_back(channel);
    }
    for(const auto& channel:channels){
        std::lock_guard lock(channel->mtx);
        for(const auto& value:channel->queue)trace(value);
    }
}

int64_t ChannelManager::create_channel(size_t capacity) {
    auto ch = std::make_shared<NativeChannel>();
    ch->capacity = capacity;
    std::lock_guard<std::mutex> lk(mutex_);
    // Raven numbers exactly represent positive integers only through 2^53-1.
    if(next_id_>9007199254740991LL)throw std::runtime_error("Channel handle space exhausted.");
    int64_t id = next_id_++;
    channels_[id] = ch;
    return id;
}

std::shared_ptr<NativeChannel> ChannelManager::get_channel(int64_t id) {
    std::lock_guard<std::mutex> lk(mutex_);
    auto it = channels_.find(id);
    if (it != channels_.end()) {
        return it->second;
    }
    return nullptr;
}

bool ChannelManager::close_channel(int64_t id) {
    std::shared_ptr<NativeChannel> ch;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        auto it = channels_.find(id);
        if (it == channels_.end()) return false;
        ch = it->second;
    }
    std::lock_guard<std::mutex> lk(ch->mtx);
    ch->closed = true;
    ch->cv_recv.notify_all();
    ch->cv_send.notify_all();
    return true;
}
bool ChannelManager::release_channel(int64_t id){
    std::lock_guard lock(mutex_);
    const auto it=channels_.find(id);
    if(it==channels_.end())return false;
    auto ch=it->second;
    std::lock_guard channel_lock(ch->mtx);
    if(!ch->closed||!ch->queue.empty())return false;
    channels_.erase(it);return true;
}

} // namespace concurrency
} // namespace raven
