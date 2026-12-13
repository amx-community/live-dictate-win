// Small helpers shared by the app and the command line: UTF-8 <-> UTF-16, paths, the log file, console output.
#pragma once

#include <cstdarg>
#include <string>

namespace ldw {

std::wstring widen(const std::string & utf8);
std::string narrow(const std::wstring & wide);

// %LOCALAPPDATA%\LiveDictateWin (created on demand).
std::wstring app_data_dir();
// Directory of the running exe.
std::wstring exe_dir();
bool file_exists(const std::wstring & path);
long long file_size(const std::wstring & path);  // -1 if missing
bool make_dirs(const std::wstring & path);
std::wstring parent_dir(const std::wstring & path);
std::wstring replace_extension(const std::wstring & path, const std::wstring & ext);

// Seconds from a monotonic clock.
double now_seconds();

// Log: app_data_dir()\live-dictate-win.log (GUI), and stderr when `echo_stderr` is set (command line -v).
void log_open(bool echo_stderr);
void logf(const char * fmt, ...);
void log_line(const std::string & line);

// Console output that works for a GUI-subsystem exe started from cmd, PowerShell, a pipe or ssh:
// attaches to the parent console when there are no standard handles, writes UTF-8 to pipes/files
// and UTF-16 to a console.
void console_init();
void out(const std::string & utf8);
void err(const std::string & utf8);
void outf(const char * fmt, ...);
void errf(const char * fmt, ...);

std::string vformat(const char * fmt, va_list ap);
std::string format(const char * fmt, ...);

}  // namespace ldw
