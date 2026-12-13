// My Recordings: with Settings > Recordings > "Keep recordings" on (off by default), each dictation is kept as
//   %LOCALAPPDATA%\LiveDictateWin\recordings\<UTC yyyymmdd-hhmmss-mmm>-<6 hex>\audio.wav   16 kHz mono 16-bit
//                                                                              \record.json  what was typed and how
// (the layout of Live Dictate for macOS). The last 100 are kept; nothing leaves this computer.
#pragma once

#include "json.h"

#include <string>
#include <vector>

namespace ldw {

constexpr int kKeepRecordings = 100;

struct Recording {
    std::string id;
    std::wstring dir;
    Json record;
    // Shortcuts into `record`.
    std::string created_at() const { return record["created_at"].as_string(); }
    double duration() const { return record["duration_seconds"].as_number(); }
    std::string model_id() const { return record["model"]["id"].as_string(); }
    std::string app() const { return record["target_app"].as_string(); }
    std::string typed_text() const { return record["typed_text"].as_string(); }
    std::wstring audio_path() const { return dir + L"\\audio.wav"; }
};

std::wstring recordings_dir();
// "2026-12-13T19:30:12.345Z" now, and a new recording id.
std::string utc_timestamp();
// Writes audio.wav and record.json (adds created_at and duration_seconds), then deletes the oldest beyond 100.
bool save_recording(const std::vector<float> & samples16k, Json record, std::string & id, std::string & error);
// Newest first. Folders without a readable record.json are skipped.
std::vector<Recording> list_recordings();
bool load_recording(const std::string & id, Recording & out);
// Rewrites record.json with `entry` appended to "retranscriptions".
bool append_retranscription(const std::string & id, const Json & entry, std::string & error);
bool delete_recording(const std::string & id);
int delete_all_recordings();
// Reads audio.wav back as 16 kHz mono floats.
bool read_recording_audio(const Recording & r, std::vector<float> & samples16k, std::string & error);

}  // namespace ldw
