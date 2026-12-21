#pragma once

#include "app/ElderCare.h"

namespace xv {

class ElderCareAlarm {
public:
    ~ElderCareAlarm();
    void update(CareAlert type, const std::string& wav);
    bool test(CareAlert type, const std::string& wav);
    bool playing() const { return playing_ != CareAlert::None; }

private:
    CareAlert playing_{};
    std::string path_;
};

} // namespace xv
