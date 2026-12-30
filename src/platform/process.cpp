#include "raven/platform/process.hpp"

#include <iostream>

#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <cstring>
#include <spawn.h>
#include <sys/wait.h>
extern char** environ;
#endif

namespace raven::platform {

#ifdef _WIN32
// CreateProcess takes a command line; encode each argument according to the
// Windows C runtime's argv parsing rules (including trailing backslashes).
static std::string quote_argument(const std::string& argument) {
    std::string quoted = "\"";
    size_t backslashes = 0;
    for (char ch : argument) {
        if (ch == '\\') {
            ++backslashes;
        } else {
            quoted.append(ch == '"' ? backslashes * 2 + 1 : backslashes, '\\');
            backslashes = 0;
            quoted += ch;
        }
    }
    quoted.append(backslashes * 2, '\\');
    quoted += '"';
    return quoted;
}
#endif

int run_process(const std::string& executable, const std::vector<std::string>& arguments) {
#ifdef _WIN32
    std::string command = quote_argument(executable);
    for (const auto& argument : arguments) {
        command += " " + quote_argument(argument);
    }
    STARTUPINFOA startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessA(nullptr, command.data(), nullptr, nullptr, TRUE, 0,
                        nullptr, nullptr, &startup, &process)) {
        std::cerr << "Error: Could not launch '" << executable
                  << "' (Windows error " << GetLastError() << ").\n";
        return 1;
    }
    CloseHandle(process.hThread);
    DWORD exit_code = 1;
    if (WaitForSingleObject(process.hProcess, INFINITE) == WAIT_OBJECT_0) {
        GetExitCodeProcess(process.hProcess, &exit_code);
    }
    CloseHandle(process.hProcess);
    return static_cast<int>(exit_code);
#else
    std::vector<char*> argv;
    argv.reserve(arguments.size() + 2);
    argv.push_back(const_cast<char*>(executable.c_str()));
    for (const auto& argument : arguments) {
        argv.push_back(const_cast<char*>(argument.c_str()));
    }
    argv.push_back(nullptr);

    pid_t child;
    const int error = posix_spawnp(&child, executable.c_str(), nullptr, nullptr,
                                   argv.data(), environ);
    if (error != 0) {
        std::cerr << "Error: Could not launch '" << executable << "': "
                  << std::strerror(error) << ".\n";
        return 1;
    }
    int status;
    while (waitpid(child, &status, 0) == -1) {
        if (errno != EINTR) return 1;
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return 1;
#endif
}

} // namespace raven::platform
