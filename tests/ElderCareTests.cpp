#include "app/ElderCare.h"
#include "app/ElderCareOnnx.h"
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
    c.useOnnx = c.suppressCaregiver = c.showPose = true;
    c.autoAlign = c.autoClearOnReturn = false;
    c.returnClearSeconds = 8;
    c.autoStopSeconds = 35;
    c.sitUpZone[0] = {.28f, .15f};
    c.threshold[2] = 7;
    c.wav = "my sound.wav";
    c.webhookEnabled = true;
    c.webhookUrl = "http://192.168.1.82/api/webhook/elder_care_alert";
    c.webhookSchedules = "08:00-12:00,14:00-22:00";
    c.webhookWakeTv = false;
    c.webhookVolume = 30;
    check(app.save(path), "save");
    auto restored = AppConfig::load(path);
    std::filesystem::remove(path);
    const auto& saved = restored.cameras.at(0).elderCare;
    check(saved.enabled && saved.scheduled && saved.startMinute == 1305 &&
          saved.sitUpZone == c.sitUpZone && saved.threshold == c.threshold &&
          saved.wav == c.wav && saved.webhookEnabled && saved.webhookUrl == c.webhookUrl &&
          saved.webhookSchedules == c.webhookSchedules && !saved.webhookWakeTv &&
          saved.webhookVolume == 30 && saved.useOnnx &&
          saved.suppressCaregiver && saved.showPose &&
          !saved.autoAlign && !saved.autoClearOnReturn && saved.returnClearSeconds == 8 &&
          saved.autoStopSeconds == 35, "per-camera config");

    // Multi-window webhook schedule parsing & formatting round-trip
    const auto parsed = ElderCare::parseScheduleWindows("08:00-12:00, 14:00-18:30; 22:00-07:00");
    check(parsed.size() == 3 &&
          ElderCare::formatScheduleWindows(parsed) == "08:00-12:00,14:00-18:30,22:00-07:00",
          "schedule round trip");
    check(ElderCare::inScheduleWindows("", 120), "empty schedule all day");
    check(ElderCare::inScheduleWindows("08:00-12:00, 14:00-18:30", 8*60), "window 1 start");
    check(!ElderCare::inScheduleWindows("08:00-12:00, 14:00-18:30", 12*60), "window 1 end exclusive");
    check(!ElderCare::inScheduleWindows("08:00-12:00, 14:00-18:30", 13*60), "between windows");
    check(ElderCare::inScheduleWindows("08:00-12:00, 14:00-18:30", 15*60), "window 2 active");
    check(ElderCare::inScheduleWindows("22:00-07:00; 12:30-14:30", 2*60), "overnight window");
    check(ElderCare::inScheduleWindows("22:00-07:00; 12:30-14:30", 13*60), "midday window");
    check(!ElderCare::inScheduleWindows("22:00-07:00; 12:30-14:30", 9*60), "outside both windows");

    // Legacy v0.7.13 untouched defaults upgrade smoothly to headless auto-stop defaults.
    check(GetTempFileNameW(dir, L"xvu", 0, file), "upgrade temp");
    const std::filesystem::path upPath(file);
    std::ofstream(upPath) << R"({"cameras":[{"did":"bedroom","elderCare":{"enabled":true,"threshold":[10,12,10],"sitSeconds":2,"floorSeconds":1,"autoAlign":true}}]})";
    auto upgraded = AppConfig::load(upPath);
    std::filesystem::remove(upPath);
    const auto& uc = upgraded.cameras.at(0).elderCare;
    check(uc.autoStopSeconds == 20 && uc.sitSeconds == 4 && uc.floorSeconds == 3 &&
          uc.threshold == std::array<int, 3>{12, 16, 14}, "legacy sensitivity upgrade");
}

struct Scene {
    ElderCareConfig config;
    ElderCare detector;
    std::vector<uint8_t> frame = std::vector<uint8_t>(160*90);
    std::vector<uint8_t> color;
    CareEvidence evidence;
    int64_t now = 0;

    Scene() {
        config.enabled = true;
        config.threshold = {10, 12, 10};
        config.sitSeconds = 2;
        config.floorSeconds = 1;
        for (int y = 0; y < 90; ++y)
            for (int x = 0; x < 160; ++x)
                frame[y*160+x] = static_cast<uint8_t>(y < 36 ? 48 + (x*x + y*13 + x*y) % 140 : 110);
        tick(11);
    }
    void box(int x, int y, int w, int h, uint8_t value) {
        for (int row = y; row < y+h; ++row)
            std::fill_n(frame.begin()+row*160+x, w, value);
    }
    void sit(uint8_t value = 40, int width = 22) { box(73,56,width,16,value); }
    void floor() { box(55,65,19,16,200); }
    CareAlert tick(int frames) {
        CareAlert raised{};
        while (frames-- > 0) {
            const auto event = detector.sample(config,frame,color,160,90,now,60,evidence);
            if (event != CareAlert::None) raised = event;
            now += 200;
        }
        return raised;
    }
};

void detection() {
    using enum CareAlert;
    Scene s;
    s.box(104,49,16,12,40);
    check(s.tick(20) == None && s.detector.occupancy()[0] > 10, "bed alone");
    s.sit();
    check(s.tick(10) == None && s.tick(1) == SitUp, "front edge hold");
    s.detector.acknowledge();
    check(s.tick(400) == None && s.detector.occupancy()[1] > 12, "ack and freeze");
    s.floor();
    check(s.tick(6) == ToiletOrOffBed, "escalation");
    s.detector.snooze(s.now, 10);
    s.now += 599000;
    check(s.tick(5) == None && s.tick(6) == ToiletOrOffBed, "snooze expiry");
    s.detector.acknowledge();
    s.detector.capture();
    check(s.tick(30) == None, "new baseline");

    Scene both;
    both.config.sitSeconds = 1;
    both.sit();
    both.floor();
    check(both.tick(6) == ToiletOrOffBed, "simultaneous priority");
    both.box(40,45,80,45,110);
    both.tick(15);
    check(both.detector.active() == ToiletOrOffBed, "return hold");
    both.tick(1);
    check(both.detector.returned() && both.detector.active() == None, "auto clear");
    both.tick(1);
    check(!both.detector.returned(), "single return event");
    both.floor();
    check(both.tick(6) == ToiletOrOffBed, "re-arm after return");
    both.detector.acknowledge();
    both.box(40,45,80,45,110);
    both.tick(16);
    check(both.detector.returned(), "clear acknowledgement on return");
    both.config.autoClearOnReturn = false;
    both.floor();
    check(both.tick(6) == ToiletOrOffBed, "re-arm acknowledged event");
    both.box(40,45,80,45,110);
    both.tick(22);
    check(both.detector.active() == ToiletOrOffBed, "auto clear disabled");

    Scene chair;
    chair.box(109,61,51,29,255);
    check(chair.tick(20) == None && chair.detector.occupancy()[0] < 1, "chair excluded");

    Scene doorway;
    doorway.box(0,0,44,90,245);
    doorway.box(0,64,54,26,255);
    check(doorway.tick(20) == None && doorway.detector.occupancy()[2] < 1, "doorway glare excluded");
    Scene color;
    color.color.resize(160*90*4);
    for (size_t i = 0; i < color.frame.size(); ++i)
        std::fill_n(color.color.begin()+4*i, 4, color.frame[i]);
    for (int y = 56; y < 72; ++y)
        for (int x = 73; x < 95; ++x) {
            color.color[(y*160+x)*4+2] += 60;
            color.color[(y*160+x)*4+1] -= 31;
        }
    check(color.tick(11) == SitUp, "constant Y chroma");
    Scene edges;
    for (int x = 73; x < 95; x += 4) edges.box(x,56,2,16,125);
    check(edges.tick(12) == SitUp, "Sobel below luma threshold");

    Scene ema;
    ema.box(104,49,16,12,40);
    ema.sit(119);
    check(ema.tick(350) == None && ema.detector.occupancy()[0] > 10, "tossing on bed");
    ema.sit(127);
    check(ema.tick(12) == None, "independent edge EMA");
    Scene control;
    control.sit(127);
    check(control.tick(12) == SitUp, "unadapted comparison");

    Scene hold;
    hold.config.threshold[1] = 20;
    hold.sit();
    hold.tick(5);
    hold.sit(110);
    hold.sit(40,8);
    hold.tick(6);
    check(hold.detector.occupancy()[1] < 20 && hold.detector.occupancy()[1] >= 14 &&
          hold.detector.active() == SitUp, "Schmitt band");
    Scene drops;
    drops.sit();
    drops.tick(8);
    drops.sit(110);
    drops.tick(2);
    drops.sit();
    check(drops.tick(1) == SitUp, "two frame drop tolerance");
    Scene reset;
    reset.sit();
    reset.tick(8);
    reset.sit(110);
    reset.tick(3);
    reset.sit();
    check(reset.tick(10) == None && reset.tick(1) == SitUp, "third drop resets hold");

    Scene light;
    const auto normal = light.frame;
    light.box(0,0,160,90,110);
    check(light.tick(10) == None && !light.detector.accepted(), "flat gray rejected");
    light.frame = normal;
    for (auto& p : light.frame) p -= 40;
    check(light.tick(2) == None && light.detector.adapting(light.now), "cut not yet confirmed");
    check(light.tick(1) == None && !light.detector.adapting(light.now), "confirmed exposure change");
    light.box(80,65,1,1,255);
    check(light.tick(18) == None, "speckle");
    light.sit(150);
    check(light.tick(11) == SitUp, "night detection");
    light.frame = normal;
    light.sit();
    light.tick(25);
    check(light.detector.active() == SitUp, "active baseline protected");

    Scene ir;
    ir.box(0,0,80,90,60);
    ir.box(80,0,80,90,160);
    ir.detector.capture();
    ir.tick(11);
    ir.box(0,0,80,90,160);
    ir.box(80,0,80,90,60);
    check(ir.tick(2) == None && ir.detector.adapting(ir.now), "same mean switch");
    check(ir.tick(25) == None, "IR scene reacquired");
    auto& c = ir.config;
    c.scheduled = true;
    check(ElderCare::scheduledNow(c,1320) && ElderCare::scheduledNow(c,0) &&
          !ElderCare::scheduledNow(c,420), "overnight schedule");
    Scene interrupted;
    interrupted.config.scheduled = true;
    interrupted.config.startMinute = 120;
    interrupted.sit();
    check(interrupted.tick(15) == None, "outside schedule");
    interrupted.config.startMinute = 60;
    check(interrupted.tick(9) == None, "start hold inside schedule");
    interrupted.now += 5000;
    check(interrupted.tick(10) == None && interrupted.tick(1) == SitUp, "gap resets hold");
}

void alignment() {
    Scene scene;
    auto path = std::filesystem::temp_directory_path() /
                ("elder-baseline-" + std::to_string(GetCurrentProcessId()) + ".bin");
    scene.detector.capture();
    check(scene.detector.saveBaseline(path), "save baseline");
    Scene fallen;
    fallen.detector = {};
    check(fallen.detector.loadBaseline(path), "startup baseline");
    fallen.floor();
    check(fallen.tick(6) == CareAlert::ToiletOrOffBed, "already off bed on first frame");
    auto original = scene.frame;
    scene.detector = {};
    check(scene.detector.loadBaseline(path), "reload baseline");
    std::filesystem::remove(path);
    for (int y = 5; y < 90; ++y)
        for (int x = 0; x < 151; ++x)
            scene.frame[y*160+x] = original[(y-5)*160+x+9];
    scene.tick(1);
    check(scene.detector.offset() == CarePoint{-.05625f,5.f/90}, "PTZ offset");
    check(scene.tick(14) == CareAlert::None, "reboot without motion");
    scene.frame = original;
    scene.detector.requestAlignment();
    scene.floor();
    check(scene.tick(6) == CareAlert::ToiletOrOffBed && scene.detector.offset() == CarePoint{},
          "manual realignment and existing floor occupancy");
}

void poses() {
    ElderCareConfig config;
    std::vector<float> output(56*2);
    for (int i : {0,1}) {
        output[i] = 352;
        output[i+2] = 356;
        output[i+4] = 210;
        output[i+6] = 98;
        output[i+8] = .95f;
    }
    auto persons = ElderCareOnnx::decode(output,56,2,160,90,640,640);
    check(persons && persons->people.size() == 1, "pose NMS");
    check(persons->classify(config,{}).pose == CarePose::LyingInBed, "lying");
    auto& person = persons->people.front();
    person.joints[15] = {.54f,.83f,.9f};
    check(persons->classify(config,{}).pose == CarePose::SitUp, "dangling legs");
    person.joints[15] = {};
    person.joints[5] = {.56f,.49f,.9f};
    person.joints[11] = {.56f,.65f,.9f};
    check(persons->classify(config,{}).pose == CarePose::SitUp, "upright torso");
    person.joints[5] = {.34f,.59f,.9f};
    person.joints[11] = {.35f,.73f,.9f};
    check(persons->classify(config,{}).pose == CarePose::ToiletOrOffBed, "commode");
    persons->people.push_back({.71f,.70f,.95f,.98f,.9f});
    check(persons->classify(config,{}).personCount == 1, "ignore chair");
    std::vector<float> row{220,406,100,110,.9f};
    row.resize(56);
    auto pose = ElderCareOnnx::decode(row,1,56,160,90,640,640);
    check(pose && pose->classify(config,{}).pose == CarePose::ToiletOrOffBed, "row pose");
    row.resize(84);
    auto detection = ElderCareOnnx::decode(row,84,1,160,90,640,640);
    check(detection && detection->classify(config,{}).personCount == 1, "detection output");

    Scene hybrid;
    hybrid.config.useOnnx = true;
    hybrid.evidence = {0};
    hybrid.floor();
    check(hybrid.tick(20) == CareAlert::None, "shadow suppression");
    // Static moved floor object with ONNX continuously seeing 0 people should self-heal over time.
    check(hybrid.tick(120) == CareAlert::None && hybrid.detector.occupancy()[2] < 5.f, "onnx empty self-heal");
    hybrid.config.suppressCaregiver = true;
    hybrid.evidence = {2,CarePose::ToiletOrOffBed};
    check(hybrid.tick(12) == CareAlert::None, "caregiver suppression");
    hybrid.config.suppressCaregiver = false;
    hybrid.frame = Scene{}.frame;
    check(hybrid.tick(6) == CareAlert::ToiletOrOffBed, "pose-only startup");
    // Caregiver arriving clears an already-active alert and latches briefly against occlusion.
    hybrid.config.suppressCaregiver = true;
    hybrid.evidence = {2,CarePose::ToiletOrOffBed};
    hybrid.tick(1);
    check(hybrid.detector.active() == CareAlert::None && hybrid.detector.returned() &&
          hybrid.detector.caregiverPresent(hybrid.now), "caregiver clears active alert");
    hybrid.evidence = {1,CarePose::ToiletOrOffBed};
    check(hybrid.tick(10) == CareAlert::None, "caregiver occlusion grace window");
    hybrid.now += 26000;
    check(hybrid.tick(6) == CareAlert::ToiletOrOffBed, "re-arm after caregiver leaves");
    // ONNX empty room clears active alert even if pixel occupancy is still high (no deadlock).
    hybrid.floor();
    hybrid.evidence = {0,CarePose::Unknown};
    hybrid.tick(16);
    check(hybrid.detector.returned() && hybrid.detector.active() == CareAlert::None,
          "onnx empty room clears alert without pixel deadlock");
    // Single reused ONNX frame cannot trigger an alert on its own; two distinct frames can.
    hybrid.config.suppressCaregiver = false;
    hybrid.evidence = {1,CarePose::ToiletOrOffBed, 42};
    check(hybrid.tick(12) == CareAlert::None, "single onnx frame blocked");
    hybrid.evidence.sequence = 43;
    check(hybrid.tick(1) == CareAlert::ToiletOrOffBed, "two distinct onnx frames trigger");
    // Auto-stop silences active alert after autoStopSeconds without manual mouse click.
    hybrid.config.autoStopSeconds = 4;
    hybrid.now += 3600;
    hybrid.tick(1);
    check(hybrid.detector.active() == CareAlert::ToiletOrOffBed, "before auto-stop");
    hybrid.tick(1);
    check(hybrid.detector.active() == CareAlert::None && hybrid.detector.autoStopped(),
          "headless auto-stop timeout");
    hybrid.evidence.sequence = 44;
    check(hybrid.tick(10) == CareAlert::None, "no immediate re-trigger after auto-stop");
    // Brief empty-room flicker during cooldown should not re-trigger the same alert immediately.
    hybrid.evidence = {0,CarePose::Unknown, 45};
    hybrid.tick(16);
    hybrid.evidence = {1,CarePose::ToiletOrOffBed, 46};
    hybrid.tick(4);
    hybrid.evidence.sequence = 47;
    check(hybrid.tick(4) == CareAlert::None, "cooldown suppresses post-stop flicker");
    hybrid.evidence = {1,CarePose::LyingInBed, 48};
    hybrid.tick(16);
    check(hybrid.detector.returned() || hybrid.detector.active() == CareAlert::None, "verified return");

    // Confidence tiering: lone 0.35 box ignored, but 0.80 + 0.30 registers 2 people (caregiver).
    CareDetections tiered;
    tiered.people.push_back({.35f,.58f,.50f,.95f,.35f});
    check(tiered.classify(config,{}).personCount == 0, "low-confidence lone ghost ignored");
    tiered.people.clear();
    tiered.people.push_back({.33f,.35f,.47f,.65f,.80f});
    tiered.people.push_back({.31f,.58f,.47f,.95f,.30f});
    check(tiered.classify(config,{}).personCount == 2, "overlapping secondary person counts as caregiver");

    // Room lighting shift (mean + chroma change) re-baselines instead of locking at 95%+ occupancy.
    Scene lamp;
    lamp.color.resize(160*90*4);
    for (size_t i = 0; i < lamp.frame.size(); ++i) {
        lamp.color[4*i] = lamp.frame[i];
        lamp.color[4*i+1] = lamp.frame[i];
        lamp.color[4*i+2] = static_cast<uint8_t>(std::min(255, int(lamp.frame[i]) + 20));
        lamp.color[4*i+3] = 255;
    }
    lamp.detector.capture();
    lamp.tick(11);
    for (size_t i = 0; i < lamp.frame.size(); ++i) {
        lamp.frame[i] = static_cast<uint8_t>(std::min(255, int(lamp.frame[i]) + 35));
        lamp.color[4*i] = static_cast<uint8_t>(std::min(255, int(lamp.frame[i]) + 15));
        lamp.color[4*i+1] = lamp.frame[i];
        lamp.color[4*i+2] = lamp.frame[i];
    }
    lamp.tick(15);
    check(lamp.detector.occupancy()[1] < 5.f && lamp.detector.occupancy()[2] < 5.f,
          "lighting + color temperature switch re-baselines cleanly");

    std::wstring file(32768,L'\0');
    file.resize(GetModuleFileNameW(nullptr,file.data(),static_cast<DWORD>(file.size())));
    auto dir = std::filesystem::path(file).parent_path();
    const bool installed = std::filesystem::exists(dir/L"onnxruntime.dll") &&
                           std::filesystem::exists(dir/L"yolo11n-pose.onnx");
    ElderCareOnnx model;
    std::vector<uint8_t> black(640*360*4);
    auto result = model.detect(black,640,360);
    check(installed == result.has_value(), "ONNX session and inference");
    std::cout << (installed ? "ONNX inference passed\n" : "V2 fallback passed\n");
}
}

int main() {
    configRoundTrip();
    detection();
    alignment();
    poses();
    std::cout << "Elder care tests passed\n";
}
