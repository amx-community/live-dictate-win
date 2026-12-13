// audio.cpp in-process through its C ABI (include/audiocpp.h): GigaAM-v4 offline recognition and GigaEdge TTS.
// The command line and the tray app use these same classes.
#pragma once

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

class Asr {
public:
    static std::unique_ptr<Asr> load(const std::wstring & model_path, const EngineOptions & opt, std::string & error);
    ~Asr();
    // 16 kHz mono float samples -> text (UTF-8).
    bool transcribe(const std::vector<float> & samples16k, std::string & text, std::string & error);

    double load_seconds = 0, session_seconds = 0, last_run_seconds = 0;
    std::string impl;  // the implementation the session runs with
    int threads = 0;

private:
    Asr() = default;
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
