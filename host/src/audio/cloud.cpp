#include "audio/cloud.hpp"
#include <mbedtls/base64.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace robot::audio::cloud {
namespace {
using wire::Bytes;
using wire::View;
using Json=nlohmann::json;
void require(bool ok) {
    if(!ok) throw std::invalid_argument("invalid speech data");
}
struct Erase {
    Bytes& b;
    ~Erase() { clear(b); }
};
Json parse(std::string_view s) {
    auto j=Json::parse(s,[](int depth,Json::parse_event_t,Json&) {
        require(depth<16); return true;
    });
    require(j.is_object() && (!j.contains("error") || j.at("error").is_null()) &&
            (!j.contains("code") || j.at("code").is_null() || j.at("code")=="") &&
            j.value("status_code",200)==200);
    return j;
}
constexpr size_t max_source=max_output*3/2;
void decode(std::string_view part,Bytes& out) {
    require(!part.empty() && part.size()%4==0 && part.size()<=4*((max_source+2)/3));
    size_t pad=part.ends_with("==")?2:part.ends_with("=")?1:0;
    const size_t n=part.size()/4*3-pad, at=out.size();
    require(n<=max_source-at && part.find_first_of(" \r\n\t") == part.npos);
    out.resize(at+n);
    size_t produced{};
    require(!mbedtls_base64_decode(out.data()+at,n,&produced,
                    reinterpret_cast<const uint8_t*>(part.data()),part.size()) && produced==n);
}

// Exact 2/3 sample-rate conversion. For output samples 2k,2k+1 the source
// centres are 3k and 3k+1.5. Windowed sinc suppresses aliases above 8 kHz.
constexpr int radius=28;
using Kernel=std::array<double,2*radius+1>;
Kernel kernel(double offset) {
    constexpr double pi=std::numbers::pi;
    constexpr double fc=6900./24000.;
    Kernel h{};
    double total=0;
    for(int i=-radius;i<=radius;++i) {
        double x=i-offset;
        double a=pi*x/(radius+1);
        double window=.42+.5*std::cos(a)+.08*std::cos(2*a);
        double sinc=x==0?2*fc:std::sin(2*pi*fc*x)/(pi*x);
        total+=h[i+radius]=window*sinc;
    }
    for(auto& v:h) v/=total;
    return h;
}
Bytes resample(View pcm) {
    require(pcm.size()>=32 && pcm.size()%2==0 && pcm.size()<=max_source);
    require(memcmp(pcm.data(),"RIFF",4)!=0 && memcmp(pcm.data(),"OggS",4)!=0 &&
            memcmp(pcm.data(),"ID3",3)!=0);
    static const Kernel taps[]={kernel(0),kernel(.5)};
    const int n=int(pcm.size()/2),m=n*2/3;
    Bytes output(size_t(m)*2);
    for(int k=0;k<m;++k) {
        const int i=k*3/2;
        const auto& h=taps[k&1];
        double value=0;
        for(int j=std::max(-radius,-i);j<=std::min(radius,n-1-i);++j) {
            auto p=pcm.data()+size_t(i+j)*2;
            value+=h[j+radius]*int16_t(uint16_t(p[0])|(uint16_t(p[1])<<8));
        }
        wire::put16(output,size_t(k)*2,uint16_t(std::clamp(std::lround(value),-32768L,32767L)));
    }
    return output;
}
}
void clear(Bytes& b) noexcept {
    if(!b.empty()) SecureZeroMemory(b.data(),b.size());
    Bytes().swap(b);
}
void Capture::clear() { cloud::clear(pcm_); audible_=false; }
bool Capture::append(View pcm) {
    if(pcm.size()!=wire::pcm_size || pcm_.size()>max_input-pcm.size()) {clear();return false;}
    if(pcm_.empty()) pcm_.reserve(max_input);
    pcm_.insert(pcm_.end(),pcm.begin(),pcm.end());
    if(!audible_) {
        for(size_t i=0;i<pcm.size();i+=2)
            if(std::abs(int(int16_t(wire::le16(pcm,i))))>=32) {audible_=true; break;}
    }
    return true;
}
std::string asr_request(View pcm) {
    require(!pcm.empty() && pcm.size()%wire::pcm_size==0 && pcm.size()<=max_input);
    Bytes wav(44+pcm.size()); Erase erase{wav};
    memcpy(wav.data(),"RIFF",4); wire::put32(wav,4,uint32_t(wav.size()-8));
    memcpy(wav.data()+8,"WAVEfmt ",8);wire::put32(wav,16,16);
    wire::put16(wav,20,1);wire::put16(wav,22,1);
    wire::put32(wav,24,16000);wire::put32(wav,28,32000);
    wire::put16(wav,32,2);wire::put16(wav,34,16);
    memcpy(wav.data()+36,"data",4);wire::put32(wav,40,uint32_t(pcm.size()));
    memcpy(wav.data()+44,pcm.data(),pcm.size());
    // Only the encoded bytes vary. Avoid making a second copy in a JSON tree.
    constexpr std::string_view prefix=R"({"model":"qwen3-asr-flash","stream":false,"asr_options":{"language":"zh","enable_itn":false},"messages":[{"role":"user","content":[{"type":"input_audio","input_audio":{"data":"data:audio/wav;base64,)";
    constexpr std::string_view suffix=R"("}}]}]})";
    const size_t n=4*((wav.size()+2)/3);
    std::string body(prefix.size()+n+suffix.size(),'\0');
    memcpy(body.data(),prefix.data(),prefix.size());
    size_t written{};
    require(!mbedtls_base64_encode(reinterpret_cast<uint8_t*>(body.data()+prefix.size()),n+1,
                                    &written,wav.data(),wav.size()) && written==n);
    memcpy(body.data()+prefix.size()+n,suffix.data(),suffix.size());
    return body;
}
std::string tts_request(std::wstring text) {
    require(!text.empty() && text.find(L'\0')==text.npos);
    if(text.size()>90) {
        text.resize(89);
        if(IS_HIGH_SURROGATE(text.back())) text.pop_back();
        text+=L"…";
    }
    return Json{{"model","qwen3-tts-flash"},
                {"input",{{"text",narrow(text)},{"voice","Cherry"},{"language_type","Chinese"}}}}.dump();
}
std::string transcript(std::string_view response) {
    require(response.size()<=65536);
    const auto doc=parse(response);
    const auto& choices=doc.at("choices");
    require(choices.is_array() && choices.size()==1);
    const auto& c=choices.at(0);
    require(c.at("finish_reason")=="stop" && c.at("message").at("role")=="assistant");
    auto s=c.at("message").at("content").get<std::string>();
    require(s.size()<=1024 && std::none_of(s.begin(),s.end(),[](unsigned char ch){return ch<32;}));
    return s;
}
Bytes speech(std::string_view body) {
    require(!body.empty() && body.size()<=max_tts_body);
    Bytes pcm; Erase erase{pcm};
    bool stopped=false,done=false;
    std::string event;
    std::string run;
    unsigned count{};
    auto accept=[&] {
        if(event.empty()) return;
        require(!done && ++count<=2048);
        if(event=="[DONE]") { require(stopped);done=true;wipe(event);return; }
        require(!stopped);
        auto j=parse(event);wipe(event);
        const auto& output=j.at("output");
        const auto& reason=output.at("finish_reason");
        require(reason.is_null() || reason=="null" || reason=="stop");
        if(j.contains("request_id")) {
            auto id=j.at("request_id").get<std::string>();
            require(id.size()<=128 && (run.empty() || run==id));
            run=std::move(id);
        }
        stopped=reason=="stop";
        auto& audio=j.at("output").at("audio");
        require(audio.is_object());
        if(audio.contains("data") && !audio.at("data").is_null()) {
            auto& b64=audio.at("data").get_ref<std::string&>();
            if(!b64.empty()) decode(b64,pcm);
            wipe(b64);
        }
        // Never fetch the signed URL in the final event, even on an empty reply.
    };
    while(!body.empty()) {
        auto e=body.find_first_of("\r\n");
        auto line=body.substr(0,e);
        if(e==body.npos) body={};
        else {
            size_t skip=e+1;
            if(body[e]=='\r' && skip<body.size() && body[skip]=='\n') ++skip;
            body.remove_prefix(skip);
        }
        if(line.empty()) {accept();continue;}
        if(line.starts_with(':') || line.starts_with("id:") || line.starts_with("retry:")) continue;
        if(line.starts_with("event:")) {
            line.remove_prefix(6);
            if(line.starts_with(' ')) line.remove_prefix(1);
            require(line=="result" || line=="message"); continue;
        }
        require(line.starts_with("data:"));
        line.remove_prefix(5);
        if(line.starts_with(' ')) line.remove_prefix(1);
        if(!event.empty()) event.push_back('\n');
        event.append(line);
    }
    accept(); require(stopped);
    return resample(pcm);
}
}
