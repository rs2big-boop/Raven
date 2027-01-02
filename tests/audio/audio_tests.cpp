#include <gtest/gtest.h>
#include "raven/audio/device.hpp"
#include "raven/interpreter.hpp"
#include "raven/compiler.hpp"
#include "raven/lexer.hpp"
#include "raven/parser.hpp"
#include "raven/vm.hpp"
#include "raven/bytecode_serializer.hpp"
#include <array>
#include <random>
#include <sstream>
using namespace raven;
namespace a=raven::audio;
TEST(AudioTest, StereoResampleLoopGainPanAndClipping){
    a::Mixer m;auto c=m.add({24000,1,{0,1000,-1000}});
    auto voice=m.play(c);std::array<std::int16_t,12> out{};m.mix(out);
    EXPECT_EQ(out,(std::array<std::int16_t,12>{0,0,500,500,1000,1000,0,0,-1000,-1000,-1000,-1000}));EXPECT_FALSE(m.playing(voice));
    auto v=m.play(c,500,1000,true);std::array<std::int16_t,14> pan{};m.mix(pan);
    EXPECT_EQ(pan,(std::array<std::int16_t,14>{0,0,0,250,0,500,0,0,0,-500,0,-250,0,0}));
    EXPECT_TRUE(m.stop(v));EXPECT_FALSE(m.stop(v));m.remove(c);EXPECT_EQ(m.stats().clip_bytes,0);
    c=m.add({192000,2,{30000,-30000,2,3,4,5,6,7}});m.play(c);m.play(c);
    std::array<std::int16_t,4> clipping{};m.mix(clipping);EXPECT_EQ(clipping,(std::array<std::int16_t,4>{32767,-32768,0,0}));
}
TEST(AudioTest, SplitMixEqualsOneBlockAndBudgets){
    a::Mixer one,split; a::Clip clip{44100,2,{0,30000,100,-200,500,-1000}};
    auto x=one.add(clip),y=split.add(std::move(clip));
    for(unsigned i=0;i<a::max_voices;++i){one.play(x,1000,i%2?700:-500,true);split.play(y,1000,i%2?700:-500,true);}
    EXPECT_THROW(one.play(x),std::runtime_error);
    std::vector<std::int16_t> lhs(8192),rhs(8192);one.mix(lhs);split.mix(std::span(rhs).first(1000));split.mix(std::span(rhs).subspan(1000));EXPECT_EQ(lhs,rhs);
    EXPECT_THROW(one.mix(std::span(lhs).first(1)),std::runtime_error);
    one.remove(x);EXPECT_EQ(one.stats().voices,0);EXPECT_EQ(one.stats().clip_bytes,0);
    EXPECT_THROW(one.add({1,1,{0}}),std::runtime_error);
    EXPECT_THROW(one.add({48000,2,{0}}),std::runtime_error);
    EXPECT_THROW(one.add({48000,1,std::vector<std::int16_t>(a::max_clip_bytes/2+1)}),std::runtime_error);
}
TEST(AudioTest, WavBoundsAndMutation){
    const std::vector<std::uint8_t> wav={'R','I','F','F',40,0,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,1,0,1,0,0x80,0xbb,0,0,0,0x77,1,0,2,0,16,0,'d','a','t','a',4,0,0,0,0,128,255,127};
    auto clip=a::decode_wav(wav);EXPECT_EQ(clip.rate,48000);EXPECT_EQ(clip.channels,1);EXPECT_EQ(clip.pcm,(std::vector<std::int16_t>{-32768,32767}));
    for(size_t n=0;n<wav.size();++n)EXPECT_THROW(a::decode_wav(std::span(wav).first(n)),std::runtime_error);
    auto unknown=wav;unknown.insert(unknown.begin()+12,{'J','U','N','K',1,0,0,0,12,0});unknown[4]+=10;
    EXPECT_EQ(a::decode_wav(unknown).pcm,clip.pcm);unknown.pop_back();EXPECT_THROW(a::decode_wav(unknown),std::runtime_error);
    std::mt19937 gen(123);
    for(int i=0;i<2000;++i){auto b=wav;for(unsigned j=0;j<1+gen()%5;++j)b[gen()%b.size()]^=gen()%256;
        try{auto x=a::decode_wav(b);EXPECT_GT(x.frames(),0);}catch(const std::runtime_error&){}
    }
}
TEST(AudioTest, HeadlessMixerHandleAndScriptParity){
    const std::string src=R"RVN(
        let h=audio_open(false);let c=audio_pcm(h,24000,1,[0,1000,-1000]);let v=audio_play(h,c,1000,0,false);
        println(audio_render(h,6));println(audio_playing(h,v));
        let repeating=audio_play(h,c,500,1000,true);println(audio_render(h,7));println(audio_stop(h,repeating));
        audio_unload(h,c);println(audio_stats(h).clips,audio_stats(h).voices,audio_stats(h).frames_mixed);audio_close(h);
    )RVN";
    Lexer lex(src);Parser parser(lex.tokenize());auto stmts=parser.parse();ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(stmts);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts))<<compiler.error_message();
    std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));Chunk loaded;bytes.seekg(0);ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(out.str(),"[0, 0, 500, 500, 1000, 1000, 0, 0, -1000, -1000, -1000, -1000]\nfalse\n[0, 0, 0, 250, 0, 500, 0, 0, 0, -500, 0, -250, 0, 0]\ntrue\n0 0 13\n");EXPECT_EQ(ast.str(),out.str());
    std::array<a::Handle,a::max_mixers> hs{};for(auto& h:hs)h=a::open(false);
    EXPECT_THROW(a::open(false),std::runtime_error);
    EXPECT_THROW(a::pump(hs[0]),std::runtime_error);
    for(auto h:hs)a::close(h);
    EXPECT_THROW(a::stats(hs[0]),std::runtime_error);
}
