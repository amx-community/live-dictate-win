// The model catalog (the same files, revisions and checksums as the macOS Live Dictate) and the downloader.
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace ldw {

struct ModelFile {
    const char * name;       // file name under the models directory (may contain a subdirectory)
    const char * url;        // pinned revision
    long long size;          // bytes
    const char * sha256;     // lowercase hex
};

struct ModelSpec {
    const char * id;
    const char * display;
    std::vector<ModelFile> files;
    long long total_size() const;
};

const ModelSpec & asr_model();  // GigaAM-v4 RNN-T Q8_0
const ModelSpec & tts_model();  // GigaEdge TTS F16 + its two Russian text dictionaries

// %LOCALAPPDATA%\LiveDictateWin\models, or LDW_MODELS_DIR when set.
std::wstring models_dir();
std::wstring model_path(const ModelFile & f);
std::wstring tts_text_data_dir();  // models\gigaedge-tts-text-ru

// Every file present with the expected size (the checksum is verified when a file is downloaded).
bool model_present(const ModelSpec & m);

// (bytes done across all files of the model, total bytes); return false to cancel.
using Progress = std::function<bool(long long done, long long total)>;

// Downloads the missing files of `m`: through <file>.part, resumed with an HTTP Range request, checked for size and
// SHA-256 before it is moved into place. One download per model at a time (a lock file in the models directory).
bool download_model(const ModelSpec & m, const Progress & progress, std::string & error);

std::string sha256_file(const std::wstring & path, std::string & error);

}  // namespace ldw
