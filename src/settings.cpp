#include "settings.h"

#include "cleanup.h"
#include "util.h"

#include <windows.h>

namespace ldw {

namespace {

const wchar_t * kKey = L"Software\\LiveDictateWin";
const wchar_t * kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const wchar_t * kRunValue = L"Live Dictate";

struct Reg {
    HKEY h = nullptr;
    explicit Reg(bool write) {
        if (write)
            RegCreateKeyExW(HKEY_CURRENT_USER, kKey, 0, nullptr, 0, KEY_READ | KEY_WRITE, nullptr, &h, nullptr);
        else
            RegOpenKeyExW(HKEY_CURRENT_USER, kKey, 0, KEY_READ, &h);
    }
    ~Reg() {
        if (h) RegCloseKey(h);
    }

    bool dword(const wchar_t * name, DWORD & v) const {
        DWORD type = 0, size = sizeof(v), x = 0;
        if (!h || RegQueryValueExW(h, name, nullptr, &type, (BYTE *) &x, &size) != ERROR_SUCCESS || type != REG_DWORD)
            return false;
        v = x;
        return true;
    }
    bool str(const wchar_t * name, std::wstring & v) const {
        DWORD type = 0, size = 0;
        if (!h || RegQueryValueExW(h, name, nullptr, &type, nullptr, &size) != ERROR_SUCCESS || type != REG_SZ) return false;
        std::wstring buf(size / sizeof(wchar_t) + 1, L'\0');
        if (RegQueryValueExW(h, name, nullptr, &type, (BYTE *) buf.data(), &size) != ERROR_SUCCESS) return false;
        buf.resize(wcsnlen(buf.c_str(), buf.size()));
        v = buf;
        return true;
    }
    void set(const wchar_t * name, DWORD v) const {
        if (h) RegSetValueExW(h, name, 0, REG_DWORD, (const BYTE *) &v, sizeof(v));
    }
    void set(const wchar_t * name, const std::wstring & v) const {
        if (h) RegSetValueExW(h, name, 0, REG_SZ, (const BYTE *) v.c_str(), (DWORD) ((v.size() + 1) * sizeof(wchar_t)));
    }
};

void read_bool(const Reg & r, const wchar_t * name, bool & v) {
    DWORD x;
    if (r.dword(name, x)) v = x != 0;
}

void read_utf8(const Reg & r, const wchar_t * name, std::string & v) {
    std::wstring w;
    if (r.str(name, w)) v = narrow(w);
}

std::vector<std::string> split_lines(const std::string & s) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i <= s.size()) {
        size_t j = s.find('\n', i);
        if (j == std::string::npos) j = s.size();
        std::string line = s.substr(i, j - i);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        size_t b = line.find_first_not_of(' ');
        if (b != std::string::npos) out.push_back(line.substr(b));
        i = j + 1;
    }
    return out;
}

std::string join_lines(const std::vector<std::string> & v) {
    std::string s;
    for (const auto & x : v) s += x + "\n";
    return s;
}

std::wstring run_command() {
    return L"\"" + exe_dir() + L"\\live-dictate-win.exe\"";
}

}  // namespace

Settings load_settings() {
    Settings s;
    s.leading_fillers = FillerRemoval::default_leading();
    s.hesitations = FillerRemoval::default_hesitations();
    Reg r(false);
    if (!r.h) return s;
    DWORD x;
    if (r.dword(L"HotkeyVk", x) && x > 0 && x < 256) s.hotkey_vk = x;
    read_bool(r, L"HotkeyExtended", s.hotkey_extended);
    if (r.dword(L"Mode", x) && x <= 2) s.mode = (TriggerMode) x;
    read_bool(r, L"LeadingSpace", s.leading_space);
    if (r.dword(L"Language", x) && x <= 2) s.language = (UiLanguage) x;
    r.str(L"Microphone", s.microphone_id);
    r.str(L"MicrophoneName", s.microphone_name);
    read_utf8(r, L"Model", s.model_id);
    read_utf8(r, L"LanguageHint", s.language_hint);
    read_utf8(r, L"Head", s.head);
    if (s.head != "raw") s.head = "e2e";
    read_utf8(r, L"Hotwords", s.hotwords);
    read_bool(r, L"ReplacementsBuiltIn", s.repl_builtin);
    read_bool(r, L"ReplacementsCommonWords", s.repl_common_words);
    read_bool(r, L"Fillers", s.fillers);
    std::string list;
    if (r.dword(L"FillerListsStored", x) && x) {
        list.clear();
        read_utf8(r, L"LeadingFillers", list);
        s.leading_fillers = split_lines(list);
        list.clear();
        read_utf8(r, L"Hesitations", list);
        s.hesitations = split_lines(list);
    }
    read_bool(r, L"KeepRecordings", s.keep_recordings);
    read_bool(r, L"Speakers", s.speakers);
    read_bool(r, L"Onboarded", s.onboarded);
    return s;
}

void save_settings(const Settings & s) {
    Reg r(true);
    if (!r.h) {
        logf("settings: cannot open HKCU\\%s for writing", narrow(kKey).c_str());
        return;
    }
    r.set(L"HotkeyVk", (DWORD) s.hotkey_vk);
    r.set(L"HotkeyExtended", (DWORD) s.hotkey_extended);
    r.set(L"Mode", (DWORD) s.mode);
    r.set(L"LeadingSpace", (DWORD) s.leading_space);
    r.set(L"Language", (DWORD) s.language);
    r.set(L"Microphone", s.microphone_id);
    r.set(L"MicrophoneName", s.microphone_name);
    r.set(L"Model", widen(s.model_id));
    r.set(L"LanguageHint", widen(s.language_hint));
    r.set(L"Head", widen(s.head));
    r.set(L"Hotwords", widen(s.hotwords));
    r.set(L"ReplacementsBuiltIn", (DWORD) s.repl_builtin);
    r.set(L"ReplacementsCommonWords", (DWORD) s.repl_common_words);
    r.set(L"Fillers", (DWORD) s.fillers);
    // The lists are stored only once they differ from the defaults, so a later version's defaults reach users who
    // never edited them.
    const bool custom = s.leading_fillers != FillerRemoval::default_leading() ||
                        s.hesitations != FillerRemoval::default_hesitations();
    r.set(L"FillerListsStored", (DWORD) custom);
    if (custom) {
        r.set(L"LeadingFillers", widen(join_lines(s.leading_fillers)));
        r.set(L"Hesitations", widen(join_lines(s.hesitations)));
    }
    r.set(L"KeepRecordings", (DWORD) s.keep_recordings);
    r.set(L"Speakers", (DWORD) s.speakers);
    r.set(L"Onboarded", (DWORD) s.onboarded);
}

bool autostart_enabled() {
    HKEY h = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_READ, &h) != ERROR_SUCCESS) return false;
    wchar_t buf[2048];
    DWORD type = 0, size = sizeof(buf);
    bool on = RegQueryValueExW(h, kRunValue, nullptr, &type, (BYTE *) buf, &size) == ERROR_SUCCESS && type == REG_SZ;
    RegCloseKey(h);
    return on;
}

bool set_autostart(bool on) {
    HKEY h = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_READ | KEY_WRITE, &h) != ERROR_SUCCESS) return false;
    LSTATUS st;
    if (on) {
        const std::wstring cmd = run_command();
        st = RegSetValueExW(h, kRunValue, 0, REG_SZ, (const BYTE *) cmd.c_str(), (DWORD) ((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        st = RegDeleteValueW(h, kRunValue);
        if (st == ERROR_FILE_NOT_FOUND) st = ERROR_SUCCESS;
    }
    RegCloseKey(h);
    logf("autostart %s: %s", on ? "on" : "off", st == ERROR_SUCCESS ? "ok" : "failed");
    return st == ERROR_SUCCESS;
}

}  // namespace ldw
