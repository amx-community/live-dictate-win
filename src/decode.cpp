#include "decode.h"

#include "audio.h"
#include "util.h"

#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>

#include <algorithm>
#include <cstring>

namespace ldw {

namespace {

template <class T> struct Com {
    T * p = nullptr;
    ~Com() {
        if (p) p->Release();
    }
    T ** operator&() { return &p; }
    T * operator->() { return p; }
};

std::string hr_text(const char * what, HRESULT hr) {
    return format("%s failed (0x%08lx)", what, (unsigned long) hr);
}

bool decode_mf(const std::wstring & path, DecodedAudio & out, std::string & error,
               const std::function<bool(double)> & progress) {
    HRESULT hr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    if (FAILED(hr)) {
        error = hr_text("Media Foundation (MFStartup)", hr);
        return false;
    }
    bool ok = false;
    {
        Com<IMFSourceReader> reader;
        Com<IMFMediaType> want, got;
        do {
            hr = MFCreateSourceReaderFromURL(path.c_str(), nullptr, &reader);
            if (FAILED(hr)) {
                error = hr == MF_E_UNSUPPORTED_BYTESTREAM_TYPE || hr == MF_E_INVALIDMEDIATYPE
                            ? "not an audio file Windows can decode"
                            : hr_text("opening the file (MFCreateSourceReaderFromURL)", hr);
                break;
            }
            reader->SetStreamSelection((DWORD) MF_SOURCE_READER_ALL_STREAMS, FALSE);
            reader->SetStreamSelection((DWORD) MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE);
            // 32-bit float; ask for 16 kHz mono too (the Source Reader resamples and downmixes since Windows 8).
            MFCreateMediaType(&want);
            want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
            want->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
            want->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 16000);
            want->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 1);
            want->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 32);
            want->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
            want->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 64000);
            hr = reader->SetCurrentMediaType((DWORD) MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, want.p);
            if (FAILED(hr)) {
                // Then float at the file's own rate and channels; we convert.
                want.p->Release();
                want.p = nullptr;
                MFCreateMediaType(&want);
                want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
                want->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
                hr = reader->SetCurrentMediaType((DWORD) MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, want.p);
                if (FAILED(hr)) {
                    error = hr == MF_E_INVALIDMEDIATYPE || hr == MF_E_TOPO_CODEC_NOT_FOUND
                                ? "no decoder for this file's audio"
                                : hr_text("SetCurrentMediaType", hr);
                    break;
                }
            }
            hr = reader->GetCurrentMediaType((DWORD) MF_SOURCE_READER_FIRST_AUDIO_STREAM, &got);
            if (FAILED(hr)) {
                error = hr_text("GetCurrentMediaType", hr);
                break;
            }
            UINT32 rate = 0, channels = 0;
            got->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
            got->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels);
            if (rate == 0 || channels == 0) {
                error = "the decoder reported no sample rate";
                break;
            }
            {
                // Source format, for the log.
                Com<IMFMediaType> native;
                if (SUCCEEDED(reader->GetNativeMediaType((DWORD) MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, &native))) {
                    UINT32 r = 0, c = 0;
                    native->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &r);
                    native->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &c);
                    out.source_rate = (int) r;
                    out.source_channels = (int) c;
                }
            }
            double duration = 0;
            {
                PROPVARIANT v;
                PropVariantInit(&v);
                if (SUCCEEDED(reader->GetPresentationAttribute((DWORD) MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &v)) &&
                    v.vt == VT_UI8)
                    duration = v.uhVal.QuadPart / 1e7;
                PropVariantClear(&v);
            }
            std::vector<float> mono;  // at `rate`
            if (duration > 0) mono.reserve((size_t) (duration * rate) + rate);
            bool stopped = false;
            for (;;) {
                DWORD flags = 0;
                LONGLONG ts = 0;
                Com<IMFSample> sample;
                hr = reader->ReadSample((DWORD) MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, nullptr, &flags, &ts, &sample);
                if (FAILED(hr)) {
                    error = hr_text("decoding (ReadSample)", hr);
                    break;
                }
                if (sample.p) {
                    Com<IMFMediaBuffer> buf;
                    if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buf))) {
                        BYTE * data = nullptr;
                        DWORD len = 0;
                        if (SUCCEEDED(buf->Lock(&data, nullptr, &len))) {
                            const size_t frames = len / (4 * channels);
                            const float * f = (const float *) data;
                            for (size_t i = 0; i < frames; ++i) {
                                float sum = 0;
                                for (UINT32 c = 0; c < channels; ++c) sum += f[i * channels + c];
                                mono.push_back(sum / channels);
                            }
                            buf->Unlock();
                        }
                    }
                }
                if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
                if (progress && duration > 0 && !progress(std::min(0.999, ts / 1e7 / duration))) {
                    stopped = true;
                    error = "cancelled";
                    break;
                }
            }
            if (FAILED(hr) || stopped) break;
            out.samples = rate == 16000 ? std::move(mono) : resample(mono, (int) rate, 16000);
            ok = true;
        } while (false);
    }
    MFShutdown();
    return ok;
}

bool is_riff_wave(const std::wstring & path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    char head[12] = {};
    DWORD got = 0;
    ReadFile(h, head, 12, &got, nullptr);
    CloseHandle(h);
    return got == 12 && std::memcmp(head, "RIFF", 4) == 0 && std::memcmp(head + 8, "WAVE", 4) == 0;
}

}  // namespace

bool decode_audio_file(const std::wstring & path, DecodedAudio & out, std::string & error,
                       const std::function<bool(double)> & progress) {
    out = DecodedAudio();
    if (!file_exists(path)) {
        error = "file not found: " + narrow(path);
        return false;
    }
    if (is_riff_wave(path)) {
        Pcm pcm;
        std::string e;
        if (read_wav(path, pcm, e)) {
            out.source_rate = pcm.sample_rate;
            out.source_channels = 1;
            out.samples = pcm.sample_rate == 16000 ? std::move(pcm.samples) : resample(pcm.samples, pcm.sample_rate, 16000);
            return true;
        }
        // A WAVE our reader does not take (ADPCM, a-law...): Media Foundation may.
        logf("decode: %s: %s; trying Media Foundation", narrow(path).c_str(), e.c_str());
    }
    return decode_mf(path, out, error, progress);
}

}  // namespace ldw
