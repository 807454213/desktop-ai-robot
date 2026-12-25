#pragma once
#include "audio/audio.hpp"
#include <objidl.h>
#include <wrl/client.h>
#include <optional>

namespace robot::audio {
// One currently authorized phrase. Neither PCM nor pending frames survive a reconnect.
class Playback {
    Speaker voice_;
    Microsoft::WRL::ComPtr<IStream> bytes_;
    wire::Bytes pcm_;
    uint16_t stream_{}, sent_{}, consumed_{}, count_{};
    Millis deadline_{};
    bool extract();
    bool prepare(size_t n);
public:
    ~Playback() { cancel(); }
    enum class Result { Idle, Busy, Done, Failed };
    bool start(std::wstring text,Millis now);
    bool start_pcm(wire::Bytes samples,Millis now);
    std::optional<wire::Bytes> next(Millis now);
    Result progress(wire::View data,Millis now);
    wire::Bytes abort_packet() const;
    void cancel();
    void reset() { cancel(); stream_=0; }
    bool active() const { return deadline_!=0; }
    uint16_t sent() const { return sent_; }
};
}
