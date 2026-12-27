#pragma once
#include "app/platform.hpp"
#include "protocol/frame.hpp"
#include <memory>

struct ISpVoice;
namespace robot::audio {
enum class Action { Unknown, Status, Mute, Timer, Alarm, Calendar, Stop };
struct Command {
    Action action{Action::Unknown};
    uint32_t value{};
    bool operator==(const Command&) const =default;
};
Command route(std::wstring_view phrase);
class Speaker {
    ISpVoice* voice_{};
public:
    Speaker()=default;
    ~Speaker();
    Speaker(const Speaker&)=delete;
    bool speak(const std::wstring& text,IUnknown* sink,uint16_t language=0x0804);
    bool busy();
    void cancel();
};
bool local_recognizer();
class Transcriber {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    explicit Transcriber(const fs::path& models);
    ~Transcriber();
    bool loaded() const;
    bool streaming() const;
    void begin(Millis now);
    bool feed(wire::View pcm, Millis now); // true at the 15 s limit
    std::string finish(Millis now);
    void transcription_finished(Millis now);
    Millis expires_at() const;
    void expire(Millis now);
    void unload();
};
}
