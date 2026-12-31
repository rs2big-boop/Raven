#include <gtest/gtest.h>
#include <cstdlib>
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
