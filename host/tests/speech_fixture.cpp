// Linked into the isolated test executable only. No socket, real key or provider account.
// Match requests against the synthetic inputs made by SpeechSim. Return the documented
// JSON/SSE shapes, including a final signed URL placeholder that must never be fetched.
#include "desktop/speech.hpp"
#include "audio/cloud.hpp"
#include <fstream>
#include <nlohmann/json.hpp>

namespace robot::desktop {
namespace {
std::string read(const wchar_t* name) {
    std::ifstream f(data_dir().parent_path()/name,std::ios::binary);
    if(!f) throw std::runtime_error("missing synthetic data");
    return {std::istreambuf_iterator<char>(f),std::istreambuf_iterator<char>()};
}
struct Reply final:VoiceExchange {
    std::string response;
    Millis at{};
    VoiceStatus code{VoiceStatus::Ok};
    VoiceStatus status() const override {return code;}
    std::optional<std::string> poll(Millis now) override {
        if(now<at) return {};
        return std::move(response);
    }
};
}
std::unique_ptr<VoiceExchange> post_voice(VoicePost& request) {
    auto fail=[]() -> std::unique_ptr<VoiceExchange> {throw std::logic_error("speech request mismatch");};
    if(request.token!="TEST-ONLY-NEVER-A-KEY" || request.url!=speech_endpoint("llm-sim",request.synthesis))
        return fail();
    auto script=read(L"scenario");
    auto res=std::make_unique<Reply>();
    res->at=now_ms()+(script=="slow"?1200:script=="timeout"?30000:110);
    if(request.synthesis) {
        auto obj=nlohmann::json::parse(request.body);
        auto text=obj.at("input").at("text");
        if((text!="倒计时已设置" && text!="你好，我是你的桌面机器人。这是机身语音试播。") ||
           obj.at("input").at("voice")!="Cherry" || obj.at("model")!="qwen3-tts-flash") return fail();
        res->response=read(L"reply.sse");
        if(script=="broken") res->response.resize(res->response.size()/2);
    } else {
        auto raw=read(L"test-input.pcm");
        if(request.body!=audio::cloud::asr_request({reinterpret_cast<const uint8_t*>(raw.data()),raw.size()}))
            return fail();
        const auto text=script=="unknown"?"打开任意程序。":"倒计时五分钟。";
        res->response=std::string(R"({"choices":[{"index":0,"finish_reason":"stop","message":{"role":"assistant","content":")")+text+R"("}}]})";
        if(script=="auth") res->code=VoiceStatus::Key;
        if(script=="invalid") res->response="not-json";
    }
    std::ofstream f(data_dir().parent_path()/L"calls",std::ios::app);
    f<<(request.synthesis?'T':'A');
    return res;
}
}
