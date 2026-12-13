#include "engine.h"

#include "util.h"

#include <audiocpp.h>
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <vector>

// LLVM's libomp, linked through ggml (omp.h is not on the app's include path).
extern "C" void omp_set_num_threads(int);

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

// The OpenMP pool size for the calling thread. ggml's own parallel regions take the session's thread count, but other
// `omp parallel` regions in the engine take the OpenMP default (all logical CPUs): with only backend.threads set, a
// 4-thread run still kept 16 OpenMP threads, the spare ones spinning. omp_set_num_threads() sets the calling
// thread's default, so it is called on every thread that runs the engine, right before it does.
void limit_openmp(int threads) {
    if (threads > 0) omp_set_num_threads(threads);
}

// Creates the session with `opt.impl`; "auto" tries optimized_v1 (runtime-detected AVX2/AVX-512/AMX kernels) and falls
// back to the default implementation when this CPU or build has none.
bool create_session(audiocpp_model * model, const char * task, const EngineOptions & opt, audiocpp_options * options,
                    int threads, audiocpp_session *& session, std::string & impl, std::string & error) {
    limit_openmp(threads);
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

std::string Transcript::clock(double seconds, int decimals) {
    const double s = seconds > 0 ? seconds : 0;
    const int minutes = (int) (s / 60);
    const double rest = s - minutes * 60.0;
    return format("%02d:%0*.*f", minutes, decimals + 3, decimals, rest);
}

std::string Transcript::timestamped() const {
    std::vector<TimedText> lines = segments;
    if (lines.empty() && !text.empty()) {
        TimedText t;
        t.start = words.empty() ? 0 : words.front().start;
        t.end = words.empty() ? audio_seconds : words.back().end;
        t.text = text;
        lines.push_back(t);
    }
    std::string out;
    for (const auto & l : lines) {
        if (!out.empty()) out += "\n";
        out += "[" + clock(l.start) + " \xE2\x80\x93 " + clock(l.end) + "] " + l.text;
    }
    return out;
}

std::shared_ptr<AsrModel> AsrModel::load(const std::wstring & path, std::string & error) {
    std::shared_ptr<AsrModel> m(new AsrModel());
    const double t0 = now_seconds();
    if (!load_model(path, "gigaam_asr", m->registry_, m->model_, error)) return nullptr;
    if (audiocpp_model_supports(m->model_, "asr", "offline") != 1) {
        error = std::string(audiocpp_model_family(m->model_)) + " does not support offline asr";
        return nullptr;
    }
    m->path = path;
    m->load_seconds = now_seconds() - t0;
    logf("asr: %s loaded in %.2f s", narrow(path).c_str(), m->load_seconds);
    return m;
}

AsrModel::~AsrModel() {
    audiocpp_model_free(model_);
    audiocpp_registry_free(registry_);
    if (!path.empty()) logf("asr: %s released", narrow(path).c_str());
}

std::unique_ptr<Asr> Asr::create(std::shared_ptr<AsrModel> model, const std::string & head, const EngineOptions & opt,
                                 std::string & error) {
    std::unique_ptr<Asr> a(new Asr());
    a->threads = opt.threads > 0 ? opt.threads : default_threads();
    a->model = std::move(model);
    a->head = head == "raw" ? "raw" : "e2e";
    a->load_seconds = a->model->load_seconds;
    const double t0 = now_seconds();
    Options options;
    audiocpp_options_set(options.h, "gigaam_asr.head", a->head.c_str());
    if (!create_session(a->model->handle(), "asr", opt, options.h, a->threads, a->session_, a->impl, error)) return nullptr;
    a->session_seconds = now_seconds() - t0;
    logf("asr: session %s, head %s, %d threads, %.2f s", a->impl.c_str(), a->head.c_str(), a->threads, a->session_seconds);
    return a;
}

std::unique_ptr<Asr> Asr::load(const std::wstring & model_path, const EngineOptions & opt, std::string & error) {
    auto m = AsrModel::load(model_path, error);
    if (!m) return nullptr;
    return create(m, "e2e", opt, error);
}

Asr::~Asr() {
    audiocpp_session_free(session_);
}

bool Asr::transcribe(const std::vector<float> & samples, std::string & text, std::string & error) {
    Transcript t;
    if (!transcribe(samples, AsrRequest{}, t, error)) return false;
    text = t.text;
    return true;
}

namespace {

std::string trimmed(const char * s) {
    std::string text = s ? s : "";
    size_t b = text.find_first_not_of(" \r\n");
    if (b == std::string::npos) return {};
    size_t e = text.find_last_not_of(" \r\n");
    return text.substr(b, e - b + 1);
}

}  // namespace

bool Asr::transcribe(const std::vector<float> & samples, const AsrRequest & r, Transcript & out, std::string & error) {
    out = Transcript();
    last_run_seconds = 0;
    out.audio_seconds = samples.size() / 16000.0;
    if (samples.empty()) return true;
    Request req;
    if (r.timestamps) audiocpp_request_set_option(req.h, "return_timestamps", "true");
    if (!r.hotwords.empty()) audiocpp_request_set_option(req.h, "hotwords", r.hotwords.c_str());
    if (!r.language.empty()) audiocpp_request_set_option(req.h, "language", r.language.c_str());
    audiocpp_status s = audiocpp_request_set_audio(req.h, samples.data(), samples.size(), 16000, 1);
    if (s != AUDIOCPP_OK) {
        error = status_text("request_set_audio", s);
        return false;
    }
    Result res;
    limit_openmp(threads);
    const double t0 = now_seconds();
    s = audiocpp_session_run(session_, req.h, &res.h);
    last_run_seconds = out.run_seconds = now_seconds() - t0;
    if (s != AUDIOCPP_OK) {
        error = status_text("session_run (asr)", s);
        return false;
    }
    const char * t = nullptr;
    const char * lang = nullptr;
    if (audiocpp_result_text(res.h, &t, &lang) == AUDIOCPP_OK) out.text = trimmed(t);
    const size_t ns = audiocpp_result_segment_count(res.h);
    for (size_t i = 0; i < ns; ++i) {
        int64_t a = 0, b = 0;
        float conf = 0;
        const char * text = nullptr;
        if (audiocpp_result_segment(res.h, i, &a, &b, &conf, &text) != AUDIOCPP_OK) continue;
        out.segments.push_back({a / 16000.0, b / 16000.0, trimmed(text), conf});
    }
    const size_t nw = audiocpp_result_word_count(res.h);
    for (size_t i = 0; i < nw; ++i) {
        int64_t a = 0, b = 0;
        float conf = 0;
        const char * word = nullptr;
        if (audiocpp_result_word(res.h, i, &word, &a, &b, &conf) != AUDIOCPP_OK) continue;
        out.words.push_back({a / 16000.0, b / 16000.0, word ? word : "", conf});
    }
    return true;
}

// ---------------------------------------------------------------------------------------------------------------

std::unique_ptr<Diarizer> Diarizer::load(const std::wstring & model_path, const EngineOptions & opt, std::string & error) {
    std::unique_ptr<Diarizer> d(new Diarizer());
    d->threads = opt.threads > 0 ? opt.threads : default_threads();
    const double t0 = now_seconds();
    if (!load_model(model_path, "nemotron_3_diar", d->registry_, d->model_, error)) return nullptr;
    if (audiocpp_model_supports(d->model_, "diar", "streaming") != 1) {
        error = std::string(audiocpp_model_family(d->model_)) + " does not support streaming diar";
        return nullptr;
    }
    audiocpp_backend_config cfg{"cpu", 0, d->threads};
    Options options;
    // The family's three ggml contexts (tensor and graph metadata only; weights and activations live in backend
    // buffers) default to 1 GiB each. The C runtime's aligned malloc commits all of it on Windows: 3 GiB of commit
    // against RAM + page file, while Linux and macOS only reserve the pages nobody touches. At this engine pin the
    // weights take 0.12 MiB of theirs, the pre-encode graph 40.3 MiB (sized for 1M nodes), the encoder graph 1.9 MiB,
    // whatever the length of the file. A context that is too small aborts the engine: re-check on audio.cpp updates.
    audiocpp_options_set(options.h, "nemotron_3_diar.graph_arena_mb", "64");
    audiocpp_options_set(options.h, "nemotron_3_diar.weight_context_mb", "16");
    limit_openmp(d->threads);
    audiocpp_status s = audiocpp_session_create(d->model_, "diar", "streaming", &cfg, options.h, &d->session_);
    if (s != AUDIOCPP_OK) {
        error = status_text("session_create (diar)", s);
        return nullptr;
    }
    int64_t chunk = 0;
    if (audiocpp_stream_policy(d->session_, nullptr, nullptr, &chunk, nullptr) == AUDIOCPP_OK && chunk > 0)
        d->chunk_samples = chunk;
    d->load_seconds = now_seconds() - t0;
    logf("diar: %s loaded in %.2f s, chunk %lld samples, %d threads", narrow(model_path).c_str(), d->load_seconds,
         d->chunk_samples, d->threads);
    return d;
}

Diarizer::~Diarizer() {
    audiocpp_session_free(session_);
    audiocpp_model_free(model_);
    audiocpp_registry_free(registry_);
}

bool Diarizer::diarize(const std::vector<float> & samples, std::vector<SpeakerTurnRaw> & turns,
                       const std::function<bool(size_t, size_t)> & progress, std::string & error) {
    turns.clear();
    limit_openmp(threads);
    const double t0 = now_seconds();
    audiocpp_status s = audiocpp_stream_start(session_, nullptr);
    if (s != AUDIOCPP_OK) {
        error = status_text("stream_start (diar)", s);
        return false;
    }
    size_t offset = 0;
    while (offset < samples.size()) {
        const size_t n = std::min((size_t) chunk_samples, samples.size() - offset);
        audiocpp_event * event = nullptr;
        s = audiocpp_stream_push(session_, samples.data() + offset, n, 16000, 1, (int64_t) offset, &event);
        // Turns that closed come as events too; the final result holds them all.
        while (s == AUDIOCPP_OK && event) {
            audiocpp_event_free(event);
            event = nullptr;
            s = audiocpp_stream_next_event(session_, &event);
        }
        if (s != AUDIOCPP_OK) {
            error = status_text("stream_push (diar)", s);
            audiocpp_stream_reset(session_);
            return false;
        }
        offset += n;
        if (progress && !progress(offset, samples.size())) {
            audiocpp_stream_reset(session_);
            error = "cancelled";
            return false;
        }
    }
    Result res;
    s = audiocpp_stream_finish(session_, &res.h);
    if (s != AUDIOCPP_OK) {
        error = status_text("stream_finish (diar)", s);
        return false;
    }
    const size_t n = audiocpp_result_speaker_turn_count(res.h);
    for (size_t i = 0; i < n; ++i) {
        int64_t a = 0, b = 0;
        const char * id = nullptr;
        float conf = 0;
        if (audiocpp_result_speaker_turn(res.h, i, &a, &b, &id, &conf, nullptr) != AUDIOCPP_OK) continue;
        turns.push_back({a / 16000.0, b / 16000.0, id ? id : "", conf});
    }
    last_run_seconds = now_seconds() - t0;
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
    limit_openmp(threads);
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
