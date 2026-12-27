#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include "../../../shared/wifi_profile.hpp"

namespace device {
using Ms = uint64_t;
using View = std::span<const uint8_t>;
constexpr unsigned jpeg_max = 128 * 1024, pcm_length = 640;
constexpr Ms lease_ms = 300, heartbeat_ms = 3000;
enum class Type : uint8_t { Hello=1, Caps, Time, State, Set, Event, Ack, Ping, Jpeg, Pcm, Error, Play, Playback, Wifi, Service, Update };
// Type 12 = LE16 stream, LE16 index|last, 320 LE16 mono samples at 16 kHz.
// Type 13 = LE16 stream, LE16 blocks consumed (or one terminal result).
constexpr uint16_t play_last=0x8000, play_cancel=0xffff, play_done=0xffff, play_failed=0xfffe;
constexpr unsigned play_limit=1500, play_window=10;
enum class Op : uint8_t { Stop=1, Policy, Track, Status, Text, Timer, Alarm, Identity, Emotion, Schedule };
enum class Event : uint8_t { Talk=1, End, Stop, PrivacyOn, PrivacyOff, Confirm, Status, Home, Ask };
enum Bits : uint8_t { Privacy=1, LowPower=2, StatusPage=4, UsbValid=8, Running=16, HasSpeaker=32, SoundBusy=64, WifiSetup=128 };
enum class Link : uint8_t { None, Tcp, Cdc };
using Header = std::array<uint8_t,24>;

inline uint16_t u16(const uint8_t* b) { return uint16_t(b[0] | uint16_t(b[1]) << 8); }
inline uint32_t u32(const uint8_t* b) { return u16(b) | uint32_t(u16(b+2)) << 16; }
inline void put16(uint8_t* b, uint16_t x) { b[0]=uint8_t(x); b[1]=uint8_t(x>>8); }
inline void put32(uint8_t* b, uint32_t x) { put16(b,uint16_t(x)); put16(b+2,uint16_t(x>>16)); }

struct Frame {
    Type type;
    uint32_t gen, seq;
    View data; // valid only while handling this frame
};
bool make_header(Header& h, Type type, uint32_t gen, uint32_t seq, Ms now, size_t len);
bool valid_command(View b);
class Parser {
    // Playback is the only inbound media. Refuse oversized frames before reading the body.
    std::array<uint8_t,24+4+pcm_length> bytes_{};
    size_t used_{}, want_{24};
    bool poisoned_{};
    bool header();
    bool valid() const;
public:
    ~Parser(){provisioning::wipe(bytes_);}
    template<class Handler>
    bool feed(View in, Handler&& handle) {
        if (poisoned_) return false;
        while (!in.empty()) {
            size_t n = std::min(want_-used_, in.size());
            std::memcpy(bytes_.data()+used_, in.data(), n);
            in=in.subspan(n);
            used_+=n;
            if (used_ < want_) continue;
            if (want_==24 && !header()) { poisoned_=true; return false; }
            if (used_ < want_) continue;
            const Frame frame{Type(bytes_[3]),u32(&bytes_[8]),u32(&bytes_[12]),
                              View(bytes_).subspan(24, want_-24)};
            const bool ok=valid() && handle(frame);
            if(frame.type==Type::Wifi) provisioning::wipe(std::span(bytes_).first(want_));
            if (!ok) { poisoned_=true; return false; }
            used_=0;
            want_=24;
        }
        return true;
    }
};
}
