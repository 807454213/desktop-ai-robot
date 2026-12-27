#pragma once
#include "desktop/speech.hpp"

namespace robot::desktop {
namespace detail {
enum class HttpKind { Default, SpeechJson, SpeechSse };
struct Transfer;
}
bool safe_url(const std::wstring& url);
std::string question_json(const Cloud& c,const std::string& text,const std::string& jpeg,
    const std::vector<std::pair<std::string,std::string>>& history);
std::string short_answer(const std::string& body);
std::string temperature(const std::string& body);
// One outstanding operation per object. Completion callbacks publish state;
// only the connection thread drives WinHTTP or dispatches a completed reply.
class Http final:public VoiceExchange {
    using Kind=detail::HttpKind;
    VoiceStatus outcome_{VoiceStatus::Network};
    detail::Transfer* request_{};
    bool start(const std::wstring& url,std::string body,std::string token,Kind kind=Kind::Default);
public:
    Http()=default;
    ~Http() override;
    Http(const Http&)=delete;
    bool active() const {return request_!=nullptr;}
    bool ask(Store& store,const Settings& prefs,const std::string& text,const std::string& jpeg={},
             const std::vector<std::pair<std::string,std::string>>& history={});
    bool weather(const std::wstring& url);
    bool speech(VoicePost& request);
    VoiceStatus status() const override {return outcome_;}
    std::optional<std::string> poll(Millis now) override;
    void cancel();
};
}
