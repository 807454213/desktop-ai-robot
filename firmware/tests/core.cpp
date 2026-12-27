#include "check.hpp"
#include "board/pins.hpp"
#include "core/session.hpp"
#include "core/node.hpp"
#include "protocol/frame.hpp"
#include <iostream>
#include <vector>

using namespace device;
namespace pc = robot::wire;
namespace {
constexpr Calibration cal{123,2540,50};
constexpr auto U(auto v) { return uint8_t(v); }
using pc::Bytes;

Bytes packet(Type t, uint32_t gen, uint32_t seq, Bytes data={}) {
    return pc::encode({pc::Type(t),gen,seq,0xf0fffffe,std::move(data)});
}
void framing() {
    const auto hello=packet(Type::Hello,0x78563412,1);
    CHECK(hello==Bytes({0x52,0x42,1,1,0,0,24,0,0x12,0x34,0x56,0x78,1,0,0,0,
                        0xfe,0xff,0xff,0xf0,0,0,0,0}));
    Bytes all=hello;
    std::vector<Bytes> commands{{1},{2,0,5,15},pc::track(-6000,3000),pc::track(6000,-2000),
        {4,100,0},pc::text(pc::Op::Text,"桌面机器人"),pc::number(pc::Op::Timer,86400),
        pc::number(pc::Op::Alarm,1439),{8,1},{9,4},pc::text(pc::Op::Schedule,std::string(511,'z'))};
    unsigned seq=1;
    for (auto& c:commands) {
        auto part=packet(Type::Set,0x78563412,++seq,c);
        all.insert(all.end(),part.begin(),part.end());
    }
    for (size_t split=0; split<=all.size(); ++split) {
        Parser p;
        unsigned n=0;
        auto check=[&](const Frame& f) {
            CHECK(f.gen==0x78563412 && f.seq==n+1);
            if (n) CHECK(Bytes(f.data.begin(),f.data.end())==commands.at(n-1));
            ++n;
            return true;
        };
        CHECK(p.feed(View(all).first(split),check));
        CHECK(p.feed(View(all).subspan(split),check));
        CHECK(n==seq);
    }
    for (unsigned pos : {0,2,3,4,6,8,12,20}) {
        auto bad=hello;
        if (pos==8 || pos==12) put32(&bad[pos],0);
        else bad[pos]^=0xff;
        Parser parser;
        auto reject=[](const Frame&) -> bool { throw std::runtime_error("bad header accepted"); };
        CHECK(!parser.feed(bad,reject));
        CHECK(!parser.feed(hello,reject));
    }
    for (unsigned len:{0u,513u,0x80000000u,0xffffffffu}) {
        auto bad=hello;
        bad[3]=5;
        put32(&bad[20],len);
        Parser parser;
        CHECK(!parser.feed(bad,[](const Frame&){return true;}));
    }
    for (Bytes cmd:std::vector<Bytes>{{},{1,0},{2,3,1,0},{2,0,6,4},{2,1,5,16},{3,0,0,0,0x80},
        {3,0x71,0x17,0,0},{4,0,101},{5},pc::number(pc::Op::Timer,0),
        pc::number(pc::Op::Alarm,1440),{8,2},{9,5},{10},{11}})
        CHECK(!valid_command(cmd));
    for (const auto& [t,n]:std::vector<std::pair<Type,unsigned>>{
            {Type::Caps,4},{Type::Caps,8},{Type::Event,1},{Type::State,4},{Type::State,8},{Type::Ack,4},{Type::Ping,0},
            {Type::Error,512},{Type::Pcm,640},{Type::Jpeg,jpeg_max}}) {
        Header h{};
        CHECK(make_header(h,t,0x1234,70,0x100000003ULL,n));
        Bytes out(h.begin(),h.end());
        out.resize(h.size()+n,1);
        pc::Decoder decoder;
        int got=0;
        for (size_t i=0;i<out.size();i+=37) {
            decoder.feed(View(out).subspan(i,std::min<size_t>(37,out.size()-i)),[&](pc::Frame&& f){
                CHECK(f.type==pc::Type(t) && f.seq==70 && f.generation==0x1234 && f.mono_ms==3);
                CHECK(f.data.size()==n); ++got;
            });
        }
        CHECK(got==1);
    }
    Header h{};
    CHECK(!make_header(h,Type::Jpeg,1,1,1,jpeg_max+1));
    CHECK(!make_header(h,Type::Pcm,1,1,1,639));
    std::cout<<all.size()+1<<" cuts plus PC decoder round trip"<<std::endl;
}
void motion() {
    CHECK(Calibration{123}.admission_mv()==3800);
    CHECK(Calibration{158}.admission_mv()==3900);
    Motion safe_default;
    Motion m(cal);
    for (Ms t=0;t<=2000;t+=10) {
        safe_default.sample(4200,t);
        m.sample(3800,t);
        CHECK(!safe_default.track(9,6000,-2000,t));
        if (t<2000) CHECK(!m.track(9,6000,-2000,t));
    }
    CHECK(!m.track(9,399,-399,2000));
    CHECK(m.track(9,6000,-2000,2000));
    int px=0, py=0;
    for (Ms t=2010;t<=4000;t+=10) {
        m.sample(3700+(t==2010?100:0),t);
        if (t%200==0) m.track(9,6000,-2000,t);
        Drive d=m.tick(9,t);
        CHECK(std::abs(m.pan()-px)+std::abs(m.tilt()-py)<=60);
        CHECK(std::abs(m.pan()-px)<=60);
        CHECK(std::abs(m.tilt()-py)<=60);
        CHECK(m.pan()>=px && m.tilt()<=py);
        px=m.pan(); py=m.tilt();
        if (t<2060) CHECK(d.enable && !d.pan_us && !d.tilt_us);
        else if (t<2160) CHECK(d.enable && d.pan_us && !d.tilt_us);
        else if (t<3860) CHECK(d.enable && d.pan_us && d.tilt_us);
        else CHECK(d==Drive{});
    }
    CHECK(px==6000 && py==-2000);
    CHECK(!m.track(9,0,0,4000)); // source is still at 3.70 V
    for (Ms t=4010;t<=6010;t+=10) m.sample(3900,t);
    CHECK(m.track(9,0,0,6010));
    CHECK(m.tick(9,6010).enable);
    m.sample(3400,6020);
    CHECK(!m.tick(9,6020).enable);
    for (Ms t=6030;t<=8030;t+=10) { m.sample(3900,t); CHECK(!m.tick(9,t).enable); }
    CHECK(m.track(9,0,0,8030));
    CHECK(!m.tick(10,8030).enable);
    CHECK(m.track(10,0,0,8030));
    CHECK(!m.tick(10,8071).enable);
    m.source_removed();
    m.sample(3900,8080);
    CHECK(!m.ready(8080) && !m.track(10,6000,0,8080));
    for (Ms t=8090;t<10080;t+=10) {m.sample(3900,t); CHECK(!m.ready(t));}
    m.sample(3900,10080);
    CHECK(m.ready(10080));
    m.sample(0,10090);
    CHECK(!m.ready(10090));
}
struct Rig {
    Control c{cal};
    Ms now{};
    bool usb{}, privacy{}, pressed{};
    int mv=4100;
    Output out{};
    void advance(Ms target) {
        CHECK(target>=now);
        do { now=std::min(now+5,target); out=c.tick({now,mv,usb,privacy,pressed}); } while (now<target);
    }
    void tap() { pressed=true; advance(now+50); pressed=false; advance(now+50); }
    void click() { tap(); advance(now+360); }
    void active(Session& s) {
        CHECK(s.feed(c,packet(Type::Hello,12,1),now));
        Reply r;
        CHECK(s.next(c,r,now) && r.type==Type::Caps);
        CHECK(s.feed(c,packet(Type::Set,12,2,{2,0,5,15}),now));
    }
};
void endurance() {
    static_assert(!Calibration{123,2701,50}.released());
    for(int i=0;i<6;++i){
        Rig r; r.usb=true;
        r.c.allow_panel_test(i!=0);
        r.advance(500); r.pressed=true; r.advance(1050);
        r.pressed=false; r.advance(1100);
        CHECK(!r.c.media().generation && !r.out.drive.enable && !r.c.pairing());
        CHECK(!r.c.panel_test(1,r.now) == (i==0));
        if(i==1) {
            for(int j=1;j<=6;++j) {
                CHECK(r.c.screen(r.now).pattern==j); r.advance(r.now+1000);
            }
        } else if(i==2) r.privacy=true;
        else if(i==3) r.usb=false;
        else if(i==4) r.mv=3400;
        else if(i==5) {
            CHECK(r.c.begin_pair(123456,r.now));
            r.click(); CHECK(!r.c.confirming());
        }
        r.advance(r.now+10); r.privacy=false; r.usb=true; r.mv=4100; r.advance(r.now+300);
        CHECK(!r.c.screen(r.now).pattern);
        CHECK(r.c.screen(r.now).drops==unsigned(i==4));
    }
    Rig r; r.advance(3000);
    for(unsigned i=0;i<100;++i) {
        r.usb=true;r.advance(r.now+5);
        CHECK(r.c.bind(Link::Tcp,2*i+1,r.now));
        CHECK(r.c.bind(Link::Cdc,2*i+2,r.now));
        r.usb=false;r.advance(r.now+5);
        CHECK(!r.c.media().generation && !r.out.drive.enable);
    }
    Motion m(cal);
    Ms t=0;
    for(;t<2100;t+=10)m.sample(4100,t);
    for(int i=0;i<10000;++i){
        int sign=i%2?1:-1;
        for(int j=0;j<400;++j,t+=10){
            m.sample(4100,t);
            if(j%10==0)m.track(1,sign*6000,sign*2000,t);
            int x=m.pan(),y=m.tilt();
            auto d=m.tick(1,t);
            CHECK(std::abs(m.pan()-x)+std::abs(m.tilt()-y)<=60);
            CHECK(!d.tilt_us || (d.pan_us && d.enable));
        }
        CHECK(m.pan()==sign*6000 && m.tilt()==sign*2000);
        m.stop();
    }
    for(int i=0;i<1000;++i){
        r.privacy=true;r.advance(r.now+5);
        CHECK(r.c.privacy()&&!r.c.media().generation&&!r.out.drive.enable);
        r.privacy=false;r.advance(r.now+270);
        const auto before=r.c.screen(r.now).status;
        r.click();CHECK(!r.c.privacy() && r.c.screen(r.now).status!=before);
    }
    for(int i=0;i<100;++i){
        Rig t;t.advance(400);Session peer(Link::Tcp,t.now);t.active(peer);
        t.pressed=true;t.advance(t.now+550);CHECK(t.c.media().recording);
        t.pressed=false;t.advance(t.now+50);CHECK(!t.c.media().recording);
        CHECK(t.c.screen(t.now).look==Look::Think);
        t.privacy=true;t.advance(t.now+5);CHECK(t.c.screen(t.now).look==Look::Normal);
    }
    // Advance the real controller through 72 virtual hours at a 10 ms sample period.
    r.advance(r.now+500);
    for(Ms k=0;k<72ULL*3600000;k+=10) {
        auto out=r.c.tick({r.now+k,4000,false,(k%60000)<1500,false});
        CHECK(!out.drive.enable && !out.sleep && !out.cue);
    }
}
void handoff() {
    Rig r;
    r.advance(2100);
    Session wifi(Link::Tcp,r.now);
    r.active(wifi);
    auto cmd=packet(Type::Set,12,3,pc::track(3000,1000));
    CHECK(wifi.feed(r.c,cmd,r.now));
    r.advance(2200);
    CHECK(r.out.drive.enable);
    CHECK(wifi.feed(r.c,cmd,r.now));
    CHECK(wifi.feed(r.c,packet(Type::Set,13,4,pc::track(2000,-2000)),r.now));
    r.advance(2399); CHECK(r.out.drive.enable);
    r.advance(2400); CHECK(!r.out.drive.enable);
    r.usb=true; r.advance(2410);
    Session probe(Link::Cdc,r.now);
    CHECK(probe.feed(r.c,packet(Type::Hello,20,1),r.now));
    r.advance(4300);
    CHECK(wifi.owns(r.c) && !probe.owns(r.c));
    CHECK(wifi.feed(r.c,packet(Type::Set,12,4,pc::track(-3000,2000)),r.now));
    r.advance(4410); CHECK(r.out.drive.enable);
    CHECK(probe.feed(r.c,packet(Type::Time,20,2,pc::time_sync(1767254400)),r.now));
    CHECK(!wifi.owns(r.c) && probe.owns(r.c));
    CHECK(!wifi.feed(r.c,cmd,r.now));
    r.advance(4420); CHECK(!r.out.drive.enable);
    CHECK(probe.feed(r.c,packet(Type::Set,20,3,{2,0,5,7}),r.now));
    CHECK(probe.feed(r.c,packet(Type::Set,20,4,pc::track(2000,1500)),r.now));
    r.advance(4600); CHECK(r.out.drive.enable);
    r.usb=false; r.advance(4605);
    CHECK(!r.out.drive.enable && r.c.screen(r.now).link==Link::None);
    Session retry(Link::Tcp,r.now);
    CHECK(!retry.feed(r.c,packet(Type::Hello,20,1),r.now));
    Session next(Link::Tcp,r.now);
    CHECK(next.feed(r.c,packet(Type::Hello,23,1),r.now));
    r.advance(7604); CHECK(next.owns(r.c));
    r.advance(7605); CHECK(!next.owns(r.c));
    r.usb=true; r.advance(7610);
    Session too_soon(Link::Cdc,r.now);
    CHECK(too_soon.feed(r.c,packet(Type::Hello,24,1),r.now));
    r.advance(9609);
    CHECK(!too_soon.feed(r.c,packet(Type::Set,24,2,{2,0,5,7}),r.now));
}
void provisioning_checks() {
    {
        Bytes start(517);upgrade::tag(start.data(),upgrade::start,4096);
        auto p=start.data()+5;p[0]=0xe9;p[12]=9;p[23]=1;
        put32(p+32,0xabcd5432);std::memcpy(p+48,"0.2.2",6);std::memcpy(p+80,"RobotDevice",12);
        upgrade::Receiver validator;
        auto wrong=start;wrong[5+12]=0;CHECK(!validator.accept(wrong));
        CHECK(validator.accept(start)&&!validator.accept(start));
        Bytes malformed(5);upgrade::tag(malformed.data(),upgrade::commit,512);CHECK(!validator.accept(malformed));
        Rig r;r.usb=true;r.advance(2100);
        Session u(Link::Cdc,r.now);
        CHECK(u.feed(r.c,packet(Type::Hello,12,1),r.now));r.advance(4200);
        CHECK(u.feed(r.c,packet(Type::Set,12,2,{2,0,1,4}),r.now));
        Reply reply;while(u.next(r.c,reply,r.now)){}
        for(unsigned i=0;i<=8;i++){
            Bytes block=i?Bytes(i==8?5:517):start;
            if(i)upgrade::tag(block.data(),i==8?upgrade::commit:upgrade::data,512*i);
            CHECK(u.feed(r.c,packet(Type::Update,12,i+3,block),r.now)&&u.update_pending());
            CHECK(u.persist_update([](View b){return b.size()>=5;}));
            CHECK(u.next(r.c,reply,r.now)&&reply.type==Type::Update && reply.data[0]==block[0]);
            CHECK(u32(reply.data.data()+1)==std::min(4096u,(i+1)*512));
        }
        CHECK(!u.feed(r.c,packet(Type::Update,12,14,start),r.now));
        Rig wireless;wireless.advance(2100);Session tcp(Link::Tcp,wireless.now);wireless.active(tcp);
        CHECK(!tcp.feed(wireless.c,packet(Type::Update,12,3,start),wireless.now)&&!tcp.update_pending());
    }
    {
        Rig board;board.usb=true;board.advance(2100);board.c.ip(0xc0a8012a);board.c.allow_panel_test(true);
        Session usb(Link::Cdc,board.now);
        CHECK(usb.feed(board.c,packet(Type::Hello,12,1),board.now));
        Reply reply;
        CHECK(usb.next(board.c,reply,board.now)&&reply.type==Type::Caps&&reply.data[1]==0xfe);
        board.advance(board.now+2100);
        CHECK(usb.feed(board.c,packet(Type::Set,12,2,{2,0,1,4}),board.now));
        CHECK(usb.feed(board.c,packet(Type::Service,12,3,{1}),board.now));
        CHECK(usb.next(board.c,reply,board.now)&&reply.type==Type::Ack);
        CHECK(usb.next(board.c,reply,board.now)&&reply.type==Type::Service&&reply.size==8);
        CHECK(u32(reply.data.data()+4)==0xc0a8012a && reply.data[3]==1);
        CHECK(board.c.screen(board.now+4999).pattern==1&&board.c.screen(board.now+5000).pattern==0);
        CHECK(usb.feed(board.c,packet(Type::Service,12,4,{7}),board.now));
        CHECK(!board.c.screen(board.now).pattern);
        CHECK(usb.feed(board.c,packet(Type::Service,12,5,{6}),board.now));
        board.privacy=true;board.advance(board.now+100);CHECK(!board.c.screen(board.now).pattern);
    }
    for(auto path:{Link::Tcp,Link::Cdc}){
        Rig board;board.usb=true;board.advance(2100);Session s(path,board.now);
        if(path==Link::Tcp)board.active(s);else CHECK(s.feed(board.c,packet(Type::Hello,12,1),board.now));
        CHECK(!s.feed(board.c,packet(Type::Service,12,3,{2}),board.now));
        CHECK(!board.c.screen(board.now).pattern);
    }
    provisioning::Profile config;
    CHECK(!config.assign(2,"x","12345678"));
    CHECK(!config.assign(0,"","12345678"));
    CHECK(!config.assign(0,"x","1234567"));
    CHECK(!config.assign(0,"x","1234567\n"));
    CHECK(!config.assign(0,std::string(33,'x'),"12345678"));
    CHECK(!config.assign(1,"x",std::string(64,'x')));
    CHECK(config.assign(1,std::string(32,'a'),std::string(63,'b')));
    const auto cmd=packet(Type::Wifi,12,3,Bytes(config.bytes().begin(),config.bytes().end()));
    for(auto path:{Link::Tcp,Link::Cdc}) {
        Rig r;r.usb=true;r.advance(2100);
        Session s(path,r.now);
        if(path==Link::Tcp)r.active(s);
        else CHECK(s.feed(r.c,packet(Type::Hello,12,1),r.now));
        CHECK(!s.feed(r.c,cmd,r.now) && !s.wifi_pending());
    }
    Rig r;r.usb=true;r.advance(2100);
    Session pairing(Link::Cdc,r.now,true,123456);
    CHECK(pairing.feed(r.c,packet(Type::Hello,12,1),r.now));
    CHECK(!pairing.feed(r.c,cmd,r.now) && !pairing.wifi_pending());
    Session usb(Link::Cdc,r.now);
    CHECK(usb.feed(r.c,packet(Type::Hello,12,1),r.now));
    r.advance(r.now+2100);
    CHECK(usb.feed(r.c,packet(Type::Set,12,2,{2,0,1,4}),r.now));
    CHECK(usb.feed(r.c,cmd,r.now) && usb.wifi_pending());
    CHECK(!usb.persist_wifi([](View){return false;}) && !usb.wifi_pending());
    Reply reply;
    while(usb.next(r.c,reply,r.now)) CHECK(reply.type!=Type::Ack || u32(reply.data.data())!=3);
    CHECK(usb.feed(r.c,cmd,r.now) && !usb.wifi_pending());
    auto malformed=packet(Type::Wifi,12,4,Bytes(config.bytes().begin(),config.bytes().end()));
    malformed[25]=33;
    CHECK(!usb.feed(r.c,malformed,r.now) && !usb.wifi_pending());
}
void scenes() {
    Rig r;
    r.usb=true; r.advance(2100);
    CHECK(r.c.bind(Link::Cdc,12,r.now));
    unsigned seq=0;
    auto set=[&](Bytes b) {CHECK(r.c.handle({Type::Set,12,++seq,b},r.now));};
    set({2,0,1,15});
    r.click();
    CHECK(r.c.screen(r.now).status);
    for(uint8_t mode:{U(1),U(0)}) {
        set({8,1});
        set(pc::text(pc::Op::Schedule,"private"));
        CHECK(r.c.screen(r.now).text[0]=='p');
        set(pc::text(pc::Op::Text,"reply"));
        CHECK(r.c.screen(r.now).text[0]=='r');
        set({1}); set({2,mode,1,12});
        CHECK(!r.c.screen(r.now).text[0] && !r.c.screen(r.now).identified);
        CHECK(!r.c.screen(r.now+9000).text[0]);
    }
    set(pc::text(pc::Op::Schedule,"deleted"));
    set({10,0});
    CHECK(!r.c.screen(r.now).text[0]);
}
void question() {
    for (bool ask:{false,true}) {
        Rig r; r.advance(2100); Session s(Link::Tcp,r.now); r.active(s);
        if(ask) r.tap();
        r.pressed=true; r.advance(r.now+550);
        Event e{};
        CHECK(r.c.pop(e) && e==(ask?Event::Ask:Event::Talk));
        r.pressed=false; r.advance(r.now+60);
        CHECK(r.c.pop(e) && e==Event::End && !r.c.pop(e));
        r.privacy=true; r.advance(r.now+30);
        CHECK(r.c.pop(e) && e==Event::PrivacyOn);
        r.tap(); r.pressed=true; r.advance(r.now+560);
        CHECK(!r.c.pop(e) && !r.c.media().recording);
    }
}
void privacy() {
    Rig r;
    r.advance(2100);
    Session s(Link::Tcp,r.now);
    r.active(s);
    CHECK(s.feed(r.c,packet(Type::Set,12,3,pc::track(-3000,1000)),r.now));
    r.advance(2300); CHECK(r.out.drive.enable && r.c.media().fps==5);
    auto epoch=r.c.media().epoch;
    r.privacy=true;
    r.advance(2305);
    CHECK(r.c.privacy() && !r.out.drive.enable && !r.c.media().fps && r.c.media().epoch!=epoch);
    r.privacy=false; r.advance(2554); CHECK(r.c.privacy());
    r.privacy=true; r.advance(2560);
    r.privacy=false; r.advance(2814); CHECK(r.c.privacy());
    r.advance(2815); CHECK(!r.c.privacy() && !r.c.media().fps);
    CHECK(s.feed(r.c,packet(Type::Set,12,4,{2,1,1,4}),r.now));
    CHECK(s.feed(r.c,packet(Type::Set,12,5,pc::track(-3000,1000)),r.now));
    r.pressed=true; r.advance(3350);
    CHECK(r.c.media().recording && !r.c.media().fps && !r.out.drive.enable);
    CHECK(s.feed(r.c,packet(Type::Set,12,6,{1}),r.now));
    CHECK(r.c.media().recording);
    r.pressed=false; r.advance(3400);
    CHECK(!r.c.media().recording);
    CHECK(s.feed(r.c,packet(Type::Set,12,7,{2,2,5,15}),r.now));
    CHECK(!r.c.media().fps);
    r.c.sensor_fault();
    CHECK(r.c.privacy());
    r.usb=true; r.advance(3410);
    Session pair(Link::Cdc,r.now,true,123);
    CHECK(pair.feed(r.c,packet(Type::Hello,30,1),r.now));
    CHECK(r.c.screen(r.now).code==123 && !s.owns(r.c));
    Reply reply;
    CHECK(pair.next(r.c,reply,r.now) && reply.type==Type::Caps);
    r.advance(3420);
    r.c.code_shown(999999);
    r.click();
    CHECK(!r.c.confirming());
    r.c.code_shown(r.c.screen(r.now).code);
    r.advance(r.now+10);
    r.click();
    CHECK(pair.next(r.c,reply,r.now) && reply.type==Type::Event && reply.data[0]==6);
    CHECK(pair.feed(r.c,packet(Type::Event,30,2,{6}),r.now));
    CHECK(pair.commit_pair());
    pair.drop(r.c);
    Session unexpected(Link::Cdc,r.now,true,767234);
    CHECK(unexpected.feed(r.c,packet(Type::Hello,31,1),r.now));
    CHECK(!unexpected.feed(r.c,packet(Type::Event,31,2,{6}),r.now));
    CHECK(!unexpected.commit_pair() && !r.c.pairing());
}
void media() {
    Mailbox q;
    Bytes ram(jpeg_max*2);
    q.attach(ram);
    Media live{1,3,5,false,true};
    Bytes jpg{255,216,1,255,217};
    CHECK(!q.jpeg(live,Bytes{1,2,3,4},1));
    CHECK(!q.jpeg(live,Bytes(jpeg_max+1,0),1));
    CHECK(q.jpeg(live,jpg,5));
    jpg[2]=2;
    CHECK(q.jpeg(live,jpg,6));
    Pcm work{};
    auto current=q.take(live,work,7);
    CHECK(current.slot>=0 && current.payload[2]==2);
    jpg[2]=3;
    CHECK(q.jpeg(live,jpg,8));
    CHECK(current.payload[2]==2);
    q.discard();
    CHECK(q.take(live,work,10).payload.empty() && current.payload[2]==2);
    q.release(current);
    CHECK(std::all_of(ram.begin(),ram.end(),[](uint8_t b){return b==0;}));
    CHECK(q.jpeg(live,jpg,11));
    CHECK(q.take({1,4,5},work,12).payload.empty());
    CHECK(q.jpeg(live,jpg,13));
    CHECK(q.take({2,3,5},work,14).payload.empty());
    CHECK(q.jpeg(live,jpg,15));
    CHECK(q.take(live,work,315).payload.empty());
    Media voice{1,4,0,true};
    Vad gate;
    {
        Pcm mic{};
        for(unsigned i=0;i<pcm_length;i+=2)put16(&mic[i],uint16_t(i%4?100:-100));
        for(int i=0;i<50;++i)CHECK(!gate.accept(mic));
        CHECK(gate.floor()>9000&&gate.floor()<=10000);
        for(unsigned i=0;i<pcm_length;i+=2)put16(&mic[i],uint16_t(i%4?1000:-1000));
        CHECK(gate.accept(mic));gate.condition(mic);
        CHECK(int16_t(u16(&mic[2]))>1000&&int16_t(u16(&mic[2]))<1100);
        put16(&mic[0],32768);gate.condition(mic);
        CHECK(int16_t(u16(&mic[0]))==-24000);
        gate.reset();CHECK(gate.floor()==0);
    }
    Pcm quiet{}, audio{};
    CHECK(!gate.accept(quiet));
    for (size_t i=0;i<audio.size();i+=2) put16(&audio[i],1000);
    CHECK(!gate.accept(audio)); // DC offset alone is not speech
    for (size_t i=0;i<audio.size();i+=4) put16(&audio[i],uint16_t(-1000));
    CHECK(gate.accept(audio));
    for (int i=0;i<24;++i) CHECK(gate.accept(quiet));
    CHECK(!gate.accept(quiet));
    CHECK(!q.pcm(live,audio,11));
    CHECK(!q.pcm(voice,View(audio).first(639),11));
    for (int i=0;i<8;++i) CHECK(q.pcm(voice,audio,11+i));
    CHECK(!q.pcm(voice,audio,21));
    CHECK(q.take(voice,work,24).payload.size()==640 && work==audio);
    CHECK(q.take({1,5,0,true},work,25).payload.empty());
    CHECK(q.pcm(voice,audio,41) && q.take(voice,work,201).payload.empty());
    Rig r;
    r.advance(2100);
    Session peer(Link::Tcp,r.now);
    r.active(peer);
    CHECK(peer.feed(r.c,packet(Type::Set,12,3,pc::track(2000,-1000)),r.now));
    r.advance(2300); CHECK(r.out.drive.tilt_us);
    auto stream=packet(Type::Set,12,4,{1}), tail=packet(Type::Set,12,5,pc::track(-2000,1000));
    stream.insert(stream.end(),tail.begin(),tail.end());
    CHECK(peer.feed(r.c,stream,r.now));
    r.advance(2305); CHECK(!r.out.drive.enable);
    CHECK(peer.feed(r.c,packet(Type::Set,12,6,pc::track(-2000,1000)),r.now));
    r.advance(2350); CHECK(r.out.drive.enable);
    auto bad=packet(Type::Ping,12,7);
    put32(&bad[20],0xfffffff0);
    CHECK(!peer.feed(r.c,bad,r.now));
    r.advance(2355); CHECK(!r.out.drive.enable && !r.c.media().generation);
}
void playback() {
    static_assert(Playback::duty(-32768)==14 && Playback::duty(0)==128 && Playback::duty(32767)==241);
    static_assert(play_limit==pc::play_limit && play_window==pc::play_window && pcm_length==pc::pcm_size);
    auto block=[](uint16_t id, uint16_t tag) {
        Bytes b(4+pcm_length);
        pc::put16(b,0,id);pc::put16(b,2,tag);
        for (size_t k=4;k<b.size();k+=2) pc::put16(b,k,k%4?0x8000:0x7fff);
        return b;
    };
    const auto one=block(1,play_last);
    auto pair=packet(Type::Play,12,4,one);
    auto more=packet(Type::Play,12,5,{1,0,255,255});
    pair.insert(pair.end(),more.begin(),more.end());
    for (size_t split=0;split<=pair.size();++split) {
        Parser p;
        size_t n=0;
        auto got=[&](const Frame& f) {
            CHECK(f.type==Type::Play && f.gen==12 && f.seq==n+4);
            CHECK(f.data.size()==(n?4:644)); ++n; return true;
        };
        CHECK(p.feed(View(pair).first(split),got) && p.feed(View(pair).subspan(split),got) && n==2);
    }
    for (const auto& bad: {Bytes{1,0,0,0},Bytes{0,0,255,255},Bytes(643),block(0,0),block(1,1499),
                             block(1,play_last|1500),block(1,play_cancel)}) {
        auto frame=packet(Type::Play,12,4,one); frame.resize(24);
        pc::put32(frame,20,uint32_t(bad.size())); frame.insert(frame.end(),bad.begin(),bad.end());
        Parser parser;
        CHECK(!parser.feed(frame,[](const Frame&){return true;}));
        bool threw=false;
        try { (void)packet(Type::Play,12,4,bad); } catch(const pc::Error&) {threw=true;}
        CHECK(threw);
    }
    // Delayed actuator dispatch must not spend the analogue settling time
    // in a task queue. Use a future tick for the GPIO timestamp (rounded up).
    {
        Playback io;
        io.outputs_applied(false,false,0);
        CHECK(io.receive(one,1,true));
        io.tick(101); CHECK(io.needs_carrier() && !io.amp() && io.sample()==128);
        io.outputs_applied(false,false,110); // no clock started
        io.tick(140); CHECK(!io.amp());
        io.outputs_applied(true,false,141);
        io.tick(140); CHECK(!io.amp()); // no unsigned wrap
        io.tick(165); CHECK(!io.amp());
        io.tick(166); CHECK(io.amp() && !io.running());
        io.tick(340); CHECK(!io.running() && io.sample()==128);
        io.outputs_applied(true,false,350);
        io.tick(550); CHECK(!io.running());
        io.outputs_applied(true,true,551);
        io.tick(705); CHECK(!io.running());
        io.tick(706); CHECK(io.running() && io.sample()==241);
        io.reset(); // session close: discard all samples, keep the physical tail
        CHECK(!io.amp() && !io.active() && io.busy(800) && io.sample()==128);
        io.outputs_applied(true,false,801);
        CHECK(io.busy(950) && !io.busy(951));
        CHECK(io.receive(one,810,true)); // fresh session, no inherited stream ID
        io.outputs_applied(true,false,811);
        io.tick(950); CHECK(!io.amp());
        io.tick(951); CHECK(io.amp());
        io.outputs_applied(true,true,952);
        io.tick(1107); CHECK(io.running());
        io.abort(1108);
        io.tick(1400); CHECK(io.active() && !io.amp() && io.sample()==128);
        io.outputs_applied(true,false,1401);
        io.tick(1550); CHECK(io.busy(1550));
        io.tick(1551); CHECK(!io.busy(1551));
        std::array<uint8_t,4> notice{};
        CHECK(io.report(notice) && u16(notice.data())==1 && u16(notice.data()+2)==play_failed);
        CHECK(!io.receive({},1600,true));
    }
    Playback p;
    std::array<uint8_t,4> feedback{};
    auto ack=[&](uint16_t id,uint16_t status) {
        CHECK(p.report(feedback) && u16(feedback.data())==id && u16(feedback.data()+2)==status);
        CHECK(!p.report(feedback));
    };
    CHECK(p.receive(one,0,true) && p.active() && p.speech() && !p.amp());
    p.tick(24); CHECK(!p.amp());p.tick(25);CHECK(p.amp() && p.sample()==128);
    p.tick(179); CHECK(!p.running());
    p.tick(180); CHECK(p.running());
    for (size_t i=0;i<320;++i) CHECK(p.sample()==(i%2?14:241));
    p.tick(200); ack(1,1); CHECK(!p.amp() && p.active() && p.sample()==128);
    p.tick(349); CHECK(p.active()); p.tick(350); ack(1,play_done);
    CHECK(p.receive(one,351,true) && !p.active());
    CHECK(p.receive(block(2,0),352,false)); ack(2,play_failed);
    CHECK(p.receive(block(2,0),353,true) && !p.active());
    for (uint16_t id=3;id<=9;++id) {
        const Ms start=1000*id;
        const auto b=block(id,0);
        CHECK(p.receive(b,start,true));
        switch(id) {
        case 3: CHECK(p.receive(b,start+1,true));break; // repeated index
        case 4: CHECK(p.receive(block(id,2),start+1,true));break; // gap
        case 5: p.tick(start+401);break; // stalled prebuffer
        case 6:
            for (uint16_t i=1;i<=Playback::capacity;++i) CHECK(p.receive(block(id,i),start+1,true));
            break; // overflow
        case 7: case 8:
            for (uint16_t i=1;i<4;++i) CHECK(p.receive(block(id,i),start+1,true));
            p.tick(start+25);p.tick(start+180);
            CHECK(p.running());
            if (id==7) {
                for (int i=0;i<4*320;++i) CHECK(p.sample()!=128);
                CHECK(p.sample()==128);p.tick(start+261); // underrun
            } else p.tick(start+300); // dead sample clock
            break;
        case 9: CHECK(p.receive(Bytes{9,0,255,255},start+1,true));break;
        }
        CHECK(!p.amp() && p.sample()==128);
        p.tick(start+620); ack(id,play_failed);
        CHECK(p.receive(b,start+630,true) && !p.active());
    }
    for (unsigned kind=0;kind<2;++kind) {
        const Ms at=11000+kind*1000;
        p.cue(at,kind!=0); p.tick(at+25); p.tick(at+180);
        CHECK(p.running() && !p.speech());
        int nonzero=0, samples=kind?2880:1280;
        for(int i=0;i<samples;++i) if (p.sample()!=128) ++nonzero;
        CHECK(nonzero>samples*3/4);
        p.tick(at+180+samples/16); p.tick(at+550);
        CHECK(!p.active() && !p.report(feedback));
    }
    Rig r;
    r.usb=true; r.advance(2100);
    Session s(Link::Tcp,r.now);r.active(s);
    {
        Rig interrupt;interrupt.advance(500);
        Session speaking(Link::Tcp,interrupt.now);interrupt.active(speaking);
        CHECK(speaking.feed(interrupt.c,packet(Type::Set,12,3,{2,0,0,1}),interrupt.now));
        interrupt.tap();interrupt.advance(interrupt.now+240);
        CHECK(speaking.feed(interrupt.c,packet(Type::Play,12,4,one),interrupt.now));
        CHECK(interrupt.c.screen(interrupt.now).look==Look::Speak);
        interrupt.advance(interrupt.now+110);
        CHECK(!interrupt.c.sound().amp()&&!interrupt.c.screen(interrupt.now).status);
        interrupt.advance(interrupt.now+170);
        CHECK(!interrupt.c.sound().active()&&!interrupt.c.screen(interrupt.now).status);
    }
    Session probe(Link::Cdc,r.now);
    CHECK(probe.feed(r.c,packet(Type::Hello,159,1),r.now));
    CHECK(!probe.feed(r.c,packet(Type::Play,159,2,one),r.now));
    CHECK(!r.c.sound().active() && s.owns(r.c));
    CHECK(s.feed(r.c,packet(Type::Set,12,3,{2,0,0,1}),r.now));
    CHECK(s.feed(r.c,packet(Type::Play,12,4,one),r.now));
    r.advance(2280);
    CHECK(r.c.sound().running() && r.c.sound().sample()==241);
    CHECK(s.feed(r.c,packet(Type::Play,12,4,one),r.now)); // replayed sequence never reaches buffer
    CHECK(r.c.sound().sample()==14);
    r.mv=3399; r.advance(2285);
    CHECK(!r.c.sound().amp() && r.c.sound().sample()==128);
    r.mv=4100; r.advance(2500);
    CHECK(s.feed(r.c,packet(Type::Play,12,5,one),r.now) && !r.c.sound().active());
    CHECK(s.feed(r.c,packet(Type::Play,12,6,block(2,play_last)),r.now));
    r.advance(2680); CHECK(r.c.sound().running());
    CHECK(s.feed(r.c,packet(Type::Set,12,7,{1}),r.now));
    CHECK(!r.c.sound().amp() && r.c.sound().sample()==128);
    r.advance(2870);
    CHECK(s.feed(r.c,packet(Type::Play,12,8,block(3,play_last)),r.now));
    s.drop(r.c);
    CHECK(!r.c.sound().active() && r.c.sound().sample()==128);
    r.c.speaker_ready(false); CHECK(!(r.c.snapshot().bytes[0]&HasSpeaker));

    // A timer that fires during speech interrupts it, waits for the amp tail, then rings.
    // Muting during that tail cancels the deferred chime. Late audio cannot resume.
    for (bool mute:{false,true}) {
        Rig a; a.advance(2100);
        Session link(Link::Tcp,a.now); a.active(link);
        auto send=[&](Type t,unsigned seq,const Bytes& data) {
            CHECK(link.feed(a.c,packet(t,12,seq,data),a.now));
        };
        send(Type::Set,3,{2,0,0,1});
        send(Type::Set,4,pc::number(pc::Op::Timer,1));
        a.advance(2900); send(Type::Play,5,one);
        a.advance(3080); CHECK(a.c.sound().running() && a.c.sound().sample()==241);
        a.advance(3100); CHECK(a.out.cue && !a.c.sound().amp() && a.c.sound().sample()==128);
        if (mute) send(Type::Set,6,{2,1,0,0});
        a.advance(3245); CHECK(a.c.sound().speech() && !a.c.sound().amp());
        a.advance(3250);
        CHECK(!a.c.sound().speech() && a.c.sound().active()==!mute);
        CHECK(a.c.sound().report(feedback) && u16(feedback.data())==1 &&
              u16(feedback.data()+2)==play_failed);
        send(Type::Play,7,one);
        a.advance(3430);
        CHECK(a.c.sound().running()==!mute && !a.c.sound().speech());
        int audible=0;
        for(int i=0;i<2880;++i) audible+=a.c.sound().sample()!=128;
        CHECK(mute?audible==0:audible>2100);
        a.advance(3600); CHECK(!a.c.sound().active());
        send(Type::Play,8,block(2,play_last));
        CHECK(!a.c.sound().active() && a.c.sound().report(feedback) &&
              u16(feedback.data()+2)==play_failed);
    }
}
void offline() {
    Rig r;
    r.advance(2100);
    Session s(Link::Tcp,r.now);
    r.active(s);
    CHECK(r.c.screen(r.now).minutes<0 && !r.out.cue);
    CHECK(s.feed(r.c,packet(Type::Set,12,3,pc::number(pc::Op::Alarm,481)),r.now));
    r.advance(3200);
    CHECK(!r.out.cue);
    CHECK(s.feed(r.c,packet(Type::Time,12,4,pc::time_sync(1735689655)),r.now));
    CHECK(s.feed(r.c,packet(Type::Set,12,5,pc::number(pc::Op::Timer,12)),r.now));
    r.advance(6300);
    CHECK(r.c.screen(r.now).link==Link::None && r.c.screen(r.now).seconds_left==9);
    r.advance(8200);
    CHECK(r.c.screen(r.now).notice && r.c.screen(r.now).minutes==481);
    r.advance(9100); CHECK(r.out.cue);
    r.click(); CHECK(!r.c.screen(r.now).notice);
    r.tap(); r.tap(); CHECK(r.c.preferences().muted);
    r.advance(16100); CHECK(r.c.screen(r.now).notice && !r.out.cue);
    r.advance(20500); r.click(); CHECK(r.c.screen(r.now).status);
    r.mv=0; r.advance(26000); CHECK(!r.out.sleep && !r.out.drive.enable);
    r.mv=3400; r.advance(31000); CHECK(!r.out.sleep);
    r.advance(31005); CHECK(r.out.sleep);
}
}
int main(int argc, char** argv) try {
    CHECK(argc==2);
    const std::string name=argv[1];
    if (name=="provisioning") provisioning_checks();
    else if (name=="scenes") scenes();
    else if (name=="question") question();
    else if (name=="framing") framing();
    else if (name=="endurance") endurance();
    else if (name=="motion") motion();
    else if (name=="handoff") handoff();
    else if (name=="privacy") privacy();
    else if (name=="offline") offline();
    else if (name=="media") media();
    else if (name=="playback") playback();
    else CHECK(false);
    return 0;
} catch (const std::exception& e) { std::cerr<<e.what()<<std::endl; return 1; }
