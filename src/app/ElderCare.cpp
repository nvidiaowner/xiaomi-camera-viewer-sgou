#include "app/ElderCare.h"

#include <algorithm>
#include <cmath>
#include <fstream>

namespace xv {

bool inCareZone(const CareZone& zone, float x, float y) {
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

bool ElderCare::scheduledNow(const ElderCareConfig& c, int minute) {
    if (!c.scheduled || c.startMinute == c.endMinute) return true;
    return c.startMinute < c.endMinute
        ? minute >= c.startMinute && minute < c.endMinute
        : minute >= c.startMinute || minute < c.endMinute;
}

std::vector<std::pair<int, int>> ElderCare::parseScheduleWindows(std::string_view windows) {
    auto parseClock = [](std::string_view text, int& out) -> bool {
        while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
        while (!text.empty() && text.back() == ' ') text.remove_suffix(1);
        const auto colon = text.find(':');
        if (colon == std::string_view::npos || colon == 0 || colon + 1 >= text.size()) return false;
        auto parseDigits = [](std::string_view part, int& value) -> bool {
            if (part.empty() || part.size() > 2) return false;
            value = 0;
            for (char ch : part) {
                if (ch < '0' || ch > '9') return false;
                value = value * 10 + (ch - '0');
            }
            return true;
        };
        int h = 0, m = 0;
        if (!parseDigits(text.substr(0, colon), h) || !parseDigits(text.substr(colon + 1), m))
            return false;
        if (h == 24 && m == 0) {
            out = 1440;
            return true;
        }
        if (h < 0 || h > 23 || m < 0 || m > 59) return false;
        out = h * 60 + m;
        return true;
    };

    std::vector<std::pair<int, int>> result;
    size_t pos = 0;
    while (pos < windows.size()) {
        auto end = windows.find_first_of(",;\n", pos);
        if (end == std::string_view::npos) end = windows.size();
        auto token = windows.substr(pos, end - pos);
        pos = end + 1;
        while (!token.empty() && (token.front() == ' ' || token.front() == '\t' || token.front() == '\r'))
            token.remove_prefix(1);
        while (!token.empty() && (token.back() == ' ' || token.back() == '\t' || token.back() == '\r'))
            token.remove_suffix(1);
        if (token.empty()) continue;
        const auto dash = token.find('-');
        if (dash == std::string_view::npos) continue;
        int start = 0, finish = 0;
        if (!parseClock(token.substr(0, dash), start) || !parseClock(token.substr(dash + 1), finish))
            continue;
        result.emplace_back(start, finish);
    }
    return result;
}

std::string ElderCare::formatScheduleWindows(const std::vector<std::pair<int, int>>& windows) {
    auto fmt = [](int minute) {
        minute = std::clamp(minute, 0, 1439);
        const int h = minute / 60, m = minute % 60;
        char buf[8];
        buf[0] = static_cast<char>('0' + h / 10);
        buf[1] = static_cast<char>('0' + h % 10);
        buf[2] = ':';
        buf[3] = static_cast<char>('0' + m / 10);
        buf[4] = static_cast<char>('0' + m % 10);
        buf[5] = '\0';
        return std::string(buf);
    };
    std::string out;
    for (size_t i = 0; i < windows.size(); ++i) {
        if (i > 0) out += ',';
        out += fmt(windows[i].first);
        out += '-';
        out += fmt(windows[i].second);
    }
    return out;
}

bool ElderCare::inScheduleWindows(std::string_view windows, int minute) {
    const auto parsed = parseScheduleWindows(windows);
    if (parsed.empty()) return true;
    for (const auto& [start, finish] : parsed) {
        if (start == finish) return true;
        if (start < finish) {
            if (minute >= start && minute < finish) return true;
        } else {
            if (minute >= start || minute < finish) return true;
        }
    }
    return false;
}

bool ElderCare::Zone::held(bool present, int seconds, int64_t now, int64_t evidenceSequence,
                           int minConfirmations) {
    if (!present) {
        if (since >= 0) {
            ++drops;
            // In ONNX mode inference updates every ~500ms, so tolerate one missed ONNX frame (<= 900ms)
            // without resetting a multi-second hold; in V2 pixel mode keep the strict 2-sample tolerance.
            const bool expired = evidenceSequence > 0
                ? (lastPresent >= 0 && now - lastPresent > 900)
                : (drops > 2);
            if (expired) {
                since = -1;
                lastPresent = -1;
                confirmations = 0;
                lastSequence = 0;
            }
        }
        return false;
    }
    drops = 0;
    lastPresent = now;
    if (since < 0) {
        since = now;
        confirmations = 0;
        lastSequence = 0;
    }
    if (evidenceSequence > 0 && evidenceSequence != lastSequence) {
        lastSequence = evidenceSequence;
        ++confirmations;
    }
    const bool confirmed = evidenceSequence <= 0 || confirmations >= minConfirmations;
    return confirmed && now - since >= seconds * 1000;
}

void ElderCare::resetTimers() {
    for (auto& zone : zones_) {
        zone.since = -1;
        zone.lastPresent = -1;
        zone.drops = 0;
        zone.confirmations = 0;
        zone.lastSequence = 0;
    }
    calmSince_ = -1;
    onnxEmptySince_ = -1;
}

void ElderCare::acknowledge() {
    acknowledged_ = std::max(acknowledged_, active_);
    active_ = CareAlert::None;
    alertStarted_ = -1;
}

void ElderCare::snooze(int64_t nowMs, int minutes) {
    snoozedUntil_ = nowMs + minutes * 60000;
    caregiverUntil_ = 0;
    cooldownUntil_ = 0;
    alertStarted_ = -1;
    active_ = acknowledged_ = cooldownAlert_ = CareAlert::None;
    resetTimers();
}

CarePoint ElderCare::offset() const {
    if (!width_) return {};
    return {static_cast<float>(dx_) / width_, static_cast<float>(dy_) / height_};
}

void ElderCare::resetBackground() {
    for (auto& zone : zones_) {
        zone.background = reference_;
        zone.occupied = false;
    }
    resetTimers();
    cuts_ = 0;
    occupancy_ = {};
}

void ElderCare::capture() {
    if (!accepted_ || active_ != CareAlert::None) return;
    reference_ = current_;
    referenceMean_ = mean_;
    dx_ = dy_ = 0;
    alignPending_ = false;
    settlingUntil_ = 0;
    caregiverUntil_ = 0;
    cooldownUntil_ = 0;
    alertStarted_ = -1;
    acknowledged_ = cooldownAlert_ = CareAlert::None;
    resetBackground();
}

namespace {
struct BaselineHeader {
    uint32_t version;
    int width, height;
    float mean;
};
}

bool ElderCare::saveBaseline(const std::filesystem::path& path) const {
    if (reference_.empty()) return false;
    std::ofstream out(path, std::ios::binary);
    const BaselineHeader header{2, width_, height_, referenceMean_};
    out.write(reinterpret_cast<const char*>(&header), sizeof(header));
    out.write(reinterpret_cast<const char*>(reference_.data()), reference_.size() * sizeof(Pixel));
    out.close();
    return out.good();
}

bool ElderCare::loadBaseline(const std::filesystem::path& path) {
    if (active_ != CareAlert::None) return false;
    std::ifstream in(path, std::ios::binary);
    BaselineHeader header{};
    if (!in.read(reinterpret_cast<char*>(&header), sizeof(header)) || header.version != 2 ||
        header.width < 3 || header.width > 4096 || header.height < 3 || header.height > 4096 ||
        !(header.mean >= 0 && header.mean <= 255)) return false;
    std::vector<Pixel> data(header.width * header.height);
    if (!in.read(reinterpret_cast<char*>(data.data()), data.size() * sizeof(Pixel))) return false;
    for (auto p : data)
        if (!std::isfinite(p.y) || !std::isfinite(p.cb) || !std::isfinite(p.cr)) return false;
    width_ = header.width;
    height_ = header.height;
    referenceMean_ = header.mean;
    reference_ = std::move(data);
    dx_ = dy_ = 0;
    alignPending_ = true;
    accepted_ = false;
    settlingUntil_ = 0;
    resetBackground();
    return true;
}

// Correlate signed gradients on the static upper wall. Use a fixed support
// for all candidates so moving an edge out of view cannot improve its score.
void ElderCare::align() {
    const int w = width_, h = height_;
    const int rx = std::min(w / 10, static_cast<int>(std::round(w * .075)));
    const int ry = std::min(h / 10, static_cast<int>(std::round(h * .089)));
    float best = .45f;
    int distance = 0;
    for (int dy = -ry; dy <= ry; ++dy) {
        for (int dx = -rx; dx <= rx; ++dx) {
            float dot = 0, a = 0, b = 0;
            for (int y = std::max(ry + 1, h / 10); y < h * 38 / 100; y += 2) {
                for (int x = w * 28 / 100; x < std::min(w - rx - 1, w * 92 / 100); x += 2) {
                    const int i = y*w + x, j = i + dy*w + dx;
                    for (int d : {1, w}) {
                        const float u = reference_[i+d].y - reference_[i-d].y;
                        const float v = current_[j+d].y - current_[j-d].y;
                        dot += u*v;
                        a += u*u;
                        b += v*v;
                    }
                }
            }
            if (a == 0 || b == 0) continue;
            const float score = dot / std::sqrt(a*b);
            const int dist = dx*dx + dy*dy;
            if (score > best + .0001f || (std::abs(score - best) < .0001f && dist < distance)) {
                best = score;
                distance = dist;
                dx_ = dx;
                dy_ = dy;
            }
        }
    }
}

void ElderCare::measure(const ElderCareConfig& c, bool freeze, bool onnxCalmAdapt) {
    const int w = width_, h = height_, shift = dy_*w + dx_;
    const CareZone* polygons[] = {&c.bedZone, &c.sitUpZone, &c.toiletFloorZone};
    std::vector<uint8_t> changed(current_.size());
    std::vector<int> members;
    for (int z = 0; z < 3; ++z) {
        auto& zone = zones_[z];
        auto& base = zone.background;
        members.clear();
        std::fill(changed.begin(), changed.end(), 0);
        for (int y = std::max(1, 1-dy_); y < std::min(h-1, h-1-dy_); ++y) {
            for (int x = std::max(1, 1-dx_); x < std::min(w-1, w-1-dx_); ++x) {
                const float u = (x+.5f)/w, v = (y+.5f)/h;
                if (inChair(u,v) || inDoorwayGlare(u,v)) continue;
                const int i = y*w+x;
                const auto& p = current_[i+shift];
                auto delta = [&](int d) { return current_[i+shift+d].y - base[i+d].y; };
                const float a = delta(w+1) - delta(-w-1);
                const float b = delta(w-1) - delta(1-w);
                const float sobel = std::abs(a-b + 2*(delta(1)-delta(-1))) +
                                    std::abs(a+b + 2*(delta(w)-delta(-w)));
                const float cb = p.cb - base[i].cb, cr = p.cr - base[i].cr;
                changed[i] = std::abs(delta(0)) > 23 || cb*cb + cr*cr > 18*18 || sobel > 82;
                if (!inCareZone(*polygons[z], u, v)) continue;
                // A dangling leg in the overlap alone is not a trip to the commode.
                if (z == 2 && inCareZone(c.sitUpZone, u, v)) continue;
                members.push_back(i);
            }
        }
        int hits = 0;
        for (int i : members) {
            int votes = 0;
            for (int row : {i-w, i, i+w})
                votes += changed[row-1] + changed[row] + changed[row+1];
            if (votes >= 5) ++hits;
        }
        occupancy_[z] = members.empty() ? 0.f : 100.f * hits / static_cast<float>(members.size());
        zone.occupied = occupancy_[z] >= c.threshold[z] * (zone.occupied ? .7f : 1.f);
        if (freeze || active_ != CareAlert::None || (zone.occupied && !onnxCalmAdapt)) continue;
        // Separate layers keep motion on the bed from freezing either adjacent zone.
        // When ONNX continuously confirms no person is present, let static scene changes
        // (moved floor mats, pulled quilts, dimmed or switched lights) self-heal promptly.
        const float alpha = (zone.occupied && onnxCalmAdapt) ? .06f : .01f;
        for (int i : members) {
            const auto& p = current_[i+shift];
            base[i].y += alpha * (p.y - base[i].y);
            base[i].cb += alpha * (p.cb - base[i].cb);
            base[i].cr += alpha * (p.cr - base[i].cr);
        }
    }
}

CareAlert ElderCare::decide(const ElderCareConfig& c, CareEvidence evidence, int64_t now, int minute) {
    bool sit = zones_[1].occupied, floor = zones_[2].occupied;
    if (c.useOnnx && c.suppressCaregiver && evidence.personCount >= 2) {
        caregiverUntil_ = now + 25000;
    }
    const bool caregiver = c.useOnnx && c.suppressCaregiver && now < caregiverUntil_;
    if (caregiver) {
        if (active_ != CareAlert::None) {
            active_ = CareAlert::None;
            alertStarted_ = -1;
            returned_ = true;
        }
        acknowledged_ = CareAlert::None;
        cooldownUntil_ = 0;
        zones_[1].since = zones_[2].since = -1;
        zones_[1].confirmations = zones_[2].confirmations = 0;
        zones_[1].lastSequence = zones_[2].lastSequence = 0;
        calmSince_ = -1;
        return CareAlert::None;
    }
    const bool onnxActive = c.useOnnx && evidence.personCount >= 0;
    const bool suppressed = onnxActive && evidence.personCount == 0;
    if (onnxActive) {
        // When ONNX is healthy, trust its person/pose verdict instead of falling back
        // to stale pixel-diff occupancy (which can stick high after lighting changes).
        sit = evidence.pose == CarePose::SitUp;
        floor = evidence.pose == CarePose::ToiletOrOffBed;
    } else if (evidence.pose != CarePose::Unknown) {
        sit = evidence.pose == CarePose::SitUp;
        floor = evidence.pose == CarePose::ToiletOrOffBed;
    }
    if (!sit && !floor) {
        if (calmSince_ < 0) calmSince_ = now;
        if (now - calmSince_ >= c.returnClearSeconds * 1000) {
            returned_ = c.autoClearOnReturn &&
                        (active_ != CareAlert::None || acknowledged_ != CareAlert::None);
            if (c.autoClearOnReturn) {
                active_ = CareAlert::None;
                alertStarted_ = -1;
            }
            acknowledged_ = CareAlert::None;
            if (evidence.pose == CarePose::LyingInBed || !onnxActive) {
                cooldownUntil_ = 0;
                cooldownAlert_ = CareAlert::None;
            }
        }
    } else {
        calmSince_ = -1;
    }
    if (active_ != CareAlert::None && c.autoStopSeconds > 0 && alertStarted_ >= 0 &&
        now - alertStarted_ >= c.autoStopSeconds * 1000) {
        acknowledged_ = std::max(acknowledged_, active_);
        cooldownAlert_ = std::max(cooldownAlert_, active_);
        active_ = CareAlert::None;
        alertStarted_ = -1;
        cooldownUntil_ = now + 60000;
        autoStopped_ = true;
        zones_[1].since = zones_[2].since = -1;
        zones_[1].confirmations = zones_[2].confirmations = 0;
        zones_[1].lastSequence = zones_[2].lastSequence = 0;
        return CareAlert::None;
    }
    if (suppressed || now < snoozedUntil_ || !scheduledNow(c, minute)) {
        if (now < snoozedUntil_ || !scheduledNow(c, minute)) {
            zones_[1].since = zones_[2].since = -1;
            zones_[1].lastPresent = zones_[2].lastPresent = -1;
            zones_[1].confirmations = zones_[2].confirmations = 0;
            zones_[1].lastSequence = zones_[2].lastSequence = 0;
        } else {
            // Let a single brief missed ONNX frame decay via Zone::held's tolerance window
            // rather than immediately zeroing an active multi-second hold.
            const int64_t seq = onnxActive ? evidence.sequence : 0;
            zones_[1].held(false, c.sitSeconds, now, seq, 2);
            zones_[2].held(false, c.floorSeconds, now, seq, 2);
        }
        return CareAlert::None;
    }
    const int64_t seq = onnxActive ? evidence.sequence : 0;
    const bool sitting = zones_[1].held(sit, c.sitSeconds, now, seq, 2);
    const bool offBed = zones_[2].held(floor, c.floorSeconds, now, seq, 2);
    const auto event = offBed ? CareAlert::ToiletOrOffBed : sitting ? CareAlert::SitUp : CareAlert::None;
    if (event <= std::max(active_, acknowledged_)) return CareAlert::None;
    if (now < cooldownUntil_ && event <= cooldownAlert_) return CareAlert::None;
    active_ = event;
    alertStarted_ = now;
    return event;
}

CareAlert ElderCare::sample(const ElderCareConfig& c, std::span<const uint8_t> luma,
                            std::span<const uint8_t> bgra, int w, int h, int64_t now, int minute,
                            CareEvidence evidence) {
    accepted_ = returned_ = autoStopped_ = false;
    if (!c.enabled || w < 3 || h < 3 || luma.size() != static_cast<size_t>(w)*h ||
        (!bgra.empty() && bgra.size() != luma.size()*4)) return CareAlert::None;

    double sum = 0, squares = 0, blue = 0, red = 0;
    int count = 0;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const float u = (x+.5f)/w, v = (y+.5f)/h;
            if (inChair(u, v) || inDoorwayGlare(u, v)) continue;
            const int i = y*w+x, p = luma[i];
            sum += p;
            squares += p*p;
            if (!bgra.empty()) {
                blue += bgra[4*i] - p;
                red += bgra[4*i+2] - p;
            }
            ++count;
        }
    }
    const double mean = sum / count;
    const double variance = squares / count - mean*mean;
    if (variance < 144) return CareAlert::None;
    if (!c.useOnnx) evidence = {};

    accepted_ = true;
    const bool gap = last_ >= 0 && now - last_ > 2500;
    if (gap) {
        resetTimers();
        cuts_ = 0;
        alignPending_ = true;
    }
    last_ = now;
    mean_ = static_cast<float>(mean);
    const float gain = static_cast<float>(40 / std::sqrt(variance));
    current_.resize(luma.size());
    for (size_t i = 0; i < luma.size(); ++i) {
        auto& p = current_[i];
        p.y = (luma[i] - mean_) * gain;
        p.cb = bgra.empty() ? 0 : .564f * (bgra[4*i] - luma[i] - static_cast<float>(blue/count));
        p.cr = bgra.empty() ? 0 : .713f * (bgra[4*i+2] - luma[i] - static_cast<float>(red/count));
    }
    if (reference_.empty()) {
        width_ = w;
        height_ = h;
        capture();
        settlingUntil_ = now + 2000;
    } else if (width_ != w || height_ != h) {
        // Stream quality changes must not turn a person on the floor into the baseline.
        std::vector<Pixel> scaled(luma.size());
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                scaled[y*w+x] = reference_[(y*height_/h)*width_ + x*width_/w];
        reference_ = std::move(scaled);
        width_ = w;
        height_ = h;
        dx_ = dy_ = 0;
        resetBackground();
        alignPending_ = true;
    }
    if (!c.autoAlign) dx_ = dy_ = 0;
    if (alignPending_ && c.autoAlign) align();
    alignPending_ = false;

    int widespread = 0;
    for (int y = std::max(0,-dy_); y < std::min(h,h-dy_); ++y) {
        for (int x = std::max(0,-dx_); x < std::min(w,w-dx_); ++x) {
            const auto& cur = current_[(y+dy_)*w+x+dx_];
            const auto& ref = reference_[y*w+x];
            const float cb = cur.cb - ref.cb, cr = cur.cr - ref.cr;
            if (std::abs(cur.y - ref.y) > 23 || cb*cb + cr*cr > 18*18) ++widespread;
        }
    }
    const bool global = widespread > luma.size() * .55;
    const bool lightingShift = std::abs(mean_ - referenceMean_) > 24;
    if (global || lightingShift) {
        cuts_ = std::min(3, cuts_ + 1);
        if (cuts_ < 3) return CareAlert::None;
        if (active_ == CareAlert::None) {
            referenceMean_ = mean_;
            cuts_ = 0;
            // Re-baseline both luma and chroma when room lights switch (e.g. warm lamp to daylight).
            if (global || (!bgra.empty() && lightingShift)) {
                for (int y = 0; y < h; ++y)
                    for (int x = 0; x < w; ++x)
                        reference_[y*w+x] = current_[std::clamp(y+dy_,0,h-1)*w +
                                                    std::clamp(x+dx_,0,w-1)];
                resetBackground();
                settlingUntil_ = now + 2000;
            }
        }
    } else {
        cuts_ = 0;
    }
    if (now < settlingUntil_ && evidence.personCount < 1) return CareAlert::None;
    if (c.useOnnx && evidence.personCount == 0 && active_ == CareAlert::None) {
        if (onnxEmptySince_ < 0) onnxEmptySince_ = now;
    } else {
        onnxEmptySince_ = -1;
    }
    const bool onnxCalmAdapt = onnxEmptySince_ >= 0 && now - onnxEmptySince_ >= 3000;
    measure(c, evidence.pose == CarePose::SitUp || evidence.pose == CarePose::ToiletOrOffBed,
            onnxCalmAdapt);
    return decide(c, evidence, now, minute);
}

} // namespace xv
