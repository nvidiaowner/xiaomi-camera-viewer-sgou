#include "app/ElderCare.h"

#include <algorithm>
#include <cmath>

namespace xv {
namespace {

bool inside(const CareZone& zone, float x, float y) {
    bool in = false;
    auto a = zone.back();
    for (const auto& b : zone) {
        if ((a[1] > y) != (b[1] > y) &&
            x < a[0] + (b[0] - a[0]) * (y - a[1]) / (b[1] - a[1])) {
            in = !in;
        }
        a = b;
    }
    return in;
}

// Compare signed Sobel components so disappearing and reversing edges count too.
float structure(const float* a, const float* b, int w) {
    auto d = [&](int i) { return a[i] - b[i]; };
    const float diagonal = d(w+1) - d(-w-1);
    const float opposite = d(w-1) - d(1-w);
    return std::abs(diagonal - opposite + 2 * (d(1) - d(-1))) +
           std::abs(diagonal + opposite + 2 * (d(w) - d(-w)));
}

bool held(bool occupied, int64_t& since, int seconds, int64_t now) {
    if (!occupied) {
        since = -1;
        return false;
    }
    if (since < 0) since = now;
    return now - since >= seconds * 1000;
}

} // namespace

bool ElderCare::scheduledNow(const ElderCareConfig& c, int minute) {
    if (!c.scheduled || c.startMinute == c.endMinute) return true;
    return c.startMinute < c.endMinute
        ? minute >= c.startMinute && minute < c.endMinute
        : minute >= c.startMinute || minute < c.endMinute;
}

void ElderCare::acknowledge() {
    acknowledged_ = std::max(acknowledged_, active_);
    active_ = CareAlert::None;
}

void ElderCare::snooze(int64_t nowMs, int minutes) {
    snoozedUntil_ = nowMs + minutes * 60000;
    active_ = acknowledged_ = CareAlert::None;
    sitSince_ = floorSince_ = -1;
}

void ElderCare::capture() {
    background_.clear();
    occupancy_ = {};
    sitSince_ = floorSince_ = -1;
    acknowledged_ = CareAlert::None;
}

CareAlert ElderCare::sample(const ElderCareConfig& c, std::span<const uint8_t> pixels,
                            int w, int h, int64_t now, int minute) {
    if (!c.enabled || w < 3 || h < 3 || pixels.size() != static_cast<size_t>(w) * h)
        return CareAlert::None;

    if (now - last_ > 1000) sitSince_ = floorSince_ = -1;
    last_ = now;
    double sum = 0, squares = 0;
    for (int p : pixels) {
        sum += p;
        squares += p * p;
    }
    const double count = static_cast<double>(pixels.size());
    const double mean = sum / count;
    const float gain = static_cast<float>(40 / std::sqrt(std::max(400., squares / count - mean * mean)));
    current_.resize(pixels.size());
    int widespread = 0;
    const bool resized = width_ != w || height_ != h || background_.empty();
    for (size_t i = 0; i < pixels.size(); ++i) {
        current_[i] = static_cast<float>(pixels[i] - mean) * gain;
        if (!resized && std::abs(current_[i] - background_[i]) > 20) ++widespread;
    }

    // IR can change reflectance across the scene even at the same mean brightness.
    const bool cut = std::abs(mean - previousMean_) > 28 || widespread > count * .55;
    previousMean_ = static_cast<float>(mean);
    if (resized || cut) {
        capture();
        width_ = w;
        height_ = h;
        settlingUntil_ = now + 2000;
        background_ = current_;
        return CareAlert::None;
    }
    if (now < settlingUntil_) {
        for (size_t i = 0; i < pixels.size(); ++i)
            background_[i] += .45f * (current_[i] - background_[i]);
        return CareAlert::None;
    }

    changed_.assign(pixels.size(), 0);
    for (int y = 1; y < h-1; ++y) {
        for (int x = 1; x < w-1; ++x) {
            const int i = y*w+x;
            const float delta = std::abs(current_[i] - background_[i]);
            changed_[i] = delta > 23 || structure(&current_[i], &background_[i], w) > 72;
        }
    }

    const CareZone* zones[] = {&c.bedZone, &c.sitUpZone, &c.toiletFloorZone};
    int area[3]{}, hits[3]{};
    for (int y = 1; y < h-1; ++y) {
        for (int x = 1; x < w-1; ++x) {
            const int i = y*w+x;
            int votes = 0;
            for (int row : {i-w, i, i+w})
                votes += changed_[row-1] + changed_[row] + changed_[row+1];
            for (int z = 0; z < 3; ++z) {
                if (inside(*zones[z], (x+.5f)/w, (y+.5f)/h)) {
                    ++area[z];
                    if (votes >= 5) ++hits[z];
                }
            }
        }
    }
    bool occupied[3]{};
    for (int z = 0; z < 3; ++z) {
        occupancy_[z] = 100.f * hits[z] / std::max(1, area[z]);
        occupied[z] = occupancy_[z] >= c.threshold[z];
    }
    // Bedding motion alone freezes learning but is not a posture alarm.
    if (!occupied[0] && !occupied[1] && !occupied[2] && active_ == CareAlert::None) {
        for (size_t i = 0; i < pixels.size(); ++i)
            background_[i] += .01f * (current_[i] - background_[i]);
    }

    if (!occupied[1] && !occupied[2]) acknowledged_ = CareAlert::None;
    if (!occupied[2] && acknowledged_ == CareAlert::ToiletOrOffBed && occupied[1])
        acknowledged_ = CareAlert::SitUp;
    if (now < snoozedUntil_ || !scheduledNow(c, minute)) {
        sitSince_ = floorSince_ = -1;
        return CareAlert::None;
    }
    const bool sit = held(occupied[1], sitSince_, c.sitSeconds, now);
    const bool floor = held(occupied[2], floorSince_, c.floorSeconds, now);
    const auto event = floor ? CareAlert::ToiletOrOffBed : sit ? CareAlert::SitUp : CareAlert::None;
    if (event <= std::max(active_, acknowledged_)) return CareAlert::None;
    active_ = event;
    return event;
}

} // namespace xv
