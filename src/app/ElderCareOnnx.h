#pragma once

#include "app/ElderCare.h"

#include <memory>
#include <optional>

namespace xv {

struct CareJoint {
    float x = 0, y = 0, confidence = 0;
};

struct CarePerson {
    float left, top, right, bottom, confidence;
    std::array<CareJoint, 17> joints{};
    CarePose pose = CarePose::Unknown;
};

struct CareDetections {
    std::vector<CarePerson> people;
    CareEvidence classify(const ElderCareConfig& config, CarePoint offset);
};

class ElderCareOnnx {
public:
    ElderCareOnnx();
    ~ElderCareOnnx();
    // Session creation and inference both run on the worker, never in the render loop.
    std::optional<CareDetections> detect(std::span<const uint8_t> bgra, int width, int height);
    static std::optional<CareDetections> decode(std::span<const float> output, int rows, int cols,
                                               int width, int height, int netWidth, int netHeight);

private:
    struct Session;
    std::unique_ptr<Session> session_;
};

} // namespace xv
