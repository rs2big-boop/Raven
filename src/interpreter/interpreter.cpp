#include "text_file.hpp"
#include "text_ops.hpp"
#include "raven/interpreter.hpp"
#include "raven/bytecode.hpp"
#include "raven/runtime/number_conversion.hpp"
#include "raven/runtime/collection_builtins.hpp"
#include "raven/runtime/numeric_statistics.hpp"
#include "raven/runtime/numeric_interpolation.hpp"
#include "raven/runtime/numeric_quantile.hpp"
#include "raven/runtime/numeric_matrix.hpp"
#include "raven/runtime/numeric_matrix_exact.hpp"
#include "raven/runtime/numeric_vector.hpp"
#include "raven/runtime/numeric_dot.hpp"
#include "raven/runtime/numeric_sum_exact.hpp"
#include "raven/runtime/numeric_vector_ops.hpp"
#include "raven/runtime/utf8_scalar.hpp"
#include "raven/runtime/unicode_categories.hpp"
#include "raven/runtime/unicode_case.hpp"
#include "raven/runtime/unicode_normalization.hpp"
#include "raven/graphics/grapheme.hpp"
#include "raven/runtime/checksums.hpp"
#include "raven/runtime/gzip_codec.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <memory>
#include <limits>
#include <mutex>
#include <optional>
#include <random>
#include "raven/runtime/regex_cache.hpp"
#include <set>
#include <sstream>
#include <thread>
#if defined(_WIN32) || defined(_WIN64)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include "raven/gc.hpp"
#include "raven/concurrency/channel.hpp"
#include "raven/concurrency/wait_group.hpp"
#include "raven/concurrency/mutex.hpp"
#include "raven/concurrency/spawn_registry.hpp"
#include "raven/concurrency/container_lock.hpp"
#include "raven/graphics/geometry_input.hpp"
#include "raven/graphics/input_value.hpp"
#include "raven/platform/crypto.hpp"
#include "raven/platform/http_client.hpp"
#include "raven/platform/sockets.hpp"
#include "raven/platform/filesystem.hpp"
#include "raven/platform/env.hpp"
#include "raven/runtime/resource_handle.hpp"
#include "raven/runtime/iteration.hpp"
#include "raven/runtime/declared_type.hpp"
#include "raven/runtime/collection_access.hpp"
#include "raven/runtime/type_check.hpp"
#include "raven/runtime/integer_conversion.hpp"
#include "raven/runtime/json_codec.hpp"
#include "raven/runtime/csv_codec.hpp"
#include "raven/runtime/binary_codec.hpp"
#include "raven/runtime/source_bundle.hpp"
#include "raven/runtime/safepoint_manager.hpp"
#include "raven/platform/system_info.hpp"
#include "raven/graphics/engine.hpp"
#include "raven/audio/device.hpp"
#include "raven/graphics/ui.hpp"
#include "raven/graphics/obj.hpp"
#include "raven/physics/collision.hpp"

#include "raven/lexer.hpp"
#include "raven/parser.hpp"

namespace raven {

class BuiltinFunction : public Callable {
public:
    using NativeFn = std::function<Value(Interpreter&, const std::vector<Value>&)>;

    BuiltinFunction(std::string name, int arity, NativeFn fn, bool active_mutator=false)
        : name_(std::move(name)), arity_(arity), fn_(std::move(fn)), active_mutator_(active_mutator) {}

    int arity() const override { return arity_; }
    bool requires_active_mutator() const override { return active_mutator_; }

    Value call(Interpreter& interp, const std::vector<Value>& args) override {
        try{return fn_(interp,args);}
        catch(const RuntimeError&){throw;}
        catch(const std::runtime_error& error){
            // Native domain errors are ordinary Raven runtime failures.
            // Preserve already annotated errors and non-std control signals
            // (including user-thrown values); do not mask allocation errors.
            throw RuntimeError(Token{TokenType::Identifier,name_,0,0},error.what());
        }
    }

    std::string to_string() const override {
        return "<native fn " + name_ + ">";
    }

private:
    std::string name_;
    int arity_;
    NativeFn fn_;
    bool active_mutator_;
};

// Only the async wrapper needs captured Value metadata. Ordinary builtin
// instances retain their compact base representation.
class AsyncBuiltinFunction final : public BuiltinFunction {
public:
    AsyncBuiltinFunction(std::string name,int maximum,int minimum,NativeFn fn,Value capture)
        : BuiltinFunction(std::move(name),maximum,std::move(fn),true),minimum_(minimum),capture_(std::move(capture)){}
    int min_arity()const override{return minimum_;}
    void trace_gc_references(const ValueTracer& value,const EnvironmentTracer&)const override{value(capture_);}
private:
    int minimum_;
    Value capture_;
};

using concurrency::NativeChannel;
using concurrency::ChannelManager;
using concurrency::NativeWaitGroup;
using concurrency::WaitGroupManager;
using concurrency::NativeMutex;
using concurrency::MutexManager;
using concurrency::SpawnRegistry;

// Root the immutable task handoff before the OS thread can be scheduled.
// References remain stable until the worker exits, including the interval
// before it registers with the safepoint manager.
struct TaskRoots {
    Value callable;
    std::vector<Value> arguments;
    gc::ScopedRoots roots;
    TaskRoots(Value fn,std::vector<Value> args={}):callable(std::move(fn)),arguments(std::move(args)){
        roots.add(callable);
        for(const auto& arg:arguments)roots.add(arg);
    }
};
struct AstMutatorScope {
    AstMutatorScope(){SafepointManager::instance().register_thread();}
    ~AstMutatorScope(){SafepointManager::instance().unregister_thread();}
    AstMutatorScope(const AstMutatorScope&)=delete;
    AstMutatorScope& operator=(const AstMutatorScope&)=delete;
};
struct AstNativeWait {
    AstNativeWait(){SafepointManager::instance().enter_native();}
    ~AstNativeWait(){SafepointManager::instance().exit_native();}
    AstNativeWait(const AstNativeWait&)=delete;
    AstNativeWait& operator=(const AstNativeWait&)=delete;
};

static std::int64_t channel_integer(const Value& value,std::int64_t lo,std::int64_t hi,const char* operation){
    if(!value.is_number()||!std::isfinite(value.as_number())||std::trunc(value.as_number())!=value.as_number()||
       value.as_number()<static_cast<double>(lo)||value.as_number()>static_cast<double>(hi))
        throw RuntimeError(Token{TokenType::Identifier,operation,0,0},"Expected an integer in the supported channel range.");
    return static_cast<std::int64_t>(value.as_number());
}
static constexpr std::int64_t max_channel_handle=9007199254740991LL;
static constexpr std::int64_t max_channel_timeout_ms=86400000;

// Park only the blocking condition-variable wait. The channel lock must
// be released before exiting native state: a collector may need it to
// examine the queue while this mutator waits to resume.
template<class Predicate>
static bool wait_channel(std::condition_variable& cv,std::unique_lock<std::mutex>& lock,
                         Predicate ready,std::optional<std::chrono::steady_clock::time_point> deadline={}){
    while(!ready()){
        if(deadline&&std::chrono::steady_clock::now()>=*deadline)return false;
        SafepointManager::instance().enter_native();
        try{
            if(deadline)cv.wait_until(lock,*deadline);else cv.wait(lock);
        }catch(...){
            lock.unlock();SafepointManager::instance().exit_native();throw;
        }
        lock.unlock();SafepointManager::instance().exit_native();lock.lock();
    }
    return true;
}

// Foreign Function Interface (FFI) Handles
static std::mutex g_ffi_mutex;
// The map owns one reference; each in-flight call owns another, so close cannot
// unload a library while native code is executing.
static std::unordered_map<int64_t, std::shared_ptr<void>> g_ffi_handles;
static int64_t g_next_ffi_id = 1;

static int64_t ffi_checked_int(const Value& value, const char* operation) {
    if (value.is_number()) {
        const auto n = value.as_number();
        // The upper endpoint is exclusive: INT64_MAX rounds up as a double.
        if (std::isfinite(n) && n >= -9223372036854775808.0 && n < 9223372036854775808.0 && std::trunc(n) == n) {
            return static_cast<int64_t>(n);
        }
    }
    throw RuntimeError(Token{TokenType::Identifier, operation, 0, 0},
                       "FFI expects an integer in the signed 64-bit range.");
}

struct CallStackGuard {
    Interpreter& interp;
    CallStackGuard(Interpreter& i, const std::string& name, size_t line, size_t col) : interp(i) {
        interp.push_frame(name, line, col);
    }
    ~CallStackGuard() {
        interp.pop_frame();
    }
};

class BoundMethod : public Callable {
public:
    BoundMethod(Value receiver, std::shared_ptr<Callable> method)
        : receiver_(std::move(receiver)), method_(std::move(method)) {}

    int arity() const override { return method_->arity(); }
    int min_arity() const override { return method_->min_arity(); }
    bool requires_active_mutator()const override{return method_->requires_active_mutator();}

    Value call(Interpreter& interpreter, const std::vector<Value>& arguments) override;

    std::string to_string() const override {
        return method_->to_string();
    }

    const Value& receiver() const { return receiver_; }
    void trace_gc_references(const ValueTracer& value, const EnvironmentTracer&) const override {
        value(receiver_);
        value(Value(method_));
    }

private:
    Value receiver_;
    std::shared_ptr<Callable> method_;
};

Value bind_if_method(const Value& receiver, const Value& property) {
    if (property.is_callable() && receiver.is_map()) {
        return Value(std::make_shared<BoundMethod>(receiver, property.as_callable()));
    }
    return property;
}

class UserFunction : public Callable {
public:
    UserFunction(Token name, std::vector<Token> params, std::vector<std::shared_ptr<Stmt>> body,
                 std::shared_ptr<Environment> closure,
                 std::vector<std::shared_ptr<Expr>> param_defaults = {},
                 bool is_variadic = false)
        : name_(std::move(name)), params_(std::move(params)), body_(std::move(body)),
          closure_(std::move(closure)), param_defaults_(std::move(param_defaults)),
          is_variadic_(is_variadic) {}

    ~UserFunction() override=default;

    bool requires_active_mutator()const override{return true;}
    int arity() const override {
        if (is_variadic_) return -1;
        return static_cast<int>(params_.size());
    }

    int min_arity() const override {
        int required = 0;
        size_t regular_params = is_variadic_ ? (params_.size() > 0 ? params_.size() - 1 : 0) : params_.size();
        for (size_t i = 0; i < regular_params; ++i) {
            if (i >= param_defaults_.size() || param_defaults_[i] == nullptr) {
                required++;
            }
        }
        return required;
    }

    Value call(Interpreter& interpreter, const std::vector<Value>& arguments) override {
        struct ActiveCall{
            std::atomic<std::size_t>& count;
            explicit ActiveCall(std::atomic<std::size_t>& n):count(n){count.fetch_add(1,std::memory_order_acq_rel);}
            ~ActiveCall(){count.fetch_sub(1,std::memory_order_acq_rel);}
        } active(active_calls_);
        if(!closure_)throw RuntimeError(name_,"Lexical environment was collected; host-held callable values require a GC root.");
        CallStackGuard guard(interpreter, name_.lexeme, name_.line, name_.column);
        auto env = std::make_shared<Environment>(closure_);
        // Default expressions are evaluated in the callee's lexical
        // environment, including earlier parameters and method receivers.
        // The suspended caller remains a GC root for the entire call.
        Interpreter::EnvironmentScope scope(interpreter,env);
        if (interpreter.has_this()) env->define("this",interpreter.current_this());
        if (interpreter.has_super()) env->define("super",interpreter.current_super());
        size_t regular_params = is_variadic_ ? (params_.size() > 0 ? params_.size() - 1 : 0) : params_.size();
        for (std::size_t i = 0; i < regular_params; ++i) {
            if (i < arguments.size()) {
                env->define(params_[i].lexeme, arguments[i]);
            } else if (i < param_defaults_.size() && param_defaults_[i] != nullptr) {
                env->define(params_[i].lexeme,interpreter.evaluate(*param_defaults_[i]));
            } else {
                env->define(params_[i].lexeme, Value());
            }
        }

        if (is_variadic_ && !params_.empty()) {
            auto rest = std::make_shared<std::vector<Value>>();
            for (size_t i = regular_params; i < arguments.size(); ++i) {
                rest->push_back(arguments[i]);
            }
            env->define(params_.back().lexeme, Value(rest));
        }

        try {
            for(const auto& stmt:body_)if(stmt)interpreter.execute(*stmt);
        } catch (const ReturnException& ret) {
            return ret.value;
        } catch (RuntimeError& err) {
            if (err.stack_trace().empty()) {
                err.set_stack_trace(interpreter.call_stack());
            }
            throw;
        }

        return Value();
    }

    std::string to_string() const override {
        return "<fn " + name_.lexeme + ">";
    }

    void trace_gc_references(const ValueTracer&, const EnvironmentTracer& environment) const override {
        if (closure_) environment(*closure_);
    }
    const Environment* gc_lexical_environment()const noexcept override{
        return active_calls_.load(std::memory_order_acquire)==0?closure_.get():nullptr;
    }
    bool gc_break_lexical_environment()noexcept override{
        if(active_calls_.load(std::memory_order_acquire)!=0||!closure_)return false;
        closure_.reset();return true;
    }

private:
    Token name_;
    std::vector<Token> params_;
    std::vector<std::shared_ptr<Stmt>> body_;
    std::shared_ptr<Environment> closure_;
    std::atomic<std::size_t> active_calls_{0};
    std::vector<std::shared_ptr<Expr>> param_defaults_;
    bool is_variadic_ = false;
};

template<class... Args>
static std::shared_ptr<UserFunction> make_user_function(Args&&... args){
    auto fn=std::make_shared<UserFunction>(std::forward<Args>(args)...);
    gc::GCRegistry::instance().track_lexical_function(fn);return fn;
}

class ClassConstructor;

class SuperWrapper : public Callable {
public:
    SuperWrapper(Value receiver, std::shared_ptr<ClassConstructor> superclass);

    int arity() const override;
    int min_arity() const override;
    Value call(Interpreter& interpreter, const std::vector<Value>& args) override;
    Value get_method(const std::string& name) const;
    const Value& receiver() const { return receiver_; }
    std::string to_string() const override;
    void trace_gc_references(const ValueTracer& value, const EnvironmentTracer&) const override;

private:
    Value receiver_;
    std::shared_ptr<ClassConstructor> superclass_;
};

class ClassConstructor : public Callable, public std::enable_shared_from_this<ClassConstructor> {
public:
    ClassConstructor(std::string name,
                     std::vector<std::string> fields,
                     std::vector<std::shared_ptr<UserFunction>> constructors,
                     std::vector<std::pair<std::string, std::shared_ptr<UserFunction>>> methods,
                     std::unordered_map<std::string, Value> static_methods = {},
                     std::shared_ptr<ClassConstructor> superclass = nullptr,
                     std::vector<std::string> superclasses = {})
        : name_(std::move(name)), fields_(std::move(fields)),
          constructors_(std::move(constructors)), methods_(std::move(methods)),
          static_methods_(std::move(static_methods)), superclass_(std::move(superclass)),
          superclasses_(std::move(superclasses)) {}

    const std::string& name() const { return name_; }
    const std::vector<std::string>& fields() const { return fields_; }
    const std::vector<std::pair<std::string, std::shared_ptr<UserFunction>>>& methods() const { return methods_; }
    const std::vector<std::string>& superclasses() const { return superclasses_; }
    std::shared_ptr<ClassConstructor> superclass() const { return superclass_; }

    Value get_static(const std::string& name) const {
        auto it = static_methods_.find(name);
        if (it != static_methods_.end()) return it->second;
        if (superclass_) return superclass_->get_static(name);
        return Value();
    }

    Value get_method(const std::string& name) const {
        for (const auto& [mname, mfn] : methods_) {
            if (mname == name) return Value(mfn);
        }
        if (superclass_) return superclass_->get_method(name);
        return Value();
    }

    int arity() const override { return -1; }

    int min_arity() const override {
        int required = 0;
        bool any = false;
        for (const auto& ctor : constructors_) {
            int min_a = ctor->min_arity();
            if (!any || min_a < required) {
                required = min_a;
                any = true;
            }
        }
        if (!any && superclass_) return superclass_->min_arity();
        return required;
    }

    void call_on_receiver(Interpreter& interpreter, Value receiver, const std::vector<Value>& args) {
        std::shared_ptr<UserFunction> chosen;
        int best_min = -1;
        for (const auto& ctor : constructors_) {
            int min_a = ctor->min_arity();
            int max_a = ctor->arity();
            bool fits = max_a < 0
                ? static_cast<int>(args.size()) >= min_a
                : static_cast<int>(args.size()) >= min_a && static_cast<int>(args.size()) <= max_a;
            if (!fits) continue;
            if (!chosen || min_a > best_min) {
                chosen = ctor;
                best_min = min_a;
            }
        }
        if (!chosen && !constructors_.empty()) {
            throw RuntimeError(
                Token{TokenType::Identifier, name_, 0, 0},
                "No " + name_ + " constructor accepts " + std::to_string(args.size()) + " arguments.");
        }
        if (chosen) {
            interpreter.push_this(receiver);
            if (superclass_) {
                interpreter.push_super(Value(std::make_shared<SuperWrapper>(receiver, superclass_)));
            }
            try {
                chosen->call(interpreter, args);
                if (superclass_) interpreter.pop_super();
                interpreter.pop_this();
            } catch (...) {
                if (superclass_) interpreter.pop_super();
                interpreter.pop_this();
                throw;
            }
        } else if (superclass_) {
            superclass_->call_on_receiver(interpreter, receiver, args);
        }
    }

    Value call(Interpreter& interpreter, const std::vector<Value>& args) override {
        auto map = std::make_shared<std::unordered_map<std::string, Value>>();
        (*map)["__type__"] = Value(name_);
        // Store class reference so bound methods can access superclass for 'super'
        (*map)["__class__"] = Value(std::static_pointer_cast<Callable>(shared_from_this()));
        if (!superclasses_.empty()) {
            auto arr = std::make_shared<std::vector<Value>>();
            for (const auto& s : superclasses_) arr->push_back(Value(s));
            (*map)["__supers__"] = Value(arr);
            (*map)["__super__"] = Value(superclasses_.front());
        }

        for (const auto& field : fields_) {
            (*map)[field] = Value();
        }
        for (const auto& [method_name, method] : methods_) {
            (*map)[method_name] = Value(method);
        }

        Value receiver(map);
        call_on_receiver(interpreter, receiver, args);
        return receiver;
    }

    std::string to_string() const override {
        return "<class " + name_ + ">";
    }

    void trace_gc_references(const ValueTracer& value, const EnvironmentTracer&) const override {
        for (const auto& ctor : constructors_) value(Value(ctor));
        for (const auto& [_, method] : methods_) value(Value(method));
        for (const auto& [_, method] : static_methods_) value(method);
        if (superclass_) value(Value(superclass_));
    }

private:
    std::string name_;
    std::vector<std::string> fields_;
    std::vector<std::shared_ptr<UserFunction>> constructors_;
    std::vector<std::pair<std::string, std::shared_ptr<UserFunction>>> methods_;
    std::unordered_map<std::string, Value> static_methods_;
    std::shared_ptr<ClassConstructor> superclass_;
    std::vector<std::string> superclasses_;
};

inline SuperWrapper::SuperWrapper(Value receiver, std::shared_ptr<ClassConstructor> superclass)
    : receiver_(std::move(receiver)), superclass_(std::move(superclass)) {}

inline void SuperWrapper::trace_gc_references(const ValueTracer& value, const EnvironmentTracer&) const {
    value(receiver_);
    if (superclass_) value(Value(superclass_));
}

inline int SuperWrapper::arity() const { return superclass_->arity(); }
inline int SuperWrapper::min_arity() const { return superclass_->min_arity(); }

inline Value SuperWrapper::call(Interpreter& interpreter, const std::vector<Value>& args) {
    superclass_->call_on_receiver(interpreter, receiver_, args);
    return receiver_;
}

inline Value SuperWrapper::get_method(const std::string& name) const {
    return superclass_->get_method(name);
}

inline std::string SuperWrapper::to_string() const {
    return "<super " + superclass_->name() + ">";
}

// Out-of-line BoundMethod::call — defined here because it references ClassConstructor
Value BoundMethod::call(Interpreter& interpreter, const std::vector<Value>& arguments) {
    interpreter.push_this(receiver_);
    // Class metadata can also change on a shared receiver. Copy it under
    // the container lock, then bind and invoke without holding that lock.
    bool pushed_super = false;
    try {
        Value class_value;
        if(receiver_.is_map()&&receiver_.as_map()){
            const auto map=receiver_.as_map();
            std::lock_guard lock(concurrency::ContainerLock::get_mutex(map.get()));
            const auto it=map->find("__class__");
            if(it!=map->end()&&it->second.is_callable())class_value=it->second;
        }
        if(class_value.is_callable()){
            gc::ScopedRoot class_root(class_value);
            auto* cls=dynamic_cast<ClassConstructor*>(class_value.as_callable().get());
            if(cls&&cls->superclass()){
                interpreter.push_super(Value(std::make_shared<SuperWrapper>(receiver_,cls->superclass())));
                pushed_super=true;
            }
        }
        Value result = method_->call(interpreter, arguments);
        if (pushed_super) interpreter.pop_super();
        interpreter.pop_this();
        return result;
    } catch (...) {
        if (pushed_super) interpreter.pop_super();
        interpreter.pop_this();
        throw;
    }
}

// Runtime-created workers lease the owning session's globals, even before
// entering their own Interpreter. The lease is not captured strongly by
// async function values stored inside globals (which would make a cycle).
struct Interpreter::GlobalLifetime {
    std::shared_ptr<Environment> globals;
    bool clear_on_exit;
    GlobalLifetime(std::shared_ptr<Environment> env,bool clear)
        :globals(std::move(env)),clear_on_exit(clear){
        gc::GCRegistry::instance().register_root_scanner(this,[this](auto trace){
            for(auto env=globals;env;env=env->enclosing()){
                const auto values=env->values();
                for(const auto& [_,value]:values)trace(value);
            }
        });
    }
    ~GlobalLifetime(){
        gc::GCRegistry::instance().unregister_root_scanner(this);
        if(clear_on_exit&&globals)globals->clear();
    }
};

Interpreter::Interpreter(std::ostream& out)
    : out_(out),
      globals_(std::make_shared<Environment>()),
      environment_(globals_),
      global_lifetime_(std::make_shared<GlobalLifetime>(globals_,true)) {
    register_builtins();
    gc::GCRegistry::instance().register_root_scanner(this, [this](std::function<void(const Value&)> trace_fn) {
        scan_root_values(trace_fn);
    });
}

Interpreter::Interpreter(std::shared_ptr<Environment> globals, std::ostream& out)
    : Interpreter(std::move(globals),out,nullptr) {}

Interpreter::Interpreter(std::shared_ptr<Environment> globals, std::ostream& out,
                         std::shared_ptr<GlobalLifetime> lifetime)
    : out_(out),
      globals_(std::move(globals)),
      environment_(globals_),
      global_lifetime_(lifetime?std::move(lifetime):std::make_shared<GlobalLifetime>(globals_,false)) {
    gc::GCRegistry::instance().register_root_scanner(this, [this](std::function<void(const Value&)> trace_fn) {
        scan_root_values(trace_fn);
    });
}

void Interpreter::scan_root_values(const std::function<void(const Value&)>& trace) const{
    // The same parent can occur in many call frames. Mark each environment
    // once instead of rescanning the globals and closure chain per frame.
    std::unordered_set<const Environment*> seen;
    const auto scan=[&](std::shared_ptr<Environment> env){
        while(env&&env!=globals_&&seen.insert(env.get()).second){
            const auto values=env->values();
            for(const auto& [_,value]:values)trace(value);
            env=env->enclosing();
        }
    };
    scan(environment_); // the global lifetime scans globals exactly once
    for(const auto& env:suspended_environments_)scan(env);
    for(const auto& value:this_stack_)trace(value);
    for(const auto& value:super_stack_)trace(value);
}
Interpreter::~Interpreter() {
    gc::GCRegistry::instance().unregister_root_scanner(this);
    // The last internal session lease clears owned globals. Externally
    // supplied environments are never cleared by a non-owning interpreter.
}

void Interpreter::register_builtins() {
    auto def = [this](const std::string& name, int arity, BuiltinFunction::NativeFn fn) {
        globals_->define(name, Value(std::make_shared<BuiltinFunction>(name, arity, std::move(fn))));
    };

    // These builtins modify traced containers or traverse user callbacks.
    // Unlike genuinely blocked native calls, their roots are not frozen.
    auto def_active = [this](const std::string& name, int arity, BuiltinFunction::NativeFn fn) {
        globals_->define(name, Value(std::make_shared<BuiltinFunction>(name,arity,std::move(fn),true)));
    };

    // The graphics API is also available to Corvus via its builtin bridge.
    const auto gfx_int = [](const Value& value, const char* name, double lo, double hi) -> int {
        if (!value.is_number() || !std::isfinite(value.as_number()) ||
            std::trunc(value.as_number()) != value.as_number() ||
            value.as_number() < lo || value.as_number() > hi)
            throw std::runtime_error(std::string(name) + " expects an integer in range.");
        return static_cast<int>(value.as_number());
    };
    const auto gfx_coord = [gfx_int](const Value& value) {
        return gfx_int(value, "graphics coordinate", std::numeric_limits<int>::min(),
                       std::numeric_limits<int>::max());
    };
    const auto gfx_handle = [gfx_int](const Value& value) {
        return static_cast<graphics::Handle>(gfx_int(value, "graphics handle", 1,
                                                       std::numeric_limits<int>::max()));
    };
    const auto gfx_color = [gfx_int](std::span<const Value> args, size_t start) {
        return graphics::Color{
            static_cast<uint8_t>(gfx_int(args[start], "red", 0, 255)),
            static_cast<uint8_t>(gfx_int(args[start+1], "green", 0, 255)),
            static_cast<uint8_t>(gfx_int(args[start+2], "blue", 0, 255)), 255};
    };
    const auto gfx_require_window_permission = [](Interpreter& interp,const char* name) {
        // SDL2 probing itself can load a native library, including one selected
        // by RAVEN_SDL2_LIBRARY. Apply the FFI policy before touching the loader.
        if (interp.sandbox().enabled && !interp.sandbox().allow_ffi)
            throw RuntimeError(Token{TokenType::Identifier,name,0,0},
                               "Security violation: SDL2 native library loading is blocked by sandbox policy.");
    };
    const auto font_handle=[gfx_int](const Value& v){
        return static_cast<graphics::font::Handle>(gfx_int(v,"font handle",1,std::numeric_limits<int>::max()));
    };
    const auto require_font_permission=[](Interpreter& interp,const char* name){
        if(interp.sandbox().enabled&&!interp.sandbox().allow_ffi)
            throw RuntimeError(Token{TokenType::Identifier,name,0,0},
                               "Security violation: FreeType native font loading is blocked by sandbox policy.");
    };
    // Persistent UI layout is separate from the framebuffer and can be used headlessly.
    const auto ui_handle=[gfx_int](const Value& v){
        return static_cast<graphics::ui::TreeHandle>(gfx_int(v,"UI tree handle",1,std::numeric_limits<int>::max()));
    };
    const auto ui_node=[gfx_int](const Value& v){
        return static_cast<graphics::ui::NodeId>(gfx_int(v,"UI node",0,graphics::ui::max_nodes-1));
    };
    const auto ui_align=[](const Value& v){
        using A=graphics::ui::Alignment;
        if(v.is_string()){
            const auto& value=v.as_string();
            if(value=="stretch")return A::Stretch;if(value=="start")return A::Start;
            if(value=="center")return A::Center;if(value=="end")return A::End;
        }
        throw std::runtime_error("UI alignment expects stretch, start, center or end.");
    };
    const auto ui_spec=[gfx_int,ui_align](const Value& v){
        using graphics::ui::Direction;
        if(!v.is_array()||!v.as_array())
            throw std::runtime_error("UI spec expects base fields, grid columns if applicable, and optional x/y alignment.");
        std::array<Value,9> copied;std::size_t count=0;
        {
            const auto input=v.as_array();std::lock_guard lock(concurrency::ContainerLock::get_mutex(input.get()));
            count=input->size();
            if(count<6||count>9)throw std::runtime_error("UI spec expects base fields, grid columns if applicable, and optional x/y alignment.");
            std::copy(input->begin(),input->end(),copied.begin());
        }
        const auto a=std::span<const Value>(copied.data(),count);
        if(!a[0].is_string())throw std::runtime_error("UI direction expects leaf, row or column.");
        const auto& direction=a[0].as_string();
        Direction mode;
        if(direction=="leaf")mode=Direction::Leaf;
        else if(direction=="row")mode=Direction::Row;
        else if(direction=="column")mode=Direction::Column;
        else if(direction=="grid")mode=Direction::Grid;
        else throw std::runtime_error("UI direction expects leaf, row, column or grid.");
        const std::size_t base=mode==Direction::Grid?7:6;
        if(a.size()!=base&&a.size()!=base+2)
            throw std::runtime_error("UI spec requires grid columns only for grids and both optional alignment fields.");
        const int columns=mode==Direction::Grid?gfx_int(a[6],"grid columns",1,graphics::ui::max_grid_columns):0;
        using A=graphics::ui::Alignment;
        const auto ax=a.size()>base?ui_align(a[base]):A::Stretch,ay=a.size()>base?ui_align(a[base+1]):A::Stretch;
        return graphics::ui::Spec{mode,gfx_int(a[1],"min width",0,4096),gfx_int(a[2],"min height",0,4096),
            gfx_int(a[3],"weight",0,4096),gfx_int(a[4],"padding",0,4096),gfx_int(a[5],"gap",0,4096),columns,ax,ay};
    };
    def("gfx_ui_create",1,[ui_spec](Interpreter&,const std::vector<Value>& a)->Value {
        return Value(static_cast<double>(graphics::ui::create(ui_spec(a[0]))));
    });
    def("gfx_ui_add",3,[ui_handle,ui_node,ui_spec](Interpreter&,const std::vector<Value>& a)->Value {
        return Value(static_cast<double>(graphics::ui::add(ui_handle(a[0]),ui_node(a[1]),ui_spec(a[2]))));
    });
    def("gfx_ui_set",3,[ui_handle,ui_node,ui_spec](Interpreter&,const std::vector<Value>& a)->Value {
        graphics::ui::set(ui_handle(a[0]),ui_node(a[1]),ui_spec(a[2]));return Value();
    });
    def("gfx_ui_close",1,[ui_handle](Interpreter&,const std::vector<Value>& a)->Value {
        graphics::ui::close(ui_handle(a[0]));return Value();
    });
    def("gfx_ui_layout",3,[ui_handle,gfx_int](Interpreter&,const std::vector<Value>& a)->Value {
        return Value(graphics::ui::layout(ui_handle(a[0]),gfx_int(a[1],"UI width",0,4096),gfx_int(a[2],"UI height",0,4096)));
    });
    def("gfx_ui_rect",2,[ui_handle,ui_node](Interpreter&,const std::vector<Value>& a)->Value {
        auto b=graphics::ui::rect(ui_handle(a[0]),ui_node(a[1]));
        return Value(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{Value(b.x),Value(b.y),Value(b.width),Value(b.height)}));
    });
    def("gfx_ui_hit",3,[ui_handle,gfx_coord](Interpreter&,const std::vector<Value>& a)->Value {
        const auto id=graphics::ui::hit(ui_handle(a[0]),gfx_coord(a[1]),gfx_coord(a[2]));
        return Value(id==graphics::ui::no_node?-1.0:static_cast<double>(id));
    });
    def_active("gfx_ui_accessibility",2,[ui_handle](Interpreter&,const std::vector<Value>& a)->Value{
        if(!a[1].is_bool())throw RuntimeError(Token{TokenType::Identifier,"gfx_ui_accessibility",0,0},"Accessibility text-value flag requires a boolean.");
        const auto snapshot=graphics::ui::accessibility_snapshot(ui_handle(a[0]),a[1].as_bool());
        auto out=std::make_shared<std::vector<Value>>();out->reserve(snapshot.size());
        using K=graphics::ui::WidgetKind;
        const auto role=[](K k)->const char*{switch(k){
            case K::Panel:return "panel";case K::Label:return "label";case K::Paragraph:case K::WrappedParagraph:return "paragraph";case K::Button:return "button";
            case K::CheckBox:return "checkbox";case K::TextField:return "textfield";case K::Slider:return "slider";
            case K::Progress:return "progress";case K::Image:return "image";case K::Radio:return "radio";
            case K::Tab:return "tab";case K::Disclosure:return "disclosure";case K::SpinBox:return "spinbox";case K::Switch:return "switch";
        }return "unknown";};
        for(const auto& v:snapshot){
            auto m=std::make_shared<std::unordered_map<std::string,Value>>();
            (*m)["id"]=Value(static_cast<double>(v.id));(*m)["parent"]=v.parent==graphics::ui::no_node?Value():Value(static_cast<double>(v.parent));
            (*m)["role"]=Value(role(v.kind));(*m)["label"]=Value(v.label);
            (*m)["text_value"]=v.text_value?Value(*v.text_value):Value();
            (*m)["bounds"]=Value(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{Value(v.bounds.x),Value(v.bounds.y),Value(v.bounds.width),Value(v.bounds.height)}));
            (*m)["enabled"]=Value(v.enabled);(*m)["focusable"]=Value(v.focusable);(*m)["focused"]=Value(v.focused);
            (*m)["checked"]=v.checked?Value(*v.checked):Value();(*m)["range_value"]=v.range_value?Value(*v.range_value):Value();
            (*m)["tab_index"]=Value(v.tab_index);out->emplace_back(m);
        }
        return Value(out);
    });
    def("gfx_ui_resources",0,[](Interpreter&,const std::vector<Value>&)->Value {
        const auto s=graphics::ui::resources();
        auto m=std::make_shared<std::unordered_map<std::string,Value>>();
        (*m)["count"]=Value(static_cast<double>(s.count));
        (*m)["nodes"]=Value(static_cast<double>(s.nodes));
        (*m)["widgets"]=Value(static_cast<double>(s.widgets));
        (*m)["vector_capacity_bytes"]=Value(static_cast<double>(s.vector_capacity_bytes));
        (*m)["label_bytes"]=Value(static_cast<double>(s.label_bytes));
        (*m)["placeholder_bytes"]=Value(static_cast<double>(s.placeholder_bytes));return Value(m);
    });
    def("gfx_ui_stats",1,[ui_handle](Interpreter&,const std::vector<Value>& a)->Value {
        const auto s=graphics::ui::stats(ui_handle(a[0]));
        auto m=std::make_shared<std::unordered_map<std::string,Value>>();
        (*m)["nodes"]=Value(static_cast<double>(s.nodes));
        (*m)["capacity_bytes"]=Value(static_cast<double>(s.capacity_bytes));
        (*m)["layout_passes"]=Value(static_cast<double>(s.layout_passes));
        (*m)["cache_hits"]=Value(static_cast<double>(s.cache_hits));
        (*m)["widgets"]=Value(static_cast<double>(s.widgets));
        (*m)["widget_capacity_bytes"]=Value(static_cast<double>(s.widget_capacity_bytes));
        (*m)["paint_capacity_bytes"]=Value(static_cast<double>(s.paint_capacity_bytes));
        (*m)["label_bytes"]=Value(static_cast<double>(s.label_bytes));
        (*m)["paint_passes"]=Value(static_cast<double>(s.paint_passes));
        (*m)["paint_hits"]=Value(static_cast<double>(s.paint_hits));
        (*m)["partial_paints"]=Value(static_cast<double>(s.partial_paints));
        (*m)["paint_pixels"]=Value(static_cast<double>(s.paint_pixels));
        (*m)["last_paint_pixels"]=Value(static_cast<double>(s.last_paint_pixels));
        (*m)["hit_index_capacity_bytes"]=Value(static_cast<double>(s.hit_index_capacity_bytes));
        (*m)["scroll_capacity_bytes"]=Value(static_cast<double>(s.scroll_capacity_bytes));
        (*m)["placeholder_capacity_bytes"]=Value(static_cast<double>(s.placeholder_capacity_bytes));
        (*m)["placeholder_bytes"]=Value(static_cast<double>(s.placeholder_bytes));
        (*m)["images"]=Value(static_cast<double>(s.images));
        (*m)["image_capacity_bytes"]=Value(static_cast<double>(s.image_capacity_bytes));
        (*m)["image_paint_capacity_bytes"]=Value(static_cast<double>(s.image_paint_capacity_bytes));
        (*m)["radio_groups"]=Value(static_cast<double>(s.radio_groups));
        (*m)["radio_group_capacity_bytes"]=Value(static_cast<double>(s.radio_group_capacity_bytes));
        (*m)["tab_order_capacity_bytes"]=Value(static_cast<double>(s.tab_order_capacity_bytes));
        (*m)["styled_widgets"]=Value(static_cast<double>(s.styled_widgets));
        (*m)["style_capacity_bytes"]=Value(static_cast<double>(s.style_capacity_bytes));
        (*m)["rounded_paint_capacity_bytes"]=Value(static_cast<double>(s.rounded_paint_capacity_bytes));return Value(m);
    });
    const auto ui_bool=[](const Value& v) {
        if(!v.is_bool())throw std::runtime_error("UI flag expects a boolean.");
        return v.as_bool();
    };
    def("gfx_ui_shown",2,[ui_handle,ui_node](Interpreter&,const std::vector<Value>& a)->Value {
        return Value(graphics::ui::shown(ui_handle(a[0]),ui_node(a[1])));
    });
    def("gfx_ui_set_alignment",4,[ui_handle,ui_node,ui_align](Interpreter&,const std::vector<Value>& a)->Value{
        return Value(graphics::ui::set_alignment(ui_handle(a[0]),ui_node(a[1]),ui_align(a[2]),ui_align(a[3])));
    });
    def("gfx_ui_reorder",3,[ui_handle,ui_node,gfx_int](Interpreter&,const std::vector<Value>& a)->Value{
        const auto before=gfx_int(a[2],"UI reorder target",-1,graphics::ui::max_nodes-1);
        return Value(graphics::ui::reorder(ui_handle(a[0]),ui_node(a[1]),
            before<0?graphics::ui::no_node:static_cast<graphics::ui::NodeId>(before)));
    });
    def("gfx_ui_tab_order",2,[ui_handle,ui_node](Interpreter&,const std::vector<Value>& a)->Value{
        if(!a[1].is_array()||!a[1].as_array())throw std::runtime_error("UI tab order expects a node array.");
        std::vector<graphics::ui::NodeId> order;
        {const auto list=a[1].as_array();std::lock_guard lock(concurrency::ContainerLock::get_mutex(list.get()));
            if(list->size()>graphics::ui::max_nodes)throw std::runtime_error("UI tab order exceeds node capacity.");
            order.reserve(list->size());for(const auto& item:*list)order.push_back(ui_node(item));}
        return Value(graphics::ui::tab_order(ui_handle(a[0]),order));
    });
    def("gfx_ui_set_shown",3,[ui_handle,ui_node,ui_bool](Interpreter&,const std::vector<Value>& a)->Value {
        return Value(graphics::ui::set_shown(ui_handle(a[0]),ui_node(a[1]),ui_bool(a[2])));
    });
    def_active("gfx_ui_set_layouts",2,[ui_handle,ui_node,ui_spec,ui_bool](Interpreter&,const std::vector<Value>& a)->Value {
        const auto rows=graphics::script_input::bounded(a[1],graphics::ui::max_nodes,"UI layout updates require a bounded array.");
        std::vector<graphics::ui::LayoutUpdate> updates;updates.reserve(rows.size());
        for(const auto& entry:rows){
            const auto fields=graphics::script_input::fixed<3>(entry,"UI layout update requires [node,spec-or-nil,shown-or-nil].");
            graphics::ui::LayoutUpdate update{ui_node(fields[0]),std::nullopt,std::nullopt};
            if(!fields[1].is_nil())update.spec=ui_spec(fields[1]);
            if(!fields[2].is_nil())update.shown=ui_bool(fields[2]);
            updates.push_back(update);
        }
        return Value(static_cast<double>(graphics::ui::set_layouts(ui_handle(a[0]),updates)));
    });
    def("gfx_ui_scrollable",3,[ui_handle,ui_node,ui_bool](Interpreter&,const std::vector<Value>& a)->Value {
        graphics::ui::scrollable(ui_handle(a[0]),ui_node(a[1]),ui_bool(a[2]));return Value();
    });
    def("gfx_ui_scroll_info",2,[ui_handle,ui_node](Interpreter&,const std::vector<Value>& a)->Value {
        const auto s=graphics::ui::scroll_info(ui_handle(a[0]),ui_node(a[1]));
        return Value(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{Value(s.offset),Value(s.maximum)}));
    });
    def("gfx_ui_set_scroll",3,[ui_handle,ui_node,gfx_int](Interpreter&,const std::vector<Value>& a)->Value {
        return Value(graphics::ui::set_scroll(ui_handle(a[0]),ui_node(a[1]),
            gfx_int(a[2],"UI scroll offset",-graphics::max_ui_geometry,graphics::max_ui_geometry)));
    });
    def("gfx_ui_virtual_rows",4,[ui_handle,ui_node,gfx_int](Interpreter&,const std::vector<Value>& a)->Value {
        graphics::ui::virtual_rows(ui_handle(a[0]),ui_node(a[1]),gfx_int(a[2],"Virtual row count",0,graphics::ui::max_virtual_rows),
            gfx_int(a[3],"Virtual row height",0,graphics::ui::max_dimension));return Value();
    });
    def("gfx_ui_virtual_range",2,[ui_handle,ui_node](Interpreter&,const std::vector<Value>& a)->Value {
        const auto s=graphics::ui::virtual_range(ui_handle(a[0]),ui_node(a[1]));
        return Value(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{Value(s.first),Value(s.end)}));
    });
    def("gfx_ui_virtual_start",3,[ui_handle,ui_node,gfx_int](Interpreter&,const std::vector<Value>& a)->Value {
        return Value(graphics::ui::virtual_start(ui_handle(a[0]),ui_node(a[1]),gfx_int(a[2],"Virtual first row",0,graphics::ui::max_virtual_rows)));
    });
    def("gfx_ui_virtual_scroll_to",4,[ui_handle,ui_node,gfx_int](Interpreter&,const std::vector<Value>& a)->Value {
        if(!a[3].is_string())throw std::runtime_error("Virtual row alignment must be a string.");
        const auto& mode=a[3].as_string();
        using Align=graphics::ui::VirtualAlign;
        Align align;
        if(mode=="nearest")align=Align::Nearest;
        else if(mode=="start")align=Align::Start;
        else if(mode=="center")align=Align::Center;
        else if(mode=="end")align=Align::End;
        else throw std::runtime_error("Virtual row alignment must be nearest, start, center or end.");
        return Value(graphics::ui::virtual_scroll_to(ui_handle(a[0]),ui_node(a[1]),
            gfx_int(a[2],"Virtual logical row",0,graphics::ui::max_virtual_rows),align));
    });
    def("gfx_ui_virtual_index",3,[ui_handle,ui_node](Interpreter&,const std::vector<Value>& a)->Value {
        return Value(graphics::ui::virtual_index(ui_handle(a[0]),ui_node(a[1]),ui_node(a[2])));
    });
    def("gfx_ui_reveal",2,[ui_handle,ui_node](Interpreter&,const std::vector<Value>& a)->Value {
        return Value(graphics::ui::reveal(ui_handle(a[0]),ui_node(a[1])));
    });
    def("gfx_ui_scrollbar",3,[ui_handle,ui_node,ui_bool](Interpreter&,const std::vector<Value>& a)->Value {
        graphics::ui::scrollbar(ui_handle(a[0]),ui_node(a[1]),ui_bool(a[2]));return Value();
    });
    def("gfx_ui_scrollbar_info",2,[ui_handle,ui_node](Interpreter&,const std::vector<Value>& a)->Value {
        const auto s=graphics::ui::scrollbar_info(ui_handle(a[0]),ui_node(a[1]));
        return Value(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{
            Value(s.track.x),Value(s.track.y),Value(s.track.width),Value(s.track.height),
            Value(s.thumb.x),Value(s.thumb.y),Value(s.thumb.width),Value(s.thumb.height)}));
    });
    def("gfx_ui_visible_rect",2,[ui_handle,ui_node](Interpreter&,const std::vector<Value>& a)->Value {
        const auto b=graphics::ui::visible_rect(ui_handle(a[0]),ui_node(a[1]));
        return Value(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{Value(b.x),Value(b.y),Value(b.width),Value(b.height)}));
    });
    def_active("gfx_ui_widget",3,[ui_handle,ui_node,ui_bool](Interpreter&,const std::vector<Value>& a)->Value {
        using graphics::ui::WidgetKind;
        const auto spec=graphics::script_input::bounded_row<5>(a[2],4,"UI widget expects [kind,label,enabled,checked] or an optional alignment.");
        if(!spec[0].is_string()||!spec[1].is_string())
            throw std::runtime_error("UI widget type and label must be strings.");
        if(spec[1].as_string().size()>256)throw std::runtime_error("UI widget text exceeds 256 bytes.");
        auto kind=WidgetKind::Label;
        const auto& name=spec[0].as_string();
        if(name=="panel")kind=WidgetKind::Panel;
        else if(name=="label")kind=WidgetKind::Label;
        else if(name=="paragraph")kind=WidgetKind::Paragraph;
        else if(name=="wrapped_paragraph")kind=WidgetKind::WrappedParagraph;
        else if(name=="button")kind=WidgetKind::Button;
        else if(name=="checkbox")kind=WidgetKind::CheckBox;
        else if(name=="switch")kind=WidgetKind::Switch;
        else if(name=="radio")kind=WidgetKind::Radio;
        else if(name=="tab")kind=WidgetKind::Tab;
        else if(name=="disclosure")kind=WidgetKind::Disclosure;
        else if(name=="text")kind=WidgetKind::TextField;
        else if(name=="slider")kind=WidgetKind::Slider;
        else if(name=="spinbox")kind=WidgetKind::SpinBox;
        else if(name=="progress")kind=WidgetKind::Progress;
        else if(name=="image")kind=WidgetKind::Image;
        else throw std::runtime_error("Invalid UI widget type.");
        auto align=graphics::UiTextAlign::Left;
        if(spec.size()==5){
            if(!spec[4].is_string())throw std::runtime_error("UI text alignment must be left, center or right.");
            const auto& name=spec[4].as_string();
            if(name=="center")align=graphics::UiTextAlign::Center;
            else if(name=="right")align=graphics::UiTextAlign::Right;
            else if(name!="left")throw std::runtime_error("UI text alignment must be left, center or right.");
        }
        graphics::ui::widget(ui_handle(a[0]),ui_node(a[1]),{kind,spec[1].as_string(),ui_bool(spec[2]),ui_bool(spec[3]),align});
        return Value();
    });
    def("gfx_ui_image",5,[ui_handle,ui_node,gfx_int](Interpreter&,const std::vector<Value>& a)->Value {
        if(!a[3].is_string())throw std::runtime_error("UI image fit expects contain, stretch, contain_smooth or stretch_smooth.");
        const auto& name=a[3].as_string();auto fit=graphics::UiImageFit::Contain;
        if(name=="stretch")fit=graphics::UiImageFit::Stretch;
        else if(name=="contain_smooth")fit=graphics::UiImageFit::ContainSmooth;
        else if(name=="stretch_smooth")fit=graphics::UiImageFit::StretchSmooth;
        else if(name!="contain")throw std::runtime_error("Invalid UI image fit.");
        const auto source=static_cast<graphics::Handle>(gfx_int(a[2],"UI image canvas",0,std::numeric_limits<int>::max()));
        return Value(graphics::ui::image(ui_handle(a[0]),ui_node(a[1]),source,fit,
            static_cast<std::uint8_t>(gfx_int(a[4],"UI image opacity",0,255))));
    });
    def_active("gfx_ui_image_region",6,[ui_handle,ui_node,gfx_int](Interpreter&,const std::vector<Value>& a)->Value {
        if(!a[4].is_string())throw std::runtime_error("UI image region expects [x,y,width,height], fit and opacity.");
        const auto b=graphics::script_input::fixed<4>(a[3],"UI image region expects [x,y,width,height], fit and opacity.");
        const graphics::UiImageRegion region{
            gfx_int(b[0],"UI image region x",0,graphics::ui::max_dimension),
            gfx_int(b[1],"UI image region y",0,graphics::ui::max_dimension),
            gfx_int(b[2],"UI image region width",1,graphics::ui::max_dimension),
            gfx_int(b[3],"UI image region height",1,graphics::ui::max_dimension)};
        const auto& name=a[4].as_string();auto fit=graphics::UiImageFit::Contain;
        if(name=="stretch")fit=graphics::UiImageFit::Stretch;
        else if(name=="contain_smooth")fit=graphics::UiImageFit::ContainSmooth;
        else if(name=="stretch_smooth")fit=graphics::UiImageFit::StretchSmooth;
        else if(name!="contain")throw std::runtime_error("Invalid UI image fit.");
        const auto source=static_cast<graphics::Handle>(gfx_int(a[2],"UI image canvas",0,std::numeric_limits<int>::max()));
        return Value(graphics::ui::image_region(ui_handle(a[0]),ui_node(a[1]),source,region,fit,
            static_cast<std::uint8_t>(gfx_int(a[5],"UI image opacity",0,255))));
    });
    def("gfx_ui_placeholder",3,[ui_handle,ui_node](Interpreter&,const std::vector<Value>& a)->Value {
        if(!a[2].is_string())throw std::runtime_error("UI placeholder expects a string.");
        return Value(graphics::ui::placeholder(ui_handle(a[0]),ui_node(a[1]),a[2].as_string()));
    });
    def("gfx_ui_checked",2,[ui_handle,ui_node](Interpreter&,const std::vector<Value>& a)->Value {
        return Value(graphics::ui::checked(ui_handle(a[0]),ui_node(a[1])));
    });
    def("gfx_ui_set_checked",3,[ui_handle,ui_node,ui_bool](Interpreter&,const std::vector<Value>& a)->Value {
        return Value(graphics::ui::set_checked(ui_handle(a[0]),ui_node(a[1]),ui_bool(a[2])));
    });
    def_active("gfx_ui_set_checks",2,[ui_handle,ui_node,ui_bool](Interpreter&,const std::vector<Value>& a)->Value {
        const auto rows=graphics::script_input::bounded(a[1],graphics::ui::max_nodes,"UI checked updates require a bounded array.");
        std::vector<graphics::ui::CheckedUpdate> updates;updates.reserve(rows.size());
        for(const auto& entry:rows){
            const auto fields=graphics::script_input::fixed<2>(entry,"UI checked update requires [node,checked].");
            updates.push_back({ui_node(fields[0]),ui_bool(fields[1])});
        }
        return Value(static_cast<double>(graphics::ui::set_checks(ui_handle(a[0]),updates)));
    });
    def("gfx_ui_enabled",2,[ui_handle,ui_node](Interpreter&,const std::vector<Value>& a)->Value {
        return Value(graphics::ui::enabled(ui_handle(a[0]),ui_node(a[1])));
    });
    def("gfx_ui_set_enabled",3,[ui_handle,ui_node,ui_bool](Interpreter&,const std::vector<Value>& a)->Value {
        return Value(graphics::ui::set_enabled(ui_handle(a[0]),ui_node(a[1]),ui_bool(a[2])));
    });
    def_active("gfx_ui_set_enabled_many",2,[ui_handle,ui_node,ui_bool](Interpreter&,const std::vector<Value>& a)->Value {
        const auto rows=graphics::script_input::bounded(a[1],graphics::ui::max_nodes,"UI enabled updates require a bounded array.");
        std::vector<graphics::ui::EnabledUpdate> updates;updates.reserve(rows.size());
        for(const auto& entry:rows){
            const auto fields=graphics::script_input::fixed<2>(entry,"UI enabled update requires [node,enabled].");
            updates.push_back({ui_node(fields[0]),ui_bool(fields[1])});
        }
        return Value(static_cast<double>(graphics::ui::set_enabled_many(ui_handle(a[0]),updates)));
    });
    def_active("gfx_ui_set_label",3,[ui_handle,ui_node](Interpreter&,const std::vector<Value>& a)->Value {
        if(!a[2].is_string()||a[2].as_string().size()>256)throw std::runtime_error("UI label expects a string of up to 256 bytes.");
        return Value(graphics::ui::set_label(ui_handle(a[0]),ui_node(a[1]),a[2].as_string()));
    });
    def_active("gfx_ui_set_labels",2,[ui_handle,ui_node](Interpreter&,const std::vector<Value>& a)->Value {
        const auto rows=graphics::script_input::bounded(a[1],graphics::ui::max_nodes,"UI label updates require a bounded array.");
        std::vector<graphics::ui::LabelUpdate> updates;updates.reserve(rows.size());
        for(const auto& entry:rows){
            const auto fields=graphics::script_input::fixed<2>(entry,"UI label update requires [node,text].");
            if(!fields[1].is_string()||fields[1].as_string().size()>256)throw std::runtime_error("UI label expects a string of up to 256 bytes.");
            updates.push_back({ui_node(fields[0]),fields[1].as_string()});
        }
        return Value(static_cast<double>(graphics::ui::set_labels(ui_handle(a[0]),std::move(updates))));
    });
    def("gfx_ui_set_value",3,[ui_handle,ui_node](Interpreter&,const std::vector<Value>& a)->Value {
        if(!a[2].is_string())throw std::runtime_error("UI value expects a string.");
        return Value(graphics::ui::set_value(ui_handle(a[0]),ui_node(a[1]),a[2].as_string()));
    });
    def_active("gfx_ui_set_values",2,[ui_handle,ui_node](Interpreter&,const std::vector<Value>& a)->Value {
        const auto rows=graphics::script_input::bounded(a[1],graphics::ui::max_nodes,"UI value updates require a bounded array.");
        std::vector<graphics::ui::ValueUpdate> updates;updates.reserve(rows.size());
        for(const auto& entry:rows){
            const auto fields=graphics::script_input::fixed<2>(entry,"UI value update requires [node,text].");
            if(!fields[1].is_string()||fields[1].as_string().size()>256)throw std::runtime_error("UI value expects a string of up to 256 bytes.");
            updates.push_back({ui_node(fields[0]),fields[1].as_string()});
        }
        return Value(static_cast<double>(graphics::ui::set_values(ui_handle(a[0]),std::move(updates))));
    });
    def("gfx_ui_number",2,[ui_handle,ui_node](Interpreter&,const std::vector<Value>& a)->Value {
        return Value(static_cast<double>(graphics::ui::number(ui_handle(a[0]),ui_node(a[1]))));
    });
    def("gfx_ui_set_number",3,[ui_handle,ui_node,gfx_int](Interpreter&,const std::vector<Value>& a)->Value {
        return Value(graphics::ui::set_number(ui_handle(a[0]),ui_node(a[1]),gfx_int(a[2],"UI number",0,graphics::ui_range_max)));
    });
    def_active("gfx_ui_set_numbers",2,[ui_handle,ui_node,gfx_int](Interpreter&,const std::vector<Value>& a)->Value {
        const auto rows=graphics::script_input::bounded(a[1],graphics::ui::max_nodes,"UI numeric updates require a bounded array.");
        std::vector<graphics::ui::NumberUpdate> updates;updates.reserve(rows.size());
        for(const auto& entry:rows){
            const auto fields=graphics::script_input::fixed<2>(entry,"UI numeric update requires [node,value].");
            updates.push_back({ui_node(fields[0]),gfx_int(fields[1],"UI number",0,graphics::ui_range_max)});
        }
        return Value(static_cast<double>(graphics::ui::set_numbers(ui_handle(a[0]),updates)));
    });
    def("gfx_ui_value",2,[ui_handle,ui_node](Interpreter&,const std::vector<Value>& a)->Value {
        return Value(graphics::ui::value(ui_handle(a[0]),ui_node(a[1])));
    });
    def("gfx_ui_caret",2,[ui_handle,ui_node](Interpreter&,const std::vector<Value>& a)->Value {
        const auto p=graphics::ui::caret(ui_handle(a[0]),ui_node(a[1]));
        return Value(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{
            Value(static_cast<double>(p.byte)),Value(static_cast<double>(p.x)),Value(p.trailing)}));
    });
    def("gfx_ui_selection",2,[ui_handle,ui_node](Interpreter&,const std::vector<Value>& a)->Value {
        const auto p=graphics::ui::selection(ui_handle(a[0]),ui_node(a[1]));
        return Value(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{
            Value(static_cast<double>(p.begin)),Value(static_cast<double>(p.end))}));
    });
    def_active("gfx_ui_set_selection",4,[ui_handle,ui_node,gfx_int](Interpreter&,const std::vector<Value>& a)->Value {
        return Value(graphics::ui::set_selection(ui_handle(a[0]),ui_node(a[1]),
            static_cast<std::size_t>(gfx_int(a[2],"selection anchor",0,256)),
            static_cast<std::size_t>(gfx_int(a[3],"selection caret",0,256))));
    });
    def_active("gfx_ui_edit",2,[ui_handle,gfx_int](Interpreter&,const std::vector<Value>& a)->Value {
        const auto rows=graphics::script_input::bounded(a[1],graphics::max_text_events,"UI edit requires a bounded array of text events.");
        std::vector<graphics::TextEdit> events;events.reserve(rows.size());
        for(const auto& entry:rows){
            const auto e=graphics::script_input::fixed<2>(entry,"UI text event requires [action,text].");
            if(!e[1].is_string())throw std::runtime_error("UI text event requires [action,text].");
            if(e[1].as_string().size()>256)throw std::runtime_error("UI text event exceeds 256 bytes.");
            events.push_back({static_cast<graphics::EditAction>(gfx_int(e[0],"edit action",0,15)),e[1].as_string()});
        }
        return Value(graphics::ui::edit(ui_handle(a[0]),events));
    });
    def("gfx_ui_pointer_caret",2,[ui_handle,ui_bool](Interpreter&,const std::vector<Value>& a)->Value {
        graphics::ui::pointer_caret(ui_handle(a[0]),ui_bool(a[1]));return Value();
    });
    def("gfx_ui_focus_reveal",2,[ui_handle,ui_bool](Interpreter&,const std::vector<Value>& a)->Value {
        graphics::ui::focus_reveal(ui_handle(a[0]),ui_bool(a[1]));return Value();
    });
    def("gfx_ui_focused",1,[ui_handle](Interpreter&,const std::vector<Value>& a)->Value {
        const auto id=graphics::ui::focused(ui_handle(a[0]));
        return Value(id==graphics::ui::no_node?-1.:static_cast<double>(id));
    });
    def("gfx_ui_set_focus",3,[ui_handle,gfx_int,ui_bool](Interpreter&,const std::vector<Value>& a)->Value {
        const auto id=gfx_int(a[1],"UI focus node",-1,graphics::ui::max_nodes-1);
        return Value(graphics::ui::set_focus(ui_handle(a[0]),id<0?graphics::ui::no_node:
            static_cast<graphics::ui::NodeId>(id),ui_bool(a[2])));
    });
    def("gfx_ui_font",2,[ui_handle,gfx_int,require_font_permission](Interpreter& interp,const std::vector<Value>& a)->Value {
        const auto font=static_cast<graphics::font::Handle>(gfx_int(a[1],"font handle",0,std::numeric_limits<int>::max()));
        if(font)require_font_permission(interp,"gfx_ui_font");
        graphics::ui::set_font(ui_handle(a[0]),font);return Value();
    });
    def("gfx_ui_border",4,[ui_handle,ui_node,gfx_int](Interpreter&,const std::vector<Value>& a)->Value{
        const auto rgb=graphics::script_input::fixed<3>(a[3],"UI border requires three RGB components.");
        return Value(graphics::ui::border(ui_handle(a[0]),ui_node(a[1]),static_cast<std::uint8_t>(gfx_int(a[2],"border width",0,64)),
            {static_cast<std::uint8_t>(gfx_int(rgb[0],"red",0,255)),static_cast<std::uint8_t>(gfx_int(rgb[1],"green",0,255)),static_cast<std::uint8_t>(gfx_int(rgb[2],"blue",0,255)),255}));
    });
    def("gfx_ui_corner_radius",3,[ui_handle,ui_node,gfx_int](Interpreter&,const std::vector<Value>& a)->Value{
        return Value(graphics::ui::corner_radius(ui_handle(a[0]),ui_node(a[1]),static_cast<std::uint8_t>(gfx_int(a[2],"corner radius",0,64))));
    });
    def_active("gfx_ui_style",3,[ui_handle,ui_node,gfx_int](Interpreter&,const std::vector<Value>& a)->Value{
        graphics::ui::WidgetStyle value;
        if(!a[2].is_nil()){
            const auto fields=graphics::script_input::fixed<6>(a[2],"UI style requires six RGB arrays or nil slots.");
            for(std::size_t i=0;i<fields.size();++i){
                if(fields[i].is_nil())continue;
                const auto rgb=graphics::script_input::fixed<3>(fields[i],"UI style color requires three components.");
                value.mask=static_cast<std::uint8_t>(value.mask|(1u<<i));
                value.colors[i]={static_cast<std::uint8_t>(gfx_int(rgb[0],"style red",0,255)),
                    static_cast<std::uint8_t>(gfx_int(rgb[1],"style green",0,255)),
                    static_cast<std::uint8_t>(gfx_int(rgb[2],"style blue",0,255))};
            }
        }
        return Value(graphics::ui::style(ui_handle(a[0]),ui_node(a[1]),value));
    });
    def_active("gfx_ui_theme",2,[ui_handle,gfx_color,gfx_int](Interpreter&,const std::vector<Value>& a)->Value {
        const auto values=graphics::script_input::fixed<9>(a[1],"UI theme expects eight RGB arrays and text scale.");
        auto color=[&](std::size_t i){
            const auto rgb=graphics::script_input::fixed<3>(values[i],"UI theme color must have three components.");
            return gfx_color(rgb,0);
        };
        graphics::ui::theme(ui_handle(a[0]),{color(0),color(1),color(2),color(3),color(4),
            color(5),color(6),color(7),gfx_int(values[8],"UI font scale",1,4)});
        return Value();
    });
    def_active("gfx_ui_dispatch",4,[ui_handle,gfx_coord,gfx_int,ui_bool](Interpreter&,const std::vector<Value>& a)->Value {
        const auto input=graphics::script_input::map_fields(a[1],
            std::array{"mouse_pressed","mouse_x","mouse_y","left_press_x","left_press_y"},5,
            "UI dispatch expects a gfx_poll input map.","Missing UI input field: ");
        const auto& mask=input[0];
        if(!mask.is_number()||!std::isfinite(mask.as_number())||mask.as_number()<0||
           mask.as_number()>4294967295.0||std::trunc(mask.as_number())!=mask.as_number())
            throw std::runtime_error("Invalid UI mouse pressed mask.");
        const bool pressed=(static_cast<std::uint32_t>(mask.as_number())&1u)!=0;
        auto event=graphics::ui::dispatch(ui_handle(a[0]),
            {gfx_coord(input[1]),gfx_coord(input[2]),gfx_coord(input[3]),gfx_coord(input[4]),pressed},gfx_int(a[2],"tab direction",-1,1),ui_bool(a[3]));
        auto m=std::make_shared<std::unordered_map<std::string,Value>>();
        auto id=[](graphics::ui::NodeId n){return Value(n==graphics::ui::no_node?-1.:static_cast<double>(n));};
        (*m)["activated"]=id(event.activated);(*m)["focus"]=id(event.focus);(*m)["hover"]=id(event.hover);
        (*m)["checked"]=Value(event.checked);(*m)["redraw"]=Value(event.redraw);return Value(m);
    });
    const auto ordered_ui_value=[](const graphics::ui::OrderedResult& result){
        auto m=std::make_shared<std::unordered_map<std::string,Value>>();
        auto id=[](graphics::ui::NodeId n){return Value(n==graphics::ui::no_node?-1.:static_cast<double>(n));};
        (*m)["focus"]=id(result.focus);(*m)["hover"]=id(result.hover);(*m)["redraw"]=Value(result.redraw);
        auto activated=std::make_shared<std::vector<Value>>();
        activated->reserve(result.activations.size());
        for(const auto& a:result.activations){
            auto entry=std::make_shared<std::vector<Value>>();
            entry->push_back(id(a.id));entry->emplace_back(a.checked);activated->emplace_back(entry);
        }
        (*m)["activations"]=Value(activated);
        auto changes=std::make_shared<std::vector<Value>>();
        changes->reserve(result.changes.size());
        for(const auto& change:result.changes){
            auto entry=std::make_shared<std::vector<Value>>();
            entry->push_back(id(change.id));entry->emplace_back(static_cast<double>(change.value));changes->emplace_back(entry);
        }
        (*m)["changes"]=Value(changes);return m;
    };
    def_active("gfx_ui_dispatch_events",2,[ui_handle,gfx_coord,gfx_int,ordered_ui_value](Interpreter&,const std::vector<Value>& a)->Value {
        const auto input=graphics::script_input::map_fields(a[1],
            std::array{"ui_events","mouse_x","mouse_y","ui_overflow"},3,
            "Ordered UI dispatch requires a gfx_poll input map.","Missing ordered UI input field: ");
        const auto rows=graphics::script_input::bounded(input[0],graphics::max_ui_events,"Ordered UI events require a bounded array.");
        std::vector<graphics::UiInputEvent> events;events.reserve(rows.size());
        for(const auto& entry:rows){
            const auto e=graphics::script_input::bounded_row<5>(entry,4,"Ordered UI event requires [action,x,y,text] or wheel with delta.");
            if(!e[3].is_string())throw std::runtime_error("Ordered UI event requires [action,x,y,text] or wheel with delta.");
            const auto action=static_cast<graphics::UiAction>(gfx_int(e[0],"UI action",0,32));
            const bool wheel=action==graphics::UiAction::Wheel;
            const bool range=action>=graphics::UiAction::RangeDecrease&&action<=graphics::UiAction::RangeMaximum;
            if((action>graphics::UiAction::PointerCancel&&!wheel&&!range)||e.size()!=(wheel?5u:4u))
                throw std::runtime_error("Invalid synthetic UI action or event shape.");
            if(e[3].as_string().size()>256)throw std::runtime_error("UI event text exceeds 256 bytes.");
            const int delta=wheel?gfx_int(e[4],"UI wheel delta",-graphics::max_ui_scroll_delta,graphics::max_ui_scroll_delta):0;
            events.emplace_back(action,gfx_coord(e[1]),gfx_coord(e[2]),e[3].as_string(),delta);
        }
        if(input.present[3]&&!input[3].is_bool())throw std::runtime_error("UI overflow must be boolean.");
        auto result=graphics::ui::dispatch_events(ui_handle(a[0]),gfx_coord(input[1]),gfx_coord(input[2]),events,
            input.present[3]&&input[3].as_bool());
        return Value(ordered_ui_value(result));
    });
    const auto window_ui_value=[ordered_ui_value](const graphics::ui::WindowPollResult& result){
        auto m=ordered_ui_value(result.ui);
        (*m)["quit"]=Value(result.quit);(*m)["exposed"]=Value(result.exposed);(*m)["ui_overflow"]=Value(result.overflow);
        (*m)["resized"]=Value(result.resized);(*m)["resize_blocked"]=Value(result.resize_blocked);
        (*m)["width"]=Value(result.width);(*m)["height"]=Value(result.height);
        (*m)["mouse_x"]=Value(static_cast<double>(result.mouse_x));
        (*m)["mouse_y"]=Value(static_cast<double>(result.mouse_y));return Value(m);
    };
    def("gfx_ui_poll",2,[ui_handle,gfx_handle,window_ui_value,gfx_require_window_permission](Interpreter& interp,const std::vector<Value>& a)->Value {
        gfx_require_window_permission(interp,"gfx_ui_poll");
        return window_ui_value(graphics::ui::poll_window(ui_handle(a[0]),gfx_handle(a[1])));
    });
    def("gfx_ui_wait",3,[ui_handle,gfx_handle,gfx_int,window_ui_value,gfx_require_window_permission](Interpreter& interp,const std::vector<Value>& a)->Value {
        gfx_require_window_permission(interp,"gfx_ui_wait");
        return window_ui_value(graphics::ui::wait_window(ui_handle(a[0]),gfx_handle(a[1]),gfx_int(a[2],"UI wait timeout",0,1000)));
    });
    def_active("gfx_ui_multi_damage",2,[ui_handle,ui_bool](Interpreter&,const std::vector<Value>& a)->Value{
        graphics::ui::multi_damage_repaint(ui_handle(a[0]),ui_bool(a[1]));return Value();
    });
    def("gfx_ui_damage",2,[ui_handle,ui_bool](Interpreter&,const std::vector<Value>& a)->Value {
        graphics::ui::damage_repaint(ui_handle(a[0]),ui_bool(a[1]));return Value();
    });
    def("gfx_ui_render",3,[ui_handle,gfx_handle,ui_bool](Interpreter&,const std::vector<Value>& a)->Value {
        return Value(graphics::ui::render(ui_handle(a[0]),gfx_handle(a[1]),ui_bool(a[2])));
    });
    const auto audio_handle=[gfx_int](const Value& v){return static_cast<audio::Handle>(gfx_int(v,"audio handle",1,std::numeric_limits<int>::max()));};
    const auto audio_permission=[gfx_require_window_permission](Interpreter& interp,audio::Handle h,const char* name){
        if(audio::is_native(h))gfx_require_window_permission(interp,name);
    };
    def("audio_available",0,[gfx_require_window_permission](Interpreter& interp,const std::vector<Value>&)->Value{
        gfx_require_window_permission(interp,"audio_available");return Value(audio::device_available());
    });
    def("audio_open",1,[ui_bool,gfx_require_window_permission](Interpreter& interp,const std::vector<Value>& a)->Value{
        const bool native=ui_bool(a[0]);if(native)gfx_require_window_permission(interp,"audio_open");
        return Value(static_cast<double>(audio::open(native)));
    });
    def("audio_close",1,[audio_handle,audio_permission](Interpreter& interp,const std::vector<Value>& a)->Value{
        audio_permission(interp,audio_handle(a[0]),"audio_close");
        audio::close(audio_handle(a[0]));return Value();
    });
    def("audio_load_wav",2,[audio_handle,audio_permission](Interpreter& interp,const std::vector<Value>& a)->Value{
        audio_permission(interp,audio_handle(a[0]),"audio_load_wav");
        if(!a[1].is_string())throw std::runtime_error("audio_load_wav expects a filename.");
        return Value(static_cast<double>(audio::add_clip(audio_handle(a[0]),audio::load_wav(a[1].as_string()))));
    });
    def("audio_pcm",4,[audio_handle,gfx_int,audio_permission](Interpreter& interp,const std::vector<Value>& a)->Value{
        audio_permission(interp,audio_handle(a[0]),"audio_pcm");
        if(!a[3].is_array()||!a[3].as_array())throw std::runtime_error("audio_pcm expects a bounded PCM sample array.");
        audio::Clip clip{static_cast<std::uint32_t>(gfx_int(a[1],"sample rate",8000,192000)),
            static_cast<std::uint16_t>(gfx_int(a[2],"channels",1,2)),{}};
        {
            const auto values=a[3].as_array();std::lock_guard lock(concurrency::ContainerLock::get_mutex(values.get()));
            if(values->empty()||values->size()>131072||values->size()%clip.channels)throw std::runtime_error("Invalid PCM sample count.");
            clip.pcm.reserve(values->size());
            for(const auto& sample:*values)clip.pcm.push_back(static_cast<std::int16_t>(gfx_int(sample,"PCM sample",-32768,32767)));
        }
        return Value(static_cast<double>(audio::add_clip(audio_handle(a[0]),std::move(clip))));
    });
    def("audio_unload",2,[audio_handle,audio_permission](Interpreter& interp,const std::vector<Value>& a)->Value{
        audio_permission(interp,audio_handle(a[0]),"audio_unload");
        audio::remove_clip(audio_handle(a[0]),audio_handle(a[1]));return Value();
    });
    def("audio_play",5,[audio_handle,gfx_int,ui_bool,audio_permission](Interpreter& interp,const std::vector<Value>& a)->Value{
        audio_permission(interp,audio_handle(a[0]),"audio_play");
        return Value(static_cast<double>(audio::play(audio_handle(a[0]),audio_handle(a[1]),
            gfx_int(a[2],"volume",0,1000),gfx_int(a[3],"pan",-1000,1000),ui_bool(a[4]))));
    });
    def("audio_stop",2,[audio_handle,audio_permission](Interpreter& interp,const std::vector<Value>& a)->Value{
        audio_permission(interp,audio_handle(a[0]),"audio_stop");return Value(audio::stop(audio_handle(a[0]),audio_handle(a[1])));});
    def("audio_playing",2,[audio_handle,audio_permission](Interpreter& interp,const std::vector<Value>& a)->Value{
        audio_permission(interp,audio_handle(a[0]),"audio_playing");return Value(audio::playing(audio_handle(a[0]),audio_handle(a[1])));});
    def("audio_render",2,[audio_handle,gfx_int,audio_permission](Interpreter& interp,const std::vector<Value>& a)->Value{
        audio_permission(interp,audio_handle(a[0]),"audio_render");
        const auto pcm=audio::render(audio_handle(a[0]),static_cast<std::size_t>(gfx_int(a[1],"frames",0,audio::max_mix_frames)));
        auto values=std::make_shared<std::vector<Value>>();values->reserve(pcm.size());
        for(auto n:pcm)values->emplace_back(static_cast<double>(n));
        return Value(values);
    });
    def("audio_pump",1,[audio_handle,gfx_require_window_permission](Interpreter& interp,const std::vector<Value>& a)->Value{
        gfx_require_window_permission(interp,"audio_pump");return Value(static_cast<double>(audio::pump(audio_handle(a[0]))));
    });
    def("audio_stats",1,[audio_handle,audio_permission](Interpreter& interp,const std::vector<Value>& a)->Value{
        audio_permission(interp,audio_handle(a[0]),"audio_stats");
        const auto s=audio::stats(audio_handle(a[0]));auto m=std::make_shared<std::unordered_map<std::string,Value>>();
        (*m)["native"]=Value(s.native);(*m)["running"]=Value(s.running);(*m)["queued_frames"]=Value(static_cast<double>(s.queued_frames));
        (*m)["clips"]=Value(static_cast<double>(s.mixer.clips));(*m)["voices"]=Value(static_cast<double>(s.mixer.voices));
        (*m)["clip_bytes"]=Value(static_cast<double>(s.mixer.clip_bytes));(*m)["frames_mixed"]=Value(static_cast<double>(s.mixer.frames_mixed));return Value(m);
    });
    def("gfx_gamepads_available",0,[gfx_require_window_permission](Interpreter& interp,const std::vector<Value>&)->Value{
        gfx_require_window_permission(interp,"gfx_gamepads_available");return Value(graphics::gamepads_available());
    });
    def("gfx_gamepads_open",0,[gfx_require_window_permission](Interpreter& interp,const std::vector<Value>&)->Value{
        gfx_require_window_permission(interp,"gfx_gamepads_open");return Value(graphics::gamepads_open());
    });
    def("gfx_gamepads_close",0,[gfx_require_window_permission](Interpreter& interp,const std::vector<Value>&)->Value{
        gfx_require_window_permission(interp,"gfx_gamepads_close");return Value(graphics::gamepads_close());
    });
    def("gfx_gamepads_poll",0,[gfx_require_window_permission](Interpreter& interp,const std::vector<Value>&)->Value{
        gfx_require_window_permission(interp,"gfx_gamepads_poll");
        const auto input=graphics::gamepads_poll();
        auto list=std::make_shared<std::vector<Value>>();list->reserve(input.count);
        for(std::size_t i=0;i<input.count;++i){
            const auto& pad=input.pads[i];
            auto axes=std::make_shared<std::vector<Value>>();axes->reserve(pad.axes.size());
            for(const auto axis:pad.axes)axes->emplace_back(static_cast<int>(axis));
            auto row=std::make_shared<std::vector<Value>>();
            row->reserve(5);row->emplace_back(static_cast<double>(pad.id));row->emplace_back(axes);
            row->emplace_back(static_cast<double>(pad.buttons));row->emplace_back(static_cast<double>(pad.pressed));
            row->emplace_back(static_cast<double>(pad.released));list->emplace_back(row);
        }
        auto result=std::make_shared<std::unordered_map<std::string,Value>>();
        (*result)["pads"]=Value(list);(*result)["overflow"]=Value(input.overflow);return Value(result);
    });
    def("gfx_available", 0, [gfx_require_window_permission](Interpreter& interp, const std::vector<Value>&) -> Value {
        gfx_require_window_permission(interp,"gfx_available");
        return Value(graphics::window_available());
    });
    def("gfx_canvas", 2, [gfx_int](Interpreter&, const std::vector<Value>& a) -> Value {
        return Value(static_cast<double>(graphics::canvas(gfx_int(a[0],"width",1,4096),gfx_int(a[1],"height",1,4096))));
    });
    def("gfx_canvas_size",1,[gfx_handle](Interpreter&,const std::vector<Value>& a)->Value {
        const auto size=graphics::canvas_size(gfx_handle(a[0]));
        return Value(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{
            Value(size.width),Value(size.height)}));
    });
    def("gfx_canvas_resize",4,[gfx_handle,gfx_int,ui_bool](Interpreter&,const std::vector<Value>& a)->Value {
        return Value(graphics::resize_canvas(gfx_handle(a[0]),
            gfx_int(a[1],"canvas width",1,4096),gfx_int(a[2],"canvas height",1,4096),ui_bool(a[3])));
    });
    def("gfx_canvas_resources",0,[](Interpreter&,const std::vector<Value>&)->Value {
        const auto s=graphics::canvas_resources();
        auto m=std::make_shared<std::unordered_map<std::string,Value>>();
        (*m)["count"]=Value(static_cast<double>(s.count));
        (*m)["pixel_bytes"]=Value(static_cast<double>(s.pixel_bytes));
        (*m)["depth_bytes"]=Value(static_cast<double>(s.depth_bytes));return Value(m);
    });
    def("gfx_open", 3, [gfx_int,gfx_require_window_permission](Interpreter& interp, const std::vector<Value>& a) -> Value {
        gfx_require_window_permission(interp,"gfx_open");
        if (!a[0].is_string()) throw std::runtime_error("gfx_open expects a title string.");
        return Value(static_cast<double>(graphics::open_window(a[0].as_string(),gfx_int(a[1],"width",1,4096),gfx_int(a[2],"height",1,4096))));
    });
    def("gfx_open_resizable",3,[gfx_int,gfx_require_window_permission](Interpreter& interp,const std::vector<Value>& a)->Value {
        gfx_require_window_permission(interp,"gfx_open_resizable");
        if(!a[0].is_string())throw std::runtime_error("gfx_open_resizable expects a title string.");
        return Value(static_cast<double>(graphics::open_window(a[0].as_string(),gfx_int(a[1],"width",1,4096),gfx_int(a[2],"height",1,4096),true)));
    });
    def_active("gfx_open_with_renderer",5,[gfx_int,ui_bool,gfx_require_window_permission](Interpreter& interp,const std::vector<Value>& a)->Value{
        gfx_require_window_permission(interp,"gfx_open_with_renderer");
        try{
            if(!a[0].is_string()||!a[4].is_string())throw std::runtime_error("Window title and renderer mode require strings.");
            const auto& mode=a[4].as_string();graphics::RendererMode selected;
            if(mode=="auto")selected=graphics::RendererMode::Automatic;
            else if(mode=="software")selected=graphics::RendererMode::Software;
            else if(mode=="accelerated")selected=graphics::RendererMode::Accelerated;
            else if(mode=="accelerated_vsync")selected=graphics::RendererMode::AcceleratedVsync;
            else throw std::runtime_error("Unknown renderer mode.");
            return Value(static_cast<double>(graphics::open_window(a[0].as_string(),gfx_int(a[1],"width",1,4096),gfx_int(a[2],"height",1,4096),ui_bool(a[3]),selected)));
        }catch(const RuntimeError&){throw;}catch(const std::runtime_error& e){throw RuntimeError(Token{TokenType::Identifier,"gfx_open_with_renderer",0,0},e.what());}
    });
    def_active("gfx_renderer_info",1,[gfx_handle,gfx_require_window_permission](Interpreter& interp,const std::vector<Value>& a)->Value{
        gfx_require_window_permission(interp,"gfx_renderer_info");const auto info=graphics::renderer_info(gfx_handle(a[0]));
        auto result=std::make_shared<std::unordered_map<std::string,Value>>();
        (*result)["window"]=Value(info.window);(*result)["available"]=Value(info.available);(*result)["name"]=Value(info.name);
        (*result)["software"]=Value(info.software);(*result)["accelerated"]=Value(info.accelerated);(*result)["vsync"]=Value(info.vsync);
        (*result)["target_texture"]=Value(info.target_texture);
        (*result)["max_texture_width"]=Value(info.max_texture_width);(*result)["max_texture_height"]=Value(info.max_texture_height);return Value(result);
    });
    def("gfx_window_set_size",3,[gfx_handle,gfx_int,gfx_require_window_permission](Interpreter& interp,const std::vector<Value>& a)->Value {
        gfx_require_window_permission(interp,"gfx_window_set_size");
        graphics::request_window_size(gfx_handle(a[0]),gfx_int(a[1],"width",1,4096),gfx_int(a[2],"height",1,4096));return Value();
    });
    def("gfx_close", 1, [gfx_handle](Interpreter&, const std::vector<Value>& a) -> Value {
        graphics::close(gfx_handle(a[0])); return Value();
    });
    def("gfx_clear", 4, [gfx_handle,gfx_color](Interpreter&, const std::vector<Value>& a) -> Value {
        graphics::clear(gfx_handle(a[0]),gfx_color(a,1)); return Value();
    });
    def("gfx_pixel", 6, [gfx_handle,gfx_coord,gfx_color](Interpreter&, const std::vector<Value>& a) -> Value {
        graphics::pixel(gfx_handle(a[0]),gfx_coord(a[1]),gfx_coord(a[2]),gfx_color(a,3)); return Value();
    });
    def("gfx_get_pixel", 3, [gfx_handle,gfx_coord](Interpreter&, const std::vector<Value>& a) -> Value {
        const auto c=graphics::get_pixel(gfx_handle(a[0]),gfx_coord(a[1]),gfx_coord(a[2]));
        return Value(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{
            Value(static_cast<double>(c.r)),Value(static_cast<double>(c.g)),Value(static_cast<double>(c.b))}));
    });
    def("gfx_rect", 8, [gfx_handle,gfx_coord,gfx_color](Interpreter&, const std::vector<Value>& a) -> Value {
        graphics::rectangle(gfx_handle(a[0]),gfx_coord(a[1]),gfx_coord(a[2]),gfx_coord(a[3]),gfx_coord(a[4]),gfx_color(a,5)); return Value();
    });
    def_active("gfx_rect_batch",2,[gfx_handle,gfx_coord,gfx_int,gfx_color](Interpreter&,const std::vector<Value>& a)->Value{
        const auto entries=graphics::script_input::bounded(a[1],graphics::max_rectangle_commands,"Rectangle batch requires a bounded array.");
        std::vector<graphics::RectangleCommand> commands;commands.reserve(entries.size());
        for(const auto& entry:entries){
            const auto row=graphics::script_input::fixed<8>(entry,"Rectangle command requires [x,y,width,height,r,g,b,a].");
            auto color=gfx_color(row,4);color.a=static_cast<std::uint8_t>(gfx_int(row[7],"alpha",0,255));
            commands.push_back({gfx_coord(row[0]),gfx_coord(row[1]),gfx_coord(row[2]),gfx_coord(row[3]),color});
        }
        return Value(static_cast<double>(graphics::rectangle_batch(gfx_handle(a[0]),commands)));
    });
    def("gfx_rounded_rect_rgba",10,[gfx_handle,gfx_coord,gfx_int,gfx_color](Interpreter&,const std::vector<Value>& a)->Value{
        auto color=gfx_color(a,6);color.a=static_cast<std::uint8_t>(gfx_int(a[9],"alpha",0,255));
        graphics::rounded_rectangle(gfx_handle(a[0]),gfx_coord(a[1]),gfx_coord(a[2]),gfx_int(a[3],"width",1,4096),gfx_int(a[4],"height",1,4096),gfx_int(a[5],"radius",0,4096),color);return Value();
    });
    def("gfx_ellipse_rgba",9,[gfx_handle,gfx_coord,gfx_int,gfx_color](Interpreter&,const std::vector<Value>& a)->Value{
        auto color=gfx_color(a,5);color.a=static_cast<std::uint8_t>(gfx_int(a[8],"alpha",0,255));
        graphics::ellipse(gfx_handle(a[0]),gfx_coord(a[1]),gfx_coord(a[2]),gfx_int(a[3],"width",1,4096),gfx_int(a[4],"height",1,4096),color);return Value();
    });
    def("gfx_ellipse_aa_rgba",9,[gfx_handle,gfx_coord,gfx_int,gfx_color](Interpreter&,const std::vector<Value>& a)->Value{
        auto color=gfx_color(a,5);color.a=static_cast<std::uint8_t>(gfx_int(a[8],"alpha",0,255));
        graphics::ellipse_aa(gfx_handle(a[0]),gfx_coord(a[1]),gfx_coord(a[2]),gfx_int(a[3],"width",1,4096),gfx_int(a[4],"height",1,4096),color);return Value();
    });
    def("gfx_rounded_rect_aa_rgba",10,[gfx_handle,gfx_coord,gfx_int,gfx_color](Interpreter&,const std::vector<Value>& a)->Value{
        auto color=gfx_color(a,6);color.a=static_cast<std::uint8_t>(gfx_int(a[9],"alpha",0,255));
        graphics::rounded_rectangle_aa(gfx_handle(a[0]),gfx_coord(a[1]),gfx_coord(a[2]),gfx_int(a[3],"width",1,4096),gfx_int(a[4],"height",1,4096),gfx_int(a[5],"radius",0,4096),color);return Value();
    });
    def("gfx_ellipse_outline_aa_rgba",10,[gfx_handle,gfx_coord,gfx_int,gfx_color](Interpreter&,const std::vector<Value>& a)->Value{
        auto color=gfx_color(a,6);color.a=static_cast<std::uint8_t>(gfx_int(a[9],"alpha",0,255));
        graphics::ellipse_outline_aa(gfx_handle(a[0]),gfx_coord(a[1]),gfx_coord(a[2]),gfx_int(a[3],"width",1,4096),gfx_int(a[4],"height",1,4096),gfx_int(a[5],"thickness",1,4096),color);return Value();
    });
    def("gfx_rounded_outline_aa_rgba",11,[gfx_handle,gfx_coord,gfx_int,gfx_color](Interpreter&,const std::vector<Value>& a)->Value{
        auto color=gfx_color(a,7);color.a=static_cast<std::uint8_t>(gfx_int(a[10],"alpha",0,255));
        graphics::rounded_outline_aa(gfx_handle(a[0]),gfx_coord(a[1]),gfx_coord(a[2]),gfx_int(a[3],"width",1,4096),gfx_int(a[4],"height",1,4096),gfx_int(a[5],"radius",0,4096),gfx_int(a[6],"thickness",1,4096),color);return Value();
    });
    const auto polygon_builtin=[gfx_handle,gfx_int](const std::vector<Value>& a,bool aa)->Value{
        const auto entries=graphics::script_input::bounded(a[1],graphics::max_polygon_points,"Polygon requires at most 1024 points.");
        std::vector<graphics::PolygonPoint> points;points.reserve(entries.size());
        constexpr int limit=graphics::max_polygon_coordinate;
        for(const auto& entry:entries){
            const auto p=graphics::script_input::fixed<2>(entry,"Polygon point requires [x,y].");
            points.push_back({gfx_int(p[0],"x",-limit,limit),gfx_int(p[1],"y",-limit,limit)});
        }
        const auto c=graphics::script_input::fixed<4>(a[2],"Polygon color requires four RGBA components.");
        const graphics::Color rgba{static_cast<std::uint8_t>(gfx_int(c[0],"red",0,255)),static_cast<std::uint8_t>(gfx_int(c[1],"green",0,255)),static_cast<std::uint8_t>(gfx_int(c[2],"blue",0,255)),static_cast<std::uint8_t>(gfx_int(c[3],"alpha",0,255))};
        if(aa)graphics::fill_polygon_aa(gfx_handle(a[0]),points,rgba);
        else graphics::fill_polygon(gfx_handle(a[0]),points,rgba);
        return Value();
    };
    def("gfx_fill_polygon",3,[polygon_builtin](Interpreter&,const std::vector<Value>& a)->Value{return polygon_builtin(a,false);});
    def("gfx_fill_polygon_aa",3,[polygon_builtin](Interpreter&,const std::vector<Value>& a)->Value{return polygon_builtin(a,true);});
    def("gfx_gradient_radial",7,[gfx_handle,gfx_coord,gfx_int](Interpreter&,const std::vector<Value>& a)->Value{
        const auto color=[&](const Value& v){
            const auto c=graphics::script_input::fixed<4>(v,"Gradient color requires four RGBA components.");
            return graphics::Color{static_cast<std::uint8_t>(gfx_int(c[0],"red",0,255)),static_cast<std::uint8_t>(gfx_int(c[1],"green",0,255)),static_cast<std::uint8_t>(gfx_int(c[2],"blue",0,255)),static_cast<std::uint8_t>(gfx_int(c[3],"alpha",0,255))};
        };
        graphics::gradient_radial(gfx_handle(a[0]),gfx_coord(a[1]),gfx_coord(a[2]),gfx_int(a[3],"width",1,4096),gfx_int(a[4],"height",1,4096),color(a[5]),color(a[6]));return Value();
    });
    def("gfx_gradient_rect",8,[gfx_handle,gfx_coord,gfx_int,ui_bool](Interpreter&,const std::vector<Value>& a)->Value{
        const auto color=[&](const Value& v){
            const auto c=graphics::script_input::fixed<4>(v,"Gradient color requires four RGBA components.");
            return graphics::Color{static_cast<std::uint8_t>(gfx_int(c[0],"red",0,255)),static_cast<std::uint8_t>(gfx_int(c[1],"green",0,255)),static_cast<std::uint8_t>(gfx_int(c[2],"blue",0,255)),static_cast<std::uint8_t>(gfx_int(c[3],"alpha",0,255))};
        };
        graphics::gradient_rectangle(gfx_handle(a[0]),gfx_coord(a[1]),gfx_coord(a[2]),gfx_int(a[3],"width",1,4096),gfx_int(a[4],"height",1,4096),color(a[5]),color(a[6]),ui_bool(a[7]));return Value();
    });
    def("gfx_line", 8, [gfx_handle,gfx_coord,gfx_color](Interpreter&, const std::vector<Value>& a) -> Value {
        graphics::line(gfx_handle(a[0]),gfx_coord(a[1]),gfx_coord(a[2]),gfx_coord(a[3]),gfx_coord(a[4]),gfx_color(a,5)); return Value();
    });
    def("gfx_present", 1, [gfx_handle](Interpreter&, const std::vector<Value>& a) -> Value {
        graphics::present(gfx_handle(a[0])); return Value();
    });
    def_active("gfx_present_stats",1,[gfx_handle](Interpreter&,const std::vector<Value>& a)->Value {
        const auto s=graphics::present_stats(gfx_handle(a[0]));
        auto m=std::make_shared<std::unordered_map<std::string,Value>>();
        (*m)["frames"]=Value(static_cast<double>(s.frames));
        (*m)["full_uploads"]=Value(static_cast<double>(s.full_uploads));
        (*m)["partial_uploads"]=Value(static_cast<double>(s.partial_uploads));
        (*m)["skipped_uploads"]=Value(static_cast<double>(s.skipped_uploads));
        (*m)["uploaded_pixels"]=Value(static_cast<double>(s.uploaded_pixels));
        (*m)["last_upload_pixels"]=Value(static_cast<double>(s.last_upload_pixels));
        (*m)["last_upload_rectangles"]=Value(static_cast<double>(s.last_upload_rectangles));return Value(m);
    });
    def("gfx_ui_input",2,[gfx_handle,ui_bool](Interpreter&,const std::vector<Value>& a)->Value {
        graphics::ordered_ui_input(gfx_handle(a[0]),ui_bool(a[1]));return Value();
    });
    def("gfx_text_input",2,[gfx_handle,ui_bool](Interpreter&,const std::vector<Value>& a)->Value {
        graphics::text_input(gfx_handle(a[0]),ui_bool(a[1]));return Value();
    });
    def("gfx_ui_wheel_input",2,[gfx_handle,ui_bool,gfx_require_window_permission](Interpreter& interp,const std::vector<Value>& a)->Value {
        gfx_require_window_permission(interp,"gfx_ui_wheel_input");
        graphics::ordered_wheel_input(gfx_handle(a[0]),ui_bool(a[1]));return Value();
    });
    def("gfx_ui_drag_input",2,[gfx_handle,ui_bool,gfx_require_window_permission](Interpreter& interp,const std::vector<Value>& a)->Value {
        gfx_require_window_permission(interp,"gfx_ui_drag_input");
        graphics::ordered_drag_input(gfx_handle(a[0]),ui_bool(a[1]));return Value();
    });
    def("gfx_ui_clipboard_input",2,[gfx_handle,ui_bool,gfx_require_window_permission](Interpreter& interp,const std::vector<Value>& a)->Value {
        gfx_require_window_permission(interp,"gfx_ui_clipboard_input");
        return Value(graphics::ordered_clipboard_input(gfx_handle(a[0]),ui_bool(a[1])));
    });
    def("gfx_poll", 1, [gfx_handle](Interpreter&, const std::vector<Value>& a) -> Value {
        return graphics::script_input::poll_value(graphics::poll(gfx_handle(a[0])));
    });
    def("gfx_key", 2, [gfx_handle](Interpreter&, const std::vector<Value>& a) -> Value {
        if (!a[1].is_string()) throw std::runtime_error("gfx_key expects a key name.");
        return Value(graphics::key_down(gfx_handle(a[0]),a[1].as_string()));
    });
    def("gfx_key_pressed", 2, [gfx_handle](Interpreter&, const std::vector<Value>& a) -> Value {
        if (!a[1].is_string()) throw std::runtime_error("gfx_key_pressed expects a key name.");
        return Value(graphics::key_pressed(gfx_handle(a[0]),a[1].as_string()));
    });
    def("gfx_key_released", 2, [gfx_handle](Interpreter&, const std::vector<Value>& a) -> Value {
        if (!a[1].is_string()) throw std::runtime_error("gfx_key_released expects a key name.");
        return Value(graphics::key_released(gfx_handle(a[0]),a[1].as_string()));
    });
    def("gfx_text", 8, [gfx_handle,gfx_coord,gfx_int,gfx_color](Interpreter&, const std::vector<Value>& a) -> Value {
        if (!a[3].is_string()) throw std::runtime_error("gfx_text expects a string.");
        graphics::text(gfx_handle(a[0]),gfx_coord(a[1]),gfx_coord(a[2]),a[3].as_string(),
                       gfx_int(a[4],"text scale",1,64),gfx_color(a,5));return Value();
    });
    def("gfx_text_size", 2, [gfx_int](Interpreter&, const std::vector<Value>& a) -> Value {
        if (!a[0].is_string()) throw std::runtime_error("gfx_text_size expects a string.");
        auto size=graphics::text_size(a[0].as_string(),gfx_int(a[1],"text scale",1,64));
        return Value(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{
            Value(static_cast<double>(size.width)),Value(static_cast<double>(size.height))}));
    });
    def("gfx_font_available",0,[require_font_permission](Interpreter& interp,const std::vector<Value>&)->Value {
        require_font_permission(interp,"gfx_font_available");return Value(graphics::font::available());
    });
    def("gfx_font_load",2,[gfx_int,require_font_permission](Interpreter& interp,const std::vector<Value>& a)->Value {
        require_font_permission(interp,"gfx_font_load");
        if(!a[0].is_string())throw std::runtime_error("gfx_font_load expects a path.");
        return Value(static_cast<double>(graphics::font::load(a[0].as_string(),gfx_int(a[1],"font pixels",4,128))));
    });
    def("gfx_font_shaping_available",0,[require_font_permission](Interpreter& interp,const std::vector<Value>&)->Value {
        require_font_permission(interp,"gfx_font_shaping_available");return Value(graphics::font::shaping_available());
    });
    def("gfx_font_load_shaped",2,[gfx_int,require_font_permission](Interpreter& interp,const std::vector<Value>& a)->Value {
        require_font_permission(interp,"gfx_font_load_shaped");
        if(!a[0].is_string())throw std::runtime_error("gfx_font_load_shaped expects a path.");
        return Value(static_cast<double>(graphics::font::load_shaped(a[0].as_string(),gfx_int(a[1],"font pixels",4,128))));
    });
    def("gfx_font_caret",3,[font_handle,gfx_int,require_font_permission](Interpreter& interp,const std::vector<Value>& a)->Value {
        require_font_permission(interp,"gfx_font_caret");
        if(!a[1].is_string())throw std::runtime_error("gfx_font_caret expects text.");
        return Value(static_cast<double>(graphics::font::caret(font_handle(a[0]),a[1].as_string(),
            static_cast<std::size_t>(gfx_int(a[2],"UTF-8 byte offset",0,4096)))));
    });
    def("gfx_font_hit_caret",3,[font_handle,gfx_coord,require_font_permission](Interpreter& interp,const std::vector<Value>& a)->Value {
        require_font_permission(interp,"gfx_font_hit_caret");
        if(!a[1].is_string())throw std::runtime_error("gfx_font_hit_caret expects text.");
        auto p=graphics::font::hit_visual(font_handle(a[0]),a[1].as_string(),gfx_coord(a[2]));
        return Value(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{
            Value(static_cast<double>(p.byte)),Value(static_cast<double>(p.x)),Value(p.trailing)}));
    });
    def("gfx_font_close",1,[font_handle](Interpreter&,const std::vector<Value>& a)->Value {
        graphics::font::close(font_handle(a[0]));return Value();
    });
    def("gfx_font_measure",2,[font_handle,require_font_permission](Interpreter& interp,const std::vector<Value>& a)->Value {
        require_font_permission(interp,"gfx_font_measure");
        if(!a[1].is_string())throw std::runtime_error("gfx_font_measure expects text.");
        const auto m=graphics::font::measure(font_handle(a[0]),a[1].as_string());
        return Value(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{Value(static_cast<double>(m.width)),
            Value(static_cast<double>(m.line_height)),Value(static_cast<double>(m.ascender))}));
    });
    def("gfx_font_text",8,[gfx_handle,font_handle,gfx_coord,gfx_color,require_font_permission](Interpreter& interp,const std::vector<Value>& a)->Value {
        require_font_permission(interp,"gfx_font_text");
        if(!a[4].is_string())throw std::runtime_error("gfx_font_text expects text.");
        graphics::font_text(gfx_handle(a[0]),font_handle(a[1]),gfx_coord(a[2]),gfx_coord(a[3]),a[4].as_string(),gfx_color(a,5));
        return Value();
    });
    def("gfx_font_stats",1,[font_handle](Interpreter&,const std::vector<Value>& a)->Value {
        const auto s=graphics::font::stats(font_handle(a[0]));
        auto m=std::make_shared<std::unordered_map<std::string,Value>>();
        (*m)["glyphs"]=Value(static_cast<double>(s.glyphs));(*m)["mask_bytes"]=Value(static_cast<double>(s.mask_bytes));
        (*m)["file_bytes"]=Value(static_cast<double>(s.file_bytes));(*m)["hits"]=Value(static_cast<double>(s.hits));
        (*m)["misses"]=Value(static_cast<double>(s.misses));(*m)["evictions"]=Value(static_cast<double>(s.evictions));
        (*m)["shaped_runs"]=Value(static_cast<double>(s.shaped_runs));(*m)["shape_bytes"]=Value(static_cast<double>(s.shape_bytes));
        (*m)["shape_hits"]=Value(static_cast<double>(s.shape_hits));(*m)["shape_misses"]=Value(static_cast<double>(s.shape_misses));
        (*m)["shape_evictions"]=Value(static_cast<double>(s.shape_evictions));return Value(m);
    });
    def("gfx_save_ppm", 2, [gfx_handle](Interpreter& interp, const std::vector<Value>& a) -> Value {
        if (interp.sandbox().enabled && !interp.sandbox().allow_fs_write)
            throw std::runtime_error("Security violation: gfx_save_ppm is blocked by sandbox policy.");
        if (!a[1].is_string()) throw std::runtime_error("gfx_save_ppm expects a path string.");
        return Value(graphics::save_ppm(gfx_handle(a[0]),a[1].as_string()));
    });

    def("gfx_save_png",2,[gfx_handle](Interpreter& interp,const std::vector<Value>& a)->Value{
        if(interp.sandbox().enabled&&!interp.sandbox().allow_fs_write)
            throw RuntimeError(Token{TokenType::Identifier,"gfx_save_png",0,0},"Security violation: gfx_save_png is blocked by sandbox policy.");
        if(!a[1].is_string())throw RuntimeError(Token{TokenType::Identifier,"gfx_save_png",0,0},"gfx_save_png expects a path string.");
        return Value(graphics::save_png(gfx_handle(a[0]),a[1].as_string()));
    });
    def_active("gfx_png_available",0,[](Interpreter& interp,const std::vector<Value>&)->Value{
        if(interp.sandbox().enabled&&!interp.sandbox().allow_ffi)throw RuntimeError(Token{TokenType::Identifier,"gfx_png_available",0,0},"Security violation: PNG native codec loading is blocked by sandbox policy.");
        return Value(graphics::png_available());
    });
    def_active("gfx_load_png",1,[](Interpreter& interp,const std::vector<Value>& a)->Value{
        if(interp.sandbox().enabled&&!interp.sandbox().allow_ffi)throw RuntimeError(Token{TokenType::Identifier,"gfx_load_png",0,0},"Security violation: PNG native codec loading is blocked by sandbox policy.");
        if(!a[0].is_string())throw RuntimeError(Token{TokenType::Identifier,"gfx_load_png",0,0},"gfx_load_png expects a path string.");
        try{return Value(static_cast<double>(graphics::load_png(a[0].as_string())));}
        catch(const RuntimeError&){throw;}catch(const std::runtime_error& e){throw RuntimeError(Token{TokenType::Identifier,"gfx_load_png",0,0},e.what());}
    });
    def("gfx_load_ppm", 1, [](Interpreter&, const std::vector<Value>& a) -> Value {
        if (!a[0].is_string()) throw std::runtime_error("gfx_load_ppm expects a path string.");
        return Value(static_cast<double>(graphics::load_ppm(a[0].as_string())));
    });
    def_active("gfx_copy_region",8,[gfx_handle,gfx_coord](Interpreter&,const std::vector<Value>& a)->Value{
        return Value(static_cast<double>(graphics::copy_region(gfx_handle(a[0]),gfx_handle(a[1]),
            gfx_coord(a[2]),gfx_coord(a[3]),gfx_coord(a[4]),gfx_coord(a[5]),gfx_coord(a[6]),gfx_coord(a[7]))));
    });
    def("gfx_blit", 5, [gfx_handle,gfx_coord,gfx_int](Interpreter&, const std::vector<Value>& a) -> Value {
        graphics::blit(gfx_handle(a[0]),gfx_handle(a[1]),gfx_coord(a[2]),gfx_coord(a[3]),
                       static_cast<uint8_t>(gfx_int(a[4],"opacity",0,255))); return Value();
    });
    def("gfx_clear_rgba",5,[gfx_handle,gfx_color,gfx_int](Interpreter&,const std::vector<Value>& a)->Value{
        auto color=gfx_color(a,1);color.a=static_cast<std::uint8_t>(gfx_int(a[4],"alpha",0,255));
        graphics::clear(gfx_handle(a[0]),color);return Value();
    });
    def("gfx_pixel_rgba",7,[gfx_handle,gfx_coord,gfx_color,gfx_int](Interpreter&,const std::vector<Value>& a)->Value{
        auto color=gfx_color(a,3);color.a=static_cast<std::uint8_t>(gfx_int(a[6],"alpha",0,255));
        graphics::pixel(gfx_handle(a[0]),gfx_coord(a[1]),gfx_coord(a[2]),color);return Value();
    });
    def("gfx_get_pixel_rgba",3,[gfx_handle,gfx_coord](Interpreter&,const std::vector<Value>& a)->Value{
        const auto c=graphics::get_pixel(gfx_handle(a[0]),gfx_coord(a[1]),gfx_coord(a[2]));
        return Value(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{
            Value(static_cast<double>(c.r)),Value(static_cast<double>(c.g)),Value(static_cast<double>(c.b)),Value(static_cast<double>(c.a))}));
    });
    const auto gfx_sprite_commands=[gfx_coord,gfx_int,ui_bool](const Value& commands){
        if(!commands.is_array()||!commands.as_array())
            throw std::runtime_error("Sprite batch expects a bounded array of sprite commands.");
        std::vector<Value> entries;
        {
            const auto outer=commands.as_array();
            std::lock_guard lock(concurrency::ContainerLock::get_mutex(outer.get()));
            if(outer->size()>graphics::max_sprite_commands)
                throw std::runtime_error("Sprite batch capacity exceeded.");
            entries=*outer;
        }
        std::vector<graphics::Sprite> sprites;sprites.reserve(entries.size());
        for(const auto& entry:entries){
            if(!entry.is_array()||!entry.as_array())
                throw std::runtime_error("Sprite command requires an array.");
            const auto inner=entry.as_array();
            std::lock_guard lock(concurrency::ContainerLock::get_mutex(inner.get()));
            const auto& row=*inner;
            if(row.size()!=9&&row.size()!=11)
                throw std::runtime_error("Sprite expects [sx,sy,sw,sh,x,y,w,h,opacity] with optional two flip flags.");
            sprites.push_back({gfx_int(row[0],"source x",0,4096),gfx_int(row[1],"source y",0,4096),
                gfx_int(row[2],"source width",1,4096),gfx_int(row[3],"source height",1,4096),
                gfx_coord(row[4]),gfx_coord(row[5]),gfx_int(row[6],"sprite width",1,4096),gfx_int(row[7],"sprite height",1,4096),
                static_cast<std::uint8_t>(gfx_int(row[8],"opacity",0,255)),
                row.size()==11&&ui_bool(row[9]),row.size()==11&&ui_bool(row[10])});
        }
        return sprites;
    };
    def_active("gfx_blit_sprites",3,[gfx_handle,gfx_sprite_commands](Interpreter&,const std::vector<Value>& a)->Value{
        graphics::blit_sprites(gfx_handle(a[0]),gfx_handle(a[1]),gfx_sprite_commands(a[2]));return Value();
    });
    def_active("gfx_blit_sprites_smooth",3,[gfx_handle,gfx_sprite_commands](Interpreter&,const std::vector<Value>& a)->Value{
        graphics::blit_sprites_smooth(gfx_handle(a[0]),gfx_handle(a[1]),gfx_sprite_commands(a[2]));return Value();
    });
    def_active("gfx_blit_sprite_layers",2,[gfx_handle,gfx_coord,gfx_int,ui_bool](Interpreter&,const std::vector<Value>& a)->Value{
        const auto entries=graphics::script_input::bounded(a[1],graphics::max_sprite_commands,"Sprite layers expect a bounded array.");
        std::vector<graphics::SourcedSprite> sprites;sprites.reserve(entries.size());
        for(const auto& entry:entries){
            if(!entry.is_array()||!entry.as_array())throw std::runtime_error("Sprite layer requires an array.");
            const auto inner=entry.as_array();std::lock_guard lock(concurrency::ContainerLock::get_mutex(inner.get()));
            const auto& row=*inner;
            const bool flip=row.size()==12||row.size()==13;
            const bool filter=row.size()==11||row.size()==13;
            if(row.size()!=10&&!flip&&!filter)
                throw std::runtime_error("Sprite layer expects [source,sx,sy,sw,sh,x,y,w,h,opacity] with optional two flip flags and optional filter.");
            bool smooth=false;
            if(filter){
                const auto& name=row.back();
                if(!name.is_string()||(name.as_string()!="nearest"&&name.as_string()!="smooth"))
                    throw std::runtime_error("Sprite layer filter must be nearest or smooth.");
                smooth=name.as_string()=="smooth";
            }
            sprites.push_back({gfx_handle(row[0]),{gfx_int(row[1],"source x",0,4096),gfx_int(row[2],"source y",0,4096),
                gfx_int(row[3],"source width",1,4096),gfx_int(row[4],"source height",1,4096),
                gfx_coord(row[5]),gfx_coord(row[6]),gfx_int(row[7],"sprite width",1,4096),gfx_int(row[8],"sprite height",1,4096),
                static_cast<std::uint8_t>(gfx_int(row[9],"opacity",0,255)),flip&&ui_bool(row[10]),flip&&ui_bool(row[11])},smooth});
        }
        graphics::blit_sprite_layers(gfx_handle(a[0]),sprites);return Value();
    });
    def_active("gfx_tilemap_create",6,[gfx_handle,gfx_int](Interpreter&,const std::vector<Value>& a)->Value{
        if(!a[5].is_array()||!a[5].as_array())throw std::runtime_error("Tile map cells require a flat array.");
        const auto array=a[5].as_array();std::vector<std::int32_t> tiles;
        {
            std::lock_guard lock(concurrency::ContainerLock::get_mutex(array.get()));
            if(array->size()>graphics::max_tilemap_cells)throw std::runtime_error("Tile map cell capacity exceeded.");
            tiles.reserve(array->size());
            for(const auto& item:*array)tiles.push_back(gfx_int(item,"tile index",-1,16777215));
        }
        return Value(static_cast<double>(graphics::create_tilemap(gfx_handle(a[0]),
            gfx_int(a[1],"tile width",1,4096),gfx_int(a[2],"tile height",1,4096),
            gfx_int(a[3],"map columns",1,4096),gfx_int(a[4],"map rows",1,4096),tiles)));
    });
    def_active("gfx_tilemap_update",2,[gfx_handle,gfx_int](Interpreter&,const std::vector<Value>& a)->Value{
        const auto entries=graphics::script_input::bounded(a[1],graphics::max_tilemap_updates,"Tile updates require a bounded array.");
        std::vector<graphics::TileUpdate> updates;updates.reserve(entries.size());
        for(const auto& entry:entries){
            const auto row=graphics::script_input::fixed<3>(entry,"Tile update requires [column,row,index].");
            updates.push_back({gfx_int(row[0],"tile column",0,4095),gfx_int(row[1],"tile row",0,4095),gfx_int(row[2],"tile index",-1,16777215)});
        }
        return Value(static_cast<double>(graphics::update_tilemap(gfx_handle(a[0]),updates)));
    });
    def_active("gfx_tilemap_at",3,[gfx_handle,gfx_int](Interpreter&,const std::vector<Value>& a)->Value{
        return Value(static_cast<double>(graphics::tilemap_at(gfx_handle(a[0]),gfx_int(a[1],"tile column",0,4095),gfx_int(a[2],"tile row",0,4095))));
    });
    def_active("gfx_tilemap_draw",7,[gfx_handle,gfx_coord,gfx_int](Interpreter&,const std::vector<Value>& a)->Value{
        return Value(static_cast<double>(graphics::draw_tilemap(gfx_handle(a[0]),gfx_handle(a[1]),
            gfx_coord(a[2]),gfx_coord(a[3]),gfx_int(a[4],"draw tile width",1,4096),gfx_int(a[5],"draw tile height",1,4096),
            static_cast<std::uint8_t>(gfx_int(a[6],"tile opacity",0,255)))));
    });
    def_active("gfx_tilemap_draw_world",7,[gfx_handle,gfx_coord,gfx_int](Interpreter&,const std::vector<Value>& a)->Value{
        return Value(static_cast<double>(graphics::draw_world_tilemap(gfx_handle(a[0]),gfx_handle(a[1]),
            gfx_coord(a[2]),gfx_coord(a[3]),gfx_int(a[4],"world tile width",1,4096),gfx_int(a[5],"world tile height",1,4096),
            static_cast<std::uint8_t>(gfx_int(a[6],"tile opacity",0,255)))));
    });
    def_active("gfx_tilemap_query",4,[gfx_handle,gfx_coord,gfx_int](Interpreter&,const std::vector<Value>& a)->Value{
        const auto world=graphics::script_input::fixed<4>(a[1],"Tile query needs [x,y,width,height].");
        const auto origin=graphics::script_input::fixed<2>(a[2],"Tile query origin needs [x,y].");
        const auto size=graphics::script_input::fixed<2>(a[3],"Tile query cell size needs [width,height].");
        const auto hits=graphics::query_tilemap(gfx_handle(a[0]),gfx_coord(world[0]),gfx_coord(world[1]),
            gfx_int(world[2],"query width",0,16777216),gfx_int(world[3],"query height",0,16777216),
            gfx_coord(origin[0]),gfx_coord(origin[1]),gfx_int(size[0],"tile width",1,4096),gfx_int(size[1],"tile height",1,4096));
        auto result=std::make_shared<std::vector<Value>>();result->reserve(hits.size());
        for(const auto& hit:hits)result->emplace_back(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{
            Value(hit.column),Value(hit.row),Value(static_cast<double>(hit.tile))}));
        return Value(result);
    });
    def_active("gfx_tilemap_stats",1,[gfx_handle](Interpreter&,const std::vector<Value>& a)->Value{
        const auto stats=graphics::tilemap_stats(gfx_handle(a[0]));auto m=std::make_shared<std::unordered_map<std::string,Value>>();
        (*m)["columns"]=Value(stats.columns);(*m)["rows"]=Value(stats.rows);(*m)["storage_bytes"]=Value(static_cast<double>(stats.storage_bytes));return Value(m);
    });
    def_active("gfx_tilemap_resources",0,[](Interpreter&,const std::vector<Value>&)->Value{
        const auto stats=graphics::tilemap_resources();auto m=std::make_shared<std::unordered_map<std::string,Value>>();
        (*m)["count"]=Value(static_cast<double>(stats.count));(*m)["storage_bytes"]=Value(static_cast<double>(stats.storage_bytes));return Value(m);
    });
    def_active("gfx_tilemap_close",1,[gfx_handle](Interpreter&,const std::vector<Value>& a)->Value{
        graphics::close_tilemap(gfx_handle(a[0]));return Value();
    });
    const auto animation_mode=[](const Value& mode){
        if(mode.is_string()){
            if(mode.as_string()=="loop")return graphics::AnimationMode::Loop;
            if(mode.as_string()=="once")return graphics::AnimationMode::Once;
            if(mode.as_string()=="pingpong")return graphics::AnimationMode::PingPong;
        }
        throw std::runtime_error("Animation mode expects loop, once or pingpong.");
    };
    const auto animation_elapsed=[](const Value& v){
        if(!v.is_number()||!std::isfinite(v.as_number())||v.as_number()<0||
           v.as_number()>9007199254740991.0||std::trunc(v.as_number())!=v.as_number())
            throw std::runtime_error("Animation elapsed time requires nonnegative exact integer milliseconds.");
        return static_cast<std::uint64_t>(v.as_number());
    };
    def_active("gfx_animation_create",2,[gfx_handle,gfx_int](Interpreter&,const std::vector<Value>& a)->Value{
        const auto entries=graphics::script_input::bounded(a[1],graphics::max_animation_frames,"Animation requires a bounded frame array.");
        std::vector<graphics::AnimationFrame> frames;frames.reserve(entries.size());
        for(const auto& item:entries){
            const auto f=graphics::script_input::fixed<5>(item,"Animation frame requires [x,y,width,height,duration_ms].");
            frames.push_back({gfx_int(f[0],"frame x",0,4096),gfx_int(f[1],"frame y",0,4096),
                gfx_int(f[2],"frame width",1,4096),gfx_int(f[3],"frame height",1,4096),gfx_int(f[4],"frame duration",1,60000)});
        }
        return Value(static_cast<double>(graphics::create_animation(gfx_handle(a[0]),frames)));
    });
    def_active("gfx_animation_sample",3,[gfx_handle,animation_mode,animation_elapsed](Interpreter&,const std::vector<Value>& a)->Value{
        const auto f=graphics::sample_animation(gfx_handle(a[0]),animation_elapsed(a[1]),animation_mode(a[2]));
        auto result=std::make_shared<std::vector<Value>>(std::initializer_list<Value>{Value(static_cast<double>(f.frame)),
            Value(f.x),Value(f.y),Value(f.width),Value(f.height),Value(static_cast<double>(f.remaining_ms)),Value(f.finished)});
        return Value(result);
    });
    def_active("gfx_animation_draw_batch",2,[gfx_handle,gfx_coord,gfx_int,ui_bool,animation_mode,animation_elapsed](Interpreter&,const std::vector<Value>& a)->Value{
        const auto entries=graphics::script_input::bounded(a[1],graphics::max_sprite_commands,"Animation draw requires a bounded array.");
        std::vector<graphics::AnimationDraw> draws;draws.reserve(entries.size());
        for(const auto& entry:entries){
            if(!entry.is_array()||!entry.as_array())throw std::runtime_error("Animation draw requires an array.");
            const auto array=entry.as_array();std::lock_guard lock(concurrency::ContainerLock::get_mutex(array.get()));const auto& f=*array;
            if(f.size()!=8&&f.size()!=10)throw std::runtime_error("Animation draw requires [clip,elapsed,mode,x,y,w,h,opacity] and optional flips.");
            draws.push_back({gfx_handle(f[0]),animation_elapsed(f[1]),animation_mode(f[2]),gfx_coord(f[3]),gfx_coord(f[4]),
                gfx_int(f[5],"draw width",1,4096),gfx_int(f[6],"draw height",1,4096),static_cast<std::uint8_t>(gfx_int(f[7],"opacity",0,255)),
                f.size()==10&&ui_bool(f[8]),f.size()==10&&ui_bool(f[9])});
        }
        return Value(static_cast<double>(graphics::draw_animations(gfx_handle(a[0]),draws)));
    });
    def_active("gfx_animation_resources",0,[](Interpreter&,const std::vector<Value>&)->Value{
        const auto s=graphics::animation_resources();auto result=std::make_shared<std::unordered_map<std::string,Value>>();
        (*result)["count"]=Value(static_cast<double>(s.count));(*result)["storage_bytes"]=Value(static_cast<double>(s.storage_bytes));return Value(result);
    });
    def_active("gfx_animation_close",1,[gfx_handle](Interpreter&,const std::vector<Value>& a)->Value{
        graphics::close_animation(gfx_handle(a[0]));return Value();
    });
    const auto gfx_rotated_filter=[](const Value& name){
        if(!name.is_string()||(name.as_string()!="nearest"&&name.as_string()!="smooth"))
            throw std::runtime_error("Sprite filter must be nearest or smooth.");
        return name.as_string()=="smooth";
    };
    def_active("gfx_blit_rotated_sprites",3,[gfx_handle,gfx_coord,gfx_int,ui_bool,gfx_rotated_filter](Interpreter&,const std::vector<Value>& a)->Value{
        if(!a[2].is_array()||!a[2].as_array())throw std::runtime_error("Rotated sprite batch expects a bounded array.");
        std::vector<Value> entries;
        {
            const auto outer=a[2].as_array();std::lock_guard lock(concurrency::ContainerLock::get_mutex(outer.get()));
            if(outer->size()>graphics::max_sprite_commands)throw std::runtime_error("Rotated sprite batch capacity exceeded.");
            entries=*outer;
        }
        std::vector<graphics::RotatedSprite> sprites;sprites.reserve(entries.size());
        for(const auto& entry:entries){
            if(!entry.is_array()||!entry.as_array())throw std::runtime_error("Rotated sprite requires an array.");
            const auto inner=entry.as_array();std::lock_guard lock(concurrency::ContainerLock::get_mutex(inner.get()));const auto& row=*inner;
            const bool flip=row.size()==12||row.size()==13;
            const bool filter=row.size()==11||row.size()==13;
            if((row.size()!=10&&!flip&&!filter)||!row[row.size()-1-(filter?1:0)].is_number())
                throw std::runtime_error("Rotated sprite requires [sx,sy,sw,sh,x,y,w,h,opacity,angle] with optional flips before angle and filter after angle.");
            const bool smooth=filter&&gfx_rotated_filter(row.back());
            sprites.push_back({{gfx_int(row[0],"source x",0,4096),gfx_int(row[1],"source y",0,4096),
                gfx_int(row[2],"source width",1,4096),gfx_int(row[3],"source height",1,4096),
                gfx_coord(row[4]),gfx_coord(row[5]),gfx_int(row[6],"sprite width",1,4096),gfx_int(row[7],"sprite height",1,4096),
                static_cast<std::uint8_t>(gfx_int(row[8],"opacity",0,255)),flip&&ui_bool(row[9]),flip&&ui_bool(row[10])},
                row[row.size()-1-(filter?1:0)].as_number(),smooth});
        }
        graphics::blit_rotated_sprites(gfx_handle(a[0]),gfx_handle(a[1]),sprites);return Value();
    });
    const auto gfx_number = [](const Value& value) -> double {
        if (!value.is_number() || !std::isfinite(value.as_number()))
            throw std::runtime_error("Graphics geometry expects finite numbers.");
        return value.as_number();
    };
    const auto gfx_vec2 = [](const Value& value) -> graphics::Vec2 {
        const auto a=graphics::script_input::components<2>(value,"Texture coordinates expect a two-element numeric array.");
        return {a[0],a[1]};
    };
    const auto gfx_vec3 = [](const Value& value) -> graphics::Vec3 {
        const auto a=graphics::script_input::components<3>(value,"3D point expects a three-element numeric array.");
        return {a[0],a[1],a[2]};
    };
    const auto gfx_vec4 = [](const Value& value) -> graphics::Vec4 {
        const auto a=graphics::script_input::components<4>(value,"4D point expects a four-element numeric array.");
        return {a[0],a[1],a[2],a[3]};
    };
    const auto gfx_value3 = [](graphics::Vec3 p) {
        return Value(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{
            Value(p.x),Value(p.y),Value(p.z)}));
    };
    const auto gfx_value2=[](graphics::Vec2 p){
        return Value(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{Value(p.x),Value(p.y)}));
    };
    def_active("gfx_camera2",4,[gfx_handle,gfx_vec2,gfx_number](Interpreter&,const std::vector<Value>& a)->Value{
        graphics::set_camera2(gfx_handle(a[0]),{gfx_vec2(a[1]),gfx_number(a[2]),gfx_number(a[3])});return Value();
    });
    def_active("gfx_camera2_get",1,[gfx_handle,gfx_value2](Interpreter&,const std::vector<Value>& a)->Value{
        const auto c=graphics::camera2(gfx_handle(a[0]));return Value(std::make_shared<std::vector<Value>>(
            std::initializer_list<Value>{gfx_value2(c.center),Value(c.zoom),Value(c.angle_degrees)}));
    });
    def_active("gfx_camera2_pan",2,[gfx_handle,gfx_vec2](Interpreter&,const std::vector<Value>& a)->Value{
        graphics::pan_camera2(gfx_handle(a[0]),gfx_vec2(a[1]));return Value();
    });
    def_active("gfx_camera2_adjust_at",4,[gfx_handle,gfx_vec2,gfx_number](Interpreter&,const std::vector<Value>& a)->Value{
        graphics::adjust_camera2_at(gfx_handle(a[0]),gfx_vec2(a[1]),gfx_number(a[2]),gfx_number(a[3]));return Value();
    });
    def_active("gfx_project2",2,[gfx_handle,gfx_vec2,gfx_value2](Interpreter&,const std::vector<Value>& a)->Value{
        return gfx_value2(graphics::project2(gfx_handle(a[0]),gfx_vec2(a[1])));
    });
    def_active("gfx_unproject2",2,[gfx_handle,gfx_vec2,gfx_value2](Interpreter&,const std::vector<Value>& a)->Value{
        return gfx_value2(graphics::unproject2(gfx_handle(a[0]),gfx_vec2(a[1])));
    });
    const auto transform_camera2_batch=[gfx_handle,gfx_vec2,gfx_value2](const std::vector<Value>& a,bool inverse)->Value{
        const auto entries=graphics::script_input::bounded(a[1],graphics::max_camera2_points,"2D camera batch requires a bounded array.");
        std::vector<graphics::Vec2> points;points.reserve(entries.size());
        for(const auto& entry:entries)points.push_back(gfx_vec2(entry));
        const auto transformed=graphics::project2_batch(gfx_handle(a[0]),points,inverse);
        auto out=std::make_shared<std::vector<Value>>();out->reserve(transformed.size());
        for(const auto point:transformed)out->push_back(gfx_value2(point));
        return Value(out);
    };
    def_active("gfx_project2_batch",2,[transform_camera2_batch](Interpreter&,const std::vector<Value>& a)->Value{
        return transform_camera2_batch(a,false);
    });
    def_active("gfx_unproject2_batch",2,[transform_camera2_batch](Interpreter&,const std::vector<Value>& a)->Value{
        return transform_camera2_batch(a,true);
    });
    def_active("gfx_blit_world_sprites",3,[gfx_handle,gfx_int,gfx_number,ui_bool,gfx_rotated_filter](Interpreter&,const std::vector<Value>& a)->Value{
        const auto entries=graphics::script_input::bounded(a[2],graphics::max_sprite_commands,"World sprite batch requires a bounded array.");
        std::vector<graphics::WorldSprite> sprites;sprites.reserve(entries.size());
        for(const auto& entry:entries){
            if(!entry.is_array()||!entry.as_array())throw std::runtime_error("World sprite command requires an array.");
            const auto inner=entry.as_array();std::lock_guard lock(concurrency::ContainerLock::get_mutex(inner.get()));const auto& row=*inner;
            const bool flip=row.size()==12||row.size()==13;
            const bool filter=row.size()==11||row.size()==13;
            if(row.size()!=10&&!flip&&!filter)throw std::runtime_error("World sprite requires [sx,sy,sw,sh,cx,cy,w,h,angle,opacity] with optional flips and filter.");
            const bool smooth=filter&&gfx_rotated_filter(row.back());
            sprites.push_back({gfx_int(row[0],"source x",0,4096),gfx_int(row[1],"source y",0,4096),
                gfx_int(row[2],"source width",1,4096),gfx_int(row[3],"source height",1,4096),{gfx_number(row[4]),gfx_number(row[5])},
                gfx_number(row[6]),gfx_number(row[7]),gfx_number(row[8]),static_cast<std::uint8_t>(gfx_int(row[9],"opacity",0,255)),
                flip&&ui_bool(row[10]),flip&&ui_bool(row[11]),smooth});
        }
        return Value(static_cast<double>(graphics::blit_world_sprites(gfx_handle(a[0]),gfx_handle(a[1]),sprites)));
    });
    def_active("gfx_camera", 7, [gfx_handle,gfx_vec3,gfx_number](Interpreter&, const std::vector<Value>& a) -> Value {
        graphics::set_camera(gfx_handle(a[0]),{gfx_vec3(a[1]),gfx_vec3(a[2]),gfx_vec3(a[3]),
                             gfx_number(a[4]),gfx_number(a[5]),gfx_number(a[6])});
        return Value();
    });
    def_active("gfx_camera_ortho", 7, [gfx_handle,gfx_vec3,gfx_number](Interpreter&, const std::vector<Value>& a) -> Value {
        const double height=gfx_number(a[4]);
        if(height<1e-6||height>1e12||!std::isfinite(height))
            throw std::runtime_error("Orthographic height requires 1e-6..1e12.");
        graphics::set_camera(gfx_handle(a[0]),{gfx_vec3(a[1]),gfx_vec3(a[2]),gfx_vec3(a[3]),
                             60.0,gfx_number(a[5]),gfx_number(a[6]),height});
        return Value();
    });
    def("gfx_set_backface_culling",2,[gfx_handle](Interpreter&,const std::vector<Value>& a)->Value{
        if(!a[1].is_bool())throw std::runtime_error("Backface culling expects a boolean.");
        return Value(graphics::set_backface_culling(gfx_handle(a[0]),a[1].as_bool()));
    });
    def("gfx_backface_culling",1,[gfx_handle](Interpreter&,const std::vector<Value>& a)->Value{
        return Value(graphics::backface_culling(gfx_handle(a[0])));
    });
    def_active("gfx_set_texture_filter",2,[gfx_handle](Interpreter&,const std::vector<Value>& a)->Value{
        if(!a[1].is_string()||(a[1].as_string()!="nearest"&&a[1].as_string()!="smooth"))
            throw std::runtime_error("Texture filter must be nearest or smooth.");
        return Value(graphics::set_texture_smoothing(gfx_handle(a[0]),a[1].as_string()=="smooth"));
    });
    def_active("gfx_texture_filter",1,[gfx_handle](Interpreter&,const std::vector<Value>& a)->Value{
        return Value(std::string(graphics::texture_smoothing(gfx_handle(a[0]))?"smooth":"nearest"));
    });
    def("gfx_triangle_profile_enable",2,[gfx_handle](Interpreter&,const std::vector<Value>& a)->Value{
        if(!a[1].is_bool())throw std::runtime_error("Triangle profiling expects a boolean.");
        return Value(graphics::set_triangle_profiling(gfx_handle(a[0]),a[1].as_bool()));
    });
    def("gfx_triangle_profile_reset",1,[gfx_handle](Interpreter&,const std::vector<Value>& a)->Value{
        return Value(graphics::reset_triangle_profile(gfx_handle(a[0])));
    });
    def("gfx_triangle_profile",1,[gfx_handle](Interpreter&,const std::vector<Value>& a)->Value{
        const auto s=graphics::triangle_profile(gfx_handle(a[0]));
        auto m=std::make_shared<std::unordered_map<std::string,Value>>();m->reserve(8);
        (*m)["enabled"]=Value(s.enabled);
        (*m)["submitted"]=Value(static_cast<double>(s.submitted));
        (*m)["frustum_crossing"]=Value(static_cast<double>(s.frustum_crossing));
        (*m)["fully_clipped"]=Value(static_cast<double>(s.fully_clipped));
        (*m)["projected"]=Value(static_cast<double>(s.projected));
        (*m)["invalid"]=Value(static_cast<double>(s.invalid));
        (*m)["backfaces"]=Value(static_cast<double>(s.backfaces));
        (*m)["rasterized"]=Value(static_cast<double>(s.rasterized));
        return Value(m);
    });
    def_active("gfx_project3", 2, [gfx_handle,gfx_vec3,gfx_value3](Interpreter&, const std::vector<Value>& a) -> Value {
        auto point=graphics::project3(gfx_handle(a[0]),gfx_vec3(a[1]));
        return point ? gfx_value3(*point) : Value();
    });
    def_active("gfx_unproject3", 2, [gfx_handle,gfx_vec3,gfx_value3](Interpreter&, const std::vector<Value>& a) -> Value {
        auto point=graphics::unproject3(gfx_handle(a[0]),gfx_vec3(a[1]));
        return point ? gfx_value3(*point) : Value();
    });
    const auto transform_camera3_batch=[gfx_handle,gfx_vec3,gfx_value3](const std::vector<Value>& a,bool inverse)->Value{
        const auto entries=graphics::script_input::bounded(a[1],graphics::max_camera3_points,"3D camera batch requires a bounded array.");
        std::vector<graphics::Vec3> points;points.reserve(entries.size());
        for(const auto& entry:entries)points.push_back(gfx_vec3(entry));
        const auto transformed=graphics::project3_batch(gfx_handle(a[0]),points,inverse);
        auto out=std::make_shared<std::vector<Value>>();out->reserve(transformed.size());
        for(const auto& point:transformed)out->push_back(point?gfx_value3(*point):Value());
        return Value(out);
    };
    def_active("gfx_project3_batch",2,[transform_camera3_batch](Interpreter&,const std::vector<Value>& a)->Value{
        return transform_camera3_batch(a,false);
    });
    def_active("gfx_unproject3_batch",2,[transform_camera3_batch](Interpreter&,const std::vector<Value>& a)->Value{
        return transform_camera3_batch(a,true);
    });
    def_active("gfx_camera_ray3",2,[gfx_handle,gfx_vec2,gfx_value3](Interpreter&,const std::vector<Value>& a)->Value{
        const auto hit=graphics::camera_ray3(gfx_handle(a[0]),gfx_vec2(a[1]));
        if(!hit)return Value();
        auto result=std::make_shared<std::unordered_map<std::string,Value>>();
        (*result)["origin"]=gfx_value3(hit->origin);
        (*result)["direction"]=gfx_value3(hit->direction);
        (*result)["near"]=Value(hit->near_depth);(*result)["far"]=Value(hit->far_depth);
        return Value(result);
    });
    def("gfx_depth_at", 3, [gfx_handle,gfx_coord](Interpreter&, const std::vector<Value>& a) -> Value {
        auto depth=graphics::depth_at(gfx_handle(a[0]),gfx_coord(a[1]),gfx_coord(a[2]));
        return depth ? Value(*depth) : Value();
    });
    def_active("gfx_surface_point3",3,[gfx_handle,gfx_coord,gfx_value3](Interpreter&,const std::vector<Value>& a)->Value{
        auto point=graphics::surface_point3(gfx_handle(a[0]),gfx_coord(a[1]),gfx_coord(a[2]));
        return point?gfx_value3(*point):Value();
    });
    def_active("gfx_surface_point3_batch",2,[gfx_handle,gfx_coord,gfx_value3](Interpreter&,const std::vector<Value>& a)->Value{
        const auto entries=graphics::script_input::bounded(a[1],graphics::max_camera3_points,"3D surface batch requires a bounded array.");
        std::vector<std::array<int,2>> pixels;pixels.reserve(entries.size());
        for(const auto& entry:entries){
            const auto row=graphics::script_input::fixed<2>(entry,"Surface pixel requires [x,y].");
            pixels.push_back({gfx_coord(row[0]),gfx_coord(row[1])});
        }
        const auto sampled=graphics::surface_point3_batch(gfx_handle(a[0]),pixels);
        auto out=std::make_shared<std::vector<Value>>();out->reserve(sampled.size());
        for(const auto& point:sampled)out->push_back(point?gfx_value3(*point):Value());
        return Value(out);
    });
    def_active("gfx_line3", 6, [gfx_handle,gfx_vec3,gfx_color](Interpreter&, const std::vector<Value>& a) -> Value {
        graphics::line3(gfx_handle(a[0]),gfx_vec3(a[1]),gfx_vec3(a[2]),gfx_color(a,3)); return Value();
    });
    def_active("gfx_triangle3", 7, [gfx_handle,gfx_vec3,gfx_color](Interpreter&, const std::vector<Value>& a) -> Value {
        graphics::triangle3(gfx_handle(a[0]),gfx_vec3(a[1]),gfx_vec3(a[2]),gfx_vec3(a[3]),gfx_color(a,4)); return Value();
    });
    def_active("gfx_triangle_tex", 11, [gfx_handle,gfx_vec3,gfx_vec2,gfx_color](Interpreter&, const std::vector<Value>& a) -> Value {
        graphics::textured_triangle3(gfx_handle(a[0]),gfx_handle(a[1]),
            gfx_vec3(a[2]),gfx_vec3(a[3]),gfx_vec3(a[4]),
            gfx_vec2(a[5]),gfx_vec2(a[6]),gfx_vec2(a[7]),gfx_color(a,8)); return Value();
    });
    def_active("gfx_light3", 8, [gfx_vec3,gfx_number,gfx_color](Interpreter&, const std::vector<Value>& a) -> Value {
        const auto c=graphics::light3(gfx_vec3(a[0]),gfx_vec3(a[1]),gfx_vec3(a[2]),
                                     gfx_vec3(a[3]),gfx_number(a[4]),gfx_color(a,5));
        return Value(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{
            Value(static_cast<double>(c.r)),Value(static_cast<double>(c.g)),Value(static_cast<double>(c.b))}));
    });
    def_active("gfx_rotate3", 3, [gfx_vec3,gfx_int,gfx_number,gfx_value3](Interpreter&, const std::vector<Value>& a) -> Value {
        return gfx_value3(graphics::rotate3(gfx_vec3(a[0]),gfx_int(a[1],"rotation axis",0,2),gfx_number(a[2])));
    });
    def_active("gfx_rotate4", 4, [gfx_vec4,gfx_int,gfx_number](Interpreter&, const std::vector<Value>& a) -> Value {
        auto p=graphics::rotate4(gfx_vec4(a[0]),gfx_int(a[1],"rotation axis",0,3),
                                 gfx_int(a[2],"rotation axis",0,3),gfx_number(a[3]));
        return Value(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{
            Value(p.x),Value(p.y),Value(p.z),Value(p.w)}));
    });
    def_active("gfx_transform3", 4, [gfx_vec3,gfx_value3](Interpreter&,const std::vector<Value>& a) -> Value {
        const auto input=graphics::script_input::bounded(a[0],graphics::max_mesh_vertices,"3D transform expects at most 65536 vertices.");
        std::vector<graphics::Vec3> points;
        points.reserve(input.size());
        for(const auto& point:input)points.push_back(gfx_vec3(point));
        const auto transformed=graphics::transform3(points,gfx_vec3(a[1]),gfx_vec3(a[2]),gfx_vec3(a[3]));
        auto output=std::make_shared<std::vector<Value>>();
        output->reserve(transformed.size());
        for(auto point:transformed)output->push_back(gfx_value3(point));
        return Value(output);
    });
    def_active("gfx_transform4", 4, [gfx_vec4,gfx_number](Interpreter&,const std::vector<Value>& a) -> Value {
        const auto input=graphics::script_input::bounded(a[0],graphics::max_mesh_vertices,"4D transform expects at most 65536 vertices.");
        const auto angles=graphics::script_input::components<6>(a[2],"4D transform expects six rotation angles.");
        std::vector<graphics::Vec4> points;
        points.reserve(input.size());
        for(const auto& point:input)points.push_back(gfx_vec4(point));
        const auto transformed=graphics::transform4(points,gfx_vec4(a[1]),angles,gfx_vec4(a[3]));
        auto output=std::make_shared<std::vector<Value>>();
        output->reserve(transformed.size());
        for(auto p:transformed)output->push_back(Value(std::make_shared<std::vector<Value>>(
            std::initializer_list<Value>{Value(p.x),Value(p.y),Value(p.z),Value(p.w)})));
        return Value(output);
    });
    def_active("gfx_project4", 2, [gfx_vec4,gfx_number,gfx_value3](Interpreter&, const std::vector<Value>& a) -> Value {
        auto point=graphics::project4(gfx_vec4(a[0]),gfx_number(a[1]));
        return point ? gfx_value3(*point) : Value();
    });
    def_active("gfx_unproject4", 3, [gfx_vec3,gfx_number](Interpreter&,const std::vector<Value>& a)->Value {
        const auto point=graphics::unproject4(gfx_vec3(a[0]),gfx_number(a[1]),gfx_number(a[2]));
        if(!point)return Value();
        return Value(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{
            Value(point->x),Value(point->y),Value(point->z),Value(point->w)}));
    });
    def_active("gfx_project4_batch", 2, [gfx_vec4,gfx_number,gfx_value3](Interpreter&,const std::vector<Value>& a)->Value {
        const auto input=graphics::script_input::bounded(a[0],graphics::max_mesh_vertices,"4D projection batch expects at most 65536 vertices.");
        std::vector<graphics::Vec4> points;points.reserve(input.size());
        for(const auto& point:input)points.push_back(gfx_vec4(point));
        const auto projected=graphics::project4_batch(points,gfx_number(a[1]));
        auto output=std::make_shared<std::vector<Value>>();output->reserve(projected.size());
        for(const auto& point:projected)output->push_back(point?gfx_value3(*point):Value());
        return Value(output);
    });
    const auto transform_camera4_screen=[gfx_handle,gfx_vec4,gfx_number](const std::vector<Value>& a,bool inverse)->Value{
        const auto entries=graphics::script_input::bounded(a[1],graphics::max_camera3_points,"4D screen batch requires a bounded array.");
        std::vector<graphics::Vec4> points;points.reserve(entries.size());
        for(const auto& entry:entries)points.push_back(gfx_vec4(entry));
        const auto transformed=graphics::project4_screen_batch(gfx_handle(a[0]),points,gfx_number(a[2]),inverse);
        auto out=std::make_shared<std::vector<Value>>();out->reserve(transformed.size());
        for(const auto& p:transformed){
            if(!p)out->emplace_back();
            else out->emplace_back(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{Value(p->x),Value(p->y),Value(p->z),Value(p->w)}));
        }
        return Value(out);
    };
    def_active("gfx_project4_screen_batch",3,[transform_camera4_screen](Interpreter&,const std::vector<Value>& a)->Value{
        return transform_camera4_screen(a,false);
    });
    def_active("gfx_unproject4_screen_batch",3,[transform_camera4_screen](Interpreter&,const std::vector<Value>& a)->Value{
        return transform_camera4_screen(a,true);
    });
    def_active("gfx_tesseract_slice4",4,[gfx_vec4,gfx_number,gfx_value3](Interpreter&,const std::vector<Value>& a)->Value {
        const auto angles=graphics::script_input::components<6>(a[1],"Tesseract slice expects six rotation angles.");
        const auto section=graphics::tesseract_slice4(gfx_vec4(a[0]),angles,gfx_vec4(a[2]),gfx_number(a[3]));
        auto points=std::make_shared<std::vector<Value>>();
        auto faces=std::make_shared<std::vector<Value>>();
        auto facets=std::make_shared<std::vector<Value>>();
        points->reserve(section.vertices.size());faces->reserve(section.faces.size());facets->reserve(section.facets.size());
        for(auto p:section.vertices)points->push_back(gfx_value3(p));
        for(const auto& f:section.faces)faces->push_back(Value(std::make_shared<std::vector<Value>>(
            std::initializer_list<Value>{Value(static_cast<double>(f.indices[0])),Value(static_cast<double>(f.indices[1])),
                Value(static_cast<double>(f.indices[2])),Value(static_cast<double>(f.color.r)),
                Value(static_cast<double>(f.color.g)),Value(static_cast<double>(f.color.b))})));
        for(auto facet:section.facets)facets->push_back(Value(static_cast<double>(facet)));
        auto result=std::make_shared<std::unordered_map<std::string,Value>>();
        (*result)["vertices"]=Value(points);(*result)["faces"]=Value(faces);(*result)["facets"]=Value(facets);
        return Value(result);
    });
    def_active("gfx_line4", 7, [gfx_handle,gfx_vec4,gfx_number,gfx_color](Interpreter&, const std::vector<Value>& a) -> Value {
        graphics::line4(gfx_handle(a[0]),gfx_vec4(a[1]),gfx_vec4(a[2]),gfx_number(a[3]),gfx_color(a,4));
        return Value();
    });

    // Indexed mesh face rows contain three zero-based vertex indices and
    // three RGB integer components: [i,j,k,r,g,b].
    const auto gfx_faces = [gfx_int,gfx_color](const Value& value) {
        const auto rows=graphics::script_input::bounded(value,graphics::max_mesh_faces,"Mesh faces require an array of at most 32768 rows.");
        std::vector<graphics::MeshFace> result;
        result.reserve(rows.size());
        for(const auto& face:rows){
            const auto a=graphics::script_input::fixed<6>(face,"Mesh face expects [i,j,k,r,g,b].");
            std::array<std::size_t,3> indices{};
            for(std::size_t i=0;i<3;++i)
                indices[i]=static_cast<std::size_t>(gfx_int(a[i],"mesh index",0,graphics::max_mesh_vertices-1));
            result.push_back({indices,gfx_color(a,3)});
        }
        return result;
    };
    def("gfx_load_obj", 4, [gfx_color,gfx_value3](Interpreter&, const std::vector<Value>& a) -> Value {
        if(!a[0].is_string())throw std::runtime_error("gfx_load_obj expects a path string.");
        auto mesh=graphics::load_obj(a[0].as_string(),gfx_color(a,1));
        auto vertices=std::make_shared<std::vector<Value>>();
        vertices->reserve(mesh.vertices.size());
        for(auto v:mesh.vertices)vertices->push_back(gfx_value3(v));
        auto faces=std::make_shared<std::vector<Value>>();
        faces->reserve(mesh.faces.size());
        for(const auto& f:mesh.faces)faces->push_back(Value(std::make_shared<std::vector<Value>>(
            std::initializer_list<Value>{Value(static_cast<double>(f.indices[0])),
                Value(static_cast<double>(f.indices[1])),Value(static_cast<double>(f.indices[2])),
                Value(static_cast<double>(f.color.r)),Value(static_cast<double>(f.color.g)),Value(static_cast<double>(f.color.b))})));
        auto uvs=std::make_shared<std::vector<Value>>();
        uvs->reserve(mesh.uvs.size());
        for(auto uv:mesh.uvs)uvs->push_back(Value(std::make_shared<std::vector<Value>>(
            std::initializer_list<Value>{Value(uv.x),Value(uv.y)})));
        auto uv_faces=std::make_shared<std::vector<Value>>();
        uv_faces->reserve(mesh.uv_faces.size());
        for(const auto& f:mesh.uv_faces){
            auto row=std::make_shared<std::vector<Value>>();
            row->reserve(9);
            for(auto index:f.indices)row->emplace_back(static_cast<double>(index));
            for(auto index:f.uv_indices)row->emplace_back(index==graphics::missing_uv?-1.:static_cast<double>(index));
            row->emplace_back(static_cast<double>(f.tint.r));
            row->emplace_back(static_cast<double>(f.tint.g));
            row->emplace_back(static_cast<double>(f.tint.b));
            uv_faces->push_back(Value(row));
        }
        auto result=std::make_shared<std::unordered_map<std::string,Value>>();
        (*result)["vertices"]=Value(vertices);(*result)["faces"]=Value(faces);
        (*result)["uvs"]=Value(uvs);(*result)["uv_faces"]=Value(uv_faces);
        return Value(result);
    });
    def_active("gfx_mesh3", 3, [gfx_handle,gfx_vec3,gfx_faces](Interpreter&, const std::vector<Value>& a) -> Value {
        const auto input=graphics::script_input::bounded(a[1],graphics::max_mesh_vertices,"Mesh vertices require an array of at most 65536 points.");
        std::vector<graphics::Vec3> vertices;vertices.reserve(input.size());
        for(const auto& p:input)vertices.push_back(gfx_vec3(p));
        auto faces=gfx_faces(a[2]);
        graphics::mesh3(gfx_handle(a[0]),vertices,faces);return Value();
    });
    def("gfx_mesh3_box",4,[gfx_vec3,gfx_color](Interpreter&,const std::vector<Value>& a)->Value{
        return Value(static_cast<double>(graphics::create_box3(gfx_vec3(a[0]),gfx_color(a,1))));
    });
    def("gfx_mesh3_sphere",6,[gfx_number,gfx_int,gfx_color](Interpreter&,const std::vector<Value>& a)->Value{
        return Value(static_cast<double>(graphics::create_sphere3(gfx_number(a[0]),static_cast<unsigned>(gfx_int(a[1],"segments",3,128)),static_cast<unsigned>(gfx_int(a[2],"stacks",2,128)),gfx_color(a,3))));
    });
    def("gfx_mesh3_frustum",7,[gfx_number,gfx_int,gfx_color](Interpreter&,const std::vector<Value>& a)->Value{
        return Value(static_cast<double>(graphics::create_frustum3(gfx_number(a[0]),gfx_number(a[1]),gfx_number(a[2]),static_cast<unsigned>(gfx_int(a[3],"segments",3,128)),gfx_color(a,4))));
    });
    def("gfx_mesh4_simplex",4,[gfx_number,gfx_color](Interpreter&,const std::vector<Value>& a)->Value{
        return Value(static_cast<double>(graphics::create_simplex4(gfx_number(a[0]),gfx_color(a,1))));
    });
    def("gfx_mesh4_cross_polytope",4,[gfx_number,gfx_color](Interpreter&,const std::vector<Value>& a)->Value{
        return Value(static_cast<double>(graphics::create_cross_polytope4(gfx_number(a[0]),gfx_color(a,1))));
    });
    def_active("gfx_mesh3_heightfield",7,[gfx_int,gfx_number,gfx_color](Interpreter&,const std::vector<Value>& a)->Value{
        const auto columns=static_cast<unsigned>(gfx_int(a[0],"columns",2,128)),rows=static_cast<unsigned>(gfx_int(a[1],"rows",2,128));
        const auto input=graphics::script_input::bounded(a[3],16384,"Heightfield needs a bounded numeric height array.");
        if(input.size()!=static_cast<std::size_t>(columns)*rows)throw std::runtime_error("Heightfield sample count must equal columns times rows.");
        std::vector<double> heights;heights.reserve(input.size());for(const auto& v:input)heights.push_back(gfx_number(v));
        return Value(static_cast<double>(graphics::create_heightfield3(columns,rows,gfx_number(a[2]),heights,gfx_color(a,4))));
    });
    def("gfx_mesh3_torus",7,[gfx_number,gfx_int,gfx_color](Interpreter&,const std::vector<Value>& a)->Value{
        return Value(static_cast<double>(graphics::create_torus3(gfx_number(a[0]),gfx_number(a[1]),static_cast<unsigned>(gfx_int(a[2],"segments",3,128)),static_cast<unsigned>(gfx_int(a[3],"rings",3,128)),gfx_color(a,4))));
    });
    def("gfx_mesh4_duoprism",7,[gfx_number,gfx_int,gfx_color](Interpreter&,const std::vector<Value>& a)->Value{
        return Value(static_cast<double>(graphics::create_duoprism4(gfx_number(a[0]),gfx_number(a[1]),static_cast<unsigned>(gfx_int(a[2],"sides A",3,64)),static_cast<unsigned>(gfx_int(a[3],"sides B",3,64)),gfx_color(a,4))));
    });
    def("gfx_mesh4_tesseract",4,[gfx_vec4,gfx_color](Interpreter&,const std::vector<Value>& a)->Value{
        return Value(static_cast<double>(graphics::create_tesseract4(gfx_vec4(a[0]),gfx_color(a,1))));
    });
    def_active("gfx_mesh3_create",2,[gfx_vec3,gfx_faces](Interpreter&,const std::vector<Value>& a)->Value {
        const auto input=graphics::script_input::bounded(a[0],graphics::max_mesh_vertices,"Mesh vertices require an array of at most 65536 points.");
        std::vector<graphics::Vec3> vertices;vertices.reserve(input.size());
        for(const auto& p:input)vertices.push_back(gfx_vec3(p));
        auto faces=gfx_faces(a[1]);
        return Value(static_cast<double>(graphics::create_mesh3(std::move(vertices),std::move(faces))));
    });
    def_active("gfx_mesh3_draw",5,[gfx_handle,gfx_vec3](Interpreter&,const std::vector<Value>& a)->Value {
        graphics::draw_mesh3(gfx_handle(a[0]),gfx_handle(a[1]),gfx_vec3(a[2]),gfx_vec3(a[3]),gfx_vec3(a[4]));
        return Value();
    });
    const auto gfx_mesh_instances=[gfx_vec3](const Value& v){
        const auto entries=graphics::script_input::bounded(v,graphics::max_mesh_instances,"Mesh instances require an array of at most 4096 transforms.");
        std::vector<graphics::MeshInstance3> out;out.reserve(entries.size());
        for(const auto& entry:entries){
            const auto row=graphics::script_input::fixed<3>(entry,"Mesh instance requires [scale,angles,translation].");
            out.push_back({gfx_vec3(row[0]),gfx_vec3(row[1]),gfx_vec3(row[2])});
        }
        return out;
    };
    def_active("gfx_mesh3_draw_batch",3,[gfx_handle,gfx_mesh_instances](Interpreter&,const std::vector<Value>& a)->Value {
        graphics::draw_mesh3_batch(gfx_handle(a[0]),gfx_handle(a[1]),gfx_mesh_instances(a[2]));return Value();
    });
    def_active("gfx_mesh_tex3_draw_batch",4,[gfx_handle,gfx_mesh_instances](Interpreter&,const std::vector<Value>& a)->Value {
        graphics::draw_textured_mesh3_batch(gfx_handle(a[0]),gfx_handle(a[1]),gfx_handle(a[2]),gfx_mesh_instances(a[3]));return Value();
    });
    def_active("gfx_mesh3_draw_wireframe",8,[gfx_handle,gfx_vec3,gfx_color](Interpreter&,const std::vector<Value>& a)->Value {
        graphics::draw_mesh3_wireframe(gfx_handle(a[0]),gfx_handle(a[1]),gfx_vec3(a[2]),gfx_vec3(a[3]),gfx_vec3(a[4]),gfx_color(a,5));return Value();
    });
    def_active("gfx_mesh3_draw_batch_wireframe",6,[gfx_handle,gfx_mesh_instances,gfx_color](Interpreter&,const std::vector<Value>& a)->Value {
        graphics::draw_mesh3_batch_wireframe(gfx_handle(a[0]),gfx_handle(a[1]),gfx_mesh_instances(a[2]),gfx_color(a,3));return Value();
    });
    def_active("gfx_mesh3_draw_batch_lit",5,[gfx_handle,gfx_mesh_instances,gfx_vec3,gfx_number](Interpreter&,const std::vector<Value>& a)->Value {
        graphics::draw_mesh3_batch_lit(gfx_handle(a[0]),gfx_handle(a[1]),gfx_mesh_instances(a[2]),gfx_vec3(a[3]),gfx_number(a[4]));return Value();
    });
    def_active("gfx_mesh3_draw_batch_smooth_lit",5,[gfx_handle,gfx_mesh_instances,gfx_vec3,gfx_number](Interpreter&,const std::vector<Value>& a)->Value {
        graphics::draw_mesh3_batch_smooth_lit(gfx_handle(a[0]),gfx_handle(a[1]),gfx_mesh_instances(a[2]),gfx_vec3(a[3]),gfx_number(a[4]));return Value();
    });
    def_active("gfx_mesh_tex3_draw_batch_lit",6,[gfx_handle,gfx_mesh_instances,gfx_vec3,gfx_number](Interpreter&,const std::vector<Value>& a)->Value {
        graphics::draw_textured_mesh3_batch_lit(gfx_handle(a[0]),gfx_handle(a[1]),gfx_handle(a[2]),gfx_mesh_instances(a[3]),gfx_vec3(a[4]),gfx_number(a[5]));return Value();
    });
    def_active("gfx_mesh3_draw_smooth_lit",7,[gfx_handle,gfx_vec3,gfx_number](Interpreter&,const std::vector<Value>& a)->Value{
        graphics::draw_mesh3_smooth_lit(gfx_handle(a[0]),gfx_handle(a[1]),gfx_vec3(a[2]),gfx_vec3(a[3]),gfx_vec3(a[4]),gfx_vec3(a[5]),gfx_number(a[6]));return Value();
    });
    def_active("gfx_mesh3_draw_lit",7,[gfx_handle,gfx_vec3,gfx_number](Interpreter&,const std::vector<Value>& a)->Value {
        graphics::draw_mesh3_lit(gfx_handle(a[0]),gfx_handle(a[1]),gfx_vec3(a[2]),gfx_vec3(a[3]),gfx_vec3(a[4]),gfx_vec3(a[5]),gfx_number(a[6]));return Value();
    });
    def_active("gfx_mesh3_pick",6,[gfx_handle,gfx_vec2,gfx_vec3,gfx_value3](Interpreter&,const std::vector<Value>& a)->Value {
        const auto hit=graphics::pick_mesh3(gfx_handle(a[0]),gfx_handle(a[1]),gfx_vec2(a[2]),gfx_vec3(a[3]),gfx_vec3(a[4]),gfx_vec3(a[5]));
        if(!hit)return Value();
        auto m=std::make_shared<std::unordered_map<std::string,Value>>();
        (*m)["face"]=Value(static_cast<double>(hit->face));(*m)["depth"]=Value(hit->depth);
        (*m)["position"]=gfx_value3(hit->position);(*m)["barycentric"]=gfx_value3(hit->barycentric);
        (*m)["uv"]=hit->uv?Value(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{Value(hit->uv->x),Value(hit->uv->y)})):Value();return Value(m);
    });
    def_active("gfx_mesh3_pick_batch",4,[gfx_handle,gfx_vec2,gfx_mesh_instances,gfx_value3](Interpreter&,const std::vector<Value>& a)->Value {
        const auto hit=graphics::pick_mesh3_batch(gfx_handle(a[0]),gfx_handle(a[1]),gfx_vec2(a[2]),gfx_mesh_instances(a[3]));if(!hit)return Value();
        auto m=std::make_shared<std::unordered_map<std::string,Value>>();const auto& h=hit->hit;
        (*m)["instance"]=Value(static_cast<double>(hit->instance));(*m)["face"]=Value(static_cast<double>(h.face));(*m)["depth"]=Value(h.depth);
        (*m)["position"]=gfx_value3(h.position);(*m)["barycentric"]=gfx_value3(h.barycentric);
        (*m)["uv"]=h.uv?Value(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{Value(h.uv->x),Value(h.uv->y)})):Value();return Value(m);
    });
    def("gfx_mesh3_close",1,[gfx_handle](Interpreter&,const std::vector<Value>& a)->Value {
        graphics::close_mesh3(gfx_handle(a[0]));return Value();
    });
    def("gfx_mesh3_stats",1,[gfx_handle](Interpreter&,const std::vector<Value>& a)->Value {
        auto s=graphics::mesh3_stats(gfx_handle(a[0]));
        auto m=std::make_shared<std::unordered_map<std::string,Value>>();
        (*m)["vertices"]=Value(static_cast<double>(s.vertices));(*m)["faces"]=Value(static_cast<double>(s.faces));
        (*m)["storage_bytes"]=Value(static_cast<double>(s.storage_bytes));
        (*m)["uvs"]=Value(static_cast<double>(s.uvs));(*m)["textured"]=Value(s.textured);return Value(m);
    });
    const auto gfx_mesh_resources=[](Interpreter&,const std::vector<Value>&)->Value {
        auto s=graphics::mesh_resources();
        auto m=std::make_shared<std::unordered_map<std::string,Value>>();
        (*m)["count"]=Value(static_cast<double>(s.count));(*m)["storage_bytes"]=Value(static_cast<double>(s.storage_bytes));
        (*m)["scratch_bytes"]=Value(static_cast<double>(s.scratch_bytes));return Value(m);
    };
    def("gfx_mesh3_resources",0,gfx_mesh_resources);
    def("gfx_mesh_resources",0,gfx_mesh_resources);
    struct TexturedInput {
        std::vector<graphics::Vec3> vertices;
        std::vector<graphics::Vec2> uvs;
        std::vector<graphics::TexturedMeshFace> faces;
    };
    const auto gfx_textured_input=[gfx_vec3,gfx_vec2,gfx_int,gfx_color](
            const Value& points,const Value& coordinates,const Value& rows){
        constexpr const char* shape="Textured mesh expects bounded vertex, UV and face arrays.";
        const auto vertex_input=graphics::script_input::bounded(points,graphics::max_mesh_vertices,shape);
        const auto uv_input=graphics::script_input::bounded(coordinates,graphics::max_mesh_vertices,shape);
        const auto face_input=graphics::script_input::bounded(rows,graphics::max_mesh_faces,shape);
        TexturedInput mesh;
        mesh.vertices.reserve(vertex_input.size());
        for(const auto& p:vertex_input)mesh.vertices.push_back(gfx_vec3(p));
        mesh.uvs.reserve(uv_input.size());
        for(const auto& uv:uv_input)mesh.uvs.push_back(gfx_vec2(uv));
        mesh.faces.reserve(face_input.size());
        for(const auto& face:face_input){
            const auto row=graphics::script_input::fixed<9>(face,"Textured face expects [i,j,k,ui,uj,uk,r,g,b].");
            std::array<std::size_t,3> indices{},uv_indices{};
            for(std::size_t i=0;i<3;++i){
                indices[i]=static_cast<std::size_t>(gfx_int(row[i],"mesh index",0,graphics::max_mesh_vertices-1));
                uv_indices[i]=static_cast<std::size_t>(gfx_int(row[i+3],"UV index",0,graphics::max_mesh_vertices-1));
            }
            mesh.faces.push_back({indices,uv_indices,gfx_color(row,6)});
        }
        return mesh;
    };
    def_active("gfx_mesh_tex3",5,[gfx_handle,gfx_textured_input](Interpreter&,const std::vector<Value>& a)->Value {
        auto mesh=gfx_textured_input(a[2],a[3],a[4]);
        graphics::textured_mesh3(gfx_handle(a[0]),gfx_handle(a[1]),mesh.vertices,mesh.uvs,mesh.faces);
        return Value();
    });
    def_active("gfx_mesh_tex3_create",3,[gfx_textured_input](Interpreter&,const std::vector<Value>& a)->Value {
        auto mesh=gfx_textured_input(a[0],a[1],a[2]);
        return Value(static_cast<double>(graphics::create_textured_mesh3(
            std::move(mesh.vertices),std::move(mesh.uvs),std::move(mesh.faces))));
    });
    def_active("gfx_mesh_tex3_draw_lit",8,[gfx_handle,gfx_vec3,gfx_number](Interpreter&,const std::vector<Value>& a)->Value {
        graphics::draw_textured_mesh3_lit(gfx_handle(a[0]),gfx_handle(a[1]),gfx_handle(a[2]),gfx_vec3(a[3]),gfx_vec3(a[4]),gfx_vec3(a[5]),gfx_vec3(a[6]),gfx_number(a[7]));return Value();
    });
    def_active("gfx_mesh_tex3_draw",6,[gfx_handle,gfx_vec3](Interpreter&,const std::vector<Value>& a)->Value {
        graphics::draw_textured_mesh3(gfx_handle(a[0]),gfx_handle(a[1]),gfx_handle(a[2]),
            gfx_vec3(a[3]),gfx_vec3(a[4]),gfx_vec3(a[5]));return Value();
    });
    def_active("gfx_triangle4", 8, [gfx_handle,gfx_vec4,gfx_number,gfx_color](Interpreter&, const std::vector<Value>& a) -> Value {
        graphics::triangle4(gfx_handle(a[0]),gfx_vec4(a[1]),gfx_vec4(a[2]),gfx_vec4(a[3]),
                            gfx_number(a[4]),gfx_color(a,5));return Value();
    });
    def_active("gfx_mesh4", 4, [gfx_handle,gfx_vec4,gfx_faces,gfx_number](Interpreter&, const std::vector<Value>& a) -> Value {
        const auto input=graphics::script_input::bounded(a[1],graphics::max_mesh_vertices,"Mesh vertices require an array of at most 65536 points.");
        std::vector<graphics::Vec4> vertices;vertices.reserve(input.size());
        for(const auto& p:input)vertices.push_back(gfx_vec4(p));
        auto faces=gfx_faces(a[2]);
        graphics::mesh4(gfx_handle(a[0]),vertices,faces,gfx_number(a[3]));return Value();
    });

    def_active("gfx_mesh4_create",2,[gfx_vec4,gfx_faces](Interpreter&,const std::vector<Value>& a)->Value {
        const auto input=graphics::script_input::bounded(a[0],graphics::max_mesh_vertices,"Mesh vertices require an array of at most 65536 points.");
        std::vector<graphics::Vec4> vertices;vertices.reserve(input.size());
        for(const auto& p:input)vertices.push_back(gfx_vec4(p));
        return Value(static_cast<double>(graphics::create_mesh4(std::move(vertices),gfx_faces(a[1]))));
    });
    def_active("gfx_mesh4_draw",6,[gfx_handle,gfx_vec4,gfx_number](Interpreter&,const std::vector<Value>& a)->Value {
        const auto angles=graphics::script_input::components<6>(a[3],"4D transform expects six rotation angles.");
        graphics::draw_mesh4(gfx_handle(a[0]),gfx_handle(a[1]),gfx_vec4(a[2]),angles,gfx_vec4(a[4]),gfx_number(a[5]));
        return Value();
    });
    const auto gfx_mesh4_pick_result=[gfx_value3](const graphics::MeshPick4& hit){
        auto m=std::make_shared<std::unordered_map<std::string,Value>>();m->reserve(6);
        (*m)["face"]=Value(static_cast<double>(hit.face));(*m)["depth"]=Value(hit.depth);
        const auto world=hit.position;
        (*m)["position"]=Value(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{Value(world.x),Value(world.y),Value(world.z),Value(world.w)}));
        (*m)["projected"]=gfx_value3(hit.projected);(*m)["barycentric"]=gfx_value3(hit.barycentric);
        return m;
    };
    def_active("gfx_mesh4_pick",7,[gfx_handle,gfx_vec2,gfx_vec4,gfx_number,gfx_mesh4_pick_result](Interpreter&,const std::vector<Value>& a)->Value{
        const auto angles=graphics::script_input::components<6>(a[4],"4D transform expects six rotation angles.");
        const auto hit=graphics::pick_mesh4(gfx_handle(a[0]),gfx_handle(a[1]),gfx_vec2(a[2]),gfx_vec4(a[3]),angles,gfx_vec4(a[5]),gfx_number(a[6]));
        return hit?Value(gfx_mesh4_pick_result(*hit)):Value();
    });
    const auto gfx_mesh4_instances=[gfx_vec4](const Value& value){
        const auto entries=graphics::script_input::bounded(value,graphics::max_mesh_instances,"4D mesh instances require an array of at most 4096 transforms.");
        std::vector<graphics::MeshInstance4> instances;instances.reserve(entries.size());
        for(const auto& entry:entries){
            const auto row=graphics::script_input::fixed<3>(entry,"4D instance requires [scale,angles,translation].");
            const auto angles=graphics::script_input::components<6>(row[1],"4D transform expects six rotation angles.");
            instances.push_back({gfx_vec4(row[0]),angles,gfx_vec4(row[2])});
        }
        return instances;
    };
    def_active("gfx_mesh4_pick_batch",5,[gfx_handle,gfx_vec2,gfx_mesh4_instances,gfx_number,gfx_mesh4_pick_result](Interpreter&,const std::vector<Value>& a)->Value{
        const auto hit=graphics::pick_mesh4_batch(gfx_handle(a[0]),gfx_handle(a[1]),gfx_vec2(a[2]),gfx_mesh4_instances(a[3]),gfx_number(a[4]));
        if(!hit)return Value();
        auto m=gfx_mesh4_pick_result(hit->hit);(*m)["instance"]=Value(static_cast<double>(hit->instance));return Value(m);
    });
    def_active("gfx_mesh4_draw_batch",4,[gfx_handle,gfx_mesh4_instances,gfx_number](Interpreter&,const std::vector<Value>& a)->Value {
        graphics::draw_mesh4_batch(gfx_handle(a[0]),gfx_handle(a[1]),gfx_mesh4_instances(a[2]),gfx_number(a[3]));return Value();
    });
    def_active("gfx_mesh4_draw_wireframe",9,[gfx_handle,gfx_vec4,gfx_number,gfx_color](Interpreter&,const std::vector<Value>& a)->Value {
        const auto angles=graphics::script_input::components<6>(a[3],"4D transform expects six rotation angles.");
        graphics::draw_mesh4_wireframe(gfx_handle(a[0]),gfx_handle(a[1]),gfx_vec4(a[2]),angles,gfx_vec4(a[4]),gfx_number(a[5]),gfx_color(a,6));return Value();
    });
    def_active("gfx_mesh4_draw_batch_wireframe",7,[gfx_handle,gfx_mesh4_instances,gfx_number,gfx_color](Interpreter&,const std::vector<Value>& a)->Value {
        graphics::draw_mesh4_batch_wireframe(gfx_handle(a[0]),gfx_handle(a[1]),gfx_mesh4_instances(a[2]),gfx_number(a[3]),gfx_color(a,4));return Value();
    });
    def_active("gfx_mesh4_draw_batch_lit",6,[gfx_handle,gfx_mesh4_instances,gfx_vec3,gfx_number](Interpreter&,const std::vector<Value>& a)->Value {
        graphics::draw_mesh4_batch_lit(gfx_handle(a[0]),gfx_handle(a[1]),gfx_mesh4_instances(a[2]),gfx_number(a[3]),gfx_vec3(a[4]),gfx_number(a[5]));return Value();
    });
    def_active("gfx_mesh4_draw_lit",8,[gfx_handle,gfx_vec4,gfx_vec3,gfx_number](Interpreter&,const std::vector<Value>& a)->Value {
        const auto angles=graphics::script_input::components<6>(a[3],"4D transform expects six rotation angles.");
        graphics::draw_mesh4_lit(gfx_handle(a[0]),gfx_handle(a[1]),gfx_vec4(a[2]),angles,gfx_vec4(a[4]),gfx_number(a[5]),gfx_vec3(a[6]),gfx_number(a[7]));return Value();
    });
    def("gfx_mesh4_close",1,[gfx_handle](Interpreter&,const std::vector<Value>& a)->Value {
        graphics::close_mesh4(gfx_handle(a[0]));return Value();
    });
    def("gfx_mesh4_stats",1,[gfx_handle](Interpreter&,const std::vector<Value>& a)->Value {
        auto s=graphics::mesh4_stats(gfx_handle(a[0]));
        auto m=std::make_shared<std::unordered_map<std::string,Value>>();
        (*m)["vertices"]=Value(static_cast<double>(s.vertices));(*m)["faces"]=Value(static_cast<double>(s.faces));
        (*m)["storage_bytes"]=Value(static_cast<double>(s.storage_bytes));return Value(m);
    });

    // Dimension-independent collision primitives are headless and do not
    // require the graphics engine or an SDL2 window.
    // Physics snapshots traverse Raven-owned containers and return traced
    // values. Keep the VM mutator active and normalize domain errors.
    const auto def_phys=[&def_active](std::string name,int arity,BuiltinFunction::NativeFn fn){
        def_active(name,arity,[name,fn=std::move(fn)](Interpreter& interp,const std::vector<Value>& args)->Value{
            try{return fn(interp,args);}
            catch(const RuntimeError&){throw;}
            catch(const std::runtime_error& e){throw RuntimeError(Token{TokenType::Identifier,name,0,0},e.what());}
        });
    };
    const auto phys_vector = [](const Value& value) -> std::vector<double> {
        if (!value.is_array()||!value.as_array())throw std::runtime_error("Physics expects a numeric array.");
        const auto input=value.as_array();std::lock_guard lock(concurrency::ContainerLock::get_mutex(input.get()));
        if(input->size()<2||input->size()>4)throw std::runtime_error("Physics expects a numeric array of length 2, 3 or 4.");
        std::vector<double> result;result.reserve(input->size());
        for (const auto& entry:*input) {
            if(!entry.is_number())throw std::runtime_error("Physics expects numeric vector components.");
            result.push_back(entry.as_number());
        }
        return result;
    };
    const auto phys_scalar = [](const Value& value) {
        if(!value.is_number())throw std::runtime_error("Physics expects a number.");
        return value.as_number();
    };
    const auto phys_value = [](std::span<const double> vec) {
        auto result=std::make_shared<std::vector<Value>>();
        result->reserve(vec.size());
        for(double component:vec)result->emplace_back(component);
        return Value(result);
    };
    def_phys("phys_aabb_overlap", 4, [phys_vector](Interpreter&, const std::vector<Value>& a) -> Value {
        auto amin=phys_vector(a[0]),amax=phys_vector(a[1]),bmin=phys_vector(a[2]),bmax=phys_vector(a[3]);
        return Value(physics::aabb_overlap({amin,amax},{bmin,bmax}));
    });
    def_phys("phys_aabb_pairs",1,[](Interpreter&,const std::vector<Value>& a)->Value{
        if(!a[0].is_array()||!a[0].as_array())throw std::runtime_error("Physics broadphase expects a box array.");
        std::vector<Value> entries;
        {
            const auto outer=a[0].as_array();
            std::lock_guard lock(concurrency::ContainerLock::get_mutex(outer.get()));
            if(outer->size()>physics::max_aabb_boxes)throw std::runtime_error("Physics broadphase box capacity exceeded.");
            entries=*outer;
        }
        std::vector<physics::AabbBounds> boxes;boxes.reserve(entries.size());
        std::size_t dims=0;
        for(const auto& entry:entries){
            if(!entry.is_array()||!entry.as_array())throw std::runtime_error("Physics box expects [min,max].");
            Value lo,hi;
            {
                const auto pair=entry.as_array();std::lock_guard lock(concurrency::ContainerLock::get_mutex(pair.get()));
                if(pair->size()!=2)throw std::runtime_error("Physics box expects [min,max].");
                lo=(*pair)[0];hi=(*pair)[1];
            }
            physics::AabbBounds box;
            const auto copy=[&](const Value& v,std::array<double,4>& out){
                if(!v.is_array()||!v.as_array())throw std::runtime_error("Physics vector expects an array.");
                const auto items=v.as_array();std::lock_guard lock(concurrency::ContainerLock::get_mutex(items.get()));
                if(!dims)dims=items->size();
                if(dims<2||dims>4||items->size()!=dims)throw std::runtime_error("Physics vectors must have matching dimensions of 2, 3 or 4.");
                for(std::size_t i=0;i<dims;++i){
                    if(!(*items)[i].is_number())throw std::runtime_error("Physics vector requires numbers.");
                    out[i]=(*items)[i].as_number();
                }
            };
            copy(lo,box.min);copy(hi,box.max);boxes.push_back(box);
        }
        const auto pairs=physics::aabb_pairs(boxes,dims?dims:2);
        auto out=std::make_shared<std::vector<Value>>();out->reserve(pairs.size());
        for(const auto& [i,j]:pairs)out->emplace_back(std::make_shared<std::vector<Value>>(
            std::initializer_list<Value>{Value(static_cast<double>(i)),Value(static_cast<double>(j))}));
        return Value(out);
    });
    def_phys("phys_sphere_overlap", 4, [phys_vector,phys_scalar](Interpreter&, const std::vector<Value>& a) -> Value {
        auto ac=phys_vector(a[0]),bc=phys_vector(a[2]);
        return Value(physics::sphere_overlap(ac,phys_scalar(a[1]),bc,phys_scalar(a[3])));
    });
    def_phys("phys_sweep_sphere", 5, [phys_vector,phys_scalar,phys_value](Interpreter&, const std::vector<Value>& a) -> Value {
        auto ac=phys_vector(a[0]),delta=phys_vector(a[2]),bc=phys_vector(a[3]);
        auto hit=physics::sweep_sphere(ac,phys_scalar(a[1]),delta,bc,phys_scalar(a[4]));
        if(!hit)return Value();
        auto result=std::make_shared<std::unordered_map<std::string,Value>>();
        (*result)["time"]=Value(hit->time);
        (*result)["normal"]=phys_value(std::span<const double>(hit->normal.data(),ac.size()));
        (*result)["penetration"]=Value(hit->penetration);
        (*result)["started_overlapping"]=Value(hit->started_overlapping);
        return Value(result);
    });
    def_phys("phys_sweep_aabb", 5, [phys_vector,phys_value](Interpreter&, const std::vector<Value>& a) -> Value {
        auto amin=phys_vector(a[0]),amax=phys_vector(a[1]),delta=phys_vector(a[2]);
        auto bmin=phys_vector(a[3]),bmax=phys_vector(a[4]);
        auto hit=physics::sweep_aabb({amin,amax},delta,{bmin,bmax});
        if(!hit)return Value();
        auto result=std::make_shared<std::unordered_map<std::string,Value>>();
        (*result)["time"]=Value(hit->time);
        (*result)["normal"]=phys_value(std::span<const double>(hit->normal.data(),amin.size()));
        (*result)["penetration"]=Value(hit->penetration);
        (*result)["started_overlapping"]=Value(hit->started_overlapping);
        return Value(result);
    });
    def_phys("phys_sweep_aabb_first",4,[phys_value](Interpreter&,const std::vector<Value>& a)->Value{
        try {
        const auto vector=[](const Value& v,std::size_t& dim){
            if(!v.is_array()||!v.as_array())throw std::runtime_error("Physics vector expects an array.");
            const auto arr=v.as_array();std::lock_guard lock(concurrency::ContainerLock::get_mutex(arr.get()));
            if(!dim)dim=arr->size();
            if(dim<2||dim>4||arr->size()!=dim)throw std::runtime_error("Physics vectors require matching dimensions of 2, 3 or 4.");
            std::array<double,4> out{};
            for(std::size_t i=0;i<dim;++i){if(!(*arr)[i].is_number())throw std::runtime_error("Physics vector requires numbers.");out[i]=(*arr)[i].as_number();}
            return out;
        };
        std::size_t dim=0;const auto lo=vector(a[0],dim),hi=vector(a[1],dim),delta=vector(a[2],dim);
        const auto entries=graphics::script_input::bounded(a[3],physics::max_aabb_boxes,"Physics sweep requires a bounded box array.");
        std::vector<physics::AabbBounds> boxes;boxes.reserve(entries.size());
        for(const auto& entry:entries){
            const auto row=graphics::script_input::fixed<2>(entry,"Physics obstacle requires [min,max].");
            boxes.push_back({vector(row[0],dim),vector(row[1],dim)});
        }
        const auto first=physics::sweep_aabb_first({{lo.data(),dim},{hi.data(),dim}},{delta.data(),dim},boxes);
        if(!first)return Value();
        const auto& hit=first->hit;
        auto result=std::make_shared<std::unordered_map<std::string,Value>>();
        (*result)["index"]=Value(static_cast<double>(first->index));(*result)["time"]=Value(hit.time);
        (*result)["normal"]=phys_value({hit.normal.data(),dim});(*result)["penetration"]=Value(hit.penetration);
        (*result)["started_overlapping"]=Value(hit.started_overlapping);return Value(result);
        } catch(const RuntimeError&) { throw; }
        catch(const std::runtime_error& e) {throw RuntimeError(Token{TokenType::Identifier,"phys_sweep_aabb_first",0,0},e.what());}
    });
    def_phys("phys_bounce", 3, [phys_vector,phys_scalar,phys_value](Interpreter&, const std::vector<Value>& a) -> Value {
        auto velocity=phys_vector(a[0]),normal=phys_vector(a[1]);
        auto result=physics::bounce(velocity,normal,phys_scalar(a[2]));
        return phys_value(result);
    });

    def_active("len", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        return builtin::length(args[0]);
    });

    def_active("push", 2, [](Interpreter&, const std::vector<Value>& args) -> Value {
        return builtin::array_push(args[0], args[1]);
    });

    def_active("arr_filled",2,[](Interpreter&,const std::vector<Value>& a)->Value{return builtin::array_filled(a[0],a[1]);});
    def_active("arr_resize",3,[](Interpreter&,const std::vector<Value>& a)->Value{return builtin::array_resize(a[0],a[1],a[2]);});
    def_active("arr_copy_into",5,[](Interpreter&,const std::vector<Value>& a)->Value{return builtin::array_copy_into(a[0],a[1],a[2],a[3],a[4]);});
    def_active("arr_fill_range",4,[](Interpreter&,const std::vector<Value>& a)->Value{return builtin::array_fill_range(a[0],a[1],a[2],a[3]);});
    def_active("arr_splice",4,[](Interpreter&,const std::vector<Value>& a)->Value{return builtin::array_splice(a[0],a[1],a[2],a[3]);});
    def_active("arr_swap",3,[](Interpreter&,const std::vector<Value>& a)->Value{return builtin::array_swap(a[0],a[1],a[2]);});
    def_active("arr_swap_remove",2,[](Interpreter&,const std::vector<Value>& a)->Value{return builtin::array_swap_remove(a[0],a[1]);});
    def_active("arr_search_bounds",3,[](Interpreter&,const std::vector<Value>& a)->Value{return builtin::array_search_bounds(a[0],a[1],a[2]);});
    def_active("arr_reverse_range",3,[](Interpreter&,const std::vector<Value>& a)->Value{return builtin::array_reverse_range(a[0],a[1],a[2]);});
    def_active("arr_rotate_range",4,[](Interpreter&,const std::vector<Value>& a)->Value{return builtin::array_rotate_range(a[0],a[1],a[2],a[3]);});
    def_active("arr_capacity",1,[](Interpreter&,const std::vector<Value>& args)->Value{return builtin::array_capacity(args[0]);});
    def_active("arr_reserve",2,[](Interpreter&,const std::vector<Value>& args)->Value{return builtin::array_reserve(args[0],args[1]);});
    def_active("arr_unique",1,[](Interpreter&,const std::vector<Value>& args)->Value{return builtin::array_unique(args[0]);});
    def_active("arr_extend",2,[](Interpreter&,const std::vector<Value>& args)->Value{return builtin::array_extend(args[0],args[1]);});

    def_active("pop", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        return builtin::array_pop(args[0]);
    });

    def_active("keys", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        return builtin::map_keys(args[0]);
    });

    def_active("values", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        return builtin::map_values(args[0]);
    });

    def_active("range", 2, [](Interpreter&, const std::vector<Value>& args) -> Value {
        const auto error=[](const char* reason){
            return RuntimeError(Token{TokenType::Identifier,"range",0,0},reason);
        };
        if(!args[0].is_number()||!args[1].is_number())
            throw error("range() expects two finite numbers.");
        const double start=args[0].as_number(),end=args[1].as_number();
        if(!std::isfinite(start)||!std::isfinite(end))
            throw error("range() expects two finite numbers.");
        constexpr std::size_t max_elements=1000000;
        Value result(std::make_shared<std::vector<Value>>());
        gc::ScopedRoot root(result);auto items=result.as_array();
        if(start>=end)return result;
        const double span=end-start;
        if(!std::isfinite(span)||span>static_cast<double>(max_elements))
            throw error("range() exceeds one million elements.");
        items->reserve(static_cast<std::size_t>(std::ceil(span)));
        for(double i=start;i<end;){
            const double next=i+1.0;
            if(next<=i)throw error("range() cannot advance by one at this magnitude.");
            if(items->size()==max_elements)throw error("range() exceeds one million elements.");
            items->emplace_back(i);
            i=next;
            if((items->size()&4095u)==0)SafepointManager::instance().poll_safepoint();
        }
        return result;
    });

    def_active("map", 2, [](Interpreter& interp, const std::vector<Value>& args) -> Value {
        if (!args[0].is_array() || !args[1].is_callable()) {
            throw RuntimeError(Token{TokenType::Identifier, "map", 0, 0}, "map() expects array and function.");
        }
        Value result(std::make_shared<std::vector<Value>>());
        gc::ScopedRoot result_root(result);
        auto res = result.as_array();
        auto fn = args[1].as_callable();
        if (fn->min_arity() > 1 || (fn->arity() >= 0 && fn->arity() < 1)) {
            throw RuntimeError(Token{TokenType::Identifier, "map", 0, 0}, "map() callback cannot accept 1 argument.");
        }
        // Callbacks may mutate the original array. Iterate its initial contents.
        Value snapshot(std::make_shared<std::vector<Value>>(iteration_snapshot(args[0])));
        gc::ScopedRoot snapshot_root(snapshot);
        const auto& items = *snapshot.as_array();
        res->reserve(items.size());
        for (const auto& item : items) {
            res->push_back(fn->call(interp, {item}));
        }
        return result;
    });

    def_active("arr_zip",2,[](Interpreter&,const std::vector<Value>& args)->Value{
        const auto error=[](const char* message){return RuntimeError(Token{TokenType::Identifier,"arr_zip",0,0},message);};
        if(!args[0].is_array()||!args[0].as_array()||!args[1].is_array()||!args[1].as_array())throw error("arr_zip expects two arrays.");
        const auto a=args[0].as_array(),b=args[1].as_array();
        Value snapshot(std::make_shared<std::vector<Value>>());gc::ScopedRoot snapshot_root(snapshot);
        auto values=snapshot.as_array();
        const auto capture=[&]{
            const auto n=std::min(a->size(),b->size());
            if(n>builtin::max_bulk_array_elements)throw error("arr_zip exceeds one million pairs.");
            values->reserve(n*2);
            for(std::size_t i=0;i<n;++i){values->push_back((*a)[i]);values->push_back((*b)[i]);}
        };
        auto& al=concurrency::ContainerLock::get_mutex(a.get());auto& bl=concurrency::ContainerLock::get_mutex(b.get());
        if(&al==&bl){std::lock_guard lock(al);capture();}
        else{std::scoped_lock lock(al,bl);capture();}
        // Allocate independently owned pair arrays after dropping source locks.
        Value result(std::make_shared<std::vector<Value>>());gc::ScopedRoot result_root(result);auto out=result.as_array();
        out->reserve(values->size()/2);
        for(std::size_t i=0;i<values->size();i+=2){
            auto pair=std::make_shared<std::vector<Value>>();pair->reserve(2);
            pair->push_back((*values)[i]);pair->push_back((*values)[i+1]);out->emplace_back(std::move(pair));
            if((out->size()&4095u)==0)SafepointManager::instance().poll_safepoint();
        }
        return result;
    });
    def_active("arr_flatten_one",1,[](Interpreter&,const std::vector<Value>& args)->Value{
        if(!args[0].is_array())throw RuntimeError(Token{TokenType::Identifier,"arr_flatten_one",0,0},"arr_flatten_one expects an array.");
        return builtin::flatten_one(args[0]);
    });
    def_active("arr_chunk",2,[](Interpreter&,const std::vector<Value>& args)->Value{
        const auto error=[](const char* message){return RuntimeError(Token{TokenType::Identifier,"arr_chunk",0,0},message);};
        if(!args[0].is_array()||!args[0].as_array()||!args[1].is_number())throw error("arr_chunk expects array and positive integer size.");
        const double size=args[1].as_number();
        if(!std::isfinite(size)||size<1||size>9007199254740991.0||std::trunc(size)!=size)
            throw error("arr_chunk size must be a positive safe integer.");
        Value snapshot(std::make_shared<std::vector<Value>>());gc::ScopedRoot snapshot_root(snapshot);
        auto values=snapshot.as_array();
        {
            auto source=args[0].as_array();std::lock_guard lock(concurrency::ContainerLock::get_mutex(source.get()));
            if(source->size()>builtin::max_bulk_array_elements)throw error("arr_chunk exceeds one million input elements.");
            *values=*source;
        }
        Value result(std::make_shared<std::vector<Value>>());gc::ScopedRoot result_root(result);
        if(values->empty())return result;
        const auto stride=static_cast<std::size_t>(std::min(size,static_cast<double>(values->size())));
        auto out=result.as_array();out->reserve(values->size()/stride+(values->size()%stride!=0));
        for(std::size_t start=0;start<values->size();){
            const auto end=start+std::min(stride,values->size()-start);
            out->emplace_back(std::make_shared<std::vector<Value>>(values->begin()+start,values->begin()+end));
            start=end;if((out->size()&4095u)==0)SafepointManager::instance().poll_safepoint();
        }
        return result;
    });
    def_active("arr_sorted_by",3,[](Interpreter& interp,const std::vector<Value>& args)->Value{
        const auto error=[](const char* message){
            return RuntimeError(Token{TokenType::Identifier,"arr_sorted_by",0,0},message);
        };
        if(!args[0].is_array()||!args[0].as_array()||!args[1].is_callable()||!args[2].is_bool())
            throw error("arr_sorted_by expects an array, key function and descending boolean.");
        auto fn=args[1].as_callable();
        if(fn->min_arity()>1||(fn->arity()>=0&&fn->arity()<1))throw error("Key function cannot accept one argument.");
        Value snapshot(std::make_shared<std::vector<Value>>());gc::ScopedRoot snapshot_root(snapshot);
        {
            auto source=args[0].as_array();std::lock_guard lock(concurrency::ContainerLock::get_mutex(source.get()));
            if(source->size()>builtin::max_bulk_array_elements)throw error("arr_sorted_by exceeds one million elements.");
            *snapshot.as_array()=*source;
        }
        // Keys are finite numbers or immutable strings only. Callback is
        // evaluated exactly once per initial slot, without container locks.
        std::vector<builtin::SortKeyEntry> entries;const auto& items=*snapshot.as_array();entries.reserve(items.size());
        std::size_t key_bytes=0;constexpr std::size_t limit=64u*1024u*1024u;
        for(std::size_t i=0;i<items.size();++i){
            auto key=fn->call(interp,{items[i]});
            if(key.is_string()){
                if(key.as_string().size()>limit-key_bytes)throw error("arr_sorted_by string keys exceed 64 MiB.");
                key_bytes+=key.as_string().size();
            }else if(!key.is_number()||!std::isfinite(key.as_number()))throw error("Key function must return a finite number or string.");
            entries.push_back({std::move(key),i});
        }
        builtin::order_sort_keys(entries,args[2].as_bool());
        Value result(std::make_shared<std::vector<Value>>());gc::ScopedRoot result_root(result);
        auto out=result.as_array();out->reserve(entries.size());
        for(const auto& entry:entries)out->push_back(items[entry.index]);
        return result;
    });

    def_active("filter", 2, [](Interpreter& interp, const std::vector<Value>& args) -> Value {
        if (!args[0].is_array() || !args[1].is_callable()) {
            throw RuntimeError(Token{TokenType::Identifier, "filter", 0, 0}, "filter() expects array and function.");
        }
        Value result(std::make_shared<std::vector<Value>>());
        gc::ScopedRoot result_root(result);
        auto res = result.as_array();
        auto fn = args[1].as_callable();
        if (fn->min_arity() > 1 || (fn->arity() >= 0 && fn->arity() < 1)) {
            throw RuntimeError(Token{TokenType::Identifier, "filter", 0, 0}, "filter() callback cannot accept 1 argument.");
        }
        // Callbacks may mutate the original array. Iterate its initial contents.
        Value snapshot(std::make_shared<std::vector<Value>>(iteration_snapshot(args[0])));
        gc::ScopedRoot snapshot_root(snapshot);
        const auto& items = *snapshot.as_array();
        for (const auto& item : items) {
            if (fn->call(interp, {item}).is_truthy()) {
                res->push_back(item);
            }
        }
        return result;
    });

    def_active("reduce", 3, [](Interpreter& interp, const std::vector<Value>& args) -> Value {
        if (!args[0].is_array() || !args[1].is_callable()) {
            throw RuntimeError(Token{TokenType::Identifier, "reduce", 0, 0}, "reduce() expects array, function, and initial value.");
        }
        auto fn = args[1].as_callable();
        if (fn->min_arity() > 2 || (fn->arity() >= 0 && fn->arity() < 2)) {
            throw RuntimeError(Token{TokenType::Identifier, "reduce", 0, 0}, "reduce() callback cannot accept 2 arguments.");
        }
        // Callbacks may mutate the original array. Iterate its initial contents.
        Value snapshot(std::make_shared<std::vector<Value>>(iteration_snapshot(args[0])));
        gc::ScopedRoot snapshot_root(snapshot);
        const auto& items = *snapshot.as_array();
        Value acc = args[2];
        gc::ScopedRoot acc_root(acc);
        for (const auto& item : items) {
            acc = fn->call(interp, {acc, item});
        }
        return acc;
    });

    def("type", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        return Value(args[0].type_name());
    });

    def("time", 0, [](Interpreter&, const std::vector<Value>&) -> Value {
        auto now = std::chrono::system_clock::now().time_since_epoch();
        double ms = static_cast<double>(std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
        return Value(ms);
    });

    def("clock", 0, [](Interpreter&, const std::vector<Value>&) -> Value {
        const auto now=std::chrono::steady_clock::now();
        return Value(std::chrono::duration<double>(now.time_since_epoch()).count());
    });

    def("now", 0, [](Interpreter&, const std::vector<Value>&) -> Value {
        auto now = std::chrono::system_clock::now().time_since_epoch();
        double ms = static_cast<double>(std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
        return Value(ms);
    });

    def("assert", 2, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (!args[0].is_truthy()) {
            throw RuntimeError(Token{TokenType::Identifier, "assert", 0, 0}, "Assertion failed: " + args[1].to_string());
        }
        return Value(true);
    });

    const auto stringify_hook=[](Interpreter& interp,const std::vector<Value>& args)->Value{
        Value method=builtin::map_string_hook(args[0]);
        if(method.is_callable()){
            gc::ScopedRoot receiver_root(args[0]);
            gc::ScopedRoot method_root(method);
            BoundMethod bound(args[0],method.as_callable());
            return bound.call(interp,{});
        }
        return Value(args[0].to_string());
    };
    def_active("str",1,stringify_hook);
    def_active("to_string",1,stringify_hook);
    def_active("to_str",1,stringify_hook);

    def("num", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        return convert_number(args[0]);
    });

    // Math Native Functions
    def("abs", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (!args[0].is_number()) throw RuntimeError(Token{TokenType::Identifier, "abs", 0, 0}, "abs() expects a number.");
        return Value(std::abs(args[0].as_number()));
    });
    def("min", 2, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (!args[0].is_number() || !args[1].is_number()) {
            throw RuntimeError(Token{TokenType::Identifier, "min", 0, 0}, "min() expects two numbers.");
        }
        return Value(std::min(args[0].as_number(), args[1].as_number()));
    });
    def("max", 2, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (!args[0].is_number() || !args[1].is_number()) {
            throw RuntimeError(Token{TokenType::Identifier, "max", 0, 0}, "max() expects two numbers.");
        }
        return Value(std::max(args[0].as_number(), args[1].as_number()));
    });
    const auto power_builtin=[](Interpreter&,const std::vector<Value>& args)->Value{
        if(!args[0].is_number()||!args[1].is_number())throw RuntimeError(Token{TokenType::Identifier,"pow",0,0},"pow() expects two numbers.");
        return Value(std::pow(args[0].as_number(),args[1].as_number()));
    };
    def("pow",2,power_builtin);def("math_pow",2,power_builtin);
    const auto hypot_builtin=[](Interpreter&,const std::vector<Value>& args)->Value{
        if(!args[0].is_number()||!args[1].is_number())throw RuntimeError(Token{TokenType::Identifier,"hypot",0,0},"hypot() expects two numbers.");
        return Value(std::hypot(args[0].as_number(),args[1].as_number()));
    };
    def("hypot",2,hypot_builtin);def("math_hypot",2,hypot_builtin);
    def("math_factorial",1,[](Interpreter&,const std::vector<Value>& args)->Value{
        const auto error=[](){return RuntimeError(Token{TokenType::Identifier,"factorial",0,0},"factorial() expects an integer in 0..170.");};
        if(!args[0].is_number())throw error();
        const double n=args[0].as_number();
        if(!std::isfinite(n)||n<0||n>170||std::trunc(n)!=n)throw error();
        double result=1;for(int i=2;i<=static_cast<int>(n);++i)result*=i;
        return Value(result);
    });
    const auto statistics_builtin=[](const Value& input,bool spread)->numeric::Statistics{
        if(!input.is_array()||!input.as_array())throw RuntimeError(Token{TokenType::Identifier,"math_statistics",0,0},"Statistics expect an array.");
        const auto a=input.as_array();std::lock_guard lock(concurrency::ContainerLock::get_mutex(a.get()));
        try{return numeric::statistics(a->size(),[&](std::size_t i){
            if(!(*a)[i].is_number())throw std::invalid_argument("Statistics require finite numbers.");
            return (*a)[i].as_number();
        },spread);}catch(const std::invalid_argument& e){throw RuntimeError(Token{TokenType::Identifier,"math_statistics",0,0},e.what());}
    };
    def_active("math_mean",1,[statistics_builtin](Interpreter&,const std::vector<Value>& a)->Value{return Value(statistics_builtin(a[0],false).mean);});
    def_active("math_variance",1,[statistics_builtin](Interpreter&,const std::vector<Value>& a)->Value{return Value(statistics_builtin(a[0],true).variance);});
    def_active("math_stddev",1,[statistics_builtin](Interpreter&,const std::vector<Value>& a)->Value{return Value(statistics_builtin(a[0],true).deviation);});
    def_active("math_statistics",1,[statistics_builtin](Interpreter&,const std::vector<Value>& a)->Value{
        const auto s=statistics_builtin(a[0],true);return Value(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{Value(s.mean),Value(s.variance),Value(s.deviation)}));
    });
    const auto interpolation=[](const std::vector<Value>& a,double(*fn)(double,double,double))->Value{
        if(!a[0].is_number()||!a[1].is_number()||!a[2].is_number())
            throw RuntimeError(Token{TokenType::Identifier,"math_interpolation",0,0},"Interpolation expects three numbers.");
        try{return Value(fn(a[0].as_number(),a[1].as_number(),a[2].as_number()));}
        catch(const std::invalid_argument& e){throw RuntimeError(Token{TokenType::Identifier,"math_interpolation",0,0},e.what());}
    };
    def("math_lerp",3,[interpolation](Interpreter&,const std::vector<Value>& a)->Value{return interpolation(a,numeric::lerp);});
    def("math_inverse_lerp",3,[interpolation](Interpreter&,const std::vector<Value>& a)->Value{return interpolation(a,numeric::inverse_lerp);});
    def("math_smoothstep",3,[interpolation](Interpreter&,const std::vector<Value>& a)->Value{return interpolation(a,numeric::smoothstep);});
    def_active("math_quantiles",2,[](Interpreter&,const std::vector<Value>& a)->Value{
        const auto error=[](const char* message){return RuntimeError(Token{TokenType::Identifier,"math_quantiles",0,0},message);};
        if(!a[0].is_array()||!a[0].as_array()||!a[1].is_array()||!a[1].as_array())throw error("Quantiles expect sample and position arrays.");
        const auto samples=a[0].as_array(),positions=a[1].as_array();std::vector<double> data,ps;
        const auto capture=[&]{
            if(samples->size()>numeric::max_quantile_samples||positions->size()>numeric::max_quantile_positions)throw error("Quantile input exceeds its size limit.");
            data.reserve(samples->size());ps.reserve(positions->size());
            for(const auto& x:*samples){if(!x.is_number())throw error("Quantile samples must be finite numbers.");data.push_back(x.as_number());}
            for(const auto& p:*positions){if(!p.is_number())throw error("Quantile positions must be numbers in 0..1.");ps.push_back(p.as_number());}
        };
        auto& sl=concurrency::ContainerLock::get_mutex(samples.get());auto& pl=concurrency::ContainerLock::get_mutex(positions.get());
        if(&sl==&pl){std::lock_guard lock(sl);capture();}else{std::scoped_lock lock(sl,pl);capture();}
        try{
            SafepointManager::instance().poll_safepoint();
            const auto q=numeric::quantiles(std::move(data),ps);
            auto out=std::make_shared<std::vector<Value>>();out->reserve(q.size());
            for(const auto& x:q)if(x)out->emplace_back(*x);else out->emplace_back();
            return Value(out);
        }catch(const std::invalid_argument& e){throw error(e.what());}
    });
    const auto matrix_dim=[](const Value& v)->std::size_t{
        if(!v.is_number()||!std::isfinite(v.as_number())||v.as_number()<1||v.as_number()>numeric::max_matrix_dimension||
           std::trunc(v.as_number())!=v.as_number())
            throw RuntimeError(Token{TokenType::Identifier,"math_matrix",0,0},"Matrix dimensions must be integers in 1..512.");
        return static_cast<std::size_t>(v.as_number());
    };
    const auto matrix_values=[](std::vector<double> data){
        auto out=std::make_shared<std::vector<Value>>();out->reserve(data.size());
        for(double v:data)out->emplace_back(v);
        return Value(out);
    };
    def_active("math_matrix_transpose",3,[matrix_dim,matrix_values](Interpreter&,const std::vector<Value>& a)->Value{
        const auto error=[](const char* message){return RuntimeError(Token{TokenType::Identifier,"math_matrix_transpose",0,0},message);};
        const auto rows=matrix_dim(a[1]),cols=matrix_dim(a[2]);
        if(!a[0].is_array()||!a[0].as_array())throw error("Matrix transpose expects a flat array.");
        const auto array=a[0].as_array();std::vector<double> snapshot;
        {
            std::lock_guard lock(concurrency::ContainerLock::get_mutex(array.get()));
            if(array->size()!=rows*cols)throw error("Matrix array does not match the declared dimensions.");
            snapshot.reserve(array->size());for(const auto& v:*array){
                if(!v.is_number()||!std::isfinite(v.as_number()))throw error("Matrix values must be finite numbers.");snapshot.push_back(v.as_number());
            }
        }
        try{return matrix_values(numeric::matrix_transpose(snapshot,rows,cols));}catch(const std::invalid_argument& e){throw error(e.what());}
    });
    def_active("math_matrix_identity",1,[matrix_dim,matrix_values](Interpreter&,const std::vector<Value>& a)->Value{
        return matrix_values(numeric::matrix_identity(matrix_dim(a[0])));
    });
    const auto matrix_product=[matrix_dim,matrix_values](const std::vector<Value>& a,bool exact)->Value{
        const auto error=[exact](const char* message){return RuntimeError(Token{TokenType::Identifier,exact?"math_matmul_exact":"math_matmul",0,0},message);};
        const auto rows=matrix_dim(a[1]),inner=matrix_dim(a[2]),cols=matrix_dim(a[4]);
        try{numeric::matrix_shape(rows,inner,cols);}catch(const std::invalid_argument& e){throw error(e.what());}
        if(!a[0].is_array()||!a[0].as_array()||!a[3].is_array()||!a[3].as_array())throw error("Matrix multiplication expects flat arrays.");
        const auto left=a[0].as_array(),right=a[3].as_array();std::vector<double> lhs,rhs;
        const auto capture=[&]{
            if(left->size()!=rows*inner||right->size()!=inner*cols)throw error("Matrix arrays do not match the declared dimensions.");
            const auto copy=[&](const auto& values,auto& data){
                data.reserve(values.size());
                for(const auto& v:values){if(!v.is_number()||!std::isfinite(v.as_number()))throw error("Matrix values must be finite numbers.");data.push_back(v.as_number());}
            };
            copy(*left,lhs);if(left.get()!=right.get())copy(*right,rhs);
        };
        auto& ll=concurrency::ContainerLock::get_mutex(left.get());auto& rl=concurrency::ContainerLock::get_mutex(right.get());
        if(&ll==&rl){std::lock_guard lock(ll);capture();}else{std::scoped_lock lock(ll,rl);capture();}
        try{
            const auto& right_data=left.get()==right.get()?lhs:rhs;
            const auto poll=[]{SafepointManager::instance().poll_safepoint();};
            return matrix_values(exact?numeric::matrix_multiply_exact(lhs,rows,inner,right_data,cols,poll):
                numeric::matrix_multiply(lhs,rows,inner,right_data,cols,poll));
        }catch(const std::invalid_argument& e){throw error(e.what());}
    };
    def_active("math_matmul",5,[matrix_product](Interpreter&,const std::vector<Value>& a)->Value{return matrix_product(a,false);});
    def_active("math_matmul_exact",5,[matrix_product](Interpreter&,const std::vector<Value>& a)->Value{return matrix_product(a,true);});
    const auto vector_snapshot=[](const Value& v){
        const auto error=[](const char* message){return RuntimeError(Token{TokenType::Identifier,"math_vector",0,0},message);};
        if(!v.is_array()||!v.as_array())throw error("Vector operations expect a numeric array.");
        const auto values=v.as_array();std::vector<double> data;
        std::lock_guard lock(concurrency::ContainerLock::get_mutex(values.get()));
        if(values->size()>numeric::max_vector_elements)throw error("Vector exceeds one million elements.");
        data.reserve(values->size());for(const auto& x:*values){
            if(!x.is_number()||!std::isfinite(x.as_number()))throw error("Vector values must be finite numbers.");
            data.push_back(x.as_number());
        }
        return data;
    };
    def_active("math_sum_exact",1,[vector_snapshot](Interpreter&,const std::vector<Value>& a)->Value{
        const auto data=vector_snapshot(a[0]);
        try{return Value(numeric::sum_exact(data,[]{SafepointManager::instance().poll_safepoint();}));}
        catch(const std::invalid_argument& e){throw RuntimeError(Token{TokenType::Identifier,"math_sum_exact",0,0},e.what());}
    });
    def_active("math_vector_norm",1,[vector_snapshot](Interpreter&,const std::vector<Value>& a)->Value{
        const auto data=vector_snapshot(a[0]);
        try{return Value(numeric::vector_norm(data,[]{SafepointManager::instance().poll_safepoint();}));}
        catch(const std::invalid_argument& e){throw RuntimeError(Token{TokenType::Identifier,"math_vector_norm",0,0},e.what());}
    });
    def_active("math_vector_normalize",1,[vector_snapshot,matrix_values](Interpreter&,const std::vector<Value>& a)->Value{
        const auto data=vector_snapshot(a[0]);
        try{return matrix_values(numeric::vector_normalize(data,[]{SafepointManager::instance().poll_safepoint();}));}
        catch(const std::invalid_argument& e){throw RuntimeError(Token{TokenType::Identifier,"math_vector_normalize",0,0},e.what());}
    });
    struct VectorPairSnapshot {
        std::vector<double> lhs,rhs;bool alias;
        std::span<const double> right()const{return alias?std::span<const double>(lhs):std::span<const double>(rhs);}
    };
    const auto vector_pair_snapshot=[](const std::vector<Value>& a,const char* name){
        const auto error=[name](const char* message){return RuntimeError(Token{TokenType::Identifier,name,0,0},message);};
        if(!a[0].is_array()||!a[0].as_array()||!a[1].is_array()||!a[1].as_array())throw error("Vector operation expects numeric arrays.");
        const auto left=a[0].as_array(),right=a[1].as_array();VectorPairSnapshot out{{},{},left.get()==right.get()};
        const auto capture=[&]{
            if(left->size()!=right->size())throw error("Vector arrays must have equal lengths.");
            if(left->size()>numeric::max_vector_elements)throw error("Vector exceeds one million elements.");
            const auto copy=[&](const auto& src,auto& dest){
                dest.reserve(src.size());
                for(const auto& v:src){
                    if(!v.is_number()||!std::isfinite(v.as_number()))throw error("Vector values must be finite numbers.");
                    dest.push_back(v.as_number());
                }
            };
            copy(*left,out.lhs);if(!out.alias)copy(*right,out.rhs);
        };
        auto& ll=concurrency::ContainerLock::get_mutex(left.get());auto& rl=concurrency::ContainerLock::get_mutex(right.get());
        if(&ll==&rl){std::lock_guard lock(ll);capture();}else{std::scoped_lock lock(ll,rl);capture();}
        return out;
    };
    def_active("math_vector_dot",2,[vector_pair_snapshot](Interpreter&,const std::vector<Value>& a)->Value{
        const auto data=vector_pair_snapshot(a,"math_vector_dot");
        try{return Value(numeric::vector_dot(data.lhs,data.right(),[]{SafepointManager::instance().poll_safepoint();}));}
        catch(const std::invalid_argument& e){throw RuntimeError(Token{TokenType::Identifier,"math_vector_dot",0,0},e.what());}
    });
    def_active("math_vector_distance",2,[vector_pair_snapshot](Interpreter&,const std::vector<Value>& a)->Value{
        const auto data=vector_pair_snapshot(a,"math_vector_distance");
        try{return Value(numeric::vector_distance(data.lhs,data.right(),[]{SafepointManager::instance().poll_safepoint();}));}
        catch(const std::invalid_argument& e){throw RuntimeError(Token{TokenType::Identifier,"math_vector_distance",0,0},e.what());}
    });
    def_active("math_vector_cross3",2,[vector_pair_snapshot,matrix_values](Interpreter&,const std::vector<Value>& a)->Value{
        const auto data=vector_pair_snapshot(a,"math_vector_cross3");
        try{
            const auto result=numeric::vector_cross3(data.lhs,data.right(),[]{SafepointManager::instance().poll_safepoint();});
            return matrix_values(std::vector<double>(result.begin(),result.end()));
        }catch(const std::invalid_argument& e){throw RuntimeError(Token{TokenType::Identifier,"math_vector_cross3",0,0},e.what());}
    });
    def("sqrt", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (!args[0].is_number()) throw RuntimeError(Token{TokenType::Identifier, "sqrt", 0, 0}, "sqrt() expects number.");
        return Value(std::sqrt(args[0].as_number()));
    });
    def("sin", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (!args[0].is_number()) throw RuntimeError(Token{TokenType::Identifier, "sin", 0, 0}, "sin() expects number.");
        return Value(std::sin(args[0].as_number()));
    });
    def("cos", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (!args[0].is_number()) throw RuntimeError(Token{TokenType::Identifier, "cos", 0, 0}, "cos() expects number.");
        return Value(std::cos(args[0].as_number()));
    });
    def("tan", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (!args[0].is_number()) throw RuntimeError(Token{TokenType::Identifier, "tan", 0, 0}, "tan() expects number.");
        return Value(std::tan(args[0].as_number()));
    });
    def("floor", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (!args[0].is_number()) throw RuntimeError(Token{TokenType::Identifier, "floor", 0, 0}, "floor() expects number.");
        return Value(std::floor(args[0].as_number()));
    });
    def("ceil", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (!args[0].is_number()) throw RuntimeError(Token{TokenType::Identifier, "ceil", 0, 0}, "ceil() expects number.");
        return Value(std::ceil(args[0].as_number()));
    });
    def("round", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (!args[0].is_number()) throw RuntimeError(Token{TokenType::Identifier, "round", 0, 0}, "round() expects number.");
        return Value(std::round(args[0].as_number()));
    });
    def("log", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (!args[0].is_number()) throw RuntimeError(Token{TokenType::Identifier, "log", 0, 0}, "log() expects number.");
        return Value(std::log(args[0].as_number()));
    });
    def("exp", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (!args[0].is_number()) throw RuntimeError(Token{TokenType::Identifier, "exp", 0, 0}, "exp() expects number.");
        return Value(std::exp(args[0].as_number()));
    });
    def("rand", 0, [](Interpreter&, const std::vector<Value>&) -> Value {
        thread_local std::mt19937_64 rng(std::random_device{}());
        thread_local std::uniform_real_distribution<double> dist(0.0,1.0);
        return Value(dist(rng));
    });
    def("rand_int", 2, [](Interpreter&, const std::vector<Value>& args) -> Value {
        const auto error=[]{
            return RuntimeError(Token{TokenType::Identifier,"rand_int",0,0},
                "rand_int() expects finite bounds within the exact integer range +/-2^53.");
        };
        if(!args[0].is_number()||!args[1].is_number())throw error();
        constexpr double exact=9007199254740992.0;
        const double a=args[0].as_number(),b=args[1].as_number();
        if(!std::isfinite(a)||!std::isfinite(b)||std::abs(a)>exact||std::abs(b)>exact)
            throw error();
        auto low=static_cast<std::int64_t>(a),high=static_cast<std::int64_t>(b);
        if(low>high)std::swap(low,high);
        thread_local std::mt19937_64 rng(std::random_device{}());
        return Value(static_cast<double>(std::uniform_int_distribution<std::int64_t>(low,high)(rng)));
    });

    // String & Array Native Functions
    def_active("split", 2, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (!args[0].is_string() || !args[1].is_string()) {
            throw RuntimeError(Token{TokenType::Identifier, "split", 0, 0}, "split() expects two strings.");
        }
        const std::string& s = args[0].as_string();
        const std::string& delim = args[1].as_string();
        auto res = std::make_shared<std::vector<Value>>();
        if (delim.empty()) {
            res->reserve(s.size());
            for (char c : s) res->emplace_back(std::string(1, c));
            return Value(res);
        }
        if (delim.size() == 1 && s.size() >= 1024)
            res->reserve(1 + std::count(s.begin(), s.end(), delim.front()));
        size_t start = 0;
        size_t end = s.find(delim);
        while (end != std::string::npos) {
            res->emplace_back(s.substr(start, end - start));
            start = end + delim.length();
            end = s.find(delim, start);
        }
        res->emplace_back(s.substr(start));
        return Value(res);
    });

    def_active("join", 2, [](Interpreter&, const std::vector<Value>& args) -> Value {
        return builtin::string_join(args[0],args[1]);
    });
    def_active("contains", 2, [](Interpreter&, const std::vector<Value>& args) -> Value {
        return Value(builtin::sequence_contains(args[0],args[1]));
    });

    def("to_upper", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (!args[0].is_string()) throw RuntimeError(Token{TokenType::Identifier, "to_upper", 0, 0}, "to_upper() expects a string.");
        return Value(text::convert_case<true>(args[0].as_string()));
    });

    def("to_lower", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (!args[0].is_string()) throw RuntimeError(Token{TokenType::Identifier, "to_lower", 0, 0}, "to_lower() expects a string.");
        return Value(text::convert_case<false>(args[0].as_string()));
    });

    def("trim", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (!args[0].is_string()) throw RuntimeError(Token{TokenType::Identifier, "trim", 0, 0}, "trim() expects a string.");
        const std::string& s = args[0].as_string();
        auto start = s.find_first_not_of(" \t\n\r");
        if (start == std::string::npos) return Value("");
        auto end = s.find_last_not_of(" \t\n\r");
        return Value(s.substr(start, end - start + 1));
    });

    def("replace", 3, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (!args[0].is_string() || !args[1].is_string() || !args[2].is_string()) {
            throw RuntimeError(Token{TokenType::Identifier, "replace", 0, 0}, "replace() expects three strings.");
        }
        return Value(text::replace_all(args[0].as_string(), args[1].as_string(), args[2].as_string()));
    });

    def_active("index_of", 2, [](Interpreter&, const std::vector<Value>& args) -> Value {
        return Value(builtin::sequence_index(args[0],args[1]));
    });

    const auto gzip_permission=[](Interpreter& interp,const char* operation){
        if(interp.sandbox().enabled&&!interp.sandbox().allow_ffi)
            throw RuntimeError(Token{TokenType::Identifier,operation,0,0},"Gzip native codec blocked by sandbox policy.");
    };
    def_active("gzip_available",0,[gzip_permission](Interpreter& interp,const std::vector<Value>&)->Value{
        gzip_permission(interp,"gzip_available");return Value(gzip::available());
    });
    def_active("gzip_compress_bytes",2,[gzip_permission](Interpreter& interp,const std::vector<Value>& args)->Value{
        gzip_permission(interp,"gzip_compress_bytes");
        const auto level=args[1].is_number()?truncate_i64(args[1].as_number()):std::nullopt;
        if(!args[0].is_string()||!level||static_cast<double>(*level)!=args[1].as_number()||*level< -1||*level>9)
            throw RuntimeError(Token{TokenType::Identifier,"gzip_compress_bytes",0,0},"Gzip expects a byte string and integer level -1..9.");
        try{return Value(gzip::compress(args[0].as_string(),static_cast<int>(*level)));}
        catch(const std::runtime_error& e){throw RuntimeError(Token{TokenType::Identifier,"gzip_compress_bytes",0,0},e.what());}
    });
    def_active("gzip_decompress_bytes",2,[gzip_permission](Interpreter& interp,const std::vector<Value>& args)->Value{
        gzip_permission(interp,"gzip_decompress_bytes");
        const auto limit=args[1].is_number()?truncate_i64(args[1].as_number()):std::nullopt;
        if(!args[0].is_string()||!limit||static_cast<double>(*limit)!=args[1].as_number()||*limit<0||static_cast<std::uint64_t>(*limit)>gzip::max_bytes)
            throw RuntimeError(Token{TokenType::Identifier,"gzip_decompress_bytes",0,0},"Gzip expects a byte string and integer output limit 0..67108864.");
        try{return Value(gzip::decompress(args[0].as_string(),static_cast<std::size_t>(*limit)));}
        catch(const std::runtime_error& e){throw RuntimeError(Token{TokenType::Identifier,"gzip_decompress_bytes",0,0},e.what());}
    });
    def_active("crc32_ieee",1,[](Interpreter&,const std::vector<Value>& args)->Value{
        if(!args[0].is_string())throw RuntimeError(Token{TokenType::Identifier,"crc32_ieee",0,0},"crc32_ieee expects a byte string.");
        return Value(static_cast<double>(checksums::crc32(args[0].as_string())));
    });
    def_active("adler32_bytes",1,[](Interpreter&,const std::vector<Value>& args)->Value{
        if(!args[0].is_string())throw RuntimeError(Token{TokenType::Identifier,"adler32_bytes",0,0},"adler32_bytes expects a byte string.");
        return Value(static_cast<double>(checksums::adler32(args[0].as_string())));
    });
    const auto utf8_error=[](const char* message){return RuntimeError(Token{TokenType::Identifier,"utf8",0,0},message);};
    const auto utf8_text=[utf8_error](const Value& v)->const std::string&{
        if(!v.is_string())throw utf8_error("UTF-8 operations expect a string.");return v.as_string();
    };
    const auto utf8_point=[utf8_error](const Value& v)->std::uint32_t{
        if(!v.is_number()||!std::isfinite(v.as_number())||v.as_number()<0||v.as_number()>0x10ffff||std::trunc(v.as_number())!=v.as_number())
            throw utf8_error("Expected an integer Unicode scalar value.");
        const auto cp=static_cast<std::uint32_t>(v.as_number());
        if(!utf8::valid_scalar(cp))throw utf8_error("Surrogates are not Unicode scalar values.");return cp;
    };
    def("utf8_is_valid",1,[utf8_text](Interpreter&,const std::vector<Value>& a)->Value{return Value(utf8::valid(utf8_text(a[0])));});
    def("utf8_length",1,[utf8_text,utf8_error](Interpreter&,const std::vector<Value>& a)->Value{
        try{return Value(static_cast<double>(utf8::length(utf8_text(a[0]))));}catch(const std::invalid_argument& e){throw utf8_error(e.what());}
    });
    def("utf8_codepoint",1,[utf8_text,utf8_error](Interpreter&,const std::vector<Value>& a)->Value{
        const auto& s=utf8_text(a[0]);const auto d=utf8::decode(s,0);
        if(!d.width||d.width!=s.size())throw utf8_error("Expected exactly one UTF-8 scalar.");return Value(static_cast<double>(d.value));
    });
    def("utf8_from_codepoint",1,[utf8_point](Interpreter&,const std::vector<Value>& a)->Value{
        std::string result;utf8::append(result,utf8_point(a[0]));return Value(std::move(result));
    });
    def_active("utf8_codepoints",1,[utf8_text,utf8_error](Interpreter&,const std::vector<Value>& a)->Value{
        const auto& s=utf8_text(a[0]);
        if(s.size()>4*builtin::max_bulk_array_elements)throw utf8_error("UTF-8 result exceeds one million scalar values.");
        std::size_t n=0;try{n=utf8::length(s);}catch(const std::invalid_argument& e){throw utf8_error(e.what());}
        if(n>builtin::max_bulk_array_elements)throw utf8_error("UTF-8 result exceeds one million scalar values.");
        auto out=std::make_shared<std::vector<Value>>();out->reserve(n);
        for(std::size_t p=0;p<s.size();){
            const auto d=utf8::decode(s,p);out->emplace_back(static_cast<double>(d.value));p+=d.width;
        }
        return Value(out);
    });
    def_active("utf8_from_codepoints",1,[utf8_point,utf8_error](Interpreter&,const std::vector<Value>& a)->Value{
        if(!a[0].is_array()||!a[0].as_array())throw utf8_error("Expected an array of Unicode scalar values.");
        const auto data=a[0].as_array();std::lock_guard lock(concurrency::ContainerLock::get_mutex(data.get()));
        if(data->size()>builtin::max_bulk_array_elements)throw utf8_error("UTF-8 input exceeds one million scalar values.");
        std::string out;out.reserve(data->size());for(const auto& cp:*data)utf8::append(out,utf8_point(cp));return Value(std::move(out));
    });
    def("utf8_reverse",1,[utf8_text,utf8_error](Interpreter&,const std::vector<Value>& a)->Value{
        const auto& s=utf8_text(a[0]);if(s.size()>64u*1024u*1024u)throw utf8_error("UTF-8 reverse input exceeds 64 MiB.");
        try{return Value(utf8::reverse(s));}catch(const std::invalid_argument& e){throw utf8_error(e.what());}
    });
    const auto unicode_has=[](const Value& v,unicode_category::Flag flag){
        if(!v.is_string())return false;
        const auto& s=v.as_string();const auto cp=utf8::decode(s,0);
        return cp.width&&cp.width==s.size()&&unicode_category::has(cp.value,flag);
    };
    def("utf8_is_alpha",1,[unicode_has](Interpreter&,const std::vector<Value>& a)->Value{return Value(unicode_has(a[0],unicode_category::Letter));});
    def("utf8_is_digit",1,[unicode_has](Interpreter&,const std::vector<Value>& a)->Value{return Value(unicode_has(a[0],unicode_category::DecimalDigit));});
    def("utf8_is_space",1,[unicode_has](Interpreter&,const std::vector<Value>& a)->Value{return Value(unicode_has(a[0],unicode_category::WhiteSpace));});
    def("utf8_is_upper",1,[unicode_has](Interpreter&,const std::vector<Value>& a)->Value{return Value(unicode_has(a[0],unicode_category::UppercaseLetter));});
    def("utf8_is_lower",1,[unicode_has](Interpreter&,const std::vector<Value>& a)->Value{return Value(unicode_has(a[0],unicode_category::LowercaseLetter));});
    def("utf8_to_upper",1,[utf8_text,utf8_error](Interpreter&,const std::vector<Value>& a)->Value{
        try{return Value(unicode_case::convert(utf8_text(a[0]),true));}catch(const std::invalid_argument& e){throw utf8_error(e.what());}
    });
    def("utf8_to_lower",1,[utf8_text,utf8_error](Interpreter&,const std::vector<Value>& a)->Value{
        try{return Value(unicode_case::convert(utf8_text(a[0]),false));}catch(const std::invalid_argument& e){throw utf8_error(e.what());}
    });
    def("utf8_nfc",1,[utf8_text,utf8_error](Interpreter&,const std::vector<Value>& a)->Value{
        try{return Value(unicode_normalization::normalize(utf8_text(a[0]),true));}catch(const std::invalid_argument& e){throw utf8_error(e.what());}
    });
    def("utf8_nfd",1,[utf8_text,utf8_error](Interpreter&,const std::vector<Value>& a)->Value{
        try{return Value(unicode_normalization::normalize(utf8_text(a[0]),false));}catch(const std::invalid_argument& e){throw utf8_error(e.what());}
    });
    def("utf8_nfkc",1,[utf8_text,utf8_error](Interpreter&,const std::vector<Value>& a)->Value{
        try{return Value(unicode_normalization::normalize(utf8_text(a[0]),true,true));}catch(const std::invalid_argument& e){throw utf8_error(e.what());}
    });
    def("utf8_nfkd",1,[utf8_text,utf8_error](Interpreter&,const std::vector<Value>& a)->Value{
        try{return Value(unicode_normalization::normalize(utf8_text(a[0]),false,true));}catch(const std::invalid_argument& e){throw utf8_error(e.what());}
    });
    def("utf8_casefold",1,[utf8_text,utf8_error](Interpreter&,const std::vector<Value>& a)->Value{
        try{return Value(unicode_case::fold(utf8_text(a[0])));}catch(const std::invalid_argument& e){throw utf8_error(e.what());}
    });
    const auto grapheme_text=[utf8_text,utf8_error](const Value& v)->const std::string&{
        const auto& s=utf8_text(v);if(s.size()>64u*1024u*1024u)throw utf8_error("Grapheme input exceeds 64 MiB.");return s;
    };
    def("utf8_grapheme_count",1,[grapheme_text,utf8_error](Interpreter&,const std::vector<Value>& a)->Value{
        const auto& s=grapheme_text(a[0]);
        try{return Value(static_cast<double>(graphics::grapheme::count(s)));}catch(const std::runtime_error& e){throw utf8_error(e.what());}
    });
    def("utf8_grapheme_slice",3,[grapheme_text,utf8_error](Interpreter&,const std::vector<Value>& a)->Value{
        const auto& s=grapheme_text(a[0]);
        const auto index=[&](const Value& v){
            if(!v.is_number()||!std::isfinite(v.as_number())||v.as_number()<0||
               v.as_number()>9007199254740991.0||std::trunc(v.as_number())!=v.as_number())
                throw utf8_error("Grapheme indices must be nonnegative safe integers.");
            // Byte length bounds the number of clusters and also makes
            // narrowing safe on systems with 32-bit size_t.
            return static_cast<std::size_t>(std::min(v.as_number(),static_cast<double>(s.size())));
        };
        const auto first=index(a[1]),last=index(a[2]);
        try{return Value(std::string(graphics::grapheme::slice(s,first,last)));}
        catch(const std::runtime_error& e){throw utf8_error(e.what());}
    });
    def_active("utf8_graphemes",1,[grapheme_text,utf8_error](Interpreter&,const std::vector<Value>& a)->Value{
        const auto& s=grapheme_text(a[0]);
        try{const auto offsets=graphics::grapheme::bounded_boundaries(s,builtin::max_bulk_array_elements);
            auto result=std::make_shared<std::vector<Value>>();result->reserve(offsets.size()-1);
            for(std::size_t i=1;i<offsets.size();++i)result->emplace_back(s.substr(offsets[i-1],offsets[i]-offsets[i-1]));
            return Value(result);
        }catch(const std::runtime_error& e){throw utf8_error(e.what());}
    });
    def("utf8_grapheme_reverse",1,[grapheme_text,utf8_error](Interpreter&,const std::vector<Value>& a)->Value{
        const auto& s=grapheme_text(a[0]);
        try{const auto offsets=graphics::grapheme::bounded_boundaries(s,builtin::max_bulk_array_elements);
            std::string result;result.reserve(s.size());
            for(std::size_t i=offsets.size()-1;i>0;--i)result.append(s,offsets[i-1],offsets[i]-offsets[i-1]);
            return Value(std::move(result));
        }catch(const std::runtime_error& e){throw utf8_error(e.what());}
    });
    def("char_code", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (!args[0].is_string()) throw RuntimeError(Token{TokenType::Identifier, "char_code", 0, 0}, "char_code() expects a string.");
        const std::string& s = args[0].as_string();
        if (s.empty()) return Value(0.0);
        return Value(static_cast<double>(static_cast<unsigned char>(s[0])));
    });

    def("char", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        const auto code=args[0].is_number()?truncate_i64(args[0].as_number()):std::nullopt;
        if(!code||*code<0||*code>255)
            throw RuntimeError(Token{TokenType::Identifier,"char",0,0},"char() expects a byte code 0..255.");
        return Value(std::string(1,static_cast<char>(static_cast<unsigned char>(*code))));
    });

    def_active("sort_arr", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        return builtin::array_sort(args[0]);
    });

    // File I/O
    def("read_file", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (!args[0].is_string()) throw RuntimeError(Token{TokenType::Identifier, "read_file", 0, 0}, "read_file() expects path string.");
        const auto& path = args[0].as_string();
        std::ifstream f(path, std::ios::binary);
        if (!f.is_open()) return Value();
        auto data = text::read_all(f, path);
        return data ? Value(std::move(*data)) : Value();
    });
    def_active("read_file_bounded",2,[](Interpreter&,const std::vector<Value>& args)->Value{
        const auto limit=args[1].is_number()?truncate_i64(args[1].as_number()):std::nullopt;
        if(!args[0].is_string()||!limit||*limit<0||*limit>64*1024*1024||static_cast<double>(*limit)!=args[1].as_number())
            throw RuntimeError(Token{TokenType::Identifier,"read_file_bounded",0,0},"read_file_bounded expects path and integer byte limit 0..67108864.");
        auto data=platform::fs_read_bounded(args[0].as_string(),static_cast<std::size_t>(*limit));return data?Value(std::move(*data)):Value();
    });
    def("read_asset", 3, [](Interpreter&, const std::vector<Value>& args) -> Value {
        const auto limit=args[2].is_number()?truncate_i64(args[2].as_number()):std::nullopt;
        if(!args[0].is_string()||!args[1].is_string()||!limit||*limit<0||
           *limit>16*1024*1024||static_cast<double>(*limit)!=args[2].as_number())
            throw RuntimeError(Token{TokenType::Identifier,"read_asset",0,0},
                               "read_asset() expects root, relative name, and integer byte limit 0..16777216.");
        auto data=platform::fs_read_asset(args[0].as_string(),args[1].as_string(),static_cast<size_t>(*limit));
        return data?Value(std::move(*data)):Value();
    });
    def("write_file", 2, [](Interpreter& interp, const std::vector<Value>& args) -> Value {
        if (interp.sandbox().enabled && !interp.sandbox().allow_fs_write) {
            throw RuntimeError(Token{TokenType::Identifier, "write_file", 0, 0},
                               "Security violation: write_file() is blocked by sandbox policy.");
        }
        if (!args[0].is_string() || !args[1].is_string()) {
            throw RuntimeError(Token{TokenType::Identifier, "write_file", 0, 0}, "write_file() expects path and content strings.");
        }
        std::ofstream f(args[0].as_string(), std::ios::binary);
        if (!f.is_open()) return Value(false);
        f << args[1].as_string();
        f.close();
        return Value(!f.fail());
    });
    def_active("write_file_atomic",2,[](Interpreter& interp,const std::vector<Value>& args)->Value{
        if(interp.sandbox().enabled&&!interp.sandbox().allow_fs_write)
            throw RuntimeError(Token{TokenType::Identifier,"write_file_atomic",0,0},"Atomic file write blocked by sandbox policy.");
        if(!args[0].is_string()||!args[1].is_string())
            throw RuntimeError(Token{TokenType::Identifier,"write_file_atomic",0,0},"write_file_atomic expects path and byte strings.");
        return Value(platform::fs_write_atomic(args[0].as_string(),args[1].as_string()));
    });
    def("file_exists", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (!args[0].is_string()) return Value(false);
        return Value(std::filesystem::exists(args[0].as_string()));
    });

    // System & Execution
    def_active("sleep", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        const auto ms=args[0].is_number()?truncate_i64(args[0].as_number()):std::nullopt;
        if(!ms||*ms<0||*ms>86400000)
            throw RuntimeError(Token{TokenType::Identifier,"sleep",0,0},"sleep() expects 0..86400000 milliseconds.");
        {AstNativeWait wait;std::this_thread::sleep_for(std::chrono::milliseconds(*ms));}
        return Value();
    });
    auto env_fn = [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (args.empty() || !args[0].is_string()) return Value();
        auto val = platform::get_env_var(args[0].as_string());
        if (!val) {
            if (args.size() > 1) return args[1];
            return Value();
        }
        return Value(*val);
    };
    def("env", -1, env_fn);
    def("get_env", -1, env_fn);

    def("set_env", 2, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (!args[0].is_string() || !args[1].is_string()) return Value(false);
        return Value(platform::set_env_var(args[0].as_string(), args[1].as_string(), true));
    });
    def("native_set_env", 2, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (!args[0].is_string() || !args[1].is_string()) return Value(false);
        return Value(platform::set_env_var(args[0].as_string(), args[1].as_string(), true));
    });

    def("unset_env", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (!args[0].is_string()) return Value(false);
        return Value(platform::unset_env_var(args[0].as_string()));
    });
    def("native_unset_env", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (!args[0].is_string()) return Value(false);
        return Value(platform::unset_env_var(args[0].as_string()));
    });

    def("has_env", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (!args[0].is_string()) return Value(false);
        return Value(platform::has_env_var(args[0].as_string()));
    });
    def("native_has_env", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (!args[0].is_string()) return Value(false);
        return Value(platform::has_env_var(args[0].as_string()));
    });

    def("all_env", 0, [](Interpreter&, const std::vector<Value>&) -> Value {
        auto all = platform::get_all_env_vars();
        auto map_ptr = std::make_shared<std::unordered_map<std::string, Value>>();
        for (const auto& [k, v] : all) {
            (*map_ptr)[k] = Value(v);
        }
        return Value(map_ptr);
    });

    auto load_env_fn = [](Interpreter& interp, const std::vector<Value>& args) -> Value {
        std::string path = ".env";
        bool overwrite = true;
        if (!args.empty() && args[0].is_string()) {
            path = args[0].as_string();
        } else if (interp.has_source_dir()) {
            auto found = platform::find_env_file(interp.current_source_dir());
            if (found) path = *found;
        } else {
            auto found = platform::find_env_file(std::filesystem::current_path().string());
            if (found) path = *found;
        }
        if (args.size() > 1 && args[1].is_bool()) {
            overwrite = args[1].as_bool();
        }
        auto loaded = platform::load_env_file(path, overwrite);
        auto map_ptr = std::make_shared<std::unordered_map<std::string, Value>>();
        for (const auto& [k, v] : loaded) {
            (*map_ptr)[k] = Value(v);
        }
        return Value(map_ptr);
    };
    def("load_env", -1, load_env_fn);
    def("native_load_env", -1, load_env_fn);

    auto parse_env_fn = [](Interpreter&, const std::vector<Value>& args) -> Value {
        auto map_ptr = std::make_shared<std::unordered_map<std::string, Value>>();
        if (!args[0].is_string()) return Value(map_ptr);
        auto parsed = platform::parse_env_string(args[0].as_string(), platform::get_all_env_vars());
        for (const auto& [k, v] : parsed) {
            (*map_ptr)[k] = Value(v);
        }
        return Value(map_ptr);
    };
    def("parse_env", 1, parse_env_fn);
    def("native_parse_env", 1, parse_env_fn);

    def_active("format_env", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if(!args[0].is_map()||!args[0].as_map())return Value(std::string(""));
        Value snapshot(std::make_shared<std::unordered_map<std::string,Value>>());
        gc::ScopedRoot snapshot_root(snapshot);const auto source=args[0].as_map();
        {
            std::lock_guard lock(concurrency::ContainerLock::get_mutex(source.get()));
            *snapshot.as_map()=*source;
        }
        // Stringification can walk nested or self-referential containers;
        // keep the snapshot rooted and release the source lock first.
        std::unordered_map<std::string, std::string> str_map;
        for (const auto& [k, v] : *snapshot.as_map()) {
            str_map[k] = v.to_string();
        }
        return Value(platform::format_env_string(str_map));
    });
    def("exec", 1, [](Interpreter& interp, const std::vector<Value>& args) -> Value {
        if (interp.sandbox().enabled && !interp.sandbox().allow_shell) {
            throw RuntimeError(Token{TokenType::Identifier, "exec", 0, 0},
                               "Security violation: exec() is blocked by sandbox policy.");
        }
        if (!args[0].is_string()) throw RuntimeError(Token{TokenType::Identifier, "exec", 0, 0}, "exec() expects shell command string.");
        std::string cmd = args[0].as_string();
        std::array<char, 256> buffer;
        std::string result;
#if defined(_WIN32) || defined(_WIN64)
        FILE* pipe = _popen(cmd.c_str(), "r");
#else
        FILE* pipe = popen(cmd.c_str(), "r");
#endif
        if (!pipe) return Value();
        while (fgets(buffer.data(), buffer.size(), pipe) != nullptr) {
            result += buffer.data();
        }
#if defined(_WIN32) || defined(_WIN64)
        _pclose(pipe);
#else
        pclose(pipe);
#endif
        return Value(result);
    });

    def("input", -1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (!args.empty()) {
            std::cout << args[0].to_string();
            std::cout.flush();
        }
        std::string line;
        if (std::getline(std::cin, line)) {
            return Value(line);
        }
        return Value("");
    });

    def("print_err", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        std::cerr << args[0].to_string() << "\n";
        return Value();
    });

    // JSON Serialization
    def_active("to_json", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        try { return Value(json::encode(args[0])); }
        catch(const std::runtime_error& e) {
            throw RuntimeError(Token{TokenType::Identifier,"to_json",0,0}, e.what());
        }
    });
    def_active("parse_json", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (!args[0].is_string()) throw RuntimeError(Token{TokenType::Identifier, "parse_json", 0, 0}, "parse_json() expects JSON string.");
        try { return json::decode(args[0].as_string()); }
        catch(const std::runtime_error& e) {
            throw RuntimeError(Token{TokenType::Identifier,"parse_json",0,0}, e.what());
        }
    });

    // CSV data interchange: active roots and bounded, byte-preserving records.
    def_active("to_csv", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        try { return Value(csv::encode(args[0])); }
        catch(const std::runtime_error& e) {
            throw RuntimeError(Token{TokenType::Identifier,"to_csv",0,0},e.what());
        }
    });
    def_active("parse_csv", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if(!args[0].is_string())throw RuntimeError(Token{TokenType::Identifier,"parse_csv",0,0},"parse_csv() expects a string.");
        try { return csv::decode(args[0].as_string()); }
        catch(const std::runtime_error& e) {
            throw RuntimeError(Token{TokenType::Identifier,"parse_csv",0,0},e.what());
        }
    });

    // Sequence slicing shares the same checked bounds, truncation, locks,
    // and semantics as the array/string slice expression.
    def_active("slice", 3, [](Interpreter&, const std::vector<Value>& args) -> Value {
        try { return collection_slice(args[0],args[1],args[2],true,true); }
        catch(const std::runtime_error& e) {
            throw RuntimeError(Token{TokenType::Identifier,"slice",0,0},e.what());
        }
    });

    // Regular Expressions
    def("regex_match", 2, [](Interpreter&, const std::vector<Value>& args) -> Value {
        try {
            return Value(regexp::search(args[0].as_string(),args[1].as_string()));
        } catch (...) {
            return Value(false);
        }
    });

    def("regex_replace", 3, [](Interpreter&, const std::vector<Value>& args) -> Value {
        try {
            return Value(regexp::replace(args[0].as_string(),args[1].as_string(),args[2].as_string()));
        } catch (...) {
            return args[0];
        }
    });

    // Encoding & Hashing
    def("hash", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        const std::string& s = args[0].as_string();
        uint64_t h = 14695981039346656037ULL;
        for (unsigned char c : s) {
            h ^= c;
            h *= 1099511628211ULL;
        }
        std::stringstream ss;
        ss << std::hex << h;
        return Value(ss.str());
    });

    // Byte encodings use strict, bounded, binary-safe shared codecs.
    const auto define_byte_codec=[&](const char* name,std::string(*codec)(std::string_view)){
        def(name,1,[name,codec](Interpreter&,const std::vector<Value>& args)->Value{
            if(!args[0].is_string())
                throw RuntimeError(Token{TokenType::Identifier,name,0,0},std::string(name)+"() expects a string.");
            try{return Value(codec(args[0].as_string()));}
            catch(const std::runtime_error& e){throw RuntimeError(Token{TokenType::Identifier,name,0,0},e.what());}
        });
    };
    define_byte_codec("base64_encode",encoding::base64_encode);
    define_byte_codec("base64_decode",encoding::base64_decode);
    define_byte_codec("hex_encode",encoding::hex_encode);
    define_byte_codec("hex_decode",encoding::hex_decode);

    // Networking HTTP & Request
    def("http_request", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        platform::HttpRequest req;
        if (args[0].is_string()) {
            req.url = args[0].to_string();
        } else if (args[0].is_map()) {
            auto m = args[0].as_map();
            if (m->count("url")) req.url = (*m)["url"].to_string();
            if (m->count("method")) req.method = (*m)["method"].to_string();
            if (m->count("body")) req.body = (*m)["body"].to_string();
            if (m->count("timeout")) req.timeout_ms = static_cast<int>((*m)["timeout"].as_number());
            if (m->count("headers") && (*m)["headers"].is_map()) {
                for (const auto& [hk, hv] : *(*m)["headers"].as_map()) {
                    req.headers[hk] = hv.to_string();
                }
            }
        }
        auto resp = platform::http_request(req);
        auto res_map = std::make_shared<std::unordered_map<std::string, Value>>();
        (*res_map)["status"] = Value(static_cast<double>(resp.status));
        (*res_map)["status_text"] = Value(resp.status_text);
        (*res_map)["body"] = Value(resp.body);
        (*res_map)["ok"] = Value(resp.ok);
        (*res_map)["error"] = Value(resp.error);

        auto headers_map = std::make_shared<std::unordered_map<std::string, Value>>();
        for (const auto& [hk, hv] : resp.headers) {
            (*headers_map)[hk] = Value(hv);
        }
        (*res_map)["headers"] = Value(headers_map);
        return Value(res_map);
    });

    def("http_get", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        platform::HttpRequest req;
        req.url = args[0].to_string();
        auto resp = platform::http_request(req);
        return Value(resp.body);
    });

    // Native Cryptography
    def("native_sha256", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        return Value(platform::sha256_hex(args[0].to_string()));
    });

    def("native_hmac_sha256", 2, [](Interpreter&, const std::vector<Value>& args) -> Value {
        return Value(platform::hmac_sha256_hex(args[0].to_string(), args[1].to_string()));
    });

    def("native_md5", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        return Value(platform::md5_hex(args[0].to_string()));
    });

    def("native_sha1", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        return Value(platform::sha1_hex(args[0].to_string()));
    });

    def("native_sha512", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        return Value(platform::sha512_hex(args[0].to_string()));
    });

    def("native_hmac_sha512", 2, [](Interpreter&, const std::vector<Value>& args) -> Value {
        return Value(platform::hmac_sha512_hex(args[0].to_string(), args[1].to_string()));
    });

    def("crypto_timing_safe_equal", 2, [](Interpreter&, const std::vector<Value>& args) -> Value {
        return Value(platform::constant_time_compare(args[0].to_string(), args[1].to_string()));
    });

    def("crypto_random_hex", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        size_t count = static_cast<size_t>(args[0].as_number());
        return Value(platform::crypto_random_hex(count));
    });

    def("crypto_random_bytes", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        size_t count = static_cast<size_t>(args[0].as_number());
        auto raw = platform::crypto_random_bytes(count);
        return Value(std::string(reinterpret_cast<const char*>(raw.data()), raw.size()));
    });

    def("crypto_pbkdf2", 4, [](Interpreter&, const std::vector<Value>& args) -> Value {
        std::string password = args[0].to_string();
        std::string salt = args[1].to_string();
        int iterations = static_cast<int>(args[2].as_number());
        size_t key_len = static_cast<size_t>(args[3].as_number());
        return Value(platform::pbkdf2_hmac_sha256_hex(password, salt, iterations, key_len));
    });

    def("crypto_hkdf", 4, [](Interpreter&, const std::vector<Value>& args) -> Value {
        std::string ikm = args[0].to_string();
        std::string salt = args[1].to_string();
        std::string info = args[2].to_string();
        size_t length = static_cast<size_t>(args[3].as_number());
        return Value(platform::hkdf_sha256_hex(ikm, salt, info, length));
    });

    def("crypto_aes_encrypt", 3, [](Interpreter&, const std::vector<Value>& args) -> Value {
        std::string key = args[0].to_string();
        std::string iv = args[1].to_string();
        std::string plaintext = args[2].to_string();
        return Value(platform::aes256_ctr_encrypt(key, iv, plaintext));
    });

    def("crypto_aes_decrypt", 3, [](Interpreter&, const std::vector<Value>& args) -> Value {
        std::string key = args[0].to_string();
        std::string iv = args[1].to_string();
        std::string ciphertext = args[2].to_string();
        return Value(platform::aes256_ctr_decrypt(key, iv, ciphertext));
    });

    def("crypto_aes_gcm_encrypt", -1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (args.size() < 2) return Value();
        std::string key = args[0].to_string();
        std::string plaintext = args[1].to_string();
        std::string aad = (args.size() > 2) ? args[2].to_string() : "";
        auto gcm = platform::aes256_gcm_encrypt(key, plaintext, aad);
        auto map = std::make_shared<std::unordered_map<std::string, Value>>();
        (*map)["success"] = Value(gcm.success);
        (*map)["iv"] = Value(gcm.iv_hex);
        (*map)["ciphertext"] = Value(gcm.ciphertext_hex);
        (*map)["tag"] = Value(gcm.tag_hex);
        return Value(map);
    });

    def("crypto_aes_gcm_decrypt", -1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (args.size() < 4) return Value();
        std::string key = args[0].to_string();
        std::string iv = args[1].to_string();
        std::string ciphertext = args[2].to_string();
        std::string tag = args[3].to_string();
        std::string aad = (args.size() > 4) ? args[4].to_string() : "";
        auto dec = platform::aes256_gcm_decrypt(key, iv, ciphertext, tag, aad);
        if (!dec.success) {
            return Value();
        }
        return Value(dec.plaintext);
    });

    // WebSocket RFC 6455 Builtins
    def("ws_accept_key", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        return Value(platform::websocket_accept_key(args[0].to_string()));
    });

    def("ws_create_frame", 2, [](Interpreter&, const std::vector<Value>& args) -> Value {
        int opcode = static_cast<int>(args[0].as_number());
        std::string payload = args[1].to_string();
        return Value(platform::websocket_create_frame(opcode, payload));
    });

    def("ws_parse_frame", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        std::string buf = args[0].to_string();
        auto frame = platform::websocket_parse_frame(buf);
        auto map = std::make_shared<std::unordered_map<std::string, Value>>();
        (*map)["valid"] = Value(frame.valid);
        (*map)["need_more"] = Value(frame.need_more);
        (*map)["fin"] = Value(frame.fin);
        (*map)["opcode"] = Value(static_cast<double>(frame.opcode));
        (*map)["payload"] = Value(frame.payload);
        (*map)["consumed"] = Value(static_cast<double>(frame.consumed));
        return Value(map);
    });

    // Native Sockets & Networking Builtins
    // All socket operations are tracked through ResourceTable for safe lifecycle management.
    const auto net_int=[](const Value& v,const char* label,int lo,int hi){
        if(!v.is_number()||!std::isfinite(v.as_number())||std::trunc(v.as_number())!=v.as_number()
           ||v.as_number()<lo||v.as_number()>hi)
            throw RuntimeError(Token{TokenType::Identifier,"network",0,0},std::string(label)+" expects an integer in range.");
        return static_cast<int>(v.as_number());
    };
    def("net_tcp_connect", 3, [net_int](Interpreter&, const std::vector<Value>& args) -> Value {
        std::string host = args[0].to_string();
        int port = net_int(args[1],"TCP remote port",1,65535);
        int timeout_ms = net_int(args[2],"TCP connect timeout",0,std::numeric_limits<int>::max());
        int fd = platform::tcp_connect(host, port, timeout_ms);
        if (fd >= 0) {
            ResourceTable::instance().register_resource(fd, "tcp://" + host + ":" + std::to_string(port),
                [](int f) { platform::tcp_close(f); });
        }
        return Value(static_cast<double>(fd));
    });

    def("net_tcp_listen", 2, [net_int](Interpreter&, const std::vector<Value>& args) -> Value {
        if(!args[0].is_string())throw RuntimeError(Token{TokenType::Identifier,"net_tcp_listen",0,0},"TCP listen host must be a string.");
        std::string host = args[0].as_string();
        int port = net_int(args[1],"TCP listen port",0,65535);
        int fd = platform::tcp_listen(host, port);
        if (fd >= 0) {
            ResourceTable::instance().register_resource(fd, "tcp-listen://" + host + ":" + std::to_string(port),
                [](int f) { platform::tcp_close(f); });
        }
        return Value(static_cast<double>(fd));
    });

    def("net_tcp_local_port", 1, [net_int](Interpreter&, const std::vector<Value>& args) -> Value {
        const int fd=net_int(args[0],"TCP handle",-1,std::numeric_limits<int>::max());
        auto block=ResourceTable::instance().get(fd);
        // The public query is limited to live TCP resources created by Raven.
        if(!block||!block->descriptor_name().starts_with("tcp"))return Value(-1);
        try {
            ResourceLease lease(block);
            return Value(platform::tcp_local_port(lease.native_fd()));
        } catch(const std::runtime_error&){
            return Value(-1); // closed concurrently
        }
    });

    def("net_tcp_accept", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        int server_fd = static_cast<int>(args[0].as_number());
        int client_fd = platform::tcp_accept(server_fd);
        if (client_fd >= 0) {
            ResourceTable::instance().register_resource(client_fd, "tcp-accepted",
                [](int f) { platform::tcp_close(f); });
        }
        return Value(static_cast<double>(client_fd));
    });

    def("net_tcp_send", 2, [](Interpreter&, const std::vector<Value>& args) -> Value {
        int fd = static_cast<int>(args[0].as_number());
        std::string data = args[1].to_string();
        int sent = platform::tcp_send(fd, data);
        return Value(static_cast<double>(sent));
    });

    def("net_tcp_recv", 2, [](Interpreter&, const std::vector<Value>& args) -> Value {
        int fd = static_cast<int>(args[0].as_number());
        size_t max_bytes = static_cast<size_t>(args[1].as_number());
        std::string data = platform::tcp_recv(fd, max_bytes);
        return Value(data);
    });

    def("net_tcp_poll_read", 2, [net_int](Interpreter&, const std::vector<Value>& args) -> Value {
        int fd = net_int(args[0],"TCP handle",-1,std::numeric_limits<int>::max());
        int timeout_ms = net_int(args[1],"TCP poll timeout",0,std::numeric_limits<int>::max());
        bool ready = platform::tcp_poll_read(fd, timeout_ms);
        return Value(ready);
    });

    def("net_tcp_close", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        int fd = static_cast<int>(args[0].as_number());
        // Use ResourceTable for safe close with lease draining; falls back to direct close
        if (!ResourceTable::instance().close_resource(fd)) {
            platform::tcp_close(fd);
        }
        return Value(true);
    });

    def("net_udp_bind", 2, [net_int](Interpreter&, const std::vector<Value>& args) -> Value {
        if(!args[0].is_string())throw RuntimeError(Token{TokenType::Identifier,"net_udp_bind",0,0},"UDP bind host must be a string.");
        std::string host = args[0].as_string();
        int port = net_int(args[1],"UDP bind port",0,65535);
        int fd = platform::udp_bind(host, port);
        if (fd >= 0) {
            ResourceTable::instance().register_resource(fd, "udp://" + host + ":" + std::to_string(port),
                [](int f) { platform::udp_close(f); });
        }
        return Value(static_cast<double>(fd));
    });

    def("net_udp_send_to", 4, [](Interpreter&, const std::vector<Value>& args) -> Value {
        int fd = static_cast<int>(args[0].as_number());
        std::string host = args[1].to_string();
        int port = static_cast<int>(args[2].as_number());
        std::string data = args[3].to_string();
        int sent = platform::udp_send_to(fd, host, port, data);
        return Value(static_cast<double>(sent));
    });

    def("net_udp_recv_from", 2, [](Interpreter&, const std::vector<Value>& args) -> Value {
        int fd = static_cast<int>(args[0].as_number());
        size_t max_bytes = static_cast<size_t>(args[1].as_number());
        auto pkt = platform::udp_recv_from(fd, max_bytes);
        auto m = std::make_shared<std::unordered_map<std::string, Value>>();
        (*m)["data"] = Value(pkt.data);
        (*m)["sender_ip"] = Value(pkt.sender_ip);
        (*m)["sender_port"] = Value(static_cast<double>(pkt.sender_port));
        return Value(m);
    });

    def("net_udp_close", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        int fd = static_cast<int>(args[0].as_number());
        if (!ResourceTable::instance().close_resource(fd)) {
            platform::udp_close(fd);
        }
        return Value(true);
    });

    // String manipulation additions
    const auto text_count=[](const Value& v,const char* name){
        if(!v.is_number()||!std::isfinite(v.as_number())||v.as_number()<0||v.as_number()>static_cast<double>(text::max_generated_text_bytes)||std::trunc(v.as_number())!=v.as_number())
            throw RuntimeError(Token{TokenType::Identifier,name,0,0},"Text count/width must be an integer in 0..67108864.");
        return static_cast<std::size_t>(v.as_number());
    };
    const auto repeat_text_builtin=[text_count](Interpreter&,const std::vector<Value>& args)->Value{
        try{return Value(text::repeat_text(args[0].to_string(),text_count(args[1],"str_repeat")));}
        catch(const std::length_error& err){throw RuntimeError(Token{TokenType::Identifier,"str_repeat",0,0},err.what());}
    };
    def_active("str_repeat",2,repeat_text_builtin);
    def_active("text_repeat",2,repeat_text_builtin);
    def_active("pad_left",3,[text_count](Interpreter&,const std::vector<Value>& args)->Value{
        const auto width=text_count(args[1],"pad_left");auto ch=args[2].to_string();
        return Value(text::pad_text(args[0].to_string(),width,ch.empty()?' ':ch[0],true));
    });
    def_active("pad_right",3,[text_count](Interpreter&,const std::vector<Value>& args)->Value{
        const auto width=text_count(args[1],"pad_right");auto ch=args[2].to_string();
        return Value(text::pad_text(args[0].to_string(),width,ch.empty()?' ':ch[0],false));
    });
    const auto reverse_text_builtin=[](Interpreter&,const std::vector<Value>& args)->Value{
        auto s=args[0].to_string();std::reverse(s.begin(),s.end());return Value(std::move(s));
    };
    def_active("str_reverse",1,reverse_text_builtin);
    def_active("text_reverse",1,reverse_text_builtin);
    def_active("string_to_bytes",1,[](Interpreter&,const std::vector<Value>& args)->Value{
        return builtin::string_byte_values(args[0]);
    });
    def_active("string_from_bytes",1,[](Interpreter&,const std::vector<Value>& args)->Value{
        return builtin::string_from_byte_values(args[0]);
    });
    def_active("bytes_append_byte",2,[](Interpreter&,const std::vector<Value>& args)->Value{
        const auto& v=args[1];
        if(!v.is_number()||!std::isfinite(v.as_number())||v.as_number()<0||v.as_number()>255||std::trunc(v.as_number())!=v.as_number())
            throw RuntimeError(Token{TokenType::Identifier,"bytes_append_byte",0,0},"Byte value must be an integer in 0..255.");
        const char byte=static_cast<char>(static_cast<unsigned char>(v.as_number()));
        return Value(static_cast<double>(builtin::append_string_bytes(args[0],std::string_view(&byte,1))));
    });
    def_active("bytes_append_text",2,[](Interpreter&,const std::vector<Value>& args)->Value{
        if(!args[1].is_string())throw RuntimeError(Token{TokenType::Identifier,"bytes_append_text",0,0},"bytes_append_text() expects an array and string.");
        return Value(static_cast<double>(builtin::append_string_bytes(args[0],args[1].as_string())));
    });

    def("is_digit", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        std::string s = args[0].to_string();
        if (s.empty()) return Value(false);
        return Value(static_cast<bool>(std::isdigit(static_cast<unsigned char>(s[0]))));
    });

    def("is_alpha", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        std::string s = args[0].to_string();
        if (s.empty()) return Value(false);
        return Value(static_cast<bool>(std::isalpha(static_cast<unsigned char>(s[0]))));
    });

    def("is_space", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        std::string s = args[0].to_string();
        if (s.empty()) return Value(false);
        return Value(static_cast<bool>(std::isspace(static_cast<unsigned char>(s[0]))));
    });

    def("is_upper", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        std::string s = args[0].to_string();
        if (s.empty()) return Value(false);
        return Value(static_cast<bool>(std::isupper(static_cast<unsigned char>(s[0]))));
    });

    def("is_lower", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        std::string s = args[0].to_string();
        if (s.empty()) return Value(false);
        return Value(static_cast<bool>(std::islower(static_cast<unsigned char>(s[0]))));
    });

    const auto string_view_of=[](const Value& v,std::string& scratch)->std::string_view{
        if(v.is_string())return v.as_string();
        scratch=v.to_string();return scratch;
    };
    def_active("str_count",2,[string_view_of](Interpreter&,const std::vector<Value>& args)->Value{
        std::string left,right;const auto source=string_view_of(args[0],left),needle=string_view_of(args[1],right);
        return Value(static_cast<double>(text::count_text(source,needle,false)));
    });
    def_active("text_index_from",3,[](Interpreter&,const std::vector<Value>& args)->Value{
        const auto& offset=args[2];
        if(!args[0].is_string()||!args[1].is_string()||!offset.is_number()||!std::isfinite(offset.as_number())||
           offset.as_number()<0||offset.as_number()>9007199254740991.0||std::trunc(offset.as_number())!=offset.as_number())
            throw RuntimeError(Token{TokenType::Identifier,"text_index_from",0,0},"text_index_from() expects two strings and a nonnegative integer byte offset.");
        const auto& text=args[0].as_string();
        if(offset.as_number()>static_cast<double>(text.size()))return Value(-1.0);
        const auto pos=text.find(args[1].as_string(),static_cast<std::size_t>(offset.as_number()));
        return Value(pos==std::string::npos?-1.0:static_cast<double>(pos));
    });
    def_active("text_count_occurrences",3,[string_view_of](Interpreter&,const std::vector<Value>& args)->Value{
        if(!args[2].is_bool())throw RuntimeError(Token{TokenType::Identifier,"text_count_occurrences",0,0},"Overlap flag must be boolean.");
        std::string left,right;const auto source=string_view_of(args[0],left),needle=string_view_of(args[1],right);
        return Value(static_cast<double>(text::count_text(source,needle,args[2].as_bool())));
    });
    def_active("has_prefix",2,[string_view_of](Interpreter&,const std::vector<Value>& args)->Value{
        std::string left,right;return Value(string_view_of(args[0],left).starts_with(string_view_of(args[1],right)));
    });
    def_active("has_suffix",2,[string_view_of](Interpreter&,const std::vector<Value>& args)->Value{
        std::string left,right;return Value(string_view_of(args[0],left).ends_with(string_view_of(args[1],right)));
    });
    const auto define_text_parts=[&](const char* name,auto split){
        def_active(name,1,[name,split](Interpreter&,const std::vector<Value>& args)->Value{
            if(!args[0].is_string())throw RuntimeError(Token{TokenType::Identifier,name,0,0},"Text split expects a string.");
            try{
                auto parts=split(args[0].as_string());auto result=std::make_shared<std::vector<Value>>();result->reserve(parts.size());
                for(auto& part:parts)result->emplace_back(std::move(part));return Value(result);
            }catch(const std::length_error& err){throw RuntimeError(Token{TokenType::Identifier,name,0,0},err.what());}
        });
    };
    def_active("text_title_space_bytes",1,[](Interpreter&,const std::vector<Value>& args)->Value{
        if(!args[0].is_string())throw RuntimeError(Token{TokenType::Identifier,"text_title_space_bytes",0,0},"Text title expects a string.");
        return Value(text::title_space_bytes(args[0].as_string()));
    });
    define_text_parts("text_split_words",text::split_ascii_words);
    define_text_parts("text_split_lines",text::split_universal_lines);
    def_active("text_pad_pattern",4,[text_count](Interpreter&,const std::vector<Value>& args)->Value{
        if(!args[3].is_bool())throw RuntimeError(Token{TokenType::Identifier,"text_pad_pattern",0,0},"Padding direction must be boolean.");
        try{return Value(text::pattern_pad(args[0].to_string(),text_count(args[1],"text_pad_pattern"),args[2].to_string(),args[3].as_bool()));}
        catch(const std::length_error& err){throw RuntimeError(Token{TokenType::Identifier,"text_pad_pattern",0,0},err.what());}
    });

    def("format", -1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (args.empty()) return Value(std::string(""));
        std::string tmpl = args[0].to_string();
        std::string result;
        size_t arg_idx = 1;
        size_t i = 0;
        while (i < tmpl.size()) {
            if (tmpl[i] == '{' && i + 1 < tmpl.size() && tmpl[i+1] == '}') {
                if (arg_idx < args.size()) {
                    result += args[arg_idx++].to_string();
                }
                i += 2;
            } else {
                result += tmpl[i++];
            }
        }
        return Value(result);
    });

    // Array and Collection additions
    def_active("arr_contains",2,[](Interpreter&,const std::vector<Value>& args)->Value{
        return Value(builtin::display_array_contains(args[0],args[1]));
    });
    def_active("unique",1,[](Interpreter&,const std::vector<Value>& args)->Value{
        return builtin::unique_display(args[0]);
    });
    def_active("flatten",1,[](Interpreter&,const std::vector<Value>& args)->Value{
        return builtin::flatten_one(args[0]);
    });

    def_active("arr_reverse", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        return builtin::array_reverse(args[0]);
    });

    def_active("sum",1,[](Interpreter&,const std::vector<Value>& args)->Value{
        return builtin::sum_numbers(args[0]);
    });
    def_active("arr_min",1,[](Interpreter&,const std::vector<Value>& args)->Value{
        return builtin::extreme_number(args[0],true);
    });
    def_active("arr_max",1,[](Interpreter&,const std::vector<Value>& args)->Value{
        return builtin::extreme_number(args[0],false);
    });

    def_active("count_if", 2, [](Interpreter& interp, const std::vector<Value>& args) -> Value {
        if (!args[0].is_array() || !args[1].is_callable()) return Value(0.0);
        auto fn = args[1].as_callable();
        if (fn->min_arity() > 1 || (fn->arity() >= 0 && fn->arity() < 1))
            throw RuntimeError(Token{TokenType::Identifier,"count_if",0,0},
                               "count_if() callback cannot accept 1 argument.");
        Value snapshot(std::make_shared<std::vector<Value>>(iteration_snapshot(args[0])));
        gc::ScopedRoot snapshot_root(snapshot);
        std::size_t count = 0;
        for (const auto& v : *snapshot.as_array()) {
            if (fn->call(interp,{v}).is_truthy()) ++count;
        }
        return Value(static_cast<double>(count));
    });

    def_active("map_merge", 2, [](Interpreter&, const std::vector<Value>& args) -> Value {
        return builtin::map_merge(args[0],args[1]);
    });

    def_active("map_has_key", 2, [](Interpreter&, const std::vector<Value>& args) -> Value {
        return builtin::map_contains(args[0], args[1]);
    });

    def_active("map_delete", 2, [](Interpreter&, const std::vector<Value>& args) -> Value {
        return builtin::map_delete(args[0],args[1]);
    });

    // Math additions
    def("int", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (args[0].is_string()) {
            const auto converted=parse_integer_text(args[0].as_string());
            return Value(converted?static_cast<double>(*converted):0.0);
        }
        if(!args[0].is_number())
            throw RuntimeError(Token{TokenType::Identifier,"int",0,0},"int() expects a number or string.");
        const auto converted=truncate_i64(args[0].as_number());
        if(!converted)
            throw RuntimeError(Token{TokenType::Identifier,"int",0,0},"int() expects a finite signed 64-bit value.");
        return Value(static_cast<double>(*converted));
    });

    def("float", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        return convert_number(args[0]);
    });

    def("bool", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        if (args[0].is_string()) {
            std::string s = args[0].as_string();
            std::string lower_s = s;
            for (char& c : lower_s) c = std::tolower(static_cast<unsigned char>(c));
            if (lower_s == "true" || lower_s == "1" || lower_s == "yes") return Value(true);
            if (lower_s == "false" || lower_s == "0" || lower_s == "no" || lower_s == "") return Value(false);
        }
        return Value(args[0].is_truthy());
    });

    const auto array_fn=[](Interpreter&,const std::vector<Value>& args)->Value{
        if(args[0].is_array())return args[0];
        Value result(std::make_shared<std::vector<Value>>());gc::ScopedRoot result_root(result);
        const auto out=result.as_array();
        if(args[0].is_string()){
            const auto& text=args[0].as_string();out->reserve(text.size());
            for(char c:text)out->emplace_back(std::string(1,c));
        }else if(args[0].is_map()&&args[0].as_map()){
            std::vector<std::pair<std::string,Value>> snapshot;
            {
                const auto map=args[0].as_map();std::lock_guard lock(concurrency::ContainerLock::get_mutex(map.get()));
                snapshot.reserve(map->size());for(const auto& [key,value]:*map)snapshot.emplace_back(key,value);
            }
            gc::ScopedRoots roots;for(const auto& entry:snapshot)roots.add(entry.second);
            out->reserve(snapshot.size());
            for(const auto& [key,value]:snapshot)out->emplace_back(std::make_shared<std::vector<Value>>(std::initializer_list<Value>{Value(key),value}));
        }else out->push_back(args[0]);
        return result;
    };
    def_active("array",1,array_fn);def_active("list",1,array_fn);
    def_active("dict",1,[](Interpreter&,const std::vector<Value>& args)->Value{
        if(args[0].is_map())return args[0];
        Value result(std::make_shared<std::unordered_map<std::string,Value>>());gc::ScopedRoot result_root(result);
        const auto out=result.as_map();
        if(args[0].is_array()&&args[0].as_array()){
            auto entries=std::make_shared<std::vector<Value>>();
            {
                const auto input=args[0].as_array();std::lock_guard lock(concurrency::ContainerLock::get_mutex(input.get()));
                *entries=*input;
            }
            Value snapshot(entries);gc::ScopedRoot snapshot_root(snapshot);
            for(const auto& item:*entries){
                if(!item.is_array()||!item.as_array())continue;
                Value key,value;
                {
                    const auto pair=item.as_array();std::lock_guard lock(concurrency::ContainerLock::get_mutex(pair.get()));
                    if(pair->size()<2)continue;
                    key=(*pair)[0];value=(*pair)[1];
                }
                gc::ScopedRoots pair_roots;pair_roots.add(key);pair_roots.add(value);
                // Structural display can traverse/lock other containers.
                out->insert_or_assign(key.to_string(),value);
            }
        }
        return result;
    });

    def("clamp", 3, [](Interpreter&, const std::vector<Value>& args) -> Value {
        double v = args[0].as_number();
        double lo = args[1].as_number();
        double hi = args[2].as_number();
        return Value(std::max(lo, std::min(hi, v)));
    });

    const auto math_i64=[](const Value& value,const char* operation){
        if(value.is_number()){
            const auto converted=truncate_i64(value.as_number());
            if(converted)return *converted;
        }
        throw RuntimeError(Token{TokenType::Identifier,operation,0,0},
            std::string(operation)+"() expects finite signed 64-bit numbers.");
    };
    def("gcd", 2, [math_i64](Interpreter&, const std::vector<Value>& args) -> Value {
        const auto a=math_i64(args[0],"gcd"),b=math_i64(args[1],"gcd");
        return Value(static_cast<double>(gcd_i64(a,b)));
    });

    def("lcm", 2, [math_i64](Interpreter&, const std::vector<Value>& args) -> Value {
        const auto a=math_i64(args[0],"lcm"),b=math_i64(args[1],"lcm");
        const auto result=lcm_i64(a,b);
        if(!result)throw RuntimeError(Token{TokenType::Identifier,"lcm",0,0},
            "lcm() result exceeds the supported integer magnitude (2^63).");
        return Value(static_cast<double>(*result));
    });

    // IO and File System additions
    def("read_lines", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        std::string path = args[0].to_string();
        std::ifstream file(path);
        auto lines = std::make_shared<std::vector<Value>>();
        if (!file.is_open()) return Value(lines);
        std::string line;
        while (std::getline(file, line)) {
            lines->push_back(Value(line));
        }
        return Value(lines);
    });

    def("append_file", 2, [](Interpreter& interp, const std::vector<Value>& args) -> Value {
        if (interp.sandbox().enabled && !interp.sandbox().allow_fs_write) {
            throw RuntimeError(Token{TokenType::Identifier, "append_file", 0, 0},
                               "Security violation: append_file() is blocked by sandbox policy.");
        }
        std::string path = args[0].to_string();
        std::string content = args[1].to_string();
        std::ofstream file(path, std::ios::app | std::ios::binary);
        if (!file.is_open()) return Value(false);
        file << content;
        file.close();
        return Value(!file.fail());
    });

    def("is_dir", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        std::string path = args[0].to_string();
        std::error_code ec;
        return Value(std::filesystem::is_directory(path, ec));
    });

    def("list_dir", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        std::string path = args[0].to_string();
        auto entries = std::make_shared<std::vector<Value>>();
        std::error_code ec;
        if (std::filesystem::is_directory(path, ec)) {
            for (const auto& entry : std::filesystem::directory_iterator(path, ec)) {
                entries->push_back(Value(entry.path().filename().string()));
            }
        }
        return Value(entries);
    });

    def("mkdir", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        std::string path = args[0].to_string();
        std::error_code ec;
        return Value(std::filesystem::create_directories(path, ec));
    });

    def("remove_file", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        std::string path = args[0].to_string();
        std::error_code ec;
        return Value(std::filesystem::remove(path, ec));
    });

    def("get_cwd", 0, [](Interpreter&, const std::vector<Value>&) -> Value {
        std::error_code ec;
        return Value(std::filesystem::current_path(ec).string());
    });

    def("panic", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        throw RuntimeError(Token{TokenType::Identifier, "panic", 0, 0}, "panic: " + args[0].to_string());
    });

    // Native Concurrency: CSP Channels & Thread Spawning
    def_active("chan_create", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        const auto max_capacity=static_cast<std::int64_t>(std::min<std::uint64_t>(
            static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max()),max_channel_handle));
        const auto cap=static_cast<std::size_t>(channel_integer(args[0],0,max_capacity,"chan_create"));
        int64_t id = ChannelManager::instance().create_channel(cap);
        return Value(static_cast<double>(id));
    });

    def_active("chan_send", 2, [](Interpreter&, const std::vector<Value>& args) -> Value {
        int64_t id = channel_integer(args[0],1,max_channel_handle,"chan_send");
        auto ch = ChannelManager::instance().get_channel(id);
        if (!ch) {
            throw RuntimeError(Token{TokenType::Identifier, "chan_send", 0, 0}, "Invalid channel ID.");
        }
        std::unique_lock<std::mutex> lk(ch->mtx);
        if (ch->closed) {
            throw RuntimeError(Token{TokenType::Identifier, "chan_send", 0, 0}, "Cannot send on closed channel.");
        }
        if (ch->capacity > 0) {
            wait_channel(ch->cv_send,lk,[&](){return ch->closed||ch->queue.size()<ch->capacity;});
            if (ch->closed) {
                throw RuntimeError(Token{TokenType::Identifier, "chan_send", 0, 0}, "Cannot send on closed channel.");
            }
        }
        ch->queue.push_back(args[1]);
        ch->cv_recv.notify_one();
        return Value(true);
    });

    def_active("chan_recv", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        int64_t id = channel_integer(args[0],1,max_channel_handle,"chan_recv");
        auto ch = ChannelManager::instance().get_channel(id);
        if (!ch) {
            throw RuntimeError(Token{TokenType::Identifier, "chan_recv", 0, 0}, "Invalid channel ID.");
        }
        std::unique_lock<std::mutex> lk(ch->mtx);
        wait_channel(ch->cv_recv,lk,[&](){return !ch->queue.empty()||ch->closed;});
        if (ch->queue.empty() && ch->closed) {
            return Value();
        }
        Value val = ch->queue.front();
        ch->queue.pop_front();
        if (ch->capacity > 0) {
            ch->cv_send.notify_one();
        }
        return val;
    });

    def_active("chan_recv_timeout", 2, [](Interpreter&, const std::vector<Value>& args) -> Value {
        int64_t id = channel_integer(args[0],1,max_channel_handle,"chan_recv_timeout");
        int64_t timeout_ms = channel_integer(args[1],0,max_channel_timeout_ms,"chan_recv_timeout");
        auto ch = ChannelManager::instance().get_channel(id);
        if (!ch) {
            throw RuntimeError(Token{TokenType::Identifier, "chan_recv_timeout", 0, 0}, "Invalid channel ID.");
        }
        std::unique_lock<std::mutex> lk(ch->mtx);
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::milliseconds(timeout_ms);
        const bool ok=wait_channel(ch->cv_recv,lk,[&](){return !ch->queue.empty()||ch->closed;},deadline);
        if (!ok || (ch->queue.empty() && ch->closed)) {
            return Value();
        }
        Value val = ch->queue.front();
        ch->queue.pop_front();
        if (ch->capacity > 0) {
            ch->cv_send.notify_one();
        }
        return val;
    });

    def_active("chan_close", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        int64_t id = channel_integer(args[0],1,max_channel_handle,"chan_close");
        return Value(ChannelManager::instance().close_channel(id));
    });

    def_active("chan_len", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        int64_t id = channel_integer(args[0],1,max_channel_handle,"chan_len");
        auto ch = ChannelManager::instance().get_channel(id);
        if (!ch) return Value(0.0);
        std::lock_guard<std::mutex> lk(ch->mtx);
        return Value(static_cast<double>(ch->queue.size()));
    });

    def_active("chan_release",1,[](Interpreter&,const std::vector<Value>& args)->Value{
        return Value(ChannelManager::instance().release_channel(channel_integer(args[0],1,max_channel_handle,"chan_release")));
    });

    def_active("spawn", 1, [](Interpreter& interp, const std::vector<Value>& args) -> Value {
        if (!args[0].is_callable()) {
            throw RuntimeError(Token{TokenType::Identifier, "spawn", 0, 0}, "spawn() expects a callable function.");
        }
        if(std::dynamic_pointer_cast<BytecodeFunction>(args[0].as_callable()))
            throw RuntimeError(Token{TokenType::Identifier,"spawn",0,0},
                "Spawning a Corvus function across threads requires a separate owned VM; use the interpreter.");
        auto task=std::make_shared<TaskRoots>(args[0]);
        auto globals = interp.globals_;
        auto lifetime = interp.global_lifetime_;
        auto bundle = interp.source_bundle_;
        SpawnRegistry::instance().launch([task, globals, lifetime, bundle]() {
            AstMutatorScope mutator;
            try {
                Interpreter thread_interp(globals, std::cout,lifetime);
                thread_interp.set_source_bundle(bundle);
                task->callable.as_callable()->call(thread_interp,task->arguments);
            } catch (const RuntimeError& e) {
                std::cerr << "[spawn] Uncaught error in spawned thread: " << e.what() << std::endl;
            } catch (const std::exception& e) {
                std::cerr << "[spawn] Uncaught exception in spawned thread: " << e.what() << std::endl;
            } catch (...) {
                std::cerr << "[spawn] Unknown exception in spawned thread" << std::endl;
            }
        });
        return Value(true);
    });

    // GC Builtins
    def_active("gc_auto",2,[](Interpreter&,const std::vector<Value>& args)->Value{
        if(!args[0].is_bool()||!args[1].is_number()||!std::isfinite(args[1].as_number())||
           std::trunc(args[1].as_number())!=args[1].as_number()||args[1].as_number()<64||args[1].as_number()>1000000)
            throw RuntimeError(Token{TokenType::Identifier,"gc_auto",0,0},"gc_auto expects bool and threshold 64..1000000.");
        return Value(gc::GCRegistry::instance().configure_automatic(args[0].as_bool(),static_cast<std::size_t>(args[1].as_number())));
    });
    def("gc_collect", 0, [](Interpreter&, const std::vector<Value>&) -> Value {
        size_t broken = gc::GCRegistry::instance().collect();
        return Value(static_cast<double>(broken));
    });

    def("gc_stats", 0, [](Interpreter&, const std::vector<Value>&) -> Value {
        auto stats = gc::GCRegistry::instance().stats();
        auto m = std::make_shared<std::unordered_map<std::string, Value>>();
        (*m)["total_collections"] = Value(static_cast<double>(stats.total_collections));
        (*m)["cycles_broken"]     = Value(static_cast<double>(stats.cycles_broken));
        (*m)["objects_freed"]     = Value(static_cast<double>(stats.objects_freed));
        (*m)["roots_traced"]      = Value(static_cast<double>(stats.roots_traced));
        (*m)["tracked_lexical_cells"]=Value(static_cast<double>(gc::GCRegistry::instance().tracked_lexical_cells()));
        (*m)["tracked_lexical_functions"]=Value(static_cast<double>(gc::GCRegistry::instance().tracked_lexical_functions()));
        const auto automatic=gc::GCRegistry::instance().automatic_stats();
        (*m)["auto_enabled"]=Value(automatic.enabled);(*m)["auto_threshold"]=Value(static_cast<double>(automatic.threshold));
        (*m)["auto_pending"]=Value(automatic.pending);
        return Value(m);
    });

    // Foreign Function Interface (FFI) Native Builtins
    def("ffi_open", 1, [](Interpreter& interp, const std::vector<Value>& args) -> Value {
        if (interp.sandbox().enabled && !interp.sandbox().allow_ffi) {
            throw RuntimeError(Token{TokenType::Identifier, "ffi_open", 0, 0},
                               "Security violation: FFI dynamic library loading is blocked by sandbox policy.");
        }
        std::string path;
        if (!args[0].is_nil()) {
            path = args[0].to_string();
        }
        void* handle = nullptr;
#if defined(_WIN32) || defined(_WIN64)
        if (path.empty()) {
            handle = reinterpret_cast<void*>(GetModuleHandle(NULL));
        } else {
            handle = reinterpret_cast<void*>(LoadLibraryA(path.c_str()));
        }
        if (!handle) {
            throw RuntimeError(Token{TokenType::Identifier, "ffi_open", 0, 0},
                               "ffi_open failed: could not load module '" + path + "'");
        }
#else
        if (path.empty()) {
            handle = dlopen(nullptr, RTLD_LAZY | RTLD_GLOBAL);
        } else {
            handle = dlopen(path.c_str(), RTLD_LAZY);
        }
        if (!handle) {
            const char* err = dlerror();
            throw RuntimeError(Token{TokenType::Identifier, "ffi_open", 0, 0},
                               "ffi_open failed: " + std::string(err ? err : "unknown error"));
        }
#endif
        auto library = std::shared_ptr<void>(handle, [borrowed = path.empty()](void* module) {
#if defined(_WIN32) || defined(_WIN64)
            // GetModuleHandle returns a borrowed handle, not a LoadLibrary reference.
            if (!borrowed) FreeLibrary(reinterpret_cast<HMODULE>(module));
#else
            (void)borrowed;
            dlclose(module);
#endif
        });
        std::lock_guard<std::mutex> lk(g_ffi_mutex);
        // Raven numbers represent every integer exactly only up to 2^53.
        if (g_next_ffi_id >= (int64_t{1} << 53)) {
            throw RuntimeError(Token{TokenType::Identifier, "ffi_open", 0, 0}, "FFI handle IDs exhausted.");
        }
        int64_t id = g_next_ffi_id++;
        g_ffi_handles.emplace(id, std::move(library));
        return Value(static_cast<double>(id));
    });

    def("ffi_close", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        const auto id = ffi_checked_int(args[0], "ffi_close");
        std::shared_ptr<void> library;
        {
            std::lock_guard<std::mutex> lk(g_ffi_mutex);
            auto it = g_ffi_handles.find(id);
            if (it == g_ffi_handles.end()) return Value(false);
            library = std::move(it->second);
            g_ffi_handles.erase(it);
        }
        // Unload outside the mutex, unless an active call still owns the library.
        return Value(true);
    });

    def("ffi_call", 5, [](Interpreter& interp, const std::vector<Value>& args) -> Value {
        if (interp.sandbox().enabled && !interp.sandbox().allow_ffi) {
            throw RuntimeError(Token{TokenType::Identifier, "ffi_call", 0, 0},
                               "Security violation: FFI calls are blocked by sandbox policy.");
        }
        const auto id = ffi_checked_int(args[0], "ffi_call");
        std::string fn_name = args[1].to_string();
        std::string ret_type = args[2].to_string();
        if (!args[3].is_array() || !args[4].is_array()) {
            throw RuntimeError(Token{TokenType::Identifier, "ffi_call", 0, 0},
                               "ffi_call expects arg_types and arg_values as arrays.");
        }
        const auto& arg_types = *args[3].as_array();
        const auto& arg_vals = *args[4].as_array();

        if (arg_types.size() != arg_vals.size()) {
            throw RuntimeError(Token{TokenType::Identifier, "ffi_call", 0, 0},
                               "FFI argument type and value counts must match.");
        }
        if (ret_type != "int" && ret_type != "double" && ret_type != "number" &&
            ret_type != "string" && ret_type != "void") {
            throw RuntimeError(Token{TokenType::Identifier, "ffi_call", 0, 0},
                               "Unsupported FFI return type '" + ret_type + "'.");
        }
        for (size_t i = 0; i < arg_types.size(); ++i) {
            const auto type = arg_types[i].to_string();
            const auto& val = arg_vals[i];
            if (type == "int") {
                (void)ffi_checked_int(val, "ffi_call");
            } else if (type == "double" || type == "number") {
                if (!val.is_number()) {
                    throw RuntimeError(Token{TokenType::Identifier, "ffi_call", 0, 0}, "FFI expects a number.");
                }
            } else if (type == "string") {
                if (!val.is_string()) {
                    throw RuntimeError(Token{TokenType::Identifier, "ffi_call", 0, 0}, "FFI expects a string.");
                }
            } else {
                throw RuntimeError(Token{TokenType::Identifier, "ffi_call", 0, 0},
                                   "Unsupported FFI argument type '" + type + "'.");
            }
        }

        std::shared_ptr<void> library;
        {
            std::lock_guard<std::mutex> lk(g_ffi_mutex);
            auto it = g_ffi_handles.find(id);
            if (it == g_ffi_handles.end()) {
                throw RuntimeError(Token{TokenType::Identifier, "ffi_call", 0, 0},
                                   "Invalid FFI handle ID " + std::to_string(id));
            }
            library = it->second;
        }

#if defined(_WIN32) || defined(_WIN64)
        void* sym = reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(library.get()), fn_name.c_str()));
        if (sym == nullptr) {
            throw RuntimeError(Token{TokenType::Identifier, "ffi_call", 0, 0},
                               "GetProcAddress failed for '" + fn_name + "'");
        }
#else
        // Clear existing errors
        dlerror();
        void* sym = dlsym(library.get(), fn_name.c_str());
        const char* dlsym_err = dlerror();
        if (dlsym_err != nullptr || sym == nullptr) {
            throw RuntimeError(Token{TokenType::Identifier, "ffi_call", 0, 0},
                               "dlsym failed for '" + fn_name + "': " + (dlsym_err ? dlsym_err : "symbol not found"));
        }
#endif

        size_t argc = arg_vals.size();

        if (argc == 0) {
            if (ret_type == "int") {
                auto fn = reinterpret_cast<int64_t(*)()>(sym);
                return Value(static_cast<double>(fn()));
            } else if (ret_type == "double" || ret_type == "number") {
                auto fn = reinterpret_cast<double(*)()>(sym);
                return Value(fn());
            } else if (ret_type == "string") {
                auto fn = reinterpret_cast<const char*(*)()>(sym);
                const char* res = fn();
                return Value(res ? std::string(res) : "");
            } else if (ret_type == "void") {
                auto fn = reinterpret_cast<void(*)()>(sym);
                fn();
                return Value();
            }
        } else if (argc == 1) {
            std::string t0 = arg_types[0].to_string();
            if (t0 == "string") {
                std::string s = arg_vals[0].to_string();
                if (ret_type == "int") {
                    auto fn = reinterpret_cast<int64_t(*)(const char*)>(sym);
                    return Value(static_cast<double>(fn(s.c_str())));
                } else if (ret_type == "string") {
                    auto fn = reinterpret_cast<const char*(*)(const char*)>(sym);
                    const char* res = fn(s.c_str());
                    return Value(res ? std::string(res) : "");
                } else if (ret_type == "void") {
                    auto fn = reinterpret_cast<void(*)(const char*)>(sym);
                    fn(s.c_str());
                    return Value();
                }
            } else if (t0 == "double" || t0 == "number") {
                double num = arg_vals[0].as_number();
                if (ret_type == "double" || ret_type == "number") {
                    auto fn = reinterpret_cast<double(*)(double)>(sym);
                    return Value(fn(num));
                } else if (ret_type == "int") {
                    auto fn = reinterpret_cast<int64_t(*)(double)>(sym);
                    return Value(static_cast<double>(fn(num)));
                } else if (ret_type == "void") {
                    auto fn = reinterpret_cast<void(*)(double)>(sym);
                    fn(num);
                    return Value();
                }
            } else { // int
                int64_t num = static_cast<int64_t>(arg_vals[0].as_number());
                if (ret_type == "int") {
                    auto fn = reinterpret_cast<int64_t(*)(int64_t)>(sym);
                    return Value(static_cast<double>(fn(num)));
                } else if (ret_type == "double" || ret_type == "number") {
                    auto fn = reinterpret_cast<double(*)(int64_t)>(sym);
                    return Value(fn(num));
                } else if (ret_type == "void") {
                    auto fn = reinterpret_cast<void(*)(int64_t)>(sym);
                    fn(num);
                    return Value();
                }
            }
        } else if (argc == 2) {
            std::string t0 = arg_types[0].to_string();
            std::string t1 = arg_types[1].to_string();
            if ((t0 == "double" || t0 == "number") && (t1 == "double" || t1 == "number") &&
                (ret_type == "double" || ret_type == "number")) {
                double a = arg_vals[0].as_number();
                double b = arg_vals[1].as_number();
                auto fn = reinterpret_cast<double(*)(double, double)>(sym);
                return Value(fn(a, b));
            } else if (t0 == "string" && t1 == "string") {
                std::string s1 = arg_vals[0].to_string();
                std::string s2 = arg_vals[1].to_string();
                if (ret_type == "int") {
                    auto fn = reinterpret_cast<int64_t(*)(const char*, const char*)>(sym);
                    return Value(static_cast<double>(fn(s1.c_str(), s2.c_str())));
                }
            } else if (t0 == "int" && t1 == "int" && ret_type == "int") {
                int64_t a = static_cast<int64_t>(arg_vals[0].as_number());
                int64_t b = static_cast<int64_t>(arg_vals[1].as_number());
                auto fn = reinterpret_cast<int64_t(*)(int64_t, int64_t)>(sym);
                return Value(static_cast<double>(fn(a, b)));
            }
        }

        throw RuntimeError(Token{TokenType::Identifier, "ffi_call", 0, 0},
                           "Unsupported FFI signature for symbol '" + fn_name + "'");
    });

    // Native WaitGroup Builtins
    def("wg_create", 0, [](Interpreter&, const std::vector<Value>&) -> Value {
        return Value(static_cast<double>(WaitGroupManager::instance().create()));
    });

    def("wg_add", 2, [](Interpreter&, const std::vector<Value>& args) -> Value {
        int64_t id = static_cast<int64_t>(args[0].as_number());
        int64_t delta = static_cast<int64_t>(args[1].as_number());
        return Value(WaitGroupManager::instance().add(id, delta));
    });

    def("wg_done", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        int64_t id = static_cast<int64_t>(args[0].as_number());
        return Value(WaitGroupManager::instance().done(id));
    });

    def_active("wg_wait", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        int64_t id = static_cast<int64_t>(args[0].as_number());
        AstNativeWait wait;return Value(WaitGroupManager::instance().wait(id));
    });

    // Native Mutex Builtins
    def("mutex_create", 0, [](Interpreter&, const std::vector<Value>&) -> Value {
        return Value(static_cast<double>(MutexManager::instance().create()));
    });

    def_active("mutex_lock", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        int64_t id = static_cast<int64_t>(args[0].as_number());
        AstNativeWait wait;return Value(MutexManager::instance().lock(id));
    });

    def("mutex_unlock", 1, [](Interpreter&, const std::vector<Value>& args) -> Value {
        int64_t id = static_cast<int64_t>(args[0].as_number());
        return Value(MutexManager::instance().unlock(id));
    });


}

void Interpreter::interpret(const std::vector<std::shared_ptr<Stmt>>& statements) {
    AstMutatorScope mutator;
    start_time_ = std::chrono::steady_clock::now();
    instruction_count_ = 0;
    try {
        for (const auto& stmt : statements) {
            if (stmt) {
                execute(*stmt);
            }
        }
    } catch (RuntimeError& error) {
        if (error.stack_trace().empty()) {
            error.set_stack_trace(call_stack_);
        }
        throw;
    }
}

void Interpreter::execute(const Stmt& stmt) {
    SafepointManager::instance().poll_safepoint();
    gc::GCRegistry::instance().maybe_collect();
    if (sandbox_.enabled) {
        if (sandbox_.max_instructions > 0 && ++instruction_count_ > sandbox_.max_instructions) {
            throw RuntimeError(Token{TokenType::Identifier, "sandbox", 0, 0},
                               "Security violation: maximum instruction budget exceeded.");
        }
        if (sandbox_.timeout_ms > 0) {
            auto now = std::chrono::steady_clock::now();
            auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - start_time_).count();
            if (elapsed > static_cast<int64_t>(sandbox_.timeout_ms)) {
                throw RuntimeError(Token{TokenType::Identifier, "sandbox", 0, 0},
                                   "Security violation: execution time limit exceeded (" + std::to_string(sandbox_.timeout_ms) + " ms).");
            }
        }
    }
    if (step_callback_) {
        step_callback_(*this, stmt);
    }
    stmt.accept(*this);
}

Value Interpreter::evaluate(const Expr& expr) {
    return expr.accept(*this);
}

void Interpreter::execute_block(const std::vector<std::shared_ptr<Stmt>>& statements,
                                std::shared_ptr<Environment> environment) {
    EnvironmentScope scope(*this,std::move(environment));
    for (const auto& stmt : statements) if(stmt) execute(*stmt);
}

Value Interpreter::visit(const BinaryExpr& expr) {
    if (expr.op.type == TokenType::QuestionQuestion) {
        Value left = evaluate(*expr.left);
        if (!left.is_nil()) {
            return left;
        }
        return evaluate(*expr.right);
    }

    if (expr.op.type == TokenType::Is) {
        Value left = evaluate(*expr.left);
        gc::ScopedRoots left_root;
        left_root.add(left);
        std::string type_name;
        if (auto* var_expr = dynamic_cast<VariableExpr*>(expr.right.get())) {
            type_name = var_expr->name.lexeme;
        } else {
            type_name = evaluate(*expr.right).to_string();
        }
        return Value(value_is_type(left,type_name));
    }

    Value left = evaluate(*expr.left);
    gc::ScopedRoots left_root;
    left_root.add(left);
    Value right = evaluate(*expr.right);

    switch (expr.op.type) {
        case TokenType::Plus:
            if (left.is_number() && right.is_number()) {
                return Value(left.as_number() + right.as_number());
            }
            if (left.is_string() || right.is_string()) {
                return Value(left.to_string() + right.to_string());
            }
            if(left.is_array()&&right.is_array())return builtin::array_concat(left,right);
            throw RuntimeError(expr.op, "Operands must be two numbers, strings, or arrays.");

        case TokenType::Minus:
            check_number_operands(expr.op, left, right);
            return Value(left.as_number() - right.as_number());

        case TokenType::Star:
            check_number_operands(expr.op, left, right);
            return Value(left.as_number() * right.as_number());

        case TokenType::Slash:
            check_number_operands(expr.op, left, right);
            if (right.as_number() == 0.0) {
                throw RuntimeError(expr.op, "Division by zero.");
            }
            return Value(left.as_number() / right.as_number());

        case TokenType::Percent:
            check_number_operands(expr.op, left, right);
            if (right.as_number() == 0.0) {
                throw RuntimeError(expr.op, "Modulo by zero.");
            }
            return Value(std::fmod(left.as_number(), right.as_number()));

        case TokenType::Greater:
            if (left.is_number() && right.is_number()) return Value(left.as_number() > right.as_number());
            if (left.is_string() && right.is_string()) return Value(left.as_string() > right.as_string());
            throw RuntimeError(expr.op, "Operands must be two numbers or two strings.");

        case TokenType::GreaterEqual:
            if (left.is_number() && right.is_number()) return Value(left.as_number() >= right.as_number());
            if (left.is_string() && right.is_string()) return Value(left.as_string() >= right.as_string());
            throw RuntimeError(expr.op, "Operands must be two numbers or two strings.");

        case TokenType::Less:
            if (left.is_number() && right.is_number()) return Value(left.as_number() < right.as_number());
            if (left.is_string() && right.is_string()) return Value(left.as_string() < right.as_string());
            throw RuntimeError(expr.op, "Operands must be two numbers or two strings.");

        case TokenType::LessEqual:
            if (left.is_number() && right.is_number()) return Value(left.as_number() <= right.as_number());
            if (left.is_string() && right.is_string()) return Value(left.as_string() <= right.as_string());
            throw RuntimeError(expr.op, "Operands must be two numbers or two strings.");

        case TokenType::EqualEqual:
            return Value(left == right);

        case TokenType::BangEqual:
            return Value(left != right);

        default:
            break;
    }

    return Value();
}

Value Interpreter::visit(const GroupingExpr& expr) {
    return evaluate(*expr.expression);
}

Value Interpreter::visit(const LiteralExpr& expr) {
    return expr.value;
}

Value Interpreter::visit(const UnaryExpr& expr) {
    // ---- move operator: special-cased BEFORE evaluating the operand ----
    if (expr.op.type == TokenType::Move) {
        const auto* var_expr = dynamic_cast<const VariableExpr*>(expr.right.get());
        if (!var_expr) {
            throw RuntimeError(expr.op, "Operand of 'move' must be a simple variable name.");
        }
        const std::string& var_name = var_expr->name.lexeme;
        // Look up without triggering the moved-check in VariableExpr visit
        Value current = environment_->get(var_expr->name);
        if (current.is_moved()) {
            throw RuntimeError(expr.op,
                "Cannot move '" + var_name + "': variable has already been moved.");
        }
        // Stamp the env slot with the Moved sentinel
        environment_->assign(var_expr->name, Value::make_moved(var_name));
        // Return the original value — ownership transferred to caller
        return current;
    }

    Value right = evaluate(*expr.right);

    switch (expr.op.type) {
        case TokenType::Bang:
            return Value(!right.is_truthy());
        case TokenType::Minus:
            check_number_operand(expr.op, right);
            return Value(-right.as_number());
        case TokenType::Await: {
            // await resolves a channel ID returned by an async fn
            if (right.is_number()&&std::isfinite(right.as_number())&&std::trunc(right.as_number())==right.as_number()&&
                right.as_number()>=1&&right.as_number()<=static_cast<double>(max_channel_handle)) {
                const auto id=static_cast<std::int64_t>(right.as_number());
                auto ch = ChannelManager::instance().get_channel(id);
                if (ch) {
                    std::unique_lock<std::mutex> lk(ch->mtx);
                    wait_channel(ch->cv_recv,lk,[&](){return !ch->queue.empty()||ch->closed;});
                    if (ch->queue.empty() && ch->closed) {
                        return Value();
                    }
                    Value val = ch->queue.front();
                    ch->queue.pop_front();
                    ch->closed = true;
                    if (ch->capacity > 0) {
                        ch->cv_send.notify_one();
                    }
                    return val;
                }
            }
            // If not a channel, just return the value as-is
            return right;
        }
        default:
            break;
    }

    return Value();
}

Value Interpreter::visit(const VariableExpr& expr) {
    Value v = environment_->get(expr.name);
    if (v.is_moved()) {
        throw RuntimeError(expr.name,
            "Use of moved value: variable '" + expr.name.lexeme +
            "' has been moved and can no longer be used.");
    }
    return v;
}

Value Interpreter::visit(const AssignExpr& expr) {
    Value value = evaluate(*expr.value);
    environment_->assign(expr.name, value);
    return value;
}

Value Interpreter::visit(const LogicalExpr& expr) {
    Value left = evaluate(*expr.left);

    if (expr.op.type == TokenType::PipePipe) {
        if (left.is_truthy()) return left;
    } else if (expr.op.type == TokenType::AmpAmp) {
        if (!left.is_truthy()) return left;
    }

    return evaluate(*expr.right);
}

// Pipelines are single-argument calls. Apply exactly the same arity
// rules and diagnostics as an ordinary call, including default/variadic
// parameters and callable constructors.
static void validate_call_arity(const Token& token,const Callable& function,std::size_t count) {
    const int min_a = function.min_arity();
    const int max_a = function.arity();
    const bool too_few = min_a >= 0 && count < static_cast<std::size_t>(min_a);
    const bool too_many = max_a >= 0 && count > static_cast<std::size_t>(max_a);
    if (!too_few && !too_many) return;
    if (max_a < 0) {
        throw RuntimeError(token, "Expected at least " + std::to_string(min_a) +
            " arguments but got " + std::to_string(count) + ".");
    }
    if (min_a == max_a) {
        throw RuntimeError(token, "Expected " + std::to_string(max_a) +
            " arguments but got " + std::to_string(count) + ".");
    }
    throw RuntimeError(token, "Expected between " + std::to_string(min_a) +
        " and " + std::to_string(max_a) + " arguments but got " + std::to_string(count) + ".");
}

Value Interpreter::visit(const CallExpr& expr) {
    Value callee = evaluate(*expr.callee);
    gc::ScopedRoots callee_root;
    callee_root.add(callee);

    std::vector<Value> arguments;
    arguments.reserve(expr.arguments.size());
    gc::ScopedRoots argument_roots;
    for (const auto& argument : expr.arguments) {
        arguments.push_back(evaluate(*argument));
        argument_roots.add(arguments.back());
    }

    if (!callee.is_callable()) {
        throw RuntimeError(expr.paren, "Can only call functions.");
    }

    auto function = callee.as_callable();
    validate_call_arity(expr.paren, *function, arguments.size());

    SafepointManager::instance().poll_safepoint();
    return function->call(*this, arguments);
}

Value Interpreter::visit(const ArrayExpr& expr) {
    Value result(std::make_shared<std::vector<Value>>());
    gc::ScopedRoot result_root(result);
    auto list = result.as_array();
    for (const auto& elem : expr.elements) {
        if (auto* unary = dynamic_cast<UnaryExpr*>(elem.get())) {
            if (unary->op.type == TokenType::DotDotDot) {
                Value val = evaluate(*unary->right);
                if (val.is_array()) {
                    builtin::array_literal_spread(result,val);
                } else if (val.is_string()) {
                    for (char ch : val.as_string()) {
                        list->push_back(Value(std::string(1, ch)));
                    }
                } else {
                    list->push_back(val);
                }
                continue;
            }
        }
        list->push_back(evaluate(*elem));
    }
    return result;
}

Value Interpreter::visit(const MapExpr& expr) {
    Value result(std::make_shared<std::unordered_map<std::string, Value>>());
    gc::ScopedRoot result_root(result);
    auto map = result.as_map();
    for (const auto& [k, v] : expr.entries) {
        if (auto* unary = dynamic_cast<UnaryExpr*>(k.get())) {
            if (unary->op.type == TokenType::DotDotDot) {
                Value val = evaluate(*unary->right);
                builtin::map_literal_spread(result,val);
                continue;
            }
        }
        Value key_val = evaluate(*k);
        gc::ScopedRoots key_root;
        key_root.add(key_val);
        Value val_val = v ? evaluate(*v) : Value();
        (*map)[key_val.to_string()] = val_val;
    }
    return result;
}

Value Interpreter::visit(const IndexExpr& expr) {
    Value obj = evaluate(*expr.object);
    gc::ScopedRoots receiver_root;
    receiver_root.add(obj);
    if (expr.is_optional && obj.is_nil()) return Value();
    if (expr.is_slice) {
        Value start, end;
        if (expr.slice_start) {
            start = evaluate(*expr.slice_start);
            if (!start.is_number() || !std::isfinite(start.as_number()))
                throw RuntimeError(expr.bracket, "Slice start index must be a finite number.");
        }
        if (!obj.is_array() && !obj.is_string())
            throw RuntimeError(expr.bracket, "Only arrays and strings can be sliced.");
        if (expr.slice_end) end = evaluate(*expr.slice_end);
        try {
            return collection_slice(obj, start, end, static_cast<bool>(expr.slice_start),
                                    static_cast<bool>(expr.slice_end));
        } catch (const std::runtime_error& error) {
            throw RuntimeError(expr.bracket, error.what());
        }
    }
    Value idx = evaluate(*expr.index);
    try {
        return collection_index_get(obj, idx, expr.is_optional);
    } catch (const std::runtime_error& error) {
        throw RuntimeError(expr.bracket, error.what());
    }
}

Value Interpreter::visit(const IndexAssignExpr& expr) {
    Value obj = evaluate(*expr.object);
    gc::ScopedRoots receiver_root;
    receiver_root.add(obj);
    Value idx = evaluate(*expr.index);
    Value val = evaluate(*expr.value);
    try {
        return collection_index_set(obj, idx, val);
    } catch (const std::runtime_error& error) {
        throw RuntimeError(expr.bracket, error.what());
    }
}

Value Interpreter::visit(const PropertyExpr& expr) {
    Value obj = evaluate(*expr.object);
    if (expr.is_optional && obj.is_nil()) {
        return Value();
    }
    if(obj.is_map())return collection_property_get(obj,Value(expr.name.lexeme),expr.is_optional);
    if (obj.is_callable()) {
        if (auto* sup = dynamic_cast<SuperWrapper*>(obj.as_callable().get())) {
            Value m = sup->get_method(expr.name.lexeme);
            if (!m.is_nil()) {
                return bind_if_method(sup->receiver(), m);
            }
        }
        if (auto* cls = dynamic_cast<ClassConstructor*>(obj.as_callable().get())) {
            Value val = cls->get_static(expr.name.lexeme);
            if (!val.is_nil()) return val;
        }
    }
    if (expr.is_optional) {
        return Value();
    }
    throw RuntimeError(expr.name, "Property access requires a map/object.");
}

Value Interpreter::visit(const PropertyAssignExpr& expr) {
    Value obj = evaluate(*expr.object);
    gc::ScopedRoots receiver_root;
    receiver_root.add(obj);
    Value val = evaluate(*expr.value);
    if (obj.is_map()) {
        std::lock_guard<std::mutex> lk(concurrency::ContainerLock::get_mutex(obj.as_map().get()));
        (*obj.as_map())[expr.name.lexeme] = val;
        return val;
    }
    throw RuntimeError(expr.name, "Property assignment requires a map/object.");
}

Value Interpreter::visit(const LambdaExpr& expr) {
    return Value(make_user_function(
        Token{TokenType::Identifier, "<lambda>", 0, 0},
        expr.params,
        expr.body,
        environment_,
        expr.param_defaults,
        expr.is_variadic
    ));
}

Value Interpreter::visit(const PipelineExpr& expr) {
    Value left = evaluate(*expr.left);
    gc::ScopedRoots left_root;
    left_root.add(left);
    Value right = evaluate(*expr.right);

    const Token pipe{TokenType::PipeGreater, "|>", 0, 0};
    if (!right.is_callable()) {
        throw RuntimeError(pipe, "Right side of pipeline must be a callable.");
    }

    gc::ScopedRoot right_root(right);
    auto function = right.as_callable();
    validate_call_arity(pipe, *function, 1);
    SafepointManager::instance().poll_safepoint();
    return function->call(*this, {left});
}

Value Interpreter::visit(const MatchExpr& expr) {
    Value target = evaluate(*expr.value);
    gc::ScopedRoots target_root;
    target_root.add(target);
    for (const auto& arm : expr.arms) {
        if (arm.is_wildcard) {
            return evaluate(*arm.body);
        }
        Value pattern_val = evaluate(*arm.pattern);
        if (target == pattern_val) {
            return evaluate(*arm.body);
        }
    }
    return Value();
}

void Interpreter::visit(const ExpressionStmt& stmt) {
    evaluate(*stmt.expression);
}

void Interpreter::visit(const PrintStmt& stmt) {
    if (stmt.expressions.empty()) {
        if (stmt.expression) {
            out_ << evaluate(*stmt.expression).to_string();
            if (stmt.newline) out_ << "\n";
        } else {
            if (stmt.newline) out_ << "\n";
        }
        out_.flush();
        return;
    }
    for (size_t i = 0; i < stmt.expressions.size(); ++i) {
        if (i > 0) out_ << " ";
        out_ << evaluate(*stmt.expressions[i]).to_string();
    }
    if (stmt.newline) out_ << "\n";
    out_.flush();
}

void Interpreter::visit(const VarDeclStmt& stmt) {
    Value value;
    if (stmt.initializer != nullptr) {
        value = evaluate(*stmt.initializer);
    }
    if (!declared_type_accepts(stmt.type_annotation, value)) {
        throw RuntimeError(stmt.name, "Type error: variable '" + stmt.name.lexeme +
                                     "' of declared type " + stmt.type_annotation +
                                     " cannot be assigned value of type " + value.type_name());
    }
    environment_->define(stmt.name.lexeme, value);
}

void Interpreter::visit(const BlockStmt& stmt) {
    execute_block(stmt.statements, std::make_shared<Environment>(environment_));
}

void Interpreter::visit(const IfStmt& stmt) {
    if (evaluate(*stmt.condition).is_truthy()) {
        execute(*stmt.then_branch);
    } else if (stmt.else_branch != nullptr) {
        execute(*stmt.else_branch);
    }
}

void Interpreter::visit(const WhileStmt& stmt) {
    while (evaluate(*stmt.condition).is_truthy()) {
        SafepointManager::instance().poll_safepoint();
        try {
            execute(*stmt.body);
        } catch (const BreakException&) {
            break;
        } catch (const ContinueException&) {
            continue;
        }
    }
}

void Interpreter::visit(const ForInStmt& stmt) {
    Value iterable = evaluate(*stmt.iterable);
    if (!iterable.is_array() && !iterable.is_map()) {
        throw RuntimeError(stmt.variable, "Can only iterate over arrays or maps.");
    }
    Value snapshot(std::make_shared<std::vector<Value>>(iteration_snapshot(iterable)));
    gc::ScopedRoot snapshot_root(snapshot);
    const auto& items = *snapshot.as_array();
    for (const auto& item : items) {
        SafepointManager::instance().poll_safepoint();
        auto loop_env = std::make_shared<Environment>(environment_);
        loop_env->define(stmt.variable.lexeme, item);
        try {
            execute_block({stmt.body}, loop_env);
        } catch (const BreakException&) {
            break;
        } catch (const ContinueException&) {
            continue;
        }
    }
}

void Interpreter::visit(const TryCatchStmt& stmt) {
    try {
        execute(*stmt.try_block);
    } catch (const UserException& ue) {
        auto catch_env = std::make_shared<Environment>(environment_);
        catch_env->define(stmt.error_var.lexeme, ue.value);
        execute_block({stmt.catch_block}, catch_env);
    } catch (const RuntimeError& re) {
        auto catch_env = std::make_shared<Environment>(environment_);
        catch_env->define(stmt.error_var.lexeme, Value(re.what()));
        execute_block({stmt.catch_block}, catch_env);
    }
}

void Interpreter::visit(const ThrowStmt& stmt) {
    Value val = evaluate(*stmt.value);
    throw UserException{val};
}

void Interpreter::push_source_file(const std::string& path) {
    std::filesystem::path p(path);
    if (p.is_relative()) {
        std::error_code ec;
        p = std::filesystem::current_path(ec) / p;
    }
    std::error_code ec;
    const auto canonical=std::filesystem::canonical(p,ec);
    if(!ec)p=canonical;
    // The entry script has already begun executing. Importing it through
    // another module must not run it a second time.
    if(source_dir_stack_.empty()&&!ec)imported_modules_.insert(p.string());
    source_dir_stack_.push_back(p.parent_path().string());
}

void Interpreter::pop_source_file() {
    if (!source_dir_stack_.empty()) {
        source_dir_stack_.pop_back();
    }
}

void Interpreter::set_source_bundle(std::shared_ptr<const modules::SourceBundle> bundle) {
    source_bundle_=std::move(bundle);
    if(source_bundle_)imported_modules_.insert("bundle:0");
}

void Interpreter::visit(const ImportStmt& stmt) {
    std::string identity,source,display,lexical_dir,lexical_root;
    std::uint32_t module_id=modules::no_module;
    if(source_bundle_){
        if(stmt.source_module>=source_bundle_->modules.size())
            throw RuntimeError(stmt.keyword,"Import has no source module in standalone bundle.");
        const auto& module=source_bundle_->modules[stmt.source_module];
        const auto it=module.imports.find(stmt.module_path);
        if(it==module.imports.end()||it->second>=source_bundle_->modules.size())
            throw RuntimeError(stmt.keyword,"Module is not in standalone bundle: "+stmt.module_path);
        module_id=it->second;identity="bundle:"+std::to_string(module_id);
        if(imported_modules_.contains(identity))return;
        source=source_bundle_->modules[module_id].source;
        display=stmt.module_path;
    }else{
        const auto source_dir=stmt.source_dir.empty()?
            (source_dir_stack_.empty()?std::filesystem::path{}:std::filesystem::path(source_dir_stack_.back())):
            std::filesystem::path(stmt.source_dir);
        const auto root_dir=stmt.root_dir.empty()?
            (source_dir_stack_.empty()?std::filesystem::path{}:std::filesystem::path(source_dir_stack_.front())):
            std::filesystem::path(stmt.root_dir);
        const auto resolved=modules::resolve_import(stmt.module_path,source_dir,root_dir);
        if(resolved.empty())throw RuntimeError(stmt.keyword,"Could not resolve module: "+stmt.module_path);
        identity=resolved.string();display=identity;
        lexical_dir=resolved.parent_path().string();
        lexical_root=root_dir.empty()?lexical_dir:root_dir.string();
        if(imported_modules_.contains(identity))return;
        std::ifstream file(resolved,std::ios::binary);
        if(!file)throw RuntimeError(stmt.keyword,"Could not open module file: "+identity);
        std::ostringstream buffer;buffer<<file.rdbuf();source=buffer.str();
    }

    Lexer lexer(std::move(source));
    Parser parser(lexer.tokenize(),module_id,std::move(lexical_dir),std::move(lexical_root));
    auto statements=parser.parse();
    if(parser.has_error()){
        std::string err_msg="Parse error in module '"+display+"':";
        for(const auto& error:parser.errors())err_msg+="\n  "+error;
        throw RuntimeError(stmt.keyword,err_msg);
    }

    // Mark before executing to break import cycles. Failed initializations
    // do not silently suppress a later import attempt.
    imported_modules_.insert(identity);
    EnvironmentScope scope(*this,globals_);
    const bool has_path=!source_bundle_;
    if(has_path)push_source_file(identity);
    try{
        for(const auto& statement:statements)if(statement)execute(*statement);
        if(has_path)pop_source_file();
    }catch(...){
        if(has_path)pop_source_file();
        imported_modules_.erase(identity);throw;
    }
}

class StructConstructor : public Callable {
public:
    StructConstructor(std::string name, std::vector<std::string> fields)
        : name_(std::move(name)), fields_(std::move(fields)) {}

    int arity() const override { return static_cast<int>(fields_.size()); }

    Value call(Interpreter&, const std::vector<Value>& args) override {
        auto map = std::make_shared<std::unordered_map<std::string, Value>>();
        (*map)["__type__"] = Value(name_);
        for (size_t i = 0; i < fields_.size() && i < args.size(); ++i) {
            (*map)[fields_[i]] = args[i];
        }
        return Value(map);
    }

    std::string to_string() const override {
        return "<struct " + name_ + ">";
    }

private:
    std::string name_;
    std::vector<std::string> fields_;
};

void Interpreter::visit(const ClassStmt& stmt) {
    std::shared_ptr<ClassConstructor> superclass = nullptr;
    std::vector<std::string> superclasses;
    std::vector<std::string> fields;
    std::vector<std::pair<std::string, std::shared_ptr<UserFunction>>> methods;

    if (stmt.has_superclass) {
        Value sup_val = environment_->get(stmt.superclass);
        if (!sup_val.is_callable()) {
            throw RuntimeError(stmt.superclass, "Superclass must be a class.");
        }
        auto* sup_cls = dynamic_cast<ClassConstructor*>(sup_val.as_callable().get());
        if (!sup_cls) {
            throw RuntimeError(stmt.superclass, "Superclass must be a class.");
        }
        superclass = std::dynamic_pointer_cast<ClassConstructor>(sup_val.as_callable());
        fields = superclass->fields();
        methods = superclass->methods();
        superclasses = superclass->superclasses();
        superclasses.insert(superclasses.begin(), superclass->name());
    }

    for (const auto& field : stmt.fields) {
        fields.push_back(field.lexeme);
    }

    std::vector<std::shared_ptr<UserFunction>> constructors;
    std::unordered_map<std::string, Value> static_methods;

    for (const auto& member : stmt.members) {
        auto function = make_user_function(
            member.name, member.params, member.body, environment_, member.defaults, member.is_variadic);
        if (member.is_constructor) {
            constructors.push_back(function);
        } else if (member.is_static) {
            static_methods[member.name.lexeme] = Value(function);
        } else {
            bool replaced = false;
            for (auto& [mname, mfn] : methods) {
                if (mname == member.name.lexeme) {
                    mfn = function;
                    replaced = true;
                    break;
                }
            }
            if (!replaced) {
                methods.emplace_back(member.name.lexeme, function);
            }
        }
    }

    environment_->define(stmt.name.lexeme, Value(std::make_shared<ClassConstructor>(
        stmt.name.lexeme, std::move(fields), std::move(constructors), std::move(methods),
        std::move(static_methods), std::move(superclass), std::move(superclasses))));
}

void Interpreter::visit(const StructStmt& stmt) {
    std::vector<std::string> field_names;
    for (const auto& f : stmt.fields) {
        field_names.push_back(f.lexeme);
    }
    auto constructor = std::make_shared<StructConstructor>(stmt.name.lexeme, std::move(field_names));
    environment_->define(stmt.name.lexeme, Value(constructor));
}

void Interpreter::visit(const BreakStmt& /*stmt*/) {
    throw BreakException{};
}

void Interpreter::visit(const ContinueStmt& /*stmt*/) {
    throw ContinueException{};
}

void Interpreter::visit(const FunctionStmt& stmt) {
    auto function = make_user_function(
        stmt.name,
        stmt.params,
        stmt.body,
        environment_,
        stmt.param_defaults,
        stmt.is_variadic
    );

    if (stmt.is_async) {
        // Wrap in an async function that spawns a thread and returns a channel
        auto globals = this->globals_;
        std::weak_ptr<GlobalLifetime> origin=global_lifetime_;
        int param_count = stmt.is_variadic ? -1 : static_cast<int>(stmt.params.size());
        auto async_wrapper = std::make_shared<AsyncBuiltinFunction>(
            stmt.name.lexeme,param_count,function->min_arity(),
            [function, globals, origin](Interpreter& interp, const std::vector<Value>& args) -> Value {
                // Create a buffered channel of size 1
                int64_t chan_id = ChannelManager::instance().create_channel(1);

                // Spawn a thread that runs the function and sends the result
                auto task=std::make_shared<TaskRoots>(Value(function),args);
                auto bundle = interp.source_bundle_;
                auto lifetime=origin.lock();
                if(!lifetime){
                    if(interp.globals_==globals)lifetime=interp.global_lifetime_;
                    else lifetime=std::make_shared<GlobalLifetime>(globals,false);
                }
                SpawnRegistry::instance().launch([task, globals, lifetime, chan_id, bundle]() {
                    AstMutatorScope mutator;
                    try {
                        Interpreter thread_interp(globals, std::cout,lifetime);
                        thread_interp.set_source_bundle(bundle);
                        Value result = task->callable.as_callable()->call(thread_interp,task->arguments);
                        // Send result to channel
                        auto ch = ChannelManager::instance().get_channel(chan_id);
                        if (ch) {
                            std::unique_lock<std::mutex> lk(ch->mtx);
                            ch->queue.push_back(result);
                            ch->cv_recv.notify_one();
                        }
                    } catch (const ReturnException& ret) {
                        auto ch = ChannelManager::instance().get_channel(chan_id);
                        if (ch) {
                            std::unique_lock<std::mutex> lk(ch->mtx);
                            ch->queue.push_back(ret.value);
                            ch->cv_recv.notify_one();
                        }
                    } catch (const RuntimeError& e) {
                        std::cerr << "[async] Uncaught error in async function: " << e.what() << std::endl;
                        auto ch = ChannelManager::instance().get_channel(chan_id);
                        if (ch) {
                            std::unique_lock<std::mutex> lk(ch->mtx);
                            ch->queue.push_back(Value());
                            ch->cv_recv.notify_one();
                        }
                    } catch (const std::exception& e) {
                        std::cerr << "[async] Uncaught exception in async function: " << e.what() << std::endl;
                        auto ch = ChannelManager::instance().get_channel(chan_id);
                        if (ch) {
                            std::unique_lock<std::mutex> lk(ch->mtx);
                            ch->queue.push_back(Value());
                            ch->cv_recv.notify_one();
                        }
                    } catch (...) {
                        std::cerr << "[async] Unknown exception in async function" << std::endl;
                        auto ch = ChannelManager::instance().get_channel(chan_id);
                        if (ch) {
                            std::unique_lock<std::mutex> lk(ch->mtx);
                            ch->queue.push_back(Value());
                            ch->cv_recv.notify_one();
                        }
                    }
                });

                return Value(static_cast<double>(chan_id));
            },Value(function)
        );
        environment_->define(stmt.name.lexeme, Value(async_wrapper));
    } else {
        environment_->define(stmt.name.lexeme, Value(function));
    }
}

void Interpreter::visit(const DestructureStmt& stmt) {
    Value init_val=stmt.initializer?evaluate(*stmt.initializer):Value();
    gc::ScopedRoot source_root(init_val);
    for(std::size_t i=0;i<stmt.names.size();++i){
        const auto& name=stmt.names[i].lexeme;
        environment_->define(name,stmt.kind==DestructureKind::Array?
            destructure_array_element(init_val,i):destructure_map_element(init_val,name));
    }
}

void Interpreter::visit(const UsingStmt& stmt) {
    Value resource;
    if (stmt.initializer) {
        resource = evaluate(*stmt.initializer);
    }

    gc::ScopedRoot resource_root(resource);
    auto using_env = std::make_shared<Environment>(environment_);
    using_env->define(stmt.name.lexeme, resource);
    EnvironmentScope scope(*this,using_env);

    std::exception_ptr active_ex = nullptr;
    bool has_return = false;
    Value return_val,exception_value;
    gc::ScopedRoot return_root(return_val);
    gc::ScopedRoot exception_root(exception_value);
    bool has_break = false;
    bool has_continue = false;

    try {
        for (const auto& s : stmt.body) {
            if (s) execute(*s);
        }
    } catch (const ReturnException& re) {
        has_return = true;
        return_val = re.value;
    } catch (const BreakException&) {
        has_break = true;
    } catch (const ContinueException&) {
        has_continue = true;
    } catch (const UserException& error) {
        exception_value=error.value;
        active_ex=std::current_exception();
    } catch (...) {
        active_ex = std::current_exception();
    }

    // Check if ownership was transferred via `move` inside the using block
    bool resource_was_moved = false;
    try {
        Value bound_val = using_env->get(stmt.name);
        if (bound_val.is_moved()) {
            resource_was_moved = true;
        }
    } catch (...) {
    }

    scope.restore();

    // Guaranteed RAII cleanup: Invoke .close() or .dispose() on resource (if ownership was not moved)
    auto invoke_resource_close = [&](const Value& res) {
        if (res.is_map()) {
            std::shared_ptr<Callable> close_fn = nullptr;
            {
                std::lock_guard<std::mutex> lk(concurrency::ContainerLock::get_mutex(res.as_map().get()));
                auto& m = *res.as_map();
                auto it = m.find("close");
                if (it != m.end() && it->second.is_callable()) {
                    Value bound = bind_if_method(res, it->second);
                    if (bound.is_callable()) close_fn = bound.as_callable();
                } else {
                    it = m.find("dispose");
                    if (it != m.end() && it->second.is_callable()) {
                        Value bound = bind_if_method(res, it->second);
                        if (bound.is_callable()) close_fn = bound.as_callable();
                    }
                }
            }
            if (close_fn) {
                close_fn->call(*this, {});
            }
        }
    };

    if (!resource_was_moved) {
        try {
            invoke_resource_close(resource);
        } catch (...) {
            if (!active_ex) {
                // No prior exception: the cleanup failure becomes primary!
                throw;
            }
            // If an exception was already active, preserve primary active_ex (suppressed exception policy)
        }
    }

    if (active_ex) {
        std::rethrow_exception(active_ex);
    }
    if (has_return) {
        throw ReturnException{return_val};
    }
    if (has_break) {
        throw BreakException{};
    }
    if (has_continue) {
        throw ContinueException{};
    }
}

void Interpreter::visit(const ReturnStmt& stmt) {
    Value value;
    if (stmt.value != nullptr) {
        value = evaluate(*stmt.value);
    }
    throw ReturnException{value};
}

void Interpreter::check_number_operand(const Token& op, const Value& operand) {
    if (operand.is_number()) return;
    throw RuntimeError(op, "Operand must be a number.");
}

void Interpreter::check_number_operands(const Token& op, const Value& left, const Value& right) {
    if (left.is_number() && right.is_number()) return;
    throw RuntimeError(op, "Operands must be numbers.");
}

} // namespace raven
