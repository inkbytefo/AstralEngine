#include "process_runner.hpp"

#include <array>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace astral::shader::detail {

#if defined(_WIN32)
namespace {

[[nodiscard]] std::wstring utf8_to_wide(std::string_view utf8) {
    if (utf8.empty()) {
        return {};
    }
    const int needed =
        MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), needed);
    return out;
}

[[nodiscard]] std::wstring quote_win_arg(std::wstring_view arg) {
    const bool needs_quotes =
        arg.empty() || arg.find_first_of(L" \t\n\v\"") != std::wstring_view::npos;
    if (!needs_quotes) {
        return std::wstring(arg);
    }
    std::wstring out;
    out.push_back(L'"');
    size_t backslashes = 0U;
    for (wchar_t ch : arg) {
        if (ch == L'\\') {
            ++backslashes;
        } else if (ch == L'"') {
            out.append(backslashes * 2U + 1U, L'\\');
            out.push_back(L'"');
            backslashes = 0U;
        } else {
            out.append(backslashes, L'\\');
            out.push_back(ch);
            backslashes = 0U;
        }
    }
    out.append(backslashes * 2U, L'\\');
    out.push_back(L'"');
    return out;
}

struct ProcAttrListGuard {
    std::vector<uint8_t> storage;
    HANDLE allow_list[1]{
        nullptr}; // Must outlive CreateProcessW (UpdateProcThreadAttribute stores pointer)
    LPPROC_THREAD_ATTRIBUTE_LIST list = nullptr;

    bool init(HANDLE inherit_handle) {
        SIZE_T attr_size = 0U;
        (void)InitializeProcThreadAttributeList(nullptr, 1U, 0U, &attr_size);
        if (attr_size == 0U) {
            return false;
        }
        storage.resize(attr_size);
        list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        if (!InitializeProcThreadAttributeList(list, 1U, 0U, &attr_size)) {
            list = nullptr;
            return false;
        }
        allow_list[0] = inherit_handle;
        if (!UpdateProcThreadAttribute(list, 0U, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, allow_list,
                                       sizeof(allow_list), nullptr, nullptr)) {
            DeleteProcThreadAttributeList(list);
            list = nullptr;
            return false;
        }
        return true;
    }

    ~ProcAttrListGuard() {
        if (list) {
            DeleteProcThreadAttributeList(list);
        }
    }
};

} // namespace

core::Result<ProcessResult> run_process(std::string_view executable,
                                        std::span<const std::string> args) {
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE read_pipe = nullptr;
    HANDLE write_pipe = nullptr;
    if (!CreatePipe(&read_pipe, &write_pipe, &sa, 0U)) {
        return core::Error::make(core::ErrorCode::IoError, "CreatePipe failed");
    }
    if (!SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0U)) {
        CloseHandle(read_pipe);
        CloseHandle(write_pipe);
        return core::Error::make(core::ErrorCode::IoError, "SetHandleInformation failed");
    }

    ProcAttrListGuard attr_list;
    if (!attr_list.init(write_pipe)) {
        CloseHandle(read_pipe);
        CloseHandle(write_pipe);
        return core::Error::make(core::ErrorCode::IoError,
                                 "InitializeProcThreadAttributeList failed");
    }

    std::wstring cmdline = quote_win_arg(utf8_to_wide(executable));
    for (const auto& a : args) {
        cmdline.push_back(L' ');
        cmdline += quote_win_arg(utf8_to_wide(a));
    }
    std::vector<wchar_t> cmd_buf(cmdline.begin(), cmdline.end());
    cmd_buf.push_back(L'\0');

    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdOutput = write_pipe;
    si.StartupInfo.hStdError = write_pipe;
    si.StartupInfo.hStdInput = INVALID_HANDLE_VALUE;
    si.lpAttributeList = attr_list.list;

    PROCESS_INFORMATION pi{};
    const std::wstring exe_w = utf8_to_wide(executable);
    const BOOL ok = CreateProcessW(exe_w.c_str(), cmd_buf.data(), nullptr, nullptr, TRUE,
                                   CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr,
                                   nullptr, &si.StartupInfo, &pi);
    CloseHandle(write_pipe);
    if (!ok) {
        CloseHandle(read_pipe);
        return core::Error::make(core::ErrorCode::IoError,
                                 "Failed to launch process: " + std::string(executable));
    }

    ProcessResult result{};
    std::array<char, 4096> chunk{};
    DWORD bytes_read = 0U;
    while (
        ReadFile(read_pipe, chunk.data(), static_cast<DWORD>(chunk.size()), &bytes_read, nullptr) &&
        bytes_read > 0U) {
        result.output.append(chunk.data(), static_cast<size_t>(bytes_read));
    }
    CloseHandle(read_pipe);

    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exit_code = 1U;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    result.exit_code = static_cast<int32_t>(exit_code);
    return result;
}
#else
core::Result<ProcessResult> run_process(std::string_view executable,
                                        std::span<const std::string> args) {
    int pipe_fds[2]{-1, -1};
    if (::pipe(pipe_fds) != 0) {
        return core::Error::make(core::ErrorCode::IoError, "pipe() failed");
    }
    // Set FD_CLOEXEC so sibling threads' concurrent forks never inherit this pipe (B3).
    (void)::fcntl(pipe_fds[0], F_SETFD, FD_CLOEXEC);
    (void)::fcntl(pipe_fds[1], F_SETFD, FD_CLOEXEC);

    // Prepare argv strictly before fork() to stay async-signal-safe in the child (B3).
    std::string exe_str(executable);
    std::vector<char*> argv;
    argv.reserve(args.size() + 2U);
    argv.push_back(exe_str.data());
    for (const auto& a : args) {
        argv.push_back(const_cast<char*>(a.c_str()));
    }
    argv.push_back(nullptr);

    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(pipe_fds[0]);
        ::close(pipe_fds[1]);
        return core::Error::make(core::ErrorCode::IoError, "fork() failed");
    }
    if (pid == 0) {
        ::close(pipe_fds[0]);
        while (::dup2(pipe_fds[1], STDOUT_FILENO) < 0 && errno == EINTR) {}
        while (::dup2(pipe_fds[1], STDERR_FILENO) < 0 && errno == EINTR) {}
        ::close(pipe_fds[1]);
        ::execvp(exe_str.c_str(), argv.data());
        ::_exit(127);
    }

    ::close(pipe_fds[1]);
    ProcessResult result{};
    std::array<char, 4096> chunk{};
    for (;;) {
        const ssize_t n = ::read(pipe_fds[0], chunk.data(), chunk.size());
        if (n > 0) {
            result.output.append(chunk.data(), static_cast<size_t>(n));
        } else if (n == 0) {
            break;
        } else if (errno != EINTR) {
            break;
        }
    }
    ::close(pipe_fds[0]);

    int status = 0;
    pid_t waited = -1;
    do {
        waited = ::waitpid(pid, &status, 0);
    } while (waited < 0 && errno == EINTR);
    if (waited < 0) {
        return core::Error::make(core::ErrorCode::IoError, "waitpid() failed");
    }
    result.exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return result;
}
#endif

} // namespace astral::shader::detail
