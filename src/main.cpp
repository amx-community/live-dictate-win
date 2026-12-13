// live-dictate-win: entry point. No arguments: the tray app. `asr`, `say`, `download`: the command line.
// A text file as the only argument (dropped on the exe): read it aloud into a WAV next to it.

#include "app.h"
#include "audio.h"
#include "engine.h"
#include "jobs.h"
#include "models.h"
#include "util.h"

#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <string>
#include <vector>

using namespace ldw;

namespace {

const char * kUsage =
    "live-dictate-win " LDW_VERSION " - dictation and read-aloud for Windows on audio.cpp\n"
    "\n"
    "Usage:\n"
    "  live-dictate-win.exe                         the tray app: hold F12 to dictate\n"
    "  live-dictate-win.exe <file.txt>              read the file aloud into <file>.wav\n"
    "  live-dictate-win.exe asr <file.wav>          recognize a WAV file (GigaAM-v4), text to stdout\n"
    "  live-dictate-win.exe say <in.txt> <out.wav>  read a text file aloud (GigaEdge TTS) into a WAV\n"
    "  live-dictate-win.exe download [asr|tts|all]  download the models\n"
    "\n"
    "Options:\n"
    "  --threads N        CPU threads (default: physical cores)\n"
    "  --impl X           auto (default: optimized_v1 where available), optimized_v1, default\n"
    "  --repeat N         asr: run the recognition N times, print each time (benchmarks)\n"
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

int cmd_asr(const Args & a) {
    if (a.positional.size() != 1) {
        err("usage: live-dictate-win.exe asr <file.wav> [--threads N] [--impl X] [--repeat N] [-v]\n");
        return 2;
    }
    if (!ensure_model(asr_model(), a.no_download)) return 1;
    std::string error;
    Pcm pcm;
    if (!read_wav(widen(a.positional[0]), pcm, error)) {
        errf("%s\n", error.c_str());
        return 1;
    }
    double t0 = now_seconds();
    std::vector<float> s16 = resample(pcm.samples, pcm.sample_rate, 16000);
    const double resample_s = now_seconds() - t0;
    auto asr = Asr::load(model_path(asr_model().files[0]), a.opt, error);
    if (!asr) {
        errf("%s\n", error.c_str());
        return 1;
    }
    std::string text;
    std::vector<double> times;
    for (int r = 0; r < a.repeat; ++r) {
        if (!asr->transcribe(s16, text, error)) {
            errf("%s\n", error.c_str());
            return 1;
        }
        times.push_back(asr->last_run_seconds);
        if (a.repeat > 1) errf("run %d: %.3f s\n", r + 1, asr->last_run_seconds);
    }
    out(text + "\n");
    std::vector<double> sorted = times;
    std::sort(sorted.begin(), sorted.end());
    const double med = sorted[sorted.size() / 2];
    const double audio_s = s16.size() / 16000.0;
    errf("audio %.2f s | resample %.3f s | load %.3f s | session %.3f s | recognize %.3f s%s (x%.0f real time) | %s, %d "
         "threads\n",
         audio_s, resample_s, asr->load_seconds, asr->session_seconds, med, a.repeat > 1 ? " median" : "",
         med > 0 ? audio_s / med : 0.0, asr->impl.c_str(), asr->threads);
    return 0;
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
    if (what == "asr" || what == "all") ok = ensure_model(asr_model(), false) && ok;
    if (what == "tts" || what == "all") ok = ensure_model(tts_model(), false) && ok;
    if (what != "asr" && what != "tts" && what != "all") {
        err("usage: live-dictate-win.exe download [asr|tts|all]\n");
        return 2;
    }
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
                     cmd == "--help" || cmd == "-h" || cmd == "/?" || cmd == "--version";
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
