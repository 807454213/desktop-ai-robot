#pragma once
#include "core/wire.hpp"
#include <cstdlib>

namespace device {
// Millivolts, milliohms, mA, milliseconds, microseconds and signed centidegrees.
struct Calibration {
    int path_mohm{}, peak_ma{2540}, settle_ms{};
    int pan_neutral{1500}, tilt_neutral{1500}, pan_sign{1}, tilt_sign{1};
    constexpr int admission_mv() const {
        const int64_t uv=3470000 + int64_t(peak_ma)*path_mohm;
        return int(((uv+49999)/50000)*50);
    }
    constexpr bool released() const {
        return path_mohm>0 && path_mohm<=1000 && peak_ma>=2540 && peak_ma<=2700 && admission_mv()<=4700 &&
               settle_ms>0 && settle_ms<=1000 && pan_neutral>=1400 && pan_neutral<=1600 &&
               tilt_neutral>=1400 && tilt_neutral<=1600 &&
               (pan_sign==1 || pan_sign==-1) && (tilt_sign==1 || tilt_sign==-1);
    }
};
static_assert(Calibration{123}.admission_mv()==3800 && Calibration{158}.admission_mv()==3900);

struct Drive {
    bool enable{};
    int pan_us{}, tilt_us{}; // 0 means a constant low pin
    bool operator==(const Drive&) const = default;
};

class Motion {
    struct Axis {
        int position{}, origin{}, goal{};
        unsigned elapsed{}, duration{};
        void freeze();
        void retarget(int value);
        void advance(unsigned dt,int budget);
        bool moving() const { return position!=goal; }
        int pulse(int neutral, int sign) const;
    } pan_, tilt_;
    enum class Phase { Off, Arm, Boost, Pan, Both };
    Phase stage_{Phase::Off};
    Calibration cal_;
    Ms sampled_{}, high_since_{}, phase_at_{}, last_step_{}, still_at_{}, expires_{};
    bool sampled_once_{}, high_{}, still_{};
    int mv_{};
    uint32_t owner_{};
public:
    explicit Motion(Calibration cal={}) : cal_(cal) {}
    void sample(int mv, Ms now);
    void source_removed();
    bool ready(Ms now) const;
    void stop();
    // The command is never buffered across a power or session boundary.
    bool track(uint32_t gen, int pan, int tilt, Ms now);
    Drive tick(uint32_t gen, Ms now);
    int pan() const { return pan_.position; }
    int tilt() const { return tilt_.position; }
    int voltage() const { return mv_; }
    bool safe(Ms now) const;
    bool powered() const { return stage_!=Phase::Off; }
};
}
