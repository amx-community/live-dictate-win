// Microphone capture: WASAPI shared mode on the default capture device, its mix format downmixed to mono.
#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace ldw {

class Capture {
public:
    ~Capture();
    // Opens the default capture endpoint and starts recording on a thread of its own.
    bool start(std::string & error);
    // Stops and returns what was recorded, resampled to 16 kHz mono.
    std::vector<float> stop_16k();
    bool running() const { return running_; }
    std::string device_name() const;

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
    void * started_event_ = nullptr;
};

}  // namespace ldw
