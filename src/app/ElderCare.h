#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace xv {

using CarePoint = std::array<float, 2>;
using CareZone = std::array<CarePoint, 5>;

struct ElderCareConfig {
    bool enabled = false;
    CareZone bedZone{{{.37f,.48f}, {.55f,.40f}, {.79f,.67f}, {.66f,.92f}, {.37f,.60f}}};
    CareZone sitUpZone{{{.34f,.22f}, {.58f,.22f}, {.76f,.45f}, {.58f,.56f}, {.36f,.48f}}};
    CareZone toiletFloorZone{{{.25f,.66f}, {.46f,.66f}, {.61f,.94f}, {.55f,1.f}, {.25f,1.f}}};
    std::array<int, 3> threshold{10, 12, 10}; // percent changed: bed, headspace, floor
    int sitSeconds = 2;
    int floorSeconds = 1;
    bool scheduled = false;
    int startMinute = 1320;
    int endMinute = 420;
    bool sound = true;
    bool foreground = false;
    std::string wav;
};

enum class CareAlert { None, SitUp, ToiletOrOffBed };

class ElderCare {
public:
    // Called with fresh frames only. Returns a newly raised alert, if any.
    CareAlert sample(const ElderCareConfig& config, std::span<const uint8_t> pixels,
                     int width, int height, int64_t nowMs, int localMinute);
    void capture();
    void acknowledge();
    void snooze(int64_t nowMs, int minutes);
    static bool scheduledNow(const ElderCareConfig& config, int minute);

    CareAlert active() const { return active_; }
    const auto& occupancy() const { return occupancy_; }
    int64_t snoozedUntil() const { return snoozedUntil_; }
    bool adapting(int64_t now) const { return background_.empty() || now < settlingUntil_; }

private:
    int width_ = 0;
    int height_ = 0;
    float previousMean_ = 0;
    std::vector<float> background_, current_;
    std::vector<uint8_t> changed_;
    std::array<float, 3> occupancy_{};
    int64_t last_ = -1, settlingUntil_ = 0, snoozedUntil_ = 0;
    int64_t sitSince_ = -1, floorSince_ = -1;
    CareAlert active_ = CareAlert::None;
    CareAlert acknowledged_ = CareAlert::None;
};

} // namespace xv
