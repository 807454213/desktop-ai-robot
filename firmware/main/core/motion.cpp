#include "core/motion.hpp"

namespace device {
namespace {
constexpr int deadband=400;
constexpr Ms max_sample_age=40;
}

void Motion::Axis::freeze() {
    origin=goal=position;
    duration=elapsed=0;
}
void Motion::Axis::retarget(int value) {
    if (std::abs(value-goal)<deadband) return;
    origin=position;
    goal=value;
    elapsed=0;
    // max d/dx(3x²-2x³) = 1.5. At most 6 centidegrees/ms on either axis.
    duration=unsigned((std::abs(goal-origin)+3)/4);
}
void Motion::Axis::advance(unsigned dt,int budget) {
    if (!moving() || !dt) return;
    elapsed=std::min(elapsed+dt,duration);
    const int64_t t=elapsed, d=duration;
    const int next=origin+int(int64_t(goal-origin)*t*t*(3*d-2*t)/(d*d*d));
    const int limit=std::min(6*int(dt),budget);
    position+=std::clamp(next-position,-limit,limit);
}
int Motion::Axis::pulse(int neutral, int sign) const {
    // Conservative 400 us per 60 degrees. Check direction and travel off the linkage.
    return std::clamp(neutral + sign*position/15,1000,2000);
}

bool Motion::safe(Ms now) const {
    return sampled_once_ && now>=sampled_ && now-sampled_<=max_sample_age && mv_>3400 && mv_<=4700;
}
bool Motion::ready(Ms now) const {
    return cal_.released() && safe(now) && high_ && now-high_since_>=2000;
}
void Motion::sample(int mv, Ms now) {
    if (sampled_once_ && (now<sampled_ || now-sampled_>max_sample_age)) {
        high_=false;
        stop();
    }
    mv_=mv;
    sampled_=now;
    sampled_once_=true;
    if (!safe(now)) stop();
    if (!safe(now) || mv<cal_.admission_mv()) high_=false;
    else if (!high_) { high_=true; high_since_=now; }
}
void Motion::source_removed() {
    high_=false;
    stop();
}

void Motion::stop() {
    stage_=Phase::Off;
    owner_=0;
    expires_=0;
    still_=false;
    pan_.freeze();
    tilt_.freeze();
}

bool Motion::track(uint32_t gen, int pan, int tilt, Ms now) {
    if (!gen || !safe(now) || pan < -6000 || pan > 6000 || tilt < -2000 || tilt > 3000) {
        stop();
        return false;
    }
    if (powered() && (gen!=owner_ || now>=expires_)) stop();
    if (!powered() && !ready(now)) return false;
    pan_.retarget(pan);
    tilt_.retarget(tilt);
    if (!powered() && !pan_.moving() && !tilt_.moving()) return false;
    owner_=gen;
    expires_=now+lease_ms;
    if (!powered()) {
        stage_=Phase::Arm;
        phase_at_=last_step_=now;
    }
    return true;
}

Drive Motion::tick(uint32_t gen, Ms now) {
    if (!powered()) return {};
    if (gen!=owner_ || now>=expires_ || !safe(now) || now<last_step_) {
        stop();
        return {};
    }
    unsigned dt=unsigned(std::min<Ms>(now-last_step_,20));
    last_step_=now;
    if (stage_==Phase::Arm) {
        if (!ready(now)) { stop(); return {}; }
        stage_=Phase::Boost;
        phase_at_=now; // EN will rise on this control tick, never at parse time
        return {true,0,0};
    }
    if (stage_==Phase::Boost) {
        if (now-phase_at_<Ms(cal_.settle_ms)) return {true,0,0};
        stage_=Phase::Pan;
        phase_at_=now;
        dt=0;
    }
    // Bound the sum of commanded angular steps. Give yaw priority during
    // startup, then reserve a share for tilt while both axes are tracking.
    const int before=pan_.position;
    const int total=6*int(dt);
    const bool share=stage_==Phase::Both && tilt_.moving();
    pan_.advance(dt,share ? total-int(dt) : total);
    const int x=pan_.pulse(cal_.pan_neutral,cal_.pan_sign);
    if (stage_==Phase::Pan) {
        if (now-phase_at_<100) return {true,x,0};
        stage_=Phase::Both;
        dt=0;
    }
    tilt_.advance(dt,total-std::abs(pan_.position-before));
    if (pan_.moving() || tilt_.moving()) still_=false;
    else if (!still_) { still_=true; still_at_=now; }
    else if (now-still_at_>=300) { stop(); return {}; }
    return {true,x,tilt_.pulse(cal_.tilt_neutral,cal_.tilt_sign)};
}
}
