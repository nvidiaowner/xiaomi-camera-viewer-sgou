#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace xv {

using CarePoint = std::array<float, 2>;
using CareZone = std::array<CarePoint, 5>;
bool inCareZone(const CareZone& zone, float x, float y);
inline bool inChair(float x, float y) { return x > .68f && y > .68f; }
inline bool inDoorwayGlare(float x, float y) { return x < .28f || (x < .34f && y > .70f); }

struct ElderCareConfig {
    bool enabled = false;
    CareZone bedZone{{{.40f,.46f}, {.58f,.41f}, {.79f,.64f}, {.67f,.84f}, {.45f,.62f}}};
    CareZone sitUpZone{{{.41f,.52f}, {.56f,.47f}, {.65f,.74f}, {.57f,.96f}, {.42f,.85f}}};
    CareZone toiletFloorZone{{{.32f,.54f}, {.48f,.54f}, {.59f,.98f}, {.41f,1.f}, {.34f,.98f}}};
    std::array<int, 3> threshold{12, 16, 14};
    int sitSeconds = 4;
    int floorSeconds = 3;
    bool autoClearOnReturn = true;
    int returnClearSeconds = 3;
    int autoStopSeconds = 20;
    bool autoAlign = true;
    bool useOnnx = true;
    bool suppressCaregiver = true;
    bool showPose = false;
    bool scheduled = false;
    int startMinute = 1320;
    int endMinute = 420;
    bool sound = true;
    bool foreground = false;
    std::string wav;
    bool webhookEnabled = false;
    std::string webhookUrl;
    std::string webhookSchedules; // Comma-separated "HH:MM-HH:MM" windows; empty = all day
    bool webhookWakeTv = true;
    int webhookVolume = 22;
};

enum class CareAlert { None, SitUp, ToiletOrOffBed };
enum class CarePose { Unknown, LyingInBed, SitUp, ToiletOrOffBed };

struct CareEvidence {
    int personCount = -1; // -1 means unavailable, not an empty room
    CarePose pose = CarePose::Unknown;
    int64_t sequence = 0; // increments on each fresh ONNX inference result
};

class ElderCare {
public:
    CareAlert sample(const ElderCareConfig& config, std::span<const uint8_t> pixels,
                     int width, int height, int64_t nowMs, int localMinute) {
        return sample(config, pixels, {}, width, height, nowMs, localMinute, {});
    }
    CareAlert sample(const ElderCareConfig& config, std::span<const uint8_t> luma,
                     std::span<const uint8_t> bgra, int width, int height,
                     int64_t nowMs, int localMinute, CareEvidence evidence = {});
    void capture();
    bool saveBaseline(const std::filesystem::path& path) const;
    bool loadBaseline(const std::filesystem::path& path);
    void requestAlignment() { alignPending_ = true; }
    CarePoint offset() const;
    void acknowledge();
    void snooze(int64_t nowMs, int minutes);
    static bool scheduledNow(const ElderCareConfig& config, int minute);
    static bool inScheduleWindows(std::string_view windows, int minute);
    static std::vector<std::pair<int, int>> parseScheduleWindows(std::string_view windows);
    static std::string formatScheduleWindows(const std::vector<std::pair<int, int>>& windows);

    CareAlert active() const { return active_; }
    const auto& occupancy() const { return occupancy_; }
    int64_t snoozedUntil() const { return snoozedUntil_; }
    bool adapting(int64_t now) const {
        return reference_.empty() || (cuts_ > 0 && cuts_ < 3) || now < settlingUntil_;
    }
    bool accepted() const { return accepted_; }
    bool returned() const { return returned_; }
    bool autoStopped() const { return autoStopped_; }
    bool caregiverPresent(int64_t now) const { return now < caregiverUntil_; }

private:
    struct Pixel { float y, cb, cr; };
    struct Zone {
        std::vector<Pixel> background;
        bool occupied = false;
        int drops = 0;
        int confirmations = 0;
        int64_t since = -1;
        int64_t lastPresent = -1;
        int64_t lastSequence = 0;
        bool held(bool present, int seconds, int64_t now, int64_t evidenceSequence, int minConfirmations);
    };
    void align();
    void resetBackground();
    void resetTimers();
    void measure(const ElderCareConfig& config, bool freeze, bool onnxCalmAdapt);
    CareAlert decide(const ElderCareConfig& config, CareEvidence evidence, int64_t now, int minute);

    int width_ = 0, height_ = 0;
    int dx_ = 0, dy_ = 0;
    bool alignPending_ = false, accepted_ = false, returned_ = false, autoStopped_ = false;
    float mean_ = 0, referenceMean_ = 0;
    int cuts_ = 0;
    std::vector<Pixel> reference_, current_;
    std::array<Zone, 3> zones_;
    std::array<float, 3> occupancy_{};
    int64_t last_ = -1, settlingUntil_ = 0, snoozedUntil_ = 0, calmSince_ = -1, caregiverUntil_ = 0,
            onnxEmptySince_ = -1, alertStarted_ = -1, cooldownUntil_ = 0;
    CareAlert active_ = CareAlert::None;
    CareAlert acknowledged_ = CareAlert::None;
    CareAlert cooldownAlert_ = CareAlert::None;
};

} // namespace xv
