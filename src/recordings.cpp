#include "recordings.h"

#include "audio.h"
#include "util.h"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>

namespace ldw {

namespace {

bool read_file(const std::wstring & path, std::string & data) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size;
    GetFileSizeEx(h, &size);
    if (size.QuadPart > 64LL * 1024 * 1024) {
        CloseHandle(h);
        return false;
    }
    data.assign((size_t) size.QuadPart, '\0');
    DWORD got = 0;
    const bool ok = data.empty() || (ReadFile(h, data.data(), (DWORD) data.size(), &got, nullptr) && got == data.size());
    CloseHandle(h);
    return ok;
}

// Temporary file + rename, so a reader never sees half a record.
bool write_file_atomic(const std::wstring & path, const std::string & data, std::string & error) {
    const std::wstring tmp = path + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        error = "cannot write " + narrow(tmp);
        return false;
    }
    DWORD done = 0;
    const bool ok = WriteFile(h, data.data(), (DWORD) data.size(), &done, nullptr) && done == data.size();
    CloseHandle(h);
    if (!ok || !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmp.c_str());
        error = "cannot write " + narrow(path);
        return false;
    }
    return true;
}

bool remove_tree(const std::wstring & dir) {
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (f != INVALID_HANDLE_VALUE) {
        do {
            const std::wstring name = fd.cFileName;
            if (name == L"." || name == L"..") continue;
            const std::wstring p = dir + L"\\" + name;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) remove_tree(p);
            else DeleteFileW(p.c_str());
        } while (FindNextFileW(f, &fd));
        FindClose(f);
    }
    return RemoveDirectoryW(dir.c_str()) != 0;
}

// Folder names, sorted oldest first (the names start with the UTC time).
std::vector<std::wstring> folder_names() {
    std::vector<std::wstring> names;
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW((recordings_dir() + L"\\*").c_str(), &fd);
    if (f == INVALID_HANDLE_VALUE) return names;
    do {
        const std::wstring name = fd.cFileName;
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && name.size() >= 19 && name[0] >= L'0' && name[0] <= L'9')
            names.push_back(name);
    } while (FindNextFileW(f, &fd));
    FindClose(f);
    std::sort(names.begin(), names.end());
    return names;
}

std::string random_hex6() {
    unsigned char b[3] = {};
    BCryptGenRandom(nullptr, b, sizeof(b), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    return format("%02x%02x%02x", b[0], b[1], b[2]);
}

}  // namespace

std::wstring recordings_dir() {
    std::wstring d = app_data_dir() + L"\\recordings";
    make_dirs(d);
    return d;
}

std::string utc_timestamp() {
    SYSTEMTIME t;
    GetSystemTime(&t);
    return format("%04d-%02d-%02dT%02d:%02d:%02d.%03dZ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond,
                  t.wMilliseconds);
}

bool save_recording(const std::vector<float> & samples, Json record, std::string & id, std::string & error) {
    SYSTEMTIME t;
    GetSystemTime(&t);
    id = format("%04d%02d%02d-%02d%02d%02d-%03d-", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond,
                t.wMilliseconds) + random_hex6();
    const std::wstring dir = recordings_dir() + L"\\" + widen(id);
    if (!make_dirs(dir)) {
        error = "cannot create " + narrow(dir);
        return false;
    }
    Json r = Json::object();
    r.set("schema_version", 1);
    r.set("created_at", format("%04d-%02d-%02dT%02d:%02d:%02d.%03dZ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
                               t.wSecond, t.wMilliseconds));
    r.set("duration_seconds", samples.size() / 16000.0);
    for (const auto & kv : record.items()) r.set(kv.first, kv.second);
    if (r["retranscriptions"].is_null()) r.set("retranscriptions", Json::array());
    if (!write_wav16(dir + L"\\audio.wav", samples, 16000, error) ||
        !write_file_atomic(dir + L"\\record.json", r.dump(), error)) {
        remove_tree(dir);
        return false;
    }
    // Keep the newest 100.
    std::vector<std::wstring> names = folder_names();
    for (size_t i = 0; i + kKeepRecordings < names.size(); ++i) remove_tree(recordings_dir() + L"\\" + names[i]);
    return true;
}

bool load_recording(const std::string & id, Recording & out) {
    out = Recording();
    out.id = id;
    out.dir = recordings_dir() + L"\\" + widen(id);
    std::string data, error;
    if (!read_file(out.dir + L"\\record.json", data)) return false;
    if (!Json::parse(data, out.record, error) || out.record.type() != Json::Type::Object) {
        logf("recordings: %s/record.json: %s", id.c_str(), error.c_str());
        return false;
    }
    return true;
}

std::vector<Recording> list_recordings() {
    std::vector<Recording> out;
    std::vector<std::wstring> names = folder_names();
    for (auto it = names.rbegin(); it != names.rend(); ++it) {
        Recording r;
        if (load_recording(narrow(*it), r)) out.push_back(std::move(r));
    }
    return out;
}

bool append_retranscription(const std::string & id, const Json & entry, std::string & error) {
    Recording r;
    if (!load_recording(id, r)) {
        error = "recording " + id + " not found";
        return false;
    }
    Json & list = r.record.at("retranscriptions");
    if (list.type() != Json::Type::Array) list = Json::array();
    list.push(entry);
    return write_file_atomic(r.dir + L"\\record.json", r.record.dump(), error);
}

bool delete_recording(const std::string & id) {
    if (id.empty() || id.find_first_of("\\/.") != std::string::npos) return false;
    return remove_tree(recordings_dir() + L"\\" + widen(id));
}

int delete_all_recordings() {
    int n = 0;
    for (const auto & name : folder_names())
        if (remove_tree(recordings_dir() + L"\\" + name)) ++n;
    return n;
}

bool read_recording_audio(const Recording & r, std::vector<float> & samples, std::string & error) {
    Pcm pcm;
    if (!read_wav(r.audio_path(), pcm, error)) return false;
    samples = pcm.sample_rate == 16000 ? std::move(pcm.samples) : resample(pcm.samples, pcm.sample_rate, 16000);
    return true;
}

}  // namespace ldw
