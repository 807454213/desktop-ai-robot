#include "desktop/speech.hpp"
#include "audio/cloud.hpp"

namespace robot::desktop {
std::wstring speech_endpoint(std::string_view workspace,bool synthesis) {
    if(!valid_workspace(workspace)) throw std::invalid_argument("invalid workspace");
    std::wstring url=L"https://";
    url+=workspace.empty()?L"dashscope.aliyuncs.com":wide(workspace)+L".cn-beijing.maas.aliyuncs.com";
    return url+(synthesis?L"/api/v1/services/aigc/multimodal-generation/generation":
                        L"/compatible-mode/v1/chat/completions");
}
VoiceStatus SpeechService::start(Store& store,const Settings& prefs,bool synth,std::string body) {
    VoicePost request{synth,speech_endpoint(prefs.speech.workspace,synth),std::move(body),{}};
    if(active()) return VoiceStatus::Disabled;
    switch(store.claim_speech(prefs,synth,request.token)) {
    case Store::SpeechPermit::Disabled: return VoiceStatus::Disabled;
    case Store::SpeechPermit::Quota: return VoiceStatus::Limit;
    case Store::SpeechPermit::KeyMissing: return VoiceStatus::Key;
    case Store::SpeechPermit::Granted: break;
    }
    synthesis_=synth;
    deadline_=now_ms()+(synth?12000:8000);
    exchange_=post_voice(request);
    return exchange_?VoiceStatus::Ok:VoiceStatus::Network;
}
VoiceStatus SpeechService::recognize(Store& store,const Settings& prefs,wire::View pcm) try {
    if(!prefs.speech.recognize || prefs.mode==Mode::Meeting || pcm.empty()) return VoiceStatus::Disabled;
    return start(store,prefs,false,audio::cloud::asr_request(pcm));
} catch(...) {return VoiceStatus::Network;}
VoiceStatus SpeechService::synthesize(Store& store,const Settings& prefs,const std::string& text) try {
    if(!prefs.speech.synthesize || !prefs.tts || prefs.mode!=Mode::Home || text.empty()) return VoiceStatus::Disabled;
    return start(store,prefs,true,audio::cloud::tts_request(wide(text)));
} catch(...) {return VoiceStatus::Network;}
std::optional<SpeechService::Reply> SpeechService::poll(Millis now) {
    if(!active()) return {};
    Reply r; r.synthesis=synthesis_;
    std::optional<std::string> response;
    try {
        if(now<deadline_) {
            response=exchange_->poll(now);
            if(!response) return {};
            r.status=exchange_->status();
        } else r.status=VoiceStatus::Network;
    } catch(...) {r.status=VoiceStatus::Network;}
    cancel();
    try {
        if(r.status==VoiceStatus::Ok) {
            if(!response || response->empty()) r.status=VoiceStatus::BadResponse;
            else if(r.synthesis) r.pcm=audio::cloud::speech(*response);
            else r.text=audio::cloud::transcript(*response);
        }
    } catch(...) { r.status=VoiceStatus::BadResponse; }
    if(response) wipe(*response);
    return r;
}
}
