#pragma once
#include "raven/graphics/engine.hpp"
#include "raven/value.hpp"
#include <utility>
#include <memory>
#include <unordered_map>
#include <vector>
namespace raven::graphics::script_input {
// Consume this poll's owned snapshot. Every row has a known final size;
// retain exact key/event values while avoiding repeated vector growth
// and extra copies of typed text.
inline Value poll_value(Input input){
    auto result=std::make_shared<std::unordered_map<std::string,Value>>();result->reserve(19);
    (*result)["quit"]=Value(input.quit);(*result)["exposed"]=Value(input.exposed);
    (*result)["resized"]=Value(input.resized);(*result)["resize_blocked"]=Value(input.resize_blocked);
    (*result)["width"]=Value(input.width);(*result)["height"]=Value(input.height);
    (*result)["mouse_x"]=Value(static_cast<double>(input.mouse_x));
    (*result)["mouse_y"]=Value(static_cast<double>(input.mouse_y));
    (*result)["mouse_buttons"]=Value(static_cast<double>(input.mouse_buttons));
    (*result)["mouse_pressed"]=Value(static_cast<double>(input.mouse_pressed));
    (*result)["mouse_released"]=Value(static_cast<double>(input.mouse_released));
    (*result)["left_press_x"]=Value(static_cast<double>(input.left_press_x));
    (*result)["left_press_y"]=Value(static_cast<double>(input.left_press_y));
    (*result)["left_release_x"]=Value(static_cast<double>(input.left_release_x));
    (*result)["left_release_y"]=Value(static_cast<double>(input.left_release_y));
    auto events=std::make_shared<std::vector<Value>>();
    events->reserve(input.text_events.size());
    for(auto& event:input.text_events){
        auto entry=std::make_shared<std::vector<Value>>();
        entry->reserve(2);entry->emplace_back(static_cast<double>(event.action));
        entry->emplace_back(std::move(event.text));events->emplace_back(entry);
    }
    (*result)["text_events"]=Value(events);
    (*result)["text_overflow"]=Value(input.text_overflow);
    auto ordered=std::make_shared<std::vector<Value>>();
    ordered->reserve(input.ui_events.size());
    for(auto& e:input.ui_events){
        auto entry=std::make_shared<std::vector<Value>>();
        entry->reserve(e.action==graphics::UiAction::Wheel?5:4);entry->emplace_back(static_cast<double>(e.action));
        entry->emplace_back(static_cast<double>(e.x));entry->emplace_back(static_cast<double>(e.y));
        entry->emplace_back(std::move(e.text));
        if(e.action==graphics::UiAction::Wheel)entry->emplace_back(static_cast<double>(e.delta));
        ordered->emplace_back(entry);
    }
    (*result)["ui_events"]=Value(ordered);
    (*result)["ui_overflow"]=Value(input.ui_overflow);
    return Value(result);
}
}
