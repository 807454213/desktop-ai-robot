#pragma once
#include "desktop/store.hpp"
#include <memory>

namespace robot::desktop {
enum class VoiceStatus { Ok, Disabled, Limit, Key, Network, BadResponse, Throttled };
struct VoicePost {
    bool synthesis{};
    std::wstring url;
    std::string body,token;
    ~VoicePost() {wipe(body);wipe(token);}
};
class VoiceExchange {
public:
    virtual ~VoiceExchange()=default;
    virtual std::optional<std::string> poll(Millis now)=0;
    virtual VoiceStatus status() const=0;
};
// This is the only cloud I/O boundary. The portable program links WinHTTP only.
std::unique_ptr<VoiceExchange> post_voice(VoicePost&);
std::wstring speech_endpoint(std::string_view workspace,bool synthesis);

class SpeechService {
    std::unique_ptr<VoiceExchange> exchange_;
    bool synthesis_{};
    Millis deadline_{};
    VoiceStatus start(Store&,const Settings&,bool,std::string body);
public:
    struct Reply {
        VoiceStatus status=VoiceStatus::Ok;
        bool synthesis{};
        std::string text;
        wire::Bytes pcm;
    };
    bool active() const {return exchange_!=nullptr;}
    bool synthesizing() const {return active() && synthesis_;}
    VoiceStatus recognize(Store&,const Settings&,wire::View pcm);
    VoiceStatus synthesize(Store&,const Settings&,const std::string& text);
    std::optional<Reply> poll(Millis now);
    void cancel() {exchange_.reset();deadline_=0;}
};
}
