#include "paste.h"

#include "hotkey.h"

#include "util.h"

#include <cstring>
#include <vector>

namespace ldw {

namespace {

struct SavedFormat {
    UINT format;
    std::vector<char> data;
};
std::vector<SavedFormat> g_saved;
bool g_have_saved = false;

bool open_clipboard(HWND owner) {
    for (int i = 0; i < 20; ++i) {  // another process may hold it for a moment
        if (OpenClipboard(owner)) return true;
        Sleep(10);
    }
    return false;
}

// Formats whose data is an HGLOBAL (the rest - bitmaps, metafiles, palettes, owner display - are left out; Windows
// synthesizes CF_DIB/CF_UNICODETEXT variants that are kept instead).
bool hglobal_format(UINT f) {
    switch (f) {
        case CF_BITMAP:
        case CF_METAFILEPICT:
        case CF_PALETTE:
        case CF_ENHMETAFILE:
        case CF_OWNERDISPLAY:
        case CF_DSPBITMAP:
        case CF_DSPMETAFILEPICT:
        case CF_DSPENHMETAFILE:
        case CF_TEXT:     // synthesized from CF_UNICODETEXT
        case CF_OEMTEXT:  // synthesized
        case CF_DIBV5:    // synthesized from CF_DIB
            return false;
        default:
            return !(f >= CF_GDIOBJFIRST && f <= CF_GDIOBJLAST);
    }
}

void save_clipboard() {
    g_saved.clear();
    g_have_saved = true;
    for (UINT f = EnumClipboardFormats(0); f != 0; f = EnumClipboardFormats(f)) {
        if (!hglobal_format(f)) continue;
        HANDLE h = GetClipboardData(f);
        if (!h) continue;
        SIZE_T n = GlobalSize(h);
        void * p = GlobalLock(h);
        if (!p) continue;
        SavedFormat s{f, std::vector<char>((const char *) p, (const char *) p + n)};
        GlobalUnlock(h);
        g_saved.push_back(std::move(s));
    }
}

bool set_global(UINT format, const void * data, size_t n) {
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, n ? n : 1);
    if (!g) return false;
    void * p = GlobalLock(g);
    if (n) std::memcpy(p, data, n);
    GlobalUnlock(g);
    if (!SetClipboardData(format, g)) {
        GlobalFree(g);
        return false;
    }
    return true;
}

void send_ctrl_v() {
    INPUT in[4] = {};
    in[0].type = in[1].type = in[2].type = in[3].type = INPUT_KEYBOARD;
    in[0].ki.wVk = VK_CONTROL;
    in[1].ki.wVk = 'V';
    in[2].ki.wVk = 'V';
    in[2].ki.dwFlags = KEYEVENTF_KEYUP;
    in[3].ki.wVk = VK_CONTROL;
    in[3].ki.dwFlags = KEYEVENTF_KEYUP;
    // Tagged: the hotkey hook lets our own keys through and does not count them as the user's input.
    for (auto & e : in) e.ki.dwExtraInfo = kOwnInputTag;
    SendInput(4, in, sizeof(INPUT));
}

}  // namespace

bool paste_text(HWND owner, const std::string & utf8, std::string & error) {
    std::wstring w = widen(utf8);
    if (!open_clipboard(owner)) {
        error = "the clipboard is busy";
        return false;
    }
    save_clipboard();
    EmptyClipboard();
    bool ok = set_global(CF_UNICODETEXT, w.c_str(), (w.size() + 1) * sizeof(wchar_t));
    // Keep dictated text out of Win+V history and cloud clipboard.
    static const UINT exclude = RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing");
    static const UINT no_history = RegisterClipboardFormatW(L"CanIncludeInClipboardHistory");
    static const UINT no_cloud = RegisterClipboardFormatW(L"CanUploadToCloudClipboard");
    DWORD zero = 0;
    set_global(exclude, &zero, sizeof(zero));
    set_global(no_history, &zero, sizeof(zero));
    set_global(no_cloud, &zero, sizeof(zero));
    CloseClipboard();
    if (!ok) {
        error = "cannot put the text on the clipboard";
        restore_clipboard(owner);
        return false;
    }
    send_ctrl_v();
    return true;
}

void restore_clipboard(HWND owner) {
    if (!g_have_saved) return;
    if (!open_clipboard(owner)) return;
    EmptyClipboard();
    for (const auto & s : g_saved) set_global(s.format, s.data.data(), s.data.size());
    CloseClipboard();
    g_saved.clear();
    g_have_saved = false;
}

}  // namespace ldw
