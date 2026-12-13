#include "windows.h"

#include "app.h"
#include "capture.h"
#include "cleanup.h"
#include "hotkey.h"
#include "i18n.h"
#include "models.h"
#include "recordings.h"
#include "ui.h"
#include "util.h"

#include <shellapi.h>

#include <algorithm>
#include <memory>

namespace ldw {

namespace {

constexpr UINT WM_CTRL_TAB = WM_APP + 90;    // ui_dispatch: Ctrl+Tab (wParam 1: with Shift)
constexpr UINT WM_SELECT_TAB = WM_APP + 91;  // wParam: the tab

std::wstring crlf(const std::string & utf8) {
    std::wstring w = widen(utf8), out;
    out.reserve(w.size() + w.size() / 16);
    for (wchar_t c : w) {
        if (c == L'\n') out += L"\r\n";
        else if (c != L'\r') out += c;
    }
    return out;
}

// A folder under the user's profile as %LOCALAPPDATA%\..., as Windows writes it (shorter, and the same for everyone).
std::wstring short_path(const std::wstring & path) {
    wchar_t base[MAX_PATH] = L"";
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return path;
    const std::wstring b = base;
    if (path.size() > b.size() && CompareStringOrdinal(path.c_str(), (int) b.size(), b.c_str(), (int) b.size(), TRUE) == CSTR_EQUAL &&
        path[b.size()] == L'\\')
        return L"%LOCALAPPDATA%" + path.substr(b.size());
    return path;
}

std::wstring lower(std::wstring s) {
    if (!s.empty()) CharLowerBuffW(s.data(), (DWORD) s.size());
    return s;
}

std::wstring seconds_text(double s) {
    wchar_t b[32];
    if (s < 60) swprintf_s(b, ui_russian() ? L"%.1f с" : L"%.1f s", s);
    else swprintf_s(b, L"%d:%02d", (int) s / 60, (int) s % 60);
    return b;
}

// "2026-12-13T19:30:12.345Z" -> local "2026-12-13 22:30:12".
std::wstring local_time(const std::string & iso) {
    SYSTEMTIME u{};
    if (sscanf_s(iso.c_str(), "%hu-%hu-%huT%hu:%hu:%hu", &u.wYear, &u.wMonth, &u.wDay, &u.wHour, &u.wMinute,
                 &u.wSecond) != 6)
        return widen(iso);
    SYSTEMTIME l{};
    if (!SystemTimeToTzSpecificLocalTime(nullptr, &u, &l)) l = u;
    wchar_t b[64];
    swprintf_s(b, L"%04u-%02u-%02u %02u:%02u:%02u", l.wYear, l.wMonth, l.wDay, l.wHour, l.wMinute, l.wSecond);
    return b;
}

std::wstring model_label(const ModelSpec & m) {
    if (&m == &asr_model()) return TF("model_v4_label", {std::to_wstring(m.megabytes())});
    return TF("model_ml_label", {std::to_wstring(m.megabytes())});
}

std::wstring model_description(const ModelSpec & m) {
    switch (m.kind) {
        case ModelKind::Recognition: return &m == &asr_model() ? T("desc_v4") : T("desc_ml");
        case ModelKind::Diarization: return T("desc_diar");
        case ModelKind::Speech: return T("desc_tts");
    }
    return {};
}

// The state of a model as Settings > Models and First launch show it.
std::wstring model_state(const ModelSpec & m) {
    DownloadStatus dl = app_download();
    if (dl.id == m.id) {
        const int pct = dl.total > 0 ? (int) (dl.done * 100 / dl.total) : 0;
        return TF("state_downloading", {std::to_wstring(pct)});
    }
    std::wstring s;
    if (model_present(m)) {
        s = T("state_downloaded");
    } else {
        const long long part = model_partial_bytes(m);
        if (part > 0) s = TF("state_partial", {std::to_wstring(part * 100 / m.total_size())});
        else s = T("state_not_downloaded");
        const std::string e = app_download_error(m.id);
        if (!e.empty() && e != "cancelled") s += L" — " + TF("state_failed", {widen(e)});
    }
    if (m.kind == ModelKind::Recognition && resolve_recognition(app_settings().model_id).id == std::string(m.id))
        s += L" · " + T("badge_selected");
    return s;
}

// Microphones for a combo: the system default first, then each device; a chosen device that is unplugged stays in
// the list (marked) so the choice survives.
struct MicList {
    std::vector<std::wstring> labels, ids;
    int selected = 0;
};

MicList microphones() {
    MicList l;
    std::wstring def;
    auto mics = list_microphones(&def);
    l.labels.push_back(def.empty() ? T("mic_default") : TF("mic_default_named", {def}));
    l.ids.push_back(L"");
    const Settings & s = app_settings();
    bool found = s.microphone_id.empty();
    for (const auto & m : mics) {
        l.labels.push_back(m.name);
        l.ids.push_back(m.id);
        if (m.id == s.microphone_id) {
            l.selected = (int) l.ids.size() - 1;
            found = true;
        }
    }
    if (!found) {
        l.labels.push_back(TF("mic_unplugged", {s.microphone_name.empty() ? T("mic_unknown") : s.microphone_name}));
        l.ids.push_back(s.microphone_id);
        l.selected = (int) l.ids.size() - 1;
    }
    return l;
}

void apply_microphone(const MicList & l, int index) {
    if (index < 0 || index >= (int) l.ids.size()) return;
    Settings & s = app_settings();
    if (l.ids[(size_t) index] == s.microphone_id) return;  // unchanged (the unplugged one included: its name stays)
    s.microphone_id = l.ids[(size_t) index];
    s.microphone_name = index == 0 ? L"" : l.labels[(size_t) index];
    logf("microphone: %s", s.microphone_id.empty() ? "system default" : narrow(s.microphone_name).c_str());
    app_settings_changed(kChangeOther);
}

void lv_columns(HWND lv, const std::vector<std::pair<std::wstring, int>> & cols, int dpi) {
    for (size_t i = 0; i < cols.size(); ++i) {
        LVCOLUMNW c{};
        c.mask = LVCF_TEXT | LVCF_WIDTH;
        c.pszText = (LPWSTR) cols[i].first.c_str();
        c.cx = MulDiv(cols[i].second, dpi, 96);
        ListView_InsertColumn(lv, (int) i, &c);
    }
}

void lv_set(HWND lv, int row, int col, const std::wstring & text) {
    wchar_t cur[512] = L"";
    ListView_GetItemText(lv, row, col, cur, 512);
    if (text != cur) ListView_SetItemText(lv, row, col, (LPWSTR) text.c_str());
}

int lv_selected(HWND lv) {
    return ListView_GetNextItem(lv, -1, LVNI_SELECTED);
}

std::vector<std::string> lines_of(const std::wstring & w) {
    std::vector<std::string> out;
    std::string s = narrow(w);
    size_t i = 0;
    while (i <= s.size()) {
        size_t j = s.find('\n', i);
        if (j == std::string::npos) j = s.size();
        std::string line = s.substr(i, j - i);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
        size_t b = line.find_first_not_of(" \t");
        if (b != std::string::npos) out.push_back(line.substr(b));
        i = j + 1;
    }
    return out;
}

std::wstring join_lines(const std::vector<std::string> & v) {
    std::wstring s;
    for (const auto & x : v) s += widen(x) + L"\r\n";
    return s;
}

// =====================================================================================================================
// Settings

class SettingsWindow : public Window {
public:
    int tab = kTabGeneral;

    void select(int t) {
        if (t < 0 || t >= kTabCount) return;
        tab = t;
        if (!hwnd) return;
        TabCtrl_SetCurSel(ctl(ID_TAB), tab);
        build_page();
        SetWindowTextW(hwnd, title().c_str());
    }

protected:
    enum {
        ID_TAB = 100, ID_CLOSE,
        // General
        ID_KEY = 200, ID_CAPTURE, ID_CAPTURE_MSG, ID_MODE, ID_MODE_NOTE, ID_SPACE, ID_LANG, ID_AUTOSTART, ID_MIC,
        // Recognition
        ID_MODEL = 300, ID_MISSING, ID_GO_MODELS, ID_SPEECH_LANG_LABEL, ID_SPEECH_LANG, ID_SPEECH_LANG_NOTE, ID_HEAD,
        ID_HOTWORDS,
        // Models
        ID_MODELS_LIST = 400, ID_MODEL_DESC, ID_PROGRESS, ID_DOWNLOAD, ID_CANCEL_DL, ID_USE, ID_DELETE, ID_OPEN_MODELS,
        // Replacements
        ID_BUILTIN = 500, ID_COMMON, ID_RULES, ID_FROM, ID_TO, ID_ADD, ID_REMOVE, ID_IMPORT, ID_EXPORT, ID_FILLERS,
        ID_LEADING, ID_HESIT,
        // Recordings
        ID_KEEP = 600, ID_OPEN_RECORDINGS, ID_OPEN_REC_FOLDER, ID_DELETE_ALL, ID_REC_COUNT,
    };

    HWND page_ = nullptr;
    bool capturing_ = false;
    std::vector<KeySpec> keys_;
    MicList mics_;
    std::vector<ReplacementRule> rules_;
    bool filling_ = false;  // building the rules list: ignore its check-box notifications
    bool rec_dirty_ = true;  // the recordings count is read again (not on every refresh: it parses every record)

    std::wstring tab_name(int t) const {
        static const char * keys[] = {"tab_general", "tab_recognition", "tab_models", "tab_replacements", "tab_recordings"};
        return T(keys[t]);
    }

    std::wstring title() const override { return T("settings_title") + L" — " + tab_name(tab); }

    void build() override {
        add(WC_TABCONTROLW, L"", WS_TABSTOP | WS_CLIPSIBLINGS, 8, 8, 604, 476, ID_TAB);
        for (int t = 0; t < kTabCount; ++t) {
            std::wstring name = tab_name(t);
            TCITEMW it{};
            it.mask = TCIF_TEXT;
            it.pszText = name.data();
            TabCtrl_InsertItem(ctl(ID_TAB), t, &it);
        }
        TabCtrl_SetCurSel(ctl(ID_TAB), tab);
        page_ = create_page(hwnd, S(18), S(40), S(584), S(436));
        // Right after the tab control in the z-order, which is also the Tab order: tabs, the page's controls, Close.
        SetWindowPos(page_, ctl(ID_TAB), 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        button(T("close"), 512, 492, 100, ID_CLOSE);
        build_page();
    }

    void build_page() {
        if (capturing_) {
            capturing_ = false;
            hotkey_capture(false);
        }
        destroy_children(page_);
        rec_dirty_ = true;
        HWND p = page_;
        Settings & s = app_settings();
        switch (tab) {
            case kTabGeneral: {
                label(T("key_label"), 0, 11, 150, 18, p);
                keys_ = hotkey_presets();
                KeySpec cur{s.hotkey_vk, s.hotkey_extended};
                int sel = -1;
                std::vector<std::wstring> names;
                for (size_t i = 0; i < keys_.size(); ++i) {
                    names.push_back(key_name(keys_[i]));
                    if (keys_[i] == cur) sel = (int) i;
                }
                if (sel < 0) {
                    keys_.push_back(cur);
                    names.push_back(key_name(cur));
                    sel = (int) keys_.size() - 1;
                }
                combo(160, 8, 200, ID_KEY, names, sel, p);
                button(T("key_capture"), 370, 7, 200, ID_CAPTURE, p);
                label(L"", 160, 38, 410, 18, p, ID_CAPTURE_MSG);
                label(T("mode_label"), 0, 67, 150, 18, p);
                combo(160, 64, 410, ID_MODE, {T("mode_hold"), T("mode_toggle"), T("mode_doubletap")}, (int) s.mode, p);
                label(L"", 160, 94, 410, 34, p, ID_MODE_NOTE);
                checkbox(T("space_label"), s.leading_space, 0, 136, 570, ID_SPACE, p);
                label(T("space_note"), 18, 158, 552, 50, p);
                label(T("lang_label"), 0, 223, 150, 18, p);
                combo(160, 220, 200, ID_LANG, {T("lang_system"), L"English", L"Русский"}, (int) s.language, p);
                checkbox(T("autostart_label"), autostart_enabled(), 0, 256, 570, ID_AUTOSTART, p);
                label(T("mic_label"), 0, 293, 150, 18, p);
                mics_ = microphones();
                combo(160, 290, 410, ID_MIC, mics_.labels, mics_.selected, p);
                label(T("mic_note"), 160, 320, 410, 34, p);
                break;
            }
            case kTabRecognition: {
                label(T("model_label"), 0, 11, 150, 18, p);
                const ModelSpec & m = resolve_recognition(s.model_id);
                combo(160, 8, 410, ID_MODEL, {model_label(asr_model()), model_label(multilingual_model())},
                      &m == &asr_model() ? 0 : 1, p);
                label(T("model_missing"), 160, 38, 290, 34, p, ID_MISSING);
                button(T("go_to_models"), 460, 40, 110, ID_GO_MODELS, p);
                label(T("speech_lang_label"), 0, 87, 150, 18, p, ID_SPEECH_LANG_LABEL);
                {
                    std::vector<std::wstring> items;
                    int sel = 0;
                    const std::vector<std::string> hints = language_hints(multilingual_model());
                    const std::string cur = effective_language(s.language_hint, multilingual_model());
                    for (size_t i = 0; i < hints.size(); ++i) {
                        items.push_back(hints[i].empty() ? T("speech_lang_auto")
                                        : hints[i] == "ru-en" ? T("speech_lang_ru_en")
                                                              : language_name(hints[i]) + L" (" + widen(hints[i]) + L")");
                        if (hints[i] == cur) sel = (int) i;
                    }
                    combo(160, 84, 410, ID_SPEECH_LANG, items, sel, p);
                }
                label(T("speech_lang_none"), 160, 87, 410, 34, p, ID_SPEECH_LANG_NOTE);
                label(T("head_label"), 0, 127, 150, 18, p);
                combo(160, 124, 410, ID_HEAD, {T("head_e2e"), T("head_raw")}, s.head == "raw" ? 1 : 0, p);
                label(T("hotwords_label"), 0, 167, 150, 18, p);
                edit(widen(s.hotwords), 160, 164, 410, 24, ID_HOTWORDS, 0, p);
                label(T("hotwords_note"), 160, 194, 410, 50, p);
                label(T("recognition_note"), 0, 256, 570, 50, p);
                break;
            }
            case kTabModels: {
                HWND lv = add(WC_LISTVIEWW, L"",
                              WS_TABSTOP | WS_BORDER | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOSORTHEADER,
                              0, 8, 570, 128, ID_MODELS_LIST, p);
                ListView_SetExtendedListViewStyle(lv, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
                lv_columns(lv, {{T("col_model"), 190}, {T("col_size"), 70}, {T("col_state"), 290}}, dpi());
                for (size_t i = 0; i < downloadable_models().size(); ++i) {
                    const ModelSpec * m = downloadable_models()[i];
                    std::wstring name = widen(m->display);
                    LVITEMW it{};
                    it.mask = LVIF_TEXT;
                    it.iItem = (int) i;
                    it.pszText = name.data();
                    ListView_InsertItem(lv, &it);
                    lv_set(lv, (int) i, 1, std::to_wstring(m->megabytes()) + (ui_russian() ? L" МБ" : L" MB"));
                }
                ListView_SetItemState(lv, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
                label(L"", 0, 144, 570, 64, p, ID_MODEL_DESC);
                add(PROGRESS_CLASSW, L"", 0, 0, 212, 570, 14, ID_PROGRESS, p);
                SendMessageW(ctl(ID_PROGRESS), PBM_SETRANGE32, 0, 1000);
                button(T("btn_download"), 0, 236, 110, ID_DOWNLOAD, p);
                button(T("btn_cancel"), 116, 236, 110, ID_CANCEL_DL, p);
                button(T("btn_use"), 232, 236, 110, ID_USE, p);
                button(T("btn_delete"), 348, 236, 110, ID_DELETE, p);
                label(TF("models_dir", {short_path(models_dir())}), 0, 278, 450, 50, p);
                button(T("btn_open_folder"), 460, 276, 110, ID_OPEN_MODELS, p);
                label(T("models_note"), 0, 334, 570, 64, p);
                break;
            }
            case kTabReplacements: {
                checkbox(TF("repl_builtin", {std::to_wstring(builtin_rules().size())}), s.repl_builtin, 0, 4, 570,
                         ID_BUILTIN, p);
                checkbox(TF("repl_common", {std::to_wstring(builtin_common_rules().size())}), s.repl_common_words, 18,
                         26, 552, ID_COMMON, p);
                label(T("repl_user"), 0, 54, 570, 18, p);
                HWND lv = add(WC_LISTVIEWW, L"",
                              WS_TABSTOP | WS_BORDER | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOSORTHEADER,
                              0, 74, 570, 112, ID_RULES, p);
                ListView_SetExtendedListViewStyle(lv, LVS_EX_FULLROWSELECT | LVS_EX_CHECKBOXES | LVS_EX_DOUBLEBUFFER);
                lv_columns(lv, {{T("col_from"), 260}, {T("col_to"), 260}}, dpi());
                rules_ = load_user_rules();
                fill_rules();
                edit(L"", 0, 192, 190, 24, ID_FROM, 0, p);
                SendMessageW(ctl(ID_FROM), EM_SETCUEBANNER, TRUE, (LPARAM) T("cue_from").c_str());
                edit(L"", 196, 192, 190, 24, ID_TO, 0, p);
                SendMessageW(ctl(ID_TO), EM_SETCUEBANNER, TRUE, (LPARAM) T("cue_to").c_str());
                button(T("btn_add"), 392, 191, 86, ID_ADD, p);
                button(T("btn_remove"), 484, 191, 86, ID_REMOVE, p);
                button(T("btn_import"), 0, 222, 110, ID_IMPORT, p);
                button(T("btn_export"), 116, 222, 110, ID_EXPORT, p);
                checkbox(T("fillers_label"), s.fillers, 0, 260, 570, ID_FILLERS, p);
                label(T("fillers_leading"), 0, 284, 280, 18, p);
                label(T("fillers_hesitations"), 290, 284, 280, 18, p);
                edit(join_lines(s.leading_fillers), 0, 304, 280, 112, ID_LEADING,
                     ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL, p);
                edit(join_lines(s.hesitations), 290, 304, 280, 112, ID_HESIT,
                     ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL, p);
                break;
            }
            case kTabRecordings: {
                checkbox(T("keep_label"), s.keep_recordings, 0, 8, 570, ID_KEEP, p);
                label(TF("keep_note", {short_path(recordings_dir())}), 18, 32, 552, 96, p);
                button(T("btn_my_recordings"), 0, 136, 160, ID_OPEN_RECORDINGS, p);
                button(T("btn_open_folder"), 166, 136, 130, ID_OPEN_REC_FOLDER, p);
                button(T("btn_delete_all"), 302, 136, 200, ID_DELETE_ALL, p);
                label(L"", 0, 176, 570, 18, p, ID_REC_COUNT);
                break;
            }
            default: break;
        }
        refresh();
        // The page's controls are new: a focused one went with the old page.
        HWND f = GetFocus();
        if (!f || !IsChild(hwnd, f)) SetFocus(ctl(ID_TAB));
    }

    void fill_rules() {
        HWND lv = ctl(ID_RULES);
        if (!lv) return;
        filling_ = true;
        ListView_DeleteAllItems(lv);
        for (size_t i = 0; i < rules_.size(); ++i) {
            std::wstring from = widen(rules_[i].from);
            LVITEMW it{};
            it.mask = LVIF_TEXT;
            it.iItem = (int) i;
            it.pszText = from.data();
            ListView_InsertItem(lv, &it);
            lv_set(lv, (int) i, 1, widen(rules_[i].to));
            ListView_SetCheckState(lv, (int) i, rules_[i].enabled);
        }
        filling_ = false;
    }

    void save_rules() {
        save_user_rules(rules_);
        app_settings_changed(kChangeOther);
    }

public:
    void recordings_changed() {
        rec_dirty_ = true;
        refresh();
    }

    void refresh() override {
        if (!hwnd) return;
        Settings & s = app_settings();
        switch (tab) {
            case kTabGeneral: {
                const char * note = s.mode == TriggerMode::Hold     ? "mode_hold_note"
                                    : s.mode == TriggerMode::Toggle ? "mode_toggle_note"
                                                                    : "mode_doubletap_note";
                set_text(ID_MODE_NOTE, T(note));
                if (!capturing_) set_text(ID_CAPTURE_MSG, L"");
                break;
            }
            case kTabRecognition: {
                const ModelSpec & m = resolve_recognition(s.model_id);
                const bool missing = !model_present(m);
                show_ctl(ID_MISSING, missing);
                show_ctl(ID_GO_MODELS, missing);
                show_ctl(ID_SPEECH_LANG, m.language_hint);
                show_ctl(ID_SPEECH_LANG_NOTE, !m.language_hint);
                break;
            }
            case kTabModels: {
                HWND lv = ctl(ID_MODELS_LIST);
                if (!lv) break;
                for (size_t i = 0; i < downloadable_models().size(); ++i)
                    lv_set(lv, (int) i, 2, model_state(*downloadable_models()[i]));
                const int row = std::max(0, lv_selected(lv));
                const ModelSpec & m = *downloadable_models()[(size_t) row];
                set_text(ID_MODEL_DESC, model_description(m));
                const DownloadStatus dl = app_download();
                const bool present = model_present(m);
                const bool this_dl = dl.id == m.id;
                SendMessageW(ctl(ID_PROGRESS), PBM_SETPOS,
                             (WPARAM) (this_dl && dl.total > 0 ? dl.done * 1000 / dl.total
                                       : present              ? 1000
                                                              : model_partial_bytes(m) * 1000 / m.total_size()),
                             0);
                enable(ID_DOWNLOAD, !present && dl.id.empty());
                set_text(ID_DOWNLOAD, model_partial_bytes(m) > 0 && !present ? T("btn_resume") : T("btn_download"));
                enable(ID_CANCEL_DL, this_dl);
                enable(ID_USE, present && m.kind == ModelKind::Recognition &&
                                   resolve_recognition(s.model_id).id != std::string(m.id));
                enable(ID_DELETE, (present || model_partial_bytes(m) > 0) && !this_dl);
                break;
            }
            case kTabReplacements:
                enable(ID_COMMON, s.repl_builtin);
                enable(ID_LEADING, s.fillers);
                enable(ID_HESIT, s.fillers);
                break;
            case kTabRecordings:
                if (rec_dirty_) set_text(ID_REC_COUNT, TF("rec_count", {std::to_wstring(list_recordings().size())}));
                rec_dirty_ = false;
                break;
            default: break;
        }
    }

protected:
    void store_edits() {
        Settings & s = app_settings();
        if (tab == kTabRecognition && ctl(ID_HOTWORDS)) {
            std::string hw = narrow(text(ID_HOTWORDS));
            if (hw != s.hotwords) {
                s.hotwords = hw;
                app_settings_changed(kChangeOther);
            }
        }
        if (tab == kTabReplacements && ctl(ID_LEADING)) {
            auto lead = lines_of(text(ID_LEADING)), hes = lines_of(text(ID_HESIT));
            if (lead != s.leading_fillers || hes != s.hesitations) {
                s.leading_fillers = lead;
                s.hesitations = hes;
                app_settings_changed(kChangeOther);
            }
        }
    }

    bool on_message(UINT m, WPARAM wp, LPARAM lp, LRESULT & r) override {
        if (m == WM_HK_CAPTURED) {
            capturing_ = false;
            if (wp == 0) {
                set_text(ID_CAPTURE_MSG, T("key_capture_cancelled"));
                return true;
            }
            KeySpec k{(unsigned) wp, lp != 0};
            const std::string why = key_refusal(k);
            if (!why.empty()) {
                set_text(ID_CAPTURE_MSG, TF(why.c_str(), {key_name(k)}));
                return true;
            }
            Settings & s = app_settings();
            s.hotkey_vk = k.vk;
            s.hotkey_extended = k.extended;
            app_settings_changed(kChangeHotkey);
            build_page();
            set_text(ID_CAPTURE_MSG, TF("key_captured", {key_name(k)}));
            r = 0;
            return true;
        }
        if (m == WM_SELECT_TAB) {
            store_edits();
            select((int) wp);
            return true;
        }
        if (m == WM_CTRL_TAB) {
            store_edits();
            select((tab + (wp ? kTabCount - 1 : 1)) % kTabCount);
            return true;
        }
        return false;
    }

    LRESULT on_notify(NMHDR * n) override {
        if (n->idFrom == ID_TAB && n->code == TCN_SELCHANGE) {
            store_edits();
            tab = TabCtrl_GetCurSel(n->hwndFrom);
            build_page();
            SetWindowTextW(hwnd, title().c_str());
        } else if (n->idFrom == ID_MODELS_LIST && n->code == LVN_ITEMCHANGED) {
            refresh();
        } else if (n->idFrom == ID_RULES && n->code == LVN_ITEMCHANGED && !filling_) {
            auto * nm = (NMLISTVIEW *) n;
            if ((nm->uChanged & LVIF_STATE) && ((nm->uNewState ^ nm->uOldState) & LVIS_STATEIMAGEMASK) &&
                nm->iItem >= 0 && nm->iItem < (int) rules_.size()) {
                const bool on = ListView_GetCheckState(n->hwndFrom, nm->iItem) != 0;
                if (rules_[(size_t) nm->iItem].enabled != on) {
                    rules_[(size_t) nm->iItem].enabled = on;
                    save_rules();
                }
            }
        }
        return 0;
    }

    const ModelSpec * selected_model() {
        HWND lv = ctl(ID_MODELS_LIST);
        const int row = lv ? lv_selected(lv) : -1;
        return row >= 0 ? downloadable_models()[(size_t) row] : nullptr;
    }

    void on_command(int id, int code, HWND) override {
        Settings & s = app_settings();
        switch (id) {
            case ID_CLOSE: close(); return;
            case ID_KEY:
                if (code == CBN_SELCHANGE) {
                    const int i = combo_index(ID_KEY);
                    if (i >= 0 && i < (int) keys_.size()) {
                        s.hotkey_vk = keys_[(size_t) i].vk;
                        s.hotkey_extended = keys_[(size_t) i].extended;
                        app_settings_changed(kChangeHotkey);
                    }
                }
                return;
            case ID_CAPTURE:
                capturing_ = true;
                hotkey_capture(true);
                set_text(ID_CAPTURE_MSG, T("key_capture_prompt"));
                return;
            case ID_MODE:
                if (code == CBN_SELCHANGE) {
                    s.mode = (TriggerMode) std::max(0, combo_index(ID_MODE));
                    app_settings_changed(kChangeMode);
                }
                return;
            case ID_SPACE:
                s.leading_space = checked(ID_SPACE);
                app_settings_changed(kChangeOther);
                return;
            case ID_LANG:
                if (code == CBN_SELCHANGE) {
                    s.language = (UiLanguage) std::max(0, combo_index(ID_LANG));
                    app_settings_changed(kChangeLanguage);  // rebuilds every window
                }
                return;
            case ID_AUTOSTART:
                if (!set_autostart(checked(ID_AUTOSTART)))
                    MessageBoxW(hwnd, T("autostart_failed").c_str(), L"Live Dictate", MB_OK | MB_ICONERROR);
                SendMessageW(ctl(ID_AUTOSTART), BM_SETCHECK, autostart_enabled() ? BST_CHECKED : BST_UNCHECKED, 0);
                return;
            case ID_MIC:
                if (code == CBN_DROPDOWN) {
                    // Devices come and go: list them afresh.
                    mics_ = microphones();
                    HWND c = ctl(ID_MIC);
                    SendMessageW(c, CB_RESETCONTENT, 0, 0);
                    for (const auto & l : mics_.labels) SendMessageW(c, CB_ADDSTRING, 0, (LPARAM) l.c_str());
                    SendMessageW(c, CB_SETCURSEL, (WPARAM) mics_.selected, 0);
                } else if (code == CBN_SELCHANGE) {
                    apply_microphone(mics_, combo_index(ID_MIC));
                }
                return;
            case ID_MODEL:
                if (code == CBN_SELCHANGE) {
                    const ModelSpec & m = combo_index(ID_MODEL) == 1 ? multilingual_model() : asr_model();
                    if (s.model_id != m.id) {
                        s.model_id = m.id;
                        app_settings_changed(kChangeModel);
                    }
                }
                return;
            case ID_GO_MODELS:
                // Not from inside the button's own notification: the page and the button are rebuilt.
                PostMessageW(hwnd, WM_SELECT_TAB, kTabModels, 0);
                return;
            case ID_SPEECH_LANG:
                if (code == CBN_SELCHANGE) {
                    const auto hints = language_hints(multilingual_model());
                    const int i = combo_index(ID_SPEECH_LANG);
                    if (i >= 0 && i < (int) hints.size()) {
                        s.language_hint = hints[(size_t) i];
                        app_settings_changed(kChangeOther);
                    }
                }
                return;
            case ID_HEAD:
                if (code == CBN_SELCHANGE) {
                    s.head = combo_index(ID_HEAD) == 1 ? "raw" : "e2e";
                    app_settings_changed(kChangeHead);
                }
                return;
            case ID_HOTWORDS:
            case ID_LEADING:
            case ID_HESIT:
                if (code == EN_KILLFOCUS) store_edits();
                return;
            case ID_DOWNLOAD:
                if (const ModelSpec * m = selected_model()) app_start_download(*m);
                return;
            case ID_CANCEL_DL:
                app_cancel_download();
                return;
            case ID_USE:
                if (const ModelSpec * m = selected_model()) app_use_model(*m);
                return;
            case ID_DELETE:
                if (const ModelSpec * m = selected_model()) app_delete_model(hwnd, *m);
                return;
            case ID_OPEN_MODELS:
                ShellExecuteW(nullptr, L"open", models_dir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                return;
            case ID_BUILTIN:
                s.repl_builtin = checked(ID_BUILTIN);
                app_settings_changed(kChangeOther);
                return;
            case ID_COMMON:
                s.repl_common_words = checked(ID_COMMON);
                app_settings_changed(kChangeOther);
                return;
            case ID_FILLERS:
                s.fillers = checked(ID_FILLERS);
                app_settings_changed(kChangeOther);
                return;
            case ID_ADD: {
                ReplacementRule r = make_rule(narrow(text(ID_FROM)), narrow(text(ID_TO)));
                if (!rule_valid(r)) {
                    MessageBeep(MB_ICONWARNING);
                    return;
                }
                rules_.push_back(r);
                save_rules();
                fill_rules();
                set_text(ID_FROM, L"");
                set_text(ID_TO, L"");
                SetFocus(ctl(ID_FROM));
                return;
            }
            case ID_REMOVE: {
                const int i = lv_selected(ctl(ID_RULES));
                if (i < 0 || i >= (int) rules_.size()) return;
                rules_.erase(rules_.begin() + i);
                save_rules();
                fill_rules();
                return;
            }
            case ID_IMPORT: {
                std::wstring f = open_file_dialog(hwnd, T("repl_import_title"), L"TSV (*.tsv;*.txt)\0*.tsv;*.txt\0*.*\0*.*\0");
                if (f.empty()) return;
                auto add_rules = load_rules_file(f);
                // An imported rule for the same words replaces ours.
                for (const auto & r : add_rules) {
                    auto same = std::find_if(rules_.begin(), rules_.end(),
                                             [&](const ReplacementRule & x) { return lower(widen(x.from)) == lower(widen(r.from)); });
                    if (same != rules_.end()) *same = r;
                    else rules_.push_back(r);
                }
                save_rules();
                fill_rules();
                MessageBoxW(hwnd, TF("repl_imported", {std::to_wstring(add_rules.size())}).c_str(), L"Live Dictate",
                            MB_OK | MB_ICONINFORMATION);
                return;
            }
            case ID_EXPORT: {
                std::wstring f = save_file_dialog(hwnd, T("repl_export_title"), L"TSV (*.tsv)\0*.tsv\0", L"replacements.tsv",
                                                  L"tsv");
                if (f.empty()) return;
                std::string error;
                if (!write_utf8_file(f, rules_tsv(rules_), error))
                    MessageBoxW(hwnd, widen(error).c_str(), L"Live Dictate", MB_OK | MB_ICONERROR);
                return;
            }
            case ID_KEEP:
                s.keep_recordings = checked(ID_KEEP);
                app_settings_changed(kChangeOther);
                return;
            case ID_OPEN_RECORDINGS:
                app_open_recordings();
                return;
            case ID_OPEN_REC_FOLDER:
                ShellExecuteW(nullptr, L"open", recordings_dir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                return;
            case ID_DELETE_ALL:
                if (MessageBoxW(hwnd, T("delete_all_confirm").c_str(), T("btn_delete_all").c_str(),
                                MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2) == IDOK) {
                    app_stop_playing();
                    logf("recordings: %d deleted", delete_all_recordings());
                    recordings_window_changed();
                    refresh();
                }
                return;
            default: return;
        }
    }

    void on_destroy() override {
        store_edits();
        if (capturing_) hotkey_capture(false);
        capturing_ = false;
    }
};

SettingsWindow g_settings;

// =====================================================================================================================
// My Recordings

class RecordingsWindow : public Window {
public:
    void reload() {
        all_ = list_recordings();
        fill();
    }

    void retranscribed(const std::string & id, bool ok, const std::string & error) {
        set_text(ID_STATUS, ok ? T("retx_done") : TF("retx_failed", {widen(error)}));
        for (auto & r : all_)
            if (r.id == id) load_recording(id, r);
        show_detail();
        refresh();
    }

    void refresh() override {
        if (!hwnd) return;
        const bool on = app_settings().keep_recordings;
        show_ctl(ID_OFF_NOTE, !on);
        show_ctl(ID_OPEN_SETTINGS, !on);
        const Recording * r = current();
        enable(ID_PLAY, r != nullptr);
        set_text(ID_PLAY, app_playing() ? T("btn_stop") : T("btn_play"));
        enable(ID_COPY, r != nullptr);
        enable(ID_DELETE, r != nullptr && !app_file_job_running());
        const int mi = combo_index(ID_RETX_MODEL);
        const ModelSpec & m = mi == 1 ? multilingual_model() : asr_model();
        const bool have = model_present(m);
        enable(ID_RETX, r != nullptr && have && !app_file_job_running());
        if (!have) set_text(ID_STATUS, TF("retx_model_missing", {widen(m.display)}));
        else if (app_file_job_running()) set_text(ID_STATUS, T("retx_running"));
    }

protected:
    enum { ID_SEARCH = 100, ID_COUNT, ID_OFF_NOTE, ID_OPEN_SETTINGS, ID_LIST, ID_DETAIL, ID_PLAY, ID_COPY, ID_DELETE,
           ID_RETX_MODEL, ID_RETX, ID_STATUS };
    enum { TIMER_PLAY = 1 };
    std::vector<Recording> all_;
    std::vector<size_t> shown_;

    std::wstring title() const override { return T("recordings_title"); }

    void build() override {
        label(T("search_label"), 8, 11, 70, 18);
        edit(L"", 80, 8, 300, 24, ID_SEARCH);
        label(L"", 390, 11, 500, 18, nullptr, ID_COUNT);
        label(T("recordings_off"), 8, 38, 640, 18, nullptr, ID_OFF_NOTE);
        button(T("btn_settings"), 780, 34, 112, ID_OPEN_SETTINGS);
        HWND lv = add(WC_LISTVIEWW, L"", WS_TABSTOP | WS_BORDER | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS, 8, 64,
                      520, 438, ID_LIST);
        ListView_SetExtendedListViewStyle(lv, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        lv_columns(lv, {{T("col_when"), 128}, {T("col_length"), 56}, {T("col_model"), 96}, {T("col_app"), 84},
                        {T("col_text"), 300}},
                   dpi());
        edit(L"", 536, 64, 356, 438, ID_DETAIL, ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL);
        button(T("btn_play"), 8, 510, 100, ID_PLAY);
        button(T("btn_copy"), 114, 510, 100, ID_COPY);
        button(T("btn_delete"), 220, 510, 100, ID_DELETE);
        label(T("retx_label"), 340, 515, 140, 18);
        combo(484, 510, 236, ID_RETX_MODEL,
              {widen(asr_model().display), widen(multilingual_model().display)},
              resolve_recognition(app_settings().model_id).id == std::string(multilingual_model().id) ? 1 : 0);
        button(T("btn_retx"), 726, 510, 166, ID_RETX);
        label(L"", 8, 542, 884, 18, nullptr, ID_STATUS);
        reload();
        SetFocus(ctl(ID_SEARCH));
    }

    const Recording * current() const {
        HWND lv = ctl(ID_LIST);
        const int i = lv ? lv_selected(lv) : -1;
        return i >= 0 && i < (int) shown_.size() ? &all_[shown_[(size_t) i]] : nullptr;
    }

    static std::wstring all_text(const Recording & r) {
        std::wstring s = widen(r.typed_text() + " " + r.record["final_text"].as_string() + " " + r.app());
        for (const auto & x : r.record["retranscriptions"].elements()) s += L" " + widen(x["text"].as_string());
        return lower(s);
    }

    void fill() {
        HWND lv = ctl(ID_LIST);
        if (!lv) return;
        const std::string keep = current() ? current()->id : std::string();
        const std::wstring q = lower(text(ID_SEARCH));
        shown_.clear();
        for (size_t i = 0; i < all_.size(); ++i)
            if (q.empty() || all_text(all_[i]).find(q) != std::wstring::npos) shown_.push_back(i);
        SendMessageW(lv, WM_SETREDRAW, FALSE, 0);
        ListView_DeleteAllItems(lv);
        int select = shown_.empty() ? -1 : 0;
        for (size_t k = 0; k < shown_.size(); ++k) {
            const Recording & r = all_[shown_[k]];
            std::wstring when = local_time(r.created_at());
            LVITEMW it{};
            it.mask = LVIF_TEXT;
            it.iItem = (int) k;
            it.pszText = when.data();
            ListView_InsertItem(lv, &it);
            lv_set(lv, (int) k, 1, seconds_text(r.duration()));
            const ModelSpec * m = find_model(r.model_id());
            lv_set(lv, (int) k, 2, m ? widen(m->display) : widen(r.model_id()));
            lv_set(lv, (int) k, 3, widen(r.app()));
            std::wstring t = widen(r.typed_text().empty() ? r.record["final_text"].as_string() : r.typed_text());
            if (t.size() > 120) t = t.substr(0, 120) + L"…";
            lv_set(lv, (int) k, 4, t);
            if (r.id == keep) select = (int) k;
        }
        SendMessageW(lv, WM_SETREDRAW, TRUE, 0);
        if (select >= 0) {
            ListView_SetItemState(lv, select, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            ListView_EnsureVisible(lv, select, FALSE);
        }
        set_text(ID_COUNT, TF("recordings_count", {std::to_wstring(shown_.size()), std::to_wstring(all_.size())}));
        show_detail();
        refresh();
    }

    std::string detail_text(const Recording & r) const {
        std::string s = narrow(local_time(r.created_at())) + " · " + narrow(seconds_text(r.duration()));
        const ModelSpec * m = find_model(r.model_id());
        s += " · " + std::string(m ? m->display : r.model_id().c_str());
        if (!r.app().empty()) s += " · " + r.app();
        s += "\n\n" + narrow(T("detail_typed")) + "\n" + r.typed_text() + "\n\n";
        s += narrow(T("detail_recognized")) + "\n" + r.record["final_text"].as_string() + "\n";
        for (const auto & x : r.record["retranscriptions"].elements()) {
            const ModelSpec * xm = find_model(x["model"]["id"].as_string());
            s += "\n" +
                 narrow(TF("detail_retx", {xm ? widen(xm->display) : widen(x["model"]["id"].as_string()),
                                           local_time(x["created_at"].as_string())})) +
                 "\n" + x["text"].as_string() + "\n";
        }
        const std::string reason = r.record["leading_separator_reason"].as_string();
        if (!reason.empty()) s += "\n" + narrow(T("detail_separator")) + " " + reason + "\n";
        return s;
    }

    void show_detail() {
        const Recording * r = current();
        set_text(ID_DETAIL, r ? crlf(detail_text(*r)) : L"");
    }

    LRESULT on_notify(NMHDR * n) override {
        if (n->idFrom == ID_LIST && n->code == LVN_ITEMCHANGED) {
            auto * nm = (NMLISTVIEW *) n;
            if ((nm->uChanged & LVIF_STATE) && (nm->uNewState & LVIS_SELECTED)) {
                app_stop_playing();
                show_detail();
                refresh();
            }
        }
        return 0;
    }

    void on_command(int id, int code, HWND) override {
        const Recording * r = current();
        switch (id) {
            case ID_SEARCH:
                if (code == EN_CHANGE) fill();
                return;
            case ID_OPEN_SETTINGS:
                app_open_settings(kTabRecordings);
                return;
            case ID_PLAY:
                if (!r) return;
                if (app_playing()) {
                    app_stop_playing();
                } else {
                    app_play(r->audio_path());
                    SetTimer(hwnd, TIMER_PLAY, 250, nullptr);
                }
                refresh();
                return;
            case ID_COPY:
                if (r) {
                    const auto & x = r->record["retranscriptions"];
                    // The latest text: a re-transcription's, else what was typed.
                    std::string t = x.size() ? x[x.size() - 1]["text"].as_string() : r->typed_text();
                    if (t.empty()) t = r->record["final_text"].as_string();
                    size_t b = t.find_first_not_of(' ');
                    copy_to_clipboard(hwnd, b == std::string::npos ? std::string() : t.substr(b));
                    set_text(ID_STATUS, T("copied"));
                }
                return;
            case ID_DELETE:
                if (r && MessageBoxW(hwnd, T("delete_recording_confirm").c_str(), T("btn_delete").c_str(),
                                     MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2) == IDOK) {
                    app_stop_playing();
                    delete_recording(r->id);
                    reload();
                }
                return;
            case ID_RETX_MODEL:
                if (code == CBN_SELCHANGE) {
                    set_text(ID_STATUS, L"");
                    refresh();
                }
                return;
            case ID_RETX:
                if (r) {
                    const ModelSpec & m = combo_index(ID_RETX_MODEL) == 1 ? multilingual_model() : asr_model();
                    app_stop_playing();
                    if (app_retranscribe(r->id, m)) set_text(ID_STATUS, TF("retx_started", {widen(m.display)}));
                    refresh();
                }
                return;
            default: return;
        }
    }

    void on_timer(UINT_PTR id) override {
        if (id == TIMER_PLAY && !app_playing()) {
            KillTimer(hwnd, TIMER_PLAY);
            refresh();
        }
    }

    void on_destroy() override { app_stop_playing(); }
};

RecordingsWindow g_recordings;

// =====================================================================================================================
// Transcribe a File

class TranscribeWindow : public Window {
public:
    void progress(const std::wstring & status, int pct) {
        if (!hwnd) return;
        set_text(ID_STATUS, status);
        HWND bar = ctl(ID_PROGRESS);
        LONG_PTR st = GetWindowLongPtrW(bar, GWL_STYLE);
        if (pct < 0) {
            if (!(st & PBS_MARQUEE)) SetWindowLongPtrW(bar, GWL_STYLE, st | PBS_MARQUEE);
            SendMessageW(bar, PBM_SETMARQUEE, TRUE, 30);
        } else {
            if (st & PBS_MARQUEE) {
                SendMessageW(bar, PBM_SETMARQUEE, FALSE, 0);
                SetWindowLongPtrW(bar, GWL_STYLE, st & ~PBS_MARQUEE);
            }
            SendMessageW(bar, PBM_SETPOS, (WPARAM) pct, 0);
        }
    }

    void result(const FileResult & r) {
        if (!hwnd) open(L"LdwTranscribe", 820, 566, false);
        result_ = r;
        progress(L"", 0);
        if (!r.ok) {
            set_text(ID_STATUS, r.error == "cancelled" ? T("file_cancelled") : TF("file_failed", {widen(r.error)}));
        } else {
            std::wstring s = TF("file_done", {seconds_text(r.audio_seconds), seconds_text(r.asr_seconds)});
            if (r.diar_seconds > 0) s += L" · " + TF("file_done_speakers", {std::to_wstring(r.voices), seconds_text(r.diar_seconds)});
            if (!r.note.empty()) s += L" · " + widen(r.note);
            set_text(ID_STATUS, s);
            SetWindowTextW(ctl(ID_RESULT), crlf(r.text).c_str());
        }
        refresh();
    }

    void refresh() override {
        if (!hwnd) return;
        const bool running = app_file_job_running();
        enable(ID_CHOOSE, !running);
        enable(ID_CANCEL_JOB, running);
        enable(ID_COPY, !running && result_.ok);
        enable(ID_SAVE, !running && result_.ok);
        // The speaker model's state under the checkbox.
        const ModelSpec & d = diarization_model();
        const DownloadStatus dl = app_download();
        const bool spk = app_settings().speakers;
        std::wstring st;
        if (spk) {
            if (model_present(d)) st = T("spk_ready");
            else if (dl.id == d.id) st = TF("state_downloading", {std::to_wstring(dl.total ? dl.done * 100 / dl.total : 0)});
            else st = TF("spk_missing", {std::to_wstring(d.megabytes())});
        }
        set_text(ID_SPK_STATE, st);
        show_ctl(ID_SPK_DOWNLOAD, spk && !model_present(d) && dl.id != d.id);
        enable(ID_SPK_DOWNLOAD, dl.id.empty());
    }

protected:
    enum { ID_CHOOSE = 100, ID_PATH, ID_SPEAKERS, ID_SPK_STATE, ID_SPK_DOWNLOAD, ID_STATUS, ID_PROGRESS, ID_RESULT, ID_COPY,
           ID_SAVE, ID_CANCEL_JOB, ID_HINT };
    FileResult result_;

    std::wstring title() const override { return T("transcribe_title"); }

    void build() override {
        DragAcceptFiles(hwnd, TRUE);
        button(T("btn_choose_file"), 8, 8, 170, ID_CHOOSE, nullptr, true);
        label(result_.path, 186, 13, 626, 18, nullptr, ID_PATH);
        checkbox(T("speakers_label"), app_settings().speakers, 8, 42, 300, ID_SPEAKERS);
        label(L"", 316, 44, 380, 18, nullptr, ID_SPK_STATE);
        button(T("btn_download"), 700, 39, 112, ID_SPK_DOWNLOAD);
        label(L"", 8, 72, 600, 18, nullptr, ID_STATUS);
        add(PROGRESS_CLASSW, L"", 0, 616, 74, 196, 14, ID_PROGRESS);
        edit(L"", 8, 96, 804, 424, ID_RESULT, ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL);
        button(T("btn_copy"), 8, 530, 100, ID_COPY);
        button(T("btn_save"), 114, 530, 120, ID_SAVE);
        button(T("btn_cancel"), 240, 530, 100, ID_CANCEL_JOB);
        label(T("transcribe_hint"), 352, 535, 460, 18, nullptr, ID_HINT);
        if (result_.ok) SetWindowTextW(ctl(ID_RESULT), crlf(result_.text).c_str());
    }

    void start(const std::wstring & path) {
        if (app_file_job_running()) {
            MessageBeep(MB_ICONWARNING);
            return;
        }
        result_ = FileResult();
        result_.path = path;
        set_text(ID_PATH, path);
        set_text(ID_RESULT, L"");
        if (app_transcribe_file(path, app_settings().speakers)) progress(T("file_decoding"), 0);
        refresh();
    }

    void on_drop(const std::wstring & path) override { start(path); }

    void on_command(int id, int, HWND) override {
        switch (id) {
            case ID_CHOOSE: {
                std::wstring f = open_file_dialog(
                    hwnd, T("transcribe_choose"),
                    L"Audio (*.wav;*.mp3;*.flac;*.m4a;*.aac;*.wma;*.ogg;*.opus;*.mp4)\0*.wav;*.mp3;*.flac;*.m4a;*.aac;*.wma;*.ogg;*.opus;*.mp4\0*.*\0*.*\0");
                if (!f.empty()) start(f);
                return;
            }
            case ID_SPEAKERS:
                app_settings().speakers = checked(ID_SPEAKERS);
                app_settings_changed(kChangeSpeakers);
                return;
            case ID_SPK_DOWNLOAD:
                app_start_download(diarization_model());
                return;
            case ID_CANCEL_JOB:
                app_cancel_file_job();
                set_text(ID_STATUS, T("file_cancelling"));
                return;
            case ID_COPY:
                copy_to_clipboard(hwnd, result_.text);
                set_text(ID_STATUS, T("copied"));
                return;
            case ID_SAVE: {
                std::wstring base = result_.path;
                size_t slash = base.find_last_of(L"\\/");
                if (slash != std::wstring::npos) base = base.substr(slash + 1);
                size_t dot = base.find_last_of(L'.');
                if (dot != std::wstring::npos) base = base.substr(0, dot);
                int index = 1;
                std::wstring f = save_file_dialog(hwnd, T("btn_save"), L"Text (*.txt)\0*.txt\0Markdown (*.md)\0*.md\0",
                                                  base, L"txt", &index);
                if (f.empty()) return;
                const std::wstring lf = lower(f);
                const bool md = index == 2 || (lf.size() > 3 && lf.substr(lf.size() - 3) == L".md");
                std::string error;
                std::string body = md ? result_.markdown : result_.text + "\n";
                // Notepad and others read UTF-8 with a BOM without guessing.
                if (!write_utf8_file(f, (md ? "" : "\xEF\xBB\xBF") + body, error))
                    MessageBoxW(hwnd, widen(error).c_str(), L"Live Dictate", MB_OK | MB_ICONERROR);
                else set_text(ID_STATUS, TF("saved_to", {f}));
                return;
            }
            default: return;
        }
    }
};

TranscribeWindow g_transcribe;

// =====================================================================================================================
// First launch

class FirstLaunchWindow : public Window {
public:
    void refresh() override {
        if (!hwnd) return;
        const ModelSpec & m = pick();
        const DownloadStatus dl = app_download();
        bool any = false;
        for (const ModelSpec * r : recognition_models()) any = any || model_present(*r);
        const bool this_dl = dl.id == m.id;
        enable(ID_DOWNLOAD, !model_present(m) && dl.id.empty());
        set_text(ID_DOWNLOAD, model_partial_bytes(m) > 0 && !model_present(m) ? T("btn_resume") : T("btn_download"));
        enable(ID_CANCEL, this_dl);
        SendMessageW(ctl(ID_PROGRESS), PBM_SETPOS,
                     (WPARAM) (this_dl && dl.total ? dl.done * 1000 / dl.total
                               : model_present(m)    ? 1000
                                                     : model_partial_bytes(m) * 1000 / m.total_size()),
                     0);
        std::wstring st = model_state(m);
        if (any && !this_dl) st = TF("first_ready", {widen(resolve_recognition(app_settings().model_id).display)});
        set_text(ID_STATE, st);
        set_text(ID_HINT, TF("first_hint", {key_name({app_settings().hotkey_vk, app_settings().hotkey_extended})}));
    }

protected:
    enum { ID_INTRO = 100, ID_MIC, ID_MODEL, ID_DOWNLOAD, ID_CANCEL, ID_PROGRESS, ID_STATE, ID_HINT, ID_SETTINGS, ID_DONE };
    MicList mics_;

    const ModelSpec & pick() const { return combo_index(ID_MODEL) == 1 ? multilingual_model() : asr_model(); }

    std::wstring title() const override { return T("first_title"); }

    void build() override {
        label(T("first_intro"), 12, 12, 496, 52, nullptr, ID_INTRO);
        label(T("mic_label"), 12, 79, 120, 18);
        mics_ = microphones();
        combo(136, 76, 372, ID_MIC, mics_.labels, mics_.selected);
        label(T("model_label"), 12, 115, 120, 18);
        combo(136, 112, 372, ID_MODEL, {model_label(asr_model()), model_label(multilingual_model())},
              resolve_recognition(app_settings().model_id).id == std::string(multilingual_model().id) ? 1 : 0);
        button(T("btn_download"), 136, 144, 130, ID_DOWNLOAD, nullptr, true);
        button(T("btn_cancel"), 272, 144, 100, ID_CANCEL);
        add(PROGRESS_CLASSW, L"", 0, 136, 178, 372, 14, ID_PROGRESS);
        SendMessageW(ctl(ID_PROGRESS), PBM_SETRANGE32, 0, 1000);
        label(L"", 136, 198, 372, 36, nullptr, ID_STATE);
        label(L"", 12, 242, 496, 52, nullptr, ID_HINT);
        button(T("btn_settings"), 12, 302, 130, ID_SETTINGS);
        button(T("btn_done"), 388, 302, 120, ID_DONE);
    }

    void on_command(int id, int code, HWND) override {
        switch (id) {
            case ID_MIC:
                if (code == CBN_SELCHANGE) apply_microphone(mics_, combo_index(ID_MIC));
                return;
            case ID_MODEL:
                if (code == CBN_SELCHANGE) {
                    // The model picked here is the one to use (selection_after_download keeps it when it arrives).
                    const ModelSpec & m = pick();
                    if (app_settings().model_id != m.id) {
                        app_settings().model_id = m.id;
                        app_settings_changed(kChangeModel);
                    }
                    refresh();
                }
                return;
            case ID_DOWNLOAD: {
                const ModelSpec & m = pick();
                if (app_settings().model_id != m.id) {
                    app_settings().model_id = m.id;
                    app_settings_changed(kChangeModel);
                }
                app_start_download(m);
                return;
            }
            case ID_CANCEL:
                app_cancel_download();
                return;
            case ID_SETTINGS:
                app_open_settings(kTabGeneral);
                return;
            case ID_DONE:
                app_settings().onboarded = true;
                app_settings_changed(kChangeOther);
                close();
                return;
            default: return;
        }
    }
};

FirstLaunchWindow g_first;

}  // namespace

void open_settings_window(int tab) {
    if (tab >= 0) g_settings.tab = tab;
    const bool was_open = g_settings.is_open();
    g_settings.open(L"LdwSettings", 620, 526);
    if (was_open && tab >= 0) g_settings.select(tab);
}

void open_recordings_window() {
    g_recordings.open(L"LdwRecordings", 900, 566);
}

void open_transcribe_window() {
    g_transcribe.open(L"LdwTranscribe", 820, 566);
}

void open_first_launch_window() {
    g_first.open(L"LdwFirstLaunch", 520, 340);
}

bool first_launch_window_open() {
    return g_first.is_open();
}

void transcribe_window_progress(const std::wstring & status, int percent) {
    g_transcribe.progress(status, percent);
}

void transcribe_window_result(const FileResult & r) {
    g_transcribe.result(r);
}

void recordings_window_retranscribed(const std::string & id, bool ok, const std::string & error) {
    if (g_recordings.is_open()) g_recordings.retranscribed(id, ok, error);
}

void recordings_window_changed() {
    if (g_recordings.is_open()) g_recordings.reload();
    g_settings.recordings_changed();
}

}  // namespace ldw
