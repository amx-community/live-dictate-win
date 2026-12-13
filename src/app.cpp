#include "app.h"

#include "capture.h"
#include "engine.h"
#include "jobs.h"
#include "models.h"
#include "paste.h"
#include "resource.h"
#include "util.h"

#include <commdlg.h>
#include <shellapi.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace ldw {

namespace {

constexpr UINT WM_TRAY = WM_APP + 1;
constexpr UINT WM_HOTKEY_DOWN = WM_APP + 2;
constexpr UINT WM_HOTKEY_UP = WM_APP + 3;
constexpr UINT WM_ASR_READY = WM_APP + 4;     // lParam: std::string* error (null: ok)
constexpr UINT WM_ASR_TEXT = WM_APP + 5;      // lParam: std::string* text, wParam: 1 on error
constexpr UINT WM_STATUS = WM_APP + 6;        // lParam: std::wstring* tooltip
constexpr UINT WM_TTS_DONE = WM_APP + 7;      // lParam: std::wstring* message, wParam: 1 on error
constexpr UINT WM_BALLOON = WM_APP + 8;       // lParam: std::pair<std::wstring, std::wstring>* (title, text)
constexpr UINT_PTR TIMER_RESTORE_CLIPBOARD = 1;
constexpr UINT ID_TRAY = 1;
constexpr UINT HOTKEY_VK = VK_F12;

enum Menu : UINT { M_STATUS = 100, M_HINT, M_READ_ALOUD, M_OPEN_MODELS, M_OPEN_LOG, M_QUIT };

enum class State { Loading, Ready, Recording, Recognizing, Error };

struct Tray {
    HINSTANCE instance = nullptr;
    HWND hwnd = nullptr;
    HICON icon_idle = nullptr, icon_rec = nullptr, icon_busy = nullptr;
    UINT taskbar_created = 0;
    State state = State::Loading;
    std::wstring status = L"Starting...";
    std::unique_ptr<Asr> asr;
    Capture capture;
    std::atomic<bool> tts_running{false};
    std::wstring tts_status;
    double rec_started = 0;
    bool dictation = true;  // false: the read-aloud-only process (a file dropped on the exe)
};

Tray * g = nullptr;
HHOOK g_hook = nullptr;
bool g_key_down = false;

HICON load_icon(HINSTANCE inst, int id) {
    const int cx = GetSystemMetrics(SM_CXSMICON), cy = GetSystemMetrics(SM_CYSMICON);
    return (HICON) LoadImageW(inst, MAKEINTRESOURCEW(id), IMAGE_ICON, cx, cy, LR_DEFAULTCOLOR);
}

void copy_trunc(wchar_t * dst, size_t cap, const std::wstring & s) {
    std::wstring t = s.size() < cap ? s : s.substr(0, cap - 2) + L"…";
    wcsncpy_s(dst, cap, t.c_str(), _TRUNCATE);
}

void tray_update(bool add = false) {
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = g->hwnd;
    nid.uID = ID_TRAY;
    nid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE | NIF_SHOWTIP;
    nid.uCallbackMessage = WM_TRAY;
    HICON icon = g->icon_idle;
    if (g->state == State::Recording) icon = g->icon_rec;
    else if (g->state == State::Recognizing || g->state == State::Loading || g->tts_running) icon = g->icon_busy;
    nid.hIcon = icon;
    std::wstring tip = L"Live Dictate: " + g->status;
    if (!g->tts_status.empty()) tip += L"\n" + g->tts_status;
    copy_trunc(nid.szTip, sizeof(nid.szTip) / sizeof(wchar_t), tip);
    if (add) {
        Shell_NotifyIconW(NIM_ADD, &nid);
        nid.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &nid);
    } else {
        Shell_NotifyIconW(NIM_MODIFY, &nid);
    }
}

void balloon(const std::wstring & title, const std::wstring & text, bool error = false) {
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = g->hwnd;
    nid.uID = ID_TRAY;
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = error ? NIIF_ERROR : NIIF_INFO;
    copy_trunc(nid.szInfoTitle, sizeof(nid.szInfoTitle) / sizeof(wchar_t), title);
    copy_trunc(nid.szInfo, sizeof(nid.szInfo) / sizeof(wchar_t), text);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void set_state(State s, const std::wstring & status) {
    g->state = s;
    g->status = status;
    tray_update();
}

void post_status(HWND hwnd, const std::wstring & tip) {
    PostMessageW(hwnd, WM_STATUS, 0, (LPARAM) new std::wstring(tip));
}

void post_balloon(HWND hwnd, const std::wstring & title, const std::wstring & text) {
    PostMessageW(hwnd, WM_BALLOON, 0, (LPARAM) new std::pair<std::wstring, std::wstring>(title, text));
}

// Download progress into the tooltip, every percent.
Progress progress_to_tooltip(HWND hwnd, const ModelSpec & m) {
    auto last = std::make_shared<int>(-1);
    std::wstring name = widen(m.display);
    return [hwnd, last, name](long long done, long long total) {
        int pct = (int) (done * 100 / (total > 0 ? total : 1));
        if (pct != *last) {
            *last = pct;
            post_status(hwnd, L"Downloading " + name + L": " + std::to_wstring(pct) + L"%");
        }
        return true;
    };
}

LRESULT CALLBACK keyboard_hook(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION) {
        auto * k = (KBDLLHOOKSTRUCT *) lp;
        if (k->vkCode == HOTKEY_VK) {
            const bool down = wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN;
            if (down && !g_key_down) {
                g_key_down = true;
                PostMessageW(g->hwnd, WM_HOTKEY_DOWN, 0, 0);
            } else if (!down && g_key_down) {
                g_key_down = false;
                PostMessageW(g->hwnd, WM_HOTKEY_UP, 0, 0);
            }
            return 1;  // F12 belongs to dictation (Notepad would open "Save As")
        }
    }
    return CallNextHookEx(g_hook, code, wp, lp);
}

void load_asr_async(HWND hwnd) {
    std::thread([hwnd] {
        std::string error;
        const ModelSpec & m = asr_model();
        if (!model_present(m)) {
            post_balloon(hwnd, L"Live Dictate",
                         L"Downloading " + widen(m.display) + L" (" + std::to_wstring(m.total_size() / 1000000) +
                             L" MB) for dictation…");
            if (!download_model(m, progress_to_tooltip(hwnd, m), error)) {
                PostMessageW(hwnd, WM_ASR_READY, 0, (LPARAM) new std::string("download failed: " + error));
                return;
            }
        }
        post_status(hwnd, L"Loading " + widen(m.display) + L"…");
        EngineOptions opt;
        auto asr = Asr::load(model_path(m.files[0]), opt, error);
        if (!asr) {
            PostMessageW(hwnd, WM_ASR_READY, 0, (LPARAM) new std::string(error));
            return;
        }
        // Warm up once (first-run allocations), on a second of silence.
        std::string text;
        asr->transcribe(std::vector<float>(16000, 0.0f), text, error);
        g->asr = std::move(asr);
        PostMessageW(hwnd, WM_ASR_READY, 0, 0);
    }).detach();
}

void start_read_aloud(HWND hwnd, const std::wstring & path) {
    if (g->tts_running.exchange(true)) {
        balloon(L"Read aloud", L"Already reading a file aloud.");
        return;
    }
    g->tts_status = L"Reading aloud: starting…";
    tray_update();
    std::thread([hwnd, path] {
        std::string error;
        const ModelSpec & m = tts_model();
        if (!model_present(m)) {
            post_balloon(hwnd, L"Read aloud",
                         L"Downloading " + widen(m.display) + L" (" + std::to_wstring(m.total_size() / 1000000) + L" MB)…");
            if (!download_model(m, progress_to_tooltip(hwnd, m), error)) {
                PostMessageW(hwnd, WM_TTS_DONE, 1, (LPARAM) new std::wstring(L"Download failed: " + widen(error)));
                return;
            }
        }
        const std::wstring wav = replace_extension(path, L".wav");
        ReadAloudStats st;
        EngineOptions opt;
        const double t0 = now_seconds();
        bool ok = read_aloud_file(path, wav, "voice_1", opt, [hwnd](int i, int n) {
            post_status(hwnd, L"\x1F" L"Reading aloud: sentence " + std::to_wstring(i) + L" of " + std::to_wstring(n));
            return true;
        }, st, error);
        if (!ok) {
            logf("read aloud %s failed: %s", narrow(path).c_str(), error.c_str());
            PostMessageW(hwnd, WM_TTS_DONE, 1, (LPARAM) new std::wstring(widen(error)));
            return;
        }
        logf("read aloud %s -> %s: %d sentences, speech %.1f s, synthesis %.1f s (RTF %.3f), %s", narrow(path).c_str(),
             narrow(wav).c_str(), st.sentences, st.speech_seconds, st.synth_seconds,
             st.speech_seconds > 0 ? st.synth_seconds / st.speech_seconds : 0.0, st.impl.c_str());
        wchar_t msg[512];
        swprintf_s(msg, L"Saved %s\n%.0f s of speech in %.1f s.", wav.c_str(), st.audio_seconds, now_seconds() - t0);
        PostMessageW(hwnd, WM_TTS_DONE, 0, (LPARAM) new std::wstring(msg));
    }).detach();
}

void choose_and_read_aloud(HWND hwnd) {
    wchar_t file[MAX_PATH * 4] = L"";
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFilter = L"Text files (*.txt;*.md)\0*.txt;*.md;*.text\0All files\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = (DWORD) (sizeof(file) / sizeof(file[0]));
    ofn.lpstrTitle = L"Read a text file aloud";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER;
    SetForegroundWindow(hwnd);
    if (GetOpenFileNameW(&ofn)) {
        start_read_aloud(hwnd, file);
    } else {
        logf("open file dialog: closed (CommDlgExtendedError %lu)", CommDlgExtendedError());
    }
}

// `anchor`: where the shell wants the menu (NOTIFYICON_VERSION_4 passes it, also for keyboard selection).
void show_menu(HWND hwnd, POINT pt) {
    // The shell may send NIN_KEYSELECT twice for one Enter; the second would arrive inside the menu's modal loop.
    static bool open = false;
    if (open) return;
    open = true;
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING | MF_GRAYED, M_STATUS, g->status.c_str());
    if (g->dictation) AppendMenuW(menu, MF_STRING | MF_GRAYED, M_HINT, L"Hold F12 to dictate");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (g->tts_running ? MF_GRAYED : 0), M_READ_ALOUD, L"&Read a text file aloud…");
    AppendMenuW(menu, MF_STRING, M_OPEN_MODELS, L"Open &models folder");
    AppendMenuW(menu, MF_STRING, M_OPEN_LOG, L"Open &log");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, M_QUIT, L"&Quit");
    SetForegroundWindow(hwnd);
    UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x, pt.y, 0, hwnd, nullptr);
    DestroyMenu(menu);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    open = false;
    logf("menu: %u", cmd);
    switch (cmd) {
        case M_READ_ALOUD: choose_and_read_aloud(hwnd); break;
        case M_OPEN_MODELS: ShellExecuteW(nullptr, L"open", models_dir().c_str(), nullptr, nullptr, SW_SHOWNORMAL); break;
        case M_OPEN_LOG: {
            std::wstring log = app_data_dir() + L"\\live-dictate-win.log";
            ShellExecuteW(nullptr, L"open", log.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            break;
        }
        case M_QUIT: DestroyWindow(hwnd); break;
        default: break;
    }
}

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (g && msg == g->taskbar_created && msg != 0) {
        tray_update(true);
        return 0;
    }
    switch (msg) {
        case WM_TRAY: {
            const UINT ev = LOWORD(lp);
            if (ev == WM_CONTEXTMENU || ev == NIN_SELECT || ev == NIN_KEYSELECT) {
                POINT pt{(short) LOWORD(wp), (short) HIWORD(wp)};
                show_menu(hwnd, pt);
            }
            return 0;
        }
        case WM_HOTKEY_DOWN: {
            if (g->state != State::Ready) {
                MessageBeep(MB_ICONWARNING);
                if (g->state == State::Error) balloon(L"Live Dictate", g->status, true);
                return 0;
            }
            std::string error;
            if (!g->capture.start(error)) {
                logf("capture: %s", error.c_str());
                MessageBeep(MB_ICONERROR);
                balloon(L"Microphone", widen(error), true);
                return 0;
            }
            g->rec_started = now_seconds();
            set_state(State::Recording, L"Recording… release F12 to insert the text");
            return 0;
        }
        case WM_HOTKEY_UP: {
            if (g->state != State::Recording) return 0;
            std::vector<float> samples = g->capture.stop_16k();
            const double held = now_seconds() - g->rec_started;
            logf("recorded %.2f s (held %.2f s)", samples.size() / 16000.0, held);
            if (samples.size() < 16000 / 4) {  // under a quarter of a second: a tap, not speech
                set_state(State::Ready, L"Ready");
                return 0;
            }
            set_state(State::Recognizing, L"Recognizing…");
            std::thread([hwnd, samples = std::move(samples)] {
                std::string text, error;
                bool ok = g->asr->transcribe(samples, text, error);
                logf("asr: %.2f s of audio in %.3f s: %s", samples.size() / 16000.0, g->asr->last_run_seconds,
                     ok ? text.c_str() : error.c_str());
                PostMessageW(hwnd, WM_ASR_TEXT, ok ? 0 : 1, (LPARAM) new std::string(ok ? text : error));
            }).detach();
            return 0;
        }
        case WM_ASR_TEXT: {
            std::unique_ptr<std::string> s((std::string *) lp);
            set_state(State::Ready, L"Ready");
            if (wp) {
                balloon(L"Recognition failed", widen(*s), true);
                return 0;
            }
            if (s->empty()) return 0;
            std::string error;
            if (paste_text(hwnd, *s + " ", error)) {
                SetTimer(hwnd, TIMER_RESTORE_CLIPBOARD, 500, nullptr);
            } else {
                logf("paste: %s", error.c_str());
                balloon(L"Cannot insert the text", widen(error), true);
            }
            return 0;
        }
        case WM_TIMER:
            if (wp == TIMER_RESTORE_CLIPBOARD) {
                KillTimer(hwnd, TIMER_RESTORE_CLIPBOARD);
                restore_clipboard(hwnd);
            }
            return 0;
        case WM_ASR_READY: {
            std::unique_ptr<std::string> e((std::string *) lp);
            if (e) {
                logf("asr: %s", e->c_str());
                set_state(State::Error, L"Error: " + widen(*e));
                balloon(L"Live Dictate", widen(*e), true);
            } else {
                set_state(State::Ready, L"Ready");
                balloon(L"Live Dictate is ready", L"Hold F12 and speak; release it to insert the text.");
            }
            return 0;
        }
        case WM_STATUS: {
            std::unique_ptr<std::wstring> s((std::wstring *) lp);
            if (!s->empty() && (*s)[0] == L'\x1F') {
                g->tts_status = s->substr(1);
            } else if (g->state == State::Loading || g->state == State::Error || !g->dictation) {
                g->status = *s;
            } else {
                g->tts_status = *s;
            }
            tray_update();
            return 0;
        }
        case WM_BALLOON: {
            std::unique_ptr<std::pair<std::wstring, std::wstring>> b((std::pair<std::wstring, std::wstring> *) lp);
            balloon(b->first, b->second);
            return 0;
        }
        case WM_TTS_DONE: {
            std::unique_ptr<std::wstring> m((std::wstring *) lp);
            g->tts_running = false;
            g->tts_status.clear();
            tray_update();
            if (!g->dictation) {
                MessageBoxW(nullptr, m->c_str(), wp ? L"Read aloud failed" : L"Read aloud",
                            MB_OK | MB_SETFOREGROUND | (wp ? MB_ICONERROR : MB_ICONINFORMATION));
                DestroyWindow(hwnd);
            } else {
                balloon(wp ? L"Read aloud failed" : L"Read aloud", *m, wp != 0);
            }
            return 0;
        }
        case WM_DESTROY: {
            NOTIFYICONDATAW nid{};
            nid.cbSize = sizeof(nid);
            nid.hWnd = hwnd;
            nid.uID = ID_TRAY;
            Shell_NotifyIconW(NIM_DELETE, &nid);
            PostQuitMessage(0);
            return 0;
        }
        default: break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

bool create_window(HINSTANCE instance, const wchar_t * cls) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = instance;
    wc.lpszClassName = cls;
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_APP));
    RegisterClassExW(&wc);
    g->hwnd = CreateWindowExW(0, cls, L"Live Dictate", WS_OVERLAPPED, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
    if (!g->hwnd) return false;
    g->taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    g->icon_idle = load_icon(instance, IDI_IDLE);
    g->icon_rec = load_icon(instance, IDI_RECORDING);
    g->icon_busy = load_icon(instance, IDI_BUSY);
    return true;
}

int message_loop() {
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return (int) m.wParam;
}

}  // namespace

int run_tray(HINSTANCE instance) {
    HANDLE single = CreateMutexW(nullptr, TRUE, L"Local\\LiveDictateWin.Tray");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        MessageBoxW(nullptr, L"Live Dictate is already running (see the tray).", L"Live Dictate", MB_OK | MB_ICONINFORMATION);
        return 0;
    }
    log_open(false);
    engine_logging(2);
    logf("live-dictate-win %s starting, %s", LDW_VERSION, engine_version().c_str());
    static Tray tray;
    g = &tray;
    g->instance = instance;
    if (!create_window(instance, L"LiveDictateWinTray")) return 1;
    tray_update(true);
    g_hook = SetWindowsHookExW(WH_KEYBOARD_LL, keyboard_hook, instance, 0);
    if (!g_hook) {
        logf("SetWindowsHookEx failed (%lu)", GetLastError());
        set_state(State::Error, L"Error: cannot watch the F12 key");
    }
    load_asr_async(g->hwnd);
    int rc = message_loop();
    if (g_hook) UnhookWindowsHookEx(g_hook);
    logf("quit");
    CloseHandle(single);
    // Worker threads may still hold the engine: leave without running destructors.
    ExitProcess((UINT) rc);
}

int run_read_aloud_gui(HINSTANCE instance, const std::wstring & text_path) {
    log_open(false);
    engine_logging(2);
    logf("live-dictate-win %s: read aloud %s", LDW_VERSION, narrow(text_path).c_str());
    static Tray tray;
    g = &tray;
    g->instance = instance;
    g->dictation = false;
    g->state = State::Ready;
    g->status = L"Read aloud";
    if (!create_window(instance, L"LiveDictateWinReadAloud")) return 1;
    tray_update(true);
    start_read_aloud(g->hwnd, text_path);
    int rc = message_loop();
    ExitProcess((UINT) rc);
}

}  // namespace ldw
