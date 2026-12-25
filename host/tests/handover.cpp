#include "support.hpp"
#include "protocol/link.hpp"
#include <deque>
#include <optional>

using namespace robot;
using namespace robot::wire;
namespace {
using Kind=Stream::Kind;
// The exact same TLS/HELLO/lease logic runs above an in-memory serial cable.
// Do not open a physical COM port or add an unauthenticated app entry point.
struct Cable {
    bool attached=true;
    std::deque<uint8_t> a,b;
};
class End final:public Stream {
    Kind kind_;
    std::shared_ptr<Cable> cable_;
    bool pc_;
public:
    End(Kind k,std::shared_ptr<Cable> cable,bool pc):kind_(k),cable_(std::move(cable)),pc_(pc){}
    ~End() override {cable_->attached=false;}
    Kind kind() const override {return kind_;}
    int read(uint8_t* data,size_t n) noexcept override {
        auto& q=pc_?cable_->a:cable_->b;
        if(q.empty() && !cable_->attached) return -1;
        size_t count=std::min(n,q.size());
        for(size_t i=0;i<count;++i){data[i]=q.front(); q.pop_front();}
        return int(count);
    }
    int write(const uint8_t* data,size_t n) noexcept override {
        if(!cable_->attached) return -1;
        auto& q=pc_?cable_->b:cable_->a;
        q.insert(q.end(),data,data+n);
        return int(n);
    }
};
struct Peer {
    std::shared_ptr<Cable> cable=std::make_shared<Cable>();
    Tls server;
    Decoder decoder;
    std::optional<Session> session;
    uint8_t bits;
    Ms hello_at{};
    unsigned commands{};
    bool confirm{};
    Peer(Kind kind,Identity& device,const Fingerprint& host,bool pair,bool valid)
        :server(std::make_unique<End>(kind,cable,false),device,pair?View{}:View(host),pair),
         bits(uint8_t(Running | (valid?UsbValid:0))){}
    void send(Type type,Bytes data) {
        server.send(encode(session->make(type,now_ms(),std::move(data))));
    }
    void tick() {
        if(!cable->attached || !server.handshake()) return;
        std::array<uint8_t,4096> b{};
        for(;;) {
            auto n=server.receive(b);
            if(!n) return;
            decoder.feed(View(b).first(n),[&](Frame&& f){
                if(!session) {
                    CHECK(f.type==Type::Hello);session.emplace(f.generation);
                    hello_at=now_ms();send(Type::Caps,{bits,93,0,0});
                }
                CHECK(session->accept(f));
                if(f.type==Type::Ping) send(Type::Ack,ack(f.seq));
                if(f.type==Type::Set && Op(f.data[0])!=Op::Stop) ++commands;
                if(f.type==Type::Event && f.data.front()==uint8_t(Event::Confirm)) confirm=true;
            });
        }
    }
};
struct Rig:Observer {
    Identity pc{Identity::Role::Host},device{Identity::Role::Device};
    bool pairing=false,available=true,valid=true;
    std::unique_ptr<Peer> usb,tcp;
    std::optional<Kind> active;
    std::optional<unsigned> code;
    std::optional<Fingerprint> bound;
    std::vector<unsigned> sessions;
    unsigned drops{};
    Link link{pc,*this,[this](const Endpoint&,Kind kind) -> std::unique_ptr<Stream> {
        if(kind==Kind::Cdc && !available) throw Error("charge-only cable");
        auto& peer=kind==Kind::Cdc?usb:tcp;
        peer=std::make_unique<Peer>(kind,device,pc.fingerprint(),pairing,valid && kind==Kind::Cdc);
        return std::make_unique<End>(kind,peer->cable,true);
    }};
    void opened(Kind kind,const Frame& caps) override {
        CHECK(!active);
        active=kind;
        CHECK(std::find(sessions.begin(),sessions.end(),caps.generation)==sessions.end());
        sessions.push_back(caps.generation);
    }
    void closed() override {CHECK(active);active.reset();++drops;}
    void frame(Frame&&) override {}
    void challenge(unsigned v) override {code=v;}
    void pairing_finished(std::optional<Fingerprint> pin) override {bound=pin;}
    void tick() {
        link.poll(now_ms());
        if(usb) usb->tick();
        if(tcp) tcp->tick();
    }
    template<class F> void until(F ok,Ms duration=1000) {
        auto end=now_ms()+duration;
        while(!ok()) { CHECK(now_ms()<end);tick();Sleep(3); }
    }
    void start() {
        auto pin=device.fingerprint();
        link.configure({"127.0.0.1",1,3},Bytes(pin.begin(),pin.end()));
    }
};
void pairing() {
    Rig r;
    r.pairing=true;
    r.link.configure({"127.0.0.1",1,1},{});
    r.tick();CHECK(!r.usb && !r.tcp);
    CHECK(r.link.pair(now_ms()));
    r.until([&]{return r.code && r.usb->session;});
    CHECK(*r.code==r.usb->server.pairing_code());
    r.link.approve((*r.code+1)%1000000);
    r.usb->send(Type::Event,{uint8_t(Event::Confirm)});
    for(int i=0;i<5;++i) r.tick();
    CHECK(!r.bound && !r.active && !r.tcp);
    r.link.approve(*r.code);r.tick();
    CHECK(r.bound && *r.bound==r.device.fingerprint());
    CHECK(!r.active && r.usb->commands==0);
}
void handover() {
    Rig r;
    r.available=false; r.start();
    r.until([&]{return r.active==Kind::Tcp;});
    CHECK(!r.usb && r.tcp->session);
    r.available=true;
    r.until([&]{return r.usb && r.usb->session;},2700);
    while(now_ms()<r.usb->hello_at+1840) {
        CHECK(r.active==Kind::Tcp);
        r.link.set({uint8_t(Op::Emotion),2});
        r.tick();Sleep(25);
    }
    CHECK(r.usb->commands==0 && r.tcp->commands>0 && r.drops==0);
    r.until([&]{return r.active==Kind::Cdc;});
    CHECK(now_ms()-r.usb->hello_at>=2000 && r.drops==1);
    r.link.set({uint8_t(Op::Emotion),1});r.tick();CHECK(r.usb->commands==1);
    r.usb->cable->attached=false;
    r.until([&]{return r.active==Kind::Tcp;});
    CHECK(r.drops==2 && r.sessions.size()==3 && r.tcp->commands==0);
    r.link.close();
    CHECK(!r.active);
}
void invalid_usb() {
    Rig r;
    r.valid=false;r.start();
    r.until([&]{return r.active==Kind::Tcp && r.usb && !r.usb->cable->attached;});
    CHECK(r.usb->commands==0 && r.sessions.size()==1);
}
}
int main() try {
    pairing();std::cout<<"USB pairing challenge and physical confirmation OK\n";
    invalid_usb();std::cout<<"no USB_VALID, TCP preserved OK\n";
    handover();std::cout<<"charge-only cable, 2 s authenticated handover, removal, fresh sessions OK\n";
    return 0;
} catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
