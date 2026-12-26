#pragma once
#include <winsock2.h>
#include <ws2tcpip.h>
#include "process.hpp"
#include "protocol/tls.hpp"
#include "desktop/store.hpp"
#include <wtsapi32.h>
#include <optional>
#include <set>

using namespace robot;
using namespace robot::test;
using namespace robot::wire;
namespace {
class Listener {
    SOCKET fd_=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
public:
    uint16_t port{};
    Listener() {
        CHECK(fd_!=INVALID_SOCKET);
        sockaddr_in a{};
        a.sin_family=AF_INET; a.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        BOOL exclusive=TRUE;
        CHECK(!setsockopt(fd_,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,reinterpret_cast<const char*>(&exclusive),sizeof(exclusive)));
        CHECK(!bind(fd_,reinterpret_cast<sockaddr*>(&a),sizeof(a)));
        CHECK(!listen(fd_,4));
        int n=sizeof(a); CHECK(!getsockname(fd_,reinterpret_cast<sockaddr*>(&a),&n));
        port=ntohs(a.sin_port);
    }
    ~Listener(){closesocket(fd_);}
    bool pending() const {
        WSAPOLLFD p{fd_,POLLRDNORM,0};
        auto n=WSAPoll(&p,1,0);
        CHECK(n>=0);
        return n!=0;
    }
    std::unique_ptr<Stream> next() {
        WSAPOLLFD p{fd_,POLLRDNORM,0};
        CHECK(WSAPoll(&p,1,8000)>0);
        return adopt_tcp(accept(fd_,nullptr,nullptr));
    }
};
class Device {
    Tls tls_;
    Decoder decoder_;
    std::optional<Session> session_;
    MotionLease lease_;
    Millis ping_{};
    uint8_t bits_=Running;
    bool automatic_=true;
    uint16_t sound_id_{}, delivered_{};
    void speaker(View b) {
        if(render) {render(b);return;}
        const auto id=le16(b,0), tag=le16(b,2);
        CHECK((bits_&HasSpeaker) && mode==Mode::Home);
        if(b.size()==4) {
            CHECK(tag==play_cancel && id==sound_id_);
            ++canceled; state(HasSpeaker); return;
        }
        CHECK(!fps && (flags&7)==1);
        if(id!=sound_id_) {
            CHECK(id>sound_id_);
            sound_id_=id; delivered_=0;
            state(HasSpeaker|SoundBusy);
        }
        CHECK((tag&0x7fff)==delivered_);
        ++delivered_; ++blocks;
        for(size_t p=4;p<b.size();p+=2) if(std::abs(int16_t(le16(b,p)))>400) ++voiced;
        if(stall_audio) { CHECK(delivered_<=play_window); return; }
        // Protocol sink only. The ESP renderer and 16 kHz clock are exercised in firmware/tests.
        Bytes result(4);
        put16(result,0,id); put16(result,2,delivered_);
        send(Type::Playback,result);
        if(tag&play_last) {
            put16(result,2,play_done); send(Type::Playback,result);
            ++spoken; state(HasSpeaker);
        }
    }
    void receive(Frame&& f) {
        auto at=now_ms();
        if(!session_) {
            CHECK(f.type==Type::Hello && f.seq==1);
            session_.emplace(f.generation);
            CHECK(session_->accept(f));
            // Fragment the header over two TLS records, then concatenate two frames.
            auto caps=encode(session_->make(Type::Caps,100,Bytes{bits_,86,0,0}));
            auto state=encode(session_->make(Type::State,101,Bytes{bits_,86,0,0}));
            caps.insert(caps.end(),state.begin(),state.end());
            tls_.send(View(caps).first(7));tls_.send(View(caps).subspan(7));
            ping_=at+750;return;
        }
        CHECK(session_->accept(f));
        if(f.type==Type::Ping && automatic_) send(Type::Ack,ack(f.seq));
        if(f.type==Type::Time) {++clocks;return;}
        if(f.type==Type::Play) {speaker(f.data);return;}
        if(f.type!=Type::Set) return;
        auto& d=f.data;
        switch(Op(d.front())) {
        case Op::Stop:++stops;lease_.stop();break;
        case Op::Policy:
            ++policies;mode=Mode(d[1]); fps=d[2]; flags=d[3];
            if(!(flags&2)) lease_.stop();
            break;
        case Op::Track:
            CHECK(!(bits_&Privacy) && mode==Mode::Home);
            CHECK(std::abs(int16_t(le16(d,1)))<=6000);
            ++tracks;lease_.update(f.generation,at);break;
        case Op::Identity:++identities;CHECK(d[1]==1);break;
        case Op::Status:++statuses;break;
        case Op::Text:++texts;last_text.assign(d.begin()+1,d.end());break;
        case Op::Timer:++timers;timer_seconds=le32(d,1);break;
        case Op::Emotion:++emotions;break;
        case Op::Schedule:++schedules;break;
        default:break;
        }
    }
public:
    // Optional real firmware Playback sink for the speech service test.
    std::function<void(View)> render;
    std::function<void()> advance;
    unsigned timers{},timer_seconds{};
    std::string last_text;
    bool stall_audio{};
    unsigned spoken{},voiced{},blocks{},canceled{};
    unsigned policies{},tracks{},identities{},stops{},statuses{},texts{},clocks{},emotions{},schedules{};
    uint8_t fps{},flags{};
    Mode mode=Mode::Meeting;
    Report* metrics{};
    Device(Listener& listener,Identity& id,const Fingerprint& pin):tls_(listener.next(),id,pin) {
        auto end=now_ms()+6000;
        while(!tls_.handshake()) {CHECK(now_ms()<end);Sleep(2);}
        until([&]{return policies && clocks && emotions;},4500,"HELLO/CAPS and initial policy");
        CHECK(generation()!=0);
    }
    uint32_t generation() const {return session_->generation();}
    bool moving() const {return lease_.active(generation(),now_ms());}
    void send(Type t,Bytes data={}) {
        tls_.send(encode(session_->make(t,now_ms()+9000000,std::move(data))),600);
    }
    void event(Event event) {send(Type::Event,{uint8_t(event)});}
    void state(uint8_t mask) {bits_=uint8_t(Running|mask);send(Type::State,{bits_,87,0,0});}
    void stale(uint32_t gen) {
        tls_.send(encode({Type::Event,gen,UINT32_MAX,7,{uint8_t(Event::Stop)}}));
    }
    void pump() {
        std::array<uint8_t,4096> b{};
        for(int i=0;i<16;++i) {
            int n=tls_.receive(b);
            if(!n) break;
            decoder_.feed(View(b).first(n),[&](Frame&& f){receive(std::move(f));});
        }
        if(automatic_ && session_ && now_ms()>=ping_) {
            send(Type::Ping); ping_=now_ms()+750;
        }
        if(advance) advance();
        if(metrics) metrics->sample();
    }
    template<class F> void until(F test,Millis timeout,const char* label) {
        auto end=now_ms()+timeout;
        while(!test()) {
            if(now_ms()>=end) throw std::runtime_error(std::string("timeout: ")+label);
            pump(); Sleep(3);
        }
    }
    void wait(Millis ms) {
        auto end=now_ms()+ms;
        until([&]{return now_ms()>=end;},ms+1000,"wait");
    }
    void pictures(const Bytes& data,Millis duration,Millis period) {
        auto end=now_ms()+duration, due=now_ms();
        while(now_ms()<end) {
            if(now_ms()>=due) {
                send(Type::Jpeg,data);
                due+=period;
                if(due<now_ms()) due=now_ms()+period;
            }
            pump();Sleep(2);
        }
    }
    void voice(const Bytes& pcm) {
        auto before=texts;
        event(Event::Talk);
        until([&]{return !fps;},2000,"pause video for push-to-talk");
        auto due=now_ms();
        for(size_t i=0;i<pcm.size();i+=pcm_size) {
            while(now_ms()<due) {pump();Sleep(2);}
            send(Type::Pcm,Bytes(pcm.begin()+i,pcm.begin()+i+pcm_size)); due+=20;
        }
        event(Event::End);
        until([&]{return texts>before && fps>0;},4000,"speech result and video recovery");
    }
    void silent_disconnect() {
        automatic_=false;
        auto start=now_ms();
        try {wait(5000);}
        catch(const wire::Error&) {
            CHECK(now_ms()-start>=2000 && now_ms()-start<=4600);return;
        }
        throw std::runtime_error("heartbeat loss was not detected");
    }
};
}
