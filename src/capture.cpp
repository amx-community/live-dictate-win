#include "capture.h"

#include "audio.h"
#include "util.h"

#include <windows.h>
#include <audioclient.h>
#include <initguid.h>
#include <propkeydef.h>
#include <functiondiscoverykeys_devpkey.h>
#include <mmdeviceapi.h>
#include <mmreg.h>

#include <cstring>

namespace ldw {

namespace {

template <class T> struct ComPtr {
    T * p = nullptr;
    ~ComPtr() {
        if (p) p->Release();
    }
    T ** operator&() { return &p; }
    T * operator->() { return p; }
};

const GUID kSubtypeFloat = {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
const GUID kSubtypePcm = {0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};

std::wstring friendly_name(IMMDevice * device) {
    std::wstring name;
    ComPtr<IPropertyStore> props;
    if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &props))) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &v)) && v.vt == VT_LPWSTR) name = v.pwszVal;
        PropVariantClear(&v);
    }
    return name;
}

}  // namespace

Capture::~Capture() {
    if (running_) stop_16k();
}

std::string Capture::device_name() const {
    return device_;
}

std::vector<Microphone> list_microphones(std::wstring * default_name) {
    std::vector<Microphone> out;
    if (default_name) default_name->clear();
    HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    {
        ComPtr<IMMDeviceEnumerator> enumerator;
        ComPtr<IMMDeviceCollection> devices;
        if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                       (void **) &enumerator)) &&
            SUCCEEDED(enumerator->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &devices))) {
            UINT n = 0;
            devices->GetCount(&n);
            for (UINT i = 0; i < n; ++i) {
                ComPtr<IMMDevice> d;
                if (FAILED(devices->Item(i, &d))) continue;
                Microphone m;
                LPWSTR id = nullptr;
                if (SUCCEEDED(d->GetId(&id))) {
                    m.id = id;
                    CoTaskMemFree(id);
                }
                m.name = friendly_name(d.p);
                out.push_back(m);
            }
            if (default_name) {
                ComPtr<IMMDevice> d;
                if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eCapture, eConsole, &d))) *default_name = friendly_name(d.p);
            }
        }
    }
    if (SUCCEEDED(init)) CoUninitialize();
    return out;
}

bool Capture::start(const std::wstring & device_id, std::string & error) {
    if (running_) return true;
    want_id_ = device_id;
    lost_ = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        samples_.clear();
        samples_.reserve(16000 * 60);
    }
    stop_ = false;
    start_error_.clear();
    HANDLE started = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    started_event_ = started;
    running_ = true;
    thread_ = std::thread([this] { run(); });
    WaitForSingleObject(started, 5000);
    CloseHandle(started);
    started_event_ = nullptr;
    if (!start_error_.empty()) {
        error = start_error_;
        if (thread_.joinable()) thread_.join();
        running_ = false;
        return false;
    }
    return true;
}

std::vector<float> Capture::stop_16k() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
    running_ = false;
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<float> out = resample(samples_, rate_ > 0 ? rate_ : 16000, 16000);
    samples_.clear();
    return out;
}

void Capture::run() {
    auto fail = [this](const std::string & what, HRESULT hr) {
        start_error_ = format("%s failed (0x%08lx)", what.c_str(), (unsigned long) hr);
        if (started_event_) SetEvent((HANDLE) started_event_);
    };
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool com = SUCCEEDED(hr);
    {
        ComPtr<IMMDeviceEnumerator> enumerator;
        ComPtr<IMMDevice> device;
        ComPtr<IAudioClient> client;
        ComPtr<IAudioCaptureClient> capture;
        WAVEFORMATEX * mix = nullptr;
        HANDLE ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        do {
            hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                  (void **) &enumerator);
            if (FAILED(hr)) { fail("MMDeviceEnumerator", hr); break; }
            if (!want_id_.empty()) {
                DWORD state = 0;
                if (FAILED(enumerator->GetDevice(want_id_.c_str(), &device)) || FAILED(device->GetState(&state)) ||
                    state != DEVICE_STATE_ACTIVE) {
                    if (device.p) {
                        device.p->Release();
                        device.p = nullptr;
                    }
                    logf("capture: the chosen microphone is not connected; using the system default");
                }
            }
            if (!device.p) {
                hr = enumerator->GetDefaultAudioEndpoint(eCapture, eConsole, &device);
                if (FAILED(hr)) { fail("no microphone: GetDefaultAudioEndpoint", hr); break; }
            }
            device_ = narrow(friendly_name(device.p));
            hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void **) &client);
            if (FAILED(hr)) { fail("IAudioClient", hr); break; }
            hr = client->GetMixFormat(&mix);
            if (FAILED(hr)) { fail("GetMixFormat", hr); break; }
            // 100 ms buffer, event driven.
            hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 1000000, 0, mix, nullptr);
            if (FAILED(hr)) {
                fail(hr == E_ACCESSDENIED ? "microphone access denied (Settings > Privacy > Microphone): Initialize"
                                          : "IAudioClient::Initialize", hr);
                break;
            }
            client->SetEventHandle(ready);
            hr = client->GetService(__uuidof(IAudioCaptureClient), (void **) &capture);
            if (FAILED(hr)) { fail("IAudioCaptureClient", hr); break; }

            bool is_float = mix->wFormatTag == WAVE_FORMAT_IEEE_FLOAT;
            bool is_pcm = mix->wFormatTag == WAVE_FORMAT_PCM;
            if (mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE) {
                auto * ext = (WAVEFORMATEXTENSIBLE *) mix;
                is_float = IsEqualGUID(ext->SubFormat, kSubtypeFloat) != 0;
                is_pcm = IsEqualGUID(ext->SubFormat, kSubtypePcm) != 0;
            }
            const int channels = mix->nChannels;
            const int bits = mix->wBitsPerSample;
            if (!(is_float && bits == 32) && !(is_pcm && (bits == 16 || bits == 24 || bits == 32))) {
                fail(format("unsupported mix format (tag %u, %d bits)", mix->wFormatTag, bits), E_FAIL);
                break;
            }
            rate_ = (int) mix->nSamplesPerSec;
            hr = client->Start();
            if (FAILED(hr)) { fail("IAudioClient::Start", hr); break; }
            logf("capture: %s, %d Hz, %d ch, %s%d", device_.c_str(), rate_, channels, is_float ? "float" : "pcm", bits);
            SetEvent((HANDLE) started_event_);

            const int bytes = bits / 8;
            std::vector<float> chunk;
            while (!stop_) {
                WaitForSingleObject(ready, 50);
                for (;;) {
                    BYTE * data = nullptr;
                    UINT32 frames = 0;
                    DWORD flags = 0;
                    hr = capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
                    if (hr == AUDCLNT_E_DEVICE_INVALIDATED) {
                        // Unplugged while recording: keep what we have and stop.
                        logf("capture: %s went away while recording", device_.c_str());
                        lost_ = true;
                        stop_ = true;
                        break;
                    }
                    if (hr != S_OK) break;
                    chunk.assign(frames, 0.0f);
                    if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT)) {
                        for (UINT32 f = 0; f < frames; ++f) {
                            float sum = 0;
                            for (int c = 0; c < channels; ++c) {
                                const BYTE * p = data + ((size_t) f * channels + c) * bytes;
                                float v;
                                if (is_float) {
                                    std::memcpy(&v, p, 4);
                                } else if (bits == 16) {
                                    int16_t x;
                                    std::memcpy(&x, p, 2);
                                    v = x / 32768.0f;
                                } else if (bits == 24) {
                                    int32_t x = (int32_t) ((p[0] << 8) | (p[1] << 16) | ((uint32_t) p[2] << 24)) >> 8;
                                    v = x / 8388608.0f;
                                } else {
                                    int32_t x;
                                    std::memcpy(&x, p, 4);
                                    v = x / 2147483648.0f;
                                }
                                sum += v;
                            }
                            chunk[f] = sum / channels;
                        }
                    }
                    capture->ReleaseBuffer(frames);
                    std::lock_guard<std::mutex> lock(mutex_);
                    samples_.insert(samples_.end(), chunk.begin(), chunk.end());
                }
            }
            client->Stop();
        } while (false);
        if (mix) CoTaskMemFree(mix);
        CloseHandle(ready);
    }
    if (com) CoUninitialize();
}

}  // namespace ldw
