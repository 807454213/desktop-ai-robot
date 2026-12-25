#pragma once
#include "core/wire.hpp"
#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "esp_attr.h"
#define AUDIO_IRAM IRAM_ATTR
#else
#define AUDIO_IRAM
#endif

namespace device {
// The control/session mutex serializes producers. Only the 16 kHz ISR consumes.
// The ISR touches internal RAM only; neither conversion nor packet work is in it.
class Playback {
public:
    static constexpr unsigned samples=pcm_length/2, capacity=12;
    static constexpr uint8_t silence=128;
    static_assert(capacity>play_window);
    static constexpr uint8_t duty(int16_t s) {
        return uint8_t(silence+(int(s)*114)/32768);
    }
    // The board calls this at startup and after applying each requested pin state.
    // Acknowledges successful driver writes only (no electrical readback).
    void outputs_applied(bool carrier, bool enabled, Ms at);
    bool busy(Ms now) const { return active() || driven_ || now<quiet_until_; }
    bool needs_carrier() const { return phase_==Phase::Bias || amp(); }
    void reset();
    void abort(Ms now);
    void cue(Ms now, bool alarm);
    void tick(Ms now);
    bool receive(View frame, Ms now, bool allowed);
    bool report(std::array<uint8_t,4>& data);
    bool active() const { return phase_!=Phase::Idle; }
    bool speech() const { return active() && id_!=0; }
    bool amp() const { return phase_==Phase::Warm || phase_==Phase::Run; }
    bool running() const { return phase_==Phase::Run; }
    uint8_t AUDIO_IRAM sample();
private:
    enum class Phase : uint8_t { Idle, Bias, Warm, Run, Tail };
    using Block=std::array<uint8_t,samples>;
    std::array<Block,capacity> blocks_{};
    Phase phase_{Phase::Idle};
    uint16_t id_{}, highest_{}, total_{}, consumed_{}, notice_id_{}, notice_{};
    Ms phase_at_{}, last_receive_{}, advanced_at_{};
    bool last_{}, success_{};
    bool attached_{}, waiting_{}, driven_{};
    Ms quiet_until_{};
    bool settled(Ms now, Ms duration) const {
        return !waiting_ && now>=phase_at_ && now-phase_at_>=duration;
    }
    // Shared exclusively with sample(). Publication follows a complete block copy.
    uint16_t ready_{}, read_{}, at_{};
    bool play_{}, underrun_{};
#ifdef ESP_PLATFORM
    portMUX_TYPE mux_=portMUX_INITIALIZER_UNLOCKED;
#endif
    void enter();
    void leave();
    void begin(uint16_t id, Ms now);
    void finish(bool success, Ms now);
    bool append(const Block& block);
};
}
#undef AUDIO_IRAM
