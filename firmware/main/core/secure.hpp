#pragma once
#include "core/wire.hpp"
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>

namespace device {
using Pin = std::array<uint8_t,32>;
struct Trust {
    std::array<Pin,2> hosts{};
    bool contains(const Pin& peer) const;
    bool store(const Pin& peer);
    bool has_space() const { return hosts[0]==Pin{} || hosts[1]==Pin{}; }
    bool paired() const { return hosts[0]!=Pin{} || hosts[1]!=Pin{}; }
};
class Identity {
    friend class Server;
    mbedtls_ctr_drbg_context random_{};
    mbedtls_pk_context key_{};
    mbedtls_x509_crt cert_{};
public:
    Identity();
    Identity(const Identity&)=delete;
    ~Identity();
    using Entropy=int(*)(void*,uint8_t*,size_t);
    bool init(Entropy entropy, View private_der);
    size_t save(std::span<uint8_t> der) const;
    bool pin(Pin& out) const;
};
struct Stream {
    // Positive byte count, zero for would-block, negative for lost transport.
    void* object;
    int (*read)(void*,uint8_t*,size_t);
    int (*write)(void*,const uint8_t*,size_t);
};
class Server {
    mbedtls_ssl_context ssl_{};
    mbedtls_ssl_config cfg_{};
    Stream io_{};
    Trust trust_{};
    Pin peer_{};
    bool unknown_ok_{}, clock_known_{}, verified_{}, provisional_{}, ready_{};
    unsigned code_{};
    static int verify(void*,mbedtls_x509_crt*,int,uint32_t*);
public:
    Server();
    Server(const Server&)=delete;
    ~Server();
    bool init(Identity& id, const Trust& trust, Link link, bool clock_known, Stream io);
    int handshake(); // 1 ready / 0 pending / <0 failed
    int read(std::span<uint8_t> dst);
    int write(View src);
    bool provisional() const { return provisional_; }
    const Pin& peer() const { return peer_; }
    unsigned code() const { return code_; }
};
}
