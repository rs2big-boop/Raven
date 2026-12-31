#include "raven/platform/process.hpp"

#include <iostream>

#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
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

int run_process(const std::string& executable, const std::vector<std::string>& arguments,
                const std::string& stdout_path) {
#ifdef _WIN32
    std::string command = quote_argument(executable);
    for (const auto& argument : arguments) {
        command += " " + quote_argument(argument);
    }
    STARTUPINFOA startup{};
    startup.cb = sizeof(startup);
    HANDLE output = INVALID_HANDLE_VALUE;
    if (!stdout_path.empty()) {
        SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
        output = CreateFileA(stdout_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                             &security, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (output == INVALID_HANDLE_VALUE) {
            std::cerr << "Error: Could not capture process output: " << GetLastError() << "\n";
            return 1;
        }
        startup.dwFlags |= STARTF_USESTDHANDLES;
        startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
        startup.hStdOutput = output;
    }
    PROCESS_INFORMATION process{};
    if (!CreateProcessA(nullptr, command.data(), nullptr, nullptr, TRUE, 0,
                        nullptr, nullptr, &startup, &process)) {
        const auto error = GetLastError();
        if (output != INVALID_HANDLE_VALUE) CloseHandle(output);
        std::cerr << "Error: Could not launch '" << executable
                  << "' (Windows error " << error << ").\n";
        return 1;
    }
    if (output != INVALID_HANDLE_VALUE) CloseHandle(output);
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

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_t* action_ptr = nullptr;
    if (!stdout_path.empty()) {
        if (posix_spawn_file_actions_init(&actions) != 0) return 1;
        const int error = posix_spawn_file_actions_addopen(
            &actions, STDOUT_FILENO, stdout_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (error != 0) {
            posix_spawn_file_actions_destroy(&actions);
            return 1;
        }
        action_ptr = &actions;
    }
    pid_t child;
    const int error = posix_spawnp(&child, executable.c_str(), action_ptr, nullptr,
                                   argv.data(), environ);
    if (action_ptr) posix_spawn_file_actions_destroy(action_ptr);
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
