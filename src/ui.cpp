#include "ui.h"

#include "util.h"

#include <commdlg.h>
#include <richedit.h>
#include <shellapi.h>

#include <algorithm>

namespace ldw {

constexpr UINT WM_MOVE_FOCUS_OFF = WM_APP + 95;  // see move_focus_off

namespace {

std::vector<Window *> g_windows;

LRESULT CALLBACK page_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
        case WM_COMMAND:
        case WM_NOTIFY:
        case WM_HSCROLL:
            return SendMessageW(GetAncestor(h, GA_ROOT), m, wp, lp);
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            // Pages sit on the window's own background.
            HDC dc = (HDC) wp;
            SetBkMode(dc, TRANSPARENT);
            return (LRESULT) GetSysColorBrush(COLOR_WINDOW);
        }
        default: break;
    }
    return DefWindowProcW(h, m, wp, lp);
}

}  // namespace

HWND create_page(HWND parent, int x, int y, int w, int h) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = page_proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"LdwPage";
        RegisterClassExW(&wc);
        registered = true;
    }
    return CreateWindowExW(WS_EX_CONTROLPARENT, L"LdwPage", L"", WS_CHILD | WS_VISIBLE, x, y, w, h, parent, nullptr,
                           GetModuleHandleW(nullptr), nullptr);
}

Window::~Window() {
    if (hwnd) DestroyWindow(hwnd);
    if (font_) DeleteObject(font_);
}

void Window::make_font() {
    if (font_) DeleteObject(font_);
    NONCLIENTMETRICSW ncm{};
    ncm.cbSize = sizeof(ncm);
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, (UINT) dpi_);
    font_ = CreateFontIndirectW(&ncm.lfMessageFont);
}

bool Window::open(const wchar_t * cls, int client_w, int client_h, bool resizable) {
    if (hwnd) {
        if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
        ShowWindow(hwnd, SW_SHOW);
        SetForegroundWindow(hwnd);
        return true;
    }
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    if (!GetClassInfoExW(GetModuleHandleW(nullptr), cls, &wc)) {
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
        wc.lpszClassName = cls;
        RegisterClassExW(&wc);
    }
    client_w_ = client_w;
    client_h_ = client_h;
    const DWORD style = resizable ? WS_OVERLAPPEDWINDOW : (WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX);
    // Created at the primary monitor's DPI; WM_DPICHANGED moves it to another one.
    POINT pt{0, 0};
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    UINT dx = 96, dy = 96;
    using GetDpiForMonitorFn = HRESULT(WINAPI *)(HMONITOR, int, UINT *, UINT *);
    static auto get_dpi = (GetDpiForMonitorFn) GetProcAddress(LoadLibraryW(L"shcore.dll"), "GetDpiForMonitor");
    if (get_dpi) get_dpi(mon, 0, &dx, &dy);
    dpi_ = (int) dx;
    RECT r{0, 0, S(client_w), S(client_h)};
    AdjustWindowRectExForDpi(&r, style, FALSE, WS_EX_CONTROLPARENT, (UINT) dpi_);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    const int w = r.right - r.left, h = r.bottom - r.top;
    const int x = mi.rcWork.left + std::max(0, (int) (mi.rcWork.right - mi.rcWork.left - w) / 2);
    const int y = mi.rcWork.top + std::max(0, (int) (mi.rcWork.bottom - mi.rcWork.top - h) / 2);
    hwnd = CreateWindowExW(WS_EX_CONTROLPARENT, cls, title().c_str(), style, x, y, w, h, nullptr, nullptr,
                           GetModuleHandleW(nullptr), this);
    if (!hwnd) return false;
    dpi_ = (int) GetDpiForWindow(hwnd);
    make_font();
    ui_register(this);
    build();
    refresh();
    ShowWindow(hwnd, SW_SHOWNORMAL);
    SetForegroundWindow(hwnd);
    focus_first();
    return true;
}

void Window::focus_first() {
    if (!hwnd) return;
    HWND f = GetFocus();
    if (f && IsChild(hwnd, f) && IsWindowVisible(f) && IsWindowEnabled(f)) return;
    if (HWND first = GetNextDlgTabItem(hwnd, nullptr, FALSE)) SetFocus(first);
}

void Window::close() {
    if (hwnd) DestroyWindow(hwnd);
}

void Window::destroy_children(HWND parent) {
    HWND c = GetWindow(parent, GW_CHILD);
    while (c) {
        HWND next = GetWindow(c, GW_HWNDNEXT);
        DestroyWindow(c);
        c = next;
    }
}

void Window::rebuild() {
    if (!hwnd) return;
    SendMessageW(hwnd, WM_SETREDRAW, FALSE, 0);
    destroy_children(hwnd);
    SetWindowTextW(hwnd, title().c_str());
    build();
    refresh();
    SendMessageW(hwnd, WM_SETREDRAW, TRUE, 0);
    RedrawWindow(hwnd, nullptr, nullptr, RDW_ERASE | RDW_FRAME | RDW_INVALIDATE | RDW_ALLCHILDREN);
    if (GetActiveWindow() == hwnd) focus_first();
}

LRESULT CALLBACK Window::proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    Window * self = nullptr;
    if (m == WM_NCCREATE) {
        self = (Window *) ((CREATESTRUCTW *) lp)->lpCreateParams;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR) self);
        self->hwnd = h;
    } else {
        self = (Window *) GetWindowLongPtrW(h, GWLP_USERDATA);
    }
    if (!self) return DefWindowProcW(h, m, wp, lp);
    return self->handle(m, wp, lp);
}

LRESULT Window::handle(UINT m, WPARAM wp, LPARAM lp) {
    LRESULT r = 0;
    if (on_message(m, wp, lp, r)) return r;
    switch (m) {
        case WM_COMMAND:
            if (LOWORD(wp) == IDCANCEL && HIWORD(wp) == 0 && !lp) {
                close();  // Esc
                return 0;
            }
            on_command(LOWORD(wp), HIWORD(wp), (HWND) lp);
            return 0;
        case WM_NOTIFY:
            return on_notify((NMHDR *) lp);
        case WM_SIZE:
            on_size(LOWORD(lp), HIWORD(lp));
            return 0;
        case WM_TIMER:
            on_timer(wp);
            return 0;
        case WM_DROPFILES: {
            HDROP drop = (HDROP) wp;
            wchar_t path[MAX_PATH * 4];
            if (DragQueryFileW(drop, 0, path, (UINT) (sizeof(path) / sizeof(path[0])))) on_drop(path);
            DragFinish(drop);
            return 0;
        }
        case WM_CTLCOLORSTATIC: {
            HDC dc = (HDC) wp;
            SetBkMode(dc, TRANSPARENT);
            return (LRESULT) GetSysColorBrush(COLOR_WINDOW);
        }
        case WM_DPICHANGED: {
            dpi_ = HIWORD(wp);
            const RECT * nr = (const RECT *) lp;
            SetWindowPos(hwnd, nullptr, nr->left, nr->top, nr->right - nr->left, nr->bottom - nr->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            make_font();
            rebuild();
            return 0;
        }
        case WM_MOVE_FOCUS_OFF: {
            HWND c = (HWND) wp, f = GetFocus();
            if (IsWindow(c) && (f == c || !f) && GetActiveWindow() == hwnd && (!IsWindowEnabled(c) || !IsWindowVisible(c))) {
                HWND next = GetNextDlgTabItem(hwnd, c, FALSE);
                if (next && next != c) SetFocus(next);
            }
            return 0;
        }
        case WM_ACTIVATE:
            // Keyboard focus is kept per window across activations, as in a dialog.
            if (LOWORD(wp) == WA_INACTIVE) {
                HWND f = GetFocus();
                focus_ = f && IsChild(hwnd, f) ? f : nullptr;
            } else if (focus_ && IsWindow(focus_) && IsChild(hwnd, focus_) && IsWindowVisible(focus_)) {
                SetFocus(focus_);
            } else {
                focus_first();
            }
            return 0;
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            on_destroy();
            ui_unregister(this);
            return 0;
        case WM_NCDESTROY:
            hwnd = nullptr;
            return 0;
        default: break;
    }
    return DefWindowProcW(hwnd, m, wp, lp);
}

HWND Window::add(const wchar_t * cls, const std::wstring & text, DWORD style, int x, int y, int w, int h, int id,
                 HWND parent, DWORD ex) {
    HWND c = CreateWindowExW(ex, cls, text.c_str(), WS_CHILD | WS_VISIBLE | style, S(x), S(y), S(w), S(h),
                             parent ? parent : hwnd, (HMENU) (INT_PTR) id, GetModuleHandleW(nullptr), nullptr);
    if (c) SendMessageW(c, WM_SETFONT, (WPARAM) font_, TRUE);
    return c;
}

HWND Window::label(const std::wstring & text, int x, int y, int w, int h, HWND parent, int id) {
    return add(L"STATIC", text, SS_LEFT | SS_NOPREFIX, x, y, w, h, id, parent);
}

HWND Window::button(const std::wstring & text, int x, int y, int w, int id, HWND parent, bool def) {
    return add(L"BUTTON", text, WS_TABSTOP | (def ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON), x, y, w, 26, id, parent);
}

HWND Window::checkbox(const std::wstring & text, bool on, int x, int y, int w, int id, HWND parent) {
    HWND c = add(L"BUTTON", text, WS_TABSTOP | BS_AUTOCHECKBOX | BS_MULTILINE, x, y, w, 20, id, parent);
    SendMessageW(c, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0);
    return c;
}

HWND Window::combo(int x, int y, int w, int id, const std::vector<std::wstring> & items, int selected, HWND parent) {
    HWND c = add(WC_COMBOBOXW, L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, x, y, w, 300, id, parent);
    for (const auto & s : items) SendMessageW(c, CB_ADDSTRING, 0, (LPARAM) s.c_str());
    SendMessageW(c, CB_SETCURSEL, (WPARAM) selected, 0);
    return c;
}

// Multi-line edits ask the dialog manager for every key, Tab and Esc included: Tab would then never leave them and Esc
// would not close the window. Tab moves on (Ctrl+Tab still types a tab), Esc closes.
static LRESULT CALLBACK multiline_edit_proc(HWND h, UINT m, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (m == WM_GETDLGCODE) {
        LRESULT r = DefSubclassProc(h, m, wp, lp);
        const MSG * msg = (const MSG *) lp;
        if (msg && msg->message == WM_KEYDOWN &&
            ((msg->wParam == VK_TAB && GetKeyState(VK_CONTROL) >= 0) || msg->wParam == VK_ESCAPE))
            r &= ~(DLGC_WANTMESSAGE | DLGC_WANTALLKEYS);
        return r & ~DLGC_WANTTAB;
    }
    return DefSubclassProc(h, m, wp, lp);
}

HWND Window::edit(const std::wstring & text, int x, int y, int w, int h, int id, DWORD extra, HWND parent) {
    // A multi-line edit wraps its lines; a single-line one scrolls.
    const bool multi = (extra & ES_MULTILINE) != 0;
    // Read-only text (transcripts, records) goes into a rich edit: the plain EDIT control breaks lines inside words
    // when the text mixes scripts (Cyrillic with Latin words or an em dash), and it holds 32K characters by default.
    static const bool rich = LoadLibraryW(L"Msftedit.dll") != nullptr;
    const bool use_rich = multi && (extra & ES_READONLY) && rich;
    HWND c = add(use_rich ? MSFTEDIT_CLASS : WC_EDITW, use_rich ? L"" : text,
                 WS_TABSTOP | WS_BORDER | (multi ? 0 : ES_AUTOHSCROLL) | extra, x, y, w, h, id, parent);
    if (c && use_rich) {
        SendMessageW(c, EM_EXLIMITTEXT, 0, 256 * 1024 * 1024);
        SendMessageW(c, EM_SETBKGNDCOLOR, 0, (LPARAM) GetSysColor(COLOR_WINDOW));
        SetWindowTextW(c, text.c_str());
    }
    if (c && multi) SetWindowSubclass(c, multiline_edit_proc, 1, 0);
    return c;
}

HWND Window::ctl(int id) const {
    HWND c = GetDlgItem(hwnd, id);
    if (c) return c;
    // Inside a page.
    for (HWND p = GetWindow(hwnd, GW_CHILD); p; p = GetWindow(p, GW_HWNDNEXT)) {
        c = GetDlgItem(p, id);
        if (c) return c;
    }
    return nullptr;
}

void Window::set_text(int id, const std::wstring & t) {
    HWND c = ctl(id);
    if (!c) return;
    wchar_t cur[2048];
    GetWindowTextW(c, cur, 2048);
    if (t != cur) SetWindowTextW(c, t.c_str());
}

std::wstring Window::text(int id) const {
    HWND c = ctl(id);
    if (!c) return {};
    const int n = GetWindowTextLengthW(c);
    std::wstring s((size_t) n + 1, L'\0');
    GetWindowTextW(c, s.data(), n + 1);
    s.resize((size_t) n);
    return s;
}

bool Window::checked(int id) const {
    return SendMessageW(ctl(id), BM_GETCHECK, 0, 0) == BST_CHECKED;
}

int Window::combo_index(int id) const {
    return (int) SendMessageW(ctl(id), CB_GETCURSEL, 0, 0);
}

// A control that goes disabled or hidden while it has the focus hands it on to the next one, or the keyboard is left
// nowhere (Download -> Cancel). Posted: the caller may enable the next control a moment later in the same refresh.

static void move_focus_off(HWND root, HWND c) {
    if (GetFocus() == c) PostMessageW(root, WM_MOVE_FOCUS_OFF, (WPARAM) c, 0);
}

void Window::enable(int id, bool on) {
    HWND c = ctl(id);
    if (!c || (IsWindowEnabled(c) != FALSE) == on) return;
    if (!on) move_focus_off(hwnd, c);
    EnableWindow(c, on);
}

void Window::show_ctl(int id, bool on) {
    HWND c = ctl(id);
    if (!c) return;
    if (!on) move_focus_off(hwnd, c);
    ShowWindow(c, on ? SW_SHOW : SW_HIDE);
}

void ui_register(Window * w) {
    if (std::find(g_windows.begin(), g_windows.end(), w) == g_windows.end()) g_windows.push_back(w);
}

void ui_unregister(Window * w) {
    g_windows.erase(std::remove(g_windows.begin(), g_windows.end(), w), g_windows.end());
}

bool ui_dispatch(MSG & m) {
    if (!m.hwnd) return false;
    HWND root = GetAncestor(m.hwnd, GA_ROOT);
    for (Window * w : g_windows) {
        if (w->hwnd != root) continue;
        // Ctrl+Tab / Ctrl+Shift+Tab: the window decides (Settings switches tabs).
        if (m.message == WM_KEYDOWN && m.wParam == VK_TAB && (GetKeyState(VK_CONTROL) & 0x8000)) {
            SendMessageW(root, WM_APP + 90, (GetKeyState(VK_SHIFT) & 0x8000) ? 1 : 0, 0);
            return true;
        }
        return IsDialogMessageW(root, &m) != 0;
    }
    return false;
}

void ui_rebuild_all() {
    std::vector<Window *> copy = g_windows;
    for (Window * w : copy) w->rebuild();
}

void ui_refresh_all() {
    std::vector<Window *> copy = g_windows;
    for (Window * w : copy) w->refresh();
}

bool copy_to_clipboard(HWND owner, const std::string & utf8) {
    const std::wstring w = widen(utf8);
    if (!OpenClipboard(owner)) return false;
    EmptyClipboard();
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (w.size() + 1) * sizeof(wchar_t));
    bool ok = false;
    if (g) {
        memcpy(GlobalLock(g), w.c_str(), (w.size() + 1) * sizeof(wchar_t));
        GlobalUnlock(g);
        ok = SetClipboardData(CF_UNICODETEXT, g) != nullptr;
        if (!ok) GlobalFree(g);
    }
    CloseClipboard();
    return ok;
}

std::wstring open_file_dialog(HWND owner, const std::wstring & title, const wchar_t * filter) {
    wchar_t file[MAX_PATH * 4] = L"";
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = file;
    ofn.nMaxFile = (DWORD) (sizeof(file) / sizeof(file[0]));
    ofn.lpstrTitle = title.c_str();
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER;
    return GetOpenFileNameW(&ofn) ? std::wstring(file) : std::wstring();
}

std::wstring save_file_dialog(HWND owner, const std::wstring & title, const wchar_t * filter, const std::wstring & name,
                              const wchar_t * default_ext, int * filter_index) {
    wchar_t file[MAX_PATH * 4] = L"";
    wcsncpy_s(file, name.c_str(), _TRUNCATE);
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = file;
    ofn.nMaxFile = (DWORD) (sizeof(file) / sizeof(file[0]));
    ofn.lpstrTitle = title.c_str();
    ofn.lpstrDefExt = default_ext;
    ofn.nFilterIndex = filter_index ? (DWORD) *filter_index : 1;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_EXPLORER;
    if (!GetSaveFileNameW(&ofn)) return {};
    if (filter_index) *filter_index = (int) ofn.nFilterIndex;
    return file;
}

bool write_utf8_file(const std::wstring & path, const std::string & utf8, std::string & error) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        error = format("cannot write %s (error %lu)", narrow(path).c_str(), GetLastError());
        return false;
    }
    DWORD done = 0;
    const bool ok = WriteFile(h, utf8.data(), (DWORD) utf8.size(), &done, nullptr) && done == utf8.size();
    CloseHandle(h);
    if (!ok) error = "cannot write " + narrow(path);
    return ok;
}

}  // namespace ldw
