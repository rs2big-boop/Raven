#pragma once

#include <algorithm>
#include <array>
#include <limits>
#include <string_view>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include "raven/token.hpp"
#include "raven/value.hpp"

namespace raven {

struct StackFrame {
    std::string function_name;
    size_t line = 0;
    size_t column = 0;
};

class RuntimeError : public std::runtime_error {
public:
    RuntimeError(Token token, const std::string& message, std::vector<StackFrame> stack_trace = {})
        : std::runtime_error(message), token_(std::move(token)), stack_trace_(std::move(stack_trace)) {}

    const Token& token() const { return token_; }
    const std::vector<StackFrame>& stack_trace() const { return stack_trace_; }
    void set_stack_trace(std::vector<StackFrame> trace) { stack_trace_ = std::move(trace); }

private:
    Token token_;
    std::vector<StackFrame> stack_trace_;
};

// Exact public helper, one row rather than a quadratic matrix.
inline int levenshtein_distance(const std::string& s1,const std::string& s2){
    std::string_view a(s1),b(s2);
    if(a.size()<b.size())std::swap(a,b);
    if(a.size()>static_cast<std::size_t>(std::numeric_limits<int>::max()))return std::numeric_limits<int>::max();
    std::vector<int> row(b.size()+1);
    for(std::size_t j=0;j<=b.size();++j)row[j]=static_cast<int>(j);
    for(std::size_t i=1;i<=a.size();++i){
        int diagonal=row[0];row[0]=static_cast<int>(i);
        for(std::size_t j=1;j<=b.size();++j){
            const int previous=row[j];
            row[j]=a[i-1]==b[j-1]?diagonal:1+std::min({previous,row[j-1],diagonal});
            diagonal=previous;
        }
    }
    return row.back();
}

// Suggestions only care about distances up to three. Reject length
// differences first, trim equal ends, then use two seven-cell bands.
// No heap allocation or quadratic work for long malformed identifiers.
inline int bounded_name_distance(std::string_view a,std::string_view b,int limit=3){
    limit=std::clamp(limit,0,3);
    const int outside=limit+1;
    const auto k=static_cast<std::size_t>(limit);
    if((a.size()>b.size()?a.size()-b.size():b.size()-a.size())>k)return outside;
    while(!a.empty()&&!b.empty()&&a.front()==b.front()){a.remove_prefix(1);b.remove_prefix(1);}
    while(!a.empty()&&!b.empty()&&a.back()==b.back()){a.remove_suffix(1);b.remove_suffix(1);}
    if(a.empty()||b.empty()){
        const auto left=std::max(a.size(),b.size());
        return left<=k?static_cast<int>(left):outside;
    }
    std::array<int,7> previous{},current{};
    std::size_t prev_lo=0,prev_hi=std::min(k,b.size());
    for(std::size_t j=0;j<=prev_hi;++j)previous[j]=static_cast<int>(j);
    for(std::size_t i=1;i<=a.size();++i){
        const std::size_t lo=i>k?i-k:0,hi=std::min(b.size(),i+k);
        if(lo>hi)return outside;
        int best=outside;
        for(std::size_t j=lo;j<=hi;++j){
            int value=outside;
            if(j==0)value=static_cast<int>(i);
            else{
                const auto up=j>=prev_lo&&j<=prev_hi?previous[j-prev_lo]:outside;
                const auto diag=j-1>=prev_lo&&j-1<=prev_hi?previous[j-1-prev_lo]:outside;
                const auto left=j>lo?current[j-1-lo]:outside;
                value=std::min({outside,up+1,left+1,diag+(a[i-1]!=b[j-1])});
            }
            current[j-lo]=value;best=std::min(best,value);
        }
        if(best>limit)return outside;
        previous.swap(current);prev_lo=lo;prev_hi=hi;
    }
    return b.size()>=prev_lo&&b.size()<=prev_hi?previous[b.size()-prev_lo]:outside;
}

class Environment : public std::enable_shared_from_this<Environment> {
public:
    Environment() = default;
    explicit Environment(std::shared_ptr<Environment> enclosing)
        : enclosing_(std::move(enclosing)) {}

    void define(const std::string& name, Value value) {
        std::unique_lock<std::shared_mutex> lock(mutex_);
        values_[name] = std::move(value);
    }

    Value get(const Token& name) {
        {
            std::shared_lock<std::shared_mutex> lock(mutex_);
            auto it = values_.find(name.lexeme);
            if (it != values_.end()) {
                return it->second;
            }
        }

        if (enclosing_ != nullptr) {
            return enclosing_->get(name);
        }

        // Variable not found in any scope; find closest suggestion
        std::string suggestion = find_closest_name(name.lexeme);
        std::string msg = "Undefined variable '" + name.lexeme + "'.";
        if (!suggestion.empty()) {
            msg += " Did you mean '" + suggestion + "'?";
        }
        throw RuntimeError(name, msg);
    }

    // Direct lookup for optional local metadata, without constructing
    // undefined-variable diagnostics or copying the whole environment.
    std::optional<Value> find_local(const std::string& name) const {
        std::shared_lock<std::shared_mutex> lock(mutex_);
        const auto it=values_.find(name);
        if(it==values_.end())return std::nullopt;
        return it->second;
    }

    void assign(const Token& name, Value value) {
        {
            std::unique_lock<std::shared_mutex> lock(mutex_);
            auto it = values_.find(name.lexeme);
            if (it != values_.end()) {
                it->second = std::move(value);
                return;
            }
        }

        if (enclosing_ != nullptr) {
            enclosing_->assign(name, std::move(value));
            return;
        }

        std::string suggestion = find_closest_name(name.lexeme);
        std::string msg = "Undefined variable '" + name.lexeme + "'.";
        if (!suggestion.empty()) {
            msg += " Did you mean '" + suggestion + "'?";
        }
        throw RuntimeError(name, msg);
    }

    std::shared_ptr<Environment> enclosing() const { return enclosing_; }

    std::unordered_map<std::string, Value> values() const {
        std::shared_lock<std::shared_mutex> lock(mutex_);
        return values_;
    }

    template <typename Fn>
    void scan_values(Fn&& fn) const {
        // The visitor can follow a closure back into this environment.
        // Do not hold a non-recursive shared_mutex during that traversal.
        const auto snapshot = values();
        for (const auto& [k, v] : snapshot) {
            fn(v);
        }
        if (enclosing_ != nullptr) {
            enclosing_->scan_values(fn);
        }
    }

    void collect_names(std::vector<std::string>& out) const {
        {
            std::shared_lock<std::shared_mutex> lock(mutex_);
            for (const auto& [k, _] : values_) {
                out.push_back(k);
            }
        }
        if (enclosing_ != nullptr) {
            enclosing_->collect_names(out);
        }
    }

    std::string find_closest_name(const std::string& target) const {
        std::string best_match;
        int min_dist=4;
        std::size_t depth=0,best_depth=std::numeric_limits<std::size_t>::max();
        const Environment* scope=this;
        std::shared_ptr<Environment> owner;
        while(scope){
            std::shared_ptr<Environment> next;
            {
                std::shared_lock<std::shared_mutex> lock(scope->mutex_);
                for(const auto& [candidate,_]:scope->values_){
                    const int d=bounded_name_distance(target,candidate,std::min(3,min_dist));
                    if(d<=3&&(d<min_dist||(d==min_dist&&depth==best_depth&&candidate<best_match))){
                        min_dist=d;best_match=candidate;best_depth=depth;
                    }
                }
                next=scope->enclosing_;
            }
            if(min_dist==0)break;
            owner=std::move(next);scope=owner.get();++depth;
        }
        return best_match;
    }

    void clear() {
        std::unique_lock<std::shared_mutex> lock(mutex_);
        values_.clear();
        enclosing_ = nullptr;
    }

private:
    mutable std::shared_mutex mutex_;
    std::unordered_map<std::string, Value> values_;
    std::shared_ptr<Environment> enclosing_ = nullptr;
};

} // namespace raven
