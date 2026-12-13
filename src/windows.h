// The app's windows: Settings (tabs General, Recognition, Models, Replacements, Recordings), My Recordings,
// Transcribe a File and First launch. All on the main thread.
#pragma once

#include <string>

namespace ldw {

enum SettingsTab { kTabGeneral, kTabRecognition, kTabModels, kTabReplacements, kTabRecordings, kTabCount };

void open_settings_window(int tab);
void open_recordings_window();
void open_transcribe_window();
void open_first_launch_window();
bool first_launch_window_open();

// Results of the background jobs.
struct FileResult {
    std::wstring path;
    bool ok = false;
    std::string error;
    std::string text;      // what the window shows and Copy copies
    std::string markdown;  // Save as .md
    std::string note;      // e.g. "one voice found"
    double audio_seconds = 0, decode_seconds = 0, asr_seconds = 0, diar_seconds = 0;
    int voices = 0;
};
void transcribe_window_progress(const std::wstring & status, int percent);
void transcribe_window_result(const FileResult & r);
void recordings_window_retranscribed(const std::string & id, bool ok, const std::string & error);
// A dictation was kept: the list reloads.
void recordings_window_changed();

}  // namespace ldw
