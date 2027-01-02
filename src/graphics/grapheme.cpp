#include "raven/graphics/grapheme.hpp"
#include "grapheme_tables.hpp"

#include <algorithm>
#include <cstdint>
#include <stdexcept>

namespace raven::graphics::grapheme {
namespace {

enum class GCB : std::uint8_t {
    Other=0,CR,LF,Control,Extend,ZWJ,RI,Prepend,SpacingMark,L,V,T,LV,LVT
};
enum class InCB : std::uint8_t {None=0,Consonant,Extend,Linker};
struct Properties {GCB gcb;bool pictographic;InCB incb;};
Properties properties(std::uint32_t cp){
    if(cp<128)return {cp==13?GCB::CR:cp==10?GCB::LF:(cp<32||cp==127)?GCB::Control:GCB::Other,false,InCB::None};
    std::uint32_t flags=0;
    const auto& table=data::properties;
    auto it=std::upper_bound(table.begin(),table.end(),cp,
        [](std::uint32_t value,const data::Range& r){return value<r.first;});
    if(it!=table.begin()){
        --it;
        if(cp<=(it->end_flags&0x1fffffu))flags=it->end_flags>>21;
    }
    auto gcb=static_cast<GCB>(flags&15u);
    if(cp>=0xac00&&cp<=0xd7a3)gcb=(cp-0xac00)%28==0?GCB::LV:GCB::LVT;
    return {gcb,(flags&16u)!=0,static_cast<InCB>((flags>>5)&3u)};
}
bool control(GCB g){return g==GCB::CR||g==GCB::LF||g==GCB::Control;}
struct Scalar {std::uint32_t cp;std::size_t width;};
Scalar decode(std::string_view text,std::size_t pos){
    const auto first=static_cast<unsigned char>(text[pos]);
    std::uint32_t cp=first,min=0;std::size_t width=1;
    if(first>=0xc2&&first<=0xdf){width=2;cp=first&31u;min=0x80;}
    else if(first>=0xe0&&first<=0xef){width=3;cp=first&15u;min=0x800;}
    else if(first>=0xf0&&first<=0xf4){width=4;cp=first&7u;min=0x10000;}
    else if(first>=0x80)throw std::runtime_error("Invalid grapheme UTF-8.");
    if(width>text.size()-pos)throw std::runtime_error("Truncated grapheme UTF-8.");
    for(std::size_t n=1;n<width;++n){
        const auto c=static_cast<unsigned char>(text[pos+n]);
        if((c&0xc0)!=0x80)throw std::runtime_error("Invalid grapheme UTF-8 continuation.");
        cp=(cp<<6)|(c&63u);
    }
    if(cp<min||cp>0x10ffff||(cp>=0xd800&&cp<=0xdfff))
        throw std::runtime_error("Invalid grapheme Unicode scalar.");
    return {cp,width};
}

// UAX #29 default extended grapheme clusters. Maintain the limited
// left context for GB9c, GB11, GB12/13, so scanning is linear and no
// lookbehind buffers or per-cluster allocations are required.
class Scanner {
    std::string_view text;
    std::size_t pos=0;
    bool started=false,finished=false,has_previous=false;
    GCB previous=GCB::Other;
    bool ep_extend=false,zwj_after_ep=false,ri_odd=false;
    enum class Indic {None,Consonant,Linked} indic=Indic::None;

    bool boundary(Properties p) const{
        const auto current=p.gcb;
        if(previous==GCB::CR&&current==GCB::LF)return false; // GB3
        if(control(previous)||control(current))return true; // GB4/5
        if(previous==GCB::L&&(current==GCB::L||current==GCB::V||current==GCB::LV||current==GCB::LVT))
            return false; // GB6
        if((previous==GCB::LV||previous==GCB::V)&&(current==GCB::V||current==GCB::T))return false; // GB7
        if((previous==GCB::LVT||previous==GCB::T)&&current==GCB::T)return false; // GB8
        if(current==GCB::Extend||current==GCB::ZWJ||current==GCB::SpacingMark)return false; // GB9/9a
        if(previous==GCB::Prepend)return false; // GB9b
        if(p.incb==InCB::Consonant&&indic==Indic::Linked)return false; // GB9c
        if(p.pictographic&&previous==GCB::ZWJ&&zwj_after_ep)return false; // GB11
        if(previous==GCB::RI&&current==GCB::RI&&ri_odd)return false; // GB12/13
        return true; // GB999
    }
    void consume(Properties p){
        zwj_after_ep=p.gcb==GCB::ZWJ&&ep_extend;
        ep_extend=p.pictographic||(p.gcb==GCB::Extend&&ep_extend);
        ri_odd=p.gcb==GCB::RI?!ri_odd:false;
        if(p.incb==InCB::Consonant)indic=Indic::Consonant;
        else if(p.incb==InCB::Linker){if(indic!=Indic::None)indic=Indic::Linked;}
        else if(p.incb!=InCB::Extend)indic=Indic::None;
        previous=p.gcb;has_previous=true;
    }
public:
    explicit Scanner(std::string_view value):text(value){}
    bool next_boundary(std::size_t& byte){
        if(!started){started=true;byte=0;return true;} // GB1
        while(pos<text.size()){
            const auto start=pos;
            auto scalar=decode(text,pos);pos+=scalar.width;
            const auto p=properties(scalar.cp);
            const bool split=has_previous&&boundary(p);
            consume(p);
            if(split){byte=start;return true;}
        }
        if(!finished&&!text.empty()){finished=true;byte=text.size();return true;} // GB2
        return false;
    }
};
}
std::vector<std::size_t> boundaries(std::string_view text){
    Scanner scanner(text);std::vector<std::size_t> result;std::size_t byte;
    while(scanner.next_boundary(byte))result.push_back(byte);
    return result;
}
std::size_t count(std::string_view text){
    Scanner scanner(text);std::size_t byte,n=0;
    while(scanner.next_boundary(byte))++n;
    return n-1; // Scanner always emits offset zero.
}
std::string_view slice(std::string_view text,std::size_t start,std::size_t end){
    Scanner scanner(text);std::size_t byte,index=0,first=text.size(),last=text.size();
    // Only the two requested offsets are retained. Even an empty or
    // reversed range scans the input to preserve strict UTF-8 semantics.
    while(scanner.next_boundary(byte)){
        if(index==start)first=byte;
        if(index==end)last=byte;
        ++index;
    }
    if(last<first)return text.substr(first,0);
    return text.substr(first,last-first);
}
std::vector<std::size_t> bounded_boundaries(std::string_view text,std::size_t max_clusters){
    Scanner scanner(text);std::vector<std::size_t> result;std::size_t byte;
    while(scanner.next_boundary(byte)){
        if(result.size()>max_clusters)throw std::runtime_error("Grapheme result exceeds cluster limit.");
        result.push_back(byte);
    }
    return result;
}
std::size_t previous(std::string_view text,std::size_t byte){
    byte=std::min(byte,text.size());Scanner scanner(text);std::size_t offset,last=0;
    while(scanner.next_boundary(offset)){if(offset>=byte)break;last=offset;}
    return last;
}
std::size_t next(std::string_view text,std::size_t byte){
    byte=std::min(byte,text.size());Scanner scanner(text);std::size_t offset;
    while(scanner.next_boundary(offset))if(offset>byte)return offset;
    return text.size();
}
std::size_t at_or_after(std::string_view text,std::size_t byte){
    byte=std::min(byte,text.size());Scanner scanner(text);std::size_t offset;
    while(scanner.next_boundary(offset))if(offset>=byte)return offset;
    return text.size();
}
}
