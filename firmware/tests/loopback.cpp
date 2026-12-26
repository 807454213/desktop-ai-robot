#include <winsock2.h>
#include <ws2tcpip.h>
#include <bcrypt.h>
#include <turbojpeg.h>
#include "process.hpp"
#include "desktop/store.hpp"
#include "audio/playback.hpp"
#include "protocol/tls.hpp"
#include "core/channel.hpp"
#include <chrono>
#include <thread>
#include <fstream>
#include <algorithm>

#include "tick_wait.hpp"
namespace pc=robot::wire;
namespace fs=std::filesystem;
using namespace device;
using namespace robot::test;
namespace {
Ms clock_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
// An isolated, synthetic microphone fixture. Never opens an audio device.
pc::Bytes spoken_command(const std::wstring& text) {
    robot::audio::Playback source;
    CHECK(source.start(text,clock_ms()));
    pc::Bytes pcm;
    while (source.active()) {
        auto frame=source.next(clock_ms());
        if (!frame) { Sleep(2); continue; }
        CHECK(frame->size()==4+pcm_length);
        pcm.insert(pcm.end(),frame->begin()+4,frame->end());
        const auto index=pc::le16(*frame,2);
        const bool last=(index&pc::play_last)!=0;
        pc::put16(*frame,2,last ? pc::play_done : uint16_t(index+1));
        const auto state=source.progress(pc::View(*frame).first(4),clock_ms());
        using Result=robot::audio::Playback::Result;
        CHECK(state==(last ? Result::Done : Result::Busy));
    }
    CHECK(!pcm.empty() && pcm.size()%pcm_length==0);
    return pcm;
}
int entropy(void*,uint8_t* b,size_t n) {
    return BCryptGenRandom(nullptr,b,ULONG(n),BCRYPT_USE_SYSTEM_PREFERRED_RNG)?-1:0;
}
struct Listener {
    SOCKET fd=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    uint16_t port{};
    Listener() {
        CHECK(fd!=INVALID_SOCKET);
        sockaddr_in a{};
        a.sin_family=AF_INET; a.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        BOOL exclusive=TRUE;
        CHECK(!setsockopt(fd,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,reinterpret_cast<const char*>(&exclusive),sizeof(exclusive)));
        CHECK(!bind(fd,reinterpret_cast<const sockaddr*>(&a),sizeof(a)));
        CHECK(!listen(fd,1));
        int n=sizeof(a);
        CHECK(!getsockname(fd,reinterpret_cast<sockaddr*>(&a),&n));
        port=ntohs(a.sin_port);
    }
    ~Listener() { closesocket(fd); }
    std::unique_ptr<pc::Stream> accept_one() const {
        WSAPOLLFD event{fd,POLLRDNORM,0};
        CHECK(WSAPoll(&event,1,10000)>0);
        return pc::adopt_tcp(accept(fd,nullptr,nullptr));
    }
};
Stream transport(pc::Stream* p) {
    return {p,
        [](void* ctx,uint8_t* b,size_t n) {return static_cast<pc::Stream*>(ctx)->read(b,std::min<size_t>(61,n));},
        [](void* ctx,const uint8_t* b,size_t n) {return static_cast<pc::Stream*>(ctx)->write(b,std::min<size_t>(1200,n));}};
}
// Move the frozen fixture off center to exceed the physical four-degree deadband.
pc::Bytes shifted(pc::Bytes q) {
    std::unique_ptr<void,decltype(&tj3Destroy)> dec(tj3Init(TJINIT_DECOMPRESS),tj3Destroy);
    CHECK(dec && !tj3DecompressHeader(dec.get(),q.data(),q.size()));
    CHECK(tj3Get(dec.get(),TJPARAM_JPEGWIDTH)==320 && tj3Get(dec.get(),TJPARAM_JPEGHEIGHT)==240);
    pc::Bytes rgb(320*240*3);
    CHECK(!tj3Decompress8(dec.get(),q.data(),q.size(),rgb.data(),0,TJPF_BGR));
    for (int y=0;y<240;++y) {
        auto* row=rgb.data()+y*960;
        std::memmove(row+3*62,row,3*(320-62));
        std::memset(row,25,3*62);
    }
    std::unique_ptr<void,decltype(&tj3Destroy)> enc(tj3Init(TJINIT_COMPRESS),tj3Destroy);
    CHECK(enc && !tj3Set(enc.get(),TJPARAM_QUALITY,87) && !tj3Set(enc.get(),TJPARAM_SUBSAMP,TJSAMP_420));
    uint8_t* data{}; size_t size{};
    CHECK(!tj3Compress8(enc.get(),rgb.data(),320,0,240,TJPF_BGR,&data,&size));
    std::unique_ptr<uint8_t,decltype(&tj3Free)> buf(data,tj3Free);
    return pc::Bytes(data,data+size);
}
}
int wmain(int argc,wchar_t** argv) try {
    CHECK(argc==3);
    robot::ComInit com;
    pc::Winsock ws;
    const auto package=fs::absolute(argv[1]), deps=fs::absolute(argv[2]);
    const auto work=robot::executable_dir()/L"test-data"/std::to_wstring(pc::random_nonzero());
    CHECK(fs::create_directories(work));
    CHECK(SetEnvironmentVariableW(L"LOCALAPPDATA",work.c_str()));
    const auto dir=work/L"RobotHost";
    const auto jpeg=shifted(sample_jpeg(deps,320,240)), pcm=sample_pcm(deps);
    const auto five_minutes=spoken_command(L"倒计时五分钟");
    const auto calendar=spoken_command(L"查看日程");
    Listener listener;
    Identity id; Pin pin{}; Trust trust;
    CHECK(id.init(entropy,{}) && id.pin(pin));
    {
        pc::Identity client(pc::Identity::Role::Host);
        CHECK(trust.store(client.fingerprint()));
        robot::desktop::Store store(dir);
        store.seal(0,"identity",client.private_key());
        store.seal(0,"peer",pin);
        for (auto mode:{robot::Mode::Office,robot::Mode::Home}) {
            auto prefs=store.settings(mode);
            prefs.port=listener.port;
            prefs.ip="127.0.0.1";
            prefs.com=0;
            prefs.tts=mode==robot::Mode::Home;
            store.save(prefs);
        }
    }
    Node node({123,2540,50});
    Mailbox mail;
    pc::Bytes buffers(jpeg_max*2);
    mail.attach(buffers);
    Process host(package);
    auto stream=listener.accept_one();
    std::optional<Channel> peer;
    bool pressed=false, cover=false;
    Output out{};
    auto connect=[&] {
        peer.emplace(node,mail,Link::Tcp,clock_ms);
        CHECK(peer->start(id,trust,transport(stream.get())));
    };
    connect();
    auto& speaker=node.state.sound();
    Ms last_sample=clock_ms();
    speaker.outputs_applied(false,false,last_sample);
    std::vector<uint8_t> codes;
    TickWait pace;
    auto spin=[&] {
        const auto now=clock_ms();
        if (speaker.running()) {
            CHECK(speaker.amp() && !node.capture().recording && !out.drive.enable);
            for (Ms i=0;i<16*(now-last_sample);++i) codes.push_back(speaker.sample());
        }
        last_sample=now;
        out=node.state.tick({now,4070,false,cover,pressed});
        speaker.outputs_applied(speaker.busy(now),speaker.amp(),now);
        if(peer->service()!=Step::Continue) {
            std::cerr<<"Unexpected channel loss: generation="<<peer->generation()
                     <<" active="<<peer->active()<<" mode="<<int(node.state.preferences().mode)
                     <<" private="<<node.state.privacy()<<" now="<<now<<std::endl;
            throw std::runtime_error("firmware link unexpectedly closed");
        }
        pace();
    };
    auto until=[&](auto pred,Ms timeout,const char* msg) {
        const Ms end=clock_ms()+timeout;
        while (!pred()) {
            if (clock_ms()>=end) throw std::runtime_error(msg);
            spin();
        }
    };
    auto pause=[&](Ms dt) {
        Ms end=clock_ms()+dt;
        while (clock_ms()<end) spin();
    };
    auto screen=[&] {return node.state.screen(clock_ms());};
    until([&]{return node.capture().fps==1 && screen().minutes>=0;},6000,"no authenticated policy/time");
    const auto first=peer->generation();
    CHECK(first);
    host.check_modules();
    std::cout<<"Real RobotHost TCP mTLS, TIME and policy OK"<<std::endl;
    host.menu(ID_OFFICE);
    until([&]{return screen().mode==Mode::Office;},3000,"no office");
    CHECK(node.capture().fps==1 && !out.drive.enable);
    host.menu(ID_HOME);
    until([&]{return screen().mode==Mode::Home;},3000,"no home");
    Ms at=0, power=0, pan=0, tilt=0;
    unsigned count=0;
    until([&] {
        const auto m=node.capture();
        Ms now=clock_ms();
        if (now>=at && m.fps) {
            CHECK(mail.jpeg(m,jpeg,now));
            at=now+1000/m.fps;
            ++count;
        }
        if (!power && out.drive.enable) power=now;
        if (!pan && out.drive.pan_us) pan=now;
        if (!tilt && out.drive.tilt_us) tilt=now;
        return power && pan && tilt && m.fps==5 && screen().gaze_x!=0;
    },10000,"no two-axis tracking");
    CHECK(pan>=power && tilt>=pan);
    std::cout<<"JPEG x"<<count<<" -> YuNet -> track="<<screen().gaze_x<<","<<screen().gaze_y
             <<" simulated EN/PAN/TILT ms=0/"<<pan-power<<"/"<<tilt-power<<std::endl;
    pause(550);
    CHECK(!out.drive.enable);
    cover=true; spin();
    CHECK(!out.drive.enable && !node.capture().fps && screen().privacy);
    pause(300); cover=false;
    until([&]{return node.capture().fps>0;},3000,"no privacy recovery");
    // Exercise the actual menu command, Chinese SAPI memory sink, authenticated TCP,
    // ESP frame parser, credit loop, buffer and the same sample() used by the GPTimer ISR.
    host.menu(ID_SPEAKER);
    until([&]{return speaker.running();},6000,"no playback");
    CHECK(node.capture().fps==0 && !node.capture().recording && !out.drive.enable);
    pressed=true; pause(650);
    CHECK(speaker.running() && !node.capture().recording);
    pressed=false;
    until([&]{return !speaker.active() && log_text(dir).find("speaker.done")!=std::string::npos;},
          12000,"no playback completion");
    until([&]{return node.capture().fps>0;},2500,"no media restoration");
    auto [lo,hi]=std::minmax_element(codes.begin(),codes.end());
    CHECK(codes.size()>16000 && codes.size()<16000*12);
    CHECK(*lo>=24 && *hi<=232 && *lo<70 && *hi>186);
    const auto voiced=std::count_if(codes.begin(),codes.end(),[](uint8_t q){return q!=128;});
    CHECK(voiced>4000);
    // No microphone material is written. Only the synthetic, fixed menu phrase is saved.
    std::ofstream wave(robot::executable_dir()/L"speaker-loopback.wav",std::ios::binary);
    const auto n=uint32_t(2*codes.size());
    auto put=[&](uint32_t v,unsigned bytes) {
        for (unsigned i=0;i<bytes;++i) wave.put(char((v>>(8*i))&255));
    };
    wave.write("RIFF",4); put(n+36,4); wave.write("WAVEfmt ",8); put(16,4);
    put(1,2); put(1,2); put(16000,4); put(32000,4); put(2,2); put(16,2);
    wave.write("data",4); put(n,4);
    for (auto c:codes) put(uint16_t((int(c)-128)*256),2);
    wave.close(); CHECK(wave.good());
    std::cout<<"SAPI -> RobotHost -> TCP/mTLS -> firmware PWM samples="<<codes.size()
             <<" noncenter="<<voiced<<" range="<<int(*lo)<<".."<<int(*hi)
             <<" recording blocked during playback, policy restored"<<std::endl;
    pressed=true; pause(620);
    CHECK(node.capture().recording && !out.drive.enable);
    Vad gate;
    unsigned sent=0;
    for (size_t offset=0;offset+pcm_length<=pcm.size();offset+=pcm_length) {
        auto frame=View(pcm).subspan(offset,pcm_length);
        if (gate.accept(frame)) { CHECK(mail.pcm(node.capture(),frame,clock_ms())); ++sent; }
        pause(20);
    }
    pause(100); pressed=false;
    until([&]{return log_text(dir).find("asr.nonempty")!=std::string::npos;},6000,"no ASR");
    CHECK(sent && !node.capture().recording);
    std::cout<<"20 ms VAD PCM x"<<sent<<" -> nonempty local ASR"<<std::endl;
    pause(450);
    // The original ASR fixture only proves that a transcript exists. Feed two
    // exact, in-memory Chinese utterances through the *device* RMS gate and
    // require both the whitelisted effect and its spoken response on the wire.
    auto command=[&](const pc::Bytes& phrase,std::string_view answer,bool timer) {
        const auto log=log_text(dir);
        const int finished=count_in(log,"speaker.done");
        const int recognized=count_in(log,"asr.nonempty");
        const size_t start=codes.size();
        pressed=true; pause(620);
        CHECK(node.capture().recording && !speaker.active() && !out.drive.enable);
        Vad vad;
        unsigned frames=0;
        for (size_t off=0;off<phrase.size();off+=pcm_length) {
            auto frame=View(phrase).subspan(off,pcm_length);
            if (vad.accept(frame)) {
                CHECK(mail.pcm(node.capture(),frame,clock_ms()));
                ++frames;
            }
            pause(20);
        }
        CHECK(frames>20);
        pause(100); pressed=false;
        until([&]{return speaker.running();},6500,"no spoken response to synthetic command");
        auto response=screen();
        CHECK(std::string_view(response.text.data())==answer);
        CHECK(!node.capture().recording && node.capture().fps==0 && !out.drive.enable);
        if(timer) CHECK(response.seconds_left>=295 && response.seconds_left<=300);
        until([&]{return !speaker.busy(clock_ms()) && node.capture().fps>0 &&
                      count_in(log_text(dir),"speaker.done")==finished+1;},8500,"reply did not finish");
        CHECK(count_in(log_text(dir),"asr.nonempty")==recognized+1);
        const auto voiced_samples=std::count_if(codes.begin()+start,codes.end(),[](uint8_t v){return v!=128;});
        CHECK(voiced_samples>2000);
        std::cout<<"Synthetic command -> VAD x"<<frames<<" -> local Zipformer -> "
                 <<(timer?"timer 300s":"empty calendar")<<" -> spoken response, noncenter="
                 <<voiced_samples<<", media restored"<<std::endl;
    };
    command(five_minutes,"倒计时已设置",true);
    command(calendar,"暂无后续日程",false);
    host.menu(ID_SPEAKER);
    until([&]{return speaker.running();},6000,"second playback");
    host.menu(ID_OFFICE);
    until([&]{return !speaker.active() && screen().mode==Mode::Office;},2000,"mute didn't stop audio");
    const auto stopped=codes.size();
    host.menu(ID_SPEAKER); pause(600);
    CHECK(!speaker.active() && codes.size()==stopped);
    host.menu(ID_HOME);
    until([&]{return screen().mode==Mode::Home;},3000,"home before privacy");
    host.menu(ID_SPEAKER);
    until([&]{return speaker.running();},6000,"play before privacy");
    cover=true;spin(); CHECK(!speaker.amp() && !speaker.running());
    pause(350);cover=false;
    until([&]{return node.capture().fps>0;},3000,"privacy after audio");
    host.menu(ID_MEETING);
    until([&]{return screen().mode==Mode::Meeting;},3000,"no meeting");
    CHECK(!out.drive.enable && !node.capture().generation);
    host.menu(ID_HOME);
    until([&]{return node.capture().fps>0;},3000,"home before disconnect");
    host.menu(ID_SPEAKER);
    until([&]{return speaker.running();},6000,"play before disconnect");
    peer.reset();
    CHECK(!speaker.amp() && !speaker.active() && speaker.sample()==Playback::silence);
    CHECK(speaker.busy(clock_ms())); // CTRL shutdown hold survives loss of stream ownership
    const auto disconnected=codes.size();
    stream.reset();
    CHECK(screen().link==Link::None && !node.capture().generation);
    stream=listener.accept_one();
    std::cout<<"Accepted reconnect at "<<clock_ms()<<std::endl;
    connect();
    until([&]{return peer->active() && peer->generation()!=first;},6500,"no fresh generation");
    host.menu(ID_HOME);
    until([&]{return node.capture().fps>0;},3000,"no home after reconnect");
    pause(800);
    CHECK(!speaker.active() && codes.size()==disconnected);
    host.menu(ID_EXIT);
    host.wait_exit();
    auto log=log_text(dir);
    CHECK(log.find("controller.error")==log.npos && log.find("vision.error")==log.npos);
    std::cout<<"Office / home / cover / meeting / reconnect OK"<<std::endl;
    return 0;
} catch (const std::exception& e) { std::cerr<<e.what()<<std::endl; return 1; }
