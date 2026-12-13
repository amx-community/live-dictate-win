// A thin base for the app's native windows (no framework): controls created in code at 96-dpi coordinates scaled to
// the window's DPI, the system message font, keyboard navigation through IsDialogMessage (the message loop calls
// ui_dispatch), and a rebuild when the interface language changes.
#pragma once

#include <string>
#include <vector>

#include <windows.h>
#include <commctrl.h>

namespace ldw {

class Window {
public:
    virtual ~Window();
    HWND hwnd = nullptr;

    // Creates the window (client size in 96-dpi units) or brings it to the front if it exists.
    bool open(const wchar_t * cls, int client_w, int client_h, bool resizable = false);
    void close();
    bool is_open() const { return hwnd != nullptr; }
    // Destroys the controls and builds them again (language change).
    void rebuild();
    // Title and controls from the current state (cheap; called on model/download/state changes).
    virtual void refresh() {}

protected:
    virtual std::wstring title() const = 0;
    virtual void build() = 0;
    virtual void on_command(int /*id*/, int /*code*/, HWND /*ctl*/) {}
    virtual LRESULT on_notify(NMHDR * /*n*/) { return 0; }
    virtual void on_size(int /*w*/, int /*h*/) {}
    virtual void on_timer(UINT_PTR /*id*/) {}
    virtual void on_drop(const std::wstring & /*path*/) {}
    virtual void on_destroy() {}
    // Other messages; return true when handled (result in `r`).
    virtual bool on_message(UINT /*msg*/, WPARAM /*wp*/, LPARAM /*lp*/, LRESULT & /*r*/) { return false; }

    // Scaled to the window's DPI.
    int S(int v) const { return MulDiv(v, dpi_, 96); }
    // A control at 96-dpi coordinates in `parent` (the window itself when null), with the window's font.
    HWND add(const wchar_t * cls, const std::wstring & text, DWORD style, int x, int y, int w, int h, int id,
             HWND parent = nullptr, DWORD ex = 0);
    HWND label(const std::wstring & text, int x, int y, int w, int h = 18, HWND parent = nullptr, int id = 0);
    HWND button(const std::wstring & text, int x, int y, int w, int id, HWND parent = nullptr, bool def = false);
    HWND checkbox(const std::wstring & text, bool checked, int x, int y, int w, int id, HWND parent = nullptr);
    HWND combo(int x, int y, int w, int id, const std::vector<std::wstring> & items, int selected, HWND parent = nullptr);
    HWND edit(const std::wstring & text, int x, int y, int w, int h, int id, DWORD extra = 0, HWND parent = nullptr);
    HWND ctl(int id) const;  // a control by id anywhere in the window
    void destroy_children(HWND parent);
    void set_text(int id, const std::wstring & text);
    std::wstring text(int id) const;
    bool checked(int id) const;
    int combo_index(int id) const;
    void enable(int id, bool on);
    void show_ctl(int id, bool on);
    // Focus on the first tab stop unless a visible control of this window has it.
    void focus_first();
    HFONT font() const { return font_; }
    int dpi() const { return dpi_; }

private:
    static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM wp, LPARAM lp);
    LRESULT handle(UINT m, WPARAM wp, LPARAM lp);
    void make_font();
    int dpi_ = 96;
    HFONT font_ = nullptr;
    int client_w_ = 0, client_h_ = 0;
    HWND focus_ = nullptr;
};

// A child container for a tab page: forwards WM_COMMAND/WM_NOTIFY to its top-level window.
HWND create_page(HWND parent, int x, int y, int w, int h);

// Every open Window, for the message loop (IsDialogMessage) and language changes.
void ui_register(Window * w);
void ui_unregister(Window * w);
// Returns true when the message was a dialog-navigation message of one of our windows.
bool ui_dispatch(MSG & m);
void ui_rebuild_all();
void ui_refresh_all();

// Clipboard text (UTF-8), for the Copy buttons.
bool copy_to_clipboard(HWND owner, const std::string & utf8);
// Common file dialogs; empty when cancelled. `filter`: "Text\0*.txt\0" style.
std::wstring open_file_dialog(HWND owner, const std::wstring & title, const wchar_t * filter);
std::wstring save_file_dialog(HWND owner, const std::wstring & title, const wchar_t * filter, const std::wstring & name,
                              const wchar_t * default_ext, int * filter_index = nullptr);
bool write_utf8_file(const std::wstring & path, const std::string & utf8, std::string & error);

}  // namespace ldw
