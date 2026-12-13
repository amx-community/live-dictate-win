// Any audio file Windows can decode (WAV, MP3, FLAC, M4A/AAC, WMA, ...) to 16 kHz mono floats, through Media
// Foundation's Source Reader.
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace ldw {

struct DecodedAudio {
    std::vector<float> samples;  // 16 kHz mono
    int source_rate = 0, source_channels = 0;
    double seconds() const { return samples.size() / 16000.0; }
};

// `progress(fraction 0..1)`; return false to stop. Our own RIFF reader is used for plain WAV files (no Media
// Foundation needed: Windows N editions ship without it).
bool decode_audio_file(const std::wstring & path, DecodedAudio & out, std::string & error,
                       const std::function<bool(double)> & progress = {});

}  // namespace ldw
