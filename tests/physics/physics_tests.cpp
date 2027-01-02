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

TEST(PhysicsTest, SweptSpheresBlockContinuousMotionInTwoToFourDimensions){
    std::array<double,4> a{},b{},d{},zero{};
    for(std::size_t n=2;n<=4;++n){
        a.fill(0);b.fill(0);d.fill(0);b[n-1]=5;d[n-1]=8;
        auto v=[&](const auto& p){return phys::Vector(p.data(),n);};
        auto hit=phys::sweep_sphere(v(a),.5,v(d),v(b),.5);
        ASSERT_TRUE(hit);EXPECT_NEAR(hit->time,.5,1e-12);EXPECT_NEAR(hit->normal[n-1],-1,1e-12);
        EXPECT_FALSE(hit->started_overlapping);EXPECT_EQ(hit->penetration,0);
        for(std::size_t i=0;i<n-1;++i)EXPECT_NEAR(hit->normal[i],0,1e-12);
        d[n-1]=4;hit=phys::sweep_sphere(v(a),.5,v(d),v(b),.5);
        ASSERT_TRUE(hit);EXPECT_NEAR(hit->time,1,1e-12);
        b[n-1]=.75;hit=phys::sweep_sphere(v(a),.5,v(zero),v(b),.5);
        ASSERT_TRUE(hit);EXPECT_TRUE(hit->started_overlapping);EXPECT_NEAR(hit->penetration,.25,1e-12);
        hit=phys::sweep_sphere(v(a),.5,v(zero),v(a),.5);
        ASSERT_TRUE(hit);EXPECT_EQ(hit->normal[0],-1);EXPECT_DOUBLE_EQ(hit->penetration,1);
    }
}

TEST(PhysicsTest, SweptSphereTangencyOverlapAndExtremeScales){
    const std::array<double,2> a{0,0},touch{2,0},inside{1.5,0},tangent{5,2},right{10,0},left{-10,0},up{0,10},zero{};
    auto hit=phys::sweep_sphere(a,1,right,touch,1);ASSERT_TRUE(hit);EXPECT_EQ(hit->time,0);
    EXPECT_FALSE(phys::sweep_sphere(a,1,left,touch,1));EXPECT_FALSE(phys::sweep_sphere(a,1,up,touch,1));
    EXPECT_FALSE(phys::sweep_sphere(a,1,zero,touch,1));EXPECT_FALSE(phys::sweep_sphere(a,1,right,tangent,1));
    hit=phys::sweep_sphere(a,1,left,inside,1);ASSERT_TRUE(hit);EXPECT_TRUE(hit->started_overlapping);EXPECT_DOUBLE_EQ(hit->penetration,.5);
    EXPECT_FALSE(phys::sweep_sphere(a,0,right,touch,0));
    EXPECT_THROW(phys::sweep_sphere(a,-1,right,touch,1),std::runtime_error);
    const std::array<double,2> far{1e9,0},fast{1e9,0};hit=phys::sweep_sphere(a,1e-8,fast,far,1e-8);
    ASSERT_TRUE(hit);EXPECT_NEAR(hit->time,1,1e-12);EXPECT_NEAR(hit->normal[0],-1,1e-12);
    const std::array<double,2> small{5e-200,0},smallstep{8e-200,0};
    hit=phys::sweep_sphere(a,5e-201,smallstep,small,5e-201);
    ASSERT_TRUE(hit);EXPECT_NEAR(hit->time,.5,1e-12);EXPECT_NEAR(hit->normal[0],-1,1e-12);
    const std::array<double,2> endpoint{3,4},endpoint_step{2.4,3.2};
    hit=phys::sweep_sphere(a,.5,endpoint_step,endpoint,.5);
    ASSERT_TRUE(hit);EXPECT_NEAR(hit->time,1,1e-12);
    const double denorm=std::numeric_limits<double>::denorm_min();
    const std::array<double,2> subnormal_center{denorm,denorm};
    hit=phys::sweep_sphere(a,denorm,zero,subnormal_center,denorm);
    ASSERT_TRUE(hit);EXPECT_TRUE(hit->started_overlapping);
    EXPECT_NEAR(std::hypot(hit->normal[0],hit->normal[1]),1,1e-12);
    const std::array<double,2> near_tangent{5,std::nextafter(2.0,0.0)};
    hit=phys::sweep_sphere(a,1,right,near_tangent,1);
    ASSERT_TRUE(hit);EXPECT_NEAR(hit->time,.5,1e-6);
}

TEST(PhysicsTest, RandomSphereSweepsAgreeWithIndependentQuadratic){
    std::mt19937 rng(0xB411);
    std::uniform_real_distribution<double> point(-10,10),motion(-20,20),radii(.1,5);
    for(int t=0;t<12000;++t){
        const std::size_t n=2+t%3;
        std::vector<double>a(n),b(n),d(n);
        const double ra=radii(rng),rb=radii(rng);
        long double aa=0,bb=0,cc=-static_cast<long double>(ra+rb)*(ra+rb);
        for(std::size_t i=0;i<n;++i){
            a[i]=point(rng);b[i]=point(rng);d[i]=motion(rng);
            const long double q=static_cast<long double>(a[i])-b[i];
            aa+=static_cast<long double>(d[i])*d[i];bb+=q*d[i];cc+=q*q;
        }
        const long double disc=bb*bb-aa*cc;
        long double first=100;
        if(cc<0)first=0;
        else if(bb<0&&disc>0)first=(-bb-std::sqrt(disc))/aa;
        const bool expected=first>=0&&first<=1;
        auto hit=phys::sweep_sphere(a,ra,d,b,rb);
        ASSERT_EQ(bool(hit),expected)<<t;
        if(hit){
            EXPECT_NEAR(hit->time,static_cast<double>(first),1e-12)<<t;
            EXPECT_EQ(hit->started_overlapping,cc<0);
            double length=0,contact=0,dot=0;
            for(std::size_t i=0;i<n;++i){length+=hit->normal[i]*hit->normal[i];dot+=hit->normal[i]*d[i];contact=std::hypot(contact,a[i]-b[i]+hit->time*d[i]);}
            EXPECT_NEAR(length,1,1e-12);
            if(!hit->started_overlapping){EXPECT_LT(dot,0);EXPECT_NEAR(contact,ra+rb,1e-10);}
        }
    }
}

TEST(PhysicsTest, SweptSphereBuiltinsMatchInterpreterAndCorvus){
    const std::string source=R"(
        let h=phys_sweep_sphere([0,0],0.5,[8,0],[5,0],0.5);
        println(h.time,h.normal,h.started_overlapping);println(phys_bounce([8,0],h.normal,1));
        let h4=phys_sweep_sphere([0,0,0,0],0.5,[0,0,0,8],[0,0,0,5],0.5);
        println(h4.time,h4.normal);
        println(phys_sweep_sphere([0,0],1,[10,0],[5,2],1));
        let overlap=phys_sweep_sphere([0,0],1,[0,0],[1.5,0],1);
        println(overlap.penetration,overlap.started_overlapping);
    )";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"0.5 [-1, 0] false\n[-8, 0]\n0.5 [0, 0, 0, -1]\nnil\n0.5 true\n");
    EXPECT_EQ(bytecode.str(),ast.str());
}

TEST(PhysicsTest, BroadphaseMatchesBruteForceAcrossDimensionsAndBudgets) {
    namespace phys=raven::physics;
    std::mt19937 rng(8023);
    for(std::size_t dims=2;dims<=4;++dims)for(int run=0;run<100;++run){
        const int n=1+rng()%180;std::vector<phys::AabbBounds> boxes(n);
        for(auto& b:boxes)for(std::size_t k=0;k<dims;++k){b.min[k]=int(rng()%100)-50;b.max[k]=b.min[k]+1+rng()%20;}
        std::vector<phys::OverlapPair> expected;
        for(std::uint32_t i=0;i<boxes.size();++i)for(std::uint32_t j=i+1;j<boxes.size();++j){
            bool hit=true;
            for(std::size_t k=0;k<dims;++k)hit=hit&&boxes[i].min[k]<boxes[j].max[k]&&boxes[j].min[k]<boxes[i].max[k];
            if(hit)expected.emplace_back(i,j);
        }
        ASSERT_EQ(phys::aabb_pairs(boxes,dims),expected);
    }
    std::vector<phys::AabbBounds> sparse(60000);
    for(std::size_t i=0;i<sparse.size();++i){sparse[i].min={-100,double(i)*2,0,0};sparse[i].max={100,double(i)*2+1,1,1};}
    EXPECT_TRUE(phys::aabb_pairs(sparse,4).empty());
    std::vector<phys::AabbBounds> dense(7000,phys::AabbBounds{{0,0,0,0},{1,1,1,1}});
    EXPECT_THROW(phys::aabb_pairs(dense,4),std::runtime_error);
    dense.resize(800);EXPECT_THROW(phys::aabb_pairs(dense,2),std::runtime_error);
    dense.resize(700);EXPECT_EQ(phys::aabb_pairs(dense,2).size(),700u*699/2);
    dense.resize(1);dense[0].max[0]=std::numeric_limits<double>::infinity();EXPECT_THROW(phys::aabb_pairs(dense,2),std::runtime_error);
    EXPECT_THROW(phys::aabb_pairs({},1),std::runtime_error);
    const phys::AabbBounds a{{0,0,0,0},{1,1,1,1}},b{{1,0,0,0},{2,1,1,1}},c{{0.5,0,0,0},{1.5,1,1,1}};
    EXPECT_EQ(phys::aabb_pairs(std::array{a,b,c},2),(std::vector<phys::OverlapPair>{{0,2},{1,2}}));
}

TEST(PhysicsTest, BroadphaseBuiltinMatchesInterpreterAndVM) {
    const std::string source=R"RVN(
        let boxes=[[[0,0],[1,1]],[[1,0],[2,1]],[[0.5,0],[1.5,1]]];
        println(phys_aabb_pairs(boxes),phys_aabb_pairs([]));
        let higher=[[[0,0,0,0],[1,1,1,1]],[[0.5,0,0,0],[1.5,1,1,1]],[[0,0,0,1],[1,1,1,2]]];
        println(phys_aabb_pairs(higher));
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[[0, 2], [1, 2]] []\n[[0, 1]]\n");EXPECT_EQ(out.str(),ast.str());
}

TEST(PhysicsTest, FirstSweepBatchMatchesScalarAndValidatesLateObstacles){
    std::mt19937 rng(159);
    for(std::size_t n=2;n<=4;++n)for(int trial=0;trial<100;++trial){
        phys::AabbBounds player;std::array<double,4> motion{};
        for(size_t i=0;i<n;++i){player.min[i]=int(rng()%50)-25;player.max[i]=player.min[i]+1+rng()%12;motion[i]=int(rng()%80)-40;}
        std::vector<phys::AabbBounds> boxes(1+rng()%90);
        for(auto& b:boxes)for(size_t i=0;i<n;++i){b.min[i]=int(rng()%50)-25;b.max[i]=b.min[i]+1+rng()%12;}
        const auto view=[n](const phys::AabbBounds& b){return phys::Box{{b.min.data(),n},{b.max.data(),n}};};
        std::optional<phys::IndexedSweepHit> expected;
        for(size_t i=0;i<boxes.size();++i){auto h=phys::sweep_aabb(view(player),{motion.data(),n},view(boxes[i]));if(h&&(!expected||h->time<expected->hit.time))expected=phys::IndexedSweepHit{i,*h};}
        auto hit=phys::sweep_aabb_first(view(player),{motion.data(),n},boxes);ASSERT_EQ(bool(hit),bool(expected));
        if(hit){EXPECT_EQ(hit->index,expected->index);EXPECT_EQ(hit->hit.time,expected->hit.time);EXPECT_EQ(hit->hit.normal,expected->hit.normal);EXPECT_EQ(hit->hit.penetration,expected->hit.penetration);EXPECT_EQ(hit->hit.started_overlapping,expected->hit.started_overlapping);}
    }
    std::array<double,2> lo{0,0},hi{1,1},motion{10,0};
    std::vector<phys::AabbBounds> boxes{{{6,0,0,0},{7,1,1,1}},{{6,0,0,0},{8,1,1,1}}};
    auto hit=phys::sweep_aabb_first({lo,hi},motion,boxes);ASSERT_TRUE(hit);EXPECT_EQ(hit->index,0u);EXPECT_EQ(hit->hit.time,.5);
    boxes.insert(boxes.begin(),{{0,0,0,0},{1,1,1,1}});boxes.back().min[0]=std::numeric_limits<double>::infinity();
    EXPECT_THROW(phys::sweep_aabb_first({lo,hi},motion,boxes),std::runtime_error);
}

TEST(PhysicsTest, FirstSweepBatchBuiltinMatchesInterpreterAndVM){
    const std::string source=R"RVN(
        let h=phys_sweep_aabb_first([0,0],[1,1],[10,0],[[[8,0],[9,1]],[[6,0],[7,1]],[[6,0],[8,1]]]);
        println(h.index,h.time,h.normal,h.started_overlapping);println(phys_sweep_aabb_first([0,0],[1,1],[10,0],[]));
        let h4=phys_sweep_aabb_first([0,0,0,0],[1,1,1,1],[0,0,0,10],[[[0,0,0,6],[1,1,1,7]]]);println(h4.index,h4.time,h4.normal);
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"1 0.5 [-1, 0] false\nnil\n0 0.5 [0, 0, 0, -1]\n");EXPECT_EQ(out.str(),ast.str());
}

TEST(PhysicsTest, FirstSweepBatchInvalidCaughtByInterpreter){
    const std::string source=R"RVN(
        let errors=0;try{phys_sweep_aabb_first([0,0],[1,1],[10,0],[[[0,0],[1,1]],[[3,0],[2,1]]]);}catch(e){errors+=1;}println(errors);
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);EXPECT_EQ(ast.str(),"1\n");
}

TEST(PhysicsTest, PhysicsDomainErrorsAreCatchableInInterpreter){
    const std::string source=R"RVN(
        let errors=0;
        try{phys_aabb_overlap([0,0],[0,1],[0,0],[1,1]);}catch(e){errors+=1;}
        try{phys_aabb_pairs([[[0,0],[0,1]]]);}catch(e){errors+=1;}
        try{phys_sphere_overlap([0,0],-1,[1,1],1);}catch(e){errors+=1;}
        try{phys_sweep_sphere([0,0],1,[1],[1,1],1);}catch(e){errors+=1;}
        try{phys_sweep_aabb([0,0],[1,1],[1,1],[1,1],[0,1]);}catch(e){errors+=1;}
        try{phys_bounce([1,1],[0,0],1);}catch(e){errors+=1;}
        println(errors,phys_aabb_overlap([0,0],[2,2],[1,1],[3,3]));
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);EXPECT_EQ(ast.str(),"6 true\n");
}
