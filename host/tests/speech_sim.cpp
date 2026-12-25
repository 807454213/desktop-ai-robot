#include "sim_peer.hpp"
#include "speech_data.hpp"
#include "core/playback.hpp"
#include "speech_synth.hpp"

namespace {
// Replay each encrypted frame received by the local device into the same state
// machine the ESP build uses. Tick and sample are software paced, not GPIO tests.
struct Renderer {
    Device& d;
    device::Playback fw;
    Millis clock=now_ms();
    Bytes codes;
    bool started{};
    explicit Renderer(Device& peer):d(peer) {
        fw.outputs_applied(false,false,clock);
        d.render=[this](View b) {
            CHECK(d.mode==Mode::Home && !d.fps && (d.flags&7)==1);
            // Advance the virtual ISR up to receipt before stamping the new frame.
            // Otherwise a tick in the past looks like an unsigned 400 ms timeout.
            pump();
            CHECK(fw.receive(b,clock,true));++d.blocks;
            if(!started) {started=true;d.state(HasSpeaker|SoundBusy);}
        };
        d.advance=[this]{pump();};
    }
    void pump() {
        const auto now=now_ms();
        while(clock<now) {
            ++clock;
            if(fw.running()) {
                CHECK(fw.amp() && !(d.flags&6) && !d.fps);
                for(int i=0;i<16;++i) {
                    auto code=fw.sample();codes.push_back(code);
                    if(code!=128) ++d.voiced;
                }
            }
            fw.tick(clock);
            fw.outputs_applied(fw.busy(clock),fw.amp(),clock);
            std::array<uint8_t,4> result{};
            if(fw.report(result)) {
                auto value=le16(result,2);
                if(value==play_failed) std::cerr<<"Playback failed at block "<<d.blocks<<" after "<<codes.size()<<" samples\n";
                CHECK(value!=play_failed);
                d.send(Type::Playback,{result.begin(),result.end()});
                if(value==play_done) {
                    ++d.spoken;started=false;d.state(HasSpeaker);
                }
            }
        }
    }
    void save(const fs::path& file) const {
        Bytes b(44+codes.size()*2);
        memcpy(b.data(),"RIFF",4);put32(b,4,uint32_t(b.size()-8));memcpy(b.data()+8,"WAVEfmt ",8);
        put32(b,16,16);put16(b,20,1);put16(b,22,1);put32(b,24,16000);
        put32(b,28,32000);put16(b,32,2);put16(b,34,16);
        memcpy(b.data()+36,"data",4);put32(b,40,uint32_t(b.size()-44));
        for(size_t i=0;i<codes.size();++i) put16(b,44+2*i,uint16_t((int(codes[i])-128)*256));
        save_file(file,b);
    }
};
void run(const fs::path& package,const fs::path& deps,const fs::path& root,bool soak) {
    auto input=synth(L"倒计时五分钟",16000);
    input.resize((input.size()+639)/640*640);
    const auto answer=synth(L"倒计时已设置",24000);
    save_file(root/L"test-input.pcm",input);
    save_file(root/L"reply.sse",stream_body(answer));
    auto scenario=[&](std::string_view name) {save_file(root/L"scenario",name);};
    auto calls=[&]{return read_file(root/L"calls");};
    scenario("normal");
    Listener listener;
    Identity server(Identity::Role::Device);
    Identity client(Identity::Role::Host);
    auto dir=root/L"RobotHost";
    const unsigned baseline=soak?10:0;
    {
        desktop::Store db(dir);
        db.seal(0,"peer",server.fingerprint());
        db.seal(0,"identity",client.private_key());
        for(Mode m:{Mode::Office,Mode::Home}) {
            auto s=db.settings(m);s.ip="127.0.0.1";s.port=listener.port;
            s.tts=m==Mode::Home;
            s.speech={true,s.tts,"llm-sim",m==Mode::Home?32u:baseline+1};
            db.save(s,{},"TEST-ONLY-NEVER-A-KEY");
        }
    }
    CHECK(!fs::exists(package/L"sherpa-onnx-c-api.dll"));
    Process host(package,false,L"SpeechFixture.exe");
    Device d(listener,server,client.fingerprint());
    Renderer renderer(d);
    d.state(HasSpeaker);d.wait(150);
    CHECK(d.flags&4);
    host.check_modules(false,true);
    d.send(Type::Pcm,Bytes(pcm_size,1));d.wait(125);
    d.event(Event::Talk);d.wait(120);d.send(Type::Pcm,Bytes(pcm_size));d.event(Event::End);d.wait(300);
    CHECK(calls().empty() && d.fps>0);
    auto press=[&] {
        d.event(Event::Talk);d.until([&]{return !d.fps && (d.flags&4);},1800,"begin voice");
        for(size_t i=0;i<input.size();i+=pcm_size) {
            d.send(Type::Pcm,Bytes(input.begin()+i,input.begin()+i+pcm_size)); d.pump();Sleep(2);
        }
        d.event(Event::End);
    };
    {
        Report r(host,"simulated-cloud-turn");d.metrics=&r;
        d.voice(input);
        d.until([&]{return d.spoken && d.flags&4;},3000,"restore listening");
        d.metrics=nullptr;r.finish();
    }
    CHECK(calls()=="AT" && d.last_text=="倒计时已设置" && d.timers==1 && d.timer_seconds==300);
    CHECK(d.spoken==1 && d.voiced>1000 && renderer.codes.size()==d.blocks*320);
    CHECK(d.blocks==((answer.size()/2*2/3)+319)/320);
    host.check_modules(false,true);
    std::cout<<"Mock ASR (synthetic "<<input.size()<<" B) -> timer "<<d.timer_seconds
             <<" s -> mock TTS ("<<answer.size()<<" B at 24 kHz) -> mTLS -> firmware Playback "
             <<d.blocks<<" blocks, "<<renderer.codes.size()<<" samples, "<<d.voiced<<" noncentral; audio restored\n";
    renderer.save(executable_dir()/L"mock-cloud-from-duty.wav");
    const auto played=d.blocks;
    // Ending capture and muting in the same burst must not release a request.
    press(); d.event(Event::PrivacyOn);d.wait(260);
    CHECK(calls()=="AT" && !d.fps && !d.flags);
    d.event(Event::PrivacyOff);d.wait(200);
    scenario("slow");press();d.until([&]{return calls()=="ATA";},1800,"delayed ASR");
    d.event(Event::Stop);d.wait(1350);CHECK(d.timers==1 && !d.flags && d.blocks==played);
    d.event(Event::Home);d.wait(200);
    host.menu(ID_SPEAKER);
    d.until([&]{return calls()=="ATAT";},1600,"delayed TTS");
    host.menu(ID_MEETING);d.wait(1350);CHECK(!d.flags && !d.fps && d.blocks==played);
    host.menu(ID_HOME);d.wait(230);CHECK(d.fps && (d.flags&4));
    for(auto script:{"auth","invalid","unknown"}) {
        scenario(script);auto old=calls();
        press();d.until([&]{return d.fps && calls()==old+"A";},3000,"error recovery");
        CHECK(d.timers==1 && d.blocks==played && d.flags&4);
    }
    scenario("broken");host.menu(ID_SPEAKER);
    // First observe the half-duplex policy. The mock may receive the request
    // before the device has processed the corresponding policy frame.
    d.until([&]{return !d.fps && !(d.flags&4) && calls()=="ATATAAAT";},1800,"mute during synthesis");
    d.until([&]{return d.fps && (d.flags&4);},2200,"incomplete speech");
    CHECK(d.blocks==played && d.flags&4);
    scenario("timeout");press();
    d.until([&]{return calls()=="ATATAAATA";},1600,"stalled recognition");
    d.until([&]{return d.fps && (d.flags&4);},9700,"recognition timeout");
    CHECK(d.timers==1 && d.blocks==played);
    std::cout<<"No unsolicited/silent upload, privacy/STOP/meeting cancellation, auth, JSON, unknown command, truncated SSE, timeout OK\n";
    scenario("normal");host.menu(ID_OFFICE);
    d.until([&]{return d.mode==Mode::Office && d.fps && !(d.flags&3);},1700,"office");
    if(soak) {
        // Identical 20 ms input stream and 10 utterances to DeviceSim --soak.
        auto pcm=sample_pcm(deps);
        save_file(root/L"test-input.pcm",pcm);
        Report asr(host,"push-to-talk-mock");d.metrics=&asr;
        for(unsigned i=0;i<baseline;++i) d.voice(pcm);
        d.metrics=nullptr;asr.finish();
        CHECK(d.timers==1+baseline && d.blocks==played);
        host.check_modules(false,true);
        save_file(root/L"test-input.pcm",input);
    }
    auto old=calls();press();d.until([&]{return d.timers==2+baseline && d.fps;},2000,"office ASR");
    CHECK(calls()==old+"A" && !d.moving() && d.blocks==played);
    press();d.wait(490);CHECK(calls()==old+"A" && d.timers==2+baseline && d.last_text=="云语音本月次数已用完");
    host.check_modules(false,true);
    host.menu(ID_HOME);d.wait(300);CHECK(d.mode==Mode::Home);
    scenario("slow");host.menu(ID_SPEAKER);
    d.until([&]{return calls()==old+"AT";},2000,"synthesis before lock");
    host.post(WM_WTSSESSION_CHANGE,WTS_SESSION_LOCK);Sleep(550);
    host.post(WM_WTSSESSION_CHANGE,WTS_SESSION_UNLOCK);
    Device fresh(listener,server,client.fingerprint());
    fresh.state(HasSpeaker);fresh.wait(1500);
    CHECK(fresh.generation()!=d.generation() && !fresh.blocks && fresh.fps && (fresh.flags&4));
    host.menu(ID_EXIT);host.wait_exit();
    desktop::Store db(dir);
    CHECK(db.speech_used(1)==10 && db.speech_used(2)==baseline+1);
    const auto log=log_text(dir);
    for(auto s:{"TEST-ONLY","倒计时","llm-sim","zipformer.load","controller.error","sapi.load","http:"})
        CHECK(log.find(s)==log.npos);
    CHECK(count_in(log,"speaker.done")==1);
    std::cout<<"Office ASR without playback, quota, lock/reconnect, no speech DLLs or replay, lifecycle-only log OK\n";
}
void lean(const fs::path& package,const fs::path& deps,const fs::path& root,bool soak,const fs::path& embedded) {
    CHECK(!fs::exists(package/L"sherpa-onnx-c-api.dll"));
    Listener listener;
    Identity server(Identity::Role::Device),client(Identity::Role::Host);
    const auto dir=root/L"RobotHost";
    {
        desktop::Store db(dir);
        db.seal(0,"peer",server.fingerprint());
        db.seal(0,"identity",client.private_key());
        // Keep the same simulated device across modes. A different endpoint
        // correctly forces a reconnect, which this privacy check does not need.
        for(Mode m:{Mode::Office,Mode::Home}) {
            auto s=db.settings(m);s.ip="127.0.0.1";s.port=listener.port;
            CHECK(!s.speech.recognize && !s.speech.synthesize);db.save(s);
        }
    }
    const auto jpeg=sample_jpeg(deps,320,240);
    Process host(package);
    Device d(listener,server,client.fingerprint());
    d.state(HasSpeaker);d.wait(220);
    CHECK(!(d.flags&4) && d.fps==1);
    host.check_modules(false,true,embedded);
    d.event(Event::Talk); d.send(Type::Pcm,Bytes(640,55));d.event(Event::End);
    d.until([&]{return d.last_text=="请在电脑设置中启用云识别";},2000,"legacy press without key");
    CHECK(!(d.flags&4) && !d.timers && !d.blocks);
    host.menu(ID_OFFICE);
    d.until([&]{return d.mode==Mode::Office && !(d.flags&7);},2500,"office inactive microphone");
    Report metrics(host,"release-lean-1fps"); d.metrics=&metrics;
    d.pictures(jpeg,soak?600000:7200,1010);
    CHECK(!d.tracks && !d.identities && !d.statuses && d.fps==1 && !(d.flags&7));
    d.metrics=nullptr;metrics.finish();
    host.check_modules(false,true,embedded);
    host.menu(ID_EXIT);host.wait_exit();
    desktop::Store db(dir);
    const auto log=log_text(dir);
    CHECK(db.speech_used(1)==0 && db.speech_used(2)==0 && log.find("yunet.load")!=log.npos &&
          log.find("zipformer.load")==log.npos && log.find("controller.error")==log.npos);
    std::cout<<"Actual cloud package: no captured audio requested when unconfigured, vision running, clean exit OK\n";
}
// Both children use the same capture, rate and encrypted robot peer. The reference
// audio is made once, outside both measurements. "HTTP" here is simulated, with
// fixed response delay. Treat the comparison as local processing, not WAN latency.
void compare(const fs::path& fixture,const fs::path& full,const fs::path& root) {
    auto input=synth(L"倒计时五分钟",16000);
    input.resize((input.size()+639)/640*640);
    auto answer=synth(L"倒计时已设置",24000);
    std::cout<<"Comparison: identical "<<input.size()<<" B synthetic input, 10 turns, "
             <<GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)<<" processors\n";
    for(bool speak:{false,true}) for(bool mock:{false,true}) {
        const auto label=std::string(speak?"turn-":"asr-")+(mock?"simulated":"local");
        auto sub=root/label;
        CHECK(fs::create_directories(sub) && SetEnvironmentVariableW(L"LOCALAPPDATA",sub.c_str()));
        Listener listener;
        Identity server(Identity::Role::Device),client(Identity::Role::Host);
        auto dir=sub/L"RobotHost";
        {
            desktop::Store db(dir);
            db.seal(0,"peer",server.fingerprint());
            db.seal(0,"identity",client.private_key());
            auto prefs=db.settings(speak?Mode::Home:Mode::Office);
            prefs.ip="127.0.0.1";prefs.port=listener.port;prefs.tts=speak;
            if(mock) {
                prefs.speech={true,speak,"llm-sim",20};
                save_file(sub/L"scenario","normal");
                save_file(sub/L"test-input.pcm",input);
                save_file(sub/L"reply.sse",stream_body(answer));
                db.save(prefs,{},"TEST-ONLY-NEVER-A-KEY");
            } else db.save(prefs);
        }
        Process host(mock?fixture:full,false,mock?L"SpeechFixture.exe":L"RobotHost.exe");
        Device d(listener,server,client.fingerprint());
        Renderer renderer(d);
        d.state(HasSpeaker);d.wait(200);
        host.check_modules(false,true);
        Report r(host,label); d.metrics=&r;
        auto start=host.sample();
        for(unsigned i=1;i<=10;++i) {
            d.voice(input);
            CHECK(d.timers==i && d.timer_seconds==300 && d.last_text=="倒计时已设置");
            CHECK(d.spoken==(speak?i:0u) && (d.flags&4));
            if(i==1 || i==10) host.check_modules(!mock,mock);
        }
        auto finish=host.sample();
        d.metrics=nullptr;r.finish();
        auto ms=(finish.ticks-start.ticks)/10000.;
        std::cout<<label<<" seconds_wall="<<(finish.at-start.at)/1000.
                 <<" cpu_ms="<<ms<<" per_turn_ms="<<ms/10<<" timer="<<d.timers
                 <<" playback="<<d.spoken<<" samples="<<renderer.codes.size()<<std::endl;
        if(mock) CHECK(read_file(sub/L"calls")== (speak?"ATATATATATATATATATAT":"AAAAAAAAAA"));
        host.menu(ID_EXIT);host.wait_exit();
        auto log=log_text(dir);
        CHECK(count_in(log,"zipformer.load")==int(!mock));
        CHECK(count_in(log,mock?"speech.asr.ready":"asr.nonempty")==10);
        if(mock) CHECK(count_in(log,"speech.tts.ready")==int(speak)*10);
    }
}
}
int wmain(int argc,wchar_t** argv) try {
    std::cout<<std::unitbuf;SetConsoleOutputCP(CP_UTF8);
    bool paired=argc==4 && std::wstring_view(argv[3])==L"--compare";
    bool lean_soak=argc==4 && std::wstring_view(argv[3])==L"--lean-soak";
    bool single=argc==5 && std::wstring_view(argv[3])==L"--single";
    bool empty_profile=single || lean_soak || (argc==4 && std::wstring_view(argv[3])==L"--lean");
    CHECK(empty_profile || paired || argc==3 || (argc==4 && std::wstring_view(argv[3])==L"--soak"));
    // Keep test-only tray icons and synthetic notifications off the interactive desktop.
    Process::test_desktop=L"RobotVoiceQA-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(now_ms());
    const auto desk=CreateDesktopW(Process::test_desktop.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
    CHECK(desk && SetThreadDesktop(desk));
    ComInit com; Winsock ws;
    const auto root=executable_dir()/L"test-data"/(L"speech-"+std::to_wstring(random_nonzero()));
    CHECK(fs::create_directories(root));
    CHECK(SetEnvironmentVariableW(L"LOCALAPPDATA",root.c_str()));
    fs::path embedded;
    if(single)embedded=root/L"RobotHost"/L"runtime"/argv[4];
    if(empty_profile) lean(fs::absolute(argv[1]),fs::absolute(argv[2]),root,lean_soak,embedded);
    else if(paired) compare(fs::absolute(argv[1]),fs::absolute(argv[2]),root);
    else run(fs::absolute(argv[1]),fs::absolute(argv[2]),root,argc==4);
    std::cout<<"SpeechSim PASS (no provider request or physical speaker)\n";
    return 0;
} catch(const std::exception& e) {std::cerr<<e.what()<<"\n";return 1;}
