#include <functional>
#include <iterator>
#include "raven/vm.hpp"
#include "raven/bytecode_verifier.hpp"
#include "numeric_loop.hpp"
#ifdef RAVEN_LLVM_JIT
#include "raven/vm/loop_jit.hpp"
#endif
#include "raven/interpreter.hpp"
#include "raven/runtime/safepoint_manager.hpp"
#include "raven/runtime/iteration.hpp"
#include "raven/runtime/declared_type.hpp"
#include "raven/runtime/collection_access.hpp"
#include "raven/runtime/type_check.hpp"
#include "raven/concurrency/container_lock.hpp"
#include "raven/runtime/core_builtin.hpp"
#include "raven/runtime/memory/cycle_collector.hpp"

namespace raven {

VM::VM(std::ostream& out) : out_(out) {
    // Populate globals with all native builtins from the Interpreter.
    // This gives the VM full parity with the tree-walk engine: filter, map, reduce,
    // sort_arr, regex_match, http_get, etc. all work in bytecode mode.
    Interpreter bootstrap(out);
    const auto& builtins = bootstrap.globals()->values();
    for (const auto& [name, val] : builtins) {
        globals_[name] = val;
    }
    for(std::size_t i=0;i<core_builtin_count;++i){
        const auto it=globals_.find(std::string(core_builtin_names[i]));
        if(it!=globals_.end()&&it->second.is_callable())original_core_builtins_[i]=it->second.as_callable();
    }

    // Frames store indices, so the vectors can grow with the program.
    stack_.reserve(256);
    frames_.reserve(32);

    // Register VM execution state as a dynamic GC root scanner
    // Ensures globals and execution stack values are fully tracked during GC passes.
    gc::GCRegistry::instance().register_root_scanner(this, [this](std::function<void(const Value&)> trace_fn) {
        for (const auto& [name, val] : globals_) {
            trace_fn(val);
        }
        for (const auto& val : stack_) {
            trace_fn(val);
        }
        // Callback frames have a dummy function stack slot; retain their
        // explicit captures for the full invocation as well.
        for(const auto& frame:frames_)if(frame.function)
            frame.function->trace_gc_references(trace_fn,[](const Environment&){});
    });
}

VM::~VM() {
    gc::GCRegistry::instance().unregister_root_scanner(this);
}

void VM::push(Value value) {
    stack_.push_back(std::move(value));
}

Value VM::pop() {
    if (stack_.empty()) {
        throw std::runtime_error("stack underflow");
    }
    Value top = std::move(stack_.back());
    stack_.pop_back();
    return top;
}

static thread_local VM* g_active_vm = nullptr;

namespace {
struct ThreadSafepointScope {
    ThreadSafepointScope() { SafepointManager::instance().register_thread(); }
    ~ThreadSafepointScope() { SafepointManager::instance().unregister_thread(); }
};
struct ActiveVMGuard {
    VM* previous = g_active_vm;
    explicit ActiveVMGuard(VM* vm) { g_active_vm = vm; }
    ~ActiveVMGuard() { g_active_vm = previous; }
};
} // namespace

Value BytecodeFunction::call(Interpreter&, const std::vector<Value>& args) {
    if(!may_invoke_on_current_thread())throw std::runtime_error("capturing VM closures are thread-confined");
    if (g_active_vm) {
        return g_active_vm->execute_function(*this, args);
    }
    if (chunk_) {
        VM vm;
        return vm.execute_function(*this, args);
    }
    return Value();
}

Value VM::peek(int distance) const {
    if (distance < 0 || static_cast<size_t>(distance) >= stack_.size()) {
        throw std::runtime_error("stack peek out of bounds");
    }
    return stack_[stack_.size() - 1 - distance];
}

InterpretResult VM::run(const Chunk& chunk) {
    const auto verification = BytecodeVerifier::verify(chunk);
    if (!verification.is_valid) {
        out_ << "Bytecode Verification Error: " << verification.error_message << "\n";
        return InterpretResult::RuntimeError;
    }
    // Remain registered through error cleanup, not just the dispatch loop.
    ThreadSafepointScope safepoint_scope;
    for (const auto& c : chunk.constants) {
        if (c.is_callable()) {
            if (auto* fn = dynamic_cast<BytecodeFunction*>(c.as_callable().get())) {
                fn->set_chunk(&chunk);
            }
        }
    }
    ActiveVMGuard active(this);
    auto res = run_chunk(chunk, 0, false);
    // A failed run must not leave call frames or operands for the next run.
    if (res != InterpretResult::Ok) {
        frames_.clear();
        stack_.clear();
    }
    return res;
}

Value VM::execute_function(const BytecodeFunction& fn, const std::vector<Value>& args) {
    if(!fn.may_invoke_on_current_thread())throw std::runtime_error("capturing VM closures are thread-confined");
    if (!fn.chunk()) return Value();
    if (fn.arity() < 0 || args.size() != static_cast<size_t>(fn.arity())) {
        throw std::runtime_error("expected " + std::to_string(fn.arity()) +
                                 " arguments but got " + std::to_string(args.size()) + ".");
    }
    const Chunk& chunk = *fn.chunk();

    // A native bridge may currently be marked blocked. Re-register before
    // pushing callback operands, and stay registered through return/unwind.
    // Keep the return value rooted until registration restoration has finished,
    // since that restoration may park for another collector.
    Value result;
    gc::ScopedRoots result_roots;
    ThreadSafepointScope safepoint_scope;
    ActiveVMGuard active(this);
    const size_t stack_base = stack_.size();
    const size_t frame_base = frames_.size();
    if (frame_base > 1000) throw std::runtime_error("call stack overflow.");
    try {
        push(Value()); // function slot
        for (const auto& arg : args) push(arg);
        frames_.push_back({chunk.code.size(), stack_base + 1,&fn});

        // Errors inside a callback must unwind through the native builtin,
        // not be mistaken for a successful result popped from its operands.
        run_chunk(chunk, fn.entry_ip(), true);
        if (frames_.size() != frame_base || stack_.size() != stack_base + 1) {
            throw std::runtime_error("callback did not return a value.");
        }
        result = pop();
        result_roots.add(result);
        return Value(result);
    } catch (...) {
        frames_.resize(frame_base);
        stack_.resize(stack_base);
        throw;
    }
}

InterpretResult VM::run_chunk(const Chunk& chunk, size_t initial_ip, bool propagate_errors) {
    auto fail = [&](const std::string& message) -> InterpretResult {
        if (propagate_errors) throw std::runtime_error(message);
        out_ << "Runtime error: " << message << "\n";
        return InterpretResult::RuntimeError;
    };
    size_t ip = initial_ip;

    auto read_byte = [&]() -> uint8_t {
        return chunk.code[ip++];
    };

    auto read_short = [&]() -> uint16_t {
        ip += 2;
        return (static_cast<uint16_t>(chunk.code[ip - 2]) << 8) | chunk.code[ip - 1];
    };

#ifdef RAVEN_LLVM_JIT
    LoopJit jit;
#endif
    unsigned backedges = 0;
    auto loop_back = [&]() {
        const auto offset = read_short();
        const size_t end = ip - 3;
        ip -= offset;
        SafepointManager::instance().poll_safepoint();
        gc::GCRegistry::instance().maybe_collect();
        const size_t base = frames_.empty() ? 0 : frames_.back().slots;
        // Sample periodically so unmatched loops pay no per-iteration decoding cost.
        if ((++backedges & 63u) == 0)
            vm::try_numeric_loop(chunk, ip, end, stack_, base, globals_);
#ifdef RAVEN_LLVM_JIT
        jit.backedge(chunk, ip, end, stack_, base);
#endif
    };

    auto read_constant = [&]() -> const Value& {
        return chunk.constants[read_byte()];
    };

    auto read_long_index = [&]() -> uint32_t {
        uint32_t b0 = read_byte();
        uint32_t b1 = read_byte();
        uint32_t b2 = read_byte();
        return (b0 << 16) | (b1 << 8) | b2;
    };

    auto read_constant_long = [&]() -> const Value& {
        return chunk.constants[read_long_index()];
    };

    auto check_type=[&](uint32_t const_idx){
        const auto& type_name=chunk.constants[const_idx].as_string();
        Value val=pop();push(Value(value_is_type(val,type_name)));
    };
    auto check_type_value=[&]{
        Value rhs=pop();gc::ScopedRoots rhs_root;rhs_root.add(rhs);
        const auto type_name=rhs.to_string();
        Value val=pop();push(Value(value_is_type(val,type_name)));
    };

    auto build_array = [&](uint32_t count) {
        if (count > stack_.size()) throw std::runtime_error("stack underflow in array literal");
        auto list = std::make_shared<std::vector<Value>>(count);
        for (size_t i = count; i != 0; --i) (*list)[i - 1] = pop();
        push(Value(list));
    };

    auto build_map = [&](uint32_t count) {
        if (count > stack_.size() / 2) throw std::runtime_error("stack underflow in map literal");
        auto map = std::make_shared<std::unordered_map<std::string, Value>>();
        map->reserve(count);
        // Operands are popped in reverse source order. Keep the first seen
        // (last written) value to match the interpreter for duplicate keys.
        for (uint32_t i = 0; i < count; ++i) {
            Value val = pop();
            Value key = pop();
            map->try_emplace(key.to_string(), std::move(val));
        }
        push(Value(map));
    };

    auto array_append=[&](bool spread){
        Value item=pop();
        if(stack_.empty()||!stack_.back().is_array()||!stack_.back().as_array())
            throw std::runtime_error("array append requires an array");
        auto target=stack_.back().as_array();
        if(spread&&item.is_array()){
            builtin::array_literal_spread(stack_.back(),item);
        }else if(spread&&item.is_string()){
            std::lock_guard lock(concurrency::ContainerLock::get_mutex(target.get()));
            for(char c:item.as_string())target->emplace_back(std::string(1,c));
        }else{
            std::lock_guard lock(concurrency::ContainerLock::get_mutex(target.get()));target->push_back(std::move(item));
        }
    };
    auto map_insert=[&](){
        Value value=pop();Value key=pop();
        if(stack_.empty()||!stack_.back().is_map()||!stack_.back().as_map())
            throw std::runtime_error("map insert requires a map");
        std::string name=key.to_string();
        auto target=stack_.back().as_map();
        std::lock_guard lock(concurrency::ContainerLock::get_mutex(target.get()));
        (*target)[std::move(name)]=std::move(value);
    };
    auto map_spread=[&](){
        Value item=pop();
        if(stack_.empty()||!stack_.back().is_map()||!stack_.back().as_map())
            throw std::runtime_error("map spread requires a map");
        builtin::map_literal_spread(stack_.back(),item);
    };

    // Cache slots, never values. The VM only inserts or overwrites entries,
    // and unordered_map rehash preserves pointers. Keep the cache chunk-local
    // and bypass it permanently once the mutable globals map escapes.
    struct GlobalSlot {
        uint32_t index;
        Value* value;
    };
    constexpr size_t cache_size = 64;
    GlobalSlot slots[cache_size]{};
    auto global = [&](uint32_t index) -> Value& {
        auto& slot = slots[index % cache_size];
        if (!globals_exposed_ && slot.index == index && slot.value) {
            return *slot.value;
        }
        const auto& name = chunk.constants[index].as_string();
        auto it = globals_.find(name);
        if (it == globals_.end()) {
            throw std::runtime_error("undefined variable '" + name + "'.");
        }
        slot = {index, &it->second};
        return it->second;
    };

    auto stack_at = [&](size_t distance) -> const Value& {
        if (distance >= stack_.size()) throw std::runtime_error("stack peek out of bounds");
        return stack_[stack_.size() - 1 - distance];
    };

    auto discard = [&]() {
        if (stack_.empty()) throw std::runtime_error("stack underflow");
        stack_.pop_back();
    };

    auto fast_core_call_at = [&](std::size_t i,std::size_t argc) {
        const auto base=stack_.size()-argc-1;
        auto result=invoke_core_builtin(static_cast<CoreBuiltin>(i),
            std::span<const Value>(stack_.data()+base+1,argc));
        if(!result)return false;
        stack_[base]=std::move(*result);stack_.resize(base+1);return true;
    };
    auto perform_call = [&](uint8_t arg_count,std::optional<CoreBuiltin> hint) {
        SafepointManager::instance().poll_safepoint();
        gc::GCRegistry::instance().maybe_collect();
        const auto& callee=stack_at(arg_count);
        if(!callee.is_callable())throw std::runtime_error("can only call functions.");
        auto callable=callee.as_callable();
        if(!callable)throw std::runtime_error("can only call functions.");
        // Compiler hint is never authority: the callee was resolved BEFORE
        // args, and its retained identity must match the original builtin.
        if(hint){const auto i=static_cast<std::size_t>(*hint);
            if(i<core_builtin_count&&callable.get()==original_core_builtins_[i].get()&&fast_core_call_at(i,arg_count))return;
        }
        if(auto* fn=dynamic_cast<BytecodeFunction*>(callable.get())){
            if(fn->arity()!=arg_count)throw std::runtime_error("expected "+std::to_string(fn->arity())+" arguments but got "+std::to_string(arg_count)+".");
            if(frames_.size()>1000)throw std::runtime_error("call stack overflow.");
            if(!fn->may_invoke_on_current_thread())throw std::runtime_error("capturing VM closures are thread-confined");
            if(fn->chunk()!=&chunk)throw std::runtime_error("direct call targets a different bytecode chunk");
            frames_.push_back({ip,stack_.size()-arg_count,fn});ip=fn->entry_ip();return;
        }
        for(std::size_t i=0;i<core_builtin_count;++i){
            if(callable.get()!=original_core_builtins_[i].get())continue;
            if(fast_core_call_at(i,arg_count))return;
            break;
        }
        const int expected=callable->arity();
        if(expected>=0&&static_cast<int>(arg_count)!=expected)throw std::runtime_error("expected "+std::to_string(expected)+" arguments but got "+std::to_string(arg_count)+".");
        // The stack no longer owns the dynamic callable after discard().
        // Keep its explicit captured values reachable throughout invocation.
        Value callee_value(callable);
        gc::ScopedRoot callee_root(callee_value);
        std::vector<Value> args(arg_count);
        for(int i=arg_count-1;i>=0;--i)args[i]=pop();
        gc::ScopedRoots argument_roots;for(const auto& arg:args)argument_roots.add(arg);
        discard();
        if(!native_interp_){
            native_interp_=std::make_unique<Interpreter>(out_);
            for(const auto& [k,v]:globals_)native_interp_->globals()->define(k,v);
        }
        if(callable->requires_active_mutator())push(callable->call(*native_interp_,args));
        else {
            try {SafepointManager::instance().enter_native();Value result=callable->call(*native_interp_,args);SafepointManager::instance().exit_native();push(std::move(result));}
            catch(...){SafepointManager::instance().exit_native();throw;}
        }
    };
    auto call_core = [&](uint8_t raw){
        if(raw>=core_builtin_count)throw std::runtime_error("invalid guarded builtin operand");
        perform_call(static_cast<uint8_t>(core_builtin_arities[raw]),static_cast<CoreBuiltin>(raw));
    };

    // Both dispatch paths reduce two operands directly into the left slot.
    // Consume operands on errors too, matching the original two pops.
    auto binary = [&](auto operation) {
        if (stack_.size() < 2) {
            stack_.clear();
            throw std::runtime_error("stack underflow");
        }
        auto& left = stack_[stack_.size() - 2];
        try {
            left = Value(operation(left, stack_.back()));
        } catch (...) {
            stack_.pop_back();
            stack_.pop_back();
            throw;
        }
        stack_.pop_back();
    };

    auto index_get = [](const Value& obj, const Value& idx) {
        return collection_index_get(obj, idx);
    };
    auto destructure_array_get=[](const Value& obj,const Value& index){
        if(!index.is_number()||!std::isfinite(index.as_number())||index.as_number()<0||
           index.as_number()>=(1u<<24)||std::trunc(index.as_number())!=index.as_number())
            throw std::runtime_error("invalid destructuring array index");
        return destructure_array_element(obj,static_cast<size_t>(index.as_number()));
    };
    auto destructure_map_get=[](const Value& obj,const Value& key){
        if(!key.is_string())throw std::runtime_error("invalid destructuring map key");
        return destructure_map_element(obj,key.as_string());
    };
    // Keep the original source below the key; do not duplicate a
    // potentially large string for each bound byte.
    auto destructure_load=[&](auto operation){
        if(stack_.size()<2)throw std::runtime_error("destructuring stack underflow");
        stack_.back()=operation(stack_[stack_.size()-2],stack_.back());
    };
    auto index_get_optional = [](const Value& obj, const Value& idx) {
        return collection_index_get(obj, idx, true);
    };
    auto property_get = [](const Value& obj, const Value& key) {
        return collection_property_get(obj, key);
    };
    auto property_get_optional = [](const Value& obj, const Value& key) {
        return collection_property_get(obj, key, true);
    };
    auto index_set = [&](bool property_only) {
        Value val = pop();
        Value idx = pop();
        Value obj = pop();
        push(collection_index_set(obj, idx, val, property_only));
    };
    auto slice = [&](int flags) {
        Value end = pop();
        Value start = pop();
        Value obj = pop();
        // Historical Slice has no presence bits; nil represented omitted bounds.
        const bool has_start = flags < 0 ? !start.is_nil() : (flags & 1) != 0;
        const bool has_end = flags < 0 ? !end.is_nil() : (flags & 2) != 0;
        push(collection_slice(obj, start, end, has_start, has_end));
    };

    auto add = [](const Value& a, const Value& b) -> Value {
        if (a.is_number() && b.is_number()) return a.as_number() + b.as_number();
        if (a.is_string() || b.is_string()) return a.to_string() + b.to_string();
        if(a.is_array()&&b.is_array())return builtin::array_concat(a,b);
        throw std::runtime_error("operands must be numbers or strings.");
    };

    // Ordering has the same two homogeneous operand domains as the AST
    // and C++ backend. Keep the numeric-only fused load path unchanged;
    // both dispatch loops use these comparators for unfused expressions.
    const auto order_by = [](auto predicate) {
        return [predicate](const Value& a,const Value& b) -> bool {
            if(a.is_number()&&b.is_number())return predicate(a.as_number(),b.as_number());
            if(a.is_string()&&b.is_string())return predicate(a.as_string(),b.as_string());
            throw std::runtime_error("Operands must be two numbers or two strings.");
        };
    };
    const auto compare_greater=order_by(std::greater<>{});
    const auto compare_greater_equal=order_by(std::greater_equal<>{});
    const auto compare_less=order_by(std::less<>{});
    const auto compare_less_equal=order_by(std::less_equal<>{});

    auto divide = [](const Value& a, const Value& b) {
        if (b.as_number() == 0.0) throw std::runtime_error("division by zero.");
        return a.as_number() / b.as_number();
    };
    auto modulo = [](const Value& a, const Value& b) {
        if (b.as_number() == 0.0) throw std::runtime_error("modulo by zero.");
        return std::fmod(a.as_number(), b.as_number());
    };

    auto local_slot=[&](uint8_t index)->Value&{
        const auto base=frames_.empty()?0:frames_.back().slots;
        return stack_.at(base+index);
    };
    auto local_value=[&](uint8_t index)->Value&{
        auto& slot=local_slot(index);
        if(slot.is_callable())if(auto* cell=dynamic_cast<BytecodeCell*>(slot.as_callable().get()))return cell->value();
        return slot;
    };
    auto upvalue_cell=[&](uint8_t index)->std::shared_ptr<BytecodeCell>{
        if(frames_.empty()||!frames_.back().function)throw std::runtime_error("upvalue outside a closure frame");
        const auto& captures=frames_.back().function->captures();
        if(index>=captures.size()||!captures[index])throw std::runtime_error("upvalue index out of bounds");
        return captures[index];
    };
    auto make_closure=[&](){
        const auto function_index=read_long_index(),descriptor_index=read_long_index();
        auto* fn=dynamic_cast<BytecodeFunction*>(chunk.constants.at(function_index).as_callable().get());
        if(!fn)throw std::runtime_error("invalid closure function template");
        const auto& descriptors=chunk.constants.at(descriptor_index).as_string();
        std::vector<std::shared_ptr<BytecodeCell>> captures;captures.reserve(descriptors.size()/2);
        for(size_t i=0;i<descriptors.size();i+=2){
            const auto source=static_cast<uint8_t>(descriptors[i]),index=static_cast<uint8_t>(descriptors[i+1]);
            if(source==0){
                auto& slot=local_slot(index);
                std::shared_ptr<BytecodeCell> cell;
                if(slot.is_callable())cell=std::dynamic_pointer_cast<BytecodeCell>(slot.as_callable());
                if(!cell){
                    cell=std::make_shared<BytecodeCell>(slot);
                    gc::GCRegistry::instance().track_lexical_cell(cell);
                    slot=Value(cell);
                }
                captures.push_back(std::move(cell));
            }else if(source==1)captures.push_back(upvalue_cell(index));
            else throw std::runtime_error("invalid closure capture source");
        }
        push(Value(std::make_shared<BytecodeFunction>(fn->name(),fn->arity(),fn->entry_ip(),&chunk,std::move(captures))));
    };
    // Numeric loop/JIT fast paths require raw numeric stack slots; captured
    // cells are callable Values, so their guards reject these slots.
    // Fuse load + short constant or local + numeric operation without rewriting bytecode.
    // Only consume the next instructions after all guards have succeeded.
    auto load = [&](const Value& value) {
        if (value.is_moved()) throw std::runtime_error("Use of moved value: variable '" +
            value.as_moved().var_name + "' has been moved and can no longer be used.");
        const auto& code = chunk.code;
        const Value* rhs = nullptr;
        if (ip < code.size() && code.size() - ip >= 3 && value.is_number()) {
            const auto operand = static_cast<OpCode>(code[ip]);
            const auto index = code[ip + 1];
            if (operand == OpCode::Constant && index < chunk.constants.size()) {
                rhs = &chunk.constants[index];
            } else if (operand == OpCode::GetLocal
                       && code[ip + 2] >= static_cast<uint8_t>(OpCode::Add)
                       && code[ip + 2] <= static_cast<uint8_t>(OpCode::LessEqual)) {
                const size_t base = frames_.empty() ? 0 : frames_.back().slots;
                if (base + index < stack_.size()) rhs = &stack_[base + index];
            }
        }
        if (!rhs || !rhs->is_number()) {
            stack_.push_back(value);
            return;
        }
        const double a = value.as_number();
        const double b = rhs->as_number();
        const auto op = static_cast<OpCode>(code[ip + 2]);
        // A comparison used as a condition normally consumes its true
        // result immediately. A false result must remain for the jump target.
        auto condition = [&](bool result) {
            if (result && code.size() - ip >= 7
                && code[ip + 3] == static_cast<uint8_t>(OpCode::JumpIfFalse)
                && code[ip + 6] == static_cast<uint8_t>(OpCode::Pop)) {
                ip += 4;
            } else {
                stack_.emplace_back(result);
            }
        };
        // A discarded assignment can write a numeric result straight to
        // the destination local. Evaluate the operands before overwriting it.
        auto arithmetic = [&](double result) {
            if (code.size() - ip >= 6
                && code[ip + 3] == static_cast<uint8_t>(OpCode::SetLocal)
                && code[ip + 5] == static_cast<uint8_t>(OpCode::Pop)) {
                const size_t base = frames_.empty() ? 0 : frames_.back().slots;
                const size_t slot = base + code[ip + 4];
                if (slot < stack_.size() && stack_[slot].is_number()) {
                    stack_[slot] = Value(result);
                    ip += 3;
                    return;
                }
            }
            stack_.emplace_back(result);
        };
        switch (op) {
            case OpCode::Add:          arithmetic(a + b); break;
            case OpCode::Subtract:     arithmetic(a - b); break;
            case OpCode::Multiply:     arithmetic(a * b); break;
            case OpCode::Greater:      condition(a > b); break;
            case OpCode::GreaterEqual: condition(a >= b); break;
            case OpCode::Less:         condition(a < b); break;
            case OpCode::LessEqual:    condition(a <= b); break;
            case OpCode::Equal:        condition(a == b); break;
            case OpCode::NotEqual:     condition(a != b); break;
            case OpCode::Modulo:
                if (b == 0.0) { stack_.push_back(value); return; }
                arithmetic(std::fmod(a, b));
                break;
            case OpCode::Divide:
                if (b == 0.0) { stack_.push_back(value); return; }
                arithmetic(a / b);
                break;
            default: stack_.push_back(value); return;
        }
        ip += 3;
    };

    // Assignment expressions retain their value. A following Pop means the
    // result is unused, so transfer ownership directly to the destination.
    auto store = [&](Value& destination) {
        if (ip < chunk.code.size() && chunk.code[ip] == static_cast<uint8_t>(OpCode::Pop)
            && !stack_.empty() && &destination != &stack_.back()) {
            destination = std::move(stack_.back());
            stack_.pop_back();
            ++ip;
        } else {
            destination = stack_at(0);
        }
    };

    // Return into the caller's function slot. Keep the result in the
    // stack vector rather than moving it out and pushing it again.
    auto return_to_caller = [&]() {
        if (frames_.empty()) {
            if (!stack_.empty()) stack_.pop_back();
            return false;
        }
        const CallFrame frame = frames_.back();
        frames_.pop_back();
        const size_t target = frame.slots ? frame.slots - 1 : 0;
        if (stack_.empty()) {
            stack_.emplace_back();
        } else if (target < stack_.size() - 1) {
            stack_[target] = std::move(stack_.back());
            while (stack_.size() > target + 1) stack_.pop_back();
        }
        ip = frame.return_ip;
        return true;
    };

    auto duplicate = [&]() { Value value = stack_at(0); push(std::move(value)); };
    auto swap_top = [&]() {
        if (stack_.size() < 2) throw std::runtime_error("stack underflow in swap");
        std::iter_swap(stack_.end() - 1, stack_.end() - 2);
    };
    auto snapshot = [&]() {
        auto items = iteration_snapshot(pop());
        push(Value(std::make_shared<std::vector<Value>>(std::move(items))));
    };
    auto make_moved = [&]() { push(Value::make_moved(pop().as_string())); };
    auto assert_declared_type = [&]() {
        const auto name = pop().as_string();
        const auto type = pop().as_string();
        const auto& value = stack_at(0);
        if (!declared_type_accepts(type, value)) {
            throw std::runtime_error("Type error: variable '" + name + "' of declared type " +
                type + " cannot be assigned value of type " + value.type_name());
        }
    };

    // ─── Computed Goto (Direct Threaded Code) ───────────────────────────
    // On GCC/Clang, replace the switch dispatch with a jump table of label
    // addresses.  Each opcode handler ends with DISPATCH() which reads the
    // next bytecode and jumps directly to the handler — eliminating the
    // branch-predictor overhead of the central switch.  MSVC falls back to
    // the classic switch loop.
    //
    // Benchmark: ~20-35 % faster opcode dispatch on hot loops vs switch.
    // ────────────────────────────────────────────────────────────────────

#if !defined(RAVEN_FORCE_SWITCH_DISPATCH) && (defined(__GNUC__) || defined(__clang__))
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
    // --- Direct Threaded Code (GCC / Clang) ---
    static constexpr void* dispatch_table[] = {
        &&op_Constant,       // 0
        &&op_ConstantLong,   // 1
        &&op_Nil,            // 2
        &&op_True,           // 3
        &&op_False,          // 4
        &&op_Add,            // 5
        &&op_Subtract,       // 6
        &&op_Multiply,       // 7
        &&op_Divide,         // 8
        &&op_Modulo,         // 9
        &&op_Equal,          // 10
        &&op_NotEqual,       // 11
        &&op_Greater,        // 12
        &&op_GreaterEqual,   // 13
        &&op_Less,           // 14
        &&op_LessEqual,      // 15
        &&op_Not,            // 16
        &&op_Negate,         // 17
        &&op_Print,          // 18
        &&op_Println,        // 19
        &&op_Pop,            // 20
        &&op_DefineGlobal,   // 21
        &&op_DefineGlobalLong, // 22
        &&op_GetGlobal,      // 23
        &&op_GetGlobalLong,  // 24
        &&op_SetGlobal,      // 25
        &&op_SetGlobalLong,  // 26
        &&op_GetLocal,       // 27
        &&op_SetLocal,       // 28
        &&op_JumpIfFalse,    // 29
        &&op_JumpIfNotNil,   // 30
        &&op_Jump,           // 31
        &&op_Loop,           // 32
        &&op_BuildArray,     // 33
        &&op_BuildMap,       // 34
        &&op_IndexGet,       // 35
        &&op_IndexSet,       // 36
        &&op_Length,         // 37
        &&op_ArrayPush,      // 38
        &&op_ArrayPop,       // 39
        &&op_ArrayReverse,   // 40
        &&op_MapKeys,        // 41
        &&op_MapValues,      // 42
        &&op_MapHasKey,      // 43
        &&op_TypeOf,         // 44
        &&op_ToString,       // 45
        &&op_ToNumber,       // 46
        &&op_Slice,          // 47
        &&op_CheckType,      // 48
        &&op_Call,           // 49
        &&op_Return,         // 50
        &&op_CheckTypeLong,  // 51
        &&op_BuildArrayLong, // 52
        &&op_BuildMapLong,   // 53
        &&op_Dup,           // 54
        &&op_Swap,          // 55
        &&op_IterationSnapshot, // 56
        &&op_MakeMoved,      // 57
        &&op_AssertDeclaredType, // 58
        &&op_IndexGetOptional, // 59
        &&op_PropertyGet, // 60
        &&op_PropertyGetOptional, // 61
        &&op_PropertySet, // 62
        &&op_SliceChecked, // 63
        &&op_CallCore, // 64
        &&op_MakeClosure, // 65
        &&op_GetUpvalue, // 66
        &&op_SetUpvalue, // 67
        &&op_RebindLocal, // 68
        &&op_ArrayAppend, // 69
        &&op_ArraySpread, // 70
        &&op_MapInsert, // 71
        &&op_MapSpread, // 72
        &&op_DestructureArrayGet, // 73
        &&op_DestructureMapGet, // 74
        &&op_CheckTypeValue, // 75
    };

#define DISPATCH()                                      \
    do {                                                \
        if (ip >= chunk.code.size()) goto vm_exit_ok;   \
        goto *dispatch_table[chunk.code[ip++]];         \
    } while (false)

    try {
        DISPATCH();

    op_Constant: {
        {
        
                        stack_.push_back(read_constant());
        }
        DISPATCH();
    }

    op_ConstantLong: {
        {
        
                        stack_.push_back(read_constant_long());
        }
        DISPATCH();
    }

    op_Nil: push(Value()); DISPATCH();

    op_True: push(Value(true)); DISPATCH();

    op_False: push(Value(false)); DISPATCH();

    op_Add:
        binary(add);
        DISPATCH();

    op_Subtract:
        binary([](const Value& a, const Value& b) { return a.as_number() - b.as_number(); });
        DISPATCH();

    op_Multiply:
        binary([](const Value& a, const Value& b) { return a.as_number() * b.as_number(); });
        DISPATCH();

    op_Divide:
        binary(divide);
        DISPATCH();

    op_Modulo:
        binary(modulo);
        DISPATCH();

    op_Equal:
        binary([](const Value& a, const Value& b) { return a == b; });
        DISPATCH();

    op_NotEqual:
        binary([](const Value& a, const Value& b) { return a != b; });
        DISPATCH();

    op_Greater:
        binary(compare_greater);
        DISPATCH();

    op_GreaterEqual:
        binary(compare_greater_equal);
        DISPATCH();

    op_Less:
        binary(compare_less);
        DISPATCH();

    op_LessEqual:
        binary(compare_less_equal);
        DISPATCH();

    op_Not: push(Value(!pop().is_truthy())); DISPATCH();

    op_Negate: push(Value(-pop().as_number())); DISPATCH();

    op_Print: {
        {
        
                        Value val = pop();
                        out_ << val.to_string();
                        out_.flush();
        }
        DISPATCH();
    }

    op_Println: {
        {
        
                        Value val = pop();
                        out_ << val.to_string() << "\n";
                        out_.flush();
        }
        DISPATCH();
    }

    op_Pop: discard(); DISPATCH();
    op_Dup: duplicate(); DISPATCH();
    op_Swap: swap_top(); DISPATCH();
    op_IterationSnapshot: snapshot(); DISPATCH();
    op_MakeMoved: make_moved(); DISPATCH();
    op_AssertDeclaredType: assert_declared_type(); DISPATCH();

    op_DefineGlobal: {
        {
        
                        const auto& name = read_constant().as_string();
                        globals_[name] = pop();
        }
        DISPATCH();
    }

    op_DefineGlobalLong: {
        {
        
                        const auto& name = read_constant_long().as_string();
                        globals_[name] = pop();
        }
        DISPATCH();
    }

    op_GetGlobal:
        load(global(read_byte()));
        DISPATCH();

    op_GetGlobalLong:
        load(global(read_long_index()));
        DISPATCH();

    op_SetGlobal:
        store(global(read_byte()));
        DISPATCH();

    op_SetGlobalLong:
        store(global(read_long_index()));
        DISPATCH();

    op_GetLocal: {
        {
        
                        uint8_t slot = read_byte();
                        load(local_value(slot));
        }
        DISPATCH();
    }

    op_SetLocal: {
        {
        
                        uint8_t slot = read_byte();
                        store(local_value(slot));
        }
        DISPATCH();
    }

    op_JumpIfFalse: {
        {
        
                        uint16_t offset = read_short();
                        if (!stack_at(0).is_truthy()) {
                            ip += offset;
                        }
        }
        DISPATCH();
    }

    op_JumpIfNotNil: {
        {
        
                        uint16_t offset = read_short();
                        if (!stack_at(0).is_nil()) {
                            ip += offset;
                        }
        }
        DISPATCH();
    }

    op_Jump: {
        {
        
                        uint16_t offset = read_short();
                        ip += offset;
        }
        DISPATCH();
    }

    op_Loop:
        loop_back();
        DISPATCH();

    op_BuildArray:
        build_array(read_byte());
        DISPATCH();

    op_BuildArrayLong:
        build_array(read_long_index());
        DISPATCH();

    op_BuildMap:
        build_map(read_byte());
        DISPATCH();

    op_BuildMapLong:
        build_map(read_long_index());
        DISPATCH();

    op_IndexGet:
        binary(index_get);
        DISPATCH();

    op_IndexGetOptional: binary(index_get_optional); DISPATCH();
    op_PropertyGet: binary(property_get); DISPATCH();
    op_PropertyGetOptional: binary(property_get_optional); DISPATCH();
    op_IndexSet: index_set(false); DISPATCH();
    op_PropertySet: index_set(true); DISPATCH();

    op_Length: {
        push(builtin::length(pop()));
        DISPATCH();
    }

    op_ArrayPush: {
        // Computed goto does not unwind C++ automatic objects. End the
        // lifetime of popped Values before transferring to another opcode.
        {
            Value value=pop();Value arr=pop();push(builtin::array_push(arr,value));
        }
        DISPATCH();
    }

    op_ArrayPop: {
        push(builtin::array_pop(pop()));
        DISPATCH();
    }

    op_ArrayReverse: {
        push(builtin::array_reverse(pop()));
        DISPATCH();
    }

    op_MapKeys: {
        push(builtin::map_keys(pop()));
        DISPATCH();
    }

    op_MapValues: {
        push(builtin::map_values(pop()));
        DISPATCH();
    }

    op_MapHasKey: {
        {
            Value key=pop();Value map=pop();push(builtin::map_contains(map,key));
        }
        DISPATCH();
    }

    op_TypeOf: {
        push(Value(pop().type_name()));
        DISPATCH();
    }

    op_ToString: {
        {
        
                        Value val = pop();
                        push(Value(val.to_string()));
        }
        DISPATCH();
    }

    op_ToNumber: {
        {
        
                        Value val = pop();
                        push(convert_number(val));
        }
        DISPATCH();
    }

    op_Slice: slice(-1); DISPATCH();
    op_SliceChecked: slice(read_byte()); DISPATCH();

    op_CheckType:
        check_type(read_byte());
        DISPATCH();

    op_CheckTypeLong:
        check_type(read_long_index());
        DISPATCH();
    op_CheckTypeValue: check_type_value(); DISPATCH();

    op_Call: perform_call(read_byte(),std::nullopt); DISPATCH();
    op_CallCore: call_core(read_byte()); DISPATCH();
    op_MakeClosure: make_closure(); DISPATCH();
    op_GetUpvalue: load(upvalue_cell(read_byte())->value()); DISPATCH();
    op_SetUpvalue: store(upvalue_cell(read_byte())->value()); DISPATCH();
    op_RebindLocal: store(local_slot(read_byte())); DISPATCH();
    op_ArrayAppend: array_append(false); DISPATCH();
    op_ArraySpread: array_append(true); DISPATCH();
    op_MapInsert: map_insert(); DISPATCH();
    op_MapSpread: map_spread(); DISPATCH();
    op_DestructureArrayGet: destructure_load(destructure_array_get); DISPATCH();
    op_DestructureMapGet: destructure_load(destructure_map_get); DISPATCH();

    op_Return:
        if (!return_to_caller()) return InterpretResult::Ok;
        DISPATCH();

vm_exit_ok:;
    } catch (const std::exception& e) {
        return fail(e.what());
    }

#undef DISPATCH
#pragma GCC diagnostic pop
#else
    // --- Fallback: classic switch dispatch (MSVC and other compilers) ---
    try {
        while (ip < chunk.code.size()) {
            auto instruction = static_cast<OpCode>(read_byte());

            switch (instruction) {
            case OpCode::Constant: {
                stack_.push_back(read_constant());
                break;
            }
            case OpCode::ConstantLong: {
                stack_.push_back(read_constant_long());
                break;
            }
            case OpCode::Nil: push(Value()); break;
            case OpCode::True: push(Value(true)); break;
            case OpCode::False: push(Value(false)); break;

            case OpCode::Add:
                binary(add);
                break;
            case OpCode::Subtract:
                binary([](const Value& a, const Value& b) { return a.as_number() - b.as_number(); });
                break;
            case OpCode::Multiply:
                binary([](const Value& a, const Value& b) { return a.as_number() * b.as_number(); });
                break;
            case OpCode::Divide:
                binary(divide);
                break;
            case OpCode::Modulo:
                binary(modulo);
                break;
            case OpCode::Equal:
                binary([](const Value& a, const Value& b) { return a == b; });
                break;
            case OpCode::NotEqual:
                binary([](const Value& a, const Value& b) { return a != b; });
                break;
            case OpCode::Greater:
                binary(compare_greater);
                break;
            case OpCode::GreaterEqual:
                binary(compare_greater_equal);
                break;
            case OpCode::Less:
                binary(compare_less);
                break;
            case OpCode::LessEqual:
                binary(compare_less_equal);
                break;
            case OpCode::Not:
                push(Value(!pop().is_truthy()));
                break;
            case OpCode::Negate:
                push(Value(-pop().as_number()));
                break;
            case OpCode::Print: {
                Value val = pop();
                out_ << val.to_string();
                out_.flush();
                break;
            }
            case OpCode::Println: {
                Value val = pop();
                out_ << val.to_string() << "\n";
                out_.flush();
                break;
            }
            case OpCode::Pop: discard(); break;
            case OpCode::Dup: duplicate(); break;
            case OpCode::Swap: swap_top(); break;
            case OpCode::IterationSnapshot: snapshot(); break;
            case OpCode::MakeMoved: make_moved(); break;
            case OpCode::AssertDeclaredType: assert_declared_type(); break;
            case OpCode::DefineGlobal: {
                const auto& name = read_constant().as_string();
                globals_[name] = pop();
                break;
            }
            case OpCode::DefineGlobalLong: {
                const auto& name = read_constant_long().as_string();
                globals_[name] = pop();
                break;
            }
            case OpCode::GetGlobal:
                load(global(read_byte()));
                break;
            case OpCode::GetGlobalLong:
                load(global(read_long_index()));
                break;
            case OpCode::SetGlobal:
                store(global(read_byte()));
                break;
            case OpCode::SetGlobalLong:
                store(global(read_long_index()));
                break;
            case OpCode::GetLocal: {
                uint8_t slot = read_byte();
                load(local_value(slot));
                break;
            }
            case OpCode::SetLocal: {
                uint8_t slot = read_byte();
                store(local_value(slot));
                break;
            }
            case OpCode::JumpIfFalse: {
                uint16_t offset = read_short();
                if (!stack_at(0).is_truthy()) {
                    ip += offset;
                }
                break;
            }
            case OpCode::JumpIfNotNil: {
                uint16_t offset = read_short();
                if (!stack_at(0).is_nil()) {
                    ip += offset;
                }
                break;
            }
            case OpCode::Jump: {
                uint16_t offset = read_short();
                ip += offset;
                break;
            }
            case OpCode::Loop:
                loop_back();
                break;
            case OpCode::BuildArray:
                build_array(read_byte());
                break;
            case OpCode::BuildArrayLong:
                build_array(read_long_index());
                break;
            case OpCode::BuildMap:
                build_map(read_byte());
                break;
            case OpCode::BuildMapLong:
                build_map(read_long_index());
                break;
            case OpCode::IndexGet:
                binary(index_get);
                break;
            case OpCode::IndexGetOptional: binary(index_get_optional); break;
            case OpCode::PropertyGet: binary(property_get); break;
            case OpCode::PropertyGetOptional: binary(property_get_optional); break;
            case OpCode::IndexSet: index_set(false); break;
            case OpCode::PropertySet: index_set(true); break;
            case OpCode::Length: {
                push(builtin::length(pop()));
                break;
            }
            case OpCode::ArrayPush: {
                Value value=pop();Value arr=pop();push(builtin::array_push(arr,value));
                break;
            }
            case OpCode::ArrayPop: {
                push(builtin::array_pop(pop()));
                break;
            }
            case OpCode::ArrayReverse: {
                push(builtin::array_reverse(pop()));
                break;
            }
            case OpCode::MapKeys: {
                push(builtin::map_keys(pop()));
                break;
            }
            case OpCode::MapValues: {
                push(builtin::map_values(pop()));
                break;
            }
            case OpCode::MapHasKey: {
                Value key=pop();Value map=pop();push(builtin::map_contains(map,key));
                break;
            }
            case OpCode::TypeOf: {
                push(Value(pop().type_name()));
                break;
            }
            case OpCode::ToString: {
                Value val = pop();
                push(Value(val.to_string()));
                break;
            }
            case OpCode::ToNumber: {
                Value val = pop();
                push(convert_number(val));
                break;
            }
            case OpCode::Slice: slice(-1); break;
            case OpCode::SliceChecked: slice(read_byte()); break;
            case OpCode::CheckType:
                check_type(read_byte());
                break;
            case OpCode::CheckTypeLong:
                check_type(read_long_index());
                break;
            case OpCode::CheckTypeValue: check_type_value(); break;
            case OpCode::Call: perform_call(read_byte(),std::nullopt); break;
            case OpCode::CallCore: call_core(read_byte()); break;
            case OpCode::MakeClosure: make_closure(); break;
            case OpCode::GetUpvalue: load(upvalue_cell(read_byte())->value()); break;
            case OpCode::SetUpvalue: store(upvalue_cell(read_byte())->value()); break;
            case OpCode::RebindLocal: store(local_slot(read_byte())); break;
            case OpCode::ArrayAppend: array_append(false); break;
            case OpCode::ArraySpread: array_append(true); break;
            case OpCode::MapInsert: map_insert(); break;
            case OpCode::MapSpread: map_spread(); break;
            case OpCode::DestructureArrayGet: destructure_load(destructure_array_get); break;
            case OpCode::DestructureMapGet: destructure_load(destructure_map_get); break;
            case OpCode::Return:
                if (!return_to_caller()) return InterpretResult::Ok;
                break;
        }
    }
    } catch (const std::exception& e) {
        return fail(e.what());
    }
#endif // threaded vs switch dispatch

    return InterpretResult::Ok;
}

} // namespace raven
