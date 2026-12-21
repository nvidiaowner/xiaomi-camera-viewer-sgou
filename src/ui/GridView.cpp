#include "ui/Views.h"

#include <imgui.h>
#include <imgui_impl_dx11.h>

#include <algorithm>
#include <cmath>
#include <format>

#include "app/App.h"
#include "app/I18n.h"
#include "app/Theme.h"

namespace xv {

namespace ui {

void centeredNote(const char* text, float regionWidth, float regionHeight) {
    const ImVec2 size = ImGui::CalcTextSize(text);
    const ImVec2 origin = ImGui::GetCursorPos();
    ImGui::SetCursorPos(ImVec2(origin.x + (regionWidth - size.x) * 0.5f,
                               origin.y + (regionHeight - size.y) * 0.5f));
    ImGui::TextColored(theme::kMuted, "%s", text);
}

void statusBadge(const char* label, int state) {
    ImVec4 color = theme::kMuted;
    switch (static_cast<StreamState>(state)) {
    case StreamState::Streaming: color = theme::kLive; break;
    case StreamState::Connecting:
    case StreamState::Reconnecting: color = theme::kPending; break;
    case StreamState::Failed: color = theme::kFailed; break;
    case StreamState::Idle: break;
    }

    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 position = ImGui::GetCursorScreenPos();
    const float radius = ImGui::GetTextLineHeight() * 0.28f;
    const float centerY = position.y + ImGui::GetTextLineHeight() * 0.5f;

    draw->AddCircleFilled(ImVec2(position.x + radius, centerY), radius, ImGui::ColorConvertFloat4ToU32(color));

    ImGui::Dummy(ImVec2(radius * 2.0f + 6.0f, ImGui::GetTextLineHeight()));
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::TextColored(color, "%s", label);
}

std::string humanBytes(unsigned long long bytes) {
    constexpr const char* kUnits[] = {"B", "KB", "MB", "GB", "TB"};
    double value = static_cast<double>(bytes);
    size_t unit = 0;
    while (value >= 1024.0 && unit + 1 < std::size(kUnits)) {
        value /= 1024.0;
        ++unit;
    }
    return unit == 0 ? std::format("{} {}", bytes, kUnits[unit])
                     : std::format("{:.1f} {}", value, kUnits[unit]);
}

} // namespace ui

namespace {

struct LiveViewZoomState {
    int tile = -1;
    ImVec2 center = ImVec2(0.5f, 0.5f);
};

constexpr char kCameraTilePayload[] = "XiaomiViewerCameraTile";

LiveViewZoomState& liveViewZoomState() {
    static LiveViewZoomState state;
    return state;
}

void useMipSampler(const ImDrawList*, const ImDrawCmd* command) {
    auto* renderState =
        static_cast<ImGui_ImplDX11_RenderState*>(ImGui::GetPlatformIO().Renderer_RenderState);
    auto* sampler = static_cast<ID3D11SamplerState*>(command->UserCallbackData);
    if (renderState != nullptr && sampler != nullptr) {
        renderState->DeviceContext->PSSetSamplers(0, 1, &sampler);
    }
}

// Chooses a tile grid. Auto keeps tiles as close to square as it can, which is
// what suits 16:9 video in a landscape window.
void gridDimensions(GridLayout layout, size_t count, int& columns, int& rows) {
    switch (layout) {
    case GridLayout::One:
        columns = rows = 1;
        return;
    case GridLayout::TwoByTwo:
        columns = rows = 2;
        return;
    case GridLayout::ThreeByThree:
        columns = rows = 3;
        return;
    case GridLayout::Auto:
        break;
    }

    if (count <= 1) {
        columns = rows = 1;
        return;
    }
    columns = static_cast<int>(std::ceil(std::sqrt(static_cast<double>(count))));
    rows = static_cast<int>(std::ceil(static_cast<double>(count) / columns));
}

// Fits `contentWidth` x `contentHeight` inside the box while preserving aspect,
// returning the drawn size and the offset that centres it.
void letterbox(float boxWidth, float boxHeight, float contentWidth, float contentHeight,
               ImVec2& size, ImVec2& offset) {
    if (contentWidth <= 0.0f || contentHeight <= 0.0f) {
        size = ImVec2(boxWidth, boxHeight);
        offset = ImVec2(0, 0);
        return;
    }

    const float scale = std::min(boxWidth / contentWidth, boxHeight / contentHeight);
    size = ImVec2(contentWidth * scale, contentHeight * scale);
    offset = ImVec2((boxWidth - size.x) * 0.5f, (boxHeight - size.y) * 0.5f);
}

void drawPeople(const CareState& state, ImVec2 origin, ImVec2 size, ImVec2 uv0, ImVec2 uv1) {
    auto* draw = ImGui::GetWindowDrawList();
    auto project = [&](float x, float y) {
        return ImVec2(origin.x + (x-uv0.x)*size.x/(uv1.x-uv0.x),
                      origin.y + (y-uv0.y)*size.y/(uv1.y-uv0.y));
    };
    constexpr int limbs[][2] = {{0,1},{0,2},{1,3},{2,4},{5,6},{5,7},{7,9},{6,8},{8,10},
                                {5,11},{6,12},{11,12},{11,13},{13,15},{12,14},{14,16}};
    draw->PushClipRect(origin, {origin.x+size.x, origin.y+size.y}, true);
    for (const auto& person : state.detections.people) {
        const auto color = careColor(person.pose == CarePose::ToiletOrOffBed ? 2 :
                                     person.pose == CarePose::SitUp ? 1 : 0);
        draw->AddRect(project(person.left, person.top), project(person.right, person.bottom),
                      color, 0, 2);
        for (auto& limb : limbs) {
            const auto& a = person.joints[limb[0]];
            const auto& b = person.joints[limb[1]];
            if (a.confidence >= .35f && b.confidence >= .35f)
                draw->AddLine(project(a.x,a.y), project(b.x,b.y), color, 2.f);
        }
    }
    draw->PopClipRect();
}

void editZones(App& app, CameraStream& stream, ImVec2 origin, ImVec2 size) {
    auto& config = stream.config.elderCare;
    const auto shift = stream.care.detector.offset();
    CareZone* zones[] = {&config.bedZone, &config.sitUpZone, &config.toiletFloorZone};
    auto* draw = ImGui::GetWindowDrawList();
    for (int z = 0; z < 3; ++z) {
        ImVec2 points[5];
        for (int i = 0; i < 5; ++i) {
            auto& p = (*zones[z])[i];
            auto& pos = points[i];
            pos = {origin.x + size.x*std::clamp(p[0]+shift[0], 0.f, 1.f),
                   origin.y + size.y*std::clamp(p[1]+shift[1], 0.f, 1.f)};
            ImGui::PushID(z * 5 + i);
            ImGui::SetCursorScreenPos({pos.x - 8, pos.y - 8});
            ImGui::InvisibleButton("##corner", {16, 16});
            if (ImGui::IsItemHovered() || ImGui::IsItemActive())
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
            if (ImGui::IsItemActive() && ImGui::IsMouseDragging(0)) {
                const auto mouse = ImGui::GetMousePos();
                p[0] = std::clamp((mouse.x - origin.x) / size.x - shift[0], 0.f, 1.f);
                p[1] = std::clamp((mouse.y - origin.y) / size.y - shift[1], 0.f, 1.f);
            }
            if (ImGui::IsItemDeactivated()) saveElderCare(app, stream);
            ImGui::PopID();
            draw->AddCircleFilled(pos, 7, IM_COL32_BLACK);
            draw->AddCircleFilled(pos, 5, careColor(z));
        }
        draw->AddPolyline(points, 5, careColor(z), 2.5f, ImDrawFlags_Closed);
    }
}

void drawTile(App& app, size_t index, CameraStream& stream, ImVec2 size, bool focused) {
    ImGui::PushID(static_cast<int>(index));
    const bool editing = stream.care.editing;
    const bool reorderEnabled = ImGui::GetIO().KeyAlt && !editing;

    ImGui::PushStyleColor(ImGuiCol_ChildBg, theme::kTileBackground);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, focused ? 2.0f : 1.0f);
    ImGui::PushStyleColor(ImGuiCol_Border, focused ? theme::kAccent
                                                   : ImGui::GetStyleColorVec4(ImGuiCol_Border));

    if (ImGui::BeginChild("##tile", size, ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        const ImVec2 tileOrigin = ImGui::GetCursorScreenPos();
        const ImVec2 available = ImGui::GetContentRegionAvail();

        // Pull whatever the decoder produced since the last frame.
        if (stream.worker && stream.worker->present(app.gpu(), stream.texture))
            stream.care.fresh = stream.config.elderCare.enabled;

        const StreamWorker::Status status =
            stream.worker ? stream.worker->status() : StreamWorker::Status{};

        constexpr float kFooterHeight = 26.0f;
        const float videoHeight = std::max(available.y - kFooterHeight, 1.0f);
        bool zoomActive = false;

        if (stream.texture.ready()) {
            ImVec2 drawSize;
            ImVec2 offset;
            letterbox(available.x, videoHeight, static_cast<float>(stream.texture.width()),
                      static_cast<float>(stream.texture.height()), drawSize, offset);

            const ImVec2 imageOrigin(tileOrigin.x + offset.x, tileOrigin.y + offset.y);
            const ImVec2 imageEnd(imageOrigin.x + drawSize.x, imageOrigin.y + drawSize.y);
            const bool imageHovered = ImGui::IsMouseHoveringRect(imageOrigin, imageEnd);
            ImGuiIO& io = ImGui::GetIO();
            LiveViewZoomState& zoom = liveViewZoomState();

            const float factor = app.config().liveViewZoom;
            const float visibleSpan = 1.0f / factor;
            const float halfSpan = visibleSpan * 0.5f;

            if (!editing && imageHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
                app.setSelected(static_cast<int>(index));

                if (factor > 1.0f) {
                    zoom.tile = static_cast<int>(index);

                    // Keep the point under the cursor in the same place when the
                    // magnification starts, except where an image edge prevents it.
                    const float pointerX =
                        std::clamp((io.MousePos.x - imageOrigin.x) / drawSize.x, 0.0f, 1.0f);
                    const float pointerY =
                        std::clamp((io.MousePos.y - imageOrigin.y) / drawSize.y, 0.0f, 1.0f);
                    zoom.center.x = pointerX + (0.5f - pointerX) * visibleSpan;
                    zoom.center.y = pointerY + (0.5f - pointerY) * visibleSpan;
                }
            }

            zoomActive = zoom.tile == static_cast<int>(index) &&
                         ImGui::IsMouseDown(ImGuiMouseButton_Right);
            if (zoomActive) {
                // Dragging moves the picture with the mouse. Scaling by the UV
                // span makes the movement feel the same at every zoom factor.
                if (!ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
                    zoom.center.x -= io.MouseDelta.x * visibleSpan / drawSize.x;
                    zoom.center.y -= io.MouseDelta.y * visibleSpan / drawSize.y;
                }
                zoom.center.x = std::clamp(zoom.center.x, halfSpan, 1.0f - halfSpan);
                zoom.center.y = std::clamp(zoom.center.y, halfSpan, 1.0f - halfSpan);
            }

            const ImVec2 uv0 = zoomActive
                                   ? ImVec2(zoom.center.x - halfSpan, zoom.center.y - halfSpan)
                                   : ImVec2(0.0f, 0.0f);
            const ImVec2 uv1 = zoomActive
                                   ? ImVec2(zoom.center.x + halfSpan, zoom.center.y + halfSpan)
                                   : ImVec2(1.0f, 1.0f);

            ImGui::SetCursorScreenPos(imageOrigin);
            ImDrawList* drawList = ImGui::GetWindowDrawList();
            drawList->AddCallback(useMipSampler, app.gpu().mipSampler());
            ImGui::Image(reinterpret_cast<ImTextureID>(stream.texture.view()), drawSize, uv0, uv1);
            drawList->AddCallback(ImGui::GetPlatformIO().DrawCallback_ResetRenderState, nullptr);
            if (stream.config.elderCare.showPose && stream.config.elderCare.useOnnx &&
                static_cast<int64_t>(GetTickCount64()) - stream.care.resultFrame <= 3500)
                drawPeople(stream.care, imageOrigin, drawSize, uv0, uv1);
            if (editing) editZones(app, stream, imageOrigin, drawSize);
        } else {
            const char* note = !stream.config.enabled ? i18n::tr("Disabled")
                               : status.state == StreamState::Failed
                                   ? i18n::tr("Not connected")
                                   : i18n::tr("Connecting...");
            ImGui::Dummy(ImVec2(available.x, 0));
            ui::centeredNote(note, available.x, videoHeight);
        }

        if (focused && !editing && app.showCameraControls() && stream.texture.ready()) {
            const char* label = i18n::tr("Elder care");
            const float width = ImGui::CalcTextSize(label).x + 2 * ImGui::GetStyle().FramePadding.x;
            ImGui::SetCursorScreenPos({tileOrigin.x + available.x - width - 12,
                                       tileOrigin.y + videoHeight - ImGui::GetFrameHeight() - 12});
            if (ImGui::Button(label)) openElderCare(app, stream);
        }
        // Let zone handles own the mouse while editing.
        ImGui::SetCursorScreenPos(tileOrigin);
        ImGui::BeginDisabled(editing);
        ImGui::InvisibleButton("##focus", ImVec2(available.x, videoHeight),
                               ImGuiButtonFlags_MouseButtonLeft);
        if (ImGui::IsItemHovered()) {
            ImGui::SetMouseCursor(zoomActive ? ImGuiMouseCursor_ResizeAll
                                             : reorderEnabled ? ImGuiMouseCursor_Hand
                                                               : ImGuiMouseCursor_Arrow);
        }
        if (ImGui::IsItemClicked()) {
            app.setSelected(static_cast<int>(index));
        }
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            app.setSelected(static_cast<int>(index));
            app.setFullscreenTile(!app.fullscreenTile());
        }
        if (reorderEnabled && ImGui::BeginDragDropSource()) {
            const int sourceIndex = static_cast<int>(index);
            ImGui::SetDragDropPayload(kCameraTilePayload, &sourceIndex, sizeof(sourceIndex));
            ImGui::TextUnformatted(stream.config.label().c_str());
            ImGui::EndDragDropSource();
        }

        ImGui::EndDisabled();
        // Footer: name on the left, live state and resolution on the right.
        ImGui::SetCursorScreenPos(ImVec2(tileOrigin.x + 8.0f, tileOrigin.y + videoHeight + 4.0f));
        ImGui::BeginGroup();
        ui::statusBadge(stream.config.label().c_str(), static_cast<int>(status.state));
        ImGui::EndGroup();

        std::string detail;
        if (status.state == StreamState::Streaming && status.width > 0) {
            detail = std::format("{}x{}  {}", status.width, status.height,
                                 ui::humanBytes(status.bytesReceived));
        } else {
            detail = status.message;
        }

        // A recording has to be visible on a tile nobody is looking at, because
        // that is exactly when it is forgotten about. The same goes for which
        // camera the sound is coming from, which is otherwise a guess.
        std::string recording;
        if (status.recording) {
            const auto seconds = status.recordedMs / 1000;
            recording = i18n::trFmt("REC {}:{:02}", seconds / 60, seconds % 60);
        }
        if (app.globallyRecording(stream)) {
            const GlobalRecorder::Status global = app.globalRecordingStatus();
            std::string all;
            if (global.state == GlobalRecorder::State::Preparing) {
                all = i18n::tr("ALL STARTING");
            } else {
                const auto seconds = global.durationMs / 1000;
                all = i18n::trFmt("ALL REC {}:{:02}", seconds / 60, seconds % 60);
            }
            recording = recording.empty() ? all : std::format("{}  {}", recording, all);
        }

        const char* audible = status.audible ? i18n::tr("AUDIO") : "";

        if (!detail.empty() || !recording.empty() || status.audible) {
            constexpr float kGap = 10.0f;
            const float detailWidth = detail.empty() ? 0.0f : ImGui::CalcTextSize(detail.c_str()).x;
            const float recordingWidth =
                recording.empty() ? 0.0f : ImGui::CalcTextSize(recording.c_str()).x + kGap;
            const float audibleWidth =
                status.audible ? ImGui::CalcTextSize(audible).x + kGap : 0.0f;

            ImGui::SetCursorScreenPos(ImVec2(tileOrigin.x + available.x - detailWidth -
                                                 recordingWidth - audibleWidth - 8.0f,
                                             tileOrigin.y + videoHeight + 4.0f));

            if (status.audible) {
                ImGui::TextColored(theme::kAccent, "%s", audible);
                ImGui::SetItemTooltip("%s", i18n::tr("This is the camera you are hearing"));
                if (!recording.empty() || !detail.empty()) {
                    ImGui::SameLine(0.0f, kGap);
                }
            }
            if (!recording.empty()) {
                ImGui::TextColored(theme::kFailed, "%s", recording.c_str());
                if (!detail.empty()) {
                    ImGui::SameLine(0.0f, kGap);
                }
            }
            if (!detail.empty()) {
                ImGui::TextColored(theme::kMuted, "%s", detail.c_str());
            }
        }

        // The pad belongs to the focused tile only, so it does not clutter the
        // grid or leave ambiguity about which camera it would act on. Every
        // camera gets one: a lens with no motor behind it still has an alarm, a
        // light and a recording to start, and the pad leaves out the arrows.
        if (!editing && focused && stream.texture.ready() && app.showCameraControls()) {
            drawPtzOverlay(app, stream, tileOrigin.x, tileOrigin.y, available.x, videoHeight);
        }
        const auto alert = stream.care.detector.active();
        if (alert != CareAlert::None) {
            auto* draw = ImGui::GetWindowDrawList();
            const float right = tileOrigin.x + available.x;
            const auto red = IM_COL32(198, 22, 38, 255);
            const auto pulse = std::fmod(ImGui::GetTime(), 1.) < .5 ? red : IM_COL32(255,204,50,255);
            draw->AddRectFilled(tileOrigin, {right, tileOrigin.y + ImGui::GetFontSize() + 20}, red);
            draw->AddText({tileOrigin.x + 12, tileOrigin.y + 10}, IM_COL32_WHITE, careLabel(alert));
            draw->AddRect(tileOrigin, {right, tileOrigin.y + videoHeight}, pulse, 0, 7);
        }
    }
    ImGui::EndChild();

    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kCameraTilePayload);
            payload != nullptr && payload->DataSize == sizeof(int)) {
            const int sourceIndex = *static_cast<const int*>(payload->Data);
            if (sourceIndex >= 0) {
                app.moveCamera(static_cast<size_t>(sourceIndex), index);
            }
        }
        ImGui::EndDragDropTarget();
    }
    if (reorderEnabled && ImGui::IsItemHovered()) {
        ImGui::SetItemTooltip("%s", i18n::tr("Drag to change camera order"));
    }

    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar();
    ImGui::PopID();
}

// Keys the grid answers to.
//
// `reachable` is how many tiles Tab can land on, which is what is on screen: in a
// fixed layout too small for the camera list the ones that do not fit are not
// drawn, and selecting a camera nobody can see would leave the pad pointing at
// nothing. In the focused view every camera is reachable, because the selected
// one is the one being shown.
void handleKeys(App& app, size_t reachable) {
    ImGuiIO& io = ImGui::GetIO();

    // A field collecting keystrokes, or an open dropdown, is a better claim on
    // these keys than the camera is.
    if (io.WantTextInput ||
        ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) {
        return;
    }

    auto& streams = app.streams();
    const int selected = app.selected();

    // Escape is handled in App::handleGlobalKeys, alongside the window-level
    // fullscreen it has to take priority over.
    if (ImGui::IsKeyPressed(ImGuiKey_F)) {
        app.setFullscreenTile(!app.fullscreenTile());
    }
    if (ImGui::IsKeyPressed(ImGuiKey_C)) {
        app.setShowCameraControls(!app.showCameraControls());
    }
    if (!io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_R)) {
        app.toggleRecording(*streams[static_cast<size_t>(selected)]);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_A)) {
        app.toggleListening(*streams[static_cast<size_t>(selected)]);
    }

    // Tab moves to the next camera, shift-Tab to the previous one, both wrapping
    // around. Nothing to move to is not worth acting on.
    if (ImGui::IsKeyPressed(ImGuiKey_Tab) && reachable > 1) {
        const int count = static_cast<int>(reachable);
        int next = selected + (io.KeyShift ? -1 : 1);
        if (next < 0) {
            next = count - 1;
        } else if (next >= count) {
            next = 0;
        }
        app.setSelected(next);
    }

    // The arrow keys point the selected camera, the same hold-to-move way the
    // pad's arrows do: the worker repeats a step for as long as the hold is
    // renewed, which is every frame a key is down.
    //
    // Which camera is being turned is remembered by index rather than by pointer,
    // because reconnecting rebuilds the tiles and a pointer taken before that
    // would outlive its stream.
    static int turning = -1;

    const char* direction = nullptr;
    if (ImGui::IsKeyDown(ImGuiKey_UpArrow)) {
        direction = "up";
    } else if (ImGui::IsKeyDown(ImGuiKey_DownArrow)) {
        direction = "down";
    } else if (ImGui::IsKeyDown(ImGuiKey_LeftArrow)) {
        direction = "left";
    } else if (ImGui::IsKeyDown(ImGuiKey_RightArrow)) {
        direction = "right";
    }

    const int wanted = app.selected(); // Tab may have just moved it
    const bool movable = wanted >= 0 && wanted < static_cast<int>(streams.size()) &&
                         streams[static_cast<size_t>(wanted)]->config.motorised();

    // Let go of the camera that was turning as soon as the keys stop asking for
    // it, or the moment Tab moves on to another one.
    if (turning >= 0 && (direction == nullptr || turning != wanted)) {
        if (turning < static_cast<int>(streams.size()) && streams[static_cast<size_t>(turning)]->worker) {
            streams[static_cast<size_t>(turning)]->worker->releasePtz();
        }
        turning = -1;
    }

    if (direction != nullptr && movable) {
        if (StreamWorker* worker = streams[static_cast<size_t>(wanted)]->worker.get()) {
            worker->holdPtz(direction);
            turning = wanted;
        }
    }
}

void drawToolbar(App& app) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12, 8));
    if (ImGui::BeginChild("##toolbar", ImVec2(0, 0),
                          ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_Borders)) {
        ImGui::TextColored(theme::kMuted, "%s", i18n::tr("Layout"));
        ImGui::SameLine();

        const char* kLayoutNames[] = {i18n::tr("Single"), "2 x 2", "3 x 3", i18n::tr("Auto")};
        int layout = static_cast<int>(app.config().layout);
        ImGui::SetNextItemWidth(120.0f);
        if (ImGui::Combo("##layout", &layout, kLayoutNames, IM_ARRAYSIZE(kLayoutNames))) {
            app.config().layout = static_cast<GridLayout>(layout);
            app.config().save();
        }

        ImGui::SameLine();
        ImGui::Dummy(ImVec2(12, 0));
        ImGui::SameLine();

        bool fullscreen = app.fullscreenTile();
        if (ImGui::Checkbox(i18n::tr("Focus one tile"), &fullscreen)) {
            app.setFullscreenTile(fullscreen);
        }
        ImGui::SetItemTooltip(
            "%s",
            i18n::tr("Show only the selected camera. Double-clicking a tile does the same."));

        ImGui::SameLine();
        ImGui::Dummy(ImVec2(12, 0));
        ImGui::SameLine();

        const GlobalRecorder::Status global = app.globalRecordingStatus();
        const bool globalBusy = app.globalRecordingActive();
        ImGui::BeginDisabled(!globalBusy && !app.globalRecordingAvailable());
        if (ImGui::Button(i18n::tr(globalBusy ? "Stop global REC" : "Record all live"))) {
            app.toggleGlobalRecording();
        }
        ImGui::EndDisabled();
        ImGui::SetItemTooltip(
            "%s",
            i18n::tr("One video track per live view and one audio track per physical "
                     "camera in a single MKV (Shift+R)"));

        if (global.state == GlobalRecorder::State::Preparing) {
            ImGui::SameLine();
            ImGui::TextColored(
                theme::kPending, "%s",
                i18n::trFmt("Preparing {}/{}", global.prepared, global.participants).c_str());
        } else if (global.state == GlobalRecorder::State::Recording) {
            ImGui::SameLine();
            const int64_t seconds = global.durationMs / 1000;
            ImGui::TextColored(
                theme::kFailed, "%s",
                i18n::trFmt("REC {}:{:02}  {}", static_cast<long long>(seconds / 60),
                            static_cast<long long>(seconds % 60), ui::humanBytes(global.bytes))
                    .c_str());
        } else if (global.state == GlobalRecorder::State::Error) {
            ImGui::SameLine();
            ImGui::TextColored(theme::kFailed, "%s", i18n::tr("Recording stopped"));
            ImGui::SetItemTooltip("%s", global.error.c_str());
        }

        ImGui::SameLine();
        if (ImGui::Button(i18n::tr("Reconnect all"))) {
            app.startStreams();
        }

        ImGui::SameLine();
        if (ImGui::Button(i18n::tr("Manage cameras"))) {
            app.setScreen(Screen::Cameras);
        }

        ImGui::SameLine();
        if (ImGui::Button(i18n::tr("Camera settings"))) {
            app.setScreen(Screen::Settings);
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
}

} // namespace

void drawGridView(App& app) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12, 12));
    ImGui::BeginChild("##gridroot", ImVec2(0, 0), ImGuiChildFlags_None);

    // A fresh press starts with no owner; the tile under it may claim the zoom
    // below. This also clears stale state after leaving and returning to the grid.
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Right) ||
        ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        liveViewZoomState().tile = -1;
    }

    // The toolbar has nowhere useful to go once the window itself has no menu
    // bar either, so fullscreen drops it too rather than leaving one lone bar
    // floating over the picture it was supposed to get out of the way of.
    if (!app.fullscreen()) {
        drawToolbar(app);
        ImGui::Dummy(ImVec2(0, 6));
    }

    auto& streams = app.streams();

    if (streams.empty()) {
        const ImVec2 available = ImGui::GetContentRegionAvail();
        ui::centeredNote(i18n::tr("No cameras yet. Use Manage cameras to add one."), available.x,
                         available.y);
        ImGui::EndChild();
        ImGui::PopStyleVar();
        return;
    }

    if (int selected = app.selected();
        selected < 0 || selected >= static_cast<int>(streams.size())) {
        app.setSelected(0);
    }

    int columns = 1;
    int rows = 1;
    gridDimensions(app.config().layout, streams.size(), columns, rows);

    // With a fixed layout the grid may not hold everything; paging would be
    // overkill, so extra cameras simply fall outside the chosen layout and the
    // user picks a larger one.
    const size_t visible = std::min(streams.size(), static_cast<size_t>(columns) * rows);

    // Before anything is drawn, so a camera picked with Tab is the one this frame
    // highlights rather than the next one.
    handleKeys(app, app.fullscreenTile() ? streams.size() : visible);

    const int selected = app.selected();
    const ImVec2 available = ImGui::GetContentRegionAvail();

    if (app.fullscreenTile()) {
        drawTile(app, static_cast<size_t>(selected), *streams[static_cast<size_t>(selected)],
                 available, true);
        ImGui::EndChild();
        ImGui::PopStyleVar();
        return;
    }

    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    const float tileWidth = (available.x - spacing * (columns - 1)) / columns;
    const float tileHeight = (available.y - spacing * (rows - 1)) / rows;

    for (size_t i = 0; i < visible; ++i) {
        if (i % static_cast<size_t>(columns) != 0) {
            ImGui::SameLine();
        }
        drawTile(app, i, *streams[i], ImVec2(tileWidth, tileHeight),
                 static_cast<int>(i) == selected);
    }

    if (visible < streams.size()) {
        ImGui::TextColored(
            theme::kPending, "%s",
            i18n::trFmt("{} more camera(s) do not fit this layout.", streams.size() - visible)
                .c_str());
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
}

} // namespace xv
