#include "ui/Views.h"

#include <imgui.h>
#include <nlohmann/json.hpp>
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
            state.evidence.sequence = ++state.poseSequence;
            state.resultFrame = state.poseFrame;
        }
    }
    if (!c.useOnnx || state.onnxFailed || now - state.resultFrame > 3500) {
        state.evidence = {};
        state.detections.people.clear();
    }
}

std::shared_ptr<const LanFrame> readPreview(App& app, CameraStream& stream, int64_t now) {
    auto image = std::make_shared<LanFrame>();
    if (!stream.texture.readbackPose(app.gpu(),image->bgra,image->width,image->height)) return {};
    if (app.config().lanDebugEnabled) {
        stream.lanFrame = image;
        stream.lanFrameTime = now;
    }
    return image;
}

void startPose(App& app, CameraStream& stream, int64_t now) {
    auto& state = stream.care;
    if (!stream.config.elderCare.useOnnx || state.onnxFailed || state.inference.busy() ||
        now < state.nextPose) return;
    auto image = readPreview(app, stream, now);
    if (!image) return;
    if (!state.model) state.model = std::make_shared<ElderCareOnnx>();
    state.poseFrame = now;
    state.nextPose = now + 500;
    state.inference.start([model = state.model, image = std::move(image)] {
        return model->detect(image->bgra, image->width, image->height);
    });
}

void sendCareWebhook(App& app, const CameraStream& stream, int index, CareAlert alert,
                     const std::string& timestamp, bool isTest) {
    const auto& config = stream.config.elderCare;
    if (config.webhookUrl.empty()) return;
    const auto lanStatus = app.lanDebug.status();
    std::string baseUrl = lanStatus.urls.empty() ? std::string{} : lanStatus.urls.front();
    if (!baseUrl.empty() && baseUrl.back() == '/') baseUrl.pop_back();
    const char* eventName = isTest ? "Test"
        : alert == CareAlert::ToiletOrOffBed ? "ToiletOrOffBed"
        : alert == CareAlert::SitUp ? "SitUp" : "None";
    const bool highRisk = alert == CareAlert::ToiletOrOffBed;
    nlohmann::json payload{
        {"event", eventName},
        {"highRisk", highRisk},
        {"wakeTv", config.webhookWakeTv},
        {"volume", config.webhookVolume},
        {"camera", stream.config.label()},
        {"cameraIndex", index},
        {"time", timestamp},
        {"personCount", stream.care.evidence.personCount},
    };
    if (!baseUrl.empty()) {
        payload["snapshotUrl"] = std::format("{}/api/snapshot.jpg?camera={}", baseUrl, index);
        payload["audioUrl"] = std::format("{}/api/{}", baseUrl,
                                          highRisk ? "alert-floor.mp3" : "alert-sit.mp3");
    }
    app.careWebhook.send(config.webhookUrl,
                         payload.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
}

void sampleCamera(App& app, CameraStream& stream, int index, int64_t now) {
    auto& state = stream.care;
    auto& config = stream.config.elderCare;
    state.nextSample = now + 200;
    // A visible tile may have already consumed the newest decoded frame.
    const bool presented = stream.worker->present(app.gpu(), stream.texture);
    if (!presented && !state.fresh) return;
    state.fresh = false;
    int w, h;
    if (!stream.texture.readbackLuma(app.gpu(), state.pixels, w, h, &state.bgra)) return;
    if (state.baseline.empty() || (state.lastSample && now - state.lastSample > 3000)) {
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
    const int localMin = minuteOfDay();
    const auto raised = state.detector.sample(config, state.pixels, state.bgra, w, h, now,
                                              localMin, state.evidence);
    if (!state.detector.accepted()) return;
    startPose(app, stream, now);
    if (raised == CareAlert::None && !state.detector.returned() && !state.detector.autoStopped()) return;

    SYSTEMTIME time{};
    GetLocalTime(&time);
    const auto timestamp = std::format("{:02}:{:02}:{:02}", time.wHour, time.wMinute, time.wSecond);
    state.history.emplace_back(timestamp, raised);
    if (state.history.size() > 50) state.history.erase(state.history.begin());
    if (state.detector.returned() || state.detector.autoStopped()) return;
    if (config.webhookEnabled && !config.webhookUrl.empty() &&
        ElderCare::inScheduleWindows(config.webhookSchedules, localMin)) {
        sendCareWebhook(app, stream, index, raised, timestamp, false);
    }
    state.focusAlert = true;
    if (config.foreground) {
        HWND window = app.windowHandle();
        if (IsIconic(window)) ShowWindow(window, SW_RESTORE);
        SetForegroundWindow(window);
        FLASHWINFO flash{sizeof(FLASHWINFO), window, FLASHW_ALL, 4, 0};
        FlashWindowEx(&flash);
    }
}

LanCamera diagnostics(App& app, CameraStream& stream, int64_t now) {
    const auto status = stream.worker ? stream.worker->status() : StreamWorker::Status{};
    auto& care = stream.care;
    LanCamera cam;
    cam.name = stream.config.label();
    cam.streamState = streamStateName(status.state);
    cam.codec = status.codec;
    cam.width = status.width;
    cam.height = status.height;
    cam.framesDecoded = status.framesDecoded;
    cam.dropped = status.dropped;
    cam.bytesReceived = status.bytesReceived;
    cam.config = stream.config.elderCare;
    cam.activeAlert = care.detector.active();
    cam.caregiverPresent = care.detector.caregiverPresent(now);
    cam.adapting = cam.config.enabled && care.detector.adapting(now);
    cam.ptzOffset = care.detector.offset();
    cam.occupancy = care.detector.occupancy();
    cam.onnxFailed = care.onnxFailed;
    cam.baselineSaved = care.baselineSaved;
    cam.baselineError = care.baselineError;
    cam.snoozeRemainingMs = std::max<int64_t>(0,care.detector.snoozedUntil()-now);
    if (care.lastSample) cam.sampleAgeMs = now-care.lastSample;
    if (care.resultFrame) cam.poseAgeMs = now-care.resultFrame;
    if (cam.config.enabled && cam.config.useOnnx && cam.poseAgeMs >= 0 && cam.poseAgeMs <= 3500) {
        cam.evidence = care.evidence;
        cam.people = care.detections.people;
    }
    cam.history = care.history;
    if (status.state == StreamState::Streaming && status.framesDecoded > 0) {
        // A hidden tile with care disabled has no other consumer of pending frames.
        // Preserve the detector's fresh-frame signal if we present between samples.
        if (stream.lanDecoded != status.framesDecoded) {
            if (stream.worker->present(app.gpu(),stream.texture)) care.fresh = cam.config.enabled;
            if (stream.lanFrameTime != now) readPreview(app,stream,now);
            stream.lanDecoded = status.framesDecoded;
        }
        if (now - stream.lanFrameTime <= 1500) cam.frame = stream.lanFrame;
    } else {
        stream.lanFrame.reset();
        stream.lanDecoded = 0;
    }
    return cam;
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
        changed |= ImGui::SliderInt(i18n::tr("Auto-stop alert (s)"), &c.autoStopSeconds, 0, 180,
                                    c.autoStopSeconds > 0 ? "%d" : i18n::tr("Manual"),
                                    ImGuiSliderFlags_AlwaysClamp);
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
        ImGui::SeparatorText(i18n::tr("Home Assistant / Webhook"));
        changed |= ImGui::Checkbox(i18n::tr("Enable Home Assistant push"), &c.webhookEnabled);
        if (c.webhookEnabled) {
            char webhookBuf[1024]{};
            std::snprintf(webhookBuf, sizeof(webhookBuf), "%s", c.webhookUrl.c_str());
            ImGui::SetNextItemWidth(-1);
            if (ImGui::InputTextWithHint("##webhook-url",
                i18n::tr("Webhook URL (e.g. http://192.168.1.82/api/webhook/elder_care_alert)"),
                webhookBuf, sizeof(webhookBuf))) {
                c.webhookUrl = webhookBuf;
                changed = true;
            }
            changed |= ImGui::Checkbox(i18n::tr("Wake TV on high-risk alert"), &c.webhookWakeTv);
            ImGui::SetNextItemWidth(190);
            changed |= ImGui::SliderInt(i18n::tr("Soundbar alert volume"), &c.webhookVolume,
                                        5, 60, "%d%%", ImGuiSliderFlags_AlwaysClamp);

            auto windows = ElderCare::parseScheduleWindows(c.webhookSchedules);
            bool windowsChanged = false;
            if (windows.empty()) {
                ImGui::TextDisabled("%s", i18n::tr("Push hours: all day (add windows below to restrict)"));
            } else {
                ImGui::TextUnformatted(i18n::tr("Push time windows (supports overnight):"));
                int removeIndex = -1;
                for (int wi = 0; wi < static_cast<int>(windows.size()); ++wi) {
                    ImGui::PushID(wi);
                    auto& [wStart, wEnd] = windows[wi];
                    wStart = std::clamp(wStart, 0, 1439);
                    wEnd = std::clamp(wEnd, 0, 1439);
                    ImGui::SetNextItemWidth(110);
                    windowsChanged |= timeSlider("##wstart", wStart);
                    ImGui::SameLine();
                    ImGui::TextUnformatted("-");
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(110);
                    windowsChanged |= timeSlider("##wend", wEnd);
                    ImGui::SameLine();
                    if (ImGui::SmallButton(i18n::tr("Remove"))) removeIndex = wi;
                    ImGui::PopID();
                }
                if (removeIndex >= 0) {
                    windows.erase(windows.begin() + removeIndex);
                    windowsChanged = true;
                }
            }
            ImGui::BeginDisabled(windows.size() >= 6);
            if (ImGui::SmallButton(i18n::tr("+ Add time window"))) {
                constexpr std::pair<int, int> presets[] = {
                    {8 * 60, 12 * 60}, {14 * 60, 18 * 60}, {21 * 60, 7 * 60},
                    {12 * 60, 14 * 60}, {18 * 60, 21 * 60}, {7 * 60, 8 * 60}
                };
                windows.push_back(presets[windows.size() % std::size(presets)]);
                windowsChanged = true;
            }
            ImGui::EndDisabled();
            if (!windows.empty()) {
                ImGui::SameLine();
                if (ImGui::SmallButton(i18n::tr("All day"))) {
                    windows.clear();
                    windowsChanged = true;
                }
            }
            if (windowsChanged) {
                c.webhookSchedules = ElderCare::formatScheduleWindows(windows);
                changed = true;
            }

            ImGui::BeginDisabled(c.webhookUrl.empty());
            if (ImGui::Button(i18n::tr("Test sit-up push"))) {
                SYSTEMTIME time{};
                GetLocalTime(&time);
                const auto ts = std::format("{:02}:{:02}:{:02}", time.wHour, time.wMinute, time.wSecond);
                sendCareWebhook(app, stream, index, CareAlert::SitUp, ts, true);
            }
            ImGui::SameLine();
            if (ImGui::Button(i18n::tr("Test high-risk push"))) {
                SYSTEMTIME time{};
                GetLocalTime(&time);
                const auto ts = std::format("{:02}:{:02}:{:02}", time.wHour, time.wMinute, time.wSecond);
                sendCareWebhook(app, stream, index, CareAlert::ToiletOrOffBed, ts, true);
            }
            ImGui::EndDisabled();
        }
        if (changed) saveElderCare(app, stream);
        if (state.saveError) ImGui::TextWrapped("%s", i18n::tr("Could not save the configuration. See the application log for details."));
        if (ImGui::CollapsingHeader(i18n::tr("LAN diagnostics"))) drawLanDebugSettings(app);
        ImGui::SeparatorText(i18n::tr("Alert history (this session)"));
        if (state.history.empty()) ImGui::TextDisabled("%s", i18n::tr("No alerts yet"));
        for (auto it = state.history.rbegin(); it != state.history.rend(); ++it)
            ImGui::Text("%s   %s", it->first.c_str(), careLabel(it->second));
    }
    ImGui::End();
    if (!state.panel) state.editing = false;
}

} // namespace

void drawLanDebugSettings(App& app) {
    auto& config = app.config();
    ImGui::TextWrapped("%s", i18n::tr("Trusted networks only. Anyone on the LAN can view all live cameras and diagnostics over HTTP without a password."));
    bool changed = ImGui::Checkbox(i18n::tr("Share read-only diagnostics"), &config.lanDebugEnabled);
    ImGui::SetNextItemWidth(120);
    ImGui::InputInt(i18n::tr("HTTP port"), &app.lanPortDraft, 0, 0);
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        app.lanPortDraft = std::clamp(app.lanPortDraft,1024,65535);
        changed |= app.lanPortDraft != config.lanDebugPort;
        config.lanDebugPort = app.lanPortDraft;
    }
    if (changed) {
        app.lanDebug.configure(config.lanDebugEnabled ? config.lanDebugPort : 0);
        app.nextLanUpdate = 0;
        for (auto& stream : app.streams()) {
            stream->lanFrame.reset();
            stream->lanDecoded = 0;
        }
        app.lanSaveError = !config.save();
    }
    if (app.lanSaveError)
        ImGui::TextWrapped("%s",i18n::tr("Could not save the configuration. See the application log for details."));
    const auto status = app.lanDebug.status();
    if (!config.lanDebugEnabled) {
        ImGui::TextDisabled("%s",i18n::tr("Disabled"));
    } else if (status.error) {
        ImGui::TextColored(theme::kFailed,"%s",i18n::trFmt("Cannot listen on port {} (error {}).",
                           config.lanDebugPort,status.error).c_str());
    } else if (status.port != config.lanDebugPort) {
        ImGui::TextDisabled("%s",i18n::tr("Starting HTTP server..."));
    } else {
        ImGui::TextColored(theme::kAccent,"%s",i18n::trFmt("Listening on port {}",status.port).c_str());
        if (status.urls.empty())
            ImGui::TextWrapped("%s",i18n::tr("No private IPv4 address found."));
        for (const auto& url : status.urls) {
            if (ImGui::Selectable(url.c_str(),false,ImGuiSelectableFlags_NoAutoClosePopups))
                ImGui::SetClipboardText(url.c_str());
            ImGui::SetItemTooltip("%s",i18n::tr("Click to copy the LAN URL"));
        }
    }
}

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
    int index = 0;
    for (auto& stream : app.streams()) {
        const auto& c = stream->config.elderCare;
        if (!c.enabled) {
            ++index;
            continue;
        }
        auto& state = stream->care;
        if (stream->worker && now >= state.nextSample) sampleCamera(app, *stream, index, now);
        if (c.sound && state.detector.active() > highest) {
            highest = state.detector.active();
            wav = &c.wav;
        }
        ++index;
    }
    app.careAlarm.update(highest, wav ? *wav : std::string{});
    if (app.config().lanDebugEnabled && now >= app.nextLanUpdate) {
        app.nextLanUpdate = now + 280;
        std::vector<LanCamera> cameras;
        if (app.signedIn()) {
            cameras.reserve(app.streams().size());
            for (auto& stream : app.streams()) cameras.push_back(diagnostics(app,*stream,now));
        }
        app.lanDebug.publish(std::move(cameras));
    }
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
