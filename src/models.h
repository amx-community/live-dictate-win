// The model catalog (the same files, revisions, sizes and checksums as ModelCatalog of Live Dictate for macOS), the
// rules that tie the selection, the files on disk and deletion together, and the downloader.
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

enum class ModelKind { Recognition, Diarization, Speech };

struct ModelSpec {
    const char * id;
    const char * display;
    ModelKind kind;
    std::vector<ModelFile> files;
    std::vector<const char *> languages;  // recognition: the codes it knows (Multilingual-v2: GGUF order)
    bool language_hint = false;           // takes the `language` request option
    long long total_size() const;
    int megabytes() const;  // decimal, rounded (271, 868)
};

const ModelSpec & asr_model();            // GigaAM-v4 RNN-T Q8_0 (the default)
const ModelSpec & multilingual_model();   // GigaAM Multilingual-v2 RNN-T Q8_0, 21 languages
const ModelSpec & diarization_model();    // Nemotron 3 Diarization Q8_0
const ModelSpec & tts_model();            // GigaEdge TTS F16 + its two Russian text dictionaries

// Recognition models, smallest first.
const std::vector<const ModelSpec *> & recognition_models();
// Everything downloadable, in the order of Settings > Models.
const std::vector<const ModelSpec *> & downloadable_models();
const ModelSpec * find_model(const std::string & id);
// The stored selection, or GigaAM-v4 for a missing or unknown id.
const ModelSpec & resolve_recognition(const std::string & id);

// %LOCALAPPDATA%\LiveDictateWin\models, or LDW_MODELS_DIR when set.
std::wstring models_dir();
std::wstring model_path(const ModelFile & f);
std::wstring tts_text_data_dir();  // models\gigaedge-tts-text-ru

// Every file present with the expected size (the checksum is verified when a file is downloaded).
bool model_present(const ModelSpec & m);
// Bytes of the model already in .part files and complete files (a download that was stopped resumes from there).
long long model_partial_bytes(const ModelSpec & m);
// Removes the files of `m` and their .part files (the dictionaries' folder too). Refused while it downloads.
bool delete_model_files(const ModelSpec & m, std::string & error);

// (bytes done across all files of the model, total bytes); return false to cancel.
using Progress = std::function<bool(long long done, long long total)>;

// Downloads the missing files of `m`: through <file>.part, resumed with an HTTP Range request, checked for size and
// SHA-256 before it is moved into place. One download per model at a time (a lock file in the models directory).
// A cancelled download keeps its .part file; `error` is then "cancelled".
bool download_model(const ModelSpec & m, const Progress & progress, std::string & error);

std::string sha256_file(const std::wstring & path, std::string & error);

// --- Rules (ModelCatalog of the Mac app), pure ---

struct Deletion {
    enum class Blocked { None, Downloading, Dictating, Retranscribing, Speaking };
    Blocked blocked = Blocked::None;
    bool unloads_dictation_model = false;  // the selected one: the app is left "selected model missing"
    bool releases_diarizer = false;
    bool switches_speakers_off = false;
    bool releases_synthesizer = false;
};
Deletion plan_deletion(const ModelSpec & m, const std::string & selected_id, bool speakers_on, bool dictating,
                       const std::string & downloading_id, const std::string & busy_recognition_id, bool speaking);

// The selection after a download finished: the downloaded model becomes it only when the selected one is not on
// disk and the download is the only recognition model there (the first model downloaded is the one that works).
std::string selection_after_download(const std::string & selected_id, const std::string & downloaded_id,
                                     const std::vector<std::string> & installed);

// Multilingual-v2's language hints: "" (automatic), "ru-en", then its languages; empty for a model without one.
std::vector<std::string> language_hints(const ModelSpec & m);
// The `language` option to send: the stored hint when the model offers it, else "" (automatic).
std::string effective_language(const std::string & hint, const ModelSpec & m);

}  // namespace ldw
