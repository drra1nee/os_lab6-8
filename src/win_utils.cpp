#include "win_utils.h"

#include <cstdarg>
#include <cstdio>

namespace winu {

static bool g_verbose = false;

void init_console_utf8() {
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
}

std::string format_win32_error(DWORD err_code) {
    wchar_t* wbuf = nullptr;
    DWORD len = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr,
        err_code,
        MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPWSTR>(&wbuf),
        0,
        nullptr
    );
    std::string result;
    if (len > 0 && wbuf) {
        int needed = WideCharToMultiByte(CP_UTF8, 0, wbuf, static_cast<int>(len), nullptr, 0, nullptr, nullptr);
        if (needed > 0) {
            result.resize(static_cast<size_t>(needed));
            WideCharToMultiByte(CP_UTF8, 0, wbuf, static_cast<int>(len), &result[0], needed, nullptr, nullptr);
            while (!result.empty() && (result.back() == '\r' || result.back() == '\n' || result.back() == ' ')) {
                result.pop_back();
            }
        }
        LocalFree(wbuf);
    } else {
        result = "Win32 error code " + std::to_string(err_code);
    }
    return result;
}

void print_win32_error(const char* context) {
    DWORD err = GetLastError();
    std::string msg = format_win32_error(err);
    std::fprintf(stderr, "[ERROR pid=%lu tid=%lu] %s: (%lu) %s\n",
                 static_cast<unsigned long>(GetCurrentProcessId()),
                 static_cast<unsigned long>(GetCurrentThreadId()),
                 context,
                 static_cast<unsigned long>(err),
                 msg.c_str());
    std::fflush(stderr);
}

void set_verbose(bool enabled) {
    g_verbose = enabled;
}

bool is_verbose() {
    return g_verbose;
}

void log_msg(const char* role, const char* fmt, ...) {
    if (!g_verbose) return;
    std::fprintf(stderr, "[%s pid=%lu tid=%lu] ",
                 role,
                 static_cast<unsigned long>(GetCurrentProcessId()),
                 static_cast<unsigned long>(GetCurrentThreadId()));
    va_list args;
    va_start(args, fmt);
    std::vfprintf(stderr, fmt, args);
    va_end(args);
    std::fprintf(stderr, "\n");
    std::fflush(stderr);
}

std::string get_exe_dir() {
    char buf[MAX_PATH];
    DWORD len = GetModuleFileNameA(nullptr, buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return ".";
    }
    std::string full(buf, len);
    size_t pos = full.find_last_of("\\/");
    if (pos == std::string::npos) {
        return ".";
    }
    return full.substr(0, pos);
}

bool spawn_worker_process(const std::string& worker_exe,
                          int node_id,
                          int port,
                          bool verbose,
                          DWORD& out_pid,
                          HANDLE& out_process,
                          std::string& err_out) {
    std::string cmd = "\"" + worker_exe + "\" " + std::to_string(node_id) + " " + std::to_string(port);
    if (verbose) {
        cmd += " -v";
    }

    std::vector<char> cmd_buf(cmd.begin(), cmd.end());
    cmd_buf.push_back('\0');

    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    ZeroMemory(&pi, sizeof(pi));
    si.cb = sizeof(si);

    BOOL ok = CreateProcessA(
        worker_exe.c_str(),
        cmd_buf.data(),
        nullptr,
        nullptr,
        FALSE,
        0,
        nullptr,
        nullptr,
        &si,
        &pi
    );

    if (!ok) {
        DWORD err = GetLastError();
        err_out = "CreateProcessA failed (" + std::to_string(err) + "): " + format_win32_error(err);
        return false;
    }

    CloseHandle(pi.hThread);
    out_pid = pi.dwProcessId;
    out_process = pi.hProcess;
    return true;
}

void reap_finished_children(std::vector<HANDLE>& handles) {
    size_t i = 0;
    while (i < handles.size()) {
        DWORD st = WaitForSingleObject(handles[i], 0);
        if (st == WAIT_OBJECT_0 || st == WAIT_FAILED) {
            CloseHandle(handles[i]);
            handles[i] = handles.back();
            handles.pop_back();
        } else {
            ++i;
        }
    }
}

void cleanup_children(std::vector<HANDLE>& handles, DWORD wait_ms) {
    for (HANDLE h : handles) {
        if (h) {
            WaitForSingleObject(h, wait_ms);
            CloseHandle(h);
        }
    }
    handles.clear();
}

} // namespace winu
