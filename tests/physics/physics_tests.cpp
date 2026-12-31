#include <gtest/gtest.h>
#include <array>
#include <cmath>
#include <limits>
#include <random>
#include <sstream>

#include "raven/physics/collision.hpp"
#include "raven/interpreter.hpp"
#include "raven/compiler.hpp"
#include "raven/lexer.hpp"
#include "raven/parser.hpp"
#include "raven/vm.hpp"

using namespace raven;
namespace phys=raven::physics;

TEST(PhysicsTest, AabbAndSphereQueriesSupportTwoToFourDimensions) {
    const std::array<double,4> origin{0,0,0,0},one{1,1,1,1},half{.5,.5,.5,.5},
                               two{2,2,2,2},touch_w{0,0,0,1},touch_w_max{1,1,1,2},shift_w{0,0,0,2};
    for(std::size_t n=2;n<=4;++n){
        auto v=[&](const auto& p){return phys::Vector(p.data(),n);};
        EXPECT_TRUE(phys::aabb_overlap({v(origin),v(one)},{v(half),v(two)}));
        EXPECT_FALSE(phys::aabb_overlap({v(origin),v(one)},{v(one),v(two)}));
        EXPECT_TRUE(phys::sphere_overlap(v(origin),1,v(one),1));
    }
    EXPECT_FALSE(phys::aabb_overlap({origin,one},{touch_w,touch_w_max}));
    EXPECT_TRUE(phys::sphere_overlap(origin,1,shift_w,1));
    EXPECT_FALSE(phys::sphere_overlap(origin,.9,shift_w,1));
    const std::array<double,2> tiny{std::numeric_limits<double>::denorm_min(),0},zero{};
    EXPECT_FALSE(phys::sphere_overlap(zero,0,tiny,0));
}

TEST(PhysicsTest, SweptAabbPreventsTunnelingAndDetectsWAxis) {
    const std::array<double,2> amin{0,0},amax{1,1},delta{10,0},bmin{5,-1},bmax{5.1,2};
    auto hit=phys::sweep_aabb({amin,amax},delta,{bmin,bmax});
    ASSERT_TRUE(hit);EXPECT_NEAR(hit->time,.4,1e-12);
    EXPECT_EQ(hit->normal[0],-1);EXPECT_EQ(hit->normal[1],0);
    EXPECT_FALSE(hit->started_overlapping);EXPECT_EQ(hit->penetration,0);
    const std::array<double,2> left_min{7,0},left_max{8,1},left_delta{-4,0};
    hit=phys::sweep_aabb({left_min,left_max},left_delta,{bmin,bmax});
    ASSERT_TRUE(hit);EXPECT_NEAR(hit->time,.475,1e-12);EXPECT_EQ(hit->normal[0],1);

    const std::array<double,3> a3{0,0,0},a3max{1,1,1},d3{0,0,5},b3{0,0,3},b3max{1,1,4};
    hit=phys::sweep_aabb({a3,a3max},d3,{b3,b3max});
    ASSERT_TRUE(hit);EXPECT_DOUBLE_EQ(hit->time,.4);EXPECT_EQ(hit->normal[2],-1);
    const std::array<double,4> a4{0,0,0,0},a4max{1,1,1,1},d4{0,0,0,4},b4{0,0,0,3},b4max{1,1,1,4};
    hit=phys::sweep_aabb({a4,a4max},d4,{b4,b4max});
    ASSERT_TRUE(hit);EXPECT_DOUBLE_EQ(hit->time,.5);EXPECT_EQ(hit->normal[3],-1);
    EXPECT_EQ(hit->normal[0],0);
}

TEST(PhysicsTest, InitialOverlapAndTouchingHaveDefinedSemantics) {
    const std::array<double,2> a{0,0},a1{1,1},b{1,0},b1{2,1},inside{.75,0},inside_max{2,1};
    const std::array<double,2> right{1,0},left{-1,0},down{0,1},zero{};
    auto hit=phys::sweep_aabb({a,a1},right,{b,b1});
    ASSERT_TRUE(hit);EXPECT_DOUBLE_EQ(hit->time,0);EXPECT_EQ(hit->normal[0],-1);
    EXPECT_FALSE(phys::sweep_aabb({a,a1},left,{b,b1}));
    EXPECT_FALSE(phys::sweep_aabb({a,a1},down,{b,b1}));
    EXPECT_FALSE(phys::sweep_aabb({a,a1},zero,{b,b1}));
    hit=phys::sweep_aabb({a,a1},zero,{inside,inside_max});
    ASSERT_TRUE(hit);EXPECT_TRUE(hit->started_overlapping);
    EXPECT_DOUBLE_EQ(hit->penetration,.25);EXPECT_EQ(hit->normal[0],-1);
    const std::array<double,2> small_min{2,2},small_max{3,3},big_min{-1,-1},big_max{9,9};
    hit=phys::sweep_aabb({small_min,small_max},zero,{big_min,big_max});
    ASSERT_TRUE(hit);EXPECT_DOUBLE_EQ(hit->penetration,4);EXPECT_EQ(hit->normal[0],-1);
    const std::array<double,2> far_min{2,0},far_max{3,1};
    hit=phys::sweep_aabb({a,a1},right,{far_min,far_max});
    ASSERT_TRUE(hit);EXPECT_DOUBLE_EQ(hit->time,1);
    const std::array<double,2> corner_min{2,0},corner_max{3,1},diagonal{2,2};
    EXPECT_FALSE(phys::sweep_aabb({a,a1},diagonal,{corner_min,corner_max})); // only corner graze
}

TEST(PhysicsTest, BounceAndValidation) {
    const std::array<double,3> velocity{2,-6,1},normal{0,2,0};
    EXPECT_EQ(phys::bounce(velocity,normal,.5),(std::vector<double>{2,3,1}));
    EXPECT_EQ(phys::bounce(velocity,normal,0),(std::vector<double>{2,0,1}));
    const std::array<double,3> away{2,6,1};
    EXPECT_EQ(phys::bounce(away,normal,1),(std::vector<double>{2,6,1}));
    const std::array<double,2> a{0,0},b{1,1},nan{NAN,0},huge{1e10,0},zero{};
    EXPECT_THROW(phys::aabb_overlap({a,b},{a,a}),std::runtime_error);
    EXPECT_THROW(phys::sphere_overlap(a,1,normal,1),std::runtime_error);
    EXPECT_THROW(phys::sphere_overlap(a,-1,b,1),std::runtime_error);
    EXPECT_THROW(phys::sweep_aabb({a,b},nan,{a,b}),std::runtime_error);
    EXPECT_THROW(phys::sweep_aabb({a,b},huge,{a,b}),std::runtime_error);
    EXPECT_THROW(phys::bounce(a,zero,.5),std::runtime_error);
    EXPECT_THROW(phys::bounce(a,b,1.1),std::runtime_error);
    const std::array<double,2> tiny{std::numeric_limits<double>::denorm_min(),0},in{-3,4};
    EXPECT_EQ(phys::bounce(in,tiny,1),(std::vector<double>{3,4}));
}

TEST(PhysicsTest, DeterministicRandomSweepsAgreeWithIndependentSlabs) {
    std::mt19937 rng(0x52564e);
    for(int trial=0;trial<5000;++trial){
        const std::size_t n=2+trial%3;
        std::vector<double> amin(n),amax(n),bmin(n),bmax(n),delta(n);
        long double first=-1e30L,last=1e30L;
        bool can_hit=true,initial=true;
        for(std::size_t i=0;i<n;++i){
            amin[i]=int(rng()%61)-30;amax[i]=amin[i]+1+rng()%5;
            bmin[i]=int(rng()%61)-30;bmax[i]=bmin[i]+1+rng()%5;
            delta[i]=int(rng()%201)-100;
            const bool overlap=amax[i]>bmin[i]&&amin[i]<bmax[i];
            initial&=overlap;
            if(delta[i]==0){can_hit&=overlap;continue;}
            // Independent center/half-extent Minkowski interval.
            long double center_delta=(bmin[i]+bmax[i]-amin[i]-amax[i])/2;
            long double extent=(bmax[i]-bmin[i]+amax[i]-amin[i])/2;
            long double p=(center_delta-extent)/delta[i],q=(center_delta+extent)/delta[i];
            first=std::max(first,std::min(p,q));last=std::min(last,std::max(p,q));
        }
        auto hit=phys::sweep_aabb({amin,amax},delta,{bmin,bmax});
        const bool expected=initial||(can_hit&&first>=0&&first<=1&&first<last&&last>0);
        ASSERT_EQ(bool(hit),expected)<<"trial "<<trial;
        if(!hit)continue;
        EXPECT_EQ(hit->started_overlapping,initial);
        if(!initial){
            EXPECT_NEAR(hit->time,static_cast<double>(first),1e-12);
            double dot=0,length=0;
            for(std::size_t i=0;i<n;++i){dot+=hit->normal[i]*delta[i];length+=hit->normal[i]*hit->normal[i];}
            EXPECT_LT(dot,0);EXPECT_DOUBLE_EQ(length,1);
        }
    }
}

TEST(PhysicsTest, BuiltinsMatchInterpreterAndCorvus) {
    const std::string source=R"(
        println(phys_aabb_overlap([0,0],[2,2],[1,0],[3,2]));
        println(phys_aabb_overlap([0,0],[1,1],[1,0],[2,1]));
        println(phys_sphere_overlap([0,0,0,0],1,[0,0,0,2],1));
        let hit=phys_sweep_aabb([0,0,0,0],[1,1,1,1],[0,0,0,4],[0,0,0,3],[1,1,1,4]);
        println(hit.time);
        println(hit.normal);
        println(hit.started_overlapping);
        println(phys_bounce([2,-6,1],[0,1,0],0.5));
        println(phys_sweep_aabb([0,0],[1,1],[-1,0],[2,0],[3,1]));
    )";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"true\nfalse\ntrue\n0.5\n[0, 0, 0, -1]\nfalse\n[2, 3, 1]\nnil\n");
    EXPECT_EQ(bytecode.str(),ast.str());
}
