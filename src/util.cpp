#include "util.h"

#include <windows.h>
#include <shlobj.h>

#include <chrono>
#include <cstdio>
#include <mutex>
#include <vector>

namespace ldw {

std::wstring widen(const std::string & s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int) s.size(), nullptr, 0);
    std::wstring w((size_t) n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int) s.size(), w.data(), n);
    return w;
}

std::string narrow(const std::wstring & w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int) w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t) n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int) w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring app_data_dir() {
    PWSTR base = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &base))) {
        dir = std::wstring(base) + L"\\LiveDictateWin";
        CoTaskMemFree(base);
    } else {
        dir = exe_dir() + L"\\LiveDictateWin";
    }
    make_dirs(dir);
    return dir;
}

std::wstring exe_dir() {
    std::vector<wchar_t> buf(MAX_PATH);
    for (;;) {
        DWORD n = GetModuleFileNameW(nullptr, buf.data(), (DWORD) buf.size());
        if (n < buf.size()) return parent_dir(std::wstring(buf.data(), n));
        buf.resize(buf.size() * 2);
    }
}

bool file_exists(const std::wstring & path) {
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

long long file_size(const std::wstring & path) {
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &d)) return -1;
    if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return -1;
    return ((long long) d.nFileSizeHigh << 32) | d.nFileSizeLow;
}

bool make_dirs(const std::wstring & path) {
    if (path.empty()) return false;
    DWORD a = GetFileAttributesW(path.c_str());
    if (a != INVALID_FILE_ATTRIBUTES) return (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
    std::wstring parent = parent_dir(path);
    if (!parent.empty() && parent != path) make_dirs(parent);
    return CreateDirectoryW(path.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS;
}

std::wstring parent_dir(const std::wstring & path) {
    size_t p = path.find_last_of(L"\\/");
    return p == std::wstring::npos ? std::wstring() : path.substr(0, p);
}

std::wstring replace_extension(const std::wstring & path, const std::wstring & ext) {
    size_t slash = path.find_last_of(L"\\/");
    size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos || (slash != std::wstring::npos && dot < slash)) return path + ext;
    return path.substr(0, dot) + ext;
}

double now_seconds() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

// ---------------------------------------------------------------------------------------------------------------

std::string vformat(const char * fmt, va_list ap) {
    va_list ap2;
    va_copy(ap2, ap);
    int n = std::vsnprintf(nullptr, 0, fmt, ap2);
    va_end(ap2);
    if (n <= 0) return {};
    std::string s((size_t) n, '\0');
    std::vsnprintf(s.data(), (size_t) n + 1, fmt, ap);
    return s;
}

std::string format(const char * fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::string s = vformat(fmt, ap);
    va_end(ap);
    return s;
}

namespace {
std::mutex g_log_mutex;
HANDLE g_log_file = INVALID_HANDLE_VALUE;
bool g_log_stderr = false;

HANDLE g_out = nullptr, g_err = nullptr;
bool g_out_console = false, g_err_console = false;

bool is_console(HANDLE h) {
    DWORD mode;
    return h && h != INVALID_HANDLE_VALUE && GetConsoleMode(h, &mode);
}

void write_handle(HANDLE h, bool console, const std::string & s) {
    if (!h || h == INVALID_HANDLE_VALUE || s.empty()) return;
    if (console) {
        std::wstring w = widen(s);
        DWORD done;
        WriteConsoleW(h, w.data(), (DWORD) w.size(), &done, nullptr);
    } else {
        DWORD done;
        WriteFile(h, s.data(), (DWORD) s.size(), &done, nullptr);
    }
}
}  // namespace

void log_open(bool echo_stderr) {
    std::lock_guard<std::mutex> lock(g_log_mutex);
    g_log_stderr = echo_stderr;
    if (g_log_file != INVALID_HANDLE_VALUE) return;
    std::wstring path = app_data_dir() + L"\\live-dictate-win.log";
    // Keep the log small: start over once it passes 4 MB.
    if (file_size(path) > 4 * 1024 * 1024) DeleteFileW(path.c_str());
    g_log_file = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                             FILE_ATTRIBUTE_NORMAL, nullptr);
}

void log_line(const std::string & line) {
    SYSTEMTIME t;
    GetLocalTime(&t);
    std::string s = format("%04d-%02d-%02d %02d:%02d:%02d.%03d [%lu] ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
                           t.wSecond, t.wMilliseconds, GetCurrentProcessId()) +
                    line;
    if (s.empty() || s.back() != '\n') s += "\r\n";
    std::lock_guard<std::mutex> lock(g_log_mutex);
    if (g_log_file != INVALID_HANDLE_VALUE) {
        DWORD done;
        WriteFile(g_log_file, s.data(), (DWORD) s.size(), &done, nullptr);
    }
    if (g_log_stderr) write_handle(g_err, g_err_console, line.back() == '\n' ? line : line + "\n");
}

void logf(const char * fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::string s = vformat(fmt, ap);
    va_end(ap);
    log_line(s);
}

void console_init() {
    g_out = GetStdHandle(STD_OUTPUT_HANDLE);
    g_err = GetStdHandle(STD_ERROR_HANDLE);
    bool have_out = g_out && g_out != INVALID_HANDLE_VALUE;
    bool have_err = g_err && g_err != INVALID_HANDLE_VALUE;
    if (!have_out || !have_err) {
        // Started from an interactive console: a GUI-subsystem process gets no handles of its own.
        if (AttachConsole(ATTACH_PARENT_PROCESS)) {
            if (!have_out)
                g_out = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0,
                                    nullptr);
            if (!have_err)
                g_err = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0,
                                    nullptr);
        }
    }
    g_out_console = is_console(g_out);
    g_err_console = is_console(g_err);
}

void out(const std::string & s) {
    write_handle(g_out, g_out_console, s);
}

void err(const std::string & s) {
    write_handle(g_err, g_err_console, s);
}

void outf(const char * fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    out(vformat(fmt, ap));
    va_end(ap);
}

void errf(const char * fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    err(vformat(fmt, ap));
    va_end(ap);
}

}  // namespace ldw
