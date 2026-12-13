#include "hotkey.h"

#include "util.h"

#include <atomic>
#include <thread>

namespace ldw {

// ---------------------------------------------------------------------------------------------------------------
// Keys

const std::vector<KeySpec> & hotkey_presets() {
    static const std::vector<KeySpec> keys = [] {
        std::vector<KeySpec> v = {{VK_RCONTROL, true}, {VK_RMENU, true}, {VK_RSHIFT, false}, {VK_CAPITAL, false},
                                  {VK_SCROLL, false},  {VK_INSERT, true}, {VK_PAUSE, false}};
        for (unsigned f = VK_F1; f <= VK_F24; ++f) v.push_back({f, false});
        return v;
    }();
    return keys;
}

std::wstring key_name(const KeySpec & k) {
    switch (k.vk) {
        case VK_RCONTROL: return L"Right Ctrl";
        case VK_LCONTROL: return L"Left Ctrl";
        case VK_RMENU: return L"Right Alt";
        case VK_LMENU: return L"Left Alt";
        case VK_RSHIFT: return L"Right Shift";
        case VK_LSHIFT: return L"Left Shift";
        case VK_CAPITAL: return L"Caps Lock";
        case VK_SCROLL: return L"Scroll Lock";
        case VK_NUMLOCK: return L"Num Lock";
        case VK_PAUSE: return L"Pause";
        case VK_INSERT: return k.extended ? L"Insert" : L"Num 0 (Ins)";
        case VK_DELETE: return k.extended ? L"Delete" : L"Num . (Del)";
        case VK_HOME: return k.extended ? L"Home" : L"Num 7 (Home)";
        case VK_END: return k.extended ? L"End" : L"Num 1 (End)";
        case VK_PRIOR: return k.extended ? L"Page Up" : L"Num 9 (PgUp)";
        case VK_NEXT: return k.extended ? L"Page Down" : L"Num 3 (PgDn)";
        case VK_APPS: return L"Menu";
        case VK_SNAPSHOT: return L"Print Screen";
        default: break;
    }
    if (k.vk >= VK_F1 && k.vk <= VK_F24) return L"F" + std::to_wstring(k.vk - VK_F1 + 1);
    if (k.vk >= VK_NUMPAD0 && k.vk <= VK_NUMPAD9) return L"Num " + std::to_wstring(k.vk - VK_NUMPAD0);
    // Anything else: the keyboard driver's name for the scan code.
    UINT sc = MapVirtualKeyW(k.vk, MAPVK_VK_TO_VSC);
    wchar_t name[64] = L"";
    if (sc && GetKeyNameTextW((LONG) ((sc << 16) | (k.extended ? (1 << 24) : 0)), name, 64) > 0) return name;
    return L"Key 0x" + widen(format("%02X", k.vk));
}

std::string key_refusal(const KeySpec & k) {
    switch (k.vk) {
        case VK_ESCAPE: case VK_RETURN: case VK_TAB: case VK_BACK: case VK_SPACE:
            return "key_refused_editing";
        case VK_LWIN: case VK_RWIN:
            return "key_refused_win";
        case VK_LCONTROL: case VK_LMENU: case VK_LSHIFT: case VK_CONTROL: case VK_MENU: case VK_SHIFT:
            return "key_refused_left_modifier";
        case VK_LBUTTON: case VK_RBUTTON: case VK_MBUTTON: case VK_XBUTTON1: case VK_XBUTTON2:
            return "key_refused_editing";
        default: break;
    }
    // A key that types a character in the current layout (letters, digits, punctuation, numpad digits).
    if (MapVirtualKeyW(k.vk, MAPVK_VK_TO_CHAR) != 0) return "key_refused_types";
    if (k.vk >= VK_NUMPAD0 && k.vk <= VK_DIVIDE) return "key_refused_types";
    return "";
}

// ---------------------------------------------------------------------------------------------------------------
// The hook thread

namespace {

constexpr UINT WM_HOOK_REINSTALL = WM_APP + 1;
constexpr UINT WM_HOOK_QUIT = WM_APP + 2;

std::atomic<HWND> g_target{nullptr};
std::atomic<unsigned> g_vk{0};
std::atomic<bool> g_ext{false};
std::atomic<bool> g_recording{false};
std::atomic<bool> g_capture{false};
std::atomic<unsigned long> g_resets{0};
std::thread g_thread;
std::atomic<DWORD> g_thread_id{0};
HHOOK g_kb = nullptr;
HHOOK g_mouse = nullptr;
// Hook-thread state (touched only there).
bool g_down = false;            // the dictation key is down (as far as we let it be)
bool g_phantom_down = false;    // the AltGr phantom Left Ctrl we swallowed is down
unsigned g_captured_vk = 0;     // capture mode: the key whose release must be swallowed too
bool g_escape_down = false;

bool is_ours(const KBDLLHOOKSTRUCT * k) {
    return (k->flags & LLKHF_INJECTED) && k->dwExtraInfo == kOwnInputTag;
}

void post(UINT msg, WPARAM wp = 0, LPARAM lp = 0) {
    HWND h = g_target.load();
    if (h) PostMessageW(h, msg, wp, lp);
}

bool modifier_held(int vk) {
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

// Caret-moving, sending or clearing input (README, "Space between dictations").
void count_reset(const KBDLLHOOKSTRUCT * k) {
    switch (k->vkCode) {
        case VK_RETURN: case VK_TAB: case VK_ESCAPE: case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN:
        case VK_HOME: case VK_END: case VK_PRIOR: case VK_NEXT:
            ++g_resets;
            return;
        case VK_LCONTROL: case VK_RCONTROL: case VK_LMENU: case VK_RMENU: case VK_LSHIFT: case VK_RSHIFT:
        case VK_LWIN: case VK_RWIN: case VK_CAPITAL: case VK_NUMLOCK: case VK_SCROLL:
            return;  // a modifier pressed alone is nothing
        default: break;
    }
    // Any key with Ctrl, Alt or Win held: a shortcut (AltGr is Ctrl+Alt, which also resets: deliberately cautious).
    if (modifier_held(VK_CONTROL) || modifier_held(VK_MENU) || modifier_held(VK_LWIN) || modifier_held(VK_RWIN)) ++g_resets;
}

LRESULT CALLBACK keyboard_proc(int code, WPARAM wp, LPARAM lp) {
    if (code != HC_ACTION) return CallNextHookEx(g_kb, code, wp, lp);
    auto * k = (KBDLLHOOKSTRUCT *) lp;
    if (is_ours(k)) return CallNextHookEx(g_kb, code, wp, lp);
    const bool down = wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN;
    const bool ext = (k->flags & LLKHF_EXTENDED) != 0;
    const unsigned vk = g_vk.load();

    if (g_capture.load()) {
        if (down && g_captured_vk == 0) {
            // AltGr's phantom Left Ctrl comes first: skip it, the Right Alt follows.
            if (k->vkCode == VK_LCONTROL && (k->scanCode & 0x200)) return 1;
            g_captured_vk = k->vkCode;
            post(WM_HK_CAPTURED, k->vkCode == VK_ESCAPE ? 0 : k->vkCode, ext ? 1 : 0);
            return 1;
        }
        if (!down && k->vkCode == g_captured_vk) {
            g_captured_vk = 0;
            g_capture = false;
            return 1;
        }
        if (k->vkCode == VK_LCONTROL && (k->scanCode & 0x200)) return 1;
        if (down && k->vkCode == g_captured_vk) return 1;  // its auto-repeat
        return CallNextHookEx(g_kb, code, wp, lp);
    }

    // Right Alt as the key on an AltGr layout: Windows sends a Left Ctrl with scan code 0x21D around it. Swallow it
    // too, or the focused window sees a Ctrl press.
    if (vk == VK_RMENU && k->vkCode == VK_LCONTROL && (k->scanCode & 0x200)) {
        g_phantom_down = down;
        return 1;
    }
    if (k->vkCode == vk && (ext == g_ext.load() || vk == VK_RCONTROL || vk == VK_RMENU || vk == VK_RSHIFT)) {
        if (down && !g_down) {
            g_down = true;
            post(WM_HK_DOWN);
        } else if (!down && g_down) {
            g_down = false;
            post(WM_HK_UP);
        }
        return 1;  // the key, its auto-repeats and its release belong to dictation
    }
    if (k->vkCode == VK_ESCAPE && (g_recording.load() || g_escape_down)) {
        if (down && !g_escape_down) {
            g_escape_down = true;
            post(WM_HK_ESCAPE);
        } else if (!down) {
            g_escape_down = false;
        }
        return 1;
    }
    if (down) count_reset(k);
    return CallNextHookEx(g_kb, code, wp, lp);
}

LRESULT CALLBACK mouse_proc(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION) {
        switch (wp) {
            case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN: case WM_XBUTTONDOWN: {
                auto * m = (MSLLHOOKSTRUCT *) lp;
                // A click in this app's own windows (Settings, the tray menu) does not move the caret elsewhere.
                HWND w = WindowFromPoint(m->pt);
                DWORD pid = 0;
                if (w) GetWindowThreadProcessId(w, &pid);
                if (pid != GetCurrentProcessId()) ++g_resets;
                break;
            }
            default: break;
        }
    }
    return CallNextHookEx(g_mouse, code, wp, lp);
}

void install() {
    HINSTANCE inst = GetModuleHandleW(nullptr);
    g_kb = SetWindowsHookExW(WH_KEYBOARD_LL, keyboard_proc, inst, 0);
    g_mouse = SetWindowsHookExW(WH_MOUSE_LL, mouse_proc, inst, 0);
    if (!g_kb) logf("hotkey: SetWindowsHookEx(WH_KEYBOARD_LL) failed (%lu)", GetLastError());
    if (!g_mouse) logf("hotkey: SetWindowsHookEx(WH_MOUSE_LL) failed (%lu)", GetLastError());
}

void uninstall() {
    if (g_kb) UnhookWindowsHookEx(g_kb);
    if (g_mouse) UnhookWindowsHookEx(g_mouse);
    g_kb = g_mouse = nullptr;
}

// After the hook was off (or Windows dropped it), the key's real state: a release we missed ends a hold.
void sync() {
    const unsigned vk = g_vk.load();
    const bool really_down = vk && (GetAsyncKeyState((int) vk) & 0x8000) != 0;
    if (g_down && !really_down) {
        g_down = false;
        logf("hotkey: release missed while the hook was off");
        post(WM_HK_UP);
    }
    g_phantom_down = false;
    g_escape_down = false;
}

void thread_main(bool * ok, HANDLE ready) {
    MSG m;
    PeekMessageW(&m, nullptr, WM_USER, WM_USER, PM_NOREMOVE);  // create the queue before anyone posts to it
    g_thread_id = GetCurrentThreadId();
    // Above normal: the hook runs on this thread's message loop, and Windows removes a hook that answers slowly.
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    install();
    *ok = g_kb != nullptr;
    SetEvent(ready);
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (m.message == WM_HOOK_REINSTALL) {
            uninstall();
            install();
            sync();
            logf("hotkey: hook reinstalled (%s)", g_kb ? "ok" : "failed");
            continue;
        }
        if (m.message == WM_HOOK_QUIT) break;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    uninstall();
}

}  // namespace

bool start_hotkey(HWND target, const KeySpec & key) {
    g_target = target;
    set_hotkey(key);
    bool ok = false;
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_thread = std::thread(thread_main, &ok, ready);
    WaitForSingleObject(ready, 5000);
    CloseHandle(ready);
    return ok;
}

void stop_hotkey() {
    if (g_thread_id) PostThreadMessageW(g_thread_id, WM_HOOK_QUIT, 0, 0);
    if (g_thread.joinable()) g_thread.join();
    g_thread_id = 0;
}

void set_hotkey(const KeySpec & key) {
    g_ext = key.extended;
    g_vk = key.vk;
    logf("hotkey: %s (vk 0x%02X%s)", narrow(key_name(key)).c_str(), key.vk, key.extended ? ", extended" : "");
}

void hotkey_set_recording(bool on) {
    g_recording = on;
}

void hotkey_capture(bool on) {
    g_capture = on;
}

void hotkey_reinstall() {
    if (g_thread_id) PostThreadMessageW(g_thread_id, WM_HOOK_REINSTALL, 0, 0);
}

unsigned long hotkey_reset_count() {
    return g_resets.load();
}

// ---------------------------------------------------------------------------------------------------------------
// The modes

void TriggerLogic::reset() {
    pressed_at_ = -1;
    tap_ended_at_ = -1;
    hands_free_ = false;
    ignore_up_ = false;
}

TriggerLogic::Action TriggerLogic::down(double t, bool recording) {
    switch (mode_) {
        case TriggerMode::Hold:
            pressed_at_ = t;
            return recording ? Action::None : Action::Start;
        case TriggerMode::Toggle:
            return recording ? Action::Stop : Action::Start;
        case TriggerMode::HoldOrDoubleTap:
            if (recording && hands_free_) {
                reset();
                ignore_up_ = true;
                return Action::Stop;
            }
            if (recording && tap_ended_at_ >= 0) {
                // The second tap: hands-free until the next press.
                const bool in_time = t - tap_ended_at_ <= kDoubleTapWindow;
                tap_ended_at_ = -1;
                ignore_up_ = true;
                if (in_time) {
                    hands_free_ = true;
                    return Action::None;
                }
                return Action::Cancel;
            }
            if (recording) return Action::None;
            reset();
            pressed_at_ = t;
            return Action::Start;
    }
    return Action::None;
}

TriggerLogic::Action TriggerLogic::up(double t, bool recording) {
    switch (mode_) {
        case TriggerMode::Hold:
            return recording ? Action::Stop : Action::None;
        case TriggerMode::Toggle:
            return Action::None;
        case TriggerMode::HoldOrDoubleTap:
            if (ignore_up_) {
                ignore_up_ = false;
                return Action::None;
            }
            if (!recording || hands_free_) return Action::None;
            if (pressed_at_ >= 0 && t - pressed_at_ < kTapMax) {
                tap_ended_at_ = t;  // a tap: wait for the second one
                return Action::None;
            }
            reset();
            return Action::Stop;
    }
    return Action::None;
}

TriggerLogic::Action TriggerLogic::tick(double t, bool recording) {
    if (tap_ended_at_ < 0 || t - tap_ended_at_ <= kDoubleTapWindow) return Action::None;
    // One tap and no second: not a dictation.
    reset();
    return recording ? Action::Cancel : Action::None;
}

}  // namespace ldw
