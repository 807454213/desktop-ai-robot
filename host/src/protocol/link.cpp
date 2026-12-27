#include "protocol/link.hpp"
#include "app/platform.hpp"
#include <utility>

namespace robot::wire {
using Kind=Stream::Kind;
struct Link::Channel {
    Tls tls;
    Session session;
    Decoder decoder;
    Frame caps{};
    uint32_t wifi_seq{};
    Ms wifi_deadline{};
    Ms started{},valid_since{},last_rx{},last_ping{};
    bool hello{},ready{},user_ok{},device_ok{},pairing{};
    Channel(std::unique_ptr<Stream> io,Identity& id,View pin,bool pair,Ms now,uint32_t gen)
        :tls(std::move(io),id,pin,pair),session(gen),started(now),last_rx(now),pairing(pair){}
    void send(Type type,Bytes data={}) {
        tls.send(encode(session.make(type,now_ms(),std::move(data))));
    }
    void service(Observer& observer,bool active,Ms now) {
        if(wifi_seq && now>=wifi_deadline) throw Error("Wi-Fi save timeout");
        if(now>=last_rx && now-last_rx>=heartbeat_timeout) throw Error("heartbeat lost");
        if(!hello) {
            if(!tls.handshake()) return;
            send(Type::Hello);
            hello=true; last_rx=last_ping=now_ms();
            if(pairing) observer.challenge(tls.pairing_code());
        }
        if(!ready && now>=started && now-started>5000) throw Error("no CAPS");
        std::array<uint8_t,16384> buf{};
        // Bound one pass so a flooded link cannot starve WTS, STOP or local timers.
        for(int i=0;i<24;++i) {
            int n=tls.receive(buf);
            if(!n) break;
            decoder.feed(View(buf).first(n),[&](Frame&& f){
                if(!session.accept(f)) return;
                last_rx=now_ms();
                if(f.type==Type::Ping) { send(Type::Ack,ack(f.seq)); return; }
                if(f.type==Type::Ack) {
                    if(active && wifi_seq && le32(f.data,0)==wifi_seq) {
                        wifi_seq=0;
                        observer.wifi_saved(true);
                    }
                    return;
                }
                if(f.type==Type::Update && (!active || pairing || tls.kind()!=Kind::Cdc || f.data.size()!=5))
                    throw Error("unexpected update reply");
                if(f.type==Type::Service && (!active || pairing || tls.kind()!=Kind::Cdc || f.data.size()!=8 ||
                    caps.data.size()!=8 || caps.data[1]!=0xfe))throw Error("unexpected service reply");
                if(f.type==Type::Wifi) throw Error("unexpected Wi-Fi profile");
                if(f.type==Type::Play) throw Error("wrong playback direction");
                if(f.type==Type::Error) throw Error("peer error");
                if(!ready) {
                    if(f.type!=Type::Caps || !(f.data[0]&Running)) throw Error("expected RUN CAPS");
                    if(tls.kind()==Kind::Cdc && !(f.data[0]&UsbValid)) throw Error("no USB_VALID");
                    caps=std::move(f); ready=true; valid_since=last_rx; return;
                }
                if(f.type==Type::Caps || f.type==Type::Hello) throw Error("duplicate hello");
                if(f.type==Type::State && (!(f.data[0]&Running) ||
                   (tls.kind()==Kind::Cdc && !(f.data[0]&UsbValid)))) throw Error("link inactive");
                if(pairing) {
                    if(f.type==Type::Event && f.data[0]==uint8_t(Event::Confirm)) device_ok=true;
                    else if(f.type!=Type::State) throw Error("media before pairing");
                    return;
                }
                if(!active) {
                    if(f.type==Type::State) caps.data=f.data;
                    if(f.type==Type::Event) {
                        auto ev=Event(f.data[0]);
                        if(ev==Event::PrivacyOn || ev==Event::Stop) caps.data[0]|=Privacy;
                        if(ev==Event::PrivacyOff) caps.data[0]&=~Privacy;
                    }
                    return;
                }
                if(f.type==Type::Event || f.type==Type::State) send(Type::Ack,ack(f.seq));
                observer.frame(std::move(f));
            });
        }
        if(now>=last_ping && now-last_ping>=1000) { send(Type::Ping); last_ping=now; }
    }
};
Link::Link(Identity& identity,Observer& o,Dial dial)
    :dial_(std::move(dial)),identity_(identity),observer_(o) {
    if(!dial_) dial_=[](const Endpoint& ep,Kind kind) {
        return kind==Kind::Cdc ? open_cdc(ep.com) : connect_tcp(ep.ip,ep.port,220);
    };
}
Link::~Link()=default;
void Link::configure(Endpoint ep,Bytes pin) {
    close(); ep_=std::move(ep);pinned_=std::move(pin);
}
void Link::send(Type type,Bytes data) {
    if(type==Type::Wifi) throw Error("use paired USB setup");
    if(active_) active_->send(type,std::move(data));
}
bool Link::provision(const provisioning::Profile& profile) {
    if(!active_ || active_->tls.kind()!=Kind::Cdc || active_->wifi_seq ||
       !(active_->caps.data[0]&WifiSetup) || !provisioning::valid(profile.bytes()))return false;
    const auto now=now_ms();
    auto frame=active_->session.make(Type::Wifi,now);
    Bytes encoded;
    struct Scrub {
        Bytes& a; Bytes& b;
        ~Scrub(){provisioning::wipe(a); provisioning::wipe(b);}
    } scrub{frame.data,encoded};
    frame.data.assign(profile.bytes().begin(),profile.bytes().end());
    encoded=encode(frame);
    active_->tls.send(encoded);
    active_->wifi_seq=frame.seq;
    active_->wifi_deadline=now+5000;
    return true;
}
void Link::stop() noexcept {
    try {set({uint8_t(Op::Stop)});} catch(...) {}
}
void Link::drop() {
    if(active_) {
        if(active_->wifi_seq) observer_.wifi_saved(false);
        stop();active_.reset();observer_.closed();
    }
}
void Link::close() {
    drop(); net_.reset(); usb_.reset(); pair_until_=retry_usb_=retry_tcp_=0;
}
bool Link::pair(Ms now) {
    if(!ep_.com) return false;
    close(); pair_until_=now+60000;
    return true;
}
void Link::approve(unsigned short_code) {
    if(pair_until_ && usb_ && usb_->hello && usb_->tls.pairing_code()==short_code) usb_->user_ok=true;
}
void Link::cancel_pair() {
    if(pair_until_) {close(); observer_.pairing_finished({});}
}
void Link::promote(std::unique_ptr<Channel>& c) {
    drop();
    active_=std::move(c);
    previous_=active_->session.generation();
    if(active_->tls.kind()==Kind::Cdc) net_.reset();
    observer_.opened(active_->tls.kind(),active_->caps);
}
void Link::probe(std::unique_ptr<Channel>& c,Kind kind,Ms now) {
    bool usb=kind==Kind::Cdc;
    auto& retry=usb?retry_usb_:retry_tcp_;
    if(!c && now<retry) return;
    try {
        if(!c) {
            auto io=dial_(ep_,kind);
            bool pairing=usb && pair_until_;
            uint32_t gen;
            do {gen=random_nonzero();} while(gen==previous_ || (usb_ && gen==usb_->session.generation()) ||
                                             (net_ && gen==net_->session.generation()));
            c=std::make_unique<Channel>(std::move(io),identity_,pairing?View{}:View(pinned_),pairing,now,gen);
        }
        c->service(observer_,false,now);
        if(!c->ready) return;
        if(c->pairing) {
            if(c->user_ok && c->device_ok) {
                auto pin=c->tls.peer();
                c->send(Type::Event,{uint8_t(Event::Confirm)});
                c.reset(); pair_until_=0; pinned_.assign(pin.begin(),pin.end());
                observer_.pairing_finished(pin);
            }
            return;
        }
        if(usb && now<c->valid_since+2000) return;
    } catch(const Error&) {
        const bool had_code=c && c->pairing && c->hello;
        c.reset(); retry=now+2000;
        if(had_code) cancel_pair();
        return;
    }
    promote(c);
}
void Link::poll(Ms now) {
    if(pair_until_ && now>=pair_until_) cancel_pair();
    if(!pair_until_ && pinned_.size()!=32) return;
    try {
        if(active_) {
            try {active_->service(observer_,true,now);}
            catch(const Error&) {
                if(active_->tls.kind()==Kind::Cdc) retry_usb_=now+1500;
                else retry_tcp_=now+1000;
                drop();
            }
        }
        if(ep_.com && (!active_ || active_->tls.kind()==Kind::Tcp)) probe(usb_,Kind::Cdc,now);
        if(!pair_until_ && !active_ && !ep_.ip.empty() && pinned_.size()==32) probe(net_,Kind::Tcp,now);
    } catch(const Error&) {drop();}
}
}
