#pragma once
#include "audio/audio.hpp"

namespace robot::audio::cloud {
// 20 ms PCM16 at 16 kHz, one authenticated push-to-talk turn. No pre-roll.
constexpr size_t max_input=15*50*wire::pcm_size;
constexpr size_t max_tts_body=3*1024*1024;
constexpr size_t max_output=wire::play_limit*wire::pcm_size;

class Capture {
    wire::Bytes pcm_;
    bool audible_{};
public:
    ~Capture(){clear();}
    Capture()=default;
    Capture(const Capture&)=delete;
    bool append(wire::View);
    void clear();
    bool audible() const {return audible_;}
    wire::View samples() const {return pcm_;}
};
std::string asr_request(wire::View pcm);
std::string tts_request(std::wstring text);
std::string transcript(std::string_view json);
wire::Bytes speech(std::string_view sse);   // complete, filtered 16 kHz PCM16
void clear(wire::Bytes&) noexcept;
}
