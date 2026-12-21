#include "app/ElderCare.h"
#include "config/Config.h"

#include <windows.h>
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>

using namespace xv;

namespace {
void check(bool ok, const char* what) {
    if (!ok) {
        std::cerr << what << '\n';
        std::exit(1);
    }
}

void configRoundTrip() {
    wchar_t dir[MAX_PATH]{}, file[MAX_PATH]{};
    check(GetTempPathW(MAX_PATH, dir) && GetTempFileNameW(dir, L"xvc", 0, file), "temporary config");
    const std::filesystem::path path(file);
    std::ofstream(path) << R"({"cameras":[{"did":"bedroom"}]})";
    auto app = AppConfig::load(path);
    check(app.cameras.size() == 1 && !app.cameras.front().elderCare.enabled, "legacy config");
    auto& c = app.cameras.front().elderCare;
    c.enabled = c.scheduled = true;
    c.startMinute = 1305;
    c.sitUpZone[0] = {.28f, .15f};
    c.threshold[2] = 7;
    c.wav = "my sound.wav";
    check(app.save(path), "save");
    auto restored = AppConfig::load(path);
    std::filesystem::remove(path);
    const auto& saved = restored.cameras.at(0).elderCare;
    check(saved.enabled && saved.scheduled && saved.startMinute == 1305 &&
          saved.sitUpZone == c.sitUpZone && saved.threshold == c.threshold &&
          saved.wav == c.wav, "per-camera config");
}

struct Scene {
    ElderCareConfig config;
    ElderCare detector;
    std::vector<uint8_t> frame = std::vector<uint8_t>(160 * 90, 110);
    int64_t now = 0;

    Scene() {
        config.enabled = true;
        tick(11);
    }
    void box(int x, int y, int w, int h, uint8_t value) {
        for (int row = y; row < y+h; ++row)
            std::fill_n(frame.begin() + row*160 + x, w, value);
    }
    CareAlert tick(int frames) {
        CareAlert raised{};
        while (frames-- > 0) {
            auto event = detector.sample(config, frame, 160, 90, now, 60);
            if (event != CareAlert::None) raised = event;
            now += 200;
        }
        return raised;
    }
};
}

int main() {
    using enum CareAlert;
    configRoundTrip();
    Scene s;
    s.box(95, 55, 15, 10, 40);
    check(s.tick(20) == None && s.detector.occupancy()[0] > 10, "bed alone");
    s.box(65, 23, 20, 15, 40);
    check(s.tick(10) == None && s.tick(1) == SitUp, "sustained sit");
    s.detector.acknowledge();
    check(s.tick(400) == None && s.detector.occupancy()[1] > 12, "ack and freeze");
    s.box(45, 65, 20, 16, 200);
    check(s.tick(6) == ToiletOrOffBed, "escalation");
    s.detector.snooze(s.now, 10);
    s.now += 599000;
    check(s.tick(5) == None && s.tick(6) == ToiletOrOffBed, "snooze expiry");
    s.detector.acknowledge();
    s.detector.capture();
    check(s.tick(30) == None, "new baseline");

    Scene both;
    both.config.sitSeconds = 1;
    both.box(65, 23, 20, 15, 40);
    both.box(45, 65, 20, 16, 200);
    check(both.tick(6) == ToiletOrOffBed, "simultaneous priority");
    Scene light;
    light.box(0, 0, 160, 90, 45);
    check(light.tick(1) == None && light.detector.adapting(light.now), "IR transition");
    check(light.tick(18) == None, "settling");
    light.box(70, 25, 1, 1, 240);
    check(light.tick(18) == None, "speckle");
    light.box(65, 23, 20, 15, 130);
    check(light.tick(11) == SitUp, "night detection");

    Scene ir;
    ir.box(0, 0, 80, 90, 60);
    ir.box(80, 0, 80, 90, 160);
    ir.detector.capture();
    ir.tick(11);
    ir.box(0, 0, 80, 90, 75);
    ir.box(80, 0, 80, 90, 175);
    check(ir.tick(1) == None && !ir.detector.adapting(ir.now), "moderate exposure change");
    ir.box(0, 0, 80, 90, 175);
    ir.box(80, 0, 80, 90, 75);
    check(ir.tick(1) == None && ir.detector.adapting(ir.now), "same-mean IR cut");
    check(ir.tick(25) == None, "IR scene reacquired");

    Scene edges;
    for (int x = 63; x < 90; x += 4) edges.box(x, 23, 2, 15, 120);
    check(edges.tick(12) == SitUp, "low contrast structural change");
    auto& c = edges.config;
    c.scheduled = true;
    check(ElderCare::scheduledNow(c, 1320) && ElderCare::scheduledNow(c, 0) &&
          !ElderCare::scheduledNow(c, 420), "overnight schedule");
    Scene interrupted;
    interrupted.config.scheduled = true;
    interrupted.config.startMinute = 120;
    interrupted.box(65, 23, 20, 15, 40);
    check(interrupted.tick(15) == None, "outside schedule");
    interrupted.config.startMinute = 60;
    check(interrupted.tick(9) == None, "start hold inside schedule");
    interrupted.now += 5000;
    check(interrupted.tick(10) == None && interrupted.tick(1) == SitUp, "gap resets hold");
    std::cout << "Elder care tests passed\n";
}
