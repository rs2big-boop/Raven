#include "raven/audio/mixer.hpp"
#include <algorithm>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <utility>

namespace raven::audio {
namespace {
using Bytes=std::span<const std::uint8_t>;
std::uint16_t le16(Bytes b,std::size_t p){return std::uint16_t(b[p])|(std::uint16_t(b[p+1])<<8);}
std::uint32_t le32(Bytes b,std::size_t p){return std::uint32_t(le16(b,p))|(std::uint32_t(le16(b,p+2))<<16);}
bool tag(Bytes b,std::size_t p,const char* s){return b[p]==s[0]&&b[p+1]==s[1]&&b[p+2]==s[2]&&b[p+3]==s[3];}
constexpr auto max_wav_bytes=max_clip_bytes+65536u;
[[noreturn]] void bad(){throw std::runtime_error("Invalid or unsupported PCM WAV.");}
bool valid_format(std::uint32_t rate,std::uint16_t channels){return rate>=8000&&rate<=192000&&(channels==1||channels==2);}
Handle take_id(Handle& next){
    if(next>0x7fffffff)throw std::runtime_error("Audio handle space exhausted.");
    return next++;
}
std::int16_t clamp_sample(std::int64_t n){return static_cast<std::int16_t>(std::clamp<std::int64_t>(n,-32768,32767));}
}
Clip decode_wav(Bytes b){
    if(b.size()<12||b.size()>max_wav_bytes||!tag(b,0,"RIFF")||!tag(b,8,"WAVE"))bad();
    const auto end=std::uint64_t(le32(b,4))+8;
    if(end!=b.size())bad();
    bool fmt=false,found_data=false;
    std::uint32_t rate=0;std::uint16_t channels=0;
    Bytes samples;
    for(std::size_t p=12;p<b.size();){
        if(b.size()-p<8)bad();
        const auto n=std::size_t(le32(b,p+4)),start=p+8;
        if(n>b.size()-start||n%2>b.size()-start-n)bad();
        if(tag(b,p,"fmt ")){
            if(fmt||n<16||le16(b,start)!=1||le16(b,start+14)!=16)bad();
            channels=le16(b,start+2);rate=le32(b,start+4);
            if(!valid_format(rate,channels)||le16(b,start+12)!=channels*2u||le32(b,start+8)!=rate*channels*2u)bad();
            fmt=true;
        }else if(tag(b,p,"data")){
            if(found_data||n>max_clip_bytes)bad();
            samples=b.subspan(start,n);found_data=true;
        }
        p=start+n+(n%2);
    }
    if(!fmt||!found_data||samples.empty()||samples.size()%(channels*2u))bad();
    Clip clip{rate,channels,{}};clip.pcm.resize(samples.size()/2);
    for(std::size_t i=0;i<clip.pcm.size();++i){
        auto u=le16(samples,i*2);clip.pcm[i]=static_cast<std::int16_t>(u<32768?int(u):int(u)-65536);
    }
    return clip;
}
Clip load_wav(const std::string& path){
    if(path.find('\0')!=std::string::npos)bad();
    std::ifstream f(path,std::ios::binary|std::ios::ate);
    const auto size=f.tellg();
    if(!f||size<0||static_cast<std::uint64_t>(size)>max_wav_bytes)bad();
    std::vector<std::uint8_t> b(static_cast<std::size_t>(size));
    f.seekg(0);
    if(!f.read(reinterpret_cast<char*>(b.data()),static_cast<std::streamsize>(b.size())))bad();
    return decode_wav(b);
}
Handle Mixer::add(Clip clip){
    if(!valid_format(clip.rate,clip.channels)||clip.pcm.empty()||clip.pcm.size()%clip.channels)
        throw std::runtime_error("Invalid audio clip.");
    const auto bytes=clip.pcm.capacity()*sizeof(std::int16_t);
    if(clips_.size()>=max_clips||bytes>max_clip_bytes-clip_bytes_)throw std::runtime_error("Audio clip budget exceeded.");
    const auto id=take_id(next_clip_);clips_.emplace(id,std::move(clip));clip_bytes_+=bytes;
    return id;
}
void Mixer::remove(Handle id){
    auto it=clips_.find(id);if(it==clips_.end())throw std::runtime_error("Invalid audio clip handle.");
    for(auto& v:voices_)if(v.id&&v.clip==id)v={};
    clip_bytes_-=it->second.pcm.capacity()*sizeof(std::int16_t);clips_.erase(it);
}
Handle Mixer::play(Handle id,int gain,int pan,bool loop){
    const auto it=clips_.find(id);
    if(it==clips_.end()||gain<0||gain>1000||pan<-1000||pan>1000)throw std::runtime_error("Invalid audio play parameters.");
    const auto pos=std::find_if(voices_.begin(),voices_.end(),[](const auto& v){return !v.id;});
    if(pos==voices_.end())throw std::runtime_error("Audio voice budget exceeded.");
    const auto voice=take_id(next_voice_);
    *pos={voice,id,&it->second,0,gain*(1000-std::max(0,pan)),gain*(1000+std::min(0,pan)),loop};
    return voice;
}
bool Mixer::stop(Handle id)noexcept{
    if(!id)return false;
    for(auto& v:voices_)if(v.id==id){v={};return true;}
    return false;
}
bool Mixer::playing(Handle id)const noexcept{
    return id&&std::any_of(voices_.begin(),voices_.end(),[id](const auto& v){return v.id==id;});
}
void Mixer::mix(std::span<std::int16_t> stereo){
    if(stereo.size()%2||stereo.size()/2>max_mix_frames)throw std::runtime_error("Invalid audio mix frame count.");
    // Accumulate with headroom; clamp only once, so voice ordering does not
    // change clipping. The scale is 1e6 (per-mille gain and pan).
    std::array<std::int64_t,max_mix_frames*2> acc;
    std::fill_n(acc.begin(),stereo.size(),0);
    const auto frames=stereo.size()/2;
    for(auto& v:voices_){
        if(!v.id)continue;
        const auto& clip=*v.data;
        const auto count=clip.frames();
        auto position=std::size_t(v.phase/mixer_rate);
        auto fraction=std::uint32_t(v.phase%mixer_rate);
        const auto whole_step=clip.rate/mixer_rate,frac_step=clip.rate%mixer_rate;
        // Common native-rate clips never need interpolation or a per-frame
        // division. Other rates use an exact integer phase accumulator.
        const auto sample=[&](std::size_t p,std::size_t next,std::size_t ch){
            const auto a=std::int64_t(clip.pcm[p*clip.channels+ch]);
            if(!fraction)return a;
            const auto b=std::int64_t(clip.pcm[next*clip.channels+ch]);
            return (a*(mixer_rate-fraction)+b*fraction)/mixer_rate;
        };
        for(std::size_t i=0;i<frames;++i){
            if(position>=count){
                if(!v.loop){v={};break;}
                position%=count;
            }
            const auto next=position+1<count?position+1:(v.loop?0:position);
            const auto l=sample(position,next,0);
            acc[i*2]+=l*v.left;
            acc[i*2+1]+=(clip.channels==1?l:sample(position,next,1))*v.right;
            position+=whole_step;
            fraction+=frac_step;
            if(fraction>=mixer_rate){fraction-=mixer_rate;++position;}
        }
        if(v.id){
            if(!v.loop&&position>=count)v={};
            else v.phase=std::uint64_t(position)*mixer_rate+fraction;
        }
    }
    for(std::size_t i=0;i<stereo.size();++i)stereo[i]=clamp_sample(acc[i]/1000000);
    if(frames_mixed_>std::numeric_limits<std::uint64_t>::max()-frames)frames_mixed_=std::numeric_limits<std::uint64_t>::max();
    else frames_mixed_+=frames;
}
MixerStats Mixer::stats()const noexcept{
    return {clips_.size(),static_cast<std::size_t>(std::count_if(voices_.begin(),voices_.end(),[](const auto& v){return v.id!=0;})),clip_bytes_,frames_mixed_};
}
}
