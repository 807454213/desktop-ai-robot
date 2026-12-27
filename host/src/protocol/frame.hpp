#pragma once
#include <cstdint>
#include <array>
#include <functional>
#include <span>
#include "../../../shared/wifi_profile.hpp"
#include <string_view>
#include <vector>
#include <stdexcept>

namespace robot::wire {
using Bytes = std::vector<uint8_t>;
using View = std::span<const uint8_t>;
using Ms = uint64_t;
inline constexpr size_t header_size = 24, jpeg_max = 128*1024, pcm_size = 640;
inline constexpr uint16_t magic = 0x4252; // "RB" on the wire
inline constexpr uint8_t version = 1;
inline constexpr Ms lease_ms = 300, heartbeat_timeout = 3000;
enum class Type : uint8_t { Hello=1, Caps, Time, State, Set, Event, Ack, Ping, Jpeg, Pcm, Error, Play, Playback, Wifi, Service, Update };
// Type 12 = LE16 stream, LE16 index|last, 320 LE16 mono samples at 16 kHz.
// Type 13 = LE16 stream, LE16 blocks consumed (or one terminal result).
constexpr uint16_t play_last=0x8000, play_cancel=0xffff, play_done=0xffff, play_failed=0xfffe;
constexpr unsigned play_limit=1500, play_window=10;
enum class Op : uint8_t {
    Stop=1, Policy, Track, Status, Text, Timer, Alarm, Identity, Emotion, Schedule
};
enum class Event : uint8_t { Talk=1, End, Stop, PrivacyOn, PrivacyOff, Confirm, Status, Home, Ask };
enum StateBit : uint8_t { Privacy=1, LowPower=2, StatusPage=4, UsbValid=8, Running=16, HasSpeaker=32, SoundBusy=64, WifiSetup=128 };
struct Error : std::runtime_error { using std::runtime_error::runtime_error; };

uint16_t le16(View b, size_t at);
uint32_t le32(View b, size_t at);
void put16(Bytes& b, size_t at, uint16_t x);
void put32(Bytes& b, size_t at, uint32_t x);

struct Frame {
    Type type{};
    uint32_t generation{}, seq{}, mono_ms{};
    Bytes data;
    uint16_t flags{};
};
Bytes encode(const Frame& frame);

// A malformed length poisons the connection. Never scan media for the next magic.
class Decoder {
    std::array<uint8_t, header_size> header_{};
    size_t used_{};
    Frame frame_;
public:
    using Receiver = std::function<void(Frame&&)>;
    void feed(View input, const Receiver& accept);
};

class Session {
    uint32_t generation_, received_{}, sent_{};
public:
    explicit Session(uint32_t generation);
    uint32_t generation() const { return generation_; }
    bool accept(const Frame& frame);
    Frame make(Type type, Ms now, Bytes data = {});
};
Bytes text(Op op, std::string_view utf8);
Bytes number(Op op, uint32_t n);
Bytes track(int pan, int tilt);  // signed hundredths of a degree
Bytes ack(uint32_t seq);
Bytes time_sync(int64_t utc_seconds);

// Receiver-side rule shared with the local virtual device. No remote clock arithmetic.
class MotionLease {
    uint32_t owner_{};
    Ms until_{};
public:
    void stop() { owner_=0; until_=0; }
    void update(uint32_t generation, Ms received) { owner_=generation; until_=received+lease_ms; }
    bool active(uint32_t generation, Ms now) const {
        return owner_ && owner_==generation && now<until_;
    }
};
}
