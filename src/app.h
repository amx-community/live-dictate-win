#pragma once

#include <string>

#include <windows.h>

namespace ldw {

// The tray app: hold F12 to dictate into the focused window; tray menu "Read a text file aloud...".
int run_tray(HINSTANCE instance);
// A text file dropped on the exe: read it aloud into <file>.wav, progress in the tray, a message box at the end.
int run_read_aloud_gui(HINSTANCE instance, const std::wstring & text_path);

}  // namespace ldw
