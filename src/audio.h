// WAV files and sample-rate conversion.
#pragma once

#include <string>
#include <vector>

namespace ldw {

struct Pcm {
    std::vector<float> samples;  // mono
    int sample_rate = 0;
    double seconds() const { return sample_rate > 0 ? (double) samples.size() / sample_rate : 0.0; }
};

// Reads a RIFF/WAVE file: PCM 16/24/32-bit or IEEE float 32/64-bit, any rate, any channel count (averaged to mono).
bool read_wav(const std::wstring & path, Pcm & pcm, std::string & error);
// Writes 16-bit PCM mono through a temporary file that replaces `path` only when complete.
bool write_wav16(const std::wstring & path, const std::vector<float> & samples, int sample_rate, std::string & error);

// Windowed-sinc resampling (Blackman window, cutoff below the lower Nyquist).
std::vector<float> resample(const std::vector<float> & in, int from_rate, int to_rate);

}  // namespace ldw
