#include "app.h"

#include "audio.h"
#include "capture.h"
#include "decode.h"
#include "hotkey.h"
#include "i18n.h"
#include "jobs.h"
#include "paste.h"
#include "recordings.h"
#include "resource.h"
#include "speakers.h"
#include "ui.h"
#include "util.h"
#include "windows.h"

#include <mmsystem.h>
#include <shellapi.h>
#include <wtsapi32.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace ldw {

namespace {

constexpr UINT WM_TRAY = WM_APP + 1;
constexpr UINT WM_ASR_READY = WM_APP + 4;     // lParam: LoadDone*
constexpr UINT WM_ASR_TEXT = WM_APP + 5;      // lParam: Dictation*
constexpr UINT WM_STATUS = WM_APP + 6;        // lParam: std::wstring* (read aloud progress)
constexpr UINT WM_TTS_DONE = WM_APP + 7;      // lParam: std::wstring* message, wParam: 1 on error
constexpr UINT WM_BALLOON = WM_APP + 8;       // lParam: std::pair<std::wstring, std::wstring>* (title, text)
constexpr UINT WM_DL_PROGRESS = WM_APP + 9;
constexpr UINT WM_DL_DONE = WM_APP + 10;      // lParam: DownloadDone*
constexpr UINT WM_FILE_PROGRESS = WM_APP + 11;  // lParam: std::pair<std::wstring, int>*
constexpr UINT WM_FILE_DONE = WM_APP + 12;    // lParam: FileResult*
constexpr UINT WM_RETX_DONE = WM_APP + 13;    // lParam: JobDone*
constexpr UINT WM_MODEL_DELETED = WM_APP + 14;  // lParam: JobDone*
constexpr UINT WM_REC_SAVED = WM_APP + 15;
constexpr UINT WM_REBUILD_UI = WM_APP + 16;  // the interface language changed
constexpr UINT_PTR TIMER_RESTORE_CLIPBOARD = 1;
constexpr UINT_PTR TIMER_DOUBLE_TAP = 2;
constexpr UINT ID_TRAY = 1;

enum Menu : UINT {
    M_STATUS = 100, M_HINT, M_DOWNLOAD, M_TRANSCRIBE, M_RECORDINGS, M_READ_ALOUD, M_SETTINGS, M_OPEN_LOG, M_QUIT
};

enum class State { Loading, Ready, Recording, Recognizing, NoModel, Error };

// A thread with a queue of tasks, run one after the other.
class Worker {
public:
    void start() {
        thread_ = std::thread([this] {
            for (;;) {
                std::function<void()> f;
                {
                    std::unique_lock<std::mutex> lock(m_);
                    cv_.wait(lock, [this] { return !q_.empty(); });
                    f = std::move(q_.front());
                    q_.pop_front();
                }
                if (!f) return;
                f();
            }
        });
        thread_.detach();
    }
    void post(std::function<void()> f) {
        std::lock_guard<std::mutex> lock(m_);
        q_.push_back(std::move(f));
        cv_.notify_one();
    }

private:
    std::thread thread_;
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<std::function<void()>> q_;
};

struct LoadDone {
    std::string id, head, error;
};

struct Dictation {
    std::vector<float> samples;
    Transcript transcript;
    std::string error;
    std::string model_id, head, hotwords, language;
};

struct DownloadDone {
    std::string id, error;
    bool ok = false;
};

struct JobDone {
    std::string id, error;
    bool ok = false;
};

struct App {
    HINSTANCE instance = nullptr;
    HWND hwnd = nullptr;
    HICON icon_idle = nullptr, icon_rec = nullptr, icon_busy = nullptr;
    UINT taskbar_created = 0;
    bool dictation = true;  // false: the read-aloud-only process (a file dropped on the exe)
    Settings settings;

    State state = State::Loading;
    std::string error;  // State::Error
    Worker engine;      // the dictation model: load, release, recognize
    Worker files;       // Transcribe a File, re-transcription
    std::mutex model_mutex;
    std::shared_ptr<AsrModel> dict_model;  // the loaded dictation model (shared with file jobs)
    std::string dict_model_id;             // its catalog id (under model_mutex)
    std::unique_ptr<Asr> dict_asr;         // engine worker only
    std::string loaded_id, loaded_head;    // main thread's view of what is loaded
    bool reload_pending = false;           // a model/head change made during a dictation

    Capture capture;
    bool recording = false;
    double rec_started = 0;
    TriggerLogic trigger;
    // What the previous dictation left, for the space between dictations.
    DWORD ledger_pid = 0;
    std::string ledger_text;
    unsigned long resets_at_last_start = 0;
    bool have_last_start = false;
    // The dictation in progress.
    DWORD target_pid = 0;
    std::string target_app, separator, separator_reason;

    std::mutex dl_mutex;
    DownloadStatus dl;
    std::atomic<bool> dl_cancel{false};
    std::map<std::string, std::string> dl_errors;
    bool speakers_download_pending = false;
    std::wstring read_aloud_pending;  // a file waiting for the speech model's download

    std::atomic<bool> file_running{false};
    std::atomic<bool> file_cancel{false};
    std::string busy_model;
    std::atomic<bool> tts_running{false};
    std::wstring tts_status;
    double playing_until = 0;
};

App * g = nullptr;

HICON load_icon(HINSTANCE inst, int id) {
    const int cx = GetSystemMetrics(SM_CXSMICON), cy = GetSystemMetrics(SM_CYSMICON);
    return (HICON) LoadImageW(inst, MAKEINTRESOURCEW(id), IMAGE_ICON, cx, cy, LR_DEFAULTCOLOR);
}

void copy_trunc(wchar_t * dst, size_t cap, const std::wstring & s) {
    std::wstring t = s.size() < cap ? s : s.substr(0, cap - 2) + L"…";
    wcsncpy_s(dst, cap, t.c_str(), _TRUNCATE);
}

KeySpec hotkey_of(const Settings & s) {
    return {s.hotkey_vk, s.hotkey_extended};
}

std::wstring hint_text() {
    const std::wstring key = key_name(hotkey_of(g->settings));
    switch (g->settings.mode) {
        case TriggerMode::Hold: return TF("hint_hold", {key});
        case TriggerMode::Toggle: return TF("hint_toggle", {key});
        case TriggerMode::HoldOrDoubleTap: return TF("hint_doubletap", {key});
    }
    return {};
}

std::wstring status_text() {
    const ModelSpec & m = resolve_recognition(g->settings.model_id);
    switch (g->state) {
        case State::Loading: return TF("status_loading", {widen(m.display)});
        case State::Ready: return T("status_ready");
        case State::Recording: return T("status_recording");
        case State::Recognizing: return T("status_recognizing");
        case State::NoModel: return TF("status_no_model", {widen(m.display)});
        case State::Error: return TF("status_error", {widen(g->error)});
    }
    return {};
}

void tray_update(bool add = false) {
    if (!g->hwnd) return;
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
    std::wstring tip = L"Live Dictate: " + (g->dictation ? status_text() : T("read_aloud"));
    if (!g->tts_status.empty()) tip += L"\n" + g->tts_status;
    {
        std::lock_guard<std::mutex> lock(g->dl_mutex);
        if (!g->dl.id.empty() && g->dl.total > 0)
            tip += L"\n" + TF("downloading_pct", {widen(find_model(g->dl.id)->display),
                                                  std::to_wstring(g->dl.done * 100 / g->dl.total)});
    }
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

void set_state(State s) {
    g->state = s;
    tray_update();
    ui_refresh_all();
}

// --- the dictation model --------------------------------------------------------------------------------------------

void release_dictation_model_on_engine() {
    g->dict_asr.reset();
    std::lock_guard<std::mutex> lock(g->model_mutex);
    g->dict_model.reset();
    g->dict_model_id.clear();
}

// Loads the selected model (or leaves the app in "not downloaded" when it is missing: the other model is never used
// in its place).
void load_dictation_model() {
    if (!g->dictation) return;
    const ModelSpec & m = resolve_recognition(g->settings.model_id);
    const std::string head = g->settings.head;
    g->loaded_id.clear();
    g->loaded_head.clear();
    if (!model_present(m)) {
        logf("model %s is not downloaded", m.id);
        g->engine.post([] { release_dictation_model_on_engine(); });
        set_state(State::NoModel);
        return;
    }
    set_state(State::Loading);
    const std::wstring path = model_path(m.files[0]);
    const std::string id = m.id;
    HWND hwnd = g->hwnd;
    g->engine.post([hwnd, path, id, head] {
        // The old one first: two large models need not be in memory at once.
        release_dictation_model_on_engine();
        auto done = new LoadDone{id, head, ""};
        std::string error;
        auto model = AsrModel::load(path, error);
        std::unique_ptr<Asr> asr;
        if (model) asr = Asr::create(model, head, EngineOptions(), error);
        if (!asr) {
            done->error = error;
        } else {
            // Warm up once (first-run allocations), on a second of silence.
            std::string text;
            asr->transcribe(std::vector<float>(16000, 0.0f), text, error);
            g->dict_asr = std::move(asr);
            std::lock_guard<std::mutex> lock(g->model_mutex);
            g->dict_model = model;
            g->dict_model_id = id;
        }
        PostMessageW(hwnd, WM_ASR_READY, 0, (LPARAM) done);
    });
}

std::shared_ptr<AsrModel> shared_model(const std::string & id) {
    std::lock_guard<std::mutex> lock(g->model_mutex);
    return g->dict_model_id == id ? g->dict_model : nullptr;
}

// --- downloads ------------------------------------------------------------------------------------------------------

void start_read_aloud(const std::wstring & path);

void on_download_done(DownloadDone * d) {
    {
        std::lock_guard<std::mutex> lock(g->dl_mutex);
        g->dl = DownloadStatus();
    }
    const ModelSpec * m = find_model(d->id);
    g->dl_errors[d->id] = d->ok ? "" : d->error;
    if (d->ok && m) {
        logf("download %s: done", m->id);
        if (m->kind == ModelKind::Recognition) {
            std::vector<std::string> installed;
            for (const ModelSpec * r : recognition_models())
                if (model_present(*r)) installed.push_back(r->id);
            const std::string sel = selection_after_download(g->settings.model_id, m->id, installed);
            if (sel != resolve_recognition(g->settings.model_id).id) {
                logf("selection: %s (the only recognition model on disk)", sel.c_str());
                g->settings.model_id = sel;
                save_settings(g->settings);
            }
            if (g->dictation && g->loaded_id.empty() && g->state != State::Loading &&
                model_present(resolve_recognition(g->settings.model_id)))
                load_dictation_model();
        }
        if (!first_launch_window_open()) balloon(L"Live Dictate", TF("download_done", {widen(m->display)}));
        if (m->kind == ModelKind::Speech && !g->read_aloud_pending.empty()) {
            std::wstring p = g->read_aloud_pending;
            g->read_aloud_pending.clear();
            start_read_aloud(p);
        }
    } else if (m) {
        logf("download %s: %s", m->id, d->error.c_str());
        if (d->error != "cancelled") balloon(TF("download_failed_title", {widen(m->display)}), widen(d->error), true);
        if (m->kind == ModelKind::Speech && !g->read_aloud_pending.empty()) {
            g->read_aloud_pending.clear();
            g->tts_running = false;
            g->tts_status.clear();
        }
    }
    // Speakers switched on while another download ran: its model follows.
    if (g->speakers_download_pending) {
        g->speakers_download_pending = false;
        if (g->settings.speakers && !model_present(diarization_model())) app_start_download(diarization_model());
    }
    tray_update();
    ui_refresh_all();
    delete d;
}

// --- dictation ------------------------------------------------------------------------------------------------------

std::string process_name(DWORD pid) {
    std::string name;
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return name;
    wchar_t buf[MAX_PATH * 2];
    DWORD n = (DWORD) (sizeof(buf) / sizeof(buf[0]));
    if (QueryFullProcessImageNameW(p, 0, buf, &n)) {
        std::wstring full(buf, n);
        size_t slash = full.find_last_of(L"\\/");
        name = narrow(slash == std::wstring::npos ? full : full.substr(slash + 1));
    }
    CloseHandle(p);
    return name;
}

bool process_elevated(HANDLE process) {
    HANDLE token = nullptr;
    if (!OpenProcessToken(process, TOKEN_QUERY, &token)) return GetLastError() == ERROR_ACCESS_DENIED;
    TOKEN_ELEVATION e{};
    DWORD n = 0;
    const bool elevated = GetTokenInformation(token, TokenElevation, &e, sizeof(e), &n) && e.TokenIsElevated;
    CloseHandle(token);
    return elevated;
}

// A window of an elevated process ("Run as administrator") when we are not: Windows (UIPI) silently drops the Ctrl+V
// we would send it.
bool foreground_blocks_input(DWORD pid) {
    static const bool self_elevated = process_elevated(GetCurrentProcess());
    if (self_elevated || !pid) return false;
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return GetLastError() == ERROR_ACCESS_DENIED;
    const bool elevated = process_elevated(p);
    CloseHandle(p);
    return elevated;
}

void start_dictation() {
    if (g->recording) return;
    if (g->state != State::Ready) {
        MessageBeep(MB_ICONWARNING);
        if (g->state == State::NoModel) {
            balloon(L"Live Dictate", TF("no_model_balloon", {widen(resolve_recognition(g->settings.model_id).display)}),
                    true);
        } else if (g->state == State::Error) {
            balloon(L"Live Dictate", status_text(), true);
        }
        g->trigger.reset();
        return;
    }
    app_stop_playing();  // the microphone must not hear it
    // A space before this dictation only if it continues the previous one: the same app and nothing since that one
    // began that may have moved the caret, sent or cleared the text.
    HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    if (fg) GetWindowThreadProcessId(fg, &pid);
    const unsigned long resets = hotkey_reset_count();
    const bool reset_by_input = g->have_last_start && resets != g->resets_at_last_start;
    g->resets_at_last_start = resets;
    g->have_last_start = true;
    g->separator.clear();
    if (!g->settings.leading_space) {
        g->separator_reason = "disabled";
    } else if (pid != g->ledger_pid || !pid) {
        g->separator_reason = "different_app";
    } else if (reset_by_input) {
        g->separator_reason = "reset_by_input";
    } else if (g->ledger_text.empty() || std::isspace((unsigned char) g->ledger_text.back())) {
        g->separator_reason = "previous_ends_in_space";
    } else {
        g->separator = " ";
        g->separator_reason = "same_app_continuation";
    }
    g->ledger_pid = pid;
    g->ledger_text.clear();
    g->target_pid = pid;
    g->target_app = process_name(pid);
    std::string error;
    if (!g->capture.start(g->settings.microphone_id, error)) {
        logf("capture: %s", error.c_str());
        MessageBeep(MB_ICONERROR);
        balloon(T("microphone"), widen(error), true);
        g->trigger.reset();
        return;
    }
    g->recording = true;
    hotkey_set_recording(true);
    g->rec_started = now_seconds();
    set_state(State::Recording);
}

void finish_recording(bool cancel) {
    if (!g->recording) return;
    g->recording = false;
    hotkey_set_recording(false);
    KillTimer(g->hwnd, TIMER_DOUBLE_TAP);
    std::vector<float> samples = g->capture.stop_16k();
    const double held = now_seconds() - g->rec_started;
    logf("recorded %.2f s (%.2f s held)%s%s, separator: %s", samples.size() / 16000.0, held, cancel ? ", cancelled" : "",
         g->capture.device_lost() ? ", microphone lost" : "", g->separator_reason.c_str());
    if (g->capture.device_lost()) balloon(T("microphone"), T("microphone_lost"), true);
    auto after = [] {
        if (g->reload_pending) {
            g->reload_pending = false;
            load_dictation_model();
        }
    };
    if (cancel || samples.size() < 16000 / 4) {  // under a quarter of a second: a tap, not speech
        set_state(State::Ready);
        after();
        return;
    }
    set_state(State::Recognizing);
    auto job = new Dictation();
    job->samples = std::move(samples);
    job->model_id = g->loaded_id;
    job->head = g->loaded_head;
    job->hotwords = g->settings.hotwords;
    job->language = effective_language(g->settings.language_hint, resolve_recognition(g->loaded_id));
    HWND hwnd = g->hwnd;
    g->engine.post([hwnd, job] {
        if (!g->dict_asr) {
            job->error = "the model is not loaded";
        } else {
            AsrRequest req;
            req.hotwords = job->hotwords;
            req.language = job->language;
            req.timestamps = true;
            if (!g->dict_asr->transcribe(job->samples, req, job->transcript, job->error) && job->error.empty())
                job->error = "recognition failed";
        }
        PostMessageW(hwnd, WM_ASR_TEXT, 0, (LPARAM) job);
    });
    after();
}

void keep_recording(Dictation * d, const std::string & typed, const std::string & cleaned, bool elevated) {
    Json r = Json::object();
    r.set("app_version", LDW_VERSION);
    r.set("engine", engine_version());
    const ModelSpec * m = find_model(d->model_id);
    Json model = Json::object();
    model.set("id", d->model_id);
    if (m) {
        model.set("file", m->files[0].name);
        model.set("sha256", m->files[0].sha256);
    }
    r.set("model", model);
    Json s = Json::object();
    s.set("head", d->head);
    s.set("hotwords", d->hotwords);
    s.set("language", d->language);
    s.set("return_timestamps", true);
    r.set("settings", s);
    r.set("target_app", g->target_app);  // the program's file name only, never a window title
    r.set("final_text", d->transcript.text);
    r.set("cleaned_text", cleaned);
    r.set("typed_text", typed);
    r.set("leading_separator_reason", g->separator_reason);
    r.set("target_elevated", elevated);
    r.set("recognize_seconds", d->transcript.run_seconds);
    Json words = Json::array();
    for (const auto & w : d->transcript.words) {
        Json x = Json::object();
        x.set("word", w.text);
        x.set("start_sample", (long long) (w.start * 16000 + 0.5));
        x.set("end_sample", (long long) (w.end * 16000 + 0.5));
        x.set("confidence", (double) w.confidence);
        words.push(x);
    }
    r.set("words", words);
    r.set("retranscriptions", Json::array());
    auto samples = std::make_shared<std::vector<float>>(std::move(d->samples));
    auto record = std::make_shared<Json>(std::move(r));
    HWND hwnd = g->hwnd;
    // Off the main thread; a failure is logged (ids and reasons, never the text) and never affects dictation.
    std::thread([hwnd, samples, record] {
        std::string id, error;
        if (save_recording(*samples, *record, id, error)) {
            logf("recording %s kept", id.c_str());
            PostMessageW(hwnd, WM_REC_SAVED, 0, 0);
        } else {
            logf("recording not kept: %s", error.c_str());
        }
    }).detach();
}

void on_dictation_text(Dictation * d) {
    std::unique_ptr<Dictation> job(d);
    if (g->state == State::Recognizing) set_state(g->loaded_id.empty() ? State::NoModel : State::Ready);
    if (!d->error.empty()) {
        logf("asr: %s", d->error.c_str());
        balloon(T("recognition_failed"), widen(d->error), true);
        return;
    }
    logf("asr: %.2f s of audio in %.3f s, %zu words", d->transcript.audio_seconds, d->transcript.run_seconds,
         d->transcript.words.size());
    const std::string cleaned = app_cleanup().apply(d->transcript.text);
    const std::string typed = cleaned.empty() ? std::string() : g->separator + cleaned;
    bool elevated = false;
    if (!typed.empty()) {
        HWND fg = GetForegroundWindow();
        DWORD pid = 0;
        if (fg) GetWindowThreadProcessId(fg, &pid);
        elevated = foreground_blocks_input(pid);
        std::string error;
        if (elevated) {
            // Windows would drop our Ctrl+V without a word: leave the text on the clipboard and say so.
            copy_to_clipboard(g->hwnd, cleaned);
            logf("paste: the focused window runs as administrator; text left on the clipboard");
            balloon(T("elevated_title"), TF("elevated_text", {widen(process_name(pid))}), true);
        } else if (paste_text(g->hwnd, typed, error)) {
            SetTimer(g->hwnd, TIMER_RESTORE_CLIPBOARD, 500, nullptr);
            g->ledger_text = cleaned;
        } else {
            logf("paste: %s", error.c_str());
            balloon(T("cannot_insert"), widen(error), true);
        }
    }
    if (g->settings.keep_recordings) keep_recording(d, elevated ? std::string() : typed, cleaned, elevated);
}

void on_hotkey(UINT msg) {
    const double t = now_seconds();
    using A = TriggerLogic::Action;
    A a = A::None;
    if (msg == WM_HK_DOWN) a = g->trigger.down(t, g->recording);
    else if (msg == WM_HK_UP) a = g->trigger.up(t, g->recording);
    switch (a) {
        case A::Start: start_dictation(); break;
        case A::Stop: finish_recording(false); break;
        case A::Cancel: finish_recording(true); break;
        case A::None: break;
    }
    if (g->trigger.waiting_for_second_tap()) SetTimer(g->hwnd, TIMER_DOUBLE_TAP, 50, nullptr);
}

// --- read aloud -----------------------------------------------------------------------------------------------------

void start_read_aloud(const std::wstring & path) {
    if (g->tts_running && g->read_aloud_pending.empty()) {
        balloon(T("read_aloud"), T("read_aloud_busy"));
        return;
    }
    g->tts_running = true;
    const ModelSpec & m = tts_model();
    if (!model_present(m)) {
        g->read_aloud_pending = path;
        g->tts_status = TF("downloading_model", {widen(m.display)});
        tray_update();
        if (!app_start_download(m)) {
            // Another download runs: it would have to finish first.
            g->read_aloud_pending.clear();
            g->tts_running = false;
            g->tts_status.clear();
            balloon(T("read_aloud"), T("download_busy"), true);
            if (!g->dictation) DestroyWindow(g->hwnd);
        } else {
            balloon(T("read_aloud"), TF("downloading_model_size", {widen(m.display), std::to_wstring(m.megabytes())}));
        }
        return;
    }
    g->tts_status = T("read_aloud_starting");
    tray_update();
    HWND hwnd = g->hwnd;
    std::thread([hwnd, path] {
        std::string error;
        const std::wstring wav = replace_extension(path, L".wav");
        ReadAloudStats st;
        EngineOptions opt;
        const double t0 = now_seconds();
        bool ok = read_aloud_file(path, wav, "voice_1", opt, [hwnd](int i, int n) {
            PostMessageW(hwnd, WM_STATUS, 0,
                         (LPARAM) new std::wstring(TF("read_aloud_progress", {std::to_wstring(i), std::to_wstring(n)})));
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
        wchar_t secs[64], took[64];
        swprintf_s(secs, L"%.0f", st.audio_seconds);
        swprintf_s(took, L"%.1f", now_seconds() - t0);
        PostMessageW(hwnd, WM_TTS_DONE, 0, (LPARAM) new std::wstring(TF("read_aloud_saved", {wav, secs, took})));
    }).detach();
}

void choose_and_read_aloud(HWND hwnd) {
    SetForegroundWindow(hwnd);
    std::wstring file =
        open_file_dialog(hwnd, T("read_aloud_choose"), L"Text (*.txt;*.md)\0*.txt;*.md;*.text\0*.*\0*.*\0");
    if (!file.empty()) start_read_aloud(file);
}

// --- the tray -------------------------------------------------------------------------------------------------------

void show_menu(HWND hwnd, POINT pt) {
    // The shell may send NIN_KEYSELECT twice for one Enter; the second would arrive inside the menu's modal loop.
    static bool open = false;
    if (open) return;
    open = true;
    HMENU menu = CreatePopupMenu();
    std::wstring status = g->dictation ? status_text() : T("read_aloud");
    AppendMenuW(menu, MF_STRING | MF_GRAYED, M_STATUS, status.c_str());
    if (g->dictation) {
        std::wstring hint = hint_text();
        AppendMenuW(menu, MF_STRING | MF_GRAYED, M_HINT, hint.c_str());
    }
    DownloadStatus dl = app_download();
    if (!dl.id.empty()) {
        const int pct = dl.total > 0 ? (int) (dl.done * 100 / dl.total) : 0;
        std::wstring s = TF("menu_download_cancel", {widen(find_model(dl.id)->display), std::to_wstring(pct)});
        AppendMenuW(menu, MF_STRING, M_DOWNLOAD, s.c_str());
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    if (g->dictation) {
        AppendMenuW(menu, MF_STRING, M_TRANSCRIBE, T("menu_transcribe").c_str());
        AppendMenuW(menu, MF_STRING, M_RECORDINGS, T("menu_recordings").c_str());
    }
    AppendMenuW(menu, MF_STRING | (g->tts_running ? MF_GRAYED : 0), M_READ_ALOUD, T("menu_read_aloud").c_str());
    if (g->dictation) AppendMenuW(menu, MF_STRING, M_SETTINGS, T("menu_settings").c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, M_OPEN_LOG, T("menu_open_log").c_str());
    AppendMenuW(menu, MF_STRING, M_QUIT, T("menu_quit").c_str());
    SetForegroundWindow(hwnd);
    UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x, pt.y, 0, hwnd, nullptr);
    DestroyMenu(menu);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    open = false;
    logf("menu: %u", cmd);
    switch (cmd) {
        case M_DOWNLOAD: app_cancel_download(); break;
        case M_TRANSCRIBE: app_open_transcribe(); break;
        case M_RECORDINGS: app_open_recordings(); break;
        case M_READ_ALOUD: choose_and_read_aloud(hwnd); break;
        case M_SETTINGS: app_open_settings(); break;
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
                if (wp == 0) GetCursorPos(&pt);
                show_menu(hwnd, pt);
            }
            return 0;
        }
        case WM_COPYDATA:
            // Started again: the second copy asks this one to open Settings.
            app_open_settings();
            return TRUE;
        case WM_HK_DOWN:
        case WM_HK_UP:
            on_hotkey(msg);
            return 0;
        case WM_HK_ESCAPE:
            if (g->recording) {
                logf("Esc: dictation cancelled");
                g->trigger.reset();
                finish_recording(true);
            }
            return 0;
        case WM_HK_CAPTURED:
            // Settings asked for "press a key": forward it there.
            if (HWND w = FindWindowW(L"LdwSettings", nullptr)) PostMessageW(w, WM_HK_CAPTURED, wp, lp);
            return 0;
        case WM_ASR_TEXT:
            on_dictation_text((Dictation *) lp);
            return 0;
        case WM_TIMER:
            if (wp == TIMER_RESTORE_CLIPBOARD) {
                KillTimer(hwnd, TIMER_RESTORE_CLIPBOARD);
                restore_clipboard(hwnd);
            } else if (wp == TIMER_DOUBLE_TAP) {
                if (!g->trigger.waiting_for_second_tap()) {
                    KillTimer(hwnd, TIMER_DOUBLE_TAP);
                } else if (g->trigger.tick(now_seconds(), g->recording) == TriggerLogic::Action::Cancel) {
                    KillTimer(hwnd, TIMER_DOUBLE_TAP);
                    logf("a single tap: not a dictation");
                    finish_recording(true);
                }
            }
            return 0;
        case WM_ASR_READY: {
            std::unique_ptr<LoadDone> d((LoadDone *) lp);
            if (d->id != resolve_recognition(g->settings.model_id).id || d->head != g->settings.head) {
                // The selection changed while it loaded: the newer load is queued after it.
            } else if (!d->error.empty()) {
                logf("asr: %s", d->error.c_str());
                g->error = d->error;
                set_state(State::Error);
                balloon(L"Live Dictate", widen(d->error), true);
            } else {
                g->loaded_id = d->id;
                g->loaded_head = d->head;
                if (g->state == State::Loading) set_state(State::Ready);
                static bool first = true;
                if (first && !first_launch_window_open()) balloon(T("ready_title"), hint_text());
                first = false;
            }
            return 0;
        }
        case WM_STATUS: {
            std::unique_ptr<std::wstring> s((std::wstring *) lp);
            g->tts_status = *s;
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
            ui_refresh_all();
            if (!g->dictation) {
                MessageBoxW(nullptr, m->c_str(), wp ? T("read_aloud_failed").c_str() : T("read_aloud").c_str(),
                            MB_OK | MB_SETFOREGROUND | (wp ? MB_ICONERROR : MB_ICONINFORMATION));
                DestroyWindow(hwnd);
            } else {
                balloon(wp ? T("read_aloud_failed") : T("read_aloud"), *m, wp != 0);
            }
            return 0;
        }
        case WM_DL_PROGRESS:
            tray_update();
            ui_refresh_all();
            return 0;
        case WM_DL_DONE:
            on_download_done((DownloadDone *) lp);
            if (!g->dictation && !g->tts_running) DestroyWindow(hwnd);
            return 0;
        case WM_FILE_PROGRESS: {
            std::unique_ptr<std::pair<std::wstring, int>> p((std::pair<std::wstring, int> *) lp);
            transcribe_window_progress(p->first, p->second);
            return 0;
        }
        case WM_FILE_DONE: {
            std::unique_ptr<FileResult> r((FileResult *) lp);
            g->file_running = false;
            g->busy_model.clear();
            transcribe_window_result(*r);
            ui_refresh_all();
            return 0;
        }
        case WM_RETX_DONE: {
            std::unique_ptr<JobDone> d((JobDone *) lp);
            g->file_running = false;
            g->busy_model.clear();
            recordings_window_retranscribed(d->id, d->ok, d->error);
            ui_refresh_all();
            return 0;
        }
        case WM_MODEL_DELETED: {
            std::unique_ptr<JobDone> d((JobDone *) lp);
            if (!d->ok) MessageBoxW(nullptr, widen(d->error).c_str(), L"Live Dictate", MB_OK | MB_ICONERROR);
            g->dl_errors.erase(d->id);
            ui_refresh_all();
            tray_update();
            return 0;
        }
        case WM_REC_SAVED:
            recordings_window_changed();
            return 0;
        case WM_REBUILD_UI:
            ui_rebuild_all();
            tray_update();
            return 0;
        case WM_WTSSESSION_CHANGE:
            if (wp == WTS_SESSION_UNLOCK || wp == WTS_REMOTE_CONNECT || wp == WTS_CONSOLE_CONNECT) hotkey_reinstall();
            return 0;
        case WM_POWERBROADCAST:
            if (wp == PBT_APMRESUMEAUTOMATIC || wp == PBT_APMRESUMESUSPEND) hotkey_reinstall();
            return TRUE;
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
        if (ui_dispatch(m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return (int) m.wParam;
}

void init_common(HINSTANCE instance) {
    static App app;
    g = &app;
    g->instance = instance;
    g->settings = load_settings();
    set_ui_language(g->settings.language);
    g->trigger.set_mode(g->settings.mode);
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES | ICC_LISTVIEW_CLASSES | ICC_TAB_CLASSES |
                                              ICC_PROGRESS_CLASS | ICC_BAR_CLASSES};
    InitCommonControlsEx(&icc);
    g->engine.start();
    g->files.start();
}

void post_file_progress(HWND hwnd, const std::wstring & s, int pct) {
    PostMessageW(hwnd, WM_FILE_PROGRESS, 0, (LPARAM) new std::pair<std::wstring, int>(s, pct));
}

// The model for a background job: the dictation's own when it is the same (shared, with a session of its own), else
// loaded for the run.
std::shared_ptr<AsrModel> job_model(const ModelSpec & m, std::string & error) {
    if (auto shared = shared_model(m.id)) return shared;
    if (!model_present(m)) {
        error = narrow(TF("model_not_downloaded", {widen(m.display)}));
        return nullptr;
    }
    return AsrModel::load(model_path(m.files[0]), error);
}

std::string file_name_of(const std::wstring & path) {
    size_t s = path.find_last_of(L"\\/");
    return narrow(s == std::wstring::npos ? path : path.substr(s + 1));
}

}  // namespace

// --- the API for the windows ----------------------------------------------------------------------------------------

Settings & app_settings() {
    return g->settings;
}

void app_settings_changed(unsigned what) {
    save_settings(g->settings);
    if (what & kChangeHotkey) set_hotkey(hotkey_of(g->settings));
    if (what & kChangeMode) g->trigger.set_mode(g->settings.mode);
    if (what & kChangeLanguage) {
        set_ui_language(g->settings.language);
        // Posted: the combo that changed it is destroyed by the rebuild.
        PostMessageW(g->hwnd, WM_REBUILD_UI, 0, 0);
    }
    if (what & (kChangeModel | kChangeHead)) {
        // A change made during a dictation waits until it stops.
        if (g->recording || g->state == State::Recognizing) g->reload_pending = true;
        else load_dictation_model();
    }
    if ((what & kChangeSpeakers) && g->settings.speakers && !model_present(diarization_model())) {
        // Switching Speakers on downloads its model (after a download in progress).
        if (!app_start_download(diarization_model())) g->speakers_download_pending = true;
    }
    tray_update();
    ui_refresh_all();
}

DownloadStatus app_download() {
    std::lock_guard<std::mutex> lock(g->dl_mutex);
    return g->dl;
}

std::string app_download_error(const std::string & id) {
    auto it = g->dl_errors.find(id);
    return it == g->dl_errors.end() ? std::string() : it->second;
}

bool app_start_download(const ModelSpec & m) {
    {
        std::lock_guard<std::mutex> lock(g->dl_mutex);
        if (!g->dl.id.empty()) return false;  // one download at a time
        g->dl.id = m.id;
        g->dl.done = model_partial_bytes(m);
        g->dl.total = m.total_size();
    }
    g->dl_cancel = false;
    g->dl_errors[m.id].clear();
    logf("download %s: start (%lld bytes already on disk)", m.id, model_partial_bytes(m));
    HWND hwnd = g->hwnd;
    const ModelSpec * spec = &m;
    std::thread([hwnd, spec] {
        auto last = std::make_shared<double>(0);
        std::string error;
        const bool ok = download_model(*spec, [hwnd, last](long long done, long long total) {
            {
                std::lock_guard<std::mutex> lock(g->dl_mutex);
                g->dl.done = done;
                g->dl.total = total;
            }
            const double t = now_seconds();
            if (t - *last > 0.25) {
                *last = t;
                PostMessageW(hwnd, WM_DL_PROGRESS, 0, 0);
            }
            return !g->dl_cancel.load();
        }, error);
        PostMessageW(hwnd, WM_DL_DONE, 0, (LPARAM) new DownloadDone{spec->id, error, ok});
    }).detach();
    tray_update();
    ui_refresh_all();
    return true;
}

void app_cancel_download() {
    g->dl_cancel = true;
}

void app_delete_model(HWND owner, const ModelSpec & m) {
    const std::string downloading = app_download().id;
    Deletion d = plan_deletion(m, g->settings.model_id, g->settings.speakers, g->recording, downloading,
                               app_busy_model(), g->tts_running);
    // A file being transcribed with Speakers holds the speaker model.
    if (d.blocked == Deletion::Blocked::None && m.kind == ModelKind::Diarization && g->file_running)
        d.blocked = Deletion::Blocked::Retranscribing;
    const char * why = nullptr;
    switch (d.blocked) {
        case Deletion::Blocked::Downloading: why = "delete_blocked_downloading"; break;
        case Deletion::Blocked::Dictating: why = "delete_blocked_dictating"; break;
        case Deletion::Blocked::Retranscribing: why = "delete_blocked_busy"; break;
        case Deletion::Blocked::Speaking: why = "delete_blocked_speaking"; break;
        case Deletion::Blocked::None: break;
    }
    if (why) {
        MessageBoxW(owner, T(why).c_str(), L"Live Dictate", MB_OK | MB_ICONINFORMATION);
        return;
    }
    std::wstring q = TF("delete_confirm", {widen(m.display), std::to_wstring(m.megabytes())});
    if (d.unloads_dictation_model) q += L"\n\n" + TF("delete_confirm_selected", {widen(m.display)});
    if (d.switches_speakers_off) q += L"\n\n" + T("delete_confirm_speakers");
    if (MessageBoxW(owner, q.c_str(), T("delete_title").c_str(), MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2) != IDOK)
        return;
    if (d.switches_speakers_off) {
        g->settings.speakers = false;
        save_settings(g->settings);
    }
    if (d.unloads_dictation_model) {
        g->loaded_id.clear();
        set_state(State::NoModel);
    }
    const bool unload = d.unloads_dictation_model;
    const ModelSpec * spec = &m;
    HWND hwnd = g->hwnd;
    // On the engine queue: a model is released (its file closed) before the file is removed.
    g->engine.post([hwnd, spec, unload] {
        if (unload) release_dictation_model_on_engine();
        auto done = new JobDone{spec->id, "", false};
        done->ok = delete_model_files(*spec, done->error);
        PostMessageW(hwnd, WM_MODEL_DELETED, 0, (LPARAM) done);
    });
}

void app_use_model(const ModelSpec & m) {
    if (m.kind != ModelKind::Recognition || !model_present(m)) return;
    g->settings.model_id = m.id;
    app_settings_changed(kChangeModel);
}

bool app_dictating() {
    return g->recording;
}

bool app_file_job_running() {
    return g->file_running;
}

bool app_tts_running() {
    return g->tts_running;
}

std::string app_busy_model() {
    return g->file_running ? g->busy_model : std::string();
}

std::wstring app_status_text() {
    return status_text();
}

void app_open_settings(int tab) {
    open_settings_window(tab);
}

void app_open_recordings() {
    open_recordings_window();
}

void app_open_transcribe() {
    open_transcribe_window();
}

void app_open_first_launch() {
    open_first_launch_window();
}

std::wstring user_rules_path() {
    return app_data_dir() + L"\\replacements.tsv";
}

std::vector<ReplacementRule> load_user_rules() {
    return load_rules_file(user_rules_path());
}

bool save_user_rules(const std::vector<ReplacementRule> & rules) {
    std::string error;
    if (!write_utf8_file(user_rules_path(), rules_tsv(rules), error)) {
        logf("replacements: %s", error.c_str());
        return false;
    }
    return true;
}

TextCleanup app_cleanup() {
    CleanupSettings c;
    c.builtin = g->settings.repl_builtin;
    c.builtin_common = g->settings.repl_common_words;
    c.fillers = g->settings.fillers;
    c.leading = g->settings.leading_fillers;
    c.hesitations = g->settings.hesitations;
    return c.make(load_user_rules());
}

bool app_transcribe_file(const std::wstring & path, bool speakers) {
    if (g->file_running) return false;
    const ModelSpec & m = resolve_recognition(g->settings.model_id);
    if (!model_present(m)) {
        FileResult r;
        r.path = path;
        r.error = narrow(TF("model_not_downloaded", {widen(m.display)}));
        transcribe_window_result(r);
        return false;
    }
    if (speakers && !model_present(diarization_model())) {
        FileResult r;
        r.path = path;
        r.error = narrow(T("speakers_model_missing"));
        transcribe_window_result(r);
        return false;
    }
    g->file_running = true;
    g->file_cancel = false;
    g->busy_model = m.id;
    const ModelSpec * spec = &m;
    const std::string head = g->settings.head, hotwords = g->settings.hotwords;
    const std::string language = effective_language(g->settings.language_hint, m);
    TextCleanup cleanup = app_cleanup();
    HWND hwnd = g->hwnd;
    g->files.post([=] {
        auto r = new FileResult();
        r->path = path;
        const double t0 = now_seconds();
        post_file_progress(hwnd, T("file_decoding"), 0);
        DecodedAudio audio;
        std::string error;
        auto finish = [&] { PostMessageW(hwnd, WM_FILE_DONE, 0, (LPARAM) r); };
        if (!decode_audio_file(path, audio, error, [&](double f) {
                post_file_progress(hwnd, T("file_decoding"), (int) (f * 100));
                return !g->file_cancel.load();
            })) {
            r->error = error;
            return finish();
        }
        r->audio_seconds = audio.seconds();
        r->decode_seconds = now_seconds() - t0;
        logf("file %s: %.1f s of audio (%d Hz, %d ch) decoded in %.2f s", narrow(path).c_str(), r->audio_seconds,
             audio.source_rate, audio.source_channels, r->decode_seconds);
        post_file_progress(hwnd, TF("file_recognizing", {widen(spec->display)}), -1);
        auto model = job_model(*spec, error);
        std::unique_ptr<Asr> asr;
        if (model) asr = Asr::create(model, head, EngineOptions(), error);
        Transcript t;
        AsrRequest req;
        req.hotwords = hotwords;
        req.language = language;
        req.timestamps = true;
        if (!asr || !asr->transcribe(audio.samples, req, t, error)) {
            r->error = error;
            return finish();
        }
        asr.reset();
        model.reset();
        r->asr_seconds = t.run_seconds;
        logf("file %s: recognized in %.2f s, %zu words, %zu segments", narrow(path).c_str(), t.run_seconds,
             t.words.size(), t.segments.size());
        if (g->file_cancel) {
            r->error = "cancelled";
            return finish();
        }
        // Cleaned text and segments; the words stay as recognized.
        Transcript shown = t;
        shown.text = cleanup.apply(t.text);
        for (auto & s : shown.segments) s.text = cleanup.apply(s.text);
        r->text = shown.timestamped();
        r->markdown = "# " + file_name_of(path) + "\n\n";
        {
            std::vector<TimedText> lines = shown.segments;
            if (lines.empty() && !shown.text.empty()) lines.push_back({0, t.audio_seconds, shown.text, 0});
            for (const auto & l : lines) r->markdown += "**[" + Transcript::clock(l.start) + "]** " + l.text + "\n\n";
        }
        if (speakers) {
            post_file_progress(hwnd, T("file_speakers"), 0);
            const double d0 = now_seconds();
            auto diar = Diarizer::load(model_path(diarization_model().files[0]), EngineOptions(), error);
            std::vector<SpeakerTurnRaw> raw;
            if (!diar || !diar->diarize(audio.samples, raw, [&](size_t done_samples, size_t total) {
                    post_file_progress(hwnd, T("file_speakers"),
                                       (int) (done_samples * 100 / std::max<size_t>(1, total)));
                    return !g->file_cancel.load();
                }, error)) {
                // The transcript is still shown.
                r->note = narrow(TF("speakers_failed", {widen(error)}));
            } else {
                r->diar_seconds = now_seconds() - d0;
                std::vector<SpeakerTurn> turns;
                for (const auto & x : raw) turns.push_back({x.start, x.end, x.voice, x.confidence});
                std::vector<TimedWord> words;
                for (const auto & w : t.words) words.push_back({w.start, w.end, w.text});
                SpeakerTranscript st = cleaned(attribute_speakers(words, turns), cleanup);
                r->voices = (int) st.speakers.size();
                logf("file %s: %zu speaker turns, %d voices, diarization %.2f s", narrow(path).c_str(), raw.size(),
                     r->voices, r->diar_seconds);
                if (st.speakers.size() >= 2) {
                    r->text = st.text();
                    r->markdown = "# " + file_name_of(path) + "\n\n";
                    for (const auto & rep : st.replicas)
                        r->markdown += "**" + rep.speaker + "** [" + SpeakerTranscript::clock(rep.start) + "]: " +
                                       rep.text + "\n\n";
                } else {
                    r->note = narrow(T("speakers_one_voice"));
                }
            }
        }
        r->ok = true;
        finish();
    });
    return true;
}

void app_cancel_file_job() {
    g->file_cancel = true;
}

bool app_retranscribe(const std::string & id, const ModelSpec & m) {
    if (g->file_running) return false;
    g->file_running = true;
    g->file_cancel = false;
    g->busy_model = m.id;
    const ModelSpec * spec = &m;
    const std::string head = g->settings.head, hotwords = g->settings.hotwords;
    const std::string language = effective_language(g->settings.language_hint, m);
    TextCleanup cleanup = app_cleanup();
    HWND hwnd = g->hwnd;
    g->files.post([=] {
        auto done = new JobDone{id, "", false};
        Recording rec;
        std::vector<float> samples;
        std::string error;
        if (!load_recording(id, rec)) {
            error = "recording not found";
        } else if (read_recording_audio(rec, samples, error)) {
            auto model = job_model(*spec, error);
            std::unique_ptr<Asr> asr;
            if (model) asr = Asr::create(model, head, EngineOptions(), error);
            AsrRequest req;
            req.hotwords = hotwords;
            req.language = language;
            Transcript t;
            if (asr && asr->transcribe(samples, req, t, error)) {
                Json e = Json::object();
                e.set("created_at", utc_timestamp());
                Json mj = Json::object();
                mj.set("id", spec->id);
                mj.set("file", spec->files[0].name);
                e.set("model", mj);
                e.set("mode", "offline");
                e.set("head", head);
                e.set("hotwords", hotwords);
                e.set("language", language);
                e.set("raw_text", t.text);
                e.set("text", cleanup.apply(t.text));
                e.set("recognize_seconds", t.run_seconds);
                done->ok = append_retranscription(id, e, error);
                logf("recording %s re-transcribed with %s in %.2f s", id.c_str(), spec->id, t.run_seconds);
            }
        }
        done->error = error;
        PostMessageW(hwnd, WM_RETX_DONE, 0, (LPARAM) done);
    });
    return true;
}

void app_play(const std::wstring & wav) {
    Pcm pcm;
    std::string error;
    if (!read_wav(wav, pcm, error)) return;
    PlaySoundW(wav.c_str(), nullptr, SND_FILENAME | SND_ASYNC | SND_NODEFAULT);
    g->playing_until = now_seconds() + pcm.seconds();
}

void app_stop_playing() {
    if (g->playing_until > 0) PlaySoundW(nullptr, nullptr, 0);
    g->playing_until = 0;
}

bool app_playing() {
    return now_seconds() < g->playing_until;
}

int run_tray(HINSTANCE instance) {
    HANDLE single = CreateMutexW(nullptr, TRUE, L"Local\\LiveDictateWin.Tray");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        // Started again: the running copy opens Settings.
        if (HWND other = FindWindowW(L"LiveDictateWinTray", nullptr)) {
            COPYDATASTRUCT cd{1, 0, nullptr};
            AllowSetForegroundWindow(ASFW_ANY);
            SendMessageW(other, WM_COPYDATA, 0, (LPARAM) &cd);
        }
        return 0;
    }
    log_open(false);
    engine_logging(2);
    logf("live-dictate-win %s starting, %s", LDW_VERSION, engine_version().c_str());
    init_common(instance);
    if (!create_window(instance, L"LiveDictateWinTray")) return 1;
    tray_update(true);
    WTSRegisterSessionNotification(g->hwnd, NOTIFY_FOR_THIS_SESSION);
    if (!start_hotkey(g->hwnd, hotkey_of(g->settings))) {
        g->error = "cannot watch the keyboard (SetWindowsHookEx)";
        set_state(State::Error);
    }
    load_dictation_model();
    bool any_model = false;
    for (const ModelSpec * m : recognition_models()) any_model = any_model || model_present(*m);
    if (!any_model) open_first_launch_window();
    int rc = message_loop();
    stop_hotkey();
    logf("quit");
    CloseHandle(single);
    // Worker threads may still hold the engine: leave without running destructors.
    ExitProcess((UINT) rc);
}

int run_read_aloud_gui(HINSTANCE instance, const std::wstring & text_path) {
    log_open(false);
    engine_logging(2);
    logf("live-dictate-win %s: read aloud %s", LDW_VERSION, narrow(text_path).c_str());
    init_common(instance);
    g->dictation = false;
    g->state = State::Ready;
    if (!create_window(instance, L"LiveDictateWinReadAloud")) return 1;
    tray_update(true);
    start_read_aloud(text_path);
    int rc = message_loop();
    ExitProcess((UINT) rc);
}

}  // namespace ldw
