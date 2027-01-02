#include <gtest/gtest.h>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>

#include "raven/native/native_compiler.hpp"
#include "raven/native/native_runtime.hpp"
#include "raven/interpreter.hpp"
#include "raven/graphics/engine.hpp"
#include "raven/lexer.hpp"
#include "raven/parser.hpp"
#include "raven/platform/filesystem.hpp"
#include "raven/platform/process.hpp"

namespace fs = std::filesystem;
using namespace raven;
using namespace raven::native;

namespace {

std::string run_with_interpreter(const std::string& source) {
    Lexer lexer(source);
    auto tokens = lexer.tokenize();
    Parser parser(tokens);
    auto stmts = parser.parse();

    std::ostringstream out;
    Interpreter interp(out);
    interp.interpret(stmts);
    return out.str();
}

std::string execute_binary(const fs::path& bin_path) {
    const auto output_path = bin_path.parent_path() / "stdout.txt";
    const auto exit_code = raven::platform::run_process(bin_path.string(), {}, output_path.string());
    if (exit_code != 0) {
        return "ERROR: process exited with code " + std::to_string(exit_code);
    }
    std::ifstream file(output_path);
    if (!file) return "ERROR: failed to capture output";
    std::ostringstream result;
    result << file.rdbuf();
    return result.str();
}

std::string run_with_native_compiler(const std::string& source) {
    raven::platform::TemporaryDirectory temp_dir;
    if (temp_dir.path().empty()) return "ERROR: Temporary directory creation failed";
    const auto project = temp_dir.path() / "native project with spaces & symbols";
    fs::create_directory(project);
    const fs::path src_path = project / "source file.rvn";
#ifdef _WIN32
    const fs::path bin_path = project / "program.exe";
#else
    const fs::path bin_path = project / "program";
#endif

    {
        std::ofstream out(src_path);
        out << source;
    }

    NativeCompilerOptions opts;
    opts.optimize = true;
    bool ok = NativeCompiler::compile_to_file(src_path.string(), bin_path.string(), opts);

    if (!ok) {
        return "ERROR: Native compilation failed";
    }

    return execute_binary(bin_path);
}

void assert_native_match(const std::string& source) {
    std::string interp_res = run_with_interpreter(source);
    std::string native_res = run_with_native_compiler(source);
    EXPECT_EQ(interp_res, native_res) << "Differential mismatch for source:\n" << source;
}

} // namespace

TEST(NativeCompilerTest, EmitCBasic) {
    std::string source = "let a = 10; print(a);\n";
    Lexer lexer(source);
    Parser parser(lexer.tokenize());
    auto stmts = parser.parse();

    std::string c_code = NativeCompiler::compile_to_c(stmts, "test");
    EXPECT_NE(c_code.find("#include \"raven/native/native_runtime.hpp\""), std::string::npos);
    EXPECT_NE(c_code.find("int main(int argc, char* argv[])"), std::string::npos);
    EXPECT_NE(c_code.find("rvn_rt::print"), std::string::npos);
}

TEST(NativeCompilerTest, ArithmeticAndPrecedence) {
    std::string source =
        "let a = 10 + 20 * 3;\n"
        "let b = (a - 5) / 5;\n"
        "let c = a > b && b < 100;\n"
        "print(a);\n"
        "print(b);\n"
        "print(c);\n";
    assert_native_match(source);
}

TEST(NativeCompilerTest, VariablesAndBlockScoping) {
    std::string source =
        "let x = \"outer\";\n"
        "{\n"
        "    let x = \"inner\";\n"
        "    let y = 42;\n"
        "    print(x);\n"
        "    print(y);\n"
        "}\n"
        "print(x);\n";
    assert_native_match(source);
}

TEST(NativeCompilerTest, IfElseAndWhileLoop) {
    std::string source =
        "let i = 0;\n"
        "let sum = 0;\n"
        "while (i < 5) {\n"
        "    if (i % 2 == 0) {\n"
        "        sum = sum + i;\n"
        "    }\n"
        "    i = i + 1;\n"
        "}\n"
        "print(sum);\n"
        "print(i);\n";
    assert_native_match(source);
}

TEST(NativeCompilerTest, FunctionsAndRecursion) {
    std::string source =
        "fn fib(n) {\n"
        "    if (n <= 1) { return n; }\n"
        "    return fib(n - 1) + fib(n - 2);\n"
        "}\n"
        "print(fib(0));\n"
        "print(fib(1));\n"
        "print(fib(5));\n"
        "print(fib(7));\n";
    assert_native_match(source);
}

TEST(NativeCompilerTest, ArraysMapsAndSlicing) {
    std::string source =
        "let arr = [10, 20, 30, 40, 50];\n"
        "print(arr[0]);\n"
        "arr[1] = 99;\n"
        "print(arr[1]);\n"
        "print(len(arr));\n"
        "push(arr, 60);\n"
        "print(len(arr));\n"
        "let last = pop(arr);\n"
        "print(last);\n"
        "let s = arr[1:3];\n"
        "print(s[0]);\n"
        "print(s[1]);\n"
        "let m = {\"key1\": 100, \"key2\": 200};\n"
        "print(m[\"key1\"]);\n"
        "print(map_has_key(m, \"key1\"));\n"
        "print(map_has_key(m, \"missing\"));\n";
    assert_native_match(source);
}

TEST(NativeCompilerTest, HigherOrderBuiltinsFilterMapReduce) {
    std::string source =
        "let nums = [1, 2, 3, 4, 5, 6, 7, 8, 9, 10];\n"
        "let evens = filter(nums, fn(x) { return x % 2 == 0; });\n"
        "let doubled = map(evens, fn(x) { return x * 2; });\n"
        "let total = reduce(doubled, fn(acc, x) { return acc + x; }, 0);\n"
        "print(total);\n";
    assert_native_match(source);
}

TEST(NativeCompilerTest, StructAndFieldAccess) {
    std::string source =
        "struct Point {\n"
        "    x, y\n"
        "}\n"
        "let p = Point(10, 20);\n"
        "print(p.x);\n"
        "print(p.y);\n"
        "p.x = 99;\n"
        "print(p.x);\n"
        "print(p is Point);\n";
    assert_native_match(source);
}

TEST(NativeCompilerTest, IterationPipelineAndDeclaredTypeParity) {
    const std::string source = R"(
        fn left() { print("L"); return 5; }
        fn twice(x) { return x * 2; }
        fn right() { print("R"); return twice; }
        println(left() |> right());
        let total: Number = 0;
        let arr = [1, 2, 3];
        for (let item in arr) {
            if (item == 2) { continue; }
            item = item + 1;
            total = total + item;
            push(arr, 9);
        }
        println(total, len(arr));
        let m = {"z": 1, "a": 2};
        for (let key in m) { println(key); m["new"] = 3; }
        fn side() { print("S"); return 11; }
        println(10, side());
    )";
    assert_native_match(source);
    EXPECT_EQ(run_with_native_compiler("let x: Number = \"bad\";"), "ERROR: process exited with code 70");
}

TEST(NativeCompilerTest, PipelineRootsTemporaryArgumentsAndCallableCaptures) {
    const std::string source=R"(
        fn make_cycle(){let a=[];push(a,a);return a;}
        fn inspect(a){gc_collect();return len(a);}
        fn select(){gc_collect();return inspect;}
        println(make_cycle() |> select());
        fn make_closure(){
            let captured=[];push(captured,captured);
            return fn(arg){gc_collect();return len(arg)+len(captured);};
        }
        println(make_cycle() |> make_closure());
    )";
    ASSERT_EQ(run_with_interpreter(source),"1\n2\n");
    EXPECT_EQ(run_with_native_compiler(source),"1\n2\n");
}

TEST(NativeCompilerTest, CollectionAccessBoundsAndOptionalParity) {
    const std::string source = R"(
        let arr = [10, 20, 30];
        println(arr[0:9999999999999999999999]);
        println(arr[-9999999999999999999999:2]);
        let n = nil;
        fn side() { print("unexpected"); return 0; }
        println(n?.[side()]);
        println(n?.[side():side()]);
        let m = {"name": "Raven"};
        m.name = "Corvus"; arr[-1] = 40;
        println(m.name, arr);
    )";
    assert_native_match(source);
    EXPECT_EQ(run_with_native_compiler("println([1,2][9999999999999999999999]);"),
              "ERROR: process exited with code 70");
    EXPECT_EQ(run_with_native_compiler("println([1,2][nil:]);"),
              "ERROR: process exited with code 70");
}

TEST(NativeCompilerTest, HigherOrderCallbacksSnapshotAndArity) {
    assert_native_match(R"(
        let items = [1, 2, 3];
        println(map(items, fn(x) { push(items, 9); return x * 2; }));
        println(len(items));
        items = [1, 2, 3];
        println(filter(items, fn(x) { pop(items); return x > 1; }));
        println(len(items));
        items = [1, 2, 3];
        println(reduce(items, fn(a, x) { push(items, 9); return a + x; }, 0));
        println(len(items));
    )");
    const std::string invalid = "println(map([], fn(x, y) { return x; }));";
    EXPECT_THROW(run_with_interpreter(invalid), RuntimeError);
    EXPECT_NE(run_with_native_compiler(invalid).find("ERROR: process exited with code"), std::string::npos);
}

TEST(NativeCompilerTest, SharedFileAndTextBuiltinsMatchInterpreter) {
    raven::platform::TemporaryDirectory temp;
    ASSERT_FALSE(temp.path().empty());
    const auto input_path = fs::path(temp.path()) / "input log.bin";
    const auto output_path = fs::path(temp.path()) / "output log.bin";
    const std::string raw("API\r\nA\0B", 8);
    {
        std::ofstream file(input_path, std::ios::binary);
        file.write(raw.data(), static_cast<std::streamsize>(raw.size()));
    }
    const auto quoted = [](const fs::path& path) { return "\"" + path.generic_string() + "\""; };
    const auto in = quoted(input_path);
    const auto out = quoted(output_path);
    const std::string script =
        "let normalize = to_lower; let raw = read_file(" + in + ");"
        "let cleaned = replace(normalize(raw), \"\\r\\n\", \"\\n\");"
        "println(write_file(" + out + ", cleaned));"
        "println(append_file(" + out + ", \"!\"));"
        "println(file_exists(" + out + "));"
        "println(len(read_file(" + out + ")));"
        "println(trim(to_upper(\" ok \")));"
        "fn shadow(read_file) { return read_file(\"x\"); }"
        "println(shadow(fn(x) { return \"shadowed\"; }));";

    const auto interpreter_output = run_with_interpreter(script);
    ASSERT_EQ(interpreter_output, "true\ntrue\ntrue\n8\nOK\nshadowed\n");
    fs::remove(output_path);
    EXPECT_EQ(run_with_native_compiler(script), interpreter_output);
    std::ifstream file(output_path, std::ios::binary);
    ASSERT_TRUE(file.is_open());
    const std::string actual((std::istreambuf_iterator<char>(file)), {});
    EXPECT_EQ(actual, std::string("api\na\0b!", 8));
}

TEST(NativeCompilerTest, SharedBuiltinRejectsWrongArityAndTypes) {
    for (const auto* script : {"println(read_file());", "println(replace(1, \"a\", \"b\"));"}) {
        EXPECT_THROW(run_with_interpreter(script), RuntimeError);
        EXPECT_EQ(run_with_native_compiler(script), "ERROR: process exited with code 70");
    }
}

TEST(NativeCompilerTest, HigherOrderRuntimeKeepsTemporaryCyclesAlive) {
    namespace rt = raven::native::rt;
    const auto cycle = []() {
        Value value(std::make_shared<std::vector<Value>>());
        value.as_array()->push_back(value);
        return value;
    };
    Value items(std::make_shared<std::vector<Value>>(
        std::initializer_list<Value>{cycle(), cycle()}));
    auto probe = rt::make_callable("probe", 1, [](const std::vector<Value>& args) {
        gc::GCRegistry::instance().collect();
        return Value(static_cast<double>(args[0].as_array()->size()));
    });
    EXPECT_EQ(rt::builtin_map(items, probe).to_string(), "[1, 1]");
    Value selected = rt::builtin_filter(items, rt::make_callable("keep", 1,
        [](const std::vector<Value>&) {
            gc::GCRegistry::instance().collect();
            return Value(true);
        }));
    ASSERT_EQ(selected.as_array()->size(), 2u);
    EXPECT_EQ((*selected.as_array())[0].as_array()->size(), 1u);
    EXPECT_EQ((*selected.as_array())[1].as_array()->size(), 1u);

    auto produce = rt::make_callable("produce", 1, [cycle](const std::vector<Value>&) {
        gc::GCRegistry::instance().collect();
        return cycle();
    });
    Value mapped = rt::builtin_map(items, produce);
    ASSERT_EQ(mapped.as_array()->size(), 2u);
    EXPECT_EQ((*mapped.as_array())[0].as_array()->size(), 1u);
    EXPECT_EQ((*mapped.as_array())[1].as_array()->size(), 1u);
}

TEST(NativeCompilerTest, EmitOnlyReferencedSharedGraphicsBindings) {
    auto emit=[](const std::string& source){
        Lexer lexer(source);Parser parser(lexer.tokenize());auto stmts=parser.parse();
        EXPECT_FALSE(parser.has_error());
        return NativeCompiler::compile_to_c(stmts,"native graphics");
    };
    auto plain=emit("println(\"gfx_canvas\");");
    EXPECT_EQ(plain.find("bind_shared_builtin("),std::string::npos);
    auto graphics=emit(R"(
        fn paint(c) { gfx_clear(c,3,5,7); }
        let make = gfx_canvas;
        let canvas=make(20,20);
        paint(canvas);
        let read=fn(c) { return gfx_get_pixel(c,4,5); };
        println(read(canvas));
        gfx_close(canvas);
    )");
    for(const char* name:{"gfx_canvas","gfx_clear","gfx_get_pixel","gfx_close"})
        EXPECT_NE(graphics.find(std::string("bind_shared_builtin(\"")+name+"\")"),std::string::npos);
    for(const char* name:{"gfx_open","phys_bounce","read_file","gfx_mesh4_draw","gfx_font_load","gfx_ui_font"})
        EXPECT_EQ(graphics.find(std::string("bind_shared_builtin(\"")+name+"\")"),std::string::npos);
}

TEST(NativeCompilerTest, SharedHeadlessGraphicsAndPhysicsMatchInterpreter) {
    assert_native_match(R"(
        fn paint(c) { gfx_clear(c,3,5,7); }
        fn sample(c, read = gfx_get_pixel) { return read(c,4,5); }
        fn local(gfx_canvas) { return gfx_canvas(4); }
        let make = gfx_canvas;
        let c=make(20,20);
        paint(c);
        gfx_rect(c,2,3,8,9,60,100,140);
        println(sample(c));
        let read=fn(canvas) { return gfx_get_pixel(canvas,4,5); };
        println(read(c));
        println(local(fn(n) { return n+2; }));
        gfx_camera_ortho(c,[3,2,-5],[0,0,0],[0,1,0],5,0.1,100);
        let vertices=[[-1,-1,0],[1,-1,0],[0,1,0]];
        let faces=[[0,1,2,220,120,80]];
        let mesh=gfx_mesh3_create(vertices,faces);
        gfx_mesh3_draw(c,mesh,[1,1,1],[0,0,0],[0,0,0]);
        println(gfx_get_pixel(c,10,10));
        gfx_mesh3_close(mesh);
        let mesh4=gfx_mesh4_create([[-1,-1,0,0],[1,-1,0,0],[0,1,0,0]],faces);
        gfx_mesh4_draw(c,mesh4,[1,1,1,1],[0,0,0,0,0,0],[0,0,0,0],4);
        println(gfx_get_pixel(c,10,10));
        gfx_mesh4_close(mesh4);
        println(gfx_mesh_resources().count);
        println(phys_aabb_overlap([0,0],[2,2],[1,1],[3,3]));
        println(phys_sphere_overlap([0,0],1,[3,0],1));
        let resize=gfx_canvas_resize;
        println(resize(c,24,18,true),gfx_canvas_size(c));
        println(gfx_get_pixel(c,4,5),gfx_get_pixel(c,23,17));
        println(gfx_canvas_resources().pixel_bytes,gfx_canvas_resources().depth_bytes);
        gfx_close(c);
        println(gfx_canvas_resources().count);
    )");
}

TEST(NativeCompilerTest, SharedHeadlessGraphicsChecksArity) {
    const auto result=run_with_native_compiler("gfx_canvas(3);");
    EXPECT_EQ(result,"ERROR: process exited with code 70");
}

TEST(NativeCompilerTest, SharedHeadlessRetainedUIAndImagesMatchInterpreter) {
    raven::platform::TemporaryDirectory temp;
    ASSERT_FALSE(temp.path().empty());
    const auto canvas_path=fs::path(temp.path())/"canvas image.ppm";
    const auto ui_path=fs::path(temp.path())/"retained UI.ppm";
    const auto quote=[](const fs::path& p){return "\"" + p.generic_string() + "\"";};
    const std::string graphics_source=R"(
        let c=gfx_canvas(24,24);gfx_clear(c,3,5,7);
        gfx_rect(c,2,3,8,9,60,100,140);
        gfx_camera_ortho(c,[3,2,-5],[0,0,0],[0,1,0],5,0.1,100);
        let vertices=[[-1,-1,0],[1,-1,0],[0,1,0]];
        let faces=[[0,1,2,220,120,80]];
        let m=gfx_mesh3_create(vertices,faces);
        gfx_mesh3_draw(c,m,[1,1,1],[0,0,0],[0,0,0]);
        gfx_mesh3_close(m);
    )"+std::string("println(gfx_save_ppm(c,")+quote(canvas_path)+"));gfx_close(c);";
    const std::string ui_source=R"(
        let t=gfx_ui_create(["column",0,0,0,0,0]);
        gfx_ui_scrollable(t,0,true);
        gfx_ui_scrollbar(t,0,true);
        gfx_ui_focus_reveal(t,true);
        let a=gfx_ui_add(t,0,["leaf",0,30,0,0,0]);
        let b=gfx_ui_add(t,0,["leaf",0,30,0,0,0]);
        let check=gfx_ui_add(t,0,["leaf",0,30,0,0,0]);
        let edit=gfx_ui_add(t,0,["leaf",0,30,0,0,0]);
        gfx_ui_widget(t,a,["button","First",true,false]);
        gfx_ui_widget(t,b,["button","Second",true,false]);
        gfx_ui_widget(t,check,["checkbox","Enabled",true,false]);
        gfx_ui_widget(t,edit,["text","",true,false]);
        gfx_ui_placeholder(t,edit,"Search");
        gfx_ui_layout(t,140,60);
        println(gfx_ui_set_focus(t,edit,true),gfx_ui_focused(t));
        println(gfx_ui_set_focus(t,-1,false),gfx_ui_focused(t));
        println(gfx_ui_set_scroll(t,0,0));
        println(gfx_ui_set_shown(t,b,false),gfx_ui_shown(t,b));
        gfx_ui_layout(t,140,60);
        println(gfx_ui_set_shown(t,b,true),gfx_ui_shown(t,b));
        gfx_ui_layout(t,140,60);
        println(gfx_ui_set_value(t,edit,"Draft"),gfx_ui_set_value(t,edit,""));
        println(gfx_ui_set_enabled(t,b,false),gfx_ui_enabled(t,b),gfx_ui_set_enabled(t,b,true));
        println(gfx_ui_set_checked(t,check,true),gfx_ui_set_checked(t,check,false));
        let event=gfx_ui_dispatch_events(t,{"mouse_x":0,"mouse_y":0,"ui_events":[
            [8,0,0,""],[8,0,0,""],[8,0,0,""],[10,0,0,""],[8,0,0,""],[0,0,0,"Raven"]]});
        println(event.focus);
        println(event.activations);
        println(gfx_ui_checked(t,check));
        println(gfx_ui_value(t,edit));
        println(gfx_ui_scroll_info(t,0));
        let image=gfx_canvas(140,60);
        gfx_ui_damage(t,true);
        println(gfx_ui_render(t,image,false));
    )"+std::string("println(gfx_save_ppm(image,")+quote(ui_path)+"));gfx_close(image);gfx_ui_close(t);";
    const auto read=[](const fs::path& p){
        std::ifstream in(p,std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in),{});
    };
    const auto source=graphics_source+ui_source;
    const auto expected=run_with_interpreter(source);
    ASSERT_EQ(expected,"true\ntrue 4\ntrue -1\ntrue\ntrue false\ntrue true\ntrue true\ntrue false true\ntrue true\n4\n[[3, true]]\ntrue\nRaven\n[60, 60]\ntrue\ntrue\n");
    const auto canvas=read(canvas_path),ui=read(ui_path);
    ASSERT_EQ(canvas.size(),std::string("P6\n24 24\n255\n").size()+24*24*3);
    ASSERT_EQ(ui.size(),std::string("P6\n140 60\n255\n").size()+140*60*3);
    fs::remove(canvas_path);fs::remove(ui_path);
    EXPECT_EQ(run_with_native_compiler(source),expected);
    EXPECT_EQ(read(canvas_path),canvas);
    EXPECT_EQ(read(ui_path),ui);
}

TEST(NativeCompilerTest, SharedRetainedUIRejectsInvalidSyntheticEvent) {
    const std::string source=R"(
        let t=gfx_ui_create(["column",0,0,0,0,0]);
        gfx_ui_layout(t,40,40);
        gfx_ui_dispatch_events(t,{"mouse_x":0,"mouse_y":0,"ui_events":[[25,0,0,""]]});
    )";
    EXPECT_THROW(run_with_interpreter(source),std::runtime_error);
    EXPECT_EQ(run_with_native_compiler(source),"ERROR: process exited with code 70");
}

TEST(NativeCompilerTest, SharedMathAndSafeIntegerConversionMatchInterpreter) {
    assert_native_match(R"(
        let convert=int;
        println(convert(-2.9),floor(-2.9),ceil(-2.9),abs(-3));
        println(round(1.5),min(3,4),max(3,4),clamp(5,0,3));
        println(sqrt(9),sin(0),cos(0),tan(0),log(1),exp(0));
        println(int("nan"),int("inf"),int("9223372036854775808"));
        println(int(-9223372036854775808)==-9223372036854775808);
        println(float("1.5"),bool("yes"));
        fn shadow(floor) { return floor(2); }
        println(shadow(fn(x){return x+1;}));
    )");
    EXPECT_EQ(run_with_native_compiler("println(int(9223372036854775808));"),
              "ERROR: process exited with code 70");
}

TEST(NativeCompilerTest, SharedWindowAndUIWaitUseActualSDL2DummyDriver) {
    if(!raven::graphics::window_available())GTEST_SKIP()<<"SDL2 runtime unavailable";
    // These environment overrides are local to the compiled child executable.
    const std::string source=R"(
        set_env("SDL_VIDEODRIVER","dummy");
        set_env("SDL_RENDER_DRIVER","software");
        println(gfx_available());
        let w=gfx_open("Native AOT dummy window",64,48);
        gfx_clear(w,3,5,7);
        println(gfx_get_pixel(w,0,0));
        let t=gfx_ui_create(["column",0,0,0,2,0]);
        let row=gfx_ui_add(t,0,["leaf",0,20,0,0,0]);
        gfx_ui_widget(t,row,["text","Raven",true,false]);
        gfx_ui_layout(t,64,48);
        gfx_ui_damage(t,true);
        gfx_ui_input(w,true);
        gfx_text_input(w,true);
        gfx_ui_wheel_input(w,true);
        gfx_ui_drag_input(w,true);
        let e=gfx_ui_poll(t,w);
        println(e.quit);
        println(gfx_ui_render(t,w,false));
        gfx_present(w);
        println(gfx_present_stats(w).frames);
        let waited=gfx_ui_wait(t,w,1);
        println(waited.quit);
        println(gfx_key(w,"Escape"));
        gfx_text_input(w,false);
        gfx_ui_close(t);
        gfx_close(w);
    )";
    EXPECT_EQ(run_with_native_compiler(source),"true\n[3, 5, 7]\nfalse\ntrue\n1\nfalse\nfalse\n");
}

TEST(NativeCompilerTest, SharedResponsiveWindowUsesActualSDL2DummyDriver) {
    if(!raven::graphics::window_available())GTEST_SKIP()<<"SDL2 runtime unavailable";
    const std::string source=R"(
        set_env("SDL_VIDEODRIVER","dummy");
        set_env("SDL_RENDER_DRIVER","software");
        let w=gfx_open_resizable("Native AOT responsive",40,30);
        let t=gfx_ui_create(["column",0,0,0,0,0]);
        let n=gfx_ui_add(t,0,["leaf",0,0,1,0,0]);
        gfx_ui_widget(t,n,["button","Resize",true,false]);
        gfx_ui_layout(t,40,30);gfx_ui_input(w,true);
        gfx_ui_render(t,w,false);gfx_present(w);
        gfx_ui_poll(t,w);
        let request=gfx_window_set_size;
        request(w,100,60);
        let e=gfx_ui_wait(t,w,10);
        println(e.resized,e.resize_blocked,e.width,e.height);
        println(gfx_ui_rect(t,n),gfx_canvas_size(w));
        println(gfx_ui_render(t,w,false));
        gfx_present(w);println(gfx_present_stats(w).last_upload_pixels);
        println(gfx_canvas_resources().pixel_bytes);
        gfx_ui_close(t);gfx_close(w);
        println(gfx_canvas_resources().count);
    )";
    EXPECT_EQ(run_with_native_compiler(source),
        "true false 100 60\n[0, 0, 100, 60] [100, 60]\ntrue\n6000\n24000\n0\n");
}

TEST(NativeCompilerTest, Utf8AndEmbeddedNulLiteralBytesMatchInterpreter) {
    // A high byte followed immediately by a C++ hex digit used to absorb it.
    const std::string utf8="\xc3\xa9" "abc";
    const std::string nul("a\0" "7b",4);
    const auto quoted=[](const std::string& bytes){return "\""+bytes+"\"";};
    const auto source="let text="+quoted(utf8)+";println(text,len(text));"
        "let other="+quoted(nul)+";println(other,len(other));"
        "let m={"+quoted(utf8)+":42,"+quoted(nul)+":73,\"a\":8};"
        "println(m[text],m[other],m[\"a\"]);";
    const auto expected=utf8+" 5\n"+nul+" 4\n42 73 8\n";
    EXPECT_EQ(run_with_interpreter(source),expected);
    EXPECT_EQ(run_with_native_compiler(source),expected);
}

TEST(NativeCompilerTest, SharedOptionalFontAndShapingImagesMatchInterpreter) {
    const auto* font_path=std::getenv("RAVEN_TEST_FONT");
    if(!font_path||!*font_path)GTEST_SKIP()<<"Set RAVEN_TEST_FONT to an installed test font";
    raven::platform::TemporaryDirectory temp;
    ASSERT_FALSE(temp.path().empty());
    const auto path=fs::path(temp.path())/"native unicode text.ppm";
    const auto source=std::string(R"(
        let name=get_env("RAVEN_TEST_FONT");
        println(gfx_font_available());
        let load=gfx_font_load;
        let f=load(name,24);
        let text="caf)")+"\xc3\xa9" "abc"+R"(";
        println(gfx_font_measure(f,text));
        println(gfx_font_caret(f,text,0));
        println(gfx_font_hit_caret(f,text,0));
        let c=gfx_canvas(300,100);
        let t=gfx_ui_create(["column",0,0,0,0,0]);
        let n=gfx_ui_add(t,0,["leaf",0,48,0,0,0]);
        gfx_ui_widget(t,n,["text",text,true,false]);
        gfx_ui_layout(t,300,100);
        gfx_ui_font(t,f);
        gfx_ui_dispatch_events(t,{"mouse_x":0,"mouse_y":0,"ui_events":[[8,0,0,""]]});
        println(gfx_ui_render(t,c,false),gfx_ui_render(t,c,false));
        gfx_font_text(c,f,4,52,text,220,205,170);
        println(gfx_font_stats(f).mask_bytes>0);
        let shape=gfx_font_shaping_available();
        println(shape);
        if(shape&&get_env("RAVEN_TEST_SHAPING")=="1"){
            let rtl=")"+"\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d"+R"(";
            let shaped=gfx_font_load_shaped(name,24);
            let size=gfx_font_measure(shaped,rtl);
            println(gfx_font_caret(shaped,rtl,0)==size[0],gfx_font_caret(shaped,rtl,8));
            println(gfx_font_hit_caret(shaped,rtl,0));
            gfx_font_text(c,shaped,160,52,rtl,170,220,205);
            println(gfx_font_stats(shaped).shape_hits>0);
            gfx_font_close(shaped);
        }
        gfx_ui_font(t,0);
        gfx_ui_close(t);gfx_font_close(f);
    )"+"println(gfx_save_ppm(c,\""+path.generic_string()+"\"));gfx_close(c);";
    const auto read=[&]{
        std::ifstream file(path,std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(file),{});
    };
    const auto expected=run_with_interpreter(source);
    ASSERT_TRUE(expected.starts_with("true\n"));
    const auto pixels=read();
    ASSERT_EQ(pixels.size(),std::string("P6\n300 100\n255\n").size()+300*100*3);
    fs::remove(path);
    EXPECT_EQ(run_with_native_compiler(source),expected);
    EXPECT_EQ(read(),pixels);
}

TEST(NativeCompilerTest, SharedOptionalFontsUnavailableUseBitmapFallback) {
    raven::platform::TemporaryDirectory temp;
    ASSERT_FALSE(temp.path().empty());
    const auto missing=(fs::path(temp.path())/"absent runtime library").generic_string();
    const auto source="set_env(\"RAVEN_FREETYPE_LIBRARY\",\""+missing+"\");"
        "set_env(\"RAVEN_HARFBUZZ_LIBRARY\",\""+missing+"\");"
        "set_env(\"RAVEN_FRIBIDI_LIBRARY\",\""+missing+"\");"+R"(
        println(gfx_font_available(),gfx_font_shaping_available());
        let t=gfx_ui_create(["column",0,0,0,0,0]);
        let n=gfx_ui_add(t,0,["leaf",0,0,1,0,0]);
        gfx_ui_widget(t,n,["text","Bitmap fallback",true,false]);
        gfx_ui_layout(t,120,40);gfx_ui_font(t,0);
        let c=gfx_canvas(120,40);
        println(gfx_ui_render(t,c,false),gfx_ui_render(t,c,false));
        gfx_ui_close(t);gfx_close(c);
    )";
    EXPECT_EQ(run_with_native_compiler(source),"false false\ntrue false\n");
}

TEST(NativeCompilerTest, SharedGcdLcmSignedMagnitudeAndOverflow) {
    const auto source=R"(
        let divisor=gcd;let multiple=lcm;
        println(divisor(-24.9,18.7),multiple(-24.9,18.7));
        println(divisor(-9223372036854775808,0)==9223372036854775808);
        println(multiple(-9223372036854775808,2)==9223372036854775808);
        println(multiple(0,3),divisor(0,0));
    )";
    const auto expected="6 72\ntrue\ntrue\n0 0\n";
    EXPECT_EQ(run_with_interpreter(source),expected);
    EXPECT_EQ(run_with_native_compiler(source),expected);
    EXPECT_EQ(run_with_native_compiler("lcm(4000000000,4000000001);"),
        "ERROR: process exited with code 70");
}

TEST(NativeCompilerTest, SharedJsonRoundTripsUnicodeAndDoublePrecision) {
    const auto source=R"RVN(
        let decode=parse_json;let encode=to_json;
        let json=decode("{\"name\":\"\\u05e9\\u05dc\\u05d5\\u05dd\",\"amount\":9223372036854775808,\"ratio\":0.12345678901234567}");
        let round=decode(encode(json));
        println(round.name,len(round.name));
        println(round.amount==json.amount,round.ratio==json.ratio);
    )RVN";
    const std::string expected="\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d 8\ntrue true\n";
    EXPECT_EQ(run_with_interpreter(source),expected);
    EXPECT_EQ(run_with_native_compiler(source),expected);
    EXPECT_EQ(run_with_native_compiler("parse_json(\"[1,]\");"),
        "ERROR: process exited with code 70");
}

TEST(NativeCompilerTest, SharedBuiltinSliceMatchesSliceSyntax) {
    assert_native_match(R"(
        let a=[1,2,3,4];
        let cut=slice;
        println(cut(a,-100000000000000000000000000000000000000,100000000000000000000000000000000000000));
        println(cut("Raven",0,100000000000000000000000000000000000000));
        println(cut(a,-2.9,4),a[-2.9:4],cut(a,3,1),cut("Raven",1.9,-1));
    )");
    EXPECT_EQ(run_with_native_compiler("slice([1,2],\"0\",1);"),"ERROR: process exited with code 70");
}

TEST(NativeCompilerTest, SharedCsvCodecMatchesInterpreter) {
    assert_native_match(R"(
        let decode=parse_csv;let encode=to_csv;
        let rows=decode("a,\"b,c\"\r\n\"line1\nline2\",\"say \"\"hello\"\"\"");
        println(rows[0][1],rows[1][1]);println(encode(rows));
        println(len(decode("\"\"")),len(decode("")));
    )");
    EXPECT_EQ(run_with_native_compiler("parse_csv(\"unclosed\\\"\");"),"ERROR: process exited with code 70");
}

TEST(NativeCompilerTest, SharedRetainedImageMatchesInterpreter) {
    assert_native_match(R"(
        let t=gfx_ui_create(["column",0,0,0,0,0]);
        let n=gfx_ui_add(t,0,["leaf",0,20,1,0,0]);
        gfx_ui_widget(t,n,["image","",true,false]);gfx_ui_layout(t,40,20);
        let src=gfx_canvas(2,2);gfx_clear(src,80,120,160);
        let bind=gfx_ui_image;println(bind(t,n,src,"stretch",255));
        let dst=gfx_canvas(40,20);println(gfx_ui_render(t,dst,false),gfx_ui_render(t,dst,false));
        println(gfx_get_pixel(dst,0,0));gfx_clear(src,6,8,10);
        println(gfx_ui_render(t,dst,false),gfx_get_pixel(dst,0,0));
        println(gfx_ui_stats(t).images);gfx_ui_close(t);gfx_close(src);gfx_close(dst);
    )");
}

TEST(NativeCompilerTest, SharedCheckedNumericHelpersMatchInterpreter) {
    assert_native_match(R"(
        let seq=range;println(seq(1.5,4),seq(4,1));
        println(char_code(char(255)),rand_int(5,5));
        let wait=sleep;wait(0);println("done");
        fn local(range){return range(2);}println(local(fn(a){return a+1;}));
    )");
    EXPECT_EQ(run_with_native_compiler("range(9007199254740992,9007199254740994);"),"ERROR: process exited with code 70");
    EXPECT_EQ(run_with_native_compiler("char(256);"),"ERROR: process exited with code 70");
}

TEST(NativeCompilerTest, SharedBinaryEncodingPreservesBytesAcrossNativeBackend) {
    assert_native_match(R"(
        let data=char(0)+char(255)+"Raven";
        let encode=hex_encode;let decode=base64_decode;
        println(encode(data),base64_encode(data));
        println(hex_decode("00FF526176656E")==data,decode("AP9SYXZlbg")==data);
    )");
    EXPECT_EQ(run_with_native_compiler("base64_decode(\"SGVsbG8=oops\");"),"ERROR: process exited with code 70");
}

TEST(NativeCompilerTest, SharedAtlasImageRegionsMatchInterpreter) {
    assert_native_match(R"(
        let t=gfx_ui_create(["row",0,0,0,0,0]);let a=gfx_ui_add(t,0,["leaf",0,0,1,0,0]);
        gfx_ui_widget(t,a,["image","",true,false]);gfx_ui_layout(t,20,20);
        let atlas=gfx_canvas(4,4);gfx_clear(atlas,10,20,30);gfx_rect(atlas,2,0,2,2,120,5,1);
        let bind=gfx_ui_image_region;
        println(bind(t,a,atlas,[2,0,2,2],"stretch",255));
        let c=gfx_canvas(20,20);println(gfx_ui_render(t,c,false),gfx_get_pixel(c,0,0));
        println(bind(t,a,atlas,[0,0,2,2],"stretch",255));
        println(gfx_ui_render(t,c,false),gfx_get_pixel(c,0,0));
        gfx_ui_close(t);gfx_close(atlas);gfx_close(c);
    )");
}

TEST(NativeCompilerTest, ScientificDecimalLiteralsMatchNativeBackend) {
    assert_native_match(R"(
        println(1e3==1000,1.25E-2==0.0125,1_000.25==1000.25);
        println(to_json(5e-324),to_json(-1e-9999),to_json(0.12345678901234567));
    )");
}

TEST(NativeCompilerTest, NumberDisplayAndConversionMatchNativeBackend) {
    assert_native_match(R"(
        let f=num;println(num(true),f(true),num(false),float(true),num(nil));
        println(str(1.2345678901234567),num(str(5e-324))==5e-324,num(str(1e-100))==1e-100);
        println(num(" +1_000.25e-2 "),num("123junk"),num("1"+char(0)+"x"),int("1e3"));
        println(str(num("NaN")),str(float("-Infinity")),str(-0.0));
        let m={};m[1.0000001]="one";m[1.0000002]="two";println(len(m),m[1.0000001],m[1.0000002]);
    )");
}

TEST(NativeCompilerTest, CyclicContainerDisplayAndEqualityMatchNativeBackend) {
    assert_native_match(R"(
        let stringify=str;let a=[];push(a,a);let b=[];push(b,b);
        println(stringify(a),a==b);push(a,1);push(b,2);println(a==b);b[1]=1;println(a==b);
        let m={};m.self=m;let n={};n.self=n;println(str(m),m==n);
        let shared=[7];println([shared,shared]);let z=[];push(z,m);m.self=z;println(str(m));
        a[0]=nil;b[0]=nil;m.self=nil;n.self=nil;z[0]=nil;
    )");
}

TEST(NativeCompilerTest, CoreBuiltinBindingsAndEvaluationOrderMatchNativeBackend) {
    assert_native_match(R"(
        let a=[];let p=push;println(push(a,7),p(a,8),pop(a),a);
        fn use(num){return num(5);}fn from_global(){return num(5);}fn plus30(x){return x+30;}
        println(use(fn(x){return x+10;}));let old=num;
        let num=fn(x){return x+20;};println(num(5),from_global(),old("6.5"));
        {let num=plus30;println(num(5));}println(num(5));
        num=old;println(num(num=fn(x){return 99;}));println(num(0));
        let m={toString:fn(){return "custom";}};println(str(m));
        println(len([1,2]),arr_reverse([1,2]),map_has_key({x:1},"x"));
    )");
}

TEST(NativeCompilerTest, SharedTimeScopeAndSystemBuiltinSemantics) {
    assert_native_match(R"(
        println(time()>1000000000000,clock()>0);
        println(env("RAVEN_M53_NONEXISTENT_ENVIRONMENT_TEST_6190",7),get_env("RAVEN_M53_NONEXISTENT_ENVIRONMENT_TEST_6190"),set_env(1,2));
        try {len(1);} catch(e){println("bad len");}
        try {push(1,2);} catch(e){println("bad push");}
        try {keys(1);} catch(e){println("bad keys");}
        fn f(num){let n=num(2);{let num=fn(x){return x+10;};println(num(2));}return n;}
        println(f(fn(x){return x+1;}));
    )");
}

TEST(NativeCompilerTest, VirtualRowsBuiltinsMatchNativeBackend) {
    assert_native_match(R"(
        let t=gfx_ui_create(["column",0,0,0,0,2]);gfx_ui_scrollable(t,0,true);gfx_ui_scrollbar(t,0,true);
        let configure=gfx_ui_virtual_rows;configure(t,0,1000000,24);let row=0;let i=0;
        while i<8 {let n=gfx_ui_add(t,0,["leaf",0,24,0,0,0]);if i==0 {row=n;}i+=1;}
        gfx_ui_layout(t,100,120);println(gfx_ui_scroll_info(t,0),gfx_ui_virtual_range(t,0));
        gfx_ui_set_scroll(t,0,13000005);println(gfx_ui_virtual_range(t,0),gfx_ui_virtual_index(t,0,row));
        gfx_ui_virtual_start(t,0,500000);println(gfx_ui_virtual_index(t,0,row),gfx_ui_visible_rect(t,row),gfx_ui_stats(t).nodes);gfx_ui_close(t);
    )");
}

TEST(NativeCompilerTest, GlobalBindingsAndFunctionReassignmentFollowSourceOrder) {
    assert_native_match(R"(
        let x=10;fn read(){return x;}println(read());x=20;println(read());
        let [a,b]=[2,3];fn from_destructure(){return a+b;}println(from_destructure());
        fn f(x){return x+1;}let old=f;f=fn(x){return x+5;};println(f(3),old(3));
        fn use(f){return f(3);}println(use(fn(x){return x*2;}));
        println(len([1,2]));fn len(a){return 77;}println(len([]));
        fn again(){return 1;}println(again());fn again(){return 2;}println(again());
        try {before();} catch(e){println("not defined yet");}fn before(){return 9;}println(before());
    )");
}

TEST(NativeCompilerTest, NativeFunctionAndLambdaArityDefaultsAndRestMatchInterpreter) {
    assert_native_match(R"(
        fn add(a,b=2){return a+b;}let alias=add;println(alias(3),alias(3,4));
        fn pack(a,...rest){return a+len(rest);}let p=pack;println(p(10,1,2));
        let lam=fn(first,...rest){let count=len(rest);return first+count;};println(lam(10,1,2,3));
        let defaulted=fn(x=4,y=6){if x>0 {return x+y;}return 0;};println(defaulted(),defaulted(1,2));
        try {alias();} catch(e){println("too few");}try {alias(1,2,3);} catch(e){println("too many");}
        try {lam();} catch(e){println("missing rest head");}
    )");
}

TEST(NativeCompilerTest, GlobalCyclicValueRemainsRootedDuringCollection) {
    assert_native_match(R"(
        let cycle=[];push(cycle,cycle);fn collect(){gc_collect();return len(cycle);}
        println(collect(),str(cycle));cycle[0]=nil;
    )");
}

TEST(NativeCompilerTest, NativeForwardGlobalReadReportsRuntimeError) {
    const std::string source="fn read(){return later;} println(read());let later=3;";
    EXPECT_THROW(run_with_interpreter(source),RuntimeError);
    EXPECT_EQ(run_with_native_compiler(source),"ERROR: process exited with code 70");
}

TEST(NativeCompilerTest, GuardedNativeCallsRetainActualCallableAndArity) {
    assert_native_match(R"(
        fn f(x){return x;} fn replacement(x){return 90;}
        let old=f;println(f(f=replacement)==replacement,f(4),old(4));
        f=old;println(f(5));fn scope(f){return f(6);}println(scope(replacement));
        fn f(x){return x+20;}println(f(7),old(7));
        fn count(n){if n<=0 {return 0;}return 1+count(n-1);}println(count(10));
        fn d(x=3){return x;}fn r(x,...rest){return x+len(rest);}
        println(d(),d(4),r(4,1,2),r(4));
        try {f();} catch(e){println("few");}
        try {d(1,2);} catch(e){println("many");}
        {let f=replacement;println(f(1));}println(f(1));
    )");
}

TEST(NativeCompilerTest, NativeBinaryOrderCoalescingAndInvalidSliceAreLazy) {
    assert_native_match(R"(
        let trace=[];fn mark(n){push(trace,n);return n;}
        println(mark(1)+mark(2),trace);
        trace=[];let x=4;println(x+(x=8),x);
        println(7??mark(3),trace);println(nil??mark(4),trace);
        println(false??mark(5),0??mark(6),trace);
        println(42??(1/0));
        trace=[];try {[1,2]["wrong":mark(7)];} catch(e){println("bad start",trace);}
        try {1[mark(8):mark(9)];} catch(e){println("bad receiver",trace);}
        println(nil?.[mark(10):mark(11)],trace);
    )");
}

TEST(NativeCompilerTest, NativeMoveInvalidatesAndAssignmentRevivesSlot) {
    assert_native_match(R"(
        let x=5;let moved=move x;println(moved);
        try {println(x);} catch(e){println("moved read");}
        try {move x;} catch(e){println("double move");}
        x=8;println(x);
        fn local(){let data=[1,2];let y=move data;println(y);
            try{println(data);}catch(e){println("local moved");}
            data=[3];println(data);}
        local();
        try {move (1+2);} catch(e){println("bad move operand");}
    )");
}

TEST(NativeCompilerTest, NativeTemporaryBinaryAndIndexReceiversSurviveCollection) {
    assert_native_match(R"(
        fn cycle(){let a=[];push(a,a);return a;}
        fn collect_array(){gc_collect();return [];}
        fn collect_index(){gc_collect();return 0;}
        let a=cycle()+collect_array();println(len(a),str(a));
        let b=cycle()[collect_index()];println(len(b),str(b));
        a[0][0]=nil;b[0]=nil;
    )");
}

TEST(NativeCompilerTest, PureOperandFastPathsPreserveOrderAndErrors) {
    assert_native_match(R"(
        let trace=[];fn mark(n){push(trace,n);return n;}
        println(mark(1)+2,3+mark(4),trace);
        let x=10;println(x+2,2+x,x+(x=12),x);
        let a=4;let b=5;println(a+b,(a)+(b));
        let moved=move b;
        try {b+mark(8);} catch(e){println("left fails",trace);}
        try {mark(9)+b;} catch(e){println("right fails",trace);}
        fn bad(){let q=1;let old=move q;return q;}
        try {bad()+3;} catch(e){println("bad left");}
        try {3+bad();} catch(e){println("bad right");}
        b=6;println(a+b,moved);
    )");
}

TEST(NativeCompilerTest, CameraQueriesMatchInterpreterIncludingAliases) {
    assert_native_match(R"(
        let c=gfx_canvas(100,80);gfx_camera_ortho(c,[0,0,0],[0,0,1],[0,1,0],4,1,10);
        let inverse=gfx_unproject3;let depth=gfx_depth_at;
        println(inverse(c,gfx_project3(c,[1,1,2])),depth(c,50,40));
        gfx_triangle3(c,[-2,-2,2],[2,-2,2],[0,2,2],0,255,0);
        println(depth(c,50,40),inverse(c,[50,40,depth(c,50,40)]));
        println(inverse(c,[0,0,11]),depth(c,-1,0));
        gfx_close(c);
    )");
}

TEST(NativeCompilerTest, NativeCallAndLiteralTemporaryRootsSurviveLaterCollection) {
    assert_native_match(R"(
        fn cycle(){let a=[];push(a,a);return a;}
        fn collect(){gc_collect();return 0;}
        fn inspect(a,b){return len(a);}
        println(inspect(cycle(),collect()));
        let alias=inspect;println(alias(cycle(),collect()));
        fn inspect_after_gc(a){gc_collect();return len(a);}
        println(inspect_after_gc(cycle()));
        let arr=[cycle(),collect()];println(len(arr[0]));
        let m={x:cycle(),y:collect()};println(len(m.x));
        arr[0][0]=nil;m.x[0]=nil;
    )");
}

TEST(NativeCompilerTest, NativeCollectionSpreadsMatchInterpreter) {
    assert_native_match(R"(
        let a=[1,2];let b=[0,...a,..."hi",...9,3];
        println(b);
        let m={x:10,z:3};let n={...m,x:20,y:30};
        println(n.x,n.y,n.z,len(n));
        let q={...5,k:9};println(q.k,len(q));
    )");
}

TEST(NativeCompilerTest, NativeLocalSlotsAndReassignmentRemainRooted) {
    assert_native_match(R"(
        fn local(){let a=[];push(a,a);gc_collect();println(len(a));return a;}
        let a=local();println(str(a));
        fn container_param(a){a=[];push(a,a);gc_collect();return len(a);}
        println(container_param(nil));
        fn cycle(){let q=[];push(q,q);return q;}
        fn iterations(){
            for(let q in [cycle(),cycle()]){gc_collect();println(len(q));}
        }
        iterations();
        a[0]=nil;
    )");
}

TEST(NativeCompilerTest, NativeClosuresShareMutableBindingsAndRespectShadowing) {
    assert_native_match(R"(
        fn counter(){let n=0;let inc=fn(){n+=1;return n;};let read=fn(){return n;};return [inc,read];}
        let p=counter();let q=counter();
        println(p[0](),p[1](),p[0](),p[1](),q[1](),q[0]());
        fn nested(){let x=10;return fn(){return fn(){x+=1;return x;};};}
        let middle=nested();let inner=middle();let another=middle();
        println(inner(),another(),inner());
        fn shadow(){let x=2;let a=fn(){return x;};{let x=9;let b=fn(){return x;};println(b());}x=7;return a;}
        println(shadow()());
        let funcs=[];for(let item in [1,2,3]){push(funcs,fn(){return item;});}
        println(funcs[0](),funcs[1](),funcs[2]());
    )");
}

TEST(NativeCompilerTest, NativeEscapedCaptureTracesCyclesWithoutStackRoots) {
    assert_native_match(R"(
        fn outer(){let a=[];push(a,a);return fn(){gc_collect();return len(a);};}
        let f=outer();gc_collect();println(f());
        fn callback(){let a=[];push(a,a);return fn(v){gc_collect();return len(a)+v;};}
        println(map([1,2],callback()));
        fn moved(){
            let a=[1,2];let take=fn(){return move a;};
            let b=take();println(b);
            try {println(a);}catch(e){println("moved");}
            a=[3];println(take());
        }
        moved();
    )");
}

TEST(NativeCompilerTest, SweptSpheresShareActualPhysicsRuntime) {
    assert_native_match(R"(
        let cast=phys_sweep_sphere;
        let h=cast([0,0],0.5,[8,0],[5,0],0.5);
        println(h.time,h.normal,h.started_overlapping);
        println(phys_bounce([8,0],h.normal,1));
        let h4=cast([0,0,0,0],0.5,[0,0,0,8],[0,0,0,5],0.5);
        println(h4.time,h4.normal);
        println(cast([0,0],1,[10,0],[5,2],1));
        println(cast([0,0],1,[0,0],[1.5,0],1).penetration);
    )");
}

TEST(NativeCompilerTest, ContainerClosureCyclesAreCollectedWithoutErasingLiveCaptures) {
    assert_native_match(R"(
        gc_collect();
        fn dead_array(){let a=[];push(a,fn(){return a;});}
        fn dead_map(){let m={};m.self=fn(){return m;};}
        dead_array();dead_map();
        println(gc_collect()>=2);
        fn live_array(){let a=[];push(a,fn(){return a;});return a;}
        let a=live_array();gc_collect();println(len(a));
        a=nil;println(gc_collect()>=1);
    )");
}

TEST(NativeCompilerTest, LogicalVirtualScrollSharesRuntimeAndStableMapping) {
    assert_native_match(R"(
        let t=gfx_ui_create(["column",0,0,0,4,2]);
        gfx_ui_scrollable(t,0,true);gfx_ui_virtual_rows(t,0,1000000,20);
        let slot=gfx_ui_add(t,0,["leaf",0,20,0,0,0]);gfx_ui_layout(t,100,100);
        let scroll=gfx_ui_virtual_scroll_to;
        println(scroll(t,0,500000,"center"),gfx_ui_scroll_info(t,0)[0]);
        println(gfx_ui_virtual_index(t,0,slot),scroll(t,0,500000,"nearest"));
        println(scroll(t,0,999999,"end"),gfx_ui_scroll_info(t,0)[0]==gfx_ui_scroll_info(t,0)[1]);
        gfx_ui_close(t);
    )");
}

TEST(NativeCompilerTest, NativeDestructuringMatchesInterpreterForBytesMissingAndSharedCells) {
    assert_native_match(R"RVN(
        let count=0;fn once(){count+=1;return [10,20];}
        let [a,b,c]=once();println(a,b,c,count);
        let [x,y,z]="hi";println(x,y,z);
        let [p,q]=5;println(p,q);
        let {foo,missing}={foo:3};println(foo,missing);
        let {z}=[1];println(z);
        let [dup,dup]=[1,2];println(dup);
        let []=once();let {}=once();println(count);
        fn local(){let a=5;let f=fn(){return a;};let [b,a,c,b]=[10,20,30,40];println(a,b,c,f());return f;}
        println(local()());
        fn root(){let [a,b]=[[1],nil];gc_collect();return a;}println(root());
        fn build_funcs(){let result=[];for i in [1,2,3]{let [x,y]=[i,i+10];push(result,fn(){return x+y;});}return result;}
        let funcs=build_funcs();println(funcs[0](),funcs[1](),funcs[2]());
        let [byte1,byte2]="é";println(hex_encode(byte1),hex_encode(byte2));
        let {method}={method:fn(x){return x+1;}};println(method(9));
    )RVN");
}

TEST(NativeCompilerTest, BatchFourDimensionalProjectionAndInverseMatchAST) {
    assert_native_match(R"RVN(
        let p=gfx_project4_batch([[3,0,0,1],[1,2,3,4],[-5,10,0,-1]],4);
        let inverse=gfx_unproject4;println(p,inverse(p[0],1,4),inverse([1,2,3],4,4));
    )RVN");
}

TEST(NativeCompilerTest, TesseractCrossSectionAndRangeOnlyEventsMatchInterpreter) {
    assert_native_match(R"RVN(
        let s=gfx_tesseract_slice4([1,2,3,4],[0,0,0,0,0,0],[0,0,0,0],0);
        let c=gfx_canvas(100,100);gfx_camera(c,[3,2,-8],[0,0,0],[0,1,0],55,0.1,100);
        gfx_mesh3(c,s.vertices,s.faces);
        println(len(s.vertices),len(s.faces),len(s.facets),gfx_depth_at(c,50,50)!=nil);
        let empty=gfx_tesseract_slice4([1,2,3,4],[0,0,0,0,0,0],[0,0,0,0],5);
        println(len(empty.vertices),len(empty.faces));gfx_close(c);
        let t=gfx_ui_create(["column",0,0,0,0,0]);
        let slider=gfx_ui_add(t,0,["leaf",0,40,0,0,0]);
        let field=gfx_ui_add(t,0,["leaf",0,40,0,0,0]);
        gfx_ui_widget(t,slider,["slider","Volume",true,false]);
        gfx_ui_widget(t,field,["text","abc",true,false]);
        gfx_ui_layout(t,100,80);gfx_ui_set_focus(t,slider,false);
        let r=gfx_ui_dispatch_events(t,{"mouse_x":0,"mouse_y":0,"ui_events":[[28,0,0,""],[30,0,0,""],[32,0,0,""],[8,0,0,""],[31,0,0,""]]});
        println(r.changes,len(r.activations),gfx_ui_value(t,field));gfx_ui_close(t);
    )RVN");
}

TEST(NativeCompilerTest, SharedIndependentWindowsUseActualSDL2DummyDriver) {
    if(!raven::graphics::window_available())GTEST_SKIP()<<"SDL2 runtime unavailable";
    EXPECT_EQ(run_with_native_compiler(R"RVN(
        set_env("SDL_VIDEODRIVER","dummy");set_env("SDL_RENDER_DRIVER","software");
        let a=gfx_open("A",80,48);let b=gfx_open("B",96,56);
        gfx_clear(a,1,2,3);gfx_clear(b,4,5,6);gfx_present(a);gfx_present(b);
        println(gfx_get_pixel(a,0,0),gfx_get_pixel(b,0,0));
        let t=gfx_ui_create(["column",0,0,0,0,0]);let n=gfx_ui_add(t,0,["leaf",0,0,1,0,0]);
        gfx_ui_widget(t,n,["button","A",true,false]);gfx_ui_layout(t,80,48);gfx_ui_input(a,true);
        let u=gfx_ui_create(["column",0,0,0,0,0]);let m=gfx_ui_add(u,0,["leaf",0,0,1,0,0]);
        gfx_ui_widget(u,m,["button","B",true,false]);gfx_ui_layout(u,96,56);gfx_ui_input(b,true);
        let e=gfx_ui_wait(t,a,1);let p=gfx_ui_poll(u,b);println(e.quit,p.quit);
        gfx_ui_close(t);gfx_close(a);
        println(gfx_canvas_resources().count,gfx_ui_render(u,b,true));gfx_present(b);
        println(gfx_canvas_size(b));gfx_ui_close(u);gfx_close(b);
        println(gfx_canvas_resources().count);
    )RVN"),"[1, 2, 3] [4, 5, 6]\nfalse false\n1 true\n[96, 56]\n0\n");
}

TEST(NativeCompilerTest, NativeGridLayoutAndHitTestingMatchInterpreter) {
    assert_native_match(R"RVN(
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
    )RVN");
}

TEST(NativeCompilerTest, NativeRadioSpriteAndBroadphaseMatchInterpreter) {
    assert_native_match(R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,0]);
        let a=gfx_ui_add(t,0,["leaf",0,40,0,0,0]);let b=gfx_ui_add(t,0,["leaf",0,40,0,0,0]);
        gfx_ui_widget(t,a,["radio","A",true,true]);gfx_ui_widget(t,b,["radio","B",true,false]);
        gfx_ui_layout(t,100,80);gfx_ui_set_focus(t,a,false);
        let r=gfx_ui_dispatch_events(t,{"mouse_x":0,"mouse_y":0,"ui_events":[[28,0,0,""]]});
        println(gfx_ui_checked(t,a),gfx_ui_checked(t,b),r.activations,gfx_ui_stats(t).radio_groups);
        gfx_ui_close(t);
        let atlas=gfx_canvas(2,1);gfx_clear_rgba(atlas,0,0,0,0);
        gfx_pixel_rgba(atlas,0,0,255,0,0,128);gfx_pixel_rgba(atlas,1,0,0,255,0,255);
        let dst=gfx_canvas(4,1);gfx_clear_rgba(dst,0,0,255,128);
        let draw=gfx_blit_sprites;draw(dst,atlas,[[0,0,2,1,0,0,4,1,255,true,false]]);
        println(gfx_get_pixel_rgba(dst,0,0),gfx_get_pixel_rgba(dst,3,0));
        gfx_close(dst);gfx_close(atlas);
        let pairs=phys_aabb_pairs;
        println(pairs([[[0,0],[1,1]],[[1,0],[2,1]],[[0.5,0],[1.5,1]]]),pairs([]));
        println(pairs([[[0,0,0,0],[1,1,1,1]],[[0.5,0,0,0],[1.5,1,1,1]],[[0,0,0,1],[1,1,1,2]]]));
    )RVN");
}

TEST(NativeCompilerTest, NativeLexicalCellOnlyCyclesAreCollected) {
    namespace rt=raven::native::rt;
    for(int i=0;i<40;++i){
        std::weak_ptr<Callable> weak;std::weak_ptr<rt::NativeCell> cellweak;
        Value retained;gc::ScopedRoot root(retained);
        {
            rt::NativeLocal local{Value()};
            auto cell=local.capture_cell();
            retained=rt::make_callable_with_captures("recursive native",0,0,[cell](const std::vector<Value>&){return cell->get();},{cell});
            local.assign(retained);weak=retained.as_callable();cellweak=cell;
        }
        gc::GCRegistry::instance().collect();EXPECT_FALSE(weak.expired());EXPECT_FALSE(cellweak.expired());
        retained=Value();gc::GCRegistry::instance().collect();EXPECT_TRUE(weak.expired());EXPECT_TRUE(cellweak.expired());
    }
}

TEST(NativeCompilerTest, ScopedNamedFunctionsSupportRecursionCaptureAndRedeclaration) {
    assert_native_match(R"RVN(
        fn factory(){let offset=3;fn fact(n){if n<=1{return 1;}return n*fact(n-1);}fn add(n){return fact(n)+offset;}return add;}
        let f=factory();println(f(5));
        fn loopfunctions(){let result=[];for i in [1,2,3]{fn number(){return i;}push(result,number);}return result;}
        let fs=loopfunctions();println(fs[0](),fs[1](),fs[2]());
        fn redeclare(){fn a(){return 1;}fn b(){return a();}fn a(){return 5;}return b;}
        println(redeclare()());
        fn shadow(){let x=5;fn f(){return x;}{fn f(){return 7;}println(f());}return f;}
        println(shadow()());
        fn defaults(){let n=4;fn add(x=n,y=x+1){return x+y;}return add;}
        let d=defaults();println(d(),d(5),d(2,3));
        fn rest_factory(){let n=3;fn sum(x,...rest){return n+x+len(rest);}return sum;}
        let sum=rest_factory();println(sum(5),sum(5,1,2));
        let x=9;
        fn earlier(){println(x);let x=3;fn f(){return x;}return f;}println(earlier()());
        fn shadowed_parameter(){let f=fn(x){return x;};let x=3;return f;}println(shadowed_parameter()(8));
        fn local_shadow(){let x=1;let f=fn(){let x=2;return x;};return f;}println(local_shadow()());
        fn unrelated_scope(){let x=10;let f=fn(){return x;};{let x=20;}return f;}println(unrelated_scope()());
        let recursive=factory();gc_collect();println(recursive(4));recursive=nil;gc_collect();
    )RVN");
}
TEST(NativeCompilerTest, ForwardLexicalCapturesAreRejectedInsteadOfFreezingOuterBindings) {
    const std::vector<std::string> sources={
        "let x=3;fn outer(){fn read(){return x;}let x=5;return read;}println(outer()());",
        "let x=3;fn outer(){let f=fn(){return x;};let x=5;return f;}println(outer()());",
        "let x=2;fn outer(){let f=fn(){return fn(){return x;};};let x=5;return f;}println(outer()()());",
        "fn b(){return 9;}fn outer(){fn a(){return b();}fn b(){return 1;}return a;}println(outer()());",
        "fn outer(){let x=1;{let f=fn(){return x;};let x=5;return f;}}println(outer()());"
    };
    for(const auto& source:sources){
        Lexer lex(source);Parser parser(lex.tokenize());auto stmts=parser.parse();ASSERT_FALSE(parser.has_error());
        try{NativeCompiler::compile_to_c(stmts,"forward");FAIL()<<"Unexpected native compilation: "<<source;}
        catch(const std::runtime_error& e){EXPECT_NE(std::string(e.what()).find("Forward or ambiguous native lexical capture"),std::string::npos);}
    }
}
TEST(NativeCompilerTest, UnsupportedAsyncAndClassDeclarationsFailExplicitly) {
    for(const auto* source:{"async fn work(){return 1;}println(work());","fn outer(){struct Pair {a,b} return 1;}println(outer());","class Item { }"}){
        Lexer lex(source);Parser parser(lex.tokenize());auto stmts=parser.parse();ASSERT_FALSE(parser.has_error())<<source;
        EXPECT_THROW(NativeCompiler::compile_to_c(stmts,"unsupported"),std::runtime_error);
    }
}

TEST(NativeCompilerTest, NativeAudioMixerMatchesInterpreter) {
    assert_native_match(R"RVN(
        let h=audio_open(false);let c=audio_pcm(h,24000,1,[0,1000,-1000]);let v=audio_play(h,c,1000,0,false);
        println(audio_render(h,6));println(audio_playing(h,v));
        let play=audio_play;let voice=play(h,c,500,1000,true);println(audio_render(h,7));println(audio_stop(h,voice));
        audio_unload(h,c);println(audio_stats(h).clips,audio_stats(h).voices,audio_stats(h).frames_mixed);audio_close(h);
    )RVN");
}

TEST(NativeCompilerTest, LexicalDefaultsAreIndependentOfCallerShadowing) {
    assert_native_match(R"RVN(
        let x=7;fn f(a=x,b=a+1){return a+b;}
        fn shadow(){let x=100;return f();}
        println(shadow(),f(3),f(3,9));
        let h=fn(a=x,b=a+2){return a+b;};println(h(),h(5));
        fn collect(){gc_collect();}
        fn outer(){let a=[];push(a,a);collect();println(len(a));}outer();
    )RVN");
}

TEST(NativeCompilerTest, ChannelQueuesRetainCyclicMessagesAndExplicitReleaseMatchesInterpreter){
    assert_native_match(R"RVN(
        let ch=chan_create(1);fn put(){let a=[];push(a,a);chan_send(ch,a);}
        put();gc_collect();println(len(chan_recv(ch)));
        println(chan_release(ch),chan_close(ch),chan_release(ch),chan_release(ch));
        let c=chan_create(2);let send=chan_send;send(c,1);send(c,2);chan_close(c);
        println(chan_release(c),chan_recv(c),chan_recv(c),chan_recv(c),chan_release(c));
    )RVN");
}

TEST(NativeCompilerTest, GamepadLifecycleAndSnapshotTypesMatchInterpreter) {
    assert_native_match(R"RVN(
        let available=gfx_gamepads_available;
        if available(){
            println(gfx_gamepads_open(),gfx_gamepads_open());
            let p=gfx_gamepads_poll();println(type(p.pads),type(p.overflow));
            println(gfx_gamepads_close(),gfx_gamepads_close());
        }else{println("unavailable");}
    )RVN");
}

TEST(NativeCompilerTest, RotatedAtlasBatchRGBAAndCardinalSamplingMatchInterpreter){
    assert_native_match(R"RVN(
        let a=gfx_canvas(2,1);gfx_clear_rgba(a,0,0,0,0);
        gfx_pixel_rgba(a,0,0,255,0,0,128);gfx_pixel_rgba(a,1,0,0,255,0,255);
        let b=gfx_canvas(6,6);gfx_clear_rgba(b,0,0,0,0);
        let draw=gfx_blit_rotated_sprites;draw(b,a,[[0,0,2,1,1,1,2,1,255,90]]);
        println(gfx_get_pixel_rgba(b,2,0),gfx_get_pixel_rgba(b,2,1),gfx_get_pixel_rgba(b,1,0));
        gfx_clear_rgba(b,0,0,0,0);draw(b,a,[[0,0,2,1,1,1,2,1,255,true,false,90]]);
        println(gfx_get_pixel_rgba(b,2,0),gfx_get_pixel_rgba(b,2,1));gfx_close(a);gfx_close(b);
    )RVN");
}

TEST(NativeCompilerTest, SiblingReorderAndCustomTabOrderMatchInterpreter){
    assert_native_match(R"RVN(
        let t=gfx_ui_create(["row",0,0,0,0,0]);
        let a=gfx_ui_add(t,0,["leaf",1,1,1,0,0]);let b=gfx_ui_add(t,0,["leaf",1,1,1,0,0]);let c=gfx_ui_add(t,0,["leaf",1,1,1,0,0]);
        gfx_ui_widget(t,a,["button","A",true,false]);gfx_ui_widget(t,b,["button","B",true,false]);gfx_ui_widget(t,c,["button","C",true,false]);
        let move_before=gfx_ui_reorder;println(move_before(t,c,a));gfx_ui_layout(t,90,30);
        println(gfx_ui_hit(t,10,10),gfx_ui_hit(t,40,10),gfx_ui_hit(t,70,10));
        println(gfx_ui_tab_order(t,[b,c,a]));gfx_ui_set_enabled(t,c,false);
        let e={"mouse_x":0,"mouse_y":0,"ui_events":[[8,0,0,""]]};
        println(gfx_ui_dispatch_events(t,e).focus,gfx_ui_dispatch_events(t,e).focus);
        gfx_ui_close(t);
    )RVN");
}

TEST(NativeCompilerTest, RowColumnAndGridAlignmentMatchInterpreter){
    assert_native_match(R"RVN(
        let t=gfx_ui_create(["row",0,0,0,5,3]);
        let a=gfx_ui_add(t,0,["leaf",20,10,1,0,0,"stretch","center"]);
        let b=gfx_ui_add(t,0,["leaf",20,15,1,0,0,"stretch","end"]);
        gfx_ui_layout(t,100,60);println(gfx_ui_rect(t,a),gfx_ui_rect(t,b));
        let align=gfx_ui_set_alignment;println(align(t,a,"stretch","start"));
        gfx_ui_layout(t,100,60);println(gfx_ui_rect(t,a));gfx_ui_close(t);
        let grid=gfx_ui_create(["grid",0,0,0,2,2,4]);
        for i in range(0,16){gfx_ui_add(grid,0,["leaf",5,8,0,0,0,"center","end"]);}
        gfx_ui_layout(grid,80,80);println(gfx_ui_rect(grid,1),gfx_ui_hit(grid,10,10));gfx_ui_close(grid);
    )RVN");
}

TEST(NativeCompilerTest, BulkNumericProgressAndSliderUpdatesMatchInterpreter){
    assert_native_match(R"RVN(
        let t=gfx_ui_create(["row",0,0,0,0,0]);let a=gfx_ui_add(t,0,["leaf",5,5,1,0,0]);let b=gfx_ui_add(t,0,["leaf",5,5,1,0,0]);
        gfx_ui_widget(t,a,["slider","A",true,false]);gfx_ui_widget(t,b,["progress","B",true,false]);
        let batch=gfx_ui_set_numbers;println(batch(t,[[a,100],[b,300],[a,200]]));println(gfx_ui_number(t,a),gfx_ui_number(t,b));
        println(batch(t,[[a,200],[b,300]]));gfx_ui_close(t);
    )RVN");
}

TEST(NativeCompilerTest, RetainedMeshGeometricPickingMatchesInterpreter){
    assert_native_match(R"RVN(
        let c=gfx_canvas(640,480);let m=gfx_mesh3_create([[-1,-1,0],[1,-1,0],[0,1,0]],[[0,1,2,50,60,70]]);
        let pick=gfx_mesh3_pick;let h=pick(c,m,[320,240],[1,1,1],[0,0,0],[0,0,0]);println(h.face,h.depth,h.position,h.uv==nil);
        println(pick(c,m,[0,0],[1,1,1],[0,0,0],[0,0,0])==nil);gfx_camera_ortho(c,[0,0,-5],[0,0,0],[0,1,0],6,0.05,50);
        let q=pick(c,m,[320,240],[1,1,1],[0,0,0],[0,0,0]);println(q.face,q.depth,q.barycentric);gfx_mesh3_close(m);gfx_close(c);
    )RVN");
}

TEST(NativeCompilerTest, RetainedDirectionalLightingMatchesInterpreter){
    assert_native_match(R"RVN(
        let c=gfx_canvas(80,80);let m=gfx_mesh3_create([[-1,-1,0],[1,-1,0],[0,1,0]],[[0,1,2,200,100,60]]);
        let lit=gfx_mesh3_draw_lit;lit(c,m,[1,1,1],[0,0,0],[0,0,0],[0,0,1],0.25);println(gfx_get_pixel(c,40,40));
        gfx_clear(c,0,0,0);lit(c,m,[1,1,1],[0,0,0],[0,0,0],[0,0,-1],0.25);println(gfx_get_pixel(c,40,40));gfx_mesh3_close(m);gfx_close(c);
    )RVN");
}

TEST(NativeCompilerTest, BulkArrayReserveAndExtendMatchInterpreterIncludingSelfAndCycles){
    assert_native_match(R"RVN(
        let a=[];let reserve=arr_reserve;let extend=arr_extend;println(reserve(a,64)>=64,len(a));let alias=a;push(a,1);push(a,2);
        println(extend(a,alias),a);println(extend(alias,[3,4]),a);println(reserve(a,0)>=64,arr_capacity(a)>=64);
        let cyc=[];push(cyc,cyc);extend(cyc,cyc);gc_collect();println(len(cyc),len(cyc[0]),len(cyc[1]));
    )RVN");
}

TEST(NativeCompilerTest, RetainedTabStripSelectionMatchesInterpreter){
    assert_native_match(R"RVN(
        let t=gfx_ui_create(["row",0,0,0,0,0]);let a=gfx_ui_add(t,0,["leaf",0,0,1,0,0]);let b=gfx_ui_add(t,0,["leaf",0,0,1,0,0]);
        gfx_ui_widget(t,a,["tab","A",true,true,"center"]);gfx_ui_widget(t,b,["tab","B",true,false,"center"]);gfx_ui_layout(t,100,40);
        println(gfx_ui_checked(t,a),gfx_ui_checked(t,b));gfx_ui_set_focus(t,a,false);let e=gfx_ui_dispatch_events(t,{"mouse_x":0,"mouse_y":0,"ui_events":[[4,0,0,""]]});println(e.focus,e.activations[0][0],gfx_ui_checked(t,b));gfx_ui_close(t);
    )RVN");
}

TEST(NativeCompilerTest, Retained4DProjectedLightingMatchesInterpreter){
    assert_native_match(R"RVN(
        let c=gfx_canvas(80,80);let m=gfx_mesh4_create([[-1,-1,0,0],[1,-1,0,0],[0,1,0,0]],[[0,1,2,200,100,60]]);
        let light=gfx_mesh4_draw_lit;light(c,m,[1,1,1,1],[0,0,0,0,0,0],[0,0,0,0],4,[0,0,1],0.25);println(gfx_get_pixel(c,40,40));
        gfx_clear(c,0,0,0);light(c,m,[1,1,1,1],[0,0,0,0,0,0],[0,0,0,0],4,[0,0,-1],0.25);println(gfx_get_pixel(c,40,40));gfx_mesh4_close(m);gfx_close(c);
    )RVN");
}

TEST(NativeCompilerTest, SharedPanicBindingWorksInCheckedBranchesAndReportsRuntimeError){
    assert_native_match(R"RVN(
        fn checked(x){if x<0 {panic("negative");}return x;}
        println(checked(4));let fail=panic;fn scope(panic){return panic(2);}fn twice(x){return x*2;}println(scope(twice));
    )RVN");
    const std::string invalid=R"RVN(let fail=panic;fail("expected panic");println("unreachable");)RVN";
    EXPECT_THROW(run_with_interpreter(invalid),RuntimeError);
    EXPECT_EQ(run_with_native_compiler(invalid),"ERROR: process exited with code 70");
}

TEST(NativeCompilerTest, RetainedMeshInstanceBatchMatchesInterpreter){
    assert_native_match(R"RVN(
        let c=gfx_canvas(80,80);let v=[[-1,-1,0],[1,-1,0],[0,1,0]];let m=gfx_mesh3_create(v,[[0,1,2,200,100,60]]);
        let instances=[[[1,1,1],[0,0,0],[100,0,0]],[[1,1,1],[0,0,0],[0,0,0]]];let draw=gfx_mesh3_draw_batch;draw(c,m,instances);println(gfx_get_pixel(c,40,40));
        let t=gfx_canvas(2,2);gfx_clear(t,90,150,220);let mt=gfx_mesh_tex3_create(v,[[0,0],[1,0],[0.5,1]],[[0,1,2,0,1,2,255,255,255]]);
        gfx_clear(c,0,0,0);gfx_mesh_tex3_draw_batch(c,t,mt,instances);println(gfx_get_pixel(c,40,40));gfx_mesh3_close(m);gfx_mesh3_close(mt);gfx_close(t);gfx_close(c);
    )RVN");
}

TEST(NativeCompilerTest, DisclosureWidgetIndependentToggleMatchesInterpreter){
    assert_native_match(R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,4]);let a=gfx_ui_add(t,0,["leaf",0,34,0,0,0]);let b=gfx_ui_add(t,0,["leaf",0,34,0,0,0]);
        gfx_ui_widget(t,a,["disclosure","Details",true,false]);gfx_ui_widget(t,b,["disclosure","Other",true,true]);gfx_ui_layout(t,120,80);
        gfx_ui_set_focus(t,a,false);let e=gfx_ui_dispatch_events(t,{"mouse_x":0,"mouse_y":0,"ui_events":[[10,0,0,""],[10,0,0,""]]});
        println(len(e.activations),e.activations[0][1],e.activations[1][1],gfx_ui_checked(t,a),gfx_ui_checked(t,b));gfx_ui_close(t);
    )RVN");
}

TEST(NativeCompilerTest, MapMergeDeleteAndCountIfMatchInterpreter){
    assert_native_match(R"RVN(
        let a={"left":1,"shared":3};let b={"right":2,"shared":9};let merge=map_merge;
        let c=merge(a,b);println(c.left,c.right,c.shared,a.shared,len(a),len(b));
        let d=map_merge(c,c);map_delete(d,"shared");println(map_has_key(c,"shared"),map_has_key(d,"shared"),d.left);
        println(len(map_merge(nil,a)),len(map_merge(nil,7)),map_delete(7,"x"));
        let items=[1,2,3];fn pred(x){push(items,x+10);return x<4;}println(count_if(items,pred),len(items));
        let cycle=[];push(cycle,cycle);let original={"value":cycle};let copied=map_merge(nil,original);map_delete(original,"value");cycle=nil;gc_collect();println(len(copied.value),len(copied.value[0]));copied.value[0]=nil;
    )RVN");
}

TEST(NativeCompilerTest, MixedArraySortAndCompoundKeyDisplayMatchInterpreter){
    assert_native_match(R"RVN(
        let values=[2,"15",10,"2",1,"a",false,nil];let sort=sort_arr;sort(values);println(values);
        let cycle=[];push(cycle,cycle);push(cycle,2);push(cycle,"a");sort_arr(cycle);println(cycle);cycle[1]=nil;
        let m={};let key=["key"];m[key]=7;println(m[key]);let self={};let old=str(self);self[self]=5;println(self[old]);
    )RVN");
}

TEST(NativeCompilerTest, Retained4DMeshInstanceBatchMatchesInterpreter){
    assert_native_match(R"RVN(
        let c=gfx_canvas(80,80);let m=gfx_mesh4_create([[-1,-1,0,0],[1,-1,0,0],[0,1,0,0]],[[0,1,2,200,100,60]]);
        let instances=[[[1,1,1,1],[0,0,0,0,0,0],[100,0,0,0]],[[1,1,1,1],[0,0,0,0,0,0],[0,0,0,0]]];
        let draw=gfx_mesh4_draw_batch;draw(c,m,instances,4);println(gfx_get_pixel(c,40,40));gfx_mesh4_close(m);gfx_close(c);
    )RVN");
}

TEST(NativeCompilerTest, LitRetainedInstanceBatchesMatchInterpreter){
    assert_native_match(R"RVN(
        let c=gfx_canvas(80,80);let v=[[-1,-1,0],[1,-1,0],[0,1,0]];let m=gfx_mesh3_create(v,[[0,1,2,200,100,60]]);
        let i=[[[1,1,1],[0,0,0],[0,0,0]]];let draw=gfx_mesh3_draw_batch_lit;draw(c,m,i,[0,0,-1],0.25);println(gfx_get_pixel(c,40,40));
        let t=gfx_canvas(2,2);gfx_clear(t,90,150,220);let mt=gfx_mesh_tex3_create(v,[[0,0],[1,0],[0.5,1]],[[0,1,2,0,1,2,255,255,255]]);
        gfx_clear(c,0,0,0);gfx_mesh_tex3_draw_batch_lit(c,t,mt,i,[0,0,1],1);println(gfx_get_pixel(c,40,40));
        let m4=gfx_mesh4_create([[-1,-1,0,0],[1,-1,0,0],[0,1,0,0]],[[0,1,2,200,100,60]]);
        let i4=[[[1,1,1,1],[0,0,0,0,0,0],[0,0,0,0]]];gfx_clear(c,0,0,0);gfx_mesh4_draw_batch_lit(c,m4,i4,4,[0,0,-1],0.25);println(gfx_get_pixel(c,40,40));
        gfx_mesh3_close(m);gfx_mesh3_close(mt);gfx_mesh4_close(m4);gfx_close(t);gfx_close(c);
    )RVN");
}

TEST(NativeCompilerTest, SpinBoxWidgetIntegerStepsMatchInterpreter){
    assert_native_match(R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,0]);let n=gfx_ui_add(t,0,["leaf",0,56,0,0,0]);gfx_ui_widget(t,n,["spinbox","Lives",true,false]);gfx_ui_set_number(t,n,10);gfx_ui_layout(t,160,80);
        gfx_ui_set_focus(t,n,false);let e=gfx_ui_dispatch_events(t,{"mouse_x":0,"mouse_y":0,"ui_events":[[4,0,0,""],[30,0,0,""],[3,0,0,""]]});println(gfx_ui_number(t,n),len(e.changes));gfx_ui_close(t);
    )RVN");
}

TEST(NativeCompilerTest, RetainedWireframesMatchInterpreter){
    assert_native_match(R"RVN(
        let c=gfx_canvas(80,80);let m=gfx_mesh3_create([[-1,-1,0],[1,-1,0],[0,1,0]],[[0,1,2,200,100,60]]);
        gfx_mesh3_draw_wireframe(c,m,[1,1,1],[0,0,0],[0,0,0],170,120,80);println(gfx_get_pixel(c,40,40),gfx_get_pixel(c,40,53));
        let m4=gfx_mesh4_create([[-1,-1,0,0],[1,-1,0,0],[0,1,0,0]],[[0,1,2,200,100,60]]);
        let i4=[[[1,1,1,1],[0,0,0,0,0,0],[0,0,0,0]]];gfx_clear(c,0,0,0);let draw=gfx_mesh4_draw_batch_wireframe;draw(c,m4,i4,4,170,120,80);println(gfx_get_pixel(c,40,40),gfx_get_pixel(c,40,53));gfx_mesh3_close(m);gfx_mesh4_close(m4);gfx_close(c);
    )RVN");
}

TEST(NativeCompilerTest, RetainedInstancePickingMatchesInterpreter){
    assert_native_match(R"RVN(
        let c=gfx_canvas(80,80);let m=gfx_mesh3_create([[-1,-1,0],[1,-1,0],[0,1,0]],[[0,1,2,200,100,60]]);
        let i=[[[1,1,1],[0,0,0],[0,0,1]],[[1,1,1],[0,0,0],[0,0,-1]],[[1,1,1],[0,0,0],[0,0,-1]]];
        let pick=gfx_mesh3_pick_batch;let hit=pick(c,m,[40,40],i);println(hit.instance,hit.face,hit.depth>0,len(hit.position),hit.uv==nil);println(pick(c,m,[-1,0],i)==nil);gfx_mesh3_close(m);gfx_close(c);
    )RVN");
}


TEST(NativeCompilerTest, SwitchWidgetStateMatchesInterpreter){
    assert_native_match(R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,4]);let a=gfx_ui_add(t,0,["leaf",0,34,0,0,0]);let b=gfx_ui_add(t,0,["leaf",0,34,0,0,0]);
        gfx_ui_widget(t,a,["switch","Sound",true,false]);gfx_ui_widget(t,b,["switch","Other",false,true]);gfx_ui_layout(t,120,80);
        gfx_ui_set_focus(t,a,false);let e=gfx_ui_dispatch_events(t,{"mouse_x":0,"mouse_y":0,"ui_events":[[10,0,0,""],[10,0,0,""]]});println(len(e.activations),e.activations[0][1],e.activations[1][1],gfx_ui_checked(t,b));gfx_ui_close(t);
    )RVN");
}

TEST(NativeCompilerTest, CheckedBatchStateMatchesInterpreter){
    assert_native_match(R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,2]);let a=gfx_ui_add(t,0,["leaf",0,20,0,0,0]);let b=gfx_ui_add(t,0,["leaf",0,20,0,0,0]);let c=gfx_ui_add(t,0,["leaf",0,20,0,0,0]);
        gfx_ui_widget(t,a,["switch","A",true,false]);gfx_ui_widget(t,b,["radio","B",true,true]);gfx_ui_widget(t,c,["radio","C",true,false]);
        let set=gfx_ui_set_checks;println(set(t,[[a,true],[c,true],[a,false],[c,true]]));
        println(gfx_ui_checked(t,a),gfx_ui_checked(t,b),gfx_ui_checked(t,c));gfx_ui_close(t);
    )RVN");
}

TEST(NativeCompilerTest, FailingHostCompilerAndSourceOutputPreserveFiles){
    raven::platform::TemporaryDirectory temp;ASSERT_FALSE(temp.path().empty());
    const auto source=temp.path()/"entry.rvn";
    const auto output=temp.path()/"existing.exe";
    {std::ofstream f(source);f<<"println(42);";}
    {std::ofstream f(output);f<<"previous";}
    const auto contents=[](const fs::path& p){std::ifstream in(p,std::ios::binary);return std::string(std::istreambuf_iterator<char>(in),{});};
    NativeCompilerOptions emit;emit.emit_c=true;emit.c_output_path=source.string();
    EXPECT_FALSE(NativeCompiler::compile_to_file(source.string(),output.string(),emit));
    EXPECT_EQ(contents(source),"println(42);");EXPECT_EQ(contents(output),"previous");
    NativeCompilerOptions invalid;invalid.host_compiler=(temp.path()/"nonexistent compiler").string();
    EXPECT_FALSE(NativeCompiler::compile_to_file(source.string(),output.string(),invalid));EXPECT_EQ(contents(output),"previous");
#ifndef _WIN32
    if(fs::exists("/bin/true")){
        invalid.host_compiler="/bin/true";
        EXPECT_FALSE(NativeCompiler::compile_to_file(source.string(),output.string(),invalid));EXPECT_EQ(contents(output),"previous");
    }
#endif
}

TEST(NativeCompilerTest, SpriteLayersMatchInterpreter){
    assert_native_match(R"RVN(
        let a=gfx_canvas(1,1);let b=gfx_canvas(1,1);let c=gfx_canvas(2,1);
        gfx_clear_rgba(a,255,0,0,128);gfx_clear_rgba(b,0,0,255,128);gfx_clear_rgba(c,0,0,0,0);
        let draw=gfx_blit_sprite_layers;draw(c,[[a,0,0,1,1,0,0,2,1,255],[b,0,0,1,1,1,0,1,1,255,true,false]]);
        println(gfx_get_pixel_rgba(c,0,0),gfx_get_pixel_rgba(c,1,0));gfx_close(a);gfx_close(b);gfx_close(c);
    )RVN");
}

TEST(NativeCompilerTest, SparseWidgetStyleMatchesInterpreter){
    assert_native_match(R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,0]);let a=gfx_ui_add(t,0,["leaf",0,24,0,0,0]);
        gfx_ui_widget(t,a,["button","",true,false]);gfx_ui_layout(t,80,24);
        let style=gfx_ui_style;println(style(t,a,[[20,30,40],nil,nil,nil,[210,220,230],nil]),gfx_ui_stats(t).styled_widgets);
        let c=gfx_canvas(80,24);gfx_ui_render(t,c,true);println(gfx_get_pixel(c,60,20));
        println(style(t,a,nil),gfx_ui_stats(t).styled_widgets,gfx_ui_stats(t).style_capacity_bytes);gfx_close(c);gfx_ui_close(t);
    )RVN");
}

TEST(NativeCompilerTest, BoundedAssetReadMatchesInterpreter){
    raven::platform::TemporaryDirectory temp;
    ASSERT_FALSE(temp.path().empty());
    const std::string raw("abc\0xyz",7);
    {std::ofstream f(temp.path()/"bytes.bin",std::ios::binary);f.write(raw.data(),raw.size());}
    const auto root="\""+temp.path().generic_string()+"\"";
    const auto source="let load=read_asset; let value=load("+root+",\"bytes.bin\",7);"
        "println(len(value),char_code(value[3]));"
        "println(load("+root+",\"bytes.bin\",6)==nil,load("+root+",\"missing.bin\",7)==nil);";
    const auto expected=run_with_interpreter(source);
    ASSERT_EQ(expected,"7 0\ntrue true\n");
    EXPECT_EQ(run_with_native_compiler(source),expected);
}

TEST(NativeCompilerTest, RetainedLabelAndEnabledBatchesMatchInterpreter){
    assert_native_match(R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,0]);let a=gfx_ui_add(t,0,["leaf",0,30,0,0,0]);let b=gfx_ui_add(t,0,["leaf",0,30,0,0,0]);
        gfx_ui_widget(t,a,["switch","Old",true,true]);gfx_ui_widget(t,b,["slider","Old",true,false]);
        gfx_ui_set_number(t,b,590);gfx_ui_layout(t,200,60);gfx_ui_set_focus(t,a,false);
        let labels=gfx_ui_set_labels;let enabled=gfx_ui_set_enabled_many;
        println(labels(t,[[a,"New"],[b,"Level"],[a,"Ready"]]),gfx_ui_set_label(t,a,"Ready"));
        println(enabled(t,[[a,false],[a,true],[b,false]]),gfx_ui_checked(t,a),gfx_ui_number(t,b),gfx_ui_focused(t),gfx_ui_enabled(t,b));gfx_ui_close(t);
    )RVN");
}

TEST(NativeCompilerTest, SharedSplitJoinAndSearchPreserveBinaryAndNestedValues){
    assert_native_match(R"RVN(
        let data="a"+char(0)+"b::c::";let words=split(data,"::");
        let glue=join;println(len(words),len(glue(words,"::")),glue(words,"::")==data);
        let mixed=[["x"],"x",17];println(contains(mixed,["x"]),index_of(mixed,["x"]),index_of(mixed,"x"));
        println(contains({name:"ray"},"name"),contains({name:"ray"},17));
        let cyc=[];push(cyc,cyc);println(contains(cyc,cyc),index_of(cyc,cyc),join(cyc,"|"));
    )RVN");
}

TEST(NativeCompilerTest, ResponsiveLayoutTransactionMatchesInterpreter){
    assert_native_match(R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,0]);let a=gfx_ui_add(t,0,["leaf",0,20,1,0,0]);let b=gfx_ui_add(t,0,["leaf",0,20,1,0,0]);
        gfx_ui_widget(t,a,["switch","Keep",true,true]);gfx_ui_widget(t,b,["button","Hide",true,false]);gfx_ui_layout(t,100,60);
        let update=gfx_ui_set_layouts;println(update(t,[[0,["row",0,0,0,0,0],nil],[b,nil,false],[a,nil,true]]));
        gfx_ui_layout(t,100,60);println(gfx_ui_rect(t,a),gfx_ui_shown(t,b),gfx_ui_checked(t,a));
        println(update(t,[[b,nil,false]]),gfx_ui_layout(t,100,60));gfx_ui_close(t);
    )RVN");
}

TEST(NativeCompilerTest, RetainedTileMapMatchesInterpreter){
    assert_native_match(R"RVN(
        let a=gfx_canvas(2,1);gfx_pixel(a,0,0,220,40,50);gfx_pixel(a,1,0,40,210,90);
        let c=gfx_canvas(4,4);let m=gfx_tilemap_create(a,1,1,2,2,[0,1,-1,0]);
        let draw=gfx_tilemap_draw;println(draw(c,m,0,0,2,2,255),gfx_get_pixel(c,3,0),gfx_tilemap_stats(m).storage_bytes);
        println(gfx_tilemap_update(m,[[0,0,1],[0,0,0],[0,1,1]]),gfx_tilemap_at(m,0,1));
        println(draw(c,m,-2,0,2,2,255),gfx_get_pixel(c,0,0));
        gfx_tilemap_close(m);gfx_close(c);gfx_close(a);
    )RVN");
}

TEST(NativeCompilerTest, SharedLinearTextAndByteBuiltinsMatchInterpreter){
    assert_native_match(R"RVN(
        let data="a"+char(0)+char(255);let bytes=string_to_bytes(data);
        println(bytes,string_from_bytes(bytes)==data,bytes_append_text(bytes,data),len(string_from_bytes(bytes)));
        let repeat=text_repeat;println(len(repeat(data,7)),repeat(data,2)==data+data);
        println(pad_left("ab",5,"x"),pad_right("ab",5,"y"),str_reverse("Raven"));
        println(str_repeat("ab",3),text_reverse(data)==char(255)+char(0)+"a");
    )RVN");
}

TEST(NativeCompilerTest, SharedCollectionAggregatesPreserveLegacyDisplayAndFlatten){
    assert_native_match(R"RVN(
        let a=[1,"1",2,2,"x"];println(unique(a),arr_contains(a,"2"),sum(a));
        let b=[[1,2],3,[4]];println(flatten(b));println(arr_min([2,7,-3]),arr_max([2,7,-3]),arr_min([])==nil);
        let cyc=[];push(cyc,cyc);println(len(flatten(cyc)),len(unique(cyc)),arr_contains(cyc,cyc));
    )RVN");
}

TEST(NativeCompilerTest, SharedTextSearchAndPatternPaddingMatchInterpreter){
    assert_native_match(R"RVN(
        println(str_count("aaaa","aa"),text_count_occurrences("aaaa","aa",true),str_count("",""),has_prefix("abc","ab"),has_suffix("abc","bc"));
        println(text_pad_pattern("x",4,"ab",true),text_pad_pattern("x",4,"ab",false),text_pad_pattern("x",4,"",true));
        let data="a"+char(0)+"b";println(has_prefix(data,"a"+char(0)),has_suffix(data,char(0)+"b"),text_count_occurrences(data,char(0),false));
    )RVN");
}

TEST(NativeCompilerTest, TileMapBroadphaseMatchesInterpreter){
    assert_native_match(R"RVN(
        let a=gfx_canvas(2,1);let m=gfx_tilemap_create(a,1,1,3,2,[0,1,-1,-1,0,1]);
        let query=gfx_tilemap_query;
        println(query(m,[9,4,8,8],[4,0],[5,4]));
        println(query(m,[0,0,0,10],[4,0],[5,4]));
        gfx_tilemap_close(m);gfx_close(a);
    )RVN");
}

TEST(NativeCompilerTest, RetainedAnimationClipsMatchInterpreter){
    assert_native_match(R"RVN(
        let a=gfx_canvas(3,1);gfx_pixel(a,0,0,200,30,40);gfx_pixel(a,1,0,20,200,50);gfx_pixel(a,2,0,40,50,210);
        let m=gfx_animation_create(a,[[0,0,1,1,10],[1,0,1,1,20],[2,0,1,1,30]]);
        let sample=gfx_animation_sample;println(sample(m,60,"pingpong"),sample(m,60,"once"));
        let c=gfx_canvas(3,3);println(gfx_animation_draw_batch(c,[[m,30,"loop",0,0,3,3,255]]),gfx_get_pixel(c,1,1));
        gfx_animation_close(m);gfx_close(c);gfx_close(a);
    )RVN");
}

TEST(NativeCompilerTest, SharedByteAppendAndOffsetSearchMatchInterpreter){
    assert_native_match(R"RVN(
        let a=[];println(bytes_append_byte(a,0),bytes_append_byte(a,255),bytes_append_text(a,"x"));
        let raw=string_from_bytes(a);println(len(raw),char_code(raw[0]),char_code(raw[1]));
        let find=text_index_from;println(find(raw,char(255),1),find(raw,"x",0),find(raw,"",3),find(raw,"",4));
    )RVN");
}

TEST(NativeCompilerTest, Camera2ProjectInverseBatchMatchesInterpreter){
    assert_native_match(R"RVN(
        let c=gfx_canvas(240,160);gfx_camera2(c,[100,50],2,90);
        println(gfx_project2(c,[80,30]),gfx_unproject2(c,[160,40]));
        let project=gfx_project2_batch;println(project(c,[[100,50],[80,30]]),gfx_unproject2_batch(c,[[120,80],[160,40]]));gfx_close(c);
    )RVN");
}

TEST(NativeCompilerTest, WorldSpritesMatchInterpreter){
    assert_native_match(R"RVN(
        let c=gfx_canvas(100,80);gfx_camera2(c,[0,0],2,90);let a=gfx_canvas(1,1);gfx_clear(a,200,100,50);
        let draw=gfx_blit_world_sprites;
        println(draw(c,a,[[0,0,1,1,0,0,4,3,0,255],[0,0,1,1,1000,1000,4,3,0,255]]),gfx_get_pixel(c,50,40));
        gfx_close(a);gfx_close(c);
    )RVN");
}

TEST(NativeCompilerTest, WorldTileMapPixelCenterMatchesInterpreter){
    assert_native_match(R"RVN(
        let a=gfx_canvas(2,1);gfx_pixel(a,0,0,220,50,90);gfx_pixel(a,1,0,20,190,150);
        let m=gfx_tilemap_create(a,1,1,2,2,[0,1,-1,0]);let c=gfx_canvas(20,20);gfx_camera2(c,[10,10],1,0);
        let draw=gfx_tilemap_draw_world;println(draw(c,m,0,0,10,10,255),gfx_get_pixel(c,5,5),gfx_get_pixel(c,15,5));
        gfx_tilemap_close(m);gfx_close(c);gfx_close(a);
    )RVN");
}

TEST(NativeCompilerTest, Camera2AnchoredAdjustAndPanMatchInterpreter){
    assert_native_match(R"RVN(
        let c=gfx_canvas(240,160);gfx_camera2(c,[100,50],2,90);
        let anchor=[160,40];let world=gfx_unproject2(c,anchor);let adjust=gfx_camera2_adjust_at;adjust(c,anchor,4,180);
        println(gfx_camera2_get(c),gfx_project2(c,world));gfx_camera2_pan(c,[15,-10]);println(gfx_project2(c,world));gfx_close(c);
    )RVN");
}

TEST(NativeCompilerTest, FirstSweepBatchMatchesInterpreter){
    assert_native_match(R"RVN(
        let sweep=phys_sweep_aabb_first;let h=sweep([0,0],[1,1],[10,0],[[[8,0],[9,1]],[[6,0],[7,1]],[[6,0],[8,1]]]);
        println(h.index,h.time,h.normal,h.started_overlapping);println(sweep([0,0],[1,1],[10,0],[]));
        let h4=sweep([0,0,0,0],[1,1,1,1],[0,0,0,10],[[[0,0,0,6],[1,1,1,7]]]);println(h4.index,h4.time,h4.normal);
    )RVN");
}


TEST(NativeCompilerTest, StableUniqueUsesTypedAndStructuralEquality){
    assert_native_match(R"RVN(
    let a=[];push(a,a);let b=[];push(b,b);
    let result=arr_unique([1,"1",true,"true",nil,"nil",-0,0,1,"1",[1],[1],{"x":1,"y":2},{"y":2,"x":1},a,b]);
    println(len(result),type(result[0]),type(result[1]),type(result[2]),type(result[4]),type(result[7]),type(result[8]),type(result[9]));
    let errors=0;try{arr_unique("bad");}catch(e){errors+=1;}println(errors);
    )RVN");
}

TEST(NativeCompilerTest, RendererDiagnosticsHeadlessMatchInterpreter){
    assert_native_match(R"RVN(
        let c=gfx_canvas(32,24);let info=gfx_renderer_info(c);println(info.window,info.available,info.name,info.software,info.accelerated,info.vsync);gfx_close(c);
    )RVN");
}

TEST(NativeCompilerTest, DamageUploadStatMatchesInterpreter){
    assert_native_match(R"RVN(
        let c=gfx_canvas(32,24);let s=gfx_present_stats(c);println(s.last_upload_pixels,s.last_upload_rectangles);gfx_close(c);
    )RVN");
}

TEST(NativeCompilerTest, OptInMultiDamageUiMatchesInterpreter){
    assert_native_match(R"RVN(
        let c=gfx_canvas(100,120);let t=gfx_ui_create(["column",0,0,0,0,0]);let nodes=[];let i=0;
        while i<6 {let n=gfx_ui_add(t,0,["leaf",0,20,0,0,0]);gfx_ui_widget(t,n,["button","start",true,false]);push(nodes,n);i+=1;}
        gfx_ui_layout(t,100,120);gfx_ui_damage(t,true);gfx_ui_multi_damage(t,true);gfx_ui_render(t,c,false);
        gfx_ui_set_label(t,nodes[0],"first");gfx_ui_set_label(t,nodes[5],"last");gfx_ui_render(t,c,false);
        println(gfx_ui_stats(t).last_paint_pixels);gfx_ui_close(t);gfx_close(c);
    )RVN");
}

TEST(NativeCompilerTest, AccessibilitySnapshotHeadlessMatchesInterpreter){
    assert_native_match(R"RVN(
        let t=gfx_ui_create(["column",0,0,0,0,0]);let f=gfx_ui_add(t,0,["leaf",0,20,0,0,0]);gfx_ui_widget(t,f,["text","value",true,false]);gfx_ui_placeholder(t,f,"Hint");gfx_ui_layout(t,100,20);
        let a=gfx_ui_accessibility(t,false);let b=gfx_ui_accessibility(t,true);println(a[0].role,a[0].label,a[0].text_value,b[0].text_value);gfx_ui_close(t);
    )RVN");
}

TEST(NativeCompilerTest, SharedByteChecksumsMatchInterpreter){
    assert_native_match(R"RVN(
        let data=string_from_bytes(range(0,256));println(crc32_ieee(""),adler32_bytes(""),crc32_ieee("123456789"),adler32_bytes("123456789"));
        println(crc32_ieee(data),adler32_bytes(data));let fast=crc32_ieee;println(fast(char(0)+char(255)));
    )RVN");
}

TEST(NativeCompilerTest, SharedOptionalGzipByteRoundTripMatchesInterpreter){
    assert_native_match(R"RVN(
        if gzip_available(){let raw=char(0)+char(255)+"Raven";let z=gzip_compress_bytes(raw,6);println(len(z),gzip_decompress_bytes(z,len(raw))==raw);}else{println("unavailable");}
    )RVN");
}

TEST(NativeCompilerTest, SharedAtomicWriteReportsInvalidDestinationMatchInterpreter){
    assert_native_match(R"RVN(println(write_file_atomic("", "data"));)RVN");
}

TEST(NativeCompilerTest, SharedBoundedReadInvalidPathMatchesInterpreter){
    assert_native_match(R"RVN(println(read_file_bounded("",0)==nil);)RVN");
}

TEST(NativeCompilerTest, SharedSortedByStableKeysAndMutationMatchInterpreter){
    assert_native_match(R"RVN(
        let a=[{id:"a",k:2},{id:"b",k:1},{id:"c",k:2}];let calls=0;
        let b=arr_sorted_by(a,fn(x){calls+=1;return x.k;},false);
        println(map(b,fn(x){return x.id;}),calls,a[0].id);
        let c=[3,1,2];let n=0;println(arr_sorted_by(c,fn(x){n+=1;if n==1{push(c,9);gc_collect();}return x;},true),c,n);
    )RVN");
}

TEST(NativeCompilerTest, SharedWordAndUniversalLineScannersMatchInterpreter){
    assert_native_match(R"RVN(
        println(text_split_words(" a\tb\nc "),text_split_lines("a\r\nb\rc\n"));
        let raw="a"+char(0)+char(255);println(text_split_words(raw)[0]==raw,text_split_lines(raw)[0]==raw);
    )RVN");
}

TEST(NativeCompilerTest, SharedZipAndFlattenMatchInterpreter){
    const std::string source=R"RVN(
      let n=[2];let a=[1,n,3];let b=arr_zip(a,a);
      b[0][0]=4;push(n,5);println(a,b,arr_flatten_one([1,[2,[3]]]));
      println(arr_zip([],a));
    )RVN";
    assert_native_match(source);
}

TEST(NativeCompilerTest, SharedChunkSnapshotMatchesInterpreter){
    assert_native_match(R"RVN(
      let n=[2];let a=[1,n,nil,4,5];let c=arr_chunk(a,2);c[0][0]=9;push(n,6);
      println(a,c,arr_chunk([],1),arr_chunk(a,9007199254740991));
    )RVN");
}

TEST(NativeCompilerTest, SharedPowerHypotAndFactorialMatchInterpreter){
    assert_native_match(R"RVN(
      println(pow(2,-3),math_pow(9,0.5),hypot(3,4),math_factorial(6));
      let a=math_hypot(1e300,1e300)/1e300;let b=math_hypot(1e-300,1e-300)/1e-300;
      println(a>1.414 && a<1.415,b>1.414 && b<1.415,math_factorial(170)>1e306);
    )RVN");
}

TEST(NativeCompilerTest, SharedScaledStatisticsMatchInterpreter){
    assert_native_match(R"RVN(
      println(math_mean([1e308,1e308])==1e308,math_stddev([1e308,-1e308])==1e308);
      let s=math_statistics([2,4,4,4,5,5,7,9]);
      println(abs(s[0]-5)<1e-12,abs(s[1]-4)<1e-12,abs(s[2]-2)<1e-12,math_statistics([]));
    )RVN");
}

TEST(NativeCompilerTest, SharedInterpolationExtremeAndReverseMatchInterpreter){
    assert_native_match(R"RVN(
      println(math_lerp(-1e308,1e308,0.5),math_inverse_lerp(-1e308,1e308,0),math_smoothstep(10,0,-1));
      println(math_inverse_lerp(-1e308,0,1e308),math_lerp(10,20,0.25));
    )RVN");
}

TEST(NativeCompilerTest, SharedQuantilesMatchInterpreter){
    assert_native_match(R"RVN(
      let a=[40,0,20,10,30];println(math_quantiles(a,[1,0.25,0,0.5]),a);
      println(math_quantiles([-1e308,1e308],[0.5]),math_quantiles([],[0,1]));
    )RVN");
}

TEST(NativeCompilerTest, SharedUtf8ScalarValuesMatchInterpreter){
    assert_native_match(R"RVN(
      let s="שלום😀"+char(0);let a=utf8_codepoints(s);println(a,utf8_length(s),utf8_from_codepoints(a)==s);
      println(utf8_reverse(s)==char(0)+"😀םולש",utf8_is_valid(char(255)),utf8_codepoint("😀"));
    )RVN");
}

TEST(NativeCompilerTest, SharedUnicodeCategoriesMatchInterpreter){
    assert_native_match(R"RVN(
      println(utf8_is_alpha("ש"),utf8_is_digit("٣"),utf8_is_upper("Ω"),utf8_is_lower("ω"));
      println(utf8_is_space(utf8_from_codepoint(160)),utf8_is_alpha("😀"),utf8_is_alpha(char(255)));
    )RVN");
}

TEST(NativeCompilerTest, SharedUnicodeDefaultCasingMatchInterpreter){
    assert_native_match(R"RVN(
      println(utf8_to_upper("straße éω"),utf8_to_lower("ΟΣ ΟΣΑ Σ"));
      println(utf8_to_lower("İ")==("i"+utf8_from_codepoint(775)),utf8_to_upper("שלום😀"+char(0))=="שלום😀"+char(0));
    )RVN");
}

TEST(NativeCompilerTest, SharedUnicodeNormalizationMatchesInterpreter){
    assert_native_match(R"RVN(
      println(utf8_nfc("e"+utf8_from_codepoint(769)),utf8_nfd("é")=="e"+utf8_from_codepoint(769));
      println(utf8_nfc(utf8_nfd("각")),utf8_length(utf8_nfd("각")));
    )RVN");
}

TEST(NativeCompilerTest, SharedUnicodeCompatibilityAndCasefoldMatchInterpreter){
    assert_native_match(R"RVN(
      println(utf8_nfkc("ＡＢ①ﬁ"),utf8_casefold("Straße"),utf8_casefold("ΟΣ"));
      println(utf8_nfkd("é①")=="e"+utf8_from_codepoint(769)+"1");
    )RVN");
}

TEST(NativeCompilerTest, SharedUnicodeGraphemeOperationsMatchInterpreter){
    assert_native_match(R"RVN(
      let a="שָ";let b="👩‍👩‍👧‍👦";let c="🇮🇱";let s=a+b+c;
      println(utf8_grapheme_count(s),utf8_graphemes(s)==[a,b,c],utf8_grapheme_reverse(s)==c+b+a);
    )RVN");
}

TEST(NativeCompilerTest, SharedUnicodeGraphemeSliceMatchesInterpreter){
    assert_native_match(R"RVN(
      let a="שָ";let b="👩‍👩‍👧‍👦";let c="🇮🇱";let s=a+b+c;
      println(utf8_grapheme_slice(s,1,2)==b,utf8_grapheme_slice(s,2,9007199254740991)==c,utf8_grapheme_slice(s,2,1)=="");
    )RVN");
}

TEST(NativeCompilerTest, SharedDenseMatrixMultiplyMatchesInterpreter){
    assert_native_match(R"RVN(
      let a=[1,2,3,4,5,6];let b=[7,8,9,10,11,12];let m=[1,2,3,4];
      println(math_matmul(a,2,3,b,2),math_matmul(m,2,2,m,2));
    )RVN");
}

TEST(NativeCompilerTest, SharedMatrixTransposeAndIdentityMatchInterpreter){
    assert_native_match(R"RVN(
      let a=[1,2,3,4,5,6];let t=math_matrix_transpose(a,2,3);let id=math_matrix_identity(3);
      println(t,math_matrix_transpose(t,3,2)==a,math_matmul(a,2,3,id,3)==a);
    )RVN");
}

TEST(NativeCompilerTest, SharedVectorNormAndNormalizeMatchInterpreter){
    assert_native_match(R"RVN(
      let a=[3,4];let huge=math_vector_normalize([1.7e308,1.7e308]);
      println(math_vector_norm(a),math_vector_normalize(a),abs(math_vector_norm(huge)-1)<1e-12);
    )RVN");
}

TEST(NativeCompilerTest, SharedAssertBindingAndShadowing){
    assert_native_match(R"RVN(
      println(assert(true,"true"));let errors=0;
      try{assert(false,"expected failure");}catch(e){errors+=1;}
      try{assert(nil,"nil is false");}catch(e){errors+=1;}
      fn custom(x,y){return x+y;}
      fn with_assert(assert){return assert(3,4);}
      println(errors,with_assert(custom));
    )RVN");
    EXPECT_THROW(run_with_interpreter("assert(false, \"uncaught\");"),RuntimeError);
    EXPECT_NE(run_with_native_compiler("assert(false, \"uncaught\");").find("ERROR: process exited"),std::string::npos);
}

TEST(NativeCompilerTest, UndefinedNativeNamesFailAtRuntimeWithCorrectEvaluationOrder){
    assert_native_match(R"RVN(
      let count=0;fn side(){count+=1;return 7;}
      fn no(){return false;}
      if no(){println(never_defined);}
      let errors=0;
      try{println(missing_read);}catch(e){errors+=1;}
      try{missing_write=side();}catch(e){errors+=1;}
      try{let x=move missing_move;}catch(e){errors+=1;}
      println(errors,count);
    )RVN");
    EXPECT_THROW(run_with_interpreter("println(never_defined);"),RuntimeError);
    EXPECT_NE(run_with_native_compiler("println(never_defined);").find("ERROR: process exited"),std::string::npos);
}

TEST(NativeCompilerTest, NativeImportReportsSupportedBuildRouteWithoutHostCompilation){
    Lexer lexer("import \"stdlib/math\";");
    Parser parser(lexer.tokenize());auto statements=parser.parse();ASSERT_FALSE(parser.has_error());
    try{
        (void)NativeCompiler::compile_to_c(statements,"import_probe");
        FAIL()<<"Expected Raven-level unsupported import diagnostic";
    }catch(const std::runtime_error& e){
        std::string message=e.what();
        EXPECT_NE(message.find("Module imports require the interpreter: stdlib/math"),std::string::npos);
        EXPECT_NE(message.find("raven build"),std::string::npos);
    }
}

TEST(NativeCompilerTest, NativeTopLevelDeclarationImportsPreserveOrderAndCycles){
    raven::platform::TemporaryDirectory temp;ASSERT_FALSE(temp.path().empty());
    const auto root=temp.path();
    {std::ofstream f(root/"main.rvn");f<<"import \"a\"; import \"b\"; println(twice(base), answer());\n";}
    {std::ofstream f(root/"a.rvn");f<<"import \"b\"; let base=7; fn answer(){return twice(base)+1;}\n";}
    {std::ofstream f(root/"b.rvn");f<<"import \"a\"; fn twice(x){return x*2;}\n";}
#ifdef _WIN32
    const auto output=root/"native.exe";
#else
    const auto output=root/"native";
#endif
    NativeCompilerOptions opts;opts.optimize=true;
    ASSERT_TRUE(NativeCompiler::compile_to_file((root/"main.rvn").string(),output.string(),opts));
    EXPECT_EQ(execute_binary(output),"14 15\n");
}
TEST(NativeCompilerTest, NativeModuleInitializersRejectUnsupportedSideEffects){
    raven::platform::TemporaryDirectory temp;ASSERT_FALSE(temp.path().empty());
    const auto root=temp.path();
    {std::ofstream f(root/"main.rvn");f<<"import \"side\"; println(1);\n";}
    {std::ofstream f(root/"side.rvn");f<<"println(9);\n";}
    NativeCompilerOptions opts;opts.emit_c=true;
    const auto output=root/"native.cpp";
    EXPECT_FALSE(NativeCompiler::compile_to_file((root/"main.rvn").string(),output.string(),opts));
    EXPECT_FALSE(fs::exists(output));
}

TEST(NativeCompilerTest, NativeNestedModuleImportRequiresInterpreter){
    raven::platform::TemporaryDirectory temp;ASSERT_FALSE(temp.path().empty());
    const auto root=temp.path();
    {std::ofstream f(root/"main.rvn");f<<"fn load(){import \"data\";} load();\n";}
    {std::ofstream f(root/"data.rvn");f<<"let value=1;\n";}
    NativeCompilerOptions opts;opts.emit_c=true;
    const auto output=root/"native.cpp";
    EXPECT_FALSE(NativeCompiler::compile_to_file((root/"main.rvn").string(),output.string(),opts));
    EXPECT_FALSE(fs::exists(output));
}

TEST(NativeCompilerTest, NativeModuleLiteralCollectionsRetainIdentityAndMutation){
    raven::platform::TemporaryDirectory temp;ASSERT_FALSE(temp.path().empty());
    const auto root=temp.path();
    {std::ofstream f(root/"main.rvn");f<<"import \"data\"; import \"data\"; println(first(), update(), first());\n";}
    {std::ofstream f(root/"data.rvn");f<<"let table={\"items\":[3,-2,{\"name\":\"Raven\"}]}; fn first(){return table.items[0];} fn update(){table.items[0]=9;return table.items[2].name;}\n";}
#ifdef _WIN32
    const auto output=root/"native.exe";
#else
    const auto output=root/"native";
#endif
    NativeCompilerOptions opts;opts.optimize=true;
    ASSERT_TRUE(NativeCompiler::compile_to_file((root/"main.rvn").string(),output.string(),opts));
    EXPECT_EQ(execute_binary(output),"3 Raven 9\n");
}
TEST(NativeCompilerTest, NativeModuleRejectsCallsInsideLiteralCollections){
    raven::platform::TemporaryDirectory temp;ASSERT_FALSE(temp.path().empty());
    const auto root=temp.path();
    {std::ofstream f(root/"main.rvn");f<<"import \"data\"; println(1);\n";}
    {std::ofstream f(root/"data.rvn");f<<"fn side(){return 7;} let table={\"items\":[side()]};\n";}
    NativeCompilerOptions opts;opts.emit_c=true;
    const auto output=root/"native.cpp";
    EXPECT_FALSE(NativeCompiler::compile_to_file((root/"main.rvn").string(),output.string(),opts));
    EXPECT_FALSE(fs::exists(output));
}

TEST(NativeCompilerTest, TypedThrowPayloadAndUnwindGcMatchInterpreter){
    assert_native_match(R"RVN(
fn fail(v){throw v;}
let a=[1,2];let error_map={"code":17,"data":a};
try{fail(error_map);}catch(err){err.data[0]=9;println(type(err),err.code,a[0]);}
try{throw false;}catch(err){println(type(err),err);}
try{throw nil;}catch(err){println(type(err),err);}
try{throw 42;}catch(err){println(type(err),err);}
try{try{throw [5,6];}catch(err){throw err;}}catch(err){println(type(err),len(err),err[1]);}
try{map([1,2],fn(v){throw {"item":v};});}catch(err){println(type(err),err.item);}
fn cycle(){let v=[];push(v,v);return v;}
fn cleanup_throw(){using r={close:fn(){gc_collect();}}{throw cycle();}}
try{cleanup_throw();}catch(err){gc_collect();println(type(err),len(err),len(err[0]));err[0]=nil;}
try{let x=1/0;}catch(err){println(type(err),err);}
try{throw fn(){return 7;};}catch(err){gc_collect();println(type(err),err());}

    )RVN");
}

TEST(NativeCompilerTest, NativeUserExceptionRootsOnlyItsLifetime){
    std::weak_ptr<std::vector<Value>> weak;
    std::exception_ptr retained;
    try{
        Value cyclic(std::make_shared<std::vector<Value>>());
        cyclic.as_array()->push_back(cyclic);
        weak=cyclic.as_array();
        throw rt::NativeThrownValue(std::move(cyclic));
    }catch(const std::exception& error){
        retained=std::current_exception();
        gc::GCRegistry::instance().collect();
        ASSERT_EQ(rt::native_exception_value(error).as_array()->size(),1u);
    }
    gc::GCRegistry::instance().collect();
    ASSERT_FALSE(weak.expired());
    ASSERT_EQ(weak.lock()->size(),1u);
    retained=nullptr;
    gc::GCRegistry::instance().collect();
    EXPECT_TRUE(weak.expired());
}

TEST(NativeCompilerTest, NativeUsingPreservesResourceOwnershipControlFlowAndPrimaryError){
    assert_native_match(R"RVN(
let log=[];
fn res(name,fail=false){return {close:fn(){push(log,name);gc_collect();if fail{throw name;}}};}
fn early(){using r=res("return"){let a=[];push(a,a);return a;}}
let result=early();println(len(result),len(result[0]),log);
result[0]=nil;
log=[];let i=0;while i<3{i+=1;using r=res(str(i)){if i==1{continue;}if i==2{break;}}}println(log);
log=[];try{using outer=res("outer",true){using inner=res("inner",true){throw {"kind":"primary"};}}}catch(e){println(e.kind,log);}
log=[];try{using outer=res("outer",true){using inner=res("inner",true){}}}catch(e){println(e,log);}
log=[];fn override(){using r=res("close",true){try{return 9;}catch(err){push(log,"incorrect handler");}}}
try{override();}catch(e){println(e,log);}
log=[];fn multi(){using outer=res("outer"){using inner=res("inner"){return 42;}}}println(multi(),log);
log=[];using r=res("original"){r=res("replacement");}println(log);
log=[];fn transfer(){using r=res("moved"){return move r;}}let moved=transfer();println(log);moved.close();println(log);
log=[];let local=fn(){using r=res("closure"){return 7;}};println(local(),log);
log=[];try{using r=res("cleanup",true){let zero=1/0;}}catch(e){println(e,log);}
log=[];try{while true{using r=res("break close",true){break;}}}catch(e){println(e,log);}
log=[];let n=0;try{while n<1{n+=1;using r=res("continue close",true){continue;}}}catch(e){println(e,log);}
log=[];using outer=res("outside"){for i in [1,2]{if i==1{continue;}break;}push(log,"after loop");}println(log);
log=[];using r={close:0,dispose:fn(){push(log,"dispose");}}{}println(log);
log=[];fn empty(){using r=res("nil"){return;}}println(empty(),log);

    )RVN");
}

TEST(NativeCompilerTest, NativeBuiltinDomainErrorsKeepTypedCallbackPayload){
    assert_native_match(R"RVN(
let t=gfx_ui_create(["column",0,0,0,0,0]);
gfx_ui_scrollable(t,0,true);gfx_ui_virtual_rows(t,0,500,20);
let a=gfx_ui_add(t,0,["leaf",0,20,0,0,0]);let b=gfx_ui_add(t,0,["leaf",0,20,0,0,0]);
try{gfx_ui_reorder(t,b,a);}catch(e){println(type(e),e);}
let c=gfx_canvas(2,2);
try{gfx_get_pixel(c,200,200);}catch(e){println(type(e),e);}
try{map([1],fn(x){throw {"item":x};});}catch(e){println(type(e),e.item);}
println("still alive");gfx_close(c);gfx_ui_close(t);

    )RVN");
}

TEST(NativeCompilerTest, NativeModuleConstantExpressionsAndLazyBranches){
    raven::platform::TemporaryDirectory temp;ASSERT_FALSE(temp.path().empty());
    const auto root=temp.path();
    {std::ofstream f(root/"main.rvn");f<<R"RVN(
import "constants";
println(width,rate,text,truth,lazy,value);
let v=get();v.size+=1;println(data.size,data.ok,data.list);

)RVN";}
    {std::ofstream f(root/"constants.rvn");f<<R"RVN(
let width=(3+4)*2;
let rate=-(0.25+0.5);
let text="Raven"+" Native";
let truth=!(3>=4)&&true;
let lazy=false&&(1/0);
let value=nil??(5*6);
let data={"size":2+3,"ok":(3<4),"list":[1,2]+[3,4]};
fn get(){return data;}

)RVN";}
#ifdef _WIN32
    const auto output=root/"native.exe";
#else
    const auto output=root/"native";
#endif
    NativeCompilerOptions opts;opts.optimize=true;
    ASSERT_TRUE(NativeCompiler::compile_to_file((root/"main.rvn").string(),output.string(),opts));
    EXPECT_EQ(execute_binary(output),"14 -0.75 Raven Native true false 30\n6 true [1, 2, 3, 4]\n");
}
TEST(NativeCompilerTest, NativeModuleConstantExpressionsRejectCallsAndExcessDepth){
    raven::platform::TemporaryDirectory temp;ASSERT_FALSE(temp.path().empty());
    const auto root=temp.path();
    {std::ofstream f(root/"main.rvn");f<<"import \"side\"; println(1);\n";}
    NativeCompilerOptions opts;opts.emit_c=true;const auto output=root/"native.cpp";
    {std::ofstream f(root/"side.rvn");f<<"fn effect(){return true;} let bad=false&&effect();\n";}
    EXPECT_FALSE(NativeCompiler::compile_to_file((root/"main.rvn").string(),output.string(),opts));EXPECT_FALSE(fs::exists(output));
    {std::ofstream f(root/"side.rvn");f<<"let deep=1";for(int i=0;i<140;++i)f<<"+1";f<<";\n";}
    EXPECT_FALSE(NativeCompiler::compile_to_file((root/"main.rvn").string(),output.string(),opts));EXPECT_FALSE(fs::exists(output));
}

TEST(NativeCompilerTest, SharedExactVectorDotMatchesInterpreter){
    assert_native_match(R"RVN(
let a=[3,4];println(math_vector_dot(a,a),math_vector_dot([1,2,3],[4,5,6]),math_vector_dot([],[]));
println(math_vector_dot([1e308,1e308,1],[1e308,-1e308,1]));
let errors=0;try{math_vector_dot([1],[1,2]);}catch(e){errors+=1;}
try{math_vector_dot([1.7e308],[2]);}catch(e){errors+=1;}
try{math_vector_dot([nil],[1]);}catch(e){errors+=1;}
println(errors,a);

    )RVN");
}

TEST(NativeCompilerTest, SharedVectorDistanceAndCrossProductMatchInterpreter){
    assert_native_match(R"RVN(
let a=[3,4];let b=[0,0];println(math_vector_distance(a,b),math_vector_distance(a,a));
println(math_vector_cross3([1,0,0],[0,1,0]),math_vector_cross3([0,1e308,1e308],[0,1e308,1e308]));
let errors=0;try{math_vector_distance([1],[1,2]);}catch(e){errors+=1;}
try{math_vector_distance([1e308],[-1e308]);}catch(e){errors+=1;}
try{math_vector_cross3([1,2],[3,4]);}catch(e){errors+=1;}
println(errors,a,b);

    )RVN");
}

TEST(NativeCompilerTest, SharedExactMatrixProductMatchesInterpreter){
    assert_native_match(R"RVN(
let a=[1,2,3,4,5,6];let b=[7,8,9,10,11,12];
println(math_matmul_exact(a,2,3,b,2),math_matmul(a,2,3,b,2));
println(math_matmul_exact([1e308,1e308,1],1,3,[1e308,-1e308,1],1));
println(math_matmul_exact([1e16,1,-1e16],1,3,[1,1,1],1));
let q=[1,2,3,4];println(math_matmul_exact(q,2,2,q,2),q);
let errors=0;try{math_matmul_exact([1],2,1,[1],1);}catch(e){errors+=1;}
try{math_matmul_exact([1e308],1,1,[2],1);}catch(e){errors+=1;}
println(errors);

    )RVN");
}

TEST(NativeCompilerTest, SharedExactSumMatchesInterpreter){
    assert_native_match(R"RVN(
println(math_sum_exact([1e308,1e308,-1e308,-1e308,1]),math_sum_exact([1e16,1,-1e16]),math_sum_exact([]));
let a=[1,2,3,4];println(math_sum_exact(a),a);
let errors=0;try{math_sum_exact([1e308,1e308]);}catch(e){errors+=1;}
try{math_sum_exact([1,"x"]);}catch(e){errors+=1;}println(errors);

    )RVN");
}

TEST(NativeCompilerTest, BulkArrayFilledResizeMatchesInterpreter){
    assert_native_match(R"RVN(
let a=arr_filled(4,0);let alias=a;
println(a,arr_resize(a,6,7),alias);
println(arr_resize(alias,2,nil),a,arr_resize(a,2,99));
let v=[1];let b=arr_filled(3,v);v[0]=9;println(b);
let c=[];arr_resize(c,3,c);gc_collect();println(len(c),len(c[0]),len(c[2]));arr_resize(c,0,nil);println(len(c));
let errors=0;try{arr_filled(-1,0);}catch(e){errors+=1;}
try{arr_resize(a,1000001,2);}catch(e){errors+=1;}
try{arr_resize(a,1.2,0);}catch(e){errors+=1;}println(errors,a);

    )RVN");
}

TEST(NativeCompilerTest, BulkArrayCopyIntoMatchesInterpreter){
    assert_native_match(R"RVN(
let a=[1,2,3,4,5];println(arr_copy_into(a,1,a,0,4),a);println(arr_copy_into(a,0,a,1,4),a);
let b=[["raven"],"text",true,nil];let d=arr_filled(4,0);println(arr_copy_into(d,0,b,0,4),d);
b[0][0]="shared";println(d);
let c=[];arr_resize(c,2,c);let e=arr_filled(2,nil);arr_copy_into(e,0,c,0,2);gc_collect();println(len(e[0]),len(e[1]));arr_resize(c,0,nil);println(len(e[0]));
let errors=0;try{arr_copy_into(a,4,b,0,2);}catch(e){errors+=1;}
try{arr_copy_into(a,0,b,0,-1);}catch(e){errors+=1;}println(errors,a);

    )RVN");
}

TEST(NativeCompilerTest, BulkArrayFillRangeMatchesInterpreter){
    assert_native_match(R"RVN(
let a=arr_filled(8,0);println(arr_fill_range(a,2,4,7),a);println(arr_fill_range(a,4,0,99),a);
let b=[1];println(arr_fill_range(a,1,3,b));b[0]=9;println(a);
let c=arr_filled(2,nil);arr_fill_range(c,0,2,c);gc_collect();println(len(c[0]),len(c[1]));arr_fill_range(c,0,2,nil);println(c);
let errors=0;try{arr_fill_range(a,7,2,0);}catch(e){errors+=1;}
try{arr_fill_range(a,0,-1,0);}catch(e){errors+=1;}println(errors,len(a));

    )RVN");
}

TEST(NativeCompilerTest, BulkArraySpliceMatchesInterpreter){
    assert_native_match(R"RVN(
let a=[1,2,3,4];let alias=a;println(arr_splice(a,1,2,[7,8,9]),a,alias);
println(arr_splice(a,0,0,[0]),a);println(arr_splice(a,5,1,[]),a);
let b=[1,2,3];println(arr_splice(b,1,1,b),b);
let v=[9];let c=[v,2];let removed=arr_splice(c,0,1,[v]);v[0]=10;println(c,removed);
let empty=arr_splice(c,2,0,[]);println(len(empty),len(c));
let errors=0;try{arr_splice(a,99,0,[]);}catch(e){errors+=1;}
try{arr_splice(a,0,-1,[]);}catch(e){errors+=1;}println(errors,a);

    )RVN");
}

TEST(NativeCompilerTest, BulkArraySpliceReturnedCyclesMatchInterpreter){
    assert_native_match(R"RVN(
let c=[];arr_resize(c,2,c);let removed=arr_splice(c,0,1,[c]);gc_collect();
println(len(c[0]),len(removed[0]));arr_resize(c,0,nil);gc_collect();println(len(removed[0]));

    )RVN");
}

TEST(NativeCompilerTest, BulkArraySwapRemoveMatchesInterpreter){
    assert_native_match(R"RVN(
let a=[10,20,30,40];let alias=a;
println(arr_swap(a,0,3),a,arr_swap(a,1,1));println(arr_swap_remove(a,1),a,alias);
println(arr_swap_remove(a,len(a)-1),a);
let v=[1];let b=[v,2];let old=arr_swap_remove(b,0);v[0]=9;println(old,b);
let cyc=[];arr_resize(cyc,2,cyc);let removed=arr_swap_remove(cyc,0);gc_collect();println(len(removed),len(cyc[0]));arr_resize(cyc,0,nil);println(len(removed));
let errors=0;try{arr_swap(a,0,99);}catch(e){errors+=1;}
try{arr_swap_remove([],0);}catch(e){errors+=1;}println(errors,a);

    )RVN");
}

TEST(NativeCompilerTest, SharedSliceSearchBoundsMatchInterpreter){
    assert_native_match(R"RVN(
let a=[1,2,2,2,4];println(arr_search_bounds(a,2,"lower"),arr_search_bounds(a,2,"upper"),arr_search_bounds(a,2,"first"),arr_search_bounds(a,2,"range"));
println(arr_search_bounds(a,3,"range"),arr_search_bounds(a,3,"first"),arr_search_bounds(a,0,"range"),arr_search_bounds(a,9,"range"));
let s=["a","b","b","é","שלום"];println(arr_search_bounds(s,"b","range"),arr_search_bounds(s,"é","first"),arr_search_bounds([],"n","range"));
let errors=0;try{arr_search_bounds([1,"x"],2,"lower");}catch(e){errors+=1;}try{arr_search_bounds(a,2,"wrong");}catch(e){errors+=1;}try{arr_search_bounds(a,nil,"first");}catch(e){errors+=1;}println(errors);

    )RVN");
}

TEST(NativeCompilerTest, BulkArrayRangePermutationMatchesInterpreter){
    assert_native_match(R"RVN(
let a=[0,1,2,3,4,5];let alias=a;let cap=arr_capacity(a);
println(arr_reverse_range(a,1,4),alias,arr_capacity(a)==cap);
println(arr_rotate_range(a,1,4,1),a);
println(arr_rotate_range(a,1,4,-2),a);
println(arr_rotate_range(a,1,4,400),arr_reverse_range(a,6,0),a);
let child=[9];let b=[child,2,3];arr_rotate_range(b,0,3,-1);child[0]=8;println(b);
let bad=0;try { arr_reverse_range(a,5,2); } catch(e) { bad+=1; } try { arr_rotate_range(a,0,4,1.5); } catch(e) { bad+=1; } println(bad,a);

    )RVN");
}

TEST(NativeCompilerTest, SharedSpaceByteTitleMatchesInterpreter){
    assert_native_match(R"RVN(
        let data=char(0)+"a "+char(255)+"z hello";
        println(string_to_bytes(text_title_space_bytes(data)),len(text_title_space_bytes(data))==len(data));
        println(text_title_space_bytes("  hello  wORLD "),text_title_space_bytes("a\tb c\nd"));
    )RVN");
}

TEST(NativeCompilerTest, SharedStringHookMutationMatchesInterpreter){
    assert_native_match(R"RVN(
        let m={n:1};let cap=[7];m.toString=fn(){map_delete(m,"toString");gc_collect();m.n=2;return "hook"+str(cap[0]);};
        println(str(m),m.n,map_has_key(m,"toString"));
        m.to_string=fn(){return "fallback";};println(to_string(m),to_str(m));
        m.toString=0;println(str(m)=="fallback");map_delete(m,"toString");println(str(m));
    )RVN");
}

TEST(NativeCompilerTest, SharedCustomTypeChecksAndDynamicRhs){
    assert_native_match(R"RVN(
        let w={"__type__":"Widget","__supers__":["Base","Root"]};
        println(w is Widget,w is widget,w is Base,w is base,w is Root,w is Map);
        println(9 is NUMBER,"x" is Str,nil is null);
        let calls=0;fn name(){calls+=1;return "Widget";}
        println(w is (name()),calls,w is "Base",w is ("Ro"+"ot"));
        w.__type__=17;println(w is "17",w is Widget);
    )RVN");
}

TEST(NativeCompilerTest, SharedArrayConcatAndCollectionConversions){
    assert_native_match(R"RVN(
        let child=[7];let a=[1,child];let b=[2,child];let c=a+b;let d=a+a;
        child[0]=8;println(c,d,a,b);println(([]+a)==a);
        let cycle=[];push(cycle,cycle);let joined=cycle+cycle;println(len(joined),len(joined[0]));cycle[0]=nil;
        let m={only:child};let pairs=array(m);let restored=dict(pairs);child[0]=9;
        println(pairs[0][0],pairs[0][1],restored.only);println(array("a"+char(0)+"b")==["a",char(0),"b"]);
        println(dict([["x",1],["x",3],["skip"]]).x,list(7),array(a)==a);
    )RVN");
}

TEST(NativeCompilerTest, CoherentLiteralSpreadAndMethodBindingParity){
    assert_native_match(R"RVN(
        let child=[1];let a=[2,child];let b=[0,...a,...("x"+char(0)),...7];child[0]=8;
        println(len(b),b[0],b[1],b[2],b[3],string_to_bytes(b[4]),b[5]);
        let m={a:1,child:child};let n={a:0,...m,a:3,...7};println(n.a,n.child,len(n));
        let cyc=[];push(cyc,cyc);let c=[...cyc];println(len(c),len(c[0]));cyc[0]=nil;
        let x={n:5,method:fn(){return 5;}};println(x.method(),x["method"]());
    )RVN");
}

TEST(NativeCompilerTest, SharedRegexMatchesInterpreter){
    assert_native_match(R"RVN(
let s="ab12 ab34";let pat="([a-z]+)([0-9]+)";
println(regex_match(s,pat),regex_replace(s,pat,"$2:$1"));
println(regex_match("abc","["),regex_replace("abc","[","x"));
println(regex_match(42,pat),regex_replace(42,pat,"x"));
println(regex_match("zab","a."),regex_match("zab","^a"));
let binary="A"+char(0)+"B";
println(regex_match(binary,char(0)),string_to_bytes(regex_replace(binary,char(0),"Z")));
let n=0;let i=0;while(i<200){if(regex_match(s,pat)){n=n+1;}i=i+1;}
println(n,regex_replace("aaaa","a{2}","X"));
)RVN");
}

TEST(NativeCompilerTest, DotenvLiteralRoundtripAndEscapedDollar){
    assert_native_match(R"RVN(
let slash=char(92);let dollar=char(36);let input={DOLLAR:dollar+"RAVEN_TEST_CONFIG",TRAIL_CR:"a"+char(13),LEADING_QUOTE:"'hello",LEADING_TICK:"`hello",BACKSLASH:slash+dollar+"RAVEN_TEST_CONFIG",MIX:"x"+slash+char(10)+char(9)+dollar+"{RAVEN_TEST_CONFIG}"};
let parsed=parse_env(format_env(input));
println(parsed==input,string_to_bytes(parsed.TRAIL_CR),parsed.LEADING_QUOTE,parsed.LEADING_TICK);
println(parsed.DOLLAR==input.DOLLAR,parsed.BACKSLASH==input.BACKSLASH,parsed.MIX==input.MIX);
let prefix="RAVEN_TEST_CONFIG=synthetic"+char(10);
let quoted=prefix+"A="+char(34)+slash+dollar+"RAVEN_TEST_CONFIG"+char(34)+char(10)+"B="+char(34)+slash+slash+dollar+"RAVEN_TEST_CONFIG"+char(34);
let p=native_parse_env(quoted);
println(p.A==dollar+"RAVEN_TEST_CONFIG",p.B==slash+"synthetic");
)RVN");
}


#ifdef RAVEN_LLVM_JIT
TEST(NativeCompilerTest, LLVMEnabledCoreLinksHostBackend){
    assert_native_match("let a=[1,2,3]; println(len(a), 6*7);");
}
#endif
