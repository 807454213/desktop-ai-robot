// No hardware or vendor connection. Exercise the ESP control, microphone gate,
// mailbox, secure channel and PWM sample path together, using simulated button
// input and an isolated Win32 application. Only the provider exchange is canned.
#include "sim_peer.hpp"
#include "speech_data.hpp"
#include "speech_synth.hpp"
#include "core/channel.hpp"
#include <bcrypt.h>
#include <chrono>

namespace {
namespace fw=device;
fw::Ms clock_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
int entropy(void*,uint8_t* b,size_t n) {
    return BCryptGenRandom(nullptr,b,ULONG(n),BCRYPT_USE_SYSTEM_PREFERRED_RNG)?-1:0;
}
void exercise(const fs::path& folder,const fs::path& tmp,bool enabled) {
    CHECK(fs::create_directories(tmp));
    CHECK(SetEnvironmentVariableW(L"LOCALAPPDATA",tmp.c_str()));
    const auto dir=tmp/L"RobotHost";
    Listener listener, questions;
    fw::Identity id;fw::Pin pin{};fw::Trust trust;
    CHECK(id.init(entropy,{}) && id.pin(pin));
    {
        Identity client(Identity::Role::Host);
        CHECK(trust.store(client.fingerprint()));
        desktop::Store db(dir);
        db.seal(0,"peer",pin);db.seal(0,"identity",client.private_key());
        for(auto mode:{Mode::Office,Mode::Home}) {
            auto s=db.settings(mode);s.port=listener.port;s.ip="127.0.0.1";
            if(enabled) {
                s.tts=mode==Mode::Home;s.speech={true,s.tts,"llm-sim",6};
                if(mode==Mode::Office) {
                    s.cloud={true,L"https://127.0.0.1:"+std::to_wstring(questions.port)+L"/test","mock",1,1};
                    db.save(s,"TEST-ONLY-QUESTION","TEST-ONLY-NEVER-A-KEY");
                } else db.save(s,{},"TEST-ONLY-NEVER-A-KEY");
            } else db.save(s);
        }
    }
    Bytes pcm;
    if(enabled) {
        pcm=synth(L"倒计时五分钟",16000);
        pcm.resize((pcm.size()+pcm_size-1)/pcm_size*pcm_size);
        save_file(tmp/L"scenario","normal");
        save_file(tmp/L"reply.sse",stream_body(synth(L"倒计时已设置",24000)));
    }
    fw::Node node({123,2540,50});
    fw::Mailbox mail;Bytes images(2*fw::jpeg_max);mail.attach(images);
    Process app(folder,false,enabled?L"SpeechFixture.exe":L"RobotHost.exe");
    auto stream=listener.next();
    fw::Channel channel(node,mail,fw::Link::Tcp,clock_ms);
    CHECK(channel.start(id,trust,{stream.get(),
        [](void* ctx,uint8_t* p,size_t n){return static_cast<Stream*>(ctx)->read(p,std::min<size_t>(61,n));},
        [](void* ctx,const uint8_t* p,size_t n){return static_cast<Stream*>(ctx)->write(p,std::min<size_t>(1200,n));}}));
    bool pressed=false,covered=false;
    auto& speaker=node.state.sound();
    auto prev=clock_ms();
    speaker.outputs_applied(false,false,prev);
    size_t voiced=0,samples=0,recording_ticks=0;
    auto tick=[&] {
        auto now=clock_ms();
        if(speaker.running()) {
            CHECK(speaker.amp() && !node.capture().recording);
            for(size_t i=0;i<16*(now-prev);++i) {++samples; voiced+=speaker.sample()!=128;}
        }
        prev=now;
        auto out=node.state.tick({now,4070,false,covered,pressed});
        CHECK(!out.drive.enable);
        if(node.capture().recording) ++recording_ticks;
        speaker.outputs_applied(speaker.busy(now),speaker.amp(),now);
        CHECK(channel.service()==fw::Step::Continue);
        Sleep(2);
    };
    auto until=[&](auto pred,fw::Ms max_ms,const char* what) {
        auto end=clock_ms()+max_ms;
        while(!pred()) {
            if(clock_ms()>=end) throw std::runtime_error(what);
            tick();
        }
    };
    auto wait=[&](fw::Ms ms) {
        auto end=clock_ms()+ms;
        until([&]{return clock_ms()>=end;},ms+1000,"clock stalled");
    };
    auto screen=[&]{return node.state.screen(clock_ms());};
    auto calls=[&]{return read_file(tmp/L"calls");};
    until([&]{return channel.active() && node.capture().fps==1 && screen().minutes>=0;},6000,"no policy");
    wait(200);
    if(!enabled) {
        pressed=true;wait(830);pressed=false;wait(220);
        CHECK(!recording_ticks && !samples && node.capture().fps==1 && !screen().talking);
        std::cout<<"Unconfigured release: 830 ms button hold, no firmware recording ticks\n";
    } else {
        pressed=true;wait(620);
        CHECK(node.capture().recording);
        CHECK(mail.pcm(node.capture(),Bytes(pcm_size,33),clock_ms()));
        wait(45);covered=true;tick();
        CHECK(!node.capture().recording && !node.capture().fps && screen().privacy);
        pressed=false;wait(180);covered=false;
        until([&]{return node.capture().fps==1;},3000,"no privacy recovery");
        CHECK(calls().empty() && !samples);
        auto say=[&] {
            pressed=true;wait(620);
            CHECK(node.capture().recording && !speaker.active());
            fw::Vad vad;
            Bytes sent;
            auto due=clock_ms();
            for(size_t i=0;i<pcm.size();i+=pcm_size) {
                auto frame=View(pcm).subspan(i,pcm_size);
                if(vad.accept(frame)) {
                    CHECK(mail.pcm(node.capture(),frame,clock_ms()));
                    sent.insert(sent.end(),frame.begin(),frame.end());
                }
                due+=20;
                until([&]{return clock_ms()>=due;},500,"audio clock stalled");
            }
            CHECK(sent.size()>20*pcm_size);
            save_file(tmp/L"test-input.pcm",sent);
            wait(100);pressed=false;
            return sent.size()/pcm_size;
        };
        auto passed=say();
        until([&]{return speaker.running();},5000,"no device playback");
        auto first=screen();
        CHECK(std::string_view(first.text.data())=="倒计时已设置");
        CHECK(first.seconds_left>=295 && first.seconds_left<=300 && calls()=="AT");
        auto past=recording_ticks;
        pressed=true;wait(650);pressed=false;
        CHECK(speaker.running() && recording_ticks==past);
        until([&]{return !speaker.busy(clock_ms()) && node.capture().fps==1 &&
            count_in(log_text(dir),"speaker.done")==1;},6000,"speaker did not restore media");
        CHECK(voiced>2000 && recording_ticks==past);
        std::cout<<"Firmware hold -> VAD "<<passed<<" blocks -> mTLS -> mock ASR -> "
                 <<first.seconds_left<<" s on screen -> mock SSE -> "<<samples<<" samples, "
                 <<voiced<<" noncentral, blocked re-press; cover cancelled before submission\n";
        auto tap=[&] {pressed=true;wait(70);pressed=false;wait(90);};
        tap();pressed=true;wait(650);pressed=false;wait(150);
        CHECK(!questions.pending() && calls()=="AT" &&
              std::string_view(screen().text.data())=="当前场景未开启云端问答");
        app.menu(ID_OFFICE);
        until([&]{return screen().mode==fw::Mode::Office && node.capture().fps==1;},2500,"no office");
        const auto before=samples;
        // Require the timer to be set again. The first action is still counting
        // down and could otherwise satisfy a loose range check on its own.
        const auto previous=screen().seconds_left;
        CHECK(previous>0 && previous<300);
        CHECK(say()==passed);
        until([&]{return calls()=="ATA" && screen().seconds_left>previous && screen().seconds_left<=300 &&
            node.capture().fps==1 &&
            count_in(log_text(dir),"speech.asr.ready")==2;},4000,"office action missing");
        wait(350);CHECK(samples==before && !speaker.active() && calls()=="ATA");
        std::cout<<"Firmware office press: recognition, timer and screen without loudspeaker OK\n";
        save_file(tmp/L"scenario","unknown");
        CHECK(say()==passed);
        until([&]{return calls()=="ATAA" && std::string_view(screen().text.data()).starts_with("本地支持");},
              4000,"ordinary hold did not stay local");
        CHECK(!questions.pending());
        tap();CHECK(say()==passed);
        until([&]{return calls()=="ATAAA" && questions.pending();},4000,"explicit question not dispatched");
        // Only an isolated loopback listener. Close before any HTTP payload, never trust a test CA.
        questions.next().reset();
        until([&]{return std::string_view(screen().text.data()).starts_with("云端暂不可用");},
              9000,"question connection failure not displayed");
        CHECK(!speaker.active() && !questions.pending());
        std::cout<<"Ask: disabled scene, normal command, explicit action, loopback and failure fallback OK\n";
    }
    app.check_modules(false,true);
    app.menu(ID_EXIT);app.wait_exit();
    desktop::Store db(dir);
    CHECK(db.speech_used(1)==(enabled?2u:0u) && db.speech_used(2)==(enabled?3u:0u));
    CHECK(log_text(dir).find("controller.error")==std::string::npos);
}
}
int wmain(int argc,wchar_t** argv) try {
    CHECK(argc==3);
    std::cout<<std::unitbuf;
    Process::test_desktop=L"SpeechNode-"+std::to_wstring(GetCurrentProcessId());
    auto desk=CreateDesktopW(Process::test_desktop.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
    CHECK(desk && SetThreadDesktop(desk));
    ComInit com;Winsock ws;
    auto root=executable_dir()/L"test-data"/(L"node-"+std::to_wstring(random_nonzero()));
    exercise(fs::absolute(argv[1]),root/L"unconfigured",false);
    exercise(fs::absolute(argv[2]),root/L"mock",true);
    std::cout<<"VoiceNode PASS (Windows native firmware core, software-paced, no cloud or hardware)\n";
    return 0;
} catch(const std::exception& e) {std::cerr<<e.what()<<"\n";return 1;}
