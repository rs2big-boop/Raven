// This test deliberately uses SDL2's actual development headers while the
// production renderer continues to dynamically load a header-free ABI subset.
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <gtest/gtest.h>
#include <cstddef>
#include <limits>
#include <sstream>
#include <chrono>
#include <thread>
#include <atomic>
#include <algorithm>
#include <cstring>
#include <cstdlib>
#include <cstdlib>
#include <string_view>
#include <vector>
#include "raven/interpreter.hpp"
#include "raven/lexer.hpp"
#include "raven/parser.hpp"
#include "raven/compiler.hpp"
#include "raven/vm.hpp"

#include "raven/graphics/engine.hpp"
#include "raven/audio/device.hpp"
#include "raven/graphics/ui.hpp"
#include "raven/graphics/sdl2_events.hpp"

namespace gfx = raven::graphics;
namespace sdlabi = raven::graphics::detail;

#ifdef RAVEN_TEST_SDL3_INJECTOR
int raven_test_sdl3_push_text(std::uint32_t,const char*,bool,int,int);
int raven_test_sdl3_push_wheel(std::uint32_t,std::uint32_t,int,int,float,float,std::uint32_t,int,int);
#endif
// Homebrew's SDL2 package can be sdl2-compat (the SDL3-backed wrapper).
// Its SDL2_PushEvent explicitly refuses SDL_TEXTINPUT and may pass null
// to SDL3, and its synthetic wheel conversion misses SDL3's integer fields.
// Keep authentic SDL2 header/ABI coverage for all readback and other event
// injections; feed native SDL3 text/wheel only for the verified wrapper.
int push_test_event(SDL_Event* event){
    const auto* compat=SDL_getenv("SDL2_COMPAT");
    SDL_version version{};SDL_GetVersion(&version);
    if(compat&&std::strcmp(compat,"1")==0&&version.major==2&&version.patch>=50&&
       (event->type==SDL_TEXTINPUT||event->type==SDL_TEXTEDITING_EXT||event->type==SDL_MOUSEWHEEL)){
#ifdef RAVEN_TEST_SDL3_INJECTOR
        if(event->type==SDL_TEXTINPUT)
            return raven_test_sdl3_push_text(event->text.windowID,event->text.text,false,0,0);
        if(event->type==SDL_MOUSEWHEEL){
#if SDL_VERSION_ATLEAST(2,0,18)
            const auto fx=event->wheel.preciseX,fy=event->wheel.preciseY;
#else
            const auto fx=static_cast<float>(event->wheel.x),fy=static_cast<float>(event->wheel.y);
#endif
#if SDL_VERSION_ATLEAST(2,26,0)
            const int mx=event->wheel.mouseX,my=event->wheel.mouseY;
#else
            const int mx=0,my=0;
#endif
            return raven_test_sdl3_push_wheel(event->wheel.windowID,event->wheel.which,event->wheel.x,event->wheel.y,
                                             fx,fy,event->wheel.direction,mx,my);
        }
        if(SDL_SetHint("SDL_IME_SUPPORT_EXTENDED_TEXT","1")!=SDL_TRUE)return -1;
        const int result=raven_test_sdl3_push_text(event->editExt.windowID,event->editExt.text,true,
                                                  event->editExt.start,event->editExt.length);
        // On success ownership transfers as in the ordinary SDL2 route.
        // Compat allocates the separate extended event payload on readback.
        if(result==1)SDL_free(event->editExt.text);
        return result;
#else
        ADD_FAILURE()<<"SDL2-compat needs SDL3 development headers for the synthetic input ABI tests";
        return -1;
#endif
    }
    return SDL_PushEvent(event);
}


static_assert(sizeof(SDL_RendererInfo)==sizeof(sdlabi::Sdl2RendererInfo));
static_assert(alignof(SDL_RendererInfo)==alignof(sdlabi::Sdl2RendererInfo));
static_assert(offsetof(SDL_RendererInfo,name)==offsetof(sdlabi::Sdl2RendererInfo,name));
static_assert(offsetof(SDL_RendererInfo,flags)==offsetof(sdlabi::Sdl2RendererInfo,flags));
static_assert(offsetof(SDL_RendererInfo,num_texture_formats)==offsetof(sdlabi::Sdl2RendererInfo,num_texture_formats));
static_assert(offsetof(SDL_RendererInfo,texture_formats)==offsetof(sdlabi::Sdl2RendererInfo,texture_formats));
static_assert(offsetof(SDL_RendererInfo,max_texture_width)==offsetof(sdlabi::Sdl2RendererInfo,max_texture_width));
static_assert(offsetof(SDL_RendererInfo,max_texture_height)==offsetof(sdlabi::Sdl2RendererInfo,max_texture_height));
static_assert(sizeof(SDL_Event)==sizeof(sdlabi::Sdl2Event));
static_assert(alignof(SDL_Event)<=alignof(sdlabi::Sdl2Event));
static_assert(offsetof(SDL_KeyboardEvent,repeat)==13);
static_assert(offsetof(SDL_KeyboardEvent,keysym)+offsetof(SDL_Keysym,scancode)==16);
static_assert(offsetof(SDL_MouseButtonEvent,button)==16);
static_assert(offsetof(SDL_MouseButtonEvent,x)==20 && offsetof(SDL_MouseButtonEvent,y)==24);
static_assert(SDL_KEYDOWN==sdlabi::sdl_keydown && SDL_KEYUP==sdlabi::sdl_keyup);
static_assert(SDL_MOUSEBUTTONDOWN==sdlabi::sdl_buttondown && SDL_MOUSEBUTTONUP==sdlabi::sdl_buttonup);
static_assert(SDL_GETEVENT==sdlabi::sdl_getevent);

TEST(GraphicsSDL2ABI, ActualHeaderEventsPreserveEdgesAndClickCoordinates) {
    ASSERT_TRUE(gfx::window_available());
    const auto window=gfx::open_window("Raven SDL2 ABI test",32,24);
    struct WindowGuard {gfx::Handle handle; ~WindowGuard(){gfx::close(handle);}} guard{window};
    ASSERT_STREQ(SDL_GetCurrentVideoDriver(),"dummy")
        << "The header-linked SDL2 and Raven's dynamic loader must share the initialized video subsystem/event queue; SDL error: "
        << SDL_GetError();
    gfx::poll(window);
    const auto key=[&](Uint32 type,SDL_Scancode scancode,bool repeat=false){
        SDL_Event event{};
        event.key.type=type;
        event.key.state=type==SDL_KEYDOWN?SDL_PRESSED:SDL_RELEASED;
        event.key.repeat=repeat;
        event.key.keysym.scancode=scancode;
        return push_test_event(&event);
    };
    const auto button=[&](Uint32 type,Uint8 index,int x,int y){
        SDL_Event event{};
        event.button.type=type;
        event.button.state=type==SDL_MOUSEBUTTONDOWN?SDL_PRESSED:SDL_RELEASED;
        event.button.button=index;
        event.button.x=x;
        event.button.y=y;
        return push_test_event(&event);
    };
    // More than 64 events exercises the runtime's array stride with SDL's
    // own event union, independent of the header-free reader's raw offsets.
    for(int i=0;i<70;++i)ASSERT_EQ(key(SDL_KEYDOWN,SDL_SCANCODE_A),1);
    ASSERT_EQ(key(SDL_KEYUP,SDL_SCANCODE_A),1);
    ASSERT_EQ(key(SDL_KEYDOWN,SDL_SCANCODE_B,true),1);
    ASSERT_EQ(button(SDL_MOUSEBUTTONDOWN,SDL_BUTTON_LEFT,12,9),1);
    ASSERT_EQ(button(SDL_MOUSEBUTTONUP,SDL_BUTTON_LEFT,30,22),1);
    ASSERT_EQ(button(SDL_MOUSEBUTTONDOWN,SDL_BUTTON_RIGHT,4,5),1);
    const auto input=gfx::poll(window);
    EXPECT_FALSE(gfx::key_down(window,"A"));
    EXPECT_TRUE(gfx::key_pressed(window,"A"));
    EXPECT_TRUE(gfx::key_released(window,"A"));
    EXPECT_FALSE(gfx::key_pressed(window,"B"));
    EXPECT_EQ(input.mouse_pressed&(SDL_BUTTON_LMASK|SDL_BUTTON_RMASK),
              SDL_BUTTON_LMASK|SDL_BUTTON_RMASK);
    EXPECT_EQ(input.mouse_released&SDL_BUTTON_LMASK,SDL_BUTTON_LMASK);
    EXPECT_EQ(input.left_press_x,12);EXPECT_EQ(input.left_press_y,9);
    EXPECT_EQ(input.left_release_x,30);EXPECT_EQ(input.left_release_y,22);
    // Last primary press wins; negative positions are retained as signed
    // coordinates and another button must not overwrite the primary position.
    ASSERT_EQ(button(SDL_MOUSEBUTTONDOWN,SDL_BUTTON_LEFT,3,4),1);
    ASSERT_EQ(button(SDL_MOUSEBUTTONUP,SDL_BUTTON_LEFT,5,6),1);
    ASSERT_EQ(button(SDL_MOUSEBUTTONDOWN,SDL_BUTTON_LEFT,-7,11),1);
    ASSERT_EQ(button(SDL_MOUSEBUTTONDOWN,SDL_BUTTON_RIGHT,20,21),1);
    const auto last=gfx::poll(window);
    EXPECT_EQ(last.left_press_x,-7);EXPECT_EQ(last.left_press_y,11);
    EXPECT_EQ(last.left_release_x,5);EXPECT_EQ(last.left_release_y,6);
    const auto next=gfx::poll(window);
    EXPECT_EQ(next.mouse_pressed,0u);EXPECT_EQ(next.mouse_released,0u);
    EXPECT_FALSE(gfx::key_pressed(window,"A"));
    EXPECT_FALSE(gfx::key_released(window,"A"));
}

static_assert(offsetof(SDL_TextInputEvent,text)==12);
static_assert(SDL_TEXTINPUT==sdlabi::sdl_textinput);
static_assert(sizeof(SDL_TextInputEvent::text)==32);
static_assert(SDL_SCANCODE_BACKSPACE==42 && SDL_SCANCODE_DELETE==76 &&
              SDL_SCANCODE_LEFT==80 && SDL_SCANCODE_RIGHT==79 &&
              SDL_SCANCODE_HOME==74 && SDL_SCANCODE_END==77);

TEST(GraphicsSDL2ABI, OrderedBoundedTextInputAndEditing) {
    const auto window=gfx::open_window("Raven text input",32,24);
    struct WindowGuard {gfx::Handle handle; ~WindowGuard(){gfx::close(handle);}} guard{window};
    gfx::poll(window);gfx::text_input(window,true);
    auto text=[&](const char* s){
        SDL_Event e{};e.text.type=SDL_TEXTINPUT;
        std::memcpy(e.text.text,s,std::strlen(s)+1);
        return push_test_event(&e);
    };
    auto key=[&](SDL_Scancode scancode){
        SDL_Event e{};e.key.type=SDL_KEYDOWN;e.key.keysym.scancode=scancode;e.key.repeat=1;
        return push_test_event(&e);
    };
    ASSERT_EQ(text("A\xc3\xa9"),1);
    ASSERT_EQ(key(SDL_SCANCODE_LEFT),1);
    ASSERT_EQ(text("\xf0\x9f\x99\x82"),1);
    ASSERT_EQ(key(SDL_SCANCODE_BACKSPACE),1);
    ASSERT_EQ(text("\xc0\x80"),1); // malformed, ignored
    const auto input=gfx::poll(window);
    ASSERT_EQ(input.text_events.size(),4u);
    EXPECT_EQ(input.text_events[0].action,gfx::EditAction::Insert);
    EXPECT_EQ(input.text_events[0].text,"A\xc3\xa9");
    EXPECT_EQ(input.text_events[1].action,gfx::EditAction::Left);
    EXPECT_EQ(input.text_events[2].text,"\xf0\x9f\x99\x82");
    EXPECT_EQ(input.text_events[3].action,gfx::EditAction::Backspace);
    EXPECT_FALSE(input.text_overflow);
    for(std::size_t i=0;i<gfx::max_text_events+5;++i)ASSERT_EQ(text("x"),1);
    const auto full=gfx::poll(window);EXPECT_EQ(full.text_events.size(),gfx::max_text_events);
    EXPECT_TRUE(full.text_overflow);
    EXPECT_TRUE(gfx::poll(window).text_events.empty());
    gfx::text_input(window,false);
    // SDL itself may drop disabled TEXTINPUT events, but edit keys still
    // work for games without generating text-edit entries.
    ASSERT_EQ(key(SDL_SCANCODE_LEFT),1);
    EXPECT_TRUE(gfx::poll(window).text_events.empty());
}

static_assert(offsetof(SDL_KeyboardEvent,keysym)+offsetof(SDL_Keysym,mod)==24);
static_assert(offsetof(SDL_TextEditingExtEvent,text)==((12+alignof(void*)-1)&~(alignof(void*)-1)));
static_assert(SDL_TEXTEDITING_EXT==sdlabi::sdl_textediting_ext);
static_assert(SDL_SCANCODE_TAB==43 && SDL_SCANCODE_RETURN==40 &&
              SDL_SCANCODE_SPACE==44 && SDL_SCANCODE_KP_ENTER==88);
static_assert(KMOD_SHIFT==3);

TEST(GraphicsSDL2ABI, OrderedFocusAndTextSurviveSamePoll) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;using A=gfx::UiAction;
    const auto window=gfx::open_window("Raven ordered UI",100,30);
    struct WindowGuard {gfx::Handle handle; ~WindowGuard(){gfx::close(handle);}} guard{window};
    auto t=ui::create({D::Row,0,0,0,0,0});
    struct TreeGuard {ui::TreeHandle handle;~TreeGuard(){ui::close(handle);}} tree_guard{t};
    auto a=ui::add(t,0,{D::Leaf,0,0,1,0,0});
    auto b=ui::add(t,0,{D::Leaf,0,0,1,0,0});
    ui::widget(t,a,{K::TextField,"",true,false});
    ui::widget(t,b,{K::TextField,"",true,false});
    ui::layout(t,100,30);
    gfx::poll(window);gfx::text_input(window,true);gfx::ordered_ui_input(window,true);
    auto text=[&](const char* s){
        SDL_Event e{};e.text.type=SDL_TEXTINPUT;
        std::memcpy(e.text.text,s,std::strlen(s)+1);return push_test_event(&e);
    };
    auto tab=[&](Uint16 mods=0){
        SDL_Event e{};e.key.type=SDL_KEYDOWN;e.key.keysym.scancode=SDL_SCANCODE_TAB;
        e.key.keysym.mod=mods;return push_test_event(&e);
    };
    auto click=[&](int x){
        SDL_Event e{};e.button.type=SDL_MOUSEBUTTONDOWN;e.button.button=SDL_BUTTON_LEFT;
        e.button.x=x;e.button.y=5;return push_test_event(&e);
    };
    ASSERT_EQ(tab(),1);
    // Extended composition payloads are SDL-owned and are not committed
    // input. The ordered drain must release them without adding an edit.
    SDL_Event composition{};
    composition.editExt.type=SDL_TEXTEDITING_EXT;
    composition.editExt.text=SDL_strdup("preedit");
    ASSERT_NE(composition.editExt.text,nullptr);
    if(push_test_event(&composition)!=1){SDL_free(composition.editExt.text);FAIL()<<"SDL extended event enqueue failed";}
    ASSERT_EQ(text("X"),1);
    ASSERT_EQ(tab(),1);
    ASSERT_EQ(text("Y"),1);
    ASSERT_EQ(click(5),1);
    ASSERT_EQ(text("Z"),1);
    ASSERT_EQ(tab(KMOD_SHIFT),1);
    ASSERT_EQ(text("!"),1);
    const auto input=gfx::poll(window);
    ASSERT_EQ(input.ui_events.size(),8u);
    EXPECT_EQ(input.ui_events[0].action,A::TabForward);
    EXPECT_EQ(input.ui_events[1].text,"X");EXPECT_EQ(input.ui_events[2].action,A::TabForward);
    EXPECT_EQ(input.ui_events[3].text,"Y");EXPECT_EQ(input.ui_events[4].action,A::Press);
    EXPECT_EQ(input.ui_events[5].text,"Z");EXPECT_EQ(input.ui_events[6].action,A::TabBackward);
    const auto result=ui::dispatch_events(t,input.mouse_x,input.mouse_y,input.ui_events);
    EXPECT_EQ(ui::value(t,a),"XZ");EXPECT_EQ(ui::value(t,b),"Y!");
    EXPECT_EQ(result.focus,b);EXPECT_FALSE(input.ui_overflow);
    SDL_Event left{};left.key.type=SDL_KEYDOWN;left.key.keysym.scancode=SDL_SCANCODE_LEFT;
    SDL_Event right{};right.key.type=SDL_KEYDOWN;right.key.keysym.scancode=SDL_SCANCODE_RIGHT;
    right.key.repeat=1;
    ASSERT_EQ(push_test_event(&left),1);ASSERT_EQ(push_test_event(&right),1);
    const auto arrows=gfx::poll(window);
    ASSERT_EQ(arrows.ui_events.size(),2u);ASSERT_EQ(arrows.text_events.size(),2u);
    EXPECT_EQ(arrows.ui_events[0].action,A::VisualLeft);EXPECT_EQ(arrows.ui_events[1].action,A::VisualRight);
    EXPECT_EQ(arrows.text_events[0].action,gfx::EditAction::Left);EXPECT_EQ(arrows.text_events[1].action,gfx::EditAction::Right);
    ui::dispatch_events(t,arrows.mouse_x,arrows.mouse_y,arrows.ui_events);
    EXPECT_EQ(ui::caret(t,b).byte,2u);EXPECT_EQ(ui::value(t,b),"Y!");

    // Ordered prefix spans multiple SDL peep batches; old text cap is separate.
    for(std::size_t i=0;i<gfx::max_ui_events+10;++i)ASSERT_EQ(text("x"),1);
    const auto full=gfx::poll(window);EXPECT_EQ(full.ui_events.size(),gfx::max_ui_events);
    EXPECT_TRUE(full.ui_overflow);EXPECT_TRUE(full.text_overflow);
    gfx::ordered_ui_input(window,false);
    ASSERT_EQ(text("k"),1);const auto legacy=gfx::poll(window);
    EXPECT_TRUE(legacy.ui_events.empty());ASSERT_EQ(legacy.text_events.size(),1u);
}

TEST(GraphicsSDL2ABI, OrderedPointerCaretThenTextUsesClickedPosition) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;
    const auto window=gfx::open_window("Raven pointer caret",100,36);
    struct WindowGuard {gfx::Handle handle; ~WindowGuard(){gfx::close(handle);}} guard{window};
    auto t=ui::create({D::Row,0,0,0,0,0});
    struct TreeGuard {ui::TreeHandle handle;~TreeGuard(){ui::close(handle);}} tree_guard{t};
    auto id=ui::add(t,0,{D::Leaf,0,0,1,0,0});
    ui::widget(t,id,{K::TextField,"abcdef",true,false});
    ui::layout(t,100,36);ui::pointer_caret(t,true);
    gfx::poll(window);gfx::ordered_ui_input(window,true);gfx::text_input(window,true);
    SDL_Event click{};click.button.type=SDL_MOUSEBUTTONDOWN;click.button.button=SDL_BUTTON_LEFT;
    click.button.x=44;click.button.y=10;ASSERT_EQ(push_test_event(&click),1);
    SDL_Event text{};text.text.type=SDL_TEXTINPUT;std::memcpy(text.text.text,"X",2);ASSERT_EQ(push_test_event(&text),1);
    const auto input=gfx::poll(window);
    ASSERT_EQ(input.ui_events.size(),2u);
    ui::dispatch_events(t,input.mouse_x,input.mouse_y,input.ui_events);
    EXPECT_EQ(ui::value(t,id),"abcXdef");EXPECT_EQ(ui::caret(t,id).byte,4u);
}

static_assert(KMOD_CTRL==0x00c0 && KMOD_GUI==0x0c00 && KMOD_ALT==0x0300);
TEST(GraphicsSDL2ABI, OrderedShiftSelectionAndSelectAllReplaceInSamePoll) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;using A=gfx::UiAction;
    const auto window=gfx::open_window("Raven selection",100,36);
    struct WindowGuard {gfx::Handle handle;~WindowGuard(){gfx::close(handle);}} guard{window};
    auto t=ui::create({D::Row,0,0,0,0,0});
    struct TreeGuard {ui::TreeHandle handle;~TreeGuard(){ui::close(handle);}} tree_guard{t};
    auto id=ui::add(t,0,{D::Leaf,0,0,1,0,0});
    ui::widget(t,id,{K::TextField,"abcdef",true,false});ui::layout(t,100,36);
    ui::dispatch(t,{},1,false);
    gfx::poll(window);gfx::ordered_ui_input(window,true);gfx::text_input(window,true);
    auto key=[&](SDL_Scancode scancode,Uint16 mods){
        SDL_Event event{};event.key.type=SDL_KEYDOWN;event.key.keysym.scancode=scancode;
        event.key.keysym.mod=mods;event.key.repeat=1;return push_test_event(&event);
    };
    auto text=[&](const char* s){
        SDL_Event event{};event.text.type=SDL_TEXTINPUT;std::memcpy(event.text.text,s,std::strlen(s)+1);
        return push_test_event(&event);
    };
    ASSERT_EQ(key(SDL_SCANCODE_LEFT,KMOD_SHIFT),1);ASSERT_EQ(key(SDL_SCANCODE_LEFT,KMOD_SHIFT),1);
    ASSERT_EQ(text("X"),1);
    auto input=gfx::poll(window);ASSERT_EQ(input.ui_events.size(),3u);
    EXPECT_EQ(input.ui_events[0].action,A::SelectVisualLeft);
    ASSERT_EQ(input.text_events.size(),3u);EXPECT_EQ(input.text_events[0].action,gfx::EditAction::Left);
    ui::dispatch_events(t,input.mouse_x,input.mouse_y,input.ui_events);
    EXPECT_EQ(ui::value(t,id),"abcdX");
    ASSERT_EQ(key(SDL_SCANCODE_A,KMOD_CTRL),1);ASSERT_EQ(text("Y"),1);
    input=gfx::poll(window);ASSERT_EQ(input.ui_events.size(),2u);
    EXPECT_EQ(input.ui_events[0].action,A::SelectAll);
    ui::dispatch_events(t,input.mouse_x,input.mouse_y,input.ui_events);
    EXPECT_EQ(ui::value(t,id),"Y");
}

static_assert(offsetof(SDL_MouseMotionEvent,state)==16);
static_assert(offsetof(SDL_MouseMotionEvent,x)==20 && offsetof(SDL_MouseMotionEvent,y)==24);
static_assert(offsetof(SDL_WindowEvent,event)==12);
static_assert(SDL_MOUSEMOTION==sdlabi::sdl_motion && SDL_WINDOWEVENT==sdlabi::sdl_windowevent);
static_assert(SDL_WINDOWEVENT_FOCUS_LOST==sdlabi::sdl_focus_lost && SDL_BUTTON_LMASK==sdlabi::sdl_primary_mask);

TEST(GraphicsSDL2ABI, OrderedDragCoalescesMotionAndPreservesReleaseAndText) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;using A=gfx::UiAction;
    auto window=gfx::open_window("Raven drag selection",100,36);
    struct WindowGuard {gfx::Handle handle;~WindowGuard(){gfx::close(handle);}} guard{window};
    auto t=ui::create({D::Row,0,0,0,0,0});
    struct TreeGuard {ui::TreeHandle handle;~TreeGuard(){ui::close(handle);}} tree_guard{t};
    auto id=ui::add(t,0,{D::Leaf,0,0,1,0,0});
    ui::widget(t,id,{K::TextField,"abcdef",true,false});ui::layout(t,100,36);ui::pointer_caret(t,true);
    gfx::poll(window);gfx::ordered_ui_input(window,true);gfx::ordered_drag_input(window,true);gfx::text_input(window,true);
    auto button=[&](Uint32 type,int x){
        SDL_Event event{};event.button.type=type;event.button.button=SDL_BUTTON_LEFT;
        event.button.x=x;event.button.y=10;return push_test_event(&event);
    };
    auto motion=[&](int x,Uint32 state=SDL_BUTTON_LMASK){
        SDL_Event event{};event.motion.type=SDL_MOUSEMOTION;event.motion.x=x;event.motion.y=10;
        event.motion.state=state;return push_test_event(&event);
    };
    auto text=[&](const char* s){
        SDL_Event event{};event.text.type=SDL_TEXTINPUT;std::memcpy(event.text.text,s,std::strlen(s)+1);
        return push_test_event(&event);
    };
    ASSERT_EQ(button(SDL_MOUSEBUTTONDOWN,20),1);
    for(int i=0;i<1000;++i)ASSERT_EQ(motion(21+i%36),1);
    ASSERT_EQ(motion(56),1);
    auto input=gfx::poll(window);
    ASSERT_EQ(input.ui_events.size(),2u);EXPECT_EQ(input.ui_events[0].action,A::Press);
    EXPECT_EQ(input.ui_events[1].action,A::PointerMove);EXPECT_EQ(input.ui_events[1].x,56);
    EXPECT_FALSE(input.ui_overflow);
    ui::dispatch_events(t,input.mouse_x,input.mouse_y,input.ui_events,input.ui_overflow);
    EXPECT_EQ(ui::selection(t,id).begin,1u);EXPECT_EQ(ui::selection(t,id).end,4u);
    ASSERT_EQ(button(SDL_MOUSEBUTTONUP,68),1);ASSERT_EQ(text("X"),1);ASSERT_EQ(motion(90,0),1);
    input=gfx::poll(window);ASSERT_EQ(input.ui_events.size(),2u);
    EXPECT_EQ(input.ui_events[0].action,A::PointerRelease);EXPECT_EQ(input.ui_events[1].action,A::Insert);
    ui::dispatch_events(t,input.mouse_x,input.mouse_y,input.ui_events,input.ui_overflow);
    EXPECT_EQ(ui::value(t,id),"aXf");
    ASSERT_EQ(button(SDL_MOUSEBUTTONDOWN,8),1);ASSERT_EQ(motion(20),1);
    SDL_Event lost{};lost.window.type=SDL_WINDOWEVENT;lost.window.event=SDL_WINDOWEVENT_FOCUS_LOST;
    ASSERT_EQ(push_test_event(&lost),1);ASSERT_EQ(motion(44),1);
    input=gfx::poll(window);ASSERT_EQ(input.ui_events.size(),3u);
    EXPECT_EQ(input.ui_events[2].action,A::PointerCancel);
    ui::dispatch_events(t,input.mouse_x,input.mouse_y,input.ui_events,input.ui_overflow);
    EXPECT_EQ(ui::selection(t,id).begin,0u);EXPECT_EQ(ui::selection(t,id).end,1u);
    ASSERT_EQ(button(SDL_MOUSEBUTTONDOWN,8),1);ASSERT_EQ(motion(20),1);
    for(std::size_t i=0;i<gfx::max_ui_events;++i)ASSERT_EQ(text("a"),1);
    ASSERT_EQ(button(SDL_MOUSEBUTTONUP,44),1);input=gfx::poll(window);
    EXPECT_TRUE(input.ui_overflow);EXPECT_EQ(input.ui_events.size(),gfx::max_ui_events);
    ASSERT_EQ(motion(0),1);EXPECT_TRUE(gfx::poll(window).ui_events.empty());
    // Legacy stream does not suddenly acquire release or move events.
    gfx::ordered_drag_input(window,false);
    ASSERT_EQ(button(SDL_MOUSEBUTTONDOWN,20),1);ASSERT_EQ(motion(56),1);ASSERT_EQ(button(SDL_MOUSEBUTTONUP,56),1);
    input=gfx::poll(window);ASSERT_EQ(input.ui_events.size(),1u);EXPECT_EQ(input.ui_events[0].action,A::Press);
}

TEST(GraphicsSDL2ABI, NativeUiPollRoutesWithoutLegacyCopiesAndValidatesBeforeDrain) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;
    auto window=gfx::open_window("Raven native UI poll",100,72);
    struct WindowGuard {gfx::Handle handle;~WindowGuard(){gfx::close(handle);}} guard{window};
    auto t=ui::create({D::Column,0,0,0,0,0});
    struct TreeGuard {ui::TreeHandle handle;~TreeGuard(){ui::close(handle);}} tree_guard{t};
    auto a=ui::add(t,0,{D::Leaf,0,24,0,0,0}),b=ui::add(t,0,{D::Leaf,0,24,0,0,0}),c=ui::add(t,0,{D::Leaf,0,24,0,0,0});
    ui::widget(t,a,{K::TextField,"",true,false});ui::widget(t,b,{K::TextField,"",true,false});ui::widget(t,c,{K::CheckBox,"Check",true,false});
    gfx::poll(window);gfx::ordered_ui_input(window,true);gfx::text_input(window,true);
    auto key=[](SDL_Scancode scancode){SDL_Event e{};e.key.type=SDL_KEYDOWN;e.key.keysym.scancode=scancode;return push_test_event(&e);};
    auto type=[](const char* text){SDL_Event e{};e.text.type=SDL_TEXTINPUT;std::memcpy(e.text.text,text,std::strlen(text)+1);return push_test_event(&e);};
    ASSERT_EQ(key(SDL_SCANCODE_TAB),1);ASSERT_EQ(type("A"),1);
    EXPECT_THROW(ui::poll_window(t,window),std::runtime_error); // dirty layout
    ui::layout(t,99,72);EXPECT_THROW(ui::poll_window(t,window),std::runtime_error);
    ui::layout(t,100,72);
    gfx::ordered_ui_input(window,false);EXPECT_THROW(ui::poll_window(t,window),std::runtime_error);
    gfx::ordered_ui_input(window,true);
    auto result=ui::poll_window(t,window);
    EXPECT_EQ(ui::value(t,a),"A");EXPECT_EQ(result.ui.focus,a);EXPECT_FALSE(result.quit);EXPECT_FALSE(result.overflow);
    ASSERT_EQ(key(SDL_SCANCODE_TAB),1);ASSERT_EQ(type("B"),1);ASSERT_EQ(key(SDL_SCANCODE_TAB),1);ASSERT_EQ(key(SDL_SCANCODE_RETURN),1);
    result=ui::poll_window(t,window);EXPECT_EQ(ui::value(t,b),"B");EXPECT_EQ(result.ui.focus,c);
    ASSERT_EQ(result.ui.activations.size(),1u);EXPECT_EQ(result.ui.activations[0].id,c);EXPECT_TRUE(result.ui.activations[0].checked);
    EXPECT_TRUE(gfx::key_pressed(window,"Return"));
    ASSERT_EQ(type("Z"),1);const auto native=gfx::poll_ui(window,100,72);
    EXPECT_EQ(native.ui_events.size(),1u);EXPECT_TRUE(native.text_events.empty());EXPECT_FALSE(native.text_overflow);
    ASSERT_EQ(type("Z"),1);const auto raw=gfx::poll(window);
    EXPECT_EQ(raw.ui_events.size(),1u);EXPECT_EQ(raw.text_events.size(),1u); // existing path unchanged
    SDL_Event quit{};quit.type=SDL_QUIT;ASSERT_EQ(push_test_event(&quit),1);
    ASSERT_EQ(key(SDL_SCANCODE_RETURN),1);result=ui::poll_window(t,window);
    EXPECT_TRUE(result.quit);EXPECT_TRUE(result.ui.activations.empty());EXPECT_TRUE(ui::checked(t,c));
}

static_assert(SDL_SCANCODE_C==6 && SDL_SCANCODE_X==27 && SDL_SCANCODE_V==25);
TEST(GraphicsSDL2ABI, NativeUiClipboardIsOptInBoundedAndOrdered) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;
    auto window=gfx::open_window("Raven synthetic clipboard",160,72);
    struct WindowGuard {gfx::Handle handle;~WindowGuard(){gfx::close(handle);}} guard{window};
    // Never touch a real system clipboard from the tests.
    ASSERT_STREQ(SDL_GetCurrentVideoDriver(),"dummy");
    auto t=ui::create({D::Column,0,0,0,0,0});
    struct TreeGuard {ui::TreeHandle handle;~TreeGuard(){ui::close(handle);}} tree_guard{t};
    auto a=ui::add(t,0,{D::Leaf,0,24,0,0,0}),b=ui::add(t,0,{D::Leaf,0,24,0,0,0}),c=ui::add(t,0,{D::Leaf,0,24,0,0,0});
    const std::string original="A\xd7\xa9\xd6\xb8" "B";
    ui::widget(t,a,{K::TextField,original,true,false});ui::widget(t,b,{K::TextField,"other",true,false});ui::widget(t,c,{K::Button,"button",true,false});
    ui::layout(t,160,72);ui::dispatch(t,{},1,false);
    gfx::poll(window);gfx::ordered_ui_input(window,true);gfx::text_input(window,true);
    auto key=[](SDL_Scancode scancode,Uint16 mod=0,bool repeat=false){
        SDL_Event e{};e.key.type=SDL_KEYDOWN;e.key.keysym.scancode=scancode;e.key.keysym.mod=mod;e.key.repeat=repeat;return push_test_event(&e);
    };
    auto read=[](){
        char* raw=SDL_GetClipboardText();std::string copy=raw?raw:"";SDL_free(raw);return copy;
    };
    ASSERT_EQ(SDL_SetClipboardText("synthetic only"),0);
    ASSERT_EQ(key(SDL_SCANCODE_A,KMOD_CTRL),1);ASSERT_EQ(key(SDL_SCANCODE_X,KMOD_CTRL),1);
    ui::poll_window(t,window);EXPECT_EQ(ui::value(t,a),original);EXPECT_EQ(read(),"synthetic only");
    ASSERT_TRUE(gfx::ordered_clipboard_input(window,true));
    ASSERT_EQ(key(SDL_SCANCODE_C,KMOD_CTRL),1);ui::poll_window(t,window);EXPECT_EQ(read(),original);
    ASSERT_EQ(key(SDL_SCANCODE_X,KMOD_GUI),1);ASSERT_EQ(key(SDL_SCANCODE_TAB),1);
    ASSERT_EQ(key(SDL_SCANCODE_A,KMOD_CTRL),1);ASSERT_EQ(key(SDL_SCANCODE_V,KMOD_CTRL),1);
    auto result=ui::poll_window(t,window);
    EXPECT_EQ(ui::value(t,a),"");EXPECT_EQ(ui::value(t,b),original);EXPECT_EQ(result.ui.focus,b);
    ASSERT_EQ(key(SDL_SCANCODE_A,KMOD_CTRL),1);ui::poll_window(t,window);
    ASSERT_EQ(SDL_SetClipboardText("bad\nline"),0);ASSERT_EQ(key(SDL_SCANCODE_V,KMOD_CTRL),1);
    ui::poll_window(t,window);EXPECT_EQ(ui::value(t,b),original);
    EXPECT_EQ(ui::selection(t,b).begin,0u);EXPECT_EQ(ui::selection(t,b).end,original.size());
    ASSERT_EQ(SDL_SetClipboardText(std::string(257,'x').c_str()),0);
    ASSERT_EQ(key(SDL_SCANCODE_V,KMOD_CTRL),1);ui::poll_window(t,window);
    EXPECT_EQ(ui::value(t,b),original);
    ASSERT_EQ(SDL_SetClipboardText(std::string(256,'x').c_str()),0);
    ASSERT_EQ(key(SDL_SCANCODE_V,KMOD_CTRL),1);ui::poll_window(t,window);
    EXPECT_EQ(ui::value(t,b),std::string(256,'x'));
    ASSERT_EQ(SDL_SetClipboardText("z"),0);ASSERT_EQ(key(SDL_SCANCODE_V,KMOD_CTRL),1);
    ui::poll_window(t,window);EXPECT_EQ(ui::value(t,b),std::string(256,'x')); // entire insert rejected
    ASSERT_EQ(key(SDL_SCANCODE_A,KMOD_CTRL),1);ASSERT_EQ(key(SDL_SCANCODE_V,KMOD_CTRL,true),1);
    ui::poll_window(t,window);EXPECT_EQ(ui::value(t,b),std::string(256,'x')); // repeats ignored
    ASSERT_EQ(key(SDL_SCANCODE_X,KMOD_CTRL),1);auto raw=gfx::poll(window);
    EXPECT_TRUE(raw.ui_events.empty());EXPECT_EQ(read(),"z");EXPECT_EQ(ui::value(t,b),std::string(256,'x'));
    EXPECT_THROW(ui::dispatch_events(t,0,0,std::array{gfx::UiInputEvent{gfx::UiAction::Paste}}),std::runtime_error);
    ASSERT_EQ(key(SDL_SCANCODE_TAB),1);ASSERT_EQ(key(SDL_SCANCODE_V,KMOD_CTRL),1);
    result=ui::poll_window(t,window);EXPECT_EQ(result.ui.focus,c);EXPECT_TRUE(result.ui.activations.empty());
    ASSERT_EQ(SDL_SetClipboardText(""),0); // clear only the dummy driver's synthetic content
}

TEST(GraphicsSDL2ABI, NativeUiPollBuiltinsMatchInterpreterAndVM) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;
    auto window=gfx::open_window("Raven native builtin",100,36);
    struct WindowGuard {gfx::Handle handle;~WindowGuard(){gfx::close(handle);}} guard{window};
    ASSERT_STREQ(SDL_GetCurrentVideoDriver(),"dummy");
    auto t=ui::create({D::Row,0,0,0,0,0});
    struct TreeGuard {ui::TreeHandle handle;~TreeGuard(){ui::close(handle);}} tree_guard{t};
    auto id=ui::add(t,0,{D::Leaf,0,0,1,0,0});
    ui::widget(t,id,{K::TextField,"Raven",true,false});ui::layout(t,100,36);
    gfx::poll(window);gfx::ordered_ui_input(window,true);gfx::text_input(window,true);
    const auto source="println(gfx_ui_clipboard_input("+std::to_string(window)+",true));"
        "let result=gfx_ui_poll("+std::to_string(t)+","+std::to_string(window)+");"
        "println(result.quit,result.ui_overflow,result.focus,gfx_ui_value("+std::to_string(t)+","+std::to_string(id)+"));";
    raven::Lexer lexer(source);raven::Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    auto push=[](){
        SDL_Event tab{};tab.key.type=SDL_KEYDOWN;tab.key.keysym.scancode=SDL_SCANCODE_TAB;
        SDL_Event all{};all.key.type=SDL_KEYDOWN;all.key.keysym.scancode=SDL_SCANCODE_A;all.key.keysym.mod=KMOD_CTRL;
        SDL_Event paste{};paste.key.type=SDL_KEYDOWN;paste.key.keysym.scancode=SDL_SCANCODE_V;paste.key.keysym.mod=KMOD_CTRL;
        return push_test_event(&tab)==1&&push_test_event(&all)==1&&push_test_event(&paste)==1;
    };
    ASSERT_EQ(SDL_SetClipboardText("Corvus"),0);ASSERT_TRUE(push());
    std::ostringstream ast;raven::Interpreter interpreter(ast);interpreter.interpret(statements);
    EXPECT_EQ(ast.str(),"true\nfalse false "+std::to_string(id)+" Corvus\n");
    ui::widget(t,id,{K::TextField,"Raven",true,false});ASSERT_TRUE(push());
    raven::Chunk chunk;raven::Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream vm_out;raven::VM vm(vm_out);ASSERT_EQ(vm.run(chunk),raven::InterpretResult::Ok);
    EXPECT_EQ(vm_out.str(),ast.str());
    ASSERT_EQ(SDL_SetClipboardText(""),0);
}

static_assert(SDL_WINDOWEVENT_SHOWN==sdlabi::sdl_shown && SDL_WINDOWEVENT_EXPOSED==sdlabi::sdl_exposed);
static_assert(SDL_WINDOWEVENT_MAXIMIZED==sdlabi::sdl_maximized && SDL_WINDOWEVENT_RESTORED==sdlabi::sdl_restored);
static_assert(SDL_WINDOWEVENT_CLOSE==sdlabi::sdl_close);
TEST(GraphicsSDL2ABI, IdleUiWaitPreservesFirstEventAndDoesNotHoldRegistryLocks) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;
    using Clock=std::chrono::steady_clock;using namespace std::chrono_literals;
    auto window=gfx::open_window("Raven bounded wait",100,36);
    struct WindowGuard {gfx::Handle handle;~WindowGuard(){gfx::close(handle);}} guard{window};
    auto t=ui::create({D::Row,0,0,0,0,0});
    struct TreeGuard {ui::TreeHandle handle;~TreeGuard(){ui::close(handle);}} tree_guard{t};
    auto id=ui::add(t,0,{D::Leaf,0,0,1,0,0});
    ui::widget(t,id,{K::TextField,"",true,false});ui::layout(t,100,36);ui::dispatch(t,{},1,false);
    gfx::poll(window);gfx::ordered_ui_input(window,true);gfx::text_input(window,true);
    EXPECT_THROW(ui::wait_window(t,window,-1),std::runtime_error);
    EXPECT_THROW(ui::wait_window(t,window,1001),std::runtime_error);
    // Dirty first frame must not wait for a full timeout.
    auto start=Clock::now();auto result=ui::wait_window(t,window,1000);
    EXPECT_TRUE(result.ui.redraw);EXPECT_LT(Clock::now()-start,700ms);
    ui::render(t,window);gfx::present(window);
    (void)ui::poll_window(t,window);
    ui::render(t,window);
    // Drain known startup events before measuring a clean dummy form.
    start=Clock::now();result=ui::wait_window(t,window,25);
    EXPECT_GE(Clock::now()-start,15ms);EXPECT_FALSE(result.ui.redraw);
    EXPECT_FALSE(ui::render(t,window));
    std::atomic<bool> worker_done=false;
    std::thread producer([&]{
        std::this_thread::sleep_for(20ms);
        // A worker must be able to use both registries while video waits.
        auto other=gfx::canvas(2,2);gfx::close(other);
        auto temp=ui::create({D::Leaf,0,0,0,0,0});ui::close(temp);
        SDL_Event text{};text.text.type=SDL_TEXTINPUT;std::memcpy(text.text.text,"X",2);
        worker_done=push_test_event(&text)==1;
    });
    start=Clock::now();result=ui::wait_window(t,window,1000);
    const auto elapsed=Clock::now()-start;
    producer.join();
    EXPECT_TRUE(worker_done);EXPECT_LT(elapsed,700ms);EXPECT_EQ(ui::value(t,id),"X");
    EXPECT_TRUE(result.ui.redraw);ui::render(t,window);
    result=ui::poll_window(t,window);EXPECT_EQ(ui::value(t,id),"X"); // first event processed exactly once
    ui::render(t,window);
    SDL_Event exposed{};exposed.window.type=SDL_WINDOWEVENT;exposed.window.event=SDL_WINDOWEVENT_EXPOSED;
    ASSERT_EQ(push_test_event(&exposed),1);result=ui::wait_window(t,window,1000);
    EXPECT_TRUE(result.exposed);EXPECT_FALSE(ui::render(t,window)); // present cached frame instead
    gfx::present(window);
    SDL_Event closed{};closed.window.type=SDL_WINDOWEVENT;closed.window.event=SDL_WINDOWEVENT_CLOSE;
    ASSERT_EQ(push_test_event(&closed),1);result=ui::wait_window(t,window,1000);EXPECT_TRUE(result.quit);
}

TEST(GraphicsSDL2ABI, NativeUiWaitBuiltinsMatchInterpreterAndVM) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;
    auto window=gfx::open_window("Raven wait builtin",100,36);
    struct WindowGuard {gfx::Handle handle;~WindowGuard(){gfx::close(handle);}} guard{window};
    auto t=ui::create({D::Row,0,0,0,0,0});
    struct TreeGuard {ui::TreeHandle handle;~TreeGuard(){ui::close(handle);}} tree_guard{t};
    auto id=ui::add(t,0,{D::Leaf,0,0,1,0,0});ui::widget(t,id,{K::TextField,"",true,false});
    ui::layout(t,100,36);ui::dispatch(t,{},1,false);
    gfx::poll(window);gfx::ordered_ui_input(window,true);gfx::text_input(window,true);
    const auto source="let result=gfx_ui_wait("+std::to_string(t)+","+std::to_string(window)+",10);"
        "println(result.quit,result.exposed,gfx_ui_value("+std::to_string(t)+","+std::to_string(id)+"));";
    raven::Lexer lexer(source);raven::Parser parser(lexer.tokenize());auto statements=parser.parse();ASSERT_FALSE(parser.has_error());
    auto push=[](){SDL_Event text{};text.text.type=SDL_TEXTINPUT;std::memcpy(text.text.text,"R",2);
        SDL_Event expose{};expose.window.type=SDL_WINDOWEVENT;expose.window.event=SDL_WINDOWEVENT_RESTORED;
        return push_test_event(&text)==1&&push_test_event(&expose)==1;};
    ASSERT_TRUE(push());std::ostringstream ast;raven::Interpreter interp(ast);interp.interpret(statements);
    EXPECT_EQ(ast.str(),"false true R\n");
    ui::widget(t,id,{K::TextField,"",true,false});ASSERT_TRUE(push());
    raven::Chunk chunk;raven::Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream vm_out;raven::VM vm(vm_out);ASSERT_EQ(vm.run(chunk),raven::InterpretResult::Ok);EXPECT_EQ(vm_out.str(),ast.str());
}

static_assert(sizeof(gfx::UiDamage)==sizeof(SDL_Rect));
static_assert(offsetof(gfx::UiDamage,x)==offsetof(SDL_Rect,x)&&offsetof(gfx::UiDamage,y)==offsetof(SDL_Rect,y));
static_assert(offsetof(gfx::UiDamage,width)==offsetof(SDL_Rect,w)&&offsetof(gfx::UiDamage,height)==offsetof(SDL_Rect,h));

TEST(GraphicsSDL2ABI, PartialTextureUploadMatchesCanvasAndHandlesReset) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;
    auto window=gfx::open_window("Raven partial texture verification",120,80);
    struct WindowGuard {gfx::Handle handle;~WindowGuard(){gfx::close(handle);}} guard{window};
    ASSERT_STREQ(SDL_GetCurrentVideoDriver(),"dummy");
    SDL_Window* native=nullptr;
    for(Uint32 id=1;id<=4096&&!native;++id){
        auto* candidate=SDL_GetWindowFromID(id);
        if(candidate&&std::string_view(SDL_GetWindowTitle(candidate))=="Raven partial texture verification")native=candidate;
    }
    ASSERT_NE(native,nullptr);auto* renderer=SDL_GetRenderer(native);ASSERT_NE(renderer,nullptr);
    auto t=ui::create({D::Column,0,0,0,0,0});
    struct TreeGuard {ui::TreeHandle handle;~TreeGuard(){ui::close(handle);}} tree_guard{t};
    std::array<ui::NodeId,4> ids{};
    for(auto& id:ids){id=ui::add(t,0,{D::Leaf,0,20,0,0,0});ui::widget(t,id,{K::TextField,"start",true,false});}
    ui::layout(t,120,80);ui::damage_repaint(t,true);
    auto verify=[&]{
        // The dummy software renderer retains its framebuffer, allowing
        // an actual readback of the SDL copy rather than just canvas data.
        std::vector<gfx::Color> pixels(120*80);
        ASSERT_EQ(SDL_RenderReadPixels(renderer,nullptr,SDL_PIXELFORMAT_RGBA32,pixels.data(),120*4),0);
        for(int y=0;y<80;++y)for(int x=0;x<120;++x)
            ASSERT_EQ(pixels[y*120+x],gfx::get_pixel(window,x,y))<<"x="<<x<<" y="<<y;
    };
    ui::render(t,window);gfx::present(window);verify();
    auto stats=gfx::present_stats(window);EXPECT_EQ(stats.full_uploads,1u);EXPECT_EQ(stats.last_upload_pixels,9600u);
    // Nonzero y offset, full canvas pitch, two consecutive renders before
    // presenting must accumulate both regions.
    ui::widget(t,ids[1],{K::TextField,"middle 1",true,false});ui::render(t,window);
    ui::widget(t,ids[2],{K::TextField,"middle 2",true,false});ui::render(t,window);
    gfx::present(window);verify();
    stats=gfx::present_stats(window);EXPECT_EQ(stats.partial_uploads,1u);EXPECT_EQ(stats.last_upload_pixels,4800u);
    gfx::present(window);verify();stats=gfx::present_stats(window);EXPECT_EQ(stats.skipped_uploads,1u);EXPECT_EQ(stats.last_upload_pixels,0u);
    gfx::pixel(window,119,79,{22,33,44});gfx::present(window);verify();
    stats=gfx::present_stats(window);EXPECT_EQ(stats.full_uploads,1u);EXPECT_EQ(stats.partial_uploads,2u);EXPECT_EQ(stats.last_upload_pixels,1u);
    EXPECT_TRUE(ui::render(t,window)); // automatic canvas revision invalidation
    EXPECT_EQ(ui::stats(t).last_paint_pixels,9600u);gfx::present(window);verify();
    SDL_Event reset{};reset.type=SDL_RENDER_DEVICE_RESET;ASSERT_EQ(push_test_event(&reset),1);
    gfx::poll(window);gfx::present(window);verify();
    stats=gfx::present_stats(window);EXPECT_EQ(stats.full_uploads,3u);EXPECT_EQ(stats.last_upload_pixels,9600u);
    EXPECT_EQ(stats.uploaded_pixels,3u*9600+4800+1);
}

TEST(GraphicsSDL2ABI, PresentStatsBuiltinMatchesInterpreterAndVM) {
    auto window=gfx::open_window("Raven presentation stats",32,24);
    struct WindowGuard {gfx::Handle handle;~WindowGuard(){gfx::close(handle);}} guard{window};
    gfx::present(window);
    const auto source="let s=gfx_present_stats("+std::to_string(window)+");"
        "println(s.frames,s.full_uploads,s.uploaded_pixels,s.last_upload_pixels);";
    raven::Lexer lexer(source);raven::Parser parser(lexer.tokenize());auto statements=parser.parse();ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;raven::Interpreter interp(ast);interp.interpret(statements);
    raven::Chunk chunk;raven::Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream vm_out;raven::VM vm(vm_out);ASSERT_EQ(vm.run(chunk),raven::InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"1 1 768 768\n");EXPECT_EQ(vm_out.str(),ast.str());
}

TEST(GraphicsSDL2ABI, OrderedSliderDragAndKeyboardRangeChanges) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;
    auto window=gfx::open_window("Raven slider input",101,80);
    struct WindowGuard {gfx::Handle handle;~WindowGuard(){gfx::close(handle);}} guard{window};
    auto t=ui::create({D::Column,0,0,0,0,0});
    struct TreeGuard {ui::TreeHandle handle;~TreeGuard(){ui::close(handle);}} tree_guard{t};
    auto id=ui::add(t,0,{D::Leaf,0,40,0,0,0}),p=ui::add(t,0,{D::Leaf,0,40,0,0,0});
    ui::widget(t,id,{K::Slider,"Volume",true,false});ui::widget(t,p,{K::Progress,"Status",true,false});ui::layout(t,101,80);
    gfx::poll(window);gfx::ordered_ui_input(window,true);gfx::ordered_drag_input(window,true);gfx::text_input(window,true);ui::damage_repaint(t,true);
    SDL_Event click{};click.button.type=SDL_MOUSEBUTTONDOWN;click.button.button=SDL_BUTTON_LEFT;click.button.x=50;click.button.y=10;
    ASSERT_EQ(push_test_event(&click),1);auto r=ui::poll_window(t,window);ASSERT_EQ(r.ui.changes.size(),1u);EXPECT_EQ(r.ui.changes[0].value,500);
    SDL_Event move{};move.motion.type=SDL_MOUSEMOTION;move.motion.state=SDL_BUTTON_LMASK;move.motion.x=92;move.motion.y=70;
    SDL_Event release{};release.button.type=SDL_MOUSEBUTTONUP;release.button.button=SDL_BUTTON_LEFT;release.button.x=92;release.button.y=70;
    SDL_Event left{};left.key.type=SDL_KEYDOWN;left.key.keysym.scancode=SDL_SCANCODE_LEFT;left.key.keysym.mod=KMOD_SHIFT;
    ASSERT_EQ(push_test_event(&move),1);ASSERT_EQ(push_test_event(&release),1);ASSERT_EQ(push_test_event(&left),1);
    r=ui::poll_window(t,window);ASSERT_EQ(r.ui.changes.size(),2u);
    EXPECT_EQ(r.ui.changes[0].value,1000);EXPECT_EQ(r.ui.changes[1].value,900);EXPECT_EQ(ui::number(t,id),900);
    EXPECT_EQ(ui::number(t,p),0);EXPECT_TRUE(r.ui.activations.empty());
    ui::render(t,window);gfx::present(window);
    gfx::pixel(window,0,0,{1,2,3});r=ui::poll_window(t,window);EXPECT_TRUE(r.ui.redraw);
    EXPECT_TRUE(ui::render(t,window));EXPECT_EQ(ui::stats(t).last_paint_pixels,8080u);
}

static_assert(SDL_MOUSEWHEEL==sdlabi::sdl_wheel);
static_assert(SDL_MOUSEWHEEL_FLIPPED==sdlabi::sdl_wheel_flipped);
static_assert(offsetof(SDL_MouseWheelEvent,y)==20&&offsetof(SDL_MouseWheelEvent,direction)==24);
#if SDL_VERSION_ATLEAST(2,0,18)
static_assert(offsetof(SDL_MouseWheelEvent,preciseY)==32);
#endif
#if SDL_VERSION_ATLEAST(2,26,0)
static_assert(offsetof(SDL_MouseWheelEvent,mouseX)==36&&offsetof(SDL_MouseWheelEvent,mouseY)==40);
#endif
static_assert(sizeof(SDL_version)==sizeof(sdlabi::Sdl2Version));

TEST(GraphicsSDL2ABI, NativeWheelIsOptInAndPreservesOrderedScrollCoordinates) {
    namespace ui=gfx::ui;
    auto w=gfx::open_window("Raven scroll ABI",32,24);
    struct Guard{gfx::Handle id;~Guard(){gfx::close(id);}} guard{w};
    gfx::poll(w);gfx::ordered_ui_input(w,true);
    struct LegacyEvent {gfx::UiAction action;int x,y;std::string text;};
    if(alignof(std::string)>=8&&sizeof(void*)>=8)
        EXPECT_EQ(sizeof(gfx::UiInputEvent),sizeof(LegacyEvent));
    SDL_version version{};SDL_GetVersion(&version);
    auto wheel=[](int amount,Uint32 direction,int x,int y,float precise=0.f){
        SDL_Event motion{};motion.motion.type=SDL_MOUSEMOTION;
        motion.motion.x=x;motion.motion.y=y;
        if(push_test_event(&motion)!=1)return 0;
        SDL_Event event{};event.wheel.type=SDL_MOUSEWHEEL;event.wheel.y=amount;
        event.wheel.direction=direction;
#if SDL_VERSION_ATLEAST(2,0,18)
        event.wheel.preciseY=precise;
#else
        (void)precise;
#endif
#if SDL_VERSION_ATLEAST(2,26,0)
        event.wheel.mouseX=x;event.wheel.mouseY=y;
#endif
        return push_test_event(&event);
    };
    ASSERT_EQ(wheel(-1,SDL_MOUSEWHEEL_NORMAL,10,10),1);
    EXPECT_TRUE(gfx::poll(w).ui_events.empty());
    gfx::ordered_wheel_input(w,true);
    ASSERT_EQ(wheel(-1,SDL_MOUSEWHEEL_NORMAL,10,11),1);
    ASSERT_EQ(wheel(-1,SDL_MOUSEWHEEL_FLIPPED,8,9),1);
    auto raw=gfx::poll(w);
    ASSERT_EQ(raw.ui_events.size(),2u);
    EXPECT_EQ(raw.ui_events[0].action,gfx::UiAction::Wheel);
    EXPECT_EQ(raw.ui_events[0].delta,48);EXPECT_EQ(raw.ui_events[1].delta,-48);
#if SDL_VERSION_ATLEAST(2,26,0)
    EXPECT_EQ(raw.ui_events[0].x,10);EXPECT_EQ(raw.ui_events[0].y,11);
    EXPECT_EQ(raw.ui_events[1].x,8);EXPECT_EQ(raw.ui_events[1].y,9);
#else
    const bool new_runtime=version.major==2&&version.minor>=26;
    // A newer runtime sees zero-filled coordinates in synthetic events
    // built with older headers; an older runtime uses preceding motion.
    EXPECT_EQ(raw.ui_events[0].x,new_runtime?0:10);EXPECT_EQ(raw.ui_events[0].y,new_runtime?0:11);
    EXPECT_EQ(raw.ui_events[1].x,new_runtime?0:8);EXPECT_EQ(raw.ui_events[1].y,new_runtime?0:9);
#endif
#if SDL_VERSION_ATLEAST(2,0,18)
    if(version.major==2&&(version.minor>0||version.patch>=18)){
        ASSERT_EQ(wheel(0,SDL_MOUSEWHEEL_NORMAL,4,5,-0.5f),1);
        raw=gfx::poll(w);ASSERT_EQ(raw.ui_events.size(),1u);
        EXPECT_EQ(raw.ui_events[0].delta,24);
    }
#endif
    ASSERT_EQ(wheel(std::numeric_limits<int>::min(),SDL_MOUSEWHEEL_NORMAL,2,3),1);
    raw=gfx::poll(w);ASSERT_EQ(raw.ui_events.size(),1u);
    EXPECT_EQ(raw.ui_events[0].delta,gfx::max_ui_scroll_delta);

    using D=ui::Direction;
    auto t=ui::create({D::Column,0,0,0,0,0});
    ui::scrollable(t,0,true);
    for(int i=0;i<8;++i){
        auto n=ui::add(t,0,{D::Leaf,0,16,0,0,0});
        ui::widget(t,n,{ui::WidgetKind::Button,"Row",true,false});
    }
    ui::layout(t,32,24);
    ASSERT_EQ(wheel(-1,SDL_MOUSEWHEEL_NORMAL,10,10),1);
    SDL_Event press{};press.button.type=SDL_MOUSEBUTTONDOWN;press.button.button=SDL_BUTTON_LEFT;
    press.button.x=10;press.button.y=10;
    ASSERT_EQ(push_test_event(&press),1);
    auto result=ui::poll_window(t,w);
    EXPECT_EQ(ui::scroll_info(t,0).offset,48);
    ASSERT_EQ(result.ui.activations.size(),1u);
    EXPECT_EQ(result.ui.activations[0].id,4u);
    EXPECT_EQ(result.ui.focus,4u);
    ui::close(t);
}

TEST(GraphicsSDL2ABI, RetainedScrollbarNativeDragUsesOrderedPointerEvents) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;
    auto window=gfx::open_window("Raven scrollbar",100,60);
    struct WindowGuard{gfx::Handle id;~WindowGuard(){gfx::close(id);}} guard{window};
    auto t=ui::create({D::Column,0,0,0,0,0});
    struct TreeGuard{ui::TreeHandle id;~TreeGuard(){ui::close(id);}} tree_guard{t};
    ui::scrollable(t,0,true);ui::scrollbar(t,0,true);
    for(int i=0;i<5;++i){
        auto row=ui::add(t,0,{D::Leaf,0,40,0,0,0});
        ui::widget(t,row,{K::Button,"Row",true,false});
    }
    ui::layout(t,100,60);gfx::poll(window);gfx::ordered_ui_input(window,true);gfx::ordered_drag_input(window,true);
    SDL_Event press{};press.button.type=SDL_MOUSEBUTTONDOWN;press.button.button=SDL_BUTTON_LEFT;
    press.button.x=94;press.button.y=3;
    SDL_Event move{};move.motion.type=SDL_MOUSEMOTION;move.motion.state=SDL_BUTTON_LMASK;
    move.motion.x=10;move.motion.y=100;
    SDL_Event release{};release.button.type=SDL_MOUSEBUTTONUP;release.button.button=SDL_BUTTON_LEFT;
    release.button.x=10;release.button.y=100;
    ASSERT_EQ(push_test_event(&press),1);ASSERT_EQ(push_test_event(&move),1);ASSERT_EQ(push_test_event(&release),1);
    auto r=ui::poll_window(t,window);
    EXPECT_TRUE(r.ui.activations.empty());EXPECT_EQ(ui::scroll_info(t,0).offset,140);
    press.button.x=10;press.button.y=5;
    ASSERT_EQ(push_test_event(&press),1);
    r=ui::poll_window(t,window);
    ASSERT_EQ(r.ui.activations.size(),1u);EXPECT_EQ(r.ui.activations[0].id,4u);
    EXPECT_TRUE(ui::render(t,window));gfx::present(window);
}

TEST(GraphicsSDL2ABI, NativeTabRevealsOffscreenFocusBeforeActivation) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;
    auto window=gfx::open_window("Raven keyboard reveal",80,30);
    struct WindowGuard{gfx::Handle id;~WindowGuard(){gfx::close(id);}} guard{window};
    auto t=ui::create({D::Column,0,0,0,0,0});
    struct TreeGuard{ui::TreeHandle id;~TreeGuard(){ui::close(id);}} tree_guard{t};
    ui::scrollable(t,0,true);ui::focus_reveal(t,true);
    for(int i=0;i<3;++i){
        auto row=ui::add(t,0,{D::Leaf,0,30,0,0,0});
        ui::widget(t,row,{K::Button,"Row",true,false});
    }
    ui::layout(t,80,30);gfx::poll(window);gfx::ordered_ui_input(window,true);
    SDL_Event tab{};tab.key.type=SDL_KEYDOWN;tab.key.keysym.scancode=SDL_SCANCODE_TAB;
    SDL_Event activate{};activate.key.type=SDL_KEYDOWN;activate.key.keysym.scancode=SDL_SCANCODE_RETURN;
    ASSERT_EQ(push_test_event(&tab),1);ASSERT_EQ(push_test_event(&tab),1);ASSERT_EQ(push_test_event(&activate),1);
    auto r=ui::poll_window(t,window);
    EXPECT_EQ(r.ui.focus,2u);EXPECT_EQ(ui::scroll_info(t,0).offset,30);
    ASSERT_EQ(r.ui.activations.size(),1u);EXPECT_EQ(r.ui.activations[0].id,2u);
    EXPECT_TRUE(ui::render(t,window));gfx::present(window);
}

static_assert(offsetof(SDL_WindowEvent,data1)==16 && offsetof(SDL_WindowEvent,data2)==20);
static_assert(SDL_WINDOWEVENT_RESIZED==sdlabi::sdl_resized && SDL_WINDOWEVENT_SIZE_CHANGED==sdlabi::sdl_size_changed);

TEST(GraphicsSDL2ABI, ResizableWindowRelayoutsBeforeOrderedSuffixAndRecreatesTexture) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;
    const auto window=gfx::open_window("Raven responsive form",100,30,true);
    struct WindowGuard {gfx::Handle handle;~WindowGuard(){gfx::close(handle);}} guard{window};
    auto t=ui::create({D::Row,0,0,0,0,0});
    struct TreeGuard {ui::TreeHandle handle;~TreeGuard(){ui::close(handle);}} tree_guard{t};
    auto a=ui::add(t,0,{D::Leaf,0,0,1,0,0});
    auto b=ui::add(t,0,{D::Leaf,0,0,1,0,0});
    ui::widget(t,a,{K::Button,"A",true,false});ui::widget(t,b,{K::Button,"B",true,false});
    ui::layout(t,100,30);ui::damage_repaint(t,true);
    gfx::ordered_ui_input(window,true);gfx::ordered_drag_input(window,true);
    ASSERT_TRUE(ui::render(t,window));gfx::present(window);
    ui::poll_window(t,window);
    auto click=[](int x){
        SDL_Event event{};event.button.type=SDL_MOUSEBUTTONDOWN;
        event.button.button=SDL_BUTTON_LEFT;event.button.x=x;event.button.y=10;
        return push_test_event(&event);
    };
    auto marker=[](int w,int h){
        SDL_Event event{};event.window.type=SDL_WINDOWEVENT;event.window.event=SDL_WINDOWEVENT_SIZE_CHANGED;
        event.window.data1=w;event.window.data2=h;return push_test_event(&event);
    };
    ASSERT_EQ(click(20),1); // must never activate old geometry
    gfx::request_window_size(window,200,40);
    EXPECT_EQ(gfx::canvas_size(window).width,100);
    ASSERT_EQ(marker(200,40),1);
    ASSERT_EQ(click(75),1); // now A (previously B)
    ASSERT_EQ(marker(200,40),1); // duplicate must not discard suffix
    const auto r=ui::poll_window(t,window);
    EXPECT_TRUE(r.resized);EXPECT_FALSE(r.resize_blocked);EXPECT_TRUE(r.exposed);
    EXPECT_EQ(r.width,200);EXPECT_EQ(r.height,40);
    EXPECT_EQ(ui::rect(t,a).width,100);
    ASSERT_EQ(r.ui.activations.size(),1u);
    EXPECT_EQ(r.ui.activations[0].id,a);
    EXPECT_TRUE(ui::render(t,window));gfx::present(window);
    EXPECT_EQ(gfx::present_stats(window).last_upload_pixels,8000u);
    auto next=ui::poll_window(t,window);
    EXPECT_FALSE(next.resized);EXPECT_TRUE(next.ui.activations.empty());
    gfx::request_window_size(window,60,20);
    next=ui::wait_window(t,window,20);
    EXPECT_TRUE(next.resized);EXPECT_EQ(next.width,60);EXPECT_EQ(next.height,20);
    EXPECT_EQ(ui::rect(t,b).x,30);
    EXPECT_TRUE(ui::render(t,window));gfx::present(window);
    EXPECT_EQ(gfx::present_stats(window).last_upload_pixels,1200u);
    EXPECT_THROW(gfx::request_window_size(window,4097,20),std::runtime_error);
    EXPECT_EQ(gfx::canvas_size(window).width,60);
    // Coalescing commits only the final size, one layout and one upload.
    const auto passes=ui::stats(t).layout_passes;
    gfx::request_window_size(window,80,30);ASSERT_EQ(marker(80,30),1);
    ASSERT_EQ(click(20),1);
    gfx::request_window_size(window,120,40);ASSERT_EQ(marker(120,40),1);
    ASSERT_EQ(click(90),1);
    next=ui::poll_window(t,window);
    EXPECT_TRUE(next.resized);EXPECT_EQ(next.width,120);
    EXPECT_EQ(ui::stats(t).layout_passes,passes+1);
    ASSERT_EQ(next.ui.activations.size(),1u);EXPECT_EQ(next.ui.activations[0].id,b);
    // A stale or synthetic size event cannot dictate the real geometry.
    ASSERT_EQ(marker(800,400),1);ASSERT_EQ(click(20),1);
    next=ui::poll_window(t,window);
    EXPECT_FALSE(next.resized);EXPECT_EQ(next.width,120);
    EXPECT_TRUE(next.ui.activations.empty());
}

TEST(GraphicsSDL2ABI, WindowResizeCapacityFailureAndRawSnapshotsAreBounded) {
    const auto before=gfx::canvas_resources();
    const auto window=gfx::open_window("Raven resizable resource limits",32,32,true);
    struct WindowGuard {gfx::Handle handle;~WindowGuard(){gfx::close(handle);}} guard{window};
    gfx::poll(window);
    gfx::pixel(window,1,1,{11,22,33});gfx::present(window);
    auto large1=gfx::canvas(4096,4096);
    struct CanvasGuard {gfx::Handle handle;~CanvasGuard(){gfx::close(handle);}} guard1{large1};
    // Request fits now, but a different canvas consumes the capacity before poll.
    gfx::request_window_size(window,256,256);
    auto large2=gfx::canvas(4096,4094);
    {
        CanvasGuard guard2{large2};
        const auto full=gfx::canvas_resources();
        auto result=gfx::poll(window);
        EXPECT_TRUE(result.resize_blocked);EXPECT_FALSE(result.resized);
        EXPECT_EQ(result.width,32);EXPECT_EQ(result.height,32);
        EXPECT_EQ(gfx::canvas_resources().pixel_bytes,full.pixel_bytes);
        EXPECT_EQ(gfx::get_pixel(window,1,1),(gfx::Color{11,22,33}));
        EXPECT_THROW(gfx::request_window_size(window,256,256),std::runtime_error);
    }
    gfx::poll(window);
    gfx::request_window_size(window,80,60);
    SDL_Event event{};event.button.type=SDL_MOUSEBUTTONDOWN;
    event.button.button=SDL_BUTTON_LEFT;event.button.x=10;event.button.y=10;
    ASSERT_EQ(push_test_event(&event),1);
    auto result=gfx::poll(window);
    EXPECT_TRUE(result.resized);EXPECT_FALSE(result.resize_blocked);
    EXPECT_EQ(result.mouse_pressed,0u);EXPECT_EQ(result.width,80);EXPECT_EQ(result.height,60);
    EXPECT_EQ(gfx::get_pixel(window,1,1),(gfx::Color{0,0,0}));
    gfx::present(window);
    EXPECT_EQ(gfx::present_stats(window).last_upload_pixels,4800u);
    EXPECT_EQ(gfx::canvas_resources().pixel_bytes,before.pixel_bytes+(4096u*4096u+4800u)*4);
}

TEST(GraphicsSDL2ABI, ResizableNativeUiBuiltinsMatchAstAndVm) {
    const std::string source=R"RVN(
        let w=gfx_open_resizable("Raven script",40,30);
        let t=gfx_ui_create(["column",0,0,0,0,0]);
        let n=gfx_ui_add(t,0,["leaf",0,0,1,0,0]);
        gfx_ui_widget(t,n,["button","Resize",true,false]);
        gfx_ui_layout(t,40,30);gfx_ui_input(w,true);
        gfx_ui_render(t,w,false);gfx_present(w);
        gfx_ui_poll(t,w);
        gfx_window_set_size(w,100,60);
        let r=gfx_ui_wait(t,w,10);
        println(r.resized,r.resize_blocked,r.width,r.height);
        println(gfx_ui_rect(t,n),gfx_canvas_size(w));
        println(gfx_ui_render(t,w,false));
        gfx_present(w);println(gfx_present_stats(w).last_upload_pixels);
        gfx_ui_close(t);gfx_close(w);
    )RVN";
    raven::Lexer lexer(source);raven::Parser parser(lexer.tokenize());auto statements=parser.parse();
    ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;raven::Interpreter interp(ast);interp.interpret(statements);
    raven::Chunk chunk;raven::Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements));
    std::ostringstream bytecode;raven::VM vm(bytecode);ASSERT_EQ(vm.run(chunk),raven::InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"true false 100 60\n[0, 0, 100, 60] [100, 60]\ntrue\n6000\n");
    EXPECT_EQ(bytecode.str(),ast.str());
}

TEST(GraphicsSDL2ABI, SliderNavigationDoesNotRequireNativeTextInput) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;
    auto w=gfx::open_window("Raven keyboard range",100,80);
    struct WindowGuard {gfx::Handle id;~WindowGuard(){gfx::close(id);}} guard{w};
    auto t=ui::create({D::Column,0,0,0,0,0});
    struct TreeGuard {ui::TreeHandle id;~TreeGuard(){ui::close(id);}} tree{t};
    auto s=ui::add(t,0,{D::Leaf,0,40,0,0,0}),f=ui::add(t,0,{D::Leaf,0,40,0,0,0});
    ui::widget(t,s,{K::Slider,"Volume",true,false});ui::widget(t,f,{K::TextField,"abc",true,false});ui::layout(t,100,80);
    gfx::poll(w);gfx::ordered_ui_input(w,true);gfx::text_input(w,false);ui::set_focus(t,s,false);
    const auto key=[](SDL_Scancode code,Uint16 mod=0){SDL_Event e{};e.key.type=SDL_KEYDOWN;e.key.keysym.scancode=code;e.key.keysym.mod=mod;return push_test_event(&e);};
    ASSERT_EQ(key(SDL_SCANCODE_RIGHT),1);ASSERT_EQ(key(SDL_SCANCODE_UP),1);
    ASSERT_EQ(key(SDL_SCANCODE_PAGEUP),1);ASSERT_EQ(key(SDL_SCANCODE_LEFT,KMOD_SHIFT),1);
    ASSERT_EQ(key(SDL_SCANCODE_END),1);ASSERT_EQ(key(SDL_SCANCODE_PAGEDOWN),1);
    ASSERT_EQ(key(SDL_SCANCODE_TAB),1);ASSERT_EQ(key(SDL_SCANCODE_HOME),1);
    auto r=ui::poll_window(t,w);
    const std::array<int,6> expected{10,20,120,20,1000,900};
    ASSERT_EQ(r.ui.changes.size(),expected.size());
    for(size_t i=0;i<expected.size();++i)EXPECT_EQ(r.ui.changes[i].value,expected[i]);
    EXPECT_TRUE(r.ui.activations.empty());EXPECT_EQ(r.ui.focus,f);EXPECT_EQ(ui::caret(t,f).byte,3u);
}

TEST(GraphicsSDL2ABI, MultipleWindowsKeepOrderedInputAndLifecycleIsolated) {
    struct Windows {
        std::vector<gfx::Handle> live;
        ~Windows(){for(auto id:live)gfx::close(id);}
        gfx::Handle open(const char* title,int w=40,int h=24){auto id=gfx::open_window(title,w,h);live.push_back(id);return id;}
        void close(gfx::Handle id){gfx::close(id);std::erase(live,id);}
    } windows;
    auto a=windows.open("Raven multi A"),b=windows.open("Raven multi B",36,28);
    const auto find_id=[](std::string_view title){
        for(Uint32 id=1;id<=1024;++id)if(auto* w=SDL_GetWindowFromID(id))
            if(title==SDL_GetWindowTitle(w))return id;
        return Uint32{0};
    };
    const auto id1=find_id("Raven multi A"),id2=find_id("Raven multi B");
    ASSERT_NE(id1,0u);ASSERT_NE(id2,0u);ASSERT_NE(id1,id2);
    for(auto w:{a,b}){gfx::ordered_ui_input(w,true);gfx::text_input(w,true);gfx::poll(w);}
    gfx::clear(a,{1,2,3});gfx::clear(b,{4,5,6});gfx::present(a);gfx::present(b);
    EXPECT_EQ(gfx::get_pixel(a,0,0).r,1);EXPECT_EQ(gfx::get_pixel(b,0,0).r,4);
    auto key=[](Uint32 id,SDL_Scancode code){
        SDL_Event e{};e.key.type=SDL_KEYDOWN;e.key.windowID=id;e.key.keysym.scancode=code;return push_test_event(&e);
    };
    auto text=[](Uint32 id,const char* value){
        SDL_Event e{};e.text.type=SDL_TEXTINPUT;e.text.windowID=id;
        std::strncpy(e.text.text,value,sizeof(e.text.text)-1);return push_test_event(&e);
    };
    auto has=[](const gfx::Input& in,std::string_view s){
        return std::any_of(in.ui_events.begin(),in.ui_events.end(),[&](const auto& e){return e.action==gfx::UiAction::Insert&&e.text==s;});
    };
    ASSERT_EQ(text(id2,"other"),1);ASSERT_EQ(key(id2,SDL_SCANCODE_A),1);
    ASSERT_EQ(text(id1,"mine"),1);ASSERT_EQ(key(id1,SDL_SCANCODE_B),1);
    auto aa=gfx::poll(a),bb=gfx::poll(b);
    EXPECT_TRUE(has(aa,"mine"));EXPECT_FALSE(has(aa,"other"));EXPECT_TRUE(gfx::key_pressed(a,"B"));EXPECT_FALSE(gfx::key_pressed(a,"A"));
    EXPECT_TRUE(has(bb,"other"));EXPECT_FALSE(has(bb,"mine"));EXPECT_TRUE(gfx::key_pressed(b,"A"));EXPECT_FALSE(gfx::key_pressed(b,"B"));
    ASSERT_EQ(text(id2,"retained"),1);ASSERT_EQ(text(id1,"discard"),1);
    gfx::text_input(a,false);EXPECT_TRUE(has(gfx::poll(b),"retained"));EXPECT_FALSE(has(gfx::poll(a),"discard"));
    for(std::size_t i=0;i<gfx::max_pending_window_events+1;++i)ASSERT_EQ(key(id1,SDL_SCANCODE_C),1);
    ASSERT_EQ(text(id2,"survives"),1);bb=gfx::poll(b);EXPECT_TRUE(has(bb,"survives"));EXPECT_FALSE(bb.ui_overflow);
    aa=gfx::poll(a);EXPECT_TRUE(aa.ui_overflow);EXPECT_TRUE(aa.ui_events.empty());EXPECT_FALSE(gfx::key_pressed(a,"C"));
    ASSERT_EQ(key(id1,SDL_SCANCODE_D),1);aa=gfx::poll(a);EXPECT_FALSE(aa.ui_overflow);EXPECT_TRUE(gfx::key_pressed(a,"D"));
    SDL_Event close{};close.window.type=SDL_WINDOWEVENT;close.window.windowID=id1;close.window.event=SDL_WINDOWEVENT_CLOSE;
    ASSERT_EQ(push_test_event(&close),1);
    SDL_Event reset{};reset.type=SDL_RENDER_TARGETS_RESET;ASSERT_EQ(push_test_event(&reset),1);
    bb=gfx::poll(b);aa=gfx::poll(a);EXPECT_FALSE(bb.quit);EXPECT_TRUE(aa.quit);EXPECT_TRUE(bb.exposed);EXPECT_TRUE(aa.exposed);
    gfx::present(a);gfx::present(b);EXPECT_EQ(gfx::present_stats(a).full_uploads,2u);EXPECT_EQ(gfx::present_stats(b).full_uploads,2u);
    ASSERT_EQ(text(id2,"after"),1);gfx::poll(a);windows.close(a);
    EXPECT_TRUE(has(gfx::poll(b),"after"));
    auto c=windows.open("Raven multi C",20,20);gfx::ordered_ui_input(c,true);gfx::poll(c);
    SDL_Event quit{};quit.type=SDL_QUIT;ASSERT_EQ(push_test_event(&quit),1);EXPECT_TRUE(gfx::poll(c).quit);EXPECT_TRUE(gfx::poll(b).quit);
    windows.close(c);windows.close(b);
    EXPECT_EQ(gfx::canvas_resources().count,0u);
    for(std::size_t i=0;i<gfx::max_graphics_windows;++i)windows.open("cap",10,10);
    EXPECT_THROW(gfx::open_window("too many",10,10),std::runtime_error);
}

TEST(GraphicsSDL2ABI, RadioArrowNavigationWithAndWithoutTextInput) {
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;
    auto w=gfx::open_window("Radio controls",100,80);
    auto t=ui::create({D::Column,0,0,0,0,0});
    struct Guard {gfx::Handle w;ui::TreeHandle t;~Guard(){ui::close(t);gfx::close(w);}} guard{w,t};
    auto a=ui::add(t,0,{D::Leaf,0,40,0,0,0}),b=ui::add(t,0,{D::Leaf,0,40,0,0,0});
    ui::widget(t,a,{K::Radio,"A",true,true});ui::widget(t,b,{K::Radio,"B",true,false});ui::layout(t,100,80);
    gfx::ordered_ui_input(w,true);gfx::poll(w);ui::set_focus(t,a,false);
    auto key=[](SDL_Scancode code){SDL_Event e{};e.key.type=SDL_KEYDOWN;e.key.keysym.scancode=code;return push_test_event(&e);};
    ASSERT_EQ(key(SDL_SCANCODE_RIGHT),1);auto r=ui::poll_window(t,w);EXPECT_EQ(r.ui.focus,b);EXPECT_TRUE(ui::checked(t,b));EXPECT_FALSE(ui::checked(t,a));
    gfx::text_input(w,true);ASSERT_EQ(key(SDL_SCANCODE_LEFT),1);r=ui::poll_window(t,w);EXPECT_EQ(r.ui.focus,a);EXPECT_TRUE(ui::checked(t,a));
}

TEST(GraphicsSDL2ABI, SpriteBatchUsesExactPartialPresentationWithoutNoopDamage) {
    auto w=gfx::open_window("Sprite atlas damage",64,48);
    auto src=gfx::canvas(2,2);
    struct Guard{gfx::Handle w,src;~Guard(){gfx::close(src);gfx::close(w);}} guard{w,src};
    gfx::clear(src,{230,90,50,128});gfx::present(w);const auto before=gfx::present_stats(w);
    gfx::blit_sprites(w,src,std::array{gfx::Sprite{0,0,2,2,5,6,3,4}});
    gfx::present(w);const auto after=gfx::present_stats(w);
    EXPECT_EQ(after.partial_uploads,before.partial_uploads+1);EXPECT_EQ(after.last_upload_pixels,12u);
    const auto revision=gfx::canvas_revision(w);
    gfx::blit_sprites(w,src,std::array{gfx::Sprite{0,0,2,2,0,0,4,4,0}});gfx::present(w);
    EXPECT_EQ(gfx::canvas_revision(w),revision);EXPECT_EQ(gfx::present_stats(w).skipped_uploads,after.skipped_uploads+1);
}

TEST(GraphicsSDL2ABI, BoundedAudioQueueRunsAlongsideWindow){
    namespace a=raven::audio;
    using S=a::detail::SdlAudioSpec;
    static_assert(sizeof(S)==sizeof(SDL_AudioSpec));
    static_assert(alignof(S)==alignof(SDL_AudioSpec));
    static_assert(offsetof(S,freq)==offsetof(SDL_AudioSpec,freq));
    static_assert(offsetof(S,samples)==offsetof(SDL_AudioSpec,samples));
    static_assert(offsetof(S,callback)==offsetof(SDL_AudioSpec,callback));
    static_assert(offsetof(S,userdata)==offsetof(SDL_AudioSpec,userdata));
    ASSERT_TRUE(a::device_available());auto window=gfx::open_window("SDL dummy audio test",32,24);
    struct Guard{gfx::Handle h;~Guard(){gfx::close(h);}} guard{window};
    const auto audio=a::open(true);struct AudioGuard{a::Handle h;~AudioGuard(){a::close(h);}} close{audio};
    EXPECT_TRUE(a::stats(audio).native);EXPECT_EQ(a::pump(audio),0);
    auto c=a::add_clip(audio,{48000,1,{0,100,0,-100}});auto v=a::play(audio,c,1000,0,true);
    EXPECT_EQ(a::pump(audio),a::device_queue_frames);EXPECT_LE(a::stats(audio).queued_frames,a::device_queue_frames);
    for(int i=0;i<20;++i){a::pump(audio);EXPECT_LE(a::stats(audio).queued_frames,a::device_queue_frames);gfx::poll(window);}
    EXPECT_TRUE(a::stop(audio,v));EXPECT_EQ(a::pump(audio),0);EXPECT_THROW(a::render(audio,2),std::runtime_error);
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
    while(a::stats(audio).running&&std::chrono::steady_clock::now()<deadline){
        a::pump(audio);std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    EXPECT_FALSE(a::stats(audio).running);EXPECT_EQ(a::stats(audio).queued_frames,0);
    auto next=a::play(audio,c,1000,0,true);EXPECT_EQ(a::pump(audio),a::device_queue_frames);
    EXPECT_TRUE(a::stats(audio).running);EXPECT_TRUE(a::stop(audio,next));
}

TEST(GraphicsSDL2ABI, VirtualGamepadsPreserveWindowEventsAndStableHotplugIdentity) {
#if SDL_VERSION_ATLEAST(2,0,14)
    SDL_SetMainReady();
    ASSERT_EQ(SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER),0);
    struct SubsystemGuard{~SubsystemGuard(){SDL_QuitSubSystem(SDL_INIT_GAMECONTROLLER);}} subsystem;
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS,"1");
    ASSERT_TRUE(gfx::gamepads_available());
    ASSERT_TRUE(gfx::gamepads_open());
    struct PadGuard{~PadGuard(){gfx::gamepads_close();}} padguard;
    EXPECT_FALSE(gfx::gamepads_open());
    if(gfx::gamepads_poll().count)GTEST_SKIP()<<"Virtual-only test requires no attached physical controllers.";
    const auto window=gfx::open_window("SDL gamepad ABI test",32,24);
    struct WindowGuard{gfx::Handle h;~WindowGuard(){gfx::close(h);}} windowguard{window};
    struct Virtuals {
        std::vector<std::pair<SDL_JoystickID,SDL_Joystick*>> devices;
        SDL_JoystickID add(){
            int index=SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER,SDL_CONTROLLER_AXIS_MAX,SDL_CONTROLLER_BUTTON_MAX,1);
            if(index<0)throw std::runtime_error(SDL_GetError());
            auto* joy=SDL_JoystickOpen(index);
            if(!joy){SDL_JoystickDetachVirtual(index);throw std::runtime_error(SDL_GetError());}
            const auto id=SDL_JoystickInstanceID(joy);devices.emplace_back(id,joy);return id;
        }
        void remove(SDL_JoystickID id){
            for(auto it=devices.begin();it!=devices.end();++it)if(it->first==id){
                SDL_JoystickClose(it->second);devices.erase(it);
                for(int i=0;i<SDL_NumJoysticks();++i)if(SDL_JoystickGetDeviceInstanceID(i)==id){SDL_JoystickDetachVirtual(i);break;}
                return;
            }
        }
        ~Virtuals(){while(!devices.empty())remove(devices.back().first);}
    } virtuals;
    const auto first=virtuals.add();
    const auto get=[&](const gfx::GamepadSnapshot& snapshot,SDL_JoystickID id){
        const auto it=std::find_if(snapshot.pads.begin(),snapshot.pads.begin()+snapshot.count,[&](const auto& pad){return pad.id==id;});
        if(it==snapshot.pads.begin()+snapshot.count)throw std::runtime_error("Missing virtual controller.");
        return *it;
    };
    auto a=get(gfx::gamepads_poll(),first);
    EXPECT_EQ(a.buttons,0u);EXPECT_EQ(a.pressed,0u);
    auto* joy=virtuals.devices.front().second;
    ASSERT_EQ(SDL_JoystickSetVirtualAxis(joy,SDL_CONTROLLER_AXIS_LEFTX,-12345),0);
    ASSERT_EQ(SDL_JoystickSetVirtualAxis(joy,SDL_CONTROLLER_AXIS_LEFTY,23456),0);
    ASSERT_EQ(SDL_JoystickSetVirtualButton(joy,SDL_CONTROLLER_BUTTON_A,1),0);
    ASSERT_EQ(SDL_JoystickSetVirtualButton(joy,SDL_CONTROLLER_BUTTON_DPAD_RIGHT,1),0);
    SDL_Event key{};key.type=SDL_KEYDOWN;key.key.type=SDL_KEYDOWN;key.key.state=SDL_PRESSED;key.key.keysym.scancode=SDL_SCANCODE_SPACE;
    ASSERT_EQ(push_test_event(&key),1);
    auto b=get(gfx::gamepads_poll(),first);
    constexpr std::uint32_t mask=(1u<<SDL_CONTROLLER_BUTTON_A)|(1u<<SDL_CONTROLLER_BUTTON_DPAD_RIGHT);
    EXPECT_EQ(b.axes[0],-12345);EXPECT_EQ(b.axes[1],23456);
    EXPECT_EQ(b.buttons,mask);EXPECT_EQ(b.pressed,mask);EXPECT_EQ(b.released,0u);
    EXPECT_EQ(get(gfx::gamepads_poll(),first).pressed,0u);
    gfx::poll(window);EXPECT_TRUE(gfx::key_pressed(window,"Space"));
    ASSERT_EQ(SDL_JoystickSetVirtualButton(joy,SDL_CONTROLLER_BUTTON_A,0),0);
    const auto c=get(gfx::gamepads_poll(),first);
    EXPECT_EQ(c.released,1u<<SDL_CONTROLLER_BUTTON_A);EXPECT_EQ(c.pressed,0u);
    EXPECT_EQ(get(gfx::gamepads_poll(),first).released,0u);
    const auto src="let found=false;for p in gfx_gamepads_poll().pads{if p[0]=="+std::to_string(first)+
        "{println(p[1][0],p[1][1],p[2],p[3],p[4]);found=true;}}println(found);";
    raven::Lexer lex(src);raven::Parser parser(lex.tokenize());auto statements=parser.parse();ASSERT_FALSE(parser.has_error());
    std::ostringstream ast;{raven::Interpreter interpreter(ast);interpreter.interpret(statements);}
    raven::Chunk chunk;raven::Compiler compiler(chunk);ASSERT_TRUE(compiler.compile(statements))<<compiler.error_message();
    std::ostringstream bytecode;raven::VM vm(bytecode);ASSERT_EQ(vm.run(chunk),raven::InterpretResult::Ok);
    EXPECT_EQ(ast.str(),"-12345 23456 16384 0 0\ntrue\n");EXPECT_EQ(bytecode.str(),ast.str());
    std::array<SDL_JoystickID,4> more{};for(auto& id:more)id=virtuals.add();
    auto full=gfx::gamepads_poll();EXPECT_EQ(full.count,gfx::max_gamepads);EXPECT_TRUE(full.overflow);
    EXPECT_TRUE(std::is_sorted(full.pads.begin(),full.pads.begin()+full.count,[](const auto& x,const auto& y){return x.id<y.id;}));
    virtuals.remove(first);
    auto replaced=gfx::gamepads_poll();EXPECT_EQ(replaced.count,gfx::max_gamepads);
    EXPECT_TRUE(std::none_of(replaced.pads.begin(),replaced.pads.begin()+replaced.count,[&](const auto& p){return p.id==first;}));
    for(auto id:more)EXPECT_EQ(get(replaced,id).id,id);
    bool rejected=false;std::thread worker([&]{try{gfx::gamepads_poll();}catch(const std::runtime_error&){rejected=true;}});
    worker.join();EXPECT_TRUE(rejected);
    EXPECT_TRUE(gfx::gamepads_close());EXPECT_FALSE(gfx::gamepads_close());EXPECT_TRUE(SDL_WasInit(SDL_INIT_GAMECONTROLLER));
    EXPECT_THROW(gfx::gamepads_poll(),std::runtime_error);
    gfx::poll(window); // The independent video subsystem remains usable.
#else
    GTEST_SKIP()<<"SDL virtual controllers require development headers >= 2.0.14.";
#endif
}

TEST(GraphicsSDL2ABI, RotatedSpritesUploadOnlyCoveredBoundingRectangle) {
    auto window=gfx::open_window("Rotated sprite damage",64,64);auto source=gfx::canvas(4,3);
    struct Guard{gfx::Handle w,s;~Guard(){gfx::close(s);gfx::close(w);}} guard{window,source};
    gfx::clear(window,{0,0,0});gfx::clear(source,{255,10,10});gfx::present(window);
    const auto old=gfx::present_stats(window);const auto revision=gfx::canvas_revision(window);
    const std::array<gfx::RotatedSprite,1> commands{{{{0,0,4,3,20,20,12,6},31}}};
    gfx::blit_rotated_sprites(window,source,commands);EXPECT_EQ(gfx::canvas_revision(window),revision+1);
    int left=64,right=-1,top=64,bottom=-1;
    for(int y=0;y<64;++y)for(int x=0;x<64;++x)if(gfx::get_pixel(window,x,y).r){left=std::min(left,x);right=std::max(right,x);top=std::min(top,y);bottom=std::max(bottom,y);}
    ASSERT_LE(left,right);ASSERT_LE(top,bottom);gfx::present(window);
    auto now=gfx::present_stats(window);
    EXPECT_EQ(now.partial_uploads,old.partial_uploads+1);
    EXPECT_EQ(now.last_upload_pixels,static_cast<std::uint64_t>(right-left+1)*(bottom-top+1));
}

TEST(GraphicsSDL2ABI, ExplicitPresentationModeAndActualRendererInfo){
    auto c=gfx::canvas(16,16);auto headless=gfx::renderer_info(c);EXPECT_FALSE(headless.window);EXPECT_FALSE(headless.available);gfx::close(c);
    const auto w=gfx::open_window("Raven software presentation",32,24,false,gfx::RendererMode::Software);
    struct Guard{gfx::Handle w;~Guard(){gfx::close(w);}} guard{w};
    auto info=gfx::renderer_info(w);ASSERT_TRUE(info.window);ASSERT_TRUE(info.available);
    EXPECT_TRUE(info.software);EXPECT_FALSE(info.accelerated);EXPECT_FALSE(info.name.empty());
    gfx::clear(w,{20,30,40,255});gfx::present(w);EXPECT_EQ(gfx::present_stats(w).frames,1u);
}

TEST(GraphicsSDL2ABI, DisjointPartialUploadsAvoidLargeUnionAndReadBackExactly){
    auto w=gfx::open_window("Raven disjoint damage",200,120,false,gfx::RendererMode::Software);
    auto atlas=gfx::canvas(4,4);struct Guard{gfx::Handle w,a;~Guard(){gfx::close(a);gfx::close(w);}} guard{w,atlas};
    gfx::clear(w,{5,8,11,255});gfx::clear(atlas,{231,84,47,255});gfx::present(w);
    std::array<gfx::Sprite,1> a{{{0,0,4,4,2,3,4,4,255}}},b{{{0,0,4,4,190,110,4,4,255}}};
    gfx::blit_sprites(w,atlas,a);gfx::blit_sprites(w,atlas,b);gfx::present(w);
    const auto stats=gfx::present_stats(w);EXPECT_EQ(stats.partial_uploads,1u);EXPECT_EQ(stats.last_upload_pixels,32u);EXPECT_EQ(stats.last_upload_rectangles,2u);
    SDL_Window* native=nullptr;for(Uint32 id=1;id<=4096&&!native;++id){auto* c=SDL_GetWindowFromID(id);if(c&&std::string_view(SDL_GetWindowTitle(c))=="Raven disjoint damage")native=c;}
    ASSERT_NE(native,nullptr);auto* renderer=SDL_GetRenderer(native);ASSERT_NE(renderer,nullptr);
    std::vector<gfx::Color> pixels(200*120);ASSERT_EQ(SDL_RenderReadPixels(renderer,nullptr,SDL_PIXELFORMAT_RGBA32,pixels.data(),200*4),0);
    for(int y=0;y<120;++y)for(int x=0;x<200;++x)ASSERT_EQ(pixels[y*200+x],gfx::get_pixel(w,x,y));
    gfx::present(w);EXPECT_EQ(gfx::present_stats(w).last_upload_rectangles,0u);
}

TEST(GraphicsSDL2ABI, MultiWidgetDamagePaintAndUploadStayDisjoint){
    namespace ui=gfx::ui;using D=ui::Direction;using K=ui::WidgetKind;
    auto w=gfx::open_window("Raven multiple widget damage",200,120,false,gfx::RendererMode::Software);
    auto t=ui::create({D::Column,0,0,0,0,0});struct Guard{gfx::Handle w;ui::TreeHandle t;~Guard(){ui::close(t);gfx::close(w);}} guard{w,t};
    std::array<ui::NodeId,6> ids{};for(auto& id:ids){id=ui::add(t,0,{D::Leaf,0,20,0,0,0});ui::widget(t,id,{K::TextField,"start",true,false});}
    ui::layout(t,200,120);ui::damage_repaint(t,true);ui::multi_damage_repaint(t,true);ui::render(t,w);gfx::present(w);
    ui::widget(t,ids.front(),{K::TextField,"first",true,false});ui::widget(t,ids.back(),{K::TextField,"last",true,false});
    const auto rev=gfx::canvas_revision(w);ASSERT_TRUE(ui::render(t,w));EXPECT_EQ(gfx::canvas_revision(w),rev+1);
    EXPECT_EQ(ui::stats(t).last_paint_pixels,8000u);gfx::present(w);auto stats=gfx::present_stats(w);
    EXPECT_EQ(stats.last_upload_pixels,8000u);EXPECT_EQ(stats.last_upload_rectangles,2u);
    SDL_Window* native=nullptr;for(Uint32 id=1;id<=4096&&!native;++id){auto* c=SDL_GetWindowFromID(id);if(c&&std::string_view(SDL_GetWindowTitle(c))=="Raven multiple widget damage")native=c;}
    ASSERT_NE(native,nullptr);auto* renderer=SDL_GetRenderer(native);ASSERT_NE(renderer,nullptr);
    std::vector<gfx::Color> pixels(200*120);ASSERT_EQ(SDL_RenderReadPixels(renderer,nullptr,SDL_PIXELFORMAT_RGBA32,pixels.data(),200*4),0);
    for(int y=0;y<120;++y)for(int x=0;x<200;++x)ASSERT_EQ(pixels[y*200+x],gfx::get_pixel(w,x,y));
}

TEST(GraphicsSDL2ABI, ImmediatePrimitiveDamageClipsAndReadsBackExactly){
    auto w=gfx::open_window("Raven primitive damage",120,80,false,gfx::RendererMode::Software);
    struct Guard{gfx::Handle w;~Guard(){gfx::close(w);}} guard{w};
    gfx::clear(w,{4,7,9});gfx::present(w);const auto rev=gfx::canvas_revision(w);
    gfx::pixel(w,100,70,{200,10,30});
    gfx::rectangle(w,-2,5,8,4,{80,120,150});
    gfx::line(w,60,20,66,20,{30,210,40});
    gfx::line(w,-20,-10,-10,-5,{255,0,0});
    gfx::rectangle(w,0,0,0,30,{255,0,0});gfx::pixel(w,-1,0,{255,0,0});
    EXPECT_THROW(gfx::rectangle(w,0,0,-1,2,{0,0,0}),std::runtime_error);
    EXPECT_EQ(gfx::canvas_revision(w),rev+3);gfx::present(w);
    const auto stats=gfx::present_stats(w);EXPECT_EQ(stats.partial_uploads,1u);EXPECT_EQ(stats.last_upload_pixels,32u);EXPECT_EQ(stats.last_upload_rectangles,3u);
    SDL_Window* native=nullptr;for(Uint32 id=1;id<=4096&&!native;++id){auto* c=SDL_GetWindowFromID(id);if(c&&std::string_view(SDL_GetWindowTitle(c))=="Raven primitive damage")native=c;}
    ASSERT_NE(native,nullptr);auto* renderer=SDL_GetRenderer(native);ASSERT_NE(renderer,nullptr);
    std::vector<gfx::Color> pixels(120*80);ASSERT_EQ(SDL_RenderReadPixels(renderer,nullptr,SDL_PIXELFORMAT_RGBA32,pixels.data(),120*4),0);
    for(int y=0;y<80;++y)for(int x=0;x<120;++x)ASSERT_EQ(pixels[y*120+x],gfx::get_pixel(w,x,y));
    gfx::present(w);EXPECT_EQ(gfx::present_stats(w).last_upload_pixels,0u);
}

TEST(GraphicsSDL2ABI, DirectTextDamageMatchesActualReadbackAndInkBounds){
    auto w=gfx::open_window("Raven text upload",200,80,false,gfx::RendererMode::Software);
    struct Guard{gfx::Handle w;~Guard(){gfx::close(w);}} guard{w};
    gfx::clear(w,{0,0,0});gfx::present(w);
    const auto rev=gfx::canvas_revision(w);gfx::text(w,100,20,"Raven",2,{255,255,255});
    EXPECT_EQ(gfx::canvas_revision(w),rev+1);
    gfx::text(w,0,0,"   ",1,{255,255,255});EXPECT_EQ(gfx::canvas_revision(w),rev+1);
    int l=200,t=80,r=-1,b=-1;
    for(int y=0;y<80;++y)for(int x=0;x<200;++x)if(gfx::get_pixel(w,x,y).r){l=std::min(l,x);t=std::min(t,y);r=std::max(r,x);b=std::max(b,y);}
    ASSERT_LE(l,r);ASSERT_LE(t,b);gfx::present(w);
    EXPECT_EQ(gfx::present_stats(w).partial_uploads,1u);
    EXPECT_EQ(gfx::present_stats(w).last_upload_pixels,static_cast<std::uint64_t>(r-l+1)*(b-t+1));
    SDL_Window* native=nullptr;for(Uint32 id=1;id<=4096&&!native;++id){auto* c=SDL_GetWindowFromID(id);if(c&&std::string_view(SDL_GetWindowTitle(c))=="Raven text upload")native=c;}
    ASSERT_NE(native,nullptr);auto* renderer=SDL_GetRenderer(native);ASSERT_NE(renderer,nullptr);
    std::vector<gfx::Color> pixels(200*80);ASSERT_EQ(SDL_RenderReadPixels(renderer,nullptr,SDL_PIXELFORMAT_RGBA32,pixels.data(),200*4),0);
    for(int y=0;y<80;++y)for(int x=0;x<200;++x)ASSERT_EQ(pixels[y*200+x],gfx::get_pixel(w,x,y));
}

TEST(GraphicsSDL2ABI, DirectScalableTextUsesClippedGlyphDamage){
    const auto* path=std::getenv("RAVEN_TEST_FONT");if(!path||!*path)GTEST_SKIP()<<"Set RAVEN_TEST_FONT";
    ASSERT_TRUE(gfx::font::available());auto font=gfx::font::load(path,20);
    auto w=gfx::open_window("Raven scalable text damage",240,100,false,gfx::RendererMode::Software);
    struct Guard{gfx::Handle w;gfx::font::Handle f;~Guard(){gfx::close(w);gfx::font::close(f);}} guard{w,font};
    gfx::clear(w,{0,0,0});gfx::present(w);const auto rev=gfx::canvas_revision(w);
    gfx::font_text(w,font,72,20,"Raven",{250,240,230});
    EXPECT_EQ(gfx::canvas_revision(w),rev+1);
    gfx::font_text(w,font,0,0,"   ",{250,240,230});
    gfx::font_text(w,font,std::numeric_limits<int>::min(),0,"Raven",{250,240,230});
    EXPECT_THROW(gfx::font_text(w,font,0,0,"\xc0\x80",{250,240,230}),std::runtime_error);
    EXPECT_EQ(gfx::canvas_revision(w),rev+1);gfx::present(w);
    const auto stats=gfx::present_stats(w);EXPECT_EQ(stats.partial_uploads,1u);EXPECT_GT(stats.last_upload_pixels,0u);EXPECT_LT(stats.last_upload_pixels,240u*100u);
    SDL_Window* native=nullptr;for(Uint32 id=1;id<=4096&&!native;++id){auto* c=SDL_GetWindowFromID(id);if(c&&std::string_view(SDL_GetWindowTitle(c))=="Raven scalable text damage")native=c;}
    ASSERT_NE(native,nullptr);auto* renderer=SDL_GetRenderer(native);ASSERT_NE(renderer,nullptr);
    std::vector<gfx::Color> pixels(240*100);ASSERT_EQ(SDL_RenderReadPixels(renderer,nullptr,SDL_PIXELFORMAT_RGBA32,pixels.data(),240*4),0);
    for(int y=0;y<100;++y)for(int x=0;x<240;++x)ASSERT_EQ(pixels[y*240+x],gfx::get_pixel(w,x,y));
}
