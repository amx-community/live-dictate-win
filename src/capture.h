// Microphone capture: WASAPI shared mode on the chosen (or the default) capture device, its mix format downmixed to
// mono.
#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace ldw {

struct Microphone {
    std::wstring id;    // WASAPI endpoint id
    std::wstring name;  // its friendly name ("Microphone (Realtek Audio)")
};

// The active capture endpoints, and the name of the system default ("" when there is none).
std::vector<Microphone> list_microphones(std::wstring * default_name = nullptr);

class Capture {
public:
    ~Capture();
    // Opens endpoint `device_id` (empty: the system default; one that is missing or unplugged: the system default too,
    // the choice is kept for when it is back) and starts recording on a thread of its own.
    bool start(const std::wstring & device_id, std::string & error);
    // Stops and returns what was recorded, resampled to 16 kHz mono.
    std::vector<float> stop_16k();
    bool running() const { return running_; }
    std::string device_name() const;
    // The device went away while recording (unplugged): what was recorded until then is kept.
    bool device_lost() const { return lost_; }

private:
    void run();
    std::thread thread_;
    std::atomic<bool> running_{false};
    std::atomic<bool> stop_{false};
    std::mutex mutex_;
    std::vector<float> samples_;  // mono at rate_
    int rate_ = 0;
    std::string device_;
    std::string start_error_;
    std::wstring want_id_;
    std::atomic<bool> lost_{false};
    void * started_event_ = nullptr;
};

}  // namespace ldw
