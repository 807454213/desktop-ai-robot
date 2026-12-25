#include <winsock2.h>
#include "speech_data.hpp"
#include "audio/cloud.hpp"
#include "audio/playback.hpp"
#include "desktop/http.hpp"
#include "protocol/tls.hpp"
#include <nlohmann/json.hpp>
#include <numbers>
#include <cmath>

using namespace robot;
using namespace robot::test;
using namespace robot::wire;
using namespace robot::audio::cloud;
using namespace robot::desktop;
using Json=nlohmann::json;
namespace {
Bytes tone(int hz,size_t samples) {
    Bytes data(2*samples);
    for(size_t i=0;i<samples;++i) {
        auto v=int16_t(16000*std::sin((2*std::numbers::pi*hz/24000.)*i));
        put16(data,i*2,uint16_t(v));
    }
    return data;
}
double rms(View data) {
    double sum=0;
    for(size_t i=128;i<data.size()-128;i+=2) {
        double x=int16_t(le16(data,i));
        sum+=x*x;
    }
    return std::sqrt(sum/(data.size()/2-128));
}
void asr() {
    Capture capture;
    CHECK(capture.append(Bytes(pcm_size)) && !capture.audible());
    capture.clear();
    Bytes b(pcm_size,0x17);
    CHECK(capture.append(b) && capture.audible());
    auto input=Json::parse(asr_request(capture.samples()));
    CHECK(input.at("stream")==false && input.at("model")=="qwen3-asr-flash");
    CHECK(input.at("asr_options").at("language")=="zh" && input.at("asr_options").at("enable_itn")==false);
    auto& msg=input.at("messages").at(0);
    CHECK(msg.at("role")=="user" && msg.at("content").size()==1);
    auto uri=msg.at("content").at(0).at("input_audio").at("data").get<std::string>();
    CHECK(uri.starts_with("data:audio/wav;base64,"));
    uri.erase(0,uri.find(',')+1);
    DWORD size=1024;Bytes wav(size);
    CHECK(CryptStringToBinaryA(uri.c_str(),DWORD(uri.size()),CRYPT_STRING_BASE64,wav.data(),&size,nullptr,nullptr));
    CHECK(size==44+pcm_size && !memcmp(wav.data(),"RIFF",4) && le32(wav,4)==size-8 &&
          !memcmp(wav.data()+8,"WAVEfmt ",8) && le16(wav,20)==1 && le16(wav,22)==1);
    CHECK(le32(wav,24)==16000 && le32(wav,28)==32000 && le16(wav,32)==2 && le16(wav,34)==16 &&
          !memcmp(wav.data()+36,"data",4) && le32(wav,40)==pcm_size && !memcmp(wav.data()+44,b.data(),b.size()));
    for(unsigned i=1;i<750;++i) CHECK(capture.append(b));
    CHECK(capture.samples().size()==480000 && asr_request(capture.samples()).size()<700000);
    CHECK(!capture.append(b) && capture.samples().empty() && !capture.audible());
    CHECK(!capture.append(Bytes(639)));
    rejects([]{asr_request({});});
    rejects([]{asr_request(Bytes(480640));});
    const auto ok=R"({"choices":[{"message":{"role":"assistant","content":"倒计时五分钟。"},"finish_reason":"stop"}]})";
    CHECK(audio::route(wide(transcript(ok)))==audio::Command{audio::Action::Timer,300});
    for(auto bad:{"",R"({"error":"denied"})",R"({"choices":[]})",
                    R"({"choices":[{"message":{"role":"assistant","content":"停止"},"finish_reason":"length"}]})",
                    R"({"choices":[{"message":{"role":"assistant","content":"停止\u0000"},"finish_reason":"stop"}]})"})
        rejects([&]{transcript(bad);});
    std::cout<<"ASR WAV payload, 15 s cap, silent/oversize/partial errors and command parser OK\n";
}
void tts() {
    auto q=Json::parse(tts_request(std::wstring(88,L'你')+L"😀xx"));
    CHECK(q.at("model")=="qwen3-tts-flash" && q.at("input").at("voice")=="Cherry" &&
          q.at("input").at("language_type")=="Chinese");
    CHECK(wide(q.at("input").at("text").get<std::string>())==std::wstring(88,L'你')+L"…");
    auto src=tone(1000,24000);
    auto events=stream_body(src);
    auto out=speech(events);
    CHECK(out.size()==32000 && speech(events+"data: [DONE]\r\n\r\n")==out);
    double wanted=rms(out),alias=rms(speech(stream_body(tone(10500,24000))));
    CHECK(std::abs(wanted-11313.7)<10 && alias<4);
    std::cout<<"24->16 kHz: 1kHz rms="<<wanted<<", 10.5kHz alias rms="<<alias<<"\n";
    auto frame_end=events.rfind("data: ");
    rejects([&]{speech(events.substr(0,frame_end));});
    rejects([&]{speech(events+events);});
    auto broken=events;broken[broken.find("data\":\"")+7]='?';
    rejects([&]{speech(broken);});
    rejects([&]{speech(events.substr(frame_end));});
    rejects([&]{speech(std::string(max_tts_body+1,' '));});
    rejects([&]{speech("event:error\ndata:{\"code\":\"Throttled\"}\n\n");});
    rejects([&]{speech(stream_body(Bytes(331,1)));});
    rejects([&]{speech(stream_body(Bytes(1440002,1)));});
    auto longest=speech(stream_body(tone(1100,720000)));
    CHECK(longest.size()==max_output);
    audio::Playback player;
    CHECK(!player.start_pcm(Bytes(640),100));
    CHECK(player.start_pcm(std::move(out),100));
    CHECK(!player.start_pcm(tone(400,800),101));
    auto a=player.next(102);CHECK(a && a->size()==644 && le16(*a,4)==0);
    CHECK(player.abort_packet().size()==4);
    player.cancel(); CHECK(!player.active() && !player.next(200));
    // One plosive cannot set gain for the rest of a quiet utterance.
    Bytes probe(640);
    for(size_t i=0;i<320;++i) put16(probe,i*2,uint16_t((i&1)?1800:-1800));
    put16(probe,320,32767);
    put16(probe,322,32768);
    CHECK(player.start_pcm(std::move(probe),300));
    auto frame=player.next(301);
    CHECK(frame && int16_t(le16(*frame,206))>4500);
    CHECK(int16_t(le16(*frame,324))>17000 && int16_t(le16(*frame,324))<30000);
    CHECK(int16_t(le16(*frame,326))<-17000 && int16_t(le16(*frame,326))>-30000);
    CHECK(le16(*frame,4)==0 && le16(*frame,642)==0);
    player.cancel();
    std::cout<<"SSE chunks, URI ignored, final stop, 30 s boundary, rejection and playback OK\n";
}
void permissions(const fs::path& root) {
    CHECK(speech_endpoint("",false)==L"https://dashscope.aliyuncs.com/compatible-mode/v1/chat/completions");
    CHECK(speech_endpoint("llm-abc",true)==L"https://llm-abc.cn-beijing.maas.aliyuncs.com/api/v1/services/aigc/multimodal-generation/generation");
    for(auto bad:{"https://test","cn-bj.www","user@host","-dash","x/..","a:8443","trial","x\r\n"})
        rejects([&]{speech_endpoint(bad,true);});
    using R=Store::SpeechPermit;
    const std::string key="offline-test-voice-secret";
    {
        Store db(root);
        std::string out;
        auto s=db.settings();
        CHECK(!s.speech.recognize && !s.speech.synthesize);
        s.tts=true;
        db.save(s,"different-text-key");
        CHECK(db.claim_speech(s,false,out)==R::Disabled && out.empty());
        s.speech={true,true,"llm-abc",2}; db.save(s);
        CHECK(db.claim_speech(s,true,out)==R::KeyMissing && out.empty());
        db.save(s,{},key);
        CHECK(db.claim_speech(s,false,out)==R::Granted && out==key);
        CHECK(db.speech_used(1)==1 && db.speech_used(2)==0);
        CHECK(db.claim_speech(s,true,out)==R::Granted && out==key);
        db.set_mode(Mode::Meeting);
        CHECK(db.claim_speech(s,false,out)==R::Disabled && out.empty());
        auto office=db.settings(Mode::Office);
        CHECK(!office.speech.recognize && !office.speech.synthesize && !db.has(2,"speech.api"));
        db.set_mode(Mode::Home);
        auto other=s; other.speech.workspace="llm-xyz";
        rejects([&]{db.save(other);});
        db.save(s,{},std::string_view{});
        CHECK(db.has(1,"api") && !db.has(1,"speech.api"));
        db.save(s,{},key);
    }
    CHECK(read_file(root/L"memory.db").find(key)==std::string::npos);
    Store reopened(root);std::string secret;
    CHECK(reopened.claim_speech(reopened.settings(),false,secret)==R::Quota && secret.empty());
    CHECK(reopened.speech_used(1)==2);
    std::cout<<"No inherited consent, DPAPI separation, mode change, workspace binding, persistent quota OK\n";
}
void network_failure() {
    // No server certificate, no service key, no external network, no TLS exceptions.
    Winsock ws;
    SOCKET fd=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    CHECK(fd!=INVALID_SOCKET);
    sockaddr_in addr{};addr.sin_family=AF_INET;addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    CHECK(!bind(fd,reinterpret_cast<sockaddr*>(&addr),sizeof(addr)) && !listen(fd,4));
    int len=sizeof(addr);
    CHECK(!getsockname(fd,reinterpret_cast<sockaddr*>(&addr),&len));
    const auto local=L"https://127.0.0.1:"+std::to_wstring(ntohs(addr.sin_port))+L"/speech";
    for(bool t:{false,true}) {
        VoicePost r{t,local,t?tts_request(L"测试"):asr_request(Bytes(640,1)),"test-only"};
        auto io=post_voice(r);
        CHECK(io);
        WSAPOLLFD p{fd,POLLRDNORM,0};
        CHECK(WSAPoll(&p,1,2000)>0);
        auto s=accept(fd,nullptr,nullptr);CHECK(s!=INVALID_SOCKET);
        CHECK(!io->poll(now_ms()));
        if(t) io.reset();
        else {
            auto reply=io->poll(now_ms()+8001);
            CHECK(reply && reply->empty() && io->status()==VoiceStatus::Network);
        }
        closesocket(s);
    }
    closesocket(fd);
    std::cout<<"Real WinHTTP to stalled localhost TLS, timeout and cancellation OK\n";
}
}
int main() try {
    auto root=executable_dir()/L"test-data"/(L"cloud-"+std::to_wstring(random_nonzero()));
    asr();tts();permissions(root);network_failure();
    return 0;
} catch(const std::exception& e) {std::cerr<<e.what()<<"\n";return 1;}
