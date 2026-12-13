// The two jobs, shared by the command line and the tray app.
#pragma once

#include "engine.h"

#include <functional>
#include <string>

namespace ldw {

struct ReadAloudStats {
    int sentences = 0, refused = 0;
    double load_seconds = 0, session_seconds = 0, synth_seconds = 0, speech_seconds = 0, audio_seconds = 0;
    std::string impl;
    int threads = 0;
};

// Text file -> WAV (16-bit, the model's 24 kHz), sentence by sentence with pauses. `progress(i, n)` after each
// sentence; return false to stop (the partial WAV is not written).
bool read_aloud_file(const std::wstring & text_path, const std::wstring & wav_path, const std::string & voice,
                     const EngineOptions & opt, const std::function<bool(int, int)> & progress, ReadAloudStats & stats,
                     std::string & error);

// "voice_1"/"voice_2" from female/male/f/m/1/2/voice_1/voice_2; empty if unknown.
std::string parse_voice(const std::string & v);

}  // namespace ldw
