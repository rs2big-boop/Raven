#include <gtest/gtest.h>
#include <cstdlib>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <sstream>

#include "raven/graphics/engine.hpp"
#include "raven/platform/filesystem.hpp"
#include "raven/interpreter.hpp"
#include "raven/compiler.hpp"
#include "raven/lexer.hpp"
#include "raven/parser.hpp"
#include "raven/vm.hpp"

using namespace raven;
namespace gfx = raven::graphics;

TEST(GraphicsTest, HeadlessPixelsAndClippedShapes) {
    auto id = gfx::canvas(8, 6);
    constexpr gfx::Color black{0,0,0}, red{255,0,0}, green{0,255,0}, blue{0,0,255};
    gfx::clear(id, black);
    gfx::rectangle(id,-2,-1,4,3,red);
    EXPECT_EQ(gfx::get_pixel(id,0,0),red);
    EXPECT_EQ(gfx::get_pixel(id,1,1),red);
    EXPECT_EQ(gfx::get_pixel(id,2,1),black);
    gfx::line(id,std::numeric_limits<int>::min(),3,std::numeric_limits<int>::max(),3,green);
    for(int x=0;x<8;++x) EXPECT_EQ(gfx::get_pixel(id,x,3),green);
    gfx::pixel(id,7,5,blue);
    EXPECT_EQ(gfx::get_pixel(id,7,5),blue);
    gfx::pixel(id,-1,4,blue); // clipped
    EXPECT_THROW(gfx::get_pixel(id,8,0),std::runtime_error);
    EXPECT_THROW(gfx::rectangle(id,0,0,-1,4,blue),std::runtime_error);
    EXPECT_FALSE(gfx::poll(id).quit);
    EXPECT_FALSE(gfx::key_down(id,"Space"));
    gfx::present(id);
    gfx::close(id);
    EXPECT_THROW(gfx::pixel(id,0,0,red),std::runtime_error);
}

TEST(GraphicsTest, PortableBinaryPPMAndLimits) {
    EXPECT_THROW(gfx::canvas(0,1),std::runtime_error);
    EXPECT_THROW(gfx::canvas(4097,1),std::runtime_error);
    auto id=gfx::canvas(2,1);
    gfx::pixel(id,0,0,{255,0,1});
    gfx::pixel(id,1,0,{10,20,30});
    raven::platform::TemporaryDirectory temp;
    ASSERT_FALSE(temp.path().empty());
    auto file=std::filesystem::path(temp.path())/"colors.ppm";
    ASSERT_TRUE(gfx::save_ppm(id,file.string()));
    std::ifstream in(file,std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(in)),{});
    const std::string expected=std::string("P6\n2 1\n255\n")+std::string("\xff\x00\x01\x0a\x14\x1e",6);
    EXPECT_EQ(bytes,expected);
    gfx::close(id);
}

TEST(GraphicsTest, InterpreterAndCorvusDrawSamePixels) {
    const std::string source=R"(
        let frame = gfx_canvas(5, 4);
        gfx_clear(frame, 1, 2, 3);
        gfx_rect(frame, 1, 1, 2, 2, 255, 0, 0);
        gfx_line(frame, -4, 3, 9, 3, 0, 255, 0);
        println(gfx_get_pixel(frame, 0, 0));
        println(gfx_get_pixel(frame, 2, 2));
        println(gfx_get_pixel(frame, 4, 3));
        println(gfx_poll(frame).quit);
        gfx_close(frame);
    )";
    Lexer lexer(source);
    Parser parser(lexer.tokenize());
    auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;
    Interpreter interpreter(ast);
    interpreter.interpret(statements);
    Chunk chunk;
    Compiler compiler(chunk);
    ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;
    VM vm(bytecode);
    ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    const std::string expected="[1, 2, 3]\n[255, 0, 0]\n[0, 255, 0]\nfalse\n";
    EXPECT_EQ(ast.str(),expected);
    EXPECT_EQ(bytecode.str(),expected);
}

TEST(GraphicsTest, OptionalSDL2DummyWindow) {
    const char* driver=std::getenv("SDL_VIDEODRIVER");
    if(!driver || std::string(driver)!="dummy") GTEST_SKIP() << "Set SDL_VIDEODRIVER=dummy to run display smoke.";
    if(!gfx::window_available()) GTEST_SKIP() << "SDL2 runtime unavailable.";
    auto id=gfx::open_window("Raven graphics smoke",32,24);
    gfx::clear(id,{20,30,40});
    gfx::rectangle(id,4,5,16,9,{255,120,0});
    gfx::present(id);
    EXPECT_FALSE(gfx::poll(id).quit);
    EXPECT_EQ(gfx::get_pixel(id,5,6),(gfx::Color{255,120,0}));
    gfx::close(id);
    // Verify lifecycle cleanup: a new window may be created after closing.
    auto second=gfx::open_window("Second frame",16,16);
    gfx::present(second);
    gfx::close(second);
}

TEST(GraphicsTest, CameraProjectionAndDepthIndependentOfDrawOrder) {
    auto id=gfx::canvas(100,100);
    auto center=gfx::project3(id,{0,0,0});
    ASSERT_TRUE(center);
    EXPECT_NEAR(center->x,50,1e-9);
    EXPECT_NEAR(center->y,50,1e-9);
    EXPECT_NEAR(center->z,5,1e-9);
    EXPECT_FALSE(gfx::project3(id,{0,0,-5}));
    constexpr gfx::Color black{0,0,0}, red{255,0,0}, blue{0,0,255};
    const auto near=[&]{gfx::triangle3(id,{-1,-1,0},{1,-1,0},{0,1,0},red);};
    const auto far=[&]{gfx::triangle3(id,{-2,-2,2},{2,-2,2},{0,2,2},blue);};
    gfx::clear(id,black);
    far();near();
    EXPECT_EQ(gfx::get_pixel(id,50,50),red);
    gfx::clear(id,black);
    near();far();
    EXPECT_EQ(gfx::get_pixel(id,50,50),red);
    gfx::clear(id,black);
    far();
    EXPECT_EQ(gfx::get_pixel(id,50,50),blue);
    EXPECT_THROW(gfx::set_camera(id,{{0,0,0},{0,0,0},{0,1,0},60,.1,10}),std::runtime_error);
    gfx::close(id);
}

TEST(GraphicsTest, CameraClipsGeometryAtNearPlaneAndFrustum) {
    auto id=gfx::canvas(64,64);
    gfx::set_camera(id,{{0,0,0},{0,0,1},{0,1,0},90,1,10});
    constexpr gfx::Color black{0,0,0}, green{0,255,0}, red{255,0,0};
    gfx::clear(id,black);
    gfx::triangle3(id,{-1,-1,2},{1,-1,2},{0,1,.5},green);
    EXPECT_EQ(gfx::get_pixel(id,32,32),green);
    gfx::clear(id,black);
    gfx::triangle3(id,{-1,-1,.1},{1,-1,.1},{0,1,.1},red);
    EXPECT_EQ(gfx::get_pixel(id,32,32),black);
    gfx::line3(id,{-1e9,0,2},{1e9,0,2},green);
    EXPECT_EQ(gfx::get_pixel(id,0,32),green);
    EXPECT_EQ(gfx::get_pixel(id,63,32),green);
    EXPECT_THROW(gfx::line3(id,{NAN,0,2},{0,0,2},red),std::runtime_error);
    gfx::close(id);
}

TEST(GraphicsTest, FourDimensionalRotationProjectionAndClipping) {
    const auto rotated=gfx::rotate4({1,2,3,0},0,3,std::acos(-1.0)/2);
    EXPECT_NEAR(rotated.x,0,1e-9);
    EXPECT_NEAR(rotated.w,1,1e-9);
    EXPECT_NEAR(rotated.y,2,1e-9);
    EXPECT_NEAR(rotated.z,3,1e-9);
    EXPECT_NEAR(rotated.x*rotated.x+rotated.y*rotated.y+rotated.z*rotated.z+rotated.w*rotated.w,14,1e-9);
    auto p=gfx::project4({1,2,3,1},4);
    ASSERT_TRUE(p);
    EXPECT_NEAR(p->x,4.0/3,1e-9);
    EXPECT_NEAR(p->y,8.0/3,1e-9);
    EXPECT_NEAR(p->z,4,1e-9);
    EXPECT_FALSE(gfx::project4({1,2,3,4},4));
    EXPECT_THROW(gfx::rotate4({1,0,0,0},1,1,0),std::runtime_error);
    auto id=gfx::canvas(64,64);
    constexpr gfx::Color green{0,255,0}, black{0,0,0};
    gfx::line4(id,{-1,0,0,0},{1,0,0,0},4,green);
    EXPECT_EQ(gfx::get_pixel(id,32,32),green);
    gfx::clear(id,black);
    gfx::line4(id,{-1,0,0,5},{1,0,0,5},4,green);
    EXPECT_EQ(gfx::get_pixel(id,32,32),black);
    gfx::line4(id,{0,0,0,5},{1,0,0,0},4,green);
    // A segment crossing the projection singularity is clipped, not divided by zero.
    EXPECT_EQ(gfx::get_pixel(id,32,32),black);
    gfx::close(id);
}

TEST(GraphicsTest, GeometryBuiltinsMatchInterpreterAndVM) {
    const std::string source=R"(
        let frame = gfx_canvas(64, 64);
        gfx_camera(frame, [0,0,-5], [0,0,0], [0,1,0], 60, 0.05, 100);
        gfx_clear(frame, 0,0,0);
        gfx_triangle3(frame, [-2,-2,2], [2,-2,2], [0,2,2], 0,0,255);
        gfx_triangle3(frame, [-1,-1,0], [1,-1,0], [0,1,0], 255,0,0);
        println(gfx_get_pixel(frame, 32,32));
        println(gfx_project3(frame, [0,0,0]));
        println(gfx_project4([3,0,0,1], 4));
        gfx_clear(frame, 0,0,0);
        gfx_line4(frame, [-1,0,0,0], [1,0,0,0], 4, 0,255,0);
        println(gfx_get_pixel(frame, 32,32));
        gfx_close(frame);
    )";
    Lexer lexer(source);
    Parser parser(lexer.tokenize());
    auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;
    Interpreter interp(ast);
    interp.interpret(statements);
    Chunk chunk;
    Compiler compiler(chunk);
    ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;
    VM vm(bytecode);
    ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    const std::string expected="[255, 0, 0]\n[32, 32, 5]\n[4, 0, 0]\n[0, 255, 0]\n";
    EXPECT_EQ(ast.str(),expected);
    EXPECT_EQ(bytecode.str(),expected);
}
