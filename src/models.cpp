#include "models.h"

#include "util.h"

#include <windows.h>
#include <bcrypt.h>
#include <winhttp.h>

#include <vector>

#define LDW_WIDEN2(x) L##x
#define LDW_WIDEN(x) LDW_WIDEN2(x)
#define LDW_VERSION_W LDW_WIDEN(LDW_VERSION)

namespace ldw {

long long ModelSpec::total_size() const {
    long long t = 0;
    for (const auto & f : files) t += f.size;
    return t;
}

int ModelSpec::megabytes() const {
    return (int) ((total_size() + 500000) / 1000000);
}

const ModelSpec & asr_model() {
    static const ModelSpec m{
        "gigaam-v4",
        "GigaAM-v4",
        ModelKind::Recognition,
        {{"gigaam-v4-rnnt-q8_0.gguf",
          "https://huggingface.co/amx-community/GigaAM-v4-GGUF/resolve/395373afe9eae8f21834bb8f43c3623c9da3c220/"
          "gigaam-v4-rnnt-q8_0.gguf",
          270912032LL, "14ad051b9e61a732aca2b7de8466553a64a6d6749341f2440cc5afa59c4ebe53"}},
        {"ru", "en"},
        false};
    return m;
}

const ModelSpec & multilingual_model() {
    static const ModelSpec m{
        "gigaam-multilingual-v2",
        "GigaAM Multilingual-v2",
        ModelKind::Recognition,
        {{"gigaam-multilingual-v2-rnnt-q8_0.gguf",
          "https://huggingface.co/audio-cpp/audio.cpp-gguf/resolve/6ce7ba8b319aa35d385a9481d69fc03de14ac72f/"
          "GigaAM-ASR-GGUF/gigaam-multilingual-v2-rnnt-q8_0.gguf",
          867834368LL, "8f51325379f1a82eb6b96af1c21e3e9ab1b93177ab95d7dd5e5d6af382ac9d3f"}},
        // The order of language_conditioning.languages in the GGUF's config.
        {"ru", "en", "kk", "ky", "uz", "be", "fr", "es", "ba", "ka", "hy", "ro", "tk", "az", "tg", "de", "it", "nl", "pl",
         "pt", "tt"},
        true};
    return m;
}

const ModelSpec & diarization_model() {
    // audio.cpp's GGUF of NVIDIA's checkpoint (OpenMDW-1.1).
    static const ModelSpec m{
        "nemotron-3-diarization",
        "Nemotron 3 Diarization",
        ModelKind::Diarization,
        {{"nemotron-3-diarization-q8_0.gguf",
          "https://huggingface.co/audio-cpp/Nemotron-3-Diarization-GGUF/resolve/647d39feaa0e91dca5ce355a95403837b76dff56/"
          "nemotron-3-diarization-q8_0.gguf",
          106675136LL, "9a737455bd10123bcf1e036d9a0b07b6e8c42e7d0dd1a5ee4141dc386db46d0b"}},
        {},
        false};
    return m;
}

const ModelSpec & tts_model() {
    static const ModelSpec m{
        "gigaedge-tts",
        "GigaEdge TTS",
        ModelKind::Speech,
        {{"gigaedge-tts-f16.gguf",
          "https://huggingface.co/amx-community/GigaEdge-TTS-GGUF/resolve/77a0cda3c61825fd146e2903a2590476188381ff/"
          "gigaedge-tts-f16.gguf",
          207949472LL, "0017363fcf5738574f1f7e65e96d599868820d344387a235f60c58184181d770"},
         // CC BY-SA 4.0 dictionaries of the text stage ('ё' and the agreement of numbers), from the original repository.
         {"gigaedge-tts-text-ru\\yo.dict",
          "https://huggingface.co/ai-sage/GigaEdge-Models/resolve/d73a095e41605a0c943b3058d37b63e62c77fb5f/"
          "tts/model/text/ru/yo.dict",
          732419LL, "2d7af547e7d30393cb85fee248e75b350638d384bba34a4afdd4880bf430c52e"},
         {"gigaedge-tts-text-ru\\morph.dict",
          "https://huggingface.co/ai-sage/GigaEdge-Models/resolve/d73a095e41605a0c943b3058d37b63e62c77fb5f/"
          "tts/model/text/ru/morph.dict",
          3473259LL, "20aa9dcf1d0d7fe0c6df78287933f0bdc577e50e01a021e43823e1bd79a04380"}},
        {"ru"},
        false};
    return m;
}

const std::vector<const ModelSpec *> & recognition_models() {
    static const std::vector<const ModelSpec *> v = {&asr_model(), &multilingual_model()};
    return v;
}

const std::vector<const ModelSpec *> & downloadable_models() {
    static const std::vector<const ModelSpec *> v = {&asr_model(), &multilingual_model(), &diarization_model(),
                                                     &tts_model()};
    return v;
}

const ModelSpec * find_model(const std::string & id) {
    for (const ModelSpec * m : downloadable_models())
        if (id == m->id) return m;
    return nullptr;
}

const ModelSpec & resolve_recognition(const std::string & id) {
    for (const ModelSpec * m : recognition_models())
        if (id == m->id) return *m;
    return asr_model();
}

Deletion plan_deletion(const ModelSpec & m, const std::string & selected_id, bool speakers_on, bool dictating,
                       const std::string & downloading_id, const std::string & busy_recognition_id, bool speaking) {
    Deletion d;
    if (downloading_id == m.id) {
        d.blocked = Deletion::Blocked::Downloading;
        return d;
    }
    if (m.kind == ModelKind::Speech) {
        if (speaking) d.blocked = Deletion::Blocked::Speaking;
        else d.releases_synthesizer = true;
        return d;
    }
    if (m.kind == ModelKind::Diarization) {
        d.releases_diarizer = true;
        d.switches_speakers_off = speakers_on;
        return d;
    }
    // Any recognition model while recording: the one loaded may still be the previous selection.
    if (dictating) {
        d.blocked = Deletion::Blocked::Dictating;
        return d;
    }
    if (busy_recognition_id == m.id) {
        d.blocked = Deletion::Blocked::Retranscribing;
        return d;
    }
    d.unloads_dictation_model = &resolve_recognition(selected_id) == &m;
    return d;
}

std::string selection_after_download(const std::string & selected_id, const std::string & downloaded_id,
                                     const std::vector<std::string> & installed) {
    const ModelSpec & selected = resolve_recognition(selected_id);
    auto has = [&](const std::string & id) {
        for (const auto & x : installed)
            if (x == id) return true;
        return false;
    };
    if (has(selected.id)) return selected.id;
    bool others = false;
    for (const ModelSpec * m : recognition_models())
        if (m->id != downloaded_id && has(m->id)) others = true;
    const ModelSpec * d = find_model(downloaded_id);
    return !others && d && d->kind == ModelKind::Recognition ? downloaded_id : std::string(selected.id);
}

std::vector<std::string> language_hints(const ModelSpec & m) {
    std::vector<std::string> v;
    if (!m.language_hint) return v;
    v.push_back("");
    v.push_back("ru-en");
    for (const char * l : m.languages) v.push_back(l);
    return v;
}

std::string effective_language(const std::string & hint, const ModelSpec & m) {
    std::string h;
    for (char c : hint)
        if (c != ' ') h += (char) tolower((unsigned char) c);
    for (const auto & x : language_hints(m))
        if (x == h) return h;
    return "";
}

std::wstring models_dir() {
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetEnvironmentVariableW(L"LDW_MODELS_DIR", buf, (DWORD) (sizeof(buf) / sizeof(buf[0])));
    std::wstring dir = (n > 0 && n < sizeof(buf) / sizeof(buf[0])) ? std::wstring(buf, n) : app_data_dir() + L"\\models";
    make_dirs(dir);
    return dir;
}

std::wstring model_path(const ModelFile & f) {
    return models_dir() + L"\\" + widen(f.name);
}

std::wstring tts_text_data_dir() {
    return models_dir() + L"\\gigaedge-tts-text-ru";
}

bool model_present(const ModelSpec & m) {
    for (const auto & f : m.files)
        if (file_size(model_path(f)) != f.size) return false;
    return true;
}

long long model_partial_bytes(const ModelSpec & m) {
    long long t = 0;
    for (const auto & f : m.files) {
        const long long whole = file_size(model_path(f));
        if (whole == f.size) {
            t += whole;
            continue;
        }
        const long long part = file_size(model_path(f) + L".part");
        if (part > 0 && part <= f.size) t += part;
    }
    return t;
}

bool delete_model_files(const ModelSpec & m, std::string & error) {
    const std::wstring lock_path = models_dir() + L"\\." + widen(m.id) + L".download.lock";
    // The download holds this file open without sharing: while it exists and is open, a download runs (maybe in
    // another process, e.g. the command line).
    HANDLE lock = CreateFileW(lock_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (lock == INVALID_HANDLE_VALUE) {
        error = std::string(m.display) + " is being downloaded";
        return false;
    }
    bool ok = true;
    for (const auto & f : m.files) {
        for (const std::wstring & p : {model_path(f), model_path(f) + L".part"}) {
            if (GetFileAttributesW(p.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
            if (!DeleteFileW(p.c_str())) {
                error = format("cannot delete %s (error %lu)", narrow(p).c_str(), GetLastError());
                ok = false;
            }
        }
    }
    if (m.kind == ModelKind::Speech) RemoveDirectoryW(tts_text_data_dir().c_str());
    CloseHandle(lock);
    logf("delete %s: %s", m.id, ok ? "ok" : error.c_str());
    return ok;
}

std::string sha256_file(const std::wstring & path, std::string & error) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN,
                           nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        error = "cannot open " + narrow(path);
        return {};
    }
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    std::string hex;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 &&
        BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0) {
        std::vector<unsigned char> buf(4 << 20);
        DWORD got = 0;
        bool ok = true;
        while ((ok = ReadFile(h, buf.data(), (DWORD) buf.size(), &got, nullptr) != 0) && got > 0)
            BCryptHashData(hash, buf.data(), got, 0);
        unsigned char digest[32];
        if (ok && BCryptFinishHash(hash, digest, sizeof(digest), 0) == 0) {
            static const char * digits = "0123456789abcdef";
            for (unsigned char b : digest) {
                hex += digits[b >> 4];
                hex += digits[b & 15];
            }
        } else {
            error = "cannot read " + narrow(path);
        }
    } else {
        error = "BCrypt SHA-256 unavailable";
    }
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(h);
    return hex;
}

namespace {

struct WinHttp {
    HINTERNET h = nullptr;
    explicit WinHttp(HINTERNET x = nullptr) : h(x) {}
    ~WinHttp() {
        if (h) WinHttpCloseHandle(h);
    }
    WinHttp(const WinHttp &) = delete;
    WinHttp & operator=(const WinHttp &) = delete;
};

std::string last_error_text(const char * what) {
    return format("%s failed (error %lu)", what, GetLastError());
}

// GET `url` into `part`, appending from its current size when the server honours Range.
bool fetch(const ModelFile & f, const std::wstring & part, long long base_done, long long total, const Progress & progress,
           std::string & error) {
    std::wstring url = widen(f.url);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256], path[2048];
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) {
        error = last_error_text("WinHttpCrackUrl");
        return false;
    }
    WinHttp session(WinHttpOpen(L"live-dictate-win/" LDW_VERSION_W, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.h) {
        error = last_error_text("WinHttpOpen");
        return false;
    }
    WinHttpSetTimeouts(session.h, 15000, 15000, 30000, 60000);
    WinHttp connect(WinHttpConnect(session.h, host, uc.nPort, 0));
    if (!connect.h) {
        error = last_error_text("WinHttpConnect");
        return false;
    }
    DWORD flags = uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
    WinHttp request(WinHttpOpenRequest(connect.h, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                       flags));
    if (!request.h) {
        error = last_error_text("WinHttpOpenRequest");
        return false;
    }
    long long have = file_size(part);
    if (have < 0) have = 0;
    if (have > f.size) {
        DeleteFileW(part.c_str());
        have = 0;
    }
    std::wstring headers;
    if (have > 0) headers = L"Range: bytes=" + std::to_wstring(have) + L"-\r\n";
    if (!WinHttpSendRequest(request.h, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
                            headers.empty() ? 0 : (DWORD) -1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.h, nullptr)) {
        error = last_error_text("HTTP request");
        return false;
    }
    DWORD status = 0, len = sizeof(status);
    WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                        &status, &len, WINHTTP_NO_HEADER_INDEX);
    bool append = false;
    if (status == 206 && have > 0) {
        append = true;
    } else if (status == 416 && have == f.size) {
        return true;  // already complete
    } else if (status != 200) {
        error = format("HTTP %lu for %s", status, f.url);
        return false;
    }
    HANDLE out = CreateFileW(part.c_str(), GENERIC_WRITE, 0, nullptr, append ? OPEN_ALWAYS : CREATE_ALWAYS,
                             FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE) {
        error = "cannot write " + narrow(part);
        return false;
    }
    if (append) {
        LARGE_INTEGER zero{};
        SetFilePointerEx(out, zero, nullptr, FILE_END);
    }
    long long done = append ? have : 0;
    std::vector<char> buf(1 << 20);
    bool ok = true;
    for (;;) {
        DWORD got = 0;
        if (!WinHttpReadData(request.h, buf.data(), (DWORD) buf.size(), &got)) {
            error = last_error_text("WinHttpReadData");
            ok = false;
            break;
        }
        if (got == 0) break;
        DWORD written = 0;
        if (!WriteFile(out, buf.data(), got, &written, nullptr) || written != got) {
            error = "cannot write " + narrow(part);
            ok = false;
            break;
        }
        done += got;
        if (progress && !progress(base_done + done, total)) {
            error = "cancelled";
            ok = false;
            break;
        }
    }
    CloseHandle(out);
    return ok;
}

}  // namespace

bool download_model(const ModelSpec & m, const Progress & progress, std::string & error) {
    const std::wstring dir = models_dir();
    const std::wstring lock_path = dir + L"\\." + widen(m.id) + L".download.lock";
    HANDLE lock = CreateFileW(lock_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (lock == INVALID_HANDLE_VALUE) {
        error = std::string(m.display) + " is being downloaded by another process";
        return false;
    }
    const long long total = m.total_size();
    long long base = 0;
    bool ok = true;
    for (const auto & f : m.files) {
        const std::wstring path = model_path(f);
        if (file_size(path) == f.size) {
            base += f.size;
            continue;
        }
        make_dirs(parent_dir(path));
        const std::wstring part = path + L".part";
        logf("download %s -> %s", f.url, narrow(path).c_str());
        // One retry from scratch when the first attempt (possibly a resume) ends with a wrong size or checksum.
        for (int attempt = 0; attempt < 2; ++attempt) {
            ok = fetch(f, part, base, total, progress, error);
            if (!ok) break;
            const long long got = file_size(part);
            if (got != f.size) {
                error = format("%s: got %lld bytes, expected %lld", f.name, got, f.size);
                ok = false;
            } else {
                std::string sum = sha256_file(part, error);
                if (sum != f.sha256) {
                    if (error.empty()) error = format("%s: SHA-256 mismatch (%s)", f.name, sum.c_str());
                    ok = false;
                }
            }
            if (ok) break;
            DeleteFileW(part.c_str());
            logf("download %s: %s%s", f.name, error.c_str(), attempt == 0 ? ", retrying" : "");
        }
        if (!ok) break;
        if (!MoveFileExW(part.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            error = "cannot move " + narrow(part) + " into place";
            ok = false;
            break;
        }
        logf("download %s: ok, size and SHA-256 verified", f.name);
        base += f.size;
    }
    CloseHandle(lock);
    return ok;
}

}  // namespace ldw
