#include "jobs.h"

#include "audio.h"
#include "models.h"
#include "text.h"
#include "util.h"

namespace ldw {

std::string parse_voice(const std::string & v) {
    if (v.empty() || v == "female" || v == "f" || v == "1" || v == "voice_1") return "voice_1";
    if (v == "male" || v == "m" || v == "2" || v == "voice_2") return "voice_2";
    return {};
}

bool read_aloud_file(const std::wstring & text_path, const std::wstring & wav_path, const std::string & voice,
                     const EngineOptions & opt, const std::function<bool(int, int)> & progress, ReadAloudStats & stats,
                     std::string & error) {
    std::string text;
    if (!read_text_file(text_path, text, error)) return false;
    std::vector<Piece> pieces = split_sentences(text);
    if (pieces.empty()) {
        error = "nothing to read in " + narrow(text_path);
        return false;
    }
    const ModelSpec & m = tts_model();
    auto tts = Tts::load(model_path(m.files[0]), tts_text_data_dir(), opt, error);
    if (!tts) return false;
    stats.load_seconds = tts->load_seconds;
    stats.session_seconds = tts->session_seconds;
    stats.impl = tts->impl;
    stats.threads = tts->threads;
    stats.sentences = (int) pieces.size();

    std::vector<float> all, chunk;
    int rate = 24000;
    for (size_t i = 0; i < pieces.size(); ++i) {
        bool refused = false;
        int r = rate;
        std::string e;
        const double t0 = now_seconds();
        if (!tts->synthesize(pieces[i].text, voice, chunk, r, refused, e)) {
            error = e;
            return false;
        }
        stats.synth_seconds += now_seconds() - t0;
        if (refused) {
            ++stats.refused;
            logf("tts: sentence %zu refused: %s", i + 1, e.c_str());
        } else {
            if (all.empty()) rate = r;
            if (r != rate) chunk = resample(chunk, r, rate);
            stats.speech_seconds += (double) chunk.size() / rate;
            all.insert(all.end(), chunk.begin(), chunk.end());
            all.insert(all.end(), (size_t) ((long long) pieces[i].pause_ms * rate / 1000), 0.0f);
        }
        if (progress && !progress((int) i + 1, (int) pieces.size())) {
            error = "stopped";
            return false;
        }
    }
    if (all.empty()) {
        error = "the model refused every sentence";
        return false;
    }
    stats.audio_seconds = (double) all.size() / rate;
    return write_wav16(wav_path, all, rate, error);
}

}  // namespace ldw
