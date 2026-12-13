// The dictation key: a low-level keyboard hook on a thread of its own, and the hold / toggle / double-tap logic.
//
// Win32 traps handled here (see the README, "Hotkey"): the key is swallowed with its auto-repeats and its release, so
// Right Alt never opens a menu or moves the focus; the phantom Left Ctrl that Windows sends before Right Alt on AltGr
// layouts (scan code with 0x200) is swallowed with it; the key is stored as (virtual key, extended flag), never as a
// character, so it works in every layout; the hook only posts messages (Windows drops a slow hook); it is installed
// again after the session is unlocked or the machine resumes, and a key-up lost meanwhile is caught by a sync.
#pragma once

#include "settings.h"

#include <string>
#include <vector>

#include <windows.h>

namespace ldw {

struct KeySpec {
    unsigned vk = 0;
    bool extended = false;
    bool operator==(const KeySpec & o) const { return vk == o.vk && extended == o.extended; }
};

// The keys offered in Settings > General (Right Ctrl, Right Alt, Right Shift, Caps Lock, Scroll Lock, Insert, Pause,
// F1-F24).
const std::vector<KeySpec> & hotkey_presets();
// A key's name as the keyboard calls it ("Right Ctrl", "F12", "Insert"), in English: key names are not translated
// by Windows consistently, the UI shows these.
std::wstring key_name(const KeySpec & k);
// Why a key cannot be the dictation key ("" if it can): keys that type characters, Enter, Tab, Backspace, Space,
// Esc, the Windows keys and the left modifiers (they are needed for shortcuts).
std::string key_refusal(const KeySpec & k);

// Messages the hook thread posts to the window given to start_hotkey().
constexpr UINT WM_HK_DOWN = WM_APP + 40;      // the dictation key went down (not a repeat)
constexpr UINT WM_HK_UP = WM_APP + 41;        // the dictation key went up
constexpr UINT WM_HK_ESCAPE = WM_APP + 42;    // Esc while recording (swallowed)
constexpr UINT WM_HK_CAPTURED = WM_APP + 43;  // capture mode: wParam = vk, lParam = extended (Esc cancels: vk 0)

bool start_hotkey(HWND target, const KeySpec & key);
void stop_hotkey();
void set_hotkey(const KeySpec & key);
// While on, Esc is swallowed and reported (a recording can be cancelled).
void hotkey_set_recording(bool on);
// The next key pressed is reported with WM_HK_CAPTURED instead of acting (Settings > "Press a key").
void hotkey_capture(bool on);
// Unhook and hook again (after unlock / resume), then sync the key's state.
void hotkey_reinstall();
// Input that may have moved the caret or sent the text (Enter, Tab, Esc, arrows, Home/End/PgUp/PgDn, Ctrl/Alt/Win
// shortcuts, a click outside this app's windows) since start: a counter, compared between dictations. Only that such
// input happened is counted, never which key or character.
unsigned long hotkey_reset_count();
// dwExtraInfo of the input this app sends itself (Ctrl+V), which the hook ignores.
constexpr ULONG_PTR kOwnInputTag = 0x4C445731;  // "LDW1"

// What a key event means in the selected mode. Pure (times in seconds), so it is unit-tested.
class TriggerLogic {
public:
    enum class Action { None, Start, Stop, Cancel };
    static constexpr double kTapMax = 0.3;         // a press shorter than this is a tap
    static constexpr double kDoubleTapWindow = 0.4;  // the second tap must start within this after the first ends

    explicit TriggerLogic(TriggerMode mode = TriggerMode::Hold) : mode_(mode) {}
    void set_mode(TriggerMode m) {
        mode_ = m;
        reset();
    }
    TriggerMode mode() const { return mode_; }
    // `recording`: whether the app is recording now (it may have refused to start, or finished on its own).
    Action down(double t, bool recording);
    Action up(double t, bool recording);
    // Call when the double-tap window may have run out (a timer): a lone tap then cancels its recording.
    Action tick(double t, bool recording);
    // Esc, a refused start, or a stop by other means: forget the gesture in progress.
    void reset();
    bool hands_free() const { return hands_free_; }
    bool waiting_for_second_tap() const { return tap_ended_at_ >= 0; }

private:
    TriggerMode mode_;
    double pressed_at_ = -1;
    double tap_ended_at_ = -1;  // a first tap ended here; waiting for the second
    bool hands_free_ = false;
    bool ignore_up_ = false;  // the press that began hands-free or stopped it: its release does nothing
};

}  // namespace ldw
