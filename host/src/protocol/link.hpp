#pragma once
#include "protocol/tls.hpp"
#include <optional>

namespace robot::wire {
struct Endpoint { std::string ip; uint16_t port{}; int com{}; };
struct Observer {
    virtual void opened(Stream::Kind kind,const Frame& caps)=0;
    virtual void closed()=0;
    virtual void frame(Frame&& f)=0;
    virtual void challenge(unsigned short_code)=0;
    virtual void pairing_finished(std::optional<Fingerprint> pin)=0;
    virtual void wifi_saved(bool) {}
    virtual ~Observer()=default;
};
class Link {
public:
    using Dial=std::function<std::unique_ptr<Stream>(const Endpoint&,Stream::Kind)>;
private:
    struct Channel;
    Dial dial_;
    Identity& identity_;
    Observer& observer_;
    Endpoint ep_;
    Bytes pinned_;
    std::unique_ptr<Channel> active_,usb_,net_;
    Ms retry_usb_{},retry_tcp_{},pair_until_{};
    uint32_t previous_{};
    void drop();
    void promote(std::unique_ptr<Channel>& channel);
    void probe(std::unique_ptr<Channel>& channel,Stream::Kind kind,Ms now);
public:
    Link(Identity&,Observer&,Dial dial={});
    ~Link();
    void configure(Endpoint,Bytes pin);
    void close();
    void poll(Ms now);
    bool provision(const provisioning::Profile& profile);
    bool pair(Ms now);
    void approve(unsigned short_code);
    void cancel_pair();
    bool online() const {return bool(active_);}
    bool busy() const {return active_ || usb_ || net_ || pair_until_;}
    void send(Type type,Bytes data={});
    void set(Bytes payload) {send(Type::Set,std::move(payload));}
    void stop() noexcept;
    void fallback(const std::string& ip){ep_.ip=ip;}
};
}
