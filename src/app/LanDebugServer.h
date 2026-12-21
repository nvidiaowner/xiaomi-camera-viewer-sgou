#pragma once

#include "app/ElderCareOnnx.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <thread>

namespace xv {

struct LanFrame {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> bgra;
};

// Only these fields cross the thread boundary. No account, bridge responses,
// stream URLs, error messages or recording paths are part of diagnostics.
struct LanCamera {
    std::string name, streamState, codec;
    int width = 0, height = 0;
    uint64_t framesDecoded = 0, dropped = 0, bytesReceived = 0;
    ElderCareConfig config;
    CareAlert activeAlert = CareAlert::None;
    bool caregiverPresent = false, adapting = false, onnxFailed = false;
    bool baselineSaved = false, baselineError = false;
    int64_t snoozeRemainingMs = 0, sampleAgeMs = -1, poseAgeMs = -1;
    CarePoint ptzOffset{};
    std::array<float, 3> occupancy{};
    CareEvidence evidence;
    std::vector<CarePerson> people;
    std::vector<std::pair<std::string, CareAlert>> history;
    std::shared_ptr<const LanFrame> frame;
};

class LanDebugServer {
public:
    struct Status {
        int port = 0;
        int error = 0;
        std::vector<std::string> urls;
    };

    ~LanDebugServer();
    // A zero port stops listening and disconnects all clients.
    void configure(int port);
    Status status() const;
    void publish(std::vector<LanCamera> cameras);

private:
    void run(std::stop_token stop);

    std::atomic<int> requested_{0};
    std::atomic<std::shared_ptr<const std::vector<LanCamera>>> cameras_;
    mutable std::mutex mutex_;
    Status status_;
    std::jthread worker_;
};

} // namespace xv
