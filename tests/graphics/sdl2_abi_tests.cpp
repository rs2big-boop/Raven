// This test deliberately uses SDL2's actual development headers while the
// production renderer continues to dynamically load a header-free ABI subset.
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <gtest/gtest.h>
#include <cstddef>

#include "raven/graphics/engine.hpp"
#include "raven/graphics/sdl2_events.hpp"

namespace gfx = raven::graphics;
namespace sdlabi = raven::graphics::detail;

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
    gfx::poll(window);
    const auto key=[&](Uint32 type,SDL_Scancode scancode,bool repeat=false){
        SDL_Event event{};
        event.key.type=type;
        event.key.state=type==SDL_KEYDOWN?SDL_PRESSED:SDL_RELEASED;
        event.key.repeat=repeat;
        event.key.keysym.scancode=scancode;
        return SDL_PushEvent(&event);
    };
    const auto button=[&](Uint32 type,Uint8 index,int x,int y){
        SDL_Event event{};
        event.button.type=type;
        event.button.state=type==SDL_MOUSEBUTTONDOWN?SDL_PRESSED:SDL_RELEASED;
        event.button.button=index;
        event.button.x=x;
        event.button.y=y;
        return SDL_PushEvent(&event);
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
        return SDL_PushEvent(&e);
    };
    auto key=[&](SDL_Scancode scancode){
        SDL_Event e{};e.key.type=SDL_KEYDOWN;e.key.keysym.scancode=scancode;e.key.repeat=1;
        return SDL_PushEvent(&e);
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
