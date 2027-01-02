#pragma once

#include <locale>
#include <memory>
#include <regex>
#include <string>
#include <utility>

namespace raven::regexp {

// Keep at most one recently used small pattern per calling thread. Large
// patterns and brace quantifiers (potentially large compiled expansions)
// take the original non-retaining path. Never cache failed compilations.
namespace detail {
struct Entry {
    std::string pattern;
    std::locale locale;
    std::regex regex;
    Entry(const std::string& p,const std::locale& loc)
        :pattern(p),locale(loc){regex.imbue(loc);regex.assign(p);}
};
inline thread_local std::unique_ptr<Entry> last;
}

template<class Operation>
decltype(auto) use(const std::string& pattern,Operation&& operation) {
    if(pattern.size()>256||pattern.find('{')!=std::string::npos){
        const std::regex compiled(pattern);
        return std::forward<Operation>(operation)(compiled);
    }
    const std::locale current;
    auto& last=detail::last;
    if(!last||last->pattern!=pattern||last->locale!=current){
        // Compile first; an invalid pattern cannot change the previous entry.
        auto replacement=std::make_unique<detail::Entry>(pattern,current);
        last=std::move(replacement);
    }
    return std::forward<Operation>(operation)(last->regex);
}

inline bool search(const std::string& text,const std::string& pattern){
    return use(pattern,[&](const std::regex& compiled){return std::regex_search(text,compiled);});
}
inline std::string replace(const std::string& text,const std::string& pattern,
                           const std::string& replacement){
    return use(pattern,[&](const std::regex& compiled){return std::regex_replace(text,compiled,replacement);});
}

} // namespace raven::regexp
