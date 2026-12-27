#pragma once
#include "core/motion.hpp"
#include "core/playback.hpp"

namespace device {
enum class Mode : uint8_t { Home, Office, Meeting };
enum class Mood : uint8_t { Sleeping, Quiet, Curious, Happy, Listening };
enum class Key : uint8_t { None, Single, Double, Hold, Ask, Release };
class Button {
    bool raw_{}, down_{}, held_{}, pending_{};
    Ms since_{}, press_{}, released_{};
public:
    Key poll(bool pressed, Ms now);
    bool released() const { return !raw_ && !down_ && !pending_; }
};

struct UserPrefs {
    uint16_t alarm{0xffff};
    bool muted{};
    Mode mode{Mode::Home};
    bool operator==(const UserPrefs&) const = default;
};
// Local display substates. Do not extend the wire enum or infer battery charge from USB.
enum class Look : uint8_t { Normal, Wake, Think, Speak, Drowsy, Surprise, Shy, Unsure,
                            Sad, Cross, Proud, Cheer, Celebrate };
struct Screen {
    Look look{};
    Link link{};
    Mood mood{Mood::Quiet};
    Mode mode{};
    bool muted{}, privacy{}, low{}, status{}, talking{}, identified{}, notice{}, unknown_adc{};
    int code{-1}, minutes{-1}, seconds_left{-1}, cpu{-1}, ram{-1}, mv{};
    int gaze_x{}, gaze_y{};
    uint32_t ip{};
    uint8_t pattern{}, reset{};
    unsigned drops{};
    std::array<char,512> text{};
    Ms text_age{};
};
struct Media {
    uint32_t generation{}, epoch{};
    uint8_t fps{};
    bool recording{}, identify{};
    bool allows(Type t) const { return generation && ((t==Type::Jpeg && fps) || (t==Type::Pcm && recording)); }
};
struct Input {
    Ms now;
    int run_mv; // zero when calibration or conversion failed
    bool usb, privacy, pressed;
};
struct Output {
    Drive drive;
    bool cue, sleep;
};
struct Snapshot {
    std::array<uint8_t,8> bytes;
    bool operator==(const Snapshot&) const = default;
};

// Owned by the control task. Network and UI take short, serialized snapshots only.
class Control {
    Motion motion_;
    Playback sound_;
    bool sound_available_{true}, cue_edge_{}, alarm_pending_{};
    Button button_;
    int offset_;
    UserPrefs user_{};
    bool physical_{true}, fault_{}, opening_{}, usb_{}, low_{true}, droop_{};
    bool status_{}, talking_{}, identified_{}, suspended_{};
    uint8_t fps_{}, policy_{}, pattern_{};
    Ms pattern_until_{}, local_until_{},wake_until_{},think_until_{},recognition_until_{};
    Ms mood_at_{};
    bool panel_enabled_{};
    uint8_t reset_{};
    unsigned drops_{};
    uint32_t live_{}, retired_{}, epoch_{1}, ip_{};
    Link owner_{Link::None};
    Mood mood_{Mood::Quiet};
    Ms tick_at_{}, open_at_{}, last_rx_{}, low_at_{}, talk_at_{}, hint_until_{}, ring_until_{};
    int cpu_{-1}, ram_{-1}, gaze_x_{}, gaze_y_{};
    uint64_t time_base_{}, previous_minute_{}, alarm_day_{UINT64_MAX};
    Ms synced_at_{}, timer_until_{}, text_at_{};
    std::array<char,512> answer_{}, schedule_{};
    std::array<Event,8> events_{};
    unsigned first_{}, count_{};
    int pair_code_{-1};
    Ms pair_until_{};
    bool confirm_{}, allow_key_{}, code_shown_{}, stop_pending_{};
    void push(Event e);
    void key(Key event, Ms now);
    void privacy_change(bool on);
    void end_voice();
    void media_reset();
    void clock_tick(Ms now);
    void apply(View data, Ms now);
    bool movable() const;
    uint64_t local_minute(Ms now) const;
public:
    explicit Control(Calibration cal={}, int offset=480) : motion_(cal), offset_(offset) {}
    Playback& sound() { return sound_; }
    void speaker_ready(bool value) { sound_available_=value; if (!value) sound_.reset(); }
    bool privacy() const { return physical_ || fault_; }
    bool usb() const { return usb_; }
    bool open() const { return !physical_ && !fault_; }
    bool low() const { return low_; }
    bool pairing() const { return pair_code_>=0; }
    bool confirming() const { return pairing() && confirm_; }
    bool begin_pair(unsigned code, Ms now);
    void cancel_pair();
    void code_shown(int value) { if (pairing() && value==pair_code_) code_shown_=true; }
    void sensor_fault();
    void inhibit() { motion_.stop(); }
    void boot_reason(uint8_t code) { reset_=code; }
    void ip(uint32_t value) { ip_=value; } // host byte order
    void restore(UserPrefs p);
    UserPrefs preferences() const { return user_; }
    bool bind(Link link, uint32_t gen, Ms now);
    bool current(Link link, uint32_t gen) const { return gen && live_==gen && link==owner_; }
    bool reusable(uint32_t gen) const { return gen && gen!=live_ && gen!=retired_; }
    void offline();
    void lost(Link link, uint32_t gen);
    void touch(Ms now) { last_rx_=now; }
    bool handle(const Frame& f, Ms now);
    Output tick(Input in);
    void sync(uint64_t utc, Ms now);
    uint64_t utc(Ms now) const;
    Snapshot snapshot() const;
    uint32_t address() const {return ip_;}
    void allow_panel_test(bool enabled) { panel_enabled_=enabled; if(!enabled) local_until_=pattern_until_=0; }
    uint8_t panel_test(uint8_t code,Ms now);
    void quiet_update(){media_reset();sound_.reset();alarm_pending_=false;}
    bool pop(Event& e);
    Media media() const;
    Screen screen(Ms now) const;
};
}
