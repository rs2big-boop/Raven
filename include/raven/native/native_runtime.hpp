#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <functional>
#include <exception>
#include <initializer_list>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "raven/value.hpp"
#include "raven/interpreter.hpp"
#include "raven/platform/env.hpp"
#include "raven/platform/filesystem.hpp"
#include "raven/runtime/iteration.hpp"
#include "raven/runtime/declared_type.hpp"
#include "raven/runtime/collection_access.hpp"
#include "raven/runtime/type_check.hpp"
#include "raven/runtime/core_builtin.hpp"
#include "raven/runtime/memory/cycle_collector.hpp"

namespace raven::native::rt {

inline Interpreter& get_interpreter() {
    static std::ostringstream* null_out = new std::ostringstream();
    static Interpreter* interp = []() {
        auto* it = new Interpreter(*null_out);
        auto env_path = platform::find_env_file(".");
        if (env_path) {
            platform::load_env_file(*env_path);
        }
        return it;
    }();
    return *interp;
}

inline void init(int argc, char* argv[]) {
    auto& interp = get_interpreter();
    auto args_vec = std::make_shared<std::vector<Value>>();
    for (int i = 0; i < argc; ++i) {
        args_vec->push_back(Value(std::string(argv[i])));
    }
    interp.globals()->define("args", Value(args_vec));
    auto env_path = platform::find_env_file(".");
    if (env_path) {
        platform::load_env_file(*env_path);
    }
}

// A lexical binding stays inline until captured. Only stack-owned traceable
// values are registered as roots; escaped cells are traced by their callable.
inline bool native_traceable(const Value& v){
    return v.is_array()||v.is_map()||v.is_callable();
}
// Preserve Raven's typed thrown payload across C++ stack unwinding.
// In particular, a using-block cleanup may collect cycles before a
// handler binds the payload. The exception owns its root until destroyed.
class NativeThrownValue final : public std::exception {
public:
    explicit NativeThrownValue(Value value):value_(std::move(value)),root_(value_){}
    NativeThrownValue(const NativeThrownValue& other):value_(other.value_),root_(value_){}
    const char* what()const noexcept override{return "Raven user exception";}
    const Value& value()const noexcept{return value_;}
private:
    Value value_;
    gc::ScopedRoot root_;
};
// Return through a using-scope is a control transfer, not a Raven error.
class NativeUsingReturn {
public:
    explicit NativeUsingReturn(Value value):value_(std::move(value)),root_(value_){}
    NativeUsingReturn(const NativeUsingReturn& other):value_(other.value_),root_(value_){}
    const Value& value()const noexcept{return value_;}
private:
    Value value_;
    gc::ScopedRoot root_;
};
inline Value native_exception_value(const std::exception& error){
    if(const auto* thrown=dynamic_cast<const NativeThrownValue*>(&error))return thrown->value();
    return Value(std::string(error.what()));
}

class NativeCell : public Callable {
public:
    explicit NativeCell(Value value):value_(std::move(value)){}
    ~NativeCell() override{deactivate();}
    int arity()const override{return 0;}
    Value call(Interpreter&,const std::vector<Value>&)override{throw std::runtime_error("Cannot invoke an internal native lexical cell.");}
    std::string to_string()const override{return "<native lexical cell>";}
    void trace_gc_references(const ValueTracer& visit,const EnvironmentTracer&)const override{visit(value_);}
    Value* gc_lexical_slot() noexcept override{return stack_active_?nullptr:&value_;}
    void activate(){
        stack_active_=true;
        if(native_traceable(value_)&&!rooted_){gc::GCRegistry::instance().add_root(&value_);rooted_=true;}
    }
    void deactivate(){
        if(rooted_){gc::GCRegistry::instance().remove_root(&value_);rooted_=false;}
        stack_active_=false;
    }
    const Value& get()const{return value_;}
    Value assign(Value value){
        bool next=stack_active_&&native_traceable(value);
        if(next&&!rooted_){gc::GCRegistry::instance().add_root(&value_);rooted_=true;}
        value_=std::move(value);
        if(!next&&rooted_){gc::GCRegistry::instance().remove_root(&value_);rooted_=false;}
        return value_;
    }
private:
    Value value_;
    bool stack_active_=false,rooted_=false;
};
class NativeLocal {
public:
    explicit NativeLocal(Value value):inline_(std::move(value)){
        if(native_traceable(inline_)){gc::GCRegistry::instance().add_root(&inline_);rooted_=true;}
    }
    // A C++ closure copies this handle, not its Raven value. Copying promotes
    // the original slot exactly once and shares the same lexical cell.
    NativeLocal(const NativeLocal& other):cell_(other.capture_cell()),stack_owner_(false){}
    NativeLocal& operator=(const NativeLocal&)=delete;
    ~NativeLocal(){
        if(!stack_owner_)return;
        if(cell_)cell_->deactivate();
        else if(rooted_)gc::GCRegistry::instance().remove_root(&inline_);
    }
    const Value& get()const{return cell_?cell_->get():inline_;}
    Value assign(Value value){
        if(cell_)return cell_->assign(std::move(value));
        bool next=stack_owner_&&native_traceable(value);
        if(next&&!rooted_){gc::GCRegistry::instance().add_root(&inline_);rooted_=true;}
        inline_=std::move(value);
        if(!next&&rooted_){gc::GCRegistry::instance().remove_root(&inline_);rooted_=false;}
        return inline_;
    }
    Value move_out(const char* name){
        const Value& old=get();
        if(old.is_moved())throw std::runtime_error("Cannot move '"+std::string(name)+"': variable has already been moved.");
        Value result=old;assign(Value::make_moved(name));return result;
    }
    std::shared_ptr<NativeCell> capture_cell()const{
        if(!cell_){
            auto fresh=std::make_shared<NativeCell>(inline_);
            gc::GCRegistry::instance().track_lexical_cell(fresh);
            if(stack_owner_)fresh->activate();
            if(rooted_){gc::GCRegistry::instance().remove_root(&inline_);rooted_=false;}
            cell_=std::move(fresh);inline_=Value();
        }
        return cell_;
    }
private:
    mutable Value inline_;
    mutable std::shared_ptr<NativeCell> cell_;
    bool stack_owner_=true;
    mutable bool rooted_=false;
};

class NativeFunction : public Callable {
public:
    using NativeFn = std::function<Value(const std::vector<Value>&)>;

    NativeFunction(std::string name,int minimum,int maximum,NativeFn fn,
                   std::vector<std::shared_ptr<NativeCell>> captures={})
        : name_(std::move(name)),min_arity_(minimum),arity_(maximum),fn_(std::move(fn)),captures_(std::move(captures)) {}
    NativeFunction(std::string name,int arity,NativeFn fn)
        : NativeFunction(std::move(name),arity,arity,std::move(fn)) {}

    int arity() const override { return arity_; }
    int min_arity() const override { return min_arity_; }

    Value call(Interpreter&, const std::vector<Value>& args) override {
        return fn_(args);
    }

    std::string to_string() const override {
        return "<native fn " + (name_.empty() ? "anonymous" : name_) + ">";
    }

    void trace_gc_references(const ValueTracer& value,const EnvironmentTracer&)const override{
        for(const auto& cell:captures_)if(cell)value(Value(cell));
    }
private:
    std::string name_;
    int min_arity_;
    int arity_;
    NativeFn fn_;
    std::vector<std::shared_ptr<NativeCell>> captures_;
};

inline Value make_callable(std::string name, int arity, NativeFunction::NativeFn fn) {
    return Value(std::make_shared<NativeFunction>(std::move(name), arity, std::move(fn)));
}
inline Value make_callable_range(std::string name,int minimum,int maximum,NativeFunction::NativeFn fn){
    return Value(std::make_shared<NativeFunction>(std::move(name),minimum,maximum,std::move(fn)));
}

inline Value make_callable_with_captures(std::string name,int minimum,int maximum,NativeFunction::NativeFn fn,
                                         std::vector<std::shared_ptr<NativeCell>> captures){
    return Value(std::make_shared<NativeFunction>(std::move(name),minimum,maximum,std::move(fn),std::move(captures)));
}

// Undeclared names fail when evaluated, rather than emitting an
// undeclared host-language symbol. Unreachable branches remain valid.
[[noreturn]] inline Value& undefined_binding(const char* name){
    throw std::runtime_error("Undefined variable '"+std::string(name)+"'.");
}
inline Value& global_read(Value& slot,bool defined,const char* name){
    if(!defined)undefined_binding(name);
    return slot;
}
inline Value global_assign(Value& slot,bool defined,Value value,const char* name){
    global_read(slot,defined,name)=std::move(value);return slot;
}

// A read of a moved slot is an error; writes and redeclarations can revive it.
inline const Value& read_binding(const Value& value,const char* name){
    if(value.is_moved())throw std::runtime_error("Use of moved value: variable '"+std::string(name)+"'.");
    return value;
}
inline Value move_binding(Value& slot,const char* name){
    if(slot.is_moved())throw std::runtime_error("Cannot move '"+std::string(name)+"': variable has already been moved.");
    Value result=slot;
    slot=Value::make_moved(name);
    return result;
}

// A temporary evaluated before another expression remains reachable if that
// expression runs the collector. Scalar values need no root registration.
class TemporaryRoot {
public:
    explicit TemporaryRoot(const Value& value,bool required=true):value_(
        required&&(value.is_array()||value.is_map()||value.is_callable())?&value:nullptr){
        if(value_)gc::GCRegistry::instance().add_root(value_);
    }
    ~TemporaryRoot(){if(value_)gc::GCRegistry::instance().remove_root(value_);}
    TemporaryRoot(const TemporaryRoot&)=delete;
    TemporaryRoot& operator=(const TemporaryRoot&)=delete;
private:
    const Value* value_;
};


// Fixed-size call arguments stay at stable addresses during evaluation
// of later arguments and the complete invocation. Only traceable values
// incur root registration; metadata and arguments remain on the stack.
template<std::size_t N>
class RootedCallArguments {
public:
    RootedCallArguments()=default;
    ~RootedCallArguments(){
        for(std::size_t i=0;i<N;++i)if(rooted_[i])gc::GCRegistry::instance().remove_root(&values_[i]);
    }
    RootedCallArguments(const RootedCallArguments&)=delete;
    RootedCallArguments& operator=(const RootedCallArguments&)=delete;
    void set(std::size_t i,Value value){
        values_[i]=std::move(value);
        const auto& slot=values_[i];
        if(slot.is_array()||slot.is_map()||slot.is_callable()){
            gc::GCRegistry::instance().add_root(&slot);rooted_[i]=true;
        }
    }
    const std::array<Value,N>& values()const{return values_;}
    std::vector<Value> vector()const{return std::vector<Value>(values_.begin(),values_.end());}
private:
    std::array<Value,N> values_{};
    std::array<bool,N> rooted_{};
};

// Built-in print implementation
inline void print(const std::vector<Value>& values, bool newline = true) {
    for (size_t i = 0; i < values.size(); ++i) {
        if (i > 0) std::cout << " ";
        std::cout << values[i].to_string();
    }
    if (newline) {
        std::cout << "\n";
    }
    std::cout.flush();
}

inline void print(const Value& val, bool newline = true) {
    std::cout << val.to_string();
    if (newline) {
        std::cout << "\n";
    }
    std::cout.flush();
}

// Arithmetic Operations
inline Value add(const Value& left, const Value& right) {
    if (left.is_number() && right.is_number()) {
        return Value(left.as_number() + right.as_number());
    }
    if (left.is_string() || right.is_string()) {
        return Value(left.to_string() + right.to_string());
    }
    if(left.is_array()&&right.is_array())return builtin::array_concat(left,right);
    throw std::runtime_error("Operands must be two numbers, strings, or arrays.");
}

inline Value sub(const Value& left, const Value& right) {
    if (left.is_number() && right.is_number()) {
        return Value(left.as_number() - right.as_number());
    }
    throw std::runtime_error("Operands must be two numbers.");
}

inline Value mul(const Value& left, const Value& right) {
    if (left.is_number() && right.is_number()) {
        return Value(left.as_number() * right.as_number());
    }
    throw std::runtime_error("Operands must be two numbers.");
}

inline Value div(const Value& left, const Value& right) {
    if (left.is_number() && right.is_number()) {
        if (right.as_number() == 0.0) {
            throw std::runtime_error("Division by zero.");
        }
        return Value(left.as_number() / right.as_number());
    }
    throw std::runtime_error("Operands must be two numbers.");
}

inline Value mod(const Value& left, const Value& right) {
    if (left.is_number() && right.is_number()) {
        if (right.as_number() == 0.0) {
            throw std::runtime_error("Modulo by zero.");
        }
        return Value(std::fmod(left.as_number(), right.as_number()));
    }
    throw std::runtime_error("Operands must be two numbers.");
}

inline Value neg(const Value& val) {
    if (val.is_number()) {
        return Value(-val.as_number());
    }
    throw std::runtime_error("Operand must be a number.");
}

inline Value lnot(const Value& val) {
    return Value(!val.is_truthy());
}

inline Value coalesce(const Value& left, const Value& right) {
    return !left.is_nil() ? left : right;
}

// Comparison Operations
inline Value lt(const Value& left, const Value& right) {
    if (left.is_number() && right.is_number()) return Value(left.as_number() < right.as_number());
    if (left.is_string() && right.is_string()) return Value(left.as_string() < right.as_string());
    throw std::runtime_error("Operands must be two numbers or two strings.");
}

inline Value lte(const Value& left, const Value& right) {
    if (left.is_number() && right.is_number()) return Value(left.as_number() <= right.as_number());
    if (left.is_string() && right.is_string()) return Value(left.as_string() <= right.as_string());
    throw std::runtime_error("Operands must be two numbers or two strings.");
}

inline Value gt(const Value& left, const Value& right) {
    if (left.is_number() && right.is_number()) return Value(left.as_number() > right.as_number());
    if (left.is_string() && right.is_string()) return Value(left.as_string() > right.as_string());
    throw std::runtime_error("Operands must be two numbers or two strings.");
}

inline Value gte(const Value& left, const Value& right) {
    if (left.is_number() && right.is_number()) return Value(left.as_number() >= right.as_number());
    if (left.is_string() && right.is_string()) return Value(left.as_string() >= right.as_string());
    throw std::runtime_error("Operands must be two numbers or two strings.");
}

inline Value eq(const Value& left, const Value& right) {
    return Value(left == right);
}

inline Value neq(const Value& left, const Value& right) {
    return Value(left != right);
}

inline Value is_type(const Value& left,const std::string& type_name){
    return Value(value_is_type(left,type_name));
}

// Container Construction
inline Value make_array(std::initializer_list<Value> elements) {
    return Value(std::make_shared<std::vector<Value>>(elements));
}

inline Value make_array(const std::vector<Value>& elements) {
    return Value(std::make_shared<std::vector<Value>>(elements));
}

inline Value make_map(std::initializer_list<std::pair<std::string, Value>> entries) {
    auto m = std::make_shared<std::unordered_map<std::string, Value>>();
    for (const auto& [k, v] : entries) {
        (*m)[k] = v;
    }
    return Value(m);
}

inline Value make_map(const std::vector<std::pair<std::string, Value>>& entries) {
    auto m = std::make_shared<std::unordered_map<std::string, Value>>();
    for (const auto& [k, v] : entries) {
        (*m)[k] = v;
    }
    return Value(m);
}

// Construct literals incrementally so previously evaluated entries are
// reachable across arbitrary evaluations and explicit GC calls.
inline Value empty_array(){return Value(std::make_shared<std::vector<Value>>());}
inline Value empty_map(){return Value(std::make_shared<std::unordered_map<std::string,Value>>());}
inline void append_array(Value& result,Value item,bool spread){
    auto list=result.as_array();
    if(spread&&item.is_array()){
        builtin::array_literal_spread(result,item);
    }else if(spread&&item.is_string()){
        for(char c:item.as_string())list->emplace_back(std::string(1,c));
    }else list->push_back(std::move(item));
}
inline void spread_map(Value& result,const Value& item){
    builtin::map_literal_spread(result,item);
}

// Indexing and Slicing
inline Value index_get(const Value& obj, const Value& index, bool is_optional = false) {
    return collection_index_get(obj, index, is_optional);
}

inline Value index_set(Value& obj, const Value& index, const Value& val) {
    return collection_index_set(obj, index, val);
}

inline Value slice(const Value& obj, const Value& start_val, const Value& end_val, bool has_start, bool has_end) {
    return collection_slice(obj, start_val, end_val, has_start, has_end);
}

inline Value property_get(const Value& obj, const std::string& prop, bool is_optional = false) {
    return collection_property_get(obj, Value(prop), is_optional);
}

inline Value property_set(Value& obj, const std::string& prop, const Value& val) {
    return collection_index_set(obj, Value(prop), val, true);
}

inline std::vector<Value> for_in_iterable(const Value& obj) {
    return iteration_snapshot(obj);
}

inline void assert_declared_type(const Value& value, const std::string& type, const std::string& name) {
    if (!declared_type_accepts(type, value)) {
        throw std::runtime_error("Type error: variable '" + name + "' of declared type " +
            type + " cannot be assigned value of type " + value.type_name());
    }
}

inline Value destructure_array_elem(const Value& obj,size_t index){
    return destructure_array_element(obj,index);
}
inline Value destructure_map_elem(const Value& obj,const std::string& key){
    return destructure_map_element(obj,key);
}

inline void close_resource(const Value& res) {
    if(!res.is_map())return;
    Value bound;
    {
        std::lock_guard<std::mutex> lock(concurrency::ContainerLock::get_mutex(res.as_map().get()));
        const auto& m=*res.as_map();
        const auto close=m.find("close");
        if(close!=m.end()&&close->second.is_callable())bound=bind_if_method(res,close->second);
        else{
            const auto dispose=m.find("dispose");
            if(dispose!=m.end()&&dispose->second.is_callable())bound=bind_if_method(res,dispose->second);
        }
    }
    gc::ScopedRoot root(bound);
    if(bound.is_callable())bound.as_callable()->call(get_interpreter(),{});
}
class NativeUsingGuard {
public:
    NativeUsingGuard(const Value& original,const NativeLocal& binding)
        :original_(original),binding_(binding),entry_exceptions_(std::uncaught_exceptions()){}
    NativeUsingGuard(const NativeUsingGuard&)=delete;
    NativeUsingGuard& operator=(const NativeUsingGuard&)=delete;
    void finish(){
        if(done_)return;
        done_=true;
        if(!binding_.get().is_moved())close_resource(original_);
    }
    ~NativeUsingGuard() noexcept(false){
        if(done_)return;
        if(std::uncaught_exceptions()>entry_exceptions_){
            // A user/runtime exception is already primary. Cleanup continues
            // but its failure must not mask the primary payload.
            try{finish();}catch(...){}
        }else finish();
    }
private:
    const Value& original_;
    const NativeLocal& binding_;
    int entry_exceptions_;
    bool done_=false;
};

// Function Calls
inline Value call(const Value& callee, const std::vector<Value>& args) {
    if (!callee.is_callable()) {
        throw std::runtime_error("Can only call functions.");
    }
    auto callable=callee.as_callable();
    if(!callable)throw std::runtime_error("Can only call functions.");
    const int minimum=callable->min_arity(),maximum=callable->arity();
    if((minimum>=0&&args.size()<static_cast<std::size_t>(minimum))||
       (maximum>=0&&args.size()>static_cast<std::size_t>(maximum)))
        throw std::runtime_error("Invalid argument count.");
    return callable->call(get_interpreter(),args);
}

// A statically named declaration may be rebound or shadowed. Retain its
// original callable strongly (preventing pointer reuse), and only bypass
// the general dispatch when the *evaluated* callee is that exact callable.
struct NativeStaticCall {
    using Target=Value(*)(std::span<const Value>);
    std::shared_ptr<Callable> original;
    Target target=nullptr;
    int minimum=0,maximum=0;
    void bind(const Value& value,Target impl,int min,int max){
        original=value.as_callable();target=impl;minimum=min;maximum=max;
    }
    bool matches(const Value& callee) const{
        return target&&original&&callee.is_callable()&&callee.as_callable().get()==original.get();
    }
    template<std::size_t N>
    Value invoke(const Value& callee,const std::array<Value,N>& args) const{
        if(matches(callee)&&
           (minimum<0||N>=static_cast<std::size_t>(minimum))&&
           (maximum<0||N<=static_cast<std::size_t>(maximum)))
            return target(std::span<const Value>(args));
        return call(callee,std::vector<Value>(args.begin(),args.end()));
    }
};

// Built-ins direct native implementations
inline Value builtin_len(const Value& v) {
    return builtin::length(v);
}

inline Value builtin_push(Value arr, const Value& val) {
    return builtin::array_push(arr,val);
}

inline Value builtin_pop(Value arr) {
    return builtin::array_pop(arr);
}

inline Value builtin_keys(const Value& m) {
    return builtin::map_keys(m);
}

inline Value builtin_values(const Value& m) {
    return builtin::map_values(m);
}

inline Value builtin_map_has_key(const Value& m, const Value& k) {
    return builtin::map_contains(m,k);
}

inline Value builtin_type(const Value& v) {
    return Value(v.type_name());
}

inline Value builtin_str(const Value& v) {
    return Value(v.to_string());
}

inline Value builtin_num(const Value& v) {
    return convert_number(v);
}

inline Value builtin_filter(const Value& arr, const Value& fn) {
    if (!arr.is_array() || !fn.is_callable()) {
        throw std::runtime_error("filter() expects array and function.");
    }
    const auto callback = fn.as_callable();
    if (callback->min_arity() > 1 || (callback->arity() >= 0 && callback->arity() < 1)) {
        throw std::runtime_error("filter() callback cannot accept 1 argument.");
    }
    Value snapshot(std::make_shared<std::vector<Value>>(*arr.as_array()));
    gc::ScopedRoot snapshot_root(snapshot);
    const auto& items = *snapshot.as_array();
    Value result(std::make_shared<std::vector<Value>>());
    gc::ScopedRoot result_root(result);
    auto res = result.as_array();
    for (const auto& item : items) {
        if (callback->call(get_interpreter(), {item}).is_truthy()) {
            res->push_back(item);
        }
    }
    return result;
}

inline Value builtin_map(const Value& arr, const Value& fn) {
    if (!arr.is_array() || !fn.is_callable()) {
        throw std::runtime_error("map() expects array and function.");
    }
    const auto callback = fn.as_callable();
    if (callback->min_arity() > 1 || (callback->arity() >= 0 && callback->arity() < 1)) {
        throw std::runtime_error("map() callback cannot accept 1 argument.");
    }
    Value snapshot(std::make_shared<std::vector<Value>>(*arr.as_array()));
    gc::ScopedRoot snapshot_root(snapshot);
    const auto& items = *snapshot.as_array();
    Value result(std::make_shared<std::vector<Value>>());
    gc::ScopedRoot result_root(result);
    auto res = result.as_array();
    for (const auto& item : items) {
        res->push_back(callback->call(get_interpreter(), {item}));
    }
    return result;
}

inline Value builtin_reduce(const Value& arr, const Value& fn, const Value& initial) {
    if (!arr.is_array() || !fn.is_callable()) {
        throw std::runtime_error("reduce() expects array, function, and initial value.");
    }
    const auto callback = fn.as_callable();
    if (callback->min_arity() > 2 || (callback->arity() >= 0 && callback->arity() < 2)) {
        throw std::runtime_error("reduce() callback cannot accept 2 arguments.");
    }
    Value snapshot(std::make_shared<std::vector<Value>>(*arr.as_array()));
    gc::ScopedRoot snapshot_root(snapshot);
    const auto& items = *snapshot.as_array();
    Value acc = initial;
    gc::ScopedRoot acc_root(acc);
    for (const auto& item : items) {
        acc = callback->call(get_interpreter(), {acc, item});
    }
    return acc;
}

inline Value builtin_time() {
    auto now=std::chrono::system_clock::now();
    return Value(std::chrono::duration<double,std::milli>(now.time_since_epoch()).count());
}

inline Value builtin_clock() {
    auto now = std::chrono::steady_clock::now();
    double s = std::chrono::duration<double>(now.time_since_epoch()).count();
    return Value(s);
}

inline Value builtin_env(const std::vector<Value>& args) {
    if(args.empty()||!args[0].is_string())return Value();
    auto opt=platform::get_env_var(args[0].as_string());
    return opt?Value(*opt):(args.size()>1?args[1]:Value());
}
inline Value builtin_get_env(const Value& name){return builtin_env({name});}
inline Value builtin_set_env(const Value& name,const Value& val){
    if(!name.is_string()||!val.is_string())return Value(false);
    return Value(platform::set_env_var(name.as_string(),val.as_string(),true));
}

inline auto& original_core_bindings(){
    static std::array<std::shared_ptr<Callable>,core_builtin_count> bindings;
    return bindings;
}

inline bool original_core_call(CoreBuiltin kind,const Value& callee){
    const auto i=static_cast<std::size_t>(kind);
    return i<core_builtin_count&&callee.is_callable()&&original_core_bindings()[i]&&
        callee.as_callable().get()==original_core_bindings()[i].get();
}
template<std::size_t N>
inline Value guarded_core_call(CoreBuiltin kind,const Value& callee,const std::array<Value,N>& args){
    if(original_core_call(kind,callee)){
        auto result=invoke_core_builtin(kind,std::span<const Value>(args));
        if(result)return std::move(*result);
    }
    return call(callee,std::vector<Value>(args.begin(),args.end()));
}

// Bind a known shared builtin as a first-class native callable. Interpreter
// implementations assume their caller checked arity before indexing arguments.
inline Value bind_shared_builtin(const std::string& name) {
    auto& interp = get_interpreter();
    Value value = interp.globals()->get(Token{TokenType::Identifier, name, 0, 0});
    if (!value.is_callable()) {
        throw std::runtime_error("Builtin '" + name + "' is not callable.");
    }
    auto fn = value.as_callable();
    Value bound=make_callable_range(name,fn->min_arity(),fn->arity(), [name, fn](const std::vector<Value>& args) {
        const int min = fn->min_arity();
        const int max = fn->arity();
        if ((min >= 0 && args.size() < static_cast<size_t>(min)) ||
            (max >= 0 && args.size() > static_cast<size_t>(max))) {
            throw std::runtime_error("Invalid argument count for builtin '" + name + "'.");
        }
        // Do not catch and disguise legitimate type, sandbox or I/O errors.
        return fn->call(get_interpreter(), args);
    });
    if(auto kind=core_builtin_kind(name))original_core_bindings()[static_cast<std::size_t>(*kind)]=bound.as_callable();
    return bound;
}

inline Value call_global_or_builtin(const std::string& name, const std::vector<Value>& args) {
    auto& interp = get_interpreter();
    try {
        Value fn_val = interp.globals()->get(Token{TokenType::Identifier, name, 0, 0});
        if (fn_val.is_callable()) {
            return fn_val.as_callable()->call(interp, args);
        }
    } catch (...) {}
    throw std::runtime_error("Undefined function or builtin '" + name + "'.");
}

} // namespace raven::native::rt
