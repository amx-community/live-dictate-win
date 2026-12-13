#pragma once

#include "cleanup.h"
#include "engine.h"
#include "models.h"
#include "settings.h"

#include <string>

#include <windows.h>

namespace ldw {

// The tray app: dictation on the chosen key into the focused window; the tray menu opens Settings, My Recordings,
// Transcribe a File and Read Aloud.
int run_tray(HINSTANCE instance);
// A text file dropped on the exe: read it aloud into <file>.wav, progress in the tray, a message box at the end.
int run_read_aloud_gui(HINSTANCE instance, const std::wstring & text_path);

// --- What the windows ask of the app (main thread only) ---

Settings & app_settings();
// Settings changed in a window: store them and apply what changed.
enum SettingsChange : unsigned {
    kChangeHotkey = 1,
    kChangeMode = 2,
    kChangeLanguage = 4,
    kChangeModel = 8,      // recognition model: unload the old one, load the new one (after a dictation in progress)
    kChangeHead = 16,      // e2e/raw: a new session
    kChangeOther = 32,     // stored only (applies from the next use)
    kChangeSpeakers = 64,  // Speakers switched (on: download the speaker model if missing)
};
void app_settings_changed(unsigned what);

struct DownloadStatus {
    std::string id;  // the model downloading now; empty: none
    long long done = 0, total = 0;
};
DownloadStatus app_download();
// The last failure of a model's download ("" none; "cancelled" when stopped).
std::string app_download_error(const std::string & id);
bool app_start_download(const ModelSpec & m);
void app_cancel_download();
// Settings > Models > Delete...: the rules of the Mac app (plan_deletion), a confirmation, then the files go.
void app_delete_model(HWND owner, const ModelSpec & m);
// Settings > Models > Use: a downloaded recognition model becomes the selection.
void app_use_model(const ModelSpec & m);
bool app_dictating();
bool app_file_job_running();
bool app_tts_running();
// The recognition model a file transcription or re-transcription runs with ("" none).
std::string app_busy_model();
// A short status for the windows ("Ready", "GigaAM-v4 is not downloaded", ...).
std::wstring app_status_text();

void app_open_settings(int tab = -1);
void app_open_recordings();
void app_open_transcribe();
void app_open_first_launch();

// Background jobs; the results come back to the windows (windows.h).
bool app_transcribe_file(const std::wstring & path, bool speakers);
void app_cancel_file_job();
bool app_retranscribe(const std::string & recording_id, const ModelSpec & m);
// Playback of a kept recording (one at a time; a dictation stops it).
void app_play(const std::wstring & wav);
void app_stop_playing();
bool app_playing();

// The text cleanup the settings ask for (replacements, fillers), with the user's rules from replacements.tsv.
TextCleanup app_cleanup();
std::vector<ReplacementRule> load_user_rules();
bool save_user_rules(const std::vector<ReplacementRule> & rules);
std::wstring user_rules_path();

}  // namespace ldw
