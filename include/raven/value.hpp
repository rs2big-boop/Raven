#pragma once

#include <cmath>
#include <functional>
#include <memory>
#include <sstream>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

#include "raven/gc_hook.hpp"

namespace raven {

class Interpreter;

struct Nil {};

// Sentinel type for a variable that has been moved-out of.
// Once a value is Moved, any attempt to use it throws a RuntimeError.
struct Moved {
    std::string var_name; // for helpful error messages
};

class Callable;
class Value;

using ArrayPtr = std::shared_ptr<std::vector<Value>>;
using MapPtr = std::shared_ptr<std::unordered_map<std::string, Value>>;

// Optional compact layout. Strings and move diagnostics are immutable through
// Value's public API, so copies can safely share their backing storage.
#ifdef RAVEN_COMPACT_VALUES
using StringStorage = std::shared_ptr<const std::string>;
using MovedStorage = std::shared_ptr<const Moved>;
#else
using StringStorage = std::string;
using LargeString = std::shared_ptr<const std::string>;
using MovedStorage = Moved;
#endif

using ValueBase = std::variant<
    Nil,
    bool,
    double,
    StringStorage,
    std::shared_ptr<Callable>,
    ArrayPtr,
    MapPtr,
    MovedStorage
#ifndef RAVEN_COMPACT_VALUES
    , LargeString
#endif
>;

class Value {
public:
    Value() : data_(Nil{}) {}
    Value(Nil) : data_(Nil{}) {}
    Value(bool b) : data_(b) {}
    Value(double d) : data_(d) {}
    Value(int i) : data_(static_cast<double>(i)) {}
#ifdef RAVEN_COMPACT_VALUES
    Value(std::string s) : data_(std::make_shared<const std::string>(std::move(s))) {}
#else
    // Keep short strings inline. Large immutable payloads can cross VM stack
    // slots, globals and call boundaries without copying the bytes.
    Value(std::string s) : data_(s.size() >= 4096
        ? ValueBase(std::make_shared<const std::string>(std::move(s)))
        : ValueBase(std::move(s))) {}
#endif
    Value(const char* s) : Value(std::string(s)) {}
    Value(std::shared_ptr<Callable> c) : data_(std::move(c)) {}
    Value(ArrayPtr arr) : data_(std::move(arr)) {
        gc::track_array_auto(std::get<ArrayPtr>(data_));
    }
    Value(MapPtr m) : data_(std::move(m)) {
        gc::track_map_auto(std::get<MapPtr>(data_));
    }
    // Construct a Moved-sentinel Value (used by the `move` operator)
    static Value make_moved(std::string var_name) {
        Value v;
#ifdef RAVEN_COMPACT_VALUES
        v.data_ = std::make_shared<const Moved>(Moved{std::move(var_name)});
#else
        v.data_ = Moved{std::move(var_name)};
#endif
        return v;
    }

    bool is_nil() const { return std::holds_alternative<Nil>(data_); }
    bool is_bool() const { return std::holds_alternative<bool>(data_); }
    bool is_number() const { return std::holds_alternative<double>(data_); }
    bool is_string() const {
#ifndef RAVEN_COMPACT_VALUES
        if (std::holds_alternative<LargeString>(data_)) return true;
#endif
        return std::holds_alternative<StringStorage>(data_);
    }
    bool is_callable() const { return std::holds_alternative<std::shared_ptr<Callable>>(data_); }
    bool is_array() const { return std::holds_alternative<ArrayPtr>(data_); }
    bool is_map() const { return std::holds_alternative<MapPtr>(data_); }
    bool is_moved() const { return std::holds_alternative<MovedStorage>(data_); }

#ifdef RAVEN_COMPACT_VALUES
    const Moved& as_moved() const {
        const auto& value = std::get<MovedStorage>(data_);
        if (!value) throw std::bad_variant_access();
        return *value;
    }
    const std::string& as_string() const {
        const auto& value = std::get<StringStorage>(data_);
        if (!value) throw std::bad_variant_access();
        return *value;
    }
#else
    const Moved& as_moved() const { return std::get<Moved>(data_); }
    const std::string& as_string() const {
        if (auto* direct = std::get_if<std::string>(&data_)) return *direct;
        const auto& value = std::get<LargeString>(data_);
        if (!value) throw std::bad_variant_access();
        return *value;
    }
#endif

    bool as_bool() const { return std::get<bool>(data_); }
    double as_number() const { return std::get<double>(data_); }
    std::shared_ptr<Callable> as_callable() const { return std::get<std::shared_ptr<Callable>>(data_); }
    ArrayPtr as_array() const { return std::get<ArrayPtr>(data_); }
    MapPtr as_map() const { return std::get<MapPtr>(data_); }

    std::string type_name() const {
        if (is_nil()) return "nil";
        if (is_bool()) return "bool";
        if (is_number()) return "number";
        if (is_string()) return "string";
        if (is_callable()) return "function";
        if (is_array()) return "array";
        if (is_map()) return "map";
        if (is_moved()) return "<moved>";
        return "unknown";
    }

    bool is_truthy() const {
        if (is_nil()) return false;
        if (is_moved()) return false;
        if (is_bool()) return as_bool();
        if (is_number()) return as_number() != 0.0;
        if (is_string()) return !as_string().empty();
        if (is_array()) return !as_array()->empty();
        if (is_map()) return !as_map()->empty();
        return true;
    }

    std::string to_string() const {
        if (is_nil()) return "nil";
        if (is_bool()) return as_bool() ? "true" : "false";
        if (is_number()) {
            double n = as_number();
            // A finite integral double can still exceed signed 64-bit range.
            // Convert only when representable; larger values use decimal formatting below.
            if (std::isfinite(n) && std::floor(n) == n &&
                n >= -9223372036854775808.0 && n < 9223372036854775808.0) {
                return std::to_string(static_cast<long long>(n));
            }
            std::string s = std::to_string(n);
            s.erase(s.find_last_not_of('0') + 1, std::string::npos);
            if (s.back() == '.') s.pop_back();
            return s;
        }
        if (is_string()) return as_string();
        if (is_moved()) return "<moved:" + as_moved().var_name + ">";
        if (is_array()) {
            const auto& vec = *as_array();
            std::string res = "[";
            for (size_t i = 0; i < vec.size(); ++i) {
                if (vec[i].is_string()) {
                    res += "\"" + vec[i].as_string() + "\"";
                } else {
                    res += vec[i].to_string();
                }
                if (i + 1 < vec.size()) res += ", ";
            }
            res += "]";
            return res;
        }
        if (is_map()) {
            const auto& m = *as_map();
            std::string res = "{";
            size_t idx = 0;
            for (const auto& [k, v] : m) {
                res += "\"" + k + "\": ";
                if (v.is_string()) {
                    res += "\"" + v.as_string() + "\"";
                } else {
                    res += v.to_string();
                }
                if (++idx < m.size()) res += ", ";
            }
            res += "}";
            return res;
        }
        return "<callable>";
    }

    bool operator==(const Value& other) const {
        if (data_.index() != other.data_.index()) return false;
        if (is_nil()) return true;
        if (is_bool()) return as_bool() == other.as_bool();
        if (is_number()) return as_number() == other.as_number();
        if (is_string()) return as_string() == other.as_string();
        if (is_array()) {
            const auto& a = *as_array();
            const auto& b = *other.as_array();
            if (a.size() != b.size()) return false;
            for (size_t i = 0; i < a.size(); ++i) {
                if (a[i] != b[i]) return false;
            }
            return true;
        }
        if (is_map()) {
            const auto& a = *as_map();
            const auto& b = *other.as_map();
            if (a.size() != b.size()) return false;
            for (const auto& [k, v] : a) {
                auto it = b.find(k);
                if (it == b.end() || it->second != v) return false;
            }
            return true;
        }
        return false;
    }

    bool operator!=(const Value& other) const {
        return !(*this == other);
    }

private:
    ValueBase data_;
};

class Callable {
public:
    virtual ~Callable() = default;
    virtual int arity() const = 0;
    virtual int min_arity() const { return arity(); }
    virtual Value call(Interpreter& interpreter, const std::vector<Value>& arguments) = 0;
    virtual std::string to_string() const = 0;
};

} // namespace raven
