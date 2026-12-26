#include "check.hpp"
#include "core/secure.hpp"
#include "protocol/link.hpp"
#include "core/channel.hpp"
#include "core/display.hpp"
#include "app/platform.hpp"
#include "audio/playback.hpp"
#include <fstream>
#include <set>
#include <source_location>
#include <windows.h>
#include "tick_wait.hpp"
#include <bcrypt.h>
#include <deque>
#include <iostream>

namespace pc=robot::wire;
using namespace device;
namespace {
int random_bytes(void*,uint8_t* b,size_t n) {
    return BCryptGenRandom(nullptr,b,ULONG(n),BCRYPT_USE_SYSTEM_PREFERRED_RNG)?-1:0;
}
struct Pipe {
    std::deque<uint8_t> from_pc, from_s3;
    bool disconnected{}, congested{};
    static int send(std::deque<uint8_t>& queue, const uint8_t* b, size_t n) {
        n=std::min<size_t>(n,53);
        queue.insert(queue.end(),b,b+n);
        return int(n);
    }
    static int recv(std::deque<uint8_t>& queue, uint8_t* b, size_t n) {
        n=std::min<size_t>({n,queue.size(),17});
        for (size_t i=0;i<n;++i) { b[i]=queue.front(); queue.pop_front(); }
        return int(n);
    }
    Stream s3() {
        return {this,
            [](void* p,uint8_t* b,size_t n){return recv(static_cast<Pipe*>(p)->from_pc,b,n);},
            [](void* p,const uint8_t* b,size_t n){
                auto& io=*static_cast<Pipe*>(p);
                return io.congested?0:send(io.from_s3,b,n);
            }};
    }
};
struct ClientStream : pc::Stream {
    Pipe& pipe;
    bool usb;
    ClientStream(Pipe& p,bool u): pipe(p),usb(u) {}
    Kind kind() const override { return usb?Kind::Cdc:Kind::Tcp; }
    int read(uint8_t* b,size_t n) noexcept override { return pipe.disconnected?-1:Pipe::recv(pipe.from_s3,b,n); }
    int write(const uint8_t* b,size_t n) noexcept override { return pipe.disconnected?-1:Pipe::send(pipe.from_pc,b,n); }
};
bool exchange(Identity& id, pc::Identity& client,const Trust& trust, Link link, Pin expected, bool pairing) {
    Pipe pipe;
    Server s;
    const bool usb=link==Link::Cdc;
    if (!s.init(id,trust,link,true,pipe.s3())) return false;
    try {
        pc::Tls c(std::make_unique<ClientStream>(pipe,usb),client,
                  pairing?View{}:View(expected),pairing);
        for (int i=0;i<300;++i) {
            const bool pc_done=c.handshake();
            const int rc=s.handshake();
            if (rc<0) return false;
            if (!pc_done || !rc) continue;
            CHECK(s.peer()==client.fingerprint() && s.provisional()==pairing);
            if (pairing) CHECK(s.code()==c.pairing_code());
            const auto data=pc::encode({pc::Type::Hello,123,1,0,{}});
            c.send(data);
            std::array<uint8_t,100> got{};
            CHECK(s.read(got)==int(data.size()) && std::equal(data.begin(),data.end(),got.begin()));
            CHECK(s.write(data)==int(data.size()));
            got.fill(0);
            CHECK(c.receive(got)==int(data.size()) && std::equal(data.begin(),data.end(),got.begin()));
            return true;
        }
    } catch (const pc::Error&) { return false; }
    return false;
}
}
namespace {
Ms device_clock() { return robot::now_ms(); }
struct ClientEvents final : pc::Observer {
    std::optional<unsigned> number;
    Pin paired{};
    pc::Link* link{};
    std::set<uint32_t> ids;
    unsigned tcp{}, usb{}, losses{};
    void opened(pc::Stream::Kind kind,const pc::Frame& caps) override {
        CHECK(ids.insert(caps.generation).second);
        if (kind==pc::Stream::Kind::Cdc) ++usb;
        else ++tcp;
        link->set({2,0,5,7});
    }
    robot::audio::Playback synth;
    bool done{}, wifi_ok{};
    void wifi_saved(bool ok) override { wifi_ok=ok; }
    void frame(pc::Frame&& f) override {
        if (f.type==pc::Type::Playback) {
            using Result=robot::audio::Playback::Result;
            auto r=synth.progress(f.data,device_clock());
            CHECK(r==Result::Busy || r==Result::Done);
            done=r==Result::Done;
        } else CHECK(f.type==pc::Type::State || f.type==pc::Type::Event);
    }
    void closed() override { ++losses; }
    void challenge(unsigned n) override { number=n; }
    void pairing_finished(std::optional<Pin> pin) override { CHECK(pin); paired=*pin; }
};
void handoff() {
    robot::ComInit com;
    using Kind=pc::Stream::Kind;
    pc::Identity host(pc::Identity::Role::Host);
    Identity id;
    Pin expected;
    CHECK(id.init(random_bytes,{}) && id.pin(expected));
    Node node({123,2540,50});
    Mailbox mail;
    Trust trust;
    ClientEvents events;
    struct Slot { Pipe pipe; std::optional<Channel> server; };
    Slot tcp, usb;
    bool vbus=true, key=false;
    static unsigned saved=0;
    provisioning::Profile example;
    CHECK(example.assign(1,"测试网络","fixture-only"));
    unsigned early_tcp=0;
    pc::Link client(host,events,[&](const pc::Endpoint&,Kind kind)->std::unique_ptr<pc::Stream> {
        bool serial=kind==Kind::Cdc;
        if (serial && !vbus) throw pc::Error("unplugged");
        auto& slot=serial?usb:tcp;
        slot.server.reset();
        slot.pipe={};
        slot.server.emplace(node,mail,serial?Link::Cdc:Link::Tcp,device_clock);
        if (!slot.server->start(id,trust,slot.pipe.s3())) {
            // M1 may try TCP in the same poll that it sends USB CONFIRM.
            // Until this reaches the device the real listener is closed.
            CHECK(!serial && !trust.paired());
            slot.server.reset();
            ++early_tcp;
            throw pc::Error("pairing not committed");
        }
        return std::make_unique<ClientStream>(slot.pipe,serial);
    });
    events.link=&client;
    client.configure({"127.0.0.1",7401,99},{});
    CHECK(client.pair(device_clock()));
    CHECK(!client.provision(example));
    Output outputs{};
    TickWait pace;
    Ms prev=device_clock(),max_gap=0;
    node.state.sound().outputs_applied(false,false,prev);
    std::vector<uint8_t> pwm, expected_pwm, synthetic_play;
    auto pass=[&] {
        const auto now=device_clock();
        max_gap=std::max(max_gap,now-prev);
        auto& sound=node.state.sound();
        if (sound.running()) {
            CHECK(sound.amp() && !node.capture().recording);
            for (Ms i=0;i<(now-prev)*16;++i) pwm.push_back(sound.sample());
        }
        prev=now;
        outputs=node.state.tick({now,4050,vbus,false,key});
        sound.outputs_applied(sound.busy(now),sound.amp(),now);
        client.poll(device_clock());
        for (int i=0;i<3;++i) {
            auto b=events.synth.next(device_clock());
            if (!b) break;
            CHECK(b->size()==pcm_length+4);
            synthetic_play.insert(synthetic_play.end(),b->begin(),b->end());
            for (size_t at=4;at<b->size();at+=2)
                expected_pwm.push_back(uint8_t(128+int16_t(pc::le16(*b,at))*114/32768));
            client.send(pc::Type::Play,std::move(*b));
        }
        for (auto* slot:{&usb,&tcp}) if (slot->server) {
            auto action=slot->server->service([](View blob) {
                provisioning::Profile expected_profile;
                CHECK(expected_profile.assign(1,"测试网络","fixture-only"));
                CHECK(std::equal(blob.begin(),blob.end(),expected_profile.bytes().begin(),expected_profile.bytes().end()));
                ++saved;return true;
            });
            if (action==Step::SavePair) {
                CHECK(slot==&usb && trust.store(slot->server->peer()));
            }
            if (action!=Step::Continue) slot->server.reset();
        }
        pace();
    };
    auto until=[&](auto cond,Ms wait,std::source_location here=std::source_location::current()) {
        auto deadline=device_clock()+wait;
        while (!cond()) {
            if (device_clock()>=deadline)
                throw std::runtime_error("USB check at line "+std::to_string(here.line())+
                    " exceeded "+std::to_string(wait)+" ms, tcp="+std::to_string(events.tcp)+
                    " usb="+std::to_string(events.usb)+" losses="+std::to_string(events.losses)+
                    " largest control gap ms="+std::to_string(max_gap));
            pass();
        }
    };
    auto delay=[&](Ms n) {
        auto end=device_clock()+n;
        until([&]{return device_clock()>=end;},n+200);
    };
    until([&]{return events.number && node.state.pairing();},2000);
    auto s=node.state.screen(device_clock());
    CHECK(s.code==int(*events.number) && !client.online());
    std::ifstream file("assets.bin",std::ios::binary);
    pc::Bytes table{std::istreambuf_iterator<char>(file),{}};
    Font font;
    CHECK(font.load(table));
    std::vector<Pixel> pixels(screen_width*screen_height);
    draw(Canvas(pixels.data(),pixels.size()),s,device_clock(),font);
    node.state.code_shown(s.code);
    client.approve((*events.number+1)%1000000);
    delay(45); key=true; delay(80); key=false; delay(460);
    CHECK(!trust.paired() && events.paired==Pin{} && !client.online());
    client.approve(*events.number);
    until([&]{return trust.paired() && events.paired==expected;},1200);
    CHECK(trust.contains(host.fingerprint()) && early_tcp==1);
    // No profile edit or manual retry. The original host must recover on its own.
    until([&]{return events.usb==1 && usb.server && usb.server->active();},4200);
    CHECK(client.provision(example) && !client.provision(example));
    until([&]{return events.wifi_ok;},1500);
    CHECK(saved==1);
    // Real SAPI and mTLS through a virtual CDC duplex pipe limited to 53/17 bytes per I/O.
    client.set({2,0,0,1});
    CHECK(events.synth.start(L"串口语音测试。",device_clock()));
    until([&]{return events.done;},10000);
    CHECK(!node.state.sound().active() && expected_pwm.size()>8000 && pwm.size()>=expected_pwm.size());
    CHECK(std::equal(expected_pwm.begin(),expected_pwm.end(),pwm.begin()));
    CHECK(std::all_of(pwm.begin()+expected_pwm.size(),pwm.end(),[](auto v){return v==128;}));
    CHECK(std::any_of(pwm.begin(),pwm.end(),[](auto v){return v>144;}));
    // Only the fixed synthetic phrase above. Neither session keys nor any microphone input.
    CHECK(synthetic_play.size()/(pcm_length+4)*Playback::samples==expected_pwm.size());
    std::ofstream trace(robot::executable_dir()/L"synthetic-cdc.play",std::ios::binary);
    trace.write(reinterpret_cast<const char*>(synthetic_play.data()),std::streamsize(synthetic_play.size()));
    trace.close(); CHECK(trace.good());
    std::cout<<"SAPI -> virtual CDC/mTLS -> PWM bit-exact: "<<expected_pwm.size()<<" samples"<<std::endl;
    auto tcp_before=events.tcp;
    vbus=false;
    usb.pipe.disconnected=true;
    pass();
    until([&]{return events.tcp==tcp_before+1 && tcp.server && tcp.server->active();},3500);
    CHECK(!client.provision(example) && saved==1);
    vbus=true;
    until([&]{return usb.server && usb.server->generation()!=0;},3300);
    delay(1400);
    CHECK(events.usb==1 && tcp.server->active() && !usb.server->active());
    until([&]{return events.usb==2 && usb.server && usb.server->active();},1450);
    CHECK(!tcp.server || !tcp.server->active());
    client.set(pc::track(2000,1200));
    until([&]{return outputs.drive.tilt_us!=0;},280);
    vbus=false;
    usb.pipe.disconnected=true;
    pass();
    CHECK(!outputs.drive.enable && !node.capture().generation);
    until([&]{return events.tcp==tcp_before+2 && tcp.server && tcp.server->active();},3500);
    CHECK(events.ids.size()==events.tcp+events.usb && events.ids.size()>=4);
    CHECK(events.losses==events.ids.size()-1 && !outputs.drive.enable);
    // Saturate only the S3 transmit path, leaving the local safety clock running.
    pc::Bytes ram(2*jpeg_max), large(jpeg_max,0x33);
    large.front()=large[jpeg_max-2]=0xff;
    large[1]=0xd8;
    large.back()=0xd9;
    mail.attach(ram);
    // Source removal invalidates admission even if battery RUN stays above threshold.
    client.set(pc::track(-2500,1800));
    delay(350);
    CHECK(!outputs.drive.enable);
    delay(2000);
    client.set(pc::track(-2500,1800));
    until([&]{return outputs.drive.tilt_us!=0 && !tcp.server->pending();},285);
    CHECK(mail.jpeg(node.capture(),large,device_clock()));
    // F2 adds pose telemetry. Wait for the actual JPEG to start so the blocked
    // packet cannot accidentally be a short non-media status report.
    until([&]{return tcp.server && tcp.server->sending_jpeg();},100);
    tcp.pipe.congested=true;
    pass();
    CHECK(tcp.server && tcp.server->sending_jpeg() && outputs.drive.enable);
    delay(330);
    CHECK(!outputs.drive.enable && tcp.server && tcp.server->pending());
    node.cover_trip.raise();
    mail.discard();
    CHECK(tcp.server->service()==Step::Close);
    tcp.server.reset();
    CHECK(!node.capture().generation);
    CHECK(std::all_of(ram.begin(),ram.end(),[](uint8_t b){return b==0;}));
    client.close();
    std::cout<<"M1 link pairing, bad/good code, TCP to 2 s CDC to fresh TCP, "
                 "blocked 128 KiB JPEG: lease cut and privacy abort OK"<<std::endl;
}
}
int main(int argc,char** argv) try {
    if (argc==2) { CHECK(std::string(argv[1])=="handoff"); handoff(); return 0; }
    pc::Identity pc1(pc::Identity::Role::Host), pc2(pc::Identity::Role::Host), pc3(pc::Identity::Role::Host);
    Identity d, restored;
    Pin pin{}, saved{};
    CHECK(d.init(random_bytes,{}) && d.pin(pin));
    std::array<uint8_t,256> der{};
    const auto n=d.save(der);
    CHECK(n && restored.init(random_bytes,View(der).first(n)) && restored.pin(saved) && pin==saved);
    SecureZeroMemory(der.data(),der.size());
    Trust t;
    CHECK(!exchange(d,pc1,t,Link::Tcp,pin,false));
    CHECK(exchange(d,pc1,t,Link::Cdc,{},true));
    CHECK(!t.paired() && t.store(pc1.fingerprint()) && t.has_space());
    CHECK(exchange(restored,pc1,t,Link::Tcp,pin,false));
    CHECK(exchange(d,pc1,t,Link::Cdc,pin,false));
    CHECK(!exchange(d,pc2,t,Link::Tcp,pin,false));
    CHECK(!exchange(d,pc1,t,Link::Tcp,pc2.fingerprint(),false));
    CHECK(exchange(d,pc2,t,Link::Cdc,{},true));
    CHECK(t.store(pc2.fingerprint()) && !t.has_space());
    CHECK(!t.store(pc3.fingerprint()) && !exchange(d,pc3,t,Link::Cdc,{},true));
    CHECK(exchange(d,pc2,t,Link::Tcp,pin,false));
    std::cout<<"M1 mTLS, USB exporter, two slots, wrong key rejection, key restore OK"<<std::endl;
} catch (const std::exception& e) { std::cerr<<e.what()<<std::endl; return 1; }
