#include "raven/value.hpp"
#include "raven/environment.hpp"
#include "raven/concurrency/container_lock.hpp"
#include "raven/runtime/safepoint_manager.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <functional>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <unordered_set>
#include <vector>

namespace raven {
namespace {
using Array=std::vector<Value>;
using Map=std::unordered_map<std::string,Value>;
struct DisplayBuffer {
    static constexpr std::size_t limit=64u*1024u*1024u;
    std::string data;
    [[noreturn]] static void too_large(){throw RuntimeError(Token{TokenType::Identifier,"str",0,0},"container display exceeds 64 MiB");}
    void operator+=(char c){if(data.size()==limit)too_large();data+=c;}
    void operator+=(std::string_view text){if(text.size()>limit-data.size())too_large();data+=text;}
};
struct DisplayFrame {
    Value owner; // keep container identity alive while its snapshot is visited
    std::vector<Value> array;
    std::vector<std::pair<std::string,Value>> map;
    std::size_t index=0;
    const void* identity()const{return owner.is_array()?static_cast<const void*>(owner.as_array().get()):static_cast<const void*>(owner.as_map().get());}
};
struct Pair {
    const void* a;const void* b;
    bool operator==(const Pair&)const=default;
};
struct PairHash {
    std::size_t operator()(const Pair& p)const noexcept{
        const auto a=std::hash<const void*>{}(p.a),b=std::hash<const void*>{}(p.b);
        return a^(b+0x9e3779b9u+(a<<6)+(a>>2));
    }
};
struct ContainerReadMutator {
    SafepointManager& sm=SafepointManager::instance();
    bool resume=sm.get_thread_state(std::this_thread::get_id())==MutatorState::InNativeBlocked;
    ContainerReadMutator(){if(resume)sm.exit_native();}
    ~ContainerReadMutator(){if(resume)sm.enter_native();}
};
template<class Fn> auto locked_pair(const void* a,const void* b,Fn&& fn){
    auto& am=concurrency::ContainerLock::get_mutex(a);auto& bm=concurrency::ContainerLock::get_mutex(b);
    if(&am==&bm){std::lock_guard lock(am);return fn();}
    std::scoped_lock locks(am,bm);return fn();
}
struct EqualFrame {
    Value left,right; // prevent re-used identities during the comparison
    std::vector<std::pair<Value,Value>> elements;
    std::size_t index=0;
};
} // namespace

// Iterative depth-first rendering. Only the current ancestor chain is
// tracked: repeated aliases that are not recursive display normally.
// Scalar formatting remains on Value's inline fast path.
std::string Value::format_container() const {
    // A blocked native I/O wrapper can still format a Value. Protect the
    // snapshot from concurrent cycle collection while reading it, then
    // restore the caller's parked state on every exit.
    ContainerReadMutator mutator;

    DisplayBuffer out;
    const auto append_scalar=[&](const Value& value){
        if(value.is_string()){out+='"';out+=value.as_string();out+='"';}
        else out+=value.to_string();
    };
    // Flat arrays and maps avoid the ancestor table and frame allocation.
    // A nested element takes the general graph path, which never recurses.
    if(is_array()){
        if(const auto array=as_array()){
            std::lock_guard lock(concurrency::ContainerLock::get_mutex(array.get()));
            bool flat=true;out+='[';
            for(std::size_t i=0;i<array->size();++i){
                const auto& value=(*array)[i];
                if(value.is_array()||value.is_map()){flat=false;break;}
                if(i)out+=", ";
                append_scalar(value);
            }
            if(flat){out+=']';return std::move(out.data);}
            out.data.clear();
        }
    }else if(const auto map=as_map()){
        std::lock_guard lock(concurrency::ContainerLock::get_mutex(map.get()));
        bool flat=true;std::size_t count=0;out+='{';
        for(const auto& [key,value]:*map){
            if(value.is_array()||value.is_map()){flat=false;break;}
            if(count++)out+=", ";
            out+='"';out+=key;out+="\": ";
            append_scalar(value);
        }
        if(flat){out+='}';return std::move(out.data);}
        out.data.clear();
    }
    std::vector<DisplayFrame> stack;
    std::unordered_set<const void*> ancestors;
    std::size_t snapshot_entries=0;constexpr std::size_t max_snapshot_entries=1048576;
    const Value* next=this;
    for(;;){
        if(next){
            if(next->is_array()){
                const auto a=next->as_array();
                if(!a)out+="<null-array>";
                else if(!ancestors.insert(a.get()).second)out+="<cycle>";
                else {
                    DisplayFrame frame;frame.owner=*next;
                    {std::lock_guard lock(concurrency::ContainerLock::get_mutex(a.get()));if(a->size()>max_snapshot_entries-snapshot_entries)throw RuntimeError(Token{TokenType::Identifier,"str",0,0},"container display snapshot exceeds one million entries");snapshot_entries+=a->size();frame.array=*a;}
                    out+='[';stack.push_back(std::move(frame));
                }
            }else if(next->is_map()){
                const auto m=next->as_map();
                if(!m)out+="<null-map>";
                else if(!ancestors.insert(m.get()).second)out+="<cycle>";
                else {
                    DisplayFrame frame;frame.owner=*next;
                    {std::lock_guard lock(concurrency::ContainerLock::get_mutex(m.get()));if(m->size()>max_snapshot_entries-snapshot_entries)throw RuntimeError(Token{TokenType::Identifier,"str",0,0},"container display snapshot exceeds one million entries");snapshot_entries+=m->size();frame.map.reserve(m->size());for(const auto& [key,value]:*m)frame.map.emplace_back(key,value);}
                    out+='{';stack.push_back(std::move(frame));
                }
            }else append_scalar(*next);
            next=nullptr;
        }
        if(stack.empty())return std::move(out.data);
        auto& frame=stack.back();
        if(frame.owner.is_array()){
            if(frame.index<frame.array.size()){
                if(frame.index)out+=", ";
                next=&frame.array[frame.index++];continue;
            }
            out+=']';
        }else{
            if(frame.index<frame.map.size()){
                if(frame.index)out+=", ";
                const auto& [key,value]=frame.map[frame.index++];
                out+='"';out+=key;out+="\": ";next=&value;continue;
            }
            out+='}';
        }
        snapshot_entries-=frame.array.size()+frame.map.size();ancestors.erase(frame.identity());stack.pop_back();
    }
}

// Structural equality remains coinductive. Flat comparisons take a pair
// of striped locks; nested traversal snapshots one pair of containers at
// a time, then releases both locks before descending. No raw iterator
// can be invalidated by a concurrent writer, even on aliased stripes.
bool Value::equal_container(const Value& other) const {
    ContainerReadMutator mutator;
    const auto flat_pair=[](const Value& x,const Value& y)->int {
        if(x.is_array()||x.is_map()||y.is_array()||y.is_map())return -1;
        return x==y?1:0;
    };
    if(is_array()&&other.is_array()){
        const auto a=as_array(),b=other.as_array();if(!a||!b)return !a&&!b;
        const int result=locked_pair(a.get(),b.get(),[&]{
            if(a->size()!=b->size())return 0;
            for(std::size_t i=0;i<a->size();++i){const int eq=flat_pair((*a)[i],(*b)[i]);if(eq!=1)return eq;}
            return 1;
        });
        if(result>=0)return result!=0;
    }else if(is_map()&&other.is_map()){
        const auto a=as_map(),b=other.as_map();if(!a||!b)return !a&&!b;
        const int result=locked_pair(a.get(),b.get(),[&]{
            if(a->size()!=b->size())return 0;
            for(const auto& [key,x]:*a){const auto it=b->find(key);if(it==b->end())return 0;const int eq=flat_pair(x,it->second);if(eq!=1)return eq;}
            return 1;
        });
        if(result>=0)return result!=0;
    }
    std::vector<EqualFrame> stack;
    std::unordered_set<Pair,PairHash> visited;
    // Keep visited identities alive until traversal ends, including frames
    // that have already been popped after comparing all their children.
    std::vector<std::pair<Value,Value>> identities;
    constexpr std::size_t max_pairs=1048576;
    std::size_t active_entries=0;
    // Scalar pairs are compared under the outer locks. A small pointer
    // buffer retains sparse nested pairs without a second scan; dense
    // frames count first and allocate their exact size once. Adjacent
    // repetitions of one identity pair are redundant in this coinductive
    // comparison (visited would skip them after the first).
    const auto identity_pair=[](const Value& x,const Value& y){
        return Pair{x.is_array()?static_cast<const void*>(x.as_array().get()):static_cast<const void*>(x.as_map().get()),
                    y.is_array()?static_cast<const void*>(y.as_array().get()):static_cast<const void*>(y.as_map().get())};
    };
    struct Pending {
        std::array<std::pair<const Value*,const Value*>,16> small{};
        Pair last{nullptr,nullptr};bool have_last=false;std::size_t count=0;
        bool unique(Pair pair){if(have_last&&last==pair)return false;last=pair;have_last=true;return true;}
    };
    const auto inspect=[&](Pending& pending,const Value& x,const Value& y){
        if(x.is_array()!=y.is_array()||x.is_map()!=y.is_map())return false;
        if(!x.is_array()&&!x.is_map())return x==y;
        if(!pending.unique(identity_pair(x,y)))return true;
        if(pending.count==max_pairs-active_entries)throw RuntimeError(Token{TokenType::Identifier,"equality",0,0},"container equality snapshot exceeds one million pairs");
        if(pending.count<pending.small.size())pending.small[pending.count]={&x,&y};
        ++pending.count;return true;
    };
    const auto finish_small=[&](EqualFrame& frame,const Pending& pending){
        frame.elements.reserve(pending.count);active_entries+=pending.count;
        if(pending.count>pending.small.size())return false;
        for(std::size_t i=0;i<pending.count;++i)frame.elements.emplace_back(*pending.small[i].first,*pending.small[i].second);
        return true;
    };
    const Value* a=this;const Value* b=&other;
    for(;;){
        if(a){
            if(a->is_array()||a->is_map()){
                if(a->is_array()!=b->is_array()||a->is_map()!=b->is_map())return false;
                const void* aa=a->is_array()?static_cast<const void*>(a->as_array().get()):static_cast<const void*>(a->as_map().get());
                const void* bb=b->is_array()?static_cast<const void*>(b->as_array().get()):static_cast<const void*>(b->as_map().get());
                if(!aa||!bb){if(aa!=bb)return false;}
                else if(visited.insert({aa,bb}).second){
                    if(visited.size()>max_pairs)throw RuntimeError(Token{TokenType::Identifier,"equality",0,0},"container equality exceeds one million identities");
                    EqualFrame frame;frame.left=*a;frame.right=*b;
                    const bool same=locked_pair(aa,bb,[&]{
                        if(a->is_array()){
                            const auto x=a->as_array(),y=b->as_array();if(x->size()!=y->size())return false;
                            Pending pending;
                            for(std::size_t i=0;i<x->size();++i)if(!inspect(pending,(*x)[i],(*y)[i]))return false;
                            if(!finish_small(frame,pending)){
                                Pending repeat;
                                for(std::size_t i=0;i<x->size();++i){const auto& xv=(*x)[i];const auto& yv=(*y)[i];
                                    if((xv.is_array()||xv.is_map())&&repeat.unique(identity_pair(xv,yv)))frame.elements.emplace_back(xv,yv);
                                }
                            }
                        }else{
                            const auto x=a->as_map(),y=b->as_map();if(x->size()!=y->size())return false;
                            Pending pending;
                            for(const auto& [key,value]:*x){const auto it=y->find(key);if(it==y->end()||!inspect(pending,value,it->second))return false;}
                            if(!finish_small(frame,pending)){
                                Pending repeat;
                                for(const auto& [key,value]:*x)if(value.is_array()||value.is_map()){
                                    const auto& peer=y->find(key)->second;
                                    if(repeat.unique(identity_pair(value,peer)))frame.elements.emplace_back(value,peer);
                                }
                            }
                        }
                        return true;
                    });
                    if(!same)return false;
                    identities.emplace_back(frame.left,frame.right);
                    if(!frame.elements.empty())stack.push_back(std::move(frame));
                }
            }else if(b->is_array()||b->is_map()||*a!=*b)return false;
            a=b=nullptr;
        }
        if(stack.empty())return true;
        auto& frame=stack.back();
        if(frame.index<frame.elements.size()){
            const auto& pair=frame.elements[frame.index++];a=&pair.first;b=&pair.second;continue;
        }
        active_entries-=frame.elements.size();stack.pop_back();
    }
}
} // namespace raven

namespace raven::runtime {
std::string value_type_to_string(const Value& val) {
    return val.type_name();
}
} // namespace raven::runtime
