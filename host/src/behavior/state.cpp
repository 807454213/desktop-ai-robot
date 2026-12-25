#include "behavior/state.hpp"
#include <algorithm>
#include <cmath>

namespace robot {
wire::Bytes Policy::bytes() const {
    return {uint8_t(wire::Op::Policy),uint8_t(mode),fps,
            uint8_t(unsigned(sound) | (motion<<1) | (audio<<2) | (identify<<3))};
}
void Behavior::quiet() { speaking_=listening_=false; last_face_=0; }
void Behavior::mode(Mode m) { if(m!=mode_) quiet(); mode_=m; }
void Behavior::connect(bool privacy, bool low) {
    quiet(); online_=true; private_=privacy; low_=low; stopped_=false;
}
void Behavior::disconnect() { online_=false; private_=true; quiet(); }
void Behavior::lock(bool v) { locked_=v; if(v) quiet(); }
void Behavior::sleep(bool v) { suspended_=v; if(v) quiet(); }
void Behavior::privacy(bool v) { private_=v; if(v) quiet(); }
void Behavior::stop() { stopped_=true; quiet(); }
bool Behavior::blocked() const {
    return !online_ || !may_connect() || mode_==Mode::Meeting || private_ || stopped_ || level_>=4;
}
bool Behavior::listen(Millis now) {
    if(!policy(now).audio || speaking_ || listening_) return false;
    listening_=true; return true;
}
Policy Behavior::policy(Millis now) const {
    Policy p{mode_};
    if(blocked()) return p;
    p.sound=mode_==Mode::Home;
    p.audio=!speaking_;
    p.motion=p.sound && !low_ && !listening_ && !speaking_;
    const bool active=p.motion && last_face_ && now-last_face_<2500;
    p.fps=(listening_ || speaking_) ? 0 : !active ? 1 : level_>=3 ? 1 : level_>=2 ? 2 : 5;
    p.identify=active && level_==0;
    return p;
}
Emotion Behavior::emotion(Millis now) const {
    if(blocked()) return Emotion::Sleeping;
    if(listening_) return Emotion::Listening;
    if(speaking_) return Emotion::Happy;
    if(policy(now).motion && last_face_ && now-last_face_<2500) return Emotion::Curious;
    return Emotion::Quiet;
}
Usage Behavior::budget(Millis now, bool identifying) const {
    if(blocked()) return {0.2,40};
    if(listening_) return {8,256};
    if(identifying) return {6,224};
    if(policy(now).fps>1) return {3,128};
    return {0.5,64};
}
void Behavior::observe(Millis now, Usage u, bool identifying, bool saver) {
    const auto limit=budget(now,identifying);
    if(last_sample_ && now-last_sample_>6000) high_since_=low_since_=0;
    last_sample_=now;
    if(saver) {
        if(!saver_ || now-saver_at_>=15000) {
            if(level_<4) ++level_;
            saver_at_=now;
        }
        high_since_=low_since_=0;
    } else if(u.cpu>limit.cpu || u.private_mib>limit.private_mib) {
        low_since_=0;
        if(!high_since_) high_since_=now;
        if(now-high_since_>=15000) {
            if(level_<4) ++level_;
            high_since_=now;
        }
    } else {
        high_since_=0;
        if(!low_since_) low_since_=now;
        if(level_ && now-low_since_>=60000) { --level_; low_since_=now; }
    }
    saver_=saver;
    if(level_==4) quiet();
}
std::optional<Target> Behavior::track(Millis now,float cx,float cy,Target current) const {
    if(!policy(now).motion || !std::isfinite(cx) || !std::isfinite(cy)) return {};
    const float x=std::clamp(cx,0.f,1.f)-0.5f, y=0.5f-std::clamp(cy,0.f,1.f);
    return Target{std::clamp(current.pan+int(std::lround(x*6000)),-6000,6000),
                  std::clamp(current.tilt+int(std::lround(y*4000)),-2000,3000)};
}
}
