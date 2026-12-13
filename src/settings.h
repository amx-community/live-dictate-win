// The app's settings: HKCU\Software\LiveDictateWin (one value per setting), the user's replacement rules in
// %LOCALAPPDATA%\LiveDictateWin\replacements.tsv, and "Start with Windows" as the HKCU Run value itself.
#pragma once

#include <string>
#include <vector>

namespace ldw {

enum class TriggerMode { Hold, Toggle, HoldOrDoubleTap };
enum class UiLanguage { System, English, Russian };

struct Settings {
    // General
    unsigned hotkey_vk = 0x7B;      // VK_F12
    bool hotkey_extended = false;   // LLKHF_EXTENDED of the key (Insert vs. numpad 0, Right Ctrl, Right Alt)
    TriggerMode mode = TriggerMode::HoldOrDoubleTap;
    bool leading_space = true;      // a space between two dictations into the same text
    UiLanguage language = UiLanguage::System;
    std::wstring microphone_id;     // WASAPI endpoint id; empty: the system default
    std::wstring microphone_name;   // its name when chosen (shown while it is unplugged)
    // Recognition
    std::string model_id = "gigaam-v4";
    std::string language_hint;      // Multilingual-v2: "" automatic, "ru-en", "ru", ...
    std::string head = "e2e";       // "e2e" (punctuation, capitals) or "raw"
    std::string hotwords;           // comma-separated
    // Replacements
    bool repl_builtin = true;
    bool repl_common_words = false;
    bool fillers = false;
    std::vector<std::string> leading_fillers;  // set by load() to the defaults when never stored
    std::vector<std::string> hesitations;
    // Recordings
    bool keep_recordings = false;
    // Transcribe a File
    bool speakers = false;
    // Set once the first-launch window was completed or closed.
    bool onboarded = false;
};

Settings load_settings();
void save_settings(const Settings & s);

// "Start with Windows": a value in HKCU\Software\Microsoft\Windows\CurrentVersion\Run pointing at this exe.
bool autostart_enabled();
bool set_autostart(bool on);

}  // namespace ldw
