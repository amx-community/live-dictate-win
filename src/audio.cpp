#include "audio.h"

#include "util.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace ldw {

namespace {

bool read_all(const std::wstring & path, std::vector<uint8_t> & data, std::string & error) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        error = "cannot open " + narrow(path);
        return false;
    }
    LARGE_INTEGER size;
    GetFileSizeEx(h, &size);
    if (size.QuadPart > (1LL << 31)) {
        CloseHandle(h);
        error = "file too large: " + narrow(path);
        return false;
    }
    data.resize((size_t) size.QuadPart);
    DWORD got = 0;
    bool ok = data.empty() || (ReadFile(h, data.data(), (DWORD) data.size(), &got, nullptr) && got == data.size());
    CloseHandle(h);
    if (!ok) error = "cannot read " + narrow(path);
    return ok;
}

uint32_t u32(const uint8_t * p) {
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t) p[3] << 24);
}
uint16_t u16(const uint8_t * p) {
    return (uint16_t) (p[0] | (p[1] << 8));
}

}  // namespace

bool read_wav(const std::wstring & path, Pcm & pcm, std::string & error) {
    std::vector<uint8_t> d;
    if (!read_all(path, d, error)) return false;
    if (d.size() < 12 || std::memcmp(d.data(), "RIFF", 4) != 0 || std::memcmp(d.data() + 8, "WAVE", 4) != 0) {
        error = "not a RIFF/WAVE file: " + narrow(path);
        return false;
    }
    int tag = 0, channels = 0, rate = 0, bits = 0;
    const uint8_t * data = nullptr;
    size_t data_size = 0;
    size_t pos = 12;
    while (pos + 8 <= d.size()) {
        const uint8_t * c = d.data() + pos;
        uint32_t size = u32(c + 4);
        size_t body = pos + 8;
        size_t avail = d.size() - body;
        if (std::memcmp(c, "fmt ", 4) == 0 && size >= 16 && avail >= 16) {
            tag = u16(c + 8);
            channels = u16(c + 10);
            rate = (int) u32(c + 12);
            bits = u16(c + 22);
            if (tag == 0xFFFE && size >= 40 && avail >= 40) tag = u16(c + 32);  // WAVE_FORMAT_EXTENSIBLE subformat
        } else if (std::memcmp(c, "data", 4) == 0) {
            data = d.data() + body;
            data_size = std::min<size_t>(size, avail);
            break;
        }
        pos = body + size + (size & 1);
    }
    if (!data || channels <= 0 || rate <= 0) {
        error = "no fmt/data chunk in " + narrow(path);
        return false;
    }
    const int bytes = bits / 8;
    const bool pcm_int = tag == 1 && (bits == 16 || bits == 24 || bits == 32);
    const bool pcm_float = tag == 3 && (bits == 32 || bits == 64);
    if (!pcm_int && !pcm_float) {
        error = format("unsupported WAV encoding (format %d, %d bits)", tag, bits);
        return false;
    }
    const size_t frames = data_size / ((size_t) bytes * channels);
    pcm.sample_rate = rate;
    pcm.samples.assign(frames, 0.0f);
    for (size_t f = 0; f < frames; ++f) {
        double sum = 0;
        for (int ch = 0; ch < channels; ++ch) {
            const uint8_t * p = data + (f * channels + ch) * bytes;
            double v = 0;
            if (pcm_int) {
                if (bits == 16) v = (int16_t) u16(p) / 32768.0;
                else if (bits == 24) v = (double) ((int32_t) ((p[0] << 8) | (p[1] << 16) | ((uint32_t) p[2] << 24)) >> 8) / 8388608.0;
                else v = (int32_t) u32(p) / 2147483648.0;
            } else if (bits == 32) {
                float x;
                std::memcpy(&x, p, 4);
                v = x;
            } else {
                double x;
                std::memcpy(&x, p, 8);
                v = x;
            }
            sum += v;
        }
        pcm.samples[f] = (float) (sum / channels);
    }
    return true;
}

bool write_wav16(const std::wstring & path, const std::vector<float> & samples, int sample_rate, std::string & error) {
    const uint32_t data_bytes = (uint32_t) (samples.size() * 2);
    std::vector<uint8_t> buf(44 + data_bytes);
    auto put32 = [&](size_t at, uint32_t v) { std::memcpy(buf.data() + at, &v, 4); };
    auto put16 = [&](size_t at, uint16_t v) { std::memcpy(buf.data() + at, &v, 2); };
    std::memcpy(buf.data(), "RIFF", 4);
    put32(4, 36 + data_bytes);
    std::memcpy(buf.data() + 8, "WAVEfmt ", 8);
    put32(16, 16);
    put16(20, 1);
    put16(22, 1);
    put32(24, (uint32_t) sample_rate);
    put32(28, (uint32_t) sample_rate * 2);
    put16(32, 2);
    put16(34, 16);
    std::memcpy(buf.data() + 36, "data", 4);
    put32(40, data_bytes);
    for (size_t i = 0; i < samples.size(); ++i) {
        float x = std::clamp(samples[i], -1.0f, 1.0f);
        int16_t v = (int16_t) std::lround(x * 32767.0f);
        std::memcpy(buf.data() + 44 + i * 2, &v, 2);
    }
    std::wstring tmp = path + L".part";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        error = "cannot create " + narrow(tmp);
        return false;
    }
    DWORD done = 0;
    bool ok = WriteFile(h, buf.data(), (DWORD) buf.size(), &done, nullptr) && done == buf.size();
    CloseHandle(h);
    if (!ok || !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());
        error = "cannot write " + narrow(path);
        return false;
    }
    return true;
}

std::vector<float> resample(const std::vector<float> & in, int from_rate, int to_rate) {
    if (from_rate == to_rate || in.empty() || from_rate <= 0 || to_rate <= 0) return in;
    // Rational ratio L/M; output i sits at input position i*M/L, so its filter depends only on (i*M) mod L:
    // one table of L phases (48 kHz -> 16 kHz: L = 1; 44.1 kHz -> 16 kHz: L = 160).
    long long a = from_rate, b = to_rate;
    while (b) {
        long long t = a % b;
        a = b;
        b = t;
    }
    const long long L = to_rate / a, M = from_rate / a;
    const double ratio = (double) to_rate / from_rate;
    const double scale = std::min(1.0, ratio);
    const double cutoff = 0.5 * scale * 0.94;              // cycles per input sample
    const int half = (int) std::ceil(16.0 / scale);         // taps on each side, in input samples
    const int taps = 2 * half;
    const double pi = 3.14159265358979323846;
    auto weight = [&](double t) {
        const double x = 2.0 * cutoff * t;
        const double sinc = std::fabs(x) < 1e-9 ? 1.0 : std::sin(pi * x) / (pi * x);
        const double u = (t + half) / (2.0 * half);  // 0..1 across the window
        const double win = (u <= 0 || u >= 1) ? 0.0 : 0.42 - 0.5 * std::cos(2 * pi * u) + 0.08 * std::cos(4 * pi * u);
        return sinc * win;
    };
    const bool table = L <= 4096;
    std::vector<float> coef;
    if (table) {
        coef.resize((size_t) (L * taps));
        for (long long p = 0; p < L; ++p) {
            const double frac = (double) p / L;
            double sum = 0;
            for (int j = 0; j < taps; ++j) sum += weight((j - half + 1) - frac);
            for (int j = 0; j < taps; ++j) coef[(size_t) (p * taps + j)] = (float) (weight((j - half + 1) - frac) / sum);
        }
    }
    const size_t n_out = (size_t) ((long long) in.size() * L / M);
    std::vector<float> out(n_out);
    const long long n_in = (long long) in.size();
    for (size_t i = 0; i < n_out; ++i) {
        const long long pos = (long long) i * M;
        const long long base = pos / L;
        const long long first = base - half + 1;
        if (table) {
            const float * w = &coef[(size_t) ((pos % L) * taps)];
            float acc = 0;
            if (first >= 0 && first + taps <= n_in) {
                const float * x = &in[(size_t) first];
                for (int j = 0; j < taps; ++j) acc += w[j] * x[j];
            } else {
                for (int j = 0; j < taps; ++j) {
                    const long long k = first + j;
                    if (k >= 0 && k < n_in) acc += w[j] * in[(size_t) k];
                }
            }
            out[i] = acc;
        } else {
            const double frac = (double) (pos % L) / L;
            double acc = 0, sum = 0;
            for (int j = 0; j < taps; ++j) {
                const double w = weight((j - half + 1) - frac);
                sum += w;
                const long long k = first + j;
                if (k >= 0 && k < n_in) acc += w * in[(size_t) k];
            }
            out[i] = (float) (sum != 0 ? acc / sum : 0.0);
        }
    }
    return out;
}

}  // namespace ldw
