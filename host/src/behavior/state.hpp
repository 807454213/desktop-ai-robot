#pragma once
#include "app/platform.hpp"
#include "protocol/frame.hpp"
#include <optional>

namespace robot {
enum class Mode : uint8_t { Home, Office, Meeting };
enum class Emotion : uint8_t { Sleeping, Quiet, Curious, Happy, Listening };
struct Policy {
    Mode mode{};
    uint8_t fps{};
    bool sound{}, motion{}, audio{}, identify{};
    bool operator==(const Policy&) const = default;
    wire::Bytes bytes() const;
};
struct Target { int pan, tilt; };
class Behavior {
    Mode mode_=Mode::Home;
    bool online_{}, private_{true}, locked_{}, suspended_{}, low_{}, stopped_{};
    bool speaking_{}, listening_{};
    uint8_t level_{};
    Millis last_face_{}, high_since_{}, low_since_{}, saver_at_{}, last_sample_{};
    bool saver_{};
    void quiet();
public:
    void mode(Mode m);
    Mode mode() const { return mode_; }
    void connect(bool privacy, bool low);
    void disconnect();
    void lock(bool v);
    void sleep(bool v);
    void privacy(bool v);
    void low_power(bool v) { low_=v; }
    void stop();
    void resume() { stopped_=false; }
    bool blocked() const;
    bool may_connect() const { return !locked_ && !suspended_; }
    bool private_mode() const { return private_; }
    bool listening() const { return listening_; }
    bool listen(Millis now);
    void end_voice() { listening_=false; }
    void speaking(bool value) { speaking_=value; }
    void seen(Millis now) { if(!blocked()) last_face_=now; }
    Policy policy(Millis now) const;
    Emotion emotion(Millis now) const;
    uint8_t level() const { return level_; }
    Usage budget(Millis now, bool identifying) const;
    void observe(Millis now, Usage u, bool identifying, bool saver);
    std::optional<Target> track(Millis now, float cx, float cy, Target current={}) const;
};
}
