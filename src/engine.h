// audio.cpp in-process through its C ABI (include/audiocpp.h): GigaAM offline recognition, Nemotron 3 Diarization
// and GigaEdge TTS. The command line and the tray app use these same classes.
#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>

struct audiocpp_registry;
struct audiocpp_model;
struct audiocpp_session;

namespace ldw {

struct EngineOptions {
    int threads = 0;              // 0: physical cores
    std::string impl = "auto";    // "auto" (optimized_v1, else default), "optimized_v1", "default"
    bool tts_amx = false;         // GigaEdge: gigaedge_tts.conv1d_amx (AMX-BF16 convolutions, opt-in in audio.cpp)
    std::string tts_conv1d;       // GigaEdge: gigaedge_tts.conv1d_direct (empty: the engine's default, auto)
};

int default_threads();
// Routes audio.cpp/ggml logs to ldw::log_line (level >= `min_level`: 1 debug, 2 info, 3 warn).
void engine_logging(int min_level);
std::string engine_version();

struct TimedText {
    double start = 0, end = 0;  // seconds
    std::string text;           // UTF-8
    float confidence = 0;
};

struct Transcript {
    std::string text;
    std::vector<TimedText> segments;  // GigaAM reports segments for chunked (long) audio only
    std::vector<TimedText> words;     // with timestamps requested
    double audio_seconds = 0, run_seconds = 0;

    // "[mm:ss.s – mm:ss.s] text" lines; a short file without segments is one line spanning its words.
    std::string timestamped() const;
    static std::string clock(double seconds, int decimals = 1);
};

// The weights of one GigaAM checkpoint, shared by every session made from them (dictation, files, re-transcription).
class AsrModel {
public:
    static std::shared_ptr<AsrModel> load(const std::wstring & path, std::string & error);
    ~AsrModel();
    std::wstring path;
    double load_seconds = 0;
    audiocpp_model * handle() const { return model_; }

private:
    AsrModel() = default;
    audiocpp_registry * registry_ = nullptr;
    audiocpp_model * model_ = nullptr;
};

struct AsrRequest {
    std::string hotwords;  // comma-separated; empty: none
    std::string language;  // Multilingual-v2's hint; empty: automatic
    bool timestamps = false;
};

// One offline session. Not thread-safe: one call at a time (each user makes its own).
class Asr {
public:
    // `head`: "e2e" (punctuation and capitals) or "raw".
    static std::unique_ptr<Asr> create(std::shared_ptr<AsrModel> model, const std::string & head,
                                       const EngineOptions & opt, std::string & error);
    // The model and one e2e session (the command line).
    static std::unique_ptr<Asr> load(const std::wstring & model_path, const EngineOptions & opt, std::string & error);
    ~Asr();
    // 16 kHz mono float samples -> text (UTF-8).
    bool transcribe(const std::vector<float> & samples16k, std::string & text, std::string & error);
    bool transcribe(const std::vector<float> & samples16k, const AsrRequest & req, Transcript & out, std::string & error);

    std::shared_ptr<AsrModel> model;
    std::string head;
    double load_seconds = 0, session_seconds = 0, last_run_seconds = 0;
    std::string impl;  // the implementation the session runs with
    int threads = 0;

private:
    Asr() = default;
    audiocpp_session * session_ = nullptr;
};

struct SpeakerTurnRaw {
    double start = 0, end = 0;  // seconds
    std::string voice;          // "speaker_0" ... "speaker_7"
    float confidence = 0;
};

// Nemotron 3 Diarization (family nemotron_3_diar, task diar): who spoke when, up to 8 voices, any language. The file
// goes through a streaming session in the model's own chunks (27.2 s): the turns are those of one offline run, and the
// memory stays flat with the length of the file (one offline run pre-encodes the whole file at once). The session's
// ggml contexts are sized to what the model needs instead of the engine's 1 GiB each (see Diarizer::load).
class Diarizer {
public:
    static std::unique_ptr<Diarizer> load(const std::wstring & model_path, const EngineOptions & opt, std::string & error);
    ~Diarizer();
    // `progress(done, total)` in samples after each chunk; return false to stop.
    bool diarize(const std::vector<float> & samples16k, std::vector<SpeakerTurnRaw> & turns,
                 const std::function<bool(size_t, size_t)> & progress, std::string & error);
    double load_seconds = 0, last_run_seconds = 0;
    long long chunk_samples = 435200;
    int threads = 0;

private:
    Diarizer() = default;
    audiocpp_registry * registry_ = nullptr;
    audiocpp_model * model_ = nullptr;
    audiocpp_session * session_ = nullptr;
};

class Tts {
public:
    static std::unique_ptr<Tts> load(const std::wstring & model_path, const std::wstring & text_data_dir,
                                     const EngineOptions & opt, std::string & error);
    ~Tts();
    // One request: Russian text -> mono samples at `sample_rate`. `refused` is set when the model rejects the text
    // (AUDIOCPP_ERR_INVALID_ARGUMENT, e.g. nothing to speak): the session stays usable.
    bool synthesize(const std::string & text, const std::string & voice, std::vector<float> & samples, int & sample_rate,
                    bool & refused, std::string & error);

    double load_seconds = 0, session_seconds = 0;
    std::string impl;
    int threads = 0;

private:
    Tts() = default;
    audiocpp_registry * registry_ = nullptr;
    audiocpp_model * model_ = nullptr;
    audiocpp_session * session_ = nullptr;
};

}  // namespace ldw
