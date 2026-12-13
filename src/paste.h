// Inserting text into the focused window: clipboard + Ctrl+V, then the previous clipboard comes back.
#pragma once

#include <string>

#include <windows.h>

namespace ldw {

// Saves the clipboard, puts `utf8` on it (marked to stay out of clipboard history), sends Ctrl+V to the foreground
// window. Call restore_clipboard() a little later (the target reads the clipboard asynchronously).
bool paste_text(HWND owner, const std::string & utf8, std::string & error);
void restore_clipboard(HWND owner);

}  // namespace ldw
