// live-dictate-win: entry point. No arguments: the tray app. `asr`, `say`, `download`: the command line.
// A text file as the only argument (dropped on the exe): read it aloud into a WAV next to it.

#include "app.h"
#include "audio.h"
#include "cleanup.h"
#include "decode.h"
#include "engine.h"
#include "i18n.h"
#include "jobs.h"
#include "models.h"
#include "settings.h"
#include "speakers.h"
#include "ui.h"
#include "util.h"

#include <windows.h>
#include <psapi.h>
#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace ldw;

namespace {

const char * kUsage =
    "live-dictate-win " LDW_VERSION " - dictation and read-aloud for Windows on audio.cpp\n"
    "\n"
    "Usage:\n"
    "  live-dictate-win.exe                         the tray app (dictation on F12 by default)\n"
    "  live-dictate-win.exe <file.txt>              read the file aloud into <file>.wav\n"
    "  live-dictate-win.exe asr <audio file>        transcribe a file: \"[mm:ss.s - mm:ss.s] text\" to stdout\n"
    "  live-dictate-win.exe say <in.txt> <out.wav>  read a text file aloud (GigaEdge TTS) into a WAV\n"
    "  live-dictate-win.exe download [asr|multilingual|speakers|tts|all]  download models\n"
    "\n"
    "asr options:\n"
    "  --speakers         who said what: \"[mm:ss] A: text\" replicas (Nemotron 3 Diarization)\n"
    "  --model M          v4 or multilingual (default: the model selected in the app)\n"
    "  --language L       Multilingual-v2's hint: auto, ru-en, ru, en, de, ... (default: the app's)\n"
    "  --raw              the raw head (no punctuation or capitals; default: the app's Output setting)\n"
    "  --words            add the word lines (time, word, confidence)\n"
    "  --turns            with --speakers: add the diarizer's turns (start and end sample at 16 kHz, voice, confidence)\n"
    "  --plain            the text only, without times\n"
    "  --no-replacements  as recognized (default: the built-in IT replacement table is applied)\n"
    "  -o FILE            write the text to FILE (UTF-8) instead of stdout\n"
    "  --repeat N         run the recognition N times, print each time (benchmarks)\n"
    "\n"
    "Options:\n"
    "  --threads N        CPU threads (default: physical cores)\n"
    "  --impl X           auto (default: optimized_v1 where available), optimized_v1, default\n"
    "  --voice V          say: female (default) or male\n"
    "  --amx              say: GigaEdge convolutions on AMX-BF16 tiles (opt-in, not bit-exact)\n"
    "  --conv1d X         say: gigaedge_tts.conv1d_direct = auto, off, scalar, avx2, avx512\n"
    "  --no-download      fail instead of downloading a missing model\n"
    "  -v                 engine log on stderr\n"
    "\n"
    "Environment: LDW_MODELS_DIR (models folder), AUDIOCPP_AMX=0 / GGML_OPTIMIZED_AMX=0 (AMX off).\n";

struct Args {
    std::vector<std::string> positional;
    EngineOptions opt;
    int repeat = 1;
    std::string voice = "female";
    bool verbose = false;
    bool no_download = false;
    bool speakers = false, words = false, turns = false, plain = false, no_replacements = false, raw = false;
    std::string model, language, output;
    bool language_set = false;
    std::string bad;
};

Args parse(const std::vector<std::string> & a, size_t from) {
    Args r;
    for (size_t i = from; i < a.size(); ++i) {
        const std::string & s = a[i];
        auto value = [&](std::string & out) {
            if (i + 1 >= a.size()) {
                r.bad = s + " needs a value";
                return false;
            }
            out = a[++i];
            return true;
        };
        std::string v;
        if (s == "--threads") {
            if (value(v)) r.opt.threads = std::atoi(v.c_str());
        } else if (s == "--impl") {
            if (value(v)) r.opt.impl = v;
        } else if (s == "--repeat") {
            if (value(v)) r.repeat = std::max(1, std::atoi(v.c_str()));
        } else if (s == "--voice") {
            value(r.voice);
        } else if (s == "--amx") {
            r.opt.tts_amx = true;
        } else if (s == "--conv1d") {
            value(r.opt.tts_conv1d);
        } else if (s == "--no-download") {
            r.no_download = true;
        } else if (s == "--speakers") {
            r.speakers = true;
        } else if (s == "--words") {
            r.words = true;
        } else if (s == "--turns") {
            r.turns = true;
        } else if (s == "--plain") {
            r.plain = true;
        } else if (s == "--raw") {
            r.raw = true;
        } else if (s == "--no-replacements") {
            r.no_replacements = true;
        } else if (s == "--model") {
            value(r.model);
        } else if (s == "--language") {
            if (value(r.language)) r.language_set = true;
        } else if (s == "-o" || s == "--output") {
            value(r.output);
        } else if (s == "-v" || s == "--verbose") {
            r.verbose = true;
        } else if (s.size() > 1 && s[0] == '-' && s != "-") {
            r.bad = "unknown option " + s;
        } else {
            r.positional.push_back(s);
        }
        if (!r.bad.empty()) break;
    }
    return r;
}

bool ensure_model(const ModelSpec & m, bool no_download) {
    if (model_present(m)) return true;
    if (no_download) {
        errf("%s is not downloaded (expected in %s)\n", m.display, narrow(models_dir()).c_str());
        return false;
    }
    errf("downloading %s (%.0f MB) into %s\n", m.display, m.total_size() / 1e6, narrow(models_dir()).c_str());
    int last = -1;
    std::string error;
    bool ok = download_model(m, [&](long long done, long long total) {
        int pct = (int) (done * 100 / std::max(1LL, total));
        if (pct / 5 != last / 5) {
            errf("  %3d%%  %.0f / %.0f MB\n", pct, done / 1e6, total / 1e6);
            last = pct;
        }
        return true;
    }, error);
    if (!ok) errf("download failed: %s\n", error.c_str());
    return ok;
}

// Peak working set (resident) and peak commit (private bytes the system had to back), GB.
void peak_memory_gb(double & resident, double & commit) {
    PROCESS_MEMORY_COUNTERS pmc{};
    pmc.cb = sizeof(pmc);
    resident = commit = 0;
    if (!GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) return;
    resident = pmc.PeakWorkingSetSize / 1e9;
    commit = pmc.PeakPagefileUsage / 1e9;
}

std::string word_lines(const Transcript & t) {
    std::string out;
    for (const auto & w : t.words)
        out += format("%s  %s  (%.2f)\n", Transcript::clock(w.start, 2).c_str(), w.text.c_str(), w.confidence);
    return out;
}

int cmd_asr(const Args & a) {
    if (a.positional.size() != 1) {
        err("usage: live-dictate-win.exe asr <audio file> [--speakers] [--model v4|multilingual] [--language L] [--words]\n"
            "       [--plain] [--raw] [--no-replacements] [-o FILE] [--threads N] [--impl X] [--repeat N] [-v]\n");
        return 2;
    }
    const Settings settings = load_settings();
    // The model: --model, else the app's selection, else the one that is downloaded.
    const ModelSpec * m = nullptr;
    if (a.model == "v4" || a.model == "gigaam-v4") m = &asr_model();
    else if (a.model == "multilingual" || a.model == "ml" || a.model == "gigaam-multilingual-v2") m = &multilingual_model();
    else if (!a.model.empty()) {
        errf("unknown model %s (v4 or multilingual)\n", a.model.c_str());
        return 2;
    } else {
        m = &resolve_recognition(settings.model_id);
        if (!model_present(*m))
            for (const ModelSpec * r : recognition_models())
                if (model_present(*r)) m = r;
    }
    if (!ensure_model(*m, a.no_download)) return 1;
    if (a.speakers && !ensure_model(diarization_model(), a.no_download)) return 1;
    std::string error;
    double t0 = now_seconds();
    DecodedAudio audio;
    if (!decode_audio_file(widen(a.positional[0]), audio, error)) {
        errf("%s: %s\n", a.positional[0].c_str(), error.c_str());
        return 1;
    }
    const double decode_s = now_seconds() - t0;
    const std::string head = a.raw ? "raw" : settings.head;
    auto model = AsrModel::load(model_path(m->files[0]), error);
    std::unique_ptr<Asr> asr;
    if (model) asr = Asr::create(model, head, a.opt, error);
    if (!asr) {
        errf("%s\n", error.c_str());
        return 1;
    }
    const double load_s = model->load_seconds + asr->session_seconds;
    AsrRequest req;
    req.hotwords = settings.hotwords;
    req.language = effective_language(a.language_set ? (a.language == "auto" ? "" : a.language) : settings.language_hint, *m);
    if (a.language_set && a.language != "auto" && req.language.empty())
        errf("note: %s takes no language hint %s; automatic\n", m->display, a.language.c_str());
    req.timestamps = true;
    Transcript t;
    std::vector<double> times;
    for (int r = 0; r < a.repeat; ++r) {
        if (!asr->transcribe(audio.samples, req, t, error)) {
            errf("%s\n", error.c_str());
            return 1;
        }
        times.push_back(t.run_seconds);
        if (a.repeat > 1) errf("run %d: %.3f s\n", r + 1, t.run_seconds);
    }
    asr.reset();
    model.reset();
    // The built-in table only, whatever the app is set to, so the output does not depend on the app's settings.
    const TextCleanup cleanup = a.no_replacements ? TextCleanup() : command_line_cleanup();
    Transcript shown = t;
    shown.text = cleanup.apply(t.text);
    for (auto & s : shown.segments) s.text = cleanup.apply(s.text);
    std::string text = a.plain ? shown.text : shown.timestamped();
    double diar_s = 0;
    int voices = 0, status = 0;
    std::vector<SpeakerTurnRaw> raw;
    if (a.speakers) {
        const double d0 = now_seconds();
        auto diar = Diarizer::load(model_path(diarization_model().files[0]), a.opt, error);
        if (!diar || !diar->diarize(audio.samples, raw, {}, error)) {
            // The transcript is still written.
            errf("speakers: %s\n", error.c_str());
            status = 1;
        } else {
            diar_s = now_seconds() - d0;
            std::vector<SpeakerTurn> turns;
            for (const auto & x : raw) turns.push_back({x.start, x.end, x.voice, x.confidence});
            std::vector<TimedWord> words;
            for (const auto & w : t.words) words.push_back({w.start, w.end, w.text});
            SpeakerTranscript st = cleaned(attribute_speakers(words, turns), cleanup);
            voices = (int) st.speakers.size();
            if (st.speakers.size() >= 2) text = st.text();
            else errf("speakers: one voice found; the segments are shown\n");
        }
    }
    if (!text.empty()) text += "\n";
    if (a.words) text += "\n" + word_lines(t);
    if (a.turns && !raw.empty()) {
        text += "\n";
        for (const auto & x : raw) {
            char line[128];
            snprintf(line, sizeof(line), "%lld\t%lld\t%s\t%.6f\n", std::llround(x.start * 16000), std::llround(x.end * 16000),
                     x.voice.c_str(), x.confidence);
            text += line;
        }
    }
    if (!a.output.empty()) {
        // Through a temporary file: an existing FILE is replaced only by a complete text.
        const std::wstring target = widen(a.output), tmp = target + L".tmp";
        if (!write_utf8_file(tmp, text, error) || !MoveFileExW(tmp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            DeleteFileW(tmp.c_str());
            if (error.empty()) error = "cannot write " + a.output;
            errf("%s\n", error.c_str());
            return 1;
        }
    } else {
        out(text);
    }
    std::vector<double> sorted = times;
    std::sort(sorted.begin(), sorted.end());
    const double med = sorted[sorted.size() / 2];
    const double audio_s = audio.seconds();
    errf("audio %.2f s (%d Hz, %d ch) | decode %.3f s | load %.3f s | recognize %.3f s%s (x%.0f real time)", audio_s,
         audio.source_rate, audio.source_channels, decode_s, load_s, med,
         a.repeat > 1 ? " median" : "", med > 0 ? audio_s / med : 0.0);
    if (a.speakers) errf(" | speakers %.3f s, %d voices", diar_s, voices);
    double resident = 0, commit = 0;
    peak_memory_gb(resident, commit);
    errf(" | %s, %s, %d threads | peak memory %.2f GB (commit %.2f GB)\n", m->display, head.c_str(),
         a.opt.threads > 0 ? a.opt.threads : default_threads(), resident, commit);
    return status;
}

int cmd_say(const Args & a) {
    if (a.positional.size() != 2) {
        err("usage: live-dictate-win.exe say <in.txt> <out.wav> [--voice female|male] [--threads N] [--amx] [-v]\n");
        return 2;
    }
    const std::string voice = parse_voice(a.voice);
    if (voice.empty()) {
        errf("unknown voice %s (female or male)\n", a.voice.c_str());
        return 2;
    }
    if (!ensure_model(tts_model(), a.no_download)) return 1;
    ReadAloudStats st;
    std::string error;
    const double t0 = now_seconds();
    bool ok = read_aloud_file(widen(a.positional[0]), widen(a.positional[1]), voice, a.opt, [&](int i, int n) {
        if (a.verbose) errf("sentence %d/%d\n", i, n);
        return true;
    }, st, error);
    if (!ok) {
        errf("%s\n", error.c_str());
        return 1;
    }
    errf("%d sentences (%d refused) | speech %.2f s, file %.2f s | load %.3f s | session %.3f s | synthesis %.3f s "
         "(RTF %.3f) | total %.2f s | %s, %d threads%s\n",
         st.sentences, st.refused, st.speech_seconds, st.audio_seconds, st.load_seconds, st.session_seconds,
         st.synth_seconds, st.speech_seconds > 0 ? st.synth_seconds / st.speech_seconds : 0.0, now_seconds() - t0,
         st.impl.c_str(), st.threads, a.opt.tts_amx ? ", conv1d_amx" : "");
    return 0;
}

int cmd_download(const Args & a) {
    std::string what = a.positional.empty() ? "all" : a.positional[0];
    bool ok = true;
    if (what != "asr" && what != "multilingual" && what != "speakers" && what != "tts" && what != "all") {
        err("usage: live-dictate-win.exe download [asr|multilingual|speakers|tts|all]\n");
        return 2;
    }
    if (what == "asr" || what == "all") ok = ensure_model(asr_model(), false) && ok;
    if (what == "multilingual") ok = ensure_model(multilingual_model(), false) && ok;
    if (what == "speakers" || what == "all") ok = ensure_model(diarization_model(), false) && ok;
    if (what == "tts" || what == "all") ok = ensure_model(tts_model(), false) && ok;
    if (ok) errf("models in %s\n", narrow(models_dir()).c_str());
    return ok ? 0 : 1;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    int argc = 0;
    LPWSTR * argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::string> args;
    for (int i = 0; i < argc; ++i) args.push_back(narrow(argv[i]));
    LocalFree(argv);

    const std::string cmd = args.size() > 1 ? args[1] : "";
    const bool cli = cmd == "asr" || cmd == "say" || cmd == "tts" || cmd == "download" || cmd == "help" ||
                     cmd == "--help" || cmd == "-h" || cmd == "/?" || cmd == "--version" || cmd == "--l10n-check";
    if (!cli) {
        if (args.size() == 2 && file_exists(widen(cmd))) return run_read_aloud_gui(instance, widen(cmd));
        if (args.size() > 1) {
            console_init();
            errf("unknown command: %s\n\n%s", cmd.c_str(), kUsage);
            return 2;
        }
        return run_tray(instance);
    }

    console_init();
    if (cmd == "help" || cmd == "--help" || cmd == "-h" || cmd == "/?") {
        out(kUsage);
        return 0;
    }
    if (cmd == "--l10n-check") {
        std::string report;
        const bool ok = i18n_self_check(report);
        out(report);
        return ok ? 0 : 1;
    }
    if (cmd == "--version") {
        outf("live-dictate-win %s, %s\n", LDW_VERSION, engine_version().c_str());
        return 0;
    }
    Args a = parse(args, 2);
    if (!a.bad.empty()) {
        errf("%s\n\n%s", a.bad.c_str(), kUsage);
        return 2;
    }
    log_open(a.verbose);
    engine_logging(a.verbose ? 2 : 4);
    if (cmd == "asr") return cmd_asr(a);
    if (cmd == "say" || cmd == "tts") return cmd_say(a);
    return cmd_download(a);
}
