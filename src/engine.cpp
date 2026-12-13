#include "engine.h"

#include "util.h"

#include <audiocpp.h>
#include <windows.h>

#include <atomic>
#include <cstring>
#include <vector>

namespace ldw {

namespace {

std::string status_text(const char * what, audiocpp_status s) {
    const char * detail = audiocpp_last_error();
    std::string out = std::string(what) + ": " + audiocpp_status_string(s);
    if (detail && *detail) out += std::string(" - ") + detail;
    return out;
}

std::atomic<int> g_log_min{3};

void log_cb(audiocpp_log_level level, const char * text, void *) {
    if (!text) return;
    static thread_local bool last_passed = false;
    if (level == AUDIOCPP_LOG_LEVEL_CONT) {
        if (!last_passed) return;
    } else {
        last_passed = (int) level >= g_log_min.load();
        if (!last_passed) return;
    }
    std::string s(text);
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    if (!s.empty()) log_line("engine: " + s);
}

struct Options {
    audiocpp_options * h = audiocpp_options_create();
    ~Options() { audiocpp_options_free(h); }
};

struct Request {
    audiocpp_request * h = audiocpp_request_create();
    ~Request() { audiocpp_request_free(h); }
};

struct Result {
    audiocpp_result * h = nullptr;
    ~Result() { audiocpp_result_free(h); }
};

bool load_model(const std::wstring & path, const char * family, audiocpp_registry *& reg, audiocpp_model *& model,
                std::string & error) {
    if (!file_exists(path)) {
        error = "model file missing: " + narrow(path);
        return false;
    }
    audiocpp_status s = audiocpp_registry_create(nullptr, &reg);
    if (s != AUDIOCPP_OK) {
        error = status_text("registry_create", s);
        return false;
    }
    audiocpp_model_config cfg{family, nullptr, nullptr, nullptr};
    // The process runs with the UTF-8 code page (manifest), so a UTF-8 path opens with the narrow file APIs too.
    const std::string p = narrow(path);
    s = audiocpp_model_load(reg, p.c_str(), &cfg, nullptr, &model);
    if (s != AUDIOCPP_OK) {
        error = status_text("model_load", s);
        audiocpp_registry_free(reg);
        reg = nullptr;
        return false;
    }
    return true;
}

// Creates the session with `opt.impl`; "auto" tries optimized_v1 (runtime-detected AVX2/AVX-512/AMX kernels) and falls
// back to the default implementation when this CPU or build has none.
bool create_session(audiocpp_model * model, const char * task, const EngineOptions & opt, audiocpp_options * options,
                    int threads, audiocpp_session *& session, std::string & impl, std::string & error) {
    audiocpp_backend_config cfg{"cpu", 0, threads};
    std::string want = opt.impl.empty() ? "auto" : opt.impl;
    if (want == "auto" || want == "optimized_v1") {
        audiocpp_status s = audiocpp_session_create_with_impl(model, task, "offline", &cfg, "optimized_v1", options, &session);
        if (s == AUDIOCPP_OK) {
            impl = "optimized_v1";
            return true;
        }
        if (want == "optimized_v1") {
            error = status_text("session_create (optimized_v1)", s);
            return false;
        }
        logf("optimized_v1 unavailable (%s), using the default implementation", audiocpp_last_error());
    }
    audiocpp_status s = audiocpp_session_create(model, task, "offline", &cfg, options, &session);
    if (s != AUDIOCPP_OK) {
        error = status_text("session_create", s);
        return false;
    }
    impl = "default";
    return true;
}

}  // namespace

int default_threads() {
    // Physical cores: SMT siblings add little to these matrix kernels.
    DWORD len = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &len);
    std::vector<char> buf(len);
    int cores = 0;
    if (len && GetLogicalProcessorInformationEx(RelationProcessorCore, (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX) buf.data(),
                                                &len)) {
        for (DWORD off = 0; off < len;) {
            auto * info = (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX) (buf.data() + off);
            if (info->Relationship == RelationProcessorCore) ++cores;
            off += info->Size;
        }
    }
    if (cores <= 0) {
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        cores = (int) si.dwNumberOfProcessors;
    }
    return cores > 0 ? cores : 4;
}

void engine_logging(int min_level) {
    g_log_min = min_level;
    audiocpp_log_set(log_cb, nullptr);
}

std::string engine_version() {
    uint32_t v = audiocpp_abi_version();
    return format("audio.cpp %s (C ABI %u.%u.%u)", audiocpp_build_version(), v >> 16, (v >> 8) & 0xff, v & 0xff);
}

// ---------------------------------------------------------------------------------------------------------------

std::unique_ptr<Asr> Asr::load(const std::wstring & model_path, const EngineOptions & opt, std::string & error) {
    std::unique_ptr<Asr> a(new Asr());
    a->threads = opt.threads > 0 ? opt.threads : default_threads();
    double t0 = now_seconds();
    if (!load_model(model_path, "gigaam_asr", a->registry_, a->model_, error)) return nullptr;
    if (audiocpp_model_supports(a->model_, "asr", "offline") != 1) {
        error = std::string(audiocpp_model_family(a->model_)) + " does not support offline asr";
        return nullptr;
    }
    a->load_seconds = now_seconds() - t0;
    t0 = now_seconds();
    Options options;
    if (!create_session(a->model_, "asr", opt, options.h, a->threads, a->session_, a->impl, error)) return nullptr;
    a->session_seconds = now_seconds() - t0;
    logf("asr: %s loaded in %.2f s, session %s, %d threads, %.2f s", narrow(model_path).c_str(), a->load_seconds,
         a->impl.c_str(), a->threads, a->session_seconds);
    return a;
}

Asr::~Asr() {
    audiocpp_session_free(session_);
    audiocpp_model_free(model_);
    audiocpp_registry_free(registry_);
}

bool Asr::transcribe(const std::vector<float> & samples, std::string & text, std::string & error) {
    text.clear();
    last_run_seconds = 0;
    if (samples.empty()) return true;
    Request req;
    audiocpp_status s = audiocpp_request_set_audio(req.h, samples.data(), samples.size(), 16000, 1);
    if (s != AUDIOCPP_OK) {
        error = status_text("request_set_audio", s);
        return false;
    }
    Result res;
    double t0 = now_seconds();
    s = audiocpp_session_run(session_, req.h, &res.h);
    last_run_seconds = now_seconds() - t0;
    if (s != AUDIOCPP_OK) {
        error = status_text("session_run (asr)", s);
        return false;
    }
    const char * t = nullptr;
    const char * lang = nullptr;
    if (audiocpp_result_text(res.h, &t, &lang) == AUDIOCPP_OK && t) text = t;
    while (!text.empty() && (text.back() == ' ' || text.back() == '\n' || text.back() == '\r')) text.pop_back();
    size_t start = text.find_first_not_of(" \r\n");
    text = start == std::string::npos ? std::string() : text.substr(start);
    return true;
}

// ---------------------------------------------------------------------------------------------------------------

std::unique_ptr<Tts> Tts::load(const std::wstring & model_path, const std::wstring & text_data_dir, const EngineOptions & opt,
                               std::string & error) {
    std::unique_ptr<Tts> t(new Tts());
    t->threads = opt.threads > 0 ? opt.threads : default_threads();
    double t0 = now_seconds();
    if (!load_model(model_path, "gigaedge_tts", t->registry_, t->model_, error)) return nullptr;
    if (audiocpp_model_supports(t->model_, "tts", "offline") != 1) {
        error = std::string(audiocpp_model_family(t->model_)) + " does not support offline tts";
        return nullptr;
    }
    t->load_seconds = now_seconds() - t0;
    t0 = now_seconds();
    Options options;
    if (!text_data_dir.empty()) {
        const std::string dir = narrow(text_data_dir);
        audiocpp_options_set(options.h, "gigaedge_tts.text_data_path", dir.c_str());
    }
    if (opt.tts_amx) audiocpp_options_set(options.h, "gigaedge_tts.conv1d_amx", "true");
    if (!opt.tts_conv1d.empty()) audiocpp_options_set(options.h, "gigaedge_tts.conv1d_direct", opt.tts_conv1d.c_str());
    if (!create_session(t->model_, "tts", opt, options.h, t->threads, t->session_, t->impl, error)) return nullptr;
    t->session_seconds = now_seconds() - t0;
    logf("tts: %s loaded in %.2f s, session %s, %d threads, %.2f s", narrow(model_path).c_str(), t->load_seconds,
         t->impl.c_str(), t->threads, t->session_seconds);
    return t;
}

Tts::~Tts() {
    audiocpp_session_free(session_);
    audiocpp_model_free(model_);
    audiocpp_registry_free(registry_);
}

bool Tts::synthesize(const std::string & text, const std::string & voice, std::vector<float> & samples, int & sample_rate,
                     bool & refused, std::string & error) {
    samples.clear();
    refused = false;
    Request req;
    if (!voice.empty()) audiocpp_request_set_option(req.h, "voice_id", voice.c_str());
    audiocpp_status s = audiocpp_request_set_text(req.h, text.c_str(), nullptr);
    if (s != AUDIOCPP_OK) {
        error = status_text("request_set_text", s);
        return false;
    }
    Result res;
    s = audiocpp_session_run(session_, req.h, &res.h);
    if (s == AUDIOCPP_ERR_INVALID_ARGUMENT) {
        refused = true;
        error = status_text("session_run (tts)", s);
        return true;
    }
    if (s != AUDIOCPP_OK) {
        error = status_text("session_run (tts)", s);
        return false;
    }
    const float * data = nullptr;
    size_t frames = 0;
    int rate = 0, channels = 0;
    s = audiocpp_result_audio(res.h, &data, &frames, &rate, &channels);
    if (s != AUDIOCPP_OK) {
        error = status_text("result_audio (tts)", s);
        return false;
    }
    sample_rate = rate > 0 ? rate : 24000;
    const int ch = channels > 0 ? channels : 1;
    samples.resize(frames);
    for (size_t f = 0; f < frames; ++f) {
        float sum = 0;
        for (int c = 0; c < ch; ++c) sum += data[f * ch + c];
        samples[f] = sum / ch;
    }
    return true;
}

}  // namespace ldw
