#include "ui/Views.h"

#include <imgui.h>
#include <algorithm>
#include <cstdio>
#include <format>

#include "app/App.h"
#include "app/I18n.h"
#include "app/Theme.h"

namespace xv {
namespace {

int64_t nowMs() {
    return static_cast<int64_t>(GetTickCount64());
}

int minuteOfDay() {
    SYSTEMTIME time{};
    GetLocalTime(&time);
    return time.wHour * 60 + time.wMinute;
}

std::filesystem::path baselinePath(const CameraConfig& camera) {
    auto safe = [](const std::string& id) {
        std::string name;
        for (unsigned char ch : id) {
            if ((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z')) name += static_cast<char>(ch);
            else name += std::format("_{:02x}", ch);
        }
        return name;
    };
    return AppConfig::directory() / ("elder-care-baseline-" + safe(camera.did) + "-" +
                                     safe(camera.channel) + ".bin");
}

void pollPose(CareState& state, const ElderCareConfig& c, int64_t now) {
    if (auto ready = state.inference.poll(); ready && c.useOnnx && state.model) {
        state.onnxFailed = !ready->has_value();
        if (*ready) {
            state.detections = std::move(**ready);
            state.evidence = state.detections.classify(c, state.detector.offset());
            state.resultFrame = state.poseFrame;
        }
    }
    if (!c.useOnnx || state.onnxFailed || now - state.resultFrame > 1200) {
        state.evidence = {};
        state.detections.people.clear();
    }
}

void startPose(App& app, CameraStream& stream, int64_t now) {
    auto& state = stream.care;
    if (!stream.config.elderCare.useOnnx || state.onnxFailed || state.inference.busy() ||
        now < state.nextPose) return;
    std::vector<uint8_t> image;
    int w, h;
    if (!stream.texture.readbackPose(app.gpu(), image, w, h)) return;
    if (!state.model) state.model = std::make_shared<ElderCareOnnx>();
    state.poseFrame = now;
    state.nextPose = now + 500;
    state.inference.start([model = state.model, image = std::move(image), w, h] {
        return model->detect(image, w, h);
    });
}

void sampleCamera(App& app, CameraStream& stream, int64_t now) {
    auto& state = stream.care;
    auto& config = stream.config.elderCare;
    state.nextSample = now + 200;
    // A visible tile may have already consumed the newest decoded frame.
    const bool presented = stream.worker->present(app.gpu(), stream.texture);
    if (!presented && !state.fresh) return;
    state.fresh = false;
    int w, h;
    if (!stream.texture.readbackLuma(app.gpu(), state.pixels, w, h, &state.bgra)) return;
    if (state.baseline.empty() || (state.lastSample && now - state.lastSample > 1000)) {
        state.baseline = baselinePath(stream.config);
        if (state.detector.active() == CareAlert::None) {
            state.baselineSaved = state.detector.loadBaseline(state.baseline);
            state.baselineError = !state.baselineSaved &&
                                  GetFileAttributesW(state.baseline.c_str()) != INVALID_FILE_ATTRIBUTES;
        }
        state.detector.requestAlignment();
        state.evidence = {};
    }
    state.lastSample = now;
    pollPose(state, config, now);
    const auto raised = state.detector.sample(config, state.pixels, state.bgra, w, h, now,
                                              minuteOfDay(), state.evidence);
    if (!state.detector.accepted()) return;
    startPose(app, stream, now);
    if (raised == CareAlert::None && !state.detector.returned()) return;

    SYSTEMTIME time{};
    GetLocalTime(&time);
    state.history.emplace_back(std::format("{:02}:{:02}:{:02}", time.wHour, time.wMinute,
                                           time.wSecond), raised);
    if (state.history.size() > 50) state.history.erase(state.history.begin());
    if (state.detector.returned()) return;
    state.focusAlert = true;
    if (config.foreground) {
        HWND window = app.windowHandle();
        if (IsIconic(window)) ShowWindow(window, SW_RESTORE);
        SetForegroundWindow(window);
        FLASHWINFO flash{sizeof(FLASHWINFO), window, FLASHW_ALL, 4, 0};
        FlashWindowEx(&flash);
    }
}

bool timeSlider(const char* label, int& minute) {
    const auto display = std::format("{:02}:{:02}", minute / 60, minute % 60);
    return ImGui::SliderInt(label, &minute, 0, 1439, display.c_str(), ImGuiSliderFlags_NoInput);
}

void drawPanel(App& app, CameraStream& stream, int index) {
    auto& state = stream.care;
    auto& c = stream.config.elderCare;
    auto& detector = state.detector;
    const auto now = nowMs();
    const auto title = i18n::trFmt("Elder care: {}", stream.config.label()) + "###care-panel";
    ImGui::SetNextWindowSize({460, 605}, ImGuiCond_FirstUseEver);
    if (ImGui::Begin(title.c_str(), &state.panel)) {
        bool changed = ImGui::Checkbox(i18n::tr("Enable elder care"), &c.enabled);
        if (changed) {
            state.detector = {};
            state.baseline.clear();
            state.lastSample = 0;
            state.baselineSaved = state.baselineError = false;
            state.model.reset();
            state.evidence = {};
            state.detections.people.clear();
            state.onnxFailed = false;
        }
        if (c.enabled) {
            ImGui::SameLine();
            const char* status = !detector.accepted() || now - state.lastSample > 1500 ? i18n::tr("Waiting for live video")
                : detector.adapting(now) ? i18n::tr("Learning the scene...")
                : detector.caregiverPresent(now) ? i18n::tr("Caregiver present")
                : !ElderCare::scheduledNow(c, minuteOfDay()) ? i18n::tr("Outside alert hours")
                : i18n::tr("Monitoring");
            ImGui::TextColored(theme::kAccent, "%s", status);
        }
        if (detector.snoozedUntil() > now) {
            ImGui::TextUnformatted(i18n::trFmt("Snoozed for {} more min",
                (detector.snoozedUntil() - now + 59999) / 60000).c_str());
            ImGui::SameLine();
            if (ImGui::SmallButton(i18n::tr("Resume alerts"))) detector.snooze(now, 0);
        }
        ImGui::TextWrapped("%s", i18n::tr("Capture the baseline while lying still. Keep the front bed edge and dangling legs in the yellow zone, and the commode in red."));
        const bool live = c.enabled && detector.accepted() && now - state.lastSample <= 1500;
        ImGui::BeginDisabled(!live || detector.active() != CareAlert::None);
        if (ImGui::Button(i18n::tr("Capture baseline"))) {
            const auto shift = detector.offset();
            for (auto* zone : {&c.bedZone, &c.sitUpZone, &c.toiletFloorZone})
                for (auto& p : *zone)
                    for (int i : {0,1}) p[i] = std::clamp(p[i]+shift[i], 0.f, 1.f);
            detector.capture();
            state.baselineSaved = detector.saveBaseline(state.baseline);
            state.baselineError = !state.baselineSaved;
            changed = true;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(i18n::tr("Reset default layout"))) {
            ElderCareConfig defaults;
            c.bedZone = defaults.bedZone;
            c.sitUpZone = defaults.sitUpZone;
            c.toiletFloorZone = defaults.toiletFloorZone;
            changed = true;
        }
        if (state.baselineError)
            ImGui::TextColored(theme::kFailed, "%s", i18n::tr("Cannot read or save the baseline."));
        else if (state.baselineSaved)
            ImGui::TextDisabled("%s", i18n::tr("Saved baseline in use"));
        if (ImGui::Checkbox(i18n::tr("Align after camera drift"), &c.autoAlign)) {
            detector.requestAlignment();
            changed = true;
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(!live);
        if (ImGui::SmallButton(i18n::tr("Auto-Align"))) {
            c.autoAlign = true;
            detector.requestAlignment();
            changed = true;
        }
        ImGui::EndDisabled();
        const auto offset = detector.offset();
        ImGui::TextUnformatted(i18n::trFmt("PTZ offset: X {:+.1f}%   Y {:+.1f}%",
                                          offset[0]*100, offset[1]*100).c_str());
        if (ImGui::Checkbox(i18n::tr("Drag zone corners on live video"), &state.editing) &&
            state.editing) {
            app.setScreen(Screen::Grid);
            app.setSelected(index);
            app.setFullscreenTile(true);
        }
        ImGui::SeparatorText(i18n::tr("Changed area / threshold"));
        ImGui::TextWrapped("%s", i18n::tr("Bed movement pauses baseline updates without raising an alert."));
        const char* names[] = {i18n::tr("Bed"), i18n::tr("Sit-up zone"), i18n::tr("Floor / commode")};
        for (int i = 0; i < 3; ++i) {
            ImGui::PushID(i);
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, careColor(i));
            ImGui::ProgressBar(detector.occupancy()[i] / 100.f, {95, 0});
            ImGui::PopStyleColor();
            ImGui::SameLine();
            ImGui::SetNextItemWidth(130);
            changed |= ImGui::SliderInt(names[i], &c.threshold[i], 1, 100, "%d%%", ImGuiSliderFlags_AlwaysClamp);
            ImGui::PopID();
        }
        ImGui::PushItemWidth(190);
        changed |= ImGui::SliderInt(i18n::tr("Sit-up hold (s)"), &c.sitSeconds, 1, 60, "%d", ImGuiSliderFlags_AlwaysClamp);
        changed |= ImGui::SliderInt(i18n::tr("Off-bed hold (s)"), &c.floorSeconds, 1, 60, "%d", ImGuiSliderFlags_AlwaysClamp);
        changed |= ImGui::Checkbox(i18n::tr("Clear alert on return to bed"), &c.autoClearOnReturn);
        if (c.autoClearOnReturn)
            changed |= ImGui::SliderInt(i18n::tr("Return hold (s)"), &c.returnClearSeconds, 1, 60,
                                        "%d", ImGuiSliderFlags_AlwaysClamp);
        changed |= ImGui::Checkbox(i18n::tr("Limit alert hours (local time)"), &c.scheduled);
        if (c.scheduled) {
            changed |= timeSlider(i18n::tr("Start time"), c.startMinute);
            changed |= timeSlider(i18n::tr("End time"), c.endMinute);
            if (c.startMinute == c.endMinute) ImGui::TextUnformatted(i18n::tr("All day"));
        }
        ImGui::PopItemWidth();
        ImGui::SeparatorText(i18n::tr("Person verification"));
        if (ImGui::Checkbox(i18n::tr("Verify posture with ONNX"), &c.useOnnx)) {
            state.model.reset();
            state.onnxFailed = false;
            state.evidence = {};
            state.detections.people.clear();
            changed = true;
        }
        if (c.useOnnx) {
            if (state.onnxFailed)
                ImGui::TextWrapped("%s", i18n::tr("ONNX unavailable. Using zone detection only."));
            else if (live && state.evidence.personCount >= 0)
                ImGui::TextUnformatted(i18n::trFmt("People detected: {}", state.evidence.personCount).c_str());
            else ImGui::TextDisabled("%s", i18n::tr("Waiting for pose results"));
            changed |= ImGui::Checkbox(i18n::tr("Show boxes and skeletons"), &c.showPose);
            changed |= ImGui::Checkbox(i18n::tr("Suppress when caregiver present (2+ people)"),
                                       &c.suppressCaregiver);
            ImGui::TextWrapped("%s", i18n::tr("Person counts do not identify caregivers. Missed detections can suppress alerts."));
        }
        ImGui::SeparatorText(i18n::tr("Notifications"));
        changed |= ImGui::Checkbox(i18n::tr("Flash and bring window forward"), &c.foreground);
        changed |= ImGui::Checkbox(i18n::tr("Play alert sound"), &c.sound);
        char path[1024]{};
        std::snprintf(path, sizeof(path), "%s", c.wav.c_str());
        ImGui::SetNextItemWidth(-1);
        if (ImGui::InputTextWithHint("##wav", i18n::tr("Custom WAV path (blank for built-in tones)"), path, sizeof(path))) {
            c.wav = path;
            state.soundError = false;
            changed = true;
        }
        ImGui::BeginDisabled(app.careAlarm.playing());
        if (ImGui::Button(i18n::tr("Test sound")))
            state.soundError = !app.careAlarm.test(CareAlert::SitUp, c.wav);
        if (c.wav.empty()) {
            ImGui::SameLine();
            if (ImGui::Button(i18n::tr("Test off-bed tone")))
                state.soundError = !app.careAlarm.test(CareAlert::ToiletOrOffBed, {});
        }
        ImGui::EndDisabled();
        if (state.soundError) ImGui::TextWrapped("%s", i18n::tr("Cannot play sound. Check the WAV file and audio device."));
        if (changed) saveElderCare(app, stream);
        if (state.saveError) ImGui::TextWrapped("%s", i18n::tr("Could not save the configuration. See the application log for details."));
        ImGui::SeparatorText(i18n::tr("Alert history (this session)"));
        if (state.history.empty()) ImGui::TextDisabled("%s", i18n::tr("No alerts yet"));
        for (auto it = state.history.rbegin(); it != state.history.rend(); ++it)
            ImGui::Text("%s   %s", it->first.c_str(), careLabel(it->second));
    }
    ImGui::End();
    if (!state.panel) state.editing = false;
}

} // namespace

const char* careLabel(CareAlert alert) {
    if (alert == CareAlert::None) return i18n::tr("Returned to bed (auto-cleared)");
    return alert == CareAlert::SitUp ? i18n::tr("Sitting up alone")
                                     : i18n::tr("Off bed / heading to the toilet");
}

ImU32 careColor(int zone) {
    constexpr ImU32 colors[]{IM_COL32(48,210,255,255), IM_COL32(255,193,55,255),
                             IM_COL32(255,94,112,255)};
    return colors[zone];
}

void pollElderCare(App& app) {
    const auto now = nowMs();
    CareAlert highest{};
    const std::string* wav = nullptr;
    for (auto& stream : app.streams()) {
        const auto& c = stream->config.elderCare;
        if (!c.enabled) continue;
        auto& state = stream->care;
        if (stream->worker && now >= state.nextSample) sampleCamera(app, *stream, now);
        if (c.sound && state.detector.active() > highest) {
            highest = state.detector.active();
            wav = &c.wav;
        }
    }
    app.careAlarm.update(highest, wav ? *wav : std::string{});
}

void openElderCare(App& app, CameraStream& stream) {
    for (auto& other : app.streams()) {
        other->care.panel = other.get() == &stream;
        other->care.editing = false;
    }
    ImGui::SetWindowFocus("###care-panel");
}

void saveElderCare(App& app, CameraStream& stream) {
    auto& c = stream.config;
    auto* stored = app.config().findCamera(c.did, c.channel);
    if (stored) stored->elderCare = c.elderCare;
    stream.care.saveError = !stored || !app.config().save();
}

void drawElderCare(App& app) {
    int index = 0;
    for (auto& stream : app.streams()) {
        auto& state = stream->care;
        if (state.panel) drawPanel(app, *stream, index);
        auto& detector = state.detector;
        if (detector.active() != CareAlert::None) {
            auto title = i18n::trFmt("Care alert: {}", stream->config.label()) +
                         std::format("###care-alert-{}", index);
            if (state.focusAlert) {
                ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(),
                                        ImGuiCond_Always, {.5f, .5f});
                ImGui::SetNextWindowFocus();
                state.focusAlert = false;
            } else {
                ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(),
                                        ImGuiCond_Appearing, {.5f, .5f});
            }
            if (ImGui::Begin(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize |
                             ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking)) {
                ImGui::TextColored(theme::kFailed, "%s", careLabel(detector.active()));
                if (ImGui::Button(i18n::tr("Acknowledge"))) detector.acknowledge();
                ImGui::SameLine();
                if (ImGui::Button(i18n::tr("Snooze 10 min"))) detector.snooze(nowMs(), 10);
                ImGui::SameLine();
                if (ImGui::Button(i18n::tr("Snooze 30 min"))) detector.snooze(nowMs(), 30);
            }
            ImGui::End();
        }
        ++index;
    }
}

} // namespace xv
