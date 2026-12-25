#pragma once
#include "protocol/transport.hpp"

namespace robot::wire {
using Fingerprint=std::array<uint8_t,32>;
uint32_t random_nonzero();
class Identity {
    struct Impl;
    std::unique_ptr<Impl> impl_;
    friend class Tls;
public:
    enum class Role { Host, Device };
    explicit Identity(Role role,View private_der={});
    ~Identity();
    Identity(const Identity&)=delete;
    Bytes private_key() const;
    Fingerprint fingerprint() const;
};
class Tls {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    // An empty pin is permitted only in explicit USB pairing mode.
    Tls(std::unique_ptr<Stream> stream,Identity& identity,View trusted,bool pair_usb=false);
    ~Tls();
    Tls(const Tls&)=delete;
    Stream::Kind kind() const;
    bool handshake();
    Fingerprint peer() const;
    unsigned pairing_code() const;
    int receive(std::span<uint8_t> bytes);
    void send(View bytes,unsigned timeout_ms=120);
};
}
