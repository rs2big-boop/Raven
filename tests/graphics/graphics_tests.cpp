#include <gtest/gtest.h>
#include <atomic>
#include <thread>
#include "raven/concurrency/container_lock.hpp"
#include <cstdlib>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <sstream>
#include <random>
#include <map>
#include <tuple>
#include <numbers>

#include "raven/graphics/engine.hpp"
#include "raven/graphics/damage_regions.hpp"
#include "raven/graphics/ui.hpp"
#include "raven/graphics/shaping.hpp"
#include "raven/graphics/grapheme.hpp"
#include "raven/graphics/obj.hpp"
#include "raven/graphics/input_state.hpp"
#include "raven/graphics/input_value.hpp"
#include "raven/graphics/geometry_input.hpp"
#include "raven/graphics/sdl2_events.hpp"
#ifdef __linux__
#include <dlfcn.h>
#endif
#include <array>
#include "raven/platform/filesystem.hpp"
#include "raven/interpreter.hpp"
#include "raven/compiler.hpp"
#include "raven/bytecode_serializer.hpp"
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

TEST(GraphicsTest, SandboxRejectsDynamicWindowLoadingButAllowsHeadlessDrawing) {
    std::ostringstream out;
    Interpreter interp(out);
    SandboxConfig sandbox;
    sandbox.enabled=true;
    sandbox.allow_ffi=false;
    interp.set_sandbox(sandbox);
    const auto call=[&](const char* name,std::vector<Value> args) {
        return interp.globals()->get(Token{TokenType::Identifier,name,1,1})
            .as_callable()->call(interp,args);
    };
    // Both availability probing and window creation may load native code.
    // Deny them before consulting SDL or any environment-provided library.
    EXPECT_THROW(call("gfx_available",{}),RuntimeError);
    EXPECT_THROW(call("gfx_gamepads_available",{}),RuntimeError);
    EXPECT_THROW(call("gfx_gamepads_open",{}),RuntimeError);
    EXPECT_THROW(call("gfx_gamepads_poll",{}),RuntimeError);
    EXPECT_THROW(call("gfx_gamepads_close",{}),RuntimeError);
    EXPECT_THROW(call("gfx_open",{Value("sandbox"),Value(8.0),Value(8.0)}),RuntimeError);
    EXPECT_THROW(call("gfx_open_resizable",{Value("sandbox"),Value(8.0),Value(8.0)}),RuntimeError);
    EXPECT_THROW(call("gfx_window_set_size",{Value(1.0),Value(8.0),Value(8.0)}),RuntimeError);
    const auto frame=call("gfx_canvas",{Value(8.0),Value(8.0)});
    call("gfx_clear",{frame,Value(1.0),Value(2.0),Value(3.0)});
    const auto pixel=call("gfx_get_pixel",{frame,Value(0.0),Value(0.0)}).as_array();
    ASSERT_EQ(pixel->size(),3u);
    EXPECT_EQ((*pixel)[0].as_number(),1);
    EXPECT_EQ((*pixel)[1].as_number(),2);
    EXPECT_EQ((*pixel)[2].as_number(),3);
    call("gfx_close",{frame});
}

TEST(GraphicsTest, OptionalSDL2DummyWindow) {
    const char* driver=std::getenv("SDL_VIDEODRIVER");
    if(!driver || std::string(driver)!="dummy") GTEST_SKIP() << "Set SDL_VIDEODRIVER=dummy to run display smoke.";
    if(!gfx::window_available()) GTEST_SKIP() << "SDL2 runtime unavailable.";
    auto id=gfx::open_window("Raven graphics smoke",32,24);
    EXPECT_THROW(gfx::resize_canvas(id,64,64,true),std::runtime_error);
    EXPECT_THROW(gfx::request_window_size(id,64,64),std::runtime_error);
    EXPECT_EQ(gfx::canvas_size(id).width,32);
    EXPECT_EQ(gfx::canvas_size(id).height,24);
    gfx::clear(id,{20,30,40});
    gfx::rectangle(id,4,5,16,9,{255,120,0});
    gfx::present(id);
    EXPECT_FALSE(gfx::poll(id).quit);
    EXPECT_EQ(gfx::get_pixel(id,5,6),(gfx::Color{255,120,0}));
#ifdef __linux__
    // Exercise the actual SDL2 event queue, not merely the input-state model.
    // SDL_PushEvent adds events without changing SDL's held-state snapshots.
    const char* override=std::getenv("RAVEN_SDL2_LIBRARY");
    void* lib=dlopen(override&&*override?override:"libSDL2-2.0.so.0",RTLD_NOW|RTLD_LOCAL);
    if(!lib && (!override||!*override))lib=dlopen("libSDL2.so",RTLD_NOW|RTLD_LOCAL);
    ASSERT_NE(lib,nullptr);
    auto push=reinterpret_cast<int(*)(gfx::detail::Sdl2Event*)>(dlsym(lib,"SDL_PushEvent"));
    ASSERT_NE(push,nullptr);
    const auto event=[&](std::uint32_t type,unsigned code,bool repeat=false) {
        gfx::detail::Sdl2Event e{};
        std::memcpy(e.bytes.data(),&type,sizeof(type));
        if(type==gfx::detail::sdl_keydown||type==gfx::detail::sdl_keyup){
            const auto scancode=static_cast<std::int32_t>(code);
            std::memcpy(e.bytes.data()+16,&scancode,sizeof(scancode));
            e.bytes[12]=type==gfx::detail::sdl_keydown;
            e.bytes[13]=repeat;
        }else{
            e.bytes[16]=static_cast<std::uint8_t>(code);
            e.bytes[17]=type==gfx::detail::sdl_buttondown;
        }
        return push(&e);
    };
    // More than one batch exercises the event-array ABI stride.
    for(int n=0;n<70;++n)EXPECT_EQ(event(gfx::detail::sdl_keydown,4),1);
    EXPECT_EQ(event(gfx::detail::sdl_keyup,4),1);
    EXPECT_EQ(event(gfx::detail::sdl_keydown,5,true),1);
    EXPECT_EQ(event(gfx::detail::sdl_buttondown,1),1);
    EXPECT_EQ(event(gfx::detail::sdl_buttonup,1),1);
    const auto tap=gfx::poll(id);
    EXPECT_FALSE(gfx::key_down(id,"A"));
    EXPECT_TRUE(gfx::key_pressed(id,"A"));EXPECT_TRUE(gfx::key_released(id,"A"));
    EXPECT_FALSE(gfx::key_pressed(id,"B"));
    EXPECT_EQ(tap.mouse_buttons&1u,0u);
    EXPECT_EQ(tap.mouse_pressed&1u,1u);EXPECT_EQ(tap.mouse_released&1u,1u);
    const auto next=gfx::poll(id);
    EXPECT_FALSE(gfx::key_pressed(id,"A"));EXPECT_FALSE(gfx::key_released(id,"A"));
    EXPECT_EQ(next.mouse_pressed,0u);EXPECT_EQ(next.mouse_released,0u);
    dlclose(lib);
#endif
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

TEST(GraphicsTest, FullyVisibleTrianglesOnDepthPlaneBoundaries) {
    const auto frame=gfx::canvas(64,64);
    gfx::set_camera(frame,{{0,0,0},{0,0,1},{0,1,0},90,1,10});
    constexpr gfx::Color black{0,0,0}, far_color{255,0,0}, near_color{0,255,0};
    // The near and far planes are inclusive, including fully visible triangles
    // lying exactly on the plane. Both windings should draw the same pixels.
    for(bool reverse : {false,true}) {
        gfx::clear(frame,black);
        gfx::triangle3(frame,{-6,-6,10},{6,-6,10},{0,6,10},far_color);
        EXPECT_EQ(gfx::get_pixel(frame,32,32),far_color);
        const gfx::Vec3 a{-.6,-.6,1},b{.6,-.6,1},c{0,.6,1};
        if(reverse)gfx::triangle3(frame,a,c,b,near_color);
        else gfx::triangle3(frame,a,b,c,near_color);
        EXPECT_EQ(gfx::get_pixel(frame,32,32),near_color);
        gfx::triangle3(frame,{-6,-6,10},{6,-6,10},{0,6,10},far_color);
        EXPECT_EQ(gfx::get_pixel(frame,32,32),near_color);
        EXPECT_EQ(gfx::get_pixel(frame,0,0),black);
    }
    gfx::close(frame);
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

TEST(GraphicsTest, PPMImportBoundedAndSpriteBlit) {
    raven::platform::TemporaryDirectory temp;
    ASSERT_FALSE(temp.path().empty());
    const auto path=(std::filesystem::path(temp.path())/"asset.ppm").string();
    const auto write=[&](const std::string& bytes){
        std::ofstream out(path,std::ios::binary);out.write(bytes.data(),bytes.size());
    };
    write(std::string("P6\n# asset\n2 1\n255\n")+std::string("\x0a\x20\x23\xff\x00\x80",6));
    auto src=gfx::load_ppm(path);
    EXPECT_EQ(gfx::get_pixel(src,0,0),(gfx::Color{10,32,35}));
    auto dst=gfx::canvas(4,4);
    gfx::clear(dst,{0,100,0});
    gfx::blit(dst,src,-1,2,128);
    EXPECT_EQ(gfx::get_pixel(dst,0,2),(gfx::Color{128,50,64}));
    EXPECT_EQ(gfx::get_pixel(dst,1,2),(gfx::Color{0,100,0}));
    gfx::blit(dst,src,1,0,255);
    EXPECT_EQ(gfx::get_pixel(dst,1,0),(gfx::Color{10,32,35}));
    gfx::blit(dst,src,1,0,0);
    EXPECT_EQ(gfx::get_pixel(dst,1,0),(gfx::Color{10,32,35}));
    gfx::blit(dst,src,std::numeric_limits<int>::min(),0,255);
    EXPECT_THROW(gfx::blit(dst,dst,0,0,255),std::runtime_error);
    for (const std::string bytes:{"P3\n1 1\n255\n1 2 3","P6\n4097 1\n255\n",
                                  "P6\n1 1\n65535\n","P6\n2 2\n255\nhello"}) {
        write(bytes);
        for(int i=0;i<70;++i) EXPECT_THROW(gfx::load_ppm(path),std::runtime_error);
    }
    write("P6\n#"+std::string(70000,'x')+"\n1 1\n255\n");
    EXPECT_THROW(gfx::load_ppm(path),std::runtime_error);
    gfx::close(dst);gfx::close(src);
}

TEST(GraphicsTest, PerspectiveCorrectTextureClippingAndDepth) {
    auto tex=gfx::canvas(2,2),frame=gfx::canvas(64,64);
    constexpr gfx::Color red{255,0,0},green{0,255,0},white{255,255,255},black{0,0,0};
    gfx::clear(tex,red);gfx::rectangle(tex,1,0,1,2,green);
    gfx::set_camera(frame,{{0,0,0},{0,0,1},{0,1,0},90,1,20});
    gfx::textured_triangle3(frame,tex,{-2,2,2},{8,8,8},{-2,-2,2},{0,0},{1,0},{0,1},white);
    // x=40 is past the affine midpoint, but perspective-correct u is ~0.3.
    EXPECT_EQ(gfx::get_pixel(frame,40,10),red);
    EXPECT_EQ(gfx::get_pixel(frame,60,1),green);
    gfx::triangle3(frame,{-1,1,1},{1,1,1},{-1,-1,1},black);
    EXPECT_EQ(gfx::get_pixel(frame,40,10),black);
    gfx::clear(frame,black);
    gfx::textured_triangle3(frame,tex,{-2,-2,2},{2,-2,2},{0,1,.5},{0,1},{1,1},{.5,0},white);
    EXPECT_NE(gfx::get_pixel(frame,32,32),black);
    gfx::clear(frame,black);
    gfx::textured_triangle3(frame,tex,{-2,-2,2},{2,-2,2},{0,2,2},{2,0},{2,0},{2,0},{128,128,128});
    EXPECT_EQ(gfx::get_pixel(frame,32,32),(gfx::Color{0,128,0}));
    EXPECT_THROW(gfx::textured_triangle3(frame,frame,{0,0,2},{1,0,2},{0,1,2},{0,0},{0,0},{0,0},white),std::runtime_error);
    EXPECT_THROW(gfx::textured_triangle3(frame,tex,{0,0,2},{1,0,2},{0,1,2},{NAN,0},{0,0},{0,0},white),std::runtime_error);
    gfx::close(tex);gfx::close(frame);
}

TEST(GraphicsTest, FlatLambertLightingHasExplicitWinding) {
    constexpr gfx::Color base{200,100,40};
    const gfx::Vec3 a{0,0,0},b{1,0,0},c{0,1,0};
    EXPECT_EQ(gfx::light3(a,b,c,{0,0,1},.25,base),base);
    EXPECT_EQ(gfx::light3(a,c,b,{0,0,1},.25,base),(gfx::Color{50,25,10}));
    EXPECT_EQ(gfx::light3(a,b,c,{1,0,0},.5,base),(gfx::Color{100,50,20}));
    EXPECT_EQ(gfx::light3(a,a,a,{1,0,0},.5,base),(gfx::Color{100,50,20}));
    EXPECT_THROW(gfx::light3(a,b,c,{0,0,0},.5,base),std::runtime_error);
    EXPECT_THROW(gfx::light3(a,b,c,{0,0,1},1.1,base),std::runtime_error);
}

TEST(GraphicsTest, TexturedGeometryAndSpriteBuiltinsMatchEngines) {
    const std::string source=R"(
        let frame=gfx_canvas(64,64);
        let image=gfx_canvas(2,2);
        gfx_clear(image,200,100,50);
        let tint=gfx_light3([0,0,0],[1,0,0],[0,1,0],[0,0,-1],0.5,255,255,255);
        gfx_triangle_tex(frame,image,[-2,-2,0],[2,-2,0],[0,2,0],[0,1],[1,1],[0.5,0],tint[0],tint[1],tint[2]);
        println(gfx_get_pixel(frame,32,32));
        gfx_blit(frame,image,0,0,128);
        println(gfx_get_pixel(frame,1,1));
        gfx_close(image);
        gfx_close(frame);
    )";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[100, 50, 25]\n[100, 50, 25]\n");
    EXPECT_EQ(bytecode.str(),ast.str());
}

TEST(GraphicsTest, BitmapFontMetricsClippingAndFallback) {
    const auto size=gfx::text_size("AB\nC\tD",2);
    EXPECT_EQ(size.width,60);EXPECT_EQ(size.height,32);
    EXPECT_EQ(gfx::text_size("",1).height,0);
    EXPECT_EQ(gfx::text_size("a\r\nb",1).height,16);
    EXPECT_EQ(gfx::text_size("a\r\nb",1).width,6);
    // Unsupported valid Unicode scalar is one glyph, never a byte count.
    EXPECT_EQ(gfx::text_size("A\xf0\x9f\x98\x80" "B",1).width,18);
    EXPECT_EQ(gfx::text_size("\xc0" "A",1).width,12);
    EXPECT_THROW(gfx::text_size("hi",0),std::runtime_error);
    EXPECT_THROW(gfx::text_size(std::string(65537,'a'),1),std::runtime_error);
    auto h=gfx::canvas(28,24);
    constexpr gfx::Color white{255,255,255},black{0,0,0};
    gfx::text(h,0,0,"A\na",2,white);
    EXPECT_EQ(gfx::get_pixel(h,0,0),black);
    EXPECT_EQ(gfx::get_pixel(h,2,0),white);
    EXPECT_EQ(gfx::get_pixel(h,7,1),white);
    EXPECT_EQ(gfx::get_pixel(h,8,0),black);
    EXPECT_EQ(gfx::get_pixel(h,2,16),black);
    EXPECT_EQ(gfx::get_pixel(h,2,20),white);
    gfx::clear(h,black);
    gfx::text(h,-2,-2,"A",2,white);
    EXPECT_EQ(gfx::get_pixel(h,6,0),white);
    gfx::text(h,std::numeric_limits<int>::max(),0,"A",64,white);
    gfx::text(h,std::numeric_limits<int>::min(),0,"A",64,white);
    gfx::close(h);
}

TEST(GraphicsTest, PollSnapshotsGenerateStableEdges) {
    gfx::detail::InputTracker tracker;
    std::array<std::uint8_t,512> keys{};
    keys[0]=1;keys[4]=1;keys[511]=1;
    tracker.advance(keys.data(),static_cast<int>(keys.size()),3);
    EXPECT_FALSE(tracker.down(0));EXPECT_FALSE(tracker.pressed(512));
    EXPECT_TRUE(tracker.down(4));EXPECT_TRUE(tracker.pressed(4));
    EXPECT_TRUE(tracker.pressed(4));EXPECT_TRUE(tracker.pressed(511));
    EXPECT_EQ(tracker.mouse_pressed(),3u);EXPECT_EQ(tracker.mouse_released(),0u);
    tracker.advance(keys.data(),static_cast<int>(keys.size()),1);
    EXPECT_TRUE(tracker.down(4));EXPECT_FALSE(tracker.pressed(4));
    EXPECT_EQ(tracker.mouse_pressed(),0u);EXPECT_EQ(tracker.mouse_released(),2u);
    keys[4]=0;tracker.advance(keys.data(),5,4);
    EXPECT_TRUE(tracker.released(4));EXPECT_TRUE(tracker.released(511));
    EXPECT_EQ(tracker.mouse_pressed(),4u);EXPECT_EQ(tracker.mouse_released(),1u);
    tracker.advance(nullptr,0,0);
    EXPECT_FALSE(tracker.released(4));EXPECT_EQ(tracker.mouse_released(),4u);
    auto id=gfx::canvas(2,2);
    auto poll=gfx::poll(id);
    EXPECT_EQ(poll.mouse_pressed,0u);EXPECT_EQ(poll.mouse_released,0u);
    EXPECT_FALSE(gfx::key_pressed(id,"A"));EXPECT_FALSE(gfx::key_released(id,"A"));
    gfx::close(id);
}

TEST(GraphicsTest, QueuedTapsAndClicksSurviveFinalReleasedState) {
    gfx::detail::InputTracker tracker;
    std::array<std::uint8_t,512> keys{};
    tracker.advance(keys.data(),static_cast<int>(keys.size()),0);
    tracker.key_event(4,true);
    tracker.key_event(4,false);
    tracker.key_event(5,true,true); // an auto-repeat is not a new press
    tracker.key_event(-1,true);
    tracker.key_event(512,true);
    tracker.button_event(1,true);
    tracker.button_event(1,false);
    tracker.button_event(32,true);
    tracker.button_event(0,true);
    tracker.button_event(33,true);
    EXPECT_FALSE(tracker.down(4));
    EXPECT_TRUE(tracker.pressed(4));EXPECT_TRUE(tracker.released(4));
    EXPECT_TRUE(tracker.pressed(4)); // reading does not consume the edge
    EXPECT_FALSE(tracker.pressed(5));
    EXPECT_EQ(tracker.buttons,0u);
    EXPECT_EQ(tracker.mouse_pressed(),0x80000001u);
    EXPECT_EQ(tracker.mouse_released(),1u);
    tracker.advance(keys.data(),static_cast<int>(keys.size()),0);
    EXPECT_FALSE(tracker.pressed(4));EXPECT_FALSE(tracker.released(4));
    EXPECT_EQ(tracker.mouse_pressed(),0u);EXPECT_EQ(tracker.mouse_released(),0u);
}

TEST(GraphicsTest, TextAndInputBuiltinsMatchEngines) {
    const std::string source=R"(
        let frame=gfx_canvas(32,32);
        gfx_text(frame,0,0,"Hi",2,255,200,20);
        println(gfx_text_size("Hi",2));
        println(gfx_get_pixel(frame,0,0));
        println(gfx_get_pixel(frame,2,0));
        let input=gfx_poll(frame);
        println(input.mouse_pressed);
        println(input.mouse_released);
        println(gfx_key_pressed(frame,"A"));
        println(gfx_key_released(frame,"A"));
        gfx_close(frame);
    )";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[24, 16]\n[255, 200, 20]\n[0, 0, 0]\n0\n0\nfalse\nfalse\n");
    EXPECT_EQ(bytecode.str(),ast.str());
}

TEST(GraphicsTest, FourDimensionalFacesClipAndDepthTest) {
    const auto frame=gfx::canvas(80,80),reference=gfx::canvas(80,80);
    constexpr gfx::Color red{255,40,20},green{20,255,40},black{0,0,0};
    gfx::triangle4(frame,{-1,-1,0,0},{1,-1,0,0},{0,1,0,0},4,red);
    gfx::triangle3(reference,{-1,-1,0},{1,-1,0},{0,1,0},red);
    for(int y=0;y<80;++y)for(int x=0;x<80;++x)
        EXPECT_EQ(gfx::get_pixel(frame,x,y),gfx::get_pixel(reference,x,y));
    gfx::triangle4(frame,{-2,-2,2,0},{2,-2,2,0},{0,2,2,0},4,green);
    EXPECT_EQ(gfx::get_pixel(frame,40,40),red);
    gfx::clear(frame,black);
    gfx::triangle4(frame,{-1,-1,0,5},{1,-1,0,5},{0,1,0,5},4,green);
    EXPECT_EQ(gfx::get_pixel(frame,40,40),black);
    // One vertex behind the 4D near plane: projected visible polygon
    // fills the screen center and is clipped before any singular division.
    gfx::triangle4(frame,{-.5,-.5,0,0},{.5,-.5,0,0},{0,2,0,5},4,green);
    EXPECT_EQ(gfx::get_pixel(frame,40,40),green);
    gfx::clear(frame,black);
    gfx::triangle4(frame,{0,-.5,0,0},{-1,2,0,5},{1,2,0,5},4,red);
    EXPECT_EQ(gfx::get_pixel(frame,40,40),red);
    EXPECT_THROW(gfx::triangle4(frame,{0,0,0,0},{1,1,1,1},{2,2,2,2},0,red),std::runtime_error);
    EXPECT_THROW(gfx::triangle4(frame,{NAN,0,0,0},{1,1,1,1},{2,2,2,2},4,red),std::runtime_error);
    // Same 4D near-boundary definition for point, segment and face APIs.
    const double boundary=4-4e-6;
    EXPECT_TRUE(gfx::project4({0,0,0,boundary},4));
    EXPECT_FALSE(gfx::project4({0,0,0,std::nextafter(boundary,4.)},4));
    gfx::close(reference);gfx::close(frame);
}

TEST(GraphicsTest, IndexedMeshesMatchIndividualTrianglesAndValidateBeforeDraw) {
    const auto frame=gfx::canvas(64,64),reference=gfx::canvas(64,64);
    const std::array<gfx::Vec3,4> points{{{-1,-1,0},{1,-1,0},{1,1,0},{-1,1,0}}};
    const std::array<gfx::Vec4,4> points4{{{-1,-1,0,0},{1,-1,0,0},{1,1,0,0},{-1,1,0,0}}};
    const std::array<gfx::MeshFace,2> faces{{{{0,1,2},{255,100,20}},{{0,2,3},{20,180,255}}}};
    for(const auto& f:faces)gfx::triangle3(reference,points[f.indices[0]],points[f.indices[1]],points[f.indices[2]],f.color);
    gfx::mesh3(frame,points,faces);
    for(int y=0;y<64;++y)for(int x=0;x<64;++x)
        EXPECT_EQ(gfx::get_pixel(frame,x,y),gfx::get_pixel(reference,x,y));
    gfx::clear(frame,{0,0,0});
    gfx::mesh4(frame,points4,faces,4);
    for(int y=0;y<64;++y)for(int x=0;x<64;++x)
        EXPECT_EQ(gfx::get_pixel(frame,x,y),gfx::get_pixel(reference,x,y));
    constexpr gfx::Color black{0,0,0};
    gfx::clear(frame,black);
    auto invalid=faces;invalid[1].indices[2]=4;
    EXPECT_THROW(gfx::mesh3(frame,points,invalid),std::runtime_error);
    EXPECT_THROW(gfx::mesh4(frame,points4,invalid,4),std::runtime_error);
    for(int y=0;y<64;++y)for(int x=0;x<64;++x)EXPECT_EQ(gfx::get_pixel(frame,x,y),black);
    auto bad=points;bad[3].x=NAN;
    EXPECT_THROW(gfx::mesh3(frame,bad,faces),std::runtime_error);
    EXPECT_THROW(gfx::mesh4(frame,points4,faces,NAN),std::runtime_error);
    EXPECT_THROW(gfx::mesh3(frame,std::vector<gfx::Vec3>(gfx::max_mesh_vertices+1),{}),std::runtime_error);
    EXPECT_THROW(gfx::mesh3(frame,points,std::vector<gfx::MeshFace>(gfx::max_mesh_faces+1)),std::runtime_error);
    gfx::close(reference);gfx::close(frame);
}

TEST(GraphicsTest, MeshBuiltinsMatchInterpreterAndVM) {
    const std::string source=R"(
        let h=gfx_canvas(64,64);
        let vertices=[[-1,-1,0],[1,-1,0],[0,1,0]];
        gfx_mesh3(h,vertices,[[0,1,2,255,80,0]]);
        println(gfx_get_pixel(h,32,32));
        gfx_clear(h,0,0,0);
        let vertices4=[[-1,-1,0,0],[1,-1,0,0],[0,1,0,0]];
        gfx_mesh4(h,vertices4,[[0,1,2,20,255,0]],4);
        println(gfx_get_pixel(h,32,32));
        gfx_clear(h,0,0,0);
        gfx_triangle4(h,vertices4[0],vertices4[1],vertices4[2],4,10,20,255);
        println(gfx_get_pixel(h,32,32));
        gfx_close(h);
    )";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[255, 80, 0]\n[20, 255, 0]\n[10, 20, 255]\n");
    EXPECT_EQ(bytecode.str(),ast.str());
}

TEST(GraphicsTest, ObjImportSupportsConcaveFacesAndRelativeIndices) {
    // Concave L-shaped polygon: six corners, four triangles, area 3.
    const std::string model=
        "\xef\xbb\xbf# geometry\r\n"
        "mtllib never-open-this.mtl\r\n"
        "v 0 0 0\n"
        "v 2 0 0\n"
        "v 2 1 0\n"
        "v 1 1 0\n"
        "v 1 2 0\n"
        "v 0 2 0\n"
        "vt 0.5 1\n"
        "vn 0 0 1\n"
        "f -6/1/1 -5/1/1 -4/1/1 -3/1/1 -2/1/1 -1/1/1 # no final newline";
    constexpr gfx::Color color{70,150,220};
    auto mesh=gfx::parse_obj(model,color);
    ASSERT_EQ(mesh.vertices.size(),6u);ASSERT_EQ(mesh.faces.size(),4u);
    double area=0;
    for(const auto& face:mesh.faces){
        EXPECT_EQ(face.color,color);
        const auto a=mesh.vertices[face.indices[0]],b=mesh.vertices[face.indices[1]],c=mesh.vertices[face.indices[2]];
        const double signed_area=((b.x-a.x)*(c.y-a.y)-(b.y-a.y)*(c.x-a.x))*.5;
        EXPECT_GT(signed_area,0);
        area+=signed_area;
    }
    EXPECT_DOUBLE_EQ(area,3);
    const auto reversed=gfx::parse_obj("v 0 0 0\nv 2 0 0\nv 2 2 0\nv 0 2 0\nf 4 3 2 1",color);
    ASSERT_EQ(reversed.faces.size(),2u);
    for(auto f:reversed.faces){
        const auto a=reversed.vertices[f.indices[0]],b=reversed.vertices[f.indices[1]],c=reversed.vertices[f.indices[2]];
        EXPECT_LT((b.x-a.x)*(c.y-a.y)-(b.y-a.y)*(c.x-a.x),0);
    }
    auto other=gfx::parse_obj("v 0 0 0 1\nv 2 0 0 2\nv 0 2 0 2\nvt .5\nvn 0 0 1\nf +1//1 2/1/1 3/1",color);
    ASSERT_EQ(other.faces.size(),1u);
    EXPECT_DOUBLE_EQ(other.vertices[1].x,1);
    EXPECT_DOUBLE_EQ(other.vertices[2].y,1);
}

TEST(GraphicsTest, ObjRejectsMalformedGeometryAndResourceAbuse) {
    constexpr gfx::Color white{255,255,255};
    const std::string base="v 0 0 0\nv 1 0 0\nv 0 1 0\n";
    for(const std::string face:{"f 1 2 0","f 1 2 4","f 1 2 -4","f 1 2 2147483648","f 1 2 +-1",
                                "f 1/1 2 3","f 1//1 2 3","f 1/ 2 3","f 1 2 2","f 1 2",
                                "f 1 2 3/1/1/2","f 1 2 3.0","l 1 2"})
        EXPECT_THROW(gfx::parse_obj(base+face,white),std::runtime_error)<<face;
    for(const std::string vertex:{"v NaN 0 0","v 1e999 0 0","v 1e10 0 0","v 0 0 0 0",
                                  "v 1 2 3 4 5","v 1e-300 0 0 1e-320"})
        EXPECT_THROW(gfx::parse_obj(vertex+"\n"+base+"f 2 3 4",white),std::runtime_error);
    EXPECT_THROW(gfx::parse_obj("v 0 0 0\nv 2 2 0\nv 0 2 0\nv 2 0 0\nf 1 2 3 4",white),std::runtime_error);
    EXPECT_THROW(gfx::parse_obj("v 0 0 0\nv 2 0 0\nv 2 2 1\nv 0 2 0\nf 1 2 3 4",white),std::runtime_error);
    EXPECT_THROW(gfx::parse_obj(base+"#"+std::string(16385,'x'),white),std::runtime_error);
    EXPECT_THROW(gfx::parse_obj(std::string(16u*1024u*1024u+1,'x'),white),std::runtime_error);
    EXPECT_THROW(gfx::parse_obj(base+std::string("f 1 2 3\0",8),white),std::runtime_error);
    EXPECT_THROW(gfx::parse_obj(base,white),std::runtime_error);
    EXPECT_THROW(gfx::load_obj(std::string("missing\0x",9),white),std::runtime_error);
}

TEST(GraphicsTest, ObjFileImportBuiltinMatchesEngines) {
    raven::platform::TemporaryDirectory temp;
    ASSERT_FALSE(temp.path().empty());
    const auto file=(std::filesystem::path(temp.path())/"test.obj");
    {std::ofstream out(file,std::ios::binary);out<<"v -1 -1 0\nv 1 -1 0\nv 0 1 0\nf 1 2 3\n";}
    const auto mesh=gfx::load_obj(file.string(),{80,120,220});
    ASSERT_EQ(mesh.faces.size(),1u);
    // Generic path uses '/' on Windows, avoiding Raven string escapes.
    const std::string source="let model=gfx_load_obj(\""+file.generic_string()+"\",80,120,220);\n"
        "let frame=gfx_canvas(64,64);\n"
        "gfx_mesh3(frame,model.vertices,model.faces);\n"
        "println(len(model.vertices));println(len(model.faces));\n"
        "println(gfx_get_pixel(frame,32,32));gfx_close(frame);";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"3\n1\n[80, 120, 220]\n");
    EXPECT_EQ(bytecode.str(),ast.str());
}

TEST(GraphicsTest, ObjUvIndicesSurviveConcaveTriangulationAndSeams) {
    const auto mesh=gfx::parse_obj(
        "v 0 0 0\nv 2 0 0\nv 2 1 0\nv 1 1 0\nv 1 2 0\nv 0 2 0\n"
        "vt 0 0\nvt 1 0\nvt 1 .5\nvt .5 .5\nvt .5 1\nvt 0 1\n"
        "f -6/-6 -5/-5 -4/-4 -3/-3 -2/-2 -1/-1\n"
        "f 1/6 2/5 3/4\nf 1 2 3\n",{80,100,120});
    ASSERT_EQ(mesh.uvs.size(),6u);ASSERT_EQ(mesh.faces.size(),6u);
    ASSERT_EQ(mesh.uv_faces.size(),mesh.faces.size());
    EXPECT_DOUBLE_EQ(mesh.uvs[0].x,0);EXPECT_DOUBLE_EQ(mesh.uvs[0].y,1);
    EXPECT_DOUBLE_EQ(mesh.uvs[4].x,.5);EXPECT_DOUBLE_EQ(mesh.uvs[4].y,0);
    for(std::size_t i=0;i<4;++i){
        EXPECT_EQ(mesh.uv_faces[i].indices,mesh.faces[i].indices);
        EXPECT_EQ(mesh.uv_faces[i].uv_indices,mesh.faces[i].indices);
    }
    EXPECT_EQ(mesh.uv_faces[4].indices,(std::array<std::size_t,3>{0,1,2}));
    EXPECT_EQ(mesh.uv_faces[4].uv_indices,(std::array<std::size_t,3>{5,4,3}));
    for(auto idx:mesh.uv_faces[5].uv_indices)EXPECT_EQ(idx,gfx::missing_uv);
}

TEST(GraphicsTest, TexturedMeshMatchesTriangleRasterizerAndRejectsInvalidRows) {
    auto h=gfx::canvas(64,64),ref=gfx::canvas(64,64),tex=gfx::canvas(2,2);
    gfx::pixel(tex,0,0,{255,0,0});gfx::pixel(tex,1,0,{0,255,0});
    gfx::pixel(tex,0,1,{0,0,255});gfx::pixel(tex,1,1,{255,255,0});
    const std::array<gfx::Vec3,4> v{{{-2,-1,0},{2,-1,1},{2,1,1},{-2,1,0}}};
    const std::array<gfx::Vec2,4> uv{{{0,1},{1,1},{1,0},{0,0}}};
    const std::array<gfx::TexturedMeshFace,2> f{{{{0,1,2},{0,1,2},{255,255,255}},
                                                {{0,2,3},{3,1,0},{128,255,200}}}};
    for(auto face:f)
        gfx::textured_triangle3(ref,tex,v[face.indices[0]],v[face.indices[1]],v[face.indices[2]],
              uv[face.uv_indices[0]],uv[face.uv_indices[1]],uv[face.uv_indices[2]],face.tint);
    gfx::textured_mesh3(h,tex,v,uv,f);
    for(int y=0;y<64;++y)for(int x=0;x<64;++x)
        EXPECT_EQ(gfx::get_pixel(h,x,y),gfx::get_pixel(ref,x,y));
    gfx::clear(h,{0,0,0});
    auto bad=f;bad[1].uv_indices[2]=gfx::missing_uv;
    EXPECT_THROW(gfx::textured_mesh3(h,tex,v,uv,bad),std::runtime_error);
    bad=f;bad[1].indices[2]=4;
    EXPECT_THROW(gfx::textured_mesh3(h,tex,v,uv,bad),std::runtime_error);
    auto bad_uv=uv;bad_uv[3].y=NAN;
    EXPECT_THROW(gfx::textured_mesh3(h,tex,v,bad_uv,f),std::runtime_error);
    EXPECT_THROW(gfx::textured_mesh3(h,h,v,uv,f),std::runtime_error);
    for(int y=0;y<64;++y)for(int x=0;x<64;++x)EXPECT_EQ(gfx::get_pixel(h,x,y),(gfx::Color{0,0,0}));
    gfx::close(tex);gfx::close(ref);gfx::close(h);
}

TEST(GraphicsTest, ImportedObjTexturedMeshBuiltinsMatchEngines) {
    raven::platform::TemporaryDirectory temp;
    ASSERT_FALSE(temp.path().empty());
    const auto file=(std::filesystem::path(temp.path())/"uv.obj");
    {std::ofstream out(file,std::ios::binary);
     out<<"v -1 -1 0\nv 1 -1 0\nv 1 1 0\nv -1 1 0\n"
          "vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\nf 1/1 2/2 3/3 4/4\n";}
    const std::string source="let model=gfx_load_obj(\""+file.generic_string()+"\",255,255,255);\n"
        "let frame=gfx_canvas(64,64);let tex=gfx_canvas(2,2);\n"
        "gfx_rect(tex,0,0,2,1,255,0,0);gfx_rect(tex,0,1,2,1,0,0,255);\n"
        "gfx_mesh_tex3(frame,tex,model.vertices,model.uvs,model.uv_faces);\n"
        "println(len(model.uvs));println(len(model.uv_faces));\n"
        "println(gfx_get_pixel(frame,32,24));println(gfx_get_pixel(frame,32,39));\n"
        "gfx_close(tex);gfx_close(frame);";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"4\n2\n[255, 0, 0]\n[0, 0, 255]\n");
    EXPECT_EQ(bytecode.str(),ast.str());
}

TEST(GraphicsTest, ButtonHitTestsPressPositionNotFinalPointer) {
    const std::string source=R"(
        import "stdlib/graphics";
        let frame=graphics_canvas(40,30);
        println(graphics_button(frame,{"mouse_x":0,"mouse_y":0,"mouse_pressed":1,
            "left_press_x":15,"left_press_y":15},10,10,20,15,"A"));
        println(graphics_button(frame,{"mouse_x":15,"mouse_y":15,"mouse_pressed":1,
            "left_press_x":0,"left_press_y":0},10,10,20,15,"A"));
        println(graphics_button(frame,{"mouse_x":15,"mouse_y":15,"mouse_pressed":0,
            "left_press_x":15,"left_press_y":15},10,10,20,15,"A"));
        graphics_close(frame);
    )";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    EXPECT_EQ(ast.str(),"true\nfalse\nfalse\n");
}

TEST(GraphicsTest, BatchModelTransformsMatchOrderedScalarRotations) {
    const std::array<gfx::Vec3,3> input3{{{1,2,3},{-2,0,4},{0,0,0}}};
    const gfx::Vec3 scale3{2,-.5,1.2},angles3{.25,-.7,.4},translation3{4,-2,1};
    const auto output3=gfx::transform3(input3,scale3,angles3,translation3);
    ASSERT_EQ(output3.size(),input3.size());
    for(std::size_t i=0;i<input3.size();++i){
        const auto p=input3[i];
        const auto ref=gfx::rotate3(gfx::rotate3(gfx::rotate3(
            {p.x*scale3.x,p.y*scale3.y,p.z*scale3.z},0,angles3.x),1,angles3.y),2,angles3.z);
        EXPECT_NEAR(output3[i].x,ref.x+translation3.x,1e-12);
        EXPECT_NEAR(output3[i].y,ref.y+translation3.y,1e-12);
        EXPECT_NEAR(output3[i].z,ref.z+translation3.z,1e-12);
    }
    const std::array<gfx::Vec4,2> input4{{{1,2,3,4},{-2,1,0,2}}};
    const gfx::Vec4 scale4{-2,.5,1.2,0},translation4{4,-2,1,.25};
    const std::array<double,6> angles4{.1,-.4,.8,.35,-.3,.7};
    const std::array<std::array<int,2>,6> planes{{{0,1},{0,2},{0,3},{1,2},{1,3},{2,3}}};
    const auto output4=gfx::transform4(input4,scale4,angles4,translation4);
    ASSERT_EQ(output4.size(),input4.size());
    for(std::size_t i=0;i<input4.size();++i){
        auto p=input4[i];
        p={p.x*scale4.x,p.y*scale4.y,p.z*scale4.z,p.w*scale4.w};
        for(std::size_t j=0;j<planes.size();++j)p=gfx::rotate4(p,planes[j][0],planes[j][1],angles4[j]);
        EXPECT_NEAR(output4[i].x,p.x+translation4.x,1e-12);
        EXPECT_NEAR(output4[i].y,p.y+translation4.y,1e-12);
        EXPECT_NEAR(output4[i].z,p.z+translation4.z,1e-12);
        EXPECT_NEAR(output4[i].w,p.w+translation4.w,1e-12);
    }
    EXPECT_EQ(input3[0].x,1);EXPECT_EQ(input4[0].w,4);
    EXPECT_TRUE(gfx::transform3({}, {1,1,1},{0,0,0},{0,0,0}).empty());
    EXPECT_TRUE(gfx::transform4({}, {1,1,1,1},{},{0,0,0,0}).empty());
    EXPECT_THROW(gfx::transform3(input3,{NAN,1,1},{0,0,0},{0,0,0}),std::runtime_error);
    EXPECT_THROW(gfx::transform3(input3,{1e9,1,1},{0,0,0},{0,0,0}),std::runtime_error);
    EXPECT_THROW(gfx::transform4(input4,{1,1,1,1},{0,0,0,0,0,NAN},{0,0,0,0}),std::runtime_error);
    EXPECT_THROW(gfx::transform4(input4,{1,1,1,1e9},{},{0,0,0,0}),std::runtime_error);
    const std::vector<gfx::Vec3> too_many(gfx::max_mesh_vertices+1);
    EXPECT_THROW(gfx::transform3(too_many,{1,1,1},{0,0,0},{0,0,0}),std::runtime_error);
}

TEST(GraphicsTest, BatchTransformBuiltinsMatchInterpreterAndVM) {
    const std::string source=R"(
        let points=[[1,2,3],[-2,0,4]];
        println(gfx_transform3(points,[2,-1,0],[0,0,0],[4,5,6]));
        println(points);
        let result=gfx_transform4([[1,0,0,0]],[1,1,1,1],
            [0,0,1.5707963267948966,0,0,0],[1,2,3,4]);
        println(abs(result[0][0]-1)<0.00001 && abs(result[0][3]-5)<0.00001);
        println(gfx_transform4([[1,2,3,4]],[2,-1,0,3],[0,0,0,0,0,0],[4,5,6,7]));
        println(gfx_transform3([],[1,1,1],[0,0,0],[0,0,0]));
    )";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[[6, 3, 6], [0, 5, 6]]\n[[1, 2, 3], [-2, 0, 4]]\ntrue\n[[6, 3, 6, 19]]\n[]\n");
    EXPECT_EQ(bytecode.str(),ast.str());
}

TEST(GraphicsTest, RetainedUILayoutNestedWeightsCacheAndHitTest) {
    namespace ui=gfx::ui;
    using D=ui::Direction;
    auto tree=ui::create({D::Column,0,0,0,10,4});
    auto header=ui::add(tree,0,{D::Leaf,20,10,0,0,0});
    auto body=ui::add(tree,0,{D::Row,0,0,1,2,3});
    auto left=ui::add(tree,body,{D::Leaf,20,5,1,0,0});
    auto right=ui::add(tree,body,{D::Leaf,10,5,2,0,0});
    EXPECT_THROW(ui::rect(tree,body),std::runtime_error);
    EXPECT_TRUE(ui::layout(tree,100,80));
    EXPECT_EQ(ui::rect(tree,header),(ui::Rect{10,10,80,10}));
    EXPECT_EQ(ui::rect(tree,body),(ui::Rect{10,24,80,46}));
    EXPECT_EQ(ui::rect(tree,left),(ui::Rect{12,26,34,42}));
    EXPECT_EQ(ui::rect(tree,right),(ui::Rect{49,26,39,42}));
    EXPECT_EQ(ui::hit(tree,20,30),left);
    EXPECT_EQ(ui::hit(tree,47,30),body); // gap
    EXPECT_EQ(ui::hit(tree,50,30),right);
    EXPECT_EQ(ui::hit(tree,100,30),ui::no_node);
    EXPECT_FALSE(ui::layout(tree,100,80));
    ui::set(tree,right,{D::Leaf,10,5,2,0,0});
    EXPECT_FALSE(ui::layout(tree,100,80));
    EXPECT_EQ(ui::stats(tree).layout_passes,1u);
    EXPECT_EQ(ui::stats(tree).cache_hits,2u);
    EXPECT_EQ(ui::stats(tree).nodes,5u);
    ui::set(tree,right,{D::Leaf,10,5,1,0,0});
    EXPECT_THROW(ui::hit(tree,20,30),std::runtime_error);
    EXPECT_TRUE(ui::layout(tree,100,80));
    EXPECT_EQ(ui::stats(tree).layout_passes,2u);
    EXPECT_THROW(ui::set(tree,body,{D::Leaf,0,0,0,0,0}),std::runtime_error);
    EXPECT_THROW(ui::add(tree,left,{}),std::runtime_error);
    EXPECT_THROW(ui::add(tree,999,{}),std::runtime_error);
    EXPECT_THROW(ui::layout(tree,4097,80),std::runtime_error);
    ui::close(tree);
    EXPECT_THROW(ui::stats(tree),std::runtime_error);
}

TEST(GraphicsTest, RetainedUILayoutShrinksWithinParentWithoutOverlap) {
    namespace ui=gfx::ui;
    using D=ui::Direction;
    auto tree=ui::create({D::Row,0,0,0,0,1});
    auto a=ui::add(tree,0,{D::Leaf,5,0,0,0,0});
    auto b=ui::add(tree,0,{D::Leaf,5,0,0,0,0});
    auto c=ui::add(tree,0,{D::Leaf,5,0,0,0,0});
    EXPECT_TRUE(ui::layout(tree,10,4));
    EXPECT_EQ(ui::rect(tree,a),(ui::Rect{0,0,2,4}));
    EXPECT_EQ(ui::rect(tree,b),(ui::Rect{3,0,3,4}));
    EXPECT_EQ(ui::rect(tree,c),(ui::Rect{7,0,3,4}));
    EXPECT_EQ(ui::hit(tree,2,0),0u);
    EXPECT_TRUE(ui::layout(tree,0,0));
    EXPECT_EQ(ui::hit(tree,0,0),ui::no_node);
    EXPECT_EQ(ui::rect(tree,c).width,0);
    ui::close(tree);
}

TEST(GraphicsTest, RetainedUIBuiltinsMatchInterpreterAndVM) {
    const std::string source=R"(
        let tree=gfx_ui_create(["row",0,0,0,2,2]);
        let a=gfx_ui_add(tree,0,["leaf",10,0,1,0,0]);
        let b=gfx_ui_add(tree,0,["leaf",10,0,2,0,0]);
        println(gfx_ui_layout(tree,44,20));
        println(gfx_ui_rect(tree,a));
        println(gfx_ui_rect(tree,b));
        println(gfx_ui_hit(tree,20,10));
        println(gfx_ui_layout(tree,44,20));
        let stats=gfx_ui_stats(tree);
        println(stats.nodes,stats.layout_passes,stats.cache_hits);
        gfx_ui_close(tree);
    )";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"true\n[2, 2, 16, 16]\n[20, 2, 22, 16]\n2\nfalse\n3 1 1\n");
    EXPECT_EQ(bytecode.str(),ast.str());
}

TEST(GraphicsTest, RetainedUIResourceCapsAndCloseReclaimNodes) {
    namespace ui=gfx::ui;
    using D=ui::Direction;
    std::array<ui::TreeHandle,4> trees{};
    for(auto& tree:trees){
        tree=ui::create({D::Column,0,0,0,0,0});
        for(std::size_t i=1;i<ui::max_nodes;++i)ui::add(tree,0,{D::Leaf,0,0,1,0,0});
        EXPECT_EQ(ui::stats(tree).nodes,ui::max_nodes);
        EXPECT_THROW(ui::add(tree,0,{}),std::runtime_error);
    }
    EXPECT_THROW(ui::create({}),std::runtime_error);
    ui::close(trees[0]);
    trees[0]=ui::create({});
    EXPECT_EQ(ui::stats(trees[0]).nodes,1u);
    for(auto tree:trees)ui::close(tree);
    EXPECT_THROW(ui::create({D::Row,-1,0,0,0,0}),std::runtime_error);
}

TEST(GraphicsTest, RetainedWidgetsFocusActivationDisabledAndCachedPaint) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;
    auto t=ui::create({D::Row,0,0,0,0,0});
    const auto a=ui::add(t,0,{D::Leaf,0,0,1,0,0});
    const auto b=ui::add(t,0,{D::Leaf,0,0,1,0,0});
    const auto c=ui::add(t,0,{D::Leaf,0,0,1,0,0});
    ui::widget(t,a,{K::Button,"Run",true,false});
    ui::widget(t,b,{K::CheckBox,"Cache",true,false});
    ui::widget(t,c,{K::Button,"Disabled",false,false});
    ui::layout(t,120,32);
    auto frame=gfx::canvas(120,32);
    EXPECT_TRUE(ui::render(t,frame));EXPECT_FALSE(ui::render(t,frame));
    EXPECT_EQ(ui::stats(t).widgets,3u);
    EXPECT_EQ(ui::stats(t).paint_passes,1u);EXPECT_EQ(ui::stats(t).paint_hits,1u);
    auto e=ui::dispatch(t,{100,5,0,0,false},1,false);
    EXPECT_EQ(e.focus,a);EXPECT_EQ(e.hover,ui::no_node);
    EXPECT_TRUE(ui::render(t,frame));EXPECT_FALSE(ui::render(t,frame));
    e=ui::dispatch(t,{100,5,0,0,false},1,true);
    EXPECT_EQ(e.focus,b);EXPECT_EQ(e.activated,b);EXPECT_TRUE(e.checked);
    EXPECT_TRUE(ui::checked(t,b));EXPECT_TRUE(ui::render(t,frame));
    e=ui::dispatch(t,{100,5,5,5,true},0,true); // one activation, press position wins
    EXPECT_EQ(e.activated,a);EXPECT_EQ(e.focus,a);
    e=ui::dispatch(t,{5,5,100,5,true},0,false);
    EXPECT_EQ(e.activated,ui::no_node);EXPECT_EQ(e.focus,ui::no_node);
    e=ui::dispatch(t,{5,5,0,0,false},-1,true);
    EXPECT_EQ(e.activated,b);EXPECT_FALSE(ui::checked(t,b));
    auto colors=ui::Theme{};colors.background={1,2,3};colors.button={10,20,30};
    ui::theme(t,colors);EXPECT_TRUE(ui::render(t,frame));
    ui::theme(t,colors);EXPECT_FALSE(ui::render(t,frame));
    EXPECT_TRUE(ui::render(t,frame,true));
    EXPECT_THROW(ui::widget(t,0,{K::Button,"invalid",true,false}),std::runtime_error);
    EXPECT_THROW(ui::widget(t,a,{K::Label,std::string(257,'a'),true,false}),std::runtime_error);
    EXPECT_THROW(ui::checked(t,a),std::runtime_error);
    auto other=gfx::canvas(120,32);EXPECT_TRUE(ui::render(t,other));
    gfx::close(other);EXPECT_THROW(ui::render(t,other),std::runtime_error);
    gfx::close(frame);ui::close(t);
}

TEST(GraphicsTest, RetainedWidgetTextClipsToItsBounds) {
    namespace ui=gfx::ui;using D=ui::Direction;
    auto t=ui::create({D::Row,0,0,0,0,0});
    auto left=ui::add(t,0,{D::Leaf,14,0,0,0,0});
    ui::add(t,0,{D::Leaf,0,0,1,0,0});
    ui::widget(t,left,{ui::WidgetKind::Label,"WWWWWWWW",true,false});
    ui::layout(t,40,20);
    auto frame=gfx::canvas(40,20);
    auto theme=ui::Theme{};
    theme.background={7,8,9};theme.foreground={255,255,255};theme.scale=1;
    ui::theme(t,theme);ui::render(t,frame);
    bool drawn=false;
    for(int y=0;y<20;++y)for(int x=0;x<40;++x){
        if(x>=14)EXPECT_EQ(gfx::get_pixel(frame,x,y),theme.background);
        else if(gfx::get_pixel(frame,x,y)!=theme.background)drawn=true;
    }
    EXPECT_TRUE(drawn);
    gfx::close(frame);ui::close(t);
}

TEST(GraphicsTest, RetainedWidgetBuiltinsMatchInterpreterAndVM) {
    const std::string source=R"(
        let t=gfx_ui_create(["row",0,0,0,0,0]);
        let a=gfx_ui_add(t,0,["leaf",0,0,1,0,0]);
        let b=gfx_ui_add(t,0,["leaf",0,0,1,0,0]);
        gfx_ui_widget(t,a,["button","Run",true,false]);
        gfx_ui_widget(t,b,["checkbox","Save",true,false]);
        gfx_ui_layout(t,80,30);
        let frame=gfx_canvas(80,30);
        println(gfx_ui_render(t,frame,false));
        println(gfx_ui_render(t,frame,false));
        let input={"mouse_x":0,"mouse_y":0,"left_press_x":60,"left_press_y":10,"mouse_pressed":1};
        let e=gfx_ui_dispatch(t,input,0,false);
        println(e.activated,e.focus,e.checked,gfx_ui_checked(t,b));
        println(gfx_ui_render(t,frame,false));
        println(gfx_ui_render(t,frame,false));
        gfx_close(frame);gfx_ui_close(t);
    )";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"true\nfalse\n2 2 true true\ntrue\nfalse\n");
    EXPECT_EQ(bytecode.str(),ast.str());
}

TEST(GraphicsTest, RetainedTextFieldUTF8BoundariesAndCache) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;using A=gfx::EditAction;
    auto t=ui::create({D::Row,0,0,0,0,0});
    auto field=ui::add(t,0,{D::Leaf,0,0,1,0,0});
    auto button=ui::add(t,0,{D::Leaf,0,0,1,0,0});
    ui::widget(t,field,{K::TextField,"A\xc3\xa9",true,false});
    ui::widget(t,button,{K::Button,"OK",true,false});
    ui::layout(t,100,25);auto frame=gfx::canvas(100,25);
    EXPECT_FALSE(ui::edit(t,std::array{gfx::TextEdit{A::Insert,"x"}}));
    auto event=ui::dispatch(t,{0,0,0,0,false},1,true);
    EXPECT_EQ(event.focus,field);EXPECT_EQ(event.activated,ui::no_node);
    EXPECT_TRUE(ui::render(t,frame));EXPECT_FALSE(ui::render(t,frame));
    EXPECT_TRUE(ui::edit(t,std::array{gfx::TextEdit{A::Left,""},gfx::TextEdit{A::Insert,"\xf0\x9f\x99\x82"}}));
    EXPECT_EQ(ui::value(t,field),"A\xf0\x9f\x99\x82\xc3\xa9");
    EXPECT_TRUE(ui::render(t,frame));EXPECT_FALSE(ui::render(t,frame));
    EXPECT_TRUE(ui::edit(t,std::array{gfx::TextEdit{A::Backspace,""},gfx::TextEdit{A::Delete,""}}));
    EXPECT_EQ(ui::value(t,field),"A");
    EXPECT_THROW(ui::edit(t,std::array{gfx::TextEdit{A::Insert,"B"},gfx::TextEdit{A::Insert,"\xed\xa0\x80"}}),std::runtime_error);
    EXPECT_EQ(ui::value(t,field),"A");
    EXPECT_THROW(ui::widget(t,field,{K::TextField,"\n",true,false}),std::runtime_error);
    ui::widget(t,field,{K::TextField,std::string(255,'a'),true,false});
    EXPECT_FALSE(ui::edit(t,std::array{gfx::TextEdit{A::Insert,"\xc3\xa9"}}));
    EXPECT_TRUE(ui::edit(t,std::array{gfx::TextEdit{A::Insert,"b"}}));
    EXPECT_EQ(ui::value(t,field).size(),256u);
    EXPECT_TRUE(ui::render(t,frame));EXPECT_FALSE(ui::render(t,frame));
    event=ui::dispatch(t,{0,0,0,0,false},1,false);EXPECT_EQ(event.focus,button);
    EXPECT_FALSE(ui::edit(t,std::array{gfx::TextEdit{A::Backspace,""}}));
    EXPECT_THROW(ui::value(t,button),std::runtime_error);
    gfx::close(frame);ui::close(t);
}

TEST(GraphicsTest, TextFieldBuiltinsMatchInterpreterAndVM) {
    const std::string source=R"(
        let t=gfx_ui_create(["row",0,0,0,0,0]);
        let a=gfx_ui_add(t,0,["leaf",0,0,1,0,0]);
        gfx_ui_widget(t,a,["text","abc",true,false]);
        gfx_ui_layout(t,80,30);
        let input={"mouse_x":0,"mouse_y":0,"left_press_x":0,"left_press_y":0,"mouse_pressed":0};
        let e=gfx_ui_dispatch(t,input,1,false);
        println(e.focus,e.activated);
        println(gfx_ui_edit(t,[[3,""],[0,"X"],[2,""]]));
        println(gfx_ui_value(t,a));
        let frame=gfx_canvas(80,30);
        println(gfx_ui_render(t,frame,false));
        println(gfx_ui_render(t,frame,false));
        println(len(gfx_poll(frame).text_events));
        gfx_close(frame);gfx_ui_close(t);
    )";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"1 -1\ntrue\nabX\ntrue\nfalse\n0\n");
    EXPECT_EQ(bytecode.str(),ast.str());
}

TEST(GraphicsTest, OrderedUIRoutesTextToItsFocusBeforeAndAfterTabAndClick) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;using A=gfx::UiAction;
    auto t=ui::create({D::Row,0,0,0,0,0});
    auto a=ui::add(t,0,{D::Leaf,0,0,1,0,0});
    auto b=ui::add(t,0,{D::Leaf,0,0,1,0,0});
    auto c=ui::add(t,0,{D::Leaf,0,0,1,0,0});
    ui::widget(t,a,{K::TextField,"",true,false});
    ui::widget(t,b,{K::TextField,"",true,false});
    ui::widget(t,c,{K::CheckBox,"Check",true,false});
    ui::layout(t,120,30);
    const auto event=ui::dispatch_events(t,5,5,std::array{
        gfx::UiInputEvent{A::TabForward},
        gfx::UiInputEvent{A::Insert,0,0,"X"},
        gfx::UiInputEvent{A::TabForward},
        gfx::UiInputEvent{A::Insert,0,0,"Y"},
        gfx::UiInputEvent{A::Press,5,5},
        gfx::UiInputEvent{A::Insert,0,0,"Z"},
        gfx::UiInputEvent{A::Press,100,5},
        gfx::UiInputEvent{A::Activate},
        gfx::UiInputEvent{A::TabBackward},
        gfx::UiInputEvent{A::Insert,0,0,"!"}
    });
    EXPECT_EQ(ui::value(t,a),"XZ");EXPECT_EQ(ui::value(t,b),"Y!");
    EXPECT_EQ(event.focus,b);EXPECT_EQ(event.hover,a);
    ASSERT_EQ(event.activations.size(),2u);
    EXPECT_EQ(event.activations[0].id,c);EXPECT_TRUE(event.activations[0].checked);
    EXPECT_EQ(event.activations[1].id,c);EXPECT_FALSE(event.activations[1].checked);
    EXPECT_THROW(ui::dispatch_events(t,0,0,std::array{
        gfx::UiInputEvent{A::Insert,0,0,"bad"},gfx::UiInputEvent{A::Insert,0,0,"\xc0\x80"}}),std::runtime_error);
    EXPECT_EQ(ui::value(t,b),"Y!");
    auto frame=gfx::canvas(120,30);EXPECT_TRUE(ui::render(t,frame));
    auto empty=ui::dispatch_events(t,5,5,{});EXPECT_FALSE(empty.redraw);
    EXPECT_FALSE(ui::render(t,frame));
    gfx::close(frame);ui::close(t);
}

TEST(GraphicsTest, OrderedUIBuiltinsMatchInterpreterAndVM) {
    const std::string source=R"(
        let t=gfx_ui_create(["row",0,0,0,0,0]);
        let a=gfx_ui_add(t,0,["leaf",0,0,1,0,0]);
        let b=gfx_ui_add(t,0,["leaf",0,0,1,0,0]);
        gfx_ui_widget(t,a,["text","",true,false]);
        gfx_ui_widget(t,b,["text","",true,false]);
        gfx_ui_layout(t,100,30);
        let e=gfx_ui_dispatch_events(t,{"mouse_x":0,"mouse_y":0,"ui_events":[[8,0,0,""],[0,0,0,"X"],[8,0,0,""],[0,0,0,"Y"]]});
        println(gfx_ui_value(t,a),gfx_ui_value(t,b),e.focus,len(e.activations));
        gfx_ui_close(t);
    )";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"X Y 2 0\n");
    EXPECT_EQ(bytecode.str(),ast.str());
}

TEST(GraphicsTest, FontLoadingBlockedByFFISandbox) {
    std::ostringstream out;Interpreter interp(out);
    SandboxConfig config;config.enabled=true;interp.set_sandbox(config);
    const auto call=[&](const char* name,std::vector<Value> args) {
        return interp.globals()->get(Token{TokenType::Identifier,name,1,1})
            .as_callable()->call(interp,args);
    };
    EXPECT_THROW(call("gfx_font_available",{}),RuntimeError);
    EXPECT_THROW(call("gfx_font_load",{Value("x.ttf"),Value(16.0)}),RuntimeError);
}

TEST(GraphicsTest, OptionalScalableFontsAndBoundedCache) {
    const auto* path=std::getenv("RAVEN_TEST_FONT");
    if(!path||!*path)GTEST_SKIP()<<"Set RAVEN_TEST_FONT to an installed scalable font.";
    ASSERT_TRUE(gfx::font::available());
    namespace f=gfx::font;namespace u=gfx::ui;using D=u::Direction;using K=u::WidgetKind;
    const auto font=f::load(path,24);
    struct Guard {f::Handle h;~Guard(){f::close(h);}} guard{font};
    const auto m=f::measure(font,"Raven");
    EXPECT_GT(m.width,0);EXPECT_GT(m.line_height,0);EXPECT_GT(m.ascender,0);
    const auto first=f::stats(font);EXPECT_GT(first.glyphs,0u);EXPECT_GT(first.mask_bytes,0u);
    EXPECT_EQ(f::measure(font,"Raven").width,m.width);
    const auto second=f::stats(font);EXPECT_EQ(second.misses,first.misses);EXPECT_GT(second.hits,first.hits);
    auto canvas=gfx::canvas(200,60);gfx::clear(canvas,{0,0,0});
    gfx::font_text(canvas,font,2,0,"Raven \xce\xa9 \xd0\x96",{255,255,255});
    int partial=0,bright=0;
    for(int y=0;y<60;++y)for(int x=0;x<200;++x){
        auto p=gfx::get_pixel(canvas,x,y);if(p.r>0&&p.r<255)++partial;if(p.r==255)++bright;
    }
    EXPECT_GT(partial,0);EXPECT_GT(bright,0);
    EXPECT_THROW(f::measure(font,"\xc0\x80"),std::runtime_error);
    EXPECT_THROW(f::measure(font,"a\nb"),std::runtime_error);
    EXPECT_THROW(f::measure(font,std::string(4097,'x')),std::runtime_error);
    EXPECT_THROW(f::load(path,129),std::runtime_error);
    EXPECT_THROW(f::load("Raven-font-file-does-not-exist.ttf",24),std::runtime_error);
    gfx::font_text(canvas,font,std::numeric_limits<int>::min(),std::numeric_limits<int>::max(),"test",{255,255,255});
    auto t=u::create({D::Row,0,0,0,0,0});
    auto id=u::add(t,0,{D::Leaf,0,0,1,0,0});
    u::widget(t,id,{K::TextField,"Raven \xce\xa9",true,false});
    u::layout(t,200,60);u::dispatch(t,{},1,false);
    u::set_font(t,font);EXPECT_TRUE(u::render(t,canvas));EXPECT_FALSE(u::render(t,canvas));
    EXPECT_TRUE(u::edit(t,std::array{gfx::TextEdit{gfx::EditAction::Insert,"!"}}));
    EXPECT_TRUE(u::render(t,canvas));EXPECT_FALSE(u::render(t,canvas));
    u::set_font(t,0);EXPECT_TRUE(u::render(t,canvas));
    const auto large=f::load(path,128);
    for(unsigned cp=0x100;cp<0x800;++cp){
        std::string text{static_cast<char>(0xc0|(cp>>6)),static_cast<char>(0x80|(cp&63))};
        f::measure(large,text);
    }
    const auto bounded=f::stats(large);
    EXPECT_LE(bounded.glyphs,512u);EXPECT_LE(bounded.mask_bytes,1024u*1024u);EXPECT_GT(bounded.evictions,0u);
    f::close(large);EXPECT_THROW(f::measure(large,"a"),std::runtime_error);
    u::close(t);gfx::close(canvas);
}

TEST(GraphicsTest, OptionalFontBuiltinsMatchInterpreterAndVM) {
    const auto* path=std::getenv("RAVEN_TEST_FONT");
    if(!path||!*path)GTEST_SKIP()<<"Set RAVEN_TEST_FONT to an installed scalable font.";
    ASSERT_TRUE(gfx::font::available());
    const std::string source=R"(
        let f=gfx_font_load(get_env("RAVEN_TEST_FONT"),24);
        let s=gfx_font_measure(f,"Raven");
        println(s[0]>0,s[1]>0,gfx_font_available());
        let c=gfx_canvas(140,48);
        gfx_font_text(c,f,3,2,"Raven",255,255,255);
        let t=gfx_ui_create(["row",0,0,0,0,0]);
        let a=gfx_ui_add(t,0,["leaf",0,0,1,0,0]);
        gfx_ui_widget(t,a,["label","Scalable text",true,false]);
        gfx_ui_layout(t,140,48);
        gfx_ui_font(t,f);
        println(gfx_ui_render(t,c,false),gfx_ui_render(t,c,false));
        println(gfx_font_stats(f).hits>0);
        gfx_ui_close(t);gfx_close(c);gfx_font_close(f);
    )";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"true true true\ntrue false\ntrue\n");
    EXPECT_EQ(bytecode.str(),ast.str());
}

TEST(GraphicsTest, ShapingLibraryLoadingBlockedByFFISandbox) {
    std::ostringstream out;Interpreter interp(out);
    SandboxConfig config;config.enabled=true;interp.set_sandbox(config);
    const auto call=[&](const char* name,std::vector<Value> args) {
        return interp.globals()->get(Token{TokenType::Identifier,name,1,1}).as_callable()->call(interp,args);
    };
    EXPECT_THROW(call("gfx_font_shaping_available",{}),RuntimeError);
    EXPECT_THROW(call("gfx_font_load_shaped",{Value("x.ttf"),Value(16.0)}),RuntimeError);
}

TEST(GraphicsTest, OptionalShapingVisualRunsAndCarets) {
    const auto* path=std::getenv("RAVEN_TEST_FONT");
    const auto* enabled=std::getenv("RAVEN_TEST_SHAPING");
    if(!path||!*path||!enabled||std::string(enabled)!="1")GTEST_SKIP()<<"Set RAVEN_TEST_FONT and RAVEN_TEST_SHAPING=1.";
    ASSERT_TRUE(gfx::font::shaping_available());
    std::ifstream in(path,std::ios::binary);
    ASSERT_TRUE(in);
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)),{});
    auto shaper=gfx::shaping::create(bytes,24);
    const auto clusters=[](const gfx::shaping::Layout& l){
        std::vector<std::uint32_t> result;for(const auto& g:l.glyphs)result.push_back(g.cluster);return result;
    };
    const std::string hebrew="\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d";
    auto rtl=shaper->layout(hebrew);
    EXPECT_TRUE(rtl.rtl);EXPECT_EQ(clusters(rtl),(std::vector<std::uint32_t>{6,4,2,0}));
    EXPECT_GT(rtl.width,0);EXPECT_EQ(rtl.caret(0),rtl.width);EXPECT_EQ(rtl.caret(hebrew.size()),0);
    EXPECT_GT(rtl.caret(2),rtl.caret(4));
    auto mixed=shaper->layout(hebrew+" 123");
    EXPECT_EQ(clusters(mixed),(std::vector<std::uint32_t>{9,10,11,8,6,4,2,0}));
    auto ltr=shaper->layout("A "+hebrew+" 123 B");
    EXPECT_FALSE(ltr.rtl);
    EXPECT_EQ(clusters(ltr),(std::vector<std::uint32_t>{0,1,11,12,13,10,8,6,4,2,14,15}));
    const auto mark=shaper->layout("\xd7\xa9\xd6\xb8");
    ASSERT_EQ(mark.glyphs.size(),2u);EXPECT_EQ(mark.glyphs[0].cluster,0u);EXPECT_EQ(mark.glyphs[1].cluster,0u);
    ASSERT_EQ(mark.clusters.size(),1u);EXPECT_EQ(mark.caret(2),mark.caret(0));
    EXPECT_EQ(mark.caret(4),0);
    // A glyph cluster may contain two independently editable graphemes.
    const auto ligature=shaper->layout("fi");
    ASSERT_EQ(ligature.glyphs.size(),1u);
    ASSERT_EQ(ligature.clusters.size(),1u);
    // Arabic lam-alef forms a contextual ligature in the DejaVu test face.
    auto arabic=shaper->layout("\xd8\xb3\xd9\x84\xd8\xa7\xd9\x85");
    EXPECT_TRUE(arabic.rtl);EXPECT_EQ(clusters(arabic),(std::vector<std::uint32_t>{6,2,0}));
    EXPECT_EQ(arabic.caret(0),arabic.width);EXPECT_EQ(arabic.caret(8),0);
    EXPECT_THROW(shaper->layout("\xc0\x80"),std::runtime_error);
    EXPECT_THROW(shaper->layout(std::string(4097,'x')),std::runtime_error);
    const auto font=gfx::font::load_shaped(path,24);
    EXPECT_EQ(gfx::font::measure(font,hebrew).width,rtl.width);
    EXPECT_EQ(gfx::font::caret(font,hebrew,0),rtl.width);
    EXPECT_EQ(gfx::font::caret(font,hebrew,hebrew.size()),0);
    EXPECT_THROW(gfx::font::caret(font,hebrew,1),std::runtime_error);
    const auto before=gfx::font::stats(font);
    auto canvas=gfx::canvas(200,40);gfx::clear(canvas,{0,0,0});
    gfx::font_text(canvas,font,4,0,hebrew,{255,255,255});
    auto after=gfx::font::stats(font);EXPECT_GT(after.shape_hits,before.shape_hits);
    EXPECT_EQ(after.shape_misses,before.shape_misses);
    EXPECT_GT(after.mask_bytes,0u);
    for(int i=0;i<150;++i)gfx::font::measure(font,hebrew+" "+std::to_string(i));
    after=gfx::font::stats(font);EXPECT_LE(after.shaped_runs,64u);
    EXPECT_LE(after.shape_bytes,256u*1024u);EXPECT_GT(after.shape_evictions,0u);
    namespace u=gfx::ui;using D=u::Direction;using K=u::WidgetKind;
    auto t=u::create({D::Row,0,0,0,0,0});
    auto id=u::add(t,0,{D::Leaf,0,0,1,0,0});
    u::widget(t,id,{K::TextField,hebrew,true,false});
    u::layout(t,200,40);u::set_font(t,font);u::dispatch(t,{},1,false);
    EXPECT_TRUE(u::render(t,canvas));EXPECT_FALSE(u::render(t,canvas));
    u::edit(t,std::array{gfx::TextEdit{gfx::EditAction::Home,""}});
    EXPECT_TRUE(u::render(t,canvas));EXPECT_FALSE(u::render(t,canvas));
    u::widget(t,id,{K::TextField,"fi",true,false});
    EXPECT_TRUE(u::edit(t,std::array{gfx::TextEdit{gfx::EditAction::Backspace,""}}));
    EXPECT_EQ(u::value(t,id),"f");
    u::close(t);gfx::close(canvas);gfx::font::close(font);
}

TEST(GraphicsTest, OptionalShapingBuiltinsMatchInterpreterAndVM) {
    const auto* enabled=std::getenv("RAVEN_TEST_SHAPING");
    if(!std::getenv("RAVEN_TEST_FONT")||!enabled||std::string(enabled)!="1")GTEST_SKIP();
    const std::string source=R"(
        let f=gfx_font_load_shaped(get_env("RAVEN_TEST_FONT"),24);
        let text=")" "\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d" R"(";
        let s=gfx_font_measure(f,text);
        println(gfx_font_shaping_available(),gfx_font_caret(f,text,0)==s[0],gfx_font_caret(f,text,8));
        let c=gfx_canvas(180,40);
        gfx_font_text(c,f,3,2,text,255,255,255);
        println(gfx_font_stats(f).shape_hits>0);
        gfx_close(c);gfx_font_close(f);
    )";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"true true 0\ntrue\n");
    EXPECT_EQ(bytecode.str(),ast.str());
}

namespace {
std::string grapheme_scalar(unsigned cp){
    if(cp<0x80)return std::string(1,static_cast<char>(cp));
    if(cp<0x800)return {static_cast<char>(0xc0|(cp>>6)),static_cast<char>(0x80|(cp&63))};
    if(cp<0x10000)return {static_cast<char>(0xe0|(cp>>12)),static_cast<char>(0x80|((cp>>6)&63)),static_cast<char>(0x80|(cp&63))};
    return {static_cast<char>(0xf0|(cp>>18)),static_cast<char>(0x80|((cp>>12)&63)),
            static_cast<char>(0x80|((cp>>6)&63)),static_cast<char>(0x80|(cp&63))};
}
}

TEST(GraphicsTest, Unicode17ExtendedGraphemeConformance) {
    namespace g=gfx::grapheme;
    std::ifstream file("tests/graphics/data/GraphemeBreakTest-17.0.0.txt");
    ASSERT_TRUE(file);
    std::string line,token;unsigned cases=0;
    while(std::getline(file,line)){
        std::istringstream input(line.substr(0,line.find('#')));
        std::string text;std::vector<std::size_t> expected;
        while(input>>token){
            if(token=="\xc3\xb7")expected.push_back(text.size());
            else if(token!="\xc3\x97")text+=grapheme_scalar(static_cast<unsigned>(std::stoul(token,nullptr,16)));
        }
        if(expected.empty())continue;
        SCOPED_TRACE(line);++cases;
        ASSERT_EQ(g::boundaries(text),expected);
        for(std::size_t i=0;i<expected.size();++i){
            const auto byte=expected[i];
            EXPECT_EQ(g::previous(text,byte),i?expected[i-1]:0);
            EXPECT_EQ(g::next(text,byte),i+1<expected.size()?expected[i+1]:text.size());
            EXPECT_EQ(g::at_or_after(text,byte),byte);
        }
    }
    EXPECT_EQ(cases,766u);
    EXPECT_EQ(g::boundaries(""),(std::vector<std::size_t>{0}));
    EXPECT_THROW(g::boundaries("\xed\xa0\x80"),std::runtime_error);
    EXPECT_THROW(g::boundaries("\xc0\x80"),std::runtime_error);
}

TEST(GraphicsTest, TextFieldEditsExtendedGraphemeClusters) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;using A=gfx::EditAction;
    auto t=ui::create({D::Row,0,0,0,0,0});
    auto field=ui::add(t,0,{D::Leaf,0,0,1,0,0});
    ui::widget(t,field,{K::TextField,"",true,false});ui::layout(t,120,30);ui::dispatch(t,{},1,false);
    const std::array<std::string,5> clusters={
        grapheme_scalar(0x05e9)+grapheme_scalar(0x05b8)+grapheme_scalar(0x05c1), // Hebrew marks
        "e"+grapheme_scalar(0x301), // accent
        grapheme_scalar(0x1f469)+grapheme_scalar(0x200d)+grapheme_scalar(0x1f467), // emoji family
        grapheme_scalar(0x1f1ee)+grapheme_scalar(0x1f1f1), // flag
        grapheme_scalar(0x915)+grapheme_scalar(0x94d)+grapheme_scalar(0x937) // Indic conjunct
    };
    for(const auto& cluster:clusters){
        ui::widget(t,field,{K::TextField,"A"+cluster+"B",true,false});
        EXPECT_TRUE(ui::edit(t,std::array{gfx::TextEdit{A::Left,""},gfx::TextEdit{A::Backspace,""}}));
        EXPECT_EQ(ui::value(t,field),"AB");
        ui::widget(t,field,{K::TextField,"A"+cluster+"B",true,false});
        EXPECT_TRUE(ui::edit(t,std::array{gfx::TextEdit{A::Home,""},gfx::TextEdit{A::Right,""},gfx::TextEdit{A::Delete,""}}));
        EXPECT_EQ(ui::value(t,field),"AB");
    }
    // Insertion can merge graphemes across the previous caret. The new
    // caret snaps forward to the end of the merged cluster.
    const auto woman=grapheme_scalar(0x1f469),girl=grapheme_scalar(0x1f467);
    ui::widget(t,field,{K::TextField,woman+girl,true,false});
    ui::edit(t,std::array{gfx::TextEdit{A::Home,""},gfx::TextEdit{A::Right,""},
                          gfx::TextEdit{A::Insert,grapheme_scalar(0x200d)},gfx::TextEdit{A::Backspace,""}});
    EXPECT_EQ(ui::value(t,field),"");
    ui::widget(t,field,{K::TextField,"a",true,false});
    ui::edit(t,std::array{gfx::TextEdit{A::Insert,grapheme_scalar(0x301)},gfx::TextEdit{A::Backspace,""}});
    EXPECT_EQ(ui::value(t,field),"");
    // Restore the ASCII fast path after removing the final non-ASCII cluster.
    ui::edit(t,std::array{gfx::TextEdit{A::Insert,"ASCII"},gfx::TextEdit{A::Backspace,""}});
    EXPECT_EQ(ui::value(t,field),"ASCI");
    ui::close(t);
}

TEST(GraphicsTest, GraphemeEditingBuiltinsMatchInterpreterAndVM) {
    const std::string source=R"(
        let t=gfx_ui_create(["row",0,0,0,0,0]);
        let a=gfx_ui_add(t,0,["leaf",0,0,1,0,0]);
        gfx_ui_widget(t,a,["text","A)" "\xd7\xa9\xd6\xb8" R"(B",true,false]);
        gfx_ui_layout(t,80,30);
        gfx_ui_dispatch_events(t,{"mouse_x":0,"mouse_y":0,"ui_events":[[8,0,0,""],[3,0,0,""],[1,0,0,""]]});
        println(gfx_ui_value(t,a));
        gfx_ui_close(t);
    )";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"AB\n");EXPECT_EQ(bytecode.str(),ast.str());
}

TEST(GraphicsTest, VisualNavigationFallsBackToLogicalGraphemesWithoutFont) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;using A=gfx::EditAction;
    auto t=ui::create({D::Row,0,0,0,0,0});
    auto id=ui::add(t,0,{D::Leaf,0,0,1,0,0});
    const std::string text="A\xd7\xa9\xd6\xb8" "B";
    ui::widget(t,id,{K::TextField,text,true,false});ui::layout(t,100,30);ui::dispatch(t,{},1,false);
    EXPECT_EQ(ui::caret(t,id).byte,text.size());
    EXPECT_TRUE(ui::edit(t,std::array{gfx::TextEdit{A::VisualLeft,""}}));EXPECT_EQ(ui::caret(t,id).byte,5u);
    EXPECT_TRUE(ui::edit(t,std::array{gfx::TextEdit{A::VisualLeft,""}}));EXPECT_EQ(ui::caret(t,id).byte,1u);
    EXPECT_TRUE(ui::edit(t,std::array{gfx::TextEdit{A::VisualRight,""}}));EXPECT_EQ(ui::caret(t,id).byte,5u);
    EXPECT_TRUE(ui::edit(t,std::array{gfx::TextEdit{A::Backspace,""}}));EXPECT_EQ(ui::value(t,id),"AB");
    ui::close(t);
}

TEST(GraphicsTest, OptionalVisualCaretLigaturesAndBidiAffinity) {
    const auto* path=std::getenv("RAVEN_TEST_FONT");
    const auto* enabled=std::getenv("RAVEN_TEST_SHAPING");
    if(!path||!*path||!enabled||std::string(enabled)!="1")GTEST_SKIP();
    ASSERT_TRUE(gfx::font::shaping_available());
    std::ifstream in(path,std::ios::binary);ASSERT_TRUE(in);
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)),{});
    auto shaper=gfx::shaping::create(bytes,24);
    const auto ligature=shaper->layout("fi");
    ASSERT_EQ(ligature.glyphs.size(),1u);
    ASSERT_EQ(ligature.stops.size(),3u);
    EXPECT_GT(ligature.caret(1),0);EXPECT_LT(ligature.caret(1),ligature.width);
    EXPECT_EQ(ligature.move_visual(0,false,1).byte,1u);
    EXPECT_EQ(ligature.move_visual(1,false,1).byte,2u);
    const std::string hebrew="\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d";
    const auto rtl=shaper->layout(hebrew);
    ASSERT_EQ(rtl.stops.size(),5u);
    EXPECT_EQ(rtl.stops.front().byte,hebrew.size());EXPECT_EQ(rtl.stops.back().byte,0u);
    const auto moved=rtl.move_visual(hebrew.size(),false,1);
    EXPECT_EQ(moved.byte,6u);EXPECT_GT(moved.x,0);
    EXPECT_EQ(rtl.move_visual(moved.byte,moved.trailing,-1).byte,hebrew.size());
    const auto mixed=shaper->layout("A "+hebrew+" 123 B");
    const auto leading=mixed.visual_caret(2,false),trailing=mixed.visual_caret(2,true);
    EXPECT_FALSE(leading.trailing);EXPECT_TRUE(trailing.trailing);EXPECT_GT(leading.x,trailing.x);
    // Every visual stop is reversible, including multiple logical offsets
    // at equal x and the two affinities for a single logical boundary.
    for(std::size_t i=0;i<mixed.stops.size();++i){
        auto p=mixed.stops[i];
        EXPECT_EQ(mixed.visual_caret(p.byte,p.trailing),p);
        if(i+1<mixed.stops.size()){
            auto q=mixed.move_visual(p.byte,p.trailing,1);EXPECT_EQ(q,mixed.stops[i+1]);
            EXPECT_EQ(mixed.move_visual(q.byte,q.trailing,-1),p);
        }
    }
    const auto mark=shaper->layout("\xd7\xa9\xd6\xb8");
    EXPECT_EQ(mark.stops.size(),2u);EXPECT_EQ(mark.caret(2),mark.caret(0));
    const auto font=gfx::font::load_shaped(path,24);
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;using A=gfx::UiAction;
    auto t=ui::create({D::Row,0,0,0,0,0});
    auto id=ui::add(t,0,{D::Leaf,0,0,1,0,0});
    ui::widget(t,id,{K::TextField,hebrew,true,false});
    ui::layout(t,140,36);ui::set_font(t,font);ui::dispatch(t,{},1,false);
    EXPECT_EQ(ui::caret(t,id).x,0);EXPECT_EQ(ui::caret(t,id).byte,8u);
    auto frame=gfx::canvas(140,36);EXPECT_TRUE(ui::render(t,frame));EXPECT_FALSE(ui::render(t,frame));
    ui::dispatch_events(t,0,0,std::array{gfx::UiInputEvent{A::VisualRight}});
    EXPECT_EQ(ui::caret(t,id).byte,6u);EXPECT_GT(ui::caret(t,id).x,0);
    EXPECT_TRUE(ui::render(t,frame));EXPECT_FALSE(ui::render(t,frame));
    ui::dispatch_events(t,0,0,std::array{gfx::UiInputEvent{A::VisualLeft}});
    EXPECT_EQ(ui::caret(t,id).byte,8u);EXPECT_EQ(ui::caret(t,id).x,0);
    ui::widget(t,id,{K::TextField,"fi",true,false});
    ui::dispatch_events(t,0,0,std::array{gfx::UiInputEvent{A::VisualLeft}});
    EXPECT_EQ(ui::caret(t,id).byte,1u);EXPECT_GT(ui::caret(t,id).x,0);
    ui::dispatch_events(t,0,0,std::array{gfx::UiInputEvent{A::Backspace}});
    EXPECT_EQ(ui::value(t,id),"i");
    ui::close(t);gfx::close(frame);gfx::font::close(font);
}

TEST(GraphicsTest, VisualCaretBuiltinsMatchInterpreterAndVM) {
    const std::string source=R"(
        let t=gfx_ui_create(["row",0,0,0,0,0]);
        let a=gfx_ui_add(t,0,["leaf",0,0,1,0,0]);
        gfx_ui_widget(t,a,["text","abc",true,false]);
        gfx_ui_layout(t,100,30);
        gfx_ui_dispatch_events(t,{"mouse_x":0,"mouse_y":0,"ui_events":[[8,0,0,""],[11,0,0,""]]});
        let c=gfx_ui_caret(t,a);
        println(c[0],c[1],c[2]);
        gfx_ui_edit(t,[[8,""]]);
        println(gfx_ui_caret(t,a)[0]);
        gfx_ui_close(t);
    )";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"2 24 false\n3\n");EXPECT_EQ(bytecode.str(),ast.str());
}

TEST(GraphicsTest, OptionalFontAuthoredLigatureCaret) {
    const auto* enabled=std::getenv("RAVEN_TEST_SHAPING");
    if(!enabled||std::string(enabled)!="1")GTEST_SKIP();
    ASSERT_TRUE(gfx::font::shaping_available());
    // The original tiny fixture has a 700-unit fi ligature and an
    // author-specified GDEF caret at 200 units (not the midpoint).
    const auto f=gfx::font::load_shaped("tests/graphics/data/VisualCaretFixture.ttf",20);
    EXPECT_EQ(gfx::font::measure(f,"fi").width,14);
    EXPECT_EQ(gfx::font::caret(f,"fi",1),4);
    const auto p=gfx::font::move_visual(f,"fi",0,false,1);
    EXPECT_EQ(p.byte,1u);EXPECT_EQ(p.x,4);
    const auto q=gfx::font::move_visual(f,"fi",p.byte,p.trailing,1);
    EXPECT_EQ(q.byte,2u);EXPECT_EQ(q.x,14);
    gfx::font::close(f);
}

TEST(GraphicsTest, PointerCaretOptInUsesPressPositionAndGraphemeBoundaries) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;using A=gfx::UiAction;
    auto t=ui::create({D::Row,0,0,0,0,0});
    auto id=ui::add(t,0,{D::Leaf,0,0,1,0,0});ui::widget(t,id,{K::TextField,"abcdef",true,false});
    ui::layout(t,100,36);
    ui::dispatch(t,{90,10,8,10,true},0,false);
    EXPECT_EQ(ui::caret(t,id).byte,6u); // existing click-focus behavior
    ui::pointer_caret(t,true);
    ui::dispatch_events(t,90,10,std::array{
        gfx::UiInputEvent{A::Press,44,10},gfx::UiInputEvent{A::Insert,0,0,"X"}});
    EXPECT_EQ(ui::value(t,id),"abcXdef");EXPECT_EQ(ui::caret(t,id).byte,4u);
    // The same press x maps into scrolled content, not its unscrolled prefix.
    ui::widget(t,id,{K::TextField,"abcdef",true,false});ui::layout(t,40,36);
    auto frame=gfx::canvas(40,36);EXPECT_TRUE(ui::render(t,frame));
    ui::dispatch_events(t,0,0,std::array{gfx::UiInputEvent{A::Press,8,10}});
    EXPECT_EQ(ui::caret(t,id).byte,4u);
    EXPECT_TRUE(ui::render(t,frame));EXPECT_FALSE(ui::render(t,frame));
    gfx::close(frame);
    ui::widget(t,id,{K::TextField,"A\xd7\xa9\xd6\xb8" "B",true,false});ui::layout(t,100,36);
    // Bitmap fallback draws codepoints in separate cells but caret hit-test
    // must not split the base+mark cluster. Exact midpoint favors the left.
    ui::dispatch_events(t,0,0,std::array{gfx::UiInputEvent{A::Press,32,10}});
    EXPECT_EQ(ui::caret(t,id).byte,1u);
    ui::dispatch_events(t,0,0,std::array{gfx::UiInputEvent{A::Press,42,10}});
    EXPECT_EQ(ui::caret(t,id).byte,5u);
    ui::close(t);
}

TEST(GraphicsTest, OptionalPointerCaretMixedDirectionAndFontMetrics) {
    const auto* path=std::getenv("RAVEN_TEST_FONT");
    const auto* enabled=std::getenv("RAVEN_TEST_SHAPING");
    if(!path||!*path||!enabled||std::string(enabled)!="1")GTEST_SKIP();
    ASSERT_TRUE(gfx::font::shaping_available());
    const auto font=gfx::font::load_shaped(path,24);
    const std::string hebrew="\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d";
    const int width=gfx::font::measure(font,hebrew).width;
    EXPECT_EQ(gfx::font::hit_visual(font,hebrew,std::numeric_limits<int>::min()).byte,hebrew.size());
    EXPECT_EQ(gfx::font::hit_visual(font,hebrew,std::numeric_limits<int>::max()).byte,0u);
    EXPECT_EQ(gfx::font::hit_visual(font,hebrew,width).byte,0u);
    const auto mixed="A "+hebrew+" 123 B";
    for(int x=-5;x<=gfx::font::measure(font,mixed).width+5;++x){
        const auto p=gfx::font::hit_visual(font,mixed,x);
        EXPECT_EQ(gfx::grapheme::at_or_after(mixed,p.byte),p.byte);
        EXPECT_EQ(gfx::font::visual_caret(font,mixed,p.byte,p.trailing).x,p.x);
    }
    auto basic=gfx::font::load(path,24);
    const std::string text="Raven";
    const int prefix=gfx::font::measure(basic,"Ra").width;
    EXPECT_EQ(gfx::font::hit_visual(basic,text,prefix).byte,2u);
    EXPECT_EQ(gfx::font::hit_visual(basic,text,-100).byte,0u);
    gfx::font::close(basic);
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;using A=gfx::UiAction;
    auto t=ui::create({D::Row,0,0,0,0,0});
    auto id=ui::add(t,0,{D::Leaf,0,0,1,0,0});ui::widget(t,id,{K::TextField,hebrew,true,false});
    ui::layout(t,200,36);ui::set_font(t,font);ui::pointer_caret(t,true);
    ui::dispatch_events(t,0,0,std::array{gfx::UiInputEvent{A::Press,8+width,10}});
    EXPECT_EQ(ui::caret(t,id).byte,0u);EXPECT_EQ(ui::caret(t,id).x,width);
    ui::dispatch_events(t,0,0,std::array{gfx::UiInputEvent{A::Press,8,10}});
    EXPECT_EQ(ui::caret(t,id).byte,hebrew.size());EXPECT_EQ(ui::caret(t,id).x,0);
    ui::close(t);gfx::font::close(font);
}

TEST(GraphicsTest, PointerCaretBuiltinsMatchInterpreterAndVM) {
    const std::string source=R"(
        let t=gfx_ui_create(["row",0,0,0,0,0]);
        let a=gfx_ui_add(t,0,["leaf",0,0,1,0,0]);
        gfx_ui_widget(t,a,["text","abcdef",true,false]);
        gfx_ui_layout(t,100,30);
        gfx_ui_pointer_caret(t,true);
        gfx_ui_dispatch_events(t,{"mouse_x":95,"mouse_y":0,"ui_events":[[7,44,10,""],[0,0,0,"X"]]});
        println(gfx_ui_value(t,a),gfx_ui_caret(t,a)[0]);
        gfx_ui_close(t);
    )";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"abcXdef 4\n");EXPECT_EQ(bytecode.str(),ast.str());
}

TEST(GraphicsTest, TextSelectionReplacementGraphemesAndPaintCache) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;using A=gfx::EditAction;
    const auto t=ui::create({D::Row,0,0,0,0,0});
    const auto id=ui::add(t,0,{D::Leaf,0,0,1,0,0});
    const std::string text="A\xd7\xa9\xd6\xb8" "B";
    ui::widget(t,id,{K::TextField,text,true,false});
    ui::layout(t,100,36);ui::dispatch(t,{},1,false);ui::pointer_caret(t,true);
    auto edits=[&](std::initializer_list<gfx::TextEdit> e){return ui::edit(t,e);};
    EXPECT_TRUE(edits({{A::SelectLeft,""},{A::SelectLeft,""}}));
    EXPECT_EQ(ui::selection(t,id).begin,1u);EXPECT_EQ(ui::selection(t,id).end,6u);
    auto frame=gfx::canvas(100,36);EXPECT_TRUE(ui::render(t,frame));EXPECT_FALSE(ui::render(t,frame));
    const auto theme=ui::Theme{};
    const gfx::Color highlight{static_cast<std::uint8_t>(theme.accent.r*3/8),
                               static_cast<std::uint8_t>(theme.accent.g*3/8),
                               static_cast<std::uint8_t>(theme.accent.b*3/8)};
    EXPECT_EQ(gfx::get_pixel(frame,31,23),highlight); // inter-glyph space
    EXPECT_TRUE(edits({{A::SelectRight,""}}));EXPECT_EQ(ui::selection(t,id).begin,5u);
    EXPECT_TRUE(edits({{A::Insert,"!"}}));EXPECT_EQ(ui::value(t,id),text.substr(0,5)+"!");
    EXPECT_EQ(ui::selection(t,id).begin,6u);EXPECT_EQ(ui::selection(t,id).end,6u);
    EXPECT_TRUE(ui::render(t,frame));EXPECT_FALSE(ui::render(t,frame));
    edits({{A::SelectHome,""},{A::Right,""}});EXPECT_EQ(ui::caret(t,id).byte,6u);
    edits({{A::SelectHome,""},{A::Left,""}});EXPECT_EQ(ui::caret(t,id).byte,0u);
    edits({{A::SelectEnd,""},{A::Backspace,""}});EXPECT_EQ(ui::value(t,id),"");
    ui::widget(t,id,{K::TextField,std::string(256,'a'),true,false});
    edits({{A::SelectHome,""},{A::Insert,std::string(256,'b')}});
    EXPECT_EQ(ui::value(t,id),std::string(256,'b'));
    edits({{A::SelectLeft,""}});
    EXPECT_FALSE(edits({{A::Insert,"too long"}}));
    EXPECT_EQ(ui::selection(t,id).begin,255u);EXPECT_EQ(ui::selection(t,id).end,256u);
    EXPECT_THROW(edits({{A::SelectAll,""},{A::Left,"invalid"}}),std::runtime_error);
    EXPECT_EQ(ui::selection(t,id).begin,255u);
    edits({{A::Delete,""}});EXPECT_EQ(ui::value(t,id).size(),255u);
    edits({{A::SelectAll,""}});ui::dispatch(t,{20,10,20,10,true},0,false);
    EXPECT_EQ(ui::selection(t,id).begin,ui::selection(t,id).end);
    ui::close(t);gfx::close(frame);
}

TEST(GraphicsTest, OptionalBidiSelectionSpansAndLigature) {
    const auto* path=std::getenv("RAVEN_TEST_FONT");
    const auto* enabled=std::getenv("RAVEN_TEST_SHAPING");
    if(!path||!*path||!enabled||std::string(enabled)!="1")GTEST_SKIP();
    ASSERT_TRUE(gfx::font::shaping_available());
    const auto f=gfx::font::load_shaped(path,24);
    const std::string text="A \xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d B";
    std::array<gfx::font::SelectionSpan,256> spans{};
    // First LTR prefix plus first logical Hebrew letter are disjoint visually.
    auto n=gfx::font::selection_spans(f,text,0,4,spans);
    ASSERT_EQ(n,2u);EXPECT_EQ(spans[0].begin,0);
    EXPECT_EQ(spans[0].end,gfx::font::visual_caret(f,text,2,true).x);
    EXPECT_EQ(spans[1].end,gfx::font::visual_caret(f,text,2,false).x);
    EXPECT_LT(spans[0].end,spans[1].begin);
    n=gfx::font::selection_spans(f,text,0,text.size(),spans);
    ASSERT_EQ(n,1u);EXPECT_EQ(spans[0].begin,0);
    EXPECT_EQ(spans[0].end,gfx::font::measure(f,text).width);
    EXPECT_THROW(gfx::font::selection_spans(f,text,3,4,spans),std::runtime_error);
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;using A=gfx::UiAction;
    auto t=ui::create({D::Row,0,0,0,0,0});
    auto id=ui::add(t,0,{D::Leaf,0,0,1,0,0});
    ui::widget(t,id,{K::TextField,text.substr(2,8),true,false});
    ui::layout(t,180,40);ui::set_font(t,f);ui::dispatch(t,{},1,false);
    ui::dispatch_events(t,0,0,std::array{gfx::UiInputEvent{A::SelectVisualRight}});
    EXPECT_EQ(ui::selection(t,id).begin,6u);EXPECT_EQ(ui::selection(t,id).end,8u);
    ui::dispatch_events(t,0,0,std::array{gfx::UiInputEvent{A::VisualLeft}});
    EXPECT_EQ(ui::caret(t,id).byte,8u);
    EXPECT_EQ(ui::selection(t,id).begin,8u);
    ui::dispatch_events(t,0,0,std::array{gfx::UiInputEvent{A::SelectVisualRight},gfx::UiInputEvent{A::Insert,0,0,"X"}});
    EXPECT_EQ(ui::value(t,id),text.substr(2,6)+"X");
    ui::close(t);gfx::font::close(f);
    const auto ligand=gfx::font::load_shaped("tests/graphics/data/VisualCaretFixture.ttf",20);
    ASSERT_EQ(gfx::font::selection_spans(ligand,"fi",0,1,spans),1u);
    EXPECT_EQ(spans[0].begin,0);EXPECT_EQ(spans[0].end,4);
    ASSERT_EQ(gfx::font::selection_spans(ligand,"fi",1,2,spans),1u);
    EXPECT_EQ(spans[0].begin,4);EXPECT_EQ(spans[0].end,14);
    gfx::font::close(ligand);
}

TEST(GraphicsTest, SelectionBuiltinsMatchInterpreterAndVM) {
    const std::string source=R"(
        let t=gfx_ui_create(["row",0,0,0,0,0]);
        let a=gfx_ui_add(t,0,["leaf",0,0,1,0,0]);
        gfx_ui_widget(t,a,["text","abcdef",true,false]);
        gfx_ui_layout(t,100,30);
        gfx_ui_dispatch_events(t,{"mouse_x":0,"mouse_y":0,"ui_events":[[8,0,0,""],[15,0,0,""],[15,0,0,""]]});
        println(gfx_ui_selection(t,a));
        gfx_ui_edit(t,[[0,"X"]]);
        println(gfx_ui_value(t,a),gfx_ui_selection(t,a));
        gfx_ui_edit(t,[[15,""],[2,""]]);
        println(gfx_ui_value(t,a)=="");
        gfx_ui_close(t);
    )";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[4, 6]\nabcdX [5, 5]\ntrue\n");EXPECT_EQ(bytecode.str(),ast.str());
}

TEST(GraphicsTest, PointerDragCapturesFieldAndReplacesSelectedRange) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;using A=gfx::UiAction;
    auto t=ui::create({D::Column,0,0,0,0,0});
    auto a=ui::add(t,0,{D::Leaf,0,36,0,0,0});
    auto b=ui::add(t,0,{D::Leaf,0,36,0,0,0});
    ui::widget(t,a,{K::TextField,"abcdef",true,false});ui::widget(t,b,{K::TextField,"other",true,false});
    ui::layout(t,100,72);ui::pointer_caret(t,true);
    auto dispatch=[&](std::initializer_list<gfx::UiInputEvent> events,bool overflow=false){
        return ui::dispatch_events(t,90,50,events,overflow);
    };
    dispatch({{A::Press,20,10}});
    dispatch({{A::PointerMove,56,50}}); // capture stays with the first field
    EXPECT_EQ(ui::selection(t,a).begin,1u);EXPECT_EQ(ui::selection(t,a).end,4u);
    auto frame=gfx::canvas(100,72);EXPECT_TRUE(ui::render(t,frame));EXPECT_FALSE(ui::render(t,frame));
    dispatch({{A::PointerRelease,68,50},{A::Insert,0,0,"X"}});
    EXPECT_EQ(ui::value(t,a),"aXf");EXPECT_EQ(ui::value(t,b),"other");
    EXPECT_EQ(ui::caret(t,a).byte,2u);
    dispatch({{A::PointerMove,8,10}}); // release ended capture
    EXPECT_EQ(ui::selection(t,a).begin,2u);EXPECT_EQ(ui::selection(t,a).end,2u);
    ui::widget(t,a,{K::TextField,"abcdef",true,false});
    dispatch({{A::Press,8,10},{A::PointerMove,44,10}},true);
    EXPECT_EQ(ui::selection(t,a).end,3u);
    dispatch({{A::PointerMove,80,10}}); // overflow cancels a possibly lost release
    EXPECT_EQ(ui::selection(t,a).end,3u);
    dispatch({{A::Press,20,10},{A::PointerRelease,56,10}}); // release can be final motion
    EXPECT_EQ(ui::selection(t,a).begin,1u);EXPECT_EQ(ui::selection(t,a).end,4u);
    dispatch({{A::Press,8,10},{A::PointerMove,32,10},{A::PointerCancel},{A::PointerMove,80,10}});
    EXPECT_EQ(ui::selection(t,a).end,2u);
    dispatch({{A::Press,8,10},{A::PointerMove,32,10},{A::TabForward},{A::PointerMove,80,10},{A::Insert,0,0,"!"}});
    EXPECT_EQ(ui::selection(t,a).end,2u);EXPECT_EQ(ui::value(t,b),"other!");
    ui::close(t);gfx::close(frame);
}

TEST(GraphicsTest, PointerDragUsesDisplayedScrollAndDoesNotDriftOnRelease) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;using A=gfx::UiAction;
    auto t=ui::create({D::Row,0,0,0,0,0});auto id=ui::add(t,0,{D::Leaf,0,0,1,0,0});
    ui::widget(t,id,{K::TextField,"abcdef",true,false});ui::layout(t,40,36);
    ui::pointer_caret(t,true);ui::dispatch(t,{},1,false);
    auto frame=gfx::canvas(40,36);ui::render(t,frame);
    auto dispatch=[&](std::initializer_list<gfx::UiInputEvent> events){
        return ui::dispatch_events(t,20,10,events);
    };
    // Visible text starts at byte 4. Press at byte 5, move to byte 4.
    dispatch({{A::Press,20,10},{A::PointerMove,8,10}});
    EXPECT_EQ(ui::selection(t,id).begin,4u);EXPECT_EQ(ui::selection(t,id).end,5u);
    ui::render(t,frame); // scroll changed; release at same coordinate must not shift selection
    dispatch({{A::PointerRelease,8,10}});
    EXPECT_EQ(ui::selection(t,id).begin,4u);EXPECT_EQ(ui::selection(t,id).end,5u);
    dispatch({{A::Press,20,10},{A::PointerMove,std::numeric_limits<int>::min(),10}});
    EXPECT_EQ(ui::selection(t,id).begin,0u);EXPECT_EQ(ui::selection(t,id).end,3u);
    dispatch({{A::PointerRelease,std::numeric_limits<int>::max(),10}});
    EXPECT_EQ(ui::selection(t,id).begin,3u);EXPECT_EQ(ui::selection(t,id).end,6u);
    ui::widget(t,id,{K::TextField,"A\xd7\xa9\xd6\xb8" "B",true,false});ui::layout(t,100,36);
    ui::dispatch(t,{},1,false);
    dispatch({{A::Press,20,10},{A::PointerMove,32,10}});
    EXPECT_EQ(ui::selection(t,id).begin,1u);EXPECT_EQ(ui::selection(t,id).end,1u); // tie at midpoint
    dispatch({{A::PointerMove,42,10},{A::PointerRelease,42,10},{A::Backspace}});
    EXPECT_EQ(ui::value(t,id),"AB"); // no split combining sequence
    ui::close(t);gfx::close(frame);
}

TEST(GraphicsTest, OptionalPointerDragRightToLeftSelection) {
    const auto* path=std::getenv("RAVEN_TEST_FONT");
    const auto* enabled=std::getenv("RAVEN_TEST_SHAPING");
    if(!path||!*path||!enabled||std::string(enabled)!="1")GTEST_SKIP();
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;using A=gfx::UiAction;
    auto f=gfx::font::load_shaped(path,24);
    const std::string line="\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d";
    auto t=ui::create({D::Row,0,0,0,0,0});auto id=ui::add(t,0,{D::Leaf,0,0,1,0,0});
    ui::widget(t,id,{K::TextField,line,true,false});ui::layout(t,180,40);ui::set_font(t,f);ui::pointer_caret(t,true);
    const int x=8+gfx::font::visual_caret(f,line,4).x;
    ui::dispatch_events(t,x,10,std::array{gfx::UiInputEvent{A::Press,8,10},gfx::UiInputEvent{A::PointerMove,x,10}});
    EXPECT_EQ(ui::selection(t,id).begin,4u);EXPECT_EQ(ui::selection(t,id).end,8u);
    ui::dispatch_events(t,x,10,std::array{gfx::UiInputEvent{A::PointerRelease,x,10},gfx::UiInputEvent{A::Insert,0,0,"X"}});
    EXPECT_EQ(ui::value(t,id),line.substr(0,4)+"X");
    ui::close(t);gfx::font::close(f);
}

TEST(GraphicsTest, PointerDragBuiltinsMatchInterpreterAndVM) {
    const std::string source=R"(
        let t=gfx_ui_create(["row",0,0,0,0,0]);
        let a=gfx_ui_add(t,0,["leaf",0,0,1,0,0]);
        gfx_ui_widget(t,a,["text","abcdef",true,false]);
        gfx_ui_layout(t,100,30);
        gfx_ui_pointer_caret(t,true);
        gfx_ui_dispatch_events(t,{"mouse_x":95,"mouse_y":0,"ui_events":[[7,20,10,""],[20,56,10,""]]});
        println(gfx_ui_selection(t,a));
        gfx_ui_dispatch_events(t,{"mouse_x":95,"mouse_y":0,"ui_events":[[21,68,10,""],[0,0,0,"X"]]});
        println(gfx_ui_value(t,a),gfx_ui_selection(t,a));
        gfx_ui_dispatch_events(t,{"mouse_x":0,"mouse_y":0,"ui_overflow":true,"ui_events":[[7,8,10,""],[20,20,10,""]]});
        gfx_ui_dispatch_events(t,{"mouse_x":0,"mouse_y":0,"ui_events":[[20,80,10,""]]});
        println(gfx_ui_selection(t,a));
        gfx_ui_close(t);
    )";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[1, 4]\naXf [2, 2]\n[0, 1]\n");EXPECT_EQ(bytecode.str(),ast.str());
}

TEST(GraphicsTest, RetainedDamageMatchesFullPainterAndTracksArea) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;using A=gfx::UiAction;
    auto t=ui::create({D::Column,0,0,0,0,0});
    ui::widget(t,0,{K::Panel,"panel",true,false});
    auto row=ui::add(t,0,{D::Row,0,32,0,0,0});ui::widget(t,row,{K::Panel,"",true,false});
    auto a=ui::add(t,row,{D::Leaf,0,0,1,0,0}),b=ui::add(t,row,{D::Leaf,0,0,1,0,0});
    auto c=ui::add(t,0,{D::Leaf,0,32,0,0,0});
    auto d=ui::add(t,0,{D::Leaf,0,32,0,0,0});
    ui::widget(t,a,{K::TextField,"abcdef",true,false});ui::widget(t,b,{K::CheckBox,"check",true,false});
    ui::widget(t,c,{K::Label,"caption",true,false});ui::widget(t,d,{K::Button,"button",true,false});
    ui::layout(t,160,96);ui::damage_repaint(t,true);ui::pointer_caret(t,true);
    auto partial=gfx::canvas(160,96),full=gfx::canvas(160,96);
    auto compare=[&]{
        EXPECT_TRUE(ui::render(t,partial));
        const auto measured=ui::stats(t);
        EXPECT_TRUE(ui::render(t,full,true));
        for(int y=0;y<96;++y)for(int x=0;x<160;++x)
            EXPECT_EQ(gfx::get_pixel(partial,x,y),gfx::get_pixel(full,x,y))<<"x="<<x<<" y="<<y;
        // Restore ownership of the incremental target; switching canvases
        // correctly demands a full repaint before the next change.
        ui::render(t,partial,true);
        return measured;
    };
    ui::render(t,partial);
    ui::widget(t,c,{K::Label,"new caption",true,false});
    auto measured=compare();EXPECT_EQ(measured.last_paint_pixels,160u*32);EXPECT_EQ(measured.partial_paints,1u);
    ui::dispatch_events(t,20,10,std::array{gfx::UiInputEvent{A::Press,20,10},gfx::UiInputEvent{A::SelectEnd}});
    measured=compare();EXPECT_EQ(measured.last_paint_pixels,80u*32);EXPECT_EQ(measured.partial_paints,2u);
    ui::dispatch_events(t,20,10,std::array{gfx::UiInputEvent{A::Insert,0,0,"Z"}});
    measured=compare();EXPECT_EQ(measured.last_paint_pixels,80u*32);
    ui::dispatch_events(t,100,10,std::array{gfx::UiInputEvent{A::Press,100,10}});
    measured=compare();EXPECT_EQ(measured.last_paint_pixels,160u*32);EXPECT_TRUE(ui::checked(t,b));
    ui::widget(t,b,{K::CheckBox,"disabled",false,true});compare();
    ui::widget(t,d,{K::Label,"label",true,false});compare();
    auto theme=ui::Theme{};theme.scale=1;ui::theme(t,theme);
    measured=compare();EXPECT_EQ(measured.last_paint_pixels,160u*96);
    EXPECT_FALSE(ui::render(t,partial));
    // Explicit force restores a canvas an application has modified.
    gfx::pixel(partial,0,0,{1,2,3});ui::render(t,partial,true);
    EXPECT_EQ(gfx::get_pixel(partial,0,0),gfx::get_pixel(full,0,0));
    ui::damage_repaint(t,false);ui::widget(t,c,{K::Label,"full fallback",true,false});
    measured=compare();EXPECT_EQ(measured.last_paint_pixels,160u*96);
    ui::close(t);gfx::close(partial);gfx::close(full);
}

TEST(GraphicsTest, OptionalShapedDamageMatchesFullClippedSelection) {
    const auto* path=std::getenv("RAVEN_TEST_FONT");
    const auto* enabled=std::getenv("RAVEN_TEST_SHAPING");
    if(!path||!*path||!enabled||std::string(enabled)!="1")GTEST_SKIP();
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;
    auto font=gfx::font::load_shaped(path,24);
    auto t=ui::create({D::Column,0,0,0,0,0});ui::widget(t,0,{K::Panel,"intersecting label",true,false});
    auto a=ui::add(t,0,{D::Leaf,0,40,0,0,0}),b=ui::add(t,0,{D::Leaf,0,40,0,0,0}),c=ui::add(t,0,{D::Leaf,0,40,0,0,0});
    ui::widget(t,a,{K::TextField,"A \xd7\xa9\xd6\xb8\xd7\x9c\xd7\x95\xd7\x9d 123 long text",true,false});
    ui::widget(t,b,{K::Label,"\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d",true,false});ui::widget(t,c,{K::Button,"Game",true,false});
    ui::layout(t,100,120);ui::set_font(t,font);ui::damage_repaint(t,true);ui::dispatch(t,{},1,false);
    auto partial=gfx::canvas(100,120),full=gfx::canvas(100,120);ui::render(t,partial);
    using E=gfx::EditAction;
    for(int i=0;i<8;++i){
        ui::edit(t,std::array{gfx::TextEdit{i%2?E::SelectHome:E::SelectEnd,""}});
        // When already at an endpoint, a no-op may legitimately cache-hit.
        if(ui::render(t,partial)){
            EXPECT_EQ(ui::stats(t).last_paint_pixels,4000u);
            ui::render(t,full,true);
            for(int y=0;y<120;++y)for(int x=0;x<100;++x)
                ASSERT_EQ(gfx::get_pixel(partial,x,y),gfx::get_pixel(full,x,y));
            ui::render(t,partial,true);
        }
    }
    ui::close(t);gfx::close(partial);gfx::close(full);gfx::font::close(font);
}

TEST(GraphicsTest, DamageBuiltinsMatchInterpreterAndVM) {
    const std::string source=R"(
        let t=gfx_ui_create(["column",0,0,0,0,0]);
        let a=gfx_ui_add(t,0,["leaf",0,20,0,0,0]);
        let b=gfx_ui_add(t,0,["leaf",0,80,0,0,0]);
        gfx_ui_widget(t,a,["label","old",true,false]);
        gfx_ui_widget(t,b,["label","stay",true,false]);
        gfx_ui_layout(t,100,100);
        gfx_ui_damage(t,true);
        let c=gfx_canvas(100,100);
        gfx_ui_render(t,c,false);
        gfx_ui_widget(t,a,["label","new",true,false]);
        gfx_ui_render(t,c,false);
        let stats=gfx_ui_stats(t);
        println(stats.partial_paints,stats.last_paint_pixels,stats.paint_pixels);
        gfx_close(c);gfx_ui_close(t);
    )";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream vm_out;VM vm(vm_out);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"1 2000 12000\n");EXPECT_EQ(vm_out.str(),ast.str());
}

TEST(GraphicsTest, DamageCanvasRevisionRestoresExternalDrawingAndRejectsStalePartial) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;
    auto t=ui::create({D::Column,0,0,0,0,0});auto a=ui::add(t,0,{D::Leaf,0,20,0,0,0});
    auto b=ui::add(t,0,{D::Leaf,0,60,0,0,0});
    ui::widget(t,a,{K::Label,"one",true,false});ui::widget(t,b,{K::Label,"two",true,false});
    auto c=gfx::canvas(80,80),tex=gfx::canvas(8,8);ui::layout(t,80,80);ui::damage_repaint(t,true);
    ui::render(t,c);const auto revision=gfx::validate_ui_canvas(c,80,80);
    EXPECT_FALSE(ui::render(t,c));EXPECT_EQ(gfx::validate_ui_canvas(c,80,80),revision);
    const auto bg=gfx::get_pixel(c,79,79);
    gfx::pixel(c,79,79,{1,2,3});EXPECT_TRUE(ui::render(t,c));
    EXPECT_EQ(gfx::get_pixel(c,79,79),bg);EXPECT_EQ(ui::stats(t).last_paint_pixels,6400u);
    auto check=[&](auto draw){
        const auto previous=gfx::validate_ui_canvas(c,80,80);
        draw();EXPECT_NE(gfx::validate_ui_canvas(c,80,80),previous);
        EXPECT_TRUE(ui::render(t,c));EXPECT_EQ(ui::stats(t).last_paint_pixels,6400u);
    };
    check([&]{gfx::clear(c,{1,2,3});});check([&]{gfx::rectangle(c,0,0,4,4,{1,2,3});});
    check([&]{gfx::line(c,0,0,10,10,{1,2,3});});check([&]{gfx::text(c,0,0,"x",1,{1,2,3});});
    check([&]{gfx::blit(c,tex,0,0,255);});check([&]{gfx::set_camera(c,{});});
    check([&]{gfx::line3(c,{0,0,0},{1,1,0},{1,2,3});});
    check([&]{gfx::triangle3(c,{0,0,0},{1,0,0},{0,1,0},{1,2,3});});
    const std::array vertices{gfx::Vec3{0,0,0},gfx::Vec3{1,0,0},gfx::Vec3{0,1,0}};
    const std::array faces{gfx::MeshFace{{0,1,2},{1,2,3}}};
    check([&]{gfx::mesh3(c,vertices,faces);});
    const std::array uvs{gfx::Vec2{0,0},gfx::Vec2{1,0},gfx::Vec2{0,1}};
    check([&]{gfx::textured_triangle3(c,tex,vertices[0],vertices[1],vertices[2],uvs[0],uvs[1],uvs[2],{255,255,255});});
    const std::array textured_faces{gfx::TexturedMeshFace{{0,1,2},{0,1,2},{255,255,255}}};
    check([&]{gfx::textured_mesh3(c,tex,vertices,uvs,textured_faces);});
    const std::array v4{gfx::Vec4{0,0,0,0},gfx::Vec4{1,0,0,0},gfx::Vec4{0,1,0,0}};
    check([&]{gfx::line4(c,v4[0],v4[1],3,{1,2,3});});check([&]{gfx::triangle4(c,v4[0],v4[1],v4[2],3,{1,2,3});});
    check([&]{gfx::mesh4(c,v4,faces,3);});
    const auto before=gfx::validate_ui_canvas(c,80,80);
    gfx::pixel(c,0,0,{8,9,10});
    const auto rejected=gfx::paint_ui(c,80,80,{0,0,0},2,{},gfx::UiDamage{0,0,5,5},before);
    EXPECT_FALSE(rejected.has_value());EXPECT_EQ(gfx::get_pixel(c,0,0),(gfx::Color{8,9,10}));
    ui::render(t,c);ui::widget(t,a,{K::Label,"new",true,false});EXPECT_TRUE(ui::render(t,c));
    EXPECT_EQ(ui::stats(t).last_paint_pixels,1600u);
    gfx::close(tex);gfx::close(c);ui::close(t);
}

TEST(GraphicsTest, RangeControlsPointerKeyboardChangesAndDamage) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;using A=gfx::UiAction;using E=gfx::EditAction;
    auto t=ui::create({D::Column,0,0,0,0,0});
    auto slider=ui::add(t,0,{D::Leaf,0,40,0,0,0}),progress=ui::add(t,0,{D::Leaf,0,40,0,0,0}),button=ui::add(t,0,{D::Leaf,0,40,0,0,0});
    ui::widget(t,slider,{K::Slider,"Volume",true,false});ui::widget(t,progress,{K::Progress,"Loading",true,false});
    ui::widget(t,button,{K::Button,"Run",true,false});ui::layout(t,101,120);
    EXPECT_EQ(ui::number(t,slider),0);EXPECT_TRUE(ui::set_number(t,progress,350));
    EXPECT_FALSE(ui::set_number(t,progress,350));EXPECT_THROW(ui::set_number(t,progress,1001),std::runtime_error);
    EXPECT_THROW(ui::set_number(t,slider,-1),std::runtime_error);
    EXPECT_THROW(ui::number(t,button),std::runtime_error);
    auto frame=gfx::canvas(101,120);ui::damage_repaint(t,true);ui::render(t,frame);
    auto result=ui::dispatch_events(t,50,10,std::array{
        gfx::UiInputEvent{A::Press,50,10},gfx::UiInputEvent{A::PointerMove,92,90},
        gfx::UiInputEvent{A::PointerRelease,8,100},gfx::UiInputEvent{A::VisualRight},gfx::UiInputEvent{A::SelectVisualRight}});
    EXPECT_EQ(result.focus,slider);EXPECT_TRUE(result.activations.empty());ASSERT_EQ(result.changes.size(),5u);
    const std::array<int,5> expected{500,1000,0,10,110};
    for(std::size_t i=0;i<expected.size();++i){
        EXPECT_EQ(result.changes[i].id,slider);EXPECT_EQ(result.changes[i].value,expected[i]);
    }
    EXPECT_EQ(ui::number(t,slider),110);EXPECT_EQ(ui::number(t,progress),350);
    EXPECT_TRUE(ui::render(t,frame));EXPECT_EQ(ui::stats(t).last_paint_pixels,4040u);
    auto full=gfx::canvas(101,120);ui::render(t,full,true);
    for(int y=0;y<120;++y)for(int x=0;x<101;++x)ASSERT_EQ(gfx::get_pixel(frame,x,y),gfx::get_pixel(full,x,y));
    ui::widget(t,slider,{K::Slider,"renamed",true,false});EXPECT_EQ(ui::number(t,slider),110);
    result=ui::dispatch_events(t,10,10,std::array{gfx::UiInputEvent{A::TabForward}});
    EXPECT_EQ(result.focus,button); // noninteractive progress is skipped
    result=ui::dispatch_events(t,50,50,std::array{gfx::UiInputEvent{A::Press,50,50}});
    EXPECT_EQ(result.focus,ui::no_node);EXPECT_TRUE(result.changes.empty());
    ui::widget(t,slider,{K::Slider,"renamed",false,false});
    result=ui::dispatch_events(t,50,10,std::array{gfx::UiInputEvent{A::Press,50,10},gfx::UiInputEvent{A::VisualRight}});
    EXPECT_EQ(ui::number(t,slider),110);EXPECT_TRUE(result.changes.empty());
    ui::widget(t,slider,{K::Slider,"renamed",true,false});ui::dispatch(t,{8,10,8,10,true},0,false);
    EXPECT_EQ(ui::number(t,slider),0);EXPECT_TRUE(ui::edit(t,std::array{gfx::TextEdit{E::End,""}}));EXPECT_EQ(ui::number(t,slider),1000);
    ui::widget(t,slider,{K::TextField,"abc",true,false});EXPECT_EQ(ui::caret(t,slider).byte,3u);
    ui::widget(t,slider,{K::Slider,"",true,false});EXPECT_EQ(ui::number(t,slider),0);
    // Tiny widgets and extreme synthetic coordinates remain bounded.
    ui::layout(t,1,3);ui::dispatch(t,{0,0,0,0,true},0,false);
    ui::dispatch_events(t,0,0,std::array{gfx::UiInputEvent{A::Press,0,0},gfx::UiInputEvent{A::PointerMove,std::numeric_limits<int>::max(),0}});
    EXPECT_EQ(ui::number(t,slider),0);
    auto tiny=gfx::canvas(1,3);EXPECT_TRUE(ui::render(t,tiny));
    ui::close(t);gfx::close(frame);gfx::close(full);gfx::close(tiny);
}

TEST(GraphicsTest, RangeControlBuiltinsMatchInterpreterAndVM) {
    const std::string source=R"(
        let t=gfx_ui_create(["column",0,0,0,0,0]);
        let a=gfx_ui_add(t,0,["leaf",0,40,0,0,0]);
        let b=gfx_ui_add(t,0,["leaf",0,40,0,0,0]);
        gfx_ui_widget(t,a,["slider","Volume",true,false]);
        gfx_ui_widget(t,b,["progress","Progress",true,false]);
        gfx_ui_layout(t,101,80);
        let e=gfx_ui_dispatch_events(t,{"mouse_x":50,"mouse_y":10,"ui_events":[[7,50,10,""],[11,0,0,""]]});
        println(gfx_ui_number(t,a),e.changes);
        println(gfx_ui_set_number(t,b,750),gfx_ui_number(t,b));
        gfx_ui_close(t);
    )";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream vm_out;VM vm(vm_out);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"490 [[1, 500], [1, 490]]\ntrue 750\n");EXPECT_EQ(vm_out.str(),ast.str());
}

TEST(GraphicsTest, RetainedUIIndexedHitMatchesReverseScanAcrossLayouts) {
    namespace ui=gfx::ui;
    using D=ui::Direction;
    std::mt19937 rng(9397);
    for(int trial=0;trial<12;++trial){
        auto tree=ui::create({D::Column,0,0,1,2,3});
        std::vector<ui::NodeId> parents{0};
        for(int i=1;i<=512;++i){
            const auto parent=i%3==0?0:parents[rng()%parents.size()];
            auto direction=i%5==0?D::Row:i%7==0?D::Column:D::Leaf;
            auto id=ui::add(tree,parent,{direction,int(rng()%7),int(rng()%7),int(rng()%3),int(rng()%3),int(rng()%4)});
            if(direction!=D::Leaf)parents.push_back(id);
        }
        for(int frame=0;frame<4;++frame){
            int w=frame==0?0:512+int(rng()%3585),h=frame==1?0:512+int(rng()%3585);
            ASSERT_TRUE(ui::layout(tree,w,h));
            std::vector<ui::Rect> bounds;
            for(ui::NodeId i=0;i<=512;++i)bounds.push_back(ui::rect(tree,i));
            ASSERT_GT(ui::stats(tree).hit_index_capacity_bytes,0u);
            for(int i=0;i<512;++i){
                int x=int(rng()%(w+10))-5,y=int(rng()%(h+10))-5;
                auto b=bounds[rng()%bounds.size()];
                if(i%3==0){x=b.x+(i%2?b.width:0);y=b.y+(i%4?b.height:0);}
                if(i==0)x=std::numeric_limits<int>::min();
                if(i==1)y=std::numeric_limits<int>::max();
                auto expected=ui::no_node;
                for(std::size_t j=bounds.size();j-->0;){
                    auto r=bounds[j];
                    if(x>=r.x&&y>=r.y&&x<r.x+r.width&&y<r.y+r.height){expected=static_cast<ui::NodeId>(j);break;}
                }
                EXPECT_EQ(ui::hit(tree,x,y),expected);
                EXPECT_EQ(ui::hit(tree,x,y),expected);
            }
            EXPECT_FALSE(ui::layout(tree,w,h));
        }
        ui::close(tree);
    }
}

TEST(GraphicsTest, RetainedUIHitCacheInvalidatesOnGeometryChanges) {
    namespace ui=gfx::ui;
    using D=ui::Direction;
    auto tree=ui::create({D::Row,0,0,0,0,0});
    auto first=ui::add(tree,0,{D::Leaf,10,0,0,0,0});
    auto second=ui::add(tree,0,{D::Leaf,10,0,0,0,0});
    ASSERT_TRUE(ui::layout(tree,200,20));
    EXPECT_EQ(ui::stats(tree).hit_index_capacity_bytes,0u);
    EXPECT_EQ(ui::hit(tree,5,5),first);
    EXPECT_EQ(ui::hit(tree,5,5),first);
    ui::set(tree,first,{D::Leaf,0,0,0,0,0});
    EXPECT_THROW(ui::hit(tree,5,5),std::runtime_error);
    ASSERT_TRUE(ui::layout(tree,200,20));
    EXPECT_EQ(ui::hit(tree,5,5),second);
    for(int i=0;i<32;++i)ui::add(tree,0,{D::Leaf,1,0,0,0,0});
    ASSERT_TRUE(ui::layout(tree,200,20));
    EXPECT_GT(ui::stats(tree).hit_index_capacity_bytes,0u);
    EXPECT_EQ(ui::hit(tree,5,5),second);
    ASSERT_TRUE(ui::layout(tree,2,20));
    EXPECT_EQ(ui::hit(tree,5,5),ui::no_node);
    ui::close(tree);
}

TEST(GraphicsTest, RetainedUIScrollPreservesGeometryAndClipsPaint) {
    namespace ui=gfx::ui;
    using D=ui::Direction;
    using K=ui::WidgetKind;
    const auto make_tree=[](bool scrolling){
        auto tree=ui::create({D::Column,0,0,0,0,0});
        if(scrolling)ui::scrollable(tree,0,true);
        ui::widget(tree,0,{K::Panel,"",true,false});
        auto button=ui::add(tree,0,{D::Leaf,0,40,0,0,0});
        auto slider=ui::add(tree,0,{D::Leaf,0,40,0,0,0});
        auto field=ui::add(tree,0,{D::Leaf,0,40,0,0,0});
        ui::widget(tree,button,{K::Button,"Button",true,false});
        ui::widget(tree,slider,{K::Slider,"Volume",true,false});
        ui::widget(tree,field,{K::TextField,"Text field",true,false});
        ui::set_number(tree,slider,710);
        return tree;
    };
    auto full=make_tree(false),scroll=make_tree(true);
    auto large=gfx::canvas(80,120),small=gfx::canvas(80,60);
    ui::layout(full,80,120);
    ui::layout(scroll,80,60);
    EXPECT_EQ(ui::scroll_info(scroll,0).maximum,60);
    EXPECT_EQ(ui::stats(full).scroll_capacity_bytes,0u);
    EXPECT_GT(ui::stats(scroll).scroll_capacity_bytes,0u);
    ASSERT_TRUE(ui::set_scroll(scroll,0,33));
    EXPECT_EQ(ui::rect(scroll,1),(ui::Rect{0,-33,80,40}));
    EXPECT_EQ(ui::visible_rect(scroll,1),(ui::Rect{0,0,80,7}));
    EXPECT_EQ(ui::hit(scroll,10,6),1u);
    EXPECT_EQ(ui::hit(scroll,10,7),2u);
    EXPECT_EQ(ui::hit(scroll,10,47),3u);
    ui::damage_repaint(full,true);
    ui::damage_repaint(scroll,true);
    ASSERT_TRUE(ui::render(full,large));
    ASSERT_TRUE(ui::render(scroll,small));
    EXPECT_EQ(ui::stats(full).scroll_capacity_bytes,0u);
    for(int round=0;round<2;++round){
        for(int y=0;y<60;++y)for(int x=0;x<80;++x)
            ASSERT_EQ(gfx::get_pixel(small,x,y),gfx::get_pixel(large,x,y+33))<<x<<","<<y;
        if(!round){
            ui::set_number(full,2,320);
            ui::set_number(scroll,2,320);
            ASSERT_TRUE(ui::render(full,large));
            ASSERT_TRUE(ui::render(scroll,small));
        }
    }
    EXPECT_FALSE(ui::set_scroll(scroll,0,33));
    EXPECT_TRUE(ui::set_scroll(scroll,0,std::numeric_limits<int>::max()));
    EXPECT_EQ(ui::scroll_info(scroll,0).offset,60);
    EXPECT_FALSE(ui::set_scroll(scroll,0,std::numeric_limits<int>::max()));
    EXPECT_EQ(ui::visible_rect(scroll,1),ui::Rect{});
    EXPECT_EQ(ui::hit(scroll,10,0),2u);
    ASSERT_TRUE(ui::render(scroll,small));
    ui::widget(scroll,1,{K::Button,"Offscreen edit",true,false});
    EXPECT_FALSE(ui::render(scroll,small));
    EXPECT_EQ(ui::dispatch(scroll,{10,0,10,0,true},0,false).focus,2u);
    EXPECT_TRUE(ui::layout(scroll,80,120));
    EXPECT_EQ(ui::scroll_info(scroll,0).offset,0);
    EXPECT_EQ(ui::scroll_info(scroll,0).maximum,0);
    ui::scrollable(scroll,0,false);
    EXPECT_THROW(ui::scroll_info(scroll,0),std::runtime_error);
    EXPECT_TRUE(ui::layout(scroll,80,60));
    EXPECT_EQ(ui::stats(scroll).scroll_capacity_bytes,0u);
    EXPECT_THROW(ui::scroll_info(scroll,0),std::runtime_error);
    ui::close(full);ui::close(scroll);gfx::close(large);gfx::close(small);
}

TEST(GraphicsTest, RetainedUINestedScrollAndIndexedHitRespectPadding) {
    namespace ui=gfx::ui;
    using D=ui::Direction;
    auto tree=ui::create({D::Row,0,0,0,0,0});
    auto outer=ui::add(tree,0,{D::Column,40,0,0,2,3});
    ui::scrollable(tree,outer,true);
    auto inner=ui::add(tree,outer,{D::Column,0,25,0,1,1});
    ui::scrollable(tree,inner,true);
    for(int i=0;i<48;++i)ui::add(tree,inner,{D::Leaf,0,7,0,0,0});
    for(int i=0;i<8;++i)ui::add(tree,outer,{D::Leaf,0,13,0,0,0});
    auto side=ui::add(tree,0,{D::Leaf,0,0,1,0,0});
    ui::layout(tree,100,50);
    EXPECT_GT(ui::scroll_info(tree,inner).maximum,0);
    EXPECT_GT(ui::scroll_info(tree,outer).maximum,0);
    EXPECT_THROW(ui::scrollable(tree,side,true),std::runtime_error);
    EXPECT_THROW(ui::set(tree,outer,{D::Row,40,0,0,2,3}),std::runtime_error);
    for(int round=0;round<7;++round){
        ui::set_scroll(tree,outer,round*7);
        ui::set_scroll(tree,inner,round*11);
        std::vector<ui::Rect> visible;
        for(ui::NodeId id=0;id<=side;++id)visible.push_back(ui::visible_rect(tree,id));
        for(int y=0;y<50;++y)for(int x=0;x<100;++x){
            auto expected=ui::no_node;
            for(std::size_t i=visible.size();i-->0;){
                const auto b=visible[i];
                if(x>=b.x&&y>=b.y&&x<b.x+b.width&&y<b.y+b.height){expected=static_cast<ui::NodeId>(i);break;}
            }
            EXPECT_EQ(ui::hit(tree,x,y),expected);
        }
        EXPECT_EQ(ui::hit(tree,80,25),side);
        // No content is hittable through the outer column's top padding.
        EXPECT_EQ(ui::hit(tree,5,1),outer);
    }
    ui::close(tree);
}

TEST(GraphicsTest, ExplicitUiPaintScissorsValidateBeforeMutation) {
    auto c=gfx::canvas(20,20);
    constexpr gfx::Color black{0,0,0},red{255,0,0},white{255,255,255};
    gfx::clear(c,black);
    const gfx::UiPaint p{0,-5,20,20,red,white,white,"",true,false,false,false};
    const gfx::UiDamage good{4,4,6,6},bad{10,10,11,11};
    auto rev=gfx::validate_ui_canvas(c,20,20);
    EXPECT_THROW(gfx::paint_ui(c,20,20,black,1,std::span(&p,1)),std::runtime_error);
    EXPECT_THROW(gfx::paint_ui(c,20,20,black,1,std::span(&p,1),std::nullopt,std::nullopt,std::span(&bad,1)),std::runtime_error);
    EXPECT_EQ(gfx::validate_ui_canvas(c,20,20),rev);
    ASSERT_TRUE(gfx::paint_ui(c,20,20,black,1,std::span(&p,1),std::nullopt,std::nullopt,std::span(&good,1)).has_value());
    for(int y=0;y<20;++y)for(int x=0;x<20;++x)
        EXPECT_EQ(gfx::get_pixel(c,x,y),(x>=4&&x<10&&y>=4&&y<10)?red:black);
    gfx::close(c);
}

TEST(GraphicsTest, RetainedUIScrollBuiltinsMatchInterpreterAndVM) {
    const std::string source=R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,0]);
        gfx_ui_scrollable(t,0,true);
        let a=gfx_ui_add(t,0,["leaf",0,30,0,0,0]);
        let b=gfx_ui_add(t,0,["leaf",0,30,0,0,0]);
        gfx_ui_layout(t,60,30);
        println(gfx_ui_scroll_info(t,0));
        println(gfx_ui_set_scroll(t,0,19));
        println(gfx_ui_rect(t,a));
        println(gfx_ui_visible_rect(t,a));
        println(gfx_ui_hit(t,10,11));
        gfx_ui_close(t);
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[0, 30]\ntrue\n[0, -19, 60, 30]\n[0, 0, 60, 11]\n2\n");
    EXPECT_EQ(bytecode.str(),ast.str());
}

TEST(GraphicsTest, RetainedUIScrollPaintCapacityTracksVisibleRows) {
    namespace ui=gfx::ui;
    using D=ui::Direction;
    auto t=ui::create({D::Column,0,0,0,0,0});
    ui::scrollable(t,0,true);
    for(int i=0;i<1000;++i){
        auto id=ui::add(t,0,{D::Leaf,0,20,0,0,0});
        ui::widget(t,id,{ui::WidgetKind::Button,"Row",true,false});
    }
    auto canvas=gfx::canvas(100,80);
    ui::layout(t,100,80);
    ui::damage_repaint(t,true);
    ASSERT_TRUE(ui::render(t,canvas));
    auto before=ui::stats(t);
    EXPECT_LT(before.paint_capacity_bytes,16*sizeof(gfx::UiPaint));
    ASSERT_TRUE(ui::set_scroll(t,0,10017));
    ASSERT_TRUE(ui::render(t,canvas));
    auto after=ui::stats(t);
    EXPECT_LT(after.paint_capacity_bytes,16*sizeof(gfx::UiPaint));
    EXPECT_EQ(ui::hit(t,50,0),501u);
    EXPECT_EQ(ui::hit(t,50,3),502u);
    ui::widget(t,1,{ui::WidgetKind::Button,"Hidden update",true,false});
    EXPECT_FALSE(ui::render(t,canvas));
    ui::close(t);gfx::close(canvas);
}

TEST(GraphicsTest, RetainedUIOrderedWheelRoutesClicksAgainstNewGeometry) {
    namespace ui=gfx::ui;
    using D=ui::Direction;using A=gfx::UiAction;
    auto t=ui::create({D::Column,0,0,0,0,0});
    ui::scrollable(t,0,true);
    for(int i=0;i<5;++i){
        auto id=ui::add(t,0,{D::Leaf,0,24,0,0,0});
        ui::widget(t,id,{ui::WidgetKind::Button,"Row",true,false});
    }
    ui::layout(t,100,48);
    auto result=ui::dispatch_events(t,5,5,std::array{gfx::UiInputEvent{A::Wheel,5,5,"",24},
                                                     gfx::UiInputEvent{A::Press,5,5}});
    EXPECT_EQ(ui::scroll_info(t,0).offset,24);
    EXPECT_EQ(ui::stats(t).layout_passes,2u);
    ASSERT_EQ(result.activations.size(),1u);
    EXPECT_EQ(result.activations[0].id,2u);
    EXPECT_EQ(result.hover,2u);
    EXPECT_EQ(result.focus,2u);
    EXPECT_EQ(ui::hit(t,5,5),2u);
    EXPECT_THROW(ui::dispatch_events(t,5,5,std::array{gfx::UiInputEvent{A::Wheel,5,5,"",24},
        gfx::UiInputEvent{A::Wheel,5,5,"",gfx::max_ui_scroll_delta+1}}),std::runtime_error);
    EXPECT_THROW(ui::dispatch_events(t,5,5,std::array{gfx::UiInputEvent{A::Wheel,5,5,"",24},
        gfx::UiInputEvent{A::Paste}}),std::runtime_error);
    EXPECT_THROW(ui::dispatch_events(t,5,5,std::array{gfx::UiInputEvent{A::Press,5,5,"",1}}),std::runtime_error);
    EXPECT_EQ(ui::scroll_info(t,0).offset,24);
    ui::dispatch_events(t,5,5,std::array{gfx::UiInputEvent{A::Wheel,-1,5,"",24},
                                         gfx::UiInputEvent{A::Wheel,5,5,"",0}});
    EXPECT_EQ(ui::stats(t).layout_passes,2u);
    ui::dispatch_events(t,5,5,std::array{gfx::UiInputEvent{A::Wheel,5,5,"",-gfx::max_ui_scroll_delta}});
    EXPECT_EQ(ui::scroll_info(t,0).offset,0);
    ui::close(t);
}

TEST(GraphicsTest, RetainedUIWheelBubblesOnlyUnusedPixelsToOuterColumn) {
    namespace ui=gfx::ui;
    using D=ui::Direction;using A=gfx::UiAction;
    auto t=ui::create({D::Column,0,0,0,0,0});
    ui::scrollable(t,0,true);
    auto inner=ui::add(t,0,{D::Column,0,40,0,0,0});
    ui::scrollable(t,inner,true);
    for(int i=0;i<3;++i)ui::add(t,inner,{D::Leaf,0,20,0,0,0});
    for(int i=0;i<4;++i)ui::add(t,0,{D::Leaf,0,30,0,0,0});
    ui::layout(t,100,60);
    EXPECT_EQ(ui::scroll_info(t,inner).maximum,20);
    EXPECT_EQ(ui::scroll_info(t,0).maximum,100);
    ui::dispatch_events(t,5,5,std::array{gfx::UiInputEvent{A::Wheel,5,5,"",35}});
    EXPECT_EQ(ui::scroll_info(t,inner).offset,20);
    EXPECT_EQ(ui::scroll_info(t,0).offset,15);
    EXPECT_EQ(ui::stats(t).layout_passes,2u); // one reflow despite two consumers
    ui::dispatch_events(t,5,5,std::array{gfx::UiInputEvent{A::Wheel,5,5,"",-35}});
    EXPECT_EQ(ui::scroll_info(t,inner).offset,0);
    EXPECT_EQ(ui::scroll_info(t,0).offset,0);
    EXPECT_EQ(ui::stats(t).layout_passes,3u);
    // Wheel outside the inner viewport affects the outer viewport alone.
    ui::dispatch_events(t,5,50,std::array{gfx::UiInputEvent{A::Wheel,5,50,"",10}});
    EXPECT_EQ(ui::scroll_info(t,inner).offset,0);
    EXPECT_EQ(ui::scroll_info(t,0).offset,10);
    ui::close(t);
}

TEST(GraphicsTest, RetainedUIWheelBuiltinPreservesLegacyEventShape) {
    const std::string source=R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,0]);
        gfx_ui_scrollable(t,0,true);
        let a=gfx_ui_add(t,0,["leaf",0,20,0,0,0]);
        let b=gfx_ui_add(t,0,["leaf",0,20,0,0,0]);
        gfx_ui_widget(t,a,["button","A",true,false]);
        gfx_ui_widget(t,b,["button","B",true,false]);
        gfx_ui_layout(t,40,20);
        let e=gfx_ui_dispatch_events(t,{"mouse_x":5,"mouse_y":5,"ui_events":[[26,5,5,"",20],[7,5,5,""]]});
        println(gfx_ui_scroll_info(t,0));
        println(e.focus);
        println(gfx_ui_hit(t,5,5));
        gfx_ui_close(t);
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[20, 20]\n2\n2\n");
    EXPECT_EQ(bytecode.str(),ast.str());
}

TEST(GraphicsTest, OrthographicCameraProjectionAndClipping) {
    const auto c=gfx::canvas(100,80);
    const gfx::Camera camera{{0,0,0},{0,0,1},{0,1,0},60,1,10,4};
    gfx::set_camera(c,camera);
    auto a=gfx::project3(c,{1,1,2}),b=gfx::project3(c,{1,1,8});
    ASSERT_TRUE(a);ASSERT_TRUE(b);
    EXPECT_NEAR(a->x,70,1e-9);EXPECT_NEAR(a->y,20,1e-9);
    EXPECT_NEAR(b->x,a->x,1e-9);EXPECT_NEAR(b->y,a->y,1e-9);
    EXPECT_EQ(a->z,2);EXPECT_EQ(b->z,8);
    EXPECT_FALSE(gfx::project3(c,{0,0,.9}));
    EXPECT_FALSE(gfx::project3(c,{0,0,11}));
    constexpr gfx::Color black{0,0,0},green{0,255,0},red{255,0,0};
    gfx::clear(c,black);
    gfx::line3(c,{-1e9,0,5},{1e9,0,5},green);
    EXPECT_EQ(gfx::get_pixel(c,0,40),green);
    EXPECT_EQ(gfx::get_pixel(c,99,40),green);
    gfx::clear(c,black);
    gfx::triangle3(c,{-1,-1,.5},{1,-1,.5},{0,1,.5},red);
    gfx::triangle3(c,{-1,-1,11},{1,-1,11},{0,1,11},red);
    EXPECT_EQ(gfx::get_pixel(c,50,40),black);
    gfx::triangle3(c,{-1,-1,2},{1,-1,2},{0,1,.5},green);
    EXPECT_EQ(gfx::get_pixel(c,50,40),green);
    auto invalid=camera;
    for(double span:{-1.0,1e-7,1e13,std::numeric_limits<double>::infinity(),
                     std::numeric_limits<double>::quiet_NaN()}){
        invalid.orthographic_height=span;
        EXPECT_THROW(gfx::set_camera(c,invalid),std::runtime_error);
        EXPECT_NEAR(gfx::project3(c,{1,1,2})->x,70,1e-9);
    }
    invalid=camera;invalid.orthographic_height=1e-6;
    gfx::set_camera(c,invalid);
    gfx::clear(c,black);
    gfx::line3(c,{-1e9,0,2},{1e9,0,2},green);
    EXPECT_EQ(gfx::get_pixel(c,50,40),green);
    gfx::set_camera(c,{{0,0,0},{0,0,1},{0,1,0},60,1,10});
    EXPECT_GT(gfx::project3(c,{1,0,2})->x,gfx::project3(c,{1,0,8})->x);
    gfx::close(c);
}

TEST(GraphicsTest, OrthographicDepthIsLinearInViewSpace) {
    const auto c=gfx::canvas(100,80);
    gfx::set_camera(c,{{0,0,0},{0,0,1},{0,1,0},60,1,10,4});
    constexpr gfx::Color black{0,0,0},red{255,0,0},blue{0,0,255};
    // At the center of the sloped triangle, linear view depth is >6;
    // perspective-style reciprocal interpolation would put it in front of 5.
    const auto sloped=[&]{gfx::triangle3(c,{-2,-1.5,2},{2,-1.5,8},{0,1.5,8},red);};
    const auto flat=[&]{gfx::triangle3(c,{-2,-1.5,5},{2,-1.5,5},{0,1.5,5},blue);};
    gfx::clear(c,black);sloped();flat();EXPECT_EQ(gfx::get_pixel(c,50,40),blue);
    gfx::clear(c,black);flat();sloped();EXPECT_EQ(gfx::get_pixel(c,50,40),blue);
    const auto slope_line=[&]{gfx::line3(c,{-2,0,2},{2,0,8},red);};
    const auto flat_line=[&]{gfx::line3(c,{-2,0,4.5},{2,0,4.5},blue);};
    gfx::clear(c,black);slope_line();flat_line();EXPECT_EQ(gfx::get_pixel(c,50,40),blue);
    gfx::clear(c,black);flat_line();slope_line();EXPECT_EQ(gfx::get_pixel(c,50,40),blue);
    // 4D w=0 projects directly into the 3D world and shares its depth buffer.
    gfx::clear(c,black);
    gfx::triangle4(c,{-1,-1,3,0},{1,-1,3,0},{0,1,3,0},4,blue);
    gfx::triangle3(c,{-1,-1,6},{1,-1,6},{0,1,6},red);
    EXPECT_EQ(gfx::get_pixel(c,50,40),blue);
    gfx::close(c);
}

TEST(GraphicsTest, OrthographicTextureCoordinatesAreAffine) {
    auto c=gfx::canvas(100,80), tex=gfx::canvas(4,1);
    constexpr gfx::Color black{0,0,0},white{255,255,255};
    gfx::pixel(tex,0,0,{255,0,0});gfx::pixel(tex,1,0,{0,255,0});
    gfx::pixel(tex,2,0,{0,0,255});gfx::pixel(tex,3,0,white);
    gfx::set_camera(c,{{0,0,0},{0,0,1},{0,1,0},60,1,10,4});
    const auto draw=[&](double z1,double z2,double z3){
        gfx::clear(c,black);
        gfx::textured_triangle3(c,tex,{-2,-1.5,z1},{2,-1.5,z2},{0,1.5,z3},
                                {0,0},{1,0},{1,0},white);
    };
    draw(5,5,5);
    std::vector<gfx::Color> expected;
    for(int y=0;y<80;++y)for(int x=0;x<100;++x)expected.push_back(gfx::get_pixel(c,x,y));
    EXPECT_EQ(gfx::get_pixel(c,55,40),white);
    draw(2,8,8);
    for(int y=0;y<80;++y)for(int x=0;x<100;++x)
        ASSERT_EQ(gfx::get_pixel(c,x,y),expected[static_cast<std::size_t>(y)*100+x]);
    gfx::close(tex);gfx::close(c);
}

TEST(GraphicsTest, OrthographicCameraBuiltinMatchesInterpreterAndVM) {
    const std::string source=R"RVN(
        let c=gfx_canvas(100,80);
        gfx_camera_ortho(c,[0,0,0],[0,0,1],[0,1,0],4,1,10);
        println(gfx_project3(c,[1,1,2]));
        println(gfx_project3(c,[1,1,8]));
        gfx_triangle3(c,[-2,-1.5,2],[2,-1.5,8],[0,1.5,8],255,0,0);
        gfx_triangle3(c,[-2,-1.5,5],[2,-1.5,5],[0,1.5,5],0,0,255);
        println(gfx_get_pixel(c,50,40));
        gfx_close(c);
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[70, 20, 2]\n[70, 20, 8]\n[0, 0, 255]\n");
    EXPECT_EQ(bytecode.str(),ast.str());
}

TEST(GraphicsTest, RetainedMesh3MatchesImmediateTransformsAndOwnsData) {
    std::vector<gfx::Vec3> points{{-1,-1,0},{1,-1,0},{1,1,0},{-1,1,0},{0,0,2}};
    std::vector<gfx::MeshFace> faces{{{0,1,4},{255,50,80}},{{1,2,4},{60,180,200}},
        {{2,3,4},{230,180,60}},{{3,0,4},{50,180,100}}};
    const auto original_points=points;const auto original_faces=faces;
    const auto initial=gfx::mesh_resources();
    const auto mesh=gfx::create_mesh3(points,faces);
    points[0]={100,100,100};faces[0].indices[0]=4; // upload owns its snapshot
    const auto stats=gfx::mesh3_stats(mesh);
    EXPECT_EQ(stats.vertices,5u);EXPECT_EQ(stats.faces,4u);
    EXPECT_LT(stats.storage_bytes,5*sizeof(gfx::Vec3)+4*sizeof(gfx::MeshFace));
    EXPECT_EQ(gfx::mesh_resources().count,initial.count+1);
    auto retained=gfx::canvas(100,80),immediate=gfx::canvas(100,80);
    constexpr gfx::Color black{0,0,0};
    for(double span:{0.,5.}){
        const gfx::Camera camera{{3,2,-6},{0,0,0},{0,1,0},60,.1,100,span};
        gfx::set_camera(retained,camera);gfx::set_camera(immediate,camera);
        for(int frame=0;frame<7;++frame){
            gfx::Vec3 scale{1,.8,1.1},rotation{frame*.1,frame*.2,-.1},translation{.2,-.1,.3};
            gfx::clear(retained,black);gfx::clear(immediate,black);
            auto transformed=gfx::transform3(original_points,scale,rotation,translation);
            gfx::mesh3(immediate,transformed,original_faces);
            gfx::draw_mesh3(retained,mesh,scale,rotation,translation);
            for(int y=0;y<80;++y)for(int x=0;x<100;++x)
                ASSERT_EQ(gfx::get_pixel(retained,x,y),gfx::get_pixel(immediate,x,y));
        }
    }
    EXPECT_GE(gfx::mesh_resources().scratch_bytes,5*sizeof(gfx::Vec3));
    const auto before=gfx::validate_ui_canvas(retained,100,80);
    EXPECT_THROW(gfx::draw_mesh3(retained,mesh,{1e9,1,1},{0,0,0},{1e9,0,0}),std::runtime_error);
    EXPECT_EQ(gfx::validate_ui_canvas(retained,100,80),before);
    EXPECT_THROW(gfx::draw_mesh3(mesh,mesh,{1,1,1},{0,0,0},{0,0,0}),std::runtime_error);
    EXPECT_THROW(gfx::close(mesh),std::runtime_error); // cannot alias a canvas
    gfx::close_mesh3(mesh);
    EXPECT_THROW(gfx::mesh3_stats(mesh),std::runtime_error);
    EXPECT_THROW(gfx::draw_mesh3(retained,mesh,{1,1,1},{0,0,0},{0,0,0}),std::runtime_error);
    EXPECT_EQ(gfx::mesh_resources().count,initial.count);
    EXPECT_EQ(gfx::mesh_resources().storage_bytes,initial.storage_bytes);
    if(initial.count==0){EXPECT_EQ(gfx::mesh_resources().scratch_bytes,0u);}
    gfx::close(retained);gfx::close(immediate);
}

TEST(GraphicsTest, RetainedMesh3HandlesAndLimits) {
    using gfx::Vec3;using gfx::MeshFace;
    const auto before=gfx::mesh_resources();
    EXPECT_THROW(gfx::create_mesh3({{0,0,0}},{{{0,0,1},{1,2,3}}}),std::runtime_error);
    EXPECT_THROW(gfx::create_mesh3({{NAN,0,0}},{}),std::runtime_error);
    EXPECT_EQ(gfx::mesh_resources().count,before.count);
    // The maximum zero-based vertex index fits the compact native format.
    std::vector<Vec3> points(gfx::max_mesh_vertices,{0,0,0});
    points[65533]={-1,-1,0};points[65534]={1,-1,0};points[65535]={0,1,0};
    auto mesh=gfx::create_mesh3(std::move(points),{{{65533,65534,65535},{255,0,0}}});
    auto canvas=gfx::canvas(32,32);
    gfx::draw_mesh3(canvas,mesh,{1,1,1},{0,0,0},{0,0,0});
    EXPECT_EQ(gfx::get_pixel(canvas,16,16),(gfx::Color{255,0,0}));
    gfx::close_mesh3(mesh);gfx::close(canvas);
    // Small assets still count toward the global asset cap.
    std::vector<gfx::Handle> assets;
    for(std::size_t i=before.count;i<gfx::max_retained_meshes;++i)
        assets.push_back(gfx::create_mesh3({},{}));
    EXPECT_THROW(gfx::create_mesh3({},{}),std::runtime_error);
    for(auto id:assets)gfx::close_mesh3(id);
    EXPECT_EQ(gfx::mesh_resources().count,before.count);
    EXPECT_EQ(gfx::mesh_resources().storage_bytes,before.storage_bytes);
}

TEST(GraphicsTest, RetainedMesh3BuiltinMatchesInterpreterAndVM) {
    const std::string source=R"RVN(
        let c=gfx_canvas(40,40);
        let p=[[-1,-1,0],[1,-1,0],[0,1,0]];
        let f=[[0,1,2,255,0,0]];
        let m=gfx_mesh3_create(p,f);
        p[0]=[100,100,100];
        gfx_mesh3_draw(c,m,[1,1,1],[0,0,0],[0,0,0]);
        println(gfx_get_pixel(c,20,20));
        let s=gfx_mesh3_stats(m);
        println(s.vertices,s.faces);
        gfx_mesh3_close(m);
        println(gfx_mesh3_resources().count);
        gfx_close(c);
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[255, 0, 0]\n3 1\n0\n");
    EXPECT_EQ(bytecode.str(),ast.str());
}

TEST(GraphicsTest, RetainedTexturedMeshMatchesImmediateAndOwnsUVSeams) {
    std::vector<gfx::Vec3> points{{-1,-1,0},{1,-1,0},{1,1,1},{-1,1,1}};
    std::vector<gfx::Vec2> uvs{{0,0},{1,0},{1,1},{0,0},{0,1},{1,0}};
    std::vector<gfx::TexturedMeshFace> faces{
        {{0,1,2},{0,1,2},{255,255,255}},{{0,2,3},{3,4,5},{200,255,220}}};
    const auto original_points=points;const auto original_uvs=uvs;const auto original_faces=faces;
    auto mesh=gfx::create_textured_mesh3(points,uvs,faces);
    auto stats=gfx::mesh3_stats(mesh);
    EXPECT_TRUE(stats.textured);EXPECT_EQ(stats.vertices,4u);EXPECT_EQ(stats.uvs,6u);EXPECT_EQ(stats.faces,2u);
    EXPECT_LT(stats.storage_bytes,4*sizeof(gfx::Vec3)+6*sizeof(gfx::Vec2)+2*sizeof(gfx::TexturedMeshFace));
    points[0]={100,100,100};uvs[0]={.7,.9};faces[0].uv_indices[0]=5;
    auto tex=gfx::canvas(8,8),a=gfx::canvas(100,80),b=gfx::canvas(100,80);
    for(double span:{0.,5.}){
        for(int y=0;y<8;++y)for(int x=0;x<8;++x)
            gfx::pixel(tex,x,y,{static_cast<std::uint8_t>(x*32),static_cast<std::uint8_t>(y*32),90});
        gfx::Camera camera{{0,0,-5},{0,0,0},{0,1,0},60,.1,100,span};
        gfx::set_camera(a,camera);gfx::set_camera(b,camera);
        for(int frame=0;frame<5;++frame){
            if(frame==3)gfx::clear(tex,{200,90,150}); // texture is live, not frozen in asset
            gfx::Vec3 scales{1,.85,1},angles{.1*frame,.2*frame,0},translation{.2,-.1,.3};
            gfx::clear(a,{0,0,0});gfx::clear(b,{0,0,0});
            gfx::textured_mesh3(a,tex,gfx::transform3(original_points,scales,angles,translation),
                                original_uvs,original_faces);
            gfx::draw_textured_mesh3(b,tex,mesh,scales,angles,translation);
            for(int y=0;y<80;++y)for(int x=0;x<100;++x)
                ASSERT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y));
        }
    }
    auto solid=gfx::create_mesh3(original_points,{{{0,1,2},{255,0,0}}});
    const auto revision=gfx::validate_ui_canvas(b,100,80);
    EXPECT_THROW(gfx::draw_mesh3(b,mesh,{1,1,1},{0,0,0},{0,0,0}),std::runtime_error);
    EXPECT_THROW(gfx::draw_textured_mesh3(b,tex,solid,{1,1,1},{0,0,0},{0,0,0}),std::runtime_error);
    EXPECT_THROW(gfx::draw_textured_mesh3(b,b,mesh,{1,1,1},{0,0,0},{0,0,0}),std::runtime_error);
    EXPECT_THROW(gfx::textured_mesh3(b,b,original_points,original_uvs,original_faces),std::runtime_error);
    EXPECT_THROW(gfx::draw_textured_mesh3(b,tex,mesh,{1e9,1,1},{0,0,0},{1e9,0,0}),std::runtime_error);
    EXPECT_EQ(gfx::validate_ui_canvas(b,100,80),revision);
    gfx::close_mesh3(solid);gfx::close_mesh3(mesh);
    EXPECT_THROW(gfx::draw_textured_mesh3(b,tex,mesh,{1,1,1},{0,0,0},{0,0,0}),std::runtime_error);
    gfx::close(tex);gfx::close(a);gfx::close(b);
}

TEST(GraphicsTest, RetainedTexturedMeshValidationAndSharedLimits) {
    auto before=gfx::mesh_resources();
    std::vector<gfx::Vec3> points{{-1,-1,0},{1,-1,0},{0,1,0}};
    EXPECT_THROW(gfx::create_textured_mesh3(points,{{0,0}},{{{0,1,2},{0,0,1},{255,255,255}}}),std::runtime_error);
    EXPECT_THROW(gfx::create_textured_mesh3(points,{{NAN,0}},{}),std::runtime_error);
    EXPECT_EQ(gfx::mesh_resources().count,before.count);
    // Verify the largest legal UV index is retained losslessly.
    std::vector<gfx::Vec2> uvs(gfx::max_mesh_vertices,{0,0});
    uvs[65535]={1,0};
    auto mesh=gfx::create_textured_mesh3(points,std::move(uvs),{{{0,1,2},{65535,65535,65535},{255,255,255}}});
    auto c=gfx::canvas(32,32),texture=gfx::canvas(2,1);
    gfx::pixel(texture,0,0,{0,0,255});gfx::pixel(texture,1,0,{255,0,0});
    gfx::draw_textured_mesh3(c,texture,mesh,{1,1,1},{0,0,0},{0,0,0});
    EXPECT_EQ(gfx::get_pixel(c,16,16),(gfx::Color{255,0,0}));
    gfx::close_mesh3(mesh);gfx::close(c);gfx::close(texture);
    std::vector<gfx::Handle> assets;
    for(std::size_t i=before.count;i<gfx::max_retained_meshes;++i)
        assets.push_back(i%2?gfx::create_mesh3({},{}):gfx::create_textured_mesh3({},{},{}));
    EXPECT_THROW(gfx::create_textured_mesh3({},{},{}),std::runtime_error);
    EXPECT_THROW(gfx::create_mesh3({},{}),std::runtime_error);
    for(auto id:assets)gfx::close_mesh3(id);
    auto after=gfx::mesh_resources();
    EXPECT_EQ(after.count,before.count);EXPECT_EQ(after.storage_bytes,before.storage_bytes);
    if(before.count==0){EXPECT_EQ(after.scratch_bytes,0u);}
}

TEST(GraphicsTest, RetainedTexturedMeshBuiltinsMatchInterpreterAndVM) {
    const std::string source=R"RVN(
        let c=gfx_canvas(40,40);
        let tex=gfx_canvas(1,1);
        gfx_clear(tex,255,0,0);
        let p=[[-1,-1,0],[1,-1,0],[0,1,0]];
        let uv=[[0,0],[1,0],[0.5,1]];
        let f=[[0,1,2,0,1,2,255,255,255]];
        let m=gfx_mesh_tex3_create(p,uv,f);
        uv[0]=[100,100];
        gfx_mesh_tex3_draw(c,tex,m,[1,1,1],[0,0,0],[0,0,0]);
        println(gfx_get_pixel(c,20,20));
        gfx_clear(c,0,0,0);
        gfx_clear(tex,0,255,0);
        gfx_mesh_tex3_draw(c,tex,m,[1,1,1],[0,0,0],[0,0,0]);
        println(gfx_get_pixel(c,20,20));
        let s=gfx_mesh3_stats(m);
        println(s.vertices,s.faces,s.uvs,s.textured);
        gfx_mesh3_close(m);
        println(gfx_mesh3_resources().count);
        gfx_close(tex);gfx_close(c);
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[255, 0, 0]\n[0, 255, 0]\n3 1 3 true\n0\n");
    EXPECT_EQ(bytecode.str(),ast.str());
}

TEST(GraphicsTest, RetainedMesh4MatchesClippedImmediateAndOwnsData) {
    std::vector<gfx::Vec4> points{{-1,-1,0,-1},{1,-1,0,-1},{1,1,0,1},{-1,1,0,3},{0,0,1,0}};
    std::vector<gfx::MeshFace> faces{{{0,1,4},{230,80,90}},{{1,2,4},{60,180,200}},
        {{2,3,4},{230,180,60}},{{3,0,4},{50,180,100}}};
    const auto original=points;const auto original_faces=faces;
    const auto before=gfx::mesh_resources();
    auto mesh=gfx::create_mesh4(points,faces);
    points[0]={100,100,100,100};faces[0].indices[0]=4;
    auto stats=gfx::mesh4_stats(mesh);
    EXPECT_EQ(stats.vertices,5u);EXPECT_EQ(stats.faces,4u);
    EXPECT_LT(stats.storage_bytes,5*sizeof(gfx::Vec4)+4*sizeof(gfx::MeshFace));
    auto a=gfx::canvas(100,80),b=gfx::canvas(100,80);
    const gfx::Vec4 scale{1,.8,1.1,1},shift{.2,-.1,.3,0};
    for(double span:{0.,5.}){
        const gfx::Camera camera{{3,2,-6},{0,0,0},{0,1,0},60,.1,100,span};
        gfx::set_camera(a,camera);gfx::set_camera(b,camera);
        for(int frame=0;frame<7;++frame){
            std::array<double,6> rotation{frame*.1,frame*.2,-.1,.2,-.3,.1};
            for(double distance:{1.5,4.}){
                gfx::clear(a,{0,0,0});gfx::clear(b,{0,0,0});
                auto transformed=gfx::transform4(original,scale,rotation,shift);
                gfx::mesh4(a,transformed,original_faces,distance);
                gfx::draw_mesh4(b,mesh,scale,rotation,shift,distance);
                for(int y=0;y<80;++y)for(int x=0;x<100;++x)
                    ASSERT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y));
            }
        }
    }
    auto revision=gfx::validate_ui_canvas(b,100,80);
    EXPECT_THROW(gfx::draw_mesh4(b,mesh,{1e9,1,1,1},{},{1e9,0,0,0},4),std::runtime_error);
    EXPECT_THROW(gfx::draw_mesh4(b,mesh,scale,{},shift,0),std::runtime_error);
    EXPECT_EQ(gfx::validate_ui_canvas(b,100,80),revision);
    EXPECT_THROW(gfx::close_mesh3(mesh),std::runtime_error);
    EXPECT_THROW(gfx::close(mesh),std::runtime_error);
    gfx::close_mesh4(mesh);
    EXPECT_THROW(gfx::mesh4_stats(mesh),std::runtime_error);
    EXPECT_THROW(gfx::draw_mesh4(b,mesh,scale,{},shift,4),std::runtime_error);
    auto after=gfx::mesh_resources();
    EXPECT_EQ(after.count,before.count);EXPECT_EQ(after.storage_bytes,before.storage_bytes);
    if(before.count==0)EXPECT_EQ(after.scratch_bytes,0u);
    gfx::close(a);gfx::close(b);
}

TEST(GraphicsTest, RetainedMesh4SharedLimitsAndTypedHandles) {
    auto before=gfx::mesh_resources();
    EXPECT_THROW(gfx::create_mesh4({{0,0,0,0}},{{{0,0,1},{1,2,3}}}),std::runtime_error);
    EXPECT_THROW(gfx::create_mesh4({{0,0,0,NAN}},{}),std::runtime_error);
    std::vector<gfx::Vec4> points(gfx::max_mesh_vertices,{0,0,0,0});
    points[65533]={-1,-1,0,0};points[65534]={1,-1,0,0};points[65535]={0,1,0,0};
    auto mesh=gfx::create_mesh4(std::move(points),{{{65533,65534,65535},{255,0,0}}});
    auto c=gfx::canvas(32,32),m3=gfx::create_mesh3({},{});
    gfx::draw_mesh4(c,mesh,{1,1,1,1},{},{0,0,0,0},4);
    EXPECT_EQ(gfx::get_pixel(c,16,16),(gfx::Color{255,0,0}));
    EXPECT_THROW(gfx::draw_mesh4(c,m3,{1,1,1,1},{},{0,0,0,0},4),std::runtime_error);
    EXPECT_THROW(gfx::close_mesh4(m3),std::runtime_error);
    gfx::close_mesh4(mesh);gfx::close(c);gfx::close_mesh3(m3);
    std::vector<std::pair<gfx::Handle,bool>> assets;
    for(std::size_t i=before.count;i<gfx::max_retained_meshes;++i){
        bool is4=i%2==0;
        assets.emplace_back(is4?gfx::create_mesh4({},{}):gfx::create_mesh3({},{}),is4);
    }
    EXPECT_THROW(gfx::create_mesh4({},{}),std::runtime_error);
    EXPECT_THROW(gfx::create_mesh3({},{}),std::runtime_error);
    EXPECT_THROW(gfx::create_textured_mesh3({},{},{}),std::runtime_error);
    for(auto [id,is4]:assets){if(is4)gfx::close_mesh4(id);else gfx::close_mesh3(id);}
    auto after=gfx::mesh_resources();
    EXPECT_EQ(after.count,before.count);EXPECT_EQ(after.storage_bytes,before.storage_bytes);
    if(before.count==0)EXPECT_EQ(after.scratch_bytes,0u);
}

TEST(GraphicsTest, RetainedMesh4BuiltinsMatchInterpreterAndVM) {
    const std::string source=R"RVN(
        let c=gfx_canvas(40,40);
        let p=[[-1,-1,0,0],[1,-1,0,0],[0,1,0,0]];
        let m=gfx_mesh4_create(p,[[0,1,2,255,0,0]]);
        p[0]=[100,100,100,100];
        gfx_mesh4_draw(c,m,[1,1,1,1],[0,0,0,0,0,0],[0,0,0,0],4);
        println(gfx_get_pixel(c,20,20));
        let s=gfx_mesh4_stats(m);
        println(s.vertices,s.faces,gfx_mesh_resources().count,gfx_mesh3_resources().count);
        gfx_mesh4_close(m);
        println(gfx_mesh_resources().count);
        gfx_close(c);
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[255, 0, 0]\n3 1 1 1\n0\n");
    EXPECT_EQ(bytecode.str(),ast.str());
}

TEST(GraphicsTest, RetainedMesh4DenseViewCacheMatchesClippingAndReusesScratch) {
    std::vector<gfx::Vec4> points;
    std::vector<gfx::MeshFace> faces;
    constexpr std::size_t side=8;
    for(std::size_t y=0;y<side;++y)for(std::size_t x=0;x<side;++x)
        points.push_back({double(x)*.3-1,double(y)*.3-1,0.1*double((x+y)%3),.2*double((x+2*y)%5)});
    for(std::size_t y=0;y+1<side;++y)for(std::size_t x=0;x+1<side;++x){
        const auto i=y*side+x;
        const gfx::Color col{static_cast<unsigned char>(x*30),static_cast<unsigned char>(y*30),150};
        faces.push_back({{i,i+1,i+side+1},col});
        faces.push_back({{i,i+side+1,i+side},col});
    }
    ASSERT_GE(faces.size(),points.size());
    auto mesh=gfx::create_mesh4(points,faces);
    auto a=gfx::canvas(96,80),b=gfx::canvas(96,80);
    const gfx::Vec4 scale{1,.8,1,1};
    const std::array<double,6> angles{.2,.1,.25,.3,-.2,.15};
    std::size_t scratch=0;
    for(double span:{0.,5.}){
        const gfx::Camera camera{{3,2,-6},{0,0,0},{0,1,0},60,.1,100,span};
        gfx::set_camera(a,camera);gfx::set_camera(b,camera);
        // Alternate the all-inside view cache and 4D clipping fallback.
        for(double w:{0.,3.5,0.,4.5,0.}){
            const gfx::Vec4 shift{.1,-.2,.3,w};
            gfx::clear(a,{0,0,0});gfx::clear(b,{0,0,0});
            auto transformed=gfx::transform4(points,scale,angles,shift);
            gfx::mesh4(a,transformed,faces,4.);
            gfx::draw_mesh4(b,mesh,scale,angles,shift,4.);
            if(scratch==0)scratch=gfx::mesh_resources().scratch_bytes;
            EXPECT_EQ(gfx::mesh_resources().scratch_bytes,scratch);
            for(int y=0;y<80;++y)for(int x=0;x<96;++x)
                ASSERT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y));
        }
    }
    gfx::close_mesh4(mesh);gfx::close(a);gfx::close(b);
    EXPECT_EQ(gfx::mesh_resources().scratch_bytes,0u);
}

TEST(GraphicsTest, RetainedUIScrollbarGeometryPageDragAndDamage) {
    namespace ui=gfx::ui;
    using D=ui::Direction;using K=ui::WidgetKind;using A=gfx::UiAction;
    auto t=ui::create({D::Column,0,0,0,0,0});
    EXPECT_THROW(ui::scrollbar(t,0,true),std::runtime_error);
    ui::scrollable(t,0,true);
    ui::scrollbar(t,0,true);
    for(int i=0;i<5;++i){
        const auto row=ui::add(t,0,{D::Leaf,0,40,0,0,0});
        ui::widget(t,row,{K::Button,"Row",true,false});
    }
    ui::layout(t,100,60);
    EXPECT_EQ(ui::scroll_info(t,0).maximum,140);
    auto bar=ui::scrollbar_info(t,0);
    EXPECT_EQ(bar.track,(ui::Rect{88,0,12,60}));
    EXPECT_EQ(bar.thumb,(ui::Rect{88,0,12,18}));
    EXPECT_EQ(ui::rect(t,1),(ui::Rect{0,0,88,40}));
    EXPECT_EQ(ui::hit(t,93,10),0u);
    auto c=gfx::canvas(100,60),reference=gfx::canvas(100,60);
    ui::damage_repaint(t,true);
    ASSERT_TRUE(ui::render(t,c));
    EXPECT_EQ(gfx::get_pixel(c,93,4),ui::Theme{}.accent);
    EXPECT_EQ(gfx::get_pixel(c,93,40),ui::Theme{}.disabled);
    auto page=ui::dispatch_events(t,93,59,std::array{gfx::UiInputEvent{A::Press,93,59}});
    EXPECT_TRUE(page.activations.empty());EXPECT_EQ(ui::scroll_info(t,0).offset,60);
    const auto legacy=ui::dispatch(t,{93,0,93,0,true},0,false);
    EXPECT_EQ(legacy.activated,ui::no_node);EXPECT_EQ(ui::scroll_info(t,0).offset,0);

    ASSERT_TRUE(ui::set_scroll(t,0,37));
    bar=ui::scrollbar_info(t,0);
    const int grab=bar.thumb.y+3;
    ui::dispatch_events(t,93,grab,std::array{gfx::UiInputEvent{A::Press,93,grab},
                                           gfx::UiInputEvent{A::PointerRelease,93,grab}});
    EXPECT_EQ(ui::scroll_info(t,0).offset,37); // no quantization on a click
    auto drag=ui::dispatch_events(t,5,90,std::array{gfx::UiInputEvent{A::Press,93,grab},
                                                  gfx::UiInputEvent{A::PointerMove,5,90},
                                                  gfx::UiInputEvent{A::PointerRelease,5,90}});
    EXPECT_TRUE(drag.activations.empty());EXPECT_EQ(ui::scroll_info(t,0).offset,140);
    bar=ui::scrollbar_info(t,0);
    EXPECT_EQ(bar.thumb.y,42);
    ASSERT_TRUE(ui::render(t,c));
    EXPECT_EQ(gfx::get_pixel(c,93,4),ui::Theme{}.disabled);
    EXPECT_EQ(gfx::get_pixel(c,93,55),ui::Theme{}.accent);
    // Partial damage on a visible child must preserve the bar exactly.
    const auto partial_before=ui::stats(t).partial_paints;
    ui::widget(t,4,{K::Button,"Changed",true,false});
    ASSERT_TRUE(ui::render(t,c));
    EXPECT_EQ(ui::stats(t).partial_paints,partial_before+1);
    ASSERT_TRUE(ui::render(t,reference,true));
    for(int y=0;y<60;++y)for(int x=0;x<100;++x)
        ASSERT_EQ(gfx::get_pixel(c,x,y),gfx::get_pixel(reference,x,y));

    ui::layout(t,100,220); // content now fits, no gutter
    EXPECT_EQ(ui::scrollbar_info(t,0).track,ui::Rect{});
    EXPECT_EQ(ui::rect(t,1).width,100);
    EXPECT_EQ(ui::scroll_info(t,0).offset,0);
    ui::layout(t,1,5);EXPECT_EQ(ui::scrollbar_info(t,0).track,ui::Rect{});
    ui::layout(t,2,1);
    bar=ui::scrollbar_info(t,0);
    EXPECT_EQ(bar.track,(ui::Rect{1,0,1,1}));EXPECT_EQ(bar.thumb,bar.track);
    ui::scrollbar(t,0,false);ui::layout(t,100,60);
    EXPECT_EQ(ui::rect(t,1).width,100);EXPECT_EQ(ui::scrollbar_info(t,0).track,ui::Rect{});
    ui::scrollable(t,0,false);ui::layout(t,100,60);
    EXPECT_EQ(ui::stats(t).scroll_capacity_bytes,0u);
    ui::close(t);gfx::close(c);gfx::close(reference);
}

TEST(GraphicsTest, RetainedUIScrollbarCaptureCancelAndNestedClipping) {
    namespace ui=gfx::ui;
    using D=ui::Direction;using A=gfx::UiAction;
    auto t=ui::create({D::Column,0,0,0,2,0});
    ui::scrollable(t,0,true);ui::scrollbar(t,0,true);
    auto inner=ui::add(t,0,{D::Column,0,40,0,1,0});
    ui::scrollable(t,inner,true);ui::scrollbar(t,inner,true);
    for(int i=0;i<10;++i)ui::add(t,inner,{D::Leaf,0,20,0,0,0});
    ui::add(t,0,{D::Leaf,0,180,0,0,0});
    ui::layout(t,100,60);
    ASSERT_TRUE(ui::set_scroll(t,0,25));
    auto bar=ui::scrollbar_info(t,inner);
    ASSERT_LT(bar.track.y,0);
    const int x=bar.track.x;
    // A geometrically present but clipped part of the inner bar cannot page.
    ui::dispatch_events(t,x,bar.track.y,std::array{gfx::UiInputEvent{A::Press,x,bar.track.y}});
    EXPECT_EQ(ui::scroll_info(t,inner).offset,0);
    ui::set_scroll(t,0,0);
    auto start=[&](){
        const auto g=ui::scrollbar_info(t,inner);
        ui::dispatch_events(t,g.thumb.x,g.thumb.y,std::array{gfx::UiInputEvent{A::Press,g.thumb.x,g.thumb.y}});
    };
    auto move=[&](){ui::dispatch_events(t,x,100,std::array{gfx::UiInputEvent{A::PointerMove,x,100}});};
    start();ui::dispatch_events(t,x,0,std::array{gfx::UiInputEvent{A::PointerCancel}});move();
    EXPECT_EQ(ui::scroll_info(t,inner).offset,0);
    start();ui::dispatch_events(t,x,0,{},true);move();
    EXPECT_EQ(ui::scroll_info(t,inner).offset,0);
    start();ui::layout(t,101,60);move();
    EXPECT_EQ(ui::scroll_info(t,inner).offset,0);
    start();ui::dispatch_events(t,x,0,std::array{gfx::UiInputEvent{A::TabForward}});move();
    EXPECT_EQ(ui::scroll_info(t,inner).offset,0);
    start();ui::dispatch_events(t,x,0,std::array{gfx::UiInputEvent{A::Wheel,x,0,"",0}});move();
    EXPECT_EQ(ui::scroll_info(t,inner).offset,0);
    start();move();
    EXPECT_EQ(ui::scroll_info(t,inner).offset,ui::scroll_info(t,inner).maximum);
    EXPECT_EQ(ui::scroll_info(t,0).offset,0);
    // Capture survives its own re-layout across separate native polls.
    ui::dispatch_events(t,x,-100,std::array{gfx::UiInputEvent{A::PointerMove,x,-100}});
    EXPECT_EQ(ui::scroll_info(t,inner).offset,0);
    ui::dispatch_events(t,x,-100,std::array{gfx::UiInputEvent{A::PointerRelease,x,-100}});
    move();EXPECT_EQ(ui::scroll_info(t,inner).offset,0);
    ui::close(t);
}

TEST(GraphicsTest, RetainedUIScrollbarBuiltinsMatchInterpreterAndVM) {
    const std::string source=R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,0]);
        gfx_ui_scrollable(t,0,true);
        gfx_ui_scrollbar(t,0,true);
        let a=gfx_ui_add(t,0,["leaf",0,100,0,0,0]);
        gfx_ui_layout(t,60,50);
        println(gfx_ui_scrollbar_info(t,0));
        let e=gfx_ui_dispatch_events(t,{"mouse_x":49,"mouse_y":48,"ui_events":[[7,49,2,""],[20,49,48,""],[21,49,48,""]]});
        println(gfx_ui_scroll_info(t,0));
        println(gfx_ui_rect(t,a));
        println(len(e.activations));
        gfx_ui_close(t);
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[48, 0, 12, 50, 48, 0, 12, 25]\n[50, 50]\n[0, -50, 48, 100]\n0\n");
    EXPECT_EQ(bytecode.str(),ast.str());
}

TEST(GraphicsTest, RetainedUIScrollbarPaintStorageTracksVisibleBars) {
    namespace ui=gfx::ui;using D=ui::Direction;
    auto t=ui::create({D::Column,0,0,0,0,0});
    ui::scrollable(t,0,true);ui::scrollbar(t,0,true);
    for(int i=0;i<512;++i){
        const auto column=ui::add(t,0,{D::Column,0,40,0,0,0});
        ui::scrollable(t,column,true);ui::scrollbar(t,column,true);
        for(int j=0;j<3;++j)ui::add(t,column,{D::Leaf,0,30,0,0,0});
    }
    auto canvas=gfx::canvas(100,80);
    ui::layout(t,100,80);
    ASSERT_TRUE(ui::render(t,canvas));
    // Only two inner bars and the outer bar are on screen. Hidden bars
    // must not reserve one or two paint records each.
    EXPECT_LE(ui::stats(t).paint_capacity_bytes,16*sizeof(gfx::UiPaint));
    ASSERT_TRUE(ui::set_scroll(t,0,10017));
    ASSERT_TRUE(ui::render(t,canvas));
    EXPECT_LE(ui::stats(t).paint_capacity_bytes,16*sizeof(gfx::UiPaint));
    ui::close(t);gfx::close(canvas);
}

TEST(GraphicsTest, RetainedUIRevealNestedViewportsInOneLayout) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;
    auto make=[](){
        auto t=ui::create({D::Column,0,0,0,2,3});
        ui::scrollable(t,0,true);ui::scrollbar(t,0,true);
        ui::add(t,0,{D::Leaf,0,60,0,0,0});
        auto inner=ui::add(t,0,{D::Column,0,40,0,1,2});
        ui::scrollable(t,inner,true);ui::scrollbar(t,inner,true);
        for(int i=0;i<12;++i){
            auto row=ui::add(t,inner,{D::Leaf,0,20,0,0,0});
            ui::widget(t,row,{K::Button,"Row "+std::to_string(i),true,false});
        }
        ui::add(t,0,{D::Leaf,0,100,0,0,0});
        ui::layout(t,100,60);return t;
    };
    auto t=make(),ref=make();
    constexpr ui::NodeId inner=2,target=11; // row 8
    EXPECT_EQ(ui::visible_rect(t,target),ui::Rect{});
    const auto before=ui::stats(t);
    ASSERT_TRUE(ui::reveal(t,target));
    EXPECT_EQ(ui::stats(t).layout_passes,before.layout_passes+1);
    EXPECT_EQ(ui::stats(t).capacity_bytes,before.capacity_bytes);
    EXPECT_EQ(ui::scroll_info(t,inner).offset,158);
    EXPECT_EQ(ui::scroll_info(t,0).offset,46);
    EXPECT_EQ(ui::visible_rect(t,target),(ui::Rect{3,38,70,20}));
    EXPECT_EQ(ui::hit(t,5,40),target);
    const auto passes=ui::stats(t).layout_passes;
    EXPECT_FALSE(ui::reveal(t,target));
    EXPECT_EQ(ui::stats(t).layout_passes,passes);
    EXPECT_THROW(ui::reveal(t,9000),std::runtime_error);

    std::mt19937 rng(85724);
    for(int i=0;i<100;++i){
        const auto id=static_cast<ui::NodeId>(3+rng()%12);
        const int outer=static_cast<int>(rng()%250),inside=static_cast<int>(rng()%300);
        for(auto tree:{t,ref}){ui::set_scroll(tree,0,outer);ui::set_scroll(tree,inner,inside);}
        // Oracle performs separate real layouts from the innermost ancestor,
        // using the fresh target rectangle before computing the outer offset.
        for(auto parent:{inner,ui::NodeId(0)}){
            const auto node=ui::rect(ref,id),view=ui::rect(ref,parent);
            const int pad=parent==inner?1:2;
            const int y0=view.y+pad,y1=view.y+view.height-pad;
            int delta=0;
            if(node.y<y0)delta=node.y-y0;
            else if(node.y+node.height>y1)delta=node.y+node.height-y1;
            ui::set_scroll(ref,parent,ui::scroll_info(ref,parent).offset+delta);
        }
        const auto count=ui::stats(t).layout_passes;
        const auto changed=ui::reveal(t,id);
        EXPECT_EQ(ui::stats(t).layout_passes,count+(changed?1u:0u));
        EXPECT_EQ(ui::scroll_info(t,inner).offset,ui::scroll_info(ref,inner).offset);
        EXPECT_EQ(ui::scroll_info(t,0).offset,ui::scroll_info(ref,0).offset);
        EXPECT_EQ(ui::rect(t,id),ui::rect(ref,id));
        EXPECT_EQ(ui::visible_rect(t,id),ui::rect(t,id));
        EXPECT_EQ(ui::hit(t,5,ui::rect(t,id).y),id);
    }
    auto a=gfx::canvas(100,60),b=gfx::canvas(100,60);
    ASSERT_TRUE(ui::render(t,a));ASSERT_TRUE(ui::render(ref,b));
    for(int y=0;y<60;++y)for(int x=0;x<100;++x)ASSERT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y));
    ui::close(t);ui::close(ref);gfx::close(a);gfx::close(b);
}

TEST(GraphicsTest, RetainedUIRevealOversizedAndImpossibleTargets) {
    namespace ui=gfx::ui;using D=ui::Direction;
    auto t=ui::create({D::Column,0,0,0,0,0});
    ui::scrollable(t,0,true);
    ui::add(t,0,{D::Leaf,0,30,0,0,0});
    auto inner=ui::add(t,0,{D::Column,0,80,0,0,0});
    ui::scrollable(t,inner,true);
    auto target=ui::add(t,inner,{D::Leaf,0,100,0,0,0});
    ui::add(t,inner,{D::Leaf,0,100,0,0,0});
    ui::add(t,0,{D::Leaf,0,100,0,0,0});
    ui::layout(t,80,50);
    ASSERT_TRUE(ui::set_scroll(t,inner,20));
    ASSERT_TRUE(ui::reveal(t,target));
    EXPECT_EQ(ui::scroll_info(t,inner).offset,0);
    EXPECT_EQ(ui::scroll_info(t,0).offset,30);
    EXPECT_EQ(ui::visible_rect(t,target),(ui::Rect{0,0,80,50}));
    EXPECT_FALSE(ui::reveal(t,target));
    // Zero-size outer viewport: inner viewport has a feasible offset change,
    // but preflight must NOT apply it, because the outer clip is empty.
    ui::layout(t,80,0);
    ASSERT_TRUE(ui::set_scroll(t,inner,60));
    const auto old=ui::stats(t).layout_passes;
    EXPECT_FALSE(ui::reveal(t,target));
    EXPECT_EQ(ui::scroll_info(t,inner).offset,60);
    EXPECT_EQ(ui::scroll_info(t,0).offset,30);
    EXPECT_EQ(ui::stats(t).layout_passes,old);
    ui::layout(t,80,50);
    ui::add(t,0,{D::Leaf,0,0,0,0,0});
    EXPECT_THROW(ui::reveal(t,target),std::runtime_error); // layout now dirty
    ui::close(t);
    auto plain=ui::create({D::Column,0,0,0,0,0});
    auto leaf=ui::add(plain,0,{D::Leaf,0,20,0,0,0});
    ui::layout(plain,40,20);
    EXPECT_FALSE(ui::reveal(plain,leaf));
    ui::close(plain);
}

TEST(GraphicsTest, RetainedUIRevealCompactParentsAtNodeCapacity) {
    namespace ui=gfx::ui;using D=ui::Direction;
    auto t=ui::create({D::Column,0,0,0,0,0});
    ui::scrollable(t,0,true);
    ui::add(t,0,{D::Leaf,0,100,0,0,0});
    ui::NodeId last=0;
    for(std::size_t i=0;i<ui::max_nodes-3;++i)
        last=ui::add(t,last,{D::Column,0,0,0,0,0});
    auto leaf=ui::add(t,last,{D::Leaf,0,20,0,0,0});
    ASSERT_EQ(leaf,ui::max_nodes-1);
    EXPECT_THROW(ui::add(t,last,{D::Leaf,0,1,0,0,0}),std::runtime_error);
    ui::layout(t,60,10);
    EXPECT_EQ(ui::stats(t).nodes,ui::max_nodes);
    EXPECT_EQ(ui::stats(t).capacity_bytes,ui::max_nodes*64);
    ASSERT_TRUE(ui::reveal(t,leaf));
    EXPECT_EQ(ui::scroll_info(t,0).offset,100);
    EXPECT_EQ(ui::visible_rect(t,leaf),(ui::Rect{0,0,60,10}));
    EXPECT_FALSE(ui::reveal(t,leaf));
    ui::close(t);
}

TEST(GraphicsTest, RetainedUIRevealBuiltinsMatchInterpreterAndVM) {
    const std::string source=R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,0]);
        gfx_ui_scrollable(t,0,true);
        let a=gfx_ui_add(t,0,["leaf",0,100,0,0,0]);
        let b=gfx_ui_add(t,0,["leaf",0,25,0,0,0]);
        gfx_ui_layout(t,60,50);
        println(gfx_ui_reveal(t,b));
        println(gfx_ui_scroll_info(t,0));
        println(gfx_ui_visible_rect(t,b));
        println(gfx_ui_reveal(t,b));
        gfx_ui_close(t);
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"true\n[75, 75]\n[0, 25, 60, 25]\nfalse\n");
    EXPECT_EQ(bytecode.str(),ast.str());
}

TEST(GraphicsTest, RetainedUIFocusRevealPreservesDefaultAndRoutesOrderedActivation) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;using A=gfx::UiAction;
    auto t=ui::create({D::Column,0,0,0,0,0});ui::scrollable(t,0,true);ui::scrollbar(t,0,true);
    for(int i=0;i<6;++i){
        auto row=ui::add(t,0,{D::Leaf,0,20,0,0,0});
        const auto kind=i==2?K::CheckBox:i==3?K::TextField:K::Button;
        ui::widget(t,row,{kind,"",i!=1,false});
    }
    ui::layout(t,100,40);
    const std::array tab{gfx::UiInputEvent{A::TabForward}};
    EXPECT_EQ(ui::dispatch_events(t,0,0,tab).focus,1u);
    EXPECT_EQ(ui::dispatch_events(t,0,0,tab).focus,1u); // visible-only default
    ui::focus_reveal(t,true);
    auto passes=ui::stats(t).layout_passes;
    auto r=ui::dispatch_events(t,1,1,std::array{gfx::UiInputEvent{A::TabForward},
                                               gfx::UiInputEvent{A::Activate}});
    EXPECT_EQ(r.focus,3u);ASSERT_EQ(r.activations.size(),1u);EXPECT_EQ(r.activations[0].id,3u);
    EXPECT_TRUE(ui::checked(t,3));EXPECT_EQ(ui::scroll_info(t,0).offset,20);
    EXPECT_EQ(ui::stats(t).layout_passes,passes+1);
    EXPECT_EQ(r.hover,ui::no_node); // final pointer is over disabled row 2
    r=ui::dispatch_events(t,1,1,std::array{gfx::UiInputEvent{A::TabForward},
                                        gfx::UiInputEvent{A::Insert,0,0,"hello"}});
    EXPECT_EQ(r.focus,4u);EXPECT_EQ(ui::value(t,4),"hello");
    EXPECT_EQ(ui::scroll_info(t,0).offset,40);
    const std::array back{gfx::UiInputEvent{A::TabBackward}};
    passes=ui::stats(t).layout_passes;
    EXPECT_EQ(ui::dispatch_events(t,1,1,back).focus,3u);
    EXPECT_EQ(ui::stats(t).layout_passes,passes); // already fits
    EXPECT_EQ(ui::dispatch(t,{1,1,0,0,false},-1,false).focus,1u);
    EXPECT_EQ(ui::scroll_info(t,0).offset,0);
    ui::focus_reveal(t,false);
    EXPECT_EQ(ui::dispatch_events(t,0,0,tab).focus,1u);
    ui::close(t);
}

TEST(GraphicsTest, RetainedUIFocusRevealSkipsCollapsedScrollSubtree) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;using A=gfx::UiAction;
    auto t=ui::create({D::Column,0,0,0,0,0});ui::scrollable(t,0,true);
    auto hidden=ui::add(t,0,{D::Column,0,20,0,10,0});
    ui::scrollable(t,hidden,true); // padded content height is zero
    for(int i=0;i<4000;++i){
        auto row=ui::add(t,hidden,{D::Leaf,0,20,0,0,0});
        ui::widget(t,row,{K::Button,"Hidden",true,false});
    }
    auto a=ui::add(t,0,{D::Leaf,0,20,0,0,0}),b=ui::add(t,0,{D::Leaf,0,20,0,0,0});
    ui::widget(t,a,{K::Button,"A",true,false});ui::widget(t,b,{K::Button,"B",true,false});
    ui::layout(t,100,40);ui::focus_reveal(t,true);
    auto passes=ui::stats(t).layout_passes;
    const std::array tab{gfx::UiInputEvent{A::TabForward}};
    EXPECT_EQ(ui::dispatch_events(t,0,0,tab).focus,a);
    EXPECT_EQ(ui::stats(t).layout_passes,passes);
    EXPECT_EQ(ui::scroll_info(t,hidden).offset,0);
    EXPECT_EQ(ui::dispatch_events(t,0,0,tab).focus,b);
    EXPECT_EQ(ui::stats(t).layout_passes,passes+1);
    EXPECT_EQ(ui::scroll_info(t,0).offset,20);
    EXPECT_EQ(ui::scroll_info(t,hidden).offset,0);
    ui::close(t);
}

TEST(GraphicsTest, RetainedUIFocusRevealBuiltinsMatchInterpreterAndVM) {
    const std::string source=R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,0]);
        gfx_ui_scrollable(t,0,true);
        gfx_ui_focus_reveal(t,true);
        let a=gfx_ui_add(t,0,["leaf",0,30,0,0,0]);
        let b=gfx_ui_add(t,0,["leaf",0,30,0,0,0]);
        gfx_ui_widget(t,a,["button","A",true,false]);
        gfx_ui_widget(t,b,["button","B",true,false]);
        gfx_ui_layout(t,60,30);
        let e=gfx_ui_dispatch_events(t,{"mouse_x":0,"mouse_y":0,"ui_events":[[8,0,0,""],[8,0,0,""],[10,0,0,""]]});
        println(e.focus);
        println(e.activations);
        println(gfx_ui_scroll_info(t,0));
        gfx_ui_close(t);
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"2\n[[2, false]]\n[30, 30]\n");
    EXPECT_EQ(bytecode.str(),ast.str());
}

TEST(GraphicsTest, HeadlessCanvasResizePreservesOverlapAndReleasesDepth) {
    const auto initial=gfx::canvas_resources();
    auto c=gfx::canvas(32,24);
    gfx::clear(c,{13,25,37});
    gfx::rectangle(c,0,0,12,9,{200,100,50});
    gfx::triangle3(c,{-1,-1,0},{1,-1,0},{0,1,0},{80,190,160});
    std::vector<gfx::Color> old;
    for(int y=0;y<24;++y)for(int x=0;x<32;++x)old.push_back(gfx::get_pixel(c,x,y));
    const auto depth=gfx::canvas_resources();
    EXPECT_EQ(depth.count,initial.count+1);
    EXPECT_GE(depth.depth_bytes,initial.depth_bytes+32*24*sizeof(float));
    const auto revision=gfx::validate_ui_canvas(c,32,24);
    EXPECT_FALSE(gfx::resize_canvas(c,32,24,false));
    EXPECT_EQ(gfx::validate_ui_canvas(c,32,24),revision);
    ASSERT_TRUE(gfx::resize_canvas(c,48,30,true));
    auto size=gfx::canvas_size(c);
    EXPECT_EQ(size.width,48);EXPECT_EQ(size.height,30);
    EXPECT_EQ(gfx::canvas_resources().depth_bytes,initial.depth_bytes);
    EXPECT_NE(gfx::validate_ui_canvas(c,48,30),revision);
    EXPECT_THROW(gfx::validate_ui_canvas(c,32,24),std::runtime_error);
    const gfx::Color black{0,0,0,255};
    for(int y=0;y<30;++y)for(int x=0;x<48;++x)
        ASSERT_EQ(gfx::get_pixel(c,x,y),(x<32&&y<24)?old[y*32+x]:black);
    const auto grown=gfx::canvas_resources();
    ASSERT_TRUE(gfx::resize_canvas(c,8,6,true));
    EXPECT_LT(gfx::canvas_resources().pixel_bytes,grown.pixel_bytes);
    for(int y=0;y<6;++y)for(int x=0;x<8;++x)
        ASSERT_EQ(gfx::get_pixel(c,x,y),old[y*32+x]);
    ASSERT_TRUE(gfx::resize_canvas(c,10,7,false));
    for(int y=0;y<7;++y)for(int x=0;x<10;++x)EXPECT_EQ(gfx::get_pixel(c,x,y),black);
    const auto final_revision=gfx::validate_ui_canvas(c,10,7);
    EXPECT_THROW(gfx::resize_canvas(c,0,7,true),std::runtime_error);
    EXPECT_THROW(gfx::resize_canvas(c,4097,7,true),std::runtime_error);
    EXPECT_EQ(gfx::validate_ui_canvas(c,10,7),final_revision);
    gfx::close(c);
    const auto final=gfx::canvas_resources();
    EXPECT_EQ(final.count,initial.count);
    EXPECT_EQ(final.pixel_bytes,initial.pixel_bytes);
    EXPECT_EQ(final.depth_bytes,initial.depth_bytes);
}

TEST(GraphicsTest, HeadlessCanvasResizeRespectsGlobalResourceBudgetAtomically) {
    const auto initial=gfx::canvas_resources();
    auto large1=gfx::canvas(4096,4096),large2=gfx::canvas(4096,4094);
    auto c=gfx::canvas(32,32);
    gfx::pixel(c,4,5,{8,9,10});
    const auto before=gfx::canvas_resources();
    const auto revision=gfx::validate_ui_canvas(c,32,32);
    EXPECT_THROW(gfx::resize_canvas(c,256,256,true),std::runtime_error);
    EXPECT_EQ(gfx::canvas_resources().pixel_bytes,before.pixel_bytes);
    EXPECT_EQ(gfx::validate_ui_canvas(c,32,32),revision);
    EXPECT_EQ(gfx::get_pixel(c,4,5),(gfx::Color{8,9,10}));
    gfx::close(large2);
    ASSERT_TRUE(gfx::resize_canvas(c,256,256,true));
    EXPECT_EQ(gfx::get_pixel(c,4,5),(gfx::Color{8,9,10}));
    gfx::close(c);gfx::close(large1);
    EXPECT_EQ(gfx::canvas_resources().pixel_bytes,initial.pixel_bytes);
    EXPECT_EQ(gfx::canvas_resources().count,initial.count);
}

TEST(GraphicsTest, ResizedHeadlessCanvasRelayoutRepaintsIdentically) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;
    auto t=ui::create({D::Column,0,0,0,4,3});
    auto a=ui::add(t,0,{D::Leaf,0,20,0,0,0});
    auto b=ui::add(t,0,{D::Leaf,0,0,1,0,0});
    ui::widget(t,a,{K::Button,"Resize",true,false});
    ui::widget(t,b,{K::Panel,"",true,false});
    ui::damage_repaint(t,true);ui::layout(t,100,60);
    auto c=gfx::canvas(100,60);
    ASSERT_TRUE(ui::render(t,c));
    ASSERT_TRUE(gfx::resize_canvas(c,150,100,true));
    EXPECT_THROW(ui::render(t,c),std::runtime_error); // old layout dimensions
    ui::layout(t,150,100);
    ASSERT_TRUE(ui::render(t,c));
    EXPECT_EQ(ui::stats(t).last_paint_pixels,15000u);
    EXPECT_FALSE(ui::render(t,c));
    auto ref=gfx::canvas(150,100);
    ASSERT_TRUE(ui::render(t,ref,true));
    for(int y=0;y<100;++y)for(int x=0;x<150;++x)
        ASSERT_EQ(gfx::get_pixel(c,x,y),gfx::get_pixel(ref,x,y));
    ui::close(t);gfx::close(c);gfx::close(ref);
}

TEST(GraphicsTest, CanvasResizeBuiltinsMatchInterpreterAndVM) {
    const std::string source=R"RVN(
        let c=gfx_canvas(3,2);
        gfx_clear(c,11,22,33);
        println(gfx_canvas_resize(c,5,4,true));
        println(gfx_canvas_size(c));
        println(gfx_get_pixel(c,1,1),gfx_get_pixel(c,4,3));
        println(gfx_canvas_resize(c,2,2,false));
        println(gfx_get_pixel(c,1,1));
        println(gfx_canvas_resize(c,2,2,true));
        println(gfx_canvas_resources().count,gfx_canvas_resources().pixel_bytes,gfx_canvas_resources().depth_bytes);
        gfx_close(c);
        println(gfx_canvas_resources().count);
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"true\n[5, 4]\n[11, 22, 33] [0, 0, 0]\ntrue\n[0, 0, 0]\nfalse\n1 16 0\n0\n");
    EXPECT_EQ(bytecode.str(),ast.str());
}

TEST(GraphicsTest, WideScrollRoutingMatchesReverseGeometryOracle) {
    namespace ui=gfx::ui;using D=ui::Direction;using A=gfx::UiAction;
    struct Form {ui::TreeHandle tree;std::vector<ui::NodeId> scrolls,outer;};
    const auto make=[]{
        Form form{ui::create({D::Row,0,0,0,0,0}),{},{}};
        for(int i=0;i<96;++i){
            auto outer=ui::add(form.tree,0,{D::Column,16,0,1,0,0});
            form.outer.push_back(outer);form.scrolls.push_back(outer);
            ui::scrollable(form.tree,outer,true);ui::scrollbar(form.tree,outer,true);
            if(i%8==0){
                auto inner=ui::add(form.tree,outer,{D::Column,0,24,0,0,0});
                form.scrolls.push_back(inner);
                ui::scrollable(form.tree,inner,true);ui::scrollbar(form.tree,inner,true);
                auto parent=inner;
                if(i==0)for(int depth=0;depth<45;++depth)
                    parent=ui::add(form.tree,parent,{D::Column,0,0,0,0,0});
                ui::add(form.tree,parent,{D::Leaf,0,40,0,0,0});
                ui::add(form.tree,inner,{D::Leaf,0,40,0,0,0});
            }else ui::add(form.tree,outer,{D::Leaf,0,40,0,0,0});
            ui::add(form.tree,outer,{D::Leaf,0,90,0,0,0});
        }
        ui::layout(form.tree,1536,64);return form;
    };
    auto actual=make(),reference=make();
    const auto contains=[](ui::Rect r,int x,int y){
        return x>=r.x&&y>=r.y&&x<r.x+r.width&&y<r.y+r.height;
    };
    auto compare_wheel=[&](int x,int y,int delta){
        int remaining=delta;std::vector<std::pair<ui::NodeId,int>> changes;
        // The old reverse scan defines the independent oracle. Compute all
        // deltas against the old geometry, before applying any layout changes.
        for(auto it=reference.scrolls.rbegin();it!=reference.scrolls.rend()&&remaining;++it){
            if(!contains(ui::visible_rect(reference.tree,*it),x,y))continue;
            const auto s=ui::scroll_info(reference.tree,*it);
            const auto next=std::clamp(s.offset+remaining,0,s.maximum);
            remaining-=next-s.offset;
            if(next!=s.offset)changes.push_back({*it,next});
        }
        for(auto [id,offset]:changes)ui::set_scroll(reference.tree,id,offset);
        const auto passes=ui::stats(actual.tree).layout_passes;
        const std::array events{gfx::UiInputEvent{A::Wheel,x,y,{},delta}};
        ui::dispatch_events(actual.tree,x,y,events);
        EXPECT_EQ(ui::stats(actual.tree).layout_passes,passes+(changes.empty()?0:1));
        for(auto id:actual.scrolls){
            EXPECT_EQ(ui::scroll_info(actual.tree,id).offset,ui::scroll_info(reference.tree,id).offset);
            EXPECT_EQ(ui::visible_rect(actual.tree,id),ui::visible_rect(reference.tree,id));
        }
    };
    // Force the >32-ancestor fallback and chained remaining inner/outer delta.
    compare_wheel(1,5,200);
    EXPECT_EQ(ui::scroll_info(actual.tree,actual.scrolls[0]).offset,
              ui::scroll_info(actual.tree,actual.scrolls[0]).maximum);
    EXPECT_EQ(ui::scroll_info(actual.tree,actual.scrolls[1]).offset,
              ui::scroll_info(actual.tree,actual.scrolls[1]).maximum);
    std::mt19937 rng(97121);
    for(int i=0;i<240;++i)
        compare_wheel(static_cast<int>(rng()%1736)-100,static_cast<int>(rng()%104)-20,
                      static_cast<int>(rng()%401)-200);
    for(auto id:actual.scrolls)ui::set_scroll(actual.tree,id,0);
    const auto target=actual.outer[51];
    const auto bar=ui::scrollbar_info(actual.tree,target);
    ASSERT_GT(bar.track.height,bar.thumb.height);
    const int x=bar.track.x,y=bar.track.y+bar.track.height-1;
    const std::array press{gfx::UiInputEvent{A::Press,x,y}};
    const auto event=ui::dispatch_events(actual.tree,x,y,press);
    EXPECT_TRUE(event.activations.empty());
    const auto state=ui::scroll_info(actual.tree,target);
    EXPECT_EQ(state.offset,std::min(state.maximum,bar.track.height));
    for(auto id:actual.scrolls)if(id!=target)EXPECT_EQ(ui::scroll_info(actual.tree,id).offset,0);
    ui::close(actual.tree);ui::close(reference.tree);
}

TEST(GraphicsTest, RetainedTextAlignmentExactBitmapAndDamageRepaint) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;using T=gfx::UiTextAlign;
    auto tree=ui::create({D::Column,0,0,0,0,0});
    auto a=ui::add(tree,0,{D::Leaf,0,30,0,0,0}),
         b=ui::add(tree,0,{D::Leaf,0,30,0,0,0}),
         c=ui::add(tree,0,{D::Leaf,0,30,0,0,0});
    ui::widget(tree,a,{K::Label,"X",true,false});
    ui::widget(tree,b,{K::Label,"X",true,false,T::Center});
    ui::widget(tree,c,{K::Label,"X",true,false,T::Right});
    ui::layout(tree,100,90);ui::damage_repaint(tree,true);
    const auto frame=gfx::canvas(100,90),reference=gfx::canvas(100,90);
    const ui::Theme theme{};
    gfx::clear(reference,theme.background);
    gfx::text(reference,8,7,"X",2,theme.foreground);
    gfx::text(reference,44,37,"X",2,theme.foreground);
    gfx::text(reference,80,67,"X",2,theme.foreground);
    ASSERT_TRUE(ui::render(tree,frame));
    for(int y=0;y<90;++y)for(int x=0;x<100;++x)
        ASSERT_EQ(gfx::get_pixel(frame,x,y),gfx::get_pixel(reference,x,y));
    const auto before=ui::stats(tree);
    EXPECT_FALSE(ui::render(tree,frame));
    ui::widget(tree,b,{K::Label,"X",true,false,T::Right});
    ASSERT_TRUE(ui::render(tree,frame));
    const auto changed=ui::stats(tree);
    EXPECT_EQ(changed.layout_passes,before.layout_passes);
    EXPECT_EQ(changed.partial_paints,before.partial_paints+1);
    EXPECT_EQ(changed.last_paint_pixels,3000u);
    EXPECT_EQ(changed.widget_capacity_bytes,before.widget_capacity_bytes);
    EXPECT_EQ(changed.paint_capacity_bytes,before.paint_capacity_bytes);
    ASSERT_TRUE(ui::render(tree,reference,true));
    for(int y=0;y<90;++y)for(int x=0;x<100;++x)
        ASSERT_EQ(gfx::get_pixel(frame,x,y),gfx::get_pixel(reference,x,y));
    EXPECT_THROW(ui::widget(tree,a,{K::TextField,"X",true,false,T::Center}),std::runtime_error);
    EXPECT_THROW(ui::widget(tree,a,{K::Label,"X",true,false,static_cast<T>(3)}),std::runtime_error);
    EXPECT_FALSE(ui::render(tree,reference)); // invalid requests did not mutate
    ui::close(tree);gfx::close(frame);gfx::close(reference);
}

TEST(GraphicsTest, TextAlignmentClippingAndOverflowKeepRawGeometry) {
    using T=gfx::UiTextAlign;
    const gfx::Color bg{1,2,3},fg{255,255,255};
    auto a=gfx::canvas(100,30),b=gfx::canvas(100,30);
    gfx::UiPaint p{0,0,100,30,bg,fg,fg,"X",false,false,false,false};
    p.text_align=T::Center;
    const std::array full{p};
    gfx::paint_ui(a,100,30,bg,2,full);
    // Clip at an arbitrary horizontal boundary: the text must not recenter.
    const std::array clips{gfx::UiDamage{50,0,50,30}};
    gfx::paint_ui(b,100,30,bg,2,full,std::nullopt,std::nullopt,clips);
    for(int y=0;y<30;++y)for(int x=0;x<100;++x)
        ASSERT_EQ(gfx::get_pixel(b,x,y),x>=50?gfx::get_pixel(a,x,y):bg);
    p.text="long long long long long";
    p.text_align=T::Left;
    gfx::paint_ui(a,100,30,bg,2,std::span<const gfx::UiPaint>(&p,1));
    p.text_align=T::Right;
    gfx::paint_ui(b,100,30,bg,2,std::span<const gfx::UiPaint>(&p,1));
    for(int y=0;y<30;++y)for(int x=0;x<100;++x)
        ASSERT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y));
    p.caret=0;
    EXPECT_THROW(gfx::paint_ui(b,100,30,bg,2,std::span<const gfx::UiPaint>(&p,1)),std::runtime_error);
    gfx::close(a);gfx::close(b);
}

TEST(GraphicsTest, OptionalScalableTextAlignmentUsesFontMetrics) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;using T=gfx::UiTextAlign;
    const auto* path=std::getenv("RAVEN_TEST_FONT");
    if(!path||!*path)GTEST_SKIP()<<"Set RAVEN_TEST_FONT for scalable font test.";
    ASSERT_TRUE(gfx::font::available());
    const auto f=gfx::font::load(path,24);
    const std::string label="Raven";
    const auto m=gfx::font::measure(f,label);
    ASSERT_LT(m.width,184);ASSERT_LT(m.line_height,60);
    auto t=ui::create({D::Column,0,0,0,0,0});
    const auto n=ui::add(t,0,{D::Leaf,0,0,1,0,0});
    auto frame=gfx::canvas(200,60),ref=gfx::canvas(200,60);
    ui::layout(t,200,60);ui::set_font(t,f);
    const ui::Theme theme{};
    for(auto align:{T::Center,T::Right}){
        ui::widget(t,n,{K::Label,label,true,false,align});
        ASSERT_TRUE(ui::render(t,frame));
        gfx::clear(ref,theme.background);
        const int extra=184-m.width;
        gfx::font_text(ref,f,8+(align==T::Center?extra/2:extra),(60-m.line_height)/2,label,theme.foreground);
        for(int y=0;y<60;++y)for(int x=0;x<200;++x)
            ASSERT_EQ(gfx::get_pixel(frame,x,y),gfx::get_pixel(ref,x,y));
    }
    ui::close(t);gfx::close(frame);gfx::close(ref);gfx::font::close(f);
}

TEST(GraphicsTest, TextAlignmentOptionalWidgetFieldMatchesAstVm) {
    const std::string source=R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,0]);
        let a=gfx_ui_add(t,0,["leaf",0,0,1,0,0]);
        gfx_ui_widget(t,a,["label","X",true,false,"center"]);
        gfx_ui_layout(t,100,30);let c=gfx_canvas(100,30);
        println(gfx_ui_render(t,c,false),gfx_ui_render(t,c,false));
        println(gfx_get_pixel(c,44,7),gfx_get_pixel(c,8,7));
        gfx_ui_widget(t,a,["label","X",true,false,"right"]);
        println(gfx_ui_render(t,c,false));
        println(gfx_get_pixel(c,80,7),gfx_get_pixel(c,44,7));
        gfx_close(c);gfx_ui_close(t);
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream vmout;VM vm(vmout);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"true false\n[230, 242, 251] [14, 21, 34]\ntrue\n[230, 242, 251] [14, 21, 34]\n");
    EXPECT_EQ(vmout.str(),ast.str());
}

TEST(GraphicsTest, TextFieldPlaceholderDoesNotChangeInputAndInvalidatesPrecisely) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;using A=gfx::UiAction;
    auto t=ui::create({D::Column,0,0,0,0,0});
    auto n=ui::add(t,0,{D::Leaf,0,30,0,0,0});
    ui::widget(t,n,{K::TextField,"",true,false});
    ui::layout(t,100,90);ui::damage_repaint(t,true);
    auto c=gfx::canvas(100,90),ref=gfx::canvas(100,90);
    ASSERT_TRUE(ui::render(t,c));
    const auto initial=ui::stats(t);
    EXPECT_EQ(initial.placeholder_capacity_bytes,0u);
    EXPECT_TRUE(ui::placeholder(t,n,"X"));
    EXPECT_FALSE(ui::placeholder(t,n,"X"));
    ASSERT_TRUE(ui::render(t,c));
    const ui::Theme theme{};
    const auto fade=[](gfx::Color fg,gfx::Color bg){
        return gfx::Color{static_cast<std::uint8_t>((3*fg.r+2*bg.r)/5),
                          static_cast<std::uint8_t>((3*fg.g+2*bg.g)/5),
                          static_cast<std::uint8_t>((3*fg.b+2*bg.b)/5)};
    };
    EXPECT_EQ(gfx::get_pixel(c,8,7),fade(theme.foreground,theme.button));
    EXPECT_EQ(ui::value(t,n),"");
    EXPECT_EQ(ui::selection(t,n).begin,0u);EXPECT_EQ(ui::selection(t,n).end,0u);
    const auto hint_stats=ui::stats(t);
    EXPECT_EQ(hint_stats.layout_passes,initial.layout_passes);
    EXPECT_EQ(hint_stats.last_paint_pixels,3000u);
    EXPECT_EQ(hint_stats.placeholder_bytes,1u);EXPECT_GT(hint_stats.placeholder_capacity_bytes,0u);
    EXPECT_EQ(hint_stats.widget_capacity_bytes,initial.widget_capacity_bytes);
    EXPECT_EQ(hint_stats.paint_capacity_bytes,initial.paint_capacity_bytes);
    ui::dispatch_events(t,0,89,std::array{gfx::UiInputEvent{A::TabForward}});
    ASSERT_TRUE(ui::render(t,c));
    EXPECT_EQ(gfx::get_pixel(c,8,7),theme.accent);
    EXPECT_EQ(gfx::get_pixel(c,16,7),fade(theme.foreground,theme.focus));
    EXPECT_EQ(ui::caret(t,n).byte,0u);
    ui::dispatch_events(t,0,89,std::array{gfx::UiInputEvent{A::Insert,0,0,"A"}});
    ASSERT_TRUE(ui::render(t,c));EXPECT_EQ(ui::value(t,n),"A");
    EXPECT_TRUE(ui::placeholder(t,n,"New"));
    EXPECT_FALSE(ui::render(t,c)); // hidden hint changes do not redraw
    ui::dispatch_events(t,0,89,std::array{gfx::UiInputEvent{A::SelectAll},gfx::UiInputEvent{A::Backspace}});
    EXPECT_EQ(ui::value(t,n),"");ASSERT_TRUE(ui::render(t,c));
    ASSERT_TRUE(ui::render(t,ref,true));
    for(int y=0;y<90;++y)for(int x=0;x<100;++x)
        ASSERT_EQ(gfx::get_pixel(c,x,y),gfx::get_pixel(ref,x,y));
    EXPECT_THROW(ui::placeholder(t,n,"line\nfeed"),std::runtime_error);
    EXPECT_THROW(ui::placeholder(t,n,std::string(257,'x')),std::runtime_error);
    EXPECT_FALSE(ui::render(t,ref));
    EXPECT_TRUE(ui::placeholder(t,n,""));
    EXPECT_EQ(ui::stats(t).placeholder_capacity_bytes,0u);
    EXPECT_EQ(ui::stats(t).placeholder_bytes,0u);
    EXPECT_TRUE(ui::placeholder(t,n,"Another"));
    ui::widget(t,n,{K::Button,"Apply",true,false});
    EXPECT_EQ(ui::stats(t).placeholder_bytes,0u);
    EXPECT_EQ(ui::stats(t).placeholder_capacity_bytes,0u);
    EXPECT_THROW(ui::placeholder(t,n,"No"),std::runtime_error);
    ui::close(t);gfx::close(c);gfx::close(ref);
}

TEST(GraphicsTest, PlaceholderBuiltinsMatchAstAndVm) {
    const std::string source=R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,0]);
        let n=gfx_ui_add(t,0,["leaf",0,0,1,0,0]);
        gfx_ui_widget(t,n,["text","",true,false]);
        gfx_ui_layout(t,100,30);
        println(gfx_ui_placeholder(t,n,"Search"),gfx_ui_placeholder(t,n,"Search"));
        println(len(gfx_ui_value(t,n)),gfx_ui_stats(t).placeholder_bytes);
        let c=gfx_canvas(100,30);
        println(gfx_ui_render(t,c,false),gfx_ui_render(t,c,false));
        gfx_ui_dispatch_events(t,{"mouse_x":0,"mouse_y":0,"ui_events":[[8,0,0,""],[0,0,0,"Raven"]]});
        println(gfx_ui_value(t,n));
        println(gfx_ui_render(t,c,false));
        println(gfx_ui_placeholder(t,n,"New"),gfx_ui_render(t,c,false));
        gfx_ui_dispatch_events(t,{"mouse_x":0,"mouse_y":0,"ui_events":[[19,0,0,""],[1,0,0,""]]});
        println(len(gfx_ui_value(t,n)),gfx_ui_render(t,c,false));
        println(gfx_ui_placeholder(t,n,""),gfx_ui_stats(t).placeholder_capacity_bytes);
        gfx_close(c);gfx_ui_close(t);
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto stmts=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(stmts);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));
    std::ostringstream vmout;VM vm(vmout);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"true false\n0 6\ntrue false\nRaven\ntrue\ntrue false\n0 true\ntrue 0\n");
    EXPECT_EQ(vmout.str(),ast.str());
}

TEST(GraphicsTest, ProgrammaticFocusRevealsAndEditsWithoutActivation) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;using A=gfx::UiAction;
    auto t=ui::create({D::Column,0,0,0,0,0});
    ui::scrollable(t,0,true);
    auto a=ui::add(t,0,{D::Leaf,0,20,0,0,0});
    auto disabled=ui::add(t,0,{D::Leaf,0,20,0,0,0});
    auto field=ui::add(t,0,{D::Leaf,0,20,0,0,0});
    auto hidden=ui::add(t,0,{D::Column,0,20,0,10,0});ui::scrollable(t,hidden,true);
    auto impossible=ui::add(t,hidden,{D::Leaf,0,20,0,0,0});
    ui::widget(t,a,{K::CheckBox,"A",true,false});
    ui::widget(t,disabled,{K::Button,"Disabled",false,false});
    ui::widget(t,field,{K::TextField,"",true,false});
    ui::widget(t,impossible,{K::Button,"",true,false});
    EXPECT_THROW(ui::focused(t),std::runtime_error);
    ui::layout(t,100,40);ui::damage_repaint(t,true);
    auto c=gfx::canvas(100,40);ui::render(t,c);
    auto passes=ui::stats(t).layout_passes;
    EXPECT_TRUE(ui::set_focus(t,a,false));
    EXPECT_EQ(ui::focused(t),a);EXPECT_FALSE(ui::checked(t,a));
    EXPECT_TRUE(ui::render(t,c));EXPECT_EQ(ui::stats(t).last_paint_pixels,2000u);
    EXPECT_FALSE(ui::set_focus(t,a,false));EXPECT_FALSE(ui::render(t,c));
    EXPECT_FALSE(ui::set_focus(t,disabled,true));
    EXPECT_FALSE(ui::set_focus(t,field,false));
    EXPECT_FALSE(ui::set_focus(t,impossible,true));
    EXPECT_THROW(ui::set_focus(t,120,true),std::runtime_error);
    EXPECT_EQ(ui::focused(t),a);EXPECT_EQ(ui::scroll_info(t,0).offset,0);
    EXPECT_EQ(ui::stats(t).layout_passes,passes);
    EXPECT_TRUE(ui::set_focus(t,field,true));
    EXPECT_EQ(ui::focused(t),field);EXPECT_EQ(ui::scroll_info(t,0).offset,20);
    EXPECT_EQ(ui::stats(t).layout_passes,passes+1);
    auto events=ui::dispatch_events(t,0,0,std::array{gfx::UiInputEvent{A::Insert,0,0,"Raven"}});
    EXPECT_TRUE(events.activations.empty());EXPECT_EQ(ui::value(t,field),"Raven");
    EXPECT_TRUE(ui::set_focus(t,ui::no_node,false));EXPECT_EQ(ui::focused(t),ui::no_node);
    EXPECT_FALSE(ui::set_focus(t,ui::no_node,true));
    EXPECT_TRUE(ui::set_focus(t,field,false));EXPECT_EQ(ui::value(t,field),"Raven");
    ui::close(t);gfx::close(c);
}

TEST(GraphicsTest, ProgrammaticFocusBuiltinsMatchInterpreterAndVM) {
    const std::string source=R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,0]);gfx_ui_scrollable(t,0,true);
        let a=gfx_ui_add(t,0,["leaf",0,20,0,0,0]);let b=gfx_ui_add(t,0,["leaf",0,20,0,0,0]);
        gfx_ui_widget(t,a,["button","A",true,false]);gfx_ui_widget(t,b,["text","",true,false]);
        gfx_ui_layout(t,80,20);
        println(gfx_ui_focused(t),gfx_ui_set_focus(t,a,false),gfx_ui_focused(t));
        println(gfx_ui_set_focus(t,b,false),gfx_ui_set_focus(t,b,true),gfx_ui_focused(t));
        gfx_ui_edit(t,[[0,"Raven"]]);println(gfx_ui_value(t,b),gfx_ui_scroll_info(t,0));
        println(gfx_ui_set_focus(t,-1,false),gfx_ui_focused(t));gfx_ui_close(t);
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"-1 true 1\nfalse true 2\nRaven [20, 20]\ntrue -1\n");
    EXPECT_EQ(bytecode.str(),ast.str());
}

TEST(GraphicsTest, ProgrammaticFocusPreservesSelectionAndCancelsPointerCapture) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;using A=gfx::UiAction;
    auto t=ui::create({D::Column,0,0,0,0,0});
    auto field=ui::add(t,0,{D::Leaf,0,30,0,0,0});
    auto slider=ui::add(t,0,{D::Leaf,0,30,0,0,0});
    auto button=ui::add(t,0,{D::Leaf,0,30,0,0,0});
    ui::widget(t,field,{K::TextField,"Raven",true,false});
    ui::widget(t,slider,{K::Slider,"Value",true,false});
    ui::widget(t,button,{K::Button,"Save",true,false});
    ui::layout(t,120,90);
    ASSERT_TRUE(ui::set_focus(t,field,false));
    ui::edit(t,std::array{gfx::TextEdit{gfx::EditAction::SelectAll,{}}});
    EXPECT_TRUE(ui::set_focus(t,slider,false));
    EXPECT_TRUE(ui::set_focus(t,field,false));
    EXPECT_EQ(ui::selection(t,field).begin,0u);EXPECT_EQ(ui::selection(t,field).end,5u);
    ui::dispatch_events(t,25,45,std::array{gfx::UiInputEvent{A::Press,25,45}});
    ASSERT_EQ(ui::focused(t),slider);
    const auto number=ui::number(t,slider);
    ASSERT_TRUE(ui::set_focus(t,button,false));
    auto r=ui::dispatch_events(t,110,45,std::array{gfx::UiInputEvent{A::PointerMove,110,45},
                                                   gfx::UiInputEvent{A::PointerRelease,110,45}});
    EXPECT_TRUE(r.changes.empty());EXPECT_TRUE(r.activations.empty());
    EXPECT_EQ(ui::number(t,slider),number);EXPECT_EQ(r.focus,button);
    ui::close(t);
}

TEST(GraphicsTest, RetainedWidgetSettersPreserveOptionsAndInvalidatePrecisely) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;using A=gfx::UiAction;
    auto t=ui::create({D::Column,0,0,0,0,0});
    const auto field=ui::add(t,0,{D::Leaf,0,30,0,0,0});
    const auto check=ui::add(t,0,{D::Leaf,0,30,0,0,0});
    const auto slider=ui::add(t,0,{D::Leaf,0,30,0,0,0});
    const auto bare=ui::add(t,0,{D::Leaf,0,30,0,0,0});
    ui::widget(t,field,{K::TextField,"Raven",true,false});
    ui::placeholder(t,field,"Name");
    ui::widget(t,check,{K::CheckBox,"Flag",true,false});
    ui::widget(t,slider,{K::Slider,"Amount",true,false});
    ui::set_number(t,slider,321);
    ui::layout(t,100,120);ui::damage_repaint(t,true);
    const auto c=gfx::canvas(100,120),ref=gfx::canvas(100,120);
    ASSERT_TRUE(ui::set_focus(t,field,false));
    ui::edit(t,std::array{gfx::TextEdit{gfx::EditAction::SelectAll,{}}});
    ASSERT_TRUE(ui::render(t,c));
    const auto stats=ui::stats(t);
    EXPECT_FALSE(ui::set_value(t,field,"Raven"));
    EXPECT_EQ(ui::selection(t,field).begin,0u);EXPECT_EQ(ui::selection(t,field).end,5u);
    EXPECT_FALSE(ui::render(t,c));EXPECT_THROW(ui::set_value(t,field,"bad\ntext"),std::runtime_error);
    EXPECT_THROW(ui::set_value(t,field,std::string(257,'X')),std::runtime_error);
    EXPECT_THROW(ui::set_value(t,check,"Raven"),std::runtime_error);
    EXPECT_THROW(ui::set_checked(t,field,true),std::runtime_error);
    EXPECT_THROW(ui::enabled(t,bare),std::runtime_error);
    EXPECT_EQ(ui::value(t,field),"Raven");EXPECT_EQ(ui::selection(t,field).end,5u);
    EXPECT_TRUE(ui::set_value(t,field,""));EXPECT_EQ(ui::selection(t,field).end,0u);
    EXPECT_EQ(ui::caret(t,field).byte,0u);EXPECT_EQ(ui::focused(t),field);
    EXPECT_TRUE(ui::render(t,c));EXPECT_EQ(ui::stats(t).last_paint_pixels,3000u);
    EXPECT_TRUE(ui::set_enabled(t,field,false));EXPECT_FALSE(ui::enabled(t,field));
    EXPECT_EQ(ui::focused(t),ui::no_node);
    EXPECT_FALSE(ui::set_enabled(t,field,false));EXPECT_TRUE(ui::set_value(t,field,"\xc3\xa9"));
    EXPECT_EQ(ui::caret(t,field).byte,2u);EXPECT_FALSE(ui::enabled(t,field));
    EXPECT_TRUE(ui::set_checked(t,check,true));EXPECT_FALSE(ui::set_checked(t,check,true));
    EXPECT_TRUE(ui::checked(t,check));EXPECT_TRUE(ui::set_enabled(t,slider,false));
    EXPECT_EQ(ui::number(t,slider),321);EXPECT_TRUE(ui::set_enabled(t,slider,true));
    const auto events=ui::dispatch_events(t,0,0,{});
    EXPECT_TRUE(events.activations.empty());EXPECT_TRUE(events.changes.empty());
    EXPECT_TRUE(ui::render(t,c));EXPECT_TRUE(ui::render(t,ref,true));
    for(int y=0;y<120;++y)for(int x=0;x<100;++x)EXPECT_EQ(gfx::get_pixel(c,x,y),gfx::get_pixel(ref,x,y));
    const auto after=ui::stats(t);
    EXPECT_EQ(after.layout_passes,stats.layout_passes);
    EXPECT_EQ(after.widget_capacity_bytes,stats.widget_capacity_bytes);
    EXPECT_EQ(after.placeholder_bytes,stats.placeholder_bytes);
    ui::close(t);gfx::close(c);gfx::close(ref);
}

TEST(GraphicsTest, RetainedWidgetSetterBuiltinsMatchInterpreterAndVM) {
    const std::string source=R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,0]);
        let field=gfx_ui_add(t,0,["leaf",0,20,0,0,0]);
        let check=gfx_ui_add(t,0,["leaf",0,20,0,0,0]);
        gfx_ui_widget(t,field,["text","",true,false]);
        gfx_ui_widget(t,check,["checkbox","Flag",true,false]);
        gfx_ui_layout(t,80,40);gfx_ui_set_focus(t,field,false);
        println(gfx_ui_set_value(t,field,"Raven"),gfx_ui_set_value(t,field,"Raven"),gfx_ui_value(t,field));
        println(gfx_ui_set_enabled(t,field,false),gfx_ui_enabled(t,field),gfx_ui_focused(t));
        println(gfx_ui_set_checked(t,check,true),gfx_ui_set_checked(t,check,true),gfx_ui_checked(t,check));
        println(gfx_ui_dispatch_events(t,{"mouse_x":0,"mouse_y":0,"ui_events":[]}).activations);
        gfx_ui_close(t);
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream vmout;VM vm(vmout);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"true false Raven\ntrue false -1\ntrue false true\n[]\n");
    EXPECT_EQ(vmout.str(),ast.str());
}

TEST(GraphicsTest, HiddenSubtreesCollapseAndPreserveWidgetValues) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;using A=gfx::UiAction;
    auto t=ui::create({D::Column,0,0,0,0,5});
    const auto top=ui::add(t,0,{D::Leaf,0,20,0,0,0});
    const auto pane=ui::add(t,0,{D::Column,0,30,0,0,0});
    const auto field=ui::add(t,pane,{D::Leaf,0,20,0,0,0});
    const auto bottom=ui::add(t,0,{D::Leaf,0,20,1,0,0});
    ui::widget(t,top,{K::Button,"Top",true,false});
    ui::widget(t,pane,{K::Panel,"",true,false});
    ui::widget(t,field,{K::TextField,"Raven",true,false});
    ui::widget(t,bottom,{K::Button,"Bottom",true,false});
    ui::layout(t,100,100);ui::damage_repaint(t,true);
    auto c=gfx::canvas(100,100);
    ASSERT_TRUE(ui::set_focus(t,field,false));ASSERT_TRUE(ui::render(t,c));
    EXPECT_EQ(ui::rect(t,bottom),(ui::Rect{0,60,100,40}));
    const auto stats=ui::stats(t);
    EXPECT_TRUE(ui::set_shown(t,pane,false));EXPECT_FALSE(ui::set_shown(t,pane,false));
    EXPECT_FALSE(ui::shown(t,pane));EXPECT_TRUE(ui::shown(t,field));
    EXPECT_THROW(ui::hit(t,2,26),std::runtime_error);
    ASSERT_TRUE(ui::layout(t,100,100));
    EXPECT_EQ(ui::rect(t,bottom),(ui::Rect{0,25,100,75}));
    EXPECT_EQ(ui::rect(t,pane).width,0);EXPECT_EQ(ui::rect(t,field).height,0);
    EXPECT_EQ(ui::hit(t,2,26),bottom);EXPECT_EQ(ui::focused(t),ui::no_node);
    EXPECT_FALSE(ui::set_focus(t,field,true));EXPECT_EQ(ui::value(t,field),"Raven");
    EXPECT_TRUE(ui::render(t,c));EXPECT_EQ(ui::stats(t).capacity_bytes,stats.capacity_bytes);
    EXPECT_TRUE(ui::set_shown(t,field,false));EXPECT_TRUE(ui::set_shown(t,pane,true));
    ASSERT_TRUE(ui::layout(t,100,100));EXPECT_EQ(ui::rect(t,field).height,0);
    EXPECT_FALSE(ui::shown(t,field));
    EXPECT_TRUE(ui::set_shown(t,field,true));ASSERT_TRUE(ui::layout(t,100,100));
    EXPECT_EQ(ui::rect(t,bottom),(ui::Rect{0,60,100,40}));EXPECT_EQ(ui::value(t,field),"Raven");
    EXPECT_TRUE(ui::set_focus(t,field,false));
    EXPECT_TRUE(ui::set_shown(t,0,false));ASSERT_TRUE(ui::layout(t,100,100));
    EXPECT_EQ(ui::hit(t,2,2),ui::no_node);EXPECT_EQ(ui::focused(t),ui::no_node);
    EXPECT_TRUE(ui::render(t,c));EXPECT_EQ(gfx::get_pixel(c,2,2),ui::Theme{}.background);
    EXPECT_TRUE(ui::set_shown(t,0,true));ASSERT_TRUE(ui::layout(t,100,100));
    EXPECT_EQ(ui::rect(t,bottom),(ui::Rect{0,60,100,40}));
    EXPECT_EQ(ui::hit(t,2,2),top);ui::close(t);gfx::close(c);
}

TEST(GraphicsTest, HiddenWideScrollChildrenKeepHitOrderAndClampOffsets) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;
    auto t=ui::create({D::Column,0,0,0,0,3});ui::scrollable(t,0,true);ui::focus_reveal(t,true);
    for(int i=0;i<40;++i){
        auto row=ui::add(t,0,{D::Leaf,0,10,0,0,0});
        ui::widget(t,row,{K::Button,"Row",true,false});
    }
    ui::layout(t,80,70);EXPECT_EQ(ui::scroll_info(t,0).maximum,447);
    EXPECT_TRUE(ui::set_scroll(t,0,447));
    for(unsigned id=1;id<=40;++id)if(id%3)ui::set_shown(t,id,false);
    ui::layout(t,80,70);EXPECT_EQ(ui::scroll_info(t,0).maximum,96);EXPECT_EQ(ui::scroll_info(t,0).offset,96);
    const auto oracle=[&](int x,int y){
        if(x<0||y<0||x>=80||y>=70)return ui::no_node;
        for(unsigned id=40;id>0;--id){
            auto b=ui::visible_rect(t,id);
            if(b.width>0&&b.height>0&&x>=b.x&&x<b.x+b.width&&y>=b.y&&y<b.y+b.height)return id;
        }
        return ui::NodeId{0};
    };
    for(int offset=0;offset<=96;offset+=8){
        ui::set_scroll(t,0,offset);
        for(int y=-1;y<=70;++y)EXPECT_EQ(ui::hit(t,5,y),oracle(5,y));
    }
    EXPECT_FALSE(ui::set_focus(t,40,true));
    EXPECT_TRUE(ui::set_focus(t,3,true));EXPECT_EQ(ui::focused(t),3u);
    for(unsigned id=1;id<=40;++id)ui::set_shown(t,id,false);
    ui::layout(t,80,70);EXPECT_EQ(ui::scroll_info(t,0).maximum,0);EXPECT_EQ(ui::scroll_info(t,0).offset,0);
    EXPECT_EQ(ui::hit(t,5,5),0u);EXPECT_EQ(ui::focused(t),ui::no_node);
    for(unsigned id=1;id<=40;++id)ui::set_shown(t,id,true);
    ui::layout(t,80,70);EXPECT_EQ(ui::scroll_info(t,0).maximum,447);EXPECT_EQ(ui::hit(t,5,5),1u);
    ui::close(t);
}

TEST(GraphicsTest, HiddenSubtreeBuiltinsMatchInterpreterAndVM) {
    const std::string source=R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,5]);
        let a=gfx_ui_add(t,0,["leaf",0,20,0,0,0]);let b=gfx_ui_add(t,0,["leaf",0,20,1,0,0]);
        gfx_ui_widget(t,a,["button","A",true,false]);gfx_ui_widget(t,b,["button","B",true,false]);
        gfx_ui_layout(t,100,100);println(gfx_ui_rect(t,b));
        println(gfx_ui_set_shown(t,a,false),gfx_ui_shown(t,a),gfx_ui_set_shown(t,a,false));
        gfx_ui_layout(t,100,100);println(gfx_ui_rect(t,b),gfx_ui_hit(t,0,0));
        println(gfx_ui_set_focus(t,a,true));
        gfx_ui_set_shown(t,a,true);gfx_ui_layout(t,100,100);println(gfx_ui_rect(t,b));
        gfx_ui_close(t);
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream vmout;VM vm(vmout);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[0, 25, 100, 75]\ntrue false false\n[0, 0, 100, 100] 2\nfalse\n[0, 25, 100, 75]\n");
    EXPECT_EQ(vmout.str(),ast.str());
}

TEST(GraphicsTest, RetainedImagesFitBlendAndTrackSourceUpdates) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;
    const auto source=gfx::canvas(4,2);gfx::clear(source,{240,10,20});
    gfx::rectangle(source,2,0,2,2,{20,30,240});
    const auto t=ui::create({D::Column,0,0,0,0,0});
    const auto image=ui::add(t,0,{D::Leaf,0,40,0,0,0});
    const auto button=ui::add(t,0,{D::Leaf,0,40,0,0,0});
    ui::widget(t,image,{K::Image,"",true,false});ui::widget(t,button,{K::Button,"Save",true,false});
    ui::layout(t,40,80);ui::damage_repaint(t,true);
    const auto canvas=gfx::canvas(40,80),ref=gfx::canvas(40,80);
    const auto initial=ui::stats(t);
    ASSERT_TRUE(ui::image(t,image,source,gfx::UiImageFit::Contain,255));
    EXPECT_FALSE(ui::image(t,image,source,gfx::UiImageFit::Contain,255));
    ASSERT_TRUE(ui::render(t,canvas));EXPECT_FALSE(ui::render(t,canvas));
    EXPECT_EQ(gfx::get_pixel(canvas,0,0),ui::Theme{}.panel);
    EXPECT_EQ(gfx::get_pixel(canvas,0,10),(gfx::Color{240,10,20}));
    EXPECT_EQ(gfx::get_pixel(canvas,19,29),(gfx::Color{240,10,20}));
    EXPECT_EQ(gfx::get_pixel(canvas,20,29),(gfx::Color{20,30,240}));
    EXPECT_EQ(gfx::get_pixel(canvas,39,30),ui::Theme{}.panel);
    EXPECT_FALSE(ui::set_focus(t,image,false));
    const auto button_color=gfx::get_pixel(canvas,0,45);
    gfx::clear(source,{30,200,80});
    EXPECT_TRUE(ui::dispatch_events(t,0,0,{}).redraw);
    ASSERT_TRUE(ui::render(t,canvas));
    EXPECT_EQ(ui::stats(t).last_paint_pixels,1600u);
    EXPECT_EQ(gfx::get_pixel(canvas,0,10),(gfx::Color{30,200,80}));
    EXPECT_EQ(gfx::get_pixel(canvas,0,45),button_color);
    EXPECT_FALSE(ui::render(t,canvas));
    ASSERT_TRUE(ui::image(t,image,source,gfx::UiImageFit::Stretch,128));
    ASSERT_TRUE(ui::render(t,canvas));
    const auto base=ui::Theme{}.panel;
    const auto mix=[](int a,int b){return static_cast<std::uint8_t>((a*128+b*127+127)/255);};
    EXPECT_EQ(gfx::get_pixel(canvas,0,0),(gfx::Color{mix(30,base.r),mix(200,base.g),mix(80,base.b)}));
    ASSERT_TRUE(ui::render(t,ref,true));
    for(int y=0;y<80;++y)for(int x=0;x<40;++x)EXPECT_EQ(gfx::get_pixel(canvas,x,y),gfx::get_pixel(ref,x,y));
    EXPECT_EQ(ui::stats(t).layout_passes,initial.layout_passes);
    EXPECT_EQ(ui::stats(t).widget_capacity_bytes,initial.widget_capacity_bytes);
    EXPECT_EQ(ui::stats(t).images,1u);
    EXPECT_GT(ui::stats(t).image_capacity_bytes,0u);
    ASSERT_TRUE(ui::image(t,image,0,gfx::UiImageFit::Contain,255));
    EXPECT_EQ(ui::stats(t).images,0u);EXPECT_EQ(ui::stats(t).image_capacity_bytes,0u);
    EXPECT_EQ(ui::stats(t).image_paint_capacity_bytes,0u);
    ui::close(t);gfx::close(canvas);gfx::close(ref);gfx::close(source);
}

TEST(GraphicsTest, RetainedImagesRejectClosedAndSelfSourcesAtomically) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;
    auto t=ui::create({D::Column,0,0,0,0,0});auto n=ui::add(t,0,{D::Leaf,0,20,1,0,0});
    ui::widget(t,n,{K::Image,"",true,false});ui::layout(t,30,20);ui::damage_repaint(t,true);
    const auto canvas=gfx::canvas(30,20),source=gfx::canvas(2,2);
    gfx::clear(source,{10,20,30});ui::image(t,n,source,gfx::UiImageFit::Stretch,255);ui::render(t,canvas);
    const auto revision=gfx::canvas_revision(canvas);
    gfx::close(source);
    EXPECT_THROW(ui::render(t,canvas),std::runtime_error);
    EXPECT_EQ(gfx::canvas_revision(canvas),revision);
    EXPECT_EQ(gfx::get_pixel(canvas,0,0),(gfx::Color{10,20,30}));
    ui::set_shown(t,n,false);ui::layout(t,30,20);EXPECT_TRUE(ui::render(t,canvas));
    ui::set_shown(t,n,true);ui::layout(t,30,20);
    EXPECT_TRUE(ui::image(t,n,canvas,gfx::UiImageFit::Stretch,255));
    const auto before=gfx::canvas_revision(canvas);
    EXPECT_THROW(ui::render(t,canvas),std::runtime_error);
    EXPECT_EQ(gfx::canvas_revision(canvas),before);
    ui::widget(t,n,{K::Label,"Text",true,false});
    EXPECT_EQ(ui::stats(t).images,0u);EXPECT_TRUE(ui::render(t,canvas));
    ui::close(t);gfx::close(canvas);
}

TEST(GraphicsTest, RetainedImageBuiltinsMatchInterpreterAndVM) {
    const std::string source=R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,0]);let n=gfx_ui_add(t,0,["leaf",0,20,1,0,0]);
        gfx_ui_widget(t,n,["image","",true,false]);gfx_ui_layout(t,40,20);
        let src=gfx_canvas(2,2);gfx_clear(src,80,120,160);
        println(gfx_ui_image(t,n,src,"stretch",255),gfx_ui_image(t,n,src,"stretch",255));
        let dst=gfx_canvas(40,20);println(gfx_ui_render(t,dst,false),gfx_ui_render(t,dst,false));
        println(gfx_get_pixel(dst,0,0));gfx_clear(src,6,8,10);
        println(gfx_ui_render(t,dst,false),gfx_get_pixel(dst,0,0));
        println(gfx_ui_stats(t).images);gfx_ui_close(t);gfx_close(src);gfx_close(dst);
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream vmout;VM vm(vmout);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"true false\ntrue false\n[80, 120, 160]\ntrue [6, 8, 10]\n1\n");
    EXPECT_EQ(vmout.str(),ast.str());
}

TEST(GraphicsTest, ImageAtlasRegionsShareCanvasAndValidateBeforePainting) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;
    const auto atlas=gfx::canvas(4,4),dst=gfx::canvas(40,20);
    gfx::clear(atlas,{10,20,30});gfx::rectangle(atlas,2,0,2,2,{120,5,1});
    gfx::rectangle(atlas,0,2,2,2,{5,120,1});gfx::rectangle(atlas,2,2,2,2,{1,5,120});
    const auto t=ui::create({D::Row,0,0,0,0,0});
    const auto a=ui::add(t,0,{D::Leaf,0,0,1,0,0}),b=ui::add(t,0,{D::Leaf,0,0,1,0,0});
    ui::widget(t,a,{K::Image,"",true,false});ui::widget(t,b,{K::Image,"",true,false});
    ui::layout(t,40,20);ui::damage_repaint(t,true);
    ASSERT_TRUE(ui::image_region(t,a,atlas,{2,0,2,2},gfx::UiImageFit::Stretch,255));
    ASSERT_TRUE(ui::image_region(t,b,atlas,{0,2,2,2},gfx::UiImageFit::Contain,255));
    ASSERT_TRUE(ui::render(t,dst));
    EXPECT_EQ(gfx::get_pixel(dst,19,19),(gfx::Color{120,5,1}));
    EXPECT_EQ(gfx::get_pixel(dst,20,0),(gfx::Color{5,120,1}));
    EXPECT_EQ(ui::stats(t).images,2u);
    EXPECT_FALSE(ui::image_region(t,a,atlas,{2,0,2,2},gfx::UiImageFit::Stretch,255));
    EXPECT_THROW(ui::image_region(t,a,atlas,{3,0,2,2},gfx::UiImageFit::Stretch,255),std::runtime_error);
    EXPECT_FALSE(ui::render(t,dst));
    EXPECT_TRUE(ui::image_region(t,a,atlas,{2,2,2,2},gfx::UiImageFit::Stretch,255));
    ASSERT_TRUE(ui::render(t,dst));
    EXPECT_EQ(ui::stats(t).last_paint_pixels,400u);
    EXPECT_EQ(gfx::get_pixel(dst,0,0),(gfx::Color{1,5,120}));
    EXPECT_EQ(gfx::get_pixel(dst,39,19),(gfx::Color{5,120,1}));
    const auto revision=gfx::canvas_revision(dst);
    ASSERT_TRUE(gfx::resize_canvas(atlas,2,2,true));
    EXPECT_THROW(ui::render(t,dst),std::runtime_error);
    EXPECT_EQ(gfx::canvas_revision(dst),revision);
    ASSERT_TRUE(ui::image(t,a,atlas,gfx::UiImageFit::Stretch,255));
    ASSERT_TRUE(ui::image(t,b,0,gfx::UiImageFit::Contain,255));
    EXPECT_TRUE(ui::render(t,dst));EXPECT_EQ(gfx::get_pixel(dst,0,0),(gfx::Color{10,20,30}));
    ui::close(t);gfx::close(atlas);gfx::close(dst);
}

TEST(GraphicsTest, ImageAtlasRegionBuiltinsMatchInterpreterAndVM) {
    const std::string source=R"RVN(
        let t=gfx_ui_create(["row",0,0,0,0,0]);let a=gfx_ui_add(t,0,["leaf",0,0,1,0,0]);
        gfx_ui_widget(t,a,["image","",true,false]);gfx_ui_layout(t,20,20);
        let atlas=gfx_canvas(4,4);gfx_clear(atlas,10,20,30);gfx_rect(atlas,2,0,2,2,120,5,1);
        println(gfx_ui_image_region(t,a,atlas,[2,0,2,2],"stretch",255));
        let c=gfx_canvas(20,20);println(gfx_ui_render(t,c,false),gfx_get_pixel(c,0,0));
        println(gfx_ui_image_region(t,a,atlas,[0,0,2,2],"stretch",255));
        println(gfx_ui_render(t,c,false),gfx_get_pixel(c,0,0));
        gfx_ui_close(t);gfx_close(atlas);gfx_close(c);
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream vmout;VM vm(vmout);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"true\ntrue [120, 5, 1]\ntrue\ntrue [10, 20, 30]\n");
    EXPECT_EQ(vmout.str(),ast.str());
}

TEST(GraphicsTest, ScrollOffsetDamageKeepsUnrelatedViewportPixels) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;using A=gfx::UiAction;
    const auto make=[](){
        const auto t=ui::create({D::Row,0,0,0,0,0});
        const auto list=ui::add(t,0,{D::Column,40,0,0,0,0});
        const auto other=ui::add(t,0,{D::Leaf,0,0,1,0,0});
        ui::scrollable(t,list,true);ui::scrollbar(t,list,true);
        ui::widget(t,other,{K::Button,"Other",true,false});
        for(int i=0;i<20;++i){
            auto id=ui::add(t,list,{D::Leaf,0,20,0,0,0});
            ui::widget(t,id,{K::Button,"Row "+std::to_string(i),true,false});
        }
        ui::layout(t,120,100);ui::damage_repaint(t,true);return t;
    };
    const auto t=make(),r=make(),c=gfx::canvas(120,100),ref=gfx::canvas(120,100);
    ASSERT_TRUE(ui::render(t,c));ASSERT_TRUE(ui::render(r,ref,true));
    const auto compare=[&](){
        ASSERT_TRUE(ui::render(t,c));ASSERT_TRUE(ui::render(r,ref,true));
        for(int y=0;y<100;++y)for(int x=0;x<120;++x)ASSERT_EQ(gfx::get_pixel(c,x,y),gfx::get_pixel(ref,x,y));
    };
    ASSERT_TRUE(ui::set_scroll(t,1,20));ASSERT_TRUE(ui::set_scroll(r,1,20));compare();
    EXPECT_EQ(ui::stats(t).last_paint_pixels,4000u);
    const std::array wheel{gfx::UiInputEvent{A::Wheel,5,5,"",40}};
    ui::dispatch_events(t,5,5,wheel);ui::dispatch_events(r,5,5,wheel);compare();
    EXPECT_EQ(ui::stats(t).last_paint_pixels,4000u);
    auto bar=ui::scrollbar_info(t,1);
    const int x=bar.track.x+1,y=bar.track.y+bar.track.height-1;
    const std::array page{gfx::UiInputEvent{A::Press,x,y}};
    ui::dispatch_events(t,x,y,page);ui::dispatch_events(r,x,y,page);compare();
    EXPECT_EQ(ui::stats(t).last_paint_pixels,4000u);
    // Hover outside the scrolling subtree is cleared by layout. Its
    // appearance must be repainted too, even though scroll bounds are small.
    ui::dispatch_events(t,100,50,{});ui::dispatch_events(r,100,50,{});compare();
    ASSERT_TRUE(ui::set_scroll(t,1,0));ASSERT_TRUE(ui::set_scroll(r,1,0));compare();
    EXPECT_EQ(ui::stats(t).last_paint_pixels,12000u);
    ui::close(t);ui::close(r);gfx::close(c);gfx::close(ref);
}

TEST(GraphicsTest, NestedWheelDamageCoversOuterViewportWithoutFullRepaint) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;using A=gfx::UiAction;
    const auto make=[](){
        const auto t=ui::create({D::Row,0,0,0,0,0});
        const auto outer=ui::add(t,0,{D::Column,40,0,0,0,0});
        const auto beside=ui::add(t,0,{D::Leaf,0,0,1,0,0});
        ui::widget(t,beside,{K::Label,"Beside",true,false});
        ui::scrollable(t,outer,true);
        const auto top=ui::add(t,outer,{D::Leaf,0,20,0,0,0});
        ui::widget(t,top,{K::Button,"Top",true,false});
        const auto inner=ui::add(t,outer,{D::Column,0,30,0,0,0});
        ui::scrollable(t,inner,true);
        for(int i=0;i<4;++i){auto n=ui::add(t,inner,{D::Leaf,0,20,0,0,0});ui::widget(t,n,{K::Button,"I"+std::to_string(i),true,false});}
        for(int i=0;i<5;++i){auto n=ui::add(t,outer,{D::Leaf,0,20,0,0,0});ui::widget(t,n,{K::Button,"O"+std::to_string(i),true,false});}
        ui::layout(t,120,100);ui::damage_repaint(t,true);return t;
    };
    auto t=make(),r=make(),c=gfx::canvas(120,100),ref=gfx::canvas(120,100);
    ui::render(t,c);ui::render(r,ref,true);
    const std::array wheel{gfx::UiInputEvent{A::Wheel,5,25,"",70}};
    ui::dispatch_events(t,5,25,wheel);ui::dispatch_events(r,5,25,wheel);
    EXPECT_EQ(ui::scroll_info(t,4).offset,50);
    EXPECT_EQ(ui::scroll_info(t,1).offset,20);
    ASSERT_TRUE(ui::render(t,c));ASSERT_TRUE(ui::render(r,ref,true));
    EXPECT_EQ(ui::stats(t).last_paint_pixels,4000u);
    for(int y=0;y<100;++y)for(int x=0;x<120;++x)ASSERT_EQ(gfx::get_pixel(c,x,y),gfx::get_pixel(ref,x,y));
    ui::close(t);ui::close(r);gfx::close(c);gfx::close(ref);
}

TEST(GraphicsTest, SingleScrollGeometryMatchesForcedLayoutWithNestedHiddenNodes) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;
    const ui::Spec root{D::Row,0,0,0,0,2};
    struct Scene{ui::TreeHandle tree;ui::NodeId outer,inner,sibling;};
    auto make=[&]{
        Scene s{ui::create(root),0,0,0};
        s.outer=ui::add(s.tree,0,{D::Column,100,0,0,2,1});ui::scrollable(s.tree,s.outer,true);ui::scrollbar(s.tree,s.outer,true);
        s.sibling=ui::add(s.tree,0,{D::Column,0,0,1,0,1});
        for(int i=0;i<26;++i){
            auto n=ui::add(s.tree,s.outer,{D::Column,0,20,0,1,0});
            auto button=ui::add(s.tree,n,{D::Leaf,0,12,0,0,0});ui::widget(s.tree,button,{K::Button,std::to_string(i),true,false});
            if(i==2){s.inner=ui::add(s.tree,n,{D::Column,0,68,0,2,1});ui::scrollable(s.tree,s.inner,true);ui::scrollbar(s.tree,s.inner,true);
                for(int j=0;j<19;++j){auto child=ui::add(s.tree,s.inner,{D::Leaf,0,14,0,0,0});ui::widget(s.tree,child,{K::Label,std::to_string(j),true,false});if(j%7==5)ui::set_shown(s.tree,child,false);}}
            if(i%7==4)ui::set_shown(s.tree,n,false);
            auto side=ui::add(s.tree,s.sibling,{D::Leaf,0,12,0,0,0});ui::widget(s.tree,side,{K::Button,"side",true,false});
        }
        ui::focus_reveal(s.tree,true);ui::layout(s.tree,240,180);ui::damage_repaint(s.tree,true);return s;
    };
    const auto a=make(),b=make();const auto ca=gfx::canvas(240,180),cb=gfx::canvas(240,180);
    ASSERT_TRUE(ui::render(a.tree,ca));ASSERT_TRUE(ui::render(b.tree,cb));
    std::mt19937 random(20270101);const auto count=ui::stats(a.tree).nodes;
    for(int step=0;step<80;++step){
        const auto na=step%3?a.outer:a.inner,nb=step%3?b.outer:b.inner;
        const auto max=ui::scroll_info(a.tree,na).maximum;const int offset=static_cast<int>(random()%static_cast<unsigned>(max+1));
        EXPECT_EQ(ui::set_scroll(a.tree,na,offset),ui::set_scroll(b.tree,nb,offset));
        // Force the independent full measurement and hit-index rebuild
        // without changing final specification, dimensions or offset.
        auto changed=root;changed.gap=3;ui::set(b.tree,0,changed);ui::set(b.tree,0,root);ASSERT_TRUE(ui::layout(b.tree,240,180));
        for(ui::NodeId id=0;id<count;++id){ASSERT_EQ(ui::rect(a.tree,id),ui::rect(b.tree,id))<<step<<" node "<<id;ASSERT_EQ(ui::visible_rect(a.tree,id),ui::visible_rect(b.tree,id))<<step<<" node "<<id;}
        for(int p=0;p<60;++p){const int x=random()%240,y=random()%180;ASSERT_EQ(ui::hit(a.tree,x,y),ui::hit(b.tree,x,y));}
        ui::render(a.tree,ca);ASSERT_TRUE(ui::render(b.tree,cb,true));
        if(step%5==0)for(int y=0;y<180;++y)for(int x=0;x<240;++x)ASSERT_EQ(gfx::get_pixel(ca,x,y),gfx::get_pixel(cb,x,y))<<step;
    }
    ui::close(a.tree);ui::close(b.tree);gfx::close(ca);gfx::close(cb);
}

TEST(GraphicsTest, SingleScrollGeometryRestoresLastHiddenSubtree) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;
    const ui::Spec root{D::Column,0,0,0,0,0};auto t=ui::create(root);
    ui::scrollable(t,0,true);auto pane=ui::add(t,0,{D::Column,0,40,0,0,0});
    auto leaf=ui::add(t,pane,{D::Leaf,0,35,0,0,0});ui::widget(t,leaf,{K::Button,"first",true,false});
    auto bottom=ui::add(t,0,{D::Leaf,0,100,0,0,0});ui::widget(t,bottom,{K::Label,"last",true,false});
    ASSERT_TRUE(ui::set_shown(t,pane,false));ASSERT_TRUE(ui::layout(t,100,60));
    ASSERT_TRUE(ui::set_shown(t,pane,true));ASSERT_TRUE(ui::layout(t,100,60));
    ASSERT_TRUE(ui::set_scroll(t,0,10));const auto bounds=ui::rect(t,leaf),visible=ui::visible_rect(t,leaf);
    EXPECT_EQ(bounds.y,-10);EXPECT_EQ(visible,(ui::Rect{0,0,100,25}));
    auto changed=root;changed.gap=1;ui::set(t,0,changed);ui::set(t,0,root);ASSERT_TRUE(ui::layout(t,100,60));
    EXPECT_EQ(ui::rect(t,leaf),bounds);EXPECT_EQ(ui::visible_rect(t,leaf),visible);ui::close(t);
}

TEST(GraphicsTest, VirtualRowsMillionExtentAndStableSlotMapping) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;
    const auto t=ui::create({D::Column,0,0,0,0,2});ui::scrollable(t,0,true);ui::scrollbar(t,0,true);
    ui::virtual_rows(t,0,1000000,24);std::vector<ui::NodeId> slots;
    for(int i=0;i<8;++i){auto row=ui::add(t,0,{D::Leaf,0,24,0,0,0});slots.push_back(row);ui::widget(t,row,{K::Button,"item",true,false});}
    ASSERT_TRUE(ui::layout(t,100,120));EXPECT_EQ(ui::stats(t).nodes,9u);
    EXPECT_EQ(ui::scroll_info(t,0).maximum,25999878);auto range=ui::virtual_range(t,0);EXPECT_EQ(range.first,0);EXPECT_EQ(range.end,5);
    EXPECT_TRUE(ui::set_focus(t,slots[0],false));ASSERT_TRUE(ui::set_scroll(t,0,13000005));
    range=ui::virtual_range(t,0);EXPECT_EQ(range.first,500000);EXPECT_EQ(range.end,500005);
    EXPECT_EQ(ui::virtual_index(t,0,slots[0]),0);EXPECT_EQ(ui::visible_rect(t,slots[0]),(ui::Rect{}));
    EXPECT_EQ(ui::hit(t,10,5),0u); // stale pool cannot activate an unrelated logical row
    ASSERT_TRUE(ui::virtual_start(t,0,range.first));EXPECT_EQ(ui::focused(t),ui::no_node);
    EXPECT_EQ(ui::virtual_index(t,0,slots[0]),500000);EXPECT_EQ(ui::rect(t,slots[0]).y,-5);
    EXPECT_EQ(ui::visible_rect(t,slots[0]),(ui::Rect{0,0,88,19}));EXPECT_EQ(ui::hit(t,10,5),slots[0]);
    auto activation=ui::dispatch_events(t,10,5,std::array{gfx::UiInputEvent{gfx::UiAction::Press,10,5}});
    ASSERT_EQ(activation.activations.size(),1u);EXPECT_EQ(ui::virtual_index(t,0,activation.activations[0].id),500000);
    EXPECT_TRUE(ui::virtual_start(t,0,500001));EXPECT_EQ(ui::focused(t),ui::no_node); // recycled slot cannot keep focus
    ASSERT_TRUE(ui::set_scroll(t,0,ui::scroll_info(t,0).maximum));range=ui::virtual_range(t,0);EXPECT_EQ(range.end,1000000);
    ASSERT_TRUE(ui::virtual_start(t,0,999998));EXPECT_EQ(ui::virtual_index(t,0,slots[1]),999999);
    EXPECT_EQ(ui::virtual_index(t,0,slots[2]),-1);EXPECT_EQ(ui::visible_rect(t,slots[2]),(ui::Rect{}));
    EXPECT_THROW(ui::virtual_rows(t,0,1000000,4096),std::runtime_error);EXPECT_EQ(ui::scroll_info(t,0).maximum,25999878);
    ui::virtual_rows(t,0,0,0);ASSERT_TRUE(ui::layout(t,100,120));EXPECT_EQ(ui::scroll_info(t,0).maximum,86);
    EXPECT_THROW(ui::virtual_range(t,0),std::runtime_error);ui::close(t);
}

TEST(GraphicsTest, VirtualRowsMatchFullListPixelsAndHitIndexes) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;
    const ui::Spec root{D::Column,0,0,0,2,2};auto full=ui::create(root),pool=ui::create(root);
    for(auto t:{full,pool}){ui::scrollable(t,0,true);ui::scrollbar(t,0,true);}
    ui::virtual_rows(pool,0,50,20);std::vector<ui::NodeId> slots;
    for(int i=0;i<50;++i){auto id=ui::add(full,0,{D::Leaf,0,20,0,0,0});ui::widget(full,id,{K::Button,std::to_string(i),true,false});}
    for(int i=0;i<8;++i){auto id=ui::add(pool,0,{D::Leaf,0,20,0,0,0});slots.push_back(id);ui::widget(pool,id,{K::Button,"",true,false});}
    ui::layout(full,100,120);ui::layout(pool,100,120);ui::damage_repaint(pool,true);
    const auto a=gfx::canvas(100,120),b=gfx::canvas(100,120);
    ASSERT_EQ(ui::scroll_info(full,0).maximum,ui::scroll_info(pool,0).maximum);std::mt19937 random(20270101);
    for(int step=0;step<40;++step){
        const int offset=step==0?0:step==1?ui::scroll_info(full,0).maximum:static_cast<int>(random()%unsigned(ui::scroll_info(full,0).maximum+1));
        ui::set_scroll(full,0,offset);ui::set_scroll(pool,0,offset);const auto range=ui::virtual_range(pool,0);ui::virtual_start(pool,0,range.first);
        for(int i=0;i<8;++i){const auto index=ui::virtual_index(pool,0,slots[i]);ui::widget(pool,slots[i],{K::Button,index>=0?std::to_string(index):"",true,false});}
        ASSERT_TRUE(ui::render(full,a,true));ui::render(pool,b);
        for(int y=0;y<120;++y)for(int x=0;x<100;++x)ASSERT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y))<<step;
        for(int i=0;i<50;++i){const int x=random()%100,y=random()%120;const auto raw=ui::hit(full,x,y),mapped=ui::hit(pool,x,y);const int expected=raw==0||raw==ui::no_node?-1:static_cast<int>(raw)-1;const int actual=mapped==ui::no_node?-1:ui::virtual_index(pool,0,mapped);ASSERT_EQ(expected,actual)<<step;}
    }
    ui::close(full);ui::close(pool);gfx::close(a);gfx::close(b);
}

TEST(GraphicsTest, VirtualRowsNestedValidationAndDescendantIndex) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;
    auto t=ui::create({D::Row,0,0,0,0,0});const auto column=ui::add(t,0,{D::Column,80,0,0,0,1}),outside=ui::add(t,0,{D::Leaf,0,0,1,0,0});
    ui::widget(t,outside,{K::Button,"outside",true,false});ui::scrollable(t,column,true);ui::virtual_rows(t,column,100,30);
    auto row=ui::add(t,column,{D::Column,0,0,0,0,0});auto button=ui::add(t,row,{D::Leaf,0,20,0,0,0});ui::widget(t,button,{K::Button,"inside",true,false});
    ui::scrollable(t,row,true);EXPECT_THROW(ui::virtual_rows(t,row,100,10),std::runtime_error);
    ui::layout(t,140,100);ASSERT_TRUE(ui::set_focus(t,outside,false));ASSERT_TRUE(ui::set_scroll(t,column,31*50));ASSERT_TRUE(ui::virtual_start(t,column,50));
    EXPECT_EQ(ui::focused(t),outside);EXPECT_EQ(ui::virtual_index(t,column,button),50);EXPECT_EQ(ui::virtual_index(t,column,outside),-1);
    ASSERT_TRUE(ui::set_shown(t,row,false));ui::layout(t,140,100);EXPECT_EQ(ui::visible_rect(t,button),(ui::Rect{}));EXPECT_EQ(ui::virtual_index(t,column,button),50);
    ui::close(t);
}

TEST(GraphicsTest, VirtualRowsBuiltinsMatchInterpreterAndVM) {
    const std::string source=R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,2]);gfx_ui_scrollable(t,0,true);gfx_ui_scrollbar(t,0,true);
        gfx_ui_virtual_rows(t,0,1000000,24);let row=0;let i=0;
        while i<8 {let n=gfx_ui_add(t,0,["leaf",0,24,0,0,0]);if i==0 {row=n;}i+=1;}
        gfx_ui_layout(t,100,120);println(gfx_ui_scroll_info(t,0),gfx_ui_virtual_range(t,0));
        gfx_ui_set_scroll(t,0,13000005);println(gfx_ui_virtual_range(t,0),gfx_ui_virtual_index(t,0,row));
        gfx_ui_virtual_start(t,0,500000);println(gfx_ui_virtual_index(t,0,row),gfx_ui_visible_rect(t,row),gfx_ui_stats(t).nodes);gfx_ui_close(t);
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[0, 25999878] [0, 5]\n[500000, 500005] 0\n500000 [0, 0, 88, 19] 9\n");EXPECT_EQ(out.str(),ast.str());
}

TEST(GraphicsTest, StdlibVirtualListConsumesMappingBeforeRefreshAndRetriesBinder) {
    const std::string source=R"RVN(
        import "stdlib/graphics";
        let t=gfx_ui_create(["column",0,0,0,0,2]);
        let list=graphics_ui_virtual_list(t,0,1000000,24,8);
        fn bind(tree,slot,index){gfx_ui_widget(tree,slot,["button",str(index),true,false]);}
        gfx_ui_layout(t,100,100);println(graphics_ui_virtual_refresh(list,bind),graphics_ui_virtual_refresh(list,bind));
        println(graphics_ui_virtual_activation(list,list.slots[0]));
        let e=gfx_ui_dispatch_events(t,{"mouse_x":10,"mouse_y":10,"ui_events":[[26,10,10,"",500],[7,10,10,""]]});
        println(len(e.activations),graphics_ui_virtual_activation(list,list.slots[0]));
        try {graphics_ui_virtual_refresh(list,fn(a,b,c){throw "retry";});}catch(err){println("retry");}
        println(gfx_ui_enabled(t,list.slots[0]));
        println(graphics_ui_virtual_refresh(list,bind),graphics_ui_virtual_activation(list,list.slots[0]));
        let press=gfx_ui_dispatch_events(t,{"mouse_x":10,"mouse_y":10,"ui_events":[[7,10,10,""]]});
        println(len(press.activations),graphics_ui_virtual_activation(list,press.activations[0][0]));
        try {graphics_ui_virtual_refresh(list,fn(a,b,c){throw "forced";},true);}catch(err){println(gfx_ui_enabled(t,list.slots[0]));}
        println(graphics_ui_virtual_refresh(list,bind),gfx_ui_stats(t).nodes);gfx_ui_close(t);
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();ASSERT_FALSE(parser.has_error());
    std::ostringstream out;Interpreter interp(out);interp.interpret(statements);
    EXPECT_EQ(out.str(),"true false\n0\n0 0\nretry\nfalse\ntrue 19\n1 19\nfalse\ntrue 9\n");
}

TEST(GraphicsTest, CameraUnprojectionRoundTripsAndDepthSamples) {
    const auto c=gfx::canvas(100,80);
    for(double ortho:{0.0,4.0}){
        gfx::set_camera(c,{{3,2,-7},{0,0,0},{0,1,0},55,.1,100,ortho});
        for(int i=-10;i<=10;++i)for(int j=-10;j<=10;++j){
            const gfx::Vec3 world{i*.3,j*.2,1.0+i*.07};
            auto screen=gfx::project3(c,world);ASSERT_TRUE(screen);
            auto back=gfx::unproject3(c,*screen);ASSERT_TRUE(back);
            EXPECT_NEAR(back->x,world.x,1e-10);
            EXPECT_NEAR(back->y,world.y,1e-10);
            EXPECT_NEAR(back->z,world.z,1e-10);
        }
        EXPECT_FALSE(gfx::unproject3(c,{0,0,.01}));EXPECT_FALSE(gfx::unproject3(c,{0,0,101}));
        EXPECT_FALSE(gfx::unproject3(c,{1e300,0,5}));
        EXPECT_THROW(gfx::unproject3(c,{NAN,0,5}),std::runtime_error);
        gfx::set_camera(c,{{0,0,0},{0,0,1},{0,1,0},60,1,10,ortho});
        gfx::clear(c,{0,0,0});EXPECT_FALSE(gfx::depth_at(c,50,40));
        gfx::triangle3(c,{-2,-2,8},{2,-2,8},{0,2,8},{255,0,0});
        gfx::triangle3(c,{-2,-2,2},{2,-2,2},{0,2,2},{0,255,0});
        auto z=gfx::depth_at(c,50,40);ASSERT_TRUE(z);EXPECT_NEAR(*z,2,1e-6);
        auto world=gfx::unproject3(c,{50.5,40.5,*z});ASSERT_TRUE(world);
        auto screen=gfx::project3(c,*world);ASSERT_TRUE(screen);
        EXPECT_NEAR(screen->x,50.5,1e-10);EXPECT_NEAR(screen->y,40.5,1e-10);
        EXPECT_FALSE(gfx::depth_at(c,-1,0));EXPECT_FALSE(gfx::depth_at(c,100,0));
        gfx::pixel(c,50,40,{0,0,255});EXPECT_EQ(gfx::depth_at(c,50,40),z);
        gfx::clear(c,{0,0,0});EXPECT_FALSE(gfx::depth_at(c,50,40));
    }
    gfx::triangle3(c,{-2,-2,2},{2,-2,2},{0,2,2},{0,255,0});
    ASSERT_TRUE(gfx::depth_at(c,50,40));gfx::resize_canvas(c,110,90,true);
    EXPECT_FALSE(gfx::depth_at(c,50,40));gfx::close(c);
    EXPECT_THROW(gfx::unproject3(c,{0,0,2}),std::runtime_error);
    EXPECT_THROW(gfx::depth_at(c,0,0),std::runtime_error);
}

TEST(GraphicsTest, UnprojectAndDepthBuiltinsMatchInterpreterAndVM) {
    const std::string source=R"RVN(
        let c=gfx_canvas(100,80);
        gfx_camera_ortho(c,[0,0,0],[0,0,1],[0,1,0],4,1,10);
        println(gfx_unproject3(c,gfx_project3(c,[1,1,2])));
        println(gfx_depth_at(c,50,40));
        gfx_triangle3(c,[-2,-2,2],[2,-2,2],[0,2,2],0,255,0);
        println(gfx_depth_at(c,50,40));
        println(gfx_unproject3(c,[50,40,gfx_depth_at(c,50,40)]));
        println(gfx_unproject3(c,[50,40,11]),gfx_depth_at(c,-1,0));
        gfx_close(c);
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[1, 1, 2]\nnil\n2\n[0, 0, 2]\nnil nil\n");
    EXPECT_EQ(bytecode.str(),ast.str());
}

TEST(GraphicsTest, VirtualLogicalRowAlignmentDoesNotRebindOldSlots) {
    namespace ui=gfx::ui;using A=ui::VirtualAlign;
    auto t=ui::create({ui::Direction::Column,0,0,0,4,2});
    ui::scrollable(t,0,true);ui::virtual_rows(t,0,1000000,20);
    auto slot=ui::add(t,0,{ui::Direction::Leaf,0,20,0,0,0});
    ui::layout(t,100,100);
    ASSERT_TRUE(ui::virtual_scroll_to(t,0,500000,A::Center));
    auto info=ui::scroll_info(t,0);EXPECT_EQ(info.offset,10999964);
    auto range=ui::virtual_range(t,0);EXPECT_LE(range.first,500000);EXPECT_GT(range.end,500000);
    EXPECT_EQ(ui::virtual_index(t,0,slot),0);
    EXPECT_FALSE(ui::virtual_scroll_to(t,0,500000,A::Nearest));
    EXPECT_TRUE(ui::virtual_scroll_to(t,0,999999,A::End));
    EXPECT_EQ(ui::scroll_info(t,0).offset,ui::scroll_info(t,0).maximum);
    EXPECT_EQ(ui::virtual_index(t,0,slot),0);
    range=ui::virtual_range(t,0);ui::virtual_start(t,0,range.first);
    EXPECT_EQ(ui::virtual_index(t,0,slot),range.first);
    EXPECT_TRUE(ui::virtual_scroll_to(t,0,0,A::Start));EXPECT_EQ(ui::scroll_info(t,0).offset,0);
    EXPECT_EQ(ui::virtual_index(t,0,slot),range.first);
    EXPECT_THROW(ui::virtual_scroll_to(t,0,1000000,A::Nearest),std::runtime_error);
    EXPECT_THROW(ui::virtual_scroll_to(t,0,-1,A::Nearest),std::runtime_error);
    ui::virtual_rows(t,0,100,200);ui::layout(t,100,100);
    EXPECT_TRUE(ui::virtual_scroll_to(t,0,1,A::Nearest));EXPECT_EQ(ui::scroll_info(t,0).offset,202);
    ui::set_scroll(t,0,250);EXPECT_FALSE(ui::virtual_scroll_to(t,0,1,A::Nearest));
    ui::set_scroll(t,0,420);EXPECT_TRUE(ui::virtual_scroll_to(t,0,1,A::Nearest));EXPECT_EQ(ui::scroll_info(t,0).offset,310);
    ui::close(t);
}

TEST(GraphicsTest, VirtualLogicalScrollBuiltinMatchesInterpreterAndVM) {
    const std::string source=R"RVN(
        let t=gfx_ui_create(["column",0,0,0,4,2]);
        gfx_ui_scrollable(t,0,true);gfx_ui_virtual_rows(t,0,1000000,20);
        let slot=gfx_ui_add(t,0,["leaf",0,20,0,0,0]);gfx_ui_layout(t,100,100);
        println(gfx_ui_virtual_scroll_to(t,0,500000,"center"),gfx_ui_scroll_info(t,0)[0]);
        println(gfx_ui_virtual_index(t,0,slot),gfx_ui_virtual_scroll_to(t,0,500000,"nearest"));
        println(gfx_ui_virtual_scroll_to(t,0,999999,"end"),gfx_ui_scroll_info(t,0)[0]==gfx_ui_scroll_info(t,0)[1]);
        println(gfx_ui_virtual_scroll_to(t,0,0,"start"),gfx_ui_scroll_info(t,0)[0]);
        gfx_ui_close(t);
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"true 10999964\n0 false\ntrue true\ntrue 0\n");
    EXPECT_EQ(bytecode.str(),ast.str());
    // Native validation errors terminate a script, consistent with other
    // graphics builtins; VM has its own error-result protocol.
    Lexer bad_lexer("gfx_ui_virtual_scroll_to(0,0,0,\"bad\");");
    Parser bad_parser(bad_lexer.tokenize());auto bad=bad_parser.parse();
    ASSERT_FALSE(bad_parser.has_error());
    std::ostringstream bad_ast;Interpreter bad_interp(bad_ast);
    EXPECT_THROW(bad_interp.interpret(bad),std::runtime_error);
    Chunk bad_chunk;Compiler bad_compiler(bad_chunk);ASSERT_TRUE(bad_compiler.compile(bad));
    std::ostringstream bad_vm_out;VM bad_vm(bad_vm_out);
    EXPECT_EQ(bad_vm.run(bad_chunk),InterpretResult::RuntimeError);
    EXPECT_NE(bad_vm_out.str().find("Virtual row alignment"),std::string::npos);
}

TEST(GraphicsTest, StdlibVirtualModelResizeAndLogicalFocusWithoutAllocatingRows) {
    const std::string source=R"RVN(
        import "stdlib/graphics";
        let t=gfx_ui_create(["column",0,0,0,0,2]);
        let list=graphics_ui_virtual_list(t,0,3,20,8);
        fn bind(tree,slot,index){gfx_ui_widget(tree,slot,["button",str(index),true,false]);}
        gfx_ui_layout(t,100,100);graphics_ui_virtual_refresh(list,bind);
        println(gfx_ui_enabled(t,list.slots[2]),gfx_ui_enabled(t,list.slots[3]));
        graphics_ui_virtual_reconfigure(list,1000000,20);
        println(gfx_ui_enabled(t,list.slots[0]),list.count);
        gfx_ui_layout(t,100,100);
        println(graphics_ui_virtual_focus(list,500000,bind,"center"),graphics_ui_virtual_focused_index(list));
        let e=gfx_ui_dispatch_events(t,{"mouse_x":0,"mouse_y":0,"ui_events":[[10,0,0,""]]});
        println(len(e.activations),graphics_ui_virtual_activation(list,e.activations[0][0]));
        fn disabled(tree,slot,index){gfx_ui_widget(tree,slot,["button",str(index),index!=999999,false]);}
        println(graphics_ui_virtual_focus(list,999999,disabled,"end"));
        graphics_ui_virtual_reconfigure(list,2,30);gfx_ui_layout(t,100,100);
        println(graphics_ui_virtual_refresh(list,bind),gfx_ui_enabled(t,list.slots[2]),list.row_height);
        println(graphics_ui_virtual_focus(list,1,bind),graphics_ui_virtual_focused_index(list));
        graphics_ui_virtual_reconfigure(list,0,30);gfx_ui_layout(t,100,100);
        graphics_ui_virtual_refresh(list,bind);
        println(graphics_ui_virtual_focus(list,0,bind),graphics_ui_virtual_focused_index(list),gfx_ui_stats(t).nodes);
        gfx_ui_close(t);
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();ASSERT_FALSE(parser.has_error());
    std::ostringstream out;Interpreter interp(out);interp.interpret(statements);
    EXPECT_EQ(out.str(),"true false\nfalse 1000000\ntrue 500000\n1 500000\nfalse\ntrue false 30\ntrue 1\nfalse -1 9\n");
}

TEST(GraphicsTest, BatchFourDimensionalProjectionMatchesScalarAndInverse) {
    std::mt19937 rng(61517);
    std::uniform_real_distribution<double> coord(-500,500),slice(-100,3.8);
    std::vector<gfx::Vec4> points;
    for(int i=0;i<12000;++i)points.push_back({coord(rng),coord(rng),coord(rng),slice(rng)});
    points.push_back({1,2,3,5});points.push_back({3,0,0,1});
    auto projected=gfx::project4_batch(points,4);
    ASSERT_EQ(projected.size(),points.size());
    for(std::size_t i=0;i<points.size();++i){
        auto p=gfx::project4(points[i],4);
        ASSERT_EQ(bool(p),bool(projected[i]));
        if(!p)continue;
        EXPECT_EQ(p->x,projected[i]->x);EXPECT_EQ(p->y,projected[i]->y);EXPECT_EQ(p->z,projected[i]->z);
        auto inverse=gfx::unproject4(*p,points[i].w,4);ASSERT_TRUE(inverse);
        EXPECT_NEAR(inverse->x,points[i].x,1e-10);EXPECT_NEAR(inverse->y,points[i].y,1e-10);
        EXPECT_NEAR(inverse->z,points[i].z,1e-10);EXPECT_EQ(inverse->w,points[i].w);
    }
    EXPECT_FALSE(gfx::unproject4({0,0,0},4,4));
    EXPECT_FALSE(gfx::unproject4({1e300,0,0},0,4));
    EXPECT_THROW(gfx::unproject4({NAN,0,0},0,4),std::runtime_error);
    EXPECT_THROW(gfx::unproject4({0,0,0},NAN,4),std::runtime_error);
    EXPECT_THROW(gfx::project4_batch(points,0),std::runtime_error);
    points[0].x=NAN;EXPECT_THROW(gfx::project4_batch(points,4),std::runtime_error);
    std::vector<gfx::Vec4> many(gfx::max_mesh_vertices+1);
    EXPECT_THROW(gfx::project4_batch(many,4),std::runtime_error);
    EXPECT_TRUE(gfx::project4_batch({},4).empty());
}

TEST(GraphicsTest, FourDimensionalProjectionBuiltinsMatchInterpreterAndVM) {
    const std::string source=R"RVN(
        let p=gfx_project4_batch([[3,0,0,1],[1,2,3,4],[-5,10,0,-1]],4);
        println(p);
        println(gfx_unproject4(p[0],1,4));
        println(gfx_unproject4([1,2,3],4,4));
        println(gfx_project4_batch([],4));
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[[4, 0, 0], nil, [-4, 8, 0]]\n[3, 0, 0, 1]\nnil\n[]\n");
    EXPECT_EQ(bytecode.str(),ast.str());
}

TEST(GraphicsTest, TesseractWSectionHasClosedOutwardMeshAndExactBoxVolume) {
    const auto volume=[](const gfx::TesseractSlice& mesh){
        double v=0;
        std::map<std::pair<std::size_t,std::size_t>,int> edges;
        for(const auto& f:mesh.faces){
            const auto a=mesh.vertices.at(f.indices[0]),b=mesh.vertices.at(f.indices[1]),c=mesh.vertices.at(f.indices[2]);
            v+=a.x*(b.y*c.z-b.z*c.y)+a.y*(b.z*c.x-b.x*c.z)+a.z*(b.x*c.y-b.y*c.x);
            for(int i=0;i<3;++i)++edges[{f.indices[i],f.indices[(i+1)%3]}];
        }
        for(const auto& [edge,n]:edges){EXPECT_EQ(n,1);EXPECT_EQ(edges.at({edge.second,edge.first}),1);}
        EXPECT_EQ(mesh.faces.size(),mesh.facets.size());
        return v/6;
    };
    std::array<double,6> zero{};
    for(double w:{-4.,0.,4.}){
        const auto slice=gfx::tesseract_slice4({1,2,3,4},zero,{0,0,0,0},w);
        EXPECT_EQ(slice.vertices.size(),8);EXPECT_EQ(slice.faces.size(),12);EXPECT_NEAR(volume(slice),48,1e-10);
    }
    EXPECT_TRUE(gfx::tesseract_slice4({1,2,3,4},zero,{0,0,0,0},5).vertices.empty());
    const auto diagonal=gfx::tesseract_slice4({1,1,1,1},{0,0,std::numbers::pi/4,0,0,0},{0,0,0,0},0);
    EXPECT_EQ(diagonal.vertices.size(),8);EXPECT_EQ(diagonal.faces.size(),12);EXPECT_NEAR(volume(diagonal),8*std::sqrt(2.),1e-10);
    EXPECT_TRUE(gfx::tesseract_slice4({1,1,1,1},{0,0,std::numbers::pi/4,0,0,0},{0,0,0,0},std::sqrt(2.)).vertices.empty());
    EXPECT_THROW(gfx::tesseract_slice4({1,0,1,1},zero,{0,0,0,0},0),std::runtime_error);
    EXPECT_THROW(gfx::tesseract_slice4({1,1,1,1},zero,{0,0,0,0},NAN),std::runtime_error);
    std::mt19937 rng(455);std::uniform_real_distribution<double> d(-1,1),x(.2,3);
    int checked=0;
    for(int i=0;i<1000;++i){
        std::array<double,6> r;for(auto& a:r)a=d(rng)*3;
        const gfx::Vec4 e{x(rng),x(rng),x(rng),x(rng)};const double w=d(rng)*1.8;
        const auto section=gfx::tesseract_slice4(e,r,{0,0,0,0},w);
        if(section.vertices.empty())continue;
        ++checked;EXPECT_GT(volume(section),0);EXPECT_LE(section.vertices.size(),32);
        for(auto p:section.vertices){
            gfx::Vec4 q{p.x,p.y,p.z,w};int index=5;
            for(auto pair:{std::pair{2,3},{1,3},{1,2},{0,3},{0,2},{0,1}})
                q=gfx::rotate4(q,pair.first,pair.second,-r[index--]);
            std::array<double,4> a{q.x/e.x,q.y/e.y,q.z/e.z,q.w/e.w};
            int facets=0;
            for(double s:a){EXPECT_LE(std::abs(s),1+1e-10);if(std::abs(std::abs(s)-1)<1e-10)++facets;}
            EXPECT_GE(facets,3);
        }
    }
    EXPECT_GT(checked,800);
}

TEST(GraphicsTest, TesseractSectionBuiltinProducesRenderableMeshInASTAndVM) {
    const std::string source=R"RVN(
        let s=gfx_tesseract_slice4([1,2,3,4],[0,0,0,0,0,0],[0,0,0,0],0);
        let c=gfx_canvas(100,100);gfx_camera(c,[3,2,-8],[0,0,0],[0,1,0],55,0.1,100);
        gfx_mesh3(c,s.vertices,s.faces);
        println(len(s.vertices),len(s.faces),len(s.facets),gfx_depth_at(c,50,50)!=nil);
        let empty=gfx_tesseract_slice4([1,2,3,4],[0,0,0,0,0,0],[0,0,0,0],5);
        println(len(empty.vertices),len(empty.faces));gfx_close(c);
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"8 12 12 true\n0 0\n");EXPECT_EQ(out.str(),ast.str());
}

TEST(GraphicsTest, RangeOnlyNavigationDoesNotEditTextOrActivateControls) {
    namespace ui=gfx::ui;using A=gfx::UiAction;using D=ui::Direction;using K=ui::WidgetKind;
    static_assert(static_cast<int>(A::Wheel)==26&&static_cast<int>(A::RangeDecrease)==27&&static_cast<int>(A::RangeMaximum)==32);
    auto t=ui::create({D::Column,0,0,0,0,0});
    auto slider=ui::add(t,0,{D::Leaf,0,40,0,0,0}),text=ui::add(t,0,{D::Leaf,0,40,0,0,0});
    ui::widget(t,slider,{K::Slider,"Volume",true,false});ui::widget(t,text,{K::TextField,"abc",true,false});
    ui::layout(t,100,80);ui::set_focus(t,slider,false);
    auto result=ui::dispatch_events(t,0,0,std::array{
        gfx::UiInputEvent{A::RangeIncrease},gfx::UiInputEvent{A::RangePageIncrease},
        gfx::UiInputEvent{A::RangeDecrease},gfx::UiInputEvent{A::RangeMaximum},
        gfx::UiInputEvent{A::RangePageDecrease},gfx::UiInputEvent{A::RangeMinimum},
        gfx::UiInputEvent{A::TabForward},gfx::UiInputEvent{A::RangeMinimum},
        gfx::UiInputEvent{A::RangeIncrease}});
    const std::array<int,6> expected{10,110,100,1000,900,0};
    ASSERT_EQ(result.changes.size(),expected.size());
    for(size_t i=0;i<expected.size();++i){EXPECT_EQ(result.changes[i].id,slider);EXPECT_EQ(result.changes[i].value,expected[i]);}
    EXPECT_TRUE(result.activations.empty());EXPECT_EQ(result.focus,text);
    EXPECT_EQ(ui::value(t,text),"abc");EXPECT_EQ(ui::caret(t,text).byte,3u);
    ui::close(t);
}

TEST(GraphicsTest, RangeOnlySyntheticActionsMatchInterpreterAndVM) {
    const std::string source=R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,0]);
        let slider=gfx_ui_add(t,0,["leaf",0,40,0,0,0]);
        let field=gfx_ui_add(t,0,["leaf",0,40,0,0,0]);
        gfx_ui_widget(t,slider,["slider","Volume",true,false]);
        gfx_ui_widget(t,field,["text","abc",true,false]);
        gfx_ui_layout(t,100,80);gfx_ui_set_focus(t,slider,false);
        let r=gfx_ui_dispatch_events(t,{"mouse_x":0,"mouse_y":0,"ui_events":[[28,0,0,""],[30,0,0,""],[32,0,0,""],[8,0,0,""],[31,0,0,""]]});
        println(r.changes,len(r.activations),gfx_ui_value(t,field));gfx_ui_close(t);
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[[1, 10], [1, 110], [1, 1000]] 0 abc\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, NativeGridTracksMeasureShrinkAndCompactHiddenChildren) {
    namespace ui=gfx::ui;using D=ui::Direction;
    EXPECT_THROW(ui::create({D::Grid,0,0,0,0,0,0}),std::runtime_error);
    EXPECT_THROW(ui::create({D::Grid,0,0,0,0,0,129}),std::runtime_error);
    EXPECT_THROW(ui::create({D::Row,0,0,0,0,0,2}),std::runtime_error);
    const auto t=ui::create({D::Grid,0,0,0,10,4,2});
    const auto a=ui::add(t,0,{D::Leaf,10,20,0,0,0}),b=ui::add(t,0,{D::Leaf,30,10,0,0,0});
    const auto c=ui::add(t,0,{D::Leaf,20,30,0,0,0}),d=ui::add(t,0,{D::Leaf,5,5,0,0,0});
    EXPECT_TRUE(ui::layout(t,100,80));
    EXPECT_EQ(ui::rect(t,a),(ui::Rect{10,10,33,23}));EXPECT_EQ(ui::rect(t,b),(ui::Rect{47,10,43,23}));
    EXPECT_EQ(ui::rect(t,c),(ui::Rect{10,37,33,33}));EXPECT_EQ(ui::rect(t,d),(ui::Rect{47,37,43,33}));
    EXPECT_EQ(ui::hit(t,44,20),0u);EXPECT_EQ(ui::hit(t,47,20),b);EXPECT_FALSE(ui::layout(t,100,80));
    ui::set_shown(t,b,false);ui::layout(t,100,80);EXPECT_EQ(ui::rect(t,b),ui::Rect{});EXPECT_EQ(ui::hit(t,60,20),c);
    ui::set(t,0,{D::Grid,0,0,0,0,2,1});ui::layout(t,5,6);
    for(auto id:{a,c,d}){const auto r=ui::rect(t,id);EXPECT_GE(r.x,0);EXPECT_GE(r.y,0);EXPECT_LE(r.x+r.width,5);EXPECT_LE(r.y+r.height,6);}
    EXPECT_THROW(ui::scrollable(t,0,true),std::runtime_error);
    ui::close(t);
}

TEST(GraphicsTest, WideGridHitIndexMatchesVisibleRectsAfterScrollTranslation) {
    namespace ui=gfx::ui;using D=ui::Direction;
    const auto t=ui::create({D::Column,0,0,0,0,0});ui::scrollable(t,0,true);
    const auto grid=ui::add(t,0,{D::Grid,0,0,0,3,2,64});
    std::vector<ui::NodeId> ids;
    std::mt19937 rng(762);
    for(int i=0;i<8190;++i){
        auto n=ui::add(t,grid,{D::Leaf,int(rng()%30),int(rng()%18+1),0,0,0});ids.push_back(n);
        if(i%11==0)ui::set_shown(t,n,false);
    }
    ui::layout(t,2048,512);
    const auto compare=[&]{
        const auto outer=ui::visible_rect(t,grid);
        std::vector<ui::Rect> rectangles;rectangles.reserve(ids.size());
        for(auto id:ids)rectangles.push_back(ui::visible_rect(t,id));
        for(int i=0;i<4000;++i){
            const int x=rng()%2048,y=rng()%512;
            const auto contains=[&](ui::Rect r){return r.width&&r.height&&x>=r.x&&x<r.x+r.width&&y>=r.y&&y<r.y+r.height;};
            ui::NodeId expected=contains(outer)?grid:0;
            for(std::size_t j=0;j<ids.size();++j)if(contains(rectangles[j])){expected=ids[j];break;}
            ASSERT_EQ(ui::hit(t,x,y),expected);
        }
    };
    compare();ASSERT_TRUE(ui::set_scroll(t,0,1000));compare();
    EXPECT_EQ(ui::stats(t).capacity_bytes,8192u*64);
    ui::close(t);
}

TEST(GraphicsTest, GridBuiltinSpecsMatchInterpreterAndVM) {
    const std::string source=R"RVN(
        let t=gfx_ui_create(["grid",0,0,0,10,4,2]);
        let a=gfx_ui_add(t,0,["leaf",10,20,0,0,0]);
        let b=gfx_ui_add(t,0,["leaf",30,10,0,0,0]);
        let c=gfx_ui_add(t,0,["leaf",20,30,0,0,0]);
        let d=gfx_ui_add(t,0,["leaf",5,5,0,0,0]);
        gfx_ui_layout(t,100,80);
        println(gfx_ui_rect(t,a),gfx_ui_rect(t,d),gfx_ui_hit(t,47,20));
        gfx_ui_set_shown(t,b,false);gfx_ui_layout(t,100,80);
        println(gfx_ui_rect(t,b),gfx_ui_hit(t,60,20));
        gfx_ui_close(t);
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[10, 10, 33, 23] [47, 37, 43, 33] 2\n[0, 0, 0, 0] 3\n");EXPECT_EQ(out.str(),ast.str());
}

TEST(GraphicsTest, UniformGridArithmeticHitMatchesEveryVisiblePixel) {
    namespace ui=gfx::ui;using D=ui::Direction;
    std::mt19937 rng(7612);
    for(int run=0;run<150;++run){
        const int cols=1+rng()%128,n=16+rng()%100,pad=rng()%8,gap=rng()%11;
        const int w=rng()%70,h=rng()%70;
        auto t=ui::create({D::Grid,0,0,0,pad,gap,cols});
        std::vector<ui::NodeId> ids;
        const int mw=rng()%20,mh=rng()%20;
        for(int i=0;i<n;++i){auto id=ui::add(t,0,{D::Leaf,mw,mh,0,0,0});ids.push_back(id);if(rng()%4==0)ui::set_shown(t,id,false);}
        ui::layout(t,w,h);std::vector<ui::Rect> rects;for(auto id:ids)rects.push_back(ui::rect(t,id));
        for(int y=0;y<h;++y)for(int x=0;x<w;++x){
            ui::NodeId expected=0;
            for(std::size_t j=0;j<ids.size();++j){const auto b=rects[j];
                if(b.width&&b.height&&x>=b.x&&y>=b.y&&x<b.x+b.width&&y<b.y+b.height){expected=ids[j];break;}}
            ASSERT_EQ(ui::hit(t,x,y),expected);
        }
        ui::close(t);
    }
}

TEST(GraphicsTest, RadioGroupsPreserveExclusivityKeyboardAndDamage) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;using A=gfx::UiAction;
    auto t=ui::create({D::Column,0,0,0,0,0});
    auto group=ui::add(t,0,{D::Column,0,60,0,0,0}),other=ui::add(t,0,{D::Column,0,60,0,0,0});
    auto a=ui::add(t,group,{D::Leaf,0,20,1,0,0}),b=ui::add(t,group,{D::Leaf,0,20,1,0,0}),c=ui::add(t,group,{D::Leaf,0,20,1,0,0});
    auto x=ui::add(t,other,{D::Leaf,0,20,1,0,0}),y=ui::add(t,other,{D::Leaf,0,20,1,0,0});
    ui::widget(t,a,{K::Radio,"A",true,true});ui::widget(t,b,{K::Radio,"B",true,false});ui::widget(t,c,{K::Radio,"C",true,false});
    ui::widget(t,x,{K::Radio,"X",true,true});ui::widget(t,y,{K::Radio,"Y",true,false});
    EXPECT_EQ(ui::stats(t).radio_groups,2u);
    auto f=gfx::canvas(200,120);ui::layout(t,200,120);ui::damage_repaint(t,true);ui::render(t,f);
    auto r=ui::dispatch_events(t,5,25,std::array{gfx::UiInputEvent{A::Press,5,25}});
    ASSERT_EQ(r.activations.size(),1u);EXPECT_EQ(r.activations[0].id,b);EXPECT_TRUE(r.activations[0].checked);
    EXPECT_FALSE(ui::checked(t,a));EXPECT_TRUE(ui::checked(t,b));EXPECT_TRUE(ui::checked(t,x));
    EXPECT_TRUE(ui::render(t,f));EXPECT_LT(ui::stats(t).last_paint_pixels,200u*120);
    auto full=gfx::canvas(200,120);ui::render(t,full,true);
    for(int yy=0;yy<120;++yy)for(int xx=0;xx<200;++xx)ASSERT_EQ(gfx::get_pixel(f,xx,yy),gfx::get_pixel(full,xx,yy));
    ui::set_enabled(t,c,false);r=ui::dispatch_events(t,0,0,std::array{gfx::UiInputEvent{A::RangeIncrease}});
    EXPECT_EQ(r.focus,a);EXPECT_TRUE(ui::checked(t,a));EXPECT_FALSE(ui::checked(t,b));
    ui::set_enabled(t,c,true);r=ui::dispatch_events(t,0,0,std::array{gfx::UiInputEvent{A::End}});
    EXPECT_EQ(r.focus,c);EXPECT_TRUE(ui::checked(t,c));EXPECT_FALSE(ui::checked(t,a));
    r=ui::dispatch_events(t,0,0,std::array{gfx::UiInputEvent{A::RangeMinimum},gfx::UiInputEvent{A::VisualRight}});
    EXPECT_EQ(r.focus,b);EXPECT_TRUE(ui::checked(t,b));EXPECT_FALSE(ui::checked(t,c));
    ui::widget(t,b,{K::CheckBox,"B",true,true});EXPECT_EQ(ui::stats(t).radio_groups,1u);
    ui::set_checked(t,c,true);EXPECT_TRUE(ui::checked(t,b));EXPECT_TRUE(ui::checked(t,c));EXPECT_EQ(ui::stats(t).radio_groups,2u);
    ui::set_checked(t,c,false);EXPECT_EQ(ui::stats(t).radio_groups,1u);
    ui::widget(t,y,{K::Radio,"Y",false,true});EXPECT_FALSE(ui::checked(t,x));EXPECT_TRUE(ui::checked(t,y));
    ui::close(t);gfx::close(f);gfx::close(full);
}

TEST(GraphicsTest, RadioNavigationRevealsOffscreenSiblingsWhenEnabled) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;using A=gfx::UiAction;
    const auto t=ui::create({D::Column,0,0,0,0,0});ui::scrollable(t,0,true);ui::focus_reveal(t,true);
    std::vector<ui::NodeId> radios;
    for(int i=0;i<20;++i){auto id=ui::add(t,0,{D::Leaf,0,20,0,0,0});radios.push_back(id);ui::widget(t,id,{K::Radio,"Choice",true,i==0});}
    ui::layout(t,100,40);ui::set_focus(t,radios[0],false);ui::set_enabled(t,radios[19],false);
    auto r=ui::dispatch_events(t,0,0,std::array{gfx::UiInputEvent{A::End}});
    EXPECT_EQ(r.focus,radios[18]);EXPECT_TRUE(ui::checked(t,radios[18]));EXPECT_FALSE(ui::checked(t,radios[0]));
    EXPECT_EQ(ui::visible_rect(t,radios[18]),ui::rect(t,radios[18]));
    r=ui::dispatch_events(t,0,0,std::array{gfx::UiInputEvent{A::RangeIncrease}});
    EXPECT_EQ(r.focus,radios[0]);EXPECT_TRUE(ui::checked(t,radios[0]));EXPECT_EQ(ui::scroll_info(t,0).offset,0);
    ui::close(t);
}

TEST(GraphicsTest, RadioBuiltinSelectionMatchesInterpreterAndVM) {
    const std::string source=R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,0]);
        let a=gfx_ui_add(t,0,["leaf",0,40,0,0,0]);
        let b=gfx_ui_add(t,0,["leaf",0,40,0,0,0]);
        gfx_ui_widget(t,a,["radio","A",true,true]);gfx_ui_widget(t,b,["radio","B",true,false]);
        gfx_ui_layout(t,100,80);gfx_ui_set_focus(t,a,false);
        let r=gfx_ui_dispatch_events(t,{"mouse_x":0,"mouse_y":0,"ui_events":[[28,0,0,""]]});
        println(gfx_ui_checked(t,a),gfx_ui_checked(t,b),r.activations,gfx_ui_stats(t).radio_groups);
        gfx_ui_set_checked(t,b,false);println(gfx_ui_stats(t).radio_groups);gfx_ui_close(t);
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"false true [[2, true]] 1\n0\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, SpriteBatchAtlasScalingFlipsAndSourceOverMatchReference) {
    constexpr int sw=17,sh=13,dw=48,dh=40;
    std::mt19937 rng(793);
    const auto src=gfx::canvas(sw,sh),dst=gfx::canvas(dw,dh);
    std::vector<gfx::Color> source(sw*sh),target(dw*dh);
    auto random=[&]{return gfx::Color{(uint8_t)rng(),(uint8_t)rng(),(uint8_t)rng(),(uint8_t)rng()};};
    auto over=[](gfx::Color s,gfx::Color d,int opacity){
        const std::uint64_t sa=(std::uint64_t(s.a)*opacity+127)/255,da=d.a;
        if(!sa)return d;
        const auto a=sa*255+da*(255-sa);
        auto m=[&](int p,int q){return static_cast<std::uint8_t>((p*sa*255+q*da*(255-sa)+a/2)/a);};
        return gfx::Color{m(s.r,d.r),m(s.g,d.g),m(s.b,d.b),static_cast<std::uint8_t>((a+127)/255)};
    };
    for(int y=0;y<sh;++y)for(int x=0;x<sw;++x){auto p=random();source[y*sw+x]=p;gfx::pixel(src,x,y,p);}
    for(int run=0;run<30;++run){
        for(int y=0;y<dh;++y)for(int x=0;x<dw;++x){auto p=random();target[y*dw+x]=p;gfx::pixel(dst,x,y,p);}
        std::vector<gfx::Sprite> sprites;
        for(int i=0;i<40;++i){
            const int sx=rng()%sw,sy=rng()%sh;
            gfx::Sprite s{sx,sy,1+int(rng()%(sw-sx)),1+int(rng()%(sh-sy)),int(rng()%90)-35,int(rng()%80)-30,
                1+int(rng()%60),1+int(rng()%50),(uint8_t)rng(),bool(rng()%2),bool(rng()%2)};
            sprites.push_back(s);
            for(int y=0;y<dh;++y)for(int x=0;x<dw;++x){
                if(x<s.x||x>=s.x+s.width||y<s.y||y>=s.y+s.height)continue;
                int ix=(x-s.x)*s.sw/s.width,iy=(y-s.y)*s.sh/s.height;
                if(s.flip_x)ix=s.sw-1-ix;
                if(s.flip_y)iy=s.sh-1-iy;
                target[y*dw+x]=over(source[(s.sy+iy)*sw+s.sx+ix],target[y*dw+x],s.opacity);
            }
        }
        gfx::blit_sprites(dst,src,sprites);
        for(int y=0;y<dh;++y)for(int x=0;x<dw;++x)ASSERT_EQ(gfx::get_pixel(dst,x,y),target[y*dw+x]);
    }
    const auto revision=gfx::canvas_revision(dst),old_revision=revision;
    const auto old=gfx::get_pixel(dst,0,0);
    EXPECT_THROW(gfx::blit_sprites(dst,src,std::array{gfx::Sprite{0,0,1,1,0,0,1,1},gfx::Sprite{16,0,2,1,0,0,1,1}}),std::runtime_error);
    EXPECT_EQ(gfx::canvas_revision(dst),old_revision);EXPECT_EQ(gfx::get_pixel(dst,0,0),old);
    EXPECT_THROW(gfx::blit_sprites(dst,dst,std::array{gfx::Sprite{0,0,1,1,0,0,1,1}}),std::runtime_error);
    gfx::blit_sprites(dst,src,std::array{
        gfx::Sprite{0,0,1,1,std::numeric_limits<int>::min(),0,4096,1},gfx::Sprite{0,0,1,1,0,0,1,1,0}});
    EXPECT_EQ(gfx::canvas_revision(dst),revision);
    const auto big=gfx::canvas(2048,2048);
    std::vector<gfx::Sprite> many(17,gfx::Sprite{0,0,1,1,0,0,2048,2048});
    EXPECT_THROW(gfx::blit_sprites(big,src,many),std::runtime_error);EXPECT_EQ(gfx::canvas_revision(big),0u);
    gfx::close(big);gfx::close(dst);gfx::close(src);
}

TEST(GraphicsTest, SpriteBatchRGBABuiltinsMatchInterpreterAndVM) {
    const std::string source=R"RVN(
        let atlas=gfx_canvas(2,1);gfx_clear_rgba(atlas,0,0,0,0);
        gfx_pixel_rgba(atlas,0,0,255,0,0,128);gfx_pixel_rgba(atlas,1,0,0,255,0,255);
        let dst=gfx_canvas(4,1);gfx_clear_rgba(dst,0,0,255,128);
        gfx_blit_sprites(dst,atlas,[[0,0,2,1,0,0,4,1,255,true,false]]);
        println(gfx_get_pixel_rgba(dst,0,0),gfx_get_pixel_rgba(dst,3,0));
        gfx_close(dst);gfx_close(atlas);
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(chunk),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[0, 255, 0, 255] [170, 0, 85, 192]\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, RotatedSpriteBatchMatchesIndependentInverseRasterAndZeroAngle) {
    constexpr int width=41,height=39,sw=13,sh=11;
    auto source=gfx::canvas(sw,sh),out=gfx::canvas(width,height),baseline=gfx::canvas(width,height);
    struct Guard {gfx::Handle a,b,c;~Guard(){gfx::close(c);gfx::close(b);gfx::close(a);}} guard{source,out,baseline};
    std::array<gfx::Color,sw*sh> texels{};std::mt19937 rng(19);
    for(int i=0;i<sw*sh;++i){
        texels[i]={static_cast<std::uint8_t>(rng()),static_cast<std::uint8_t>(rng()),static_cast<std::uint8_t>(rng()),static_cast<std::uint8_t>(rng())};
        gfx::pixel(source,i%sw,i/sw,texels[i]);
    }
    const gfx::Color bg{22,33,44,111};
    const auto blend=[](gfx::Color s,gfx::Color d,int opacity){
        const int sa=(opacity*s.a+127)/255,da=d.a;if(!sa)return d;
        const int a=sa*255+da*(255-sa);
        const auto channel=[&](int x,int y){return static_cast<std::uint8_t>((x*sa*255+y*da*(255-sa)+a/2)/a);};
        return gfx::Color{channel(s.r,d.r),channel(s.g,d.g),channel(s.b,d.b),static_cast<std::uint8_t>((a+127)/255)};
    };
    for(int scene=0;scene<100;++scene){
        gfx::clear(out,bg);gfx::clear(baseline,bg);std::array<gfx::Color,width*height> expected;expected.fill(bg);
        std::vector<gfx::RotatedSprite> batch;std::vector<gfx::Sprite> plain;
        for(int k=0;k<1+static_cast<int>(rng()%7);++k){
            int sx=rng()%sw,sy=rng()%sh;
            gfx::Sprite s{sx,sy,1+static_cast<int>(rng()%(sw-sx)),1+static_cast<int>(rng()%(sh-sy)),
                static_cast<int>(rng()%80)-20,static_cast<int>(rng()%80)-20,1+static_cast<int>(rng()%65),1+static_cast<int>(rng()%65),
                static_cast<std::uint8_t>(rng()),bool(rng()%2),bool(rng()%2)};
            const double angle=scene%4==0?0:scene%4==1?90:scene%4==2?-180:(static_cast<int>(rng()%72000)-36000)/100.0;
            batch.push_back({s,angle});plain.push_back(s);
            const auto deg=std::remainder(angle,360.0);
            const long double q=16777216.0L,c=std::round(std::cos(deg*std::numbers::pi/180.0)*q)/q,
                si=std::round(std::sin(deg*std::numbers::pi/180.0)*q)/q;
            for(int y=0;y<height;++y)for(int x=0;x<width;++x){
                const long double dx=x+0.5L-s.x-s.width/2.0L,dy=y+0.5L-s.y-s.height/2.0L;
                const auto u=c*dx+si*dy+s.width/2.0L,v=-si*dx+c*dy+s.height/2.0L;
                if(u<0||v<0||u>=s.width||v>=s.height)continue;
                int ix=static_cast<int>(u)*s.sw/s.width,iy=static_cast<int>(v)*s.sh/s.height;
                ix=s.sx+(s.flip_x?s.sw-1-ix:ix);iy=s.sy+(s.flip_y?s.sh-1-iy:iy);
                expected[y*width+x]=blend(texels[iy*sw+ix],expected[y*width+x],s.opacity);
            }
        }
        gfx::blit_rotated_sprites(out,source,batch);
        if(scene%4==0)gfx::blit_sprites(baseline,source,plain);
        for(int y=0;y<height;++y)for(int x=0;x<width;++x){
            ASSERT_EQ(gfx::get_pixel(out,x,y),expected[y*width+x])<<scene<<":"<<x<<","<<y;
            if(scene%4==0)ASSERT_EQ(gfx::get_pixel(out,x,y),gfx::get_pixel(baseline,x,y));
        }
    }
    auto revision=gfx::canvas_revision(out);auto before=gfx::get_pixel(out,1,1);
    const std::array<gfx::RotatedSprite,2> invalid{{{{0,0,1,1,0,0,2,2},45},{{0,0,1,1,0,0,2,2},std::numeric_limits<double>::infinity()}}};
    EXPECT_THROW(gfx::blit_rotated_sprites(out,source,invalid),std::runtime_error);
    EXPECT_EQ(gfx::canvas_revision(out),revision);EXPECT_EQ(gfx::get_pixel(out,1,1),before);
    const std::array<gfx::RotatedSprite,2> off{{{{0,0,1,1,std::numeric_limits<int>::max(),std::numeric_limits<int>::min(),4096,4096},17},{{0,0,1,1,0,0,5,5,0},45}}};
    gfx::blit_rotated_sprites(out,source,off);EXPECT_EQ(gfx::canvas_revision(out),revision);
}
TEST(GraphicsTest, RotatedSpriteBuiltinsMatchInterpreterAndSerializedVM) {
    const std::string source=R"RVN(
        let a=gfx_canvas(2,1);gfx_clear_rgba(a,0,0,0,0);
        gfx_pixel_rgba(a,0,0,255,0,0,128);gfx_pixel_rgba(a,1,0,0,255,0,255);
        let b=gfx_canvas(6,6);gfx_clear_rgba(b,0,0,0,0);
        gfx_blit_rotated_sprites(b,a,[[0,0,2,1,1,1,2,1,255,90]]);
        println(gfx_get_pixel_rgba(b,2,0),gfx_get_pixel_rgba(b,2,1),gfx_get_pixel_rgba(b,1,0));
        gfx_clear_rgba(b,0,0,0,0);gfx_blit_rotated_sprites(b,a,[[0,0,2,1,1,1,2,1,255,true,false,90]]);
        println(gfx_get_pixel_rgba(b,2,0),gfx_get_pixel_rgba(b,2,1));gfx_close(a);gfx_close(b);
    )RVN";
    Lexer lex(source);Parser parser(lex.tokenize());auto statements=parser.parse();ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;{Interpreter interpreter(ast);interpreter.interpret(statements);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements))<<compiler.error_message();
    std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);
    Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));std::ostringstream bytecode;VM vm(bytecode);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[255, 0, 0, 128] [0, 255, 0, 255] [0, 0, 0, 0]\n[0, 255, 0, 255] [255, 0, 0, 128]\n");EXPECT_EQ(bytecode.str(),ast.str());
}

TEST(GraphicsTest, SiblingReorderKeepsStableWidgetStateAndHitIndex) {
    namespace u=gfx::ui;
    auto tree=u::create({u::Direction::Grid,0,0,0,3,1,8});
    struct Guard{u::TreeHandle t;~Guard(){u::close(t);}} guard{tree};
    std::vector<u::NodeId> order;
    for(int i=0;i<64;++i){
        const auto id=u::add(tree,0,{u::Direction::Leaf,3,3,0,0,0});
        order.push_back(id);u::widget(tree,id,{u::WidgetKind::TextField,std::to_string(i),true,false});
    }
    u::layout(tree,200,160);
    const auto retained=order[0];u::set_value(tree,retained,"edited");u::set_focus(tree,retained,false);
    std::mt19937 gen(81);
    for(int iter=0;iter<300;++iter){
        const auto from=gen()%order.size(),to=gen()%(order.size()+1);
        const auto id=order[from],before=to==order.size()?u::no_node:order[to];
        const bool changed=before!=id&&from+1!=to;
        ASSERT_EQ(u::reorder(tree,id,before),changed);
        if(changed){
            order.erase(order.begin()+from);auto where=before==u::no_node?order.end():std::find(order.begin(),order.end(),before);
            order.insert(where,id);ASSERT_TRUE(u::layout(tree,200,160));
        }
        for(auto child:order){
            auto r=u::rect(tree,child);
            ASSERT_EQ(u::hit(tree,r.x+r.width/2,r.y+r.height/2),child);
        }
        EXPECT_EQ(u::value(tree,retained),"edited");EXPECT_EQ(u::focused(tree),retained);
    }
    auto before=u::rect(tree,order.front());
    EXPECT_THROW(u::reorder(tree,0,order[1]),std::runtime_error);
    EXPECT_THROW(u::reorder(tree,order[1],0),std::runtime_error);
    EXPECT_EQ(u::rect(tree,order.front()),before);EXPECT_FALSE(u::layout(tree,200,160));
}
TEST(GraphicsTest, CustomTabOrderWrapsSkipsDisabledAndHiddenAndRevealsScrollTargets) {
    namespace u=gfx::ui;
    auto tree=u::create({u::Direction::Column,0,0,0,0,0});
    struct Guard{u::TreeHandle t;~Guard(){u::close(t);}} guard{tree};
    u::scrollable(tree,0,true);
    const auto a=u::add(tree,0,{u::Direction::Leaf,1,20,0,0,0});
    const auto b=u::add(tree,0,{u::Direction::Leaf,1,20,0,0,0});
    const auto c=u::add(tree,0,{u::Direction::Leaf,1,20,0,0,0});
    for(auto id:{a,b,c})u::widget(tree,id,{u::WidgetKind::Button,"item",true,false});
    u::layout(tree,64,20);u::focus_reveal(tree,true);
    ASSERT_TRUE(u::tab_order(tree,std::array{c,a,b}));EXPECT_FALSE(u::tab_order(tree,std::array{c,a,b}));
    EXPECT_TRUE(u::set_enabled(tree,a,false));EXPECT_EQ(u::dispatch(tree,{0,0,0,0,false},1,false).focus,c);
    EXPECT_EQ(u::scroll_info(tree,0).offset,40);EXPECT_EQ(u::dispatch(tree,{0,0,0,0,false},1,false).focus,b);
    EXPECT_EQ(u::dispatch(tree,{0,0,0,0,false},-1,false).focus,c);
    EXPECT_TRUE(u::set_enabled(tree,a,true));EXPECT_EQ(u::dispatch(tree,{0,0,0,0,false},1,false).focus,a);
    EXPECT_EQ(u::scroll_info(tree,0).offset,0);
    EXPECT_THROW(u::tab_order(tree,std::array{b,b}),std::runtime_error);
    EXPECT_TRUE(u::set_shown(tree,b,false));u::layout(tree,64,20);
    EXPECT_EQ(u::dispatch(tree,{0,0,0,0,false},1,false).focus,c);
    EXPECT_GE(u::stats(tree).tab_order_capacity_bytes,3*sizeof(u::NodeId));
    EXPECT_TRUE(u::tab_order(tree,{}));EXPECT_EQ(u::stats(tree).tab_order_capacity_bytes,0u);
    EXPECT_EQ(u::dispatch(tree,{0,0,0,0,false},1,false).focus,a);
    u::virtual_rows(tree,0,100,20);EXPECT_THROW(u::reorder(tree,a,c),std::runtime_error);
}

TEST(GraphicsTest, LayoutAlignmentPreservesCompactNodesAndWideGridHitTrackGeometry) {
    namespace u=gfx::ui;using A=u::Alignment;using D=u::Direction;
    static_assert(sizeof(u::Spec)==24);
    auto t=u::create({D::Row,0,0,0,5,3});
    auto a=u::add(t,0,{D::Leaf,20,10,1,0,0,0,A::Stretch,A::Center});
    auto b=u::add(t,0,{D::Leaf,20,15,1,0,0,0,A::Stretch,A::End});
    u::layout(t,100,60);auto x=u::rect(t,a),y=u::rect(t,b);
    EXPECT_EQ(x.y,25);EXPECT_EQ(x.height,10);EXPECT_EQ(y.y,40);EXPECT_EQ(y.height,15);
    EXPECT_EQ(u::hit(t,x.x+1,x.y-1),0u);EXPECT_EQ(u::hit(t,x.x+1,x.y),a);
    EXPECT_TRUE(u::set_alignment(t,a,A::Stretch,A::Start));u::layout(t,100,60);EXPECT_EQ(u::rect(t,a).y,5);
    EXPECT_THROW(u::set_alignment(t,a,A::Stretch,static_cast<A>(7)),std::runtime_error);
    EXPECT_EQ(u::rect(t,a).y,5);u::close(t);
    t=u::create({D::Grid,0,0,0,3,2,7});
    std::vector<u::NodeId> ids;std::mt19937 rng(7);
    for(int i=0;i<63;++i)ids.push_back(u::add(t,0,{D::Leaf,1+int(rng()%18),1+int(rng()%12),0,0,0}));
    u::layout(t,220,170);const auto baseline=u::stats(t).hit_index_capacity_bytes;
    for(int iteration=0;iteration<15;++iteration){
        for(auto id:ids)u::set_alignment(t,id,static_cast<A>(rng()%4),static_cast<A>(rng()%4));
        const int w=10+rng()%220,h=10+rng()%170;u::layout(t,w,h);
        std::vector<u::Rect> bounds;for(auto id:ids)bounds.push_back(u::rect(t,id));
        for(int yy=0;yy<h;++yy)for(int xx=0;xx<w;++xx){
            u::NodeId expected=0;
            for(std::size_t i=0;i<bounds.size();++i){const auto r=bounds[i];if(xx>=r.x&&yy>=r.y&&xx<r.x+r.width&&yy<r.y+r.height){expected=ids[i];break;}}
            ASSERT_EQ(u::hit(t,xx,yy),expected)<<iteration<<":"<<xx<<","<<yy;
        }
    }
    EXPECT_GT(u::stats(t).hit_index_capacity_bytes,baseline);
    for(auto id:ids)u::set_alignment(t,id,A::Stretch,A::Stretch);
    u::layout(t,220,170);EXPECT_EQ(u::stats(t).hit_index_capacity_bytes,baseline);
    u::close(t);
}
TEST(GraphicsTest, CrossAlignmentSurvivesScrollingVirtualRowsAndOrderedReveal) {
    namespace u=gfx::ui;using A=u::Alignment;using D=u::Direction;
    auto t=u::create({D::Column,0,0,0,2,1});u::scrollable(t,0,true);
    auto a=u::add(t,0,{D::Leaf,12,10,0,0,0,0,A::End,A::Stretch});
    auto b=u::add(t,0,{D::Leaf,20,30,0,0,0,0,A::Center,A::Stretch});
    u::widget(t,a,{u::WidgetKind::Button,"a",true,false});u::widget(t,b,{u::WidgetKind::Button,"b",true,false});
    u::layout(t,80,20);EXPECT_EQ(u::rect(t,a).x,66);EXPECT_EQ(u::rect(t,a).width,12);
    u::focus_reveal(t,true);EXPECT_TRUE(u::set_focus(t,b,true));auto v=u::visible_rect(t,b);
    EXPECT_EQ(v.width,20);EXPECT_GT(v.height,0);
    u::virtual_rows(t,0,100,20);u::layout(t,80,22);EXPECT_EQ(u::rect(t,a).width,12);
    u::close(t);
}

TEST(GraphicsTest, BulkNumericUpdatesMatchSequentialDamageAndRejectInvalidBatches) {
    namespace u=gfx::ui;using D=u::Direction;using K=u::WidgetKind;
    auto a=u::create({D::Grid,0,0,0,2,1,8}),b=u::create({D::Grid,0,0,0,2,1,8});
    auto ca=gfx::canvas(240,160),cb=gfx::canvas(240,160);
    struct Guard{u::TreeHandle a,b;gfx::Handle ca,cb;~Guard(){u::close(a);u::close(b);gfx::close(ca);gfx::close(cb);}} guard{a,b,ca,cb};
    for(int i=0;i<64;++i){auto x=u::add(a,0,{D::Leaf,8,8}),y=u::add(b,0,{D::Leaf,8,8});ASSERT_EQ(x,y);auto k=i%2?K::Slider:K::Progress;u::widget(a,x,{k,"N"});u::widget(b,y,{k,"N"});}
    u::layout(a,240,160);u::layout(b,240,160);u::damage_repaint(a,true);u::damage_repaint(b,true);u::render(a,ca,true);u::render(b,cb,true);
    std::mt19937 rng(42);std::vector<u::NumberUpdate> updates;
    for(int frame=0;frame<30;frame++){
        updates.clear();std::size_t changed=0;
        for(int i=0;i<100;++i){u::NodeId id=1+rng()%64;int value=rng()%1001;updates.push_back({id,value});changed+=u::set_number(a,id,value);}
        ASSERT_EQ(u::set_numbers(b,updates),changed);ASSERT_EQ(u::render(a,ca),u::render(b,cb));
        for(int y=0;y<160;++y)for(int x=0;x<240;++x)ASSERT_EQ(gfx::get_pixel(ca,x,y),gfx::get_pixel(cb,x,y));
    }
    auto before=u::number(b,1);EXPECT_THROW(u::set_numbers(b,std::array<u::NumberUpdate,2>{{{1,(before+1)%1001},{99999,0}}}),std::runtime_error);EXPECT_EQ(u::number(b,1),before);
    EXPECT_THROW(u::set_numbers(b,std::array<u::NumberUpdate,2>{{{1,(before+1)%1001},{2,1001}}}),std::runtime_error);EXPECT_EQ(u::number(b,1),before);
    EXPECT_EQ(u::set_numbers(b,{}),0u);EXPECT_FALSE(u::render(b,cb));
    EXPECT_EQ(u::stats(a).widget_capacity_bytes,u::stats(b).widget_capacity_bytes);
}
TEST(GraphicsTest, BulkNumericUpdatesScriptMatchesSerializedVM){
    std::string src=R"RVN(
        let t=gfx_ui_create(["row",0,0,0,0,0]);let a=gfx_ui_add(t,0,["leaf",5,5,1,0,0]);let b=gfx_ui_add(t,0,["leaf",5,5,1,0,0]);
        gfx_ui_widget(t,a,["slider","A",true,false]);gfx_ui_widget(t,b,["progress","B",true,false]);
        println(gfx_ui_set_numbers(t,[[a,100],[b,300],[a,200]]));println(gfx_ui_number(t,a),gfx_ui_number(t,b));
        println(gfx_ui_set_numbers(t,[[a,200],[b,300]]));gfx_ui_close(t);
    )RVN";
    Lexer lexer(src);Parser parser(lexer.tokenize());auto statements=parser.parse();ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;{Interpreter interp(ast);interp.interpret(statements);}Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(ast.str(),"3\n200 300\n0\n");EXPECT_EQ(out.str(),ast.str());
}

TEST(GraphicsTest, RetainedMeshPickingPerspectiveOrthographicNearestAndUV){
    auto c=gfx::canvas(640,480);auto m=gfx::create_mesh3({{-1,-1,2},{1,-1,2},{0,1,2},{-1,-1,0},{1,-1,0},{0,1,0}},{{{0,1,2},{20,30,40}},{{3,4,5},{60,70,80}},{{3,4,5},{90,100,110}}});
    const gfx::Vec3 one{1,1,1},zero{0,0,0};auto revision=gfx::canvas_revision(c);
    auto hit=gfx::pick_mesh3(c,m,{320,240},one,zero,zero);ASSERT_TRUE(hit);EXPECT_EQ(hit->face,1u);EXPECT_NEAR(hit->depth,5,1e-10);EXPECT_NEAR(hit->position.z,0,1e-10);EXPECT_NEAR(hit->barycentric.x,.25,1e-10);EXPECT_NEAR(hit->barycentric.y,.25,1e-10);EXPECT_NEAR(hit->barycentric.z,.5,1e-10);EXPECT_FALSE(hit->uv);
    EXPECT_EQ(gfx::canvas_revision(c),revision);EXPECT_FALSE(gfx::depth_at(c,320,240));EXPECT_FALSE(gfx::pick_mesh3(c,m,{0,0},one,zero,zero));EXPECT_FALSE(gfx::pick_mesh3(c,m,{-1,240},one,zero,zero));EXPECT_FALSE(gfx::pick_mesh3(c,m,{320,240},zero,zero,zero));
    gfx::set_camera(c,{{0,0,-5},{0,0,0},{0,1,0},60,5.1,9,4});hit=gfx::pick_mesh3(c,m,{320,240},one,zero,zero);ASSERT_TRUE(hit);EXPECT_EQ(hit->face,0u);EXPECT_NEAR(hit->depth,7,1e-10);gfx::close_mesh3(m);
    const std::vector<gfx::Vec3> vertices{{-1,-1,0},{1,-1,0},{0,1,0}};
    auto textured=gfx::create_textured_mesh3(vertices,{{0,0},{1,0},{.5,1}},{{{0,1,2},{0,1,2},{255,255,255}}});
    const gfx::Vec3 scales{1.3,.8,2},angles{.3,-.4,.2},translation{.2,-.1,.5};auto v=gfx::transform3(vertices,scales,angles,translation);
    for(int mode=0;mode<2;++mode){
        gfx::set_camera(c,{{.2,-.3,-6},{0,0,0},{0,1,0},60,.05,50,mode?6.:0.});
        for(int i=1;i<20;++i){double b=i/40.,d=(1-b)/3,f=1-b-d;gfx::Vec3 expected{b*v[0].x+d*v[1].x+f*v[2].x,b*v[0].y+d*v[1].y+f*v[2].y,b*v[0].z+d*v[1].z+f*v[2].z};auto screen=gfx::project3(c,expected);ASSERT_TRUE(screen);auto h=gfx::pick_mesh3(c,textured,{screen->x,screen->y},scales,angles,translation);ASSERT_TRUE(h&&h->uv);EXPECT_NEAR(h->depth,screen->z,1e-8);EXPECT_NEAR(h->position.x,expected.x,1e-8);EXPECT_NEAR(h->position.y,expected.y,1e-8);EXPECT_NEAR(h->position.z,expected.z,1e-8);EXPECT_NEAR(h->barycentric.x,b,1e-8);EXPECT_NEAR(h->barycentric.y,d,1e-8);EXPECT_NEAR(h->uv->x,d+.5*f,1e-8);EXPECT_NEAR(h->uv->y,f,1e-8);}
    }
    EXPECT_THROW(gfx::pick_mesh3(c,textured,{std::numeric_limits<double>::quiet_NaN(),0},one,zero,zero),std::runtime_error);gfx::close_mesh3(textured);gfx::close(c);
}
TEST(GraphicsTest, RetainedMeshPickingScriptMatchesSerializedVM){
    std::string src=R"RVN(
        let c=gfx_canvas(640,480);let m=gfx_mesh3_create([[-1,-1,0],[1,-1,0],[0,1,0]],[[0,1,2,50,60,70]]);
        let h=gfx_mesh3_pick(c,m,[320,240],[1,1,1],[0,0,0],[0,0,0]);println(h.face,h.depth,h.position,h.uv==nil);
        println(gfx_mesh3_pick(c,m,[0,0],[1,1,1],[0,0,0],[0,0,0])==nil);gfx_mesh3_close(m);gfx_close(c);
    )RVN";
    Lexer l(src);Parser p(l.tokenize());auto statements=p.parse();ASSERT_FALSE(p.has_error());std::ostringstream ast;{Interpreter i(ast);i.interpret(statements);}Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));std::ostringstream vmout;VM vm(vmout);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(ast.str(),"0 5 [0, 0, 0] true\ntrue\n");EXPECT_EQ(ast.str(),vmout.str());
}

TEST(GraphicsTest, DenseRetainedMeshBoundsRejectOffscreenDrawsAndPicksWithoutScratch){
    const auto initial=gfx::mesh_resources();std::vector<gfx::Vec3> v;std::vector<gfx::Vec2> uv;std::vector<gfx::MeshFace> f;std::vector<gfx::TexturedMeshFace> tf;
    for(int y=0;y<9;y++)for(int x=0;x<9;x++){v.push_back({(x-4)/4.,(y-4)/4.,0});uv.push_back({x/8.,y/8.});}
    for(int y=0;y<8;y++)for(int x=0;x<8;x++){std::size_t i=y*9+x;for(auto idx:{std::array<std::size_t,3>{i,i+1,i+9},std::array<std::size_t,3>{i+1,i+10,i+9}}){f.push_back({idx,{100,200,150}});tf.push_back({idx,idx,{255,255,255}});}}
    auto mesh=gfx::create_mesh3(v,f),textured=gfx::create_textured_mesh3(v,uv,tf),a=gfx::canvas(96,72),b=gfx::canvas(96,72),tex=gfx::canvas(4,4);
    gfx::clear(a,{12,16,22});gfx::clear(tex,{70,90,120});const gfx::Vec3 one{1,1,1},zero{0,0,0};
    auto rev=gfx::canvas_revision(a);gfx::draw_mesh3(a,mesh,one,zero,{100,0,0});gfx::draw_textured_mesh3(a,tex,textured,one,zero,{100,0,0});
    EXPECT_NE(gfx::canvas_revision(a),rev);EXPECT_EQ(gfx::mesh_resources().scratch_bytes,initial.scratch_bytes);
    EXPECT_FALSE(gfx::pick_mesh3(a,mesh,{48,36},one,zero,{100,0,0}));EXPECT_FALSE(gfx::pick_mesh3(a,textured,{48,36},one,zero,{100,0,0}));EXPECT_EQ(gfx::mesh_resources().scratch_bytes,initial.scratch_bytes);
    rev=gfx::canvas_revision(a);EXPECT_THROW(gfx::draw_mesh3(a,mesh,{1e9,1,1},zero,{1e9,0,0}),std::runtime_error);EXPECT_EQ(gfx::canvas_revision(a),rev);
    for(double ortho:{0.,5.}){gfx::Camera cam{{.3,-.2,-6},{0,0,0},{0,1,0},60,.1,40,ortho};gfx::set_camera(a,cam);gfx::set_camera(b,cam);
        for(auto t:{gfx::Vec3{0,0,0},gfx::Vec3{50,0,0},gfx::Vec3{0,0,-50},gfx::Vec3{.5,.2,.3}}){gfx::clear(a,{12,16,22});gfx::clear(b,{12,16,22});gfx::Vec3 s{1.1,.9,.8},ang{.2,.4,.3};auto transformed=gfx::transform3(v,s,ang,t);
            gfx::draw_mesh3(a,mesh,s,ang,t);gfx::mesh3(b,transformed,f);for(int y=0;y<72;y++)for(int x=0;x<96;x++)ASSERT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y));
            gfx::clear(a,{12,16,22});gfx::clear(b,{12,16,22});gfx::draw_textured_mesh3(a,tex,textured,s,ang,t);gfx::textured_mesh3(b,tex,transformed,uv,tf);for(int y=0;y<72;y++)for(int x=0;x<96;x++)ASSERT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y));
        }
    }
    gfx::close_mesh3(mesh);gfx::close_mesh3(textured);gfx::close(a);gfx::close(b);gfx::close(tex);EXPECT_EQ(gfx::mesh_resources().storage_bytes,initial.storage_bytes);
}

TEST(GraphicsTest, RetainedDirectionalLightingMatchesImmediateWorldNormalsAndPreservesAlpha){
    auto a=gfx::canvas(100,80),b=gfx::canvas(100,80),tex=gfx::canvas(4,4);gfx::clear(tex,{180,150,120,200});
    std::vector<gfx::Vec3> v{{-1,-1,0},{1,-1,0},{0,1,.2}};std::vector<gfx::MeshFace> f{{{0,1,2},{160,100,50,180}}};std::vector<gfx::Vec2> uv{{0,0},{1,0},{.5,1}};std::vector<gfx::TexturedMeshFace> tf{{{0,1,2},{0,1,2},f[0].color}};
    auto m=gfx::create_mesh3(v,f),tm=gfx::create_textured_mesh3(v,uv,tf);const gfx::Vec3 light{1,2,3},zero{0,0,0},one{1,1,1};
    for(double span:{0.,5.}){gfx::Camera camera{{2,1,-5},{0,0,0},{0,1,0},60,.1,30,span};gfx::set_camera(a,camera);gfx::set_camera(b,camera);
        for(double sign:{1.,-1.}){gfx::Vec3 s{sign*1.1,.6,1.3},r{.3,-.4,.2},t{.1,-.2,.3};auto world=gfx::transform3(v,s,r,t);auto shaded=f;auto textured=tf;
            shaded[0].color=gfx::light3(world[0],world[1],world[2],light,.25,f[0].color);textured[0].tint=shaded[0].color;EXPECT_EQ(shaded[0].color.a,f[0].color.a);
            gfx::clear(a,{11,22,33});gfx::clear(b,{11,22,33});gfx::draw_mesh3_lit(a,m,s,r,t,light,.25);gfx::mesh3(b,world,shaded);for(int y=0;y<80;y++)for(int x=0;x<100;x++)ASSERT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y));
            gfx::clear(a,{11,22,33});gfx::clear(b,{11,22,33});gfx::draw_textured_mesh3_lit(a,tex,tm,s,r,t,light,.25);gfx::textured_mesh3(b,tex,world,uv,textured);for(int y=0;y<80;y++)for(int x=0;x<100;x++)ASSERT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y));
        }
    }
    auto rev=gfx::canvas_revision(a);EXPECT_THROW(gfx::draw_mesh3_lit(a,m,one,zero,zero,zero,.5),std::runtime_error);
    EXPECT_THROW(gfx::draw_textured_mesh3_lit(a,tex,tm,one,zero,zero,light,1.1),std::runtime_error);EXPECT_EQ(gfx::canvas_revision(a),rev);
    gfx::clear(a,{1,2,3});gfx::clear(b,{1,2,3});gfx::draw_mesh3_lit(a,m,one,zero,zero,light,1);gfx::draw_mesh3(b,m,one,zero,zero);for(int y=0;y<80;y++)for(int x=0;x<100;x++)ASSERT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y));
    gfx::close_mesh3(m);gfx::close_mesh3(tm);gfx::close(a);gfx::close(b);gfx::close(tex);
}
TEST(GraphicsTest, RetainedDirectionalLightingScriptMatchesSerializedVM){
    std::string src=R"RVN(
        let c=gfx_canvas(80,80);let m=gfx_mesh3_create([[-1,-1,0],[1,-1,0],[0,1,0]],[[0,1,2,200,100,60]]);
        gfx_mesh3_draw_lit(c,m,[1,1,1],[0,0,0],[0,0,0],[0,0,1],0.25);println(gfx_get_pixel(c,40,40));
        gfx_clear(c,0,0,0);gfx_mesh3_draw_lit(c,m,[1,1,1],[0,0,0],[0,0,0],[0,0,-1],0.25);println(gfx_get_pixel(c,40,40));
        gfx_mesh3_close(m);gfx_close(c);
    )RVN";
    Lexer l(src);Parser p(l.tokenize());auto statements=p.parse();ASSERT_FALSE(p.has_error());std::ostringstream ast;{Interpreter i(ast);i.interpret(statements);}Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));std::ostringstream vmout;VM vm(vmout);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(ast.str(),"[200, 100, 60]\n[50, 25, 15]\n");EXPECT_EQ(ast.str(),vmout.str());
}

TEST(GraphicsTest, RetainedTabStripExclusiveNavigationAndUnderlinePaint){
    namespace u=gfx::ui;auto t=u::create({u::Direction::Row,0,0,0,0,0}),c=gfx::canvas(120,40);
    auto a=u::add(t,0,{u::Direction::Leaf,0,0,1,0,0}),b=u::add(t,0,{u::Direction::Leaf,0,0,1,0,0}),d=u::add(t,0,{u::Direction::Leaf,0,0,1,0,0});
    u::widget(t,a,{u::WidgetKind::Tab,"A",true,true,gfx::UiTextAlign::Center});u::widget(t,b,{u::WidgetKind::Tab,"B",true,false,gfx::UiTextAlign::Center});u::widget(t,d,{u::WidgetKind::Tab,"C",true,false,gfx::UiTextAlign::Center});u::layout(t,120,40);
    ASSERT_TRUE(u::checked(t,a));EXPECT_FALSE(u::checked(t,b));u::render(t,c,true);gfx::Color accent{82,201,211};EXPECT_EQ(gfx::get_pixel(c,20,39),accent);EXPECT_NE(gfx::get_pixel(c,60,39),accent);
    ASSERT_TRUE(u::set_focus(t,a,false));gfx::UiInputEvent right{gfx::UiAction::Right,0,0,{}};auto event=u::dispatch_events(t,0,0,std::span<const gfx::UiInputEvent>(&right,1));ASSERT_EQ(event.focus,b);ASSERT_EQ(event.activations.size(),1u);EXPECT_EQ(event.activations[0].id,b);EXPECT_TRUE(event.activations[0].checked);
    EXPECT_FALSE(u::checked(t,a));EXPECT_TRUE(u::checked(t,b));u::render(t,c,false);EXPECT_EQ(gfx::get_pixel(c,60,38),accent);EXPECT_NE(gfx::get_pixel(c,20,38),accent);
    u::set_enabled(t,d,false);event=u::dispatch_events(t,0,0,std::span<const gfx::UiInputEvent>(&right,1));EXPECT_EQ(event.focus,a);EXPECT_TRUE(u::checked(t,a));
    u::widget(t,d,{u::WidgetKind::Radio,"Radio",true,true});EXPECT_FALSE(u::checked(t,a));EXPECT_TRUE(u::checked(t,d));EXPECT_EQ(u::stats(t).radio_groups,1u);u::set_checked(t,b,true);EXPECT_FALSE(u::checked(t,d));EXPECT_TRUE(u::checked(t,b));u::close(t);gfx::close(c);
}
TEST(GraphicsTest, RetainedTabStripScriptMatchesSerializedVM){
    std::string src=R"RVN(
        let t=gfx_ui_create(["row",0,0,0,0,0]);let a=gfx_ui_add(t,0,["leaf",0,0,1,0,0]);let b=gfx_ui_add(t,0,["leaf",0,0,1,0,0]);
        gfx_ui_widget(t,a,["tab","A",true,true,"center"]);gfx_ui_widget(t,b,["tab","B",true,false,"center"]);gfx_ui_layout(t,100,40);
        println(gfx_ui_checked(t,a),gfx_ui_checked(t,b));gfx_ui_set_focus(t,a,false);let e=gfx_ui_dispatch_events(t,{"mouse_x":0,"mouse_y":0,"ui_events":[[4,0,0,""]]});println(e.focus,e.activations[0][0],gfx_ui_checked(t,b));gfx_ui_close(t);
    )RVN";
    Lexer l(src);Parser p(l.tokenize());auto statements=p.parse();ASSERT_FALSE(p.has_error());std::ostringstream ast;{Interpreter i(ast);i.interpret(statements);}Chunk c;Compiler compiler(c);ASSERT_TRUE(compiler.compile(statements));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(c,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(ast.str(),"true false\n2 2 true\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, Retained4DProjectedLightingMatchesImmediateClippedReference){
    auto a=gfx::canvas(100,80),b=gfx::canvas(100,80);
    std::vector<gfx::Vec4> v{{-1,-1,0,0},{1,-1,0,0},{0,1,.2,0}};std::vector<gfx::MeshFace> f{{{0,1,2},{160,100,50,180}},{{0,1,2},{160,100,50,180}},{{0,1,2},{160,100,50,180}}};auto m=gfx::create_mesh4(v,f);
    const gfx::Vec4 s{-.8,1.2,.7,.9},t{.1,-.2,.3,0},one{1,1,1,1},zero{0,0,0,0};const gfx::Vec3 light{1,2,3};std::array<double,6> angles{.2,-.3,.4,.1,.2,-.3};
    for(double span:{0.,6.}){gfx::Camera camera{{2,1,-6},{0,0,0},{0,1,0},60,.1,50,span};gfx::set_camera(a,camera);gfx::set_camera(b,camera);const auto world=gfx::transform4(v,s,angles,t);std::vector<gfx::Vec3> projected;for(auto p:world){auto q=gfx::project4(p,4.);ASSERT_TRUE(q);projected.push_back(*q);}auto shaded=f;for(auto& face:shaded){auto ids=face.indices;face.color=gfx::light3(projected[ids[0]],projected[ids[1]],projected[ids[2]],light,.25,face.color);}
        gfx::clear(a,{10,20,30});gfx::clear(b,{10,20,30});gfx::draw_mesh4_lit(a,m,s,angles,t,4,light,.25);gfx::mesh3(b,projected,shaded);for(int y=0;y<80;y++)for(int x=0;x<100;x++)ASSERT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y));
        gfx::clear(a,{10,20,30});gfx::clear(b,{10,20,30});gfx::draw_mesh4_lit(a,m,s,angles,t,4,light,1);gfx::draw_mesh4(b,m,s,angles,t,4);for(int y=0;y<80;y++)for(int x=0;x<100;x++)ASSERT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y));
    }
    auto rev=gfx::canvas_revision(a);EXPECT_THROW(gfx::draw_mesh4_lit(a,m,one,{},zero,4,{0,0,0},.25),std::runtime_error);EXPECT_EQ(gfx::canvas_revision(a),rev);
    gfx::close_mesh4(m);gfx::close(a);gfx::close(b);
}
TEST(GraphicsTest, Retained4DProjectedLightingScriptMatchesSerializedVM){
    std::string src=R"RVN(
        let c=gfx_canvas(80,80);let m=gfx_mesh4_create([[-1,-1,0,0],[1,-1,0,0],[0,1,0,0]],[[0,1,2,200,100,60]]);
        gfx_mesh4_draw_lit(c,m,[1,1,1,1],[0,0,0,0,0,0],[0,0,0,0],4,[0,0,1],0.25);println(gfx_get_pixel(c,40,40));
        gfx_clear(c,0,0,0);gfx_mesh4_draw_lit(c,m,[1,1,1,1],[0,0,0,0,0,0],[0,0,0,0],4,[0,0,-1],0.25);println(gfx_get_pixel(c,40,40));gfx_mesh4_close(m);gfx_close(c);
    )RVN";
    Lexer l(src);Parser p(l.tokenize());auto statements=p.parse();ASSERT_FALSE(p.has_error());std::ostringstream ast;{Interpreter i(ast);i.interpret(statements);}Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));std::ostringstream vmout;VM vm(vmout);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(ast.str(),"[200, 100, 60]\n[50, 25, 15]\n");EXPECT_EQ(ast.str(),vmout.str());
}

TEST(GraphicsTest, RetainedMeshInstanceBatchMatchesOrderedRendering){
    auto a=gfx::canvas(96,72),b=gfx::canvas(96,72),tex=gfx::canvas(4,4);
    gfx::clear(tex,{180,130,90,200});gfx::pixel(tex,0,0,{20,30,240,128});
    std::vector<gfx::Vec3> v{{-1,-1,0},{1,-1,0},{0,1,0}};
    auto mesh=gfx::create_mesh3(v,{{{0,1,2},{170,100,50,220}}});
    auto textured=gfx::create_textured_mesh3(v,{{0,0},{1,0},{.5,1}},{{{0,1,2},{0,1,2},{255,255,255}}});
    std::vector<gfx::MeshInstance3> instances{{{1,1,1},{0,.2,0},{-.5,0,0}},{{-1,.6,1},{.1,0,.1},{.3,0,.2}},{{1,1,1},{0,0,0},{100,0,0}}};
    for(double span:{0.,5.}){
        gfx::Camera cam{{0,0,-5},{0,0,0},{0,1,0},60,.1,50,span};gfx::set_camera(a,cam);gfx::set_camera(b,cam);
        for(bool texture:{false,true}){
            gfx::clear(a,{10,20,30});gfx::clear(b,{10,20,30});auto rev=gfx::canvas_revision(a);
            if(texture)gfx::draw_textured_mesh3_batch(a,tex,textured,instances);else gfx::draw_mesh3_batch(a,mesh,instances);
            EXPECT_EQ(gfx::canvas_revision(a),rev+1);
            for(const auto i:instances){if(texture)gfx::draw_textured_mesh3(b,tex,textured,i.scale,i.radians,i.translation);else gfx::draw_mesh3(b,mesh,i.scale,i.radians,i.translation);}
            for(int y=0;y<72;y++)for(int x=0;x<96;x++){ASSERT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y));ASSERT_EQ(gfx::depth_at(a,x,y),gfx::depth_at(b,x,y));}
        }
    }
    auto rev=gfx::canvas_revision(a);gfx::draw_mesh3_batch(a,mesh,{});EXPECT_EQ(gfx::canvas_revision(a),rev);
    instances.push_back({{1e9,1,1},{},{1e9,0,0}});EXPECT_THROW(gfx::draw_mesh3_batch(a,mesh,instances),std::runtime_error);EXPECT_EQ(gfx::canvas_revision(a),rev);
    std::vector<gfx::MeshInstance3> many(gfx::max_mesh_instances+1);EXPECT_THROW(gfx::draw_mesh3_batch(a,mesh,many),std::runtime_error);EXPECT_EQ(gfx::canvas_revision(a),rev);
    EXPECT_THROW(gfx::draw_textured_mesh3_batch(a,a,textured,{}),std::runtime_error);EXPECT_EQ(gfx::canvas_revision(a),rev);
    auto large=gfx::create_mesh3(std::vector<gfx::Vec3>(gfx::max_mesh_vertices),{});
    many.resize(gfx::max_mesh_instance_work/gfx::max_mesh_vertices+1);EXPECT_THROW(gfx::draw_mesh3_batch(a,large,many),std::runtime_error);EXPECT_EQ(gfx::canvas_revision(a),rev);gfx::close_mesh3(large);
    gfx::close_mesh3(mesh);gfx::close_mesh3(textured);gfx::close(tex);gfx::close(a);gfx::close(b);
}
TEST(GraphicsTest, RetainedMeshInstanceBatchScriptMatchesSerializedVM){
    std::string src=R"RVN(
        let c=gfx_canvas(80,80);let v=[[-1,-1,0],[1,-1,0],[0,1,0]];let m=gfx_mesh3_create(v,[[0,1,2,200,100,60]]);
        let instances=[[[1,1,1],[0,0,0],[100,0,0]],[[1,1,1],[0,0,0],[0,0,0]]];gfx_mesh3_draw_batch(c,m,instances);println(gfx_get_pixel(c,40,40));
        let t=gfx_canvas(2,2);gfx_clear(t,90,150,220);let mt=gfx_mesh_tex3_create(v,[[0,0],[1,0],[0.5,1]],[[0,1,2,0,1,2,255,255,255]]);
        gfx_clear(c,0,0,0);gfx_mesh_tex3_draw_batch(c,t,mt,instances);println(gfx_get_pixel(c,40,40));gfx_mesh3_close(m);gfx_mesh3_close(mt);gfx_close(t);gfx_close(c);
    )RVN";
    Lexer l(src);Parser p(l.tokenize());auto statements=p.parse();ASSERT_FALSE(p.has_error());std::ostringstream ast;{Interpreter i(ast);i.interpret(statements);}Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(ast.str(),"[200, 100, 60]\n[90, 150, 220]\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, DisclosureWidgetIndependentToggleAndRetainedContent){
    namespace u=gfx::ui;auto t=u::create({u::Direction::Column,0,0,0,0,4}),c=gfx::canvas(160,128);
    auto header=u::add(t,0,{u::Direction::Leaf,0,34,0,0,0}),body=u::add(t,0,{u::Direction::Column,0,0,0,8,4}),field=u::add(t,body,{u::Direction::Leaf,0,28,0,0,0}),other=u::add(t,0,{u::Direction::Leaf,0,34,0,0,0});
    u::widget(t,header,{u::WidgetKind::Disclosure,"Details",true,false});u::widget(t,body,{u::WidgetKind::Panel,"",true,false});u::widget(t,field,{u::WidgetKind::TextField,"Saved value",true,false});u::widget(t,other,{u::WidgetKind::Disclosure,"Other",true,true});
    u::set_shown(t,body,false);u::layout(t,160,128);EXPECT_FALSE(u::checked(t,header));EXPECT_TRUE(u::checked(t,other));EXPECT_EQ(u::rect(t,body).height,0);
    ASSERT_TRUE(u::set_focus(t,header,false));u::render(t,c,true);gfx::Color accent{82,201,211};EXPECT_EQ(gfx::get_pixel(c,7,12),accent);EXPECT_NE(gfx::get_pixel(c,13,14),accent);
    gfx::UiInputEvent activate{gfx::UiAction::Activate};auto event=u::dispatch_events(t,0,0,std::span<const gfx::UiInputEvent>(&activate,1));ASSERT_EQ(event.activations.size(),1u);EXPECT_EQ(event.activations[0].id,header);EXPECT_TRUE(event.activations[0].checked);EXPECT_TRUE(u::checked(t,other));
    ASSERT_TRUE(u::set_shown(t,body,true));u::layout(t,160,128);u::render(t,c,false);EXPECT_EQ(gfx::get_pixel(c,5,14),accent);EXPECT_NE(gfx::get_pixel(c,5,12),accent);
    ASSERT_TRUE(u::set_focus(t,field,false));ASSERT_TRUE(u::set_value(t,field,"Edited"));ASSERT_TRUE(u::set_checked(t,header,false));ASSERT_TRUE(u::set_shown(t,body,false));u::layout(t,160,128);EXPECT_NE(u::focused(t),field);EXPECT_EQ(u::value(t,field),"Edited");
    u::set_enabled(t,header,false);EXPECT_FALSE(u::set_focus(t,header,false));u::set_enabled(t,header,true);ASSERT_TRUE(u::set_focus(t,header,false));
    gfx::UiInputEvent twice[]{activate,activate};event=u::dispatch_events(t,0,0,twice);ASSERT_EQ(event.activations.size(),2u);EXPECT_TRUE(event.activations[0].checked);EXPECT_FALSE(event.activations[1].checked);EXPECT_FALSE(u::checked(t,header));EXPECT_TRUE(u::checked(t,other));EXPECT_EQ(u::stats(t).radio_groups,0u);
    u::close(t);gfx::close(c);
}
TEST(GraphicsTest, DisclosureWidgetScriptMatchesSerializedVM){
    std::string src=R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,4]);let a=gfx_ui_add(t,0,["leaf",0,34,0,0,0]);let b=gfx_ui_add(t,0,["leaf",0,34,0,0,0]);
        gfx_ui_widget(t,a,["disclosure","Details",true,false]);gfx_ui_widget(t,b,["disclosure","Other",true,true]);gfx_ui_layout(t,120,80);
        gfx_ui_set_focus(t,a,false);let e=gfx_ui_dispatch_events(t,{"mouse_x":0,"mouse_y":0,"ui_events":[[10,0,0,""],[10,0,0,""]]});
        println(len(e.activations),e.activations[0][1],e.activations[1][1],gfx_ui_checked(t,a),gfx_ui_checked(t,b));gfx_ui_close(t);
    )RVN";
    Lexer l(src);Parser p(l.tokenize());auto statements=p.parse();ASSERT_FALSE(p.has_error());std::ostringstream ast;{Interpreter i(ast);i.interpret(statements);}Chunk c;Compiler compiler(c);ASSERT_TRUE(compiler.compile(statements));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(c,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(ast.str(),"2 true false false true\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, Retained4DMeshBatchPreservesOrderedProjectionAndDepth){
    auto a=gfx::canvas(96,72),b=gfx::canvas(96,72);
    auto m=gfx::create_mesh4({{-1,-1,0,0},{1,-1,0,1},{0,1,0,0}},{{{0,1,2},{190,100,60}}});
    std::vector<gfx::MeshInstance4> instances{{{1,1,1,1},{.2,0,.3,0,0,0},{-.4,0,0,0}},{{-.7,.7,1,1},{.1,0,0,0,.3,0},{.3,0,0,1.35}}};
    for(double span:{0.,5.}){
        gfx::Camera cam{{0,0,-5},{0,0,0},{0,1,0},60,.1,50,span};gfx::set_camera(a,cam);gfx::set_camera(b,cam);gfx::clear(a,{10,20,30});gfx::clear(b,{10,20,30});auto rev=gfx::canvas_revision(a);
        gfx::draw_mesh4_batch(a,m,instances,2);EXPECT_EQ(gfx::canvas_revision(a),rev+1);
        for(const auto& i:instances)gfx::draw_mesh4(b,m,i.scale,i.radians,i.translation,2);
        for(int y=0;y<72;y++)for(int x=0;x<96;x++){ASSERT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y));ASSERT_EQ(gfx::depth_at(a,x,y),gfx::depth_at(b,x,y));}
    }
    auto rev=gfx::canvas_revision(a);gfx::draw_mesh4_batch(a,m,{},2);EXPECT_EQ(gfx::canvas_revision(a),rev);
    instances.push_back({{1e9,1,1,1},{},{1e9,0,0,0}});EXPECT_THROW(gfx::draw_mesh4_batch(a,m,instances,2),std::runtime_error);EXPECT_EQ(gfx::canvas_revision(a),rev);
    EXPECT_THROW(gfx::draw_mesh4_batch(a,m,{},0),std::runtime_error);EXPECT_EQ(gfx::canvas_revision(a),rev);gfx::close_mesh4(m);gfx::close(a);gfx::close(b);
}
TEST(GraphicsTest, Retained4DMeshBatchScriptMatchesSerializedVM){
    std::string src=R"RVN(
        let c=gfx_canvas(80,80);let m=gfx_mesh4_create([[-1,-1,0,0],[1,-1,0,0],[0,1,0,0]],[[0,1,2,200,100,60]]);
        let instances=[[[1,1,1,1],[0,0,0,0,0,0],[100,0,0,0]],[[1,1,1,1],[0,0,0,0,0,0],[0,0,0,0]]];
        gfx_mesh4_draw_batch(c,m,instances,4);println(gfx_get_pixel(c,40,40));gfx_mesh4_close(m);gfx_close(c);
    )RVN";
    Lexer l(src);Parser p(l.tokenize());auto st=p.parse();ASSERT_FALSE(p.has_error());std::ostringstream ast;{Interpreter i(ast);i.interpret(st);}Chunk c;Compiler compiler(c);ASSERT_TRUE(compiler.compile(st));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(c,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(ast.str(),"[200, 100, 60]\n");EXPECT_EQ(ast.str(),out.str());
}


TEST(GraphicsTest, GeometryInputSnapshotsConcurrentVectorsAndRejectsMalformedBatches){
    std::ostringstream output;Interpreter interp(output);
    auto call=[&](const char* name,const std::vector<Value>& args){
        return interp.globals()->get(Token{TokenType::Identifier,name,1,1}).as_callable()->call(interp,args);
    };
    auto vec=[](std::initializer_list<Value> a){return Value(std::make_shared<std::vector<Value>>(a));};
    auto point=vec({1,1,1}),points=vec({point}),one=vec({1,1,1}),zero=vec({0,0,0});
    const auto point_data=point.as_array(),point_list=points.as_array();
    std::atomic<bool> go{false},stop{false};
    std::jthread writer([&](std::stop_token token){
        while(!go.load(std::memory_order_acquire)&&!token.stop_requested())std::this_thread::yield();
        int n=1;while(!stop.load(std::memory_order_acquire)&&!token.stop_requested()){
            {std::lock_guard lock(raven::concurrency::ContainerLock::get_mutex(point_data.get()));
             n=n==1?2:1;for(auto& v:*point_data)v=Value(n);}
            {std::lock_guard lock(raven::concurrency::ContainerLock::get_mutex(point_list.get()));
             point_list->push_back(point);point_list->pop_back();}
        }
    });
    go.store(true,std::memory_order_release);
    bool valid=true;
    for(int i=0;i<3000;++i){
        auto result=call("gfx_transform3",{points,one,zero,zero}).as_array();
        if(result->size()!=1){valid=false;break;}
        auto xyz=(*result)[0].as_array();double x=(*xyz)[0].as_number();
        if((x!=1&&x!=2)||(*xyz)[1].as_number()!=x||(*xyz)[2].as_number()!=x){valid=false;break;}
    }
    stop.store(true,std::memory_order_release);writer.join();EXPECT_TRUE(valid);
    auto c=gfx::canvas(8,8);
    auto m=gfx::create_mesh3({{-1,-1,0},{1,-1,0},{0,1,0}},{{{0,1,2},{200,100,60}}});
    const auto cv=Value(static_cast<double>(c)),mv=Value(static_cast<double>(m));
    const auto good=vec({one,zero,zero});
    auto self=vec({});self.as_array()->push_back(self);
    auto broken=vec({good,self});
    const auto revision=gfx::canvas_revision(c);
    EXPECT_THROW(call("gfx_mesh3_draw_batch",{cv,mv,broken}),std::runtime_error);
    EXPECT_EQ(gfx::canvas_revision(c),revision);
    self.as_array()->clear();
    auto huge=Value(std::make_shared<std::vector<Value>>(gfx::max_mesh_instances+1,good));
    EXPECT_THROW(call("gfx_mesh3_draw_batch",{cv,mv,huge}),std::runtime_error);
    EXPECT_EQ(gfx::canvas_revision(c),revision);
    EXPECT_THROW(call("gfx_transform3",{Value(ArrayPtr{}),one,zero,zero}),std::runtime_error);
    EXPECT_NO_THROW(call("gfx_mesh3_draw_batch",{cv,mv,vec({good})}));
    EXPECT_EQ(gfx::canvas_revision(c),revision+1);
    gfx::close_mesh3(m);gfx::close(c);
}


TEST(GraphicsTest, RetainedLitInstanceBatchesPreserveIndividualLightingAndDepth){
    auto a=gfx::canvas(96,72),b=gfx::canvas(96,72),tex=gfx::canvas(4,4);gfx::clear(tex,{175,140,100,190});gfx::pixel(tex,0,0,{25,60,230,115});
    std::vector<gfx::Vec3> v{{-1,-1,0},{1,-1,0},{0,1,0}};
    auto m=gfx::create_mesh3(v,{{{0,1,2},{170,110,80,220}}});
    auto tm=gfx::create_textured_mesh3(v,{{0,0},{1,0},{.5,1}},{{{0,1,2},{0,1,2},{255,255,255}}});
    auto m4=gfx::create_mesh4({{-1,-1,0,0},{1,-1,0,1},{0,1,0,0}},{{{0,1,2},{190,100,60}}});
    std::vector<gfx::MeshInstance3> ins{{{1,1,1},{.2,.3,0},{-.5,0,0}},{{-1,.7,1},{-.2,0,.5},{.5,0,.2}},{{1,1,1},{},{100,0,0}}};
    std::vector<gfx::MeshInstance4> i4{{{1,1,1,1},{.1,0,.3,0,0,0},{-.4,0,0,0}},{{-.7,.7,1,1},{-.2,0,0,0,.3,0},{.3,0,0,1.35}}};
    auto compare=[&]{for(int y=0;y<72;y++)for(int x=0;x<96;x++){ASSERT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y));ASSERT_EQ(gfx::depth_at(a,x,y),gfx::depth_at(b,x,y));}};
    const gfx::Vec3 light{.2,.3,1};
    for(double span:{0.,5.}){
        gfx::Camera cam{{0,0,-5},{0,0,0},{0,1,0},60,.1,50,span};gfx::set_camera(a,cam);gfx::set_camera(b,cam);
        for(double ambient:{.25,1.}){
            for(bool texture:{false,true}){
                gfx::clear(a,{10,20,30});gfx::clear(b,{10,20,30});auto revision=gfx::canvas_revision(a);
                if(texture)gfx::draw_textured_mesh3_batch_lit(a,tex,tm,ins,light,ambient);else gfx::draw_mesh3_batch_lit(a,m,ins,light,ambient);
                EXPECT_EQ(gfx::canvas_revision(a),revision+1);
                for(const auto& i:ins)if(texture)gfx::draw_textured_mesh3_lit(b,tex,tm,i.scale,i.radians,i.translation,light,ambient);else gfx::draw_mesh3_lit(b,m,i.scale,i.radians,i.translation,light,ambient);
                compare();
            }
            gfx::clear(a,{10,20,30});gfx::clear(b,{10,20,30});auto revision=gfx::canvas_revision(a);
            gfx::draw_mesh4_batch_lit(a,m4,i4,2,light,ambient);
            EXPECT_EQ(gfx::canvas_revision(a),revision+1);
            for(const auto& i:i4)gfx::draw_mesh4_lit(b,m4,i.scale,i.radians,i.translation,2,light,ambient);
            compare();
        }
    }
    const auto rev=gfx::canvas_revision(a);
    gfx::draw_mesh3_batch_lit(a,m,{},light,.2);gfx::draw_mesh4_batch_lit(a,m4,{},2,light,.2);
    EXPECT_EQ(gfx::canvas_revision(a),rev);
    EXPECT_THROW(gfx::draw_mesh3_batch_lit(a,m,{},gfx::Vec3{},.2),std::runtime_error);
    EXPECT_THROW(gfx::draw_mesh4_batch_lit(a,m4,{},2,light,-1),std::runtime_error);
    ins.push_back({{1e9,1,1},{},{1e9,0,0}});
    i4.push_back({{1e9,1,1,1},{},{1e9,0,0,0}});
    EXPECT_THROW(gfx::draw_mesh3_batch_lit(a,m,ins,light,.2),std::runtime_error);
    EXPECT_THROW(gfx::draw_textured_mesh3_batch_lit(a,tex,tm,ins,light,.2),std::runtime_error);
    EXPECT_THROW(gfx::draw_mesh4_batch_lit(a,m4,i4,2,light,.2),std::runtime_error);
    EXPECT_EQ(gfx::canvas_revision(a),rev);
    gfx::close_mesh3(m);gfx::close_mesh3(tm);gfx::close_mesh4(m4);gfx::close(tex);gfx::close(a);gfx::close(b);
}
TEST(GraphicsTest, RetainedLitInstanceBatchesScriptMatchesSerializedVM){
    std::string src=R"RVN(
        let c=gfx_canvas(80,80);let v=[[-1,-1,0],[1,-1,0],[0,1,0]];let m=gfx_mesh3_create(v,[[0,1,2,200,100,60]]);
        let i=[[[1,1,1],[0,0,0],[0,0,0]]];gfx_mesh3_draw_batch_lit(c,m,i,[0,0,-1],0.25);println(gfx_get_pixel(c,40,40));
        let t=gfx_canvas(2,2);gfx_clear(t,90,150,220);let mt=gfx_mesh_tex3_create(v,[[0,0],[1,0],[0.5,1]],[[0,1,2,0,1,2,255,255,255]]);
        gfx_clear(c,0,0,0);gfx_mesh_tex3_draw_batch_lit(c,t,mt,i,[0,0,1],1);println(gfx_get_pixel(c,40,40));
        let m4=gfx_mesh4_create([[-1,-1,0,0],[1,-1,0,0],[0,1,0,0]],[[0,1,2,200,100,60]]);
        let i4=[[[1,1,1,1],[0,0,0,0,0,0],[0,0,0,0]]];gfx_clear(c,0,0,0);gfx_mesh4_draw_batch_lit(c,m4,i4,4,[0,0,-1],0.25);println(gfx_get_pixel(c,40,40));
        gfx_mesh3_close(m);gfx_mesh3_close(mt);gfx_mesh4_close(m4);gfx_close(t);gfx_close(c);
    )RVN";
    Lexer l(src);Parser p(l.tokenize());auto statements=p.parse();ASSERT_FALSE(p.has_error());std::ostringstream ast;{Interpreter i(ast);i.interpret(statements);}Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(ast.str(),"[50, 25, 15]\n[90, 150, 220]\n[50, 25, 15]\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, GeometrySnapshotCallsRemainActiveForCollection){
    std::ostringstream output;Interpreter interp(output);
    for(const auto* name:{"gfx_transform3","gfx_transform4","gfx_mesh3_create","gfx_mesh4_create","gfx_mesh3_draw_batch","gfx_mesh4_draw_batch_lit","gfx_mesh_tex3_draw_batch_lit","gfx_mesh3_draw_wireframe","gfx_mesh3_draw_batch_wireframe","gfx_mesh4_draw_wireframe","gfx_mesh4_draw_batch_wireframe","gfx_ui_set_checks","gfx_ui_set_numbers"}){
        const auto fn=interp.globals()->get(Token{TokenType::Identifier,name,1,1}).as_callable();
        EXPECT_TRUE(fn->requires_active_mutator())<<name;
    }
    std::string src=R"RVN(
        let row=[1,2,3];let points=[row,row];let result=gfx_transform3(points,[1,1,1],[0,0,0],[1,1,1]);
        row=nil;points=nil;gc_collect();println(result);
        let c=gfx_canvas(32,32);let m=gfx_mesh4_create([[-1,-1,0,0],[1,-1,0,0],[0,1,0,0]],[[0,1,2,200,100,60]]);
        gfx_mesh4_draw_batch_lit(c,m,[[[1,1,1,1],[0,0,0,0,0,0],[0,0,0,0]]],4,[0,0,-1],0.25);
        gc_collect();println(gfx_get_pixel(c,16,16));gfx_mesh4_close(m);gfx_close(c);
    )RVN";
    Lexer l(src);Parser p(l.tokenize());auto st=p.parse();ASSERT_FALSE(p.has_error());std::ostringstream ast;{Interpreter i(ast);i.interpret(st);}Chunk ch;Compiler compiler(ch);ASSERT_TRUE(compiler.compile(st));std::ostringstream vmout;VM vm(vmout);ASSERT_EQ(vm.run(ch),InterpretResult::Ok);EXPECT_EQ(ast.str(),"[[2, 3, 4], [2, 3, 4]]\n[50, 25, 15]\n");EXPECT_EQ(ast.str(),vmout.str());
}

TEST(GraphicsTest, Dense4DCullingPreservesPixelsDepthValidationAndScratch){
    std::vector<gfx::Vec4> points;
    std::vector<gfx::MeshFace> faces;
    constexpr int n=12;
    for(int y=0;y<n;++y)for(int x=0;x<n;++x)
        points.push_back({(x-(n-1)*.5)*.18,(y-(n-1)*.5)*.18,.1*std::sin(x*.6+y),.5*std::cos(x*.2-y*.3)});
    for(int y=0;y<n-1;++y)for(int x=0;x<n-1;++x){
        const auto a=std::size_t(y*n+x),b=a+1,c=a+n,d=c+1;
        const gfx::Color color{std::uint8_t(65+x*8),std::uint8_t(80+y*7),170};
        faces.push_back({{a,b,d},color});faces.push_back({{a,d,c},color});
    }
    const auto before=gfx::mesh_resources();auto mesh=gfx::create_mesh4(points,faces);
    auto a=gfx::canvas(72,60),b=gfx::canvas(72,60);
    const gfx::Vec4 one{1,1,1,1};
    auto revision=gfx::canvas_revision(a);
    gfx::draw_mesh4(a,mesh,one,{},{100,0,0,0},4);
    gfx::draw_mesh4_lit(a,mesh,one,{},{0,0,0,100},4,{0,0,1},.25);
    std::vector<gfx::MeshInstance4> hidden{{one,{},{100,0,0,0}},{one,{},{0,0,0,100}}};
    gfx::draw_mesh4_batch(a,mesh,hidden,4);
    gfx::draw_mesh4_batch_lit(a,mesh,hidden,4,{0,0,1},.25);
    EXPECT_EQ(gfx::mesh_resources().scratch_bytes,before.scratch_bytes);
    EXPECT_EQ(gfx::canvas_revision(a),revision+4);
    hidden.push_back({{1e9,1,1,1},{},{1e9,0,0,0}});
    revision=gfx::canvas_revision(a);
    EXPECT_THROW(gfx::draw_mesh4_batch(a,mesh,hidden,4),std::runtime_error);
    EXPECT_EQ(gfx::canvas_revision(a),revision);
    EXPECT_EQ(gfx::mesh_resources().scratch_bytes,before.scratch_bytes);
    const std::array<gfx::Vec4,6> shifts{{{100,0,0,0},{0,0,0,100},{0,0,0,0},{0,0,0,1.45},{-4,0,0,0},{0,0,-10,0}}};
    for(double span:{0.,4.}){
        const gfx::Camera camera{{.3,1,-5},{0,0,0},{0,1,0},56,.05,55,span};gfx::set_camera(a,camera);gfx::set_camera(b,camera);
        for(double distance:{1.5,4.})for(auto shift:shifts){
            const gfx::Vec4 scale{-.8,1.2,1,.9};const std::array<double,6> angles{.1,.2,-.2,.3,-.1,.15};
            gfx::clear(a,{1,2,3});gfx::clear(b,{1,2,3});gfx::draw_mesh4(a,mesh,scale,angles,shift,distance);
            gfx::mesh4(b,gfx::transform4(points,scale,angles,shift),faces,distance);
            for(int y=0;y<60;y++)for(int x=0;x<72;x++){ASSERT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y));ASSERT_EQ(gfx::depth_at(a,x,y),gfx::depth_at(b,x,y));}
        }
    }
    gfx::close_mesh4(mesh);gfx::close(a);gfx::close(b);const auto after=gfx::mesh_resources();
    EXPECT_EQ(after.count,before.count);EXPECT_EQ(after.storage_bytes,before.storage_bytes);EXPECT_EQ(after.scratch_bytes,before.scratch_bytes);
}


TEST(GraphicsTest, SpinBoxUsesIntegerStepsButtonsLimitsAndRetainedDamage){
    namespace u=gfx::ui;
    auto t=u::create({u::Direction::Column,0,0,0,3,6});
    auto spin=u::add(t,0,{u::Direction::Leaf,0,48,0,0,0}),slider=u::add(t,0,{u::Direction::Leaf,0,32,0,0,0});
    u::widget(t,spin,{u::WidgetKind::SpinBox,"Lives",true,false,gfx::UiTextAlign::Center});
    u::widget(t,slider,{u::WidgetKind::Slider,"Previous slider",true,false});
    u::set_number(t,spin,50);u::set_number(t,slider,50);u::layout(t,180,100);
    auto a=gfx::canvas(180,100),b=gfx::canvas(180,100);u::damage_repaint(t,true);u::render(t,a,true);
    const auto r=u::rect(t,spin);const int y=r.y+r.height/2;
    auto click=[&](int x){gfx::UiInputEvent e{gfx::UiAction::Press,x,y};return u::dispatch_events(t,x,y,std::span<const gfx::UiInputEvent>(&e,1));};
    auto event=click(r.x+3);EXPECT_EQ(event.focus,spin);ASSERT_EQ(event.changes.size(),1u);EXPECT_EQ(event.changes[0].id,spin);EXPECT_EQ(u::number(t,spin),49);EXPECT_TRUE(event.activations.empty());
    event=click(r.x+r.width-3);EXPECT_EQ(event.changes.size(),1u);EXPECT_EQ(u::number(t,spin),50);
    EXPECT_TRUE(click(r.x+r.width/2).changes.empty());
    gfx::UiInputEvent keys[]={{gfx::UiAction::Right},{gfx::UiAction::RangePageIncrease},{gfx::UiAction::Left},{gfx::UiAction::RangeDecrease}};
    event=u::dispatch_events(t,0,0,keys);EXPECT_EQ(event.changes.size(),4u);EXPECT_EQ(u::number(t,spin),59);
    gfx::UiInputEvent ends[]={{gfx::UiAction::End},{gfx::UiAction::Right},{gfx::UiAction::RangeMinimum},{gfx::UiAction::Left}};
    event=u::dispatch_events(t,0,0,ends);EXPECT_EQ(event.changes.size(),2u);EXPECT_EQ(u::number(t,spin),0);EXPECT_TRUE(click(r.x+3).changes.empty());
    u::set_number(t,spin,1000);EXPECT_TRUE(click(r.x+r.width-3).changes.empty());u::set_enabled(t,spin,false);EXPECT_TRUE(click(r.x+3).changes.empty());EXPECT_EQ(u::number(t,spin),1000);
    u::set_enabled(t,spin,true);u::set_number(t,spin,123);u::set_focus(t,spin,false);
    EXPECT_TRUE(u::render(t,a,false));EXPECT_TRUE(u::render(t,b,true));
    for(int y2=0;y2<100;y2++)for(int x=0;x<180;x++)ASSERT_EQ(gfx::get_pixel(a,x,y2),gfx::get_pixel(b,x,y2));
    const u::NumberUpdate values[]={{spin,3},{slider,75},{spin,4}};EXPECT_EQ(u::set_numbers(t,values),3u);EXPECT_EQ(u::number(t,spin),4);
    gfx::UiInputEvent tab{gfx::UiAction::TabForward};event=u::dispatch_events(t,0,0,std::span<const gfx::UiInputEvent>(&tab,1));EXPECT_EQ(event.focus,slider);
    gfx::UiInputEvent right{gfx::UiAction::Right};u::dispatch_events(t,0,0,std::span<const gfx::UiInputEvent>(&right,1));EXPECT_EQ(u::number(t,slider),85);
    u::close(t);gfx::close(a);gfx::close(b);
}
TEST(GraphicsTest, SpinBoxScriptMatchesSerializedVM){
    std::string src=R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,0]);let n=gfx_ui_add(t,0,["leaf",0,56,0,0,0]);gfx_ui_widget(t,n,["spinbox","Lives",true,false]);gfx_ui_set_number(t,n,10);gfx_ui_layout(t,160,80);
        gfx_ui_set_focus(t,n,false);let e=gfx_ui_dispatch_events(t,{"mouse_x":0,"mouse_y":0,"ui_events":[[4,0,0,""],[30,0,0,""],[3,0,0,""]]});println(gfx_ui_number(t,n),len(e.changes));gfx_ui_close(t);
    )RVN";
    Lexer l(src);Parser p(l.tokenize());auto st=p.parse();ASSERT_FALSE(p.has_error());std::ostringstream ast;{Interpreter i(ast);i.interpret(st);}Chunk c;Compiler compiler(c);ASSERT_TRUE(compiler.compile(st));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(c,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(ast.str(),"20 3\n");EXPECT_EQ(ast.str(),out.str());
}


TEST(GraphicsTest, RetainedWireframesMatchExplicitOrderedEdgesAndDepth){
    auto a=gfx::canvas(96,72),b=gfx::canvas(96,72);
    const gfx::Color color{207,142,61};
    std::vector<gfx::Vec3> v{{-1,-1,0},{1,-1,0},{0,1,.3},{0,0,1}};
    std::vector<gfx::MeshFace> f{{{0,1,2},{1,2,3}},{{0,2,3},{1,2,3}}};
    auto m=gfx::create_mesh3(v,f);
    std::vector<gfx::Vec2> uv{{0,0},{1,0},{.5,1},{.5,.5}};
    std::vector<gfx::TexturedMeshFace> tf;for(auto face:f)tf.push_back({face.indices,face.indices,face.color});
    auto tm=gfx::create_textured_mesh3(v,uv,tf);
    std::vector<gfx::Vec4> v4;for(auto p:v)v4.push_back({p.x,p.y,p.z,p.x*.7+p.z*.4});
    auto m4=gfx::create_mesh4(v4,f);
    auto compare=[&]{for(int y=0;y<72;++y)for(int x=0;x<96;++x){ASSERT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y));ASSERT_EQ(gfx::depth_at(a,x,y),gfx::depth_at(b,x,y));}};
    gfx::MeshInstance3 i{{-1,.7,1},{.3,-.4,.2},{-.5,0,.2}},j{{.8,.8,1},{},{1,0,0}};
    gfx::MeshInstance4 i4{{-1,.8,1,1},{.3,-.4,.2,0,.1,.2},{-.5,0,.2,1}},j4{{.8,.8,1,1},{},{1,0,0,0}};
    auto immediate3=[&](const auto& inst){auto p=gfx::transform3(v,inst.scale,inst.radians,inst.translation);for(auto face:f){auto x=p[face.indices[0]],y=p[face.indices[1]],z=p[face.indices[2]];gfx::line3(b,x,y,color);gfx::line3(b,y,z,color);gfx::line3(b,z,x,color);}};
    auto immediate4=[&](const auto& inst,double d){auto p=gfx::transform4(v4,inst.scale,inst.radians,inst.translation);for(auto face:f){auto x=p[face.indices[0]],y=p[face.indices[1]],z=p[face.indices[2]];gfx::line4(b,x,y,d,color);gfx::line4(b,y,z,d,color);gfx::line4(b,z,x,d,color);}};
    for(double span:{0.,4.}){
        gfx::Camera cam{{.5,1,-5},{0,0,0},{0,1,0},55,.05,55,span};gfx::set_camera(a,cam);gfx::set_camera(b,cam);
        for(auto id:{m,tm}){
            gfx::clear(a,{1,2,3});gfx::clear(b,{1,2,3});gfx::draw_mesh3_wireframe(a,id,i.scale,i.radians,i.translation,color);immediate3(i);compare();
            gfx::clear(a,{1,2,3});gfx::clear(b,{1,2,3});std::array ins{i,j};gfx::draw_mesh3_batch_wireframe(a,id,ins,color);immediate3(i);immediate3(j);compare();
        }
        for(double d:{1.2,4.}){
            gfx::clear(a,{1,2,3});gfx::clear(b,{1,2,3});gfx::draw_mesh4_wireframe(a,m4,i4.scale,i4.radians,i4.translation,d,color);immediate4(i4,d);compare();
            gfx::clear(a,{1,2,3});gfx::clear(b,{1,2,3});std::array ins{i4,j4};gfx::draw_mesh4_batch_wireframe(a,m4,ins,d,color);immediate4(i4,d);immediate4(j4,d);compare();
        }
    }
    auto rev=gfx::canvas_revision(a);
    gfx::draw_mesh3_batch_wireframe(a,m,{},color);gfx::draw_mesh4_batch_wireframe(a,m4,{},4,color);EXPECT_EQ(gfx::canvas_revision(a),rev);
    std::array<gfx::MeshInstance3,2> bad{{i,{{1e9,1,1},{},{1e9,0,0}}}};
    EXPECT_THROW(gfx::draw_mesh3_batch_wireframe(a,m,bad,color),std::runtime_error);EXPECT_EQ(gfx::canvas_revision(a),rev);
    std::array<gfx::MeshInstance4,2> bad4{{i4,{{1e9,1,1,1},{},{1e9,0,0,0}}}};
    EXPECT_THROW(gfx::draw_mesh4_batch_wireframe(a,m4,bad4,4,color),std::runtime_error);EXPECT_EQ(gfx::canvas_revision(a),rev);
    gfx::close_mesh3(m);gfx::close_mesh3(tm);gfx::close_mesh4(m4);gfx::close(a);gfx::close(b);
}
TEST(GraphicsTest, RetainedWireframeScriptMatchesSerializedVM){
    std::string src=R"RVN(
        let c=gfx_canvas(80,80);let m=gfx_mesh3_create([[-1,-1,0],[1,-1,0],[0,1,0]],[[0,1,2,200,100,60]]);
        gfx_mesh3_draw_wireframe(c,m,[1,1,1],[0,0,0],[0,0,0],170,120,80);println(gfx_get_pixel(c,40,40),gfx_get_pixel(c,40,53));
        let m4=gfx_mesh4_create([[-1,-1,0,0],[1,-1,0,0],[0,1,0,0]],[[0,1,2,200,100,60]]);
        let i4=[[[1,1,1,1],[0,0,0,0,0,0],[0,0,0,0]]];gfx_clear(c,0,0,0);gfx_mesh4_draw_batch_wireframe(c,m4,i4,4,170,120,80);println(gfx_get_pixel(c,40,40),gfx_get_pixel(c,40,53));gfx_mesh3_close(m);gfx_mesh4_close(m4);gfx_close(c);
    )RVN";
    Lexer l(src);Parser p(l.tokenize());auto st=p.parse();ASSERT_FALSE(p.has_error());std::ostringstream ast;{Interpreter i(ast);i.interpret(st);}Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(st));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(ast.str(),"[0, 0, 0] [170, 120, 80]\n[0, 0, 0] [170, 120, 80]\n");EXPECT_EQ(ast.str(),out.str());
}


TEST(GraphicsTest, RetainedBatchPickingMatchesOrderedSingleHitsAndStableTies){
    std::vector<gfx::Vec3> v{{-1,-1,0},{1,-1,0},{0,1,0}};
    const auto m=gfx::create_mesh3(v,{{{0,1,2},{100,120,140}}});
    const auto mt=gfx::create_textured_mesh3(v,{{0,0},{1,0},{.5,1}},{{{0,1,2},{0,1,2},{100,120,140}}});
    auto c=gfx::canvas(100,80);
    std::vector<gfx::MeshInstance3> ins{{{1,1,1},{},{0,0,1}},{{1,1,1},{},{0,0,-1}},{{1,1,1},{},{0,0,-1}},{{1,1,1},{},{100,0,0}}};
    for(double span:{0.,4.}){
        gfx::set_camera(c,{{0,0,-5},{0,0,0},{0,1,0},60,.05,50,span});auto revision=gfx::canvas_revision(c);
        for(auto id:{m,mt})for(auto screen:{gfx::Vec2{50,40},gfx::Vec2{53,42},gfx::Vec2{0,0}}){
            std::optional<gfx::MeshBatchPick3> expected;
            for(std::size_t n=0;n<ins.size();++n){const auto& i=ins[n];const auto h=gfx::pick_mesh3(c,id,screen,i.scale,i.radians,i.translation);if(h&&(!expected||h->depth<expected->hit.depth))expected=gfx::MeshBatchPick3{n,*h};}
            const auto result=gfx::pick_mesh3_batch(c,id,screen,ins);ASSERT_EQ(bool(result),bool(expected));
            if(result){EXPECT_EQ(result->instance,expected->instance);EXPECT_EQ(result->hit.face,expected->hit.face);EXPECT_DOUBLE_EQ(result->hit.depth,expected->hit.depth);
                EXPECT_DOUBLE_EQ(result->hit.position.x,expected->hit.position.x);EXPECT_DOUBLE_EQ(result->hit.position.y,expected->hit.position.y);EXPECT_DOUBLE_EQ(result->hit.position.z,expected->hit.position.z);
                EXPECT_DOUBLE_EQ(result->hit.barycentric.x,expected->hit.barycentric.x);EXPECT_DOUBLE_EQ(result->hit.barycentric.y,expected->hit.barycentric.y);EXPECT_DOUBLE_EQ(result->hit.barycentric.z,expected->hit.barycentric.z);
                ASSERT_EQ(bool(result->hit.uv),bool(expected->hit.uv));if(result->hit.uv){EXPECT_DOUBLE_EQ(result->hit.uv->x,expected->hit.uv->x);EXPECT_DOUBLE_EQ(result->hit.uv->y,expected->hit.uv->y);}}
        }
        auto center=gfx::pick_mesh3_batch(c,m,{50,40},ins);ASSERT_TRUE(center);EXPECT_EQ(center->instance,1u);EXPECT_EQ(gfx::canvas_revision(c),revision);
    }
    const auto rev=gfx::canvas_revision(c);EXPECT_FALSE(gfx::pick_mesh3_batch(c,m,{50,40},{}));EXPECT_FALSE(gfx::pick_mesh3_batch(c,m,{-1,0},ins));
    ins.push_back({{1e9,1,1},{},{1e9,0,0}});EXPECT_THROW(gfx::pick_mesh3_batch(c,m,{50,40},ins),std::runtime_error);EXPECT_EQ(gfx::canvas_revision(c),rev);
    gfx::close_mesh3(m);gfx::close_mesh3(mt);gfx::close(c);
}
TEST(GraphicsTest, RetainedBatchPickingScriptMatchesSerializedVM){
    std::string src=R"RVN(
        let c=gfx_canvas(80,80);let m=gfx_mesh3_create([[-1,-1,0],[1,-1,0],[0,1,0]],[[0,1,2,200,100,60]]);
        let i=[[[1,1,1],[0,0,0],[0,0,1]],[[1,1,1],[0,0,0],[0,0,-1]],[[1,1,1],[0,0,0],[0,0,-1]]];
        let hit=gfx_mesh3_pick_batch(c,m,[40,40],i);println(hit.instance,hit.face,hit.depth>0,len(hit.position),hit.uv==nil);println(gfx_mesh3_pick_batch(c,m,[-1,0],i)==nil);gfx_mesh3_close(m);gfx_close(c);
    )RVN";
    Lexer l(src);Parser p(l.tokenize());auto st=p.parse();ASSERT_FALSE(p.has_error());std::ostringstream ast;{Interpreter i(ast);i.interpret(st);}Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(st));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(ast.str(),"1 0 true 3 true\ntrue\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, SwitchStateFocusAndPartialPaintMatchFull) {
    namespace u=gfx::ui;
    auto t=u::create({u::Direction::Column,0,0,0,4,4});
    auto a=u::add(t,0,{u::Direction::Leaf,0,36,0,0,0}),b=u::add(t,0,{u::Direction::Leaf,0,36,0,0,0});
    u::widget(t,a,{u::WidgetKind::Switch,"Sound",true,false});u::widget(t,b,{u::WidgetKind::Switch,"Offline",false,true});
    u::layout(t,180,100);u::damage_repaint(t,true);auto c=gfx::canvas(180,100),ref=gfx::canvas(180,100);
    ASSERT_TRUE(u::render(t,c,true));const auto r=u::rect(t,a);const int y=r.y+r.height/2;
    const auto off=gfx::get_pixel(c,r.x+4+8,y);const auto right_off=gfx::get_pixel(c,r.x+4+16+8,y);EXPECT_NE(off,right_off);
    gfx::UiInputEvent press{gfx::UiAction::Press,r.x+12,y};auto e=u::dispatch_events(t,press.x,press.y,std::span<const gfx::UiInputEvent>(&press,1));
    ASSERT_EQ(e.activations.size(),1u);EXPECT_EQ(e.activations[0].id,a);EXPECT_TRUE(e.activations[0].checked);EXPECT_TRUE(u::checked(t,a));EXPECT_TRUE(u::checked(t,b));EXPECT_EQ(e.focus,a);
    ASSERT_TRUE(u::render(t,c,false));ASSERT_TRUE(u::render(t,ref,true));for(int yy=0;yy<100;++yy)for(int x=0;x<180;++x)ASSERT_EQ(gfx::get_pixel(c,x,yy),gfx::get_pixel(ref,x,yy));
    EXPECT_EQ(gfx::get_pixel(c,r.x+4+16+8,y),off);EXPECT_NE(gfx::get_pixel(c,r.x+4+8,y),off);
    gfx::UiInputEvent act{gfx::UiAction::Activate};e=u::dispatch_events(t,0,0,std::span<const gfx::UiInputEvent>(&act,1));ASSERT_EQ(e.activations.size(),1u);EXPECT_FALSE(e.activations[0].checked);
    EXPECT_FALSE(u::set_focus(t,b,false));const auto br=u::rect(t,b);press.x=br.x+10;press.y=br.y+10;e=u::dispatch_events(t,press.x,press.y,std::span<const gfx::UiInputEvent>(&press,1));EXPECT_TRUE(e.activations.empty());EXPECT_TRUE(u::checked(t,b));
    EXPECT_TRUE(u::set_checked(t,b,false));EXPECT_FALSE(u::checked(t,b));EXPECT_EQ(u::stats(t).radio_groups,0u);
    u::close(t);gfx::close(c);gfx::close(ref);
}
TEST(GraphicsTest, SwitchScriptMatchesSerializedVM){
    const std::string src=R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,4]);let a=gfx_ui_add(t,0,["leaf",0,34,0,0,0]);let b=gfx_ui_add(t,0,["leaf",0,34,0,0,0]);
        gfx_ui_widget(t,a,["switch","Sound",true,false]);gfx_ui_widget(t,b,["switch","Other",false,true]);gfx_ui_layout(t,120,80);
        gfx_ui_set_focus(t,a,false);let e=gfx_ui_dispatch_events(t,{"mouse_x":0,"mouse_y":0,"ui_events":[[10,0,0,""],[10,0,0,""]]});println(len(e.activations),e.activations[0][1],e.activations[1][1],gfx_ui_checked(t,b));gfx_ui_close(t);
    )RVN";
    Lexer l(src);Parser p(l.tokenize());auto st=p.parse();ASSERT_FALSE(p.has_error());std::ostringstream ast;{Interpreter i(ast);i.interpret(st);}Chunk c;Compiler compiler(c);ASSERT_TRUE(compiler.compile(st));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(c,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(ast.str(),"2 true false true\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, CheckedBatchesPreserveOrderedExclusivePeersAndAtomicValidation){
    namespace u=gfx::ui;
    auto make=[]{
        auto t=u::create({u::Direction::Column,0,0,0,2,2});
        auto a=u::add(t,0,{u::Direction::Leaf,0,24,0,0,0}),b=u::add(t,0,{u::Direction::Leaf,0,24,0,0,0});
        auto c=u::add(t,0,{u::Direction::Leaf,0,24,0,0,0}),d=u::add(t,0,{u::Direction::Leaf,0,24,0,0,0});
        auto e=u::add(t,0,{u::Direction::Leaf,0,24,0,0,0});
        u::widget(t,a,{u::WidgetKind::CheckBox,"A",true,false});u::widget(t,b,{u::WidgetKind::Switch,"B",false,false});
        u::widget(t,c,{u::WidgetKind::Radio,"C",true,true});u::widget(t,d,{u::WidgetKind::Radio,"D",true,false});
        u::widget(t,e,{u::WidgetKind::Slider,"E",true,false});u::layout(t,140,150);u::damage_repaint(t,true);return t;
    };
    auto a=make(),b=make();auto ca=gfx::canvas(140,150),cb=gfx::canvas(140,150);
    std::mt19937 gen(125);
    for(int frame=0;frame<24;++frame){
        std::vector<u::CheckedUpdate> updates;
        for(int i=0;i<120;++i)updates.push_back({static_cast<u::NodeId>(1+gen()%4),bool(gen()%2)});
        std::size_t changed=0;for(const auto& update:updates)changed+=u::set_checked(a,update.node,update.value);
        ASSERT_EQ(u::set_checks(b,updates),changed);for(int i=1;i<=4;++i)EXPECT_EQ(u::checked(a,i),u::checked(b,i));
        EXPECT_EQ(u::stats(a).radio_groups,u::stats(b).radio_groups);
        u::render(a,ca);u::render(b,cb);for(int y=0;y<150;++y)for(int x=0;x<140;++x)ASSERT_EQ(gfx::get_pixel(ca,x,y),gfx::get_pixel(cb,x,y));
    }
    const bool before=u::checked(b,1);const auto groups=u::stats(b).radio_groups;
    EXPECT_THROW(u::set_checks(b,std::array<u::CheckedUpdate,2>{{{1,!before},{5,true}}}),std::runtime_error);
    EXPECT_EQ(u::checked(b,1),before);EXPECT_EQ(u::stats(b).radio_groups,groups);
    EXPECT_THROW(u::set_checks(b,std::array<u::CheckedUpdate,2>{{{1,!before},{99999,true}}}),std::runtime_error);
    EXPECT_EQ(u::checked(b,1),before);EXPECT_EQ(u::set_checks(b,{}),0u);EXPECT_FALSE(u::render(b,cb));
    u::close(a);u::close(b);gfx::close(ca);gfx::close(cb);
}
TEST(GraphicsTest, CheckedBatchScriptMatchesSerializedVM){
    const std::string src=R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,2]);let a=gfx_ui_add(t,0,["leaf",0,20,0,0,0]);let b=gfx_ui_add(t,0,["leaf",0,20,0,0,0]);let c=gfx_ui_add(t,0,["leaf",0,20,0,0,0]);
        gfx_ui_widget(t,a,["switch","A",true,false]);gfx_ui_widget(t,b,["radio","B",true,true]);gfx_ui_widget(t,c,["radio","C",true,false]);
        println(gfx_ui_set_checks(t,[[a,true],[c,true],[a,false],[c,true]]));
        println(gfx_ui_checked(t,a),gfx_ui_checked(t,b),gfx_ui_checked(t,c));gfx_ui_close(t);
    )RVN";
    Lexer l(src);Parser p(l.tokenize());auto st=p.parse();ASSERT_FALSE(p.has_error());std::ostringstream ast;{Interpreter i(ast);i.interpret(st);}Chunk c;Compiler compiler(c);ASSERT_TRUE(compiler.compile(st));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(c,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(ast.str(),"3\nfalse false true\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, SpriteLayersMixedSourcesExactOrderAndAtomicValidation){
    auto atlas1=gfx::canvas(17,13),atlas2=gfx::canvas(19,11),a=gfx::canvas(83,61),b=gfx::canvas(83,61);
    std::mt19937 gen(129);
    for(auto [id,w,h]:std::array<std::tuple<gfx::Handle,int,int>,2>{{{atlas1,17,13},{atlas2,19,11}}})
        for(int y=0;y<h;++y)for(int x=0;x<w;++x)gfx::pixel(id,x,y,{(uint8_t)gen(),(uint8_t)gen(),(uint8_t)gen(),(uint8_t)gen()});
    for(int frame=0;frame<24;++frame){
        gfx::Color background{(uint8_t)gen(),(uint8_t)gen(),(uint8_t)gen(),(uint8_t)gen()};
        gfx::clear(a,background);gfx::clear(b,background);
        std::vector<gfx::SourcedSprite> items;for(int i=0;i<48;++i){
            const bool first=gen()%2;const int w=first?17:19,h=first?13:11,sx=gen()%w,sy=gen()%h;
            gfx::Sprite s{sx,sy,1+int(gen()%(w-sx)),1+int(gen()%(h-sy)),int(gen()%110)-25,int(gen()%90)-25,1+int(gen()%50),1+int(gen()%45),(uint8_t)gen(),bool(gen()%2),bool(gen()%2)};
            items.push_back({first?atlas1:atlas2,s});gfx::blit_sprites(b,items.back().source,std::span(&s,1));
        }
        const auto revision=gfx::canvas_revision(a);gfx::blit_sprite_layers(a,items);EXPECT_EQ(gfx::canvas_revision(a),revision+1);
        for(int y=0;y<61;++y)for(int x=0;x<83;++x)ASSERT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y));
    }
    const auto rev=gfx::canvas_revision(a);const auto sample=gfx::get_pixel(a,0,0);
    const gfx::Sprite good{0,0,1,1,0,0,1,1},invisible{0,0,1,1,-100,0,1,1,0};
    EXPECT_THROW(gfx::blit_sprite_layers(a,std::array{gfx::SourcedSprite{atlas1,good},gfx::SourcedSprite{a,invisible}}),std::runtime_error);
    EXPECT_THROW(gfx::blit_sprite_layers(a,std::array{gfx::SourcedSprite{atlas1,good},gfx::SourcedSprite{999999,invisible}}),std::runtime_error);
    gfx::Sprite bad=invisible;bad.sw=100;
    EXPECT_THROW(gfx::blit_sprite_layers(a,std::array{gfx::SourcedSprite{atlas1,good},gfx::SourcedSprite{atlas2,bad}}),std::runtime_error);
    gfx::blit_sprite_layers(a,std::array{gfx::SourcedSprite{atlas1,invisible},gfx::SourcedSprite{atlas2,invisible}});
    EXPECT_EQ(gfx::canvas_revision(a),rev);EXPECT_EQ(gfx::get_pixel(a,0,0),sample);
    auto big=gfx::canvas(2048,2048);std::vector<gfx::SourcedSprite> many(17,{atlas1,{0,0,1,1,0,0,2048,2048}});
    for(size_t i=0;i<many.size();i+=2)many[i].source=atlas2;
    EXPECT_THROW(gfx::blit_sprite_layers(big,many),std::runtime_error);EXPECT_EQ(gfx::canvas_revision(big),0u);
    for(auto id:{a,b,atlas1,atlas2,big})gfx::close(id);
}
TEST(GraphicsTest, SpriteLayersMixedFiltersExactOrderAndAtomicValidation){
    auto atlas1=gfx::canvas(17,13),atlas2=gfx::canvas(19,11),a=gfx::canvas(83,61),b=gfx::canvas(83,61);
    std::mt19937 gen(129);
    for(auto [id,w,h]:std::array<std::tuple<gfx::Handle,int,int>,2>{{{atlas1,17,13},{atlas2,19,11}}})
        for(int y=0;y<h;++y)for(int x=0;x<w;++x)gfx::pixel(id,x,y,{(uint8_t)gen(),(uint8_t)gen(),(uint8_t)gen(),(uint8_t)gen()});
    for(int frame=0;frame<24;++frame){
        gfx::Color background{(uint8_t)gen(),(uint8_t)gen(),(uint8_t)gen(),(uint8_t)gen()};
        gfx::clear(a,background);gfx::clear(b,background);
        std::vector<gfx::SourcedSprite> items;for(int i=0;i<48;++i){
            const bool first=gen()%2;const int w=first?17:19,h=first?13:11,sx=gen()%w,sy=gen()%h;
            gfx::Sprite s{sx,sy,1+int(gen()%(w-sx)),1+int(gen()%(h-sy)),int(gen()%110)-25,int(gen()%90)-25,1+int(gen()%50),1+int(gen()%45),(uint8_t)gen(),bool(gen()%2),bool(gen()%2)};
            const bool smooth=gen()%2;
            items.push_back({first?atlas1:atlas2,s,smooth});
            if(smooth)gfx::blit_sprites_smooth(b,items.back().source,std::span(&s,1));
            else gfx::blit_sprites(b,items.back().source,std::span(&s,1));
        }
        const auto revision=gfx::canvas_revision(a);gfx::blit_sprite_layers(a,items);EXPECT_EQ(gfx::canvas_revision(a),revision+1);
        for(int y=0;y<61;++y)for(int x=0;x<83;++x)ASSERT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y));
    }
    const auto rev=gfx::canvas_revision(a);const auto sample=gfx::get_pixel(a,0,0);
    const gfx::Sprite good{0,0,1,1,0,0,1,1},invisible{0,0,1,1,-100,0,1,1,0};
    EXPECT_THROW(gfx::blit_sprite_layers(a,std::array{gfx::SourcedSprite{atlas1,good},gfx::SourcedSprite{a,invisible}}),std::runtime_error);
    EXPECT_THROW(gfx::blit_sprite_layers(a,std::array{gfx::SourcedSprite{atlas1,good},gfx::SourcedSprite{999999,invisible}}),std::runtime_error);
    gfx::Sprite bad=invisible;bad.sw=100;
    EXPECT_THROW(gfx::blit_sprite_layers(a,std::array{gfx::SourcedSprite{atlas1,good},gfx::SourcedSprite{atlas2,bad,true}}),std::runtime_error);
    gfx::blit_sprite_layers(a,std::array{gfx::SourcedSprite{atlas1,invisible},gfx::SourcedSprite{atlas2,invisible,true}});
    EXPECT_EQ(gfx::canvas_revision(a),rev);EXPECT_EQ(gfx::get_pixel(a,0,0),sample);
    auto big=gfx::canvas(2048,2048);std::vector<gfx::SourcedSprite> many(17,{atlas1,{0,0,1,1,0,0,2048,2048}});
    for(size_t i=0;i<many.size();i+=2)many[i].source=atlas2;
    EXPECT_THROW(gfx::blit_sprite_layers(big,many),std::runtime_error);EXPECT_EQ(gfx::canvas_revision(big),0u);
    for(auto id:{a,b,atlas1,atlas2,big})gfx::close(id);
}
TEST(GraphicsTest, SpriteLayersScriptMatchesSerializedVM){
    const std::string src=R"RVN(
        let a=gfx_canvas(1,1);let b=gfx_canvas(1,1);let c=gfx_canvas(2,1);
        gfx_clear_rgba(a,255,0,0,128);gfx_clear_rgba(b,0,0,255,128);gfx_clear_rgba(c,0,0,0,0);
        gfx_blit_sprite_layers(c,[[a,0,0,1,1,0,0,2,1,255],[b,0,0,1,1,1,0,1,1,255,true,false]]);
        println(gfx_get_pixel_rgba(c,0,0),gfx_get_pixel_rgba(c,1,0));gfx_close(a);gfx_close(b);gfx_close(c);
    )RVN";
    Lexer l(src);Parser p(l.tokenize());auto st=p.parse();ASSERT_FALSE(p.has_error());std::ostringstream ast;{Interpreter i(ast);i.interpret(st);}Chunk c;Compiler compiler(c);ASSERT_TRUE(compiler.compile(st));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(c,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(ast.str(),"[255, 0, 0, 128] [85, 0, 170, 192]\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, SparseWidgetStyleStatesDamageInheritanceAndRelease){
    namespace u=gfx::ui;
    auto t=u::create({u::Direction::Column,0,0,0,4,4});
    auto a=u::add(t,0,{u::Direction::Leaf,0,36,0,0,0}),b=u::add(t,0,{u::Direction::Leaf,0,36,0,0,0});
    auto c=u::add(t,0,{u::Direction::Leaf,0,36,0,0,0});
    u::widget(t,a,{u::WidgetKind::Button,"A",true,false});u::widget(t,b,{u::WidgetKind::Button,"B",true,false});u::widget(t,c,{u::WidgetKind::Switch,"C",true,false});
    u::layout(t,200,150);u::damage_repaint(t,true);auto x=gfx::canvas(200,150),y=gfx::canvas(200,150);
    const auto before=u::stats(t);EXPECT_EQ(before.style_capacity_bytes,0u);
    u::WidgetStyle s;s.mask=63;s.colors={gfx::Color{20,30,40},gfx::Color{40,50,60},gfx::Color{60,70,80},gfx::Color{80,90,100},gfx::Color{220,230,240},gfx::Color{130,210,180}};
    EXPECT_TRUE(u::style(t,a,s));EXPECT_FALSE(u::style(t,a,s));EXPECT_EQ(u::stats(t).styled_widgets,1u);
    const auto ar=u::rect(t,a),br=u::rect(t,b);
    auto sample=[&]{return gfx::get_pixel(x,ar.x+ar.width-6,ar.y+ar.height-5);};
    u::render(t,x,true);EXPECT_EQ(sample(),s.colors[0]);
    u::dispatch(t,{ar.x+5,ar.y+5,0,0,false},0,false);u::render(t,x);EXPECT_EQ(sample(),s.colors[1]);
    u::dispatch(t,{0,0,0,0,false},0,false);u::set_focus(t,a,false);u::render(t,x);EXPECT_EQ(sample(),s.colors[2]);
    u::set_enabled(t,a,false);u::render(t,x);EXPECT_EQ(sample(),s.colors[3]);
    u::WidgetStyle only;only.mask=16;only.colors[4]={230,100,80};
    EXPECT_TRUE(u::style(t,b,only));
    u::WidgetStyle bad;bad.mask=64;EXPECT_THROW(u::style(t,a,bad),std::runtime_error);
    EXPECT_THROW(u::style(t,99999,s),std::runtime_error);
    u::Theme theme;theme.button={11,22,33};theme.disabled={44,55,66};u::theme(t,theme);u::render(t,x);
    EXPECT_EQ(sample(),s.colors[3]);EXPECT_EQ(gfx::get_pixel(x,br.x+br.width-6,br.y+br.height-5),theme.button);
    EXPECT_TRUE(u::style(t,a,{}));u::render(t,x);EXPECT_EQ(sample(),theme.disabled);
    ASSERT_TRUE(u::render(t,y,true));for(int yy=0;yy<150;++yy)for(int xx=0;xx<200;++xx)ASSERT_EQ(gfx::get_pixel(x,xx,yy),gfx::get_pixel(y,xx,yy));
    EXPECT_TRUE(u::style(t,b,{}));EXPECT_FALSE(u::style(t,b,{}));
    const auto after=u::stats(t);EXPECT_EQ(after.styled_widgets,0u);EXPECT_EQ(after.style_capacity_bytes,0u);EXPECT_EQ(after.widget_capacity_bytes,before.widget_capacity_bytes);
    u::close(t);gfx::close(x);gfx::close(y);
}
TEST(GraphicsTest, SparseWidgetStyleScriptMatchesSerializedVM){
    const std::string src=R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,0]);let a=gfx_ui_add(t,0,["leaf",0,24,0,0,0]);
        gfx_ui_widget(t,a,["button","",true,false]);gfx_ui_layout(t,80,24);
        println(gfx_ui_style(t,a,[[20,30,40],nil,nil,nil,[210,220,230],nil]),gfx_ui_stats(t).styled_widgets);
        let c=gfx_canvas(80,24);gfx_ui_render(t,c,true);println(gfx_get_pixel(c,60,20));
        println(gfx_ui_style(t,a,nil),gfx_ui_stats(t).styled_widgets,gfx_ui_stats(t).style_capacity_bytes);gfx_close(c);gfx_ui_close(t);
    )RVN";
    Lexer l(src);Parser p(l.tokenize());auto st=p.parse();ASSERT_FALSE(p.has_error());std::ostringstream ast;{Interpreter i(ast);i.interpret(st);}Chunk c;Compiler compiler(c);ASSERT_TRUE(compiler.compile(st));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(c,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(ast.str(),"true 1\n[20, 30, 40]\ntrue 0 0\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, RetainedLabelAndEnabledBatchesPreserveStateAndDamage){
    namespace u=gfx::ui;
    using D=u::Direction;using W=u::WidgetKind;
    auto t=u::create({D::Column,0,0,0,0,2}),ref=u::create({D::Column,0,0,0,0,2});
    std::array<u::NodeId,5> ids{};
    for(auto tree:{t,ref}){
        for(std::size_t i=0;i<ids.size();++i)ids[i]=u::add(tree,0,{D::Leaf,0,30,0,0,0});
        u::widget(tree,ids[0],{W::Label,"Before",true,false});
        u::widget(tree,ids[1],{W::Switch,"Old choice",true,true});
        u::widget(tree,ids[2],{W::Slider,"Amount",true,false});
        u::widget(tree,ids[3],{W::TextField,"Input",true,false});
        u::widget(tree,ids[4],{W::Button,"Action",true,false});
        u::set_number(tree,ids[2],675);u::layout(tree,240,160);u::set_focus(tree,ids[4],false);u::damage_repaint(tree,true);
    }
    auto canvas=gfx::canvas(240,160),expected=gfx::canvas(240,160);
    ASSERT_TRUE(u::render(t,canvas,true));ASSERT_TRUE(u::render(ref,expected,true));
    const auto before=u::stats(t);
    const std::vector<u::LabelUpdate> labels{{ids[0],"Status"},{ids[1],"New choice"},{ids[2],"Level"},{ids[0],"Ready"}};
    const std::array<u::EnabledUpdate,3> enables{{{ids[4],false},{ids[1],false},{ids[1],true}}};
    EXPECT_EQ(u::set_labels(t,labels),4u);
    EXPECT_EQ(u::set_enabled_many(t,enables),3u);
    for(const auto& entry:labels)u::set_label(ref,entry.node,entry.text);
    for(auto entry:enables)u::set_enabled(ref,entry.node,entry.value);
    EXPECT_EQ(u::stats(t).layout_passes,before.layout_passes);
    EXPECT_EQ(u::stats(t).widget_capacity_bytes,before.widget_capacity_bytes);
    EXPECT_TRUE(u::checked(t,ids[1]));EXPECT_EQ(u::number(t,ids[2]),675);
    EXPECT_EQ(u::value(t,ids[3]),"Input");EXPECT_EQ(u::focused(t),u::no_node);
    EXPECT_EQ(u::focused(t),u::focused(ref));EXPECT_FALSE(u::enabled(t,ids[4]));
    EXPECT_THROW(u::set_labels(t,{{ids[0],"Never"},{ids[3],"Wrong"} }),std::runtime_error);
    EXPECT_THROW(u::set_labels(t,{{ids[0],"Never"},{ids[2],std::string(257,'x')} }),std::runtime_error);
    const std::array<u::EnabledUpdate,2> invalid{{{ids[4],true},{u::no_node,true}}};
    EXPECT_THROW(u::set_enabled_many(t,invalid),std::runtime_error);
    EXPECT_FALSE(u::enabled(t,ids[4]));
    ASSERT_TRUE(u::render(t,canvas));ASSERT_TRUE(u::render(ref,expected,true));
    for(int y=0;y<160;++y)for(int x=0;x<240;++x){ASSERT_EQ(gfx::get_pixel(canvas,x,y),gfx::get_pixel(expected,x,y));}
    EXPECT_EQ(u::set_labels(t,{{ids[0],"Ready"},{ids[1],"New choice"}}),0u);
    EXPECT_EQ(u::set_enabled_many(t,{}),0u);EXPECT_FALSE(u::render(t,canvas));
    u::close(t);u::close(ref);gfx::close(canvas);gfx::close(expected);
}

TEST(GraphicsTest, RetainedLabelAndEnabledBatchScriptMatchesSerializedVM){
    std::string src=R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,0]);let a=gfx_ui_add(t,0,["leaf",0,30,0,0,0]);let b=gfx_ui_add(t,0,["leaf",0,30,0,0,0]);
        gfx_ui_widget(t,a,["switch","Old",true,true]);gfx_ui_widget(t,b,["slider","Old",true,false]);
        gfx_ui_set_number(t,b,590);gfx_ui_layout(t,200,60);gfx_ui_set_focus(t,a,false);
        println(gfx_ui_set_labels(t,[[a,"New"],[b,"Level"],[a,"Ready"]]),gfx_ui_set_label(t,a,"Ready"));
        println(gfx_ui_set_enabled_many(t,[[a,false],[a,true],[b,false]]),gfx_ui_checked(t,a),gfx_ui_number(t,b),gfx_ui_focused(t),gfx_ui_enabled(t,b));gfx_ui_close(t);
    )RVN";
    Lexer l(src);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));std::ostringstream vmout;VM vm(vmout);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(ast.str(),"3 false\n3 true 590 -1 false\n");EXPECT_EQ(ast.str(),vmout.str());
}

TEST(GraphicsTest, ResponsiveLayoutBatchMatchesSequentialAndRejectsPartialChanges){
    namespace u=gfx::ui;using D=u::Direction;using W=u::WidgetKind;
    auto a=u::create({D::Column,0,0,0,3,4}),b=u::create({D::Column,0,0,0,3,4});
    std::array<u::NodeId,4> ids{};
    for(auto tree:{a,b}){
        ids[0]=u::add(tree,0,{D::Column,0,0,1,2,2});
        ids[1]=u::add(tree,ids[0],{D::Leaf,0,26,0,0,0});
        ids[2]=u::add(tree,ids[0],{D::Leaf,0,26,0,0,0});
        ids[3]=u::add(tree,0,{D::Leaf,0,20,1,0,0});
        u::widget(tree,ids[0],{W::Panel,"",true,false});
        u::widget(tree,ids[1],{W::Switch,"Sound",true,true});
        u::widget(tree,ids[2],{W::Slider,"Level",true,false});u::set_number(tree,ids[2],750);
        u::widget(tree,ids[3],{W::Button,"Extra",true,false});
        u::layout(tree,200,120);u::set_focus(tree,ids[3],false);
    }
    const auto initial=u::stats(a);
    const std::array<u::LayoutUpdate,4> updates{{
        {0,u::Spec{D::Row,0,0,0,5,6},std::nullopt},
        {ids[0],u::Spec{D::Column,0,0,1,5,4},true},
        {ids[3],std::nullopt,false},{ids[3],std::nullopt,false}}};
    EXPECT_EQ(u::set_layouts(a,updates),3u);
    for(auto& v:updates){if(v.spec)u::set(b,v.node,*v.spec);if(v.shown)u::set_shown(b,v.node,*v.shown);}
    EXPECT_EQ(u::stats(a).layout_passes,initial.layout_passes);
    EXPECT_THROW(u::rect(a,ids[3]),std::runtime_error);
    ASSERT_TRUE(u::layout(a,240,120));ASSERT_TRUE(u::layout(b,240,120));
    for(auto id:ids)EXPECT_EQ(u::rect(a,id),u::rect(b,id));
    EXPECT_EQ(u::focused(a),u::no_node);
    EXPECT_TRUE(u::checked(a,ids[1]));EXPECT_EQ(u::number(a,ids[2]),750);
    EXPECT_EQ(u::stats(a).capacity_bytes,initial.capacity_bytes);
    const std::array<u::LayoutUpdate,2> invalid{{{ids[3],std::nullopt,true},{0,u::Spec{D::Leaf},std::nullopt}}};
    EXPECT_THROW(u::set_layouts(a,invalid),std::runtime_error);
    EXPECT_FALSE(u::shown(a,ids[3]));EXPECT_FALSE(u::layout(a,240,120));EXPECT_EQ(u::set_layouts(a,updates),0u);
    EXPECT_FALSE(u::layout(a,240,120));
    auto ca=gfx::canvas(240,120),cb=gfx::canvas(240,120);u::render(a,ca,true);u::render(b,cb,true);
    for(int y=0;y<120;++y)for(int x=0;x<240;++x)ASSERT_EQ(gfx::get_pixel(ca,x,y),gfx::get_pixel(cb,x,y));
    const std::array<u::LayoutUpdate,3> again{{{ids[3],std::nullopt,true},{ids[3],std::nullopt,false},{ids[3],std::nullopt,true}}};
    EXPECT_EQ(u::set_layouts(a,again),3u);ASSERT_TRUE(u::layout(a,240,120));EXPECT_TRUE(u::shown(a,ids[3]));
    u::close(a);u::close(b);gfx::close(ca);gfx::close(cb);
}

TEST(GraphicsTest, ResponsiveLayoutBatchScriptMatchesSerializedVM){
    const std::string src=R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,0]);let a=gfx_ui_add(t,0,["leaf",0,20,1,0,0]);let b=gfx_ui_add(t,0,["leaf",0,20,1,0,0]);
        gfx_ui_widget(t,a,["switch","Keep",true,true]);gfx_ui_widget(t,b,["button","Hide",true,false]);gfx_ui_layout(t,100,60);
        println(gfx_ui_set_layouts(t,[[0,["row",0,0,0,0,0],nil],[b,nil,false],[a,nil,true]]));
        gfx_ui_layout(t,100,60);println(gfx_ui_rect(t,a),gfx_ui_shown(t,b),gfx_ui_checked(t,a));
        println(gfx_ui_set_layouts(t,[[b,nil,false]]),gfx_ui_layout(t,100,60));gfx_ui_close(t);
    )RVN";
    Lexer l(src);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));std::ostringstream vmout;VM vm(vmout);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(ast.str(),"2\n[0, 0, 100, 60] false true\n0 false\n");EXPECT_EQ(ast.str(),vmout.str());
}

TEST(GraphicsTest, RetainedTileMapMatchesSpritesAndValidatesUpdatesAtomically){
    const auto before=gfx::tilemap_resources();
    auto atlas=gfx::canvas(8,6),canvas=gfx::canvas(35,25),ref=gfx::canvas(35,25);
    for(int y=0;y<6;++y)for(int x=0;x<8;++x)gfx::pixel(atlas,x,y,{static_cast<std::uint8_t>(x*29),static_cast<std::uint8_t>(y*37),static_cast<std::uint8_t>((x+y)*17),static_cast<std::uint8_t>(80+(x+y)*13)});
    std::vector<std::int32_t> cells(7*5);for(std::size_t i=0;i<cells.size();++i)cells[i]=i%5==0?-1:static_cast<std::int32_t>(i%4);
    auto map=gfx::create_tilemap(atlas,4,3,7,5,cells);
    const auto stats=gfx::tilemap_stats(map);EXPECT_EQ(stats.columns,7);EXPECT_EQ(stats.rows,5);EXPECT_EQ(stats.storage_bytes,cells.size()*4);
    EXPECT_EQ(gfx::tilemap_resources().count,before.count+1);
    std::array<gfx::TileUpdate,3> patch{{{0,0,1},{0,0,2},{6,4,-1}}};
    EXPECT_EQ(gfx::update_tilemap(map,patch),3u);cells[0]=2;cells[34]=-1;
    const std::array<gfx::TileUpdate,2> invalid{{{0,0,3},{6,5,0}}};
    EXPECT_THROW(gfx::update_tilemap(map,invalid),std::runtime_error);EXPECT_EQ(gfx::tilemap_at(map,0,0),2);
    EXPECT_THROW(gfx::create_tilemap(atlas,4,3,7,5,std::span<const std::int32_t>(cells).first(3)),std::runtime_error);
    for(auto origin:std::array<std::pair<int,int>,8>{{{0,0},{-3,-9},{5,7},{-25,8},{-100,4},{35,0},{std::numeric_limits<int>::min(),std::numeric_limits<int>::min()},{std::numeric_limits<int>::max(),0}}}){
        for(auto size:std::array<std::pair<int,int>,3>{{{4,3},{7,5},{1,1}}}){
            const auto [ox,oy]=origin;const auto [tw,th]=size;std::vector<gfx::Sprite> sprites;std::size_t visible=0;
            for(int row=0;row<5;++row)for(int col=0;col<7;++col){
                const auto index=cells[row*7+col];if(index<0)continue;
                const auto x=static_cast<std::int64_t>(ox)+col*tw,y=static_cast<std::int64_t>(oy)+row*th;
                if(x>=35||y>=25||x+tw<=0||y+th<=0)continue;
                ++visible;sprites.push_back({(index%2)*4,(index/2)*3,4,3,static_cast<int>(x),static_cast<int>(y),tw,th,173});
            }
            gfx::clear(canvas,{9,12,15,80});gfx::clear(ref,{9,12,15,80});
            const auto rev=gfx::canvas_revision(canvas);
            EXPECT_EQ(gfx::draw_tilemap(canvas,map,ox,oy,tw,th,173),visible);
            EXPECT_EQ(gfx::canvas_revision(canvas),rev+(visible?1:0));
            gfx::blit_sprites(ref,atlas,sprites);
            for(int y=0;y<25;++y)for(int x=0;x<35;++x)ASSERT_EQ(gfx::get_pixel(canvas,x,y),gfx::get_pixel(ref,x,y));
        }
    }
    const auto rev=gfx::canvas_revision(canvas);EXPECT_EQ(gfx::draw_tilemap(canvas,map,0,0,3,3,0),0u);EXPECT_EQ(gfx::canvas_revision(canvas),rev);
    EXPECT_THROW(gfx::draw_tilemap(atlas,map,0,0,4,3),std::runtime_error);
    EXPECT_TRUE(gfx::resize_canvas(atlas,10,6,true));EXPECT_THROW(gfx::draw_tilemap(canvas,map,0,0,4,3),std::runtime_error);EXPECT_EQ(gfx::canvas_revision(canvas),rev);
    gfx::close(atlas);EXPECT_THROW(gfx::draw_tilemap(canvas,map,0,0,4,3),std::runtime_error);
    gfx::close_tilemap(map);EXPECT_EQ(gfx::tilemap_resources().count,before.count);EXPECT_EQ(gfx::tilemap_resources().storage_bytes,before.storage_bytes);
    EXPECT_THROW(gfx::tilemap_at(map,0,0),std::runtime_error);gfx::close(canvas);gfx::close(ref);
}

TEST(GraphicsTest, RetainedTileMapLargeGridDrawsOnlyVisibleCells){
    auto atlas=gfx::canvas(1,1),canvas=gfx::canvas(3,2);gfx::clear(atlas,{70,80,90,255});
    std::vector<std::int32_t> cells(gfx::max_tilemap_cells,0);
    auto map=gfx::create_tilemap(atlas,1,1,1024,1024,cells);
    EXPECT_EQ(gfx::tilemap_stats(map).storage_bytes,gfx::max_tilemap_cells*4);
    EXPECT_EQ(gfx::draw_tilemap(canvas,map,-1022,-1023,1,1),2u);
    EXPECT_EQ(gfx::get_pixel(canvas,1,0),(gfx::Color{70,80,90,255}));
    EXPECT_EQ(gfx::draw_tilemap(canvas,map,-1024,-1024,1,1),0u);
    gfx::close_tilemap(map);gfx::close(canvas);gfx::close(atlas);
}

TEST(GraphicsTest, RetainedTileMapScriptMatchesSerializedVM){
    const std::string src=R"RVN(
        let a=gfx_canvas(2,1);gfx_pixel(a,0,0,220,40,50);gfx_pixel(a,1,0,40,210,90);
        let c=gfx_canvas(4,4);let m=gfx_tilemap_create(a,1,1,2,2,[0,1,-1,0]);
        println(gfx_tilemap_draw(c,m,0,0,2,2,255),gfx_get_pixel(c,3,0),gfx_tilemap_stats(m).storage_bytes);
        println(gfx_tilemap_update(m,[[0,0,1],[0,0,0],[0,1,1]]),gfx_tilemap_at(m,0,1));
        println(gfx_tilemap_draw(c,m,-2,0,2,2,255),gfx_get_pixel(c,0,0));
        gfx_tilemap_close(m);gfx_close(c);gfx_close(a);
    )RVN";
    Lexer l(src);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));std::ostringstream vmout;VM vm(vmout);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(ast.str(),"3 [40, 210, 90] 16\n3 1\n2 [40, 210, 90]\n");EXPECT_EQ(ast.str(),vmout.str());
}

TEST(GraphicsTest, RetainedTileMapBroadphaseMatchesHalfOpenCellIntersections){
    auto atlas=gfx::canvas(3,1);std::vector<std::int32_t> cells(20*15);
    for(std::size_t i=0;i<cells.size();++i)cells[i]=i%4==0?-1:static_cast<std::int32_t>(i%3);
    auto map=gfx::create_tilemap(atlas,1,1,20,15,cells);
    std::mt19937 random(146);std::uint64_t exact=0;
    for(int i=0;i<1600;++i){
        const int ox=static_cast<int>(random()%80)-40,oy=static_cast<int>(random()%70)-35;
        const int x=static_cast<int>(random()%220)-110,y=static_cast<int>(random()%180)-90;
        const int w=random()%50,h=random()%40,tw=1+random()%12,th=1+random()%10;
        std::vector<gfx::TileHit> expected;
        for(int row=0;row<15;++row)for(int col=0;col<20;++col){
            const int left=ox+col*tw,top=oy+row*th;
            if(w&&h&&cells[row*20+col]>=0&&left<x+w&&left+tw>x&&top<y+h&&top+th>y)
                expected.push_back({col,row,cells[row*20+col]});
        }
        const auto hits=gfx::query_tilemap(map,x,y,w,h,ox,oy,tw,th);
        ASSERT_EQ(hits.size(),expected.size());
        for(std::size_t j=0;j<hits.size();++j){EXPECT_EQ(hits[j].column,expected[j].column);EXPECT_EQ(hits[j].row,expected[j].row);EXPECT_EQ(hits[j].tile,expected[j].tile);++exact;}
    }
    EXPECT_GT(exact,1000u);
    EXPECT_TRUE(gfx::query_tilemap(map,0,0,0,10,0,0,1,1).empty());
    EXPECT_TRUE(gfx::query_tilemap(map,std::numeric_limits<int>::min(),std::numeric_limits<int>::min(),10,10,0,0,1,1).empty());
    EXPECT_THROW(gfx::query_tilemap(map,0,0,-1,2,0,0,1,1),std::runtime_error);
    gfx::close(atlas);EXPECT_FALSE(gfx::query_tilemap(map,0,0,20,15,0,0,1,1).empty());gfx::close_tilemap(map);
}
TEST(GraphicsTest, RetainedTileMapBroadphaseHonorsCapacityAndSerializedVM){
    auto a=gfx::canvas(1,1);std::vector<std::int32_t> cells(gfx::max_tilemap_cells,0);
    auto map=gfx::create_tilemap(a,1,1,1024,1024,cells);
    EXPECT_THROW(gfx::query_tilemap(map,0,0,1024,1024,0,0,1,1),std::runtime_error);
    EXPECT_EQ(gfx::query_tilemap(map,0,0,256,256,0,0,1,1).size(),gfx::max_tilemap_query_cells);
    gfx::close_tilemap(map);gfx::close(a);
    const std::string source=R"RVN(
        let a=gfx_canvas(2,1);let m=gfx_tilemap_create(a,1,1,3,2,[0,1,-1,-1,0,1]);
        println(gfx_tilemap_query(m,[9,4,8,8],[4,0],[5,4]));
        println(gfx_tilemap_query(m,[0,0,0,10],[4,0],[5,4]));
        gfx_tilemap_close(m);gfx_close(a);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(ast.str(),"[[1, 1, 0], [2, 1, 1]]\n[]\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, AnimationTimelineBoundariesOncePingPongAndBorrowedAtlas){
    auto atlas=gfx::canvas(3,1);std::array<gfx::AnimationFrame,3> frames{{{0,0,1,1,10},{1,0,1,1,20},{2,0,1,1,30}}};
    const auto before=gfx::animation_resources();auto clip=gfx::create_animation(atlas,frames);
    EXPECT_EQ(gfx::animation_resources().storage_bytes-before.storage_bytes,60u);
    using M=gfx::AnimationMode;
    const auto check=[&](uint64_t time,M mode,size_t frame,uint32_t rem,bool finished){
        auto s=gfx::sample_animation(clip,time,mode);EXPECT_EQ(s.frame,frame);EXPECT_EQ(s.remaining_ms,rem);EXPECT_EQ(s.finished,finished);EXPECT_EQ(s.x,static_cast<int>(frame));
    };
    check(0,M::Loop,0,10,false);check(10,M::Loop,1,20,false);check(29,M::Loop,1,1,false);
    check(59,M::Loop,2,1,false);check(60,M::Loop,0,10,false);
    check(60,M::Once,2,0,true);check(UINT64_MAX,M::Once,2,0,true);
    check(59,M::PingPong,2,1,false);check(60,M::PingPong,1,20,false);
    check(79,M::PingPong,1,1,false);check(80,M::PingPong,0,10,false);
    check(UINT64_MAX,M::Loop,1,15,false); // UINT64_MAX modulo 60 is 15
    auto canvas=gfx::canvas(4,4);const auto rev=gfx::canvas_revision(canvas);
    EXPECT_TRUE(gfx::resize_canvas(atlas,4,1,true));
    const std::array<gfx::AnimationDraw,1> draw{{{clip,0,M::Loop,0,0,2,2,255}}};
    EXPECT_THROW(gfx::draw_animations(canvas,draw),std::runtime_error);EXPECT_EQ(gfx::canvas_revision(canvas),rev);
    gfx::close(atlas);check(0,M::Loop,0,10,false);
    EXPECT_THROW(gfx::draw_animations(canvas,draw),std::runtime_error);
    gfx::close_animation(clip);gfx::close(canvas);
    EXPECT_EQ(gfx::animation_resources().count,before.count);EXPECT_EQ(gfx::animation_resources().storage_bytes,before.storage_bytes);
}

TEST(GraphicsTest, AnimationSpriteBatchMatchesOrderedAlphaAndRejectsInvalidWholeRequest){
    auto atlas=gfx::canvas(4,2),other=gfx::canvas(2,2),a=gfx::canvas(25,20),b=gfx::canvas(25,20);
    gfx::clear(atlas,{120,40,60,150});gfx::pixel(atlas,1,0,{245,40,80,210});gfx::clear(other,{20,180,110,160});
    auto clip=gfx::create_animation(atlas,std::array<gfx::AnimationFrame,2>{{{0,0,2,2,25},{2,0,2,2,40}}});
    auto clip2=gfx::create_animation(other,std::array<gfx::AnimationFrame,1>{{{0,0,2,2,12}}});
    using M=gfx::AnimationMode;
    std::vector<gfx::AnimationDraw> draws{{clip,25,M::Loop,-2,1,10,7,200},{clip2,999,M::PingPong,2,0,7,9,220},{clip,2,M::Loop,5,1,8,12,170,true,false}};
    gfx::clear(a,{20,25,30,90});gfx::clear(b,{20,25,30,90});
    const auto rev=gfx::canvas_revision(a);
    EXPECT_EQ(gfx::draw_animations(a,draws),3u);EXPECT_EQ(gfx::canvas_revision(a),rev+1);
    std::vector<gfx::SourcedSprite> sprites;
    for(auto& v:draws){auto f=gfx::sample_animation(v.animation,v.elapsed_ms,v.mode);sprites.push_back({v.animation==clip?atlas:other,{f.x,f.y,f.width,f.height,v.x,v.y,v.width,v.height,v.opacity,v.flip_x,v.flip_y}});}
    gfx::blit_sprite_layers(b,sprites);
    for(int y=0;y<20;++y)for(int x=0;x<25;++x)ASSERT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y));
    const auto before=gfx::canvas_revision(a);draws.push_back({clip,1,M::Loop,0,0,0,1,255});
    EXPECT_THROW(gfx::draw_animations(a,draws),std::runtime_error);EXPECT_EQ(gfx::canvas_revision(a),before);
    gfx::close_animation(clip);gfx::close_animation(clip2);for(auto h:{atlas,other,a,b})gfx::close(h);
}

TEST(GraphicsTest, AnimationClipScriptMatchesSerializedVM){
    const std::string source=R"RVN(
        let a=gfx_canvas(3,1);gfx_pixel(a,0,0,200,30,40);gfx_pixel(a,1,0,20,200,50);gfx_pixel(a,2,0,40,50,210);
        let m=gfx_animation_create(a,[[0,0,1,1,10],[1,0,1,1,20],[2,0,1,1,30]]);
        println(gfx_animation_sample(m,60,"pingpong"),gfx_animation_sample(m,60,"once"));
        let c=gfx_canvas(3,3);println(gfx_animation_draw_batch(c,[[m,30,"loop",0,0,3,3,255]]),gfx_get_pixel(c,1,1));
        gfx_animation_close(m);gfx_close(c);gfx_close(a);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[1, 1, 0, 1, 1, 20, false] [2, 2, 0, 1, 1, 0, true]\n1 [40, 50, 210]\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, FixedStepSchedulerKeepsIntegerPhaseAndBoundsCatchUp){
    const std::string source=R"RVN(
        import "stdlib/graphics";
        let state=graphics_fixed_step_create(60,8);let count=0;let dropped=0;let last=nil;
        for elapsed in [16,17,16,17,1000,0,16] {
            last=graphics_fixed_step_advance(state,elapsed);count+=last.steps;dropped+=last.dropped;
        }
        println(count,dropped,last.alpha,state.remainder);
        graphics_fixed_step_reset(state);last=graphics_fixed_step_advance(state,60000);
        println(last.steps,last.dropped,last.alpha);
        let errors=0;try{graphics_fixed_step_advance(state,-1);}catch(e){errors+=1;}
        try{graphics_fixed_step_create(0,8);}catch(e){errors+=1;}
        println(errors);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream output;Interpreter i(output);i.interpret(stmts);
    EXPECT_EQ(output.str(),"12 52 0.92 920\n8 3592 0\n2\n");
}

TEST(GraphicsTest, Camera2ProjectInverseBatchAndResizePreservePixels){
    auto c=gfx::canvas(641,479);const auto rev=gfx::canvas_revision(c);
    gfx::set_camera2(c,{{10,20},2,90});
    const auto p=gfx::project2(c,{13,20});EXPECT_EQ(p.x,320.5);EXPECT_EQ(p.y,245.5);
    auto q=gfx::unproject2(c,p);EXPECT_EQ(q.x,13);EXPECT_EQ(q.y,20);
    std::array<gfx::Vec2,4> points{{{10,20},{-500,333},{13,20},{900,1000}}};
    const auto screen=gfx::project2_batch(c,points),world=gfx::project2_batch(c,screen,true);
    ASSERT_EQ(screen.size(),points.size());
    for(size_t i=0;i<points.size();++i){
        auto single=gfx::project2(c,points[i]);EXPECT_EQ(single.x,screen[i].x);EXPECT_EQ(single.y,screen[i].y);
        EXPECT_NEAR(world[i].x,points[i].x,1e-9);EXPECT_NEAR(world[i].y,points[i].y,1e-9);
    }
    EXPECT_EQ(gfx::canvas_revision(c),rev);
    EXPECT_THROW(gfx::set_camera2(c,{{0,0},0,0}),std::runtime_error);
    EXPECT_EQ(gfx::project2(c,{13,20}).y,p.y);
    ASSERT_TRUE(gfx::resize_canvas(c,640,480,true));
    EXPECT_EQ(gfx::project2(c,{13,20}).x,320);EXPECT_EQ(gfx::project2(c,{13,20}).y,246);
    gfx::set_camera2(c,{{-20,70},3.7,31.2});
    const auto r=gfx::unproject2(c,gfx::project2(c,{123.4,-456.7}));EXPECT_NEAR(r.x,123.4,1e-9);EXPECT_NEAR(r.y,-456.7,1e-9);
    EXPECT_THROW(gfx::project2(c,{std::numeric_limits<double>::infinity(),0}),std::runtime_error);
    gfx::close(c);
}

TEST(GraphicsTest, Camera2ScriptMatchesSerializedVM){
    const std::string source=R"RVN(
        let c=gfx_canvas(240,160);gfx_camera2(c,[100,50],2,90);
        println(gfx_project2(c,[80,30]),gfx_unproject2(c,[160,40]));
        println(gfx_project2_batch(c,[[100,50],[80,30]]),gfx_unproject2_batch(c,[[120,80],[160,40]]));gfx_close(c);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[160, 40] [80, 30]\n[[120, 80], [160, 40]] [[100, 50], [80, 30]]\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, WorldSpritesMatchProjectedRotatedBatchAndRejectAtomically){
    auto atlas=gfx::canvas(4,4),a=gfx::canvas(100,80),b=gfx::canvas(100,80);
    gfx::clear(atlas,{120,70,200,190});gfx::pixel(atlas,0,0,{250,10,30,255});
    gfx::set_camera2(a,{{10,20},2,90});
    std::vector<gfx::WorldSprite> world{
        {0,0,4,4,{10,20},6,9,30,210,true,false},
        {0,0,4,4,{15,17},13,6,-75,160,false,true},
        {0,0,4,4,{500,500},8,8,0,255},
        {0,0,4,4,{0,0},0.01,0.01,0,255}};
    gfx::clear(a,{20,25,30,120});gfx::clear(b,{20,25,30,120});
    const auto rev=gfx::canvas_revision(a);
    EXPECT_EQ(gfx::blit_world_sprites(a,atlas,world),2u);
    EXPECT_EQ(gfx::canvas_revision(a),rev+1);
    std::vector<gfx::RotatedSprite> reference;
    for(size_t i=0;i<2;++i){const auto& w=world[i];const auto p=gfx::project2(a,w.center);
        const int width=static_cast<int>(std::lround(w.width*2)),height=static_cast<int>(std::lround(w.height*2));
        reference.push_back({{w.sx,w.sy,w.sw,w.sh,static_cast<int>(std::lround(p.x-width*0.5)),static_cast<int>(std::lround(p.y-height*0.5)),width,height,w.opacity,w.flip_x,w.flip_y},w.degrees+90});
    }
    gfx::blit_rotated_sprites(b,atlas,reference);
    for(int y=0;y<80;++y)for(int x=0;x<100;++x)ASSERT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y));
    const auto before=gfx::canvas_revision(a);world.push_back({0,0,4,4,{0,0},-1,3,0,255});
    EXPECT_THROW(gfx::blit_world_sprites(a,atlas,world),std::runtime_error);
    EXPECT_EQ(gfx::canvas_revision(a),before);
    for(auto h:{a,b,atlas})gfx::close(h);
}

TEST(GraphicsTest, WorldSpritesScriptMatchesSerializedVM){
    const std::string source=R"RVN(
        let c=gfx_canvas(100,80);gfx_camera2(c,[0,0],2,90);let a=gfx_canvas(1,1);gfx_clear(a,200,100,50);
        println(gfx_blit_world_sprites(c,a,[[0,0,1,1,0,0,4,3,0,255],[0,0,1,1,1000,1000,4,3,0,255]]),gfx_get_pixel(c,50,40));
        gfx_close(a);gfx_close(c);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"1 [200, 100, 50]\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, WorldTileMapInverseSamplerHasNoGapsAndPreservesEmptyCells){
    auto atlas=gfx::canvas(2,1),canvas=gfx::canvas(80,60);gfx::pixel(atlas,0,0,{220,50,90,255});gfx::pixel(atlas,1,0,{20,190,150,255});
    std::array<std::int32_t,4> cells{{0,1,-1,0}};
    auto map=gfx::create_tilemap(atlas,1,1,2,2,cells);gfx::set_camera2(canvas,{{0,0},1.7,31});
    const gfx::Color bg{7,9,14,255},red{220,50,90,255},green{20,190,150,255};
    gfx::clear(canvas,bg);const auto rev=gfx::canvas_revision(canvas);
    const auto count=gfx::draw_world_tilemap(canvas,map,-20,-20,20,20);
    std::size_t expected=0;
    for(int y=0;y<60;++y)for(int x=0;x<80;++x){
        const auto p=gfx::unproject2(canvas,{x+0.5,y+0.5});gfx::Color color=bg;
        if(p.x>=-20&&p.x<20&&p.y>=-20&&p.y<20){
            int col=static_cast<int>((p.x+20)/20),row=static_cast<int>((p.y+20)/20);
            const auto t=cells[row*2+col];if(t>=0){color=t==0?red:green;++expected;}
        }
        ASSERT_EQ(gfx::get_pixel(canvas,x,y),color);
    }
    EXPECT_EQ(count,expected);EXPECT_GT(count,0u);EXPECT_EQ(gfx::canvas_revision(canvas),rev+1);
    gfx::set_camera2(canvas,{{1e300,-1e300},1e-6,45});const auto before=gfx::canvas_revision(canvas);
    EXPECT_EQ(gfx::draw_world_tilemap(canvas,map,0,0,20,20),0u);
    EXPECT_THROW(gfx::draw_world_tilemap(canvas,map,0,0,0,20),std::runtime_error);
    EXPECT_EQ(gfx::canvas_revision(canvas),before);gfx::close_tilemap(map);gfx::close(atlas);gfx::close(canvas);
}

TEST(GraphicsTest, WorldTileMapScriptMatchesSerializedVM){
    const std::string source=R"RVN(
        let a=gfx_canvas(2,1);gfx_pixel(a,0,0,220,50,90);gfx_pixel(a,1,0,20,190,150);
        let m=gfx_tilemap_create(a,1,1,2,2,[0,1,-1,0]);let c=gfx_canvas(20,20);gfx_camera2(c,[10,10],1,0);
        println(gfx_tilemap_draw_world(c,m,0,0,10,10,255),gfx_get_pixel(c,5,5),gfx_get_pixel(c,15,5));
        gfx_tilemap_close(m);gfx_close(c);gfx_close(a);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"300 [220, 50, 90] [20, 190, 150]\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, Camera2AnchoredTransformAndPanAreAtomic){
    auto c=gfx::canvas(240,160),other=gfx::canvas(20,20);const auto rev=gfx::canvas_revision(c);
    gfx::set_camera2(c,{{100,50},2,90});
    const gfx::Vec2 anchor{160,40};auto world=gfx::unproject2(c,anchor);
    gfx::adjust_camera2_at(c,anchor,4,180);auto p=gfx::project2(c,world);
    EXPECT_EQ(p.x,anchor.x);EXPECT_EQ(p.y,anchor.y);const auto state=gfx::camera2(c);
    EXPECT_EQ(state.zoom,4);EXPECT_EQ(state.angle_degrees,180);
    EXPECT_EQ(state.center.x,90);EXPECT_EQ(state.center.y,20);
    gfx::pan_camera2(c,{15,-10});p=gfx::project2(c,world);
    EXPECT_EQ(p.x,175);EXPECT_EQ(p.y,30);
    const auto before=gfx::camera2(c);
    EXPECT_THROW(gfx::adjust_camera2_at(c,{160,40},0,90),std::runtime_error);
    EXPECT_THROW(gfx::pan_camera2(c,{std::numeric_limits<double>::infinity(),0}),std::runtime_error);
    EXPECT_EQ(gfx::camera2(c).center.x,before.center.x);EXPECT_EQ(gfx::camera2(c).center.y,before.center.y);
    EXPECT_EQ(gfx::camera2(c).zoom,4);EXPECT_EQ(gfx::camera2(other).zoom,1);
    EXPECT_EQ(gfx::canvas_revision(c),rev);gfx::close(c);gfx::close(other);
}

TEST(GraphicsTest, Camera2AnchoredScriptMatchesSerializedVM){
    const std::string source=R"RVN(
        let c=gfx_canvas(240,160);gfx_camera2(c,[100,50],2,90);
        let anchor=[160,40];let world=gfx_unproject2(c,anchor);gfx_camera2_adjust_at(c,anchor,4,180);
        println(gfx_camera2_get(c),gfx_project2(c,world));gfx_camera2_pan(c,[15,-10]);println(gfx_project2(c,world));gfx_close(c);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[[90, 20], 4, 180] [160, 40]\n[175, 30]\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, RendererInfoHeadlessAndInvalidModeDoesNotOpenWindow){
    auto c=gfx::canvas(32,24);auto info=gfx::renderer_info(c);EXPECT_FALSE(info.window);EXPECT_FALSE(info.available);EXPECT_TRUE(info.name.empty());
    const auto before=gfx::canvas_resources().count;
    EXPECT_THROW(gfx::open_window("invalid",32,24,false,static_cast<gfx::RendererMode>(999)),std::runtime_error);
    EXPECT_EQ(gfx::canvas_resources().count,before);gfx::close(c);
}

TEST(GraphicsTest, RendererInfoHeadlessScriptMatchesSerializedVM){
    const std::string source=R"RVN(
        let c=gfx_canvas(32,24);let info=gfx_renderer_info(c);
        println(info.window,info.available,info.software,info.accelerated,info.vsync,info.max_texture_width);gfx_close(c);
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);
    ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"false false false false false 0\n");EXPECT_EQ(out.str(),ast.str());
}

TEST(GraphicsTest, BoundedDamageRegionsPreserveCoverageAndFallback){
    gfx::detail::DamageRegions planner;
    ASSERT_TRUE(planner.add({0,0,10,10},200,100));ASSERT_TRUE(planner.add({180,80,10,10},200,100));
    ASSERT_EQ(planner.regions().size(),2u);
    ASSERT_TRUE(planner.add({10,0,10,10},200,100));ASSERT_EQ(planner.regions().size(),2u);
    EXPECT_TRUE(std::any_of(planner.regions().begin(),planner.regions().end(),[](auto r){return r.x==0&&r.y==0&&r.width==20&&r.height==10;}));
    planner.reset();for(int i=0;i<8;++i)ASSERT_TRUE(planner.add({i*20,0,1,1},200,100));
    EXPECT_FALSE(planner.add({180,0,1,1},200,100));EXPECT_TRUE(planner.regions().empty());
    EXPECT_TRUE(planner.add({-10,-10,15,15},200,100));ASSERT_EQ(planner.regions().size(),1u);
    EXPECT_EQ(planner.regions()[0].width,5);EXPECT_EQ(planner.regions()[0].height,5);
}

TEST(GraphicsTest, DisjointUiDamageMatchesFullPaintAndCommitsOnce){
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;
    auto a=gfx::canvas(240,200),b=gfx::canvas(240,200);
    auto t=ui::create({D::Column,0,0,0,0,0}),ref=ui::create({D::Column,0,0,0,0,0});
    std::array<ui::NodeId,10> ids{},refs{};
    for(size_t i=0;i<10;++i){ids[i]=ui::add(t,0,{D::Leaf,0,20,0,0,0});refs[i]=ui::add(ref,0,{D::Leaf,0,20,0,0,0});ui::widget(t,ids[i],{K::TextField,"start",true,false});ui::widget(ref,refs[i],{K::TextField,"start",true,false});}
    ui::layout(t,240,200);ui::layout(ref,240,200);ui::damage_repaint(t,true);ui::multi_damage_repaint(t,true);
    ui::render(t,a);ui::render(ref,b);const auto rev=gfx::canvas_revision(a);
    for(auto i:{0u,9u}){ui::widget(t,ids[i],{K::TextField,"changed",true,false});ui::widget(ref,refs[i],{K::TextField,"changed",true,false});}
    EXPECT_TRUE(ui::render(t,a));EXPECT_TRUE(ui::render(ref,b,true));
    EXPECT_EQ(gfx::canvas_revision(a),rev+1);EXPECT_EQ(ui::stats(t).last_paint_pixels,9600u);
    for(int y=0;y<200;++y)for(int x=0;x<240;++x)ASSERT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y));
    const auto current=gfx::canvas_revision(a);const std::array<gfx::UiDamage,2> invalid{{{0,0,10,10},{-1,0,10,10}}};
    EXPECT_THROW(gfx::paint_ui_regions(a,240,200,{0,0,0,255},1,{},invalid,current),std::runtime_error);
    EXPECT_EQ(gfx::canvas_revision(a),current);
    ui::close(t);ui::close(ref);gfx::close(a);gfx::close(b);
}

TEST(GraphicsTest, AccessibilitySnapshotOmitsHiddenAndDefaultsToRedactedText){
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;
    auto t=ui::create({D::Column,0,0,0,0,0});
    auto add=[&](K k,const char* text,bool enabled=true){auto n=ui::add(t,0,{D::Leaf,0,20,0,0,0});ui::widget(t,n,{k,text,enabled,false});return n;};
    const auto button=add(K::Button,"Go"),field=add(K::TextField,"private"),hidden=add(K::Button,"hidden"),slider=add(K::Slider,"Volume"),disabled=add(K::Switch,"Disabled",false);
    ui::placeholder(t,field,"Hint");ui::set_shown(t,hidden,false);ui::layout(t,160,80);ui::set_focus(t,field,false);ui::set_number(t,slider,500);
    ASSERT_TRUE(ui::tab_order(t,std::array<ui::NodeId,2>{field,button}));
    const auto snapshot=ui::accessibility_snapshot(t,false),full=ui::accessibility_snapshot(t,true);ASSERT_EQ(snapshot.size(),4u);
    EXPECT_EQ(snapshot[0].id,button);EXPECT_EQ(snapshot[0].parent,0u);EXPECT_EQ(snapshot[0].bounds,(ui::Rect{0,0,160,20}));EXPECT_EQ(snapshot[0].tab_index,1);
    EXPECT_EQ(snapshot[1].id,field);EXPECT_EQ(snapshot[1].label,"Hint");EXPECT_TRUE(snapshot[1].focused);EXPECT_EQ(snapshot[1].tab_index,0);EXPECT_FALSE(snapshot[1].text_value);EXPECT_EQ(full[1].text_value,"private");
    EXPECT_EQ(snapshot[2].id,slider);EXPECT_EQ(snapshot[2].range_value,500);EXPECT_EQ(snapshot[2].tab_index,-1);
    EXPECT_EQ(snapshot[3].id,disabled);EXPECT_FALSE(snapshot[3].enabled);EXPECT_FALSE(snapshot[3].focusable);EXPECT_EQ(snapshot[3].checked,false);
    ui::close(t);
}

TEST(GraphicsTest, AccessibilitySnapshotScriptMatchesSerializedVM){
    const std::string source=R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,0]);let b=gfx_ui_add(t,0,["leaf",0,20,0,0,0]);let f=gfx_ui_add(t,0,["leaf",0,20,0,0,0]);
        gfx_ui_widget(t,b,["button","Go",true,false]);gfx_ui_widget(t,f,["text","private",true,false]);gfx_ui_placeholder(t,f,"Hint");gfx_ui_layout(t,100,40);
        gfx_ui_set_focus(t,f,false);let a=gfx_ui_accessibility(t,false);let values=gfx_ui_accessibility(t,true);
        println(len(a),a[0].role,a[1].role,a[1].label,a[1].text_value,a[1].focused,values[1].text_value);gfx_ui_close(t);
    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;Interpreter interp(ast);interp.interpret(statements);Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(ast.str(),"2 button textfield Hint nil true private\n");EXPECT_EQ(out.str(),ast.str());
}

TEST(GraphicsTest, PortableRgbaPngMatchesKnownIndependentBytes){
    auto c=gfx::canvas(2,1);gfx::pixel(c,0,0,{255,0,1,17});gfx::pixel(c,1,0,{10,20,30,99});
    raven::platform::TemporaryDirectory temp;ASSERT_FALSE(temp.path().empty());auto file=std::filesystem::path(temp.path())/"colors.png";
    ASSERT_TRUE(gfx::save_png(c,file.string()));std::ifstream in(file,std::ios::binary);std::string bytes((std::istreambuf_iterator<char>(in)),{});
    const std::string expected("\x89\x50\x4e\x47\x0d\x0a\x1a\x0a\x00\x00\x00\x0d\x49\x48\x44\x52\x00\x00\x00\x02\x00\x00\x00\x01\x08\x06\x00\x00\x00\xf4\x22\x7f\x8a\x00\x00\x00\x14\x49\x44\x41\x54\x78\x01\x01\x09\x00\xf6\xff\x00\xff\x00\x01\x11\x0a\x14\x1e\x63\x09\x5f\x01\xb1\xc5\x65\xf6\x02\x00\x00\x00\x00\x49\x45\x4e\x44\xae\x42\x60\x82",77);EXPECT_EQ(bytes,expected);
    EXPECT_FALSE(gfx::save_png(c,(std::filesystem::path(temp.path())/"missing"/"fail.png").string()));gfx::close(c);
}

TEST(GraphicsTest, OptionalPngLoadRoundTripsRgbaAndRejectsMalformedWithoutCanvas){
    if(!gfx::png_available())GTEST_SKIP()<<"Optional zlib decoder unavailable";
    raven::platform::TemporaryDirectory temp;ASSERT_FALSE(temp.path().empty());auto path=std::filesystem::path(temp.path())/"sample.png";
    auto c=gfx::canvas(5,3);for(int y=0;y<3;++y)for(int x=0;x<5;++x)gfx::pixel(c,x,y,{static_cast<uint8_t>(x*41),static_cast<uint8_t>(y*71),static_cast<uint8_t>(x+y),static_cast<uint8_t>(x*17+y*37)});
    ASSERT_TRUE(gfx::save_png(c,path.string()));auto loaded=gfx::load_png(path.string());
    for(int y=0;y<3;++y)for(int x=0;x<5;++x)ASSERT_EQ(gfx::get_pixel(c,x,y),gfx::get_pixel(loaded,x,y));
    gfx::close(loaded);const auto before=gfx::canvas_resources().count;
    std::ifstream in(path,std::ios::binary);std::vector<char> data((std::istreambuf_iterator<char>(in)),{});ASSERT_GT(data.size(),30u);
    auto bad=std::filesystem::path(temp.path())/"bad.png";data[20]^=1;
    {std::ofstream f(bad,std::ios::binary);f.write(data.data(),data.size());}
    EXPECT_THROW(gfx::load_png(bad.string()),std::runtime_error);
    {std::ofstream f(bad,std::ios::binary);f.write(data.data(),12);}
    EXPECT_THROW(gfx::load_png(bad.string()),std::runtime_error);EXPECT_EQ(gfx::canvas_resources().count,before);gfx::close(c);
}

TEST(GraphicsTest, NineSliceResizesCornersAndRejectsInvalidSourceAtomically){
    const std::string source=R"RVN(
        import "stdlib/graphics";let a=gfx_canvas(3,3);let y=0;
        while y<3{let x=0;while x<3{gfx_pixel(a,x,y,20+x*50,30+y*60,10);x+=1;}y+=1;}
        let c=gfx_canvas(7,5);gfx_clear_rgba(c,0,0,0,0);
        graphics_draw_nine_slice(c,a,[0,0,3,3],[0,0,7,5],[1,1,1,1],128);
        println(gfx_get_pixel_rgba(c,0,0),gfx_get_pixel_rgba(c,3,2),gfx_get_pixel_rgba(c,6,4));
        let errors=0;try{graphics_draw_nine_slice(c,a,[0,0,4,3],[0,0,7,5],[1,1,1,1]);}catch(e){errors+=1;}
        try{graphics_draw_nine_slice(c,a,[0,0,3,3],[0,0,7,5],[2,1,1,1]);}catch(e){errors+=1;}
        println(errors,gfx_get_pixel_rgba(c,3,2));
        graphics_draw_nine_slice(c,a,[0,0,3,3],[0,0,1,1],[1,1,1,1]);
        println(gfx_get_pixel_rgba(c,0,0));gfx_close(c);gfx_close(a);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream output;Interpreter i(output);i.interpret(stmts);
    EXPECT_EQ(output.str(),"[20, 30, 10, 128] [70, 90, 10, 128] [120, 150, 10, 128]\n2 [70, 90, 10, 128]\n[120, 150, 10, 255]\n");
}

TEST(GraphicsTest, RoundedRgbaRectangleMatchesPixelCentersAndClips){
    auto c=gfx::canvas(13,9);const gfx::Color clear{0,0,0,0},fill{30,50,70,120};gfx::clear(c,clear);
    const auto before=gfx::canvas_revision(c);gfx::rounded_rectangle(c,-1,1,10,7,4,fill);
    EXPECT_EQ(gfx::canvas_revision(c),before+1);
    for(int y=0;y<9;++y)for(int x=0;x<13;++x){
        const int u=x+1,v=y-1,r=3;
        const int dx=std::max(0,std::abs(2*u+1-10)-(10-2*r));
        const int dy=std::max(0,std::abs(2*v+1-7)-(7-2*r));
        const bool inside=u>=0&&u<10&&v>=0&&v<7&&dx*dx+dy*dy<=4*r*r;
        EXPECT_EQ(gfx::get_pixel(c,x,y),inside?fill:clear);
    }
    const auto rev=gfx::canvas_revision(c);
    gfx::rounded_rectangle(c,std::numeric_limits<int>::min(),0,100,100,10,fill);
    gfx::rounded_rectangle(c,std::numeric_limits<int>::max(),0,100,100,10,fill);
    EXPECT_THROW(gfx::rounded_rectangle(c,0,0,0,10,1,fill),std::runtime_error);
    EXPECT_EQ(gfx::canvas_revision(c),rev);gfx::close(c);
}
TEST(GraphicsTest, RoundedRgbaRectangleBuiltinMatchesSerializedVM){
    const std::string source=R"RVN(
      let c=gfx_canvas(7,5);gfx_clear_rgba(c,0,0,0,0);
      gfx_rounded_rect_rgba(c,0,0,7,5,2,30,50,70,120);
      println(gfx_get_pixel_rgba(c,0,0),gfx_get_pixel_rgba(c,3,2),gfx_get_pixel_rgba(c,6,4));
      gfx_close(c);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[0, 0, 0, 0] [30, 50, 70, 120] [0, 0, 0, 0]\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, ImmediatePrimitivesAdvanceRevisionOnlyForClippedWrites){
    auto c=gfx::canvas(12,9);const gfx::Color foreground{10,20,30,90},background{0,0,0,0};
    gfx::clear(c,background);auto rev=gfx::canvas_revision(c);
    gfx::pixel(c,-1,4,foreground);gfx::rectangle(c,12,0,10,10,foreground);gfx::rectangle(c,1,1,0,1,foreground);
    gfx::line(c,-2,-2,-1,-1,foreground);
    EXPECT_THROW(gfx::rectangle(c,0,0,-1,2,foreground),std::runtime_error);
    EXPECT_EQ(gfx::canvas_revision(c),rev);
    gfx::rectangle(c,-3,-2,5,5,foreground);gfx::line(c,0,5,11,5,foreground);gfx::pixel(c,11,8,foreground);
    EXPECT_EQ(gfx::canvas_revision(c),rev+3);
    for(int y=0;y<9;++y)for(int x=0;x<12;++x)
        EXPECT_EQ(gfx::get_pixel(c,x,y),(x<2&&y<3)||y==5||(x==11&&y==8)?foreground:background);
    gfx::close(c);
}

TEST(GraphicsTest, DirectBitmapTextDamageIgnoresBlankClippedAndInvalidWrites){
    auto c=gfx::canvas(96,40);gfx::clear(c,{0,0,0});auto before=gfx::canvas_revision(c);
    gfx::text(c,0,0," \t\n ",2,{255,255,255});
    gfx::text(c,std::numeric_limits<int>::min(),0,"Raven",4,{255,255,255});
    EXPECT_THROW(gfx::text(c,0,0,"Raven",0,{255,255,255}),std::runtime_error);
    EXPECT_EQ(gfx::canvas_revision(c),before);
    gfx::text(c,0,0,"Raven",2,{255,255,255});EXPECT_EQ(gfx::canvas_revision(c),before+1);
    gfx::close(c);
}

TEST(GraphicsTest, EllipseRgbaMatchesIndependentPixelCenters){
    auto c=gfx::canvas(33,29);gfx::Color bg{0,0,0,0},color{70,130,190,120};
    for(const auto a:std::array<std::array<int,4>,7>{{{{-3,2,30,17}},{{5,-6,9,23}},{{0,0,1,1}},{{2,2,1,21}},{{1,3,22,1}},{{-50,0,20,12}},{{18,15,19,18}}}}){
        gfx::clear(c,bg);const auto before=gfx::canvas_revision(c);gfx::ellipse(c,a[0],a[1],a[2],a[3],color);bool any=false;
        auto ww=static_cast<std::int64_t>(a[2])*a[2],hh=static_cast<std::int64_t>(a[3])*a[3];
        for(int y=0;y<29;++y)for(int x=0;x<33;++x){
            int u=x-a[0],v=y-a[1];auto dx=static_cast<std::int64_t>(2*u+1-a[2]),dy=static_cast<std::int64_t>(2*v+1-a[3]);
            bool inside=u>=0&&u<a[2]&&v>=0&&v<a[3]&&dx*dx*hh+dy*dy*ww<=ww*hh;any|=inside;
            EXPECT_EQ(gfx::get_pixel(c,x,y),inside?color:bg);
        }
        EXPECT_EQ(gfx::canvas_revision(c),before+(any?1:0));
    }
    const auto rev=gfx::canvas_revision(c);gfx::ellipse(c,std::numeric_limits<int>::max(),0,4096,4096,color);
    EXPECT_THROW(gfx::ellipse(c,0,0,0,1,color),std::runtime_error);EXPECT_EQ(gfx::canvas_revision(c),rev);gfx::close(c);
}
TEST(GraphicsTest, EllipseRgbaBuiltinMatchesSerializedVM){
    const std::string source=R"RVN(
        let c=gfx_canvas(9,7);gfx_clear_rgba(c,0,0,0,0);gfx_ellipse_rgba(c,0,0,9,7,70,130,190,120);
        println(gfx_get_pixel_rgba(c,0,0),gfx_get_pixel_rgba(c,4,3),gfx_get_pixel_rgba(c,8,6));gfx_close(c);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[0, 0, 0, 0] [70, 130, 190, 120] [0, 0, 0, 0]\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, AntialiasedEllipseUsesExactCoverageAndStraightAlpha){
    auto c=gfx::canvas(3,3);gfx::clear(c,{0,0,0,0});auto rev=gfx::canvas_revision(c);
    gfx::ellipse_aa(c,1,1,1,1,{80,160,240,255});
    EXPECT_EQ(gfx::get_pixel(c,1,1),(gfx::Color{80,160,240,191}));EXPECT_EQ(gfx::canvas_revision(c),rev+1);
    gfx::ellipse_aa(c,1,1,1,1,{80,160,240,255});EXPECT_EQ(gfx::get_pixel(c,1,1),(gfx::Color{80,160,240,239}));
    rev=gfx::canvas_revision(c);gfx::ellipse_aa(c,0,0,3,3,{20,30,40,0});
    gfx::ellipse_aa(c,std::numeric_limits<int>::min(),0,4096,30,{20,30,40,200});
    EXPECT_THROW(gfx::ellipse_aa(c,0,0,0,1,{20,30,40,200}),std::runtime_error);EXPECT_EQ(gfx::canvas_revision(c),rev);gfx::close(c);
}
TEST(GraphicsTest, AntialiasedEllipseBuiltinMatchesSerializedVM){
    const std::string source=R"RVN(
      let c=gfx_canvas(3,3);gfx_clear_rgba(c,0,0,0,0);gfx_ellipse_aa_rgba(c,1,1,1,1,80,160,240,255);
      println(gfx_get_pixel_rgba(c,1,1),gfx_get_pixel_rgba(c,0,0));gfx_close(c);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[80, 160, 240, 191] [0, 0, 0, 0]\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, AntialiasedRoundedRectMatchesCircleAndRectExtremes){
    auto a=gfx::canvas(25,25),b=gfx::canvas(25,25);
    const gfx::Color bg{20,30,40,120},fg{110,160,210,190};gfx::clear(a,bg);gfx::clear(b,bg);
    gfx::rounded_rectangle_aa(a,2,3,20,20,10,fg);gfx::ellipse_aa(b,2,3,20,20,fg);
    for(int y=0;y<25;++y)for(int x=0;x<25;++x)EXPECT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y));
    gfx::rounded_rectangle_aa(a,0,0,4,3,0,{10,20,30,255});EXPECT_EQ(gfx::get_pixel(a,0,0),(gfx::Color{10,20,30,255}));
    auto rev=gfx::canvas_revision(a);gfx::rounded_rectangle_aa(a,0,0,4096,4096,10,{1,2,3,0});
    gfx::rounded_rectangle_aa(a,std::numeric_limits<int>::min(),0,4096,4,10,fg);
    EXPECT_THROW(gfx::rounded_rectangle_aa(a,0,0,1,1,-1,fg),std::runtime_error);EXPECT_EQ(gfx::canvas_revision(a),rev);
    gfx::close(a);gfx::close(b);
}
TEST(GraphicsTest, AntialiasedRoundedRectBuiltinMatchesSerializedVM){
    const std::string source=R"RVN(
       let c=gfx_canvas(7,5);gfx_clear_rgba(c,0,0,0,0);
       gfx_rounded_rect_aa_rgba(c,0,0,7,5,2,20,50,90,255);
       println(gfx_get_pixel_rgba(c,0,0),gfx_get_pixel_rgba(c,3,2),gfx_get_pixel_rgba(c,6,4));gfx_close(c);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[20, 50, 90, 96] [20, 50, 90, 255] [20, 50, 90, 96]\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, SparseRoundedWidgetStyleChangesOnlyPaintAndReleasesStorage){
    namespace u=gfx::ui;auto t=u::create({u::Direction::Column,0,0,0,6,0});
    auto b=u::add(t,0,{u::Direction::Leaf,0,24,0,0,0});u::widget(t,b,{u::WidgetKind::Button,"",true,false});
    ASSERT_TRUE(u::layout(t,80,40));const auto rect=u::rect(t,b);
    auto c=gfx::canvas(80,40);u::damage_repaint(t,true);u::render(t,c,true);
    EXPECT_EQ(u::stats(t).rounded_paint_capacity_bytes,0u);
    EXPECT_TRUE(u::corner_radius(t,b,10));EXPECT_FALSE(u::corner_radius(t,b,10));EXPECT_EQ(u::rect(t,b),rect);
    EXPECT_EQ(u::hit(t,rect.x,rect.y),b);EXPECT_TRUE(u::render(t,c,false));
    EXPECT_EQ(gfx::get_pixel(c,rect.x,rect.y),(gfx::Color{14,21,34}));
    EXPECT_EQ(gfx::get_pixel(c,rect.x+20,rect.y+12),(gfx::Color{37,70,101}));
    EXPECT_GT(u::stats(t).rounded_paint_capacity_bytes,0u);
    EXPECT_THROW(u::corner_radius(t,b,65),std::runtime_error);
    EXPECT_TRUE(u::corner_radius(t,b,0));EXPECT_EQ(u::stats(t).rounded_paint_capacity_bytes,0u);
    EXPECT_TRUE(u::render(t,c,false));EXPECT_EQ(gfx::get_pixel(c,rect.x,rect.y),(gfx::Color{37,70,101}));
    u::close(t);gfx::close(c);
}
TEST(GraphicsTest, RoundedWidgetStyleBuiltinMatchesSerializedVM){
    const std::string source=R"RVN(
      let t=gfx_ui_create(["column",0,0,0,6,0]);let b=gfx_ui_add(t,0,["leaf",0,24,0,0,0]);
      gfx_ui_widget(t,b,["button","",true,false]);gfx_ui_layout(t,80,40);
      let c=gfx_canvas(80,40);let r=gfx_ui_rect(t,b);
      println(gfx_ui_corner_radius(t,b,10),gfx_ui_render(t,c,true),gfx_get_pixel(c,r[0],r[1]),gfx_ui_stats(t).rounded_paint_capacity_bytes>0);
      println(gfx_ui_corner_radius(t,b,0),gfx_ui_stats(t).rounded_paint_capacity_bytes);gfx_ui_close(t);gfx_close(c);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"true true [14, 21, 34] true\ntrue 0\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, GradientRectangleClipsWithoutStretchAndBlendsAlpha){
    auto c=gfx::canvas(4,4);gfx::clear(c,{0,0,0,0});
    gfx::gradient_rectangle(c,-1,0,5,4,{0,20,40,255},{200,220,240,255},false);
    EXPECT_EQ(gfx::get_pixel(c,0,0),(gfx::Color{50,70,90,255}));EXPECT_EQ(gfx::get_pixel(c,3,3),(gfx::Color{200,220,240,255}));
    gfx::clear(c,{0,0,0,0});gfx::gradient_rectangle(c,0,0,4,3,{50,100,150,0},{50,100,150,255},true);
    EXPECT_EQ(gfx::get_pixel(c,0,0),(gfx::Color{0,0,0,0}));EXPECT_EQ(gfx::get_pixel(c,0,1),(gfx::Color{50,100,150,128}));EXPECT_EQ(gfx::get_pixel(c,0,2),(gfx::Color{50,100,150,255}));
    auto rev=gfx::canvas_revision(c);
    gfx::gradient_rectangle(c,0,0,4,4,{1,2,3,0},{4,5,6,0},false);
    EXPECT_THROW(gfx::gradient_rectangle(c,0,0,0,1,{1,2,3,255},{4,5,6,255},true),std::runtime_error);
    EXPECT_EQ(gfx::canvas_revision(c),rev);gfx::close(c);
}
TEST(GraphicsTest, GradientBuiltinMatchesSerializedVM){
    const std::string source=R"RVN(
      let c=gfx_canvas(4,3);gfx_clear_rgba(c,0,0,0,0);
      gfx_gradient_rect(c,0,0,4,3,[0,20,40,255],[180,200,220,255],false);
      println(gfx_get_pixel_rgba(c,0,0),gfx_get_pixel_rgba(c,1,1),gfx_get_pixel_rgba(c,3,2));gfx_close(c);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[0, 20, 40, 255] [60, 80, 100, 255] [180, 200, 220, 255]\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, PolygonConcaveClippedEvenOddAndAlpha){
    auto c=gfx::canvas(6,6);gfx::clear(c,{0,0,0,0});
    const std::array<gfx::PolygonPoint,6> p{{{-1,-1},{5,-1},{5,2},{2,2},{2,5},{-1,5}}};
    const gfx::Color color{30,100,200,128};
    gfx::fill_polygon(c,p,color);
    EXPECT_EQ(gfx::get_pixel(c,0,0),color);EXPECT_EQ(gfx::get_pixel(c,4,1),color);
    EXPECT_EQ(gfx::get_pixel(c,1,4),color);EXPECT_EQ(gfx::get_pixel(c,2,2),(gfx::Color{0,0,0,0}));
    auto rev=gfx::canvas_revision(c);gfx::fill_polygon(c,p,{1,2,3,0});EXPECT_EQ(gfx::canvas_revision(c),rev);
    const std::array<gfx::PolygonPoint,3> invalid{{{0,0},{0,1},{gfx::max_polygon_coordinate+1,1}}};
    EXPECT_THROW(gfx::fill_polygon(c,invalid,color),std::runtime_error);EXPECT_EQ(gfx::canvas_revision(c),rev);gfx::close(c);
}
TEST(GraphicsTest, PolygonBuiltinMatchesSerializedVM){
    const std::string source=R"RVN(
      let c=gfx_canvas(4,4);gfx_clear_rgba(c,0,0,0,0);
      gfx_fill_polygon(c,[[0,0],[4,0],[0,4]],[20,80,140,128]);
      println(gfx_get_pixel_rgba(c,0,0),gfx_get_pixel_rgba(c,3,3));gfx_close(c);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[20, 80, 140, 128] [0, 0, 0, 0]\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, PolygonAAExactCoverageAndClipping){
    auto c=gfx::canvas(3,3);gfx::clear(c,{0,0,0,0});
    const std::array<gfx::PolygonPoint,3> p{{{0,0},{2,0},{0,2}}};
    gfx::fill_polygon_aa(c,p,{20,80,140,255});
    EXPECT_EQ(gfx::get_pixel(c,0,0),(gfx::Color{20,80,140,255}));
    EXPECT_EQ(gfx::get_pixel(c,1,0),(gfx::Color{20,80,140,96}));
    EXPECT_EQ(gfx::get_pixel(c,1,1),(gfx::Color{0,0,0,0}));
    auto rev=gfx::canvas_revision(c);gfx::fill_polygon_aa(c,p,{1,2,3,0});EXPECT_EQ(gfx::canvas_revision(c),rev);
    gfx::close(c);
}
TEST(GraphicsTest, PolygonAABuiltinMatchesSerializedVM){
    const std::string source=R"RVN(
      let c=gfx_canvas(3,3);gfx_clear_rgba(c,0,0,0,0);
      gfx_fill_polygon_aa(c,[[0,0],[2,0],[0,2]],[20,80,140,255]);
      println(gfx_get_pixel_rgba(c,0,0),gfx_get_pixel_rgba(c,1,0),gfx_get_pixel_rgba(c,2,2));gfx_close(c);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[20, 80, 140, 255] [20, 80, 140, 96] [0, 0, 0, 0]\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, OutlineAARoundedAndEllipsePreserveHoleAndSaturate){
    auto c=gfx::canvas(8,8);gfx::clear(c,{5,10,15,255});
    gfx::rounded_outline_aa(c,0,0,8,8,0,2,{35,70,140,255});
    EXPECT_EQ(gfx::get_pixel(c,0,0),(gfx::Color{35,70,140,255}));EXPECT_EQ(gfx::get_pixel(c,3,3),(gfx::Color{5,10,15,255}));
    gfx::clear(c,{0,0,0,0});gfx::ellipse_outline_aa(c,0,0,8,8,1,{20,80,140,255});
    EXPECT_EQ(gfx::get_pixel(c,3,3),(gfx::Color{0,0,0,0}));EXPECT_GT(gfx::get_pixel(c,3,0).a,0);
    auto b=gfx::canvas(8,8);gfx::clear(b,{0,0,0,0});gfx::clear(c,{0,0,0,0});
    gfx::ellipse_outline_aa(c,0,0,8,8,4,{20,80,140,128});gfx::ellipse_aa(b,0,0,8,8,{20,80,140,128});
    for(int y=0;y<8;++y)for(int x=0;x<8;++x)EXPECT_EQ(gfx::get_pixel(c,x,y),gfx::get_pixel(b,x,y));
    gfx::close(c);gfx::close(b);
}
TEST(GraphicsTest, OutlineAABuiltinMatchesSerializedVM){
    const std::string source=R"RVN(
      let c=gfx_canvas(8,8);gfx_clear_rgba(c,0,0,0,0);
      gfx_rounded_outline_aa_rgba(c,0,0,8,8,0,1,20,80,140,255);
      gfx_ellipse_outline_aa_rgba(c,1,1,6,6,1,30,90,150,255);
      println(gfx_get_pixel_rgba(c,0,0),gfx_get_pixel_rgba(c,3,3));gfx_close(c);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[20, 80, 140, 255] [0, 0, 0, 0]\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, SparseBorderWidgetStyleClipsAndReleasesStorage){
    namespace u=gfx::ui;auto t=u::create({u::Direction::Column,0,0,0,6,0});
    auto b=u::add(t,0,{u::Direction::Leaf,0,24,0,0,0});u::widget(t,b,{u::WidgetKind::Button,"",true,false});
    ASSERT_TRUE(u::layout(t,80,40));const auto r=u::rect(t,b);
    auto c=gfx::canvas(80,40);u::damage_repaint(t,true);u::render(t,c,true);
    const gfx::Color color{190,80,40,255};
    EXPECT_TRUE(u::border(t,b,3,color));EXPECT_FALSE(u::border(t,b,3,color));EXPECT_EQ(u::rect(t,b),r);
    EXPECT_TRUE(u::render(t,c,false));EXPECT_EQ(gfx::get_pixel(c,r.x+20,r.y),color);
    EXPECT_EQ(gfx::get_pixel(c,r.x+20,r.y+12),(gfx::Color{37,70,101}));
    EXPECT_TRUE(u::corner_radius(t,b,10));EXPECT_TRUE(u::render(t,c,false));
    EXPECT_EQ(gfx::get_pixel(c,r.x,r.y),(gfx::Color{14,21,34}));EXPECT_EQ(gfx::get_pixel(c,r.x+20,r.y),color);
    EXPECT_TRUE(u::border(t,b,0,color));EXPECT_GT(u::stats(t).rounded_paint_capacity_bytes,0u);
    EXPECT_TRUE(u::corner_radius(t,b,0));EXPECT_EQ(u::stats(t).rounded_paint_capacity_bytes,0u);
    EXPECT_THROW(u::border(t,b,65,color),std::runtime_error);
    u::close(t);gfx::close(c);
}
TEST(GraphicsTest, BorderWidgetStyleBuiltinMatchesSerializedVM){
    const std::string source=R"RVN(
      let t=gfx_ui_create(["column",0,0,0,6,0]);let b=gfx_ui_add(t,0,["leaf",0,24,0,0,0]);
      gfx_ui_widget(t,b,["button","",true,false]);gfx_ui_layout(t,80,40);
      let c=gfx_canvas(80,40);let r=gfx_ui_rect(t,b);
      println(gfx_ui_border(t,b,3,[190,80,40]),gfx_ui_render(t,c,true),gfx_get_pixel(c,r[0]+20,r[1]));
      println(gfx_ui_border(t,b,0,[0,0,0]),gfx_ui_stats(t).rounded_paint_capacity_bytes);gfx_ui_close(t);gfx_close(c);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"true true [190, 80, 40]\ntrue 0\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, PackedPollSnapshotPreservesOwnedTextAndOrderedEvents){
    gfx::Input input;input.quit=true;input.resized=true;input.width=320;input.height=240;
    input.mouse_x=-3;input.mouse_y=4;input.mouse_buttons=1;input.left_press_x=17;
    input.text_overflow=true;input.ui_overflow=true;
    const std::string payload("a\0b",3);
    input.text_events.push_back({gfx::EditAction::Insert,payload});
    input.ui_events.emplace_back(gfx::UiAction::Insert,1,2,payload);
    input.ui_events.emplace_back(gfx::UiAction::Wheel,3,4,"",-17);
    auto v=gfx::script_input::poll_value(std::move(input));const auto m=v.as_map();
    ASSERT_EQ(m->size(),19u);EXPECT_TRUE(m->at("quit").as_bool());EXPECT_TRUE(m->at("resized").as_bool());
    EXPECT_EQ(m->at("width").as_number(),320);EXPECT_EQ(m->at("mouse_x").as_number(),-3);
    EXPECT_TRUE(m->at("text_overflow").as_bool());EXPECT_TRUE(m->at("ui_overflow").as_bool());
    const auto text=m->at("text_events").as_array(),events=m->at("ui_events").as_array();
    ASSERT_EQ(text->size(),1u);ASSERT_EQ(events->size(),2u);
    const auto first=(*events)[0].as_array(),second=(*events)[1].as_array(),row=(*text)[0].as_array();
    ASSERT_EQ(first->size(),4u);ASSERT_EQ(second->size(),5u);ASSERT_EQ(row->size(),2u);
    EXPECT_EQ((*first)[3].as_string(),payload);EXPECT_EQ((*row)[1].as_string(),payload);
    EXPECT_EQ((*second)[4].as_number(),-17);EXPECT_EQ((*first)[1].as_number(),1);
    EXPECT_GE(first->capacity(),4u);EXPECT_GE(second->capacity(),5u);EXPECT_GE(row->capacity(),2u);
}

TEST(GraphicsTest, RadialGradientCenterClipAndSymmetry){
    auto c=gfx::canvas(5,5);gfx::clear(c,{0,0,0,0});
    gfx::gradient_radial(c,0,0,5,5,{20,40,80,255},{220,240,180,255});
    EXPECT_EQ(gfx::get_pixel(c,2,2),(gfx::Color{20,40,80,255}));
    EXPECT_EQ(gfx::get_pixel(c,0,0),(gfx::Color{0,0,0,0}));
    EXPECT_EQ(gfx::get_pixel(c,0,2),gfx::get_pixel(c,4,2));EXPECT_EQ(gfx::get_pixel(c,2,0),gfx::get_pixel(c,2,4));
    const auto edge=gfx::get_pixel(c,0,2);EXPECT_EQ(edge,(gfx::Color{180,200,160,255}));
    auto rev=gfx::canvas_revision(c);gfx::gradient_radial(c,0,0,5,5,{1,2,3,0},{4,5,6,0});EXPECT_EQ(gfx::canvas_revision(c),rev);
    EXPECT_THROW(gfx::gradient_radial(c,0,0,0,5,{1,2,3,255},{4,5,6,255}),std::runtime_error);
    gfx::clear(c,{0,0,0,0});gfx::gradient_radial(c,-2,-2,5,5,{20,40,80,128},{220,240,180,255});
    EXPECT_EQ(gfx::get_pixel(c,0,0),(gfx::Color{20,40,80,128}));gfx::close(c);
}
TEST(GraphicsTest, RadialGradientBuiltinMatchesSerializedVM){
    const std::string source=R"RVN(
       let c=gfx_canvas(5,5);gfx_clear_rgba(c,0,0,0,0);
       gfx_gradient_radial(c,0,0,5,5,[20,40,80,255],[220,240,180,255]);
       println(gfx_get_pixel_rgba(c,2,2),gfx_get_pixel_rgba(c,0,2),gfx_get_pixel_rgba(c,0,0));gfx_close(c);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[20, 40, 80, 255] [180, 200, 160, 255] [0, 0, 0, 0]\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, PrimitiveMeshConstructorsBoundsAndPoolLifecycle){
    const auto before=gfx::mesh_resources();
    auto b=gfx::create_box3({1,2,3},{30,90,150,255});auto s=gfx::create_sphere3(1,12,8,{50,100,150,255});
    auto t=gfx::create_tesseract4({1,1,1,1},{80,180,200,255});
    EXPECT_EQ(gfx::mesh3_stats(b).vertices,8u);EXPECT_EQ(gfx::mesh3_stats(b).faces,12u);
    EXPECT_EQ(gfx::mesh3_stats(s).vertices,86u);EXPECT_EQ(gfx::mesh3_stats(s).faces,168u);
    EXPECT_EQ(gfx::mesh4_stats(t).vertices,16u);EXPECT_EQ(gfx::mesh4_stats(t).faces,48u);
    EXPECT_THROW(gfx::create_sphere3(1,129,8,{1,2,3,255}),std::runtime_error);
    EXPECT_THROW(gfx::create_box3({0,1,1},{1,2,3,255}),std::runtime_error);
    EXPECT_THROW(gfx::create_tesseract4({1,1,1,1e10},{1,2,3,255}),std::runtime_error);
    gfx::close_mesh3(b);gfx::close_mesh3(s);gfx::close_mesh4(t);
    EXPECT_EQ(gfx::mesh_resources().count,before.count);EXPECT_EQ(gfx::mesh_resources().storage_bytes,before.storage_bytes);
}
TEST(GraphicsTest, PrimitiveMeshBuiltinMatchesSerializedVM){
    const std::string source=R"RVN(
      let b=gfx_mesh3_box([1,2,3],30,90,150);let s=gfx_mesh3_sphere(1,12,8,50,100,150);
      let t=gfx_mesh4_tesseract([1,1,1,1],80,180,200);
      println(gfx_mesh3_stats(b).vertices,gfx_mesh3_stats(s).faces,gfx_mesh4_stats(t).faces);
      gfx_mesh3_close(b);gfx_mesh3_close(s);gfx_mesh4_close(t);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"8 168 48\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, PrimitiveFrustumAndFourDimensionalPolytopeLifecycle){
    const auto before=gfx::mesh_resources();
    auto f=gfx::create_frustum3(1,0,2,16,{30,90,150,255});
    auto c=gfx::create_frustum3(1,1,2,16,{50,100,150,255});
    auto s=gfx::create_simplex4(1,{80,180,200,255});auto o=gfx::create_cross_polytope4(1,{90,120,210,255});
    EXPECT_EQ(gfx::mesh3_stats(f).vertices,18u);EXPECT_EQ(gfx::mesh3_stats(f).faces,32u);
    EXPECT_EQ(gfx::mesh3_stats(c).faces,64u);EXPECT_EQ(gfx::mesh4_stats(s).vertices,5u);
    EXPECT_EQ(gfx::mesh4_stats(s).faces,10u);EXPECT_EQ(gfx::mesh4_stats(o).vertices,8u);EXPECT_EQ(gfx::mesh4_stats(o).faces,32u);
    EXPECT_THROW(gfx::create_frustum3(0,0,1,16,{1,2,3,255}),std::runtime_error);
    EXPECT_THROW(gfx::create_simplex4(0,{1,2,3,255}),std::runtime_error);
    gfx::close_mesh3(f);gfx::close_mesh3(c);gfx::close_mesh4(s);gfx::close_mesh4(o);EXPECT_EQ(gfx::mesh_resources().count,before.count);
    EXPECT_EQ(gfx::mesh_resources().storage_bytes,before.storage_bytes);
}
TEST(GraphicsTest, PrimitiveFrustumAndPolytopeBuiltinMatchSerializedVM){
    const std::string source=R"RVN(
      let c=gfx_mesh3_frustum(1,0,2,16,30,90,150);let s=gfx_mesh4_simplex(1,80,180,200);let p=gfx_mesh4_cross_polytope(1,90,120,210);
      println(gfx_mesh3_stats(c).faces,gfx_mesh4_stats(s).faces,gfx_mesh4_stats(p).faces);
      gfx_mesh3_close(c);gfx_mesh4_close(s);gfx_mesh4_close(p);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"32 10 32\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, PrimitiveTorusAndDuoprismLifecycleAndBounds){
    const auto before=gfx::mesh_resources();
    auto t=gfx::create_torus3(2,1,16,12,{30,90,150,255});
    auto d=gfx::create_duoprism4(1,2,5,6,{90,120,210,255});
    EXPECT_EQ(gfx::mesh3_stats(t).vertices,192u);EXPECT_EQ(gfx::mesh3_stats(t).faces,384u);
    EXPECT_EQ(gfx::mesh4_stats(d).vertices,30u);EXPECT_EQ(gfx::mesh4_stats(d).faces,98u);
    EXPECT_THROW(gfx::create_torus3(1,1,16,12,{1,2,3,255}),std::runtime_error);
    EXPECT_THROW(gfx::create_duoprism4(1,2,65,6,{1,2,3,255}),std::runtime_error);
    gfx::close_mesh3(t);gfx::close_mesh4(d);EXPECT_EQ(gfx::mesh_resources().count,before.count);
    EXPECT_EQ(gfx::mesh_resources().storage_bytes,before.storage_bytes);
}
TEST(GraphicsTest, PrimitiveTorusAndDuoprismBuiltinMatchSerializedVM){
    const std::string source=R"RVN(
      let t=gfx_mesh3_torus(2,1,16,12,30,90,150);let d=gfx_mesh4_duoprism(1,2,5,6,90,120,210);
      println(gfx_mesh3_stats(t).vertices,gfx_mesh3_stats(t).faces,gfx_mesh4_stats(d).vertices,gfx_mesh4_stats(d).faces);
      gfx_mesh3_close(t);gfx_mesh4_close(d);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"192 384 30 98\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, HeightfieldGridBoundsAndRetainedPool){
    const auto before=gfx::mesh_resources();std::vector<double> h(12);
    for(std::size_t i=0;i<h.size();++i)h[i]=double(i)/10;
    auto m=gfx::create_heightfield3(4,3,1.0,h,{30,90,150,255});
    EXPECT_EQ(gfx::mesh3_stats(m).vertices,12u);EXPECT_EQ(gfx::mesh3_stats(m).faces,12u);
    EXPECT_THROW(gfx::create_heightfield3(4,3,1.0,std::span<const double>(h).first(11),{1,2,3,255}),std::runtime_error);
    h[1]=std::numeric_limits<double>::infinity();EXPECT_THROW(gfx::create_heightfield3(4,3,1.0,h,{1,2,3,255}),std::runtime_error);
    gfx::close_mesh3(m);EXPECT_EQ(gfx::mesh_resources().count,before.count);EXPECT_EQ(gfx::mesh_resources().storage_bytes,before.storage_bytes);
}
TEST(GraphicsTest, HeightfieldBuiltinMatchesSerializedVM){
    const std::string source=R"RVN(
      let m=gfx_mesh3_heightfield(4,3,1,[0,0,0,0,0,1,1,0,0,0,0,0],30,90,150);
      println(gfx_mesh3_stats(m).vertices,gfx_mesh3_stats(m).faces);gfx_mesh3_close(m);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"12 12\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, SmoothMeshLightingAmbientAndScratchLifecycle){
    auto m=gfx::create_sphere3(1,24,16,{180,120,80,255});
    auto a=gfx::canvas(140,100),b=gfx::canvas(140,100);
    gfx::clear(a,{0,0,0,255});gfx::clear(b,{0,0,0,255});
    gfx::draw_mesh3(a,m,{1,1,1},{0,0,0},{0,0,0});
    gfx::draw_mesh3_smooth_lit(b,m,{1,1,1},{0,0,0},{0,0,0},{0,1,-1},1);
    for(int y=0;y<100;++y)for(int x=0;x<140;++x)ASSERT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y));
    auto rev=gfx::canvas_revision(b);EXPECT_THROW(gfx::draw_mesh3_smooth_lit(b,m,{1,1,1},{0,0,0},{0,0,0},{0,0,0},.2),std::runtime_error);
    EXPECT_EQ(gfx::canvas_revision(b),rev);
    gfx::clear(a,{0,0,0,255});gfx::clear(b,{0,0,0,255});
    gfx::draw_mesh3_lit(a,m,{1,1,1},{0,0,0},{0,0,0},{0,1,-1},.2);
    gfx::draw_mesh3_smooth_lit(b,m,{1,1,1},{0,0,0},{0,0,0},{0,1,-1},.2);
    int differing=0;for(int y=0;y<100;++y)for(int x=0;x<140;++x)differing+=gfx::get_pixel(a,x,y)!=gfx::get_pixel(b,x,y);
    EXPECT_GT(differing,100);EXPECT_GT(gfx::mesh_resources().scratch_bytes,0u);gfx::close_mesh3(m);gfx::close(a);gfx::close(b);
}
TEST(GraphicsTest, SmoothMeshLightingBuiltinMatchesSerializedVM){
    const std::string source=R"RVN(
      let c=gfx_canvas(80,60);let m=gfx_mesh3_sphere(1,16,8,200,120,80);
      gfx_clear(c,0,0,0);gfx_mesh3_draw_smooth_lit(c,m,[1,1,1],[0,0,0],[0,0,0],[0,1,-1],1);
      println(gfx_get_pixel(c,40,30),gfx_mesh3_stats(m).faces);gfx_mesh3_close(m);gfx_close(c);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[200, 120, 80] 224\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, BackfaceCullingOptInPreservesPixelsAndDepth){
    auto c=gfx::canvas(96,80);auto a=gfx::Vec3{-1,-1,0},b=gfx::Vec3{0,1,0},d=gfx::Vec3{1,-1,0};
    EXPECT_FALSE(gfx::backface_culling(c));auto rev=gfx::canvas_revision(c);
    EXPECT_TRUE(gfx::set_backface_culling(c,true));EXPECT_FALSE(gfx::set_backface_culling(c,true));
    EXPECT_TRUE(gfx::backface_culling(c));EXPECT_EQ(gfx::canvas_revision(c),rev);
    auto memory=gfx::canvas_resources().depth_bytes;
    gfx::triangle3(c,a,d,b,{240,110,60,255});
    EXPECT_EQ(gfx::get_pixel(c,48,40),(gfx::Color{0,0,0,255}));EXPECT_FALSE(gfx::depth_at(c,48,40));
    EXPECT_EQ(gfx::canvas_resources().depth_bytes,memory);
    gfx::triangle3(c,a,b,d,{80,170,220,255});EXPECT_EQ(gfx::get_pixel(c,48,40),(gfx::Color{80,170,220,255}));
    EXPECT_TRUE(gfx::depth_at(c,48,40));EXPECT_TRUE(gfx::resize_canvas(c,100,80,false));EXPECT_TRUE(gfx::backface_culling(c));
    gfx::set_camera(c,{{0,0,-5},{0,0,0},{0,1,0},60,.1,50,4});EXPECT_TRUE(gfx::backface_culling(c));
    gfx::clear(c,{0,0,0,255});gfx::triangle3(c,a,d,b,{240,110,60,255});EXPECT_FALSE(gfx::depth_at(c,50,40));
    EXPECT_TRUE(gfx::set_backface_culling(c,false));gfx::triangle3(c,a,d,b,{240,110,60,255});
    EXPECT_EQ(gfx::get_pixel(c,50,40),(gfx::Color{240,110,60,255}));gfx::close(c);
}
TEST(GraphicsTest, BackfaceCullingBuiltinMatchesSerializedVM){
    const std::string source=R"RVN(
      let c=gfx_canvas(96,80);println(gfx_backface_culling(c),gfx_set_backface_culling(c,true),gfx_set_backface_culling(c,true));
      gfx_triangle3(c,[-1,-1,0],[1,-1,0],[0,1,0],200,100,50);
      println(gfx_get_pixel(c,48,40),gfx_depth_at(c,48,40)==nil);
      gfx_triangle3(c,[-1,-1,0],[0,1,0],[1,-1,0],10,20,30);println(gfx_get_pixel(c,48,40));gfx_close(c);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"false true false\n[0, 0, 0] true\n[10, 20, 30]\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, TriangleStageProfileOptInCountersAndRelease){
    auto c=gfx::canvas(96,80);auto a=gfx::Vec3{-1,-1,0},b=gfx::Vec3{0,1,0},d=gfx::Vec3{1,-1,0};
    const auto rev=gfx::canvas_revision(c);EXPECT_FALSE(gfx::triangle_profile(c).enabled);
    EXPECT_FALSE(gfx::reset_triangle_profile(c));EXPECT_TRUE(gfx::set_triangle_profiling(c,true));EXPECT_FALSE(gfx::set_triangle_profiling(c,true));EXPECT_EQ(gfx::canvas_revision(c),rev);
    gfx::set_backface_culling(c,true);
    gfx::triangle3(c,a,b,d,{10,20,30,255});gfx::triangle3(c,a,d,b,{10,20,30,255});
    gfx::triangle3(c,a,a,d,{10,20,30,255});
    gfx::triangle3(c,{100,0,0},{101,1,0},{101,-1,0},{10,20,30,255});
    auto s=gfx::triangle_profile(c);EXPECT_TRUE(s.enabled);EXPECT_EQ(s.submitted,4u);EXPECT_EQ(s.frustum_crossing,1u);EXPECT_EQ(s.fully_clipped,1u);
    EXPECT_EQ(s.projected,3u);EXPECT_EQ(s.invalid,1u);EXPECT_EQ(s.backfaces,1u);EXPECT_EQ(s.rasterized,1u);
    auto after=gfx::canvas_revision(c);EXPECT_TRUE(gfx::reset_triangle_profile(c));EXPECT_EQ(gfx::triangle_profile(c).submitted,0u);EXPECT_EQ(gfx::canvas_revision(c),after);
    EXPECT_TRUE(gfx::set_triangle_profiling(c,false));EXPECT_FALSE(gfx::triangle_profile(c).enabled);EXPECT_EQ(gfx::triangle_profile(c).projected,0u);EXPECT_FALSE(gfx::reset_triangle_profile(c));
    gfx::close(c);
}
TEST(GraphicsTest, TriangleStageProfileBuiltinMatchesSerializedVM){
    const std::string source=R"RVN(
      let c=gfx_canvas(96,80);gfx_set_backface_culling(c,true);println(gfx_triangle_profile_enable(c,true));
      gfx_triangle3(c,[-1,-1,0],[1,-1,0],[0,1,0],200,100,50);
      gfx_triangle3(c,[-1,-1,0],[0,1,0],[1,-1,0],10,20,30);
      let p=gfx_triangle_profile(c);println(p.enabled,p.submitted,p.projected,p.backfaces,p.rasterized);
      println(gfx_triangle_profile_reset(c),gfx_triangle_profile(c).submitted,gfx_triangle_profile_enable(c,false));gfx_close(c);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"true\ntrue 2 2 1 1\ntrue 0 true\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, Mesh4PickRecoversOriginalBarycentricThroughNearClip){
    const gfx::Vec4 a{-1,-1,0,0},b{1,-1,0,1},d{0,1,0,6};
    auto m=gfx::create_mesh4({a,b,d},{{{0,1,2},{120,180,200,255}}});auto c=gfx::canvas(300,200);
    const gfx::Vec4 scale{1,1,1,1},translation{0,0,0,0};const std::array<double,6> angles{};
    const gfx::Vec4 expected{0,-.2,0,2.7}; // barycentric .3,.3,.4
    for(bool ortho:{false,true}){
        gfx::set_camera(c,{{0,0,-5},{0,0,0},{0,1,0},60,.1,50,ortho?4.:0.});
        const auto projected=gfx::project4(expected,5);ASSERT_TRUE(projected);
        const auto screen=gfx::project3(c,*projected);ASSERT_TRUE(screen);
        auto revision=gfx::canvas_revision(c);
        const auto hit=gfx::pick_mesh4(c,m,{screen->x,screen->y},scale,angles,translation,5);
        ASSERT_TRUE(hit);EXPECT_EQ(hit->face,0u);EXPECT_NEAR(hit->position.w,expected.w,1e-8);
        EXPECT_NEAR(hit->position.y,expected.y,1e-8);EXPECT_NEAR(hit->barycentric.x,.3,1e-8);EXPECT_NEAR(hit->barycentric.y,.3,1e-8);
        EXPECT_NEAR(hit->barycentric.z,.4,1e-8);EXPECT_NEAR(hit->depth,5.,1e-8);
        EXPECT_EQ(gfx::canvas_revision(c),revision);EXPECT_FALSE(gfx::depth_at(c,150,100));
        EXPECT_FALSE(gfx::pick_mesh4(c,m,{-1,100},scale,angles,translation,5));
    }
    gfx::close_mesh4(m);gfx::close(c);
}
TEST(GraphicsTest, Mesh4PickBuiltinMatchesSerializedVM){
    const std::string source=R"RVN(
      let c=gfx_canvas(200,120);let m=gfx_mesh4_create([[-1,-1,0,0],[1,-1,0,0],[0,1,0,0]],[[0,1,2,100,180,200]]);
      let s=[1,1,1,1];let a=[0,0,0,0,0,0];let t=[0,0,0,0];let p=gfx_mesh4_pick(c,m,[100,60],s,a,t,5);
      println(p.face,p.position,p.barycentric,p.depth,gfx_mesh4_pick(c,m,[-1,60],s,a,t,5)==nil);gfx_mesh4_close(m);gfx_close(c);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"0 [0, 0, 0, 0] [0.25, 0.25, 0.5] 5 true\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, Mesh4PickBatchStableNearestAndOffscreenValidation){
    auto m=gfx::create_mesh4({{-1,-1,0,0},{1,-1,0,0},{0,1,0,0}},{{{0,1,2},{100,170,200,255}}});
    auto c=gfx::canvas(200,120);const auto revision=gfx::canvas_revision(c);
    const gfx::Vec4 s{1,1,1,1};const std::array<double,6> a{};
    std::vector<gfx::MeshInstance4> instances{{s,a,{0,0,0,0}},{s,a,{0,0,-1,0}},{s,a,{0,0,-1,0}},{s,a,{0,0,0,6}}};
    auto hit=gfx::pick_mesh4_batch(c,m,{100,60},instances,5);ASSERT_TRUE(hit);EXPECT_EQ(hit->instance,1u);EXPECT_EQ(hit->hit.face,0u);EXPECT_NEAR(hit->hit.depth,4.,1e-12);
    EXPECT_NEAR(hit->hit.barycentric.z,.5,1e-12);EXPECT_EQ(gfx::canvas_revision(c),revision);EXPECT_FALSE(gfx::depth_at(c,100,60));
    EXPECT_FALSE(gfx::pick_mesh4_batch(c,m,{-1,60},instances,5));
    instances.push_back({{1e10,1,1,1},a,{100,0,0,0}});
    EXPECT_THROW(gfx::pick_mesh4_batch(c,m,{-1,60},instances,5),std::runtime_error);
    EXPECT_THROW(gfx::pick_mesh4_batch(c,m,{100,60},instances,5),std::runtime_error);
    gfx::close_mesh4(m);gfx::close(c);
}
TEST(GraphicsTest, Mesh4PickBatchBuiltinMatchesSerializedVM){
    const std::string source=R"RVN(
      let c=gfx_canvas(200,120);let m=gfx_mesh4_create([[-1,-1,0,0],[1,-1,0,0],[0,1,0,0]],[[0,1,2,100,180,200]]);
      let s=[1,1,1,1];let a=[0,0,0,0,0,0];let rows=[[s,a,[0,0,0,0]],[s,a,[0,0,-1,0]],[s,a,[0,0,-1,0]]];
      let p=gfx_mesh4_pick_batch(c,m,[100,60],rows,5);
      println(p.instance,p.face,p.position,p.depth,gfx_mesh4_pick_batch(c,m,[-1,60],rows,5)==nil);gfx_mesh4_close(m);gfx_close(c);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"1 0 [0, 0, -1, 0] 4 true\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, ParagraphBitmapLineAlignmentAndValidation){
    namespace u=gfx::ui;
    auto t=u::create({u::Direction::Leaf});u::widget(t,0,{u::WidgetKind::Paragraph,"AB\r\nC\n\nDE",true,false,gfx::UiTextAlign::Center});u::layout(t,120,80);
    auto a=gfx::canvas(120,80),b=gfx::canvas(120,80);u::render(t,a);
    const u::Theme theme{};
    gfx::clear(b,theme.background);
    for(const auto& [line,y]:std::array<std::pair<std::string,int>,3>{{{"AB",4},{"C",20},{"DE",52}}}){
        const int x=8+(104-gfx::text_size(line,2).width)/2;gfx::text(b,x,y,line,2,theme.foreground);
    }
    for(int y=0;y<80;++y)for(int x=0;x<120;++x)ASSERT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y))<<x<<","<<y;
    const auto access=u::accessibility_snapshot(t);ASSERT_EQ(access.size(),1u);EXPECT_EQ(access[0].kind,u::WidgetKind::Paragraph);EXPECT_FALSE(access[0].focusable);
    EXPECT_THROW(u::set_label(t,0,"bad\rline"),std::runtime_error);
    EXPECT_THROW(u::set_label(t,0,std::string(64,'\n')),std::runtime_error);
    EXPECT_FALSE(u::set_label(t,0,"AB\r\nC\n\nDE"));u::close(t);gfx::close(a);gfx::close(b);
}
TEST(GraphicsTest, ParagraphBuiltinMatchesSerializedVM){
    const std::string source=R"RVN(
      let c=gfx_canvas(120,80);let t=gfx_ui_create(["leaf",0,0,0,0,0]);
      gfx_ui_widget(t,0,["paragraph","AB"+char(10)+"C",true,false,"center"]);
      gfx_ui_layout(t,120,80);gfx_ui_render(t,c,false);let info=gfx_ui_accessibility(t,false);
      println(info[0].role,info[0].focusable,gfx_ui_set_label(t,0,"AB"+char(10)+"C"));
      gfx_ui_close(t);gfx_close(c);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"paragraph false false\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, WrappedParagraphGreedyBitmapAndStableDamage){
    namespace u=gfx::ui;const u::Theme theme{};
    auto t=u::create({u::Direction::Leaf});u::widget(t,0,{u::WidgetKind::WrappedParagraph,"one two three\nabcdefgh",true,false});
    u::layout(t,88,100);auto a=gfx::canvas(88,100),b=gfx::canvas(88,100);
    u::damage_repaint(t,true);u::render(t,a);
    gfx::clear(b,theme.background);int y=4;
    for(const auto line:{"one","two","three","abcdef","gh"}){gfx::text(b,8,y,line,2,theme.foreground);y+=16;}
    for(int yy=0;yy<100;++yy)for(int x=0;x<88;++x)ASSERT_EQ(gfx::get_pixel(a,x,yy),gfx::get_pixel(b,x,yy))<<x<<","<<yy;
    ASSERT_TRUE(u::set_label(t,0,"alpha beta"));ASSERT_TRUE(u::render(t,a));u::render(t,b,true);
    for(int yy=0;yy<100;++yy)for(int x=0;x<88;++x)ASSERT_EQ(gfx::get_pixel(a,x,yy),gfx::get_pixel(b,x,yy));
    u::close(t);gfx::close(a);gfx::close(b);
}
TEST(GraphicsTest, WrappedParagraphBuiltinMatchesSerializedVM){
    const std::string source=R"RVN(
      let c=gfx_canvas(88,100);let t=gfx_ui_create(["leaf",0,0,0,0,0]);
      gfx_ui_widget(t,0,["wrapped_paragraph","one two three",true,false]);
      gfx_ui_layout(t,88,100);println(gfx_ui_render(t,c,false),gfx_ui_accessibility(t,false)[0].role,gfx_ui_render(t,c,false));
      gfx_ui_close(t);gfx_close(c);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"true paragraph false\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, InlineChoiceHelperOrderedSelectionAndStableLabels){
    const std::string source=R"RVN(
import "stdlib/graphics";
let t=gfx_ui_create(["column",0,0,0,10,6]);
let before=gfx_ui_stats(t).nodes;let errors=0;
try{graphics_ui_choice_create(t,0,"Bad",["good",""],0,true);}catch(e){errors+=1;}
try{graphics_ui_choice_create(t,0,"Bad",["good"],3,true);}catch(e){errors+=1;}
assert(errors==2&&gfx_ui_stats(t).nodes==before,"invalid creation prevalidation");
let names=["Low","Medium","High"];
let c=graphics_ui_choice_create(t,0,"Quality",names,1,true);
names[1]="changed";assert(graphics_ui_choice_value(c)=="Medium","label snapshot");
gfx_ui_layout(t,300,240);
assert(graphics_ui_choice_dispatch(c,{"activations":[[c.section.header,true]]}),"open");
assert(c.section.expanded&&gfx_ui_shown(t,c.section.body),"open body");
gfx_ui_layout(t,300,240);gfx_ui_set_focus(t,c.buttons[2],false);
assert(graphics_ui_choice_dispatch(c,{"focus":c.buttons[2],"activations":[[c.buttons[2],true]]}),"select");
assert(!c.section.expanded&&c.selected==2&&graphics_ui_choice_value(c)=="High","close and select");
gfx_ui_layout(t,300,240);assert(gfx_ui_focused(t)==c.section.header,"focus restored");
assert(!graphics_ui_choice_select(c,2,false),"same selection");
try{graphics_ui_choice_select(c,99,true);}catch(e){errors+=1;}
assert(errors==3&&c.selected==2,"invalid select unchanged");
let c2=graphics_ui_choice_create(t,0,"Mode",["A","B","C"],0,false);
gfx_ui_layout(t,300,240);
assert(graphics_ui_choice_dispatch(c2,{"activations":[[c2.section.header,true],[c2.buttons[1],true],[c2.buttons[2],true]]}),"ordered");
assert(c2.section.expanded&&c2.selected==2&&gfx_ui_checked(t,c2.buttons[2]),"stay open");
assert(!gfx_ui_checked(t,c2.buttons[1]),"exclusive");
gfx_ui_layout(t,300,240);
println(graphics_ui_choice_value(c),graphics_ui_choice_value(c2));gfx_ui_close(t);

    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto stmts=parser.parse();ASSERT_FALSE(parser.has_error());
    std::ostringstream out;Interpreter interpreter(out);interpreter.interpret(stmts);
    EXPECT_EQ(out.str(),"High C\n");
}

TEST(GraphicsTest, VirtualListOversizedViewportDisablesStaleRowsAndRecovers) {
    const std::string source=R"RVN(
import "stdlib/graphics";
let t=gfx_ui_create(["column",0,0,0,0,0]);let l=graphics_ui_virtual_list(t,0,1000000,20,4);
let calls=0;
fn bind(tree,slot,index){calls+=1;assert(graphics_ui_virtual_activation(l,slot)==index,"logical index");gfx_ui_widget(tree,slot,["button",str(index),index!=999998,false]);}
gfx_ui_layout(t,120,60);
assert(graphics_ui_virtual_refresh(l,bind),"first");assert(calls==4,"initial binds");
gfx_ui_set_scroll(t,0,2000);graphics_ui_virtual_refresh(l,bind);
assert(calls==8&&l.first==100,"scroll binds");
gfx_ui_layout(t,120,120);let caught=false;
try{graphics_ui_virtual_refresh(l,bind);}catch(e){caught=true;}
assert(caught&&l.first==-1,"too small invalidates");
for slot in l.slots{assert(!gfx_ui_enabled(t,slot),"disable stale");}
let e=gfx_ui_dispatch_events(t,{"mouse_x":5,"mouse_y":5,"ui_events":[[7,5,5,""]]});
assert(len(e.activations)==0,"no stale activation");
gfx_ui_layout(t,120,60);assert(graphics_ui_virtual_refresh(l,bind)&&calls==12,"recovery");
assert(graphics_ui_virtual_focus(l,999999,bind,"end"),"focus last");
assert(graphics_ui_virtual_focused_index(l)==999999,"focus mapping");
assert(!graphics_ui_virtual_focus(l,999998,bind,"end"),"disabled logical row");
println(caught,gfx_ui_stats(t).nodes,graphics_ui_virtual_focused_index(l),calls);gfx_ui_close(t);

    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto statements=parser.parse();ASSERT_FALSE(parser.has_error());
    std::ostringstream out;Interpreter interp(out);interp.interpret(statements);
    EXPECT_EQ(out.str(),"true 5 -1 19\n");
}

TEST(GraphicsTest, FrustumClipPreservesTexturedFanOrderPixelsAndDepth){
    const auto original=gfx::canvas(64,64),reference=gfx::canvas(64,64),tex=gfx::canvas(4,4);
    for(int y=0;y<4;++y)for(int x=0;x<4;++x)
        gfx::pixel(tex,x,y,{static_cast<std::uint8_t>(x*70),static_cast<std::uint8_t>(y*70),100,255});
    constexpr gfx::Vec3 a{-.75,-.75,2},b{.75,-.75,2},c{0,.75,0};
    constexpr gfx::Vec3 first{-.375,0,1},last{.375,0,1};
    constexpr gfx::Vec2 ua{0,0},ub{1,0},uc{.5,1},uf{.25,.5},ul{.75,.5};
    constexpr gfx::Color white{255,255,255,255},black{0,0,0,255};
    gfx::set_triangle_profiling(original,true);
    for(double ortho:{0.,2.}){
        const gfx::Camera camera{{0,0,0},{0,0,1},{0,1,0},90,1,10,ortho};
        gfx::set_camera(original,camera);gfx::set_camera(reference,camera);
        gfx::clear(original,black);gfx::clear(reference,black);gfx::reset_triangle_profile(original);
        gfx::textured_triangle3(original,tex,a,b,c,ua,ub,uc,white);
        gfx::textured_triangle3(reference,tex,first,a,b,uf,ua,ub,white);
        gfx::textured_triangle3(reference,tex,first,b,last,uf,ub,ul,white);
        std::size_t covered=0;
        for(int y=0;y<64;++y)for(int x=0;x<64;++x){
            EXPECT_EQ(gfx::get_pixel(original,x,y),gfx::get_pixel(reference,x,y));
            EXPECT_EQ(gfx::depth_at(original,x,y),gfx::depth_at(reference,x,y));
            if(gfx::depth_at(original,x,y))++covered;
        }
        EXPECT_GT(covered,100u);
        const auto stats=gfx::triangle_profile(original);
        EXPECT_EQ(stats.submitted,1u);EXPECT_EQ(stats.frustum_crossing,1u);
        EXPECT_EQ(stats.fully_clipped,0u);EXPECT_EQ(stats.projected,2u);
    }
    gfx::close(tex);gfx::close(reference);gfx::close(original);
}

TEST(GraphicsTest, VirtualListWidePoolKeepsActualOffsetAndInactiveTail){
    const std::string source=R"RVN(
import "stdlib/graphics";
let t=gfx_ui_create(["column",0,0,0,0,0]);
// A preexisting child makes the pool's first index nonzero.
let head=gfx_ui_add(t,0,["leaf",0,20,0,0,0]);
let l=graphics_ui_virtual_list(t,0,1000000,20,1024);
let calls=0;let sum=0;let matches=true;
fn bind(tree,slot,index){calls+=1;sum+=index;matches=matches&&gfx_ui_virtual_index(tree,0,slot)==index;gfx_ui_set_label(tree,slot,str(index));}
gfx_ui_layout(t,120,80);
assert(graphics_ui_virtual_refresh(l,bind)&&calls==1024&&matches,"initial ordered pool");
println(calls,sum,graphics_ui_virtual_activation(l,l.slots[0]));
gfx_ui_set_scroll(t,0,19999500);calls=0;sum=0;graphics_ui_virtual_refresh(l,bind);
println(calls,sum,graphics_ui_virtual_activation(l,l.slots[0]),matches);
graphics_ui_virtual_reconfigure(l,4,20);gfx_ui_layout(t,120,80);calls=0;sum=0;graphics_ui_virtual_refresh(l,bind);
println(calls,sum,gfx_ui_enabled(t,l.slots[2]),gfx_ui_enabled(t,l.slots[3]));
println(graphics_ui_virtual_focus(l,3,bind),graphics_ui_virtual_focused_index(l));
println(matches,gfx_ui_stats(t).nodes);gfx_ui_close(t);

    )RVN";
    Lexer lexer(source);Parser parser(lexer.tokenize());auto stmts=parser.parse();ASSERT_FALSE(parser.has_error());
    std::ostringstream out;Interpreter interp(out);interp.interpret(stmts);
    EXPECT_EQ(out.str(),"1024 524800 1\n24 23999700 999976 true\n3 6 true false\ntrue 3\ntrue 1026\n");
}

TEST(GraphicsTest, SmoothMeshBatchMatchesScalarAndValidatesBeforeMutation){
    const auto m=gfx::create_sphere3(1,16,8,{180,120,80,255});
    const auto a=gfx::canvas(112,84),b=gfx::canvas(112,84);
    const std::vector<gfx::MeshInstance3> rows{
        {{1,.8,.9},{.2,.1,.3},{-1.1,0,0}},
        {{-.9,1.1,.7},{.4,-.25,.1},{1.1,.2,.4}},
        {{.6,.6,.6},{0,0,0},{0,.5,-1}},
        {{1,1,1},{0,0,0},{40,0,0}}};
    constexpr gfx::Vec3 light{.2,1,-1};
    for(double ortho:{0.,5.})for(double ambient:{0.,.28,1.})for(bool cull:{false,true}){
        const gfx::Camera camera{{0,0,-4},{0,0,0},{0,1,0},70,.1,50,ortho};
        gfx::set_camera(a,camera);gfx::set_camera(b,camera);
        gfx::set_backface_culling(a,cull);gfx::set_backface_culling(b,cull);
        gfx::clear(a,{10,12,14,255});gfx::clear(b,{10,12,14,255});
        gfx::draw_mesh3_batch_smooth_lit(a,m,rows,light,ambient);
        for(const auto& row:rows)gfx::draw_mesh3_smooth_lit(b,m,row.scale,row.radians,row.translation,light,ambient);
        for(int y=0;y<84;++y)for(int x=0;x<112;++x){
            ASSERT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y));
            ASSERT_EQ(gfx::depth_at(a,x,y),gfx::depth_at(b,x,y));
        }
    }
    const auto rev=gfx::canvas_revision(a);
    gfx::draw_mesh3_batch_smooth_lit(a,m,{},light,.4);EXPECT_EQ(gfx::canvas_revision(a),rev);
    auto bad=rows;bad.back().scale.x=std::numeric_limits<double>::infinity();
    EXPECT_THROW(gfx::draw_mesh3_batch_smooth_lit(a,m,bad,light,.4),std::runtime_error);
    EXPECT_THROW(gfx::draw_mesh3_batch_smooth_lit(a,m,rows,{0,0,0},.4),std::runtime_error);
    EXPECT_EQ(gfx::canvas_revision(a),rev);
    gfx::close_mesh3(m);gfx::close(a);gfx::close(b);
}
TEST(GraphicsTest, SmoothMeshBatchBuiltinMatchesSerializedVM){
    const std::string source=R"RVN(
        let c=gfx_canvas(80,60);let m=gfx_mesh3_sphere(1,16,8,200,120,80);
        let rows=[[[1,1,1],[0,0,0],[0,0,0]]];
        gfx_clear(c,0,0,0);gfx_mesh3_draw_batch_smooth_lit(c,m,rows,[0,1,-1],1);
        println(gfx_get_pixel(c,40,30),gfx_mesh3_stats(m).faces);gfx_mesh3_close(m);gfx_close(c);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[200, 120, 80] 224\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, SmoothUiImageFiltersPremultipliedAtlasPixelsAndDamage){
    constexpr gfx::Color background{10,40,60,255};
    const auto atlas=gfx::canvas(4,1),a=gfx::canvas(3,3),b=gfx::canvas(3,3);
    gfx::clear(atlas,{0,255,0,255});gfx::pixel(atlas,1,0,{250,20,30,255});gfx::pixel(atlas,2,0,{0,0,255,0});
    const gfx::UiPaint p{0,0,3,3,background,background,background,"",false,false,false,false};
    std::array<gfx::UiImagePaint,1> images{{{0,atlas,gfx::UiImageFit::ContainSmooth,255,0,0,{1,0,2,1}}}};
    ASSERT_TRUE(gfx::paint_ui(a,3,3,background,1,std::span(&p,1),{}, {},{},images));
    EXPECT_EQ(gfx::get_pixel(a,0,1),(gfx::Color{250,20,30,255}));
    EXPECT_EQ(gfx::get_pixel(a,1,1),(gfx::Color{130,30,45,255}));
    EXPECT_EQ(gfx::get_pixel(a,2,1),background);
    for(int x=0;x<3;++x){EXPECT_EQ(gfx::get_pixel(a,x,0),background);EXPECT_EQ(gfx::get_pixel(a,x,2),background);}
    images[0].fit=gfx::UiImageFit::StretchSmooth;images[0].opacity=128;
    ASSERT_TRUE(gfx::paint_ui(a,3,3,background,1,std::span(&p,1),{}, {},{},images));
    EXPECT_EQ(gfx::get_pixel(a,1,0),(gfx::Color{70,35,52,255}));
    // Change source and repaint clipped regions separately; sampling still
    // uses original widget coordinates rather than the dirty rectangle.
    gfx::pixel(atlas,1,0,{20,240,40,255});
    ASSERT_TRUE(gfx::paint_ui(b,3,3,background,1,std::span(&p,1),{}, {},{},images));
    ASSERT_TRUE(gfx::paint_ui(a,3,3,background,1,std::span(&p,1),gfx::UiDamage{0,0,1,3},{},{},images));
    ASSERT_TRUE(gfx::paint_ui(a,3,3,background,1,std::span(&p,1),gfx::UiDamage{1,0,2,3},{},{},images));
    for(int y=0;y<3;++y)for(int x=0;x<3;++x)EXPECT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y));
    gfx::close(atlas);gfx::close(a);gfx::close(b);
}
TEST(GraphicsTest, SmoothUiImageBuiltinsAndRegionMatchSerializedVM){
    const std::string source=R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,0]);let n=gfx_ui_add(t,0,["leaf",0,3,0,0,0]);
        gfx_ui_widget(t,n,["image","",true,false]);gfx_ui_layout(t,3,3);
        let atlas=gfx_canvas(4,1);gfx_clear(atlas,0,255,0);gfx_pixel_rgba(atlas,1,0,250,20,30,255);gfx_pixel_rgba(atlas,2,0,0,0,255,0);
        let c=gfx_canvas(3,3);println(gfx_ui_image_region(t,n,atlas,[1,0,2,1],"contain_smooth",255));gfx_ui_render(t,c,true);
        println(gfx_get_pixel(c,0,1),gfx_get_pixel(c,1,1),gfx_get_pixel(c,2,1));
        println(gfx_ui_image(t,n,atlas,"stretch_smooth",128));gfx_ui_render(t,c,true);println(gfx_get_pixel(c,0,0));
        gfx_ui_close(t);gfx_close(c);gfx_close(atlas);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),out.str());EXPECT_NE(ast.str().find("[250, 20, 30]"),std::string::npos);
}

TEST(GraphicsTest, SmoothSpriteBatchAlphaFlipsAtlasAndAtomicValidation){
    const auto atlas=gfx::canvas(4,1),a=gfx::canvas(3,1),b=gfx::canvas(3,1);
    constexpr gfx::Color hidden{12,34,56,0},red{255,0,0,255};
    gfx::clear(atlas,{0,255,0,255});gfx::pixel(atlas,1,0,red);gfx::pixel(atlas,2,0,{0,0,255,0});
    gfx::clear(a,hidden);gfx::clear(b,hidden);
    gfx::Sprite sprite{1,0,2,1,0,0,3,1,255};
    gfx::blit_sprites_smooth(a,atlas,std::span(&sprite,1));
    EXPECT_EQ(gfx::get_pixel(a,0,0),red);EXPECT_EQ(gfx::get_pixel(a,1,0),(gfx::Color{255,0,0,128}));EXPECT_EQ(gfx::get_pixel(a,2,0),hidden);
    sprite.flip_x=true;gfx::blit_sprites_smooth(b,atlas,std::span(&sprite,1));
    for(int x=0;x<3;++x)EXPECT_EQ(gfx::get_pixel(a,x,0),gfx::get_pixel(b,2-x,0));
    gfx::clear(b,hidden);sprite.flip_x=false;sprite.x=-1;
    gfx::blit_sprites_smooth(b,atlas,std::span(&sprite,1));
    EXPECT_EQ(gfx::get_pixel(b,0,0),gfx::get_pixel(a,1,0));EXPECT_EQ(gfx::get_pixel(b,1,0),hidden);
    const auto revision=gfx::canvas_revision(a);
    auto invalid=sprite;invalid.sw=5;const std::array<gfx::Sprite,2> batch{sprite,invalid};
    EXPECT_THROW(gfx::blit_sprites_smooth(a,atlas,batch),std::runtime_error);
    EXPECT_THROW(gfx::blit_sprites_smooth(a,a,std::span(&sprite,1)),std::runtime_error);
    EXPECT_EQ(gfx::canvas_revision(a),revision);
    // Exact unscaled path, including alpha rounding and both flip flags.
    gfx::clear(a,{30,60,90,77});gfx::clear(b,{30,60,90,77});
    sprite={1,0,2,1,0,0,2,1,123,true,true};
    gfx::blit_sprites(a,atlas,std::span(&sprite,1));gfx::blit_sprites_smooth(b,atlas,std::span(&sprite,1));
    for(int x=0;x<3;++x)EXPECT_EQ(gfx::get_pixel(a,x,0),gfx::get_pixel(b,x,0));
    gfx::close(atlas);gfx::close(a);gfx::close(b);
}
TEST(GraphicsTest, SmoothSpriteBatchBuiltinMatchesSerializedVM){
    const std::string source=R"RVN(
        let a=gfx_canvas(2,1);let b=gfx_canvas(3,1);
        gfx_pixel_rgba(a,0,0,255,0,0,255);gfx_pixel_rgba(a,1,0,0,0,255,0);
        gfx_clear_rgba(b,12,34,56,0);gfx_blit_sprites_smooth(b,a,[[0,0,2,1,0,0,3,1,255]]);
        println(gfx_get_pixel_rgba(b,0,0),gfx_get_pixel_rgba(b,1,0),gfx_get_pixel_rgba(b,2,0));
        gfx_close(a);gfx_close(b);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[255, 0, 0, 255] [255, 0, 0, 128] [12, 34, 56, 0]\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, SpriteLayersMixedFilterBuiltinMatchesSerializedVM){
    const std::string source=R"RVN(
        let a=gfx_canvas(2,1);let b=gfx_canvas(3,1);
        gfx_pixel_rgba(a,0,0,255,0,0,255);gfx_pixel_rgba(a,1,0,0,0,255,0);
        gfx_clear_rgba(b,12,34,56,0);gfx_blit_sprite_layers(b,[[a,0,0,2,1,0,0,3,1,255,"smooth"],[a,0,0,1,1,2,0,1,1,255,true,false,"nearest"]]);
        println(gfx_get_pixel_rgba(b,0,0),gfx_get_pixel_rgba(b,1,0),gfx_get_pixel_rgba(b,2,0));
        gfx_close(a);gfx_close(b);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"[255, 0, 0, 255] [255, 0, 0, 128] [255, 0, 0, 255]\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, RotatedSpriteSmoothCameraAndAxisAlignedParity){
    const auto atlas=gfx::canvas(4,3),a=gfx::canvas(63,57),b=gfx::canvas(63,57);
    gfx::clear(atlas,{0,255,0,255});gfx::pixel(atlas,1,1,{255,0,0,255});gfx::pixel(atlas,2,1,{0,0,255,0});
    const gfx::Color background{12,34,56,0};
    auto equal=[&]{for(int y=0;y<57;++y)for(int x=0;x<63;++x)ASSERT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y));};
    gfx::Sprite sprite{1,1,2,1,-4,6,50,17,231,true,false};
    gfx::clear(a,background);gfx::clear(b,background);
    gfx::RotatedSprite rotated{sprite,0,true};
    gfx::blit_sprites_smooth(a,atlas,std::span(&sprite,1));gfx::blit_rotated_sprites(b,atlas,std::span(&rotated,1));equal();
    gfx::clear(a,background);gfx::clear(b,background);
    gfx::set_camera2(a,{{10,20},2,15});
    gfx::WorldSprite w{1,1,2,1,{10,20},10,14,27,200,true,false,true};
    ASSERT_EQ(gfx::blit_world_sprites(a,atlas,std::span(&w,1)),1u);
    const auto pos=gfx::project2(a,w.center);
    rotated={{1,1,2,1,static_cast<int>(std::lround(pos.x-10)),static_cast<int>(std::lround(pos.y-14)),20,28,200,true,false},42,true};
    gfx::blit_rotated_sprites(b,atlas,std::span(&rotated,1));equal();
    const auto before=gfx::canvas_revision(a);auto invalid=w;invalid.height=-1;
    EXPECT_THROW(gfx::blit_world_sprites(a,atlas,std::array{w,invalid}),std::runtime_error);
    EXPECT_EQ(gfx::canvas_revision(a),before);
    // Invisible green and blue texels outside the chosen region or with
    // zero alpha contribute no unwanted color, even under rotation.
    for(int y=0;y<57;++y)for(int x=0;x<63;++x){
        const auto c=gfx::get_pixel(a,x,y);if(c.a){EXPECT_EQ(c.r,255);EXPECT_EQ(c.g,0);EXPECT_EQ(c.b,0);}
    }
    gfx::close(atlas);gfx::close(a);gfx::close(b);
}
TEST(GraphicsTest, RotatedSpriteSmoothBuiltinMatchesSerializedVM){
    const std::string source=R"RVN(
        let a=gfx_canvas(2,1);let b=gfx_canvas(3,1);let c=gfx_canvas(3,1);
        gfx_pixel_rgba(a,0,0,255,0,0,255);gfx_pixel_rgba(a,1,0,0,0,255,0);
        gfx_clear_rgba(b,12,34,56,0);gfx_clear_rgba(c,12,34,56,0);
        gfx_blit_rotated_sprites(b,a,[[0,0,2,1,0,0,3,1,255,0,"smooth"]]);
        gfx_camera2(c,[0,0],1,0);
        println(gfx_blit_world_sprites(c,a,[[0,0,2,1,0,0,3,1,0,255,false,false,"smooth"]]));
        println(gfx_get_pixel_rgba(b,1,0),gfx_get_pixel_rgba(c,1,0));gfx_close(a);gfx_close(b);gfx_close(c);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"1\n[255, 0, 0, 128] [255, 0, 0, 128]\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, TextureFilteringIsOptInOpaqueAndDepthPreserving){
    auto atlas=gfx::canvas(2,2),c=gfx::canvas(80,60),reference=gfx::canvas(80,60);
    gfx::pixel(atlas,0,0,{255,0,0,0});gfx::pixel(atlas,1,0,{0,255,0,255});
    gfx::pixel(atlas,0,1,{0,0,255,0});gfx::pixel(atlas,1,1,{255,255,255,255});
    const gfx::Color tint{128,255,200},bg{9,11,13};
    for(auto id:{c,reference})gfx::set_camera(id,{{0,0,0},{0,0,1},{0,1,0},90,1,20,2});
    const auto rev=gfx::canvas_revision(c);EXPECT_FALSE(gfx::texture_smoothing(c));EXPECT_TRUE(gfx::set_texture_smoothing(c,true));EXPECT_FALSE(gfx::set_texture_smoothing(c,true));EXPECT_EQ(gfx::canvas_revision(c),rev);EXPECT_FALSE(gfx::texture_smoothing(reference));
    std::vector<gfx::Vec3> v{{-1,-1,3},{1,-1,3},{0,1,3}};
    std::vector<gfx::Vec2> uv{{.5,.5}};
    std::vector<gfx::TexturedMeshFace> faces{{{0,1,2},{0,0,0},tint}};
    auto mesh=gfx::create_textured_mesh3(v,uv,faces);
    gfx::clear(c,bg);gfx::clear(reference,bg);
    gfx::textured_triangle3(c,atlas,v[0],v[1],v[2],uv[0],uv[0],uv[0],tint);
    gfx::draw_textured_mesh3(reference,atlas,mesh,{1,1,1},{0,0,0},{0,0,0});
    EXPECT_EQ(gfx::get_pixel(c,40,30),(gfx::Color{64,128,100,255}));
    EXPECT_EQ(gfx::get_pixel(reference,40,30),tint);
    for(int y=0;y<60;++y)for(int x=0;x<80;++x)EXPECT_EQ(gfx::depth_at(c,x,y),gfx::depth_at(reference,x,y));
    ASSERT_TRUE(gfx::set_texture_smoothing(reference,true));gfx::clear(reference,bg);
    gfx::draw_textured_mesh3(reference,atlas,mesh,{1,1,1},{0,0,0},{0,0,0});
    for(int y=0;y<60;++y)for(int x=0;x<80;++x)ASSERT_EQ(gfx::get_pixel(c,x,y),gfx::get_pixel(reference,x,y));
    ASSERT_TRUE(gfx::set_texture_smoothing(c,false));gfx::clear(c,bg);
    gfx::textured_triangle3(c,atlas,v[0],v[1],v[2],uv[0],uv[0],uv[0],tint);EXPECT_EQ(gfx::get_pixel(c,40,30),tint);
    gfx::close_mesh3(mesh);for(auto id:{atlas,c,reference})gfx::close(id);
}
TEST(GraphicsTest, TextureFilteringBuiltinsMatchSerializedVM){
    const std::string source=R"RVN(
        let a=gfx_canvas(2,1);let c=gfx_canvas(64,64);
        gfx_pixel_rgba(a,0,0,255,0,0,0);gfx_pixel_rgba(a,1,0,0,0,255,255);
        gfx_camera_ortho(c,[0,0,0],[0,0,1],[0,1,0],4,1,20);
        println(gfx_texture_filter(c),gfx_set_texture_filter(c,"smooth"),gfx_set_texture_filter(c,"smooth"),gfx_texture_filter(c));
        gfx_triangle_tex(c,a,[-1,-1,3],[1,-1,3],[0,1,3],[0.5,0],[0.5,0],[0.5,0],255,255,255);
        println(gfx_get_pixel_rgba(c,32,32),gfx_set_texture_filter(c,"nearest"));gfx_close(a);gfx_close(c);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk chunk;Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(chunk,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"nearest true false smooth\n[128, 0, 128, 255] true\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, WorldSpritesInlineProjectionAndSpillKeepExactOrder){
    auto atlas=gfx::canvas(2,2),a=gfx::canvas(64,60),b=gfx::canvas(64,60);
    gfx::pixel(atlas,0,0,{255,40,70,210});gfx::pixel(atlas,1,0,{50,60,240,111});
    gfx::pixel(atlas,0,1,{80,220,90,0});gfx::pixel(atlas,1,1,{220,200,120,170});
    gfx::set_camera2(a,{{0,0},1.3,15});
    for(int count:{0,1,127,128,129,259,512}){
        std::vector<gfx::WorldSprite> world;std::vector<gfx::RotatedSprite> projected;
        for(int i=0;i<2048;++i)world.push_back({0,0,2,2,{10000.+i,20000.},6,8,0,255,false,false,true});
        for(int i=0;i<count;++i){
            gfx::WorldSprite w{0,0,2,2,{double(i%31-15),double(i%23-11)},3.3,4.9,double(i%80-40),uint8_t(40+i%200),bool(i%2),bool(i%3),bool(i%4)};
            world.push_back(w);const auto p=gfx::project2(a,w.center);
            const int width=static_cast<int>(std::lround(w.width*1.3)),height=static_cast<int>(std::lround(w.height*1.3));
            projected.push_back({{0,0,2,2,int(std::lround(p.x-width*.5)),int(std::lround(p.y-height*.5)),width,height,w.opacity,w.flip_x,w.flip_y},w.degrees+15,w.smooth});
        }
        gfx::clear(a,{12,30,40,93});gfx::clear(b,{12,30,40,93});const auto rev=gfx::canvas_revision(a);
        EXPECT_EQ(gfx::blit_world_sprites(a,atlas,world),static_cast<size_t>(count));gfx::blit_rotated_sprites(b,atlas,projected);
        EXPECT_EQ(gfx::canvas_revision(a),rev+(count?1:0));
        for(int y=0;y<60;++y)for(int x=0;x<64;++x)ASSERT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y));
        world.back().sw=100;const auto before=gfx::canvas_revision(a);
        EXPECT_THROW(gfx::blit_world_sprites(a,atlas,world),std::runtime_error);EXPECT_EQ(gfx::canvas_revision(a),before);
    }
    gfx::close(atlas);gfx::close(a);gfx::close(b);
}

TEST(GraphicsTest, RetainedTextValueBatchPreservesSelectionFocusAndDamage){
    namespace u=gfx::ui;using D=u::Direction;using W=u::WidgetKind;
    auto t=u::create({D::Column,0,0,0,0,3}),ref=u::create({D::Column,0,0,0,0,3});
    std::array<u::NodeId,4> ids{};
    for(auto tree:{t,ref}){
        for(std::size_t i=0;i<ids.size();++i)ids[i]=u::add(tree,0,{D::Leaf,0,32,0,0,0});
        u::widget(tree,ids[0],{W::TextField,"Before",true,false});
        u::widget(tree,ids[1],{W::TextField,"Input",true,false});
        u::widget(tree,ids[2],{W::TextField,"Old",false,false});
        u::widget(tree,ids[3],{W::Label,"Not a field",true,false});
        u::layout(tree,240,144);u::set_focus(tree,ids[0],false);u::damage_repaint(tree,true);
        u::edit(tree,std::array{gfx::TextEdit{gfx::EditAction::SelectAll,{}}});
    }
    auto a=gfx::canvas(240,144),b=gfx::canvas(240,144);
    ASSERT_TRUE(u::render(t,a,true));ASSERT_TRUE(u::render(ref,b,true));const auto before=u::stats(t);
    const std::vector<u::ValueUpdate> rows{{ids[0],"Before"},{ids[1],"Raven"},{ids[2],"חדש"},{ids[1],"Raven"},{ids[1],"こんにちは"}};
    EXPECT_EQ(u::set_values(t,rows),3u);for(const auto& row:rows)u::set_value(ref,row.node,row.text);
    EXPECT_EQ(u::selection(t,ids[0]).begin,0u);EXPECT_EQ(u::selection(t,ids[0]).end,6u);
    EXPECT_EQ(u::selection(t,ids[1]).begin,std::string("こんにちは").size());
    EXPECT_EQ(u::focused(t),ids[0]);EXPECT_FALSE(u::enabled(t,ids[2]));EXPECT_EQ(u::stats(t).layout_passes,before.layout_passes);
    EXPECT_THROW(u::set_values(t,{{ids[0],"Never"},{ids[3],"Wrong"}}),std::runtime_error);
    EXPECT_THROW(u::set_values(t,{{ids[0],"Never"},{ids[1],std::string("\xc0\xaf",2)}}),std::runtime_error);
    EXPECT_THROW(u::set_values(t,{{ids[0],"Never"},{ids[1],"line\nbreak"}}),std::runtime_error);
    EXPECT_EQ(u::value(t,ids[0]),"Before");EXPECT_EQ(u::selection(t,ids[0]).end,6u);EXPECT_EQ(u::value(t,ids[1]),"こんにちは");
    ASSERT_TRUE(u::render(t,a));ASSERT_TRUE(u::render(ref,b,true));
    for(int y=0;y<144;++y)for(int x=0;x<240;++x)ASSERT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y));
    EXPECT_EQ(u::set_values(t,{{ids[0],"Before"},{ids[1],"こんにちは"}}),0u);EXPECT_FALSE(u::render(t,a));
    u::close(t);u::close(ref);gfx::close(a);gfx::close(b);
}
TEST(GraphicsTest, RetainedTextValueBatchBuiltinsMatchSerializedVM){
    const std::string source=R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,0]);let a=gfx_ui_add(t,0,["leaf",0,30,0,0,0]);let b=gfx_ui_add(t,0,["leaf",0,30,0,0,0]);
        gfx_ui_widget(t,a,["text","Before",true,false]);gfx_ui_widget(t,b,["text","Old",false,false]);
        gfx_ui_layout(t,200,60);gfx_ui_set_focus(t,a,false);
        println(gfx_ui_set_values(t,[[a,"Before"],[b,"חדש"],[b,"חדש"],[a,"New"]]),gfx_ui_value(t,a),gfx_ui_value(t,b),gfx_ui_focused(t)==a,gfx_ui_enabled(t,b));
        println(gfx_ui_set_values(t,[[a,"New"],[b,"חדש"]]));gfx_ui_close(t);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto st=p.parse();ASSERT_FALSE(p.has_error());std::ostringstream ast;{Interpreter i(ast);i.interpret(st);}Chunk c;Compiler compiler(c);ASSERT_TRUE(compiler.compile(st));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(c,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(ast.str(),"2 New חדש true false\n0\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, Mesh4PickDenseCachePreservesNearClipAndReleasesScratch){
    const auto base=gfx::mesh_resources();
    const gfx::Vec4 a{-1,-1,0,0},b{1,-1,0,1},c{0,1,0,6};
    const gfx::Color color{200,130,90,255};
    auto sparse=gfx::create_mesh4({a,b,c},{{{0,1,2},color}});
    std::vector<gfx::Vec4> points;for(int i=0;i<24;++i){points.push_back(a);points.push_back(b);points.push_back(c);}
    std::vector<gfx::MeshFace> faces;for(int i=0;i<144;++i){const auto k=static_cast<std::size_t>(i%24*3);faces.push_back({{k,k+1,k+2},color});}
    auto dense=gfx::create_mesh4(points,faces);auto frame=gfx::canvas(300,200);
    const gfx::Vec4 scale{1,1,1,1},translate{0,0,0,0};const std::array<double,6> angles{};
    for(bool ortho:{false,true}){
        gfx::set_camera(frame,{{0,0,-5},{0,0,0},{0,1,0},60,.1,50,ortho?4.:0.});
        const auto p=gfx::project3(frame,*gfx::project4({0,-.2,0,2.7},5));ASSERT_TRUE(p);
        auto before=gfx::canvas_revision(frame);auto x=gfx::pick_mesh4(frame,sparse,{p->x,p->y},scale,angles,translate,5);
        auto y=gfx::pick_mesh4(frame,dense,{p->x,p->y},scale,angles,translate,5);
        ASSERT_TRUE(x&&y);EXPECT_EQ(x->face,y->face);EXPECT_EQ(x->depth,y->depth);
        EXPECT_EQ(x->position.x,y->position.x);EXPECT_EQ(x->position.y,y->position.y);EXPECT_EQ(x->position.w,y->position.w);
        EXPECT_EQ(x->barycentric.x,y->barycentric.x);EXPECT_EQ(x->barycentric.y,y->barycentric.y);EXPECT_EQ(x->barycentric.z,y->barycentric.z);
        EXPECT_EQ(gfx::canvas_revision(frame),before);EXPECT_GE(gfx::mesh_resources().scratch_bytes,72*sizeof(gfx::Vec4)+72*4*sizeof(long double));
    }
    gfx::close_mesh4(sparse);gfx::close_mesh4(dense);gfx::close(frame);
    if(base.count==0)EXPECT_EQ(gfx::mesh_resources().scratch_bytes,0u);
}

TEST(GraphicsTest, ProgrammaticTextSelectionRequiresGraphemeBoundaries){
    namespace u=gfx::ui;using D=u::Direction;using W=u::WidgetKind;
    auto t=u::create({D::Column,0,0,0,0,2});auto a=u::add(t,0,{D::Leaf,0,40,0,0,0}),b=u::add(t,0,{D::Leaf,0,40,0,0,0});
    const std::string text="A\xcc\x81" "\xf0\x9f\x87\xae\xf0\x9f\x87\xb1" "Z";
    u::widget(t,a,{W::TextField,text,true,false});u::widget(t,b,{W::TextField,"Other",false,false});u::layout(t,220,84);
    u::damage_repaint(t,true);auto c=gfx::canvas(220,84);ASSERT_TRUE(u::render(t,c,true));EXPECT_EQ(u::focused(t),u::no_node);
    EXPECT_TRUE(u::set_selection(t,a,11,3));EXPECT_EQ(u::focused(t),u::no_node);
    EXPECT_EQ(u::selection(t,a).begin,3u);EXPECT_EQ(u::selection(t,a).end,11u);EXPECT_EQ(u::caret(t,a).byte,3u);
    EXPECT_THROW(u::set_selection(t,a,1,11),std::runtime_error);
    EXPECT_THROW(u::set_selection(t,a,3,4),std::runtime_error);
    EXPECT_THROW(u::set_selection(t,a,13,0),std::runtime_error);
    EXPECT_EQ(u::selection(t,a).begin,3u);EXPECT_EQ(u::selection(t,a).end,11u);EXPECT_EQ(u::caret(t,a).byte,3u);
    EXPECT_TRUE(u::set_selection(t,b,0,3));EXPECT_FALSE(u::enabled(t,b));EXPECT_EQ(u::focused(t),u::no_node);
    ASSERT_TRUE(u::set_focus(t,a,false));ASSERT_TRUE(u::render(t,c));EXPECT_FALSE(u::set_selection(t,a,11,3));EXPECT_FALSE(u::render(t,c));
    ASSERT_TRUE(u::edit(t,std::array{gfx::TextEdit{gfx::EditAction::Insert,"X"}}));EXPECT_EQ(u::value(t,a),"A\xcc\x81" "XZ");EXPECT_EQ(u::selection(t,a).begin,4u);EXPECT_EQ(u::selection(t,a).end,4u);
    EXPECT_TRUE(u::set_selection(t,a,0,0));EXPECT_EQ(u::caret(t,a).byte,0u);EXPECT_FALSE(u::set_selection(t,a,0,0));
    u::close(t);gfx::close(c);
}
TEST(GraphicsTest, ProgrammaticTextSelectionBuiltinMatchesSerializedVM){
    const std::string source=R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,0]);let a=gfx_ui_add(t,0,["leaf",0,30,0,0,0]);gfx_ui_widget(t,a,["text","Á🇮🇱Z",true,false]);gfx_ui_layout(t,220,30);
        println(gfx_ui_set_selection(t,a,11,3),gfx_ui_selection(t,a),gfx_ui_caret(t,a)[0],gfx_ui_focused(t));
        println(gfx_ui_set_selection(t,a,11,3),gfx_ui_set_selection(t,a,0,0),gfx_ui_selection(t,a));gfx_ui_close(t);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto st=p.parse();ASSERT_FALSE(p.has_error());std::ostringstream ast;{Interpreter i(ast);i.interpret(st);}Chunk c;Compiler compiler(c);ASSERT_TRUE(compiler.compile(st));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(c,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(ast.str(),"true [3, 11] 3 -1\nfalse true [0, 0]\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, CameraRay3UsesViewDepthAndDoesNotMutateCanvas){
    auto c=gfx::canvas(100,80);const gfx::Vec3 eye{1,2,-5};const gfx::Vec2 screen{65.25,30.75};
    for(bool ortho:{false,true}){
        gfx::set_camera(c,{eye,{0,0,0},{0,1,0},60,.1,30,ortho?3.:0.});
        const auto rev=gfx::canvas_revision(c);const auto ray=gfx::camera_ray3(c,screen);ASSERT_TRUE(ray);
        EXPECT_EQ(ray->near_depth,.1);EXPECT_EQ(ray->far_depth,30.);
        for(double depth:{.1,1.,5.,15.,30.}){
            auto ref=gfx::unproject3(c,{screen.x,screen.y,depth});ASSERT_TRUE(ref);
            EXPECT_NEAR(ray->origin.x+ray->direction.x*depth,ref->x,1e-10);
            EXPECT_NEAR(ray->origin.y+ray->direction.y*depth,ref->y,1e-10);
            EXPECT_NEAR(ray->origin.z+ray->direction.z*depth,ref->z,1e-10);
        }
        EXPECT_EQ(gfx::canvas_revision(c),rev);EXPECT_FALSE(gfx::depth_at(c,65,30));
        EXPECT_FALSE(gfx::camera_ray3(c,{100,0}));
        EXPECT_THROW(gfx::camera_ray3(c,{std::numeric_limits<double>::infinity(),0}),std::runtime_error);
    }
    gfx::close(c);
}
TEST(GraphicsTest, CameraRay3BuiltinMatchesSerializedVM){
    const std::string source=R"RVN(
        let c=gfx_canvas(100,80);gfx_camera(c,[0,0,-5],[0,0,0],[0,1,0],60,1,20);
        let p=gfx_camera_ray3(c,[50,40]);println(p.origin,p.direction,p.near,p.far);
        gfx_camera_ortho(c,[0,0,-5],[0,0,0],[0,1,0],4,1,20);
        let q=gfx_camera_ray3(c,[60,30]);println(q.origin,q.direction,gfx_camera_ray3(c,[-1,0])==nil);gfx_close(c);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto st=p.parse();ASSERT_FALSE(p.has_error());std::ostringstream ast;{Interpreter i(ast);i.interpret(st);}Chunk c;Compiler compiler(c);ASSERT_TRUE(compiler.compile(st));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(c,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(ast.str(),"[0, 0, -5] [0, 0, 1] 1 20\n[0.5, 0.5, -5] [0, 0, 1] true\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, SurfacePoint3ReconstructsNearestPixelCenter){
    auto c=gfx::canvas(100,80);
    for(bool ortho:{false,true}){
        gfx::set_camera(c,{{0,0,0},{0,0,1},{0,1,0},60,1,20,ortho?4.:0.});
        gfx::clear(c,{0,0,0});EXPECT_FALSE(gfx::surface_point3(c,50,40));
        gfx::triangle3(c,{-3,-3,4},{3,-3,4},{0,3,4},{255,0,0});
        gfx::triangle3(c,{-2,-2,2},{2,-2,2},{0,2,2},{0,255,0});
        const auto rev=gfx::canvas_revision(c);std::size_t count=0;
        for(int y=0;y<80;++y)for(int x=0;x<100;++x){
            auto depth=gfx::depth_at(c,x,y);auto point=gfx::surface_point3(c,x,y);
            EXPECT_EQ(bool(depth),bool(point));if(!point)continue;
            auto ref=gfx::unproject3(c,{x+.5,y+.5,*depth});ASSERT_TRUE(ref);
            EXPECT_EQ(point->x,ref->x);EXPECT_EQ(point->y,ref->y);EXPECT_EQ(point->z,ref->z);++count;
        }
        EXPECT_GT(count,100u);EXPECT_EQ(gfx::canvas_revision(c),rev);
        auto hit=gfx::surface_point3(c,50,40);ASSERT_TRUE(hit);EXPECT_NEAR(hit->z,2.,1e-6);
        gfx::pixel(c,50,40,{0,0,255});auto overlay=gfx::surface_point3(c,50,40);ASSERT_TRUE(overlay);EXPECT_EQ(hit->z,overlay->z);
        EXPECT_FALSE(gfx::surface_point3(c,-1,0));EXPECT_FALSE(gfx::surface_point3(c,100,0));
    }
    ASSERT_TRUE(gfx::surface_point3(c,50,40));gfx::resize_canvas(c,110,90,true);EXPECT_FALSE(gfx::surface_point3(c,50,40));
    gfx::close(c);EXPECT_THROW(gfx::surface_point3(c,0,0),std::runtime_error);
}
TEST(GraphicsTest, SurfacePoint3BuiltinMatchesSerializedVM){
    const std::string source=R"RVN(
        let c=gfx_canvas(100,80);gfx_camera_ortho(c,[0,0,0],[0,0,1],[0,1,0],4,1,20);
        println(gfx_surface_point3(c,50,40)==nil);
        gfx_triangle3(c,[-2,-2,2],[2,-2,2],[0,2,2],0,255,0);
        let q=gfx_surface_point3(c,50,40);let ref=gfx_unproject3(c,[50.5,40.5,gfx_depth_at(c,50,40)]);println(q[0]==ref[0] && q[1]==ref[1] && q[2]==ref[2],q[2],gfx_surface_point3(c,-1,0)==nil);
        gfx_clear(c,0,0,0);println(gfx_surface_point3(c,50,40)==nil);gfx_close(c);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto st=p.parse();ASSERT_FALSE(p.has_error());std::ostringstream ast;{Interpreter i(ast);i.interpret(st);}Chunk c;Compiler compiler(c);ASSERT_TRUE(compiler.compile(st));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(c,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(ast.str(),"true\ntrue 2 true\ntrue\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, Camera3BatchPreservesScalarResultsAndReadOnlyState){
    auto c=gfx::canvas(100,80);
    for(bool ortho:{false,true}){
        gfx::set_camera(c,{{0,0,0},{0,0,1},{0,1,0},60,1,20,ortho?4.:0.});
        const std::vector<gfx::Vec3> world{{0,0,2},{1,1,5},{50,-10,2},{0,0,.5},{0,0,21}};
        auto rev=gfx::canvas_revision(c);auto screen=gfx::project3_batch(c,world);
        ASSERT_EQ(screen.size(),world.size());std::vector<gfx::Vec3> visible;
        for(std::size_t i=0;i<world.size();++i){auto ref=gfx::project3(c,world[i]);ASSERT_EQ(bool(ref),bool(screen[i]));if(ref){EXPECT_EQ(ref->x,screen[i]->x);EXPECT_EQ(ref->y,screen[i]->y);EXPECT_EQ(ref->z,screen[i]->z);visible.push_back(*screen[i]);}}
        visible.push_back({0,0,.5});visible.push_back({1e300,0,2});
        auto back=gfx::project3_batch(c,visible,true);ASSERT_EQ(back.size(),visible.size());
        for(std::size_t i=0;i<visible.size();++i){auto ref=gfx::unproject3(c,visible[i]);ASSERT_EQ(bool(ref),bool(back[i]));if(ref){EXPECT_EQ(ref->x,back[i]->x);EXPECT_EQ(ref->y,back[i]->y);EXPECT_EQ(ref->z,back[i]->z);}}
        EXPECT_FALSE(back[back.size()-1]);EXPECT_FALSE(back[back.size()-2]);
        EXPECT_EQ(gfx::canvas_revision(c),rev);EXPECT_TRUE(gfx::project3_batch(c,{}).empty());
        EXPECT_THROW(gfx::project3_batch(c,std::array{gfx::Vec3{NAN,0,2}}),std::runtime_error);
        EXPECT_THROW(gfx::project3_batch(c,std::array{gfx::Vec3{INFINITY,0,2}},true),std::runtime_error);
    }
    EXPECT_THROW(gfx::project3_batch(c,std::vector<gfx::Vec3>(gfx::max_camera3_points+1)),std::runtime_error);
    gfx::close(c);EXPECT_THROW(gfx::project3_batch(c,{}),std::runtime_error);
}
TEST(GraphicsTest, Camera3BatchBuiltinsMatchSerializedVM){
    const std::string source=R"RVN(
        let c=gfx_canvas(100,80);gfx_camera_ortho(c,[0,0,0],[0,0,1],[0,1,0],4,1,20);
        let p=gfx_project3_batch(c,[[0,0,2],[1,1,5],[0,0,21]]);println(p);
        println(gfx_unproject3_batch(c,[p[0],p[1],[0,0,0]]),gfx_project3_batch(c,[]));
        gfx_close(c);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto st=p.parse();ASSERT_FALSE(p.has_error());std::ostringstream ast;{Interpreter i(ast);i.interpret(st);}Chunk c;Compiler compiler(c);ASSERT_TRUE(compiler.compile(st));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(c,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(ast.str(),"[[50, 40, 2], [70, 20, 5], nil]\n[[0, 0, 2], [1, 1, 5], nil] []\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, SurfacePoint3BatchMatchesScalarAndReadOnlyState){
    auto c=gfx::canvas(100,80);
    for(bool ortho:{false,true}){
        gfx::set_camera(c,{{0,0,0},{0,0,1},{0,1,0},60,1,20,ortho?4.:0.});
        gfx::clear(c,{0,0,0});gfx::triangle3(c,{-2,-2,4},{2,-2,4},{0,2,4},{255,0,0});
        gfx::triangle3(c,{-1,-1,2},{1,-1,2},{0,1,2},{0,255,0});
        std::vector<std::array<int,2>> pixels{{-1,0},{100,10}};
        for(int y=0;y<80;++y)for(int x=0;x<100;++x)pixels.push_back({x,y});
        const auto rev=gfx::canvas_revision(c);auto result=gfx::surface_point3_batch(c,pixels);
        ASSERT_EQ(result.size(),pixels.size());std::size_t hits=0;
        for(std::size_t i=0;i<pixels.size();++i){auto ref=gfx::surface_point3(c,pixels[i][0],pixels[i][1]);ASSERT_EQ(bool(ref),bool(result[i]));if(ref){EXPECT_EQ(ref->x,result[i]->x);EXPECT_EQ(ref->y,result[i]->y);EXPECT_EQ(ref->z,result[i]->z);++hits;}}
        EXPECT_GT(hits,100u);EXPECT_EQ(gfx::canvas_revision(c),rev);EXPECT_TRUE(gfx::surface_point3_batch(c,{}).empty());
    }
    EXPECT_THROW(gfx::surface_point3_batch(c,std::vector<std::array<int,2>>(gfx::max_camera3_points+1)),std::runtime_error);
    gfx::clear(c,{0,0,0});EXPECT_FALSE(gfx::surface_point3_batch(c,std::array<std::array<int,2>,1>{{{50,40}}}).front());
    gfx::close(c);EXPECT_THROW(gfx::surface_point3_batch(c,{}),std::runtime_error);
}
TEST(GraphicsTest, SurfacePoint3BatchBuiltinsMatchSerializedVM){
    const std::string source=R"RVN(
        let c=gfx_canvas(100,80);gfx_camera_ortho(c,[0,0,0],[0,0,1],[0,1,0],4,1,20);
        gfx_triangle3(c,[-2,-2,2],[2,-2,2],[0,2,2],0,255,0);
        let p=gfx_surface_point3_batch(c,[[50,40],[-1,0],[50,40]]);
        let s=gfx_surface_point3(c,50,40);println(p[0][0]==s[0]&&p[0][1]==s[1],p[0][2],p[1],p[2][2]);
        println(gfx_surface_point3_batch(c,[]));gfx_close(c);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto st=p.parse();ASSERT_FALSE(p.has_error());std::ostringstream ast;{Interpreter i(ast);i.interpret(st);}Chunk c;Compiler compiler(c);ASSERT_TRUE(compiler.compile(st));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(c,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(ast.str(),"true 2 nil 2\n[]\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, Camera4ScreenBatchComposesScalarTransformsAndRetainsW){
    auto c=gfx::canvas(100,80);
    for(bool ortho:{false,true}){
        gfx::set_camera(c,{{0,0,-5},{0,0,0},{0,1,0},60,1,20,ortho?4.:0.});
        std::vector<gfx::Vec4> points{{0,0,0,0},{1,1,2,1},{-2,1,0,-3},{0,0,0,4},{0,0,-20,0},{1e9,0,0,3.999}};
        auto rev=gfx::canvas_revision(c);auto screen=gfx::project4_screen_batch(c,points,4);
        ASSERT_EQ(screen.size(),points.size());std::vector<gfx::Vec4> visible;
        for(std::size_t i=0;i<3;++i){auto p=gfx::project4(points[i],4);ASSERT_TRUE(p&&screen[i]);auto q=gfx::project3(c,*p);ASSERT_TRUE(q);EXPECT_EQ(q->x,screen[i]->x);EXPECT_EQ(q->y,screen[i]->y);EXPECT_EQ(q->z,screen[i]->z);EXPECT_EQ(points[i].w,screen[i]->w);visible.push_back(*screen[i]);}
        EXPECT_FALSE(screen[3]);EXPECT_FALSE(screen[4]);EXPECT_FALSE(screen[5]);
        visible.push_back({0,0,.5,0});visible.push_back({0,0,5,4});visible.push_back({1e300,0,5,0});
        auto back=gfx::project4_screen_batch(c,visible,4,true);ASSERT_EQ(back.size(),visible.size());
        for(std::size_t i=0;i<3;++i){auto q=gfx::unproject3(c,{visible[i].x,visible[i].y,visible[i].z});ASSERT_TRUE(q);auto p=gfx::unproject4(*q,visible[i].w,4);ASSERT_TRUE(p&&back[i]);EXPECT_EQ(p->x,back[i]->x);EXPECT_EQ(p->y,back[i]->y);EXPECT_EQ(p->z,back[i]->z);EXPECT_EQ(p->w,back[i]->w);}
        EXPECT_FALSE(back[3]);EXPECT_FALSE(back[4]);EXPECT_FALSE(back[5]);EXPECT_EQ(gfx::canvas_revision(c),rev);
    }
    EXPECT_TRUE(gfx::project4_screen_batch(c,{},4).empty());EXPECT_THROW(gfx::project4_screen_batch(c,{},0),std::runtime_error);
    EXPECT_THROW(gfx::project4_screen_batch(c,std::array{gfx::Vec4{NAN,0,0,0}},4),std::runtime_error);
    EXPECT_THROW(gfx::project4_screen_batch(c,std::array{gfx::Vec4{0,0,2,1e10}},4,true),std::runtime_error);
    EXPECT_THROW(gfx::project4_screen_batch(c,std::vector<gfx::Vec4>(gfx::max_camera3_points+1),4),std::runtime_error);
    gfx::close(c);EXPECT_THROW(gfx::project4_screen_batch(c,{},4),std::runtime_error);
}
TEST(GraphicsTest, Camera4ScreenBatchBuiltinsMatchSerializedVM){
    const std::string source=R"RVN(
        let c=gfx_canvas(100,80);gfx_camera_ortho(c,[0,0,-5],[0,0,0],[0,1,0],4,1,20);
        let p=gfx_project4_screen_batch(c,[[0,0,0,0],[1,1,0,2],[0,0,0,4]],4);println(p);
        println(gfx_unproject4_screen_batch(c,[p[0],p[1],[0,0,5,4]],4));gfx_close(c);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto st=p.parse();ASSERT_FALSE(p.has_error());std::ostringstream ast;{Interpreter i(ast);i.interpret(st);}Chunk c;Compiler compiler(c);ASSERT_TRUE(compiler.compile(st));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(c,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(ast.str(),"[[50, 40, 5, 0], [90, 0, 5, 2], nil]\n[[0, 0, 0, 0], [1, 1, 0, 2], nil]\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, RectangleBatchMatchesOrderedScalarAndRejectsAtomically){
    auto a=gfx::canvas(64,48),b=gfx::canvas(64,48);
    using R=gfx::RectangleCommand;
    std::vector<R> commands{{-3,-2,10,10,{255,0,0,128}},{5,5,20,10,{0,255,0,0}},
        {20,10,std::numeric_limits<int>::max(),std::numeric_limits<int>::max(),{3,7,11,255}},{std::numeric_limits<int>::min(),0,10,3,{9,9,9,255}},{0,0,0,12,{1,2,3,4}}};
    for(const auto& q:commands)gfx::rectangle(a,q.x,q.y,q.width,q.height,q.color);
    EXPECT_EQ(gfx::rectangle_batch(b,commands),3u);EXPECT_EQ(gfx::canvas_revision(a),gfx::canvas_revision(b));
    for(int y=0;y<48;++y)for(int x=0;x<64;++x)EXPECT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y));
    const auto rev=gfx::canvas_revision(b);commands.push_back({0,0,-1,1,{9,8,7,6}});
    EXPECT_THROW(gfx::rectangle_batch(b,commands),std::runtime_error);EXPECT_EQ(gfx::canvas_revision(b),rev);
    for(int y=0;y<48;++y)for(int x=0;x<64;++x)EXPECT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y));
    EXPECT_EQ(gfx::rectangle_batch(b,{}),0u);gfx::close(a);gfx::close(b);
    auto larger=gfx::canvas(512,512);std::vector<R> over(257,{0,0,512,512,{255,100,50,255}});
    EXPECT_THROW(gfx::rectangle_batch(larger,over),std::runtime_error);EXPECT_EQ(gfx::canvas_revision(larger),0u);
    EXPECT_EQ(gfx::get_pixel(larger,0,0),(gfx::Color{0,0,0,255}));gfx::close(larger);
}
TEST(GraphicsTest, RectangleBatchBuiltinMatchesSerializedVM){
    const std::string source=R"RVN(
        let c=gfx_canvas(12,10);println(gfx_rect_batch(c,[[-3,-2,6,5,255,0,0,128],[1,1,3,4,0,255,0,0],[20,20,1,1,1,2,3,4]]));
        println(gfx_get_pixel_rgba(c,0,0),gfx_get_pixel_rgba(c,1,1),gfx_get_pixel_rgba(c,11,9));println(gfx_rect_batch(c,[]));gfx_close(c);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto st=p.parse();ASSERT_FALSE(p.has_error());std::ostringstream ast;{Interpreter i(ast);i.interpret(st);}Chunk c;Compiler compiler(c);ASSERT_TRUE(compiler.compile(st));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(c,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(ast.str(),"2\n[255, 0, 0, 128] [0, 255, 0, 0] [0, 0, 0, 255]\n0\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, CopyRegionClipsBothCanvasesAndPreservesOverlappingAlpha){
    auto c=gfx::canvas(8,8),d=gfx::canvas(5,6);
    std::vector<gfx::Color> original;
    for(int y=0;y<8;++y)for(int x=0;x<8;++x){gfx::Color p{uint8_t(x),uint8_t(y),uint8_t(x+y),uint8_t((x*31+y*7)%256)};original.push_back(p);gfx::pixel(c,x,y,p);}
    auto expected=original;
    for(int y=0;y<6;++y)for(int x=0;x<6;++x)expected[(y+2)*8+x+1]=original[y*8+x];
    auto rev=gfx::canvas_revision(c);EXPECT_EQ(gfx::copy_region(c,c,0,0,6,6,1,2),36u);EXPECT_EQ(gfx::canvas_revision(c),rev+1);
    for(int y=0;y<8;++y)for(int x=0;x<8;++x)EXPECT_EQ(gfx::get_pixel(c,x,y),expected[y*8+x]);
    rev=gfx::canvas_revision(c);EXPECT_EQ(gfx::copy_region(c,c,1,2,6,6,1,2),0u);EXPECT_EQ(gfx::canvas_revision(c),rev);
    EXPECT_EQ(gfx::copy_region(d,c,-2,-1,8,8,-1,1),16u);
    for(int y=0;y<4;++y)for(int x=0;x<4;++x)EXPECT_EQ(gfx::get_pixel(d,x+1,y+2),expected[y*8+x]);
    EXPECT_EQ(gfx::get_pixel(d,0,0),(gfx::Color{0,0,0,255}));
    auto dr=gfx::canvas_revision(d);EXPECT_EQ(gfx::copy_region(d,c,std::numeric_limits<int>::min(),0,std::numeric_limits<int>::max(),8,0,0),0u);
    EXPECT_THROW(gfx::copy_region(d,c,0,0,-1,8,0,0),std::runtime_error);EXPECT_EQ(gfx::canvas_revision(d),dr);
    gfx::close(c);gfx::close(d);
}
TEST(GraphicsTest, CopyRegionBuiltinMatchesSerializedVM){
    const std::string source=R"RVN(
        let c=gfx_canvas(4,4);let d=gfx_canvas(4,4);gfx_clear_rgba(c,3,4,5,6);gfx_pixel_rgba(c,1,1,9,8,7,0);
        println(gfx_copy_region(d,c,0,0,3,3,1,1),gfx_get_pixel_rgba(d,2,2));println(gfx_copy_region(d,d,1,1,3,3,0,0),gfx_get_pixel_rgba(d,1,1));println(gfx_copy_region(d,d,0,0,4,4,0,0));gfx_close(c);gfx_close(d);
    )RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}Chunk c;Compiler compiler(c);ASSERT_TRUE(compiler.compile(stmts));std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);ASSERT_TRUE(BytecodeSerializer::serialize(c,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);EXPECT_EQ(ast.str(),"9 [9, 8, 7, 0]\n9 [9, 8, 7, 0]\n0\n");EXPECT_EQ(ast.str(),out.str());
}

TEST(GraphicsTest, UiInputSnapshotsMapFieldsAndVariableRowsCoherently){
    namespace input=raven::graphics::script_input;
    auto m=std::make_shared<std::unordered_map<std::string,Value>>();
    (*m)["x"]=Value(0);(*m)["y"]=Value(0);(*m)["optional"]=Value();
    auto row=std::make_shared<std::vector<Value>>(4,Value(0));Value map(m),array(row);
    std::atomic<bool> wrong=false;
    std::jthread writer([&]{for(int i=0;i<5000;++i){
        {std::lock_guard lock(raven::concurrency::ContainerLock::get_mutex(m.get()));(*m)["x"]=Value(i);(*m)["y"]=Value(i);if(i%2)m->erase("optional");else (*m)["optional"]=Value();}
        {std::lock_guard lock(raven::concurrency::ContainerLock::get_mutex(row.get()));row->assign(i%2?4:5,Value(i));}
    }});
    for(int i=0;i<1000;++i){
        auto fields=input::map_fields(map,std::array{"x","y","optional"},2,"map","missing ");
        if(fields[0].as_number()!=fields[1].as_number()||!fields[2].is_nil()||fields.present[2]!=(static_cast<int>(fields[0].as_number())%2==0))wrong=true;
        auto values=input::bounded_row<5>(array,4,"row");
        if(values.size()!=4&&values.size()!=5)wrong=true;
        for(size_t n=0;n<values.size();++n)if(values[n].as_number()!=values[0].as_number())wrong=true;
    }
    writer.join();EXPECT_FALSE(wrong);
    EXPECT_THROW(input::map_fields(map,std::array{"absent"},1,"map","missing "),std::runtime_error);
    EXPECT_THROW(input::bounded_row<3>(array,2,"row"),std::runtime_error);
}

TEST(GraphicsTest, UiResourcesAggregateAndReleaseExactly){
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;
    auto base=ui::resources();
    auto a=ui::create({D::Row,0,0,0,0,0}),b=ui::create({D::Column,0,0,0,0,0});
    auto x=ui::add(a,0,{D::Leaf,20,20,1,0,0}),y=ui::add(b,0,{D::Leaf,20,20,1,0,0});
    ui::widget(a,x,{K::Button,"GO",true,false});ui::widget(b,y,{K::TextField,"abc",true,false});
    ui::placeholder(b,y,"Hint");ui::layout(a,80,40);auto frame=gfx::canvas(80,40);ui::render(a,frame);
    ui::corner_radius(a,x,3);ui::render(a,frame);ui::tab_order(a,std::array{x});ui::layout(a,80,40);
    const auto total_bytes=[](const ui::Stats& s){return s.capacity_bytes+s.widget_capacity_bytes+s.paint_capacity_bytes+
        s.hit_index_capacity_bytes+s.scroll_capacity_bytes+s.placeholder_capacity_bytes+s.image_capacity_bytes+
        s.image_paint_capacity_bytes+s.radio_group_capacity_bytes+s.tab_order_capacity_bytes+
        s.style_capacity_bytes+s.rounded_paint_capacity_bytes;};
    auto sa=ui::stats(a),sb=ui::stats(b);auto all=ui::resources();
    EXPECT_EQ(all.count,base.count+2);EXPECT_EQ(all.nodes,base.nodes+4);EXPECT_EQ(all.widgets,base.widgets+2);
    EXPECT_EQ(all.label_bytes,base.label_bytes+5);EXPECT_EQ(all.placeholder_bytes,base.placeholder_bytes+4);
    EXPECT_EQ(all.vector_capacity_bytes,base.vector_capacity_bytes+total_bytes(sa)+total_bytes(sb));
    ui::close(a);auto middle=ui::resources();
    EXPECT_EQ(middle.count,base.count+1);EXPECT_EQ(middle.nodes,base.nodes+2);EXPECT_EQ(middle.widgets,base.widgets+1);
    EXPECT_EQ(middle.vector_capacity_bytes,base.vector_capacity_bytes+total_bytes(sb));
    ui::close(b);gfx::close(frame);EXPECT_EQ(ui::resources(),base);
}


TEST(GraphicsTest, UiResourcesBuiltinMatchesSerializedVM){
    const std::string source=R"RVN(
let base=gfx_ui_resources();
let a=gfx_ui_create(["row",0,0,0,0,0]);
let b=gfx_ui_create(["column",0,0,0,0,0]);
let x=gfx_ui_add(a,0,["leaf",20,20,1,0,0]);
let y=gfx_ui_add(b,0,["leaf",20,20,1,0,0]);
gfx_ui_widget(a,x,["button","GO",true,false]);
gfx_ui_widget(b,y,["text","abc",true,false]);
gfx_ui_placeholder(b,y,"Hint");
let frame=gfx_canvas(80,40);gfx_ui_layout(a,80,40);gfx_ui_render(a,frame,true);
let r=gfx_ui_resources();
println(r.count-base.count,r.nodes-base.nodes,r.widgets-base.widgets,r.label_bytes-base.label_bytes,r.placeholder_bytes-base.placeholder_bytes,r.vector_capacity_bytes>base.vector_capacity_bytes);
gfx_ui_close(a);let mid=gfx_ui_resources();
println(mid.count-base.count,mid.nodes-base.nodes,mid.widgets-base.widgets,mid.label_bytes-base.label_bytes,mid.placeholder_bytes-base.placeholder_bytes,mid.vector_capacity_bytes<r.vector_capacity_bytes);
gfx_ui_close(b);gfx_close(frame);let end=gfx_ui_resources();
println(end==base);
)RVN";
    Lexer l(source);Parser p(l.tokenize());auto stmts=p.parse();ASSERT_FALSE(p.has_error());
    std::ostringstream ast;{Interpreter i(ast);i.interpret(stmts);}
    Chunk c;Compiler compiler(c);ASSERT_TRUE(compiler.compile(stmts));
    std::stringstream bytes(std::ios::in|std::ios::out|std::ios::binary);
    ASSERT_TRUE(BytecodeSerializer::serialize(c,bytes));bytes.seekg(0);Chunk loaded;ASSERT_TRUE(BytecodeSerializer::deserialize(bytes,loaded));
    std::ostringstream out;VM vm(out);ASSERT_EQ(vm.run(loaded),InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"2 4 2 5 4 true\n1 2 1 3 4 true\ntrue\n");EXPECT_EQ(out.str(),ast.str());
}

TEST(GraphicsTest, ResponsiveLayoutClearsCollapsedFocusAndHoverWithoutResurrection){
    namespace u=gfx::ui;using D=u::Direction;using K=u::WidgetKind;using A=gfx::UiAction;
    const auto tree=u::create({D::Row,0,0,0,0,0});
    const auto a=u::add(tree,0,{D::Leaf,20,20,1,0,0}),b=u::add(tree,0,{D::Leaf,20,20,1,0,0});
    for(auto id:{a,b})u::widget(tree,id,{K::Button,"",true,false});
    u::layout(tree,100,20);
    const auto c=gfx::canvas(100,20);
    u::damage_repaint(tree,true);
    ASSERT_EQ(u::dispatch(tree,{5,5,5,5,true},0,false).focus,a);
    ASSERT_TRUE(u::render(tree,c));
    ASSERT_EQ(gfx::get_pixel(c,5,5),u::Theme{}.hover);
    ASSERT_TRUE(u::layout(tree,1,20));
    ASSERT_EQ(u::rect(tree,a).width,0);
    EXPECT_EQ(u::focused(tree),u::no_node);
    ASSERT_TRUE(u::layout(tree,100,20));
    EXPECT_EQ(u::focused(tree),u::no_node);
    const auto snapshot=u::accessibility_snapshot(tree);
    ASSERT_EQ(snapshot.size(),2u);
    EXPECT_FALSE(snapshot[0].focused);
    EXPECT_FALSE(snapshot[1].focused);
    EXPECT_TRUE(u::render(tree,c));
    EXPECT_EQ(gfx::get_pixel(c,5,5),u::Theme{}.button);
    const auto r=u::dispatch_events(tree,99,19,std::array{gfx::UiInputEvent{A::Activate}});
    EXPECT_TRUE(r.activations.empty());
    EXPECT_EQ(u::dispatch_events(tree,99,19,std::array{gfx::UiInputEvent{A::TabForward}}).focus,a);
    EXPECT_EQ(u::dispatch_events(tree,99,19,std::array{gfx::UiInputEvent{A::TabForward}}).focus,b);
    ASSERT_TRUE(u::layout(tree,1,20));
    ASSERT_GT(u::rect(tree,b).width,0);
    EXPECT_EQ(u::focused(tree),b);
    ASSERT_TRUE(u::layout(tree,100,20));
    EXPECT_EQ(u::focused(tree),b);
    EXPECT_EQ(u::dispatch_events(tree,99,19,std::array{gfx::UiInputEvent{A::TabBackward}}).focus,a);
    ASSERT_TRUE(u::layout(tree,100,0));
    EXPECT_EQ(u::focused(tree),u::no_node);
    ASSERT_TRUE(u::layout(tree,100,20));
    EXPECT_EQ(u::focused(tree),u::no_node);
    u::set_focus(tree,a,false);
    u::set_shown(tree,a,false);u::layout(tree,100,20);
    EXPECT_EQ(u::focused(tree),u::no_node);
    u::set_shown(tree,a,true);u::layout(tree,100,20);
    EXPECT_EQ(u::focused(tree),u::no_node);
    gfx::close(c);u::close(tree);
    const auto scroll=u::create({D::Column,0,0,0,0,0});
    u::scrollable(scroll,0,true);
    const auto first=u::add(scroll,0,{D::Leaf,20,20,0,0,0}),second=u::add(scroll,0,{D::Leaf,20,20,0,0,0});
    for(auto id:{first,second})u::widget(scroll,id,{K::Button,"",true,false});
    u::layout(scroll,100,20);u::set_focus(scroll,first,false);
    EXPECT_TRUE(u::set_scroll(scroll,0,20));EXPECT_EQ(u::focused(scroll),u::no_node);
    EXPECT_TRUE(u::set_scroll(scroll,0,0));EXPECT_EQ(u::focused(scroll),u::no_node);
    u::close(scroll);
}

TEST(GraphicsTest, RectangleBatchDenseLocalizedOverlapPreservesUnwrittenAndClippedPixels){
    using R=gfx::RectangleCommand;
    constexpr int width=257,height=103;
    const std::array<std::pair<int,int>,5> origins{{{63,9},{64,27},{65,37},{-7,-5},{188,71}}};
    for(const auto& [ox,oy]:origins){
        SCOPED_TRACE(ox);
        SCOPED_TRACE(oy);
        auto a=gfx::canvas(width,height),b=gfx::canvas(width,height);
        const gfx::Color bg{11,12,13,14};gfx::clear(a,bg);gfx::clear(b,bg);
        std::vector<R> commands;
        // Two repeated 61-pixel bands leave an untouched 7-pixel gap.
        // In-bounds trials exceed 4x bounding-area overdraw and 75%
        // wide writes even with the small later overlays.
        for(int i=0;i<9;++i){
            commands.push_back({ox,oy,61,33,{std::uint8_t(i),31,41,std::uint8_t(i*29)}});
            commands.push_back({ox+68,oy,61,33,{51,std::uint8_t(i),61,std::uint8_t(i*17)}});
        }
        commands.insert(commands.end(),{{ox+13,oy+1,44,20,{201,202,203,0}},
            {ox+67,oy+2,2,3,{91,92,93,128}},
            {ox+127,oy+30,2,3,{9,8,7,6}},
            {std::numeric_limits<int>::min(),0,5,5,{255,0,0,255}},
            {std::numeric_limits<int>::max(),0,5,5,{255,0,0,255}},
            {ox,oy,0,12,{255,0,0,255}}});
        std::size_t visible=0;std::uint64_t area=0,wide=0;
        int left=width,right=0,top=height,bottom=0;
        for(const auto& q:commands){
            const auto x0=std::max<std::int64_t>(0,q.x),y0=std::max<std::int64_t>(0,q.y);
            const auto x1=std::min<std::int64_t>(width,std::int64_t(q.x)+q.width);
            const auto y1=std::min<std::int64_t>(height,std::int64_t(q.y)+q.height);
            if(x0<x1&&y0<y1){
                ++visible;const auto pixels=std::uint64_t(x1-x0)*(y1-y0);area+=pixels;
                if(x1-x0>=32)wide+=pixels;
                left=std::min(left,int(x0));right=std::max(right,int(x1));
                top=std::min(top,int(y0));bottom=std::max(bottom,int(y1));
            }
            gfx::rectangle(a,q.x,q.y,q.width,q.height,q.color);
        }
        // Assert these test inputs genuinely qualify for bounded coverage.
        ASSERT_GE(area,4ull*std::uint64_t(right-left)*(bottom-top));
        ASSERT_GE(wide,area-area/4);
        ASSERT_LE(std::size_t((right+63)/64-left/64)*(bottom-top),16384u);
        EXPECT_EQ(gfx::rectangle_batch(b,commands),visible);
        EXPECT_EQ(gfx::canvas_revision(a),gfx::canvas_revision(b));
        for(int y=0;y<height;++y)for(int x=0;x<width;++x)
            ASSERT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y))<<x<<","<<y;
        const auto rev=gfx::canvas_revision(b);
        commands.push_back({ox,oy,-1,3,{1,2,3,4}});
        EXPECT_THROW(gfx::rectangle_batch(b,commands),std::runtime_error);
        EXPECT_EQ(gfx::canvas_revision(b),rev);
        for(int y=0;y<height;++y)for(int x=0;x<width;++x)
            ASSERT_EQ(gfx::get_pixel(a,x,y),gfx::get_pixel(b,x,y))<<x<<","<<y;
        gfx::close(a);gfx::close(b);
    }
}

TEST(GraphicsTest, RetainedUINodeCapacityGrowthIsBoundedAndPredictable){
    namespace u=gfx::ui;using D=u::Direction;
    const auto before=u::resources();
    const auto t=u::create({D::Column,0,0,0,0,0});
    struct Guard{u::TreeHandle t;~Guard(){if(t)u::close(t);}} guard{t};
    std::size_t capacity=1;
    EXPECT_EQ(u::stats(t).capacity_bytes,64u);
    // Test every growth point, not just the final count. The explicit
    // doubling requests retain 1,2,4,...,8192 contiguous 64-byte nodes.
    for(std::size_t n=2;n<=u::max_nodes;++n){
        const auto id=u::add(t,0,{D::Leaf,0,1,0,0,0});
        ASSERT_EQ(id,n-1);
        if(n>capacity)capacity*=2;
        const auto stats=u::stats(t);
        ASSERT_EQ(stats.nodes,n);
        ASSERT_EQ(stats.capacity_bytes,capacity*64);
        ASSERT_LE(stats.capacity_bytes,u::max_nodes*64);
    }
    const auto full=u::resources();
    EXPECT_EQ(full.nodes,before.nodes+u::max_nodes);
    EXPECT_EQ(full.vector_capacity_bytes,before.vector_capacity_bytes+u::max_nodes*64);
    EXPECT_THROW(u::add(t,0,{D::Leaf,0,1,0,0,0}),std::runtime_error);
    EXPECT_EQ(u::resources(),full);
    u::close(t);guard.t=0;
    EXPECT_EQ(u::resources(),before);
}
