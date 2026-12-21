#include "app/ElderCareAlarm.h"

#include <windows.h>
#include <mmsystem.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>

#include "util/Encoding.h"

namespace xv {
namespace {

// Two gentle pulses or three faster, higher pulses, followed by silence.
std::vector<uint8_t> tone(bool urgent) {
    constexpr int rate = 16000;
    constexpr int bytes = 2 * rate * 2;
    std::vector<uint8_t> data(44 + bytes);
    auto put = [&](int offset, uint32_t value, int size = 4) {
        std::memcpy(data.data() + offset, &value, size);
    };
    std::memcpy(data.data(), "RIFF    WAVEfmt ", 16);
    put(4, bytes + 36);
    put(16, 16);
    put(20, 1, 2);
    put(22, 1, 2);
    put(24, rate);
    put(28, rate * 2);
    put(32, 2, 2);
    put(34, 16, 2);
    std::memcpy(data.data() + 36, "data", 4);
    put(40, bytes);
    const int period = urgent ? 4800 : 8000;
    for (int i = 0; i < period * (urgent ? 3 : 2); ++i) {
        const int t = i % period;
        if (t >= period * 2 / 3) continue;
        const double envelope = std::min({160, t, period * 2 / 3 - t}) / 160.;
        const double phase = 2 * std::numbers::pi * (urgent ? 980 : 660) * t / rate;
        const auto sample = static_cast<int16_t>(22000 * envelope * std::sin(phase));
        std::memcpy(data.data() + 44 + i * 2, &sample, 2);
    }
    return data;
}

bool play(CareAlert type, const std::string& wav, DWORD flags) {
    flags |= SND_ASYNC | SND_NODEFAULT;
    if (!wav.empty())
        return PlaySoundW(encoding::utf8ToWide(wav).c_str(), nullptr, flags | SND_FILENAME) != FALSE;
    static const auto sit = tone(false);
    static const auto floor = tone(true);
    const auto& data = type == CareAlert::SitUp ? sit : floor;
    return PlaySoundW(reinterpret_cast<LPCWSTR>(data.data()), nullptr, flags | SND_MEMORY) != FALSE;
}

} // namespace

ElderCareAlarm::~ElderCareAlarm() {
    PlaySoundW(nullptr, nullptr, 0);
}

void ElderCareAlarm::update(CareAlert type, const std::string& wav) {
    if (type == playing_ && wav == path_) return;
    playing_ = type;
    path_ = wav;
    if (!playing()) PlaySoundW(nullptr, nullptr, 0);
    else if (!play(type, wav, SND_LOOP) && !wav.empty()) play(type, {}, SND_LOOP);
}

bool ElderCareAlarm::test(CareAlert type, const std::string& wav) {
    return !playing() && play(type, wav, 0);
}

} // namespace xv
