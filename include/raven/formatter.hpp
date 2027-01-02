#pragma once

#include <cstddef>
#include <string>

namespace raven {

struct FormattingOptions {
    std::size_t tab_size=4;
    bool insert_spaces=true;
    // Zero retains the CLI's original unlimited output behavior.
    std::size_t max_output_bytes=0;
};

class Formatter {
public:
    static std::string format(const std::string& source);
    static std::string format(const std::string& source,const FormattingOptions& options);
};

} // namespace raven
